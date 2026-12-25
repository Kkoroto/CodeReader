import {
  GitBlameFileModel,
  GitBlameRangeModel,
  GitBlameViewerState
} from '../model/WorkspaceModels';
import {
  UI_KEY_GIT_BLAME_VIEWER,
  UI_KEY_SAFE_BOTTOM_VP,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  LOCAL_COLOR_ANIM,
  createTopBannerTransition
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

type BlameStateCardKind = 'ERROR' | 'BINARY' | 'OVERSIZE' | 'NULL' | 'EMPTY';

interface BlameDisplayRow {
  key: string;
  lineNum: number;
  codeText: string;
  commitOid: string;
  shortOid: string;
  authorName: string;
  authorEmail: string;
  authorTimeSec: number;
  summary: string;
  origStartLine: number;
  isRangeFirstLine: boolean;
  isBoundary: boolean;
  heatLevel: number;
  compactDate: string;
}

interface BlameBuildResult {
  rows: Array<BlameDisplayRow>;
  uniqueCommitCount: number;
  commitMetaMap: Map<string, GitBlameRangeModel>;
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

function padTwoDigits(val: number): string {
  return val < 10 ? `0${val}` : `${val}`;
}

function isNullOid(oid: string): boolean {
  const trimmed: string = oid.trim();
  if (trimmed.length === 0) {
    return true;
  }
  for (let i = 0; i < trimmed.length; i++) {
    if (trimmed.charAt(i) !== '0') {
      return false;
    }
  }
  return true;
}

function isBoundaryRange(range: GitBlameRangeModel): boolean {
  if (range.authorTimeSec === 0 && range.authorName === 'Boundary') {
    return true;
  }
  return isNullOid(range.oid);
}

function formatBlameDateCompact(epochSec: number, currentYear: number): string {
  if (epochSec <= 0) {
    return '';
  }
  const date: Date = new Date(epochSec * 1000);
  const year: number = date.getFullYear();
  const month: string = padTwoDigits(date.getMonth() + 1);
  const day: string = padTwoDigits(date.getDate());
  if (year === currentYear) {
    return `${month}-${day}`;
  }
  const yy: string = padTwoDigits(year % 100);
  return `${yy}-${month}-${day}`;
}

function formatBlameDateFull(epochSec: number): string {
  if (epochSec <= 0) {
    return '未知时间';
  }
  const date: Date = new Date(epochSec * 1000);
  const year: number = date.getFullYear();
  const month: string = padTwoDigits(date.getMonth() + 1);
  const day: string = padTwoDigits(date.getDate());
  const hour: string = padTwoDigits(date.getHours());
  const minute: string = padTwoDigits(date.getMinutes());
  return `${year}-${month}-${day} ${hour}:${minute}`;
}

function computeRecencyHeatLevel(
  authorTimeSec: number,
  isBoundary: boolean,
  minTimeSec: number,
  maxTimeSec: number
): number {
  if (isBoundary || authorTimeSec <= 0 || maxTimeSec <= 0) {
    return 0;
  }
  if (maxTimeSec <= minTimeSec) {
    return 3;
  }
  const ratio: number = (authorTimeSec - minTimeSec) / (maxTimeSec - minTimeSec);
  if (ratio >= 0.75) {
    return 3;
  }
  if (ratio >= 0.45) {
    return 2;
  }
  if (ratio >= 0.18) {
    return 1;
  }
  return 0;
}

function buildBlameRows(
  blame: GitBlameFileModel | null,
  contentUtf8: string,
  dataVersion: number
): BlameBuildResult {
  const rows: Array<BlameDisplayRow> = [];
  const commitMetaMap: Map<string, GitBlameRangeModel> = new Map<string, GitBlameRangeModel>();

  if (blame === null || !blame.ok) {
    const emptyResult: BlameBuildResult = {
      rows: rows,
      uniqueCommitCount: 0,
      commitMetaMap: commitMetaMap
    };
    return emptyResult;
  }

  let rawLines: Array<string> = [];
  if (contentUtf8.length > 0) {
    rawLines = contentUtf8.split('\n');
    if (
      rawLines.length > 0 &&
      rawLines[rawLines.length - 1].length === 0 &&
      (blame.totalLines === 0 || rawLines.length > blame.totalLines)
    ) {
      rawLines.pop();
    }
    for (let i = 0; i < rawLines.length; i++) {
      if (rawLines[i].endsWith('\r')) {
        rawLines[i] = rawLines[i].substring(0, rawLines[i].length - 1);
      }
    }
  }

  const totalLines: number = Math.max(rawLines.length, blame.totalLines);
  const sortedRanges: Array<GitBlameRangeModel> = blame.ranges.slice();
  sortedRanges.sort((a: GitBlameRangeModel, b: GitBlameRangeModel) => {
    return a.startLine - b.startLine;
  });

  let minTimeSec: number = 0;
  let maxTimeSec: number = 0;
  const uniqueCommits: Set<string> = new Set<string>();

  for (let i = 0; i < sortedRanges.length; i++) {
    const r: GitBlameRangeModel = sortedRanges[i];
    const boundary: boolean = isBoundaryRange(r);
    if (r.oid.length > 0 && !commitMetaMap.has(r.oid)) {
      commitMetaMap.set(r.oid, r);
    }
    if (!boundary && r.oid.length > 0) {
      uniqueCommits.add(r.oid);
    }
    if (!boundary && r.authorTimeSec > 0) {
      if (minTimeSec === 0 || r.authorTimeSec < minTimeSec) {
        minTimeSec = r.authorTimeSec;
      }
      if (r.authorTimeSec > maxTimeSec) {
        maxTimeSec = r.authorTimeSec;
      }
    }
  }

  const currentYear: number = new Date().getFullYear();
  let rangePtr: number = 0;

  for (let lineNum = 1; lineNum <= totalLines; lineNum++) {
    while (
      rangePtr < sortedRanges.length &&
      sortedRanges[rangePtr].startLine + sortedRanges[rangePtr].lineCount <= lineNum
    ) {
      rangePtr++;
    }

    let matchedRange: GitBlameRangeModel | null = null;
    if (rangePtr < sortedRanges.length) {
      const candidate: GitBlameRangeModel = sortedRanges[rangePtr];
      if (lineNum >= candidate.startLine && lineNum < candidate.startLine + candidate.lineCount) {
        matchedRange = candidate;
      }
    }

    const sourceLine: string = lineNum - 1 < rawLines.length ? rawLines[lineNum - 1] : '';
    const expandedLine: string = expandTabs(sourceLine);
    const displayCode: string = expandedLine.length > 0 ? expandedLine : ' ';

    if (matchedRange !== null) {
      const boundary: boolean = isBoundaryRange(matchedRange);
      const isFirst: boolean = lineNum === matchedRange.startLine;
      const fallbackShort: string = matchedRange.oid.length > 7
        ? matchedRange.oid.substring(0, 7)
        : matchedRange.oid;
      const shortLabel: string = boundary
        ? '边界'
        : (matchedRange.shortOid.length > 0 ? matchedRange.shortOid : fallbackShort);
      const heat: number = computeRecencyHeatLevel(
        matchedRange.authorTimeSec,
        boundary,
        minTimeSec,
        maxTimeSec
      );
      const dateStr: string = boundary
        ? ''
        : formatBlameDateCompact(matchedRange.authorTimeSec, currentYear);

      const row: BlameDisplayRow = {
        key: `blame:${dataVersion}:${lineNum}`,
        lineNum: lineNum,
        codeText: displayCode,
        commitOid: matchedRange.oid,
        shortOid: shortLabel,
        authorName: matchedRange.authorName,
        authorEmail: matchedRange.authorEmail,
        authorTimeSec: matchedRange.authorTimeSec,
        summary: matchedRange.summary,
        origStartLine: matchedRange.origStartLine,
        isRangeFirstLine: isFirst,
        isBoundary: boundary,
        heatLevel: heat,
        compactDate: dateStr
      };
      rows.push(row);
    } else {
      const fallbackRow: BlameDisplayRow = {
        key: `blame:${dataVersion}:${lineNum}`,
        lineNum: lineNum,
        codeText: displayCode,
        commitOid: '',
        shortOid: '',
        authorName: '',
        authorEmail: '',
        authorTimeSec: 0,
        summary: '',
        origStartLine: 0,
        isRangeFirstLine: false,
        isBoundary: true,
        heatLevel: 0,
        compactDate: ''
      };
      rows.push(fallbackRow);
    }
  }

  const result: BlameBuildResult = {
    rows: rows,
    uniqueCommitCount: uniqueCommits.size,
    commitMetaMap: commitMetaMap
  };
  return result;
}

@Component
export struct GitBlameViewer {
  @Prop isCompact: boolean = false;
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_SAFE_BOTTOM_VP) safeBottomVp: number = 0;
  @StorageLink(UI_KEY_GIT_BLAME_VIEWER) @Watch('onViewerChanged') viewer: GitBlameViewerState = {
    visible: false,
    loading: false,
    revSpec: '',
    revOid: '',
    revShortOid: '',
    relPath: '',
    blame: null,
    contentUtf8: '',
    contentOversize: false,
    contentBinary: false,
    selectedCommitOid: '',
    focusLine: 0,
    errorMessage: ''
  };

  @State rows: Array<BlameDisplayRow> = [];
  @State softWrap: boolean = true;
  @State uniqueCommitCount: number = 0;
  @State selectedMeta: GitBlameRangeModel | null = null;
  @State selectedOrigStartLine: number = 0;

  private listScroller: ListScroller = new ListScroller();
  private dataVersion: number = 0;
  private lastBlameRef: GitBlameFileModel | null = null;
  private lastContentUtf8: string = '';
  private lastFocusLine: number = 0;
  private commitMetaMap: Map<string, GitBlameRangeModel> = new Map<string, GitBlameRangeModel>();
  private pendingFocusIndex: number = -1;
  private pendingScrollTimerId: number = -1;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  aboutToAppear(): void {
    this.syncBlameState(true);
  }

  aboutToDisappear(): void {
    this.clearPendingScrollTimer();
  }

  onViewerChanged(): void {
    this.syncBlameState(false);
  }

  private clearPendingScrollTimer(): void {
    if (this.pendingScrollTimerId >= 0) {
      clearTimeout(this.pendingScrollTimerId);
      this.pendingScrollTimerId = -1;
    }
  }

  private lookupCommitMeta(oid: string): GitBlameRangeModel | null {
    if (oid.length === 0) {
      return null;
    }
    const found: GitBlameRangeModel | undefined = this.commitMetaMap.get(oid);
    if (found !== undefined) {
      return found;
    }
    return null;
  }

  private syncSelectedCommitMeta(): void {
    const selOid: string = this.viewer.selectedCommitOid;
    const nextMeta: GitBlameRangeModel | null = this.lookupCommitMeta(selOid);
    this.selectedMeta = nextMeta;
    if (nextMeta === null) {
      this.selectedOrigStartLine = 0;
    } else if (this.selectedOrigStartLine <= 0) {
      this.selectedOrigStartLine = nextMeta.origStartLine;
    }
  }

  private syncBlameState(initialMount: boolean): void {
    const blameChanged: boolean =
      initialMount ||
      this.viewer.blame !== this.lastBlameRef ||
      this.viewer.contentUtf8 !== this.lastContentUtf8;

    if (blameChanged) {
      this.lastBlameRef = this.viewer.blame;
      this.lastContentUtf8 = this.viewer.contentUtf8;
      this.dataVersion++;

      if (this.viewer.contentBinary || this.viewer.contentOversize) {
        this.rows = [];
        this.uniqueCommitCount = 0;
        this.commitMetaMap = new Map<string, GitBlameRangeModel>();
        this.selectedMeta = null;
        this.selectedOrigStartLine = 0;
        this.pendingFocusIndex = -1;
        this.clearPendingScrollTimer();
        return;
      }

      const built: BlameBuildResult = buildBlameRows(
        this.viewer.blame,
        this.viewer.contentUtf8,
        this.dataVersion
      );
      this.rows = built.rows;
      this.uniqueCommitCount = built.uniqueCommitCount;
      this.commitMetaMap = built.commitMetaMap;
      this.selectedOrigStartLine = 0;
      this.syncSelectedCommitMeta();
      this.lastFocusLine = this.viewer.focusLine;

      if (this.viewer.focusLine > 1 && this.rows.length > 0) {
        this.scheduleFocusScroll(this.viewer.focusLine - 1);
      } else if (this.rows.length > 0) {
        this.pendingFocusIndex = -1;
        this.clearPendingScrollTimer();
        this.scrollListToLine(0, false, ScrollAlign.START);
      }
      return;
    }

    this.syncSelectedCommitMeta();

    if (
      this.viewer.focusLine !== this.lastFocusLine &&
      this.viewer.focusLine > 1 &&
      this.rows.length > 0
    ) {
      this.lastFocusLine = this.viewer.focusLine;
      this.scheduleFocusScroll(this.viewer.focusLine - 1);
    }
  }

  private scheduleFocusScroll(lineIdx: number): void {
    if (this.rows.length === 0) {
      return;
    }
    const clamped: number = Math.max(0, Math.min(lineIdx, this.rows.length - 1));
    this.pendingFocusIndex = clamped;
    this.scrollListToLine(clamped, false, ScrollAlign.CENTER);
    this.clearPendingScrollTimer();
    this.pendingScrollTimerId = setTimeout(() => {
      this.pendingScrollTimerId = -1;
      this.flushPendingFocusScroll(true);
    }, 60);
  }

  private flushPendingFocusScroll(clearAfter: boolean): void {
    if (this.pendingFocusIndex < 0 || this.rows.length === 0) {
      return;
    }
    const target: number = Math.max(0, Math.min(this.pendingFocusIndex, this.rows.length - 1));
    this.scrollListToLine(target, false, ScrollAlign.CENTER);
    if (clearAfter) {
      this.pendingFocusIndex = -1;
    }
  }

  private scrollListToLine(lineIdx: number, smooth: boolean, align: ScrollAlign): void {
    if (lineIdx < 0 || lineIdx >= this.rows.length) {
      return;
    }
    try {
      this.listScroller.scrollToIndex(lineIdx, smooth, align);
    } catch (_err) {
      // List may not yet be attached while transitioning from loading state
    }
  }

  private handleBlameGutterClick(row: BlameDisplayRow): void {
    if (row.commitOid.length === 0) {
      return;
    }
    if (this.viewer.selectedCommitOid === row.commitOid) {
      if (row.origStartLine > 0 && row.origStartLine !== this.selectedOrigStartLine) {
        this.selectedOrigStartLine = row.origStartLine;
        return;
      }
      this.selectedOrigStartLine = 0;
      this.getStore().selectGitBlameCommit('');
      return;
    }
    this.selectedOrigStartLine = row.origStartLine;
    this.getStore().selectGitBlameCommit(row.commitOid);
  }

  private getInspectorShortOid(): string {
    const meta: GitBlameRangeModel | null = this.selectedMeta;
    if (meta === null) {
      return '';
    }
    if (isBoundaryRange(meta)) {
      return '边界';
    }
    if (meta.shortOid.length > 0) {
      return meta.shortOid;
    }
    return meta.oid.length > 7 ? meta.oid.substring(0, 7) : meta.oid;
  }

  private isInspectorBoundary(): boolean {
    const meta: GitBlameRangeModel | null = this.selectedMeta;
    if (meta === null) {
      return true;
    }
    return isBoundaryRange(meta);
  }

  private isInspectorNullOid(): boolean {
    const meta: GitBlameRangeModel | null = this.selectedMeta;
    if (meta === null) {
      return true;
    }
    return isNullOid(meta.oid);
  }

  private getInspectorAuthorLabel(): string {
    const meta: GitBlameRangeModel | null = this.selectedMeta;
    if (meta === null) {
      return '';
    }
    if (meta.authorEmail.length > 0) {
      return `${meta.authorName} <${meta.authorEmail}>`;
    }
    return meta.authorName.length > 0 ? meta.authorName : '未知作者';
  }

  private getInspectorDateFull(): string {
    const meta: GitBlameRangeModel | null = this.selectedMeta;
    if (meta === null) {
      return '';
    }
    return formatBlameDateFull(meta.authorTimeSec);
  }

  private getInspectorOrigLine(): number {
    if (this.selectedOrigStartLine > 0) {
      return this.selectedOrigStartLine;
    }
    const meta: GitBlameRangeModel | null = this.selectedMeta;
    if (meta !== null) {
      return meta.origStartLine;
    }
    return 0;
  }

  private getInspectorSummary(): string {
    const meta: GitBlameRangeModel | null = this.selectedMeta;
    if (meta === null || meta.summary.length === 0) {
      return '(无提交说明)';
    }
    return meta.summary;
  }

  private canTraceInspectorCommitBlame(): boolean {
    const meta: GitBlameRangeModel | null = this.selectedMeta;
    if (meta === null || isNullOid(meta.oid)) {
      return false;
    }
    return meta.oid !== this.viewer.revOid;
  }

  private getRevShortDisplay(): string {
    if (this.viewer.revShortOid.length > 0) {
      return this.viewer.revShortOid;
    }
    if (this.viewer.revOid.length > 7) {
      return this.viewer.revOid.substring(0, 7);
    }
    if (this.viewer.revOid.length > 0) {
      return this.viewer.revOid;
    }
    if (this.viewer.revSpec.length > 0) {
      return this.viewer.revSpec;
    }
    return 'HEAD';
  }

  private isViewingHistoricalRev(): boolean {
    return this.viewer.revSpec.length > 0 && this.viewer.revSpec !== 'HEAD';
  }

  private getTotalLineCount(): number {
    if (this.rows.length > 0) {
      return this.rows.length;
    }
    if (this.viewer.blame !== null && this.viewer.blame.totalLines > 0) {
      return this.viewer.blame.totalLines;
    }
    return 0;
  }

  private getHeatBarColor(heatLevel: number, palette: ThemePalette): string {
    if (heatLevel >= 3) {
      return palette.accentPrimary;
    }
    if (heatLevel === 2) {
      return palette.gitStatusRenamed;
    }
    if (heatLevel === 1) {
      return palette.gitStatusAdded;
    }
    return palette.borderSubtle;
  }

  private isRowSelectedCommit(row: BlameDisplayRow, selectedCommitOid: string): boolean {
    return selectedCommitOid.length > 0 && row.commitOid === selectedCommitOid;
  }

  private resolveBlameGutterBg(
    row: BlameDisplayRow,
    selectedCommitOid: string,
    palette: ThemePalette
  ): string {
    if (this.isRowSelectedCommit(row, selectedCommitOid)) {
      return palette.accentPrimarySubtle;
    }
    return palette.bgGutter;
  }

  private resolveCodeCellBg(
    row: BlameDisplayRow,
    selectedCommitOid: string,
    focusLine: number,
    palette: ThemePalette
  ): string {
    if (this.isRowSelectedCommit(row, selectedCommitOid)) {
      return palette.accentPrimarySubtle;
    }
    if (focusLine > 0 && row.lineNum === focusLine) {
      return palette.highlightActiveLine;
    }
    return palette.bgCanvas;
  }

  private resolveLineNumColor(
    row: BlameDisplayRow,
    selectedCommitOid: string,
    focusLine: number,
    palette: ThemePalette
  ): string {
    if (
      this.isRowSelectedCommit(row, selectedCommitOid) ||
      (focusLine > 0 && row.lineNum === focusLine)
    ) {
      return palette.accentText;
    }
    return palette.gutterText;
  }

  private hasBlameError(): boolean {
    if (this.viewer.errorMessage.length > 0) {
      return true;
    }
    if (this.viewer.blame !== null && !this.viewer.blame.ok) {
      return true;
    }
    return false;
  }

  private getBlameErrorDetail(): string {
    if (this.viewer.errorMessage.length > 0) {
      return this.viewer.errorMessage;
    }
    if (this.viewer.blame !== null && this.viewer.blame.errorMessage.length > 0) {
      return this.viewer.blame.errorMessage;
    }
    return '无法解析该文件在目标版本下的 Git Blame 归属信息';
  }

  private getStateCardSymbol(kind: BlameStateCardKind): Resource {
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

  private getStateCardColor(kind: BlameStateCardKind, palette: ThemePalette): string {
    if (kind === 'ERROR') {
      return palette.bannerDangerText;
    }
    if (kind === 'OVERSIZE') {
      return palette.bannerWarnText;
    }
    if (kind === 'BINARY') {
      return palette.badgeSandboxText;
    }
    return palette.textMuted;
  }

  private getStateCardTitle(kind: BlameStateCardKind): string {
    if (kind === 'ERROR') {
      return '计算 Git Blame 失败';
    }
    if (kind === 'BINARY') {
      return '二进制文件不支持行级 Blame 显示';
    }
    if (kind === 'OVERSIZE') {
      return '文件内容超过只读加载上限';
    }
    if (kind === 'EMPTY') {
      return '空文件无 Blame 归属记录';
    }
    return '暂无可展示的 Blame 数据';
  }

  private getStateCardDetail(kind: BlameStateCardKind): string {
    if (kind === 'ERROR') {
      return this.getBlameErrorDetail();
    }
    if (kind === 'BINARY') {
      return '该文件为二进制对象，无法以文本源码逐行展示提交归属。';
    }
    if (kind === 'OVERSIZE') {
      return '历史源码体积超过内存只读保护阈值，已跳过行级 Blame 渲染。';
    }
    if (kind === 'EMPTY') {
      return '该文件在当前版本中为空（0 行）。';
    }
    return '';
  }

  private shouldShowOpenWorkingForState(kind: BlameStateCardKind): boolean {
    return kind === 'ERROR' || kind === 'OVERSIZE' || kind === 'EMPTY';
  }

  private shouldShowResetHeadForState(kind: BlameStateCardKind): boolean {
    return kind !== 'NULL';
  }

  @Builder
  private buildToolbarActions() {
    if (this.isViewingHistoricalRev()) {
      Button() {
        Row({ space: 4 }) {
          SymbolGlyph($r('sys.symbol.arrow_clockwise'))
            .fontSize(11)
            .fontColor([this.getPalette().badgeSandboxText])
          Text('回到 HEAD')
            .fontSize(10)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.getPalette().badgeSandboxText)
        }
        .padding({ left: 6, right: 6 })
      }
      .type(ButtonType.Normal)
      .height(26)
      .margin({ right: 5, bottom: this.isCompact ? 4 : 0 })
      .backgroundColor(this.getPalette().badgeSandboxBg)
      .border({ width: 1, color: this.getPalette().bannerWarnBorder, radius: 5 })
      .enabled(this.viewer.relPath.length > 0)
      .onClick(() => {
        this.getStore().openGitBlameViewer(this.viewer.relPath, '', this.viewer.focusLine);
      })
    }

    Button() {
      Row({ space: 4 }) {
        SymbolGlyph($r('sys.symbol.doc_text'))
          .fontSize(11)
          .fontColor([this.getPalette().textPrimary])
        Text('历史快照')
          .fontSize(10)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.getPalette().textPrimary)
      }
      .padding({ left: 6, right: 6 })
    }
    .type(ButtonType.Normal)
    .height(26)
    .margin({ right: 5, bottom: this.isCompact ? 4 : 0 })
    .backgroundColor(this.getPalette().bgCard)
    .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
    .enabled(this.viewer.relPath.length > 0)
    .onClick(() => {
      const targetRev: string = this.viewer.revOid.length > 0 ? this.viewer.revOid : 'HEAD';
      this.getStore().openGitBlobSnapshot(targetRev, this.viewer.relPath, '', this.viewer.focusLine);
    })

    Button() {
      Row({ space: 4 }) {
        SymbolGlyph($r('sys.symbol.doc_plaintext'))
          .fontSize(11)
          .fontColor([this.getPalette().accentText])
        Text('工作区源码')
          .fontSize(10)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.getPalette().accentText)
      }
      .padding({ left: 6, right: 6 })
    }
    .type(ButtonType.Normal)
    .height(26)
    .margin({ right: 5, bottom: this.isCompact ? 4 : 0 })
    .backgroundColor(this.getPalette().accentPrimarySubtle)
    .border({ width: 1, color: this.getPalette().accentPrimary, radius: 5 })
    .enabled(this.viewer.relPath.length > 0)
    .onClick(() => {
      this.getStore().openFileFromGitPath(this.viewer.relPath);
    })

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
          this.getStore().closeGitBlameViewer();
        })

        // Blame identity: badge + file + @rev + stats
        Column({ space: 2 }) {
          Row({ space: 6 }) {
            Text('Git Blame')
              .fontSize(9)
              .fontWeight(FontWeight.Bold)
              .fontColor(this.getPalette().accentText)
              .padding({ left: 5, right: 5, top: 2, bottom: 2 })
              .backgroundColor(this.getPalette().accentPrimarySubtle)
              .borderRadius(4)

            Text(extractFileBaseName(this.viewer.relPath))
              .fontSize(12)
              .fontWeight(FontWeight.Bold)
              .fontColor(this.getPalette().textPrimary)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)

            Text(`@ ${this.getRevShortDisplay()}`)
              .fontSize(10)
              .fontFamily('monospace')
              .fontWeight(FontWeight.Medium)
              .fontColor(
                this.isViewingHistoricalRev()
                  ? this.getPalette().badgeSandboxText
                  : this.getPalette().textSecondary
              )
              .padding({ left: 5, right: 5, top: 1, bottom: 1 })
              .backgroundColor(
                this.isViewingHistoricalRev()
                  ? this.getPalette().badgeSandboxBg
                  : this.getPalette().bgCard
              )
              .borderRadius(4)
              .maxLines(1)
          }
          .width('100%')

          Row({ space: 6 }) {
            Text(this.viewer.relPath)
              .fontSize(10)
              .fontColor(this.getPalette().textSecondary)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)

            if (this.getTotalLineCount() > 0) {
              Text(`${this.getTotalLineCount()} 行 · ${this.uniqueCommitCount} 次提交`)
                .fontSize(10)
                .fontFamily('monospace')
                .fontColor(this.getPalette().textMuted)
                .maxLines(1)
            }
          }
          .width('100%')
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        if (!this.isCompact) {
          Row() {
            this.buildToolbarActions();
          }
        }
      }
      .width('100%')

      if (this.isCompact) {
        Flex({ wrap: FlexWrap.Wrap }) {
          this.buildToolbarActions();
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
  private buildSelectedCommitInspector() {
    Column({ space: 7 }) {
      // Top metadata row + close button
      Row({ space: 6 }) {
        Text(this.getInspectorShortOid())
          .fontSize(10)
          .fontFamily('monospace')
          .fontWeight(FontWeight.Bold)
          .fontColor(
            this.isInspectorBoundary()
              ? this.getPalette().textMuted
              : this.getPalette().accentText
          )
          .padding({ left: 6, right: 6, top: 2, bottom: 2 })
          .backgroundColor(
            this.isInspectorBoundary()
              ? this.getPalette().bgRailAndTabbar
              : this.getPalette().accentPrimarySubtle
          )
          .borderRadius(4)

        Column({ space: 2 }) {
          Text(this.getInspectorAuthorLabel())
            .fontSize(11)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textPrimary)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .width('100%')

          Row({ space: 8 }) {
            Text(this.getInspectorDateFull())
              .fontSize(10)
              .fontFamily('monospace')
              .fontColor(this.getPalette().textSecondary)

            if (this.getInspectorOrigLine() > 0) {
              Text(`该区块源自提交第 ${this.getInspectorOrigLine()} 行`)
                .fontSize(10)
                .fontColor(this.getPalette().textMuted)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .layoutWeight(1)
            }
          }
          .width('100%')
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        Button() {
          SymbolGlyph($r('sys.symbol.xmark'))
            .fontSize(12)
            .fontColor([this.getPalette().textSecondary])
        }
        .type(ButtonType.Normal)
        .width(26)
        .height(26)
        .padding(0)
        .backgroundColor(this.getPalette().bgRailAndTabbar)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
        .onClick(() => {
          this.selectedOrigStartLine = 0;
          this.getStore().selectGitBlameCommit('');
        })
      }
      .width('100%')
      .alignItems(VerticalAlign.Top)

      // Commit summary line
      Text(this.getInspectorSummary())
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.getPalette().textPrimary)
        .maxLines(2)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .lineHeight(17)
        .width('100%')

      // Action buttons (wrapped cleanly on narrow screens)
      if (this.isInspectorNullOid()) {
        Text('该区块为边界或未提交基准，无对应历史提交对象可跳转。')
          .fontSize(11)
          .fontColor(this.getPalette().textMuted)
          .width('100%')
      } else {
        Flex({ wrap: FlexWrap.Wrap }) {
          Button('查看提交 Diff')
            .type(ButtonType.Normal)
            .height(26)
            .fontSize(10)
            .fontWeight(FontWeight.Medium)
            .padding({ left: 8, right: 8 })
            .margin({ right: 6, bottom: 4 })
            .backgroundColor(this.getPalette().accentPrimarySubtle)
            .fontColor(this.getPalette().accentText)
            .border({ width: 1, color: this.getPalette().accentPrimary, radius: 5 })
            .onClick(() => {
              const meta: GitBlameRangeModel | null = this.selectedMeta;
              if (meta !== null) {
                this.getStore().openCommitFileDiff(meta.oid, this.viewer.relPath);
              }
            })

          Button('提交详情')
            .type(ButtonType.Normal)
            .height(26)
            .fontSize(10)
            .fontWeight(FontWeight.Medium)
            .padding({ left: 8, right: 8 })
            .margin({ right: 6, bottom: 4 })
            .backgroundColor(this.getPalette().bgRailAndTabbar)
            .fontColor(this.getPalette().textPrimary)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
            .onClick(() => {
              const meta: GitBlameRangeModel | null = this.selectedMeta;
              if (meta !== null) {
                this.getStore().openGitCommitInSidebar(meta.oid);
              }
            })

          Button('该版本快照')
            .type(ButtonType.Normal)
            .height(26)
            .fontSize(10)
            .fontWeight(FontWeight.Medium)
            .padding({ left: 8, right: 8 })
            .margin({ right: 6, bottom: 4 })
            .backgroundColor(this.getPalette().bgRailAndTabbar)
            .fontColor(this.getPalette().textPrimary)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
            .onClick(() => {
              const meta: GitBlameRangeModel | null = this.selectedMeta;
              if (meta !== null) {
                const targetLine: number = this.getInspectorOrigLine();
                this.getStore().openGitBlobSnapshot(
                  meta.oid,
                  this.viewer.relPath,
                  meta.summary,
                  targetLine
                );
              }
            })

          if (this.canTraceInspectorCommitBlame()) {
            Button('追溯此版本 Blame')
              .type(ButtonType.Normal)
              .height(26)
              .fontSize(10)
              .fontWeight(FontWeight.Medium)
              .padding({ left: 8, right: 8 })
              .margin({ bottom: 4 })
              .backgroundColor(this.getPalette().badgeSandboxBg)
              .fontColor(this.getPalette().badgeSandboxText)
              .border({ width: 1, color: this.getPalette().bannerWarnBorder, radius: 5 })
              .onClick(() => {
                const meta: GitBlameRangeModel | null = this.selectedMeta;
                if (meta !== null) {
                  const targetLine: number = this.getInspectorOrigLine();
                  this.getStore().openGitBlameViewer(this.viewer.relPath, meta.oid, targetLine);
                }
              })
          }
        }
        .width('100%')
      }
    }
    .width('100%')
    .padding({ left: 10, right: 10, top: 8, bottom: 5 })
    .backgroundColor(this.getPalette().bgCard)
    .border({ width: { bottom: 1 }, color: this.getPalette().accentPrimary })
    .transition(createTopBannerTransition())
  }

  @Builder
  private buildBlameRow(row: BlameDisplayRow) {
    Column() {
      Row() {
        // Left blame gutter column (total 112vp compact / 196vp desktop including 3vp heat border)
        Column() {
          if (row.isRangeFirstLine) {
            if (this.isCompact) {
              Column({ space: 1 }) {
                Row({ space: 4 }) {
                  Text(row.shortOid)
                    .fontSize(9.5)
                    .fontFamily('monospace')
                    .fontWeight(FontWeight.Medium)
                    .fontColor(
                      row.isBoundary
                        ? this.getPalette().textMuted
                        : this.getPalette().accentText
                    )
                    .maxLines(1)

                  Blank()

                  if (row.compactDate.length > 0) {
                    Text(row.compactDate)
                      .fontSize(9)
                      .fontFamily('monospace')
                      .fontColor(this.getPalette().textMuted)
                      .maxLines(1)
                  }
                }
                .width('100%')
                .height(13)

                Text(row.authorName.length > 0 ? row.authorName : ' ')
                  .fontSize(9.5)
                  .fontColor(this.getPalette().textSecondary)
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
                  .height(13)
                  .width('100%')
              }
              .width('100%')
              .padding({ left: 5, right: 4, top: 2, bottom: 2 })
              .alignItems(HorizontalAlign.Start)
            } else {
              Row({ space: 5 }) {
                Text(row.shortOid)
                  .fontSize(10)
                  .fontFamily('monospace')
                  .fontWeight(FontWeight.Medium)
                  .fontColor(
                    row.isBoundary
                      ? this.getPalette().textMuted
                      : this.getPalette().accentText
                  )
                  .maxLines(1)

                Text(row.authorName)
                  .fontSize(10)
                  .fontColor(this.getPalette().textSecondary)
                  .maxLines(1)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
                  .layoutWeight(1)

                if (row.compactDate.length > 0) {
                  Text(row.compactDate)
                    .fontSize(9.5)
                    .fontFamily('monospace')
                    .fontColor(this.getPalette().textMuted)
                    .maxLines(1)
                }
              }
              .width('100%')
              .padding({ left: 6, right: 5, top: 2, bottom: 2 })
              .alignItems(VerticalAlign.Center)
            }
          }
        }
        .width(this.isCompact ? 109 : 193)
        .constraintSize({ minHeight: this.isCompact && row.isRangeFirstLine ? 32 : 22 })
        .justifyContent(FlexAlign.Start)
        .onClick(() => {
          this.handleBlameGutterClick(row);
        })

        // Line number column
        Text(`${row.lineNum}`)
          .width(this.isCompact ? 34 : 42)
          .fontSize(this.isCompact ? 10 : 11)
          .fontFamily('monospace')
          .fontWeight(
            this.isRowSelectedCommit(row, this.viewer.selectedCommitOid) ||
            (this.viewer.focusLine > 0 && row.lineNum === this.viewer.focusLine)
              ? FontWeight.Bold
              : FontWeight.Normal
          )
          .fontColor(
            this.resolveLineNumColor(
              row,
              this.viewer.selectedCommitOid,
              this.viewer.focusLine,
              this.getPalette()
            )
          )
          .textAlign(TextAlign.End)
          .padding({ right: 6, top: 2, bottom: 2 })
          .onClick(() => {
            this.handleBlameGutterClick(row);
          })

        // Monospace code column with continuous 1px left divider
        Row() {
          Text(row.codeText)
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
            .padding({ left: 8, right: 10, top: 2, bottom: 2 })
        }
        .layoutWeight(1)
        .constraintSize({ minHeight: this.isCompact && row.isRangeFirstLine ? 32 : 22 })
        .alignItems(VerticalAlign.Top)
        .backgroundColor(
          this.resolveCodeCellBg(
            row,
            this.viewer.selectedCommitOid,
            this.viewer.focusLine,
            this.getPalette()
          )
        )
        .border({ width: { left: 1 }, color: this.getPalette().borderSubtle })
      }
      .width('100%')
      .alignItems(VerticalAlign.Top)
      .backgroundColor(
        this.resolveBlameGutterBg(
          row,
          this.viewer.selectedCommitOid,
          this.getPalette()
        )
      )
      .border({
        width: { left: 3 },
        color: this.getHeatBarColor(row.heatLevel, this.getPalette())
      })
    }
    .width('100%')
    .border({
      width: { top: row.isRangeFirstLine && row.lineNum > 1 ? 1 : 0 },
      color: this.getPalette().borderSubtle
    })
  }

  @Builder
  private buildStateCard(kind: BlameStateCardKind) {
    Column() {
      Column({ space: 10 }) {
        SymbolGlyph(this.getStateCardSymbol(kind))
          .fontSize(28)
          .fontColor([this.getStateCardColor(kind, this.getPalette())])

        Text(this.getStateCardTitle(kind))
          .fontSize(14)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .textAlign(TextAlign.Center)

        if (this.getStateCardDetail(kind).length > 0) {
          Text(this.getStateCardDetail(kind))
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
            .textAlign(TextAlign.Center)
            .lineHeight(18)
        }

        if (this.viewer.relPath.length > 0) {
          Text(`${this.viewer.relPath} @ ${this.getRevShortDisplay()}`)
            .fontSize(11)
            .fontFamily('monospace')
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.Center)
            .maxLines(2)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }

        Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.Center }) {
          Button('返回代码')
            .type(ButtonType.Normal)
            .height(32)
            .fontSize(12)
            .padding({ left: 14, right: 14 })
            .margin({ right: 6, bottom: 4 })
            .backgroundColor(this.getPalette().bgRailAndTabbar)
            .fontColor(this.getPalette().textPrimary)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
            .onClick(() => {
              this.getStore().closeGitBlameViewer();
            })

          if (
            this.shouldShowResetHeadForState(kind) &&
            this.isViewingHistoricalRev() &&
            this.viewer.relPath.length > 0
          ) {
            Button('回到 HEAD')
              .type(ButtonType.Normal)
              .height(32)
              .fontSize(12)
              .padding({ left: 14, right: 14 })
              .margin({ right: 6, bottom: 4 })
              .backgroundColor(this.getPalette().badgeSandboxBg)
              .fontColor(this.getPalette().badgeSandboxText)
              .border({ width: 1, color: this.getPalette().bannerWarnBorder, radius: 6 })
              .onClick(() => {
                this.getStore().openGitBlameViewer(this.viewer.relPath, '', this.viewer.focusLine);
              })
          }

          if (this.shouldShowOpenWorkingForState(kind) && this.viewer.relPath.length > 0) {
            Button('打开工作区源码')
              .type(ButtonType.Normal)
              .height(32)
              .fontSize(12)
              .padding({ left: 14, right: 14 })
              .margin({ bottom: 4 })
              .backgroundColor(this.getPalette().accentPrimarySubtle)
              .fontColor(this.getPalette().accentText)
              .border({ width: 1, color: this.getPalette().accentPrimary, radius: 6 })
              .onClick(() => {
                this.getStore().openFileFromGitPath(this.viewer.relPath);
              })
          }
        }
        .width('100%')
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

      if (this.viewer.loading && this.rows.length === 0) {
        Column({ space: 8 }) {
          SymbolGlyph($r('sys.symbol.clock'))
            .fontSize(26)
            .fontColor([this.getPalette().accentText])
          Text('正在计算行级 Git Blame...')
            .fontSize(13)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textPrimary)
          if (this.viewer.relPath.length > 0) {
            Text(`${this.viewer.relPath} @ ${this.getRevShortDisplay()}`)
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
      } else if (this.hasBlameError()) {
        this.buildStateCard('ERROR');
      } else if (this.viewer.contentBinary) {
        this.buildStateCard('BINARY');
      } else if (this.viewer.contentOversize) {
        this.buildStateCard('OVERSIZE');
      } else if (this.viewer.blame === null) {
        this.buildStateCard('NULL');
      } else if (this.rows.length === 0) {
        this.buildStateCard('EMPTY');
      } else {
        // Inline reloading banner when switching blame revision while existing list is shown
        if (this.viewer.loading) {
          Row({ space: 6 }) {
            SymbolGlyph($r('sys.symbol.clock'))
              .fontSize(12)
              .fontColor([this.getPalette().bannerInfoText])
            Text(`正在计算目标版本 Blame @ ${this.getRevShortDisplay()}...`)
              .fontSize(11)
              .fontColor(this.getPalette().bannerInfoText)
          }
          .width('100%')
          .padding({ left: 10, right: 10, top: 5, bottom: 5 })
          .backgroundColor(this.getPalette().bannerInfoBg)
          .border({ width: { bottom: 1 }, color: this.getPalette().bannerInfoBorder })
          .transition(createTopBannerTransition())
        }

        // Docked commit inspector card when a blame commit is selected
        if (this.viewer.selectedCommitOid.length > 0 && this.selectedMeta !== null) {
          this.buildSelectedCommitInspector();
        }

        // Compact column header legend
        Row() {
          Text('提交 · 作者 · 日期')
            .width(this.isCompact ? 112 : 196)
            .fontSize(10)
            .fontColor(this.getPalette().textMuted)
            .padding({ left: 8, right: 4 })
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })

          Text('行')
            .width(this.isCompact ? 34 : 42)
            .fontSize(10)
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.End)
            .padding({ right: 6 })
            .border({ width: { right: 1 }, color: this.getPalette().borderSubtle })

          Text(
            this.isCompact
              ? '源码（点左侧栏查提交）'
              : '源码（点击左侧归属栏查看提交详情与追溯）'
          )
            .fontSize(10)
            .fontColor(this.getPalette().textMuted)
            .padding({ left: 8, right: 8 })
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .layoutWeight(1)
        }
        .width('100%')
        .height(22)
        .backgroundColor(this.getPalette().bgGutter)
        .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

        // Virtualized blame + code list
        List({ scroller: this.listScroller }) {
          ForEach(
            this.rows,
            (row: BlameDisplayRow) => {
              ListItem() {
                this.buildBlameRow(row);
              }
            },
            (row: BlameDisplayRow) => row.key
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
    .width('100%')
    .height('100%')
    .backgroundColor(this.getPalette().bgCanvas)
  }
}
