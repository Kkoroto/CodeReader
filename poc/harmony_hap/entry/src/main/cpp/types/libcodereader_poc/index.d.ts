export interface CanvasEventPayload {
  type: string; // 'TAP' | 'CONTEXT_MENU' | 'SELECTION_READY' | 'CTRL_CLICK' | 'METRICS'
  line: number; // 1-based physical line
  col: number;  // 0-based Unicode char column
  byteOffset: number;
  xVp: number;
  yVp: number;
  token: string;
  hitChar: string;
  selectedText: string;
  metrics: string;
}

export function probeDirectoryPosix(dirPath: string, testWriteRejection: boolean): string;
export function extractZipSafely(zipPath: string, sandboxRoot: string, projectName: string, maxMb: number): string;
export function runPoc04Suite(scratchDir: string): Promise<string>;
export function inspectSingleFile(filePath: string): string;

export function registerCanvasEventCallback(cb: (ev: CanvasEventPayload) => void): void;
export function canvasLoadPrecisionSample(): string;
export function canvasLoadFileFromPath(filePath: string): string;
export function canvasLoadStressBuffer(sizeMb: number): Promise<string>;
export function canvasSetSoftWrap(enabled: boolean): string;
export function canvasAdjustFontSize(deltaPx: number): string;
export function canvasJumpToLine(line1Based: number): string;
