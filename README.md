# dracua

**Desktop control for AI agents, written in [Blood](https://blood-lang.org).**

Dracua lets an agent, a script, or a person drive desktop apps and browsers in the background, while you
keep your mouse and keyboard. It works with any model because there is no model inside it.

> **Status: Phase 3 (in progress).** The pinned Blood `0.0.26` workspace, contract
> (`contract/schema.json` `0.2.0-draft`, protocol 1), macOS shim (ABI version 4), local Unix-socket
> daemon, action ladder, `VerifyPredicate` expectations, state-predicate waits (fresh reads and polls up
> to a monotonic deadline, with no fixed sleeps), bounded `run_script` in `dracua.core` (not yet exposed
> as a CLI command), interactive site, and all 13 gate checks are in place (`FAILS: 0`). Today
> `dracua daemon`, `dracua mcp`, `dracua start`, `dracua stop`, `dracua doctor`, `dracua setup`, `dracua ps`,
> `dracua inspect`, `dracua act`, `dracua capture`, `dracua version`, and `dracua help` work.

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

## Commands

| Command | Purpose | Today |
|---|---|---|
| `dracua daemon` | Run the local Unix-socket daemon (mode `0600`, local-only) | works |
| `dracua mcp` | Run the stdio MCP server (`apps`, `browser`, and `computer`) | works |
| `dracua start` | Open a labeled session in the daemon and print its caller token once | works |
| `dracua stop` | End one session, or panic-stop every session | works |
| `dracua doctor` | Report permissions, signing, and capabilities without prompting | works |
| `dracua setup` | List what is left on this Mac and print the MCP client configuration; `--json` puts it on one line | works |
| `dracua inspect` | Read a window as a short list of elements | works |
| `dracua act` | Run one action and report the honest outcome | works |
| `dracua capture` | Take a window-only screenshot | works |
| `dracua ps` | List live sessions | works |
| `dracua version` | Print the version, protocol, and native ABI | works |
| `dracua help` | Print usage | works |

"Works" means that the deterministic tests pass. No app has been driven on a real Mac yet; see
[app support](docs/action-support.md). The live browser DevTools channel and the raw contract command
(`dracua call`) are not wired yet.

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
