import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import { instrumentList, snapshot, type Json } from './command-results.js';

const table = JSON.parse(readFileSync(new URL('../../src/core/commands/command_table.json', import.meta.url), 'utf8')) as
  { commands: { name: string; result: Json }[] };

/** The fields that a value lacks and the fields that its closed object schema does not name. */
function shapeFaults(schema: Json, value: any, at = 'result'): string[] {
  if (Array.isArray(value)) return value.flatMap((item, i) => shapeFaults(schema.items ?? {}, item, `${at}[${i}]`));
  if (value === null || typeof value !== 'object') return [];
  const fields: Json = schema.properties ?? {};
  return [
    ...(schema.required ?? []).filter((key: string) => value[key] === undefined).map((key: string) => `${at} lacks ${key}`),
    ...Object.keys(value).flatMap((key) => fields[key] ? shapeFaults(fields[key], value[key], `${at}.${key}`)
      : schema.additionalProperties === false ? [`${at} has no field ${key}`] : []),
  ];
}

for (const [name, answer] of [
  ['instrument.list', instrumentList({ dash: 'Dash' })],
  ['page.snapshot', snapshot('dash', '')],
] as const) {
  test(`Mock Answer of ${name}`, () => {
    const command = table.commands.find((entry) => entry.name === name);
    assert.ok(command);
    assert.deepEqual(shapeFaults(command.result, answer.result), []);
  });
}
