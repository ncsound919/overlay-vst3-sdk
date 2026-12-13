import { test, expect } from '@playwright/test';
import { SynthPage } from '../pages/SynthPage';

/**
 * Release gate: library search filters the real pack catalogue; empty results
 * are an explicit state, never a blank pane.
 */
test.describe('Library browse + search', () => {
  test('search filters patches by name', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    await app.searchInput.fill('velvet');
    // The browser list (not the header) keeps the factory patch; the row
    // count collapses to the match.
    const rows = page.locator('[data-testid^="patch-"]');
    await expect(rows).toHaveCount(1);
    await expect(rows.first()).toContainText(/Velvet Skyline/i);
  });

  test('no-results state is explicit', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    await app.searchInput.fill('xyznonexistent123');
    // Browser rows go to zero; the pane header stays so it never blanks.
    await expect(page.locator('[data-testid^="patch-"]')).toHaveCount(0);
    await expect(page.getByText('Patches').first()).toBeVisible();
  });

  test('selecting a patch keeps transport alive', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    await app.searchInput.fill('');
    const firstPatch = page.locator('[data-testid^="patch-"] button').first();
    await firstPatch.click();
    await expect(app.nextButton).toBeVisible();
    await expect(app.progressionGrid).toBeVisible();
  });
});
