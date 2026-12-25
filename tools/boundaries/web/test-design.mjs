// Check both snapshots as text. A test or a config from the base must never run.
import { readFileSync } from 'node:fs';
import { Linter } from 'eslint';
import parser from '@typescript-eslint/parser';
import playwright from 'eslint-plugin-playwright';

const TIMEOUT_NAMES = new Set(['timeout', 'globalTimeout', 'actionTimeout', 'navigationTimeout']);
const TIMER_METHODS = new Set(['setTimeout', 'setInterval', 'setDefaultTimeout', 'setDefaultNavigationTimeout']);
const FUNCTION_BOUNDARIES = new Set([
  'FunctionExpression',
  'ArrowFunctionExpression',
  'FunctionDeclaration',
  'ClassExpression',
  'ClassDeclaration',
]);

const isPlaywrightConfig = (file) =>
  file === 'tests/support/browser/playwright.ts' || /(?:^|\/)playwright\.config\.[^/]+$/.test(file);

const isPageSpec = (file) => file.endsWith('.spec.ts') && !file.startsWith('tests/support/');

const isPageOrFrame = (node) => {
  const target = node?.type === 'ChainExpression' ? node.expression : node;
  if (!target) return false;
  if (target.type === 'Identifier') return target.name === 'page' || target.name === 'frame';
  if (target.type === 'MemberExpression' && !target.computed && target.property?.type === 'Identifier') {
    return target.property.name === 'page' || target.property.name === 'frame';
  }
  return false;
};

const containsAwait = (node) => {
  if (!node || typeof node !== 'object') return false;
  if (node.type === 'AwaitExpression') return true;
  if (FUNCTION_BOUNDARIES.has(node.type)) return false;
  for (const [key, value] of Object.entries(node)) {
    if (key === 'parent' || key === 'loc' || key === 'range' || key === 'tokens' || key === 'comments') {
      continue;
    }
    if (Array.isArray(value)) {
      if (value.some(containsAwait)) return true;
    } else if (value && typeof value === 'object' && typeof value.type === 'string') {
      if (containsAwait(value)) return true;
    }
  }
  return false;
};

const pointInLoc = (line, column, loc) => {
  const startCol = loc.start.column + 1;
  const endCol = loc.end.column + 1;
  if (line < loc.start.line || line > loc.end.line) return false;
  if (line === loc.start.line && column < startCol) return false;
  if (line === loc.end.line && column > endCol) return false;
  return true;
};

const results = [];
const linter = new Linter();
const [drivers, sources] = JSON.parse(readFileSync(0, 'utf8'));
for (const [file, source] of Object.entries(sources)) {
  const record = (check, detail) => results.push([file, check, detail]);
  const isConfig = isPlaywrightConfig(file);
  const isSpec = isPageSpec(file);
  const pendingExpectAwaits = [];

  const recordTimeout = (name, value, requireZero) => {
    if (!TIMEOUT_NAMES.has(name) || !value) return;
    // A zero Playwright timeout disables the deadline.
    if (requireZero) {
      if (value.type !== 'Literal' || value.value !== 0) {
        record('time', name + '=' + (value.type === 'Literal' ? value.value : 'expression'));
      }
      return;
    }
    if (value.type === 'Literal' && typeof value.value === 'number' && value.value > 0) {
      record('time', name + '=' + value.value);
    }
  };

  // Playwright checks waitForTimeout and web-first locator assertions. Its rules do not
  // cover numeric options, JavaScript timers, retries, or direct page reads.
  const options = {
    create() {
      return {
        Property({ key, value }) {
          const name = key.name ?? key.value;
          if (name === 'retries' && (value.type !== 'Literal' || value.value !== 0)) {
            record('retry', 'Playwright retries=' + (value.type === 'Literal' ? value.value : 'expression'));
          }
          recordTimeout(name, value, isConfig);
        },
        AssignmentPattern({ left, right }) {
          recordTimeout(left.name, right, false);
        },
        VariableDeclarator({ id, init }) {
          recordTimeout(id.name, init, false);
        },
        BinaryExpression({ left, operator, right }) {
          if (operator === '+' && left.type === 'CallExpression' && left.callee.property?.name === 'now'
              && right.type === 'Literal' && typeof right.value === 'number') {
            record('time', 'deadline + ' + right.value);
          }
        },
        CallExpression(node) {
          const { callee, arguments: args } = node;
          const method = callee.type === 'MemberExpression' && !callee.computed
            ? callee.property?.name
            : callee.name;
          if (TIMER_METHODS.has(method)) {
            const delay = args.length > 1 ? args[1] : args[0];
            if (delay?.type === 'Literal' && typeof delay.value === 'number' && delay.value > 0) {
              record('time', method + '=' + delay.value);
            }
          }
          if (!isSpec) return;
          if (callee.type === 'MemberExpression' && !callee.computed) {
            const prop = callee.property?.name;
            if (prop === 'evaluate') {
              record('raw-read', isPageOrFrame(callee.object) ? 'page.evaluate' : 'evaluate');
            } else if (prop === 'waitForFunction') {
              record('raw-read', 'waitForFunction');
            } else if (prop === 'poll'
                && (callee.object?.name === 'expect' || callee.object?.property?.name === 'expect')) {
              record('raw-read', 'expect.poll');
            } else if (prop === 'expect' && args.length > 0 && containsAwait(args[0])) {
              pendingExpectAwaits.push(node.loc);
            }
          } else if (callee.type === 'Identifier' && callee.name === 'expect'
              && args.length > 0 && containsAwait(args[0])) {
            pendingExpectAwaits.push(node.loc);
          }
        },
        Identifier(node) {
          if (drivers.includes(node.name)) record('driver', node.name);
          if (isSpec && node.name === 'requestAnimationFrame') {
            record('raw-read', 'requestAnimationFrame');
          }
        },
        Literal(node) {
          if (typeof node.value === 'string') {
            const name = node.value.split('=', 1)[0];
            if (drivers.includes(name)) record('driver', name);
          }
        },
      };
    },
  };

  const rules = {
    'playwright/no-wait-for-timeout': 'error',
    'caliper/options': 'error',
  };
  if (isSpec) {
    rules['playwright/prefer-web-first-assertions'] = 'error';
  }
  const messages = linter.verify(source, {
    languageOptions: { parser },
    plugins: { playwright, caliper: { rules: { options } } },
    rules,
  }, { allowInlineConfig: false });

  const webFirstPoints = [];
  for (const diagnostic of messages) {
    if (diagnostic.ruleId === 'playwright/no-wait-for-timeout') {
      record('time', 'waitForTimeout');
    } else if (diagnostic.ruleId === 'playwright/prefer-web-first-assertions') {
      webFirstPoints.push([diagnostic.line, diagnostic.column]);
      record('raw-read', 'prefer-web-first-assertions');
    } else {
      throw new Error(file + ': ' + diagnostic.message);
    }
  }
  for (const loc of pendingExpectAwaits) {
    if (!webFirstPoints.some(([line, column]) => pointInLoc(line, column, loc))) {
      record('raw-read', 'expect(await ...)');
    }
  }
}
process.stdout.write(JSON.stringify(results));
