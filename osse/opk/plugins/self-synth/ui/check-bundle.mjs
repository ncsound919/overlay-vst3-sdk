// Smoke-checks the assembled single-file UI in Chrome: it must mount and log
// no page errors. Run from ui/: node check-bundle.mjs
import { chromium } from '@playwright/test';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const bundle = pathToFileURL(resolve('dist/index.html')).href;
const browser = await chromium.launch({ channel: 'chrome' });
const page = await browser.newPage();

const errors = [];
page.on('pageerror', (error) => errors.push(`pageerror: ${error.message}`));
page.on('console', (message) => {
  if (message.type() === 'error') errors.push(`console: ${message.text()}`);
});

await page.goto(bundle);
await page.waitForTimeout(2000);

const root = await page.locator('.ss-app').count();
const text = (await page.locator('body').innerText()).slice(0, 120).replace(/\s+/g, ' ');

console.log(`ss-app mounted: ${root > 0}`);
console.log(`text: ${text}`);
console.log(`errors: ${errors.length}`);
for (const error of errors) console.log(`  ${error}`);

await browser.close();
if (root === 0 || errors.length > 0) process.exit(1);
