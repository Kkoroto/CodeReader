import ConfigurationConstant from '@ohos.app.ability.ConfigurationConstant';
import common from '@ohos.app.ability.common';
import deviceInfo from '@ohos.deviceInfo';
import display from '@ohos.display';
import fileShare from '@ohos.fileshare';
import fileUri from '@ohos.file.fileuri';
import fs from '@ohos.file.fs';
import pasteboard from '@ohos.pasteboard';
import picker from '@ohos.file.picker';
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
  FileTreeNode,
  FlattenedOutlineRow,
  FlattenedTreeRow,
  FoldMutationResult,
  FoldRangeItem,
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

const PHONE_MAX_COPY_BYTES: number = 500 * 1024 * 1024;
const TABLET_PC_MAX_ZIP_BYTES: number = 2048 * 1024 * 1024;
const SINGLE_FILE_MAX_BYTES: number = 50 * 1024 * 1024;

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
  public docMetaCache: Map<string, DocumentMetaModel> = new Map<string, DocumentMetaModel>();
  public structureCache: Map<string, DocumentStructureModel> = new Map<string, DocumentStructureModel>();
  private collapsedOutlineNodeIds: Map<string, Set<string>> = new Map<string, Set<string>>();
  public fontSizeFp: number = 14;
  public scrollRestoreToken: number = 0;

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
  public contextMenu: ViewportContextMenuState = {
    visible: false,
    xVp: 0,
    yVp: 0,
    line: 1,
    col: 0,
    token: '',
    selectedText: ''
  };
  public selectionBubble: SelectionBubbleState = {
    visible: false,
    xVp: 0,
    yVp: 0,
    selectedText: ''
  };

  // Native Viewport Binding & Debounced Persistence State
  private viewportSurfaceReady: boolean = false;
  private lastBoundDocKey: string = '';
  private lastBoundRestoreToken: number = -1;
  private lastConfigSoftWrap: boolean = false;
  private lastConfigFontSizeFp: number = 14;
  private lastConfigIsDark: boolean = true;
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
  public toastMessage: string = '';
  public toastIsError: boolean = false;
  private toastTimerId: number = -1;

  // Granular UI publish dirty-tracking counters & last-published references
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

  private lastPubRegistry: ProjectsRegistryPayload | null = null;
  private lastPubActiveProject: ProjectDescriptor | null | undefined = undefined;
  private lastPubSuspendedProject: ProjectDescriptor | null | undefined = undefined;
  private lastPubSingleFileBanner: SingleFileBannerState | null | undefined = undefined;
  private lastPubSandboxStats: SandboxStatsModel | null = null;
  private lastPubTabs: Array<TabViewState> | null = null;
  private lastPubActiveTabPath: string = '__init__';
  private lastPubActiveDocMeta: DocumentMetaModel | null | undefined = undefined;
  private lastPubActiveDocStructure: DocumentStructureModel | null | undefined = undefined;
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

  private constructor() {
    this.fontSizeFp = deviceInfo.deviceType === 'phone' ? 13 : 14;
    this.publishUiState(true);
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

  private publishUiState(forceAll: boolean): void {
    const activeTab: TabViewState | null = this.getActiveTab();
    const activeSoftWrap: boolean = this.mode === 'SINGLE_FILE_MODAL'
      ? this.singleFileSoftWrap
      : (activeTab !== null && activeTab.softWrap);
    const activeDocMeta: DocumentMetaModel | null = this.getActiveDocumentMeta();
    const activeDocStructure: DocumentStructureModel | null = this.getActiveDocumentStructure();
    const hasReadableDoc: boolean = this.hasActiveReadableDocument();
    const isDataFormat: boolean = this.isActiveDocumentDataFormat();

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
    AppStorage.setOrCreate<string>(UI_KEY_ACTIVE_TAB_PATH, this.activeTabRelPath);
    AppStorage.setOrCreate<boolean>(UI_KEY_ACTIVE_IS_DATA_FORMAT, isDataFormat);
    AppStorage.setOrCreate<boolean>(UI_KEY_TREE_LOADING, this.treeLoading);
    AppStorage.setOrCreate<string>(UI_KEY_TREE_HIGHLIGHT_PATH, this.treeLocateHighlightRelPath);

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
    if (forceAll || this.tabs !== this.lastPubTabs) {
      this.lastPubTabs = this.tabs;
      AppStorage.setOrCreate<Array<TabViewState>>(UI_KEY_TABS, this.tabs);
      AppStorage.setOrCreate<TabViewState | null>(UI_KEY_ACTIVE_TAB, activeTab);
      this.lastPubActiveTabPath = this.activeTabRelPath;
    } else if (this.activeTabRelPath !== this.lastPubActiveTabPath) {
      this.lastPubActiveTabPath = this.activeTabRelPath;
      AppStorage.setOrCreate<TabViewState | null>(UI_KEY_ACTIVE_TAB, activeTab);
    }
    if (forceAll || activeDocMeta !== this.lastPubActiveDocMeta) {
      this.lastPubActiveDocMeta = activeDocMeta;
      AppStorage.setOrCreate<DocumentMetaModel | null>(UI_KEY_ACTIVE_DOC_META, activeDocMeta);
    }
    if (forceAll || activeDocStructure !== this.lastPubActiveDocStructure) {
      this.lastPubActiveDocStructure = activeDocStructure;
      AppStorage.setOrCreate<DocumentStructureModel | null>(UI_KEY_ACTIVE_DOC_STRUCTURE, activeDocStructure);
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
    this.docMetaCache.clear();
    this.structureCache.clear();
    this.collapsedOutlineNodeIds.clear();
    this.outlineVersion++;
    this.historyDropdownOpen = false;
    this.navHistory = createEmptyNavHistorySnapshot();
    this.cancelAndResetProjectSearch();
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
    this.cancelAndResetSemanticState();
    this.activeProject = null;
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
    this.docMetaCache.clear();
    this.structureCache.clear();
    this.collapsedOutlineNodeIds.clear();
    this.outlineVersion++;
    this.historyDropdownOpen = false;
    this.navHistory = NativeFacade.navHistoryReset('', '');
    this.cancelAndResetProjectSearch();
    this.cancelAndResetSemanticState();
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
      maxBytes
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

    const project: ProjectDescriptor = {
      projectId: computeDeterministicId('SANDBOX_DIR_COPY', targetName),
      displayName: targetName,
      sourceKind: 'SANDBOX_DIR_COPY',
      externalUri: '',
      rootFsPath: result.projectPath,
      sandboxFolderName: targetName,
      lastOpenedEpochMs: Date.now(),
      authValid: true
    };
    this.refreshSandboxStats();
    await this.openProjectInternal(project, false);
    this.showToast(
      `已导入沙箱只读副本「${targetName}」（${result.totalFiles} 个文件，${formatByteSize(result.totalBytes)}）`,
      false
    );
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
      this.referencesPanel = createEmptyReferencesPanelState();
      this.referencesVersion++;
      this.candidatePicker = createEmptyCandidatePickerState();
      this.resetInFileSearchStateOnly();
      this.gotoLineDialog = { visible: false, inputValue: '', errorText: '' };
      this.mode = 'SINGLE_FILE_MODAL';
      this.scrollRestoreToken++;
      this.drawerOpenOverlay = false;
      this.syncViewportToNative();
      this.bumpRevision();
      if (this.singleFileDoc !== null && this.singleFileDoc.ok && this.singleFileDoc.tier === 'TIER1_FULL') {
        void this.loadDocumentStructureAndApplyFolds(
          this.getDocKeyForSingleFile(destPath),
          fileName,
          []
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
      this.suspendedTreeRoots = [];
      this.suspendedDocMetas.clear();

      this.mode = 'PROJECT_ACTIVE';
      this.scrollRestoreToken++;
      this.syncViewportToNative();
      this.bumpRevision();

      if (this.activeTabRelPath.length > 0 && !this.docMetaCache.has(this.activeTabRelPath)) {
        await this.loadDocumentForTab(this.activeTabRelPath);
      }
      await this.checkActiveTabExternalChange();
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
    if (node.expanded) {
      node.expanded = false;
      this.treeVersion++;
      this.bumpRevision();
      return;
    }

    if (!node.loaded) {
      node.loading = true;
      this.treeVersion++;
      this.bumpRevision();
      const res: DirectoryListResult = await NativeFacade.listDirectoryZeroExclusion(
        this.activeProject.rootFsPath,
        node.relPath
      );
      node.loading = false;
      node.loaded = true;
      if (res.ok) {
        node.children = buildTreeNodesFromEntries(res.entries, node.depth + 1);
      } else {
        node.children = [];
      }
    }
    node.expanded = true;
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
    if (this.activeProject === null || this.activeTabRelPath.length === 0) {
      return;
    }
    if (this.treeRoots.length === 0) {
      await this.loadRootDirectory();
    }
    const segments: Array<string> = this.activeTabRelPath.split('/').filter(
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

    this.treeLocateHighlightRelPath = this.activeTabRelPath;
    const flat: Array<FlattenedTreeRow> = this.getFlattenedTreeRows();
    let targetIdx: number = -1;
    for (let i = 0; i < flat.length; i++) {
      if (flat[i].node.relPath === this.activeTabRelPath) {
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

  public getTabDisambiguatedTitle(relPath: string): string {
    for (let i = 0; i < this.tabs.length; i++) {
      if (this.tabs[i].relPath === relPath) {
        return this.tabs[i].disambiguatedTitle;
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

  // ---- Multi-Tab & Session Persistence ----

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

    const restoredTabs: Array<TabViewState> = [];
    for (let i = 0; i < session.tabs.length; i++) {
      const entry: PersistedTabEntry = session.tabs[i];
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
        externalDeletedPending: false
      };
      restoredTabs.push(tab);
    }

    this.navHistory = NativeFacade.navHistoryReset(
      project.projectId,
      session.navHistoryJson ?? ''
    );
    this.tabs = computeTabDisambiguatedTitles(restoredTabs);
    if (this.tabs.length === 0) {
      this.activeTabRelPath = '';
      this.bumpRevision();
      return;
    }

    let chosenPath: string = this.tabs[0].relPath;
    for (let i = 0; i < this.tabs.length; i++) {
      if (this.tabs[i].relPath === session.activeTabRelPath) {
        chosenPath = this.tabs[i].relPath;
        break;
      }
    }
    this.activeTabRelPath = chosenPath;
    this.scrollRestoreToken++;
    this.bumpRevision();

    await this.loadDocumentForTab(chosenPath);
  }

  public async openOrFocusTab(relPath: string): Promise<void> {
    if (this.activeProject === null || relPath.length === 0) {
      return;
    }

    let existingIdx: number = -1;
    for (let i = 0; i < this.tabs.length; i++) {
      if (this.tabs[i].relPath === relPath) {
        existingIdx = i;
        break;
      }
    }

    if (existingIdx >= 0) {
      await this.activateTab(relPath);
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

    const nextTabs: Array<TabViewState> = this.tabs.slice();
    nextTabs.push(newTab);
    this.tabs = computeTabDisambiguatedTitles(nextTabs);
    this.activeTabRelPath = relPath;
    this.scrollRestoreToken++;
    this.dismissTransientOverlays();
    this.persistCurrentSession();
    this.bumpRevision();

    await this.loadDocumentForTab(relPath);
    if (this.inFileSearch.visible && this.inFileSearch.query.length > 0) {
      await this.executeInFileSearch();
    }
  }

  public async activateTab(relPath: string): Promise<void> {
    if (this.activeTabRelPath === relPath) {
      await this.checkActiveTabExternalChange();
      return;
    }
    this.activeTabRelPath = relPath;
    this.scrollRestoreToken++;
    this.dismissTransientOverlays();
    this.persistCurrentSession();
    this.syncViewportToNative();
    this.bumpRevision();

    if (!this.docMetaCache.has(relPath)) {
      await this.loadDocumentForTab(relPath);
    }
    if (this.inFileSearch.visible && this.inFileSearch.query.length > 0) {
      await this.executeInFileSearch();
    }
    await this.checkActiveTabExternalChange();
  }

  private async loadDocumentForTab(relPath: string): Promise<void> {
    if (this.activeProject === null) {
      return;
    }
    const fullPath: string = `${this.activeProject.rootFsPath}/${relPath}`;
    const docKey: string = this.getDocKeyForProjectTab(this.activeProject.projectId, relPath);
    const doc: DocumentMetaModel = await NativeFacade.openDocumentBuffer(docKey, fullPath);
    this.docMetaCache.set(relPath, doc);

    let persistedCollapsed: Array<FoldRangeItem> = [];
    const nextTabs: Array<TabViewState> = [];
    for (let i = 0; i < this.tabs.length; i++) {
      const t: TabViewState = this.tabs[i];
      if (t.relPath === relPath) {
        persistedCollapsed = t.collapsedRanges.slice();
        const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
        updated.observedMtimeNs = doc.mtimeNs;
        updated.observedSizeBytes = doc.fileSizeBytes;
        updated.externalModifiedPending = false;
        updated.externalDeletedPending = doc.tier === 'NOT_FOUND';
        if (doc.totalLines > 0 && updated.topPhysicalLine > doc.totalLines) {
          updated.topPhysicalLine = doc.totalLines;
          updated.topLineSubPx = 0;
        }
        nextTabs.push(updated);
      } else {
        nextTabs.push(t);
      }
    }
    this.tabs = nextTabs;
    this.syncViewportToNative();
    this.bumpRevision();

    if (doc.ok && doc.tier === 'TIER1_FULL') {
      await this.loadDocumentStructureAndApplyFolds(docKey, relPath, persistedCollapsed);
    } else {
      this.structureCache.delete(docKey);
      this.outlineVersion++;
      this.bumpRevision();
    }
  }

  public closeTab(relPath: string): void {
    const remaining: Array<TabViewState> = [];
    let closedIdx: number = -1;
    for (let i = 0; i < this.tabs.length; i++) {
      if (this.tabs[i].relPath === relPath) {
        closedIdx = i;
      } else {
        remaining.push(this.tabs[i]);
      }
    }
    if (closedIdx < 0) {
      return;
    }
    if (this.activeProject !== null) {
      const docKey: string = this.getDocKeyForProjectTab(this.activeProject.projectId, relPath);
      NativeFacade.closeDocumentBuffer(docKey);
      this.structureCache.delete(docKey);
      this.collapsedOutlineNodeIds.delete(docKey);
    }
    this.docMetaCache.delete(relPath);
    this.tabs = computeTabDisambiguatedTitles(remaining);
    this.dismissTransientOverlays();

    if (this.activeTabRelPath === relPath) {
      if (this.tabs.length === 0) {
        this.activeTabRelPath = '';
        this.inFileSearch = {
          visible: this.inFileSearch.visible,
          query: this.inFileSearch.query,
          caseSensitive: this.inFileSearch.caseSensitive,
          totalMatches: 0,
          activeMatchIndex: 0
        };
      } else {
        const nextIdx: number = Math.min(closedIdx, this.tabs.length - 1);
        this.activeTabRelPath = this.tabs[nextIdx].relPath;
        this.scrollRestoreToken++;
        this.switchToTabAfterClose(this.activeTabRelPath);
      }
    }

    this.outlineVersion++;
    this.persistCurrentSession();
    this.syncViewportToNative();
    this.bumpRevision();
  }

  private async switchToTabAfterClose(relPath: string): Promise<void> {
    if (!this.docMetaCache.has(relPath)) {
      await this.loadDocumentForTab(relPath);
    }
    if (this.inFileSearch.visible && this.inFileSearch.query.length > 0) {
      await this.executeInFileSearch();
    }
  }

  public closeOtherTabs(keepRelPath: string): void {
    const remaining: Array<TabViewState> = [];
    for (let i = 0; i < this.tabs.length; i++) {
      if (this.tabs[i].relPath === keepRelPath) {
        remaining.push(this.tabs[i]);
      } else {
        if (this.activeProject !== null) {
          const docKey: string = this.getDocKeyForProjectTab(
            this.activeProject.projectId,
            this.tabs[i].relPath
          );
          NativeFacade.closeDocumentBuffer(docKey);
          this.structureCache.delete(docKey);
          this.collapsedOutlineNodeIds.delete(docKey);
        }
        this.docMetaCache.delete(this.tabs[i].relPath);
      }
    }
    this.tabs = computeTabDisambiguatedTitles(remaining);
    this.activeTabRelPath = this.tabs.length > 0 ? keepRelPath : '';
    this.scrollRestoreToken++;
    this.outlineVersion++;
    this.dismissTransientOverlays();
    this.persistCurrentSession();
    this.syncViewportToNative();
    this.bumpRevision();
  }

  public closeAllTabs(): void {
    if (this.activeProject !== null) {
      NativeFacade.clearDocumentBuffersByPrefix(`tab:${this.activeProject.projectId}:`);
    }
    this.tabs = [];
    this.activeTabRelPath = '';
    this.docMetaCache.clear();
    this.structureCache.clear();
    this.collapsedOutlineNodeIds.clear();
    this.outlineVersion++;
    this.dismissTransientOverlays();
    this.inFileSearch = {
      visible: this.inFileSearch.visible,
      query: this.inFileSearch.query,
      caseSensitive: this.inFileSearch.caseSensitive,
      totalMatches: 0,
      activeMatchIndex: 0
    };
    this.persistCurrentSession();
    this.syncViewportToNative();
    this.bumpRevision();
  }

  public getActiveTab(): TabViewState | null {
    for (let i = 0; i < this.tabs.length; i++) {
      if (this.tabs[i].relPath === this.activeTabRelPath) {
        return this.tabs[i];
      }
    }
    return null;
  }

  public getActiveDocumentMeta(): DocumentMetaModel | null {
    if (this.mode === 'SINGLE_FILE_MODAL') {
      return this.singleFileDoc;
    }
    if (this.activeTabRelPath.length === 0) {
      return null;
    }
    return this.docMetaCache.get(this.activeTabRelPath) ?? null;
  }

  public hasActiveReadableDocument(): boolean {
    const doc: DocumentMetaModel | null = this.getActiveDocumentMeta();
    if (doc === null || !doc.ok) {
      return false;
    }
    return doc.tier !== 'BINARY_REJECTED' &&
      doc.tier !== 'TIER3_OVERSIZE' &&
      doc.tier !== 'NOT_FOUND';
  }

  public getDocKeyForProjectTab(projectId: string, relPath: string): string {
    return `tab:${projectId}:${relPath}`;
  }

  public getDocKeyForSingleFile(tempFilePath: string): string {
    return `single:${tempFilePath}`;
  }

  public getActiveDocKey(): string {
    if (this.mode === 'SINGLE_FILE_MODAL') {
      if (this.singleFileBanner !== null && this.singleFileBanner.tempFilePath.length > 0) {
        return this.getDocKeyForSingleFile(this.singleFileBanner.tempFilePath);
      }
      return '';
    }
    if (
      this.mode === 'PROJECT_ACTIVE' &&
      this.activeProject !== null &&
      this.activeTabRelPath.length > 0
    ) {
      return this.getDocKeyForProjectTab(this.activeProject.projectId, this.activeTabRelPath);
    }
    return '';
  }

  public toggleSoftWrap(): void {
    if (this.mode === 'SINGLE_FILE_MODAL') {
      this.singleFileSoftWrap = !this.singleFileSoftWrap;
      this.syncViewportToNative();
      this.bumpRevision();
      return;
    }
    const nextTabs: Array<TabViewState> = [];
    for (let i = 0; i < this.tabs.length; i++) {
      const t: TabViewState = this.tabs[i];
      if (t.relPath === this.activeTabRelPath) {
        const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
        updated.softWrap = !t.softWrap;
        nextTabs.push(updated);
      } else {
        nextTabs.push(t);
      }
    }
    this.tabs = nextTabs;
    this.persistCurrentSession();
    this.syncViewportToNative();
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

  public persistCurrentSession(): void {
    if (this.activeProject === null || this.filesDir.length === 0) {
      return;
    }
    const entries: Array<PersistedTabEntry> = [];
    for (let i = 0; i < this.tabs.length; i++) {
      const t: TabViewState = this.tabs[i];
      entries.push({
        relPath: t.relPath,
        topPhysicalLine: t.topPhysicalLine,
        topLineSubPx: t.topLineSubPx,
        scrollXPx: t.scrollXPx,
        activeLine: t.activeLine,
        softWrap: t.softWrap,
        collapsedRanges: t.collapsedRanges.slice()
      });
    }
    const payload: ProjectSessionPayload = {
      version: 1,
      projectId: this.activeProject.projectId,
      activeTabRelPath: this.activeTabRelPath,
      fontSizeFp: this.fontSizeFp,
      tabs: entries,
      navHistoryJson: NativeFacade.navHistoryGetRawJson()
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

  public onViewportSurfaceReady(): void {
    this.viewportSurfaceReady = true;
    this.lastBoundDocKey = '';
    this.syncViewportToNative();
  }

  public onViewportSurfaceDestroyed(): void {
    this.viewportSurfaceReady = false;
    this.lastBoundDocKey = '';
  }

  public syncViewportToNative(): void {
    if (!this.viewportSurfaceReady) {
      return;
    }
    const docKey: string = this.getActiveDocKey();
    const doc: DocumentMetaModel | null = this.getActiveDocumentMeta();
    const isReadable: boolean = docKey.length > 0 &&
      doc !== null &&
      doc.ok &&
      doc.tier !== 'BINARY_REJECTED' &&
      doc.tier !== 'TIER3_OVERSIZE' &&
      doc.tier !== 'NOT_FOUND';

    const density: number = this.getDensityPxPerVp();
    const isDark: boolean = this.isDarkThemeActive();

    if (!isReadable) {
      if (this.lastBoundDocKey !== '') {
        this.lastBoundDocKey = '';
        NativeFacade.bindViewportDocument(
          '',
          1,
          0,
          0,
          1,
          false,
          this.fontSizeFp,
          isDark,
          density
        );
      }
      return;
    }

    let topLine: number = 1;
    let topSubPx: number = 0;
    let scrollXPx: number = 0;
    let activeLine: number = 1;
    let softWrap: boolean = false;
    if (this.mode === 'SINGLE_FILE_MODAL') {
      topLine = this.singleFileTopLine;
      topSubPx = this.singleFileTopLineSubPx;
      scrollXPx = this.singleFileScrollXPx;
      activeLine = this.singleFileActiveLine;
      softWrap = this.singleFileSoftWrap;
    } else {
      const tab: TabViewState | null = this.getActiveTab();
      if (tab !== null) {
        topLine = tab.topPhysicalLine;
        topSubPx = tab.topLineSubPx;
        scrollXPx = tab.scrollXPx;
        activeLine = tab.activeLine;
        softWrap = tab.softWrap;
      }
    }

    if (
      docKey !== this.lastBoundDocKey ||
      this.scrollRestoreToken !== this.lastBoundRestoreToken
    ) {
      this.lastBoundDocKey = docKey;
      this.lastBoundRestoreToken = this.scrollRestoreToken;
      this.lastConfigSoftWrap = softWrap;
      this.lastConfigFontSizeFp = this.fontSizeFp;
      this.lastConfigIsDark = isDark;
      NativeFacade.bindViewportDocument(
        docKey,
        topLine,
        topSubPx,
        scrollXPx,
        activeLine,
        softWrap,
        this.fontSizeFp,
        isDark,
        density
      );
    } else if (
      softWrap !== this.lastConfigSoftWrap ||
      this.fontSizeFp !== this.lastConfigFontSizeFp ||
      isDark !== this.lastConfigIsDark
    ) {
      this.lastConfigSoftWrap = softWrap;
      this.lastConfigFontSizeFp = this.fontSizeFp;
      this.lastConfigIsDark = isDark;
      NativeFacade.setViewportConfig(softWrap, this.fontSizeFp, isDark, density);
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

  private updateLocalViewportPosition(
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
    const tab: TabViewState | null = this.getActiveTab();
    if (tab !== null) {
      tab.topPhysicalLine = safeTop;
      tab.topLineSubPx = topSubPx;
      tab.scrollXPx = scrollXPx;
      tab.activeLine = safeActive;
    }
  }

  private setLocalActiveLineOnly(activeLine: number): void {
    const safeActive: number = Math.max(1, activeLine);
    if (this.mode === 'SINGLE_FILE_MODAL') {
      this.singleFileActiveLine = safeActive;
      return;
    }
    const tab: TabViewState | null = this.getActiveTab();
    if (tab !== null) {
      tab.activeLine = safeActive;
    }
  }

  private dismissTransientOverlays(): void {
    this.contextMenu = {
      visible: false,
      xVp: 0,
      yVp: 0,
      line: 1,
      col: 0,
      token: '',
      selectedText: ''
    };
    this.selectionBubble = {
      visible: false,
      xVp: 0,
      yVp: 0,
      selectedText: ''
    };
  }

  public dismissContextMenu(): void {
    if (this.contextMenu.visible) {
      this.contextMenu = {
        visible: false,
        xVp: 0,
        yVp: 0,
        line: 1,
        col: 0,
        token: '',
        selectedText: ''
      };
      this.bumpRevision();
    }
  }

  private handleViewportCanvasEvent(ev: ViewportCanvasEvent): void {
    const activeDocKey: string = this.getActiveDocKey();
    if (activeDocKey.length === 0 || ev.docKey !== activeDocKey) {
      return;
    }
    const density: number = this.getDensityPxPerVp();

    if (ev.type === 'SCROLL_STATE') {
      // Update scroll state quietly without triggering heavy full-page ArkUI rebuilds
      const curActive: number = this.mode === 'SINGLE_FILE_MODAL'
        ? this.singleFileActiveLine
        : (this.getActiveTab()?.activeLine ?? 1);
      this.updateLocalViewportPosition(
        ev.topPhysicalLine,
        ev.topLineSubPx,
        ev.scrollXPx,
        ev.activeLine > 0 ? ev.activeLine : curActive
      );
      this.scheduleDebouncedSessionPersist();
      if (this.contextMenu.visible) {
        this.contextMenu = {
          visible: false,
          xVp: 0,
          yVp: 0,
          line: 1,
          col: 0,
          token: '',
          selectedText: ''
        };
        this.bumpRevision();
      }
      return;
    }

    if (ev.type === 'TAP') {
      this.setLocalActiveLineOnly(ev.line);
      const hadOverlay: boolean = this.contextMenu.visible || this.selectionBubble.visible;
      this.dismissTransientOverlays();
      this.scheduleDebouncedSessionPersist();
      if (hadOverlay) {
        this.bumpRevision();
      }
      return;
    }

    if (ev.type === 'CONTEXT_MENU') {
      this.setLocalActiveLineOnly(ev.line);
      this.selectionBubble = {
        visible: false,
        xVp: 0,
        yVp: 0,
        selectedText: ''
      };
      this.contextMenu = {
        visible: true,
        xVp: ev.xPx / density,
        yVp: ev.yPx / density,
        line: ev.line,
        col: ev.col,
        token: ev.token,
        selectedText: ev.selectedText
      };
      this.bumpRevision();
      return;
    }

    if (ev.type === 'SELECTION_READY') {
      if (ev.selectedText.length > 0) {
        this.selectionBubble = {
          visible: true,
          xVp: ev.xPx / density,
          yVp: ev.yPx / density,
          selectedText: ev.selectedText
        };
      } else {
        this.selectionBubble = {
          visible: false,
          xVp: 0,
          yVp: 0,
          selectedText: ''
        };
      }
      this.bumpRevision();
      return;
    }

    if (ev.type === 'SELECTION_CLEARED') {
      if (this.selectionBubble.visible) {
        this.selectionBubble = {
          visible: false,
          xVp: 0,
          yVp: 0,
          selectedText: ''
        };
        this.bumpRevision();
      }
      return;
    }

    if (ev.type === 'CTRL_CLICK') {
      this.setLocalActiveLineOnly(ev.line);
      this.dismissTransientOverlays();
      void this.executeSemanticNavigation('DEFINITION', ev.line, ev.col, ev.token);
      return;
    }

    if (ev.type === 'PINCH_ZOOM') {
      const clampedFont: number = Math.max(10, Math.min(28, Math.round(ev.fontSizeFp)));
      this.fontSizeFp = clampedFont;
      this.lastConfigFontSizeFp = clampedFont;
      const curTab: TabViewState | null = this.getActiveTab();
      const curScrollX: number = this.mode === 'SINGLE_FILE_MODAL'
        ? this.singleFileScrollXPx
        : (curTab?.scrollXPx ?? 0);
      const curActive: number = this.mode === 'SINGLE_FILE_MODAL'
        ? this.singleFileActiveLine
        : (curTab?.activeLine ?? 1);
      this.updateLocalViewportPosition(
        ev.topPhysicalLine,
        ev.topLineSubPx,
        curScrollX,
        curActive
      );
      this.scheduleDebouncedSessionPersist();
      this.bumpRevision();
      return;
    }

    if (ev.type === 'FOLD_CHANGED') {
      this.updateActiveTabCollapsedRanges(ev.collapsedRanges);
      this.scheduleDebouncedSessionPersist();
      this.bumpRevision();
    }
  }

  public scrollViewportFromWheel(deltaXVp: number, deltaYVp: number): void {
    if (!this.hasActiveReadableDocument()) {
      return;
    }
    const density: number = this.getDensityPxPerVp();
    const snap: ViewportStateSnapshot = NativeFacade.scrollViewportByDelta(
      deltaXVp * density,
      deltaYVp * density
    );
    if (snap.ok) {
      this.updateLocalViewportPosition(
        snap.topPhysicalLine,
        snap.topLineSubPx,
        snap.scrollXPx,
        snap.activeLine
      );
      this.scheduleDebouncedSessionPersist();
    }
  }

  public scrollViewportByPage(direction: number, viewportHeightVp: number): void {
    if (!this.hasActiveReadableDocument()) {
      return;
    }
    const density: number = this.getDensityPxPerVp();
    const stepVp: number = Math.max(120, viewportHeightVp - 40);
    const snap: ViewportStateSnapshot = NativeFacade.scrollViewportByDelta(
      0,
      direction * stepVp * density
    );
    if (snap.ok) {
      this.updateLocalViewportPosition(
        snap.topPhysicalLine,
        snap.topLineSubPx,
        snap.scrollXPx,
        snap.activeLine
      );
      this.scheduleDebouncedSessionPersist();
    }
  }

  public scrollViewportByLines(lines: number): void {
    if (!this.hasActiveReadableDocument()) {
      return;
    }
    const density: number = this.getDensityPxPerVp();
    const lineHeightVp: number = Math.ceil(this.fontSizeFp * 1.45);
    const snap: ViewportStateSnapshot = NativeFacade.scrollViewportByDelta(
      0,
      lines * lineHeightVp * density
    );
    if (snap.ok) {
      this.updateLocalViewportPosition(
        snap.topPhysicalLine,
        snap.topLineSubPx,
        snap.scrollXPx,
        snap.activeLine
      );
      this.scheduleDebouncedSessionPersist();
    }
  }

  public triggerContextMenuSemanticAction(
    actionKind: 'DEFINITION' | 'IMPLEMENTATION' | 'REFERENCES'
  ): void {
    const targetLine: number = this.contextMenu.line;
    const targetCol: number = this.contextMenu.col;
    const targetToken: string = this.contextMenu.token;
    this.dismissContextMenu();
    void this.executeSemanticNavigation(actionKind, targetLine, targetCol, targetToken);
  }

  public async copyTextToClipboard(text: string): Promise<void> {
    if (text.length === 0) {
      return;
    }
    try {
      const data: pasteboard.PasteData = pasteboard.createData(
        pasteboard.MIMETYPE_TEXT_PLAIN,
        text
      );
      await pasteboard.getSystemPasteboard().setData(data);
      this.showToast('已复制到系统剪贴板', false);
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      this.showToast(`复制到系统剪贴板失败: ${e.message}`, true);
    }
  }

  public async copyFromContextMenu(): Promise<void> {
    const textToCopy: string = this.contextMenu.selectedText.length > 0
      ? this.contextMenu.selectedText
      : this.contextMenu.token;
    this.dismissContextMenu();
    if (textToCopy.length === 0) {
      this.showToast('当前无选中文本或标识符', false);
      return;
    }
    await this.copyTextToClipboard(textToCopy);
  }

  public async copyActiveViewportSelection(): Promise<void> {
    let textToCopy: string = this.selectionBubble.selectedText;
    if (textToCopy.length === 0) {
      textToCopy = NativeFacade.getViewportSelectionText();
    }
    if (textToCopy.length === 0 && this.contextMenu.visible) {
      textToCopy = this.contextMenu.selectedText.length > 0
        ? this.contextMenu.selectedText
        : this.contextMenu.token;
    }
    if (textToCopy.length === 0) {
      this.showToast('当前无已选中的代码文本', false);
      return;
    }
    this.selectionBubble = {
      visible: false,
      xVp: 0,
      yVp: 0,
      selectedText: ''
    };
    this.contextMenu = {
      visible: false,
      xVp: 0,
      yVp: 0,
      line: 1,
      col: 0,
      token: '',
      selectedText: ''
    };
    await this.copyTextToClipboard(textToCopy);
  }

  public handleEscapeShortcut(): void {
    if (this.candidatePicker.visible) {
      this.closeCandidatePicker();
      return;
    }
    if (this.contextMenu.visible) {
      this.dismissContextMenu();
      return;
    }
    if (this.selectionBubble.visible) {
      NativeFacade.clearViewportSelection();
      this.selectionBubble = {
        visible: false,
        xVp: 0,
        yVp: 0,
        selectedText: ''
      };
      this.bumpRevision();
      return;
    }
    if (this.inFileSearch.visible) {
      this.closeInFileSearch();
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

  public openInFileSearch(): void {
    if (!this.hasActiveReadableDocument()) {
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
      this.executeInFileSearch();
    }
  }

  public closeInFileSearch(): void {
    const docKey: string = this.getActiveDocKey();
    if (docKey.length > 0) {
      NativeFacade.clearInFileSearch(docKey);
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

  private async executeInFileSearch(): Promise<void> {
    const docKey: string = this.getActiveDocKey();
    const targetQuery: string = this.inFileSearch.query;
    const targetCase: boolean = this.inFileSearch.caseSensitive;
    if (docKey.length === 0 || targetQuery.length === 0) {
      return;
    }
    const res: InFileSearchResult = await NativeFacade.searchInActiveDocument(
      docKey,
      targetQuery,
      targetCase
    );
    if (
      !this.inFileSearch.visible ||
      this.getActiveDocKey() !== docKey ||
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
        this.setLocalActiveLineOnly(res.activeLine);
      }
    }
    this.bumpRevision();
  }

  public stepInFileSearch(forward: boolean): void {
    const docKey: string = this.getActiveDocKey();
    if (docKey.length === 0 || this.inFileSearch.query.length === 0) {
      return;
    }
    const res: InFileSearchResult = NativeFacade.stepInFileSearchMatch(docKey, forward);
    if (res.ok) {
      this.inFileSearch = {
        visible: this.inFileSearch.visible,
        query: this.inFileSearch.query,
        caseSensitive: this.inFileSearch.caseSensitive,
        totalMatches: res.totalMatches,
        activeMatchIndex: res.activeMatchIndex
      };
      if (res.activeLine > 0) {
        this.setLocalActiveLineOnly(res.activeLine);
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
    const doc: DocumentMetaModel | null = this.getActiveDocumentMeta();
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

    if (this.mode === 'PROJECT_ACTIVE' && this.activeTabRelPath.length > 0) {
      void this.navigateToProjectLocation(this.activeTabRelPath, parsedLine, 0, true);
      return;
    }

    const snap: ViewportStateSnapshot = NativeFacade.viewportGotoLine(parsedLine);
    if (snap.ok) {
      this.updateLocalViewportPosition(
        snap.topPhysicalLine,
        snap.topLineSubPx,
        snap.scrollXPx,
        snap.activeLine
      );
    }
    this.bumpRevision();
  }

  // ---- On-Demand External File Change Detection (REQ-EXT-01) ----

  public async checkActiveTabExternalChange(): Promise<void> {
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.activeProject.sourceKind !== 'IN_PLACE_AUTHORIZED' ||
      this.activeTabRelPath.length === 0
    ) {
      return;
    }
    const currentTab: TabViewState | null = this.getActiveTab();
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
      const nextTabs: Array<TabViewState> = [];
      for (let i = 0; i < this.tabs.length; i++) {
        const t: TabViewState = this.tabs[i];
        if (t.relPath === currentTab.relPath) {
          const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
          updated.externalModifiedPending = modifiedPending;
          updated.externalDeletedPending = deletedPending;
          nextTabs.push(updated);
        } else {
          nextTabs.push(t);
        }
      }
      this.tabs = nextTabs;
      this.bumpRevision();
    }
  }

  public async reloadActiveTabAfterExternalChange(): Promise<void> {
    if (this.activeTabRelPath.length === 0 || this.activeProject === null) {
      return;
    }
    const docKey: string = this.getDocKeyForProjectTab(
      this.activeProject.projectId,
      this.activeTabRelPath
    );
    NativeFacade.closeDocumentBuffer(docKey);
    this.scrollRestoreToken++;
    await this.loadDocumentForTab(this.activeTabRelPath);
    if (this.activeProject !== null && this.filesDir.length > 0) {
      const reindexRes: SemanticIndexTaskResult = await NativeFacade.reindexSingleModifiedFile(
        this.activeProject.projectId,
        this.activeProject.rootFsPath,
        this.activeTabRelPath,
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
    this.showToast('已从外部磁盘重新加载最新只读内容。', false);
  }

  public dismissExternalModifiedBanner(): void {
    const currentTab: TabViewState | null = this.getActiveTab();
    if (currentTab === null) {
      return;
    }
    const nextTabs: Array<TabViewState> = [];
    for (let i = 0; i < this.tabs.length; i++) {
      const t: TabViewState = this.tabs[i];
      if (t.relPath === currentTab.relPath) {
        const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
        updated.externalModifiedPending = false;
        nextTabs.push(updated);
      } else {
        nextTabs.push(t);
      }
    }
    this.tabs = nextTabs;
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
      this.docMetaCache.clear();
      this.structureCache.clear();
      this.collapsedOutlineNodeIds.clear();
      this.outlineVersion++;
      this.historyDropdownOpen = false;
      this.navHistory = NativeFacade.navHistoryReset('', '');
      this.cancelAndResetProjectSearch();
      this.cancelAndResetSemanticState();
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
    persistedCollapsed: Array<FoldRangeItem>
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
      const foldRes: FoldMutationResult = NativeFacade.setViewportCollapsedRanges(
        docKey,
        persistedCollapsed
      );
      if (foldRes.ok) {
        this.updateTabCollapsedRangesByDocKey(docKey, foldRes.collapsedRanges);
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
    }
    return false;
  }

  private updateActiveTabCollapsedRanges(ranges: Array<FoldRangeItem>): void {
    if (this.mode !== 'PROJECT_ACTIVE' || this.activeTabRelPath.length === 0) {
      return;
    }
    const nextTabs: Array<TabViewState> = [];
    for (let i = 0; i < this.tabs.length; i++) {
      const t: TabViewState = this.tabs[i];
      if (t.relPath === this.activeTabRelPath) {
        const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
        updated.collapsedRanges = ranges.slice();
        nextTabs.push(updated);
      } else {
        nextTabs.push(t);
      }
    }
    this.tabs = nextTabs;
  }

  private updateTabCollapsedRangesByDocKey(
    docKey: string,
    ranges: Array<FoldRangeItem>
  ): void {
    if (this.activeProject === null) {
      return;
    }
    const nextTabs: Array<TabViewState> = [];
    for (let i = 0; i < this.tabs.length; i++) {
      const t: TabViewState = this.tabs[i];
      if (this.getDocKeyForProjectTab(this.activeProject.projectId, t.relPath) === docKey) {
        const updated: TabViewState = cloneTabViewState(t, t.disambiguatedTitle);
        updated.collapsedRanges = ranges.slice();
        nextTabs.push(updated);
      } else {
        nextTabs.push(t);
      }
    }
    this.tabs = nextTabs;
  }

  public getActiveDocumentStructure(): DocumentStructureModel | null {
    const docKey: string = this.getActiveDocKey();
    if (docKey.length === 0) {
      return null;
    }
    return this.structureCache.get(docKey) ?? null;
  }

  public isActiveDocumentDataFormat(): boolean {
    const activeName: string = this.mode === 'SINGLE_FILE_MODAL'
      ? (this.singleFileBanner?.fileName ?? '')
      : this.activeTabRelPath;
    const lowerName: string = activeName.toLowerCase();
    if (lowerName.endsWith('.json') || lowerName.endsWith('.json5')) {
      return true;
    }
    const structure: DocumentStructureModel | null = this.getActiveDocumentStructure();
    return structure !== null && structure.isDataFormat;
  }

  public expandAllActiveFolds(): void {
    const docKey: string = this.getActiveDocKey();
    if (docKey.length === 0 || !this.hasActiveReadableDocument()) {
      return;
    }
    const res: FoldMutationResult = NativeFacade.expandOrCollapseAllFolds(docKey, false);
    if (res.ok) {
      this.updateActiveTabCollapsedRanges(res.collapsedRanges);
      this.scheduleDebouncedSessionPersist();
      this.bumpRevision();
    }
  }

  public collapseAllActiveFolds(): void {
    const docKey: string = this.getActiveDocKey();
    if (docKey.length === 0 || !this.hasActiveReadableDocument()) {
      return;
    }
    const res: FoldMutationResult = NativeFacade.expandOrCollapseAllFolds(docKey, true);
    if (res.ok) {
      this.updateActiveTabCollapsedRanges(res.collapsedRanges);
      this.scheduleDebouncedSessionPersist();
      this.bumpRevision();
    }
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
      const snap: ViewportStateSnapshot = NativeFacade.viewportGotoLine(targetLine);
      if (snap.ok) {
        this.updateLocalViewportPosition(
          snap.topPhysicalLine,
          snap.topLineSubPx,
          snap.scrollXPx,
          targetLine
        );
      }
      this.bumpRevision();
      return;
    }
    if (this.mode === 'PROJECT_ACTIVE' && this.activeTabRelPath.length > 0) {
      await this.navigateToProjectLocation(this.activeTabRelPath, targetLine, targetCol, true);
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
    const safeLine: number = Math.max(1, targetLine1Based);
    const safeCol: number = Math.max(0, targetCol0Based);

    const departureTab: TabViewState | null = this.getActiveTab();
    const fromRelPath: string = departureTab !== null ? departureTab.relPath : '';
    const fromLine: number = departureTab !== null ? Math.max(1, departureTab.activeLine) : 1;
    const fromCol: number = 0;
    const fromTopLine: number = departureTab !== null ? Math.max(1, departureTab.topPhysicalLine) : 1;
    const fromTopSubPx: number = departureTab !== null ? departureTab.topLineSubPx : 0;

    if (this.activeTabRelPath !== targetRelPath) {
      await this.openOrFocusTab(targetRelPath);
    }

    if (explicitTargetTopLine !== undefined && explicitTargetTopLine > 0) {
      const targetTab: TabViewState | null = this.getActiveTab();
      const targetScrollX: number = targetTab !== null ? targetTab.scrollXPx : 0;
      this.updateLocalViewportPosition(
        explicitTargetTopLine,
        explicitTargetTopSubPx ?? 0,
        targetScrollX,
        safeLine
      );
      this.scrollRestoreToken++;
      this.syncViewportToNative();
    } else {
      const snap: ViewportStateSnapshot = NativeFacade.viewportGotoLine(safeLine);
      if (snap.ok) {
        this.updateLocalViewportPosition(
          snap.topPhysicalLine,
          snap.topLineSubPx,
          snap.scrollXPx,
          safeLine
        );
      } else {
        this.setLocalActiveLineOnly(safeLine);
      }
    }

    const arrivedTab: TabViewState | null = this.getActiveTab();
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
    if (this.activeProject === null) {
      return;
    }
    this.projectSearch.loadingSubDirs = true;
    this.projectSearchVersion++;
    this.bumpRevision();

    const collected: Array<string> = [];
    const rootRes: DirectoryListResult = await NativeFacade.listDirectoryZeroExclusion(
      this.activeProject.rootFsPath,
      ''
    );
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
        if (this.activeProject === null) {
          break;
        }
        const subRes: DirectoryListResult = await NativeFacade.listDirectoryZeroExclusion(
          this.activeProject.rootFsPath,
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
      this.activeProject.rootFsPath,
      targetQuery,
      targetCase,
      targetSubDir,
      2000
    );

    if (this.projectSearch.taskId !== taskId) {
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
    tokenHint: string
  ): Promise<void> {
    const doc: DocumentMetaModel | null = this.getActiveDocumentMeta();
    if (this.mode === 'SINGLE_FILE_MODAL') {
      this.showToast('外部单文件独立阅读模式不构建跨文件语义索引', false);
      return;
    }
    if (this.isActiveDocumentDataFormat()) {
      this.showToast('数据格式不适用符号定义与引用导航', false);
      return;
    }
    if (doc !== null && (doc.tier === 'TIER2_LARGE_LITE' || doc.hasEncodingWarning)) {
      this.showToast('当前文件处于精简阅读或非标准编码模式，已跳过语义索引', false);
      return;
    }
    if (
      this.mode !== 'PROJECT_ACTIVE' ||
      this.activeProject === null ||
      this.activeTabRelPath.length === 0 ||
      this.filesDir.length === 0
    ) {
      return;
    }

    const projectId: string = this.activeProject.projectId;
    const rootPath: string = this.activeProject.rootFsPath;
    const targetRelPath: string = this.activeTabRelPath;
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
}
