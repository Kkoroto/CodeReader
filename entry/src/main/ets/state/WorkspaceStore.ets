import ConfigurationConstant from '@ohos.app.ability.ConfigurationConstant';
import common from '@ohos.app.ability.common';
import deviceInfo from '@ohos.deviceInfo';
import display from '@ohos.display';
import fileShare from '@ohos.fileshare';
import fileUri from '@ohos.file.fileuri';
import fs from '@ohos.file.fs';
import pasteboard from '@ohos.pasteboard';
import picker from '@ohos.file.picker';
import window from '@ohos.window';
import { BusinessError } from '@ohos.base';
import {
  ConflictCheckResult,
  DirectoryEntryItem,
  DirectoryListResult,
  FileStatResult,
  ImportTaskResult,
  NativeFacade,
  ProgressCallbackPayload
} from '../bridge/NativeFacade';
import {
  AuthInvalidRecoveryState,
  CandidatePickerState,
  DocumentMetaModel,
  DocumentStructureModel,
  DotGitSizeStatsModel,
  FileTreeNode,
  FlattenedOutlineRow,
  FlattenedTreeRow,
  FoldMutationResult,
  FoldRangeItem,
  GitBlameFileModel,
  GitBlameViewerState,
  GitBlobSnapshotModel,
  GitBlobViewerState,
  GitBranchItemModel,
  GitCommitDetailModel,
  GitCommitListResultModel,
  GitCommitSummaryModel,
  GitDiffSourceKind,
  GitDiffViewerState,
  GitFileDiffModel,
  GitLargeImportPromptState,
  GitPanelState,
  GitRefCompareSummaryModel,
  GitRepoOverviewModel,
  GitSidebarSubTab,
  GitWorkingStatusEntryModel,
  GitWorkingTreeStatusModel,
  GotoLineDialogState,
  ImportProgressState,
  InFileSearchResult,
  InFileSearchState,
  NavHistorySnapshotModel,
  OutlineNodeModel,
  PendingDeleteConfirmState,
  PersistedTabEntry,
  ProjectDescriptor,
  ProjectIndexStatusModel,
  ProjectSearchFileGroup,
  ProjectSearchMatchItem,
  ProjectSearchResultModel,
  ProjectSearchState,
  ProjectSessionPayload,
  ProjectSourceKind,
  ProjectsRegistryPayload,
  ReferencesPanelState,
  SandboxStatsModel,
  SelectionBubbleState,
  SemanticIndexTaskResult,
  SemanticLocationModel,
  SemanticNavResponseModel,
  SidebarSection,
  SingleFileBannerState,
  SplitPaneLayoutState,
  SymbolSearchItemModel,
  SymbolSearchResultModel,
  SymbolSearchState,
  TabViewState,
  ViewportCanvasEvent,
  ViewportContextMenuState,
  ViewportStateSnapshot,
  WorkspaceMode,
  ZipConflictPromptState,
  cloneTabViewState,
  computeTabDisambiguatedTitles,
  formatByteSize
} from '../model/WorkspaceModels';
import { THEME_COLOR_MODE_KEY } from '../theme/ThemeTokens';

export const WORKSPACE_REVISION_KEY: string = 'workspaceRevision';
export const UI_KEY_SAFE_TOP_VP: string = 'cr_ui_safeTopVp';
export const UI_KEY_SAFE_BOTTOM_VP: string = 'cr_ui_safeBottomVp';

// Granular reactive AppStorage keys (zero-copy @StorageLink snapshots for ArkUI ViewPU)
export const UI_KEY_MODE: string = 'cr_ui_mode';
export const UI_KEY_SIDEBAR_SECTION: string = 'cr_ui_sidebarSection';
export const UI_KEY_SIDEBAR_COLLAPSED: string = 'cr_ui_sidebarCollapsed';
export const UI_KEY_DRAWER_OPEN: string = 'cr_ui_drawerOpen';
export const UI_KEY_SHOW_SANDBOX_VIEW: string = 'cr_ui_showSandboxView';
export const UI_KEY_FONT_SIZE_FP: string = 'cr_ui_fontSizeFp';
export const UI_KEY_ACTIVE_SOFT_WRAP: string = 'cr_ui_activeSoftWrap';
export const UI_KEY_HAS_READABLE_DOC: string = 'cr_ui_hasReadableDoc';
export const UI_KEY_HISTORY_OPEN: string = 'cr_ui_historyOpen';
export const UI_KEY_TOAST_MESSAGE: string = 'cr_ui_toastMessage';
export const UI_KEY_TOAST_IS_ERROR: string = 'cr_ui_toastIsError';

export const UI_KEY_REGISTRY: string = 'cr_ui_registry';
export const UI_KEY_ACTIVE_PROJECT: string = 'cr_ui_activeProject';
export const UI_KEY_SUSPENDED_PROJECT: string = 'cr_ui_suspendedProject';
export const UI_KEY_SINGLE_FILE_BANNER: string = 'cr_ui_singleFileBanner';
export const UI_KEY_SANDBOX_STATS: string = 'cr_ui_sandboxStats';

export const UI_KEY_TABS: string = 'cr_ui_tabs';
export const UI_KEY_ACTIVE_TAB_PATH: string = 'cr_ui_activeTabRelPath';
export const UI_KEY_ACTIVE_TAB: string = 'cr_ui_activeTab';
export const UI_KEY_ACTIVE_DOC_META: string = 'cr_ui_activeDocMeta';
export const UI_KEY_ACTIVE_DOC_STRUCTURE: string = 'cr_ui_activeDocStructure';
export const UI_KEY_ACTIVE_IS_DATA_FORMAT: string = 'cr_ui_activeIsDataFormat';

export const UI_KEY_SPLIT_LAYOUT: string = 'cr_ui_splitLayout';
export const UI_KEY_PANE0_TABS: string = 'cr_ui_pane0Tabs';
export const UI_KEY_PANE0_ACTIVE_TAB_PATH: string = 'cr_ui_pane0ActiveTabRelPath';
export const UI_KEY_PANE0_ACTIVE_TAB: string = 'cr_ui_pane0ActiveTab';
export const UI_KEY_PANE0_ACTIVE_DOC_META: string = 'cr_ui_pane0ActiveDocMeta';
export const UI_KEY_PANE0_ACTIVE_IS_DATA_FORMAT: string = 'cr_ui_pane0ActiveIsDataFormat';
export const UI_KEY_PANE1_TABS: string = 'cr_ui_pane1Tabs';
export const UI_KEY_PANE1_ACTIVE_TAB_PATH: string = 'cr_ui_pane1ActiveTabRelPath';
export const UI_KEY_PANE1_ACTIVE_TAB: string = 'cr_ui_pane1ActiveTab';
export const UI_KEY_PANE1_ACTIVE_DOC_META: string = 'cr_ui_pane1ActiveDocMeta';
export const UI_KEY_PANE1_ACTIVE_IS_DATA_FORMAT: string = 'cr_ui_pane1ActiveIsDataFormat';

export const UI_KEY_TREE_LOADING: string = 'cr_ui_treeLoading';
export const UI_KEY_TREE_ROWS: string = 'cr_ui_treeRows';
export const UI_KEY_TREE_HIGHLIGHT_PATH: string = 'cr_ui_treeHighlightPath';
export const UI_KEY_OUTLINE_ROWS: string = 'cr_ui_outlineRows';

export const UI_KEY_NAV_HISTORY: string = 'cr_ui_navHistory';
export const UI_KEY_PROJECT_SEARCH: string = 'cr_ui_projectSearch';
export const UI_KEY_INDEX_STATUS: string = 'cr_ui_indexStatus';
export const UI_KEY_SYMBOL_SEARCH: string = 'cr_ui_symbolSearch';
export const UI_KEY_REFERENCES_PANEL: string = 'cr_ui_referencesPanel';
export const UI_KEY_CANDIDATE_PICKER: string = 'cr_ui_candidatePicker';

export const UI_KEY_IN_FILE_SEARCH: string = 'cr_ui_inFileSearch';
export const UI_KEY_GOTO_LINE_DIALOG: string = 'cr_ui_gotoLineDialog';
export const UI_KEY_CONTEXT_MENU: string = 'cr_ui_contextMenu';
export const UI_KEY_SELECTION_BUBBLE: string = 'cr_ui_selectionBubble';

export const UI_KEY_IMPORT_PROGRESS: string = 'cr_ui_importProgress';
export const UI_KEY_ZIP_CONFLICT: string = 'cr_ui_zipConflict';
export const UI_KEY_AUTH_INVALID: string = 'cr_ui_authInvalid';
export const UI_KEY_PENDING_DELETE: string = 'cr_ui_pendingDelete';
export const UI_KEY_GIT_LARGE_IMPORT_PROMPT: string = 'cr_ui_gitLargeImportPrompt';
export const UI_KEY_GIT_PANEL: string = 'cr_ui_gitPanel';
export const UI_KEY_GIT_DIFF_VIEWER: string = 'cr_ui_gitDiffViewer';
export const UI_KEY_GIT_BLOB_VIEWER: string = 'cr_ui_gitBlobViewer';
export const UI_KEY_GIT_BLAME_VIEWER: string = 'cr_ui_gitBlameViewer';

const PHONE_MAX_COPY_BYTES: number = 500 * 1024 * 1024;
const TABLET_PC_MAX_ZIP_BYTES: number = 2048 * 1024 * 1024;
const SINGLE_FILE_MAX_BYTES: number = 50 * 1024 * 1024;
const PHONE_DOT_GIT_PROMPT_THRESHOLD_BYTES: number = 50 * 1024 * 1024;
const DOT_GIT_SCAN_CAP_BYTES: number = 1024 * 1024 * 1024;

type LargeGitImportDecision = 'PENDING' | 'SKIP_GIT' | 'KEEP_GIT' | 'CANCELLED';

function computeDeterministicId(sourceKind: ProjectSourceKind, key: string): string {
  const input: string = `${sourceKind}::${key}`;
  let h1: number = 0x811c9dc5;
  let h2: number = 0x9e3779b9;
  for (let i = 0; i < input.length; i++) {
    const code: number = input.charCodeAt(i);
    h1 = (h1 ^ code) >>> 0;
    h1 = Math.imul(h1, 0x01000193) >>> 0;
    h2 = (h2 ^ (code + i)) >>> 0;
    h2 = Math.imul(h2, 0x85ebca6b) >>> 0;
  }
  const p1: string = h1.toString(16).padStart(8, '0');
  const p2: string = h2.toString(16).padStart(8, '0');
  return `p_${p1}${p2}`;
}

function extractBaseName(pathOrUri: string): string {
  let clean: string = decodeURIComponent(pathOrUri);
  while (clean.endsWith('/') && clean.length > 1) {
    clean = clean.substring(0, clean.length - 1);
  }
  const slashIdx: number = clean.lastIndexOf('/');
  if (slashIdx >= 0 && slashIdx + 1 < clean.length) {
    return clean.substring(slashIdx + 1);
  }
  return clean.length > 0 ? clean : 'Project';
}

function stripZipSuffix(name: string): string {
  if (name.toLowerCase().endsWith('.zip') && name.length > 4) {
    return name.substring(0, name.length - 4);
  }
  return name;
}

function sortTreeNodes(nodes: Array<FileTreeNode>): Array<FileTreeNode> {
  const copy: Array<FileTreeNode> = nodes.slice();
  copy.sort((a: FileTreeNode, b: FileTreeNode) => {
    if (a.isDir !== b.isDir) {
      return a.isDir ? -1 : 1;
    }
    const lowerA: string = a.name.toLowerCase();
    const lowerB: string = b.name.toLowerCase();
    if (lowerA < lowerB) {
      return -1;
    }
    if (lowerA > lowerB) {
      return 1;
    }
    if (a.name < b.name) {
      return -1;
    }
    if (a.name > b.name) {
      return 1;
    }
    return 0;
  });
  return copy;
}

function buildTreeNodesFromEntries(
  entries: Array<DirectoryEntryItem>,
  depth: number
): Array<FileTreeNode> {
  const result: Array<FileTreeNode> = [];
  for (let i = 0; i < entries.length; i++) {
    const item: DirectoryEntryItem = entries[i];
    const node: FileTreeNode = {
      name: item.name,
      relPath: item.relPath,
      isDir: item.isDir,
      isSymlink: item.isSymlink,
      sizeBytes: item.sizeBytes,
      mtimeNs: item.mtimeNs,
      depth: depth,
      expanded: false,
      loaded: false,
      loading: false,
      children: []
    };
    result.push(node);
  }
  return sortTreeNodes(result);
}

function mapImportErrorToMessage(errorCode: string, rawMsg: string, maxBytes: number): string {
  const limitMb: number = Math.round(maxBytes / (1024 * 1024));
  if (errorCode === 'SIZE_LIMIT_EXCEEDED') {
    return `体积超出设备上限（${limitMb} MB），已中止导入并自动清理临时区。`;
  }
  if (errorCode === 'DISK_SPACE_INSUFFICIENT') {
    return '设备私有沙箱可用存储空间不足，已中止并清理临时区。';
  }
  if (errorCode === 'INVALID_ARCHIVE_MAGIC') {
    return '所选文件不是有效的 .zip 归档格式（魔数校验失败）。';
  }
  if (errorCode === 'ENCRYPTED_NOT_SUPPORTED') {
    return '暂不支持加密或带密码保护的 .zip 压缩包，请使用未加密压缩包。';
  }
  if (errorCode === 'UNSAFE_PATH_TRAVERSAL') {
    return '检测到非法路径穿越（../ 或绝对路径），已拦截并清理临时区。';
  }
  if (errorCode === 'UNSAFE_SYMLINK') {
    return '检测到越界符号链接，出于安全只读保护已拒绝导入。';
  }
  if (errorCode === 'CORRUPT_ARCHIVE_OR_CRC') {
    return '压缩包已损坏或 CRC32 校验失败，已清理临时区。';
  }
  if (errorCode === 'CANCELLED') {
    return '已取消导入并清理临时 staging 目录。';
  }
  return rawMsg.length > 0 ? `导入失败: ${rawMsg}` : '导入过程中发生 I/O 错误。';
}

function createEmptyProjectSearchState(): ProjectSearchState {
  return {
    query: '',
    caseSensitive: true,
    subDirOverride: '',
    subDirInput: '',
    subDirPickerOpen: false,
    availableSubDirs: [],
    loadingSubDirs: false,
    running: false,
    taskId: '',
    filesDone: 0,
    filesTotal: 0,
    currentFile: '',
    hasSearched: false,
    cancelled: false,
    filesScanned: 0,
    totalMatches: 0,
    matchedFiles: 0,
    truncated: false,
    groups: []
  };
}

function createEmptyNavHistorySnapshot(): NavHistorySnapshotModel {
  return {
    ok: true,
    canGoBack: false,
    canGoForward: false,
    cursor: -1,
    hasTarget: false,
    target: null,
    entries: []
  };
}

function createIdleProjectIndexStatus(projectId: string): ProjectIndexStatusModel {
  return {
    ok: true,
    projectId: projectId,
    state: 'IDLE',
    percent: 0,
    indexedFiles: 0,
    totalFiles: 0,
    totalSymbols: 0,
    activeTaskId: ''
  };
}

function createEmptySymbolSearchState(): SymbolSearchState {
  return {
    query: '',
    caseSensitive: true,
    loading: false,
    hasSearched: false,
    totalMatches: 0,
    items: []
  };
}

function createEmptyReferencesPanelState(): ReferencesPanelState {
  return {
    visible: false,
    symbolName: '',
    activeIndex: -1,
    locations: []
  };
}

function createEmptyCandidatePickerState(): CandidatePickerState {
  return {
    visible: false,
    actionTitle: '',
    symbolName: '',
    locations: []
  };
}

function createEmptyGitLargeImportPromptState(): GitLargeImportPromptState {
  return {
    visible: false,
    projectName: '',
    dotGitBytes: 0,
    dotGitFiles: 0,
    bodyCopyRunning: false,
    bodyCopyDone: false,
    bodyFilesDone: 0,
    bodyFilesTotal: 0,
    bodyBytesDone: 0,
    bodyBytesTotal: 0,
    bodyCurrentFile: ''
  };
}

function createEmptyGitRepoOverview(): GitRepoOverviewModel {
  return {
    ok: true,
    available: true,
    isGitRepo: false,
    headRef: '',
    headBranch: '',
    headOid: '',
    headShortOid: '',
    isDetached: false,
    isUnborn: false,
    isBare: false,
    branches: [],
    tags: [],
    errorMessage: ''
  };
}

function createEmptyGitWorkingTreeStatus(): GitWorkingTreeStatusModel {
  return {
    ok: true,
    headOid: '',
    truncated: false,
    entries: [],
    errorMessage: ''
  };
}

function createEmptyGitPanelState(): GitPanelState {
  return {
    loadingRepo: false,
    runtimeAvailable: true,
    repo: createEmptyGitRepoOverview(),
    activeSubTab: 'STATUS',
    selectedRef: '',
    filterCurrentFileOnly: false,
    filterRelPath: '',
    commits: [],
    commitsHasMore: false,
    commitsLoading: false,
    selectedCommitOid: '',
    commitDetailLoading: false,
    commitDetail: null,
    statusLoading: false,
    workingStatus: createEmptyGitWorkingTreeStatus(),
    compareBaseRef: '',
    compareTargetRef: '',
    compareLoading: false,
    compareSummary: null,
    errorBanner: ''
  };
}

function createEmptyGitDiffViewerState(): GitDiffViewerState {
  return {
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
}

function createEmptyGitBlobViewerState(): GitBlobViewerState {
  return {
    visible: false,
    loading: false,
    commitOid: '',
    shortOid: '',
    commitSummary: '',
    relPath: '',
    snapshot: null,
    focusLine: 1
  };
}

function createEmptyGitBlameViewerState(): GitBlameViewerState {
  return {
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
    focusLine: 1,
    errorMessage: ''
  };
}

function createHiddenContextMenuState(): ViewportContextMenuState {
  return {
    visible: false,
    paneId: 0,
    xVp: 0,
    yVp: 0,
    line: 1,
    col: 0,
    token: '',
    selectedText: '',
    hasDragSelection: false
  };
}

function createHiddenSelectionBubbleState(): SelectionBubbleState {
  return {
    visible: false,
    xVp: 0,
    yVp: 0,
    selectedText: ''
  };
}

export class WorkspaceStore {
  private static instance: WorkspaceStore | null = null;

  public static getInstance(): WorkspaceStore {
    if (WorkspaceStore.instance === null) {
      WorkspaceStore.instance = new WorkspaceStore();
    }
    return WorkspaceStore.instance;
  }

  private revision: number = 0;
  private abilityContext: common.UIAbilityContext | null = null;
  private mainWindow: window.Window | null = null;
  private filesDir: string = '';
  private cacheDir: string = '';
  private tempDir: string = '';
  private initialized: boolean = false;

  // Top-level workspace state
  public mode: WorkspaceMode = 'WELCOME_IDLE';
  public activeSidebarSection: SidebarSection = 'EXPLORER';
  public sidebarCollapsedDesktop: boolean = false;
  public drawerOpenOverlay: boolean = false;
  public showSandboxViewInWelcome: boolean = false;

  // Registry & Active Project
  public registry: ProjectsRegistryPayload = {
    version: 1,
    lastActiveProjectId: '',
    projects: []
  };
  public activeProject: ProjectDescriptor | null = null;
  public sandboxStats: SandboxStatsModel = {
    totalProjectsBytes: 0,
    totalIndexesBytes: 0,
    sandboxProjects: [],
    indexFiles: []
  };

  // Suspended project while viewing single file
  public suspendedProject: ProjectDescriptor | null = null;
  private suspendedTabs: Array<TabViewState> = [];
  private suspendedActiveTabRelPath: string = '';
  private suspendedSecondaryTabs: Array<TabViewState> = [];
  private suspendedSecondaryActiveTabRelPath: string = '';
  private suspendedSplitEnabled: boolean = false;
  private suspendedActivePaneId: number = 0;
  private suspendedLastFocusedMdRelPath: string = '';
  private suspendedTreeRoots: Array<FileTreeNode> = [];
  private suspendedDocMetas: Map<string, DocumentMetaModel> = new Map<string, DocumentMetaModel>();

  // Single file mode state
  public singleFileBanner: SingleFileBannerState | null = null;
  public singleFileDoc: DocumentMetaModel | null = null;
  public singleFileTopLine: number = 1;
  public singleFileTopLineSubPx: number = 0;
  public singleFileScrollXPx: number = 0;
  public singleFileActiveLine: number = 1;
  public singleFileSoftWrap: boolean = false;

  // Tabs & Active document metadata (line content resides strictly in C++ DocumentBuffer)
  public tabs: Array<TabViewState> = [];
  public activeTabRelPath: string = '';
  public secondaryTabs: Array<TabViewState> = [];
  public secondaryActiveTabRelPath: string = '';
  public splitLayout: SplitPaneLayoutState = {
    supported: false,
    enabled: false,
    activePaneId: 0,
    splitRatio: 0.5,
    sidebarWidthVp: 260,
    lastFocusedMdRelPath: ''
  };
  public docMetaCache: Map<string, DocumentMetaModel> = new Map<string, DocumentMetaModel>();
  public structureCache: Map<string, DocumentStructureModel> = new Map<string, DocumentStructureModel>();
  private collapsedOutlineNodeIds: Map<string, Set<string>> = new Map<string, Set<string>>();
  public fontSizeFp: number = 14;

  // M3 Navigation History & Full-Project Text Search State
  public navHistory: NavHistorySnapshotModel = createEmptyNavHistorySnapshot();
  public historyDropdownOpen: boolean = false;
  public projectSearch: ProjectSearchState = createEmptyProjectSearchState();

  // M4 SQLite Semantic Index, Symbol Search (#3) & Semantic Nav State
  public indexStatus: ProjectIndexStatusModel = createIdleProjectIndexStatus('');
  public symbolSearch: SymbolSearchState = createEmptySymbolSearchState();
  public referencesPanel: ReferencesPanelState = createEmptyReferencesPanelState();
  public candidatePicker: CandidatePickerState = createEmptyCandidatePickerState();
  private lastIndexProgressBumpMs: number = 0;

  // M2 Viewport Overlays, In-File Search & Goto-Line State
  public inFileSearch: InFileSearchState = {
    visible: false,
    query: '',
    caseSensitive: true,
    totalMatches: 0,
    activeMatchIndex: 0
  };
  public gotoLineDialog: GotoLineDialogState = {
    visible: false,
    inputValue: '',
    errorText: ''
  };
  public contextMenu: ViewportContextMenuState = createHiddenContextMenuState();
  public selectionBubble: SelectionBubbleState = createHiddenSelectionBubbleState();

  // Native Viewport Binding & Debounced Persistence State (per-pane: [pane0, pane1])
  private surfaceReadyByPane: Array<boolean> = [false, false];
  private activeSurfaceTokenByPane: Array<number> = [0, 0];
  private nextSurfaceTokenSeq: number = 1;
  private lastBoundDocKeyByPane: Array<string> = ['', ''];
  private scrollRestoreTokenByPane: Array<number> = [0, 0];
  private lastBoundRestoreTokenByPane: Array<number> = [-1, -1];
  private lastConfigSoftWrapByPane: Array<boolean> = [false, false];
  private lastConfigFontSizeFpByPane: Array<number> = [14, 14];
  private lastConfigIsDarkByPane: Array<boolean> = [true, true];
  private scrollPersistTimerId: number = -1;
  private cachedDensityPxPerVp: number = 0;

  // File tree state
  public treeRoots: Array<FileTreeNode> = [];
  public treeLoading: boolean = false;
  public treeLocateHighlightRelPath: string = '';
  public treeLocateScrollIndex: number = -1;

  // Modal & Alert states
  public importProgress: ImportProgressState = {
    visible: false,
    taskId: '',
    title: '',
    phase: 'SCANNING',
    filesDone: 0,
    filesTotal: 0,
    bytesDone: 0,
    bytesTotal: 0,
    maxBytesLimit: PHONE_MAX_COPY_BYTES,
    currentFile: ''
  };
  public zipConflict: ZipConflictPromptState = {
    visible: false,
    tempZipPath: '',
    baseProjectName: '',
    suggestedRename: '',
    maxBytesLimit: PHONE_MAX_COPY_BYTES
  };
  public authInvalid: AuthInvalidRecoveryState = {
    visible: false,
    projectId: '',
    displayName: '',
    externalUri: '',
    rootFsPath: '',
    reason: ''
  };
  public pendingDeleteConfirm: PendingDeleteConfirmState = {
    visible: false,
    confirmKind: 'PROJECT_HISTORY',
    projectId: '',
    displayName: '',
    sourceKind: 'IN_PLACE_AUTHORIZED',
    sandboxFolderName: '',
    bytes: 0
  };
  public gitLargeImportPrompt: GitLargeImportPromptState = createEmptyGitLargeImportPromptState();
  private activeLargeGitBodyTaskId: string = '';
  private largeGitImportDecision: LargeGitImportDecision = 'PENDING';
  private largeGitDecisionResolver: ((decision: LargeGitImportDecision) => void) | null = null;
  private lastLargeGitProgressBumpMs: number = 0;
  private latestLargeGitBodyProgress: ProgressCallbackPayload | null = null;

  // Phase 1: Pure-Offline Read-Only Git (Tier 1 + Tier 2)
  public gitPanel: GitPanelState = createEmptyGitPanelState();
  public gitDiffViewer: GitDiffViewerState = createEmptyGitDiffViewerState();
  // Phase 2 Git (Tier 3): Historical Read-Only Blob Snapshot & Line-Level Blame
  public gitBlobViewer: GitBlobViewerState = createEmptyGitBlobViewerState();
  public gitBlameViewer: GitBlameViewerState = createEmptyGitBlameViewerState();
  private gitRequestSeq: number = 0;
  private gitCommitsSeq: number = 0;
  private gitCommitDetailSeq: number = 0;
  private gitCompareSeq: number = 0;
  private gitDiffSeq: number = 0;
  private gitGutterSeqByPane: Array<number> = [0, 0];
  private gitBlobSeq: number = 0;
  private gitBlameSeq: number = 0;
  private workingDirtyPaths: Set<string> = new Set<string>();

  public toastMessage: string = '';
  public toastIsError: boolean = false;
  private toastTimerId: number = -1;

  // Granular UI publish dirty-tracking counters & last-published references
  private splitLayoutVersion: number = 0;
  private lastPubSplitLayoutVersion: number = -1;
  private treeVersion: number = 0;
  private lastPubTreeVersion: number = -1;
  private outlineVersion: number = 0;
  private lastPubOutlineVersion: number = -1;
  private lastPubOutlineActiveLine: number = -1;
  private lastPubOutlineDocKey: string = '';
  private projectSearchVersion: number = 0;
  private lastPubProjectSearchVersion: number = -1;
  private indexStatusVersion: number = 0;
  private lastPubIndexStatusVersion: number = -1;
  private symbolSearchVersion: number = 0;
  private lastPubSymbolSearchVersion: number = -1;
  private referencesVersion: number = 0;
  private lastPubReferencesVersion: number = -1;
  private gitPanelVersion: number = 0;
  private lastPubGitPanelVersion: number = -1;
  private gitDiffViewerVersion: number = 0;
  private lastPubGitDiffViewerVersion: number = -1;
  private gitBlobViewerVersion: number = 0;
  private lastPubGitBlobViewerVersion: number = -1;
  private gitBlameViewerVersion: number = 0;
  private lastPubGitBlameViewerVersion: number = -1;

  private lastPubRegistry: ProjectsRegistryPayload | null = null;
  private lastPubActiveProject: ProjectDescriptor | null | undefined = undefined;
  private lastPubSuspendedProject: ProjectDescriptor | null | undefined = undefined;
  private lastPubSingleFileBanner: SingleFileBannerState | null | undefined = undefined;
  private lastPubSandboxStats: SandboxStatsModel | null = null;
  private lastPubFocusedTabs: Array<TabViewState> | null = null;
  private lastPubFocusedActiveTabPath: string = '__init__';
  private lastPubFocusedActiveTab: TabViewState | null | undefined = undefined;
  private lastPubFocusedActiveDocMeta: DocumentMetaModel | null | undefined = undefined;
  private lastPubFocusedActiveDocStructure: DocumentStructureModel | null | undefined = undefined;
  private lastPubPane0Tabs: Array<TabViewState> | null = null;
  private lastPubPane0ActiveTabPath: string = '__init__';
  private lastPubPane0ActiveTab: TabViewState | null | undefined = undefined;
  private lastPubPane0ActiveDocMeta: DocumentMetaModel | null | undefined = undefined;
  private lastPubPane1Tabs: Array<TabViewState> | null = null;
  private lastPubPane1ActiveTabPath: string = '__init__';
  private lastPubPane1ActiveTab: TabViewState | null | undefined = undefined;
  private lastPubPane1ActiveDocMeta: DocumentMetaModel | null | undefined = undefined;
  private lastPubNavHistory: NavHistorySnapshotModel | null = null;
  private lastPubCandidatePicker: CandidatePickerState | null = null;
  private lastPubInFileSearch: InFileSearchState | null = null;
  private lastPubGotoLineDialog: GotoLineDialogState | null = null;
  private lastPubContextMenu: ViewportContextMenuState | null = null;
  private lastPubSelectionBubble: SelectionBubbleState | null = null;
  private lastPubImportProgress: ImportProgressState | null = null;
  private lastPubZipConflict: ZipConflictPromptState | null = null;
  private lastPubAuthInvalid: AuthInvalidRecoveryState | null = null;
  private lastPubPendingDelete: PendingDeleteConfirmState | null = null;
  private lastPubGitLargeImportPrompt: GitLargeImportPromptState | null = null;

  private constructor() {
    this.fontSizeFp = deviceInfo.deviceType === 'phone' ? 13 : 14;
    this.lastConfigFontSizeFpByPane = [this.fontSizeFp, this.fontSizeFp];
    this.splitLayout.supported = deviceInfo.deviceType !== 'phone';
    AppStorage.setOrCreate<number>(UI_KEY_SAFE_TOP_VP, 0);
    AppStorage.setOrCreate<number>(UI_KEY_SAFE_BOTTOM_VP, 0);
    this.publishUiState(true);
  }

  private cloneSplitLayoutForUi(): SplitPaneLayoutState {
    return {
      supported: this.splitLayout.supported,
      enabled: this.splitLayout.enabled,
      activePaneId: this.splitLayout.activePaneId,
      splitRatio: this.splitLayout.splitRatio,
      sidebarWidthVp: this.splitLayout.sidebarWidthVp,
      lastFocusedMdRelPath: this.splitLayout.lastFocusedMdRelPath
    };
  }

  public isMarkdownRelPath(relPath: string): boolean {
    const lower: string = relPath.trim().toLowerCase();
    return lower.endsWith('.md') || lower.endsWith('.markdown');
  }

  private trackFocusedMarkdownPath(relPath: string): void {
    if (relPath.length > 0 && this.isMarkdownRelPath(relPath)) {
      if (this.splitLayout.lastFocusedMdRelPath !== relPath) {
        this.splitLayout.lastFocusedMdRelPath = relPath;
        this.splitLayoutVersion++;
      }
    }
  }

  public getEffectiveActivePaneId(): number {
    return (
      this.mode === 'PROJECT_ACTIVE' &&
      this.splitLayout.enabled &&
      this.splitLayout.activePaneId === 1
    ) ? 1 : 0;
  }

  private normalizePaneId(paneId: number): number {
    if (this.mode === 'PROJECT_ACTIVE' && this.splitLayout.enabled && paneId === 1) {
      return 1;
    }
    return 0;
  }

  private getTabsForPane(paneId: number): Array<TabViewState> {
    return paneId === 1 ? this.secondaryTabs : this.tabs;
  }

  private setTabsForPane(paneId: number, nextTabs: Array<TabViewState>): void {
    if (paneId === 1) {
      this.secondaryTabs = nextTabs;
    } else {
      this.tabs = nextTabs;
    }
  }

  private getActiveTabRelPathForPane(paneId: number): string {
    return paneId === 1 ? this.secondaryActiveTabRelPath : this.activeTabRelPath;
  }

  private setActiveTabRelPathForPane(paneId: number, relPath: string): void {
    if (paneId === 1) {
      this.secondaryActiveTabRelPath = relPath;
    } else {
      this.activeTabRelPath = relPath;
    }
  }

  public getFocusedActiveTabRelPath(): string {
    return this.getActiveTabRelPathForPane(this.getEffectiveActivePaneId());
  }

  private isRelPathOpenInAnyPane(relPath: string): boolean {
    for (let i = 0; i < this.tabs.length; i++) {
      if (this.tabs[i].relPath === relPath) {
        return true;
      }
    }
    for (let i = 0; i < this.secondaryTabs.length; i++) {
      if (this.secondaryTabs[i].relPath === relPath) {
        return true;
      }
    }
    return false;
  }

  private cloneProjectSearchForUi(): ProjectSearchState {
    const clonedGroups: Array<ProjectSearchFileGroup> = [];
    for (let i = 0; i < this.projectSearch.groups.length; i++) {
      const g: ProjectSearchFileGroup = this.projectSearch.groups[i];
      clonedGroups.push({
        relPath: g.relPath,
        expanded: g.expanded,
        matches: g.matches
      });
    }
    return {
      query: this.projectSearch.query,
      caseSensitive: this.projectSearch.caseSensitive,
      subDirOverride: this.projectSearch.subDirOverride,
      subDirInput: this.projectSearch.subDirInput,
      subDirPickerOpen: this.projectSearch.subDirPickerOpen,
      availableSubDirs: this.projectSearch.availableSubDirs.slice(),
      loadingSubDirs: this.projectSearch.loadingSubDirs,
      running: this.projectSearch.running,
      taskId: this.projectSearch.taskId,
      filesDone: this.projectSearch.filesDone,
      filesTotal: this.projectSearch.filesTotal,
      currentFile: this.projectSearch.currentFile,
      hasSearched: this.projectSearch.hasSearched,
      cancelled: this.projectSearch.cancelled,
      filesScanned: this.projectSearch.filesScanned,
      totalMatches: this.projectSearch.totalMatches,
      matchedFiles: this.projectSearch.matchedFiles,
      truncated: this.projectSearch.truncated,
      groups: clonedGroups
    };
  }

  private cloneIndexStatusForUi(): ProjectIndexStatusModel {
    return {
      ok: this.indexStatus.ok,
      projectId: this.indexStatus.projectId,
      state: this.indexStatus.state,
      percent: this.indexStatus.percent,
      indexedFiles: this.indexStatus.indexedFiles,
      totalFiles: this.indexStatus.totalFiles,
      totalSymbols: this.indexStatus.totalSymbols,
      activeTaskId: this.indexStatus.activeTaskId
    };
  }

  private cloneSymbolSearchForUi(): SymbolSearchState {
    return {
      query: this.symbolSearch.query,
      caseSensitive: this.symbolSearch.caseSensitive,
      loading: this.symbolSearch.loading,
      hasSearched: this.symbolSearch.hasSearched,
      totalMatches: this.symbolSearch.totalMatches,
      items: this.symbolSearch.items.slice()
    };
  }

  private cloneReferencesPanelForUi(): ReferencesPanelState {
    return {
      visible: this.referencesPanel.visible,
      symbolName: this.referencesPanel.symbolName,
      activeIndex: this.referencesPanel.activeIndex,
      locations: this.referencesPanel.locations.slice()
    };
  }

  private cloneGitPanelForUi(): GitPanelState {
    return {
      loadingRepo: this.gitPanel.loadingRepo,
      runtimeAvailable: this.gitPanel.runtimeAvailable,
      repo: this.gitPanel.repo,
      activeSubTab: this.gitPanel.activeSubTab,
      selectedRef: this.gitPanel.selectedRef,
      filterCurrentFileOnly: this.gitPanel.filterCurrentFileOnly,
      filterRelPath: this.gitPanel.filterRelPath,
      commits: this.gitPanel.commits.slice(),
      commitsHasMore: this.gitPanel.commitsHasMore,
      commitsLoading: this.gitPanel.commitsLoading,
      selectedCommitOid: this.gitPanel.selectedCommitOid,
      commitDetailLoading: this.gitPanel.commitDetailLoading,
      commitDetail: this.gitPanel.commitDetail,
      statusLoading: this.gitPanel.statusLoading,
      workingStatus: this.gitPanel.workingStatus,
      compareBaseRef: this.gitPanel.compareBaseRef,
      compareTargetRef: this.gitPanel.compareTargetRef,
      compareLoading: this.gitPanel.compareLoading,
      compareSummary: this.gitPanel.compareSummary,
      errorBanner: this.gitPanel.errorBanner
    };
  }

  private cloneGitDiffViewerForUi(): GitDiffViewerState {
    return {
      visible: this.gitDiffViewer.visible,
      loading: this.gitDiffViewer.loading,
      sourceKind: this.gitDiffViewer.sourceKind,
      title: this.gitDiffViewer.title,
      subtitle: this.gitDiffViewer.subtitle,
      relPath: this.gitDiffViewer.relPath,
      commitOid: this.gitDiffViewer.commitOid,
      baseRef: this.gitDiffViewer.baseRef,
      targetRef: this.gitDiffViewer.targetRef,
      contextLines: this.gitDiffViewer.contextLines,
      diff: this.gitDiffViewer.diff,
      activeHunkIndex: this.gitDiffViewer.activeHunkIndex
    };
  }

  private cloneGitBlobViewerForUi(): GitBlobViewerState {
    return {
      visible: this.gitBlobViewer.visible,
      loading: this.gitBlobViewer.loading,
      commitOid: this.gitBlobViewer.commitOid,
      shortOid: this.gitBlobViewer.shortOid,
      commitSummary: this.gitBlobViewer.commitSummary,
      relPath: this.gitBlobViewer.relPath,
      snapshot: this.gitBlobViewer.snapshot,
      focusLine: this.gitBlobViewer.focusLine
    };
  }

  private cloneGitBlameViewerForUi(): GitBlameViewerState {
    return {
      visible: this.gitBlameViewer.visible,
      loading: this.gitBlameViewer.loading,
      revSpec: this.gitBlameViewer.revSpec,
      revOid: this.gitBlameViewer.revOid,
      revShortOid: this.gitBlameViewer.revShortOid,
      relPath: this.gitBlameViewer.relPath,
      blame: this.gitBlameViewer.blame,
      contentUtf8: this.gitBlameViewer.contentUtf8,
      contentOversize: this.gitBlameViewer.contentOversize,
      contentBinary: this.gitBlameViewer.contentBinary,
      selectedCommitOid: this.gitBlameViewer.selectedCommitOid,
      focusLine: this.gitBlameViewer.focusLine,
      errorMessage: this.gitBlameViewer.errorMessage
    };
  }

  private publishUiState(forceAll: boolean): void {
    const focusedPaneId: number = this.getEffectiveActivePaneId();
    const focusedTabs: Array<TabViewState> = this.getTabsForPane(focusedPaneId);
    const focusedActiveTabPath: string = this.getActiveTabRelPathForPane(focusedPaneId);
    const activeTab: TabViewState | null = this.getActiveTabForPane(focusedPaneId);
    const activeSoftWrap: boolean = this.mode === 'SINGLE_FILE_MODAL'
      ? this.singleFileSoftWrap
      : (activeTab !== null && activeTab.softWrap);
    const activeDocMeta: DocumentMetaModel | null = this.getActiveDocumentMetaForPane(focusedPaneId);
    const activeDocStructure: DocumentStructureModel | null =
      this.getActiveDocumentStructureForPane(focusedPaneId);
    const hasReadableDoc: boolean = this.hasReadableDocumentForPane(focusedPaneId);
    const isDataFormat: boolean = this.isDocumentDataFormatForPane(focusedPaneId);

    const pane0ActiveTab: TabViewState | null = this.getActiveTabForPane(0);
    const pane0DocMeta: DocumentMetaModel | null = this.getActiveDocumentMetaForPane(0);
    const pane0IsDataFormat: boolean = this.isDocumentDataFormatForPane(0);

    const pane1ActiveTab: TabViewState | null = this.getActiveTabForPane(1);
    const pane1DocMeta: DocumentMetaModel | null = this.getActiveDocumentMetaForPane(1);
    const pane1IsDataFormat: boolean = this.isDocumentDataFormatForPane(1);

    // Primitives (AppStorage natively short-circuits unchanged primitives)
    AppStorage.setOrCreate<WorkspaceMode>(UI_KEY_MODE, this.mode);
    AppStorage.setOrCreate<SidebarSection>(UI_KEY_SIDEBAR_SECTION, this.activeSidebarSection);
    AppStorage.setOrCreate<boolean>(UI_KEY_SIDEBAR_COLLAPSED, this.sidebarCollapsedDesktop);
    AppStorage.setOrCreate<boolean>(UI_KEY_DRAWER_OPEN, this.drawerOpenOverlay);
    AppStorage.setOrCreate<boolean>(UI_KEY_SHOW_SANDBOX_VIEW, this.showSandboxViewInWelcome);
    AppStorage.setOrCreate<number>(UI_KEY_FONT_SIZE_FP, this.fontSizeFp);
    AppStorage.setOrCreate<boolean>(UI_KEY_ACTIVE_SOFT_WRAP, activeSoftWrap);
    AppStorage.setOrCreate<boolean>(UI_KEY_HAS_READABLE_DOC, hasReadableDoc);
    AppStorage.setOrCreate<boolean>(UI_KEY_HISTORY_OPEN, this.historyDropdownOpen);
    AppStorage.setOrCreate<string>(UI_KEY_TOAST_MESSAGE, this.toastMessage);
    AppStorage.setOrCreate<boolean>(UI_KEY_TOAST_IS_ERROR, this.toastIsError);
    AppStorage.setOrCreate<string>(UI_KEY_ACTIVE_TAB_PATH, focusedActiveTabPath);
    AppStorage.setOrCreate<boolean>(UI_KEY_ACTIVE_IS_DATA_FORMAT, isDataFormat);
    AppStorage.setOrCreate<string>(UI_KEY_PANE0_ACTIVE_TAB_PATH, this.activeTabRelPath);
    AppStorage.setOrCreate<boolean>(UI_KEY_PANE0_ACTIVE_IS_DATA_FORMAT, pane0IsDataFormat);
    AppStorage.setOrCreate<string>(UI_KEY_PANE1_ACTIVE_TAB_PATH, this.secondaryActiveTabRelPath);
    AppStorage.setOrCreate<boolean>(UI_KEY_PANE1_ACTIVE_IS_DATA_FORMAT, pane1IsDataFormat);
    AppStorage.setOrCreate<boolean>(UI_KEY_TREE_LOADING, this.treeLoading);
    AppStorage.setOrCreate<string>(UI_KEY_TREE_HIGHLIGHT_PATH, this.treeLocateHighlightRelPath);

    // Dual-pane split layout state (versioned cloner)
    if (forceAll || this.splitLayoutVersion !== this.lastPubSplitLayoutVersion) {
      this.lastPubSplitLayoutVersion = this.splitLayoutVersion;
      AppStorage.setOrCreate<SplitPaneLayoutState>(
        UI_KEY_SPLIT_LAYOUT,
        this.cloneSplitLayoutForUi()
      );
    }

    // Reference-tracked immutable object/array slices
    if (forceAll || this.registry !== this.lastPubRegistry) {
      this.lastPubRegistry = this.registry;
      AppStorage.setOrCreate<ProjectsRegistryPayload>(UI_KEY_REGISTRY, this.registry);
    }
    if (forceAll || this.activeProject !== this.lastPubActiveProject) {
      this.lastPubActiveProject = this.activeProject;
      AppStorage.setOrCreate<ProjectDescriptor | null>(UI_KEY_ACTIVE_PROJECT, this.activeProject);
    }
    if (forceAll || this.suspendedProject !== this.lastPubSuspendedProject) {
      this.lastPubSuspendedProject = this.suspendedProject;
      AppStorage.setOrCreate<ProjectDescriptor | null>(UI_KEY_SUSPENDED_PROJECT, this.suspendedProject);
    }
    if (forceAll || this.singleFileBanner !== this.lastPubSingleFileBanner) {
      this.lastPubSingleFileBanner = this.singleFileBanner;
      AppStorage.setOrCreate<SingleFileBannerState | null>(UI_KEY_SINGLE_FILE_BANNER, this.singleFileBanner);
    }
    if (forceAll || this.sandboxStats !== this.lastPubSandboxStats) {
      this.lastPubSandboxStats = this.sandboxStats;
      AppStorage.setOrCreate<SandboxStatsModel>(UI_KEY_SANDBOX_STATS, this.sandboxStats);
    }

    // Pane 0 independent reactive slices
    if (forceAll || this.tabs !== this.lastPubPane0Tabs) {
      this.lastPubPane0Tabs = this.tabs;
      AppStorage.setOrCreate<Array<TabViewState>>(UI_KEY_PANE0_TABS, this.tabs);
    }
    if (
      forceAll ||
      pane0ActiveTab !== this.lastPubPane0ActiveTab ||
      this.activeTabRelPath !== this.lastPubPane0ActiveTabPath
    ) {
      this.lastPubPane0ActiveTabPath = this.activeTabRelPath;
      this.lastPubPane0ActiveTab = pane0ActiveTab;
      AppStorage.setOrCreate<TabViewState | null>(UI_KEY_PANE0_ACTIVE_TAB, pane0ActiveTab);
    }
    if (forceAll || pane0DocMeta !== this.lastPubPane0ActiveDocMeta) {
      this.lastPubPane0ActiveDocMeta = pane0DocMeta;
      AppStorage.setOrCreate<DocumentMetaModel | null>(UI_KEY_PANE0_ACTIVE_DOC_META, pane0DocMeta);
    }

    // Pane 1 independent reactive slices
    if (forceAll || this.secondaryTabs !== this.lastPubPane1Tabs) {
      this.lastPubPane1Tabs = this.secondaryTabs;
      AppStorage.setOrCreate<Array<TabViewState>>(UI_KEY_PANE1_TABS, this.secondaryTabs);
    }
    if (
      forceAll ||
      pane1ActiveTab !== this.lastPubPane1ActiveTab ||
      this.secondaryActiveTabRelPath !== this.lastPubPane1ActiveTabPath
    ) {
      this.lastPubPane1ActiveTabPath = this.secondaryActiveTabRelPath;
      this.lastPubPane1ActiveTab = pane1ActiveTab;
      AppStorage.setOrCreate<TabViewState | null>(UI_KEY_PANE1_ACTIVE_TAB, pane1ActiveTab);
    }
    if (forceAll || pane1DocMeta !== this.lastPubPane1ActiveDocMeta) {
      this.lastPubPane1ActiveDocMeta = pane1DocMeta;
      AppStorage.setOrCreate<DocumentMetaModel | null>(UI_KEY_PANE1_ACTIVE_DOC_META, pane1DocMeta);
    }

    // Focused-pane compatibility slices (track currently active pane)
    if (forceAll || focusedTabs !== this.lastPubFocusedTabs) {
      this.lastPubFocusedTabs = focusedTabs;
      AppStorage.setOrCreate<Array<TabViewState>>(UI_KEY_TABS, focusedTabs);
    }
    if (
      forceAll ||
      activeTab !== this.lastPubFocusedActiveTab ||
      focusedActiveTabPath !== this.lastPubFocusedActiveTabPath
    ) {
      this.lastPubFocusedActiveTabPath = focusedActiveTabPath;
      this.lastPubFocusedActiveTab = activeTab;
      AppStorage.setOrCreate<TabViewState | null>(UI_KEY_ACTIVE_TAB, activeTab);
    }
    if (forceAll || activeDocMeta !== this.lastPubFocusedActiveDocMeta) {
      this.lastPubFocusedActiveDocMeta = activeDocMeta;
      AppStorage.setOrCreate<DocumentMetaModel | null>(UI_KEY_ACTIVE_DOC_META, activeDocMeta);
    }
    if (forceAll || activeDocStructure !== this.lastPubFocusedActiveDocStructure) {
      this.lastPubFocusedActiveDocStructure = activeDocStructure;
      AppStorage.setOrCreate<DocumentStructureModel | null>(
        UI_KEY_ACTIVE_DOC_STRUCTURE,
        activeDocStructure
      );
    }

    // Dirty-versioned computed / mutable slices
    if (forceAll || this.treeVersion !== this.lastPubTreeVersion) {
      this.lastPubTreeVersion = this.treeVersion;
      AppStorage.setOrCreate<Array<FlattenedTreeRow>>(UI_KEY_TREE_ROWS, this.getFlattenedTreeRows());
    }
    const curOutlineDocKey: string = this.getActiveDocKey();
    const curOutlineLine: number = this.getActiveLineNumber();
    if (
      forceAll ||
      this.outlineVersion !== this.lastPubOutlineVersion ||
      curOutlineDocKey !== this.lastPubOutlineDocKey ||
      curOutlineLine !== this.lastPubOutlineActiveLine
    ) {
      this.lastPubOutlineVersion = this.outlineVersion;
      this.lastPubOutlineDocKey = curOutlineDocKey;
      this.lastPubOutlineActiveLine = curOutlineLine;
      AppStorage.setOrCreate<Array<FlattenedOutlineRow>>(UI_KEY_OUTLINE_ROWS, this.getFlattenedOutlineRows());
    }
    if (forceAll || this.navHistory !== this.lastPubNavHistory) {
      this.lastPubNavHistory = this.navHistory;
      AppStorage.setOrCreate<NavHistorySnapshotModel>(UI_KEY_NAV_HISTORY, this.navHistory);
    }
    if (forceAll || this.projectSearchVersion !== this.lastPubProjectSearchVersion) {
      this.lastPubProjectSearchVersion = this.projectSearchVersion;
      AppStorage.setOrCreate<ProjectSearchState>(UI_KEY_PROJECT_SEARCH, this.cloneProjectSearchForUi());
    }
    if (forceAll || this.indexStatusVersion !== this.lastPubIndexStatusVersion) {
      this.lastPubIndexStatusVersion = this.indexStatusVersion;
      AppStorage.setOrCreate<ProjectIndexStatusModel>(UI_KEY_INDEX_STATUS, this.cloneIndexStatusForUi());
    }
    if (forceAll || this.symbolSearchVersion !== this.lastPubSymbolSearchVersion) {
      this.lastPubSymbolSearchVersion = this.symbolSearchVersion;
      AppStorage.setOrCreate<SymbolSearchState>(UI_KEY_SYMBOL_SEARCH, this.cloneSymbolSearchForUi());
    }
    if (forceAll || this.referencesVersion !== this.lastPubReferencesVersion) {
      this.lastPubReferencesVersion = this.referencesVersion;
      AppStorage.setOrCreate<ReferencesPanelState>(UI_KEY_REFERENCES_PANEL, this.cloneReferencesPanelForUi());
    }
    if (forceAll || this.candidatePicker !== this.lastPubCandidatePicker) {
      this.lastPubCandidatePicker = this.candidatePicker;
      AppStorage.setOrCreate<CandidatePickerState>(UI_KEY_CANDIDATE_PICKER, this.candidatePicker);
    }
    if (forceAll || this.inFileSearch !== this.lastPubInFileSearch) {
      this.lastPubInFileSearch = this.inFileSearch;
      AppStorage.setOrCreate<InFileSearchState>(UI_KEY_IN_FILE_SEARCH, this.inFileSearch);
    }
    if (forceAll || this.gotoLineDialog !== this.lastPubGotoLineDialog) {
      this.lastPubGotoLineDialog = this.gotoLineDialog;
      AppStorage.setOrCreate<GotoLineDialogState>(UI_KEY_GOTO_LINE_DIALOG, this.gotoLineDialog);
    }
    if (forceAll || this.contextMenu !== this.lastPubContextMenu) {
      this.lastPubContextMenu = this.contextMenu;
      AppStorage.setOrCreate<ViewportContextMenuState>(UI_KEY_CONTEXT_MENU, this.contextMenu);
    }
    if (forceAll || this.selectionBubble !== this.lastPubSelectionBubble) {
      this.lastPubSelectionBubble = this.selectionBubble;
      AppStorage.setOrCreate<SelectionBubbleState>(UI_KEY_SELECTION_BUBBLE, this.selectionBubble);
    }
    if (forceAll || this.importProgress !== this.lastPubImportProgress) {
      this.lastPubImportProgress = this.importProgress;
      AppStorage.setOrCreate<ImportProgressState>(UI_KEY_IMPORT_PROGRESS, this.importProgress);
    }
    if (forceAll || this.zipConflict !== this.lastPubZipConflict) {
      this.lastPubZipConflict = this.zipConflict;
      AppStorage.setOrCreate<ZipConflictPromptState>(UI_KEY_ZIP_CONFLICT, this.zipConflict);
    }
    if (forceAll || this.authInvalid !== this.lastPubAuthInvalid) {
      this.lastPubAuthInvalid = this.authInvalid;
      AppStorage.setOrCreate<AuthInvalidRecoveryState>(UI_KEY_AUTH_INVALID, this.authInvalid);
    }
    if (forceAll || this.pendingDeleteConfirm !== this.lastPubPendingDelete) {
      this.lastPubPendingDelete = this.pendingDeleteConfirm;
      AppStorage.setOrCreate<PendingDeleteConfirmState>(UI_KEY_PENDING_DELETE, this.pendingDeleteConfirm);
    }
    if (forceAll || this.gitLargeImportPrompt !== this.lastPubGitLargeImportPrompt) {
      this.lastPubGitLargeImportPrompt = this.gitLargeImportPrompt;
      AppStorage.setOrCreate<GitLargeImportPromptState>(
        UI_KEY_GIT_LARGE_IMPORT_PROMPT,
        this.gitLargeImportPrompt
      );
    }
    if (forceAll || this.gitPanelVersion !== this.lastPubGitPanelVersion) {
      this.lastPubGitPanelVersion = this.gitPanelVersion;
      AppStorage.setOrCreate<GitPanelState>(UI_KEY_GIT_PANEL, this.cloneGitPanelForUi());
    }
    if (forceAll || this.gitDiffViewerVersion !== this.lastPubGitDiffViewerVersion) {
      this.lastPubGitDiffViewerVersion = this.gitDiffViewerVersion;
      AppStorage.setOrCreate<GitDiffViewerState>(
        UI_KEY_GIT_DIFF_VIEWER,
        this.cloneGitDiffViewerForUi()
      );
    }
    if (forceAll || this.gitBlobViewerVersion !== this.lastPubGitBlobViewerVersion) {
      this.lastPubGitBlobViewerVersion = this.gitBlobViewerVersion;
      AppStorage.setOrCreate<GitBlobViewerState>(
        UI_KEY_GIT_BLOB_VIEWER,
        this.cloneGitBlobViewerForUi()
      );
    }
    if (forceAll || this.gitBlameViewerVersion !== this.lastPubGitBlameViewerVersion) {
      this.lastPubGitBlameViewerVersion = this.gitBlameViewerVersion;
      AppStorage.setOrCreate<GitBlameViewerState>(
        UI_KEY_GIT_BLAME_VIEWER,
        this.cloneGitBlameViewerForUi()
      );
    }
  }

  private bumpRevision(): void {
    this.publishUiState(false);
    this.revision++;
    AppStorage.setOrCreate<number>(WORKSPACE_REVISION_KEY, this.revision);
  }

  public showToast(message: string, isError: boolean = false): void {
    if (this.toastTimerId >= 0) {
      clearTimeout(this.toastTimerId);
      this.toastTimerId = -1;
    }
    this.toastMessage = message;
    this.toastIsError = isError;
    this.bumpRevision();
    if (message.length > 0) {
      const durationMs: number = isError ? 5000 : 3200;
      this.toastTimerId = setTimeout(() => {
        this.toastTimerId = -1;
        this.dismissToast();
      }, durationMs);
    }
  }

  public dismissToast(): void {
    if (this.toastTimerId >= 0) {
      clearTimeout(this.toastTimerId);
      this.toastTimerId = -1;
    }
    if (this.toastMessage.length > 0) {
      this.toastMessage = '';
      this.toastIsError = false;
      this.bumpRevision();
    }
  }

  public setDrawerOpen(open: boolean): void {
    this.drawerOpenOverlay = open;
    this.bumpRevision();
  }

  public setSandboxViewVisible(visible: boolean): void {
    this.showSandboxViewInWelcome = visible;
    if (visible) {
      this.refreshSandboxStats();
    } else {
      this.bumpRevision();
    }
  }

  public notifyUiRefresh(): void {
    this.bumpRevision();
  }

  public attachMainWindow(win: window.Window): void {
    this.mainWindow = win;
    this.syncSystemBarAppearance();
  }

  public syncSystemBarAppearance(): void {
    if (this.mainWindow === null) {
      return;
    }
    const storedMode: number =
      AppStorage.get<number>(THEME_COLOR_MODE_KEY) ??
      ConfigurationConstant.ColorMode.COLOR_MODE_DARK;
    const isLight: boolean = storedMode === ConfigurationConstant.ColorMode.COLOR_MODE_LIGHT;
    const props: window.SystemBarProperties = {
      statusBarColor: '#00000000',
      navigationBarColor: '#00000000',
      statusBarContentColor: isLight ? '#0F172A' : '#ECEAF5',
      navigationBarContentColor: isLight ? '#0F172A' : '#ECEAF5'
    };
    try {
      void this.mainWindow.setWindowSystemBarProperties(props).catch(() => {
        // Best-effort system bar appearance sync
      });
    } catch (_e) {
      // Ignore if window is transitioning
    }
  }

  public toggleThemeColorMode(): void {
    const current: number =
      AppStorage.get<number>(THEME_COLOR_MODE_KEY) ??
      ConfigurationConstant.ColorMode.COLOR_MODE_DARK;
    const nextMode: number =
      current === ConfigurationConstant.ColorMode.COLOR_MODE_LIGHT
        ? ConfigurationConstant.ColorMode.COLOR_MODE_DARK
        : ConfigurationConstant.ColorMode.COLOR_MODE_LIGHT;
    AppStorage.setOrCreate<number>(THEME_COLOR_MODE_KEY, nextMode);
    if (this.abilityContext !== null) {
      try {
        this.abilityContext.getApplicationContext().setColorMode(nextMode);
      } catch (_e) {
        // AppStorage update already drives all ArkUI components and native viewport rendering
      }
    }
    this.syncSystemBarAppearance();
    this.syncViewportToNative();
  }

  public getDefaultFontSize(): number {
    return deviceInfo.deviceType === 'phone' ? 13 : 14;
  }

  public isPhoneDevice(): boolean {
    return deviceInfo.deviceType === 'phone';
  }

  private async ensureClangResourceHeadersExtracted(ctx: common.UIAbilityContext): Promise<void> {
    if (this.filesDir.length === 0) {
      return;
    }
    const targetRoot: string = `${this.filesDir}/clang_resource/include`;
    const sentinel: string = `${targetRoot}/stddef.h`;
    try {
      if (fs.accessSync(sentinel)) {
        return;
      }
    } catch (_e) {
      // Not extracted yet
    }
    try {
      this.ensureDirExistsRecursive(targetRoot);
      const extractedBundle: boolean = await this.extractClangResourceBundle(
        ctx,
        'clang_resource.bin',
        targetRoot
      );
      if (!extractedBundle) {
        await this.extractRawFileTree(ctx, 'clang_resource/include', targetRoot);
      }
    } catch (_err) {
      // Best-effort extraction; C/C++ fallback still operates without built-in headers
    }
  }

  private async extractClangResourceBundle(
    ctx: common.UIAbilityContext,
    rawBundlePath: string,
    destRoot: string
  ): Promise<boolean> {
    let bytes: Uint8Array;
    try {
      bytes = await ctx.resourceManager.getRawFileContent(rawBundlePath);
    } catch (_e) {
      return false;
    }
    if (bytes.byteLength < 8) {
      return false;
    }
    if (bytes[0] !== 0x43 || bytes[1] !== 0x52 || bytes[2] !== 0x48 || bytes[3] !== 0x42) {
      return false;
    }
    const view: DataView = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const fileCount: number = view.getUint32(4, true);
    let offset: number = 8;
    for (let i = 0; i < fileCount; i++) {
      if (offset + 4 > bytes.byteLength) {
        return false;
      }
      const pathLen: number = view.getUint32(offset, true);
      offset += 4;
      if (offset + pathLen + 4 > bytes.byteLength) {
        return false;
      }
      let relPath: string = '';
      for (let j = 0; j < pathLen; j++) {
        relPath += String.fromCharCode(bytes[offset + j]);
      }
      offset += pathLen;
      const dataLen: number = view.getUint32(offset, true);
      offset += 4;
      if (offset + dataLen > bytes.byteLength) {
        return false;
      }
      const destPath: string = `${destRoot}/${relPath}`;
      const lastSlash: number = destPath.lastIndexOf('/');
      if (lastSlash > 0) {
        this.ensureDirExistsRecursive(destPath.substring(0, lastSlash));
      }
      const outFile: fs.File = fs.openSync(
        destPath,
        fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC
      );
      try {
        if (dataLen > 0) {
          const sliceBuf: ArrayBuffer = bytes.buffer.slice(
            bytes.byteOffset + offset,
            bytes.byteOffset + offset + dataLen
          );
          fs.writeSync(outFile.fd, sliceBuf);
        }
      } finally {
        fs.closeSync(outFile);
      }
      offset += dataLen;
      if ((i & 7) === 7) {
        await new Promise<void>((resolve) => {
          setTimeout(() => {
            resolve();
          }, 0);
        });
      }
    }
    return true;
  }

  private ensureDirExistsRecursive(dirPath: string): void {
    const parts: Array<string> = dirPath.split('/');
    let cur: string = '';
    for (let i = 0; i < parts.length; i++) {
      if (parts[i].length === 0) {
        continue;
      }
      cur = `${cur}/${parts[i]}`;
      try {
        if (!fs.accessSync(cur)) {
          fs.mkdirSync(cur);
        }
      } catch (_e) {
        try {
          fs.mkdirSync(cur);
        } catch (_e2) {
          // Ignore already exists
        }
      }
    }
  }

  private async extractRawFileTree(
    ctx: common.UIAbilityContext,
    rawRelDir: string,
    destDir: string
  ): Promise<void> {
    let entries: Array<string> = [];
    try {
      entries = await ctx.resourceManager.getRawFileList(rawRelDir);
    } catch (_e) {
      return;
    }
    for (let i = 0; i < entries.length; i++) {
      const name: string = entries[i];
      if (name.length === 0) {
        continue;
      }
      const childRaw: string = `${rawRelDir}/${name}`;
      const childDest: string = `${destDir}/${name}`;
      try {
        const bytes: Uint8Array = await ctx.resourceManager.getRawFileContent(childRaw);
        const outFile: fs.File = fs.openSync(
          childDest,
          fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC
        );
        try {
          fs.writeSync(outFile.fd, bytes.buffer);
        } finally {
          fs.closeSync(outFile);
        }
      } catch (_fileErr) {
        // Likely a nested subdirectory inside rawfile/clang_resource/include
        this.ensureDirExistsRecursive(childDest);
        await this.extractRawFileTree(ctx, childRaw, childDest);
      }
    }
  }

  public async initialize(
    ctx: common.UIAbilityContext,
    initialSingleFileUri: string
  ): Promise<void> {
    this.abilityContext = ctx;
    this.filesDir = ctx.filesDir;
    this.cacheDir = ctx.cacheDir;
    this.tempDir = ctx.tempDir;

    if (!this.initialized) {
      this.initialized = true;
      NativeFacade.initSandboxAndCleanOrphans(this.filesDir, this.cacheDir, this.tempDir);
      // Defer built-in clang header extraction after initial frames so first-launch clicks never contend with disk I/O
      setTimeout(() => {
        void this.ensureClangResourceHeadersExtracted(ctx);
      }, 1500);
      NativeFacade.registerProgressCallback((payload: ProgressCallbackPayload) => {
        this.handleProgressCallback(payload);
      });
      NativeFacade.registerViewportEventCallback((ev: ViewportCanvasEvent) => {
        this.handleViewportCanvasEvent(ev);
      });
    }

    this.registry = NativeFacade.loadProjectsRegistry(this.filesDir);
    this.refreshSandboxStats();

    if (initialSingleFileUri.length > 0) {
      await this.openSingleFileFromWant(initialSingleFileUri);
      return;
    }

    if (this.registry.lastActiveProjectId.length > 0) {
      const target: ProjectDescriptor | null = this.findProjectById(this.registry.lastActiveProjectId);
      if (target !== null) {
        await this.openProjectInternal(target, true);
        return;
      }
    }

    this.mode = 'WELCOME_IDLE';
    this.bumpRevision();
  }

  public refreshSandboxStats(): void {
    if (this.filesDir.length === 0) {
      return;
    }
    this.sandboxStats = NativeFacade.getSandboxStorageStats(this.filesDir);
    this.bumpRevision();
  }

  private handleProgressCallback(payload: ProgressCallbackPayload): void {
    if (
      this.activeLargeGitBodyTaskId.length > 0 &&
      payload.taskId === this.activeLargeGitBodyTaskId
    ) {
      this.latestLargeGitBodyProgress = payload;
      if (this.gitLargeImportPrompt.visible) {
        const nowMs: number = Date.now();
        const shouldBump: boolean =
          nowMs - this.lastLargeGitProgressBumpMs >= 80 ||
          payload.filesDone <= 1 ||
          (payload.filesTotal > 0 && payload.filesDone >= payload.filesTotal);
        if (shouldBump) {
          this.lastLargeGitProgressBumpMs = nowMs;
          this.gitLargeImportPrompt = {
            visible: true,
            projectName: this.gitLargeImportPrompt.projectName,
            dotGitBytes: this.gitLargeImportPrompt.dotGitBytes,
            dotGitFiles: this.gitLargeImportPrompt.dotGitFiles,
            bodyCopyRunning: true,
            bodyCopyDone: false,
            bodyFilesDone: payload.filesDone,
            bodyFilesTotal: payload.filesTotal,
            bodyBytesDone: payload.bytesDone,
            bodyBytesTotal: payload.bytesTotal,
            bodyCurrentFile: payload.currentFile
          };
          this.bumpRevision();
        }
        return;
      }
    }

    if (this.importProgress.visible && payload.taskId === this.importProgress.taskId) {
      this.importProgress = {
        visible: true,
        taskId: payload.taskId,
        title: this.importProgress.title,
        phase: payload.phase,
        filesDone: payload.filesDone,
        filesTotal: payload.filesTotal,
        bytesDone: payload.bytesDone,
        bytesTotal: payload.bytesTotal,
        maxBytesLimit: this.importProgress.maxBytesLimit,
        currentFile: payload.currentFile
      };
      this.bumpRevision();
      return;
    }

    if (
      payload.phase === 'PROJECT_SEARCH' &&
      this.projectSearch.running &&
      payload.taskId === this.projectSearch.taskId
    ) {
      this.projectSearch.filesDone = payload.filesDone;
      this.projectSearch.filesTotal = payload.filesTotal;
      this.projectSearch.currentFile = payload.currentFile;
      this.projectSearchVersion++;
      this.bumpRevision();
      return;
    }

    if (
      payload.phase === 'SEMANTIC_INDEX' &&
      this.indexStatus.state === 'INDEXING' &&
      payload.taskId === this.indexStatus.activeTaskId
    ) {
      const nextPercent: number = payload.filesTotal > 0
        ? Math.min(99, Math.floor((payload.filesDone * 100) / payload.filesTotal))
        : 0;
      const prevPercent: number = this.indexStatus.percent;
      this.indexStatus.indexedFiles = payload.filesDone;
      this.indexStatus.totalFiles = payload.filesTotal;
      this.indexStatus.percent = nextPercent;
      this.indexStatusVersion++;
      const nowMs: number = Date.now();
      if (
        nowMs - this.lastIndexProgressBumpMs >= 120 ||
        nextPercent !== prevPercent ||
        (payload.filesTotal > 0 && payload.filesDone >= payload.filesTotal)
      ) {
        this.lastIndexProgressBumpMs = nowMs;
        this.bumpRevision();
      }
    }
  }

  private findProjectById(projectId: string): ProjectDescriptor | null {
    for (let i = 0; i < this.registry.projects.length; i++) {
      if (this.registry.projects[i].projectId === projectId) {
        return this.registry.projects[i];
      }
    }
    return null;
  }

  private upsertProjectInRegistry(project: ProjectDescriptor, setLastActive: boolean): void {
    const nextList: Array<ProjectDescriptor> = [];
    nextList.push(project);
    for (let i = 0; i < this.registry.projects.length; i++) {
      if (this.registry.projects[i].projectId !== project.projectId) {
        nextList.push(this.registry.projects[i]);
      }
    }
    this.registry = {
      version: 1,
      lastActiveProjectId: setLastActive ? project.projectId : this.registry.lastActiveProjectId,
      projects: nextList
    };
    NativeFacade.saveProjectsRegistry(this.filesDir, this.registry);
  }

  private saveRegistryOnly(): void {
    if (this.filesDir.length === 0) {
      return;
    }
    NativeFacade.saveProjectsRegistry(this.filesDir, this.registry);
  }

  private async tryActivateReadPermission(uri: string): Promise<string> {
    if (uri.length === 0) {
      return '授权 URI 为空';
    }
    try {
      const policy: fileShare.PolicyInfo = {
        uri: uri,
        operationMode: fileShare.OperationMode.READ_MODE
      };
      await fileShare.activatePermission([policy]);
      return '';
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      return `持久化授权激活失败 (code=${e.code}, ${e.message})`;
    }
  }

  public async openExistingProject(project: ProjectDescriptor): Promise<void> {
    await this.openProjectInternal(project, false);
  }

  private async openProjectInternal(
    project: ProjectDescriptor,
    _isAutoRestore: boolean
  ): Promise<void> {
    if (project.sourceKind === 'IN_PLACE_AUTHORIZED') {
      const permErr: string = await this.tryActivateReadPermission(project.externalUri);
      if (permErr.length > 0) {
        this.markAuthInvalid(project, permErr);
        return;
      }
      const rootStat: FileStatResult = NativeFacade.statFileReadOnly(project.rootFsPath, '');
      if (!rootStat.exists || !rootStat.isDir) {
        this.markAuthInvalid(
          project,
          '目标目录在软件外部已被移动、重命名或删除，当前无法读取。'
        );
        return;
      }
    } else {
      const rootStat: FileStatResult = NativeFacade.statFileReadOnly(project.rootFsPath, '');
      if (!rootStat.exists || !rootStat.isDir) {
        const invalidated: ProjectDescriptor = {
          projectId: project.projectId,
          displayName: project.displayName,
          sourceKind: project.sourceKind,
          externalUri: project.externalUri,
          rootFsPath: project.rootFsPath,
          sandboxFolderName: project.sandboxFolderName,
          lastOpenedEpochMs: project.lastOpenedEpochMs,
          authValid: false
        };
        this.upsertProjectInRegistry(invalidated, false);
        this.mode = 'WELCOME_IDLE';
        this.showToast(`沙箱项目副本目录不存在：${project.rootFsPath}`, true);
        return;
      }
    }

    if (this.activeProject !== null && this.activeProject.projectId !== project.projectId) {
      NativeFacade.clearDocumentBuffersByPrefix(`tab:${this.activeProject.projectId}:`);
    }
    this.cancelAndResetSemanticState();

    const updatedProject: ProjectDescriptor = {
      projectId: project.projectId,
      displayName: project.displayName,
      sourceKind: project.sourceKind,
      externalUri: project.externalUri,
      rootFsPath: project.rootFsPath,
      sandboxFolderName: project.sandboxFolderName,
      lastOpenedEpochMs: Date.now(),
      authValid: true
    };
    this.upsertProjectInRegistry(updatedProject, true);
    this.activeProject = updatedProject;
    this.authInvalid = {
      visible: false,
      projectId: '',
      displayName: '',
      externalUri: '',
      rootFsPath: '',
      reason: ''
    };
    this.mode = 'PROJECT_ACTIVE';
    this.activeSidebarSection = 'EXPLORER';
    this.showSandboxViewInWelcome = false;
    this.drawerOpenOverlay = false;

    this.tabs = [];
    this.activeTabRelPath = '';
    this.secondaryTabs = [];
    this.secondaryActiveTabRelPath = '';
    this.splitLayout.enabled = false;
    this.splitLayout.activePaneId = 0;
    this.splitLayout.lastFocusedMdRelPath = '';
    this.splitLayoutVersion++;
    this.docMetaCache.clear();
    this.structureCache.clear();
    this.collapsedOutlineNodeIds.clear();
    this.outlineVersion++;
    this.historyDropdownOpen = false;
    this.navHistory = createEmptyNavHistorySnapshot();
    this.cancelAndResetProjectSearch();
    this.resetGitState();
    this.treeRoots = [];
    this.treeVersion++;
    this.treeLocateHighlightRelPath = '';
    this.treeLocateScrollIndex = -1;
    this.dismissTransientOverlays();
    this.resetInFileSearchStateOnly();
    this.gotoLineDialog = { visible: false, inputValue: '', errorText: '' };
    this.syncViewportToNative();
    this.bumpRevision();

    await this.loadRootDirectory();
    await this.restoreProjectSession(updatedProject);
    this.refreshSandboxStats();
    void this.refreshGitStateForActiveProject();
    void this.triggerProjectSemanticIndex(false);
  }

  private markAuthInvalid(project: ProjectDescriptor, reason: string): void {
    const updated: ProjectDescriptor = {
      projectId: project.projectId,
      displayName: project.displayName,
      sourceKind: project.sourceKind,
      externalUri: project.externalUri,
      rootFsPath: project.rootFsPath,
      sandboxFolderName: project.sandboxFolderName,
      lastOpenedEpochMs: project.lastOpenedEpochMs,
      authValid: false
    };
    this.upsertProjectInRegistry(updated, true);
    this.cancelAndResetProjectSearch();
    this.cancelAndResetSemanticState();
    this.resetGitState();
    this.activeProject = null;
    this.tabs = [];
    this.activeTabRelPath = '';
    this.secondaryTabs = [];
    this.secondaryActiveTabRelPath = '';
    this.splitLayout.enabled = false;
    this.splitLayout.activePaneId = 0;
    this.splitLayout.lastFocusedMdRelPath = '';
    this.splitLayoutVersion++;
    this.mode = 'WELCOME_IDLE';
    this.authInvalid = {
      visible: true,
      projectId: updated.projectId,
      displayName: updated.displayName,
      externalUri: updated.externalUri,
      rootFsPath: updated.rootFsPath,
      reason: reason
    };
    this.bumpRevision();
  }

  public returnToWelcomeFromAuthInvalid(): void {
    this.authInvalid = {
      visible: false,
      projectId: '',
      displayName: '',
      externalUri: '',
      rootFsPath: '',
      reason: ''
    };
    this.registry = {
      version: this.registry.version,
      lastActiveProjectId: '',
      projects: this.registry.projects
    };
    this.saveRegistryOnly();
    this.mode = 'WELCOME_IDLE';
    this.bumpRevision();
  }

  public async reauthorizeInvalidProject(): Promise<void> {
    if (this.abilityContext === null) {
      return;
    }
    const targetProjectId: string = this.authInvalid.projectId;
    const oldProject: ProjectDescriptor | null = this.findProjectById(targetProjectId);
    try {
      const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(this.abilityContext);
      const opts: picker.DocumentSelectOptions = new picker.DocumentSelectOptions();
      opts.selectMode = picker.DocumentSelectMode.FOLDER;
      opts.maxSelectNumber = 1;
      const uris: Array<string> = await docPicker.select(opts);
      if (!uris || uris.length === 0) {
        return;
      }
      const newUri: string = uris[0];
      const newPath: string = new fileUri.FileUri(newUri).path;
      const policy: fileShare.PolicyInfo = {
        uri: newUri,
        operationMode: fileShare.OperationMode.READ_MODE
      };
      await fileShare.persistPermission([policy]);

      const folderName: string = extractBaseName(newPath);
      const refreshed: ProjectDescriptor = {
        projectId: oldProject !== null ? oldProject.projectId : computeDeterministicId('IN_PLACE_AUTHORIZED', newUri),
        displayName: folderName,
        sourceKind: 'IN_PLACE_AUTHORIZED',
        externalUri: newUri,
        rootFsPath: newPath,
        sandboxFolderName: '',
        lastOpenedEpochMs: Date.now(),
        authValid: true
      };
      await this.openProjectInternal(refreshed, false);
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      this.showToast(`重新授权失败 (code=${e.code}): ${e.message}`, true);
    }
  }

  public closeActiveProjectToWelcome(): void {
    this.persistCurrentSession();
    if (this.activeProject !== null) {
      NativeFacade.clearDocumentBuffersByPrefix(`tab:${this.activeProject.projectId}:`);
    }
    this.activeProject = null;
    this.tabs = [];
    this.activeTabRelPath = '';
    this.secondaryTabs = [];
    this.secondaryActiveTabRelPath = '';
    this.splitLayout.enabled = false;
    this.splitLayout.activePaneId = 0;
    this.splitLayout.lastFocusedMdRelPath = '';
    this.splitLayoutVersion++;
    this.docMetaCache.clear();
    this.structureCache.clear();
    this.collapsedOutlineNodeIds.clear();
    this.outlineVersion++;
    this.historyDropdownOpen = false;
    this.navHistory = NativeFacade.navHistoryReset('', '');
    this.cancelAndResetProjectSearch();
    this.cancelAndResetSemanticState();
    this.resetGitState();
    this.treeRoots = [];
    this.treeVersion++;
    this.showSandboxViewInWelcome = false;
    this.drawerOpenOverlay = false;
    this.dismissTransientOverlays();
    this.resetInFileSearchStateOnly();
    this.gotoLineDialog = { visible: false, inputValue: '', errorText: '' };
    this.mode = 'WELCOME_IDLE';
    this.registry = {
      version: this.registry.version,
      lastActiveProjectId: '',
      projects: this.registry.projects
    };
    this.saveRegistryOnly();
    this.syncViewportToNative();
    this.refreshSandboxStats();
    this.bumpRevision();
  }

  // ---- Folder & Zip Import ----

  public async pickAndOpenFolder(): Promise<void> {
    if (this.abilityContext === null) {
      return;
    }
    try {
      const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(this.abilityContext);
      const opts: picker.DocumentSelectOptions = new picker.DocumentSelectOptions();
      opts.selectMode = picker.DocumentSelectMode.FOLDER;
      opts.maxSelectNumber = 1;
      const uris: Array<string> = await docPicker.select(opts);
      if (!uris || uris.length === 0) {
        return;
      }
      const selectedUri: string = uris[0];
      const mappedPath: string = new fileUri.FileUri(selectedUri).path;
      const folderName: string = extractBaseName(mappedPath);

      if (deviceInfo.deviceType === 'phone') {
        await this.copyDirectoryIntoSandbox(mappedPath, folderName, PHONE_MAX_COPY_BYTES);
        return;
      }

      // Tablet / 2in1: prefer in-place persistent read-only authorization
      try {
        const policy: fileShare.PolicyInfo = {
          uri: selectedUri,
          operationMode: fileShare.OperationMode.READ_MODE
        };
        await fileShare.persistPermission([policy]);
        const project: ProjectDescriptor = {
          projectId: computeDeterministicId('IN_PLACE_AUTHORIZED', selectedUri),
          displayName: folderName,
          sourceKind: 'IN_PLACE_AUTHORIZED',
          externalUri: selectedUri,
          rootFsPath: mappedPath,
          sandboxFolderName: '',
          lastOpenedEpochMs: Date.now(),
          authValid: true
        };
        await this.openProjectInternal(project, false);
      } catch (permErr) {
        const pe: BusinessError = permErr as BusinessError;
        if (pe.code === 801 || pe.code === 201) {
          this.showToast(
            `当前设备或签名暂不支持目录持久化授权 (code=${pe.code})，已自动降级为私有沙箱安全复制。`,
            false
          );
          await this.copyDirectoryIntoSandbox(mappedPath, folderName, PHONE_MAX_COPY_BYTES);
        } else {
          this.showToast(`目录只读授权失败 (code=${pe.code}): ${pe.message}`, true);
        }
      }
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      this.showToast(`选择文件夹异常 (code=${e.code}): ${e.message}`, true);
    }
  }

  private async copyDirectoryIntoSandbox(
    srcDirPath: string,
    baseName: string,
    maxBytes: number
  ): Promise<void> {
    const conflict: ConflictCheckResult = NativeFacade.checkSandboxProjectConflict(
      this.filesDir,
      baseName
    );
    const targetName: string = conflict.exists ? conflict.suggestedRename : baseName;

    const dotGitStats: DotGitSizeStatsModel = await NativeFacade.measureDotGitDirectory(
      srcDirPath,
      DOT_GIT_SCAN_CAP_BYTES
    );
    if (
      dotGitStats.hasDotGit &&
      !dotGitStats.isGitFile &&
      dotGitStats.dotGitBytes >= PHONE_DOT_GIT_PROMPT_THRESHOLD_BYTES
    ) {
      await this.copyDirectoryWithLargeGitPrompt(
        srcDirPath,
        baseName,
        targetName,
        maxBytes,
        dotGitStats
      );
      return;
    }

    const taskId: string = `copy_${Date.now()}`;

    this.importProgress = {
      visible: true,
      taskId: taskId,
      title: `正在复制「${baseName}」到私有沙箱`,
      phase: 'SCANNING',
      filesDone: 0,
      filesTotal: 0,
      bytesDone: 0,
      bytesTotal: 0,
      maxBytesLimit: maxBytes,
      currentFile: ''
    };
    this.bumpRevision();

    const result: ImportTaskResult = await NativeFacade.startDirectoryCopyToSandbox(
      taskId,
      srcDirPath,
      this.filesDir,
      targetName,
      maxBytes,
      false
    );

    this.importProgress = {
      visible: false,
      taskId: '',
      title: '',
      phase: 'DONE',
      filesDone: 0,
      filesTotal: 0,
      bytesDone: 0,
      bytesTotal: 0,
      maxBytesLimit: maxBytes,
      currentFile: ''
    };

    if (!result.ok) {
      this.bumpRevision();
      this.showToast(
        mapImportErrorToMessage(result.errorCode, result.message, maxBytes),
        result.errorCode !== 'CANCELLED'
      );
      return;
    }

    await this.openImportedSandboxDirectoryProject(targetName, result.projectPath);
    this.showToast(
      `已导入沙箱只读副本「${targetName}」（${result.totalFiles} 个文件，${formatByteSize(result.totalBytes)}）`,
      false
    );
  }

  private async openImportedSandboxDirectoryProject(
    targetName: string,
    projectPath: string
  ): Promise<void> {
    const projectId: string = computeDeterministicId('SANDBOX_DIR_COPY', targetName);
    // Ensure no stale index DB from a previously deleted project with the same sandbox folder name leaks in
    NativeFacade.clearProjectIndexCache(this.filesDir, projectId);
    NativeFacade.clearProjectIndexCache(
      this.filesDir,
      computeDeterministicId('SANDBOX_ZIP_EXTRACT', targetName)
    );
    const project: ProjectDescriptor = {
      projectId: projectId,
      displayName: targetName,
      sourceKind: 'SANDBOX_DIR_COPY',
      externalUri: '',
      rootFsPath: projectPath,
      sandboxFolderName: targetName,
      lastOpenedEpochMs: Date.now(),
      authValid: true
    };
    this.refreshSandboxStats();
    await this.openProjectInternal(project, false);
  }

  private resolveLargeGitDecision(decision: LargeGitImportDecision): void {
    if (this.largeGitImportDecision !== 'PENDING') {
      return;
    }
    this.largeGitImportDecision = decision;
    const resolver: ((d: LargeGitImportDecision) => void) | null = this.largeGitDecisionResolver;
    this.largeGitDecisionResolver = null;
    if (resolver !== null) {
      resolver(decision);
    }
  }

  public chooseLightweightGitImport(): void {
    if (this.largeGitImportDecision !== 'PENDING') {
      return;
    }
    this.gitLargeImportPrompt = createEmptyGitLargeImportPromptState();
    this.bumpRevision();
    this.resolveLargeGitDecision('SKIP_GIT');
  }

  public chooseFullGitImport(): void {
    if (this.largeGitImportDecision !== 'PENDING') {
      return;
    }
    this.gitLargeImportPrompt = createEmptyGitLargeImportPromptState();
    this.bumpRevision();
    this.resolveLargeGitDecision('KEEP_GIT');
  }

  public cancelGitLargeImport(): void {
    if (!this.gitLargeImportPrompt.visible && this.largeGitImportDecision !== 'PENDING') {
      return;
    }
    this.gitLargeImportPrompt = createEmptyGitLargeImportPromptState();
    if (this.activeLargeGitBodyTaskId.length > 0) {
      NativeFacade.cancelBackgroundTask(this.activeLargeGitBodyTaskId);
    }
    this.bumpRevision();
    this.resolveLargeGitDecision('CANCELLED');
  }

  private getLatestLargeGitBodyProgress(): ProgressCallbackPayload | null {
    return this.latestLargeGitBodyProgress;
  }

  private async copyDirectoryWithLargeGitPrompt(
    srcDirPath: string,
    baseName: string,
    targetName: string,
    maxBytes: number,
    dotGitStats: DotGitSizeStatsModel
  ): Promise<void> {
    const bodyTaskId: string = `copy_body_${Date.now()}`;
    this.activeLargeGitBodyTaskId = bodyTaskId;
    this.largeGitImportDecision = 'PENDING';
    this.largeGitDecisionResolver = null;
    this.lastLargeGitProgressBumpMs = 0;
    this.latestLargeGitBodyProgress = null;

    const decisionPromise: Promise<LargeGitImportDecision> = new Promise<LargeGitImportDecision>(
      (resolve: (value: LargeGitImportDecision) => void) => {
        this.largeGitDecisionResolver = resolve;
      }
    );

    this.gitLargeImportPrompt = {
      visible: true,
      projectName: baseName,
      dotGitBytes: dotGitStats.dotGitBytes,
      dotGitFiles: dotGitStats.dotGitFiles,
      bodyCopyRunning: true,
      bodyCopyDone: false,
      bodyFilesDone: 0,
      bodyFilesTotal: 0,
      bodyBytesDone: 0,
      bodyBytesTotal: 0,
      bodyCurrentFile: ''
    };
    this.bumpRevision();

    let bodyCompleted: boolean = false;
    let bodyFailedWhilePending: boolean = false;
    const bodyCopyPromise: Promise<ImportTaskResult> = NativeFacade.startDirectoryCopyToSandbox(
      bodyTaskId,
      srcDirPath,
      this.filesDir,
      targetName,
      maxBytes,
      true
    ).then((res: ImportTaskResult): ImportTaskResult => {
      bodyCompleted = true;
      if (
        this.activeLargeGitBodyTaskId === bodyTaskId &&
        this.largeGitImportDecision === 'PENDING'
      ) {
        if (!res.ok) {
          bodyFailedWhilePending = true;
          this.gitLargeImportPrompt = createEmptyGitLargeImportPromptState();
          this.bumpRevision();
          this.resolveLargeGitDecision('CANCELLED');
        } else {
          this.gitLargeImportPrompt = {
            visible: true,
            projectName: this.gitLargeImportPrompt.projectName,
            dotGitBytes: this.gitLargeImportPrompt.dotGitBytes,
            dotGitFiles: this.gitLargeImportPrompt.dotGitFiles,
            bodyCopyRunning: false,
            bodyCopyDone: true,
            bodyFilesDone: res.totalFiles,
            bodyFilesTotal: res.totalFiles,
            bodyBytesDone: res.totalBytes,
            bodyBytesTotal: res.totalBytes,
            bodyCurrentFile: ''
          };
          this.bumpRevision();
        }
      }
      return res;
    });

    const decision: LargeGitImportDecision = await decisionPromise;

    if (bodyFailedWhilePending) {
      const failRes: ImportTaskResult = await bodyCopyPromise;
      this.activeLargeGitBodyTaskId = '';
      this.latestLargeGitBodyProgress = null;
      this.showToast(
        mapImportErrorToMessage(failRes.errorCode, failRes.message, maxBytes),
        failRes.errorCode !== 'CANCELLED'
      );
      return;
    }

    if (decision === 'CANCELLED') {
      const settledBodyRes: ImportTaskResult = await bodyCopyPromise;
      this.activeLargeGitBodyTaskId = '';
      this.latestLargeGitBodyProgress = null;
      if (settledBodyRes.ok && settledBodyRes.projectPath.length > 0) {
        NativeFacade.deleteSandboxProjectCopy(
          this.filesDir,
          targetName,
          computeDeterministicId('SANDBOX_DIR_COPY', targetName)
        );
        this.refreshSandboxStats();
      }
      this.showToast('已取消导入并清理临时目录。', false);
      return;
    }

    if (!bodyCompleted) {
      const latestProg: ProgressCallbackPayload | null = this.getLatestLargeGitBodyProgress();
      this.importProgress = {
        visible: true,
        taskId: bodyTaskId,
        title: decision === 'SKIP_GIT'
          ? `正在轻量化复制「${baseName}」（跳过 .git）`
          : `正在复制「${baseName}」项目源码本体`,
        phase: latestProg !== null ? latestProg.phase : 'COPYING',
        filesDone: latestProg !== null ? latestProg.filesDone : 0,
        filesTotal: latestProg !== null ? latestProg.filesTotal : 0,
        bytesDone: latestProg !== null ? latestProg.bytesDone : 0,
        bytesTotal: latestProg !== null ? latestProg.bytesTotal : 0,
        maxBytesLimit: maxBytes,
        currentFile: latestProg !== null ? latestProg.currentFile : ''
      };
      this.bumpRevision();
    }

    const bodyResult: ImportTaskResult = await bodyCopyPromise;
    this.activeLargeGitBodyTaskId = '';
    this.latestLargeGitBodyProgress = null;

    if (decision === 'SKIP_GIT') {
      if (this.importProgress.visible && this.importProgress.taskId === bodyTaskId) {
        this.importProgress = {
          visible: false,
          taskId: '',
          title: '',
          phase: 'DONE',
          filesDone: 0,
          filesTotal: 0,
          bytesDone: 0,
          bytesTotal: 0,
          maxBytesLimit: maxBytes,
          currentFile: ''
        };
      }
      if (!bodyResult.ok) {
        this.bumpRevision();
        this.showToast(
          mapImportErrorToMessage(bodyResult.errorCode, bodyResult.message, maxBytes),
          bodyResult.errorCode !== 'CANCELLED'
        );
        return;
      }
      await this.openImportedSandboxDirectoryProject(targetName, bodyResult.projectPath);
      this.showToast(
        `已轻量化导入「${targetName}」（跳过 ${formatByteSize(dotGitStats.dotGitBytes)} 的 .git 历史，共 ${bodyResult.totalFiles} 个文件）`,
        false
      );
      return;
    }

    // decision === 'KEEP_GIT'
    if (!bodyResult.ok) {
      this.importProgress = {
        visible: false,
        taskId: '',
        title: '',
        phase: 'DONE',
        filesDone: 0,
        filesTotal: 0,
        bytesDone: 0,
        bytesTotal: 0,
        maxBytesLimit: maxBytes,
        currentFile: ''
      };
      this.bumpRevision();
      this.showToast(
        mapImportErrorToMessage(bodyResult.errorCode, bodyResult.message, maxBytes),
        bodyResult.errorCode !== 'CANCELLED'
      );
      return;
    }

    const gitTaskId: string = `copy_git_${Date.now()}`;
    this.importProgress = {
      visible: true,
      taskId: gitTaskId,
      title: `正在补充复制「${baseName}」的 .git 仓库记录`,
      phase: 'COPYING_GIT',
      filesDone: 0,
      filesTotal: dotGitStats.dotGitFiles,
      bytesDone: 0,
      bytesTotal: dotGitStats.dotGitBytes,
      maxBytesLimit: maxBytes,
      currentFile: '.git'
    };
    this.bumpRevision();

    const gitResult: ImportTaskResult = await NativeFacade.copyDotGitIntoSandboxProject(
      gitTaskId,
      srcDirPath,
      bodyResult.projectPath,
      maxBytes,
      bodyResult.totalBytes
    );

    this.importProgress = {
      visible: false,
      taskId: '',
      title: '',
      phase: 'DONE',
      filesDone: 0,
      filesTotal: 0,
      bytesDone: 0,
      bytesTotal: 0,
      maxBytesLimit: maxBytes,
      currentFile: ''
    };

    if (gitResult.ok) {
      await this.openImportedSandboxDirectoryProject(targetName, bodyResult.projectPath);
      this.showToast(
        `已完整导入「${targetName}」（含 .git 仓库记录，共 ${formatByteSize(bodyResult.totalBytes + gitResult.totalBytes)}）`,
        false
      );
      return;
    }

    // Preserve already-copied lightweight body project even when Phase 2 .git copy fails or is cancelled
    await this.openImportedSandboxDirectoryProject(targetName, bodyResult.projectPath);
    if (
      gitResult.errorCode === 'SIZE_LIMIT_EXCEEDED' ||
      gitResult.errorCode === 'DISK_SPACE_INSUFFICIENT'
    ) {
      const limitMb: number = Math.round(maxBytes / (1024 * 1024));
      const limitReason: string = gitResult.errorCode === 'DISK_SPACE_INSUFFICIENT'
        ? '沙箱可用存储空间不足'
        : `补充 .git 后超出沙箱上限（${limitMb} MB）`;
      this.showToast(
        `由于${limitReason}，已为您以轻量化模式打开「${targetName}」（跳过 .git）。`,
        true
      );
    } else if (gitResult.errorCode === 'CANCELLED') {
      this.showToast(
        `已取消 .git 仓库复制，已为您以轻量化模式打开「${targetName}」。`,
        false
      );
    } else {
      this.showToast(
        `.git 仓库复制失败，已为您以轻量化模式打开「${targetName}」。`,
        true
      );
    }
  }

  public async pickAndImportZip(): Promise<void> {
    if (this.abilityContext === null) {
      return;
    }
    let tempZipPath: string = '';
    try {
      const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(this.abilityContext);
      const opts: picker.DocumentSelectOptions = new picker.DocumentSelectOptions();
      opts.maxSelectNumber = 1;
      opts.fileSuffixFilters = ['.zip'];
      const uris: Array<string> = await docPicker.select(opts);
      if (!uris || uris.length === 0) {
        return;
      }

      const selectedUri: string = uris[0];
      const fileName: string = extractBaseName(selectedUri);
      if (!fileName.toLowerCase().endsWith('.zip')) {
        this.showToast('仅支持导入 .zip 扩展名的未加密源码压缩包。', true);
        return;
      }

      tempZipPath = `${this.tempDir}/import_${Date.now()}.zip`;
      this.streamExternalFileReadOnlyToTemp(selectedUri, tempZipPath);

      const baseProjectName: string = stripZipSuffix(fileName);
      const maxBytes: number = deviceInfo.deviceType === 'phone'
        ? PHONE_MAX_COPY_BYTES
        : TABLET_PC_MAX_ZIP_BYTES;

      const conflict: ConflictCheckResult = NativeFacade.checkSandboxProjectConflict(
        this.filesDir,
        baseProjectName
      );
      if (conflict.exists) {
        this.zipConflict = {
          visible: true,
          tempZipPath: tempZipPath,
          baseProjectName: baseProjectName,
          suggestedRename: conflict.suggestedRename,
          maxBytesLimit: maxBytes
        };
        this.bumpRevision();
        return;
      }

      await this.executeZipExtract(tempZipPath, baseProjectName, false, maxBytes);
    } catch (err) {
      this.safeDeleteFile(tempZipPath);
      const e: BusinessError = err as BusinessError;
      this.showToast(`读取 .zip 压缩包失败 (code=${e.code}): ${e.message}`, true);
    }
  }

  private streamExternalFileReadOnlyToTemp(sourceUri: string, destPath: string): void {
    const srcFile: fs.File = fs.openSync(sourceUri, fs.OpenMode.READ_ONLY);
    const dstFile: fs.File = fs.openSync(
      destPath,
      fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC
    );
    const buf: ArrayBuffer = new ArrayBuffer(65536);
    try {
      while (true) {
        const nRead: number = fs.readSync(srcFile.fd, buf);
        if (nRead <= 0) {
          break;
        }
        fs.writeSync(dstFile.fd, buf, { length: nRead });
      }
    } finally {
      fs.closeSync(srcFile);
      fs.closeSync(dstFile);
    }
  }

  private safeDeleteFile(path: string): void {
    if (path.length === 0) {
      return;
    }
    try {
      if (fs.accessSync(path)) {
        fs.unlinkSync(path);
      }
    } catch (_e) {
      // Ignore cleanup failure
    }
  }

  public async resolveZipConflictOpenExisting(): Promise<void> {
    const targetName: string = this.zipConflict.baseProjectName;
    const tempZip: string = this.zipConflict.tempZipPath;
    this.zipConflict = {
      visible: false,
      tempZipPath: '',
      baseProjectName: '',
      suggestedRename: '',
      maxBytesLimit: PHONE_MAX_COPY_BYTES
    };
    this.safeDeleteFile(tempZip);
    this.bumpRevision();

    const expectedPath: string = `${this.filesDir}/projects/${targetName}`;
    let existing: ProjectDescriptor | null = null;
    for (let i = 0; i < this.registry.projects.length; i++) {
      const p: ProjectDescriptor = this.registry.projects[i];
      if (p.rootFsPath === expectedPath || p.sandboxFolderName === targetName) {
        existing = p;
        break;
      }
    }
    if (existing === null) {
      existing = {
        projectId: computeDeterministicId('SANDBOX_ZIP_EXTRACT', targetName),
        displayName: targetName,
        sourceKind: 'SANDBOX_ZIP_EXTRACT',
        externalUri: '',
        rootFsPath: expectedPath,
        sandboxFolderName: targetName,
        lastOpenedEpochMs: Date.now(),
        authValid: true
      };
    }
    await this.openProjectInternal(existing, false);
  }

  public async resolveZipConflictOverwrite(): Promise<void> {
    const tempZip: string = this.zipConflict.tempZipPath;
    const targetName: string = this.zipConflict.baseProjectName;
    const maxBytes: number = this.zipConflict.maxBytesLimit;
    this.zipConflict = {
      visible: false,
      tempZipPath: '',
      baseProjectName: '',
      suggestedRename: '',
      maxBytesLimit: PHONE_MAX_COPY_BYTES
    };
    await this.executeZipExtract(tempZip, targetName, true, maxBytes);
  }

  public async resolveZipConflictRename(): Promise<void> {
    const tempZip: string = this.zipConflict.tempZipPath;
    const targetName: string = this.zipConflict.suggestedRename;
    const maxBytes: number = this.zipConflict.maxBytesLimit;
    this.zipConflict = {
      visible: false,
      tempZipPath: '',
      baseProjectName: '',
      suggestedRename: '',
      maxBytesLimit: PHONE_MAX_COPY_BYTES
    };
    await this.executeZipExtract(tempZip, targetName, false, maxBytes);
  }

  public cancelZipConflict(): void {
    const tempZip: string = this.zipConflict.tempZipPath;
    this.zipConflict = {
      visible: false,
      tempZipPath: '',
      baseProjectName: '',
      suggestedRename: '',
      maxBytesLimit: PHONE_MAX_COPY_BYTES
    };
    this.safeDeleteFile(tempZip);
    this.bumpRevision();
  }

  private async executeZipExtract(
    tempZipPath: string,
    targetProjectName: string,
    overwriteExisting: boolean,
    maxBytes: number
  ): Promise<void> {
    const taskId: string = `zip_${Date.now()}`;
    this.importProgress = {
      visible: true,
      taskId: taskId,
      title: `正在安全解压「${targetProjectName}」`,
      phase: 'EXTRACTING',
      filesDone: 0,
      filesTotal: 0,
      bytesDone: 0,
      bytesTotal: 0,
      maxBytesLimit: maxBytes,
      currentFile: ''
    };
    this.bumpRevision();

    let result: ImportTaskResult;
    try {
      result = await NativeFacade.startZipExtractToSandbox(
        taskId,
        tempZipPath,
        this.filesDir,
        targetProjectName,
        overwriteExisting,
        maxBytes
      );
    } finally {
      this.safeDeleteFile(tempZipPath);
    }

    this.importProgress = {
      visible: false,
      taskId: '',
      title: '',
      phase: 'DONE',
      filesDone: 0,
      filesTotal: 0,
      bytesDone: 0,
      bytesTotal: 0,
      maxBytesLimit: maxBytes,
      currentFile: ''
    };

    if (!result.ok) {
      this.bumpRevision();
      this.showToast(
        mapImportErrorToMessage(result.errorCode, result.message, maxBytes),
        result.errorCode !== 'CANCELLED'
      );
      return;
    }

    const projectId: string = computeDeterministicId('SANDBOX_ZIP_EXTRACT', targetProjectName);
    if (overwriteExisting) {
      NativeFacade.clearProjectIndexCache(this.filesDir, projectId);
      NativeFacade.clearProjectIndexCache(
        this.filesDir,
        computeDeterministicId('SANDBOX_DIR_COPY', targetProjectName)
      );
    }

    const project: ProjectDescriptor = {
      projectId: projectId,
      displayName: targetProjectName,
      sourceKind: 'SANDBOX_ZIP_EXTRACT',
      externalUri: '',
      rootFsPath: result.projectPath,
      sandboxFolderName: targetProjectName,
      lastOpenedEpochMs: Date.now(),
      authValid: true
    };
    this.refreshSandboxStats();
    await this.openProjectInternal(project, false);
    this.showToast(
      `已安全解压「${targetProjectName}」（${result.totalFiles} 个文件，${formatByteSize(result.totalBytes)}）`,
      false
    );
  }

  public cancelCurrentImport(): void {
    if (this.importProgress.visible && this.importProgress.taskId.length > 0) {
      NativeFacade.cancelBackgroundTask(this.importProgress.taskId);
    }
  }

  // ---- Single-File Mode (REQ-OPEN-05) ----

  public async openSingleFileFromWant(uri: string): Promise<void> {
    if (uri.length === 0 || this.tempDir.length === 0) {
      return;
    }

    // Suspend active project session cleanly if currently in project mode
    if (this.mode === 'PROJECT_ACTIVE' && this.activeProject !== null) {
      this.persistCurrentSession();
      this.suspendedProject = this.activeProject;
      this.suspendedTabs = this.tabs.slice();
      this.suspendedActiveTabRelPath = this.activeTabRelPath;
      this.suspendedSecondaryTabs = this.secondaryTabs.slice();
      this.suspendedSecondaryActiveTabRelPath = this.secondaryActiveTabRelPath;
      this.suspendedSplitEnabled = this.splitLayout.enabled;
      this.suspendedActivePaneId = this.splitLayout.activePaneId;
      this.suspendedLastFocusedMdRelPath = this.splitLayout.lastFocusedMdRelPath;
      this.suspendedTreeRoots = this.treeRoots.slice();
      this.suspendedDocMetas.clear();
      this.docMetaCache.forEach((doc: DocumentMetaModel, key: string) => {
        this.suspendedDocMetas.set(key, doc);
      });
    }

    // Close previous single-file buffer and clean temporary copy before opening a new one
    if (this.singleFileBanner !== null && this.singleFileBanner.tempFilePath.length > 0) {
      NativeFacade.closeDocumentBuffer(
        this.getDocKeyForSingleFile(this.singleFileBanner.tempFilePath)
      );
    }
    this.cleanupSingleFileTempDir();

    const singleRoot: string = `${this.tempDir}/single_files`;
    const sessionDir: string = `${singleRoot}/sess_${Date.now()}`;
    const fileName: string = extractBaseName(uri);
    const destPath: string = `${sessionDir}/${fileName}`;

    try {
      if (!fs.accessSync(singleRoot)) {
        fs.mkdirSync(singleRoot);
      }
      fs.mkdirSync(sessionDir);

      const srcFile: fs.File = fs.openSync(uri, fs.OpenMode.READ_ONLY);
      const dstFile: fs.File = fs.openSync(
        destPath,
        fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC
      );
      const buf: ArrayBuffer = new ArrayBuffer(65536);
      let totalBytes: number = 0;
      let exceeded: boolean = false;

      try {
        while (true) {
          const nRead: number = fs.readSync(srcFile.fd, buf);
          if (nRead <= 0) {
            break;
          }
          totalBytes += nRead;
          if (totalBytes > SINGLE_FILE_MAX_BYTES) {
            exceeded = true;
            break;
          }
          fs.writeSync(dstFile.fd, buf, { length: nRead });
        }
      } finally {
        fs.closeSync(srcFile);
        fs.closeSync(dstFile);
      }

      if (exceeded) {
        this.removeDirRecursive(sessionDir);
        this.singleFileBanner = {
          tempDirSessionPath: '',
          tempFilePath: '',
          fileName: fileName,
          sourceUri: uri,
          fileSizeBytes: totalBytes
        };
        this.singleFileDoc = {
          ok: true,
          docKey: '',
          tier: 'TIER3_OVERSIZE',
          encoding: 'UTF-8',
          hasEncodingWarning: false,
          fileSizeBytes: totalBytes,
          mtimeNs: '0',
          totalLines: 0,
          maxLineBytes: 0,
          errorMessage: '文件大小超出单文件阅读上限（50 MB），为保护设备内存稳定性已跳过加载'
        };
      } else {
        const singleDocKey: string = this.getDocKeyForSingleFile(destPath);
        this.singleFileBanner = {
          tempDirSessionPath: sessionDir,
          tempFilePath: destPath,
          fileName: fileName,
          sourceUri: uri,
          fileSizeBytes: totalBytes
        };
        this.singleFileDoc = await NativeFacade.openDocumentBuffer(singleDocKey, destPath);
      }

      this.singleFileTopLine = 1;
      this.singleFileTopLineSubPx = 0;
      this.singleFileScrollXPx = 0;
      this.singleFileActiveLine = 1;
      this.dismissTransientOverlays();
      this.closeGitDiffViewer();
      this.closeGitBlobViewer();
      this.closeGitBlameViewer();
      this.referencesPanel = createEmptyReferencesPanelState();
      this.referencesVersion++;
      this.candidatePicker = createEmptyCandidatePickerState();
      this.resetInFileSearchStateOnly();
      this.gotoLineDialog = { visible: false, inputValue: '', errorText: '' };
      this.mode = 'SINGLE_FILE_MODAL';
      this.scrollRestoreTokenByPane[0]++;
      this.drawerOpenOverlay = false;
      this.syncViewportToNative();
      this.bumpRevision();
      if (this.singleFileDoc !== null && this.singleFileDoc.ok && this.singleFileDoc.tier === 'TIER1_FULL') {
        void this.loadDocumentStructureAndApplyFolds(
          this.getDocKeyForSingleFile(destPath),
          fileName,
          [],
          0
        );
      }
    } catch (err) {
      this.removeDirRecursive(sessionDir);
      const e: BusinessError = err as BusinessError;
      this.showToast(`打开外部单文件失败 (code=${e.code}): ${e.message}`, true);
    }
  }

  public async closeSingleFileMode(): Promise<void> {
    if (this.singleFileBanner !== null && this.singleFileBanner.tempFilePath.length > 0) {
      const singleKey: string = this.getDocKeyForSingleFile(this.singleFileBanner.tempFilePath);
      NativeFacade.closeDocumentBuffer(singleKey);
      this.structureCache.delete(singleKey);
      this.collapsedOutlineNodeIds.delete(singleKey);
      this.outlineVersion++;
    }
    this.cleanupSingleFileTempDir();
    this.singleFileBanner = null;
    this.singleFileDoc = null;
    this.singleFileTopLine = 1;
    this.singleFileTopLineSubPx = 0;
    this.singleFileScrollXPx = 0;
    this.singleFileActiveLine = 1;
    this.dismissTransientOverlays();
    this.resetInFileSearchStateOnly();
    this.gotoLineDialog = { visible: false, inputValue: '', errorText: '' };

    if (this.suspendedProject !== null) {
      const restoredProject: ProjectDescriptor = this.suspendedProject;
      this.activeProject = restoredProject;
      this.tabs = this.suspendedTabs.slice();
      this.activeTabRelPath = this.suspendedActiveTabRelPath;
      this.secondaryTabs = this.suspendedSecondaryTabs.slice();
      this.secondaryActiveTabRelPath = this.suspendedSecondaryActiveTabRelPath;
      this.splitLayout.enabled = this.splitLayout.supported && this.suspendedSplitEnabled;
      this.splitLayout.activePaneId = this.splitLayout.enabled ? this.suspendedActivePaneId : 0;
      this.splitLayout.lastFocusedMdRelPath = this.suspendedLastFocusedMdRelPath;
      this.splitLayoutVersion++;
      this.treeRoots = this.suspendedTreeRoots.slice();
      this.treeVersion++;
      this.outlineVersion++;
      this.docMetaCache.clear();
      this.suspendedDocMetas.forEach((doc: DocumentMetaModel, key: string) => {
        this.docMetaCache.set(key, doc);
      });

      this.suspendedProject = null;
      this.suspendedTabs = [];
      this.suspendedActiveTabRelPath = '';
      this.suspendedSecondaryTabs = [];
      this.suspendedSecondaryActiveTabRelPath = '';
      this.suspendedSplitEnabled = false;
      this.suspendedActivePaneId = 0;
      this.suspendedLastFocusedMdRelPath = '';
      this.suspendedTreeRoots = [];
      this.suspendedDocMetas.clear();

      this.mode = 'PROJECT_ACTIVE';
      this.scrollRestoreTokenByPane[0]++;
      this.scrollRestoreTokenByPane[1]++;
      this.syncViewportToNative();
      this.bumpRevision();

      if (this.activeTabRelPath.length > 0 && !this.docMetaCache.has(this.activeTabRelPath)) {
        await this.loadDocumentForTab(this.activeTabRelPath);
      }
      if (
        this.splitLayout.enabled &&
        this.secondaryActiveTabRelPath.length > 0 &&
        !this.docMetaCache.has(this.secondaryActiveTabRelPath)
      ) {
        await this.loadDocumentForTab(this.secondaryActiveTabRelPath);
      }
      await this.checkActiveTabExternalChange(this.getEffectiveActivePaneId());
      void this.syncActiveTabGitGutterMarkers();
      return;
    }

    this.mode = 'WELCOME_IDLE';
    this.syncViewportToNative();
    this.bumpRevision();
  }

  private cleanupSingleFileTempDir(): void {
    if (this.singleFileBanner !== null && this.singleFileBanner.tempDirSessionPath.length > 0) {
      this.removeDirRecursive(this.singleFileBanner.tempDirSessionPath);
    }
  }

  private removeDirRecursive(dirPath: string): void {
    if (dirPath.length === 0) {
      return;
    }
    try {
      if (fs.accessSync(dirPath)) {
        fs.rmdirSync(dirPath);
      }
    } catch (_e) {
      // Ignore cleanup errors
    }
  }

  // ---- File Tree (Zero Exclusion Lazy Loading) ----

  private async loadRootDirectory(): Promise<void> {
    if (this.activeProject === null) {
      return;
    }
    this.treeLoading = true;
    this.bumpRevision();

    const res: DirectoryListResult = await NativeFacade.listDirectoryZeroExclusion(
      this.activeProject.rootFsPath,
      ''
    );
    this.treeLoading = false;
    if (res.ok) {
      this.treeRoots = buildTreeNodesFromEntries(res.entries, 0);
    } else {
      this.treeRoots = [];
    }
    this.treeVersion++;
    this.bumpRevision();
  }

  public async toggleDirectoryNode(node: FileTreeNode): Promise<void> {
    if (!node.isDir || this.activeProject === null) {
      return;
    }
    // Resolve canonical live node inside this.treeRoots because ArkUI @Prop deep-clones FileTreeNode
    const targetProjectId: string = this.activeProject.projectId;
    const liveNode: FileTreeNode | null = this.findTreeNodeByRelPath(this.treeRoots, node.relPath);
    if (liveNode === null || !liveNode.isDir) {
      return;
    }
    if (liveNode.expanded) {
      liveNode.expanded = false;
      this.treeVersion++;
      this.bumpRevision();
      return;
    }

    if (!liveNode.loaded) {
      if (liveNode.loading) {
        return;
      }
      liveNode.loading = true;
      this.treeVersion++;
      this.bumpRevision();
      const res: DirectoryListResult = await NativeFacade.listDirectoryZeroExclusion(
        this.activeProject.rootFsPath,
        liveNode.relPath
      );
      if (this.activeProject === null || this.activeProject.projectId !== targetProjectId) {
        return;
      }
      liveNode.loading = false;
      liveNode.loaded = true;
      if (res.ok) {
        liveNode.children = buildTreeNodesFromEntries(res.entries, liveNode.depth + 1);
      } else {
        liveNode.children = [];
      }
    }
    liveNode.expanded = true;
    this.treeVersion++;
    this.bumpRevision();
  }

  public collapseAllTreeNodes(): void {
    this.collapseNodesRecursive(this.treeRoots);
    this.treeVersion++;
    this.bumpRevision();
  }

  private collapseNodesRecursive(nodes: Array<FileTreeNode>): void {
    for (let i = 0; i < nodes.length; i++) {
      nodes[i].expanded = false;
      if (nodes[i].children.length > 0) {
        this.collapseNodesRecursive(nodes[i].children);
      }
    }
  }

  public async openFileFromTree(node: FileTreeNode): Promise<void> {
    if (node.isDir || this.activeProject === null) {
      return;
    }
    const stat: FileStatResult = NativeFacade.statFileReadOnly(
      this.activeProject.rootFsPath,
      node.relPath
    );
    if (!stat.exists || stat.isDir) {
      this.showToast(`文件「${node.name}」在外部已被删除或移动，已局部刷新目录。`, true);
      await this.refreshParentDirectoryNode(node.relPath);
      return;
    }
    await this.openOrFocusTab(node.relPath);
    if (this.drawerOpenOverlay) {
      this.drawerOpenOverlay = false;
      this.bumpRevision();
    }
  }

  private async refreshParentDirectoryNode(relFilePath: string): Promise<void> {
    if (this.activeProject === null) {
      return;
    }
    const lastSlash: number = relFilePath.lastIndexOf('/');
    if (lastSlash <= 0) {
      await this.loadRootDirectory();
      return;
    }
    const parentRelPath: string = relFilePath.substring(0, lastSlash);
    const parentNode: FileTreeNode | null = this.findTreeNodeByRelPath(this.treeRoots, parentRelPath);
    if (parentNode !== null) {
      const res: DirectoryListResult = await NativeFacade.listDirectoryZeroExclusion(
        this.activeProject.rootFsPath,
        parentRelPath
      );
      if (res.ok) {
        parentNode.children = buildTreeNodesFromEntries(res.entries, parentNode.depth + 1);
        parentNode.loaded = true;
        parentNode.expanded = true;
      }
      this.treeVersion++;
      this.bumpRevision();
    } else {
      await this.loadRootDirectory();
    }
  }

  private findTreeNodeByRelPath(
    nodes: Array<FileTreeNode>,
    relPath: string
  ): FileTreeNode | null {
    for (let i = 0; i < nodes.length; i++) {
      if (nodes[i].relPath === relPath) {
        return nodes[i];
      }
      if (nodes[i].isDir && relPath.startsWith(nodes[i].relPath + '/')) {
        const hit: FileTreeNode | null = this.findTreeNodeByRelPath(nodes[i].children, relPath);
        if (hit !== null) {
          return hit;
        }
      }
    }
    return null;
  }

  public async locateActiveFileInTree(): Promise<void> {
    const activePath: string = this.getFocusedActiveTabRelPath();
    if (this.activeProject === null || activePath.length === 0) {
      return;
    }
    if (this.treeRoots.length === 0) {
      await this.loadRootDirectory();
    }
    const segments: Array<string> = activePath.split('/').filter(
      (s: string) => s.length > 0
    );
    let currentNodes: Array<FileTreeNode> = this.treeRoots;
    let builtPath: string = '';

    for (let i = 0; i < segments.length - 1; i++) {
      builtPath = builtPath.length > 0 ? `${builtPath}/${segments[i]}` : segments[i];
      let matchedDir: FileTreeNode | null = null;
      for (let j = 0; j < currentNodes.length; j++) {
        if (currentNodes[j].relPath === builtPath && currentNodes[j].isDir) {
          matchedDir = currentNodes[j];
          break;
        }
      }
      if (matchedDir === null) {
        break;
      }
      if (!matchedDir.loaded) {
        const res: DirectoryListResult = await NativeFacade.listDirectoryZeroExclusion(
          this.activeProject.rootFsPath,
          matchedDir.relPath
        );
        matchedDir.loaded = true;
        if (res.ok) {
          matchedDir.children = buildTreeNodesFromEntries(res.entries, matchedDir.depth + 1);
        }
      }
      matchedDir.expanded = true;
      currentNodes = matchedDir.children;
    }

    this.treeLocateHighlightRelPath = activePath;
    const flat: Array<FlattenedTreeRow> = this.getFlattenedTreeRows();
    let targetIdx: number = -1;
    for (let i = 0; i < flat.length; i++) {
      if (flat[i].node.relPath === activePath) {
        targetIdx = i;
        break;
      }
    }
    this.treeLocateScrollIndex = targetIdx;
    this.activeSidebarSection = 'EXPLORER';
    this.sidebarCollapsedDesktop = false;
    this.treeVersion++;
    this.bumpRevision();
  }

  public isTreeNodeExpanded(relPath: string): boolean {
    const node: FileTreeNode | null = this.findTreeNodeByRelPath(this.treeRoots, relPath);
    return node !== null ? node.expanded : false;
  }

  public isTreeNodeLoading(relPath: string): boolean {
    const node: FileTreeNode | null = this.findTreeNodeByRelPath(this.treeRoots, relPath);
    return node !== null ? node.loading : false;
  }

  public getTabDisambiguatedTitleForPane(relPath: string, paneId: number): string {
    const list: Array<TabViewState> = this.getTabsForPane(paneId === 1 ? 1 : 0);
    for (let i = 0; i < list.length; i++) {
      if (list[i].relPath === relPath) {
        return list[i].disambiguatedTitle;
      }
    }
    return relPath;
  }

  public getTabDisambiguatedTitle(relPath: string): string {
    const focusedPane: number = this.getEffectiveActivePaneId();
    const focusedList: Array<TabViewState> = this.getTabsForPane(focusedPane);
    for (let i = 0; i < focusedList.length; i++) {
      if (focusedList[i].relPath === relPath) {
        return focusedList[i].disambiguatedTitle;
      }
    }
    const otherList: Array<TabViewState> = this.getTabsForPane(focusedPane === 0 ? 1 : 0);
    for (let i = 0; i < otherList.length; i++) {
      if (otherList[i].relPath === relPath) {
        return otherList[i].disambiguatedTitle;
      }
    }
    return relPath;
  }

  public getFlattenedTreeRows(): Array<FlattenedTreeRow> {
    const out: Array<FlattenedTreeRow> = [];
    this.appendFlattenedNodes(this.treeRoots, out);
    return out;
  }

  private appendFlattenedNodes(
    nodes: Array<FileTreeNode>,
    out: Array<FlattenedTreeRow>
  ): void {
    for (let i = 0; i < nodes.length; i++) {
      const n: FileTreeNode = nodes[i];
      out.push({
        key: `${n.relPath}:${n.depth}`,
        node: n,
        expanded: n.expanded,
        loading: n.loading
      });
      if (n.isDir && n.expanded && n.children.length > 0) {
        this.appendFlattenedNodes(n.children, out);
      }
    }
  }

  // ---- Dual-Pane Split Layout, Multi-Tab & Session Persistence ----

  public isSplitPaneSupported(): boolean {
    return this.splitLayout.supported;
  }

  public setActivePane(paneId: number): void {
    if (this.mode !== 'PROJECT_ACTIVE' || !this.splitLayout.enabled) {
      return;
    }
    const targetPane: number = paneId === 1 ? 1 : 0;
    if (this.splitLayout.activePaneId === targetPane) {
      return;
    }
    const prevDocKey: string = this.getDocKeyForPane(this.splitLayout.activePaneId);
    this.splitLayout.activePaneId = targetPane;
    this.splitLayoutVersion++;
    const activePath: string = this.getActiveTabRelPathForPane(targetPane);
    this.trackFocusedMarkdownPath(activePath);
    this.dismissTransientOverlays();
    this.outlineVersion++;
    this.bumpRevision();

    if (this.inFileSearch.visible && this.inFileSearch.query.length > 0) {
      const nextDocKey: string = this.getDocKeyForPane(targetPane);
      if (prevDocKey.length > 0 && prevDocKey !== nextDocKey) {
        NativeFacade.clearInFileSearch(prevDocKey);
      }
      void this.executeInFileSearch();
    }
    this.onActiveTabChangedForGit(activePath, targetPane);
  }

  public adjustSidebarWidthVp(deltaVp: number): void {
    const clamped: number = Math.max(
      180,
      Math.min(480, this.splitLayout.sidebarWidthVp + deltaVp)
    );
    if (Math.abs(clamped - this.splitLayout.sidebarWidthVp) >= 0.1) {
      this.splitLayout.sidebarWidthVp = clamped;
      this.splitLayoutVersion++;
      this.bumpRevision();
    }
  }

  public commitSidebarWidthPersist(): void {
    this.persistCurrentSession();
  }

  public adjustSplitRatioByDelta(deltaVp: number, totalAxisVp: number): void {
    if (totalAxisVp <= 100) {
      return;
    }
    const nextRatio: number = Math.max(
      0.25,
      Math.min(0.75, this.splitLayout.splitRatio + deltaVp / totalAxisVp)
    );
    if (Math.abs(nextRatio - this.splitLayout.splitRatio) >= 0.0005) {
      this.splitLayout.splitRatio = nextRatio;
      this.splitLayoutVersion++;
      this.bumpRevision();
    }
  }

  public commitSplitRatioPersist(): void {
    this.persistCurrentSession();
  }

  public async toggleSplitPane(): Promise<void> {
    if (!this.splitLayout.supported) {
      this.showToast('手机竖屏暂不开启分栏阅读，平板/PC 设备支持自动左右/上下分栏', false);
      return;
    }
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null) {
      return;
    }

    if (!this.splitLayout.enabled) {
      this.splitLayout.enabled = true;
      let seededRelPath: string = '';

      if (this.secondaryTabs.length === 0 && this.tabs.length > 0) {
        let seedSrc: TabViewState = this.tabs[0];
        if (this.tabs.length >= 2) {
          for (let i = 0; i < this.tabs.length; i++) {
            if (this.tabs[i].relPath !== this.activeTabRelPath) {
              seedSrc = this.tabs[i];
              break;
            }
          }
        }
        const cloned: TabViewState = cloneTabViewState(seedSrc, seedSrc.fileName);
        this.secondaryTabs = computeTabDisambiguatedTitles([cloned]);
        this.secondaryActiveTabRelPath = seedSrc.relPath;
        seededRelPath = seedSrc.relPath;
        this.scrollRestoreTokenByPane[1]++;
      }

      this.splitLayout.activePaneId = this.tabs.length > 0 ? 1 : 0;
      this.dismissTransientOverlays();
      this.splitLayoutVersion++;
      this.outlineVersion++;
      this.trackFocusedMarkdownPath(this.getFocusedActiveTabRelPath());
      this.persistCurrentSession();
      this.bumpRevision();

      if (seededRelPath.length > 0) {
        await this.ensureDocumentLoadedForPath(seededRelPath, 1);
      }
      this.syncViewportToNative();
      void this.syncPaneGitGutterMarkers(1);
      return;
    }

    // Turning split-pane OFF: merge any unique secondary tabs back into Pane 0
    const existingInPane0: Set<string> = new Set<string>();
    const mergedTabs: Array<TabViewState> = [];
    for (let i = 0; i < this.tabs.length; i++) {
      existingInPane0.add(this.tabs[i].relPath);
      mergedTabs.push(this.tabs[i]);
    }
    for (let i = 0; i < this.secondaryTabs.length; i++) {
      const secTab: TabViewState = this.secondaryTabs[i];
      if (!existingInPane0.has(secTab.relPath)) {
        existingInPane0.add(secTab.relPath);
        mergedTabs.push(secTab);
      }
    }
    this.tabs = computeTabDisambiguatedTitles(mergedTabs);
    if (this.activeTabRelPath.length === 0 && this.secondaryActiveTabRelPath.length > 0) {
      this.activeTabRelPath = this.secondaryActiveTabRelPath;
      this.scrollRestoreTokenByPane[0]++;
    }
    this.secondaryTabs = [];
    this.secondaryActiveTabRelPath = '';
    this.splitLayout.enabled = false;
    this.splitLayout.activePaneId = 0;
    this.dismissTransientOverlays();
    this.splitLayoutVersion++;
    this.outlineVersion++;
    this.trackFocusedMarkdownPath(this.activeTabRelPath);
    this.persistCurrentSession();
    this.syncViewportToNative();
    this.bumpRevision();

    if (this.activeTabRelPath.length > 0 && !this.docMetaCache.has(this.activeTabRelPath)) {
      await this.ensureDocumentLoadedForPath(this.activeTabRelPath, 0);
    }
    void this.syncPaneGitGutterMarkers(0);
  }

  private restoreTabListFromPersisted(
    project: ProjectDescriptor,
    entries: Array<PersistedTabEntry>
  ): Array<TabViewState> {
    const restored: Array<TabViewState> = [];
    for (let i = 0; i < entries.length; i++) {
      const entry: PersistedTabEntry = entries[i];
      if (entry.relPath.length === 0) {
        continue;
      }
      const stat: FileStatResult = NativeFacade.statFileReadOnly(project.rootFsPath, entry.relPath);
      if (!stat.exists || stat.isDir) {
        continue;
      }
      const fName: string = extractBaseName(entry.relPath);
      const tab: TabViewState = {
        tabId: entry.relPath,
        relPath: entry.relPath,
        fullPath: `${project.rootFsPath}/${entry.relPath}`,
        fileName: fName,
        disambiguatedTitle: fName,
        topPhysicalLine: Math.max(1, entry.topPhysicalLine),
        topLineSubPx: entry.topLineSubPx ?? 0,
        scrollXPx: entry.scrollXPx ?? 0,
        activeLine: Math.max(1, entry.activeLine),
        softWrap: entry.softWrap === true,
        collapsedRanges: entry.collapsedRanges ? entry.collapsedRanges.slice() : [],
        observedMtimeNs: stat.mtimeNs,
        observedSizeBytes: stat.sizeBytes,
        externalModifiedPending: false,
        externalDeletedPending: false,
        tabKind: entry.tabKind
      };
      restored.push(tab);
    }
    return restored;
  }

  private async restoreProjectSession(project: ProjectDescriptor): Promise<void> {
    const session: ProjectSessionPayload = NativeFacade.loadProjectSession(
      this.filesDir,
      project.projectId
    );
    if (session.fontSizeFp >= 10 && session.fontSizeFp <= 28) {
      this.fontSizeFp = session.fontSizeFp;
    } else {
      this.fontSizeFp = this.getDefaultFontSize();
    }

    if (
      session.sidebarWidthVp !== undefined &&
      session.sidebarWidthVp >= 180 &&
      session.sidebarWidthVp <= 480
    ) {
      this.splitLayout.sidebarWidthVp = session.sidebarWidthVp;
    } else {
      this.splitLayout.sidebarWidthVp = 260;
    }

    if (
      session.splitRatio !== undefined &&
      session.splitRatio >= 0.25 &&
      session.splitRatio <= 0.75
    ) {
      this.splitLayout.splitRatio = session.splitRatio;
    } else {
      this.splitLayout.splitRatio = 0.5;
    }

    const restoredTabs: Array<TabViewState> = this.restoreTabListFromPersisted(
      project,
      session.tabs
    );
    const shouldRestoreSplit: boolean =
      this.splitLayout.supported && session.splitPaneEnabled === true;
    const restoredSecondaryTabs: Array<TabViewState> = shouldRestoreSplit &&
      session.secondaryTabs !== undefined
      ? this.restoreTabListFromPersisted(project, session.secondaryTabs)
      : [];

    this.navHistory = NativeFacade.navHistoryReset(
      project.projectId,
      session.navHistoryJson ?? ''
    );
    this.tabs = computeTabDisambiguatedTitles(restoredTabs);
    this.splitLayout.enabled = shouldRestoreSplit;
    this.splitLayout.activePaneId = 0;

    if (this.tabs.length === 0) {
      this.activeTabRelPath = '';
    } else {
      let chosenPath: string = this.tabs[0].relPath;
      for (let i = 0; i < this.tabs.length; i++) {
        if (this.tabs[i].relPath === session.activeTabRelPath) {
          chosenPath = this.tabs[i].relPath;
          break;
        }
      }
      this.activeTabRelPath = chosenPath;
    }

    if (shouldRestoreSplit) {
      this.secondaryTabs = computeTabDisambiguatedTitles(restoredSecondaryTabs);
      if (this.secondaryTabs.length === 0) {
        this.secondaryActiveTabRelPath = '';
      } else {
        let chosenSecPath: string = this.secondaryTabs[0].relPath;
        const persistedSecActive: string = session.secondaryActiveTabRelPath ?? '';
        for (let i = 0; i < this.secondaryTabs.length; i++) {
          if (this.secondaryTabs[i].relPath === persistedSecActive) {
            chosenSecPath = this.secondaryTabs[i].relPath;
            break;
          }
        }
        this.secondaryActiveTabRelPath = chosenSecPath;
      }
      this.scrollRestoreTokenByPane[1]++;
    } else {
      this.secondaryTabs = [];
      this.secondaryActiveTabRelPath = '';
    }

    this.scrollRestoreTokenByPane[0]++;
    if (shouldRestoreSplit && this.secondaryActiveTabRelPath.length > 0) {
      this.trackFocusedMarkdownPath(this.secondaryActiveTabRelPath);
    }
    if (this.activeTabRelPath.length > 0) {
      this.trackFocusedMarkdownPath(this.activeTabRelPath);
    }
    this.splitLayoutVersion++;
    this.outlineVersion++;
    this.bumpRevision();

    if (this.activeTabRelPath.length > 0) {
      await this.loadDocumentForTab(this.activeTabRelPath);
    }
    if (shouldRestoreSplit && this.secondaryActiveTabRelPath.length > 0) {
      if (this.secondaryActiveTabRelPath !== this.activeTabRelPath) {
        await this.loadDocumentForTab(this.secondaryActiveTabRelPath);
      } else {
        this.syncViewportToNative(1);
      }
    }
  }

  public async openOrFocusTab(relPath: string): Promise<void> {
    await this.openOrFocusTabInPane(relPath, this.getEffectiveActivePaneId());
  }

  public async openOrFocusTabInPane(relPath: string, paneId: number): Promise<void> {
    if (this.activeProject === null || relPath.length === 0) {
      return;
    }
    const targetPane: number = this.normalizePaneId(paneId);

    if (this.gitDiffViewer.visible) {
      this.closeGitDiffViewer();
    }
    if (this.gitBlobViewer.visible) {
      this.closeGitBlobViewer();
    }
    if (this.gitBlameViewer.visible) {
      this.closeGitBlameViewer();
    }

    if (this.splitLayout.enabled && this.splitLayout.activePaneId !== targetPane) {
      this.splitLayout.activePaneId = targetPane;
      this.splitLayoutVersion++;
    }

    const paneTabs: Array<TabViewState> = this.getTabsForPane(targetPane);
    let existingIdx: number = -1;
    for (let i = 0; i < paneTabs.length; i++) {
      if (paneTabs[i].relPath === relPath) {
        existingIdx = i;
        break;
      }
    }

    if (existingIdx >= 0) {
      await this.activateTabInPane(relPath, targetPane);
      return;
    }

    const fileName: string = extractBaseName(relPath);
    const stat: FileStatResult = NativeFacade.statFileReadOnly(
      this.activeProject.rootFsPath,
      relPath
    );
    const newTab: TabViewState = {
      tabId: relPath,
      relPath: relPath,
      fullPath: `${this.activeProject.rootFsPath}/${relPath}`,
      fileName: fileName,
      disambiguatedTitle: fileName,
      topPhysicalLine: 1,
      topLineSubPx: 0,
      scrollXPx: 0,
      activeLine: 1,
      softWrap: false,
      collapsedRanges: [],
      observedMtimeNs: stat.mtimeNs,
      observedSizeBytes: stat.sizeBytes,
      externalModifiedPending: false,
      externalDeletedPending: false
    };

    const nextTabs: Array<TabViewState> = paneTabs.slice();
    nextTabs.push(newTab);
    this.setTabsForPane(targetPane, computeTabDisambiguatedTitles(nextTabs));
    this.setActiveTabRelPathForPane(targetPane, relPath);
    this.scrollRestoreTokenByPane[targetPane]++;
    this.trackFocusedMarkdownPath(relPath);
    this.outlineVersion++;
    this.dismissTransientOverlays();
    this.persistCurrentSession();
    this.bumpRevision();

    await this.ensureDocumentLoadedForPath(relPath, targetPane);
    this.syncViewportToNative(targetPane);
    if (
      this.inFileSearch.visible &&
      this.inFileSearch.query.length > 0 &&
      targetPane === this.getEffectiveActivePaneId()
    ) {
      await this.executeInFileSearch();
    }
    this.onActiveTabChangedForGit(relPath, targetPane);
  }

  public async activateTab(relPath: string): Promise<void> {
    await this.activateTabInPane(relPath, this.getEffectiveActivePaneId());
  }

  public async activateTabInPane(relPath: string, paneId: number): Promise<void> {
    const targetPane: number = this.normalizePaneId(paneId);
    if (this.gitDiffViewer.visible) {
      this.closeGitDiffViewer();
    }
    if (this.gitBlobViewer.visible) {
      this.closeGitBlobViewer();
    }
    if (this.gitBlameViewer.visible) {
      this.closeGitBlameViewer();
    }

    const focusChanged: boolean =
      this.splitLayout.enabled && this.splitLayout.activePaneId !== targetPane;
    if (focusChanged) {
      this.splitLayout.activePaneId = targetPane;
      this.splitLayoutVersion++;
      this.outlineVersion++;
    }

    const prevMd: string = this.splitLayout.lastFocusedMdRelPath;
    this.trackFocusedMarkdownPath(relPath);

    if (this.getActiveTabRelPathForPane(targetPane) === relPath) {
      if (focusChanged || this.splitLayout.lastFocusedMdRelPath !== prevMd) {
        this.dismissTransientOverlays();
        this.bumpRevision();
      }
      await this.checkActiveTabExternalChange(targetPane);
      void this.syncPaneGitGutterMarkers(targetPane);
      if (focusChanged && this.inFileSearch.visible && this.inFileSearch.query.length > 0) {
        await this.executeInFileSearch();
      }
      return;
    }

    this.setActiveTabRelPathForPane(targetPane, relPath);
    this.scrollRestoreTokenByPane[targetPane]++;
    this.outlineVersion++;
    this.dismissTransientOverlays();
    this.persistCurrentSession();
    this.syncViewportToNative(targetPane);
    this.bumpRevision();

    await this.ensureDocumentLoadedForPath(relPath, targetPane);
    if (
      this.inFileSearch.visible &&
      this.inFileSearch.query.length > 0 &&
      targetPane === this.getEffectiveActivePaneId()
    ) {
      await this.executeInFileSearch();
    }
    await this.checkActiveTabExternalChange(targetPane);
    this.onActiveTabChangedForGit(relPath, targetPane);
  }

  private async ensureDocumentLoadedForPath(relPath: string, paneId: number = 0): Promise<void> {
    if (this.activeProject === null || relPath.length === 0) {
      return;
    }
    if (!this.docMetaCache.has(relPath)) {
      await this.loadDocumentForTab(relPath);
      return;
    }
    const p: number = this.normalizePaneId(paneId);
    this.syncViewportToNative(p);
    const tab: TabViewState | null = this.getActiveTabForPane(p);
    if (tab !== null && tab.relPath === relPath && tab.collapsedRanges.length > 0) {
      const docKey: string = this.getDocKeyForProjectTab(this.activeProject.projectId, relPath);
      if (this.structureCache.has(docKey)) {
        const foldRes: FoldMutationResult = NativeFacade.setViewportCollapsedRanges(
          docKey,
          tab.collapsedRanges,
          p
        );
        if (foldRes.ok) {
          this.updateTabCollapsedRangesByDocKey(docKey, foldRes.collapsedRanges, p);
        }
      }
    }
  }

  private async loadDocumentForTab(relPath: string): Promise<void> {
    if (this.activeProject === null) {
      return;
    }
    const targetProjectId: string = this.activeProject.projectId;
    const fullPath: string = `${this.activeProject.rootFsPath}/${relPath}`;
    const docKey: string = this.getDocKeyForProjectTab(targetProjectId, relPath);
    const doc: DocumentMetaModel = await NativeFacade.openDocumentBuffer(docKey, fullPath);
    if (this.activeProject === null || this.activeProject.projectId !== targetProjectId) {
      return;
    }
    this.docMetaCache.set(relPath, doc);

    let persistedCollapsedPane0: Array<FoldRangeItem> = [];
    let persistedCollapsedPane1: Array<FoldRangeItem> = [];
    let foundInPane0: boolean = false;
    let foundInPane1: boolean = false;

    const nextTabs0: Array<TabViewState> = [];
    for (let i = 0; i < this.tabs.length; i++) {
      const t: TabViewState = this.tabs[i];
      if (t.relPath === relPath) {
        foundInPane0 = true;
        persistedCollapsedPane0 = t.collapsedRanges.slice();
        const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
        updated.observedMtimeNs = doc.mtimeNs;
        updated.observedSizeBytes = doc.fileSizeBytes;
        updated.externalModifiedPending = false;
        updated.externalDeletedPending = doc.tier === 'NOT_FOUND';
        if (doc.totalLines > 0 && updated.topPhysicalLine > doc.totalLines) {
          updated.topPhysicalLine = doc.totalLines;
          updated.topLineSubPx = 0;
        }
        nextTabs0.push(updated);
      } else {
        nextTabs0.push(t);
      }
    }
    if (foundInPane0) {
      this.tabs = nextTabs0;
    }

    const nextTabs1: Array<TabViewState> = [];
    for (let i = 0; i < this.secondaryTabs.length; i++) {
      const t: TabViewState = this.secondaryTabs[i];
      if (t.relPath === relPath) {
        foundInPane1 = true;
        persistedCollapsedPane1 = t.collapsedRanges.slice();
        const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
        updated.observedMtimeNs = doc.mtimeNs;
        updated.observedSizeBytes = doc.fileSizeBytes;
        updated.externalModifiedPending = false;
        updated.externalDeletedPending = doc.tier === 'NOT_FOUND';
        if (doc.totalLines > 0 && updated.topPhysicalLine > doc.totalLines) {
          updated.topPhysicalLine = doc.totalLines;
          updated.topLineSubPx = 0;
        }
        nextTabs1.push(updated);
      } else {
        nextTabs1.push(t);
      }
    }
    if (foundInPane1) {
      this.secondaryTabs = nextTabs1;
    }

    this.syncViewportToNative();
    this.bumpRevision();

    if (doc.ok && doc.tier === 'TIER1_FULL') {
      const structure: DocumentStructureModel = await NativeFacade.parseDocumentStructure(
        docKey,
        relPath
      );
      if (!this.isDocKeyStillRelevant(docKey)) {
        return;
      }
      this.structureCache.set(docKey, structure);
      this.outlineVersion++;
      if (this.mode === 'PROJECT_ACTIVE') {
        if (
          foundInPane0 &&
          persistedCollapsedPane0.length > 0 &&
          this.activeTabRelPath === relPath
        ) {
          const foldRes0: FoldMutationResult = NativeFacade.setViewportCollapsedRanges(
            docKey,
            persistedCollapsedPane0,
            0
          );
          if (foldRes0.ok) {
            this.updateTabCollapsedRangesByDocKey(docKey, foldRes0.collapsedRanges, 0);
          }
        }
        if (
          this.splitLayout.enabled &&
          foundInPane1 &&
          persistedCollapsedPane1.length > 0 &&
          this.secondaryActiveTabRelPath === relPath
        ) {
          const foldRes1: FoldMutationResult = NativeFacade.setViewportCollapsedRanges(
            docKey,
            persistedCollapsedPane1,
            1
          );
          if (foldRes1.ok) {
            this.updateTabCollapsedRangesByDocKey(docKey, foldRes1.collapsedRanges, 1);
          }
        }
      }
      this.bumpRevision();
    } else {
      this.structureCache.delete(docKey);
      this.outlineVersion++;
      this.bumpRevision();
    }
  }

  private releaseDocumentIfUnused(relPath: string): void {
    if (this.isRelPathOpenInAnyPane(relPath)) {
      return;
    }
    if (this.activeProject !== null) {
      const docKey: string = this.getDocKeyForProjectTab(this.activeProject.projectId, relPath);
      NativeFacade.closeDocumentBuffer(docKey);
      this.structureCache.delete(docKey);
      this.collapsedOutlineNodeIds.delete(docKey);
    }
    this.docMetaCache.delete(relPath);
  }

  public closeTab(relPath: string): void {
    this.closeTabInPane(relPath, this.getEffectiveActivePaneId());
  }

  public closeTabInPane(relPath: string, paneId: number): void {
    const targetPane: number = paneId === 1 ? 1 : 0;
    const paneTabs: Array<TabViewState> = this.getTabsForPane(targetPane);
    const remaining: Array<TabViewState> = [];
    let closedIdx: number = -1;
    for (let i = 0; i < paneTabs.length; i++) {
      if (paneTabs[i].relPath === relPath) {
        closedIdx = i;
      } else {
        remaining.push(paneTabs[i]);
      }
    }
    if (closedIdx < 0) {
      return;
    }

    // Update tab list first so shared-buffer check sees whether the other pane still holds relPath
    const nextTabs: Array<TabViewState> = computeTabDisambiguatedTitles(remaining);
    this.setTabsForPane(targetPane, nextTabs);
    this.releaseDocumentIfUnused(relPath);
    this.dismissTransientOverlays();

    if (this.getActiveTabRelPathForPane(targetPane) === relPath) {
      if (nextTabs.length === 0) {
        this.setActiveTabRelPathForPane(targetPane, '');
        if (targetPane === this.getEffectiveActivePaneId()) {
          this.inFileSearch = {
            visible: this.inFileSearch.visible,
            query: this.inFileSearch.query,
            caseSensitive: this.inFileSearch.caseSensitive,
            totalMatches: 0,
            activeMatchIndex: 0
          };
        }
      } else {
        const nextIdx: number = Math.min(closedIdx, nextTabs.length - 1);
        const nextRelPath: string = nextTabs[nextIdx].relPath;
        this.setActiveTabRelPathForPane(targetPane, nextRelPath);
        this.scrollRestoreTokenByPane[targetPane]++;
        this.trackFocusedMarkdownPath(nextRelPath);
        void this.switchToTabAfterClose(nextRelPath, targetPane);
      }
    }

    this.outlineVersion++;
    this.persistCurrentSession();
    this.syncViewportToNative(targetPane);
    this.bumpRevision();
  }

  private async switchToTabAfterClose(relPath: string, paneId: number): Promise<void> {
    await this.ensureDocumentLoadedForPath(relPath, paneId);
    if (
      this.inFileSearch.visible &&
      this.inFileSearch.query.length > 0 &&
      paneId === this.getEffectiveActivePaneId()
    ) {
      await this.executeInFileSearch();
    }
    this.onActiveTabChangedForGit(relPath, paneId);
  }

  public closeOtherTabs(keepRelPath: string): void {
    this.closeOtherTabsInPane(keepRelPath, this.getEffectiveActivePaneId());
  }

  public closeOtherTabsInPane(keepRelPath: string, paneId: number): void {
    const targetPane: number = paneId === 1 ? 1 : 0;
    const paneTabs: Array<TabViewState> = this.getTabsForPane(targetPane);
    const remaining: Array<TabViewState> = [];
    const removedPaths: Array<string> = [];
    for (let i = 0; i < paneTabs.length; i++) {
      if (paneTabs[i].relPath === keepRelPath) {
        remaining.push(paneTabs[i]);
      } else {
        removedPaths.push(paneTabs[i].relPath);
      }
    }
    const nextTabs: Array<TabViewState> = computeTabDisambiguatedTitles(remaining);
    this.setTabsForPane(targetPane, nextTabs);
    for (let i = 0; i < removedPaths.length; i++) {
      this.releaseDocumentIfUnused(removedPaths[i]);
    }
    this.setActiveTabRelPathForPane(targetPane, nextTabs.length > 0 ? keepRelPath : '');
    this.scrollRestoreTokenByPane[targetPane]++;
    this.outlineVersion++;
    this.dismissTransientOverlays();
    this.persistCurrentSession();
    this.syncViewportToNative(targetPane);
    this.bumpRevision();
  }

  public closeAllTabs(): void {
    this.closeAllTabsInPane(this.getEffectiveActivePaneId());
  }

  public closeAllTabsInPane(paneId: number): void {
    const targetPane: number = paneId === 1 ? 1 : 0;
    const paneTabs: Array<TabViewState> = this.getTabsForPane(targetPane);
    const removedPaths: Array<string> = [];
    for (let i = 0; i < paneTabs.length; i++) {
      removedPaths.push(paneTabs[i].relPath);
    }
    this.setTabsForPane(targetPane, []);
    this.setActiveTabRelPathForPane(targetPane, '');
    for (let i = 0; i < removedPaths.length; i++) {
      this.releaseDocumentIfUnused(removedPaths[i]);
    }
    this.outlineVersion++;
    this.dismissTransientOverlays();
    if (targetPane === this.getEffectiveActivePaneId()) {
      this.inFileSearch = {
        visible: this.inFileSearch.visible,
        query: this.inFileSearch.query,
        caseSensitive: this.inFileSearch.caseSensitive,
        totalMatches: 0,
        activeMatchIndex: 0
      };
    }
    this.persistCurrentSession();
    this.syncViewportToNative(targetPane);
    this.bumpRevision();
  }

  public async moveTabToOtherPane(relPath: string, fromPaneId: number): Promise<void> {
    await this.transferTabToOtherPane(relPath, fromPaneId, true);
  }

  public async duplicateTabToOtherPane(relPath: string, fromPaneId: number): Promise<void> {
    await this.transferTabToOtherPane(relPath, fromPaneId, false);
  }

  private async transferTabToOtherPane(
    relPath: string,
    fromPaneId: number,
    removeFromSource: boolean
  ): Promise<void> {
    if (
      !this.splitLayout.supported ||
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      relPath.length === 0
    ) {
      return;
    }

    const srcPane: number = fromPaneId === 1 ? 1 : 0;
    const toPane: number = srcPane === 0 ? 1 : 0;

    const srcTabs: Array<TabViewState> = this.getTabsForPane(srcPane);
    let srcTab: TabViewState | null = null;
    let srcIdx: number = -1;
    for (let i = 0; i < srcTabs.length; i++) {
      if (srcTabs[i].relPath === relPath) {
        srcTab = srcTabs[i];
        srcIdx = i;
        break;
      }
    }

    this.splitLayout.enabled = true;

    // Insert or update tab in destination pane copying scroll / activeLine / softWrap
    const dstTabs: Array<TabViewState> = this.getTabsForPane(toPane);
    let foundInDst: boolean = false;
    const nextDstTabs: Array<TabViewState> = [];
    for (let i = 0; i < dstTabs.length; i++) {
      const existing: TabViewState = dstTabs[i];
      if (existing.relPath === relPath) {
        foundInDst = true;
        const updated: TabViewState = cloneTabViewState(existing, existing.fileName);
        if (srcTab !== null) {
          updated.topPhysicalLine = srcTab.topPhysicalLine;
          updated.topLineSubPx = srcTab.topLineSubPx;
          updated.scrollXPx = srcTab.scrollXPx;
          updated.activeLine = srcTab.activeLine;
          updated.softWrap = srcTab.softWrap;
          updated.collapsedRanges = srcTab.collapsedRanges.slice();
        }
        nextDstTabs.push(updated);
      } else {
        nextDstTabs.push(existing);
      }
    }

    if (!foundInDst) {
      if (srcTab !== null) {
        nextDstTabs.push(cloneTabViewState(srcTab, srcTab.fileName));
      } else {
        const fileName: string = extractBaseName(relPath);
        const stat: FileStatResult = NativeFacade.statFileReadOnly(
          this.activeProject.rootFsPath,
          relPath
        );
        nextDstTabs.push({
          tabId: relPath,
          relPath: relPath,
          fullPath: `${this.activeProject.rootFsPath}/${relPath}`,
          fileName: fileName,
          disambiguatedTitle: fileName,
          topPhysicalLine: 1,
          topLineSubPx: 0,
          scrollXPx: 0,
          activeLine: 1,
          softWrap: false,
          collapsedRanges: [],
          observedMtimeNs: stat.mtimeNs,
          observedSizeBytes: stat.sizeBytes,
          externalModifiedPending: false,
          externalDeletedPending: false
        });
      }
    }

    this.setTabsForPane(toPane, computeTabDisambiguatedTitles(nextDstTabs));
    this.setActiveTabRelPathForPane(toPane, relPath);
    this.scrollRestoreTokenByPane[toPane]++;

    let nextSrcActivePath: string = this.getActiveTabRelPathForPane(srcPane);
    if (removeFromSource && srcIdx >= 0) {
      const remainingSrc: Array<TabViewState> = [];
      for (let i = 0; i < srcTabs.length; i++) {
        if (i !== srcIdx) {
          remainingSrc.push(srcTabs[i]);
        }
      }
      const nextSrcTabs: Array<TabViewState> = computeTabDisambiguatedTitles(remainingSrc);
      this.setTabsForPane(srcPane, nextSrcTabs);
      if (this.getActiveTabRelPathForPane(srcPane) === relPath) {
        if (nextSrcTabs.length === 0) {
          nextSrcActivePath = '';
        } else {
          const nextIdx: number = Math.min(srcIdx, nextSrcTabs.length - 1);
          nextSrcActivePath = nextSrcTabs[nextIdx].relPath;
        }
        this.setActiveTabRelPathForPane(srcPane, nextSrcActivePath);
        this.scrollRestoreTokenByPane[srcPane]++;
      }
    }

    this.splitLayout.activePaneId = toPane;
    this.splitLayoutVersion++;
    this.outlineVersion++;
    this.trackFocusedMarkdownPath(relPath);
    this.dismissTransientOverlays();
    this.persistCurrentSession();
    this.bumpRevision();

    await this.ensureDocumentLoadedForPath(relPath, toPane);
    if (removeFromSource && nextSrcActivePath.length > 0 && !this.docMetaCache.has(nextSrcActivePath)) {
      await this.ensureDocumentLoadedForPath(nextSrcActivePath, srcPane);
    }
    this.syncViewportToNative();
    void this.syncActiveTabGitGutterMarkers();
  }

  public getActiveTabForPane(paneId: number): TabViewState | null {
    const p: number = paneId === 1 ? 1 : 0;
    const list: Array<TabViewState> = this.getTabsForPane(p);
    const activePath: string = this.getActiveTabRelPathForPane(p);
    for (let i = 0; i < list.length; i++) {
      if (list[i].relPath === activePath) {
        return list[i];
      }
    }
    return null;
  }

  public getActiveTab(): TabViewState | null {
    return this.getActiveTabForPane(this.getEffectiveActivePaneId());
  }

  public getActiveDocumentMetaForPane(paneId: number): DocumentMetaModel | null {
    const p: number = paneId === 1 ? 1 : 0;
    if (this.mode === 'SINGLE_FILE_MODAL') {
      return p === 0 ? this.singleFileDoc : null;
    }
    const relPath: string = this.getActiveTabRelPathForPane(p);
    if (relPath.length === 0) {
      return null;
    }
    return this.docMetaCache.get(relPath) ?? null;
  }

  public getActiveDocumentMeta(): DocumentMetaModel | null {
    return this.getActiveDocumentMetaForPane(this.getEffectiveActivePaneId());
  }

  public hasReadableDocumentForPane(paneId: number): boolean {
    const doc: DocumentMetaModel | null = this.getActiveDocumentMetaForPane(paneId);
    if (doc === null || !doc.ok) {
      return false;
    }
    return doc.tier !== 'BINARY_REJECTED' &&
      doc.tier !== 'TIER3_OVERSIZE' &&
      doc.tier !== 'NOT_FOUND';
  }

  public hasActiveReadableDocument(): boolean {
    return this.hasReadableDocumentForPane(this.getEffectiveActivePaneId());
  }

  public getDocKeyForProjectTab(projectId: string, relPath: string): string {
    return `tab:${projectId}:${relPath}`;
  }

  public getDocKeyForSingleFile(tempFilePath: string): string {
    return `single:${tempFilePath}`;
  }

  public getDocKeyForPane(paneId: number): string {
    const p: number = paneId === 1 ? 1 : 0;
    if (this.mode === 'SINGLE_FILE_MODAL') {
      if (p === 0 && this.singleFileBanner !== null && this.singleFileBanner.tempFilePath.length > 0) {
        return this.getDocKeyForSingleFile(this.singleFileBanner.tempFilePath);
      }
      return '';
    }
    if (this.mode === 'PROJECT_ACTIVE' && this.activeProject !== null) {
      const relPath: string = this.getActiveTabRelPathForPane(p);
      if (relPath.length > 0) {
        return this.getDocKeyForProjectTab(this.activeProject.projectId, relPath);
      }
    }
    return '';
  }

  public getActiveDocKey(): string {
    return this.getDocKeyForPane(this.getEffectiveActivePaneId());
  }

  public toggleSoftWrap(paneId?: number): void {
    if (this.mode === 'SINGLE_FILE_MODAL') {
      this.singleFileSoftWrap = !this.singleFileSoftWrap;
      this.syncViewportToNative(0);
      this.bumpRevision();
      return;
    }
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    const activePath: string = this.getActiveTabRelPathForPane(targetPane);
    const srcTabs: Array<TabViewState> = this.getTabsForPane(targetPane);
    const nextTabs: Array<TabViewState> = [];
    for (let i = 0; i < srcTabs.length; i++) {
      const t: TabViewState = srcTabs[i];
      if (t.relPath === activePath) {
        const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
        updated.softWrap = !t.softWrap;
        nextTabs.push(updated);
      } else {
        nextTabs.push(t);
      }
    }
    this.setTabsForPane(targetPane, nextTabs);
    this.persistCurrentSession();
    this.syncViewportToNative(targetPane);
    this.bumpRevision();
  }

  public adjustFontSize(deltaFp: number): void {
    const nextSize: number = Math.max(10, Math.min(28, this.fontSizeFp + deltaFp));
    if (nextSize !== this.fontSizeFp) {
      this.fontSizeFp = nextSize;
      this.persistCurrentSession();
      this.syncViewportToNative();
      this.bumpRevision();
    }
  }

  private serializeTabEntries(list: Array<TabViewState>): Array<PersistedTabEntry> {
    const entries: Array<PersistedTabEntry> = [];
    for (let i = 0; i < list.length; i++) {
      const t: TabViewState = list[i];
      const entry: PersistedTabEntry = {
        relPath: t.relPath,
        topPhysicalLine: t.topPhysicalLine,
        topLineSubPx: t.topLineSubPx,
        scrollXPx: t.scrollXPx,
        activeLine: t.activeLine,
        softWrap: t.softWrap,
        collapsedRanges: t.collapsedRanges.slice()
      };
      if (t.tabKind !== undefined) {
        entry.tabKind = t.tabKind;
      }
      entries.push(entry);
    }
    return entries;
  }

  public persistCurrentSession(): void {
    if (this.activeProject === null || this.filesDir.length === 0) {
      return;
    }
    const payload: ProjectSessionPayload = {
      version: 1,
      projectId: this.activeProject.projectId,
      activeTabRelPath: this.activeTabRelPath,
      fontSizeFp: this.fontSizeFp,
      tabs: this.serializeTabEntries(this.tabs),
      navHistoryJson: NativeFacade.navHistoryGetRawJson(),
      splitPaneEnabled: this.splitLayout.supported && this.splitLayout.enabled,
      splitRatio: this.splitLayout.splitRatio,
      sidebarWidthVp: Math.round(this.splitLayout.sidebarWidthVp),
      secondaryActiveTabRelPath: this.secondaryActiveTabRelPath,
      secondaryTabs: this.serializeTabEntries(this.secondaryTabs)
    };
    NativeFacade.saveProjectSession(this.filesDir, this.activeProject.projectId, payload);
  }

  // ---- M2 Viewport Binding, Events, Copy, Search & Goto-Line ----

  public getDensityPxPerVp(): number {
    if (this.cachedDensityPxPerVp > 0) {
      return this.cachedDensityPxPerVp;
    }
    try {
      const d: display.Display = display.getDefaultDisplaySync();
      if (d.densityPixels > 0) {
        this.cachedDensityPxPerVp = d.densityPixels;
        return this.cachedDensityPxPerVp;
      }
    } catch (_e) {
      // Fallback below
    }
    return 2.0;
  }

  private isDarkThemeActive(): boolean {
    const storedMode: number | undefined = AppStorage.get<number>(THEME_COLOR_MODE_KEY);
    if (storedMode === ConfigurationConstant.ColorMode.COLOR_MODE_LIGHT) {
      return false;
    }
    return true;
  }

  public allocateSurfaceToken(): number {
    const token: number = this.nextSurfaceTokenSeq;
    this.nextSurfaceTokenSeq += 1;
    return token;
  }

  public onViewportSurfaceReady(paneId: number = 0, surfaceToken: number = 0): void {
    const p: number = paneId === 1 ? 1 : 0;
    this.activeSurfaceTokenByPane[p] = surfaceToken;
    this.surfaceReadyByPane[p] = true;
    this.lastBoundDocKeyByPane[p] = '';
    this.syncViewportToNative(p);
    if (this.mode === 'PROJECT_ACTIVE' && this.gitPanel.repo.isGitRepo) {
      void this.syncPaneGitGutterMarkers(p);
    }
  }

  public onViewportSurfaceDestroyed(paneId: number = 0, surfaceToken: number = 0): void {
    const p: number = paneId === 1 ? 1 : 0;
    if (surfaceToken !== 0 && this.activeSurfaceTokenByPane[p] !== surfaceToken) {
      // Ignore stale teardown from an older XComponent replaced during rotation or split toggle
      return;
    }
    this.surfaceReadyByPane[p] = false;
    this.lastBoundDocKeyByPane[p] = '';
  }

  public syncViewportToNative(paneId?: number): void {
    if (paneId === undefined) {
      this.syncSinglePaneViewportToNative(0);
      if (this.mode === 'PROJECT_ACTIVE' && this.splitLayout.enabled) {
        this.syncSinglePaneViewportToNative(1);
      } else if (this.surfaceReadyByPane[1] && this.lastBoundDocKeyByPane[1] !== '') {
        this.syncSinglePaneViewportToNative(1);
      }
      return;
    }
    const p: number = paneId === 1 ? 1 : 0;
    this.syncSinglePaneViewportToNative(p);
  }

  private syncSinglePaneViewportToNative(p: number): void {
    if (!this.surfaceReadyByPane[p]) {
      return;
    }
    const density: number = this.getDensityPxPerVp();
    const isDark: boolean = this.isDarkThemeActive();

    if (p === 1 && (this.mode !== 'PROJECT_ACTIVE' || !this.splitLayout.enabled)) {
      if (this.lastBoundDocKeyByPane[1] !== '') {
        this.lastBoundDocKeyByPane[1] = '';
        NativeFacade.bindViewportDocument(
          '',
          1,
          0,
          0,
          1,
          false,
          this.fontSizeFp,
          isDark,
          density,
          1
        );
      }
      return;
    }

    const docKey: string = this.getDocKeyForPane(p);
    const doc: DocumentMetaModel | null = this.getActiveDocumentMetaForPane(p);
    const isReadable: boolean = docKey.length > 0 &&
      doc !== null &&
      doc.ok &&
      doc.tier !== 'BINARY_REJECTED' &&
      doc.tier !== 'TIER3_OVERSIZE' &&
      doc.tier !== 'NOT_FOUND';

    if (!isReadable) {
      if (this.lastBoundDocKeyByPane[p] !== '') {
        this.lastBoundDocKeyByPane[p] = '';
        NativeFacade.bindViewportDocument(
          '',
          1,
          0,
          0,
          1,
          false,
          this.fontSizeFp,
          isDark,
          density,
          p
        );
      }
      return;
    }

    let topLine: number = 1;
    let topSubPx: number = 0;
    let scrollXPx: number = 0;
    let activeLine: number = 1;
    let softWrap: boolean = false;
    let activeTabForPane: TabViewState | null = null;
    if (this.mode === 'SINGLE_FILE_MODAL') {
      topLine = this.singleFileTopLine;
      topSubPx = this.singleFileTopLineSubPx;
      scrollXPx = this.singleFileScrollXPx;
      activeLine = this.singleFileActiveLine;
      softWrap = this.singleFileSoftWrap;
    } else {
      activeTabForPane = this.getActiveTabForPane(p);
      if (activeTabForPane !== null) {
        topLine = activeTabForPane.topPhysicalLine;
        topSubPx = activeTabForPane.topLineSubPx;
        scrollXPx = activeTabForPane.scrollXPx;
        activeLine = activeTabForPane.activeLine;
        softWrap = activeTabForPane.softWrap;
      }
    }

    if (
      docKey !== this.lastBoundDocKeyByPane[p] ||
      this.scrollRestoreTokenByPane[p] !== this.lastBoundRestoreTokenByPane[p]
    ) {
      this.lastBoundDocKeyByPane[p] = docKey;
      this.lastBoundRestoreTokenByPane[p] = this.scrollRestoreTokenByPane[p];
      this.lastConfigSoftWrapByPane[p] = softWrap;
      this.lastConfigFontSizeFpByPane[p] = this.fontSizeFp;
      this.lastConfigIsDarkByPane[p] = isDark;
      NativeFacade.bindViewportDocument(
        docKey,
        topLine,
        topSubPx,
        scrollXPx,
        activeLine,
        softWrap,
        this.fontSizeFp,
        isDark,
        density,
        p
      );
      if (
        this.mode === 'PROJECT_ACTIVE' &&
        activeTabForPane !== null &&
        activeTabForPane.collapsedRanges.length > 0 &&
        this.structureCache.has(docKey)
      ) {
        NativeFacade.setViewportCollapsedRanges(docKey, activeTabForPane.collapsedRanges, p);
      }
    } else if (
      softWrap !== this.lastConfigSoftWrapByPane[p] ||
      this.fontSizeFp !== this.lastConfigFontSizeFpByPane[p] ||
      isDark !== this.lastConfigIsDarkByPane[p]
    ) {
      this.lastConfigSoftWrapByPane[p] = softWrap;
      this.lastConfigFontSizeFpByPane[p] = this.fontSizeFp;
      this.lastConfigIsDarkByPane[p] = isDark;
      NativeFacade.setViewportConfig(softWrap, this.fontSizeFp, isDark, density, p);
    }
  }

  private scheduleDebouncedSessionPersist(): void {
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null) {
      return;
    }
    if (this.scrollPersistTimerId >= 0) {
      clearTimeout(this.scrollPersistTimerId);
    }
    this.scrollPersistTimerId = setTimeout(() => {
      this.scrollPersistTimerId = -1;
      this.persistCurrentSession();
    }, 350);
  }

  private updateLocalViewportPositionForPane(
    paneId: number,
    topLine: number,
    topSubPx: number,
    scrollXPx: number,
    activeLine: number
  ): void {
    const safeTop: number = Math.max(1, topLine);
    const safeActive: number = Math.max(1, activeLine);
    if (this.mode === 'SINGLE_FILE_MODAL') {
      this.singleFileTopLine = safeTop;
      this.singleFileTopLineSubPx = topSubPx;
      this.singleFileScrollXPx = scrollXPx;
      this.singleFileActiveLine = safeActive;
      return;
    }
    const tab: TabViewState | null = this.getActiveTabForPane(paneId);
    if (tab !== null) {
      tab.topPhysicalLine = safeTop;
      tab.topLineSubPx = topSubPx;
      tab.scrollXPx = scrollXPx;
      tab.activeLine = safeActive;
    }
  }

  private setLocalActiveLineOnlyForPane(paneId: number, activeLine: number): void {
    const safeActive: number = Math.max(1, activeLine);
    if (this.mode === 'SINGLE_FILE_MODAL') {
      this.singleFileActiveLine = safeActive;
      return;
    }
    const tab: TabViewState | null = this.getActiveTabForPane(paneId);
    if (tab !== null) {
      tab.activeLine = safeActive;
    }
  }

  private dismissTransientOverlays(): void {
    this.contextMenu = createHiddenContextMenuState();
    this.selectionBubble = createHiddenSelectionBubbleState();
  }

  public dismissContextMenu(): void {
    if (this.contextMenu.visible) {
      this.contextMenu = createHiddenContextMenuState();
      this.bumpRevision();
    }
  }

  private handleViewportCanvasEvent(ev: ViewportCanvasEvent): void {
    const evPane: number =
      (this.mode === 'PROJECT_ACTIVE' && this.splitLayout.enabled && ev.paneId === 1) ? 1 : 0;

    if (ev.type === 'PANE_FOCUS') {
      if (
        this.mode === 'PROJECT_ACTIVE' &&
        this.splitLayout.enabled &&
        evPane !== this.splitLayout.activePaneId
      ) {
        this.setActivePane(evPane);
      }
      return;
    }

    const paneDocKey: string = this.getDocKeyForPane(evPane);
    if (paneDocKey.length === 0 || ev.docKey !== paneDocKey) {
      return;
    }
    const density: number = this.getDensityPxPerVp();

    if (ev.type === 'SCROLL_STATE') {
      // Update scroll state quietly without triggering heavy full-page ArkUI rebuilds
      const curActive: number = this.mode === 'SINGLE_FILE_MODAL'
        ? this.singleFileActiveLine
        : (this.getActiveTabForPane(evPane)?.activeLine ?? 1);
      this.updateLocalViewportPositionForPane(
        evPane,
        ev.topPhysicalLine,
        ev.topLineSubPx,
        ev.scrollXPx,
        ev.activeLine > 0 ? ev.activeLine : curActive
      );
      const prevMd: string = this.splitLayout.lastFocusedMdRelPath;
      if (this.mode === 'PROJECT_ACTIVE') {
        this.trackFocusedMarkdownPath(this.getActiveTabRelPathForPane(evPane));
      }
      this.scheduleDebouncedSessionPersist();
      let needBump: boolean = this.splitLayout.lastFocusedMdRelPath !== prevMd;
      if (this.contextMenu.visible) {
        this.contextMenu = createHiddenContextMenuState();
        needBump = true;
      }
      if (needBump) {
        this.bumpRevision();
      }
      return;
    }

    if (ev.type === 'TAP') {
      this.setLocalActiveLineOnlyForPane(evPane, ev.line);
      const prevMd: string = this.splitLayout.lastFocusedMdRelPath;
      if (this.mode === 'PROJECT_ACTIVE') {
        this.trackFocusedMarkdownPath(this.getActiveTabRelPathForPane(evPane));
      }
      const hadOverlay: boolean = this.contextMenu.visible || this.selectionBubble.visible;
      this.dismissTransientOverlays();
      this.scheduleDebouncedSessionPersist();
      if (
        this.mode === 'PROJECT_ACTIVE' &&
        this.splitLayout.enabled &&
        evPane !== this.splitLayout.activePaneId
      ) {
        this.setActivePane(evPane);
        return;
      }
      if (hadOverlay || this.splitLayout.lastFocusedMdRelPath !== prevMd) {
        this.bumpRevision();
      }
      return;
    }

    if (ev.type === 'DRAG_SELECTING') {
      const hadOverlay: boolean = this.contextMenu.visible || this.selectionBubble.visible;
      this.contextMenu = createHiddenContextMenuState();
      this.selectionBubble = createHiddenSelectionBubbleState();
      if (hadOverlay) {
        this.bumpRevision();
      }
      return;
    }

    if (ev.type === 'SELECTION_READY') {
      if (
        this.mode === 'PROJECT_ACTIVE' &&
        this.splitLayout.enabled &&
        evPane !== this.splitLayout.activePaneId
      ) {
        this.splitLayout.activePaneId = evPane;
        this.splitLayoutVersion++;
        this.outlineVersion++;
      }
      this.setLocalActiveLineOnlyForPane(evPane, ev.line);
      if (this.mode === 'PROJECT_ACTIVE') {
        this.trackFocusedMarkdownPath(this.getActiveTabRelPathForPane(evPane));
      }
      this.selectionBubble = createHiddenSelectionBubbleState();
      this.contextMenu = {
        visible: true,
        paneId: evPane,
        xVp: ev.xPx / density,
        yVp: ev.yPx / density,
        line: ev.line,
        col: ev.col,
        token: ev.token,
        selectedText: ev.selectedText,
        hasDragSelection: ev.selectedText.length > 0
      };
      this.bumpRevision();
      return;
    }

    if (ev.type === 'CONTEXT_MENU') {
      if (
        this.mode === 'PROJECT_ACTIVE' &&
        this.splitLayout.enabled &&
        evPane !== this.splitLayout.activePaneId
      ) {
        this.splitLayout.activePaneId = evPane;
        this.splitLayoutVersion++;
        this.outlineVersion++;
      }
      this.setLocalActiveLineOnlyForPane(evPane, ev.line);
      if (this.mode === 'PROJECT_ACTIVE') {
        this.trackFocusedMarkdownPath(this.getActiveTabRelPathForPane(evPane));
      }
      this.selectionBubble = createHiddenSelectionBubbleState();
      this.contextMenu = {
        visible: true,
        paneId: evPane,
        xVp: ev.xPx / density,
        yVp: ev.yPx / density,
        line: ev.line,
        col: ev.col,
        token: ev.token,
        selectedText: ev.selectedText,
        hasDragSelection: false
      };
      this.bumpRevision();
      return;
    }

    if (ev.type === 'SELECTION_CLEARED') {
      let needBump: boolean = false;
      if (this.selectionBubble.visible) {
        this.selectionBubble = createHiddenSelectionBubbleState();
        needBump = true;
      }
      if (
        this.contextMenu.visible &&
        this.contextMenu.paneId === evPane &&
        this.contextMenu.hasDragSelection
      ) {
        this.contextMenu = createHiddenContextMenuState();
        needBump = true;
      }
      if (needBump) {
        this.bumpRevision();
      }
      return;
    }

    if (ev.type === 'CTRL_CLICK') {
      if (
        this.mode === 'PROJECT_ACTIVE' &&
        this.splitLayout.enabled &&
        evPane !== this.splitLayout.activePaneId
      ) {
        this.splitLayout.activePaneId = evPane;
        this.splitLayoutVersion++;
        this.outlineVersion++;
      }
      this.setLocalActiveLineOnlyForPane(evPane, ev.line);
      this.dismissTransientOverlays();
      void this.executeSemanticNavigation('DEFINITION', ev.line, ev.col, ev.token, evPane);
      return;
    }

    if (ev.type === 'PINCH_ZOOM') {
      const clampedFont: number = Math.max(10, Math.min(28, Math.round(ev.fontSizeFp)));
      this.fontSizeFp = clampedFont;
      this.lastConfigFontSizeFpByPane[evPane] = clampedFont;
      const curTab: TabViewState | null = this.getActiveTabForPane(evPane);
      const curScrollX: number = this.mode === 'SINGLE_FILE_MODAL'
        ? this.singleFileScrollXPx
        : (curTab?.scrollXPx ?? 0);
      const curActive: number = this.mode === 'SINGLE_FILE_MODAL'
        ? this.singleFileActiveLine
        : (curTab?.activeLine ?? 1);
      this.updateLocalViewportPositionForPane(
        evPane,
        ev.topPhysicalLine,
        ev.topLineSubPx,
        curScrollX,
        curActive
      );
      if (this.mode === 'PROJECT_ACTIVE' && this.splitLayout.enabled) {
        const otherPane: number = evPane === 0 ? 1 : 0;
        this.syncViewportToNative(otherPane);
      }
      this.scheduleDebouncedSessionPersist();
      this.bumpRevision();
      return;
    }

    if (ev.type === 'FOLD_CHANGED') {
      this.updateActiveTabCollapsedRanges(ev.collapsedRanges, evPane);
      this.scheduleDebouncedSessionPersist();
      this.bumpRevision();
    }
  }

  public scrollViewportFromWheel(
    deltaXVp: number,
    deltaYVp: number,
    paneId?: number
  ): void {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    if (!this.hasReadableDocumentForPane(targetPane)) {
      return;
    }
    const density: number = this.getDensityPxPerVp();
    const snap: ViewportStateSnapshot = NativeFacade.scrollViewportByDelta(
      deltaXVp * density,
      deltaYVp * density,
      targetPane
    );
    if (snap.ok) {
      this.updateLocalViewportPositionForPane(
        targetPane,
        snap.topPhysicalLine,
        snap.topLineSubPx,
        snap.scrollXPx,
        snap.activeLine
      );
      const prevMd: string = this.splitLayout.lastFocusedMdRelPath;
      if (this.mode === 'PROJECT_ACTIVE') {
        this.trackFocusedMarkdownPath(this.getActiveTabRelPathForPane(targetPane));
      }
      this.scheduleDebouncedSessionPersist();
      if (this.splitLayout.lastFocusedMdRelPath !== prevMd) {
        this.bumpRevision();
      }
    }
  }

  public scrollViewportByPage(
    direction: number,
    viewportHeightVp: number,
    paneId?: number
  ): void {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    if (!this.hasReadableDocumentForPane(targetPane)) {
      return;
    }
    const density: number = this.getDensityPxPerVp();
    const stepVp: number = Math.max(120, viewportHeightVp - 40);
    const snap: ViewportStateSnapshot = NativeFacade.scrollViewportByDelta(
      0,
      direction * stepVp * density,
      targetPane
    );
    if (snap.ok) {
      this.updateLocalViewportPositionForPane(
        targetPane,
        snap.topPhysicalLine,
        snap.topLineSubPx,
        snap.scrollXPx,
        snap.activeLine
      );
      const prevMd: string = this.splitLayout.lastFocusedMdRelPath;
      if (this.mode === 'PROJECT_ACTIVE') {
        this.trackFocusedMarkdownPath(this.getActiveTabRelPathForPane(targetPane));
      }
      this.scheduleDebouncedSessionPersist();
      if (this.splitLayout.lastFocusedMdRelPath !== prevMd) {
        this.bumpRevision();
      }
    }
  }

  public scrollViewportByLines(lines: number, paneId?: number): void {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    if (!this.hasReadableDocumentForPane(targetPane)) {
      return;
    }
    const density: number = this.getDensityPxPerVp();
    const lineHeightVp: number = Math.ceil(this.fontSizeFp * 1.45);
    const snap: ViewportStateSnapshot = NativeFacade.scrollViewportByDelta(
      0,
      lines * lineHeightVp * density,
      targetPane
    );
    if (snap.ok) {
      this.updateLocalViewportPositionForPane(
        targetPane,
        snap.topPhysicalLine,
        snap.topLineSubPx,
        snap.scrollXPx,
        snap.activeLine
      );
      const prevMd: string = this.splitLayout.lastFocusedMdRelPath;
      if (this.mode === 'PROJECT_ACTIVE') {
        this.trackFocusedMarkdownPath(this.getActiveTabRelPathForPane(targetPane));
      }
      this.scheduleDebouncedSessionPersist();
      if (this.splitLayout.lastFocusedMdRelPath !== prevMd) {
        this.bumpRevision();
      }
    }
  }

  public triggerContextMenuSemanticAction(
    actionKind: 'DEFINITION' | 'IMPLEMENTATION' | 'REFERENCES'
  ): void {
    const targetPane: number = this.normalizePaneId(this.contextMenu.paneId);
    const targetLine: number = this.contextMenu.line;
    const targetCol: number = this.contextMenu.col;
    const targetToken: string = this.contextMenu.token;
    NativeFacade.clearViewportSelection(targetPane);
    this.dismissContextMenu();
    if (
      this.mode === 'PROJECT_ACTIVE' &&
      this.splitLayout.enabled &&
      targetPane !== this.splitLayout.activePaneId
    ) {
      this.setActivePane(targetPane);
    }
    void this.executeSemanticNavigation(
      actionKind,
      targetLine,
      targetCol,
      targetToken,
      targetPane
    );
  }

  public async copyTextToClipboard(
    text: string,
    successToast: string = '已复制到系统剪贴板'
  ): Promise<void> {
    if (text.length === 0) {
      return;
    }
    try {
      const data: pasteboard.PasteData = pasteboard.createData(
        pasteboard.MIMETYPE_TEXT_PLAIN,
        text
      );
      await pasteboard.getSystemPasteboard().setData(data);
      this.showToast(successToast, false);
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      this.showToast(`复制到系统剪贴板失败: ${e.message}`, true);
    }
  }

  public async copyFromContextMenu(): Promise<void> {
    const targetPane: number = this.normalizePaneId(this.contextMenu.paneId);
    const hadDragSelection: boolean = this.contextMenu.hasDragSelection;
    let textToCopy: string = this.contextMenu.selectedText;
    let isSelectionCopy: boolean = hadDragSelection || textToCopy.length > 0;
    if (textToCopy.length === 0) {
      textToCopy = NativeFacade.getViewportSelectionText(targetPane);
      isSelectionCopy = textToCopy.length > 0;
    }
    if (textToCopy.length === 0) {
      textToCopy = this.contextMenu.token;
      isSelectionCopy = false;
    }
    NativeFacade.clearViewportSelection(targetPane);
    this.dismissContextMenu();
    if (textToCopy.length === 0) {
      this.showToast('当前无选中文本或标识符', false);
      return;
    }
    const preview: string = textToCopy.length > 24
      ? `${textToCopy.substring(0, 24)}…`
      : textToCopy;
    const toastText: string = isSelectionCopy
      ? `已复制选中文本（${textToCopy.length} 字符）`
      : `已复制「${preview}」`;
    await this.copyTextToClipboard(textToCopy, toastText);
  }

  public async copyActiveViewportSelection(paneId?: number): Promise<void> {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : (this.contextMenu.visible
        ? this.normalizePaneId(this.contextMenu.paneId)
        : this.getEffectiveActivePaneId());
    let textToCopy: string = '';
    let isSelectionCopy: boolean = false;
    if (this.contextMenu.visible && this.contextMenu.selectedText.length > 0) {
      textToCopy = this.contextMenu.selectedText;
      isSelectionCopy = true;
    }
    if (textToCopy.length === 0) {
      textToCopy = NativeFacade.getViewportSelectionText(targetPane);
      isSelectionCopy = textToCopy.length > 0;
    }
    if (textToCopy.length === 0 && this.contextMenu.visible) {
      textToCopy = this.contextMenu.token;
      isSelectionCopy = false;
    }
    if (textToCopy.length === 0) {
      this.showToast('当前无已选中的代码文本', false);
      return;
    }
    this.selectionBubble = createHiddenSelectionBubbleState();
    this.contextMenu = createHiddenContextMenuState();
    NativeFacade.clearViewportSelection(targetPane);
    const preview: string = textToCopy.length > 24
      ? `${textToCopy.substring(0, 24)}…`
      : textToCopy;
    const toastText: string = isSelectionCopy
      ? `已复制选中文本（${textToCopy.length} 字符）`
      : `已复制「${preview}」`;
    await this.copyTextToClipboard(textToCopy, toastText);
  }

  public handleEscapeShortcut(): void {
    if (this.candidatePicker.visible) {
      this.closeCandidatePicker();
      return;
    }
    if (this.contextMenu.visible) {
      const menuPane: number = this.normalizePaneId(this.contextMenu.paneId);
      NativeFacade.clearViewportSelection(menuPane);
      this.dismissContextMenu();
      return;
    }
    if (this.inFileSearch.visible) {
      this.closeInFileSearch();
      return;
    }
    if (this.gitBlobViewer.visible) {
      this.closeGitBlobViewer();
      return;
    }
    if (this.gitBlameViewer.visible) {
      this.closeGitBlameViewer();
      return;
    }
    if (this.gitDiffViewer.visible) {
      this.closeGitDiffViewer();
    }
  }

  // ---- Independent Search Entrance #1: In-File Continuous Substring Search ----

  private resetInFileSearchStateOnly(): void {
    this.inFileSearch = {
      visible: false,
      query: '',
      caseSensitive: true,
      totalMatches: 0,
      activeMatchIndex: 0
    };
  }

  public toggleInFileSearch(): void {
    if (this.inFileSearch.visible) {
      this.closeInFileSearch();
    } else {
      this.openInFileSearch();
    }
  }

  public openInFileSearch(paneId?: number): void {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    if (
      this.mode === 'PROJECT_ACTIVE' &&
      this.splitLayout.enabled &&
      targetPane !== this.splitLayout.activePaneId
    ) {
      this.setActivePane(targetPane);
    }
    if (!this.hasReadableDocumentForPane(targetPane)) {
      return;
    }
    const wasVisible: boolean = this.inFileSearch.visible;
    this.inFileSearch = {
      visible: true,
      query: this.inFileSearch.query,
      caseSensitive: wasVisible ? this.inFileSearch.caseSensitive : true,
      totalMatches: this.inFileSearch.totalMatches,
      activeMatchIndex: this.inFileSearch.activeMatchIndex
    };
    this.bumpRevision();
    if (this.inFileSearch.query.length > 0) {
      void this.executeInFileSearch();
    }
  }

  public clearAndCloseInFileSearch(): void {
    this.closeInFileSearch();
  }

  public closeInFileSearch(): void {
    const docKey0: string = this.getDocKeyForPane(0);
    if (docKey0.length > 0) {
      NativeFacade.clearInFileSearch(docKey0);
    }
    if (this.mode === 'PROJECT_ACTIVE' && this.splitLayout.enabled) {
      const docKey1: string = this.getDocKeyForPane(1);
      if (docKey1.length > 0 && docKey1 !== docKey0) {
        NativeFacade.clearInFileSearch(docKey1);
      }
    }
    this.resetInFileSearchStateOnly();
    this.bumpRevision();
  }

  public async updateInFileSearchQuery(query: string): Promise<void> {
    this.inFileSearch = {
      visible: this.inFileSearch.visible,
      query: query,
      caseSensitive: this.inFileSearch.caseSensitive,
      totalMatches: query.length === 0 ? 0 : this.inFileSearch.totalMatches,
      activeMatchIndex: query.length === 0 ? 0 : this.inFileSearch.activeMatchIndex
    };
    if (query.length === 0) {
      const docKey: string = this.getActiveDocKey();
      if (docKey.length > 0) {
        NativeFacade.clearInFileSearch(docKey);
      }
      this.bumpRevision();
      return;
    }
    await this.executeInFileSearch();
  }

  public async toggleInFileSearchCaseSensitive(): Promise<void> {
    this.inFileSearch = {
      visible: this.inFileSearch.visible,
      query: this.inFileSearch.query,
      caseSensitive: !this.inFileSearch.caseSensitive,
      totalMatches: this.inFileSearch.totalMatches,
      activeMatchIndex: this.inFileSearch.activeMatchIndex
    };
    if (this.inFileSearch.query.length > 0) {
      await this.executeInFileSearch();
    } else {
      this.bumpRevision();
    }
  }

  public async runInFileSearch(paneId?: number): Promise<void> {
    await this.executeInFileSearch(paneId);
  }

  private async executeInFileSearch(paneId?: number): Promise<void> {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    const docKey: string = this.getDocKeyForPane(targetPane);
    const targetQuery: string = this.inFileSearch.query;
    const targetCase: boolean = this.inFileSearch.caseSensitive;
    if (docKey.length === 0 || targetQuery.length === 0) {
      return;
    }
    const res: InFileSearchResult = await NativeFacade.searchInActiveDocument(
      docKey,
      targetQuery,
      targetCase,
      targetPane
    );
    if (
      !this.inFileSearch.visible ||
      this.getDocKeyForPane(targetPane) !== docKey ||
      this.inFileSearch.query !== targetQuery ||
      this.inFileSearch.caseSensitive !== targetCase
    ) {
      return;
    }
    if (res.ok) {
      this.inFileSearch = {
        visible: true,
        query: targetQuery,
        caseSensitive: targetCase,
        totalMatches: res.totalMatches,
        activeMatchIndex: res.activeMatchIndex
      };
      if (res.activeLine > 0) {
        this.setLocalActiveLineOnlyForPane(targetPane, res.activeLine);
      }
    }
    this.bumpRevision();
  }

  public stepInFileSearch(forward: boolean, paneId?: number): void {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    const docKey: string = this.getDocKeyForPane(targetPane);
    if (docKey.length === 0 || this.inFileSearch.query.length === 0) {
      return;
    }
    const res: InFileSearchResult = NativeFacade.stepInFileSearchMatch(
      docKey,
      forward,
      targetPane
    );
    if (res.ok) {
      this.inFileSearch = {
        visible: this.inFileSearch.visible,
        query: this.inFileSearch.query,
        caseSensitive: this.inFileSearch.caseSensitive,
        totalMatches: res.totalMatches,
        activeMatchIndex: res.activeMatchIndex
      };
      if (res.activeLine > 0) {
        this.setLocalActiveLineOnlyForPane(targetPane, res.activeLine);
      }
      this.bumpRevision();
    }
  }

  // ---- Goto Line Dialog (AT-NAV-05) ----

  public openGotoLineDialog(): void {
    if (!this.hasActiveReadableDocument()) {
      return;
    }
    this.gotoLineDialog = {
      visible: true,
      inputValue: '',
      errorText: ''
    };
    this.bumpRevision();
  }

  public closeGotoLineDialog(): void {
    if (this.gotoLineDialog.visible) {
      this.gotoLineDialog = {
        visible: false,
        inputValue: '',
        errorText: ''
      };
      this.bumpRevision();
    }
  }

  public updateGotoLineInput(val: string): void {
    this.gotoLineDialog = {
      visible: this.gotoLineDialog.visible,
      inputValue: val,
      errorText: ''
    };
    this.bumpRevision();
  }

  public submitGotoLine(): void {
    const targetPane: number = this.getEffectiveActivePaneId();
    const doc: DocumentMetaModel | null = this.getActiveDocumentMetaForPane(targetPane);
    const totalLines: number = doc !== null ? Math.max(1, doc.totalLines) : 1;
    const trimmed: string = this.gotoLineDialog.inputValue.trim();

    if (!/^\d+$/.test(trimmed)) {
      this.gotoLineDialog = {
        visible: true,
        inputValue: this.gotoLineDialog.inputValue,
        errorText: `请输入 1 ~ ${totalLines} 之间的有效行号`
      };
      this.bumpRevision();
      return;
    }

    const parsedLine: number = Number.parseInt(trimmed, 10);
    if (Number.isNaN(parsedLine) || parsedLine < 1 || parsedLine > totalLines) {
      this.gotoLineDialog = {
        visible: true,
        inputValue: this.gotoLineDialog.inputValue,
        errorText: `请输入 1 ~ ${totalLines} 之间的有效行号`
      };
      this.bumpRevision();
      return;
    }

    this.gotoLineDialog = {
      visible: false,
      inputValue: '',
      errorText: ''
    };

    const focusedRelPath: string = this.getActiveTabRelPathForPane(targetPane);
    if (this.mode === 'PROJECT_ACTIVE' && focusedRelPath.length > 0) {
      void this.navigateToProjectLocation(focusedRelPath, parsedLine, 0, true);
      return;
    }

    const snap: ViewportStateSnapshot = NativeFacade.viewportGotoLine(parsedLine, 0);
    if (snap.ok) {
      this.updateLocalViewportPositionForPane(
        0,
        snap.topPhysicalLine,
        snap.topLineSubPx,
        snap.scrollXPx,
        snap.activeLine
      );
    }
    this.bumpRevision();
  }

  // ---- On-Demand External File Change Detection (REQ-EXT-01) ----

  public async checkActiveTabExternalChange(paneId?: number): Promise<void> {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    const activeRelPath: string = this.getActiveTabRelPathForPane(targetPane);
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.activeProject.sourceKind !== 'IN_PLACE_AUTHORIZED' ||
      activeRelPath.length === 0
    ) {
      return;
    }
    const currentTab: TabViewState | null = this.getActiveTabForPane(targetPane);
    if (currentTab === null) {
      return;
    }

    const stat: FileStatResult = NativeFacade.statFileReadOnly(
      this.activeProject.rootFsPath,
      currentTab.relPath
    );

    let modifiedPending: boolean = false;
    let deletedPending: boolean = false;
    if (!stat.exists || stat.isDir) {
      deletedPending = true;
    } else if (
      currentTab.observedMtimeNs !== '0' &&
      (stat.mtimeNs !== currentTab.observedMtimeNs || stat.sizeBytes !== currentTab.observedSizeBytes)
    ) {
      modifiedPending = true;
    }

    if (
      currentTab.externalModifiedPending !== modifiedPending ||
      currentTab.externalDeletedPending !== deletedPending
    ) {
      const srcTabs: Array<TabViewState> = this.getTabsForPane(targetPane);
      const nextTabs: Array<TabViewState> = [];
      for (let i = 0; i < srcTabs.length; i++) {
        const t: TabViewState = srcTabs[i];
        if (t.relPath === currentTab.relPath) {
          const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
          updated.externalModifiedPending = modifiedPending;
          updated.externalDeletedPending = deletedPending;
          nextTabs.push(updated);
        } else {
          nextTabs.push(t);
        }
      }
      this.setTabsForPane(targetPane, nextTabs);
      this.bumpRevision();
    }
  }

  public async reloadActiveTabAfterExternalChange(paneId?: number): Promise<void> {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    const targetRelPath: string = this.getActiveTabRelPathForPane(targetPane);
    if (targetRelPath.length === 0 || this.activeProject === null) {
      return;
    }
    const docKey: string = this.getDocKeyForProjectTab(
      this.activeProject.projectId,
      targetRelPath
    );
    NativeFacade.closeDocumentBuffer(docKey);
    if (this.activeTabRelPath === targetRelPath) {
      this.scrollRestoreTokenByPane[0]++;
    }
    if (this.secondaryActiveTabRelPath === targetRelPath) {
      this.scrollRestoreTokenByPane[1]++;
    }
    await this.loadDocumentForTab(targetRelPath);
    if (this.activeProject !== null && this.filesDir.length > 0) {
      const reindexRes: SemanticIndexTaskResult = await NativeFacade.reindexSingleModifiedFile(
        this.activeProject.projectId,
        this.activeProject.rootFsPath,
        targetRelPath,
        this.filesDir
      );
      if (reindexRes.ok && this.activeProject !== null) {
        const status: ProjectIndexStatusModel = NativeFacade.getProjectIndexStatus(
          this.activeProject.projectId,
          this.filesDir
        );
        if (status.ok) {
          this.indexStatus = {
            ok: status.ok,
            projectId: this.activeProject.projectId,
            state: status.state,
            percent: status.percent,
            indexedFiles: status.indexedFiles,
            totalFiles: status.totalFiles,
            totalSymbols: status.totalSymbols,
            activeTaskId: this.indexStatus.activeTaskId
          };
          this.indexStatusVersion++;
        }
        this.refreshSandboxStats();
        if (this.symbolSearch.query.length > 0) {
          await this.runSymbolSearch();
        }
      }
    }
    if (this.inFileSearch.visible && this.inFileSearch.query.length > 0) {
      await this.executeInFileSearch();
    }
    void this.refreshGitWorkingStatusAndGutter();
    this.showToast('已从外部磁盘重新加载最新只读内容。', false);
  }

  public dismissExternalModifiedBanner(paneId?: number): void {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    const currentTab: TabViewState | null = this.getActiveTabForPane(targetPane);
    if (currentTab === null) {
      return;
    }
    const srcTabs: Array<TabViewState> = this.getTabsForPane(targetPane);
    const nextTabs: Array<TabViewState> = [];
    for (let i = 0; i < srcTabs.length; i++) {
      const t: TabViewState = srcTabs[i];
      if (t.relPath === currentTab.relPath) {
        const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
        updated.externalModifiedPending = false;
        nextTabs.push(updated);
      } else {
        nextTabs.push(t);
      }
    }
    this.setTabsForPane(targetPane, nextTabs);
    this.bumpRevision();
  }

  // ---- History & Sandbox Storage Management ----

  public requestRemoveProjectHistory(project: ProjectDescriptor): void {
    let bytesEstimate: number = 0;
    if (project.sourceKind !== 'IN_PLACE_AUTHORIZED') {
      for (let i = 0; i < this.sandboxStats.sandboxProjects.length; i++) {
        if (this.sandboxStats.sandboxProjects[i].name === project.sandboxFolderName) {
          bytesEstimate = this.sandboxStats.sandboxProjects[i].bytes;
          break;
        }
      }
    }
    this.pendingDeleteConfirm = {
      visible: true,
      confirmKind: 'PROJECT_HISTORY',
      projectId: project.projectId,
      displayName: project.displayName,
      sourceKind: project.sourceKind,
      sandboxFolderName: project.sandboxFolderName,
      bytes: bytesEstimate
    };
    this.bumpRevision();
  }

  public requestDeleteSandboxCopy(folderName: string, bytes: number): void {
    const matchedProjectId: string = this.findProjectIdBySandboxFolder(folderName);
    this.pendingDeleteConfirm = {
      visible: true,
      confirmKind: 'SANDBOX_COPY',
      projectId: matchedProjectId,
      displayName: folderName,
      sourceKind: 'SANDBOX_ZIP_EXTRACT',
      sandboxFolderName: folderName,
      bytes: bytes
    };
    this.bumpRevision();
  }

  public requestClearProjectIndex(projectId: string, bytes: number): void {
    const proj: ProjectDescriptor | null = this.findProjectById(projectId);
    this.pendingDeleteConfirm = {
      visible: true,
      confirmKind: 'CLEAR_INDEX',
      projectId: projectId,
      displayName: proj !== null ? proj.displayName : projectId,
      sourceKind: proj !== null ? proj.sourceKind : 'SANDBOX_ZIP_EXTRACT',
      sandboxFolderName: '',
      bytes: bytes
    };
    this.bumpRevision();
  }

  public requestClearOrphanCaches(): void {
    this.pendingDeleteConfirm = {
      visible: true,
      confirmKind: 'ORPHAN_CACHE',
      projectId: '',
      displayName: '全部失效历史缓存',
      sourceKind: 'SANDBOX_ZIP_EXTRACT',
      sandboxFolderName: '',
      bytes: 0
    };
    this.bumpRevision();
  }

  public cancelPendingDelete(): void {
    this.pendingDeleteConfirm = {
      visible: false,
      confirmKind: 'PROJECT_HISTORY',
      projectId: '',
      displayName: '',
      sourceKind: 'IN_PLACE_AUTHORIZED',
      sandboxFolderName: '',
      bytes: 0
    };
    this.bumpRevision();
  }

  public async confirmPendingDelete(): Promise<void> {
    const req: PendingDeleteConfirmState = this.pendingDeleteConfirm;
    this.cancelPendingDelete();

    if (req.confirmKind === 'PROJECT_HISTORY') {
      const target: ProjectDescriptor | null = this.findProjectById(req.projectId);
      if (target !== null) {
        if (target.sourceKind === 'IN_PLACE_AUTHORIZED') {
          // Only clear index cache & revoke permission; NEVER modify original folder
          NativeFacade.clearProjectIndexCache(this.filesDir, target.projectId);
          this.tryRevokePermissionBestEffort(target.externalUri);
        } else {
          NativeFacade.deleteSandboxProjectCopy(
            this.filesDir,
            target.sandboxFolderName,
            target.projectId
          );
        }
      }
      this.removeProjectFromRegistryAndCloseIfActive(req.projectId);
      this.refreshSandboxStats();
      this.showToast(`已移除项目「${req.displayName}」。`, false);
    } else if (req.confirmKind === 'SANDBOX_COPY') {
      NativeFacade.deleteSandboxProjectCopy(
        this.filesDir,
        req.sandboxFolderName,
        req.projectId
      );
      if (req.projectId.length > 0) {
        this.removeProjectFromRegistryAndCloseIfActive(req.projectId);
      }
      this.refreshSandboxStats();
      this.showToast(`已永久删除沙箱副本「${req.sandboxFolderName}」。`, false);
    } else if (req.confirmKind === 'CLEAR_INDEX') {
      if (
        this.activeProject !== null &&
        this.activeProject.projectId === req.projectId &&
        this.indexStatus.activeTaskId.length > 0 &&
        this.indexStatus.state === 'INDEXING'
      ) {
        NativeFacade.cancelBackgroundTask(this.indexStatus.activeTaskId);
      }
      NativeFacade.clearProjectIndexCache(this.filesDir, req.projectId);
      if (this.activeProject !== null && this.activeProject.projectId === req.projectId) {
        this.indexStatus = createIdleProjectIndexStatus(req.projectId);
        this.indexStatusVersion++;
        this.symbolSearch = {
          query: this.symbolSearch.query,
          caseSensitive: this.symbolSearch.caseSensitive,
          loading: false,
          hasSearched: false,
          totalMatches: 0,
          items: []
        };
        this.symbolSearchVersion++;
        this.referencesPanel = createEmptyReferencesPanelState();
        this.referencesVersion++;
        this.candidatePicker = createEmptyCandidatePickerState();
      }
      this.refreshSandboxStats();
      this.showToast(`已清空项目「${req.displayName}」索引缓存。`, false);
    } else if (req.confirmKind === 'ORPHAN_CACHE') {
      const activeIds: Array<string> = [];
      for (let i = 0; i < this.registry.projects.length; i++) {
        activeIds.push(this.registry.projects[i].projectId);
      }
      const cleaned: number = NativeFacade.clearAllOrphanCaches(this.filesDir, activeIds);
      this.refreshSandboxStats();
      this.showToast(`已清理 ${cleaned} 个失效/孤儿缓存条目。`, false);
    }
  }

  private findProjectIdBySandboxFolder(folderName: string): string {
    for (let i = 0; i < this.registry.projects.length; i++) {
      if (this.registry.projects[i].sandboxFolderName === folderName) {
        return this.registry.projects[i].projectId;
      }
    }
    return '';
  }

  private removeProjectFromRegistryAndCloseIfActive(projectId: string): void {
    const remaining: Array<ProjectDescriptor> = [];
    for (let i = 0; i < this.registry.projects.length; i++) {
      if (this.registry.projects[i].projectId !== projectId) {
        remaining.push(this.registry.projects[i]);
      }
    }
    const nextLastId: string =
      this.registry.lastActiveProjectId === projectId ? '' : this.registry.lastActiveProjectId;
    this.registry = {
      version: 1,
      lastActiveProjectId: nextLastId,
      projects: remaining
    };
    this.saveRegistryOnly();

    if (this.activeProject !== null && this.activeProject.projectId === projectId) {
      NativeFacade.clearDocumentBuffersByPrefix(`tab:${projectId}:`);
      this.activeProject = null;
      this.tabs = [];
      this.activeTabRelPath = '';
      this.secondaryTabs = [];
      this.secondaryActiveTabRelPath = '';
      this.splitLayout.enabled = false;
      this.splitLayout.activePaneId = 0;
      this.splitLayout.lastFocusedMdRelPath = '';
      this.splitLayoutVersion++;
      this.docMetaCache.clear();
      this.structureCache.clear();
      this.collapsedOutlineNodeIds.clear();
      this.outlineVersion++;
      this.historyDropdownOpen = false;
      this.navHistory = NativeFacade.navHistoryReset('', '');
      this.cancelAndResetProjectSearch();
      this.cancelAndResetSemanticState();
      this.resetGitState();
      this.treeRoots = [];
      this.treeVersion++;
      this.showSandboxViewInWelcome = false;
      this.drawerOpenOverlay = false;
      this.dismissTransientOverlays();
      this.referencesPanel = createEmptyReferencesPanelState();
      this.referencesVersion++;
      this.candidatePicker = createEmptyCandidatePickerState();
      this.resetInFileSearchStateOnly();
      this.gotoLineDialog = { visible: false, inputValue: '', errorText: '' };
      this.mode = 'WELCOME_IDLE';
      this.syncViewportToNative();
    }
    this.bumpRevision();
  }

  private tryRevokePermissionBestEffort(uri: string): void {
    if (uri.length === 0) {
      return;
    }
    try {
      const policy: fileShare.PolicyInfo = {
        uri: uri,
        operationMode: fileShare.OperationMode.READ_MODE
      };
      fileShare.revokePermission([policy]);
    } catch (_e) {
      // Best-effort revocation
    }
  }

  // ---- M3 Document Structure, Outline & Code Folding ----

  private async loadDocumentStructureAndApplyFolds(
    docKey: string,
    fileNameOrRelPath: string,
    persistedCollapsed: Array<FoldRangeItem>,
    paneId: number = 0
  ): Promise<void> {
    const structure: DocumentStructureModel = await NativeFacade.parseDocumentStructure(
      docKey,
      fileNameOrRelPath
    );
    if (!this.isDocKeyStillRelevant(docKey)) {
      return;
    }
    this.structureCache.set(docKey, structure);
    this.outlineVersion++;

    if (persistedCollapsed.length > 0 && this.mode === 'PROJECT_ACTIVE') {
      const targetPane: number = this.normalizePaneId(paneId);
      const foldRes: FoldMutationResult = NativeFacade.setViewportCollapsedRanges(
        docKey,
        persistedCollapsed,
        targetPane
      );
      if (foldRes.ok) {
        this.updateTabCollapsedRangesByDocKey(docKey, foldRes.collapsedRanges, targetPane);
      }
    }
    this.bumpRevision();
  }

  private isDocKeyStillRelevant(docKey: string): boolean {
    if (this.mode === 'SINGLE_FILE_MODAL') {
      return this.getActiveDocKey() === docKey;
    }
    if (this.mode === 'PROJECT_ACTIVE' && this.activeProject !== null) {
      for (let i = 0; i < this.tabs.length; i++) {
        if (this.getDocKeyForProjectTab(this.activeProject.projectId, this.tabs[i].relPath) === docKey) {
          return true;
        }
      }
      for (let i = 0; i < this.secondaryTabs.length; i++) {
        if (
          this.getDocKeyForProjectTab(this.activeProject.projectId, this.secondaryTabs[i].relPath) ===
          docKey
        ) {
          return true;
        }
      }
    }
    return false;
  }

  private updateActiveTabCollapsedRanges(
    ranges: Array<FoldRangeItem>,
    paneId?: number
  ): void {
    if (this.mode !== 'PROJECT_ACTIVE') {
      return;
    }
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    const activeRelPath: string = this.getActiveTabRelPathForPane(targetPane);
    if (activeRelPath.length === 0) {
      return;
    }
    const srcTabs: Array<TabViewState> = this.getTabsForPane(targetPane);
    const nextTabs: Array<TabViewState> = [];
    for (let i = 0; i < srcTabs.length; i++) {
      const t: TabViewState = srcTabs[i];
      if (t.relPath === activeRelPath) {
        const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
        updated.collapsedRanges = ranges.slice();
        nextTabs.push(updated);
      } else {
        nextTabs.push(t);
      }
    }
    this.setTabsForPane(targetPane, nextTabs);
  }

  private updateTabCollapsedRangesByDocKey(
    docKey: string,
    ranges: Array<FoldRangeItem>,
    paneId?: number
  ): void {
    if (this.activeProject === null) {
      return;
    }
    const projectId: string = this.activeProject.projectId;
    const panes: Array<number> = paneId !== undefined ? [paneId === 1 ? 1 : 0] : [0, 1];
    for (let idx = 0; idx < panes.length; idx++) {
      const p: number = panes[idx];
      const srcTabs: Array<TabViewState> = this.getTabsForPane(p);
      let modified: boolean = false;
      const nextTabs: Array<TabViewState> = [];
      for (let i = 0; i < srcTabs.length; i++) {
        const t: TabViewState = srcTabs[i];
        if (this.getDocKeyForProjectTab(projectId, t.relPath) === docKey) {
          modified = true;
          const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
          updated.collapsedRanges = ranges.slice();
          nextTabs.push(updated);
        } else {
          nextTabs.push(t);
        }
      }
      if (modified) {
        this.setTabsForPane(p, nextTabs);
      }
    }
  }

  public getActiveDocumentStructureForPane(paneId: number): DocumentStructureModel | null {
    const docKey: string = this.getDocKeyForPane(paneId);
    if (docKey.length === 0) {
      return null;
    }
    return this.structureCache.get(docKey) ?? null;
  }

  public getActiveDocumentStructure(): DocumentStructureModel | null {
    return this.getActiveDocumentStructureForPane(this.getEffectiveActivePaneId());
  }

  public isDocumentDataFormatForPane(paneId: number): boolean {
    const p: number = paneId === 1 ? 1 : 0;
    const activeName: string = this.mode === 'SINGLE_FILE_MODAL'
      ? (p === 0 ? (this.singleFileBanner?.fileName ?? '') : '')
      : this.getActiveTabRelPathForPane(p);
    const lowerName: string = activeName.toLowerCase();
    if (lowerName.endsWith('.json') || lowerName.endsWith('.json5')) {
      return true;
    }
    const structure: DocumentStructureModel | null = this.getActiveDocumentStructureForPane(p);
    return structure !== null && structure.isDataFormat;
  }

  public isActiveDocumentDataFormat(): boolean {
    return this.isDocumentDataFormatForPane(this.getEffectiveActivePaneId());
  }

  public toggleFoldAtLine(startLine1Based: number, paneId?: number): void {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    const docKey: string = this.getDocKeyForPane(targetPane);
    if (docKey.length === 0 || !this.hasReadableDocumentForPane(targetPane)) {
      return;
    }
    const res: FoldMutationResult = NativeFacade.toggleViewportFoldAtLine(
      docKey,
      startLine1Based,
      targetPane
    );
    if (res.ok) {
      this.updateActiveTabCollapsedRanges(res.collapsedRanges, targetPane);
      this.scheduleDebouncedSessionPersist();
      this.bumpRevision();
    }
  }

  public expandOrCollapseAllFolds(collapseAll: boolean, paneId?: number): void {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    const docKey: string = this.getDocKeyForPane(targetPane);
    if (docKey.length === 0 || !this.hasReadableDocumentForPane(targetPane)) {
      return;
    }
    const res: FoldMutationResult = NativeFacade.expandOrCollapseAllFolds(
      docKey,
      collapseAll,
      targetPane
    );
    if (res.ok) {
      this.updateActiveTabCollapsedRanges(res.collapsedRanges, targetPane);
      this.scheduleDebouncedSessionPersist();
      this.bumpRevision();
    }
  }

  public expandAllActiveFolds(paneId?: number): void {
    this.expandOrCollapseAllFolds(false, paneId);
  }

  public collapseAllActiveFolds(paneId?: number): void {
    this.expandOrCollapseAllFolds(true, paneId);
  }

  public toggleOutlineNodeExpanded(nodeId: string): void {
    const docKey: string = this.getActiveDocKey();
    if (docKey.length === 0) {
      return;
    }
    let collapsedSet: Set<string> | undefined = this.collapsedOutlineNodeIds.get(docKey);
    if (collapsedSet === undefined) {
      collapsedSet = new Set<string>();
      this.collapsedOutlineNodeIds.set(docKey, collapsedSet);
    }
    if (collapsedSet.has(nodeId)) {
      collapsedSet.delete(nodeId);
    } else {
      collapsedSet.add(nodeId);
    }
    this.outlineVersion++;
    this.bumpRevision();
  }

  public getActiveLineNumber(): number {
    if (this.mode === 'SINGLE_FILE_MODAL') {
      return this.singleFileActiveLine;
    }
    const tab: TabViewState | null = this.getActiveTab();
    return tab !== null ? tab.activeLine : 1;
  }

  private findInnermostOutlineNodeId(
    nodes: Array<OutlineNodeModel>,
    activeLine: number
  ): string {
    for (let i = 0; i < nodes.length; i++) {
      const node: OutlineNodeModel = nodes[i];
      if (activeLine >= node.startLine && activeLine <= node.endLine) {
        if (node.children.length > 0) {
          const innerId: string = this.findInnermostOutlineNodeId(node.children, activeLine);
          if (innerId.length > 0) {
            return innerId;
          }
        }
        return node.id;
      }
    }
    return '';
  }

  public isOutlineNodeExpanded(nodeId: string): boolean {
    const docKey: string = this.getActiveDocKey();
    if (docKey.length === 0) {
      return true;
    }
    const collapsedSet: Set<string> | undefined = this.collapsedOutlineNodeIds.get(docKey);
    return collapsedSet === undefined || !collapsedSet.has(nodeId);
  }

  public getActiveOutlineNodeId(): string {
    const structure: DocumentStructureModel | null = this.getActiveDocumentStructure();
    if (structure === null || structure.outline.length === 0) {
      return '';
    }
    return this.findInnermostOutlineNodeId(structure.outline, this.getActiveLineNumber());
  }

  public getFlattenedOutlineRows(): Array<FlattenedOutlineRow> {
    const docKey: string = this.getActiveDocKey();
    const structure: DocumentStructureModel | null = this.getActiveDocumentStructure();
    if (docKey.length === 0 || structure === null || structure.outline.length === 0) {
      return [];
    }
    const activeLine: number = this.getActiveLineNumber();
    const activeNodeId: string = this.findInnermostOutlineNodeId(structure.outline, activeLine);
    const collapsedSet: Set<string> | undefined = this.collapsedOutlineNodeIds.get(docKey);
    const out: Array<FlattenedOutlineRow> = [];
    this.appendFlattenedOutlineNodes(structure.outline, 0, activeNodeId, collapsedSet, out);
    return out;
  }

  private appendFlattenedOutlineNodes(
    nodes: Array<OutlineNodeModel>,
    depth: number,
    activeNodeId: string,
    collapsedSet: Set<string> | undefined,
    out: Array<FlattenedOutlineRow>
  ): void {
    for (let i = 0; i < nodes.length; i++) {
      const node: OutlineNodeModel = nodes[i];
      const hasChildren: boolean = node.children.length > 0;
      const isExpanded: boolean = collapsedSet === undefined || !collapsedSet.has(node.id);
      out.push({
        key: `${node.id}:${depth}:${node.startLine}`,
        node: node,
        depth: depth,
        hasChildren: hasChildren,
        expanded: isExpanded,
        isActive: node.id === activeNodeId
      });
      if (hasChildren && isExpanded) {
        this.appendFlattenedOutlineNodes(node.children, depth + 1, activeNodeId, collapsedSet, out);
      }
    }
  }

  public async jumpToOutlineNode(node: OutlineNodeModel): Promise<void> {
    const targetLine: number = Math.max(1, node.startLine);
    const targetCol: number = Math.max(0, node.startCol);
    if (this.mode === 'SINGLE_FILE_MODAL') {
      const snap: ViewportStateSnapshot = NativeFacade.viewportGotoLine(targetLine, 0);
      if (snap.ok) {
        this.updateLocalViewportPositionForPane(
          0,
          snap.topPhysicalLine,
          snap.topLineSubPx,
          snap.scrollXPx,
          targetLine
        );
      }
      this.bumpRevision();
      return;
    }
    const activeRelPath: string = this.getFocusedActiveTabRelPath();
    if (this.mode === 'PROJECT_ACTIVE' && activeRelPath.length > 0) {
      await this.navigateToProjectLocation(activeRelPath, targetLine, targetCol, true);
      if (this.drawerOpenOverlay) {
        this.drawerOpenOverlay = false;
        this.bumpRevision();
      }
    }
  }

  // ---- M3 Navigation History (AT-HIST-01) ----

  public toggleHistoryDropdown(): void {
    if (this.mode !== 'PROJECT_ACTIVE') {
      return;
    }
    this.historyDropdownOpen = !this.historyDropdownOpen;
    this.bumpRevision();
  }

  public closeHistoryDropdown(): void {
    if (this.historyDropdownOpen) {
      this.historyDropdownOpen = false;
      this.bumpRevision();
    }
  }

  public async navigateToProjectLocation(
    targetRelPath: string,
    targetLine1Based: number,
    targetCol0Based: number,
    recordHistory: boolean,
    explicitTargetTopLine?: number,
    explicitTargetTopSubPx?: number
  ): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null || targetRelPath.length === 0) {
      return;
    }
    const targetPane: number = this.getEffectiveActivePaneId();
    const safeLine: number = Math.max(1, targetLine1Based);
    const safeCol: number = Math.max(0, targetCol0Based);

    const departureTab: TabViewState | null = this.getActiveTabForPane(targetPane);
    const fromRelPath: string = departureTab !== null ? departureTab.relPath : '';
    const fromLine: number = departureTab !== null ? Math.max(1, departureTab.activeLine) : 1;
    const fromCol: number = 0;
    const fromTopLine: number = departureTab !== null ? Math.max(1, departureTab.topPhysicalLine) : 1;
    const fromTopSubPx: number = departureTab !== null ? departureTab.topLineSubPx : 0;

    if (this.getActiveTabRelPathForPane(targetPane) !== targetRelPath) {
      await this.openOrFocusTabInPane(targetRelPath, targetPane);
    }

    if (explicitTargetTopLine !== undefined && explicitTargetTopLine > 0) {
      const targetTab: TabViewState | null = this.getActiveTabForPane(targetPane);
      const targetScrollX: number = targetTab !== null ? targetTab.scrollXPx : 0;
      this.updateLocalViewportPositionForPane(
        targetPane,
        explicitTargetTopLine,
        explicitTargetTopSubPx ?? 0,
        targetScrollX,
        safeLine
      );
      this.scrollRestoreTokenByPane[targetPane]++;
      this.syncViewportToNative(targetPane);
    } else {
      const snap: ViewportStateSnapshot = NativeFacade.viewportGotoLine(safeLine, targetPane);
      if (snap.ok) {
        this.updateLocalViewportPositionForPane(
          targetPane,
          snap.topPhysicalLine,
          snap.topLineSubPx,
          snap.scrollXPx,
          safeLine
        );
      } else {
        this.setLocalActiveLineOnlyForPane(targetPane, safeLine);
      }
    }

    const arrivedTab: TabViewState | null = this.getActiveTabForPane(targetPane);
    const toTopLine: number = arrivedTab !== null ? Math.max(1, arrivedTab.topPhysicalLine) : safeLine;
    const toTopSubPx: number = arrivedTab !== null ? arrivedTab.topLineSubPx : 0;

    if (recordHistory && fromRelPath.length > 0) {
      this.navHistory = NativeFacade.navHistoryRecordJump(
        fromRelPath,
        fromLine,
        fromCol,
        fromTopLine,
        fromTopSubPx,
        targetRelPath,
        safeLine,
        safeCol,
        toTopLine,
        toTopSubPx
      );
    }

    this.historyDropdownOpen = false;
    this.persistCurrentSession();
    this.bumpRevision();
  }

  public async goBackHistory(): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE' || !this.navHistory.canGoBack) {
      return;
    }
    const res: NavHistorySnapshotModel = NativeFacade.navHistoryGoBack();
    this.navHistory = res;
    if (res.ok && res.hasTarget && res.target !== null) {
      await this.navigateToProjectLocation(
        res.target.relPath,
        res.target.line,
        res.target.col,
        false,
        res.target.topLine,
        res.target.topLineSubPx
      );
      return;
    }
    this.historyDropdownOpen = false;
    this.bumpRevision();
  }

  public async goForwardHistory(): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE' || !this.navHistory.canGoForward) {
      return;
    }
    const res: NavHistorySnapshotModel = NativeFacade.navHistoryGoForward();
    this.navHistory = res;
    if (res.ok && res.hasTarget && res.target !== null) {
      await this.navigateToProjectLocation(
        res.target.relPath,
        res.target.line,
        res.target.col,
        false,
        res.target.topLine,
        res.target.topLineSubPx
      );
      return;
    }
    this.historyDropdownOpen = false;
    this.bumpRevision();
  }

  public async jumpToHistoryIndex(idx: number): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE') {
      return;
    }
    const res: NavHistorySnapshotModel = NativeFacade.navHistoryJumpToIndex(idx);
    this.navHistory = res;
    if (res.ok && res.hasTarget && res.target !== null) {
      await this.navigateToProjectLocation(
        res.target.relPath,
        res.target.line,
        res.target.col,
        false,
        res.target.topLine,
        res.target.topLineSubPx
      );
      return;
    }
    this.historyDropdownOpen = false;
    this.bumpRevision();
  }

  // ---- M3 Full-Project Text Search (Entrance #2, Pure Substring, Aa ON by Default) ----

  private cancelAndResetProjectSearch(): void {
    if (this.projectSearch.running && this.projectSearch.taskId.length > 0) {
      NativeFacade.cancelBackgroundTask(this.projectSearch.taskId);
    }
    this.projectSearch = createEmptyProjectSearchState();
    this.projectSearchVersion++;
  }

  private normalizeRelSubDir(raw: string): string {
    let clean: string = raw.trim();
    while (clean.startsWith('./')) {
      clean = clean.substring(2);
    }
    while (clean.startsWith('/')) {
      clean = clean.substring(1);
    }
    while (clean.endsWith('/')) {
      clean = clean.substring(0, clean.length - 1);
    }
    return clean;
  }

  public openProjectSearchSidebar(): void {
    if (this.mode !== 'PROJECT_ACTIVE') {
      return;
    }
    this.showSandboxViewInWelcome = false;
    this.activeSidebarSection = 'PROJECT_SEARCH';
    this.sidebarCollapsedDesktop = false;
    if (this.isPhoneDevice()) {
      this.drawerOpenOverlay = true;
    }
    this.bumpRevision();
  }

  public updateProjectSearchQuery(val: string): void {
    this.projectSearch.query = val;
    this.projectSearchVersion++;
    this.bumpRevision();
  }

  public toggleProjectSearchCaseSensitive(): void {
    this.projectSearch.caseSensitive = !this.projectSearch.caseSensitive;
    this.projectSearchVersion++;
    this.bumpRevision();
    if (this.projectSearch.query.length > 0 && this.projectSearch.hasSearched) {
      void this.runProjectTextSearch();
    }
  }

  public updateProjectSearchSubDirInput(val: string): void {
    this.projectSearch.subDirInput = val;
    this.projectSearch.subDirOverride = this.normalizeRelSubDir(val);
    this.projectSearchVersion++;
    this.bumpRevision();
  }

  public setProjectSearchSubDir(subDir: string): void {
    const clean: string = this.normalizeRelSubDir(subDir);
    this.projectSearch.subDirOverride = clean;
    this.projectSearch.subDirInput = clean;
    this.projectSearch.subDirPickerOpen = false;
    this.projectSearchVersion++;
    this.bumpRevision();
  }

  public clearProjectSearchSubDir(): void {
    this.projectSearch.subDirOverride = '';
    this.projectSearch.subDirInput = '';
    this.projectSearch.subDirPickerOpen = false;
    this.projectSearchVersion++;
    this.bumpRevision();
  }

  public async toggleProjectSearchSubDirPicker(): Promise<void> {
    this.projectSearch.subDirPickerOpen = !this.projectSearch.subDirPickerOpen;
    this.projectSearchVersion++;
    this.bumpRevision();
    if (this.projectSearch.subDirPickerOpen && this.projectSearch.availableSubDirs.length === 0) {
      await this.loadProjectSearchSubDirs();
    }
  }

  private async loadProjectSearchSubDirs(): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null) {
      return;
    }
    const targetProjectId: string = this.activeProject.projectId;
    const targetRootPath: string = this.activeProject.rootFsPath;
    this.projectSearch.loadingSubDirs = true;
    this.projectSearchVersion++;
    this.bumpRevision();

    const collected: Array<string> = [];
    const rootRes: DirectoryListResult = await NativeFacade.listDirectoryZeroExclusion(
      targetRootPath,
      ''
    );
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.activeProject.projectId !== targetProjectId
    ) {
      return;
    }
    if (rootRes.ok) {
      const level1Dirs: Array<string> = [];
      for (let i = 0; i < rootRes.entries.length; i++) {
        const entry: DirectoryEntryItem = rootRes.entries[i];
        if (entry.isDir) {
          collected.push(entry.relPath);
          level1Dirs.push(entry.relPath);
        }
      }
      // Load 2nd-level directories (capped to keep picker instant on huge projects)
      const cap: number = Math.min(level1Dirs.length, 32);
      for (let i = 0; i < cap; i++) {
        if (
          this.mode !== 'PROJECT_ACTIVE' ||
          this.activeProject === null ||
          this.activeProject.projectId !== targetProjectId
        ) {
          return;
        }
        const subRes: DirectoryListResult = await NativeFacade.listDirectoryZeroExclusion(
          targetRootPath,
          level1Dirs[i]
        );
        if (subRes.ok) {
          for (let j = 0; j < subRes.entries.length; j++) {
            if (subRes.entries[j].isDir) {
              collected.push(subRes.entries[j].relPath);
            }
          }
        }
      }
    }

    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.activeProject.projectId !== targetProjectId
    ) {
      return;
    }
    collected.sort();
    this.projectSearch.availableSubDirs = collected;
    this.projectSearch.loadingSubDirs = false;
    this.projectSearchVersion++;
    this.bumpRevision();
  }

  public async runProjectTextSearch(): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null) {
      return;
    }
    const targetProjectId: string = this.activeProject.projectId;
    const targetRootPath: string = this.activeProject.rootFsPath;
    const targetQuery: string = this.projectSearch.query;
    if (targetQuery.length === 0) {
      return;
    }
    if (this.projectSearch.running && this.projectSearch.taskId.length > 0) {
      NativeFacade.cancelBackgroundTask(this.projectSearch.taskId);
    }

    const taskId: string = `psearch_${Date.now()}_${Math.floor(Math.random() * 1000)}`;
    const targetCase: boolean = this.projectSearch.caseSensitive;
    const targetSubDir: string = this.normalizeRelSubDir(
      this.projectSearch.subDirInput.length > 0
        ? this.projectSearch.subDirInput
        : this.projectSearch.subDirOverride
    );

    this.projectSearch.subDirOverride = targetSubDir;
    this.projectSearch.subDirPickerOpen = false;
    this.projectSearch.running = true;
    this.projectSearch.taskId = taskId;
    this.projectSearch.filesDone = 0;
    this.projectSearch.filesTotal = 0;
    this.projectSearch.currentFile = '';
    this.projectSearch.cancelled = false;
    this.projectSearch.groups = [];
    this.projectSearchVersion++;
    this.bumpRevision();

    const res: ProjectSearchResultModel = await NativeFacade.startProjectTextSearch(
      taskId,
      targetRootPath,
      targetQuery,
      targetCase,
      targetSubDir,
      2000
    );

    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.activeProject.projectId !== targetProjectId ||
      this.projectSearch.taskId !== taskId
    ) {
      return;
    }

    const groupsMap: Map<string, ProjectSearchFileGroup> = new Map<string, ProjectSearchFileGroup>();
    const grouped: Array<ProjectSearchFileGroup> = [];
    for (let i = 0; i < res.items.length; i++) {
      const item: ProjectSearchMatchItem = res.items[i];
      let grp: ProjectSearchFileGroup | undefined = groupsMap.get(item.relPath);
      if (grp === undefined) {
        grp = {
          relPath: item.relPath,
          expanded: true,
          matches: []
        };
        groupsMap.set(item.relPath, grp);
        grouped.push(grp);
      }
      grp.matches.push(item);
    }

    this.projectSearch.running = false;
    this.projectSearch.hasSearched = true;
    this.projectSearch.cancelled = res.cancelled;
    this.projectSearch.filesScanned = res.filesScanned;
    this.projectSearch.totalMatches = res.totalMatches;
    this.projectSearch.matchedFiles = res.matchedFiles;
    this.projectSearch.truncated = res.truncated;
    this.projectSearch.groups = grouped;
    this.projectSearchVersion++;
    this.bumpRevision();
  }

  public cancelProjectTextSearch(): void {
    if (this.projectSearch.running && this.projectSearch.taskId.length > 0) {
      NativeFacade.cancelBackgroundTask(this.projectSearch.taskId);
    }
  }

  public isProjectSearchGroupExpanded(relPath: string): boolean {
    for (let i = 0; i < this.projectSearch.groups.length; i++) {
      if (this.projectSearch.groups[i].relPath === relPath) {
        return this.projectSearch.groups[i].expanded;
      }
    }
    return true;
  }

  public getProjectSearchGroupMatchCount(relPath: string): number {
    for (let i = 0; i < this.projectSearch.groups.length; i++) {
      if (this.projectSearch.groups[i].relPath === relPath) {
        return this.projectSearch.groups[i].matches.length;
      }
    }
    return 0;
  }

  public toggleProjectSearchGroupExpanded(relPath: string): void {
    for (let i = 0; i < this.projectSearch.groups.length; i++) {
      if (this.projectSearch.groups[i].relPath === relPath) {
        this.projectSearch.groups[i].expanded = !this.projectSearch.groups[i].expanded;
        this.projectSearchVersion++;
        this.bumpRevision();
        return;
      }
    }
  }

  public async jumpToProjectSearchMatch(item: ProjectSearchMatchItem): Promise<void> {
    await this.navigateToProjectLocation(
      item.relPath,
      Math.max(1, item.line),
      Math.max(0, item.startCol),
      true
    );
    if (this.drawerOpenOverlay) {
      this.drawerOpenOverlay = false;
      this.bumpRevision();
    }
  }

  // ---- M4 Background Semantic Indexer, Symbol Search (#3) & Semantic Navigation ----

  private cancelAndResetSemanticState(): void {
    if (this.indexStatus.state === 'INDEXING' && this.indexStatus.activeTaskId.length > 0) {
      NativeFacade.cancelBackgroundTask(this.indexStatus.activeTaskId);
    }
    this.indexStatus = createIdleProjectIndexStatus('');
    this.indexStatusVersion++;
    this.symbolSearch = createEmptySymbolSearchState();
    this.symbolSearchVersion++;
    this.referencesPanel = createEmptyReferencesPanelState();
    this.referencesVersion++;
    this.candidatePicker = createEmptyCandidatePickerState();
    this.lastIndexProgressBumpMs = 0;
  }

  public async triggerProjectSemanticIndex(forceRebuild: boolean): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.filesDir.length === 0
    ) {
      return;
    }

    if (this.indexStatus.state === 'INDEXING' && this.indexStatus.activeTaskId.length > 0) {
      NativeFacade.cancelBackgroundTask(this.indexStatus.activeTaskId);
    }

    const targetProjectId: string = this.activeProject.projectId;
    const targetRootPath: string = this.activeProject.rootFsPath;
    const taskId: string = `semidx_${Date.now()}_${Math.floor(Math.random() * 1000)}`;

    this.indexStatus = {
      ok: true,
      projectId: targetProjectId,
      state: 'INDEXING',
      percent: 0,
      indexedFiles: 0,
      totalFiles: 0,
      totalSymbols: 0,
      activeTaskId: taskId
    };
    this.indexStatusVersion++;
    this.lastIndexProgressBumpMs = 0;
    this.bumpRevision();

    const res: SemanticIndexTaskResult = await NativeFacade.startProjectSemanticIndex(
      taskId,
      targetProjectId,
      targetRootPath,
      this.filesDir,
      forceRebuild
    );

    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.activeProject.projectId !== targetProjectId ||
      this.indexStatus.activeTaskId !== taskId
    ) {
      return;
    }

    if (res.cancelled) {
      this.indexStatus = createIdleProjectIndexStatus(targetProjectId);
      this.indexStatusVersion++;
      this.bumpRevision();
      return;
    }

    const status: ProjectIndexStatusModel = NativeFacade.getProjectIndexStatus(
      targetProjectId,
      this.filesDir
    );
    this.indexStatus = {
      ok: status.ok || res.ok,
      projectId: targetProjectId,
      state: 'READY',
      percent: 100,
      indexedFiles: status.ok && status.indexedFiles > 0 ? status.indexedFiles : res.indexedFiles,
      totalFiles: status.ok && status.totalFiles > 0 ? status.totalFiles : res.totalFiles,
      totalSymbols: status.ok && status.totalSymbols > 0 ? status.totalSymbols : res.totalSymbols,
      activeTaskId: ''
    };
    this.indexStatusVersion++;
    this.refreshSandboxStats();
    if (this.symbolSearch.query.trim().length > 0) {
      await this.runSymbolSearch();
    }
  }

  public async rebuildActiveProjectIndex(): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null) {
      return;
    }
    await this.triggerProjectSemanticIndex(true);
  }

  public updateSymbolSearchQuery(q: string): void {
    this.symbolSearch.query = q;
    if (q.trim().length === 0) {
      this.symbolSearch.loading = false;
      this.symbolSearch.hasSearched = false;
      this.symbolSearch.totalMatches = 0;
      this.symbolSearch.items = [];
      this.symbolSearchVersion++;
      this.bumpRevision();
      return;
    }
    this.symbolSearchVersion++;
    this.bumpRevision();
    void this.runSymbolSearch();
  }

  public toggleSymbolSearchCaseSensitive(): void {
    this.symbolSearch.caseSensitive = !this.symbolSearch.caseSensitive;
    this.symbolSearchVersion++;
    this.bumpRevision();
    if (this.symbolSearch.query.trim().length > 0) {
      void this.runSymbolSearch();
    }
  }

  public async runSymbolSearch(): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.filesDir.length === 0
    ) {
      return;
    }
    const targetProjectId: string = this.activeProject.projectId;
    const targetQuery: string = this.symbolSearch.query;
    const targetCase: boolean = this.symbolSearch.caseSensitive;
    if (targetQuery.trim().length === 0) {
      this.symbolSearch.loading = false;
      this.symbolSearch.hasSearched = false;
      this.symbolSearch.totalMatches = 0;
      this.symbolSearch.items = [];
      this.symbolSearchVersion++;
      this.bumpRevision();
      return;
    }

    this.symbolSearch.loading = true;
    this.symbolSearchVersion++;
    this.bumpRevision();

    const res: SymbolSearchResultModel = await NativeFacade.searchProjectSymbols(
      targetProjectId,
      this.filesDir,
      targetQuery,
      targetCase,
      200
    );

    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.activeProject.projectId !== targetProjectId ||
      this.symbolSearch.query !== targetQuery ||
      this.symbolSearch.caseSensitive !== targetCase
    ) {
      return;
    }

    this.symbolSearch.loading = false;
    this.symbolSearch.hasSearched = true;
    this.symbolSearch.totalMatches = res.totalMatches;
    this.symbolSearch.items = res.items;
    this.symbolSearchVersion++;
    this.bumpRevision();
  }

  public async jumpToSymbolSearchItem(item: SymbolSearchItemModel): Promise<void> {
    await this.navigateToProjectLocation(
      item.relPath,
      Math.max(1, item.line),
      Math.max(0, item.startCol),
      true
    );
    if (this.drawerOpenOverlay) {
      this.drawerOpenOverlay = false;
      this.bumpRevision();
    }
  }

  private async executeSemanticNavigation(
    action: 'DEFINITION' | 'IMPLEMENTATION' | 'REFERENCES',
    line1Based: number,
    col0Based: number,
    tokenHint: string,
    paneId?: number
  ): Promise<void> {
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    const doc: DocumentMetaModel | null = this.getActiveDocumentMetaForPane(targetPane);
    if (this.mode === 'SINGLE_FILE_MODAL') {
      this.showToast('外部单文件独立阅读模式不构建跨文件语义索引', false);
      return;
    }
    if (this.isDocumentDataFormatForPane(targetPane)) {
      this.showToast('数据格式不适用符号定义与引用导航', false);
      return;
    }
    if (doc !== null && (doc.tier === 'TIER2_LARGE_LITE' || doc.hasEncodingWarning)) {
      this.showToast('当前文件处于精简阅读或非标准编码模式，已跳过语义索引', false);
      return;
    }
    const targetRelPath: string = this.getActiveTabRelPathForPane(targetPane);
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      targetRelPath.length === 0 ||
      this.filesDir.length === 0
    ) {
      return;
    }

    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const safeLine: number = Math.max(1, line1Based);
    const safeCol: number = Math.max(0, col0Based);

    let resp: SemanticNavResponseModel;
    if (action === 'DEFINITION') {
      resp = await NativeFacade.querySemanticDefinition(
        projectId,
        rootPath,
        this.filesDir,
        targetRelPath,
        safeLine,
        safeCol
      );
    } else if (action === 'IMPLEMENTATION') {
      resp = await NativeFacade.querySemanticImplementation(
        projectId,
        rootPath,
        this.filesDir,
        targetRelPath,
        safeLine,
        safeCol
      );
    } else {
      resp = await NativeFacade.querySemanticReferences(
        projectId,
        rootPath,
        this.filesDir,
        targetRelPath,
        safeLine,
        safeCol
      );
    }

    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.activeProject.projectId !== projectId
    ) {
      return;
    }

    if (action === 'REFERENCES' && resp.status === 'OK_REFERENCES_LIST') {
      this.candidatePicker = createEmptyCandidatePickerState();
      this.referencesPanel = {
        visible: true,
        symbolName: resp.symbolName.length > 0 ? resp.symbolName : tokenHint,
        activeIndex: resp.locations.length > 0 ? 0 : -1,
        locations: resp.locations
      };
      this.referencesVersion++;
      this.bumpRevision();
      return;
    }

    if (resp.status === 'OK_SINGLE_TARGET' && resp.locations.length > 0) {
      const loc: SemanticLocationModel = resp.locations[0];
      await this.navigateToProjectLocation(
        loc.relPath,
        Math.max(1, loc.line),
        Math.max(0, loc.startCol),
        true
      );
      return;
    }

    if (resp.status === 'OK_MULTIPLE_CANDIDATES' && resp.locations.length > 0) {
      this.candidatePicker = {
        visible: true,
        actionTitle: action === 'IMPLEMENTATION' ? '跳转到实现' : '跳转到定义',
        symbolName: resp.symbolName.length > 0 ? resp.symbolName : tokenHint,
        locations: resp.locations
      };
      this.bumpRevision();
      return;
    }

    const reason: string = resp.userHintMessage.length > 0
      ? resp.userHintMessage
      : '无法在静态分析阶段确证该符号目标';
    this.showToast(reason, false);
  }

  public async selectCandidateLocation(loc: SemanticLocationModel): Promise<void> {
    this.candidatePicker = createEmptyCandidatePickerState();
    await this.navigateToProjectLocation(
      loc.relPath,
      Math.max(1, loc.line),
      Math.max(0, loc.startCol),
      true
    );
  }

  public closeCandidatePicker(): void {
    if (this.candidatePicker.visible) {
      this.candidatePicker = createEmptyCandidatePickerState();
      this.bumpRevision();
    }
  }

  public async selectReferenceLocation(idx: number): Promise<void> {
    if (idx < 0 || idx >= this.referencesPanel.locations.length) {
      return;
    }
    this.referencesPanel.activeIndex = idx;
    this.referencesVersion++;
    const loc: SemanticLocationModel = this.referencesPanel.locations[idx];
    await this.navigateToProjectLocation(
      loc.relPath,
      Math.max(1, loc.line),
      Math.max(0, loc.startCol),
      true
    );
  }

  public closeReferencesPanel(): void {
    if (this.referencesPanel.visible) {
      this.referencesPanel = createEmptyReferencesPanelState();
      this.referencesVersion++;
      this.bumpRevision();
    }
  }

  // ---- Phase 1: Pure-Offline Read-Only Git (Tier 1 + Tier 2) ----

  private resetGitBlobAndBlameViewers(): void {
    this.gitBlobSeq++;
    this.gitBlameSeq++;
    this.gitBlobViewer = createEmptyGitBlobViewerState();
    this.gitBlobViewerVersion++;
    this.gitBlameViewer = createEmptyGitBlameViewerState();
    this.gitBlameViewerVersion++;
  }

  private hideGitDiffViewerSilent(): void {
    if (this.gitDiffViewer.visible || this.gitDiffViewer.loading) {
      this.gitDiffSeq++;
      this.gitDiffViewer.visible = false;
      this.gitDiffViewer.loading = false;
      this.gitDiffViewerVersion++;
    }
  }

  private hideGitBlobViewerSilent(): void {
    if (this.gitBlobViewer.visible || this.gitBlobViewer.loading) {
      this.gitBlobSeq++;
      this.gitBlobViewer.visible = false;
      this.gitBlobViewer.loading = false;
      this.gitBlobViewerVersion++;
    }
  }

  private hideGitBlameViewerSilent(): void {
    if (this.gitBlameViewer.visible || this.gitBlameViewer.loading) {
      this.gitBlameSeq++;
      this.gitBlameViewer.visible = false;
      this.gitBlameViewer.loading = false;
      this.gitBlameViewerVersion++;
    }
  }

  private resetGitState(): void {
    this.gitRequestSeq++;
    this.gitCommitsSeq++;
    this.gitCommitDetailSeq++;
    this.gitCompareSeq++;
    this.gitDiffSeq++;
    this.gitGutterSeqByPane[0]++;
    this.gitGutterSeqByPane[1]++;
    this.workingDirtyPaths.clear();
    this.gitPanel = createEmptyGitPanelState();
    this.gitPanelVersion++;
    this.gitDiffViewer = createEmptyGitDiffViewerState();
    this.gitDiffViewerVersion++;
    this.resetGitBlobAndBlameViewers();
  }

  private isGitContextValid(projectId: string, seq: number): boolean {
    return (
      this.mode === 'PROJECT_ACTIVE' &&
      this.activeProject !== null &&
      this.activeProject.projectId === projectId &&
      this.gitRequestSeq === seq
    );
  }

  private onActiveTabChangedForGit(relPath: string, paneId?: number): void {
    if (paneId !== undefined) {
      void this.syncPaneGitGutterMarkers(paneId);
    } else {
      void this.syncActiveTabGitGutterMarkers();
    }
    const targetPane: number = paneId !== undefined
      ? this.normalizePaneId(paneId)
      : this.getEffectiveActivePaneId();
    if (
      relPath.length > 0 &&
      targetPane === this.getEffectiveActivePaneId() &&
      this.gitPanel.filterCurrentFileOnly &&
      this.gitPanel.repo.isGitRepo &&
      this.gitPanel.filterRelPath !== relPath
    ) {
      this.gitPanel.filterRelPath = relPath;
      this.gitPanel.selectedCommitOid = '';
      this.gitPanel.commitDetail = null;
      this.gitPanel.commitDetailLoading = false;
      this.gitCommitDetailSeq++;
      this.gitPanelVersion++;
      this.bumpRevision();
      void this.loadGitCommitsInternal(0, false);
    }
  }

  private rebuildWorkingDirtyPaths(workingStatus: GitWorkingTreeStatusModel): void {
    this.workingDirtyPaths.clear();
    if (!workingStatus.ok) {
      return;
    }
    for (let i = 0; i < workingStatus.entries.length; i++) {
      const entry: GitWorkingStatusEntryModel = workingStatus.entries[i];
      if (entry.path.length > 0) {
        this.workingDirtyPaths.add(entry.path);
      }
    }
  }

  public async refreshGitStateForActiveProject(): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null) {
      return;
    }
    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const seq: number = ++this.gitRequestSeq;
    const runtimeAvailable: boolean = NativeFacade.gitIsRuntimeAvailable();

    this.gitPanel.loadingRepo = true;
    this.gitPanel.runtimeAvailable = runtimeAvailable;
    this.gitPanel.errorBanner = '';
    this.gitPanelVersion++;
    this.bumpRevision();

    const repo: GitRepoOverviewModel = await NativeFacade.gitInspectRepo(rootPath);
    if (!this.isGitContextValid(projectId, seq)) {
      return;
    }

    this.gitPanel.loadingRepo = false;
    this.gitPanel.runtimeAvailable = runtimeAvailable && repo.available;
    this.gitPanel.repo = repo;

    if (!repo.ok || !repo.isGitRepo) {
      this.workingDirtyPaths.clear();
      this.gitPanel.commits = [];
      this.gitPanel.commitsHasMore = false;
      this.gitPanel.commitsLoading = false;
      this.gitPanel.selectedCommitOid = '';
      this.gitPanel.commitDetail = null;
      this.gitPanel.commitDetailLoading = false;
      this.gitPanel.statusLoading = false;
      this.gitPanel.workingStatus = createEmptyGitWorkingTreeStatus();
      this.gitPanel.compareLoading = false;
      this.gitPanel.compareSummary = null;
      this.gitPanel.errorBanner = (!repo.ok && repo.errorMessage.length > 0)
        ? repo.errorMessage
        : '';
      this.gitPanelVersion++;
      this.bumpRevision();
      void this.syncActiveTabGitGutterMarkers();
      return;
    }

    if (this.gitPanel.selectedRef.length === 0) {
      if (repo.headBranch.length > 0) {
        this.gitPanel.selectedRef = repo.headBranch;
      } else if (repo.headOid.length > 0) {
        this.gitPanel.selectedRef = repo.headOid;
      } else if (!repo.isUnborn) {
        this.gitPanel.selectedRef = 'HEAD';
      }
    }

    if (this.gitPanel.filterCurrentFileOnly) {
      this.gitPanel.filterRelPath = this.getFocusedActiveTabRelPath();
    }

    if (
      this.gitPanel.compareBaseRef.length === 0 ||
      this.gitPanel.compareTargetRef.length === 0
    ) {
      const headRefLabel: string = repo.headBranch.length > 0 ? repo.headBranch : 'HEAD';
      let otherBranchName: string = '';
      for (let i = 0; i < repo.branches.length; i++) {
        const b: GitBranchItemModel = repo.branches[i];
        if (!b.isHead && b.name.length > 0 && b.name !== headRefLabel) {
          otherBranchName = b.name;
          break;
        }
      }
      if (otherBranchName.length > 0) {
        this.gitPanel.compareBaseRef = otherBranchName;
        this.gitPanel.compareTargetRef = headRefLabel;
      } else if (!repo.isUnborn) {
        this.gitPanel.compareBaseRef = 'HEAD~1';
        this.gitPanel.compareTargetRef = headRefLabel;
      }
    }

    const targetRef: string = this.gitPanel.selectedRef;
    const targetFilterPath: string = this.gitPanel.filterCurrentFileOnly
      ? this.gitPanel.filterRelPath
      : '';
    const commitsSeq: number = ++this.gitCommitsSeq;

    this.gitPanel.statusLoading = !repo.isBare;
    this.gitPanel.commitsLoading = !repo.isUnborn;
    this.gitPanelVersion++;
    this.bumpRevision();

    // Launch working-tree status and initial commit page concurrently
    const statusPromise: Promise<GitWorkingTreeStatusModel> = repo.isBare
      ? Promise.resolve(createEmptyGitWorkingTreeStatus())
      : NativeFacade.gitWorkingTreeStatus(rootPath, 2000);
    const emptyCommitsRes: GitCommitListResultModel = {
      ok: true,
      hasMore: false,
      commits: [],
      errorMessage: ''
    };
    const commitsPromise: Promise<GitCommitListResultModel> = repo.isUnborn
      ? Promise.resolve(emptyCommitsRes)
      : NativeFacade.gitListCommits(rootPath, targetRef, targetFilterPath, 0, 50);

    const workingStatus: GitWorkingTreeStatusModel = await statusPromise;
    const commitRes: GitCommitListResultModel = await commitsPromise;

    if (!this.isGitContextValid(projectId, seq)) {
      return;
    }

    this.gitPanel.statusLoading = false;
    this.gitPanel.workingStatus = workingStatus;
    this.rebuildWorkingDirtyPaths(workingStatus);

    if (this.gitCommitsSeq === commitsSeq) {
      this.gitPanel.commitsLoading = false;
      if (commitRes.ok) {
        this.gitPanel.commits = commitRes.commits;
        this.gitPanel.commitsHasMore = commitRes.hasMore;
        if (this.gitPanel.compareBaseRef.length === 0 && commitRes.commits.length >= 2) {
          this.gitPanel.compareBaseRef = commitRes.commits[1].shortOid;
          this.gitPanel.compareTargetRef = commitRes.commits[0].shortOid;
        }
      } else if (commitRes.errorMessage.length > 0) {
        this.gitPanel.errorBanner = commitRes.errorMessage;
      }
    }

    if (
      !workingStatus.ok &&
      workingStatus.errorMessage.length > 0 &&
      this.gitPanel.errorBanner.length === 0
    ) {
      this.gitPanel.errorBanner = workingStatus.errorMessage;
    }

    this.gitPanelVersion++;
    this.bumpRevision();
    void this.syncActiveTabGitGutterMarkers();
  }

  public async refreshGitWorkingStatusAndGutter(): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      !this.gitPanel.repo.isGitRepo ||
      this.gitPanel.repo.isBare
    ) {
      void this.syncActiveTabGitGutterMarkers();
      return;
    }
    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const seq: number = this.gitRequestSeq;

    this.gitPanel.statusLoading = true;
    this.gitPanelVersion++;
    this.bumpRevision();

    const workingStatus: GitWorkingTreeStatusModel = await NativeFacade.gitWorkingTreeStatus(
      rootPath,
      2000
    );
    if (!this.isGitContextValid(projectId, seq)) {
      return;
    }

    this.gitPanel.statusLoading = false;
    this.gitPanel.workingStatus = workingStatus;
    this.rebuildWorkingDirtyPaths(workingStatus);
    this.gitPanelVersion++;
    this.bumpRevision();
    void this.syncActiveTabGitGutterMarkers();
  }

  public setGitSidebarSubTab(tab: GitSidebarSubTab): void {
    if (this.gitPanel.activeSubTab === tab) {
      return;
    }
    this.gitPanel.activeSubTab = tab;
    this.gitPanelVersion++;
    this.bumpRevision();
  }

  public async selectGitViewingRef(refName: string): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      !this.gitPanel.repo.isGitRepo
    ) {
      return;
    }
    this.gitPanel.selectedRef = refName;
    this.gitPanel.selectedCommitOid = '';
    this.gitPanel.commitDetail = null;
    this.gitPanel.commitDetailLoading = false;
    this.gitCommitDetailSeq++;
    this.gitPanel.errorBanner = '';
    this.gitPanelVersion++;
    this.bumpRevision();
    await this.loadGitCommitsInternal(0, false);
  }

  public async toggleGitHistoryCurrentFileFilter(): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      !this.gitPanel.repo.isGitRepo
    ) {
      return;
    }
    if (!this.gitPanel.filterCurrentFileOnly) {
      const focusedPath: string = this.getFocusedActiveTabRelPath();
      if (focusedPath.length === 0) {
        this.showToast('当前未打开任何文件，无法按当前文件筛选提交历史', false);
        return;
      }
      this.gitPanel.filterCurrentFileOnly = true;
      this.gitPanel.filterRelPath = focusedPath;
    } else {
      this.gitPanel.filterCurrentFileOnly = false;
      this.gitPanel.filterRelPath = '';
    }
    this.gitPanel.selectedCommitOid = '';
    this.gitPanel.commitDetail = null;
    this.gitPanel.commitDetailLoading = false;
    this.gitCommitDetailSeq++;
    this.gitPanelVersion++;
    this.bumpRevision();
    await this.loadGitCommitsInternal(0, false);
  }

  public async loadMoreGitCommits(): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      !this.gitPanel.repo.isGitRepo
    ) {
      return;
    }
    if (this.gitPanel.commitsLoading || !this.gitPanel.commitsHasMore) {
      return;
    }
    await this.loadGitCommitsInternal(this.gitPanel.commits.length, true);
  }

  private async loadGitCommitsInternal(skip: number, append: boolean): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      !this.gitPanel.repo.isGitRepo
    ) {
      return;
    }
    if (this.gitPanel.repo.isUnborn) {
      this.gitPanel.commits = [];
      this.gitPanel.commitsHasMore = false;
      this.gitPanel.commitsLoading = false;
      this.gitPanelVersion++;
      this.bumpRevision();
      return;
    }

    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const seq: number = this.gitRequestSeq;
    const commitsSeq: number = ++this.gitCommitsSeq;
    const targetRef: string = this.gitPanel.selectedRef;
    const filterPath: string = this.gitPanel.filterCurrentFileOnly
      ? this.gitPanel.filterRelPath
      : '';

    this.gitPanel.commitsLoading = true;
    if (!append) {
      this.gitPanel.commits = [];
      this.gitPanel.commitsHasMore = false;
    }
    this.gitPanelVersion++;
    this.bumpRevision();

    const res: GitCommitListResultModel = await NativeFacade.gitListCommits(
      rootPath,
      targetRef,
      filterPath,
      skip,
      50
    );
    if (!this.isGitContextValid(projectId, seq) || this.gitCommitsSeq !== commitsSeq) {
      return;
    }

    this.gitPanel.commitsLoading = false;
    if (res.ok) {
      if (append) {
        const merged: Array<GitCommitSummaryModel> = this.gitPanel.commits.slice();
        for (let i = 0; i < res.commits.length; i++) {
          merged.push(res.commits[i]);
        }
        this.gitPanel.commits = merged;
      } else {
        this.gitPanel.commits = res.commits;
      }
      this.gitPanel.commitsHasMore = res.hasMore;
      this.gitPanel.errorBanner = '';
    } else {
      this.gitPanel.errorBanner = res.errorMessage.length > 0
        ? res.errorMessage
        : '无法加载提交历史';
    }
    this.gitPanelVersion++;
    this.bumpRevision();
  }

  public async selectGitCommit(commitOid: string): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      !this.gitPanel.repo.isGitRepo ||
      commitOid.length === 0
    ) {
      return;
    }
    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const seq: number = this.gitRequestSeq;
    const detailSeq: number = ++this.gitCommitDetailSeq;

    this.gitPanel.selectedCommitOid = commitOid;
    this.gitPanel.commitDetailLoading = true;
    this.gitPanel.commitDetail = null;
    this.gitPanelVersion++;
    this.bumpRevision();

    const detail: GitCommitDetailModel = await NativeFacade.gitGetCommitDetail(rootPath, commitOid);
    if (!this.isGitContextValid(projectId, seq) || this.gitCommitDetailSeq !== detailSeq) {
      return;
    }

    this.gitPanel.commitDetailLoading = false;
    this.gitPanel.commitDetail = detail;
    if (!detail.ok && detail.errorMessage.length > 0) {
      this.showToast(detail.errorMessage, true);
    }
    this.gitPanelVersion++;
    this.bumpRevision();
  }

  public clearSelectedGitCommit(): void {
    this.gitCommitDetailSeq++;
    this.gitPanel.selectedCommitOid = '';
    this.gitPanel.commitDetail = null;
    this.gitPanel.commitDetailLoading = false;
    this.gitPanelVersion++;
    this.bumpRevision();
  }

  public setGitCompareRefs(baseRef: string, targetRef: string): void {
    this.gitPanel.compareBaseRef = baseRef;
    this.gitPanel.compareTargetRef = targetRef;
    this.gitPanelVersion++;
    this.bumpRevision();
  }

  public swapGitCompareRefs(): void {
    const prevBase: string = this.gitPanel.compareBaseRef;
    this.gitPanel.compareBaseRef = this.gitPanel.compareTargetRef;
    this.gitPanel.compareTargetRef = prevBase;
    this.gitPanelVersion++;
    this.bumpRevision();
    if (
      this.gitPanel.compareBaseRef.trim().length > 0 &&
      this.gitPanel.compareTargetRef.trim().length > 0 &&
      this.gitPanel.compareSummary !== null
    ) {
      void this.runGitRefCompare();
    }
  }

  public async runGitRefCompare(): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      !this.gitPanel.repo.isGitRepo
    ) {
      return;
    }
    const baseRef: string = this.gitPanel.compareBaseRef.trim();
    const targetRef: string = this.gitPanel.compareTargetRef.trim();
    if (baseRef.length === 0 || targetRef.length === 0) {
      this.showToast('请输入或选择要对比的基准引用与目标引用', false);
      return;
    }

    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const seq: number = this.gitRequestSeq;
    const compareSeq: number = ++this.gitCompareSeq;

    this.gitPanel.compareLoading = true;
    this.gitPanel.errorBanner = '';
    this.gitPanelVersion++;
    this.bumpRevision();

    const summary: GitRefCompareSummaryModel = await NativeFacade.gitDiffRefsSummary(
      rootPath,
      baseRef,
      targetRef
    );
    if (!this.isGitContextValid(projectId, seq) || this.gitCompareSeq !== compareSeq) {
      return;
    }

    this.gitPanel.compareLoading = false;
    this.gitPanel.compareSummary = summary;
    if (!summary.ok && summary.errorMessage.length > 0) {
      this.showToast(summary.errorMessage, true);
    }
    this.gitPanelVersion++;
    this.bumpRevision();
  }

  public async openWorkingFileDiff(relPath: string): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null || relPath.length === 0) {
      return;
    }
    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const seq: number = this.gitRequestSeq;
    const diffSeq: number = ++this.gitDiffSeq;
    const contextLines: number = this.gitDiffViewer.contextLines >= 0
      ? this.gitDiffViewer.contextLines
      : 3;

    this.drawerOpenOverlay = false;
    this.dismissTransientOverlays();
    this.hideGitBlobViewerSilent();
    this.hideGitBlameViewerSilent();
    this.gitDiffViewer = {
      visible: true,
      loading: true,
      sourceKind: 'WORKING',
      title: extractBaseName(relPath),
      subtitle: `工作区变更 · ${relPath}`,
      relPath: relPath,
      commitOid: '',
      baseRef: 'HEAD',
      targetRef: '工作区',
      contextLines: contextLines,
      diff: null,
      activeHunkIndex: 0
    };
    this.gitDiffViewerVersion++;
    this.bumpRevision();

    const diff: GitFileDiffModel = await NativeFacade.gitDiffWorkingFile(
      rootPath,
      relPath,
      contextLines
    );
    if (!this.isGitContextValid(projectId, seq) || this.gitDiffSeq !== diffSeq) {
      return;
    }

    this.gitDiffViewer.loading = false;
    this.gitDiffViewer.diff = diff;
    this.gitDiffViewer.activeHunkIndex = 0;
    this.gitDiffViewerVersion++;

    if (diff.ok) {
      const docKey: string = this.getDocKeyForProjectTab(projectId, relPath);
      if (this.activeTabRelPath === relPath) {
        NativeFacade.setViewportGitGutterMarkers(docKey, diff.gutterMarkers, 0);
      }
      if (this.splitLayout.enabled && this.secondaryActiveTabRelPath === relPath) {
        NativeFacade.setViewportGitGutterMarkers(docKey, diff.gutterMarkers, 1);
      }
    }
    this.bumpRevision();
  }

  public async openCommitFileDiff(commitOid: string, relPath: string): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      commitOid.length === 0 ||
      relPath.length === 0
    ) {
      return;
    }
    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const seq: number = this.gitRequestSeq;
    const diffSeq: number = ++this.gitDiffSeq;
    const contextLines: number = this.gitDiffViewer.contextLines >= 0
      ? this.gitDiffViewer.contextLines
      : 3;
    const shortOid: string = commitOid.length > 7 ? commitOid.substring(0, 7) : commitOid;

    this.drawerOpenOverlay = false;
    this.dismissTransientOverlays();
    this.hideGitBlobViewerSilent();
    this.hideGitBlameViewerSilent();
    this.gitDiffViewer = {
      visible: true,
      loading: true,
      sourceKind: 'COMMIT',
      title: extractBaseName(relPath),
      subtitle: `提交 ${shortOid} · ${relPath}`,
      relPath: relPath,
      commitOid: commitOid,
      baseRef: '',
      targetRef: shortOid,
      contextLines: contextLines,
      diff: null,
      activeHunkIndex: 0
    };
    this.gitDiffViewerVersion++;
    this.bumpRevision();

    const diff: GitFileDiffModel = await NativeFacade.gitDiffCommitFile(
      rootPath,
      commitOid,
      relPath,
      contextLines
    );
    if (!this.isGitContextValid(projectId, seq) || this.gitDiffSeq !== diffSeq) {
      return;
    }

    this.gitDiffViewer.loading = false;
    this.gitDiffViewer.diff = diff;
    this.gitDiffViewer.activeHunkIndex = 0;
    this.gitDiffViewerVersion++;
    this.bumpRevision();
  }

  public async openRefCompareFileDiff(relPath: string): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null || relPath.length === 0) {
      return;
    }
    const baseRef: string = this.gitPanel.compareBaseRef.trim();
    const targetRef: string = this.gitPanel.compareTargetRef.trim();
    if (baseRef.length === 0 || targetRef.length === 0) {
      return;
    }
    const contextLines: number = this.gitDiffViewer.contextLines >= 0
      ? this.gitDiffViewer.contextLines
      : 3;
    await this.loadRefCompareFileDiffInternal(baseRef, targetRef, relPath, contextLines);
  }

  private async loadRefCompareFileDiffInternal(
    baseRef: string,
    targetRef: string,
    relPath: string,
    contextLines: number
  ): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      baseRef.length === 0 ||
      targetRef.length === 0 ||
      relPath.length === 0
    ) {
      return;
    }
    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const seq: number = this.gitRequestSeq;
    const diffSeq: number = ++this.gitDiffSeq;

    this.drawerOpenOverlay = false;
    this.dismissTransientOverlays();
    this.hideGitBlobViewerSilent();
    this.hideGitBlameViewerSilent();
    this.gitDiffViewer = {
      visible: true,
      loading: true,
      sourceKind: 'REF_COMPARE',
      title: extractBaseName(relPath),
      subtitle: `${baseRef} .. ${targetRef} · ${relPath}`,
      relPath: relPath,
      commitOid: '',
      baseRef: baseRef,
      targetRef: targetRef,
      contextLines: contextLines,
      diff: null,
      activeHunkIndex: 0
    };
    this.gitDiffViewerVersion++;
    this.bumpRevision();

    const diff: GitFileDiffModel = await NativeFacade.gitDiffRefsFile(
      rootPath,
      baseRef,
      targetRef,
      relPath,
      contextLines
    );
    if (!this.isGitContextValid(projectId, seq) || this.gitDiffSeq !== diffSeq) {
      return;
    }

    this.gitDiffViewer.loading = false;
    this.gitDiffViewer.diff = diff;
    this.gitDiffViewer.activeHunkIndex = 0;
    this.gitDiffViewerVersion++;
    this.bumpRevision();
  }

  public async changeGitDiffContextLines(contextLines: number): Promise<void> {
    const clamped: number = Math.max(0, Math.min(10000, Math.round(contextLines)));
    this.gitDiffViewer.contextLines = clamped;
    this.gitDiffViewerVersion++;
    if (!this.gitDiffViewer.visible) {
      this.bumpRevision();
      return;
    }
    const sourceKind: GitDiffSourceKind = this.gitDiffViewer.sourceKind;
    const relPath: string = this.gitDiffViewer.relPath;
    const commitOid: string = this.gitDiffViewer.commitOid;
    const baseRef: string = this.gitDiffViewer.baseRef;
    const targetRef: string = this.gitDiffViewer.targetRef;
    if (sourceKind === 'WORKING') {
      await this.openWorkingFileDiff(relPath);
    } else if (sourceKind === 'COMMIT') {
      await this.openCommitFileDiff(commitOid, relPath);
    } else {
      await this.loadRefCompareFileDiffInternal(baseRef, targetRef, relPath, clamped);
    }
  }

  public stepGitDiffHunk(delta: number): void {
    if (!this.gitDiffViewer.visible || this.gitDiffViewer.diff === null) {
      return;
    }
    const hunkCount: number = this.gitDiffViewer.diff.hunks.length;
    if (hunkCount <= 0) {
      return;
    }
    const nextIdx: number = Math.max(
      0,
      Math.min(hunkCount - 1, this.gitDiffViewer.activeHunkIndex + delta)
    );
    if (nextIdx !== this.gitDiffViewer.activeHunkIndex) {
      this.gitDiffViewer.activeHunkIndex = nextIdx;
      this.gitDiffViewerVersion++;
      this.bumpRevision();
    }
  }

  public closeGitDiffViewer(): void {
    if (this.gitDiffViewer.visible) {
      this.gitDiffSeq++;
      this.gitDiffViewer.visible = false;
      this.gitDiffViewer.loading = false;
      this.gitDiffViewerVersion++;
      this.bumpRevision();
    }
  }

  public async openFileFromGitPath(relPath: string): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null || relPath.length === 0) {
      return;
    }
    this.closeGitDiffViewer();
    this.drawerOpenOverlay = false;
    const stat: FileStatResult = NativeFacade.statFileReadOnly(
      this.activeProject.rootFsPath,
      relPath
    );
    if (stat.exists && !stat.isDir) {
      await this.openOrFocusTab(relPath);
      return;
    }
    this.bumpRevision();
    this.showToast('该文件在当前工作区中不存在（可能已被删除或重命名）', false);
  }

  public async syncPaneGitGutterMarkers(paneId: number): Promise<void> {
    const p: number = paneId === 1 ? 1 : 0;
    if (p === 1 && !this.splitLayout.enabled) {
      return;
    }
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null) {
      return;
    }
    const relPath: string = this.getActiveTabRelPathForPane(p);
    if (relPath.length === 0) {
      return;
    }
    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const docKey: string = this.getDocKeyForProjectTab(projectId, relPath);
    const seq: number = this.gitRequestSeq;
    const gutterSeq: number = ++this.gitGutterSeqByPane[p];

    if (
      !this.gitPanel.repo.isGitRepo ||
      this.gitPanel.repo.isBare ||
      !this.workingDirtyPaths.has(relPath)
    ) {
      NativeFacade.setViewportGitGutterMarkers(docKey, [], p);
      return;
    }

    const diff: GitFileDiffModel = await NativeFacade.gitDiffWorkingFile(rootPath, relPath, 3);
    if (
      !this.isGitContextValid(projectId, seq) ||
      this.gitGutterSeqByPane[p] !== gutterSeq ||
      this.getActiveTabRelPathForPane(p) !== relPath
    ) {
      return;
    }
    if (diff.ok) {
      NativeFacade.setViewportGitGutterMarkers(docKey, diff.gutterMarkers, p);
    } else {
      NativeFacade.setViewportGitGutterMarkers(docKey, [], p);
    }
  }

  public async syncActiveTabGitGutterMarkers(): Promise<void> {
    await this.syncPaneGitGutterMarkers(0);
    if (this.mode === 'PROJECT_ACTIVE' && this.splitLayout.enabled) {
      await this.syncPaneGitGutterMarkers(1);
    }
  }

  // ---- Phase 2 Git (Tier 3): Historical Read-Only Blob Snapshot & Line-Level Blame ----

  public async openGitBlobSnapshot(
    commitOid: string,
    relPath: string,
    commitSummary: string = '',
    focusLine: number = 1
  ): Promise<void> {
    const trimmedOid: string = commitOid.trim();
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      trimmedOid.length === 0 ||
      relPath.length === 0
    ) {
      return;
    }

    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const blobSeq: number = ++this.gitBlobSeq;
    const shortOid: string =
      trimmedOid.length > 7 && trimmedOid.indexOf('/') < 0 && trimmedOid !== 'HEAD'
        ? trimmedOid.substring(0, 7)
        : trimmedOid;

    this.drawerOpenOverlay = false;
    this.dismissTransientOverlays();
    this.hideGitDiffViewerSilent();
    this.hideGitBlameViewerSilent();

    this.gitBlobViewer = {
      visible: true,
      loading: true,
      commitOid: trimmedOid,
      shortOid: shortOid,
      commitSummary: commitSummary,
      relPath: relPath,
      snapshot: null,
      focusLine: Math.max(1, Math.floor(focusLine))
    };
    this.gitBlobViewerVersion++;
    this.bumpRevision();

    const snapshot: GitBlobSnapshotModel = await NativeFacade.gitReadBlobAtCommit(
      rootPath,
      trimmedOid,
      relPath,
      10 * 1024 * 1024
    );
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.activeProject.projectId !== projectId ||
      this.gitBlobSeq !== blobSeq
    ) {
      return;
    }

    this.gitBlobViewer.snapshot = snapshot;
    this.gitBlobViewer.loading = false;
    this.gitBlobViewerVersion++;
    this.bumpRevision();
  }

  public closeGitBlobViewer(): void {
    if (this.gitBlobViewer.visible || this.gitBlobViewer.loading) {
      this.gitBlobSeq++;
      this.gitBlobViewer.visible = false;
      this.gitBlobViewer.loading = false;
      this.gitBlobViewerVersion++;
      this.bumpRevision();
    }
  }

  public copyGitBlobSnapshotText(): void {
    const snap: GitBlobSnapshotModel | null = this.gitBlobViewer.snapshot;
    if (snap === null || !snap.ok || !snap.exists || snap.isBinary || snap.oversize) {
      this.showToast('当前快照无可供复制的文本内容', false);
      return;
    }
    if (snap.contentUtf8.length === 0) {
      this.showToast('该历史快照文件内容为空', false);
      return;
    }
    void this.copyTextToClipboard(snap.contentUtf8, '已复制历史快照全文到剪贴板');
  }

  public async openGitBlameViewer(
    relPath: string,
    revSpec: string = '',
    focusLine: number = 1
  ): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      relPath.length === 0
    ) {
      return;
    }

    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const blameSeq: number = ++this.gitBlameSeq;
    const trimmedRevSpec: string = revSpec.trim();
    const effectiveBlobSpec: string = trimmedRevSpec.length > 0 ? trimmedRevSpec : 'HEAD';
    const initialShortOid: string = trimmedRevSpec.length > 0
      ? (trimmedRevSpec.length > 7 ? trimmedRevSpec.substring(0, 7) : trimmedRevSpec)
      : 'HEAD';

    this.drawerOpenOverlay = false;
    this.dismissTransientOverlays();
    this.hideGitDiffViewerSilent();
    this.hideGitBlobViewerSilent();

    this.gitBlameViewer = {
      visible: true,
      loading: true,
      revSpec: trimmedRevSpec,
      revOid: '',
      revShortOid: initialShortOid,
      relPath: relPath,
      blame: null,
      contentUtf8: '',
      contentOversize: false,
      contentBinary: false,
      selectedCommitOid: '',
      focusLine: Math.max(1, Math.floor(focusLine)),
      errorMessage: ''
    };
    this.gitBlameViewerVersion++;
    this.bumpRevision();

    const blamePromise: Promise<GitBlameFileModel> = NativeFacade.gitBlameFile(
      rootPath,
      trimmedRevSpec,
      relPath,
      2000
    );
    const blobPromise: Promise<GitBlobSnapshotModel> = NativeFacade.gitReadBlobAtCommit(
      rootPath,
      effectiveBlobSpec,
      relPath,
      10 * 1024 * 1024
    );
    const blameRes: GitBlameFileModel = await blamePromise;
    const blobRes: GitBlobSnapshotModel = await blobPromise;

    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.activeProject.projectId !== projectId ||
      this.gitBlameSeq !== blameSeq
    ) {
      return;
    }

    const resolvedRevOid: string =
      blameRes.revOid.length > 0 ? blameRes.revOid : effectiveBlobSpec;
    const resolvedShortOid: string =
      resolvedRevOid.length > 7 && resolvedRevOid !== 'HEAD'
        ? resolvedRevOid.substring(0, 7)
        : resolvedRevOid;
    const resolvedContentUtf8: string =
      blobRes.ok && blobRes.exists && !blobRes.isBinary && !blobRes.oversize
        ? blobRes.contentUtf8
        : '';
    const resolvedErrorMessage: string = !blameRes.ok
      ? (blameRes.errorMessage.length > 0 ? blameRes.errorMessage : '无法计算 Git Blame')
      : (!blobRes.ok ? blobRes.errorMessage : '');

    this.gitBlameViewer.revOid = resolvedRevOid;
    this.gitBlameViewer.revShortOid = resolvedShortOid;
    this.gitBlameViewer.blame = blameRes;
    this.gitBlameViewer.contentUtf8 = resolvedContentUtf8;
    this.gitBlameViewer.contentOversize = blobRes.oversize;
    this.gitBlameViewer.contentBinary = blobRes.isBinary;
    this.gitBlameViewer.errorMessage = resolvedErrorMessage;
    this.gitBlameViewer.loading = false;
    this.gitBlameViewerVersion++;
    this.bumpRevision();
  }

  public selectGitBlameCommit(commitOid: string): void {
    if (commitOid.length === 0 || this.gitBlameViewer.selectedCommitOid === commitOid) {
      this.gitBlameViewer.selectedCommitOid = '';
    } else {
      this.gitBlameViewer.selectedCommitOid = commitOid;
    }
    this.gitBlameViewerVersion++;
    this.bumpRevision();
  }

  public closeGitBlameViewer(): void {
    if (this.gitBlameViewer.visible || this.gitBlameViewer.loading) {
      this.gitBlameSeq++;
      this.gitBlameViewer.visible = false;
      this.gitBlameViewer.loading = false;
      this.gitBlameViewerVersion++;
      this.bumpRevision();
    }
  }

  public async openGitCommitInSidebar(commitOid: string): Promise<void> {
    const trimmedOid: string = commitOid.trim();
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      trimmedOid.length === 0
    ) {
      return;
    }
    this.showSandboxViewInWelcome = false;
    this.activeSidebarSection = 'GIT';
    this.sidebarCollapsedDesktop = false;
    this.drawerOpenOverlay = true;
    this.gitPanel.activeSubTab = 'HISTORY';
    this.gitPanelVersion++;
    this.bumpRevision();
    await this.selectGitCommit(trimmedOid);
  }

  public async openBlameForActiveTab(): Promise<void> {
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeProject === null) {
      return;
    }
    const activeRelPath: string = this.getFocusedActiveTabRelPath();
    if (activeRelPath.length === 0) {
      this.showToast('请先在阅读区打开一个源码文件', false);
      return;
    }
    const activeTab: TabViewState | null = this.getActiveTab();
    const activeLine: number =
      activeTab !== null && activeTab.activeLine > 0 ? activeTab.activeLine : 1;
    await this.openGitBlameViewer(activeRelPath, '', activeLine);
  }
}
