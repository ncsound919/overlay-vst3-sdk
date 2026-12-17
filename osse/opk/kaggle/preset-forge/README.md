# Preset Forge

Diversity-aware generative preset design for the OPK synths, runnable on
Kaggle compute as part of the OSSe Kaggle integration.

Targets: **Wavechip**, **Overlay 80**, **Perry Synth** - each read from its
`params.json` / `surface.json`, so no parameter list is hard-coded here.

## Why a forge instead of a randomizer

A uniform randomizer produces a bank that *looks* varied but clusters: many
knobs average out, and a handful of regions of the sound space get hit over
and over. The forge is built around three ideas:

1. **Style plans, not uniform rolls.** A style ("chip bass", "vector pad",
   "granular atmos") samples a *trait vector* - brightness, transient, motion,
   space, grit, width, low end, density, wildness - and those traits drive
   parameter families and roles (cutoff, attack, LFO depth, reverb mix, ...).
   A bass patch stays bass-shaped while still exploring.
2. **A MAP-Elites archive.** Descriptors (brightness, transient, motion,
   space, grit, width, ...) are bucketed into a grid. A candidate is banked
   only if its cell is empty or it beats the occupant. The archive refuses
   near-duplicates by construction.
3. **A novelty floor.** Adjacent cells can still sound alike, so a candidate
   must also be a minimum distance from everything already banked. The floor
   relaxes only when a region is saturated.

Musical guard rails run after sampling: wetness budget, resonance/drive
harshness limits, style articulation checks (pluck attack, pad release, bass
width), output headroom, and a minimum number of moved parameters.

## Inventory of the existing preset systems

| Where | Count | How they are made |
|---|---|---|
| Overlay 80 UI (`Overlay-80/source/src/data/presets.ts`) | 10 | hand-written, 5 categories x 2 |
| Perry Synth UI (`Perry Synth/src/data/presets.ts`) | 18 | hand-written, 6 categories x 3 |
| Perry Synth agent (`src/data/smartRandomize.ts`) | unbounded | seeded Monte Carlo + local refinement + critic |
| Wavechip UI (`wavechip/src/data/presets.ts`) | 200 | 4 hand-tuned ROM-A patches + 12 ROM-B specs, expanded by shallow variants |
| Wavechip OPK (`plugins/wavechip`) | 6 | host programs ported from the JUCE build |
| Perry Synth OPK (`plugins/perry-synth`) | factory table | host programs |
| Overlay 80 OPK (`plugins/overlay-80`) | - | no host programs |

The weak spots the forge addresses: Wavechip's 200 patches come from only 16
ancestors with a few jittered fields, Overlay 80 has no generative path at
all, and Perry's agent has no batch-level diversity control - each call is
optimized alone.

## Usage

Local (from this directory):

```powershell
# all engines, 64 presets each
python forge.py --engine all --count 64 --seed 20261214 --out out

# one engine, restricted styles
python forge.py --engine wavechip --count 32 --styles chip-lead,vector-pad

# any instrument in the fleet, by fuzzy name
python forge.py --instrument "overlay reverb" --count 16
python forge.py --instrument "overlay 80,perry synth" --count 8 --brief "warm wide evolving pad"

# print the instrument catalog
python forge.py --list

# write catalog.json / catalog.md / catalog-prompt.txt (LLM-ready)
python forge.py --catalog --engine perry --count 1 --quiet

# design on one instrument, then port the bank to another
python forge.py --instrument overlay-80 --brief "warm wide evolving pad" `
  --count 8 --transfer-to "perry synth"

# tune the search
python forge.py --engine overlay80 --count 128 --buckets 5 --candidates 24
```

## Instrument awareness

`presetforge/catalog.py` profiles every OPK plugin that declares a
`params.json` (37+ instruments). Each profile carries:

- **category** (`synth`, `effect`, `drum`, `rompler`, `utility`),
- **capabilities** (`filter`, `envelope`, `lfo`, `arp`, `mod-matrix`, `macros`,
  `wavetable`, `chip`, `granular`, `physical`, `sampler`, `unison`, `sub`,
  `fm`, `fx-rack`, ...),
- **FX units** actually present (reverb, delay, chorus, tape, vinyl, drive,
  compressor, EQ, ...) with the parameter ids that belong to each,
- **semantic roles** (`cutoff`, `attack`, `mix`, `width`, `sub`, ...) shared by
  every instrument,
- the **styles** that fit it.

That one vocabulary drives everything:

- the forge picks styles from capabilities instead of a hard-coded engine list;
- `--brief` translates words into trait bias (`warm` lowers brightness,
  `wide` raises width, `evolving` adds motion + space);
- `presetforge/transfer.py` maps a preset to another instrument by matching
  role + FX unit, and carries cutoff as log-Hz and envelope times as
  log-seconds, so a 40/100 Overlay 80 cutoff lands around 475 Hz on Perry
  Synth instead of being copied as a meaningless number;
- `catalog-prompt.txt` is the same catalog written as a compact prompt block
  for LLM sound designers, so the deterministic and language-driven systems
  describe the fleet the same way.

Kaggle (from the `kaggle/` directory, after the dataset is staged):

```powershell
kaggle kernels push -p preset-forge
kaggle kernels status tap4500/opk-preset-forge
kaggle kernels output tap4500/opk-preset-forge -p output-forge
```

Kernel environment knobs: `FORGE_COUNT`, `FORGE_SEED`, `FORGE_BUCKETS`,
`FORGE_ENGINES`.

## Output

`<engine>-bank.json`:

```json
{
  "schemaVersion": 1,
  "format": "opk.preset.bank",
  "engine": "wavechip",
  "seed": 20261214,
  "count": 64,
  "presets": [
    {
      "id": "forge-wavechip-0001",
      "name": "Neon Vector",
      "style": "vector-pad",
      "seed": 123456789,
      "score": 0.61,
      "musicality": 0.78,
      "novelty": 0.24,
      "descriptors": { "brightness": 0.52, "...": 0 },
      "params": { "master_gain": 0.74, "...": 0 }
    }
  ],
  "report": { "archiveCoverage": 0.02, "pairwiseDistance": { "min": 0.11 }, "...": 0 }
}
```

`params` is a complete parameter-id -> value map, valid against the plugin's
`params.json` (the forge validates every preset before banking it). It is the
same param-value JSON shape OSSE presets use, so it can be applied through the
OPK host path or converted to an `.opkpreset` by the adapter.

The companion `<engine>-bank.md` contains the descriptor profile, style
histogram, coverage and the bank table.

## Preference ranking (Recourse SoundLab loop)

The archive guarantees spread; ratings decide which of the spread is better.
`presetforge/preference.py` adopts the Recourse SoundLab pairwise-rating design:
blind A/B choices are aggregated with Elo and Bradley-Terry, and the standings
become parent selection for the next generation.

```powershell
python rank.py --bank out/wavechip-bank.json --ratings ratings.json --top 16
```

`ratings.json` is `[{"a": "<preset id>", "b": "<preset id>", "choice": "A"|"B"|"tie"}]`.
Any rater can produce it: a human session, an LLM judge, or a rendered-audio
benchmark.

## Audit

`AUDIT.md` records the verification evidence, findings and open integration items
for this package.

## Tests

```powershell
python -m unittest discover -s tests -v
```
