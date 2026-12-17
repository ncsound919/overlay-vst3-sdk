import { spawnSync } from "node:child_process";

// tsgo (TypeScript 7 native) can crash with StackOverflow/OOM under default
// Go parallelism on this repo; GOMAXPROCS=1 keeps it stable.
const r = spawnSync("npx", ["tsc", "--noEmit"], {
  stdio: "inherit",
  shell: true,
  env: { ...process.env, GOMAXPROCS: "1" },
});
process.exit(r.status ?? 1);
