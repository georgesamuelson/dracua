# dracua

**Desktop control for AI agents, written in [Blood](https://blood-lang.org).**

Dracua lets an agent, a script, or a person drive desktop apps and browsers in the background, while you
keep your mouse and keyboard. It works with any model because there is no model inside it.

> **Status: early Phase 1.** The pinned Blood `0.0.26` workspace, contract (`contract/schema.json`
> `0.2.0-draft`, protocol 1), macOS shim, action ladder, and checks are in place (`FAILS: 0`), but the driver
> cannot control an app yet, because nothing can open a session. Today `dracua doctor`, `dracua ps`,
> `dracua version`, and `dracua help` work. `inspect`, `capture`, and `act` refuse with `unknown_session`.

## What it will do

- **Work in the background.** Accessibility actions come first, then background events, then the browser's
  DevTools channel. One foreground action is the last resort, and it needs your one-time permission.
- **Tell the truth.** An action is `confirmed` only when a fresh read shows the change. Otherwise dracua
  says `unverifiable`, `suspected_noop`, `partial`, or `refused`, and what to try next.
- **Keep sessions apart.** Every session has a label, its own app allowlist, and its own limits. Only one
  session at a time can hold the live cursor.
- **Stay small.** Three tools (`apps`, `browser`, and `computer`), short text snapshots, and screenshots
  only when they help.
- **Start locked.** Nothing is allowed until you list it. Your signed-in browser profile stays off-limits
  without a separate grant, and secrets are redacted before anything is written to disk.

## Build it

You need macOS, Xcode's command line tools, Node.js for the checks, and Blood `0.0.26`.

```bash
blood build dracua.cli.main -o ./dracua
./dracua version
./scripts/check.sh
```

`check.sh` is the one gate. It ends with a table and `FAILS: 0` when everything passes.

## Phase 1 commands

| Command | Purpose | Today |
|---|---|---|
| `dracua doctor` | Report permissions, signing, and capabilities | works |
| `dracua inspect` | Read a window as a short list of elements | wired (session open in Phase 2) |
| `dracua act` | Run one action and report the honest outcome | wired (session open in Phase 2) |
| `dracua capture` | Take a window-only screenshot | wired (session open in Phase 2) |
| `dracua ps` | List sessions | works |
| `dracua version` | Print the version, protocol, and native ABI | works |
| `dracua help` | Print usage | works |

The MCP server (`dracua mcp`), the raw contract command (`dracua call`), and `dracua setup` arrive in
Phase 2.

## How it fits together

| Folder | Package | Role |
|---|---|---|
| `contract/` | | The schema behind every request and response |
| `packages/core` | `dracua.core` | Ladder, tokens, policy, and outcomes, with no OS access |
| `packages/daemon` | `dracua.daemon` | Sessions, limits, and the live cursor lock |
| `packages/mcp` | `dracua.mcp` | The stdio MCP server |
| `packages/cli` | `dracua.cli` | The `dracua` command |
| `ffi/macos` | `dracua.macos` | A thin Objective-C shim behind a pure C header |

## Roadmap

1. **Core driver:** the macOS shim, the ladder, single-use tokens, and the Phase 1 commands.
2. **Agent-ready:** MCP, the browser channel, batches, scripts, and an interactive site.
3. **Many sessions:** the full daemon, redacted recordings, Windows, and Linux.
4. **`Dracua.app`:** a menu-bar app that holds the macOS permissions, shows live sessions, lets you take
   over, and stops everything at once.

More detail: [blueprint](docs/dracua_blueprint.md), [app support](docs/action-support.md),
[spec](SPEC.md), and [origin](ORIGIN.md).

## License

MIT. See [LICENSE](LICENSE).
