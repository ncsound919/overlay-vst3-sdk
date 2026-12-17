# Audit - Preset Forge (2026-12-14)

Scope: `kaggle/preset-forge/` (core package, catalog, transfer, CLI, kernel),
`kaggle/README.md`, `kaggle/stage-source.ps1`.

## Verification evidence

| Check | Result |
|---|---|
| Unit tests (`python -m unittest discover -s tests`) | **26/26 pass** |
| Factory banks, 64 per engine | 64/64/64 generated, **0 invalid** presets |
| Full parameter coverage | Wavechip 110/110, Overlay 80 374/374, Perry 68/68 |
| Instrument catalog | **37 instruments** profiled from `params.json` |
| Cross-engine transfer (Overlay 80 -> Perry) | valid target state; cutoff 40/100 -> 474.7 Hz, attack 66.7 -> 0.26 s |
| Kaggle kernel code path | verified locally via `FORGE_SOURCE_ROOT` / `FORGE_WORK`; catalog + banks written |
| Remote Kaggle push | **not verified** - `403` because the CLI is authenticated as `tap4500` while `terrenceperry/opk-source` is owned by another account |

## Findings

1. **No correctness defects found in the forge core.** Banks validate against the
   plugin schemas; ids and names are unique; generation is deterministic per seed.
2. **Remote execution is unproven.** The kernel path is exercised locally with the
   same code, but no Kaggle run has happened with the current credentials. Do not
   claim a cloud run until one is pulled.
3. **Perry musicality is lower (mean 0.682) than Wavechip/Overlay 80 (~0.734).**
   The critic's style-fit term is harsher on schemas with fewer parameters. This
   is calibration, not a bug; the `min_musicality` gate (0.55) still holds.
4. **Transfer recall is intentionally low.** Overlay 80 -> Perry matched 12
   controls; the other 56 stay at their defaults. Matching is precision-first
   (role + FX unit, canonical log-Hz / log-seconds). Recall could grow with
   finer roles, at the cost of wrong matches.
5. **Archive coverage of 1.6% is not a defect.** The archive has 4096 cells; a
   64-preset bank can only cover 64. The useful signal is pairwise distance and
   per-axis spread, which the baseline comparison shows is 4-8x the naive
   randomizer.
6. **The LLM designer is not wired to the catalog yet.**
   `out/catalog-prompt.txt` is the integration artifact; the Perry
   `llmSoundDesigner.ts` prompt is still hand-written.
7. **Artifacts in `out/` are generated data.** Regenerate rather than hand-edit:
   `python forge.py --engine all --count 64 --seed 20261214 --out out`.

## Recourse integration

`presetforge/preference.py` + `rank.py` adopt the Recourse SoundLab rating-loop
design: pairwise A/B comparisons aggregated with Elo and Bradley-Terry, exported
as standings and usable as parent selection for the next generation.

## Verdict

Code quality: **pass**. Cloud verification and LLM prompt wiring remain open;
both are integration items, not generator defects.
