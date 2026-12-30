#!/usr/bin/env bash
# Judges a `blood test` log. Usage: tally-blood-tests.sh <log> <blood test exit status>
# Blood 0.0.26 ends every run with one line of counts:
#   listed=0 picked=10 executed=10 passed=10 failed=0 skipped=0 refused=0
set -uo pipefail
log=${1:?log path}
status=${2:?exit status}

summary=$(grep -E 'passed=[0-9]+ failed=[0-9]+' "$log" | tail -1)
[ -n "$summary" ] || { echo "blood test printed no summary (exit $status)"; exit 1; }
count() { printf '%s\n' "$summary" | sed -nE "s/.*(^| )$1=([0-9]+).*/\2/p"; }

passed=$(count passed); failed=$(count failed); skipped=$(count skipped); refused=$(count refused)
line="passed=$passed failed=$failed skipped=$skipped refused=$refused"
if [ "$status" -ne 0 ]; then echo "blood test exited $status: $line"; exit 1; fi
if [ "$passed" -eq 0 ]; then echo "no test passed: $line"; exit 1; fi
if [ "$failed" -ne 0 ] || [ "$refused" -ne 0 ]; then echo "$line"; exit 1; fi
echo "$line"
