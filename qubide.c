/*
 * qubide.c - QubIDE hard disk interface for sQLux (DEVICE = IDEn,file,qubide)
 *
 * What is emulated is the interface and the disks, not the firmware: the ROM
 * of the QubIDE is loaded with QUBIDEROM and runs on the emulated 68008. The
 * card takes 16K, in the ROM port or anywhere else out of the RAM (the ROM
 * works at any address). As with a drive expander, there are up to 16 pairs
 * of master and slave, and the registers of the pair n (0-15) are at
 * $3F00 + 16 * n from the start of the card:
 *
 *    +0    read:  alternate status
 *          write: device control (bit 2 = software reset)
 *    +1    error (read), features (write)
 *    +2    sector count
 *    +3    sector number
 *    +4/5  cylinder, low and high
 *    +6    drive and head
 *    +7    status (read), command (write)
 *    +8-15 data, 16 bits: the even byte moves the word and the odd one is the
 *          other half of it
 *
 * The disk 2n + 1 is the master of the pair n and the disk 2n + 2 its slave,
 * as the ROM numbers them. Both see the writes to the registers, and the one
 * selected by bit 4 of +6 runs the command.
 *
 * The disks are raw images of 512 byte sectors. The sectors are addressed by
 * cylinder, head and sector (the ROMs of the QubIDE) or by LBA (QubATA). The
 * geometry is the one in the QLW1 header of the image, if it has one, or 16
 * heads and 63 sectors per track.
 *
 * The images have the byte order of a PC, as the dump of a real disk: the 16
 * bits of the IDE bus are a big endian word for the 68008, so the two bytes
 * of each word are swapped in the file and it starts with LQ1W. The images
 * that start with QLW1 (in the order of the QL) are used as they are.
 *
 * Every command ends at once: the busy bit is never seen and there are no
 * interrupts. Only the commands that the ROMs need are implemented:
 * recalibrate, read, write, seek, diagnostics, initialise drive parameters
 * and identify.
 */

#define _FILE_OFFSET_BITS 64

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "qubide.h"

#define SECTOR 512
#define HEADS 16
#define SPT 63
#define MAX_CYLS 16383 /* that a disk tells, the LBA goes on */
#define HEAD_LBA 0x40 /* in the drive and head register */

#define ST_ERR 0x01
#define ST_DRQ 0x08
#define ST_READY 0x50 /* DRDY and DSC */

#define ER_OK 0x01 /* diagnostics passed */
#define ER_ABRT 0x04
#define ER_IDNF 0x10

enum { R_COUNT = 2, R_SECTOR, R_CYL_LO, R_CYL_HI, R_HEAD, R_CMD };

struct disk {
	FILE *img; /* NULL = there is no disk */
	int ro;
	int swap; /* the bytes of the words are swapped in the file */
	long long sectors;
	int id_heads, id_spt; /* real geometry */
	uint8_t status, error;
	int heads, spt; /* of the current translation */
};

struct pair {
	struct disk disks[2]; /* master and slave */
	uint8_t r[8];
	uint8_t buf[SECTOR];
	int pos; /* next byte of buf; SECTOR = no transfer */
	int writing;
	int left; /* sectors to go, with the current one */
	uint8_t data_lo; /* odd byte of the last word read */
	uint8_t data_hi; /* even byte of the word that is being written */
};

int qubide_mapped = 0;
uint32_t qubide_base = 0;

static struct pair pairs[QUBIDE_PAIRS];
static char *images[QUBIDE_DISKS];

static struct disk *cur(struct pair *p)
{
	return &p->disks[(p->r[R_HEAD] >> 4) & 1];
}

static int trace_on(void)
{
	static int tr = -1;

	if (tr < 0)
		tr = getenv("QUBIDE_TRACE") ? atoi(getenv("QUBIDE_TRACE")) : 0;
	return tr;
}

static void fail(struct pair *p, uint8_t e)
{
	cur(p)->status = ST_READY | ST_ERR;
	cur(p)->error = e;
	p->pos = SECTOR;
	p->left = 0;
}

static void soft_reset(struct pair *p)
{
	int i;

	for (i = 0; i < 2; i++) {
		p->disks[i].status = ST_READY;
		p->disks[i].error = ER_OK;
	}
	memset(p->r, 0, sizeof(p->r));
	p->r[R_COUNT] = p->r[R_SECTOR] = 1;
	p->pos = SECTOR;
	p->left = 0;
}

void qubide_reset(void)
{
	int n, i;

	for (n = 0; n < QUBIDE_PAIRS; n++) {
		for (i = 0; i < 2; i++) {
			struct disk *d = &pairs[n].disks[i];

			d->heads = d->id_heads;
			d->spt = d->id_spt;
		}
		soft_reset(&pairs[n]);
	}
}

void qubide_set_image(int n, const char *path)
{
	if (n < 1 || n > QUBIDE_DISKS)
		return;
	free(images[n - 1]);
	images[n - 1] = strdup(path);
}

static void swap_bytes(uint8_t *b, int n)
{
	int i;

	for (i = 0; i < n; i += 2) {
		uint8_t t = b[i];

		b[i] = b[i + 1];
		b[i + 1] = t;
	}
}

static int open_disk(struct disk *d, const char *path)
{
	uint8_t h[64];

	d->ro = 0;
	d->img = fopen(path, "r+b");
	if (!d->img) {
		d->img = fopen(path, "rb");
		d->ro = 1;
	}
	if (!d->img)
		return -1;
	setvbuf(d->img, NULL, _IONBF, 0);
	d->id_heads = HEADS;
	d->id_spt = SPT;
	d->swap = 1;
	if (fread(h, 1, sizeof(h), d->img) == sizeof(h)) {
		if (!memcmp(h, "QLW1", 4))
			d->swap = 0;
		else
			swap_bytes(h, sizeof(h));
		if (!memcmp(h, "QLW1", 4) && h[0x1B] && h[0x2A] &&
		    h[0x2A] <= 16) {
			d->id_spt = h[0x1B];
			d->id_heads = h[0x2A];
		}
	}
	if (fseeko(d->img, 0, SEEK_END))
		return -1;
	d->sectors = (long long)ftello(d->img) / SECTOR;
	/* one cylinder at least */
	return d->sectors < d->id_heads * d->id_spt ? -1 : 0;
}

int qubide_has_images(void)
{
	int i;

	for (i = 0; i < QUBIDE_DISKS; i++)
		if (images[i])
			return 1;
	return 0;
}

int qubide_init(uint32_t base)
{
	int i;

	for (i = 0; i < QUBIDE_DISKS; i++) {
		if (!images[i])
			continue;
		if (open_disk(&pairs[i / 2].disks[i & 1], images[i])) {
			fprintf(stderr,
				"Error: the image %s of IDE%d can not be opened, or it is too small\n",
				images[i], i + 1);
			return -1;
		}
		if ((i & 1) && !images[i - 1])
			fprintf(stderr,
				"SQLUX WARNING: IDE%d is a slave without its master IDE%d, the ROM will not find it\n",
				i + 1, i);
	}
	qubide_base = base;
	qubide_mapped = 1;
	if (qubide_has_images() && !images[0])
		fprintf(stderr, "SQLUX WARNING: the QubIDE needs IDE1\n");
	qubide_reset();
	return 0;
}

/* Position of the image at the sector of the registers; 0 = there is one */
static int seek_sector(struct pair *p)
{
	struct disk *d = cur(p);
	long long cyl = (p->r[R_CYL_HI] << 8) | p->r[R_CYL_LO], n;
	int head = p->r[R_HEAD] & 15, sec = p->r[R_SECTOR];

	if (p->r[R_HEAD] & HEAD_LBA) {
		n = ((long long)head << 24) | (cyl << 8) | sec;
	} else {
		if (sec < 1 || sec > d->spt || head >= d->heads)
			return -1;
		n = (cyl * d->heads + head) * d->spt + sec - 1;
	}
	if (n >= d->sectors)
		return -1;
	return fseeko(d->img, (off_t)n * SECTOR, SEEK_SET);
}

/* Get ready to transfer the sector of the registers */
static void start_sector(struct pair *p)
{
	struct disk *d = cur(p);

	if (seek_sector(p) ||
	    (!p->writing && fread(p->buf, 1, SECTOR, d->img) != SECTOR)) {
		fail(p, ER_IDNF);
		return;
	}
	if (!p->writing && d->swap)
		swap_bytes(p->buf, SECTOR);
	p->pos = 0;
	d->status = ST_READY | ST_DRQ;
}

/* The buffer has been transferred: go on with the next sector */
static void end_sector(struct pair *p)
{
	struct disk *d = cur(p);
	uint8_t *r = p->r;

	d->status = ST_READY;
	if (--p->left <= 0)
		return;
	if (r[R_HEAD] & HEAD_LBA) {
		if (++r[R_SECTOR] == 0 && ++r[R_CYL_LO] == 0 &&
		    ++r[R_CYL_HI] == 0)
			r[R_HEAD] = (r[R_HEAD] & 0xF0) | ((r[R_HEAD] + 1) & 15);
	} else if (++r[R_SECTOR] > d->spt) {
		r[R_SECTOR] = 1;
		if ((r[R_HEAD] & 15) + 1 < d->heads) {
			r[R_HEAD]++;
		} else {
			r[R_HEAD] &= 0xF0;
			if (++r[R_CYL_LO] == 0)
				r[R_CYL_HI]++;
		}
	}
	start_sector(p);
}

static void put_word(uint8_t *buf, int word, unsigned v)
{
	buf[word * 2] = (uint8_t)(v >> 8);
	buf[word * 2 + 1] = (uint8_t)v;
}

static void identify(struct pair *p)
{
	struct disk *d = cur(p);
	long long cyls = d->sectors / (d->id_heads * d->id_spt);
	long long lba = d->sectors > 0x0FFFFFFF ? 0x0FFFFFFF : d->sectors;
	int num = (int)(p - pairs) * 2 + (int)(d - p->disks) + 1;
	char text[41];

	if (cyls > MAX_CYLS)
		cyls = MAX_CYLS;
	memset(p->buf, 0, SECTOR);
	put_word(p->buf, 0, 0x0040); /* fixed disk */
	put_word(p->buf, 1, (unsigned)cyls);
	put_word(p->buf, 3, (unsigned)d->id_heads);
	put_word(p->buf, 6, (unsigned)d->id_spt);
	snprintf(text, sizeof(text), "%-20d", num); /* serial number */
	memcpy(p->buf + 10 * 2, text, 20);
	memcpy(p->buf + 23 * 2, "1.0     ", 8); /* firmware */
	snprintf(text, sizeof(text), "sQLux IDE%-31d", num); /* model */
	memcpy(p->buf + 27 * 2, text, 40);
	put_word(p->buf, 49, 0x0200); /* LBA */
	put_word(p->buf, 53, 1); /* the words 54-58 are valid */
	put_word(p->buf, 54, (unsigned)cyls);
	put_word(p->buf, 55, (unsigned)d->heads);
	put_word(p->buf, 56, (unsigned)d->spt);
	put_word(p->buf, 57, (unsigned)(cyls * d->heads * d->spt) & 0xFFFF);
	put_word(p->buf, 58, (unsigned)(cyls * d->heads * d->spt) >> 16);
	put_word(p->buf, 60, (unsigned)lba & 0xFFFF);
	put_word(p->buf, 61, (unsigned)lba >> 16);
	p->writing = 0;
	p->left = 1;
	p->pos = 0;
	d->status = ST_READY | ST_DRQ;
}

static void command(struct pair *p, uint8_t c)
{
	struct disk *d = cur(p);
	uint8_t *r = p->r;

	if (trace_on())
		fprintf(stderr, "QUBIDE IDE%d cmd %02x %s c%d h%d s%d n%d\n",
			(int)(p - pairs) * 2 + (int)(d - p->disks) + 1, c,
			r[R_HEAD] & HEAD_LBA ? "lba" : "chs",
			(r[R_CYL_HI] << 8) | r[R_CYL_LO], r[R_HEAD] & 15,
			r[R_SECTOR], r[R_COUNT]);

	if (c == 0x90) { /* diagnostics, for both disks */
		soft_reset(p);
		return;
	}
	if (!d->img)
		return;

	d->status = ST_READY;
	d->error = 0;
	p->pos = SECTOR;
	p->left = 0;

	switch (c) {
	case 0x20: /* read sectors */
	case 0x21:
	case 0x30: /* write sectors */
	case 0x31:
		p->writing = (c & 0x10) != 0;
		if (p->writing && d->ro) {
			fail(p, ER_ABRT);
			break;
		}
		p->left = r[R_COUNT] ? r[R_COUNT] : 256;
		start_sector(p);
		break;
	case 0x91: /* initialise drive parameters */
		d->heads = (r[R_HEAD] & 15) + 1;
		d->spt = r[R_COUNT] ? r[R_COUNT] : SPT;
		break;
	case 0xEC:
		identify(p);
		break;
	default:
		if ((c & 0xF0) != 0x10 && (c & 0xF0) != 0x70)
			fail(p, ER_ABRT); /* not recalibrate nor seek */
	}
}

uint8_t qubide_read_byte(uint32_t addr)
{
	struct pair *p = &pairs[(addr >> 4) & (QUBIDE_PAIRS - 1)];
	unsigned a = addr & 15;

	if (a >= 8) {
		uint8_t hi;

		if (a & 1)
			return p->data_lo;
		if (p->writing || p->pos >= SECTOR) {
			p->data_lo = 0;
			return 0;
		}
		hi = p->buf[p->pos];
		p->data_lo = p->buf[p->pos + 1];
		p->pos += 2;
		if (p->pos == SECTOR)
			end_sector(p);
		return hi;
	}

	/* a disk that is not there reads as 0: neither busy nor ready */
	if (!cur(p)->img)
		return 0;
	if (a == 0 || a == R_CMD)
		return cur(p)->status;
	if (a == 1)
		return cur(p)->error;
	return p->r[a];
}

void qubide_write_byte(uint32_t addr, uint8_t d)
{
	struct pair *p = &pairs[(addr >> 4) & (QUBIDE_PAIRS - 1)];
	unsigned a = addr & 15;

	if (a >= 8) {
		if (!(a & 1)) {
			p->data_hi = d;
			return;
		}
		if (!p->writing || p->pos >= SECTOR)
			return;
		p->buf[p->pos] = p->data_hi;
		p->buf[p->pos + 1] = d;
		p->pos += 2;
		if (p->pos == SECTOR) {
			if (cur(p)->swap)
				swap_bytes(p->buf, SECTOR);
			if (seek_sector(p) ||
			    fwrite(p->buf, 1, SECTOR, cur(p)->img) != SECTOR)
				fail(p, ER_ABRT);
			else
				end_sector(p);
		}
	} else if (a == 0) {
		if (d & 4)
			soft_reset(p);
	} else if (a == R_CMD) {
		command(p, d);
	} else if (a != 1) {
		p->r[a] = d;
	}
}
