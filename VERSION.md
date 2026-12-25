# CodeReader 版本管理与变更日志 (VERSION)

本文档记录 **CodeReader** (`com.koroto.ohcodereader`) 的正式版本号演进、华为应用市场（AppGallery Connect）版本码对齐规范，以及每个对外/里程碑构建版本的变更摘要。

---

## 版本号规范（与 AppGallery Connect 严格对齐）

CodeReader 统一在以下三处保持版本号一致，避免“应用内展示版本”与“华为开发者中心 / 商店展示版本”不一致：

1. **应用包元数据**：[`AppScope/app.json5`](AppScope/app.json5)（华为开发者中心与系统安装器读取的唯一权威来源）
2. **应用内关于页**：[`entry/src/main/ets/components/OpenSourceLicensesView.ets`](entry/src/main/ets/components/OpenSourceLicensesView.ets)
3. **版本日志与 Git Tag**：本文件 `VERSION.md` 及本地 Git 标签 `vX.Y.Z`

### `versionName` 与 `versionCode` 映射公式

采用语义化版本 `MAJOR.MINOR.PATCH` 与严格单调递增的 HarmonyOS 整型 `versionCode`：

```text
versionCode = MAJOR * 1,000,000 + MINOR * 10,000 + PATCH * 100
```

| 版本 | `versionName` | `versionCode` | 说明 |
| :--- | :--- | :--- | :--- |
| 首个提审基线 | `0.1.0` | `1000100` | 上一次导出 `CodeReader-release-signed.app` 的基线版本（历史遗留编码 `1000100`） |
| 阶段一里程碑 | `1.1.0` | `1010000` | 阶段一纯离线 Git、黑曜紫暗色主题、物理弹簧动效、搜索隔离 |
| 高帧率重构 | `1.1.1` | `1010100` | 方案 A 视口高帧率渲染重构、底部小白条沉浸显示、文件树与工作台动效修复 |
| **当前版本** | **`1.1.2`** | **`1010200`** | **Git 阶段二（历史快照 + 行级 Blame）、可拖拽分栏滑块、统一长按浮窗、PC/Pad 双分栏阅读** |

---

## v1.1.2 (`1010200`) — 2026-12-25

### 新增功能 (Features)

1. **双分栏代码阅读（面向 PC / 2in1 / Pad，直板手机自动隐藏）**
   - **原生 C++ 双画布池**：`CodeDisplayCanvasManager` 支持 `cr_code_surface`（分栏 1）与 `cr_code_surface_1`（分栏 2）两套独立的 Plan A 120Hz 渲染实例、滚动/选区/折叠/Git 变更标记与触摸焦点切换。
   - **横竖屏自适应布局**：横屏自动左右分栏，竖屏自动上下分栏；每个分栏维护独立标签页组与滚动位置，支持跨分栏「移至另一分栏 / 在另一分栏对照打开」，顶栏保持唯一「▾ 已打开标签」分组下拉入口。
   - **Markdown 集成预留**：预置 `TabKind` 与 `lastFocusedMdRelPath` 焦点 `.md` 文件追踪，为下一阶段轻量级 Markdown 分栏渲染做好底层准备。

2. **Git 阶段二（Tier 3：只读历史快照与行级 Blame）**
   - **历史版本快照阅读器（`GitBlobViewer`）**：支持从提交历史与 Diff 面板直接查看任意历史 Commit 下的只读完整文件快照（行号 + 一键跳转该版本行级 Blame + 回到工作区源码）。
   - **行级 Git Blame 视图（`GitBlameViewer`）**：支持从顶栏「Blame」、工作区或历史快照查看每一行的 Commit 短哈希、作者与日期，点击行归属即可反查对应提交详情或历史快照。

### 交互体验优化 (UX Polish)

- **可拖拽胶囊分割滑块（`ResizablePaneDivider`）**：在宽屏工作台与阅读区之间、双分栏之间新增仿系统分栏样式的 1vp 细线 + 居中圆角胶囊滑块，支持手动拖拽调整侧栏宽度（`180–480 vp`）与分栏比例（`25%–75%`）并自动持久化。
- **统一长按 / 拖选浮窗**：移除冗余的纯复制气泡浮窗，长按单词与长按滑动选区统一复用多功能上下文浮窗，拖选时显示已选字符数并支持整段复制。

---

## v1.1.1 (`1010100`) — 2026-12-25

### 性能优化 (Performance)

- **代码视口渲染方案 A（基于 HUAWEI MRO-W00 HDC `hiperf` 实测数据定向优化）**：
  - **可缓存 CPU DRAM 影缓冲（Shadow Bitmap）**：将全部 `OH_Drawing` 文本与矩形光栅化移入 L1/L2/L3 缓存命中的常规内存，彻底消除 `SkARGB32_Opaque_Blitter::blitMask` 直接读取非缓存 DMA 显存导致的 ~29.2 ms/帧瓶颈。
  - **整数像素对齐增量滚动复用（`memmove`）**：常规上下滑动与惯性 Fling 时在影缓冲内直接复用未变像素行，仅重绘新暴露的 2~6 行脏区。
  - **持久 `mmap` 缓存 + 纯只写顺序 `memcpy`**：按 `OHNativeWindowBuffer*` 缓存映射，消除每帧 ~1.04 ms 的 `mmap`/`munmap` 跨核 TLB 刷新。
  - **120Hz 高刷帧率声明与微优化**：注册 `OH_NativeXComponent_SetExpectedFrameRateRange(60..120)` 与动态解析的 `OH_NativeVSync_SetExpectedFrameRateRange(60..120)`；复用 `Brush`/`Pen`/`Rect`、缓存折叠箭头 Typography、LRU 缓存扩容至 `512` 行、节流连续滚动期间 `SCROLL_STATE` 回调。

### 沉浸体验与问题修复 (UI & Fixes)

- **底部手势导航条（“小白条”）沉浸显示**：
  - 在 `EntryAbility` 启用 `setWindowLayoutFullScreen(true)` 并监听 `avoidAreaChange`，顶部严格避让状态栏/挖孔并同步亮暗状态栏图标对比度；底部彻底延伸至物理屏幕边界，侧栏底栏、Toast 与列表尾部安全避让手势条。
- **修复左侧文件树文件夹无法展开**：`toggleDirectoryNode` 改为按 `relPath` 查找 `treeRoots` 真实节点，修复 ArkUI `@Prop` 深拷贝导致仅修改副本的问题。
- **修复亮/暗色模式下工作台按钮动画异常**：消除 `Color.Transparent`（`#00000000`）在亮色模式下的灰暗过渡与暗色模式下默认 `stateEffect` 叠加闪烁，改用纯色底块 `opacity` 平滑过渡。

---

## v1.1.0 (`1010000`) — 2026-12-25

基线对比：距离上一次打包（`06ca99d` / `CodeReader-release-signed.app`，`0.1.0 (1000100)`）之后的全部新增功能与修复。

### 新增功能 (Features)

1. **纯离线只读 Git 引擎接入（阶段一：Tier 1 + Tier 2）**
   - 集成基于 `gitoxide (gix v0.70)` 交叉编译的 HarmonyOS `arm64-v8a` 纯离线只读动态库 `libcodereader_git_ffi.so`（3.85 MiB，仅依赖 `libc.so`，零网络/零 OpenSSL/零 GPL 依赖）。
   - **侧栏第 5 入口（Git 仓库面板）**：适配平板/PC 左侧 Activity Rail 与手机端抽屉 5 分段标签。
   - **仓库概览与只读引用切换**：展示当前 `HEAD` 分支 / Detached HEAD / Unborn 状态，支持展开选择任意本地分支或标签只读浏览提交历史（物理零写盘）。
   - **工作区变更（Working Tree Status）**：实时列出相对 `HEAD` 的 `M` / `A` / `D` / `R` / `U` 文件与暂存/未暂存状态，一键查看 Unified Diff 或跳转阅读区源码。
   - **提交历史与详情（Commit Log & Detail）**：支持“全部提交 / 当前文件历史”切换、50 条分页加载、合并提交标识，点击任意提交可查看完整提交说明、父提交、总增删行与变更文件列表。
   - **任意分支/提交对比（Ref-to-Ref Compare）**：支持自由选择或互换两个分支 / 标签 / Commit OID，生成差异文件列表并查看单文件 Diff。
   - **Unified Diff 阅读器**：主阅读区全宽展示双栏行号、`+/-` 红绿底色、基于 UTF-16 索引的字符级行内差异高亮、Hunk 上下跳转、`3行/6行` 上下文切换、自动换行开关与一键打开工作区源码。
   - **阅读区 Gutter 变更指示条**：在原生 C++ `CodeDisplayCanvas` 行号边栏绘制 `ADD`（绿）、`MOD`（紫/蓝）、`DEL`（红）变更标记，按脏文件集合按需同步（干净文件零额外开销）。

2. **手机端大型 `.git` 阈值检测与并行轻量化异步导入**
   - 手机端沙箱复制导入目录前自动快速测量 `.git` 目录体积。
   - 当 `.git >= 50 MB` 时，**后台立即并行异步开始跳过 `.git` 的项目源码本体复制**，同时弹出轻量化浏览提示窗并实时展示本体复制进度：
     - 选择 **轻量化浏览（推荐 · 跳过 `.git`）**：若本体已复制完可秒开，未完则无缝接力进度条。
     - 选择 **保留完整 Git 记录**：本体完成后进入第二阶段原子补充复制 `.git`；若补充复制超出 500 MB 沙箱上限或空间不足，仍保留并打开已复制的轻量化项目本体。
     - 选择 **取消导入**：立即取消任务并彻底清理临时/沙箱目录。

3. **黑曜紫暗色主题重设计与日/月主题切换按钮**
   - 重新设计暗色主题色板：90%–95.5% 阶梯黑曜紫底色（`#0B0A0F` → `#100F14` → `#14131A` → `#191721` → `#201D2B`），搭配契合应用图标的深皇家紫强调色（`#7243E6` / `#B89BFF`），同步更新 ArkUI 与 C++ `CodeDisplayCanvas` 语法高亮及 Git Diff 色板；亮色主题 100% 保持原貌。
   - 启动应用时始终跟随系统深/浅色模式；在左下角「仓库」按钮上方（以及手机抽屉底栏、单文件顶栏、欢迎页顶栏）新增「太阳/月亮」图标按钮支持随时手动切换。

4. **全应用物理弹簧转场动效**
   - 新增 [`MotionTokens.ets`](entry/src/main/ets/theme/MotionTokens.ets) 物理弹簧曲线体系（局部动画 `>= 200 ms`，全局转场 `>= 300 ms`），覆盖层级转场、新建/导入弹窗、编辑/删除管理弹窗、搜索面板、抽屉与文件树/大纲/搜索分组/开源许可折叠展开动画（含箭头平滑旋转）。

### 问题修复与合规更新 (Fixes & Compliance)

- **严格限定搜索范围为当前打开项目**：
  - C++ `SemanticService` 在 `index_meta` 持久化 `root_path`，同 `projectId` 根目录变化时自动重置旧索引库。
  - ArkTS `WorkspaceStore` 在切换项目/授权失效/同名沙箱覆盖时清理旧索引并校验异步 `targetProjectId`，面板明确提示 `范围: 当前项目「...」`。
- **开源许可与文档合规**：
  - 在「关于与开源许可」页与 `THIRD_PARTY_LICENSES.md` 补充 `gitoxide (gix v0.70, MIT OR Apache-2.0)` 声明。
  - 同步 `AppScope/app.json5` 与应用内关于页版本号至 `1.1.0 (1010000)`。

---

## v0.1.0 (`1000100`) — 2026-12-25（历史提审基线）

对应提交：`06ca99d`（打包产物 `dist/CodeReader-release-signed.app`）。

- 11 语言纯离线物理只读源码阅读器（GDScript、C#、C、C++、Java、Python、Rust、JavaScript、TypeScript/TSX、JSON、JSON5）。
- Tree-sitter L1/L2 语法高亮、代码大纲、折叠与括号匹配；SQLite 3.55.0 WAL FTS5 符号索引；libclang / oxc L3 语义定义、实现与引用导航。
- 硬件加速只读代码视口（单指惯性缓停滚动、滚轮急停、四边弹性越界回弹）。
- 商户与上架审核适配：关于页补充开发者信息、开源许可默认折叠、窄屏双行头部适配、导入卡片点击即时反馈与延迟资源解压优化。
