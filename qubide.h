/*
 * qubide.h - QubIDE hard disk interface for sQLux (DEVICE = IDEn,file,qubide)
 */
#pragma once

#include <stdint.h>

#define QUBIDE_PAIRS 16 /* of master and slave */
#define QUBIDE_DISKS (QUBIDE_PAIRS * 2)
#define QUBIDE_REG_BASE 0xFF00 /* 16 bytes for each pair */
#define QUBIDE_REG_SIZE (QUBIDE_PAIRS * 16)

extern int qubide_mapped;

/* Image of the disk n (1-32; the odd ones are masters, the even ones slaves) */
void qubide_set_image(int n, const char *path);
/* Open the images and fit the card if there are any; -1 = error, reported */
int qubide_init(void);
/* The reset line */
void qubide_reset(void);
uint8_t qubide_read_byte(uint32_t addr);
void qubide_write_byte(uint32_t addr, uint8_t d);

static inline int qubide_is_reg(uint32_t addr)
{
	return qubide_mapped && (addr - QUBIDE_REG_BASE) < QUBIDE_REG_SIZE;
}
