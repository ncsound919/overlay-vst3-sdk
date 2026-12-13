import { defineConfig, type Plugin } from 'vite';
import react from '@vitejs/plugin-react';
import { viteSingleFile } from 'vite-plugin-singlefile';

// No network, no external origins. Only the production bundle gets the CSP:
// the dev server needs external module scripts to work.
const CSP =
  "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; " +
  "img-src data:; font-src data:; connect-src 'none'";

function cspPlugin(): Plugin {
  return {
    name: 'opk-csp',
    apply: 'build',
    transformIndexHtml(html) {
      return html.replace(
        '</head>',
        `  <meta http-equiv="Content-Security-Policy" content="${CSP}" />\n  </head>`,
      );
    },
  };
}

// One self-contained dist/index.html: embedded into the plugin binary and
// served to the WebView from memory, never from disk or the network.
export default defineConfig({
  plugins: [react(), viteSingleFile(), cspPlugin()],
  base: './',
  build: { target: 'es2020' },
});
