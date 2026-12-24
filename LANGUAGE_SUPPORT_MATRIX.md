# CodeReader 编程语言支持矩阵（LANGUAGE_SUPPORT_MATRIX）

- **目标平台**：HarmonyOS API 26 (`arm64-v8a`，纯离线、只读、零外部运行时)
- **验证日期**：2026-12-24
- **核心原则**：
  1. 严格区分 **L1（语法阅读）**、**L2（结构分析）**、**L3（跨文件语义分析）** 三个能力层级；
  2. 遵循研发优先级梯队：**P0（GDScript、C#） → P1（C++、JSON、JSON5） → P2（Python、Java、C） → P3（Rust、JavaScript、TypeScript）**；
  3. **严禁伪造语义能力**：凡因动态类型、宏展开或离线缺失外部依赖/头文件而无法静态确证的场景，明确标注诚实降级边界，绝不以纯文本或正则匹配冒充语义跳转与引用结果。

---

## 1. 11 种语言能力可行性总览矩阵

| 优先级 | 语言 | L1 / L2 底层引擎 | L3 底层语义引擎 | L1 语法高亮与容错 | L2 结构/折叠/大纲 | L3 跳转到定义 | L3 跳转到实现 | L3 查找引用 | 目标最高等级 |
| :---: | :--- | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **P0** | **GDScript** | `tree-sitter-gdscript` (`v6.1.0`, MIT) | 自研 Native GDScript 静态绑定器（解析 `project.godot`、`res://`、`class_name`、`extends`、类型标注） | 完整支持 | 完整支持 | 静态类型/全局类/显式路径精准支持；动态 `Variant` 明确提示 | 支持子类覆写方法（`extends` 链内） | 支持静态确证符号；动态调用明确标注边界 | **L3（静态确定域）** |
| **P0** | **C#** | `tree-sitter-c-sharp` (`v0.24.0`, MIT) | 自研 Native C# 静态类型与作用域绑定引擎（支持 `partial` 合并、接口/继承树） | 完整支持 | 完整支持 | 完整支持项目内符号；外部 `.dll`/NuGet 明确提示 | 完整支持接口实现类与虚/抽象方法覆写 | 完整支持项目内静态可推导符号；`dynamic` 明确提示 | **L3（高深度静态）** |
| **P1** | **C++** | `tree-sitter-cpp` (`v0.23.4`, MIT) | 进程内裁剪版 `libclang.so`（`Apache-2.0 WITH LLVM-exception`）+ 编译数据库重映射 + 头文件启发式推断 | 完整支持 | 完整支持 | 有 `compile_commands.json` 编译器级精准；无配置时启发式支持，缺外部头文件明确提示 | 支持 `.h` 声明 → `.cpp` 定义及虚函数 `override` 派生实现 | 编译器级 USR 精准引用（按 TU 索引落盘）；缺外部头文件明确提示 | **L3（编译器级，待 POC-05）** |
| **P1** | **JSON** | `tree-sitter-json` (`v0.24.8`, MIT) | 不适用（数据格式） | 完整支持 | 完整支持（对象/数组折叠 + 键值树大纲） | 不适用（UI 置灰提示） | 不适用（UI 置灰提示） | 不适用（UI 置灰提示） | **L2（专属数据大纲）** |
| **P1** | **JSON5** | `Joakker/tree-sitter-json5` (`MIT`) *\[注 1\]* | 不适用（数据格式） | 完整支持（含注释/单引号/尾随逗号/无引号键） | 完整支持（对象/数组折叠 + 键值树大纲） | 不适用（UI 置灰提示） | 不适用（UI 置灰提示） | 不适用（UI 置灰提示） | **L2（专属数据大纲）** |
| **P2** | **Python** | `tree-sitter-python` (`v0.25.0`, MIT) | 优先集成 `astral-sh/ty` (`v1.0.0`, MIT, 纯 Rust)；兜底为 Tree-sitter + PEP 484 静态绑定器 | 完整支持 | 完整支持 | 完整支持模块/类/函数及静态类型标注属性；未标注动态属性明确提示 | 支持明确继承链中的子类覆写方法（Python 无显式 `interface` 时针对基类方法提供子类覆写） | 完整支持局部/模块/类与静态类型确证引用；动态反射明确提示 | **L3（静态与类型提示域，待 POC-06）** |
| **P2** | **Java** | `tree-sitter-java` (`v0.23.5`, MIT) | 复用自研 Native 静态 OOP 作用域与继承绑定核心（适配 `package`/`import`） | 完整支持 | 完整支持 | 完整支持项目内源码类/方法/字段；外部 `.jar`/JDK 源码缺失时明确提示 | 完整支持 `interface` 实现类与 `abstract`/父类方法 `@Override` | 完整支持项目内静态确证引用；反射调用明确提示 | **L3（高深度静态）** |
| **P2** | **C** | `tree-sitter-c` (`v0.24.2`, MIT) | 进程内裁剪版 `libclang.so`（与 C++ 共用同一引擎） | 完整支持 | 完整支持 | 完整支持 `.h`/`.c` 函数、结构体、宏、枚举定义跳转；缺外部头文件明确提示 | 支持 `.h` 函数原型声明 → `.c` 函数体实现跳转 | 编译器级 USR 精准引用（区分不同结构体同名成员） | **L3（编译器级，待 POC-05）** |
| **P3** | **Rust** | `tree-sitter-rust` (`v0.24.2`, MIT) | 自研轻量 Native Rust 模块与 Trait 静态绑定器（解析 `Cargo.toml`/`mod`/`use`/`impl`） | 完整支持 | 完整支持 | 支持项目内 `mod`/`use`、`struct`/`enum`/`fn`/`const` 与显式类型方法；宏生成项与外部 crate 明确提示 | 完整支持 `trait` 定义 → `impl Trait for Type` 实现跳转 | 支持非宏生成的项目内静态确证引用；过程宏生成代码明确提示 | **L3（项目内无宏静态域）** |
| **P3** | **JavaScript** | `tree-sitter-javascript` (`v0.25.0`, MIT) | `oxc-project/oxc` (`oxc_parser`+`oxc_semantic`+`oxc_resolver`, MIT) + 跨文件导出绑定层 | 完整支持 | 完整支持 | 支持 ESM `import`/`export`、CJS `require`、单文件词法作用域与显式 `class` 成员；无类型动态对象属性明确提示 | 支持 ES6 `class extends` 子类覆写方法；非类动态原型链明确提示 | 支持词法绑定变量、模块导入导出函数与类；动态属性访问明确提示 | **L3（模块与词法静态域，待 POC-06）** |
| **P3** | **TypeScript** | `tree-sitter-typescript` (`v0.23.2`, MIT, 含 TS/TSX) | `oxc-project/oxc`（含 `tsconfig.json` `paths` 解析）+ 显式类型标注与跨文件接口/类绑定层 | 完整支持（含 TSX） | 完整支持 | 完整支持模块导出、`tsconfig` 路径别名、接口/类型别名/类/显式类型成员；复杂条件泛型推导明确提示 | 支持 `class implements Interface` 与 `extends` 子类实现跳转 | 完整支持模块导出、局部/类/显式类型标注符号引用；隐式结构化子类型动态匹配明确提示 | **L3（静态类型标注域，待 POC-06）** |

> *\[注 1\]*：JSON5 优先使用 `Joakker/tree-sitter-json5` 统一接入 Tree-sitter 管线；若 `POC-04` 中发现极端畸形 JSON5 文件的错误恢复效果不理想，可无缝替换为约 600 行纯 C++ 恐慌模式容错递归下降解析器，外部接口零改动。

---

## 2. 逐门语言五维可行性详细拆解

### 2.1 GDScript（优先级：P0）
- **依赖与许可**：`PrestonKnopp/tree-sitter-gdscript`（`v6.1.0`，`MIT`）+ 自研 Native GDScript 静态绑定器；放弃剥离 Godot 官方 `modules/gdscript/`（因其强耦合引擎 `ClassDB`/`Variant`/`Object`）。
- **语法高亮（L1）**：完整覆盖 Godot 3.x / 4.x 语法，包括 `@export` / `@onready` / `@tool` 注解、类型化数组 `Array[T]`、字典、Lambda、`await`、`super`、`class_name`、`extends`、`signal`、`#region`；语法残缺时局部容错不崩溃。
- **代码结构（L2）**：精准提取全局脚本类（`class_name`）、内部类（`class Inner:`）、函数/静态函数、信号（`signal`）、枚举、常量、成员变量（含属性 `get`/`set`）生成文件大纲与缩进块折叠。
- **跳转到定义（L3）**：
  - *精准支持*：同文件局部变量/参数/成员/函数/信号/内部类；跨文件通过 `class_name` 注册的全局类；通过 `project.godot` 的 `[autoload]` 解析的全局单例及其成员；通过 `extends "res://..."`、`const M = preload("res://...")` 及显式静态类型标注（`var p: Player`、`func get_p() -> Player`、`:=` 构造推导）解析的跨脚本方法/属性/信号。
  - *诚实提示边界*：未标注类型的 `Variant` 参数/变量调用成员（如 `func foo(x): x.hit()`）、字符串反射调用（`call("hit")`、`emit_signal("...")` 动态拼接）以及 Godot 引擎内置 C++ 类（如 `Node2D`、`CharacterBody3D`，项目中无 `.gd` 源码）明确提示无法静态确证或属于引擎内置类。
- **跳转到实现（L3）**：对基类 `.gd` 脚本中的方法，在已索引的 `extends` 继承树中查找并列出所有覆写（同名函数）的子类 `.gd` 脚本实现。
- **查找引用（L3）**：精准统计静态可绑定的类、Autoload 单例、信号、函数与带类型标注成员的跨文件引用，彻底排除不同类同名方法及注释/字符串；对无类型标注变量访问同名属性的情况绝不混入结果，并在提示中注明静态范围边界。

### 2.2 C#（优先级：P0）
- **依赖与许可**：`tree-sitter/tree-sitter-c-sharp`（`v0.24.0`，`MIT`，覆盖 C# 1.0~14.0）+ 自研 Native C# 静态类型与跨文件符号绑定引擎。（注：已核实 `.NET NativeAOT` 对 OpenHarmony 尚未官方支持，`dotnet/runtime#132866` 仍未关闭，故不依赖 .NET 运行时/NativeAOT。）
- **语法高亮（L1）**：完整覆盖现代 C# 语法（`record`、文件作用域命名空间、主构造函数、可空类型 `T?`、属性访问器、泛型、模式匹配、LINQ、Preprocessor `#if/#region`）与容错着色。
- **代码结构（L2）**：精准生成命名空间 → 类/结构体/接口/记录/枚举 → 构造函数/方法/属性/字段/事件/索引器的嵌套文件大纲，支持大括号与 `#region` 代码折叠。
- **跳转到定义（L3）**：
  - *精准支持*：同文件与跨文件 `namespace` + `using` + `global using` + `using Alias = ...` 符号解析；**跨文件 `partial class/struct/interface` 完整合并**；字段/属性/方法（含按参数个数与显式静态类型做基础重载消歧）；局部 `var` 针对字面量、`new T()`、显式强转与已解析方法返回类型的链式推导（如 `manager.GetPlayer().Move()`）。
  - *诚实提示边界*：引用自外部预编译 `.dll` / NuGet 包 / .NET BCL（`System.*`）或 Godot C# 引擎程序集且项目内无对应 `.cs` 源码的符号，明确提示“目标位于外部程序集，项目内无源码”；`dynamic` 类型与高度复杂的隐式 LINQ Lambda 泛型重载推导无法静态确证时明确提示。
- **跳转到实现（L3）**：构建全项目类型继承与接口实现闭合图，支持从 `interface` 跳转到所有实现类、从接口方法/抽象方法/`virtual` 方法精准跳转到所有实现与 `override` 方法（多实现弹窗选择）。
- **查找引用（L3）**：基于命名空间 + 类型全限定签名精准查找类、接口、枚举、字段、属性、事件与方法的项目内引用，严格区分不同类下同名方法（如 `Foo.Update()` 与 `Bar.Update()` 互不串扰）。

### 2.3 C++（优先级：P1）
- **依赖与许可**：L1/L2 采用 `tree-sitter/tree-sitter-cpp`（`v0.23.4`，`MIT`）；L3 采用交叉编译的进程内裁剪版 `libclang.so`（`llvm/llvm-project`，`Apache-2.0 WITH LLVM-exception`，`-DLLVM_TARGETS_TO_BUILD="AArch64"`，`LIBCLANG_DISABLE_CRASH_RECOVERY=1`，列为 `POC-05` 验证）。
- **语法高亮（L1）**：由 Tree-sitter 即时渲染（不等待 `libclang` 后台解析），完整覆盖 C++11~C++23 语法、模板、宏指令、原始字符串与容错高亮。
- **代码结构（L2）**：由 Tree-sitter 即时生成命名空间、类/结构体/联合体/枚举、成员函数声明与定义、自由函数大纲及代码块折叠。
- **跳转到定义（L3）**：
  - *精准支持*：当项目包含 `compile_commands.json`（自动重映射原机器绝对路径与 `-I` 路径）时，具备真实 Clang 编译器前端语义能力（精确处理预处理宏、模板实例化、函数重载、命名空间 ADL 与 `auto` 推导）；当缺失 `compile_commands.json` 时，自动扫描项目非排除目录头文件构造 `-I` 列表启发式解析，支持常规项目内跨头文件与源文件跳转。
  - *诚实提示边界*：缺失目标平台系统 SDK 或外部第三方库头文件、或关键条件编译宏未定义导致 Clang 产生未解析 `RecoveryExpr`/依赖类型时，明确提示“缺少编译配置或外部头文件，无法确定该符号语义目标”。
- **跳转到实现（L3）**：利用 Clang USR（Unified Symbol Resolution）精准关联 `.h`/`.hpp` 中的类方法/函数声明与 `.cpp` 中的函数体实现，以及基类 `virtual` 方法到派生类 `override` 实现的跳转。
- **查找引用（L3）**：基于 Clang USR 索引全项目精确引用（严格区分不同命名空间、不同类与不同参数列表的重载函数），逐 TU 提取入 SQLite 后立即释放 AST 内存。

### 2.4 JSON（优先级：P1）
- **依赖与许可**：`tree-sitter/tree-sitter-json`（`v0.24.8`，`MIT`）。
- **语法高亮（L1）**：精准区分对象键名、字符串值、数值、布尔值、`null` 与结构标点，语法残缺文件可局部容错阅读。
- **代码结构（L2）**：支持任意深度对象 `{}` 与数组 `[]` 折叠、成对括号匹配，以及**完整层级键值树文件大纲**（展示嵌套 Key 与数组元素索引，点击直接跳转至对应键值行）。
- **跳转到定义 / 跳转到实现 / 查找引用（L3）**：**明确不适用**。数据格式无编程符号定义与实现概念，上下文操作浮层中对应按钮置灰并提示“JSON 数据格式不适用符号定义与引用导航”。

### 2.5 JSON5（优先级：P1）
- **依赖与许可**：`Joakker/tree-sitter-json5`（`MIT`；若 `POC-04` 发现容错不足则以纯 C++ 容错递归下降解析器兜底）。
- **语法高亮（L1）**：完整支持 JSON5 全部扩展词法：单行 `//` 与多行 `/* */` 注释、无引号合法标识符键名、单引号字符串、反斜杠跨行字符串、尾随逗号、正号数字、十六进制数（`0x...`）、前导/尾随小数点、`Infinity`/`NaN`。
- **代码结构（L2）**：与 JSON 一致，提供多级对象/数组折叠、括号匹配与层级键值树文件大纲。
- **跳转到定义 / 跳转到实现 / 查找引用（L3）**：**明确不适用**，UI 置灰并给出明确提示。

### 2.6 Python（优先级：P2）
- **依赖与许可**：L1/L2 采用 `tree-sitter/tree-sitter-python`（`v0.25.0`，`MIT`）；L3 优先采用纯 Rust `astral-sh/ty`（`v1.0.0`，`MIT`，内置 typeshed，经 `POC-06` 验证交叉编译与内存），兜底为 Tree-sitter + PEP 484 静态类型绑定器。
- **语法高亮（L1）**：完整覆盖 Python 3.x（f-string、装饰器、`match/case`、`async/await`、类型标注）与容错高亮。
- **代码结构（L2）**：基于缩进块与 AST 生成类、方法、函数、嵌套函数与模块级常量的大纲树及精确代码块折叠。
- **跳转到定义（L3）**：
  - *精准支持*：跨文件 `import` / `from ... import ...`（含相对导入 `.` / `..`）、类与继承成员、带 PEP 484 类型标注及可静态推导赋值（如 `x = MyClass()`）的属性与方法定义。
  - *诚实提示边界*：动态注入属性（`setattr` / `__getattr__`）、未标注类型的函数参数动态方法调用、离线缺失的第三方 pip 包源码（如 `numpy` C 扩展）明确提示无法定位。
- **跳转到实现（L3）**：Python 无独立 `interface` 关键字，针对基类/抽象基类（`ABC` / `Protocol`）的方法，提供查找显式继承子类中同名覆写方法的能力；对普通非继承方法提示无子类实现。
- **查找引用（L3）**：精准统计静态可绑定的模块、类、函数、方法与带类型推导属性的跨文件引用，不把无类型动态对象的同名属性混充精确引用。

### 2.7 Java（优先级：P2）
- **依赖与许可**：`tree-sitter/tree-sitter-java`（`v0.23.5`，`MIT`）+ 复用与 C# 同构的 Native 静态 OOP 符号与继承绑定核心（无 JVM 依赖）。
- **语法高亮（L1）**：完整覆盖 Java 8~21 语法（注解、泛型、Lambda、`record`、`sealed class`、`switch` 表达式、文本块）与容错着色。
- **代码结构（L2）**：精准生成类/接口/枚举/记录/内部类/方法/字段/静态初始化块的大纲树与折叠区间。
- **跳转到定义（L3）**：
  - *精准支持*：基于 `package`、显式 `import`、静态导入、通配符导入（`import a.b.*;`）及源码根路径（`src/main/java` 等自动探测）解析项目内全部类、接口、字段、静态常量、局部变量与方法定义。
  - *诚实提示边界*：JDK 标准库（`java.*`）或外部 Maven/Gradle `.jar` 依赖（项目目录无对应 `.java` 源码）以及运行时反射调用（`Class.forName` / 注解处理器 Lombok 生成的 getter/setter 未写明在源码中）明确提示“外部依赖或编译期生成代码，源码中无定义”。
- **跳转到实现（L3）**：完整支持 `interface` → `implements` 类、`abstract`/父类方法 → 子类 `@Override` 实现方法跳转。
- **查找引用（L3）**：精准区分不同包、不同类下的同名方法与字段引用，支持基础参数个数重载区分。

### 2.8 C（优先级：P2）
- **依赖与许可**：L1/L2 采用 `tree-sitter/tree-sitter-c`（`v0.24.2`，`MIT`）；L3 与 C++ 共用进程内裁剪版 `libclang.so`（`Apache-2.0 WITH LLVM-exception`）。
- **语法高亮（L1）与代码结构（L2）**：完整覆盖 C89~C23 语法、预处理器指令、函数/结构体/联合体/枚举/`typedef` 大纲与折叠。
- **跳转到定义（L3）**：支持 `compile_commands.json` 与无配置启发式头文件扫描；精准支持函数、结构体、结构体成员字段、宏定义、`typedef`、全局/静态变量（区分 `static` 翻译单元可见性隔离！）的定义跳转；缺系统头文件时诚实提示。
- **跳转到实现（L3）**：精准支持 `.h` 中 `extern`/函数原型声明跳转到 `.c` 中的函数实现体。
- **查找引用（L3）**：编译器级 USR 精准引用（能严格区分两个不同 `struct` 中同名的成员字段如 `a->len` 与 `b->len`，以及不同 `.c` 文件中的同名 `static` 函数）。

### 2.9 Rust（优先级：P3）
- **依赖与许可**：`tree-sitter/tree-sitter-rust`（`v0.24.2`，`MIT`）+ 自研轻量 Native Rust 模块与 Trait 静态绑定器。（注：经核查 `rust-analyzer` `ra_ap_ide` 在无 `cargo`/sysroot/过程宏的离线移动端存在数百 MB~数 GB 高内存与宏失效问题，暂不直接内置重型 `ra_ap_ide`。）
- **语法高亮（L1）与代码结构（L2）**：完整覆盖现代 Rust（生命周期、泛型、`async/await`、宏调用、`mod`/`struct`/`enum`/`trait`/`impl`/`fn`）大纲与折叠。
- **跳转到定义（L3）**：
  - *精准支持*：解析 `Cargo.toml` crate 根、跨文件 `mod` 树、`use`（含 `crate::`/`super::`/`self::`/`as` 别名）、`struct`/`enum`/`trait`/`type`/`const`/`fn` 以及显式类型标注与 `Self`/`impl` 块内的方法定义。
  - *诚实提示边界*：外部 crates.io 依赖（无本地源码）、`core`/`std` 标准库定义、声明宏/过程宏（`#[derive(...)]`）自动生成的方法或结构体、高度复杂的 Trait 关联类型自动推导，明确提示离线无过程宏/外部 crate 边界。
- **跳转到实现（L3）**：精准支持从 `trait` 名称或 Trait 方法定义跳转到项目内全部 `impl Trait for Type` 实现块及对应方法。
- **查找引用（L3）**：精准统计项目内显式解析的模块、类型、Trait 与函数引用，不混入宏内未展开的纯文本。

### 2.10 JavaScript（优先级：P3）
- **依赖与许可**：L1/L2 采用 `tree-sitter/tree-sitter-javascript`（`v0.25.0`，`MIT`）；L3 采用 `oxc-project/oxc`（`oxc_parser` + `oxc_semantic` `0.163.0` + `oxc_resolver` `11.25.0`，`MIT`，经 `POC-06` 验证）+ 跨文件导出绑定层。
- **语法高亮（L1）与代码结构（L2）**：完整覆盖 ES2024+ 与 JSX 语法、类/函数/箭头函数/对象方法大纲与折叠。
- **跳转到定义（L3）**：
  - *精准支持*：单文件精确词法作用域（区分闭包遮蔽 `let`/`const`/`var`/参数）；跨文件 ES Module（`import`/`export` 具名与默认导出）及 CommonJS（`require`/`module.exports`）路径与导出符号解析；`class` 内部 `this.method()` 与直接构造实例化。
  - *诚实提示边界*：无 JSDoc/类型信息的动态对象属性访问（如 `function f(obj) { obj.run(); }`）、动态计算的 `require(varPath)` 与排除目录（`node_modules`）中的外部包明确提示无法静态确证。
- **跳转到实现（L3）**：针对 ES6 `class Base` 的方法，查找显式 `class Sub extends Base` 的子类覆写方法；非类结构明确提示不适用。
- **查找引用（L3）**：精准统计单文件词法绑定变量/函数以及跨文件显式导入导出符号的真实引用，排除动态同名属性与字符串。

### 2.11 TypeScript（优先级：P3）
- **依赖与许可**：L1/L2 采用 `tree-sitter/tree-sitter-typescript`（`v0.23.2`，`MIT`，支持 `.ts`/`.tsx`/`.mts`/`.cts`）；L3 采用 `oxc-project/oxc`（含 `tsconfig.json` `paths` 与 `extends` 解析）+ 显式类型标注与跨文件接口/类绑定层。
- **语法高亮（L1）与代码结构（L2）**：完整覆盖现代 TypeScript 与 TSX 语法（接口、类型别名、枚举、命名空间、泛型、装饰器、访问修饰符）大纲与折叠。
- **跳转到定义（L3）**：
  - *精准支持*：单文件词法绑定、跨文件 ESM 导入导出、`tsconfig.json` 路径别名（如 `@/utils/...`）、显式类型标注变量/参数/返回值（`const u: User`）的接口与类成员跳转。
  - *诚实提示边界*：`oxc` 不包含完整 TS 编译器级的条件类型/映射类型/深层结构化子类型推导引擎；遇复杂隐式泛型推导或外部 `@types`/排除依赖库时明确提示静态推导边界。
- **跳转到实现（L3）**：精准支持从 `interface` 跳转到所有显式 `implements` 该接口的类，以及基类/抽象类到 `extends` 子类覆写方法的跳转。
- **查找引用（L3）**：精准统计跨文件导入导出符号、显式声明类型（`interface`/`type`/`class`/`enum`）及显式标注类型的成员引用，严禁退化为纯文本同名查找。
