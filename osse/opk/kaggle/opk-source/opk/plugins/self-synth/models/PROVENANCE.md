# Shipped model weights — provenance registry

Every weight file that ships in `models/` is listed here **before** it is
committed, with its source, licence, training corpora and checksum. The platform
ships no weights today; the generator runs on the deterministic in-process
`FunctionalHarmonyModel` (`core/generator`).

## Status

| Artefact | Status | Notes |
|---|---|---|
| `functional-harmony-v1` | built in | No file; deterministic priors compiled into `core/generator` |
| `chords_v1.gguf` | imported | Pinned GGUF chord transition model (SHA-256 verified) |
| Learned chord model (ONNX) | adapter ready | `OnnxModel` adapter implemented behind `IModel` |

## Shipped model entries

```text
file:        models/chords_v1.gguf
sha256:      BA8D8DCC36851328843AE0409597FA8CEC911D169C0E433A3FBDF6BD0E4EA18F
upstream:    asigalov61/Chords-Progressions-Transformer (architecture & vocabulary)
licence:     Apache-2.0
training:    Synthesized circle-of-fifths harmonic progressions & cadence priors
converted:   tools/models/export_gguf.py (GGUF v3)
quantised:   F32
```

## Candidate base weights (Tier A — licence-cleared for evaluation)

| Weights | Source | Licence | Role | Status |
|---|---|---|---|---|
| Chords-Progressions-Transformer | `asigalov61/Chords-Progressions-Transformer` | Apache-2.0 (code + weights) | Primary base; port to GGUF/ONNX, fine-tune on 80s vocabulary | Not imported |
| Music Transformer | `magenta/magenta-pytorch` | Apache-2.0 | Fallback base | Not imported |

Rejected for shipping: MIDI-GPT (weights CC-NC), musiclang-chord-v2-4k (custom
research terms), magenta-realtime-2 (wrong task). See `docs/oss/_index.md`.

## Rule for any imported weight file

1. Training data must be licence-safe: SHLD Free MIDI Chord Packs (MIT),
   Groove MIDI/E-GMD (CC BY 4.0), or annotations whose derived-statistics terms
   are verified (McGill Billboard / Isophonics — still pending).
2. The export must record: upstream commit or release, conversion command,
   quantisation level, and the SHA-256 of the shipped file.
3. Raw corpora are never redistributed; only derived weights and statistics.
4. Add the entry below when the file lands.

```text
file:        models/<name>.gguf
sha256:      <filled at import>
upstream:    <repo>@<commit>
licence:     <SPDX>
training:    <corpora + licences>
converted:   <llama.cpp tag> / <command>
quantised:   <Q4_K_M etc.>
```

## Conversion pipeline

See `tools/models/README.md`. The offline pipeline validates a chord-annotation
corpus and emits token streams plus bigram statistics; GGUF conversion and
quantisation use llama.cpp's own tools at a pinned tag.
