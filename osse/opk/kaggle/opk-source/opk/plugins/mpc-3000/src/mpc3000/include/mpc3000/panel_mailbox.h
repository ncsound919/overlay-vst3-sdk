#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace mpc3000 {

class Te7774Uart;

// RE-derived polled panel mailbox (V3.08, FUN_5000_37c3/3876).
// Memory-mapped window observed in RAM (DS-relative): D012=pending flag,
// D013=response/status, D014-D017=4-byte command payload. 37c3 copies cmd[1..4]
// to D014-D017, sets D012=1, waits D013!=0, reads D0, polls 3876 for '@' ack
// (status D2 bit2 clear => RX ready, D0 == 0x40), clears D012, reads D0.
// This is a host-side model for tests/bridge bring-up; not a full V53 memory map.
class PanelMailbox {
public:
  static constexpr uint16_t kD012 = 0xD012;
  static constexpr uint16_t kD013 = 0xD013;
  static constexpr uint16_t kD014 = 0xD014;
  static constexpr uint16_t kD015 = 0xD015;
  static constexpr uint16_t kD016 = 0xD016;
  static constexpr uint16_t kD017 = 0xD017;
  static constexpr uint8_t kAck = '@';

  void reset();

  // CPU-side view (as ROM would do)
  void cpuWrite(uint16_t addr, uint8_t value);
  uint8_t cpuRead(uint16_t addr) const;
  bool cpuPending() const { return m_d012 != 0; }
  std::array<uint8_t, 4> command() const { return m_cmd; }

  // Panel/device-side view (host bridge / panel MCU model)
  bool hasCommand() const { return m_d012 != 0; }
  std::array<uint8_t, 4> takeCommand();
  void respond(uint8_t status, const uint8_t* rxBytes = nullptr, size_t rxLen = 0);

  // Convenience: respond with D013=status and inject '@' ack into TE7774 ch2 RX.
  void respondWithAck(Te7774Uart& uart, uint8_t status = 0x01, int uartChannel = 2);

  uint8_t d012() const { return m_d012; }
  uint8_t d013() const { return m_d013; }

private:
  uint8_t m_d012 = 0;
  uint8_t m_d013 = 0;
  std::array<uint8_t, 4> m_cmd{};
};

} // namespace mpc3000
