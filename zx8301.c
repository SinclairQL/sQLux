/*
 * zx8301.c - ZX8301 beam position and memory contention in clock cycles
 *
 * VERTICAL SYNC
 *   The frame interrupt always follows the real video signal (50 Hz PAL,
 *   60 Hz NTSC), paced by the host clock (Pulse50Thread). On every vertical
 *   sync FrameInt calls zx8301_frame() with the exact cycle at which the
 *   frame starts; from then on the beam position is obtained by counting
 *   emulated cycles. At SPEED = 1 a PAL frame lasts 149760 cycles, and the
 *   lines and chunks never move with respect to the clock of the 68008.
 *
 * MEMORY CONTENTION (at any speed except unlimited)
 *   Follows the slot mechanism of the ql_timing module of the MiSTer QL
 *   core (Marcel Kilgus and Daniele Terdina), for the internal RAM and the
 *   peripheral registers (memaccess.c):
 *   - A line is made of 40 chunks of 12 cycles = 480 cycles (64 us).
 *   - During visible lines the ZX8301 uses 32 chunks (384 cycles) to fetch
 *     the screen; during the other lines it uses 8 chunks to refresh the
 *     DRAM.
 *   - Within a busy chunk the CPU can only start a RAM access on cycle 0 of
 *     the chunk: at most one byte every 12 cycles.
 *   - The ZX8301 decides one cycle after the CPU asserts DS. On a read DS is
 *     asserted in S2 and the decision is in time for S4 (no wait state if
 *     the RAM is free); on a write DS is asserted one cycle later, so there
 *     is always at least one wait state.
 *   - ROM and expansion RAM are not affected.
 *   - Every bus access of an instruction (program words, data, internal
 *     cycles between them) happens in the order of the 68000 (cycles68k.h),
 *     so a data access starts at the cycle it does on a real QL.
 */

#include <stddef.h>
#include "cycles68k.h"
#include "zx8301.h"

/* ---- Contention parameters (ql_timing) ---- */
#define ZX_CHUNK_CYCLES   12    /* cycles per chunk */
/* Busy chunks per line, measured on a real QL by timing a copy loop line by
 * line through the frame. */
#define ZX_CHUNKS_VIDEO   32    /* busy chunks in a visible line */
#define ZX_CHUNKS_REFRESH 8     /* busy chunks in a non visible line */
#define ZX_CPU_ACCESS     4     /* byte access without wait states */
#define ZX_READ_DECIDE    2     /* cycle of the access at which the ZX8301 decides (read) */
#define ZX_WRITE_DECIDE   3     /* ... and on a write (DS one cycle later) */

/* ---- Frame geometry ---- */
/* PAL: 256 + 15 + 6 + 35 = 312 lines; NTSC: 256 + 2 + 2 + 2 = 262 lines.
 * Lines last 64 us (PAL) and 63.2 us (NTSC). */
#define ZX_PAL_LINES      312
/* Lines from the frame interrupt to the first visible line, measured on a
 * real QL with the same copy loop: the contention of the visible lines
 * starts 32 lines after the interrupt and ends 256 lines later. */
#define ZX_PAL_FIRST      32    /* lines from the frame interrupt to the first visible line */
/* Cycles by which the chunks of the ZX8301 start before the frame does (the
 * frame starts at the cycle of its interrupt), measured on a real QL. */
#define ZX_GRID_LEAD      2
#define ZX_PAL_LINE_CYC   480
#define ZX_NTSC_LINES     262
#define ZX_NTSC_FIRST     4
#define ZX_NTSC_LINE_CYC  474
/* Line and frame length in 10.5 MHz pixel clocks: a line lasts 64 us (PAL)
 * or 63.2 us (NTSC), and a frame is a whole number of lines: 312 x 64 us =
 * 19.968 ms (50.08 Hz) or 262 x 63.2 us = 16.558 ms (60.39 Hz). At SPEED = 1
 * a PAL frame is 149760 cycles of the 68008. */
#define ZX_PAL_LINE_PX    672
#define ZX_PAL_FRAME_PX   (ZX_PAL_LINES * ZX_PAL_LINE_PX)
#define ZX_NTSC_LINE_PX   664
#define ZX_NTSC_FRAME_PX  (ZX_NTSC_LINES * ZX_NTSC_LINE_PX)

#define ZX_SPEED_NATIVE   20    /* speed = SPEED * 20 -> SPEED = 1 */

extern uint64_t ql_cycles;          /* iexl_general.c */

int zx_contention = 0;
/* Speed of the 68008 (SPEED * 20; ZX_SPEED_NATIVE = a QL). The ZX8301 keeps
 * its timing in real time: with a faster CPU each of its chunks lasts more
 * CPU cycles, with a slower one fewer. */
static int zx_speed = ZX_SPEED_NATIVE;
uint64_t zx8301_wait_total = 0;          /* wait states added (HW_TRACE) */

static int      zx_contention_cfg = 0;
static unsigned zx_hz = 50;
static unsigned zx_nlines = ZX_PAL_LINES;
static unsigned zx_first = ZX_PAL_FIRST;
static unsigned zx_line_cyc = ZX_PAL_LINE_CYC;
static unsigned zx_line_px = ZX_PAL_LINE_PX;
static unsigned zx_frame_px = ZX_PAL_FRAME_PX;
static uint64_t zx_frame = 0;       /* cycle of the last vertical sync */
static uint64_t zx_bus_t = 0;       /* estimated time of the next bus access */

/* Current line, cached to avoid a division on every access: accesses come
 * in almost always increasing order, so it rarely needs recomputing. */
static uint64_t zx_line_t0 = 0;         /* first cycle of the line */
static uint64_t zx_line_t1 = 0;         /* first cycle after the line */
static unsigned zx_line_busy = 0;       /* busy chunks in this line */


void zx8301_init(int contention, int ntsc, int vsync_lines)
{
	zx_contention_cfg = contention;
	zx_contention = 0;
	zx_hz = ntsc ? 60 : 50;
	zx_nlines = ntsc ? ZX_NTSC_LINES : ZX_PAL_LINES;
	zx_first = ntsc ? ZX_NTSC_FIRST : ZX_PAL_FIRST;
	zx_line_cyc = ntsc ? ZX_NTSC_LINE_CYC : ZX_PAL_LINE_CYC;
	zx_line_px = ntsc ? ZX_NTSC_LINE_PX : ZX_PAL_LINE_PX;
	zx_frame_px = ntsc ? ZX_NTSC_FRAME_PX : ZX_PAL_FRAME_PX;
	/* Vertical phase adjustment (ZX8301_VSYNC_LINES) */
	if (vsync_lines >= 0 &&
	    (unsigned)vsync_lines + ZX_VISIBLE_LINES <= zx_nlines)
		zx_first = (unsigned)vsync_lines;
	zx_frame = ql_cycles;
}

unsigned zx8301_hz(void)            { return zx_hz; }
unsigned zx8301_lines(void)         { return zx_nlines; }
unsigned zx8301_first_visible(void) { return zx_first; }

/* Pixel of the line at which the first word of the line is fetched (the
 * following words every 8 pixels): writes by the CPU to a word of the line
 * being scanned show in this frame only if they come before its fetch */
const int zx8301_fetch_px = 0;

uint64_t zx8301_px_cycles(uint64_t frame_len, uint64_t px)
{
	return frame_len * px / zx_frame_px;
}
unsigned zx8301_frame_cycles(void)  { return zx_nlines * zx_line_cyc; }
unsigned zx8301_speed_unit(void)    { return zx8301_frame_cycles() / ZX_SPEED_NATIVE; }

/* Cycles of the 68008 in one frame at a given speed (SPEED * 20) */
uint64_t zx8301_frame_budget(int speed)
{
	return (uint64_t)speed * zx8301_frame_cycles() / ZX_SPEED_NATIVE;
}

uint64_t zx8301_line_time(uint64_t frame_start, uint64_t frame_len,
			  unsigned vline)
{
	uint64_t pclk = (uint64_t)(zx_first + vline) * zx_line_px;

	return frame_start + frame_len * pclk / zx_frame_px;
}

void zx8301_frame(uint64_t now, int speed)
{
	/* now is the exact cycle at which the frame starts (general.c) */
	zx_frame = now - (speed > 0 ? (uint64_t)ZX_GRID_LEAD * (unsigned)speed /
					      ZX_SPEED_NATIVE
				    : 0);
	zx_line_t0 = zx_line_t1 = 0;    /* force the line to be recomputed */
	zx_speed = speed;
	/* Contention at any speed except unlimited, where there is no real time
	 * to follow */
	zx_contention = zx_contention_cfg && speed > 0;
}

static void zx_locate_line(uint64_t c)
{
	uint64_t f = c - zx_frame;
	uint64_t line = f / zx_line_cyc;

	zx_line_t0 = zx_frame + line * zx_line_cyc;
	zx_line_t1 = zx_line_t0 + zx_line_cyc;
	/* Visible lines: screen fetch; any other line (including the cycles
	 * left at the end of the frame): DRAM refresh. */
	zx_line_busy = (line >= zx_first && line < zx_first + ZX_VISIBLE_LINES)
			       ? ZX_CHUNKS_VIDEO
			       : ZX_CHUNKS_REFRESH;
}

/* The same at another speed: the cycle is converted to cycles of a QL */
static int zx_could_start_scaled(uint64_t c)
{
	uint64_t n0, line, pos;
	unsigned busy;

	if (c < zx_frame)
		return 1;
	n0 = (c - zx_frame) * ZX_SPEED_NATIVE / (uint64_t)zx_speed;
	line = n0 / zx_line_cyc;
	pos = n0 % zx_line_cyc;
	busy = (line >= zx_first && line < zx_first + ZX_VISIBLE_LINES)
		       ? ZX_CHUNKS_VIDEO
		       : ZX_CHUNKS_REFRESH;
	if (pos >= busy * ZX_CHUNK_CYCLES || (pos % ZX_CHUNK_CYCLES) == 0)
		return 1;
	/* Slower CPU: one of its cycles spans several cycles of a QL, and a
	 * chunk may start inside it */
	if (zx_speed < ZX_SPEED_NATIVE) {
		uint64_t n1 = (c + 1 - zx_frame) * ZX_SPEED_NATIVE /
			      (uint64_t)zx_speed;
		if (n1 - n0 > ZX_CHUNK_CYCLES - pos % ZX_CHUNK_CYCLES)
			return 1;
	}
	return 0;
}

/* Can the CPU start a RAM access at cycle c? (could_start) */
static int zx_could_start(uint64_t c)
{
	uint32_t x;

	if (zx_speed != ZX_SPEED_NATIVE)
		return zx_could_start_scaled(c);

	if (c < zx_line_t0 || c >= zx_line_t1 || c < zx_frame)
		zx_locate_line(c);

	x = (uint32_t)(c - zx_line_t0);
	/* Outside the busy chunks, or at the start of one */
	return x >= zx_line_busy * ZX_CHUNK_CYCLES || (x % ZX_CHUNK_CYCLES) == 0;
}

/* Wait states of a byte access starting at cycle t */
static unsigned zx_wait(uint64_t t, int is_write)
{
	uint64_t c = t + (is_write ? ZX_WRITE_DECIDE : ZX_READ_DECIDE);
	unsigned wait = is_write ? 1 : 0;       /* late DS on writes */

	while (!zx_could_start(c)) {    /* at most one chunk */
		c++;
		wait++;
	}
	return wait;
}

/* Bus accesses of the current instruction, in the order of cycles68k.h */
static const uint8_t *zx_tok;           /* next access, NULL: none */
static int zx_prog_ram;                 /* program read from the internal RAM */
/* A jump does its accesses at its end, when its destination is known */
static const uint8_t *zx_jump;          /* its accesses, NULL: none */
static int zx_dest_ram;                 /* destination in the internal RAM */
#define ZX_JUMP_DATA 4
static struct {
	uint8_t wait, bytes, is_write;
} zx_jump_data[ZX_JUMP_DATA];           /* its data accesses */
static int zx_jump_ndata;

/* Start of the last prefetch: the 68000 decides there whether it takes an
 * interrupt at the end of the instruction (zx8301_irq_in_time) */
static uint64_t zx_last_prefetch;

/* One byte access at the bus time; 'wait': it waits for the ZX8301 */
static void zx_byte(int wait, int is_write)
{
	if (wait) {
		unsigned w = zx_wait(zx_bus_t, is_write);
		zx_bus_t += ZX_CPU_ACCESS + w;
		ql_cycles += w;
		zx8301_wait_total += w;
	} else {
		zx_bus_t += ZX_CPU_ACCESS;
	}
}

/* Program words and internal cycles up to the next data access, or up to
 * the end with 'all' */
static void zx_run(int all)
{
	for (; *zx_tok; zx_tok++) {
		uint8_t t = *zx_tok;
		if (t <= CYC_TK_IDLE) {
			zx_bus_t += t;
		} else if (t == CYC_TK_IACK) {
			/* The autovector (VPA) cycle ends with the E clock (one
			 * cycle in ten), whose falling edge comes 5 cycles after
			 * the start of the frame grid, measured on a real QL: it
			 * takes 9 to 18 cycles instead of 4 */
			unsigned ph = (unsigned)((zx_bus_t - zx_frame + 5) % 10);
			unsigned d = ph < 4 ? 12 - ph : 22 - ph;

			zx_bus_t += d;
			ql_cycles += d - 4;
		} else if (t == CYC_TK_P || t == CYC_TK_PT) {
			int ram = (t == CYC_TK_P) ? zx_prog_ram : zx_dest_ram;
			zx_last_prefetch = zx_bus_t;
			zx_byte(ram, 0);
			zx_byte(ram, 0);
		} else if (!all) {
			return;
		} else if (t != CYC_TK_D) {
			/* data access not reported (no waits) */
			zx_bus_t += (t == CYC_TK_RW || t == CYC_TK_WW) ?
					    2 * ZX_CPU_ACCESS : ZX_CPU_ACCESS;
		}
	}
}

/* Resynchronise with the clock after an access outside an instruction
 * (e.g. exception stacking) or a very long instruction. ql_cycles already
 * includes the whole current instruction, so the bus is never ahead of it. */
static int zx_resync(void)
{
	if (zx_bus_t + 1024 < ql_cycles || zx_bus_t > ql_cycles) {
		zx_bus_t = ql_cycles;
		return 1;
	}
	return 0;
}

/* Data access at its place in the order of the instruction */
static void zx_data(int wait, unsigned bytes, int is_write)
{
	unsigned i;

	if (zx_resync())
		zx_tok = NULL;
	if (zx_tok) {
		zx_run(0);
		/* the tokens of this access */
		for (i = 0; i < bytes && *zx_tok >= CYC_TK_RB &&
			    *zx_tok <= CYC_TK_WW; zx_tok++)
			i += (*zx_tok == CYC_TK_RW || *zx_tok == CYC_TK_WW) ? 2 : 1;
	}
	for (i = 0; i < bytes; i++)
		zx_byte(wait, is_write);
}

void zx8301_insn(uint64_t t0, uint32_t pc_addr, unsigned op, unsigned extra)
{
	const uint8_t *tok = cyc_bus_tok + cyc_bus_order((uint16_t)op, extra);

	zx_bus_t = t0;
	zx_prog_ram = zx8301_is_ram(pc_addr);
	zx_dest_ram = zx_prog_ram;
	zx_jump_ndata = 0;
	if (*tok == CYC_TK_JUMP) {
		zx_jump = tok + 1;
		zx_tok = NULL;
		return;
	}
	zx_jump = NULL;
	zx_tok = tok;
	zx_run(0);
}

void zx8301_irq(uint64_t t0)
{
	zx_bus_t = t0;
	zx_jump_ndata = 0;
	zx_jump = cyc_bus_tok + cyc_bus_irq + 1;
	zx_tok = NULL;
}

void zx8301_insn_end(uint32_t next_pc)
{
	if (zx_jump) {
		int i;

		zx_tok = zx_jump;
		zx_jump = NULL;
		zx_dest_ram = zx8301_is_ram(next_pc);
		for (i = 0; i < zx_jump_ndata; i++)
			zx_data(zx_jump_data[i].wait, zx_jump_data[i].bytes,
				zx_jump_data[i].is_write);
	}
	if (zx_tok) {
		zx_resync();
		zx_run(1);
		zx_tok = NULL;
	}
}

/* The 68000 takes an interrupt at the end of an instruction only if the
 * request reached it before its last prefetch, the one that loads the next
 * instruction; otherwise it runs one more instruction first. On a real QL
 * the frame interrupt must arrive at least 9 cycles before that prefetch
 * starts, measured with a wait loop of TST.W (abs).L and BEQ.S. */
#define ZX_IPL_SETUP 9

int zx8301_irq_in_time(uint64_t ipl)
{
	return (int64_t)(zx_last_prefetch - ipl) >= ZX_IPL_SETUP;
}

void zx8301_data(int wait, unsigned bytes, int is_write)
{
	if (zx_jump && zx_jump_ndata < ZX_JUMP_DATA) {
		zx_jump_data[zx_jump_ndata].wait = (uint8_t)wait;
		zx_jump_data[zx_jump_ndata].bytes = (uint8_t)bytes;
		zx_jump_data[zx_jump_ndata].is_write = (uint8_t)is_write;
		zx_jump_ndata++;
		return;
	}
	zx_data(wait, bytes, is_write);
}
