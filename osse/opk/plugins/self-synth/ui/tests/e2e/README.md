# plugin-ui E2E — release gate

Playwright suite proving the synth faceplate works as intended for release:
the app loads, transport never stalls, feedback + Keep record, the grid edits,
the library searches, the mixer/session tabs work, and the bridge protocol
stays total (malformed frames ignored, snapshots connect).

## Layout (per E2E patterns)

```
tests/e2e/
├── pages/SynthPage.ts   # Page Object Model — data-testid locators only
├── specs/               # app, transport, feedback, progression, browse, mixer, bridge
├── api/                 # reserved for hosted-bridge endpoint checks
playwright.config.ts     # chromium locally; +firefox/webkit in CI
```

## Run

```bash
npm run build        # must pass first — serves JUCE WebView bundle from dist/
npx playwright install chromium
npm run e2e          # headed: npx playwright test --headed
```

Preview server is managed by the config (`vite preview` on :4173).
Artifacts: `playwright-report/`, `playwright-results.*`, `artifacts/*.png`.

## Flaky policy

- No `waitForTimeout`. Wait for explicit state (toast text, aria-pressed, grid).
- Quarantine with `test.fixme(true, 'Flaky — Issue #…')`, never delete.
- Identify flakes: `npx playwright test --repeat-each=10 --retries=3`.
- Common fixes: auto-wait locators, `waitForResponse` for search, visible-state
  wait before clicking during animations.
