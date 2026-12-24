# CodeReader 总体软件架构设计说明书（ARCHITECTURE）

- **产品名称**：CodeReader（`com.koroto.ohcodereader`）
- **目标平台基线**：HarmonyOS API 26 (`26.0.0` / `26.0.1`) Stage 模型、纯 `arm64-v8a` 架构、HAP/APP `< 2 GB`
- **文档版本**：v1.0（阶段 3 正式交付版）
- **前置基线**：[PRD.md](file:///vol2/1000/code/Antigravity/CodeReader/PRD.md)（v1.0 已确认）、[TECHNICAL_FEASIBILITY.md](file:///vol2/1000/code/Antigravity/CodeReader/TECHNICAL_FEASIBILITY.md)、[LANGUAGE_SUPPORT_MATRIX.md](file:///vol2/1000/code/Antigravity/CodeReader/LANGUAGE_SUPPORT_MATRIX.md)、[POC_VERIFICATION_CHECKLIST.md](file:///vol2/1000/code/Antigravity/CodeReader/POC_VERIFICATION_CHECKLIST.md)（含 MatePad Pro & Pura 70 双真机实测基线）
- **当前状态**：已确认（已进入阶段 4 界面与交互设计）

> **架构标记约定**
> - `【已确认需求约束】`：源自 [PRD.md](file:///vol2/1000/code/Antigravity/CodeReader/PRD.md) 的硬性功能与非功能边界，架构必须 100% 满足，严禁删减或越界扩充。
> - `【双真机已验证架构决策】`：经阶段 2.5 容器单测及 `HUAWEI MatePad Pro` / `HUAWEI Pura 70`（API 26）真机实测锁定的技术方案与系统级不变量。
> - `【技术建议】`：架构师在满足 PRD 前提下给出的工程分层、缓存容量、并发线程配比与内部协议设计，供本阶段评审确认。
> - `【待 POC-05/06 校准项】`：已被隔离在 `LanguageAnalysisAdapter` 统一抽象接口之后的 P1~P3 特定语言引擎细节（裁剪版 `libclang.so` 内存上限、Python `astral-sh/ty` vs PEP 484 静态绑定器最终二选一），其内部替换不影响主干架构。

---

## 1. 架构设计原则与核心系统不变量（Invariants）

在拆分具体模块之前，全系统确立以下 **6 条不可违背的架构级不变量**（任何模块在设计、实现与演进中均不得破坏）：

### 1.1 双层物理只读不变量（Read-Only Invariant）`【已确认需求约束】【双真机已验证架构决策】`
- **背景实证**：双真机 `POC-01` 实测发现，尽管应用通过 `fileShare.persistPermission` 申请的是 `OperationMode.READ_MODE`，但共享存储底层 FUSE 挂载对 Native POSIX `open(..., O_WRONLY)` **不会由内核强制返回 `EACCES`/`EROFS`（`O_WRONLY_denied=NO`）**。
- **架构落地**：
  1. 全系统除“沙箱导入/解压器（仅允许写 `<filesDir>/projects/.staging_*` 与 `<tempDir>/single_files/*`）”与“沙箱持久化存储（仅允许写 `<filesDir>/indexes/*`、`<filesDir>/state/*`）”两个受控沙箱目录外，**源码读取通道统一收口至只读虚拟文件系统 `ReadOnlyVfs`**；
  2. `ReadOnlyVfs` 在接口定义上**不存在任何写入、截断、创建、重命名、修改属性或删除方法**，底层系统调用硬编码锁死 `O_RDONLY | O_CLOEXEC`（ArkTS 侧硬编码 `fs.OpenMode.READ_ONLY`）；
  3. 所有第三方原生解析库（如 `libclang`、SQLite）的工作目录、临时文件环境变量（`TMPDIR`）及预编译缓存 100% 强制指向应用私有沙箱 `<cacheDir>/engine_tmp/`，确保用户原始授权目录实现 **0 字节修改、0 新增隐藏文件**。

### 1.2 纯离线零网络不变量（Zero-Network Invariant）`【已确认需求约束】`
- `module.json5` 严禁声明 `ohos.permission.INTERNET` 及任何网络相关权限；全量 C/C++/Rust 原生库编译期禁用网络、遥测、在线符号下载特性，所有 11 种语言的语法表与内置标准头文件（如 Clang `resource_include`）随 HAP 安装包本地内置。

### 1.3 渲染管线“VSync 帧合并 + LRU 排版缓存”不变量 `【双真机已验证架构决策】`
- **背景实证**：双真机 `POC-03` 实测表明，若在 `TouchMove` 中无缓存同步新建并排版（`OH_Drawing_TypographyLayout`）40 行代码 + 40 个行号，单帧耗时达 `44.88 ms`（MatePad Pro）至 `67.01 ms`（Pura 70）。
- **架构落地**：
  1. **输入与渲染解耦**：`TouchEvent` / `MouseEvent` 回调严禁直接执行 `RenderFrame`，仅更新视口状态并调用 `OH_NativeVSync_RequestFrame` 合并渲染请求（每个屏幕刷新周期至多绘制 1 帧）；
  2. **段落对象缓存**：`CodeDisplayModule` 内置 **256 行容量的 `LineTypographyLruCache`**，缓存已完成 HarfBuzz 字形排版的 `OH_Drawing_Typography*`；常规滚动每帧仅新进入视口的 1~3 行执行 `Layout`（`< 2 ms`），其余可视行直接复用缓存执行 `Paint`；
  3. **行号轻量化绘制**：行号栏纯 ASCII 数字采用共享单字体预测量等宽字形绘制，禁止为每个行号单独构建富文本段落处理器。

### 1.4 物理坐标与视觉坐标“0 行 0 列误差”不变量 `【已确认需求约束】【双真机已验证架构决策】`
- **背景实证**：`OH_Drawing_Typography` 的命中测试与选区矩形接口以 **UTF-16 代码单元（Code Units）** 计数，而 Tree-sitter / `libclang` 以 **UTF-8 字节偏移** 计数，UI 跳转与状态展示以 **1-based 物理行号 + 0-based Unicode 字符列号** 计数，且 `\t` 需按 4 列制表位（Tab Stop）对齐渲染。
- **架构落地**：由 `TextDecoderModule` 统一生成规范化行偏移表（剥离 `\r\n` 与 `\n`）与单行双向映射结构 `ExpandedLineMapping`（维护 `UTF-16 索引 ↔ 原始字符列 ↔ 原始 UTF-8 字节偏移` 映射数组），全系统所有模块（行号显示、单击命中、自由选区、查找高亮、大纲/定义/引用跳转、历史栈恢复）强制共享此单一坐标转换源。

### 1.5 语义诚实边界不变量（Semantic Honesty Invariant）`【已确认需求约束】`
- 严格区分 L1（语法阅读）、L2（结构分析）、L3（跨文件语义分析）。当遇到动态类型未标注、缺少外部 SDK 头文件/程序集源码、宏未展开或数据格式（JSON/JSON5）不适用 L3 时，`LanguageAnalysisAdapterModule` 必须返回精确的 `SemanticStatus` 枚举原因码交由 UI 诚实提示，**在架构上物理切断从“语义跳转/查找引用”向“全文同名字符串/正则匹配”静默回退的任何路径**。

### 1.6 职责单一与反巨型组件原则（No God-Class / No Monolithic Page）`【已确认需求约束】`
- ArkTS 页面与自定义组件仅负责**声明式壳层布局、原生系统 Picker/Want 生命周期桥接、轻量面板列表展示与顶层浮层渲染**，单个 `.ets` 组件文件不承载文件遍历、编码解析、SQL 查询或搜索匹配逻辑。
- 重计算、文件流读取、解压、语法解析、语义绑定、SQLite 索引、全文流式搜索与代码视口绘制全部下沉至职责正交的 **Native C++ 模块**，通过窄接口门面（Facade）与 NAPI 异步通道协同。

---

## 2. 总体分层架构设计

### 2.1 五层架构拓扑

CodeReader 采用 **“薄 ArkTS 声明式交互壳 + 厚 Native C++ 模块化内核”** 的单进程五层架构：

1. **L5 表现与系统集成层（ArkTS UI & Stage Ability Layer）**：承载 `EntryAbility`（冷热启动与外部单文件 `Want` 捕获）、三端自适应工作台页面壳（PC/Pad 桌面分栏、手机抽屉面板）、多标签栏视图、文件树虚拟列表、三个严格独立的搜索面板、引用/大纲/历史面板，以及叠加在 `XComponent` 之上的轻量上下文操作浮层。
2. **L4 跨语言通信与任务调度层（NAPI Bridge & Priority Task Scheduler Layer）**：封装 Promise 异步调用（`napi_async_work`）、流式增量推送通道（`napi_threadsafe_function`）、二进制紧凑传输缓冲（`ArrayBuffer` 零拷贝序列化）、全局任务取消令牌注册表（`CancellationRegistry`）与双队列分级线程池（高优当前阅读交互队列 + 低优后台索引/解压/全项目搜索队列）。
3. **L3 阅读会话与核心业务编排层（Workspace & Navigation Domain Layer）**：包含项目管理、多标签页状态机、导航历史栈、文件树构建器、文件内查找、项目全文搜索、符号搜索、定义与引用导航协调器。
4. **L2 代码渲染、解码与多语言分析引擎层（Rendering, Decoding & Polyglot Analysis Layer）**：包含 `XComponent + OH_Drawing` 渲染引擎（含 VSync 调度器、256 行 LRU 排版缓存、手势状态机）、严格文本解码与三级大文件保护模块、Tree-sitter 统一 L1/L2 解析模块、异构 L3 语言分析适配模块（`ILanguageSemanticAdapter` 及其四类原生后端）。
5. **L1 只读文件访问与沙箱持久化底座（ReadOnly VFS & Sandbox Storage Layer）**：包含文件导入器（目录原地挂载、手机沙箱原子复制、`minizip-ng` 七重安全解压、单文件临时副本）、权限激活与外部变更探测器、`ReadOnlyVfs` 只读 I/O 守卫、内嵌 `SQLite 3.55.0` WAL 连接池、缓存与会话持久化管理器。

### 2.2 总体架构图

```mermaid
flowchart TD
    subgraph L5["L5: ArkTS 表现与系统集成层 (Stage UIAbility & Declarative UI)"]
        UI_Entry["EntryAbility\n(冷热启动 / viewData 单文件捕获 / onMemoryLevel)"]
        UI_Shell["自适应工作台壳层\n(PC & Pad 常驻分栏 / 手机抽屉布局)"]
        UI_Panels["独立功能面板集\n(文件树 | 标签栏 | 文件内查找 | 全文搜索 | 符号搜索 | 引用 | 大纲 | 历史)"]
        UI_Overlay["代码区顶层轻量浮层\n(跳转定义/实现/查找引用/复制 & 状态警示条)"]
        UI_XComp["XComponent (SURFACE)\n纯只读代码视口宿主 (0 IME)"]
    end

    subgraph L4["L4: NAPI 零拷贝桥接与优先级并发调度层"]
        NAPI_Facade["NAPI 模块门面 & ArrayBuffer 紧凑编解码器"]
        TSFN_Bus["流式事件总线 (napi_threadsafe_function)\n(进度条 / 搜索批次 / 手势浮层事件 / 外部变更通知)"]
        Sched["分级优先级线程池 & CancellationRegistry\n(高优交互队列 2 线程 | 低优后台队列 2~4 线程)"]
    end

    subgraph L3["L3: 阅读会话与核心业务模块层 (Native C++ / ArkTS 协同)"]
        M03["M03 项目管理模块\n(项目会话 vs 单文件挂起/恢复 & 沙箱空间管理)"]
        M04["M04 文件树模块\n(零排除懒加载 / 禁读 .gitignore)"]
        M07["M07 多标签页管理模块\n(唯一路径复用 / 独立滚动与折叠状态)"]
        M15["M15 导航历史模块\n(Back/Forward 四元组历史栈)"]
        M11["M11 文件内搜索模块\n(子串 + Aa 默认开)"]
        M12["M12 项目全文搜索模块\n(默认排除 + 指定子目录穿透)"]
        M13["M13 符号搜索模块\n(100% 真实解析符号查询)"]
        M14["M14 定义与引用导航模块\n(单目标直跳 / 多候选 / 诚实失败原因)"]
    end

    subgraph L2["L2: 高性能渲染、文本解码与多语言语义层 (Native C++ / Rust)"]
        M05["M05 文本解码模块\n(UTF-8/16 状态机 / 二进制拦截 / 5M-50M 三级保护 / Tab-UTF16 映射)"]
        M06["M06 代码显示模块\n(OH_Drawing + NativeVSync + 256行 Typography LRU + 手势状态机)"]
        M08["M08 代码解析模块\n(Tree-sitter v0.27.3 L1 高亮 & L2 折叠/括号/大纲 + JSON5 容错)"]
        M09["M09 语言分析适配模块 (ILanguageSemanticAdapter)"]
        B_TS["后端 A: 原生静态类型/OOP绑定器\n(P0 GDScript, P0 C#, P2 Java, P3 Rust)"]
        B_CLANG["后端 B: 进程内裁剪版 libclang.so\n(P1 C++, P2 C 单 TU 流水线)"]
        B_PY["后端 C: Python 静态语义后端\n(P2 astral-sh/ty 或 PEP484 绑定器)"]
        B_OXC["后端 D: oxc 解析与模块绑定后端\n(P3 JavaScript, TypeScript)"]
    end

    subgraph L1["L1: 文件导入、只读 VFS 与沙箱持久化底座"]
        M01["M01 文件导入模块\n(原地目录 / 手机 <500M 原子复制 / minizip-ng 七重安全解压 / 临时单文件)"]
        M02["M02 文件访问与权限管理模块\n(fileshare 授权激活 / ReadOnlyVfs 强制 O_RDONLY / 外部变更检测)"]
        M10["M10 本地索引模块\n(SQLite 3.55.0 WAL 单写多读 + .gitignore 作用域引擎 + 增量失效)"]
        M16["M16 缓存和持久化模块\n(会话状态恢复 / 三级内存 LRU / .staging 与临时文件自愈清理)"]
    end

    UI_Entry --> M01
    UI_Entry --> M03
    UI_Shell --> UI_Panels
    UI_Shell --> UI_XComp
    UI_Shell --> UI_Overlay
    UI_Panels <--> NAPI_Facade
    UI_Overlay <--> TSFN_Bus
    UI_XComp <--> M06

    NAPI_Facade --> Sched
    TSFN_Bus <--> M06
    TSFN_Bus <--> Sched

    Sched --> M01
    Sched --> M03
    Sched --> M04
    Sched --> M10
    Sched --> M11
    Sched --> M12
    Sched --> M13
    Sched --> M14

    M03 --> M07
    M03 --> M16
    M07 --> M05
    M07 --> M06
    M14 --> M09
    M14 --> M10
    M14 --> M15
    M13 --> M10
    M11 --> M05
    M12 --> M02
    M12 --> M05

    M06 --> M05
    M06 --> M08
    M09 --> M08
    M09 --> B_TS
    M09 --> B_CLANG
    M09 --> B_PY
    M09 --> B_OXC
    M10 --> M08
    M10 --> M09
    M10 --> M16

    M01 --> M02
    M01 --> M16
    M04 --> M02
    M05 --> M02
```

---

## 3. 16 个核心模块职责边界与接口划分

为杜绝模块耦合与职责蔓延，以下对全部 **16 个核心模块**逐一定义**核心职责、明确不负责的边界（Anti-Responsibilities）、归属层与对外核心接口**。

### 3.1 模块关系总图

```mermaid
flowchart LR
    M01["M01 文件导入"] --> M02["M02 文件访问与权限 (ReadOnlyVfs)"]
    M01 --> M03["M03 项目管理"]
    M01 --> M16["M16 缓存和持久化"]

    M03 --> M02
    M03 --> M04["M04 文件树"]
    M03 --> M07["M07 多标签页管理"]
    M03 --> M10["M10 本地索引"]
    M03 --> M15["M15 导航历史"]
    M03 --> M16

    M04 --> M02
    M07 --> M05["M05 文本解码"]
    M07 --> M06["M06 代码显示"]
    M07 --> M16

    M06 --> M05
    M06 --> M08["M08 代码解析 (L1/L2)"]
    M06 --> M14["M14 定义与引用导航"]

    M11["M11 文件内搜索"] --> M05
    M11 --> M06

    M12["M12 项目全文搜索"] --> M02
    M12 --> M05
    M12 --> M07
    M12 --> M15

    M13["M13 符号搜索"] --> M10
    M13 --> M07
    M13 --> M15

    M14 --> M09["M09 语言分析适配 (L3)"]
    M14 --> M10
    M14 --> M07
    M14 --> M15

    M10 --> M02
    M10 --> M05
    M10 --> M08
    M10 --> M09
    M10 --> M16
```

### 3.2 16 模块逐项职责契约表

| 编号 | 模块名称 | 运行驻留层 | 核心职责（做什么） | 严格职责禁区（不做什么） |
| :--- | :--- | :--- | :--- | :--- |
| **M01** | **文件导入模块**<br>`FileImportModule` | ArkTS Picker 壳 + Native C++ 执行器 | 1. 拉起系统 `DocumentViewPicker` 选择目录或 `.zip`；<br>2. PC/Pad 目录委托 M02 建立持久化只读授权；<br>3. 手机目录执行 `< 500 MB` 预扫描校验（支持中途取消）与 `.staging_<uuid>` 原子复制入私有沙箱；<br>4. `.zip` 执行 `minizip-ng` 七重安全校验（魔数、加密拦截、Zip Slip、软链逃逸、手机 `< 500 MB` / PC&Pad `< 2 GB` 实时字节截断、磁盘余量、CRC32）、同名项目冲突三选一（直接打开 / 原子覆盖 / 重命名并存）；<br>5. 接收 `EntryAbility` 的 `viewData` 单文件 `Want`，只读流式复制到 `<tempDir>/single_files/<session_id>/`。 | 不管理已打开项目的长期会话；不直接解析代码语法；绝不向用户原始目录写入任何文件。 |
| **M02** | **文件访问与权限管理模块**<br>`FileAccessModule` | ArkTS `@ohos.fileshare` + Native C++ `ReadOnlyVfs` | 1. 封装 `persistPermission`、`activatePermission`、`revokePermission`（固定 `READ_MODE`），检测授权失效（`201`/`801`/`13900001` 或目录被移走）并输出恢复引导状态；<br>2. 提供全系统唯一源码读取接口 `ReadOnlyVfs`（底层强制 `O_RDONLY | O_CLOEXEC`，无任何写方法）；<br>3. 对 PC/Pad 原地项目已打开标签文件执行按需 `stat(mtime_ns, size)` 校验与当前激活文件单点 `Watcher` 外部变更检测。 | 不套用 `.gitignore` 过滤目录；在未经用户点击「重新加载」前绝不静默刷新用户正在阅读的缓冲区。 |
| **M03** | **项目管理模块**<br>`ProjectManager` | ArkTS 状态桥 + Native C++ 会话核心 | 1. 维护“空状态 / 项目模式活动会话 / 单文件模式（含自动挂起并随时恢复原项目会话）”顶层状态机；<br>2. 管理历史项目列表（明确标记 `IN_PLACE_AUTHORIZED` 本地授权目录 vs `SANDBOX_COPY` 沙箱副本）；<br>3. 提供「持久化私有沙箱管理」能力：统计每个沙箱项目副本与每个 `.db` 索引库字节占用，支持单项删除沙箱项目、清空/重建单项目索引、一键清理失效缓存。 | 移除“本地授权目录”历史记录时，仅删除沙箱索引缓存与释放 URI 授权，严禁触碰原目录。 |
| **M04** | **文件树模块**<br>`FileTreeModule` | Native C++ 目录读取 + ArkTS 虚拟树视图 | 1. 基于 `ReadOnlyVfs` 按需懒加载展开指定目录直接子项（避免百万文件仓库打开瞬间全盘阻塞）；<br>2. **100% 零排除展示**：完整呈现 `.git`、`node_modules`、`build`、隐藏文件与二进制文件；<br>3. 同级按“目录在前、文件在后，组内 UTF-8 名称大小写不敏感字典序（同名区分大小写兜底）”稳定排序；<br>4. 支持“在文件树中定位高亮当前激活标签文件”及外部文件删除后的局部目录节点刷新。 | **严禁**读取或应用 `.gitignore` / 内置排除目录列表；不预读文件内容。 |
| **M05** | **文本解码模块**<br>`TextDecoderModule` | Native C++ | 1. 采样文件头并严格识别 `UTF-8`、`UTF-8 BOM`（剥离首字符 `U+FEFF`）、`UTF-16 LE`、`UTF-16 BE`；<br>2. 排除合法 UTF-16 后检测 `0x00` 与控制字符比例拦截二进制文件；<br>3. 非法 UTF-8 / 孤立 UTF-16 代理项显式替换为 `U+FFFD` 并置位 `has_encoding_warning = true`（驱动 UI 顶部警示条并通知索引模块跳过语义索引）；<br>4. 执行单文件体积三级分流（`≤ 5 MB` 全功能；`5 MB ~ 50 MB` 或单行 `> 10,000` 字符启用精简阅读模式；`> 50 MB` 拦截跳过）；<br>5. 统一剥离 `LF`/`CRLF` 构建 `LineOffsetTable`，并提供 `Tab(4列) ↔ UTF-16 ↔ Unicode字符列 ↔ UTF-8字节` 双向零误差映射。 | 不猜测 GBK / Shift-JIS 等遗留编码；严禁静默吞掉非法字节导致列偏移错位。 |
| **M06** | **代码显示模块**<br>`CodeDisplayModule` | Native C++ (`XComponent` + `OH_Drawing` + `NativeVSync`) + ArkTS 顶层浮层 | 1. 接管 `XComponent(SURFACE)` 的 `OHNativeWindow` 硬件缓冲区（严格按 `BufferHandle->stride` 对齐渲染）；<br>2. 实现 `OH_NativeVSync` 帧合并渲染调度与 **256 行 `LineTypographyLruCache`**；<br>3. 同帧绘制固定左侧行号栏（横向滚动不动，软换行续行留空，折叠块跳过隐藏物理行号）、折叠指示器、当前行高亮、括号配对高亮、单击同词全文可视区高亮、查找匹配高亮、跨行自由选区及 L1 语法着色代码；<br>4. 执行三端统一手势状态机（单击同词高亮 / 长按350ms不动或右键弹浮层 / 长按拖动或鼠标左右键拖动跨行选区 / `Ctrl+左键`跳定义 / 双指或 `Ctrl+滚轮` 字号缩放锚点保持）；<br>5. 跟随系统深浅色模式切换内置双套高对比护眼配色；全程 **0 次弹起系统软键盘（IME）**。 | 不提供任何光标插入、键盘编辑输入或自定义主题编辑器；不在 `TouchMove` 中无缓存同步重排整屏文本。 |
| **M07** | **多标签页管理模块**<br>`TabManager` | Native C++ 状态表 + ArkTS 标签栏 UI | 1. 以项目内规范化相对路径（或单文件唯一会话 ID）作为唯一键复用已打开标签，严禁同一文件重复开多标签；<br>2. 独立保存与恢复每标签的 `{ 纵向首行与像素偏移, 横向像素偏移, 当前激活行, 已折叠区间集合, 软换行状态 }`；<br>3. 支持关闭当前、关闭其他、关闭全部，以及标签溢出时的横向顺滑滚动与下拉列表快速切换；<br>4. 变更实时同步至 M16 以支持应用重启恢复。 | 不为每个后台未激活标签常驻保留多份 `XComponent` 画布实例（后台标签仅保存轻量视图状态与 LRU 解码缓冲，共享单一活动渲染视口以节约移动端显存）。 |
| **M08** | **代码解析模块**<br>`CodeParsingModule` | Native C++ (`tree-sitter v0.27.3`) | 1. 统一托管 11 种语言的编译期静态链接 Tree-sitter 语法表；<br>2. 对 `≤ 5 MB` 源码文件执行容错 CST/AST 解析（局部语法错误隔离在 `ERROR` 节点，绝不崩溃）；<br>3. 基于预编译 Tree-sitter Queries / `TSTreeCursor` 提取：L1 语法高亮区间流、L2 可折叠代码块区间、邻近开闭括号配对位置（`()`/`[]`/`{}`）、L2 层级文件大纲（含 JSON / JSON5 完整键值层级树，配备纯 C++ 容错 JSON5 大纲兜底器）。 | 不执行跨文件符号解析；不对 `> 5 MB` 精简模式大文件或二进制文件强行构建全量 AST。 |
| **M09** | **语言分析适配模块**<br>`LanguageAdapterModule` | Native C++ / Rust 进程内异构后端 | 1. 定义统一的进程内离线语义引擎抽象接口 `ILanguageSemanticAdapter`；<br>2. 按语言路由至四类原生后端（P0 GDScript/C# & P2 Java & P3 Rust 原生静态绑定器；P1/P2 C++/C 裁剪版 `libclang.so` 单 TU 提取器；P2 Python `ty`/PEP484 后端；P3 JS/TS `oxc` 模块与作用域后端）；<br>3. 处理 GDScript `project.godot` (`res://` 与 `[autoload]`)、C# `partial` 跨文件合并、C/C++ `compile_commands.json` 异机路径内存重映射与无配置头文件启发式扫描；<br>4. 输出精确符号表、类型继承/实现边、跨文件引用边及诚实边界状态码 `SemanticStatus`。 | 绝不依赖外部子进程或系统 JVM/.NET/Node/Python 运行时；**严禁在无法静态确证时回退为同名纯文本匹配**；JSON/JSON5 固定返回 `NOT_APPLICABLE_DATA_FORMAT`。 |
| **M10** | **本地索引模块**<br>`LocalIndexModule` | Native C++ (`SQLite 3.55.0` WAL) | 1. 管理每项目独立的 `<filesDir>/indexes/<project_id>.db`（WAL 模式，1 写连接 + N 只读查询连接池）；<br>2. 内置目录作用域过滤器（硬编码排除 `.git` 等 18 个常见构建/依赖目录 + 层级 `.gitignore` 规则解析器 + 跳过二进制/异常编码/`> 5 MB` 文件）；<br>3. 编排两阶段后台索引流水线（阶段 A 单文件声明入库 → 阶段 B 跨文件绑定与引用入库），支持随时取消与实时进度百分比广播；<br>4. 冷启动基于 `(rel_path, size, mtime_ns)` 指纹做增量校验；PC/Pad 外部文件重载时利用 `file_deps` 表执行级联增量重索引。 | 不影响文件树模块的全量展示；用户从文件树手动点开被排除目录内的单个源码文件时，仍允许 M08 为该单文件提供内存中即时 L1 高亮与 L2 大纲，但不写入项目全局索引库。 |
| **M11** | **文件内搜索模块**<br>`InFileSearchModule` | Native C++ 匹配器 + ArkTS 独立面板 #1 | 1. 仅针对当前激活文本标签缓冲区执行连续子串搜索（支持 `≤ 50 MB` 文件）；<br>2. 提供 `Aa` 区分大小写开关（**默认开启**）；<br>3. 实时返回总匹配数与匹配区间列表 `(line, startCol, endCol)`，通知 M06 区分渲染“全部匹配项”与“当前选中匹配项”并将选中项滚动至视口中央。 | 不与全项目搜索或符号搜索合并入口；不提供正则、全字匹配、模糊匹配或搜索替换。 |
| **M12** | **项目全文搜索模块**<br>`ProjectSearchModule` | Native C++ 多线程流式扫描 + ArkTS 独立面板 #2 | 1. 仅项目模式可用；默认应用与 M10 一致的排除规则（18 个内置排除目录 + `.gitignore` + 跳过二进制与 `> 50 MB` 文件）；<br>2. **子目录穿透能力**：当用户在面板显式指定某子目录（哪怕是 `build/gen` 或 `vendor/foo`）时，直接穿透默认目录排除规则遍历该子目录内的文本文件；<br>3. 纯连续子串匹配（SIMD/`memmem` 加速）+ `Aa` 开关（**默认开启**）；<br>4. 通过 `TSFN` 分批流式推送 `{ 相对路径, 物理行号, 列区间, 单行代码摘要 }`，支持毫秒级中途取消。 | 不阻塞 UI 主线程与当前标签页阅读；单文件阅读模式下隐藏并禁用。 |
| **M13** | **符号搜索模块**<br>`SymbolSearchModule` | Native C++ SQLite 只读查询 + ArkTS 独立面板 #3 | 1. 仅项目模式可用；100% 查询 M10 SQLite `symbols` 表（`Aa` 开启查 `name`，`Aa` 关闭查 `name_lower`，**默认开启 `Aa`**）；<br>2. 若 M10 后台索引仍在运行，同步读取索引进度并在面板顶部固定提示“后台索引构建中（XX%），当前结果可能尚不完整”；<br>3. 输出符号类型（`Class`/`Struct`/`Interface`/`Enum`/`Function`/`Method`/`Property`/`Variable`/`Signal`）、符号名、所属容器名、相对路径与定义行号。 | **严禁**混入注释、字符串字面量或未经语法树确证的普通文本行。 |
| **M14** | **定义与引用导航模块**<br>`DefRefNavModule` | Native C++ 导航协调器 + ArkTS 候选弹窗/引用面板 | 1. 统一处理「跳转到定义」、「跳转到实现」、「查找引用」与「转到行号（`1 ~ N` 校验）」；<br>2. 结合当前打开文件的即时 AST 与 M10 持久化语义表（`symbols`、`type_relations`、`references`）解析目标；<br>3. 单一静态目标直接驱动 M07 打开/复用标签定位并通知 M15 压栈；多合法静态候选（如接口存在多个实现类）返回候选签名列表弹窗供用户选择；失败或不支持时返回精确 `SemanticStatus` 原因提示；<br>4. 查找引用结果输出至独立引用面板（含总条数、相对路径、行号、所在行上下文），排除同名异作用域符号。 | 严禁在找不到静态定义或引用时静默退化为全文字符串搜索。 |
| **M15** | **导航历史模块**<br>`NavHistoryModule` | Native C++ 历史栈 + ArkTS 前进/后退按钮 | 1. 维护每项目会话独立的双向导航历史栈（容量上限建议 `200` 步），精确记录四元组 `{ canonicalRelPath, physicalLine, charCol, scrollOffsetLine }`；<br>2. 仅在跨位置显式跳转（跳定义、跳实现、点击引用、点击符号搜索结果、点击全文搜索结果、点击文件大纲跨行跳转、转到行号）时压入“起跳前位置”与“落点位置”；<br>3. 严格执行栈分支裁剪：后退至历史节点 `K` 后若发起新跳转，清空 `K` 之后的原前进分支；自由滚动浏览不污染跳转栈。 | 不因单纯手指滑动或滚轮浏览连续压栈。 |
| **M16** | **缓存和持久化模块**<br>`CachePersistenceModule` | Native C++ + ArkTS Preferences | 1. 统一规划应用私有沙箱目录结构，持久化保存历史项目注册表、最后活动项目、多标签页列表与各自阅读行号/折叠状态；<br>2. 协调内存三级 LRU 缓存（解码文档缓冲 LRU、256 行 `OH_Drawing_Typography` LRU、活动标签 Tree-sitter `TSTree` LRU）；<br>3. 监听 `AbilityStage.onMemoryLevel` 在系统内存紧张时按序收缩后台缓存；<br>4. 每次冷启动自动扫描并物理清除崩溃残留的 `<filesDir>/projects/.staging_*` 与 `<tempDir>/single_files/*`。 | 绝不在用户授权的外部项目目录中写入 `.codereader` 等任何状态或缓存文件。 |

---

## 4. 关键数据结构与数据库 Schema 设计

### 4.1 沙箱物理存储目录规范 `【技术建议】`

应用所有内部状态与副本 100% 收敛在 HarmonyOS Stage 模型应用沙箱的以下固定子目录中，职责互不交叉：

```text
<Application Sandbox>
├── filesDir/                                 # 持久化私有沙箱 (随应用长期保留)
│   ├── state/
│   │   ├── projects_registry.json            # 历史项目注册表 (区分本地授权目录 vs 沙箱副本)
│   │   └── sessions/
│   │       └── <project_id>.session.json     # 该项目的打开标签序列、各标签滚动行/折叠区间、导航历史栈
│   ├── projects/                             # 沙箱项目副本根目录 (手机复制目录 & 全端解压的 .zip 项目)
│   │   ├── .staging_<uuid>/                  # [临时原子导入区] 仅导入/解压期存在，成功即 rename，冷启动自动清扫
│   │   └── <project_folder_name>/            # 正式只读源码副本 (导入完成后仅通过 ReadOnlyVfs O_RDONLY 访问)
│   └── indexes/                              # 持久化符号与语义索引数据库目录
│       ├── <project_id>.db                   # 每项目独立 SQLite 3.55.0 数据库文件 (清理项目时一键 unlink)
│       ├── <project_id>.db-wal
│       └── <project_id>.db-shm
├── cacheDir/                                 # 可随时重建的引擎运行期缓存
│   └── engine_tmp/
│       └── clang_tmpdir/                     # libclang 隔离 TMPDIR (严禁落入原项目目录)
└── tempDir/                                  # 临时私有沙箱 (退出单文件即焚 & 每次冷启动全量清空)
    └── single_files/
        └── <session_uuid>/<original_name>    # 系统文件管理器“以 CodeReader 打开”的只读单文件临时副本
```

### 4.2 项目、会话与多标签核心数据结构（C++ / ArkTS 映射）

```cpp
namespace codereader::domain {

enum class ProjectSourceKind : uint8_t {
    IN_PLACE_AUTHORIZED = 1, // PC / Pad 原地持久化只读授权目录
    SANDBOX_DIR_COPY    = 2, // 手机端 (< 500 MB) 原子复制到私有沙箱的目录副本
    SANDBOX_ZIP_EXTRACT = 3  // 全设备 .zip 安全解压到私有沙箱的项目副本
};

enum class WorkspaceMode : uint8_t {
    WELCOME_IDLE      = 0, // 未打开任何项目或单文件
    PROJECT_ACTIVE    = 1, // 正常项目阅读模式
    SINGLE_FILE_MODAL = 2  // 外部单文件阅读模式（若此前有打开项目，原项目会话处于 SUSPENDED 挂起态）
};

struct ProjectDescriptor {
    std::string project_id;          // SHA-256(source_kind + canonical_uri_or_sandbox_rel) 前 16 字节 hex
    std::string display_name;        // 项目显示名
    ProjectSourceKind source_kind;
    std::string external_uri;        // IN_PLACE_AUTHORIZED 时的持久化授权 URI；沙箱副本为空
    std::string root_fs_path;        // 实际只读访问的本地文件系统根路径
    uint64_t sandbox_bytes_used = 0; // 沙箱项目副本物理占用字节（原地目录为 0）
    uint64_t index_db_bytes     = 0; // 对应 <project_id>.db 占用字节
    int64_t last_opened_epoch_ms = 0;
    bool auth_valid             = true;
};

struct FoldRange {
    uint32_t start_line; // 1-based 起始物理行（保留可见并显示 {...} 占位）
    uint32_t end_line;   // 1-based 结束物理行（折叠态下 [start_line+1 .. end_line] 隐藏）
};

struct TabViewState {
    std::string tab_id;              // 规范化项目内相对路径（如 "src/core/Player.gd"）
    std::string rel_path;
    uint32_t top_physical_line = 1;  // 视口顶部锚定物理行 (1-based)
    double top_line_sub_px     = 0.0;// 首行内部像素微调偏移
    double scroll_x_px         = 0.0;// 横向滚动像素偏移（软换行关闭时生效）
    uint32_t active_line       = 1;  // 当前高亮物理行 (1-based)
    uint32_t active_char_col   = 0;  // 当前列 (0-based Unicode char column)
    bool soft_wrap_override    = false;
    uint64_t observed_mtime_ns = 0;  // 打开/上次重载时的文件 mtime 指纹（用于外部变更对比）
    uint64_t observed_size     = 0;  // 打开/上次重载时的文件字节大小
    bool external_modified_pending = false; // 是否正显示“外部已修改，请重新加载”提示条
    std::vector<FoldRange> collapsed_ranges; // 当前处于折叠状态的区间集合（有序不重叠）
};

struct NavHistoryEntry {
    std::string rel_path;            // 文件唯一相对路径标识
    uint32_t physical_line = 1;      // 1-based 物理行号
    uint32_t char_col      = 0;      // 0-based Unicode 字符列号
    uint32_t top_scroll_line = 1;    // 跳转时刻的视口首行锚点
    double top_line_sub_px = 0.0;    // 视口首行像素微调偏移
};

} // namespace codereader::domain
```

### 4.3 文本解码、三级大文件保护与零误差坐标映射结构

```cpp
namespace codereader::text {

enum class FileReadTier : uint8_t {
    TIER1_FULL_CODE_READING = 1, // <= 5 MB 且无超长单行 (> 10,000 字符)：启用 L1 + L2 + L3 全能力
    TIER2_LARGE_FILE_LITE   = 2, // (5 MB < size <= 50 MB) 或含 > 10,000 字符超长单行：分块/虚拟化精简阅读，跳过 AST/大纲/L3
    TIER3_OVERSIZE_REJECTED = 3, // > 50 MB：拒绝载入缓冲区，展示体积超限保护页
    BINARY_REJECTED         = 4  // 检测到二进制特征：展示“二进制文件不支持文本显示”状态页
};

enum class TextEncoding : uint8_t {
    UTF8_NO_BOM = 1,
    UTF8_WITH_BOM = 2,
    UTF16_LE = 3,
    UTF16_BE = 4
};

// 单行 Tab(4列制表位) 展开与 OH_Drawing UTF-16 <-> Unicode 字符列 <-> UTF-8 字节三向零误差映射表
struct ExpandedLineMapping {
    std::string expanded_utf8;                      // 供 OH_Drawing_TypographyHandlerAddText 排版的展开后文本
    uint32_t total_u16_units = 0;                   // 展开后 UTF-16 Code Units 总长度
    uint32_t total_raw_chars = 0;                   // 原始物理行（不含行尾 \r\n/\n）Unicode 字符总数
    std::vector<uint32_t> u16_to_raw_char_col;      // 长度 total_u16_units + 1：点击命中 UTF-16 索引 -> 原始字符列
    std::vector<uint32_t> raw_char_col_to_u16;      // 长度 total_raw_chars + 1：原始字符列 -> OH_Drawing GetRectsForRange 起止点
    std::vector<uint32_t> raw_char_col_to_raw_byte; // 长度 total_raw_chars + 1：原始字符列 -> Tree-sitter/libclang 行内字节偏移
};

struct DecodedDocumentBuffer {
    std::string file_key;
    FileReadTier tier = FileReadTier::TIER1_FULL_CODE_READING;
    TextEncoding encoding = TextEncoding::UTF8_NO_BOM;
    bool has_encoding_error = false;        // true 时已将非法字节替换为 U+FFFD，顶部展示编码警告条并跳过语义索引
    uint64_t raw_file_size = 0;
    uint64_t mtime_ns = 0;

    // Tier 1 (<= 5 MB) 直接持有规范化 UTF-8 连续缓冲；Tier 2 (5~50 MB) 采用 pread 256KB 分页窗口缓存 + 全文件稀疏行偏移表
    std::string normalized_utf8;
    std::vector<uint32_t> line_byte_starts;  // 0-based 行索引 -> normalized_utf8 (或文件流) 起始字节偏移
    std::vector<uint32_t> line_byte_lengths; // 严格剥离 \r\n 与 \n 后的净字节长度（保证 LF/CRLF 混排 0 坐标漂移）
};

} // namespace codereader::text
```

### 4.4 代码渲染视口折叠映射与 LRU 排版缓存结构 `【双真机已验证架构决策】`

```cpp
namespace codereader::render {

// 负责在 O(log K) 时间内（K 为已折叠块数量）完成“可见行序号 <-> 物理行号 (0-based)”双向转换
class FoldProjectionMap {
public:
    void Rebuild(uint32_t total_physical_lines, const std::vector<domain::FoldRange>& collapsed);
    uint32_t VisibleRowCount() const;
    uint32_t VisibleRowToPhysicalLine(uint32_t visible_row) const;
    uint32_t PhysicalLineToVisibleRow(uint32_t physical_line) const; // 若位于折叠隐藏块内部，收敛至折叠块首行
private:
    struct HiddenSpan {
        uint32_t hidden_start_phys; // collapsed.start_line (0-based + 1)
        uint32_t hidden_end_phys;   // collapsed.end_line (0-based)
        uint32_t cumulative_hidden_before;
    };
    uint32_t total_phys_ = 0;
    uint32_t total_hidden_ = 0;
    std::vector<HiddenSpan> spans_;
};

// 256 行容量 LRU 排版缓存键（彻底消除滚动重排开销）
struct TypographyCacheKey {
    uint64_t doc_generation_id;   // 文档加载或重载递增版本号
    uint32_t physical_line_idx;   // 0-based 物理行
    uint32_t font_size_tenth_px;  // 字号 * 10 整数化
    uint32_t wrap_width_px;       // 关闭软换行时固定为 0；开启软换行时为代码视口像素宽度
    uint8_t  dark_theme_flag;     // 0 = 浅色主题, 1 = 深色主题
};

struct CachedLineTypography {
    OH_Drawing_Typography* typography = nullptr; // 析构或淘汰时自动调用 OH_Drawing_DestroyTypography
    double layout_height_px = 0.0;
    double longest_line_width_px = 0.0;
    text::ExpandedLineMapping col_map;
};

} // namespace codereader::render
```

### 4.5 多语言解析、统一语义契约与诚实状态码 `【已确认需求约束】`

```cpp
namespace codereader::analysis {

enum class LanguageId : uint8_t {
    UNKNOWN = 0,
    GDSCRIPT,   // P0: L1 + L2 + L3
    CSHARP,     // P0: L1 + L2 + L3
    CPP,        // P1: L1 + L2 + L3 (libclang)
    JSON,       // P1: L1 + L2 (最高 L2，禁用 L3)
    JSON5,      // P1: L1 + L2 (最高 L2，禁用 L3)
    PYTHON,     // P2: L1 + L2 + L3 (ty / PEP484)
    JAVA,       // P2: L1 + L2 + L3
    C_LANG,     // P2: L1 + L2 + L3 (libclang)
    RUST,       // P3: L1 + L2 + L3
    JAVASCRIPT, // P3: L1 + L2 + L3 (oxc)
    TYPESCRIPT  // P3: L1 + L2 + L3 (oxc)
};

enum class SymbolKind : uint8_t {
    CLASS = 1, STRUCT, INTERFACE, ENUM, ENUM_MEMBER,
    FUNCTION, METHOD, CONSTRUCTOR,
    VARIABLE, FIELD, PROPERTY, CONSTANT,
    SIGNAL, MODULE_OR_NAMESPACE, TRAIT, TYPE_ALIAS, MACRO, JSON_KEY
};

// 语义导航诚实状态码（UI 据此呈现精确原因提示，严禁伪造结果）
enum class SemanticStatus : uint8_t {
    OK_SINGLE_TARGET = 0,          // 唯一静态目标确证，直接跳转
    OK_MULTIPLE_CANDIDATES,        // 存在多个合法静态候选（如接口多实现类），弹出候选选择列表
    OK_REFERENCES_LIST,            // 语义引用查询成功（可能为 0~N 条精确引用）
    ALREADY_AT_DEFINITION,         // 当前点击位置本身即为该符号定义处
    NO_IMPLEMENTATION_FOUND,       // 项目内未找到该接口/虚方法的派生实现
    UNRESOLVED_DYNAMIC_TYPE,       // 动态类型未标注（如 GDScript Variant / Python 无类型参数 / JS 动态属性 / C# dynamic）
    EXTERNAL_DEPENDENCY_NO_SOURCE, // 目标定义位于外部程序集/SDK/标准库/第三方包，当前项目内无源码
    MISSING_COMPILE_CONTEXT,       // C/C++ 缺少外部头文件或条件编译宏未定义，无法确证绑定
    UNEXPANDED_MACRO_GENERATED,    // Rust 过程宏 / Java 注解处理器生成符号，源码中无静态定义节点
    NOT_APPLICABLE_DATA_FORMAT,    // JSON / JSON5 数据格式不适用符号定义与引用导航
    NOT_A_SYMBOL_TOKEN,            // 当前位置为空白、注释、字面量或标点，非可导航标识符
    FILE_IN_LITE_OR_ERROR_MODE,    // 当前文件处于 >5MB 大文件精简模式或存在非法编码，已跳过语义分析
    INDEX_BUILDING_TRY_AGAIN       // 跨文件语义索引尚在构建关键依赖表
};

struct SemanticLocation {
    std::string rel_path;
    uint32_t line = 1;           // 1-based 物理行
    uint32_t start_col = 0;      // 0-based 字符列
    uint32_t end_col = 0;
    SymbolKind kind = SymbolKind::FUNCTION;
    std::string display_label;   // 候选弹窗或引用面板展示的声明签名 / 单行代码上下文
};

struct SemanticNavResponse {
    SemanticStatus status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
    std::string user_hint_message; // 对应 PRD 7.3 / 8.5 规范的中文诚实说明文案
    std::vector<SemanticLocation> locations;
};

// 异构 L3 后端统一抽象接口（四大原生后端均实现此契约）
class ILanguageSemanticAdapter {
public:
    virtual ~ILanguageSemanticAdapter() = default;
    virtual LanguageId SupportedLanguage() const = 0;

    // 阶段 A：单文件提取符号声明、作用域与导入/继承/包含依赖边
    virtual bool ExtractFileDeclarations(
        uint64_t file_id, const std::string& rel_path, const std::string& utf8_content,
        struct FileIndexBatch& out_batch, const std::atomic<bool>& cancel_token) = 0;

    // 阶段 B：基于已入库项目符号表解析跨文件类型绑定、继承闭包与精确引用边
    virtual bool ResolveFileReferences(
        uint64_t file_id, const std::string& rel_path, const std::string& utf8_content,
        class ISymbolLookupView& project_view,
        std::vector<struct ReferenceRecord>& out_refs, const std::atomic<bool>& cancel_token) = 0;

    // 交互期即时查询（优先结合当前文件最新 CST + SQLite 已建索引响应）
    virtual SemanticNavResponse QueryDefinition(
        const std::string& rel_path, uint32_t line_1based, uint32_t byte_col, class ISymbolLookupView& view) = 0;
    virtual SemanticNavResponse QueryImplementation(
        const std::string& rel_path, uint32_t line_1based, uint32_t byte_col, class ISymbolLookupView& view) = 0;
    virtual SemanticNavResponse QueryReferences(
        const std::string& rel_path, uint32_t line_1based, uint32_t byte_col, class ISymbolLookupView& view) = 0;
};

} // namespace codereader::analysis
```

### 4.6 本地索引 SQLite `3.55.0` 完整 DDL Schema `【双真机已验证架构决策】`

每个项目对应沙箱内唯一 `<filesDir>/indexes/<project_id>.db`，初始化执行以下 Schema：

```sql
PRAGMA journal_mode = WAL;
PRAGMA synchronous = NORMAL;
PRAGMA temp_store = MEMORY;
PRAGMA foreign_keys = ON;
PRAGMA busy_timeout = 5000;

-- 1. 元信息与 Schema 版本表（版本升级时直接安全重建缓存库）
CREATE TABLE IF NOT EXISTS index_meta (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

-- 2. 已扫描源码文件指纹表（支撑重启免全量重建与增量校验）
CREATE TABLE IF NOT EXISTS files (
    file_id      INTEGER PRIMARY KEY AUTOINCREMENT,
    rel_path     TEXT NOT NULL UNIQUE,
    size_bytes   INTEGER NOT NULL,
    mtime_ns     INTEGER NOT NULL,
    lang_id      INTEGER NOT NULL,
    index_stage  INTEGER NOT NULL DEFAULT 0, -- 0:待解析, 1:已完成阶段A声明入库, 2:已完成阶段B跨文件引用入库, 3:跳过(大文件/编码异常)
    has_parse_err INTEGER NOT NULL DEFAULT 0
);

-- 3. 真实解析符号声明/定义表（100% 支撑符号搜索、跳转到定义、跨文件合并）
CREATE TABLE IF NOT EXISTS symbols (
    sym_id         INTEGER PRIMARY KEY AUTOINCREMENT,
    usr_key        TEXT NOT NULL,            -- 语言级统一符号唯一键 (如 "cs::Game.Core.BattleManager#ExecuteTurn(int)" 或 Clang USR)
    name           TEXT NOT NULL,            -- 原始大小写符号短名 (服务 Aa=开启 时的子串搜索)
    name_lower     TEXT NOT NULL,            -- ASCII/Unicode 小写化符号名 (服务 Aa=关闭 时的子串搜索)
    kind           INTEGER NOT NULL,         -- SymbolKind 枚举值 (严格排除 JSON_KEY，JSON 键仅用于单文件 L2 大纲，不污染项目符号搜索)
    container_name TEXT NOT NULL DEFAULT '', -- 所属类/命名空间/模块显示名
    signature_hint TEXT NOT NULL DEFAULT '', -- 简短声明签名（用于多候选列表展示）
    file_id        INTEGER NOT NULL REFERENCES files(file_id) ON DELETE CASCADE,
    start_line     INTEGER NOT NULL,         -- 1-based 物理行
    start_col      INTEGER NOT NULL,         -- 0-based 字符列
    end_line       INTEGER NOT NULL,
    end_col        INTEGER NOT NULL,
    is_definition  INTEGER NOT NULL DEFAULT 1 -- 1:定义实体, 0:前置声明(如 C/C++ .h 原型声明)
);

CREATE INDEX IF NOT EXISTS idx_symbols_usr       ON symbols(usr_key);
CREATE INDEX IF NOT EXISTS idx_symbols_name      ON symbols(name);
CREATE INDEX IF NOT EXISTS idx_symbols_namelower ON symbols(name_lower);
CREATE INDEX IF NOT EXISTS idx_symbols_file      ON symbols(file_id);

-- 4. 类型继承、接口实现、虚方法覆写与 Partial 合并关系表（毫秒级驱动「跳转到实现」）
CREATE TABLE IF NOT EXISTS type_relations (
    rel_id        INTEGER PRIMARY KEY AUTOINCREMENT,
    sub_usr_key   TEXT NOT NULL,    -- 子类 / 实现类 / override 方法 USR
    super_usr_key TEXT NOT NULL,    -- 基类 / 接口 / trait / 虚方法声明 USR
    relation_kind INTEGER NOT NULL, -- 1:EXTENDS, 2:IMPLEMENTS, 3:OVERRIDES_METHOD, 4:PARTIAL_MERGE
    file_id       INTEGER NOT NULL REFERENCES files(file_id) ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS idx_typerel_super ON type_relations(super_usr_key, relation_kind);
CREATE INDEX IF NOT EXISTS idx_typerel_sub   ON type_relations(sub_usr_key);

-- 5. 语义级精确引用表（支撑「查找引用」，彻底过滤同名异作用域标识符与注释文本）
CREATE TABLE IF NOT EXISTS symbol_references (
    ref_id         INTEGER PRIMARY KEY AUTOINCREMENT,
    target_usr_key TEXT NOT NULL,
    file_id        INTEGER NOT NULL REFERENCES files(file_id) ON DELETE CASCADE,
    line           INTEGER NOT NULL, -- 1-based 物理行
    start_col      INTEGER NOT NULL, -- 0-based 字符列
    end_col        INTEGER NOT NULL,
    ref_kind       INTEGER NOT NULL, -- 1:READ_OR_TYPE_REF, 2:CALL_INVOCATION, 3:INHERIT_REF
    line_snippet   TEXT NOT NULL     -- 裁剪后的单行上下文预览 (<= 180 字符)
);

CREATE INDEX IF NOT EXISTS idx_refs_target ON symbol_references(target_usr_key);
CREATE INDEX IF NOT EXISTS idx_refs_file   ON symbol_references(file_id);

-- 6. 文件级导入/头文件包含反向依赖表（用于 PC/Pad 原地项目外部修改重载时的级联增量重索引）
CREATE TABLE IF NOT EXISTS file_deps (
    src_file_id        INTEGER NOT NULL REFERENCES files(file_id) ON DELETE CASCADE,
    dep_rel_path_norm  TEXT NOT NULL,
    PRIMARY KEY (src_file_id, dep_rel_path_norm)
);

CREATE INDEX IF NOT EXISTS idx_filedeps_target ON file_deps(dep_rel_path_norm);
```

---

## 5. 主要数据流、线程并发模型与跨层通信契约

### 5.1 单进程分级线程池模型 `【双真机已验证架构决策】【技术建议】`

为确保后台满负荷解压或建索引时前台滑动、切标签、大纲渲染 **0 阻塞、0 `AppFreeze`**，全系统严格划分 4 类线程职责：

1. **ArkTS UI 主线程（Main Thread）**：
   - 仅处理 ArkTS 声明式组件布局状态更新、系统 `DocumentViewPicker` / `fileshare` 异步调用与轻量浮层显示；**严禁在主线程执行同步磁盘遍历或代码解析**。
2. **XComponent 渲染同步线程 / VSync 回调（Render Dispatch）**：
   - 接收 `OH_NativeVSync` 帧信号，直接从内存 `DecodedDocumentBuffer` 与 `LineTypographyLruCache` 绘制当前屏幕可见的 30~80 行代码并提交 `OHNativeWindowBuffer`。
3. **Native 高优先级交互线程池（Interactive Pool，固定 2 线程）**：
   - **专供当前激活标签页**的即时任务：当前打开文件解码、当前文件即时 Tree-sitter L1 高亮与 L2 大纲/折叠区间生成、当前文件文本查找（M11）、用户点击触发的定义/实现/引用即时查询（M14）、文件树单层目录懒加载读取（M04）。
   - **抢占机制**：即使后台队列正在索引 5,000 个未打开文件，当前阅读文件的请求始终走独立高优线程池 + SQLite WAL 只读连接池，**响应延迟恒定 `< 15 ms`**。
4. **Native 低优先级后台工作线程池（Background Pool，手机 2 线程 / Pad & PC 4 线程）**：
   - 执行手机端目录复制、`.zip` 流式解压（M01）、全项目后台两阶段语义索引（M10）、全项目流式文本搜索（M12）。
   - 每个长耗时任务绑定独立的 `std::shared_ptr<std::atomic<bool>> cancel_token`（由 `CancellationRegistry` 按 `task_id` 托管）；用户切换项目、关闭面板或点击「取消」时，`O(1)` 置位原子标志，工作线程在下一个 64KB 块或下一个文件边界（`< 20 ms`）立即安全退出并清理临时资源。

### 5.2 NAPI 零拷贝通信边界

- **视口内闭环（零跨层传输）**：代码文本缓冲、L1 语法着色 Span、折叠行映射表、同词高亮与自由选区坐标全部驻留在 Native C++ 内存并直接送入 `OH_Drawing_Canvas`，**绝不将数万行代码字符串或高亮 Token 数组序列化传给 ArkTS**。
- **结构化列表批量紧凑传输**：全项目文本搜索结果、符号搜索结果、文件大纲节点、引用列表通过紧凑批量分页（例如每批最多推送 200 条展示记录，滚动到底按游标拉取下一批）穿过 NAPI，避免单次构造超大 JS 对象数组引发 ArkTS GC 停顿。

---

## 6. 五大核心业务流程详细设计

### 6.1 流程一：项目与文件打开全流程（含四类入口与三级保护）

```mermaid
flowchart TD
    Start(["用户发起打开操作"]) --> EntryType{"打开入口类型?"}

    %% 分支 1: PC / Pad 目录
    EntryType -->|"1. PC / Pad 打开项目文件夹"| PickerPC["拉起 DocumentViewPicker (FOLDER)"]
    PickerPC --> PersistAuth["fileShare.persistPermission (READ_MODE)"]
    PersistAuth --> AuthCheck{"授权成功?"}
    AuthCheck -->|"成功"| MountInPlace["以 ReadOnlyVfs (强制 O_RDONLY)\n原地挂载目录 (不复制 / 不限总大小)"]
    AuthCheck -->|"失败 (801/201)"| FallbackCopy["提示用户并合规回退至沙箱原子复制流"]

    %% 分支 2: 手机目录
    EntryType -->|"2. 手机端打开项目文件夹"| PickerPhone["拉起 DocumentViewPicker (FOLDER)"]
    PickerPhone --> PreScan["后台预扫描统计物理总字节 (可取消)"]
    FallbackCopy --> PreScan
    PreScan --> PhoneCap{"总大小 < 500 MB\n且小于磁盘安全余量?"}
    PhoneCap -->|"否 (>= 500 MB 或空间不足)"| Reject500["立即拒绝导入并弹窗提示上限\n(沙箱 0 写入)"]
    PhoneCap -->|"是"| StageCopy["复制到 filesDir/projects/.staging_uuid\n(实时进度弹窗 + 支持取消)"]
    StageCopy --> CopyOK{"全部复制校验成功?"}
    CopyOK -->|"取消或失败"| CleanStage1["递归彻底删除 .staging_uuid"]
    CopyOK -->|"成功"| AtomicRename1["原子 rename 为正式沙箱项目目录"]

    %% 分支 3: .zip 压缩包
    EntryType -->|"3. 打开 .zip 压缩包"| PickerZip["选择文件并校验 .zip 魔数"]
    PickerZip --> ConflictCheck{"沙箱已存在同名项目目录?"}
    ConflictCheck -->|"是"| Dialog3["弹出冲突三选一对话框:\n① 直接打开已有项目\n② 覆盖已有项目 (先解压至 .staging)\n③ 重命名并存 Project (2)"]
    Dialog3 -->|"选 ①"| OpenProjSession
    Dialog3 -->|"选 ② 或 ③"| StreamUnzip["minizip-ng 流式解压至 .staging_uuid\n执行七重安全守卫 (加密/ZipSlip/软链/\n手机<500M & PC_Pad<2G实时截断/空间/CRC)"]
    ConflictCheck -->|"否"| StreamUnzip
    StreamUnzip --> UnzipOK{"七重校验全部通过?"}
    UnzipOK -->|"任一拦截或用户取消"| CleanStage2["中止并彻底删除 .staging_uuid\n(若选覆盖则原同名项目完好无损)"]
    UnzipOK -->|"通过"| AtomicRename2["原子替换/重命名为目标沙箱目录\n(覆盖模式下同步清理旧索引 .db)"]

    %% 汇入项目会话
    MountInPlace --> OpenProjSession["初始化项目模式会话 (M03)\n写入历史项目注册表 + 懒加载根目录文件树 (M04)\n启动后台两阶段索引流水线 (M10)"]
    AtomicRename1 --> OpenProjSession
    AtomicRename2 --> OpenProjSession

    %% 分支 4: 系统文件管理器单文件
    EntryType -->|"4. 系统文件管理器 viewData 单文件"| SuspendCheck{"当前已有打开的项目?"}
    SuspendCheck -->|"是"| SuspendProj["自动保存并挂起当前项目会话\n(保留原项目路径/全部标签/滚动状态)"]
    SuspendCheck -->|"否"| CopySingle
    SuspendProj --> CopySingle["以 READ_ONLY 流式复制到\ntempDir/single_files/sess_id/原文件名"]
    CopySingle --> SingleView["进入独立单文件阅读视图\n(隐藏文件树/项目搜索/符号搜索, 不建项目索引)"]

    %% 单文件解码与三级保护
    OpenProjSession --> ClickFile["打开目标文件标签 (M07)"]
    SingleView --> ClickFile
    ClickFile --> TierCheck{"ReadOnlyVfs 读取文件大小与头 8KB"}
    TierCheck -->|"> 50 MB"| Tier3UI["三级保护拦截页:\n提示超出 50 MB 阅读上限"]
    TierCheck -->|"含二进制特征 (排除合法 UTF-16 后)"| BinUI["展示二进制文件提示页"]
    TierCheck -->|"(5MB ~ 50MB) 或单行 >10,000 字符"| Tier2UI["进入大文件精简阅读模式:\n稀疏行表 + 虚拟化滚动 + 跳过 AST/大纲/L3"]
    TierCheck -->|"<= 5 MB 常规文本"| Tier1UI["完整解码 (UTF-8/16, 非法字节 U+FFFD 警示)\n高优队列即时生成 L1 高亮 + L2 折叠与大纲"]
```

### 6.2 流程二：项目两阶段后台索引与增量更新流程

```mermaid
sequenceDiagram
    autonumber
    participant PM as "M03 项目管理 / M02 变更检测"
    participant IDX as "M10 本地索引调度器 (后台低优队列)"
    participant SCOPE as "作用域过滤器 (.gitignore + 18排除目录)"
    participant DEC as "M05 文本解码器"
    participant PARSE as "M08 Tree-sitter / M09 语言语义适配器"
    participant DB as "SQLite 3.55.0 (WAL 单写多读)"
    participant UI as "L5 UI / M13 符号搜索面板"

    PM->>IDX: 启动项目索引 (root_fs_path, project_id)
    IDX->>DB: 打开 <project_id>.db (WAL) 并加载历史 files 指纹表
    IDX->>SCOPE: 遍历项目树，套用 18 个默认排除目录 + 各层级 .gitignore
    Note over SCOPE: 注意：此过滤绝不作用于 M04 文件树模块！
    SCOPE-->>IDX: 输出有效候选文件列表 + 对比 (size, mtime_ns) 计算新增/修改/已删集合

    alt 全部文件指纹未变化 (应用重启恢复场景)
        IDX-->>UI: 0 秒完成校验，持久化索引立即 100% 可用
    else 存在新增 / 修改 / 删除文件
        IDX->>DB: BEGIN TRANSACTION 清理已删与已改文件的旧 symbols/relations/refs
        loop 阶段 A：单文件声明、继承关系与导入依赖提取 (支持取消与当前活动文件插队)
            IDX->>DEC: ReadOnlyVfs O_RDONLY 读取文件 (跳过二进制 / >5MB / 非法编码文件)
            DEC-->>IDX: 规范化 UTF-8 文本
            IDX->>PARSE: ExtractFileDeclarations(file_id, lang_id, utf8)
            PARSE-->>IDX: 符号声明列表 + 继承/Partial 边 + file_deps 导入边
            IDX->>DB: 每满 50 个文件批量事务写入 files / symbols / type_relations / file_deps
            IDX-->>UI: TSFN 广播索引进度 (0% ~ 60%)
        end
        loop 阶段 B：跨文件语义绑定与精确引用提取 (XRef)
            IDX->>PARSE: ResolveFileReferences(file_id, utf8, SQLiteSymbolLookupView)
            Note over PARSE: C/C++ 在此阶段以单 TU 调 libclang 提取 USR 定义/实现/引用后立即 dispose AST 释放内存
            PARSE-->>IDX: 语义级精确引用列表 (symbol_references)
            IDX->>DB: 批量事务写入 symbol_references 并更新 index_stage = 2
            IDX-->>UI: TSFN 广播索引进度 (60% ~ 100%)
        end
        IDX-->>UI: 广播索引构建完成 (100%)
    end

    opt PC/Pad 原地项目检测到已打开文件外部修改且用户点击「重新加载」
        PM->>IDX: NotifyFileReloaded(rel_path)
        IDX->>DB: 查询 file_deps 中直接依赖 rel_path 的受影响文件集
        IDX->>IDX: 仅针对该文件及直接受影响文件增量重跑阶段 A + 阶段 B
    end
```

### 6.3 流程三：符号语义导航（跳转到定义 / 跳转到实现 / 查找引用）与历史压栈流程

```mermaid
sequenceDiagram
    autonumber
    participant User as "用户 (Ctrl+左键 / 长按或右键浮层)"
    participant Canvas as "M06 代码显示模块 (XComponent)"
    participant Nav as "M14 定义与引用导航模块"
    participant Adapt as "M09 语言分析适配模块"
    participant DB as "M10 SQLite 只读连接池"
    participant UI as "ArkTS 浮层 / 候选列表 / 引用面板"
    participant Tab as "M07 多标签页 & M15 导航历史"

    User->>Canvas: 触发语义动作 (GoToDef / GoToImpl / FindRefs)
    Canvas->>Canvas: OH_Drawing 命中测试 UTF-16 -> ExpandedLineMapping -> (line, charCol, byteCol)
    Canvas->>Nav: 请求导航 (rel_path, line, charCol, byteCol, actionType)

    alt 当前文件为 JSON / JSON5
        Nav-->>UI: 返回 NOT_APPLICABLE_DATA_FORMAT ("数据格式不适用符号定义与引用导航")
    else 当前文件处于 >5MB 精简模式或非法编码模式
        Nav-->>UI: 返回 FILE_IN_LITE_OR_ERROR_MODE 显式提示
    else 常规源码文件 (P0~P3)
        Nav->>Adapt: 调用对应语言 ILanguageSemanticAdapter::Query*(...)
        Adapt->>DB: 查询 symbols / type_relations / symbol_references (结合当前文件即时 AST 局部作用域)
        DB-->>Adapt: 返回静态确证绑定结果
        Adapt-->>Nav: SemanticNavResponse (status + locations + user_hint_message)

        alt status == OK_SINGLE_TARGET (唯一确定目标)
            Nav->>Tab: PushHistory(当前文件起跳位置四元组)
            Tab->>Tab: 打开或唯一复用目标文件标签页，滚动定位至 (targetLine, targetCol)
            Nav->>Tab: CommitDestinationToHistory(目标落点四元组)
        else status == OK_MULTIPLE_CANDIDATES (多实现类或多条件定义)
            Nav-->>UI: 弹出静态候选列表 (相对路径 + 行号 + 声明签名)
            User->>UI: 点击选定某一候选目标
            UI->>Tab: PushHistory(起跳点) + 激活/复用目标标签定位 + 记录落点
        else status == OK_REFERENCES_LIST (查找引用)
            Nav-->>UI: 在独立「引用结果面板」展示总条数及引用列表 (路径 + 行号 + 代码上下文)
            User->>UI: 逐项点击某条引用
            UI->>Tab: 每次点击均记入 M15 导航历史栈并精准跳转定位
        else 无法静态确证 (UNRESOLVED_DYNAMIC_TYPE / EXTERNAL_DEPENDENCY_NO_SOURCE / MISSING_COMPILE_CONTEXT 等)
            Nav-->>UI: 弹出非阻塞诚实原因提示 (严禁回退为全文同名文本搜索！)
        end
    end
```

### 6.4 流程四：三类严格独立分离的搜索流程 `【已确认需求约束】`

界面层与业务层将三类搜索物理隔离为三个独立模块与独立面板，共享统一的 **`Aa` 区分大小写开关默认开启（`caseSensitive = true`）** 与 **纯连续子串匹配（无正则、无全字、无模糊）** 规则：

```mermaid
flowchart TD
    subgraph S1["独立入口 1：当前文件文本查找 (M11 - 项目与单文件模式均可用)"]
        S1_In["输入查找子串 + Aa 开关 (默认开启)"] --> S1_Exec["高优交互线程扫描当前激活标签 DecodedDocumentBuffer"]
        S1_Exec --> S1_Out["实时返回总条数 (0 条显式提示 '0 个结果')\n生成匹配区间表交由 M06 区分渲染全部匹配与当前选中项\n用户点击列表或上/下一项将目标置于视口中央"]
    end

    subgraph S2["独立入口 2：全项目文本搜索 (M12 - 仅项目模式可用)"]
        S2_In["输入查找子串 + Aa 开关 (默认开启)\n+ 可选『指定子目录』(默认项目根)"] --> S2_Scope{"用户是否手动指定了具体子目录?"}
        S2_Scope -->|"未指定 (默认全项目)"| S2_Filter1["应用 18 个默认排除目录 + .gitignore\n自动跳过二进制文件与 >50MB 超限文件"]
        S2_Scope -->|"已指定子目录 (如 vendor/sub)"| S2_Filter2["穿透默认目录排除规则！\n直接遍历该指定子目录内的非二进制文本文件"]
        S2_Filter1 --> S2_Scan["后台线程池流式只读读取 + 子串扫描 (支持随时取消)"]
        S2_Filter2 --> S2_Scan
        S2_Scan --> S2_Out["TSFN 分批推送结果 (总条数 / 文件数 / 相对路径 / 行号 / 单行高亮摘要)\n用户点击条目 -> M07 复用标签定位 + M15 导航历史压栈"]
    end

    subgraph S3["独立入口 3：符号搜索 (M13 - 仅项目模式可用)"]
        S3_In["输入符号子串 + Aa 开关 (默认开启)"] --> S3_IdxState{"检查 M10 后台索引构建状态"}
        S3_IdxState -->|"构建未完成 (<100%)"| S3_Warn["面板顶部显式提示:\n『后台索引构建中 (XX%)，当前结果可能尚不完整』"]
        S3_IdxState -->|"构建已完成 (100%)"| S3_Query
        S3_Warn --> S3_Query["SQLite WAL 只读查询 symbols 表:\nAa=开: WHERE instr(name, ?1) > 0\nAa=关: WHERE instr(name_lower, ?1) > 0\n(100% 真实解析符号，绝无注释/字符串混入)"]
        S3_Query --> S3_Out["展示总条数 + 符号类型徽标 + 符号名(含容器) + 相对路径 + 定义行号\n用户点击条目 -> M07 复用标签定位 + M15 导航历史压栈"]
    end
```

### 6.5 流程五：缓存体系、内存分级回收与冷启动状态恢复机制

#### 6.5.1 三级缓存层次与内存预算控制 `【技术建议】`
1. **L1 视口排版缓存（`LineTypographyLruCache`，常驻上限 256 行，约 `2 ~ 5 MB`）**：
   - 仅服务当前前台激活标签页；字号缩放、软换行切换、主题切换或切换激活标签页时按 `TypographyCacheKey` 自动失效替换。
2. **L2 活动文档与语法树缓存（`ActiveDocumentLruCache`，上限：手机 `64 MB` / Pad & PC `192 MB`）**：
   - 缓存最近访问的若干个已打开标签页的 `DecodedDocumentBuffer` 及 `≤ 5 MB` 文件的 Tree-sitter `TSTree` + L2 大纲树，实现在最近几个标签间来回切换 **0 毫秒瞬切**。
   - 被逐出 LRU 的后台已打开标签页**绝不丢失标签状态**：其 `TabViewState`（滚动首行、列偏移、折叠区间）持久保留在 `TabManager` 中，再次切回时按记录重新 `O_RDONLY` 加载并原位恢复滚动位置。
3. **L3 沙箱持久化索引库（SQLite `.db`，磁盘持久化）**：
   - 符号与跨文件引用全量落盘在 `<filesDir>/indexes/<project_id>.db`，内存仅保留轻量 SQLite 页缓存（配置 `PRAGMA cache_size = -8192`，即每连接上限 `8 MB`）；C/C++ `libclang` 严格执行**“解析 1 个 TU → 提取符号与引用落盘 → 立即 `clang_disposeTranslationUnit`”**，杜绝驻留整项目 Clang AST。
4. **系统低内存响应（`onMemoryLevel`）**：
   - 收到 `MEMORY_LEVEL_MODERATE`：收缩 `ActiveDocumentLruCache` 至仅保留当前激活标签页；
   - 收到 `MEMORY_LEVEL_LOW` / `CRITICAL`：额外清空非可见行的 `LineTypographyLruCache` 预取项并执行 `sqlite3_db_release_memory`。

#### 6.5.2 冷启动自愈清理与状态恢复时序

```mermaid
flowchart TD
    Boot(["应用冷启动 EntryAbility.onCreate"]) --> Janitor["1. 沙箱自愈清扫 (M16):\n• 物理清空 tempDir/single_files/* 全部历史残留\n• 扫描并递归删除 filesDir/projects/.staging_* 中断残留"]
    Janitor --> CheckWant{"启动 Want 是否携带外部单文件 URI?"}

    CheckWant -->|"是 (从系统文件管理器直接拉起单文件)"| BootSingle["进入单文件阅读模式 (M01 -> M03)\n只读复制到 tempDir/single_files/sess_id/\n(原上次保存的项目记录保留在持久化会话中待切回恢复)"]

    CheckWant -->|"否 (常规点击图标启动)"| LoadReg["2. 读取 projects_registry.json\n检查最后活动项目 last_active_project_id"]
    LoadReg --> HasLast{"存在上次未关闭的项目?"}
    HasLast -->|"否"| WelcomeUI["进入欢迎页 (展示历史项目列表与沙箱存储管理入口)"]
    HasLast -->|"是"| KindCheck{"项目来源类型?"}

    KindCheck -->|"SANDBOX_COPY / ZIP_EXTRACT"| CheckSandboxDir{"沙箱副本目录仍存在?"}
    CheckSandboxDir -->|"是"| RestoreSession
    CheckSandboxDir -->|"否"| ErrPage

    KindCheck -->|"IN_PLACE_AUTHORIZED (PC/Pad 原地目录)"| ActivatePerm["3. 调用 fileShare.activatePermission(READ_MODE)\n并校验 root_fs_path 目录可读性"]
    ActivatePerm --> PermOK{"授权激活且原目录存在?"}
    PermOK -->|"失败 (目录被删/移走或权限被系统撤销)"| ErrPage["展示明确授权失效恢复页:\n指明目标路径与原因\n提供『重新授权该目录』与『返回项目列表』双按钮"]
    PermOK -->|"成功"| RestoreSession["4. 加载 <project_id>.session.json:\n• 恢复全部未关闭标签页序列与各标签滚动行/折叠区间\n• 激活最后阅读的标签页并原位渲染首屏\n• 后台启动 M10 增量指纹校验 (未改文件 0 重建直接复用索引)"]
```

---

## 7. 工程目录与源码组织规划（为阶段 6 编码确立边界）`【技术建议】`

为保证上述 16 个模块在工程落地时不退化为大泥球，正式工程源码目录按模块一一对应隔离（当前阶段仅锁定架构目录契约，**不编写业务实现代码**）：

```text
CodeReader/
├── AppScope/                                 # 全局包名 com.koroto.ohcodereader 与应用图标资源
├── entry/
│   └── src/main/
│       ├── module.json5                      # 零 INTERNET 权限；声明 viewData skills 与 FILE_ACCESS_PERSIST
│       ├── resources/rawfile/
│       │   ├── arkdata/utd/utd.json5         # 自定义 UTD (.gd / .json5 / .json / .cs / .rs)
│       │   └── clang_builtin_headers/        # 内置 Clang 基础标准头 (stddef.h, stdint.h 等)
│       ├── ets/                              # [L5 表现与系统集成层 - 严格薄 UI 壳]
│       │   ├── entryability/EntryAbility.ets
│       │   ├── bridge/NativeFacade.ets       # 唯一 NAPI 调用封装门面
│       │   ├── state/WorkspaceStore.ets      # 响应式 UI 视图模型 (与 Native 会话状态同步)
│       │   ├── pages/WorkspacePage.ets       # 三端自适应主工作台容器 (PC/Pad 分栏 vs 手机抽屉)
│       │   └── components/                   # 独立解耦 UI 组件 (严禁单组件堆积多业务)
│       │       ├── WelcomeAndSandboxView.ets # 欢迎页、历史项目、沙箱空间管理、授权失效引导页
│       │       ├── FileTreePanel.ets         # 零排除按需展开虚拟文件树
│       │       ├── TabBarView.ets            # 多标签栏、右键/菜单批量关闭、溢出下拉列表
│       │       ├── CodeViewportContainer.ets # XComponent 宿主 + 顶部警告/重载提示条 + 轻量上下文操作浮层
│       │       ├── OutlinePanel.ets          # L2 文件大纲树面板
│       │       ├── InFileSearchBar.ets       # 独立面板 #1：当前文件查找
│       │       ├── ProjectSearchPanel.ets    # 独立面板 #2：全项目文本搜索 (含指定子目录选择器)
│       │       ├── SymbolSearchPanel.ets     # 独立面板 #3：符号搜索 (含索引进度横幅)
│       │       ├── ReferencesPanel.ets       # 语义查找引用结果面板 & 多候选选择弹窗
│       │       └── GotoLineDialog.ets        # 转到行号弹窗
│       └── cpp/                              # [L1 ~ L4 Native C++ 核心模块层]
│           ├── CMakeLists.txt
│           ├── bridge/                       # L4: NAPI 绑定、TSFN 事件总线、分级线程池、CancellationRegistry
│           ├── vfs/                          # M01 文件导入(复制/minizip-ng解压) & M02 ReadOnlyVfs / 变更检测
│           ├── project/                      # M03 项目管理、M04 零排除文件树、M16 缓存与会话持久化
│           ├── workspace/                    # M07 多标签状态机、M15 导航历史四元组双栈
│           ├── text/                         # M05 严格解码器、二进制检测、三级保护、Tab/UTF-16 双向列映射
│           ├── render/                       # M06 XComponent + OH_Drawing + NativeVSync + 256行 LRU + 手势机
│           ├── syntax/                       # M08 Tree-sitter v0.27.3 统一 L1 高亮 / L2 折叠 / 括号 / 大纲
│           ├── semantic/                     # M09 ILanguageSemanticAdapter 及四大异构后端实现
│           │   ├── oop_static/               #   后端 A: P0 GDScript, P0 C#, P2 Java, P3 Rust 静态类型绑定器
│           │   ├── clang_tu/                 #   后端 B: P1 C++, P2 C libclang 单 TU 提取与路径重映射
│           │   ├── python_engine/            #   后端 C: P2 Python (ty FFI 或 PEP 484 绑定器)
│           │   └── js_ts_oxc/                #   后端 D: P3 JS/TS (oxc FFI + 跨文件导出桥接)
│           ├── index/                        # M10 SQLite 3.55.0 WAL 连接池、.gitignore 引擎、两阶段增量索引
│           └── search_nav/                   # M11 文件内查找、M12 全项目流式搜索、M13 符号搜索、M14 定义/引用导航
└── prebuilt/arm64-v8a/                       # 经过校验的交叉编译静态/动态库产物 (Tree-sitter, libclang, oxc 等)
```

---

## 8. PRD 需求到架构模块全量追溯矩阵（Traceability Check）

| PRD 需求编号 | 需求摘要 | 承接核心模块 | 关键架构保障机制 |
| :--- | :--- | :--- | :--- |
| `REQ-OPEN-01/02` | PC/Pad 原地持久化只读授权、重启激活与失效恢复引导 | M01, M02, M03, M16 | `fileshare` 激活校验 + 失效双按钮引导页 + `ReadOnlyVfs` 强制 `O_RDONLY` |
| `REQ-OPEN-03` | 手机目录 `< 500 MB` 校验与 `.staging` 原子化复制 | M01, M16 | 预扫超限零写入拒绝 + `.staging_<uuid>` 原子 `rename` + 冷启动残留自愈清理 |
| `REQ-OPEN-04` | `.zip` 七重安全流式解压与同名冲突三选一 | M01, M16 | `minizip-ng` 64KB 流式字节截断（手机 500M / PC&Pad 2G）+ 覆盖前先写 `.staging` 保原项目安全 |
| `REQ-OPEN-05` | 系统文件管理器单文件模式、挂起原项目与关闭即焚 | `EntryAbility`, M01, M03, M16 | `singleton` `onCreate`/`onNewWant` + 原项目 `SUSPENDED` 栈 + `<tempDir>/single_files` 即时删除与冷启动清空 |
| `REQ-PROJ-01/02` | 历史项目区分来源、启动自动恢复与持久化沙箱空间管理 | M03, M10, M16 | `projects_registry.json` + 独立 `<project_id>.db` 一键 `unlink` + 沙箱目录体积统计与单项删除 |
| `REQ-TREE-01` | 零排除完整项目文件树（严禁读 `.gitignore`） | M04, M02 | M04 直接调 `ReadOnlyVfs::ListDirectory` 原样读取含 `.git`/`build`/二进制，物理隔离 M10 的过滤器 |
| `REQ-SCOPE-01` | 文件树 / 全文搜索 / 语义索引三模块差异化作用域 | M04, M10, M12 | M04 零排除；M10 固定排除；M12 默认排除但显式传入 `subDir` 时穿透默认排除目录 |
| `REQ-LANG-01~04` | 11 语言 P0~P3 分级、诚实语义边界、C++ 路径重映射、JSON/JSON5 专属 L2 | M08, M09, M10, M14 | `ILanguageSemanticAdapter` 四后端隔离 + `SemanticStatus` 诚实枚举（物理切断文本匹配回退） |
| `REQ-NAV-01` & `REQ-SEARCH-01~03` | 三类搜索严格独立分离、`Aa` 默认开启、纯子串匹配、符号 100% 源自解析 | M11, M12, M13 | 三个独立 UI 面板与三个独立 C++ 模块；符号搜索仅查 SQLite `symbols` 表并联动索引进度横幅 |
| `REQ-NAV-02~04` | 跳定义、跳实现（多候选选择）、语义查引用、转到行号 | M14, M09, M10 | `type_relations` 支撑接口/虚方法多实现查询；`symbol_references` 独立引用面板展示 |
| `REQ-TAB-01` & `REQ-HIST-01` | 多标签唯一复用、独立滚动保持、批量关闭与四元组前进/后退栈 | M07, M15, M16 | 规范化路径唯一键 + `TabViewState` + `NavHistoryEntry` 四元组双栈（新跳转裁剪前进分支） |
| `REQ-UI-01/02` & `REQ-INT-01` | 行号同步、软换行、字号缩放、折叠、括号、大纲与三端统一手势（0 IME） | M06, M05, M08 | `XComponent` + `OH_Drawing` + `NativeVSync` + 256 行 `Typography` LRU + ArkTS 顶层操作浮层 |
| `REQ-ENC-01`、`REQ-EOL-01`、`REQ-FILE-01`、`REQ-EXT-01` | 四编码严格解码、LF/CRLF 0 误差、二进制与 5M/50M 三级保护、外部变更手动重载 | M05, M02, M06, M10 | 状态机解码 `U+FFFD` 警示 + `ExpandedLineMapping` + `stat(mtime,size)` 提示条手动触发增量重索引 |
| `REQ-NFR-01~03` | 双层只读（原目录 0 污染）、0 网络权限纯离线、前后台并发隔离与当前阅读优先 | 全系统 (L1~L5) | `ReadOnlyVfs` `O_RDONLY` + 无 `INTERNET` 权限 + 高优交互队列抢占低优后台队列 |

---

## 9. 待评审确认与待后续里程碑校准事项汇总

### 9.1 待用户评审确认的架构决策（阶段 3 准出确认项）
1. **16 模块划分与“薄 ArkTS 壳 + 厚 Native C++ 内核”边界**：确认采用单进程分级线程池（高优交互 2 线程 + 低优后台 2~4 线程）与共享单一活动 `XComponent` 视口（后台已打开标签保存 `TabViewState` 与 LRU 解码缓冲，不重复实例化多个 `XComponent` Surface）的资源控制架构。
2. **渲染性能保障方案**：确认在 `CodeDisplayModule` 中采用基于双真机实测确立的 **`OH_NativeVSync` 帧合并 + 256 行 `LineTypographyLruCache` + 轻量等宽数字行号绘制** 架构。
3. **只读安全强化方案**：针对真机实测 `O_WRONLY_denied=NO`，确认由 `ReadOnlyVfs` 在应用内核层硬锁死 `O_RDONLY` 并将 `libclang` `TMPDIR` 与 SQLite `.db` 100% 物理隔离在应用私有沙箱。

### 9.2 已隔离在接口后的待校准项（不阻塞阶段 4 & 阶段 5）
- **`POC-05`（C/C++ `libclang.so`）**：待 Windows R5-5600 主机交叉编译产物回传后，在真机实测 50 个 TU 连续解析释放的峰值内存与耗时，校准 `clang_tu` 适配器的并发度（建议限制 `libclang` 后台同时仅 1 个线程串行解析 TU 以最小化移动端内存峰值）。
- **`POC-06`（Python `ty` vs PEP 484 绑定器 & JS/TS `oxc`）**：待 Windows 主机回传静态库后确认 Python 采用 `ty` 还是轻量原生 PEP 484 静态绑定器；因二者均实现 `ILanguageSemanticAdapter` 接口，切换对上层模块零影响。
