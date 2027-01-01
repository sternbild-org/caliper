// Control receipt of a snapshot during a suspended UI draw.
import { expect, type Page } from '@playwright/test';

// The scheduler caps a slice at the quality frame budget in src/runtime/interface_engine/ui_limits.h.
export const frameMs = 16;

/** Call hold from the snapshot route. The page shares the request in flight through refresh(). */
export async function snapshotDuringDraw(page: Page, panel: string) {
  const observer = await page.evaluateHandle(({ panel, budget }) => {
    const app = (window as any).caliperBlueprint;
    const frame = window.requestAnimationFrame.bind(window);
    const now = performance.now.bind(performance);
    let received = false;
    return {
      received: () => received,
      hold: () => new Promise<void>((held) => {
        const before = app.debugState().snapshots;
        const reply: Promise<void> = app.refresh();
        let suspended: number | undefined;
        let tick = now();
        // Cross the largest slice on the next read. Defer the next draw until the reply arrives.
        performance.now = () => {
          tick = Math.max(tick, Number(document.timeline.currentTime)) + budget + 1;
          return tick;
        };
        window.requestAnimationFrame = callback => frame(time => {
          const ui = app.debugState().page.uiPieces[panel];
          if (ui.state !== 'held') return callback(time);
          suspended ??= ui.frames;
          held();
          void reply.then(() => frame(callback));
        });
        void reply.then(() => {
          performance.now = now;
          window.requestAnimationFrame = frame;
          // Inspect receipt before the next draw can replace Held.
          const { snapshots, page } = app.debugState();
          const ui = page.uiPieces[panel];
          received ||= snapshots > before && ui.state === 'held' && ui.frames === suspended;
        });
      }),
    };
  }, { panel, budget: frameMs });
  return {
    hold: () => observer.evaluate(o => o.hold()),
    async check() {
      const received = await observer.evaluate(o => o.received());
      await observer.dispose();
      expect(received, 'A snapshot arrived during the same suspended draw').toBe(true);
    },
  };
}
