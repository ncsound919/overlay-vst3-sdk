#include "mpc3000/panel_mailbox.h"

#include "mpc3000/peripherals.h"

#include <algorithm>

namespace mpc3000 {

void PanelMailbox::reset() {
  m_d012 = 0;
  m_d013 = 0;
  m_cmd.fill(0);
}

void PanelMailbox::cpuWrite(uint16_t addr, uint8_t value) {
  if (addr == kD012) {
    m_d012 = value;
    if (value == 0) {
      // CPU clears pending flag after ack/poll; leave D013 as device-set status
      // until next command or explicit clear by device model.
    }
    return;
  }
  if (addr == kD013) {
    m_d013 = value;
    return;
  }
  if (addr >= kD014 && addr <= kD017) {
    m_cmd[size_t(addr - kD014)] = value;
  }
}

uint8_t PanelMailbox::cpuRead(uint16_t addr) const {
  if (addr == kD012) return m_d012;
  if (addr == kD013) return m_d013;
  if (addr >= kD014 && addr <= kD017) return m_cmd[size_t(addr - kD014)];
  return 0xFF;
}

std::array<uint8_t, 4> PanelMailbox::takeCommand() {
  // Device-side consume: do not clear D012; real ROM clears it after ack poll.
  return m_cmd;
}

void PanelMailbox::respond(uint8_t status, const uint8_t* /*rxBytes*/, size_t /*rxLen*/) {
  m_d013 = status;
}

void PanelMailbox::respondWithAck(Te7774Uart& uart, uint8_t status, int uartChannel) {
  m_d013 = status;
  // RE: FUN_5000_3876 checks D2 bit2 clear then reads D0 and expects '@'.
  uart.injectRx(uartChannel, kAck);
}

} // namespace mpc3000
