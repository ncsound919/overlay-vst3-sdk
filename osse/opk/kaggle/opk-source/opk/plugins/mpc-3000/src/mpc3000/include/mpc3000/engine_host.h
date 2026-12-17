#pragma once

#include "mpc3000/commands.h"
#include "mpc3000/engine.h"
#include "mpc3000/spsc_queue.h"

#include <atomic>
#include <array>
#include <string>
#include <thread>
#include <vector>

namespace mpc3000 {

// Threading boundary for the plugin:
//   UI/message thread -> post() -> SPSC command queue
//   audio thread -> processBlock() -> Engine render -> SPSC event queue -> pollEvent()
class EngineHost {
public:
  EngineHost();
  ~EngineHost();

  void prepare(double sampleRate);
  void processBlock(float* outInterleavedStereo, int frames);

  bool post(const EngineCommand& command);
  bool pollEvent(EngineEvent& event);

  // Setup/test access only. Do not touch while processBlock() is running.
  Engine& engine() { return m_engine; }
  const Engine& engine() const { return m_engine; }

private:
  void processCommand(const EngineCommand& command);
  void emitPadState(int pad);
  void emitMemory();
  void emitTransport();
  void importWorkerLoop();
  void enqueueWorkerJob(EngineCommand cmd);
  bool popWorkerJob(EngineCommand& cmd);

  Engine m_engine;
  SpscQueue<EngineCommand, 64> m_commands;
  SpscQueue<EngineCommand, 16> m_bgCommands; // worker thread -> audio consumer (single producer)
  SpscQueue<EngineEvent, 256> m_events;

  // Allocation-free import request mailbox (audio thread -> worker thread)
  static constexpr size_t kImportPathMax = 1024;
  std::array<char, kImportPathMax> m_importPath{};
  std::atomic<bool> m_importPending{false};
  std::atomic<bool> m_workerStop{false};
  std::thread m_importWorker;

  // Background generation jobs (audio thread -> worker thread). Lock-free so
  // processCommand never blocks the audio callback.
  SpscQueue<EngineCommand, 64> m_workerJobs;
};

} // namespace mpc3000
