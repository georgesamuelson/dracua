#!/usr/bin/env bash
# Builds ./dracua at the repository root with the pinned Blood version.
# Usage: ffi/macos/build.sh [--sign]
#   --sign   also run codesign.sh on the result, and fail if signing fails
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
sign=0
case "${1:-}" in
  '') ;;
  --sign) sign=1 ;;
  *) echo "usage: $0 [--sign]" >&2; exit 2 ;;
esac

want=$(cat "$root/.blood-version")
blood=${BLOOD_BIN:-$(command -v blood || true)}
[ -n "$blood" ] || blood=$HOME/.blood/bin/blood
[ -x "$blood" ] || { echo "Blood not found; install $want or set BLOOD_BIN" >&2; exit 1; }

cd "$root"
have=$("$blood" --version | awk 'NR == 1 { print $2 }')
[ "$have" = "$want" ] || { echo "Blood $have found, need $want" >&2; exit 1; }

"$blood" build dracua.cli.main -o dracua
echo "built $root/dracua with Blood $have"

if [ "$sign" -eq 1 ]; then
  "$here/codesign.sh" "$root/dracua"
else
  echo "not signed with a certificate; macOS forgets permissions between such builds (use --sign)"
fi
