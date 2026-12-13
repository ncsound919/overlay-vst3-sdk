import { expect, test } from '@playwright/test';

test.beforeEach(async ({ page }) => {
  await page.goto('/');
  await expect(page.getByRole('heading', { name: 'Hello Analog' })).toBeVisible();
});

test('the mock bridge populates the surface', async ({ page }) => {
  await expect(page.getByRole('slider')).toHaveCount(4);
  await expect(page.getByRole('meter')).toHaveCount(2);
});

test('a knob responds to the keyboard and resets on double click', async ({ page }) => {
  const cutoff = page.getByRole('slider', { name: 'Cutoff' });
  const readout = page.getByRole('button', { name: 'Edit Cutoff value' });
  const initial = await readout.textContent();

  await cutoff.focus();
  await cutoff.press('ArrowUp');
  await expect(readout).not.toHaveText(initial ?? '');

  await cutoff.dblclick();
  await expect(readout).toHaveText(initial ?? '');
});

test('a knob drag changes the value', async ({ page }) => {
  const cutoff = page.getByRole('slider', { name: 'Cutoff' });
  const readout = page.getByRole('button', { name: 'Edit Cutoff value' });
  const initial = await readout.textContent();
  const box = await cutoff.boundingBox();
  if (!box) throw new Error('knob has no box');

  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2 - 60, { steps: 5 });
  await page.mouse.up();

  await expect(readout).not.toHaveText(initial ?? '');
});

test('host automation updates a control', async ({ page }) => {
  const readout = page.getByRole('button', { name: 'Edit Level value' });
  const initial = await readout.textContent();
  await expect(readout).not.toHaveText(initial ?? '', { timeout: 6000 });
});

test('the wheel nudges a knob', async ({ page }) => {
  const cutoff = page.getByRole('slider', { name: 'Cutoff' });
  const readout = page.getByRole('button', { name: 'Edit Cutoff value' });
  const initial = await readout.textContent();

  await cutoff.hover();
  await page.mouse.wheel(0, -100);
  await expect(readout).not.toHaveText(initial ?? '');
});

test('typing a value commits it', async ({ page }) => {
  await page.getByRole('button', { name: 'Edit Cutoff value' }).click();
  const input = page.getByRole('textbox', { name: 'Edit Cutoff' });
  await input.fill('1000');
  await input.press('Enter');
  await expect(page.getByRole('button', { name: 'Edit Cutoff value' })).toHaveText('1.00 kHz');
});

test('escape cancels a value edit', async ({ page }) => {
  const readout = page.getByRole('button', { name: 'Edit Cutoff value' });
  const initial = await readout.textContent();
  await readout.click();
  const input = page.getByRole('textbox', { name: 'Edit Cutoff' });
  await input.fill('42');
  await input.press('Escape');
  await expect(readout).toHaveText(initial ?? '');
});

test('the theme switch applies the token set', async ({ page }) => {
  await page.locator('.theme-picker select').selectOption('pitch');
  await expect(page.locator('html')).toHaveAttribute('data-theme', 'pitch');
  const accent = await page.evaluate(() =>
    getComputedStyle(document.documentElement).getPropertyValue('--opk-accent').trim(),
  );
  expect(accent).toBe('#ff8a00');
});

test('the lab renders every widget and design mode exports JSON', async ({ page }) => {
  await page.goto('/?lab=1');
  await expect(page.getByRole('heading', { name: 'Surface Lab' })).toBeVisible();
  await expect(page.getByRole('group', { name: 'Keyboard' })).toBeVisible();

  await page.getByLabel('Design').check();
  const json = page.getByRole('textbox', { name: 'Surface JSON' });
  await expect(json).toHaveValue(/"version": "opk.ui\/2"/);

  await page.getByRole('button', { name: 'Add group' }).click();
  await expect(json).toHaveValue(/Group 4/);
});

test('design mode previews live and edits the page title', async ({ page }) => {
  await page.goto('/?lab=1');
  await page.getByLabel('Design').check();

  await page.getByLabel('Page title').fill('Main FX');
  await expect(
    page.locator('.design-toolbar').getByRole('button', { name: 'Main FX' }),
  ).toBeVisible();

  const preview = page.getByRole('region', { name: 'Live preview' });
  await expect(preview).toBeVisible();
  await expect(preview.getByRole('slider').first()).toBeVisible();
});

test('the xy pad updates both parameters', async ({ page }) => {
  await page.goto('/?lab=1');
  const pad = page.getByRole('application', { name: 'Cutoff and Resonance' });
  const value = page.locator('.xy-value');
  const initial = await value.textContent();
  const box = await pad.boundingBox();
  if (!box) throw new Error('xy pad has no box');

  await page.mouse.move(box.x + box.width * 0.25, box.y + box.height * 0.75);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width * 0.75, box.y + box.height * 0.25, { steps: 5 });
  await page.mouse.up();

  await expect(value).not.toHaveText(initial ?? '');
});
