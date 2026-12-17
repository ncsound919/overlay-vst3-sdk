// Assembles the Self-Synth React build into one HTML file for the OPK
// WebView host, and injects the bridge shim that maps the UI's native
// transport onto OPK's WebView2 bridge.
//
//   node assemble.mjs [<app dist dir>] [<output html>]
//
// Defaults: apps/plugin-ui/dist -> dist/index.html (both under ui/).
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const distDir = resolve(process.argv[2] ?? join(here, 'apps', 'plugin-ui', 'dist'));
const outFile = resolve(process.argv[3] ?? join(here, 'dist', 'index.html'));

const MIME = {
  '.js': 'text/javascript',
  '.css': 'text/css',
  '.ttf': 'font/ttf',
  '.woff2': 'font/woff2',
  '.png': 'image/png',
  '.svg': 'image/svg+xml',
  '.json': 'application/json',
};

function dataUri(file) {
  const extension = file.slice(file.lastIndexOf('.'));
  const mime = MIME[extension] ?? 'application/octet-stream';
  return `data:${mime};base64,${readFileSync(file).toString('base64')}`;
}

function assetFile(reference, base) {
  const clean = reference.replace(/["']/g, '').trim();
  if (clean.startsWith('data:') || clean.startsWith('http')) return null;
  const relative = clean.startsWith('/') ? clean.slice(1) : clean;
  return join(base, relative);
}

// The shim runs before the app: it turns OPK's WebView2 bridge into the
// `selfsynth_native` / MessageEvent transport the protocol expects, and polls
// the visual frame because the OPK bridge is pull-based.
const SHIM = `<script>
(function () {
  var webview = window.chrome && window.chrome.webview;
  if (!webview) return;
  window.selfsynth_native = function (json) {
    webview.postMessage(JSON.stringify({ type: 'action', id: 'bridge', payload: json }));
  };
  webview.addEventListener('message', function (event) {
    var message = event.data;
    if (!message || message.type !== 'plugin.state' || message.data === undefined) return;
    var frame = typeof message.data === 'string' ? message.data : JSON.stringify(message.data);
    window.dispatchEvent(new MessageEvent('message', { data: frame }));
  });
  setInterval(function () {
    if (window.selfsynth_native) {
      window.selfsynth_native(JSON.stringify({ type: 'requestVisual' }));
    }
  }, 100);
})();
</script>`;

const CSP =
  `<meta http-equiv="Content-Security-Policy" content="default-src 'none'; ` +
  `script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data:; ` +
  `font-src data:; connect-src 'none'" />`;

let html = readFileSync(join(distDir, 'index.html'), 'utf8');

// Stylesheets, with their font/image references inlined.
html = html.replace(/<link[^>]*rel="stylesheet"[^>]*href="([^"]+)"[^>]*>/g, (_match, href) => {
  const file = join(distDir, href);
  let css = readFileSync(file, 'utf8');
  css = css.replace(/url\(([^)]+)\)/g, (original, reference) => {
    const target = assetFile(reference, dirname(file));
    if (target === null) return original;
    return `url(${dataUri(target)})`;
  });
  return `<style>${css}</style>`;
});

// The app script, with imported assets (images) inlined.
html = html.replace(/<script[^>]*src="([^"]+)"[^>]*><\/script>/g, (_match, src) => {
  let js = readFileSync(join(distDir, src), 'utf8');
  js = js.replace(/(["'`])(\.?\/?assets\/[^"'`]+)\1/g, (original, quote, reference) => {
    try {
      return quote + dataUri(join(distDir, reference)) + quote;
    } catch {
      return original;
    }
  });
  return `<script type="module">${js}</script>`;
});

html = html.replace('</head>', `${CSP}\n  </head>`);
html = html.replace('<body>', `<body>\n${SHIM}`);

mkdirSync(dirname(outFile), { recursive: true });
writeFileSync(outFile, html);
console.log(`assembled ${outFile} (${html.length} bytes)`);
