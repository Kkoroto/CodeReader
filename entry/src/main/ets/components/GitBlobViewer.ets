import { KeyCode } from '@ohos.multimodalInput.keyCode';
import {
  GitBlobSnapshotModel,
  GitBlobViewerState,
  formatByteSize
} from '../model/WorkspaceModels';
import {
  UI_KEY_GIT_BLOB_VIEWER,
  UI_KEY_SAFE_BOTTOM_VP,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  LOCAL_COLOR_ANIM,
  createTopBannerTransition
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

type BlobStatusCardKind = 'NULL' | 'ERROR' | 'NOT_EXISTS' | 'BINARY' | 'OVERSIZE' | 'EMPTY';

interface BlobLineRow {
  key: string;
  index: number;
  lineNum: number;
  rawText: string;
  displayText: string;
}

function expandTabs(raw: string): string {
  if (raw.indexOf('\t') < 0) {
    return raw;
  }
  return raw.split('\t').join('    ');
}

function extractFileBaseName(relPath: string): string {
  const slashIdx: number = relPath.lastIndexOf('/');
  if (slashIdx < 0) {
    return relPath;
  }
  return relPath.substring(slashIdx + 1);
}

function resolveShortOid(shortOid: string, fullOid: string): string {
  if (shortOid.length > 0) {
    return shortOid;
  }
  if (fullOid.length > 7) {
    return fullOid.substring(0, 7);
  }
  return fullOid;
}

function splitSnapshotContentToLines(contentUtf8: string, dataVersion: number): Array<BlobLineRow> {
  const rows: Array<BlobLineRow> = [];
  if (contentUtf8.length === 0) {
    return rows;
  }

  const parts: Array<string> = contentUtf8.split('\n');
  if (parts.length > 0 && parts[parts.length - 1].length === 0) {
    parts.pop();
  }

  for (let i = 0; i < parts.length; i++) {
    let line: string = parts[i];
    if (line.endsWith('\r')) {
      line = line.substring(0, line.length - 1);
    }
    const expanded: string = expandTabs(line);
    const row: BlobLineRow = {
      key: `blob:${dataVersion}:${i + 1}`,
      index: i,
      lineNum: i + 1,
      rawText: expanded,
      displayText: expanded.length > 0 ? expanded : ' '
    };
    rows.push(row);
  }

  return rows;
}

@Component
export struct GitBlobViewer {
  @Prop isCompact: boolean = false;
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_SAFE_BOTTOM_VP) safeBottomVp: number = 0;
  @StorageLink(UI_KEY_GIT_BLOB_VIEWER) @Watch('onViewerChanged') viewer: GitBlobViewerState = {
    visible: false,
    loading: false,
    commitOid: '',
    shortOid: '',
    commitSummary: '',
    relPath: '',
    snapshot: null,
    focusLine: 0
  };

  @State lines: Array<BlobLineRow> = [];
  @State softWrap: boolean = true;
  @State searchVisible: boolean = false;
  @State searchQuery: string = '';
  @State searchCaseSensitive: boolean = false;
  @State matchedLineIndices: Array<number> = [];
  @State activeMatchPos: number = 0;
  @State searchRevision: number = 0;

  private listScroller: ListScroller = new ListScroller();
  private dataVersion: number = 0;
  private lastSnapshotRef: GitBlobSnapshotModel | null = null;
  private lastContentUtf8: string = '';
  private lastFocusLine: number = 0;
  private matchedLineSet: Set<number> = new Set<number>();
  private pendingFocusIndex: number = -1;
  private pendingScrollTimerId: number = -1;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  aboutToAppear(): void {
    this.syncSnapshotState(true);
  }

  aboutToDisappear(): void {
    this.clearPendingScrollTimer();
  }

  onViewerChanged(): void {
    this.syncSnapshotState(false);
  }

  private clearPendingScrollTimer(): void {
    if (this.pendingScrollTimerId >= 0) {
      clearTimeout(this.pendingScrollTimerId);
      this.pendingScrollTimerId = -1;
    }
  }

  private isSnapshotReadable(snapshot: GitBlobSnapshotModel | null): boolean {
    if (snapshot === null) {
      return false;
    }
    return snapshot.ok && snapshot.exists && !snapshot.isBinary && !snapshot.oversize;
  }

  private hasReadableText(): boolean {
    return this.isSnapshotReadable(this.viewer.snapshot);
  }

  private syncSnapshotState(initialMount: boolean): void {
    const snap: GitBlobSnapshotModel | null = this.viewer.snapshot;
    const readable: boolean = this.isSnapshotReadable(snap);
    const nextContent: string = readable && snap !== null ? snap.contentUtf8 : '';
    const snapshotChanged: boolean =
      initialMount || snap !== this.lastSnapshotRef || nextContent !== this.lastContentUtf8;

    if (snapshotChanged) {
      this.lastSnapshotRef = snap;
      this.lastContentUtf8 = nextContent;
      this.dataVersion++;
      this.lines = readable ? splitSnapshotContentToLines(nextContent, this.dataVersion) : [];

      if (!readable) {
        this.matchedLineIndices = [];
        this.matchedLineSet = new Set<number>();
        this.activeMatchPos = 0;
        this.searchRevision++;
        this.pendingFocusIndex = -1;
        this.clearPendingScrollTimer();
        return;
      }

      if (this.searchVisible && this.searchQuery.length > 0) {
        this.recomputeSearchMatches(false);
      } else {
        this.matchedLineIndices = [];
        this.matchedLineSet = new Set<number>();
        this.activeMatchPos = 0;
        this.searchRevision++;
      }

      this.lastFocusLine = this.viewer.focusLine;
      if (this.viewer.focusLine > 1 && this.lines.length > 0) {
        this.scheduleFocusScroll(this.viewer.focusLine - 1);
      } else if (this.lines.length > 0) {
        this.pendingFocusIndex = -1;
        this.clearPendingScrollTimer();
        this.scrollListToLine(0, false, ScrollAlign.START);
      }
      return;
    }

    if (
      this.viewer.focusLine !== this.lastFocusLine &&
      this.viewer.focusLine > 1 &&
      this.lines.length > 0
    ) {
      this.lastFocusLine = this.viewer.focusLine;
      this.scheduleFocusScroll(this.viewer.focusLine - 1);
    }
  }

  private scheduleFocusScroll(lineIdx: number): void {
    if (this.lines.length === 0) {
      return;
    }
    const clamped: number = Math.max(0, Math.min(lineIdx, this.lines.length - 1));
    this.pendingFocusIndex = clamped;
    this.scrollListToLine(clamped, false, ScrollAlign.CENTER);
    this.clearPendingScrollTimer();
    this.pendingScrollTimerId = setTimeout(() => {
      this.pendingScrollTimerId = -1;
      this.flushPendingFocusScroll(true);
    }, 60);
  }

  private flushPendingFocusScroll(clearAfter: boolean): void {
    if (this.pendingFocusIndex < 0 || this.lines.length === 0) {
      return;
    }
    const target: number = Math.max(0, Math.min(this.pendingFocusIndex, this.lines.length - 1));
    this.scrollListToLine(target, false, ScrollAlign.CENTER);
    if (clearAfter) {
      this.pendingFocusIndex = -1;
    }
  }

  private scrollListToLine(lineIdx: number, smooth: boolean, align: ScrollAlign): void {
    if (lineIdx < 0 || lineIdx >= this.lines.length) {
      return;
    }
    try {
      this.listScroller.scrollToIndex(lineIdx, smooth, align);
    } catch (_err) {
      // List may not yet be attached while transitioning out of loading state
    }
  }

  private handleToggleSearch(): void {
    if (!this.hasReadableText()) {
      return;
    }
    this.searchVisible = !this.searchVisible;
    if (this.searchVisible && this.searchQuery.length > 0) {
      this.recomputeSearchMatches(true);
    } else {
      this.searchRevision++;
    }
  }

  private handleCloseSearch(): void {
    this.searchVisible = false;
    this.searchQuery = '';
    this.matchedLineIndices = [];
    this.matchedLineSet = new Set<number>();
    this.activeMatchPos = 0;
    this.searchRevision++;
  }

  private handleSearchQueryChange(val: string): void {
    this.searchQuery = val;
    this.recomputeSearchMatches(true);
  }

  private handleToggleCaseSensitive(): void {
    this.searchCaseSensitive = !this.searchCaseSensitive;
    this.recomputeSearchMatches(true);
  }

  private recomputeSearchMatches(scrollToFirst: boolean): void {
    const query: string = this.searchQuery;
    const matches: Array<number> = [];
    const matchSet: Set<number> = new Set<number>();

    if (query.length > 0 && this.lines.length > 0) {
      const needle: string = this.searchCaseSensitive ? query : query.toLowerCase();
      for (let i = 0; i < this.lines.length; i++) {
        const hay: string = this.searchCaseSensitive
          ? this.lines[i].rawText
          : this.lines[i].rawText.toLowerCase();
        if (hay.indexOf(needle) >= 0) {
          matches.push(i);
          matchSet.add(i);
        }
      }
    }

    this.matchedLineIndices = matches;
    this.matchedLineSet = matchSet;
    this.activeMatchPos = 0;
    this.searchRevision++;

    if (scrollToFirst && matches.length > 0) {
      this.pendingFocusIndex = -1;
      this.clearPendingScrollTimer();
      this.scrollListToLine(matches[0], true, ScrollAlign.CENTER);
    }
  }

  private stepSearchMatch(delta: number): void {
    const count: number = this.matchedLineIndices.length;
    if (count === 0) {
      return;
    }
    const nextPos: number = (this.activeMatchPos + delta + count) % count;
    this.activeMatchPos = nextPos;
    this.searchRevision++;
    this.pendingFocusIndex = -1;
    this.clearPendingScrollTimer();
    this.scrollListToLine(this.matchedLineIndices[nextPos], true, ScrollAlign.CENTER);
  }

  private getSearchCounterText(): string {
    if (this.searchQuery.length === 0) {
      return '';
    }
    if (this.matchedLineIndices.length === 0) {
      return '0/0';
    }
    return `${this.activeMatchPos + 1}/${this.matchedLineIndices.length}`;
  }

  private getActiveSearchLineIndex(searchOpen: boolean, activePos: number): number {
    if (
      !searchOpen ||
      this.matchedLineIndices.length === 0 ||
      activePos < 0 ||
      activePos >= this.matchedLineIndices.length
    ) {
      return -1;
    }
    return this.matchedLineIndices[activePos];
  }

  private resolveCodeRowBg(
    row: BlobLineRow,
    palette: ThemePalette,
    searchRev: number,
    activePos: number,
    searchOpen: boolean,
    focusLine: number
  ): string {
    if (searchRev >= 0 && searchOpen) {
      const activeSearchIdx: number = this.getActiveSearchLineIndex(searchOpen, activePos);
      if (activeSearchIdx >= 0 && row.index === activeSearchIdx) {
        return palette.highlightSearchCurrent;
      }
      if (this.matchedLineSet.has(row.index)) {
        return palette.highlightSearchAll;
      }
    }
    if (focusLine > 0 && row.lineNum === focusLine) {
      return palette.highlightActiveLine;
    }
    return palette.bgCanvas;
  }

  private resolveGutterTextColor(
    row: BlobLineRow,
    palette: ThemePalette,
    searchRev: number,
    activePos: number,
    searchOpen: boolean,
    focusLine: number
  ): string {
    const activeSearchIdx: number = searchRev >= 0
      ? this.getActiveSearchLineIndex(searchOpen, activePos)
      : -1;
    if (
      (activeSearchIdx >= 0 && row.index === activeSearchIdx) ||
      (focusLine > 0 && row.lineNum === focusLine)
    ) {
      return palette.accentText;
    }
    return palette.gutterText;
  }

  private isLineEmphasized(
    row: BlobLineRow,
    searchRev: number,
    activePos: number,
    searchOpen: boolean,
    focusLine: number
  ): boolean {
    const activeSearchIdx: number = searchRev >= 0
      ? this.getActiveSearchLineIndex(searchOpen, activePos)
      : -1;
    if (activeSearchIdx >= 0 && row.index === activeSearchIdx) {
      return true;
    }
    return focusLine > 0 && row.lineNum === focusLine;
  }

  private getShortCommitLabel(): string {
    const label: string = resolveShortOid(this.viewer.shortOid, this.viewer.commitOid);
    return label.length > 0 ? label : 'HEAD';
  }

  private getSnapshotMetaText(): string {
    const parts: Array<string> = [];
    if (this.viewer.relPath.length > 0) {
      parts.push(this.viewer.relPath);
    }
    const snap: GitBlobSnapshotModel | null = this.viewer.snapshot;
    if (snap !== null && snap.ok && snap.exists) {
      parts.push(formatByteSize(snap.sizeBytes));
      if (!snap.isBinary && !snap.oversize) {
        parts.push(`${this.lines.length} 行`);
      }
    }
    return parts.join(' · ');
  }

  private getStatusCardSymbol(kind: BlobStatusCardKind): Resource {
    if (kind === 'ERROR' || kind === 'OVERSIZE') {
      return $r('sys.symbol.warning');
    }
    if (kind === 'BINARY') {
      return $r('sys.symbol.doc_zipper');
    }
    if (kind === 'EMPTY') {
      return $r('sys.symbol.doc_plaintext');
    }
    return $r('sys.symbol.info_circle');
  }

  private getStatusCardColor(kind: BlobStatusCardKind, palette: ThemePalette): string {
    if (kind === 'ERROR') {
      return palette.bannerDangerText;
    }
    if (kind === 'OVERSIZE') {
      return palette.bannerWarnText;
    }
    if (kind === 'NOT_EXISTS' || kind === 'BINARY') {
      return palette.badgeSandboxText;
    }
    return palette.textMuted;
  }

  private getStatusCardTitle(kind: BlobStatusCardKind): string {
    if (kind === 'ERROR') {
      return '读取历史快照失败';
    }
    if (kind === 'NOT_EXISTS') {
      return '历史提交中不存在该文件';
    }
    if (kind === 'BINARY') {
      return '二进制历史快照，不支持文本显示';
    }
    if (kind === 'OVERSIZE') {
      return '历史文件超过 10 MB 内存只读保护上限，已跳过加载';
    }
    if (kind === 'EMPTY') {
      return '该历史快照为空文件';
    }
    return '暂无可展示的历史快照';
  }

  private getStatusCardDetail(kind: BlobStatusCardKind): string {
    const snap: GitBlobSnapshotModel | null = this.viewer.snapshot;
    if (kind === 'ERROR') {
      if (snap !== null && snap.errorMessage.length > 0) {
        return snap.errorMessage;
      }
      return '无法从本地 Git 对象库解析该文件快照';
    }
    if (kind === 'NOT_EXISTS') {
      return '该文件在此提交中不存在（可能已被删除或尚未创建）';
    }
    if (kind === 'BINARY' || kind === 'OVERSIZE') {
      const sizeBytes: number = snap !== null ? snap.sizeBytes : 0;
      return `文件大小：${formatByteSize(sizeBytes)}`;
    }
    if (kind === 'EMPTY') {
      return '此版本文件内容为空（0 行）。';
    }
    return '';
  }

  private shouldShowOpenWorkingForStatus(kind: BlobStatusCardKind): boolean {
    return kind === 'ERROR' || kind === 'NOT_EXISTS' || kind === 'OVERSIZE' || kind === 'EMPTY';
  }

  @Builder
  private buildActionButtonSet() {
    // Search toggle
    Button() {
      Row({ space: 3 }) {
        SymbolGlyph($r('sys.symbol.magnifyingglass'))
          .fontSize(11)
          .fontColor([
            this.searchVisible
              ? this.getPalette().accentText
              : this.getPalette().textPrimary
          ])
        Text('查找')
          .fontSize(10)
          .fontWeight(FontWeight.Medium)
          .fontColor(
            this.searchVisible
              ? this.getPalette().accentText
              : this.getPalette().textPrimary
          )
      }
      .padding({ left: 6, right: 6 })
    }
    .type(ButtonType.Normal)
    .height(26)
    .margin({ right: 4, bottom: this.isCompact ? 4 : 0 })
    .backgroundColor(
      this.searchVisible
        ? this.getPalette().accentPrimarySubtle
        : this.getPalette().bgCard
    )
    .border({
      width: 1,
      color: this.searchVisible
        ? this.getPalette().accentPrimary
        : this.getPalette().borderSubtle,
      radius: 5
    })
    .enabled(this.hasReadableText())
    .opacity(this.hasReadableText() ? 1 : 0.45)
    .animation(LOCAL_COLOR_ANIM)
    .onClick(() => {
      this.handleToggleSearch();
    })

    // Diff button
    Button('Diff')
      .type(ButtonType.Normal)
      .height(26)
      .fontSize(10)
      .fontWeight(FontWeight.Medium)
      .padding({ left: 6, right: 6 })
      .margin({ right: 4, bottom: this.isCompact ? 4 : 0 })
      .backgroundColor(this.getPalette().bgCard)
      .fontColor(this.getPalette().textPrimary)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
      .enabled(this.viewer.commitOid.length > 0 && this.viewer.relPath.length > 0)
      .onClick(() => {
        this.getStore().openCommitFileDiff(this.viewer.commitOid, this.viewer.relPath);
      })

    // Blame button
    Button('Blame')
      .type(ButtonType.Normal)
      .height(26)
      .fontSize(10)
      .fontWeight(FontWeight.Medium)
      .padding({ left: 6, right: 6 })
      .margin({ right: 4, bottom: this.isCompact ? 4 : 0 })
      .backgroundColor(this.getPalette().bgCard)
      .fontColor(this.getPalette().textPrimary)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
      .enabled(this.viewer.relPath.length > 0)
      .onClick(() => {
        const rev: string = this.viewer.commitOid.length > 0 ? this.viewer.commitOid : 'HEAD';
        this.getStore().openGitBlameViewer(this.viewer.relPath, rev, this.viewer.focusLine);
      })

    // Current working file button
    Button() {
      Row({ space: 3 }) {
        SymbolGlyph($r('sys.symbol.doc_plaintext'))
          .fontSize(11)
          .fontColor([this.getPalette().accentText])
        Text('当前文件')
          .fontSize(10)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.getPalette().accentText)
      }
      .padding({ left: 6, right: 6 })
    }
    .type(ButtonType.Normal)
    .height(26)
    .margin({ right: 4, bottom: this.isCompact ? 4 : 0 })
    .backgroundColor(this.getPalette().accentPrimarySubtle)
    .border({ width: 1, color: this.getPalette().accentPrimary, radius: 5 })
    .enabled(this.viewer.relPath.length > 0)
    .onClick(() => {
      this.getStore().openFileFromGitPath(this.viewer.relPath);
    })

    // Copy snapshot text button
    Button('复制')
      .type(ButtonType.Normal)
      .height(26)
      .fontSize(10)
      .fontWeight(FontWeight.Medium)
      .padding({ left: 6, right: 6 })
      .margin({ right: 4, bottom: this.isCompact ? 4 : 0 })
      .backgroundColor(this.getPalette().bgCard)
      .fontColor(this.getPalette().textPrimary)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
      .enabled(this.hasReadableText())
      .opacity(this.hasReadableText() ? 1 : 0.45)
      .onClick(() => {
        this.getStore().copyGitBlobSnapshotText();
      })

    // Soft wrap toggle
    Button(this.softWrap ? '换行:开' : '换行:关')
      .type(ButtonType.Normal)
      .height(26)
      .fontSize(10)
      .padding({ left: 6, right: 6 })
      .margin({ bottom: this.isCompact ? 4 : 0 })
      .backgroundColor(
        this.softWrap
          ? this.getPalette().accentPrimarySubtle
          : this.getPalette().bgCard
      )
      .fontColor(
        this.softWrap
          ? this.getPalette().accentText
          : this.getPalette().textSecondary
      )
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
      .animation(LOCAL_COLOR_ANIM)
      .onClick(() => {
        this.softWrap = !this.softWrap;
      })
  }

  @Builder
  private buildTopToolbar() {
    Column({ space: this.isCompact ? 6 : 0 }) {
      Row({ space: 8 }) {
        // Back to code button
        Button() {
          Row({ space: 4 }) {
            SymbolGlyph($r('sys.symbol.arrow_left'))
              .fontSize(12)
              .fontColor([this.getPalette().textPrimary])
            Text('返回代码')
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.getPalette().textPrimary)
          }
          .padding({ left: 7, right: 8 })
        }
        .type(ButtonType.Normal)
        .height(28)
        .backgroundColor(this.getPalette().bgCard)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
        .onClick(() => {
          this.getStore().closeGitBlobViewer();
        })

        // Identity block: badge + basename + @shortOid + relPath/size/lines
        Column({ space: 2 }) {
          Row({ space: 6 }) {
            Text('历史只读快照')
              .fontSize(9)
              .fontWeight(FontWeight.Bold)
              .fontColor(this.getPalette().badgeSandboxText)
              .padding({ left: 5, right: 5, top: 2, bottom: 2 })
              .backgroundColor(this.getPalette().badgeSandboxBg)
              .borderRadius(4)

            Text(extractFileBaseName(this.viewer.relPath))
              .fontSize(12)
              .fontWeight(FontWeight.Bold)
              .fontColor(this.getPalette().textPrimary)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)

            Text(`@ ${this.getShortCommitLabel()}`)
              .fontSize(10)
              .fontFamily('monospace')
              .fontWeight(FontWeight.Medium)
              .fontColor(this.getPalette().accentText)
              .padding({ left: 5, right: 5, top: 1, bottom: 1 })
              .backgroundColor(this.getPalette().accentPrimarySubtle)
              .borderRadius(4)
              .maxLines(1)
          }
          .width('100%')

          Text(this.getSnapshotMetaText())
            .fontSize(10)
            .fontColor(this.getPalette().textSecondary)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .width('100%')
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        if (!this.isCompact) {
          Row() {
            this.buildActionButtonSet();
          }
        }
      }
      .width('100%')

      if (this.isCompact) {
        Flex({ wrap: FlexWrap.Wrap }) {
          this.buildActionButtonSet();
        }
        .width('100%')
        .padding({ top: 5 })
        .border({ width: { top: 1 }, color: this.getPalette().borderSubtle })
      }
    }
    .width('100%')
    .padding({ left: 10, right: 10, top: 7, bottom: this.isCompact ? 4 : 7 })
    .backgroundColor(this.getPalette().bgRailAndTabbar)
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
  }

  @Builder
  private buildCommitSummaryStrip() {
    Row({ space: 8 }) {
      SymbolGlyph($r('sys.symbol.info_circle'))
        .fontSize(12)
        .fontColor([this.getPalette().bannerInfoText])

      Text(`提交说明：${this.viewer.commitSummary}`)
        .fontSize(11)
        .fontColor(this.getPalette().bannerInfoText)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .layoutWeight(1)

      if (this.viewer.commitOid.length > 0) {
        Row({ space: 2 }) {
          Text('查看提交详情')
            .fontSize(11)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().accentText)
          SymbolGlyph($r('sys.symbol.chevron_right'))
            .fontSize(11)
            .fontColor([this.getPalette().accentText])
        }
        .padding({ left: 6, right: 4, top: 2, bottom: 2 })
        .borderRadius(4)
        .onClick(() => {
          this.getStore().openGitCommitInSidebar(this.viewer.commitOid);
        })
      }
    }
    .width('100%')
    .padding({ left: 10, right: 10, top: 6, bottom: 6 })
    .backgroundColor(this.getPalette().bannerInfoBg)
    .border({ width: { bottom: 1 }, color: this.getPalette().bannerInfoBorder })
    .transition(createTopBannerTransition())
  }

  @Builder
  private buildInlineSearchBar() {
    Row({ space: 5 }) {
      TextInput({
        text: this.searchQuery,
        placeholder: '在历史快照中查找...'
      })
        .layoutWeight(1)
        .height(30)
        .fontSize(12)
        .placeholderFont({ size: 12 })
        .padding({ top: 4, bottom: 4, left: 8, right: 8 })
        .backgroundColor(this.getPalette().bgInput)
        .fontColor(this.getPalette().textPrimary)
        .placeholderColor(this.getPalette().textMuted)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
        .defaultFocus(true)
        .onChange((val: string) => {
          this.handleSearchQueryChange(val);
        })
        .onSubmit((_enterKey: EnterKeyType) => {
          this.stepSearchMatch(1);
        })

      Button('Aa')
        .type(ButtonType.Normal)
        .height(28)
        .padding({ left: 6, right: 6 })
        .fontSize(11)
        .fontWeight(FontWeight.Bold)
        .backgroundColor(
          this.searchCaseSensitive
            ? this.getPalette().accentPrimarySubtle
            : this.getPalette().bgCard
        )
        .fontColor(
          this.searchCaseSensitive
            ? this.getPalette().accentText
            : this.getPalette().textSecondary
        )
        .border({
          width: 1,
          color: this.searchCaseSensitive
            ? this.getPalette().accentPrimary
            : this.getPalette().borderSubtle,
          radius: 5
        })
        .animation(LOCAL_COLOR_ANIM)
        .onClick(() => {
          this.handleToggleCaseSensitive();
        })

      if (this.searchQuery.length > 0) {
        Text(this.getSearchCounterText())
          .fontSize(11)
          .fontFamily('monospace')
          .fontColor(
            this.matchedLineIndices.length === 0
              ? this.getPalette().bannerDangerText
              : this.getPalette().textSecondary
          )
          .constraintSize({ minWidth: 38 })
          .textAlign(TextAlign.Center)
          .maxLines(1)
      }

      Button() {
        SymbolGlyph($r('sys.symbol.chevron_up'))
          .fontSize(13)
          .fontColor([
            this.matchedLineIndices.length > 0
              ? this.getPalette().textPrimary
              : this.getPalette().textMuted
          ])
      }
      .type(ButtonType.Normal)
      .width(28)
      .height(28)
      .padding(0)
      .backgroundColor(this.getPalette().bgCard)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
      .enabled(this.matchedLineIndices.length > 0)
      .onClick(() => {
        this.stepSearchMatch(-1);
      })

      Button() {
        SymbolGlyph($r('sys.symbol.chevron_down'))
          .fontSize(13)
          .fontColor([
            this.matchedLineIndices.length > 0
              ? this.getPalette().textPrimary
              : this.getPalette().textMuted
          ])
      }
      .type(ButtonType.Normal)
      .width(28)
      .height(28)
      .padding(0)
      .backgroundColor(this.getPalette().bgCard)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
      .enabled(this.matchedLineIndices.length > 0)
      .onClick(() => {
        this.stepSearchMatch(1);
      })

      Button() {
        SymbolGlyph($r('sys.symbol.xmark'))
          .fontSize(12)
          .fontColor([this.getPalette().textSecondary])
      }
      .type(ButtonType.Normal)
      .width(28)
      .height(28)
      .padding(0)
      .backgroundColor(this.getPalette().bgCard)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
      .onClick(() => {
        this.handleCloseSearch();
      })
    }
    .width('100%')
    .padding({ left: 10, right: 10, top: 6, bottom: 6 })
    .backgroundColor(this.getPalette().bgSidebar)
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
    .transition(createTopBannerTransition())
    .onKeyEvent((event: KeyEvent): boolean => {
      if (event.type === KeyType.Down && event.keyCode === KeyCode.KEYCODE_ESCAPE) {
        this.handleCloseSearch();
        return true;
      }
      return false;
    })
  }

  @Builder
  private buildCodeLineRow(row: BlobLineRow) {
    Row() {
      // Fixed-width 46vp right-aligned line number gutter
      Text(`${row.lineNum}`)
        .width(46)
        .fontSize(this.isCompact ? 10.5 : 11)
        .fontFamily('monospace')
        .fontWeight(
          this.isLineEmphasized(
            row,
            this.searchRevision,
            this.activeMatchPos,
            this.searchVisible,
            this.viewer.focusLine
          )
            ? FontWeight.Bold
            : FontWeight.Normal
        )
        .fontColor(
          this.resolveGutterTextColor(
            row,
            this.getPalette(),
            this.searchRevision,
            this.activeMatchPos,
            this.searchVisible,
            this.viewer.focusLine
          )
        )
        .textAlign(TextAlign.End)
        .padding({ right: 8, top: 2, bottom: 2 })

      // Monospace code cell with continuous left 1px gutter border
      Row() {
        Text(row.displayText)
          .fontSize(this.isCompact ? 11 : 12)
          .fontFamily('monospace')
          .fontColor(this.getPalette().codeText)
          .lineHeight(18)
          .wordBreak(WordBreak.BREAK_ALL)
          .maxLines(this.softWrap ? 10000 : 1)
          .textOverflow({
            overflow: this.softWrap ? TextOverflow.None : TextOverflow.Ellipsis
          })
          .layoutWeight(1)
          .padding({ left: 10, right: 10, top: 2, bottom: 2 })
      }
      .layoutWeight(1)
      .constraintSize({ minHeight: 22 })
      .alignItems(VerticalAlign.Top)
      .backgroundColor(
        this.resolveCodeRowBg(
          row,
          this.getPalette(),
          this.searchRevision,
          this.activeMatchPos,
          this.searchVisible,
          this.viewer.focusLine
        )
      )
      .border({ width: { left: 1 }, color: this.getPalette().borderSubtle })
    }
    .width('100%')
    .constraintSize({ minHeight: 22 })
    .alignItems(VerticalAlign.Top)
    .backgroundColor(this.getPalette().bgGutter)
  }

  @Builder
  private buildStatusCard(kind: BlobStatusCardKind) {
    Column() {
      Column({ space: 10 }) {
        SymbolGlyph(this.getStatusCardSymbol(kind))
          .fontSize(28)
          .fontColor([this.getStatusCardColor(kind, this.getPalette())])

        Text(this.getStatusCardTitle(kind))
          .fontSize(14)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .textAlign(TextAlign.Center)

        if (this.getStatusCardDetail(kind).length > 0) {
          Text(this.getStatusCardDetail(kind))
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
            .textAlign(TextAlign.Center)
            .lineHeight(18)
        }

        if (this.viewer.relPath.length > 0) {
          Text(`${this.viewer.relPath} @ ${this.getShortCommitLabel()}`)
            .fontSize(11)
            .fontFamily('monospace')
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.Center)
            .maxLines(2)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }

        Row({ space: 8 }) {
          Button('返回代码')
            .type(ButtonType.Normal)
            .height(32)
            .fontSize(12)
            .padding({ left: 14, right: 14 })
            .backgroundColor(this.getPalette().bgRailAndTabbar)
            .fontColor(this.getPalette().textPrimary)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
            .onClick(() => {
              this.getStore().closeGitBlobViewer();
            })

          if (this.shouldShowOpenWorkingForStatus(kind) && this.viewer.relPath.length > 0) {
            Button('打开当前文件')
              .type(ButtonType.Normal)
              .height(32)
              .fontSize(12)
              .padding({ left: 14, right: 14 })
              .backgroundColor(this.getPalette().accentPrimarySubtle)
              .fontColor(this.getPalette().accentText)
              .border({ width: 1, color: this.getPalette().accentPrimary, radius: 6 })
              .onClick(() => {
                this.getStore().openFileFromGitPath(this.viewer.relPath);
              })
          }
        }
        .padding({ top: 4 })
      }
      .width('100%')
      .constraintSize({ maxWidth: 440 })
      .padding(20)
      .backgroundColor(this.getPalette().bgCard)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 10 })
      .alignItems(HorizontalAlign.Center)
    }
    .width('100%')
    .layoutWeight(1)
    .padding(20)
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
  }

  build() {
    Column() {
      this.buildTopToolbar();

      if (this.viewer.commitSummary.length > 0) {
        this.buildCommitSummaryStrip();
      }

      if (this.viewer.loading && this.viewer.snapshot === null) {
        Column({ space: 8 }) {
          SymbolGlyph($r('sys.symbol.clock'))
            .fontSize(26)
            .fontColor([this.getPalette().accentText])
          Text('正在读取历史快照...')
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textPrimary)
          if (this.viewer.relPath.length > 0) {
            Text(`${this.viewer.relPath} @ ${this.getShortCommitLabel()}`)
              .fontSize(11)
              .fontFamily('monospace')
              .fontColor(this.getPalette().textMuted)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
          }
        }
        .width('100%')
        .layoutWeight(1)
        .padding(20)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else if (this.viewer.snapshot === null) {
        this.buildStatusCard('NULL');
      } else if (!this.viewer.snapshot.ok) {
        this.buildStatusCard('ERROR');
      } else if (!this.viewer.snapshot.exists) {
        this.buildStatusCard('NOT_EXISTS');
      } else if (this.viewer.snapshot.isBinary) {
        this.buildStatusCard('BINARY');
      } else if (this.viewer.snapshot.oversize) {
        this.buildStatusCard('OVERSIZE');
      } else {
        // Inline reloading notice if switching commits while displaying an existing snapshot
        if (this.viewer.loading) {
          Row({ space: 6 }) {
            SymbolGlyph($r('sys.symbol.clock'))
              .fontSize(12)
              .fontColor([this.getPalette().bannerInfoText])
            Text(`正在读取历史快照 @ ${this.getShortCommitLabel()}...`)
              .fontSize(11)
              .fontColor(this.getPalette().bannerInfoText)
          }
          .width('100%')
          .padding({ left: 10, right: 10, top: 5, bottom: 5 })
          .backgroundColor(this.getPalette().bannerInfoBg)
          .border({ width: { bottom: 1 }, color: this.getPalette().bannerInfoBorder })
          .transition(createTopBannerTransition())
        }

        if (this.searchVisible) {
          this.buildInlineSearchBar();
        }

        if (this.lines.length === 0) {
          this.buildStatusCard('EMPTY');
        } else {
          // Compact column header bar
          Row() {
            Text('行号')
              .width(46)
              .fontSize(10)
              .fontColor(this.getPalette().textMuted)
              .textAlign(TextAlign.End)
              .padding({ right: 8 })
              .border({ width: { right: 1 }, color: this.getPalette().borderSubtle })

            Text(`只读快照 · ${this.lines.length} 行 · ${formatByteSize(this.viewer.snapshot.sizeBytes)}`)
              .fontSize(10)
              .fontColor(this.getPalette().textMuted)
              .padding({ left: 10, right: 10 })
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)

            if (this.viewer.focusLine > 1) {
              Text(`定位第 ${this.viewer.focusLine} 行`)
                .fontSize(10)
                .fontFamily('monospace')
                .fontColor(this.getPalette().accentText)
                .padding({ right: 10 })
            }
          }
          .width('100%')
          .height(22)
          .backgroundColor(this.getPalette().bgGutter)
          .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

          // Virtualized monospace snapshot list
          List({ scroller: this.listScroller }) {
            ForEach(
              this.lines,
              (row: BlobLineRow) => {
                ListItem() {
                  this.buildCodeLineRow(row);
                }
              },
              (row: BlobLineRow) => row.key
            )
          }
          .width('100%')
          .layoutWeight(1)
          .scrollBar(BarState.Auto)
          .contentEndOffset(this.safeBottomVp)
          .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
          .onAppear(() => {
            this.flushPendingFocusScroll(false);
          })
        }
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.getPalette().bgCanvas)
  }
}
