export type ProjectSourceKind =
  'IN_PLACE_AUTHORIZED' |
  'SANDBOX_DIR_COPY' |
  'SANDBOX_ZIP_EXTRACT';

export type WorkspaceMode =
  'WELCOME_IDLE' |
  'PROJECT_ACTIVE' |
  'SINGLE_FILE_MODAL';

export type LayoutBreakpoint =
  'EXPANDED' |
  'MEDIUM' |
  'COMPACT';

export type SidebarSection =
  'EXPLORER' |
  'OUTLINE' |
  'PROJECT_SEARCH' |
  'SYMBOL_SEARCH' |
  'SANDBOX_PROJECTS';

export interface ProjectDescriptor {
  projectId: string;
  displayName: string;
  sourceKind: ProjectSourceKind;
  externalUri: string;
  rootFsPath: string;
  sandboxFolderName: string;
  lastOpenedEpochMs: number;
  authValid: boolean;
}

export interface ProjectsRegistryPayload {
  version: number;
  lastActiveProjectId: string;
  projects: Array<ProjectDescriptor>;
}

export interface FoldRangeItem {
  startLine: number;
  endLine: number;
}

export interface OutlineNodeModel {
  id: string;
  name: string;
  detail: string;
  kind: string;
  startLine: number;
  endLine: number;
  startCol: number;
  children: Array<OutlineNodeModel>;
}

export interface FlattenedOutlineRow {
  key: string;
  node: OutlineNodeModel;
  depth: number;
  hasChildren: boolean;
  expanded: boolean;
  isActive: boolean;
}

export interface DocumentStructureModel {
  ok: boolean;
  docKey: string;
  language: string;
  isDataFormat: boolean;
  hasSyntaxError: boolean;
  skippedLiteMode: boolean;
  outline: Array<OutlineNodeModel>;
  foldRanges: Array<FoldRangeItem>;
}

export interface FoldMutationResult {
  ok: boolean;
  collapsedRanges: Array<FoldRangeItem>;
}

export interface ProjectSearchMatchItem {
  relPath: string;
  line: number;
  startCol: number;
  endCol: number;
  linePreview: string;
  previewMatchStartCol: number;
  previewMatchEndCol: number;
}

export interface ProjectSearchFileGroup {
  relPath: string;
  expanded: boolean;
  matches: Array<ProjectSearchMatchItem>;
}

export interface ProjectSearchResultModel {
  ok: boolean;
  cancelled: boolean;
  totalMatches: number;
  matchedFiles: number;
  truncated: boolean;
  filesScanned: number;
  items: Array<ProjectSearchMatchItem>;
}

export interface ProjectSearchState {
  query: string;
  caseSensitive: boolean;
  subDirOverride: string;
  subDirInput: string;
  subDirPickerOpen: boolean;
  availableSubDirs: Array<string>;
  loadingSubDirs: boolean;
  running: boolean;
  taskId: string;
  filesDone: number;
  filesTotal: number;
  currentFile: string;
  hasSearched: boolean;
  cancelled: boolean;
  filesScanned: number;
  totalMatches: number;
  matchedFiles: number;
  truncated: boolean;
  groups: Array<ProjectSearchFileGroup>;
}

export interface NavHistoryEntryModel {
  relPath: string;
  line: number;
  col: number;
  topLine: number;
  topLineSubPx: number;
}

export interface NavHistorySnapshotModel {
  ok: boolean;
  canGoBack: boolean;
  canGoForward: boolean;
  cursor: number;
  hasTarget: boolean;
  target: NavHistoryEntryModel | null;
  entries: Array<NavHistoryEntryModel>;
}

// ============================================================================
// Milestone M4: SQLite Semantic Index, Symbol Search (#3) & Semantic Nav
// ============================================================================

export type ProjectIndexLifecycleState = 'IDLE' | 'INDEXING' | 'READY';

export interface SemanticIndexTaskResult {
  ok: boolean;
  cancelled: boolean;
  reusedCachedIndex: boolean;
  indexedFiles: number;
  totalFiles: number;
  totalSymbols: number;
  elapsedMs: number;
}

export interface ProjectIndexStatusModel {
  ok: boolean;
  projectId: string;
  state: ProjectIndexLifecycleState;
  percent: number;
  indexedFiles: number;
  totalFiles: number;
  totalSymbols: number;
  activeTaskId: string;
}

export interface SymbolSearchItemModel {
  name: string;
  kind: string;
  containerName: string;
  signatureHint: string;
  relPath: string;
  line: number;
  startCol: number;
  endCol: number;
}

export interface SymbolSearchResultModel {
  ok: boolean;
  indexReady: boolean;
  indexPercent: number;
  totalMatches: number;
  items: Array<SymbolSearchItemModel>;
}

export interface SymbolSearchState {
  query: string;
  caseSensitive: boolean;
  loading: boolean;
  hasSearched: boolean;
  totalMatches: number;
  items: Array<SymbolSearchItemModel>;
}

export interface SemanticLocationModel {
  relPath: string;
  line: number;
  startCol: number;
  endCol: number;
  kind: string;
  containerName: string;
  displayLabel: string;
}

export interface SemanticNavResponseModel {
  ok: boolean;
  status: string;
  symbolName: string;
  userHintMessage: string;
  locations: Array<SemanticLocationModel>;
}

export interface ReferencesPanelState {
  visible: boolean;
  symbolName: string;
  activeIndex: number;
  locations: Array<SemanticLocationModel>;
}

export interface CandidatePickerState {
  visible: boolean;
  actionTitle: string;
  symbolName: string;
  locations: Array<SemanticLocationModel>;
}

export function getSymbolKindBadgeText(kind: string): string {
  const upper: string = kind.toUpperCase();
  if (upper === 'CLASS') {
    return '[C]';
  }
  if (upper === 'STRUCT') {
    return '[S]';
  }
  if (upper === 'INTERFACE') {
    return '[I]';
  }
  if (upper === 'ENUM') {
    return '[E]';
  }
  if (upper === 'METHOD') {
    return '[M]';
  }
  if (upper === 'FUNCTION') {
    return '[F]';
  }
  if (upper === 'PROPERTY' || upper === 'FIELD') {
    return '[P]';
  }
  if (upper === 'VARIABLE' || upper === 'CONST' || upper === 'CONSTANT') {
    return '[V]';
  }
  if (upper === 'EVENT' || upper === 'SIGNAL') {
    return '[⚡]';
  }
  if (upper === 'NAMESPACE' || upper === 'MODULE' || upper === 'PACKAGE') {
    return '[N]';
  }
  return '[•]';
}

export interface PersistedTabEntry {
  relPath: string;
  topPhysicalLine: number;
  topLineSubPx?: number;
  scrollXPx?: number;
  activeLine: number;
  softWrap: boolean;
  collapsedRanges?: Array<FoldRangeItem>;
}

export interface ProjectSessionPayload {
  version: number;
  projectId: string;
  activeTabRelPath: string;
  fontSizeFp: number;
  tabs: Array<PersistedTabEntry>;
  navHistoryJson?: string;
}

export interface TabViewState {
  tabId: string;
  relPath: string;
  fullPath: string;
  fileName: string;
  disambiguatedTitle: string;
  topPhysicalLine: number;
  topLineSubPx: number;
  scrollXPx: number;
  activeLine: number;
  softWrap: boolean;
  collapsedRanges: Array<FoldRangeItem>;
  observedMtimeNs: string;
  observedSizeBytes: number;
  externalModifiedPending: boolean;
  externalDeletedPending: boolean;
}

export interface FileTreeNode {
  name: string;
  relPath: string;
  isDir: boolean;
  isSymlink: boolean;
  sizeBytes: number;
  mtimeNs: string;
  depth: number;
  expanded: boolean;
  loaded: boolean;
  loading: boolean;
  children: Array<FileTreeNode>;
}

export interface FlattenedTreeRow {
  key: string;
  node: FileTreeNode;
  expanded: boolean;
  loading: boolean;
}

export interface PreviewDocumentModel {
  ok: boolean;
  tier: string;
  encoding: string;
  hasEncodingWarning: boolean;
  fileSizeBytes: number;
  mtimeNs: string;
  totalLines: number;
  lines: Array<string>;
  errorMessage: string;
}

export interface DocumentMetaModel {
  ok: boolean;
  docKey: string;
  tier: string;
  encoding: string;
  hasEncodingWarning: boolean;
  fileSizeBytes: number;
  mtimeNs: string;
  totalLines: number;
  maxLineBytes: number;
  errorMessage: string;
}

export interface ViewportStateSnapshot {
  ok: boolean;
  topPhysicalLine: number;
  topLineSubPx: number;
  scrollXPx: number;
  activeLine: number;
  totalLines: number;
  fontSizeFp: number;
  errorMessage: string;
}

export interface ViewportCanvasEvent {
  type: string;
  docKey: string;
  topPhysicalLine: number;
  topLineSubPx: number;
  scrollXPx: number;
  activeLine: number;
  fontSizeFp: number;
  frameMs: number;
  line: number;
  col: number;
  byteOffset: number;
  xPx: number;
  yPx: number;
  token: string;
  selectedText: string;
  collapsedRanges: Array<FoldRangeItem>;
}

export interface InFileSearchResult {
  ok: boolean;
  query: string;
  caseSensitive: boolean;
  totalMatches: number;
  activeMatchIndex: number;
  activeLine: number;
  activeStartCol: number;
  activeEndCol: number;
}

export interface InFileSearchState {
  visible: boolean;
  query: string;
  caseSensitive: boolean;
  totalMatches: number;
  activeMatchIndex: number;
}

export interface GotoLineDialogState {
  visible: boolean;
  inputValue: string;
  errorText: string;
}

export interface ViewportContextMenuState {
  visible: boolean;
  xVp: number;
  yVp: number;
  line: number;
  col: number;
  token: string;
  selectedText: string;
}

export interface SelectionBubbleState {
  visible: boolean;
  xVp: number;
  yVp: number;
  selectedText: string;
}

export interface ImportProgressState {
  visible: boolean;
  taskId: string;
  title: string;
  phase: string;
  filesDone: number;
  filesTotal: number;
  bytesDone: number;
  bytesTotal: number;
  maxBytesLimit: number;
  currentFile: string;
}

export interface ZipConflictPromptState {
  visible: boolean;
  tempZipPath: string;
  baseProjectName: string;
  suggestedRename: string;
  maxBytesLimit: number;
}

export interface SandboxProjectStatItem {
  name: string;
  path: string;
  bytes: number;
}

export interface IndexFileStatItem {
  projectId: string;
  fileName: string;
  bytes: number;
}

export interface SandboxStatsModel {
  totalProjectsBytes: number;
  totalIndexesBytes: number;
  sandboxProjects: Array<SandboxProjectStatItem>;
  indexFiles: Array<IndexFileStatItem>;
}

export interface AuthInvalidRecoveryState {
  visible: boolean;
  projectId: string;
  displayName: string;
  externalUri: string;
  rootFsPath: string;
  reason: string;
}

export interface PendingDeleteConfirmState {
  visible: boolean;
  confirmKind: 'PROJECT_HISTORY' | 'SANDBOX_COPY' | 'CLEAR_INDEX' | 'ORPHAN_CACHE';
  projectId: string;
  displayName: string;
  sourceKind: ProjectSourceKind;
  sandboxFolderName: string;
  bytes: number;
}

export interface SingleFileBannerState {
  tempDirSessionPath: string;
  tempFilePath: string;
  fileName: string;
  sourceUri: string;
  fileSizeBytes: number;
}

export function cloneTabViewState(src: TabViewState, newTitle: string): TabViewState {
  const copy: TabViewState = {
    tabId: src.tabId,
    relPath: src.relPath,
    fullPath: src.fullPath,
    fileName: src.fileName,
    disambiguatedTitle: newTitle,
    topPhysicalLine: src.topPhysicalLine,
    topLineSubPx: src.topLineSubPx,
    scrollXPx: src.scrollXPx,
    activeLine: src.activeLine,
    softWrap: src.softWrap,
    collapsedRanges: src.collapsedRanges.slice(),
    observedMtimeNs: src.observedMtimeNs,
    observedSizeBytes: src.observedSizeBytes,
    externalModifiedPending: src.externalModifiedPending,
    externalDeletedPending: src.externalDeletedPending
  };
  return copy;
}

function extractTailSegments(relPath: string, parentDepth: number): string {
  const parts: Array<string> = relPath.split('/').filter((seg: string) => seg.length > 0);
  if (parts.length <= 1 || parentDepth <= 0) {
    return parts.length > 0 ? parts[parts.length - 1] : relPath;
  }
  const endParentIdx: number = parts.length - 1;
  const startIdx: number = Math.max(0, endParentIdx - parentDepth);
  const parentParts: Array<string> = [];
  for (let i = startIdx; i < endParentIdx; i++) {
    parentParts.push(parts[i]);
  }
  const fileName: string = parts[endParentIdx];
  return `${fileName} · ${parentParts.join('/')}`;
}

export function computeTabDisambiguatedTitles(tabs: Array<TabViewState>): Array<TabViewState> {
  const nameCounts: Map<string, number> = new Map<string, number>();
  for (let i = 0; i < tabs.length; i++) {
    const name: string = tabs[i].fileName;
    const prev: number = nameCounts.get(name) ?? 0;
    nameCounts.set(name, prev + 1);
  }

  const outTitles: Array<string> = [];
  for (let i = 0; i < tabs.length; i++) {
    outTitles.push(tabs[i].fileName);
  }

  // Group indices by fileName and incrementally expand parent directory depth until unique
  for (let i = 0; i < tabs.length; i++) {
    const count: number = nameCounts.get(tabs[i].fileName) ?? 0;
    if (count <= 1) {
      outTitles[i] = tabs[i].fileName;
      continue;
    }

    const peerIndices: Array<number> = [];
    for (let j = 0; j < tabs.length; j++) {
      if (tabs[j].fileName === tabs[i].fileName) {
        peerIndices.push(j);
      }
    }

    let depth: number = 1;
    let resolved: string = extractTailSegments(tabs[i].relPath, depth);
    const maxDepth: number = 6;
    while (depth < maxDepth) {
      let duplicateFound: boolean = false;
      for (let p = 0; p < peerIndices.length; p++) {
        const peerIdx: number = peerIndices[p];
        if (peerIdx === i) {
          continue;
        }
        const peerCandidate: string = extractTailSegments(tabs[peerIdx].relPath, depth);
        if (peerCandidate === resolved) {
          duplicateFound = true;
          break;
        }
      }
      if (!duplicateFound) {
        break;
      }
      depth++;
      resolved = extractTailSegments(tabs[i].relPath, depth);
    }
    outTitles[i] = resolved;
  }

  const updated: Array<TabViewState> = [];
  for (let i = 0; i < tabs.length; i++) {
    updated.push(cloneTabViewState(tabs[i], outTitles[i]));
  }
  return updated;
}

export function formatByteSize(bytes: number): string {
  if (bytes <= 0) {
    return '0 B';
  }
  if (bytes < 1024) {
    return `${bytes} B`;
  }
  if (bytes < 1024 * 1024) {
    return `${(bytes / 1024).toFixed(1)} KB`;
  }
  if (bytes < 1024 * 1024 * 1024) {
    return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
  }
  return `${(bytes / (1024 * 1024 * 1024)).toFixed(2)} GB`;
}
