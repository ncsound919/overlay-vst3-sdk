#pragma once

#include <cctype>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#endif

// Implementations of the MPC3000 React editor protocol handlers declared in
// Mpc3000Plugin.h. Included at the end of that header so this file can define
// Mpc3000Plugin members while still keeping the plugin header readable.
//
// The wire contract is ui/src/types/protocol.ts (PROTOCOL_VERSION 1.1.0):
//   UI -> plugin: UI_READY, SNAPSHOT_REQUEST, PARAM_SET, PARAM_BATCH_SET,
//                 GESTURE_*, PAD_TRIGGER/RELEASE, TRANSPORT, PERFORMANCE_SET,
//                 PAD_PROGRAM_SET, SEQUENCER_*, FX_CHAIN_SET, MIXER_*,
//                 SLICE_*, SAMPLE_EDIT*, FIND_ZERO_CROSSING, PROJECT_*,
//                 SYNTH_*, NOTATION_ANALYZE, CHORD/SESSION, PEAKS_REQUEST, ...
//   plugin -> UI: SNAPSHOT, PARAM_CHANGED, TRANSPORT_STATE, PAD_STATE,
//                 ACTIVE_NOTES, SEQUENCER_PLAYBACK, MEMORY, MIXER_METERS,
//                 SLICE_CANDIDATES, SLICES_UPDATED, ZERO_CROSSING_RESULT,
//                 PROJECT_SNAPSHOT/LOADED, SAMPLE_LOADED, SYNTH_STATE,
//                 NOTATION_ANALYSIS, SESSION_PLAYER_RESULT, PEAKS_DATA, ERROR.

namespace opk::plugins {

namespace mpcui {

using Json = nlohmann::json;

inline std::string jstr(const Json& o, const char* key, const char* fallback = "") {
    if (!o.is_object()) return fallback;
    const auto it = o.find(key);
    if (it == o.end() || !it->is_string()) return fallback;
    return it->get<std::string>();
}
inline double jnum(const Json& o, const char* key, double fallback = 0.0) {
    if (!o.is_object()) return fallback;
    const auto it = o.find(key);
    if (it == o.end() || !it->is_number()) return fallback;
    const double v = it->get<double>();
    return std::isfinite(v) ? v : fallback;
}
inline int jint(const Json& o, const char* key, int fallback = 0) {
    if (!o.is_object()) return fallback;
    const auto it = o.find(key);
    if (it == o.end() || !it->is_number()) return fallback;
    const double v = it->get<double>();
    return std::isfinite(v) ? static_cast<int>(v) : fallback;
}
inline bool jbool(const Json& o, const char* key, bool fallback = false) {
    if (!o.is_object()) return fallback;
    const auto it = o.find(key);
    if (it == o.end()) return fallback;
    if (it->is_boolean()) return it->get<bool>();
    if (it->is_number()) return it->get<double>() != 0.0;
    return fallback;
}
inline int jnumOrInt(const Json& v, int fallback = -1) {
    if (v.is_number()) {
        const double d = v.get<double>();
        return std::isfinite(d) ? static_cast<int>(d) : fallback;
    }
    return fallback;
}

inline std::string base64Encode(const std::vector<std::uint8_t>& bytes) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 2 < bytes.size()) {
        const std::uint32_t v = (static_cast<std::uint32_t>(bytes[i]) << 16) |
                                (static_cast<std::uint32_t>(bytes[i + 1]) << 8) |
                                static_cast<std::uint32_t>(bytes[i + 2]);
        out.push_back(kTable[(v >> 18) & 63]);
        out.push_back(kTable[(v >> 12) & 63]);
        out.push_back(kTable[(v >> 6) & 63]);
        out.push_back(kTable[v & 63]);
        i += 3;
    }
    if (i < bytes.size()) {
        const std::uint32_t b0 = bytes[i];
        const std::uint32_t b1 = i + 1 < bytes.size() ? bytes[i + 1] : 0;
        const std::uint32_t v = (b0 << 16) | (b1 << 8);
        out.push_back(kTable[(v >> 18) & 63]);
        out.push_back(kTable[(v >> 12) & 63]);
        out.push_back(i + 1 < bytes.size() ? kTable[(v >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

inline bool pathWithin(const std::filesystem::path& path, const std::filesystem::path& root) {
    std::error_code ec;
    const auto rel = std::filesystem::relative(path, root, ec);
    if (ec) return false;
    if (rel.empty()) return path == root || std::filesystem::equivalent(path, root, ec);
    const auto first = rel.begin();
    return first != rel.end() && *first != "..";
}

inline std::string envValue(const char* name) {
#if defined(_MSC_VER)
    char* buffer = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) != 0 || buffer == nullptr) return {};
    std::string out(buffer);
    std::free(buffer);
    return out;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

inline bool isAllowedBridgePath(const std::string& raw) {
    if (raw.empty()) return false;
    if (raw.find("..") != std::string::npos) return false;
    std::error_code ec;
    const std::filesystem::path requested(raw);
    if (!requested.is_absolute()) return false;
    const std::filesystem::path resolved = std::filesystem::weakly_canonical(requested, ec);
    if (ec && resolved.empty()) return false;
    std::vector<std::filesystem::path> roots;
    const std::string appData = envValue("APPDATA");
    if (!appData.empty()) roots.emplace_back(std::filesystem::path(appData) / "MPC3000");
    const std::string profile = envValue("USERPROFILE");
    if (!profile.empty()) {
        roots.emplace_back(std::filesystem::path(profile) / "Documents");
        roots.emplace_back(std::filesystem::path(profile) / "Music");
        roots.emplace_back(std::filesystem::path(profile) / "Desktop");
    }
    const std::filesystem::path temp = std::filesystem::temp_directory_path(ec);
    if (!ec && !temp.empty()) roots.push_back(temp);
    const std::filesystem::path canonicalRequested =
        std::filesystem::weakly_canonical(requested, ec);
    for (const auto& root : roots) {
        const std::filesystem::path canonicalRoot =
            std::filesystem::weakly_canonical(root, ec);
        if (ec) continue;
        if (pathWithin(canonicalRequested, canonicalRoot)) return true;
    }
    return false;
}

inline mpc3000::NoteEvent parseNote(const Json& no) {
    mpc3000::NoteEvent n;
    n.id = jstr(no, "id");
    n.pitch = jint(no, "pitch", 0);
    n.startBeat = jnum(no, "startBeat", 0.0);
    n.lengthBeat = jnum(no, "lengthBeat", 0.25);
    n.velocity = jint(no, "velocity", 100);
    n.pan = jnum(no, "pan", 0.0);
    n.releaseBeat = jnum(no, "releaseBeat", 0.0);
    n.cc74 = jint(no, "cc74", 0);
    n.mute = jbool(no, "mute", false);
    return n;
}

inline mpc3000::Slice parseSlice(const Json& so) {
    mpc3000::Slice s;
    s.index = static_cast<std::uint32_t>(std::max(0, jint(so, "index", 0)));
    s.startFrame = static_cast<std::uint32_t>(std::max(0, jint(so, "startFrame", 0)));
    s.endFrame = static_cast<std::uint32_t>(std::max(0, jint(so, "endFrame", 0)));
    s.confidence = static_cast<float>(jnum(so, "confidence", 1.0));
    return s;
}

inline mpc3000::Pattern parsePattern(const Json& po) {
    mpc3000::Pattern p;
    p.id = jstr(po, "id");
    p.name = jstr(po, "name", p.id.c_str());
    p.lengthBeats = jnum(po, "lengthBeats", p.lengthBeats);
    p.channelId = jstr(po, "channelId", p.channelId.c_str());
    p.laneKind = jstr(po, "laneKind", p.laneKind.c_str());
    p.absolutePads = jbool(po, "absolutePads", false);
    if (po.contains("scaleRoot")) p.scaleRoot = jint(po, "scaleRoot", p.scaleRoot);
    if (po.contains("scaleMode")) p.scaleMode = jstr(po, "scaleMode", p.scaleMode.c_str());
    if (po.contains("foldScale")) p.foldScale = jbool(po, "foldScale", false);
    if (const auto nit = po.find("notes"); nit != po.end() && nit->is_array()) {
        for (const auto& nv : *nit) {
            if (!nv.is_object()) continue;
            p.notes.push_back(parseNote(nv));
        }
    }
    if (const auto ait = po.find("automationLanes"); ait != po.end() && ait->is_array()) {
        for (const auto& av : *ait) {
            if (!av.is_object()) continue;
            mpc3000::AutomationLane lane;
            lane.id = jstr(av, "id");
            lane.target = jstr(av, "target");
            lane.enabled = jbool(av, "enabled", true);
            lane.curve = jstr(av, "curve", "linear");
            lane.tension = jnum(av, "tension", 0.5);
            if (const auto pit = av.find("points"); pit != av.end() && pit->is_array()) {
                for (const auto& pv : *pit) {
                    if (!pv.is_object()) continue;
                    mpc3000::AutomationPoint pt;
                    pt.beat = jnum(pv, "beat", 0.0);
                    pt.value = jnum(pv, "value", 0.0);
                    if (const auto hit = pv.find("handleIn"); hit != pv.end() && hit->is_object()) {
                        pt.hasHandleIn = true;
                        pt.handleInBeat = jnum(*hit, "beat", pt.beat);
                        pt.handleInValue = jnum(*hit, "value", pt.value);
                    }
                    if (const auto hot = pv.find("handleOut"); hot != pv.end() && hot->is_object()) {
                        pt.hasHandleOut = true;
                        pt.handleOutBeat = jnum(*hot, "beat", pt.beat);
                        pt.handleOutValue = jnum(*hot, "value", pt.value);
                    }
                    lane.points.push_back(pt);
                }
            }
            p.automationLanes.push_back(std::move(lane));
        }
    }
    return p;
}

inline mpc3000::ArrangementClip parseClip(const Json& co) {
    mpc3000::ArrangementClip c;
    c.id = jstr(co, "id");
    c.patternId = jstr(co, "patternId");
    c.trackIndex = jint(co, "trackIndex", 0);
    c.startBeat = jnum(co, "startBeat", 0.0);
    c.lengthBeat = jnum(co, "lengthBeat", 16.0);
    c.offsetBeat = jnum(co, "offsetBeat", 0.0);
    c.mute = jbool(co, "mute", false);
    return c;
}

inline void parsePadProgram(const Json& po, mpc3000::PadProgram& pp) {
    const std::string playMode = jstr(po, "playMode", "oneShot");
    pp.playMode = playMode == "noteOn" ? mpc3000::PadPlayMode::NoteOn
                 : playMode == "noteOff" ? mpc3000::PadPlayMode::NoteOff
                                         : mpc3000::PadPlayMode::OneShot;
    if (po.contains("padPoly")) pp.padPoly = jbool(po, "padPoly", pp.padPoly);
    if (po.contains("channel")) pp.channel = std::clamp(jint(po, "channel", pp.channel), 0, 7);
    if (po.contains("muteGroup")) pp.muteGroup = std::clamp(jint(po, "muteGroup", pp.muteGroup), 0, 32);
    if (po.contains("ampAttackMs")) pp.ampAttackMs = jnum(po, "ampAttackMs", pp.ampAttackMs);
    if (po.contains("ampDecayMs")) pp.ampDecayMs = jnum(po, "ampDecayMs", pp.ampDecayMs);
    if (po.contains("ampSustain")) pp.ampSustain = jnum(po, "ampSustain", pp.ampSustain);
    if (po.contains("ampReleaseMs")) pp.ampReleaseMs = jnum(po, "ampReleaseMs", pp.ampReleaseMs);
    if (po.contains("filterCutoffHz")) pp.filterCutoffHz = jnum(po, "filterCutoffHz", pp.filterCutoffHz);
    if (po.contains("filterRes")) pp.filterRes = jnum(po, "filterRes", pp.filterRes);
    if (po.contains("filterEnvDepth")) pp.filterEnvDepth = jnum(po, "filterEnvDepth", pp.filterEnvDepth);
    if (po.contains("filterEnvDecayMs")) pp.filterEnvDecayMs = jnum(po, "filterEnvDecayMs", pp.filterEnvDecayMs);
    if (po.contains("filterType")) {
        const std::string ft = jstr(po, "filterType", "lowpass");
        if (ft == "highpass") pp.filterType = mpc3000::PadFilterType::Highpass;
        else if (ft == "bandpass") pp.filterType = mpc3000::PadFilterType::Bandpass;
        else if (ft == "off") pp.filterType = mpc3000::PadFilterType::Off;
        else pp.filterType = mpc3000::PadFilterType::Lowpass;
    }
    if (po.contains("layerPlay")) pp.layerPlay = static_cast<mpc3000::LayerPlayMode>(
        std::clamp(jint(po, "layerPlay", static_cast<int>(pp.layerPlay)), 0, 2));
    if (const auto arr = po.find("muteTargets"); arr != po.end() && arr->is_array()) {
        for (int i = 0; i < 4 && i < static_cast<int>(arr->size()); ++i) {
            pp.muteTargets[static_cast<std::size_t>(i)] = jnumOrInt((*arr)[static_cast<std::size_t>(i)], -1);
        }
    }
    if (const auto arr = po.find("simultaneous"); arr != po.end() && arr->is_array()) {
        for (int i = 0; i < 4 && i < static_cast<int>(arr->size()); ++i) {
            pp.simultaneous[static_cast<std::size_t>(i)] = jnumOrInt((*arr)[static_cast<std::size_t>(i)], -1);
        }
    }
    if (const auto layers = po.find("layers"); layers != po.end() && layers->is_array()) {
        for (int i = 0; i < 4 && i < static_cast<int>(layers->size()); ++i) {
            const auto& lo = (*layers)[static_cast<std::size_t>(i)];
            if (!lo.is_object()) continue;
            auto& L = pp.layers[static_cast<std::size_t>(i)];
            if (lo.contains("sampleSlot")) L.sampleSlot = jint(lo, "sampleSlot", L.sampleSlot);
            if (lo.contains("sliceIndex")) L.sliceIndex = jint(lo, "sliceIndex", L.sliceIndex);
            if (lo.contains("velocityMin")) L.velocityMin = std::clamp(jint(lo, "velocityMin", L.velocityMin), 0, 127);
            if (lo.contains("velocityMax")) L.velocityMax = std::clamp(jint(lo, "velocityMax", L.velocityMax), 0, 127);
            if (lo.contains("levelDb")) L.levelDb = jnum(lo, "levelDb", L.levelDb);
            if (lo.contains("pan")) L.pan = jnum(lo, "pan", L.pan);
            if (lo.contains("tuneSemis")) L.tuneSemis = jnum(lo, "tuneSemis", L.tuneSemis);
            if (lo.contains("fineCents")) L.fineCents = jnum(lo, "fineCents", L.fineCents);
        }
    }
}

inline std::string chooseOpenFile(const wchar_t* filter, const wchar_t* title) {
#if defined(_WIN32)
    wchar_t path[4096] = {};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = GetActiveWindow();
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path;
    dialog.nMaxFile = 4096;
    dialog.lpstrTitle = title;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&dialog) == FALSE) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) return {};
    std::string out(static_cast<std::size_t>(bytes - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, path, -1, out.data(), bytes, nullptr, nullptr);
    return out;
#else
    (void)filter;
    (void)title;
    return {};
#endif
}

inline int mixerIndexForChannelId(const std::string& channelId) {
    if (channelId.rfind("ch-", 0) == 0) {
        return std::clamp(std::atoi(channelId.c_str() + 3) - 1, 0, 7);
    }
    if (channelId == "bus-a") return 9;
    if (channelId == "bus-b") return 10;
    return 8;
}

} // namespace mpcui

// ---------------------------------------------------------------------------
// EngineHost -> UI event pump
// ---------------------------------------------------------------------------
inline void Mpc3000Plugin::drainEngineHostEvents() {
    mpc3000::EngineEvent event;
    int drained = 0;
    while (drained < 256 && engineHost_.pollEvent(event)) {
        ++drained;
        switch (event.type) {
            case mpc3000::EventType::ParamChanged:
                queueMpcEvent(Json{{"type", "PARAM_CHANGED"},
                                   {"id", std::string(event.paramId)},
                                   {"value", event.value},
                                   {"origin", "ui"}});
                break;
            case mpc3000::EventType::PadState: {
                Json j{{"type", "PAD_STATE"},
                       {"pad", event.pad},
                       {"active", event.active},
                       {"voices", event.voices}};
                if (event.sliceIndex >= 0) j["sliceIndex"] = event.sliceIndex;
                else j["sliceIndex"] = nullptr;
                queueMpcEvent(std::move(j));
                break;
            }
            case mpc3000::EventType::Memory:
                uiLastMemLive_ = event.memory.liveBytes;
                uiLastMemSlots_ = event.memory.slotsUsed;
                queueMpcEvent(Json{{"type", "MEMORY"},
                                   {"memory", Json{{"liveBytes", event.memory.liveBytes},
                                                   {"liveCap", event.memory.liveCap},
                                                   {"slotsUsed", event.memory.slotsUsed},
                                                   {"slotsCap", event.memory.slotsCap}}}});
                break;
            case mpc3000::EventType::Transport:
                queueMpcEvent(Json{{"type", "TRANSPORT_STATE"},
                                   {"state", transportJson(event.transport)}});
                break;
            case mpc3000::EventType::ProjectSnapshot:
                queueMpcEvent(Json{{"type", "PROJECT_SNAPSHOT"}, {"payload", event.payload}});
                break;
            case mpc3000::EventType::ProjectLoaded: {
                Json j{{"type", "PROJECT_LOADED"}, {"ok", event.active}};
                if (!event.active) j["message"] = std::string(event.message);
                queueMpcEvent(std::move(j));
                break;
            }
            case mpc3000::EventType::SampleLoaded: {
                Json sample = Json::parse(event.payload, nullptr, false);
                if (!sample.is_discarded() && sample.is_object()) {
                    queueMpcEvent(Json{{"type", "SAMPLE_LOADED"}, {"sample", std::move(sample)}});
                }
                break;
            }
            case mpc3000::EventType::SlicesUpdated: {
                Json body = Json::parse("{" + event.payload + "}", nullptr, false);
                if (body.is_object()) {
                    body["type"] = "SLICES_UPDATED";
                    queueMpcEvent(std::move(body));
                }
                break;
            }
            case mpc3000::EventType::NotationAnalysis: {
                Json report = Json::parse(event.payload, nullptr, false);
                if (report.is_discarded()) report = nullptr;
                queueMpcEvent(Json{{"type", "NOTATION_ANALYSIS"},
                                   {"patternId", std::string(event.paramId)},
                                   {"report", std::move(report)}});
                break;
            }
            case mpc3000::EventType::ZeroCrossingResult: {
                Json body = Json::parse("{" + event.payload + "}", nullptr, false);
                if (body.is_object()) {
                    body["type"] = "ZERO_CROSSING_RESULT";
                    queueMpcEvent(std::move(body));
                }
                break;
            }
            case mpc3000::EventType::Error:
            default:
                queueMpcError("ENGINE", std::string(event.message));
                break;
        }
    }
}

// ---------------------------------------------------------------------------
// Periodic UI state push (30 Hz timer + immediate post-message drain)
// ---------------------------------------------------------------------------
inline void Mpc3000Plugin::runMpcUiTick() {
    drainEngineHostEvents();
    const TryMessageGuard guard(engineGate_);
    if (!guard.locked()) return;
    auto& eng = engineHost_.engine();

    queueMpcEvent(Json{{"type", "TRANSPORT_STATE"}, {"state", transportJson(eng.transport())}});

    for (int i = 0; i < 128; ++i) {
        const auto state = eng.padState(i);
        const std::uint32_t key = padStateKey(state);
        if (key == uiLastPadKey_[static_cast<std::size_t>(i)]) continue;
        uiLastPadKey_[static_cast<std::size_t>(i)] = key;
        Json j{{"type", "PAD_STATE"},
               {"pad", i},
               {"active", state.active},
               {"voices", state.voices}};
        if (state.sliceIndex >= 0) j["sliceIndex"] = state.sliceIndex;
        else j["sliceIndex"] = nullptr;
        queueMpcEvent(std::move(j));
    }

    {
        auto notes = eng.activeMidiNotes();
        const auto seqNotes = eng.sequencerActiveMidiNotes();
        notes.insert(notes.end(), seqNotes.begin(), seqNotes.end());
        std::sort(notes.begin(), notes.end());
        notes.erase(std::unique(notes.begin(), notes.end()), notes.end());
        if (notes != uiLastActiveNotes_) {
            uiLastActiveNotes_ = notes;
            Json arr = Json::array();
            for (const int note : notes) arr.push_back(note);
            queueMpcEvent(Json{{"type", "ACTIVE_NOTES"}, {"notes", std::move(arr)}});
        }
    }

    {
        mpc3000::Engine::SequencerPlaybackEvent ev;
        int drained = 0;
        while (drained < 128 && eng.pollSequencerPlaybackEvent(ev)) {
            ++drained;
            queueMpcEvent(Json{{"type", "SEQUENCER_PLAYBACK"},
                               {"on", ev.on != 0},
                               {"pitch", static_cast<int>(ev.pitch)},
                               {"velocity", static_cast<int>(ev.velocity)},
                               {"isMelodic", ev.isMelodic != 0},
                               {"pad", static_cast<int>(ev.pad)},
                               {"sampleOffset", ev.sampleOffset},
                               {"absoluteSample", ev.absoluteSample},
                               {"beat", ev.beat},
                               {"patternId", std::string(ev.patternId)},
                               {"noteId", std::string(ev.noteId)}});
        }
    }

    const auto& mem = eng.memory();
    if (mem.liveBytes != uiLastMemLive_ || mem.slotsUsed != uiLastMemSlots_) {
        uiLastMemLive_ = mem.liveBytes;
        uiLastMemSlots_ = mem.slotsUsed;
        queueMpcEvent(Json{{"type", "MEMORY"},
                           {"memory", Json{{"liveBytes", mem.liveBytes},
                                           {"liveCap", mem.liveCap},
                                           {"slotsUsed", mem.slotsUsed},
                                           {"slotsCap", mem.slotsCap}}}});
    }

    {
        const auto meters = eng.getMixerMeters();
        auto meterJson = [](const mpc3000::MixerMeter& m) {
            return Json{{"peakL", std::clamp(m.peakL, 0.0f, 4.0f)},
                        {"peakR", std::clamp(m.peakR, 0.0f, 4.0f)},
                        {"rmsL", std::clamp(m.rmsL, 0.0f, 4.0f)},
                        {"rmsR", std::clamp(m.rmsR, 0.0f, 4.0f)},
                        {"correlation", std::clamp(m.correlation, -1.0f, 1.0f)}};
        };
        Json values = Json::object();
        const char* ids[] = {"ch-1", "ch-2", "ch-3", "ch-4", "ch-5", "ch-6", "ch-7", "ch-8", "bus-a", "bus-b"};
        for (int i = 0; i < 10; ++i) values[ids[i]] = meterJson(meters[static_cast<std::size_t>(i)]);
        values["master"] = meterJson(meters[10]);
        queueMpcEvent(Json{{"type", "MIXER_METERS"}, {"meters", std::move(values)}});
    }
}

// ---------------------------------------------------------------------------
// UI -> plugin messages
// ---------------------------------------------------------------------------
inline void Mpc3000Plugin::handleMpcUiMessage(std::string_view text) {
    const Json parsed = Json::parse(text.begin(), text.end(), nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return;
    const std::string type = jsonStr(parsed, "type");
    if (type.empty()) return;
    uiEngaged_ = true;

    if (type == "UI_READY" || type == "SNAPSHOT_REQUEST") {
        if (type == "UI_READY") {
            // Drop events queued while no editor was connected; the snapshot
            // below is authoritative for the new session.
            mpc3000::EngineEvent stale;
            while (engineHost_.pollEvent(stale)) {
            }
            uiLastPadKey_.fill(~0u);
            uiLastActiveNotes_.clear();
            uiLastMemLive_ = ~0ull;
            uiLastMemSlots_ = ~0u;
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "PARAM_SET") {
        postUiParam(jsonStr(parsed, "id"), jsonNum(parsed, "value", 0.0));
        return;
    }

    if (type == "PARAM_BATCH_SET") {
        const auto values = parsed.find("values");
        if (values == parsed.end() || !values->is_object()) return;
        const MessageGuard guard(engineGate_);
        auto& engine = engineHost_.engine();
        for (auto it = values->begin(); it != values->end(); ++it) {
            if (!it.value().is_number()) continue;
            const double value = it.value().get<double>();
            if (!std::isfinite(value)) continue;
            const double norm = std::clamp(value, 0.0, 1.0);
            applyUiParamLocked(engine, it.key(), norm);
            queueMpcEvent(Json{{"type", "PARAM_CHANGED"}, {"id", it.key()}, {"value", norm}, {"origin", "ui"}});
        }
        return;
    }

    if (type == "GESTURE_BEGIN" || type == "GESTURE_END") return;

    if (type == "PAD_TRIGGER") {
        const int pad = std::clamp(jsonInt(parsed, "pad", 0), 0, 127);
        const int velocity = std::clamp(jsonInt(parsed, "velocity", 100), 1, 127);
        mpc3000::EngineCommand cmd;
        cmd.type = mpc3000::CommandType::TriggerPad;
        cmd.pad = pad;
        cmd.velocity = velocity;
        engineHost_.post(cmd);
        return;
    }
    if (type == "PAD_RELEASE") {
        const int pad = std::clamp(jsonInt(parsed, "pad", 0), 0, 127);
        mpc3000::EngineCommand cmd;
        cmd.type = mpc3000::CommandType::ReleasePad;
        cmd.pad = pad;
        engineHost_.post(cmd);
        return;
    }

    if (type == "TRANSPORT") {
        const std::string command = jsonStr(parsed, "command");
        const double value = jsonNum(parsed, "value", 0.0);
        if (command == "record") {
            const MessageGuard guard(engineGate_);
            auto& transport = engineHost_.engine().transport();
            transport.recording = !transport.recording;
            return;
        }
        if (command == "tapTempo") {
            const double now = static_cast<double>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count()) / 1000.0;
            const double last = uiLastTapMs_;
            uiLastTapMs_ = now;
            const double interval = now - last;
            if (last > 0.0 && interval > 200.0 && interval < 2000.0) {
                const MessageGuard guard(engineGate_);
                engineHost_.engine().transport().tempo = std::clamp(60000.0 / interval, 40.0, 240.0);
            }
            return;
        }
        mpc3000::EngineCommand cmd;
        cmd.type = mpc3000::CommandType::Transport;
        if (command == "play") {
            cmd.flag = true;
            cmd.value = -1.0;
        } else if (command == "stop") {
            cmd.flag = false;
            cmd.value = -1.0;
        } else if (command == "rewind") {
            cmd.flag = false;
            cmd.value = 0.0;
        } else if (command == "locate") {
            bool wasPlaying = false;
            {
                const MessageGuard guard(engineGate_);
                wasPlaying = engineHost_.engine().transport().playing;
            }
            cmd.flag = wasPlaying;
            cmd.value = std::isfinite(value) ? value : 0.0;
        } else {
            return;
        }
        engineHost_.post(cmd);
        return;
    }

    if (type == "PROGRAM_MODE_SET") {
        {
            const MessageGuard guard(engineGate_);
            engineHost_.engine().project().programMode = jsonStr(parsed, "mode") == "sample" ? 1 : 0;
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "PERFORMANCE_SET") {
        {
            const MessageGuard guard(engineGate_);
            if (const auto pit = parsed.find("patch"); pit != parsed.end() && pit->is_object()) {
                auto& perf = engineHost_.engine().performance();
                const Json& patch = *pit;
                if (patch.contains("noteRepeatEnabled")) perf.noteRepeatEnabled = jsonBool(patch, "noteRepeatEnabled", perf.noteRepeatEnabled);
                if (patch.contains("noteRepeatLatch")) perf.noteRepeatLatch = jsonBool(patch, "noteRepeatLatch", perf.noteRepeatLatch);
                if (patch.contains("halfLevel")) perf.halfLevel = jsonBool(patch, "halfLevel", perf.halfLevel);
                if (patch.contains("fullLevel")) perf.fullLevel = jsonBool(patch, "fullLevel", perf.fullLevel);
                if (patch.contains("sixteenLevelsPad")) perf.sixteenLevelsPad = std::clamp(jsonInt(patch, "sixteenLevelsPad", perf.sixteenLevelsPad), 0, 127);
                if (patch.contains("noteRepeatRate")) {
                    const std::string r = jsonStr(patch, "noteRepeatRate", "1/16");
                    if (r == "1/4") perf.noteRepeatRate = mpc3000::NoteRepeatRate::N1_4;
                    else if (r == "1/8") perf.noteRepeatRate = mpc3000::NoteRepeatRate::N1_8;
                    else if (r == "1/16") perf.noteRepeatRate = mpc3000::NoteRepeatRate::N1_16;
                    else if (r == "1/32") perf.noteRepeatRate = mpc3000::NoteRepeatRate::N1_32;
                    else if (r == "1/8T") perf.noteRepeatRate = mpc3000::NoteRepeatRate::N1_8T;
                    else if (r == "1/16T") perf.noteRepeatRate = mpc3000::NoteRepeatRate::N1_16T;
                    else if (r == "1/32T") perf.noteRepeatRate = mpc3000::NoteRepeatRate::N1_32T;
                }
                if (patch.contains("sixteenLevelsMode")) {
                    const std::string m = jsonStr(patch, "sixteenLevelsMode", "off");
                    if (m == "off") perf.sixteenLevelsMode = mpc3000::SixteenLevelsMode::Off;
                    else if (m == "velocity") perf.sixteenLevelsMode = mpc3000::SixteenLevelsMode::Velocity;
                    else if (m == "tune") perf.sixteenLevelsMode = mpc3000::SixteenLevelsMode::Tune;
                    else if (m == "filter") perf.sixteenLevelsMode = mpc3000::SixteenLevelsMode::Filter;
                    else if (m == "decay") perf.sixteenLevelsMode = mpc3000::SixteenLevelsMode::Decay;
                }
                if (patch.contains("padMuteMode")) perf.padMuteMode = jsonBool(patch, "padMuteMode", perf.padMuteMode);
                if (const auto muted = patch.find("mutedPads"); muted != patch.end() && muted->is_array()) {
                    perf.mutedPads.fill(false);
                    for (const auto& v : *muted) {
                        if (!v.is_number()) continue;
                        const int p = static_cast<int>(v.get<double>());
                        if (p >= 0 && p < 128) perf.mutedPads[static_cast<std::size_t>(p)] = true;
                    }
                }
                if (!perf.noteRepeatEnabled) engineHost_.engine().clearNoteRepeatHeld();
            }
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "SEQUENCE_QUEUE") {
        {
            const MessageGuard guard(engineGate_);
            if (const auto pit = parsed.find("patternId"); pit != parsed.end() && pit->is_string()) {
                engineHost_.engine().transport().queuedPatternId = pit->get<std::string>();
            } else {
                engineHost_.engine().transport().queuedPatternId.clear();
            }
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "ERASE_EVENTS") {
        {
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            const std::string patternId = parsed.contains("patternId") && parsed.find("patternId")->is_string()
                ? jsonStr(parsed, "patternId")
                : engine.transport().activePatternId;
            const int pad = parsed.contains("pad") ? jsonInt(parsed, "pad", -1) : -1;
            const double fromBeat = jsonNum(parsed, "fromBeat", 0.0);
            const double toBeat = jsonNum(parsed, "toBeat", 1.0e9);
            auto& seq = engine.sequencer();
            for (auto& pat : seq.patterns) {
                if (pat.id != patternId) continue;
                pat.notes.erase(std::remove_if(pat.notes.begin(), pat.notes.end(), [&](const auto& n) {
                    const bool inRange = (n.startBeat + n.lengthBeat) > fromBeat && n.startBeat < toBeat;
                    if (!inRange) return false;
                    if (pad < 0) return true;
                    return n.pitch == (pad + 36) || n.pitch == pad;
                }), pat.notes.end());
            }
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "PAD_MUTE_TOGGLE") {
        const int pad = std::clamp(jsonInt(parsed, "pad", 0), 0, 127);
        {
            const MessageGuard guard(engineGate_);
            auto& perf = engineHost_.engine().performance();
            if (parsed.contains("muted") && parsed.find("muted")->is_boolean()) {
                perf.mutedPads[static_cast<std::size_t>(pad)] = jsonBool(parsed, "muted", false);
            } else {
                perf.mutedPads[static_cast<std::size_t>(pad)] = !perf.mutedPads[static_cast<std::size_t>(pad)];
            }
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "PAD_CLEAR") {
        const int pad = std::clamp(jsonInt(parsed, "pad", 0), 0, 127);
        {
            const MessageGuard guard(engineGate_);
            engineHost_.engine().clearPad(pad);
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "PAD_PROGRAM_SET") {
        const int pad = jsonInt(parsed, "pad", -1);
        const auto po = parsed.find("program");
        if (pad < 0 || pad >= 128 || po == parsed.end() || !po->is_object()) return;
        mpc3000::PadProgram program;
        mpcui::parsePadProgram(*po, program);
        const MessageGuard guard(engineGate_);
        engineHost_.engine().setPadProgram(pad, program);
        return;
    }

    if (type == "SLICE_DETECT") {
        const std::string sampleId = jsonStr(parsed, "sampleId");
        const std::string mode = jsonStr(parsed, "mode", "threshold");
        const double threshold = jsonNum(parsed, "threshold", 0.15);
        const double minTimeMs = jsonNum(parsed, "minTimeMs", 30.0);
        const int regions = jsonInt(parsed, "regions", 8);
        const double bars = jsonNum(parsed, "bars", 1.0);
        const double beats = jsonNum(parsed, "beats", 4.0);
        const double timeDiv = jsonNum(parsed, "timeDiv", 4.0);
        std::vector<mpc3000::Slice> slices;
        {
            const MessageGuard guard(engineGate_);
            slices = engineHost_.engine().detectSlices(mode, threshold, minTimeMs, regions, bars, beats, timeDiv);
        }
        Json arr = Json::array();
        for (const auto& slice : slices) arr.push_back(sliceJson(slice));
        queueMpcEvent(Json{{"type", "SLICE_CANDIDATES"},
                           {"sampleId", sampleId},
                           {"mode", mode},
                           {"slices", std::move(arr)}});
        emitMpcSnapshot();
        return;
    }

    if (type == "SLICE_EDIT") {
        std::vector<mpc3000::Slice> slices;
        if (const auto sit = parsed.find("slices"); sit != parsed.end() && sit->is_array()) {
            for (const auto& sv : *sit) {
                if (sv.is_object()) slices.push_back(mpcui::parseSlice(sv));
            }
        }
        {
            const MessageGuard guard(engineGate_);
            engineHost_.engine().setSlices(std::move(slices));
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "SLICE_COMMIT") {
        const std::string bank = jsonStr(parsed, "bank", "A");
        const int bankIndex = bank.empty() ? 0 : std::clamp(static_cast<int>(bank[0]) - 'A', 0, 7);
        const int startPad = std::clamp(jsonInt(parsed, "startPad", 0), 0, 15);
        const int rootSlice = jsonInt(parsed, "rootSlice", 0);
        const bool clearUnmapped = jsonBool(parsed, "clearUnmapped", false);
        int autoRoute = 0;
        if (parsed.contains("autoRoute")) {
            const std::string r = jsonStr(parsed, "autoRoute");
            if (r == "by-bank") autoRoute = 1;
            else if (r == "by-pad-group") autoRoute = 2;
            else if (r == "single") autoRoute = 3;
        }
        {
            const MessageGuard guard(engineGate_);
            engineHost_.engine().commitToPads(bankIndex, startPad, rootSlice, clearUnmapped, autoRoute);
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "SLICE_TRIGGER") {
        const int index = std::max(0, jsonInt(parsed, "index", 0));
        const MessageGuard guard(engineGate_);
        engineHost_.engine().triggerSlice(static_cast<std::uint32_t>(index), 1.0f);
        return;
    }

    if (type == "PREVIEW_RANGE") {
        const std::uint32_t start = static_cast<std::uint32_t>(std::max(0, jsonInt(parsed, "startFrame", 0)));
        const std::uint32_t end = static_cast<std::uint32_t>(std::max(0, jsonInt(parsed, "endFrame", 0)));
        const float velocity = std::clamp(static_cast<float>(jsonNum(parsed, "velocity", 100.0)) / 127.0f, 0.0f, 1.0f);
        const MessageGuard guard(engineGate_);
        engineHost_.engine().previewRange(start, end, velocity > 0.0f ? velocity : 1.0f);
        return;
    }
    if (type == "PREVIEW_STOP") {
        const MessageGuard guard(engineGate_);
        engineHost_.engine().stopPreview();
        return;
    }

    if (type == "SAMPLE_EDIT") {
        const std::string op = jsonStr(parsed, "op");
        const double a = jsonNum(parsed, "a", 0.0);
        const double b = jsonNum(parsed, "b", 0.0);
        const double c = jsonNum(parsed, "c", 0.0);
        std::string error;
        bool ok = false;
        {
            const MessageGuard guard(engineGate_);
            ok = engineHost_.engine().editSample(op, a, b, c, &error);
        }
        if (ok) emitMpcSnapshot();
        else queueMpcError("SAMPLE_EDIT_FAILED", error.empty() ? "sample edit failed" : error);
        return;
    }

    if (type == "FIND_ZERO_CROSSING") {
        const std::uint32_t frame = static_cast<std::uint32_t>(std::max(0, jsonInt(parsed, "frame", 0)));
        const std::uint32_t radius = static_cast<std::uint32_t>(std::clamp(jsonInt(parsed, "radius", 256), 1, 16384));
        const std::string target = jsonStr(parsed, "target");
        std::int64_t snapped = -1;
        {
            const MessageGuard guard(engineGate_);
            snapped = engineHost_.engine().findNearestZeroCrossing(frame, radius);
        }
        const std::uint32_t outFrame = snapped >= 0 ? static_cast<std::uint32_t>(snapped) : frame;
        queueMpcEvent(Json{{"type", "ZERO_CROSSING_RESULT"},
                           {"frame", frame},
                           {"snappedFrame", outFrame},
                           {"target", target}});
        return;
    }

    if (type == "SAMPLE_EDIT_UNDO" || type == "SAMPLE_EDIT_REDO") {
        const bool undo = type == "SAMPLE_EDIT_UNDO";
        std::string error;
        bool ok = false;
        {
            const MessageGuard guard(engineGate_);
            ok = undo ? engineHost_.engine().undoSampleEdit(&error)
                      : engineHost_.engine().redoSampleEdit(&error);
        }
        if (ok) emitMpcSnapshot();
        else queueMpcError(undo ? "SAMPLE_EDIT_UNDO" : "SAMPLE_EDIT_REDO",
                           error.empty() ? "edit history is empty" : error);
        return;
    }

    if (type == "PROJECT_SAVE") {
        std::string payload;
        {
            const MessageGuard guard(engineGate_);
            payload = engineHost_.engine().saveProjectSnapshot();
        }
        if (payload.empty()) queueMpcError("PROJECT_SAVE_FAILED", "could not build project snapshot");
        else queueMpcEvent(Json{{"type", "PROJECT_SNAPSHOT"}, {"payload", payload}});
        return;
    }

    if (type == "PROJECT_LOAD") {
        const std::string payload = jsonStr(parsed, "payload");
        if (payload.empty()) {
            queueMpcError("PROJECT_LOAD_FAILED", "missing payload");
            return;
        }
        if (payload.size() > 32u * 1024u * 1024u) {
            queueMpcError("PROJECT_LOAD_FAILED", "project payload too large");
            return;
        }
        std::string error;
        bool ok = false;
        {
            const MessageGuard guard(engineGate_);
            ok = engineHost_.engine().loadProjectSnapshot(payload, &error);
        }
        Json loaded{{"type", "PROJECT_LOADED"}, {"ok", ok}};
        if (!ok) loaded["message"] = error;
        queueMpcEvent(std::move(loaded));
        if (ok) emitMpcSnapshot();
        return;
    }

    if (type == "SAMPLE_IMPORT_PATH") {
        const std::string path = jsonStr(parsed, "path");
        std::error_code ec;
        if (path.empty() || !mpcui::isAllowedBridgePath(path) ||
            !std::filesystem::is_regular_file(path, ec)) {
            queueMpcError("SAMPLE_IMPORT_FAILED", "file does not exist or is not in an allowed location");
            return;
        }
        std::string error;
        bool ok = false;
        {
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            ok = engine.loadSample(path, &error);
            if (ok) engine.commitToPads(engine.project().bank, engine.project().startPad);
        }
        if (!ok) {
            queueMpcError("SAMPLE_IMPORT_FAILED", error.empty() ? "could not load audio file" : error);
        } else {
            emitMpcSnapshot();
        }
        return;
    }

    if (type == "SAMPLE_IMPORT_TO_PAD") {
        const std::string path = jsonStr(parsed, "path");
        const int pad = std::clamp(jsonInt(parsed, "pad", 0), 0, 127);
        const bool assign = !parsed.contains("assign") || jsonBool(parsed, "assign", true);
        std::error_code ec;
        if (path.empty() || !mpcui::isAllowedBridgePath(path) ||
            !std::filesystem::is_regular_file(path, ec)) {
            queueMpcError("SAMPLE_IMPORT_TO_PAD_FAILED", "file does not exist or is not in an allowed location");
            return;
        }
        std::string error;
        bool ok = false;
        {
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            ok = engine.loadSample(path, &error);
            if (ok && assign) {
                const int slot = engine.currentSlotIndex();
                if (slot < 0 || slot >= static_cast<int>(engine.slots().size())) {
                    ok = false;
                    error = "no sample slot available after load";
                } else {
                    const auto& slotInfo = engine.slots()[static_cast<std::size_t>(slot)];
                    if (slotInfo.slices.empty()) engine.addSlotSlice(slot, 0, slotInfo.info.frames);
                    if (!engine.assignPadSample(pad, slot, 0)) {
                        ok = false;
                        error = "could not assign sample to pad";
                    } else {
                        engine.selectSlot(slot);
                    }
                }
            }
        }
        if (!ok) {
            queueMpcError("SAMPLE_IMPORT_TO_PAD_FAILED", error.empty() ? "could not load audio file" : error);
        } else {
            emitMpcSnapshot();
        }
        return;
    }

    if (type == "SAMPLE_IMPORT") {
        const std::string path = mpcui::chooseOpenFile(
            L"Audio files (*.wav;*.snd;*.aif;*.aiff;*.flac)\0*.wav;*.snd;*.aif;*.aiff;*.flac\0All files (*.*)\0*.*\0",
            L"Import audio");
        if (path.empty()) return; // cancelled
        std::string error;
        bool ok = false;
        {
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            ok = engine.loadSample(path, &error);
            if (ok) engine.commitToPads(engine.project().bank, engine.project().startPad);
        }
        if (!ok) queueMpcError("SAMPLE_IMPORT_FAILED", error.empty() ? "could not load audio file" : error);
        else emitMpcSnapshot();
        return;
    }

    if (type == "MPC_IMPORT") {
        const std::string path = mpcui::chooseOpenFile(
            L"MPC content (*.wav;*.snd;*.pgm;*.xpm;*.xpj;*.aps;*.all;*.akp;*.zip)\0"
            L"*.wav;*.snd;*.pgm;*.xpm;*.xpj;*.aps;*.all;*.akp;*.zip\0All files (*.*)\0*.*\0",
            L"Import MPC project or component");
        if (path.empty()) return; // cancelled
        std::string error;
        bool ok = false;
        {
            const MessageGuard guard(engineGate_);
            ok = engineHost_.engine().importFile(path, &error);
        }
        queueMpcEvent(Json{{"type", "MPC_IMPORT_RESULT"},
                           {"ok", ok},
                           {"message", ok ? std::string("imported") : error},
                           {"programs", 0}, {"samples", 0}, {"pads", 0},
                           {"patterns", 0}, {"notes", 0},
                           {"warnings", Json::array()}});
        if (ok) emitMpcSnapshot();
        else queueMpcError("MPC_IMPORT_FAILED", error.empty() ? "could not import file" : error);
        return;
    }

    if (type == "BROWSER_MANIFEST_REQUEST") {
        const std::string path = jsonStr(parsed, "path");
        std::error_code ec;
        const std::filesystem::path file(path);
        if (path.empty() || !mpcui::isAllowedBridgePath(path) || file.extension() != ".json" ||
            !std::filesystem::is_regular_file(file, ec)) {
            queueMpcError("BROWSER_MANIFEST_NOT_FOUND", "Manifest not found or path not allowed.");
            return;
        }
        if (std::filesystem::file_size(file, ec) > 16u * 1024u * 1024u || ec) {
            queueMpcError("BROWSER_MANIFEST_NOT_FOUND", "Manifest file is too large.");
            return;
        }
        std::ifstream in(file, std::ios::binary);
        std::ostringstream buffer;
        buffer << in.rdbuf();
        const Json manifest = Json::parse(buffer.str(), nullptr, false);
        if (manifest.is_discarded()) {
            queueMpcError("BROWSER_MANIFEST_NOT_FOUND", "Manifest is not valid JSON.");
            return;
        }
        queueMpcEvent(Json{{"type", "BROWSER_MANIFEST"},
                           {"path", std::filesystem::weakly_canonical(file, ec).string()},
                           {"manifest", manifest}});
        return;
    }

    if (type == "SYSTEM_OPEN_PATH") {
        queueMpcError("SYSTEM_OPEN_PATH_FAILED", "Revealing files is not available in the OPK editor.");
        return;
    }

    if (type == "FX_CHAIN_SET") {
        std::vector<mpc3000::Engine::FxSlot> slots;
        if (const auto sit = parsed.find("slots"); sit != parsed.end() && sit->is_array()) {
            for (const auto& sv : *sit) {
                if (!sv.is_object()) continue;
                mpc3000::Engine::FxSlot slot;
                slot.type = jsonStr(sv, "type");
                slot.bypass = jsonBool(sv, "bypass", false);
                if (!slot.type.empty()) slots.push_back(std::move(slot));
            }
        }
        const std::string busName = jsonStr(parsed, "bus", "master");
        const int bus = busName == "auxA" ? 1 : busName == "auxB" ? 2 : 0;
        const MessageGuard guard(engineGate_);
        engineHost_.engine().setFxChainForBus(bus, slots);
        return;
    }

    if (type == "MIXER_SELECT_CHANNEL") {
        const int index = mpcui::mixerIndexForChannelId(jsonStr(parsed, "channelId"));
        {
            const MessageGuard guard(engineGate_);
            engineHost_.engine().mixer().selectedChannel = index;
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "MIXER_SET_CHANNEL") {
        const int index = mpcui::mixerIndexForChannelId(jsonStr(parsed, "channelId"));
        const auto pit = parsed.find("patch");
        if (pit != parsed.end() && pit->is_object()) {
            const Json& patch = *pit;
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            auto& mix = engine.mixer();
            auto& target = (index >= 0 && index < 8) ? mix.channels[static_cast<std::size_t>(index)]
                         : (index == 9) ? mix.buses[0]
                         : (index == 10) ? mix.buses[1]
                                         : mix.master;
            if (index >= 0 && index < 8 && patch.contains("inserts")) {
                if (const auto arr = patch.find("inserts"); arr != patch.end() && arr->is_array()) {
                    const int n = std::min(4, static_cast<int>(arr->size()));
                    for (int i = 0; i < n; ++i) {
                        const auto& io = (*arr)[static_cast<std::size_t>(i)];
                        if (!io.is_object()) continue;
                        auto& slot = target.inserts[static_cast<std::size_t>(i)];
                        if (io.contains("id")) slot.id = jsonStr(io, "id");
                        if (io.contains("name")) slot.name = jsonStr(io, "name");
                        if (io.contains("type")) {
                            slot.type = jsonStr(io, "type");
                            for (char& ch : slot.type) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        }
                        if (io.contains("enabled")) slot.enabled = jsonBool(io, "enabled", slot.enabled);
                    }
                }
            }
            const double gain = patch.contains("gainDb") ? jsonNum(patch, "gainDb", target.gainDb) : target.gainDb;
            const double pan = patch.contains("pan") ? jsonNum(patch, "pan", target.pan * 100.0) / 100.0 : target.pan;
            const bool mute = patch.contains("mute") ? jsonBool(patch, "mute", target.mute) : target.mute;
            const bool solo = patch.contains("solo") ? jsonBool(patch, "solo", target.solo) : target.solo;
            const std::string name = patch.contains("name") ? jsonStr(patch, "name") : std::string();
            const std::string color = patch.contains("color") ? jsonStr(patch, "color") : std::string();
            const std::string source = patch.contains("source") ? jsonStr(patch, "source") : std::string();
            const int sendDest = patch.contains("sendDest") ? jsonInt(patch, "sendDest", target.sendDest) : target.sendDest;
            const int sendLevel = patch.contains("sendLevel") ? jsonInt(patch, "sendLevel", target.sendLevel) : target.sendLevel;
            const float sendA = patch.contains("sendA") ? static_cast<float>(jsonNum(patch, "sendA", target.sendA)) : target.sendA;
            const float sendB = patch.contains("sendB") ? static_cast<float>(jsonNum(patch, "sendB", target.sendB)) : target.sendB;
            const bool hasIns = patch.contains("insertBypass");
            const bool ins = hasIns ? jsonBool(patch, "insertBypass", target.insertBypass) : target.insertBypass;
            const bool hasEq = patch.contains("eqBypass");
            const bool eq = hasEq ? jsonBool(patch, "eqBypass", target.eqBypass) : target.eqBypass;
            engine.setMixerChannel(index, gain, pan, mute, solo, name, color, source, sendDest, sendLevel,
                                   sendA, sendB, hasIns, ins, hasEq, eq);
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "SEQUENCER_SET_PLAY_MODE") {
        mpc3000::EngineCommand cmd;
        cmd.type = mpc3000::CommandType::SetPlayMode;
        cmd.flag = jsonStr(parsed, "playMode") == "song";
        engineHost_.post(cmd);
        return;
    }

    if (type == "SEQUENCER_SET_LOOP" || type == "SEQUENCER_UPSERT_CLIP" ||
        type == "SEQUENCER_DELETE_CLIP" || type == "SEQUENCER_UPSERT_SECTION" ||
        type == "SEQUENCER_DELETE_SECTION" || type == "SEQUENCER_SAVE_ARRANGEMENT" ||
        type == "SEQUENCER_RECALL_ARRANGEMENT" || type == "SEQUENCER_DELETE_ARRANGEMENT") {
        {
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            if (type == "SEQUENCER_SET_LOOP") {
                engine.setLoop(jsonBool(parsed, "enabled", false),
                               jsonNum(parsed, "startBeat", 0.0), jsonNum(parsed, "endBeat", 16.0));
            } else if (type == "SEQUENCER_UPSERT_CLIP") {
                const auto cit = parsed.find("clip");
                if (cit != parsed.end() && cit->is_object()) {
                    engine.upsertClip(mpcui::parseClip(*cit));
                }
            } else if (type == "SEQUENCER_DELETE_CLIP") {
                engine.deleteClip(jsonStr(parsed, "clipId"));
            } else if (type == "SEQUENCER_UPSERT_SECTION") {
                const auto sit = parsed.find("section");
                if (sit != parsed.end() && sit->is_object()) {
                    mpc3000::SectionMarker s;
                    s.id = jsonStr(*sit, "id");
                    s.name = jsonStr(*sit, "name", s.id.c_str());
                    if (s.name.empty()) s.name = s.id;
                    s.startBeat = jsonNum(*sit, "startBeat", 0.0);
                    s.lengthBeats = jsonNum(*sit, "lengthBeats", 4.0);
                    s.color = jsonStr(*sit, "color");
                    engine.upsertSection(s);
                }
            } else if (type == "SEQUENCER_DELETE_SECTION") {
                engine.deleteSection(jsonStr(parsed, "sectionId"));
            } else if (type == "SEQUENCER_SAVE_ARRANGEMENT") {
                const auto ait = parsed.find("arrangement");
                if (ait != parsed.end() && ait->is_object()) {
                    mpc3000::SavedArrangement a;
                    a.id = jsonStr(*ait, "id");
                    a.name = jsonStr(*ait, "name", a.id.c_str());
                    if (a.name.empty()) a.name = a.id;
                    if (const auto clips = ait->find("clips"); clips != ait->end() && clips->is_array()) {
                        for (const auto& cv : *clips) {
                            if (!cv.is_object()) continue;
                            auto clip = mpcui::parseClip(cv);
                            if (!clip.id.empty()) a.clips.push_back(std::move(clip));
                        }
                    }
                    engine.saveArrangement(a);
                }
            } else if (type == "SEQUENCER_RECALL_ARRANGEMENT") {
                engine.recallArrangement(jsonStr(parsed, "arrangementId"));
            } else if (type == "SEQUENCER_DELETE_ARRANGEMENT") {
                engine.deleteArrangement(jsonStr(parsed, "arrangementId"));
            }
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "SEQUENCER_SELECT_PATTERN") {
        {
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            auto seq = engine.sequencer();
            seq.selectedPatternId = jsonStr(parsed, "patternId");
            seq.activePatternId = seq.selectedPatternId;
            engine.transport().activePatternId = seq.selectedPatternId;
            engine.setSequencerState(std::move(seq));
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "SEQUENCER_UPSERT_PATTERN") {
        const auto pit = parsed.find("pattern");
        if (pit != parsed.end() && pit->is_object()) {
            mpc3000::Pattern pattern = mpcui::parsePattern(*pit);
            if (!pattern.id.empty()) {
                {
                    const MessageGuard guard(engineGate_);
                    auto& engine = engineHost_.engine();
                    auto seq = engine.sequencer();
                    bool found = false;
                    for (auto& existing : seq.patterns) {
                        if (existing.id == pattern.id) {
                            existing = pattern;
                            found = true;
                            break;
                        }
                    }
                    if (!found) seq.patterns.push_back(pattern);
                    seq.selectedPatternId = pattern.id;
                    engine.setSequencerState(std::move(seq));
                }
                emitMpcSnapshot();
            }
        }
        return;
    }

    if (type == "SEQUENCER_SET_NOTES") {
        const std::string patternId = jsonStr(parsed, "patternId");
        std::vector<mpc3000::NoteEvent> notes;
        if (const auto nit = parsed.find("notes"); nit != parsed.end() && nit->is_array()) {
            for (const auto& nv : *nit) {
                if (nv.is_object()) notes.push_back(mpcui::parseNote(nv));
            }
        }
        {
            const MessageGuard guard(engineGate_);
            engineHost_.engine().setSequencerNotes(patternId, notes);
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "SEQUENCER_QUANTIZE") {
        const std::string patternId = jsonStr(parsed, "patternId");
        const double grid = std::max(1.0e-6, jsonNum(parsed, "gridBeats", 0.25));
        const double strength = std::clamp(jsonNum(parsed, "strength", 1.0), 0.0, 1.0);
        {
            const MessageGuard guard(engineGate_);
            engineHost_.engine().quantizePattern(patternId, grid, strength);
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "SEQUENCER_HUMANIZE") {
        const std::string patternId = jsonStr(parsed, "patternId");
        const double timing = std::clamp(jsonNum(parsed, "timingBeats", 0.0), 0.0, 4.0);
        const double velocity = std::clamp(jsonNum(parsed, "velocityAmount", 0.0), 0.0, 1.0);
        const std::uint32_t seed = parsed.contains("seed")
            ? static_cast<std::uint32_t>(jsonInt(parsed, "seed", 0))
            : 0x9E3779B9u;
        {
            const MessageGuard guard(engineGate_);
            engineHost_.engine().humanizePattern(patternId, timing, velocity, seed);
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "SEQUENCER_SET_TRACKS") {
        {
            const MessageGuard guard(engineGate_);
            auto& tracks = engineHost_.engine().sequencer().tracks;
            tracks.clear();
            if (const auto tit = parsed.find("tracks"); tit != parsed.end() && tit->is_array()) {
                for (const auto& tv : *tit) {
                    if (!tv.is_object()) continue;
                    mpc3000::Track track;
                    track.id = jsonStr(tv, "id");
                    if (track.id.empty()) continue;
                    track.name = jsonStr(tv, "name");
                    track.color = jsonStr(tv, "color");
                    track.mixerChannel = jsonInt(tv, "mixerChannel", -1);
                    track.mute = jsonBool(tv, "mute", false);
                    track.solo = jsonBool(tv, "solo", false);
                    tracks.push_back(std::move(track));
                }
            }
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "CHORD_PROGRESSION_APPLY") {
        mpc3000::ProgressionOptions po;
        po.keyRootPc = parsed.contains("keyRootPc") ? jsonInt(parsed, "keyRootPc", 0)
                                                    : jsonInt(parsed, "scaleRoot", 0);
        po.mode = parsed.contains("mode") ? jsonStr(parsed, "mode", "major")
                                          : jsonStr(parsed, "scaleMode", "major");
        po.lengthBeats = parsed.contains("lengthBeats") ? jsonInt(parsed, "lengthBeats", 16)
                                                        : jsonInt(parsed, "progressionLengthBeats", 16);
        po.styleArchetype = parsed.contains("styleArchetype") ? jsonStr(parsed, "styleArchetype", "classic-functional")
                                                               : jsonStr(parsed, "styleId", "classic-functional");
        po.seed = jsonInt(parsed, "seed", 0);
        po.chordLengthBeats = jsonInt(parsed, "chordLengthBeats", 4);
        po.cadence = true;
        mpc3000::VoicingOptions vo;
        vo.role = jsonStr(parsed, "role", "melody");
        vo.registerMin = jsonInt(parsed, "registerMin", 48);
        vo.registerMax = jsonInt(parsed, "registerMax", 84);
        vo.velocity = jsonInt(parsed, "velocity", 96);
        vo.seed = po.seed;
        vo.noteLengthBeats = static_cast<double>(jsonInt(parsed, "noteLengthBeats", 1));
        const std::string genId = parsed.contains("generatedPatternId")
            ? jsonStr(parsed, "generatedPatternId", "chord")
            : jsonStr(parsed, "patternId", "chord");
        {
            const MessageGuard guard(engineGate_);
            auto prog = mpc3000::generateProgressionForKey(po.keyRootPc, po.mode, po);
            engineHost_.engine().applyChordProgression(prog, vo, genId);
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "SESSION_PLAYER_APPLY") {
        mpc3000::SessionPlayerRequest req;
        req.generatedPatternId = parsed.contains("generatedPatternId")
            ? jsonStr(parsed, "generatedPatternId", "session-player")
            : jsonStr(parsed, "patternId", "session-player");
        req.channelId = jsonStr(parsed, "channelId", "generated.session");
        req.seed = jsonInt(parsed, "seed", 0);
        req.role = jsonStr(parsed, "role", "");
        req.registerMin = jsonInt(parsed, "registerMin", 48);
        req.registerMax = jsonInt(parsed, "registerMax", 84);
        req.velocity = jsonInt(parsed, "velocity", 96);
        req.progressionLengthBeats = parsed.contains("progressionLengthBeats")
            ? jsonInt(parsed, "progressionLengthBeats", 0)
            : jsonInt(parsed, "lengthBeats", 0);
        const std::string styleId = parsed.contains("styleId")
            ? jsonStr(parsed, "styleId", "classic-melody")
            : jsonStr(parsed, "styleArchetype", "classic-melody");
        const auto styles = mpc3000::classicPlayStyles();
        for (const auto& s : styles) {
            if (s.id == styleId || s.styleArchetype == styleId) {
                req.style = s;
                break;
            }
        }
        if (req.style.id.empty() && !styles.empty()) req.style = styles.front();
        req.style.id = styleId;
        const std::string sourcePatternId = parsed.contains("sourcePatternId")
            ? jsonStr(parsed, "sourcePatternId", "")
            : jsonStr(parsed, "sourceId", "");
        mpc3000::SessionPlayerResult result;
        {
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            const auto& seq = engine.sequencer();
            const std::string sid = !sourcePatternId.empty()
                ? sourcePatternId
                : (!seq.selectedPatternId.empty() ? seq.selectedPatternId : seq.activePatternId);
            if (!sid.empty()) {
                for (const auto& pat : seq.patterns) {
                    if (pat.id == sid) {
                        req.source = pat;
                        break;
                    }
                }
            }
            result = engine.applySessionPlayer(req);
        }
        Json scores = Json::array();
        for (const auto& s : result.agentScores) {
            scores.push_back(Json{{"agent", s.agent}, {"score", s.score}, {"rationale", s.rationale}});
        }
        Json takes = Json::array();
        for (const auto& t : result.takes) {
            takes.push_back(Json{{"variation", t.variation},
                                 {"motifId", t.motifId},
                                 {"theoryScore", t.theoryScore},
                                 {"producerScore", t.producerScore},
                                 {"totalScore", t.totalScore},
                                 {"rationale", t.rationale}});
        }
        queueMpcEvent(Json{{"type", "SESSION_PLAYER_RESULT"},
                           {"patternId", result.generated.id},
                           {"seed", result.seed},
                           {"styleArchetype", result.styleArchetype},
                           {"motifId", result.motifId},
                           {"pushPullBeats", result.pushPullBeats},
                           {"chosenTake", result.chosenTake},
                           {"agentScores", std::move(scores)},
                           {"takes", std::move(takes)}});
        emitMpcSnapshot();
        return;
    }

    if (type == "NOTATION_ANALYZE") {
        const std::string patternId = jsonStr(parsed, "patternId");
        std::string reportJson;
        {
            const MessageGuard guard(engineGate_);
            const auto r = patternId.empty() ? engineHost_.engine().analyzeCurrentNotation()
                                             : engineHost_.engine().analyzeCurrentNotation(patternId);
            reportJson = mpc3000::notationReportToJson(r);
        }
        Json report = Json::parse(reportJson, nullptr, false);
        if (report.is_discarded()) report = nullptr;
        queueMpcEvent(Json{{"type", "NOTATION_ANALYSIS"},
                           {"patternId", patternId},
                           {"report", std::move(report)}});
        return;
    }

    if (type == "GENERATED_TAKE_PROMOTE") {
        const std::string takeId = jsonStr(parsed, "takePatternId");
        const std::string targetId = jsonStr(parsed, "targetPatternId");
        if (!takeId.empty() && !targetId.empty()) {
            const MessageGuard guard(engineGate_);
            engineHost_.engine().promoteGeneratedTake(takeId, targetId);
        }
        emitMpcSnapshot();
        return;
    }

    if (type == "SYNTH_PARAM_SET" || type == "SYNTH_PARAM_SET_MANY") {
        const std::string synthId = jsonStr(parsed, "synthId", "chipstring");
        Json synthState;
        {
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            if (synthId.empty() || synthId == "chipstring") {
                if (auto* cs = engine.chipStringSynth()) {
                    if (type == "SYNTH_PARAM_SET") {
                        const int idx = cs::findParam(jsonStr(parsed, "paramId"));
                        if (idx >= 0) cs->setParam(idx, static_cast<float>(jsonNum(parsed, "value", 0.0)));
                    } else if (const auto pmit = parsed.find("params"); pmit != parsed.end() && pmit->is_object()) {
                        for (auto it = pmit->begin(); it != pmit->end(); ++it) {
                            if (!it.value().is_number()) continue;
                            const int idx = cs::findParam(it.key());
                            if (idx >= 0) cs->setParam(idx, static_cast<float>(it.value().get<double>()));
                        }
                    }
                }
            }
            synthState = buildSynthsState(engine);
        }
        queueMpcEvent(Json{{"type", "SYNTH_STATE"}, {"synths", std::move(synthState)}});
        return;
    }

    if (type == "SYNTH_PRESET_ACTION") {
        const std::string synthId = jsonStr(parsed, "synthId", "chipstring");
        const std::string action = jsonStr(parsed, "action");
        const std::string presetId = jsonStr(parsed, "presetId");
        const std::string name = jsonStr(parsed, "name");
        Json synthState;
        {
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            if (synthId.empty() || synthId == "chipstring") {
                auto* cs = engine.chipStringSynth();
                auto& userPresets = engine.chipStringUserPresets();
                if (cs != nullptr) {
                    if (action == "reset") {
                        cs->resetPatch();
                    } else if (action == "randomize") {
                        cs->randomize(cs::Synth::RandomizeOptions{});
                    } else if (action == "load") {
                        if (presetId.rfind("u:", 0) == 0) {
                            const std::string uid = presetId.substr(2);
                            for (const auto& up : userPresets) {
                                if (up.id == uid) {
                                    std::string err;
                                    cs->fromText(up.patchText, &err);
                                    break;
                                }
                            }
                        } else {
                            cs->loadPreset(std::atoi(presetId.c_str()));
                        }
                    } else if (action == "save") {
                        const std::string patchText = cs->toText();
                        const std::string uid = presetId.rfind("u:", 0) == 0
                            ? presetId.substr(2)
                            : std::to_string(static_cast<unsigned long long>(
                                  std::chrono::steady_clock::now().time_since_epoch().count()));
                        const std::string pname = !name.empty()
                            ? name
                            : (cs->patchName().empty() ? std::string("User Preset") : cs->patchName());
                        bool found = false;
                        for (auto& up : userPresets) {
                            if (up.id == uid) {
                                up.name = pname;
                                up.patchText = patchText;
                                found = true;
                                break;
                            }
                        }
                        if (!found) userPresets.push_back({uid, pname, patchText});
                    } else if (action == "delete") {
                        if (presetId.rfind("u:", 0) == 0) {
                            const std::string uid = presetId.substr(2);
                            userPresets.erase(std::remove_if(userPresets.begin(), userPresets.end(),
                                [&](const auto& up) { return up.id == uid; }), userPresets.end());
                        }
                    } else if (action == "rename") {
                        if (presetId.rfind("u:", 0) == 0 && !name.empty()) {
                            const std::string uid = presetId.substr(2);
                            for (auto& up : userPresets) {
                                if (up.id == uid) {
                                    up.name = name;
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            synthState = buildSynthsState(engine);
        }
        queueMpcEvent(Json{{"type", "SYNTH_STATE"}, {"synths", std::move(synthState)}});
        return;
    }

    if (type == "SYNTH_NOTE") {
        const int note = std::clamp(jsonInt(parsed, "note", 60), 0, 127);
        const int velocity = std::clamp(jsonInt(parsed, "velocity", 100), 1, 127);
        const bool on = jsonBool(parsed, "on", true);
        std::string channelId = "chipstring";
        if (const auto cid = parsed.find("channelId"); cid != parsed.end() && cid->is_string()) {
            channelId = cid->get<std::string>();
        }
        const MessageGuard guard(engineGate_);
        if (on) engineHost_.engine().noteOnMelodic(note, velocity, channelId);
        else engineHost_.engine().noteOffMelodic(note, channelId);
        return;
    }

    if (type == "SYNTH_SET_CHANNEL") {
        const int channel = std::clamp(jsonInt(parsed, "channel", 0), 0, 7);
        const MessageGuard guard(engineGate_);
        engineHost_.engine().setMelodicMixerChannel(channel);
        return;
    }

    if (type == "SYNTH_PANIC") {
        engineHost_.engine().requestPanic();
        return;
    }

    if (type == "SYNTH_SELECT") {
        const std::string synthId = jsonStr(parsed, "synthId", "chipstring");
        Json synthState;
        {
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            engine.setActiveSynth(synthId.empty() || synthId == "chipstring" ? std::string("chipstring") : synthId);
            synthState = buildSynthsState(engine);
        }
        queueMpcEvent(Json{{"type", "SYNTH_STATE"}, {"synths", std::move(synthState)}});
        return;
    }

    if (type == "SYNTH_SCAN") {
        Json synthState;
        {
            const MessageGuard guard(engineGate_);
            synthState = buildSynthsState(engineHost_.engine());
        }
        queueMpcEvent(Json{{"type", "SYNTH_STATE"}, {"synths", std::move(synthState)}});
        return;
    }

    if (type == "PEAKS_REQUEST") {
        const std::string sampleId = jsonStr(parsed, "sampleId");
        const int level = std::clamp(jsonInt(parsed, "level", 0), 0, 16);
        const std::uint32_t buckets = static_cast<std::uint32_t>(
            std::clamp(jsonInt(parsed, "buckets", 8192), 16, 65536));
        std::vector<std::uint8_t> payload;
        {
            const MessageGuard guard(engineGate_);
            auto& engine = engineHost_.engine();
            int slotIndex = -1;
            const auto& slots = engine.slots();
            for (std::size_t i = 0; i < slots.size(); ++i) {
                if (slots[i].info.id == sampleId || slots[i].info.name == sampleId) {
                    slotIndex = static_cast<int>(i);
                    break;
                }
            }
            if (slotIndex >= 0) {
                mpc3000::DecodedAudio audio;
                if (engine.exportSampleDecoded(slotIndex, audio)) {
                    payload = mpc3000::buildPeakPayload(audio, level, buckets);
                }
            }
        }
        queueMpcEvent(Json{{"type", "PEAKS_DATA"},
                           {"sampleId", sampleId},
                           {"level", level},
                           {"data", mpcui::base64Encode(payload)}});
        return;
    }

    if (type == "VST3_SCAN" || type == "VST3_SCAN_CANCEL") {
        queueMpcEvent(Json{{"type", "PLUGIN_HOST_STATE"}, {"state", pluginHostJson()}});
        return;
    }
    if (type == "VST3_GET_PARAMS") {
        queueMpcEvent(Json{{"type", "VST3_PARAMS"},
                           {"instanceId", jsonStr(parsed, "instanceId")},
                           {"params", Json::array()}});
        return;
    }
    if (type == "VST3_LOAD" || type == "VST3_EDITOR") {
        queueMpcError("VST3_UNAVAILABLE", "Third-party VST3 hosting UI is not available in the OPK editor.");
        return;
    }
    if (type.rfind("MIDI_", 0) == 0) {
        queueMpcEvent(Json{{"type", "MIDI_MAPPING_STATE"}, {"state", midiStateJson()}});
        if (type == "MIDI_AUTO_MAP") {
            queueMpcEvent(Json{{"type", "MIDI_AUTO_MAP_RESULT"},
                               {"target", jsonStr(parsed, "target")},
                               {"added", 0}, {"template", 0}, {"conflicts", 0}, {"replaced", false}});
        }
        return;
    }
    if (type.rfind("MPC_EXPORT_", 0) == 0) {
        queueMpcEvent(Json{{"type", "MPC_EXPORT_RESULT"},
                           {"ok", false},
                           {"message", "MPC export is not available in the OPK port."},
                           {"path", ""}, {"samples", 0}, {"pads", 0}, {"patterns", 0}});
        return;
    }
    if (type.rfind("SAMPLE_FX_", 0) == 0) {
        queueMpcError("SAMPLE_FX_UNAVAILABLE", "External sample FX are not available in the OPK port.");
        return;
    }
    // Unknown / not-applicable messages (e.g. MACHINE_INPUT) are dropped
    // silently, matching the original editor's inert lab controls.
}

} // namespace opk::plugins
