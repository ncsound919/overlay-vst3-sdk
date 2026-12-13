#include <cassert>
#include <cmath>
#include <iostream>

#include "synth_foundation/ParamMeta.h"
#include "synth_foundation/SmoothedValue.h"
#include "synth_foundation/ModMatrix.h"
#include "synth_foundation/MacroMapper.h"
#include "synth_foundation/StateMigration.h"
#include "synth_foundation/MidiUtils.h"
#include "synth_foundation/AdsrEnvelope.h"
#include "synth_foundation/Lfo.h"
#include "synth_foundation/Glide.h"
#include "synth_foundation/VoiceAllocator.h"

using namespace synth_foundation;

static bool near(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

int main() {
    // ParamMeta
    ParamMeta m{"gain", "Gain", "dB", ParamKind::Continuous, -24.f, 12.f, 0.f, 1.f, 20.f, true, true};
    assert(near(clampToMeta(m, 100.f), 12.f));
    assert(near(normalizeMeta(m, 0.f), 24.f / 36.f));

    // SmoothedValue
    SmoothedValue sv;
    sv.setSampleRate(48000.0);
    sv.setSmoothTimeMs(10.0f);
    sv.setImmediate(0.0f);
    sv.setTarget(1.0f);
    float last = 0.0f;
    for (int i = 0; i < 1000; ++i) last = sv.next();
    assert(last > 0.9f);
    assert(last <= 1.0001f);

    // ModMatrix
    ModMatrix<8> mm;
    mm.slots[0] = {0, 0, 0.5f, true, false, ModCurve::Linear};
    mm.slots[1] = {1, 1, -1.0f, true, true, ModCurve::Linear};
    const float src[] = {1.0f, 0.5f};
    float dest[2] = {9.f, 9.f};
    mm.process(src, 2, dest, 2);
    assert(near(dest[0], 0.5f));
    assert(near(dest[1], -0.5f));

    // MacroMapper
    MacroMapper<4> macro;
    macro.targets[0] = {0, 100.f, 200.f, 1.0f, true};
    float md[1] = {0.f};
    macro.apply(0.5f, md, 1);
    assert(near(md[0], 150.f));

    // StateMigration
    int version = 1;
    struct Payload { int touched = 0; } p;
    MigrationStep steps[] = {
        {1, 2, [](void* payload) { static_cast<Payload*>(payload)->touched += 1; return true; }},
        {2, 3, [](void* payload) { static_cast<Payload*>(payload)->touched += 10; return true; }},
    };
    bool ok = migrateState(version, 3, steps, 2, &p);
    assert(ok);
    assert(version == 3);
    assert(p.touched == 11);

    // MidiUtils
    assert(near(midiNoteToHz(69.0f), 440.0f));
    assert(near(midiNoteToHz(60.0f), 261.62556f, 0.01f));
    assert(near(hzToMidiNote(440.0f), 69.0f));
    assert(near(centsToRatio(1200.0f), 2.0f));
    assert(near(semitonesToRatio(12.0f), 2.0f));
    assert(near(dbToGain(0.0f), 1.0f));
    assert(near(gainToDb(1.0f), 0.0f));
    assert(near(velocityToFloat(127), 1.0f));
    assert(near(cc7ToFloat(127), 1.0f));
    assert(clampMidiNote(200) == 127);

    // AdsrEnvelope
    AdsrEnvelope env;
    env.setSampleRate(48000.0);
    env.setParameters(0.01f, 0.05f, 0.6f, 0.05f);
    env.noteOn();
    float envMax = 0.0f;
    for (int i = 0; i < 4800; ++i) envMax = std::max(envMax, env.next());
    assert(envMax >= 0.99f);
    for (int i = 0; i < 48000; ++i) env.next();
    assert(env.getStage() == AdsrEnvelope::Stage::Sustain);
    assert(near(env.getLevel(), 0.6f, 0.02f));
    env.noteOff();
    for (int i = 0; i < 48000; ++i) env.next();
    assert(env.getStage() == AdsrEnvelope::Stage::Idle);

    // Lfo
    Lfo lfo;
    lfo.setSampleRate(48000.0);
    lfo.setRateHz(10.0f);
    lfo.setShape(Lfo::Shape::Sine);
    float lmin = 1.0f, lmax = -1.0f;
    for (int i = 0; i < 48000; ++i) { float v = lfo.next(); lmin = std::min(lmin, v); lmax = std::max(lmax, v); }
    assert(lmin <= -0.99f && lmax >= 0.99f);

    // Glide
    Glide g;
    g.setSampleRate(48000.0);
    g.setGlideTime(0.05f);
    g.setImmediate(0.0f);
    g.setTarget(1.0f);
    float gv = 0.0f;
    for (int i = 0; i < 4800; ++i) gv = g.next();
    assert(gv > 0.5f && gv < 1.01f);

    // VoiceAllocator
    VoiceAllocator<4> va;
    va.reset();
    va.setVoiceCount(4);
    int v0 = va.noteOn(60, 100);
    int v1 = va.noteOn(64, 100);
    int v2 = va.noteOn(67, 100);
    int v3 = va.noteOn(72, 100);
    assert(v0 >= 0 && v1 >= 0 && v2 >= 0 && v3 >= 0);
    int v4 = va.noteOn(74, 100); // steal
    assert(v4 >= 0);
    assert(va.activeCount() == 4);
    va.noteOff(74);
    assert(va.activeCount() == 3);

    std::cout << "synth_foundation_tests: ok\n";
    return 0;
}
