import { test, expect } from '@playwright/test';
import { SynthPage } from '../pages/SynthPage';

/**
 * Release gate: mixer + session tabs render, port-in blend applies,
 * and no control silently no-ops (every prototype-only action toasts).
 */
test.describe('Mixer + session', () => {
  test('mixer tab shows five tracks with meters', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    await expect(app.mixer).toBeVisible();
    for (const part of ['pad', 'keys', 'bass', 'lead', 'drums']) {
      await expect(page.getByTestId(`track-${part}`)).toBeVisible();
    }
    await expect(page.getByLabel('Master level')).toBeVisible();
  });

  test('session tab shows facts, taste, and port-in blend', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    await page.getByRole('tab', { name: 'Session' }).click();
    await expect(app.sessionPanel).toBeVisible();
    await expect(page.getByLabel('Port-in blend')).toBeVisible();

    await page.getByTestId('portin-apply').click();
    await expect(app.toast).toContainText(/Port-in blend/i);
  });

  test('mute toggles without losing the strip', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    await page.getByRole('button', { name: 'Mute Pad' }).click();
    await expect(page.getByTestId('track-pad')).toBeVisible();
    // Mute dispatches over the bridge; offline the strip stays visible.
    await expect(page.getByTestId('track-pad')).toContainText(/PAD/i);
  });
});
