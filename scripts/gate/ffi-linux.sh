#!/usr/bin/env bash
# G2-FFI-LINUX: verifies dracua_linux_abi.h is pure C11 (only <stddef.h> and <stdint.h>, zero
# X11/Wayland/D-Bus/PipeWire headers or types), verifies 4-way ABI symbol agreement across the
# header, compiled object/shared library, package.blood, and native.blood, verifies ABI version
# parity, zero $ORIGIN linker flags, and zero third-party links beyond dl and pthread, and runs
# ffi/linux/shim_unit_test.c and ffi/linux/posix_mock_test.c under ASan + UBSan and ThreadSanitizer.
set -euo pipefail
cd "$(dirname "$0")/../.."

DIR=ffi/linux
HDR=$DIR/dracua_linux_abi.h
INTERNAL=$DIR/dracua_linux_internal.h
RUNTIME=$DIR/dracua_linux_runtime.h
CORE=$DIR/dracua_linux_core.c
POSIX=$DIR/dracua_linux_posix.c
ATSPI=$DIR/dracua_linux_atspi.c
CAPTURE=$DIR/dracua_linux_capture.c
PORTAL=$DIR/dracua_linux_portal.c
UNIT=$DIR/shim_unit_test.c
POSIX_MOCK=$DIR/posix_mock_test.c
MANIFEST=$DIR/package.blood
NATIVE=$DIR/native.blood

fail() { echo "$1"; exit 1; }

for f in "$HDR" "$INTERNAL" "$RUNTIME" "$CORE" "$POSIX" "$ATSPI" "$CAPTURE" "$PORTAL" "$UNIT" "$POSIX_MOCK" "$MANIFEST" "$NATIVE"; do
  [ -f "$f" ] || fail "missing $f"
done

# 1. Pure C11 header discipline: ONLY <stddef.h> and <stdint.h>, zero OS/desktop toolkit types.
if hits=$(grep -nE '^[[:space:]]*#[[:space:]]*include' "$HDR" | grep -vE '<std(def|int)\.h>'); then
  fail "$HDR may include only stddef.h and stdint.h: $(echo "$hits" | head -1)"
fi
if hits=$(grep -nE '(^|[^A-Za-z0-9_])(Display[[:space:]]*\*|wl_display|wl_surface|DBusConnection|DBusMessage|pw_stream|AtspiAccessible|GtkWidget|xcb_connection_t|#[[:space:]]*import)' "$HDR"); then
  fail "$HDR leaks a Linux desktop or toolkit type: $(echo "$hits" | head -1)"
fi
grep -qE '^[[:space:]]*#[[:space:]]*ifdef[[:space:]]+__cplusplus' "$HDR" \
  || fail "$HDR missing #ifdef __cplusplus guard"
grep -qE 'extern[[:space:]]+"C"' "$HDR" \
  || fail "$HDR missing extern \"C\" linkage"

# 2. Manifest link discipline: zero $ORIGIN flags and zero hard distro desktop libs.
if grep -qF '$ORIGIN' "$MANIFEST"; then
  fail "$MANIFEST must not use \$ORIGIN in ld_flags"
fi
if bad_lib=$(grep -nE 'libs:[[:space:]]*\[' "$MANIFEST" | grep -vE 'libs:[[:space:]]*\["dl",[[:space:]]*"pthread"\]'); then
  fail "$MANIFEST may link only dl and pthread: $bad_lib"
fi

# 3. Compile checks under strict C11.
clang -x c -fsyntax-only -std=c11 -Wall -Wextra -Werror "$HDR"
for src in "$POSIX" "$ATSPI" "$CAPTURE" "$PORTAL"; do
  clang -std=c11 -Wall -Wextra -Werror -fsyntax-only -I"$DIR" "$src"
done

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

UNAME_S=$(uname -s 2>/dev/null || echo unknown)
{ grep -oE 'dracua_linux_[a-z0-9_]+[[:space:]]*\(' "$HDR" || true; } | tr -d ' (' | sort -u > "$TMP/header"
{ grep -oE '"dracua_linux_[a-z0-9_]+"' "$MANIFEST" || true; } | tr -d '"' | sort -u > "$TMP/manifest"
{ grep -oE '= *"dracua_linux_[a-z0-9_]+"' "$NATIVE" || true; } | tr -d '= "' | sort -u > "$TMP/service"
[ -s "$TMP/header" ] || fail "$HDR declares no dracua_linux_* function"

if [ "$UNAME_S" = "Linux" ]; then
  OBJS=()
  for src in "$CORE" "$POSIX" "$ATSPI" "$CAPTURE" "$PORTAL"; do
    obj="$TMP/$(basename "$src" .c).o"
    clang -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -fvisibility=hidden -fPIC -c -I"$DIR" "$src" -o "$obj"
    OBJS+=("$obj")
  done
  clang -shared "${OBJS[@]}" -ldl -pthread -o "$TMP/libdracua_linux.so"
  nm -g -D --defined-only "$TMP/libdracua_linux.so" | awk '{print $NF}' | grep -E '^dracua_linux_[a-z0-9_]+$' | sort -u > "$TMP/object"
  if command -v readelf >/dev/null 2>&1; then
    if readelf -d "$TMP/libdracua_linux.so" | grep -qE '\((RPATH|RUNPATH)\)'; then
      fail "libdracua_linux.so must not contain RPATH or RUNPATH"
    fi
    bad_needed=$(readelf -d "$TMP/libdracua_linux.so" | sed -nE 's/.*\(NEEDED\).*\[([^]]+)\].*/\1/p' \
      | grep -vE '^(libc|libdl|libpthread|ld-linux)([.-]|$)' || true)
    if [ -n "$bad_needed" ]; then
      fail "libdracua_linux.so links forbidden library: $(echo "$bad_needed" | head -1)"
    fi
  fi
else
  clang -std=c11 -Wall -Wextra -Werror -c -I"$DIR" "$CORE" -o "$TMP/dracua_linux_core.o"
  nm -gU "$TMP/dracua_linux_core.o" | awk '{print $NF}' | sed 's/^_//' | grep -E '^dracua_linux_[a-z0-9_]+$' | sort -u > "$TMP/object"
fi

# 4. Four-way ABI symbol agreement: header, compiled object/so, package.blood, and native.blood.
for side in object manifest service; do
  diff "$TMP/header" "$TMP/$side" > "$TMP/diff" || { cat "$TMP/diff"; fail "header and $side disagree on ABI symbols"; }
done

c_version=$(sed -nE 's/^#define DRACUA_LINUX_ABI_VERSION ([0-9]+)$/\1/p' "$HDR")
blood_version=$(sed -nE 's/^pub const EXPECTED_ABI_VERSION: i32 = ([0-9]+)$/\1/p' "$NATIVE")
[ -n "$c_version" ] && [ "$c_version" = "$blood_version" ] || fail "ABI version differs: header '$c_version', native.blood '$blood_version'"

# 5. Build and execute the C11 unit and POSIX mock harnesses under ASan + UBSan and TSan.
SAN_CC=clang
if ! printf 'int main(void){return 0;}\n' | clang -x c - -fsanitize=address,undefined -o "$TMP/san_probe" >/dev/null 2>&1; then
  if command -v gcc >/dev/null 2>&1; then SAN_CC=gcc; fi
fi
"$SAN_CC" -std=c11 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$DIR" "$UNIT" -lm -o "$TMP/unit" || fail "$UNIT does not build"
"$TMP/unit" > "$TMP/unit.log" 2>&1 || { cat "$TMP/unit.log"; fail "shim unit tests failed"; }
units=$(tail -1 "$TMP/unit.log")
[[ "$units" =~ ^[1-9][0-9]*\ shim\ checks,\ 0\ failed$ ]] || fail "shim unit tests printed no result: $units"

"$SAN_CC" -std=c11 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$DIR" "$POSIX_MOCK" -lm -pthread -o "$TMP/posix_mock" || fail "$POSIX_MOCK does not build"
"$TMP/posix_mock" > "$TMP/posix_mock.log" 2>&1 || { cat "$TMP/posix_mock.log"; fail "posix mock tests failed"; }
posix_units=$(tail -1 "$TMP/posix_mock.log")
[[ "$posix_units" =~ ^[1-9][0-9]*\ posix\ mock\ checks,\ 0\ failed$ ]] || fail "posix mock tests printed no result: $posix_units"

TSAN_CC=""
for cand in clang gcc; do
  if command -v "$cand" >/dev/null 2>&1 &&
     printf '#include <pthread.h>\nint main(void){return 0;}\n' | "$cand" -x c - -fsanitize=thread -pthread -o "$TMP/tsan_probe" >/dev/null 2>&1; then
    TSAN_CC="$cand"
    break
  fi
done
[ -n "$TSAN_CC" ] || fail "no C compiler with ThreadSanitizer support found"
"$TSAN_CC" -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=thread \
  -I"$DIR" "$POSIX_MOCK" -lm -pthread -o "$TMP/posix_mock_tsan" || fail "$POSIX_MOCK does not build under TSan"
"$TMP/posix_mock_tsan" > "$TMP/posix_mock_tsan.log" 2>&1 || { cat "$TMP/posix_mock_tsan.log"; fail "posix mock TSan tests failed"; }
tsan_units=$(tail -1 "$TMP/posix_mock_tsan.log")
[[ "$tsan_units" =~ ^[1-9][0-9]*\ posix\ mock\ checks,\ 0\ failed$ ]] || fail "posix mock TSan tests printed no result: $tsan_units"

echo "pure C11 header, core compiles, $(wc -l < "$TMP/header" | tr -d ' ') ABI symbol(s) agree, ABI version $c_version, $units, $posix_units, tsan $tsan_units"
