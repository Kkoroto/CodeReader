# CodeReader

纯离线、双层物理只读的 HarmonyOS 多语言源码阅读器（支持手机 / 平板 / 2-in-1 三端响应式布局）。

> **核心原则**：零网络权限（`0` 遥测 / `0` 联网）、双层物理只读（对用户源码目录 `0` 写入、`0` 污染）、代码阅读区零软键盘弹出（`0 IME`）、严禁伪造语义跳转（无法静态确证时如实提示原因，绝不盲搜同名符号）。

## 核心特性

- **11 种编程语言与数据格式支持**
  - **L1 容错语法高亮 + L2 折叠 / 括号匹配 / 文件大纲**：GDScript、C#、C++、C、JSON、JSON5、Python、Java、Rust、JavaScript、TypeScript / TSX（基于 `Tree-sitter v0.27.3`）。
  - **L3 跨文件静态语义导航（跳定义 / 跳实现 / 查找引用 / 符号搜索）**：
    - **GDScript**：`project.godot` `[autoload]`、`class_name`、`extends`、`preload`、显式类型与 `:=` 推导。
    - **C#**：跨文件 `partial class` 合并、`interface -> implements` 多实现、`virtual -> override`、重载消歧。
    - **C++ / C**：进程内 `libclang.so`（LLVM 19.1.7）+ 异机 `compile_commands.json` 路径自动重映射 + 项目内头文件启发式 `-I` 回退 + C 结构体字段与 `static` 文件作用域隔离。
    - **Java**：包根自动识别、显式 / 通配符 / 静态 `import`、接口多实现与 `@Override` 导航。
    - **Python**：绝对/相对 `import`、PEP 484 静态类型标注与继承覆写（无类型动态变量严格返回未确证提示）。
    - **Rust**：`Cargo.toml` crate 根、`mod` 树、`use crate::/super::/self::`、`trait -> impl Trait for Type`。
    - **JavaScript / TypeScript**：HarmonyOS `arm64-v8a` 静态链接 `oxc` + `oxc_resolver`，支持词法闭包遮蔽隔离、ESM / CommonJS、`tsconfig.json` `paths` 别名、`interface -> implements`。
    - **JSON / JSON5**：键/值区分着色、嵌套键值树大纲与折叠（语义导航项置灰并明确提示数据格式不适用）。
- **高性能原生代码视口**：`XComponent (SURFACE)` + `OH_Drawing` + `OH_NativeVSync` + `256-LRU` 行排版缓存；支持固定行号栏、软换行续行留空、单指触摸惯性缓停与滚轮急停、双指捏合 / `Ctrl+滚轮` 缩放、自由拖选复制、三级大文件保护（`<=5 MB` 全量、`5~50 MB` 精简分页、`>50 MB` 拦截）。
- **三类物理分离搜索与导航历史**：
  1. 当前文件子串查找（悬浮浮条）
  2. 全项目文本搜索（遵循 `.gitignore` 与默认构建排除目录，支持指定子目录穿透）
  3. 符号搜索（仅检索 `SQLite 3.55.0` WAL 索引中的真实 AST 符号，注释/字符串零混入）
  - 跨文件导航历史栈（后退 / 前进 / 最近轨迹下拉）。
- **三端只读工程管理**：平板/PC 原地只读持久化授权（`ohos.permission.FILE_ACCESS_PERSIST`），手机安全复制至私有沙箱，支持未加密 `.zip` 七重安全校验导入及私有沙箱存储空间管理。

## 项目结构

```text
CodeReader/
├── AppScope/                   # HarmonyOS 应用级配置与图标
├── entry/
│   └── src/main/
│       ├── cpp/                # Native C++17 核心（VFS、解码、视口渲染、Tree-sitter、SQLite 索引、11 语言语义引擎、NAPI）
│       ├── ets/                # ArkTS UI 层（响应式工作台、文件树、多标签、搜索/大纲/引用面板、开源许可页）
│       └── module.json5        # 模块配置（仅声明 FILE_ACCESS_PERSIST，0 网络权限）
├── tests/host/                 # Linux x86_64 宿主 C++ 自动化测试套件（M1 ~ M7，共 325 项用例）
├── scripts/verify_workspace.sh # 工作区一键自检脚本
├── third_party/                # （未入库，按需拉取）Tree-sitter 语法源码、minizip-ng、SQLite amalgamation
└── prebuilt/                   # （二进制未入库）交叉编译静态/动态库与构建说明（见 prebuilt/BUILD_REPORT.md）
```

## 构建与测试

### 1. 准备第三方源码与预编译依赖

为保持仓库精简，外部上游源码（`third_party/`）与体积较大的交叉编译产物（`prebuilt/`、`entry/libs/arm64-v8a/libclang.so`、`entry/src/main/resources/rawfile/clang_resource/include/`）已通过 `.gitignore` 排除。构建前需准备：

- `third_party/`：`minizip-ng`、`sqlite-amalgamation-3550000`、`tree-sitter` 及 11 语言语法仓库。
- `prebuilt/`：
  - 双端 Tree-sitter 与 SQLite 静态库：`prebuilt/{host-x86_64,ohos-arm64}/libcr_treesitter_{m3,m5,m6,m7}.a`、`libcr_sqlite3.a`。
  - HarmonyOS `arm64-v8a` 重型引擎（构建方式见 [prebuilt/BUILD_REPORT.md](prebuilt/BUILD_REPORT.md)）：
    - `libclang.so`（LLVM 19.1.7）放置于 `entry/libs/arm64-v8a/libclang.so`，其内置头文件放置于 `entry/src/main/resources/rawfile/clang_resource/include/`；
    - `libcodereader_rust_ffi.a`（`oxc` + `oxc_resolver`）及头文件放置于 `prebuilt/arm64-v8a/poc06_rust/`。

### 2. 运行宿主 C++ 自动化测试（Linux x86_64）

```bash
cmake -S tests/host -B build_host/host -DCMAKE_BUILD_TYPE=Release
cmake --build build_host/host -j2
ctest --test-dir build_host/host --output-on-failure
```

### 3. 构建 HarmonyOS Stage HAP（API 12+ / `arm64-v8a`）

配置 HarmonyOS Command Line Tools 环境后执行：

```bash
hvigorw assembleHap --mode module -p product=default --no-daemon --no-parallel
```

生成的未签名 HAP 位于 `entry/build/default/outputs/default/entry-default-unsigned.hap`。

## 开源协议与第三方声明

- 本项目自研代码默认采用 **MIT License**，详见 [LICENSE](LICENSE)。
- 本项目所集成的全部第三方组件均严格限定为宽松许可证（**0 GPL / 0 AGPL / 0 LGPL**），完整清单与许可证全文见 [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)（应用内置「关于与开源许可」离线页面亦同步展示）。
