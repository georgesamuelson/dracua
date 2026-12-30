// X3 to X6: US English, serial commas, repository hygiene, and stale references.
// Usage: doc-hygiene.mjs --only us-english|oxford|hygiene|stale
import { execFileSync } from 'node:child_process';
import { existsSync, lstatSync, readFileSync, statSync } from 'node:fs';

const SELF = 'scripts/gate/doc-hygiene.mjs';
const BANNED = 'scripts/gate/banned-terms.txt';
const SCHEMA_ID = 'https://github.com/georgesamuelson/dracua/contract/schema.json';
const MEDIA = /\.(png|jpe?g|webp|gif|ico|mp4|mov|webm|wav|mp3|woff2?|ttf|otf|pdf|zip)$/i;

const repoFiles = execFileSync('git', ['ls-files', '-co', '--exclude-standard', '-z'], { encoding: 'utf8' })
  .split('\0').filter((f) => f && existsSync(f));
const textFiles = repoFiles.filter((f) => !MEDIA.test(f) && lstatSync(f).isFile());
const problems = [];
const read = (f) => readFileSync(f, 'utf8');

function done(message) {
  if (problems.length) { console.log(problems.join('\n')); console.log(`${problems.length} problem(s)`); process.exit(1); }
  console.log(message);
}

// ---------------------------------------------------------------- X3
const BRITISH = {
  colour: 'color', colours: 'colors', coloured: 'colored', behaviour: 'behavior', behaviours: 'behaviors', favour: 'favor', favourite: 'favorite',
  honour: 'honor', honours: 'honors', labour: 'labor', neighbour: 'neighbor', centre: 'center', centred: 'centered', metre: 'meter', metres: 'meters',
  litre: 'liter', theatre: 'theater', fibre: 'fiber', analyse: 'analyze', analysed: 'analyzed', analysing: 'analyzing', catalogue: 'catalog',
  dialogue: 'dialog', programme: 'program', defence: 'defense', offence: 'offense', licence: 'license', licences: 'licenses', practise: 'practice',
  grey: 'gray', greyed: 'grayed', towards: 'toward', afterwards: 'afterward', whilst: 'while', amongst: 'among', learnt: 'learned', spelt: 'spelled',
  cancelled: 'canceled', cancelling: 'canceling', modelling: 'modeling', modelled: 'modeled', labelled: 'labeled', labelling: 'labeling',
  signalled: 'signaled', signalling: 'signaling', travelling: 'traveling', fulfil: 'fulfill', enrol: 'enroll', judgement: 'judgment', ageing: 'aging',
  acknowledgement: 'acknowledgment', aluminium: 'aluminum', sceptical: 'skeptical', artefact: 'artifact', artefacts: 'artifacts', manoeuvre: 'maneuver',
  cheque: 'check', kerb: 'curb', tyre: 'tire', jewellery: 'jewelry', storey: 'story', plough: 'plow', draught: 'draft',
};
const ISE = 'organ recogn normal optim initial serial summar synchron minim maxim priorit custom final author util visual standard categor token general special real character'.split(' ');
const BRITISH_RE = new RegExp(`\\b(?:${Object.keys(BRITISH).join('|')}|(?:de|re|un)?(?:${ISE.join('|')})is(?:e|es|ed|er|ers|ing|ation|ations))\\b`, 'gi');

function usEnglish() {
  const files = textFiles.filter((f) => f !== SELF);
  for (const f of files) read(f).split('\n').forEach((line, i) => {
    for (const [word] of line.matchAll(BRITISH_RE)) {
      problems.push(`${f}:${i + 1}: "${word}" -> "${BRITISH[word.toLowerCase()] ?? word.replace(/is(?=e|i|a)/i, 'iz')}"`);
    }
  });
  done(`US English in ${files.length} files`);
}

// ---------------------------------------------------------------- X4
// Flags "A, B and C" with short items. It skips anything that is not George's prose: front matter,
// code, tables, headings, quotes, links' targets, and lines marked <!-- oxford-ignore -->.
const OPENERS = /^(?:if|when|whenever|after|before|once|while|because|since|for|in|on|at|by|with|without|from|under|until|unless|as|to|although|though|however|then|today|also|finally|instead|so|but|and|or|which|where|otherwise|first|second|next|later|here|there|yes|no|given|during|between|both|either|per|beyond|besides|despite|like|unlike|over)\b/i;
const NOT_AN_ITEM = /^(?:not|never|but|so|which|who|whose|where|when|then|and|or|nor|including|such|with|without|because|while|if|even|only|it|they|you|we|he|she|this|that|these|those|there|both|either|as|just|since|until|unless|after|before)\b/i;
const LIST = /([\w'’%/.-]+(?: [\w'’%/.-]+){0,3}), ([\w'’%/.-]+(?: [\w'’%/.-]+){0,3}) (and|or) (?!so\b|then\b|not\b|never\b)[\w'’]/g;

function proseBlocks(text) {
  const lines = text.replace(/^---\n[\s\S]*?\n---\n/, (m) => '\n'.repeat(m.split('\n').length - 1)).split('\n');
  const blocks = [];
  let fence = null, current = null;
  lines.forEach((raw, i) => {
    const mark = raw.match(/^\s*(`{3,}|~{3,})/)?.[1];
    if (mark) { if (!fence) fence = mark; else if (mark[0] === fence[0] && mark.length >= fence.length) fence = null; current = null; return; }
    if (fence) return;
    if (!raw.trim() || /^\s*(\||>|#)/.test(raw) || raw.includes('<!-- oxford-ignore -->')) { current = null; return; }
    if (/^\s*([-*+]|\d+[.)])\s/.test(raw)) current = null;
    if (!current) blocks.push(current = { line: i + 1, text: '' });
    current.text += ` ${raw.trim()}`;
  });
  return blocks;
}

function missingSerialCommas(text) {
  const found = [];
  for (const { line, text: block } of proseBlocks(text)) {
    const plain = block
      .replace(/^ ?(?:[-*+]|\d+[.)])\s+(?:\[[ xX]\]\s+)?/, '')
      .replace(/(`+)[\s\S]*?\1/g, 'CODE')
      .replace(/<!--[\s\S]*?-->|<[^>]+>/g, ' ')
      .replace(/!?\[([^\]]*)\]\([^)]*\)/g, '$1')
      .replace(/https?:\/\/\S+/g, 'URL')
      .replace(/"[^"]*"|“[^”]*”/g, 'QUOTE')
      .replace(/[*_]{1,3}(?=\S)|(?<=\S)[*_]{1,3}/g, '');
    // Text in parentheses is read on its own, so it cannot cut a list in half.
    const asides = [...plain.matchAll(/\(([^()]*)\)/g)].map((m) => m[1]);
    const clauses = [plain.replace(/\s*\([^()]*\)/g, ''), ...asides].flatMap((t) => t.split(/[.!?](?=\s|$)|[;:\u2014]|\s-\s/));
    for (const clause of clauses) {
      const text = clause.trim().replace(/\s+/g, ' ');
      for (const m of text.matchAll(LIST)) {
        const before = text.slice(0, m.index + m[1].length);
        const single = !before.includes(',');
        if (single && OPENERS.test(text)) continue;
        if (NOT_AN_ITEM.test(m[2])) continue;
        // "A, B and C, and D" already closes with a serial comma; "B and C" is one item.
        if (/^[^,]*,.*\b(?:and|or)\b/.test(text.slice(m.index + m[0].length))) continue;
        found.push({ line, text: m[0] });
      }
    }
  }
  return found;
}

function oxford() {
  const files = textFiles.filter((f) => /\.(md|txt)$/.test(f) && f !== BANNED);
  for (const f of files) for (const hit of missingSerialCommas(read(f))) problems.push(`${f}:${hit.line}: missing serial comma: "${hit.text}..."`);
  done(`serial commas in ${files.length} prose files`);
}

// ---------------------------------------------------------------- X5
const REQUIRED = [
  '.blood-version', '.gitignore', 'AGENTS.md', 'CLAUDE.md', 'KICKOFF_PROMPT.md', 'LICENSE', 'ORIGIN.md', 'README.md', 'SPEC.md', 'workspace.blood',
  'contract/schema.json', 'docs/DECISIONS.tsv', 'docs/GITHUB-SETUP.md', 'docs/ISSUES-BACKLOG.md', 'docs/RESEARCH-SYNTHESIS.md',
  'docs/action-support.md', 'docs/dracua_blueprint.md', '.agents/rules/blood-idioms.md', '.agents/rules/macos-ffi.md',
  '.agents/rules/mcp-contract.md', '.agents/skills/dracua/SKILL.md',
];

function hygiene() {
  for (const f of REQUIRED) if (!existsSync(f) || !statSync(f).size) problems.push(`${f}: missing or empty`);
  const size = existsSync('AGENTS.md') ? statSync('AGENTS.md').size : 0;
  if (size >= 24000) problems.push(`AGENTS.md: ${size} bytes, must stay under 24000`);
  if (existsSync('CLAUDE.md')) {
    if (lstatSync('CLAUDE.md').isSymbolicLink()) problems.push('CLAUDE.md: must be a real file, not a symlink');
    else if (read('CLAUDE.md') !== '@AGENTS.md\n') problems.push('CLAUDE.md: must contain exactly "@AGENTS.md"');
  }
  if (existsSync('LICENSE') && !read('LICENSE').startsWith('MIT License\n\nCopyright (c) 2026 George Samuelson\n')) problems.push('LICENSE: must be MIT, Copyright (c) 2026 George Samuelson');
  if (existsSync('docs/DECISIONS.tsv')) {
    const [header, ...rows] = read('docs/DECISIONS.tsv').trimEnd().split('\n');
    if (header !== 'id\tdate\tkind\tdecision_or_unit\twhy\tevidence') problems.push('docs/DECISIONS.tsv: header is wrong');
    rows.forEach((r, i) => { if (r.split('\t').length !== 6) problems.push(`docs/DECISIONS.tsv:${i + 2}: need 6 columns`); });
  }
  for (const f of repoFiles) {
    if (/(^|\/)(\.blood|recordings|trajectories|\.session-resume)\//.test(f)) problems.push(`${f}: must never be committed`);
    else if (MEDIA.test(f) && !f.startsWith('site/assets/')) problems.push(`${f}: media belongs only in site/assets/`);
  }
  done(`${REQUIRED.length} required files; AGENTS.md ${size} bytes; no caches, recordings, or stray media`);
}

// ---------------------------------------------------------------- X6
function stale() {
  // Built from fragments so the retired owner handle never appears in the repository.
  const handle = ['always', 'the', 'goal'].join('');
  const terms = existsSync(BANNED) ? read(BANNED).split('\n').map((t) => t.trim()).filter((t) => t && !t.startsWith('#')) : [];
  if (!terms.length) problems.push(`${BANNED}: missing or empty`);
  const escape = (t) => t.replace(/[.*+?^${}()|[\]\\]/g, '\\$&').replace(/[\s_-]+/g, '[\\s_-]*');
  const banned = terms.map((t) => new RegExp(`(?<![a-z0-9])${escape(t)}(?![a-z0-9])`, 'i'));
  for (const f of repoFiles) {
    if (f === BANNED) continue;
    const lines = [f, ...(textFiles.includes(f) ? read(f).split('\n') : [])];
    // The message names the place, not the term, so logs stay clean too.
    lines.forEach((line, i) => {
      const at = i ? `${f}:${i}` : `${f} (file name)`;
      if (line.toLowerCase().includes(handle)) problems.push(`${at}: retired owner handle`);
      banned.forEach((re, n) => { if (re.test(line)) problems.push(`${at}: banned term ${n + 1} from ${BANNED}`); });
    });
  }
  let id;
  try { id = JSON.parse(read('contract/schema.json')).$id; } catch { /* reported below */ }
  if (id !== SCHEMA_ID) problems.push(`contract/schema.json: $id must be ${SCHEMA_ID}`);
  done(`no stale owner or banned name in ${repoFiles.length} files; schema $id is canonical`);
}

const modes = { 'us-english': usEnglish, oxford, hygiene, stale };
const mode = process.argv[2] === '--only' ? modes[process.argv[3]] : undefined;
if (!mode) { console.log(`usage: ${SELF} --only ${Object.keys(modes).join('|')}`); process.exit(2); }
mode();
