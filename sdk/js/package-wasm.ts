// This resolver locates WebAssembly assets for the packaged Caliper JS element.
// It runs on the page thread and keeps no state. `wasm.ts` owns the loader cache.
// If the resolver of `wasm.ts` gives no base URL, this one tries `./wasm/` beside the
// module. It returns `null` if it cannot resolve that URL.
import { resolveWasmBase as hostBase } from './wasm.js';

export * from './wasm.js';

/** Use the package only when the resolver of `wasm.ts` gives no base, never after a failed load. */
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
