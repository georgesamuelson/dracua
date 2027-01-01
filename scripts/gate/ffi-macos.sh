#!/usr/bin/env bash
# G2: the macOS shim compiles, its header is pure C11, and the four places that name an ABI symbol
# agree: the header, the compiled object, package.blood, and native.blood. Then the shim's own unit
# tests run under the address and undefined-behavior sanitizers. They send nothing and read no app.
set -euo pipefail
cd "$(dirname "$0")/../.."

DIR=ffi/macos
HDR=$DIR/dracua_macos_abi.h
SHIM=$DIR/dracua_macos_shim.m
UNIT=$DIR/shim_unit_test.m
fail() { echo "$1"; exit 1; }

for f in "$HDR" "$SHIM" "$UNIT" "$DIR/package.blood" "$DIR/native.blood"; do [ -f "$f" ] || fail "missing $f"; done

if hits=$(grep -nE '(^|[^A-Za-z0-9_])((NS|CF|CG|AX|SC|VN)[A-Z][A-Za-z0-9_]*|id[[:space:]]*<|@[a-z]+|#[[:space:]]*import)' "$HDR"); then
  fail "$HDR leaks an Objective-C or Core Foundation name: $(echo "$hits" | head -1)"
fi
if hits=$(grep -nE '^[[:space:]]*#[[:space:]]*include' "$HDR" | grep -vE '<std(int|def|bool)\.h>'); then
  fail "$HDR may include only stdint.h, stddef.h, and stdbool.h: $(echo "$hits" | head -1)"
fi

clang -x c -fsyntax-only -std=c11 -Wall -Wextra -Werror "$HDR"

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

{ grep -oE 'dracua_macos_[a-z0-9_]+[[:space:]]*\(' "$HDR" || true; } | tr -d ' (' | sort -u > "$TMP/header"
{ grep -oE '"dracua_macos_[a-z0-9_]+"' "$DIR/package.blood" || true; } | tr -d '"' | sort -u > "$TMP/manifest"
{ grep -oE '= *"dracua_macos_[a-z0-9_]+"' "$DIR/native.blood" || true; } | tr -d '= "' | sort -u > "$TMP/service"
[ -s "$TMP/header" ] || fail "$HDR declares no dracua_macos_* function"

c_version=$(sed -nE 's/^#define DRACUA_MACOS_ABI_VERSION ([0-9]+)$/\1/p' "$HDR")
blood_version=$(sed -nE 's/^pub const EXPECTED_ABI_VERSION: i32 = ([0-9]+)$/\1/p' "$DIR/native.blood")
[ -n "$c_version" ] && [ "$c_version" = "$blood_version" ] || fail "ABI version differs: header '$c_version', native.blood '$blood_version'"

if [ "$(uname -s 2>/dev/null || echo unknown)" != "Darwin" ]; then
  STUBS=$DIR/dracua_macos_stubs.c
  [ -f "$STUBS" ] || fail "missing $STUBS"
  clang -std=c11 -Wall -Wextra -Werror -c -I"$DIR" "$STUBS" -o "$TMP/stubs.o"
  nm -g --defined-only "$TMP/stubs.o" | awk '{print $NF}' | grep -E '^dracua_macos_[a-z0-9_]+$' | sort -u > "$TMP/object"
  for side in object manifest service; do
    diff "$TMP/header" "$TMP/$side" > "$TMP/diff" || { cat "$TMP/diff"; fail "header and $side disagree on ABI symbols"; }
  done
  echo "pure C11 header, stubs compile (non-Darwin), $(wc -l < "$TMP/header" | tr -d ' ') ABI symbol(s) agree, ABI version $c_version"
  exit 0
fi

clang -fobjc-arc -Wall -Wextra -Werror -fsyntax-only -I"$DIR" "$SHIM"
clang -fobjc-arc -c -I"$DIR" "$SHIM" -o "$TMP/shim.o"
nm -gU "$TMP/shim.o" | awk '{print $NF}' | sed 's/^_//' | sort -u > "$TMP/object"

for side in object manifest service; do
  diff "$TMP/header" "$TMP/$side" > "$TMP/diff" || { cat "$TMP/diff"; fail "header and $side disagree on ABI symbols"; }
done

# The frameworks are the ones the package links.
FRAMEWORKS=$(sed -n '/frameworks: \[/,/\]/p' "$DIR/package.blood" | grep -oE '"[A-Za-z]+"' | tr -d '"' | sed 's/^/-framework /')
[ -n "$FRAMEWORKS" ] || fail "$DIR/package.blood lists no frameworks"
# shellcheck disable=SC2086 # one word per flag
clang -fobjc-arc -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -I"$DIR" "$UNIT" $FRAMEWORKS -o "$TMP/unit" || fail "$UNIT does not build"
"$TMP/unit" > "$TMP/unit.log" 2>&1 || { cat "$TMP/unit.log"; fail "shim unit tests failed"; }
units=$(tail -1 "$TMP/unit.log")
[[ "$units" =~ ^[1-9][0-9]*\ shim\ checks,\ 0\ failed$ ]] || fail "shim unit tests printed no result: $units"

echo "pure C11 header, shim compiles, $(wc -l < "$TMP/header" | tr -d ' ') ABI symbol(s) agree, ABI version $c_version, $units"
