// Mermaid uses DOMPurify for labels. Supply its window before the module loads.
// The empty document loads no resources and runs no page scripts.
import { createInterface } from 'node:readline';
import { JSDOM } from 'jsdom';

globalThis.window = new JSDOM().window;
globalThis.document = window.document;
const { default: mermaid } = await import('mermaid');
mermaid.initialize({ startOnLoad: false });

for await (const line of createInterface({ input: process.stdin })) {
  const body = JSON.parse(line);
  try {
    await mermaid.parse(body);
    console.log('null');
  } catch (error) {
    console.log(JSON.stringify(String(error)));
  }
}
