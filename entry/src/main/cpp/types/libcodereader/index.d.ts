// CodeReader Native C++ Kernel NAPI Contract (Milestones M1 + M2 + M3 + M4 Locked Facade)

// ============================================================================
// Milestone M1: Sandbox Lifecycle, VFS Read-Only Access, Import & Persistence
// ============================================================================

export function initSandboxAndCleanOrphans(filesDir: string, cacheDir: string, tempDir: string): string;

export function getSandboxStorageStats(filesDir: string): string;

export function deleteSandboxProjectCopy(filesDir: string, projectFolderName: string, projectId: string): boolean;

export function clearProjectIndexCache(filesDir: string, projectId: string): boolean;

export function clearAllOrphanCaches(filesDir: string, activeProjectIdsJson: string): number;

export function checkSandboxProjectConflict(filesDir: string, baseProjectName: string): string;

export function registerProgressCallback(cb: (payloadJson: string) => void): void;

export function cancelBackgroundTask(taskId: string): boolean;

export function startDirectoryCopyToSandbox(
  taskId: string,
  srcDirPath: string,
  filesDir: string,
  targetProjectName: string,
  maxBytes: number,
  skipDotGit?: boolean
): Promise<string>;

export function startZipExtractToSandbox(
  taskId: string,
  zipFilePath: string,
  filesDir: string,
  targetProjectName: string,
  overwriteExisting: boolean,
  maxBytes: number
): Promise<string>;

export function listDirectoryZeroExclusion(rootPath: string, relDirPath: string): Promise<string>;

export function statFileReadOnly(rootPath: string, relFilePath: string): string;

export function readPreviewTextReadOnly(fullFilePath: string, maxPreviewBytes: number): Promise<string>;

export function loadProjectsRegistry(filesDir: string): string;

export function saveProjectsRegistry(filesDir: string, registryJson: string): boolean;

export function loadProjectSession(filesDir: string, projectId: string): string;

export function saveProjectSession(filesDir: string, projectId: string, sessionJson: string): boolean;

// ============================================================================
// Milestone M2: Strict DocumentBuffer, OH_Drawing + VSync + 256-LRU Viewport,
//               Zero-Drift Coordinate Mapping, Selection Copy & In-File Search
// ============================================================================

export function openDocumentBuffer(docKey: string, fullFilePath: string): Promise<string>;

export function closeDocumentBuffer(docKey: string): boolean;

export function clearDocumentBuffersByPrefix(prefix: string): number;

export function registerViewportEventCallback(cb: (eventJson: string) => void): void;

export function bindViewportDocument(
  docKey: string,
  topPhysicalLine: number,
  topLineSubPx: number,
  scrollXPx: number,
  activeLine: number,
  softWrap: boolean,
  fontSizeFp: number,
  isDarkTheme: boolean,
  densityPxPerVp: number,
  paneId?: number
): string;

export function setViewportConfig(
  softWrap: boolean,
  fontSizeFp: number,
  isDarkTheme: boolean,
  densityPxPerVp: number,
  paneId?: number
): string;

export function scrollViewportByDelta(deltaXPx: number, deltaYPx: number, paneId?: number): string;

export function viewportGotoLine(line1Based: number, paneId?: number): string;

export function getViewportSelectionText(paneId?: number): string;

export function clearViewportSelection(paneId?: number): void;

export function searchInActiveDocument(
  docKey: string,
  query: string,
  caseSensitive: boolean,
  paneId?: number
): Promise<string>;

export function stepInFileSearchMatch(docKey: string, forward: boolean, paneId?: number): string;

export function clearInFileSearch(docKey: string): void;

// ============================================================================
// Milestone M3: Tree-sitter L1/L2 Syntax & Outline, FoldProjectionMap,
//               Bracket Matching, Full-Project Text Search & NavHistory Stack
// ============================================================================

export function parseDocumentStructure(docKey: string, fileNameOrRelPath: string): Promise<string>;

export function toggleViewportFoldAtLine(docKey: string, startLine1Based: number, paneId?: number): string;

export function setViewportCollapsedRanges(docKey: string, rangesJson: string, paneId?: number): string;

export function expandOrCollapseAllFolds(docKey: string, collapseAll: boolean, paneId?: number): string;

export function startProjectTextSearch(
  taskId: string,
  rootPath: string,
  query: string,
  caseSensitive: boolean,
  subDirOverride: string,
  maxResults: number
): Promise<string>;

export function navHistoryReset(projectId: string, historyJson: string): string;

export function navHistoryRecordJump(
  fromRelPath: string,
  fromLine: number,
  fromCol: number,
  fromTopLine: number,
  fromTopSubPx: number,
  toRelPath: string,
  toLine: number,
  toCol: number,
  toTopLine: number,
  toTopSubPx: number
): string;

export function navHistoryGoBack(): string;

export function navHistoryGoForward(): string;

export function navHistoryJumpToIndex(index: number): string;

export function navHistoryGetSnapshot(): string;

// ============================================================================
// Milestone M4: SQLite 3.55.0 WAL 2-Phase Semantic Indexer, Symbol Search (#3),
//               P0 (GDScript & C#) L3 Definition / Implementation / References
// ============================================================================

export function startProjectSemanticIndex(
  taskId: string,
  projectId: string,
  rootPath: string,
  filesDir: string,
  forceRebuild: boolean
): Promise<string>;

export function reindexSingleModifiedFile(
  projectId: string,
  rootPath: string,
  relFilePath: string,
  filesDir: string
): Promise<string>;

export function getProjectIndexStatus(projectId: string, filesDir: string): string;

export function searchProjectSymbols(
  projectId: string,
  filesDir: string,
  query: string,
  caseSensitive: boolean,
  maxResults: number
): Promise<string>;

export function querySemanticDefinition(
  projectId: string,
  rootPath: string,
  filesDir: string,
  relFilePath: string,
  line1Based: number,
  charCol0Based: number
): Promise<string>;

export function querySemanticImplementation(
  projectId: string,
  rootPath: string,
  filesDir: string,
  relFilePath: string,
  line1Based: number,
  charCol0Based: number
): Promise<string>;

export function querySemanticReferences(
  projectId: string,
  rootPath: string,
  filesDir: string,
  relFilePath: string,
  line1Based: number,
  charCol0Based: number
): Promise<string>;

// ============================================================================
// Phase 1 Git: Pure-Offline Read-Only Git, 2-Phase .git Sandbox Copy & Gutter Markers
// ============================================================================

export function measureDotGitDirectory(rootPath: string, earlyStopBytes: number): Promise<string>;

export function copyDotGitIntoSandboxProject(
  taskId: string,
  srcDirPath: string,
  targetProjectPath: string,
  maxTotalBytes: number,
  existingBytes: number
): Promise<string>;

export function gitIsRuntimeAvailable(): boolean;

export function gitInspectRepo(rootPath: string): Promise<string>;

export function gitListCommits(
  rootPath: string,
  refOrOid: string,
  relFilePath: string,
  skip: number,
  limit: number
): Promise<string>;

export function gitGetCommitDetail(rootPath: string, commitOid: string): Promise<string>;

export function gitDiffCommitFile(
  rootPath: string,
  commitOid: string,
  relPath: string,
  contextLines: number
): Promise<string>;

export function gitDiffRefs(
  rootPath: string,
  baseRefOrOid: string,
  targetRefOrOid: string,
  relPath: string,
  contextLines: number
): Promise<string>;

export function gitWorkingTreeStatus(rootPath: string, maxEntries: number): Promise<string>;

export function gitDiffWorkingFile(
  rootPath: string,
  relPath: string,
  contextLines: number
): Promise<string>;

export function setViewportGitGutterMarkers(docKey: string, markersJson: string, paneId?: number): void;

// ============================================================================
// Phase 2 Git (Tier 3): In-Memory Historical Blob Snapshot & Line-Level Blame
// ============================================================================

export function gitReadBlobAtCommit(
  rootPath: string,
  commitOid: string,
  relPath: string,
  maxBytes: number
): Promise<string>;

export function gitBlameFile(
  rootPath: string,
  revOrNull: string,
  relPath: string,
  maxCommits: number
): Promise<string>;
