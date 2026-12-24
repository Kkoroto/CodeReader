# CodeReader 技术可行性调查报告（TECHNICAL_FEASIBILITY）

- **项目名称**：CodeReader（`com.koroto.ohcodereader`）
- **目标平台基线**：HarmonyOS API 26 (`26.0.0`) Stage 模型、纯 `arm64-v8a` 架构、安装包 `< 2 GB`
- **核查基准 SDK**：本地已安装 HarmonyOS Command Line Tools `26.0.1.450`（API 26，`OHOS clang 15.0.4`、`CMake 3.28.2`）
- **验证日期**：2026-12-24
- **决策原则**：对于候选不多且存在压倒性优势的技术路线，本报告已直接做出选型决策并给出证据链；凡涉及真机权限 ACL 审批、复杂交叉编译产物稳定性或实机内存压测的事项，均严格标注为 `【待 PoC 验证】` 并纳入 [POC_VERIFICATION_CHECKLIST.md](file:///vol2/1000/code/Antigravity/CodeReader/POC_VERIFICATION_CHECKLIST.md)。

---

## 1. 选型总览（核心技术栈拍板清单）

| 技术域 | 最终选定方案 | 关键依据 | 验证状态 |
| :--- | :--- | :--- | :--- |
| **目录选择与授权** | `@ohos.file.picker` (`DocumentViewPicker`) + `@ohos.fileshare` (`persistPermission` / `activatePermission`, `OperationMode.READ_MODE`) + 架构层 `O_RDONLY` 硬隔离 | MatePad Pro & Pura 70 (API 26) 双真机实测 `FolderSelection` 与 `persistPermission` 冷启动恢复 100% 通过；同时实测发现底层 FUSE 未对 `READ_MODE` 拦截 POSIX `O_WRONLY`，故架构层必须强制 `O_RDONLY` 只读封装 | `【双真机 POC-01 已验证通过】` |
| **系统单文件打开** | `module.json5` `skills` (`ohos.want.action.viewData`) + `entry/src/main/resources/rawfile/arkdata/utd/utd.json5` 自定义扩展名（`.gd`/`.json5`/`.json`/`.cs`/`.rs`） | API 26 内置 UTD 无 `general.json`，已补入 `utd.json5`；真机临时沙箱复制与 0 残留清理实测通过 | `【双真机 POC-02 已验证通过】` |
| **`.zip` 安全解压** | **Native C++ 集成 `minizip-ng` (`4.2.2`, `Zlib` 协议) 链接 NDK 内置 `libz.so`** | 双真机 7 重恶意包（Zip Slip/软链逃逸/加密/CRC损坏/压缩炸弹）拦截与 `.staging` 回滚 100% 通过 | `【双真机 POC-04 已验证通过】` |
| **代码显示与渲染** | **`XComponent` + Native C++ `OH_Drawing` + `OH_NativeVSync` 帧合并 + 256 行 `Typography` LRU 缓存 + ArkTS 顶层轻量浮层** | 双真机实测 0 次弹起 IME、UTF-16/Tab/中文 0 误差命中；裸测无缓存每帧重排 80 段落耗时 `45~67 ms`，确立阶段 3 必须采用 VSync 帧合并 + `Typography` LRU 缓存以达成 120fps | `【双真机 POC-03 已验证并确立缓存不变量】` |
| **本地索引数据库** | **Native C++ 静态内嵌官方 SQLite Amalgamation (`sqlite3.c` `v3.55.0`, `Public Domain`)，WAL + 单写多读连接池** | 双真机实测 20 万条符号写入仅 `598~685 ms`，并发子串查询 `0.27~0.31 ms`、`SQLITE_BUSY = 0` | `【双真机 POC-04 已验证通过】` |
| **L1/L2 语法底座** | **Native C 静态编译 `tree-sitter` (`v0.27.3`, `MIT`, 纯 C11 零依赖) + 各语言语法表** | 双真机实测残缺 `.gd`/`.cs`/`.json5` 零崩溃局部恢复大纲（C# 语法表编译需 `ulimit -s 65536` 或独立静态库） | `【双真机 POC-04 已验证通过】` |
| **L3 语义分析后端** | **异构分层原生后端**（全部编译为 `arm64-v8a` `.so` 进程内后台线程运行，绝不依赖外部运行时或子进程）：<br>• **P0 GDScript / C# & P2 Java & P3 Rust**：基于 Tree-sitter AST 的原生 C++/Rust 静态作用域与类型绑定引擎<br>• **P1/P2 C++ & C**：裁剪单目标 `libclang.so`（`-DLLVM_TARGETS_TO_BUILD="AArch64"`，进程内逐 TU 解析释放）<br>• **P1 JSON/JSON5**：仅 L1+L2 键值大纲，不设 L3<br>• **P2 Python**：优先集成纯 Rust `astral-sh/ty` (`v1.0.0`, `MIT`)，兜底为 Tree-sitter + PEP 484 绑定器<br>• **P3 JS/TS**：纯 Rust `oxc-project/oxc` (`oxc_parser`+`oxc_semantic`+`oxc_resolver`, `MIT`) + 跨文件导出绑定层 | 规避 HarmonyOS 沙箱子进程与无 JVM/.NET/Node/Python 运行时限制；放弃已归档的 `github/stack-graphs`；兼顾准确性与移动端内存安全 | `【P0 已确认 / C++ 与 Rust 引擎列为 POC-05/06】` |
| **跨语言通信与并发** | **单进程 Native C++ 优先级线程池 + NAPI (`napi_threadsafe_function` + `ArrayBuffer` 零拷贝)** | 规避 `ChildProcessManager` 的 `SELF_FORK` IPC 限制与进程开销，支持当前标签页最高优先级抢占 | `【已确认选型】` |

---

## 2. HarmonyOS API 26 本地工具链实证（2026-12-24 核查）

通过直接核查工作区已安装的 HarmonyOS Command Line Tools（`/vol2/1000/code/Antigravity/harmonyos-tools/command-line-tools/sdk/default/openharmony/`），确认以下硬性环境事实：

1. **编译器与构建工具**：
   - 交叉编译器：`OHOS (dev) clang version 15.0.4`（支持 C11 / C++17 / C++20，目标三元组 `aarch64-linux-ohos`，基于 musl libc）
   - 构建系统：`cmake version 3.28.2`
2. **NDK `aarch64-linux-ohos` Sysroot 原生导出库实证**：
   - `libz.so`（`zlib.h`）：**系统内置导出**，可直接供 `minizip-ng` 链接，无需重复打包 zlib。
   - `libnative_drawing.so`（`native_drawing/*.h`，含 `drawing_text_typography.h`、`drawing_text_line.h`、`drawing_font_collection.h`、`drawing_canvas.h`）：**系统内置导出**。
   - `libnative_vsync.so`（`native_vsync/`）：**系统内置导出**。
   - `ace/xcomponent/native_interface_xcomponent.h` & `native_xcomponent_key_event.h`：**系统内置导出**。
   - `libace_napi.z.so`、`libuv.so`、`libhilog_ndk.z.so`、`librawfile.z.so`、`libicu.so`、`iconv.h`：**系统内置导出**。
   - `libnative_rdb_ndk.z.so`（`database/rdb/relational_store.h`）：系统导出 RDB C API，**但未直接导出通用 `sqlite3.h` / `libsqlite.so`**（因此选用官方 SQLite Amalgamation 静态编译进原生模块完全可控且版本最新）。
3. **Rust 交叉编译目标核查**：
   - 来源：[Rust Platform Support - OpenHarmony](https://doc.rust-lang.org/nightly/rustc/platform-support/openharmony.html)（验证日期：2026-12-24）。
   - `aarch64-unknown-linux-ohos` 为 Rust 官方 **Tier 2 with Host Tools** 目标，支持通过 `rustup target add aarch64-unknown-linux-ohos` 安装标准库，配合本地 OHOS NDK Clang 包装脚本作为 linker，直接产出 `staticlib` (`.a`) 或 `cdylib` (`.so`) 供 NDK CMake 链接。

---

## 3. HarmonyOS 文件访问、持久化授权与不同设备导入机制

### 3.1 目录选择器与设备能力差异
- **SDK 实证**（`@ohos.file.picker.d.ts`）：
  - `DocumentSelectMode.FOLDER = 1` 隶属于系统能力 **`SystemCapability.FileManagement.UserFileService.FolderSelection`**（`@since 11`）。
  - 华为官方文档及生态实测表明，`DocumentSelectMode.FOLDER` 在 **PC / 2in1** 设备上完整可用；在 **手机（Phone）与部分平板（Tablet）** 上存在受限或不支持的情况。
- **可行路径与合规策略**：
  1. 运行时调用 `canIUse('SystemCapability.FileManagement.UserFileService.FolderSelection')` 检测设备是否支持目录选择。
  2. 支持目录选择时，拉起 `DocumentViewPicker.select({ selectMode: DocumentSelectMode.FOLDER })` 获取目录 URI，并通过 `@ohos.file.fileuri`（`new fileUri.FileUri(uri).path`）获取沙箱映射路径，使用 `@ohos.file.fs`（`fs.listFile`、`fs.stat`、`fs.openSync(..., fs.OpenMode.READ_ONLY)`）及 Native C++ POSIX `open(..., O_RDONLY)` 只读遍历读取。
  3. **手机端目录复制限制（`< 500 MB`）**：若手机真机支持 `FOLDER` 选择，则在临时 Picker 授权期内完成 `< 500 MB` 预扫描与 `.staging_<uuid>` 原子复制到 `context.filesDir/projects/`；若 `POC-01` 真机实测发现特定手机 ROM 不支持 `FOLDER` 模式，则 UI 如实提示系统目录选择器限制并引导用户通过 `.zip` 导入（绝不采用任何违规绕过手段）。

### 3.2 持久化 URI 授权（PC / Pad 原地项目模式）
- **SDK 实证**（`@ohos.fileshare.d.ts`）：
  - 核心接口：`fileShare.persistPermission(policies)`、`fileShare.activatePermission(policies)`、`fileShare.revokePermission(policies)`（`@since 11`）以及 `fileShare.checkPersistentPermission(policies)`（`@since 17`）。
  - 系统能力标记：**`SystemCapability.FileManagement.AppFileService.FolderAuthorization`**。
  - 只读策略枚举：`fileShare.OperationMode.READ_MODE = 0b1`（与 `WRITE_MODE = 0b10` 完全分离，**从操作系统授权内核层面锁死只读**）。
  - 错误码：`201`（权限校验失败）、`801`（设备不支持该能力）、`13900001`（无权限/授权失效）。
- **权限与 ACL 管控注意事项（重要工程风险）**：
  - `ohos.permission.FILE_ACCESS_PERSIST` 属于 **`system_basic` 级别的受限开放权限**。普通 `normal` APL 应用在调试和上架时均需通过 **ACL（Access Control List）跨级别申请**（签名 Profile 需包含该 ACL，上架华为应用市场需按受限权限提交业务场景说明）。
  - **运行时降级机制**：在 Pad 端先执行 `canIUse('SystemCapability.FileManagement.AppFileService.FolderAuthorization')` 并捕获 `persistPermission` 返回的 `801`/`201` 错误码；若系统不支持或权限不可用，按 PRD 约定合规回退至“复制到应用持久化私有沙箱”模式并提示用户。
  - **冷启动激活流程**：每次应用冷启动恢复 PC/Pad 原地项目前，必须先调用 `fileShare.activatePermission([{ uri, operationMode: fileShare.OperationMode.READ_MODE }])`；若返回授权失效错误或目标目录已删除，引导用户进入「重新授权该目录」流程。

### 3.3 系统文件管理器“以 CodeReader 打开”（单文件模式）
- **SDK 实证**（`@ohos.data.uniformTypeDescriptor.d.ts`）与官方 UTD 规范（验证日期：2026-12-24）：
  - 系统预置 UTD 已包含：`general.plain-text`、`general.source-code`、`general.c-source`、`general.c-plus-plus-header`、`general.c-plus-plus-source`、`general.java-source`、`general.python-script`、`general.java-script`、`general.type-script`、`general.json`（注：需在 `POC-02` 核实系统对 `.json` 的预置 UTD 映射）。
  - **缺失预置类型的补齐方案**：系统预置 UTD 未涵盖 `.gd`（GDScript）、`.json5`（JSON5），且 `.cs`（C#）、`.rs`（Rust）在不同系统版本上可能映射不一致。HarmonyOS Stage 模型官方支持在 **`entry/src/main/resources/rawfile/arkdata/utd/utd.json5`** 中声明自定义 UTD（`UniformDataTypeDeclarations`）：
    - `TypeId` 采用 `com.koroto.ohcodereader.gdscript`、`com.koroto.ohcodereader.json5`、`com.koroto.ohcodereader.csharp`、`com.koroto.ohcodereader.rust`；
    - `BelongingToTypes` 继承自 `["general.source-code", "general.plain-text"]`（`.json5` 继承自 `["general.plain-text"]`）；
    - `FilenameExtensions` 显式列出 `[".gd"]`、`[".json5"]`、`[".cs"]`、`[".rs"]`。
  - **`module.json5` `skills` 配置**：主 `UIAbility` 设置 `"exported": true`、`launchType: "singleton"`（确保已打开项目时通过 `onNewWant(want)` 接收外部单文件并挂起原项目，而非无序多开实例）；`skills` 中声明 `actions: ["ohos.want.action.viewData"]`、`entities: ["entity.system.default"]` 及覆盖上述预置与自定义 UTD 的 `uris`（`scheme: "file"` + `linkFeature: "FileOpen"`）。
  - **临时沙箱隔离**：在 `onCreate` / `onNewWant` 中立刻以 `fs.OpenMode.READ_ONLY` 打开 `want.uri` 并流式复制至 `context.tempDir + "/single_files/<uuid>/<filename>"`（同步执行 `≤ 50 MB` 上限校验），避免临时 URI 授权过期；关闭单文件视图立即删除，冷启动清空整个 `single_files/` 目录。

### 3.4 外部文件变化检测机制
- **SDK 实证**（`@ohos.file.fs.d.ts`）：系统提供 `fs.createWatcher(path, events, listener)`，但底层依赖 Linux `inotify` 机制，**不原生支持递归监听整棵数千个子目录的树，且受系统单进程 `inotify` 句柄配额限制**（可能触发错误码 `13900022 - Too many open files`）。
- **最终方案决策**：采用 **“轻量按需检测为主 + 活动文件定点 Watcher 为辅”** 的组合架构：
  1. 仅对 PC / Pad 原地授权项目启用（沙箱副本项目作为独立快照隔离）；
  2. 对当前**已打开的标签页文件**（通常仅数个至数十个），在应用 `onForeground`、切换标签页、点击跳转目标时，主动调用轻量级 `fs.stat` 比对 `(mtime, size)`；同时可对当前激活文件所在单个文件挂载定点 `Watcher`；
  3. 检测到变化时不静默刷新，按 PRD 弹出「重新加载」提示条并仅在用户确认后重读及增量刷新该文件索引。

---

## 4. `.zip` 安全流式解压方案对比与决策

### 4.1 候选方案对比（2026-12-24 核查）

| 维度 | 方案 A：系统内置 `@ohos.zlib.decompressFile` | 方案 B：`miniz` (`richgel999/miniz`, v3.x) | 方案 C：`minizip-ng` (`zlib-ng/minizip-ng`, v4.x) | 方案 D：`libzip` (`nih-at/libzip`, v1.11/1.12) |
| :--- | :--- | :--- | :--- | :--- |
| **开源许可证** | 系统内置 | `MIT` | **`Zlib`（宽松商业友好）** | `BSD-3-Clause` |
| **加密压缩包拦截** | 黑盒失败，无法解压前精确区分加密头与损坏包 | 支持 `mz_zip_reader_is_file_encrypted` | **原生完整支持识别传统 PKWARE 与 WinZip AES 加密标记** | 原生支持识别传统与 AES 加密 |
| **防压缩炸弹（实时字节截断）** | **不支持**（一次性整包落盘，写满前无法中途截断） | 支持逐块流式读取截断 | **原生支持 `mz_zip_reader_entry_open/read/close` 逐块累加字节，达 500MB/2GB 瞬间中止** | 支持 `zip_fread` 逐块截断 |
| **Zip Slip 与符号链接防护** | **无逐条目回调控制** | 无内置 symlink/逃逸防护，需全部手写 | **原生支持识别 UNIX symlink 属性并内置路径逃逸安全校验** | 需手工解析 `external_attributes` |
| **中途取消 & 进度条** | **不支持中途取消，无精确字节进度** | 支持 | **原生支持逐块检查原子取消标志与精确字节进度上报** | 支持 |
| **NDK 集成成本** | 最低，但**无法满足 PRD 安全硬性要求** | 极低（2 个文件） | **低（直接链接 NDK 内置 `libz.so`，关闭加密/BZIP2/LZMA 后端仅保留 DEFLATE 解压，纯 C 极轻）** | 中（CMake 依赖较多） |

### 4.2 最终决策
**拍板采用方案 C：Native C++ 集成 `minizip-ng`（v4.x，`Zlib` 协议，裁剪构建仅启用 `MZ_ZLIB=ON` 链接系统 `libz.so`，禁用加密解密及其他压缩算法以进一步减负与安全加固）**。
- 完整落地 PRD 全部安全防线：
  1. **只读打开源文件**：从文件选择器 URI 以只读 fd 流入；
  2. **原子 staging 隔离**：先解压至 `<filesDir>/projects/.staging_<uuid>/`，全部校验通过后原子 `rename`；
  3. **七重安全守卫**：ZIP 魔数校验 → 条目加密标志拦截 → 路径规范化与根目录前缀校验（防御 Zip Slip）→ 拦截外部指向符号链接与非法路径字符 → 流式每 64 KB 累加写出字节数（手机 `≥ 500 MB` / PC&Pad `≥ 2 GB` 立即中止）+ 定期 `statvfs` 检查剩余磁盘空间（`< 200 MB` 中止）→ CRC32 校验 → 原子取消标志响应与失败全量回滚清理。

---

## 5. 代码显示与渲染技术对比与决策

### 5.1 四种候选渲染方案量化对比

| 评估维度 | 方案 A：ArkTS 原生组件 (`List`+`Repeat`+`StyledString`) | 方案 B：ArkTS `Canvas` (`CanvasRenderingContext2D`) | 方案 C：**`XComponent` + Native C++ `OH_Drawing` + ArkTS 轻量浮层** | 方案 D：混合（ArkTS 滚动容器 + `DrawingRenderingContext`） |
| :--- | :--- | :--- | :--- | :--- |
| **50 MB / 十万行大文件 & 超长行性能** | 差：单行超长文本含大量 `Span` 时布局与 GC 抖动明显，快速拖滑易白块 | 中：每帧需跨 JS/ArkTS 桥接发起数百次 `fillText` 调用，高刷屏（120Hz）易掉帧 | **优**：C++ 层直接按视口可视行范围（约 30~80 行）通过 `OH_Drawing` + `OH_NativeVSync` 硬件合成渲染，滚动零 GC、零重解析 | 中：跨语言绘制命令传递与手势坐标同步存在额外维护复杂度 |
| **跨行自由选区（左/右键拖动、长按拖动）** | **致命短板**：ArkTS `Text` 选区难以跨越不同 `ListItem` 容器连续拖选，且易触发系统默认编辑选区手柄冲突 | 可自研实现，但 ArkTS 侧 `measureText` 在中日文混排及软换行折行下精度与性能较弱 | **优**：直接调用 API 26 NDK 原生 **`OH_Drawing_TypographyGetGlyphPositionAtCoordinateWithCluster`**（精确到字形簇的 `(x,y)->(line,col)` 命中测试）与 **`OH_Drawing_TypographyGetRectsForRange`**（自动输出含软换行折行的精确多段选区矩形！） | 中 |
| **PRD 统一手势矩阵（含右键拖动、`Ctrl+左键`、禁弹 IME）** | 差：右键拖动选区与系统菜单极易冲突，原生 `RichEditor` 存在弹起 IME 风险 | 中：ArkTS `onMouse` / `GestureGroup` 需自己与 `Canvas` 坐标映射 | **优**：`native_interface_xcomponent.h` 原生提供 `OH_NATIVEXCOMPONENT_LEFT_BUTTON` / `RIGHT_BUTTON` / `BACK_BUTTON` / `FORWARD_BUTTON`、`GetMouseEventModifierKeyStates`（直读 `Ctrl` 键）与 `TouchEvent`；代码区非系统文本输入框，**100% 永不弹起 IME** | 较复杂（双重事件分发易冲突） |
| **双向滚动、固定行号栏、折叠与软换行同步** | 差：`List` 嵌套全局统一横向 `Scroll` 极易产生手势抢占与行号错位 | 良：自绘坐标完全可控 | **优**：行号栏与代码视口在同一 `OH_Drawing_Canvas` 坐标系内同帧绘制，纵向严格 0 像素错位，行号栏独立裁剪不随横向滚动位移；软换行续行天然留空不编号；折叠直接维护“视觉行 ↔ 物理行”映射表 | 良 |
| **内存占用** | 高（组件节点与 `StyledString` 对象在 ArkTS 堆分配） | 中 | **极低**：仅缓存当前可视区 ±1 屏的 `OH_Drawing_Typography` 段落对象（LRU 约 100~150 行），大文件内存近乎常量 | 中 |
| **工程研发复杂度** | 低（但硬伤无法满足 PRD 核心交互） | 中 | 中高（需实现自绘滚动惯性/回弹、滚动条同步与手势状态机，但后续维护边界最清晰可控） | 高（双层状态同步最难维护） |

### 5.2 最终决策
**拍板采用方案 C：`XComponent` (`SURFACE` 模式) + Native C++ `OH_Drawing` (`libnative_drawing.so` + `libnative_vsync.so`) 渲染核心 + ArkTS 顶层轻量浮层**。
- **职责边界清晰**：
  - **Native `XComponent` 层**：负责只读文本视口渲染（行号栏、折叠图标、当前行高亮、括号匹配、同字段全文出现高亮、搜索高亮、自由选区高亮、多色语法高亮代码文本）、像素级命中测试与手势状态机（区分单击、长按无拖动、长按后拖动、左/右键拖动、`Ctrl+左键`、双指捏合/滚轮缩放）。
  - **ArkTS UI 层**：仅负责承载外部轻量声明式组件——当 Native 层判定触发“长按/右键操作浮层”或“选中后复制气泡”时，通过 NAPI 回调精确屏幕坐标与符号上下文，由 ArkTS 在顶层渲染原生鸿蒙风格的轻量弹出菜单（定义/实现/引用/复制），完美兼顾 120fps 极致代码渲染与原生 HarmonyOS 视觉一致性。

---

## 6. 代码解析与多语言离线语义分析技术评估

*(逐门语言的五维详细可行性矩阵见独立交付物 [LANGUAGE_SUPPORT_MATRIX.md](file:///vol2/1000/code/Antigravity/CodeReader/LANGUAGE_SUPPORT_MATRIX.md)，本节聚焦架构级技术选型与平台可行性依据。)*

### 6.1 为什么传统现成 Language Server 在 HarmonyOS 上不可行
1. **运行时缺失**：HarmonyOS 真机（PC/Pad/手机）不内置 JVM（排除 Eclipse JDTLS）、不内置 .NET CLR（排除 OmniSharp / Roslyn LSP）、不内置 Python 解释器（排除 Pyright/Pylsp）、不内置 Node.js（排除 `tsserver`）、不内置 Godot 引擎进程（排除 Godot 内置 GDScript LSP）。
2. **沙箱与进程限制**：即使 HarmonyOS API 26 提供 `@ohos.app.ability.childProcessManager`，其 `SELF_FORK` 模式严禁使用 Binder IPC，且无法随意执行未签名的第三方外部二进制子进程。
3. **结论**：所有语言解析与语义分析组件**必须以进程内 Native 动态/静态库（`arm64-v8a` `.so`）形式随安装包内置，通过应用内 C++ 后台线程池并发执行**。

### 6.2 统一 L1 / L2 语法解析底座：Tree-sitter (`v0.27.3`, `MIT`)
- **可行性实证**：`tree-sitter/tree-sitter` 核心运行时（`lib/src/lib.c`）为纯 **C11** 实现，零外部依赖、零网络调用、零系统特殊调用，可直接通过本地 `OHOS clang 15.0.4`（`-std=c11`）静态编译进 `arm64-v8a` Native 内核。
- **核心优势**：
  - 原生局部错误恢复（`ERROR`/`MISSING` 节点隔离），完全满足 PRD“语法残缺/错误源码不拒绝打开、错误外区域正常高亮与大纲”的要求；
  - 统一驱动 11 种语言的 **L1 语法高亮**（Query 着色）、**L2 代码折叠区间**、**括号匹配**与**文件大纲**（JSON/JSON5 亦可通过 `tree-sitter-json` + `Joakker/tree-sitter-json5` 实现，如 PoC 发现 JSON5 边缘错误容错不足则以 ~600 行纯 C++ 容错递归下降解析器无缝替换）。

### 6.3 异构分层 L3 语义分析架构决策（按 P0 → P3 梯队）

经过对开源生态的逐一实证调研（特别是发现 `github/stack-graphs` 已于 **2025-09-09 正式归档**、`.NET NativeAOT` 尚未官方支持 OpenHarmony、Godot `modules/gdscript` 强耦合 `ClassDB`），确定采用 **四类原生语义后端 + 统一内部语义导航接口（`ISemanticEngine`）**：

1. **后端一：原生静态面向对象/脚本作用域与类型绑定引擎（C++ / Rust 实现，服务 P0 GDScript、P0 C#、P2 Java、P3 Rust）**
   - **设计核心**：基于 Tree-sitter 产出的全量 CST/AST，针对每种语言编写专属的**两阶段离线索引与静态绑定器**（阶段 A：单文件提取符号声明、作用域树、导入/继承/信号/实现声明写入 SQLite；阶段 B：跨文件解析符号绑定、继承树闭包与调用点类型推导，生成精确 XRef 引用边）：
     - **GDScript（P0）**：专项解析项目根 `project.godot` 的 `[autoload]` 单例与 `res://` 路径映射、`class_name` 全局表、`extends` 脚本继承、`preload()` 常量模块、显式类型提示（`: Type`、`-> ReturnType`、`Array[T]`）与局部 `:=` 推导；对无类型标注 `Variant` 明确返回 `UNRESOLVED_DYNAMIC`，绝不伪造跳转。
     - **C#（P0）**：放弃尚无官方 OHOS 支持的 `.NET NativeAOT`（`dotnet/runtime#132866` 仍 Open），专项实现 C# `namespace`（含文件作用域）、`using`/`global using`、**跨文件 `partial class/struct/interface` 合并**、类继承与接口实现闭包（精准驱动「跳转到实现」）、成员与局部变量静态类型推导（含 `var x = new T()` 与返回类型链式解析）；对项目外 `.dll`/NuGet 程序集类型明确返回 `EXTERNAL_ASSEMBLY`。
     - **Java（P2）**：复用与 C# 相同的核心 OOP 类型与继承图基础设施，适配 Java `package`/`import`（含静态导入与通配符导入）、内部类、`extends`/`implements` 绑定，外部 `.jar` 明确提示。
     - **Rust（P3）**：经核查 `rust-analyzer`（`ra_ap_ide` `v0.0.372`）在无 `cargo`/`rustc` 与过程宏离线环境下存在数百 MB~数 GB 高内存风险且缺失 `proc-macro`/`build.rs` 展开。因此拍板采用基于 `tree-sitter-rust` 的轻量原生模块/Trait 静态绑定器（解析 `Cargo.toml` workspace crate 根、`mod`/`use` 路径、`struct`/`enum`/`trait`/`impl Trait for Type` 实现映射），控制移动端内存并明确标注宏展开/外部 crate 边界。

2. **后端二：裁剪单目标进程内 `libclang.so`（服务 P1 C++、P2 C）**
   - **核查实证**（`llvm/llvm-project`, `Apache-2.0 WITH LLVM-exception`）：
     - `libclang` 的 `clang_parseTranslationUnit` 为**进程内解析，不通过 `fork`/`exec` 启动子进程**；
     - 必须在首次调用任何 API 前设置环境变量 **`LIBCLANG_DISABLE_CRASH_RECOVERY=1`**，禁用全局信号处理器劫持；
     - CMake 交叉编译 `aarch64-linux-ohos` 时**不可将 `LLVM_TARGETS_TO_BUILD` 置空**，应限定为单目标 **`-DLLVM_TARGETS_TO_BUILD="AArch64"`** 并关闭静态分析器与 ARCMT（`-DCLANG_ENABLE_STATIC_ANALYZER=OFF -DCLANG_ENABLE_ARCMT=OFF`），strip 后 `libclang.so` 体积约 **30~50 MB**（远小于 `< 2 GB` 包上限），同时随应用 `rawfile` 打包内置 Clang 基础标准头（`<stddef.h>`、`<stdint.h>` 等）。
   - **只读与内存控制落地**：
     - 读取项目内 `compile_commands.json` 并在内存中自动重映射原始开发机绝对路径前缀至当前 HarmonyOS 项目路径，同时重写 `-I`/`-isystem`；无编译数据库时自动扫描非排除目录的头文件目录注入 `-I` 列表执行启发式解析；
     - **零原目录写入**：绝不生成 `.cache/clangd/`；后台采用**单 Translation Unit 流水线**（解析 1 个 `.cpp`/`.c` → 遍历 CXCursor 提取 USR 唯一符号键、声明/定义/重写/引用关系写入私有沙箱 SQLite → 立即 `clang_disposeTranslationUnit` 释放全部 AST 内存），将峰值内存控制在移动端安全区间；
     - 遇到未解析的 `RecoveryExpr`/缺头文件类型时，记录置信状态并诚实提示“缺少编译配置或外部头文件，无法确定该符号语义目标”。

3. **后端三：纯 Rust 原生 Python 静态语义引擎 `astral-sh/ty`（服务 P2 Python）**
   - **核查实证**：`astral-sh/ty`（`v1.0.0`，2026-12-01 发布，`MIT` 协议）为纯 Rust 实现、内置 typeshed 存根、零 Python 运行时依赖，通过 Rust Tier 2 目标 `aarch64-unknown-linux-ohos` 可交叉编译为静态库接入 Native 层（列为 `POC-06` 验证交叉编译与移动端内存；若内存超标则无缝降级至与 P0 同构的 `tree-sitter-python` + PEP 484 静态类型绑定器）。

4. **后端四：纯 Rust 原生 JS/TS 解析与模块引擎 `oxc-project/oxc`（服务 P3 JavaScript、TypeScript）**
   - **核查实证**：`oxc_parser` + `oxc_semantic`（`0.163.0`）+ `oxc_resolver`（`11.25.0`，均为 `MIT` 协议）纯 Rust 零 Node 依赖，高性能支持单文件作用域/引用绑定及跨文件 ESM/CJS/`tsconfig.json` `paths` 路径解析；在此之上编写薄跨文件导出与类型符号桥接层即可实现高准确度模块/符号跳转，同时明确对未实现完整 TS 复杂泛型结构化子类型检查的边界给出诚实提示。

---

## 7. 本地数据库、符号索引与编码处理方案

### 7.1 本地数据库选型决策：**内嵌官方 SQLite Amalgamation (`v3.55.0`, `Public Domain`)**
对比 ArkTS `@ohos.data.relationalStore`、NDK `libnative_rdb_ndk.z.so` 与 Native 静态内嵌官方 `sqlite3.c`（`v3.55.0`，发布于 2026-12-07）：
- **压倒性优势决定选用 `sqlite3.c`**：
  1. **零跨层序列化开销**：后台 C++ 索引线程解析完单个文件后，可在同一内存地址空间内直接通过预编译语句（`sqlite3_prepare_v2`）在一个事务中批量写入数千条符号与引用记录，吞吐比跨 NAPI 传递 JS 对象提升 1~2 个数量级；
  2. **沙箱物理隔离极简**：每个项目在 `<filesDir>/indexes/<project_hash>.db` 拥有独立 SQLite 文件，在“持久化私有沙箱管理”中执行清理某项目缓存时只需直接关闭句柄并 `unlink` 删除对应 `.db` / `.db-wal` / `.db-shm` 即可；
  3. **并发读写互不阻塞**：编译期配置 `SQLITE_THREADSAFE=2`（Multi-thread），开启 `PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL; PRAGMA busy_timeout = 5000;`，后台唯一写线程批量提交索引，前台查询连接池随时并发执行毫秒级符号搜索与引用跳转查询，互不阻塞；
  4. **零许可负担**：官方 Amalgamation 为 `Public Domain`。

### 7.2 本地索引核心数据模型与增量失效策略
- **核心表结构**：
  - `files`：`file_id`, `rel_path`, `size`, `mtime_ns`, `lang_id`, `parse_status`, `is_excluded`
  - `symbols`：`sym_id`, `usr_key`（跨文件唯一语义键）, `name`, `name_lower`（精准支撑 PRD `Aa` 大小写开关的双模式快速子串查询）, `kind`, `container_name`, `file_id`, `start_line`, `start_col`, `end_line`, `end_col`, `is_definition`
  - `type_relations`：`sub_usr_key`, `super_usr_key`, `relation_kind`（`EXTENDS` / `IMPLEMENTS` / `PARTIAL` / `OVERRIDES` —— 支撑毫秒级「跳转到实现」）
  - `references`：`ref_id`, `target_usr_key`, `file_id`, `line`, `col`, `end_col`, `ref_kind`（支撑精准语义「查找引用」）
  - `file_deps`：`src_file_id`, `dep_target`（记录 `#include` / `import` / `using` / `preload` 依赖，用于 PC/Pad 外部文件修改时的级联增量索引失效）
- **`.gitignore` 本地匹配**：在 C++ 索引遍历器中内置轻量级 `.gitignore` 目录层级规则解析器（严格支持注释、`*`/`**`/`?`、目录后缀 `/` 与 `!` 取反规则），与内置常见排除目录清单叠加；仅作用于全文搜索默认模式与符号语义索引，绝不影响文件树模块。

### 7.3 编码解码、换行坐标一致与二进制检测
- 虽然 API 26 NDK 提供 `iconv.h` 与 `libicu.so`，但 PRD 仅要求支持 **UTF-8、UTF-8 BOM、UTF-16 LE、UTF-16 BE** 四种编码，且明确要求**严禁静默破坏非法字节**。
- **决策**：在 Native C++ 层编写约 300 行的**零外部依赖严格状态机解码器与行索引构建器**：
  1. 头部采样 8 KB：先检测 BOM（`EF BB BF` / `FF FE` / `FE FF`）与无 BOM UTF-16 偶/奇位零字节特征；排除 UTF-16 后若含 `0x00` 字节或过高不可打印控制字符比例，立即判定为**二进制文件**拦截；
  2. 合法文本统一在内存中解码为规范化 UTF-8 文本缓冲，同时扫描记录每行字节偏移表 `line_offsets[]`（统一剥离 `\r\n` 与 `\n` 尾符，保证 LF / CRLF / 混合换行 100% 坐标一致）及“存在非法编码字节标志”（遇到非法字节序列写入 `U+FFFD` 并点亮顶部编码警告条，同时标记跳过语义索引）；
  3. 对 `> 5 MB` 且 `≤ 50 MB` 的大文件，采用 `pread` 分块读取 + 稀疏行偏移索引（仅扫描 `\n` 建行表，不一次性载入全部文本或构建 AST），保障秒开与极低内存占用。

---

## 8. 原生模块与 ArkTS 通信及并发隔离架构

- **为什么放弃 `ChildProcessManager`**：API 26 `@ohos.app.ability.childProcessManager.d.ts` 显示 `SELF_FORK` 模式下子进程禁止 Binder IPC 且存在系统多进程数量与内存管控；而我们的所有核心解析库（Tree-sitter、SQLite、minizip-ng、libclang、Rust 语义库）均可直接作为进程内 Native 模块运行。
- **最终并发通信方案**：
  1. **Native C++ 分级线程池**：
     - **高优先级交互队列（1~2 线程）**：专供当前激活标签页的文件解码、L1 高亮、L2 大纲、单文件查找与点击跳转查询，保证毫秒级抢占响应；
     - **后台低优先级工作队列（CPU 核数受控，如手机 2 线程 / PC 4 线程）**：专供项目文件复制、`.zip` 解压、全项目文本搜索、全量后台符号与语义索引（按需随时响应取消令牌 `std::atomic<bool>`）。
  2. **NAPI 零拷贝高效通信**：
     - 耗时操作全部使用 `napi_create_async_work`（返回 Promise）或 `napi_threadsafe_function`（流式进度、增量搜索结果分批推送至 ArkTS 主线程）；
     - 批量行高亮 Token 流或搜索结果打包为紧凑二进制 `ArrayBuffer` 传递（或直接留存于 Native 侧由 `XComponent` 读取渲染，**彻底消除将数万个代码行对象序列化穿过 NAPI 的性能灾难**）。

---

## 9. 第三方依赖开源许可证与分发合规审查总表（2026-12-24 核查）

| 依赖组件 | 用途 | 官方仓库 / 来源 | 核查版本 | SPDX 许可证 | 分发合规结论 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **`minizip-ng`** | `.zip` 安全流式解压 | `https://github.com/zlib-ng/minizip-ng` | `4.0 / 4.1.x` | `Zlib` | **合规**（宽松协议，无传染性，保留版权声明即可） |
| **`SQLite` Amalgamation** | 本地持久化符号/引用索引数据库 | `https://sqlite.org/` | `3.55.0` | `Public Domain` | **完全自由合规**（无版权限制） |
| **`tree-sitter`** | 通用容错语法解析运行时（L1/L2） | `https://github.com/tree-sitter/tree-sitter` | `v0.27.3` | `MIT` | **合规**（宽松协议，附带 MIT 声明） |
| **`tree-sitter-gdscript`** | GDScript (P0) 语法库 | `https://github.com/PrestonKnopp/tree-sitter-gdscript` | `v6.1.0` | `MIT` | **合规** |
| **`tree-sitter-c-sharp`** | C# (P0) 语法库 | `https://github.com/tree-sitter/tree-sitter-c-sharp` | `v0.24.0` | `MIT` | **合规** |
| **`tree-sitter-cpp`** | C++ (P1) 语法库 | `https://github.com/tree-sitter/tree-sitter-cpp` | `v0.23.4` | `MIT` | **合规** |
| **`tree-sitter-c`** | C (P2) 语法库 | `https://github.com/tree-sitter/tree-sitter-c` | `v0.24.2` | `MIT` | **合规** |
| **`tree-sitter-json`** | JSON (P1) 语法库 | `https://github.com/tree-sitter/tree-sitter-json` | `v0.24.8` | `MIT` | **合规** |
| **`tree-sitter-json5`** | JSON5 (P1) 语法库 | `https://github.com/Joakker/tree-sitter-json5` | `v0.1.0` (2025~2026 持续维护提交) | `MIT` | **合规** |
| **`tree-sitter-python`** | Python (P2) 语法库 | `https://github.com/tree-sitter/tree-sitter-python` | `v0.25.0` | `MIT` | **合规** |
| **`tree-sitter-java`** | Java (P2) 语法库 | `https://github.com/tree-sitter/tree-sitter-java` | `v0.23.5` | `MIT` | **合规** |
| **`tree-sitter-rust`** | Rust (P3) 语法库 | `https://github.com/tree-sitter/tree-sitter-rust` | `v0.24.2` | `MIT` | **合规** |
| **`tree-sitter-javascript`** | JavaScript (P3) 语法库 | `https://github.com/tree-sitter/tree-sitter-javascript` | `v0.25.0` | `MIT` | **合规** |
| **`tree-sitter-typescript`** | TypeScript/TSX (P3) 语法库 | `https://github.com/tree-sitter/tree-sitter-typescript` | `v0.23.2` | `MIT` | **合规** |
| **`LLVM / libclang`** | C / C++ (P1/P2) 深度 L3 语义分析 | `https://github.com/llvm/llvm-project` | LLVM 18/19/20+（或 OHOS 同源 LLVM fork） | `Apache-2.0 WITH LLVM-exception` | **合规**（含 LLVM 例外条款，无 GPL 传染，附带 Apache-2.0 通知与许可证文本） |
| **`astral-sh/ty`** *(可选增强)* | Python (P2) 离线静态类型与符号引擎 | `https://github.com/astral-sh/ty` | `v1.0.0` | `MIT` | **合规**（须经 `POC-06` 验证交叉编译与内存） |
| **`oxc-project/oxc`** | JS/TS (P3) 离线解析、作用域与模块路径解析 | `https://github.com/oxc-project/oxc` | `oxc_parser/semantic 0.163.0`, `oxc_resolver 11.25.0` | `MIT` | **合规**（须经 `POC-06` 验证交叉编译） |

- **合规总结**：全套选型 **0 GPL / 0 AGPL / 0 LGPL 强动态链接约束 / 0 商业受限条款（如 UnRAR）**。只需在应用「关于 / 开源许可」页面或安装包资源内附带上述组件的版权声明与 MIT / Zlib / Apache-2.0 许可证全文，即可完全满足开源与 HarmonyOS 应用市场分发合规要求。
