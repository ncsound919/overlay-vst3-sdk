#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace mpc3000 {

// Port I/O bus for the NEC V53 system. Devices register handlers for port
// ranges; reads/writes fall back to an open-bus value and optional logger.
// The bus is single-threaded by design: drive it from the emulation thread.
class PeripheralBus {
public:
  using ReadFn = std::function<uint16_t(uint16_t port, uint8_t size)>;
  using WriteFn = std::function<void(uint16_t port, uint16_t value, uint8_t size)>;
  struct IoEvent {
    bool isWrite = false;
    uint16_t port = 0;
    uint16_t value = 0;
    uint8_t size = 0;
  };

  void addReadHandler(uint16_t base, uint16_t end, ReadFn fn);
  void addWriteHandler(uint16_t base, uint16_t end, WriteFn fn);

  uint16_t read(uint16_t port, uint8_t size = 1);
  void write(uint16_t port, uint16_t value, uint8_t size = 1);

  void setOpenBusValue(uint16_t v) { m_openBus = v; }
  uint16_t openBusValue() const { return m_openBus; }

  void setLogEnabled(bool enabled) { m_logEnabled = enabled; }
  bool logEnabled() const { return m_logEnabled; }
  const std::vector<IoEvent>& log() const { return m_log; }
  void clearLog() { m_log.clear(); }

private:
  struct ReadRange { uint16_t base = 0, end = 0; ReadFn fn; };
  struct WriteRange { uint16_t base = 0, end = 0; WriteFn fn; };

  std::vector<ReadRange> m_reads;
  std::vector<WriteRange> m_writes;
  std::vector<IoEvent> m_log;
  uint16_t m_openBus = 0xFFFF;
  bool m_logEnabled = false;
};

// HD61830 LCD controller stub. The real device is command/data at 0xE2/0xE0.
// We model busy polling (bit 7 clear = ready), command/data latches, and a
// small capture buffer for boot-trace verification.
class Hd61830Lcd {
public:
  static constexpr uint16_t kDataPort = 0x00E0;
  static constexpr uint16_t kCtrlPort = 0x00E2;

  void reset();
  uint16_t read(uint16_t port, uint8_t size);
  void write(uint16_t port, uint16_t value, uint8_t size);

  static constexpr int kWidth = 240;
  static constexpr int kHeight = 64;

  uint8_t status() const { return m_status; }
  uint8_t lastCommand() const { return m_lastCommand; }
  uint8_t lastData() const { return m_lastData; }
  const std::vector<uint8_t>& commandLog() const { return m_cmdLog; }
  const std::vector<uint8_t>& dataLog() const { return m_dataLog; }
  struct IoEvent { bool isControl; uint8_t value; };
  const std::vector<IoEvent>& ioLog() const { return m_ioLog; }
  uint8_t vramByte(uint16_t addr) const { return m_vram[addr]; }

  // Test/control hooks: busy countdown simulates controller settling time.
  void setBusyCycles(uint32_t cycles) { m_busyCycles = cycles; }
  void tick();

  // Optional HD61830 internal character-generator ROM (0x5C0 bytes).
  // Without it text mode renders blank; graphics mode is unaffected.
  void setCharRom(const uint8_t* data, size_t size);
  void clearCharRom();
  bool hasCharRom() const { return !m_charRom.empty(); }

  // HD61830 framebuffer (240x64, 1 byte per pixel).
  void render();
  const std::vector<uint8_t>& framebuffer() const { return m_fb; }
  uint8_t pixel(int x, int y) const;
  size_t nonzeroPixels() const;
  uint32_t checksum() const;
  uint8_t modeControl() const { return m_mcr; }
  uint8_t charPitchH() const { return m_hp; }
  uint8_t charPitchV() const { return m_vp; }
  uint8_t numChars() const { return m_hn; }
  uint8_t numDivisions() const { return m_nx; }
  uint16_t displayStart() const { return m_dsa; }
  uint16_t cursorAddress() const { return m_cac; }
  uint32_t vramWrites() const { return m_vramWrites; }

private:
  void decodeData(uint8_t data);
  void drawScanline(int y, uint16_t& ra);
  void drawChar(int x, int y, uint8_t md);
  void updateText();

  uint8_t m_status = 0x00; // bit 7 = busy
  uint8_t m_lastCommand = 0;
  uint8_t m_lastData = 0;
  uint32_t m_busyCycles = 0;
  std::vector<uint8_t> m_cmdLog;
  std::vector<uint8_t> m_dataLog;
  std::vector<IoEvent> m_ioLog;

  // Controller state (HD61830 instruction register and parameters).
  uint8_t m_ir = 0;   // instruction register
  uint8_t m_mcr = 0;  // mode control
  uint8_t m_hp = 6;   // horizontal pitch
  uint8_t m_vp = 1;   // vertical pitch
  uint8_t m_hn = 0;   // number of characters
  uint8_t m_nx = 0;   // number of time divisions
  uint8_t m_cp = 0;   // cursor position
  uint16_t m_dsa = 0; // display start address
  uint16_t m_cac = 0; // cursor address
  std::vector<uint8_t> m_vram = std::vector<uint8_t>(0x10000, 0);
  std::vector<uint8_t> m_fb = std::vector<uint8_t>(size_t(kWidth) * kHeight, 0);
  std::vector<uint8_t> m_charRom;
  uint32_t m_vramWrites = 0;
};

// TE7774 quad-UART skeleton. MPC3000 maps CS0-CS3 to 0xC0-0xDF.
//
// MAME cross-check (src/devices/machine/te7774.{h,cpp}): MAME models offset
// 0=data, 1=status, 2=control2, 3=control3; write 1=control1. MAME also notes
// "registers are complete guesses".
//
// ROM RE (V3.08): FUN_5000_3876/5F143 read D2/C2/CA and treat bit 1 (0x02, RxRDY
// active-low) clear as data ready, then read D0/C0/C8. Bit 2 (0x04) is shadow RX
// interrupt enable written to C6/CE/D6, not a status RxRDY bit. Reg 2 is status-like
// in observed ROM behavior; MAME guesses reg1=status, reg2=control2 - keep RE-aligned.
struct Te7774Channel {
  // TE7774 status (ROM + MAME): bit0 = TxRdy (active high),
  // bit1 = RxRdy (active low: 1 = empty, 0 = data available). ROM: test al,2.
  // Bit 0x04 is shadow RX interrupt enable in 8E51-54->C6/CE/D6, NOT status.
  static constexpr uint8_t kStatusTxReady = 0x01;
  static constexpr uint8_t kStatusRxNotReady = 0x02;

  std::vector<uint8_t> rx;
  size_t rxHead = 0;
  std::vector<uint8_t> tx;
  uint8_t status = kStatusTxReady | kStatusRxNotReady;
  uint8_t control = 0;

  bool rxReady() const { return rxHead < rx.size(); }
  uint8_t popRx();
  void pushRx(uint8_t b);
  void pushRx(const uint8_t* data, size_t n);
};

class Te7774Uart {
public:
  static constexpr uint16_t kBase = 0x00C0;
  static constexpr uint16_t kEnd = 0x00DF;
  static constexpr int kChannels = 4;
  static constexpr int kRegsPerChannel = 8; // 4 channels * 8 regs = 0xC0-0xDF

  void reset();
  uint16_t read(uint16_t port, uint8_t size);
  void write(uint16_t port, uint16_t value, uint8_t size);

  Te7774Channel& channel(int idx) { return m_channels[(size_t)idx]; }
  const Te7774Channel& channel(int idx) const { return m_channels[(size_t)idx]; }

  // Host-side helpers for panel bridge injection/capture.
  void injectRx(int channelIdx, uint8_t byte);
  void injectRx(int channelIdx, const uint8_t* data, size_t n);
  std::vector<uint8_t> drainTx(int channelIdx);

private:
  int channelForPort(uint16_t port) const;
  int regForPort(uint16_t port) const;
  std::array<Te7774Channel, kChannels> m_channels{};
};

// Intel 8255 PPI stub. Returns last written output latch for output ports and
// open-bus/input latch for input ports. Enough for boot-trace matching where
// firmware probes ports.
class I8255Ppi {
public:
  void reset();
  uint16_t read(uint16_t port, uint8_t size);
  void write(uint16_t port, uint16_t value, uint8_t size);

  void setInput(uint8_t reg, uint8_t value) { if (reg < 4) m_input[reg] = value; }
  uint8_t output(uint8_t reg) const { return reg < 4 ? m_output[reg] : 0; }
  uint8_t control() const { return m_control; }

private:
  std::array<uint8_t, 4> m_output{}; // A,B,C,(control mirror)
  std::array<uint8_t, 4> m_input{{0xFF, 0xFF, 0xFF, 0xFF}};
  uint8_t m_control = 0; // last mode-set control word
};

// Intel 8254 PIT stub. Models control word and counter latches minimally;
// tick() advances counters when enabled. Full mode behavior can be added as
// boot traces demand it.
class I8254Pit {
public:
  void reset();
  uint16_t read(uint16_t port, uint8_t size);
  void write(uint16_t port, uint16_t value, uint8_t size);
  void tick();

  uint16_t counter(int idx) const { return idx >= 0 && idx < 3 ? m_counter[(size_t)idx] : 0; }
  uint16_t reload(int idx) const { return idx >= 0 && idx < 3 ? m_reload[(size_t)idx] : 0; }

private:
  std::array<uint16_t, 3> m_counter{{0xFFFF, 0xFFFF, 0xFFFF}};
  std::array<uint16_t, 3> m_reload{{0, 0, 0}};
  std::array<uint8_t, 3> m_control{{0, 0, 0}};
  std::array<bool, 3> m_readHigh{{false, false, false}};
  std::array<bool, 3> m_writeHigh{{false, false, false}};
  std::array<bool, 3> m_outputLatched{{false, false, false}};
  std::array<uint16_t, 3> m_latchedCount{{0, 0, 0}};
  uint8_t m_lastControl = 0;
};

// DSP port window stub (0x60-0x6F). Captures writes and provides programmable
// read latches so boot code and panel-less tests can exercise DSP probing.
class DspPortWindow {
public:
  static constexpr uint16_t kBase = 0x0060;
  static constexpr uint16_t kEnd = 0x006F;
  struct IoEvent { uint16_t port = 0; uint16_t value = 0; uint8_t size = 0; };

  void reset();
  uint16_t read(uint16_t port, uint8_t size);
  void write(uint16_t port, uint16_t value, uint8_t size);

  void setReadLatch(uint16_t port, uint16_t value);
  uint16_t lastWrite(uint16_t port) const;
  const std::vector<IoEvent>& writes() const { return m_writes; }
  std::vector<IoEvent> drainWrites() {
    std::vector<IoEvent> out = std::move(m_writes);
    m_writes.clear();
    return out;
  }

  // L7A1045 wave-memory DMA. The DSP's data bus moves 16-bit words at
  // (voice0.start + voice0.pos), advancing voice 0's cursor (MAME L7A1045).
  void dmaWriteWord(uint16_t data);
  uint16_t dmaReadWord();
  uint16_t waveWord(uint32_t wordAddr) const;
  void setWaveWord(uint32_t wordAddr, uint16_t data);
  uint32_t dmaPosition() const { return m_voice[0].pos; }
  uint16_t controlWord() const { return m_control; }
  uint32_t keyMask() const { return m_key; }
  void setDmaStartHandler(std::function<void()> fn) { m_dmaStart = std::move(fn); }

private:
  static constexpr int kVoices = 32;
  static constexpr int kRegsPerVoice = 16;
  struct VoiceState {
    uint32_t start = 0;
    uint32_t end = 0;
    uint32_t loop_start = 0;
    uint32_t step = 0;
    uint32_t pos = 0;
    uint32_t frac = 0;
    uint8_t sample_type = 0;
    uint16_t env_volume = 0;
    uint16_t flt_freq = 0;
  };

  uint16_t modelRead(uint16_t port) const;
  void modelWrite(uint16_t port, uint16_t value, uint8_t size);

  std::array<uint16_t, 16> m_readLatch{};
  std::array<bool, 16> m_latchSet{};
  std::array<uint16_t, 16> m_lastWrite{};
  std::vector<IoEvent> m_writes;

  uint8_t m_curChannel = 0;
  uint8_t m_curRegister = 0;
  uint16_t m_control = 0;
  uint32_t m_key = 0;
  std::function<void()> m_dmaStart;
  std::array<std::array<uint64_t, kVoices>, kRegsPerVoice> m_regs{};
  std::array<VoiceState, kVoices> m_voice{};
  // Word-addressed wave memory, grown on demand up to the 24-bit DSP limit.
  std::vector<uint16_t> m_wave;
  void ensureWave(uint32_t wordAddr);
};

// uPD72069 floppy-controller stub. The ROM's drive-probe loop polls 0xE8 and
// waits for status bit 4 (BUSY) to clear. Model a command-ready controller with
// RQM set and BUSY clear; data reads return 0 (no disk inserted).
class Upd72069Fdc {
public:
  static constexpr uint16_t kBase = 0x00E8;
  static constexpr uint16_t kEnd = 0x00EB;

  void reset();
  uint16_t read(uint16_t port, uint8_t size);
  void write(uint16_t port, uint16_t value, uint8_t size);

  uint8_t lastCommand() const { return m_command; }
  bool interruptPending() const { return m_irq; }
  void clearInterrupt() { m_irq = false; }
  void setIrqHandler(std::function<void(bool)> fn) { m_irqHandler = std::move(fn); }

private:
  uint8_t m_command = 0;
  uint8_t m_data = 0;
  bool m_irq = false;
  std::function<void(bool)> m_irqHandler;
};

// V53 internal 8259-compatible ICU (ports 0xC010/0xC011 via OPHA=0xC0).
// IRQn maps to INT 0x08+n (ICW2=0x08), 8086 mode.
class V53Icu8259 {
public:
  static constexpr uint16_t kBase = 0xC010;
  static constexpr uint16_t kEnd = 0xC011;
  static constexpr int kIrqs = 8;

  void reset();
  uint16_t read(uint16_t port, uint8_t size);
  void write(uint16_t port, uint16_t value, uint8_t size);

  void setIrq(int irq, bool level);
  // Only unmasked requests can interrupt: a masked line stays in the IRR but
  // must not be reported as pending.
  bool pending() const { return (m_irr & uint8_t(~m_mask)) != 0; }
  // Acknowledge the highest-priority pending IRQ, move it to ISR, return vector.
  uint8_t ack();

  uint8_t mask() const { return m_mask; }
  uint8_t irr() const { return m_irr; }
  uint8_t isr() const { return m_isr; }

private:
  void writeCommand(uint8_t data);
  void writeData(uint8_t data);

  uint8_t m_icw1 = 0;
  uint8_t m_icw2 = 0x08;
  uint8_t m_icw3 = 0;
  uint8_t m_icw4 = 0x01;
  uint8_t m_mask = 0xFF;
  uint8_t m_irr = 0;
  uint8_t m_isr = 0;
  uint8_t m_ocw3 = 0;
  int m_initStep = 0; // 0 idle, 1 expect ICW2, 2 expect ICW3, 3 expect ICW4
  bool m_readIsr = false;
};

// V53 internal TCU (8254-compatible at ports 0xC030-0xC033).
// Clock is TCLK = 4 MHz; the CPU slice is 16 MHz, so advance by cycles/4.
class V53Tcu8254 {
public:
  static constexpr uint16_t kBase = 0xC030;
  static constexpr uint16_t kEnd = 0xC033;
  static constexpr uint64_t kTclkHz = 4'000'000;
  static constexpr uint64_t kCpuHz = 16'000'000;

  void reset();
  uint16_t read(uint16_t port, uint8_t size);
  void write(uint16_t port, uint16_t value, uint8_t size);

  void tick(uint64_t cpuCycles);
  bool takeIrq(int counter);
  uint16_t counter(int idx) const { return (idx >= 0 && idx < 3) ? uint16_t(m_counters[size_t(idx)].count) : 0; }
  uint16_t reload(int idx) const { return (idx >= 0 && idx < 3) ? m_counters[size_t(idx)].reload : 0; }

private:
  struct Counter {
    uint16_t reload = 0;
    uint32_t count = 0;          // 0x10000 is representable for reload-0 period
    uint32_t latchedCount = 0;   // snapshot taken by counter-latch/read-back
    uint8_t control = 0;
    bool latched = false;
    bool readHigh = false;   // LSB+MSB read phase
    bool writeHigh = false;  // LSB+MSB write phase
    uint8_t pendingLow = 0;
    bool irq = false;
    bool active = false;     // a reload has been committed
  };
  void writeControl(uint8_t data);
  void writeCounter(int idx, uint8_t data);

  std::array<Counter, 3> m_counters{};
  uint64_t m_frac = 0;
};

// Convenience bundle that wires the standard MPC3000 peripheral map onto a bus.
struct Mpc3000PeripheralSet {
  PeripheralBus bus;
  Hd61830Lcd lcd;
  Te7774Uart uart;
  I8255Ppi ppi1; // 0x80-0x87
  I8255Ppi ppi2; // 0xF8-0xFF
  I8254Pit pit;  // 0xF0-0xF7
  Upd72069Fdc fdc; // 0xE8-0xEB
  V53Icu8259 icu;   // 0xC010-0xC011 (V53 internal, OPHA=0xC0)
  V53Tcu8254 tcu;   // 0xC030-0xC033 (V53 internal)
  DspPortWindow dsp;

  void tick(uint64_t cpuCycles);
  bool irqPending() const { return icu.pending(); }
  uint8_t ackIrq() { return icu.ack(); }

  // Board-level DSP wave-DMA registers inferred from the MPC3000 firmware:
  //   0xC002 = word count - 1
  //   0xC004 = source address low 16
  //   0xC006 = source address bits 16-19 (plus mode bits)
  //   0xC00B bit 3 = transfer complete
  void setMemoryReader(std::function<uint16_t(uint32_t)> fn) { memoryReader = std::move(fn); }
  void performDspDma();
  uint16_t dmaRegister(int index) const { return (index >= 0 && index < 16) ? dmaRegs[size_t(index)] : 0; }
  bool dmaComplete() const { return m_dmaComplete; }

  std::function<uint16_t(uint32_t)> memoryReader;
  std::array<uint16_t, 16> dmaRegs{};
  bool m_dmaComplete = false;

  void installDefaults();
  void reset();
};

} // namespace mpc3000
