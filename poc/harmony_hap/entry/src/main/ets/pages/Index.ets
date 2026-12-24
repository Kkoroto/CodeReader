import common from '@ohos.app.ability.common';
import picker from '@ohos.file.picker';
import fs from '@ohos.file.fs';
import fileUri from '@ohos.file.fileuri';
import fileShare from '@ohos.fileshare';
import preferences from '@ohos.data.preferences';
import deviceInfo from '@ohos.deviceInfo';
import pasteboard from '@ohos.pasteboard';
import { BusinessError } from '@ohos.base';
import * as nativePoc from 'libcodereader_poc.so';

interface SampleFileSpec {
  name: string;
  content: string;
}

@Entry
@Component
struct Index {
  @StorageLink('active_tab') activeTab: number = 0;
  @StorageLink('poc02_status') poc02Status: string = '';
  @StorageLink('poc02_temp_path') poc02TempPath: string = '';

  @State deviceHeader: string = '';
  @State syscapFolderSelect: boolean = false;
  @State syscapFolderAuth: boolean = false;

  // POC-01 states
  @State selectedFolderUri: string = '';
  @State selectedFolderPath: string = '';
  @State poc01Log: string = '尚未执行目录选择。请依次测试：①选择文件夹 → ②持久化只读授权 → (杀进程重开) → ③冷启动恢复激活，或测试 ④.zip 安全导入沙箱。';

  // POC-03 states
  @State softWrapEnabled: boolean = false;
  @State poc03Banner: string = '等待触控或键鼠交互（单击同词高亮 / 长按350ms弹菜单 / 长按拖动自由选区 / 双指缩放 / 0次弹软键盘）';
  @State poc03Perf: string = '默认已加载 Tab + 中文 + CRLF 精准坐标样本';
  @State showContextOverlay: boolean = false;
  @State overlayX: number = 40;
  @State overlayY: number = 80;
  @State overlayToken: string = '';
  @State overlayPosLabel: string = '';
  @State pendingCopyText: string = '';

  // POC-04 states
  @State poc04Running: boolean = false;
  @State poc04Log: string = '点击下方按钮在当前 arm64-v8a 真机上运行完整 POC-04 原生测试套件（minizip-ng 七重恶意归档拦截 + Tree-sitter 四语言容错大纲 + SQLite 3.55.0 WAL 20万符号并发读写 + 严格解码与 Tab/UTF-16 0误差列映射）。';

  private prefStore: preferences.Preferences | null = null;

  aboutToAppear(): void {
    this.syscapFolderSelect = canIUse('SystemCapability.FileManagement.UserFileService.FolderSelection');
    this.syscapFolderAuth = canIUse('SystemCapability.FileManagement.AppFileService.FolderAuthorization');
    this.deviceHeader =
      `设备: ${deviceInfo.marketName} (${deviceInfo.deviceType}) | OS: ${deviceInfo.osFullName} | SDK API: ${deviceInfo.sdkApiVersion}`;

    const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
    try {
      this.prefStore = preferences.getPreferencesSync(ctx, { name: 'codereader_poc_prefs' });
      const savedUri: string = this.prefStore.getSync('persisted_folder_uri', '') as string;
      if (savedUri.length > 0) {
        this.selectedFolderUri = savedUri;
        this.selectedFolderPath = new fileUri.FileUri(savedUri).path;
        this.poc01Log = `检测到上次保存的目录 URI:\n${savedUri}\n可直接点击「③ 冷启动激活授权并 C++ 只读重扫」验证跨重启持久化！`;
      }
    } catch (_e) {
      // ignore preferences init failure
    }

    nativePoc.registerCanvasEventCallback((ev: nativePoc.CanvasEventPayload) => {
      if (ev.type === 'TAP') {
        this.showContextOverlay = false;
        this.pendingCopyText = ev.token;
        this.poc03Banner =
          `[单击命中] 物理行=${ev.line}, 字符列=${ev.col}, 字节偏移=${ev.byteOffset}, 命中字符='${ev.hitChar}', 同词高亮='${ev.token}'`;
      } else if (ev.type === 'CTRL_CLICK') {
        this.showContextOverlay = false;
        this.poc03Banner =
          `[Ctrl+左键跳定义] 行=${ev.line}, 列=${ev.col}, 目标符号='${ev.token}'`;
      } else if (ev.type === 'CONTEXT_MENU') {
        const uiCtx = this.getUIContext();
        this.overlayX = Math.max(12, Math.min(uiCtx.px2vp(ev.xVp), 240));
        this.overlayY = Math.max(12, Math.min(uiCtx.px2vp(ev.yVp), 220));
        this.overlayToken = ev.token.length > 0 ? ev.token : '(非标识符位置)';
        this.overlayPosLabel = `L${ev.line}:C${ev.col}`;
        this.pendingCopyText = ev.selectedText.length > 0 ? ev.selectedText : ev.token;
        this.showContextOverlay = true;
        this.poc03Banner =
          `[长按/右键菜单] L${ev.line}:C${ev.col} 符号='${this.overlayToken}' (软键盘弹出次数: 0)`;
      } else if (ev.type === 'DRAG_SELECTING') {
        if (this.showContextOverlay) {
          this.showContextOverlay = false;
        }
        this.poc03Banner = `[自由拖选中...] 当前游标 -> 行=${ev.line}, 列=${ev.col}`;
      } else if (ev.type === 'SELECTION_READY') {
        this.showContextOverlay = false;
        this.pendingCopyText = ev.selectedText;
        const preview: string = ev.selectedText.length > 36
          ? (ev.selectedText.substring(0, 36).replace(/\n/g, '↵') + '...')
          : ev.selectedText.replace(/\n/g, '↵');
        this.poc03Banner = `[选区完成: ${ev.selectedText.length} 字符] "${preview}" → 点击右侧「复制选区」写入剪贴板`;
      } else if (ev.type === 'METRICS') {
        this.poc03Perf = ev.metrics;
      }
    });
  }

  private copyToClipboard(text: string, toastPrefix: string): void {
    if (text.length === 0) {
      return;
    }
    try {
      const data: pasteboard.PasteData = pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, text);
      pasteboard.getSystemPasteboard().setData(data);
      this.poc03Banner = `${toastPrefix}: 已复制 ${text.length} 字符到系统剪贴板`;
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      this.poc03Banner = `复制失败: code=${e.code} ${e.message}`;
    }
  }

  // ---- POC-01 Actions ----
  private async selectFolderAndProbe(): Promise<void> {
    const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
    try {
      const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(ctx);
      const opts: picker.DocumentSelectOptions = new picker.DocumentSelectOptions();
      opts.selectMode = picker.DocumentSelectMode.FOLDER;
      opts.maxSelectNumber = 1;
      const uris: Array<string> = await docPicker.select(opts);
      if (!uris || uris.length === 0) {
        this.poc01Log = '[POC-01] 用户取消了目录选择。';
        return;
      }
      this.selectedFolderUri = uris[0];
      this.selectedFolderPath = new fileUri.FileUri(this.selectedFolderUri).path;
      if (this.prefStore !== null) {
        this.prefStore.putSync('persisted_folder_uri', this.selectedFolderUri);
        this.prefStore.flush();
      }
      const probeSummary: string = nativePoc.probeDirectoryPosix(this.selectedFolderPath, true);
      this.poc01Log =
        `[POC-01 ① 目录选择成功]\n• URI: ${this.selectedFolderUri}\n• 映射路径: ${this.selectedFolderPath}\n` +
        `• C++ POSIX 只读穿透与写拒绝实测:\n  ${probeSummary}`;
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      this.poc01Log =
        `[POC-01 ① 目录选择异常/受限]\ncode=${e.code}, message=${e.message}\n(若手机 ROM 不支持 FOLDER 选择，即触发 PRD 注2 .zip 导入降级路径)`;
    }
  }

  private async persistFolderReadOnly(): Promise<void> {
    if (this.selectedFolderUri.length === 0) {
      this.poc01Log = '请先执行「① 选择文件夹」获取目录 URI。';
      return;
    }
    try {
      const policy: fileShare.PolicyInfo = {
        uri: this.selectedFolderUri,
        operationMode: fileShare.OperationMode.READ_MODE
      };
      await fileShare.persistPermission([policy]);
      this.poc01Log += `\n\n[POC-01 ② persistPermission(READ_MODE) 成功]\n可彻底划掉应用后台重启，再点「③ 冷启动激活」验证！`;
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      this.poc01Log +=
        `\n\n[POC-01 ② persistPermission 拒绝/不支持]\ncode=${e.code}, message=${e.message}\n(code 801=设备不支持持久化目录授权; code 201=签名未带 FILE_ACCESS_PERSIST ACL → 触发 Pad/手机沙箱复制降级策略)`;
    }
  }

  private async activatePersistedFolderAndReprobe(): Promise<void> {
    if (this.selectedFolderUri.length === 0) {
      this.poc01Log = '无已保存的目录 URI，请先执行 ① 和 ②。';
      return;
    }
    try {
      const policy: fileShare.PolicyInfo = {
        uri: this.selectedFolderUri,
        operationMode: fileShare.OperationMode.READ_MODE
      };
      await fileShare.activatePermission([policy]);
      const probeSummary: string = nativePoc.probeDirectoryPosix(this.selectedFolderPath, true);
      this.poc01Log =
        `[POC-01 ③ 冷启动 activatePermission(READ_MODE) 成功!]\n• URI: ${this.selectedFolderUri}\n` +
        `• 重启后 C++ POSIX 只读穿透复测:\n  ${probeSummary}`;
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      this.poc01Log =
        `[POC-01 ③ activatePermission 失败]\ncode=${e.code}, message=${e.message}`;
    }
  }

  private async importZipToSandboxTest(): Promise<void> {
    const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
    try {
      const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(ctx);
      const opts: picker.DocumentSelectOptions = new picker.DocumentSelectOptions();
      opts.maxSelectNumber = 1;
      opts.fileSuffixFilters = ['.zip'];
      const uris: Array<string> = await docPicker.select(opts);
      if (!uris || uris.length === 0) {
        return;
      }
      // Stream selected external .zip via READ_ONLY fd to temp file then run minizip-ng 7-guard atomic extractor
      const tempZip: string = ctx.tempDir + '/import_test.zip';
      const src: fs.File = fs.openSync(uris[0], fs.OpenMode.READ_ONLY);
      const dst: fs.File = fs.openSync(tempZip, fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC);
      const buf: ArrayBuffer = new ArrayBuffer(65536);
      while (true) {
        const n: number = fs.readSync(src.fd, buf);
        if (n <= 0) break;
        fs.writeSync(dst.fd, buf, { length: n });
      }
      fs.closeSync(src);
      fs.closeSync(dst);

      const sandboxProjects: string = ctx.filesDir + '/projects';
      const maxMb: number = deviceInfo.deviceType === 'phone' ? 500 : 2048;
      const out: string = nativePoc.extractZipSafely(tempZip, sandboxProjects, 'ZipSandboxDemo', maxMb);
      fs.unlinkSync(tempZip);
      const probeOut: string = nativePoc.probeDirectoryPosix(sandboxProjects + '/ZipSandboxDemo', false);
      this.poc01Log = `[POC-01/04 ④ .zip 安全导入私有沙箱实测]\n• 解压结果: ${out}\n• 沙箱目录扫描: ${probeOut}`;
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      this.poc01Log = `[.zip 导入异常] code=${e.code}, message=${e.message}`;
    }
  }

  // ---- POC-02 Helper: Export 7 sample source files for File Manager "Open With" test ----
  private async exportSampleFilesForFileManager(): Promise<void> {
    const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
    const samples: Array<SampleFileSpec> = [
      { name: 'poc_sample.gd', content: 'class_name EnemyAI\nextends Node2D\nsignal alerted(target_id: int)\nfunc tick(dt: float) -> void:\n\tpass\n' },
      { name: 'poc_sample.json5', content: '{\n  // JSON5 custom UTD test\n  appName: \'CodeReader\',\n  apiLevel: 26,\n  trailingComma: [1, 2, 3,],\n}\n' },
      { name: 'poc_sample.json', content: '{\n  "bundleName": "com.koroto.ohcodereader",\n  "offlineOnly": true\n}\n' },
      { name: 'poc_sample.cs', content: 'namespace Demo;\npublic partial class InventoryService {\n    public int Capacity { get; set; } = 64;\n}\n' },
      { name: 'poc_sample.rs', content: 'pub trait SymbolIndex {\n    fn lookup(&self, key: &str) -> Option<u32>;\n}\n' },
      { name: 'poc_sample.cpp', content: '#include <cstdint>\nint32_t compute_offset(int32_t line, int32_t col) { return line * 100 + col; }\n' },
      { name: 'poc_sample.py', content: 'class ProjectScanner:\n    def scan_root(self, root: str) -> list[str]:\n        return [root]\n' }
    ];
    try {
      const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(ctx);
      const saveOpts: picker.DocumentSaveOptions = new picker.DocumentSaveOptions();
      saveOpts.newFileNames = samples.map((s: SampleFileSpec) => s.name);
      const savedUris: Array<string> = await docPicker.save(saveOpts);
      let writtenCount: number = 0;
      for (let i = 0; i < savedUris.length && i < samples.length; i++) {
        const f: fs.File = fs.openSync(savedUris[i], fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC);
        fs.writeSync(f.fd, samples[i].content);
        fs.closeSync(f);
        writtenCount++;
      }
      this.poc02Status =
        `已成功导出 ${writtenCount} 个多语言测试文件（.gd / .json5 / .json / .cs / .rs / .cpp / .py）！\n` +
        `现在请切到系统「文件管理」，点击刚保存的文件选择「打开方式 → CodeReader PoC」，验证冷/热拉起与只读临时沙箱复制。`;
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      this.poc02Status = `导出样本文件取消或失败: code=${e.code}, ${e.message}`;
    }
  }

  private closeSingleFileAndCleanTemp(): void {
    const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
    const singleRoot: string = ctx.tempDir + '/single_files';
    try {
      if (fs.accessSync(singleRoot)) {
        fs.rmdirSync(singleRoot);
      }
      fs.mkdirSync(singleRoot);
      const leftovers: Array<string> = fs.listFileSync(singleRoot);
      this.poc02TempPath = '';
      this.poc02Status = `[单文件会话已关闭] 临时沙箱目录已物理清空，残留文件数 = ${leftovers.length} (期望: 0)`;
    } catch (err) {
      const e: BusinessError = err as BusinessError;
      this.poc02Status = `清理临时目录异常: ${e.message}`;
    }
  }

  // ---- POC-04 Action ----
  private async executePoc04OnDevice(): Promise<void> {
    if (this.poc04Running) {
      return;
    }
    this.poc04Running = true;
    this.poc04Log = '正在 arm64-v8a 后台线程执行 POC-04 四大测试组（含 200,000 条 SQLite WAL 并发写入与查询压测）...';
    const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
    const out: string = await nativePoc.runPoc04Suite(ctx.tempDir + '/poc04_device_run');
    this.poc04Log = out;
    this.poc04Running = false;
  }

  private copyFullDeviceDiagnosticReport(): void {
    const fullReport: string =
      `=== CodeReader Stage 2.5 真机实测报告 ===\n` +
      `${this.deviceHeader}\n` +
      `FolderSelection syscap: ${this.syscapFolderSelect}\n` +
      `FolderAuthorization syscap: ${this.syscapFolderAuth}\n\n` +
      `--- [POC-01] ---\n${this.poc01Log}\n\n` +
      `--- [POC-02] ---\n${this.poc02Status}\n\n` +
      `--- [POC-03] ---\n${this.poc03Perf}\n${this.poc03Banner}\n\n` +
      `--- [POC-04] ---\n${this.poc04Log}\n`;
    this.copyToClipboard(fullReport, '完整真机实测报告已复制');
    this.poc04Log = '[已复制全套 POC-01~04 真机报告至剪贴板，可直接粘贴反馈！]\n\n' + this.poc04Log;
  }

  build() {
    Column() {
      // Top Device & Syscap Telemetry Bar
      Column({ space: 4 }) {
        Row() {
          Text('CodeReader Stage 2.5 真机技术验证台')
            .fontSize(16)
            .fontWeight(FontWeight.Bold)
            .fontColor('#F8FAFC')
          Blank()
          Button('复制全套报告')
            .height(28)
            .fontSize(12)
            .backgroundColor('#0284C7')
            .onClick(() => {
              this.copyFullDeviceDiagnosticReport();
            })
        }
        .width('100%')

        Text(`${this.deviceHeader} | FolderSelect=${this.syscapFolderSelect} | FolderPersist=${this.syscapFolderAuth}`)
          .fontSize(11)
          .fontColor('#94A3B8')
          .width('100%')
      }
      .width('100%')
      .padding({ left: 12, right: 12, top: 8, bottom: 8 })
      .backgroundColor('#161D27')

      // 4-Tab Switcher
      Row({ space: 6 }) {
        Button('POC-01 目录/授权')
          .layoutWeight(1)
          .height(34)
          .fontSize(12)
          .backgroundColor(this.activeTab === 0 ? '#2563EB' : '#1E293B')
          .onClick(() => { this.activeTab = 0; })
        Button('POC-02 UTD单文件')
          .layoutWeight(1)
          .height(34)
          .fontSize(12)
          .backgroundColor(this.activeTab === 1 ? '#2563EB' : '#1E293B')
          .onClick(() => { this.activeTab = 1; })
        Button('POC-03 自绘画布')
          .layoutWeight(1)
          .height(34)
          .fontSize(12)
          .backgroundColor(this.activeTab === 2 ? '#2563EB' : '#1E293B')
          .onClick(() => { this.activeTab = 2; })
        Button('POC-04 原生套件')
          .layoutWeight(1)
          .height(34)
          .fontSize(12)
          .backgroundColor(this.activeTab === 3 ? '#2563EB' : '#1E293B')
          .onClick(() => { this.activeTab = 3; })
      }
      .width('100%')
      .padding({ left: 10, right: 10, top: 6, bottom: 6 })
      .backgroundColor('#0F141B')

      // Active Tab Content
      if (this.activeTab === 0) {
        Scroll() {
          Column({ space: 10 }) {
            Text('POC-01：目录选择、持久化只读授权与 C++ POSIX 只读验证')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor('#38BDF8')
              .width('100%')

            Row({ space: 8 }) {
              Button('① 选择文件夹 + POSIX探测')
                .layoutWeight(1)
                .height(38)
                .fontSize(12)
                .backgroundColor('#1D4ED8')
                .onClick(() => { this.selectFolderAndProbe(); })
              Button('② 申请持久化只读授权')
                .layoutWeight(1)
                .height(38)
                .fontSize(12)
                .backgroundColor('#0F766E')
                .onClick(() => { this.persistFolderReadOnly(); })
            }
            .width('100%')

            Row({ space: 8 }) {
              Button('③ 冷启动激活授权复测')
                .layoutWeight(1)
                .height(38)
                .fontSize(12)
                .backgroundColor('#4338CA')
                .onClick(() => { this.activatePersistedFolderAndReprobe(); })
              Button('④ 选择 .zip 导入私有沙箱')
                .layoutWeight(1)
                .height(38)
                .fontSize(12)
                .backgroundColor('#334155')
                .onClick(() => { this.importZipToSandboxTest(); })
            }
            .width('100%')

            Text(this.poc01Log)
              .fontSize(12)
              .fontFamily('monospace')
              .fontColor('#E2E8F0')
              .padding(12)
              .width('100%')
              .backgroundColor('#161D27')
              .borderRadius(8)
          }
          .padding(12)
          .width('100%')
        }
        .layoutWeight(1)
        .width('100%')
      } else if (this.activeTab === 1) {
        Scroll() {
          Column({ space: 10 }) {
            Text('POC-02：系统文件管理器「打开方式」与自定义 UTD (utd.json5)')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor('#38BDF8')
              .width('100%')

            Row({ space: 8 }) {
              Button('一键导出 7 种语言测试文件')
                .layoutWeight(1)
                .height(38)
                .fontSize(12)
                .backgroundColor('#1D4ED8')
                .onClick(() => { this.exportSampleFilesForFileManager(); })

              if (this.poc02TempPath.length > 0) {
                Button('送入 POC-03 画布阅读')
                  .layoutWeight(1)
                  .height(38)
                  .fontSize(12)
                  .backgroundColor('#0F766E')
                  .onClick(() => {
                    this.poc03Perf = nativePoc.canvasLoadFileFromPath(this.poc02TempPath);
                    this.activeTab = 2;
                  })
              }
            }
            .width('100%')

            Button('关闭单文件会话并验证临时目录 0 残留')
              .width('100%')
              .height(36)
              .fontSize(12)
              .backgroundColor('#991B1B')
              .onClick(() => { this.closeSingleFileAndCleanTemp(); })

            Text(this.poc02Status)
              .fontSize(12)
              .fontFamily('monospace')
              .fontColor('#E2E8F0')
              .padding(12)
              .width('100%')
              .backgroundColor('#161D27')
              .borderRadius(8)
          }
          .padding(12)
          .width('100%')
        }
        .layoutWeight(1)
        .width('100%')
      } else if (this.activeTab === 2) {
        Column({ space: 4 }) {
          // Canvas Toolbar
          Row({ space: 6 }) {
            Button('精准样本')
              .height(30)
              .fontSize(11)
              .backgroundColor('#334155')
              .onClick(() => {
                this.showContextOverlay = false;
                this.poc03Perf = nativePoc.canvasLoadPrecisionSample();
              })
            Button('5MB 压测')
              .height(30)
              .fontSize(11)
              .backgroundColor('#1D4ED8')
              .onClick(async () => {
                this.showContextOverlay = false;
                this.poc03Perf = '正在后台生成并索引 5 MB (10万行) 代码...';
                this.poc03Perf = await nativePoc.canvasLoadStressBuffer(5);
              })
            Button('50MB 极限')
              .height(30)
              .fontSize(11)
              .backgroundColor('#6D28D9')
              .onClick(async () => {
                this.showContextOverlay = false;
                this.poc03Perf = '正在后台生成并索引 50 MB (含15,000字符超长行)...';
                this.poc03Perf = await nativePoc.canvasLoadStressBuffer(50);
              })
            Button(this.softWrapEnabled ? '软换行:开' : '软换行:关')
              .height(30)
              .fontSize(11)
              .backgroundColor(this.softWrapEnabled ? '#0F766E' : '#334155')
              .onClick(() => {
                this.softWrapEnabled = !this.softWrapEnabled;
                this.poc03Perf = nativePoc.canvasSetSoftWrap(this.softWrapEnabled);
              })
            Button('A-')
              .height(30)
              .fontSize(11)
              .backgroundColor('#334155')
              .onClick(() => { this.poc03Perf = nativePoc.canvasAdjustFontSize(-4); })
            Button('A+')
              .height(30)
              .fontSize(11)
              .backgroundColor('#334155')
              .onClick(() => { this.poc03Perf = nativePoc.canvasAdjustFontSize(4); })
          }
          .width('100%')
          .padding({ left: 8, right: 8, top: 2 })

          // Telemetry HUD + Quick Copy Button
          Row({ space: 6 }) {
            Column({ space: 2 }) {
              Text(this.poc03Perf)
                .fontSize(10)
                .fontColor('#38BDF8')
                .maxLines(2)
              Text(this.poc03Banner)
                .fontSize(10)
                .fontColor('#FDE047')
                .maxLines(2)
            }
            .layoutWeight(1)
            .alignItems(HorizontalAlign.Start)

            if (this.pendingCopyText.length > 0) {
              Button('复制选区')
                .height(28)
                .fontSize(11)
                .backgroundColor('#0284C7')
                .onClick(() => {
                  this.copyToClipboard(this.pendingCopyText, '已复制代码片段');
                })
            }
          }
          .width('100%')
          .padding({ left: 10, right: 10, bottom: 4 })

          // Native XComponent Surface + ArkTS Lightweight Context Overlay
          Stack({ alignContent: Alignment.TopStart }) {
            XComponent({
              id: 'poc_code_surface',
              type: XComponentType.SURFACE,
              libraryname: 'codereader_poc'
            })
              .width('100%')
              .height('100%')

            if (this.showContextOverlay) {
              Column({ space: 4 }) {
                Text(`${this.overlayPosLabel}  ${this.overlayToken}`)
                  .fontSize(11)
                  .fontWeight(FontWeight.Bold)
                  .fontColor('#38BDF8')
                  .padding({ bottom: 4 })
                Button('跳转到定义 (PoC验证)')
                  .width(168)
                  .height(32)
                  .fontSize(12)
                  .backgroundColor('#1E293B')
                  .onClick(() => {
                    this.showContextOverlay = false;
                    this.poc03Banner = `[菜单动作] 触发「跳转到定义」 -> 目标符号 '${this.overlayToken}' (${this.overlayPosLabel})`;
                  })
                Button('跳转到实现 (PoC验证)')
                  .width(168)
                  .height(32)
                  .fontSize(12)
                  .backgroundColor('#1E293B')
                  .onClick(() => {
                    this.showContextOverlay = false;
                    this.poc03Banner = `[菜单动作] 触发「跳转到实现」 -> 目标符号 '${this.overlayToken}'`;
                  })
                Button('查找引用 (PoC验证)')
                  .width(168)
                  .height(32)
                  .fontSize(12)
                  .backgroundColor('#1E293B')
                  .onClick(() => {
                    this.showContextOverlay = false;
                    this.poc03Banner = `[菜单动作] 触发「查找引用」 -> 目标符号 '${this.overlayToken}'`;
                  })
                Button('复制')
                  .width(168)
                  .height(32)
                  .fontSize(12)
                  .backgroundColor('#0284C7')
                  .onClick(() => {
                    this.showContextOverlay = false;
                    this.copyToClipboard(this.pendingCopyText, '浮层复制成功');
                  })
              }
              .padding(8)
              .backgroundColor('#E6111827')
              .border({ width: 1, color: '#38BDF8', radius: 8 })
              .offset({ x: this.overlayX, y: this.overlayY })
            }
          }
          .layoutWeight(1)
          .width('100%')
        }
        .layoutWeight(1)
        .width('100%')
      } else {
        Scroll() {
          Column({ space: 10 }) {
            Text('POC-04：arm64-v8a 真机原生工具链全自动验证套件')
              .fontSize(14)
              .fontWeight(FontWeight.Medium)
              .fontColor('#38BDF8')
              .width('100%')

            Button(this.poc04Running ? '正在运行真机套件...' : '一键运行 POC-04 全套原生测试')
              .width('100%')
              .height(40)
              .fontSize(13)
              .enabled(!this.poc04Running)
              .backgroundColor('#0F766E')
              .onClick(() => { this.executePoc04OnDevice(); })

            Text(this.poc04Log)
              .fontSize(12)
              .fontFamily('monospace')
              .fontColor('#E2E8F0')
              .padding(12)
              .width('100%')
              .backgroundColor('#161D27')
              .borderRadius(8)
          }
          .padding(12)
          .width('100%')
        }
        .layoutWeight(1)
        .width('100%')
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor('#0F141B')
  }
}
