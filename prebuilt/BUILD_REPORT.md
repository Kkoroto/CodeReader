# CodeReader 交叉编译交付报告（POC-05 & POC-06）

日期：2026-12-24（本机时间）  
工作目录：`D:\dsh\协助编译`  
构建根目录：`D:\cb`（短 ASCII 路径，NVMe SSD）

## 1. 结论

- **POC-05（裁剪版 OHOS arm64 `libclang.so`）**：已完成并 strip，**47.62 MiB**，ELF64 AArch64，SONAME 严格为 `libclang.so`，NEEDED 仅 `libz.so` / `libc++_shared.so` / `libc.so`，无 glibc/libstdc++ 依赖；已打包 13 个 clang-c 头文件与 237 个 clang resource headers。
- **POC-06（Rust oxc FFI 静态库）**：已完成 `libcodereader_rust_ffi.a`，**41.79 MiB**，1072 个归档对象全部 AArch64；导出 `cr_oxc_verify_ts_module`、`cr_oxc_ffi_abi_version`；Host 端 5/5 单元测试通过，并用 OHOS NDK 运行库完成最终链接测试（生成 15.5 MiB AArch64 可执行文件，NEEDED 仅 `libc.so`）。
- **astral-sh/ty 评估**：核心 crate `ty_python_semantic 0.0.25`（Astral Ruff/ty 语义引擎，MIT）在 `default-features=false`、无自定义分配器、无 CLI/server 依赖下**成功交叉编译**为 `aarch64-unknown-linux-ohos` 静态库（**128.68 MiB**，844 个 AArch64 对象），最终链接通过、无未解析符号缺口、NEEDED 仅 `libc.so`。因体积较大且仅接入 marker 入口，未放入交付 zip，建议主项目按需裁剪或保留 PEP 484 静态绑定兜底。
- **本地等价验收**：使用交接包自带的 `verify_handoff_artifacts.sh`（仅替换本机 NDK 路径）对 **zip 解压后的目录** 和 **工作目录解压副本** 各跑一遍，**全部 [PASS]**（exit 0）。

## 2. 网络测速与镜像决策（无需等待科学上网）

| 目标 | 结果 |
|---|---|
| GitHub 直连（LLVM release asset） | 超时/不可用（TCP 302 后数据连接超时） |
| 本机 Clash `127.0.0.1:7897` | 端口在听但 TLS handshake 失败/超时；系统代理关闭，不可用 |
| `static.rust-lang.org` 直连 | ~12–18 KB/s，太慢 |
| **Gitee `mirrors/llvm-project` 归档** | **~4.24 MB/s**，217,422,846 bytes 用时 51.3 s，SHA-256 `59abea1c22e64933fad4de1671a61cdb934098793c7a31b333ff58dc41bff36c` |
| **TUNA rustup 镜像** | ~0.6–1.3 MB/s，安装 Rust 1.100.1 + `aarch64-unknown-linux-ohos` target |
| **TUNA MSYS2 UCRT64 镜像** | ~0.8–3.9 MB/s，安装 GCC 16.2.0、Clang 23.1.8、LLD 23.1.8 |
| **USTC crates.io sparse 镜像** | oxc 依赖 131 个 crate / 31.5 MB，1m52s 拉完；ty 依赖 21s 拉完 |

**结论：所有大文件都能通过国内镜像获得，本次任务未使用代理即全部完成。**

## 3. 环境配置摘要

- 主机：Windows 11 Pro 10.0.26200 x64，AMD Ryzen 5 5600（6C/12T），15.9 GB RAM，D: NVMe SSD。
- HarmonyOS/OpenHarmony SDK：`D:\OpenHarmonySDK\20\native`，API 20，版本 6.0.0.47（交接规范允许 API 20~26 NDK）；提供 musl sysroot、libc++ headers、`libc++_shared.so`、llvm-ar/ranlib/strip/readelf/nm 15.0.4。
- CMake 3.28.2 / Ninja 1.12.0（OpenHarmony SDK 自带）。
- Host TableGen：MSYS2 UCRT64 **GCC 16.2.0**（`D:\cb\tools\ucrt64`）成功构建 `llvm-tblgen.exe`、`clang-tblgen.exe`、`llvm-min-tblgen.exe`。
- OHOS 交叉编译器：MSYS2 UCRT64 **Clang 23.1.8 + ld.lld 23.1.8**，自定义 toolchain `D:\cb\tools\ohos-clang23.toolchain.cmake`，目标 `aarch64-linux-ohos`，使用 OHOS NDK API20 sysroot、libc++ headers、libc++_shared、crtbegin/crtend/builtins。
  - **说明**：先用 OHOS NDK 自带 Clang 15.0.4 编译 LLVM 19.1.7 时，编译器前端在 `Legalizer.cpp`（-Os/-Oz）、`AArch64FalkorHWPFFix.cpp`（-Oz）、`MachineOperand.cpp`（-O2）上多次 `0xC0000005` 崩溃；改用同一 OHOS target + NDK sysroot/libc++ 的 Clang 23.1.8 后 2331/2331 步全部通过。
- Rust：rustc/cargo **1.100.1**，host `x86_64-pc-windows-gnu`，target `aarch64-unknown-linux-ohos`。
  - 为让 Rust GNU host 工具/测试在本机 Windows 11 上运行，做了本机环境修复：将 Rust toolchain `libsynchronization.a` 的导入 DLL 名从 `KERNEL32.dll` 改为 `KernelBase.dll`（原文件备份 `.orig_backup`，因本机 kernel32 不再导出 `WaitOnAddress/WakeByAddress*`）；host 链接器设为 `rust-lld`；在 `.cargo\bin` 放置了处理 rustc `dlltool --temp-prefix` 冒号问题的包装器。

## 4. 产物与校验值

交付物位于 `D:\dsh\协助编译`：

- `codereader-ohos-arm64-prebuilt.zip`：30,970,987 bytes（29.54 MiB），SHA-256 `149bf3e0c4738d03e55b8f5de28c75b7689f37e7b9958f9d709b4515acf05158`，含 256 个文件，顶层目录 `arm64-v8a/`（zip 完整性 `testzip=None`）。
- `arm64-v8a/`：与 zip 内容一致的已解压目录。

| 产物（相对 `arm64-v8a/`） | 大小 | SHA-256 |
|---|---:|---|
| `poc05_libclang/lib/libclang.so` | 49,932,832 bytes（47.62 MiB） | `bff627ba864ae38301dba3d7a6e2c51f438169f2d4b4f58987cb2c6d7a89b043` |
| `poc05_libclang/lib/libc++_shared.so` | 1,262,248 bytes | `b0455e6756bc102afa17b6bbfc934d941bbfb7db4d7d5e74ef453fb770274230` |
| `poc06_rust/lib/libcodereader_rust_ffi.a` | 43,818,244 bytes（41.79 MiB） | `16cadcc84b63dcd86028b36bd68faf1c26c2a0d5354e270f27b0a7fbc495aa1d` |
| `poc06_rust/include/codereader_rust_ffi.h` | 4,037 bytes | `132a541d1f3f53ae05eaf39c18516ec9537292501387b7cbb55c032346618e85` |

目录契约：`MANIFEST.json`、`SHA256SUMS.txt`、`poc05_libclang/{lib,include/clang-c,resource_include}`、`poc06_rust/{lib,include}` 均按要求生成（`SHA256SUMS.txt` 使用 LF 换行，列出三个 `.so/.a`）。

## 5. POC-05 关键参数

- 上游：`llvm/llvm-project` tag `llvmorg-19.1.7`，commit `cd708029e0b2869e80abe31ddb175f7c35361f90`（annotated tag `f34bba6980332ba9447397fc8bd8a0951b224747`）。
- 源码归档：Gitee 镜像，217,422,846 bytes；解压 146,337 个普通文件 / 1,575.9 MB（Windows bsdtar 对纯测试符号链接报 51 条 warning，不影响构建）。
- 交叉配置：最终构建类型 **MinSizeRel**（`-Os -DNDEBUG`）、`CMAKE_PLATFORM_NO_VERSIONED_SONAME=ON`、`LLVM_PARALLEL_LINK_JOBS=1`、`LLVM_ENABLE_PROJECTS=clang`、`LLVM_TARGETS_TO_BUILD=AArch64`、`LLVM_DEFAULT_TARGET_TRIPLE=aarch64-linux-ohos`、`LLVM_ENABLE_ZLIB=ON`、ZSTD/LIBXML2/BACKTRACES/TERMINFO OFF、`CLANG_ENABLE_STATIC_ANALYZER=OFF`、`CLANG_ENABLE_ARCMT=OFF`、`CLANG_BUILD_TOOLS=OFF`、`LIBCLANG_BUILD_STATIC=OFF`、tests/examples/benchmarks/docs OFF。
- 构建命令：`ninja -C D:\cb\build\ohos-arm64-clang23 -j 10 libclang clang-resource-headers`，实际链接命令含 `-Wl,-soname,libclang.so -o lib\libclang.so`；耗时约 18.4 分钟，2331/2331 步成功。
- strip：`llvm-strip --strip-unneeded`，69,065,240 → 49,932,832 bytes。
- ELF 自检：ELF64 / DYN / AArch64；SONAME `[libclang.so]`；NEEDED `[libz.so] [libc++_shared.so] [libc.so]`；导出 412 个 `clang_*` C API 动态符号（711 条 dynsym）。
- 头文件：`clang-c` 13 个头（Index.h、CXString.h、Platform.h 等）；`resource_include` 237 个文件（stddef.h/stdint.h/stdarg.h/stdbool.h 等齐全）。

## 6. POC-06 关键参数

- 依赖：`oxc_allocator/oxc_ast/oxc_parser/oxc_semantic/oxc_span/oxc_ast_macros 0.164.0`、`oxc_resolver 11.25.1`、`serde_json 1.0.157`、`serde 1.0.230`；无全局分配器覆盖（无 jemalloc/mimalloc）。
- FFI：`cr_oxc_verify_ts_module(const char*, const char*, char*, size_t) -> int32_t`，`cr_oxc_ffi_abi_version() -> uint32_t`；返回码 0 / -1 参数 / -2 缓冲不足 / -3 致命解析错误（仍写 JSON）/ -4 内部 panic；JSON 包含 AST 统计、符号/作用域/引用计数、符号明细（上限 512）、解析诊断、`oxc_resolver` 自解析与 import 路径解析结果。
- 构建：`cargo build --release --target aarch64-unknown-linux-ohos`（opt-level=3、debug=false、relocation-model=pic），全量 1m14s。
- 验证：Host `cargo test --release` 5/5 通过（TS 符号与引用、致命/非致命诊断、磁盘 import 解析、C ABI 缓冲往返）；OHOS 最终链接 C harness 成功，生成 16,297,792 bytes AArch64 PIE，NEEDED 仅 `libc.so`。

## 7. astral-sh/ty 评估详情

- 识别说明：crates.io 上名为 `ty` 0.2.1 的是无关旧 crate；Astral 的 ty 语义核心为 `ty_python_semantic` 等 `0.0.25` 系列（属于 Astral Ruff/ty 仓库、MIT）。
- 探针工程：`D:\cb\src\ty_ohos_probe`，`ty_python_semantic = { version = "=0.0.25", default-features = false }`，依赖树 462 行，无 mimalloc/jemalloc/openssl/ring/clap/tower/LSP/server，属于纯 Rust 核心。
- 结果：`cargo build --release --target aarch64-unknown-linux-ohos` 成功（3m30s）；`libty_ohos_probe.a` 134,931,476 bytes（128.68 MiB），SHA-256 `f95f05d3272900964d46cfb3e3db5a25bcff37ff73c66e46cea818b799fa976c`，844 个对象全部 AArch64；含 `ty_probe_abi_marker`、`ty_probe_lint_registry_marker`（后者实际引用 `ty_python_semantic::default_lint_registry()`，拉入真实 ty/ruff 代码）。
- 最终链接测试：成功，生成 56,996,032 bytes AArch64 可执行文件，NEEDED 仅 `libc.so`；lld 未报未解析符号（缺口 0）。
- 结论：核心语义 crate 在当前 OHOS musl/arm64 工具链下**无上游系统依赖阻碍**；但静态库体积约 128.7 MiB，且本探针只验证了编译/链接可行性、尚未封装完整 ty FFI API，主项目可据体积与工期选择裁剪/LTO 或继续使用 Python PEP 484 静态绑定器兜底。

## 8. 交接下一步（主开发容器）

1. 将 `codereader-ohos-arm64-prebuilt.zip` 放到主容器工作区 `/vol2/1000/code/Antigravity/CodeReader/prebuilt/` 并解压出 `arm64-v8a/`。
2. 运行：`bash /vol2/1000/code/Antigravity/CodeReader/poc/handoff/verify_handoff_artifacts.sh`。
3. 之后在 API 26 真机进行 HAP 链接与 POC-05/POC-06 实机内存压测（本机已完成静态 ELF/链接验证，无法替代真机运行）。