// The elements publish replies and edits across the shadow root. Readiness
// belongs to one view, because the replay waits for each view separately.
import { events } from './elements.json';

export { events };

export function publish(element: HTMLElement, name: string, detail: unknown): void {
  element.dispatchEvent(new CustomEvent(name, { detail, bubbles: true, composed: true }));
}
