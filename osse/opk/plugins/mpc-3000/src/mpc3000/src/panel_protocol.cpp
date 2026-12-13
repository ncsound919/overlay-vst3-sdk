#include "mpc3000/panel_protocol.h"

#include <algorithm>

namespace mpc3000 {

void PanelProtocol::reset() {
  m_inFrame = false;
  m_escape = false;
  m_channel = 0;
  m_buf.clear();
  m_frames.clear();
  m_ack = {};
  m_rawState = 0x0119;
  m_rawStatus = 0;
  m_rawData1 = 0;
  m_rawData2 = 0;
  m_rawData3 = 0;
  m_rawPadIndex = 0;
  m_rawChannel = 0;
}

uint8_t PanelProtocol::computeChecksum(const uint8_t* payload, size_t n) const {
  if (m_cfg.checksum == ChecksumMode::None) return 0;
  if (m_cfg.checksum == ChecksumMode::Xor8) {
    uint8_t x = 0;
    for (size_t i = 0; i < n; ++i) x ^= payload[i];
    return x;
  }
  // Sum8
  uint8_t s = 0;
  for (size_t i = 0; i < n; ++i) s = uint8_t(s + payload[i]);
  return s;
}

void PanelProtocol::feedByte(uint8_t byte, uint8_t channel) {
  // Handle confirmed ack outside framing (FUN_5000_3876 checks raw data for '@').
  if (isAckByte(byte)) noteDataRead(byte);

  if (m_cfg.wireFormat == WireFormat::Mpc3000Panel) {
    feedByteRawMpc3000(byte, channel);
    return;
  }

  if (!m_inFrame) {
    if (byte == m_cfg.sof) {
      m_inFrame = true;
      m_channel = channel;
      m_buf.clear();
    }
    return;
  }

  if (byte == m_cfg.eof) {
    PanelFrame f;
    f.channel = m_channel;
    if (m_cfg.checksum != ChecksumMode::None && !m_buf.empty()) {
      f.checksum = m_buf.back();
      f.payload.assign(m_buf.begin(), m_buf.end() - 1);
      f.checksumOk = computeChecksum(f.payload.data(), f.payload.size()) == f.checksum;
    } else {
      f.payload = m_buf;
      f.checksum = 0;
      f.checksumOk = true;
    }
    m_frames.push_back(std::move(f));
    m_inFrame = false;
    m_buf.clear();
    return;
  }

  if (m_buf.size() < m_cfg.maxPayload + 1) m_buf.push_back(byte);
  else {
    // Overflow: drop frame.
    m_inFrame = false;
    m_buf.clear();
  }
}

std::optional<EngineCommand> PanelBridge::toEngineCommand(const PanelEvent& ev, int padBase) {
  if (ev.type == PanelEventType::PadDown) {
    EngineCommand cmd;
    cmd.type = CommandType::TriggerPad;
    cmd.pad = std::clamp(padBase + ev.id, 0, 63);
    cmd.velocity = std::clamp<int>(ev.value, 1, 127);
    return cmd;
  }
  if (ev.type == PanelEventType::PadUp) {
    EngineCommand cmd;
    cmd.type = CommandType::ReleasePad;
    cmd.pad = std::clamp(padBase + ev.id, 0, 63);
    return cmd;
  }
  return std::nullopt;
}

void PanelProtocol::feedByteRawMpc3000(uint8_t byte, uint8_t channel) {
  // RE: 5000:F1E1 dispatcher (DS=8010). Idle state 0x119.
  // First byte -> [69DC]/m_rawStatus. Dispatch:
  //   0x90/0xA0/0xB0/0xE0 -> 2-byte command states (conservative: emit RawFrame)
  //   <0x10               -> pad-note state 0x172 (2nd byte: 0=off, nonzero=on)
  //   >=0x10              -> generic 2-byte state 0x2CB (conservative: emit RawFrame)
  // Sub-state handlers beyond 2nd byte are outside dumped block; treat conservatively.
  auto emit = [&](uint8_t type, uint8_t d1, uint8_t d2, uint8_t d3) {
    PanelFrame f;
    f.channel = m_rawChannel;
    f.payload = {type, d1, d2, d3};
    f.checksum = 0;
    f.checksumOk = true;
    m_frames.push_back(std::move(f));
    m_rawState = 0x0119;
  };

  if (m_rawState == 0x0119) {
    m_rawChannel = channel;
    m_rawStatus = byte;
    m_rawData1 = m_rawData2 = m_rawData3 = 0;
    if (byte < 0x10) {
      m_rawState = 0x0172; // pad-note: await 2nd byte
    } else if (byte == 0x90 || byte == 0xA0 || byte == 0xB0 || byte == 0xE0) {
      // Known 2-byte command prefixes (5F1E1 dispatch) - conservative.
      m_rawState = 0x0144;
    } else {
      m_rawState = 0x02CB; // generic 2-byte command
    }
    return;
  }

  // Second byte for all currently-modeled states.
  if (m_rawState == 0x0172) {
    m_rawData1 = m_rawStatus; // pad nibble/index (xlat unresolved; preserve raw)
    m_rawData2 = byte;        // velocity / 0=off
    if (byte == 0) emit(0x01, m_rawData1, 0, 0);
    else emit(0x02, m_rawData1, m_rawData2, 0);
    return;
  }

  // 0x144/0x275/0x259/0x465/0x2CB and other 2-byte command states: conservative.
  m_rawData1 = byte;
  emit(0x10, m_rawStatus, m_rawData1, 0);
}

void PanelProtocol::feedBytes(const uint8_t* data, size_t n, uint8_t channel) {
  if (!data) return;
  for (size_t i = 0; i < n; ++i) feedByte(data[i], channel);
}

std::vector<PanelFrame> PanelProtocol::drainFrames() {
  std::vector<PanelFrame> out;
  out.swap(m_frames);
  return out;
}

std::vector<uint8_t> PanelProtocol::encodeFrame(const uint8_t* payload, size_t n) const {
  std::vector<uint8_t> out;
  out.reserve(n + 3);
  out.push_back(m_cfg.sof);
  for (size_t i = 0; i < n; ++i) out.push_back(payload[i]);
  if (m_cfg.checksum != ChecksumMode::None) out.push_back(computeChecksum(payload, n));
  out.push_back(m_cfg.eof);
  return out;
}

std::vector<PanelEvent> PanelProtocol::decodeEvents(const PanelFrame& frame) const {
  std::vector<PanelEvent> out;
  if (frame.payload.empty()) return out;

  // Raw Mpc3000Panel parser output (5F1E1 partial RE): [type,d1,d2,d3]
  // type 0x01=pad off, 0x02=pad on, 0x10=generic 2-byte cmd.
  if (m_cfg.wireFormat == WireFormat::Mpc3000Panel && frame.payload.size() == 4) {
    const uint8_t t = frame.payload[0];
    if (t == 0x01 || t == 0x02) {
      PanelEvent ev;
      ev.type = (t == 0x02 && frame.payload[2] != 0) ? PanelEventType::PadDown : PanelEventType::PadUp;
      ev.channel = frame.channel;
      ev.id = frame.payload[1];       // raw pad nibble/index (table lookup unresolved)
      ev.value = frame.payload[2];    // velocity
      ev.raw = frame.payload;
      out.push_back(std::move(ev));
      return out;
    }
    if (t == 0x10) {
      PanelEvent ev;
      ev.type = PanelEventType::RawFrame;
      ev.channel = frame.channel;
      ev.id = frame.payload[1];
      ev.value = frame.payload[2];
      ev.raw = frame.payload;
      out.push_back(std::move(ev));
      return out;
    }
  }

  // Conservative mapping for the bridge's explicit host-event encoding:
  // [type, id, value_lo, value_hi]
  if (frame.payload.size() == 4) {
    PanelEvent ev = PanelBridge::decodeHostEvent(frame.payload, frame.channel);
    if (ev.type != PanelEventType::Unknown) {
      ev.raw = frame.payload;
      out.push_back(std::move(ev));
      return out;
    }
  }

  // 6AC queue message form (RE-derived): [80,note,40] or [90,note,vel,pressure]
  // Only in raw panel mode to avoid colliding with host-event framing.
  if (m_cfg.wireFormat == WireFormat::Mpc3000Panel) {
    PanelEvent ev;
    if (PanelBridge::decode6ACToPanelEvent(frame.payload.data(), frame.payload.size(), ev)) {
      ev.channel = frame.channel;
      out.push_back(std::move(ev));
      return out;
    }
  }

  PanelEvent raw;
  raw.type = PanelEventType::RawFrame;
  raw.channel = frame.channel;
  raw.raw = frame.payload;
  raw.value = frame.checksumOk ? 1 : 0;
  out.push_back(std::move(raw));
  return out;
}

std::vector<PanelEvent> PanelProtocol::decodeEventsFromRx(uint8_t /*channel*/) {
  std::vector<PanelEvent> out;
  auto frames = drainFrames();
  for (const auto& f : frames) {
    auto evs = decodeEvents(f);
    for (auto& e : evs) out.push_back(std::move(e));
  }
  return out;
}

void PanelProtocol::noteStatusRead(uint8_t statusByte) {
  ++m_ack.polls;
  (void)statusRxReady(statusByte);
}

void PanelProtocol::noteDataRead(uint8_t dataByte) {
  m_ack.lastRx = dataByte;
  if (m_ack.commandSent && isAckByte(dataByte)) m_ack.ackSeen = true;
}

// ---------------------------------------------------------------------------
// PanelBridge
// ---------------------------------------------------------------------------

std::vector<uint8_t> PanelBridge::encodeHostEvent(const PanelEvent& ev) {
  const uint16_t v = static_cast<uint16_t>(ev.value);
  return {static_cast<uint8_t>(ev.type), ev.id, uint8_t(v & 0xFF), uint8_t((v >> 8) & 0xFF)};
}

PanelEvent PanelBridge::decodeHostEvent(const std::vector<uint8_t>& payload, uint8_t channel) {
  PanelEvent ev;
  ev.channel = channel;
  if (payload.size() < 4) return ev;
  const uint8_t t = payload[0];
  if (t < static_cast<uint8_t>(PanelEventType::Unknown) || t > static_cast<uint8_t>(PanelEventType::RawFrame)) {
    return ev;
  }
  ev.type = static_cast<PanelEventType>(t);
  ev.id = payload[1];
  ev.value = int16_t(uint16_t(payload[2]) | (uint16_t(payload[3]) << 8));
  return ev;
}

std::vector<uint8_t> PanelBridge::encodeHostFrame(const PanelEvent& ev) const {
  if (!m_protocol) return {};
  return m_protocol->encodeFrame(encodeHostEvent(ev));
}

std::vector<PanelEvent> PanelBridge::decodeFrames(const std::vector<PanelFrame>& frames) const {
  std::vector<PanelEvent> out;
  if (!m_protocol) return out;
  for (const auto& f : frames) {
    auto evs = m_protocol->decodeEvents(f);
    for (auto& e : evs) out.push_back(std::move(e));
  }
  return out;
}

void PanelBridge::applyEventToLatch(const PanelEvent& ev) {
  switch (ev.type) {
    case PanelEventType::PadDown: {
      const int p = std::clamp<int>(ev.id, 0, 63);
      m_latch.padVelocity[size_t(p)] = uint8_t(std::clamp<int>(ev.value, 0, 127));
      break;
    }
    case PanelEventType::PadUp: {
      const int p = std::clamp<int>(ev.id, 0, 63);
      m_latch.padVelocity[size_t(p)] = 0;
      break;
    }
    case PanelEventType::ButtonDown:
    case PanelEventType::ButtonUp: {
      const int id = std::clamp<int>(ev.id, 0, 63);
      const int row = id / 8;
      const int bit = id % 8;
      const uint8_t mask = uint8_t(1u << bit);
      if (ev.type == PanelEventType::ButtonDown) m_latch.keyMatrix[size_t(row)] |= mask;
      else m_latch.keyMatrix[size_t(row)] &= uint8_t(~mask);
      break;
    }
    case PanelEventType::EncoderDelta: {
      const int e = std::clamp<int>(ev.id, 0, 3);
      int v = int(m_latch.encoderDelta[size_t(e)]) + int(ev.value);
      m_latch.encoderDelta[size_t(e)] = int16_t(std::clamp(v, -32768, 32767));
      break;
    }
    case PanelEventType::Slider: {
      const int s = std::clamp<int>(ev.id, 0, 7);
      m_latch.slider[size_t(s)] = uint8_t(std::clamp<int>(ev.value, 0, 127));
      break;
    }
    default:
      break;
  }
}

std::vector<uint8_t> PanelBridge::encodeLatchSnapshot() const {
  // Synthetic snapshot payload: [pads(64), keys(8), encoders(8), sliders(8)]
  std::vector<uint8_t> out;
  out.reserve(64 + 8 + 8 + 8);
  out.insert(out.end(), m_latch.padVelocity.begin(), m_latch.padVelocity.end());
  out.insert(out.end(), m_latch.keyMatrix.begin(), m_latch.keyMatrix.end());
  for (int16_t d : m_latch.encoderDelta) {
    uint16_t u = static_cast<uint16_t>(d);
    out.push_back(uint8_t(u & 0xFF));
    out.push_back(uint8_t((u >> 8) & 0xFF));
  }
  out.insert(out.end(), m_latch.slider.begin(), m_latch.slider.end());
  return out;
}

PanelBridge::SixACPayload PanelBridge::encodePadAs6AC(uint8_t padNote, uint8_t velocity) {
  // RE-derived synthetic mapping (identity xlat). Real 8010:0004/0053 tables are runtime RAM.
  SixACPayload p{};
  if (velocity == 0) {
    p.bytes[0] = 0x80;
    p.bytes[1] = padNote;
    p.bytes[2] = 0x40;
    p.len = 3;
  } else {
    p.bytes[0] = 0x90;
    p.bytes[1] = padNote;
    p.bytes[2] = uint8_t(std::clamp<int>(velocity, 1, 127));
    p.bytes[3] = 0x40; // pressure/derived placeholder
    p.len = 4;
  }
  return p;
}

bool PanelBridge::decode6ACToPanelEvent(const uint8_t* data, size_t len, PanelEvent& out) {
  if (!data || len < 3) return false;
  const uint8_t status = data[0];
  // RE: vel==0 short pad -> [80,note,40]; 0x90 idle frame -> [90,b1,b2]; <0x10 4-byte note events.
  if (status == 0x80) {
    out.type = PanelEventType::PadUp;
    out.id = data[1];
    out.value = 0;
    out.channel = 0;
    out.raw.assign(data, data + len);
    return true;
  }
  if (status == 0x90) {
    out.type = PanelEventType::PadDown;
    out.id = data[1];
    out.value = data[2];
    out.channel = 0;
    out.raw.assign(data, data + len);
    return true;
  }
  if (status < 0x10 && len >= 4) {
    out.type = (data[2] == 0) ? PanelEventType::PadUp : PanelEventType::PadDown;
    out.id = data[1];
    out.value = data[2];
    out.channel = 0;
    out.raw.assign(data, data + len);
    return true;
  }
  return false;
}

} // namespace mpc3000
