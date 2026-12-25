// The instrument page draws at the default Interface Size of the app, thus one unit of the app's draw is `unit` CSS
// pixels. The page state has its places in CSS pixels, as the pointer and the pictures of the browser have theirs. A test
// of the layout, and a comparison with the app tools, reads them in units.

import type { Page } from '@playwright/test';
import type { Json } from './command-results.js';

const PLACES = new Set(['x', 'y', 'w', 'h', 'x0', 'y0', 'x1', 'y1']);

/** The page state (`debugState().page` or `Module.caliperStats.page`) with its places in units. */
export function inUnits(page: Json): Json {
  const { unit, area, layout, tabs, panels, controls, uiPieces, bars } = page;
  if (!unit) return page;
  // The module gives 32-bit numbers. One part in a thousand of a unit is above their error and below each edge.
  const length = (v: number) => Math.round(v / unit * 1000) / 1000;
  const walk = (value: any): any => {
    if (Array.isArray(value)) return value.map(walk);
    if (!value || typeof value !== 'object') return value;
    return Object.fromEntries(Object.entries(value).map(([key, v]) => [key,
      typeof v === 'number' && PLACES.has(key) ? length(v) : key === 'rect' && Array.isArray(v) ? v.map(length) : walk(v)]));
  };
  return { ...page, area: area.map(length), ...walk({ layout, tabs, panels, controls, uiPieces, bars }) };
}

/** Gives the display the density that draws one pixel for each unit, as the app tools draw. */
export async function onePixelPerUnit(page: Page, unit: number): Promise<void> {
  await page.evaluate((density) => {
    Object.defineProperty(window, 'devicePixelRatio', { configurable: true, value: density });
  }, 1 / unit);
}

/** The place in CSS pixels of a step on a slider of Dear ImGui that has `count` steps from 1. */
export function sliderPlace({ x, w }: { x: number; w: number }, unit: number, count: number): (step: number) => number {
  // SliderBehaviorT of Dear ImGui: a padding of 2, and a grab of one value of the track or of GrabMinSize (8), in units.
  const track = w - 4 * unit, grab = Math.max(track / count, 8 * unit);
  return (step) => x + 2 * unit + grab / 2 + (track - grab) * (step - 1) / (count - 1);
}
