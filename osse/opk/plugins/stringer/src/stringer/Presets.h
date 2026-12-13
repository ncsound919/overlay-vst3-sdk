#pragma once

// ---------------------------------------------------------------------------
// Stringer factory preset bank (ported from stringer/src/Presets.h).
//
// A preset is a *complete* patch: loading one first restores every parameter
// to its ParamInfo default, then applies the values below. That means a preset
// can never inherit a stale value from the previous patch, so
// "load preset, save state, load state" round-trips exactly.
//
// The preset *selection* is not a parameter: it is a host program plus two
// fields in the state payload, so the parameter surface stays exactly the 35
// documented controls.
//
// Parameter ids are the lowercase OPK ids from params.json.
// ---------------------------------------------------------------------------

#include <cstddef>

namespace stringer::presets
{

struct PresetEntry
{
    const char* id;
    float value;
};

struct FactoryPreset
{
    const char* name;
    const PresetEntry* entries;
    int count;
};

namespace detail
{
    // Acoustic fingerstyle: the reference instrument, soft contact, neck
    // capture, a little sympathetic ring.
    inline const PresetEntry acousticFingerstyle[] = {
        { "instrument",        0.0f },
        { "quality",           1.0f },
        { "stringgauge",       1.0f },
        { "stringmode",        0.0f },
        { "tuning",            0.0f },
        { "capo",              0.0f },
        { "decay",             0.58f },
        { "brightness",        0.50f },
        { "inharmonicity",     0.30f },
        { "detune",            0.35f },
        { "bodyresonance",     0.55f },
        { "bodyq",             0.45f },
        { "bodycoupling",      0.55f },
        { "sympathy",          0.35f },
        { "aircavity",         0.50f },
        { "pluckposition",     0.16f },
        { "pluckforce",        0.55f },
        { "pickmaterial",      0.0f },
        { "fretnoise",         0.24f },
        { "humanize",          0.14f },
        { "micposition",       2.0f },
        { "micdistance",       0.35f },
        { "articulation",      0.0f },
        { "outputlevel",       0.0f },
        { "velocitycurve",     0.50f },
    };

    // Acoustic strum: brighter pick, wider capture, more humanisation and a
    // stronger bridge/sympathetic path - the things a strummed part needs.
    inline const PresetEntry acousticStrum[] = {
        { "instrument",        0.0f },
        { "quality",           1.0f },
        { "stringgauge",       1.0f },
        { "stringmode",        0.0f },
        { "tuning",            0.0f },
        { "decay",             0.55f },
        { "brightness",        0.64f },
        { "inharmonicity",     0.30f },
        { "detune",            0.40f },
        { "bodyresonance",     0.55f },
        { "bodyq",             0.40f },
        { "bodycoupling",      0.62f },
        { "sympathy",          0.48f },
        { "aircavity",         0.50f },
        { "pluckposition",     0.10f },
        { "pluckforce",        0.78f },
        { "pickmaterial",      2.0f },
        { "fretnoise",         0.30f },
        { "humanize",          0.26f },
        { "micposition",       3.0f },
        { "micdistance",       0.40f },
        { "articulation",      0.0f },
        { "outputlevel",      -1.0f },
        { "velocitycurve",     0.50f },
    };

    // 12-string: octave courses on E/A/D/G, unison on B/E.
    inline const PresetEntry twelveString[] = {
        { "instrument",        0.0f },
        { "quality",           1.0f },
        { "stringgauge",       1.0f },
        { "stringmode",        1.0f },
        { "tuning",            0.0f },
        { "capo",              0.0f },
        { "decay",             0.60f },
        { "brightness",        0.60f },
        { "inharmonicity",     0.30f },
        { "detune",            0.40f },
        { "bodyresonance",     0.55f },
        { "bodyq",             0.45f },
        { "bodycoupling",      0.55f },
        { "sympathy",          0.50f },
        { "aircavity",         0.50f },
        { "pluckposition",     0.12f },
        { "pluckforce",        0.66f },
        { "pickmaterial",      2.0f },
        { "fretnoise",         0.26f },
        { "humanize",          0.18f },
        { "micposition",       3.0f },
        { "micdistance",       0.38f },
        { "articulation",      0.0f },
        { "outputlevel",      -1.5f },
        { "velocitycurve",     0.50f },
    };

    // Nylon-ish: the engine is a steel-string waveguide, so this cannot be a
    // true nylon model. It is the closest honest setting: light set, low
    // stiffness, dark/round loop, finger contact, softer body.
    inline const PresetEntry nylonish[] = {
        { "instrument",        0.0f },
        { "quality",           1.0f },
        { "stringgauge",       0.0f },
        { "stringmode",        0.0f },
        { "tuning",            0.0f },
        { "capo",              0.0f },
        { "decay",             0.48f },
        { "brightness",        0.34f },
        { "inharmonicity",     0.10f },
        { "detune",            0.25f },
        { "bodyresonance",     0.46f },
        { "bodyq",             0.50f },
        { "bodycoupling",      0.44f },
        { "sympathy",          0.26f },
        { "aircavity",         0.56f },
        { "pluckposition",     0.20f },
        { "pluckforce",        0.50f },
        { "pickmaterial",      0.0f },
        { "fretnoise",         0.14f },
        { "humanize",          0.10f },
        { "micposition",       2.0f },
        { "micdistance",       0.30f },
        { "articulation",      0.0f },
        { "outputlevel",       0.0f },
        { "velocitycurve",     0.45f },
    };

    // Electric clean: neck pickup, coil and cable almost unloaded, tone open.
    inline const PresetEntry electricClean[] = {
        { "instrument",        1.0f },
        { "quality",           1.0f },
        { "stringgauge",       1.0f },
        { "stringmode",        0.0f },
        { "tuning",            0.0f },
        { "decay",             0.60f },
        { "brightness",        0.55f },
        { "inharmonicity",     0.30f },
        { "detune",            0.35f },
        { "selector",          4.0f },
        { "pickupheight",      0.50f },
        { "pickupinductance",  0.45f },
        { "cablecapacitance",  0.35f },
        { "volume",            0.78f },
        { "tone",              0.76f },
        { "tonecap",           2.0f },
        { "pluckposition",     0.14f },
        { "pluckforce",        0.62f },
        { "pickmaterial",      2.0f },
        { "fretnoise",         0.20f },
        { "humanize",          0.10f },
        { "outputlevel",      -2.0f },
        { "velocitycurve",     0.50f },
    };

    // Electric crunch: bridge pickup, hotter coil, output trim driving the
    // modelled valve/transformer stage rather than a separate "drive" knob.
    inline const PresetEntry electricCrunch[] = {
        { "instrument",        1.0f },
        { "quality",           1.0f },
        { "stringgauge",       1.0f },
        { "stringmode",        0.0f },
        { "tuning",            0.0f },
        { "decay",             0.56f },
        { "brightness",        0.66f },
        { "inharmonicity",     0.30f },
        { "detune",            0.35f },
        { "selector",          0.0f },
        { "pickupheight",      0.68f },
        { "pickupinductance",  0.62f },
        { "cablecapacitance",  0.30f },
        { "volume",            0.92f },
        { "tone",              0.60f },
        { "tonecap",           2.0f },
        { "pluckposition",     0.12f },
        { "pluckforce",        0.74f },
        { "pickmaterial",      2.0f },
        { "fretnoise",         0.22f },
        { "humanize",          0.08f },
        { "outputlevel",       0.0f },
        { "velocitycurve",     0.50f },
    };

    // Bass: 4-string, fingerstyle, neck-ish split coil, low action.
    inline const PresetEntry bass[] = {
        { "instrument",        2.0f },
        { "quality",           1.0f },
        { "stringgauge",       1.0f },
        { "stringmode",        0.0f },
        { "tuning",            0.0f },
        { "capo",              0.0f },
        { "decay",             0.55f },
        { "brightness",        0.44f },
        { "inharmonicity",     0.30f },
        { "detune",            0.30f },
        { "selector",          2.0f },
        { "pickupheight",      0.55f },
        { "pickupinductance",  0.60f },
        { "cablecapacitance",  0.35f },
        { "volume",            0.86f },
        { "tone",              0.62f },
        { "tonecap",           2.0f },
        { "pluckposition",     0.18f },
        { "pluckforce",        0.62f },
        { "pickmaterial",      0.0f },
        { "fretnoise",         0.14f },
        { "humanize",          0.08f },
        { "outputlevel",       0.0f },
        { "velocitycurve",     0.50f },
    };

    inline const FactoryPreset kFactory[] = {
        { "Acoustic Fingerstyle", acousticFingerstyle,
          (int) (sizeof (acousticFingerstyle) / sizeof (PresetEntry)) },
        { "Acoustic Strum",       acousticStrum,
          (int) (sizeof (acousticStrum) / sizeof (PresetEntry)) },
        { "12-String",            twelveString,
          (int) (sizeof (twelveString) / sizeof (PresetEntry)) },
        { "Nylon-ish",            nylonish,
          (int) (sizeof (nylonish) / sizeof (PresetEntry)) },
        { "Electric Clean",       electricClean,
          (int) (sizeof (electricClean) / sizeof (PresetEntry)) },
        { "Electric Crunch",      electricCrunch,
          (int) (sizeof (electricCrunch) / sizeof (PresetEntry)) },
        { "Bass",                 bass,
          (int) (sizeof (bass) / sizeof (PresetEntry)) },
    };
} // namespace detail

inline int factoryPresetCount() noexcept
{
    return (int) (sizeof (detail::kFactory) / sizeof (FactoryPreset));
}

inline const FactoryPreset& factoryPreset (int index) noexcept
{
    const int n = factoryPresetCount();
    const int i = index < 0 ? 0 : (index >= n ? n - 1 : index);
    return detail::kFactory[(std::size_t) i];
}

} // namespace stringer::presets
