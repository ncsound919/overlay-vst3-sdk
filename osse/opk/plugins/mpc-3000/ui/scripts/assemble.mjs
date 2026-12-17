// Assembles the Vite build into one HTML file for the OPK WebView host
// (opk_add_vst3_plugin(... UI_BUNDLE ui/dist/index.html)).
//
// Vite is configured to emit a single JS chunk with fonts/images inlined as
// data URIs (assetsInlineLimit + inlineDynamicImports), so the assembler only
// has to inline the JS and CSS tags and resolve root-relative public assets
// such as /textures/*.png.
//
//   node scripts/assemble.mjs
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const distDir = resolve(here, '..', 'dist');
const indexPath = join(distDir, 'index.html');

const MIME = {
  '.js': 'text/javascript',
  '.css': 'text/css',
  '.ttf': 'font/ttf',
  '.woff2': 'font/woff2',
  '.woff': 'font/woff',
  '.png': 'image/png',
  '.jpg': 'image/jpeg',
  '.jpeg': 'image/jpeg',
  '.svg': 'image/svg+xml',
  '.json': 'application/json',
};

function dataUri(file) {
  const extension = file.slice(file.lastIndexOf('.')).toLowerCase();
  const mime = MIME[extension] ?? 'application/octet-stream';
  return `data:${mime};base64,${readFileSync(file).toString('base64')}`;
}

function resolveAsset(reference) {
  const clean = reference.replace(/["']/g, '').trim();
  if (!clean || clean.startsWith('data:') || clean.startsWith('http') || clean.startsWith('#')) return null;
  const relative = clean.startsWith('/') ? clean.slice(1) : clean;
  const file = join(distDir, relative);
  return existsSync(file) ? file : null;
}

const CSP =
  `<meta http-equiv="Content-Security-Policy" content="default-src 'none'; ` +
  `script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data: blob:; ` +
  `font-src data:; media-src data: blob:; frame-src 'self' data:; ` +
  `connect-src 'self' http://127.0.0.1:8765 http://localhost:8765" />`;

let html = readFileSync(indexPath, 'utf8');

// Module preload links are irrelevant once everything is inlined.
html = html.replace(/<link[^>]*rel="modulepreload"[^>]*>\s*/g, '');

// Stylesheets: inline, resolving any public-folder url(...) references.
html = html.replace(/<link[^>]*rel="stylesheet"[^>]*href="([^"]+)"[^>]*>/g, (_match, href) => {
  const file = resolveAsset(href);
  if (file === null) return '';
  let css = readFileSync(file, 'utf8');
  css = css.replace(/url\(([^)]+)\)/g, (original, reference) => {
    const target = resolveAsset(reference);
    return target === null ? original : `url(${dataUri(target)})`;
  });
  return `<style>${css}</style>`;
});

// App script: inline, replacing any remaining emitted asset references.
html = html.replace(/<script[^>]*src="([^"]+)"[^>]*><\/script>/g, (_match, src) => {
  const file = resolveAsset(src);
  if (file === null) return '';
  let js = readFileSync(file, 'utf8');
  js = js.replace(/(["'`])(\.?\/?assets\/[^"'`]+)\1/g, (original, quote, reference) => {
    const target = resolveAsset(reference);
    return target === null ? original : `${quote}${dataUri(target)}${quote}`;
  });
  // An inline module script must not contain a literal closing tag.
  js = js.replace(/<\/script/gi, '<\\/script');
  return `<script type="module">${js}</script>`;
});

// The CSP must precede the inlined style/script tags (meta policies only
// govern content parsed after them).
html = html.replace('<head>', `<head>\n    ${CSP}`);

mkdirSync(distDir, { recursive: true });
writeFileSync(indexPath, html);
console.log(`[assemble] wrote ${indexPath} (${html.length} bytes)`);
