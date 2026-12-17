#include "mpc3000/protocol_bridge.h"
#include "mpc3000/json_value.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>

namespace mpc3000 {
namespace {

struct JsonCursor {
  const std::string& s;
  size_t i = 0;
  JsonCursor(const std::string& str, size_t start = 0) : s(str), i(start) {}
};

void skipWs(JsonCursor& c) {
  while (c.i < c.s.size() && std::isspace(static_cast<unsigned char>(c.s[c.i]))) ++c.i;
}

bool consume(JsonCursor& c, char ch) {
  skipWs(c);
  if (c.i < c.s.size() && c.s[c.i] == ch) {
    ++c.i;
    return true;
  }
  return false;
}

bool parseString(JsonCursor& c, std::string& out) {
  skipWs(c);
  if (c.i >= c.s.size() || c.s[c.i] != '"') return false;
  ++c.i;
  out.clear();
  while (c.i < c.s.size()) {
    char ch = c.s[c.i++];
    if (ch == '"') return true;
    if (ch == '\\' && c.i < c.s.size()) {
      char esc = c.s[c.i++];
      switch (esc) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          // Minimal \uXXXX handling: skip and emit '?' for non-ascii.
          unsigned code = 0;
          for (int k = 0; k < 4 && c.i < c.s.size(); ++k, ++c.i) {
            char h = c.s[c.i];
            code <<= 4;
            if (h >= '0' && h <= '9') code |= (h - '0');
            else if (h >= 'a' && h <= 'f') code |= (h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') code |= (h - 'A' + 10);
          }
          if (code < 0x80) out.push_back(char(code));
          else out.push_back('?');
          break;
        }
        default: out.push_back(esc); break;
      }
    } else {
      out.push_back(ch);
    }
  }
  return false;
}

bool parseBool(JsonCursor& c, bool& out) {
  skipWs(c);
  if (c.s.compare(c.i, 4, "true") == 0) { c.i += 4; out = true; return true; }
  if (c.s.compare(c.i, 5, "false") == 0) { c.i += 5; out = false; return true; }
  return false;
}

bool parseNull(JsonCursor& c) {
  skipWs(c);
  if (c.s.compare(c.i, 4, "null") == 0) { c.i += 4; return true; }
  return false;
}

bool parseNumber(JsonCursor& c, double& out) {
  skipWs(c);
  size_t start = c.i;
  if (c.i < c.s.size() && (c.s[c.i] == '-' || c.s[c.i] == '+')) ++c.i;
  bool any = false;
  while (c.i < c.s.size() && std::isdigit(static_cast<unsigned char>(c.s[c.i]))) { ++c.i; any = true; }
  if (c.i < c.s.size() && c.s[c.i] == '.') { ++c.i; while (c.i < c.s.size() && std::isdigit(static_cast<unsigned char>(c.s[c.i]))) { ++c.i; any = true; } }
  if (c.i < c.s.size() && (c.s[c.i] == 'e' || c.s[c.i] == 'E')) {
    ++c.i;
    if (c.i < c.s.size() && (c.s[c.i] == '+' || c.s[c.i] == '-')) ++c.i;
    while (c.i < c.s.size() && std::isdigit(static_cast<unsigned char>(c.s[c.i]))) { ++c.i; any = true; }
  }
  if (!any) { c.i = start; return false; }
  out = std::strtod(c.s.c_str() + start, nullptr);
  return true;
}

bool skipValue(JsonCursor& c);

bool skipObject(JsonCursor& c) {
  if (!consume(c, '{')) return false;
  skipWs(c);
  if (consume(c, '}')) return true;
  while (c.i < c.s.size()) {
    std::string k;
    if (!parseString(c, k)) return false;
    if (!consume(c, ':')) return false;
    if (!skipValue(c)) return false;
    skipWs(c);
    if (consume(c, '}')) return true;
    if (!consume(c, ',')) return false;
  }
  return false;
}

bool skipArray(JsonCursor& c) {
  if (!consume(c, '[')) return false;
  skipWs(c);
  if (consume(c, ']')) return true;
  while (c.i < c.s.size()) {
    if (!skipValue(c)) return false;
    skipWs(c);
    if (consume(c, ']')) return true;
    if (!consume(c, ',')) return false;
  }
  return false;
}

bool skipValue(JsonCursor& c) {
  skipWs(c);
  if (c.i >= c.s.size()) return false;
  const char ch = c.s[c.i];
  if (ch == '"') { std::string tmp; return parseString(c, tmp); }
  if (ch == '{') return skipObject(c);
  if (ch == '[') return skipArray(c);
  if (ch == 't' || ch == 'f') { bool b; return parseBool(c, b); }
  if (ch == 'n') return parseNull(c);
  double n;
  return parseNumber(c, n);
}

bool checkedInt(double d, int& out) {
  if (!std::isfinite(d)) return false;
  constexpr double kIntMin = -2147483648.0;      // exactly representable
  constexpr double kIntMaxExclusive = 2147483648.0; // one past int max
  if (d < kIntMin || d >= kIntMaxExclusive) return false;
  if (std::trunc(d) != d) return false; // integer protocol fields reject fractions
  out = int(d);
  return true;
}

// Parse complete documents and read only root-object fields. Raw substring
// searches would let nested keys shadow real fields and would accept malformed
// JSON; the protocol contract says invalid messages are ignored.
bool findRootField(const std::string& s, const char* key, json::Value& out) {
  json::Value root;
  if (!json::parse(s, root)) return false;
  const auto* obj = root.asObject();
  if (!obj) return false;
  const auto it = obj->find(key);
  if (it == obj->end()) return false;
  out = it->second;
  return true;
}

std::optional<std::string> findString(const std::string& s, const char* key) {
  json::Value value;
  if (!findRootField(s, key, value) || !value.isString()) return std::nullopt;
  return *value.asString();
}

std::optional<double> findNumber(const std::string& s, const char* key) {
  json::Value value;
  if (!findRootField(s, key, value) || !value.isNumber()) return std::nullopt;
  const double n = *value.asNumber();
  return n; // json::Parser rejects non-finite numbers; conversions check range later.
}

std::optional<int> findInt(const std::string& s, const char* key) {
  const auto value = findNumber(s, key);
  int out = 0;
  if (!value || !checkedInt(*value, out)) return std::nullopt;
  return out;
}

std::optional<bool> findBool(const std::string& s, const char* key) {
  json::Value value;
  if (!findRootField(s, key, value) || !value.isBool()) return std::nullopt;
  return *value.asBool();
}

std::string findObjectArrayBody(const std::string& s, const char* key) {
  const std::string needle = std::string("\"") + key + "\"";
  size_t pos = s.find(needle);
  while (pos != std::string::npos) {
    JsonCursor c{s, pos + needle.size()};
    if (consume(c, ':') && consume(c, '[')) {
      size_t start = c.i;
      int depth = 1;
      bool inStr = false;
      bool esc = false;
      while (c.i < c.s.size() && depth > 0) {
        char ch = c.s[c.i++];
        if (inStr) {
          if (esc) esc = false;
          else if (ch == '\\') esc = true;
          else if (ch == '"') inStr = false;
        } else {
          if (ch == '"') inStr = true;
          else if (ch == '[') ++depth;
          else if (ch == ']') --depth;
        }
      }
      if (depth == 0) return s.substr(start, c.i - 1 - start);
    }
    pos = s.find(needle, pos + needle.size());
  }
  return {};
}

std::vector<std::string> splitTopLevelObjects(const std::string& arrayBody) {
  std::vector<std::string> out;
  JsonCursor c{arrayBody, 0};
  while (c.i < c.s.size()) {
    skipWs(c);
    if (c.i >= c.s.size()) break;
    if (c.s[c.i] != '{') { ++c.i; continue; }
    size_t start = c.i;
    int depth = 0;
    bool inStr = false;
    bool esc = false;
    while (c.i < c.s.size()) {
      char ch = c.s[c.i++];
      if (inStr) {
        if (esc) esc = false;
        else if (ch == '\\') esc = true;
        else if (ch == '"') inStr = false;
      } else {
        if (ch == '"') inStr = true;
        else if (ch == '{') ++depth;
        else if (ch == '}') { --depth; if (depth == 0) break; }
      }
    }
    out.push_back(arrayBody.substr(start, c.i - start));
  }
  return out;
}

std::string jsonNumber(double value) {
  // JSON has no NaN/Inf. Reject is not available in this string-returning API;
  // use an explicit documented finite fallback rather than emit invalid JSON.
  if (!std::isfinite(value)) value = 0.0;
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.17g", value);
  return buf;
}

std::string jsonEscape(const std::string& in) {
  std::string out;
  out.reserve(in.size() + 8);
  for (char ch : in) {
    switch (ch) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(ch) < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", ch & 0xff);
          out += buf;
        } else out.push_back(ch);
    }
  }
  return out;
}

std::string jsonQuoted(const std::string& value) { return std::string("\"") + jsonEscape(value) + "\""; }

} // namespace

std::vector<EngineCommand> ProtocolBridge::parseUiMessage(const std::string& json) const {
  std::vector<EngineCommand> out;
  const auto type = findString(json, "type");
  if (!type) return out;

  if (*type == "PARAM_SET") {
    const auto id = findString(json, "id");
    const auto value = findNumber(json, "value");
    if (id && value) {
      EngineCommand cmd;
      cmd.type = CommandType::SetParam;
      setParamId(cmd, id->c_str());
      cmd.value = *value;
      out.push_back(cmd);
    }
  } else if (*type == "PAD_TRIGGER") {
    const auto pad = findInt(json, "pad");
    const auto vel = findInt(json, "velocity"); // invalid supplied value rejects message
    const auto velSupplied = findNumber(json, "velocity");
    if (pad && (!velSupplied || vel)) {
      EngineCommand cmd;
      cmd.type = CommandType::TriggerPad;
      cmd.pad = *pad;
      cmd.velocity = vel ? *vel : 127;
      out.push_back(cmd);
    }
  } else if (*type == "PAD_RELEASE") {
    const auto pad = findInt(json, "pad");
    if (pad) {
      EngineCommand cmd;
      cmd.type = CommandType::ReleasePad;
      cmd.pad = *pad;
      out.push_back(cmd);
    }
  } else if (*type == "TRANSPORT") {
    const auto command = findString(json, "command");
    if (command) {
      EngineCommand cmd;
      cmd.type = CommandType::Transport;
      if (*command == "play") { cmd.flag = true; cmd.value = -1.0; }
      else if (*command == "stop") { cmd.flag = false; cmd.value = -1.0; }
      else if (*command == "record") { cmd.flag = true; cmd.value = -1.0; /* toggle handled by UI state; engine just needs flag */ }
      else if (*command == "rewind") { cmd.flag = false; cmd.value = 0.0; }
      else if (*command == "locate") {
        cmd.flag = true;
        const auto value = findNumber(json, "value");
        cmd.value = value ? *value : 0.0;
      } else {
        return out;
      }
      out.push_back(cmd);
    }
  } else if (*type == "SEQUENCER_SET_NOTES") {
    const auto patternId = findString(json, "patternId");
    json::Value notesValue;
    const bool hasNotes = findRootField(json, "notes", notesValue);
    if (patternId && (!hasNotes || notesValue.isArray())) {
      EngineCommand cmd;
      cmd.type = CommandType::SetSequencerNotes;
      std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", patternId->c_str());
      int count = 0;
      bool validNotes = true;
      if (hasNotes) {
        for (const auto& noteValue : *notesValue.asArray()) {
          if (count >= int(cmd.notes.size())) break;
          const auto* noteObj = noteValue.asObject();
          if (noteObj == nullptr) { validNotes = false; break; }
          NoteCmd n;
          if (const auto it = noteObj->find("id"); it != noteObj->end()) {
            if (!it->second.isString()) { validNotes = false; break; }
            std::snprintf(n.id, sizeof(n.id), "%s", it->second.asString()->c_str());
          }
          auto readOptionalInt = [&](const char* key, int& dest) -> bool {
            const auto it = noteObj->find(key);
            if (it == noteObj->end()) return true;
            if (!it->second.isNumber()) return false;
            int converted = 0;
            if (!checkedInt(*it->second.asNumber(), converted)) return false;
            dest = converted;
            return true;
          };
          auto readOptionalNumber = [&](const char* key, double& dest) -> bool {
            const auto it = noteObj->find(key);
            if (it == noteObj->end()) return true;
            if (!it->second.isNumber()) return false;
            const double num = *it->second.asNumber();
            if (!std::isfinite(num)) return false; // parser rejects this; keep conversion safe
            dest = num;
            return true;
          };
          if (!readOptionalInt("pitch", n.pitch) ||
              !readOptionalNumber("startBeat", n.startBeat) ||
              !readOptionalNumber("lengthBeat", n.lengthBeat) ||
              !readOptionalInt("velocity", n.velocity) ||
              !readOptionalNumber("pan", n.pan) ||
              !readOptionalNumber("releaseBeat", n.releaseBeat) ||
              !readOptionalInt("cc74", n.cc74)) { validNotes = false; break; }
          if (const auto it = noteObj->find("mute"); it != noteObj->end()) {
            if (!it->second.isBool()) { validNotes = false; break; }
            n.mute = *it->second.asBool();
          }
          cmd.notes[size_t(count++)] = n;
        }
      }
      if (validNotes) {
        cmd.noteCount = count;
        out.push_back(cmd);
      }
    }
  } else if (*type == "SEQUENCER_SELECT_PATTERN") {
    const auto patternId = findString(json, "patternId");
    if (patternId) {
      EngineCommand cmd;
      cmd.type = CommandType::SetActivePattern;
      std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", patternId->c_str());
      out.push_back(cmd);
    }
  } else if (*type == "SEQUENCE_QUEUE") {
    EngineCommand cmd;
    cmd.type = CommandType::SequenceQueue;
    const auto patternId = findString(json, "patternId");
    if (patternId) std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", patternId->c_str());
    else cmd.patternId[0] = '\0';
    out.push_back(cmd);
  } else if (*type == "ERASE_EVENTS") {
    EngineCommand cmd;
    cmd.type = CommandType::EraseEvents;
    const auto patternId = findString(json, "patternId");
    if (patternId) std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", patternId->c_str());
    cmd.pad = -1;
    if (const auto padNumber = findNumber(json, "pad")) {
      if (!checkedInt(*padNumber, cmd.pad)) return out;
    }
    cmd.value = findNumber(json, "fromBeat").value_or(0.0);
    cmd.value2 = findNumber(json, "toBeat").value_or(1e9);
    out.push_back(cmd);
  } else if (*type == "PAD_MUTE_TOGGLE") {
    EngineCommand cmd;
    cmd.type = CommandType::PadMuteToggle;
    cmd.pad = -1;
    if (const auto padNumber = findNumber(json, "pad")) {
      if (!checkedInt(*padNumber, cmd.pad)) return out;
    }
    cmd.flag = findBool(json, "muted").value_or(false);
    cmd.value = findBool(json, "hasMuted").value_or(false) ? 1.0 : 0.0; // 1 means explicit muted value
    out.push_back(cmd);
  } else if (*type == "SEQUENCER_SET_PLAY_MODE") {
    const auto playMode = findString(json, "playMode");
    if (playMode) {
      EngineCommand cmd;
      cmd.type = CommandType::SetPlayMode;
      cmd.flag = (*playMode == "song");
      out.push_back(cmd);
    }
  } else if (*type == "SEQUENCER_SET_LOOP") {
    EngineCommand cmd;
    cmd.type = CommandType::SetLoop;
    cmd.flag = findBool(json, "enabled").value_or(false);
    cmd.value = findNumber(json, "startBeat").value_or(0.0);
    cmd.value2 = findNumber(json, "endBeat").value_or(16.0);
    out.push_back(cmd);
  } else if (*type == "PROJECT_SAVE") {
    EngineCommand cmd;
    cmd.type = CommandType::SaveProject;
    out.push_back(cmd);
  } else if (*type == "PROJECT_LOAD") {
    EngineCommand cmd;
    cmd.type = CommandType::LoadProject;
    if (auto payload = findString(json, "payload")) cmd.payload = *payload;
    out.push_back(cmd);
  } else if (*type == "IMPORT_FILE" || *type == "FILE_IMPORT" || *type == "LOAD_FILE") {
    EngineCommand cmd;
    cmd.type = CommandType::ImportFile;
    if (auto path = findString(json, "path")) cmd.payload = *path;
    else if (auto payload = findString(json, "payload")) cmd.payload = *payload;
    if (!cmd.payload.empty()) out.push_back(cmd);
  } else if (*type == "SEQUENCER_UPSERT_PATTERN") {
    json::Value root; std::string jerr;
    if (json::parse(json, root, &jerr)) {
      if (auto* obj = root.asObject()) {
        if (auto pit = obj->find("pattern"); pit != obj->end() && pit->second.isObject()) {
          auto* po = pit->second.asObject();
          auto pat = new Pattern();
          auto gs = [&](const char* k, const std::string& d={}){ auto it=po->find(k); return it!=po->end()?it->second.stringOr(d):d; };
          auto gi = [&](const char* k, int d=0){ auto it=po->find(k); return it!=po->end()?it->second.intOr(d):d; };
          auto gn = [&](const char* k, double d=0){ auto it=po->find(k); return it!=po->end()?it->second.numberOr(d):d; };
          auto gb = [&](const char* k, bool d=false){ auto it=po->find(k); return it!=po->end()?it->second.boolOr(d):d; };
          pat->id = gs("id"); pat->name = gs("name", pat->id);
          pat->lengthBeats = gn("lengthBeats", pat->lengthBeats);
          pat->channelId = gs("channelId", pat->channelId);
          pat->laneKind = gs("laneKind", pat->laneKind);
          pat->scaleRoot = gi("scaleRoot", pat->scaleRoot);
          pat->scaleMode = gs("scaleMode", pat->scaleMode);
          pat->foldScale = gb("foldScale", pat->foldScale);
          pat->absolutePads = gb("absolutePads", pat->absolutePads);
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
              pat->notes.push_back(std::move(n));
            }
          }
          if (auto ait = po->find("automationLanes"); ait != po->end() && ait->second.isArray()) {
            for (const auto& av : *ait->second.asArray()) {
              auto* ao = av.asObject(); if (!ao) continue;
              AutomationLane lane;
              lane.id = av.get("id") ? av.get("id")->stringOr("") : "";
              lane.target = av.get("target") ? av.get("target")->stringOr("") : "";
              lane.enabled = av.get("enabled") ? av.get("enabled")->boolOr(true) : true;
              lane.curve = av.get("curve") ? av.get("curve")->stringOr("linear") : "linear";
              lane.tension = av.get("tension") ? av.get("tension")->numberOr(0.5) : 0.5;
              if (auto pit2 = ao->find("points"); pit2 != ao->end() && pit2->second.isArray()) {
                for (const auto& pv2 : *pit2->second.asArray()) {
                  auto* pto = pv2.asObject(); if (!pto) continue;
                  AutomationPoint pt;
                  pt.beat = pv2.get("beat") ? pv2.get("beat")->numberOr(0) : 0;
                  pt.value = pv2.get("value") ? pv2.get("value")->numberOr(0) : 0;
                  if (auto* hi = pv2.get("handleIn") ? pv2.get("handleIn")->asObject() : nullptr) { pt.hasHandleIn=true; auto hb=hi->find("beat"); auto hv=hi->find("value"); pt.handleInBeat=hb!=hi->end()?hb->second.numberOr(pt.beat):pt.beat; pt.handleInValue=hv!=hi->end()?hv->second.numberOr(pt.value):pt.value; }
                  if (auto* ho = pv2.get("handleOut") ? pv2.get("handleOut")->asObject() : nullptr) { pt.hasHandleOut=true; auto hb=ho->find("beat"); auto hv=ho->find("value"); pt.handleOutBeat=hb!=ho->end()?hb->second.numberOr(pt.beat):pt.beat; pt.handleOutValue=hv!=ho->end()?hv->second.numberOr(pt.value):pt.value; }
                  lane.points.push_back(std::move(pt));
                }
              }
              pat->automationLanes.push_back(std::move(lane));
            }
          }
          EngineCommand cmd; cmd.type = CommandType::UpsertPattern; cmd.pattern = pat;
          out.push_back(cmd);
        }
      }
    }
  } else if (*type == "SEQUENCER_UPSERT_CLIP") {
    json::Value root; std::string jerr;
    if (json::parse(json, root, &jerr)) {
      if (auto* obj = root.asObject()) {
        if (auto cit = obj->find("clip"); cit != obj->end() && cit->second.isObject()) {
          auto* co = cit->second.asObject();
          auto cl = new ArrangementClip();
          auto gs = [&](const char* k, const std::string& d = "") { auto it = co->find(k); return it != co->end() ? it->second.stringOr(d) : d; };
          auto gn = [&](const char* k, double d = 0) { auto it = co->find(k); return it != co->end() ? it->second.numberOr(d) : d; };
          auto gi = [&](const char* k, int d = 0) { auto it = co->find(k); return it != co->end() ? it->second.intOr(d) : d; };
          auto gb = [&](const char* k, bool d = false) { auto it = co->find(k); return it != co->end() ? it->second.boolOr(d) : d; };
          cl->id = gs("id");
          cl->patternId = gs("patternId");
          cl->trackIndex = gi("trackIndex");
          cl->startBeat = gn("startBeat");
          cl->lengthBeat = gn("lengthBeat", 16);
          cl->offsetBeat = gn("offsetBeat");
          cl->mute = gb("mute", false);
          EngineCommand cmd; cmd.type = CommandType::UpsertClip; cmd.clip = cl; out.push_back(cmd);
        }
      }
    }
  } else if (*type == "SEQUENCER_DELETE_CLIP") {
    if (auto clipId = findString(json, "clipId")) {
      EngineCommand cmd; cmd.type = CommandType::DeleteClip;
      std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", clipId->c_str());
      out.push_back(cmd);
    }
  } else if (*type == "SEQUENCER_UPSERT_SECTION") {
    json::Value root; std::string jerr;
    if (json::parse(json, root, &jerr)) {
      if (auto* obj = root.asObject()) {
        if (auto sit = obj->find("section"); sit != obj->end() && sit->second.isObject()) {
          auto* so = sit->second.asObject();
          auto sec = new SectionMarker();
          auto gs = [&](const char* k, const std::string& d = "") { auto it = so->find(k); return it != so->end() ? it->second.stringOr(d) : d; };
          auto gn = [&](const char* k, double d = 0) { auto it = so->find(k); return it != so->end() ? it->second.numberOr(d) : d; };
          sec->id = gs("id");
          sec->name = gs("name", sec->id);
          sec->startBeat = gn("startBeat");
          sec->lengthBeats = gn("lengthBeats", 4);
          sec->color = gs("color");
          EngineCommand cmd; cmd.type = CommandType::UpsertSection; cmd.section = sec;
          out.push_back(cmd);
        }
      }
    }
  } else if (*type == "SEQUENCER_DELETE_SECTION") {
    if (auto sectionId = findString(json, "sectionId")) {
      EngineCommand cmd; cmd.type = CommandType::DeleteSection;
      std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", sectionId->c_str());
      out.push_back(cmd);
    }
  } else if (*type == "SEQUENCER_SAVE_ARRANGEMENT") {
    json::Value root; std::string jerr;
    if (json::parse(json, root, &jerr)) {
      if (auto* obj = root.asObject()) {
        if (auto ait = obj->find("arrangement"); ait != obj->end() && ait->second.isObject()) {
          auto* ao = ait->second.asObject();
          auto arr = new SavedArrangement();
          auto gs = [&](const char* k, const std::string& d = "") { auto it = ao->find(k); return it != ao->end() ? it->second.stringOr(d) : d; };
          arr->id = gs("id");
          arr->name = gs("name", arr->id);
          if (auto cit = ao->find("clips"); cit != ao->end() && cit->second.isArray()) {
            for (const auto& cv : *cit->second.asArray()) {
              auto* co = cv.asObject(); if (!co) continue;
              ArrangementClip c;
              auto cgs = [&](const char* k, const std::string& d = "") { auto it = co->find(k); return it != co->end() ? it->second.stringOr(d) : d; };
              auto cgn = [&](const char* k, double d = 0) { auto it = co->find(k); return it != co->end() ? it->second.numberOr(d) : d; };
              auto cgi = [&](const char* k, int d = 0) { auto it = co->find(k); return it != co->end() ? it->second.intOr(d) : d; };
              auto cgb = [&](const char* k, bool d = false) { auto it = co->find(k); return it != co->end() ? it->second.boolOr(d) : d; };
              c.id = cgs("id"); if (c.id.empty()) continue;
              c.patternId = cgs("patternId");
              c.trackIndex = cgi("trackIndex");
              c.startBeat = cgn("startBeat");
              c.lengthBeat = cgn("lengthBeat", 16);
              c.offsetBeat = cgn("offsetBeat");
              c.mute = cgb("mute", false);
              arr->clips.push_back(std::move(c));
            }
          }
          EngineCommand cmd; cmd.type = CommandType::SaveArrangement; cmd.arrangement = arr;
          out.push_back(cmd);
        }
      }
    }
  } else if (*type == "SEQUENCER_RECALL_ARRANGEMENT") {
    if (auto arrangementId = findString(json, "arrangementId")) {
      EngineCommand cmd; cmd.type = CommandType::RecallArrangement;
      std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", arrangementId->c_str());
      out.push_back(cmd);
    }
  } else if (*type == "SEQUENCER_DELETE_ARRANGEMENT") {
    if (auto arrangementId = findString(json, "arrangementId")) {
      EngineCommand cmd; cmd.type = CommandType::DeleteArrangement;
      std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", arrangementId->c_str());
      out.push_back(cmd);
    }
  } else if (*type == "SAMPLE_EDIT") {
    auto op = findString(json, "op");
    if (op) {
      EngineCommand cmd; cmd.type = CommandType::SampleEdit;
      std::snprintf(cmd.paramId, sizeof(cmd.paramId), "%s", op->c_str());
      cmd.value = findNumber(json, "a").value_or(0.0);
      cmd.value2 = findNumber(json, "b").value_or(0.0);
      const double c = findNumber(json, "c").value_or(0.0);
      cmd.payload = std::to_string(c);
      out.push_back(cmd);
    }
  } else if (*type == "FIND_ZERO_CROSSING") {
    EngineCommand cmd; cmd.type = CommandType::FindZeroCrossing;
    cmd.value = findNumber(json, "frame").value_or(0.0);
    cmd.value2 = findNumber(json, "radius").value_or(256.0);
    if (auto target = findString(json, "target")) std::snprintf(cmd.paramId, sizeof(cmd.paramId), "%s", target->c_str());
    out.push_back(cmd);
  } else if (*type == "SAMPLE_EDIT_UNDO") {
    EngineCommand cmd; cmd.type = CommandType::UndoSampleEdit;
    out.push_back(cmd);
  } else if (*type == "SAMPLE_EDIT_REDO") {
    EngineCommand cmd; cmd.type = CommandType::RedoSampleEdit;
    out.push_back(cmd);
  } else if (*type == "PREVIEW_RANGE") {
    EngineCommand cmd; cmd.type = CommandType::PreviewRange;
    cmd.value = findNumber(json, "startFrame").value_or(0.0);
    cmd.value2 = findNumber(json, "endFrame").value_or(0.0);
    cmd.velocity = 100;
    if (const auto velocity = findNumber(json, "velocity")) {
      if (!checkedInt(*velocity, cmd.velocity)) return out;
    }
    out.push_back(cmd);
  } else if (*type == "PREVIEW_STOP") {
    EngineCommand cmd; cmd.type = CommandType::PreviewStop;
    out.push_back(cmd);
  } else if (*type == "PAD_PROGRAM_SET") {
    json::Value root; std::string jerr;
    if (json::parse(json, root, &jerr) && root.isObject()) {
      auto* obj = root.asObject();
      auto pit = obj->find("pad");
      auto prit = obj->find("program");
      if (pit != obj->end() && prit != obj->end() && prit->second.isObject()) {
        auto* po = prit->second.asObject();
        auto gi = [&](const char* k, int d){ auto it=po->find(k); return it!=po->end()?it->second.intOr(d):d; };
        auto gn = [&](const char* k, double d){ auto it=po->find(k); return it!=po->end()?it->second.numberOr(d):d; };
        auto gb = [&](const char* k, bool d){ auto it=po->find(k); return it!=po->end()?it->second.boolOr(d):d; };
        auto* pp = new PadProgram();
        pp->playMode = PadPlayMode(std::clamp(gi("playMode", int(pp->playMode)), 0, 2));
        pp->padPoly = gb("padPoly", pp->padPoly);
        pp->muteGroup = std::clamp(gi("muteGroup", pp->muteGroup), 0, 32);
        if (auto it=po->find("muteTargets"); it!=po->end() && it->second.isArray()) { auto& a=*it->second.asArray(); for (size_t k=0;k<4&&k<a.size();++k) pp->muteTargets[k]=a[k].intOr(-1); }
        if (auto it=po->find("simultaneous"); it!=po->end() && it->second.isArray()) { auto& a=*it->second.asArray(); for (size_t k=0;k<4&&k<a.size();++k) pp->simultaneous[k]=a[k].intOr(-1); }
        pp->layerPlay = LayerPlayMode(std::clamp(gi("layerPlay", int(pp->layerPlay)), 0, 2));
        pp->ampAttackMs = gn("ampAttackMs", pp->ampAttackMs);
        pp->ampDecayMs = gn("ampDecayMs", pp->ampDecayMs);
        pp->ampSustain = gn("ampSustain", pp->ampSustain);
        pp->ampReleaseMs = gn("ampReleaseMs", pp->ampReleaseMs);
        if (auto it=po->find("filterType"); it!=po->end()) {
          const auto ft = it->second.stringOr("lowpass");
          if (ft == "highpass") pp->filterType = PadFilterType::Highpass;
          else if (ft == "bandpass") pp->filterType = PadFilterType::Bandpass;
          else if (ft == "off") pp->filterType = PadFilterType::Off;
          else pp->filterType = PadFilterType::Lowpass;
        }
        pp->filterCutoffHz = gn("filterCutoffHz", pp->filterCutoffHz);
        pp->filterRes = gn("filterRes", pp->filterRes);
        pp->filterEnvDepth = gn("filterEnvDepth", pp->filterEnvDepth); pp->filterEnvDecayMs = gn("filterEnvDecayMs", pp->filterEnvDecayMs);
        if (auto it=po->find("layers"); it!=po->end() && it->second.isArray()) {
          auto& la=*it->second.asArray();
          for (size_t li=0; li<4 && li<la.size(); ++li) { auto* lo=la[li].asObject(); if(!lo) continue;
            auto lgi=[&](const char* k,int d){ auto kt=lo->find(k); return kt!=lo->end()?kt->second.intOr(d):d; };
            auto lgn=[&](const char* k,double d){ auto kt=lo->find(k); return kt!=lo->end()?kt->second.numberOr(d):d; };
            auto& L=pp->layers[li]; L.sampleSlot=lgi("sampleSlot",L.sampleSlot); L.sliceIndex=lgi("sliceIndex",L.sliceIndex); L.velocityMin=std::clamp(lgi("velocityMin",L.velocityMin),0,127); L.velocityMax=std::clamp(lgi("velocityMax",L.velocityMax),0,127); L.levelDb=lgn("levelDb",L.levelDb); L.pan=lgn("pan",L.pan); L.tuneSemis=lgn("tuneSemis",L.tuneSemis); L.fineCents=lgn("fineCents",L.fineCents);
          }
        }
        EngineCommand cmd; cmd.type = CommandType::SetPadProgram; cmd.pad = pit->second.intOr(-1); cmd.padProgram = pp; cmd.payload = json;
        out.push_back(cmd);
      }
    }
  } else if (*type == "PERFORMANCE_SET") {
    json::Value root; std::string jerr;
    if (json::parse(json, root, &jerr) && root.isObject()) {
      auto* obj = root.asObject();
      auto pit = obj->find("patch");
      if (pit != obj->end() && pit->second.isObject()) {
        auto* po = pit->second.asObject();
        EngineCommand cmd; cmd.type = CommandType::SetPerformance;
        cmd.performance = {}; // defaults, will be treated as patch by host? No - better carry full or patch semantics.
        // We encode patch as: only present fields override. We'll use sentinel by copying current? Can't here.
        // Instead, pack patch in payload-like fields: use performance and also flag bits via value/paramId not clean.
        // Simpler: set all fields from patch with defaults indicating "no change" impossible. We'll just parse known fields into command and have host apply as patch.
        // We'll store patch in payload as json string for host to apply.
        cmd.payload = json; // host will parse patch
        out.push_back(cmd);
      }
    }
  } else if (*type == "CHORD_PROGRESSION_APPLY") {
    EngineCommand cmd;
    cmd.type = CommandType::ApplyChordProgression;
    cmd.payload = json;
    const auto pid = findString(json, "generatedPatternId");
    if (!pid) {
      const auto pid2 = findString(json, "patternId");
      if (pid2) std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", pid2->c_str());
    } else {
      std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", pid->c_str());
    }
    out.push_back(cmd);
  } else if (*type == "SESSION_PLAYER_APPLY") {
    EngineCommand cmd;
    cmd.type = CommandType::ApplySessionPlayer;
    cmd.payload = json;
    const auto pid = findString(json, "generatedPatternId");
    if (!pid) {
      const auto pid2 = findString(json, "patternId");
      if (pid2) std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", pid2->c_str());
    } else {
      std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", pid->c_str());
    }
    out.push_back(cmd);
  } else if (*type == "NOTATION_ANALYZE") {
    EngineCommand cmd;
    cmd.type = CommandType::AnalyzeNotation;
    cmd.payload = json;
    const auto pid = findString(json, "patternId");
    if (pid) std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", pid->c_str());
    out.push_back(cmd);
  } else if (*type == "GENERATED_TAKE_PROMOTE") {
    EngineCommand cmd;
    cmd.type = CommandType::PromoteGeneratedTake;
    cmd.payload = json;
    const auto target = findString(json, "targetPatternId");
    if (target) std::snprintf(cmd.patternId, sizeof(cmd.patternId), "%s", target->c_str());
    out.push_back(cmd);
  }

  return out;
}

std::string ProtocolBridge::serializeEvent(const EngineEvent& event, uint64_t seq,
                                          const std::string& protocolVersion) const {
  const std::string protocolField = std::string("\"protocolVersion\":") + jsonQuoted(protocolVersion);
  const std::string seqField = std::string("\"seq\":") + std::to_string((unsigned long long)seq);
  const std::string envelope = protocolField + "," + seqField + ",";
  switch (event.type) {
    case EventType::PadState:
      return std::string("{") + envelope +
             "\"type\":\"PAD_STATE\",\"pad\":" + std::to_string(event.pad) +
             ",\"active\":" + (event.active ? "true" : "false") +
             ",\"voices\":" + std::to_string(event.voices) + "}";
    case EventType::ParamChanged:
      return std::string("{") + envelope +
             "\"type\":\"PARAM_CHANGED\",\"id\":" + jsonQuoted(event.paramId) +
             ",\"value\":" + jsonNumber(event.value) + ",\"origin\":\"ui\"}";
    case EventType::Memory:
      return std::string("{") + envelope +
             "\"type\":\"MEMORY\",\"memory\":{\"liveBytes\":" + std::to_string((unsigned long long)event.memory.liveBytes) +
             ",\"liveCap\":" + std::to_string((unsigned long long)event.memory.liveCap) +
             ",\"slotsUsed\":" + std::to_string((unsigned int)event.memory.slotsUsed) +
             ",\"slotsCap\":" + std::to_string((unsigned int)event.memory.slotsCap) + "}}";
    case EventType::Transport:
      return std::string("{") + envelope +
             "\"type\":\"TRANSPORT_STATE\",\"state\":{\"playing\":" + (event.transport.playing ? "true" : "false") +
             ",\"recording\":" + (event.transport.recording ? "true" : "false") +
             ",\"positionBeats\":" + jsonNumber(event.transport.positionBeats) +
             ",\"tempo\":" + jsonNumber(event.transport.tempo) +
             ",\"swing\":" + jsonNumber(event.transport.swing) +
             ",\"sequence\":" + std::to_string(event.transport.sequence) +
             ",\"playMode\":\"" + (event.transport.playModeSong ? "song" : "pattern") +
             "\",\"activePatternId\":" + jsonQuoted(event.transport.activePatternId) +
             ",\"loopEnabled\":" + (event.transport.loopEnabled ? "true" : "false") +
             ",\"loopStartBeat\":" + jsonNumber(event.transport.loopStartBeat) +
             ",\"loopEndBeat\":" + jsonNumber(event.transport.loopEndBeat) + "}}";
    case EventType::ProjectSnapshot:
      return std::string("{") + envelope + "\"type\":\"PROJECT_SNAPSHOT\",\"payload\":" + jsonQuoted(event.payload) + "}";
    case EventType::ProjectLoaded:
      return std::string("{") + envelope +
             "\"type\":\"PROJECT_LOADED\",\"ok\":" + (event.active ? "true" : "false") +
             ",\"message\":" + jsonQuoted(event.message) + "}";
    case EventType::SampleLoaded:
      return std::string("{\"protocolVersion\":\"") + jsonEscape(protocolVersion) +
             "\",\"seq\":" + std::to_string((unsigned long long)seq) +
             ",\"type\":\"SAMPLE_LOADED\",\"sample\":" + event.payload + "}";
    case EventType::SlicesUpdated:
      return std::string("{\"protocolVersion\":\"") + jsonEscape(protocolVersion) +
             "\",\"seq\":" + std::to_string((unsigned long long)seq) +
             ",\"type\":\"SLICES_UPDATED\"," + event.payload + "}";
    case EventType::ZeroCrossingResult:
      return std::string("{\"protocolVersion\":\"") + jsonEscape(protocolVersion) +
             "\",\"seq\":" + std::to_string((unsigned long long)seq) +
             ",\"type\":\"ZERO_CROSSING_RESULT\"," + event.payload + "}";
    case EventType::NotationAnalysis:
      return std::string("{\"protocolVersion\":\"") + jsonEscape(protocolVersion) +
             "\",\"seq\":" + std::to_string((unsigned long long)seq) +
             ",\"type\":\"NOTATION_ANALYSIS\",\"patternId\":\"" + jsonEscape(event.paramId) + "\"" +
             ",\"report\":" + (event.payload.empty() ? "null" : event.payload) + "}";
    case EventType::Error:
    default:
      return std::string("{") + envelope +
             "\"type\":\"ERROR\",\"code\":\"ENGINE\",\"message\":" + jsonQuoted(event.message) + "}";
  }
}

} // namespace mpc3000
