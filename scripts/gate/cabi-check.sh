#!/usr/bin/env bash
# G4-CABI: verifies include/dracua_abi.h is pure C11, matches packages/cabi symbols and versions
# 1:1, builds dracua.cabi as staticlib and cdylib in a temp directory, and runs a C11 smoke test
# across the real C ABI boundary. Leaves zero build artifacts inside the repository.
set -euo pipefail
cd "$(dirname "$0")/../.."

HDR=include/dracua_abi.h
PKG_DIR=packages/cabi
MANIFEST=$PKG_DIR/package.blood
SRC=$PKG_DIR/cabi.blood
CORE=packages/core/core.blood

fail() { echo "$1"; exit 1; }

for f in "$HDR" "$MANIFEST" "$SRC" "$CORE"; do
  [ -f "$f" ] || fail "missing $f"
done

# 1. Pure C11 header discipline: only <stddef.h> and <stdint.h>, plus C++ extern "C" guard.
if hits=$(grep -nE '^[[:space:]]*#[[:space:]]*include' "$HDR" | grep -vE '<std(def|int)\.h>'); then
  fail "$HDR may include only stddef.h and stdint.h: $(echo "$hits" | head -1)"
fi
grep -qE '^[[:space:]]*#[[:space:]]*ifdef[[:space:]]+__cplusplus' "$HDR" \
  || fail "$HDR missing #ifdef __cplusplus guard"
grep -qE 'extern[[:space:]]+"C"' "$HDR" \
  || fail "$HDR missing extern \"C\" linkage"

CC_BIN="${CC:-cc}"
"$CC_BIN" -x c -fsyntax-only -std=c11 -Wall -Wextra -Werror "$HDR"

# 2. Version constants must agree across include/dracua_abi.h, packages/cabi/cabi.blood, and core.
c_abi_ver=$(sed -nE 's/^#define DRACUA_ABI_VERSION ([0-9]+)$/\1/p' "$HDR")
blood_abi_ver=$(sed -nE 's/^pub const ABI_VERSION: i32 = ([0-9]+)$/\1/p' "$SRC")
[ -n "$c_abi_ver" ] && [ "$c_abi_ver" = "$blood_abi_ver" ] \
  || fail "ABI version differs: header '$c_abi_ver', cabi.blood '$blood_abi_ver'"

c_proto_ver=$(sed -nE 's/^#define DRACUA_PROTOCOL_VERSION ([0-9]+)$/\1/p' "$HDR")
blood_proto_ver=$(sed -nE 's/^pub const PROTOCOL_VERSION: i32 = ([0-9]+)$/\1/p' "$SRC")
core_proto_ver=$(sed -nE 's/^pub const PROTOCOL: u32 = ([0-9]+)$/\1/p' "$CORE")
[ -n "$c_proto_ver" ] && [ "$c_proto_ver" = "$blood_proto_ver" ] && [ "$c_proto_ver" = "$core_proto_ver" ] \
  || fail "protocol version differs: header '$c_proto_ver', cabi.blood '$blood_proto_ver', core.blood '$core_proto_ver'"

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

# 3. Symbol agreement across header, package manifest, and @export annotations.
{ grep -oE 'dracua_[a-z0-9_]+[[:space:]]*\(' "$HDR" || true; } | tr -d ' (' | sort -u > "$TMP/header"
{ grep -oE '"dracua_[a-z0-9_]+"' "$MANIFEST" || true; } | tr -d '"' | sort -u > "$TMP/manifest"
{ grep -oE '@export\("dracua_[a-z0-9_]+"' "$SRC" || true; } | sed -E 's/^@export\("//; s/"$//' | sort -u > "$TMP/exports"

[ -s "$TMP/header" ] || fail "$HDR declares no dracua_* function"
for side in manifest exports; do
  diff "$TMP/header" "$TMP/$side" > "$TMP/diff" \
    || { cat "$TMP/diff"; fail "header and $side disagree on ABI symbols"; }
done

BLOOD_BIN="${BLOOD_BIN:-$(command -v blood 2>/dev/null || true)}"
if [ -z "$BLOOD_BIN" ] && [ -x "$HOME/.blood/bin/blood" ]; then BLOOD_BIN="$HOME/.blood/bin/blood"; fi
[ -n "$BLOOD_BIN" ] || fail "Blood not found; install 0.0.26 or set BLOOD_BIN"

# 4. Build staticlib (+ emitted header) and cdylib into temporary directory only.
STATIC_LIB="$TMP/libdracua_cabi.a"
EMITTED_HDR="$TMP/dracua_emitted.h"
if [ "$(uname -s)" = "Darwin" ]; then
  CDYLIB="$TMP/libdracua_cabi.dylib"
else
  CDYLIB="$TMP/libdracua_cabi.so"
fi

"$BLOOD_BIN" build dracua.cabi --emit staticlib --emit-header "$EMITTED_HDR" -o "$STATIC_LIB" >/dev/null
"$BLOOD_BIN" build dracua.cabi --emit cdylib -o "$CDYLIB" >/dev/null

# Verify exported symbols in both compiled libraries match include/dracua_abi.h 1:1.
if [ "$(uname -s)" = "Darwin" ]; then
  nm -gU "$STATIC_LIB" | awk '{print $NF}' | sed 's/^_//' | grep -E '^dracua_[a-z0-9_]+$' | sort -u > "$TMP/static_syms"
  nm -gU "$CDYLIB" | awk '{print $NF}' | sed 's/^_//' | grep -E '^dracua_[a-z0-9_]+$' | sort -u > "$TMP/cdylib_syms"
else
  nm -g --defined-only "$STATIC_LIB" | awk '{print $NF}' | grep -E '^dracua_[a-z0-9_]+$' | sort -u > "$TMP/static_syms"
  nm -g -D --defined-only "$CDYLIB" | awk '{print $NF}' | grep -E '^dracua_[a-z0-9_]+$' | sort -u > "$TMP/cdylib_syms"
fi
for side in static_syms cdylib_syms; do
  diff "$TMP/header" "$TMP/$side" > "$TMP/diff" \
    || { cat "$TMP/diff"; fail "header and $side disagree on ABI symbols"; }
done

# 5. Compile and execute a real C11 smoke test that includes BOTH include/dracua_abi.h and
#    Blood's emitted header (proving exact prototype equality at C11 compile time), then links
#    and runs against BOTH staticlib and cdylib.
cat << 'EOF' > "$TMP/cabi_smoke.c"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dracua_abi.h"
#include "dracua_emitted.h"

static void check_policy_refusal(void) {
    const char *req =
        "{\"manifest\":{\"label\":\"qa\",\"mode\":\"background\","
        "\"allow_apps\":[\"com.apple.TextEdit\"],\"background_only\":true},"
        "\"app_bundle_id\":\"com.apple.TextEdit\",\"op\":\"focus_window\","
        "\"rung\":\"rung4_foreground_hid\",\"now_ms\":1798560000000}";
    uint64_t needed = 0;
    int32_t rc = dracua_evaluate_policy_json((const uint8_t *)req, strlen(req), NULL, 0, &needed);
    assert(rc == DRACUA_ERR_BUFFER_TOO_SMALL);
    assert(needed > 0 && needed < 4096);

    uint8_t *buf = (uint8_t *)malloc((size_t)needed + 1);
    assert(buf != NULL);
    uint64_t written = 0;
    rc = dracua_evaluate_policy_json((const uint8_t *)req, strlen(req), buf, (size_t)needed, &written);
    assert(rc == DRACUA_OK);
    assert(written == needed);
    buf[written] = '\0';
    assert(strstr((const char *)buf, "\"allowed\":false") != NULL);
    assert(strstr((const char *)buf, "background_only_violation") != NULL);
    free(buf);
}

static void check_policy_allowed(void) {
    const char *req =
        "{\"manifest\":{\"label\":\"qa\",\"mode\":\"background\","
        "\"allow_apps\":[\"com.apple.TextEdit\"],\"background_only\":true},"
        "\"app_bundle_id\":\"com.apple.TextEdit\",\"op\":\"ax_press\","
        "\"rung\":\"rung1_accessibility\",\"now_ms\":1798560000000}";
    uint8_t buf[512];
    uint64_t written = 0;
    int32_t rc = dracua_evaluate_policy_json((const uint8_t *)req, strlen(req), buf, sizeof(buf) - 1, &written);
    assert(rc == DRACUA_OK);
    assert(written > 0 && written < sizeof(buf));
    buf[written] = '\0';
    assert(strstr((const char *)buf, "\"allowed\":true") != NULL);
}

static void check_redaction(void) {
    const char *req =
        "{\"text\":\"Typed hazel nut into field\","
        "\"secrets\":[\"hazel nut\"],\"redact_shapes\":true}";
    uint8_t buf[512];
    uint64_t written = 0;
    int32_t rc = dracua_redact_json((const uint8_t *)req, strlen(req), buf, sizeof(buf) - 1, &written);
    assert(rc == DRACUA_OK);
    assert(written > 0 && written < sizeof(buf));
    buf[written] = '\0';
    assert(strstr((const char *)buf, "hazel nut") == NULL);
    assert(strstr((const char *)buf, "[redacted]") != NULL);
    assert(strstr((const char *)buf, "\"changed\":true") != NULL);
}

static void check_response_validation(void) {
    const char *good =
        "{\"session_label\":\"qa\",\"session_id\":\"s1\",\"outcome\":\"confirmed\","
        "\"rung_used\":\"rung1_accessibility\",\"duration_ms\":5,"
        "\"evidence\":{\"kind\":\"ax_diff\",\"trustworthy\":true,\"changed\":true}}";
    uint8_t buf[512];
    uint64_t written = 0;
    int32_t rc = dracua_validate_response_json((const uint8_t *)good, strlen(good), buf, sizeof(buf) - 1, &written);
    assert(rc == DRACUA_OK);
    buf[written] = '\0';
    assert(strstr((const char *)buf, "\"valid\":true") != NULL);

    const char *bad =
        "{\"session_label\":\"qa\",\"session_id\":\"s1\",\"outcome\":\"confirmed\","
        "\"rung_used\":\"rung1_accessibility\",\"duration_ms\":5,"
        "\"evidence\":{\"kind\":\"ax_diff\",\"trustworthy\":true,\"changed\":false}}";
    written = 0;
    rc = dracua_validate_response_json((const uint8_t *)bad, strlen(bad), buf, sizeof(buf) - 1, &written);
    assert(rc == DRACUA_ERR_CONTRACT_VIOLATION);
    buf[written] = '\0';
    assert(strstr((const char *)buf, "\"valid\":false") != NULL);
}

int main(void) {
    assert(dracua_abi_version() == DRACUA_ABI_VERSION);
    assert(dracua_protocol_version() == DRACUA_PROTOCOL_VERSION);

    uint64_t ver_len = 0;
    assert(dracua_version_copy(NULL, 0, &ver_len) == DRACUA_ERR_BUFFER_TOO_SMALL);
    assert(ver_len > 0 && ver_len < 128);
    uint8_t ver_buf[128];
    uint64_t ver_written = 0;
    assert(dracua_version_copy(ver_buf, sizeof(ver_buf) - 1, &ver_written) == DRACUA_OK);
    assert(ver_written == ver_len);
    ver_buf[ver_written] = '\0';
    assert(strcmp((const char *)ver_buf, "0.2.0-draft") == 0);

    assert(dracua_outcome_exit_code((const uint8_t *)"confirmed", 9) == 0);
    assert(dracua_outcome_exit_code((const uint8_t *)"refused", 7) == 2);
    assert(dracua_outcome_exit_code((const uint8_t *)"partial", 7) == 3);
    assert(dracua_outcome_exit_code((const uint8_t *)"unverifiable", 12) == 4);
    assert(dracua_outcome_exit_code((const uint8_t *)"suspected_noop", 14) == 5);
    assert(dracua_outcome_exit_code((const uint8_t *)"unknown", 7) == DRACUA_ERR_INVALID_ARG);

    check_policy_refusal();
    check_policy_allowed();
    check_redaction();
    check_response_validation();
    assert(blood_last_trap_code() == 0);
    return 0;
}
EOF

if [ "$(uname -s)" = "Darwin" ]; then
  "$CC_BIN" -std=c11 -Wall -Wextra -Werror -Iinclude -I"$TMP" "$TMP/cabi_smoke.c" "$STATIC_LIB" -o "$TMP/smoke_static"
else
  "$CC_BIN" -std=c11 -Wall -Wextra -Werror -Iinclude -I"$TMP" "$TMP/cabi_smoke.c" "$STATIC_LIB" -lm -ldl -pthread -o "$TMP/smoke_static"
fi
"$TMP/smoke_static"

"$CC_BIN" -std=c11 -Wall -Wextra -Werror -Iinclude -I"$TMP" "$TMP/cabi_smoke.c" "$CDYLIB" -Wl,-rpath,"$TMP" -o "$TMP/smoke_cdylib"
"$TMP/smoke_cdylib"

sym_count=$(wc -l < "$TMP/header" | tr -d ' ')
echo "pure C11 header, staticlib+cdylib build & C11 smoke passed, ${sym_count} ABI symbol(s) agree, ABI version ${c_abi_ver} (protocol ${c_proto_ver})"
