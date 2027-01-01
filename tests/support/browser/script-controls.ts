// The page reports widget rectangles in CSS pixels relative to the canvas.
import { expect, type Page } from '@playwright/test';

type Widget = { kind: string; label: string; rect: number[] };

export async function clickScriptWidget(page: Page, widgets: Widget[], label: string) {
  const matches = widgets.filter((w) => w.label === label);
  expect(matches, label).toHaveLength(1);
  const [x, y, w, h] = matches[0].rect;
  await page.locator('canvas').click({ position: { x: x + w / 2, y: y + h / 2 } });
}

export async function scriptMenu(page: Page, panel: string, widgets: Widget[]) {
  await clickScriptWidget(page, widgets, 'more');
  // ImGui measures the popup before the first display that accepts a press.
  const menu = await page.waitForFunction((id) => {
    const piece = (window as any).caliperBlueprint.debugState().page.uiPieces[id];
    if (piece.errorCard) throw new Error(piece.message);
    const items = piece.widgets.filter((w: Widget) => w.kind === 'menu_item');
    return items.length && items;
  }, panel);
  return await menu.jsonValue() as Widget[];
}
