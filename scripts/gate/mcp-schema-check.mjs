// G3-MCP-SCHEMA: verifies packages/mcp/catalog.blood against contract/schema.json with zero npm packages.
// Checks that every flattened MCP tool schema matches its contract $def (no drifted enums, missing
// required fields, or extra undocumented properties) and that tools/list stays inside the 18 KB budget.
import { existsSync, readFileSync } from 'node:fs';

const SCHEMA_PATH = 'contract/schema.json';
const CATALOG_PATH = 'packages/mcp/catalog.blood';
const MAX_TOOL_LIST_BYTES = 18_432; // 18 KiB hard ceiling
const DEFAULT_CATALOG_BUDGET_BYTES = 18_000;
const DEFAULT_DESCRIPTION_BUDGET_CHARS = 1_800;

const TOOLS = [
  { name: 'apps', schemaConst: 'APPS_SCHEMA', textConst: 'APPS_TEXT', defName: 'AppsToolRequest' },
  { name: 'browser', schemaConst: 'BROWSER_SCHEMA', textConst: 'BROWSER_TEXT', defName: 'BrowserToolRequest' },
  { name: 'computer', schemaConst: 'COMPUTER_SCHEMA', textConst: 'COMPUTER_TEXT', defName: 'ComputerToolRequest' },
];

function fail(msg) {
  console.log(msg);
  process.exit(1);
}

function isPlainObject(v) {
  return typeof v === 'object' && v !== null && !Array.isArray(v);
}

if (!existsSync(SCHEMA_PATH)) fail(`${SCHEMA_PATH}: missing`);
if (!existsSync(CATALOG_PATH)) fail(`${CATALOG_PATH}: missing`);

let contract;
try {
  contract = JSON.parse(readFileSync(SCHEMA_PATH, 'utf8'));
} catch (err) {
  fail(`${SCHEMA_PATH}: invalid JSON: ${err.message}`);
}

const defs = contract.$defs;
if (!isPlainObject(defs)) fail(`${SCHEMA_PATH}: missing $defs object`);

const catalogSource = readFileSync(CATALOG_PATH, 'utf8');
const problems = [];

function parseIntConst(name, fallback) {
  const re = new RegExp(`const\\s+${name}\\s*:\\s*u64\\s*=\\s*([0-9_]+)`);
  const m = catalogSource.match(re);
  if (!m) return fallback;
  return Number.parseInt(m[1].replaceAll('_', ''), 10);
}

function extractRawStringConst(name) {
  const re = new RegExp(`const\\s+${name}\\s*:\\s*str\\s*=\\s*r#"([\\s\\S]*?)"#`);
  const m = catalogSource.match(re);
  if (!m) {
    problems.push(`${CATALOG_PATH}: missing raw string constant ${name}`);
    return null;
  }
  return m[1];
}

function extractTextConst(name) {
  const tripleRe = new RegExp(`const\\s+${name}\\s*:\\s*str\\s*=\\s*"""\\r?\\n([\\s\\S]*?)\\r?\\n[ \\t]*"""`);
  const tm = catalogSource.match(tripleRe);
  if (tm) {
    const lines = tm[1].split(/\r?\n/);
    let indent = Infinity;
    for (const line of lines) {
      if (line.trim().length === 0) continue;
      const lead = line.match(/^[ \t]*/)[0].length;
      if (lead < indent) indent = lead;
    }
    if (!Number.isFinite(indent)) indent = 0;
    return lines.map((line) => line.slice(indent)).join('\n');
  }
  const singleRe = new RegExp(`const\\s+${name}\\s*:\\s*str\\s*=\\s*"((?:[^"\\\\]|\\\\.)*)"`);
  const sm = catalogSource.match(singleRe);
  if (sm) {
    try {
      return JSON.parse(`"${sm[1]}"`);
    } catch (err) {
      problems.push(`${CATALOG_PATH}: invalid string literal for ${name}: ${err.message}`);
      return null;
    }
  }
  problems.push(`${CATALOG_PATH}: missing string constant ${name}`);
  return null;
}

// Flatten a JSON Schema node by inlining all #/$defs/<Name> references and stripping prose descriptions.
function flattenSchema(node, stack = new Set()) {
  if (Array.isArray(node)) {
    return node.map((item) => flattenSchema(item, stack));
  }
  if (!isPlainObject(node)) return node;

  let merged = {};
  if (typeof node.$ref === 'string') {
    if (!node.$ref.startsWith('#/$defs/')) {
      problems.push(`unsupported $ref "${node.$ref}"`);
      return merged;
    }
    const targetName = node.$ref.slice('#/$defs/'.length);
    if (!Object.prototype.hasOwnProperty.call(defs, targetName)) {
      problems.push(`unresolved $ref "${node.$ref}"`);
      return merged;
    }
    if (stack.has(targetName)) {
      problems.push(`cyclic $ref "${node.$ref}"`);
      return merged;
    }
    const nextStack = new Set(stack);
    nextStack.add(targetName);
    merged = flattenSchema(defs[targetName], nextStack);
  }

  for (const [key, val] of Object.entries(node)) {
    if (key === '$ref' || key === 'description' || key === 'title') continue;
    merged[key] = flattenSchema(val, stack);
  }
  return merged;
}

function diffSchemas(expected, actual, path) {
  if (Array.isArray(expected) || Array.isArray(actual)) {
    if (!Array.isArray(expected) || !Array.isArray(actual)) {
      problems.push(`${path}: array mismatch (expected ${JSON.stringify(expected)}, got ${JSON.stringify(actual)})`);
      return;
    }
    if (expected.length !== actual.length) {
      problems.push(`${path}: length mismatch (expected ${JSON.stringify(expected)}, got ${JSON.stringify(actual)})`);
      return;
    }
    for (let i = 0; i < expected.length; i += 1) {
      diffSchemas(expected[i], actual[i], `${path}[${i}]`);
    }
    return;
  }

  if (isPlainObject(expected) && isPlainObject(actual)) {
    const expKeys = Object.keys(expected);
    const actKeys = Object.keys(actual);
    for (const k of expKeys) {
      if (!Object.prototype.hasOwnProperty.call(actual, k)) {
        problems.push(`${path}.${k}: missing in catalog.blood`);
      } else {
        diffSchemas(expected[k], actual[k], `${path}.${k}`);
      }
    }
    for (const k of actKeys) {
      if (!Object.prototype.hasOwnProperty.call(expected, k)) {
        problems.push(`${path}.${k}: extra undocumented field in catalog.blood`);
      }
    }
    return;
  }

  if (expected !== actual) {
    problems.push(`${path}: drifted value (expected ${JSON.stringify(expected)}, got ${JSON.stringify(actual)})`);
  }
}

const budgetBytes = Math.min(parseIntConst('TOOL_LIST_BUDGET_BYTES', DEFAULT_CATALOG_BUDGET_BYTES), MAX_TOOL_LIST_BYTES);
const descBudgetChars = parseIntConst('DESCRIPTION_BUDGET_CHARS', DEFAULT_DESCRIPTION_BUDGET_CHARS);
const descriptors = [];

for (const tool of TOOLS) {
  const rawSchema = extractRawStringConst(tool.schemaConst);
  const desc = extractTextConst(tool.textConst);
  if (rawSchema === null || desc === null) continue;

  if (desc.length === 0) {
    problems.push(`${CATALOG_PATH}: ${tool.textConst} must not be empty`);
  }
  if (desc.length >= descBudgetChars) {
    problems.push(`${CATALOG_PATH}: ${tool.textConst} exceeds description budget (${desc.length} >= ${descBudgetChars} chars)`);
  }
  if (desc.includes('\n')) {
    problems.push(`${CATALOG_PATH}: ${tool.textConst} must be a single line without newlines`);
  }

  let parsedCatalogSchema;
  try {
    parsedCatalogSchema = JSON.parse(rawSchema);
  } catch (err) {
    problems.push(`${CATALOG_PATH}: ${tool.schemaConst} is not valid JSON: ${err.message}`);
    continue;
  }

  if (rawSchema.includes('"$ref"')) {
    problems.push(`${CATALOG_PATH}: ${tool.schemaConst} must be flattened without $ref`);
  }

  const contractDef = defs[tool.defName];
  if (!isPlainObject(contractDef)) {
    problems.push(`${SCHEMA_PATH}: missing $defs.${tool.defName}`);
    continue;
  }

  const expected = flattenSchema(contractDef);
  diffSchemas(expected, parsedCatalogSchema, `${tool.name} (${tool.defName})`);

  descriptors.push({
    name: tool.name,
    description: desc,
    inputSchema: parsedCatalogSchema,
  });
}

const serialized = JSON.stringify({ tools: descriptors });
const totalBytes = Buffer.byteLength(serialized, 'utf8');
if (totalBytes > MAX_TOOL_LIST_BYTES || totalBytes >= budgetBytes) {
  problems.push(`tools/list payload exceeds budget (${totalBytes} bytes; limit ${budgetBytes}, hard max ${MAX_TOOL_LIST_BYTES})`);
}

if (problems.length > 0) {
  for (const p of problems) console.log(p);
  process.exit(1);
}

console.log(`${descriptors.length} MCP tool schemas match ${SCHEMA_PATH}; tools/list ${totalBytes} / ${budgetBytes} bytes (<= 18 KB)`);
