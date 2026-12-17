#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif
#include "mpc3000/engine.h"
#include "mpc3000/chord_engine.h"
#include "mpc3000/json_value.h"
#include "mpc3000/notation.h"
#include "mpc3000/session_player.h"
#include "mpc3000/synths/ChipString.hpp"

#include "signalsmith-stretch/signalsmith-stretch.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <unordered_set>
#include <utility>

#ifdef _WIN32
#include <process.h>  // _spawnvp / _putenv_s: spawn without a shell
#endif

namespace mpc3000 {
namespace {
constexpr uint64_t kLiveCap = 128ull * 1024ull * 1024ull;
constexpr uint32_t kSlotsCap = 128;

// ---- NaN/Inf-safe conversions ---------------------------------------------
// std::clamp does NOT filter NaN, and float->int conversion of NaN/Inf or an
// out-of-range value is undefined behavior. These sanitize first.
inline double finiteOr(double v, double fallback) noexcept { return std::isfinite(v) ? v : fallback; }
inline float finiteOr(float v, float fallback) noexcept { return std::isfinite(v) ? v : fallback; }
inline double clamp01safe(double v) noexcept {
  if (!std::isfinite(v)) return 0.0;
  return v < 0.0 ? 0.0 : v > 1.0 ? 1.0 : v;
}
inline uint16_t safeU16(double v) noexcept {
  if (!std::isfinite(v)) return 0;
  v = v < 0.0 ? 0.0 : v;
  if (v >= 65535.0) return 65535;
  return uint16_t(v + 0.0);
}
inline uint32_t safeU32(double v) noexcept {
  if (!std::isfinite(v)) return 0;
  v = v < 0.0 ? 0.0 : v;
  if (v >= 4294967295.0) return 4294967295u;
  return uint32_t(v);
}
inline int64_t safeI64(double v) noexcept {
  if (!std::isfinite(v)) return 0;
  // keep inside int64 range with margin
  constexpr double kMaxI64 = 9.0e18;
  v = v < -kMaxI64 ? -kMaxI64 : v > kMaxI64 ? kMaxI64 : v;
  return int64_t(v);
}
inline int32_t floatToPcm16(float src) noexcept {
  if (!std::isfinite(src)) src = 0.0f;
  src = std::clamp(src, -1.0f, 1.0f);
  int32_t s = int32_t(std::lround(src * 32768.0f));
  return std::clamp(s, int32_t(-32768), int32_t(32767));
}

std::string jsonNumber(double value, double fallback = 0.0) noexcept {
  if (!std::isfinite(value)) value = fallback;
  if (!std::isfinite(value)) value = 0.0;
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.17g", value);
  return buf;
}
} // namespace

Engine::Engine() { reset(); }
Engine::~Engine() = default;

void Engine::reset() {
  m_dsp.reset();
  m_outputStage.reset();
  m_slots.clear();
  m_currentSlot = -1;
  m_sample.reset();
  m_slices.clear();
  m_sampleChannels = 0;
  m_sampleUndoStack.clear();
  m_sampleRedoStack.clear();
  m_waveCursorWords = 0;
  m_nextVoice = 0;
  m_voiceFilterCutoffNorm.fill(-1.0);
  m_voiceFilterResNorm.fill(0.0);

  for (auto& pno : m_padNoteOffs) pno = PadNoteOff{};
  for (int i = 0; i < 128; i++) {
    m_padSlice[i] = PadMapping{};
    m_padState[i] = PadState{i, false, 0, -1};
    m_padLoop[i] = false;
    m_padProgram[i] = PadProgram{};
    m_padLayerCycle[i] = 0;
  }
  for (int i = 0; i < 8; ++i) {
    auto& ch = m_mixer.channels[(size_t)i];
    ch.name = "Ch " + std::to_string(i + 1);
    ch.color = i == 0 ? "#e06c5a" : i == 1 ? "#e8a33d" : i == 2 ? "#5fd0c5" : i == 3 ? "#7fd4e8"
             : i == 4 ? "#b28df0" : i == 5 ? "#6fcf97" : i == 6 ? "#f2c94c" : "#9aa7b1";
    ch.source = "Program";
    ch.gainDb = 0.0;
    ch.pan = 0.0;
    ch.mute = false;
    ch.solo = false;
    ch.insertBypass = false;
    ch.eqBypass = false;
    ch.sendDest = 15;
    ch.sendLevel = 0;
    ch.sendA = 0.0f;
    ch.sendB = 0.0f;
    ch.inserts = {};
  }
  m_mixer.master.name = "Master";
  m_mixer.master.color = "#e7eae7";
  m_mixer.master.source = "Stereo Out";
  m_mixer.master.gainDb = 0.0;
  m_mixer.master.pan = 0.0;
  m_mixer.master.mute = false;
  m_mixer.master.solo = false;
  m_mixer.buses[0].name = "Aux A";
  m_mixer.buses[0].color = "#d8ccb0";
  m_mixer.buses[0].source = "Aux Bus";
  m_mixer.buses[1].name = "Aux B";
  m_mixer.buses[1].color = "#7fd4e8";
  m_mixer.buses[1].source = "Aux Bus";
  for (auto& b : m_mixer.buses) {
    b.gainDb = 0.0;
    b.pan = 0.0;
    b.mute = false;
    b.solo = false;
    b.insertBypass = false;
    b.eqBypass = false;
    b.sendDest = 15;
    b.sendLevel = 0;
    b.sendA = 0.0f;
    b.sendB = 0.0f;
    b.inserts = {};
  }
  m_mixer.master.mute = false;
  m_mixer.master.solo = false;
  m_mixer.master.insertBypass = false;
  m_mixer.master.eqBypass = false;
  m_mixer.master.sendDest = 15;
  m_mixer.master.sendLevel = 0;
  m_mixer.master.sendA = 0.0f;
  m_mixer.master.sendB = 0.0f;
  m_mixer.master.inserts = {};
  m_meterAccum = {};
  m_meterSnapshot = {};
  m_insertState = {};
  m_mixer.selectedChannel = 0;
  for (int i = 0; i < Dsp::kVoices; i++) {
    m_voiceActive[i] = false;
    m_voicePad[i] = -1;
    m_voiceSlot[i] = -1;
    m_voiceSlice[i] = -1;
    m_voiceStartWord[i] = 0;
    m_voiceEndWord[i] = 0;
    m_voiceStep[i] = 0;
    m_voiceFramesRemaining[i] = 0;
    m_voiceLoop[i] = false;
    m_voiceAge[i] = 0;
    m_voiceMidiNote[i] = -1;
    m_voiceChannel[i] = -1;
    m_voiceNoteOffFrames[i] = -1;
    m_voiceReleaseRemaining[i] = -1;
    m_voiceReleaseFrames[i] = 0;
    m_voiceMuteGroup[i] = 0;
    m_voiceLayer[i] = -1;
  }
  m_voiceCounter = 0;
  m_midiOut.clear();
  m_pendingNoteOffs.clear();
  for (auto& c : m_sequencerActiveNoteCount) c.store(0, std::memory_order_relaxed);
  { SequencerPlaybackEvent tmp; while (m_sequencerPlaybackEvents.tryPop(tmp)) {} }
  m_melodicRootNote = 60;
  if (!m_chipStringSynth) m_chipStringSynth = std::make_unique<cs::Synth>();
  m_chipStringSynth->resetPatch();
  m_chipStringSynth->prepare(m_sampleRate);
  m_activeSynth = "chipstring";

  m_transport = TransportState{};
  m_transport.tempo = 92.0;
  m_memory = MemoryState{};
  m_memory.liveCap = kLiveCap;
  m_memory.slotsCap = kSlotsCap;
  m_project = ProjectState{};
  for (auto& s : m_channelStrips) { s.reset(); s.setSampleRate(m_sampleRate); }
  m_masterStrip.reset(); m_masterStrip.setSampleRate(m_sampleRate);
}

void Engine::setSampleRate(double sampleRate) {
  // Reject non-finite and absurd rates; downstream filter math divides by sr.
  if (!std::isfinite(sampleRate) || sampleRate <= 0.0) return;
  m_sampleRate = sampleRate;
  m_dsp.setSampleRate(sampleRate);
  m_outputStage.prepare(sampleRate, 512);
  m_meterAccum = {};
  m_meterSnapshot = {};
  for (auto& s : m_channelStrips) s.setSampleRate(sampleRate);
  m_masterStrip.setSampleRate(sampleRate);
  if (m_chipStringSynth) m_chipStringSynth->prepare(sampleRate);
  // Pre-size the audio-thread scratch so render() can reuse it without
  // allocating on the callback. The vector only grows if a host sends a
  // larger block than this reserve.
  m_renderTriggers.reserve(256);
  m_pendingNoteOffScratch.reserve(64);
  // MIDI-out and pending note-offs are appended from render(); reserve so a
  // normal block never reallocates. Both keep capacity across reset().
  m_midiOut.reserve(256);
  m_pendingNoteOffs.reserve(64);
  m_synthScratchL.reserve(8192);
  m_synthScratchR.reserve(8192);
}

void Engine::applyParameter(const std::string& id, double normalized) {
  // Reject non-finite input outright so it cannot poison parameter state.
  if (!std::isfinite(normalized)) return;
  m_params.setNormalized(id, normalized);

  if (id.rfind("pad.", 0) == 0) {
    const auto dot = id.find('.', 4);
    if (dot != std::string::npos) {
      const int pad = std::atoi(id.substr(4, dot - 4).c_str());
      const std::string key = id.substr(dot + 1);
      if (pad >= 0 && pad < 128) {
        PadProgram& pp = m_padProgram[size_t(pad)];
        const double real = m_params.getReal(id);
        auto forEachLayer = [&](auto&& fn) {
          if (pp.layers[0].sampleSlot >= 0 || pp.layers[0].sliceIndex >= 0) fn(pp.layers[0]);
          else for (auto& layer : pp.layers) fn(layer);
        };
        if (key == "level") {
          forEachLayer([&](auto& layer) { layer.levelDb = real; });
        } else if (key == "pan") {
          forEachLayer([&](auto& layer) { layer.pan = std::clamp(real / 50.0, -1.0, 1.0); });
        } else if (key == "tune") {
          forEachLayer([&](auto& layer) { layer.tuneSemis = real; });
        } else if (key == "decay") {
          pp.ampDecayMs = std::max(0.0, real);
        } else if (key == "cutoff") {
          pp.filterCutoffHz = std::clamp(real, 20.0, 18000.0);
        } else if (key == "reso") {
          pp.filterRes = std::clamp(real / 100.0, 0.0, 1.0);
        }
      }
    }
  } else if (id == "seq.swing") {
    m_transport.swing = m_params.getReal(id);
  } else if (id == "filter.mode") {
    m_dsp.setFilterQuality(m_params.getReal(id) >= 0.5 ? 1 : 0);
    // A sounding voice keeps the register it was triggered with, so a switch to
    // the enhanced topology has to recompute it or the cutoff stays clamped.
    refreshSoundingVoiceFilters();
  } else if (id.rfind("mix.", 0) == 0) {
    // Mixer strip faders/pan are also exposed as engine parameters for host
    // automation and MIDI learn. Mirror them into the live mixer state.
    const auto lastDot = id.rfind('.');
    if (lastDot != std::string::npos && lastDot > 4) {
      const std::string strip = id.substr(4, lastDot - 4);
      const std::string key = id.substr(lastDot + 1);
      MixerChannelState* ch = nullptr;
      if (strip == "master") ch = &m_mixer.master;
      else if (strip.size() == 4 && strip.rfind("ch-", 0) == 0) {
        const int idx = std::atoi(strip.c_str() + 3) - 1;
        if (idx >= 0 && idx < 8) ch = &m_mixer.channels[(size_t)idx];
      }
      if (ch != nullptr) {
        if (key == "gain") ch->gainDb = std::clamp(m_params.getReal(id), -60.0, 12.0);
        else if (key == "pan") ch->pan = std::clamp(m_params.getReal(id) / 100.0, -1.0, 1.0);
      }
    }
  }
}

void Engine::render(float* outInterleavedStereo, int frames) {
  if (outInterleavedStereo == nullptr || frames <= 0) return;
  m_inRender.store(true, std::memory_order_relaxed);
  struct RenderGuard { std::atomic<bool>& f; ~RenderGuard(){ f.store(false, std::memory_order_relaxed); } } renderGuard{m_inRender};
  const uint64_t renderBaseSample = m_absoluteSample;
  std::fill(outInterleavedStereo, outInterleavedStereo + size_t(frames) * 2, 0.0f);
  syncChannelStrips();
  syncVoiceSends();

  if (m_panicRequested.exchange(false, std::memory_order_relaxed)) {
    flushAllNotes();
    SequencerPlaybackEvent ev{}; ev.on = 0; ev.sampleOffset = 0; ev.absoluteSample = int64_t(m_absoluteSample); ev.beat = m_transport.positionBeats;
    m_sequencerPlaybackEvents.tryPush(ev);
  }

  std::vector<ScheduledTrigger>& triggers = m_renderTriggers;
  triggers.clear();
  if (triggers.capacity() < 32) triggers.reserve(32);

  // Note-off bookkeeping runs before scheduling: scheduleSequencer() stores a
  // cross-block note-off as "frames from the start of this block", so it must
  // not then be decremented again by this block's own ageing pass. Doing the
  // ageing first keeps a one-block note-off exactly one block away.
  // Auto note-offs (pad-level) scheduled in frames. Bounded per-note entries
  // preserve independently scheduled notes sharing one pad.
  for (auto& pno : m_padNoteOffs) {
    if (pno.framesRemaining < 0) continue;
    const int pad = pno.pad;
    if (pad < 0 || pad >= 128) { pno = PadNoteOff{}; continue; }
    if (pno.framesRemaining <= frames) {
      ScheduledTrigger t; t.sampleOffset = int(std::clamp<int64_t>(pno.framesRemaining, 0, frames - 1)); t.pad = pad; t.noteOff = true;
      t.noteId = pno.noteId; t.patternId = pno.patternId; t.channelId = pno.channelId;
      triggers.push_back(std::move(t));
      pno = PadNoteOff{};
    } else {
      pno.framesRemaining -= frames;
    }
  }
  // Auto note-offs for melodic voices
  for (int v = 0; v < Dsp::kVoices; ++v) {
    int64_t& rem = m_voiceNoteOffFrames[size_t(v)];
    if (rem < 0) continue;
    if (rem <= frames) {
      ScheduledTrigger t; t.sampleOffset = int(std::clamp<int64_t>(rem, 0, frames - 1)); t.pad = -1; t.noteOff = true; t.midiNote = m_voiceMidiNote[size_t(v)];
      triggers.push_back(std::move(t));
      rem = -1;
    } else {
      rem -= frames;
    }
  }
  // Release tails
  for (int v = 0; v < Dsp::kVoices; ++v) {
    int64_t& rr = m_voiceReleaseRemaining[size_t(v)];
    if (rr < 0) continue;
    if (rr <= frames) { releaseVoice(v); }
    else { rr -= frames; }
  }
  // Pending melodic/MIDI note-offs that crossed a block boundary
  if (!m_pendingNoteOffs.empty()) {
    std::vector<ScheduledTrigger>& still = m_pendingNoteOffScratch;
    still.clear();
    for (auto& t : m_pendingNoteOffs) {
      // t.sampleOffset stores remaining frames here
      if (t.sampleOffset <= frames) { t.sampleOffset = std::clamp(t.sampleOffset, 0, frames - 1); triggers.push_back(std::move(t)); }
      else { t.sampleOffset -= frames; still.push_back(std::move(t)); }
    }
    m_pendingNoteOffs.swap(still);
  }

  const double prevBeat = m_transport.positionBeats;
  const bool wasPlaying = m_transport.playing;
  const double beatsPerSample = (m_sampleRate > 0.0) ? (m_transport.tempo / 60.0) / m_sampleRate : 0.0;
  const double unwrappedEnd = prevBeat + double(frames) * beatsPerSample;

  if (wasPlaying && m_transport.playing && beatsPerSample > 0.0) {
    applyAutomation(prevBeat);
    scheduleSequencer(prevBeat, unwrappedEnd, frames, triggers);
  } else if (!m_transport.playing) {
    m_hasScheduleBeat = false;
    // wasPlaying only describes this block. A stop that landed between blocks
    // is visible as "playing was true last block, false now", so the flush has
    // to key off the state stored at the end of the previous block.
    if (m_transportWasPlaying) {
      flushAllNotes();
      SequencerPlaybackEvent ev{}; ev.on = 0; ev.sampleOffset = 0; ev.absoluteSample = int64_t(m_absoluteSample); ev.beat = m_transport.positionBeats;
      m_sequencerPlaybackEvents.tryPush(ev);
    }
  }

  advanceTransport(frames);

  // Note repeat: generate repeat triggers for held pads within this block.
  if (m_performance.noteRepeatEnabled && beatsPerSample > 0.0 && m_transport.playing) {
    double interval = 0.25;
    switch (m_performance.noteRepeatRate) {
      case NoteRepeatRate::N1_4:  interval = 1.0; break;
      case NoteRepeatRate::N1_8:  interval = 0.5; break;
      case NoteRepeatRate::N1_16: interval = 0.25; break;
      case NoteRepeatRate::N1_32: interval = 0.125; break;
      case NoteRepeatRate::N1_8T: interval = 1.0 / 3.0; break;
      case NoteRepeatRate::N1_16T: interval = 1.0 / 6.0; break;
      case NoteRepeatRate::N1_32T: interval = 1.0 / 12.0; break;
    }
    bool anyHeld = false;
    for (bool h : m_noteRepeatHeld) { if (h) { anyHeld = true; break; } }
    if (anyHeld) {
      if (m_noteRepeatNextBeat <= prevBeat - interval || m_noteRepeatNextBeat > prevBeat + interval * 16.0)
        m_noteRepeatNextBeat = prevBeat + interval;
      double b = m_noteRepeatNextBeat;
      int guard = 0;
      while (b < unwrappedEnd && guard++ < 64) {
        const int off = std::clamp(int(std::llround((b - prevBeat) / beatsPerSample)), 0, std::max(0, frames - 1));
        for (int pad = 0; pad < 128; ++pad) {
          if (!m_noteRepeatHeld[size_t(pad)]) continue;
          // snprintf into a stack buffer: std::to_string would allocate here.
          char nrId[24];
          std::snprintf(nrId, sizeof(nrId), "nr%llu",
                        (unsigned long long)++m_playbackNoteSeq);
          ScheduledTrigger t; t.sampleOffset = off; t.pad = pad; t.velocity = m_noteRepeatVel[size_t(pad)]; t.noteOff = false; t.noteRepeat = true; t.noteId = nrId; t.channelId = "pads";
          triggers.push_back(std::move(t));
          // auto note-off for short repeats
          ScheduledTrigger offT; offT.sampleOffset = std::min(frames - 1, off + std::max(1, int(m_sampleRate * 0.03))); offT.pad = pad; offT.noteOff = true; offT.noteRepeat = true; offT.noteId = nrId; offT.channelId = "pads";
          triggers.push_back(std::move(offT));
        }
        b += interval;
      }
      m_noteRepeatNextBeat = b;
    } else {
      m_noteRepeatNextBeat = prevBeat;
    }
  }

  std::sort(triggers.begin(), triggers.end(), [](const ScheduledTrigger& a, const ScheduledTrigger& b) {
    if (a.sampleOffset != b.sampleOffset) return a.sampleOffset < b.sampleOffset;
    return a.noteOff && !b.noteOff;
  });

  int cursor = 0;
  std::vector<float>& synthL = m_synthScratchL;
  std::vector<float>& synthR = m_synthScratchR;
  auto renderSegment = [&](int start, int end) {
    if (end <= start) return;
    constexpr int kAutoChunk = 32;
    for (int chunkStart = start; chunkStart < end; chunkStart += kAutoChunk) {
      const int chunkEnd = std::min(end, chunkStart + kAutoChunk);
      const int segFrames = chunkEnd - chunkStart;
      if (m_transport.playing && beatsPerSample > 0.0) {
        applyAutomation(prevBeat + double(chunkStart) * beatsPerSample);
      }
      float sendBuses[8 * 32] = {};
      float* dst = outInterleavedStereo + chunkStart * 2;
      std::fill(m_channelRenderBuf.begin(), m_channelRenderBuf.end(), 0.0f);
      m_dsp.render(dst, segFrames, sendBuses, 8, m_voiceChannel.data(), m_channelRenderBuf.data(), 8, false);
      // The built-in synth is a sound on a console strip: render it before the
      // channel strips so the assigned mixer channel's fader, pan, mute and
      // inserts apply to it just like a program voice.
      if (m_chipStringSynth) {
        synthL.assign(size_t(segFrames), 0.0f);
        synthR.assign(size_t(segFrames), 0.0f);
        m_chipStringSynth->process(synthL.data(), synthR.data(), segFrames);
        const int mch = std::clamp(m_melodicMixerChannel, 0, 7);
        float* chBuf = m_channelRenderBuf.data() + size_t(mch) * size_t(segFrames) * 2;
        for (int i = 0; i < segFrames; ++i) {
          chBuf[i * 2] += synthL[size_t(i)];
          chBuf[i * 2 + 1] += synthR[size_t(i)];
        }
      }
      bool anySolo = false;
      for (const auto& c : m_mixer.channels) anySolo = anySolo || c.solo;
      for (int ch = 0; ch < 8; ++ch) {
        float* chBuf = m_channelRenderBuf.data() + size_t(ch) * size_t(segFrames) * 2;
        m_channelStrips[size_t(ch)].process(chBuf, segFrames);
        processChannelInserts(ch, chBuf, segFrames);
        const auto& mc = m_mixer.channels[(size_t)ch];
        if (m_channelInsertProcessor) m_channelInsertProcessor(ch, chBuf, segFrames, mc.insertBypass);
        // Hosted inserts are outside our DSP; never let NaN/Inf poison mixer
        // arithmetic, meters, or the master chain.
        const size_t chSamples = size_t(segFrames) * 2u;
        for (size_t j = 0; j < chSamples; ++j)
          if (!std::isfinite(chBuf[j])) chBuf[j] = 0.0f;
        const bool silent = mc.mute || (anySolo && !mc.solo);
        const double safeGainDb = std::isfinite(mc.gainDb) ? std::clamp(mc.gainDb, -60.0, 12.0) : 0.0;
        float gain = silent ? 0.0f : float(std::pow(10.0, safeGainDb / 20.0));
        if (!std::isfinite(gain)) gain = 0.0f;
        const float p = float(std::clamp(std::isfinite(mc.pan) ? mc.pan : 0.0, -1.0, 1.0));
        const float lMul = gain * std::sqrt(std::max(0.0f, (1.0f - p) * 0.5f));
        const float rMul = gain * std::sqrt(std::max(0.0f, (1.0f + p) * 0.5f));
        for (int j = 0; j < segFrames; ++j) {
          chBuf[j * 2] *= lMul;
          chBuf[j * 2 + 1] *= rMul;
        }
        pushMeter(ch, chBuf, segFrames); // post-fader/post-mute
        for (int j = 0; j < segFrames; ++j) {
          dst[j * 2] += chBuf[j * 2];
          dst[j * 2 + 1] += chBuf[j * 2 + 1];
        }
      }
      {
        // Dedicated send/aux FX buses: bus 0 = Aux A, bus 1 = Aux B, buses 2-7 = legacy master send.
        float auxA[32] = {};
        float auxB[32] = {};
        for (int j = 0; j < segFrames; ++j) {
          auxA[j] += sendBuses[size_t(0) * size_t(segFrames) + size_t(j)];
          auxB[j] += sendBuses[size_t(1) * size_t(segFrames) + size_t(j)];
          float legacyMono = 0.0f;
          for (int b = 2; b < 8; ++b) legacyMono += sendBuses[size_t(b) * size_t(segFrames) + size_t(j)];
          dst[j * 2] += legacyMono;
          dst[j * 2 + 1] += legacyMono;
        }
        // Process aux buses through their own FX chains and return to master.
        float auxAMeter[64] = {};
        float auxBMeter[64] = {};
        const auto& busA = m_mixer.buses[0];
        const auto& busB = m_mixer.buses[1];
        const double gainDbA = std::isfinite(busA.gainDb) ? std::clamp(busA.gainDb, -60.0, 12.0) : 0.0;
        const double gainDbB = std::isfinite(busB.gainDb) ? std::clamp(busB.gainDb, -60.0, 12.0) : 0.0;
        float gainA = busA.mute ? 0.0f : float(std::pow(10.0, gainDbA / 20.0));
        float gainB = busB.mute ? 0.0f : float(std::pow(10.0, gainDbB / 20.0));
        if (!std::isfinite(gainA)) gainA = 0.0f;
        if (!std::isfinite(gainB)) gainB = 0.0f;
        const float pA = float(std::clamp(std::isfinite(busA.pan) ? busA.pan : 0.0, -1.0, 1.0));
        const float pB = float(std::clamp(std::isfinite(busB.pan) ? busB.pan : 0.0, -1.0, 1.0));
        // A mono return follows the same equal-power law as a channel strip:
        // unity at hard pan, -3 dB in the centre. The extra sqrt(2) that used to
        // sit here added +3 dB, so one full send could drive the master to full
        // scale on its own.
        const float aL = gainA * std::sqrt(std::max(0.0f, (1.0f - pA) * 0.5f));
        const float aR = gainA * std::sqrt(std::max(0.0f, (1.0f + pA) * 0.5f));
        const float bL = gainB * std::sqrt(std::max(0.0f, (1.0f - pB) * 0.5f));
        const float bR = gainB * std::sqrt(std::max(0.0f, (1.0f + pB) * 0.5f));
        for (int j = 0; j < segFrames; ++j) {
          float al = auxA[j], ar = auxA[j];
          if (m_fxAuxA.slotCount > 0) processFxBus(m_fxAuxA, al, ar);
          float bl = auxB[j], br = auxB[j];
          if (m_fxAuxB.slotCount > 0) processFxBus(m_fxAuxB, bl, br);
          al *= aL; ar *= aR; bl *= bL; br *= bR;
          auxAMeter[j * 2] = al; auxAMeter[j * 2 + 1] = ar;
          auxBMeter[j * 2] = bl; auxBMeter[j * 2 + 1] = br;
          dst[j * 2] += al + bl;
          dst[j * 2 + 1] += ar + br;
        }
        pushMeter(8, auxAMeter, segFrames);
        pushMeter(9, auxBMeter, segFrames);
      }
      {
        const double paramGainDb = finiteOr(m_params.getReal("master.gain"), 0.0);
        const double mixGainDb = std::isfinite(m_mixer.master.gainDb) ? m_mixer.master.gainDb : 0.0;
        const double mgDb = std::isfinite(paramGainDb + mixGainDb) ? (paramGainDb + mixGainDb) : 0.0;
        const double mp = std::clamp(std::isfinite(m_mixer.master.pan) ? m_mixer.master.pan : 0.0, -1.0, 1.0);
        float mg = m_mixer.master.mute ? 0.0f : float(std::pow(10.0, mgDb / 20.0));
        if (!std::isfinite(mg)) mg = 0.0f;
        const float lMul = mg * float(std::sqrt(std::max(0.0, (1.0 - mp) * 0.5)) * 1.41421356237);
        const float rMul = mg * float(std::sqrt(std::max(0.0, (1.0 + mp) * 0.5)) * 1.41421356237);
        if (std::abs(lMul - 1.0f) > 1e-6f || std::abs(rMul - 1.0f) > 1e-6f) {
          float* dst = outInterleavedStereo + chunkStart * 2;
          for (int i = 0; i < segFrames; ++i) {
            dst[i * 2] *= lMul;
            dst[i * 2 + 1] *= rMul;
          }
        }
        m_masterStrip.process(outInterleavedStereo + chunkStart * 2, segFrames);
        if (m_fxMaster.slotCount > 0) {
          float* dst = outInterleavedStereo + chunkStart * 2;
          for (int i = 0; i < segFrames; ++i) {
            float l = dst[i * 2];
            float r = dst[i * 2 + 1];
            processMasterFx(l, r);
            dst[i * 2] = l;
            dst[i * 2 + 1] = r;
          }
        }
      }
      {
        OutputStageConfig oc;
        oc.mode = int(std::lround(m_params.getReal("master.character")));
        oc.drivePct = m_params.getReal("outstage.drive");
        oc.reconFcHz = m_params.getReal("outstage.reconFc");
        oc.deemphasis = m_params.getReal("outstage.deemphasis") > 0.5;
        oc.noisePct = m_params.getReal("outstage.noise");
        oc.crosstalkPct = m_params.getReal("outstage.crosstalk");
        oc.osFactor = int(std::lround(m_params.getReal("outstage.osFactor")));
        m_outputStage.setConfig(oc);
        m_outputStage.process(outInterleavedStereo + chunkStart * 2, segFrames);
        pushMeter(10, outInterleavedStereo + chunkStart * 2, segFrames);
      }
      for (int v = 0; v < Dsp::kVoices; v++) {
        if (!m_voiceActive[size_t(v)] || m_voiceLoop[size_t(v)]) continue;
        m_voiceFramesRemaining[size_t(v)] -= segFrames;
        if (m_voiceFramesRemaining[size_t(v)] <= 0) releaseVoice(v);
      }
    }
  };

  for (const auto& t : triggers) {
    const int off = std::clamp(t.sampleOffset, 0, frames);
    if (off > cursor) {
      renderSegment(cursor, off);
      cursor = off;
    }
    if (t.midiNote >= 0 && t.midiNote <= 127) {
      auto& c = m_sequencerActiveNoteCount[size_t(t.midiNote)];
      if (t.noteOff) {
        const uint8_t v = c.load(std::memory_order_relaxed);
        if (v > 0) c.store(uint8_t(v - 1), std::memory_order_relaxed);
      } else {
        c.fetch_add(1, std::memory_order_relaxed);
      }
    }
    {
      SequencerPlaybackEvent ev;
      ev.on = t.noteOff ? 0 : 1;
      ev.velocity = uint8_t(std::clamp(t.velocity, 0, 127));
      ev.isMelodic = (t.midiNote >= 0) ? 1 : 0;
      ev.pitch = uint8_t(t.midiNote >= 0 ? std::clamp(t.midiNote, 0, 127) : std::clamp(t.pad, 0, 127));
      ev.pad = int16_t(t.pad);
      ev.sampleOffset = int32_t(std::clamp(t.sampleOffset, 0, frames));
      ev.absoluteSample = int64_t(renderBaseSample) + int64_t(std::clamp(t.sampleOffset, 0, frames));
      ev.beat = prevBeat + double(t.sampleOffset) * beatsPerSample;
      auto copyFixed = [](char (&dst)[32], const FixedText<32>& src) {
        const size_t n = std::min(src.size(), sizeof(dst) - 1);
        std::memcpy(dst, src.c_str(), n);
        dst[n] = '\0';
      };
      copyFixed(ev.patternId, t.patternId);
      copyFixed(ev.noteId, t.noteId);
      m_sequencerPlaybackEvents.tryPush(ev);
    }
    m_currentTriggerNoteId = t.noteId;
    m_currentTriggerPatternId = t.patternId;
    if (t.noteOff) {
      if (t.pad >= 0) {
        // A note-repeat's auto note-off releases its voice but must leave the
        // hold latch alone: the pad is still held, so the next interval fires.
        // The flag decides this, not the "nr" note-id prefix: a sequencer note
        // whose id starts with "nr" must still release the hold normally.
        if (t.noteRepeat)
          releasePadVoices(t.pad);
        else if (t.noteId.empty())
          releasePad(t.pad);
        else
          releasePadMatching(t.pad, t.noteId);
      } else if (t.midiNote >= 0) {
        for (int v = 0; v < Dsp::kVoices; ++v) {
          if (m_voiceActive[size_t(v)] && m_voiceMidiNote[size_t(v)] == t.midiNote) {
            if (t.noteId.empty() || m_voiceNoteId[size_t(v)] == t.noteId) { m_voiceNoteId[size_t(v)].clear(); m_voicePatternId[size_t(v)].clear(); }
            beginRelease(v);
          }
        }
        if (m_chipStringSynth && t.channelId != "midi") m_chipStringSynth->noteOff(t.midiNote);
        m_midiOut.push_back({off, uint8_t(0x80 | (t.midiChannel & 0x0f)), uint8_t(t.midiNote & 0x7f), 0, t.channelId});
      }
    } else {
      const bool midiOnly = (t.channelId == "midi");
      const bool useChip = (t.channelId == "chipstring") ||
                           ((t.channelId == "synth" || t.channelId == "melodic") && m_activeSynth == "chipstring");
      const bool useExternalSynth = (t.midiNote >= 0) && !midiOnly && !useChip &&
                                    (t.channelId == "supersynth" ||
                                     ((t.channelId == "synth" || t.channelId == "melodic") && m_activeSynth != "chipstring" && !m_activeSynth.empty()));
      if (t.midiNote >= 0 && (midiOnly || useExternalSynth)) {
        m_midiOut.push_back({off, uint8_t(0x90 | (t.midiChannel & 0x0f)), uint8_t(t.midiNote & 0x7f), uint8_t(std::clamp(t.velocity,1,127)), t.channelId});
      } else if (t.midiNote >= 0 && (useChip || t.channelId == "pads")) {
        if (m_chipStringSynth && useChip) {
          m_chipStringSynth->noteOn(t.midiNote, std::clamp(t.velocity, 1, 127) / 127.0f);
        } else {
          triggerMelodicNote(t.midiNote, t.velocity, -1, t.pan, t.cc74, t.releaseBeat, m_melodicMixerChannel);
        }
        m_midiOut.push_back({off, uint8_t(0x90 | (t.midiChannel & 0x0f)), uint8_t(t.midiNote & 0x7f), uint8_t(std::clamp(t.velocity,1,127)), t.channelId});
      } else if (t.midiNote >= 0) {
        // Unknown melodic channel/synth id: route as MIDI out to hosted instrument/DAW.
        m_midiOut.push_back({off, uint8_t(0x90 | (t.midiChannel & 0x0f)), uint8_t(t.midiNote & 0x7f), uint8_t(std::clamp(t.velocity,1,127)), t.channelId});
      } else if (t.pad >= 0) {
        triggerPad(t.pad, t.velocity, t.pan, t.cc74, t.releaseBeat);
      }
    }
    m_currentTriggerNoteId.clear();
    m_currentTriggerPatternId.clear();
  }
  if (cursor < frames) {
    renderSegment(cursor, frames);
  }

  // Publish once all per-channel/bus/master accumulators have seen the same
  // frames. Publishing inside pushMeter() used to reset channels 1-7 before
  // they were accumulated.
  const int window = int(std::max(1.0, m_sampleRate / 30.0));
  if (m_meterAccum[10].count >= window) publishMeters();
  m_absoluteSample += (uint64_t)frames;
  m_transportWasPlaying = m_transport.playing;
}

void Engine::advanceTransport(int frames) {
  if (!m_transport.playing || m_sampleRate <= 0.0) return;
  // Non-finite transport state would (a) poison positionBeats and (b) turn the
  // loop-wrap `while` into an infinite loop. Sanitize before doing any math.
  if (!std::isfinite(m_transport.tempo)) return;
  const double step = (double(frames) / m_sampleRate) * (m_transport.tempo / 60.0);
  if (!std::isfinite(step)) return;
  m_transport.positionBeats += step;
  if (!std::isfinite(m_transport.positionBeats)) { m_transport.positionBeats = 0.0; return; }
  if (m_transport.loopEnabled && m_transport.loopEndBeat > m_transport.loopStartBeat &&
      std::isfinite(m_transport.loopEndBeat) && std::isfinite(m_transport.loopStartBeat)) {
    const double len = m_transport.loopEndBeat - m_transport.loopStartBeat;
    if (len > 0.0 && std::isfinite(len)) {
      // Bounded wrap: compute the wrap arithmetically instead of `while`, which
      // hangs if positionBeats/loop bounds are huge or non-finite.
      if (m_transport.positionBeats >= m_transport.loopEndBeat) {
        // Arithmetic wrap into [loopStart, loopEnd); no unbounded `while`.
        const double span = m_transport.positionBeats - m_transport.loopEndBeat;
        double wrapped = std::fmod(span, len);
        if (wrapped < 0.0) wrapped += len;  // fmod result here is >=0, belt & braces
        if (!std::isfinite(wrapped)) wrapped = 0.0;
        m_transport.positionBeats = m_transport.loopStartBeat + wrapped;
        m_hasScheduleBeat = false;
        if (!m_transport.queuedPatternId.empty()) {
          m_transport.activePatternId = m_transport.queuedPatternId;
          m_sequencer.activePatternId = m_transport.queuedPatternId;
          m_transport.queuedPatternId.clear();
        }
      }
    }
  }
}

void Engine::setMixerChannel(int index, double gainDb, double pan, bool mute, bool solo,
                             const std::string& name, const std::string& color,
                             const std::string& source, int sendDest, int sendLevel,
                             float sendA, float sendB,
                             bool hasInsertBypass, bool insertBypass,
                             bool hasEqBypass, bool eqBypass) {
  MixerChannelState* channel = nullptr;
  if (index >= 0 && index < 8) channel = &m_mixer.channels[(size_t)index];
  else if (index == 8 || index == -1) channel = &m_mixer.master;
  else if (index == 9) channel = &m_mixer.buses[0];
  else if (index == 10) channel = &m_mixer.buses[1];
  if (channel == nullptr) return;
  channel->gainDb = std::clamp(std::isfinite(gainDb) ? gainDb : 0.0, -60.0, 12.0);
  channel->pan = std::clamp(std::isfinite(pan) ? pan : 0.0, -1.0, 1.0);
  channel->mute = mute;
  channel->solo = solo;
  if (!name.empty()) channel->name = name;
  if (!color.empty()) channel->color = color;
  if (!source.empty()) channel->source = source;
  if (sendDest >= 0) channel->sendDest = std::clamp(sendDest, 0, 15);
  if (sendLevel >= 0) channel->sendLevel = std::clamp(sendLevel, 0, 255);
  if (sendA >= 0.0f) channel->sendA = std::clamp(std::isfinite(sendA) ? sendA : 0.0f, 0.0f, 1.0f);
  if (sendB >= 0.0f) channel->sendB = std::clamp(std::isfinite(sendB) ? sendB : 0.0f, 0.0f, 1.0f);
  if (hasInsertBypass) channel->insertBypass = insertBypass;
  if (hasEqBypass) channel->eqBypass = eqBypass;

  // Mute/solo changes take effect on voices that are already sounding.
  if (index >= 0 && index < 8) {
    bool anySolo = false;
    for (const auto& c : m_mixer.channels) anySolo = anySolo || c.solo;
    for (int v = 0; v < Dsp::kVoices; ++v) {
      if (!m_voiceActive[(size_t)v]) continue;
      const int ch = m_voiceChannel[(size_t)v];
      if (ch < 0 || ch > 7) continue;
      const auto& c = m_mixer.channels[(size_t)ch];
      if (c.mute || (anySolo && !c.solo)) beginRelease(v);
    }
  }
}

void Engine::setFxChain(const std::vector<FxSlot>& slots) { setFxChainForBus(0, slots); }

void Engine::setFxChainForBus(int bus, const std::vector<FxSlot>& slots) {
  FxBusState& target = (bus == 1) ? m_fxAuxA : (bus == 2) ? m_fxAuxB : m_fxMaster;
  target.slotCount = std::clamp(int(slots.size()), 0, int(target.slots.size()));
  for (int i = 0; i < target.slotCount; ++i) target.slots[(size_t)i] = slots[(size_t)i];
  for (int i = target.slotCount; i < int(target.slots.size()); ++i) target.slots[(size_t)i] = FxSlot{};
}

void Engine::setAuxFxChain(int aux, const std::vector<FxSlot>& slots) {
  setFxChainForBus(aux == 1 ? 2 : 1, slots);
}

std::vector<Engine::FxSlot> Engine::fxChainForBus(int bus) const {
  const FxBusState& target = (bus == 1) ? m_fxAuxA : (bus == 2) ? m_fxAuxB : m_fxMaster;
  const int count = std::clamp(target.slotCount, 0, int(target.slots.size()));
  std::vector<FxSlot> out;
  out.reserve(size_t(count));
  for (int i = 0; i < count; ++i) out.push_back(target.slots[(size_t)i]);
  return out;
}

void Engine::pushMeter(int idx, const float* interleavedStereo, int frames) {
  if (idx < 0 || idx >= (int)m_meterAccum.size() || !interleavedStereo || frames <= 0) return;
  auto& a = m_meterAccum[(size_t)idx];
  for (int i = 0; i < frames; ++i) {
    float l = interleavedStereo[i * 2];
    float r = interleavedStereo[i * 2 + 1];
    if (!std::isfinite(l)) l = 0.0f;
    if (!std::isfinite(r)) r = 0.0f;
    const float al = std::abs(l), ar = std::abs(r);
    a.peakL = std::max(a.peakL, al);
    a.peakR = std::max(a.peakR, ar);
    a.sumSqL += double(l) * l;
    a.sumSqR += double(r) * r;
    a.sumLR += double(l) * r;
    a.sumLL += double(l) * l;
    a.sumRR += double(r) * r;
    ++a.count;
  }
}

Engine::FilterRegisters Engine::filterRegisters(double cutoffNorm, double resNorm) const {
  // The Chamberlin SVF multiplies its state by k = flt_freq / 32768 each sample,
  // where k = 2*sin(pi*fc/fs). Mapping the log cutoff straight onto the register
  // put k at 1.999 for the default 18 kHz setting: that loop only converges for
  // k < sqrt(d^2 + 4) - d (1.236 at zero resonance, 1.540 at full), so a single
  // voice's state diverged to +/-2^31 and clipped the dry mix before the output
  // clamp. The TPT path is unconditionally stable, so it keeps the full range
  // and only the authentic topology is held inside the stable k region.
  const uint8_t res = uint8_t(clamp01safe(resNorm) * 15.0) & 0x0F;
  const double fs = m_sampleRate > 0.0 ? m_sampleRate : 48000.0;
  constexpr double kPi = 3.14159265358979323846;
  const double hz = 20.0 * std::pow(18000.0 / 20.0, clamp01safe(cutoffNorm));
  double k = 2.0 * std::sin(kPi * std::min(hz, 0.45 * fs) / fs);
  if (m_dsp.filterQuality() == 0) {
    const double damping = 1.0 - double(res) / 16.0;
    k = std::min(k, (std::sqrt(damping * damping + 4.0) - damping) * 0.999);
  }
  const uint32_t cutoff = uint32_t(std::clamp(k, 0.0, 1.9999) * 32768.0) & 0xFFF0u;
  return {uint16_t(cutoff), res};
}

void Engine::refreshSoundingVoiceFilters() {
  for (int v = 0; v < Dsp::kVoices; ++v) {
    const double cutoffNorm = m_voiceFilterCutoffNorm[size_t(v)];
    if (!m_voiceActive[size_t(v)] || cutoffNorm < 0.0) continue;
    const FilterRegisters reg = filterRegisters(cutoffNorm, m_voiceFilterResNorm[size_t(v)]);
    m_dsp.retargetVoiceFilter(v, reg.cutoff, reg.resonance);
  }
}

void Engine::publishMeters() {
  for (size_t i = 0; i < m_meterAccum.size(); ++i) {
    auto& a = m_meterAccum[i];
    MixerMeter m;
    m.peakL = std::clamp(a.peakL, 0.0f, 4.0f);
    m.peakR = std::clamp(a.peakR, 0.0f, 4.0f);
    if (a.count > 0) {
      m.rmsL = std::clamp(float(std::sqrt(a.sumSqL / a.count)), 0.0f, 4.0f);
      m.rmsR = std::clamp(float(std::sqrt(a.sumSqR / a.count)), 0.0f, 4.0f);
      const double denom = std::sqrt(std::max(1e-12, a.sumLL * a.sumRR));
      // Correlation is undefined for silence; report coherent mono instead of 0.
      m.correlation = (a.sumLL < 1e-12 || a.sumRR < 1e-12)
                          ? 1.0f
                          : std::clamp(float(a.sumLR / denom), -1.0f, 1.0f);
    }
    m_meterSnapshot[i] = m;
    a = {};
  }
}

std::array<MixerMeter, 11> Engine::getMixerMeters() const {
  return m_meterSnapshot;
}

int Engine::getLatencySamples() const {
  // Latency comes from the output-stage FIR cascade; clean mode is a true
  // passthrough. Keep a single source of truth in OutputStage.
  return m_outputStage.latencySamples();
}

double Engine::getLatencyMs() const {
  return m_sampleRate > 0.0 ? (double(getLatencySamples()) * 1000.0 / m_sampleRate) : 0.0;
}

void Engine::setChannelInsertProcessor(ChannelInsertProcessor processor) {
  m_channelInsertProcessor = std::move(processor);
}

void Engine::syncChannelStrips() {
  auto syncOne = [this](ChannelStrip& s, const std::string& prefix, const MixerChannelState* ch) {
    s.setSampleRate(m_sampleRate);
    s.hpfHz = float(m_params.getReal(prefix + ".hpf"));
    s.loGainDb = float(m_params.getReal(prefix + ".loGain"));
    s.loFreq = float(m_params.getReal(prefix + ".loFreq"));
    s.lmGainDb = float(m_params.getReal(prefix + ".lmGain"));
    s.lmFreq = float(m_params.getReal(prefix + ".lmFreq"));
    s.hmGainDb = float(m_params.getReal(prefix + ".hmGain"));
    s.hmFreq = float(m_params.getReal(prefix + ".hmFreq"));
    s.hiGainDb = float(m_params.getReal(prefix + ".hiGain"));
    s.hiFreq = float(m_params.getReal(prefix + ".hiFreq"));
    s.drivePct = float(m_params.getReal(prefix + ".drive"));
    s.compThrDb = float(m_params.getReal(prefix + ".compThr"));
    s.compRatio = float(m_params.getReal(prefix + ".compRatio"));
    if (ch && ch->eqBypass) {
      s.hpfHz = 20.0f;
      s.loGainDb = s.lmGainDb = s.hmGainDb = s.hiGainDb = 0.0f;
    }
    // insertBypass only bypasses the insert chain (processChannelInserts);
    // the strip's own drive and compressor are part of the channel, not an
    // insert, so they stay in circuit.
  };
  static const char* ids[] = {"ch-1","ch-2","ch-3","ch-4","ch-5","ch-6","ch-7","ch-8"};
  for (int i = 0; i < 8; ++i) syncOne(m_channelStrips[size_t(i)], std::string("mix.") + ids[i], &m_mixer.channels[(size_t)i]);
  syncOne(m_masterStrip, "mix.master", &m_mixer.master);
}

void Engine::computeChannelSends(int channelIndex, int& sendDest, int& sendLevel,
                                 uint8_t& send2Dest, uint8_t& send2Level) const {
  sendDest = 15;
  sendLevel = 0;
  send2Dest = 0x0f;
  send2Level = 0;
  if (channelIndex < 0 || channelIndex > 7) return;
  const auto& mixCh = m_mixer.channels[(size_t)channelIndex];
  const float a = std::clamp(std::isfinite(mixCh.sendA) ? mixCh.sendA : 0.0f, 0.0f, 1.0f);
  const float b = std::clamp(std::isfinite(mixCh.sendB) ? mixCh.sendB : 0.0f, 0.0f, 1.0f);
  if (a > 0.0f || b > 0.0f) {
    // Aux A -> DSP bus 0 (dest 5 via remap), Aux B -> DSP bus 1 (dest 1 via remap).
    sendDest = 5;
    sendLevel = int(std::lround(a * 255.0f));
    send2Dest = 1;
    send2Level = uint8_t(std::clamp(int(std::lround(b * 255.0f)), 0, 255));
  } else {
    sendDest = std::clamp(mixCh.sendDest, 0, 15);
    sendLevel = std::clamp(mixCh.sendLevel, 0, 255);
  }
}

void Engine::syncVoiceSends() {
  // Sends are stored per voice by the DSP. Refresh active voices each block so
  // moving an aux send affects notes that are already sounding. Muted/soloed-out
  // channels also stop feeding the aux buses.
  bool anySolo = false;
  for (const auto& c : m_mixer.channels) anySolo = anySolo || c.solo;
  for (int v = 0; v < Dsp::kVoices; ++v) {
    if (!m_voiceActive[(size_t)v]) continue;
    const int ch = m_voiceChannel[(size_t)v];
    if (ch < 0 || ch > 7) continue;
    const auto& mc = m_mixer.channels[(size_t)ch];
    if (mc.mute || (anySolo && !mc.solo)) {
      m_dsp.setVoiceSends(v, 15, 0, 0x0f, 0);
      continue;
    }
    int sendDest = 15, sendLevel = 0;
    uint8_t send2Dest = 0x0f, send2Level = 0;
    computeChannelSends(ch, sendDest, sendLevel, send2Dest, send2Level);
    m_dsp.setVoiceSends(v, uint8_t(sendDest), uint8_t(sendLevel), send2Dest, send2Level);
  }
}

void Engine::processChannelInserts(int channelIndex, float* interleavedStereo, int frames) {
  if (channelIndex < 0 || channelIndex > 7 || interleavedStereo == nullptr || frames <= 0) return;
  const auto& mc = m_mixer.channels[(size_t)channelIndex];
  if (mc.insertBypass) return;
  for (size_t slotIndex = 0; slotIndex < mc.inserts.size(); ++slotIndex) {
    const auto& slot = mc.inserts[slotIndex];
    if (!slot.enabled || slot.type.empty() || slot.type == "none") continue;
    auto& st = m_insertState[(size_t)channelIndex][slotIndex];
    if (slot.type == "comp") {
      const double thrDb = m_params.getReal("fx.comp.threshold");
      const double ratio = std::max(1.0, m_params.getReal("fx.comp.ratio"));
      const double attack = std::max(0.01, m_params.getReal("fx.comp.attack"));
      const double release = std::max(1.0, m_params.getReal("fx.comp.release"));
      const float thr = float(std::pow(10.0, thrDb / 20.0));
      const float att = float(std::exp(-1.0 / (attack * 0.001 * m_sampleRate)));
      const float rel = float(std::exp(-1.0 / (release * 0.001 * m_sampleRate)));
      for (int i = 0; i < frames; ++i) {
        float& l = interleavedStereo[i * 2];
        float& r = interleavedStereo[i * 2 + 1];
        const float peak = std::max(std::abs(l), std::abs(r));
        const float coef = peak > st.compEnv ? att : rel;
        st.compEnv = coef * st.compEnv + (1.0f - coef) * peak;
        if (st.compEnv > thr && st.compEnv > 1e-6f) {
          const float gain = float(std::pow(double(thr / st.compEnv), 1.0 - 1.0 / ratio));
          l *= gain; r *= gain;
        }
      }
    } else if (slot.type == "sat") {
      const float drive = 1.0f + float(m_params.getReal("fx.sat.drive")) / 100.0f * 9.0f;
      const float mix = float(std::clamp(m_params.getReal("fx.sat.mix") / 100.0, 0.0, 1.0));
      const float norm = std::max(1e-6f, float(std::tanh(double(drive))));
      for (int i = 0; i < frames; ++i) {
        const float l = interleavedStereo[i * 2];
        const float r = interleavedStereo[i * 2 + 1];
        const float sl = float(std::tanh(double(l) * drive)) / norm;
        const float sr = float(std::tanh(double(r) * drive)) / norm;
        interleavedStereo[i * 2] = l * (1.0f - mix) + sl * mix;
        interleavedStereo[i * 2 + 1] = r * (1.0f - mix) + sr * mix;
      }
    } else if (slot.type == "crush") {
      const float bits = float(std::clamp(m_params.getReal("fx.crush.bits"), 4.0, 16.0));
      const int rate = std::max(1, int(std::lround(m_params.getReal("fx.crush.rate"))));
      const float mix = float(std::clamp(m_params.getReal("fx.crush.mix") / 100.0, 0.0, 1.0));
      const float levels = std::pow(2.0f, bits) * 0.5f;
      for (int i = 0; i < frames; ++i) {
        if (st.crushCounter <= 0) {
          st.holdL = interleavedStereo[i * 2];
          st.holdR = interleavedStereo[i * 2 + 1];
          st.crushCounter = rate;
        } else {
          --st.crushCounter;
        }
        const float ql = std::round(st.holdL * levels) / levels;
        const float qr = std::round(st.holdR * levels) / levels;
        interleavedStereo[i * 2] = interleavedStereo[i * 2] * (1.0f - mix) + ql * mix;
        interleavedStereo[i * 2 + 1] = interleavedStereo[i * 2 + 1] * (1.0f - mix) + qr * mix;
      }
    }
  }
}

void Engine::processFxBus(FxBusState& fx, float& l, float& r) {
  for (int i = 0; i < fx.slotCount; ++i) {
    const auto& slot = fx.slots[(size_t)i];
    if (slot.bypass) continue;
    if (slot.type == "comp") {
      const double thrDb = m_params.getReal("fx.comp.threshold");
      const double ratio = std::max(1.0, m_params.getReal("fx.comp.ratio"));
      const double attack = std::max(0.01, m_params.getReal("fx.comp.attack"));
      const double release = std::max(1.0, m_params.getReal("fx.comp.release"));
      const float thr = float(std::pow(10.0, thrDb / 20.0));
      const float peak = std::max(std::abs(l), std::abs(r));
      const float coef = peak > fx.compEnv
          ? float(std::exp(-1.0 / (attack * 0.001 * m_sampleRate)))
          : float(std::exp(-1.0 / (release * 0.001 * m_sampleRate)));
      fx.compEnv = coef * fx.compEnv + (1.0f - coef) * peak;
      if (fx.compEnv > thr && fx.compEnv > 1e-6f) {
        const float gain = float(std::pow(double(thr / fx.compEnv), 1.0 - 1.0 / ratio));
        l *= gain;
        r *= gain;
      }
    } else if (slot.type == "sat") {
      const float drive = 1.0f + float(m_params.getReal("fx.sat.drive")) / 100.0f * 9.0f;
      const float mix = float(std::clamp(m_params.getReal("fx.sat.mix") / 100.0, 0.0, 1.0));
      const float norm = float(std::tanh(double(drive)));
      const float sl = float(std::tanh(double(l) * drive)) / std::max(1e-6f, norm);
      const float sr = float(std::tanh(double(r) * drive)) / std::max(1e-6f, norm);
      l = l * (1.0f - mix) + sl * mix;
      r = r * (1.0f - mix) + sr * mix;
    } else if (slot.type == "eq") {
      const double db = (m_params.getReal("fx.eq.low") + m_params.getReal("fx.eq.mid") + m_params.getReal("fx.eq.high")) / 3.0;
      const float g = float(std::pow(10.0, db / 20.0));
      l *= g;
      r *= g;
    } else if (slot.type == "filter") {
      const double cutoff = std::clamp(m_params.getReal("fx.filter.cutoff"), 20.0, 18000.0);
      const float alpha = float(1.0 - std::exp(-2.0 * 3.141592653589793 * cutoff / std::max(1.0, m_sampleRate)));
      fx.filterL += alpha * (l - fx.filterL);
      fx.filterR += alpha * (r - fx.filterR);
      l = fx.filterL;
      r = fx.filterR;
    } else if (slot.type == "crush") {
      const int bits = std::clamp(int(std::lround(m_params.getReal("fx.crush.bits"))), 4, 16);
      const int rate = std::clamp(int(std::lround(m_params.getReal("fx.crush.rate"))), 1, 32);
      const float mix = float(std::clamp(m_params.getReal("fx.crush.mix") / 100.0, 0.0, 1.0));
      if (fx.crushCounter++ % rate == 0) { fx.holdL = l; fx.holdR = r; }
      const float steps = float(1 << (bits - 1));
      const float cl = std::round(fx.holdL * steps) / steps;
      const float cr = std::round(fx.holdR * steps) / steps;
      l = l * (1.0f - mix) + cl * mix;
      r = r * (1.0f - mix) + cr * mix;
    } else if (slot.type == "limiter") {
      const float ceiling = float(std::pow(10.0, m_params.getReal("fx.limiter.ceiling") / 20.0));
      l = std::clamp(l, -ceiling, ceiling);
      r = std::clamp(r, -ceiling, ceiling);
    } else if (slot.type == "delay") {
      const int size = int(fx.delayL.size());
      const int timeSamples = std::clamp(int(std::lround(m_params.getReal("fx.delay.time") * m_sampleRate / 1000.0)), 1, size - 1);
      const int readPos = (fx.delayPos - timeSamples + size) % size;
      const float dl = fx.delayL[(size_t)readPos];
      const float dr = fx.delayR[(size_t)readPos];
      const float feedback = float(std::clamp(m_params.getReal("fx.delay.feedback") / 100.0, 0.0, 0.95));
      const float mix = float(std::clamp(m_params.getReal("fx.delay.mix") / 100.0, 0.0, 1.0));
      const float width = float(std::clamp(m_params.getReal("fx.delay.width") / 100.0, 0.0, 1.0));
      fx.delayL[(size_t)fx.delayPos] = l + dr * feedback;
      fx.delayR[(size_t)fx.delayPos] = r + dl * feedback;
      l = l * (1.0f - mix) + dl * mix * width;
      r = r * (1.0f - mix) + dr * mix * width;
      fx.delayPos = (fx.delayPos + 1) % size;
    } else if (slot.type == "chorus") {
      const float rate = float(std::clamp(m_params.getReal("fx.chorus.rate"), 0.05, 5.0));
      const float depth = float(std::clamp(m_params.getReal("fx.chorus.depth") / 100.0, 0.0, 1.0));
      const float mix = float(std::clamp(m_params.getReal("fx.chorus.mix") / 100.0, 0.0, 1.0));
      const int size = int(fx.chorusL.size());
      fx.chorusL[(size_t)fx.chorusPos] = l;
      fx.chorusR[(size_t)fx.chorusPos] = r;
      const float phase = fx.chorusPhase;
      const float lfoL = 0.5f + 0.5f * std::sin(phase);
      const float lfoR = 0.5f + 0.5f * std::sin(phase + 1.5707963f);
      const float base = float(0.012 * m_sampleRate);
      const float mod = float(0.008 * m_sampleRate) * depth;
      auto tap = [&](const std::array<float, 4096>& buf, float delaySamples) {
        float d = std::clamp(delaySamples, 1.0f, float(size - 2));
        int i0 = (fx.chorusPos - int(d) + size) % size;
        int i1 = (i0 - 1 + size) % size;
        float frac = d - std::floor(d);
        return buf[(size_t)i0] * (1.0f - frac) + buf[(size_t)i1] * frac;
      };
      const float cl = tap(fx.chorusL, base + mod * lfoL);
      const float cr = tap(fx.chorusR, base + mod * lfoR);
      l = l * (1.0f - mix) + cl * mix;
      r = r * (1.0f - mix) + cr * mix;
      fx.chorusPos = (fx.chorusPos + 1) % size;
      fx.chorusPhase += float(2.0 * 3.141592653589793 * rate / std::max(1.0, m_sampleRate));
      if (fx.chorusPhase > 6.283185307179586f) fx.chorusPhase -= 6.283185307179586f;
    } else if (slot.type == "phaser") {
      const float rate = float(std::clamp(m_params.getReal("fx.phaser.rate"), 0.05, 5.0));
      const float depth = float(std::clamp(m_params.getReal("fx.phaser.depth") / 100.0, 0.0, 1.0));
      const float feedback = float(std::clamp(m_params.getReal("fx.phaser.feedback") / 100.0, 0.0, 0.95));
      const float lfo = 0.5f + 0.5f * std::sin(fx.phaserPhase);
      const float minA = 0.2f, maxA = 0.95f;
      const float a = minA + (maxA - minA) * lfo * depth;
      float inL = l + fx.phaserL.back() * feedback;
      float inR = r + fx.phaserR.back() * feedback;
      for (int s = 0; s < 4; ++s) {
        float yL = -a * inL + fx.phaserL[(size_t)s];
        fx.phaserL[(size_t)s] = inL + a * yL;
        inL = yL;
        float yR = -a * inR + fx.phaserR[(size_t)s];
        fx.phaserR[(size_t)s] = inR + a * yR;
        inR = yR;
      }
      const float mix = 0.5f; // phaser is traditionally wet/dry blend
      l = l * (1.0f - mix) + inL * mix;
      r = r * (1.0f - mix) + inR * mix;
      fx.phaserPhase += float(2.0 * 3.141592653589793 * rate / std::max(1.0, m_sampleRate));
      if (fx.phaserPhase > 6.283185307179586f) fx.phaserPhase -= 6.283185307179586f;
    } else if (slot.type == "reverb") {
      const float sizeP = float(std::clamp(m_params.getReal("fx.reverb.size") / 100.0, 0.0, 1.0));
      const float decayS = float(std::clamp(m_params.getReal("fx.reverb.decay"), 0.2, 10.0));
      const float mix = float(std::clamp(m_params.getReal("fx.reverb.mix") / 100.0, 0.0, 1.0));
      const float sr = float(std::max(1.0, m_sampleRate));
      const int combLens[kFxCombCount] = {
        std::clamp(int((0.0297f + 0.02f * sizeP) * sr), 1, 4095),
        std::clamp(int((0.0371f + 0.02f * sizeP) * sr), 1, 4095),
        std::clamp(int((0.0411f + 0.02f * sizeP) * sr), 1, 4095),
        std::clamp(int((0.0437f + 0.02f * sizeP) * sr), 1, 4095)
      };
      const int allpassLens[kFxAllpassCount] = {
        std::clamp(int(0.0050f * sr), 1, 2047),
        std::clamp(int(0.0017f * sr), 1, 2047)
      };
      auto combProcess = [&](FxComb& c, int len, float in) {
        const int idx = c.pos % len;
        float out = c.buf[(size_t)idx];
        c.filter = out * 0.2f + c.filter * 0.8f; // damping
        const float fb = std::pow(0.001f, float(len) / sr / std::max(0.1f, decayS));
        c.buf[(size_t)idx] = in + c.filter * std::clamp(fb, 0.0f, 0.98f);
        c.pos = (idx + 1) % len;
        return out;
      };
      auto allpassProcess = [&](FxAllpass& a, int len, float in) {
        const int idx = a.pos % len;
        float bufOut = a.buf[(size_t)idx];
        const float g = 0.5f;
        float out = -in + bufOut;
        a.buf[(size_t)idx] = in + bufOut * g;
        a.pos = (idx + 1) % len;
        return out;
      };
      const float inMono = (l + r) * 0.5f * 0.25f;
      float outL = 0.0f, outR = 0.0f;
      for (int c = 0; c < kFxCombCount; ++c) {
        outL += combProcess(fx.combL[(size_t)c], combLens[c], inMono);
        outR += combProcess(fx.combR[(size_t)c], std::clamp(combLens[c] + 23, 1, 4095), inMono);
      }
      for (int a = 0; a < kFxAllpassCount; ++a) {
        outL = allpassProcess(fx.allpassL[(size_t)a], allpassLens[a], outL);
        outR = allpassProcess(fx.allpassR[(size_t)a], std::clamp(allpassLens[a] + 13, 1, 2047), outR);
      }
      l = l * (1.0f - mix) + std::clamp(outL, -2.0f, 2.0f) * mix;
      r = r * (1.0f - mix) + std::clamp(outR, -2.0f, 2.0f) * mix;
    }
  }
}

void Engine::clearSamples() {
  releaseAll();
  m_slots.clear();
  m_currentSlot = -1;
  m_sample.reset();
  m_slices.clear();
  m_sampleChannels = 0;
  m_sampleUndoStack.clear();
  m_sampleRedoStack.clear();
  m_waveCursorWords = 0;
  m_project.sampleId.clear();
  for (int i = 0; i < 128; ++i) {
    m_padSlice[(size_t)i] = PadMapping{};
    m_padState[(size_t)i] = PadState{};
    m_padProgram[(size_t)i] = PadProgram{};
  }
  m_padLoop.fill(false);
  m_padLayerCycle.fill(0);
  m_noteRepeatHeld.fill(false);
  m_noteRepeatVel.fill(0);
  m_transportWasPlaying = false;
  m_pendingNoteOffs.clear();
  m_midiOut.clear();
  for (auto& c : m_sequencerActiveNoteCount) c.store(0, std::memory_order_relaxed);
  { SequencerPlaybackEvent tmp; while (m_sequencerPlaybackEvents.tryPop(tmp)) {} }
  updateMemory();
}

bool Engine::loadSample(const std::string& path, std::string* error) {
  DecodedAudio audio;
  std::string audioErr;
  if (decodeAudioFile(path, audio, &audioErr)) {
    const std::string name = path.substr(path.find_last_of("/\\") + 1);
    if (!loadDecoded(audio, name, error)) return false;
    if (m_currentSlot >= 0 && m_currentSlot < int(m_slots.size()))
      m_slots[size_t(m_currentSlot)].sourcePath = path;
    return true;
  }
  std::string importErr;
  if (importFile(path, &importErr)) return true;
  if (error) *error = importErr.empty() ? audioErr : (audioErr + "; " + importErr);
  return false;
}

bool Engine::exportSampleDecoded(int slotIndex, DecodedAudio& out) const {
  if (slotIndex < 0 || slotIndex >= int(m_slots.size())) return false;
  const auto& slot = m_slots[size_t(slotIndex)];
  const uint16_t ch = std::max<uint16_t>(1, slot.info.channels);
  const uint32_t frames = slot.info.frames;
  if (frames == 0) return false;
  out.sampleRate = slot.info.sampleRate ? slot.info.sampleRate : uint32_t(m_sampleRate);
  out.channels = ch;
  out.frames = frames;
  out.samples.assign(size_t(frames) * ch, 0.0f);
  const uint8_t* wave = m_dsp.waveData();
  for (uint32_t i = 0; i < frames; ++i) {
    for (uint16_t c = 0; c < ch; ++c) {
      const uint32_t word = slot.waveBaseWords + i * ch + c;
      const size_t byte = size_t(word) * 2;
      if (byte + 1 >= Dsp::kWaveBytes) { out.samples[size_t(i) * ch + c] = 0.0f; continue; }
      const int16_t s = int16_t(uint16_t(wave[byte]) | (uint16_t(wave[byte + 1]) << 8));
      out.samples[size_t(i) * ch + c] = float(s) / 32768.0f;
    }
  }
  return true;
}

bool Engine::loadSampleFromMemory(const uint8_t* data, size_t size, const std::string& name,
                                  std::string* error) {
  DecodedAudio audio;
  if (!decodeAudio(data, size, name, audio, error)) return false;
  return loadDecoded(audio, name, error);
}

bool Engine::replaceSampleFromMemory(int slotIndex, const uint8_t* data, size_t size, const std::string& name,
                                     std::string* error) {
  DecodedAudio audio;
  if (!decodeAudio(data, size, name, audio, error)) return false;
  if (slotIndex < 0 || slotIndex >= int(m_slots.size())) return loadDecoded(audio, name, error);
  auto& slot = m_slots[size_t(slotIndex)];
  const uint16_t channels = audio.channels >= 2 ? 2 : 1;
  // 64-bit math: a huge/truncated frame count must not wrap and overflow wave RAM.
  const uint64_t frames64 = audio.frames;
  const uint64_t newFrames64 = frames64;
  const uint64_t newWords64 = newFrames64 * uint64_t(channels);
  const uint64_t required64 = newWords64 + 16u;
  const uint64_t capacityWords = uint64_t(Dsp::kWaveBytes / 2);
  const uint32_t oldWords = slot.info.frames * uint32_t(slot.info.channels);
  if (newFrames64 > 0xffffffffull || newWords64 > capacityWords || required64 > capacityWords) {
    if (error) *error = "sample exceeds DSP wave RAM";
    return false;
  }
  // Source buffer must hold frames * source channels.
  if (uint64_t(audio.samples.size()) < frames64 * uint64_t(audio.channels == 0 ? 1 : audio.channels)) {
    if (error) *error = "decoded sample buffer smaller than declared frames*channels";
    return false;
  }
  const uint32_t newFrames = uint32_t(newFrames64);
  const uint32_t newWords = uint32_t(newWords64);

  const uint64_t oldBytes = uint64_t(slot.info.frames) * slot.info.channels * 2;
  const uint64_t newBytes = newWords64 * 2u;
  const uint64_t liveWithoutOld = (m_memory.liveBytes >= oldBytes) ? (m_memory.liveBytes - oldBytes) : 0;
  if (liveWithoutOld + newBytes > m_memory.liveCap) {
    if (error) *error = "sample exceeds live memory budget";
    return false;
  }

  const bool canReuse = newWords <= oldWords;
  uint32_t waveBase = slot.waveBaseWords;
  if (!canReuse) {
    if (uint64_t(m_waveCursorWords) + required64 > capacityWords) {
      compactWaveMemory();
    }
    if (uint64_t(m_waveCursorWords) + required64 > capacityWords) {
      if (error) *error = "DSP wave RAM fragmented/full; cannot allocate sample";
      return false;
    }
    waveBase = m_waveCursorWords;
    m_waveCursorWords = uint32_t((uint64_t(m_waveCursorWords) + required64) & ~0x0full);
  }

  uint8_t* wave = m_dsp.waveData();
  // Bound the clear region to the wave RAM actually available.
  {
    const size_t baseByte = size_t(waveBase) * 2;
    const size_t want = size_t(newWords) * 2; // clear only this sample, never adjacent samples' padding
    const size_t avail = (baseByte < Dsp::kWaveBytes) ? (Dsp::kWaveBytes - baseByte) : 0;
    std::memset(wave + baseByte, 0, want < avail ? want : avail);
  }
  for (uint64_t i = 0; i < frames64; i++) {
    for (uint16_t ch = 0; ch < channels; ch++) {
      const size_t srcIndex = size_t(i * uint64_t(audio.channels) + (audio.channels == 1 ? 0 : ch));
      float src = audio.samples[srcIndex];
      const int32_t s = floatToPcm16(src);  // scrub NaN/Inf, preserve full PCM16 range
      const uint64_t word = uint64_t(waveBase) + i * uint64_t(channels) + ch;
      const size_t byte = size_t(word) * 2;
      if (byte + 1 < Dsp::kWaveBytes) { wave[byte] = uint8_t(uint32_t(s) & 0xffu); wave[byte + 1] = uint8_t((uint32_t(s) >> 8) & 0xffu); }
    }
  }

  const uint32_t oldFrames = slot.info.frames;

  slot.waveBaseWords = waveBase;
  slot.info.frames = newFrames;
  slot.info.channels = channels;
  slot.info.sampleRate = audio.sampleRate;
  slot.info.name = name;
  slot.info.id = name;
  m_memory.liveBytes = liveWithoutOld + newBytes;

  // Remap slices proportionally when sample length changes; clamp when only metadata differs.
  if (slot.slices.empty()) slot.slices.push_back(Slice{0, 0, newFrames, 1.0f});
  else if (oldFrames > 0 && oldFrames != newFrames) {
    for (auto& sl : slot.slices) {
      if (!std::isfinite(sl.confidence)) sl.confidence = 0.0f;
      sl.startFrame = std::min(sl.startFrame, oldFrames);
      sl.endFrame = std::min(std::max(sl.endFrame, sl.startFrame), oldFrames);
      const double s = double(sl.startFrame) / double(oldFrames);
      const double e = double(sl.endFrame) / double(oldFrames);
      sl.startFrame = uint32_t(std::clamp(std::llround(s * double(newFrames)), 0LL, (long long)(newFrames > 0 ? newFrames - 1 : 0)));
      sl.endFrame = uint32_t(std::clamp(std::llround(e * double(newFrames)), (long long)sl.startFrame + 1, (long long)newFrames));
    }
  } else {
    for (auto& sl : slot.slices) {
      if (!std::isfinite(sl.confidence)) sl.confidence = 0.0f;
      sl.startFrame = std::min<uint32_t>(sl.startFrame, newFrames > 0 ? newFrames - 1 : 0);
      sl.endFrame = std::clamp<uint32_t>(sl.endFrame, sl.startFrame + 1, newFrames);
    }
  }
  if (!slot.slices.empty()) { slot.slices.front().startFrame = 0; slot.slices.back().endFrame = newFrames; }

  if (m_currentSlot == slotIndex) {
    m_sample = slot.info;
    m_slices = slot.slices;
    m_sampleChannels = channels;
  }
  return true;
}

bool Engine::compactWaveMemory() {
  struct Entry { size_t idx; uint32_t oldBase; uint32_t words; };
  std::vector<Entry> entries;
  entries.reserve(m_slots.size());
  for (size_t i = 0; i < m_slots.size(); ++i) {
    const auto& s = m_slots[i];
    const uint32_t words = uint32_t(s.info.frames) * uint32_t(std::max<uint16_t>(1, s.info.channels));
    if (words == 0) continue;
    entries.push_back({i, s.waveBaseWords, words});
  }
  std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.oldBase < b.oldBase; });

  uint8_t* wave = m_dsp.waveData();
  const uint32_t capWords = Dsp::kWaveBytes / 2;
  uint32_t cursor = 0;
  for (const auto& e : entries) {
    auto& slot = m_slots[e.idx];
    const uint32_t bytes = e.words * 2;
    const uint32_t newBase = cursor;
    if (newBase + e.words > capWords) return false;
    if (newBase != e.oldBase) {
      std::memmove(wave + size_t(newBase) * 2, wave + size_t(e.oldBase) * 2, bytes);
      const int32_t delta = int32_t(newBase) - int32_t(e.oldBase);
      for (int v = 0; v < Dsp::kVoices; ++v) {
        if (!m_voiceActive[size_t(v)] || m_voiceSlot[size_t(v)] != int(e.idx)) continue;
        m_voiceStartWord[size_t(v)] = uint32_t(int32_t(m_voiceStartWord[size_t(v)]) + delta);
        m_voiceEndWord[size_t(v)] = uint32_t(int32_t(m_voiceEndWord[size_t(v)]) + delta);
        writeVoiceRegister(uint8_t(v), 0, uint64_t(m_voiceStartWord[size_t(v)]) << 12);
        writeVoiceRegister(uint8_t(v), 1, (uint64_t(m_voiceEndWord[size_t(v)]) << 12) | uint64_t(m_voiceStep[size_t(v)] & 0xffff));
      }
    }
    slot.waveBaseWords = newBase;
    cursor = (newBase + e.words + 0x0Fu) & ~0x0Fu;
  }
  m_waveCursorWords = cursor;
  return true;
}

bool Engine::loadDecoded(const DecodedAudio& audio, const std::string& name, std::string* error) {
  if (audio.channels == 0 || audio.frames == 0) {
    if (error) *error = "empty audio";
    return false;
  }
  if (m_slots.size() >= m_memory.slotsCap) {
    if (error) *error = "sample slot limit reached";
    return false;
  }

  const uint16_t channels = audio.channels >= 2 ? 2 : 1;
  // 64-bit math throughout: a malformed/huge DecodedAudio must not wrap the
  // word count and turn into a heap out-of-bounds write into the wave RAM.
  const uint64_t frames = audio.frames;
  const uint64_t words = frames * uint64_t(channels);
  const uint64_t required = words + 16u;
  const uint64_t capacityWords = uint64_t(Dsp::kWaveBytes / 2);
  if (words > capacityWords || required > capacityWords) {
    if (error) *error = "sample exceeds DSP wave RAM";
    return false;
  }
  // The interleaved source buffer must actually contain frames * source channels.
  // (channels==0 is rejected above.) Otherwise the reads below run off the end.
  if (uint64_t(audio.samples.size()) < frames * uint64_t(audio.channels)) {
    if (error) *error = "decoded sample buffer smaller than declared frames*channels";
    return false;
  }
  if (m_memory.liveBytes + words * 2ull > m_memory.liveCap) {
    if (error) *error = "sample exceeds live memory budget";
    return false;
  }

  if (uint64_t(m_waveCursorWords) + required > capacityWords) {
    compactWaveMemory();
  }
  if (uint64_t(m_waveCursorWords) + required > capacityWords) {
    if (error) *error = "DSP wave RAM fragmented/full; cannot allocate sample";
    return false;
  }
  const uint32_t waveBase = m_waveCursorWords;
  m_waveCursorWords = uint32_t((uint64_t(m_waveCursorWords) + required) & ~0x0full);

  uint8_t* wave = m_dsp.waveData();
  std::memset(wave + size_t(waveBase) * 2, 0, size_t(words) * 2); // actual samples, not padding
  for (uint64_t i = 0; i < frames; i++) {
    for (uint16_t ch = 0; ch < channels; ch++) {
      const size_t srcIndex = size_t(i * uint64_t(audio.channels) + (audio.channels == 1 ? 0 : ch));
      float src = audio.samples[srcIndex];
      const int32_t s = floatToPcm16(src);  // scrub NaN/Inf, preserve full PCM16 range
      const uint64_t word = uint64_t(waveBase) + i * uint64_t(channels) + ch;
      // Hard bound check before writing (defence in depth beyond capacity math).
      if ((word * 2ull + 1ull) >= uint64_t(Dsp::kWaveBytes)) break;
      wave[word * 2ull] = uint8_t(uint32_t(s) & 0xffu);
      wave[word * 2ull + 1ull] = uint8_t((uint32_t(s) >> 8) & 0xffu);
    }
  }

  SampleInfo info;
  info.id = name;
  info.name = name;
  info.frames = uint32_t(audio.frames);
  info.channels = channels;
  info.sampleRate = audio.sampleRate;

  SampleSlot slot;
  slot.info = info;
  slot.waveBaseWords = waveBase;
  slot.slices.push_back(Slice{0, 0, info.frames, 1.0f});
  m_slots.push_back(std::move(slot));
  m_currentSlot = int(m_slots.size()) - 1;
  m_sampleUndoStack.clear();
  m_sampleRedoStack.clear();
  m_sampleChannels = channels;
  m_sample = info;
  m_slices = m_slots.back().slices;
  m_project.sampleId = info.id;
  updateMemory();
  return true;
}

static std::string fileExtLower(const std::string& path) {
  auto dot = path.find_last_of('.');
  std::string ext = (dot == std::string::npos) ? std::string() : path.substr(dot);
  for (auto& c : ext) c = char(std::tolower((unsigned char)c));
  return ext;
}
static std::string baseName(const std::string& path) {
  const auto p = path.find_last_of("/\\");
  return (p == std::string::npos) ? path : path.substr(p + 1);
}
static std::string dirName(const std::string& path) {
  const auto p = path.find_last_of("/\\");
  return (p == std::string::npos) ? std::string() : path.substr(0, p);
}
static std::string joinPath(const std::string& a, const std::string& b) {
  if (a.empty()) return b;
  if (b.empty()) return a;
  const char c = a.back();
  if (c == '/' || c == '\\') return a + b;
  return a + "\\" + b;
}
static bool readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  f.seekg(0, std::ios::end);
  const auto sz = f.tellg();
  if (sz < 0) return false;
  out.resize((size_t)sz);
  f.seekg(0, std::ios::beg);
  if (sz > 0) f.read(reinterpret_cast<char*>(out.data()), sz);
  return bool(f);
}
static std::string readFileText(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return {};
  std::ostringstream ss; ss << f.rdbuf();
  return ss.str();
}
static std::vector<std::string> xmlAllTagText(const std::string& xml, const std::string& tag) {
  std::vector<std::string> out;
  const std::string open = "<" + tag;
  const std::string close = "</" + tag + ">";
  size_t pos = 0;
  while (true) {
    auto p = xml.find(open, pos);
    if (p == std::string::npos) break;
    char after = (p + open.size() < xml.size()) ? xml[p + open.size()] : '\0';
    if (!(after == '>' || after == '/' || after == ' ' || after == '\t' || after == '\r' || after == '\n')) {
      pos = p + open.size();
      continue;
    }
    auto gt = xml.find('>', p);
    if (gt == std::string::npos) break;
    size_t contentStart = gt + 1;
    // handle self-closing <tag .../>
    bool selfClose = (gt > p && xml[gt - 1] == '/');
    if (selfClose) { pos = gt + 1; continue; }
    auto e = xml.find(close, contentStart);
    if (e == std::string::npos) { pos = contentStart; continue; }
    out.push_back(xml.substr(contentStart, e - contentStart));
    pos = e + close.size();
  }
  return out;
}
static std::string decodeXmlEntities(std::string s) {
  auto rep = [&](const char* from, const char* to) {
    std::string f(from); size_t p = 0;
    while ((p = s.find(f, p)) != std::string::npos) { s.replace(p, f.size(), to); p += std::strlen(to); }
  };
  rep("&amp;", "&"); rep("&lt;", "<"); rep("&gt;", ">"); rep("&quot;", "\""); rep("&apos;", "'");
  return s;
}
static std::string trimCopy(std::string r) {
  while (!r.empty() && (r.front()==' '||r.front()=='\t'||r.front()=='\r'||r.front()=='\n')) r.erase(r.begin());
  while (!r.empty() && (r.back()==' '||r.back()=='\t'||r.back()=='\r'||r.back()=='\n')) r.pop_back();
  r = decodeXmlEntities(std::move(r));
  if (r.rfind(".\\", 0) == 0) r = r.substr(2);
  for (auto& c : r) if (c == '/') c = '\\';
  return r;
}

static bool hasDotDotComponent(const std::filesystem::path& p) {
  for (const auto& component : p)
    if (component == std::filesystem::path("..")) return true;
  return false;
}

static bool hasSafeRelativeSyntax(const std::string& relative) {
  if (relative.empty() || relative.find('\0') != std::string::npos) return false;
  const std::filesystem::path p(relative);
  return !p.is_absolute() && !p.has_root_name() && !p.has_root_directory() && !hasDotDotComponent(p);
}

static bool pathContainsSymlink(const std::filesystem::path& p) {
  std::error_code ec;
  std::filesystem::path current;
  for (const auto& component : p) {
    current /= component;
    const auto st = std::filesystem::symlink_status(current, ec);
    ec.clear();
    if (st.type() == std::filesystem::file_type::symlink) return true;
  }
  return false;
}

static bool isCanonicalChild(const std::filesystem::path& root, const std::filesystem::path& child) {
  const auto rel = child.lexically_relative(root);
  if (rel.empty() || rel == std::filesystem::path(".")) return false;
  return !hasDotDotComponent(rel);
}

/** Resolve an untrusted project reference only when it names a regular file
    contained by `dir`. Canonical paths + explicit symlink rejection prevent
    absolute paths, traversal, symlinked files/directories and symlink escapes. */
static bool resolveContainedFile(const std::string& dir, const std::string& relative,
                                 std::string& full) {
  namespace fs = std::filesystem;
  if (!hasSafeRelativeSyntax(relative)) return false;
  const fs::path relPath(relative);

  std::error_code ec;
  fs::path root = dir.empty() ? fs::current_path(ec) : fs::absolute(fs::path(dir), ec);
  if (ec) return false;
  root = root.lexically_normal();
  const fs::path canonicalRoot = fs::canonical(root, ec);
  if (ec || !fs::is_directory(canonicalRoot, ec)) return false;
  ec.clear();

  const fs::path rawCandidate = (root / relPath).lexically_normal();
  if (pathContainsSymlink(rawCandidate)) return false;
  // The root itself must not be reached through a symlink either.
  if (pathContainsSymlink(root)) return false;

  const fs::path canonicalCandidate = fs::canonical(rawCandidate, ec);
  if (ec || !isCanonicalChild(canonicalRoot, canonicalCandidate)) return false;
  ec.clear();
  if (!fs::is_regular_file(canonicalCandidate, ec) || ec) return false;
  if (fs::is_symlink(fs::symlink_status(rawCandidate, ec))) return false;
  ec.clear();

  full = canonicalCandidate.string();
  return true;
}

static bool decodeFileToPrepared(const std::string& full, PreparedImportSample& out, std::string* err) {
  DecodedAudio audio;
  if (!decodeAudioFile(full, audio, err)) return false;
  out.name = baseName(full);
  out.sourcePath = full;
  out.sampleRate = audio.sampleRate;
  out.channels = audio.channels;
  out.interleaved = std::move(audio.samples);
  return true;
}

static bool resolveAndDecodeRef(const std::string& dir, std::string r, PreparedImportSample& out) {
  r = trimCopy(r);
  if (r.empty()) return false;
  const std::string fext = fileExtLower(r);
  std::vector<std::string> candidates;
  if (fext == ".wav" || fext == ".snd") candidates.push_back(r);
  else {
    candidates.push_back(r + ".WAV");
    candidates.push_back(r + ".wav");
    candidates.push_back(r + ".SND");
    candidates.push_back(r + ".snd");
  }
  for (const auto& c : candidates) {
    if (!hasSafeRelativeSyntax(c)) continue; // `..`, absolute and NUL refs never get a basename retry
    std::string full;
    // Primary lookup preserves contained subdirectories; fallback preserves the
    // historical "sample name next to project" behaviour. Both stay inside dir.
    if (resolveContainedFile(dir, c, full)) {
      std::string e;
      if (decodeFileToPrepared(full, out, &e)) return true;
    }
    if (resolveContainedFile(dir, baseName(c), full)) {
      std::string e;
      if (decodeFileToPrepared(full, out, &e)) return true;
    }
  }
  return false;
}

static void addPreparedIfNew(PreparedImport& imp, const PreparedImportSample& s) {
  for (const auto& x : imp.samples) {
    if (x.sourcePath == s.sourcePath && !s.sourcePath.empty()) return;
  }
  imp.samples.push_back(s);
}

static void extractEmbeddedWavs(const std::vector<uint8_t>& bytes, PreparedImport& imp, int maxCount = 128) {
  for (size_t i = 0; i + 12 < bytes.size() && (int)imp.samples.size() < maxCount; ++i) {
    if (bytes[i]=='R' && bytes[i+1]=='I' && bytes[i+2]=='F' && bytes[i+3]=='F' &&
        bytes[i+8]=='W' && bytes[i+9]=='A' && bytes[i+10]=='V' && bytes[i+11]=='E') {
      const uint32_t riffSize = uint32_t(bytes[i+4]) | (uint32_t(bytes[i+5])<<8) | (uint32_t(bytes[i+6])<<16) | (uint32_t(bytes[i+7])<<24);
      size_t total = size_t(riffSize) + 8;
      if (total < 12) { ++i; continue; }
      if (i + total > bytes.size()) total = bytes.size() - i;
      DecodedAudio audio; std::string err;
      if (decodeAudio(bytes.data() + i, total, "embedded.wav", audio, &err)) {
        PreparedImportSample s;
        s.name = "embedded_" + std::to_string(imp.samples.size()) + ".wav";
        s.sampleRate = audio.sampleRate; s.channels = audio.channels; s.interleaved = std::move(audio.samples);
        s.assignPad = (int)imp.samples.size() < 128 ? (int)imp.samples.size() : -1;
        addPreparedIfNew(imp, s);
        i += total - 1;
      }
    }
  }
}

static bool extractZip(const std::string& path, std::vector<std::pair<std::string, std::vector<uint8_t>>>& entries, std::string* err) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path src(path);
  if (!fs::exists(src, ec)) { if (err) *err = "ZIP file not found"; return false; }

  // Optional accelerated extraction. SECURITY: never go through a shell.
  // `std::system("...Expand-Archive '" + name + "'...")` let attacker-controlled
  // archive paths inject commands (cmd.exe %VAR%/!VAR! expansion + PowerShell
  // quote breakout). On Windows we spawn powershell.exe directly (no cmd.exe),
  // pass a *fixed* command, and hand paths through environment variables that
  // are read inside the script, never concatenated into it. Off-Windows we skip
  // external extraction entirely and use the in-process parser below.
  static std::atomic<uint64_t> s_importCounter{0};
  const auto tmpRoot = fs::temp_directory_path(ec)
      / ("mpc_import_" + std::to_string((uint64_t)std::hash<std::string>{}(path)) + "_"
         + std::to_string(s_importCounter.fetch_add(1, std::memory_order_relaxed)));
  fs::create_directories(tmpRoot, ec);
  if (ec) { if (err) *err = "cannot create temp dir for ZIP extraction"; return false; }

  bool ok = false;
#ifdef _WIN32
  {
    const std::string zipAbs = fs::absolute(src, ec).string();
    const std::string dest = tmpRoot.string();
    _putenv_s("MPC_ZIP_SRC", zipAbs.c_str());
    _putenv_s("MPC_ZIP_DEST", dest.c_str());
    const char* const argv[] = {
        "powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
        "Expand-Archive -LiteralPath $env:MPC_ZIP_SRC -DestinationPath $env:MPC_ZIP_DEST -Force",
        nullptr};
    const intptr_t rc = _spawnvp(_P_WAIT, "powershell.exe", argv);
    ok = (rc == 0);
  }
#else
  ok = false;  // no external extractor; in-process parser below
#endif
  if (!ok) {
    // Fallback: stored-only manual parse
    std::vector<uint8_t> z;
    if (readFileBytes(path, z) && z.size() >= 22) {
      size_t eocd = std::string::npos;
      for (size_t i = z.size() - 22; i + 22 <= z.size() && i < z.size(); --i) {
        if (z[i]=='P' && z[i+1]=='K' && z[i+2]==5 && z[i+3]==6) { eocd = i; break; }
        if (i == 0) break;
      }
      if (eocd != std::string::npos) {
        auto rd16z = [&](size_t o){ return uint16_t(z[o]) | (uint16_t(z[o+1])<<8); };
        auto rd32z = [&](size_t o){ return uint32_t(z[o]) | (uint32_t(z[o+1])<<8) | (uint32_t(z[o+2])<<16) | (uint32_t(z[o+3])<<24); };
        const uint32_t cdSize = rd32z(eocd + 12);
        const uint32_t cdOff  = rd32z(eocd + 16);
        size_t p2 = cdOff;
        while (p2 + 46 <= cdOff + cdSize && p2 + 46 <= z.size()) {
          if (!(z[p2]=='P' && z[p2+1]=='K' && z[p2+2]==1 && z[p2+3]==2)) break;
          const uint16_t method = rd16z(p2 + 10);
          const uint32_t compSize = rd32z(p2 + 20);
          const uint16_t nameLen = rd16z(p2 + 28);
          const uint16_t extraLen = rd16z(p2 + 30);
          const uint16_t commentLen = rd16z(p2 + 32);
          const uint32_t lfhOff = rd32z(p2 + 42);
          if (p2 + 46 + nameLen + extraLen + commentLen > z.size()) break;
          std::string name((const char*)&z[p2+46], (const char*)&z[p2+46+nameLen]);
          p2 += 46 + nameLen + extraLen + commentLen;
          if (!name.empty() && (name.back()=='/' || name.back()=='\\')) continue;
          // Reject traversal/absolute names (this parser never writes files, but
          // keep entry names safe for downstream resolution + honest reporting).
          if (name.find("..") != std::string::npos || name.find('\0') != std::string::npos ||
              name.size() >= 1 && (name[0]=='/' || name[0]=='\\') ||
              name.size() >= 2 && name[1]==':') continue;
          if (method != 0) { fs::remove_all(tmpRoot, ec); if (err) *err = "ZIP extraction failed and contains compressed entries"; return false; }
          if (lfhOff + 30 > z.size()) continue;
          const uint16_t lfhName = rd16z(lfhOff + 26);
          const uint16_t lfhExtra = rd16z(lfhOff + 28);
          const size_t dataOff = (size_t)lfhOff + 30 + lfhName + lfhExtra;
          if (dataOff + compSize > z.size()) continue;
          // Bound totals so a crafted archive can't exhaust memory.
          if (entries.size() >= 100000 || (size_t)compSize > (size_t(256) << 20)) continue;
          entries.push_back({name, std::vector<uint8_t>(z.begin()+dataOff, z.begin()+dataOff+compSize)});
        }
        ok = !entries.empty();
      }
    }
    if (!ok) { fs::remove_all(tmpRoot, ec); if (err) *err = "ZIP extraction failed"; return false; }
    return true;
  }

  // Read extracted files
  for (auto it = fs::recursive_directory_iterator(tmpRoot, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (ec) break;
    if (!it->is_regular_file(ec)) continue;
    std::vector<uint8_t> bytes;
    if (readFileBytes(it->path().string(), bytes)) {
      auto rel = fs::relative(it->path(), tmpRoot, ec);
      entries.push_back({rel.empty() ? it->path().filename().string() : rel.string(), std::move(bytes)});
    }
  }
  fs::remove_all(tmpRoot, ec);
  if (entries.empty()) { if (err) *err = "ZIP contained no readable files"; return false; }
  return true;
}

static PreparedImport prepareImportInternal(const Engine& eng, const std::string& path, std::unordered_set<std::string>& visited);

PreparedImport Engine::prepareImport(const std::string& path) const {
  std::unordered_set<std::string> visited;
  return prepareImportInternal(*this, path, visited);
}

static PreparedImport prepareImportInternal(const Engine& eng, const std::string& path, std::unordered_set<std::string>& visited) {
  PreparedImport imp;
  std::string canon = path;
  try { canon = std::filesystem::weakly_canonical(std::filesystem::path(path)).string(); } catch (const std::exception&) {}
  std::string canonLow = canon; for (auto& c : canonLow) c = char(std::tolower((unsigned char)c));
  if (!visited.insert(canonLow).second) { imp.error = "circular import detected"; return imp; }
  const std::string ext = fileExtLower(path);

  auto prepareAudio = [&](const std::string& p) {
    PreparedImportSample s; std::string e;
    if (decodeFileToPrepared(p, s, &e)) { addPreparedIfNew(imp, s); return true; }
    if (imp.error.empty()) imp.error = e;
    return false;
  };

  if (ext == ".wav" || ext == ".snd") {
    imp.ok = prepareAudio(path);
    if (!imp.ok && imp.error.empty()) imp.error = "failed to decode audio";
    return imp;
  }

  if (ext == ".xpj") {
    const std::string text = readFileText(path);
    if (text.empty()) { imp.error = "cannot read XPJ"; return imp; }
    const std::string dir = dirName(path);
    auto files = xmlAllTagText(text, "File");
    for (std::string f : files) {
      f = trimCopy(f);
      std::string full;
      if (!resolveContainedFile(dir, f, full)) continue; // project refs cannot escape their directory
      const std::string fext = fileExtLower(full);
      if (fext == ".xpm" || fext == ".wav" || fext == ".snd" || fext == ".pgm" || fext == ".aps" || fext == ".all" || fext == ".akp" || fext == ".zip") {
        PreparedImport sub = prepareImportInternal(eng, full, visited);
        for (auto& s : sub.samples) addPreparedIfNew(imp, s);
        if (!sub.ok && imp.error.empty()) imp.error = sub.error;
      }
    }
    imp.ok = !imp.samples.empty();
    if (!imp.ok && imp.error.empty()) imp.error = "no supported files found in XPJ";
    return imp;
  }

  if (ext == ".xpm") {
    const std::string text = readFileText(path);
    if (text.empty()) { imp.error = "cannot read XPM"; return imp; }
    const std::string dir = dirName(path);

    // Parse Instrument blocks: <Instrument number="N"> ... <Layer number="M"> ... <SampleName>...</SampleName>
    struct InstRef { int instNum = -1; std::string sample; };
    std::vector<InstRef> instRefs;
    size_t pos = 0;
    while (true) {
      auto ip = text.find("<Instrument", pos);
      if (ip == std::string::npos) break;
      // Avoid matching <Instruments> or other tags
      char after = (ip + 11 < text.size()) ? text[ip + 11] : '\0';
      if (!(after == ' ' || after == '\t' || after == '\r' || after == '\n' || after == '/' || after == '>')) { pos = ip + 11; continue; }
      auto tagEnd = text.find('>', ip);
      if (tagEnd == std::string::npos) break;
      std::string instTag = text.substr(ip, tagEnd - ip + 1);
      // parse number="N"
      int instNum = -1;
      {
        auto np = instTag.find("number=\"");
        if (np != std::string::npos) { np += 8; auto ne = instTag.find('"', np); if (ne != std::string::npos) try { instNum = std::stoi(instTag.substr(np, ne-np)); } catch (const std::exception&) {} }
      }
      auto instClose = text.find("</Instrument>", tagEnd);
      if (instClose == std::string::npos) { pos = tagEnd + 1; continue; }
      std::string instBody = text.substr(tagEnd + 1, instClose - (tagEnd + 1));
      // pick first non-empty layer SampleName
      std::string chosen;
      for (int ln = 1; ln <= 4 && chosen.empty(); ++ln) {
        std::string ltag = "<Layer number=\"" + std::to_string(ln) + "\">";
        auto lp = instBody.find(ltag);
        if (lp == std::string::npos) continue;
        auto le = instBody.find("</Layer>", lp);
        if (le == std::string::npos) continue;
        std::string lbody = instBody.substr(lp, le - lp);
        auto sn = lbody.find("<SampleName>");
        if (sn == std::string::npos) continue;
        sn += 12;
        auto sne = lbody.find("</SampleName>", sn);
        if (sne == std::string::npos) continue;
        std::string name = trimCopy(lbody.substr(sn, sne - sn));
        if (!name.empty()) chosen = name;
      }
      // fallback: any SampleName in instrument
      if (chosen.empty()) {
        auto names = xmlAllTagText(instBody, "SampleName");
        for (auto& n : names) { n = trimCopy(n); if (!n.empty()) { chosen = n; break; } }
      }
      if (!chosen.empty() && instNum > 0) instRefs.push_back({instNum, chosen});
      pos = instClose + 13;
    }

    std::vector<std::string> seen;
    if (!instRefs.empty()) {
      std::sort(instRefs.begin(), instRefs.end(), [](const InstRef& a, const InstRef& b){ return a.instNum < b.instNum; });
      for (const auto& ir : instRefs) {
        int pad = ir.instNum - 1;
        if (pad < 0 || pad >= 128) continue;
        std::string ref = trimCopy(ir.sample);
        std::string refLow = ref; for (auto& c : refLow) c = char(std::tolower((unsigned char)c));
        std::string refBase = baseName(refLow);
        std::string refNoExt = refBase.substr(0, refBase.find_last_of('.'));
        bool already = false;
        for (const auto& smp : imp.samples) {
          std::string bn = baseName(smp.sourcePath); for (auto& c : bn) c = char(std::tolower((unsigned char)c));
          std::string bnNoExt = bn.substr(0, bn.find_last_of('.'));
          if (bnNoExt == refNoExt) { already = true; break; }
        }
        if (already) continue;
        PreparedImportSample s;
        if (resolveAndDecodeRef(dir, ir.sample, s)) {
          s.assignPad = pad;
          addPreparedIfNew(imp, s);
        }
      }
      // Ensure pads are assigned even for deduped samples: re-resolve mapping
      std::vector<PreparedImportSample> aliases;
      for (const auto& ir : instRefs) {
        int pad = ir.instNum - 1;
        if (pad < 0 || pad >= 128) continue;
        std::string ref = trimCopy(ir.sample);
        std::string refLow = ref;
        for (auto& c : refLow) c = char(std::tolower((unsigned char)c));
        bool assigned = false;
        for (size_t si = 0; si < imp.samples.size(); ++si) {
          auto& smp = imp.samples[si];
          std::string bn = baseName(smp.sourcePath);
          std::string bnNoExt = bn.substr(0, bn.find_last_of('.'));
          std::string bnLow = bnNoExt;
          for (auto& c : bnLow) c = char(std::tolower((unsigned char)c));
          if (refLow == bnLow || refLow == bnLow + ".wav" || refLow == bnLow + ".snd") {
            if (smp.assignPad == pad) { assigned = true; break; }
            if (smp.assignPad < 0) { smp.assignPad = pad; assigned = true; break; }
            PreparedImportSample alias = smp;
            alias.assignPad = pad;
            aliases.push_back(std::move(alias));
            assigned = true;
            break;
          }
        }
        (void)assigned;
      }
      for (auto& a : aliases) imp.samples.push_back(std::move(a));
    }

    // Fallback: generic ref scan
    if (imp.samples.empty()) {
      std::vector<std::string> refs;
      for (const auto& t : xmlAllTagText(text, "File")) refs.push_back(t);
      for (const auto& t : xmlAllTagText(text, "SampleFile")) refs.push_back(t);
      for (const auto& t : xmlAllTagText(text, "SampleName")) refs.push_back(t);
      for (size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 4, ".WAV", 4) == 0 || text.compare(i, 4, ".wav", 4) == 0 ||
            text.compare(i, 4, ".SND", 4) == 0 || text.compare(i, 4, ".snd", 4) == 0) {
          size_t b = i;
          while (b > 0 && text[b-1] != '>' && text[b-1] != '"' && text[b-1] != '\'' && text[b-1] != '\n' && text[b-1] != '\r') --b;
          refs.push_back(text.substr(b, i + 4 - b));
        }
      }
      int pad = 0;
      for (const auto& r : refs) {
        std::string key = r; for (auto& c : key) c = char(std::tolower((unsigned char)c));
        bool dup=false; for (const auto& sv : seen) if (sv==key){dup=true;break;} if (dup) continue; seen.push_back(key);
        PreparedImportSample s;
        if (resolveAndDecodeRef(dir, r, s)) { s.assignPad = pad < 128 ? pad++ : -1; addPreparedIfNew(imp, s); }
        if (pad >= 128) break;
      }
    }

    imp.ok = !imp.samples.empty();
    if (!imp.ok && imp.error.empty()) imp.error = "no supported samples referenced by XPM";
    return imp;
  }

  if (ext == ".pgm") {
    std::vector<uint8_t> bytes;
    if (!readFileBytes(path, bytes)) { imp.error = "cannot read PGM"; return imp; }
    const std::string dir = dirName(path);
    std::string run;
    std::vector<std::string> names;
    for (size_t i = 0; i <= bytes.size(); ++i) {
      unsigned char c = (i < bytes.size()) ? bytes[i] : 0;
      if (i < bytes.size() && c >= 32 && c < 127) run.push_back(char(c));
      else {
        std::string low = run; for (auto& ch : low) ch = char(std::tolower((unsigned char)ch));
        if (low.size() >= 4 && (low.rfind(".wav")==low.size()-4 || low.rfind(".snd")==low.size()-4))
          names.push_back(baseName(run));
        run.clear();
      }
    }
    int pad = 0;
    for (const auto& n : names) {
      PreparedImportSample s;
      if (resolveAndDecodeRef(dir, n, s)) { s.assignPad = pad < 128 ? pad++ : -1; addPreparedIfNew(imp, s); }
    }
    imp.ok = !imp.samples.empty();
    if (!imp.ok && imp.error.empty()) imp.error = "PGM parsed but no loadable WAV/SND samples found next to it";
    return imp;
  }

  if (ext == ".aps" || ext == ".all") {
    std::vector<uint8_t> bytes;
    if (!readFileBytes(path, bytes)) { imp.error = "cannot read APS/ALL"; return imp; }
    const std::string dir = dirName(path);
    std::string run;
    std::vector<std::string> names;
    for (size_t i = 0; i <= bytes.size(); ++i) {
      unsigned char c = (i < bytes.size()) ? bytes[i] : 0;
      if (i < bytes.size() && c >= 32 && c < 127) run.push_back(char(c));
      else {
        std::string low = run; for (auto& ch : low) ch = char(std::tolower((unsigned char)ch));
        if (low.size() >= 4 && (low.rfind(".wav")==low.size()-4 || low.rfind(".snd")==low.size()-4 || low.rfind(".pgm")==low.size()-4))
          names.push_back(baseName(run));
        run.clear();
      }
    }
    int pad = 0;
    for (const auto& n : names) {
      const std::string nExt = fileExtLower(n);
      if (nExt == ".pgm") {
        std::string full;
        if (!resolveContainedFile(dir, n, full)) continue;
        PreparedImport sub = prepareImportInternal(eng, full, visited);
        for (auto& s : sub.samples) { if (s.assignPad < 0 && pad < 128) s.assignPad = pad++; addPreparedIfNew(imp, s); }
      } else {
        PreparedImportSample s;
        if (resolveAndDecodeRef(dir, n, s)) { s.assignPad = pad < 128 ? pad++ : -1; addPreparedIfNew(imp, s); }
      }
    }
    if (imp.samples.empty()) extractEmbeddedWavs(bytes, imp);
    imp.ok = !imp.samples.empty();
    if (!imp.ok && imp.error.empty()) imp.error = "APS/ALL parsed but no loadable WAV/SND/PGM samples found next to it or embedded in it";
    return imp;
  }

  if (ext == ".zip") {
    std::vector<std::pair<std::string, std::vector<uint8_t>>> entries;
    std::string zerr;
    if (!extractZip(path, entries, &zerr)) { imp.error = zerr; return imp; }
    const std::string dir = dirName(path);
    int pad = 0;
    for (const auto& e : entries) {
      const std::string eext = fileExtLower(e.first);
      if (eext == ".wav" || eext == ".snd") {
        DecodedAudio audio; std::string derr;
        if (decodeAudio(e.second.data(), e.second.size(), baseName(e.first), audio, &derr)) {
          PreparedImportSample s;
          s.name = baseName(e.first); s.sourcePath = joinPath(dir, e.first);
          s.sampleRate = audio.sampleRate; s.channels = audio.channels; s.interleaved = std::move(audio.samples);
          s.assignPad = pad < 128 ? pad++ : -1;
          addPreparedIfNew(imp, s);
        }
      }
    }
    imp.ok = !imp.samples.empty();
    if (!imp.ok && imp.error.empty()) imp.error = "ZIP contained no supported WAV/SND files";
    return imp;
  }

  if (ext == ".akp") {
    // AKP (Akai S5000/Z) - best-effort: extract WAV/SND names and load adjacent files
    std::vector<uint8_t> bytes;
    if (!readFileBytes(path, bytes)) { imp.error = "cannot read AKP"; return imp; }
    const std::string dir = dirName(path);
    std::string run; std::vector<std::string> names;
    for (size_t i = 0; i <= bytes.size(); ++i) {
      unsigned char c = (i < bytes.size()) ? bytes[i] : 0;
      if (i < bytes.size() && c >= 32 && c < 127) run.push_back(char(c));
      else {
        std::string low = run; for (auto& ch : low) ch = char(std::tolower((unsigned char)ch));
        if (low.size() >= 4 && (low.rfind(".wav")==low.size()-4 || low.rfind(".aif")==low.size()-4 || low.rfind(".snd")==low.size()-4))
          names.push_back(baseName(run));
        run.clear();
      }
    }
    int pad = 0;
    for (const auto& n : names) {
      PreparedImportSample s;
      if (resolveAndDecodeRef(dir, n, s)) { s.assignPad = pad < 128 ? pad++ : -1; addPreparedIfNew(imp, s); }
    }
    if (imp.samples.empty()) extractEmbeddedWavs(bytes, imp);
    imp.ok = !imp.samples.empty();
    if (!imp.ok && imp.error.empty()) imp.error = "AKP parsed but no loadable WAV/SND samples found next to it or embedded in it";
    return imp;
  }

  imp.error = "unsupported import format: " + ext;
  return imp;
}

bool Engine::applyPreparedImport(const PreparedImport& prepared, std::string* error) {
  if (!prepared.ok) { if (error) *error = prepared.error; return false; }
  bool hasPadAssign = false;
  for (const auto& s : prepared.samples) if (s.assignPad >= 0) { hasPadAssign = true; break; }
  if (hasPadAssign) {
    for (int i = 0; i < 128; ++i) {
      m_padSlice[size_t(i)] = PadMapping{};
      m_padState[size_t(i)] = PadState{i, false, 0, -1};
      m_padLoop[size_t(i)] = false;
    }
    for (auto& pno : m_padNoteOffs) pno = PadNoteOff{};
  }
  bool any = false;
  std::string lastErr;
  std::vector<std::pair<std::string,int>> loaded; // sourcePath -> slotIndex
  for (const auto& s : prepared.samples) {
    int slotIdx = -1;
    for (const auto& l : loaded) { if (!l.first.empty() && l.first == s.sourcePath) { slotIdx = l.second; break; } }
    if (slotIdx < 0) {
      DecodedAudio audio;
      audio.sampleRate = s.sampleRate;
      audio.channels = s.channels;
      audio.frames = s.channels ? (uint64_t)(s.interleaved.size() / s.channels) : 0;
      audio.samples = s.interleaved;
      std::string e;
      if (loadDecoded(audio, s.name, &e)) {
        slotIdx = m_currentSlot;
        if (slotIdx >= 0 && slotIdx < int(m_slots.size()))
          m_slots[size_t(slotIdx)].sourcePath = s.sourcePath;
        loaded.push_back({s.sourcePath, slotIdx});
      } else {
        lastErr = e;
        continue;
      }
    }
    any = true;
    if (s.assignPad >= 0 && s.assignPad < 128) {
      m_padSlice[size_t(s.assignPad)] = PadMapping{slotIdx, 0};
      m_padState[size_t(s.assignPad)].sliceIndex = 0;
      m_padState[size_t(s.assignPad)].lastVelocity = 0;
      m_padState[size_t(s.assignPad)].active = false;
    }
  }
  updateMemory();
  if (!any && error) *error = lastErr.empty() ? "no samples could be applied" : lastErr;
  return any;
}

bool Engine::importFile(const std::string& path, std::string* error) {
  PreparedImport prepared = prepareImport(path);
  return applyPreparedImport(prepared, error);
}

bool Engine::selectSlot(int index) {
  if (index < 0 || index >= int(m_slots.size())) return false;
  m_currentSlot = index;
  m_sampleUndoStack.clear();
  m_sampleRedoStack.clear();
  m_sample = m_slots[size_t(index)].info;
  m_slices = m_slots[size_t(index)].slices;
  m_sampleChannels = m_slots[size_t(index)].info.channels >= 2 ? 2 : 1;
  return true;
}

void Engine::setSlices(std::vector<Slice> slices) {
  m_slices = std::move(slices);
  if (m_currentSlot >= 0 && m_currentSlot < int(m_slots.size())) {
    m_slots[size_t(m_currentSlot)].slices = m_slices;
  }
}

std::vector<Slice> Engine::detectSlices(const std::string& mode, double threshold,
                                        double minTimeMs, int regions,
                                        double bars, double beats, double timeDiv) {
  std::vector<Slice> out;
  if (m_currentSlot < 0 || m_currentSlot >= int(m_slots.size())) return out;
  const auto& slot = m_slots[size_t(m_currentSlot)];
  const uint32_t frames = slot.info.frames;
  const uint16_t channels = std::max<uint16_t>(1, slot.info.channels);
  if (frames < 2) return out;

  const uint8_t* base = m_dsp.waveData() + size_t(slot.waveBaseWords) * 2;
  auto sampleAt = [&](uint32_t frame, uint16_t ch) -> int16_t {
    const size_t word = size_t(frame) * channels + std::min<uint16_t>(ch, channels - 1);
    int16_t v = 0;
    std::memcpy(&v, base + word * 2, sizeof(v));
    return v;
  };
  auto ampAt = [&](uint32_t frame) -> float {
    float sum = 0.0f;
    for (uint16_t c = 0; c < channels; ++c) sum += std::abs(float(sampleAt(frame, c)));
    return sum / float(channels);
  };

  auto install = [&](std::vector<uint32_t> starts) {
    starts.push_back(frames);
    std::sort(starts.begin(), starts.end());
    starts.erase(std::unique(starts.begin(), starts.end()), starts.end());
    if (starts.size() < 2) return;
    for (size_t i = 0; i + 1 < starts.size(); ++i) {
      Slice s;
      s.index = uint32_t(i);
      s.startFrame = starts[i];
      s.endFrame = std::min<uint32_t>(frames, starts[i + 1]);
      s.confidence = 1.0f;
      if (s.endFrame > s.startFrame) out.push_back(s);
    }
  };

  if (mode == "regions") {
    const int count = std::clamp(regions, 1, 128);
    std::vector<uint32_t> starts;
    for (int i = 0; i < count; ++i) starts.push_back(uint32_t((uint64_t(frames) * uint64_t(i)) / uint64_t(count)));
    install(std::move(starts));
  } else if (mode == "bpm") {
    const double bpm = std::max(1.0, m_transport.tempo);
    const double seconds = std::max(0.25, bars * beats * 60.0 / bpm);
    const double ratio = std::clamp(seconds * 1000.0 / std::max(1.0, double(frames) * 1000.0 / std::max(1.0, double(slot.info.sampleRate))), 0.0, 1.0);
    const int count = std::clamp(int(std::lround(ratio * 16.0)) + 1, 1, 128);
    std::vector<uint32_t> starts;
    for (int i = 0; i < count; ++i) starts.push_back(uint32_t((uint64_t(frames) * uint64_t(i)) / uint64_t(count)));
    install(std::move(starts));
  } else if (mode == "manual") {
    out = m_slices;
  } else {
    const int window = std::max(1, int(slot.info.sampleRate * 0.005));
    int windowCount = int(frames / uint32_t(window));
    if (windowCount < 2) windowCount = 2;
    std::vector<float> env((size_t)windowCount, 0.0f);
    float peak = 0.0f;
    for (int w = 0; w < windowCount; ++w) {
      const uint32_t start = uint32_t(w) * uint32_t(window);
      const uint32_t end = std::min<uint32_t>(frames, start + uint32_t(window));
      float localPeak = 0.0f;
      for (uint32_t f = start; f < end; f += 4) localPeak = std::max(localPeak, ampAt(f));
      env[(size_t)w] = localPeak;
      peak = std::max(peak, localPeak);
    }
    if (peak > 0.0f) {
      const float gate = peak * float(std::clamp(threshold <= 0.0 ? 0.1 : threshold, 0.001, 0.99));
      const int64_t minGap = std::max<int64_t>(1, int64_t(double(minTimeMs) * slot.info.sampleRate / 1000.0));
      std::vector<uint32_t> starts{0};
      uint32_t last = 0;
      bool above = env[0] >= gate;
      for (int w = 1; w < windowCount; ++w) {
        const bool now = env[(size_t)w] >= gate;
        if (now && !above) {
          uint32_t onset = uint32_t(w) * uint32_t(window);
          if (int64_t(onset) - int64_t(last) >= minGap) {
            // Snap to the nearest zero crossing within +/- 64 frames.
            for (int offset = 0; offset <= 64; ++offset) {
              const int f1 = int(onset) - offset;
              const int f2 = int(onset) + offset;
              if (f1 > 0 && f1 < int(frames) && (sampleAt(uint32_t(f1), 0) >= 0) != (sampleAt(uint32_t(f1 - 1), 0) >= 0)) { onset = uint32_t(f1); break; }
              if (f2 > 0 && f2 < int(frames) && (sampleAt(uint32_t(f2), 0) >= 0) != (sampleAt(uint32_t(f2 - 1), 0) >= 0)) { onset = uint32_t(f2); break; }
            }
            starts.push_back(onset);
            last = onset;
          }
        }
        above = now;
      }
      install(std::move(starts));
      float maxEnv = 0.0f;
      for (float e : env) maxEnv = std::max(maxEnv, e);
      for (auto& s : out) {
        float local = 0.0f;
        const uint32_t a = std::min(frames, s.startFrame);
        const uint32_t b = std::min(frames, s.endFrame);
        for (uint32_t f = a; f < b; f += 16) local = std::max(local, ampAt(f));
        s.confidence = maxEnv > 0.0f ? std::clamp(local / maxEnv, 0.0f, 1.0f) : 1.0f;
      }
    }
  }

  if (!out.empty()) {
    m_slices = out;
    m_slots[size_t(m_currentSlot)].slices = out;
  }
  return out;
}

uint32_t Engine::sliceStartWord(const SampleSlot& slot, const Slice& slice) const {
  const uint32_t wordsPerFrameForSlot = slot.info.channels >= 2 ? 2u : 1u;
  return slot.waveBaseWords + slice.startFrame * wordsPerFrameForSlot;
}

uint32_t Engine::sliceEndWord(const SampleSlot& slot, const Slice& slice) const {
  const uint32_t wordsPerFrameForSlot = slot.info.channels >= 2 ? 2u : 1u;
  return slot.waveBaseWords + slice.endFrame * wordsPerFrameForSlot;
}

bool Engine::assignPadSample(int pad, int slot, int sliceIndex) {
  if (pad < 0 || pad >= 128 || slot < 0 || slot >= int(m_slots.size())) return false;
  if (sliceIndex < 0 || sliceIndex >= int(m_slots[size_t(slot)].slices.size())) return false;
  m_padSlice[size_t(pad)] = PadMapping{slot, sliceIndex};
  m_padState[size_t(pad)].sliceIndex = sliceIndex;
  updateMemory();
  return true;
}

int Engine::addSlotSlice(int slot, uint32_t startFrame, uint32_t endFrame) {
  if (slot < 0 || slot >= int(m_slots.size())) return -1;
  auto& target = m_slots[size_t(slot)];
  if (endFrame <= startFrame || endFrame > target.info.frames) return -1;
  Slice s;
  s.index = uint32_t(target.slices.size());
  s.startFrame = startFrame;
  s.endFrame = endFrame;
  s.confidence = 1.0f;
  target.slices.push_back(s);
  if (slot == m_currentSlot) m_slices = target.slices;
  return int(s.index);
}

void Engine::clearPad(int pad) {
  if (pad < 0 || pad >= 128) return;
  m_padSlice[size_t(pad)] = PadMapping{};
  m_padState[size_t(pad)].sliceIndex = -1;
  updateMemory();
}

int Engine::findSlotByName(const std::string& name) const {
  for (size_t i = 0; i < m_slots.size(); ++i) {
    if (m_slots[i].info.name == name || m_slots[i].info.id == name) return int(i);
  }
  return -1;
}

bool Engine::commitToPads(int bank, int startPad, int rootSlice, bool clearUnmapped, int autoRoute) {
  if (bank < 0 || bank > 7 || startPad < 0 || startPad > 15) return false;
  if (m_slices.empty()) return false;

  const int base = bank * 16 + startPad;
  const int padCount = 16 - startPad;
  const int sliceCount = int(m_slices.size());
  const int first = ((rootSlice % sliceCount) + sliceCount) % sliceCount;
  const int mapCount = clearUnmapped ? std::min(padCount, sliceCount) : padCount;

  if (clearUnmapped) {
    const int bankBase = bank * 16;
    for (int i = 0; i < 16; ++i) {
      const int pad = bankBase + i;
      if (pad >= base && pad < base + mapCount) continue;
      m_padSlice[size_t(pad)] = PadMapping{};
      m_padState[size_t(pad)].sliceIndex = -1;
    }
  }

  for (int i = 0; i < mapCount; i++) {
    const int pad = base + i;
    const int sliceIndex = (first + i) % sliceCount;
    m_padSlice[size_t(pad)] = PadMapping{m_currentSlot, sliceIndex};
    m_padState[size_t(pad)].sliceIndex = sliceIndex;
    auto& prog = m_padProgram[size_t(pad)];
    prog.layers[0].sampleSlot = m_currentSlot;
    prog.layers[0].sliceIndex = sliceIndex;
    if (autoRoute != 0 && prog.channel == 0) {
      if (autoRoute == 1) { // by-bank
        prog.channel = bank % 8;
      } else if (autoRoute == 2) { // by-pad-group (4 pads per mixer channel)
        prog.channel = std::clamp((i / 4), 0, 7);
      } else if (autoRoute == 3) { // single
        prog.channel = 0;
      }
    }
  }
  m_project.bank = bank;
  m_project.startPad = startPad;
  updateMemory();
  return true;
}

bool Engine::triggerPad(int pad, int velocity, float pan, int cc74, float releaseBeat) {
  if (pad < 0 || pad >= 128) return false;
  if (m_performance.mutedPads[size_t(pad)]) return false;

  int effectivePad = pad;
  int effectiveVel = std::clamp(velocity, 1, 127);
  double tuneOffsetSemis = m_params.getReal("program.transpose") + m_params.getReal("program.tune") / 100.0;
  double filterMul = 1.0;
  double decayMul = 1.0;

  if (m_project.programMode == 1) {
    const int rootPad = std::clamp(m_project.startPad, 0, 127);
    tuneOffsetSemis += double(pad - rootPad);
    effectivePad = rootPad;
  }

  if (m_performance.fullLevel) effectiveVel = 127;
  else if (m_performance.halfLevel) effectiveVel = 64;

  if (m_performance.sixteenLevelsMode != SixteenLevelsMode::Off) {
    const int srcPad = std::clamp(m_performance.sixteenLevelsPad, 0, 127);
    const int level = std::clamp(pad % 16, 0, 15); // 0=lowest, 15=highest
    effectivePad = srcPad;
    switch (m_performance.sixteenLevelsMode) {
      case SixteenLevelsMode::Velocity: effectiveVel = 1 + level * 8 + (level == 15 ? 6 : 0); break;
      case SixteenLevelsMode::Tune:     tuneOffsetSemis = double(level - 7); break; // -7..+8 semis around center
      case SixteenLevelsMode::Filter:   filterMul = 0.15 + (double(level) / 15.0) * 1.85; break;
      case SixteenLevelsMode::Decay:    decayMul = 0.1 + (double(level) / 15.0) * 2.9; break;
      default: break;
    }
    if (m_performance.fullLevel) effectiveVel = 127;
    else if (m_performance.halfLevel) effectiveVel = 64;
  }

  const PadProgram& prog = m_padProgram[size_t(effectivePad)];
  pad = effectivePad;
  velocity = effectiveVel;
  m_noteRepeatHeld[size_t(pad)] = m_performance.noteRepeatEnabled;
  m_noteRepeatVel[size_t(pad)] = velocity;

  const int channelIndex = std::clamp(prog.channel, 0, 7);
  const auto& mixChannel = m_mixer.channels[(size_t)channelIndex];
  bool anySolo = false;
  for (const auto& c : m_mixer.channels) anySolo = anySolo || c.solo;
  if (mixChannel.mute || (anySolo && !mixChannel.solo)) return false;

  // Mute group: silence other voices in same group
  if (prog.muteGroup > 0) {
    for (int v = 0; v < Dsp::kVoices; ++v) {
      if (m_voiceActive[size_t(v)] && m_voiceMuteGroup[size_t(v)] == prog.muteGroup && m_voicePad[size_t(v)] != pad) {
        const int op = m_voicePad[size_t(v)];
        releaseVoice(v);
        if (op >= 0 && op < 128) m_padState[size_t(op)].active = false;
      }
    }
  }
  // Mute targets
  for (int tpad : prog.muteTargets) {
    if (tpad >= 0 && tpad < 128 && tpad != pad) {
      for (int v = 0; v < Dsp::kVoices; ++v) {
        if (m_voiceActive[size_t(v)] && m_voicePad[size_t(v)] == tpad) releaseVoice(v);
      }
      m_padState[size_t(tpad)].active = false;
    }
  }
  // Pad poly: if mono, release existing voices on this pad
  if (!prog.padPoly) {
    for (int v = 0; v < Dsp::kVoices; ++v) {
      if (m_voiceActive[size_t(v)] && m_voicePad[size_t(v)] == pad) beginRelease(v);
    }
  }

  // Resolve layer
  int layerIdx = 0;
  if (prog.layerPlay == LayerPlayMode::Velocity) {
    for (int i = 0; i < 4; ++i) {
      const auto& L = prog.layers[size_t(i)];
      if (L.sliceIndex < 0 && L.sampleSlot < 0 && i > 0) continue;
      if (velocity >= L.velocityMin && velocity <= L.velocityMax) { layerIdx = i; break; }
    }
  } else if (prog.layerPlay == LayerPlayMode::Cycle) {
    layerIdx = m_padLayerCycle[size_t(pad)] % 4;
    m_padLayerCycle[size_t(pad)] = (m_padLayerCycle[size_t(pad)] + 1) % 4;
  } else { // Random
    layerIdx = int(m_voiceCounter % 4);
  }
  const PadLayer& layer = prog.layers[size_t(layerIdx)];

  // Resolve slice/slot
  const PadMapping mapping = m_padSlice[size_t(pad)];
  int slot = (layer.sampleSlot >= 0) ? layer.sampleSlot : mapping.slot;
  int sliceIndex = (layer.sliceIndex >= 0) ? layer.sliceIndex : mapping.slice;
  if (slot < 0) slot = m_currentSlot;
  if (slot < 0 || slot >= int(m_slots.size())) return false;
  if (sliceIndex < 0 || sliceIndex >= int(m_slots[size_t(slot)].slices.size())) return false;

  const float velNorm = std::clamp(velocity / 127.0f, 0.0f, 1.0f);
  // Channel fader/pan are applied post-strip in the mixer, so triggering uses
  // only pad-layer level/pan here (avoids double-applying and keeps faders live).
  const float layerLevel = float(std::pow(10.0, layer.levelDb / 20.0));
  const float finalVel = std::clamp(velNorm * layerLevel, 0.0f, 1.0f);
  const float finalPan = std::clamp(pan + float(layer.pan), -1.0f, 1.0f);

  // Determine loop/play mode
  bool loop = m_padLoop[size_t(pad)];
  if (prog.playMode == PadPlayMode::NoteOn) loop = true; // hold-to-play; release handled on note-off
  if (prog.playMode == PadPlayMode::NoteOff) loop = false;

  std::array<int, 2> voices{-1, -1};
  int voiceCount = 0;
  const float relBeat = (releaseBeat > 0.0f) ? releaseBeat : float(prog.ampReleaseMs / 1000.0 * m_transport.tempo / 60.0);
  if (slot < 0 || slot >= int(m_slots.size())) return false;
  const auto& slotDataRef = m_slots[size_t(slot)];
  if (sliceIndex < 0 || sliceIndex >= int(slotDataRef.slices.size())) return false;
  // Per-layer tune was stored, sanitised, saved and loaded but never reached the
  // voice, so the pad Tune knob moved the UI and the project without changing
  // pitch. Fold the layer tune (and fine cents) into the trigger tuning.
  const double tunedSemis = tuneOffsetSemis + layer.tuneSemis + layer.fineCents / 100.0;
  const int first = triggerSliceInternal(slot, slotDataRef.slices[size_t(sliceIndex)], sliceIndex, finalVel, pad, loop, voices, voiceCount, finalPan, cc74, relBeat,
                                         tunedSemis, filterMul, decayMul);
  if (first < 0) return false;

  for (int i = 0; i < voiceCount; ++i) {
    const int v = voices[size_t(i)];
    if (v >= 0) {
      m_voiceMuteGroup[size_t(v)] = prog.muteGroup;
      m_voiceLayer[size_t(v)] = layerIdx;
      m_voiceChannel[size_t(v)] = channelIndex;
    }
  }

  PadState& state = m_padState[size_t(pad)];
  state.active = true;
  state.voices += voiceCount;

  // Simultaneous pads (guarded)
  static thread_local bool inSimul = false;
  if (!inSimul) {
    inSimul = true;
    for (int sp : prog.simultaneous) {
      if (sp >= 0 && sp < 128 && sp != pad) triggerPad(sp, velocity, pan, cc74, releaseBeat);
    }
    inSimul = false;
  }
  return true;
}

void Engine::releasePadVoices(int pad) {
  if (pad < 0 || pad >= 128) return;
  for (int v = 0; v < Dsp::kVoices; v++) {
    if (m_voiceActive[size_t(v)] && m_voicePad[size_t(v)] == pad) beginRelease(v);
  }
  m_padState[size_t(pad)].active = false;
}

void Engine::releasePad(int pad) {
  if (pad < 0 || pad >= 128) return;
  m_noteRepeatHeld[size_t(pad)] = false;
  for (auto& pno : m_padNoteOffs) // explicit pad release cancels pending auto note-offs
    if (pno.pad == pad) pno = PadNoteOff{};
  releasePadVoices(pad);
}

void Engine::releasePadMatching(int pad, const FixedText<32>& noteId) {
  if (pad < 0 || pad >= 128) return;
  if (noteId.empty()) { releasePad(pad); return; }
  for (int v = 0; v < Dsp::kVoices; ++v) {
    if (!m_voiceActive[size_t(v)] || m_voicePad[size_t(v)] != pad) continue;
    if (m_voiceNoteId[size_t(v)] != noteId) continue;
    // Suppress releaseVoice()'s duplicate release event: render() already
    // published this scheduled note-off. Voice metadata remains intact until
    // here, so the match cannot be lost by clearing it too early.
    m_voiceNoteId[size_t(v)].clear();
    m_voicePatternId[size_t(v)].clear();
    beginRelease(v);
  }
  m_noteRepeatHeld[size_t(pad)] = false;
}

void Engine::setPadLoop(int pad, bool loop) {
  if (pad >= 0 && pad < 128) m_padLoop[size_t(pad)] = loop;
}

bool Engine::padLoop(int pad) const {
  return pad >= 0 && pad < 128 ? m_padLoop[size_t(pad)] : false;
}

PadState Engine::padState(int pad) const {
  if (pad < 0 || pad >= 128) return PadState{};
  PadState state = m_padState[size_t(pad)];
  const PadMapping mapping = m_padSlice[size_t(pad)];
  state.sliceIndex = mapping.slice >= 0 ? mapping.slice : -1;
  return state;
}

void Engine::setPadProgram(int pad, const PadProgram& program) {
  if (pad < 0 || pad >= 128) return;
  PadProgram p = program;
  // Sanitize non-finite doubles + clamp ranges so rendering can't hit UB.
  p.ampAttackMs = std::max(0.0, finiteOr(p.ampAttackMs, 0.0));
  p.ampDecayMs = std::max(0.0, finiteOr(p.ampDecayMs, 0.0));
  p.ampSustain = clamp01safe(p.ampSustain);
  p.ampReleaseMs = std::max(0.0, finiteOr(p.ampReleaseMs, 30.0));
  p.filterCutoffHz = std::clamp(finiteOr(p.filterCutoffHz, 18000.0), 20.0, 18000.0);
  p.filterRes = clamp01safe(p.filterRes);
  p.filterEnvDepth = std::clamp(finiteOr(p.filterEnvDepth, 0.0), -1.0, 1.0);
  p.filterEnvDecayMs = std::clamp(finiteOr(p.filterEnvDecayMs, 200.0), 0.0, 10000.0);
  p.channel = std::clamp(p.channel, 0, 7);
  p.muteGroup = std::clamp(p.muteGroup, 0, 32);
  for (auto& mt : p.muteTargets) mt = mt < 0 ? -1 : std::clamp(mt, 0, 127);
  for (auto& sim : p.simultaneous) sim = sim < 0 ? -1 : std::clamp(sim, 0, 127);
  for (auto& layer : p.layers) {
    layer.sampleSlot = layer.sampleSlot < 0 ? -1 : std::clamp(layer.sampleSlot, 0, 127);
    layer.sliceIndex = layer.sliceIndex < 0 ? -1 : std::clamp(layer.sliceIndex, 0, 1000000);
    layer.velocityMin = std::clamp(layer.velocityMin, 0, 127);
    layer.velocityMax = std::clamp(layer.velocityMax, 0, 127);
    // An inverted span would silently exclude every velocity from the layer.
    if (layer.velocityMin > layer.velocityMax) std::swap(layer.velocityMin, layer.velocityMax);
    // Clamp before pow(): a huge levelDb or tune would otherwise reach inf.
    layer.levelDb = std::clamp(finiteOr(layer.levelDb, 0.0), -60.0, 24.0);
    layer.pan = std::clamp(finiteOr(layer.pan, 0.0), -1.0, 1.0);
    layer.tuneSemis = std::clamp(finiteOr(layer.tuneSemis, 0.0), -48.0, 48.0);
    layer.fineCents = std::clamp(finiteOr(layer.fineCents, 0.0), -100.0, 100.0);
  }
  m_padProgram[size_t(pad)] = p;
}

const PadProgram& Engine::padProgram(int pad) const {
  static const PadProgram kEmpty{};
  if (pad < 0 || pad >= 128) return kEmpty;
  return m_padProgram[size_t(pad)];
}

int Engine::allocateVoice() {
  for (int i = 0; i < Dsp::kVoices; i++) {
    const int candidate = (m_nextVoice + i) % Dsp::kVoices;
    if (!m_voiceActive[size_t(candidate)]) {
      m_nextVoice = (candidate + 1) % Dsp::kVoices;
      m_voiceActive[size_t(candidate)] = true;
      m_voiceAge[size_t(candidate)] = ++m_voiceCounter;
      return candidate;
    }
  }

  // Voice stealing: reclaim the oldest active voice.
  int oldest = -1;
  uint64_t oldestAge = UINT64_MAX;
  for (int i = 0; i < Dsp::kVoices; i++) {
    if (m_voiceActive[size_t(i)] && m_voiceAge[size_t(i)] < oldestAge) {
      oldestAge = m_voiceAge[size_t(i)];
      oldest = i;
    }
  }
  if (oldest >= 0) {
    releaseVoice(oldest);
    m_voiceActive[size_t(oldest)] = true;
    m_voiceAge[size_t(oldest)] = ++m_voiceCounter;
  }
  return oldest;
}

void Engine::writeVoiceRegister(uint8_t voice, uint8_t reg, uint64_t value) {
  m_dsp.writeReg(0x0, uint16_t((reg << 8) | (voice & 0x1f)));
  m_dsp.writeReg(0x2, uint16_t(value & 0xffff));
  m_dsp.writeReg(0x4, uint16_t((value >> 16) & 0xffff));
  m_dsp.writeReg(0x6, uint16_t((value >> 32) & 0xffff));
}

int Engine::triggerSliceInternal(int slot, const Slice& slice, int sliceIndex, float velocity, int pad, bool loop,
                                 std::array<int, 2>& voices, int& voiceCount, float pan, int cc74, float releaseBeat,
                                 double tuneSemis, double filterMul, double decayMul) {
  voices = {-1, -1};
  voiceCount = 0;
  if (slot < 0 || slot >= int(m_slots.size())) return -1;
  const SampleSlot& slotData = m_slots[size_t(slot)];
  if (slice.endFrame <= slice.startFrame || slice.endFrame > slotData.info.frames) return -1;
  const bool stereo = slotData.info.channels >= 2;
  // Sanitize trigger inputs; non-finite would make pow/lround UB downstream.
  const double safeTune = std::isfinite(tuneSemis) ? tuneSemis : 0.0;
  const float safePan = std::isfinite(pan) ? std::clamp(pan, -1.0f, 1.0f) : 0.0f;
  const float safeVel = std::isfinite(velocity) ? std::clamp(velocity, 0.0f, 1.0f) : 0.0f;
  const double safeFilterMul = std::isfinite(filterMul) ? filterMul : 1.0;
  const double safeDecayMul = std::isfinite(decayMul) ? decayMul : 1.0;
  const float safeReleaseBeat = std::isfinite(releaseBeat) ? releaseBeat : 0.0f;
  const double pitchMul = std::pow(2.0, safeTune / 12.0);
  const double slotRate = double(slotData.info.sampleRate) > 0.0 ? double(slotData.info.sampleRate) : m_sampleRate;
  double stepD = 4096.0 * (slotRate / m_sampleRate) * pitchMul;
  if (!std::isfinite(stepD)) stepD = 4096.0;
  // Step is in 1/4096-word units. Floor it so the read pointer always advances
  // (a zero step holds one sample for the whole note), and cap it below the field
  // width so the stereo doubling and the 16-bit register write cannot wrap.
  stepD = std::clamp(stepD, 1.0, 65535.0);
  const uint32_t baseStep = uint32_t(std::lround(stepD));
  const uint32_t step = std::min<uint32_t>(stereo ? baseStep * 2u : baseStep, 0xffffu);
  const uint16_t level = uint16_t(std::clamp(safeVel, 0.0f, 1.0f) * 255.0f);
  const int voicesNeeded = stereo ? 2 : 1;
  int firstVoice = -1;

  for (int v = 0; v < voicesNeeded; v++) {
    const int voice = allocateVoice();
    if (voice < 0) break;
    if (firstVoice < 0) firstVoice = voice;
    voices[size_t(voiceCount++)] = voice;

    const uint32_t startWord = sliceStartWord(slotData, slice) + (stereo ? uint32_t(v) : 0u);
    const uint32_t endWord = sliceEndWord(slotData, slice);
    const uint32_t sliceWords = endWord > startWord ? endWord - startWord : 1;
    const uint32_t loopWords = std::clamp<uint32_t>(sliceWords, 1, 0xffff);
    // One-shot budget has to follow the pitch. Deriving it from the programmed
    // step keeps the two in agreement: a tuned-up pad stops at its end instead of
    // looping the leftover frames, and a tuned-down one is not cut off early.
    double outputFrames = double(sliceWords) * 4096.0 / double(step);
    if (!std::isfinite(outputFrames)) outputFrames = 0.0;
    outputFrames = outputFrames < 0.0 ? 0.0 : outputFrames;
    if (outputFrames > 9.0e18) outputFrames = 9.0e18;  // stay inside int64 range
    m_voiceFramesRemaining[size_t(voice)] = std::max<int64_t>(1, int64_t(std::llround(outputFrames)));

    writeVoiceRegister(uint8_t(voice), 0, uint64_t(startWord) << 12);
    writeVoiceRegister(uint8_t(voice), 1, (uint64_t(endWord) << 12) | uint64_t(step & 0xffff));
    writeVoiceRegister(uint8_t(voice), 2, (uint64_t(0xF000) << 16) | uint64_t(loopWords));
    {
      // Pad amplitude envelope (PadProgram ampAttackMs / ampDecayMs / ampSustain).
      // The L7A1045 model is single-segment: choose start value, one target and
      // one rate. Default (all-zero/full-sustain) reproduces the old static
      // full-level behaviour exactly.
      const PadProgram* prog = (pad >= 0 && pad < 128) ? &m_padProgram[(size_t)pad] : nullptr;
      const double attackMs = prog ? std::max(0.0, finiteOr(prog->ampAttackMs, 0.0)) : 0.0;
      const double decayMs = prog ? std::max(0.0, finiteOr(prog->ampDecayMs, 0.0)) : 0.0;
      const uint16_t sustainLevel =
          safeU16(clamp01safe(prog ? finiteOr(prog->ampSustain, 1.0) : 1.0) * 65535.0 + 0.5);
      const double attackFrames = attackMs * 0.001 * m_sampleRate;
      const double decayFrames = decayMs * 0.001 * m_sampleRate;
      uint16_t envStart = sustainLevel;
      uint16_t envTarget = sustainLevel;
      uint32_t envStep = 0;
      if (attackFrames >= 1.0) {
        envStart = 0;
        envTarget = sustainLevel;
        envStep = uint32_t(std::max(1.0, double(sustainLevel) / attackFrames));
      } else if (decayFrames >= 1.0 && sustainLevel < 65535u) {
        envStart = 65535u;
        envTarget = sustainLevel;
        envStep = uint32_t(std::max(1.0, double(65535u - sustainLevel) / decayFrames));
      }
      writeVoiceRegister(uint8_t(voice), 3, uint64_t(envStart) << 16);
      writeVoiceRegister(uint8_t(voice), 4, (uint64_t(envTarget) << 16) | uint64_t(envStep & 0xffff));
    }
    writeVoiceRegister(uint8_t(voice), 5, uint64_t(0x4000) << 16);
    writeVoiceRegister(uint8_t(voice), 6, (uint64_t(0x4000) << 16) | 0x0000);
    const float p = safePan;  // NaN-safe, already clamped
    const float lMul = std::sqrt(std::max(0.0f, (1.0f - p) * 0.5f));
    const float rMul = std::sqrt(std::max(0.0f, (1.0f + p) * 0.5f));
    uint16_t lLevel, rLevel;
    if (stereo) { lLevel = (v == 0) ? uint16_t(level * lMul) : uint16_t(level * 0.0f); rLevel = (v == 1) ? uint16_t(level * rMul) : uint16_t(level * 0.0f); }
    else { lLevel = uint16_t(level * lMul); rLevel = uint16_t(level * rMul); }
    int sendDest = 15, sendLevel = 0;
    uint8_t send2Dest = 0x0F, send2Level = 0;
    if (pad >= 0 && pad < 128) {
      // One implementation for trigger-time and live refreshes, so a send edit
      // cannot mean different things before and after the voice starts.
      computeChannelSends(std::clamp(m_padProgram[size_t(pad)].channel, 0, 7),
                          sendDest, sendLevel, send2Dest, send2Level);
    }
    writeVoiceRegister(uint8_t(voice), 7, (uint64_t(lLevel) << 8) | uint64_t(rLevel) |
                       (uint64_t(uint8_t(sendDest)) << 16) | (uint64_t(uint8_t(sendLevel)) << 24));
    m_dsp.setVoiceSend2(voice, send2Dest, send2Level);
    {
      double cutNorm = -1.0;
      double resNorm = 0.0;
      double filterEnvDepth = 0.0;
      double filterEnvDecayMs = 0.0;
      uint8_t filterMode = 0; // 0 LP,1 HP,2 BP,3 Off
      if (cc74 > 0) { cutNorm = std::clamp(cc74, 0, 127) / 127.0; }
      else if (pad >= 0 && pad < 128) {
        const auto& pp = m_padProgram[size_t(pad)];
        switch (pp.filterType) { case PadFilterType::Highpass: filterMode = 1; break; case PadFilterType::Bandpass: filterMode = 2; break; case PadFilterType::Off: filterMode = 3; break; default: filterMode = 0; break; }
        if (pp.filterType != PadFilterType::Off) {
          const double hz = std::clamp(finiteOr(pp.filterCutoffHz, 18000.0), 20.0, 18000.0);
          cutNorm = std::log(hz / 20.0) / std::log(18000.0 / 20.0);
          resNorm = clamp01safe(finiteOr(pp.filterRes, 0.0));
          filterEnvDepth = std::clamp(finiteOr(pp.filterEnvDepth, 0.0), -1.0, 1.0);
          // The sweep has its own time constant: borrowing amp decay made the
          // envelope vanish for imported programs whose amp decay is zero.
          filterEnvDecayMs = std::max(0.0, finiteOr(pp.filterEnvDecayMs, 200.0));
        }
      }
      m_dsp.setVoiceFilterMode(voice, filterMode);
      if (cutNorm >= 0.0) {
        cutNorm = std::clamp(cutNorm * safeFilterMul, 0.0, 1.0);
        const double targetNorm = cutNorm;
        double startNorm = targetNorm;
        if (std::abs(filterEnvDepth) > 1e-9) {
          startNorm = std::clamp(targetNorm + filterEnvDepth, 0.0, 1.0);
        }
        const FilterRegisters regStart = filterRegisters(startNorm, resNorm);
        const FilterRegisters regTarget = filterRegisters(targetNorm, resNorm);
        const uint32_t hiStart = (uint32_t(regStart.cutoff) | uint32_t(regStart.resonance));
        const uint32_t hiTarget = (uint32_t(regTarget.cutoff) | uint32_t(regTarget.resonance));
        uint16_t fltStep = 0;
        if (regStart.cutoff != regTarget.cutoff) {
          const double frames = filterEnvDecayMs * 0.001 * m_sampleRate;
          fltStep = uint16_t(std::clamp<double>(std::abs(int(regTarget.cutoff) - int(regStart.cutoff)) / std::max(1.0, frames), 1.0, 65535.0));
        }
        m_voiceFilterCutoffNorm[size_t(voice)] = targetNorm;
        m_voiceFilterResNorm[size_t(voice)] = resNorm;
        writeVoiceRegister(uint8_t(voice), 5, uint64_t(hiStart) << 16);
        writeVoiceRegister(uint8_t(voice), 6, (uint64_t(hiTarget) << 16) | uint64_t(fltStep));
      } else {
        // No filter register for this voice: leave it alone on a mode switch.
        m_voiceFilterCutoffNorm[size_t(voice)] = -1.0;
        m_voiceFilterResNorm[size_t(voice)] = 0.0;
      }
    }

    m_voicePad[size_t(voice)] = pad;
    m_voiceSlot[size_t(voice)] = slot;
    m_voiceSlice[size_t(voice)] = int(sliceIndex);
    m_voiceStartWord[size_t(voice)] = startWord;
    m_voiceEndWord[size_t(voice)] = endWord;
    m_voiceStep[size_t(voice)] = step;
    m_voiceLoop[size_t(voice)] = loop;
    m_voiceChannel[size_t(voice)] = -1;
    m_voiceNoteId[size_t(voice)] = m_currentTriggerNoteId;
    m_voicePatternId[size_t(voice)] = m_currentTriggerPatternId;
    int64_t relFrames = 0;
    if (safeReleaseBeat > 0.0f && m_transport.tempo > 0.0 && std::isfinite(m_transport.tempo)) {
      double rf = m_sampleRate * safeReleaseBeat * 60.0 / m_transport.tempo;
      if (!std::isfinite(rf)) rf = 0.0;
      rf = rf < 0.0 ? 0.0 : rf;
      if (rf > 9.0e18) rf = 9.0e18;
      relFrames = int64_t(std::llround(rf));
    }
    double relD = double(relFrames) * safeDecayMul;
    if (!std::isfinite(relD)) relD = 0.0;
    relD = relD < 0.0 ? 0.0 : relD;
    if (relD > 9.0e18) relD = 9.0e18;
    m_voiceReleaseFrames[size_t(voice)] = std::max<int64_t>(0, int64_t(std::llround(relD)));
    m_voiceReleaseRemaining[size_t(voice)] = -1;

    m_dsp.writeReg(0x0, uint16_t((0 << 8) | (voice & 0x1f)));
    m_dsp.writeReg(0x8, 1u << 8);
  }

  if (pad >= 0 && firstVoice >= 0) {
    m_padState[size_t(pad)].active = true;
  }
  return firstVoice;
}

int Engine::triggerSlice(uint32_t sliceIndex, float velocity) {
  if (m_currentSlot < 0 || m_currentSlot >= int(m_slots.size())) return -1;
  const auto& slotData = m_slots[size_t(m_currentSlot)];
  if (sliceIndex >= slotData.slices.size()) return -1;
  std::array<int, 2> voices{-1, -1};
  int count = 0;
  return triggerSliceInternal(m_currentSlot, slotData.slices[sliceIndex], int(sliceIndex), velocity, -1, false, voices, count);
}

int Engine::previewRange(uint32_t startFrame, uint32_t endFrame, float velocity) {
  stopPreview();
  if (m_currentSlot < 0 || m_currentSlot >= int(m_slots.size())) return -1;
  const auto& slotData = m_slots[size_t(m_currentSlot)];
  const uint32_t frames = slotData.info.frames;
  if (frames == 0) return -1;
  const uint32_t s = std::min(startFrame, frames - 1);
  const uint32_t e = std::clamp(endFrame, s + 1, frames);
  Slice tmp;
  tmp.index = 0;
  tmp.startFrame = s;
  tmp.endFrame = e;
  tmp.confidence = 1.0f;
  std::array<int, 2> voices{-1, -1};
  int count = 0;
  const int first = triggerSliceInternal(m_currentSlot, tmp, -1, velocity, -1, false, voices, count);
  m_previewVoices.clear();
  for (int i = 0; i < count; ++i) {
    if (voices[size_t(i)] >= 0) m_previewVoices.push_back(voices[size_t(i)]);
  }
  return first;
}

void Engine::stopPreview() {
  for (int v : m_previewVoices) {
    if (v >= 0 && v < Dsp::kVoices && m_voiceActive[size_t(v)]) releaseVoice(v);
  }
  m_previewVoices.clear();
}

int Engine::triggerMelodicNote(int midiNote, int velocity, int sliceIndex, float pan, int cc74, float releaseBeat, int mixerChannel) {
  if (m_currentSlot < 0 || m_currentSlot >= int(m_slots.size())) return -1;
  const SampleSlot& slotData = m_slots[size_t(m_currentSlot)];
  if (slotData.slices.empty()) return -1;
  const int si = (sliceIndex >= 0 && sliceIndex < int(slotData.slices.size())) ? sliceIndex : 0;
  const Slice& slice = slotData.slices[size_t(si)];
  const bool stereo = slotData.info.channels >= 2;
  const double semitones = double(midiNote - m_melodicRootNote);
  const double pitchRatio = std::pow(2.0, semitones / 12.0);
  // Floor at one step so the pointer always advances, and stay below the 16-bit
  // field width so extreme pitch cannot wrap to a lower step.
  const uint32_t baseStep = uint32_t(std::lround(std::clamp(
      4096.0 * (double(slotData.info.sampleRate) / m_sampleRate) * pitchRatio, 1.0, 65535.0)));
  const uint32_t step = std::min<uint32_t>(stereo ? baseStep * 2u : baseStep, 0xffffu);
  const uint16_t level = uint16_t(std::clamp(velocity / 127.0f, 0.0f, 1.0f) * 255.0f);
  const int voicesNeeded = stereo ? 2 : 1;
  int firstVoice = -1;

  for (int v = 0; v < voicesNeeded; v++) {
    const int voice = allocateVoice();
    if (voice < 0) break;
    if (firstVoice < 0) firstVoice = voice;

    const uint32_t startWord = sliceStartWord(slotData, slice) + (stereo ? uint32_t(v) : 0u);
    const uint32_t endWord = sliceEndWord(slotData, slice);
    const uint32_t loopWords = std::clamp<uint32_t>(endWord > startWord ? endWord - startWord : 1, 1, 0xffff);
    const double outputFrames = (double(slice.endFrame - slice.startFrame) * m_sampleRate / double(slotData.info.sampleRate)) / std::max(0.01, pitchRatio);
    m_voiceFramesRemaining[size_t(voice)] = std::max<int64_t>(1, int64_t(std::llround(outputFrames)));

    writeVoiceRegister(uint8_t(voice), 0, uint64_t(startWord) << 12);
    writeVoiceRegister(uint8_t(voice), 1, (uint64_t(endWord) << 12) | uint64_t(step & 0xffff));
    writeVoiceRegister(uint8_t(voice), 2, (uint64_t(0xF000) << 16) | uint64_t(loopWords));
    {
      // Melodic trigger: no pad program envelope (full level, static).
      writeVoiceRegister(uint8_t(voice), 3, uint64_t(0xffff) << 16);
      writeVoiceRegister(uint8_t(voice), 4, (uint64_t(0xffff) << 16) | 0x0000);
    }
    writeVoiceRegister(uint8_t(voice), 5, uint64_t(0x4000) << 16);
    writeVoiceRegister(uint8_t(voice), 6, (uint64_t(0x4000) << 16) | 0x0000);
    const float p = std::clamp(pan, -1.0f, 1.0f);
    const float lMul = std::sqrt(std::max(0.0f, (1.0f - p) * 0.5f));
    const float rMul = std::sqrt(std::max(0.0f, (1.0f + p) * 0.5f));
    uint16_t lLevel, rLevel;
    if (stereo) { lLevel = (v == 0) ? uint16_t(level * lMul) : uint16_t(level * 0.0f); rLevel = (v == 1) ? uint16_t(level * rMul) : uint16_t(level * 0.0f); }
    else { lLevel = uint16_t(level * lMul); rLevel = uint16_t(level * rMul); }
    const int ch = std::clamp(mixerChannel, 0, 7);
    const auto& mixCh = m_mixer.channels[size_t(ch)];
    const float sendA = std::clamp(std::isfinite(mixCh.sendA) ? mixCh.sendA : 0.0f, 0.0f, 1.0f);
    const float sendB = std::clamp(std::isfinite(mixCh.sendB) ? mixCh.sendB : 0.0f, 0.0f, 1.0f);
    int sendDest = 15, sendLevel = 0;
    uint8_t send2Dest = 0x0F, send2Level = 0;
    if (sendA > 0.0f || sendB > 0.0f) {
      sendDest = 5; sendLevel = int(std::lround(sendA * 255.0f));
      send2Dest = 1; send2Level = uint8_t(std::clamp(int(std::lround(sendB * 255.0f)), 0, 255));
    } else {
      sendDest = std::clamp(mixCh.sendDest, 0, 15);
      sendLevel = std::clamp(mixCh.sendLevel, 0, 255);
    }
    writeVoiceRegister(uint8_t(voice), 7, (uint64_t(lLevel) << 8) | uint64_t(rLevel) |
                       (uint64_t(uint8_t(sendDest)) << 16) | (uint64_t(uint8_t(sendLevel)) << 24));
    m_dsp.setVoiceSend2(voice, send2Dest, send2Level);
    {
      double cutNorm = -1.0;
      double resNorm = 0.0;
      if (cc74 > 0) { cutNorm = std::clamp(cc74, 0, 127) / 127.0; }
      if (cutNorm >= 0.0) {
        const FilterRegisters reg = filterRegisters(cutNorm, resNorm);
        const uint32_t hi = (uint32_t(reg.cutoff) | uint32_t(reg.resonance));
        m_voiceFilterCutoffNorm[size_t(voice)] = cutNorm;
        m_voiceFilterResNorm[size_t(voice)] = resNorm;
        writeVoiceRegister(uint8_t(voice), 5, uint64_t(hi) << 16);
        writeVoiceRegister(uint8_t(voice), 6, (uint64_t(hi) << 16) | 0x0000);
      } else {
        // Static 0x4000 cutoff below: not derived from a normalised value, so a
        // filter.mode switch must not overwrite it.
        m_voiceFilterCutoffNorm[size_t(voice)] = -1.0;
        m_voiceFilterResNorm[size_t(voice)] = 0.0;
      }
    }

    m_voicePad[size_t(voice)] = -1;
    m_voiceSlot[size_t(voice)] = m_currentSlot;
    m_voiceSlice[size_t(voice)] = si;
    m_voiceStartWord[size_t(voice)] = startWord;
    m_voiceEndWord[size_t(voice)] = endWord;
    m_voiceStep[size_t(voice)] = step;
    m_voiceLoop[size_t(voice)] = false;
    m_voiceMidiNote[size_t(voice)] = midiNote;
    m_voiceChannel[size_t(voice)] = std::clamp(mixerChannel, 0, 7);
    m_voiceNoteId[size_t(voice)] = m_currentTriggerNoteId;
    m_voicePatternId[size_t(voice)] = m_currentTriggerPatternId;
    m_voiceNoteOffFrames[size_t(voice)] = -1;
    m_voiceReleaseRemaining[size_t(voice)] = -1;
    m_voiceReleaseFrames[size_t(voice)] = (releaseBeat > 0.0f && m_transport.tempo > 0.0) ? int64_t(m_sampleRate * releaseBeat * 60.0 / m_transport.tempo) : 0;

    m_dsp.writeReg(0x0, uint16_t((0 << 8) | (voice & 0x1f)));
    m_dsp.writeReg(0x8, 1u << 8);
  }

  return firstVoice;
}

void Engine::releaseMelodicVoice(int voice) {
  if (voice < 0 || voice >= Dsp::kVoices) return;
  if (m_voiceMidiNote[size_t(voice)] < 0) return;
  releaseVoice(voice);
}

void Engine::releaseMelodicNote(int midiNote) {
  for (int v = 0; v < Dsp::kVoices; ++v) {
    if (m_voiceActive[size_t(v)] && m_voiceMidiNote[size_t(v)] == midiNote) releaseVoice(v);
  }
  m_pendingNoteOffs.erase(
      std::remove_if(m_pendingNoteOffs.begin(), m_pendingNoteOffs.end(),
                     [&](const ScheduledTrigger& t) { return t.midiNote == midiNote; }),
      m_pendingNoteOffs.end());
}

void Engine::noteOnMelodic(int midiNote, int velocity, const std::string& channelId) {
  const bool midiOnly = (channelId == "midi");
  const bool useChip = (channelId == "chipstring") ||
                       ((channelId == "synth" || channelId == "melodic") && m_activeSynth == "chipstring");
  const bool useExternalSynth = !midiOnly && !useChip &&
                                (channelId == "supersynth" ||
                                 ((channelId == "synth" || channelId == "melodic") && m_activeSynth != "chipstring" && !m_activeSynth.empty()));
  const bool isDrumChannel = (channelId == "drums" || channelId == "pads" || channelId == "sampler");
  if (midiOnly || useExternalSynth || (!useChip && !isDrumChannel)) {
    m_midiOut.push_back({0, uint8_t(0x90), uint8_t(std::clamp(midiNote,0,127)), uint8_t(std::clamp(velocity,1,127)), channelId});
    return;
  }
  if (m_chipStringSynth && useChip) {
    m_chipStringSynth->noteOn(midiNote, std::clamp(velocity, 1, 127) / 127.0f);
  } else {
    triggerMelodicNote(midiNote, velocity, -1, 0.0f, 0, 0.0f, m_melodicMixerChannel);
  }
  m_midiOut.push_back({0, uint8_t(0x90), uint8_t(std::clamp(midiNote,0,127)), uint8_t(std::clamp(velocity,1,127)), channelId});
}

void Engine::noteOffMelodic(int midiNote, const std::string& channelId) {
  const bool midiOnly = (channelId == "midi");
  const bool useChip = (channelId == "chipstring") ||
                       ((channelId == "synth" || channelId == "melodic") && m_activeSynth == "chipstring");
  const bool useExternalSynth = !midiOnly && !useChip &&
                                (channelId == "supersynth" ||
                                 ((channelId == "synth" || channelId == "melodic") && m_activeSynth != "chipstring" && !m_activeSynth.empty()));
  const bool isDrumChannel = (channelId == "drums" || channelId == "pads" || channelId == "sampler");
  const bool internal = useChip || (isDrumChannel && !midiOnly);
  if (internal) {
    releaseMelodicNote(midiNote);
    if (m_chipStringSynth && useChip) m_chipStringSynth->noteOff(midiNote);
  }
  m_midiOut.push_back({0, uint8_t(0x80), uint8_t(std::clamp(midiNote,0,127)), 0, channelId});
}

void Engine::scheduleMelodicNoteOff(int voice, int64_t framesRemaining) {
  if (voice < 0 || voice >= Dsp::kVoices) return;
  m_voiceNoteOffFrames[size_t(voice)] = framesRemaining;
}

void Engine::collectMidiOut(std::vector<MidiOutEvent>& out) {
  out.clear();
  out.swap(m_midiOut);
}

void Engine::beginRelease(int voice) {
  if (voice < 0 || voice >= Dsp::kVoices) return;
  if (!m_voiceActive[size_t(voice)]) return;
  const int64_t rf = m_voiceReleaseFrames[size_t(voice)];
  if (rf <= 0) { releaseVoice(voice); return; }
  // Ramp env to 0 over rf frames (approximate DSP step)
  const uint16_t step = uint16_t(std::clamp<int64_t>(std::max<int64_t>(1, 0xFFFF / std::max<int64_t>(1, rf / 32)), 1, 0xFFFF));
  writeVoiceRegister(uint8_t(voice), 4, (uint64_t(0) << 16) | uint64_t(step));
  m_voiceReleaseRemaining[size_t(voice)] = rf;
}

void Engine::releaseVoice(int voice) {
  if (voice < 0 || voice >= Dsp::kVoices) return;
  if (!m_voiceActive[size_t(voice)]) return;

  m_dsp.writeReg(0x0, uint16_t((3 << 8) | (voice & 0x1f)));
  m_dsp.writeReg(0x2, 0);
  m_voiceActive[size_t(voice)] = false;

  const int pad = m_voicePad[size_t(voice)];
  if (pad >= 0 && pad < 128) {
    PadState& state = m_padState[size_t(pad)];
    state.voices = std::max(0, state.voices - 1);
    if (state.voices == 0) state.active = false;
  }
  m_voicePad[size_t(voice)] = -1;
  m_voiceSlot[size_t(voice)] = -1;
  m_voiceSlice[size_t(voice)] = -1;
  m_voiceStartWord[size_t(voice)] = 0;
  m_voiceEndWord[size_t(voice)] = 0;
  m_voiceStep[size_t(voice)] = 0;
  m_voiceFramesRemaining[size_t(voice)] = 0;
  m_voiceLoop[size_t(voice)] = false;
  m_voiceAge[size_t(voice)] = 0;
  const int midiNote = m_voiceMidiNote[size_t(voice)];
  const FixedText<32> noteId = m_voiceNoteId[size_t(voice)];
  const FixedText<32> patternId = m_voicePatternId[size_t(voice)];
  m_voiceMidiNote[size_t(voice)] = -1;
  m_voiceNoteOffFrames[size_t(voice)] = -1;
  m_voiceReleaseRemaining[size_t(voice)] = -1;
  m_voiceReleaseFrames[size_t(voice)] = 0;
  m_voiceMuteGroup[size_t(voice)] = 0;
  m_voiceLayer[size_t(voice)] = -1;
  m_voiceNoteId[size_t(voice)].clear();
  m_voicePatternId[size_t(voice)].clear();
  if (m_inRender.load(std::memory_order_relaxed) && !noteId.empty()) {
    SequencerPlaybackEvent ev{};
    ev.on = 0;
    ev.pitch = uint8_t(std::clamp(midiNote >= 0 ? midiNote : pad, 0, 127));
    ev.isMelodic = midiNote >= 0 ? 1 : 0;
    ev.pad = int16_t(pad);
    ev.sampleOffset = 0;
    ev.absoluteSample = int64_t(m_absoluteSample);
    ev.beat = m_transport.positionBeats;
    auto copyFixed = [](char (&dst)[32], const FixedText<32>& src) {
      const size_t n = std::min(src.size(), sizeof(dst) - 1);
      std::memcpy(dst, src.c_str(), n);
      dst[n] = '\0';
    };
    copyFixed(ev.noteId, noteId);
    copyFixed(ev.patternId, patternId);
    m_sequencerPlaybackEvents.tryPush(ev);
  }
}

void Engine::flushAllNotes() {
  for (int v = 0; v < Dsp::kVoices; v++) releaseVoice(v);
  m_noteRepeatHeld.fill(false);
  m_pendingNoteOffs.clear();   // cancel scheduled note-offs; they must not hit a later voice
  for (auto& pno : m_padNoteOffs) pno = PadNoteOff{};
  for (auto& c : m_sequencerActiveNoteCount) c.store(0, std::memory_order_relaxed);
  if (m_chipStringSynth) m_chipStringSynth->allNotesOff();
  for (int ch = 0; ch < 16; ++ch)
    m_midiOut.push_back({0, uint8_t(0xB0 | ch), 123, 0});
}

void Engine::releaseAll() {
  flushAllNotes();
}

void Engine::setActiveSynth(const std::string& name) {
  if (name == m_activeSynth) return;
  m_panicRequested.store(true, std::memory_order_relaxed);
  m_activeSynth = name;
}

int Engine::activeVoiceCount() const {
  int count = 0;
  for (bool active : m_voiceActive) {
    if (active) count++;
  }
  return count;
}

std::vector<int> Engine::activeMidiNotes() const {
  std::vector<int> notes;
  notes.reserve(Dsp::kVoices);
  for (int i = 0; i < Dsp::kVoices; ++i) {
    if (!m_voiceActive[size_t(i)]) continue;
    const int n = m_voiceMidiNote[size_t(i)];
    if (n >= 0 && n <= 127) notes.push_back(n);
  }
  std::sort(notes.begin(), notes.end());
  notes.erase(std::unique(notes.begin(), notes.end()), notes.end());
  return notes;
}

std::vector<int> Engine::sequencerActiveMidiNotes() const {
  std::vector<int> notes;
  notes.reserve(16);
  for (int i = 0; i < 128; ++i) {
    if (m_sequencerActiveNoteCount[size_t(i)].load(std::memory_order_relaxed) > 0)
      notes.push_back(i);
  }
  return notes;
}

void Engine::updateMemory() {
  uint64_t bytes = 0;
  for (const auto& slot : m_slots) {
    bytes += uint64_t(slot.info.frames) * slot.info.channels * 2;
  }
  m_memory.liveBytes = bytes;
  m_memory.slotsUsed = uint32_t(m_slots.size());
}

void Engine::setMemoryLimits(uint64_t liveCapBytes, uint32_t slotCap) {
  m_memory.liveCap = std::max<uint64_t>(1, liveCapBytes);
  m_memory.slotsCap = std::max<uint32_t>(1, slotCap);
}

void Engine::setSequencerState(SequencerState state) {
  m_sequencer = std::move(state);
  if (m_transport.activePatternId.empty()) m_transport.activePatternId = m_sequencer.selectedPatternId;
  if (m_transport.activePatternId.empty() && !m_sequencer.patterns.empty()) {
    m_transport.activePatternId = m_sequencer.patterns.front().id;
  }
}

void Engine::setPlayModeSong(bool song) {
  m_transport.playModeSong = song;
  m_sequencer.playModeSong = song;
  m_hasScheduleBeat = false;
}

void Engine::setSequencerNotes(const std::string& patternId, const std::vector<NoteEvent>& notes) {
  for (auto& p : m_sequencer.patterns) {
    if (p.id == patternId) {
      p.notes = notes;
      return;
    }
  }
  Pattern p;
  p.id = patternId;
  p.name = patternId;
  p.notes = notes;
  m_sequencer.patterns.push_back(std::move(p));
  if (m_sequencer.selectedPatternId.empty()) m_sequencer.selectedPatternId = patternId;
  if (m_transport.activePatternId.empty()) m_transport.activePatternId = patternId;
}

int Engine::quantizePattern(const std::string& patternId, double gridBeats, double strength) {
  Pattern* target = nullptr;
  if (patternId.empty()) {
    const std::string& active = m_transport.activePatternId.empty()
        ? m_sequencer.selectedPatternId : m_transport.activePatternId;
    for (auto& p : m_sequencer.patterns) {
      if (!active.empty() && p.id == active) { target = &p; break; }
    }
  } else {
    for (auto& p : m_sequencer.patterns) {
      if (p.id == patternId) { target = &p; break; }
    }
  }
  if (target == nullptr) return 0;

  const double grid = std::max(1e-6, gridBeats);
  const double amount = std::clamp(strength, 0.0, 1.0);
  int changed = 0;
  for (auto& note : target->notes) {
    const double snapped = std::round(note.startBeat / grid) * grid;
    const double next = std::max(0.0, note.startBeat + (snapped - note.startBeat) * amount);
    if (std::abs(next - note.startBeat) > 1e-9) {
      note.startBeat = next;
      ++changed;
    }
  }
  return changed;
}

int Engine::humanizePattern(const std::string& patternId, double timingBeats,
                            double velocityAmount, uint32_t seed) {
  Pattern* target = nullptr;
  if (patternId.empty()) {
    const std::string& active = m_transport.activePatternId.empty()
        ? m_sequencer.selectedPatternId : m_transport.activePatternId;
    for (auto& p : m_sequencer.patterns) {
      if (!active.empty() && p.id == active) { target = &p; break; }
    }
  } else {
    for (auto& p : m_sequencer.patterns) {
      if (p.id == patternId) { target = &p; break; }
    }
  }
  if (target == nullptr) return 0;

  const double timing = std::clamp(timingBeats, 0.0, 4.0);
  const double velocity = std::clamp(velocityAmount, 0.0, 1.0);
  uint32_t state = seed != 0 ? seed : 0x9E3779B9u;
  const auto nextRand = [&state]() {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return double(state) / 4294967295.0; // 0..1
  };

  int changed = 0;
  for (auto& note : target->notes) {
    const double jitter = (nextRand() * 2.0 - 1.0) * timing;
    const double nextStart = std::max(0.0, note.startBeat + jitter);
    const int deltaVelocity = int(std::lround((nextRand() * 2.0 - 1.0) * velocity * 127.0));
    const int nextVelocity = std::clamp(note.velocity + deltaVelocity, 1, 127);
    if (std::abs(nextStart - note.startBeat) > 1e-9 || nextVelocity != note.velocity) {
      note.startBeat = nextStart;
      note.velocity = nextVelocity;
      ++changed;
    }
  }
  return changed;
}

void Engine::upsertPattern(const Pattern& pattern) {
  if (pattern.id.empty()) return;
  for (auto& p : m_sequencer.patterns) {
    if (p.id == pattern.id) { p = pattern; return; }
  }
  m_sequencer.patterns.push_back(pattern);
  if (m_sequencer.selectedPatternId.empty()) m_sequencer.selectedPatternId = pattern.id;
  if (m_transport.activePatternId.empty()) { m_transport.activePatternId = pattern.id; m_sequencer.activePatternId = pattern.id; }
}

NotationReport Engine::analyzeNotation(const Pattern& pattern) const {
  return mpc3000::analyzeNotation(pattern);
}

NotationReport Engine::analyzeCurrentNotation(const std::string& sourcePatternId) const {
  return mpc3000::analyzeSequence(m_sequencer, sourcePatternId);
}

Pattern Engine::applyChordProgression(const Progression& progression, const VoicingOptions& options, const std::string& generatedPatternId) {
  Pattern p;
  p.id = generatedPatternId.empty() ? "chord" : generatedPatternId;
  p.name = "Chord Progression";
  p.channelId = "generated.chord";
  p.laneKind = "melodic";
  p.lengthBeats = progression.lengthBeats;
  p.scaleRoot = progression.keyRootPc;
  p.scaleMode = progression.mode;
  p.notes = realizeProgression(progression, options);
  for (size_t i = 0; i < p.notes.size(); ++i) p.notes[i].id = "chord:" + std::to_string(i);
  upsertPattern(p);
  // Avoid missing already-scheduled notes after replacing a generated lane.
  m_hasScheduleBeat = false;
  m_lastScheduleBeat = 0.0;
  return p;
}

SessionPlayerResult Engine::applySessionPlayer(const SessionPlayerRequest& request) {
  // Message-thread/offline. No LLM / allocation on audio thread; applied atomically by replacing one generated Pattern.
  SessionPlayerRequest req = request;
  req.context = m_sequencer;
  if (req.source.id.empty()) {
    for (const auto& p : m_sequencer.patterns) {
      if (!isGeneratedNotationLane(p)) { req.source = p; break; }
    }
  }
  SessionPlayerResult result = renderSessionPlayer(req);
  upsertPattern(result.generated); // separate melodic lane; source untouched; stable NoteEvent::id
  m_hasScheduleBeat = false;
  m_lastScheduleBeat = 0.0;
  return result;
}

std::vector<std::string> Engine::listGeneratedTakes(const std::string& basePatternId) const {
  std::vector<std::string> out;
  const std::string prefix = basePatternId + "::take-";
  for (const auto& p : m_sequencer.patterns) {
    if (p.id == basePatternId || p.id.rfind(prefix, 0) == 0) out.push_back(p.id);
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::string Engine::nextGeneratedTakeId(const std::string& basePatternId) const {
  int maxN = 0;
  const std::string prefix = basePatternId + "::take-";
  for (const auto& p : m_sequencer.patterns) {
    if (p.id.rfind(prefix, 0) == 0) {
      const std::string tail = p.id.substr(prefix.size());
      try { maxN = std::max(maxN, std::stoi(tail)); } catch (const std::exception&) {}
    }
  }
  return basePatternId + "::take-" + std::to_string(maxN + 1);
}

bool Engine::promoteGeneratedTake(const std::string& takePatternId, const std::string& targetPatternId) {
  const Pattern* take = nullptr;
  for (const auto& p : m_sequencer.patterns) { if (p.id == takePatternId) { take = &p; break; } }
  if (!take) return false;
  Pattern promoted = *take;
  promoted.id = targetPatternId.empty() ? takePatternId : targetPatternId;
  if (targetPatternId.empty()) return false;
  // Preserve target metadata if it exists; replace notes as the comped result.
  for (const auto& p : m_sequencer.patterns) {
    if (p.id == promoted.id) {
      promoted.name = p.name.empty() ? promoted.name : p.name;
      promoted.channelId = p.channelId;
      promoted.laneKind = p.laneKind;
      promoted.scaleRoot = p.scaleRoot;
      promoted.scaleMode = p.scaleMode;
      promoted.foldScale = p.foldScale;
      promoted.automationLanes = p.automationLanes; // keep target automation
      break;
    }
  }
  if (promoted.name.empty()) promoted.name = "Comp";
  upsertPattern(promoted);
  m_hasScheduleBeat = false;
  m_lastScheduleBeat = 0.0;
  return true;
}

void Engine::upsertClip(const ArrangementClip& clip) {
  if (clip.id.empty()) return;
  for (auto& c : m_sequencer.clips) {
    if (c.id == clip.id) { c = clip; return; }
  }
  m_sequencer.clips.push_back(clip);
}

void Engine::deleteClip(const std::string& clipId) {
  auto& cs = m_sequencer.clips;
  cs.erase(std::remove_if(cs.begin(), cs.end(), [&](const ArrangementClip& c){ return c.id == clipId; }), cs.end());
}

void Engine::upsertSection(const SectionMarker& section) {
  if (section.id.empty()) return;
  SectionMarker normalized = section;
  if (!std::isfinite(normalized.startBeat) || normalized.startBeat < 0.0) normalized.startBeat = 0.0;
  if (!std::isfinite(normalized.lengthBeats) || normalized.lengthBeats < 1.0) normalized.lengthBeats = 1.0;
  for (auto& s : m_sequencer.sections) {
    if (s.id == normalized.id) { s = normalized; return; }
  }
  m_sequencer.sections.push_back(normalized);
}

void Engine::deleteSection(const std::string& sectionId) {
  auto& ss = m_sequencer.sections;
  ss.erase(std::remove_if(ss.begin(), ss.end(), [&](const SectionMarker& s){ return s.id == sectionId; }), ss.end());
}

void Engine::saveArrangement(const SavedArrangement& arrangement) {
  if (arrangement.id.empty()) return;
  for (auto& a : m_sequencer.arrangements) {
    if (a.id == arrangement.id) { a = arrangement; return; }
  }
  m_sequencer.arrangements.push_back(arrangement);
}

bool Engine::recallArrangement(const std::string& arrangementId) {
  for (const auto& a : m_sequencer.arrangements) {
    if (a.id == arrangementId) { m_sequencer.clips = a.clips; return true; }
  }
  return false;
}

void Engine::deleteArrangement(const std::string& arrangementId) {
  auto& as = m_sequencer.arrangements;
  as.erase(std::remove_if(as.begin(), as.end(), [&](const SavedArrangement& a){ return a.id == arrangementId; }), as.end());
}

void Engine::setActivePattern(const std::string& patternId) {
  m_transport.activePatternId = patternId;
  m_sequencer.selectedPatternId = patternId;
  m_sequencer.activePatternId = patternId;
}

void Engine::setLoop(bool enabled, double startBeat, double endBeat) {
  // Reject non-finite bounds; a NaN/inf loop would hang transport wrapping.
  if (!std::isfinite(startBeat) || !std::isfinite(endBeat)) return;
  if (endBeat < startBeat) std::swap(startBeat, endBeat);
  m_transport.loopEnabled = enabled;
  m_transport.loopStartBeat = startBeat;
  m_transport.loopEndBeat = endBeat;
  m_hasScheduleBeat = false;
}

void Engine::scheduleNoteOff(int pad, int64_t framesRemaining) {
  if (pad < 0 || pad >= 128) return;
  PadNoteOff* slot = nullptr;
  for (auto& pno : m_padNoteOffs) {
    if (pno.framesRemaining < 0) { if (slot == nullptr) slot = &pno; continue; }
  }
  // Reuse a free slot; excess events are dropped (bounded real-time queue).
  // Legacy callers use an empty note-id, which intentionally matches any voice
  // on the pad. Prefer replacing an existing legacy entry for this pad.
  for (auto& pno : m_padNoteOffs) {
    if (pno.framesRemaining >= 0 && pno.pad == pad && pno.noteId[0] == '\0') { slot = &pno; break; }
  }
  if (slot == nullptr) return;
  *slot = PadNoteOff{};
  slot->pad = pad;
  slot->framesRemaining = framesRemaining;
}

static double evalAutomationLane(const AutomationLane& lane, double beat, double patternLen) {
  if (lane.points.empty() || !lane.enabled) return -1.0;
  std::vector<AutomationPoint> pts = lane.points;
  std::sort(pts.begin(), pts.end(), [](const auto& a, const auto& b){ return a.beat < b.beat; });
  // wrap beat into pattern length for looping lanes
  double b = beat;
  if (patternLen > 0.0) { b = std::fmod(b, patternLen); if (b < 0) b += patternLen; }
  if (b <= pts.front().beat) return std::clamp(pts.front().value, 0.0, 1.0);
  if (b >= pts.back().beat) return std::clamp(pts.back().value, 0.0, 1.0);
  for (size_t i = 1; i < pts.size(); ++i) {
    const auto& p0 = pts[i-1]; const auto& p1 = pts[i];
    if (b > p1.beat) continue;
    const double span = std::max(1e-9, p1.beat - p0.beat);
    const double t = std::clamp((b - p0.beat) / span, 0.0, 1.0);
    const std::string curve = lane.curve.empty() ? "linear" : lane.curve;
    if (curve == "step") return std::clamp(p0.value, 0.0, 1.0);
    if (curve == "smooth") {
      // cubic bezier in value space with optional handles; approximate with bezier x solve via linear scan
      auto toN = [&](double beatV, double valV){ return std::pair<double,double>{(beatV-p0.beat)/span, std::clamp(valV,0.0,1.0)}; };
      auto [x1,y1] = p0.hasHandleOut ? toN(p0.handleOutBeat, p0.handleOutValue) : std::pair<double,double>{0.1 + 0.8*std::clamp(lane.tension,0.0,1.0), p0.value};
      auto [x2,y2] = p1.hasHandleIn  ? toN(p1.handleInBeat,  p1.handleInValue)  : std::pair<double,double>{1.0 - (0.1 + 0.8*std::clamp(lane.tension,0.0,1.0)), p1.value};
      if (!p0.hasHandleOut) y1 = std::clamp(p0.value,0.0,1.0);
      if (!p1.hasHandleIn)  y2 = std::clamp(p1.value,0.0,1.0);
      // find u for x(u) ~= t
      double u = t;
      for (int it=0; it<8; ++it) {
        const double mt=1.0-u;
        const double x = 3*mt*mt*u*x1 + 3*mt*u*u*x2 + u*u*u;
        const double dx = 3*mt*mt*x1 + 6*mt*u*(x2-x1) + 3*u*u*(1.0-x2);
        if (std::abs(dx) < 1e-6) break;
        u = std::clamp(u - (x - t)/dx, 0.0, 1.0);
      }
      const double mt=1.0-u;
      const double y = mt*mt*mt*std::clamp(p0.value,0.0,1.0) + 3*mt*mt*u*y1 + 3*mt*u*u*y2 + u*u*u*std::clamp(p1.value,0.0,1.0);
      return std::clamp(y, 0.0, 1.0);
    }
    // linear
    return std::clamp(p0.value + (p1.value - p0.value) * t, 0.0, 1.0);
  }
  return std::clamp(pts.back().value, 0.0, 1.0);
}

void Engine::applyAutomation(double beat) {
  double b = beat;
  if (m_transport.loopEnabled && m_transport.loopEndBeat > m_transport.loopStartBeat) {
    const double ls = m_transport.loopStartBeat, le = m_transport.loopEndBeat, ll = le - ls;
    if (b >= le) { b = ls + std::fmod(b - ls, ll); }
    if (b < ls) b = ls;
  }
  auto pushFilterToVoices = [&](double cutoffNorm, double resNorm) {
    // NaN-safe: std::clamp passes NaN through; float->int of NaN is UB.
    const FilterRegisters reg = filterRegisters(cutoffNorm, resNorm);
    const uint32_t hi = (uint32_t(reg.cutoff) | uint32_t(reg.resonance));
    for (int v = 0; v < Dsp::kVoices; ++v) {
      if (!m_voiceActive[size_t(v)]) continue;
      m_voiceFilterCutoffNorm[size_t(v)] = cutoffNorm;
      m_voiceFilterResNorm[size_t(v)] = resNorm;
      writeVoiceRegister(uint8_t(v), 5, uint64_t(hi) << 16);
      writeVoiceRegister(uint8_t(v), 6, (uint64_t(hi) << 16) | 0x0000u);
    }
  };
  bool filterTouched = false;
  double filtCut = m_params.getNormalized("pad.0.cutoff");
  double filtRes = m_params.getNormalized("pad.0.reso");  // param id is "reso", not "resonance"
  auto applyLanes = [&](const Pattern& pat, double localBeat) {
    const double patLen = std::max(0.25, pat.lengthBeats);
    for (const auto& lane : pat.automationLanes) {
      if (!lane.enabled || lane.points.empty()) continue;
      const double v = evalAutomationLane(lane, localBeat, patLen);
      if (!std::isfinite(v) || v < 0.0) continue;  // never inject NaN into params
      const std::string& target = lane.target;
      if (target.rfind("param:", 0) == 0) {
        m_params.setNormalized(target.substr(6), v);
        if (target.find("cutoff") != std::string::npos) { filtCut = v; filterTouched = true; }
        if (target.find("reso") != std::string::npos || target.find("resonance") != std::string::npos) { filtRes = v; filterTouched = true; }
      } else if (target.rfind("cc:", 0) == 0) {
        const int cc = std::atoi(target.substr(3).c_str());
        auto setAllPads = [&](const char* suffix, double val) {
          for (int p = 0; p < 128; ++p) m_params.setNormalized(std::string("pad.") + std::to_string(p) + "." + suffix, val);
        };
        switch (cc) {
          case 1:  m_params.setNormalized("mod", v); setAllPads("mod", v); break;
          case 7:  m_params.setNormalized("master.gain", v); setAllPads("level", v); break;
          case 10: m_params.setNormalized("mix.master.pan", v); setAllPads("pan", v); break;
          case 11: m_params.setNormalized("expression", v); setAllPads("level", v); break;
          case 71: m_params.setNormalized("reso", v); setAllPads("reso", v); filtRes = v; filterTouched = true; break;
          case 72: m_params.setNormalized("release", v); setAllPads("release", v); break;
          case 73: m_params.setNormalized("attack", v); setAllPads("attack", v); break;
          case 74: m_params.setNormalized("cutoff", v); setAllPads("cutoff", v); filtCut = v; filterTouched = true; break;
          case 75: m_params.setNormalized("decay", v); setAllPads("decay", v); break;
          default: m_params.setNormalized(std::string("cc.") + std::to_string(cc), v); break;
        }
      }
    }
  };

  if (m_transport.playModeSong) {
    for (const auto& clip : m_sequencer.clips) {
      if (clip.mute) continue;
      const double cStart = clip.startBeat;
      const double cEnd = clip.startBeat + clip.lengthBeat;
      if (b < cStart || b >= cEnd) continue;
      for (const auto& pat : m_sequencer.patterns) {
        if (pat.id != clip.patternId) continue;
        applyLanes(pat, b - cStart + clip.offsetBeat);
        break;
      }
    }
  } else {
    const std::string pid = m_transport.activePatternId.empty() ? m_sequencer.selectedPatternId : m_transport.activePatternId;
    for (const auto& pat : m_sequencer.patterns) {
      if (pat.id == pid) { applyLanes(pat, b); break; }
    }
  }
  if (filterTouched) pushFilterToVoices(filtCut, filtRes);
}

void Engine::scheduleSequencer(double startBeat, double endBeat, int blockFrames, std::vector<ScheduledTrigger>& out) {
  if (!m_transport.playing || m_sampleRate <= 0.0 || blockFrames <= 0) return;
  // Reject non-finite transport; beatsPerSample<=0 already returns, NaN does not.
  if (!std::isfinite(m_transport.tempo)) return;
  const double beatsPerSample = (m_transport.tempo / 60.0) / m_sampleRate;
  if (!std::isfinite(beatsPerSample) || beatsPerSample <= 0.0) return;

  const double loopStart = m_transport.loopEnabled && std::isfinite(m_transport.loopStartBeat) ? m_transport.loopStartBeat : 0.0;
  const double loopEnd = m_transport.loopEnabled && std::isfinite(m_transport.loopEndBeat) ? m_transport.loopEndBeat : 1e9;
  const double loopLen = (loopEnd > loopStart && std::isfinite(loopEnd - loopStart)) ? (loopEnd - loopStart) : 1e9;

  auto beatToOffset = [&](double beat) -> int {
    double s = (beat - startBeat) / beatsPerSample;
    if (!std::isfinite(s)) s = 0.0;  // NaN/Inf beat would make llround UB
    // Clamp the rounded value inside int range before narrowing.
    double r = std::llround(s);
    if (!std::isfinite(r)) r = 0.0;
    r = std::clamp(r, -1.0e9, 1.0e9);
    return std::clamp(int(std::llround(r)), 0, blockFrames - 1);
  };

  auto emitPatternWindow = [&](const Pattern& pat, double wStart, double wEnd, double baseBeat) {
    const double patLen = std::max(0.25, pat.lengthBeats);
    const double swingPct = std::clamp(m_transport.swing, 0.0, 100.0);
    const double swingDelay = (swingPct - 50.0) / 100.0 * 0.5; // beats, applied to odd 16ths
    for (const auto& n : pat.notes) {
      if (n.mute) continue;
      double noteStart = std::fmod(n.startBeat, patLen);
      if (noteStart < 0) noteStart += patLen;
      // consider repetitions in window
      for (double ns = noteStart - patLen; ns < wEnd + 0.25; ns += patLen) {
        double swungNs = ns;
        if (swingDelay > 0.0001) {
          const double step = ns / 0.25;
          const long long stepI = (long long)std::llround(step);
          if (std::abs(step - double(stepI)) < 0.01 && (stepI % 2 != 0)) swungNs += swingDelay;
        }
        if (swungNs < wStart || swungNs >= wEnd) continue;
        const double absBeat = baseBeat + (swungNs - wStart);
        const int off = beatToOffset(absBeat);
        const int vel = std::clamp(n.velocity, 1, 127);
        const bool isMidiOut = (pat.channelId == "midi");
        const bool isSynthChannel = (pat.channelId == "synth" || pat.channelId == "chipstring" || pat.channelId == "supersynth" || pat.channelId == "melodic");
        const bool isMelodic = isMidiOut || pat.laneKind == "melodic" || isSynthChannel;
        const int midiChannel = 0;

        ScheduledTrigger on;
        on.sampleOffset = off;
        on.velocity = vel;
        on.noteOff = false;
        on.noteId = n.id;
        on.patternId = pat.id;
        on.channelId = pat.channelId;
        on.pan = float(n.pan);
        on.releaseBeat = float(n.releaseBeat);
        on.cc74 = n.cc74;

        if (isMelodic) {
          on.pad = -1;
          on.midiNote = std::clamp(n.pitch, 0, 127);
          on.midiChannel = midiChannel;
        } else {
          on.pad = pat.absolutePads
              ? std::clamp(n.pitch, 0, 127)
              : std::clamp((m_project.bank * 16) + std::clamp(n.pitch, 0, 15), 0, 127);
          on.midiNote = -1;
        }
        out.push_back(on);

        // note-off
        // Sanitize note length: non-finite would make llround UB and offFrames overflow.
        double lengthBeat = std::isfinite(n.lengthBeat) ? n.lengthBeat : 0.25;
        lengthBeat = std::clamp(lengthBeat, 0.0, 1.0e7);
        double framesD = (lengthBeat * 60.0 / m_transport.tempo) * m_sampleRate;
        if (!std::isfinite(framesD)) framesD = 0.0;
        framesD = std::clamp(framesD, 0.0, 1.0e9);  // stay well inside int64_t/int range
        const int64_t noteFrames = std::max<int64_t>(1, int64_t(std::llround(framesD)));
        const int64_t offFrames = int64_t(off) + noteFrames;
        ScheduledTrigger offT;
        offT.velocity = 0;
        offT.noteOff = true;
        offT.noteId = n.id;
        offT.patternId = pat.id;
        offT.channelId = pat.channelId;
        offT.midiChannel = midiChannel;
        if (isMelodic) {
          offT.pad = -1;
          offT.midiNote = std::clamp(n.pitch, 0, 127);
          if (offFrames < blockFrames) { offT.sampleOffset = int(offFrames); out.push_back(offT); }
          else if (m_pendingNoteOffs.size() < size_t(1024) &&
                   m_pendingNoteOffs.size() < m_pendingNoteOffs.capacity()) {
            offT.sampleOffset = int(offFrames - blockFrames); m_pendingNoteOffs.push_back(offT);
          } // bounded scheduled-note queue; excess events are dropped rather than allocating unboundedly
        } else {
          const int pad = pat.absolutePads
              ? std::clamp(n.pitch, 0, 127)
              : std::clamp((m_project.bank * 16) + std::clamp(n.pitch, 0, 15), 0, 127);
          offT.pad = pad;
          offT.midiNote = -1;
          if (offFrames < blockFrames) { offT.sampleOffset = int(offFrames); out.push_back(offT); }
          else {
            auto copyFixed = [](char* dst, size_t cap, const char* src) {
              const size_t n = std::min(std::strlen(src), cap - 1);
              std::memcpy(dst, src, n);
              dst[n] = '\0';
            };
            PadNoteOff* slot = nullptr;
            for (auto& pno : m_padNoteOffs) {
              if (pno.framesRemaining >= 0 && pno.pad == pad &&
                  std::strcmp(pno.noteId, offT.noteId.c_str()) == 0) { slot = &pno; break; }
            }
            if (slot == nullptr) {
              for (auto& pno : m_padNoteOffs)
                if (pno.framesRemaining < 0) { slot = &pno; break; }
            }
            if (slot != nullptr) {
              *slot = PadNoteOff{};
              slot->pad = pad;
              slot->framesRemaining = offFrames - blockFrames;
              copyFixed(slot->noteId, sizeof(slot->noteId), offT.noteId.c_str());
              copyFixed(slot->patternId, sizeof(slot->patternId), offT.patternId.c_str());
              copyFixed(slot->channelId, sizeof(slot->channelId), offT.channelId.c_str());
            } // bounded queue: excess scheduled note-offs are dropped
          }
        }
      }
    }
  };

  // Walk timeline in transport-beat space, splitting at loop wraps
  double segStart = startBeat;
  int guard = 0;
  while (segStart < endBeat - 1e-9 && guard++ < 16) {
    double segEnd = endBeat;
    double wrappedStart = segStart;
    double wrappedEnd = segEnd;
    if (m_transport.loopEnabled && loopEnd > loopStart) {
      // normalize segStart into loop for window calculation (bounded; no `while`)
      double normStart = segStart;
      if (std::isfinite(normStart) && loopLen > 0.0 && std::isfinite(loopLen)) {
        if (normStart >= loopEnd || normStart < loopStart) {
          double rel = std::fmod(normStart - loopStart, loopLen);
          if (rel < 0.0) rel += loopLen;
          if (!std::isfinite(rel)) rel = 0.0;
          normStart = loopStart + rel;
        }
      } else if (!std::isfinite(normStart)) {
        normStart = loopStart;
      }
      double normEnd = normStart + (segEnd - segStart);
      if (normEnd > loopEnd) normEnd = loopEnd;
      wrappedStart = normStart;
      wrappedEnd = normEnd;
      segEnd = segStart + (wrappedEnd - wrappedStart);
    }

    if (m_transport.playModeSong) {
      for (const auto& clip : m_sequencer.clips) {
        if (clip.mute) continue;
        const double cStart = clip.startBeat;
        const double cEnd = clip.startBeat + clip.lengthBeat;
        const double wS = std::max(wrappedStart, cStart);
        const double wE = std::min(wrappedEnd, cEnd);
        if (wE <= wS) continue;
        const Pattern* pat = nullptr;
        for (const auto& p : m_sequencer.patterns) if (p.id == clip.patternId) { pat = &p; break; }
        if (!pat) continue;
        const double localS = wS - cStart + clip.offsetBeat;
        const double localE = wE - cStart + clip.offsetBeat;
        emitPatternWindow(*pat, localS, localE, segStart + (wS - wrappedStart));
      }
    } else {
      const std::string patId = !m_transport.activePatternId.empty() ? m_transport.activePatternId : m_sequencer.selectedPatternId;
      const Pattern* pat = nullptr;
      for (const auto& p : m_sequencer.patterns) if (p.id == patId) { pat = &p; break; }
      if (!pat && !m_sequencer.patterns.empty()) pat = &m_sequencer.patterns.front();
      if (pat) {
        const double patLen = std::max(0.25, pat->lengthBeats);
        // map transport window to pattern window (pattern loops by its own length)
        double pS = std::fmod(std::max(0.0, wrappedStart - loopStart), patLen);
        double pE = pS + (wrappedEnd - wrappedStart);
        // may wrap pattern multiple times; handle by splitting
        double cursorB = segStart;
        double curPS = pS;
        double remain = pE - pS;
        while (remain > 1e-9) {
          double chunk = std::min(remain, patLen - curPS);
          if (chunk <= 1e-9) { curPS = 0.0; continue; }
          emitPatternWindow(*pat, curPS, curPS + chunk, cursorB);
          cursorB += chunk;
          remain -= chunk;
          curPS = std::fmod(curPS + chunk, patLen);
        }
      }
    }

    if (!(m_transport.loopEnabled && loopEnd > loopStart) || segEnd >= endBeat - 1e-9) break;
    segStart = segEnd;
    if (wrappedEnd >= loopEnd - 1e-9) {
      // loop wrapped - continue at next unwrapped segment, but transport will wrap. Our baseBeat mapping is linear in unwrapped space.
      // We already advanced segStart by wrapped chunk; continue to fill rest of block.
      continue;
    }
    break;
  }
}

namespace {
uint64_t fnv1a64(const std::string& s) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
  return h;
}
std::string hex64(uint64_t v) {
  static const char* k = "0123456789abcdef";
  std::string out(16, '0');
  for (int i = 15; i >= 0; --i) { out[size_t(i)] = k[v & 0xF]; v >>= 4; }
  return out;
}
} // namespace

static double detectBpmFromBuffer(const std::vector<float>& mono, uint32_t sampleRate) {
  if (mono.size() < sampleRate / 2 || sampleRate == 0) return 0.0;
  const size_t win = std::max<size_t>(256, sampleRate / 100); // ~10ms
  const size_t hop = std::max<size_t>(128, win / 2);
  std::vector<float> env;
  env.reserve(mono.size() / hop + 1);
  for (size_t i = 0; i + win <= mono.size(); i += hop) {
    double sum = 0.0;
    for (size_t j = 0; j < win; ++j) { const float v = mono[i+j]; sum += double(v) * double(v); }
    env.push_back(float(std::sqrt(sum / double(win))));
  }
  if (env.size() < 8) return 0.0;
  // onset envelope: positive differences
  std::vector<float> od(env.size(), 0.0f);
  for (size_t i = 1; i < env.size(); ++i) { float d = env[i] - env[i-1]; od[i] = d > 0 ? d : 0.0f; }
  // normalize
  float mx = 0.0f; for (float v : od) mx = std::max(mx, v);
  if (mx > 1e-9f) for (float& v : od) v /= mx;
  // autocorrelation for BPM 60-200
  const double hopSec = double(hop) / double(sampleRate);
  const int minBpm = 60, maxBpm = 200;
  const int minLag = std::max<int>(1, int(std::floor(60.0 / maxBpm / hopSec)));
  const int maxLag = std::min<int>(int(od.size()) - 2, int(std::ceil(60.0 / minBpm / hopSec)));
  if (maxLag <= minLag) return 0.0;
  double bestScore = -1.0; int bestLag = minLag;
  for (int lag = minLag; lag <= maxLag; ++lag) {
    double s = 0.0, n = 0.0;
    for (int i = lag; i < int(od.size()); ++i) { s += double(od[size_t(i)]) * double(od[size_t(i-lag)]); n += 1.0; }
    if (n > 0) s /= n;
    // bias slightly toward common tempos
    const double bpm = 60.0 / (double(lag) * hopSec);
    const double bias = 1.0 + 0.02 * std::exp(-std::pow((bpm - 120.0) / 40.0, 2.0));
    s *= bias;
    if (s > bestScore) { bestScore = s; bestLag = lag; }
  }
  double bpm = 60.0 / (double(bestLag) * hopSec);
  // fold to 60-200
  while (bpm < 60.0) bpm *= 2.0;
  while (bpm > 200.0) bpm *= 0.5;
  return bpm;
}

static std::vector<std::vector<float>> signalsmithTimePitch(const std::vector<std::vector<float>>& chans,
                                                           double timeRatio, double semitones,
                                                           uint32_t sampleRate) {
  if (chans.empty()) return {};
  const size_t inN = chans[0].size();
  if (inN == 0) return chans;
  const double ratio = std::clamp(timeRatio, 0.01, 100.0);
  const size_t outN = std::max<size_t>(1, size_t(std::llround(double(inN) * ratio)));
  if (std::abs(ratio - 1.0) < 1e-6 && std::abs(semitones) < 1e-6) return chans;

  signalsmith::stretch::SignalsmithStretch<float> stretch;
  stretch.presetDefault(int(chans.size()), float(sampleRate));

  if (std::abs(semitones) > 1e-6) stretch.setTransposeSemitones(float(semitones));

  std::vector<std::vector<float>> out(chans.size(), std::vector<float>(outN, 0.0f));

  // exact() needs enough input for seek. For short samples, pad input and trim output.
  const int seekLen = stretch.outputSeekLength(float(double(inN) / double(outN > 0 ? outN : 1)));
  const int minIn = std::max(seekLen, stretch.inputLatency() + stretch.outputLatency() + 1);
  if (int(inN) < minIn) {
    // pad input with zeros at end to satisfy exact() requirements
    std::vector<std::vector<float>> padded(chans.size(), std::vector<float>(size_t(minIn), 0.0f));
    for (size_t c = 0; c < chans.size(); ++c)
      std::copy(chans[c].begin(), chans[c].end(), padded[c].begin());
    const size_t paddedOutN = std::max<size_t>(1, size_t(std::llround(double(padded[0].size()) * ratio)));
    std::vector<std::vector<float>> paddedOut(chans.size(), std::vector<float>(paddedOutN, 0.0f));
    bool ok = stretch.exact(padded, int(padded[0].size()), paddedOut, int(paddedOutN));
    if (!ok) {
      // Fallback: simple linear resample
      for (size_t c = 0; c < chans.size(); ++c) {
        for (size_t i = 0; i < outN; ++i) {
          const double pos = double(i) * double(inN) / double(outN);
          const size_t i0 = std::min(inN - 1, size_t(pos));
          const size_t i1 = std::min(inN - 1, i0 + 1);
          const double f = pos - double(size_t(pos));
          out[c][i] = float(double(chans[c][i0]) * (1.0 - f) + double(chans[c][i1]) * f);
        }
      }
      return out;
    }
    for (size_t c = 0; c < chans.size(); ++c)
      std::copy_n(paddedOut[c].begin(), std::min(outN, paddedOutN), out[c].begin());
    return out;
  }

  bool ok = stretch.exact(chans, int(inN), out, int(outN));
  if (!ok) {
    // fallback: linear resample preserving length ratio
    for (size_t c = 0; c < chans.size(); ++c) {
      for (size_t i = 0; i < outN; ++i) {
        const double pos = double(i) * double(inN) / double(outN);
        const size_t i0 = std::min(inN - 1, size_t(pos));
        const size_t i1 = std::min(inN - 1, i0 + 1);
        const double f = pos - double(size_t(pos));
        out[c][i] = float(double(chans[c][i0]) * (1.0 - f) + double(chans[c][i1]) * f);
      }
    }
  }
  return out;
}

int64_t Engine::findNearestZeroCrossing(uint32_t frame, uint32_t radius) const {
  if (m_currentSlot < 0 || m_currentSlot >= int(m_slots.size())) return -1;
  const auto& slot = m_slots[size_t(m_currentSlot)];
  if (slot.info.frames == 0 || slot.info.channels == 0) return -1;
  const uint32_t frames = slot.info.frames;
  const uint16_t channels = slot.info.channels;
  const uint8_t* base = m_dsp.waveData() + size_t(slot.waveBaseWords) * 2;
  auto sampleAt = [&](uint32_t f, uint16_t ch) -> int16_t {
    const size_t word = size_t(f) * channels + std::min<uint16_t>(ch, uint16_t(channels - 1));
    int16_t v = 0;
    std::memcpy(&v, base + word * 2, sizeof(v));
    return v;
  };
  const uint32_t f0 = std::min(frame, frames > 0 ? frames - 1 : 0);
  const uint32_t r = std::max<uint32_t>(1, radius);
  for (uint32_t offset = 0; offset <= r; ++offset) {
    const int64_t candidates[2] = { int64_t(f0) - int64_t(offset), int64_t(f0) + int64_t(offset) };
    const int count = offset == 0 ? 1 : 2;
    for (int i = 0; i < count; ++i) {
      const int64_t f = candidates[i];
      if (f <= 0 || f >= int64_t(frames)) continue;
      const int16_t a = sampleAt(uint32_t(f - 1), 0);
      const int16_t b = sampleAt(uint32_t(f), 0);
      if ((a >= 0) != (b >= 0)) return f;
    }
  }
  return -1;
}

bool Engine::undoSampleEdit(std::string* error) {
  if (m_sampleUndoStack.empty()) { if (error) *error = "no sample edit to undo"; return false; }
  const auto& top = m_sampleUndoStack.back();
  if (m_currentSlot < 0 || m_currentSlot != top.slot || m_currentSlot >= int(m_slots.size())) {
    m_sampleUndoStack.clear();
    m_sampleRedoStack.clear();
    if (error) *error = "sample changed; cannot undo";
    return false;
  }
  auto& slot = m_slots[size_t(m_currentSlot)];
  uint8_t* wave = m_dsp.waveData();
  const uint32_t base = slot.waveBaseWords;
  const uint16_t ch = slot.info.channels >= 2 ? 2 : 1;
  const uint32_t frames = slot.info.frames;
  const size_t bytes = size_t(frames) * size_t(ch) * 2u;

  SampleUndoEntry redoEntry;
  redoEntry.slot = m_currentSlot;
  redoEntry.slotState = slot;
  redoEntry.slices = m_slices;
  redoEntry.sample = m_sample;
  redoEntry.sampleChannels = m_sampleChannels;
  redoEntry.wave.assign(wave + size_t(base) * 2u, wave + size_t(base) * 2u + bytes);
  if (m_sampleRedoStack.size() >= kMaxSampleUndo) m_sampleRedoStack.erase(m_sampleRedoStack.begin());
  m_sampleRedoStack.push_back(std::move(redoEntry));

  auto entry = std::move(m_sampleUndoStack.back());
  m_sampleUndoStack.pop_back();
  const uint32_t restoreBase = entry.slotState.waveBaseWords;
  const size_t restoreBytes = entry.wave.size();
  if (restoreBytes > 0) std::memcpy(wave + size_t(restoreBase) * 2u, entry.wave.data(), restoreBytes);
  slot = entry.slotState;
  m_slices = entry.slices;
  slot.slices = m_slices;
  m_sample = entry.sample;
  m_sampleChannels = entry.sampleChannels;
  updateMemory();
  return true;
}

bool Engine::redoSampleEdit(std::string* error) {
  if (m_sampleRedoStack.empty()) { if (error) *error = "no sample edit to redo"; return false; }
  const auto& top = m_sampleRedoStack.back();
  if (m_currentSlot < 0 || m_currentSlot != top.slot || m_currentSlot >= int(m_slots.size())) {
    m_sampleUndoStack.clear();
    m_sampleRedoStack.clear();
    if (error) *error = "sample changed; cannot redo";
    return false;
  }
  auto& slot = m_slots[size_t(m_currentSlot)];
  uint8_t* wave = m_dsp.waveData();
  const uint32_t base = slot.waveBaseWords;
  const uint16_t ch = slot.info.channels >= 2 ? 2 : 1;
  const uint32_t frames = slot.info.frames;
  const size_t bytes = size_t(frames) * size_t(ch) * 2u;

  SampleUndoEntry undoEntry;
  undoEntry.slot = m_currentSlot;
  undoEntry.slotState = slot;
  undoEntry.slices = m_slices;
  undoEntry.sample = m_sample;
  undoEntry.sampleChannels = m_sampleChannels;
  undoEntry.wave.assign(wave + size_t(base) * 2u, wave + size_t(base) * 2u + bytes);
  if (m_sampleUndoStack.size() >= kMaxSampleUndo) m_sampleUndoStack.erase(m_sampleUndoStack.begin());
  m_sampleUndoStack.push_back(std::move(undoEntry));

  auto entry = std::move(m_sampleRedoStack.back());
  m_sampleRedoStack.pop_back();
  const uint32_t restoreBase = entry.slotState.waveBaseWords;
  const size_t restoreBytes = entry.wave.size();
  if (restoreBytes > 0) std::memcpy(wave + size_t(restoreBase) * 2u, entry.wave.data(), restoreBytes);
  slot = entry.slotState;
  m_slices = entry.slices;
  slot.slices = m_slices;
  m_sample = entry.sample;
  m_sampleChannels = entry.sampleChannels;
  updateMemory();
  return true;
}

bool Engine::editSample(const std::string& op, double a, double b, double c, std::string* error) {
  (void)c;
  if (m_currentSlot < 0 || m_currentSlot >= int(m_slots.size()) || !m_sample) {
    if (error) *error = "no sample loaded";
    return false;
  }
  auto& slot = m_slots[size_t(m_currentSlot)];
  uint8_t* wave = m_dsp.waveData();
  const uint32_t base = slot.waveBaseWords;
  const uint16_t ch = slot.info.channels >= 2 ? 2 : 1;
  const uint32_t frames = slot.info.frames;
  if (frames == 0) { if (error) *error = "empty sample"; return false; }

  const bool mutating = !(op == "copy" || op == "detectBpm");
  if (mutating) {
    m_sampleRedoStack.clear();
    SampleUndoEntry entry;
    entry.slot = m_currentSlot;
    entry.slotState = slot;
    entry.slices = m_slices;
    entry.sample = m_sample;
    entry.sampleChannels = m_sampleChannels;
    const size_t bytes = size_t(frames) * size_t(ch) * 2u;
    entry.wave.assign(wave + size_t(base) * 2u, wave + size_t(base) * 2u + bytes);
    if (m_sampleUndoStack.size() >= kMaxSampleUndo) m_sampleUndoStack.erase(m_sampleUndoStack.begin());
    m_sampleUndoStack.push_back(std::move(entry));
  }
  // A request that is rejected must not leave a snapshot behind: dropping it
  // keeps Undo from restoring a state the user never changed.
  auto fail = [&](const std::string& msg) -> bool {
    if (mutating && !m_sampleUndoStack.empty()) m_sampleUndoStack.pop_back();
    if (error) *error = msg;
    return false;
  };

  auto readS = [&](uint32_t frame, uint16_t cch)->int16_t {
    const uint32_t w = base + frame * ch + cch;
    return int16_t(uint16_t(wave[w*2]) | (uint16_t(wave[w*2+1]) << 8));
  };
  auto writeS = [&](uint32_t frame, uint16_t cch, int16_t s) {
    const uint32_t w = base + frame * ch + cch;
    wave[w*2] = uint8_t(uint16_t(s) & 0xff);
    wave[w*2+1] = uint8_t((uint16_t(s) >> 8) & 0xff);
  };
  auto clampS = [](double v)->int16_t {
    if (!std::isfinite(v)) return int16_t(0);  // never feed NaN/Inf to lround or int conversion
    v = std::clamp(v, -32768.0, 32767.0);
    const long rounded = std::lround(v);
    return int16_t(std::clamp(rounded, -32768L, 32767L));
  };

  const bool trimOp = (op == "trim" || op == "extract");
  if (trimOp) {
    if (!std::isfinite(a) || !std::isfinite(b)) return fail("invalid trim range");
    // Reversed explicit ranges are invalid; b<=0 retains the legacy "to end"
    // convention. Out-of-range positive bounds are safely clamped below.
    if (b > 0.0 && b < a) return fail("invalid trim range");
    if (a < 0.0) a = 0.0;
    if (a > double(frames)) a = double(frames);
    if (b > double(frames)) b = double(frames);
  } else {
    if (!std::isfinite(a)) a = 0.0;
    if (!std::isfinite(b)) b = 0.0;
    if (!std::isfinite(c)) c = 0.0;
  }

  const uint32_t startF = uint32_t(std::clamp(a, 0.0, double(frames)));
  const uint32_t endF = uint32_t(std::clamp(b <= 0.0 ? double(frames) : b, double(startF), double(frames)));

  if (op == "normalize") {
    // Normalize the active range when one is given (MPC normalizes the
    // selection). A bare call with no range still normalizes the whole sample.
    const bool ranged = b > 0.0 && endF > startF;
    const uint32_t normStart = ranged ? startF : 0u;
    const uint32_t normEnd = ranged ? endF : frames;
    int16_t peak = 0;
    for (uint32_t f=normStart; f<normEnd; ++f) for (uint16_t c2=0;c2<ch;++c2) peak = std::max<int16_t>(peak, int16_t(std::abs(int(readS(f,c2)))));
    if (peak <= 0) return true;
    const double g = 32767.0 / double(peak);
    for (uint32_t f=normStart; f<normEnd; ++f) for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2, clampS(readS(f,c2)*g));
  } else if (op == "reverse") {
    const uint32_t sF = startF, eF = std::max(sF+1, endF);
    for (uint32_t i=0; i < (eF-sF)/2; ++i) {
      const uint32_t f1=sF+i, f2=eF-1-i;
      for (uint16_t c2=0;c2<ch;++c2){ int16_t tmp=readS(f1,c2); writeS(f1,c2,readS(f2,c2)); writeS(f2,c2,tmp); }
    }
  } else if (op == "gain") {
    const double g = std::pow(10.0, a / 20.0); // a in dB
    const uint32_t sF=startF, eF=endF==0?frames:endF;
    for (uint32_t f=sF; f<eF; ++f) for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2, clampS(readS(f,c2)*g));
  } else if (op == "fadeIn" || op == "fadeOut") {
    const uint32_t sF=startF, eF=endF==0?frames:endF;
    const uint32_t len = std::max<uint32_t>(1, eF-sF);
    for (uint32_t f=sF; f<eF; ++f) {
      double t = double(f-sF)/double(len);
      double g = (op=="fadeIn") ? t : (1.0-t);
      for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2, clampS(readS(f,c2)*g));
    }
  } else if (op == "bitReduce") {
    const int bits = int(std::clamp(a, 1.0, 16.0));
    const int shift = 16 - bits;
    // `a` is the bit depth for this op, not a range start: reduce the whole
    // sample (a range can still be given with `b`).
    const uint32_t sF = 0, eF = frames;
    for (uint32_t f=sF; f<eF; ++f) for (uint16_t c2=0;c2<ch;++c2) {
      int16_t s = readS(f,c2);
      s = int16_t((s >> shift) << shift);
      writeS(f,c2,s);
    }
  } else if (op == "stereoToMono") {
    if (ch < 2) return true;
    // convert in place: write mono into both? Better: rewrite as mono and update channels.
    // Simple: mixdown to left, set channels=1 and copy to contiguous mono.
    for (uint32_t f=0; f<frames; ++f) {
      int32_t m = (int32_t(readS(f,0)) + int32_t(readS(f,1))) / 2;
      writeS(f,0, clampS(m));
    }
    // compact to mono
    for (uint32_t f=0; f<frames; ++f) {
      int16_t s = readS(f,0);
      const uint32_t w = base + f;
      wave[w*2]=uint8_t(uint16_t(s)&0xff); wave[w*2+1]=uint8_t((uint16_t(s)>>8)&0xff);
    }
    slot.info.channels = 1; m_sampleChannels = 1; if (m_sample) m_sample->channels = 1;
  } else if (op == "trim" || op == "extract") {
    const uint32_t sF = std::min(startF, frames-1);
    const uint32_t eF = std::clamp(endF, sF+1, frames);
    const uint32_t newFrames = eF - sF;
    if (newFrames == 0) return fail("invalid trim range");
    if (sF > 0) {
      for (uint32_t f=0; f<newFrames; ++f)
        for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2, readS(sF+f,c2));
    }
    // zero remainder
    for (uint32_t f=newFrames; f<frames; ++f) for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2,0);
    slot.info.frames = newFrames;
    if (m_sample) m_sample->frames = newFrames;
    // adjust slices; clamp source bounds before subtracting to avoid unsigned underflow
    std::vector<Slice> ns;
    for (auto s : m_slices) {
      const uint32_t rawStart = std::min(s.startFrame, frames);
      const uint32_t rawEnd = std::min(std::max(s.endFrame, rawStart), frames);
      const uint32_t srcStart = std::clamp(rawStart, sF, eF);
      const uint32_t srcEnd = std::clamp(rawEnd, sF, eF);
      if (srcEnd <= srcStart) continue;
      const uint32_t ss = srcStart - sF;
      const uint32_t se = srcEnd - sF;
      s.startFrame = ss; s.endFrame = se; s.index = uint32_t(ns.size());
      if (!std::isfinite(s.confidence)) s.confidence = 0.0f;
      ns.push_back(s);
    }
    if (ns.empty()) ns.push_back(Slice{0,0,newFrames,1.0f});
    m_slices = ns; slot.slices = ns;
  } else if (op == "silence") {
    const uint32_t sF=startF, eF=endF==0?frames:endF;
    for (uint32_t f=sF; f<eF; ++f) for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2,0);
  } else if (op == "delete") {
    const uint32_t sF = std::min(startF, frames-1);
    const uint32_t eF = std::clamp(endF, sF+1, frames);
    const uint32_t delLen = eF - sF;
    const uint32_t newFrames = frames - delLen;
    if (newFrames == 0) return fail("cannot delete entire sample");
    for (uint32_t f=sF; f<newFrames; ++f)
      for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2, readS(f+delLen,c2));
    for (uint32_t f=newFrames; f<frames; ++f) for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2,0);
    slot.info.frames = newFrames; if (m_sample) m_sample->frames = newFrames;
    std::vector<Slice> ns;
    for (auto s : m_slices) {
      const uint32_t srcStart = std::min(s.startFrame, frames);
      const uint32_t srcEnd = std::min(std::max(s.endFrame, srcStart), frames);
      if (srcEnd <= srcStart) continue;
      if (!std::isfinite(s.confidence)) s.confidence = 0.0f;
      if (srcEnd <= sF) {
        s.startFrame = srcStart; s.endFrame = srcEnd; s.index=uint32_t(ns.size()); ns.push_back(s); continue;
      }
      if (srcStart >= eF) {
        s.startFrame = srcStart - delLen; s.endFrame = srcEnd - delLen; s.index=uint32_t(ns.size()); ns.push_back(s); continue;
      }
      const uint32_t ss = std::min(srcStart, sF);
      const uint32_t se = (srcEnd > eF) ? (srcEnd - delLen) : sF;
      if (se > ss) { s.startFrame=ss; s.endFrame=se; s.index=uint32_t(ns.size()); ns.push_back(s); }
    }
    if (ns.empty()) ns.push_back(Slice{0,0,newFrames,1.0f});
    m_slices = ns; slot.slices = ns;
  } else if (op == "copy") {
    // copy current slot as new slot
    DecodedAudio da; da.channels=ch; da.sampleRate=slot.info.sampleRate; da.frames=frames;
    da.samples.resize(size_t(frames)*ch);
    for (uint32_t f=0; f<frames; ++f) for (uint16_t c2=0;c2<ch;++c2) da.samples[size_t(f*ch+c2)] = readS(f,c2)/32767.0f;
    std::string err; std::string nm = slot.info.name + " Copy";
    if (!loadDecoded(da, nm, &err)) { if (error) *error = err; return false; }
    return true;
  } else if (op == "detectBpm") {
    std::vector<float> mono(frames);
    for (uint32_t f=0; f<frames; ++f) {
      double s = 0.0; for (uint16_t c2=0;c2<ch;++c2) s += readS(f,c2) / 32767.0;
      mono[f] = float(s / double(ch));
    }
    const double bpm = detectBpmFromBuffer(mono, slot.info.sampleRate);
    if (!std::isfinite(bpm) || bpm <= 0.0) return fail("could not detect BPM");
    m_transport.tempo = std::clamp(bpm, 1.0, 999.0);
    return true;
  } else if (op == "timeStretch") {
    // a = ratio (>1 longer, <1 shorter). Optional BPM args: a=srcBpm,b=targetBpm => ratio=srcBpm/targetBpm? No: to match target BPM, duration scales by src/target.
    double ratio = a;
    if (b > 0.0 && a > 20.0 && b < 400.0) { ratio = a / b; } // a=srcBpm, b=targetBpm
    if (c > 0.0 && b > 0.0 && a > 0.0 && a < 1000.0 && b < 1000.0 && c < 1000.0) { ratio = c / b; } // a=beats,b=newBpm,c=origBpm
    if (ratio <= 0.01 || ratio > 100.0) return fail("invalid time stretch ratio");
    std::vector<std::vector<float>> chans(ch, std::vector<float>(frames));
    for (uint32_t f=0; f<frames; ++f) for (uint16_t c2=0;c2<ch;++c2) chans[c2][f] = readS(f,c2) / 32767.0f;
    auto stretched = signalsmithTimePitch(chans, ratio, 0.0, slot.info.sampleRate);
    const uint32_t newFrames = uint32_t(stretched.empty() ? frames : stretched[0].size());
    const uint32_t capacityWords = Dsp::kWaveBytes / 2;
    const uint32_t maxFrames = (capacityWords - base - 16) / std::max<uint16_t>(1,ch);
    const uint32_t writeFrames = std::min(newFrames, maxFrames);
    for (uint32_t f=0; f<writeFrames; ++f) for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2, clampS(double(stretched[c2][f]) * 32767.0));
    for (uint32_t f=writeFrames; f<frames; ++f) for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2,0);
    slot.info.frames = writeFrames; if (m_sample) m_sample->frames = writeFrames;
    std::vector<Slice> ns;
    if (m_slices.empty() || frames == 0 || writeFrames == 0) {
      ns.push_back(Slice{0,0,writeFrames,1.0f});
    } else {
      const double lengthRatio = double(writeFrames) / double(frames);
      for (auto s : m_slices) {
        const uint32_t srcStart = std::min(s.startFrame, frames);
        const uint32_t srcEnd = std::min(std::max(s.endFrame, srcStart), frames);
        if (srcEnd <= srcStart) continue;
        const auto scaled = [&](uint32_t v) -> uint32_t {
          const long long scaledValue = std::clamp(std::llround(double(v) * lengthRatio), 0LL,
                                                   static_cast<long long>(writeFrames));
          return uint32_t(scaledValue);
        };
        s.startFrame = std::min(scaled(srcStart), writeFrames > 0 ? writeFrames - 1 : 0);
        s.endFrame = std::clamp(scaled(srcEnd), s.startFrame + 1, writeFrames);
        s.index = uint32_t(ns.size());
        if (!std::isfinite(s.confidence)) s.confidence = 0.0f;
        ns.push_back(s);
      }
      if (ns.empty()) ns.push_back(Slice{0,0,writeFrames,1.0f});
    }
    m_slices = ns; slot.slices = ns;
  } else if (op == "pitchShift") {
    const double semitones = a;
    if (std::abs(semitones) < 1e-6) return true;
    std::vector<std::vector<float>> chans(ch, std::vector<float>(frames));
    for (uint32_t f=0; f<frames; ++f) for (uint16_t c2=0;c2<ch;++c2) chans[c2][f] = readS(f,c2) / 32767.0f;
    auto shifted = signalsmithTimePitch(chans, 1.0, semitones, slot.info.sampleRate);
    const uint32_t writeFrames = std::min<uint32_t>(frames, uint32_t(shifted.empty() ? frames : shifted[0].size()));
    for (uint32_t f=0; f<writeFrames; ++f) for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2, clampS(double(shifted[c2][f]) * 32767.0));
    for (uint32_t f=writeFrames; f<frames; ++f) for (uint16_t c2=0;c2<ch;++c2) writeS(f,c2,0);
  } else {
    return fail("unknown sample edit op");
  }

  updateMemory();
  return true;
}

std::string Engine::saveProjectSnapshot() const {
  auto esc = [](const std::string& s) {
    std::string out;
    for (unsigned char ch : s) {
      if (ch == '"' || ch == '\\') { out.push_back('\\'); out.push_back(char(ch)); }
      else if (ch == '\n') out += "\\n";
      else if (ch == '\r') out += "\\r";
      else if (ch == '\t') out += "\\t";
      else if (ch == '\b') out += "\\b";
      else if (ch == '\f') out += "\\f";
      else if (ch < 0x20) { char buf[8]; std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)ch); out += buf; }
      else out.push_back(char(ch));
    }
    return out;
  };
  std::string j;
  j += "{";
  j += "\"version\":2,";
  j += "\"project\":{\"name\":\"" + esc(m_project.name) + "\",\"sampleId\":\"" + esc(m_project.sampleId) + "\",\"bank\":" + std::to_string(m_project.bank) + ",\"startPad\":" + std::to_string(m_project.startPad) + ",\"programMode\":" + std::to_string(m_project.programMode) + "},";
  {
    auto channelJson = [&](const MixerChannelState& c) {
      std::string ins = "[";
      for (size_t i = 0; i < c.inserts.size(); ++i) {
        if (i) ins += ",";
        ins += "{\"id\":\"" + esc(c.inserts[i].id) + "\",\"name\":\"" + esc(c.inserts[i].name)
             + "\",\"type\":\"" + esc(c.inserts[i].type) + "\",\"enabled\":" + (c.inserts[i].enabled ? "true" : "false") + "}";
      }
      ins += "]";
      return std::string("{\"name\":\"") + esc(c.name) + "\",\"color\":\"" + esc(c.color)
           + "\",\"source\":\"" + esc(c.source) + "\",\"gainDb\":" + jsonNumber(c.gainDb)
           + ",\"pan\":" + jsonNumber(c.pan) + ",\"mute\":" + (c.mute ? "true" : "false")
           + ",\"solo\":" + (c.solo ? "true" : "false")
           + ",\"insertBypass\":" + (c.insertBypass ? "true" : "false")
           + ",\"eqBypass\":" + (c.eqBypass ? "true" : "false")
           + ",\"sendDest\":" + std::to_string(c.sendDest)
           + ",\"sendLevel\":" + std::to_string(c.sendLevel)
           + ",\"sendA\":" + jsonNumber(c.sendA)
           + ",\"sendB\":" + jsonNumber(c.sendB)
           + ",\"inserts\":" + ins + "}";
    };
    j += "\"mixer\":{\"channels\":[";
    for (int i = 0; i < 8; ++i) {
      if (i) j += ",";
      j += channelJson(m_mixer.channels[(size_t)i]);
    }
    j += "],\"master\":" + channelJson(m_mixer.master)
       + ",\"buses\":[" + channelJson(m_mixer.buses[0]) + "," + channelJson(m_mixer.buses[1]) + "]"
       + ",\"selectedChannel\":" + std::to_string(m_mixer.selectedChannel) + "},";
  }
  j += "\"transport\":{\"playing\":" + std::string(m_transport.playing ? "true" : "false") + ",\"positionBeats\":" + jsonNumber(m_transport.positionBeats) + ",\"tempo\":" + jsonNumber(m_transport.tempo, 120.0) + ",\"swing\":" + jsonNumber(m_transport.swing, 50.0) + ",\"playModeSong\":" + std::string(m_transport.playModeSong ? "true" : "false") + ",\"activePatternId\":\"" + esc(m_transport.activePatternId) + "\",\"queuedPatternId\":\"" + esc(m_transport.queuedPatternId) + "\",\"loopEnabled\":" + std::string(m_transport.loopEnabled ? "true" : "false") + ",\"loopStartBeat\":" + jsonNumber(m_transport.loopStartBeat) + ",\"loopEndBeat\":" + jsonNumber(m_transport.loopEndBeat, 16.0) + "},";
  j += "\"params\":{";
  bool first = true;
  for (const auto& spec : m_params.specs()) {
    const double v = m_params.getNormalized(spec.id);
    if (!first) j += ",";
    first = false;
    j += "\"" + esc(spec.id) + "\":" + jsonNumber(v);
  }
  j += "},";
  j += "\"slices\":[";
  for (size_t i = 0; i < m_slices.size(); ++i) {
    if (i) j += ",";
    const auto& s = m_slices[i];
    j += "{\"index\":" + std::to_string(s.index) + ",\"startFrame\":" + std::to_string(s.startFrame) + ",\"endFrame\":" + std::to_string(s.endFrame) + ",\"confidence\":" + jsonNumber(s.confidence, 1.0) + "}";
  }
  j += "],";
  j += "\"padMappings\":[";
  for (int i = 0; i < 128; ++i) {
    if (i) j += ",";
    j += "{\"slot\":" + std::to_string(m_padSlice[i].slot) + ",\"slice\":" + std::to_string(m_padSlice[i].slice) + ",\"loop\":" + std::string(m_padLoop[i] ? "true" : "false") + "}";
  }
  j += "],";
  j += "\"padPrograms\":[";
  for (int i = 0; i < 128; ++i) {
    if (i) j += ",";
    const auto& pp = m_padProgram[size_t(i)];
    j += "{";
    j += "\"playMode\":" + std::to_string(int(pp.playMode));
    j += ",\"padPoly\":" + std::string(pp.padPoly?"true":"false");
    j += ",\"channel\":" + std::to_string(pp.channel);
    j += ",\"muteGroup\":" + std::to_string(pp.muteGroup);
    j += ",\"muteTargets\":[" + std::to_string(pp.muteTargets[0])+","+std::to_string(pp.muteTargets[1])+","+std::to_string(pp.muteTargets[2])+","+std::to_string(pp.muteTargets[3]) + "]";
    j += ",\"simultaneous\":[" + std::to_string(pp.simultaneous[0])+","+std::to_string(pp.simultaneous[1])+","+std::to_string(pp.simultaneous[2])+","+std::to_string(pp.simultaneous[3]) + "]";
    j += ",\"layerPlay\":" + std::to_string(int(pp.layerPlay));
    j += ",\"ampAttackMs\":" + jsonNumber(pp.ampAttackMs);
    j += ",\"ampDecayMs\":" + jsonNumber(pp.ampDecayMs);
    j += ",\"ampSustain\":" + jsonNumber(pp.ampSustain, 1.0);
    j += ",\"ampReleaseMs\":" + jsonNumber(pp.ampReleaseMs, 30.0);
    {
      const char* ft = "lowpass";
      switch (pp.filterType) { case PadFilterType::Highpass: ft="highpass"; break; case PadFilterType::Bandpass: ft="bandpass"; break; case PadFilterType::Off: ft="off"; break; default: ft="lowpass"; break; }
      j += ",\"filterType\":\""; j += ft; j += "\"";
    }
    j += ",\"filterCutoffHz\":" + jsonNumber(pp.filterCutoffHz, 18000.0);
    j += ",\"filterRes\":" + jsonNumber(pp.filterRes);
    j += ",\"filterEnvDepth\":" + jsonNumber(pp.filterEnvDepth);
    j += ",\"filterEnvDecayMs\":" + jsonNumber(pp.filterEnvDecayMs, 200.0);
    j += ",\"layers\":[";
    for (int li=0; li<4; ++li) {
      if (li) j += ",";
      const auto& L = pp.layers[size_t(li)];
      j += "{\"sampleSlot\":"+std::to_string(L.sampleSlot)+",\"sliceIndex\":"+std::to_string(L.sliceIndex)+",\"velocityMin\":"+std::to_string(L.velocityMin)+",\"velocityMax\":"+std::to_string(L.velocityMax)+",\"levelDb\":"+jsonNumber(L.levelDb)+",\"pan\":"+jsonNumber(L.pan)+",\"tuneSemis\":"+jsonNumber(L.tuneSemis)+",\"fineCents\":"+jsonNumber(L.fineCents)+"}";
    }
    j += "]}";
  }
  j += "],";
  j += "\"sequencer\":{\"selectedPatternId\":\"" + esc(m_sequencer.selectedPatternId) + "\",\"activePatternId\":\"" + esc(m_sequencer.activePatternId) + "\",\"playModeSong\":" + std::string(m_sequencer.playModeSong ? "true" : "false") + ",\"patterns\":[";
  for (size_t pi = 0; pi < m_sequencer.patterns.size(); ++pi) {
    if (pi) j += ",";
    const auto& p = m_sequencer.patterns[pi];
    j += "{\"id\":\"" + esc(p.id) + "\",\"name\":\"" + esc(p.name) + "\",\"lengthBeats\":" + jsonNumber(p.lengthBeats, 16.0) + ",\"channelId\":\"" + esc(p.channelId) + "\",\"laneKind\":\"" + esc(p.laneKind) + "\",\"scaleRoot\":" + std::to_string(p.scaleRoot) + ",\"scaleMode\":\"" + esc(p.scaleMode) + "\",\"foldScale\":" + std::string(p.foldScale ? "true" : "false") + ",\"absolutePads\":" + std::string(p.absolutePads ? "true" : "false") + ",\"generatedFrom\":\"" + esc(p.generatedFrom) + "\",\"takeGroupId\":\"" + esc(p.takeGroupId) + "\",\"takeIndex\":" + std::to_string(p.takeIndex) + ",\"isComp\":" + std::string(p.isComp ? "true" : "false") + ",\"notes\":[";
    for (size_t ni = 0; ni < p.notes.size(); ++ni) {
      if (ni) j += ",";
      const auto& n = p.notes[ni];
      j += "{\"id\":\"" + esc(n.id) + "\",\"pitch\":" + std::to_string(n.pitch) + ",\"startBeat\":" + jsonNumber(n.startBeat) + ",\"lengthBeat\":" + jsonNumber(n.lengthBeat, 0.25) + ",\"velocity\":" + std::to_string(n.velocity) + ",\"pan\":" + jsonNumber(n.pan) + ",\"releaseBeat\":" + jsonNumber(n.releaseBeat) + ",\"cc74\":" + std::to_string(n.cc74) + ",\"mute\":" + std::string(n.mute ? "true" : "false") + "}";
    }
    j += "],\"automationLanes\":[";
    for (size_t li = 0; li < p.automationLanes.size(); ++li) {
      if (li) j += ",";
      const auto& l = p.automationLanes[li];
      j += "{\"id\":\"" + esc(l.id) + "\",\"target\":\"" + esc(l.target) + "\",\"enabled\":" + std::string(l.enabled ? "true" : "false") + ",\"curve\":\"" + esc(l.curve) + "\",\"tension\":" + jsonNumber(l.tension, 0.5) + ",\"points\":[";
      for (size_t pi2 = 0; pi2 < l.points.size(); ++pi2) {
        if (pi2) j += ",";
        {
          const auto& pt = l.points[pi2];
          j += "{\"beat\":" + jsonNumber(pt.beat) + ",\"value\":" + jsonNumber(pt.value);
          if (pt.hasHandleIn) j += ",\"handleIn\":{\"beat\":" + jsonNumber(pt.handleInBeat) + ",\"value\":" + jsonNumber(pt.handleInValue) + "}";
          if (pt.hasHandleOut) j += ",\"handleOut\":{\"beat\":" + jsonNumber(pt.handleOutBeat) + ",\"value\":" + jsonNumber(pt.handleOutValue) + "}";
          j += "}";
        }
      }
      j += "]}";
    }
    j += "]}";
  }
  j += "],\"clips\":[";
  for (size_t ci = 0; ci < m_sequencer.clips.size(); ++ci) {
    if (ci) j += ",";
    const auto& c = m_sequencer.clips[ci];
    j += "{\"id\":\"" + esc(c.id) + "\",\"patternId\":\"" + esc(c.patternId) + "\",\"trackIndex\":" + std::to_string(c.trackIndex) + ",\"startBeat\":" + jsonNumber(c.startBeat) + ",\"lengthBeat\":" + jsonNumber(c.lengthBeat, 16.0) + ",\"offsetBeat\":" + jsonNumber(c.offsetBeat) + ",\"mute\":" + std::string(c.mute ? "true" : "false") + "}";
  }
  j += "],\"tracks\":[";
  for (size_t ti = 0; ti < m_sequencer.tracks.size(); ++ti) {
    if (ti) j += ",";
    const auto& t = m_sequencer.tracks[ti];
    j += "{\"id\":\"" + esc(t.id) + "\",\"name\":\"" + esc(t.name) + "\",\"color\":\"" + esc(t.color)
       + "\",\"mixerChannel\":" + std::to_string(t.mixerChannel)
       + ",\"mute\":" + std::string(t.mute ? "true" : "false")
       + ",\"solo\":" + std::string(t.solo ? "true" : "false") + "}";
  }
  j += "],\"sections\":[";
  for (size_t si = 0; si < m_sequencer.sections.size(); ++si) {
    if (si) j += ",";
    const auto& s = m_sequencer.sections[si];
    j += "{\"id\":\"" + esc(s.id) + "\",\"name\":\"" + esc(s.name)
       + "\",\"startBeat\":" + jsonNumber(s.startBeat)
       + ",\"lengthBeats\":" + jsonNumber(s.lengthBeats, 4.0)
       + ",\"color\":\"" + esc(s.color) + "\"}";
  }
  j += "],\"arrangements\":[";
  for (size_t ai = 0; ai < m_sequencer.arrangements.size(); ++ai) {
    if (ai) j += ",";
    const auto& a = m_sequencer.arrangements[ai];
    j += "{\"id\":\"" + esc(a.id) + "\",\"name\":\"" + esc(a.name) + "\",\"clips\":[";
    for (size_t ci = 0; ci < a.clips.size(); ++ci) {
      if (ci) j += ",";
      const auto& c = a.clips[ci];
      j += "{\"id\":\"" + esc(c.id) + "\",\"patternId\":\"" + esc(c.patternId) + "\",\"trackIndex\":" + std::to_string(c.trackIndex) + ",\"startBeat\":" + jsonNumber(c.startBeat) + ",\"lengthBeat\":" + jsonNumber(c.lengthBeat, 16.0) + ",\"offsetBeat\":" + jsonNumber(c.offsetBeat) + ",\"mute\":" + std::string(c.mute ? "true" : "false") + "}";
    }
    j += "]}";
  }
  j += "]},";
  j += "\"synths\":{\"activeSynthId\":\"" + esc(m_activeSynth) + "\",\"chipstring\":{";
  j += "\"patchName\":\"" + esc(m_chipStringSynth ? m_chipStringSynth->patchName() : std::string("Init")) + "\"";
  if (m_chipStringSynth) j += ",\"patchText\":\"" + esc(m_chipStringSynth->toText()) + "\"";
  j += ",\"userPresets\":[";
  for (size_t i = 0; i < m_chipStringUserPresets.size(); ++i) {
    if (i) j += ",";
    const auto& up = m_chipStringUserPresets[i];
    j += "{\"id\":\"" + esc(up.id) + "\",\"name\":\"" + esc(up.name) + "\",\"patchText\":\"" + esc(up.patchText) + "\"}";
  }
  j += "]";
  {
    auto fxJson = [&](const FxBusState& b) {
      std::string s = "[";
      for (int i = 0; i < b.slotCount; ++i) {
        if (i) s += ",";
        s += "{\"type\":\"" + esc(b.slots[(size_t)i].type) + "\",\"bypass\":" + std::string(b.slots[(size_t)i].bypass ? "true" : "false") + "}";
      }
      s += "]";
      return s;
    };
    std::string fx = ",\"fx\":{\"master\":" + fxJson(m_fxMaster)
                   + ",\"auxA\":" + fxJson(m_fxAuxA)
                   + ",\"auxB\":" + fxJson(m_fxAuxB) + "}";
    j += "}}";          // close chipstring + synths
    j += fx;
    j += "}";           // close root
  }

  const std::string checksum = "fnv1a64:" + hex64(fnv1a64(j));
  const size_t chunkThreshold = 256u * 1024u;
  std::string env = "{\"mpcSnapshotVersion\":2,\"schema\":\"mpc3000.project\",\"checksum\":\"" + checksum + "\",\"size\":" + std::to_string(j.size()) + ",";
  if (j.size() > chunkThreshold) {
    env += "\"encoding\":\"chunked\",\"payloadChunks\":[";
    for (size_t off = 0; off < j.size(); off += chunkThreshold) {
      if (off) env += ",";
      const auto part = j.substr(off, std::min(chunkThreshold, j.size() - off));
      env += "\"";
      for (char ch : part) {
        if (ch == '"' || ch == '\\') { env.push_back('\\'); env.push_back(ch); }
        else if (ch == '\n') env += "\\n";
        else if (ch == '\r') env += "\\r";
        else if (ch == '\t') env += "\\t";
        else env.push_back(ch);
      }
      env += "\"";
    }
    env += "]";
  } else {
    env += "\"payload\":";
    env += j;
  }
  env += "}";
  return env;
}

bool Engine::loadProjectSnapshot(const std::string& jsonText, std::string* error) {
  auto fail = [&](const std::string& msg) { if (error) *error = msg; return false; };
  if (jsonText.empty()) return fail("empty snapshot");
  if (jsonText.size() > (16u * 1024u * 1024u)) return fail("snapshot too large");

  json::Value root;
  std::string jerr;
  if (!json::parse(jsonText, root, &jerr)) return fail("json parse: " + jerr);
  auto* obj = root.asObject();
  if (!obj) return fail("snapshot root must be object");

  // Envelope v2+: { mpcSnapshotVersion, schema, checksum, size, payload|payloadChunks }
  if (auto it = obj->find("mpcSnapshotVersion"); it != obj->end() && it->second.isNumber()) {
    const int envVer = it->second.intOr(0);
    const int currentEnvVer = 2;

    // Explicit schema migration table. Each migration transforms payload in-place.
    // v1(raw object, no envelope) -> treated as payload directly (handled below).
    // v2(envelope+checksum) -> current.
    auto migrate = [&](json::Object& /*payloadObj*/, int fromVer) -> bool {
      for (int v = fromVer; v < currentEnvVer; ++v) {
        switch (v) {
          case 1: /* v1->v2: envelope added, payload schema same */ break;
          default: /* unknown future/old gap: best-effort */ break;
        }
      }
      return true;
    };

    // Resolve payload: object directly, or chunked string array joined.
    std::string payloadText;
    const json::Object* payloadObj = nullptr;
    auto pit = obj->find("payload");
    if (pit != obj->end() && pit->second.isObject()) {
      payloadObj = pit->second.asObject();
      // extract raw payload text for checksum verification
      const auto payloadPos = jsonText.find("\"payload\"");
      if (payloadPos != std::string::npos) {
        const auto colon = jsonText.find(':', payloadPos);
        const auto brace = jsonText.find('{', colon);
        if (brace != std::string::npos) {
          int depth = 0; bool inStr = false; bool escCh = false; size_t end = brace;
          for (size_t i = brace; i < jsonText.size(); ++i) {
            char ch = jsonText[i];
            if (inStr) { if (escCh) escCh = false; else if (ch == '\\') escCh = true; else if (ch == '"') inStr = false; }
            else { if (ch == '"') inStr = true; else if (ch == '{') ++depth; else if (ch == '}') { --depth; if (depth == 0) { end = i + 1; break; } } }
          }
          payloadText = jsonText.substr(brace, end - brace);
        }
      }
    } else if (auto cit2 = obj->find("payloadChunks"); cit2 != obj->end() && cit2->second.isArray()) {
      for (const auto& chv : *cit2->second.asArray()) payloadText += chv.stringOr("");
      json::Value pv; std::string perr;
      if (!json::parse(payloadText, pv, &perr) || !pv.isObject()) return fail("chunked payload parse: " + perr);
      // Replace root payload with parsed object by storing in a static-like approach: we reassign obj later via a local.
      // We'll keep pv alive by moving into a local unique holder.
      // Simpler: assign payloadObj from a heap-allocated copy held in a unique_ptr-like local vector.
      // We'll just set a flag and handle below.
    } else {
      return fail("envelope missing payload object");
    }

    // checksum verify if present (over payloadText)
    if (auto cit = obj->find("checksum"); cit != obj->end() && cit->second.isString()) {
      const std::string chk = cit->second.stringOr("");
      if (chk.rfind("fnv1a64:", 0) == 0 && !payloadText.empty()) {
        const std::string want = "fnv1a64:" + hex64(fnv1a64(payloadText));
        if (chk != want) return fail("checksum mismatch");
      }
    }
    if (auto sit = obj->find("size"); sit != obj->end() && sit->second.isNumber()) {
      const auto declared = (size_t)std::max(0, sit->second.intOr(0));
      if (!payloadText.empty() && declared != payloadText.size()) return fail("payload size mismatch");
    }

    if (envVer > currentEnvVer) { /* future version: best-effort load */ }

    json::Value chunkParsed;
    if (!payloadObj) {
      std::string perr;
      if (!json::parse(payloadText, chunkParsed, &perr) || !chunkParsed.isObject()) return fail("chunked payload parse: " + perr);
      payloadObj = chunkParsed.asObject();
    }
    if (!payloadObj) return fail("envelope payload must be object");
    // migrate in-place by copying to mutable object
    json::Object mutablePayload = *payloadObj;
    if (!migrate(mutablePayload, envVer)) return fail("snapshot migration failed");
    // Use a static-ish storage trick: assign obj pointer to a local that outlives usage by moving into root? 
    // Easier: rebuild root as the payload object value.
    json::Value migrated;
    migrated = json::Value(std::move(mutablePayload));
    root = std::move(migrated);
    obj = root.asObject();
    if (!obj) return fail("migrated payload must be object");
  }

  auto getObj = [&](const char* key) -> const json::Object* {
    auto it = obj->find(key);
    return (it != obj->end()) ? it->second.asObject() : nullptr;
  };

  if (auto* proj = getObj("project")) {
    if (auto it = proj->find("name"); it != proj->end()) m_project.name = it->second.stringOr(m_project.name);
    if (auto it = proj->find("sampleId"); it != proj->end()) m_project.sampleId = it->second.stringOr(m_project.sampleId);
    if (auto it = proj->find("bank"); it != proj->end()) m_project.bank = std::clamp(it->second.intOr(m_project.bank), 0, 7);
    if (auto it = proj->find("startPad"); it != proj->end()) m_project.startPad = std::clamp(it->second.intOr(m_project.startPad), 0, 127);
    if (auto it = proj->find("programMode"); it != proj->end()) m_project.programMode = std::clamp(it->second.intOr(m_project.programMode), 0, 1);
  } else {
    // legacy flat keys
    if (auto it = obj->find("name"); it != obj->end()) m_project.name = it->second.stringOr(m_project.name);
  }

  if (auto* mx = getObj("mixer")) {
    auto loadChannel = [&](const json::Object* o, MixerChannelState& c) {
      if (o == nullptr) return;
      if (auto it = o->find("name"); it != o->end()) c.name = it->second.stringOr(c.name);
      if (auto it = o->find("color"); it != o->end()) c.color = it->second.stringOr(c.color);
      if (auto it = o->find("source"); it != o->end()) c.source = it->second.stringOr(c.source);
      if (auto it = o->find("gainDb"); it != o->end()) c.gainDb = it->second.numberOr(c.gainDb);
      if (auto it = o->find("pan"); it != o->end()) c.pan = it->second.numberOr(c.pan);
      if (auto it = o->find("mute"); it != o->end()) c.mute = it->second.boolOr(c.mute);
      if (auto it = o->find("solo"); it != o->end()) c.solo = it->second.boolOr(c.solo);
      if (auto it = o->find("insertBypass"); it != o->end()) c.insertBypass = it->second.boolOr(c.insertBypass);
      if (auto it = o->find("eqBypass"); it != o->end()) c.eqBypass = it->second.boolOr(c.eqBypass);
      if (auto it = o->find("sendDest"); it != o->end()) c.sendDest = std::clamp(it->second.intOr(c.sendDest), 0, 15);
      if (auto it = o->find("sendLevel"); it != o->end()) c.sendLevel = std::clamp(it->second.intOr(c.sendLevel), 0, 255);
      if (auto it = o->find("sendA"); it != o->end()) c.sendA = std::clamp(float(it->second.numberOr(c.sendA)), 0.0f, 1.0f);
      if (auto it = o->find("sendB"); it != o->end()) c.sendB = std::clamp(float(it->second.numberOr(c.sendB)), 0.0f, 1.0f);
      if (auto it = o->find("inserts"); it != o->end() && it->second.isArray()) {
        const auto& arr = *it->second.asArray();
        for (size_t i = 0; i < c.inserts.size() && i < arr.size(); ++i) {
          if (const auto* io = arr[i].asObject()) {
            if (auto j2 = io->find("id"); j2 != io->end()) c.inserts[i].id = j2->second.stringOr(c.inserts[i].id);
            if (auto j2 = io->find("name"); j2 != io->end()) c.inserts[i].name = j2->second.stringOr(c.inserts[i].name);
            if (auto j2 = io->find("type"); j2 != io->end()) {
              std::string t = j2->second.stringOr(c.inserts[i].type);
              std::transform(t.begin(), t.end(), t.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
              c.inserts[i].type = std::move(t);
            }
            if (auto j2 = io->find("enabled"); j2 != io->end()) c.inserts[i].enabled = j2->second.boolOr(c.inserts[i].enabled);
          }
        }
      }
    };
    if (auto it = mx->find("channels"); it != mx->end() && it->second.isArray()) {
      const auto& arr = *it->second.asArray();
      for (size_t i = 0; i < 8 && i < arr.size(); ++i)
        loadChannel(arr[i].asObject(), m_mixer.channels[i]);
    }
    if (auto it = mx->find("master"); it != mx->end()) loadChannel(it->second.asObject(), m_mixer.master);
    if (auto it = mx->find("buses"); it != mx->end() && it->second.isArray()) {
      const auto& arr = *it->second.asArray();
      for (size_t i = 0; i < 2 && i < arr.size(); ++i)
        loadChannel(arr[i].asObject(), m_mixer.buses[i]);
    }
    if (auto it = mx->find("selectedChannel"); it != mx->end()) m_mixer.selectedChannel = std::clamp(it->second.intOr(m_mixer.selectedChannel), 0, 10);
  }

  if (auto* tr = getObj("transport")) {
    m_transport.playing = tr->count("playing") ? tr->at("playing").boolOr(m_transport.playing) : m_transport.playing;
    if (auto it = tr->find("positionBeats"); it != tr->end()) m_transport.positionBeats = it->second.numberOr(m_transport.positionBeats);
    if (auto it = tr->find("tempo"); it != tr->end()) { double t = it->second.numberOr(m_transport.tempo); if (t > 0 && std::isfinite(t)) m_transport.tempo = std::clamp(t, 1.0, 999.0); }
    if (auto it = tr->find("swing"); it != tr->end()) m_transport.swing = std::clamp(it->second.numberOr(m_transport.swing), 0.0, 100.0);
    if (auto it = tr->find("playModeSong"); it != tr->end()) m_transport.playModeSong = it->second.boolOr(m_transport.playModeSong);
    if (auto it = tr->find("activePatternId"); it != tr->end()) m_transport.activePatternId = it->second.stringOr(m_transport.activePatternId);
    if (auto it = tr->find("queuedPatternId"); it != tr->end()) m_transport.queuedPatternId = it->second.stringOr(m_transport.queuedPatternId);
    if (auto it = tr->find("loopEnabled"); it != tr->end()) m_transport.loopEnabled = it->second.boolOr(m_transport.loopEnabled);
    if (auto it = tr->find("loopStartBeat"); it != tr->end()) m_transport.loopStartBeat = it->second.numberOr(m_transport.loopStartBeat);
    if (auto it = tr->find("loopEndBeat"); it != tr->end()) m_transport.loopEndBeat = it->second.numberOr(m_transport.loopEndBeat);
  } else {
    // legacy flat
    if (auto it = obj->find("tempo"); it != obj->end()) { double t = it->second.numberOr(m_transport.tempo); if (t > 0) m_transport.tempo = t; }
    if (auto it = obj->find("positionBeats"); it != obj->end()) m_transport.positionBeats = it->second.numberOr(m_transport.positionBeats);
    if (auto it = obj->find("swing"); it != obj->end()) m_transport.swing = it->second.numberOr(m_transport.swing);
    if (auto it = obj->find("playModeSong"); it != obj->end()) m_transport.playModeSong = it->second.boolOr(m_transport.playModeSong);
    if (auto it = obj->find("activePatternId"); it != obj->end()) m_transport.activePatternId = it->second.stringOr(m_transport.activePatternId);
  }

  if (auto* params = getObj("params")) {
    for (const auto& [key, val] : *params) {
      if (val.isNumber()) m_params.setNormalized(key, val.numberOr(0.0));
    }
  }
  // sync transport swing from param
  { const double sw = m_params.getReal("seq.swing"); if (sw >= 50.0 && sw <= 75.0) m_transport.swing = sw; }
  // keep non-serialised DSP state in sync with restored parameters
  m_dsp.setFilterQuality(m_params.getReal("filter.mode") >= 0.5 ? 1 : 0);

  if (auto it = obj->find("slices"); it != obj->end() && it->second.isArray()) {
    m_slices.clear();
    for (const auto& sv : *it->second.asArray()) {
      auto* so = sv.asObject(); if (!so) continue;
      Slice s;
      s.index = uint32_t(sv.get("index") ? sv.get("index")->intOr(0) : 0);
      s.startFrame = uint32_t(sv.get("startFrame") ? sv.get("startFrame")->intOr(0) : 0);
      s.endFrame = uint32_t(sv.get("endFrame") ? sv.get("endFrame")->intOr(0) : 0);
      s.confidence = float(sv.get("confidence") ? sv.get("confidence")->numberOr(1.0) : 1.0);
      m_slices.push_back(s);
    }
  }

  if (auto it = obj->find("padMappings"); it != obj->end() && it->second.isArray()) {
    const auto& arr = *it->second.asArray();
    for (size_t i = 0; i < arr.size() && i < 128; ++i) {
      auto* mo = arr[i].asObject(); if (!mo) continue;
      auto getI = [&](const char* k, int d){ auto jt = mo->find(k); return jt!=mo->end()?jt->second.intOr(d):d; };
      auto getB = [&](const char* k, bool d){ auto jt = mo->find(k); return jt!=mo->end()?jt->second.boolOr(d):d; };
      m_padSlice[i].slot = getI("slot", m_padSlice[i].slot);
      m_padSlice[i].slice = getI("slice", m_padSlice[i].slice);
      m_padLoop[i] = getB("loop", m_padLoop[i]);
    }
  }

  if (auto it = obj->find("padPrograms"); it != obj->end() && it->second.isArray()) {
    const auto& arr = *it->second.asArray();
    for (size_t i = 0; i < arr.size() && i < 128; ++i) {
      auto* po = arr[i].asObject(); if (!po) continue;
      auto gi = [&](const char* k, int d){ auto jt=po->find(k); return jt!=po->end()?jt->second.intOr(d):d; };
      auto gn = [&](const char* k, double d){ auto jt=po->find(k); return jt!=po->end()?jt->second.numberOr(d):d; };
      auto gb = [&](const char* k, bool d){ auto jt=po->find(k); return jt!=po->end()?jt->second.boolOr(d):d; };
      auto& pp = m_padProgram[i];
      pp.playMode = PadPlayMode(std::clamp(gi("playMode", int(pp.playMode)), 0, 2));
      pp.padPoly = gb("padPoly", pp.padPoly);
      pp.channel = std::clamp(gi("channel", pp.channel), 0, 7);
      pp.muteGroup = std::clamp(gi("muteGroup", pp.muteGroup), 0, 32);
      if (auto jt = po->find("muteTargets"); jt != po->end() && jt->second.isArray()) {
        const auto& a = *jt->second.asArray(); for (size_t k=0;k<4 && k<a.size();++k) pp.muteTargets[k]=a[k].intOr(-1);
      }
      if (auto jt = po->find("simultaneous"); jt != po->end() && jt->second.isArray()) {
        const auto& a = *jt->second.asArray(); for (size_t k=0;k<4 && k<a.size();++k) pp.simultaneous[k]=a[k].intOr(-1);
      }
      pp.layerPlay = LayerPlayMode(std::clamp(gi("layerPlay", int(pp.layerPlay)), 0, 2));
      pp.ampAttackMs = gn("ampAttackMs", pp.ampAttackMs);
      pp.ampDecayMs = gn("ampDecayMs", pp.ampDecayMs);
      pp.ampSustain = gn("ampSustain", pp.ampSustain);
      pp.ampReleaseMs = gn("ampReleaseMs", pp.ampReleaseMs);
      if (auto jt = po->find("filterType"); jt != po->end() && jt->second.isString()) {
        const auto ft = jt->second.stringOr("lowpass");
        if (ft == "highpass") pp.filterType = PadFilterType::Highpass;
        else if (ft == "bandpass") pp.filterType = PadFilterType::Bandpass;
        else if (ft == "off") pp.filterType = PadFilterType::Off;
        else pp.filterType = PadFilterType::Lowpass;
      }
      pp.filterCutoffHz = gn("filterCutoffHz", pp.filterCutoffHz);
      pp.filterRes = gn("filterRes", pp.filterRes);
      pp.filterEnvDepth = gn("filterEnvDepth", pp.filterEnvDepth);
      pp.filterEnvDecayMs = gn("filterEnvDecayMs", pp.filterEnvDecayMs);
      if (auto jt = po->find("layers"); jt != po->end() && jt->second.isArray()) {
        const auto& la = *jt->second.asArray();
        for (size_t li=0; li<4 && li<la.size(); ++li) {
          auto* lo = la[li].asObject(); if (!lo) continue;
          auto lgi = [&](const char* k,int d){ auto kt=lo->find(k); return kt!=lo->end()?kt->second.intOr(d):d; };
          auto lgn = [&](const char* k,double d){ auto kt=lo->find(k); return kt!=lo->end()?kt->second.numberOr(d):d; };
          auto& L = pp.layers[li];
          L.sampleSlot = lgi("sampleSlot", L.sampleSlot);
          L.sliceIndex = lgi("sliceIndex", L.sliceIndex);
          L.velocityMin = std::clamp(lgi("velocityMin", L.velocityMin), 0, 127);
          L.velocityMax = std::clamp(lgi("velocityMax", L.velocityMax), 0, 127);
          L.levelDb = lgn("levelDb", L.levelDb);
          L.pan = lgn("pan", L.pan);
          L.tuneSemis = lgn("tuneSemis", L.tuneSemis);
          L.fineCents = lgn("fineCents", L.fineCents);
        }
      }
    }
  }

  // Sequencer
  if (auto* seq = getObj("sequencer")) {
    if (auto it = seq->find("selectedPatternId"); it != seq->end()) m_sequencer.selectedPatternId = it->second.stringOr(m_sequencer.selectedPatternId);
    if (auto it = seq->find("activePatternId"); it != seq->end()) m_sequencer.activePatternId = it->second.stringOr(m_sequencer.activePatternId);
    if (auto it = seq->find("playModeSong"); it != seq->end()) m_sequencer.playModeSong = it->second.boolOr(m_sequencer.playModeSong);
    if (m_transport.activePatternId.empty() && !m_sequencer.activePatternId.empty()) m_transport.activePatternId = m_sequencer.activePatternId;

    if (auto it = seq->find("patterns"); it != seq->end() && it->second.isArray()) {
      for (const auto& pv : *it->second.asArray()) {
        auto* po = pv.asObject(); if (!po) continue;
        auto gs = [&](const char* k, const std::string& d={})->std::string{ auto jt=po->find(k); return jt!=po->end()?jt->second.stringOr(d):d; };
        auto gn = [&](const char* k, double d=0)->double{ auto jt=po->find(k); return jt!=po->end()?jt->second.numberOr(d):d; };
        auto gi = [&](const char* k, int d=0)->int{ auto jt=po->find(k); return jt!=po->end()?jt->second.intOr(d):d; };
        auto gb = [&](const char* k, bool d=false)->bool{ auto jt=po->find(k); return jt!=po->end()?jt->second.boolOr(d):d; };
        std::string pid = gs("id");
        if (pid.empty()) continue;
        std::vector<NoteEvent> notes;
        if (auto nit = po->find("notes"); nit != po->end() && nit->second.isArray()) {
          for (const auto& nv : *nit->second.asArray()) {
            auto* no = nv.asObject(); if (!no) continue;
            NoteEvent n;
            n.id = nv.get("id") ? nv.get("id")->stringOr("") : "";
            n.pitch = nv.get("pitch") ? nv.get("pitch")->intOr(0) : 0;
            n.startBeat = nv.get("startBeat") ? nv.get("startBeat")->numberOr(0) : 0;
            n.lengthBeat = nv.get("lengthBeat") ? nv.get("lengthBeat")->numberOr(0.25) : 0.25;
            n.velocity = nv.get("velocity") ? nv.get("velocity")->intOr(100) : 100;
            n.pan = nv.get("pan") ? nv.get("pan")->numberOr(0) : 0;
            n.releaseBeat = nv.get("releaseBeat") ? nv.get("releaseBeat")->numberOr(0) : 0;
            n.cc74 = nv.get("cc74") ? nv.get("cc74")->intOr(0) : 0;
            n.mute = nv.get("mute") ? nv.get("mute")->boolOr(false) : false;
            notes.push_back(std::move(n));
          }
        }
        setSequencerNotes(pid, notes);
        for (auto& p : m_sequencer.patterns) {
          if (p.id != pid) continue;
          auto nm = gs("name"); if (!nm.empty()) p.name = nm;
          auto ch = gs("channelId"); if (!ch.empty()) p.channelId = ch;
          auto lk = gs("laneKind"); if (!lk.empty()) p.laneKind = lk;
          auto sm = gs("scaleMode"); if (!sm.empty()) p.scaleMode = sm;
          p.scaleRoot = gi("scaleRoot", p.scaleRoot);
          p.foldScale = gb("foldScale", p.foldScale);
          p.absolutePads = gb("absolutePads", p.absolutePads);
          double lb = gn("lengthBeats", p.lengthBeats); if (lb > 0) p.lengthBeats = lb;
          p.automationLanes.clear();
          if (auto ait = po->find("automationLanes"); ait != po->end() && ait->second.isArray()) {
            for (const auto& av : *ait->second.asArray()) {
              auto* ao = av.asObject(); if (!ao) continue;
              AutomationLane lane;
              lane.id = av.get("id") ? av.get("id")->stringOr("") : "";
              lane.target = av.get("target") ? av.get("target")->stringOr("") : "";
              lane.enabled = av.get("enabled") ? av.get("enabled")->boolOr(true) : true;
              lane.curve = av.get("curve") ? av.get("curve")->stringOr("linear") : "linear";
              lane.tension = av.get("tension") ? av.get("tension")->numberOr(0.5) : 0.5;
              if (auto pit = ao->find("points"); pit != ao->end() && pit->second.isArray()) {
                for (const auto& pv2 : *pit->second.asArray()) {
                  auto* pto = pv2.asObject(); if (!pto) continue;
                  AutomationPoint pt;
                  pt.beat = pv2.get("beat") ? pv2.get("beat")->numberOr(0) : 0;
                  pt.value = pv2.get("value") ? pv2.get("value")->numberOr(0) : 0;
                  if (auto* hi = pv2.get("handleIn") ? pv2.get("handleIn")->asObject() : nullptr) {
                    pt.hasHandleIn = true;
                    pt.handleInBeat = hi->count("beat") ? hi->at("beat").numberOr(pt.beat) : pt.beat;
                    pt.handleInValue = hi->count("value") ? hi->at("value").numberOr(pt.value) : pt.value;
                  }
                  if (auto* ho = pv2.get("handleOut") ? pv2.get("handleOut")->asObject() : nullptr) {
                    pt.hasHandleOut = true;
                    pt.handleOutBeat = ho->count("beat") ? ho->at("beat").numberOr(pt.beat) : pt.beat;
                    pt.handleOutValue = ho->count("value") ? ho->at("value").numberOr(pt.value) : pt.value;
                  }
                  lane.points.push_back(std::move(pt));
                }
              }
              p.automationLanes.push_back(std::move(lane));
            }
          }
          break;
        }
      }
    }

    if (auto it = seq->find("clips"); it != seq->end() && it->second.isArray()) {
      m_sequencer.clips.clear();
      for (const auto& cv : *it->second.asArray()) {
        auto* co = cv.asObject(); if (!co) continue;
        ArrangementClip c;
        c.id = cv.get("id") ? cv.get("id")->stringOr("") : "";
        c.patternId = cv.get("patternId") ? cv.get("patternId")->stringOr("") : "";
        c.trackIndex = cv.get("trackIndex") ? cv.get("trackIndex")->intOr(0) : 0;
        c.startBeat = cv.get("startBeat") ? cv.get("startBeat")->numberOr(0) : 0;
        c.lengthBeat = cv.get("lengthBeat") ? cv.get("lengthBeat")->numberOr(16) : 16;
        c.offsetBeat = cv.get("offsetBeat") ? cv.get("offsetBeat")->numberOr(0) : 0;
        c.mute = cv.get("mute") ? cv.get("mute")->boolOr(false) : false;
        m_sequencer.clips.push_back(std::move(c));
      }
    }

    m_sequencer.sections.clear();
    if (auto it = seq->find("sections"); it != seq->end() && it->second.isArray()) {
      for (const auto& sv : *it->second.asArray()) {
        auto* so = sv.asObject(); if (!so) continue;
        SectionMarker s;
        s.id = sv.get("id") ? sv.get("id")->stringOr("") : "";
        if (s.id.empty()) continue;
        s.name = sv.get("name") ? sv.get("name")->stringOr(s.id) : s.id;
        s.startBeat = sv.get("startBeat") ? sv.get("startBeat")->numberOr(0) : 0;
        if (!std::isfinite(s.startBeat) || s.startBeat < 0.0) s.startBeat = 0.0;
        s.lengthBeats = sv.get("lengthBeats") ? sv.get("lengthBeats")->numberOr(4) : 4;
        if (!std::isfinite(s.lengthBeats) || s.lengthBeats < 1.0) s.lengthBeats = 1.0;
        s.color = sv.get("color") ? sv.get("color")->stringOr("") : "";
        m_sequencer.sections.push_back(std::move(s));
      }
    }

    m_sequencer.arrangements.clear();
    if (auto it = seq->find("arrangements"); it != seq->end() && it->second.isArray()) {
      for (const auto& av : *it->second.asArray()) {
        auto* ao = av.asObject(); if (!ao) continue;
        SavedArrangement a;
        a.id = av.get("id") ? av.get("id")->stringOr("") : "";
        if (a.id.empty()) continue;
        a.name = av.get("name") ? av.get("name")->stringOr(a.id) : a.id;
        if (auto cit = ao->find("clips"); cit != ao->end() && cit->second.isArray()) {
          for (const auto& cv : *cit->second.asArray()) {
            auto* co = cv.asObject(); if (!co) continue;
            ArrangementClip c;
            c.id = cv.get("id") ? cv.get("id")->stringOr("") : "";
            if (c.id.empty()) continue;
            c.patternId = cv.get("patternId") ? cv.get("patternId")->stringOr("") : "";
            c.trackIndex = cv.get("trackIndex") ? cv.get("trackIndex")->intOr(0) : 0;
            c.startBeat = cv.get("startBeat") ? cv.get("startBeat")->numberOr(0) : 0;
            c.lengthBeat = cv.get("lengthBeat") ? cv.get("lengthBeat")->numberOr(16) : 16;
            c.offsetBeat = cv.get("offsetBeat") ? cv.get("offsetBeat")->numberOr(0) : 0;
            c.mute = cv.get("mute") ? cv.get("mute")->boolOr(false) : false;
            a.clips.push_back(std::move(c));
          }
        }
        m_sequencer.arrangements.push_back(std::move(a));
      }
    }

    m_sequencer.tracks.clear();
    if (auto it = seq->find("tracks"); it != seq->end() && it->second.isArray()) {
      for (const auto& tv : *it->second.asArray()) {
        auto* to = tv.asObject(); if (!to) continue;
        Track t;
        t.id = tv.get("id") ? tv.get("id")->stringOr("") : "";
        if (t.id.empty()) continue;
        t.name = tv.get("name") ? tv.get("name")->stringOr(t.id) : t.id;
        t.color = tv.get("color") ? tv.get("color")->stringOr("") : "";
        t.mixerChannel = tv.get("mixerChannel") ? tv.get("mixerChannel")->intOr(-1) : -1;
        t.mute = tv.get("mute") ? tv.get("mute")->boolOr(false) : false;
        t.solo = tv.get("solo") ? tv.get("solo")->boolOr(false) : false;
        m_sequencer.tracks.push_back(std::move(t));
      }
    }
  }

  if (m_transport.activePatternId.empty() && !m_sequencer.patterns.empty())
    m_transport.activePatternId = m_sequencer.patterns.front().id;
  m_sequencer.activePatternId = m_transport.activePatternId;
  m_sequencer.playModeSong = m_transport.playModeSong;

  if (auto* syn = getObj("synths")) {
    if (auto it = syn->find("activeSynthId"); it != syn->end()) m_activeSynth = it->second.stringOr(m_activeSynth);
    if (auto it = syn->find("chipstring"); it != syn->end() && it->second.isObject()) {
      auto* co = it->second.asObject();
      if (co && m_chipStringSynth) {
        if (auto pt = co->find("patchText"); pt != co->end()) {
          std::string err;
          m_chipStringSynth->fromText(pt->second.stringOr(""), &err);
        }
        if (auto pn = co->find("patchName"); pn != co->end()) {
          // patchName is set by fromText/reset; keep as info only
        }
        m_chipStringUserPresets.clear();
        if (auto up = co->find("userPresets"); up != co->end() && up->second.isArray()) {
          for (const auto& uv : *up->second.asArray()) {
            auto* uo = uv.asObject(); if (!uo) continue;
            UserSynthPreset p;
            if (auto x = uo->find("id"); x != uo->end()) p.id = x->second.stringOr("");
            if (auto x = uo->find("name"); x != uo->end()) p.name = x->second.stringOr("");
            if (auto x = uo->find("patchText"); x != uo->end()) p.patchText = x->second.stringOr("");
            if (!p.id.empty() && !p.patchText.empty()) m_chipStringUserPresets.push_back(std::move(p));
          }
        }
      }
    }
  }

  // FX chains (restored onto master + aux returns)
  if (auto* fx = getObj("fx")) {
    auto readBus = [&](const char* key, int bus) {
      auto it = fx->find(key);
      if (it == fx->end() || !it->second.isArray()) return;
      std::vector<FxSlot> slots;
      for (const auto& v : *it->second.asArray()) {
        auto* o = v.asObject(); if (!o) continue;
        FxSlot s;
        if (auto t = o->find("type"); t != o->end()) s.type = t->second.stringOr("");
        if (auto b = o->find("bypass"); b != o->end()) s.bypass = b->second.boolOr(false);
        slots.push_back(s);
      }
      setFxChainForBus(bus, slots);
    };
    readBus("master", 0);
    readBus("auxA", 1);
    readBus("auxB", 2);
  }

  return true;
}

} // namespace mpc3000
