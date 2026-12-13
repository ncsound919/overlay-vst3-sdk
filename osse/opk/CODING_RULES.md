# OPK coding rules

These are hard rules, not style preferences.

1. **No JUCE.** OPK never includes, links, copies or ports JUCE code.
2. **No Steinberg code in `opk_core`.** VST3 types and headers live only in
   `adapters/vst3`. Core is format-neutral.
3. **The audio thread never allocates, locks, logs, does I/O, throws, or
   touches the UI.** Fixed-capacity containers, atomics, seqlocks and
   lock-free queues only.
4. **Parameter string IDs are permanent.** Once a plugin ships, an ID is
   never renamed, reused or repurposed. The stable 64-bit hash is derived
   from the string.
5. **Reuse before rewrite.** If an engine in the fleet already does it
   JUCE-free, adopt it. New DSP needs a reason the existing one is wrong.
6. **Vendored code is never edited in place.** Pin it, hash it, record it in
   `PROVENANCE.md`, and update through the upstream sync tool.
7. **Every module has a spec and a provenance entry** before it is
   implemented.
8. **Determinism is a feature.** Seeded RNG only; the same input must produce
   the same output bytes. Every DSP block gets known-answer tests and render
   hashes where applicable.
9. **State is versioned and checksummed.** Old presets must always load via a
   migration path.
10. **Platform code stays at the edge.** `opk_core` is portable C++20; only
    adapters, the UI host and tooling know about Windows, VST3 or WebView2.

## Format boundary

```
opk_core  <- plugin author code, DSP, params, state
adapters/vst3  <- VST3 SDK, host interfaces, parameter translation
adapters/clap  <- later, same core
```

If a change needs a Steinberg type above `adapters/vst3`, the design is wrong.
