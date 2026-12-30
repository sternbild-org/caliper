// Checks mock command replies against the result schemas in the registry.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import { instrumentList, snapshot, type Json } from './command-results.js';

const table = JSON.parse(readFileSync(new URL('../../src/core/commands/command_table.json', import.meta.url), 'utf8')) as
  { commands: { name: string; result: Json; job_result?: Json }[] };

/** Check required fields, closed objects and the registered enum values. */
function shapeFaults(schema: Json, value: any, at = 'result'): string[] {
  if (schema.enum && !schema.enum.includes(value)) return [`${at} does not allow ${value}`];
  if (Array.isArray(value)) return value.flatMap((item, i) => shapeFaults(schema.items ?? {}, item, `${at}[${i}]`));
  if (value === null || typeof value !== 'object') return [];
  const fields: Json = schema.properties ?? {};
  return [
    ...(schema.required ?? []).filter((key: string) => value[key] === undefined).map((key: string) => `${at} lacks ${key}`),
    ...Object.keys(value).flatMap((key) => fields[key] ? shapeFaults(fields[key], value[key], `${at}.${key}`)
      : schema.additionalProperties === false ? [`${at} has no field ${key}`] : []),
  ];
}

function command(name: string) {
  const entry = table.commands.find((c) => c.name === name);
  assert.ok(entry);
  return entry;
}

test('Mock Answer of instrument.list', () => {
  const { receipt, events } = instrumentList({ dash: 'Dash' }, 'viewer');
  const scan = command('instrument.list');
  assert.deepEqual(shapeFaults(scan.result, receipt.result), []);
  assert.deepEqual(shapeFaults(command('events.wait').result, events.result), []);
  assert.ok(scan.job_result);
  assert.deepEqual(shapeFaults(scan.job_result, events.result.events[0].result), []);
});

test('Mock Answer of page.snapshot', () => {
  assert.deepEqual(shapeFaults(command('page.snapshot').result, snapshot('dash', '').result), []);
});
