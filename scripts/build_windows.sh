#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/dist"
mkdir -p "${DIST_DIR}"

echo "=== Building Windows x64 ==="
cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build-win64" \
  -DCMAKE_TOOLCHAIN_FILE="${ROOT_DIR}/cmake/toolchain-mingw64.cmake" \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTS=OFF
cmake --build "${ROOT_DIR}/build-win64" -j"$(nproc)"

echo "=== Building Windows x86 ==="
cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/build-win32" \
  -DCMAKE_TOOLCHAIN_FILE="${ROOT_DIR}/cmake/toolchain-mingw32.cmake" \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTS=OFF
cmake --build "${ROOT_DIR}/build-win32" -j"$(nproc)"

audit_pe() {
  local objdump="$1"
  local exe="$2"
  echo "=== Auditing PE imports: ${exe} ==="
  local dlls
  dlls="$("${objdump}" -p "${exe}" | awk '/DLL Name:/ {print tolower($3)}')"
  echo "${dlls}"
  local bad=0
  for dll in ${dlls}; do
    case "${dll}" in
      libgcc*|libstdc++*|libwinpthread*|shcore.dll|api-ms-win-*|vcruntime*|msvcp*)
        echo "ERROR: Forbidden non-Win7-baseline DLL dependency found: ${dll}"
        bad=1
        ;;
    esac
  done
  if [[ ${bad} -ne 0 ]]; then
    exit 1
  fi
  echo "Subsystem check:"
  "${objdump}" -p "${exe}" | grep -E "Subsystem|MajorSubsystemVersion|MinorSubsystemVersion"
}

audit_pe x86_64-w64-mingw32-objdump "${ROOT_DIR}/build-win64/BorderlessKVM-x64.exe"
audit_pe i686-w64-mingw32-objdump "${ROOT_DIR}/build-win32/BorderlessKVM-x86.exe"

echo "=== Building unified x64+x86 NSIS installer ==="
makensis -V3 "${ROOT_DIR}/installer/BorderlessKVM.nsi"
cp "${ROOT_DIR}/build-win64/BorderlessKVM-x64.exe" "${DIST_DIR}/"
cp "${ROOT_DIR}/build-win32/BorderlessKVM-x86.exe" "${DIST_DIR}/"

echo "=== Artifacts ==="
ls -lh "${DIST_DIR}"
