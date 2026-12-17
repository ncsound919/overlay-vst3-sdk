#include "mpc3000/v53_cpu.h"

#include "nec.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace mpc3000 {

struct V53Cpu::Impl {
  cpu::nec::v33_device cpu;
  std::vector<uint8_t> mem;
  PeripheralBus* bus = nullptr;
  ReadByteFn readByte;
  WriteByteFn writeByte;
  IrqAckFn irqAck;
  std::function<void(uint32_t, uint8_t)> writeTrace;

  Impl() : mem(0x600000u, 0xFFu) {
    cpu.set_memory_callbacks(
        [this](cpu::nec::u32 addr) -> cpu::nec::u8 { return memRead(addr); },
        [this](cpu::nec::u32 addr, cpu::nec::u8 v) { memWrite(addr, v); },
        [this](cpu::nec::u32 addr) -> cpu::nec::u16 { return memReadWord(addr); },
        [this](cpu::nec::u32 addr, cpu::nec::u16 v) { memWriteWord(addr, v); });
    cpu.set_io_callbacks(
        [this](cpu::nec::u16 port, cpu::nec::u8 size) -> cpu::nec::u16 { return ioRead(port, size); },
        [this](cpu::nec::u16 port, cpu::nec::u16 value, cpu::nec::u8 size) { ioWrite(port, value, size); });
    cpu.set_irq_ack([this]() -> cpu::nec::u32 { return irqAck ? irqAck() : 0xFFu; });
  }

  static uint32_t normalizeAddr(uint32_t addr) {
    // 24-bit address bus. The MPC3000 decodes ROM across the low 1 MB with a
    // 0x80000 mirror (MAME: map(0x000000,0x07ffff).mirror(0x80000)). That also
    // covers the 8086/V53 reset vector fold at 0xFFFF0 -> ROM 0x7FFF0.
    addr &= 0xFFFFFFu;
    if (addr < 0x100000u) return addr & 0x7FFFFu;
    return addr;
  }

  uint8_t memRead(uint32_t addr) const {
    if (readByte) return readByte(addr);
    addr = normalizeAddr(addr);
    if (addr < mem.size()) return mem[addr];
    return 0xFFu;
  }

  void memWrite(uint32_t addr, uint8_t value) {
    if (writeTrace) writeTrace(addr, value);
    if (writeByte) { writeByte(addr, value); return; }
    addr = normalizeAddr(addr);
    // ROM is not writable through the flat map; RAM/NVRAM are.
    if (addr < ROM_SIZE) return;
    if (addr < mem.size()) mem[addr] = value;
  }

  uint16_t memReadWord(uint32_t addr) const {
    const uint16_t lo = memRead(addr);
    const uint16_t hi = memRead(addr + 1u);
    return static_cast<uint16_t>(lo | (hi << 8));
  }

  void memWriteWord(uint32_t addr, uint16_t value) {
    memWrite(addr, static_cast<uint8_t>(value & 0xFFu));
    memWrite(addr + 1u, static_cast<uint8_t>((value >> 8) & 0xFFu));
  }

  // V33 XA translation table lives at internal IO 0xFF00-0xFF7F (64 words).
  static constexpr uint16_t kXaPortBase = 0xFF00u;
  static constexpr uint16_t kXaPortEnd = 0xFF7Fu;
  static constexpr uint16_t kXamPortBase = 0xFF80u;
  static constexpr uint16_t kUnmappedPortBase = 0xFF82u;
  static bool isXaPort(uint16_t port) { return port >= kXaPortBase && port <= kXaPortEnd; }
  static bool isXamPort(uint16_t port) { return port == kXamPortBase || port == kXamPortBase + 1u; }

  void xaWriteByte(uint16_t port, uint8_t value) {
    const int index = int((port - kXaPortBase) >> 1);
    uint16_t current = cpu.xa_table_read(index);
    if (port & 1u) current = uint16_t((current & 0x00FFu) | (uint16_t(value) << 8));
    else current = uint16_t((current & 0xFF00u) | value);
    cpu.xa_table_write(index, current);
  }

  void xaWrite(uint16_t port, uint16_t value, uint8_t size) {
    if (size != 2) { xaWriteByte(port, uint8_t(value & 0xFFu)); return; }

    // A word transfer writes two adjacent byte lanes. Splitting explicitly is
    // correct for unaligned starts and leaves FF80+ untouched at the boundary.
    if (isXaPort(port)) xaWriteByte(port, uint8_t(value & 0xFFu));
    if (isXaPort(uint16_t(port + 1u))) xaWriteByte(uint16_t(port + 1u), uint8_t(value >> 8));
  }

  uint16_t xaRead(uint16_t port, uint8_t size) const {
    if (size == 1) {
      const uint16_t w = cpu.xa_table_read(int((port - kXaPortBase) >> 1));
      return (port & 1u) ? uint16_t(w >> 8) : uint16_t(w & 0xFFu);
    }

    // Word reads return the two physical byte lanes at PORT and PORT+1, not
    // necessarily two halves of the same table word.
    const uint16_t lo = xaRead(port, 1);
    uint16_t hi = 0xFFu;
    if (isXaPort(uint16_t(port + 1u))) hi = xaRead(uint16_t(port + 1u), 1);
    else if (uint16_t(port + 1u) == kXamPortBase) hi = cpu.xa() ? uint16_t{1} : uint16_t{0};
    return uint16_t(lo | (hi << 8));
  }

  uint16_t ioRead(uint16_t port, uint8_t size) {
    if (isXaPort(port)) return xaRead(port, size);
    if (isXamPort(port)) {
      // XAM (V33 extended-address-mode register): only bit 0 is defined;
      // reads at FF80/FF81 return its low/high byte. Writes are unmapped.
      const uint16_t value = cpu.xa() ? uint16_t{1} : uint16_t{0};
      if (size == 1) return (port & 1u) ? uint16_t(value >> 8) : uint16_t(value & 0xFFu);
      if (port == kXamPortBase) return value;
      // FF81 word reads byte FF81 (XAM high byte) + unmapped FF82.
      return uint16_t(((value >> 8) & 0xFFu) | (0xFFu << 8));
    }
    if (port >= kUnmappedPortBase) return 0xFFFFu;  // strict internal-port map: FF82-FFFF unmapped
    if (bus) return bus->read(port, size);
    return 0xFFFFu;
  }

  void ioWrite(uint16_t port, uint16_t value, uint8_t size) {
    if (isXaPort(port)) {
      xaWrite(port, value, size);
      return;
    }
    // FF80-FFFF are internal read-only/unmapped registers; never leak writes
    // or reads for those addresses to external peripherals.
    if (port >= kXamPortBase) return;
    if (bus) bus->write(port, value, size);
  }
};

V53Cpu::V53Cpu() : m_impl(std::make_unique<Impl>()) {}
V53Cpu::~V53Cpu() = default;

void V53Cpu::reset() { m_impl->cpu.reset(); }

void V53Cpu::execute(int cycles) { m_impl->cpu.execute(cycles); }

void V53Cpu::setMemoryCallbacks(ReadByteFn rb, WriteByteFn wb) {
  m_impl->readByte = std::move(rb);
  m_impl->writeByte = std::move(wb);
}

void V53Cpu::attachBus(PeripheralBus* bus) { m_impl->bus = bus; }

void V53Cpu::loadRom(const uint8_t* data, size_t size, uint32_t base) {
  if (!data || size == 0) return;
  const uint32_t b = base & 0xFFFFFFu;
  for (size_t i = 0; i < size; ++i) {
    const uint32_t addr = Impl::normalizeAddr(b + static_cast<uint32_t>(i));
    if (addr < m_impl->mem.size()) m_impl->mem[addr] = data[i];
  }
}

uint8_t V53Cpu::readByte(uint32_t addr) const { return m_impl->memRead(addr); }
void V53Cpu::writeByte(uint32_t addr, uint8_t value) { m_impl->memWrite(addr, value); }
uint16_t V53Cpu::readWord(uint32_t addr) const { return m_impl->memReadWord(addr); }
void V53Cpu::writeWord(uint32_t addr, uint16_t value) { m_impl->memWriteWord(addr, value); }

void V53Cpu::setInput(int line, int state) { m_impl->cpu.set_input(line, state); }
void V53Cpu::setIrqAck(IrqAckFn cb) { m_impl->irqAck = std::move(cb); }

void V53Cpu::setTrace(std::function<void(uint32_t pc)> cb) {
  m_impl->cpu.set_trace([cb = std::move(cb)](cpu::nec::u32 pc) { if (cb) cb(pc); });
}

void V53Cpu::setWriteTrace(std::function<void(uint32_t addr, uint8_t value)> cb) {
  m_impl->writeTrace = std::move(cb);
}

void V53Cpu::setXaEnabled(bool enabled) { m_impl->cpu.set_xa(enabled); }
bool V53Cpu::xaEnabled() const { return m_impl->cpu.xa(); }
void V53Cpu::setXaTableEntry(uint16_t index, uint16_t base) { m_impl->cpu.xa_table_write(index, base); }
uint16_t V53Cpu::xaTableEntry(uint16_t index) const { return m_impl->cpu.xa_table_read(index); }

uint32_t V53Cpu::pc() const { return m_impl->cpu.pc(); }
uint16_t V53Cpu::ip() const { return m_impl->cpu.ip(); }
uint16_t V53Cpu::ps() const { return m_impl->cpu.ps(); }
bool V53Cpu::halted() const { return m_impl->cpu.halted(); }
int V53Cpu::icount() const { return m_impl->cpu.icount(); }
uint32_t V53Cpu::flags() const { return m_impl->cpu.get_flags(); }
uint32_t V53Cpu::translateAddress(uint32_t logicalAddr) const { return m_impl->cpu.v33_translate(logicalAddr); }

uint16_t V53Cpu::regW(int index) const {
  if (index < 0 || index >= 8) return 0;
  return m_impl->cpu.get_reg_w(index);
}

uint16_t V53Cpu::sreg(int index) const {
  if (index < 0 || index >= 4) return 0;
  return m_impl->cpu.get_sreg(index);
}

} // namespace mpc3000
