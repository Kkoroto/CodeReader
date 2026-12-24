# CodeReader 开发路线图与里程碑计划（ROADMAP）

- **产品名称**：CodeReader（`com.koroto.ohcodereader`）
- **目标平台**：HarmonyOS API 26 (`26.0.0` / `26.0.1`) Stage 模型、纯 `arm64-v8a` 架构
- **前置已确认基线**：[PRD.md](file:///vol2/1000/code/Antigravity/CodeReader/PRD.md)、[TECHNICAL_FEASIBILITY.md](file:///vol2/1000/code/Antigravity/CodeReader/TECHNICAL_FEASIBILITY.md)、[LANGUAGE_SUPPORT_MATRIX.md](file:///vol2/1000/code/Antigravity/CodeReader/LANGUAGE_SUPPORT_MATRIX.md)、[POC_VERIFICATION_CHECKLIST.md](file:///vol2/1000/code/Antigravity/CodeReader/POC_VERIFICATION_CHECKLIST.md)、[ARCHITECTURE.md](file:///vol2/1000/code/Antigravity/CodeReader/ARCHITECTURE.md)、[UI_DESIGN.md](file:///vol2/1000/code/Antigravity/CodeReader/UI_DESIGN.md)
- **文档版本**：v1.0（阶段 5 正式交付版）
- **当前状态**：已确认（阶段 6 正式开发中 —— **里程碑 M1、M2、M3、M4 已全部完成构建与单测验收（P0 GDScript/C# 与 P1 JSON/JSON5 已 100% 闭环）**，下一推进目标：**里程碑 M5**）

---

## 1. 研发推进总原则与工程协同策略

1. **先基础阅读、后复杂语义**：严格先把只读文件导入、高性能 `OH_Drawing` 渲染视口、严格文本解码、多标签页、文件树、大纲与文本查找打磨至 100% 达标（`M1 ~ M3`），再逐梯队引入跨文件 L3 语义分析（`M4 ~ M7`）。
2. **严格按 P0 → P1 → P2 → P3 梯队分批交付语言**：严禁在核心索引与导航架构尚未在 P0 语言（GDScript、C#）上跑通验收前，一次性铺开全部 11 种语言的语义开发。
3. **每里程碑“双层构建验证”硬性纪律**：
   - **容器侧自动化单测先行**：主开发容器（2 核 CPU，编译并发严格限制 `-j2`，缓存全放持久卷 `/vol2/1000/code`）为 Native C++ 核心模块同步维护 Linux Host 自动化测试二进制（CTest），每次提交必须先在容器内 100% 跑绿内存/逻辑/黄金语料测试；
   - **真机 HAP 独立验收闭环**：每个里程碑结束均必须通过 `hvigorw` 实际打包产出纯 `arm64-v8a` Stage HAP，在 **HarmonyOS Pad（MatePad Pro）** 与 **HarmonyOS 手机（Pura 70）**（及可用 PC 窗口环境）完成独立验收，确认达标后再推进下一里程碑。
4. **跨机重型依赖准入解耦**：`M1 ~ M4` 完全基于容器内已编译验证的纯 C/C++ 核心库，**零外部编译依赖阻塞**；Windows R5-5600 主机交叉编译的 `libclang.so`（`POC-05`）与 Rust `oxc`/`ty` 静态库（`POC-06`）分别作为 `M5` 与 `M6/M7` 的独立前置准入项提前并行准备。

---

## 2. 里程碑演进全景依赖图

```mermaid
flowchart LR
    M1["M1: 只读工程底座\n三端导入/沙箱/文件树/多标签骨架"] --> M2["M2: 高性能代码视口\nOH_Drawing+VSync+LRU/解码/页内查找"]
    M2 --> M3["M3: L1/L2 语法结构与全文搜索\n折叠/括号/大纲/历史栈 + P1 JSON/JSON5 闭环"]
    M3 --> M4["M4: SQLite WAL 索引底座\n+ P0 (GDScript, C#) L3 深度语义闭环"]
    POC05["Windows主机交接验收:\nPOC-05 libclang.so 50-TU 压测通过"] --> M5["M5: P1/P2 C++ 与 C 语言\n进程内 libclang + 编译数据库重映射"]
    M4 --> M5
    POC06["Windows主机交接验收:\nPOC-06 Rust oxc (& ty评估)"] --> M6["M6: P2 Python 与 Java\nL1/L2/L3 完整集成"]
    M5 --> M6
    M6 --> M7["M7: P3 Rust / JS / TS 收官\n+ 全量 11 语言只读/离线/体积终验"]
```

---

## 3. 七大里程碑详细规划（M1 ~ M7）

---

### 里程碑 M1：只读工程底座、三端项目导入与零排除文件树

- **1. 实现目标**：
  搭建正式 `com.koroto.ohcodereader` Stage 工程骨架与三档响应式（`600 vp / 840 vp`）类 VS Code Modern 工作台壳层；完整实现 PC/Pad 原地持久化只读授权导入、手机端 `< 500 MB` 预扫与 `.staging` 原子复制导入、`minizip-ng` `.zip` 七重安全流式解压与同名冲突三选一、系统文件管理器 `viewData` 单文件模式（含自动挂起/恢复原项目与关闭即焚）、`ReadOnlyVfs` 硬锁死 `O_RDONLY` 只读通道、100% 零排除懒加载文件树、多标签栏唯一复用与跨重启会话恢复、持久化私有沙箱存储空间管理及外部文件变更检测框架。
- **2. 涉及模块**：
  - `L5`：`EntryAbility`、`WorkspacePage`、`WelcomeAndSandboxView`、`FileTreePanel`、`TabBarView`
  - `L4`：`NativeFacade`、分级优先级线程池（交互 2 线程 / 后台 2~4 线程）、`CancellationRegistry`、`TSFN` 进度总线
  - `L1 ~ L3`：`M01 文件导入`、`M02 文件访问与权限 (ReadOnlyVfs)`、`M03 项目管理`、`M04 文件树`、`M07 多标签页管理（基础状态持久化）`、`M16 缓存和持久化（沙箱管理与冷启动 .staging / single_files 自愈清扫）`
- **3. 前置条件**：
  - `PRD.md`、`ARCHITECTURE.md`、`UI_DESIGN.md` 已全部评审确认（当前已满足）；
  - 容器内 HarmonyOS API 26 SDK 与 `minizip-ng 4.2.2` 已就绪（当前已满足）。
- **4. 预期交付**：
  - 容器侧 `cr_vfs_and_import_tests` 自动化单测套件（100% 通过）；
  - 可安装真机验证包 `CodeReader-M1.hap`（支持三端打开项目/压缩包/外部单文件、浏览完整文件树、管理多标签与清理沙箱空间）。
- **5. 关联验收测试用例**（详参 [ACCEPTANCE_TESTS.md](file:///vol2/1000/code/Antigravity/CodeReader/ACCEPTANCE_TESTS.md)）：
  - `AT-OPEN-01` ~ `AT-OPEN-09`、`AT-PROJ-01`、`AT-PROJ-02`、`AT-TREE-01`、`AT-TREE-02`、`AT-TAB-01`、`AT-EXT-01` ~ `AT-EXT-03`、`AT-NFR-01`（原目录 SHA-256 零写入初验）、`AT-NFR-02`（零网络权限校验）。
- **6. 量化验收标准**：
  - `module.json5` 请求权限列表中 `0` 网络权限；
  - PC/Pad 打开含 `.git`、`node_modules`、`build` 的真实仓库不发生文件复制，冷启动自动 `activatePermission` 恢复项目与已打开标签列表；撤销权限或移走目录时 100% 呈现双按钮恢复引导页，无闪退；
  - 手机端选择 `≥ 500 MB` 目录 100% 拦截且沙箱 `0` 写入；复制或解压途中点击「取消」，`200 ms` 内中止且 `.staging_*` 100% 删除；
  - 7 类异常/恶意 `.zip`（非 zip 魔数、加密包、Zip Slip、越界软链、超配额压缩炸弹、CRC 损坏、同名冲突覆盖失败）100% 安全拦截回滚，覆盖失败时原同名沙箱项目完好无损；
  - 文件树 100% 展示 `.git`、`build`、隐藏文件与二进制文件，绝不套用 `.gitignore`；
  - 系统文件管理器点击 `.gd` / `.json5` / `.json` / `.cs` / `.rs` / `.cpp` / `.py` 均能调起单文件视图并挂起原项目，关闭单文件后 `<tempDir>/single_files/` 残留文件数 = `0`。
- **7. 潜在风险与应对预案**：
  - *风险*：深层含数万子文件的目录在手机复制预扫阶段耗时较长导致用户以为卡死。
  - *预案*：预扫描同样通过 `TSFN` 每 `100 ms` 上报“已扫描文件数与累计 MB”并绑定 `CancellationRegistry`，一旦累计达到 `500 MB` 立即短路退出（无需扫完剩余文件）。

---

### 里程碑 M2：高性能 `OH_Drawing` 代码阅读视口、严格解码与页内查找/跳行

- **1. 实现目标**：
  完整落地 `XComponent(SURFACE) + OH_Drawing + OH_NativeVSync + 256 行 LineTypographyLruCache` 核心代码渲染引擎；实现 `UTF-8 / UTF-8 BOM / UTF-16 LE / UTF-16 BE` 严格解码器、非法编码 `U+FFFD` 替换与顶部警示条、二进制拦截、`5 MB / 50 MB`（及 `> 10,000` 字符超长单行）三级大文件保护、`LF/CRLF` 剥离与 `Tab(4列) + UTF-16` 三向零误差列映射；落地深浅色双主题切换、行号同步、软换行续行留空、字号无级缩放首行锚点保持、三端统一手势（单击同词高亮、长按350ms/右键 4 项浮层、长按拖动/鼠标左右键拖动跨行选区与复制、**0 次弹起 IME**），以及独立入口 #1「当前文件文本查找」与「转到行号」。
- **2. 涉及模块**：
  - `M05 文本解码模块`、`M06 代码显示模块`、`M07 多标签页管理（每标签独立滚动行/像素偏移恢复）`、`M11 文件内搜索模块`、`M14`（转到行号子项）
  - `L5`：`CodeViewportContainer`、`InFileSearchBar`、`GotoLineDialog`、深浅色主题 Token 监听
- **3. 前置条件**：
  - 里程碑 `M1` 全部验收通过。
- **4. 预期交付**：
  - 容器侧 `cr_decoder_and_coord_tests`（编码、二进制、混合换行、Tab/UTF-16 映射、子串查找单测）；
  - 可安装真机验证包 `CodeReader-M2.hap`（具备完整流畅的只读多标签大文件阅读、选区复制、页内查找与跳行体验）。
- **5. 关联验收测试用例**：
  - `AT-UI-01` ~ `AT-UI-05`、`AT-INT-01` ~ `AT-INT-07`、`AT-SEARCH-01`、`AT-SEARCH-02`、`AT-NAV-05`、`AT-TAB-02`、`AT-ENC-01` ~ `AT-ENC-04`、`AT-FILE-01` ~ `AT-FILE-04`、`AT-NFR-04`（渲染帧率与 50MB 内存基线）。
- **6. 量化验收标准**：
  - 开启 `LineTypographyLruCache`（256 行）与 `OH_NativeVSync` 帧合并后，在 MatePad Pro 与 Pura 70 上连续滑动常规代码文件与 `5 MB ~ 50 MB` 精简模式文件，缓存命中帧绘制耗时 **`< 6 ms`**（流畅无掉帧卡顿、零 `AppFreeze`）；
  - `50 MB` 文件从点击到首屏上屏渲染完成 **`< 500 ms`**，渲染相关内存净增 **`< 80 MB`**；`> 50 MB` 文件 100% 展示超限保护页；
  - 含 `Tab`、中文、`CRLF` 的代码行在软换行开启与关闭两种状态下，点击任意字符命中的 `(物理行, 字符列)` 误差严格为 **`0 行 0 列`**，开启软换行时折行续行左侧行号栏 100% 留空；
  - 代码区任意点击、双击、长按、拖选或外接键盘按键，系统输入法软键盘（IME）弹出次数严格为 **`0`**；
  - 页内查找 `Aa` 开关默认处于开启状态，仅做连续子串匹配，无正则/全字/替换控件。
- **7. 潜在风险与应对预案**：
  - *风险*：双指捏合连续快速缩放字号时，若每像素变化都清空 256 行 `Typography` 缓存全量重排，缩放手势期间可能出现帧率波动。
  - *预案*：双指捏合手势过程中按 `0.5 fp` 步进量化触发重排（限频每 VSync 最多 1 次，且仅排版当前屏幕可见的 ~35 行），松手后恢复完整 256 行预取缓存，兼顾跟手度与低开销。

---

### 里程碑 M3：统一 L1/L2 语法结构底座、全项目文本搜索、导航历史栈与 JSON/JSON5（P1）完整闭环

- **1. 实现目标**：
  集成 `Tree-sitter v0.27.3` 核心引擎，率先接入 **JSON、JSON5（P1 数据格式）** 以及 **GDScript、C#（P0 语言）** 的语法表：全面打通 L1 语法高亮（含残缺源码局部容错着色）、L2 代码块折叠（接入 `FoldProjectionMap`，行号栏跳过折叠隐藏行并渲染 `{...}` 胶囊）、成对括号匹配高亮、L2 文件大纲树（含 JSON/JSON5 完整嵌套键值层级大纲与 L3 按钮置灰说明）；同时完成独立入口 #2「全项目文本搜索」（含 18 目录 + `.gitignore` 默认排除与**指定子目录穿透**）以及「导航历史模块」（`Back / Forward` 四元组双栈 + 最近历史轨迹浮层）。
- **2. 涉及模块**：
  - `M08 代码解析模块`、`M06`（L1 Token 着色、折叠投影、括号匹配框）、`M12 项目全文搜索模块`、`M15 导航历史模块`
  - `L5`：`OutlinePanel`、`ProjectSearchPanel`、顶栏后退/前进与历史轨迹浮层
- **3. 前置条件**：
  - 里程碑 `M2` 全部验收通过。
- **4. 预期交付**：
  - 容器侧 `cr_treesitter_and_search_tests`（四语法表容错 AST、JSON5 扩展词法大纲、`.gitignore` 匹配与子目录穿透、四元组导航栈分支裁剪单测）；
  - 可安装真机验证包 `CodeReader-M3.hap`（**JSON 与 JSON5 至此达成 PRD 全部最终需求 100% 闭环**；全项目搜索、折叠、大纲与历史栈完整可用）。
- **5. 关联验收测试用例**：
  - `AT-UI-06` ~ `AT-UI-08`、`AT-SCOPE-01` ~ `AT-SCOPE-04`、`AT-SEARCH-03`、`AT-SEARCH-04`、`AT-HIST-01` ~ `AT-HIST-03`、`AT-LANG-04`（JSON）、`AT-LANG-05`（JSON5）。
- **6. 量化验收标准**：
  - JSON5 全部扩展词法（`//` 与 `/* */` 注释、无引号键名、单引号与多行转义字符串、尾随逗号、`0x...` 十六进制、`Infinity`/`NaN`）100% 正确着色并生成完整层级键值大纲；长按/右键浮层中 L3 三项按钮固定置灰并显示“数据格式不适用符号定义与引用导航”；
  - 向 `.gd`、`.cs`、`.json`、`.json5` 文件中部注入未闭合括号或语法错误，文件正常打开不崩溃，错误区以外正常代码保持 L1 高亮与 L2 大纲；
  - 全项目文本搜索默认排除 `.git`、18 个依赖构建目录、`.gitignore` 与二进制文件；当手动指定 `build/sub` 等被排除子目录时 100% 穿透返回该子目录匹配项；
  - 导航历史栈完整通过 `A -> B -> C` 连续两次后退、两次前进、以及退回 `B` 后跳 `D` 清空 `C` 分支的四元组精确位置测试。
- **7. 潜在风险与应对预案**：
  - *风险*：如前序 `POC-04` 实测发现，`OHOS clang 15.0.4` 直接在 `8 MB` 默认栈下编译 38 MB 的 `tree-sitter-c-sharp/src/parser.c` 会发生栈溢出。
  - *预案*：在工程构建脚本中固化分包静态库预编译策略（在 `ulimit -s 65536` 下将各语言语法表独立编译为 `libcr_grammars_p0p1.a`），使日常 `hvigorw` 增量编译免重编巨型语法表且 100% 零崩溃。

---

### 里程碑 M4：SQLite WAL 本地索引架构与 P0 核心语言（GDScript、C#）L3 深度语义导航

- **1. 实现目标**：
  落地 `M10 本地索引模块`（内嵌 `SQLite 3.55.0` WAL 单写多读连接池、两阶段后台索引流水线、重启指纹校验免重建、外部重载 `file_deps` 增量更新、当前激活标签高优抢占）；实现 `M09 语言分析适配模块` 核心框架与 **P0 第一优先级语言（GDScript、C#）** 的完整 L3 静态作用域与类型绑定引擎；全面打通独立入口 #3「符号搜索（100% 真实解析符号 + 索引进度横幅）」、「跳转到定义」、「跳转到实现（含多实现候选选择弹窗）」、「查找引用（独立引用面板）」及全部诚实降级原因提示。
- **2. 涉及模块**：
  - `M09`（`ILanguageSemanticAdapter` + `GdscriptSemanticAdapter` + `CSharpSemanticAdapter`）、`M10 本地索引模块`、`M13 符号搜索模块`、`M14 定义与引用导航模块`
  - `L5`：`SymbolSearchPanel`、`ReferencesPanel`、多候选目标选择浮层、非阻塞诚实原因胶囊提示
- **3. 前置条件**：
  - 里程碑 `M3` 全部验收通过。
- **4. 预期交付**：
  - 容器侧 P0 黄金测试样本工程集（含多脚本 `project.godot`/`res://`/`autoload`/`class_name`/类型标注与未标注 `Variant` 的 Godot 测试工程；含跨文件 `partial class`/接口多实现/方法重载/外部 `.dll` 引用的 C# 测试工程）自动化语义断言 100% 通过；
  - 可安装真机验证包 `CodeReader-M4.hap`（P0 语言达成 L1+L2+L3 全能力闭环）。
- **5. 关联验收测试用例**：
  - `AT-SEARCH-05`、`AT-SEARCH-06`、`AT-NAV-01` ~ `AT-NAV-04`、`AT-LANG-01`（GDScript L1~L3 及动态 `Variant` 诚实边界）、`AT-LANG-02`（C# L1~L3、`partial` 合并、多实现跳转及外部程序集诚实边界）、`AT-NFR-03`（后台满载建索引期间前台阅读抢占与零阻塞）。
- **6. 量化验收标准**：
  - **GDScript**：跨文件 `class_name`、`extends "res://..."`、`preload("res://...")`、`project.godot` `[autoload]` 单例、显式类型标注成员/方法/信号的定义跳转、子类覆写实现跳转、精确引用查询准确率 100%；对未标注类型的 `Variant` 变量调用方法时 100% 弹出“动态类型未标注，无法静态确证跳转目标”，**0 次混入同名无关类方法**；
  - **C#**：跨文件 `namespace`/`using`/`global using`、**跨文件 `partial class` 成员合并**、从 `interface` 或 `virtual` 方法跳转到全部实现类/`override` 方法（多候选弹窗选择）、精确引用查询（严格隔离 `Foo.Update()` 与 `Bar.Update()`）100% 准确；对外部 `.dll`/BCL 无源码符号 100% 提示“目标定义位于外部程序集，当前项目无对应源码”；
  - **符号搜索**：注释与字符串中的同名标识符出现率严格为 **`0%`**；索引未满 100% 时顶部实时显示百分比提示；冷启动重开未修改项目 `1 秒` 内复用持久化索引就绪。
- **7. 潜在风险与应对预案**：
  - *风险*：大型 C# 工程中大量链式方法调用（如 `a.GetB().GetC().DoWork()`）在阶段 B 跨文件解析时若反复查 SQLite 单行会导致 I/O 放大。
  - *预案*：阶段 B 索引期在内存中构建当前项目的只读紧凑**类型成员符号哈希投影视图（`InMemorySymbolLookupTable`，10 万符号仅占 ~12 MB 内存）**，阶段 B 全部走内存 `O(1)` 符号消解后一次性事务批量写回 `symbol_references`，索引结束立即释放该投影表。

---

### 里程碑 M5：P1/P2 C++ 与 C 语言支持 —— 进程内裁剪版 `libclang.so` 与编译数据库重映射

- **1. 实现目标**：
  验收并接入 Windows R5-5600 主机交叉编译产出的裁剪单目标 `libclang.so`（及内置基础标准头文件 `resource_include`）；集成 `tree-sitter-cpp` 与 `tree-sitter-c` 驱动即时 L1 高亮与 L2 大纲/折叠；实现 `ClangTuSemanticAdapter` 进程内后台单 TU 流水线（强制 `LIBCLANG_DISABLE_CRASH_RECOVERY=1`、解析完单 TU 提取 USR 定义/声明-实现/虚函数 `override`/精确引用入 SQLite 后立即 `clang_disposeTranslationUnit`），完整支持 `compile_commands.json` 异机绝对路径内存重映射与无配置项目的头文件目录启发式扫描回退。
- **2. 涉及模块**：
  - `M08`（`tree-sitter-cpp` `v0.23.4`、`tree-sitter-c` `v0.24.2`）、`M09`（后端 B：`ClangTuSemanticAdapter`）、`M10`（头文件 `#include` 反向依赖级联更新）
- **3. 前置条件**：
  - 里程碑 `M4` 验收通过；
  - Windows 主机交叉编译产物通过 [verify_handoff_artifacts.sh](file:///vol2/1000/code/Antigravity/CodeReader/poc/handoff/verify_handoff_artifacts.sh) 校验，且在 MatePad Pro 与 Pura 70 上完成 **`POC-05` 50-TU 连续解析内存与稳定性压测**。
- **4. 预期交付**：
  - C/C++ 黄金测试工程集（含带异机 Linux/Windows 绝对路径 `compile_commands.json` 的 C++ 模板/重载/虚函数工程、无 `compile_commands.json` 的纯头文件+源文件 C/C++ 工程、缺失第三方 SDK 头文件的边界工程）验收通过；
  - 可安装真机验证包 `CodeReader-M5.hap`（P0 + P1 全部 5 门语言 + P2 C 语言全部达成闭环）。
- **5. 关联验收测试用例**：
  - `AT-LANG-03`（C++ 有/无 `compile_commands.json`、`.h <-> .cpp` 跳转、虚函数实现、重载引用消歧、缺外部头文件诚实提示）、`AT-LANG-08`（C 语言不同 `struct` 同名字段区分与 `static` 翻译单元隔离）、`AT-NFR-01`（确认 `libclang` 在原项目目录 `0` 缓存文件生成）。
- **6. 量化验收标准**：
  - 后台单线程串行执行 `libclang` TU 解析期间，当前打开的 `.cpp`/`.h` 文件仍由高优队列 `Tree-sitter` 在 `< 100 ms` 内即时呈现 L1 高亮与 L2 大纲，绝不等待 `libclang`；
  - 连续索引 100+ 个 C++ TU 进程无信号崩溃，内存随 `clang_disposeTranslationUnit` 平稳回收（峰值增量 `< 350 MB`），原项目目录 **0 字节写入（绝不生成 `.cache/clangd` 或 `.pch`）**；
  - 缺失外部系统/第三方头文件导致符号未决时，100% 提示“缺少编译配置或外部头文件，无法确定该符号语义目标”。
- **7. 潜在风险与应对预案**：
  - *风险*：无 `compile_commands.json` 的大型 C++ 仓库仅存在大量 `.h` 文件被多个 `.cpp` 重复包含，逐 `.cpp` 全量重解析公共头较慢。
  - *预案*：优先按当前用户已打开目录邻近的 TU 动态提权优先解析（按需局部提速），并在 SQLite 按 `(USR, file_id, line, col)` 做引用唯一性去重写入。

---

### 里程碑 M6：P2 梯队扩展 —— Python 与 Java 的 L1/L2/L3 完整集成

- **1. 实现目标**：
  完成第三优先级（P2）剩余的 **Java** 与 **Python** 两门语言：
  - **Java**：集成 `tree-sitter-java` (`v0.23.5`) + 复用 M4 静态 OOP 类型与继承图核心构建 `JavaSemanticAdapter`（支持源码根自动探测、`package`、显式/通配符/静态 `import`、`interface`/`implements`、`@Override` 实现跳转、方法重载消歧，外部 `.jar`/JDK/Lombok 未展开诚实提示）；
  - **Python**：集成 `tree-sitter-python` (`v0.25.0`) + 根据 `POC-06` 真机实测结论接入 `astral-sh/ty` FFI 后端（若 `ty` 移动端内存或 musl 构建受阻，则无缝启用同构原生 PEP 484 静态类型与跨模块 `import` 绑定器），支持相对/绝对导入、类继承方法覆写与类型标注成员导航。
- **2. 涉及模块**：
  - `M08`（`tree-sitter-java`、`tree-sitter-python`）、`M09`（`JavaSemanticAdapter`、`PythonSemanticAdapter`）
- **3. 前置条件**：
  - 里程碑 `M5` 验收通过；`POC-06` 中关于 `ty` 的编译与移动端内存评估已得出明确二选一结论。
- **4. 预期交付**：
  - Python 与 Java 黄金测试样本工程单测套件；
  - 可安装真机验证包 `CodeReader-M6.hap`（累计完成 P0 + P1 + P2 共 8 种目标语言）。
- **5. 关联验收测试用例**：
  - `AT-LANG-06`（Python 模块相对/绝对导入、PEP 484 类型成员跳转、子类覆写实现与无类型动态参数诚实提示）、`AT-LANG-07`（Java 包导入、接口多实现跳转、精确引用与外部 `.jar` 诚实提示）。
- **6. 量化验收标准**：
  - Java 项目内跨包类、接口多实现、`@Override` 覆写方法与静态确证引用 100% 准确，对 `java.*` 标准库及外部 Maven/Gradle `.jar` 无源码符号 100% 明确提示外部依赖；
  - Python 项目内 `import` / `from .sub import ...`、类定义、显式类型标注变量属性/方法跳转与子类覆写查找 100% 准确，对未标注动态参数属性访问或外部 `pip` 包符号明确给出诚实边界提示。
- **7. 潜在风险与应对预案**：
  - *风险*：`astral-sh/ty` 内置全量 typeshed 后若在多项目连续切换时常驻 Salsa 增量数据库占用过高内存。
  - *预案*：无论选用 `ty` 还是原生 PEP 484 绑定器，均强制遵循与 `libclang` 相同的**“索引期提取入 SQLite 后释放引擎重型内存缓存”**生命周期契约，保障手机端低内存安全。

---

### 里程碑 M7：P3 梯队收官（Rust、JavaScript、TypeScript）与全量 11 语言三端终验加固

- **1. 实现目标**：
  完成第四优先级（P3）的 **Rust、JavaScript、TypeScript（含 JSX/TSX）** 三门语言，实现全部 11 种目标语言大满贯，并执行全应用级非功能、合规与极端边界终验：
  - **Rust**：集成 `tree-sitter-rust` (`v0.24.2`) + 原生轻量 `RustSemanticAdapter`（解析 `Cargo.toml` crate 根、`mod` 模块树、`use crate::/super::/self::/as`、`struct`/`enum`/`trait`/`fn`、`trait` 定义 → `impl Trait for Type` 实现跳转；对外部 crate 与过程宏生成项给出诚实边界提示）；
  - **JavaScript & TypeScript**：集成 `tree-sitter-javascript` (`v0.25.0`)、`tree-sitter-typescript` (`v0.23.2`) + 经 `POC-06` 验证的纯 Rust `oxc`（`oxc_parser` + `oxc_semantic` + `oxc_resolver` 含 `tsconfig.json` `paths` 别名解析）+ 跨文件 ESM/CJS 导出与显式类型/接口 `implements` 绑定层；
  - **发布级终验与开源合规**：内置「关于与开源软件许可声明」静态只读页（完整收录 MIT / Zlib / Apache-2.0 with LLVM-exception 版权声明文本），完成全端低内存 `onMemoryLevel` 压力测试、全程飞行模式测试与原目录 SHA-256 零写入终验。
- **2. 涉及模块**：
  - `M08`（Rust / JS / TS / TSX 语法表）、`M09`（`RustSemanticAdapter`、`OxcJsTsSemanticAdapter`）、`M16`（低内存回收联调）、开源许可声明静态视图
- **3. 前置条件**：
  - 里程碑 `M6` 验收通过；Windows 主机交叉编译的 `POC-06` `libcodereader_rust_ffi.a`（`oxc` FFI 静态库）已通过 `verify_handoff_artifacts.sh` 校验。
- **4. 预期交付**：
  - 全量 11 种语言黄金测试语料库容器自动化回归全绿报告；
  - 最终候选发布版 `CodeReader-v1.0-RC.hap`（纯 `arm64-v8a`）。
- **5. 关联验收测试用例**：
  - `AT-LANG-09`（Rust `mod`/`use`、`trait -> impl` 跳转与过程宏/外部 crate 诚实提示）、`AT-LANG-10`（JavaScript 闭包作用域遮蔽区分与 ESM/CJS 导入导出跳转）、`AT-LANG-11`（TypeScript `tsconfig` `paths` 别名、`interface -> implements` 跳转与复杂条件泛型边界提示）、`AT-LANG-12`（混合多语言综合工程联调）、`AT-NFR-01` ~ `AT-NFR-05` 全量终验。
- **6. 量化验收标准**：
  - [ACCEPTANCE_TESTS.md](file:///vol2/1000/code/Antigravity/CodeReader/ACCEPTANCE_TESTS.md) 中 A ~ G 七大测试组全部用例 **100% 通过**；
  - 最终 HAP 安装包总大小 **`< 2 GB`**（预计实测在 `80 ~ 150 MB` 量级，远优于 2 GB 上限）；
  - 开源依赖许可证 **0 GPL / 0 AGPL / 0 商业受限组件**；
  - 真机全程飞行模式 + 导入前后原目录全文件 SHA-256 校验 `0` 差异 100% 通过。
- **7. 潜在风险与应对预案**：
  - *风险*：TypeScript 项目存在多层 `tsconfig.base.json` `extends` 继承与 monorepo 子包独立 `tsconfig.json`。
  - *预案*：`oxc_resolver` 原生内置了完整的 `tsconfig.json` `extends` 链与向上就近查找机制，适配器直接按源文件所在目录就近绑定所属 `tsconfig.json` 上下文，避免手写简陋路径拼接出错。

---

## 4. 阶段 6 正式编码启动与推进守则（里程碑门禁契约）

一旦进入阶段 6 正式开发，每一个里程碑（`M1` 至 `M7`）均严格按以下 **五步闭环门禁** 单独推进，绝不跨里程碑混写未验收代码：

1. **编写当前里程碑的模块代码与配套自动化测试**（严格遵循已确认的 [PRD.md](file:///vol2/1000/code/Antigravity/CodeReader/PRD.md)、[ARCHITECTURE.md](file:///vol2/1000/code/Antigravity/CodeReader/ARCHITECTURE.md) 与 [UI_DESIGN.md](file:///vol2/1000/code/Antigravity/CodeReader/UI_DESIGN.md)，不擅自增删需求，不用临时硬编码掩盖架构问题）；
2. **容器侧 `-j2` 构建与原生自动化回归测试 100% 跑绿**；
3. **`hvigorw` 实际打包产出该里程碑可安装的 `arm64-v8a` Stage HAP** 并执行包结构/权限静态审计；
4. **交付真机验收**：对照 [ACCEPTANCE_TESTS.md](file:///vol2/1000/code/Antigravity/CodeReader/ACCEPTANCE_TESTS.md) 执行当前里程碑对应的验收用例（若实现中发现原定局部技术细节受阻，**立即暂停并说明原因、影响与替代方案**，经你确认后再调整）；
5. **获得你对该里程碑的验收确认后，再开启下一里程碑**。
