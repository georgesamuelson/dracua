# Dracua Benchmark and Ship-Gate Harness

This directory holds Dracua's repeatable, zero-dependency Python 3 benchmark harness and local HTML fixtures (`127.0.0.1`, stdlib `http.server`) for the `v0.2.0` ship gate and the `v0.2.1` 3-OS benchmark suite (`#356`).

## Local fixtures (`scripts/bench/fixtures/`)

- `form.html`: editable text input, a rejected read-only input whose `input` listener reverts changes, a native `<select>` element, and an extractable badge value (`#extract-value`).
- `deep.html`: a deep DOM page rendered with 520 static nodes by the local server (plus a JavaScript fallback) above `#deep-btn`.
- `interactive.html`: JavaScript `alert()` trigger, console error plus `/missing-404` network error trigger, and a file upload control (`#file-upload`).

## Running the `v0.2.0` 10-task ship gate

Dry-run mode verifies every local loopback HTTP fixture against deterministic mock MCP responses without touching the live desktop or raising OS permission prompts:

```bash
python3 scripts/bench/run_v02_gate.py --dry-run
```

Live mode drives a local `dracua` binary through `dracua start --mode background --json` and `dracua mcp` against the local HTTP server and disposable allowlisted desktop apps (TextEdit, Calculator, and Finder on macOS) with `background_only: true`:

```bash
python3 scripts/bench/run_v02_gate.py --dracua-bin dracua --json-out /tmp/v02-gate.json
```

Pass `--socket <path>` to target a specific daemon Unix socket, or `--min-completion 1.0` when enforcing full task completion on a release candidate.

### Metrics and hard gates

Every run emits a Markdown summary table and a structured JSON payload recording:

- `completion_rate`: fraction of tasks passing (`passed_tasks / total_tasks`).
- `tool_calls`: total MCP `tools/call` invocations across all tasks.
- `total_bytes_and_est_tokens`: total UTF-8 JSON-RPC request and response bytes plus estimated tokens (`ceil(bytes / 4)`).
- `elapsed_ms`: total wall-clock duration in milliseconds.
- `false_confirmations`: count of rejected inputs, 404 or DNS navigations, or blocked sensitive uploads that falsely returned `confirmed`. **Hard gate: MUST be `0`.**
- `focus_steals`: count of background desktop steps that changed the frontmost application. **Hard gate: MUST be `0`.**

The harness exits non-zero whenever `false_confirmations > 0` or `focus_steals > 0`.

## Expanding to the `v0.2.1` 3-OS suite (20 web + 20 desktop)

For `v0.2.1`, expand `run_v02_tasks` into paired platform profiles while keeping the same local fixture server, metric schema, and zero-tolerance gates:

1. **20 web tasks**: add multi-tab switching, Shadow DOM and iframe inputs, dynamic SPA waits, pagination, form validation, download checks, and an authenticated isolated-profile handoff flow.
2. **20 desktop tasks per OS**: add macOS (TextEdit, Calculator, and Finder), Windows (Notepad, Calculator, and File Explorer), and Linux (GTK editor, Calculator, and file manager) background accessibility, verification, and browser-to-desktop handoff tasks.

## Unit tests

```bash
python3 -m unittest scripts/bench/test_harness.py
```
