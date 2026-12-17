import { defineConfig } from "vite";

// base "./" keeps asset URLs relative: the same build works from the embedded
// resource provider and from the dev server.
export default defineConfig({
  base: "./",
  esbuild: { jsx: "automatic" },
  server: {
    port: 5173,
    strictPort: true,
    // woff2 files get locked by the embed pipeline on Windows - never watch them.
    watch: { ignored: ["**/*.woff2"] },
  },
  build: { outDir: "dist", emptyOutDir: true },
});
