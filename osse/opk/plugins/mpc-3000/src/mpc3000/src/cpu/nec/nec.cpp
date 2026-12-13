// license:BSD-3-Clause
// copyright-holders:Bryan McPhail
/****************************************************************************

    NEC V20/V30/V33 emulator

    ---------------------------------------------

    V20 = uPD70108 = 8-bit data bus @ 5MHz or 8MHz
    V20HL = uPD70108H = V20 with EMS support (24-bit address bus)

    V25 = uPD70320 = V20 with on-chip features:
            - 256 bytes on-chip RAM
            - 8 register banks
            - 4-bit input port
            - 20-bit I/O port
            - 2 channel serial interface
            - interrupt controller
            - 2 channel DMA controller
            - 2 channel 16-bit timer
            - new instructions: BTCLR, RETRBI, STOP, BRKCS, TSKSW,
                                MOVSPA, MOVSPB

    V25+ = uPD70325 = V25 @ 8MHz or 10MHz plus changes:
            - faster DMA
            - improved serial interface

    ---------------------------------------------

    V30 = uPD70116 = 16-bit data bus version of V20
    V30HL = uPD70116H = 16-bit data bus version of V20HL
    V30MX = V30HL with separate address and data busses

    V35 = uPD70330 = 16-bit data bus version of V25

    V35+ = uPD70335 = 16-bit data bus version of V25+

    ---------------------------------------------

    V40 = uPD70208 = 8-bit data bus @ 10MHz
    V40HL = uPD70208H = V40 with support up to 20Mhz

    ---------------------------------------------

    V50 = uPD70216 = 16-bit data bus version of V40
    V50HL = uPD70216H = 16-bit data bus version of V40HL

    ---------------------------------------------

    V41 = uPD70270

    V51 = uPD70280



    V33A = uPD70136A (interrupt vector #s compatible with x86)
    V53A = uPD70236A



    Instruction differences:
        V20, V30, V40, V50 have dedicated emulation instructions
            (BRKEM, RETEM, CALLN)

        V33 / V33A has dedicated address mode instructions (V53 / V53A are based on those cores with extra peripherals)
            (BRKXA, RETXA)



    (Re)Written June-September 2000 by Bryan McPhail (mish@tendril.co.uk) based
    on code by Oliver Bergmann (Raul_Bloodworth@hotmail.com) who based code
    on the i286 emulator by Fabrice Frances which had initial work based on
    David Hedley's pcemu(!).

    This new core features 99% accurate cycle counts for each processor,
    there are still some complex situations where cycle counts are wrong,
    typically where a few instructions have differing counts for odd/even
    source and odd/even destination memory operands.

    Flag settings are also correct for the NEC processors rather than the
    I86 versions.

    Changelist:

    22/02/2003:
        Removed cycle counts from memory accesses - they are certainly wrong,
        and there is already a memory access cycle penalty in the opcodes
        using them.

        Fixed save states.

        Fixed ADJBA/ADJBS/ADJ4A/ADJ4S flags/return values for all situations.
        (Fixes bugs in Geostorm and Thunderblaster)

        Fixed carry flag on NEG (I thought this had been fixed circa Mame 0.58,
        but it seems I never actually submitted the fix).

        Fixed many cycle counts in instructions and bug in cycle count
        macros (odd word cases were testing for odd instruction word address
        not data address).

    Todo!
        Double check cycle timing is 100%.

****************************************************************************/

#include "nec.h"
#include <cstring>
#include <cstdio>

#include <algorithm>
#include <iterator>

#define LOG_BUSLOCK (1 << 1)

using BOOLEAN = uint8_t;
using BYTE = uint8_t;
using WORD = uint16_t;
using DWORD = uint32_t;

#include "necpriv.ipp"

namespace mpc3000 { namespace cpu { namespace nec {


nec_common_device::nec_common_device(bool /*is_16bit*/, u8 prefetch_size, u8 prefetch_cycles, u32 chip_type, bool has_div_quirk, bool has_v30_quirks)
	: m_regs{}
	, m_sregs{}
	, m_ip(0)
	, m_prev_ip(0)
	, m_rep_ip(0)
	, m_SignVal(0)
	, m_AuxVal(0)
	, m_OverVal(0)
	, m_ZeroVal(0)
	, m_CarryVal(0)
	, m_ParityVal(0)
	, m_TF(0)
	, m_IF(0)
	, m_DF(0)
	, m_MF(0)
	, m_pending_irq(0)
	, m_nmi_state(0)
	, m_irq_state(0)
	, m_poll_state(0)
	, m_no_interrupt(0)
	, m_halted(0)
	, m_rep_params(0)
	, m_io_retry(false)
	, m_io_word_pending(false)
	, m_io_word_latch(0)
	, m_read_byte(nullptr)
	, m_write_byte(nullptr)
	, m_read_word(nullptr)
	, m_write_word(nullptr)
	, m_read_io(nullptr)
	, m_write_io(nullptr)
	, m_irq_ack(nullptr)
	, m_trace(nullptr)
	, m_icount(0)
	, m_cur_cycles(0)
	, m_prefetch_size(prefetch_size)
	, m_prefetch_cycles(prefetch_cycles)
	, m_prefetch_count(0)
	, m_prefetch_reset(0)
	, m_chip_type(chip_type)
	, m_has_v30_quirks(has_v30_quirks)
	, m_has_div_quirk(has_div_quirk)
	, m_prefix_base(0)
	, m_seg_prefix(0)
	, m_EA(0)
	, m_EO(0)
	, m_E16(0)
	, m_debugger_temp(0)
	, m_em(0)
{
}

v20_device::v20_device() : nec_common_device(false, 4, 4, V20_TYPE, true, false) {}
v30_device::v30_device() : nec_common_device(true, 6, 2, V30_TYPE, true, true) {}

v33_base_device::v33_base_device(u32 chip_type)
	: nec_common_device(true, 6, 1, chip_type, false, false)
{
	m_xa = false;
}

v33_device::v33_device() : v33_base_device(V33_TYPE) {}
v33a_device::v33a_device() : v33_base_device(V33_TYPE) {}

offs_t v33_base_device::v33_translate(offs_t addr)
{
	if (m_xa)
		return (offs_t(m_xaTable[(addr >> 14) & 63]) << 14) | (addr & 0x03fff);
	return addr & 0xfffff;
}


void nec_common_device::prefetch()
{
	m_prefetch_count--;
}

void nec_common_device::do_prefetch()
{
	/* The implementation is not accurate, but comes close.
	 * It does not respect that the V30 will fetch two bytes
	 * at once directly, but instead uses only 2 cycles instead
	 * of 4. There are however only very few sources publicly
	 * available and they are vague.
	 */
	while (m_prefetch_count < 0)
	{
		m_prefetch_count++;
		if (m_cur_cycles > m_prefetch_cycles)
			m_cur_cycles -= m_prefetch_cycles;
		else
			m_icount -= m_prefetch_cycles;
	}

	if (m_prefetch_reset)
	{
		m_prefetch_count = 0;
		m_prefetch_reset = 0;
		return;
	}

	while (m_cur_cycles >= m_prefetch_cycles && m_prefetch_count < m_prefetch_size)
	{
		m_cur_cycles -= m_prefetch_cycles;
		m_prefetch_count++;
	}
}

uint8_t nec_common_device::fetch()
{
	prefetch();
	return read_mem_byte((Sreg(PS)<<4) + m_ip++);
}

uint16_t nec_common_device::fetchword()
{
	uint16_t r = fetch();
	r |= (fetch()<<8);
	return r;
}

#include "necinstr.h"
#include "necmacro.h"
#include "necea.h"
#include "necmodrm.h"

/* parity table in necpriv.ipp */

uint8_t nec_common_device::fetchop()
{
	prefetch();
	return read_mem_byte((Sreg(PS)<<4) + m_ip++);
}



/***************************************************************************/

u32 nec_common_device::get_flags() const { return CompressFlags(); }

void nec_common_device::reset()
{
	// init parity/modrm tables on first reset
	static bool tables_init = false;
	if (!tables_init) {
		for (unsigned i = 0; i < 256; i++) { unsigned j=i,c=0; for(;j;j>>=1) if(j&1) c++; nec_parity_table[i]=!(c&1); }
		static const WREGS wreg_name[8]={ AW, CW, DW, BW, SP, BP, IX, IY };
		static const BREGS breg_name[8]={ AL, CL, DL, BL, AH, CH, DH, BH };
		for (unsigned i = 0; i < 256; i++) { Mod_RM.reg.b[i] = breg_name[(i & 0x38) >> 3]; Mod_RM.reg.w[i] = wreg_name[(i & 0x38) >> 3]; }
		for (unsigned i = 0xc0; i < 0x100; i++) { Mod_RM.RM.w[i] = wreg_name[i & 7]; Mod_RM.RM.b[i] = breg_name[i & 7]; }
		tables_init = true;
	}

	// the V30 leaves its general registers undefined on reset; unverified on the other variants
	if (!has_v30_quirks())
		std::fill(std::begin(m_regs.w), std::end(m_regs.w), 0);

	m_ip = 0;
	m_prev_ip = 0;
	m_rep_ip = 0;
	m_TF = 0;
	m_IF = 0;
	m_DF = 0;
	m_MF = 1;
	m_em = 1;
	m_SignVal = 0;
	m_AuxVal = 0;
	m_OverVal = 0;
	m_ZeroVal = 1;
	m_CarryVal = 0;
	m_ParityVal = 1;
	m_pending_irq = 0;
	m_nmi_state = 0;
	m_irq_state = 0;
	m_poll_state = 1;
	m_halted = 0;
	m_rep_params = 0;
	m_io_retry = false;
	m_io_word_pending = false;
	m_io_word_latch = 0;

	// Initialised by MAME's device_start(); required for deterministic
	// execution when a V53Cpu instance is reset/constructed repeatedly.
	m_no_interrupt = 0;
	m_cur_cycles = 0;
	m_prefetch_count = 0;
	m_prefetch_reset = 0;
	m_prefix_base = 0;
	m_seg_prefix = 0;
	m_EA = 0;
	m_EO = 0;
	m_E16 = 0;
	m_debugger_temp = 0;

	if (m_chip_type == V33_TYPE)
		m_xa = false;

	Sreg(PS) = 0xffff;
	Sreg(SS) = 0;
	Sreg(DS0) = 0;
	Sreg(DS1) = 0;

	CHANGE_PC;
}


void nec_common_device::nec_interrupt(unsigned int_num, int/*INTSOURCES*/ source)
{
	uint32_t dest_seg, dest_off;

	m_rep_params = 0;
	i_pushf();
	m_TF = m_IF = 0;
	m_MF = 1;

	if (source == INT_IRQ)  /* get vector */
		int_num = m_irq_ack ? m_irq_ack() : 0xff;

	dest_off = read_mem_word(int_num*4);
	dest_seg = read_mem_word(int_num*4+2);

	PUSH(Sreg(PS));
	PUSH(m_ip);
	m_prev_ip = m_ip = (WORD)dest_off;
	Sreg(PS) = (WORD)dest_seg;
	CHANGE_PC;
}

void nec_common_device::nec_trap()
{
	(this->*s_nec_instruction[fetchop()])();
	nec_interrupt(NEC_TRAP_VECTOR, BRK);
}

void nec_common_device::nec_brk(unsigned int_num)
{
	if (m_chip_type != V33_TYPE)
	{
		m_em = 0;
		m_MF = 0;
		i_pushf();
		PUSH(Sreg(PS));
		PUSH(m_ip);
	}
	m_prev_ip = m_ip = read_mem_word(int_num*4);
	Sreg(PS) = read_mem_word(int_num*4+2);
	CHANGE_PC;
}

void nec_common_device::external_int()
{
	if (m_pending_irq & NMI_IRQ)
	{
		nec_interrupt(NEC_NMI_VECTOR, NMI_IRQ);
		m_pending_irq &= ~NMI_IRQ;
	}
	else if (m_pending_irq)
	{
		/* the actual vector is retrieved after pushing flags */
		/* and clearing the IF */
		nec_interrupt((uint32_t)-1, INT_IRQ);
		m_irq_state = CLEAR_LINE;
		m_pending_irq &= ~INT_IRQ;
	}
}

/****************************************************************************/
/*                             OPCODES                                      */
/****************************************************************************/

#include "necinstr.hxx"
#include "nec80inst.hxx"

/*****************************************************************************/

void nec_common_device::set_int_line(int state)
{
	m_irq_state = state;
	if (state == CLEAR_LINE)
		m_pending_irq &= ~INT_IRQ;
	else
	{
		m_pending_irq |= INT_IRQ;
		m_halted = 0;
	}
}

void nec_common_device::set_nmi_line(int state)
{
	if (m_nmi_state == uint32_t(state))
		return;
	m_nmi_state = state;
	if (state != CLEAR_LINE)
	{
		m_pending_irq |= NMI_IRQ;
		m_halted = 0;
	}
}

void nec_common_device::set_poll_line(int state)
{
	m_poll_state = state;
}

void nec_common_device::set_input(int irqline, int state)
{
	switch (irqline)
	{
	case 0:
		set_int_line(state);
		break;
	case INPUT_LINE_NMI:
		set_nmi_line(state);
		break;
	case NEC_INPUT_LINE_POLL:
		set_poll_line(state);
		break;
	}
}

void nec_common_device::device_start_internal()
{
	// Tables are initialized in reset(); keep this for compatibility if called.
	reset();
}

void nec_common_device::set_memory_callbacks(ReadByteFn rb, WriteByteFn wb, ReadWordFn rw, WriteWordFn ww)
{
	m_read_byte = std::move(rb);
	m_write_byte = std::move(wb);
	m_read_word = std::move(rw);
	m_write_word = std::move(ww);
}

void nec_common_device::set_io_callbacks(ReadIoFn ri, WriteIoFn wi)
{
	m_read_io = std::move(ri);
	m_write_io = std::move(wi);
}


u16 nec_common_device::io_read_word(offs_t a)
{
	if (m_read_io) return m_read_io((u16)a, 2);
	return u16(io_read_byte(a)) | (u16(io_read_byte((a + 1) & 0xffff)) << 8);
}

void nec_common_device::io_write_word(offs_t a, u16 v)
{
	if (m_write_io) { m_write_io((u16)a, v, 2); return; }
	io_write_byte(a, u8(v));
	io_write_byte((a + 1) & 0xffff, u8(v >> 8));
}

u8 nec_common_device::io_read_byte(offs_t a)
{
	if (m_read_io) return u8(m_read_io((u16)a, 1));
	return 0xff;
}

void nec_common_device::io_write_byte(offs_t a, u8 v)
{
	if (m_write_io) m_write_io((u16)a, v, 1);
}

void nec_common_device::execute(int cycles)
{
	// A slice boundary is not instruction-granular; discard any negative
	// remainder so successive slices stay deterministic.
	m_icount = cycles;

	if (m_halted)
	{
		m_icount = 0;
		return;
	}

	while(m_icount>0)
	{
		m_prev_ip = m_ip;

		// Dispatch IRQ
		if (!m_io_retry && m_pending_irq && m_no_interrupt==0)
		{
			if (m_pending_irq & NMI_IRQ)
				external_int();
			else if (m_IF)
				external_int();
		}

		if (m_trace) m_trace((Sreg(PS)<<4) + m_ip);

		// No interrupt allowed between last instruction and this one
		if (!m_io_retry && m_no_interrupt)
			m_no_interrupt--;

		m_cur_cycles = 0;

		if (m_rep_params)
			cont_rep();
		else
		{
			if (m_MF)
				(this->*s_nec_instruction[fetchop()])();
			else
				(this->*s_nec80_instruction[fetchop()])();
		}
		// only I/O accesses may be retried; other instructions would repeat their side effects
		m_io_retry = access_to_be_redone();
		if (m_io_retry)
		{
			m_ip = m_prev_ip;
			m_icount -= 4; // the attempted bus cycle
			m_prefetch_reset = 1;
		}
		else
		{
			do_prefetch();
		}
	}
}

} } } // namespace mpc3000::cpu::nec
