/*
 * trump.c - Miracle Systems Trump Card disk interface for sQLux (TRUMPROM)
 *
 * What is emulated is the interface, not the firmware: the ROM of the card
 * (TC V2.19, 32K with the Toolkit II inside) runs on the emulated 68008 and
 * drives the same chips as on the real card, following the schematic of the
 * Trump Card v2 clone:
 *
 *  - the ROM is always at $10000-$17FFF. A second copy shows at
 *    $C0000-$C7FFF while the paging latch P13 is 0, as the JS ROMs only look
 *    for hardware expansions there. The GAL (chip 1) has two latches:
 *       P16  set (1) by the reset, cleared by any access to $10000-$13FFF
 *       P13  set (1) by the reset, cleared by an access to $C000-$FFFF (the
 *            ROM port) while P16 = 1, set again by an access to $10000-$17FFF
 *    so after the reset the first look at the ROM port pages the ROM in at
 *    $C0000 and the first access to the real position pages it out (and
 *    locks it, until the next reset).
 *  - a WD1770 at $1C000 (A0/A1 select status/command, track, sector and
 *    data; the 8K are decoded, so the registers repeat). INTRQ and DRQ are
 *    not wired: the ROM polls the status register.
 *  - the drive control latches (two 74F175) at $1E000, write only:
 *       D0 = DS1  D1 = DS0  D2 = motor on  D3 = head (1 = side 1)
 *       D4 = DS3  D5 = DS2
 *    The drive units of the ROM are 1 = DS0, 2 = DS1, 3 = DS3 (4 = DS2 is
 *    not fitted).
 *  - the four drives add-on, a 74LS138 that decodes D0 and D1 while the motor
 *    is on. It is fitted only if there is a FLP4. The ROM looks for it when it
 *    starts: with the latches at 0 (motor off, no drive selected) it gives a
 *    Step-In and tests TR00. If it is active the add-on is there, and the
 *    units 1-4 are selected with D1 D0 = 00, 10, 01 and 11; if not, it uses
 *    the lines directly, as above.
 *
 * The drives take the image of a DEVICE = FLPn,file,qdos-native (n = 1-4).
 * It is the same raw image of the host driver: cylinder after cylinder, the
 * 9 sectors of side 0 and then the 9 of side 1 (512 bytes each, sector
 * numbers 1-9 on both sides).
 *
 * Timing model: the 200 ms revolution (300 rpm, 6250 bytes of 32 us per
 * track) runs with the emulated 68008 cycles (ql_cycles). The index pulse,
 * the position of every sector on the track, the 6 index pulses of the
 * spin-up, the step rates, the head settling and the 9 index pulses that the
 * chip keeps the motor on are all kept, so that the loops of the ROM behave
 * as on the real thing. The data register is lenient: a byte that the CPU
 * does not read in time is held instead of lost.
 *
 * The chip is simulated lazily, up to the cycle of every access to it.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#include "QL68000.h"
#include "memaccess.h"
#include "trump.h"
#include "zx8301.h"

/* The floppy controller of the card: 1770 or 1772. They only differ in the
 * step rates of the bits 10 and 11 (20 and 30 ms, or 2 and 3 ms) and in the
 * head settling (30 ms, or 15 ms) */
#define TRUMP_FDC 1770

extern uint64_t ql_cycles; /* iexl_general.c */

int trump_mapped = 0;

/* TRUMP_TRACE=1 in the environment prints the accesses to the card, 2 also
 * the jumps into its ROM */
static int tr = -1;

static int tr_level(void)
{
	if (tr < 0)
		tr = getenv("TRUMP_TRACE") ? atoi(getenv("TRUMP_TRACE")) : 0;
	return tr;
}

#define TRACEL(lvl, fmt, ...)                                                  \
	do {                                                                   \
		if (tr_level() >= (lvl))                                       \
			printf("TRUMP %10llu: " fmt,                           \
			       (unsigned long long)ql_cycles, ##__VA_ARGS__);  \
	} while (0)
#define TRACE(fmt, ...) TRACEL(1, fmt, ##__VA_ARGS__)
#define TRACE2(fmt, ...) TRACEL(2, fmt, ##__VA_ARGS__)

/* ------------------------------------------------------------------ */
/* time                                                                */

#define T_US(x) ((uint64_t)(x) * ZX_CPU_HZ / 1000000u)
#define REV_T T_US(200000) /* one turn */
#define BYTE_T T_US(32) /* MFM, double density */
#define IDXW_T T_US(2000) /* width of the index pulse */
#define TRK_BYTES 6250
#define NEVER UINT64_MAX

/* the layout of a track as the ROM formats it (flp_track_format_table):
 * the ID field of sector r starts at ID_START(r) and takes 7 bytes */
#define ID_START(r) (75 + ((r) - 1) * 658)
#define ID_LEN 7
#define DATA_DELAY 39 /* from the end of the ID to the first data byte */

#define MAXCYL 84

/* ------------------------------------------------------------------ */
/* the ROM and its paging                                              */

static uint8_t rom[TRUMP_ROM_SIZE];
static uint8_t win_save[TRUMP_ROM_SIZE]; /* what the window hides */
static int p13 = 1; /* 0 = ROM paged in at $C0000 */
static int p16 = 1;

static uint8_t *mem(void)
{
	return (uint8_t *)memBase;
}

static void win_page(int in)
{
	if (in == !p13)
		return;
	TRACE("ROM %s $C0000\n", in ? "in at" : "out of");
	if (in) {
		memcpy(win_save, mem() + TRUMP_WIN_BASE, TRUMP_ROM_SIZE);
		memcpy(mem() + TRUMP_WIN_BASE, rom, TRUMP_ROM_SIZE);
	} else {
		memcpy(mem() + TRUMP_WIN_BASE, win_save, TRUMP_ROM_SIZE);
	}
	p13 = !in;
}

static inline int in_window(uint32_t a)
{
	return (a - TRUMP_WIN_BASE) < TRUMP_ROM_SIZE;
}

/* chip 1: the latches follow the bus cycles */
static void gal_access(uint32_t a)
{
	if (a >= 0x10000 && a < 0x18000) {
		if (a < 0x14000 && p16) {
			TRACE("P16 = 0\n");
			p16 = 0;
		}
		win_page(0); /* P13 = 1 */
	} else if (a >= 0xC000 && a < 0x10000) {
		if (p16)
			win_page(1); /* P13 = 0 */
	}
}

/* ------------------------------------------------------------------ */
/* the drives and their images                                         */

typedef struct {
	int defined; /* a DEVICE FLPn,...,qdos-native has been given */
	char *path;
	int cyl; /* head position */
	/* what the image is, see probe() */
	int disk, wprot, sides, spt, img_spc, cyls;
	long size;
} drive_t;

static drive_t drv[TRUMP_DRIVES];
static int warned_hd[TRUMP_DRIVES];

static int be16(const uint8_t *p)
{
	return (p[0] << 8) | p[1];
}

static void probe(drive_t *d)
{
	struct stat st;
	FILE *fp;
	uint8_t h[512];

	d->disk = 0;
	if (!d->defined || stat(d->path, &st) != 0 || !S_ISREG(st.st_mode))
		return;
	d->size = st.st_size;
	d->wprot = access(d->path, W_OK) != 0;
	d->spt = 9;
	d->sides = 2;
	d->img_spc = 18;
	d->cyls = 80;
	if (d->size >= 512 && (fp = fopen(d->path, "rb")) != NULL) {
		size_t n = fread(h, 1, sizeof(h), fp);

		fclose(fp);
		if (n == sizeof(h) && h[0] == 'Q' && h[1] == 'L') {
			int unit = (int)(d - drv);

			if (h[2] == '5' && h[3] == 'B') {
				if (!warned_hd[unit]++)
					fprintf(stderr,
						"TRUMPROM: %s is a high density disk, the Trump Card cannot read it\n",
						d->path);
				return;
			}
			if (h[2] == '5' && h[3] == 'A') {
				int tracks = be16(h + 30);

				if (tracks > 0 && tracks <= MAXCYL)
					d->cyls = tracks;
				if (be16(h + 26) == 9 && be16(h + 28) == 9) {
					/* single sided, with or without the slot
					 * of the unused side in the image */
					d->sides = 1;
					d->img_spc =
						d->size == (long)d->cyls * 18 * 512 ?
							18 :
							9;
				}
			}
		}
	}
	d->disk = 1;
}

/* where a sector is in the image; 0 if it is not there */
static int sec_off(drive_t *d, int cyl, int side, int sec, long *off)
{
	if (cyl < 0 || cyl >= d->cyls || side < 0 || side >= d->sides ||
	    sec < 1 || sec > d->spt)
		return 0;
	*off = ((long)cyl * d->img_spc + side * 9 + (sec - 1)) * 512L;
	return *off + 512 <= d->size;
}

static int sec_read(drive_t *d, int cyl, int side, int sec, uint8_t *buf)
{
	long off;
	FILE *fp;
	int ok = 0;

	if (!sec_off(d, cyl, side, sec, &off))
		return 0;
	if ((fp = fopen(d->path, "rb")) != NULL) {
		ok = fseek(fp, off, SEEK_SET) == 0 &&
		     fread(buf, 1, 512, fp) == 512;
		fclose(fp);
	}
	return ok;
}

static FILE *open_rw(drive_t *d)
{
	return fopen(d->path, "r+b");
}

/* the sectors that a Write Track has put on the disk. The data are those of
 * the formatting program: the A1 sync (F5), FE and the ID (track, side,
 * sector, length), and the A1 sync, FB and the data of the sector */
static int is_a1(uint8_t b)
{
	return b == 0xF5 || b == 0xA1;
}

static void write_track(drive_t *d, int cyl, int side, const uint8_t *b, int n)
{
	FILE *fp;
	long full = 80L * 18 * 512;
	int i, j;

	if (d->wprot || (fp = open_rw(d)) == NULL)
		return;
	/* a new image is a full raw image, as the host driver expects it */
	if (d->size == 0) {
		fseek(fp, full - 1, SEEK_SET);
		fputc(0, fp);
		fflush(fp);
		d->size = full;
	}
	for (i = 0; i + 8 < n; i++) {
		int r, nn;

		if (!(is_a1(b[i]) && is_a1(b[i + 1]) && is_a1(b[i + 2]) &&
		      b[i + 3] == 0xFE))
			continue;
		r = b[i + 6];
		nn = b[i + 7];
		for (j = i + 8; j + 3 < n && j < i + 8 + 90; j++) {
			if (is_a1(b[j]) && is_a1(b[j + 1]) && is_a1(b[j + 2]) &&
			    (b[j + 3] == 0xFB || b[j + 3] == 0xF8)) {
				int k = j + 4;
				long off;

				if (nn == 2 && k + 512 <= n && r >= 1 &&
				    r <= 9 && cyl < d->cyls &&
				    side < d->sides) {
					off = ((long)cyl * d->img_spc +
					       side * 9 + (r - 1)) *
					      512L;
					if (fseek(fp, off, SEEK_SET) == 0)
						fwrite(b + k, 1, 512, fp);
				}
				i = k;
				break;
			}
			if (b[j] == 0xFE)
				break;
		}
	}
	fclose(fp);
	probe(d);
}

static int sec_write(drive_t *d, int cyl, int side, int sec, const uint8_t *buf)
{
	long off;
	FILE *fp;
	int ok = 0;

	if (d->wprot || !sec_off(d, cyl, side, sec, &off))
		return 0;
	if ((fp = open_rw(d)) != NULL) {
		ok = fseek(fp, off, SEEK_SET) == 0 &&
		     fwrite(buf, 1, 512, fp) == 512;
		fclose(fp);
	}
	return ok;
}

/* ------------------------------------------------------------------ */
/* the drive control latches                                           */

static uint8_t ctl = 0;

/* the 74LS138 add-on is fitted with the fourth drive */
static int addon(void)
{
	return drv[3].defined;
}

static drive_t *seld(void)
{
	if (addon()) {
		/* the drive of every value of D1 D0 */
		static const uint8_t unit[4] = { 0, 2, 1, 3 };

		return (ctl & 4) ? &drv[unit[ctl & 3]] : NULL;
	}
	if (ctl & 0x02)
		return &drv[0]; /* DS0 */
	if (ctl & 0x01)
		return &drv[1]; /* DS1 */
	if (ctl & 0x10)
		return &drv[2]; /* DS3 */
	return NULL;
}

static drive_t *seld_def(void)
{
	drive_t *d = seld();

	return d && d->defined ? d : NULL;
}

/* the disk turns: there is an image in the selected drive and the motor is on */
static int src_index(void)
{
	drive_t *d = seld_def();

	return d && (ctl & 4) && d->disk;
}

static int side_sel(void)
{
	return (ctl >> 3) & 1;
}

static int tr00(void)
{
	drive_t *d = seld_def();

	/* with no drive selected the add-on holds the line active: that is how
	 * the ROM knows that it is there */
	if (addon() && !(ctl & 4))
		return 1;
	return d && d->cyl == 0;
}

/* ------------------------------------------------------------------ */
/* the WD1770                                                          */

enum {
	PH_IDLE,
	PH_SPIN, /* waiting for the index pulses of the spin-up */
	PH_DELAY, /* head settling (E flag) */
	PH_STEP, /* a step is under way */
	PH_VERIFY, /* settling before the verify */
	PH_RDATA, /* bytes for the CPU */
	PH_WWAIT, /* write sector: ID found, waiting to ask for the data */
	PH_WDATA, /* bytes from the CPU */
	PH_END, /* the command finishes at t_ev */
	PH_STUCK, /* waits for a turning disk: only a Force Interrupt ends it */
	PH_WT_FIRST, /* write track: waiting for the first byte */
	PH_WT_IDX, /* ...and for the index pulse */
	PH_WT_DATA,
	PH_WT_TAIL /* the track is full, the index pulse is not here yet */
};

enum { OP_RESTORE, OP_SEEK, OP_STEP };

#define ST_BUSY 0x01
#define ST_DRQ 0x02

static struct {
	uint8_t trk, sec, data, cmd;
	int busy, drq, type; /* type: status of 1 = type I, 2/3 = the rest */
	int crc, rnf, lost, wp, wfault, s5;
	int mo; /* the motor on of the chip, not the drive control bit */
	int idle_cnt; /* frames with the motor on and no command */

	int phase;
	uint64_t t_ev, t_cur;
	int op, steps, dir_in, uflag, vflag, rate;
	int hflag, eflag, mflag;
	int need_idx;
	uint64_t wait_from;
	void (*resume)(void);

	uint8_t buf[TRK_BYTES + 16];
	int len, pos;
	uint64_t next_t, last_arr, t_start;
	int wt_cyl, wt_side;
} f;

/* the step rates of the bits r1 r0 and the head settling, in us */
#if TRUMP_FDC == 1770
static const int step_us[4] = { 6000, 12000, 20000, 30000 };
#define SETTLE_US 30000
#elif TRUMP_FDC == 1772
static const int step_us[4] = { 6000, 12000, 2000, 3000 };
#define SETTLE_US 15000
#else
#error "TRUMP_FDC must be 1770 or 1772"
#endif

static void fdc_run(uint64_t now);

static void end_at(uint64_t t)
{
	f.phase = PH_END;
	f.t_ev = t;
}

static void stuck(void (*resume)(void))
{
	f.phase = PH_STUCK;
	f.resume = resume;
}

static void finish(uint64_t t)
{
	f.busy = 0;
	f.drq = 0;
	f.phase = PH_IDLE;
	f.idle_cnt = 0;
	(void)t;
}

static uint64_t next_at(uint64_t t0, uint64_t pos_t)
{
	uint64_t t = (t0 / REV_T) * REV_T + pos_t;

	if (t < t0)
		t += REV_T;
	return t;
}

/* when the ID of sector sec has gone by, from t0 */
static int find_id(drive_t *d, int sec, uint64_t t0, uint64_t *tf)
{
	long off;

	if (!sec_off(d, d->cyl, side_sel(), sec, &off))
		return 0;
	*tf = next_at(t0, (uint64_t)ID_START(sec) * BYTE_T) +
	      (uint64_t)ID_LEN * BYTE_T;
	return 1;
}

/* the first ID that goes by, from t0 */
static int find_any_id(drive_t *d, uint64_t t0, uint64_t *tf, int *sec)
{
	int s, ok = 0;

	for (s = 1; s <= d->spt; s++) {
		uint64_t t;

		if (find_id(d, s, t0, &t) && (!ok || t < *tf)) {
			*tf = t;
			*sec = s;
			ok = 1;
		}
	}
	return ok;
}

static uint16_t crc16(const uint8_t *p, int n)
{
	uint16_t c = 0xFFFF;
	int i, k;

	for (i = 0; i < n; i++) {
		c ^= (uint16_t)p[i] << 8;
		for (k = 0; k < 8; k++)
			c = (c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1;
	}
	return c;
}

/* ---- type I ---- */

static void t1_decide(void);

static void t1_end(void);

static void t1_schedule(void)
{
	f.t_ev = f.t_cur + T_US(step_us[f.rate]);
	f.phase = PH_STEP;
}

static void phys_step(int in)
{
	drive_t *d = seld_def();

	if (!d)
		return;
	if (in) {
		if (d->cyl < MAXCYL - 1)
			d->cyl++;
	} else if (d->cyl > 0) {
		d->cyl--;
	}
}

static void t1_verify(void)
{
	drive_t *d = seld_def();
	uint64_t tf;
	int sec;

	if (!d || !d->disk || !src_index()) {
		stuck(t1_verify);
		return;
	}
	probe(d);
	if (f.trk == d->cyl && find_any_id(d, f.t_cur, &tf, &sec)) {
		end_at(tf);
	} else {
		f.rnf = 1; /* seek error */
		end_at(f.t_cur + 5 * REV_T);
	}
}

static void t1_end(void)
{
	if (f.vflag) {
		f.phase = PH_VERIFY;
		f.t_ev = f.t_cur + T_US(SETTLE_US);
	} else {
		end_at(f.t_cur);
	}
}

static void t1_decide(void)
{
	int in;

	switch (f.op) {
	case OP_RESTORE:
		if (tr00()) {
			f.trk = 0;
			t1_end();
			return;
		}
		if (f.steps >= 255) {
			f.rnf = 1;
			end_at(f.t_cur);
			return;
		}
		phys_step(0);
		f.steps++;
		f.trk--;
		t1_schedule();
		return;
	case OP_SEEK:
		if (f.trk == f.data) {
			t1_end();
			return;
		}
		in = f.data > f.trk;
		if (!in && tr00()) {
			f.trk = 0;
			t1_end();
			return;
		}
		phys_step(in);
		f.trk += in ? 1 : -1;
		f.steps++;
		t1_schedule();
		return;
	default:
		if (f.steps == 0) {
			phys_step(f.dir_in);
			if (f.uflag)
				f.trk += f.dir_in ? 1 : -1;
			f.steps = 1;
			t1_schedule();
			return;
		}
		t1_end();
		return;
	}
}

static void t1_start(void)
{
	uint8_t c = f.cmd;

	f.type = 1;
	f.steps = 0;
	f.rate = c & 3;
	f.vflag = (c & 4) != 0;
	switch (c >> 4) {
	case 0:
		f.op = OP_RESTORE;
		f.trk = 0xFF;
		f.data = 0;
		break;
	case 1:
		f.op = OP_SEEK;
		break;
	case 2:
	case 3:
		f.op = OP_STEP;
		f.uflag = (c & 0x10) != 0;
		break;
	case 4:
	case 5:
		f.op = OP_STEP;
		f.uflag = (c & 0x10) != 0;
		f.dir_in = 1;
		break;
	default:
		f.op = OP_STEP;
		f.uflag = (c & 0x10) != 0;
		f.dir_in = 0;
		break;
	}
	t1_decide();
}

/* ---- type II and III ---- */

static void t2_start(void);

static void sector_done(uint64_t t)
{
	if (f.type == 2 && f.mflag) {
		f.sec++;
		f.t_cur = t;
		t2_start();
	} else {
		end_at(t);
	}
}

static void t2_start(void)
{
	drive_t *d = seld_def();
	int wr = (f.cmd & 0x20) != 0;
	uint64_t tf;

	f.type = 2;
	if (wr && d && d->disk && d->wprot) {
		f.wp = 1;
		end_at(f.t_cur + T_US(30));
		return;
	}
	if (!d || !d->disk || !src_index()) {
		stuck(t2_start);
		return;
	}
	probe(d);
	if (f.trk != d->cyl || !find_id(d, f.sec, f.t_cur, &tf) ||
	    (!wr && !sec_read(d, d->cyl, side_sel(), f.sec, f.buf))) {
		f.rnf = 1;
		end_at(f.t_cur + 5 * REV_T);
		return;
	}
	f.len = 512;
	f.pos = 0;
	f.drq = 0;
	if (!wr) {
		f.next_t = tf + (uint64_t)DATA_DELAY * BYTE_T;
		f.last_arr = f.next_t;
		f.phase = PH_RDATA;
	} else {
		f.t_ev = tf;
		f.phase = PH_WWAIT;
	}
}

static void t3_raddr(void)
{
	drive_t *d = seld_def();
	uint64_t tf;
	int sec;
	uint8_t id[4];
	uint16_t c;

	f.type = 3;
	if (!d || !d->disk || !src_index()) {
		stuck(t3_raddr);
		return;
	}
	probe(d);
	if (!find_any_id(d, f.t_cur, &tf, &sec)) {
		f.rnf = 1;
		end_at(f.t_cur + 5 * REV_T);
		return;
	}
	f.buf[0] = (uint8_t)d->cyl;
	f.buf[1] = (uint8_t)side_sel();
	f.buf[2] = (uint8_t)sec;
	f.buf[3] = 2;
	id[0] = 0xA1;
	id[1] = 0xA1;
	id[2] = 0xA1;
	id[3] = 0xFE;
	{
		uint8_t all[8];

		memcpy(all, id, 4);
		memcpy(all + 4, f.buf, 4);
		c = crc16(all, 8);
	}
	f.buf[4] = c >> 8;
	f.buf[5] = (uint8_t)c;
	f.sec = f.buf[0]; /* the track of the ID goes to the sector register */
	f.len = 6;
	f.pos = 0;
	f.drq = 0;
	f.next_t = tf;
	f.last_arr = tf;
	f.phase = PH_RDATA;
}

static void t3_wtrack(void)
{
	drive_t *d = seld_def();

	f.type = 3;
	if (d && d->disk && d->wprot) {
		f.wp = 1;
		end_at(f.t_cur + T_US(30));
		return;
	}
	/* the chip asks for the first byte straight away */
	f.pos = 0;
	f.len = TRK_BYTES;
	f.drq = 1;
	f.phase = PH_WT_FIRST;
}

static void wt_idx(void)
{
	/* the first byte is in; writing starts at the next index pulse */
	if (!src_index()) {
		stuck(wt_idx);
		return;
	}
	f.t_ev = (f.t_cur / REV_T + 1) * REV_T;
	f.phase = PH_WT_IDX;
}

static void wt_commit(void)
{
	drive_t *d = seld_def();

	if (d && d->defined)
		write_track(d, f.wt_cyl, f.wt_side, f.buf, f.pos);
}

static void start_op(void)
{
	uint8_t c = f.cmd;

	if (c < 0x80) {
		t1_start();
	} else if (c < 0xC0) {
		t2_start();
	} else if ((c & 0xF0) == 0xC0) {
		t3_raddr();
	} else if ((c & 0xF0) == 0xF0) {
		drive_t *d = seld_def();

		f.wt_cyl = d ? d->cyl : 0;
		f.wt_side = side_sel();
		t3_wtrack();
	} else {
		/* read track is not emulated: ends at once */
		f.type = 3;
		end_at(f.t_cur);
	}
}

static void fdc_start(uint64_t now, uint8_t c)
{
	int was_mo = f.mo;

	f.cmd = c;
	f.busy = 1;
	f.drq = 0;
	f.crc = f.rnf = f.lost = f.wp = f.wfault = 0;
	f.hflag = (c & 8) != 0;
	f.eflag = (c & 4) != 0;
	f.mflag = (c & 0x10) != 0;
	f.type = c < 0x80 ? 1 : 2;
	f.mo = 1;
	f.t_cur = now;
	f.need_idx = (!f.hflag && !was_mo) ? 6 : 0;
	f.s5 = f.need_idx ? 0 : 1;
	f.wait_from = now;
	f.phase = PH_SPIN;
	f.resume = NULL;
	{
		drive_t *d = seld_def();

		if (d)
			probe(d);
	}
	fdc_run(now);
}

static void force_int(uint64_t now)
{
	fdc_run(now);
	f.type = 1;
	/* the ROM uses it to keep the motor going (fq_poll): it starts the
	 * count of the 9 index pulses again */
	f.mo = 1;
	f.s5 = 1;
	finish(now);
}

static void fdc_reset(void)
{
	memset(&f, 0, sizeof(f));
	f.sec = 1;
	f.type = 1;
	f.phase = PH_IDLE;
	/* the reset line makes the chip do a Restore (03) when it is
	 * released: with no disk turning it waits for the spin-up until the
	 * ROM gives a Force Interrupt */
	f.cmd = 0x03;
	f.hflag = 0;
	f.eflag = 0;
	f.busy = 1;
	f.mo = 1;
	f.need_idx = 6;
	f.wait_from = ql_cycles;
	f.t_cur = ql_cycles;
	f.phase = PH_SPIN;
}

static void fdc_run(uint64_t now)
{
	int guard = 0;

	while (guard++ < 1000000) {
		switch (f.phase) {
		case PH_IDLE:
			return;

		case PH_SPIN:
			if (f.need_idx) {
				uint64_t te;

				if (!src_index()) {
					f.wait_from = now;
					return;
				}
				te = (f.wait_from / REV_T + f.need_idx) * REV_T;
				if (now < te)
					return;
				f.t_cur = te;
				f.need_idx = 0;
				f.s5 = 1;
			}
			if (f.eflag && f.cmd >= 0x80) {
				f.phase = PH_DELAY;
				f.t_ev = f.t_cur + T_US(SETTLE_US);
				break;
			}
			start_op();
			break;

		case PH_DELAY:
			if (now < f.t_ev)
				return;
			f.t_cur = f.t_ev;
			start_op();
			break;

		case PH_STEP:
			if (now < f.t_ev)
				return;
			f.t_cur = f.t_ev;
			t1_decide();
			break;

		case PH_VERIFY:
			if (now < f.t_ev)
				return;
			f.t_cur = f.t_ev;
			t1_verify();
			break;

		case PH_END:
			if (now < f.t_ev)
				return;
			finish(f.t_ev);
			break;

		case PH_STUCK:
			return;

		case PH_RDATA:
			if (!f.drq && f.pos < f.len && now >= f.next_t) {
				f.data = f.buf[f.pos++];
				f.drq = 1;
				f.last_arr = f.next_t;
			}
			return;

		case PH_WWAIT:
			if (now < f.t_ev)
				return;
			f.drq = 1;
			f.last_arr = f.t_ev;
			f.phase = PH_WDATA;
			break;

		case PH_WDATA:
			if (!f.drq && now >= f.next_t) {
				f.drq = 1;
				f.last_arr = f.next_t;
			}
			return;

		case PH_WT_FIRST:
			return;

		case PH_WT_IDX:
			if (now < f.t_ev)
				return;
			f.t_start = f.t_ev;
			f.t_cur = f.t_ev;
			f.next_t = f.t_start + BYTE_T;
			f.last_arr = f.t_start;
			f.drq = 1;
			f.phase = PH_WT_DATA;
			break;

		case PH_WT_DATA:
			if (now >= f.t_start + REV_T + REV_T / 4) {
				f.drq = 0;
				wt_commit();
				end_at(f.t_start + REV_T);
				break;
			}
			if (!f.drq && f.pos < f.len && now >= f.next_t) {
				f.drq = 1;
				f.last_arr = f.next_t;
			}
			return;

		case PH_WT_TAIL:
			if (now < f.t_ev)
				return;
			wt_commit();
			finish(f.t_ev);
			break;

		default:
			return;
		}
	}
}

static uint8_t fdc_status(uint64_t now)
{
	uint8_t s = 0;
	drive_t *d;

	fdc_run(now);
	if (f.busy)
		s |= ST_BUSY;
	if (f.type == 1) {
		if (src_index() && (now % REV_T) < IDXW_T)
			s |= 0x02;
		if (tr00())
			s |= 0x04;
		if (f.crc)
			s |= 0x08;
		if (f.rnf)
			s |= 0x10;
		if (f.s5 && f.mo)
			s |= 0x20;
		d = seld_def();
		if (d && d->disk && d->wprot)
			s |= 0x40;
	} else {
		if (f.drq)
			s |= ST_DRQ;
		if (f.lost)
			s |= 0x04;
		if (f.crc)
			s |= 0x08;
		if (f.rnf)
			s |= 0x10;
		if (f.wfault)
			s |= 0x20;
		if (f.wp)
			s |= 0x40;
	}
	if (f.mo)
		s |= 0x80;
	return s;
}

static uint8_t fdc_read(uint64_t now, int reg)
{
	switch (reg) {
	case 0:
		return fdc_status(now);
	case 1:
		fdc_run(now);
		return f.trk;
	case 2:
		fdc_run(now);
		return f.sec;
	default:
		fdc_run(now);
		if (f.drq && f.phase == PH_RDATA) {
			f.drq = 0;
			if (f.pos >= f.len) {
				sector_done(now + 3 * BYTE_T);
			} else {
				f.next_t = f.last_arr + BYTE_T;
				if (f.next_t < now)
					f.next_t = now;
			}
		}
		return f.data;
	}
}

static void fdc_write(uint64_t now, int reg, uint8_t v)
{
	fdc_run(now);
	switch (reg) {
	case 0:
		if ((v & 0xF0) == 0xD0)
			force_int(now);
		else if (!f.busy)
			fdc_start(now, v);
		break;
	case 1:
		if (!f.busy)
			f.trk = v;
		break;
	case 2:
		if (!f.busy)
			f.sec = v;
		break;
	default:
		f.data = v;
		if (!f.drq)
			break;
		if (f.phase == PH_WDATA) {
			f.buf[f.pos++] = v;
			f.drq = 0;
			if (f.pos >= f.len) {
				drive_t *d = seld_def();

				if (!d || !sec_write(d, d->cyl, side_sel(),
						     f.sec, f.buf))
					f.wfault = 1;
				sector_done(now + 5 * BYTE_T);
			} else {
				f.next_t = f.last_arr + BYTE_T;
				if (f.next_t < now)
					f.next_t = now;
			}
		} else if (f.phase == PH_WT_FIRST) {
			f.buf[0] = v;
			f.pos = 1;
			f.drq = 0;
			f.t_cur = now;
			wt_idx();
		} else if (f.phase == PH_WT_DATA) {
			f.buf[f.pos++] = v;
			f.drq = 0;
			if (f.pos >= f.len) {
				f.phase = PH_WT_TAIL;
				f.t_ev = f.t_start + REV_T;
			} else {
				f.next_t = f.last_arr + BYTE_T;
				if (f.next_t < now)
					f.next_t = now;
			}
		}
		break;
	}
}

/* the motor or the select lines have changed */
static void ctl_write(uint64_t now, uint8_t v)
{
	fdc_run(now);
	ctl = v & 0x3F;
	if (f.phase == PH_SPIN)
		f.wait_from = now;
	if (f.phase == PH_STUCK && f.resume && src_index()) {
		void (*r)(void) = f.resume;

		f.resume = NULL;
		f.phase = PH_IDLE;
		f.t_cur = now;
		r();
		fdc_run(now);
	}
}

/* ------------------------------------------------------------------ */
/* the bus                                                             */

void trump_touch(uint32_t a)
{
	gal_access(a);
	if (a >= 0x10000 && a < 0x18000)
		TRACE2("-> %05x\n", a);
}

int trump_read(uint32_t a, uint8_t *v)
{
	gal_access(a);
	if (a >= TRUMP_IO_BASE && a < TRUMP_IO_BASE + 0x2000) {
		*v = fdc_read(ql_cycles, a & 3);
		if ((a & 3) != 0 || f.busy || f.phase != PH_IDLE)
			TRACE("rd %d = %02x\n", (int)(a & 3), *v);
		else
			TRACEL(3, "rd %d = %02x\n", (int)(a & 3), *v);
		return 1;
	}
	if (a >= TRUMP_IO_BASE + 0x2000 && a < TRUMP_IO_END) {
		*v = 0xFF; /* the latches are write only */
		return 1;
	}
	return 0;
}

int trump_write(uint32_t a, uint8_t d)
{
	gal_access(a);
	if (a >= TRUMP_IO_BASE && a < TRUMP_IO_BASE + 0x2000) {
		TRACE("wr %d <- %02x (phase %d)\n", (int)(a & 3), d, f.phase);
		fdc_write(ql_cycles, a & 3, d);
		return 1;
	}
	if (a >= TRUMP_IO_BASE + 0x2000 && a < TRUMP_IO_END) {
		TRACE("ctl <- %02x\n", d);
		ctl_write(ql_cycles, d);
		return 1;
	}
	/* the ROM does not take writes, nor the RAM it hides */
	if (in_window(a) && !p13)
		return 1;
	return 0;
}

/* The chip switches the motor off 9 index pulses after the last command, if
 * the drive turns. They are counted here in frames (90 at 50 Hz are 9
 * turns): the ROM keeps the motor going from the frame interrupt (fq_poll),
 * and at full speed the frames and the 68008 cycles go at different rates. */
void trump_frame(void)
{
	if (f.phase == PH_IDLE && f.mo && src_index() && ++f.idle_cnt >= 90) {
		f.mo = 0;
		f.s5 = 0;
	}
}

void trump_reset(void)
{
	win_page(0);
	p13 = 1;
	p16 = 1;
	ctl = 0;
	fdc_reset();
}

void trump_rom_changed(void)
{
	memcpy(rom, mem() + TRUMP_ROM_BASE, TRUMP_ROM_SIZE);
}

void trump_init(void)
{
	trump_rom_changed();
	p13 = 1;
	p16 = 1;
	ctl = 0;
	trump_mapped = 1;
	fdc_reset();
}

void trump_attach(int unit, const char *path)
{
	drive_t *d;

	if (unit < 1 || unit > TRUMP_DRIVES)
		return;
	d = &drv[unit - 1];
	free(d->path);
	d->path = strdup(path);
	d->defined = 1;
	d->cyl = 0;
	if (access(path, F_OK) != 0) {
		/* a new, blank disk: the ROM formats it */
		FILE *fp = fopen(path, "wb");

		if (fp) {
			fclose(fp);
			fprintf(stderr,
				"TRUMPROM: %s did not exist, FLP%d starts with a blank disk\n",
				path, unit);
		}
	}
	probe(d);
	printf("[TRUMPROM] FLP%d = %s%s\n", unit, path,
	       d->disk ? "" : " (no usable disk)");
}
