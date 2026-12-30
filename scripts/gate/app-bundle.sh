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
plist() { plutil -extract "$2" raw "$1" 2>/dev/null || true; }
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

# 2. The tests and the bundle.
TMP_SCRATCH=$(mktemp -d)
trap 'rm -rf "$TMP_SCRATCH"' EXIT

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

# A tiny stand-in for the command line, so the inner signature is checked even when ./dracua is not built.
echo 'int main(void) { return 0; }' > "$TMP_SCRATCH/stub.c"
clang "$TMP_SCRATCH/stub.c" -o "$TMP_SCRATCH/stub"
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

# 3. The finished bundle. Names are compared as text, because this disk may ignore case.
check_plist "$BUNDLE/Contents/Info.plist"
[ "$(ls "$BUNDLE/Contents/MacOS")" = Dracua ] || fail "Contents/MacOS must hold only Dracua"
[ "$(ls "$BUNDLE/Contents/Helpers")" = dracua ] || fail "Contents/Helpers must hold only dracua"
ICNS=$BUNDLE/Contents/Resources/Dracua.icns
[ -s "$ICNS" ] || fail "missing or empty Contents/Resources/Dracua.icns"
[ "$(head -c 4 "$ICNS")" = icns ] || fail "Contents/Resources/Dracua.icns lacks Apple icns magic"
for signed in "$BUNDLE/Contents/Helpers/dracua" "$BUNDLE"; do
  codesign --verify --strict "$signed" 2> "$TMP_SCRATCH/sign.log" || { cat "$TMP_SCRATCH/sign.log"; fail "bad signature: ${signed#"$TMP_SCRATCH/"}"; }
done

echo "$count Swift tests passed, no outside dependency or automation code, and the ad-hoc signed bundle verifies"
