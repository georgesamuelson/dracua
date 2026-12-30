// X1: the project is MIT, and everything it depends on is a local workspace member or permissive.
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

const PERMISSIVE = new Set(['mit', 'isc', 'bsd-2-clause', 'bsd-3-clause', 'apache-2.0', '0bsd', 'blueoak-1.0.0', 'cc0-1.0', 'unlicense', 'mit-0', 'ofl-1.1']);
const problems = [];

function permissive(expression) {
  const text = String(expression ?? '').replace(/[()]/g, ' ').trim();
  if (!text) return false;
  // "A AND B" needs both. "A OR B" needs one. A mix of the two is rejected so a person reads it.
  const and = / AND /i.test(text), or = / OR /i.test(text);
  if (and && or) return false;
  const known = (x) => PERMISSIVE.has(x.trim().toLowerCase());
  return or ? text.split(/ OR /i).some(known) : text.split(/ AND /i).every(known);
}

const license = existsSync('LICENSE') ? readFileSync('LICENSE', 'utf8') : '';
if (!license.startsWith('MIT License\n') || !license.includes('Permission is hereby granted, free of charge')) problems.push('LICENSE: root license must be MIT');

const manifest = (path) => (existsSync(path) ? readFileSync(path, 'utf8').replace(/\/\/.*$/gm, '') : '');
const block = manifest('workspace.blood').match(/members:\s*\[([^\]]*)\]/)?.[1] ?? '';
const members = [...block.matchAll(/"([^"]+)"/g)].map((m) => m[1]);
if (!members.length) problems.push('workspace.blood: no members found');

const packages = new Map();
for (const dir of members) {
  const text = manifest(join(dir, 'package.blood'));
  const name = text.match(/^\s*name:\s*"([^"]+)"/m)?.[1];
  if (name) packages.set(name, { dir, text }); else problems.push(`${dir}/package.blood: missing or unnamed`);
}
let deps = 0;
for (const { dir, text } of packages.values()) {
  for (const [, body] of text.matchAll(/\bDep\s*\{([^}]*)\}/g)) {
    deps++;
    const name = body.match(/name:\s*"([^"]+)"/)?.[1];
    if (!packages.has(name)) problems.push(`${dir}/package.blood: "${name}" is not a workspace member; review its license first`);
    else if (/\bsource\s*:/.test(body)) problems.push(`${dir}/package.blood: "${name}" must resolve by workspace name, not by source`);
  }
}

let vendored = 0;
function npm(dir) {
  if (!existsSync(dir)) return;
  for (const name of readdirSync(dir)) {
    if (name.startsWith('.')) continue;
    const path = join(dir, name);
    if (name.startsWith('@')) { npm(path); continue; }
    if (existsSync(join(path, 'package.json'))) {
      vendored++;
      const info = JSON.parse(readFileSync(join(path, 'package.json'), 'utf8'));
      const id = info.license?.type ?? info.license;
      if (!permissive(id)) problems.push(`${path}: license "${id ?? 'unknown'}" is not on the permissive list`);
    }
    npm(join(path, 'node_modules'));
  }
}
npm('node_modules');
// Each third_party entry states its SPDX id in a LICENSE.spdx file next to its license text.
if (existsSync('third_party')) for (const entry of readdirSync('third_party', { withFileTypes: true })) {
  if (!entry.isDirectory()) continue;
  vendored++;
  const spdx = join('third_party', entry.name, 'LICENSE.spdx');
  if (!existsSync(spdx) || !permissive(readFileSync(spdx, 'utf8').trim())) problems.push(`third_party/${entry.name}: needs LICENSE.spdx with a permissive SPDX id`);
}

if (problems.length) { console.log(problems.join('\n')); process.exit(1); }
console.log(`MIT root license; ${packages.size} workspace packages, ${deps} local deps, ${vendored} third-party packages`);
