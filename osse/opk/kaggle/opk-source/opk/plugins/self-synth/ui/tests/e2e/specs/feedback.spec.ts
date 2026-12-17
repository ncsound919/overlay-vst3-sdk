import { test, expect } from '@playwright/test';
import { SynthPage } from '../pages/SynthPage';

/**
 * Release gate (PLATFORM §5 / SYNTH-80S §11): all five buttons + Keep record
 * feedback against the current bar and never silently no-op.
 */
test.describe('Feedback', () => {
  test('all five buttons + Keep record with bar-scoped toast', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    for (const name of ['mix', 'vibe', 'chords', 'bop', 'feel'] as const) {
      await app.feedbackButton(name).click();
      await expect(app.toast).toContainText(new RegExp(`${name}.*bar`, 'i'));
      await expect(app.feedbackButton(name)).toHaveAttribute('aria-pressed', 'true');
    }

    await app.keepButton.click();
    await expect(app.toast).toContainText(/kept locally|progression kept/i);
    await expect(app.keepButton).toHaveAttribute('aria-pressed', 'true');
  });

  test('feedback toggles off on second press', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    await app.feedbackButton('chords').click();
    await expect(app.feedbackButton('chords')).toHaveAttribute('aria-pressed', 'true');
    await app.feedbackButton('chords').click();
    await expect(app.feedbackButton('chords')).toHaveAttribute('aria-pressed', 'false');
  });
});
