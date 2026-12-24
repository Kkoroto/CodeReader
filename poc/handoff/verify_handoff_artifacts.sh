#!/usr/bin/env bash
set -euo pipefail

PREBUILT_DIR="${1:-/vol2/1000/code/Antigravity/CodeReader/prebuilt/arm64-v8a}"
OHOS_LLVM="/vol2/1000/code/Antigravity/harmonyos-tools/command-line-tools/sdk/default/openharmony/native/llvm/bin"
READELF="${OHOS_LLVM}/llvm-readelf"

echo "=== CodeReader Cross-Compile Handoff Verifier ==="
echo "Target directory: ${PREBUILT_DIR}"

if [ ! -d "${PREBUILT_DIR}" ]; then
    echo "[FAIL] Directory not found: ${PREBUILT_DIR}"
    exit 1
fi

PASS=1
check_cond() {
    local desc="$1"
    local cond="$2"
    if eval "$cond"; then
        echo "[PASS] ${desc}"
    else
        echo "[FAIL] ${desc}"
        PASS=0
    fi
}

check_cond "MANIFEST.json exists" "[ -f '${PREBUILT_DIR}/MANIFEST.json' ]"
check_cond "SHA256SUMS.txt exists" "[ -f '${PREBUILT_DIR}/SHA256SUMS.txt' ]"

if [ -f "${PREBUILT_DIR}/SHA256SUMS.txt" ]; then
    (cd "${PREBUILT_DIR}" && sha256sum -c SHA256SUMS.txt) && echo "[PASS] SHA256 checksums verified" || { echo "[FAIL] SHA256 mismatch"; PASS=0; }
fi

LIBCLANG="${PREBUILT_DIR}/poc05_libclang/lib/libclang.so"
if [ -f "${LIBCLANG}" ]; then
    ARCH_OK=$("${READELF}" -h "${LIBCLANG}" | grep -c "AArch64" || true)
    SONAME_LINE=$("${READELF}" -d "${LIBCLANG}" | grep "SONAME" || true)
    SIZE_BYTES=$(stat -c%s "${LIBCLANG}")
    SIZE_MB=$((SIZE_BYTES / 1024 / 1024))

    check_cond "libclang.so ELF Machine is AArch64" "[ '${ARCH_OK}' -ge 1 ]"
    check_cond "libclang.so unversioned SONAME is [libclang.so] (got: ${SONAME_LINE})" "echo '${SONAME_LINE}' | grep -q '\[libclang\.so\]'"
    check_cond "libclang.so size < 120 MB (actual: ${SIZE_MB} MB)" "[ '${SIZE_MB}' -lt 120 ]"
    check_cond "clang-c/Index.h header present" "[ -f '${PREBUILT_DIR}/poc05_libclang/include/clang-c/Index.h' ]"
    check_cond "builtin stddef.h resource header present" "[ -f '${PREBUILT_DIR}/poc05_libclang/resource_include/stddef.h' ]"

    echo "--- libclang.so NEEDED shared libraries ---"
    "${READELF}" -d "${LIBCLANG}" | grep "NEEDED" || true
    if "${READELF}" -d "${LIBCLANG}" | grep "NEEDED" | grep -E "libstdc\+\+|ld-linux|libc\.so\.6"; then
        echo "[FAIL] Forbidden GNU/glibc dependency detected in libclang.so!"
        PASS=0
    else
        echo "[PASS] Zero glibc/libstdc++ leakage in libclang.so"
    fi
else
    echo "[WARN] ${LIBCLANG} not yet delivered"
    PASS=0
fi

RUST_LIB="${PREBUILT_DIR}/poc06_rust/lib/libcodereader_rust_ffi.a"
if [ -f "${RUST_LIB}" ]; then
    RUST_ARCH=$("${READELF}" -h "${RUST_LIB}" 2>/dev/null | grep -c "AArch64" || true)
    check_cond "libcodereader_rust_ffi.a contains AArch64 objects" "[ '${RUST_ARCH}' -ge 1 ]"
    check_cond "codereader_rust_ffi.h C ABI header present" "[ -f '${PREBUILT_DIR}/poc06_rust/include/codereader_rust_ffi.h' ]"
else
    echo "[WARN] ${RUST_LIB} not yet delivered"
fi

if [ "${PASS}" -eq 1 ]; then
    echo "=== ALL DELIVERED HANDOFF ARTIFACTS VERIFIED SUCCESSFULLY ==="
    exit 0
else
    echo "=== HANDOFF VERIFICATION INCOMPLETE OR FAILED ==="
    exit 1
fi
