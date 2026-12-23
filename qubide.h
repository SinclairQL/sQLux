/*
 * qubide.h - QubIDE hard disk interface for sQLux (DEVICE = IDEn,file,qubide)
 */
#pragma once

#include <stdint.h>

#define QUBIDE_PAIRS 16 /* of master and slave */
#define QUBIDE_DISKS (QUBIDE_PAIRS * 2)
#define QUBIDE_SIZE 0x4000 /* ROM and registers */
#define QUBIDE_REG_OFFSET 0x3F00 /* 16 bytes for each pair */
#define QUBIDE_REG_SIZE (QUBIDE_PAIRS * 16)

extern int qubide_mapped;
extern uint32_t qubide_base; /* where the 16K of the card are */

/* Image of the disk n (1-32; the odd ones are masters, the even ones slaves) */
void qubide_set_image(int n, const char *path);
/* Is there any image? */
int qubide_has_images(void);
/* Fit the card at base and open the images; -1 = error, reported */
int qubide_init(uint32_t base);
/* The reset line */
void qubide_reset(void);
uint8_t qubide_read_byte(uint32_t addr);
void qubide_write_byte(uint32_t addr, uint8_t d);

static inline int qubide_is_reg(uint32_t addr)
{
	return qubide_mapped &&
	       (addr - qubide_base - QUBIDE_REG_OFFSET) < QUBIDE_REG_SIZE;
}
