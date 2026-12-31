#!/usr/bin/env bash
# Builds and signs Dracua.app, from the innermost program out to the bundle.
# Usage: apps/Dracua/Scripts/build-app.sh [--output <path>] [--cli-bin <path>] [--release] [--notarize] [--archive-dir <dir>] [--version <ver>] [--scratch-path <path>]
#   --output        where the bundle goes (default: build/Dracua.app)
#   --cli-bin       the dracua command line to put inside (default: ./dracua, when it is there)
#   --release       sign with DRACUA_CODESIGN_IDENTITY (or DEVELOPER_ID) and the hardened runtime
#   --notarize      submit to notarytool with DRACUA_NOTARY_PROFILE, staple, and assess with spctl (requires --release)
#   --archive-dir   stage release archives and SHA256SUMS.txt into this directory (requires --version)
#   --version       safe version label for release archives (for example, v0.1.1 or 0.1.1)
#   --scratch-path  where Swift builds (default: a temporary folder, removed at the end)
set -euo pipefail

root=$(cd "$(dirname "$0")/../../.." && pwd)
pkg=$root/apps/Dracua
output=$root/build/Dracua.app
cli=
scratch=
release=0
notarize=0
archive_dir=
version=

fail() { echo "$1" >&2; exit 1; }

while [ $# -gt 0 ]; do
  case "$1" in
    --release) release=1; shift ;;
    --notarize) notarize=1; shift ;;
    --output | --cli-bin | --scratch-path | --archive-dir | --version)
      [ -n "${2:-}" ] || fail "$1 needs a value"
      case "$1" in
        --output) output=$2 ;;
        --cli-bin) cli=$2 ;;
        --scratch-path) scratch=$2 ;;
        --archive-dir) archive_dir=$2 ;;
        --version) version=$2 ;;
      esac
      shift 2 ;;
    *) fail "unknown option: $1" ;;
  esac
done

if [ -n "$cli" ]; then
  [ -f "$cli" ] && [ -x "$cli" ] || fail "no program at $cli"
elif [ -f "$root/dracua" ] && [ -x "$root/dracua" ]; then
  cli=$root/dracua
fi

if [ -n "$version" ]; then
  case "$version" in
    -* | .* | */* | *..* | *[!A-Za-z0-9._+-]*)
      fail "--version must be a safe version label (for example, v0.1.1 or 0.1.1)" ;;
  esac
fi

if [ -n "$archive_dir" ] && [ -z "$version" ]; then
  fail "--archive-dir requires --version"
fi

identity=-
if [ "$release" -eq 1 ]; then
  identity=${DRACUA_CODESIGN_IDENTITY:-${DEVELOPER_ID:-}}
  [ -n "$identity" ] && [ "$identity" != - ] || fail "--release needs DRACUA_CODESIGN_IDENTITY or DEVELOPER_ID, the name of a signing certificate"
fi

if [ "$notarize" -eq 1 ]; then
  [ "$release" -eq 1 ] || fail "--notarize requires --release"
  [ -n "${DRACUA_NOTARY_PROFILE:-}" ] || fail "--notarize needs DRACUA_NOTARY_PROFILE, the name of a notarytool keychain profile"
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

if [ "$notarize" -eq 1 ]; then
  ditto -c -k --keepParent "$app" "$work/notarize.zip"
  xcrun notarytool submit "$work/notarize.zip" --keychain-profile "$DRACUA_NOTARY_PROFILE" --wait
  xcrun stapler staple "$app"
  xcrun stapler validate "$app"
  spctl --assess --type execute --verbose=2 "$app"
fi

mkdir -p "$(dirname "$output")"
rm -rf "$output"
mv "$app" "$output"
codesign --verify --strict "$output"

if [ -n "$archive_dir" ]; then
  mkdir -p "$archive_dir"
  archive_dir=$(cd "$archive_dir" && pwd)
  app_zip="Dracua-${version}-macos-arm64.zip"
  rm -f "$archive_dir/$app_zip"
  ditto -c -k --keepParent "$output" "$archive_dir/$app_zip"
  archives=("$app_zip")
  if [ -n "$cli" ]; then
    cli_tar="dracua-${version}-macos-arm64.tar.gz"
    rm -f "$archive_dir/$cli_tar"
    tar -C "$output/Contents/Helpers" -czf "$archive_dir/$cli_tar" dracua
    archives+=("$cli_tar")
  fi
  (cd "$archive_dir" && shasum -a 256 "${archives[@]}") > "$archive_dir/SHA256SUMS.txt"
  echo "staged release archives in $archive_dir"
fi

[ -n "$cli" ] || echo "note: no dracua command line was found, so this app has no daemon inside it"
[ "$release" -eq 1 ] || echo "DEV ONLY: signed ad hoc, so macOS forgets its permissions after each build. Do not share this app."
echo "built $output"
