#!/usr/bin/env bash
# Lightweight standalone doc-vs-gate consistency check (Refs #284; not yet wired into scripts/check.sh).
# Verifies published counts, ABI versions, and v0.1.3 release asset link strings in README.md,
# site/index.html, and docs/action-support.md against live gate outputs and headers.
# Requires test-output/blood-tally.log (populated by ./scripts/check.sh); fails closed if missing or garbled.
# Standalone usage after ./scripts/check.sh: bash scripts/gate/doc-hygiene.sh
set -euo pipefail
cd "$(dirname "$0")/../.."

node --input-type=module - <<'NODE'
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';

const problems = [];
const read = (p) => readFileSync(p, 'utf8');
const norm = (s) => s.replace(/\s+/g, ' ');
const fmt = (n) => Number(n).toLocaleString('en-US');

const readme = read('README.md');
const site = read('site/index.html');
const support = read('docs/action-support.md');
const skill = read('.agents/skills/dracua/SKILL.md');
const readmeNorm = norm(readme);
const siteNorm = norm(site);
const supportNorm = norm(support);

function mustContain(file, text, needle, label) {
  if (!text.includes(needle)) {
    problems.push(`${file}: missing expected ${label} (${needle})`);
  }
}

function headerMacro(file, macro) {
  const m = read(file).match(new RegExp(`^#define\\s+${macro}\\s+(\\d+)\\b`, 'm'));
  if (!m) problems.push(`${file}: missing #define ${macro}`);
  return m ? Number(m[1]) : null;
}

// 1. v0.1.3 release link strings: required set present, and zero non-v0.1.3 or drifted release/tag URLs.
const allowedReleaseUrls = new Set([
  'https://github.com/georgesamuelson/dracua/releases/tag/v0.1.3',
  'https://github.com/georgesamuelson/dracua/releases/download/v0.1.3/Dracua-v0.1.3-macos-arm64.zip',
  'https://github.com/georgesamuelson/dracua/releases/download/v0.1.3/dracua-v0.1.3-macos-arm64.tar.gz',
  'https://github.com/georgesamuelson/dracua/releases/download/v0.1.3/SHA256SUMS.txt',
]);
const allowedReleasePaths = new Set(
  [...allowedReleaseUrls].map((u) => u.replace('https://github.com/georgesamuelson/dracua/', '')),
);
const requiredUrls = [
  ...allowedReleaseUrls,
  'https://github.com/georgesamuelson/dracua/issues/new',
];

for (const [name, text] of [['README.md', readme], ['site/index.html', site]]) {
  for (const url of requiredUrls) mustContain(name, text, url, 'release or issue URL');
}

for (const [name, text] of [
  ['README.md', readme],
  ['site/index.html', site],
  ['docs/action-support.md', support],
  ['.agents/skills/dracua/SKILL.md', skill],
]) {
  for (const m of text.matchAll(/https?:\/\/[^\s"'<>)\]`]*\/releases\/(?:tag|download)\/[^\s"'<>)\]`]+/g)) {
    const found = m[0].replace(/[.,;:]+$/, '');
    if (!allowedReleaseUrls.has(found)) {
      problems.push(`${name}: unexpected non-v0.1.3 or drifted release URL (${found})`);
    }
  }
  for (const m of text.matchAll(/\breleases\/(?:tag|download)\/[^\s"'<>)\]`]+/g)) {
    const found = m[0].replace(/[.,;:]+$/, '');
    if (!allowedReleasePaths.has(found)) {
      problems.push(`${name}: unexpected non-v0.1.3 or drifted release path (${found})`);
    }
  }
}

// 2. Contract schema & MCP schema live gate counts.
const schemaOut = execFileSync(process.execPath, ['scripts/gate/schema-check.mjs'], { encoding: 'utf8' }).trim();
const sm = schemaOut.match(/(\d+)\s+\$defs;\s+(\d+)\s+valid\s+and\s+(\d+)\s+invalid\s+fixtures/);
if (!sm) {
  problems.push(`schema-check.mjs: unexpected output: ${schemaOut}`);
} else {
  mustContain('README.md', readmeNorm, `\`${sm[1]}\` \`$defs\``, 'schema $defs count');
  mustContain('README.md', readmeNorm, `\`${sm[2]}\` valid and \`${sm[3]}\` invalid fixtures`, 'schema fixture counts');
}

const mcpOut = execFileSync(process.execPath, ['scripts/gate/mcp-schema-check.mjs'], { encoding: 'utf8' }).trim();
const mm = mcpOut.match(/^(\d+)\s+MCP tool schemas.*tools\/list\s+(\d+)\s+\//);
if (!mm) {
  problems.push(`mcp-schema-check.mjs: unexpected output: ${mcpOut}`);
} else {
  const bytesFmt = fmt(mm[2]);
  mustContain('README.md', readmeNorm, `\`${bytesFmt}\` schema bytes`, 'MCP schema bytes');
  mustContain('site/index.html', siteNorm, `${bytesFmt} bytes`, 'MCP schema bytes');
}

// 3. Native C ABI versions from headers.
const macAbi = headerMacro('ffi/macos/dracua_macos_abi.h', 'DRACUA_MACOS_ABI_VERSION');
const winAbi = headerMacro('ffi/windows/dracua_windows_abi.h', 'DRACUA_WINDOWS_ABI_VERSION');
const linAbi = headerMacro('ffi/linux/dracua_linux_abi.h', 'DRACUA_LINUX_ABI_VERSION');
const cAbi = headerMacro('include/dracua_abi.h', 'DRACUA_ABI_VERSION');
if (macAbi !== null) {
  mustContain('README.md', readmeNorm, `macOS ABI \`v${macAbi}\``, 'macOS ABI version');
  mustContain('site/index.html', siteNorm, `macOS ABI v${macAbi}`, 'macOS ABI version');
  mustContain('docs/action-support.md', supportNorm, `macos_abi=${macAbi}`, 'macOS ABI version');
}
if (winAbi !== null) {
  mustContain('README.md', readmeNorm.replace(/> /g, ''), `Windows ABI \`v${winAbi}\``, 'Windows ABI version');
  mustContain('site/index.html', siteNorm, `12 symbols · ABI v${winAbi}`, 'Windows ABI version');
  mustContain('docs/action-support.md', supportNorm, `Windows ABI v${winAbi}`, 'Windows ABI version');
}
if (linAbi !== null) {
  mustContain('README.md', readmeNorm, `Linux ABI \`v${linAbi}\``, 'Linux ABI version');
  mustContain('site/index.html', siteNorm, `16 symbols · ABI v${linAbi}`, 'Linux ABI version');
  mustContain('docs/action-support.md', supportNorm, `Linux ABI ${linAbi}`, 'Linux ABI version');
}
if (cAbi !== null) {
  mustContain('README.md', readmeNorm, `C embedding ABI \`v${cAbi}\``, 'C ABI version');
  mustContain('site/index.html', siteNorm, `C ABI v${cAbi}`, 'C ABI version');
}

// 4. Portable Windows and Linux FFI check counts (reuse test-output logs if present, else run).
function gateLine(logPath, scriptPath) {
  if (existsSync(logPath)) {
    const lines = read(logPath).trim().split('\n').filter(Boolean);
    if (lines.length) return lines[lines.length - 1];
  }
  const out = execFileSync('bash', [scriptPath], { encoding: 'utf8' }).trim().split('\n').filter(Boolean);
  return out[out.length - 1] ?? '';
}

const winLine = gateLine('test-output/ffi-windows.log', 'scripts/gate/ffi-windows.sh');
const wm = winLine.match(/(\d+)\s+shim checks,\s+0 failed,\s+(\d+)\s+worker checks,\s+0 failed/);
if (!wm) {
  problems.push(`ffi-windows.sh: unexpected output: ${winLine}`);
} else {
  const [winShim, winWorker] = [fmt(wm[1]), fmt(wm[2])];
  mustContain('README.md', readmeNorm, `\`${winShim}\` C11+C++20 shim checks + \`${winWorker}\` C++17 UIA worker checks`, 'Windows shim/worker counts');
  mustContain('site/index.html', siteNorm, `${winShim} C11+C++20 checks + ${winWorker} C++17 worker checks`, 'Windows shim/worker counts');
  mustContain('docs/action-support.md', supportNorm, `\`${winShim}\` C11+C++20 shim checks and \`${winWorker}\` C++17 UIA worker checks`, 'Windows shim/worker counts');
}

const linLine = gateLine('test-output/ffi-linux.log', 'scripts/gate/ffi-linux.sh');
const lm = linLine.match(/(\d+)\s+ABI symbol\(s\) agree,\s+ABI version\s+(\d+),\s+(\d+)\s+shim checks,\s+0 failed,\s+(\d+)\s+posix mock checks,\s+0 failed/);
if (!lm) {
  problems.push(`ffi-linux.sh: unexpected output: ${linLine}`);
} else {
  const [linSyms, , linShim, linMock] = [lm[1], lm[2], fmt(lm[3]), fmt(lm[4])];
  mustContain('README.md', readmeNorm, `\`${linSyms}\` symbols`, 'Linux ABI symbol count');
  mustContain('README.md', readmeNorm, `\`${linShim}\``, 'Linux C11 shim count');
  mustContain('README.md', readmeNorm, `\`${linMock}\` POSIX mock checks`, 'Linux POSIX mock count');
  mustContain('site/index.html', siteNorm, `${linSyms} symbols`, 'Linux ABI symbol count');
  mustContain('site/index.html', siteNorm, `${linShim}`, 'Linux C11 shim count');
  mustContain('site/index.html', siteNorm, `${linMock} POSIX mock checks`, 'Linux POSIX mock count');
  mustContain('docs/action-support.md', supportNorm, `\`${linShim}\``, 'Linux C11 shim count');
  mustContain('docs/action-support.md', supportNorm, `\`${linMock}\` POSIX mock checks`, 'Linux POSIX mock count');
}

// 5. Fail-closed Blood test tally + EVERY Blood test count occurrence across README.md, site/index.html, and docs/action-support.md.
const tallyPath = 'test-output/blood-tally.log';
let ranBlood = null;
if (!existsSync(tallyPath)) {
  problems.push(
    `${tallyPath}: missing (run ./scripts/check.sh first so test-output/blood-tally.log exists before running scripts/gate/doc-hygiene.sh standalone)`,
  );
} else {
  const tallyText = read(tallyPath).trim();
  const bm = tallyText.match(/^passed=(\d+)\s+failed=(\d+)\s+skipped=(\d+)\s+refused=(\d+)$/);
  if (!bm) {
    problems.push(`${tallyPath}: garbled or unrecognized tally (${JSON.stringify(tallyText)})`);
  } else {
    const passed = Number(bm[1]);
    const failed = Number(bm[2]);
    const refused = Number(bm[4]);
    if (passed <= 0 || failed !== 0 || refused !== 0) {
      problems.push(`${tallyPath}: non-passing tally (${tallyText})`);
    } else {
      ranBlood = bm[1];
    }
  }
}

function findBloodCounts(text) {
  const stripped = norm(text.replace(/^>\s?/gm, '').replace(/<\/?code>/g, '').replace(/[`*]/g, ''));
  const found = [];
  for (const m of stripped.matchAll(/\b(\d+)\s+(?:(?:Tier\s+1|deterministic)\s+)*(?:Blood\s+tests|Tier\s+1\s+Tests)\b(?!\s+at\s+(?:release|tag)\b)/g)) {
    found.push({ count: m[1], snippet: m[0] });
  }
  return found;
}

const bloodAuditTargets = [
  ['README.md', readme, 1],
  ['site/index.html', site, 3],
  ['docs/action-support.md', support, 2],
];
const allBloodCounts = [];
for (const [file, text, minCount] of bloodAuditTargets) {
  const matches = findBloodCounts(text);
  if (matches.length < minCount) {
    problems.push(`${file}: expected at least ${minCount} main Blood test count occurrence(s), found ${matches.length}`);
  }
  for (const item of matches) {
    allBloodCounts.push({ file, ...item });
    if (ranBlood && item.count !== ranBlood) {
      problems.push(`${file}: Blood test count drift ("${item.snippet}" publishes ${item.count}, gate ran ${ranBlood})`);
    }
  }
}
const uniquePublishedBlood = new Set(allBloodCounts.map((x) => x.count));
if (uniquePublishedBlood.size > 1) {
  problems.push(`Blood test count mismatch across docs: ${allBloodCounts.map((x) => `${x.file}:${x.count}`).join(', ')}`);
}

const readmeSwift = readmeNorm.match(/\*\*`(\d+)` Swift tests\*\*/)?.[1];
const siteSwift = siteNorm.match(/(\d+) Swift tests/)?.[1];
if (!readmeSwift || !siteSwift || readmeSwift !== siteSwift) {
  problems.push(`Swift test count mismatch between README.md (${readmeSwift ?? 'missing'}) and site/index.html (${siteSwift ?? 'missing'})`);
}
if (existsSync('test-output/app-bundle.log')) {
  const swm = read('test-output/app-bundle.log').match(/(\d+)\s+Swift tests/);
  if (swm && readmeSwift && swm[1] !== readmeSwift) {
    problems.push(`Swift test count drift: gate ran ${swm[1]}, docs publish ${readmeSwift}`);
  }
}

if (existsSync('test-output/ffi-macos.log')) {
  const macm = read('test-output/ffi-macos.log').match(/(\d+)\s+shim checks,\s+0 failed/);
  if (macm) {
    const macFmt = fmt(macm[1]);
    mustContain('README.md', readmeNorm, `\`${macFmt}\` ASan/UBSan shim checks`, 'macOS shim checks');
    mustContain('site/index.html', siteNorm, `${macFmt} macOS Shim Checks`, 'macOS shim checks');
  }
}

// 6. Blocking gate row count parity against scripts/check.sh.
const checkSh = read('scripts/check.sh');
const gateRows = new Set();
for (const m of checkSh.matchAll(/^\s*(?:run_row|if \[ -d site \]; then run_row)\s+([A-Z0-9-]+)\b/gm)) gateRows.add(m[1]);
for (const m of checkSh.matchAll(/\brow\s+([A-Z0-9-]+)\s+(?:PASS|FAIL)\b/g)) gateRows.add(m[1]);
const rowCount = gateRows.size;
mustContain('README.md', readmeNorm, `\`${rowCount}\` blocking gate rows`, 'gate row count');
mustContain('README.md', readmeNorm, `all \`${rowCount}\` rows`, 'gate row count');
mustContain('site/index.html', siteNorm, `all ${rowCount} gate rows`, 'gate row count');

if (problems.length) {
  console.log(problems.join('\n'));
  console.log(`${problems.length} doc-vs-gate consistency problem(s)`);
  process.exit(1);
}

console.log(
  `doc-hygiene ok (${rowCount} gate rows; Blood ${ranBlood} across ${allBloodCounts.length} doc occurrences / Swift ${readmeSwift}; ABIs macOS v${macAbi}, Windows v${winAbi}, Linux v${linAbi}, C v${cAbi}; v0.1.3 link strings matched)`,
);
NODE
