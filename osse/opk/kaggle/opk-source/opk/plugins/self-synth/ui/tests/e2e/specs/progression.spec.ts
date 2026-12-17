import { test, expect } from '@playwright/test';
import { SynthPage } from '../pages/SynthPage';

/**
 * Release gate (PLATFORM §7): the grid is the editing surface — select a bar,
 * pin it as a session marker, regenerate it through the bridge.
 */
test.describe('Progression grid', () => {
  test('select, pin/unpin, and regenerate a bar', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    // Bar 5 starts unpinned in the demo snapshot (bar 3 starts pinned), so
    // the first click always pins — deterministic regardless of prior state.
    await page.keyboard.press('5');
    await expect(app.regenerateBarButton).toContainText(/Regenerate bar 5/i);

    // Pin is a session marker: toggles PIN state, never regenerates.
    await app.pinButton(5).click();
    await expect(app.toast).toContainText(/Bar 5 pinned.*marker only/i);
    await expect(app.pinButton(5)).toHaveAttribute('aria-pressed', 'true');

    await app.pinButton(5).click();
    await expect(app.toast).toContainText(/unpinned/i);

    // Regenerate dispatches regenerateBar for the selected bar.
    await app.regenerateBarButton.click();
    await expect(app.toast).toContainText(/Bar 5.*preview only|Regenerated bar 5/i);
  });

  test('pinned bar is marked and its pin reports pressed', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    // Demo snapshot pins bar 3 by construction. The pin is a 16px glyph chip
    // over the bar's index row, so state is asserted through ARIA and the bar
    // class rather than a spelled-out "PIN" label.
    await expect(app.pinButton(3)).toHaveAttribute('aria-pressed', 'true');
    await expect(app.pinButton(3)).toHaveAccessibleName(/unpin bar 3/i);
    await expect(app.barCell(3)).toHaveClass(/is-pinned/);
  });
});
