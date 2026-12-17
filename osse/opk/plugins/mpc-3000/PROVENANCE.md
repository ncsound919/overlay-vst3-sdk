# Provenance - vendored MPC3000 engine

`src/mpc3000/` is a byte-identical copy of the JUCE-free engine from the MPC3000
project at `E:\VST PLUGINS\MPC3000\source\engine`.

| Field | Value |
|---|---|
| Upstream root | `E:\VST PLUGINS\MPC3000\source\engine` |
| Copied subtrees | `include/`, `src/`, `vendor/signalsmith-stretch/`, `vendor/signalsmith-linear/` |
| Files | 67 |
| Tree hash (SHA-256 of sorted `relpath <file sha256>` lines) | `5441840d9893b2641f01f1485d1b8c8e9546fa63e7e06454316039738090d173` |
| Synced | 2026-12-16 (includes the upstream channel-strip re-prepare guard and output-stage oversampling buffer reserve) |

Not copied: `vendor/mame/` (reference material, not compiled), `tests/`,
`tools/`, `CMakeLists.txt` (OPK has its own source list in
`plugins/mpc-3000/CMakeLists.txt`).

Edit the engine upstream, then re-copy and update this hash. Never edit
`src/mpc3000/` in place.
