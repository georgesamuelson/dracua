#!/usr/bin/env bash
# Proves the gate can fail. Each case breaks one thing in a temporary copy of the repository and expects
# the matching helper to notice. Bad inputs are built here at run time, so none is ever committed.
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
ROOT=$PWD
UNAME_S=$(uname -s 2>/dev/null || echo unknown)
BLOOD_BIN="${BLOOD_BIN:-$(command -v blood 2>/dev/null || true)}"
if [ -z "$BLOOD_BIN" ] && [ -x "$HOME/.blood/bin/blood" ]; then BLOOD_BIN="$HOME/.blood/bin/blood"; fi
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
BAD=0
COUNT=0

sed_i() {
  if [ "$UNAME_S" = "Darwin" ]; then
    sed -i '' "$@"
  else
    sed -i "$@"
  fi
}

plist_rm() { # KEY FILE
  if [ "$UNAME_S" = "Darwin" ]; then
    plutil -remove "$1" "$2"
  else
    python3 -c 'import plistlib, sys; p=sys.argv[2]; d=plistlib.load(open(p,"rb")); d.pop(sys.argv[1],None); plistlib.dump(d,open(p,"wb"))' "$1" "$2"
  fi
}

plist_set() { # KEY VAL FILE
  if [ "$UNAME_S" = "Darwin" ]; then
    plutil -replace "$1" -string "$2" "$3"
  else
    python3 -c 'import plistlib, sys; p=sys.argv[3]; d=plistlib.load(open(p,"rb")); d[sys.argv[1]]=sys.argv[2]; plistlib.dump(d,open(p,"wb"))' "$1" "$2" "$3"
  fi
}

fresh() { # A clean copy with its own git index.
  rm -rf "$TMP/repo"
  mkdir "$TMP/repo"
  git -C "$ROOT" ls-files -co --exclude-standard -z | (cd "$ROOT" && tar --null -cf - -T -) | tar -xf - -C "$TMP/repo"
  cd "$TMP/repo" || exit 1
  git init -q -b main
}

passes() { # NAME COMMAND...
  local name=$1; shift
  COUNT=$((COUNT + 1))
  if "$@" > "$TMP/log" 2>&1; then echo "ok    clean copy passes: $name"; else echo "WRONG clean copy fails: $name: $(tail -1 "$TMP/log")"; BAD=$((BAD + 1)); fi
}

catches() { # NAME EXPECTED-TEXT COMMAND...
  local name=$1 text=$2; shift 2
  COUNT=$((COUNT + 1))
  if "$@" > "$TMP/log" 2>&1; then
    echo "WRONG not caught: $name"; BAD=$((BAD + 1))
  elif ! grep -qF -- "$text" "$TMP/log"; then
    echo "WRONG failed for another reason: $name: $(tail -1 "$TMP/log")"; BAD=$((BAD + 1))
  else
    echo "ok    caught: $name"
  fi
}

FFI="bash scripts/gate/ffi-macos.sh"
FFI_WIN="bash scripts/gate/ffi-windows.sh"
FFI_LINUX="bash scripts/gate/ffi-linux.sh"
CABI="bash scripts/gate/cabi-check.sh"
APP_BUNDLE="bash scripts/gate/app-bundle.sh"
SCHEMA="node scripts/gate/schema-check.mjs"
MCP_SCHEMA="node scripts/gate/mcp-schema-check.mjs"
TALLY="bash scripts/gate/tally-blood-tests.sh"
LIC="node scripts/gate/licenses.mjs"
SCAN="node scripts/gate/keyscan.mjs"
DOC="node scripts/gate/doc-hygiene.mjs --only"
SITE="node scripts/gate/site-check.mjs"

fresh
passes G2-FFI-MACOS $FFI
passes G2-FFI-WINDOWS $FFI_WIN
passes G2-FFI-LINUX $FFI_LINUX
passes G3-SCHEMA $SCHEMA
passes G3-MCP-SCHEMA $MCP_SCHEMA
if [ -n "$BLOOD_BIN" ]; then passes G4-CABI $CABI; fi
passes G4-APP-BUNDLE $APP_BUNDLE
passes X1-LICENSES $LIC
passes X2-KEYS $SCAN
for mode in us-english oxford hygiene stale; do passes "doc-hygiene $mode" $DOC $mode; done
passes S1-SITE $SITE

# G2
fresh; echo 'int32_t dracua_macos_extra(void);' >> ffi/macos/dracua_macos_abi.h
catches "header symbol with no implementation" "disagree on ABI symbols" $FFI
if [ "$UNAME_S" = "Darwin" ]; then
  fresh; echo 'int32_t dracua_macos_extra(void) { return 0; }' >> ffi/macos/dracua_macos_shim.m
  catches "shim symbol missing from the header" "disagree on ABI symbols" $FFI
else
  fresh; echo 'int32_t dracua_macos_extra(void) { return 0; }' >> ffi/macos/dracua_macos_stubs.c
  catches "stubs symbol missing from the header" "disagree on ABI symbols" $FFI
fi
fresh; echo 'typedef CFTypeRef dracua_ref;' >> ffi/macos/dracua_macos_abi.h
catches "Core Foundation type in the header" "leaks an Objective-C or Core Foundation name" $FFI
fresh; sed_i -E 's/ABI_VERSION [0-9]+$/ABI_VERSION 999/' ffi/macos/dracua_macos_abi.h
catches "ABI version drift" "ABI version differs" $FFI
if [ "$UNAME_S" = "Darwin" ]; then
  fresh; sed_i 's/if (slot->used) g_epoch++;//' ffi/macos/dracua_macos_shim.m
  catches "element ids that come back after a lost slot" "shim unit tests failed" $FFI
fi

# G2-FFI-WINDOWS
fresh; echo 'int32_t dracua_windows_extra(void);' >> ffi/windows/dracua_windows_abi.h
catches "Windows header symbol with no implementation" "disagree on ABI symbols" $FFI_WIN
fresh; sed_i 's|#include <stdint.h>|#include <stdint.h>\n#include <windows.h>|' ffi/windows/dracua_windows_abi.h
catches "windows.h leak in dracua_windows_abi.h" "may include only stddef.h and stdint.h" $FFI_WIN
fresh; echo 'typedef HWND dracua_win_handle;' >> ffi/windows/dracua_windows_abi.h
catches "Win32 HWND type leak in dracua_windows_abi.h" "leaks a Win32 or COM type" $FFI_WIN
fresh; sed_i -E 's/DRACUA_WINDOWS_ABI_VERSION [0-9]+$/DRACUA_WINDOWS_ABI_VERSION 999/' ffi/windows/dracua_windows_abi.h
catches "Windows ABI version drift" "ABI version differs" $FFI_WIN
fresh; sed_i 's/if (!separated) return 0;/if (!separated) return 1;/' ffi/windows/dracua_windows_core.c
catches "Windows multi-monitor overlap guard broken" "shim unit tests failed" $FFI_WIN
fresh; sed_i 's|#include <algorithm>|#include <algorithm>\n#include <windows.h>|' ffi/windows/dracua_windows_worker.hpp
catches "windows.h leak in dracua_windows_worker.hpp" "must contain zero Win32 or COM headers" $FFI_WIN
fresh; sed_i 's/if (!init_ok) request_shutdown();/if (0 \&\& !init_ok) request_shutdown();/' ffi/windows/dracua_windows_worker.hpp
catches "Windows worker slot stuck after failed COM setup" "worker unit tests failed" $FFI_WIN
fresh; sed_i 's|#include <windows.graphics.capture.h>|#include <winrt/Windows.Graphics.Capture.h>|' ffi/windows/dracua_windows_win32.cpp
catches "winrt header reintroduced in dracua_windows_win32.cpp" "must use pure COM/WRL instead of <winrt/*>" $FFI_WIN
fresh; sed_i 's/static int fits_i32(int64_t v) {/static int fits_i32(int64_t v) { void *vp = NULL; int *ip = vp; (void)ip;/' ffi/windows/dracua_windows_core.c
catches "C11-only implicit void* cast rejected by C++20 dual-compile" "cannot initialize a variable of type 'int *'" $FFI_WIN
fresh; sed_i 's/if (expected_pid > 0 && owner_pid != (uint32_t)expected_pid)/if (0 \&\& expected_pid > 0 \&\& owner_pid != (uint32_t)expected_pid)/' ffi/windows/dracua_windows_core.c
catches "Windows HWND owner PID check bypassed" "shim unit tests failed" $FFI_WIN

# G2-FFI-LINUX
fresh; echo 'int32_t dracua_linux_extra(void);' >> ffi/linux/dracua_linux_abi.h
catches "Linux header symbol with no implementation" "disagree on ABI symbols" $FFI_LINUX
fresh; sed_i 's|#include <stdint.h>|#include <stdint.h>\n#include <X11/Xlib.h>|' ffi/linux/dracua_linux_abi.h
catches "X11 header leak in dracua_linux_abi.h" "may include only stddef.h and stdint.h" $FFI_LINUX
fresh; sed_i 's|#include <stdint.h>|#include <stdint.h>\n#include <dbus/dbus.h>|' ffi/linux/dracua_linux_abi.h
catches "D-Bus header leak in dracua_linux_abi.h" "may include only stddef.h and stdint.h" $FFI_LINUX
fresh; sed_i -E 's/^#define DRACUA_LINUX_ABI_VERSION [0-9]+$/#define DRACUA_LINUX_ABI_VERSION 999/' ffi/linux/dracua_linux_abi.h
catches "Linux ABI version drift" "ABI version differs" $FFI_LINUX
fresh; sed_i 's/if (within_sensitive != 0)/if (0 \&\& within_sensitive != 0)/' ffi/linux/dracua_linux_core.c
catches "Linux sensitive descendant redaction bypass" "shim unit tests failed" $FFI_LINUX
fresh; sed_i 's/^#define DRACUA_LINUX_ATSPI_ROLE_PASSWORD_TEXT 40u$/#define DRACUA_LINUX_ATSPI_ROLE_PASSWORD_TEXT 26u/' ffi/linux/dracua_linux_abi.h
catches "Linux AT-SPI2 password role drift to icon (26u)" "shim unit tests failed" $FFI_LINUX
fresh; sed_i 's/if (active_win != target)/if (0 \&\& active_win != target)/' ffi/linux/dracua_linux_posix.c
catches "Linux XTest focus verification bypass" "posix mock tests failed" $FFI_LINUX
fresh; sed_i 's/if (arc == 0 && ap != NULL && af == 32 && an >= 1ul && g_x11_last_error == 0)/if (arc == 0 \&\& ap != NULL \&\& an >= 1ul \&\& g_x11_last_error == 0)/' ffi/linux/dracua_linux_posix.c
catches "Linux _NET_ACTIVE_WINDOW 32-bit format check removal" "posix mock tests failed" $FFI_LINUX
fresh; sed_i 's/if (g_dbus.loaded) {/if (0 \&\& g_dbus.loaded) {/' ffi/linux/dracua_linux_posix.c
catches "Linux doctor D-Bus probe branch disabled" "posix mock tests failed" $FFI_LINUX
fresh; printf '// ld_flags: $ORIGIN\n' >> ffi/linux/package.blood
catches "Linux \$ORIGIN linker flag leak" "must not use \$ORIGIN" $FFI_LINUX
fresh; sed_i 's/libs: \["dl", "pthread"\]/libs: ["dl", "pthread", "X11"]/' ffi/linux/package.blood
catches "Linux forbidden third-party lib link" "may link only dl and pthread" $FFI_LINUX
fresh; sed_i 's/ids\[count++\] = devs\[i\].deviceid;/(void)is_slave;/' ffi/linux/dracua_linux_posix.c
catches "Linux XTEST slave exclusion bypass" "posix mock tests failed" $FFI_LINUX
fresh; sed_i 's/if (sensitive) {/if (0 \&\& sensitive) {/' ffi/linux/dracua_linux_atspi.c
catches "Linux AT-SPI2 password redaction bypass" "posix mock tests failed" $FFI_LINUX
fresh; sed_i 's/if (ev == DRACUA_EI_EVENT_DEVICE_PAUSED)/if (0 \&\& ev == DRACUA_EI_EVENT_DEVICE_PAUSED)/' ffi/linux/dracua_linux_portal.c
catches "Linux EIS EI_EVENT_DEVICE_PAUSED bypass" "posix mock tests failed" $FFI_LINUX
fresh; sed_i 's/int prev_y = 0, prev_cb = 0, prev_cr = 0;/static int g_tsan_race_probe = 0; if (++g_tsan_race_probe < 0) return DRACUA_LINUX_ERR_INTERNAL; int prev_y = 0, prev_cb = 0, prev_cr = 0;/' ffi/linux/dracua_linux_capture.c
catches "Linux TSan catches concurrent data race in JPEG encoder" "posix mock TSan tests failed" $FFI_LINUX

# G3
fresh; sed_i 's|"https://github.com/georgesamuelson/dracua/contract/schema.json"|"https://example.invalid/schema.json"|' contract/schema.json
catches "broken schema \$id" "\$id must be https://github.com/georgesamuelson/dracua/contract/schema.json" $SCHEMA
fresh; sed_i 's|"#/\$defs/ActionRung"|"#/\$defs/MissingRungDef"|' contract/schema.json
catches "broken schema \$ref" "unresolved target" $SCHEMA
fresh; node -e 'const fs = require("node:fs"); const s = JSON.parse(fs.readFileSync("contract/schema.json","utf8")); s.$defs.TargetSelector.minProperties = 1; fs.writeFileSync("contract/schema.json", JSON.stringify(s, null, 2));'
catches "unsupported schema keyword" 'unsupported schema keyword "minProperties"' $SCHEMA
fresh; node -e 'const fs = require("node:fs"); const f = "contract/fixtures/valid/CapabilityManifest.default_background.json"; const d = JSON.parse(fs.readFileSync(f,"utf8")); delete d.allow_apps; fs.writeFileSync(f, JSON.stringify(d, null, 2));'
catches "valid fixture failing" "valid fixture failed" $SCHEMA
fresh; node -e 'const fs = require("node:fs"); const f = "contract/fixtures/invalid/CapabilityManifest.missing_required.json"; const d = JSON.parse(fs.readFileSync(f,"utf8")); d.data.allow_apps = ["com.apple.TextEdit"]; fs.writeFileSync(f, JSON.stringify(d, null, 2));'
catches "invalid fixture unexpectedly passing" "invalid fixture unexpectedly passed" $SCHEMA
fresh; node -e 'const fs = require("node:fs"); const f = "contract/fixtures/invalid/CapabilityManifest.missing_required.json"; const d = JSON.parse(fs.readFileSync(f,"utf8")); d.expect_fail.keyword = "enum"; fs.writeFileSync(f, JSON.stringify(d, null, 2));'
catches "invalid fixture failing for wrong reason" "failed for unexpected reason" $SCHEMA

# G3-MCP-SCHEMA
fresh; sed_i 's/"session_status"/"session_status","drifted_action"/' packages/mcp/catalog.blood
catches "drifted enum in MCP catalog" "length mismatch" $MCP_SCHEMA
fresh; node -e 'const fs = require("node:fs"); const f = "packages/mcp/catalog.blood"; const s = fs.readFileSync(f, "utf8"); fs.writeFileSync(f, s.replace("List, launch, and inspect", "x".repeat(2000) + " List, launch, and inspect"));'
catches "over-budget description in MCP catalog" "exceeds description budget" $MCP_SCHEMA

# G4-CABI
if [ -n "$BLOOD_BIN" ]; then
  fresh; echo 'int32_t dracua_missing_export(void);' >> include/dracua_abi.h
  catches "C ABI header symbol with no export" "disagree on ABI symbols" $CABI
  fresh; sed_i -E 's/^#define DRACUA_ABI_VERSION [0-9]+$/#define DRACUA_ABI_VERSION 999/' include/dracua_abi.h
  catches "C ABI version drift" "ABI version differs" $CABI
  fresh; sed_i 's|#include <stdint.h>|#include <stdint.h>\n#include <stdio.h>|' include/dracua_abi.h
  catches "disallowed header include in dracua_abi.h" "may include only stddef.h and stdint.h" $CABI
  fresh; sed_i 's/@export("dracua_redact_json")/@export("dracua_redact_json_renamed")/' packages/cabi/cabi.blood
  catches "C ABI export symbol mismatch" "disagree on ABI symbols" $CABI
fi

# G4-APP-BUNDLE
fresh; plist_rm LSUIElement apps/Dracua/Resources/Info.plist
catches "missing LSUIElement in the app's Info.plist" "LSUIElement must be true" $APP_BUNDLE
fresh; plist_rm CFBundleIconFile apps/Dracua/Resources/Info.plist
catches "missing CFBundleIconFile in the app's Info.plist" "CFBundleIconFile must be Dracua" $APP_BUNDLE
fresh; plist_set CFBundleIconFile WrongName apps/Dracua/Resources/Info.plist
catches "wrong CFBundleIconFile in the app's Info.plist" "CFBundleIconFile must be Dracua" $APP_BUNDLE
if [ "$UNAME_S" = "Darwin" ]; then
  # The icon exists only after the build, so these cases break it right after build-app.sh makes it.
  fresh; sed_i '/^swift .*make-icon\.swift/s|$|; rm "$app/Contents/Resources/Dracua.icns"|' apps/Dracua/Scripts/build-app.sh
  catches "missing Dracua.icns in the bundle" "missing or empty Contents/Resources/Dracua.icns" $APP_BUNDLE
  fresh; sed_i '/^swift .*make-icon\.swift/s|$|; printf "ic" > "$app/Contents/Resources/Dracua.icns"|' apps/Dracua/Scripts/build-app.sh
  catches "Dracua.icns cut off inside its magic bytes" "lacks Apple icns magic" $APP_BUNDLE
fi
fresh; echo 'let leaked: AXUIElement? = nil' >> apps/Dracua/Sources/DracuaAppCore/Support.swift
catches "automation API leaked into the app" "must hold no automation code" $APP_BUNDLE
fresh; sed_i 's/codesign --force --timestamp=none/codesign --force --deep --timestamp=none/' apps/Dracua/Scripts/build-app.sh
catches "--deep signing in build-app.sh" "never with --deep" $APP_BUNDLE
fresh; sed_i 's|Contents/Helpers/dracua|Contents/MacOS/dracua|' apps/Dracua/Scripts/build-app.sh
catches "command line placed next to the app's own program" "must put the command line in Contents/Helpers" $APP_BUNDLE
fresh; sed_i 's|^    targets: \[|    dependencies: [.package(url: "https://example.invalid/x", from: "1.0.0")],\n    targets: [|' apps/Dracua/Package.swift
catches "outside dependency in Package.swift" "has an outside dependency" $APP_BUNDLE
if [ "$UNAME_S" = "Darwin" ]; then
  fresh; sed_i 's/guard reply.count + (end ?? n) <=/guard end != nil || reply.count + n <=/' apps/Dracua/Sources/DracuaAppCore/DaemonClient.swift
  catches "failing Swift test (reply limit skipped on the last piece)" "Swift tests failed" $APP_BUNDLE
fi
fresh; sed_i 's/xcrun stapler staple/true/' apps/Dracua/Scripts/build-app.sh
catches "dropped stapler staple in build-app.sh" "missing xcrun stapler staple" $APP_BUNDLE
fresh; sed_i 's/--options runtime //' apps/Dracua/Scripts/build-app.sh
catches "dropped hardened runtime in build-app.sh" "missing hardened runtime" $APP_BUNDLE
if [ "$UNAME_S" = "Darwin" ]; then
  fresh; sed_i 's/--options runtime //' ffi/macos/codesign.sh
  catches "dropped hardened runtime in codesign.sh" "codesign.sh --release did not sign with --timestamp --options runtime" $APP_BUNDLE
else
  fresh; sed_i 's/--options runtime //' ffi/macos/codesign.sh
  catches "dropped hardened runtime in codesign.sh" "missing hardened runtime" $APP_BUNDLE
fi

# BLOOD-TESTS
printf 'ok listed=0 picked=1 executed=1 passed=1 failed=0 skipped=0 refused=0\n' > "$TMP/good.log"
passes "tally of a passing run" $TALLY "$TMP/good.log" 0
catches "nonzero exit with a passing summary" "exited 1" $TALLY "$TMP/good.log" 1
printf 'listed=0 picked=0 executed=0 passed=0 failed=0 skipped=0 refused=0\n' > "$TMP/none.log"
catches "zero tests" "no test passed" $TALLY "$TMP/none.log" 0
printf 'something else\n' > "$TMP/odd.log"
catches "missing summary" "printed no summary" $TALLY "$TMP/odd.log" 0

# X1
fresh; sed_i 's/deps: \[Dep/deps: [Dep { name: "outside.pkg" }, Dep/' packages/daemon/package.blood
catches "dependency outside the workspace" "is not a workspace member" $LIC
fresh; mkdir -p node_modules/copyleft; echo '{"name":"copyleft","version":"1.0.0","license":"GPL-3.0"}' > node_modules/copyleft/package.json
catches "copyleft npm package" "is not on the permissive list" $LIC
fresh; echo 'All rights reserved' > LICENSE
catches "wrong root license" "must be MIT" $LIC

# X2: the value is random and exists only inside the temporary copy.
fresh; printf 'note: gh%s_%s\n' p "$(LC_ALL=C tr -dc 'A-Za-z0-9' < /dev/urandom | head -c 36)" > docs/leak.md
catches "credential-shaped string" "docs/leak.md:1" $SCAN
fresh; echo placeholder > server.pem; git add -f server.pem
catches "secret-shaped file name" "refused by name, not opened" $SCAN

# X3 to X6
fresh; printf 'The col%s of the window.\n' our > docs/x.md
catches "British spelling" "docs/x.md:1" $DOC us-english
fresh; printf 'It reads apps, browsers%s files.\n' ' and' > docs/x.md
catches "missing serial comma" "docs/x.md:1" $DOC oxford
fresh; printf 'It reads apps, browsers, and files. After the read, the daemon stops%s waits.\n' ' and' > docs/x.md
passes "serial comma and an opening clause" $DOC oxford
fresh; rm CLAUDE.md; ln -s AGENTS.md CLAUDE.md
catches "CLAUDE.md as a symlink" "not a symlink" $DOC hygiene
fresh; head -c 24000 /dev/zero | tr '\0' 'x' > AGENTS.md
catches "AGENTS.md at the size limit" "must stay under 24000" $DOC hygiene
fresh; sed_i '1s/why/reason/' docs/DECISIONS.tsv
catches "decision log header" "header is wrong" $DOC hygiene
fresh; mkdir -p recordings; echo x > recordings/a.json; git add -f recordings/a.json
catches "tracked recording" "must never be committed" $DOC hygiene
fresh; grep -v '^#' scripts/gate/banned-terms.txt | head -1 > docs/x.md
catches "banned name" "docs/x.md:1: banned term" $DOC stale
fresh; printf 'by %s%s%s\n' always the goal > docs/x.md
catches "retired owner handle" "docs/x.md:1: retired owner handle" $DOC stale

# S1-SITE
fresh; sed_i 's|</body>|<script src="https://cdn.example.invalid/lib.js"></script></body>|' site/index.html
catches "external script CDN in site" "external script is forbidden" $SITE
fresh; sed_i 's|</body>|<img src="https://cdn.example.invalid/pic.png" alt="bad"></body>|' site/index.html
catches "external image URL in site" "external image is forbidden" $SITE
fresh; sed_i "s|base-uri 'self'|base-uri 'self'; frame-ancestors 'none'|" site/index.html
catches "ineffective frame-ancestors in meta CSP" "ineffective frame-ancestors directive is forbidden" $SITE
fresh; printf '\n@import url("https://fonts.example.invalid/css");\n' >> site/styles.css
catches "external CSS @import CDN in site" "external @import is forbidden" $SITE
fresh; printf '\n.bad { color: #ffffff; }\n' >> site/styles.css
catches "pure-white text color in site" "pure white hex color" $SITE
fresh; node -e 'const fs = require("node:fs"); const css = fs.readFileSync("site/styles.css","utf8").replace(/@media\s*\([^)]*prefers-reduced-motion[^)]*\)\s*\{[\s\S]*$/m, ""); fs.writeFileSync("site/styles.css", css);'
catches "missing prefers-reduced-motion in site" "missing @media (prefers-reduced-motion: reduce)" $SITE
fresh; sed_i 's|</body>|<h1>Duplicate</h1></body>|' site/index.html
catches "duplicate h1 in site" "expected exactly 1 <h1>" $SITE
fresh; printf 'const broken = (;\n' >> site/app.js
catches "broken JS syntax in site" "syntax error" $SITE
fresh; printf '{ invalid json\n' > site/data/fixtures.json
catches "invalid JSON in site" "invalid JSON" $SITE
fresh; node -e 'const fs = require("node:fs"); const d = JSON.parse(fs.readFileSync("site/data/fixtures.json","utf8")); d.outcomes.confirmed.payload.evidence.changed = false; fs.writeFileSync("site/data/fixtures.json", JSON.stringify(d, null, 2));'
catches "schema-invalid ActionResponse in site fixtures" "failed ActionResponse schema" $SITE
fresh; sed_i 's|</body>|<script type="module" src="./missing.js"></script></body>|' site/index.html
catches "broken local asset link in site" "broken local asset link" $SITE
fresh; sed_i 's|</head>|<meta property="og:image" content="https://cdn.example.invalid/card.png"></head>|' site/index.html
catches "og:image on an outside host" "og:image must be under https://georgesamuelson.github.io/dracua/" $SITE
fresh; sed_i 's|</head>|<meta name="twitter:image" content="https://georgesamuelson.github.io/dracua/assets/missing.png"></head>|' site/index.html
catches "twitter:image that points at a missing file" "twitter:image does not resolve to a nonempty file" $SITE

# check.sh itself: a missing compiler must be a failure, never a skipped row.
fresh
catches "Blood is missing" "Blood not found" env BLOOD_BIN=/nonexistent/blood ./scripts/check.sh

# Linear handle negative compile checks: Blood 0.0.26 must reject double-consuming or dropping ViewToken / CaptureToken.
if [ -n "$BLOOD_BIN" ]; then
  fresh
  cat << 'EOF' > packages/core/neg_linear_double.blood
namespace dracua.core
priv fn bad_double(move t: ViewToken) -> ViewBinding {
    let _ = ViewToken.consume(move t)
    ViewToken.consume(move t)
}
EOF
  catches "double-consuming linear ViewToken" "use_after_move" "$BLOOD_BIN" check
  fresh
  cat << 'EOF' > packages/core/neg_linear_drop.blood
namespace dracua.core
priv fn bad_drop(move t: CaptureToken) {
}
EOF
  catches "dropping linear CaptureToken" "linear_not_consumed" "$BLOOD_BIN" check
fi

echo "$COUNT cases, $BAD wrong"
[ "$BAD" -eq 0 ]
