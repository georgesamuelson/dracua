---
description: Native macOS rules for accessibility, background events, capture, coordinates, and signing.
trigger: glob
globs:
  - "ffi/macos/**"
  - "apps/Dracua/**"
---

# macOS native rules for dracua

## The boundary

- All Objective-C, Core Foundation, and private-symbol code stays in `ffi/macos`. The header
  `dracua_macos_abi.h` is pure C11: fixed-width integers, plain structs, and caller-owned buffers.
- Return a status code from every call that can fail. The caller owns the buffer it passes in.
- A new symbol goes in four places in one change: the header, the shim, `ffi.symbols` in `package.blood`,
  and the `extern service` in `native.blood`. Row G2 compares them. Raise the ABI version when a
  prototype, struct, or status code changes.
- `shim_unit_test.m` tests the shim's private functions. Row G2 runs it under sanitizers. Add a case there for
  any rule that lives in C, and use made-up elements, counters, and windows. It must never send an event.

## The menu-bar app

- `apps/Dracua/` is the one other home for native macOS code. It is a thin Swift and AppKit menu-bar host
  that shows what the daemon reports and passes a person's clicks to it.
- It holds no automation, no accessibility-tree walk, and no input events. That work stays in `ffi/macos`,
  behind the daemon.
- It decides and changes no policy. It never grants itself anything, and it never sends a grant over the
  normal socket. When the daemon has no method for something, the app says so and changes nothing.
- It never activates another app, and never switches the person's app back.
- Live-view frames stay in memory, go to one window, and never reach an agent, a file, or the clipboard.
- It has no third-party dependency. Its tests use a fake daemon, and never open a window or raise a prompt.

## Blood manifest limits (0.0.26)

- Paths stay inside `ffi/macos`. `../` is refused.
- Framework names are bare: `"Foundation"`. `"Foundation.framework"` passes the check and fails the link.
- `-fobjc-arc` is accepted. `-mmacosx-version-min` and `-F` are refused.
- A private framework cannot be linked by name. Load it at run time with `dlopen` and `dlsym`.

## Accessibility reads

- Every attribute read is a round trip to the target app's main thread. Read all attributes of an element
  at once with `AXUIElementCopyMultipleAttributeValues`.
- Send one app one query at a time. Work in parallel only across different apps.
- Set `AXUIElementSetMessagingTimeout` to 0.25 seconds. Walk breadth-first with node, depth, and time
  limits, and mark a partial tree `truncated`.
- Never make a synchronous accessibility call on an event-tap thread or the main thread. It can freeze
  input for the whole Mac.
- Never open a closed menu's children. The target app builds them on demand and can hang.
- Some presses return an error after they worked. Read again before you retry.
- Cap long text before copying it, and never return the value of a password field.

## Background events

- Use an accessibility action first. Send a background event only when the element has no action and the
  app is known to accept one.
- Resolve `SLEventPostToPid` at startup from `/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight`
  via `dlopen` and `dlsym`. Compare or fall back to public `CGEventPostToPid` where supported; if
  unavailable, report the capability as absent and refuse with `background_unavailable`. A symbol that
  resolves is not proof that you have its signature right, so call only functions this project has probed
  itself.
- Get the frontmost app from `NSWorkspace` and window order from `CGWindowListCopyWindowInfo`, both public.
- Give window-local points to calls that expect them, and say which space a function takes in its header
  comment.
- For web content in Chromium-family apps, use the browser channel. Do not assume a background mouse event
  arrived.
- Every event carries `DRACUA_EVENT_USER_DATA`, and every send goes through `post_all`, which notes dracua's own
  presses so that they are not reported as a person's.
- Wait for a state with a deadline. No fixed sleeps.
- Never bring an app forward unless the call carries a one-shot foreground grant. If the user takes over,
  stop, and do not switch their app back.

## Coordinates

- The internal space is `logical_screen`: points from the top-left corner of the main display. Displays to
  the left or above have negative coordinates. Do not clamp them.
- AppKit measures from the bottom left. Convert once, at the edge.
- Get the pixel ratio from the delivered image: logical width divided by delivered width, and the same for
  height. Do not assume 2x.
- Check every point against the live window bounds right before sending it.

## Capture

- Use `SCScreenshotManager` with a single-window filter for one image. Keep `SCStream` for recording.
- Set the output size at capture time, with a long edge of 1280 pixels by default, and clamp macOS 26+ HDR
  presets to SDR (`B8G8R8A8` or sRGB). Encode JPEG unless the caller asks for another format.
- Call the completion-handler forms. Settle each request exactly once, with an atomic flag shared by the
  callback and a deadline timer. A sleeping display may never answer, so report `display_asleep` or
  `capture_timeout`.
- Pass an image to C only for the length of the callback.

## Permissions

- Accessibility and Screen Recording belong to the signed app that is responsible for the process. A
  terminal's permission is not dracua's.
- Newer macOS 27 releases can allow accessibility control app by app. Resolve
  `kAXTrustedCheckOptionTargetBundleIdentifier` and `kAXTrustedCheckTargetAllApplications` when available,
  report `all_apps`, `per_app`, or `none`, and list the apps that are missing. `per_app` is never "all set".
- A read-only status command must not trigger a prompt. If something can only be learned by prompting,
  report it as not determined.

## Signing

- Ad-hoc signatures change on every build, so macOS forgets the permissions. Sign local builds with one
  long-lived self-signed code-signing certificate.
- Sign inner binaries first and the bundle last. Do not use `--deep` as a repair.
- After signing, `codesign -d -r-` must show `certificate leaf`. If it shows `cdhash`, fail the build.
- Blood has no signing step, so the build script runs `codesign` after `blood build`.
- Never edit the permission database, turn off system protection, or reset permissions for all apps.
