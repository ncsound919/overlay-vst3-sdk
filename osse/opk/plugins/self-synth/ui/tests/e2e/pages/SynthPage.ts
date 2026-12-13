import { Page, Locator, expect } from '@playwright/test';

/**
 * Page Object Model for the Self-Synth plugin UI.
 * All locators use versioned data-testid hooks (stable across skins/layouts).
 * Never use arbitrary timeouts — wait for explicit UI state instead.
 */
export class SynthPage {
  readonly page: Page;
  readonly nextButton: Locator;
  readonly pauseButton: Locator;
  readonly keepButton: Locator;
  readonly toast: Locator;
  readonly statusBar: Locator;
  readonly progressionGrid: Locator;
  readonly searchInput: Locator;
  readonly mixer: Locator;
  readonly sessionPanel: Locator;
  readonly regenerateBarButton: Locator;
  readonly visualizer: Locator;

  constructor(page: Page) {
    this.page = page;
    this.nextButton = page.getByTestId('next-btn');
    this.pauseButton = page.getByTestId('pause-btn');
    this.keepButton = page.getByTestId('keep-btn');
    this.toast = page.getByTestId('toast');
    this.statusBar = page.getByTestId('status-bar');
    this.progressionGrid = page.getByTestId('progression-grid');
    this.searchInput = page.getByTestId('search-input');
    this.mixer = page.getByTestId('mixer');
    this.sessionPanel = page.getByTestId('session-panel');
    this.regenerateBarButton = page.getByTestId('regenerate-bar');
    this.visualizer = page.getByTestId('visualizer');
  }

  async goto() {
    await this.page.goto('/');
    await this.page.waitForLoadState('domcontentloaded');
    // App shell must hydrate: Next transport is the primary action.
    await expect(this.nextButton).toBeVisible();
    await expect(this.progressionGrid).toBeVisible();
  }

  feedbackButton(name: 'mix' | 'vibe' | 'chords' | 'bop' | 'feel'): Locator {
    return this.page.getByTestId(`feedback-${name}`);
  }

  barCell(bar: number): Locator {
    return this.page.getByTestId(`bar-${bar}`);
  }

  pinButton(bar: number): Locator {
    return this.page.getByTestId(`pin-bar-${bar}`);
  }

  async toastText(): Promise<string> {
    return (await this.toast.textContent()) ?? '';
  }

  async collectConsoleErrors(): Promise<string[]> {
    const errors: string[] = [];
    this.page.on('pageerror', (err) => errors.push(String(err)));
    this.page.on('console', (msg) => {
      if (msg.type() === 'error') errors.push(msg.text());
    });
    return errors;
  }
}
