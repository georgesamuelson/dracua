#!/usr/bin/env bash
# Signs one binary or bundle with a long-lived certificate, so macOS keeps its permissions
# from one build to the next. Sign inner binaries first and the bundle last.
# Usage: ffi/macos/codesign.sh [target]     (default: ./dracua at the repository root)
#   DRACUA_SIGN_IDENTITY   certificate name (default: Dracua Local Signing)
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
target=${1:-$root/dracua}
identity=${DRACUA_SIGN_IDENTITY:-Dracua Local Signing}
identifier=com.dracua.daemon

[ -e "$target" ] || { echo "nothing to sign at $target; run ffi/macos/build.sh first" >&2; exit 1; }

# This lists names only. It reads no private material.
identities=$(security find-identity -p codesigning)
if ! grep -qF "\"$identity\"" <<< "$identities"; then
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
  exit 1
fi

codesign --force --timestamp=none --sign "$identity" --identifier "$identifier" "$target"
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
