import { test, expect } from '@playwright/test';
import { SynthPage } from '../pages/SynthPage';

/**
 * Release gate: the editor was clipping its own controls at the size it
 * enforces (PLUGIN_EDITOR min 1180×720). These are the measurements that
 * failed before the short-height fix, kept so they cannot regress:
 * instrument scrollHeight > clientHeight, the feedback row tucked under the
 * status bar, and chord labels ellipsised inside 8 bars.
 */
test.describe('Minimum-size layout', () => {
  test.use({ viewport: { width: 1180, height: 720 } });

  test('instrument column fits the plugin minimum without clipping', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    const metrics = await page.evaluate(async () => {
      // Chord labels are measured, so the webfont must be the one that renders:
      // measuring against the fallback face reported "no clipping" while the
      // real font still truncated the last bar.
      await document.fonts.ready;
      await new Promise<void>((resolve) => requestAnimationFrame(() => resolve()));

      const instrument = document.querySelector('.ss-instrument');
      const feedback = document.querySelector('.ss-feedback');
      const status = document.querySelector('[data-testid=status-bar]');
      if (!instrument || !feedback || !status) throw new Error('faceplate missing');

      // scrollWidth rounds to whole pixels and reports the clipped width once
      // text-overflow kicks in, so measure the label's natural advance in a
      // hidden probe with the same font instead.
      const chords = Array.from(document.querySelectorAll('.ss-bar-chord')).map((node) => {
        const styles = getComputedStyle(node);
        const probe = document.createElement('span');
        probe.style.position = 'absolute';
        probe.style.visibility = 'hidden';
        probe.style.whiteSpace = 'nowrap';
        probe.style.font = styles.font;
        probe.style.letterSpacing = styles.letterSpacing;
        probe.textContent = node.textContent ?? '';
        document.body.appendChild(probe);
        const needed = probe.getBoundingClientRect().width;
        probe.remove();
        return { text: node.textContent ?? '', available: node.clientWidth, needed };
      });

      return {
        clientHeight: instrument.clientHeight,
        scrollHeight: instrument.scrollHeight,
        feedbackBottom: feedback.getBoundingClientRect().bottom,
        statusTop: status.getBoundingClientRect().top,
        chords,
        pageOverflow:
          document.documentElement.scrollWidth > document.documentElement.clientWidth ||
          document.documentElement.scrollHeight > document.documentElement.clientHeight,
      };
    });

    expect(metrics.scrollHeight, 'instrument content overflows its column').toBeLessThanOrEqual(
      metrics.clientHeight,
    );
    expect(metrics.feedbackBottom, 'feedback row sits under the status bar').toBeLessThanOrEqual(
      metrics.statusTop,
    );
    expect(metrics.pageOverflow, 'page overflows the editor at its minimum size').toBe(false);

    const clipped = metrics.chords.filter((chord) => chord.needed > chord.available + 0.5);
    expect(clipped.map((chord) => chord.text), 'chord labels clipped at minimum width').toEqual([]);
  });

  test('faceplate reports offline state honestly', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    // No bridge in this harness: the transport pill must not claim RUNNING,
    // and the status bar must not invent engine facts it was never given.
    await expect(page.getByText('PREVIEW').first()).toBeVisible();
    await expect(app.statusBar).toContainText(/Idle/);
    await expect(app.statusBar).not.toContainText(/Running/i);
    await expect(app.statusBar).not.toContainText(/Harness/);
    await expect(app.statusBar).not.toContainText(/kHz/);
  });
});
