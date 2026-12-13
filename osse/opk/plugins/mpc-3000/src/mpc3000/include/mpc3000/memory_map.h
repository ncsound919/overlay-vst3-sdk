#pragma once

#include <cstdint>

namespace mpc3000 {

// NEC V53 main CPU memory map (from Akai MPC3000 / MAME mpc3000.cpp)
constexpr uint32_t ROM_BASE = 0x000000;
constexpr uint32_t ROM_SIZE = 0x080000; // 512 KB, mirrored every 0x80000
constexpr uint32_t ROM_MIRROR_MASK = 0x080000;

constexpr uint32_t RAM_BASE = 0x300000;
constexpr uint32_t RAM_SIZE = 0x100000; // 1 MB (2x HM658512)

constexpr uint32_t NVRAM_BASE = 0x500000;
constexpr uint32_t NVRAM_SIZE = 0x001000; // 4 KB

// I/O ports
constexpr uint16_t IO_DSP_BASE = 0x0060; // L7A1045 DSP 0x60-0x6F
constexpr uint16_t IO_DSP_END  = 0x006F;

constexpr uint16_t IO_DIOEXP_BASE = 0x0080; // 8255 #1 0x80-0x87
constexpr uint16_t IO_SCSI_BASE   = 0x00A0; // MB89352 0xA0-0xBF
constexpr uint16_t IO_SIO0_BASE   = 0x00C0; // TE7774 CS0-3 0xC0-0xDF
constexpr uint16_t IO_LCD_DATA    = 0x00E0; // HD61830 data
constexpr uint16_t IO_LCD_CTRL    = 0x00E2; // HD61830 status/control
constexpr uint16_t IO_FDC_BASE    = 0x00E8; // uPD72069 0xE8-0xEB
constexpr uint16_t IO_PIT_BASE    = 0x00F0; // 8254 0xF0-0xF7
constexpr uint16_t IO_ADCEXP_BASE = 0x00F8; // 8255 #2 0xF8-0xFF

// DSP wave memory is separate from CPU RAM (24-bit address bus, 16-bit samples).
constexpr uint32_t DSP_WAVE_BYTES = 32u * 1024u * 1024u; // 32 MiB address space
constexpr int DSP_VOICES = 32;

} // namespace mpc3000
