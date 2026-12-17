#pragma once

#include "mpc3000/memory_map.h"
#include "mpc3000/peripherals.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace mpc3000 {

// Forward-declare adapted NEC core to keep MAME-port details out of the public header.
namespace cpu { namespace nec { class nec_common_device; class v33_device; } }

// Thin V53 integration wrapper around the adapted NEC V33/V53 core.
//
// P1 scope: CPU core execution wired to a flat memory map and the engine
// PeripheralBus. Internal V53 peripherals (ICU/TCU/DMAU/SCU SFR block) are not
// fully modeled yet; SFR ports are routed through PeripheralBus so boot traces
// can observe them and handlers can be installed incrementally.
class V53Cpu {
public:
  using ReadByteFn = std::function<uint8_t(uint32_t addr)>;
  using WriteByteFn = std::function<void(uint32_t addr, uint8_t value)>;
  using IrqAckFn = std::function<uint32_t()>;

  V53Cpu();
  ~V53Cpu();

  V53Cpu(const V53Cpu&) = delete;
  V53Cpu& operator=(const V53Cpu&) = delete;

  void reset();

  // Execute approximately `cycles` CPU cycles.
  void execute(int cycles);

  // Wire memory access. If not set, reads return 0xFF and writes are ignored.
  void setMemoryCallbacks(ReadByteFn rb, WriteByteFn wb);

  // Convenience: install a flat memory backed by ROM/RAM/NVRAM regions and
  // route I/O through the provided PeripheralBus.
  void attachBus(PeripheralBus* bus);

  // Direct flat-memory helpers (host/test use).
  void loadRom(const uint8_t* data, size_t size, uint32_t base = ROM_BASE);
  uint8_t readByte(uint32_t addr) const;
  void writeByte(uint32_t addr, uint8_t value);
  uint16_t readWord(uint32_t addr) const;
  void writeWord(uint32_t addr, uint16_t value);

  // Interrupt lines: line 0 = INTR, line 20 = NMI (NEC_INPUT_LINE_POLL=20 reserved).
  void setInput(int line, int state);
  void setIrqAck(IrqAckFn cb);
  // Called before each instruction with the physical PC (for tracing/trace-diff).
  void setTrace(std::function<void(uint32_t pc)> cb);
  // Called for every guest memory write (physical address/value).
  void setWriteTrace(std::function<void(uint32_t addr, uint8_t value)> cb);

  // V33 XA address translation (the firmware enables this with BRKXA and fills
  // the 64-entry table by OUTSW to internal IO 0xFF00-0xFF7E).
  void setXaEnabled(bool enabled);
  bool xaEnabled() const;
  void setXaTableEntry(uint16_t index, uint16_t base);
  uint16_t xaTableEntry(uint16_t index) const;

  // Observable state for tests/tracing.
  uint32_t pc() const;
  uint16_t ip() const;
  uint16_t ps() const;
  bool halted() const;
  int icount() const;
  uint32_t flags() const;
  uint32_t translateAddress(uint32_t logicalAddr) const;

  // Access to raw register file for trace comparison (AW,CW,DW,BW,SP,BP,IX,IY,DS1,PS,SS,DS0).
  uint16_t regW(int index) const;
  uint16_t sreg(int index) const;

private:
  uint8_t memReadByte(uint32_t addr) const;
  void memWriteByte(uint32_t addr, uint8_t value);
  uint16_t memReadWord(uint32_t addr) const;
  void memWriteWord(uint32_t addr, uint16_t value);
  uint16_t ioRead(uint16_t port, uint8_t size);
  void ioWrite(uint16_t port, uint16_t value, uint8_t size);

  struct Impl;
  std::unique_ptr<Impl> m_impl;
};

} // namespace mpc3000
