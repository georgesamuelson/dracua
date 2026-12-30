#!/usr/bin/env bash
# G2-FFI-WINDOWS: the Windows ABI header is pure C11 (stddef.h and stdint.h only, zero Win32 types),
# the portable C11 core compiles cleanly on macOS, the four places that name an ABI symbol agree
# (header, compiled core object, package.blood, and native.blood), ABI version matches, and the
# C11 shim unit tests pass under AddressSanitizer and UndefinedBehaviorSanitizer.
set -euo pipefail
cd "$(dirname "$0")/../.."

DIR=ffi/windows
HDR=$DIR/dracua_windows_abi.h
INT_HDR=$DIR/dracua_windows_internal.h
WORKER_HDR=$DIR/dracua_windows_worker.hpp
CORE=$DIR/dracua_windows_core.c
WIN32=$DIR/dracua_windows_win32.cpp
UNIT=$DIR/shim_unit_test.c
WORKER_UNIT=$DIR/tests/windows_worker_test.cpp
fail() { echo "$1"; exit 1; }

for f in "$HDR" "$INT_HDR" "$WORKER_HDR" "$CORE" "$WIN32" "$UNIT" "$WORKER_UNIT" "$DIR/package.blood" "$DIR/native.blood"; do
  [ -f "$f" ] || fail "missing $f"
done

if hits=$(grep -nE '^[[:space:]]*#[[:space:]]*include' "$HDR" | grep -vE '<std(int|def)\.h>'); then
  fail "$HDR may include only stddef.h and stdint.h: $(echo "$hits" | head -1)"
fi
if hits=$(grep -nE '(^|[^A-Za-z0-9_])(windows\.h|HWND|HANDLE|DWORD|BOOL|HRESULT|LPARAM|WPARAM|RECT|POINT|HMONITOR|HDC|HHOOK|WCHAR|LPWSTR|LPCWSTR|IUIAutomation|UINT|ULONG|WINAPI|CALLBACK|SAFEARRAY|BSTR|VARIANT)([^A-Za-z0-9_]|$)' "$HDR"); then
  fail "$HDR leaks a Win32 or COM type: $(echo "$hits" | head -1)"
fi
if hits=$(grep -nE '^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"](windows|dwmapi|oleauto|uiautomation|wincodec|wtsapi32|d3d11|dxgi|roapi|winstring|wrl/|winrt/|shellscalingapi)' "$WORKER_HDR"); then
  fail "$WORKER_HDR must contain zero Win32 or COM headers: $(echo "$hits" | head -1)"
fi

clang -x c -fsyntax-only -std=c11 -Wall -Wextra -Werror "$HDR"
clang -std=c11 -Wall -Wextra -Werror -fsyntax-only -I"$DIR" "$CORE"

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
clang -std=c11 -Wall -Wextra -Werror -c -I"$DIR" "$CORE" -o "$TMP/core.o"

{ grep -oE 'dracua_windows_[a-z0-9_]+[[:space:]]*\(' "$HDR" || true; } | tr -d ' (' | sort -u > "$TMP/header"
nm -gU "$TMP/core.o" | awk '{print $NF}' | sed 's/^_//' | sort -u > "$TMP/all_exports"
if stray=$(grep -vE '^dracua_(windows|win)_' "$TMP/all_exports" || true); [ -n "$stray" ]; then
  fail "$CORE exports unexpected global symbol(s): $(echo "$stray" | head -1)"
fi
{ grep -E '^dracua_windows_' "$TMP/all_exports" || true; } > "$TMP/object"
{ grep -oE '"dracua_windows_[a-z0-9_]+"' "$DIR/package.blood" || true; } | tr -d '"' | sort -u > "$TMP/manifest"
{ grep -oE '= *"dracua_windows_[a-z0-9_]+"' "$DIR/native.blood" || true; } | tr -d '= "' | sort -u > "$TMP/service"

[ -s "$TMP/header" ] || fail "$HDR declares no dracua_windows_* function"
for side in object manifest service; do
  diff "$TMP/header" "$TMP/$side" > "$TMP/diff" || { cat "$TMP/diff"; fail "header and $side disagree on ABI symbols"; }
done

c_version=$(sed -nE 's/^#define DRACUA_WINDOWS_ABI_VERSION ([0-9]+)$/\1/p' "$HDR")
blood_version=$(sed -nE 's/^pub const EXPECTED_ABI_VERSION: i32 = ([0-9]+)$/\1/p' "$DIR/native.blood")
[ -n "$c_version" ] && [ "$c_version" = "$blood_version" ] || fail "ABI version differs: header '$c_version', native.blood '$blood_version'"

clang -std=c11 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$DIR" "$UNIT" "$CORE" -lm -o "$TMP/unit" || fail "$UNIT does not build"
"$TMP/unit" > "$TMP/unit.log" 2>&1 || { cat "$TMP/unit.log"; fail "shim unit tests failed"; }
units=$(tail -1 "$TMP/unit.log")
[[ "$units" =~ ^[1-9][0-9]*\ shim\ checks,\ 0\ failed$ ]] || fail "shim unit tests printed no result: $units"

CXX_SDK_FLAGS=()
if command -v xcrun >/dev/null 2>&1; then
  SDK_PATH=$(xcrun --show-sdk-path 2>/dev/null || true)
  if [ -n "$SDK_PATH" ] && [ -d "$SDK_PATH/usr/include/c++/v1" ]; then
    CXX_SDK_FLAGS+=(-isystem "$SDK_PATH/usr/include/c++/v1")
  fi
fi

clang++ -std=c++17 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  "${CXX_SDK_FLAGS[@]}" -I"$DIR" "$WORKER_UNIT" -pthread -o "$TMP/worker_unit" || fail "$WORKER_UNIT does not build"
ASAN_OPTIONS=detect_stack_use_after_return=1 "$TMP/worker_unit" > "$TMP/worker_unit.log" 2>&1 || { cat "$TMP/worker_unit.log"; fail "worker unit tests failed"; }
worker_units=$(tail -1 "$TMP/worker_unit.log")
[[ "$worker_units" =~ ^[1-9][0-9]*\ worker\ checks,\ 0\ failed$ ]] || fail "worker unit tests printed no result: $worker_units"

echo "pure C11 header, portable core + C++17 worker compile, $(wc -l < "$TMP/header" | tr -d ' ') ABI symbol(s) agree, ABI version $c_version, $units, $worker_units"
