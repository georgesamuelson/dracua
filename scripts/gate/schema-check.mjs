// G3: validates contract/schema.json and every valid and invalid fixture with zero npm packages.
// Rejects any schema keyword it does not implement so rules cannot be silently skipped.
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

const SCHEMA_PATH = 'contract/schema.json';
const VALID_DIR = 'contract/fixtures/valid';
const INVALID_DIR = 'contract/fixtures/invalid';
const EXPECTED_META = 'https://json-schema.org/draft/2020-12/schema';
const EXPECTED_ID = 'https://github.com/georgesamuelson/dracua/contract/schema.json';
const EXPECTED_NAMESPACE = 'dracua';
const EXPECTED_PROTOCOL = 1;

const REQUIRED_DEFS = [
  'SessionMode',
  'ExecutionSubstrate',
  'ActionRung',
  'OutcomeStatus',
  'SurfaceKind',
  'TrustScope',
  'FailureStage',
  'Route',
  'DeliveryStatus',
  'CoordSpace',
  'ScreenshotPolicy',
  'TrajectoryImagePolicy',
  'CheckState',
  'ActionOp',
  'RefusalCode',
  'EscalationHint',
  'Evidence',
  'DeliveryReceipt',
  'StepResult',
  'NormalizedRect',
  'DisplayInfo',
  'PermissionReport',
  'VerifyPredicate',
  'VerifyResponse',
  'ErrorEnvelope',
  'ForegroundGrantPolicy',
  'CapabilityManifest',
  'UIElement',
  'CaptureInfo',
  'SnapshotBudget',
  'ViewSnapshot',
  'ActionStep',
  'ActionResponse',
  'TargetSelector',
  'ScriptSpec',
  'ComputerToolRequest',
  'AppsToolRequest',
  'BrowserToolRequest',
  'IpcMethod',
  'SessionState',
  'SessionSummary',
  'StartParams',
  'StartResult',
  'StopParams',
  'StopResult',
  'InspectParams',
  'CaptureParams',
  'ActParams',
  'IpcRequest',
  'IpcResponse',
  'HandoffReason',
  'HandoffStatus',
  'BrowserHandoff',
  'BrowserTargetSummary',
  'ApprovalSource',
  'HumanIpcMethod',
  'HumanConfirmHandoffParams',
  'HumanGrantPersistentProfileParams',
  'HumanIpcRequest',
  'HumanHandoffEntry',
  'ProfileGrantReceipt',
  'HumanIpcResponse',
];

const ROOT_KEYWORDS = new Set([
  '$schema', '$id', 'title', 'description', 'version',
  'x-dracua-protocol', 'x-dracua-namespace', 'x-dracua-skills', '$defs',
]);

const SCHEMA_KEYWORDS = new Set([
  'title', 'description', 'default', '$ref', 'type', 'enum', 'const',
  'properties', 'required', 'additionalProperties', 'dependentRequired',
  'items', 'minItems', 'maxItems',
  'minimum', 'maximum', 'exclusiveMinimum',
  'minLength', 'maxLength', 'pattern',
  'allOf', 'if', 'then',
]);

const VALID_TYPES = new Set(['object', 'array', 'string', 'number', 'integer', 'boolean', 'null']);
const problems = [];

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
    const ka = Object.keys(a), kb = Object.keys(b);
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

function fail(msg) {
  console.log(msg);
  process.exit(1);
}

if (!existsSync(SCHEMA_PATH)) fail(`${SCHEMA_PATH}: missing`);

let schema;
try {
  schema = JSON.parse(readFileSync(SCHEMA_PATH, 'utf8'));
} catch (err) {
  fail(`${SCHEMA_PATH}: invalid JSON: ${err.message}`);
}

if (!isPlainObject(schema)) fail(`${SCHEMA_PATH}: root must be an object`);

for (const key of Object.keys(schema)) {
  if (!ROOT_KEYWORDS.has(key)) problems.push(`${SCHEMA_PATH}: unsupported root keyword "${key}"`);
}
if (schema.$schema !== EXPECTED_META) problems.push(`${SCHEMA_PATH}: $schema must be ${EXPECTED_META}`);
if (schema.$id !== EXPECTED_ID) problems.push(`${SCHEMA_PATH}: $id must be ${EXPECTED_ID}`);
if (schema['x-dracua-namespace'] !== EXPECTED_NAMESPACE) {
  problems.push(`${SCHEMA_PATH}: x-dracua-namespace must be "${EXPECTED_NAMESPACE}"`);
}
if (schema['x-dracua-protocol'] !== EXPECTED_PROTOCOL) {
  problems.push(`${SCHEMA_PATH}: x-dracua-protocol must be ${EXPECTED_PROTOCOL}`);
}
if (typeof schema.version !== 'string' || !schema.version.length) {
  problems.push(`${SCHEMA_PATH}: version must be a nonempty string`);
}
if (!isPlainObject(schema.$defs)) {
  fail(`${SCHEMA_PATH}: missing $defs object`);
}

const defs = schema.$defs;
for (const name of REQUIRED_DEFS) {
  if (!isPlainObject(defs[name])) problems.push(`${SCHEMA_PATH}: missing required $defs.${name}`);
}

// Meta-validate every schema node and resolve every $ref.
function checkSchemaNode(node, path) {
  if (!isPlainObject(node)) {
    problems.push(`${path}: schema node must be an object`);
    return;
  }
  for (const key of Object.keys(node)) {
    if (!SCHEMA_KEYWORDS.has(key)) {
      problems.push(`${path}: unsupported schema keyword "${key}"`);
    }
  }
  if ('$ref' in node) {
    if (typeof node.$ref !== 'string' || !node.$ref.startsWith('#/$defs/')) {
      problems.push(`${path}.$ref: must target #/$defs/<Name>, got ${JSON.stringify(node.$ref)}`);
    } else {
      const target = node.$ref.slice('#/$defs/'.length);
      if (!Object.prototype.hasOwnProperty.call(defs, target)) {
        problems.push(`${path}.$ref: unresolved target "${node.$ref}"`);
      }
    }
  }
  if ('type' in node) {
    if (typeof node.type !== 'string' || !VALID_TYPES.has(node.type)) {
      problems.push(`${path}.type: unsupported type ${JSON.stringify(node.type)}`);
    }
  }
  if ('enum' in node && (!Array.isArray(node.enum) || node.enum.length === 0)) {
    problems.push(`${path}.enum: must be a nonempty array`);
  }
  if ('required' in node) {
    if (!Array.isArray(node.required) || node.required.some((k) => typeof k !== 'string')) {
      problems.push(`${path}.required: must be an array of strings`);
    }
  }
  if ('additionalProperties' in node && typeof node.additionalProperties !== 'boolean') {
    problems.push(`${path}.additionalProperties: only boolean values are supported`);
  }
  if ('dependentRequired' in node) {
    if (!isPlainObject(node.dependentRequired)) {
      problems.push(`${path}.dependentRequired: must be an object`);
    } else {
      for (const [k, reqs] of Object.entries(node.dependentRequired)) {
        if (!Array.isArray(reqs) || reqs.some((r) => typeof r !== 'string')) {
          problems.push(`${path}.dependentRequired.${k}: must be an array of strings`);
        }
      }
    }
  }
  if ('properties' in node) {
    if (!isPlainObject(node.properties)) {
      problems.push(`${path}.properties: must be an object`);
    } else {
      for (const [k, sub] of Object.entries(node.properties)) {
        checkSchemaNode(sub, `${path}.properties.${k}`);
      }
    }
  }
  if ('items' in node) {
    checkSchemaNode(node.items, `${path}.items`);
  }
  if ('pattern' in node) {
    if (typeof node.pattern !== 'string') {
      problems.push(`${path}.pattern: must be a string`);
    } else {
      try { new RegExp(node.pattern); } catch (err) {
        problems.push(`${path}.pattern: invalid regex: ${err.message}`);
      }
    }
  }
  for (const numKey of ['minimum', 'maximum', 'exclusiveMinimum', 'minLength', 'maxLength', 'minItems', 'maxItems']) {
    if (numKey in node && typeof node[numKey] !== 'number') {
      problems.push(`${path}.${numKey}: must be a number`);
    }
  }
  if ('allOf' in node) {
    if (!Array.isArray(node.allOf)) {
      problems.push(`${path}.allOf: must be an array`);
    } else {
      node.allOf.forEach((sub, i) => checkSchemaNode(sub, `${path}.allOf[${i}]`));
    }
  }
  if ('if' in node) {
    checkSchemaNode(node.if, `${path}.if`);
    if (!('then' in node)) problems.push(`${path}: "if" requires "then"`);
  }
  if ('then' in node) {
    checkSchemaNode(node.then, `${path}.then`);
    if (!('if' in node)) problems.push(`${path}: "then" requires "if"`);
  }
}

for (const [name, def] of Object.entries(defs)) {
  checkSchemaNode(def, `$defs.${name}`);
}

function validate(node, value, path, depth = 0) {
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
    errs.push(...validate(resolved, value, path, depth + 1));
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
        errs.push(...validate(node.items, item, `${path}/${i}`, depth + 1));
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
        errs.push(...validate(props[k], v, `${path}/${k}`, depth + 1));
      } else if (node.additionalProperties === false) {
        errs.push({ path: `${path}/${k}`, keyword: 'additionalProperties', message: `unexpected property "${k}"` });
      }
    }
  }
  if ('allOf' in node) {
    for (const sub of node.allOf) {
      errs.push(...validate(sub, value, path, depth + 1));
    }
  }
  if ('if' in node && 'then' in node) {
    const condErrs = validate(node.if, value, path, depth + 1);
    if (condErrs.length === 0) {
      errs.push(...validate(node.then, value, path, depth + 1));
    }
  }
  return errs;
}

function listFixtures(dir) {
  if (!existsSync(dir)) {
    problems.push(`${dir}: missing directory`);
    return [];
  }
  return readdirSync(dir)
    .filter((name) => name.endsWith('.json'))
    .sort()
    .map((name) => ({ name, full: join(dir, name) }));
}

function parseFixtureTarget(name, full) {
  const parts = name.split('.');
  if (parts.length < 3) {
    problems.push(`${full}: filename must follow <Definition>.<case>.json`);
    return null;
  }
  const defName = parts[0];
  if (!Object.prototype.hasOwnProperty.call(defs, defName)) {
    problems.push(`${full}: unknown target $defs.${defName}`);
    return null;
  }
  return defName;
}

const validFiles = listFixtures(VALID_DIR);
const invalidFiles = listFixtures(INVALID_DIR);
if (validFiles.length < 5) problems.push(`${VALID_DIR}: need at least 5 valid fixtures, found ${validFiles.length}`);
if (invalidFiles.length < 5) problems.push(`${INVALID_DIR}: need at least 5 invalid fixtures, found ${invalidFiles.length}`);

if (problems.length === 0) {
  for (const { name, full } of validFiles) {
    const defName = parseFixtureTarget(name, full);
    if (!defName) continue;
    let data;
    try {
      data = JSON.parse(readFileSync(full, 'utf8'));
    } catch (err) {
      problems.push(`${full}: invalid JSON: ${err.message}`);
      continue;
    }
    const errs = validate(defs[defName], data, '');
    if (errs.length > 0) {
      problems.push(`${full}: valid fixture failed (${errs.map((e) => `${e.path || '/'} [${e.keyword}] ${e.message}`).join('; ')})`);
    }
  }

  for (const { name, full } of invalidFiles) {
    const defName = parseFixtureTarget(name, full);
    if (!defName) continue;
    let doc;
    try {
      doc = JSON.parse(readFileSync(full, 'utf8'));
    } catch (err) {
      problems.push(`${full}: invalid JSON: ${err.message}`);
      continue;
    }
    if (!isPlainObject(doc) || !isPlainObject(doc.expect_fail) || !('data' in doc)) {
      problems.push(`${full}: invalid fixture must be { expect_fail: { keyword, path, reason }, data }`);
      continue;
    }
    const { keyword, path, reason } = doc.expect_fail;
    if (typeof keyword !== 'string' || typeof path !== 'string' || typeof reason !== 'string' || !reason.length) {
      problems.push(`${full}: expect_fail must include nonempty keyword, path, and reason`);
      continue;
    }
    const errs = validate(defs[defName], doc.data, '');
    if (errs.length === 0) {
      problems.push(`${full}: invalid fixture unexpectedly passed $defs.${defName}`);
      continue;
    }
    const unexpected = errs.filter((e) => e.keyword !== keyword || e.path !== path);
    if (unexpected.length > 0) {
      problems.push(
        `${full}: failed for unexpected reason (expected ${path} [${keyword}], got ${errs.map((e) => `${e.path} [${e.keyword}]`).join(', ')})`,
      );
    }
  }
}

if (problems.length > 0) {
  console.log(problems.join('\n'));
  console.log(`${problems.length} problem(s)`);
  process.exit(1);
}

console.log(
  `schema ${schema.version} (protocol ${schema['x-dracua-protocol']}); ${Object.keys(defs).length} $defs; ${validFiles.length} valid and ${invalidFiles.length} invalid fixtures verified`,
);
