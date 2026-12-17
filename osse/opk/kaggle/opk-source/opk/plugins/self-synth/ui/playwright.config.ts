import { defineConfig, devices } from '@playwright/test';

/**
 * Self-Synth plugin-ui E2E — Playwright configuration.
 * Serves the built Vite bundle (JUCE WebView-compatible, base "./").
 * See tests/e2e/README for the release gate this guards.
 */
export default defineConfig({
  testDir: './tests/e2e',
  fullyParallel: true,
  forbidOnly: !!process.env.CI,
  retries: process.env.CI ? 2 : 0,
  workers: process.env.CI ? 2 : undefined,
  timeout: 60_000,
  expect: { timeout: 10_000 },
  reporter: [
    ['list'],
    ['html', { outputFolder: 'playwright-report', open: 'never' }],
    ['junit', { outputFile: 'playwright-results.xml' }],
    ['json', { outputFile: 'playwright-results.json' }],
  ],
  use: {
    baseURL: process.env.BASE_URL || 'http://localhost:4173',
    trace: 'on-first-retry',
    screenshot: 'only-on-failure',
    // Video needs the ffmpeg browser bundle; keep it in CI (install
    // --with-deps) and off locally so a missing bundle never blocks the gate.
    video: process.env.CI ? 'retain-on-failure' : 'off',
    actionTimeout: 10_000,
    navigationTimeout: 30_000,
  },
  projects: [
    // System Chrome: no Playwright browser download needed on this machine
    // (the npm `node` shim breaks Playwright's bundled-browser spawning here).
    { name: 'chromium', use: { ...devices['Desktop Chrome'], channel: 'chrome' } },
    ...(process.env.CI
      ? [
          { name: 'firefox', use: { ...devices['Desktop Firefox'] } },
          { name: 'webkit', use: { ...devices['Desktop Safari'] } },
        ]
      : []),
  ],
  webServer: {
    // Bypassed `npm run preview` AND bare `node` (both spawn through a
    // broken .cmd shim on this machine) — invoke the Node exe directly.
    command:
      'C:/tools/node/node.exe ../../node_modules/vite/bin/vite.js preview --port 4173 --strictPort --host 127.0.0.1',
    url: 'http://localhost:4173',
    reuseExistingServer: !process.env.CI,
    timeout: 120_000,
    cwd: 'apps/plugin-ui',
  },
});
