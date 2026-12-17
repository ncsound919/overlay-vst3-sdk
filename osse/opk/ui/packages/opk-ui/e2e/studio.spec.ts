import { expect, test } from '@playwright/test';

test.describe('studio editors', () => {
  test('overlay master opens the EQ console with all eight bands', async ({ page }) => {
    await page.goto('/?plugin=overlay-master');
    await expect(page.locator('.studio')).toBeVisible();

    await page.getByRole('button', { name: 'EQ', exact: true }).click();
    await page.locator('.studio-chain .vp-card', { hasText: 'EQ 1' }).click();

    await expect(page.locator('.studio-eq-console')).toBeVisible();
    await expect(page.locator('.vp-eq-node')).toHaveCount(8);
    await expect(page.locator('.studio-screen .vp-screen-head h2')).toHaveText('EQ 1');
    await expect(page.locator('.studio-eq-band-controls .knob').first()).toBeVisible();
  });

  test('mixology analysis keeps scope, spectrum and stereo together', async ({ page }) => {
    await page.goto('/?plugin=mixology');
    await expect(page.locator('.studio')).toBeVisible();

    await page.getByRole('button', { name: 'Analysis', exact: true }).click();
    await page.locator('.studio-chain .vp-card', { hasText: 'Visualizers' }).click();

    await expect(page.locator('.studio-analysis-cell > span')).toHaveText([
      'Scope',
      'Spectrum',
      'Stereo',
    ]);
    await expect(page.locator('.studio-analysis-cell .viz')).toHaveCount(3);
  });

  test('reset section restores an EQ band control', async ({ page }) => {
    await page.goto('/?plugin=overlay-channel-strip');
    await expect(page.locator('.studio')).toBeVisible();

    await page.locator('.studio-chain .vp-card', { hasText: 'Low' }).click();
    const knob = page.locator('.studio-eq-band-controls .knob').first();
    const before = await knob.getAttribute('aria-valuenow');

    await knob.focus();
    await knob.press('ArrowUp');
    await expect(knob).not.toHaveAttribute('aria-valuenow', before ?? '');

    await page.getByRole('button', { name: 'Reset section', exact: true }).click();
    await expect(knob).toHaveAttribute('aria-valuenow', before ?? '');
  });
});
