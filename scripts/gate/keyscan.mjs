// X2: no secret-shaped file name and no credential-shaped string in the repository.
// File names are checked first, and a file that fails on its name is never opened.
import { execFileSync } from 'node:child_process';
import { existsSync, lstatSync, readFileSync } from 'node:fs';
import { basename } from 'node:path';

const files = execFileSync('git', ['ls-files', '-co', '--exclude-standard', '-z'], { encoding: 'utf8' })
  .split('\0').filter((f) => f && existsSync(f));

const REFUSED_NAMES = [/^\.env($|\.)/i, /^\.dev\.vars($|\.)/i, /\.(pem|p12|pfx|key|keychain|keychain-db)$/i, /^id_(rsa|dsa|ecdsa|ed25519)/i];
const REFUSED_FOLDERS = /(^|\/)(recordings|trajectories)\//;
const BINARY = /\.(png|jpe?g|webp|gif|ico|mp4|mov|webm|wav|mp3|woff2?|ttf|otf|pdf|zip)$/i;

const PATTERNS = [
  [/\b(?:AKIA|ASIA)[0-9A-Z]{16}\b/, 'cloud access key id'],
  [/-----BEGIN [A-Z ]*PRIVATE KEY-----/, 'private key block'],
  [/\bgh[pousr]_[A-Za-z0-9]{30,}\b/, 'GitHub token'],
  [/\bgithub_pat_[A-Za-z0-9_]{40,}\b/, 'GitHub fine-grained token'],
  [/\bxox[abeoprs]-[A-Za-z0-9-]{16,}/, 'chat workspace token'],
  [/\bsk-[A-Za-z0-9_-]{20,}/, 'API key'],
  [/\bAIza[A-Za-z0-9_-]{35}/, 'API key'],
  [/\beyJ[A-Za-z0-9_-]{10,}\.eyJ[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}/, 'signed web token'],
  [/\b[A-Z0-9_]*(?:SECRET|TOKEN|PASSWORD|API_KEY|ACCESS_KEY)[A-Z0-9_]*\s*[=:]\s*['"]?[A-Za-z0-9+/_-]{16,}/, 'credential assignment'],
];

const hits = [];
let scanned = 0;
for (const f of files) {
  if (REFUSED_FOLDERS.test(f) || REFUSED_NAMES.some((re) => re.test(basename(f)))) { hits.push(`${f}: refused by name, not opened`); continue; }
  if (BINARY.test(f) || !lstatSync(f).isFile()) continue;
  scanned++;
  readFileSync(f, 'utf8').split('\n').forEach((line, i) => {
    // Report the kind and the place, never the value.
    for (const [re, what] of PATTERNS) if (re.test(line)) hits.push(`${f}:${i + 1}: ${what}`);
  });
}
if (hits.length) { console.log(hits.join('\n')); process.exit(1); }
console.log(`no credential in ${scanned} files; ${files.length} file names clean`);
