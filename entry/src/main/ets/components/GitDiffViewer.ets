import {
  GitDiffHunkModel,
  GitDiffInlineSpanModel,
  GitDiffLineModel,
  GitDiffViewerState,
  GitFileDiffModel
} from '../model/WorkspaceModels';
import {
  UI_KEY_GIT_DIFF_VIEWER,
  UI_KEY_SAFE_BOTTOM_VP,
  WorkspaceStore
} from '../state/WorkspaceStore';
import { LOCAL_COLOR_ANIM, createTopBannerTransition } from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

interface InlineTextSegment {
  key: string;
  text: string;
  highlight: boolean;
}

interface FlattenedDiffRow {
  key: string;
  isHunkHeader: boolean;
  hunkIndex: number;
  hunkHeader: string;
  lineKind: string;
  oldLine: number;
  newLine: number;
  displayText: string;
  hasInlineHighlights: boolean;
  segments: Array<InlineTextSegment>;
}

interface FlattenedDiffData {
  rows: Array<FlattenedDiffRow>;
  hunkRowIndices: Array<number>;
}

function expandTabs(raw: string): string {
  if (raw.indexOf('\t') < 0) {
    return raw;
  }
  return raw.split('\t').join('    ');
}

function normalizeDiffStatusCode(status: string): string {
  const trimmed: string = status.trim().toUpperCase();
  if (trimmed.length === 0) {
    return 'M';
  }
  return trimmed.substring(0, 1);
}

function getDiffStatusColor(status: string, palette: ThemePalette): string {
  const code: string = normalizeDiffStatusCode(status);
  if (code === 'A') {
    return palette.gitStatusAdded;
  }
  if (code === 'D') {
    return palette.gitStatusDeleted;
  }
  if (code === 'R' || code === 'C' || code === 'T') {
    return palette.gitStatusRenamed;
  }
  if (code === 'U' || code === '?') {
    return palette.gitStatusUntracked;
  }
  if (code === 'M') {
    return palette.gitStatusModified;
  }
  return palette.textSecondary;
}

/**
 * Slices `text` by exact UTF-16 column indices emitted by Rust `git_ffi::diff`
 * (`encode_utf16()`), then expands `\t` within each segment so highlight bounds
 * remain exact even for CJK and surrogate-pair characters.
 */
function buildInlineSegments(
  text: string,
  inlineSpans: Array<GitDiffInlineSpanModel>,
  lineKey: string
): Array<InlineTextSegment> {
  if (text.length === 0) {
    const emptySeg: InlineTextSegment = {
      key: `${lineKey}:empty`,
      text: ' ',
      highlight: false
    };
    return [emptySeg];
  }

  if (inlineSpans.length === 0) {
    const wholeSeg: InlineTextSegment = {
      key: `${lineKey}:0`,
      text: expandTabs(text),
      highlight: false
    };
    return [wholeSeg];
  }

  const sortedSpans: Array<GitDiffInlineSpanModel> = inlineSpans.slice();
  sortedSpans.sort((a: GitDiffInlineSpanModel, b: GitDiffInlineSpanModel) => {
    if (a.startCol !== b.startCol) {
      return a.startCol - b.startCol;
    }
    return a.endCol - b.endCol;
  });

  const segments: Array<InlineTextSegment> = [];
  const textLen: number = text.length;
  let cursor: number = 0;
  let segCounter: number = 0;

  for (let i = 0; i < sortedSpans.length; i++) {
    const span: GitDiffInlineSpanModel = sortedSpans[i];
    const clampedStart: number = Math.max(cursor, Math.min(span.startCol, textLen));
    const clampedEnd: number = Math.max(clampedStart, Math.min(span.endCol, textLen));

    if (clampedStart > cursor) {
      segments.push({
        key: `${lineKey}:p:${segCounter}`,
        text: expandTabs(text.substring(cursor, clampedStart)),
        highlight: false
      });
      segCounter++;
    }

    if (clampedEnd > clampedStart) {
      segments.push({
        key: `${lineKey}:h:${segCounter}`,
        text: expandTabs(text.substring(clampedStart, clampedEnd)),
        highlight: true
      });
      segCounter++;
    }

    cursor = clampedEnd;
  }

  if (cursor < textLen) {
    segments.push({
      key: `${lineKey}:t:${segCounter}`,
      text: expandTabs(text.substring(cursor, textLen)),
      highlight: false
    });
  }

  if (segments.length === 0) {
    segments.push({
      key: `${lineKey}:fallback`,
      text: expandTabs(text),
      highlight: false
    });
  }

  return segments;
}

function flattenDiffModel(diff: GitFileDiffModel | null): FlattenedDiffData {
  const rows: Array<FlattenedDiffRow> = [];
  const hunkRowIndices: Array<number> = [];

  if (diff === null || !diff.ok || diff.isBinary) {
    const empty: FlattenedDiffData = {
      rows: rows,
      hunkRowIndices: hunkRowIndices
    };
    return empty;
  }

  const hunks: Array<GitDiffHunkModel> = diff.hunks;
  for (let h = 0; h < hunks.length; h++) {
    const hunk: GitDiffHunkModel = hunks[h];
    hunkRowIndices.push(rows.length);
    rows.push({
      key: `hunk:${h}:${hunk.header}`,
      isHunkHeader: true,
      hunkIndex: h,
      hunkHeader: hunk.header,
      lineKind: 'H',
      oldLine: hunk.oldStart,
      newLine: hunk.newStart,
      displayText: hunk.header,
      hasInlineHighlights: false,
      segments: []
    });

    const lines: Array<GitDiffLineModel> = hunk.lines;
    for (let l = 0; l < lines.length; l++) {
      const line: GitDiffLineModel = lines[l];
      const lineKey: string = `line:${h}:${l}:${line.kind}:${line.oldLine}:${line.newLine}`;
      const hasInline: boolean = line.inlineSpans.length > 0 && line.text.length > 0;
      const segs: Array<InlineTextSegment> = hasInline
        ? buildInlineSegments(line.text, line.inlineSpans, lineKey)
        : [];
      const plainText: string = line.text.length > 0 ? expandTabs(line.text) : ' ';

      rows.push({
        key: lineKey,
        isHunkHeader: false,
        hunkIndex: h,
        hunkHeader: '',
        lineKind: line.kind,
        oldLine: line.oldLine,
        newLine: line.newLine,
        displayText: plainText,
        hasInlineHighlights: hasInline,
        segments: segs
      });
    }
  }

  const result: FlattenedDiffData = {
    rows: rows,
    hunkRowIndices: hunkRowIndices
  };
  return result;
}

@Component
export struct GitDiffViewer {
  @Prop isCompact: boolean = false;
  @StorageLink(UI_KEY_SAFE_BOTTOM_VP) safeBottomVp: number = 0;

  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_GIT_DIFF_VIEWER) @Watch('onViewerChanged') viewer: GitDiffViewerState = {
    visible: false,
    loading: false,
    sourceKind: 'WORKING',
    title: '',
    subtitle: '',
    relPath: '',
    commitOid: '',
    baseRef: '',
    targetRef: '',
    contextLines: 3,
    diff: null,
    activeHunkIndex: 0
  };

  @State softWrap: boolean = true;
  @State flattenedRows: Array<FlattenedDiffRow> = [];
  @State hunkRowIndices: Array<number> = [];

  private listScroller: ListScroller = new ListScroller();
  private lastDiffRef: GitFileDiffModel | null = null;
  private lastScrolledHunkIndex: number = -1;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  aboutToAppear(): void {
    this.syncFlattenedDiff(true);
  }

  onViewerChanged(): void {
    this.syncFlattenedDiff(false);
  }

  private syncFlattenedDiff(initialMount: boolean): void {
    const diffChanged: boolean = initialMount || this.viewer.diff !== this.lastDiffRef;
    if (diffChanged) {
      const flattened: FlattenedDiffData = flattenDiffModel(this.viewer.diff);
      this.flattenedRows = flattened.rows;
      this.hunkRowIndices = flattened.hunkRowIndices;
      this.lastDiffRef = this.viewer.diff;
      this.lastScrolledHunkIndex = this.viewer.activeHunkIndex;
      if (this.flattenedRows.length > 0) {
        const targetIndex: number = this.resolveHunkRowIndex(this.viewer.activeHunkIndex);
        this.scrollListToRow(targetIndex, false);
      }
      return;
    }

    if (this.viewer.activeHunkIndex !== this.lastScrolledHunkIndex) {
      this.lastScrolledHunkIndex = this.viewer.activeHunkIndex;
      const targetIndex: number = this.resolveHunkRowIndex(this.viewer.activeHunkIndex);
      if (targetIndex >= 0) {
        this.scrollListToRow(targetIndex, true);
      }
    }
  }

  private resolveHunkRowIndex(hunkIdx: number): number {
    if (this.hunkRowIndices.length === 0) {
      return 0;
    }
    const clamped: number = Math.max(
      0,
      Math.min(hunkIdx, this.hunkRowIndices.length - 1)
    );
    return this.hunkRowIndices[clamped];
  }

  private scrollListToRow(rowIndex: number, smooth: boolean): void {
    if (rowIndex < 0 || rowIndex >= this.flattenedRows.length) {
      return;
    }
    try {
      this.listScroller.scrollToIndex(rowIndex, smooth, ScrollAlign.START);
    } catch (_err) {
      // List controller may not yet be attached while transitioning from loading state
    }
  }

  private handleStepHunk(delta: number): void {
    if (this.hunkRowIndices.length === 0) {
      return;
    }
    const prevIdx: number = this.viewer.activeHunkIndex;
    this.getStore().stepGitDiffHunk(delta);
    // If there is only 1 hunk (or index stays same), still scroll directly to it
    if (this.hunkRowIndices.length === 1 || this.viewer.activeHunkIndex === prevIdx) {
      const rowIdx: number = this.resolveHunkRowIndex(this.viewer.activeHunkIndex);
      this.scrollListToRow(rowIdx, true);
    }
  }

  private getDisplayFilePath(): string {
    const diff: GitFileDiffModel | null = this.viewer.diff;
    if (diff !== null && diff.oldPath.length > 0 && diff.oldPath !== diff.path) {
      return `${diff.oldPath} → ${diff.path}`;
    }
    if (diff !== null && diff.path.length > 0) {
      return diff.path;
    }
    if (this.viewer.relPath.length > 0) {
      return this.viewer.relPath;
    }
    return this.viewer.title;
  }

  private getSourceSubtitle(): string {
    if (this.viewer.subtitle.length > 0) {
      return this.viewer.subtitle;
    }
    if (this.viewer.sourceKind === 'WORKING') {
      return '工作区 vs HEAD';
    }
    if (this.viewer.sourceKind === 'COMMIT') {
      const shortOid: string = this.viewer.commitOid.length > 7
        ? this.viewer.commitOid.substring(0, 7)
        : this.viewer.commitOid;
      return shortOid.length > 0 ? `提交 ${shortOid}` : '提交差异';
    }
    return `${this.viewer.baseRef} .. ${this.viewer.targetRef}`;
  }

  private getActiveStatusCode(): string {
    if (this.viewer.diff !== null && this.viewer.diff.status.length > 0) {
      return normalizeDiffStatusCode(this.viewer.diff.status);
    }
    return 'M';
  }

  private getHunkCounterLabel(): string {
    const count: number = this.hunkRowIndices.length;
    if (count === 0) {
      return 'Hunk 0/0';
    }
    const clamped: number = Math.max(0, Math.min(this.viewer.activeHunkIndex, count - 1));
    return `Hunk ${clamped + 1}/${count}`;
  }

  private getRowBackgroundColor(lineKind: string, palette: ThemePalette): string {
    if (lineKind === '+') {
      return palette.diffAddBg;
    }
    if (lineKind === '-') {
      return palette.diffDelBg;
    }
    return palette.bgCanvas;
  }

  private getGutterBackgroundColor(lineKind: string, palette: ThemePalette): string {
    if (lineKind === '+') {
      return palette.diffAddGutterBg;
    }
    if (lineKind === '-') {
      return palette.diffDelGutterBg;
    }
    return palette.bgGutter;
  }

  private getInlineHighlightColor(
    lineKind: string,
    palette: ThemePalette
  ): ResourceColor {
    if (lineKind === '+') {
      return palette.diffAddInlineBg;
    }
    if (lineKind === '-') {
      return palette.diffDelInlineBg;
    }
    return Color.Transparent;
  }

  private getPrefixColor(lineKind: string, palette: ThemePalette): string {
    if (lineKind === '+') {
      return palette.diffAddText;
    }
    if (lineKind === '-') {
      return palette.diffDelText;
    }
    return palette.gutterText;
  }

  private canOpenSnapshotFromDiff(): boolean {
    if (
      this.viewer.relPath.length === 0 ||
      this.viewer.diff === null ||
      !this.viewer.diff.ok
    ) {
      return false;
    }
    const statusCode: string = normalizeDiffStatusCode(this.viewer.diff.status);
    if (statusCode === 'D') {
      return false;
    }
    if (this.viewer.sourceKind === 'COMMIT') {
      return this.viewer.commitOid.length > 0;
    }
    if (this.viewer.sourceKind === 'REF_COMPARE') {
      return this.viewer.targetRef.length > 0;
    }
    return false;
  }

  private canOpenBlameFromDiff(): boolean {
    if (
      this.viewer.relPath.length === 0 ||
      this.viewer.diff === null ||
      !this.viewer.diff.ok
    ) {
      return false;
    }
    const statusCode: string = normalizeDiffStatusCode(this.viewer.diff.status);
    if (this.viewer.sourceKind === 'COMMIT') {
      return this.viewer.commitOid.length > 0 && statusCode !== 'D';
    }
    if (this.viewer.sourceKind === 'WORKING') {
      return statusCode !== 'U' && statusCode !== '?' && statusCode !== 'A';
    }
    return false;
  }

  @Builder
  private buildToolbarActionControls() {
    Row({ space: 6 }) {
      // Hunk navigation group
      if (this.hunkRowIndices.length > 0) {
        Row({ space: 2 }) {
          Button() {
            SymbolGlyph($r('sys.symbol.chevron_up'))
              .fontSize(13)
              .fontColor([this.getPalette().textPrimary])
          }
          .type(ButtonType.Normal)
          .width(26)
          .height(26)
          .padding(0)
          .backgroundColor(this.getPalette().bgCard)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
          .onClick(() => {
            this.handleStepHunk(-1);
          })

          Text(this.getHunkCounterLabel())
            .fontSize(10)
            .fontFamily('monospace')
            .fontColor(this.getPalette().textSecondary)
            .padding({ left: 4, right: 4 })

          Button() {
            SymbolGlyph($r('sys.symbol.chevron_down'))
              .fontSize(13)
              .fontColor([this.getPalette().textPrimary])
          }
          .type(ButtonType.Normal)
          .width(26)
          .height(26)
          .padding(0)
          .backgroundColor(this.getPalette().bgCard)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
          .onClick(() => {
            this.handleStepHunk(1);
          })
        }
      }

      // Context lines toggle pill (3 <-> 6)
      Button(`上下文 ${this.viewer.contextLines}行`)
        .type(ButtonType.Normal)
        .height(26)
        .fontSize(10)
        .padding({ left: 7, right: 7 })
        .backgroundColor(
          this.viewer.contextLines > 3
            ? this.getPalette().accentPrimarySubtle
            : this.getPalette().bgCard
        )
        .fontColor(
          this.viewer.contextLines > 3
            ? this.getPalette().accentText
            : this.getPalette().textPrimary
        )
        .border({
          width: 1,
          color: this.viewer.contextLines > 3
            ? this.getPalette().accentPrimary
            : this.getPalette().borderSubtle,
          radius: 5
        })
        .enabled(!this.viewer.loading)
        .animation(LOCAL_COLOR_ANIM)
        .onClick(() => {
          const nextContext: number = this.viewer.contextLines === 3 ? 6 : 3;
          this.getStore().changeGitDiffContextLines(nextContext);
        })

      // Soft wrap toggle pill
      Button(this.softWrap ? '换行:开' : '换行:关')
        .type(ButtonType.Normal)
        .height(26)
        .fontSize(10)
        .padding({ left: 7, right: 7 })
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

      // Historical snapshot button (Commit / Ref Compare non-deleted files)
      if (this.canOpenSnapshotFromDiff()) {
        Button('快照')
          .type(ButtonType.Normal)
          .height(26)
          .fontSize(10)
          .fontWeight(FontWeight.Medium)
          .padding({ left: 7, right: 7 })
          .backgroundColor(this.getPalette().bgCard)
          .fontColor(this.getPalette().accentText)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
          .onClick(() => {
            if (this.viewer.sourceKind === 'COMMIT') {
              this.getStore().openGitBlobSnapshot(
                this.viewer.commitOid,
                this.viewer.relPath,
                ''
              );
            } else if (this.viewer.sourceKind === 'REF_COMPARE') {
              this.getStore().openGitBlobSnapshot(
                this.viewer.targetRef,
                this.viewer.relPath,
                ''
              );
            }
          })
      }

      // Line-level Git Blame button (Commit non-deleted / Working tracked non-added files)
      if (this.canOpenBlameFromDiff()) {
        Button('Blame')
          .type(ButtonType.Normal)
          .height(26)
          .fontSize(10)
          .fontWeight(FontWeight.Medium)
          .padding({ left: 7, right: 7 })
          .backgroundColor(this.getPalette().bgCard)
          .fontColor(this.getPalette().accentText)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
          .onClick(() => {
            if (this.viewer.sourceKind === 'COMMIT') {
              this.getStore().openGitBlameViewer(
                this.viewer.relPath,
                this.viewer.commitOid
              );
            } else {
              this.getStore().openGitBlameViewer(this.viewer.relPath, '');
            }
          })
      }

      // Open source button
      Button() {
        Row({ space: 4 }) {
          SymbolGlyph($r('sys.symbol.doc_plaintext'))
            .fontSize(12)
            .fontColor([this.getPalette().accentText])
          Text('打开源码')
            .fontSize(10)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().accentText)
        }
        .padding({ left: 7, right: 7 })
      }
      .type(ButtonType.Normal)
      .height(26)
      .backgroundColor(this.getPalette().accentPrimarySubtle)
      .border({ width: 1, color: this.getPalette().accentPrimary, radius: 5 })
      .enabled(this.viewer.relPath.length > 0)
      .onClick(() => {
        this.getStore().openFileFromGitPath(this.viewer.relPath);
      })
    }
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
          this.getStore().closeGitDiffViewer();
        })

        // Status badge
        Text(this.getActiveStatusCode())
          .fontSize(10)
          .fontWeight(FontWeight.Bold)
          .fontFamily('monospace')
          .fontColor(getDiffStatusColor(this.getActiveStatusCode(), this.getPalette()))
          .width(20)
          .height(20)
          .textAlign(TextAlign.Center)
          .backgroundColor(this.getPalette().bgCard)
          .border({
            width: 1,
            color: getDiffStatusColor(this.getActiveStatusCode(), this.getPalette()),
            radius: 4
          })

        // File path & source subtitle + stats
        Column({ space: 2 }) {
          Text(this.getDisplayFilePath())
            .fontSize(12)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.getPalette().textPrimary)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .width('100%')

          Row({ space: 8 }) {
            Text(this.getSourceSubtitle())
              .fontSize(10)
              .fontColor(this.getPalette().textSecondary)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)

            if (this.viewer.diff !== null && !this.viewer.diff.isBinary && this.viewer.diff.ok) {
              Text(`+${this.viewer.diff.additions}`)
                .fontSize(10)
                .fontFamily('monospace')
                .fontWeight(FontWeight.Bold)
                .fontColor(this.getPalette().diffAddText)

              Text(`-${this.viewer.diff.deletions}`)
                .fontSize(10)
                .fontFamily('monospace')
                .fontWeight(FontWeight.Bold)
                .fontColor(this.getPalette().diffDelText)
            }
          }
          .width('100%')
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        if (!this.isCompact) {
          this.buildToolbarActionControls();
        }
      }
      .width('100%')

      if (this.isCompact) {
        Scroll() {
          this.buildToolbarActionControls();
        }
        .scrollable(ScrollDirection.Horizontal)
        .scrollBar(BarState.Off)
        .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
        .width('100%')
        .padding({ top: 4 })
        .border({ width: { top: 1 }, color: this.getPalette().borderSubtle })
      }
    }
    .width('100%')
    .padding({ left: 10, right: 10, top: 7, bottom: 7 })
    .backgroundColor(this.getPalette().bgRailAndTabbar)
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
  }

  @Builder
  private buildHunkHeaderRow(row: FlattenedDiffRow) {
    Row({ space: 8 }) {
      Column()
        .width(3)
        .height('100%')
        .backgroundColor(
          row.hunkIndex === this.viewer.activeHunkIndex
            ? this.getPalette().accentPrimary
            : Color.Transparent
        )

      Text(row.hunkHeader)
        .fontSize(11)
        .fontFamily('monospace')
        .fontWeight(FontWeight.Medium)
        .fontColor(this.getPalette().diffHunkText)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .layoutWeight(1)

      Text(`#${row.hunkIndex + 1}`)
        .fontSize(10)
        .fontFamily('monospace')
        .fontColor(
          row.hunkIndex === this.viewer.activeHunkIndex
            ? this.getPalette().accentText
            : this.getPalette().textMuted
        )
        .padding({ right: 8 })
    }
    .width('100%')
    .height(26)
    .backgroundColor(this.getPalette().diffHunkBg)
    .border({
      width: { top: 1, bottom: 1 },
      color: row.hunkIndex === this.viewer.activeHunkIndex
        ? this.getPalette().accentPrimary
        : this.getPalette().borderSubtle
    })
  }

  @Builder
  private buildDiffCodeLineRow(row: FlattenedDiffRow) {
    Row() {
      // Old line number column (sits on outer Row's gutter background)
      Text(row.oldLine > 0 ? `${row.oldLine}` : '')
        .width(this.isCompact ? 34 : 38)
        .fontSize(11)
        .fontFamily('monospace')
        .fontColor(this.getPalette().gutterText)
        .textAlign(TextAlign.End)
        .padding({ right: 5, top: 2, bottom: 2 })

      // New line number column
      Text(row.newLine > 0 ? `${row.newLine}` : '')
        .width(this.isCompact ? 34 : 38)
        .fontSize(11)
        .fontFamily('monospace')
        .fontColor(this.getPalette().gutterText)
        .textAlign(TextAlign.End)
        .padding({ right: 6, top: 2, bottom: 2 })

      // Prefix + Code content container (full wrapped height + continuous left divider)
      Row() {
        Text(row.lineKind === '+' ? '+' : (row.lineKind === '-' ? '-' : ' '))
          .width(18)
          .fontSize(12)
          .fontFamily('monospace')
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPrefixColor(row.lineKind, this.getPalette()))
          .textAlign(TextAlign.Center)
          .padding({ top: 1, bottom: 1 })

        if (row.hasInlineHighlights) {
          Text() {
            ForEach(
              row.segments,
              (seg: InlineTextSegment) => {
                Span(seg.text)
                  .fontColor(this.getPalette().codeText)
                  .textBackgroundStyle({
                    color: seg.highlight
                      ? this.getInlineHighlightColor(row.lineKind, this.getPalette())
                      : Color.Transparent,
                    radius: 2
                  })
              },
              (seg: InlineTextSegment) => seg.key
            )
          }
          .fontSize(this.isCompact ? 12 : 12.5)
          .fontFamily('monospace')
          .lineHeight(18)
          .wordBreak(WordBreak.BREAK_ALL)
          .maxLines(this.softWrap ? 10000 : 1)
          .textOverflow({
            overflow: this.softWrap ? TextOverflow.None : TextOverflow.Ellipsis
          })
          .layoutWeight(1)
          .padding({ left: 2, right: 10, top: 2, bottom: 2 })
        } else {
          Text(row.displayText)
            .fontSize(this.isCompact ? 12 : 12.5)
            .fontFamily('monospace')
            .fontColor(this.getPalette().codeText)
            .lineHeight(18)
            .wordBreak(WordBreak.BREAK_ALL)
            .maxLines(this.softWrap ? 10000 : 1)
            .textOverflow({
              overflow: this.softWrap ? TextOverflow.None : TextOverflow.Ellipsis
            })
            .layoutWeight(1)
            .padding({ left: 2, right: 10, top: 2, bottom: 2 })
        }
      }
      .layoutWeight(1)
      .constraintSize({ minHeight: 22 })
      .alignItems(VerticalAlign.Top)
      .backgroundColor(
        this.getRowBackgroundColor(row.lineKind, this.getPalette())
      )
      .border({ width: { left: 1 }, color: this.getPalette().borderSubtle })
    }
    .width('100%')
    .constraintSize({ minHeight: 22 })
    .alignItems(VerticalAlign.Top)
    .backgroundColor(
      this.getGutterBackgroundColor(row.lineKind, this.getPalette())
    )
  }

  @Builder
  private buildBinaryFileCard(diff: GitFileDiffModel) {
    Column({ space: 10 }) {
      SymbolGlyph($r('sys.symbol.info_circle'))
        .fontSize(28)
        .fontColor([this.getPalette().badgeSandboxText])
      Text('二进制文件无法展示文本差异')
        .fontSize(14)
        .fontWeight(FontWeight.Bold)
        .fontColor(this.getPalette().textPrimary)
      Text(this.getDisplayFilePath())
        .fontSize(12)
        .fontFamily('monospace')
        .fontColor(this.getPalette().textSecondary)
        .textAlign(TextAlign.Center)
      if (diff.oldOid.length > 0 || diff.newOid.length > 0) {
        Text(
          `${diff.oldOid.length > 7 ? diff.oldOid.substring(0, 7) : (diff.oldOid || '0000000')} → ${diff.newOid.length > 7 ? diff.newOid.substring(0, 7) : (diff.newOid || '0000000')}`
        )
          .fontSize(11)
          .fontFamily('monospace')
          .fontColor(this.getPalette().textMuted)
      }
      Button('返回代码视图')
        .type(ButtonType.Normal)
        .height(32)
        .fontSize(12)
        .padding({ left: 16, right: 16 })
        .backgroundColor(this.getPalette().accentPrimarySubtle)
        .fontColor(this.getPalette().accentText)
        .border({ width: 1, color: this.getPalette().accentPrimary, radius: 6 })
        .onClick(() => {
          this.getStore().closeGitDiffViewer();
        })
    }
    .width('100%')
    .constraintSize({ maxWidth: 420 })
    .padding(20)
    .backgroundColor(this.getPalette().bgCard)
    .border({ width: 1, color: this.getPalette().borderSubtle, radius: 10 })
    .alignItems(HorizontalAlign.Center)
  }

  build() {
    Column() {
      this.buildTopToolbar();

      if (this.viewer.loading && this.viewer.diff === null) {
        Column({ space: 8 }) {
          SymbolGlyph($r('sys.symbol.clock'))
            .fontSize(26)
            .fontColor([this.getPalette().accentText])
          Text('正在计算统一差异...')
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textPrimary)
          if (this.viewer.relPath.length > 0) {
            Text(this.viewer.relPath)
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
      } else if (this.viewer.diff === null) {
        Column({ space: 8 }) {
          Text('暂无可展示的文件差异')
            .fontSize(13)
            .fontColor(this.getPalette().textMuted)
        }
        .width('100%')
        .layoutWeight(1)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else if (!this.viewer.diff.ok) {
        Column({ space: 10 }) {
          SymbolGlyph($r('sys.symbol.warning'))
            .fontSize(26)
            .fontColor([this.getPalette().bannerDangerText])
          Text('读取文件差异失败')
            .fontSize(14)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.getPalette().textPrimary)
          Text(
            this.viewer.diff.errorMessage.length > 0
              ? this.viewer.diff.errorMessage
              : '无法解析所选文件的 Git 对象或工作区内容'
          )
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
            .textAlign(TextAlign.Center)
            .lineHeight(18)
          Button('返回代码')
            .type(ButtonType.Normal)
            .height(32)
            .fontSize(12)
            .padding({ left: 16, right: 16 })
            .backgroundColor(this.getPalette().bgCard)
            .fontColor(this.getPalette().textPrimary)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
            .onClick(() => {
              this.getStore().closeGitDiffViewer();
            })
        }
        .width('100%')
        .layoutWeight(1)
        .padding(24)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else if (this.viewer.diff.isBinary) {
        Column() {
          this.buildBinaryFileCard(this.viewer.diff);
        }
        .width('100%')
        .layoutWeight(1)
        .padding(20)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else if (this.flattenedRows.length === 0) {
        Column({ space: 8 }) {
          SymbolGlyph($r('sys.symbol.checkmark'))
            .fontSize(26)
            .fontColor([this.getPalette().gitStatusAdded])
          Text('该文件无文本差异')
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textPrimary)
          Text('基准版本与目标版本文本内容完全一致。')
            .fontSize(11)
            .fontColor(this.getPalette().textMuted)
        }
        .width('100%')
        .layoutWeight(1)
        .padding(20)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else {
        // Inline reloading notice when changing context lines
        if (this.viewer.loading) {
          Row({ space: 6 }) {
            SymbolGlyph($r('sys.symbol.clock'))
              .fontSize(12)
              .fontColor([this.getPalette().bannerInfoText])
            Text(`正在重新计算上下文 (${this.viewer.contextLines} 行)...`)
              .fontSize(11)
              .fontColor(this.getPalette().bannerInfoText)
          }
          .width('100%')
          .padding({ left: 10, right: 10, top: 5, bottom: 5 })
          .backgroundColor(this.getPalette().bannerInfoBg)
          .border({ width: { bottom: 1 }, color: this.getPalette().bannerInfoBorder })
          .transition(createTopBannerTransition())
        }

        // Truncation warning banner
        if (this.viewer.diff.truncated) {
          Row({ space: 6 }) {
            SymbolGlyph($r('sys.symbol.warning'))
              .fontSize(13)
              .fontColor([this.getPalette().bannerWarnText])
            Text('文件内容较大或变更行数超出移动端渲染上限，已自动截断显示前段差异。')
              .fontSize(11)
              .fontColor(this.getPalette().bannerWarnText)
              .layoutWeight(1)
              .lineHeight(15)
          }
          .width('100%')
          .padding({ left: 10, right: 10, top: 6, bottom: 6 })
          .backgroundColor(this.getPalette().bannerWarnBg)
          .border({ width: { bottom: 1 }, color: this.getPalette().bannerWarnBorder })
          .transition(createTopBannerTransition())
        }

        // Compact gutter column header legend
        Row() {
          Text('旧行')
            .width(this.isCompact ? 34 : 38)
            .fontSize(10)
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.End)
            .padding({ right: 5 })
          Text('新行')
            .width(this.isCompact ? 34 : 38)
            .fontSize(10)
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.End)
            .padding({ right: 6 })
            .border({ width: { right: 1 }, color: this.getPalette().borderSubtle })
          Text('统一差异 (Unified Diff)')
            .fontSize(10)
            .fontColor(this.getPalette().textMuted)
            .padding({ left: 10 })
            .layoutWeight(1)
        }
        .width('100%')
        .height(22)
        .backgroundColor(this.getPalette().bgGutter)
        .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

        // Virtualized unified diff rows
        List({ scroller: this.listScroller }) {
          ForEach(
            this.flattenedRows,
            (row: FlattenedDiffRow) => {
              ListItem() {
                if (row.isHunkHeader) {
                  this.buildHunkHeaderRow(row);
                } else {
                  this.buildDiffCodeLineRow(row);
                }
              }
            },
            (row: FlattenedDiffRow) => row.key
          )
        }
        .width('100%')
        .layoutWeight(1)
        .scrollBar(BarState.Auto)
        .contentEndOffset(this.safeBottomVp)
        .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.getPalette().bgCanvas)
  }
}
