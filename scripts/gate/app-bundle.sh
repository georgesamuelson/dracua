#!/usr/bin/env bash
# G4-APP-BUNDLE: Dracua.app has no outside dependency and no automation code, its Swift tests pass, and it
# builds into a correctly laid out and signed bundle. It never opens the app. The text checks come first,
# because they take no time. Then the tests and the bundle build run side by side, in separate folders.
set -euo pipefail
cd "$(dirname "$0")/../.."

APP=apps/Dracua
PLIST=$APP/Resources/Info.plist
BUILD=$APP/Scripts/build-app.sh
ICON_SCRIPT=$APP/Scripts/make-icon.swift
XCODE=/Applications/Xcode.app/Contents/Developer

fail() { echo "$1"; exit 1; }

for f in "$APP/Package.swift" "$PLIST" "$APP/Resources/Dracua.entitlements" "$BUILD" "$ICON_SCRIPT"; do
  [ -f "$f" ] || fail "missing $f"
done

# 1. The source, without building anything.
plist() {
  if [ "$(uname -s 2>/dev/null || echo unknown)" = "Darwin" ]; then
    plutil -extract "$2" raw "$1" 2>/dev/null || true
  else
    python3 - "$1" "$2" <<'PYEOF' 2>/dev/null || true
import plistlib, sys
with open(sys.argv[1], "rb") as f:
    data = plistlib.load(f)
val = data.get(sys.argv[2])
if isinstance(val, bool):
    print("true" if val else "false")
elif val is not None:
    print(val)
PYEOF
  fi
}
check_plist() { # FILE
  [ "$(plist "$1" CFBundleIdentifier)" = com.dracua.app ] || fail "$1: CFBundleIdentifier must be com.dracua.app"
  [ "$(plist "$1" CFBundleExecutable)" = Dracua ] || fail "$1: CFBundleExecutable must be Dracua"
  [ "$(plist "$1" CFBundleIconFile)" = Dracua ] || fail "$1: CFBundleIconFile must be Dracua"
  [ "$(plist "$1" LSUIElement)" = true ] || fail "$1: LSUIElement must be true"
}
check_plist "$PLIST"
if hits=$(grep -nE '\.(package|product|binaryTarget|plugin)[[:space:]]*\(' "$APP/Package.swift"); then
  fail "Package.swift has an outside dependency: $(head -1 <<< "$hits")"
fi
if hits=$(grep -rnE 'AXUIElement|CGEventPost|SLPS|\.post(ToPid)?[[:space:]]*\([[:space:]]*(tap:|[A-Za-z_]*[Pp]id)|CGEventTapCreate|\.tapCreate' "$APP/Sources" "$ICON_SCRIPT"); then
  fail "the app must hold no automation code: $(head -1 <<< "$hits")"
fi
if grep -nF -- '--deep' "$BUILD"; then fail "$BUILD must sign from the inside out, never with --deep"; fi
if grep -nF 'Contents/MacOS/dracua' "$BUILD"; then fail "$BUILD must put the command line in Contents/Helpers"; fi

CODESIGN_SH=ffi/macos/codesign.sh
[ -f "$CODESIGN_SH" ] || fail "missing $CODESIGN_SH"

if [ "$(uname -s 2>/dev/null || echo unknown)" != "Darwin" ]; then
  grep -qF 'Contents/Helpers/dracua' "$BUILD" || fail "$BUILD must install Contents/Helpers/dracua"
  grep -qF -- '--options runtime' "$BUILD" || fail "$BUILD missing hardened runtime (--options runtime)"
  grep -qF 'xcrun stapler staple' "$BUILD" || fail "$BUILD missing xcrun stapler staple"
  grep -qF -- '--options runtime' "$CODESIGN_SH" || fail "$CODESIGN_SH missing hardened runtime (--options runtime)"
  grep -qF -- '--timestamp' "$CODESIGN_SH" || fail "$CODESIGN_SH missing --timestamp"
  grep -qF 'security find-identity' "$CODESIGN_SH" || fail "$CODESIGN_SH missing security find-identity"
  echo "static bundle, Info.plist, automation-free, and codesign checks passed (non-Darwin; Swift/bundle build skipped)"
  exit 0
fi

TMP_SCRATCH=$(mktemp -d)
trap 'rm -rf "$TMP_SCRATCH"' EXIT

# A tiny stand-in for the command line, so the inner signature is checked even when ./dracua is not built.
echo 'int main(void) { return 0; }' > "$TMP_SCRATCH/stub.c"
clang "$TMP_SCRATCH/stub.c" -o "$TMP_SCRATCH/stub"

# 2. Deterministic Tier 1 release signing, notarization, and archive checks via fake shims.
# Runs before Swift compilation so regressions fail fast with zero Keychain reads and zero network calls.
CODESIGN_SH=ffi/macos/codesign.sh
[ -f "$CODESIGN_SH" ] || fail "missing $CODESIGN_SH"

FAKE_BIN=$TMP_SCRATCH/fake-bin
FAKE_SWIFT_BIN=$TMP_SCRATCH/fake-swift-bin
FAKE_ICNS=$TMP_SCRATCH/fake.icns
FAKE_LOG=$TMP_SCRATCH/fake.log
FAKE_ID="Developer ID Application: Test Signer (FAKE000000)"
FAKE_PROFILE="dracua-test-profile"
mkdir -p "$FAKE_BIN" "$FAKE_SWIFT_BIN"
cp "$TMP_SCRATCH/stub" "$FAKE_SWIFT_BIN/DracuaApp"
printf 'icns\0\0\0\010' > "$FAKE_ICNS"

cat > "$FAKE_BIN/codesign" <<'SHIM'
#!/usr/bin/env bash
set -euo pipefail
printf 'codesign %s\n' "$*" >> "$FAKE_LOG"
case "${1:-}" in
  -d)
    echo 'designated => identifier "com.dracua.app" and anchor apple generic and certificate leaf[subject.OU] = "FAKE000000"'
    ;;
  --verify | --force)
    target="${@: -1}"
    [ -e "$target" ] || { echo "fake codesign: missing target $target" >&2; exit 1; }
    ;;
  *)
    echo "fake codesign: unexpected args: $*" >&2
    exit 1
    ;;
esac
SHIM

cat > "$FAKE_BIN/xcrun" <<'SHIM'
#!/usr/bin/env bash
set -euo pipefail
printf 'xcrun %s\n' "$*" >> "$FAKE_LOG"
case "${1:-}:${2:-}" in
  notarytool:submit)
    zip=${3:-}
    [ -s "$zip" ] || { echo "fake xcrun: missing zip $zip" >&2; exit 1; }
    has_profile=0
    has_wait=0
    shift 3
    while [ $# -gt 0 ]; do
      case "$1" in
        --keychain-profile)
          [ -n "${2:-}" ] || { echo "fake xcrun: empty keychain profile" >&2; exit 1; }
          has_profile=1; shift 2 ;;
        --wait) has_wait=1; shift ;;
        *) shift ;;
      esac
    done
    [ "$has_profile" -eq 1 ] && [ "$has_wait" -eq 1 ] || { echo "fake xcrun: missing --keychain-profile or --wait" >&2; exit 1; }
    ;;
  stapler:staple | stapler:validate)
    [ -d "${3:-}" ] || { echo "fake xcrun: missing bundle ${3:-}" >&2; exit 1; }
    ;;
  *)
    echo "fake xcrun: unexpected args: $*" >&2
    exit 1
    ;;
esac
SHIM

cat > "$FAKE_BIN/spctl" <<'SHIM'
#!/usr/bin/env bash
set -euo pipefail
printf 'spctl %s\n' "$*" >> "$FAKE_LOG"
target="${@: -1}"
[ -d "$target" ] || { echo "fake spctl: missing bundle $target" >&2; exit 1; }
SHIM

cat > "$FAKE_BIN/ditto" <<'SHIM'
#!/usr/bin/env bash
set -euo pipefail
printf 'ditto %s\n' "$*" >> "$FAKE_LOG"
exec /usr/bin/ditto "$@"
SHIM

cat > "$FAKE_BIN/security" <<'SHIM'
#!/usr/bin/env bash
set -euo pipefail
printf 'security %s\n' "$*" >> "$FAKE_LOG"
printf '  1) 0000000000000000000000000000000000000000 "Developer ID Application: Test Signer (FAKE000000)"\n'
printf '     1 valid identities found\n'
SHIM

cat > "$FAKE_BIN/shasum" <<'SHIM'
#!/usr/bin/env bash
set -euo pipefail
printf 'shasum %s\n' "$*" >> "$FAKE_LOG"
for arg in "$@"; do
  case "$arg" in
    /*) echo "fake shasum: absolute path forbidden: $arg" >&2; exit 1 ;;
  esac
done
exec /usr/bin/shasum "$@"
SHIM

cat > "$FAKE_BIN/swift" <<'SHIM'
#!/usr/bin/env bash
set -euo pipefail
printf 'swift %s\n' "$*" >> "$FAKE_LOG"
if [ "${1:-}" = build ]; then
  for arg in "$@"; do
    if [ "$arg" = --show-bin-path ]; then
      printf '%s\n' "$FAKE_SWIFT_BIN"
      exit 0
    fi
  done
  exit 0
fi
case "${1:-}" in
  *make-icon.swift)
    cp "$FAKE_ICNS" "$2"
    exit 0
    ;;
esac
echo "fake swift: unexpected args: $*" >&2
exit 1
SHIM

chmod +x "$FAKE_BIN"/*

run_fake() { # ENV/CMD...
  env -u DRACUA_CODESIGN_IDENTITY -u DRACUA_SIGN_IDENTITY -u DEVELOPER_ID -u DRACUA_NOTARY_PROFILE \
    PATH="$FAKE_BIN:$PATH" FAKE_LOG="$FAKE_LOG" FAKE_SWIFT_BIN="$FAKE_SWIFT_BIN" FAKE_ICNS="$FAKE_ICNS" "$@"
}

expect_fail() { # LABEL CMD...
  local label=$1; shift
  if "$@" > "$TMP_SCRATCH/expect-fail.log" 2>&1; then
    fail "expected failure did not happen: $label"
  fi
}

line_of_re() { # FILE REGEX
  { grep -nE -- "$2" "$1" || true; } | head -1 | cut -d: -f1
}

REL_BUNDLE=$TMP_SCRATCH/ReleaseDracua.app
ARCHIVE_DIR=$TMP_SCRATCH/release-archives

# Fail-closed validation checks.
: > "$FAKE_LOG"
expect_fail "--notarize without --release" \
  run_fake DRACUA_NOTARY_PROFILE="$FAKE_PROFILE" bash "$BUILD" --notarize --output "$REL_BUNDLE" --cli-bin "$TMP_SCRATCH/stub"
expect_fail "--notarize without DRACUA_NOTARY_PROFILE" \
  run_fake DEVELOPER_ID="$FAKE_ID" bash "$BUILD" --release --notarize --output "$REL_BUNDLE" --cli-bin "$TMP_SCRATCH/stub"
expect_fail "--release without identity" \
  run_fake bash "$BUILD" --release --output "$REL_BUNDLE" --cli-bin "$TMP_SCRATCH/stub"
expect_fail "--release with ad-hoc '-' DEVELOPER_ID" \
  run_fake DEVELOPER_ID="-" bash "$BUILD" --release --output "$REL_BUNDLE" --cli-bin "$TMP_SCRATCH/stub"
expect_fail "--release with ad-hoc '-' DRACUA_CODESIGN_IDENTITY" \
  run_fake DRACUA_CODESIGN_IDENTITY="-" DEVELOPER_ID="$FAKE_ID" bash "$BUILD" --release --output "$REL_BUNDLE" --cli-bin "$TMP_SCRATCH/stub"
expect_fail "--archive-dir without --version" \
  run_fake DEVELOPER_ID="$FAKE_ID" bash "$BUILD" --release --archive-dir "$ARCHIVE_DIR" --output "$REL_BUNDLE" --cli-bin "$TMP_SCRATCH/stub"
expect_fail "--version with path traversal" \
  run_fake DEVELOPER_ID="$FAKE_ID" bash "$BUILD" --release --archive-dir "$ARCHIVE_DIR" --version "../v0.1.1" --output "$REL_BUNDLE" --cli-bin "$TMP_SCRATCH/stub"
expect_fail "--version with slash" \
  run_fake DEVELOPER_ID="$FAKE_ID" bash "$BUILD" --release --archive-dir "$ARCHIVE_DIR" --version "v0.1.1/bad" --output "$REL_BUNDLE" --cli-bin "$TMP_SCRATCH/stub"
[ ! -s "$FAKE_LOG" ] || fail "fail-closed checks must exit before invoking external tools"

# Full release + notarize + archive staging with DEVELOPER_ID fallback.
: > "$FAKE_LOG"
run_fake DEVELOPER_ID="$FAKE_ID" DRACUA_NOTARY_PROFILE="$FAKE_PROFILE" \
  bash "$BUILD" --release --notarize --archive-dir "$ARCHIVE_DIR" --version "v0.1.1" \
    --output "$REL_BUNDLE" --cli-bin "$TMP_SCRATCH/stub" > "$TMP_SCRATCH/rel-build.log" 2>&1 \
  || { tail -20 "$TMP_SCRATCH/rel-build.log"; fail "release + notarize + archive build failed"; }

grep -qE '^swift build .* -c release$' "$FAKE_LOG" || fail "release build did not invoke swift build -c release"

cli_sign=$({ grep -nE '^codesign --force .*Contents/Helpers/dracua$' "$FAKE_LOG" || true; } | head -1)
mac_sign=$({ grep -nE '^codesign --force .*Contents/MacOS/Dracua$' "$FAKE_LOG" || true; } | head -1)
app_sign=$({ grep -nE '^codesign --force .*/Dracua\.app$' "$FAKE_LOG" || true; } | head -1)
[ -n "$cli_sign" ] || fail "missing release codesign for Contents/Helpers/dracua"
[ -n "$mac_sign" ] || fail "missing release codesign for Contents/MacOS/Dracua"
[ -n "$app_sign" ] || fail "missing release codesign for Dracua.app"

for entry in "$cli_sign" "$mac_sign" "$app_sign"; do
  grep -qF -- '--timestamp' <<< "$entry" || fail "missing --timestamp on release signing: $entry"
  grep -qF -- '--options runtime' <<< "$entry" || fail "missing hardened runtime on release signing: $entry"
  grep -qF -- "--sign $FAKE_ID" <<< "$entry" || fail "wrong signing identity on release signing: $entry"
done
grep -qF -- '--identifier com.dracua.daemon' <<< "$cli_sign" || fail "missing daemon identifier on helper signing"

ln_cli=${cli_sign%%:*}
ln_mac=${mac_sign%%:*}
ln_app=${app_sign%%:*}
[ "$ln_cli" -lt "$ln_mac" ] && [ "$ln_mac" -lt "$ln_app" ] \
  || fail "release signing was not strictly inside-out (helper=$ln_cli appbin=$ln_mac bundle=$ln_app)"

ln_nzip=$(line_of_re "$FAKE_LOG" '^ditto -c -k --keepParent .*/Dracua\.app .*/notarize\.zip$')
ln_notary=$(line_of_re "$FAKE_LOG" "^xcrun notarytool submit .*/notarize\\.zip --keychain-profile $FAKE_PROFILE --wait$")
ln_staple=$(line_of_re "$FAKE_LOG" '^xcrun stapler staple .*/Dracua\.app$')
ln_validate=$(line_of_re "$FAKE_LOG" '^xcrun stapler validate .*/Dracua\.app$')
ln_spctl=$(line_of_re "$FAKE_LOG" '^spctl --assess --type execute --verbose=2 .*/Dracua\.app$')
ln_azip=$(line_of_re "$FAKE_LOG" "^ditto -c -k --keepParent .*Dracua-v0\\.1\\.1-macos-arm64\\.zip$")

[ -n "$ln_nzip" ] || fail "missing ditto notarization zip step"
[ -n "$ln_notary" ] || fail "missing xcrun notarytool submit step"
[ -n "$ln_staple" ] || fail "missing xcrun stapler staple step"
[ -n "$ln_validate" ] || fail "missing xcrun stapler validate step"
[ -n "$ln_spctl" ] || fail "missing spctl --assess step"
[ -n "$ln_azip" ] || fail "missing release archive ditto zip step"
[ "$ln_app" -lt "$ln_nzip" ] && [ "$ln_nzip" -lt "$ln_notary" ] && [ "$ln_notary" -lt "$ln_staple" ] \
  && [ "$ln_staple" -lt "$ln_validate" ] && [ "$ln_validate" -lt "$ln_spctl" ] && [ "$ln_spctl" -lt "$ln_azip" ] \
  || fail "notarization, stapling, spctl, and archive steps ran out of order"

[ -s "$ARCHIVE_DIR/Dracua-v0.1.1-macos-arm64.zip" ] || fail "missing Dracua-v0.1.1-macos-arm64.zip"
[ -s "$ARCHIVE_DIR/dracua-v0.1.1-macos-arm64.tar.gz" ] || fail "missing dracua-v0.1.1-macos-arm64.tar.gz"
[ "$(tar -tzf "$ARCHIVE_DIR/dracua-v0.1.1-macos-arm64.tar.gz")" = dracua ] \
  || fail "CLI release tarball must contain only basename dracua"
[ -s "$ARCHIVE_DIR/SHA256SUMS.txt" ] || fail "missing SHA256SUMS.txt"
[ "$(wc -l < "$ARCHIVE_DIR/SHA256SUMS.txt" | tr -d ' ')" = 2 ] || fail "SHA256SUMS.txt must list both archives"
! grep -q '/' "$ARCHIVE_DIR/SHA256SUMS.txt" || fail "SHA256SUMS.txt must use basenames only"
grep -qF '  Dracua-v0.1.1-macos-arm64.zip' "$ARCHIVE_DIR/SHA256SUMS.txt" || fail "SHA256SUMS.txt missing app zip entry"
grep -qF '  dracua-v0.1.1-macos-arm64.tar.gz' "$ARCHIVE_DIR/SHA256SUMS.txt" || fail "SHA256SUMS.txt missing cli tar.gz entry"
(cd "$ARCHIVE_DIR" && /usr/bin/shasum -a 256 -c SHA256SUMS.txt > /dev/null) || fail "SHA256SUMS.txt verification failed"

# Standalone CLI release signing checks (ffi/macos/codesign.sh --release).
expect_fail "codesign.sh --release without identity" \
  run_fake bash "$CODESIGN_SH" --release "$TMP_SCRATCH/stub"
expect_fail "codesign.sh --release with ad-hoc '-' DEVELOPER_ID" \
  run_fake DEVELOPER_ID="-" bash "$CODESIGN_SH" --release "$TMP_SCRATCH/stub"

: > "$FAKE_LOG"
run_fake DEVELOPER_ID="$FAKE_ID" bash "$CODESIGN_SH" --release "$TMP_SCRATCH/stub" > "$TMP_SCRATCH/cli-sign.log" 2>&1 \
  || { cat "$TMP_SCRATCH/cli-sign.log"; fail "codesign.sh --release failed"; }
grep -qF 'security find-identity -p codesigning' "$FAKE_LOG" || fail "codesign.sh --release did not check signing identities"
grep -qF -- "codesign --force --timestamp --options runtime --sign $FAKE_ID --identifier com.dracua.daemon $TMP_SCRATCH/stub" "$FAKE_LOG" \
  || fail "codesign.sh --release did not sign with --timestamp --options runtime"
grep -qF -- "codesign --verify --strict $TMP_SCRATCH/stub" "$FAKE_LOG" || fail "codesign.sh --release did not verify signature"

: > "$FAKE_LOG"
run_fake DRACUA_SIGN_IDENTITY="$FAKE_ID" bash "$CODESIGN_SH" "$TMP_SCRATCH/stub" > "$TMP_SCRATCH/cli-local.log" 2>&1 \
  || { cat "$TMP_SCRATCH/cli-local.log"; fail "codesign.sh local mode failed"; }
grep -qF -- "codesign --force --timestamp=none --sign $FAKE_ID --identifier com.dracua.daemon $TMP_SCRATCH/stub" "$FAKE_LOG" \
  || fail "codesign.sh local mode did not preserve --timestamp=none signing"

# 3. The Swift tests and the real ad-hoc bundle.
run_tests() {
  if [ -d "$XCODE" ]; then
    DEVELOPER_DIR=$XCODE swift test --package-path "$APP" --scratch-path "$TMP_SCRATCH/tests"
  else
    swift test --package-path "$APP" --scratch-path "$TMP_SCRATCH/tests" \
      -Xswiftc -plugin-path -Xswiftc /Library/Developer/CommandLineTools/usr/lib/swift/host/plugins/testing
  fi
}
run_tests > "$TMP_SCRATCH/tests.log" 2>&1 &
tests=$!

built=0
BUNDLE=$TMP_SCRATCH/Dracua.app
bash "$BUILD" --output "$BUNDLE" --cli-bin "$TMP_SCRATCH/stub" --scratch-path "$TMP_SCRATCH/build" > "$TMP_SCRATCH/build.log" 2>&1 || built=$?

# Wait for the tests before any exit, so nothing is still writing when the folder is removed.
tested=0
wait "$tests" || tested=$?
[ "$tested" -eq 0 ] || { grep -E '✘|error:|Fatal' "$TMP_SCRATCH/tests.log" | head -20 || true; fail "Swift tests failed"; }
count=$(sed -nE 's/.*Test run with ([1-9][0-9]*) tests?.* passed.*/\1/p' "$TMP_SCRATCH/tests.log" | tail -1)
[ -n "$count" ] || fail "Swift Testing reported no passing test"
[ "$built" -eq 0 ] || { tail -20 "$TMP_SCRATCH/build.log"; fail "$BUILD failed"; }

# 4. The finished bundle. Names are compared as text, because this disk may ignore case.
check_plist "$BUNDLE/Contents/Info.plist"
[ "$(ls "$BUNDLE/Contents/MacOS")" = Dracua ] || fail "Contents/MacOS must hold only Dracua"
[ "$(ls "$BUNDLE/Contents/Helpers")" = dracua ] || fail "Contents/Helpers must hold only dracua"
ICNS=$BUNDLE/Contents/Resources/Dracua.icns
[ -s "$ICNS" ] || fail "missing or empty Contents/Resources/Dracua.icns"
[ "$(head -c 4 "$ICNS")" = icns ] || fail "Contents/Resources/Dracua.icns lacks Apple icns magic"
for signed in "$BUNDLE/Contents/Helpers/dracua" "$BUNDLE"; do
  codesign --verify --strict "$signed" 2> "$TMP_SCRATCH/sign.log" || { cat "$TMP_SCRATCH/sign.log"; fail "bad signature: ${signed#"$TMP_SCRATCH/"}"; }
done

echo "$count Swift tests passed, no outside dependency or automation code, ad-hoc bundle verifies, and Tier 1 release signing/notarize/archive shims pass"
