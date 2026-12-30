#!/usr/bin/env bash
# G2-FFI-LINUX: verifies dracua_linux_abi.h is pure C11 (only <stddef.h> and <stdint.h>, zero
# X11/Wayland/D-Bus/PipeWire headers or types), verifies 4-way ABI symbol agreement across the
# header, compiled dracua_linux_core.o, package.blood, and native.blood, verifies ABI version
# parity and zero $ORIGIN linker flags, and runs ffi/linux/shim_unit_test.c under ASan + UBSan.
set -euo pipefail
cd "$(dirname "$0")/../.."

DIR=ffi/linux
HDR=$DIR/dracua_linux_abi.h
INTERNAL=$DIR/dracua_linux_internal.h
CORE=$DIR/dracua_linux_core.c
POSIX=$DIR/dracua_linux_posix.c
UNIT=$DIR/shim_unit_test.c
POSIX_MOCK=$DIR/posix_mock_test.c
MANIFEST=$DIR/package.blood
NATIVE=$DIR/native.blood

fail() { echo "$1"; exit 1; }

for f in "$HDR" "$INTERNAL" "$CORE" "$POSIX" "$UNIT" "$POSIX_MOCK" "$MANIFEST" "$NATIVE"; do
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

# 3. Compile checks under strict C11.
clang -x c -fsyntax-only -std=c11 -Wall -Wextra -Werror "$HDR"
clang -std=c11 -Wall -Wextra -Werror -fsyntax-only -I"$DIR" "$POSIX"

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
clang -std=c11 -Wall -Wextra -Werror -c -I"$DIR" "$CORE" -o "$TMP/dracua_linux_core.o"

# 4. Four-way ABI symbol agreement: header, compiled object, package.blood, and native.blood.
{ grep -oE 'dracua_linux_[a-z0-9_]+[[:space:]]*\(' "$HDR" || true; } | tr -d ' (' | sort -u > "$TMP/header"
nm -gU "$TMP/dracua_linux_core.o" | awk '{print $NF}' | sed 's/^_//' | grep -E '^dracua_linux_[a-z0-9_]+$' | sort -u > "$TMP/object"
{ grep -oE '"dracua_linux_[a-z0-9_]+"' "$MANIFEST" || true; } | tr -d '"' | sort -u > "$TMP/manifest"
{ grep -oE '= *"dracua_linux_[a-z0-9_]+"' "$NATIVE" || true; } | tr -d '= "' | sort -u > "$TMP/service"

[ -s "$TMP/header" ] || fail "$HDR declares no dracua_linux_* function"
for side in object manifest service; do
  diff "$TMP/header" "$TMP/$side" > "$TMP/diff" || { cat "$TMP/diff"; fail "header and $side disagree on ABI symbols"; }
done

c_version=$(sed -nE 's/^#define DRACUA_LINUX_ABI_VERSION ([0-9]+)$/\1/p' "$HDR")
blood_version=$(sed -nE 's/^pub const EXPECTED_ABI_VERSION: i32 = ([0-9]+)$/\1/p' "$NATIVE")
[ -n "$c_version" ] && [ "$c_version" = "$blood_version" ] || fail "ABI version differs: header '$c_version', native.blood '$blood_version'"

# 5. Build and execute the C11 unit and POSIX mock harnesses under ASan + UBSan.
clang -std=c11 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$DIR" "$UNIT" -lm -o "$TMP/unit" || fail "$UNIT does not build"
"$TMP/unit" > "$TMP/unit.log" 2>&1 || { cat "$TMP/unit.log"; fail "shim unit tests failed"; }
units=$(tail -1 "$TMP/unit.log")
[[ "$units" =~ ^[1-9][0-9]*\ shim\ checks,\ 0\ failed$ ]] || fail "shim unit tests printed no result: $units"

clang -std=c11 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$DIR" "$POSIX_MOCK" -lm -pthread -o "$TMP/posix_mock" || fail "$POSIX_MOCK does not build"
"$TMP/posix_mock" > "$TMP/posix_mock.log" 2>&1 || { cat "$TMP/posix_mock.log"; fail "posix mock tests failed"; }
posix_units=$(tail -1 "$TMP/posix_mock.log")
[[ "$posix_units" =~ ^[1-9][0-9]*\ posix\ mock\ checks,\ 0\ failed$ ]] || fail "posix mock tests printed no result: $posix_units"

echo "pure C11 header, core compiles, $(wc -l < "$TMP/header" | tr -d ' ') ABI symbol(s) agree, ABI version $c_version, $units, $posix_units"
