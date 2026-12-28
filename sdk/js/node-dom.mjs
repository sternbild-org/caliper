// Only the package bundle needs to load in Node. Keep the bindings local to
// that module. A browser supplies the element base and registers both tags.
export const HTMLElement = globalThis.HTMLElement ?? class {};
export const customElements = globalThis.customElements ?? { get() {}, define() {} };
