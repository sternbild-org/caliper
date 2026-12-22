// Check both snapshots as text. A test or a config from the base must never run.
import { readFileSync } from 'node:fs';
import { Linter } from 'eslint';
import parser from '@typescript-eslint/parser';
import playwright from 'eslint-plugin-playwright';

const results = [];
const linter = new Linter();
const [drivers, sources] = JSON.parse(readFileSync(0, 'utf8'));
for (const [file, source] of Object.entries(sources)) {
  const record = (check, detail) => results.push([file, check, detail]);
  const recordTimeout = (name, value) => {
    // A zero Playwright timeout disables the deadline.
    if (['timeout', 'globalTimeout', 'actionTimeout', 'navigationTimeout'].includes(name)
        && typeof value?.value === 'number' && value.value > 0) {
      record('time', name + '=' + value.value);
    }
  };
  // Playwright checks waitForTimeout. Its rule does not cover numeric
  // options, JavaScript timers or retries in the project configuration.
  const options = {
    create() {
      return {
        Property({ key, value }) {
          const name = key.name ?? key.value;
          if (name === 'retries' && value.value !== 0) {
            record('retry', 'Playwright retries=' + (value.value ?? 'expression'));
          }
          recordTimeout(name, value);
        },
        AssignmentPattern({ left, right }) {
          recordTimeout(left.name, right);
        },
        VariableDeclarator({ id, init }) {
          recordTimeout(id.name, init);
        },
        BinaryExpression({ left, operator, right }) {
          if (operator === '+' && left.type === 'CallExpression' && left.callee.property?.name === 'now'
              && typeof right.value === 'number') record('time', 'deadline + ' + right.value);
        },
        CallExpression({ callee, arguments: args }) {
          const method = callee.property?.name ?? callee.name;
          if (['setTimeout', 'setInterval', 'setDefaultTimeout', 'setDefaultNavigationTimeout'].includes(method)) {
            const delay = args.length > 1 ? args[1] : args[0];
            if (typeof delay?.value === 'number' && delay.value > 0) record('time', method + '=' + delay.value);
          }
        },
        'Identifier, Literal'(node) {
          const name = node.name ?? (typeof node.value === 'string' && node.value.split('=', 1)[0]);
          if (drivers.includes(name)) record('driver', name);
        },
      };
    },
  };
  const messages = linter.verify(source, {
    languageOptions: { parser },
    plugins: { playwright, caliper: { rules: { options } } },
    rules: { 'playwright/no-wait-for-timeout': 'error', 'caliper/options': 'error' },
  }, { allowInlineConfig: false });
  for (const diagnostic of messages) {
    if (diagnostic.ruleId !== 'playwright/no-wait-for-timeout') {
      throw new Error(file + ': ' + diagnostic.message);
    }
    record('time', 'waitForTimeout');
  }
}
process.stdout.write(JSON.stringify(results));
