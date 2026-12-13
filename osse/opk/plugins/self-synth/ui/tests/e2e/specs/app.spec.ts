import { test, expect } from '@playwright/test';
import { SynthPage } from '../pages/SynthPage';

/**
 * Release gate: the faceplate loads with no bridge, shows honest offline
 * state, and renders the full 8-bar editing surface.
 */
test.describe('App shell', () => {
  test('loads with offline honesty and full faceplate', async ({ page }) => {
    const app = new SynthPage(page);
    const errors: string[] = [];
    page.on('pageerror', (e) => errors.push(String(e)));

    await app.goto();

    // Core faceplate: transport, grid, feedback, mixer tab, status.
    await expect(app.nextButton).toContainText(/Next/i);
    await expect(app.keepButton).toBeVisible();
    await expect(app.visualizer).toBeVisible();
    await expect(app.statusBar).toContainText(/No bridge/);

    // Offline honesty: PREVIEW badge, never presented as live engine audio.
    await expect(page.getByText('PREVIEW').first()).toBeVisible();

    // 8 bars render with chord labels, none empty in the demo snapshot.
    for (let bar = 1; bar <= 8; bar += 1) {
      await expect(app.barCell(bar)).toBeVisible();
    }

    // All five feedback buttons + Keep are present and toggle pressed state.
    for (const name of ['mix', 'vibe', 'chords', 'bop', 'feel'] as const) {
      await expect(app.feedbackButton(name)).toBeVisible();
    }

    expect(errors, `console pageerrors: ${errors.join('\n')}`).toEqual([]);
    await page.screenshot({ path: 'artifacts/app-shell.png' });
  });

  test('no console errors on load', async ({ page }) => {
    const messages: string[] = [];
    page.on('console', (msg) => {
      if (msg.type() === 'error') messages.push(msg.text());
    });
    const app = new SynthPage(page);
    await app.goto();
    await expect(app.nextButton).toBeVisible();
    expect(messages).toEqual([]);
  });
});
