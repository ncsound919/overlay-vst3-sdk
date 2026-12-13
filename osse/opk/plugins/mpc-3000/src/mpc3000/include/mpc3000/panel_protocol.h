#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "mpc3000/commands.h"

namespace mpc3000 {

// Panel protocol layer for the MPC3000 front panel link.
//
// What is confirmed by RE (see _roms/RE_FINDINGS.md):
// - TE7774 UART range 0xC0-0xDF is present (ch0 0xC0-0xC7, ch1 0xC8-0xCF, ch2/panel 0xD0-0xD7, ch3 0xD8-0xDF).
// - FUN_5000_3876 reads status 0xD2; if bit 1 (0x02, RxRDY active-low) clear, reads data 0xD0 and
//   checks for '@' (0x40) as an ack.
// - IRQ5 ISR 5F143: D2/C2/CA test bit 1, reads D0/C0/C8, dispatches 5F1E1/5F588, acks C010 65,C7.
// - FUN_5000_37c3 sends a 4-byte command to 0xD012-0xD015 MMIO window, sets
//   0xD012 flag, waits for 0xD013 ack, polls FUN_5000_3876, then reads 0xD0.
//
// What is NOT yet confirmed:
// - Full frame format for pad/wheel/slider/key events.
// - Exact UART channel/register mapping inside TE7774 for panel vs MIDI.
// - Checksums, escaping, or multi-byte event encoding.
//
// This module therefore provides:
// - A confirmed low-level ack/status helper.
// - A generic framed-message decoder/encoder with pluggable checksums.
// - A high-level PanelEvent model and a conservative parser that can be
//   extended as RE uncovers real frame layouts.

enum class PanelEventType : uint8_t {
  Unknown = 0,
  PadDown,
  PadUp,
  ButtonDown,
  ButtonUp,
  EncoderDelta,
  Slider,
  RawFrame,
};

struct PanelEvent {
  PanelEventType type = PanelEventType::Unknown;
  uint8_t id = 0;        // pad/button/encoder/slider id
  int16_t value = 0;     // velocity, delta, slider value, etc.
  uint8_t channel = 0;   // UART/logical channel
  std::vector<uint8_t> raw;
};

struct PanelFrame {
  uint8_t channel = 0;
  std::vector<uint8_t> payload; // decoded payload, excludes framing/checksum
  uint8_t checksum = 0;
  bool checksumOk = false;
};

class PanelProtocol {
public:
  // Confirmed constants from RE.
  static constexpr uint16_t kDataPort = 0x00D0;
  static constexpr uint16_t kStatusPort = 0x00D2;
  static constexpr uint8_t kStatusRxNotReadyBit = 0x02; // bit 1, active-low RxRdy (ROM: test al,2)
  static constexpr uint8_t kAckByte = '@';

  // Generic frame defaults (configurable; not claimed as hardware-confirmed).
  static constexpr uint8_t kDefaultSof = 0xF0;
  static constexpr uint8_t kDefaultEof = 0xF7;

  enum class ChecksumMode : uint8_t { None, Sum8, Xor8 };
  enum class WireFormat : uint8_t { Framed = 0, Mpc3000Panel = 1 };

  struct DecoderConfig {
    uint8_t sof = kDefaultSof;
    uint8_t eof = kDefaultEof;
    ChecksumMode checksum = ChecksumMode::Sum8;
    size_t maxPayload = 64;
    WireFormat wireFormat = WireFormat::Framed;
  };

  struct CommandAckState {
    bool commandSent = false;
    bool ackSeen = false;
    uint8_t lastRx = 0;
    uint32_t polls = 0;
  };

  void reset();

  // Low-level helpers matching the observed RE behavior.
  static bool statusRxReady(uint8_t statusByte) { return (statusByte & kStatusRxNotReadyBit) == 0; }
  static bool isAckByte(uint8_t b) { return b == kAckByte; }

  // Feed raw bytes from UART RX. Any complete frames produce PanelFrame
  // objects; callers can then map them to PanelEvent.
  void feedByte(uint8_t byte, uint8_t channel = 0);
  void feedBytes(const uint8_t* data, size_t n, uint8_t channel = 0);
  std::vector<PanelFrame> drainFrames();

  // Encode a payload into a framed message.
  std::vector<uint8_t> encodeFrame(const uint8_t* payload, size_t n) const;
  std::vector<uint8_t> encodeFrame(const std::vector<uint8_t>& payload) const {
    return encodeFrame(payload.data(), payload.size());
  }

  // Conservative event mapping. Unknown layouts become RawFrame events.
  std::vector<PanelEvent> decodeEvents(const PanelFrame& frame) const;
  std::vector<PanelEvent> decodeEventsFromRx(uint8_t channel = 0);

  // Command/ack tracking for the observed FUN_5000_37c3/FUN_5000_3876 pattern.
  void noteCommandSent() { m_ack.commandSent = true; m_ack.ackSeen = false; ++m_ack.polls; }
  void noteStatusRead(uint8_t statusByte);
  void noteDataRead(uint8_t dataByte);
  const CommandAckState& ackState() const { return m_ack; }

  DecoderConfig& config() { return m_cfg; }
  const DecoderConfig& config() const { return m_cfg; }

private:
  uint8_t computeChecksum(const uint8_t* payload, size_t n) const;

  void feedByteRawMpc3000(uint8_t byte, uint8_t channel);

  DecoderConfig m_cfg{};
  bool m_inFrame = false;
  bool m_escape = false; // reserved for future escaped framing
  uint8_t m_channel = 0;
  std::vector<uint8_t> m_buf;
  std::vector<PanelFrame> m_frames;
  CommandAckState m_ack{};

  // 5F1E1 raw panel state machine (partial static RE, DS=8010 RAM runtime).
  // Idle state is 0x119. Sub-states observed: 0x144,0x172,0x259,0x275,0x2CB,0x465,0x25F,0x293,0x339,0x355,0x373,0x46E.
  uint16_t m_rawState = 0x0119;
  uint8_t m_rawStatus = 0;   // [69DC]
  uint8_t m_rawData1 = 0;    // [69DD] pad/key id or arg
  uint8_t m_rawData2 = 0;    // [69DE] velocity/arg
  uint8_t m_rawData3 = 0;    // [69DF]
  uint8_t m_rawPadIndex = 0; // [69E0] table-mapped pad nibble
  uint8_t m_rawChannel = 0;
};

// Bridge between host/UI panel events and the emulated UART peripheral.
// Host->device: encode events as protocol bytes and inject into TE7774 RX.
// Device->host: parse bytes captured from TE7774 TX/RX observation into events.
//
// P2 fallback: until the real panel wire protocol is decoded, use applyEventToLatch()
// and injectLatchFrame() to drive a synthetic low-level panel state, and/or use the
// explicit host-event framing (encodeHostFrame) as a bridge contract.
class PanelBridge {
public:
  struct LatchState {
    std::array<uint8_t, 64> padVelocity{}; // 0 = up
    std::array<uint8_t, 8> keyMatrix{};    // 8 rows * 8 bits
    std::array<int16_t, 4> encoderDelta{};
    std::array<uint8_t, 8> slider{};
  };

  explicit PanelBridge(PanelProtocol* protocol = nullptr) : m_protocol(protocol) {}

  void setProtocol(PanelProtocol* protocol) { m_protocol = protocol; }
  PanelProtocol* protocol() const { return m_protocol; }

  // Host-side event to wire payload. This uses a simple, explicit encoding:
  // [type, id, value_lo, value_hi]. It is a bridge contract, not a claim that
  // the hardware uses this exact layout.
  static std::vector<uint8_t> encodeHostEvent(const PanelEvent& ev);
  static PanelEvent decodeHostEvent(const std::vector<uint8_t>& payload, uint8_t channel = 0);

  std::vector<uint8_t> encodeHostFrame(const PanelEvent& ev) const;
  std::vector<PanelEvent> decodeFrames(const std::vector<PanelFrame>& frames) const;

  // Synthetic low-level fallback (P2): update latch state from a host event.
  void applyEventToLatch(const PanelEvent& ev);
  const LatchState& latch() const { return m_latch; }
  LatchState& latch() { return m_latch; }

  // Encode latch state as a deterministic synthetic frame payload for injection.
  // Layout is a bridge contract, not hardware-confirmed.
  std::vector<uint8_t> encodeLatchSnapshot() const;

  // RE-derived 0x6AC queue payload helpers (ES=96E6, user-confirmed 2026-11-26).
  // 0x6AC carries note/pad events: 69DC=status/type, 69DD=note/key, 69DE=vel/data2, 69DF=pressure/data4.
  // Real xlat tables (8010:0004/0053) are runtime RAM; this uses identity mapping for synthetic fallback.
  struct SixACPayload {
    uint8_t bytes[4] = {};
    uint8_t len = 0; // 3 or 4
  };
  static SixACPayload encodePadAs6AC(uint8_t padNote, uint8_t velocity);
  static bool decode6ACToPanelEvent(const uint8_t* data, size_t len, PanelEvent& out);

  // Converts a decoded panel event to an EngineCommand for EngineHost::post().
  // PadDown -> TriggerPad, PadUp -> ReleasePad. Unknown/unmapped events return nullopt.
  static std::optional<EngineCommand> toEngineCommand(const PanelEvent& ev, int padBase = 0);

private:
  PanelProtocol* m_protocol = nullptr;
  LatchState m_latch{};
};

} // namespace mpc3000
