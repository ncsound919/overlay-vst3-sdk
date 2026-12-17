import tailwindcss from '@tailwindcss/vite';
import react from '@vitejs/plugin-react';
import path from 'path';
import { defineConfig } from 'vite';

/**
 * The build output is embedded verbatim into the JUCE plugin as binary data
 * (see plugin/CMakeLists.txt), then served over a custom resource provider.
 *
 * Keep `base` at '/' — the resource provider receives root-relative paths such
 * as "/assets/index-abc123.js" and maps them onto BinaryData symbols.
 */
const rootDir = import.meta.dirname;

export default defineConfig({
  plugins: [react(), tailwindcss()],
  resolve: {
    alias: { '@': path.resolve(rootDir, '.') },
  },
  server: {
    hmr: process.env.DISABLE_HMR !== 'true',
    watch: process.env.DISABLE_HMR === 'true' ? null : { ignored: ['**/*.woff2'] },
    // The personal-kit server sends no CORS headers, so the browser cannot read
    // it cross-origin. Proxy it for the dev preview only (builds are unaffected).
    proxy: {
      '/kit': {
        target: 'http://127.0.0.1:8765',
        changeOrigin: true,
        rewrite: (p) => p.replace(/^\/kit/, ''),
      },
    },
  },
  build: {
    // One self-contained bundle for the OPK WebView (scripts/assemble.mjs
    // inlines the emitted JS and CSS into dist/index.html).
    assetsDir: 'assets',
    sourcemap: false,
    target: 'es2022',
    cssCodeSplit: false,
    assetsInlineLimit: 100_000_000,
    modulePreload: false,
    rollupOptions: {
      output: {
        inlineDynamicImports: true,
      },
    },
  },
});
