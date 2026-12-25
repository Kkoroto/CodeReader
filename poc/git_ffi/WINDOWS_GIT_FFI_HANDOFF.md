# Windows 桌面 AI Agent 交叉编译交接规范（POC-07：`gitoxide` Git FFI）

- **主开发环境（接收方）**：飞牛 fnOS `code-server` 容器（2 核 CPU，持久路径 `/vol2/1000/code/Antigravity/CodeReader`）
- **辅助编译主机（执行方）**：Windows 11 Pro (`10.0.26200` x64)、**AMD Ryzen 5 5600（6 核 12 线程）+ 16 GB RAM（15.9 GB）**、`D:` NVMe SSD
- **已验证本地工具链（复用 POC-05/06 现成环境）**：
  - HarmonyOS / OpenHarmony NDK：`D:\OpenHarmonySDK\20\native`（API 20，`6.0.0.47`，含 musl sysroot 与 `llvm-ar/strip/readelf/nm` 15.0.4）
  - Rust：**`1.100.1`**（host `x86_64-pc-windows-gnu`，已安装 target `aarch64-unknown-linux-ohos`，且已包含本机 `KernelBase.dll` / `rust-lld` / `dlltool` 修复）
  - 构建短路径根目录：`D:\cb`（产物输出：`D:\dsh\协助编译\poc07_out`）
  - 国内镜像：**USTC crates.io sparse 索引**（`https://mirrors.ustc.edu.cn/crates.io-index/`）+ TUNA rustup 镜像；**无需科学上网/代理**（本机 `127.0.0.1:7897` Clash 不可用且不需要）。
- **目标产物**：`libcodereader_git_ffi.so`（`aarch64-unknown-linux-ohos` / HarmonyOS `arm64-v8a` musl `cdylib`，**无版本后缀 SONAME** `[libcodereader_git_ffi.so]`）。

---

## 1. 架构决策：为什么 POC-07 必须是 `cdylib`（`.so`）而非 `staticlib`（`.a`）

- **POC-06（`oxc` JS/TS 引擎）** 已经以静态库 `libcodereader_rust_ffi.a`（`staticlib`）形式链接进应用主原生库。
- 每一个独立编译的 Rust `staticlib` 都会把 Rust 标准库（`std` / `core` / `alloc` / panic runtime、`rust_eh_personality`、`__rust_alloc` 等全局符号）打包进 `.a`。
- 若将第二个独立的 Rust crate（`codereader_git_ffi`）也编译为 `staticlib` 并同时链接进同一个 `.so`，`ld.lld` 会直接触发 **Rust `std` 符号重复定义冲突**（duplicate symbol errors）；而把 `gix` 强行并入 `oxc` workspace 又会拖慢迭代与破坏模块边界。
- 因此 POC-07 采用独立 **`cdylib`（`libcodereader_git_ffi.so`）**：
  - 符号完全隔离，与 POC-06 `libcodereader_rust_ffi.a` 零符号冲突；
  - 仅通过 `include/codereader_git_ffi.h` 的纯 C ABI 暴露 11 个 `cr_git_*` 符号；
  - 直接放入 `entry/libs/arm64-v8a/libcodereader_git_ffi.so`，由 HarmonyOS 原生层或 N-API 直接动态链接 / `dlopen` 加载。

---

## 2. 锁定 C ABI 不变量（严禁破坏！）

`poc/git_ffi/include/codereader_git_ffi.h` 是主工程 C++ / ArkTS 集成的唯一契约，**100% 锁定不可更改**：

1. **ABI 版本**：`CR_GIT_FFI_ABI_VERSION == 1U`
2. **全部 11 个导出 C ABI 函数签名**（严禁改名、增删参数或改变返回类型）：
   - `cr_git_ffi_abi_version(void) -> uint32_t`
   - `cr_git_free_string(char *ptr) -> void`
   - `cr_git_inspect_repo(const char *root_path) -> char *`
   - `cr_git_list_commits(const char *root_path, const char *ref_or_oid, const char *rel_file_path_or_null, uint32_t skip, uint32_t limit) -> char *`
   - `cr_git_get_commit_detail(const char *root_path, const char *commit_oid) -> char *`
   - `cr_git_diff_commit_file(const char *root_path, const char *commit_oid, const char *rel_path, uint32_t context_lines) -> char *`
   - `cr_git_diff_refs(const char *root_path, const char *base_ref_or_oid, const char *target_ref_or_oid, const char *rel_path_or_null, uint32_t context_lines) -> char *`
   - `cr_git_working_tree_status(const char *root_path, uint32_t max_entries) -> char *`
   - `cr_git_diff_working_file(const char *root_path, const char *rel_path, uint32_t context_lines) -> char *`
   - `cr_git_read_blob_at_commit(const char *root_path, const char *commit_oid, const char *rel_path, uint64_t max_bytes) -> char *`
   - `cr_git_blame_file(const char *root_path, const char *rev_or_null, const char *rel_path, uint32_t max_commits) -> char *`
3. **内存与只读契约**：
   - 所有返回 `char *` 的函数均在 Rust 堆分配 NUL 结尾 UTF-8 JSON，调用方通过 `cr_git_free_string(ptr)` 释放；
   - 所有操作严格**物理只读**（严禁创建/修改/加锁/删除 `root_path` 或 `.git` 下任何文件）。
4. **允许的适配范围**：
   - 若 crates.io 解析到的 `gix` 次版本导致 `cargo test` 编译出现细微内部 API 差异，桌面 AI Agent **仅允许调整 `src/*.rs` 内部实现**，必须保证 `include/codereader_git_ffi.h`、全部 11 个函数签名、返回 JSON 字段结构与行为 100% 不变。

---

## 3. 严格许可与依赖红线

构建与验收必须满足以下全部红线，任意一条不通过即判失败：

| 检查项 | 红线标准 |
|---|---|
| 开源许可 | **0 GPL / AGPL** crate（仅 `gitoxide` `gix` MIT/Apache-2.0 生态；严禁引入 `git2` / `libgit2` 等） |
| 网络与加密库 | **0 OpenSSL / 网络特性**（`gix` `default-features = false`，禁用所有 HTTP/SSH/network client，严禁链接 `libssl.so` / `libcrypto.so`） |
| ELF 架构 | `ELF64` / `DYN (Shared object)` / `Machine: AArch64` |
| SONAME 铁律 | 严格无版本后缀 **`[libcodereader_git_ffi.so]`**（`llvm-readelf -d` 验证，禁止 `.so.1` 等后缀） |
| 动态依赖 (`NEEDED`) | **0 `glibc` / `libstdc++` / `libssl` / `libcrypto`**（禁止 `libc.so.6`、`ld-linux*`、`libstdc++.so*`，仅允许 OHOS musl 运行库如 `libc.so`） |
| 产物大小 | strip 后（`llvm-strip --strip-unneeded`）体积 **`< 25 MB`** |
| 导出符号 | `llvm-nm -D` 与 `llvm-readelf --dyn-syms` 均必须完整导出上述全部 **11 个 `cr_git_*` 符号** |

---

## 4. 一键构建与自检工作流（预计耗时 1~3 分钟）

将 `poc/git_ffi` 目录拷贝（或同步）到桌面工作路径（建议短 ASCII 路径，如 `D:\cb\src\git_ffi`），在 PowerShell 中进入 `poc/git_ffi` 目录执行：

```powershell
# 1. 一键构建（含：USTC 镜像配置 + Host cargo test + OHOS arm64 cdylib + strip + C ABI 交叉链接冒烟 + 打包 + 自检）
powershell -ExecutionPolicy Bypass -File .\scripts\build_ohos_arm64.ps1

# 如需显式指定 NDK 或输出目录：
powershell -ExecutionPolicy Bypass -File .\scripts\build_ohos_arm64.ps1 `
    -OhosNdk "D:\OpenHarmonySDK\20\native" `
    -OutDir "D:\dsh\协助编译\poc07_out"
```

单独运行产物自检脚本：

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\verify_git_ffi_artifacts.ps1 `
    -ArtifactDir "D:\dsh\协助编译\poc07_out\arm64-v8a" `
    -OhosNdk "D:\OpenHarmonySDK\20\native"
```

**预计耗时（R5-5600 6C/12T + USTC sparse 镜像）**：
- 拉取 crates.io 索引与 `gix` 依赖：~20–40 秒
- Step A（Host `cargo test` 验证真实 git 仓库 Tier 1/2/3 C ABI）：~20–40 秒
- Step B + C（OHOS `--release` 编译、strip、C ABI 交叉链接冒烟与打包）：~30–60 秒
- **总计约 1–3 分钟**。

---

## 5. 交付目录契约（Artifact Contract）

`build_ohos_arm64.ps1` 会在 `D:\dsh\协助编译\poc07_out\` 下产出：

- 压缩包：**`codereader-git-ffi-ohos-arm64.zip`**
- 解压目录结构：

```text
arm64-v8a/
├── MANIFEST.json
├── SHA256SUMS.txt
└── poc07_git_ffi/
    ├── lib/
    │   └── libcodereader_git_ffi.so
    └── include/
        └── codereader_git_ffi.h
```

---

## 6. 回传至主容器（fnOS）与一键验收

将 Windows 产出的 `codereader-git-ffi-ohos-arm64.zip` 传回主开发容器后，按以下路径落地并验证：

1. 解压/放置契约目录至预构建仓库：
   - `/vol2/1000/code/Antigravity/CodeReader/prebuilt/arm64-v8a/poc07_git_ffi/lib/libcodereader_git_ffi.so`
   - `/vol2/1000/code/Antigravity/CodeReader/prebuilt/arm64-v8a/poc07_git_ffi/include/codereader_git_ffi.h`
2. 同步共享库至 HarmonyOS 应用主模块原生库目录：
   - `/vol2/1000/code/Antigravity/CodeReader/entry/libs/arm64-v8a/libcodereader_git_ffi.so`
3. 在主容器执行一键验收脚本：
   ```bash
   bash /vol2/1000/code/Antigravity/CodeReader/poc/git_ffi/scripts/verify_git_ffi_artifacts.sh
   ```
   全部输出 `[PASS]` 且 exit code 为 `0` 即完成 POC-07 交付。

---

## 7. 可直接发送给 Windows 桌面 AI Agent 的提示词

```markdown
你运行在 Windows 11 Pro（AMD R5-5600 6C/12T，16 GB RAM）上，已安装：
- OHOS NDK: D:\OpenHarmonySDK\20\native
- Rust 1.100.1 + aarch64-unknown-linux-ohos（使用 USTC crates.io sparse 镜像，无需代理）

请进入 CodeReader POC-07 工程目录 `poc/git_ffi`，严格按 `WINDOWS_GIT_FFI_HANDOFF.md` 执行：
1. 执行 `powershell -ExecutionPolicy Bypass -File .\scripts\build_ohos_arm64.ps1`。
2. 保持 `include/codereader_git_ffi.h`、11 个 `cr_git_*` 导出签名与 JSON schema 100% 不变；仅当 `gix` crate 版本导致编译/单测出现内部 API 差异时，才允许微调 `src/*.rs` 内部实现，并确保 Host `cargo test` 全部通过。
3. 确认满足全部红线：cdylib `libcodereader_git_ffi.so`（非 staticlib）、ELF64 AArch64、SONAME 严格 `[libcodereader_git_ffi.so]`、NEEDED 无 glibc/libstdc++/libssl/libcrypto、strip 后 `< 25 MB`、11 个 `cr_git_*` 动态符号完整导出、OHOS C ABI 交叉链接冒烟测试通过。
4. 将 `D:\dsh\协助编译\poc07_out\codereader-git-ffi-ohos-arm64.zip` 交付回主容器。
```
