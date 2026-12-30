// S1-SITE: static GitHub Pages site checker (zero dependencies).
import { execFileSync } from 'node:child_process';
import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { dirname, join, resolve, sep } from 'node:path';

const SITE_DIR = 'site';
const SITE_URL = 'https://georgesamuelson.github.io/dracua/';
const SCHEMA_PATH = 'contract/schema.json';
const VALID_FIXTURES_DIR = 'contract/fixtures/valid';
const REQUIRED = [
  'site/index.html',
  'site/styles.css',
  'site/app.js',
  'site/data/fixtures.json',
];

const OUTCOME_EXIT_CODES = {
  confirmed: 0,
  refused: 2,
  partial: 3,
  unverifiable: 4,
  suspected_noop: 5,
};

const CANONICAL_OUTCOMES = [
  ['confirmed', 'ActionResponse.confirmed_ax_press.json'],
  ['unverifiable', 'ActionResponse.unverifiable_canvas.json'],
  ['suspected_noop', 'ActionResponse.suspected_noop_echo.json'],
  ['partial', 'ActionResponse.partial_batch.json'],
  ['refused', 'ActionResponse.refused_background_only.json'],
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

function isPlainObject(v) {
  return typeof v === 'object' && v !== null && !Array.isArray(v);
}

function deepEqual(a, b) {
  if (a === b) return true;
  if (typeof a !== typeof b || a === null || b === null) return false;
  if (Array.isArray(a) || Array.isArray(b)) {
    if (!Array.isArray(a) || !Array.isArray(b) || a.length !== b.length) return false;
    return a.every((v, i) => deepEqual(v, b[i]));
  }
  if (isPlainObject(a) && isPlainObject(b)) {
    const ka = Object.keys(a);
    const kb = Object.keys(b);
    if (ka.length !== kb.length) return false;
    return ka.every((k) => Object.prototype.hasOwnProperty.call(b, k) && deepEqual(a[k], b[k]));
  }
  return false;
}

function jsonType(v) {
  if (v === null) return 'null';
  if (Array.isArray(v)) return 'array';
  if (typeof v === 'number') return Number.isInteger(v) ? 'integer' : 'number';
  return typeof v;
}

function matchesType(v, expected) {
  const actual = jsonType(v);
  if (expected === 'number') return actual === 'number' || actual === 'integer';
  return actual === expected;
}

function validateAgainstSchema(defs, node, value, path, depth = 0) {
  const errs = [];
  if (depth > 64) {
    errs.push({ path, keyword: '$ref', message: 'maximum reference depth exceeded' });
    return errs;
  }
  if ('$ref' in node) {
    const target = node.$ref.slice('#/$defs/'.length);
    const resolved = defs[target];
    if (!resolved) {
      errs.push({ path, keyword: '$ref', message: `unresolved ${node.$ref}` });
      return errs;
    }
    errs.push(...validateAgainstSchema(defs, resolved, value, path, depth + 1));
  }
  if ('type' in node && !matchesType(value, node.type)) {
    errs.push({ path, keyword: 'type', message: `expected ${node.type}, got ${jsonType(value)}` });
    return errs;
  }
  if ('const' in node && !deepEqual(value, node.const)) {
    errs.push({ path, keyword: 'const', message: `must equal ${JSON.stringify(node.const)}` });
  }
  if ('enum' in node && !node.enum.some((opt) => deepEqual(value, opt))) {
    errs.push({ path, keyword: 'enum', message: `value ${JSON.stringify(value)} is not in enum` });
  }
  if (typeof value === 'string') {
    if ('minLength' in node && value.length < node.minLength) {
      errs.push({ path, keyword: 'minLength', message: `length ${value.length} < ${node.minLength}` });
    }
    if ('maxLength' in node && value.length > node.maxLength) {
      errs.push({ path, keyword: 'maxLength', message: `length ${value.length} > ${node.maxLength}` });
    }
    if ('pattern' in node && !new RegExp(node.pattern).test(value)) {
      errs.push({ path, keyword: 'pattern', message: `does not match ${node.pattern}` });
    }
  }
  if (typeof value === 'number') {
    if (!Number.isFinite(value)) {
      errs.push({ path, keyword: 'type', message: 'number must be finite' });
    }
    if ('minimum' in node && value < node.minimum) {
      errs.push({ path, keyword: 'minimum', message: `${value} < ${node.minimum}` });
    }
    if ('maximum' in node && value > node.maximum) {
      errs.push({ path, keyword: 'maximum', message: `${value} > ${node.maximum}` });
    }
    if ('exclusiveMinimum' in node && value <= node.exclusiveMinimum) {
      errs.push({ path, keyword: 'exclusiveMinimum', message: `${value} <= ${node.exclusiveMinimum}` });
    }
  }
  if (Array.isArray(value)) {
    if ('minItems' in node && value.length < node.minItems) {
      errs.push({ path, keyword: 'minItems', message: `items ${value.length} < ${node.minItems}` });
    }
    if ('maxItems' in node && value.length > node.maxItems) {
      errs.push({ path, keyword: 'maxItems', message: `items ${value.length} > ${node.maxItems}` });
    }
    if ('items' in node) {
      value.forEach((item, i) => {
        errs.push(...validateAgainstSchema(defs, node.items, item, `${path}/${i}`, depth + 1));
      });
    }
  }
  if (isPlainObject(value)) {
    if ('required' in node) {
      for (const req of node.required) {
        if (!Object.prototype.hasOwnProperty.call(value, req)) {
          errs.push({ path: `${path}/${req}`, keyword: 'required', message: `missing required property "${req}"` });
        }
      }
    }
    if ('dependentRequired' in node) {
      for (const [prop, reqs] of Object.entries(node.dependentRequired)) {
        if (Object.prototype.hasOwnProperty.call(value, prop)) {
          for (const req of reqs) {
            if (!Object.prototype.hasOwnProperty.call(value, req)) {
              errs.push({
                path: `${path}/${req}`,
                keyword: 'dependentRequired',
                message: `property "${prop}" requires "${req}"`,
              });
            }
          }
        }
      }
    }
    const props = node.properties ?? {};
    for (const [k, v] of Object.entries(value)) {
      if (Object.prototype.hasOwnProperty.call(props, k)) {
        errs.push(...validateAgainstSchema(defs, props[k], v, `${path}/${k}`, depth + 1));
      } else if (node.additionalProperties === false) {
        errs.push({ path: `${path}/${k}`, keyword: 'additionalProperties', message: `unexpected property "${k}"` });
      }
    }
  }
  if ('allOf' in node) {
    for (const sub of node.allOf) {
      errs.push(...validateAgainstSchema(defs, sub, value, path, depth + 1));
    }
  }
  if ('if' in node && 'then' in node) {
    const condErrs = validateAgainstSchema(defs, node.if, value, path, depth + 1);
    if (condErrs.length === 0) {
      errs.push(...validateAgainstSchema(defs, node.then, value, path, depth + 1));
    }
  }
  return errs;
}

// 1. Required files exist and are nonempty.
for (const file of REQUIRED) {
  if (!existsSync(file) || !statSync(file).size) {
    problems.push(`${file}: missing or empty`);
  }
}

const allSiteFiles = walkFiles(SITE_DIR);

// 2. Check HTML: CSP, local links, external scripts/styles/images, single <h1>, disclosure label.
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

  // Strict CSP meta tag present and free of ineffective frame-ancestors directive.
  const cspTag = html.match(/<meta\b[^>]*http-equiv\s*=\s*["']Content-Security-Policy["'][^>]*>/i)?.[0] ?? '';
  if (!cspTag) {
    problems.push('site/index.html: missing strict Content-Security-Policy <meta> tag');
  } else {
    const cspMatch = cspTag.match(/\bcontent\s*=\s*(?:"([^"]+)"|'([^']+)')/i);
    const cspContent = cspMatch?.[1] ?? cspMatch?.[2] ?? '';
    if (!/default-src\s+'self'/i.test(cspContent)) {
      problems.push("site/index.html: CSP must declare default-src 'self'");
    }
    if (/\bframe-ancestors\b/i.test(cspContent)) {
      problems.push('site/index.html: ineffective frame-ancestors directive is forbidden in <meta> CSP');
    }
  }

  // External <script src="http(s)://...">
  for (const m of html.matchAll(/<script\b[^>]*\bsrc\s*=\s*["'](https?:\/\/[^"']+)["'][^>]*>/gi)) {
    problems.push(`site/index.html: external script is forbidden: ${m[1]}`);
  }

  // External <img src="http(s)://...">
  for (const m of html.matchAll(/<img\b[^>]*\bsrc\s*=\s*["'](https?:\/\/[^"']+)["'][^>]*>/gi)) {
    problems.push(`site/index.html: external image is forbidden: ${m[1]}`);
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

  // Social card images need absolute URLs. Each one must be this site's own, and exist here as a nonempty file.
  for (const [tag] of html.matchAll(/<meta\b[^>]*>/gi)) {
    const attr = (name) => tag.match(new RegExp(`\\s${name}\\s*=\\s*(?:"([^"]*)"|'([^']*)')`, 'i'))?.slice(1).find((v) => v !== undefined);
    const card = (attr('property') ?? attr('name') ?? '').trim().toLowerCase();
    if (!/^(?:og:image(?::url|:secure_url)?|twitter:image(?::src)?)$/.test(card)) continue;
    const url = (attr('content') ?? '').trim();
    if (!url.startsWith(SITE_URL)) {
      problems.push(`site/index.html: ${card} must be under ${SITE_URL}: ${url || '(empty)'}`);
      continue;
    }
    const target = resolve(siteRoot, url.slice(SITE_URL.length).split(/[?#]/)[0]);
    const stat = target.startsWith(siteRoot + sep) ? statSync(target, { throwIfNoEntry: false }) : undefined;
    if (!stat?.isFile() || stat.size === 0) {
      problems.push(`site/index.html: ${card} does not resolve to a nonempty file in site/: ${url}`);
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

// 4. Check JS: syntax check, no external http(s) fetch URLs, and no pure white canvas colors.
if (existsSync('site/app.js')) {
  const js = readFileSync('site/app.js', 'utf8');
  for (const m of js.matchAll(/\bfetch\s*\(\s*["'`](https?:\/\/[^"'`]+)["'`]/gi)) {
    problems.push(`site/app.js: external network fetch is forbidden: ${m[1]}`);
  }
  if (/#(?:fff|ffffff)(?![0-9a-f])/i.test(js) || /rgba?\(\s*255\s*,\s*255\s*,\s*255\b/i.test(js)) {
    problems.push('site/app.js: pure white color (#fff/#ffffff/rgb(255,255,255)) is forbidden; use warm ivory #F4E9D4');
  }
  try {
    execFileSync(process.execPath, ['--check', 'site/app.js'], { stdio: 'pipe' });
  } catch (err) {
    const detail = (err.stderr ? err.stderr.toString('utf8') : err.message).trim().split('\n')[0];
    problems.push(`site/app.js: syntax error: ${detail}`);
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

// 6. All JSON files under site/ parse cleanly, and site/data/fixtures.json validates against contract/schema.json.
let jsonCount = 0;
let validatedPayloads = 0;
let fixturesDoc = null;
for (const file of allSiteFiles) {
  if (!file.endsWith('.json')) continue;
  jsonCount += 1;
  try {
    const parsed = JSON.parse(readFileSync(file, 'utf8'));
    if (file === 'site/data/fixtures.json') fixturesDoc = parsed;
  } catch (err) {
    problems.push(`${file}: invalid JSON: ${err.message}`);
  }
}

if (fixturesDoc !== null) {
  if (!existsSync(SCHEMA_PATH)) {
    problems.push(`${SCHEMA_PATH}: missing for site fixture validation`);
  } else {
    let schema;
    try {
      schema = JSON.parse(readFileSync(SCHEMA_PATH, 'utf8'));
    } catch (err) {
      problems.push(`${SCHEMA_PATH}: invalid JSON: ${err.message}`);
    }
    const defs = schema?.$defs;
    if (!isPlainObject(defs) || !isPlainObject(defs.ActionResponse)) {
      problems.push(`${SCHEMA_PATH}: missing $defs.ActionResponse`);
    } else if (!isPlainObject(fixturesDoc.outcomes) || Object.keys(fixturesDoc.outcomes).length === 0) {
      problems.push('site/data/fixtures.json: missing nonempty outcomes map');
    } else {
      for (const [key, entry] of Object.entries(fixturesDoc.outcomes)) {
        if (!isPlainObject(entry) || !isPlainObject(entry.payload)) {
          problems.push(`site/data/fixtures.json: outcomes.${key} must contain a payload object`);
          continue;
        }
        const errs = validateAgainstSchema(defs, defs.ActionResponse, entry.payload, '');
        if (errs.length > 0) {
          const detail = errs.map((e) => `${e.path || '/'} [${e.keyword}] ${e.message}`).join('; ');
          problems.push(`site/data/fixtures.json: outcomes.${key}.payload failed ActionResponse schema (${detail})`);
        } else {
          validatedPayloads += 1;
        }
        const expectedExit = OUTCOME_EXIT_CODES[entry.payload.outcome];
        if (typeof expectedExit === 'number' && entry.exit_code !== expectedExit) {
          problems.push(
            `site/data/fixtures.json: outcomes.${key}.exit_code is ${entry.exit_code}, expected ${expectedExit} for "${entry.payload.outcome}"`,
          );
        }
      }

      // Verify canonical contract fixture parity for the five core outcomes.
      for (const [outcomeKey, fixtureFile] of CANONICAL_OUTCOMES) {
        const entry = fixturesDoc.outcomes[outcomeKey];
        const canonicalPath = join(VALID_FIXTURES_DIR, fixtureFile);
        if (!entry) {
          problems.push(`site/data/fixtures.json: missing canonical outcome "${outcomeKey}"`);
          continue;
        }
        if (!existsSync(canonicalPath)) {
          problems.push(`${canonicalPath}: missing canonical contract fixture`);
          continue;
        }
        const canonical = JSON.parse(readFileSync(canonicalPath, 'utf8'));
        if (!deepEqual(entry.payload, canonical)) {
          problems.push(`site/data/fixtures.json: outcomes.${outcomeKey}.payload drifted from ${canonicalPath}`);
        }
      }
    }
  }
}

if (problems.length) {
  console.log(problems.join('\n'));
  console.log(`${problems.length} site problem(s)`);
  process.exit(1);
}

console.log(
  `site ok (${allSiteFiles.length} files, ${jsonCount} JSON fixture file(s), ${validatedPayloads} ActionResponse payloads verified, zero external assets, ivory palette locked)`,
);
