#include "ChordProgression.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "Rng.h"

namespace romp {
namespace {
constexpr int kPcCount = 12;
constexpr double kPi = 3.14159265358979323846;

int normalizePc(int pc) {
    return ((pc % kPcCount) + kPcCount) % kPcCount;
}

int clampMidi(int n) {
    return std::clamp(n, 0, 127);
}

const char* kNoteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

std::string lowerCase(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

struct DetectedTemplate {
    const char* suffix;
    const char* quality;
    std::vector<int> intervals;
    int priority;
};

const std::vector<DetectedTemplate>& detectionTemplates() {
    static const std::vector<DetectedTemplate> t = {
        {"", "Maj", {0, 4, 7}, 0},
        {"m", "Min", {0, 3, 7}, 0},
        {"maj7", "Maj7", {0, 4, 7, 11}, 0},
        {"m7", "Min7", {0, 3, 7, 10}, 0},
        {"7", "7", {0, 4, 7, 10}, 0},
        {"6", "6", {0, 4, 7, 9}, 1},
        {"m6", "Min6", {0, 3, 7, 9}, 1},
        {"dim", "Dim", {0, 3, 6}, 2},
        {"aug", "Aug", {0, 4, 8}, 2},
        {"sus2", "Sus2", {0, 2, 7}, 1},
        {"sus4", "Sus4", {0, 5, 7}, 1},
        {"m7b5", "Min7b5", {0, 3, 6, 10}, 1},
        {"dim7", "Dim7", {0, 3, 6, 9}, 1},
        {"7sus4", "7Sus4", {0, 5, 7, 10}, 2},
        {"9", "9", {0, 2, 4, 7, 10}, 1},
        {"m9", "Min9", {0, 2, 3, 7, 10}, 1},
        {"maj9", "Maj9", {0, 2, 4, 7, 11}, 1},
        {"add9", "Add9", {0, 2, 4, 7}, 2},
    };
    return t;
}

int scaleDegreeRoot(int keyRoot, int keyScale, int degree) {
    static const int major[7] = {0, 2, 4, 5, 7, 9, 11};
    static const int minor[7] = {0, 2, 3, 5, 7, 8, 10};
    const int* s = keyScale == 1 ? minor : major;
    return normalizePc(keyRoot + s[((degree % 7) + 7) % 7]);
}

int defaultQualityForDegree(int keyScale, int degree, bool preferSevenths) {
    const int d = ((degree % 7) + 7) % 7;
    if (keyScale == 1) { // natural minor
        static const int base[7] = {1, 16, 0, 1, 1, 0, 0}; // m, m7b5, maj, m, m, maj, maj
        static const int ext[7] = {4, 16, 3, 4, 4, 3, 2};  // m7,m7b5,maj7,m7,m7,maj7,7
        return preferSevenths ? ext[d] : base[d];
    }
    static const int base[7] = {0, 1, 1, 0, 0, 1, 16}; // maj,m,m,maj,maj,m,dim-ish(m7b5)
    static const int ext[7] = {3, 4, 4, 3, 2, 4, 16};  // maj7,m7,m7,maj7,7,m7,m7b5
    return preferSevenths ? ext[d] : base[d];
}

bool containsPcFixed(const int* pcs, int count, int pc) {
    for (int i = 0; i < count; ++i) {
        if (pcs[i] == normalizePc(pc)) return true;
    }
    return false;
}

void appendJsonEscaped(std::string& out, const char* text) {
    if (text == nullptr) return;
    for (const char* p = text; *p != '\0'; ++p) {
        const char c = *p;
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            out += ' ';
        } else {
            out += c;
        }
    }
}
} // namespace

void warmUpChordTables() {
    (void)chordQualities();
    (void)chordStyles();
    (void)detectionTemplates();
}

static double voiceLeadingDistance(const std::vector<int>& a, const std::vector<int>& b) {
    if (a.empty() || b.empty()) return 0.0;
    double dist = 0.0;
    for (int x : a) {
        int best = 1000;
        for (int y : b) best = std::min(best, std::abs(x - y));
        dist += best;
    }
    return dist / static_cast<double>(a.size());
}

static std::vector<int> optimizeVoicing(const std::vector<int>& prev, std::vector<int> cand) {
    if (prev.empty() || cand.empty()) return cand;
    auto best = cand;
    double bestD = voiceLeadingDistance(prev, cand);
    for (int shift = -12; shift <= 12; shift += 12) {
        std::vector<int> trial;
        trial.reserve(cand.size());
        bool ok = true;
        for (int n : cand) {
            int v = n + shift;
            if (v < 24 || v > 96) {
                ok = false;
                break;
            }
            trial.push_back(v);
        }
        if (!ok) continue;
        std::sort(trial.begin(), trial.end());
        double d = voiceLeadingDistance(prev, trial);
        if (d < bestD) {
            bestD = d;
            best = trial;
        }
    }
    if (best.size() >= 4) {
        auto trial = best;
        trial.back() -= 12;
        std::sort(trial.begin(), trial.end());
        if (trial.front() >= 24) {
            double d = voiceLeadingDistance(prev, trial);
            if (d + 0.5 < bestD) best = trial;
        }
    }
    return best;
}

const std::vector<ChordQuality>& chordQualities() {
    static const std::vector<ChordQuality> q = {
        {"maj", "Maj", {0, 4, 7}},
        {"min", "Min", {0, 3, 7}},
        {"7", "7", {0, 4, 7, 10}},
        {"maj7", "Maj7", {0, 4, 7, 11}},
        {"m7", "Min7", {0, 3, 7, 10}},
        {"dim", "Dim", {0, 3, 6}},
        {"aug", "Aug", {0, 4, 8}},
        {"sus4", "Sus4", {0, 5, 7}},
        {"sus2", "Sus2", {0, 2, 7}},
        {"9", "9", {0, 4, 7, 10, 14}},
        {"m9", "Min9", {0, 3, 7, 10, 14}},
        {"maj9", "Maj9", {0, 4, 7, 11, 14}},
        {"6", "6", {0, 4, 7, 9}},
        {"m6", "Min6", {0, 3, 7, 9}},
        {"add9", "Add9", {0, 4, 7, 14}},
        {"7sus4", "7Sus4", {0, 5, 7, 10}},
        {"m7b5", "Min7b5", {0, 3, 6, 10}},
        {"dim7", "Dim7", {0, 3, 6, 9}},
    };
    return q;
}

int chordQualityIndex(const std::string& id) {
    const auto& qs = chordQualities();
    for (int i = 0; i < static_cast<int>(qs.size()); ++i) {
        if (id == qs[static_cast<std::size_t>(i)].id) return i;
    }
    return 0;
}

std::string chordQualityId(int index) {
    const auto& qs = chordQualities();
    if (index < 0 || index >= static_cast<int>(qs.size())) return qs[0].id;
    return qs[static_cast<std::size_t>(index)].id;
}

const std::vector<ChordStyle>& chordStyles() {
    static const std::vector<ChordStyle> styles = {
        {"soul", "Soul", "Soul", "laid-back", "Classic soul session",
         "Warm triads, gospel-adjacent motion, and heartfelt turnarounds.",
         {0, 3, 4, 5, 1, 2, 6}, {0, 4, 0, 3, 2, 4, 16}, true, false,
         0.18f, 8.0f, 0.12f, 18, 96, "keys"},
        {"gospel", "Gospel", "Gospel", "uplifting", "Church uplift session",
         "Shout chords, passing dominants, and lifted cadences.",
         {0, 3, 4, 5, 1, 6, 2}, {3, 4, 4, 3, 2, 4, 16}, true, true,
         0.12f, 6.0f, 0.16f, 22, 102, "keys"},
        {"rnb", "R&B", "R&B", "smooth", "Modern R&B session",
         "Silky extensions, smooth voice-leading, and intimate pocket.",
         {0, 5, 3, 4, 1, 2, 6}, {3, 4, 4, 3, 2, 4, 16}, true, true,
         0.20f, 10.0f, 0.14f, 20, 92, "keys"},
        {"neo-soul", "Neo Soul", "Neo Soul", "behind-the-beat", "Neo-soul session",
         "Dense harmony, drunk feel, and lush chord color.",
         {0, 3, 5, 1, 4, 2, 6}, {11, 4, 10, 3, 9, 4, 16}, true, true,
         0.32f, 14.0f, 0.18f, 28, 88, "keys"},
        {"hip-hop", "Hip-Hop", "Hip-Hop", "head-nod", "Hip-hop sample session",
         "Simple but emotive loops, minor modes, and punchy changes.",
         {0, 5, 3, 6, 4, 2, 1}, {1, 4, 0, 1, 1, 0, 16}, true, false,
         0.10f, 12.0f, 0.20f, 10, 98, "pads"},
        {"trap", "Trap", "Trap", "dark", "Dark trap session",
         "Minor tension, sparse movement, ominous color.",
         {0, 5, 3, 6, 4, 2, 1}, {4, 16, 3, 4, 4, 3, 2}, true, true,
         0.08f, 6.0f, 0.22f, 6, 104, "keys"},
        {"trap-soul", "Trap Soul", "Trap / R&B", "moody", "Trap-soul session",
         "Moody R&B harmony with trap-space and emotional lift.",
         {0, 5, 3, 6, 4, 2, 1}, {4, 16, 3, 4, 4, 3, 2}, true, true,
         0.16f, 10.0f, 0.18f, 14, 94, "keys"},
        {"lofi", "Lo-Fi", "Lo-Fi / Hip-Hop", "relaxed", "Dusty lo-fi session",
         "Mellow chords with nostalgic color and loose timing.",
         {0, 5, 3, 4, 1, 2, 6}, {3, 4, 4, 3, 2, 4, 16}, true, true,
         0.22f, 16.0f, 0.16f, 24, 84, "keys"},
        {"house", "Deep House", "House", "four-on-floor", "Deep house piano session",
         "Stable grooves with tasteful extensions.",
         {0, 5, 3, 4, 6, 1, 2}, {4, 4, 4, 3, 2, 4, 16}, false, true,
         0.06f, 4.0f, 0.10f, 8, 100, "keys"},
        {"jazz", "Jazz Standard", "Jazz", "swung", "Classic jazz comping",
         "ii-V-I tendencies, sevenths, and smooth cadences.",
         {1, 4, 0, 5, 2, 3, 6}, {3, 4, 4, 3, 2, 4, 16}, true, true,
         0.28f, 8.0f, 0.14f, 16, 92, "keys"},
    };
    return styles;
}

int chordStyleIndex(const std::string& id) {
    const auto& ss = chordStyles();
    for (int i = 0; i < static_cast<int>(ss.size()); ++i) {
        if (id == ss[static_cast<std::size_t>(i)].id) return i;
    }
    return 0;
}

ChordProgression::ChordProgression() {
    const int defaults[kChordSteps][2] = {
        {0, 0}, {9, 1}, {5, 0}, {7, 0}, {0, 0}, {9, 1}, {5, 0}, {7, 2},
    };
    for (int i = 0; i < kChordSteps; ++i) {
        state.steps[static_cast<std::size_t>(i)].root = defaults[i][0];
        state.steps[static_cast<std::size_t>(i)].quality = defaults[i][1];
        state.steps[static_cast<std::size_t>(i)].octave = 3;
        state.steps[static_cast<std::size_t>(i)].inversion = 0;
        state.steps[static_cast<std::size_t>(i)].enabled = true;
    }
    state.length = 8;
    state.enabled = false;
    state.mode = static_cast<int>(ChordMode::off);
    state.inputMode = static_cast<int>(ChordInputMode::off);
    state.currentStep = 0;
    state.rateIndex = 2;
    state.latch = false;
    state.keyRoot = 0;
    state.keyScale = 0;
    state.styleIndex = 0;
    state.genSeed = 1;
    state.remapVelocity = 0;
}

ChordSnapshot ChordProgression::getSnapshot() const {
    const std::lock_guard<std::mutex> guard(lock);
    return state;
}

void ChordProgression::setSnapshot(const ChordSnapshot& s) {
    const std::lock_guard<std::mutex> guard(lock);
    state = s;
    state.length = std::clamp(state.length, 1, kChordSteps);    state.currentStep = std::clamp(state.currentStep, 0, kChordSteps - 1);
    state.mode = std::clamp(state.mode, 0, 2);
    state.inputMode = std::clamp(state.inputMode, 0, 4);
    state.rateIndex = std::clamp(state.rateIndex, 0, 3);
    state.keyRoot = normalizePc(state.keyRoot);
    state.keyScale = std::clamp(state.keyScale, 0, 1);
    state.styleIndex = std::clamp(state.styleIndex, 0, static_cast<int>(chordStyles().size()) - 1);
    state.genSeed = std::max(0, state.genSeed);
    state.remapVelocity = std::clamp(state.remapVelocity, 0, 127);
    state.gate = std::clamp(state.gate, 0.1f, 1.5f);
    state.strumMs = std::clamp(state.strumMs, 0, 120);
    state.humanize = std::clamp(state.humanize, 0.0f, 1.0f);
    state.playMode = std::clamp(state.playMode, 0, 3);
    state.swing = std::clamp(state.swing, 0.0f, 0.6f);
    state.velCurve = std::clamp(state.velCurve, 0, 3);
    state.timingHumanizeMs = std::clamp(state.timingHumanizeMs, 0, 30);
    for (auto& step : state.steps) {
        step.root = normalizePc(step.root);
        step.quality = std::clamp(step.quality, 0, static_cast<int>(chordQualities().size()) - 1);
        step.octave = std::clamp(step.octave, 1, 6);
        step.inversion = std::clamp(step.inversion, 0, 3);
        step.velocity = std::clamp(step.velocity, 1, 127);
        step.probability = std::clamp(step.probability, 0, 100);
    }
}

bool ChordProgression::trySetSnapshot(const ChordSnapshot& s) noexcept {
    std::unique_lock<std::mutex> sl(lock, std::try_to_lock);
    if (!sl.owns_lock()) return false;
    state = s;
    return true;
}

bool ChordProgression::applyControls(const ChordControls& c) noexcept {
    std::unique_lock<std::mutex> sl(lock, std::try_to_lock);
    if (!sl.owns_lock()) return false;

    state.enabled = c.enabled;
    state.mode = std::clamp(c.mode, 0, 2);
    state.inputMode = std::clamp(c.inputMode, 0, 4);
    state.length = std::clamp(c.length, 1, kChordSteps);
    state.rateIndex = std::clamp(c.rateIndex, 0, 3);
    state.latch = c.latch;
    state.keyRoot = normalizePc(c.keyRoot);
    state.keyScale = std::clamp(c.keyScale, 0, 1);
    state.styleIndex = std::clamp(c.styleIndex, 0, static_cast<int>(chordStyles().size()) - 1);
    state.genSeed = std::max(0, c.genSeed);
    state.remapVelocity = std::clamp(c.remapVelocity, 0, 127);
    state.gate = std::clamp(c.gate, 0.1f, 1.5f);
    state.strumMs = std::clamp(c.strumMs, 0, 120);
    state.humanize = std::clamp(c.humanize, 0.0f, 1.0f);
    state.playMode = std::clamp(c.playMode, 0, 3);
    state.bassSplit = c.bassSplit;
    state.swing = std::clamp(c.swing, 0.0f, 0.6f);
    state.velCurve = std::clamp(c.velCurve, 0, 3);
    state.timingHumanizeMs = std::clamp(c.timingHumanizeMs, 0, 30);

    for (int i = 0; i < kChordSteps; ++i) {
        const ChordStepControls& in = c.steps[static_cast<std::size_t>(i)];
        ChordStep& out = state.steps[static_cast<std::size_t>(i)];
        out.root = normalizePc(in.root);
        out.quality = std::clamp(in.quality, 0, static_cast<int>(chordQualities().size()) - 1);
        out.octave = std::clamp(in.octave, 1, 6);
        out.inversion = std::clamp(in.inversion, 0, 3);
        out.enabled = in.enabled;
    }
    return true;
}

void ChordProgression::requestStepTrigger(int index, float velocity, int durationSamples) noexcept {
    oneShotVelocity.store(std::clamp(static_cast<int>(std::lround(velocity * 127.0f)), 1, 127),
                          std::memory_order_relaxed);
    oneShotDuration.store(std::max(1, durationSamples), std::memory_order_relaxed);
    oneShotStep.store(index, std::memory_order_release);
}

void ChordProgression::requestReleaseOneShot() noexcept {
    releaseRequested.store(true, std::memory_order_release);
}

void ChordProgression::processOneShot(opk::EventList& midi, int numSamples) {
    if (releaseRequested.exchange(false, std::memory_order_acquire)) {
        for (int i = 0; i < autoReleaseNotes.count; ++i) {
            midi::addNoteOff(midi, autoReleaseNotes.notes[i], 0);
        }
        autoReleaseNotes.clear();
        autoReleaseSamples = 0;
    }

    const int step = oneShotStep.exchange(-1, std::memory_order_acquire);
    if (step >= 0 && step < kChordSteps) {
        // A new audition releases the previous one first.
        for (int i = 0; i < autoReleaseNotes.count; ++i) {
            midi::addNoteOff(midi, autoReleaseNotes.notes[i], 0);
        }
        autoReleaseNotes.clear();

        ChordStep s;
        bool enabled = false;
        {
            std::unique_lock<std::mutex> sl(lock, std::try_to_lock);
            if (sl.owns_lock()) {
                s = state.steps[static_cast<std::size_t>(step)];
                enabled = s.enabled;
            }
        }
        if (enabled) {
            const NoteList notes = notesForStep(s);
            const int vel = oneShotVelocity.load(std::memory_order_relaxed);
            for (int i = 0; i < notes.count; ++i) midi::addNoteOn(midi, notes.notes[i], vel, 0);
            autoReleaseNotes = notes;
            autoReleaseSamples = oneShotDuration.load(std::memory_order_relaxed);
        }
    }

    if (autoReleaseSamples > 0) {
        autoReleaseSamples -= numSamples;
        if (autoReleaseSamples <= 0) {
            for (int i = 0; i < autoReleaseNotes.count; ++i) {
                midi::addNoteOff(midi, autoReleaseNotes.notes[i], 0);
            }
            autoReleaseNotes.clear();
        }
    }
}

void ChordProgression::setEnabled(bool v) {
    const std::lock_guard<std::mutex> guard(lock);
    state.enabled = v;
}
void ChordProgression::setMode(int mode) {
    const std::lock_guard<std::mutex> guard(lock);
    state.mode = std::clamp(mode, 0, 2);
}
void ChordProgression::setInputMode(int mode) {
    const std::lock_guard<std::mutex> guard(lock);
    state.inputMode = std::clamp(mode, 0, 4);
}
void ChordProgression::setLength(int len) {
    const std::lock_guard<std::mutex> guard(lock);
    state.length = std::clamp(len, 1, kChordSteps);
}
void ChordProgression::setCurrentStep(int step) {
    const std::lock_guard<std::mutex> guard(lock);
    state.currentStep = std::clamp(step, 0, kChordSteps - 1);
}
void ChordProgression::setRateIndex(int idx) {
    const std::lock_guard<std::mutex> guard(lock);
    state.rateIndex = std::clamp(idx, 0, 3);
}
void ChordProgression::setLatch(bool v) {
    const std::lock_guard<std::mutex> guard(lock);
    state.latch = v;
}
void ChordProgression::setKeyRoot(int root) {
    const std::lock_guard<std::mutex> guard(lock);
    state.keyRoot = normalizePc(root);
}
void ChordProgression::setKeyScale(int scale) {
    const std::lock_guard<std::mutex> guard(lock);
    state.keyScale = std::clamp(scale, 0, 1);
}
void ChordProgression::setStyleIndex(int idx) {
    const std::lock_guard<std::mutex> guard(lock);
    state.styleIndex = std::clamp(idx, 0, static_cast<int>(chordStyles().size()) - 1);
}
void ChordProgression::setGenSeed(int seed) {
    const std::lock_guard<std::mutex> guard(lock);
    state.genSeed = std::max(0, seed);
}
void ChordProgression::setRemapVelocity(int v) {
    const std::lock_guard<std::mutex> guard(lock);
    state.remapVelocity = std::clamp(v, 0, 127);
}
void ChordProgression::setArticulation(float gate, int strumMs, float humanize, int playMode,
                                       bool bassSplit, float swing, int velCurve,
                                       int timingHumanizeMs) {
    const std::lock_guard<std::mutex> guard(lock);
    state.gate = std::clamp(gate, 0.1f, 1.5f);
    state.strumMs = std::clamp(strumMs, 0, 120);
    state.humanize = std::clamp(humanize, 0.0f, 1.0f);
    state.playMode = std::clamp(playMode, 0, 3);
    state.bassSplit = bassSplit;
    state.swing = std::clamp(swing, 0.0f, 0.6f);
    state.velCurve = std::clamp(velCurve, 0, 3);
    state.timingHumanizeMs = std::clamp(timingHumanizeMs, 0, 30);
}

void ChordProgression::setStep(int index, const ChordStep& step) {
    if (index < 0 || index >= kChordSteps) return;
    const std::lock_guard<std::mutex> guard(lock);
    auto s = step;
    s.root = normalizePc(s.root);
    s.quality = std::clamp(s.quality, 0, static_cast<int>(chordQualities().size()) - 1);
    s.octave = std::clamp(s.octave, 1, 6);
    s.inversion = std::clamp(s.inversion, 0, 3);
    s.velocity = std::clamp(s.velocity, 1, 127);
    s.probability = std::clamp(s.probability, 0, 100);
    state.steps[static_cast<std::size_t>(index)] = s;
}

void ChordProgression::pushEvent(const ChordMidiEvent& e) {
    const int w = queueWrite.load(std::memory_order_relaxed);
    const int next = (w + 1) % kQueueSize;
    if (next == queueRead.load(std::memory_order_acquire)) return;
    queue[static_cast<std::size_t>(w)] = e;
    queueWrite.store(next, std::memory_order_release);
}

void ChordProgression::triggerNotes(const NoteList& notes, float velocity, bool noteOn,
                                    int sampleOffset) {
    const int vel = std::clamp(static_cast<int>(std::lround(velocity * 127.0f)), 1, 127);
    for (int i = 0; i < notes.count; ++i) {
        ChordMidiEvent e;
        e.sampleOffset = std::max(0, sampleOffset);
        e.note = clampMidi(notes.notes[i]);
        e.velocity = vel;
        e.noteOn = noteOn;
        pushEvent(e);
    }
}

void ChordProgression::triggerStep(int index, float velocity, bool noteOn) {
    if (index < 0 || index >= kChordSteps) return;
    ChordStep step;
    {
        const std::lock_guard<std::mutex> guard(lock);
        step = state.steps[static_cast<std::size_t>(index)];
    }
    if (!step.enabled) return;
    const auto notes = notesForStep(step);
    triggerNotes(notes, velocity, noteOn);
    if (noteOn) {
        const std::lock_guard<std::mutex> guard(lock);
        state.currentStep = index;
    }
}

void ChordProgression::drainTriggerEvents(opk::EventList& out, int numSamples) {
    while (true) {
        const int r = queueRead.load(std::memory_order_relaxed);
        if (r == queueWrite.load(std::memory_order_acquire)) break;
        const auto& e = queue[static_cast<std::size_t>(r)];
        const int pos = std::clamp(e.sampleOffset, 0, std::max(0, numSamples - 1));
        if (e.noteOn) {
            midi::addNoteOn(out, e.note, e.velocity, pos);
        } else {
            midi::addNoteOff(out, e.note, pos);
        }
        queueRead.store((r + 1) % kQueueSize, std::memory_order_release);
    }
}

NoteList ChordProgression::notesForStep(const ChordStep& step, int transposeSemitones) {
    const auto& qs = chordQualities();
    const int qi = std::clamp(step.quality, 0, static_cast<int>(qs.size()) - 1);
    const auto& intervals = qs[static_cast<std::size_t>(qi)].intervals;

    NoteList notes;
    const int base = std::clamp((step.octave + 1) * 12 + step.root + transposeSemitones, 12, 108);
    for (int iv : intervals) notes.add(clampMidi(base + iv));

    const int inv = std::clamp(step.inversion, 0, std::max(0, notes.count - 1));
    for (int i = 0; i < inv && i < notes.count; ++i) notes.notes[i] = clampMidi(notes.notes[i] + 12);

    notes.sortUnique();
    return notes;
}

void ChordProgression::processSequencer(opk::EventList& midi, int numSamples, double sampleRate,
                                        const opk::Transport& transport) {
    ChordSnapshot snap;
    {
        std::unique_lock<std::mutex> sl(lock, std::try_to_lock);
        if (!sl.owns_lock()) return;
        snap = state;
    }

    auto releaseSeqNotes = [this, &midi] {
        for (int i = 0; i < seqActiveCount; ++i) midi::addNoteOff(midi, seqActiveNotes[static_cast<std::size_t>(i)], 0);
        seqActiveCount = 0;
    };

    if (!snap.enabled || snap.mode != static_cast<int>(ChordMode::sequence)) {
        if (seqActiveCount > 0) releaseSeqNotes();
        seqWasPlaying = false;
        seqLastStep = -1;
        seqPhasePpq = -1.0;
        return;
    }

    double ppq = -1.0;
    bool playing = false;
    double bpm = 120.0;
    if (transport.ppqPosition >= 0.0) ppq = transport.ppqPosition;
    if (transport.bpm > 0.0) bpm = transport.bpm;
    playing = transport.playing;

    if (!playing || ppq < 0.0) {
        const double beatsPerSample = (bpm / 60.0) / std::max(1.0, sampleRate);
        if (seqPhasePpq < 0.0) seqPhasePpq = 0.0;
        ppq = seqPhasePpq;
        seqPhasePpq += beatsPerSample * numSamples;
        playing = true;
    }

    const double stepBeats[4] = {1.0, 0.5, 0.25, 0.125};
    const double stepLen = stepBeats[std::clamp(snap.rateIndex, 0, 3)];
    const int len = std::clamp(snap.length, 1, kChordSteps);
    const int stepIndex = (static_cast<int>(std::floor(ppq / stepLen))) % len;
    const int safeStep = (stepIndex + len) % len;

    if (!playing) {
        if (seqActiveCount > 0) releaseSeqNotes();
        seqWasPlaying = false;
        seqLastStep = -1;
        return;
    }

    if (safeStep != seqLastStep || !seqWasPlaying) {
        releaseSeqNotes();

        const auto& step = snap.steps[static_cast<std::size_t>(safeStep)];
        const int probHash = std::abs((snap.genSeed * 131 + safeStep * 17 +
                                       static_cast<int>(std::floor(ppq / std::max(0.001, stepLen)))) %
                                      100);
        const bool allowStep = step.enabled && (step.probability >= 100 || probHash < step.probability);
        if (allowStep) {
            const NoteList chord = notesForStep(step);
            const auto& styles = chordStyles();
            const auto& st = styles[static_cast<std::size_t>(
                std::clamp(snap.styleIndex, 0, static_cast<int>(styles.size()) - 1))];
            const int baseVel = std::clamp(
                static_cast<int>((step.velocity > 0 ? step.velocity : st.velAccent) *
                                 (step.accent ? 1.08f : 1.0f)),
                1, 127);
            const int effectiveStrumMs = snap.strumMs > 0 ? snap.strumMs : st.strumMs;
            const int strumSamples =
                std::clamp(static_cast<int>(sampleRate * (effectiveStrumMs / 1000.0)), 0,
                           std::max(0, numSamples - 1));
            const double stepSamplesD = sampleRate * (60.0 / std::max(1.0, bpm)) * stepLen;
            const int gateSamples =
                std::clamp(static_cast<int>(stepSamplesD * static_cast<double>(snap.gate)), 1,
                           std::max(1, numSamples - 1));
            const int swingSamples =
                (safeStep % 2 == 1)
                    ? std::clamp(static_cast<int>(stepSamplesD * snap.swing * 0.33f), 0, numSamples / 2)
                    : 0;
            const int humanizeSamples = std::clamp(
                static_cast<int>(sampleRate * (snap.timingHumanizeMs / 1000.0)), 0, numSamples / 4);

            std::array<int, NoteList::kCapacity> order{};
            const int orderCount = chord.count;
            for (int i = 0; i < orderCount; ++i) order[static_cast<std::size_t>(i)] = i;
            if (snap.playMode == 3) { // arp-down
                for (int i = 0; i < orderCount / 2; ++i) std::swap(order[static_cast<std::size_t>(i)], order[static_cast<std::size_t>(orderCount - 1 - i)]);
            }
            const bool arp = (snap.playMode == 2 || snap.playMode == 3);
            const int spread = arp
                                   ? std::clamp(std::min(gateSamples - 1, static_cast<int>(stepSamplesD * 0.6)), 0, std::max(0, numSamples - 1))
                                   : strumSamples;

            for (int oi = 0; oi < orderCount; ++oi) {
                const int ni = order[static_cast<std::size_t>(oi)];
                int n = chord.notes[ni];
                float curve = 1.0f;
                if (snap.velCurve == 1) curve = 1.0f - 0.12f * static_cast<float>(oi) / static_cast<float>(std::max(1, orderCount - 1));
                else if (snap.velCurve == 2) curve = 0.88f + 0.12f * static_cast<float>(oi) / static_cast<float>(std::max(1, orderCount - 1));
                else if (snap.velCurve == 3) curve = (oi == 0 || oi == orderCount - 1) ? 1.08f : 0.94f;
                int vel = static_cast<int>(std::lround(baseVel * curve + (ni == 0 ? 6 : 0) - ni * 1.5f));
                const float hum = std::max(snap.humanize, st.humanizeVel);
                const int h = static_cast<int>(std::lround(
                    hum * 12.0f * std::sin((safeStep + 1) * 1.7 + static_cast<double>(ni) * 2.3)));
                vel = std::clamp(vel + h, 1, 127);
                int off = (spread > 0 && orderCount > 1)
                              ? std::clamp(static_cast<int>((oi * spread) / std::max(1, orderCount - 1)), 0, std::max(0, numSamples - 1))
                              : 0;
                if (humanizeSamples > 0) {
                    off += std::clamp(static_cast<int>(humanizeSamples * 0.5f *
                                                      std::sin((safeStep + 3) * 2.1 + static_cast<double>(oi))),
                                      -humanizeSamples, humanizeSamples);
                }
                off = std::clamp(off + swingSamples, 0, std::max(0, numSamples - 1));
                if (snap.bassSplit && ni == 0) {
                    const int bass = std::clamp(n - 12, 0, 127);
                    midi::addNoteOn(midi, bass, std::clamp(vel + 6, 1, 127), 0);
                    const int bassOff = std::clamp(gateSamples, 1, std::max(1, numSamples - 1));
                    if (bassOff < numSamples - 1) midi::addNoteOff(midi, bass, bassOff);
                    if (seqActiveCount < NoteList::kCapacity) seqActiveNotes[static_cast<std::size_t>(seqActiveCount++)] = bass;
                    off = std::max(off, std::min(numSamples - 1, 12)); // slight delay for chord above bass
                }
                midi::addNoteOn(midi, n, vel, off);
                int noteOffPos = std::min(numSamples - 1, off + gateSamples);
                noteOffPos = std::max(noteOffPos, std::min(off + 1, numSamples - 1));
                if (noteOffPos < numSamples - 1) midi::addNoteOff(midi, n, noteOffPos);
            }

            // Track the notes the sequencer started so the next step releases them.
            const NoteList recheck = notesForStep(step);
            for (int i = 0; i < recheck.count && seqActiveCount < NoteList::kCapacity; ++i) {
                seqActiveNotes[static_cast<std::size_t>(seqActiveCount++)] = recheck.notes[i];
            }
        }

        seqLastStep = safeStep;
        seqWasPlaying = true;

        std::unique_lock<std::mutex> sl(lock, std::try_to_lock);
        if (sl.owns_lock()) state.currentStep = safeStep;
    }
}

void ChordProgression::releaseRemapNotes(opk::EventList& out, int sampleOffset) {
    for (int i = 0; i < remapActiveCount; ++i) {
        midi::addNoteOff(out, remapActiveNotes[static_cast<std::size_t>(i)], std::max(0, sampleOffset));
    }
    remapActiveCount = 0;
    remapSourceNote = -1;
}

NoteList ChordProgression::mapNoteToChord(int midiNote, const ChordSnapshot& snap) const {
    NoteList result;
    const int mode = snap.inputMode;
    const int len = std::clamp(snap.length, 1, kChordSteps);

    if (mode == static_cast<int>(ChordInputMode::noteMap)) {
        // Map C2 (36) upward to steps, wrapping by length.
        const int idx = ((midiNote - 36) % len + len) % len;
        const auto& step = snap.steps[static_cast<std::size_t>(idx)];
        if (!step.enabled) return result;
        return notesForStep(step);
    }
    if (mode == static_cast<int>(ChordInputMode::rootTranspose)) {
        // Transpose current step chord so its root matches incoming note's pitch class.
        const int cur = std::clamp(snap.currentStep, 0, len - 1);
        const auto& step = snap.steps[static_cast<std::size_t>(cur)];
        if (!step.enabled) return result;
        const int targetRoot = normalizePc(midiNote);
        const int delta = targetRoot - step.root;
        return notesForStep(step, delta);
    }
    if (mode == static_cast<int>(ChordInputMode::chordTrigger)) {
        // White-key / diatonic-ish simple mapping: use pitch class relative to key root.
        const int rel = ((normalizePc(midiNote) - snap.keyRoot) + 12) % 12;
        static const int degreeMap[12] = {0, 0, 1, 2, 2, 3, 3, 4, 5, 5, 6, 6};
        const int deg = degreeMap[rel];
        int idx = deg % len;
        // Try to find enabled step with matching root degree in progression.
        for (int i = 0; i < len; ++i) {
            const auto& s = snap.steps[static_cast<std::size_t>(i)];
            const int sdeg = ((normalizePc(s.root) - snap.keyRoot) + 12) % 12;
            if (s.enabled && degreeMap[sdeg] == deg) {
                idx = i;
                break;
            }
        }
        const auto& step = snap.steps[static_cast<std::size_t>(idx)];
        if (!step.enabled) return result;
        return notesForStep(step);
    }
    return result;
}

void ChordProgression::processInputMidi(const opk::EventList& input, opk::EventList& output,
                                        int numSamples) {
    output.clear();

    ChordSnapshot snap;
    {
        std::unique_lock<std::mutex> sl(lock, std::try_to_lock);
        if (!sl.owns_lock()) return; // rare contention: skip this block's remap
        snap = state;
    }

    const bool doRemap = snap.enabled && snap.inputMode != static_cast<int>(ChordInputMode::off);

    for (const auto& event : input.view()) {
        const int pos = std::clamp(event.sampleOffset, 0, std::max(0, numSamples - 1));

        if (midi::isNoteOn(event)) {
            const int note = event.note;
            heldInputNotes[static_cast<std::size_t>(note)] = true;

            if (doRemap) {
                releaseRemapNotes(output, pos);
                NoteList notes;
                if (snap.inputMode == static_cast<int>(ChordInputMode::followDetected)) {
                    std::array<int, 128> heldNow{};
                    int heldCount = 0;
                    for (int i = 0; i < 128; ++i) {
                        if (heldInputNotes[static_cast<std::size_t>(i)]) heldNow[static_cast<std::size_t>(heldCount++)] = i;
                    }
                    auto det = detectChordInternal(heldNow.data(), heldCount);
                    if (det.valid && det.noteCount >= 2) {
                        // Voice detected chord with a stable octave centered around input.
                        const int baseOct = std::clamp((note / 12) - 1, 2, 5);
                        ChordStep tmp;
                        tmp.root = det.rootPc;
                        tmp.quality = chordQualityIndex(lowerCase(det.quality));
                        if (tmp.quality == 0 && std::strcmp(det.quality, "Maj") != 0 &&
                            std::strcmp(det.quality, "Note") != 0) {
                            const auto& qs = chordQualities();
                            for (int qi = 0; qi < static_cast<int>(qs.size()); ++qi) {
                                if (std::strstr(det.symbol, qs[static_cast<std::size_t>(qi)].label) != nullptr) {
                                    tmp.quality = qi;
                                    break;
                                }
                            }
                        }
                        tmp.octave = baseOct;
                        tmp.inversion = 0;
                        tmp.enabled = true;
                        notes = notesForStep(tmp);
                    } else {
                        notes.add(note); // pass single note as-is
                    }
                } else {
                    notes = mapNoteToChord(note, snap);
                }

                const int vel = snap.remapVelocity > 0 ? snap.remapVelocity : midi::velocityOf(event);
                for (int i = 0; i < notes.count; ++i) {
                    midi::addNoteOn(output, notes.notes[i], vel, pos);
                    if (remapActiveCount < NoteList::kCapacity) {
                        remapActiveNotes[static_cast<std::size_t>(remapActiveCount++)] = notes.notes[i];
                    }
                }
                remapSourceNote = note;
                if (snap.inputMode == static_cast<int>(ChordInputMode::noteMap)) {
                    const int len = std::clamp(snap.length, 1, kChordSteps);
                    const int idx = ((note - 36) % len + len) % len;
                    std::unique_lock<std::mutex> sl(lock, std::try_to_lock);
                    if (sl.owns_lock()) state.currentStep = idx;
                }
            } else {
                output.add(event);
            }
        } else if (midi::isNoteOff(event)) {
            const int note = event.note;
            heldInputNotes[static_cast<std::size_t>(note)] = false;

            if (doRemap) {
                if (snap.inputMode == static_cast<int>(ChordInputMode::followDetected)) {
                    releaseRemapNotes(output, pos);
                    // Re-voice remaining held chord if any.
                    std::array<int, 128> heldNow{};
                    int heldCount = 0;
                    for (int i = 0; i < 128; ++i) {
                        if (heldInputNotes[static_cast<std::size_t>(i)]) heldNow[static_cast<std::size_t>(heldCount++)] = i;
                    }
                    if (heldCount > 0) {
                        const int top = heldNow[static_cast<std::size_t>(heldCount - 1)];
                        auto det = detectChordInternal(heldNow.data(), heldCount);
                        if (det.valid && det.noteCount >= 2) {
                            const int baseOct = std::clamp((top / 12) - 1, 2, 5);
                            ChordStep tmp;
                            tmp.root = det.rootPc;
                            tmp.quality = 0;
                            tmp.octave = baseOct;
                            tmp.inversion = 0;
                            tmp.enabled = true;
                            const auto& qs = chordQualities();
                            for (int qi = 0; qi < static_cast<int>(qs.size()); ++qi) {
                                if (std::strstr(det.symbol, qs[static_cast<std::size_t>(qi)].label) != nullptr) {
                                    tmp.quality = qi;
                                    break;
                                }
                            }
                            const auto notes = notesForStep(tmp);
                            const int vel = snap.remapVelocity > 0 ? snap.remapVelocity : midi::velocityOf(event);
                            for (int i = 0; i < notes.count; ++i) {
                                midi::addNoteOn(output, notes.notes[i], vel, pos);
                                if (remapActiveCount < NoteList::kCapacity) {
                                    remapActiveNotes[static_cast<std::size_t>(remapActiveCount++)] = notes.notes[i];
                                }
                            }
                            remapSourceNote = top;
                        } else {
                            const int vel = snap.remapVelocity > 0 ? snap.remapVelocity : 100;
                            midi::addNoteOn(output, top, vel, pos);
                            if (remapActiveCount < NoteList::kCapacity) {
                                remapActiveNotes[static_cast<std::size_t>(remapActiveCount++)] = top;
                            }
                            remapSourceNote = top;
                        }
                    }
                } else if (note == remapSourceNote) {
                    releaseRemapNotes(output, pos);
                } else if (remapSourceNote < 0) {
                    output.add(event);
                }
            } else {
                output.add(event);
            }
        } else if (midi::isAllNotesOff(event)) {
            heldInputNotes.fill(false);
            releaseRemapNotes(output, pos);
            output.add(event);
        } else {
            output.add(event);
        }
    }

    std::array<int, 128> held{};
    int heldCount = 0;
    for (int i = 0; i < 128; ++i) {
        if (heldInputNotes[static_cast<std::size_t>(i)]) held[static_cast<std::size_t>(heldCount++)] = i;
    }

    auto detected = detectChordInternal(held.data(), heldCount);
    {
        std::unique_lock<std::mutex> sl(lock, std::try_to_lock);
        if (sl.owns_lock()) lastDetected = detected;
    }
}

DetectedChord ChordProgression::detectChordInternal(const int* midiNotes, int count) {
    DetectedChord out;
    out.noteCount = count;
    if (count <= 0) return out;

    int lowest = midiNotes[0];
    for (int i = 1; i < count; ++i) lowest = std::min(lowest, midiNotes[i]);
    const int bassPc = normalizePc(lowest);

    int pcs[12]{};
    int pcCount = 0;
    for (int i = 0; i < count; ++i) {
        const int pc = normalizePc(midiNotes[i]);
        if (!containsPcFixed(pcs, pcCount, pc)) pcs[pcCount++] = pc;
    }
    std::sort(pcs, pcs + pcCount);
    out.pitchClasses = {};
    out.pitchClassCount = pcCount;
    for (int i = 0; i < pcCount; ++i) out.pitchClasses[static_cast<std::size_t>(i)] = pcs[i];
    std::snprintf(out.bass, sizeof(out.bass), "%s", kNoteNames[bassPc]);

    if (pcCount == 1) {
        out.valid = true;
        out.rootPc = pcs[0];
        std::snprintf(out.symbol, sizeof(out.symbol), "%s", kNoteNames[pcs[0]]);
        std::snprintf(out.quality, sizeof(out.quality), "Note");
        return out;
    }
    if (pcCount == 2) {
        const int diff = (pcs[1] - pcs[0] + 12) % 12;
        out.valid = true;
        out.rootPc = pcs[0];
        std::snprintf(out.quality, sizeof(out.quality), "%s", diff == 7 ? "5" : "Interval");
        std::snprintf(out.symbol, sizeof(out.symbol), "%s%s", kNoteNames[pcs[0]],
                      diff == 7 ? "5" : "");
        return out;
    }

    int bestScore = -100000;
    int bestRoot = pcs[0];
    int bestT = 0;
    const auto& templates = detectionTemplates();

    for (int root = 0; root < 12; ++root) {
        for (int ti = 0; ti < static_cast<int>(templates.size()); ++ti) {
            const auto& t = templates[static_cast<std::size_t>(ti)];
            int matched = 0;
            for (int iv : t.intervals) {
                if (containsPcFixed(pcs, pcCount, (root + iv) % 12)) ++matched;
            }
            if (matched < 2) continue;
            const int missing = static_cast<int>(t.intervals.size()) - matched;
            const bool rootIn = containsPcFixed(pcs, pcCount, root);
            const int extra = pcCount - matched;
            int score = matched * 10 - missing * 6 - extra * 4 - (rootIn ? 0 : 6);
            if (score > bestScore ||
                (score == bestScore && t.priority < templates[static_cast<std::size_t>(bestT)].priority)) {
                bestScore = score;
                bestRoot = root;
                bestT = ti;
            }
        }
    }

    const auto& best = templates[static_cast<std::size_t>(bestT)];
    out.valid = true;
    out.rootPc = bestRoot;
    std::snprintf(out.quality, sizeof(out.quality), "%s", best.quality);
    std::snprintf(out.symbol, sizeof(out.symbol), "%s%s", kNoteNames[bestRoot], best.suffix);
    if (bassPc != bestRoot) {
        bool bassIsChordTone = false;
        for (int iv : best.intervals) {
            if ((bestRoot + iv) % 12 == bassPc) bassIsChordTone = true;
        }
        if (bassIsChordTone) {
            const std::size_t used = std::strlen(out.symbol);
            std::snprintf(out.symbol + used, sizeof(out.symbol) - used, "/%s", kNoteNames[bassPc]);
        }
    }
    return out;
}

DetectedChord ChordProgression::detectChord(const std::vector<int>& midiNotes) {
    return detectChordInternal(midiNotes.data(), static_cast<int>(midiNotes.size()));
}

DetectedChord ChordProgression::getDetectedChord() const {
    const std::lock_guard<std::mutex> guard(lock);
    return lastDetected;
}

void ChordProgression::generateProgression(int styleIndex, int keyRoot, int keyScale, int seed,
                                           int length) {
    const auto& styles = chordStyles();
    const int si = std::clamp(styleIndex, 0, static_cast<int>(styles.size()) - 1);
    const auto& style = styles[static_cast<std::size_t>(si)];
    const int kr = normalizePc(keyRoot);
    const int ks = std::clamp(keyScale, 0, 1);
    const int len = std::clamp(length, 1, kChordSteps);
    Rng rng(static_cast<std::uint32_t>(seed * 2654435761u ^ static_cast<std::uint32_t>(si) * 7919u ^
                                      static_cast<std::uint32_t>(kr) * 101u));

    auto pickDegree = [&](int pos) -> int {
        const auto& pool = style.degreePool;
        if (pool.empty()) return pos % 7;
        if (pos == 0) return 0;
        if (pos == len - 1) return (rng.nextDouble() < 0.6) ? 4 : 0; // cadence tendency
        const int base = pool[static_cast<std::size_t>(rng.nextInt(static_cast<int>(pool.size())))];
        if (rng.nextDouble() < 0.2 && style.allowBorrowed) return base;
        return base;
    };

    ChordSnapshot snap = getSnapshot();
    snap.styleIndex = si;
    snap.keyRoot = kr;
    snap.keyScale = ks;
    snap.genSeed = seed;
    snap.length = len;

    for (int i = 0; i < kChordSteps; ++i) {
        auto& step = snap.steps[static_cast<std::size_t>(i)];
        step.enabled = i < len;
        if (!step.enabled) continue;
        const int deg = pickDegree(i);
        const int root = scaleDegreeRoot(kr, ks, deg);
        int quality = defaultQualityForDegree(ks, deg, style.preferSevenths);
        if (deg < static_cast<int>(style.qualityByDegree.size()) &&
            style.qualityByDegree[static_cast<std::size_t>(deg)] >= 0) {
            quality = style.qualityByDegree[static_cast<std::size_t>(deg)];
        }
        if (rng.nextDouble() < 0.15 && style.preferSevenths) {
            // occasional extension
            if (quality == 3) quality = 11;      // maj7 -> maj9
            else if (quality == 4) quality = 10; // m7 -> m9
            else if (quality == 2) quality = 9;  // 7 -> 9
        }
        step.root = root;
        step.quality = std::clamp(quality, 0, static_cast<int>(chordQualities().size()) - 1);
        step.octave = 3;
        step.inversion = (i % 4 == 2) ? 1 : 0;
    }

    // Ensure strong start/end.
    snap.steps[0].root = kr;
    snap.steps[0].quality = ks == 1 ? 4 : (style.preferSevenths ? 3 : 0);
    if (len > 1) {
        snap.steps[static_cast<std::size_t>(len - 1)].root = kr;
        snap.steps[static_cast<std::size_t>(len - 1)].quality = ks == 1 ? 1 : (style.preferSevenths ? 3 : 0);
    }

    // Voice-leading pass: choose inversion/octave for smoothest movement.
    std::vector<int> prev;
    for (int i = 0; i < len; ++i) {
        auto& s = snap.steps[static_cast<std::size_t>(i)];
        if (!s.enabled) continue;
        int bestInv = s.inversion;
        int bestOct = s.octave;
        double bestD = 1e9;
        std::vector<int> bestNotes;
        for (int oct = std::max(2, s.octave - 1); oct <= std::min(5, s.octave + 1); ++oct) {
            for (int inv = 0; inv < 4; ++inv) {
                ChordStep trial = s;
                trial.octave = oct;
                trial.inversion = inv;
                const NoteList n = notesForStep(trial);
                if (n.count == 0) continue;
                std::vector<int> noteVec(n.notes, n.notes + n.count);
                double d = prev.empty() ? 0.0 : voiceLeadingDistance(prev, noteVec);
                double center = 0;
                for (int x : noteVec) center += x;
                center /= static_cast<double>(noteVec.size());
                d += std::abs(center - 62.0) * 0.02;
                if (d < bestD) {
                    bestD = d;
                    bestInv = inv;
                    bestOct = oct;
                    bestNotes = noteVec;
                }
            }
        }
        s.inversion = bestInv;
        s.octave = bestOct;
        if (!bestNotes.empty()) prev = optimizeVoicing(prev, bestNotes);
    }

    setSnapshot(snap);
}

std::string ChordProgression::suggestProgression(int styleIndex, int keyRoot, int keyScale,
                                                 int seed, int length) {
    generateProgression(styleIndex, keyRoot, keyScale, seed, length);
    return toJson();
}

void ChordProgression::randomizeProgression(float amount, bool keepKey, int seed) {
    ChordSnapshot snap = getSnapshot();
    const float a = std::clamp(amount, 0.0f, 1.0f);
    Rng rng(static_cast<std::uint32_t>(seed * 2654435761u + 17u));
    const auto& styles = chordStyles();
    const auto& style = styles[static_cast<std::size_t>(
        std::clamp(snap.styleIndex, 0, static_cast<int>(styles.size()) - 1))];

    for (int i = 0; i < snap.length; ++i) {
        auto& s = snap.steps[static_cast<std::size_t>(i)];
        if (rng.nextDouble() > static_cast<double>(a)) continue;

        if (!keepKey || rng.nextDouble() < 0.35) {
            const auto& pool = style.degreePool;
            const int deg = pool.empty() ? rng.nextInt(7)
                                         : pool[static_cast<std::size_t>(rng.nextInt(static_cast<int>(pool.size())))];
            s.root = scaleDegreeRoot(snap.keyRoot, snap.keyScale, deg);
            s.quality = defaultQualityForDegree(snap.keyScale, deg, style.preferSevenths);
        }
        if (rng.nextDouble() < 0.45 * a) {
            s.quality = std::clamp(s.quality + (rng.nextInt(3) - 1), 0,
                                   static_cast<int>(chordQualities().size()) - 1);
        }
        if (rng.nextDouble() < 0.35 * a) s.inversion = rng.nextInt(4);
        if (rng.nextDouble() < 0.20 * a) s.octave = std::clamp(s.octave + (rng.nextInt(3) - 1), 2, 5);
        s.enabled = rng.nextDouble() > (0.08 * static_cast<double>(a));
    }
    if (snap.length > 0) snap.steps[0].enabled = true;

    setSnapshot(snap);
}

std::string ChordProgression::noteName(int pc) {
    return kNoteNames[normalizePc(pc)];
}

std::string ChordProgression::stepLabel(const ChordStep& step) {
    const auto& qs = chordQualities();
    const int qi = std::clamp(step.quality, 0, static_cast<int>(qs.size()) - 1);
    return noteName(step.root) + qs[static_cast<std::size_t>(qi)].label;
}

std::string ChordProgression::toJson() const {
    const ChordSnapshot snap = getSnapshot();
    const DetectedChord det = getDetectedChord();

    std::string out;
    out.reserve(4096);
    char number[64];

    auto appendInt = [&](const char* key, int value, bool comma = true) {
        out += '"';
        out += key;
        out += "\":";
        std::snprintf(number, sizeof(number), "%d", value);
        out += number;
        if (comma) out += ',';
    };

    out += '{';
    out += "\"enabled\":";
    out += snap.enabled ? "true" : "false";
    out += ',';
    appendInt("mode", snap.mode);
    appendInt("inputMode", snap.inputMode);
    appendInt("length", snap.length);
    appendInt("currentStep", snap.currentStep);
    appendInt("rateIndex", snap.rateIndex);
    out += "\"latch\":";
    out += snap.latch ? "true" : "false";
    out += ',';
    appendInt("keyRoot", snap.keyRoot);
    appendInt("keyScale", snap.keyScale);
    appendInt("styleIndex", snap.styleIndex);
    appendInt("genSeed", snap.genSeed);
    appendInt("remapVelocity", snap.remapVelocity);
    out += "\"gate\":";
    std::snprintf(number, sizeof(number), "%.4f", static_cast<double>(snap.gate));
    out += number;
    out += ',';
    appendInt("strumMs", snap.strumMs);
    out += "\"humanize\":";
    std::snprintf(number, sizeof(number), "%.4f", static_cast<double>(snap.humanize));
    out += number;
    out += ',';
    appendInt("playMode", snap.playMode);
    out += "\"bassSplit\":";
    out += snap.bassSplit ? "true" : "false";
    out += ',';
    out += "\"swing\":";
    std::snprintf(number, sizeof(number), "%.4f", static_cast<double>(snap.swing));
    out += number;
    out += ',';
    appendInt("velCurve", snap.velCurve);
    appendInt("timingHumanizeMs", snap.timingHumanizeMs);

    out += "\"steps\":[";
    for (int i = 0; i < kChordSteps; ++i) {
        if (i != 0) out += ',';
        const auto& s = snap.steps[static_cast<std::size_t>(i)];
        out += '{';
        appendInt("root", s.root);
        appendInt("quality", s.quality);
        out += "\"qualityId\":\"";
        appendJsonEscaped(out, chordQualityId(s.quality).c_str());
        out += "\",";
        appendInt("octave", s.octave);
        appendInt("inversion", s.inversion);
        out += "\"enabled\":";
        out += s.enabled ? "true" : "false";
        out += ',';
        appendInt("velocity", s.velocity);
        appendInt("probability", s.probability);
        out += "\"accent\":";
        out += s.accent ? "true" : "false";
        out += ",\"label\":\"";
        appendJsonEscaped(out, stepLabel(s).c_str());
        out += "\"}";
    }
    out += "],";

    out += "\"qualities\":[";
    const auto& qs = chordQualities();
    for (int i = 0; i < static_cast<int>(qs.size()); ++i) {
        if (i != 0) out += ',';
        out += "{\"id\":\"";
        appendJsonEscaped(out, qs[static_cast<std::size_t>(i)].id);
        out += "\",\"label\":\"";
        appendJsonEscaped(out, qs[static_cast<std::size_t>(i)].label);
        out += "\"}";
    }
    out += "],";

    out += "\"styles\":[";
    const auto& styles = chordStyles();
    for (int i = 0; i < static_cast<int>(styles.size()); ++i) {
        if (i != 0) out += ',';
        const auto& st = styles[static_cast<std::size_t>(i)];
        out += "{\"id\":\"";
        appendJsonEscaped(out, st.id);
        out += "\",\"name\":\"";
        appendJsonEscaped(out, st.name);
        out += "\",\"genre\":\"";
        appendJsonEscaped(out, st.genre);
        out += "\",\"feel\":\"";
        appendJsonEscaped(out, st.feel);
        out += "\",\"archetype\":\"";
        appendJsonEscaped(out, st.archetype);
        out += "\",\"description\":\"";
        appendJsonEscaped(out, st.description);
        out += "\"}";
    }
    out += "],";

    out += "\"detected\":{\"valid\":";
    out += det.valid ? "true" : "false";
    out += ',';
    appendInt("rootPc", det.rootPc);
    out += "\"symbol\":\"";
    appendJsonEscaped(out, det.symbol);
    out += "\",\"quality\":\"";
    appendJsonEscaped(out, det.quality);
    out += "\",\"bass\":\"";
    appendJsonEscaped(out, det.bass);
    out += "\",";
    appendInt("noteCount", det.noteCount, false);
    out += "}}";
    return out;
}

void ChordProgression::writeState(opk::StateWriter& writer) const {
    const ChordSnapshot snap = getSnapshot();
    writer.writeU8(snap.enabled ? 1 : 0);
    writer.writeU8(static_cast<std::uint8_t>(snap.mode));
    writer.writeU8(static_cast<std::uint8_t>(snap.inputMode));
    writer.writeU8(static_cast<std::uint8_t>(snap.length));
    writer.writeU8(static_cast<std::uint8_t>(snap.currentStep));
    writer.writeU8(static_cast<std::uint8_t>(snap.rateIndex));
    writer.writeU8(snap.latch ? 1 : 0);
    writer.writeU8(static_cast<std::uint8_t>(snap.keyRoot));
    writer.writeU8(static_cast<std::uint8_t>(snap.keyScale));
    writer.writeU8(static_cast<std::uint8_t>(snap.styleIndex));
    writer.writeU32(static_cast<std::uint32_t>(std::max(0, snap.genSeed)));
    writer.writeU8(static_cast<std::uint8_t>(snap.remapVelocity));
    writer.writeF32(snap.gate);
    writer.writeU8(static_cast<std::uint8_t>(snap.strumMs));
    writer.writeF32(snap.humanize);
    writer.writeU8(static_cast<std::uint8_t>(snap.playMode));
    writer.writeU8(snap.bassSplit ? 1 : 0);
    writer.writeF32(snap.swing);
    writer.writeU8(static_cast<std::uint8_t>(snap.velCurve));
    writer.writeU8(static_cast<std::uint8_t>(snap.timingHumanizeMs));

    for (const auto& s : snap.steps) {
        writer.writeU8(static_cast<std::uint8_t>(s.root));
        writer.writeU8(static_cast<std::uint8_t>(s.quality));
        writer.writeU8(static_cast<std::uint8_t>(s.octave));
        writer.writeU8(static_cast<std::uint8_t>(s.inversion));
        writer.writeU8(s.enabled ? 1 : 0);
        writer.writeU8(static_cast<std::uint8_t>(s.velocity));
        writer.writeU8(static_cast<std::uint8_t>(s.probability));
        writer.writeU8(s.accent ? 1 : 0);
    }
}

bool ChordProgression::readState(opk::StateReader& reader) {
    ChordSnapshot snap = getSnapshot();
    std::uint8_t enabled = 0, mode = 0, inputMode = 0, length = 0, currentStep = 0, rateIndex = 0,
                  latch = 0, keyRoot = 0, keyScale = 0, styleIndex = 0, remapVelocity = 0,
                  strumMs = 0, playMode = 0, bassSplit = 0, velCurve = 0, timingHumanizeMs = 0;
    std::uint32_t genSeed = 0;
    float gate = 0.0f, humanize = 0.0f, swing = 0.0f;

    if (!reader.readU8(enabled) || !reader.readU8(mode) || !reader.readU8(inputMode) ||
        !reader.readU8(length) || !reader.readU8(currentStep) || !reader.readU8(rateIndex) ||
        !reader.readU8(latch) || !reader.readU8(keyRoot) || !reader.readU8(keyScale) ||
        !reader.readU8(styleIndex) || !reader.readU32(genSeed) || !reader.readU8(remapVelocity) ||
        !reader.readF32(gate) || !reader.readU8(strumMs) || !reader.readF32(humanize) ||
        !reader.readU8(playMode) || !reader.readU8(bassSplit) || !reader.readF32(swing) ||
        !reader.readU8(velCurve) || !reader.readU8(timingHumanizeMs)) {
        return false;
    }

    snap.enabled = enabled != 0;
    snap.mode = mode;
    snap.inputMode = inputMode;
    snap.length = length;
    snap.currentStep = currentStep;
    snap.rateIndex = rateIndex;
    snap.latch = latch != 0;
    snap.keyRoot = keyRoot;
    snap.keyScale = keyScale;
    snap.styleIndex = styleIndex;
    snap.genSeed = static_cast<int>(genSeed);
    snap.remapVelocity = remapVelocity;
    snap.gate = gate;
    snap.strumMs = strumMs;
    snap.humanize = humanize;
    snap.playMode = playMode;
    snap.bassSplit = bassSplit != 0;
    snap.swing = swing;
    snap.velCurve = velCurve;
    snap.timingHumanizeMs = timingHumanizeMs;

    for (auto& s : snap.steps) {
        std::uint8_t root = 0, quality = 0, octave = 0, inversion = 0, stepEnabled = 0,
                      velocity = 0, probability = 0, accent = 0;
        if (!reader.readU8(root) || !reader.readU8(quality) || !reader.readU8(octave) ||
            !reader.readU8(inversion) || !reader.readU8(stepEnabled) || !reader.readU8(velocity) ||
            !reader.readU8(probability) || !reader.readU8(accent)) {
            return false;
        }
        s.root = root;
        s.quality = quality;
        s.octave = octave;
        s.inversion = inversion;
        s.enabled = stepEnabled != 0;
        s.velocity = velocity;
        s.probability = probability;
        s.accent = accent != 0;
    }

    setSnapshot(snap);
    return true;
}

} // namespace romp
