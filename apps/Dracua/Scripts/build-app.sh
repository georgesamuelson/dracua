#!/usr/bin/env bash
# Builds and signs Dracua.app, from the innermost program out to the bundle.
# Usage: apps/Dracua/Scripts/build-app.sh [--output <path>] [--cli-bin <path>] [--release] [--scratch-path <path>]
#   --output        where the bundle goes (default: build/Dracua.app)
#   --cli-bin       the dracua command line to put inside (default: ./dracua, when it is there)
#   --release       sign with DRACUA_CODESIGN_IDENTITY and the hardened runtime
#   --scratch-path  where Swift builds (default: a temporary folder, removed at the end)
set -euo pipefail

root=$(cd "$(dirname "$0")/../../.." && pwd)
pkg=$root/apps/Dracua
output=$root/build/Dracua.app
cli=
scratch=
release=0

fail() { echo "$1" >&2; exit 1; }

while [ $# -gt 0 ]; do
  case "$1" in
    --release) release=1; shift ;;
    --output | --cli-bin | --scratch-path)
      [ -n "${2:-}" ] || fail "$1 needs a path"
      case "$1" in --output) output=$2 ;; --cli-bin) cli=$2 ;; *) scratch=$2 ;; esac
      shift 2 ;;
    *) fail "unknown option: $1" ;;
  esac
done

if [ -n "$cli" ]; then
  [ -f "$cli" ] && [ -x "$cli" ] || fail "no program at $cli"
elif [ -f "$root/dracua" ] && [ -x "$root/dracua" ]; then
  cli=$root/dracua
fi

identity=-
if [ "$release" -eq 1 ]; then
  identity=${DRACUA_CODESIGN_IDENTITY:-}
  [ -n "$identity" ] && [ "$identity" != - ] || fail "--release needs DRACUA_CODESIGN_IDENTITY, the name of a signing certificate"
fi

# Only a Dracua bundle may be replaced, never some other folder.
output=${output%/}
case "$output" in *.app) ;; *) fail "--output must end in .app" ;; esac
if [ -e "$output" ] || [ -L "$output" ]; then
  [ ! -L "$output" ] && [ "$(plutil -extract CFBundleIdentifier raw "$output/Contents/Info.plist" 2>/dev/null)" = com.dracua.app ] \
    || fail "$output exists and is not a Dracua bundle, so it was left alone"
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
[ -n "$scratch" ] || scratch=$work/swift

build=(swift build --package-path "$pkg" --scratch-path "$scratch" --product DracuaApp -c debug)
[ "$release" -eq 0 ] || build[${#build[@]}-1]=release
"${build[@]}"
bin=$("${build[@]}" --show-bin-path)

app=$work/Dracua.app
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$bin/DracuaApp" "$app/Contents/MacOS/Dracua"
cp "$pkg/Resources/Info.plist" "$app/Contents/Info.plist"
swift "$pkg/Scripts/make-icon.swift" "$app/Contents/Resources/Dracua.icns" "$work/icon-work"
if [ -n "$cli" ]; then
  # Not next to the app's own program: on a disk that ignores case, the two names are the same file.
  mkdir "$app/Contents/Helpers"
  cp "$cli" "$app/Contents/Helpers/dracua"
fi

sign() { # TARGET [CODESIGN OPTION...]
  local target=$1 requirement
  shift
  if [ "$release" -eq 1 ]; then
    codesign --force --timestamp --options runtime --entitlements "$pkg/Resources/Dracua.entitlements" --sign "$identity" "$@" "$target"
    # A requirement tied to one build would make macOS forget the permissions after every update.
    requirement=$(codesign -d -r- "$target" 2>&1)
    case "$requirement" in *cdhash*) fail "the signature of $target is tied to this one build (cdhash)" ;; esac
  else
    codesign --force --timestamp=none --sign - "$@" "$target"
  fi
  codesign --verify --strict "$target"
}

if [ -n "$cli" ]; then sign "$app/Contents/Helpers/dracua" --identifier com.dracua.daemon; fi
sign "$app/Contents/MacOS/Dracua"
sign "$app"

mkdir -p "$(dirname "$output")"
rm -rf "$output"
mv "$app" "$output"
codesign --verify --strict "$output"

[ -n "$cli" ] || echo "note: no dracua command line was found, so this app has no daemon inside it"
[ "$release" -eq 1 ] || echo "DEV ONLY: signed ad hoc, so macOS forgets its permissions after each build. Do not share this app."
echo "built $output"
