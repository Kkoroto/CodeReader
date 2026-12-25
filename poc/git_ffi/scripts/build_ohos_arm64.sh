#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CRATE_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

OHOS_NDK="${OHOS_NDK:-}"
OUT_DIR="${OUT_DIR:-${CRATE_ROOT}/out/poc07_out}"
JOBS="${JOBS:-10}"
ZIP_NAME="${ZIP_NAME:-codereader-git-ffi-ohos-arm64.zip}"
SKIP_HOST_TESTS=0

usage() {
    cat <<'EOF'
Usage: build_ohos_arm64.sh [options]

Options:
  --ohos-ndk <path>    Path to OpenHarmony NDK native directory
  --out-dir <path>     Output staging root (default: poc/git_ffi/out/poc07_out)
  --jobs <n>           Cargo parallel jobs (default: 10)
  --zip-name <name>    Output zip filename (default: codereader-git-ffi-ohos-arm64.zip)
  --skip-host-tests    Skip Step A host `cargo test`
  -h, --help           Show this help
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --ohos-ndk) OHOS_NDK="$2"; shift 2 ;;
        --out-dir) OUT_DIR="$2"; shift 2 ;;
        --jobs) JOBS="$2"; shift 2 ;;
        --zip-name) ZIP_NAME="$2"; shift 2 ;;
        --skip-host-tests) SKIP_HOST_TESTS=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

resolve_ohos_ndk() {
    local candidates=()
    [ -n "${OHOS_NDK}" ] && candidates+=("${OHOS_NDK}")
    candidates+=(
        "/vol2/1000/code/Antigravity/harmonyos-tools/command-line-tools/sdk/default/openharmony/native"
        "/mnt/d/OpenHarmonySDK/20/native"
        "/mnt/c/OpenHarmonySDK/20/native"
    )
    local c
    for c in "${candidates[@]}"; do
        if [ -x "${c}/llvm/bin/clang" ] && [ -d "${c}/sysroot" ]; then
            (cd "${c}" && pwd)
            return 0
        fi
    done
    echo "[ERROR] Unable to locate OHOS NDK. Pass --ohos-ndk <path> or export OHOS_NDK." >&2
    return 1
}

OHOS_NDK="$(resolve_ohos_ndk)"
CLANG_BIN="${OHOS_NDK}/llvm/bin/clang"
LLVM_AR="${OHOS_NDK}/llvm/bin/llvm-ar"
LLVM_STRIP="${OHOS_NDK}/llvm/bin/llvm-strip"
LLVM_READELF="${OHOS_NDK}/llvm/bin/llvm-readelf"
SYSROOT="${OHOS_NDK}/sysroot"

for tool in "${CLANG_BIN}" "${LLVM_AR}" "${LLVM_STRIP}" "${LLVM_READELF}"; do
    if [ ! -x "${tool}" ]; then
        echo "[ERROR] Required OHOS NDK tool missing or not executable: ${tool}" >&2
        exit 1
    fi
done

if [ ! -f "${CRATE_ROOT}/Cargo.toml" ]; then
    echo "[ERROR] Cargo.toml not found under ${CRATE_ROOT}" >&2
    exit 1
fi
HEADER_SRC="${CRATE_ROOT}/include/codereader_git_ffi.h"
SMOKE_TEST_C="${CRATE_ROOT}/tests/c_abi_smoke_test.c"
if [ ! -f "${HEADER_SRC}" ] || [ ! -f "${SMOKE_TEST_C}" ]; then
    echo "[ERROR] Required header or smoke test missing under ${CRATE_ROOT}" >&2
    exit 1
fi

echo "=== CodeReader POC-07 OHOS arm64-v8a Build (Linux/WSL2) ==="
echo "CrateRoot : ${CRATE_ROOT}"
echo "OHOS_NDK  : ${OHOS_NDK}"
echo "OutDir    : ${OUT_DIR}"
echo "Jobs      : ${JOBS}"

# USTC sparse crates.io mirror
export CARGO_REGISTRIES_CRATES_IO_PROTOCOL=sparse
export CARGO_REGISTRIES_CRATES_IO_INDEX="sparse+https://mirrors.ustc.edu.cn/crates.io-index/"

RUSTC_VER="$(rustc --version)"
CARGO_VER="$(cargo --version)"
echo "Rustc     : ${RUSTC_VER}"
echo "Cargo     : ${CARGO_VER}"

if ! rustup target list --installed | grep -qx "aarch64-unknown-linux-ohos"; then
    echo "[INFO] Installing Rust target aarch64-unknown-linux-ohos..."
    rustup target add aarch64-unknown-linux-ohos
fi

START_EPOCH="$(date +%s)"

# Step A: Host unit & C ABI tests
HOST_TEST_STATUS="SKIPPED"
if [ "${SKIP_HOST_TESTS}" -eq 0 ]; then
    echo ""
    echo "--- Step A: Host cargo test (Tier 1/2/3 C ABI on real git repos) ---"
    (cd "${CRATE_ROOT}" && cargo test -j "${JOBS}")
    HOST_TEST_STATUS="PASS"
else
    echo ""
    echo "--- Step A: Host cargo test skipped (--skip-host-tests) ---"
fi

# Step B: Linker wrapper + OHOS arm64-v8a release cdylib build
WORK_DIR="$(mktemp -d)"
trap 'rm -rf "${WORK_DIR}"' EXIT

LINKER_WRAPPER="${WORK_DIR}/aarch64-ohos-gitffi-clang.sh"
cat > "${LINKER_WRAPPER}" <<EOF
#!/usr/bin/env bash
exec "${CLANG_BIN}" --target=aarch64-linux-ohos --sysroot="${SYSROOT}" -D__MUSL__ -fuse-ld=lld -Wl,-soname,libcodereader_git_ffi.so "\$@"
EOF
chmod +x "${LINKER_WRAPPER}"

export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_LINKER="${LINKER_WRAPPER}"
export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_AR="${LLVM_AR}"
export CC_aarch64_unknown_linux_ohos="${CLANG_BIN}"
export AR_aarch64_unknown_linux_ohos="${LLVM_AR}"
export CFLAGS_aarch64_unknown_linux_ohos="--target=aarch64-linux-ohos --sysroot=${SYSROOT} -D__MUSL__"
export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_RUSTFLAGS="-C relocation-model=pic"

echo ""
echo "--- Step B: Cross-compiling aarch64-unknown-linux-ohos release cdylib ---"
(cd "${CRATE_ROOT}" && cargo build --release --target aarch64-unknown-linux-ohos -j "${JOBS}")

CARGO_TARGET="${CARGO_TARGET_DIR:-${CRATE_ROOT}/target}"
BUILT_SO="${CARGO_TARGET}/aarch64-unknown-linux-ohos/release/libcodereader_git_ffi.so"
if [ ! -f "${BUILT_SO}" ]; then
    echo "[ERROR] Expected cdylib not found: ${BUILT_SO}" >&2
    exit 1
fi
BYTES_BEFORE_STRIP="$(stat -c%s "${BUILT_SO}")"

STAGE_ROOT="${OUT_DIR}/arm64-v8a"
POC_OUT="${STAGE_ROOT}/poc07_git_ffi"
LIB_OUT="${POC_OUT}/lib"
INC_OUT="${POC_OUT}/include"

rm -rf "${POC_OUT}"
mkdir -p "${LIB_OUT}" "${INC_OUT}"

STAGED_SO="${LIB_OUT}/libcodereader_git_ffi.so"
STAGED_HEADER="${INC_OUT}/codereader_git_ffi.h"
cp -f "${BUILT_SO}" "${STAGED_SO}"
cp -f "${HEADER_SRC}" "${STAGED_HEADER}"

echo "Stripping ${STAGED_SO} with llvm-strip --strip-unneeded..."
"${LLVM_STRIP}" --strip-unneeded "${STAGED_SO}"
BYTES_AFTER_STRIP="$(stat -c%s "${STAGED_SO}")"
echo "Size: ${BYTES_BEFORE_STRIP} -> ${BYTES_AFTER_STRIP} bytes"

# Step C: OHOS NDK C ABI cross-link smoke test
echo ""
echo "--- Step C: OHOS NDK C ABI cross-link smoke test (tests/c_abi_smoke_test.c) ---"
SMOKE_EXE="${WORK_DIR}/c_abi_smoke_test_ohos"
"${CLANG_BIN}" --target=aarch64-linux-ohos --sysroot="${SYSROOT}" -D__MUSL__ -fuse-ld=lld \
    -Wall -Wextra -Werror \
    -I "${INC_OUT}" \
    "${SMOKE_TEST_C}" \
    "${STAGED_SO}" \
    '-Wl,-rpath,$ORIGIN' \
    -o "${SMOKE_EXE}"

SMOKE_DYN="$("${LLVM_READELF}" -d "${SMOKE_EXE}")"
echo "${SMOKE_DYN}" | grep -q '\[libcodereader_git_ffi\.so\]' || {
    echo "[ERROR] Smoke test executable missing NEEDED [libcodereader_git_ffi.so]" >&2
    exit 1
}
if echo "${SMOKE_DYN}" | grep -Eq 'libstdc\+\+|ld-linux|libc\.so\.6|libssl|libcrypto'; then
    echo "[ERROR] Forbidden dependency detected in C ABI smoke test executable" >&2
    exit 1
fi
SMOKE_BYTES="$(stat -c%s "${SMOKE_EXE}")"
echo "[PASS] C ABI smoke test linked cleanly (${SMOKE_BYTES} bytes, NEEDED libcodereader_git_ffi.so)"

# Generate SHA256SUMS.txt (relative to arm64-v8a/)
(
    cd "${STAGE_ROOT}"
    sha256sum "poc07_git_ffi/lib/libcodereader_git_ffi.so" "poc07_git_ffi/include/codereader_git_ffi.h" > SHA256SUMS.txt
)

END_EPOCH="$(date +%s)"
ELAPSED_SEC=$((END_EPOCH - START_EPOCH))

SO_SHA256="$(sha256sum "${STAGED_SO}" | awk '{print $1}')"
HDR_SHA256="$(sha256sum "${STAGED_HEADER}" | awk '{print $1}')"
HDR_BYTES="$(stat -c%s "${STAGED_HEADER}")"
SONAME_VAL="$("${LLVM_READELF}" -d "${STAGED_SO}" | sed -n 's/.*Library soname: \[\([^]]*\)\].*/\1/p' | head -n1)"
NEEDED_JSON="$("${LLVM_READELF}" -d "${STAGED_SO}" | sed -n 's/.*Shared library: \[\([^]]*\)\].*/"\1"/p' | paste -sd, -)"
NOW_UTC="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
MIB_STR="$(awk "BEGIN {printf \"%.2f\", ${BYTES_AFTER_STRIP}/1048576}")"

cat > "${STAGE_ROOT}/MANIFEST.json" <<EOF
{
  "schema_version": 1,
  "generated_at_utc": "${NOW_UTC}",
  "project": "CodeReader HarmonyOS arm64-v8a cross-compiled prebuilt handoff (POC-07 gitoxide FFI)",
  "target": {
    "os": "HarmonyOS / OpenHarmony",
    "arch": "arm64-v8a",
    "triple": "aarch64-unknown-linux-ohos",
    "clang_triple": "aarch64-linux-ohos",
    "libc": "musl",
    "crate_type": "cdylib",
    "unversioned_soname": "libcodereader_git_ffi.so"
  },
  "host": {
    "os": "$(uname -srm)",
    "cpu_jobs": ${JOBS},
    "build_root": "${CRATE_ROOT}"
  },
  "toolchains": {
    "ohos_ndk": "${OHOS_NDK}",
    "rustc": "${RUSTC_VER}",
    "cargo": "${CARGO_VER}",
    "crates_mirror": "https://mirrors.ustc.edu.cn/crates.io-index/ (sparse)"
  },
  "poc07_git_ffi": {
    "status": "built_tested_and_link_verified",
    "engine": "gitoxide (gix) — MIT/Apache-2.0, pure-offline read-only, 0 GPL, 0 OpenSSL/network",
    "abi_version": 1,
    "exported_symbols": [
      "cr_git_ffi_abi_version",
      "cr_git_free_string",
      "cr_git_inspect_repo",
      "cr_git_list_commits",
      "cr_git_get_commit_detail",
      "cr_git_diff_commit_file",
      "cr_git_diff_refs",
      "cr_git_working_tree_status",
      "cr_git_diff_working_file",
      "cr_git_read_blob_at_commit",
      "cr_git_blame_file"
    ],
    "elapsed_seconds": ${ELAPSED_SEC},
    "host_cargo_test": "${HOST_TEST_STATUS}",
    "c_abi_link_smoke": {
      "source": "tests/c_abi_smoke_test.c",
      "result": "PASS",
      "bytes": ${SMOKE_BYTES}
    },
    "artifacts": {
      "libcodereader_git_ffi.so": {
        "path": "poc07_git_ffi/lib/libcodereader_git_ffi.so",
        "bytes_before_strip": ${BYTES_BEFORE_STRIP},
        "bytes": ${BYTES_AFTER_STRIP},
        "mib": ${MIB_STR},
        "sha256": "${SO_SHA256}",
        "soname": "${SONAME_VAL}",
        "needed": [${NEEDED_JSON}]
      },
      "codereader_git_ffi.h": {
        "path": "poc07_git_ffi/include/codereader_git_ffi.h",
        "bytes": ${HDR_BYTES},
        "sha256": "${HDR_SHA256}"
      }
    }
  },
  "delivery": {
    "artifact_contract_root": "arm64-v8a/",
    "zip_name": "${ZIP_NAME}",
    "container_target": "/vol2/1000/code/Antigravity/CodeReader/prebuilt/arm64-v8a/poc07_git_ffi",
    "container_entry_lib": "/vol2/1000/code/Antigravity/CodeReader/entry/libs/arm64-v8a/libcodereader_git_ffi.so"
  }
}
EOF

# Package zip
ZIP_PATH="${OUT_DIR}/${ZIP_NAME}"
rm -f "${ZIP_PATH}"
if command -v zip >/dev/null 2>&1; then
    (cd "${OUT_DIR}" && zip -r -q "${ZIP_PATH}" "arm64-v8a/MANIFEST.json" "arm64-v8a/SHA256SUMS.txt" "arm64-v8a/poc07_git_ffi")
elif command -v python3 >/dev/null 2>&1; then
    python3 - "${OUT_DIR}" "${ZIP_PATH}" <<'PY'
import os, sys, zipfile
out_dir, zip_path = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
    for rel in ("arm64-v8a/MANIFEST.json", "arm64-v8a/SHA256SUMS.txt"):
        zf.write(os.path.join(out_dir, rel), rel)
    for root, _, files in os.walk(os.path.join(out_dir, "arm64-v8a", "poc07_git_ffi")):
        for name in sorted(files):
            full = os.path.join(root, name)
            zf.write(full, os.path.relpath(full, out_dir).replace(os.sep, "/"))
PY
else
    echo "[WARN] Neither 'zip' nor 'python3' found; skipping zip archive creation." >&2
fi

echo ""
echo "--- Step D: Running Linux/container artifact verifier ---"
OHOS_NDK="${OHOS_NDK}" bash "${SCRIPT_DIR}/verify_git_ffi_artifacts.sh" "${STAGE_ROOT}"

echo ""
echo "=== POC-07 BUILD & PACKAGE COMPLETE (${ELAPSED_SEC}s) ==="
echo "Artifact Dir : ${STAGE_ROOT}"
[ -f "${ZIP_PATH}" ] && echo "Zip Package  : ${ZIP_PATH}"
