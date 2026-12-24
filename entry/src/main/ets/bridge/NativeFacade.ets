import json from '@ohos.util.json';
import * as nativeCore from 'libcodereader.so';
import {
  DocumentMetaModel,
  DocumentStructureModel,
  FoldMutationResult,
  FoldRangeItem,
  InFileSearchResult,
  IndexFileStatItem,
  NavHistoryEntryModel,
  NavHistorySnapshotModel,
  OutlineNodeModel,
  PersistedTabEntry,
  PreviewDocumentModel,
  ProjectDescriptor,
  ProjectIndexLifecycleState,
  ProjectIndexStatusModel,
  ProjectSearchMatchItem,
  ProjectSearchResultModel,
  ProjectSessionPayload,
  ProjectsRegistryPayload,
  SandboxProjectStatItem,
  SandboxStatsModel,
  SemanticIndexTaskResult,
  SemanticLocationModel,
  SemanticNavResponseModel,
  SymbolSearchItemModel,
  SymbolSearchResultModel,
  ViewportCanvasEvent,
  ViewportStateSnapshot
} from '../model/WorkspaceModels';

export interface InitSandboxResult {
  ok: boolean;
  cleanedStagingCount: number;
  cleanedSingleFilesCount: number;
}

export interface ConflictCheckResult {
  exists: boolean;
  suggestedRename: string;
}

export interface ProgressCallbackPayload {
  taskId: string;
  phase: string;
  filesDone: number;
  filesTotal: number;
  bytesDone: number;
  bytesTotal: number;
  currentFile: string;
}

export interface ImportTaskResult {
  ok: boolean;
  errorCode: string;
  message: string;
  projectPath: string;
  totalFiles: number;
  totalBytes: number;
}

export interface DirectoryEntryItem {
  name: string;
  relPath: string;
  isDir: boolean;
  isSymlink: boolean;
  sizeBytes: number;
  mtimeNs: string;
}

export interface DirectoryListResult {
  ok: boolean;
  entries: Array<DirectoryEntryItem>;
}

export interface FileStatResult {
  exists: boolean;
  isDir: boolean;
  sizeBytes: number;
  mtimeNs: string;
}

interface RawSandboxStatsJson {
  totalProjectsBytes?: number;
  totalIndexesBytes?: number;
  sandboxProjects?: Array<SandboxProjectStatItem>;
  indexFiles?: Array<IndexFileStatItem>;
}

interface RawRegistryJson {
  version?: number;
  lastActiveProjectId?: string;
  projects?: Array<ProjectDescriptor>;
}

interface RawSessionJson {
  version?: number;
  projectId?: string;
  activeTabRelPath?: string;
  fontSizeFp?: number;
  tabs?: Array<PersistedTabEntry>;
  navHistoryJson?: string;
}

interface RawPreviewJson {
  ok?: boolean;
  tier?: string;
  encoding?: string;
  hasEncodingWarning?: boolean;
  fileSizeBytes?: number;
  mtimeNs?: string;
  totalLines?: number;
  lines?: Array<string>;
  errorMessage?: string;
}

interface RawDocumentMetaJson {
  ok?: boolean;
  docKey?: string;
  tier?: string;
  encoding?: string;
  hasEncodingWarning?: boolean;
  fileSizeBytes?: number;
  mtimeNs?: string;
  totalLines?: number;
  maxLineBytes?: number;
  errorMessage?: string;
}

interface RawViewportStateJson {
  ok?: boolean;
  topPhysicalLine?: number;
  topLineSubPx?: number;
  scrollXPx?: number;
  activeLine?: number;
  totalLines?: number;
  fontSizeFp?: number;
  errorMessage?: string;
}

interface RawViewportCanvasEventJson {
  type?: string;
  docKey?: string;
  topPhysicalLine?: number;
  topLineSubPx?: number;
  scrollXPx?: number;
  activeLine?: number;
  fontSizeFp?: number;
  frameMs?: number;
  line?: number;
  col?: number;
  byteOffset?: number;
  xPx?: number;
  yPx?: number;
  token?: string;
  selectedText?: string;
  collapsedRanges?: Array<RawFoldRangeJson>;
}

interface RawFoldRangeJson {
  startLine?: number;
  endLine?: number;
}

interface RawOutlineNodeJson {
  id?: string;
  name?: string;
  detail?: string;
  kind?: string;
  startLine?: number;
  endLine?: number;
  startCol?: number;
  children?: Array<RawOutlineNodeJson>;
}

interface RawDocumentStructureJson {
  ok?: boolean;
  docKey?: string;
  language?: string;
  isDataFormat?: boolean;
  hasSyntaxError?: boolean;
  skippedLiteMode?: boolean;
  outline?: Array<RawOutlineNodeJson>;
  foldRanges?: Array<RawFoldRangeJson>;
}

interface RawFoldMutationJson {
  ok?: boolean;
  collapsedRanges?: Array<RawFoldRangeJson>;
}

interface RawProjectSearchItemJson {
  relPath?: string;
  line?: number;
  startCol?: number;
  endCol?: number;
  linePreview?: string;
  previewMatchStartCol?: number;
  previewMatchEndCol?: number;
}

interface RawProjectSearchResultJson {
  ok?: boolean;
  cancelled?: boolean;
  totalMatches?: number;
  matchedFiles?: number;
  truncated?: boolean;
  filesScanned?: number;
  items?: Array<RawProjectSearchItemJson>;
}

interface RawNavHistoryEntryJson {
  relPath?: string;
  line?: number;
  col?: number;
  topLine?: number;
  topLineSubPx?: number;
}

interface RawNavHistorySnapshotJson {
  ok?: boolean;
  canGoBack?: boolean;
  canGoForward?: boolean;
  cursor?: number;
  hasTarget?: boolean;
  target?: RawNavHistoryEntryJson | null;
  entries?: Array<RawNavHistoryEntryJson>;
}

interface RawInFileSearchJson {
  ok?: boolean;
  query?: string;
  caseSensitive?: boolean;
  totalMatches?: number;
  activeMatchIndex?: number;
  activeLine?: number;
  activeStartCol?: number;
  activeEndCol?: number;
}

interface RawSemanticIndexTaskJson {
  ok?: boolean;
  cancelled?: boolean;
  reusedCachedIndex?: boolean;
  indexedFiles?: number;
  totalFiles?: number;
  totalSymbols?: number;
  elapsedMs?: number;
}

interface RawProjectIndexStatusJson {
  ok?: boolean;
  projectId?: string;
  state?: string;
  percent?: number;
  indexedFiles?: number;
  totalFiles?: number;
  totalSymbols?: number;
}

interface RawSymbolSearchItemJson {
  name?: string;
  kind?: string;
  containerName?: string;
  signatureHint?: string;
  relPath?: string;
  line?: number;
  startCol?: number;
  endCol?: number;
}

interface RawSymbolSearchResultJson {
  ok?: boolean;
  indexReady?: boolean;
  indexPercent?: number;
  totalMatches?: number;
  items?: Array<RawSymbolSearchItemJson>;
}

interface RawSemanticLocationJson {
  relPath?: string;
  line?: number;
  startCol?: number;
  endCol?: number;
  kind?: string;
  containerName?: string;
  displayLabel?: string;
}

interface RawSemanticNavResponseJson {
  ok?: boolean;
  status?: string;
  symbolName?: string;
  userHintMessage?: string;
  locations?: Array<RawSemanticLocationJson>;
}

export class NativeFacade {
  public static initSandboxAndCleanOrphans(
    filesDir: string,
    cacheDir: string,
    tempDir: string
  ): InitSandboxResult {
    try {
      const raw: string = nativeCore.initSandboxAndCleanOrphans(filesDir, cacheDir, tempDir);
      const parsed: InitSandboxResult = json.parse(raw) as InitSandboxResult;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          cleanedStagingCount: parsed.cleanedStagingCount ?? 0,
          cleanedSingleFilesCount: parsed.cleanedSingleFilesCount ?? 0
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      cleanedStagingCount: 0,
      cleanedSingleFilesCount: 0
    };
  }

  public static getSandboxStorageStats(filesDir: string): SandboxStatsModel {
    try {
      const raw: string = nativeCore.getSandboxStorageStats(filesDir);
      const parsed: RawSandboxStatsJson = json.parse(raw) as RawSandboxStatsJson;
      if (parsed !== null) {
        return {
          totalProjectsBytes: parsed.totalProjectsBytes ?? 0,
          totalIndexesBytes: parsed.totalIndexesBytes ?? 0,
          sandboxProjects: parsed.sandboxProjects ?? [],
          indexFiles: parsed.indexFiles ?? []
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      totalProjectsBytes: 0,
      totalIndexesBytes: 0,
      sandboxProjects: [],
      indexFiles: []
    };
  }

  public static deleteSandboxProjectCopy(
    filesDir: string,
    projectFolderName: string,
    projectId: string
  ): boolean {
    try {
      return nativeCore.deleteSandboxProjectCopy(filesDir, projectFolderName, projectId);
    } catch (_e) {
      return false;
    }
  }

  public static clearProjectIndexCache(filesDir: string, projectId: string): boolean {
    try {
      return nativeCore.clearProjectIndexCache(filesDir, projectId);
    } catch (_e) {
      return false;
    }
  }

  public static clearAllOrphanCaches(filesDir: string, activeProjectIds: Array<string>): number {
    try {
      const idsJson: string = json.stringify(activeProjectIds as Object);
      return nativeCore.clearAllOrphanCaches(filesDir, idsJson);
    } catch (_e) {
      return 0;
    }
  }

  public static checkSandboxProjectConflict(
    filesDir: string,
    baseProjectName: string
  ): ConflictCheckResult {
    try {
      const raw: string = nativeCore.checkSandboxProjectConflict(filesDir, baseProjectName);
      const parsed: ConflictCheckResult = json.parse(raw) as ConflictCheckResult;
      if (parsed !== null) {
        return {
          exists: parsed.exists === true,
          suggestedRename: parsed.suggestedRename ?? `${baseProjectName} (2)`
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      exists: false,
      suggestedRename: `${baseProjectName} (2)`
    };
  }

  public static registerProgressCallback(cb: (payload: ProgressCallbackPayload) => void): void {
    nativeCore.registerProgressCallback((payloadJson: string) => {
      try {
        const parsed: ProgressCallbackPayload = json.parse(payloadJson) as ProgressCallbackPayload;
        if (parsed !== null) {
          cb({
            taskId: parsed.taskId ?? '',
            phase: parsed.phase ?? 'SCANNING',
            filesDone: parsed.filesDone ?? 0,
            filesTotal: parsed.filesTotal ?? 0,
            bytesDone: parsed.bytesDone ?? 0,
            bytesTotal: parsed.bytesTotal ?? 0,
            currentFile: parsed.currentFile ?? ''
          });
        }
      } catch (_e) {
        // Ignore malformed progress event
      }
    });
  }

  public static cancelBackgroundTask(taskId: string): boolean {
    try {
      return nativeCore.cancelBackgroundTask(taskId);
    } catch (_e) {
      return false;
    }
  }

  public static async startDirectoryCopyToSandbox(
    taskId: string,
    srcDirPath: string,
    filesDir: string,
    targetProjectName: string,
    maxBytes: number
  ): Promise<ImportTaskResult> {
    try {
      const raw: string = await nativeCore.startDirectoryCopyToSandbox(
        taskId,
        srcDirPath,
        filesDir,
        targetProjectName,
        maxBytes
      );
      const parsed: ImportTaskResult = json.parse(raw) as ImportTaskResult;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          errorCode: parsed.errorCode ?? 'IO_ERROR',
          message: parsed.message ?? '',
          projectPath: parsed.projectPath ?? '',
          totalFiles: parsed.totalFiles ?? 0,
          totalBytes: parsed.totalBytes ?? 0
        };
      }
    } catch (err) {
      const e: Error = err as Error;
      return {
        ok: false,
        errorCode: 'IO_ERROR',
        message: e.message,
        projectPath: '',
        totalFiles: 0,
        totalBytes: 0
      };
    }
    return {
      ok: false,
      errorCode: 'IO_ERROR',
      message: 'Failed to parse directory copy result',
      projectPath: '',
      totalFiles: 0,
      totalBytes: 0
    };
  }

  public static async startZipExtractToSandbox(
    taskId: string,
    zipFilePath: string,
    filesDir: string,
    targetProjectName: string,
    overwriteExisting: boolean,
    maxBytes: number
  ): Promise<ImportTaskResult> {
    try {
      const raw: string = await nativeCore.startZipExtractToSandbox(
        taskId,
        zipFilePath,
        filesDir,
        targetProjectName,
        overwriteExisting,
        maxBytes
      );
      const parsed: ImportTaskResult = json.parse(raw) as ImportTaskResult;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          errorCode: parsed.errorCode ?? 'IO_ERROR',
          message: parsed.message ?? '',
          projectPath: parsed.projectPath ?? '',
          totalFiles: parsed.totalFiles ?? 0,
          totalBytes: parsed.totalBytes ?? 0
        };
      }
    } catch (err) {
      const e: Error = err as Error;
      return {
        ok: false,
        errorCode: 'IO_ERROR',
        message: e.message,
        projectPath: '',
        totalFiles: 0,
        totalBytes: 0
      };
    }
    return {
      ok: false,
      errorCode: 'IO_ERROR',
      message: 'Failed to parse zip extract result',
      projectPath: '',
      totalFiles: 0,
      totalBytes: 0
    };
  }

  public static async listDirectoryZeroExclusion(
    rootPath: string,
    relDirPath: string
  ): Promise<DirectoryListResult> {
    try {
      const raw: string = await nativeCore.listDirectoryZeroExclusion(rootPath, relDirPath);
      const parsed: DirectoryListResult = json.parse(raw) as DirectoryListResult;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          entries: parsed.entries ?? []
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      entries: []
    };
  }

  public static statFileReadOnly(rootPath: string, relFilePath: string): FileStatResult {
    try {
      const raw: string = nativeCore.statFileReadOnly(rootPath, relFilePath);
      const parsed: FileStatResult = json.parse(raw) as FileStatResult;
      if (parsed !== null) {
        return {
          exists: parsed.exists === true,
          isDir: parsed.isDir === true,
          sizeBytes: parsed.sizeBytes ?? 0,
          mtimeNs: parsed.mtimeNs ?? '0'
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      exists: false,
      isDir: false,
      sizeBytes: 0,
      mtimeNs: '0'
    };
  }

  public static async readPreviewTextReadOnly(
    fullFilePath: string,
    maxPreviewBytes: number
  ): Promise<PreviewDocumentModel> {
    try {
      const raw: string = await nativeCore.readPreviewTextReadOnly(fullFilePath, maxPreviewBytes);
      const parsed: RawPreviewJson = json.parse(raw) as RawPreviewJson;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          tier: parsed.tier ?? 'NOT_FOUND',
          encoding: parsed.encoding ?? 'UTF-8',
          hasEncodingWarning: parsed.hasEncodingWarning === true,
          fileSizeBytes: parsed.fileSizeBytes ?? 0,
          mtimeNs: parsed.mtimeNs ?? '0',
          totalLines: parsed.totalLines ?? 0,
          lines: parsed.lines ?? [],
          errorMessage: parsed.errorMessage ?? ''
        };
      }
    } catch (err) {
      const e: Error = err as Error;
      return {
        ok: false,
        tier: 'NOT_FOUND',
        encoding: 'UTF-8',
        hasEncodingWarning: false,
        fileSizeBytes: 0,
        mtimeNs: '0',
        totalLines: 0,
        lines: [],
        errorMessage: e.message
      };
    }
    return {
      ok: false,
      tier: 'NOT_FOUND',
      encoding: 'UTF-8',
      hasEncodingWarning: false,
      fileSizeBytes: 0,
      mtimeNs: '0',
      totalLines: 0,
      lines: [],
      errorMessage: 'Failed to decode file preview'
    };
  }

  public static loadProjectsRegistry(filesDir: string): ProjectsRegistryPayload {
    try {
      const raw: string = nativeCore.loadProjectsRegistry(filesDir);
      if (raw.length > 0) {
        const parsed: RawRegistryJson = json.parse(raw) as RawRegistryJson;
        if (parsed !== null) {
          return {
            version: parsed.version ?? 1,
            lastActiveProjectId: parsed.lastActiveProjectId ?? '',
            projects: parsed.projects ?? []
          };
        }
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      version: 1,
      lastActiveProjectId: '',
      projects: []
    };
  }

  public static saveProjectsRegistry(
    filesDir: string,
    payload: ProjectsRegistryPayload
  ): boolean {
    try {
      const serialized: string = json.stringify(payload as Object);
      return nativeCore.saveProjectsRegistry(filesDir, serialized);
    } catch (_e) {
      return false;
    }
  }

  public static loadProjectSession(filesDir: string, projectId: string): ProjectSessionPayload {
    try {
      const raw: string = nativeCore.loadProjectSession(filesDir, projectId);
      if (raw.length > 0) {
        const parsed: RawSessionJson = json.parse(raw) as RawSessionJson;
        if (parsed !== null) {
          return {
            version: parsed.version ?? 1,
            projectId: parsed.projectId ?? projectId,
            activeTabRelPath: parsed.activeTabRelPath ?? '',
            fontSizeFp: parsed.fontSizeFp ?? 14,
            tabs: parsed.tabs ?? [],
            navHistoryJson: parsed.navHistoryJson ?? ''
          };
        }
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      version: 1,
      projectId: projectId,
      activeTabRelPath: '',
      fontSizeFp: 14,
      tabs: [],
      navHistoryJson: ''
    };
  }

  public static saveProjectSession(
    filesDir: string,
    projectId: string,
    session: ProjectSessionPayload
  ): boolean {
    try {
      const serialized: string = json.stringify(session as Object);
      return nativeCore.saveProjectSession(filesDir, projectId, serialized);
    } catch (_e) {
      return false;
    }
  }

  // ============================================================================
  // Milestone M2: DocumentBuffer, Viewport Canvas, Selection & In-File Search
  // ============================================================================

  private static parseViewportSnapshot(raw: string): ViewportStateSnapshot {
    try {
      const parsed: RawViewportStateJson = json.parse(raw) as RawViewportStateJson;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          topPhysicalLine: parsed.topPhysicalLine ?? 1,
          topLineSubPx: parsed.topLineSubPx ?? 0,
          scrollXPx: parsed.scrollXPx ?? 0,
          activeLine: parsed.activeLine ?? 1,
          totalLines: parsed.totalLines ?? 0,
          fontSizeFp: parsed.fontSizeFp ?? 14,
          errorMessage: parsed.errorMessage ?? ''
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      topPhysicalLine: 1,
      topLineSubPx: 0,
      scrollXPx: 0,
      activeLine: 1,
      totalLines: 0,
      fontSizeFp: 14,
      errorMessage: 'Failed to parse viewport state snapshot'
    };
  }

  private static parseInFileSearchResult(
    raw: string,
    fallbackQuery: string,
    fallbackCaseSensitive: boolean
  ): InFileSearchResult {
    try {
      const parsed: RawInFileSearchJson = json.parse(raw) as RawInFileSearchJson;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          query: parsed.query ?? fallbackQuery,
          caseSensitive: parsed.caseSensitive ?? fallbackCaseSensitive,
          totalMatches: parsed.totalMatches ?? 0,
          activeMatchIndex: parsed.activeMatchIndex ?? 0,
          activeLine: parsed.activeLine ?? 0,
          activeStartCol: parsed.activeStartCol ?? 0,
          activeEndCol: parsed.activeEndCol ?? 0
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      query: fallbackQuery,
      caseSensitive: fallbackCaseSensitive,
      totalMatches: 0,
      activeMatchIndex: 0,
      activeLine: 0,
      activeStartCol: 0,
      activeEndCol: 0
    };
  }

  public static async openDocumentBuffer(
    docKey: string,
    fullFilePath: string
  ): Promise<DocumentMetaModel> {
    try {
      const raw: string = await nativeCore.openDocumentBuffer(docKey, fullFilePath);
      const parsed: RawDocumentMetaJson = json.parse(raw) as RawDocumentMetaJson;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          docKey: parsed.docKey ?? docKey,
          tier: parsed.tier ?? 'NOT_FOUND',
          encoding: parsed.encoding ?? 'UTF-8',
          hasEncodingWarning: parsed.hasEncodingWarning === true,
          fileSizeBytes: parsed.fileSizeBytes ?? 0,
          mtimeNs: parsed.mtimeNs ?? '0',
          totalLines: parsed.totalLines ?? 0,
          maxLineBytes: parsed.maxLineBytes ?? 0,
          errorMessage: parsed.errorMessage ?? ''
        };
      }
    } catch (err) {
      const e: Error = err as Error;
      return {
        ok: false,
        docKey: docKey,
        tier: 'NOT_FOUND',
        encoding: 'UTF-8',
        hasEncodingWarning: false,
        fileSizeBytes: 0,
        mtimeNs: '0',
        totalLines: 0,
        maxLineBytes: 0,
        errorMessage: e.message
      };
    }
    return {
      ok: false,
      docKey: docKey,
      tier: 'NOT_FOUND',
      encoding: 'UTF-8',
      hasEncodingWarning: false,
      fileSizeBytes: 0,
      mtimeNs: '0',
      totalLines: 0,
      maxLineBytes: 0,
      errorMessage: 'Failed to parse openDocumentBuffer response'
    };
  }

  public static closeDocumentBuffer(docKey: string): boolean {
    try {
      return nativeCore.closeDocumentBuffer(docKey);
    } catch (_e) {
      return false;
    }
  }

  public static clearDocumentBuffersByPrefix(prefix: string): number {
    try {
      return nativeCore.clearDocumentBuffersByPrefix(prefix);
    } catch (_e) {
      return 0;
    }
  }

  public static registerViewportEventCallback(
    cb: (event: ViewportCanvasEvent) => void
  ): void {
    nativeCore.registerViewportEventCallback((eventJson: string) => {
      try {
        const parsed: RawViewportCanvasEventJson =
          json.parse(eventJson) as RawViewportCanvasEventJson;
        if (parsed !== null) {
          cb({
            type: parsed.type ?? '',
            docKey: parsed.docKey ?? '',
            topPhysicalLine: parsed.topPhysicalLine ?? 1,
            topLineSubPx: parsed.topLineSubPx ?? 0,
            scrollXPx: parsed.scrollXPx ?? 0,
            activeLine: parsed.activeLine ?? 1,
            fontSizeFp: parsed.fontSizeFp ?? 14,
            frameMs: parsed.frameMs ?? 0,
            line: parsed.line ?? 1,
            col: parsed.col ?? 0,
            byteOffset: parsed.byteOffset ?? 0,
            xPx: parsed.xPx ?? 0,
            yPx: parsed.yPx ?? 0,
            token: parsed.token ?? '',
            selectedText: parsed.selectedText ?? '',
            collapsedRanges: NativeFacade.sanitizeFoldRanges(parsed.collapsedRanges)
          });
        }
      } catch (_e) {
        // Ignore malformed viewport callback payload
      }
    });
  }

  public static bindViewportDocument(
    docKey: string,
    topPhysicalLine: number,
    topLineSubPx: number,
    scrollXPx: number,
    activeLine: number,
    softWrap: boolean,
    fontSizeFp: number,
    isDarkTheme: boolean,
    densityPxPerVp: number
  ): ViewportStateSnapshot {
    try {
      const raw: string = nativeCore.bindViewportDocument(
        docKey,
        topPhysicalLine,
        topLineSubPx,
        scrollXPx,
        activeLine,
        softWrap,
        fontSizeFp,
        isDarkTheme,
        densityPxPerVp
      );
      return NativeFacade.parseViewportSnapshot(raw);
    } catch (_e) {
      return NativeFacade.parseViewportSnapshot('');
    }
  }

  public static setViewportConfig(
    softWrap: boolean,
    fontSizeFp: number,
    isDarkTheme: boolean,
    densityPxPerVp: number
  ): ViewportStateSnapshot {
    try {
      const raw: string = nativeCore.setViewportConfig(
        softWrap,
        fontSizeFp,
        isDarkTheme,
        densityPxPerVp
      );
      return NativeFacade.parseViewportSnapshot(raw);
    } catch (_e) {
      return NativeFacade.parseViewportSnapshot('');
    }
  }

  public static scrollViewportByDelta(
    deltaXPx: number,
    deltaYPx: number
  ): ViewportStateSnapshot {
    try {
      const raw: string = nativeCore.scrollViewportByDelta(deltaXPx, deltaYPx);
      return NativeFacade.parseViewportSnapshot(raw);
    } catch (_e) {
      return NativeFacade.parseViewportSnapshot('');
    }
  }

  public static viewportGotoLine(line1Based: number): ViewportStateSnapshot {
    try {
      const raw: string = nativeCore.viewportGotoLine(line1Based);
      return NativeFacade.parseViewportSnapshot(raw);
    } catch (_e) {
      return NativeFacade.parseViewportSnapshot('');
    }
  }

  public static getViewportSelectionText(): string {
    try {
      return nativeCore.getViewportSelectionText();
    } catch (_e) {
      return '';
    }
  }

  public static clearViewportSelection(): void {
    try {
      nativeCore.clearViewportSelection();
    } catch (_e) {
      // Ignore native selection clear error
    }
  }

  public static async searchInActiveDocument(
    docKey: string,
    query: string,
    caseSensitive: boolean
  ): Promise<InFileSearchResult> {
    try {
      const raw: string = await nativeCore.searchInActiveDocument(
        docKey,
        query,
        caseSensitive
      );
      return NativeFacade.parseInFileSearchResult(raw, query, caseSensitive);
    } catch (_e) {
      return NativeFacade.parseInFileSearchResult('', query, caseSensitive);
    }
  }

  public static stepInFileSearchMatch(
    docKey: string,
    forward: boolean
  ): InFileSearchResult {
    try {
      const raw: string = nativeCore.stepInFileSearchMatch(docKey, forward);
      return NativeFacade.parseInFileSearchResult(raw, '', true);
    } catch (_e) {
      return NativeFacade.parseInFileSearchResult('', '', true);
    }
  }

  public static clearInFileSearch(docKey: string): void {
    try {
      nativeCore.clearInFileSearch(docKey);
    } catch (_e) {
      // Ignore native search clear error
    }
  }

  // ============================================================================
  // Milestone M3: Tree-sitter Structure & Outline, Code Folding,
  //               Full-Project Text Search & NavHistory Stack
  // ============================================================================

  private static sanitizeFoldRanges(
    rawRanges: Array<RawFoldRangeJson> | undefined
  ): Array<FoldRangeItem> {
    if (rawRanges === undefined) {
      return [];
    }
    const out: Array<FoldRangeItem> = [];
    for (let i = 0; i < rawRanges.length; i++) {
      const r: RawFoldRangeJson = rawRanges[i];
      out.push({
        startLine: r.startLine ?? 1,
        endLine: r.endLine ?? 1
      });
    }
    return out;
  }

  private static sanitizeOutlineNodes(
    rawNodes: Array<RawOutlineNodeJson> | undefined
  ): Array<OutlineNodeModel> {
    if (rawNodes === undefined) {
      return [];
    }
    const out: Array<OutlineNodeModel> = [];
    for (let i = 0; i < rawNodes.length; i++) {
      const n: RawOutlineNodeJson = rawNodes[i];
      out.push({
        id: n.id ?? `node_${i}`,
        name: n.name ?? '',
        detail: n.detail ?? '',
        kind: n.kind ?? '',
        startLine: n.startLine ?? 1,
        endLine: n.endLine ?? 1,
        startCol: n.startCol ?? 0,
        children: NativeFacade.sanitizeOutlineNodes(n.children)
      });
    }
    return out;
  }

  private static parseFoldMutationResult(raw: string): FoldMutationResult {
    try {
      const parsed: RawFoldMutationJson = json.parse(raw) as RawFoldMutationJson;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          collapsedRanges: NativeFacade.sanitizeFoldRanges(parsed.collapsedRanges)
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      collapsedRanges: []
    };
  }

  private static sanitizeNavHistoryEntry(
    raw: RawNavHistoryEntryJson | null | undefined
  ): NavHistoryEntryModel | null {
    if (raw === null || raw === undefined) {
      return null;
    }
    return {
      relPath: raw.relPath ?? '',
      line: raw.line ?? 1,
      col: raw.col ?? 0,
      topLine: raw.topLine ?? 1,
      topLineSubPx: raw.topLineSubPx ?? 0
    };
  }

  private static parseNavHistorySnapshot(raw: string): NavHistorySnapshotModel {
    try {
      if (raw.length > 0) {
        const parsed: RawNavHistorySnapshotJson = json.parse(raw) as RawNavHistorySnapshotJson;
        if (parsed !== null) {
          const outEntries: Array<NavHistoryEntryModel> = [];
          const rawEntries: Array<RawNavHistoryEntryJson> = parsed.entries ?? [];
          for (let i = 0; i < rawEntries.length; i++) {
            const item: NavHistoryEntryModel | null =
              NativeFacade.sanitizeNavHistoryEntry(rawEntries[i]);
            if (item !== null) {
              outEntries.push(item);
            }
          }
          return {
            ok: parsed.ok === true,
            canGoBack: parsed.canGoBack === true,
            canGoForward: parsed.canGoForward === true,
            cursor: parsed.cursor ?? -1,
            hasTarget: parsed.hasTarget === true,
            target: NativeFacade.sanitizeNavHistoryEntry(parsed.target),
            entries: outEntries
          };
        }
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      canGoBack: false,
      canGoForward: false,
      cursor: -1,
      hasTarget: false,
      target: null,
      entries: []
    };
  }

  public static async parseDocumentStructure(
    docKey: string,
    fileNameOrRelPath: string
  ): Promise<DocumentStructureModel> {
    try {
      const raw: string = await nativeCore.parseDocumentStructure(docKey, fileNameOrRelPath);
      const parsed: RawDocumentStructureJson = json.parse(raw) as RawDocumentStructureJson;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          docKey: parsed.docKey ?? docKey,
          language: parsed.language ?? '',
          isDataFormat: parsed.isDataFormat === true,
          hasSyntaxError: parsed.hasSyntaxError === true,
          skippedLiteMode: parsed.skippedLiteMode === true,
          outline: NativeFacade.sanitizeOutlineNodes(parsed.outline),
          foldRanges: NativeFacade.sanitizeFoldRanges(parsed.foldRanges)
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      docKey: docKey,
      language: '',
      isDataFormat: false,
      hasSyntaxError: false,
      skippedLiteMode: false,
      outline: [],
      foldRanges: []
    };
  }

  public static toggleViewportFoldAtLine(
    docKey: string,
    startLine1Based: number
  ): FoldMutationResult {
    try {
      const raw: string = nativeCore.toggleViewportFoldAtLine(docKey, startLine1Based);
      return NativeFacade.parseFoldMutationResult(raw);
    } catch (_e) {
      return { ok: false, collapsedRanges: [] };
    }
  }

  public static setViewportCollapsedRanges(
    docKey: string,
    ranges: Array<FoldRangeItem>
  ): FoldMutationResult {
    try {
      const rangesJson: string = json.stringify(ranges as Object);
      const raw: string = nativeCore.setViewportCollapsedRanges(docKey, rangesJson);
      return NativeFacade.parseFoldMutationResult(raw);
    } catch (_e) {
      return { ok: false, collapsedRanges: [] };
    }
  }

  public static expandOrCollapseAllFolds(
    docKey: string,
    collapseAll: boolean
  ): FoldMutationResult {
    try {
      const raw: string = nativeCore.expandOrCollapseAllFolds(docKey, collapseAll);
      return NativeFacade.parseFoldMutationResult(raw);
    } catch (_e) {
      return { ok: false, collapsedRanges: [] };
    }
  }

  public static async startProjectTextSearch(
    taskId: string,
    rootPath: string,
    query: string,
    caseSensitive: boolean,
    subDirOverride: string,
    maxResults: number
  ): Promise<ProjectSearchResultModel> {
    try {
      const raw: string = await nativeCore.startProjectTextSearch(
        taskId,
        rootPath,
        query,
        caseSensitive,
        subDirOverride,
        maxResults
      );
      const parsed: RawProjectSearchResultJson = json.parse(raw) as RawProjectSearchResultJson;
      if (parsed !== null) {
        const outItems: Array<ProjectSearchMatchItem> = [];
        const rawItems: Array<RawProjectSearchItemJson> = parsed.items ?? [];
        for (let i = 0; i < rawItems.length; i++) {
          const it: RawProjectSearchItemJson = rawItems[i];
          outItems.push({
            relPath: it.relPath ?? '',
            line: it.line ?? 1,
            startCol: it.startCol ?? 0,
            endCol: it.endCol ?? 0,
            linePreview: it.linePreview ?? '',
            previewMatchStartCol: it.previewMatchStartCol ?? 0,
            previewMatchEndCol: it.previewMatchEndCol ?? 0
          });
        }
        return {
          ok: parsed.ok === true,
          cancelled: parsed.cancelled === true,
          totalMatches: parsed.totalMatches ?? 0,
          matchedFiles: parsed.matchedFiles ?? 0,
          truncated: parsed.truncated === true,
          filesScanned: parsed.filesScanned ?? 0,
          items: outItems
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      cancelled: false,
      totalMatches: 0,
      matchedFiles: 0,
      truncated: false,
      filesScanned: 0,
      items: []
    };
  }

  public static navHistoryReset(
    projectId: string,
    historyJson: string
  ): NavHistorySnapshotModel {
    try {
      const raw: string = nativeCore.navHistoryReset(projectId, historyJson);
      return NativeFacade.parseNavHistorySnapshot(raw);
    } catch (_e) {
      return NativeFacade.parseNavHistorySnapshot('');
    }
  }

  public static navHistoryRecordJump(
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
  ): NavHistorySnapshotModel {
    try {
      const raw: string = nativeCore.navHistoryRecordJump(
        fromRelPath,
        fromLine,
        fromCol,
        fromTopLine,
        fromTopSubPx,
        toRelPath,
        toLine,
        toCol,
        toTopLine,
        toTopSubPx
      );
      return NativeFacade.parseNavHistorySnapshot(raw);
    } catch (_e) {
      return NativeFacade.parseNavHistorySnapshot('');
    }
  }

  public static navHistoryGoBack(): NavHistorySnapshotModel {
    try {
      const raw: string = nativeCore.navHistoryGoBack();
      return NativeFacade.parseNavHistorySnapshot(raw);
    } catch (_e) {
      return NativeFacade.parseNavHistorySnapshot('');
    }
  }

  public static navHistoryGoForward(): NavHistorySnapshotModel {
    try {
      const raw: string = nativeCore.navHistoryGoForward();
      return NativeFacade.parseNavHistorySnapshot(raw);
    } catch (_e) {
      return NativeFacade.parseNavHistorySnapshot('');
    }
  }

  public static navHistoryJumpToIndex(index: number): NavHistorySnapshotModel {
    try {
      const raw: string = nativeCore.navHistoryJumpToIndex(index);
      return NativeFacade.parseNavHistorySnapshot(raw);
    } catch (_e) {
      return NativeFacade.parseNavHistorySnapshot('');
    }
  }

  public static navHistoryGetSnapshot(): NavHistorySnapshotModel {
    try {
      const raw: string = nativeCore.navHistoryGetSnapshot();
      return NativeFacade.parseNavHistorySnapshot(raw);
    } catch (_e) {
      return NativeFacade.parseNavHistorySnapshot('');
    }
  }

  public static navHistoryGetRawJson(): string {
    try {
      return nativeCore.navHistoryGetSnapshot();
    } catch (_e) {
      return '';
    }
  }

  // ============================================================================
  // Milestone M4: SQLite Semantic Indexer, Symbol Search (#3) & Semantic Nav
  // ============================================================================

  private static parseSemanticIndexTaskResult(raw: string): SemanticIndexTaskResult {
    try {
      const parsed: RawSemanticIndexTaskJson = json.parse(raw) as RawSemanticIndexTaskJson;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          cancelled: parsed.cancelled === true,
          reusedCachedIndex: parsed.reusedCachedIndex === true,
          indexedFiles: parsed.indexedFiles ?? 0,
          totalFiles: parsed.totalFiles ?? 0,
          totalSymbols: parsed.totalSymbols ?? 0,
          elapsedMs: parsed.elapsedMs ?? 0
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      cancelled: false,
      reusedCachedIndex: false,
      indexedFiles: 0,
      totalFiles: 0,
      totalSymbols: 0,
      elapsedMs: 0
    };
  }

  private static normalizeIndexState(rawState: string | undefined): ProjectIndexLifecycleState {
    if (rawState === 'READY') {
      return 'READY';
    }
    if (rawState === 'INDEXING') {
      return 'INDEXING';
    }
    return 'IDLE';
  }

  private static parseSemanticLocations(
    rawLocs: Array<RawSemanticLocationJson> | undefined
  ): Array<SemanticLocationModel> {
    if (rawLocs === undefined) {
      return [];
    }
    const out: Array<SemanticLocationModel> = [];
    for (let i = 0; i < rawLocs.length; i++) {
      const loc: RawSemanticLocationJson = rawLocs[i];
      out.push({
        relPath: loc.relPath ?? '',
        line: loc.line ?? 1,
        startCol: loc.startCol ?? 0,
        endCol: loc.endCol ?? 0,
        kind: loc.kind ?? '',
        containerName: loc.containerName ?? '',
        displayLabel: loc.displayLabel ?? ''
      });
    }
    return out;
  }

  private static parseSemanticNavResponse(raw: string): SemanticNavResponseModel {
    try {
      const parsed: RawSemanticNavResponseJson = json.parse(raw) as RawSemanticNavResponseJson;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          status: parsed.status ?? 'NOT_FOUND',
          symbolName: parsed.symbolName ?? '',
          userHintMessage: parsed.userHintMessage ?? '',
          locations: NativeFacade.parseSemanticLocations(parsed.locations)
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      status: 'ERROR',
      symbolName: '',
      userHintMessage: '无法在静态分析阶段确证该符号目标',
      locations: []
    };
  }

  public static async startProjectSemanticIndex(
    taskId: string,
    projectId: string,
    rootPath: string,
    filesDir: string,
    forceRebuild: boolean
  ): Promise<SemanticIndexTaskResult> {
    try {
      const raw: string = await nativeCore.startProjectSemanticIndex(
        taskId,
        projectId,
        rootPath,
        filesDir,
        forceRebuild
      );
      return NativeFacade.parseSemanticIndexTaskResult(raw);
    } catch (_e) {
      return NativeFacade.parseSemanticIndexTaskResult('');
    }
  }

  public static async reindexSingleModifiedFile(
    projectId: string,
    rootPath: string,
    relFilePath: string,
    filesDir: string
  ): Promise<SemanticIndexTaskResult> {
    try {
      const raw: string = await nativeCore.reindexSingleModifiedFile(
        projectId,
        rootPath,
        relFilePath,
        filesDir
      );
      return NativeFacade.parseSemanticIndexTaskResult(raw);
    } catch (_e) {
      return NativeFacade.parseSemanticIndexTaskResult('');
    }
  }

  public static getProjectIndexStatus(
    projectId: string,
    filesDir: string
  ): ProjectIndexStatusModel {
    try {
      const raw: string = nativeCore.getProjectIndexStatus(projectId, filesDir);
      const parsed: RawProjectIndexStatusJson = json.parse(raw) as RawProjectIndexStatusJson;
      if (parsed !== null) {
        return {
          ok: parsed.ok === true,
          projectId: parsed.projectId ?? projectId,
          state: NativeFacade.normalizeIndexState(parsed.state),
          percent: parsed.percent ?? 0,
          indexedFiles: parsed.indexedFiles ?? 0,
          totalFiles: parsed.totalFiles ?? 0,
          totalSymbols: parsed.totalSymbols ?? 0,
          activeTaskId: ''
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      projectId: projectId,
      state: 'IDLE',
      percent: 0,
      indexedFiles: 0,
      totalFiles: 0,
      totalSymbols: 0,
      activeTaskId: ''
    };
  }

  public static async searchProjectSymbols(
    projectId: string,
    filesDir: string,
    query: string,
    caseSensitive: boolean,
    maxResults: number
  ): Promise<SymbolSearchResultModel> {
    try {
      const raw: string = await nativeCore.searchProjectSymbols(
        projectId,
        filesDir,
        query,
        caseSensitive,
        maxResults
      );
      const parsed: RawSymbolSearchResultJson = json.parse(raw) as RawSymbolSearchResultJson;
      if (parsed !== null) {
        const outItems: Array<SymbolSearchItemModel> = [];
        const rawItems: Array<RawSymbolSearchItemJson> = parsed.items ?? [];
        for (let i = 0; i < rawItems.length; i++) {
          const it: RawSymbolSearchItemJson = rawItems[i];
          outItems.push({
            name: it.name ?? '',
            kind: it.kind ?? '',
            containerName: it.containerName ?? '',
            signatureHint: it.signatureHint ?? '',
            relPath: it.relPath ?? '',
            line: it.line ?? 1,
            startCol: it.startCol ?? 0,
            endCol: it.endCol ?? 0
          });
        }
        return {
          ok: parsed.ok === true,
          indexReady: parsed.indexReady === true,
          indexPercent: parsed.indexPercent ?? 0,
          totalMatches: parsed.totalMatches ?? 0,
          items: outItems
        };
      }
    } catch (_e) {
      // Fallback handled below
    }
    return {
      ok: false,
      indexReady: false,
      indexPercent: 0,
      totalMatches: 0,
      items: []
    };
  }

  public static async querySemanticDefinition(
    projectId: string,
    rootPath: string,
    filesDir: string,
    relFilePath: string,
    line1Based: number,
    charCol0Based: number
  ): Promise<SemanticNavResponseModel> {
    try {
      const raw: string = await nativeCore.querySemanticDefinition(
        projectId,
        rootPath,
        filesDir,
        relFilePath,
        line1Based,
        charCol0Based
      );
      return NativeFacade.parseSemanticNavResponse(raw);
    } catch (_e) {
      return NativeFacade.parseSemanticNavResponse('');
    }
  }

  public static async querySemanticImplementation(
    projectId: string,
    rootPath: string,
    filesDir: string,
    relFilePath: string,
    line1Based: number,
    charCol0Based: number
  ): Promise<SemanticNavResponseModel> {
    try {
      const raw: string = await nativeCore.querySemanticImplementation(
        projectId,
        rootPath,
        filesDir,
        relFilePath,
        line1Based,
        charCol0Based
      );
      return NativeFacade.parseSemanticNavResponse(raw);
    } catch (_e) {
      return NativeFacade.parseSemanticNavResponse('');
    }
  }

  public static async querySemanticReferences(
    projectId: string,
    rootPath: string,
    filesDir: string,
    relFilePath: string,
    line1Based: number,
    charCol0Based: number
  ): Promise<SemanticNavResponseModel> {
    try {
      const raw: string = await nativeCore.querySemanticReferences(
        projectId,
        rootPath,
        filesDir,
        relFilePath,
        line1Based,
        charCol0Based
      );
      return NativeFacade.parseSemanticNavResponse(raw);
    } catch (_e) {
      return NativeFacade.parseSemanticNavResponse('');
    }
  }
}
