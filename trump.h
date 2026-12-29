/*
 * trump.h - Miracle Systems Trump Card disk interface for sQLux
 */
#ifndef TRUMP_H
#define TRUMP_H

#include <stdint.h>

#define TRUMP_ROM_SIZE   0x8000
#define TRUMP_ROM_BASE   0x10000 /* always */
#define TRUMP_WIN_BASE   0xC0000 /* while the paging latch P13 is 0 */
#define TRUMP_IO_BASE    0x1C000 /* WD1770 ($1C000-$1DFFF), control ($1E000-$1FFFF) */
#define TRUMP_IO_END     0x20000
#define TRUMP_DRIVES     4 /* the fourth one fits the 74LS138 add-on */

extern int trump_mapped;

/* The ROM has been loaded in memBase at $10000 */
void trump_init(void);
/* The ROM at $10000 has been patched, before the QL starts */
void trump_rom_changed(void);
/* Image of the disk in drive unit (1-4). Unit 4 fits the four drives
 * add-on, so all of them have to be attached before the ROM starts */
void trump_attach(int unit, const char *path);
/* The reset line: latches, FDC and drive control */
void trump_reset(void);
/* The frame interrupt (50 Hz): the motor timeout of the WD1770 */
void trump_frame(void);

/* Any bus cycle to an address that may concern the card (see trump_hit) */
void trump_touch(uint32_t addr);
int  trump_read(uint32_t addr, uint8_t *v);  /* 1 = *v is the answer */
int  trump_write(uint32_t addr, uint8_t d);  /* 1 = the card took it */

static inline int trump_hit(uint32_t a)
{
	return trump_mapped &&
	       ((a - 0xC000u) < 0x14000u || (a - TRUMP_WIN_BASE) < 0x8000u);
}

static inline int trump_is_reg(uint32_t a)
{
	return (a - TRUMP_IO_BASE) < (TRUMP_IO_END - TRUMP_IO_BASE);
}

#endif
