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

/* Image of the disk n (1-32; the odd ones are masters, the even ones slaves) */
void qubide_set_image(int n, const char *path);
/* Is there any image? */
int qubide_has_images(void);
/* Fit the card and open the images; -1 = error, reported */
int qubide_init(void);
/* The reset line */
void qubide_reset(void);
/* The registers, at the offset from the start of the card */
uint8_t qubide_read_byte(uint32_t offset);
void qubide_write_byte(uint32_t offset, uint8_t d);
