// The codec against the wire v3 golden frames (tests/support/fixtures/wire_v3, and the
// 3.1 frames in its v3_1 folder): every frame decodes to what its .json says,
// every invalid frame is rejected with the stated reason and close code, and
// every message encodes back, at the frame's own minor version, to the same
// metadata and sections, and to the same bytes when its metadata text is the
// canonical one. Each case of refusals.json is refused in the words of the
// Python codec (sdk/python/caliper/_wire.py), which declares them. Runs in
// Node, once.

import fs from 'node:fs';
import path from 'node:path';
import {
  canonicalJson, decode, decodeFrame, encode, encodeFrame, MessageError, resolveSceneDataView, SplitResources, SplitUpdates, WireError,
  type Section,
} from '../protocol/codec.js';
import { DTYPE, MSG, type DataView as DataViewSpec, type Message } from '../protocol/messages.js';
import { expect, goldenFrames, test } from '../../../tests/support/browser/util.js';

test.beforeEach(({}, info) => test.skip(info.project.name !== 'canvas2d', 'the codec runs in Node once'));

const dir = goldenFrames();
const names = [
  ...fs.readdirSync(dir).filter((f) => f.endsWith('.bin')).map((f) => f.slice(0, -4)),
  ...(fs.existsSync(path.join(dir, 'v3_1')) ? fs.readdirSync(path.join(dir, 'v3_1')).filter((f) => f.endsWith('.bin')).map((f) => `v3_1/${f.slice(0, -4)}`) : []),
].sort();
const typeName = (id: number) => Object.entries(MSG).find(([, v]) => v === id)?.[0] ?? null;

test('the golden frames are there, with the 3.1 frames', () => {
  // The fixture is fixed: tests/support/fixtures/wire_v3 holds 22 frames of 3.0 and its v3_1 folder 17 frames of 3.1.
  expect(names.length).toBe(39);
  expect(names.filter((n) => n.startsWith('v3_1/')).length).toBe(17);
});

for (const name of names) {
  test(`decodes ${name}`, () => {
    const buf = new Uint8Array(fs.readFileSync(path.join(dir, `${name}.bin`)));
    const want = JSON.parse(fs.readFileSync(path.join(dir, `${name}.json`), 'utf8'));
    const f = decodeFrame(buf);
    const dv = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
    expect({
      magic: dv.getUint32(0, true), major: f.major, minor: f.minor, type: f.type, flags: f.flags,
      frame_len: buf.byteLength, meta_len: dv.getUint32(16, true), section_count: f.sections.length, reserved: dv.getUint16(22, true),
    }).toEqual(want.header);
    expect(f.meta).toEqual(want.meta);
    expect(f.sections.map((s) => ({
      name: s.name, dtype: s.dtype, shape: s.shape, encoding: s.encoding, offset: s.bytes.byteOffset, length: s.bytes.byteLength,
      values: Array.from(s.dtype === 5 ? s.bytes : new Float32Array(s.bytes.buffer, s.bytes.byteOffset, s.bytes.byteLength / 4)),
    }))).toEqual(want.sections.map((s: Record<string, unknown>) => ({ encoding: 0, ...s })));

    const msg = decode(buf);
    expect(msg.type === 'unknown' ? null : msg.type).toBe(want.type_name);
    if (msg.type === 'unknown') return;
    if (msg.type === 'snapshot') {
      expect(Array.from(msg.data)).toEqual(want.sections[0].values);
      expect(msg.shape).toEqual(want.sections[0].shape);
      if (want.sections[1]) expect(Array.from(msg.aux!)).toEqual(want.sections[1].values);
      expect(msg.stats).toEqual((want.meta.stats ?? []).map((x: number | null) => (x === null ? NaN : x)));
    }
    if (msg.type === 'series') expect(Array.from(msg.values)).toEqual(want.sections[0].values);
    if (msg.type === 'event') {
      expect(msg.event).toBe(want.meta.type);
      expect(msg.detail).toEqual(want.meta.detail);
    }
    if (msg.type === 'controls') expect({ run: msg.run, params: msg.params, actions: msg.actions }).toEqual(want.meta);
    if (msg.type === 'control') expect(msg.op).toBe(want.meta.op);
    if (msg.type === 'control_reply') expect([msg.status, msg.error?.code]).toEqual([want.meta.status, want.meta.error?.code]);
    if (msg.type === 'selection') expect([msg.space, msg.items, msg.details ?? null]).toEqual([want.meta.space, want.meta.items, want.meta.details ?? null]);
    if (msg.type === 'welcome') expect(msg.control).toBe(want.meta.control);

    // Encoding the decoded message gives the same metadata and sections, and
    // the same bytes whenever the canonical metadata text is the same.
    const again = encode(msg, f.minor);
    const g = decodeFrame(again);
    expect(g.type).toBe(f.type);
    const known = { ...f.meta };
    if (name === 'ping_future') delete known.future_key;
    expect(g.meta).toEqual(known);
    expect(g.sections.map((s) => Array.from(s.bytes))).toEqual(f.sections.map((s) => Array.from(s.bytes)));
    const text = new TextDecoder().decode(buf.subarray(24 + 4 * f.sections.length, 24 + 4 * f.sections.length + want.header.meta_len));
    if (text === canonicalJson(f.meta) && f.flags === 0) expect(Array.from(again)).toEqual(Array.from(buf));
    expect(typeName(f.type)).toBe(want.type_name);
  });
}

// The metadata rule of docs/reference/wire-frames.md for an optional key. Zero is the default value.
for (const name of ['absent', 'null', 'zero']) {
  test(`a section encoding that is ${name} means a raw section`, () => {
    const buf = new Uint8Array(fs.readFileSync(path.join(dir, 'section_encoding', `${name}.bin`)));
    expect(decodeFrame(buf).sections.map((s) => [s.name, s.encoding])).toEqual([['values', 0]]);
    const message = decode(buf);
    expect(message.type === 'series' ? Array.from(message.values) : message.type).toEqual([1, 2, 3]);
  });
}

test('rejects every invalid frame with its reason and close code', () => {
  const expected: Record<string, { reason: string; close_code: number }> = JSON.parse(fs.readFileSync(path.join(dir, 'invalid', 'expect.json'), 'utf8'));
  // The fixture's invalid/expect.json names 20 invalid frames.
  expect(Object.keys(expected).length).toBe(20);
  for (const [file, want] of Object.entries(expected)) {
    const buf = new Uint8Array(fs.readFileSync(path.join(dir, 'invalid', file)));
    let err: unknown = null;
    try {
      decodeFrame(buf);
    } catch (e) {
      err = e;
    }
    expect(err, file).toBeInstanceOf(WireError);
    expect({ file, reason: (err as WireError).reason, close: (err as WireError).closeCode }).toEqual({ file, reason: want.reason, close: want.close_code });
  }
});

interface RefusedMessage {
  type: number;
  meta: Record<string, unknown>;
  sections: { name: string; dtype: number; shape: number[]; values?: number[] }[];
  pad?: number;
}
/** A case of refusals.json. gen_refusals.py, which writes the file, describes the five forms of the input. */
interface Refusal { name: string; refusal: string; native?: boolean; frames?: RefusedMessage[]; file?: string; hex?: string; encode?: Message; view?: Parameters<typeof resolveSceneDataView>[0]; request?: DataViewSpec | null }

/** A section with the values of its case, or zeros. */
function refusedSection({ name, dtype, shape, values }: RefusedMessage['sections'][number]): Section {
  const count = shape.reduce((a, b) => a * b, 1);
  const given = values ?? new Array<number>(0);
  const array = dtype === DTYPE.f32 ? new Float32Array(count) : dtype === DTYPE.i32 ? new Int32Array(count)
    : dtype === DTYPE.i64 ? new BigInt64Array(count) : new Uint8Array(dtype === DTYPE.u8 ? count : 0);
  given.forEach((x, i) => { array[i] = array instanceof BigInt64Array ? BigInt(x) : x; });
  return { name, dtype, shape, encoding: 0, bytes: new Uint8Array(array.buffer) };
}

/** Gives the input of a case to this codec, as gen_refusals.py gives it to the Python codec. */
function readRefused(c: Refusal): void {
  if (c.encode) encode(c.encode);
  if (c.view) resolveSceneDataView(c.view, c.request);
  if (c.file) decode(new Uint8Array(fs.readFileSync(path.join(dir, 'invalid', c.file))));
  if (c.hex) decode(new Uint8Array(Buffer.from(c.hex, 'hex')));
  const updates = new SplitUpdates();
  const resources = new SplitResources();
  for (const f of c.frames ?? []) {
    const meta = f.pad === undefined ? f.meta : { ...f.meta, pad: 'x'.repeat(f.pad) };
    const message = decode(encodeFrame(f.type, meta, f.sections.map(refusedSection)));
    if (message.type === 'scene_update' && message.split) updates.add(message);
    if (message.type === 'resource' && message.split) resources.add(message);
  }
}

test('states each refusal of refusals.json in the words of the Python codec', () => {
  const all: Refusal[] = JSON.parse(fs.readFileSync(path.join(dir, 'refusals.json'), 'utf8'));
  const cases = all.filter((c) => !c.native);
  const stated = cases.map((c) => {
    try {
      readRefused(c);
      return { name: c.name, refusal: null };
    } catch (e) {
      if (!(e instanceof WireError || e instanceof MessageError)) throw e;
      return { name: c.name, refusal: e.message };
    }
  });
  expect(stated, 'sdk/python/caliper/_wire_*.py declares the texts').toEqual(cases.map(({ name, refusal }) => ({ name, refusal })));
});
