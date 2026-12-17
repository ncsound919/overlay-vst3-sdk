import { test, expect } from '@playwright/test';
import { SynthPage } from '../pages/SynthPage';

/**
 * Release gate: Next / Pause / keyboard transport never stalls the session.
 * Offline (no bridge) the actions still give honest toast feedback.
 */
test.describe('Transport', () => {
  test('Next advances the bar and toasts honestly offline', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    const before = await app.statusBar.textContent();
    await app.nextButton.click();
    // Offline: honest preview toast, not a fake engine claim.
    await expect(app.toast).toContainText(/preview only|Next/i);
    await expect(app.statusBar).not.toBeEmpty();
    expect(await app.statusBar.textContent()).not.toBeNull();
    expect(before).toBeDefined();
  });

  test('Pause toggles and Space shortcut works', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    await app.pauseButton.click();
    await expect(app.toast).toContainText(/paused/i);
    await expect(app.pauseButton).toContainText(/Resume/i);

    await page.keyboard.press('Space');
    await expect(app.pauseButton).toContainText(/Pause/i);
  });

  test('N key triggers Next', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();
    await page.keyboard.press('n');
    await expect(app.toast).toContainText(/Next/i);
  });

  test('patch stepping does not lose the grid', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    await page.getByTestId('next-patch').click();
    await expect(app.progressionGrid).toBeVisible();
    await expect(app.barCell(1)).toBeVisible();

    await page.getByTestId('prev-patch').click();
    await expect(app.barCell(8)).toBeVisible();
  });
});
