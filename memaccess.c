/*
 * (c) UQLX - see COPYRIGHT
 */

/* define memory access fns */
#include "QL68000.h"
#include "memaccess.h"
#include "general.h"
#include "QL_screen.h"
#include "SDL3screen.h"
#include "qsound.h"
#include "qimsi.h"
#include "qimi.h"
#include "ice.h"
#include "thor.h"
#include "expcard.h"
#include "zx8301.h"
#include "qict.h"
#include "trump.h"

/* A word or long access to an odd address raises an address error, as on the
 * 68008. The exception is taken at the end of the instruction. */
static void address_error(aw32 addr, int is_write)
{
	saved_sr = GetSR();
	exception = 3;
	extraFlag = true;
	nInst2 = nInst;
	nInst = 0;
	readOrWrite = is_write ? 0 : 16;
	badAddress = addr;
	badCodeAddress = false;
}

/* ZX8301 contention on the internal RAM (see zx8301.c) */
#define ZX_CONTEND(addr, n, w)                                                 \
	do {                                                                   \
		if (zx_contention)                                             \
			zx8301_data(zx8301_is_ram(addr), (n), (w));            \
	} while (0)

/* Accesses to the peripheral registers ($18000-$1BFFF) wait for the ZX8301
 * as the internal RAM does: on a real QL a loop reading $18021 is slower on
 * the visible lines than on the border ones, by as much as a RAM access,
 * and a write always gets at least one wait state, as a RAM write does. */
#define ZX_CONTEND_IO(n, w)                                                    \
	do {                                                                   \
		if (zx_contention)                                             \
			zx8301_data(1, (n), (w));                              \
	} while (0)

/* Screen capture: the line the beam is scanning (SDL3screen.c) */
extern uint32_t snap_hot_lo, snap_hot_hi;
void QLSDLScreenWrite(uint32_t addr, unsigned n);
#define SCREEN_WRITE(addr, n)                                                  \
	do {                                                                   \
		if ((addr) < snap_hot_hi && (addr) + (n) > snap_hot_lo)        \
			QLSDLScreenWrite((addr), (n));                         \
	} while (0)

static int is_hw(uint32_t addr)
{
	if ((addr >= QL_INTERNAL_IO_BASE) &&
	    (addr < (QL_INTERNAL_IO_BASE + QL_INTERNAL_IO_SIZE))) {
		return 1;
	}

	return 0;
}

// Expansion cards with registers (QSROM, QUBIDEROM), see emulator_init.c
const struct expcard *expcard_block[CARD_BLOCKS];

// End of the memory area reserved for the emulated QL, see mem_limit_for()
uint32_t mem_limit = 0x00100000;

// The area reserved above RTOP is where expansions such as QSound live. It
// is 1M for RTOP < 1M, and RTOP + 256K otherwise, but it never crosses a
// power of two boundary (1M, 2M, 4M, 8M, 16M): it ends there instead. A RTOP
// that is itself a boundary has no area at all.
uint32_t mem_limit_for(uint32_t rtop)
{
	if (rtop < 0x00100000)
		return 0x00100000;
	if ((rtop & (rtop - 1)) == 0)
		return rtop;

	uint32_t boundary = 0x00100000;
	while (boundary < rtop)
		boundary <<= 1;

	uint32_t limit = rtop + 0x00040000;
	return limit > boundary ? boundary : limit;
}

// QLIONT AY registers ($800028 data, $80002A control), only with QLIONT_AY = 1
int qliont_ay_mapped = 0;

static inline int is_qliont_ay(uint32_t addr)
{
	return qliont_ay_mapped && (addr - QLIONT_AY_BASE) < 4;
}

// QIMSI registers in the ROM port, only when MOUSE = QIMSI
static inline int is_qimsi(uint32_t addr)
{
	return qimsi_mapped && addr >= QIMSI_REG_BASE && addr < QIMSI_REG_END;
}

rw8 ReadByte(aw32 addr)
{
	addr &= ADDR_MASK;

	if (trump_hit(addr)) {
		uint8_t tv;

		if (trump_read(addr, &tv))
			return (rw8)tv;
	}

	if (qimi_is_reg(addr)) {
		return qimi_read_byte(addr);
	}

	if (ice_is_reg(addr)) {
		return ice_read_byte(addr);
	}

	if (thor_is_reg(addr)) {
		return thor_read_byte(addr);
	}

	if (is_qimsi(addr)) {
		return qimsi_read_byte(addr);
	}

	const struct expcard *card = expcard_io(addr);
	if (card) {
		return (rw8)card->read(addr & (CARD_SIZE - 1));
	}

	if (is_qliont_ay(addr)) {
		return qliont_ay_read_byte(addr - QLIONT_AY_BASE);
	}

	// Internal hardware (ZX8301 / ZX8302 IPC)
	if (is_hw(addr)) {
		ZX_CONTEND_IO(1, 0);
		return ReadHWByte(addr);
	}

	// Reserved area above the RAM, expansion ROMs live here
	if (addr >= RTOP && addr < mem_limit) {
		return *((w8 *)memBase + addr);
	}

	// Outside mapped RAM
	if ((addr >= RTOP) && (addr >= qlscreen.qm_hi))
		return 0;

	// Standard RAM and system ROM ($000000)
	ZX_CONTEND(addr, 1, 0);
	return *((w8 *)memBase + addr);
}

rw16 ReadWord(aw32 addr)
{
	if ((addr & 1) != 0) {
		address_error(addr, 0);
		return 0;
	}

	addr &= ADDR_MASK;

	if (trump_hit(addr)) {
		if (trump_is_reg(addr))
			return ((rw16)ReadByte(addr) << 8) |
			       (uint8_t)ReadByte(addr + 1);
		trump_touch(addr);
	}

	if (qimi_is_reg(addr) || qimi_is_reg(addr + 1) || ice_is_reg(addr) ||
	    ice_is_reg(addr + 1) || thor_is_reg(addr) ||
	    thor_is_reg(addr + 1)) {
		return ((rw16)ReadByte(addr) << 8) |
		       (uint8_t)ReadByte(addr + 1);
	}

	if (is_qimsi(addr)) {
		return ((rw16)qimsi_read_byte(addr) << 8) |
		       qimsi_read_byte(addr + 1);
	}

	const struct expcard *card = expcard_io(addr);
	if (card) {
		uint32_t o = addr & (CARD_SIZE - 1);
		rw16 hi = (rw16)card->read(o) << 8;

		return hi | card->read(o + 1);
	}

	if (is_qliont_ay(addr)) {
		return ((rw16)qliont_ay_read_byte(addr - QLIONT_AY_BASE) << 8) |
		       qliont_ay_read_byte(addr - QLIONT_AY_BASE + 1);
	}

	// Internal hardware (ZX8301 / ZX8302 IPC)
	if (is_hw(addr)) {
		ZX_CONTEND_IO(2, 0);
		return ((w16)ReadHWWord(addr));
	}

	// Reserved area above the RAM, expansion ROMs live here
	if (addr >= RTOP && addr < mem_limit) {
		return (w16)RW((w16 *)((Ptr)memBase + addr));
	}

	// Outside mapped RAM
	if ((addr >= RTOP) && (addr >= qlscreen.qm_hi))
		return 0;

	ZX_CONTEND(addr, 2, 0);
	return (w16)RW(
		(w16 *)((Ptr)memBase + addr)); /* make sure it is signed */
}

rw32 ReadLong(aw32 addr)
{
	if ((addr & 1) != 0) {
		address_error(addr, 0);
		return 0;
	}

	addr &= ADDR_MASK;

	if (trump_hit(addr)) {
		if (trump_is_reg(addr))
			return ((rw32)ReadWord(addr) << 16) |
			       (uint16_t)ReadWord(addr + 2);
		trump_touch(addr);
	}

	if (is_qimsi(addr) || is_qimsi(addr + 2) || qimi_is_reg(addr) ||
	    qimi_is_reg(addr + 1) || qimi_is_reg(addr + 2) ||
	    qimi_is_reg(addr + 3) || ice_is_reg(addr + 2) ||
	    ice_is_reg(addr + 3) || thor_is_reg(addr) ||
	    thor_is_reg(addr + 1) || thor_is_reg(addr + 2) ||
	    thor_is_reg(addr + 3)) {
		return ((rw32)ReadWord(addr) << 16) |
		       (uint16_t)ReadWord(addr + 2);
	}

	if (expcard_io(addr) || expcard_io(addr + 2)) {
		rw32 hi = (rw32)ReadWord(addr) << 16;

		return hi | (uint16_t)ReadWord(addr + 2);
	}

	if (is_qliont_ay(addr)) {
		return ((rw32)ReadWord(addr) << 16) |
		       (uint16_t)ReadWord(addr + 2);
	}

	if (is_hw(addr)) {
		ZX_CONTEND_IO(4, 0);
		return ((w32)ReadHWLong(addr));
	}

	if (addr >= RTOP && addr < mem_limit) {
		return (w32)RL((Ptr)memBase + addr);
	}

	if ((addr >= RTOP) && (addr >= qlscreen.qm_hi))
		return 0;

	ZX_CONTEND(addr, 4, 0);
	return (w32)RL((Ptr)memBase + addr); /* make sure it is signed */
}

void WriteByte(aw32 addr, aw8 d)
{
	addr &= ADDR_MASK;

	if (qict_is_ram(addr)) {
		qict_write_byte(addr, (uint8_t)d);
		return;
	}
	if (trump_hit(addr) && trump_write(addr, (uint8_t)d))
		return;

	if (qimi_is_reg(addr)) {
		qimi_write_byte(addr, d);
		return;
	}

	if (thor_is_reg(addr)) {
		thor_write_byte(addr, d);
		return;
	}

	const struct expcard *card = expcard_io(addr);
	if (card) {
		card->write(addr & (CARD_SIZE - 1), (uint8_t)d);
		return;
	}

	if (is_qliont_ay(addr)) {
		qliont_ay_write_byte(addr - QLIONT_AY_BASE, d);
		return;
	}

	if (addr == 0x00018063) {
		ZX_CONTEND_IO(1, 1);
		WriteHWByte(addr, d);
		*((w8 *)memBase + addr) = d;
		return;
	}

	if ((addr >= RTOP) && (addr >= qlscreen.qm_hi))
		return;

	if (is_hw(addr)) {
		ZX_CONTEND_IO(1, 1);
		WriteHWByte(addr, d);
	} else if (addr >= QL_SCREEN_BASE) {
		ZX_CONTEND(addr, 1, 1);
		*((w8 *)memBase + addr) = d;
		SCREEN_WRITE(addr, 1);
	}
}

void WriteWord(aw32 addr, aw16 d)
{
	if ((addr & 1) != 0) {
		address_error(addr, 1);
		return;
	}

	addr &= ADDR_MASK;

	if (qict_is_ram(addr)) {
		qict_write_byte(addr, (uint8_t)(d >> 8));
		qict_write_byte(addr + 1, (uint8_t)d);
		return;
	}
	if (trump_hit(addr)) {
		if (trump_is_reg(addr) || (addr - TRUMP_WIN_BASE) < 0x8000u) {
			WriteByte(addr, (uint8_t)(d >> 8));
			WriteByte(addr + 1, (uint8_t)d);
			return;
		}
		trump_touch(addr);
	}

	if (qimi_is_reg(addr) || qimi_is_reg(addr + 1) || thor_is_reg(addr) ||
	    thor_is_reg(addr + 1)) {
		WriteByte(addr, (uint8_t)(d >> 8));
		WriteByte(addr + 1, (uint8_t)d);
		return;
	}

	const struct expcard *card = expcard_io(addr);
	if (card) {
		uint32_t o = addr & (CARD_SIZE - 1);

		card->write(o, (uint8_t)(d >> 8));
		card->write(o + 1, (uint8_t)d);
		return;
	}

	if (is_qliont_ay(addr)) {
		qliont_ay_write_byte(addr - QLIONT_AY_BASE, (uint8_t)(d >> 8));
		qliont_ay_write_byte(addr - QLIONT_AY_BASE + 1, (uint8_t)d);
		return;
	}

	if ((addr >= RTOP) && (addr >= qlscreen.qm_hi))
		return;

	if (is_hw(addr)) {
		ZX_CONTEND_IO(2, 1);
		WriteHWWord(addr, d);
	} else if (addr >= QL_SCREEN_BASE) {
		ZX_CONTEND(addr, 2, 1);
		WW((Ptr)memBase + addr, d);
		SCREEN_WRITE(addr, 2);
	}
}

void WriteLong(aw32 addr, aw32 d)
{
	if ((addr & 1) != 0) {
		address_error(addr, 1);
		return;
	}

	addr &= ADDR_MASK;

	if (qict_is_ram(addr)) {
		qict_write_byte(addr, (uint8_t)(d >> 24));
		qict_write_byte(addr + 1, (uint8_t)(d >> 16));
		qict_write_byte(addr + 2, (uint8_t)(d >> 8));
		qict_write_byte(addr + 3, (uint8_t)d);
		return;
	}
	if (trump_hit(addr)) {
		if (trump_is_reg(addr) || (addr - TRUMP_WIN_BASE) < 0x8000u) {
			WriteWord(addr, (uint16_t)(d >> 16));
			WriteWord(addr + 2, (uint16_t)d);
			return;
		}
		trump_touch(addr);
	}

	if (qimi_is_reg(addr) || qimi_is_reg(addr + 1) ||
	    qimi_is_reg(addr + 2) || qimi_is_reg(addr + 3) ||
	    thor_is_reg(addr) || thor_is_reg(addr + 1) ||
	    thor_is_reg(addr + 2) || thor_is_reg(addr + 3)) {
		WriteWord(addr, (uint16_t)(d >> 16));
		WriteWord(addr + 2, (uint16_t)d);
		return;
	}

	if (expcard_io(addr) || expcard_io(addr + 2)) {
		WriteWord(addr, (uint16_t)(d >> 16));
		WriteWord(addr + 2, (uint16_t)d);
		return;
	}

	if (is_qliont_ay(addr)) {
		WriteWord(addr, (uint16_t)(d >> 16));
		WriteWord(addr + 2, (uint16_t)d);
		return;
	}

	if ((addr >= RTOP) && (addr >= qlscreen.qm_hi))
		return;

	if (is_hw(addr)) {
		ZX_CONTEND_IO(4, 1);
		WriteHWWord(addr, d >> 16);
		WriteHWWord(addr + 2, d);
	} else if (addr >= QL_SCREEN_BASE) {
		ZX_CONTEND(addr, 4, 1);
		WL((Ptr)memBase + addr, d);
		SCREEN_WRITE(addr, 4);
	}
}

/*############################################################*/
int isreg = 0;

rw8 ModifyAtEA_b(ashort mode, ashort r)
{
	shindex displ;
	w32 addr;

	isreg = 0;

	switch (mode) {
	case 0:
		isreg = 1;
		mea_acc = 0;
		lastAddr = 0;
		dest = (Ptr)(&reg[r]) + RBO;
		return *((w8 *)dest);
	case 2:
		addr = aReg[r];
		break;
	case 3:
		addr = aReg[r]++;
		if (r == 7)
			(*m68k_sp)++;
		break;
	case 4:
		if (r == 7)
			(*m68k_sp)--;
		addr = --aReg[r];
		break;
	case 5:
		addr = aReg[r] + (w16)RW(pc++);
		break;
	case 6:
		displ = (w16)RW(pc++);
		if ((displ & 2048) != 0)
			addr = reg[(displ >> 12) & 15] + aReg[r] +
			       (w32)((w8)displ);
		else
			addr = (w32)((w16)(reg[(displ >> 12) & 15])) + aReg[r] +
			       (w32)((w8)displ);
		break;
	case 7:
		switch (r) {
		case 0:
			addr = (w16)RW(pc++);
			break;
		case 1:
			addr = RL((w32 *)pc);
			pc += 2;
			break;
		default:
			exception = 4;
			extraFlag = true;
			nInst2 = nInst;
			nInst = 0;

			mea_acc = 0;
			lastAddr = 0;
			dest = (Ptr)(&dummy);
			return 0;
		}
		break;
	default:
		exception = 4;
		extraFlag = true;
		nInst2 = nInst;
		nInst = 0;

		mea_acc = 0;
		lastAddr = 0;
		dest = (Ptr)(&dummy);
		return 0;
	}

	addr &= ADDR_MASK;

	lastAddr = addr;
	dest = (Ptr)memBase + addr;
	return ReadByte(addr);
}

rw16 ModifyAtEA_w(ashort mode, ashort r)
{
	/*w16*/
	shindex displ;
	w32 addr = 0;

	isreg = 0;

	switch (mode) {
	case 0:
		isreg = 1;
		dest = (Ptr)(&reg[r]) + RWO;
		return *((w16 *)dest);
	case 1:
		isreg = 1;
		dest = (Ptr)(&aReg[r]) + RWO;
		return *((w16 *)dest);
	case 2:
		addr = aReg[r];
		break;
	case 3:
		addr = aReg[r];
		aReg[r] += 2;
		break;
	case 4:
		addr = (aReg[r] -= 2);
		break;
	case 5:
		addr = aReg[r] + (w16)RW(pc++);
		break;
	case 6:
		displ = (w16)RW(pc++);
		if ((displ & 2048) != 0)
			addr = reg[(displ >> 12) & 15] + aReg[r] +
			       (w32)((w8)displ);
		else
			addr = (w32)((w16)(reg[(displ >> 12) & 15])) + aReg[r] +
			       (w32)((w8)displ);
		break;
	case 7:
		switch (r) {
		case 0:
			addr = (w16)RW(pc++);
			break;
		case 1:
			addr = RL((w32 *)pc);
			pc += 2;
			break;
		default:
			exception = 4;
			extraFlag = true;
			nInst2 = nInst;
			nInst = 0;
			mea_acc = 0;
			dest = (Ptr)(&dummy);
			return 0;
		}
		break;
	}

	lastAddr = addr;
	dest = (Ptr)memBase + (addr & ADDR_MASK);
	return ReadWord(addr);
}

rw32 ModifyAtEA_l(ashort mode, ashort r)
{
	/*w16*/
	shindex displ;
	w32 addr = 0;

	isreg = 0;

	switch (mode) {
	case 0:
		isreg = 1;
		dest = (Ptr)(&reg[r]);
		return *((w32 *)dest);
	case 1:
		isreg = 1;
		dest = (Ptr)(&aReg[r]);
		return *((w32 *)dest);
	case 2:
		addr = aReg[r];
		break;
	case 3:
		addr = aReg[r];
		aReg[r] += 4;
		break;
	case 4:
		addr = (aReg[r] -= 4);
		break;
	case 5:
		addr = aReg[r] + (w16)RW(pc++);
		break;
	case 6:
		displ = (w16)RW(pc++);
		if ((displ & 2048) != 0)
			addr = reg[(displ >> 12) & 15] + aReg[r] +
			       (w32)((w8)displ);
		else
			addr = (w32)((w16)(reg[(displ >> 12) & 15])) + aReg[r] +
			       (w32)((w8)displ);
		break;
	case 7:
		switch (r) {
		case 0:
			addr = (w16)RW(pc++);
			break;
		case 1:
			addr = RL((w32 *)pc);
			pc += 2;
			break;
		default:
			exception = 4;
			extraFlag = true;
			nInst2 = nInst;
			nInst = 0;
			mea_acc = 0;

			dest = (Ptr)(&dummy);
			return 0;
		}
		break;
	}

	lastAddr = addr;
	dest = (Ptr)memBase + (addr & ADDR_MASK);
	return ReadLong(addr);
}

void RewriteEA_b(aw8 d)
{
	if (exception)
		return;

	if (isreg)
		*((w8 *)dest) = d;
	else {
		WriteByte(lastAddr, d);
	}
}

void RewriteEA_w(aw16 d)
{
	if (exception)
		return;

	if (isreg) {
		*((w16 *)dest) = d;
	} else {
		WriteWord(lastAddr, d);
	}
}

void RewriteEA_l(aw32 d)
{
	if (exception)
		return;

	if (isreg) {
		*((w32 *)dest) = d;
	} else {
		WriteLong(lastAddr, d);
	}
}
