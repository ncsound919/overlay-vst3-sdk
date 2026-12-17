#pragma once

#include "mpc3000/types.h"

#include <array>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>

namespace mpc3000 {

enum class CommandType : uint8_t {
  SetParam,
  TriggerPad,
  ReleasePad,
  SetPadLoop,
  Transport,
  SelectSlot,
  CommitToPads,
  SetSlices,
  SetSequencerState,
  SetSequencerNotes,
  SetPlayMode,
  SetLoop,
  SetActivePattern,
  SaveProject,
  LoadProject,
  ReleaseAll,
  UpsertPattern,
  UpsertClip,
  DeleteClip,
  UpsertSection,
  DeleteSection,
  SaveArrangement,
  RecallArrangement,
  DeleteArrangement,
  SetPadProgram,
  SampleEdit,
  SetPerformance,
  SequenceQueue,
  EraseEvents,
  PadMuteToggle,
  ImportFile,
  ApplyImport,
  ApplyChordProgression,
  ApplySessionPlayer,
  AnalyzeNotation,
  PromoteGeneratedTake,
  FindZeroCrossing,
  UndoSampleEdit,
  RedoSampleEdit,
  PreviewRange,
  PreviewStop,
};

struct NoteCmd {
  char id[32] = {};
  int pitch = 0;
  double startBeat = 0.0;
  double lengthBeat = 0.25;
  int velocity = 100;
  double pan = 0.0;
  double releaseBeat = 0.0;
  int cc74 = 0;
  bool mute = false;
};

struct PreparedImportSample {
  std::string name;
  std::string sourcePath;
  uint32_t sampleRate = 0;
  uint16_t channels = 0;
  std::vector<float> interleaved; // float32 interleaved
  int assignPad = -1; // -1 = no auto assign
};

struct PreparedImport {
  bool ok = false;
  std::string error;
  std::vector<PreparedImportSample> samples;
};

enum class CommitAutoRoute : uint8_t {
  None = 0,
  ByBank = 1,
  ByPadGroup = 2,
  Single = 3,
};

struct EngineCommand {
  CommandType type = CommandType::ReleaseAll;
  int pad = -1;
  int velocity = 0;
  int slot = -1;
  int bank = 0;
  int startPad = 0;
  int rootSlice = 0;
  bool clearUnmapped = false;
  CommitAutoRoute autoRoute = CommitAutoRoute::None;
  bool flag = false;
  double value = 0.0;
  double value2 = 0.0;
  char paramId[64] = {};
  char patternId[64] = {};
  int sliceCount = 0;
  std::array<Slice, 128> slices{};
  int noteCount = 0;
  std::array<NoteCmd, 256> notes{};
  SequencerState* sequencer = nullptr; // ownership transferred when type==SetSequencerState
  Pattern* pattern = nullptr;           // ownership transferred when type==UpsertPattern
  ArrangementClip* clip = nullptr;      // ownership transferred when type==UpsertClip
  SectionMarker* section = nullptr;     // ownership transferred when type==UpsertSection
  SavedArrangement* arrangement = nullptr; // ownership transferred when type==SaveArrangement
  PadProgram* padProgram = nullptr;     // ownership transferred when type==SetPadProgram
  PreparedImport* preparedImport = nullptr; // ownership transferred when type==ApplyImport
  PerformanceState performance{};
  std::string payload;
};

inline void setParamId(EngineCommand& cmd, const char* id) {
  std::snprintf(cmd.paramId, sizeof(cmd.paramId), "%s", id ? id : "");
}

enum class EventType : uint8_t {
  PadState,
  ParamChanged,
  Memory,
  Transport,
  ProjectSnapshot,
  ProjectLoaded,
  SampleLoaded,
  SlicesUpdated,
  NotationAnalysis,
  ZeroCrossingResult,
  Error,
};

struct EngineEvent {
  EventType type = EventType::Error;
  int pad = -1;
  bool active = false;
  int voices = 0;
  int sliceIndex = -1;
  double value = 0.0;
  char paramId[64] = {};
  MemoryState memory{};
  TransportState transport{};
  char message[128] = {};
  std::string payload;
};

} // namespace mpc3000
