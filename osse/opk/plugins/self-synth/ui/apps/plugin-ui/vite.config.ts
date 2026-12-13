import { defineConfig } from "vite";
import react from "@vitejs/plugin-react";
import { fileURLToPath } from "node:url";
import { resolve } from "node:path";

// This package is ESM, so `__dirname` does not exist at config load time.
const here = fileURLToPath(new URL(".", import.meta.url));

// Self-Synth plugin UI — Vite config
//
// Rules:
//  - base "./" so the built bundle works when served from a JUCE WebView
//    (file:// origin) without an HTTP server.
//  - Single bundle (manualChunks disabled) so JUCE can load one JS file.
//  - Output to dist/ which shells/vst will copy to UiAssets/.

export default defineConfig({
  plugins: [react()],

  base: "./",

  resolve: {
    alias: {
      "selfsynth-ui-protocol": resolve(here, "../../packages/protocol/src/index.ts"),
      "selfsynth-ui-design": resolve(here, "../../packages/design/src/index.ts"),
    },
  },

  build: {
    outDir: "dist",
    emptyOutDir: true,
    // Single bundle — no code splitting for JUCE WebView compatibility.
    rollupOptions: {
      output: {
        manualChunks: undefined,
        inlineDynamicImports: true,
      },
    },
  },
});
