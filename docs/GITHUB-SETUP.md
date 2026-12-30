# Putting Dracua on GitHub

**Who runs this:** George makes the first push of `main`, sets repo topics and Pages settings, and locks
walls when ready. Steps marked "Ace" can be run by Ace.

**Current status (2026-12-29):** `georgesamuelson/dracua` is already created (public) with **Ace** access
active (`gh issue list --repo georgesamuelson/dracua` works). Per `georgesamuelson/gs#1128`, the repo
starts **unlocked** so initial setup moves smoothly, while agents still follow the rule never to push
`main` directly. George makes the first push of `main` once the main thread confirms `main` is ready.

## Before the first push

The main thread must say "main is ready to push." That means all of these are true:

- `./scripts/check.sh` prints `FAILS: 0`, and `bash scripts/gate/selftest.sh` passes every case.
- `LICENSE`, `.blood-version` (`0.0.26`), `workspace.blood` (`toolchain: "0.0.26"`), `.gitignore` (with
  its secret-file section), and `contract/schema.json` (`0.2.0-draft`) are committed.
- George has read `ORIGIN.md` and `AGENTS.md`. They become public, and a push cannot be taken back.

## 1. Create the public repo (done)

`georgesamuelson/dracua` already exists as an empty public repository ready for the first push of `main`.

## 2. Let Ace and the Referee in (Ace active; Referee at wall rollout)

- **ace-samuelson** already has repository access to `georgesamuelson/dracua`. Ace never gets admin, and
  agents reach GitHub over HTTPS as Ace with `GIT_SSH_COMMAND=false` (never George's SSH key).
- **referee-samuelson** is added at step 5 when George rolls out the walls.

## 3. First push of `main` (George, Terminal)

Wait until the main thread confirms `main` is ready to push and the initial commit exists. `git status`
should print nothing, and `git log` should show the commit. If not, stop and check with the main thread.

```bash
cd ~/Projects/dracua
git status --short
git log --oneline -3
git remote add origin https://github.com/georgesamuelson/dracua.git
git push -u origin main
```

## 4. Description and topics (George, browser — after step 3)

On the repo page, use the gear next to **About**:

- Description: `Desktop control for AI agents, written in Blood.`
- Website: leave blank until the site is live in Phase 2.
- Topics: `blood-lang`, `computer-use`, `mcp`, `macos`, `automation`, `cua`, `ai-agents`, and
  `desktop-automation`.

Add `blood-lang` only after step 3. Automated Blood directories read the repo as soon as the topic appears,
and they check for the root MIT `LICENSE` and pinned `0.0.26` toolchain.

Readback (Ace):

```bash
gh repo view --repo georgesamuelson/dracua --json visibility,description,homepageUrl,repositoryTopics,licenseInfo
```

## 5. Labels (Ace)

Run once the first push lands (or ahead of filing issues):

```bash
R=georgesamuelson/dracua
gh label create hold --repo $R --color B60205 --description "Do not merge or push; waiting on George"
gh label create blocked --repo $R --color E99695 --description "Waiting on George or someone outside"
gh label create repeat-mistake --repo $R --color D93F0B --description "Happened twice; the fix adds an automatic check"
gh label create docs --repo $R --color C5DEF5 --description "Documentation"
gh label create phase-1 --repo $R --color 1D76DB --description "Core driver (macOS)"
gh label create phase-2 --repo $R --color 1D76DB --description "Agent-ready"
gh label create phase-3 --repo $R --color 1D76DB --description "Multi-session and cross-platform"
gh label create phase-4 --repo $R --color 1D76DB --description "Dracua.app"
gh label create github-pages --repo $R --color 0E8A16 --description "Interactive site"
gh label create promo --repo $R --color FBCA04 --description "Videos and post drafts; George posts"
gh label create ecosystem --repo $R --color 5319E7 --description "Blood directory listings"
gh label list --repo $R
```

Then file the issues from `docs/ISSUES-BACKLOG.md` (Ace), and record issue numbers in that file.

## 6. Walls rollout (George, when ready to lock the repo)

The repository starts unlocked per `georgesamuelson/gs#1128`. When George is ready to lock `main` like his
other repos, add **referee-samuelson** under repository access and run George's walls script for
`georgesamuelson/dracua` (or configure by hand):

- **Rules, then Rulesets:** a ruleset on `main` that requires a pull request, blocks force pushes, and
  blocks deletion, with no bypass list.
- **General:** squash merges only, auto-merge off, and head branches deleted after merge.
- **Actions:** read-only permissions by default, and only actions pinned to a full commit SHA.
- **Code security:** secret scanning and push protection on.

## 7. GitHub Pages (Phase 2)

1. Merge a reviewed PR that adds `site/`, its `S1-SITE` checker, and `.github/workflows/pages.yml`. The
   workflow runs on `main` or by hand, uses the `github-pages` environment, and grants only
   `contents: read`, `pages: write`, and `id-token: write`.
2. Settings, then Pages, then Source: **GitHub Actions**.
3. Open https://georgesamuelson.github.io/dracua/, then set it as the website in **About**.
4. Turn on **Enforce HTTPS** if it is offered. A custom domain is George's call and his DNS.

## 8. Tell the main thread "done"

The main thread reads the settings, topics, and labels back as Ace, and records them in
`docs/DECISIONS.tsv`.

## 9. Blood directory checks

Do these after the topics are on, and save each link in `docs/DECISIONS.tsv`.

| Directory | Check |
|---|---|
| `awesome-blood` | Read its contribution rules first. If the list is curated, prepare a PR for George to approve |
| `blood.so` | The entry shows the right name, license, and toolchain |
| `build-on-blood/blood-agents` | Root `LICENSE`, `toolchain: "0.0.26"`, a matching `.blood-version`, and no name collision |

Nobody has confirmed how each directory reads `.blood-version`. The Blood compiler ignores it.
