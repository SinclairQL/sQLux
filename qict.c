/*
 * qict.c - 1K RAM block at $000000 for sQLux (QICTMODULE = 1)
 *
 * The first 1K of the address space has RAM that sees every write, while
 * the reads go to the ROM. A T type latch, cleared by the reset, flips with
 * any write to $3FE: while it is set the RAM is paged over the ROM for
 * reading, so the first 1K is RAM.
 *
 * The CPU fetches its instructions straight from memBase, so the block that
 * is paged in is the one that lives in memBase: the ROM is kept aside while
 * the RAM is visible.
 */
#include <string.h>

#include "QL68000.h"
#include "qict.h"

int qict_mapped = 0;

static uint8_t qict_ram[QICT_SIZE];
static uint8_t qict_rom[QICT_SIZE];
static int qict_latch = 0;

void qict_init(void)
{
	memset(qict_ram, 0, sizeof(qict_ram));
	qict_latch = 0;
	qict_mapped = 1;
}

void qict_reset(void)
{
	/* the caller restores the ROM in memBase, the RAM keeps its data */
	qict_latch = 0;
}

/* a byte written into the 1K block; the latch flips with a write to $3FE */
void qict_write_byte(uint32_t addr, uint8_t d)
{
	if (addr >= QICT_SIZE)
		return;

	qict_ram[addr] = d;
	if (qict_latch)
		*((uint8_t *)memBase + addr) = d;

	if (addr == QICT_LATCH_ADDR) {
		if (qict_latch) {
			memcpy(memBase, qict_rom, QICT_SIZE);
		} else {
			memcpy(qict_rom, memBase, QICT_SIZE);
			memcpy(memBase, qict_ram, QICT_SIZE);
		}
		qict_latch ^= 1;
	}
}
