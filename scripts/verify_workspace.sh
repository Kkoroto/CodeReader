#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="/vol2/1000/code/Antigravity/CodeReader"
cd "${ROOT_DIR}"

echo "=== [1/4] Checking HarmonyOS Toolchain & Persistent Storage ==="
source /vol2/1000/code/Antigravity/harmonyos-tools/env.sh
export HVIGOR_USER_HOME="${ROOT_DIR}/.hvigor_home"
echo "OHOS_SDK_HOME=${OHOS_SDK_HOME:-unset}"
echo "HVIGOR_USER_HOME=${HVIGOR_USER_HOME}"
df -h /vol2/1000/code | tail -n 1

echo ""
echo "=== [2/4] Running Host Automated C++ Test Suites ==="
if [[ -x "${ROOT_DIR}/build_host_m1/host/m1_core_tests" ]]; then
  "${ROOT_DIR}/build_host_m1/host/m1_core_tests" | tail -n 5
else
  echo "[WARN] m1_core_tests binary not found at build_host_m1/host/m1_core_tests"
  exit 1
fi

if [[ -x "${ROOT_DIR}/build_host_m1/host/m2_viewport_tests" ]]; then
  "${ROOT_DIR}/build_host_m1/host/m2_viewport_tests" | tail -n 5
fi

if [[ -x "${ROOT_DIR}/build_host_m1/host/m3_syntax_search_nav_tests" ]]; then
  "${ROOT_DIR}/build_host_m1/host/m3_syntax_search_nav_tests" | tail -n 5
fi

if [[ -x "${ROOT_DIR}/build_host_m1/host/m4_index_and_p0_semantic_tests" ]]; then
  "${ROOT_DIR}/build_host_m1/host/m4_index_and_p0_semantic_tests" | tail -n 5
fi

for extra_suite in m5_cpp_c_semantic_tests m6_java_python_semantic_tests m7_rust_jsts_e2e_tests; do
  if [[ -x "${ROOT_DIR}/build_host_m1/host/${extra_suite}" ]]; then
    echo "--- ${extra_suite} ---"
    "${ROOT_DIR}/build_host_m1/host/${extra_suite}" | tail -n 5
  fi
done

echo ""
echo "=== [3/4] Auditing Built HAP Artifacts & Network Permission Zero-Constraint ==="
for hap in "${ROOT_DIR}"/dist/*.hap; do
  [[ -e "${hap}" ]] || continue
  echo "• Artifact: $(basename "${hap}") ($(du -h "${hap}" | cut -f1))"
  sha256sum "${hap}"
  python3 - "${hap}" <<'PY'
import json, sys, zipfile
hap_path = sys.argv[1]
with zipfile.ZipFile(hap_path, 'r') as zf:
    names = set(zf.namelist())
    assert 'libs/arm64-v8a/libcodereader.so' in names, "Missing libcodereader.so!"
    assert 'ets/modules.abc' in names, "Missing ets/modules.abc!"
    mod = json.loads(zf.read('module.json').decode('utf-8'))
    req_perms = [p.get('name') for p in mod.get('module', {}).get('requestPermissions', [])]
    for p in req_perms:
        assert 'INTERNET' not in p and 'NETWORK' not in p, f"Forbidden network permission detected: {p}"
    print(f"  Verified arm64-v8a libcodereader.so + ets/modules.abc | requestPermissions = {req_perms}")
PY
done

echo ""
echo "=== [4/4] Checking Prebuilt Cross-Compile Artifacts (for M5/M6/M7) ==="
if [[ -d "${ROOT_DIR}/prebuilt/arm64-v8a" ]]; then
  bash "${ROOT_DIR}/poc/handoff/verify_handoff_artifacts.sh" "${ROOT_DIR}/prebuilt/arm64-v8a" | tail -n 6
elif [[ -d "${ROOT_DIR}/poc/handoff/artifacts" ]]; then
  ls -lh "${ROOT_DIR}/poc/handoff/artifacts"
else
  echo "No external Windows POC-05/06 artifacts extracted yet (not needed until M5/M6)."
fi

echo ""
echo "[WORKSPACE HEALTH CHECK PASSED]"
