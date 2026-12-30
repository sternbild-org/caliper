import { resolveWasmBase as hostBase } from './wasm.js';

export * from './wasm.js';

/** Use the package only when the host supplies no base, never after a failed load. */
export function resolveWasmBase(src: string | null, wasmBaseAttr: string | null): string | null {
  const base = hostBase(src, wasmBaseAttr);
  if (base) return base;
  try {
    return new URL('./wasm/', import.meta.url).href;
  } catch {
    // An inline module such as a data URL has no folder.
    return null;
  }
}
