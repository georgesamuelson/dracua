#!/usr/bin/env bash
# Signs one binary or bundle with a long-lived certificate, so macOS keeps its permissions
# from one build to the next. Sign inner binaries first and the bundle last.
# Usage: ffi/macos/codesign.sh [--release] [target]     (default: ./dracua at the repository root)
#   --release                 sign with hardened runtime and a secure timestamp
#   DRACUA_CODESIGN_IDENTITY  release certificate name (checked first in --release mode)
#   DRACUA_SIGN_IDENTITY      certificate name (default: Dracua Local Signing in local mode)
#   DEVELOPER_ID              fallback release certificate name in --release mode
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
release=0
target=
identifier=com.dracua.daemon

while [ $# -gt 0 ]; do
  case "$1" in
    --release) release=1; shift ;;
    -*) echo "unknown option: $1" >&2; exit 1 ;;
    *)
      [ -z "$target" ] || { echo "unexpected extra argument: $1" >&2; exit 1; }
      target=$1
      shift ;;
  esac
done
[ -n "$target" ] || target=$root/dracua

if [ "$release" -eq 1 ]; then
  identity=${DRACUA_CODESIGN_IDENTITY:-${DRACUA_SIGN_IDENTITY:-${DEVELOPER_ID:-}}}
  if [ -z "$identity" ] || [ "$identity" = - ]; then
    echo "--release needs DRACUA_CODESIGN_IDENTITY, DRACUA_SIGN_IDENTITY, or DEVELOPER_ID, the name of a signing certificate" >&2
    exit 1
  fi
else
  identity=${DRACUA_SIGN_IDENTITY:-Dracua Local Signing}
fi

[ -e "$target" ] || { echo "nothing to sign at $target; run ffi/macos/build.sh first" >&2; exit 1; }

# This lists names only. It reads no private material.
identities=$(security find-identity -p codesigning)
if ! grep -qF "\"$identity\"" <<< "$identities"; then
  if [ "$release" -eq 1 ]; then
    echo "No release code-signing certificate named \"$identity\" is installed. Nothing was signed." >&2
    echo "Set DRACUA_CODESIGN_IDENTITY, DRACUA_SIGN_IDENTITY, or DEVELOPER_ID to an installed Developer ID Application certificate." >&2
  else
    cat >&2 <<HELP
No code-signing certificate named "$identity" is installed. Nothing was signed.

Create it once, by hand, on this Mac:
  1. Open Keychain Access.
  2. Choose Keychain Access > Certificate Assistant > Create a Certificate.
  3. Name: $identity
     Identity Type: Self-Signed Root
     Certificate Type: Code Signing
  4. Click Create, and then run this script again.

To use another certificate, set DRACUA_SIGN_IDENTITY to its exact name.
Keep the certificate: a new one makes macOS ask for every permission again.
HELP
  fi
  exit 1
fi

if [ "$release" -eq 1 ]; then
  codesign --force --timestamp --options runtime --sign "$identity" --identifier "$identifier" "$target"
else
  codesign --force --timestamp=none --sign "$identity" --identifier "$identifier" "$target"
fi
codesign --verify --strict "$target"

requirement=$(codesign -d -r- "$target" 2>&1)
if grep -q 'cdhash' <<< "$requirement"; then
  echo "signature is tied to this one build (cdhash), so permissions would not survive: $requirement" >&2
  exit 1
fi
if ! grep -q 'certificate leaf' <<< "$requirement"; then
  echo "signature does not name a certificate leaf: $requirement" >&2
  exit 1
fi
echo "signed $target as $identifier with \"$identity\""
