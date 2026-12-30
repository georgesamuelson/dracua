# Where this code came from

Dracua is George Samuelson's own computer-use driver, written from scratch.

- **The specification** (written December 29, 2026) defines only external behavior: labeled desktop
  sessions, a four-rung action ladder, five honest outcomes, single-use view and capture tokens, isolated
  browser profiles, in-memory secret redaction, trajectory recording, and a future desktop companion app. It
  uses standard operating system and protocol mechanisms: accessibility APIs, process-targeted event
  delivery, the Chrome DevTools Protocol, OS screen capture, JSON-RPC over local sockets, stdio MCP, and a
  versioned C ABI.
- **Public and behavioral research:** before code was written, a separate research agent surveyed public
  vendor documentation, public papers, public issue trackers, and the user-facing documentation and CLI
  output of existing desktop drivers to learn which operating system behaviors cause failures and to set
  latency and token-size targets. That research report's reference list named one source filename from
  another driver (covering Windows screen capture) and one public research-paper repository; no source code
  from either was reproduced in the report, opened by any Dracua builder, or used in this repository.
- **Clean-room implementation:** every Blood package, C header, Objective-C shim, JSON Schema contract,
  fixture, gate script, rule, and documentation file in this repository was written from scratch from
  Dracua's own specification, public vendor documentation (Blood's built-in guides, Apple's Accessibility,
  Core Graphics, and ScreenCaptureKit documentation, Microsoft UI Automation and Windows Graphics Capture
  documentation, freedesktop AT-SPI2 and xdg-desktop-portal specifications, the Chrome DevTools Protocol,
  and the Model Context Protocol), and tests written inside this repository.
- **Zero copied third-party code or layouts:** no builder opens another computer-use driver's source code,
  copies its schema, tools, or settings, or names another driver in this repository. Any unofficial OS
  behavior (such as private macOS focus-without-raise payloads) is omitted until verified directly by
  Dracua's own standalone probes and logged in `docs/action-support.md`.

The decision log (`docs/DECISIONS.tsv`) and the git history record how each part was built and why.

License: MIT (see `LICENSE`).
