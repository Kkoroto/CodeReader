#!/usr/bin/env bash
set -euo pipefail

TARGET_DIR="${1:-/vol2/1000/code/Antigravity/CodeReader/prebuilt/arm64-v8a/poc07_git_ffi}"
if [ -n "${OHOS_NDK:-}" ] && [ -d "${OHOS_NDK}/llvm/bin" ]; then
    OHOS_LLVM="${OHOS_NDK}/llvm/bin"
else
    OHOS_LLVM="${OHOS_LLVM:-/vol2/1000/code/Antigravity/harmonyos-tools/command-line-tools/sdk/default/openharmony/native/llvm/bin}"
fi
READELF="${OHOS_LLVM}/llvm-readelf"
LLVM_NM="${OHOS_LLVM}/llvm-nm"

EXPECTED_SYMBOLS=(
    cr_git_ffi_abi_version
    cr_git_free_string
    cr_git_inspect_repo
    cr_git_list_commits
    cr_git_get_commit_detail
    cr_git_diff_commit_file
    cr_git_diff_refs
    cr_git_working_tree_status
    cr_git_diff_working_file
    cr_git_read_blob_at_commit
    cr_git_blame_file
)

echo "=== CodeReader POC-07 Git FFI Artifact Verifier (Linux/Container) ==="
echo "Target path: ${TARGET_DIR}"
echo "OHOS LLVM  : ${OHOS_LLVM}"

if [ ! -x "${READELF}" ] || [ ! -x "${LLVM_NM}" ]; then
    echo "[FAIL] llvm-readelf or llvm-nm not found under ${OHOS_LLVM}"
    exit 1
fi

if [ ! -d "${TARGET_DIR}" ]; then
    echo "[FAIL] Directory not found: ${TARGET_DIR}"
    exit 1
fi

# Accept either .../arm64-v8a/poc07_git_ffi or .../arm64-v8a
if [ -f "${TARGET_DIR}/lib/libcodereader_git_ffi.so" ] || [ -d "${TARGET_DIR}/lib" ]; then
    POC_DIR="${TARGET_DIR}"
    ROOT_DIR="$(dirname "${POC_DIR}")"
else
    ROOT_DIR="${TARGET_DIR}"
    POC_DIR="${ROOT_DIR}/poc07_git_ffi"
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

SO_FILE="${POC_DIR}/lib/libcodereader_git_ffi.so"
HDR_FILE="${POC_DIR}/include/codereader_git_ffi.h"

# Check MANIFEST.json and SHA256SUMS.txt
if [ -f "${ROOT_DIR}/MANIFEST.json" ]; then
    if command -v python3 >/dev/null 2>&1; then
        if python3 -m json.tool "${ROOT_DIR}/MANIFEST.json" >/dev/null 2>&1; then
            echo "[PASS] MANIFEST.json exists and is valid JSON"
        else
            echo "[FAIL] MANIFEST.json is invalid JSON: ${ROOT_DIR}/MANIFEST.json"
            PASS=0
        fi
    else
        echo "[PASS] MANIFEST.json exists"
    fi
else
    echo "[WARN] MANIFEST.json not found at ${ROOT_DIR}/MANIFEST.json"
fi

if [ -f "${ROOT_DIR}/SHA256SUMS.txt" ]; then
    if grep -q "poc07_git_ffi/" "${ROOT_DIR}/SHA256SUMS.txt"; then
        if (cd "${ROOT_DIR}" && grep "poc07_git_ffi/" SHA256SUMS.txt | sha256sum -c -); then
            echo "[PASS] SHA256SUMS.txt (poc07_git_ffi entries) verified"
        else
            echo "[FAIL] SHA256SUMS.txt verification failed"
            PASS=0
        fi
    else
        echo "[WARN] ${ROOT_DIR}/SHA256SUMS.txt has no poc07_git_ffi/ entries (may be POC-05/06 manifest only)"
    fi
elif [ -f "${POC_DIR}/SHA256SUMS.txt" ]; then
    if (cd "${POC_DIR}" && sha256sum -c SHA256SUMS.txt); then
        echo "[PASS] ${POC_DIR}/SHA256SUMS.txt verified"
    else
        echo "[FAIL] ${POC_DIR}/SHA256SUMS.txt verification failed"
        PASS=0
    fi
else
    echo "[FAIL] SHA256SUMS.txt not found in ${ROOT_DIR} or ${POC_DIR}"
    PASS=0
fi

# Check C ABI header
check_cond "codereader_git_ffi.h exists" "[ -f '${HDR_FILE}' ]"
if [ -f "${HDR_FILE}" ]; then
    MISSING_HDR=""
    for sym in "${EXPECTED_SYMBOLS[@]}"; do
        if ! grep -Eq "\b${sym}\b" "${HDR_FILE}"; then
            MISSING_HDR="${MISSING_HDR} ${sym}"
        fi
    done
    if [ -z "${MISSING_HDR}" ]; then
        echo "[PASS] codereader_git_ffi.h declares all 11 cr_git_* functions"
    else
        echo "[FAIL] codereader_git_ffi.h missing declarations:${MISSING_HDR}"
        PASS=0
    fi
fi

# Check ELF binary
check_cond "libcodereader_git_ffi.so exists" "[ -f '${SO_FILE}' ]"
if [ -f "${SO_FILE}" ]; then
    SIZE_BYTES="$(stat -c%s "${SO_FILE}")"
    SIZE_MB=$((SIZE_BYTES / 1024 / 1024))
    MAX_BYTES=$((25 * 1024 * 1024))

    ELF_HDR="$("${READELF}" -h "${SO_FILE}")"
    ELF_DYN="$("${READELF}" -d "${SO_FILE}")"

    CLASS_OK="$(echo "${ELF_HDR}" | grep -c "ELF64" || true)"
    TYPE_OK="$(echo "${ELF_HDR}" | grep -Ec "DYN[[:space:]]+\(Shared object" || true)"
    ARCH_OK="$(echo "${ELF_HDR}" | grep -Ec "Machine:[[:space:]]+AArch64" || true)"
    SONAME_LINE="$(echo "${ELF_DYN}" | grep "SONAME" || true)"

    check_cond "ELF Class is ELF64" "[ '${CLASS_OK}' -ge 1 ]"
    check_cond "ELF Type is DYN (Shared object)" "[ '${TYPE_OK}' -ge 1 ]"
    check_cond "ELF Machine is AArch64" "[ '${ARCH_OK}' -ge 1 ]"
    check_cond "Unversioned SONAME is [libcodereader_git_ffi.so] (got: ${SONAME_LINE})" "echo '${SONAME_LINE}' | grep -q '\[libcodereader_git_ffi\.so\]'"
    check_cond "libcodereader_git_ffi.so size < 25 MB (actual: ${SIZE_MB} MB / ${SIZE_BYTES} bytes)" "[ '${SIZE_BYTES}' -gt 0 ] && [ '${SIZE_BYTES}' -lt '${MAX_BYTES}' ]"

    echo "--- libcodereader_git_ffi.so NEEDED shared libraries ---"
    echo "${ELF_DYN}" | grep "NEEDED" || true
    if echo "${ELF_DYN}" | grep "NEEDED" | grep -Eq "libstdc\+\+|ld-linux|libc\.so\.6|libssl|libcrypto"; then
        echo "[FAIL] Forbidden dependency (glibc/libstdc++/libssl/libcrypto) detected!"
        PASS=0
    else
        echo "[PASS] Zero glibc/libstdc++/libssl/libcrypto in NEEDED"
    fi

    NM_OUT="$("${LLVM_NM}" -D --defined-only "${SO_FILE}")"
    DYNSYM_OUT="$("${READELF}" --dyn-syms "${SO_FILE}")"

    MISSING_NM=""
    MISSING_DYNSYM=""
    for sym in "${EXPECTED_SYMBOLS[@]}"; do
        if ! echo "${NM_OUT}" | grep -Eq "[[:space:]][TW][[:space:]]+${sym}$"; then
            MISSING_NM="${MISSING_NM} ${sym}"
        fi
        if ! echo "${DYNSYM_OUT}" | grep -Eq "\b${sym}\b"; then
            MISSING_DYNSYM="${MISSING_DYNSYM} ${sym}"
        fi
    done

    if [ -z "${MISSING_NM}" ]; then
        echo "[PASS] llvm-nm -D exports all 11 cr_git_* symbols"
    else
        echo "[FAIL] llvm-nm -D missing symbols:${MISSING_NM}"
        PASS=0
    fi

    if [ -z "${MISSING_DYNSYM}" ]; then
        echo "[PASS] llvm-readelf --dyn-syms exports all 11 cr_git_* symbols"
    else
        echo "[FAIL] llvm-readelf --dyn-syms missing symbols:${MISSING_DYNSYM}"
        PASS=0
    fi
fi

if [ "${PASS}" -eq 1 ]; then
    echo "=== ALL POC-07 GIT FFI ARTIFACTS VERIFIED SUCCESSFULLY ==="
    exit 0
else
    echo "=== POC-07 GIT FFI VERIFICATION FAILED ==="
    exit 1
fi
