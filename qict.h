/*
 * qict.h - 1K RAM block at $000000 for sQLux (QICTMODULE)
 */
#pragma once

#include <stdint.h>

#define QICT_SIZE 0x400
#define QICT_LATCH_ADDR 0x3FE

extern int qict_mapped;

void qict_init(void);
/* reset line: the latch is cleared, the ROM is read again */
void qict_reset(void);
void qict_write_byte(uint32_t addr, uint8_t d);

static inline int qict_is_ram(uint32_t addr)
{
	return qict_mapped && addr < QICT_SIZE;
}
