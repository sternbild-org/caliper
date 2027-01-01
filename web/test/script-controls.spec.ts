// Stop and Restart belong to the display. A suspended script cannot draw its own controls.
import { expect, test, type Page } from '@playwright/test';
import { shotPath } from '../../tests/support/browser/util.js';
import { TOKENS } from '../../sdk/js/colors/palette.gen.js';
import { clickScriptWidget, scriptMenu } from '../../tests/support/browser/script-controls.js';
import {
  blueprintPanel, f32, mockApp, openBlueprint, pageState, panelData, snapshot, tensorSlot,
  waitForBlueprintDraw, type Json,
} from './blueprint-mock.js';
import { attachUiPiece, bindUiFixtureSlots } from './ui-snapshot.js';

async function openScores(page: Page, source: string, tab = false) {
  const view = {
    caliper_blueprint: 4, instrument: { title: 'Script Controls' },
    panel: [blueprintPanel('scores', 'ui', 'Scores')],
    layout: tab ? { tabs: ['scores', 'other'] } : 'scores',
  };
  if (tab) view.panel.push(blueprintPanel('other', 'ui', 'Other'));
  bindUiFixtureSlots(view, 'scores', ['values']);
  attachUiPiece(view, 'scores', source);
  let step = 40;
  await mockApp(page, { requests: [], snapshots: { scores: (args) => {
    const version = String(step);
    const scores = panelData('scores', 'ui', [tensorSlot('values', 'values', f32([step]), { step })], {
      generation: step, sources: [{ source: 'values', slot: 'values', state: 'ready', on_demand: false, step }],
    });
    // The mirror accepts a snapshot only when every panel has data, including inactive tabs.
    const panels = tab ? [scores, panelData('other', 'ui')] : [scores];
    return snapshot('scores', view, {
      frame_version: version,
      ...(args.known_blueprint === 'b1' && { blueprint: undefined }),
      frame: args.known_frame === version ? undefined : { panels },
    });
  } } });
  await openBlueprint(page, 'scores');
  return () => ++step;
}

async function pieceState(page: Page, state: string) {
  let piece!: Json;
  await expect.poll(async () => {
    piece = (await pageState(page)).page.uiPieces?.scores;
    if (piece?.errorCard) throw new Error(piece.message);
    return piece?.state;
  }).toBe(state);
  return piece;
}

for (const tab of [false, true]) {
  test(`a finite draw keeps the ${tab ? 'tab bar' : 'panel title'} and its step on every display frame`, async ({ page }) => {
    // Capture in the task of each canvas submission. A runner poll can miss a short hold.
    let report!: (value: Json) => void;
    const completed = new Promise<Json>((resolve, reject) => {
      report = resolve;
      page.once('pageerror', reject);
    });
    await page.exposeFunction('titleResult', report);
    await page.addInitScript((ink) => {
      const app = window as any;
      const acquire = GPUCanvasContext.prototype.getCurrentTexture;
      const submit = GPUQueue.prototype.submit;
      let acquired = false;
      GPUCanvasContext.prototype.getCurrentTexture = function () {
        const texture = acquire.call(this);
        acquired = this.canvas === document.querySelector('#canvas');
        return texture;
      };
      const copy = document.createElement('canvas');
      const ctx = copy.getContext('2d', { willReadFrequently: true })!;
      let title: Uint8ClampedArray | undefined;
      let button: string | undefined;
      let previous: number | undefined;
      const result = { unchanged: true, step: true, position: true, active: true, held: 0 };
      GPUQueue.prototype.submit = function (commands) {
        submit.call(this, commands);
        if (!acquired) return;
        acquired = false;
        queueMicrotask(() => {
          const state = app.caliperBlueprint?.debugState().page;
          const piece = state?.uiPieces?.scores;
          if (!piece || previous === state.frames) return;
          if (piece.errorCard) throw new Error(piece.message);
          if (!title && (!piece.published || state.covered)) return;
          const source = document.querySelector('canvas')!;
          const scale = source.width / source.getBoundingClientRect().width;
          const panel = state.panels.scores;
          const bar = state.tabs[0]?.bar ?? panel.rect;
          const more = piece.widgets.find((w: Json) => w.label === 'more')?.rect;
          const left = Math.ceil(bar.x * scale), top = Math.ceil(bar.y * scale);
          const right = Math.floor((more?.[0] ?? bar.x + bar.w) * scale);
          copy.width = Math.floor((bar.x + bar.w) * scale) - left;
          copy.height = Math.floor((state.tabs[0] ? bar.y + bar.h : panel.contentRect.y) * scale) - top;
          ctx.drawImage(source, -left, -top);
          const pixels = ctx.getImageData(0, 0, right - left, copy.height).data;
          if (!title) {
            title = pixels;
            button = JSON.stringify(more);
          }
          result.unchanged &&= (previous === undefined || previous + 1 === state.frames) &&
            pixels.length === title.length && pixels.every((v, i) => v === title![i]);
          result.step &&= panel.title === 'Scores' && piece.shownStep === 40;
          result.position &&= !!more && JSON.stringify(more) === button;
          if (more) {
            // The vertical midpoint of the left border has the face color only on the active key.
            const y = Math.floor((more[1] + more[3] / 2) * scale) - top;
            const border = ctx.getImageData(Math.ceil(more[0] * scale) - left, y, 1, 1).data;
            result.active &&= ink.every((v, i) => border[i] === v) === piece.running;
          }
          if (piece.running) ++result.held;
          if (previous !== undefined && piece.published) {
            GPUCanvasContext.prototype.getCurrentTexture = acquire;
            GPUQueue.prototype.submit = submit;
            app.titleResult(result);
          }
          previous = state.frames;
        });
      };
    }, TOKENS.parchment);
    // Cross the synchronous VM step guard on the draw after the first publication.
    await openScores(page, `--!strict
local first = true
return { draw = function(_ctx: UiContext): ()
    if not first then
        local total = 0
        for _i = 1, 16000001 do total += 1 end
        ui.text(tostring(total))
    end
    first = false
end }`, tab);
    const result = await completed;
    // A single held frame cannot show whether the next held frame keeps the same title.
    expect(result.held).toBeGreaterThan(1);
    expect(result).toMatchObject({ unchanged: true, step: true, position: true, active: true });
  });
}

test('Stop before the first complete frame and Restart from the tab menu', async ({ page }, info) => {
  // Compare the two panel layouts at the narrow and wide sizes of the menu review.
  await page.setViewportSize({ width: 900, height: 520 });
  await openScores(page, 'while true do end\nreturn { draw = function(_ctx: UiContext) end }', true);
  const held = await pieceState(page, 'held');
  expect(held.frames).toBe(0);
  const menu = await scriptMenu(page, 'scores', held.widgets);
  expect(menu.map((w) => w.label)).toEqual(['Stop']);
  await page.screenshot({ path: shotPath(info, 'script-tab-held') });
  await clickScriptWidget(page, menu, 'Stop');
  const stopped = await pieceState(page, 'stopped');
  expect(stopped.frames).toBe(0);
  expect(stopped.widgets).toEqual(held.widgets);
  const again = await scriptMenu(page, 'scores', stopped.widgets);
  expect(again.map((w) => w.label)).toEqual(['Stop', 'Restart']);
  await page.screenshot({ path: shotPath(info, 'script-tab-stopped') });
  await clickScriptWidget(page, again, 'Stop');
  const after = await waitForBlueprintDraw(page, { nextSubmission: true });
  expect(after.page.uiPieces.scores.stopped).toBe(true);
  await clickScriptWidget(page, after.page.uiPieces.scores.widgets, 'Restart');
  const restarted = await pieceState(page, 'held');
  expect(restarted.frames).toBe(0);
});

test('the panel menu stops a held draw over an open combo', async ({ page }, info) => {
  await page.setViewportSize({ width: 1440, height: 900 });
  const advance = await openScores(page, `--!strict
return { draw = function(ctx: UiContext): ()
    ui.combo("Mode", 1, {"One", "Two"})
    if ctx.step == 41 then while true do end end
end }`);
  const ready = await pieceState(page, 'ready');
  const combo = ready.widgets.find((w: Json) => w.label === 'Mode').rect;
  const canvas = await page.locator('canvas').boundingBox();
  // Only the combo can change the empty body below its field.
  const below = () => page.screenshot({ clip: { x: canvas!.x + combo[0], y: canvas!.y + combo[1] + combo[3],
    width: combo[2], height: combo[3] } });
  const closed = await below();
  await clickScriptWidget(page, ready.widgets, 'Mode');
  await expect.poll(async () => (await below()).equals(closed)).toBe(false);
  const next = advance();
  await expect.poll(async () => {
    const state = (await pageState(page)).page;
    return [state.frameVersion, state.uiPieces.scores.state];
  }).toEqual([String(next), 'held']);
  const held = await pieceState(page, 'held');
  expect(held.shownStep).toBe(40);
  await page.screenshot({ path: shotPath(info, 'script-combo') });
  const menu = await scriptMenu(page, 'scores', held.widgets);
  await page.screenshot({ path: shotPath(info, 'script-panel-held') });
  await clickScriptWidget(page, menu, 'Stop');
  const stopped = await pieceState(page, 'stopped');
  expect(stopped.shownStep).toBe(40);
  expect(stopped.keptLastGoodFrame).toBe(true);
  const dismissed = await below();
  expect(dismissed.equals(closed)).toBe(true);
});
