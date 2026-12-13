# State Migration Fixtures

Purpose: capture old preset/state payloads before adding new params, so upgrades can be verified against real saved states.

## Layout

```
fixtures/
  README.md
  <synth>/
    v<old>/example-state.xml|bin|json
    v<old>/expected.json   # optional normalized expectations
```

## Minimum fixture set per active synth

- Default/init state from current released/local build.
- One "user-edited" state with non-default values.
- One edge-case state (max polyphony/FX/mod settings if present).
- After upgrade: same fixtures must load with `ok=true`, no crash, and new params at defaults.

## Test pattern (JUCE/plugin)

1. Load fixture bytes into processor `setStateInformation` / project state loader.
2. Assert processor does not crash and audio prepares/renders one block.
3. Assert known old params round-trip or migrate.
4. Assert new params have defaults.
5. Save state again; assert `schemaVersion`/version marker is current.

## Active scope

- SuperSynth - has `SUPERSYNTH_STATE` wrapper `version=1`; capture wrapper + legacy plain APVTS.
- Ambios - plain APVTS XML today; add explicit schema version wrapper/migration.
- VectorChip - plain APVTS XML today; add explicit schema version wrapper/migration.
- Modi - plain APVTS XML today; add explicit schema version wrapper/migration.
- Self-Synth - already has v1/v2; capture v1 and v2 session fixtures.
