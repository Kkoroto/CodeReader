import UIAbility from '@ohos.app.ability.UIAbility';
import AbilityConstant from '@ohos.app.ability.AbilityConstant';
import Want from '@ohos.app.ability.Want';
import window from '@ohos.window';
import fs from '@ohos.file.fs';
import * as nativePoc from 'libcodereader_poc.so';

function cleanSingleFilesDir(tempRoot: string): number {
  const targetDir: string = tempRoot + '/single_files';
  try {
    if (fs.accessSync(targetDir)) {
      fs.rmdirSync(targetDir);
    }
    fs.mkdirSync(targetDir);
    return 0;
  } catch (_e) {
    return -1;
  }
}

function extractFileNameFromUri(uri: string): string {
  const decoded: string = decodeURIComponent(uri);
  const slashIdx: number = decoded.lastIndexOf('/');
  if (slashIdx >= 0 && slashIdx + 1 < decoded.length) {
    return decoded.substring(slashIdx + 1);
  }
  return 'external_file.txt';
}

export default class EntryAbility extends UIAbility {
  private handleIncomingWant(want: Want, triggerMode: string): void {
    const uri: string = want.uri ?? '';
    if (uri.length === 0) {
      return;
    }

    const singleRoot: string = this.context.tempDir + '/single_files';
    try {
      if (!fs.accessSync(singleRoot)) {
        fs.mkdirSync(singleRoot);
      }
      const sessionDir: string = singleRoot + '/sess_' + Date.now().toString();
      fs.mkdirSync(sessionDir);
      const fileName: string = extractFileNameFromUri(uri);
      const destPath: string = sessionDir + '/' + fileName;

      // Strict READ_ONLY open on incoming system file manager URI
      const srcFile: fs.File = fs.openSync(uri, fs.OpenMode.READ_ONLY);
      const dstFile: fs.File = fs.openSync(destPath, fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC);
      const buf: ArrayBuffer = new ArrayBuffer(65536);
      let totalCopied: number = 0;
      const maxSingleBytes: number = 50 * 1024 * 1024;
      let exceeded: boolean = false;

      while (true) {
        const nRead: number = fs.readSync(srcFile.fd, buf);
        if (nRead <= 0) {
          break;
        }
        totalCopied += nRead;
        if (totalCopied > maxSingleBytes) {
          exceeded = true;
          break;
        }
        fs.writeSync(dstFile.fd, buf, { length: nRead });
      }
      fs.closeSync(srcFile);
      fs.closeSync(dstFile);

      if (exceeded) {
        fs.rmdirSync(sessionDir);
        AppStorage.setOrCreate<string>('poc02_status',
          `[${triggerMode}] 单文件超过 50 MB 上限已拦截并清理临时目录\nURI: ${uri}`);
        AppStorage.setOrCreate<string>('poc02_temp_path', '');
      } else {
        const inspectOut: string = nativePoc.inspectSingleFile(destPath);
        const report: string =
          `[POC-02 触发成功: ${triggerMode}]\n` +
          `• Action: ${want.action ?? 'N/A'}\n` +
          `• Type: ${want.type ?? 'N/A'}\n` +
          `• 原始 URI (只读打开零修改): ${uri}\n` +
          `• 临时沙箱副本: ${destPath} (${totalCopied} bytes)\n` +
          `• 原生解码与解析检验: ${inspectOut}`;
        AppStorage.setOrCreate<string>('poc02_status', report);
        AppStorage.setOrCreate<string>('poc02_temp_path', destPath);
      }
      AppStorage.setOrCreate<number>('active_tab', 1);
    } catch (err) {
      const eObj: Error = err as Error;
      AppStorage.setOrCreate<string>('poc02_status',
        `[${triggerMode}] 读取外部单文件异常: ${eObj.message}\nURI: ${uri}`);
      AppStorage.setOrCreate<number>('active_tab', 1);
    }
  }

  onCreate(want: Want, _launchParam: AbilityConstant.LaunchParam): void {
    cleanSingleFilesDir(this.context.tempDir);
    AppStorage.setOrCreate<number>('active_tab', 0);
    AppStorage.setOrCreate<string>('poc02_status',
      '等待从系统「文件管理」选择 .gd / .json5 / .json / .cs / .rs / .cpp / .py 文件 →「其他应用打开 / CodeReader PoC」...\n（提示：点击下方按钮可一键导出 7 种扩展名测试样本到系统目录）');
    AppStorage.setOrCreate<string>('poc02_temp_path', '');
    this.handleIncomingWant(want, 'COLD_START_ON_CREATE');
  }

  onNewWant(want: Want, _launchParam: AbilityConstant.LaunchParam): void {
    this.handleIncomingWant(want, 'HOT_LAUNCH_ON_NEW_WANT');
  }

  onWindowStageCreate(windowStage: window.WindowStage): void {
    windowStage.loadContent('pages/Index');
  }
}
