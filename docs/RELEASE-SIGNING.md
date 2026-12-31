# macOS Release Signing and Notarization Runbook

This runbook covers George's manual operator steps for Developer ID signing, notarization, stapling, release archive staging, verification, and publishing for `Dracua.app` and the standalone `dracua` CLI. Automated agents never read Keychain credentials, invoke live `xcrun notarytool`, or sign with George's Developer ID certificate.

## 1. One-time manual setup (George only)

Verify that the Developer ID Application certificate is present in the login Keychain:

```bash
security find-identity -v -p codesigning
```

Store a named `notarytool` profile interactively in Keychain. Do not pass an app-specific password on the command line, and do not save credentials in shell scripts, environment files, or the repository:

```bash
xcrun notarytool store-credentials "<profile-name>" \
  --apple-id "<apple-id>" \
  --team-id "9ZAVBAXSWC"
```

When prompted, enter the Apple app-specific password. Later build commands reference only the profile name through `DRACUA_NOTARY_PROFILE`.

## 2. Stage a signed and notarized release (`v0.1.1`)

Build the pinned Blood CLI binary first:

```bash
ffi/macos/build.sh
```

Build, sign from the inside out (`Contents/Helpers/dracua`, then `Contents/MacOS/Dracua`, and finally `Dracua.app`) with hardened runtime and secure timestamps, notarize, staple, assess with `spctl`, and stage the release archives plus `SHA256SUMS.txt`:

```bash
DEVELOPER_ID="Developer ID Application: George Samuelson 3rd (9ZAVBAXSWC)" \
DRACUA_NOTARY_PROFILE="<profile-name>" \
apps/Dracua/Scripts/build-app.sh \
  --release \
  --notarize \
  --output "build/Dracua.app" \
  --cli-bin "./dracua" \
  --archive-dir "dist/v0.1.1" \
  --version "v0.1.1"
```

`build-app.sh --release` reads `DRACUA_CODESIGN_IDENTITY` first and falls back to `DEVELOPER_ID`; it fails closed if neither is set or if the value is `-`.

To sign the standalone `./dracua` binary directly with the same Developer ID identity, hardened runtime, and secure timestamp:

```bash
DEVELOPER_ID="Developer ID Application: George Samuelson 3rd (9ZAVBAXSWC)" \
ffi/macos/codesign.sh --release ./dracua
```

`dist/v0.1.1/` now contains:

- `Dracua-v0.1.1-macos-arm64.zip`
- `dracua-v0.1.1-macos-arm64.tar.gz`
- `SHA256SUMS.txt` (SHA-256 digests with basenames only)

## 3. Verify Gatekeeper and TCC persistence

Confirm strict signatures, non-`cdhash` designated requirements, the stapled notarization ticket, Gatekeeper acceptance, and archive checksums:

```bash
codesign --verify --strict --verbose=2 \
  build/Dracua.app/Contents/Helpers/dracua \
  build/Dracua.app/Contents/MacOS/Dracua \
  build/Dracua.app
codesign -d -r- build/Dracua.app
xcrun stapler validate build/Dracua.app
spctl --assess --type execute --verbose=2 build/Dracua.app
(cd dist/v0.1.1 && shasum -a 256 -c SHA256SUMS.txt)
```

Confirm that `codesign -d -r- build/Dracua.app` reports a `certificate leaf` requirement and contains no `cdhash`.

To verify macOS TCC persistence across updates:

1. Copy build A of `Dracua.app` into `/Applications`, launch it, and grant Accessibility and Screen Recording in System Settings.
2. Quit `Dracua.app`, rebuild build B with the same Developer ID certificate and `com.dracua.app` identifier, and replace `/Applications/Dracua.app`.
3. Launch build B, run `dracua doctor`, and confirm Accessibility and Screen Recording remain granted without re-prompting.

## 4. Cut `v0.1.1` and publish `georgesamuelson/homebrew-tap`

George tags and publishes every release personally:

1. Update `CFBundleShortVersionString` and `CFBundleVersion` in `apps/Dracua/Resources/Info.plist`, merge to `main`, and tag `v0.1.1`.
2. Re-run the staging command above for `v0.1.1` and verify all outputs in `dist/v0.1.1/`.
3. Upload `Dracua-v0.1.1-macos-arm64.zip`, `dracua-v0.1.1-macos-arm64.tar.gz`, and `SHA256SUMS.txt` to the GitHub release for `v0.1.1`.
4. Update the formula (`dracua`) and cask (`dracua`) in `georgesamuelson/homebrew-tap` with the `v0.1.1` release URLs and exact digests from `SHA256SUMS.txt`, then run `brew audit --strict` and test a clean install on Apple Silicon.
