// S1-SITE: static GitHub Pages site checker (zero dependencies).
import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';

const SITE_DIR = 'site';
const REQUIRED = [
  'site/index.html',
  'site/styles.css',
  'site/app.js',
  'site/data/fixtures.json',
];

const problems = [];

function walkFiles(dir) {
  const out = [];
  if (!existsSync(dir)) return out;
  for (const entry of readdirSync(dir, { withFileTypes: true })) {
    const full = join(dir, entry.name);
    if (entry.isDirectory()) out.push(...walkFiles(full));
    else if (entry.isFile()) out.push(full);
  }
  return out;
}

// 1. Required files exist and are nonempty.
for (const file of REQUIRED) {
  if (!existsSync(file) || !statSync(file).size) {
    problems.push(`${file}: missing or empty`);
  }
}

const allSiteFiles = walkFiles(SITE_DIR);

// 2. Check HTML: local links, external runtime scripts/styles, single <h1>, disclosure label.
if (existsSync('site/index.html')) {
  const html = readFileSync('site/index.html', 'utf8');

  // Count <h1> tags.
  const h1Matches = html.match(/<h1\b[^>]*>/gi) ?? [];
  if (h1Matches.length !== 1) {
    problems.push(`site/index.html: expected exactly 1 <h1>, found ${h1Matches.length}`);
  }

  // Simulated demo disclosure label.
  if (!/simulated from static contract fixtures/i.test(html)) {
    problems.push('site/index.html: missing simulated demo disclosure label ("Simulated from static contract fixtures")');
  }

  // External <script src="http(s)://...">
  for (const m of html.matchAll(/<script\b[^>]*\bsrc\s*=\s*["'](https?:\/\/[^"']+)["'][^>]*>/gi)) {
    problems.push(`site/index.html: external script is forbidden: ${m[1]}`);
  }

  // External <link ... href="http(s)://..."> for stylesheets, preconnect, or fonts.
  for (const m of html.matchAll(/<link\b[^>]*>/gi)) {
    const tag = m[0];
    const rel = (tag.match(/\brel\s*=\s*["']([^"']+)["']/i)?.[1] ?? '').toLowerCase();
    const href = tag.match(/\bhref\s*=\s*["']([^"']+)["']/i)?.[1] ?? '';
    if (/^https?:\/\//i.test(href) && /(stylesheet|preconnect|preload|dns-prefetch)/i.test(rel)) {
      problems.push(`site/index.html: external ${rel} link is forbidden: ${href}`);
    }
  }

  // Every local href/src resolves on disk.
  const siteRoot = resolve(SITE_DIR);
  for (const m of html.matchAll(/\b(?:href|src)\s*=\s*["']([^"']+)["']/gi)) {
    const raw = m[1].trim();
    if (!raw || raw.startsWith('#') || /^(?:https?:|mailto:|data:|javascript:)/i.test(raw)) continue;
    const clean = raw.split('#')[0].split('?')[0];
    if (!clean) continue;
    const target = resolve(dirname('site/index.html'), clean);
    if (!target.startsWith(siteRoot) || !existsSync(target)) {
      problems.push(`site/index.html: broken local asset link: ${raw}`);
    }
  }
}

// 3. Check CSS: no external @import/url, no pure white text, prefers-reduced-motion present.
if (existsSync('site/styles.css')) {
  const rawCss = readFileSync('site/styles.css', 'utf8');
  const css = rawCss.replace(/\/\*[\s\S]*?\*\//g, '');

  // External @import or url(http(s)://...)
  for (const m of css.matchAll(/@import\s+(?:url\()?["']?(https?:\/\/[^"'\s)]+)/gi)) {
    problems.push(`site/styles.css: external @import is forbidden: ${m[1]}`);
  }
  for (const m of css.matchAll(/url\(\s*["']?(https?:\/\/[^"'\s)]+)["']?\s*\)/gi)) {
    problems.push(`site/styles.css: external url() is forbidden: ${m[1]}`);
  }

  // Pure white checks.
  if (/#(?:fff|ffffff)(?![0-9a-f])/i.test(css)) {
    problems.push('site/styles.css: pure white hex color (#fff/#ffffff) is forbidden; use warm ivory #F4E9D4');
  }
  if (/rgba?\(\s*255\s*,\s*255\s*,\s*255\b/i.test(css)) {
    problems.push('site/styles.css: pure white rgb(255, 255, 255) is forbidden; use warm ivory #F4E9D4');
  }
  if (/(?:^|[;{\s])color\s*:\s*white\b/i.test(css)) {
    problems.push('site/styles.css: pure white color keyword ("color: white") is forbidden; use warm ivory #F4E9D4');
  }

  // Reduced-motion media query.
  if (!/@media\s*\([^)]*prefers-reduced-motion\s*:\s*reduce[^)]*\)/i.test(css)) {
    problems.push('site/styles.css: missing @media (prefers-reduced-motion: reduce) support');
  }
}

// 4. Check JS: no external http(s) fetch/script URLs.
if (existsSync('site/app.js')) {
  const js = readFileSync('site/app.js', 'utf8');
  for (const m of js.matchAll(/\bfetch\s*\(\s*["'`](https?:\/\/[^"'`]+)["'`]/gi)) {
    problems.push(`site/app.js: external network fetch is forbidden: ${m[1]}`);
  }
}

// 5. No draft font files or prohibited media tracked in site/.
const FONT_EXT = /\.(ttf|otf|woff2?|eot)$/i;
const PROHIBITED_MEDIA = /\.(mp4|mov|webm|avi|mkv|wav|mp3|m4a|psd|ai|fig|sketch)$/i;
for (const file of allSiteFiles) {
  if (FONT_EXT.test(file)) {
    if (/(draft|disappointment)/i.test(file) || !file.startsWith('site/assets/fonts/')) {
      problems.push(`${file}: draft or unapproved font file is forbidden in site/`);
    }
  }
  if (PROHIBITED_MEDIA.test(file)) {
    problems.push(`${file}: prohibited media file in site/`);
  }
}

// 6. All JSON files under site/ parse cleanly.
let jsonCount = 0;
for (const file of allSiteFiles) {
  if (!file.endsWith('.json')) continue;
  jsonCount += 1;
  try {
    JSON.parse(readFileSync(file, 'utf8'));
  } catch (err) {
    problems.push(`${file}: invalid JSON: ${err.message}`);
  }
}

if (problems.length) {
  console.log(problems.join('\n'));
  console.log(`${problems.length} site problem(s)`);
  process.exit(1);
}

console.log(`site ok (${allSiteFiles.length} files, ${jsonCount} JSON fixture file(s), zero external assets, ivory palette locked)`);
