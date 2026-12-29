/*
 * expcard.h - expansion cards: a ROM and, optionally, I/O registers in a 16K
 * block of the address space of the QL
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "sds.h"

#define CARD_SHIFT 14
#define CARD_SIZE (1u << CARD_SHIFT)
#define CARD_BLOCKS (0x1000000 >> CARD_SHIFT)

/* The ROM image is at the start of the block, with up to 16K, and the
 * registers anywhere in it: 8K of ROM and 8K of I/O, 12K and 4K, all the
 * block but 256 bytes... The registers hide what the image has under them,
 * so it can be the whole EPROM. The rest of the block reads as 0. */
struct expcard {
	const char *name;
	const char *option; /* NAME = file[,address] */
	uint32_t io_offset; /* from the start of the block, even */
	uint32_t io_size; /* even, 0 = only ROM */
	/* offset is from the start of the block */
	uint8_t (*read)(uint32_t offset);
	void (*write)(uint32_t offset, uint8_t d);
	int (*init)(void); /* once, 0 = ok; can be NULL */
	void (*reset)(void); /* the reset line; can be NULL */
	int boots; /* its ROM takes over the boot, see bootPatchCard() */

	sds rom; /* NULL = the card is not fitted */
	uint32_t at; /* the address of the option, 0 = auto */
	uint32_t base; /* where it is, 0 = not placed */
	uint8_t *image; /* its block as loaded, for emulatorReset() */
};

/* The card with registers in each 16K block, NULL = none (memaccess.c) */
extern const struct expcard *expcard_block[CARD_BLOCKS];

/* The card that has a register at addr, NULL = none */
static inline const struct expcard *expcard_io(uint32_t addr)
{
	const struct expcard *c =
		expcard_block[(addr >> CARD_SHIFT) & (CARD_BLOCKS - 1)];

	return c && (addr & (CARD_SIZE - 1)) - c->io_offset < c->io_size ?
		       c :
		       NULL;
}
