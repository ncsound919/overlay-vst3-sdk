#include "mpc3000/peripherals.h"

#include "mpc3000/memory_map.h"

#include <algorithm>

namespace mpc3000 {

// ---------------------------------------------------------------------------
// PeripheralBus
// ---------------------------------------------------------------------------

void PeripheralBus::addReadHandler(uint16_t base, uint16_t end, ReadFn fn) {
  m_reads.push_back({base, end, std::move(fn)});
}

void PeripheralBus::addWriteHandler(uint16_t base, uint16_t end, WriteFn fn) {
  m_writes.push_back({base, end, std::move(fn)});
}

uint16_t PeripheralBus::read(uint16_t port, uint8_t size) {
  uint16_t value = m_openBus;
  for (const auto& r : m_reads) {
    if (port >= r.base && port <= r.end) {
      value = r.fn(port, size);
      break;
    }
  }
  if (m_logEnabled) m_log.push_back({false, port, value, size});
  return value;
}

void PeripheralBus::write(uint16_t port, uint16_t value, uint8_t size) {
  for (const auto& w : m_writes) {
    if (port >= w.base && port <= w.end) {
      w.fn(port, value, size);
      break;
    }
  }
  if (m_logEnabled) m_log.push_back({true, port, value, size});
}

// ---------------------------------------------------------------------------
// HD61830 LCD
// ---------------------------------------------------------------------------

void Hd61830Lcd::reset() {
  m_status = 0x00;
  m_lastCommand = 0;
  m_lastData = 0;
  m_busyCycles = 0;
  m_cmdLog.clear();
  m_dataLog.clear();
  m_ioLog.clear();
  m_ir = 0;
  m_mcr = 0;
  m_hp = 6;
  m_vp = 1;
  m_hn = 0;
  m_nx = 0;
  m_cp = 0;
  m_dsa = 0;
  m_cac = 0;
  std::fill(m_vram.begin(), m_vram.end(), 0);
  std::fill(m_fb.begin(), m_fb.end(), 0);
  m_vramWrites = 0;
}

uint16_t Hd61830Lcd::read(uint16_t port, uint8_t /*size*/) {
  if (port == kCtrlPort) {
    // Bit 7 busy; other bits return 0 in this stub.
    uint8_t s = m_status;
    if (m_busyCycles > 0) {
      s |= 0x80;
      --m_busyCycles;
      if (m_busyCycles == 0) m_status &= uint8_t(~0x80);
    }
    return s;
  }
  if (port == kDataPort) {
    const uint8_t data = m_vram[m_cac];
    ++m_cac;
    return data;
  }
  return 0xFF;
}

void Hd61830Lcd::write(uint16_t port, uint16_t value, uint8_t /*size*/) {
  const uint8_t b = uint8_t(value & 0xFF);
  if (port == kCtrlPort) {
    m_lastCommand = b;
    m_cmdLog.push_back(b);
    m_ioLog.push_back({true, b});
    m_ir = b;
    m_status |= 0x80;
    if (m_busyCycles == 0) m_busyCycles = 1;
  } else if (port == kDataPort) {
    m_lastData = b;
    m_dataLog.push_back(b);
    m_ioLog.push_back({false, b});
    decodeData(b);
    m_status |= 0x80;
    if (m_busyCycles == 0) m_busyCycles = 1;
  }
}

void Hd61830Lcd::decodeData(uint8_t data) {
  enum {
    INSTRUCTION_MODE_CONTROL = 0x00,
    INSTRUCTION_CHARACTER_PITCH = 0x01,
    INSTRUCTION_NUMBER_OF_CHARACTERS = 0x02,
    INSTRUCTION_NUMBER_OF_TIME_DIVISIONS = 0x03,
    INSTRUCTION_CURSOR_POSITION = 0x04,
    INSTRUCTION_DISPLAY_START_LOW = 0x05,
    INSTRUCTION_DISPLAY_START_HIGH = 0x06,
    INSTRUCTION_CURSOR_ADDRESS_LOW = 0x07,
    INSTRUCTION_CURSOR_ADDRESS_HIGH = 0x08,
    INSTRUCTION_DISPLAY_DATA_WRITE = 0x09,
    INSTRUCTION_CLEAR_BIT = 0x0A,
    INSTRUCTION_SET_BIT = 0x0B,
  };

  switch (m_ir) {
    case INSTRUCTION_MODE_CONTROL:
      m_mcr = data;
      break;
    case INSTRUCTION_CHARACTER_PITCH:
      m_hp = uint8_t((data & 0x07) + 1);
      m_vp = uint8_t((data >> 4) + 1);
      break;
    case INSTRUCTION_NUMBER_OF_CHARACTERS:
      m_hn = uint8_t((data & 0x7f) + 1);
      if ((m_hn % 2) != 0) ++m_hn;
      break;
    case INSTRUCTION_NUMBER_OF_TIME_DIVISIONS:
      m_nx = uint8_t((data & 0x7f) + 1);
      break;
    case INSTRUCTION_CURSOR_POSITION:
      m_cp = uint8_t((data & 0x0f) + 1);
      break;
    case INSTRUCTION_DISPLAY_START_LOW:
      m_dsa = uint16_t((m_dsa & 0xFF00u) | data);
      break;
    case INSTRUCTION_DISPLAY_START_HIGH:
      m_dsa = uint16_t((uint16_t(data) << 8) | (m_dsa & 0x00FFu));
      break;
    case INSTRUCTION_CURSOR_ADDRESS_LOW:
      if ((m_cac & 0x0080u) && !(data & 0x80u)) {
        m_cac = uint16_t((((m_cac >> 8) + 1u) << 8) | data);
      } else {
        m_cac = uint16_t((m_cac & 0xFF00u) | data);
      }
      break;
    case INSTRUCTION_CURSOR_ADDRESS_HIGH:
      m_cac = uint16_t((uint16_t(data) << 8) | (m_cac & 0x00FFu));
      break;
    case INSTRUCTION_DISPLAY_DATA_WRITE:
    // LC7981 extension: the MPC3000 firmware fills the screen with 0x20
    // using instruction 0x0C, which MAME's HD61830 switch leaves undefined.
    case 0x0C:
      m_vram[m_cac] = data;
      ++m_cac;
      ++m_vramWrites;
      break;
    case INSTRUCTION_CLEAR_BIT: {
      const int bit = data & 0x07;
      m_vram[m_cac] &= uint8_t(~(1u << bit));
      ++m_cac;
      ++m_vramWrites;
      break;
    }
    case INSTRUCTION_SET_BIT: {
      const int bit = data & 0x07;
      m_vram[m_cac] |= uint8_t(1u << bit);
      ++m_cac;
      ++m_vramWrites;
      break;
    }
    default:
      break;
  }
}

void Hd61830Lcd::drawScanline(int y, uint16_t& ra) {
  const int hn = m_hn ? m_hn : 60;
  const int hp = m_hp ? m_hp : 4;
  for (int sx = 0; sx < hn; sx += 2) {
    const uint8_t data1 = m_vram[ra++];
    const uint8_t data2 = m_vram[ra++];
    for (int x = 0; x < hp; ++x) {
      const int px = sx * hp + x;
      if (y >= 0 && y < kHeight && px >= 0 && px < kWidth)
        m_fb[size_t(y) * kWidth + px] = uint8_t((data1 >> x) & 1u);
      const int px2 = px + hp;
      if (y >= 0 && y < kHeight && px2 >= 0 && px2 < kWidth)
        m_fb[size_t(y) * kWidth + px2] = uint8_t((data2 >> x) & 1u);
    }
  }
}

void Hd61830Lcd::setCharRom(const uint8_t* data, size_t size) {
  if (!data || size == 0) { m_charRom.clear(); return; }
  m_charRom.assign(data, data + size);
}

void Hd61830Lcd::clearCharRom() { m_charRom.clear(); }

void Hd61830Lcd::drawChar(int x, int y, uint8_t md) {
  const int hp = m_hp ? m_hp : 6;
  const int vp = m_vp ? m_vp : 8;
  for (int cl = 0; cl < vp; ++cl) {
    uint16_t addr = 0;
    bool valid = false;
    if (md >= 0x20 && md < 0x80 && cl < 7) {
      addr = uint16_t((md - 0x20) * 7 + cl);
      valid = true;
    } else if (md >= 0xA0 && md < 0xE0 && cl < 7) {
      addr = uint16_t(96 * 7 + (md - 0xA0) * 7 + cl);
      valid = true;
    } else if (md >= 0xE0 && cl < 11) {
      addr = uint16_t(160 * 7 + (md - 0xE0) * 11 + cl);
      valid = true;
    }
    const uint8_t data = (valid && addr < m_charRom.size()) ? m_charRom[addr] : 0;
    for (int cr = 0; cr < hp && cr < 8; ++cr) {
      const int sx = x * hp + cr;
      const int sy = y * vp + cl;
      if (sx >= 0 && sx < kWidth && sy >= 0 && sy < kHeight)
        m_fb[size_t(sy) * kWidth + sx] = uint8_t((data >> cr) & 1u);
    }
  }
}

void Hd61830Lcd::updateText() {
  const int hn = m_hn ? m_hn : 40;
  const int rows = (m_nx && m_vp) ? (m_nx / m_vp) : 8;
  uint16_t rac1 = uint16_t(m_dsa & 0x0FFFu);
  uint16_t rac2 = uint16_t(rac1 + (rows * hn));
  for (int y = 0; y < rows; ++y) {
    for (int x = 0; x < hn; x += 2) {
      const uint8_t md1 = m_vram[rac1];
      const uint8_t md2 = m_vram[uint16_t(rac1 + 1u)];
      drawChar(x, y, md1);
      drawChar(x + 1, y, md2);
      const uint8_t md3 = m_vram[rac2];
      const uint8_t md4 = m_vram[uint16_t(rac2 + 1u)];
      drawChar(x, y + rows, md3);
      drawChar(x + 1, y + rows, md4);
      rac1 = uint16_t(rac1 + 2u);
      rac2 = uint16_t(rac2 + 2u);
    }
  }
}

void Hd61830Lcd::render() {
  std::fill(m_fb.begin(), m_fb.end(), 0);
  if (!(m_mcr & 0x20)) return; // display off
  if (m_mcr & 0x02) {
    // Graphics mode.
    const int nx = m_nx ? m_nx : 32;
    const int hn = m_hn ? m_hn : 60;
    uint16_t rac1 = m_dsa;
    uint16_t rac2 = uint16_t(rac1 + (nx * hn));
    for (int y = 0; y < nx; ++y) {
      drawScanline(y, rac1);
      drawScanline(y + nx, rac2);
    }
  } else {
    // Character mode (requires the HD61830 internal chargen ROM).
    updateText();
  }
}

uint8_t Hd61830Lcd::pixel(int x, int y) const {
  if (x < 0 || y < 0 || x >= kWidth || y >= kHeight) return 0;
  return m_fb[size_t(y) * kWidth + x];
}

size_t Hd61830Lcd::nonzeroPixels() const {
  size_t n = 0;
  for (uint8_t p : m_fb) n += (p != 0) ? 1u : 0u;
  return n;
}

uint32_t Hd61830Lcd::checksum() const {
  uint32_t h = 2166136261u;
  for (uint8_t p : m_fb) {
    h ^= p;
    h *= 16777619u;
  }
  return h;
}

void Hd61830Lcd::tick() {
  if (m_busyCycles > 0) {
    --m_busyCycles;
    if (m_busyCycles == 0) m_status &= uint8_t(~0x80);
  }
}

// ---------------------------------------------------------------------------
// TE7774 UART
// ---------------------------------------------------------------------------

uint8_t Te7774Channel::popRx() {
  if (rxHead >= rx.size()) return 0xFF;
  const uint8_t b = rx[rxHead++];
  if (rxHead > 64 && rxHead * 2 >= rx.size()) {
    rx.erase(rx.begin(), rx.begin() + ptrdiff_t(rxHead));
    rxHead = 0;
  }
  if (!rxReady()) status |= uint8_t(kStatusRxNotReady);
  return b;
}

void Te7774Channel::pushRx(uint8_t b) {
  rx.push_back(b);
  status &= uint8_t(~(kStatusRxNotReady));
}

void Te7774Channel::pushRx(const uint8_t* data, size_t n) {
  for (size_t i = 0; i < n; ++i) pushRx(data[i]);
}

void Te7774Uart::reset() {
  for (auto& ch : m_channels) {
    ch = Te7774Channel{};
    ch.status = uint8_t(Te7774Channel::kStatusTxReady | Te7774Channel::kStatusRxNotReady);
  }
}

int Te7774Uart::channelForPort(uint16_t port) const {
  if (port < kBase || port > kEnd) return -1;
  return int((port - kBase) / kRegsPerChannel);
}

int Te7774Uart::regForPort(uint16_t port) const {
  if (port < kBase || port > kEnd) return -1;
  return int((port - kBase) % kRegsPerChannel);
}

uint16_t Te7774Uart::read(uint16_t port, uint8_t /*size*/) {
  const int chIdx = channelForPort(port);
  const int reg = regForPort(port);
  if (chIdx < 0 || chIdx >= kChannels) return 0xFF;
  auto& ch = m_channels[(size_t)chIdx];
  auto computeStatus = [&]() -> uint8_t {
    uint8_t s = ch.status;
    // RxRdy is bit1 active-low (ROM: `test al,2; jne skip`). Bit 2 is the
    // shadow RX interrupt-enable bit and is not part of receive status.
    if (ch.rxReady()) s &= uint8_t(~(Te7774Channel::kStatusRxNotReady));
    else s |= uint8_t(Te7774Channel::kStatusRxNotReady);
    s |= Te7774Channel::kStatusTxReady;
    return s;
  };
  switch (reg) {
    case 0: // data (RE: 0xD0)
      return ch.popRx();
    case 1: // status (generic)
    case 2: // status/mode (RE-observed status read at 0xD2)
      return computeStatus();
    case 3:
    default:
      return ch.control;
  }
}

void Te7774Uart::write(uint16_t port, uint16_t value, uint8_t /*size*/) {
  const int chIdx = channelForPort(port);
  const int reg = regForPort(port);
  if (chIdx < 0 || chIdx >= kChannels) return;
  auto& ch = m_channels[(size_t)chIdx];
  const uint8_t b = uint8_t(value & 0xFF);
  switch (reg) {
    case 0:
      ch.tx.push_back(b);
      ch.status |= Te7774Channel::kStatusTxReady;
      break;
    case 1:
    case 2:
      ch.control = b;
      break;
    case 3:
    default:
      break;
  }
}

void Te7774Uart::injectRx(int channelIdx, uint8_t byte) {
  if (channelIdx < 0 || channelIdx >= kChannels) return;
  m_channels[(size_t)channelIdx].pushRx(byte);
}

void Te7774Uart::injectRx(int channelIdx, const uint8_t* data, size_t n) {
  if (channelIdx < 0 || channelIdx >= kChannels || !data) return;
  m_channels[(size_t)channelIdx].pushRx(data, n);
}

std::vector<uint8_t> Te7774Uart::drainTx(int channelIdx) {
  if (channelIdx < 0 || channelIdx >= kChannels) return {};
  auto& tx = m_channels[(size_t)channelIdx].tx;
  std::vector<uint8_t> out = tx;
  tx.clear();
  return out;
}

// ---------------------------------------------------------------------------
// I8255 PPI
// ---------------------------------------------------------------------------

void I8255Ppi::reset() {
  m_output = {};
  m_input = {0xFF, 0xFF, 0xFF, 0xFF};
  m_control = 0x9B; // mode-set, all data ports + PC halves input
  m_output[3] = m_control;
}

uint16_t I8255Ppi::read(uint16_t port, uint8_t /*size*/) {
  const uint8_t reg = uint8_t(port & 0x03);
  // Control readback (product/test convenience); data ports return output
  // latches on halves configured as outputs and pin/input latches on inputs.
  if (reg == 3) return m_control;
  const uint8_t ctrl = m_control;
  if (reg == 0) return uint8_t((ctrl & 0x10u) ? m_input[0] : m_output[0]); // PA
  if (reg == 1) return uint8_t((ctrl & 0x02u) ? m_input[1] : m_output[1]); // PB
  if (reg == 2) { // PC: independently configured halves
    uint8_t out = m_input[2];
    const uint8_t outputs = m_output[2];
    if (!(ctrl & 0x01u)) { out = uint8_t((out & 0xF0u) | (outputs & 0x0Fu)); } // C lower output
    if (!(ctrl & 0x08u)) { out = uint8_t((out & 0x0Fu) | (outputs & 0xF0u)); } // C upper output
    return out;
  }
  return m_input[reg];
}

void I8255Ppi::write(uint16_t port, uint16_t value, uint8_t /*size*/) {
  const uint8_t reg = uint8_t(port & 0x03);
  const uint8_t b = uint8_t(value & 0xFF);
  if (reg != 3) { m_output[reg] = b; return; }

  if (b & 0x80u) { // mode-set control word
    m_control = b;
    m_output[3] = b;
    return;
  }

  // BSR mode (D7=0): set/reset one port-C output bit. Bit D0 chooses value;
  // D3..D1 choose bit number. Hardware ignores BSR for input-configured bits.
  const int bit = (b >> 1) & 0x07;
  const bool outputConfigured = bit < 4
      ? ((m_control & 0x01u) == 0)
      : ((m_control & 0x08u) == 0);
  if (!outputConfigured) return;
  if (b & 0x01u) m_output[2] = uint8_t(m_output[2] | uint8_t(1u << bit));
  else m_output[2] = uint8_t(m_output[2] & uint8_t(~(1u << bit)));
}

// ---------------------------------------------------------------------------
// I8254 PIT
// ---------------------------------------------------------------------------

void I8254Pit::reset() {
  m_counter = {0xFFFF, 0xFFFF, 0xFFFF};
  m_reload = {0, 0, 0};
  m_control = {0, 0, 0};
  m_readHigh = {false, false, false};
  m_writeHigh = {false, false, false};
  m_outputLatched = {false, false, false};
  m_latchedCount = {0, 0, 0};
  m_lastControl = 0;
}

uint16_t I8254Pit::read(uint16_t port, uint8_t /*size*/) {
  const uint8_t reg = uint8_t(port & 0x03);
  if (reg > 2) return m_lastControl;
  const size_t i = reg;
  const uint8_t access = (m_control[i] >> 4) & 0x03; // 1=LSB,2=MSB,3=LSB+MSB
  const bool snapshot = m_outputLatched[i];
  const uint16_t value = snapshot ? m_latchedCount[i] : m_counter[i];
  const uint8_t lo = uint8_t(value & 0xFFu);
  const uint8_t hi = uint8_t((value >> 8) & 0xFFu);
  uint8_t out = lo;

  if (access == 2) { // MSB only
    out = hi;
    if (snapshot) m_outputLatched[i] = false;
  } else if (access == 3) { // LSB then MSB
    if (!m_readHigh[i]) { m_readHigh[i] = true; out = lo; }
    else { m_readHigh[i] = false; out = hi; if (snapshot) m_outputLatched[i] = false; }
  } else { // LSB-only; repeated low-byte reads
    if (snapshot) m_outputLatched[i] = false;
  }
  return out;
}

void I8254Pit::write(uint16_t port, uint16_t value, uint8_t /*size*/) {
  const uint8_t reg = uint8_t(port & 0x03);
  const uint8_t b = uint8_t(value & 0xFF);
  if (reg == 3) {
    m_lastControl = b;
    if ((b & 0xC0u) == 0xC0u) { // read-back command
      if (b & 0x10u) { // read count, not only status
        for (size_t i = 0; i < 3; ++i) {
          if (b & (1u << (i + 1))) {
            m_latchedCount[i] = m_counter[i];
            m_outputLatched[i] = true;
            m_readHigh[i] = false;
          }
        }
      }
      return;
    }

    const int ch = (b >> 6) & 0x03;
    if (ch >= 3) return;
    const size_t i = size_t(ch);
    const uint8_t access = (b >> 4) & 0x03;

    if (access == 0) { // counter-latch command: snapshot only; don't touch control
      m_latchedCount[i] = m_counter[i];
      m_outputLatched[i] = true;
      m_readHigh[i] = false;
      return;
    }

    m_control[i] = b;
    m_readHigh[i] = false;
    m_writeHigh[i] = false;
    return;
  }

  const size_t i = reg;
  const uint8_t rw = (m_control[i] >> 4) & 0x03;
  if (rw == 1) { // LSB only
    m_reload[i] = b;
    m_counter[i] = b;
  } else if (rw == 2) { // MSB only
    m_reload[i] = uint16_t(uint16_t(b) << 8);
    m_counter[i] = m_reload[i];
  } else if (rw == 3) { // LSB then MSB
    if (!m_writeHigh[i]) { m_reload[i] = (m_reload[i] & 0xFF00u) | b; m_writeHigh[i] = true; }
    else { m_reload[i] = uint16_t((m_reload[i] & 0x00FFu) | (uint16_t(b) << 8)); m_counter[i] = m_reload[i]; m_writeHigh[i] = false; }
  }
}

void I8254Pit::tick() {
  for (size_t i = 0; i < 3; ++i) {
    if (m_counter[i] == 0) m_counter[i] = m_reload[i];
    else --m_counter[i];
  }
}

// ---------------------------------------------------------------------------
// DSP port window
// ---------------------------------------------------------------------------

void DspPortWindow::reset() {
  m_readLatch.fill(0);
  m_latchSet.fill(false);
  m_lastWrite.fill(0);
  m_writes.clear();
  m_curChannel = 0;
  m_curRegister = 0;
  m_control = 0;
  m_key = 0;
  for (auto& r : m_regs) r.fill(0);
  m_voice.fill({});
  m_wave.clear();
}

void DspPortWindow::ensureWave(uint32_t wordAddr) {
  // 24-bit word addressing (32 MiB of 16-bit samples).
  constexpr uint32_t kMaxWords = 16u * 1024u * 1024u;
  const uint32_t need = (wordAddr < kMaxWords) ? wordAddr + 1u : kMaxWords;
  if (m_wave.size() < need) m_wave.resize(need, 0);
}

uint16_t DspPortWindow::waveWord(uint32_t wordAddr) const {
  return wordAddr < m_wave.size() ? m_wave[wordAddr] : 0;
}

void DspPortWindow::setWaveWord(uint32_t wordAddr, uint16_t data) {
  ensureWave(wordAddr);
  if (wordAddr < m_wave.size()) m_wave[wordAddr] = data;
}

void DspPortWindow::dmaWriteWord(uint16_t data) {
  VoiceState& v = m_voice[0];
  setWaveWord(v.start + v.pos, data);
  ++v.pos;
}

uint16_t DspPortWindow::dmaReadWord() {
  VoiceState& v = m_voice[0];
  const uint16_t data = waveWord(v.start + v.pos);
  ++v.pos;
  return data;
}

uint16_t DspPortWindow::read(uint16_t port, uint8_t /*size*/) {
  if (port < kBase || port > kEnd) return 0xFFFF;
  const size_t idx = size_t(port - kBase);
  if (m_latchSet[idx]) return m_readLatch[idx];
  return modelRead(port);
}

void DspPortWindow::write(uint16_t port, uint16_t value, uint8_t size) {
  if (port < kBase || port > kEnd) return;
  const size_t idx = size_t(port - kBase);
  m_lastWrite[idx] = value;
  m_writes.push_back({port, value, size});
  modelWrite(port, value, size);
}

void DspPortWindow::setReadLatch(uint16_t port, uint16_t value) {
  if (port < kBase || port > kEnd) return;
  const size_t idx = size_t(port - kBase);
  m_readLatch[idx] = value;
  m_latchSet[idx] = true;
}

uint16_t DspPortWindow::lastWrite(uint16_t port) const {
  if (port < kBase || port > kEnd) return 0;
  return m_lastWrite[size_t(port - kBase)];
}

uint16_t DspPortWindow::modelRead(uint16_t port) const {
  const uint16_t off = uint16_t(port - kBase);
  // Voice regs 0x02-0x07: 3 16-bit words, offset = (off-2)/2
  if (off >= 0x02 && off <= 0x07) {
    const uint16_t regOff = uint16_t((off - 2) / 2);
    const VoiceState& v = m_voice[m_curChannel & 31u];
    uint64_t reg = m_regs[m_curRegister & 15u][m_curChannel & 31u];
    switch (m_curRegister & 15u) {
      case 0: { // Start / current position readback (MAME L6028_Start)
        const uint32_t current_addr = v.start + v.pos;
        reg &= 0xfff0'0000'0000ULL;
        reg |= (uint64_t(current_addr) << 12);
        reg |= (v.frac & 0x0fff);
      } break;
      case 3:
        reg &= 0xffff'0000'ffffULL;
        reg |= (uint64_t(v.env_volume) << 16);
        break;
      case 5:
        reg &= 0xffff'0000'ffffULL;
        reg |= (uint64_t(v.flt_freq) << 16);
        break;
      default:
        break;
    }
    return uint16_t((reg >> (regOff * 16)) & 0xffff);
  }
  if (off == 0x08 || off == 0x09) return m_control;
  // Voice select readback not defined; return last latch/write default 0.
  return m_readLatch[size_t(off)];
}

void DspPortWindow::modelWrite(uint16_t port, uint16_t value, uint8_t /*size*/) {
  const uint16_t off = uint16_t(port - kBase);
  if (off <= 0x01) {
    // Voice select: lower byte channel, upper byte register.
    m_curChannel = uint8_t(value & 0x1f);
    m_curRegister = uint8_t((value >> 8) & 0x0f);
    return;
  }
  if (off >= 0x02 && off <= 0x07) {
    const uint16_t regOff = uint16_t((off - 2) / 2);
    const uint8_t ch = uint8_t(m_curChannel & 31u);
    const uint8_t rg = uint8_t(m_curRegister & 15u);
    static constexpr uint64_t kMask[3] = {0xffff'ffff'0000ULL, 0xffff'0000'ffffULL, 0x0000'ffff'ffffULL};
    m_regs[rg][ch] &= kMask[regOff];
    m_regs[rg][ch] |= (uint64_t(value) << (regOff * 16));
    VoiceState& v = m_voice[ch];
    if (rg == 0) { // Start
      v.start = uint32_t((m_regs[0][ch] >> 12) & 0x00ff'ffff);
      v.sample_type = uint8_t((m_regs[0][ch] >> 36) & 0x0f);
      v.pos = 0;
      v.frac = uint32_t(m_regs[0][ch] & 0x0fff);
      if (regOff == 2) m_regs[2][ch] = 0;
    } else if (rg == 1) { // End + pitch step
      v.end = uint32_t((m_regs[1][ch] >> 12) & 0x00ff'fff0);
      v.step = uint32_t(m_regs[1][ch] & 0xffff);
    } else if (rg == 2) { // Loop start
      v.loop_start = uint32_t((m_regs[2][ch] >> 12) & 0x00ff'ffff);
    } else if (rg == 3 && regOff == 0 && value == 0) {
      m_key &= ~(1u << ch);
    }
    return;
  }
  if (off == 0x08 || off == 0x09) {
    m_control = value;
    if (value & 0x0100) { // key-on current voice
      VoiceState& v = m_voice[m_curChannel & 31u];
      v.pos = 0;
      v.frac = 0;
      m_key |= 1u << (m_curChannel & 31u);
    }
    if ((value & 0x0040) && m_dmaStart) m_dmaStart();
    return;
  }
  if (off == 0x0A || off == 0x0B) {
    m_control = value;
    return;
  }
  if (off == 0x0C || off == 0x0D) {
    m_regs[m_curRegister & 15u][m_curChannel & 31u] = 0;
    return;
  }
  // Others: ignored for now.
}

// ---------------------------------------------------------------------------
// uPD72069 FDC stub
// ---------------------------------------------------------------------------

void Upd72069Fdc::reset() {
  m_command = 0;
  m_data = 0;
  m_irq = false;
}

uint16_t Upd72069Fdc::read(uint16_t port, uint8_t /*size*/) {
  switch (port) {
    case 0x00E8:
      if (m_irq) {
        m_irq = false;
        if (m_irqHandler) m_irqHandler(false);
      }
      return 0x00C0; // RQM + DIO set, BUSY clear (data available)
    case 0x00E9: return 0x0000; // data rate select
    case 0x00EA: return m_data; // data
    case 0x00EB: return 0x0000; // digital input
    default: return 0x0000;
  }
}

void Upd72069Fdc::write(uint16_t port, uint16_t value, uint8_t /*size*/) {
  switch (port) {
    case 0x00E8:
      m_command = uint8_t(value & 0xFF);
      // Command completion IRQ. The MPC3000 wires the FDC to IRQ3; the ROM's
      // seek/read-completion paths wait for the handler to set its done flag.
      if (m_command == 0x1E || m_command == 0x36 || m_command == 0x07 ||
          m_command == 0x08 || m_command == 0x0F) {
        m_irq = true;
        if (m_irqHandler) m_irqHandler(true);
      }
      break;
    case 0x00E9: break;
    case 0x00EA: m_data = uint8_t(value & 0xFF); break;
    case 0x00EB: break;
    default: break;
  }
}

// ---------------------------------------------------------------------------
// V53 internal ICU (8259-compatible)
// ---------------------------------------------------------------------------

void V53Icu8259::reset() {
  m_icw1 = 0;
  m_icw2 = 0x08;
  m_icw3 = 0;
  m_icw4 = 0x01;
  m_mask = 0xFF;
  m_irr = 0;
  m_isr = 0;
  m_ocw3 = 0;
  m_initStep = 0;
  m_readIsr = false;
}

uint16_t V53Icu8259::read(uint16_t port, uint8_t /*size*/) {
  // 8259 register mapping: A0=0 reads IRR/ISR (OCW3 selects which); A0=1
  // reads IMR. Reads at A0=0 are NOT masked/returned from the data port.
  if (port == kBase) return m_readIsr ? m_isr : m_irr;
  if (port == kBase + 1) return m_mask;
  return 0x00;
}

void V53Icu8259::write(uint16_t port, uint16_t value, uint8_t /*size*/) {
  const uint8_t data = uint8_t(value & 0xFF);
  if (port == kBase) writeCommand(data);
  else writeData(data);
}

void V53Icu8259::writeCommand(uint8_t data) {
  if (data & 0x10) { // ICW1
    m_icw1 = data;
    m_mask = 0x00;
    m_irr = 0;
    m_isr = 0;
    m_initStep = 1;
    return;
  }
  if (data & 0x08) { // OCW3
    m_ocw3 = data;
    if (data & 0x02) m_readIsr = (data & 0x01) != 0;
    return;
  }
  // OCW2: EOI
  if (data & 0x20) {
    if (data & 0x40) { // specific EOI
      const int irq = data & 0x07;
      m_isr &= uint8_t(~(1u << irq));
    } else { // non-specific EOI: clear highest ISR
      for (int i = 0; i < kIrqs; ++i) {
        if (m_isr & (1u << i)) { m_isr &= uint8_t(~(1u << i)); break; }
      }
    }
  }
}

void V53Icu8259::writeData(uint8_t data) {
  if (m_initStep == 1) { // expect ICW2
    m_icw2 = data & 0xF8;
    const bool needIcw3 = (m_icw1 & 0x02u) == 0;  // SNGL=0 => cascade, read ICW3
    const bool needIcw4 = (m_icw1 & 0x01u) != 0;  // IC4=1 => read ICW4
    m_initStep = needIcw3 ? 2 : (needIcw4 ? 3 : 0);
    return;
  }
  if (m_initStep == 2) { // expect ICW3 (cascade connections)
    m_icw3 = data;
    m_initStep = ((m_icw1 & 0x01u) != 0) ? 3 : 0;  // IC4=1 => read ICW4
    return;
  }
  if (m_initStep == 3) { // expect ICW4
    m_icw4 = data;
    m_initStep = 0;
    return;
  }
  m_mask = data;
}

void V53Icu8259::setIrq(int irq, bool level) {
  if (irq < 0 || irq >= kIrqs) return;
  if (level) m_irr |= uint8_t(1u << irq);
  else m_irr &= uint8_t(~(1u << irq));
}

uint8_t V53Icu8259::ack() {
  const uint8_t pending = uint8_t(m_irr & uint8_t(~m_mask));
  if (!pending) return 0xFF;
  int irq = 0;
  while (irq < kIrqs && !(pending & (1u << irq))) ++irq;
  if (irq >= kIrqs) return 0xFF;
  m_irr &= uint8_t(~(1u << irq));
  m_isr |= uint8_t(1u << irq);
  return uint8_t(m_icw2 + irq);
}

// ---------------------------------------------------------------------------
// V53 internal TCU (8254-compatible, rate-generator modes)
// ---------------------------------------------------------------------------

void V53Tcu8254::reset() {
  for (auto& c : m_counters) c = Counter{};
  m_frac = 0;
}

uint16_t V53Tcu8254::read(uint16_t port, uint8_t /*size*/) {
  const int idx = int(port - kBase);
  if (idx < 0 || idx >= 3) return 0x00;
  Counter& c = m_counters[size_t(idx)];
  const uint8_t access = (c.control >> 4) & 0x03;  // 1=LSB, 2=MSB, 3=LSB+MSB
  const bool snapshot = c.latched;
  const uint32_t value = snapshot ? c.latchedCount : c.count;
  const uint8_t lo = uint8_t(value & 0xFFu);
  const uint8_t hi = uint8_t((value >> 8) & 0xFFu);
  uint8_t out = lo;

  if (access == 2) { // MSB only
    out = hi;
    if (snapshot) c.latched = false;
  } else if (access == 3) { // LSB then MSB
    if (!c.readHigh) {
      out = lo;
      c.readHigh = true;
    } else {
      out = hi;
      c.readHigh = false;
      if (snapshot) c.latched = false;
    }
  } else { // LSB only (and unprogrammed access-0): repeated low-byte reads
    out = lo;
    if (snapshot) c.latched = false;
  }
  return out;
}

void V53Tcu8254::write(uint16_t port, uint16_t value, uint8_t /*size*/) {
  const int idx = int(port - kBase);
  if (idx == 3) { writeControl(uint8_t(value & 0xFF)); return; }
  if (idx >= 0 && idx < 3) writeCounter(idx, uint8_t(value & 0xFF));
}

void V53Tcu8254::writeControl(uint8_t data) {
  if ((data & 0xC0) == 0xC0) {
    // Read-back command: bits 3..1 select the counters whose current count is
    // latched. Its counter field is 0b11, so it must be handled before the
    // counter decode below (which would reject it).
    for (int i = 0; i < 3; ++i) {
      if (data & (1u << (i + 1))) {
        Counter& c = m_counters[size_t(i)];
        c.latchedCount = c.count;
        c.latched = true;
        c.readHigh = false;
      }
    }
    return;
  }
  const int idx = (data >> 6) & 0x03;
  if (idx >= 3) return;
  const uint8_t access = (data >> 4) & 0x03;

  // Counter-latch command (access field 00): snapshot only; leave m_control,
  // reload, count, write phase, and output-latch state otherwise untouched.
  if (access == 0) {
    Counter& c = m_counters[size_t(idx)];
    c.latchedCount = c.count;
    c.latched = true;
    c.readHigh = false;
    return;
  }

  Counter& c = m_counters[size_t(idx)];
  c.control = data;
  c.readHigh = false;
  c.writeHigh = false;

  // The 8254 read-back command is checked above; normal latch commands return
  // before reaching this point. Only reload-programming commands land here.
}

void V53Tcu8254::writeCounter(int idx, uint8_t data) {
  Counter& c = m_counters[size_t(idx)];
  const uint8_t access = (c.control >> 4) & 0x03;
  auto commitReload = [&]() {
    c.count = c.reload ? uint32_t(c.reload) : 0x10000u;
    c.active = true;
  };

  if (access == 1) { // LSB only
    c.reload = data;
    commitReload();
  } else if (access == 2) { // MSB only
    c.reload = uint16_t(uint16_t(data) << 8);
    commitReload();
  } else if (access == 3) { // LSB then MSB
    if (!c.writeHigh) {
      c.pendingLow = data;
      c.writeHigh = true;
    } else {
      c.reload = uint16_t(c.pendingLow | (uint16_t(data) << 8));
      commitReload();
      c.writeHigh = false;
    }
  }
}

void V53Tcu8254::tick(uint64_t cpuCycles) {
  // TCLK 4 MHz against a 16 MHz CPU slice.
  const uint64_t total = m_frac + cpuCycles * kTclkHz;
  const uint64_t ticks = total / kCpuHz;
  m_frac = total % kCpuHz;
  if (!ticks) return;

  for (size_t i = 0; i < m_counters.size(); ++i) {
    Counter& c = m_counters[i];
    if (!c.active) continue;
    const uint64_t period = c.reload ? uint64_t(c.reload) : 0x10000u;
    const uint64_t phase = c.count ? uint64_t(c.count) : period;
    // Number of underflows in this slice (mode 2 rate generator).
    if (ticks >= phase) {
      const uint64_t rem = ticks - phase;
      c.count = uint32_t(period - (rem % period));
      if (c.count == 0) c.count = uint32_t(period);
      c.irq = true;
    } else {
      c.count = uint32_t(phase - ticks);
    }
  }
}

bool V53Tcu8254::takeIrq(int counterIdx) {
  if (counterIdx < 0 || counterIdx >= 3) return false;
  Counter& c = m_counters[size_t(counterIdx)];
  const bool pending = c.irq;
  c.irq = false;
  return pending;
}

// ---------------------------------------------------------------------------
// Mpc3000PeripheralSet
// ---------------------------------------------------------------------------

void Mpc3000PeripheralSet::installDefaults() {
  // Board DSP wave-DMA control window at ports 0xC000-0xC00F (distinct from
  // the TE7774 UART at 0x00C0-0x00DF). Firmware layout:
  //   0xC002 = word count - 1, 0xC004/0xC006 = 20-bit source address,
  //   0xC00B bit 3 = transfer complete.
  bus.addReadHandler(0xC000, 0xC00F, [this](uint16_t p, uint8_t) -> uint16_t {
    if (p == 0xC00B) return uint16_t(m_dmaComplete ? 0x0008u : 0x0000u);
    return 0x0000u;
  });
  bus.addWriteHandler(0xC000, 0xC00F, [this](uint16_t p, uint16_t v, uint8_t) {
    dmaRegs[size_t(p - 0xC000)] = v;
  });
  dsp.setDmaStartHandler([this]() { performDspDma(); });

  bus.addReadHandler(IO_LCD_DATA, IO_LCD_CTRL, [this](uint16_t p, uint8_t s) { return lcd.read(p, s); });
  bus.addWriteHandler(IO_LCD_DATA, IO_LCD_CTRL, [this](uint16_t p, uint16_t v, uint8_t s) { lcd.write(p, v, s); });

  bus.addReadHandler(IO_SIO0_BASE, IO_SIO0_BASE + 0x1F, [this](uint16_t p, uint8_t s) { return uart.read(p, s); });
  bus.addWriteHandler(IO_SIO0_BASE, IO_SIO0_BASE + 0x1F, [this](uint16_t p, uint16_t v, uint8_t s) { uart.write(p, v, s); });

  bus.addReadHandler(IO_DIOEXP_BASE, IO_DIOEXP_BASE + 0x07, [this](uint16_t p, uint8_t s) { return ppi1.read(p, s); });
  bus.addWriteHandler(IO_DIOEXP_BASE, IO_DIOEXP_BASE + 0x07, [this](uint16_t p, uint16_t v, uint8_t s) { ppi1.write(p, v, s); });

  bus.addReadHandler(IO_ADCEXP_BASE, IO_ADCEXP_BASE + 0x07, [this](uint16_t p, uint8_t s) { return ppi2.read(p, s); });
  bus.addWriteHandler(IO_ADCEXP_BASE, IO_ADCEXP_BASE + 0x07, [this](uint16_t p, uint16_t v, uint8_t s) { ppi2.write(p, v, s); });

  bus.addReadHandler(V53Icu8259::kBase, V53Icu8259::kEnd, [this](uint16_t p, uint8_t s) { return icu.read(p, s); });
  bus.addWriteHandler(V53Icu8259::kBase, V53Icu8259::kEnd, [this](uint16_t p, uint16_t v, uint8_t s) { icu.write(p, v, s); });
  bus.addReadHandler(V53Tcu8254::kBase, V53Tcu8254::kEnd, [this](uint16_t p, uint8_t s) { return tcu.read(p, s); });
  bus.addWriteHandler(V53Tcu8254::kBase, V53Tcu8254::kEnd, [this](uint16_t p, uint16_t v, uint8_t s) { tcu.write(p, v, s); });

  bus.addReadHandler(Upd72069Fdc::kBase, Upd72069Fdc::kEnd, [this](uint16_t p, uint8_t s) { return fdc.read(p, s); });
  bus.addWriteHandler(Upd72069Fdc::kBase, Upd72069Fdc::kEnd, [this](uint16_t p, uint16_t v, uint8_t s) { fdc.write(p, v, s); });

  bus.addReadHandler(IO_PIT_BASE, IO_PIT_BASE + 0x07, [this](uint16_t p, uint8_t s) { return pit.read(p, s); });
  bus.addWriteHandler(IO_PIT_BASE, IO_PIT_BASE + 0x07, [this](uint16_t p, uint16_t v, uint8_t s) { pit.write(p, v, s); });

  bus.addReadHandler(IO_DSP_BASE, IO_DSP_END, [this](uint16_t p, uint8_t s) { return dsp.read(p, s); });
  bus.addWriteHandler(IO_DSP_BASE, IO_DSP_END, [this](uint16_t p, uint16_t v, uint8_t s) { dsp.write(p, v, s); });
}

void Mpc3000PeripheralSet::performDspDma() {
  if (!memoryReader) return;
  // C008 device control: bit 4 enables the DMAU (ROM writes 0x10 before
  // transfers; 0x14 also seen around rotational/disabled setup).
  if ((dmaRegs[8] & 0x0010u) == 0) return;
  // C00F channel mask: bit 3 masks channel 3 (1 = masked).
  if ((dmaRegs[0x0F] & 0x0008u) != 0) return;
  const uint32_t src = (uint32_t(dmaRegs[6] & 0x000Fu) << 16) | dmaRegs[4];
  const uint32_t count = uint32_t(dmaRegs[2]) + 1u;
  const uint32_t bounded = count > (1u << 20) ? (1u << 20) : count;
  for (uint32_t i = 0; i < bounded; ++i) {
    dsp.dmaWriteWord(memoryReader(src + 2u * i));
  }
  m_dmaComplete = true;
}

void Mpc3000PeripheralSet::tick(uint64_t cpuCycles) {
  tcu.tick(cpuCycles);
  for (int i = 0; i < 3; ++i) {
    if (tcu.takeIrq(i)) icu.setIrq(i, true);
  }
  // TE7774 RXRDY is level-driven: ch0-2 wire-OR to IRQ5, ch3 to IRQ7.
  icu.setIrq(5, uart.channel(0).rxReady() || uart.channel(1).rxReady() || uart.channel(2).rxReady());
  icu.setIrq(7, uart.channel(3).rxReady());
}

void Mpc3000PeripheralSet::reset() {
  bus.clearLog();
  lcd.reset();
  uart.reset();
  ppi1.reset();
  ppi2.reset();
  pit.reset();
  fdc.reset();
  icu.reset();
  tcu.reset();
  dsp.reset();
  dmaRegs.fill(0);
  m_dmaComplete = false;
}

} // namespace mpc3000
