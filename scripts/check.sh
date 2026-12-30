#!/usr/bin/env bash
# The one blocking gate. Prints a PASS/FAIL table and a FAILS count, and exits 0 only at FAILS: 0.
# A step that is missing, or that prints no result, counts as a failure.
set -uo pipefail
cd "$(dirname "$0")/.." || exit 1

OUT=test-output
mkdir -p "$OUT"
ROWS=()
FAILS=0

row() { # ID RESULT DETAIL
  ROWS+=("$1|$2|$3")
  [ "$2" = PASS ] || FAILS=$((FAILS + 1))
}

# Runs a helper, logs it, and turns its exit status and last lines into one row.
run_row() { # ID LOG COMMAND...
  local id=$1 log="$OUT/$2" detail
  shift 2
  if "$@" > "$log" 2>&1; then
    detail=$(tail -1 "$log")
    if [ -n "$detail" ]; then row "$id" PASS "$detail"; else row "$id" FAIL "no output from: $*"; fi
  else
    row "$id" FAIL "$(tail -3 "$log" | tr '\n' ' ') (see $log)"
  fi
}

BLOOD_BIN="${BLOOD_BIN:-$(command -v blood 2>/dev/null || true)}"
if [ -z "$BLOOD_BIN" ] && [ -x "$HOME/.blood/bin/blood" ]; then BLOOD_BIN="$HOME/.blood/bin/blood"; fi

# G0: the pin is recorded in both places, and the installed compiler matches it.
want=0.0.26
pin=$(cat .blood-version 2>/dev/null || true)
have=$([ -n "$BLOOD_BIN" ] && "$BLOOD_BIN" --version 2>/dev/null | head -1)
if [ "$pin" != "$want" ]; then
  row G0-PIN FAIL ".blood-version is '$pin', need $want"
elif ! grep -Eq "^[[:space:]]*toolchain:[[:space:]]*\"${want//./\\.}\"[[:space:]]*,?[[:space:]]*$" workspace.blood 2>/dev/null; then
  row G0-PIN FAIL "workspace.blood does not pin toolchain $want"
elif [ -z "$have" ]; then
  row G0-PIN FAIL "Blood not found; install $want or set BLOOD_BIN"
elif [ "$(printf '%s' "$have" | awk '{print $2}')" != "$want" ]; then
  row G0-PIN FAIL "installed '$have', need $want"
else
  row G0-PIN PASS "$have"
fi

if [ -n "$have" ]; then
  # G1: exit status and the report's own "ok" field must agree.
  if "$BLOOD_BIN" --json check > "$OUT/blood-check.log" 2>&1 && grep -q '"ok":true' "$OUT/blood-check.log"; then
    row G1-BLOOD-CHECK PASS "blood --json check is clean"
  else
    row G1-BLOOD-CHECK FAIL "$(head -c 200 "$OUT/blood-check.log" | tr '|\n' '  ') (see $OUT/blood-check.log)"
  fi
else
  row G1-BLOOD-CHECK FAIL "Blood not found"
fi

run_row G2-FFI-MACOS ffi-macos.log bash scripts/gate/ffi-macos.sh
run_row G2-FFI-WINDOWS ffi-windows.log bash scripts/gate/ffi-windows.sh
run_row G2-FFI-LINUX ffi-linux.log bash scripts/gate/ffi-linux.sh
run_row G3-SCHEMA schema.log node scripts/gate/schema-check.mjs
run_row G3-MCP-SCHEMA mcp-schema.log node scripts/gate/mcp-schema-check.mjs
run_row G4-CABI cabi.log bash scripts/gate/cabi-check.sh
run_row G4-APP-BUNDLE app-bundle.log bash scripts/gate/app-bundle.sh

if [ -n "$have" ]; then
  "$BLOOD_BIN" test > "$OUT/blood-tests.log" 2>&1
  run_row BLOOD-TESTS blood-tally.log bash scripts/gate/tally-blood-tests.sh "$OUT/blood-tests.log" $?
else
  row BLOOD-TESTS FAIL "Blood not found"
fi

run_row X1-LICENSES licenses.log node scripts/gate/licenses.mjs
run_row X2-KEYS keyscan.log node scripts/gate/keyscan.mjs
run_row X3-US-ENGLISH us-english.log node scripts/gate/doc-hygiene.mjs --only us-english
run_row X4-OXFORD oxford.log node scripts/gate/doc-hygiene.mjs --only oxford
run_row X5-HYGIENE hygiene.log node scripts/gate/doc-hygiene.mjs --only hygiene
run_row X6-STALE-REFS stale-refs.log node scripts/gate/doc-hygiene.mjs --only stale

# S1 applies only once the Phase 2 site exists. A site without its checker is a failure.
if [ -d site ]; then run_row S1-SITE site.log node scripts/gate/site-check.mjs; fi

printf '\n%-16s %-7s %s\n' ID RESULT DETAIL
printf -- '-%.0s' {1..100}
printf '\n'
for r in "${ROWS[@]}"; do
  IFS='|' read -r id result detail <<< "$r"
  printf '%-16s %-7s %s\n' "$id" "$result" "${detail:0:220}"
done
printf '\nFAILS: %s\n' "$FAILS"
[ "$FAILS" -eq 0 ]
