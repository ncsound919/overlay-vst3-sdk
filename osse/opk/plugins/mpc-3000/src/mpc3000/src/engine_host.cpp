#include "mpc3000/engine_host.h"
#include "mpc3000/json_value.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <utility>
#include <vector>


#if defined(_MSC_VER)
#include <intrin.h>
#elif defined(__SSE__) || defined(__SSE2__)
#include <xmmintrin.h>
#include <pmmintrin.h>
#endif

namespace {

struct ScopedNoDenormals {
#if defined(__SSE__) || defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
  unsigned int oldMxcsr = 0;
  ScopedNoDenormals() {
    oldMxcsr = _mm_getcsr();
    _mm_setcsr(oldMxcsr | 0x8040u); // FTZ | DAZ
  }
  ~ScopedNoDenormals() { _mm_setcsr(oldMxcsr); }
#else
  ScopedNoDenormals() = default;
  ~ScopedNoDenormals() = default;
#endif
};

} // namespace

namespace mpc3000 {

// Release owned raw-pointer payloads on dropped/undrained commands.
static void releaseOwnedPayloads(EngineCommand& cmd);

EngineHost::EngineHost() {
  m_importWorker = std::thread([this]() { importWorkerLoop(); });
}

EngineHost::~EngineHost() {
  m_workerStop.store(true, std::memory_order_release);
  if (m_importWorker.joinable()) m_importWorker.join();
  // Drain remaining queued commands so owned raw-pointer payloads don't leak.
  EngineCommand cmd;
  while (m_commands.tryPop(cmd)) { releaseOwnedPayloads(cmd); }
  while (m_bgCommands.tryPop(cmd)) { releaseOwnedPayloads(cmd); }
  while (m_workerJobs.tryPop(cmd)) { releaseOwnedPayloads(cmd); }
}

void EngineHost::enqueueWorkerJob(EngineCommand cmd) {
  if (!m_workerJobs.tryPushMove(std::move(cmd))) {
    // Queue full (or producer/consumer contract violated). Drop the job and
    // release any owned payload instead of blocking the audio thread.
    delete cmd.pattern;
    cmd.pattern = nullptr;
  }
}

bool EngineHost::popWorkerJob(EngineCommand& cmd) {
  return m_workerJobs.tryPop(cmd);
}

static Pattern makeGeneratedPatternFromCommand(const EngineCommand& command) {
  json::Value root; std::string jerr;
  Pattern out;
  if (!json::parse(command.payload, root, &jerr) || !root.isObject()) return out;
  auto* obj = root.asObject();
  auto gs = [&](const char* k, const std::string& d={}){ auto it=obj->find(k); return it!=obj->end()?it->second.stringOr(d):d; };
  auto gi = [&](const char* k, int d=0){ auto it=obj->find(k); return it!=obj->end()?it->second.intOr(d):d; };
  if (command.type == CommandType::ApplyChordProgression) {
    ProgressionOptions po;
    po.keyRootPc = gi("keyRootPc", gi("scaleRoot", 0));
    po.mode = gs("mode", gs("scaleMode", "major"));
    po.lengthBeats = gi("lengthBeats", gi("progressionLengthBeats", 16));
    po.styleArchetype = gs("styleArchetype", gs("styleId", "classic-functional"));
    po.seed = gi("seed", 0);
    po.chordLengthBeats = gi("chordLengthBeats", 4);
    po.cadence = true;
    VoicingOptions vo;
    vo.role = gs("role", "melody");
    vo.registerMin = gi("registerMin", 48);
    vo.registerMax = gi("registerMax", 84);
    vo.velocity = gi("velocity", 96);
    vo.seed = po.seed;
    vo.noteLengthBeats = double(gi("noteLengthBeats", 1));
    const std::string genId = gs("generatedPatternId", gs("patternId", "chord"));
    auto prog = generateProgressionForKey(po.keyRootPc, po.mode, po);
    out.id = genId;
    out.channelId = "generated.chord";
    out.notes = realizeProgression(prog, vo);
    out.lengthBeats = double(po.lengthBeats);
    out.name = "Chord Progression";
  } else if (command.type == CommandType::ApplySessionPlayer) {
    SessionPlayerRequest req;
    req.generatedPatternId = gs("generatedPatternId", gs("patternId", "session-player"));
    req.channelId = gs("channelId", "generated.session");
    req.seed = gi("seed", 0);
    req.role = gs("role", "");
    req.registerMin = gi("registerMin", 48);
    req.registerMax = gi("registerMax", 84);
    req.velocity = gi("velocity", 96);
    req.progressionLengthBeats = gi("progressionLengthBeats", gi("lengthBeats", 0));
    const std::string styleId = gs("styleId", gs("styleArchetype", "classic-melody"));
    for (const auto& s : classicPlayStyles()) if (s.id == styleId || s.styleArchetype == styleId) { req.style = s; break; }
    if (req.style.id.empty()) req.style = classicPlayStyles().front();
    req.style.id = styleId;
    if (command.pattern) req.source = *command.pattern; // captured on audio thread
    out = renderSessionPlayer(req).generated;
  }
  return out;
}

void EngineHost::importWorkerLoop() {
  while (!m_workerStop.load(std::memory_order_acquire)) {
    bool didWork = false;
    if (m_importPending.load(std::memory_order_acquire)) {
      std::string path(m_importPath.data());
      m_importPending.store(false, std::memory_order_release);
      PreparedImport prepared = m_engine.prepareImport(path);
      EngineCommand apply;
      apply.type = CommandType::ApplyImport;
      apply.preparedImport = new PreparedImport(std::move(prepared));
      for (;;) {
        const bool pushed = m_bgCommands.tryPush(apply);
        if (pushed) break;
        if (m_workerStop.load(std::memory_order_acquire)) { delete apply.preparedImport; apply.preparedImport = nullptr; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      didWork = true;
    }
    EngineCommand job;
    if (popWorkerJob(job)) {
      if (job.type == CommandType::ApplyChordProgression || job.type == CommandType::ApplySessionPlayer) {
        Pattern generated = makeGeneratedPatternFromCommand(job);
        if (job.pattern) { delete job.pattern; job.pattern = nullptr; }
        if (!generated.id.empty()) {
          EngineCommand up;
          up.type = CommandType::UpsertPattern;
          up.pattern = new Pattern(std::move(generated));
          for (;;) {
            const bool pushed = m_bgCommands.tryPush(up);
            if (pushed) break;
            if (m_workerStop.load(std::memory_order_acquire)) { delete up.pattern; up.pattern = nullptr; break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          }
        }
      }
      didWork = true;
    }
    if (!didWork) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

void EngineHost::prepare(double sampleRate) {
  m_engine.setSampleRate(sampleRate);
}

void EngineHost::processBlock(float* outInterleavedStereo, int frames) {
  ScopedNoDenormals noDenormals;
  EngineCommand command;
  while (m_commands.tryPop(command)) processCommand(command);
  while (m_bgCommands.tryPop(command)) processCommand(command);
  m_engine.render(outInterleavedStereo, frames);
}

// Release owned raw-pointer payloads that would otherwise leak if a command is
// dropped (queue full) or never consumed.
static void releaseOwnedPayloads(EngineCommand& cmd) {
  delete cmd.sequencer; cmd.sequencer = nullptr;
  delete cmd.pattern; cmd.pattern = nullptr;
  delete cmd.clip; cmd.clip = nullptr;
  delete cmd.padProgram; cmd.padProgram = nullptr;
  delete cmd.preparedImport; cmd.preparedImport = nullptr;
  delete cmd.section; cmd.section = nullptr;
  delete cmd.arrangement; cmd.arrangement = nullptr;
}

bool EngineHost::post(const EngineCommand& command) {
  if (m_commands.tryPush(command)) return true;
  // Queue full: caller hands us ownership; free owned payloads instead of leaking.
  EngineCommand mutableCopy = command;
  releaseOwnedPayloads(mutableCopy);
  return false;
}

bool EngineHost::pollEvent(EngineEvent& event) {
  return m_events.tryPop(event);
}

void EngineHost::processCommand(const EngineCommand& command) {
  switch (command.type) {
    case CommandType::SetParam: {
      m_engine.applyParameter(command.paramId, command.value);
      if (std::strcmp(command.paramId, "seq.swing") == 0) m_engine.transport().swing = m_engine.params().getReal("seq.swing");
      if (std::strcmp(command.paramId, "seq.strength") == 0) { /* reserved */ }
      EngineEvent event;
      event.type = EventType::ParamChanged;
      event.value = command.value;
      std::strncpy(event.paramId, command.paramId, sizeof(event.paramId) - 1);
      m_events.tryPush(event);
      break;
    }
    case CommandType::TriggerPad:
      m_engine.triggerPad(command.pad, command.velocity);
      emitPadState(command.pad);
      break;
    case CommandType::ReleasePad:
      m_engine.releasePad(command.pad);
      emitPadState(command.pad);
      break;
    case CommandType::SetPadLoop:
      m_engine.setPadLoop(command.pad, command.flag);
      break;
    case CommandType::Transport:
      m_engine.transport().playing = command.flag;
      if (command.value >= 0.0) m_engine.transport().positionBeats = command.value;
      emitTransport();
      break;
    case CommandType::SelectSlot:
      if (m_engine.selectSlot(command.slot)) emitMemory();
      break;
    case CommandType::CommitToPads:
      if (m_engine.commitToPads(command.bank, command.startPad, command.rootSlice,
                                command.clearUnmapped, static_cast<int>(command.autoRoute)))
        emitMemory();
      break;
    case CommandType::SetSlices: {
      const int count = std::clamp(command.sliceCount, 0, int(command.slices.size()));
      std::vector<Slice> slices(command.slices.begin(), command.slices.begin() + count);
      m_engine.setSlices(std::move(slices));
      emitMemory();
      break;
    }
    case CommandType::SetSequencerState:
      if (command.sequencer) {
        m_engine.setSequencerState(std::move(*command.sequencer));
        delete command.sequencer;
      }
      break;
    case CommandType::SetSequencerNotes: {
      std::vector<NoteEvent> notes;
      const int count = std::clamp(command.noteCount, 0, int(command.notes.size()));
      notes.reserve(size_t(count));
      for (int i = 0; i < count; ++i) {
        const auto& n = command.notes[size_t(i)];
        NoteEvent e;
        e.id = n.id;
        e.pitch = n.pitch;
        e.startBeat = n.startBeat;
        e.lengthBeat = n.lengthBeat;
        e.velocity = n.velocity;
        e.pan = n.pan;
        e.releaseBeat = n.releaseBeat;
        e.cc74 = n.cc74;
        e.mute = n.mute;
        notes.push_back(std::move(e));
      }
      m_engine.setSequencerNotes(command.patternId, notes);
      break;
    }
    case CommandType::SetPlayMode:
      m_engine.setPlayModeSong(command.flag);
      break;
    case CommandType::SetLoop:
      m_engine.setLoop(command.flag, command.value, command.value2);
      emitTransport();
      break;
    case CommandType::SetActivePattern:
      m_engine.setActivePattern(command.patternId);
      break;
    case CommandType::SaveProject: {
      EngineEvent ev;
      ev.type = EventType::ProjectSnapshot;
      ev.payload = m_engine.saveProjectSnapshot();
      m_events.tryPush(ev);
      break;
    }
    case CommandType::LoadProject: {
      std::string err;
      const bool ok = m_engine.loadProjectSnapshot(command.payload, &err);
      EngineEvent ev;
      ev.type = EventType::ProjectLoaded;
      ev.active = ok;
      std::strncpy(ev.message, ok ? "ok" : err.c_str(), sizeof(ev.message) - 1);
      m_events.tryPush(ev);
      if (ok) { emitTransport(); emitMemory(); }
      break;
    }
    case CommandType::ImportFile: {
      const std::string& path = command.payload;
      // Truncating here would make the worker open a different path than the
      // one requested, so refuse the request and say why.
      if (path.size() >= kImportPathMax) {
        EngineEvent ev;
        ev.type = EventType::Error;
        ev.active = false;
        std::snprintf(ev.message, sizeof(ev.message), "import path too long (max %zu characters)",
                      kImportPathMax - 1);
        m_events.tryPush(ev);
        break;
      }
      // Allocation-free: copy path to fixed mailbox, worker thread picks it up.
      if (!m_importPending.load(std::memory_order_acquire)) {
        const size_t n = path.size();
        std::memcpy(m_importPath.data(), path.data(), n);
        m_importPath[n] = '\0';
        m_importPending.store(true, std::memory_order_release);
      } else {
        EngineEvent ev;
        ev.type = EventType::Error;
        ev.active = false;
        std::strncpy(ev.message, "import already in progress", sizeof(ev.message) - 1);
        m_events.tryPush(ev);
      }
      break;
    }
    case CommandType::ApplyImport: {
      std::string err;
      const bool ok = command.preparedImport && m_engine.applyPreparedImport(*command.preparedImport, &err);
      if (!ok && command.preparedImport && err.empty()) err = command.preparedImport->error;
      delete command.preparedImport;
      EngineEvent ev;
      ev.type = ok ? EventType::SampleLoaded : EventType::Error;
      ev.active = ok;
      std::strncpy(ev.message, ok ? "ok" : err.c_str(), sizeof(ev.message) - 1);
      m_events.tryPush(ev);
      if (ok) { emitMemory(); }
      break;
    }
    case CommandType::ApplyChordProgression:
    case CommandType::ApplySessionPlayer: {
      // RT hardening: never generate on audio thread. Capture source on audio thread, offload generation to worker.
      EngineCommand job = command;
      job.pattern = nullptr;
      if (command.type == CommandType::ApplySessionPlayer) {
        std::string sourcePatternId;
        json::Value root; std::string jerr;
        if (json::parse(command.payload, root, &jerr) && root.isObject()) {
          auto it = root.asObject()->find("sourcePatternId");
          if (it != root.asObject()->end()) sourcePatternId = it->second.stringOr("");
          if (sourcePatternId.empty()) { auto it2 = root.asObject()->find("sourceId"); if (it2 != root.asObject()->end()) sourcePatternId = it2->second.stringOr(""); }
        }
        const auto& seq = m_engine.sequencer();
        const std::string sid = !sourcePatternId.empty() ? sourcePatternId
                                : (!seq.selectedPatternId.empty() ? seq.selectedPatternId : seq.activePatternId);
        if (!sid.empty()) {
          for (const auto& p : seq.patterns) {
            if (p.id == sid) { job.pattern = new Pattern(p); break; }
          }
        }
      }
      enqueueWorkerJob(std::move(job));
      break;
    }
    case CommandType::AnalyzeNotation: {
      std::string patternId = command.patternId[0] ? std::string(command.patternId) : std::string();
      if (patternId.empty() && !command.payload.empty()) {
        json::Value root; std::string jerr;
        if (json::parse(command.payload, root, &jerr) && root.isObject()) {
          auto it = root.asObject()->find("patternId");
          if (it != root.asObject()->end()) patternId = it->second.stringOr("");
          if (patternId.empty()) {
            auto it2 = root.asObject()->find("sourcePatternId");
            if (it2 != root.asObject()->end()) patternId = it2->second.stringOr("");
          }
        }
      }
      const NotationReport r = patternId.empty() ? m_engine.analyzeCurrentNotation() : m_engine.analyzeCurrentNotation(patternId);
      EngineEvent ev;
      ev.type = EventType::NotationAnalysis;
      ev.active = r.valid;
      if (!patternId.empty()) std::snprintf(ev.paramId, sizeof(ev.paramId), "%s", patternId.c_str());
      ev.payload = notationReportToJson(r);
      m_events.tryPush(ev);
      break;
    }
    case CommandType::PromoteGeneratedTake: {
      std::string takeId = command.payload;
      std::string targetId = command.patternId[0] ? std::string(command.patternId) : std::string();
      json::Value root; std::string jerr;
      if (json::parse(command.payload, root, &jerr) && root.isObject()) {
        auto it = root.asObject()->find("takePatternId"); if (it != root.asObject()->end()) takeId = it->second.stringOr(takeId);
        auto it2 = root.asObject()->find("targetPatternId"); if (it2 != root.asObject()->end()) targetId = it2->second.stringOr(targetId);
      }
      if (!takeId.empty() && !targetId.empty()) m_engine.promoteGeneratedTake(takeId, targetId);
      break;
    }
    case CommandType::ReleaseAll:
      m_engine.releaseAll();
      break;
    case CommandType::UpsertPattern:
      if (command.pattern) {
        m_engine.upsertPattern(*command.pattern);
        delete command.pattern;
      }
      break;
    case CommandType::UpsertClip:
      if (command.clip) {
        m_engine.upsertClip(*command.clip);
        delete command.clip;
      }
      break;
    case CommandType::DeleteClip:
      m_engine.deleteClip(command.patternId);
      break;
    case CommandType::UpsertSection:
      if (command.section) {
        m_engine.upsertSection(*command.section);
        delete command.section;
      }
      break;
    case CommandType::DeleteSection:
      m_engine.deleteSection(command.patternId);
      break;
    case CommandType::SaveArrangement:
      if (command.arrangement) {
        m_engine.saveArrangement(*command.arrangement);
        delete command.arrangement;
      }
      break;
    case CommandType::RecallArrangement:
      m_engine.recallArrangement(command.patternId);
      break;
    case CommandType::DeleteArrangement:
      m_engine.deleteArrangement(command.patternId);
      break;
    case CommandType::SetPadProgram:
      // Either an owned PadProgram, a JSON patch, or both: a patch on its own
      // refines the pad's current program.
      if (command.padProgram || !command.payload.empty()) {
        PadProgram pp = m_engine.padProgram(command.pad);
        bool appliedPatch = false;
        if (!command.payload.empty()) {
          json::Value root; std::string jerr;
          if (json::parse(command.payload, root, &jerr) && root.isObject()) {
            auto* obj = root.asObject();
            auto prit = obj->find("program");
            if (prit != obj->end() && prit->second.isObject()) {
              auto* po = prit->second.asObject();
              auto has = [&](const char* k){ return po->find(k) != po->end(); };
              auto gi = [&](const char* k, int d){ auto it=po->find(k); return it!=po->end()?it->second.intOr(d):d; };
              auto gn = [&](const char* k, double d){ auto it=po->find(k); return it!=po->end()?it->second.numberOr(d):d; };
              auto gb = [&](const char* k, bool d){ auto it=po->find(k); return it!=po->end()?it->second.boolOr(d):d; };
              if (has("playMode")) pp.playMode = PadPlayMode(std::clamp(gi("playMode", int(pp.playMode)), 0, 2));
              if (has("padPoly")) pp.padPoly = gb("padPoly", pp.padPoly);
              if (has("muteGroup")) pp.muteGroup = std::clamp(gi("muteGroup", pp.muteGroup), 0, 32);
              if (auto it=po->find("muteTargets"); it!=po->end() && it->second.isArray()) { auto& a=*it->second.asArray(); for (size_t k=0;k<4&&k<a.size();++k) pp.muteTargets[k]=a[k].intOr(-1); }
              if (auto it=po->find("simultaneous"); it!=po->end() && it->second.isArray()) { auto& a=*it->second.asArray(); for (size_t k=0;k<4&&k<a.size();++k) pp.simultaneous[k]=a[k].intOr(-1); }
              if (has("layerPlay")) pp.layerPlay = LayerPlayMode(std::clamp(gi("layerPlay", int(pp.layerPlay)), 0, 2));
              if (has("ampAttackMs")) pp.ampAttackMs = gn("ampAttackMs", pp.ampAttackMs);
              if (has("ampDecayMs")) pp.ampDecayMs = gn("ampDecayMs", pp.ampDecayMs);
              if (has("ampSustain")) pp.ampSustain = gn("ampSustain", pp.ampSustain);
              if (has("ampReleaseMs")) pp.ampReleaseMs = gn("ampReleaseMs", pp.ampReleaseMs);
              if (auto it=po->find("filterType"); it!=po->end()) { const auto ft=it->second.stringOr("lowpass"); if(ft=="highpass") pp.filterType=PadFilterType::Highpass; else if(ft=="bandpass") pp.filterType=PadFilterType::Bandpass; else if(ft=="off") pp.filterType=PadFilterType::Off; else pp.filterType=PadFilterType::Lowpass; }
              if (has("filterCutoffHz")) pp.filterCutoffHz = gn("filterCutoffHz", pp.filterCutoffHz);
              if (has("filterRes")) pp.filterRes = gn("filterRes", pp.filterRes);
              if (has("filterEnvDepth")) pp.filterEnvDepth = gn("filterEnvDepth", pp.filterEnvDepth);
              if (has("filterEnvDecayMs")) pp.filterEnvDecayMs = gn("filterEnvDecayMs", pp.filterEnvDecayMs);
              if (auto it=po->find("layers"); it!=po->end() && it->second.isArray()) {
                auto& la=*it->second.asArray();
                for (size_t li=0; li<4 && li<la.size(); ++li) { auto* lo=la[li].asObject(); if(!lo) continue;
                  auto lgi=[&](const char* k,int d){ auto kt=lo->find(k); return kt!=lo->end()?kt->second.intOr(d):d; };
                  auto lgn=[&](const char* k,double d){ auto kt=lo->find(k); return kt!=lo->end()?kt->second.numberOr(d):d; };
                  auto& L=pp.layers[li];
                  if (lo->find("sampleSlot")!=lo->end()) L.sampleSlot=lgi("sampleSlot",L.sampleSlot);
                  if (lo->find("sliceIndex")!=lo->end()) L.sliceIndex=lgi("sliceIndex",L.sliceIndex);
                  if (lo->find("velocityMin")!=lo->end()) L.velocityMin=std::clamp(lgi("velocityMin",L.velocityMin),0,127);
                  if (lo->find("velocityMax")!=lo->end()) L.velocityMax=std::clamp(lgi("velocityMax",L.velocityMax),0,127);
                  if (lo->find("levelDb")!=lo->end()) L.levelDb=lgn("levelDb",L.levelDb);
                  if (lo->find("pan")!=lo->end()) L.pan=lgn("pan",L.pan);
                  if (lo->find("tuneSemis")!=lo->end()) L.tuneSemis=lgn("tuneSemis",L.tuneSemis);
                  if (lo->find("fineCents")!=lo->end()) L.fineCents=lgn("fineCents",L.fineCents);
                }
              }
              m_engine.setPadProgram(command.pad, pp);
              appliedPatch = true;
            }
          }
        }
        if (!appliedPatch && command.padProgram) m_engine.setPadProgram(command.pad, *command.padProgram);
        delete command.padProgram;
      }
      break;
    case CommandType::SetPerformance: {
      json::Value root; std::string jerr;
      if (json::parse(command.payload, root, &jerr) && root.isObject()) {
        auto* obj = root.asObject();
        auto pit = obj->find("patch");
        if (pit != obj->end() && pit->second.isObject()) {
          auto* po = pit->second.asObject();
          auto& perf = m_engine.performance();
          if (auto it=po->find("noteRepeatEnabled"); it!=po->end()) perf.noteRepeatEnabled = it->second.boolOr(perf.noteRepeatEnabled);
          if (auto it=po->find("noteRepeatLatch"); it!=po->end()) perf.noteRepeatLatch = it->second.boolOr(perf.noteRepeatLatch);
          if (auto it=po->find("halfLevel"); it!=po->end()) perf.halfLevel = it->second.boolOr(perf.halfLevel);
          if (auto it=po->find("fullLevel"); it!=po->end()) perf.fullLevel = it->second.boolOr(perf.fullLevel);
          if (auto it=po->find("sixteenLevelsPad"); it!=po->end()) perf.sixteenLevelsPad = std::clamp(it->second.intOr(perf.sixteenLevelsPad), 0, 63);
          if (auto it=po->find("noteRepeatRate"); it!=po->end()) {
            const auto r = it->second.stringOr("1/16");
            if (r=="1/4") perf.noteRepeatRate=NoteRepeatRate::N1_4;
            else if (r=="1/8") perf.noteRepeatRate=NoteRepeatRate::N1_8;
            else if (r=="1/16") perf.noteRepeatRate=NoteRepeatRate::N1_16;
            else if (r=="1/32") perf.noteRepeatRate=NoteRepeatRate::N1_32;
            else if (r=="1/8T") perf.noteRepeatRate=NoteRepeatRate::N1_8T;
            else if (r=="1/16T") perf.noteRepeatRate=NoteRepeatRate::N1_16T;
            else if (r=="1/32T") perf.noteRepeatRate=NoteRepeatRate::N1_32T;
          }
          if (auto it=po->find("sixteenLevelsMode"); it!=po->end()) {
            const auto m = it->second.stringOr("off");
            if (m=="off") perf.sixteenLevelsMode=SixteenLevelsMode::Off;
            else if (m=="velocity") perf.sixteenLevelsMode=SixteenLevelsMode::Velocity;
            else if (m=="tune") perf.sixteenLevelsMode=SixteenLevelsMode::Tune;
            else if (m=="filter") perf.sixteenLevelsMode=SixteenLevelsMode::Filter;
            else if (m=="decay") perf.sixteenLevelsMode=SixteenLevelsMode::Decay;
          }
          if (auto it=po->find("padMuteMode"); it!=po->end()) perf.padMuteMode = it->second.boolOr(perf.padMuteMode);
          if (auto it=po->find("mutedPads"); it!=po->end() && it->second.isArray()) {
            perf.mutedPads.fill(false);
            for (const auto& v : *it->second.asArray()) { int p=v.intOr(-1); if (p>=0&&p<64) perf.mutedPads[size_t(p)] = true; }
          }
          if (!perf.noteRepeatEnabled) m_engine.clearNoteRepeatHeld();
        }
      }
      break;
    }
    case CommandType::SequenceQueue:
      m_engine.transport().queuedPatternId = command.patternId;
      break;
    case CommandType::EraseEvents: {
      auto& seq = m_engine.sequencer();
      const std::string pid = command.patternId[0] ? std::string(command.patternId) : m_engine.transport().activePatternId;
      const int pad = command.pad;
      const double fromBeat = command.value;
      const double toBeat = command.value2;
      for (auto& pat : seq.patterns) {
        if (pat.id != pid) continue;
        pat.notes.erase(std::remove_if(pat.notes.begin(), pat.notes.end(), [&](const auto& n) {
          const bool inRange = (n.startBeat + n.lengthBeat) > fromBeat && n.startBeat < toBeat;
          if (!inRange) return false;
          if (pad < 0) return true;
          return n.pitch == (pad + 36) || n.pitch == pad;
        }), pat.notes.end());
      }
      break;
    }
    case CommandType::PadMuteToggle: {
      const int pad = std::clamp(command.pad, 0, 63);
      auto& perf = m_engine.performance();
      if (command.value > 0.5) perf.mutedPads[size_t(pad)] = command.flag;
      else perf.mutedPads[size_t(pad)] = !perf.mutedPads[size_t(pad)];
      break;
    }
    case CommandType::SampleEdit: {
      std::string err;
      const double c = command.payload.empty() ? 0.0 : std::strtod(command.payload.c_str(), nullptr);
      const bool ok = m_engine.editSample(command.paramId, command.value, command.value2, c, &err);
      if (ok) {
        emitMemory();
        if (auto s = m_engine.sample()) {
          EngineEvent sev; sev.type = EventType::SampleLoaded;
          sev.payload = std::string("{\"id\":\"") + s->id + "\",\"name\":\"" + s->name + "\",\"frames\":" + std::to_string(s->frames) + ",\"channels\":" + std::to_string(s->channels) + ",\"sampleRate\":" + std::to_string(s->sampleRate) + ",\"undoDepth\":" + std::to_string(m_engine.sampleUndoDepth()) + ",\"redoDepth\":" + std::to_string(m_engine.sampleRedoDepth()) + "}";
          m_events.tryPush(sev);
        }
        {
          EngineEvent ev; ev.type = EventType::SlicesUpdated;
          std::string p = "\"sampleId\":\"" + (m_engine.sample() ? m_engine.sample()->id : std::string("")) + "\",\"slices\":[";
          const auto& sl = m_engine.slices();
          for (size_t i=0;i<sl.size();++i){ if(i) p+=","; const auto& s=sl[i]; p+="{\"index\":"+std::to_string(s.index)+",\"startFrame\":"+std::to_string(s.startFrame)+",\"endFrame\":"+std::to_string(s.endFrame)+",\"confidence\":"+std::to_string(s.confidence)+"}"; }
          p += "]";
          ev.payload = p;
          m_events.tryPush(ev);
        }
        emitTransport();
      } else {
        EngineEvent ev; ev.type = EventType::Error; std::strncpy(ev.message, err.c_str(), sizeof(ev.message)-1); m_events.tryPush(ev);
      }
      break;
    }
    case CommandType::FindZeroCrossing: {
      const uint32_t frame = uint32_t(std::max(0.0, command.value));
      const uint32_t radius = uint32_t(std::clamp(command.value2, 1.0, 16384.0));
      const int64_t snapped = m_engine.findNearestZeroCrossing(frame, radius);
      const uint32_t outFrame = snapped >= 0 ? uint32_t(snapped) : frame;
      EngineEvent ev; ev.type = EventType::ZeroCrossingResult;
      ev.payload = std::string("\"frame\":") + std::to_string(frame) +
                   ",\"snappedFrame\":" + std::to_string(outFrame) +
                   ",\"target\":\"" + command.paramId + "\"";
      m_events.tryPush(ev);
      break;
    }
    case CommandType::UndoSampleEdit: {
      std::string err;
      const bool ok = m_engine.undoSampleEdit(&err);
      if (ok) {
        emitMemory();
        if (auto s = m_engine.sample()) {
          EngineEvent sev; sev.type = EventType::SampleLoaded;
          sev.payload = std::string("{\"id\":\"") + s->id + "\",\"name\":\"" + s->name + "\",\"frames\":" + std::to_string(s->frames) + ",\"channels\":" + std::to_string(s->channels) + ",\"sampleRate\":" + std::to_string(s->sampleRate) + ",\"undoDepth\":" + std::to_string(m_engine.sampleUndoDepth()) + ",\"redoDepth\":" + std::to_string(m_engine.sampleRedoDepth()) + "}";
          m_events.tryPush(sev);
        }
        {
          EngineEvent ev; ev.type = EventType::SlicesUpdated;
          std::string p = "\"sampleId\":\"" + (m_engine.sample() ? m_engine.sample()->id : std::string("")) + "\",\"slices\":[";
          const auto& sl = m_engine.slices();
          for (size_t i=0;i<sl.size();++i){ if(i) p+=","; const auto& s=sl[i]; p+="{\"index\":"+std::to_string(s.index)+",\"startFrame\":"+std::to_string(s.startFrame)+",\"endFrame\":"+std::to_string(s.endFrame)+",\"confidence\":"+std::to_string(s.confidence)+"}"; }
          p += "]";
          ev.payload = p;
          m_events.tryPush(ev);
        }
        emitTransport();
      } else {
        EngineEvent ev; ev.type = EventType::Error; std::strncpy(ev.message, err.c_str(), sizeof(ev.message)-1); m_events.tryPush(ev);
      }
      break;
    }
    case CommandType::RedoSampleEdit: {
      std::string err;
      const bool ok = m_engine.redoSampleEdit(&err);
      if (ok) {
        emitMemory();
        if (auto s = m_engine.sample()) {
          EngineEvent sev; sev.type = EventType::SampleLoaded;
          sev.payload = std::string("{\"id\":\"") + s->id + "\",\"name\":\"" + s->name + "\",\"frames\":" + std::to_string(s->frames) + ",\"channels\":" + std::to_string(s->channels) + ",\"sampleRate\":" + std::to_string(s->sampleRate) + ",\"undoDepth\":" + std::to_string(m_engine.sampleUndoDepth()) + ",\"redoDepth\":" + std::to_string(m_engine.sampleRedoDepth()) + "}";
          m_events.tryPush(sev);
        }
        {
          EngineEvent ev; ev.type = EventType::SlicesUpdated;
          std::string p = "\"sampleId\":\"" + (m_engine.sample() ? m_engine.sample()->id : std::string("")) + "\",\"slices\":[";
          const auto& sl = m_engine.slices();
          for (size_t i=0;i<sl.size();++i){ if(i) p+=","; const auto& s=sl[i]; p+="{\"index\":"+std::to_string(s.index)+",\"startFrame\":"+std::to_string(s.startFrame)+",\"endFrame\":"+std::to_string(s.endFrame)+",\"confidence\":"+std::to_string(s.confidence)+"}"; }
          p += "]";
          ev.payload = p;
          m_events.tryPush(ev);
        }
        emitTransport();
      } else {
        EngineEvent ev; ev.type = EventType::Error; std::strncpy(ev.message, err.c_str(), sizeof(ev.message)-1); m_events.tryPush(ev);
      }
      break;
    }
    case CommandType::PreviewRange: {
      const uint32_t start = uint32_t(std::max(0.0, command.value));
      const uint32_t end = uint32_t(std::max(0.0, command.value2));
      const float vel = std::clamp(float(command.velocity) / 127.0f, 0.0f, 1.0f);
      m_engine.previewRange(start, end, vel > 0.0f ? vel : 1.0f);
      break;
    }
    case CommandType::PreviewStop: {
      m_engine.stopPreview();
      break;
    }
  }
}

void EngineHost::emitPadState(int pad) {
  if (pad < 0 || pad >= 64) return;
  const PadState state = m_engine.padState(pad);
  EngineEvent event;
  event.type = EventType::PadState;
  event.pad = state.pad;
  event.active = state.active;
  event.voices = state.voices;
  event.sliceIndex = state.sliceIndex;
  m_events.tryPush(event);
}

void EngineHost::emitMemory() {
  EngineEvent event;
  event.type = EventType::Memory;
  event.memory = m_engine.memory();
  m_events.tryPush(event);
}

void EngineHost::emitTransport() {
  EngineEvent event;
  event.type = EventType::Transport;
  event.transport = m_engine.transport();
  m_events.tryPush(event);
}

} // namespace mpc3000
