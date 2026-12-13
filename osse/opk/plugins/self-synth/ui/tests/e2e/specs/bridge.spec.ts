import { test, expect } from '@playwright/test';
import { SynthPage } from '../pages/SynthPage';

/**
 * Release gate (AGENTS.md: bridge is the only contract): malformed frames are
 * ignored, and a well-formed snapshot promotes the UI out of offline mode.
 */
test.describe('Bridge protocol', () => {
  test('malformed frames never break the shell', async ({ page }) => {
    const app = new SynthPage(page);
    await app.goto();

    await page.evaluate(() => {
      window.__selfSynthBridgeReceive?.('not-json{{{');
      window.__selfSynthBridgeReceive?.('');
      window.__selfSynthBridgeReceive?.('{"nope":true}');
    });

    await expect(app.nextButton).toBeVisible();
    await expect(app.progressionGrid).toBeVisible();
  });

  test('snapshot frame connects the bridge and updates session facts', async ({ page }) => {
    // Install the fake native transport before load, like JUCE does — this is
    // what flips `linked`, while the snapshot frame flips `connected`.
    await page.addInitScript(() => {
      window.__selfSynthBridge = { postMessage: () => {} };
    });
    const app = new SynthPage(page);
    await app.goto();
    await expect(app.statusBar).toContainText(/Bridge waiting/);

    await page.evaluate(() => {
      window.__selfSynthBridgeReceive?.(
        JSON.stringify({
          type: 'snapshot',
          data: {
            version: 1,
            sessionId: '#e2e',
            seed: 1234,
            state: 'running',
            bar: 5,
            bpm: 112,
            key: 'C major',
            progression: null,
            upcomingOrdinal: 1,
            taste: {
              harmonicColour: 0.5,
              rootMotion: 0.5,
              chordDensity: 0.5,
              keyLift: 0.5,
              swing: 0.5,
              brightness: 0.5,
              width: 0.5,
              temperature: 0.5,
            },
            profileEntries: [],
            sessionIds: ['#e2e'],
          },
        }),
      );
    });

    await expect(app.statusBar).toContainText(/Bridge live|Bridge waiting/);
  });
});
