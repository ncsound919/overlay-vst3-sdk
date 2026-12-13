# Modi fixtures

Current state: plain APVTS XML via `getStateInformation/setStateInformation`; CC automation state may be stored separately (verify).
Capture before upgrade:
- `legacy-default.xml`
- `legacy-edited.xml` (non-default params + CC automation mappings/learned CCs)

Expected migration: preserve param values and automation mappings; add new macros/mod slots at defaults with schema version marker.