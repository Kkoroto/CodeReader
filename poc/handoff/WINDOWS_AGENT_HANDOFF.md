# Windows 高性能主机 AI Agent 交叉编译工作交接规范（POC-05 & POC-06）

- **主开发环境（接收方）**：飞牛 fnOS `code-server` 容器（2 核 CPU，持久路径 `/vol2/1000/code/Antigravity/CodeReader`）
- **辅助编译主机（执行方）**：Windows 10/11 主机（**AMD Ryzen 5 5600 6核12线程 + 16 GB 内存**）
- **目标产物架构**：HarmonyOS API 26 (`26.0.0` / `26.0.1`) 纯 **`arm64-v8a`**（三元组 `aarch64-linux-ohos` / Rust `aarch64-unknown-linux-ohos`，基于 **musl libc**）

---

## 1. 为什么要做跨机编译交接

主开发容器仅有 **2 核 CPU（`-j2`）** 且海外大仓库单线程下载受限：
- **P0 核心纯 C/C++ 组件（`tree-sitter`、`minizip-ng`、`sqlite3`、`OH_Drawing` 画布）** 体积小、编译快，**已在主容器内 100% 完成交叉编译与构建**，无需外部主机介入。
- **P1/P2 C/C++ 语义引擎（`POC-05`：裁剪版 `libclang.so`）** 与 **P2/P3 Rust 语义引擎（`POC-06`：`oxc` JS/TS 引擎 & `astral-sh/ty` Python 引擎）** 源码体量大、模板密集，交由 **R5-5600（12 线程并发 `-j10`）** 编译可将耗时从 10+ 小时压缩至 **20~35 分钟**。

---

## 2. R5-5600 + 16 GB 内存防爆内存（OOM）红线参数

Windows 主机上的 AI Agent 在执行构建时**必须严格遵守以下并发限制**（16 GB 物理内存下若并行链接 LLVM 必触发 OOM 崩溃）：

1. **推荐执行环境与磁盘 I/O 铁律（决定 30 分钟完成还是卡 3 小时！）**：
   - **路线 1（WSL2 Ubuntu 22.04/24.04）**：源码与构建目录**必须放在 WSL2 原生 Linux `ext4` 文件系统内（如 `~/codereader_build/`）**，**严禁放在 `/mnt/c/...` 或 `/mnt/d/...` 跨系统挂载盘下**（WSL2 跨 9P 协议编译数千小文件会慢 5~8 倍！）；同时确认 `%USERPROFILE%\.wslconfig` 内存分配 `memory=12GB`、`swap=8GB`。
   - **路线 2（Windows 原生 PowerShell）**：直接使用 Windows 版 HarmonyOS Command Line Tools 内置的 `cmake.exe` + `ninja.exe` + `clang++.exe` 在本地 NTFS SSD（如 `C:\cb\`，保持短路径防 Windows `MAX_PATH 260` 字符限制！）下编译，I/O 同样极快。
2. **编译并发度**：`-j 10`（保留 2 个逻辑线程给系统，避免整机假死）。
3. **链接并发度**：**必须强制设置 `-DLLVM_PARALLEL_LINK_JOBS=1`**，且使用 **`-DCMAKE_BUILD_TYPE=MinSizeRel`**（或 `Release` 搭配 `-g0`，严禁开启 `Debug` 或 `RelWithDebInfo`，否则单次链接消耗 >12 GB 内存）。
4. **仅构建最小 Target**：**严禁执行全量 `ninja all`**！只允许执行 `ninja libclang clang-resource-headers`。

---

## 3. 交付产物标准目录契约（Artifact Contract）

Windows Agent 完成编译后，必须按以下精确目录结构打包为一个压缩包 **`codereader-ohos-arm64-prebuilt.zip`**（或 `.tar.gz`）：

```text
arm64-v8a/
├── MANIFEST.json                        # 记录上游 Git Commit、SDK 版本、编译参数、体积
├── SHA256SUMS.txt                       # 所有 .so / .a 文件的 SHA-256 校验值
├── poc05_libclang/
│   ├── lib/
│   │   ├── libclang.so                  # 已 strip、SONAME 必须为 "libclang.so"（不能带 .19/.20 版本后缀，因鸿蒙包管理仅打包无版本后缀 .so！）
│   │   └── libc++_shared.so             # 构建时使用的同源 OHOS NDK libc++_shared.so
│   ├── include/
│   │   └── clang-c/                     # C 接口头文件（Index.h, CXString.h, Platform.h 等）
│   └── resource_include/                # Clang 内置基础头（stddef.h, stdint.h, stdarg.h, stdbool.h 等）
└── poc06_rust/
    ├── lib/
    │   └── libcodereader_rust_ffi.a     # 静态库（或 .so），导出纯 C ABI 函数供 NDK C++ 链接
    └── include/
        └── codereader_rust_ffi.h        # 纯 C ABI 头文件（extern "C"）
```

> **鸿蒙 `.so` 命名死命令（极易踩坑！）**：
> HarmonyOS HAP 打包与 `dlopen` 加载机制**不支持带数字后缀的 Linux 版本软链（如 `libclang.so.19.1`）**！在 CMake 构建 `libclang` 时必须设置 `-DCMAKE_PLATFORM_NO_VERSIONED_SONAME=ON`（或用 `patchelf --set-soname libclang.so libclang.so` 修正），确保 `readelf -d libclang.so | grep SONAME` 输出严格为 `[libclang.so]`！

---

## 4. 各任务精确构建配方

### 任务 A（POC-05）：交叉编译 HarmonyOS `arm64-v8a` 裁剪版 `libclang.so`

1. **前置工具**：下载 HarmonyOS Command Line Tools（API 20~26 均可，取其中的 `sdk/default/openharmony/native` 作为 `OHOS_NDK`），以及 `cmake >= 3.24`、`ninja`、`python3`。
2. **拉取源码**（浅克隆指定稳定版如 `llvmorg-19.1.7` 或 `llvmorg-20.1.0`，仅拉 1 层历史避免几 GB 下载）：
   ```bash
   git clone --depth 1 --branch llvmorg-19.1.7 https://github.com/llvm/llvm-project.git
   ```
3. **两步法或自动 Host TableGen 配置**（交叉编译必须先能运行宿主机 `llvm-tblgen` 和 `clang-tblgen`）：
   - 先用宿主机编译器极速编译 `llvm-tblgen` 与 `clang-tblgen`：
     ```bash
     cmake -G Ninja -S llvm-project/llvm -B build-host-tblgen \
       -DCMAKE_BUILD_TYPE=Release \
       -DLLVM_ENABLE_PROJECTS="clang" \
       -DLLVM_TARGETS_TO_BUILD="AArch64"
     ninja -C build-host-tblgen -j 10 llvm-tblgen clang-tblgen
     ```
   - 再使用 OHOS NDK Toolchain 交叉编译 `arm64-v8a` `libclang.so`：
     ```bash
     cmake -G Ninja -S llvm-project/llvm -B build-ohos-arm64 \
       -DCMAKE_TOOLCHAIN_FILE="$OHOS_NDK/build/cmake/ohos.toolchain.cmake" \
       -DOHOS_ARCH=arm64-v8a \
       -DOHOS_STL=c++_shared \
       -DCMAKE_BUILD_TYPE=MinSizeRel \
       -DCMAKE_PLATFORM_NO_VERSIONED_SONAME=ON \
       -DLLVM_TABLEGEN="$(realpath build-host-tblgen/bin/llvm-tblgen)" \
       -DCLANG_TABLEGEN="$(realpath build-host-tblgen/bin/clang-tblgen)" \
       -DLLVM_ENABLE_PROJECTS="clang" \
       -DLLVM_TARGETS_TO_BUILD="AArch64" \
       -DLLVM_DEFAULT_TARGET_TRIPLE="aarch64-linux-ohos" \
       -DLLVM_PARALLEL_LINK_JOBS=1 \
       -DLLVM_INCLUDE_TESTS=OFF \
       -DLLVM_INCLUDE_EXAMPLES=OFF \
       -DLLVM_INCLUDE_BENCHMARKS=OFF \
       -DLLVM_INCLUDE_DOCS=OFF \
       -DLLVM_ENABLE_BACKTRACES=OFF \
       -DLLVM_ENABLE_TERMINFO=OFF \
       -DLLVM_ENABLE_LIBXML2=OFF \
       -DLLVM_ENABLE_ZSTD=OFF \
       -DLLVM_ENABLE_ZLIB=ON \
       -DCLANG_ENABLE_STATIC_ANALYZER=OFF \
       -DCLANG_ENABLE_ARCMT=OFF \
       -DCLANG_BUILD_TOOLS=OFF \
       -DLIBCLANG_BUILD_STATIC=OFF

     ninja -C build-ohos-arm64 -j 10 libclang clang-resource-headers
     "$OHOS_NDK/llvm/bin/llvm-strip" --strip-unneeded build-ohos-arm64/lib/libclang.so
     ```
4. **Windows Agent 自检通过标准**：
   - `llvm-readelf -h libclang.so`：`Machine: AArch64`；
   - `llvm-readelf -d libclang.so`：`SONAME: [libclang.so]`，且 `NEEDED` 列表仅包含 `libc++_shared.so`、`libz.so`、`libm.so`、`libdl.so`、`libc.so`（无任何宿主机 glibc 或 `libstdc++` 依赖）；
   - `libclang.so` strip 后体积 `< 80 MB`。

---

### 任务 B（POC-06）：交叉编译 Rust `aarch64-unknown-linux-ohos` 静态库（`oxc` + 可选 `ty`）

1. **安装 Rust Target**：
   ```bash
   rustup target add aarch64-unknown-linux-ohos
   ```
2. **配置 `.cargo/config.toml` 绑定 OHOS NDK Linker**：
   创建一个包装脚本 `aarch64-ohos-clang`（Windows 下为 `.cmd`）：
   ```sh
   #!/usr/bin/env sh
   exec "$OHOS_NDK/llvm/bin/clang" --target=aarch64-linux-ohos --sysroot="$OHOS_NDK/sysroot" -D__MUSL__ "$@"
   ```
   在 `.cargo/config.toml` 中指定：
   ```toml
   [target.aarch64-unknown-linux-ohos]
   linker = "/path/to/aarch64-ohos-clang"
   ar = "/path/to/OHOS_NDK/llvm/bin/llvm-ar"
   rustflags = ["-C", "relocation-model=pic"]
   ```
3. **建立轻量 FFI Crate `codereader_rust_ffi`（`crate-type = ["staticlib"]`）**：
   - 集成 `oxc_allocator`、`oxc_parser`、`oxc_semantic`、`oxc_span`、`oxc_resolver`（MIT 协议，**禁用 `jemalloc`/`mimalloc` 默认全局分配器特性**，防止与 OHOS musl malloc 冲突！）。
   - 导出最小验证 C ABI 接口：
     - `cr_oxc_verify_ts_module(const char* file_path, const char* source_utf8, char* out_json_buf, size_t buf_cap) -> int32_t`（解析 TS/JS AST + 词法作用域符号与引用计数 + `oxc_resolver` 路径解析结果）。
   - 尝试评估 `astral-sh/ty`：检查 `ty` 核心 crate 是否可在禁用自定义 allocator 与 CLI 依赖下通过 `cargo build --target aarch64-unknown-linux-ohos --release` 编译，并记录静态库体积与符号缺失情况写入 `MANIFEST.json`（若 `ty` 存在上游 musl/系统依赖阻碍，如实记录以便主项目直接启用 Python PEP 484 静态绑定器兜底，严禁强行魔改第三方协议代码）。

---

## 5. 可直接复制给 Windows 主机 AI Agent 的任务提示词

```markdown
你现在运行在一台 Windows 主机（AMD R5-5600 6核12线程，16GB 内存）上，负责为 HarmonyOS API 26 (`arm64-v8a`, `aarch64-linux-ohos`, musl libc) 应用 CodeReader 执行重型原生依赖交叉编译。

请严格阅读并执行交接规范文档 `WINDOWS_AGENT_HANDOFF.md` 中的全部要求：
1. 硬性资源红线：编译并发 `-j 10`，链接并发必须限制 `LLVM_PARALLEL_LINK_JOBS=1`，构建类型 `MinSizeRel`（严禁开启 Debug 符号防 16GB 内存 OOM）。
2. 执行任务 A（POC-05）：使用 HarmonyOS NDK 交叉编译裁剪版单目标（AArch64）`libclang.so`（关闭 Static Analyzer / ARCMT / 测试与多余工具），确保 strip 后 `SONAME` 严格为 `libclang.so`（无版本号后缀），并打包 `clang-c` 头文件与 `clang-resource-headers` 内置标准头文件。
3. 执行任务 B（POC-06）：使用 Rust `aarch64-unknown-linux-ohos` target + OHOS NDK clang linker 编译 `codereader_rust_ffi` 静态库（封装 `oxc_parser` + `oxc_semantic` + `oxc_resolver`，禁用 jemalloc/mimalloc，导出 `codereader_rust_ffi.h` C ABI），并实测评估 `astral-sh/ty` 在 `aarch64-unknown-linux-ohos` 下的编译可行性与体积记录进报告。
4. 自检与打包：使用 `llvm-readelf` 核验所有产物的 ELF 架构（AArch64）、SONAME、动态依赖库清单，生成 `MANIFEST.json` 与 `SHA256SUMS.txt`，按规范第 3 节目录契约打包为 `codereader-ohos-arm64-prebuilt.zip`。
```

---

## 6. 产物回传与主容器一键验收流程

1. Windows Agent 产出 `codereader-ohos-arm64-prebuilt.zip` 后，将其放到本容器工作区的：
   `/vol2/1000/code/Antigravity/CodeReader/prebuilt/` 目录下并解压出 `arm64-v8a/`。
2. 在本容器中直接运行自动验收脚本：
   ```bash
   bash /vol2/1000/code/Antigravity/CodeReader/poc/handoff/verify_handoff_artifacts.sh
   ```
3. 脚本全部显示 `[PASS]` 后，主容器即可在 5 秒内将其直接链接进真机验证 HAP 执行 `POC-05` / `POC-06` 实机内存压测。
