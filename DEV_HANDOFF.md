# CodeReader v1.0-RC 全里程碑完工与实机验收交接档案（DEV_HANDOFF）

> **用途**：本轮会话已完成 Git 仓库初始化与全链路提交管理、根治首轮实机体验报告（[实机体验.md](file:///vol2/1000/code/Antigravity/CodeReader/UserReport/%E5%AE%9E%E6%9C%BA%E4%BD%93%E9%AA%8C.md)）中的全部 UI 响应式与交互缺陷、落地用户追加的两项体验优化（单指触摸惯性缓停 / 滚轮急停、搜索框防遮挡），并连续 100% 闭环 **里程碑 M5（C++ / C + `libclang.so`）、M6（Java / Python）与 M7（Rust / JS / TS + `oxc` FFI + 开源许可页 + 11 语言混合终验）**，产出最终候选包 **[CodeReader-v1.0-RC.hap](file:///vol2/1000/code/Antigravity/CodeReader/dist/CodeReader-v1.0-RC.hap)**。

---

## 1. 当前总体进度与交付包总览

- **更新时间**：`2026-12-24T17:56Z`
- **Git 仓库管理**：已建立本地 Git 仓库（`main` 分支）并配置 [.gitignore](file:///vol2/1000/code/Antigravity/CodeReader/.gitignore)，全里程碑提交历史清晰可追溯。
- **已完成全部里程碑（M1 ~ M7 全闭环，宿主单测累计 `325 passed, 0 failed`）**：
  - ✅ **里程碑 M1（只读工程底座、三端导入、`.zip` 七重防护、零排除文件树、多标签与沙箱管理）**
    - 宿主单测：`m1_core_tests` **`49 passed, 0 failed`**
    - HAP：[CodeReader-M1.hap](file:///vol2/1000/code/Antigravity/CodeReader/dist/CodeReader-M1.hap) (`2.1 MB`)
  - ✅ **里程碑 M2（`OH_Drawing + OH_NativeVSync + 256-LRU` 视口、严格解码、`5/50MB` 分级、零误差列映射、页内查找 #1、转到行号）**
    - 宿主单测：`m2_viewport_tests` **`39 passed, 0 failed`**
    - HAP：[CodeReader-M2.hap](file:///vol2/1000/code/Antigravity/CodeReader/dist/CodeReader-M2.hap) (`2.4 MB`)
  - ✅ **里程碑 M3（`Tree-sitter v0.27.3` L1/L2 + 全项目搜索 #2 + 导航历史栈 + P1 JSON/JSON5）**
    - 宿主单测：`m3_syntax_search_nav_tests` **`44 passed, 0 failed`**
    - HAP：[CodeReader-M3.hap](file:///vol2/1000/code/Antigravity/CodeReader/dist/CodeReader-M3.hap) (`11 MB`)
  - ✅ **里程碑 M4（`SQLite 3.55.0` WAL 持久化索引 + 符号搜索 #3 + P0 GDScript & C# L3）+ 实机 UI 热修与体验优化**
    - 宿主单测：`m4_index_and_p0_semantic_tests` **`35 passed, 0 failed`**
    - 根治 ArkUI `ViewPU` 全局 UI 停滞（细粒度零拷贝 `AppStorage` 订阅 + 移除 `@Builder` 按值传参）、`TabBarView` 左对齐与标签交互、`WorkspaceModalsOverlay` 删除确认弹窗、单指触摸惯性缓停（滚轮保持急停）、搜索框字号与垂直内边距防截断。
    - HAP：[CodeReader-M4.hap](file:///vol2/1000/code/Antigravity/CodeReader/dist/CodeReader-M4.hap) (`12 MB`) / [CodeReader-M4-fix1.hap](file:///vol2/1000/code/Antigravity/CodeReader/dist/CodeReader-M4-fix1.hap) (`12 MB`)
  - ✅ **里程碑 M5（P1 C++ & P2 C：`tree-sitter-c/cpp` + `CompileCommandsDb` 异机路径重映射 + 进程内 `libclang.so` 与 237 个内置头文件）**
    - 宿主单测：`m5_cpp_c_semantic_tests` **`45 passed, 0 failed`**（覆盖 `AT-LANG-03` 场景 A/B/缺失外部头文件诚实提示、`AT-LANG-08` 结构体字段/文件 `static` 作用域隔离、`AT-NFR-01` 零污染审计）
    - HAP：[CodeReader-M5.hap](file:///vol2/1000/code/Antigravity/CodeReader/dist/CodeReader-M5.hap) (`77 MB`, SHA-256 `d7eca82bef348719cf1ac7badc59cd4313434b3a70c6f82084412dc45daf7e98`)
  - ✅ **里程碑 M6（P2 Java & Python：`tree-sitter-java/python` + `JavaSemanticAdapter` & PEP 484 `PythonSemanticAdapter`）**
    - 宿主单测：`m6_java_python_semantic_tests` **`45 passed, 0 failed`**（覆盖 `AT-LANG-07` 包根/通配与静态导入/接口多实现/`@Override`/外部 `.jar` 边界、`AT-LANG-06` 相对绝对导入/PEP 484 静态类型与继承覆写/动态未标注参数 `UNRESOLVED_DYNAMIC_TYPE` 否决项）
    - HAP：[CodeReader-M6.hap](file:///vol2/1000/code/Antigravity/CodeReader/dist/CodeReader-M6.hap) (`78 MB`, SHA-256 `7af2b0039f8f75fa828b178cb3cad6453f06c708eab2987fd498a5858b26a15e`)
  - ✅ **里程碑 M7（P3 Rust / JS / TS / TSX + `oxc` FFI 接入 + 离线「关于与开源软件许可声明」视图 + 11 语言混合工程终验）**
    - 宿主单测：`m7_rust_jsts_e2e_tests` **`68 passed, 0 failed`**（覆盖 `AT-LANG-09` Rust `Cargo.toml`/`mod`/`use`/`trait -> impl`/外部 crate 与 `#[derive]` 边界、`AT-LANG-10` JS 闭包遮蔽隔离/ESM+CJS/动态属性否决项、`AT-LANG-11` TS/TSX `tsconfig.json` `paths` 别名/`interface -> implements`/外部 `node_modules` 边界、`AT-LANG-12` 11 语言混合仓库联调、`AT-NFR-01` 零写入审计）
    - **终验候选包**：[CodeReader-v1.0-RC.hap](file:///vol2/1000/code/Antigravity/CodeReader/dist/CodeReader-v1.0-RC.hap)（**`91.61 MB`** `< 2 GB`，SHA-256 `b1285d53880803c10dc09ec46ae8c5ec821afa6193191e88a33ef8290cb87a6e`，纯 `arm64-v8a`：`libcodereader.so` + `libclang.so` + `libc++_shared.so` + 237 个 Clang 内置头文件 + 静态链接 `oxc` FFI，`requestPermissions = ['ohos.permission.FILE_ACCESS_PERSIST']`，`0` 网络权限）
- **⏭️ 下一阶段**：等待用户安装 [CodeReader-v1.0-RC.hap](file:///vol2/1000/code/Antigravity/CodeReader/dist/CodeReader-v1.0-RC.hap) 进行实机深度体验并提交体验报告，再按实机反馈迭代打磨细节。
- **收官额度快照**（`2026-12-24T17:55Z`）：
  - `Gemini Models Five Hour Limit Remaining`：**`47%`**（重置时间：`2026-12-24 21:13 UTC`）
  - `Gemini Models Weekly Limit Remaining`：**`14%`**（重置时间：`2026-12-30 19:15 UTC`）

---

## 2. 常用一键验证与构建命令

```bash
# 1. 全量工作区健康自检（含 M1~M7 全部 7 套 325 项宿主 C++ 单测 + HAP 零网络权限审计 + 预编译 ABI 校验）
bash /vol2/1000/code/Antigravity/CodeReader/scripts/verify_workspace.sh

# 2. 重新编译并运行全部宿主 C++ 单测（2 核容器限 -j2）
cmake -S /vol2/1000/code/Antigravity/CodeReader/tests/host \
      -B /vol2/1000/code/Antigravity/CodeReader/build_host_m1/host \
      -DCMAKE_BUILD_TYPE=Release \
      -DZLIB_INCLUDE_DIR=/vol2/1000/code/Antigravity/CodeReader/build_host_m1/host/zlib_inc \
      -DZLIB_LIBRARY=/lib/x86_64-linux-gnu/libz.so.1
cmake --build /vol2/1000/code/Antigravity/CodeReader/build_host_m1/host -j2
ctest --test-dir /vol2/1000/code/Antigravity/CodeReader/build_host_m1/host --output-on-failure

# 3. HarmonyOS Stage HAP 离线打包（若新拉取仓库，先将 prebuilt/arm64-v8a/poc05_libclang/lib/libclang.so
#    拷至 entry/libs/arm64-v8a/ 且将 resource_include 拷至 entry/src/main/resources/rawfile/clang_resource/include/）
source /vol2/1000/code/Antigravity/harmonyos-tools/env.sh
export HVIGOR_USER_HOME="/vol2/1000/code/Antigravity/CodeReader/.hvigor_home"
node /vol2/1000/code/Antigravity/harmonyos-tools/command-line-tools/hvigor/bin/hvigorw.js \
  assembleHap --mode module -p product=default --no-daemon --no-parallel
```

---

## 3. 全量代码架构全景（11 语言全覆盖）

- **Native C++ 核心（`entry/src/main/cpp/`）**：
  - `common/`：`json_util.h`、`fs_util.h/.cpp`、`project_scope.h/.cpp`
  - `vfs/` & `project/`：`readonly_vfs.h/.cpp`、`sandbox_importer.h/.cpp`、`sandbox_persistence.h/.cpp`（含 `LIBCLANG_DISABLE_CRASH_RECOVERY=1` 与 `TMPDIR` 沙箱隔离）
  - `text/`：`line_column_mapper.h/.cpp`、`document_buffer.h/.cpp`、`preview_decoder.h/.cpp`
  - `render/`：`typography_lru_cache.h`、`fold_projection_map.h/.cpp`、`code_display_canvas.h/.cpp`（含单指触摸 VSync 惯性缓停 + 滚轮急停）
  - `parser/`：`syntax_types.h`、`tree_sitter_engine.h/.cpp`（完整支持 11 语言 + TSX：`GDScript`、`C#`、`JSON`、`JSON5`、`C`、`C++`、`Java`、`Python`、`Rust`、`JavaScript`、`TypeScript`/`TSX`）
  - `search_nav/`：`in_file_search.h/.cpp`、`project_text_search.h/.cpp`、`nav_history.h/.cpp`
  - `index/` & `semantic/`：`sqlite_index_store.h/.cpp`、`semantic_types.h/.cpp`、`gdscript_semantic_adapter.h/.cpp`、`csharp_semantic_adapter.h/.cpp`、`compile_commands_db.h/.cpp`、`cpp_semantic_adapter.h/.cpp`、`java_semantic_adapter.h/.cpp`、`python_semantic_adapter.h/.cpp`、`rust_semantic_adapter.h/.cpp`、`jsts_semantic_adapter.h/.cpp`、`semantic_service.h/.cpp`
- **预编译静态库与动态库（`prebuilt/`，已入 `.gitignore`）**：
  - 双端 Tree-sitter：`libcr_treesitter_m3.a`、`libcr_treesitter_m5.a`、`libcr_treesitter_m6.a`、`libcr_treesitter_m7.a`
  - 双端 SQLite：`libcr_sqlite3.a`
  - OHOS `arm64-v8a` 重型引擎：`prebuilt/arm64-v8a/poc05_libclang/lib/libclang.so`（同步至 `entry/libs/arm64-v8a/libclang.so`）+ 237 个内置头文件（同步至 `entry/src/main/resources/rawfile/clang_resource/include/`）、`prebuilt/arm64-v8a/poc06_rust/lib/libcodereader_rust_ffi.a`（静态链接入 `libcodereader.so`）
- **ArkTS UI 层（`entry/src/main/ets/`）**：
  - 状态与桥接：`WorkspaceModels.ets`、`NativeFacade.ets`、`WorkspaceStore.ets`（40 个零拷贝细粒度 `AppStorage` 键 + 启动时解压 `clang_resource` rawfile）、`ThemeTokens.ets`
  - 页面与全量组件：`WorkspacePage.ets`、`WelcomeAndSandboxView.ets`、`OpenSourceLicensesView.ets`（离线静态只读开源许可全文页）、`FileTreePanel.ets`、`TabBarView.ets`、`CodeViewportContainer.ets`、`InFileSearchBar.ets`、`GotoLineDialog.ets`、`OutlinePanel.ets`、`ProjectSearchPanel.ets`、`SymbolSearchPanel.ets`、`ReferencesPanel.ets`、`CandidatePickerModal.ets`
