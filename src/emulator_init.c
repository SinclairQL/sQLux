#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "debug.h"
#include "emulator_options.h"
#include "memaccess.h"
#include "QInstAddr.h"
#include "QL68000.h"
#include "qsound.h"
#include "QLtraps.h"
#include "QL_config.h"
#include "QL_cconv.h"
#include "QL_hardware.h"
#include "QL_sound.h"
#include "QL_screen.h"
#include "sds.h"
#include "unixstuff.h"
#include "version.h"
#include "xcodes.h"
#include "xqlmouse.h"
#include "mdv.h"
#include "ipc.h"
#include "cycles68k.h"
#include "zx8301.h"
#include "qimsi.h"
#include "qimi.h"
#include "ice.h"
#include "thor.h"
#include "qubide.h"
#include "trump.h"
#include "emudisk.h"
#include "expcard.h"

// TODO: fixup iexl_general.h to not break stuff
void InitialSetup(void);
#include "qict.h"
extern int qliont_ay_mapped; /* memaccess.c */
extern uint32_t mem_limit; /* memaccess.c */
extern uint32_t mem_limit_for(uint32_t rtop); /* memaccess.c */

static sds emulatorRomPath(const char *romDir, const char *romName)
{
	if (romDir[0] == '~' && romDir[1] == '/')
		return sdscatprintf(sdsnew(""), "%s/%s/%s", homedir,
				    romDir + 2, romName);

	return sdscatprintf(sdsnew(""), "%s/%s", romDir, romName);
}

void ResetDrivers(void); /* QL_driver.c */
void ResetFileDrivers(void); /* QL_files.c */
void ql_hw_reset(void); /* general.c */
void qsound_reset(void); /* qsound.c */
void KillSound(void); /* QL_sound.c */
void MouseReset(void); /* xqlmouse.c */

/* The ROMs as they were loaded, before LoadMainRom() patches them: the
 * first 128K of the address space (system ROM, ROM port and I/O area). A
 * reset puts them back, as the patches are replaced by the original code once
 * they have done their job, and some of them save the code they replace. The
 * ROMs of the expansion cards are in cards[]. */
#define ROM_IMAGE_SIZE 0x20000
static uint8_t *rom_image = NULL;

/* The 68008 leaves reset. Minerva is entered through its warm start at $186
 * with bit 0 of D1 set and the top of the RAM in the rest of D1: it skips
 * its RAM test, which would find the RAM up to RAMTOP and take for itself
 * the memory given to a larger screen (RESOLUTION); the other ROMs are
 * patched by LoadMainRom(). */
static void emulatorStartCPU(void)
{
	InitialSetup();

	if (isMinerva) {
		reg[1] = (RTOP & ~16383) | 1;
		SetPC(0x186);
	}
}

/* The ROM of the QubIDE owns every WINn: it gives them to the partitions of
 * its disks. The host driver must not answer for any of them. */
static void qubideTakeDrives(void)
{
	int i, k;

	for (i = 0; i < MAXDEV; i++) {
		if (!qdevs[i].qname || strcasecmp(qdevs[i].qname, "WIN"))
			continue;
		for (k = 0; k < 8; k++) {
			if (!qdevs[i].Present[k])
				continue;
			fprintf(stderr,
				"SQLUX WARNING: the QubIDE takes all the WIN drives, DEVICE = WIN%d ignored\n",
				k + 1);
			qdevs[i].Present[k] = 0;
		}
	}
}

static int loadRom(const char *romDir, const char *romName, uint32_t addr,
		   size_t size);

/* The expansion cards. The QL finds them in any 16K block: up to 16 from
 * $C0000 to $FFFFF, and three more in the ROM area: the ROM port and, only
 * with Minerva, $10000 and $14000. Each one has an option
 * NAME = file[,address] and all of them are placed in the same way; to add
 * another card, add its line to cards[], with the place and size of its
 * registers (see expcard.h). Those without an address (auto) go in the order
 * of the table. */
#define CARD_AUTO_BASE 0x000C0000

static int qubideInit(void)
{
	if (qubide_init())
		return -1;
	if (qubide_has_images())
		qubideTakeDrives();
	else
		fprintf(stderr,
			"SQLUX WARNING: the QubIDE has no disks (DEVICE = IDEn,file,qubide), its ROM may wait for them\n");
	return 0;
}

enum { CARD_QSOUND, CARD_QUBIDE, CARDS };

static struct expcard cards[CARDS] = {
	[CARD_QSOUND] = {
		.name = "QSound",
		.option = "qsrom",
		.io_offset = QSOUND_REG_OFFSET,
		.io_size = QSOUND_REG_SIZE,
		.read = qsound_read_byte,
		.write = qsound_write_byte,
		.init = qsound_fit,
		.reset = qsound_reset,
	},
	[CARD_QUBIDE] = {
		.name = "QubIDE",
		.option = "qubiderom",
		.io_offset = QUBIDE_REG_OFFSET,
		.io_size = QUBIDE_REG_SIZE,
		.read = qubide_read_byte,
		.write = qubide_write_byte,
		.init = qubideInit,
		.reset = qubide_reset,
		.boots = 1,
	},
};

#define FOR_CARDS(c) for (struct expcard *c = cards; c < cards + CARDS; c++)

static void cardParseOption(struct expcard *c)
{
	const char *opt = emulatorOptionString(c->option);
	const char *comma = strrchr(opt, ',');
	sds a;
	char *num, *end;

	if (!strlen(opt))
		return;
	c->rom = comma ? sdsnewlen(opt, comma - opt) : sdsnew(opt);
	sdstrim(c->rom, " \t");
	if (!comma)
		return;
	a = sdstrim(sdsnew(comma + 1), " \t");
	if (*a && strcasecmp(a, "auto")) {
		num = *a == '$' ? a + 1 : a;
		c->at = strtoul(num, &end, 16);
		if (end == num || *end || (c->at & (CARD_SIZE - 1)) ||
		    (c->at != QL_ROM_PORT_BASE && c->at != QL_ROM2_BASE &&
		     c->at != QL_ROM3_BASE &&
		     (c->at < 256 * 1024 || c->at > 0x1000000 - CARD_SIZE))) {
			fprintf(stderr,
				"Error: %s address %s: use auto, C000, 10000, 14000 or a multiple of 4000 (hexadecimal) between 40000 and FFC000\n",
				c->option, a);
			exit(1);
		}
	}
	sdsfree(a);
}

static void cardDrop(struct expcard *c)
{
	sdsfree(c->rom);
	c->rom = NULL;
	c->at = 0;
}

/* The Trump Card can not be moved. Its ROM is at $10000-$17FFF and, until it
 * starts, at $C0000-$C7FFF too */
static int trumpFitted(void)
{
	return strlen(emulatorOptionString("trumprom")) > 0;
}

static int trumpUses(uint32_t base)
{
	return base - TRUMP_ROM_BASE < TRUMP_ROM_SIZE ||
	       base - TRUMP_WIN_BASE < TRUMP_ROM_SIZE;
}

static void trumpDropsCards(void)
{
	if (!trumpFitted())
		return;
	FOR_CARDS(c) {
		if (!c->at || !trumpUses(c->at))
			continue;
		fprintf(stderr,
			"SQLUX WARNING: the Trump Card uses $10000-$17FFF and $C0000-$C7FFF, the %s at $%X is disabled\n",
			c->name, c->at);
		cardDrop(c);
	}
}

/* QLIONT_AY is the chip of the QSound at $80002A/$800028, without ROM: they
 * can not be both, unless the RAM is there and it is QLIONT_AY which is not */
static void qliontDropsQsound(void)
{
	struct expcard *c = &cards[CARD_QSOUND];

	if (!c->rom || !emulatorOptionInt("qliont_ay") || RTOP > QLIONT_AY_BASE)
		return;
	fprintf(stderr,
		"SQLUX WARNING: QLIONT_AY and QSROM are mutually exclusive, QSROM disabled (QLIONT_AY has preference)\n");
	cardDrop(c);
}

/* Reads the options of the cards. One at a given address below RAMTOP is the
 * end of the RAM */
static void cardsParse(void)
{
	FOR_CARDS(c)
		cardParseOption(c);
	trumpDropsCards();
	qliontDropsQsound();
	FOR_CARDS(c) {
		for (struct expcard *d = cards; d < c; d++) {
			if (!c->at || c->at != d->at)
				continue;
			fprintf(stderr,
				"Error: the %s and the %s have the same address $%06X\n",
				d->name, c->name, c->at);
			exit(1);
		}
		if (c->at < 256 * 1024 || c->at >= RTOP)
			continue;
		RTOP = c->at;
		printf("The %s at $%06X ends the RAM: RAMTOP is now %dK\n",
		       c->name, c->at, RTOP / 1024);
	}
}

/* Who has the 16K at base of the ROM area ($C000, $10000 or $14000), NULL =
 * nobody. The order is: Trump Card, expansion cards and, last, ROMPORT,
 * IOROM1 and IOROM2 */
static const char *romAreaOwner(uint32_t base)
{
	if (trumpFitted() && trumpUses(base))
		return "Trump Card";
	FOR_CARDS(c)
		if (c->at == base)
			return c->name;
	return NULL;
}

/* The ROM of the option for the 16K at base, "" = none or there is a card */
static const char *romAreaOption(const char *option, const char *label,
				 uint32_t base)
{
	const char *rom = emulatorOptionString(option);
	const char *owner = romAreaOwner(base);

	if (!strlen(rom) || !owner)
		return rom;
	fprintf(stderr, "SQLUX WARNING: the %s is at $%X, %s ignored\n", owner,
		base, label);
	return "";
}

/* The end of the reserved area, with room for the cards at their address */
static uint32_t expansionLimit(void)
{
	uint32_t limit = mem_limit_for(RTOP);

	FOR_CARDS(c)
		if (c->at && limit < c->at + CARD_SIZE)
			limit = c->at + CARD_SIZE;
	return limit;
}

/* What is in the 16K at base, besides the cards: NULL = nothing */
static const char *blockUser(uint32_t base)
{
	if (trump_mapped && trumpUses(base))
		return "the Trump Card";
	if (thor_mapped && base == (THOR_IO_BASE & ~(CARD_SIZE - 1)))
		return "the THOR mouse";
	if (qliont_ay_mapped && base == (QLIONT_AY_BASE & ~(CARD_SIZE - 1)))
		return "QLIONT_AY";
	return NULL;
}

static int blockIsFree(uint32_t base)
{
	FOR_CARDS(c)
		if (c->at == base || c->base == base)
			return 0;
	return !blockUser(base);
}

/* The ROMs of the disk interfaces make the QL boot from their drives, that
 * expects mdv1_boot:
 *  - Trump Card: its drives are called MDV until the first access to one
 *  - QubIDE, QubATA: when the ROM opens BOOT, just before mdv1_boot, WIN is
 *    renamed to MDV until the first file is opened there
 *  - QUBSD: when the ROM opens BOOT it gives win1_boot instead
 * If BOOT_DEVICE has changed mdv1_, the first ones would never get their name
 * back, and the last one would ignore it. So these ROMs are patched in memory
 * to leave the names alone, but only if the SYSROM was patched: otherwise
 * nobody would answer to mdv1_boot. As there, all the pattern has to be in
 * the ROM exactly once. */
static const struct {
	const char *find;
	int len, at; /* the four bytes of put go at find + at */
	const char *put;
} boot_patches[] = {
	/* Trump Card V2.17 to V2.19: name in use and real name */
	{ "\0\3MDV0\0\3FLP0", 12, 2, "FLP0" },
	/* Trump Card V2.00: move.w #3,(a3)+; move.l #'MDV0',(a3)+ */
	{ "\x36\xFC\0\3\x26\xFC"
	  "MDV0",
	  10, 6, "FLP0" },
	/* QubIDE, QubATA: move.l #'MDV'<<8,$26(a1) */
	{ "\x23\x7C"
	  "MDV\0\0\x26",
	  8, 2, "WIN0" },
	/* QUBSD: andi.l #$dfdfdfdf,d1; cmpi.l #'BOOT',d1; bne */
	{ "\x02\x81\xDF\xDF\xDF\xDF\x0C\x81"
	  "BOOT\x66",
	  13, 8, "\0\0\0\0" },
};

static void bootPatchCard(const char *name, uint32_t base, uint32_t size)
{
	uint8_t *m = (uint8_t *)memBase + base, *at = NULL;
	const char *put = NULL;
	int n = 0;

	if (!bootDevicePatched)
		return;
	for (size_t i = 0; i < sizeof(boot_patches) / sizeof(boot_patches[0]);
	     i++) {
		for (uint32_t a = 0; a + boot_patches[i].len <= size; a += 2) {
			if (memcmp(m + a, boot_patches[i].find,
				   boot_patches[i].len))
				continue;
			at = m + a + boot_patches[i].at;
			put = boot_patches[i].put;
			n++;
		}
	}
	if (n == 1)
		memcpy(at, put, 4);
	else
		fprintf(stderr,
			"SQLUX WARNING: unknown ROM of the %s, with BOOT_DEVICE its drives may be left with the name MDV\n",
			name);
}

/* Fits the cards, each one at its address or, with auto, in the first free
 * 16K block above the RAM (not below $0C0000) up to mem_limit. If there is
 * none the card is disabled. */
static void cardsFit(const char *romDir)
{
	FOR_CARDS(c) {
		uint32_t base = c->at;

		if (!c->rom)
			continue;
		if (base) {
			if (blockUser(base))
				fprintf(stderr,
					"SQLUX WARNING: the %s at $%06X overlaps %s\n",
					c->name, base, blockUser(base));
		} else {
			base = RTOP > CARD_AUTO_BASE ?
				       (RTOP + CARD_SIZE - 1) &
					       ~(CARD_SIZE - 1) :
				       CARD_AUTO_BASE;
			while (base + CARD_SIZE <= mem_limit &&
			       !blockIsFree(base))
				base += CARD_SIZE;
		}
		if (base + CARD_SIZE > mem_limit) {
			fprintf(stderr,
				"SQLUX WARNING: %s disabled, no free 16K block between RAMTOP %dK and the end of the reserved memory (%dK)\n",
				c->name, RTOP / 1024, mem_limit / 1024);
			continue;
		}
		if (loadRom(romDir, c->rom, base, CARD_SIZE) < 0) {
			fprintf(stderr, "Error Loading %s %s\n", c->option,
				c->rom);
			exit(1);
		}
		if (c->boots)
			bootPatchCard(c->name, base, CARD_SIZE);
		if (c->init && c->init())
			exit(1);
		c->base = base;
		c->image = malloc(CARD_SIZE);
		if (c->image)
			memcpy(c->image, (char *)memBase + base, CARD_SIZE);
		printf("[%s] ROM '%s' at $%06X", c->name, c->rom, base);
		if (c->io_size) {
			expcard_block[base >> CARD_SHIFT] = c;
			printf(", I/O at $%06X-$%06X", base + c->io_offset,
			       base + c->io_offset + c->io_size - 1);
		}
		printf("\n");
		if (!isMinerva &&
		    (base == QL_ROM2_BASE || base == QL_ROM3_BASE))
			fprintf(stderr,
				"SQLUX WARNING: only Minerva looks for ROMs at $%X, this SYSROM will not start the %s\n",
				base, c->name);
	}
}

/* The driver of the QubIDE finds its slave blocks from sv_free, and needs it
 * to be a multiple of 512. Minerva rounds it, but JS does not: the size of
 * its tables is right only with RAM in steps of 64K up to 384K, and of 32K
 * above (its own RAM test goes in steps of 64K). */
static void qubideCheckRam(void)
{
	uint32_t step = RTOP > 384 * 1024 ? 32 * 1024 : 64 * 1024;

	if (isMinerva || !cards[CARD_QUBIDE].base || !(RTOP % step))
		return;
	fprintf(stderr,
		"SQLUX WARNING: with this SYSROM (JS and similar, not Minerva) the disks of the QubIDE may fail with RAMTOP = %d, use a multiple of %d (e.g. %d)\n",
		RTOP / 1024, step / 1024, RTOP / step * step / 1024);
}

/* QDOS (but not Minerva) looks for ROMs up to $100000 only: CMPA.L
 * #$100000,A3 and BLT. If a card is above, JSEXTRARAM = 1 makes it go on up
 * to there. */
static void extendRomScan(void)
{
	uint32_t end = 0, a;
	uint8_t *m = (uint8_t *)memBase;

	FOR_CARDS(c)
		if (c->base && c->base + CARD_SIZE > end)
			end = c->base + CARD_SIZE;
	if (isMinerva || end <= 0x00100000)
		return;
	if (!emulatorOptionInt("jsextraram")) {
		fprintf(stderr,
			"SQLUX WARNING: this SYSROM does not look for ROMs above $100000, set JSEXTRARAM = 1 to use the cards there\n");
		return;
	}
	for (a = 0; a < 0xC000 - 8; a += 2) {
		if (memcmp(m + a, "\xB7\xFC\x00\x10\x00\x00\x6D", 7))
			continue;
		WL((Ptr)memBase + a + 2, end);
		return;
	}
	fprintf(stderr,
		"SQLUX WARNING: this SYSROM may not find the ROMs above $100000\n");
}

/* Loads a ROM of up to size bytes at addr */
static int loadRom(const char *romDir, const char *romName, uint32_t addr,
		   size_t size)
{
	struct stat romStat;
	int ret, romFile;
	sds romPath = emulatorRomPath(romDir, romName);

	ret = stat(romPath, &romStat);
	if (ret < 0) {
		fprintf(stderr, "FUNC: %s ERR: %s VAL: %s\n", __func__,
			strerror(errno), romPath);
		return ret;
	}

	if (romStat.st_size > size) {
		fprintf(stderr,
			"FUNC: %s ERR: Rom Size Error VAL: %zd != %jd\n",
			__func__, size, (intmax_t)romStat.st_size);
		return -1;
	}

	romFile = open(romPath, O_RDONLY);
	if (romFile < 0) {
		fprintf(stderr, "FUNC: %s ERR: %s VAL: %s\n", __func__,
			strerror(errno), romPath);
		return -1;
	}
	ret = read(romFile, (char *)memBase + addr, size);
	if (ret < 0) {
		fprintf(stderr, "FUNC: %s ERR: %s VAL: %s\n", __func__,
			strerror(errno), romPath);
	}
	close(romFile);

	sdsfree(romPath);

	return ret;
}

/* The same, with a warning if it is smaller */
int emulatorLoadRom(const char *romDir, const char *romName, uint32_t addr,
		    size_t size)
{
	int ret = loadRom(romDir, romName, addr, size);

	if (ret >= 0 && ret < size)
		printf("SQLUX WARNING: ROM %s is not %zuk\n", romName,
		       size / 1024);
	return ret;
}

/* The drives of the Trump Card are the FLP1-FLP4 devices that are disk
 * images (qdos-native). The host driver must not see them, nor the other
 * FLPn: the ROM of the card would answer for them (with a medium check). */
static void trumpAttachDrives(void)
{
	int i, k;

	for (i = 0; i < MAXDEV; i++) {
		if (!qdevs[i].qname || strcasecmp(qdevs[i].qname, "FLP"))
			continue;
		for (k = 0; k < 8; k++) {
			if (!qdevs[i].Present[k])
				continue;
			if (qdevs[i].Where[k] == 1 && k < TRUMP_DRIVES)
				trump_attach(k + 1, qdevs[i].mountPoints[k]);
			else
				fprintf(stderr,
					"SQLUX WARNING: TRUMPROM ignores FLP%d (only FLP1-FLP4 with qdos-native are drives of the card)\n",
					k + 1);
			qdevs[i].Present[k] = 0;
		}
	}
}

void emulatorInit()
{
	char *rf;
	int rl = 0;
	void *tbuff;
	int ret;

	if (V1)
		printf("*** sQLux release %s\n\n", release);

	tzset();

	if (emulatorOptionInt("ramsize")) {
		RTOP = (128 + emulatorOptionInt("ramsize")) * 1024;
	} else {
		RTOP = emulatorOptionInt("ramtop") * 1024;
	}

	if (RTOP < (256 * 1024)) {
		fprintf(stderr, "Sorry not enough ram defined for QDOS %dK\n",
			(RTOP / 1024) - 128);
		exit(1);
	}

	cardsParse();

	// At least 1 MB is allocated to memBase to ensure the $0C0000 zone fits within the PC's memory
	// Memory reserved above RTOP for the expansions, see mem_limit_for()
	mem_limit = expansionLimit();
	size_t alloc_size = mem_limit;
	memBase = (int32_t *)malloc(alloc_size);
	if (memBase == NULL) {
		fprintf(stderr, "sorry, not enough memory for a %dK QL\n",
			RTOP / 1024);
		exit(1);
	}
	memset(memBase, 0, alloc_size); // Clean memory

	if (EmulatorTable()) {
		fprintf(stderr, "Failed to allocate instruction table\n");
		free(memBase);
		exit(1);
	}

	const char *romdir = emulatorOptionString("romdir");
	const char *sysrom = emulatorOptionString("sysrom");
	// The cards have preference over the ROMs of these options
	const char *romport =
		romAreaOption("romport", "ROMPORT", QL_ROM_PORT_BASE);
	const char *romim = romAreaOption("romim", "ROMIM", QL_ROM_PORT_BASE);
	const char *mouse = emulatorOptionString("mouse");
	const char *iorom1 = romAreaOption("iorom1", "IOROM1", QL_ROM2_BASE);
	const char *iorom2 = romAreaOption("iorom2", "IOROM2", QL_ROM3_BASE);
	const char *trumprom = emulatorOptionString("trumprom");

	ret = emulatorLoadRom(romdir, sysrom, QL_ROM_BASE, QL_ROM_SIZE);
	if (ret < 0) {
		fprintf(stderr, "Error Loading sysrom %s\n", sysrom);
		exit(ret);
	}

	// Nor the mice of the ROM port with a card there
	const char *port_card = romAreaOwner(QL_ROM_PORT_BASE);
	if (port_card &&
	    (!strcasecmp(mouse, "QIMSI") || !strcasecmp(mouse, "ICE"))) {
		fprintf(stderr,
			"SQLUX WARNING: the %s is at $C000, MOUSE = %s disabled\n",
			port_card, mouse);
		mouse = "";
	}

	// The QIMSI registers live in the ROM port: MOUSE = QIMSI takes
	// precedence over ROMPORT/ROMIM
	if (!strcasecmp(mouse, "QIMSI")) {
		if (strlen(romport) || strlen(romim))
			fprintf(stderr,
				"SQLUX WARNING: MOUSE = QIMSI and ROMPORT are mutually exclusive, ROMPORT disabled (QIMSI has preference)\n");
		qimsi_init();
		printf("[QIMSI] Mouse registers at $FED0-$FEDF\n");
	} else if (strlen(romport)) {
		ret = emulatorLoadRom(romdir, romport, QL_ROM_PORT_BASE,
				      QL_ROM_PORT_SIZE);
		if (ret < 0) {
			fprintf(stderr, "Error Loading romport %s\n", romport);
			exit(ret);
		}
	} else if (strlen(romim)) {
		ret = emulatorLoadRom(romdir, romim, QL_ROM_PORT_BASE,
				      QL_ROM_PORT_SIZE);
		if (ret < 0) {
			fprintf(stderr, "Error Loading romim %s\n", romim);
			exit(ret);
		}
	}

	if (!strcasecmp(mouse, "ICE")) {
		ice_init();
		ice_check_rom((strlen(romport) || strlen(romim)) ?
				      (uint8_t *)memBase + QL_ROM_PORT_BASE : NULL,
			      QL_ROM_PORT_SIZE);
		printf("[ICE] Mouse at $FFFE/$FFFF\n");
	} else if (!strcasecmp(mouse, "THOR")) {
		// The I/O block is the last 8K of the first megabyte: the RAM
		// must not reach it
		if (RTOP >= THOR_IO_BASE) {
			fprintf(stderr,
				"SQLUX WARNING: MOUSE = THOR needs RAMTOP below %d (it is %d), mouse disabled\n",
				THOR_IO_BASE / 1024, RTOP / 1024);
		} else {
			thor_init();
			printf("[THOR] Mouse PIA at $FE040-$FE04F (and every $100 up to $FFF40)\n");
		}
	} else if (!strcasecmp(mouse, "QIMI")) {
		qimi_init();
		printf("[QIMI] Mouse registers at $1BF9C, $1BFBC and $1BFBE\n");
	} else if (strlen(mouse) && strcasecmp(mouse, "QIMSI")) {
		fprintf(stderr, "SQLUX WARNING: unknown MOUSE type %s\n", mouse);
	}

	if (strlen(iorom1)) {
		ret = emulatorLoadRom(romdir, iorom1, QL_ROM2_BASE,
				      QL_ROM2_SIZE);
		if (ret < 0) {
			fprintf(stderr, "Error Loading iorom1 %s\n", iorom1);
			exit(ret);
		}
	}

	if (strlen(iorom2)) {
		ret = emulatorLoadRom(romdir, iorom2, QL_ROM3_BASE,
				      QL_ROM3_SIZE);
		if (ret < 0) {
			fprintf(stderr, "Error Loading iorom2 %s\n", iorom2);
			exit(ret);
		}
	}

	init_uqlx_tz();

	init_iso();

	/* CPU timing model: 68008 (original QL) or 68000 */
	if (emulatorOptionInt("cpu_timing") == 68000) {
		cycles_init(CYC_CPU_68000);
		printf("CPU timing: 68000 (16 bit bus)\n");
	} else {
		cycles_init(CYC_CPU_68008);
	}
	/* ZX8301 RAM contention: only with the original 68008 */
	zx8301_init(emulatorOptionInt("zx8301_contention") &&
		    emulatorOptionInt("cpu_timing") != 68000,
		    emulatorOptionInt("ntsc"),
		    emulatorOptionInt("zx8301_vsync_lines"));
	mdv_init();

	/* Low level IPC: the 8049 with its original firmware */
	const char *ipc_rom = emulatorOptionString("ipc_rom");
	sds ipc_rom_path = ipc_rom && *ipc_rom ? emulatorRomPath(romdir, ipc_rom) : NULL;
	ipc_lle_init(ipc_rom_path);
	sdsfree(ipc_rom_path);

	const char *mdv1_path = emulatorOptionString("mdv1");
	if (strlen(mdv1_path)) {
		mdv_load(0, mdv1_path);
		if (emulatorOptionInt("mdv_reverse")) {
			mdv_set_reverse(0, true);
		}
	}

	const char *mdv2_path = emulatorOptionString("mdv2");
	if (strlen(mdv2_path)) {
		mdv_load(1, mdv2_path);
		if (emulatorOptionInt("mdv_reverse")) {
			mdv_set_reverse(1, true);
		}
	}

	if (strlen(trumprom)) {
		ret = emulatorLoadRom(romdir, trumprom, TRUMP_ROM_BASE,
				      TRUMP_ROM_SIZE);
		if (ret < 0) {
			fprintf(stderr, "Error Loading trumprom %s\n",
				trumprom);
			exit(ret);
		}
		trump_init();
		trumpAttachDrives();
		printf("[TRUMPROM] Trump Card: ROM at $10000 (and $C0000 until used), WD1770 at $1C000, drive control at $1E000\n");
	}

	/* keep the ROMs as loaded, for emulatorReset() */
	rom_image = malloc(ROM_IMAGE_SIZE);
	if (rom_image)
		memcpy(rom_image, memBase, ROM_IMAGE_SIZE);

	LoadMainRom(); /* patch QDOS ROM*/
	if (trump_mapped) {
		bootPatchCard("Trump Card", TRUMP_ROM_BASE, TRUMP_ROM_SIZE);
		trump_rom_changed();
		/* already patched for emulatorReset() */
		if (rom_image)
			memcpy(rom_image + TRUMP_ROM_BASE,
			       (char *)memBase + TRUMP_ROM_BASE,
			       TRUMP_ROM_SIZE);
	}

	/* Minerva cannot handle more than 16M of memory... */
	if (isMinerva && RTOP > 16384 * 1024)
		RTOP = 16384 * 1024;
	/* ...everything else not more than 4M */
	if (!isMinerva && RTOP > 4096 * 1024)
		RTOP = 4096 * 1024;
	mem_limit = expansionLimit();

	if (emulatorOptionInt("qictmodule")) {
		qict_init();
		printf("[QICTMODULE] 1K RAM at $000000, latch at $3FE\n");
	}
	qliontDropsQsound(); /* RTOP may be lower now */
	if (emulatorOptionInt("qliont_ay")) {
		// Same chip as QSound, without ROM, at $80002A/$800028
		if (RTOP > QLIONT_AY_BASE) {
			fprintf(stderr,
				"SQLUX WARNING: QLIONT_AY disabled, its address $%06X overlaps the RAM (RAMTOP %dK)\n",
				QLIONT_AY_BASE, RTOP / 1024);
		} else {
			qliont_ay_mapped = 1;
			qsound_fit();
			printf("[QLIONT_AY] AY-3-8910 at $80002A (control) and $800028 (data)\n");
		}
	}

	cardsFit(romdir);
	if (!cards[CARD_QUBIDE].rom && qubide_has_images())
		fprintf(stderr,
			"SQLUX WARNING: DEVICE = IDEn needs the QubIDE, set QUBIDEROM\n");
	qubideCheckRam();
	extendRomScan();

	if (isMinerva) {
		qlscreen.xres = qlscreen.xres & (~(7));
		qlscreen.linel = qlscreen.xres / 4;
		qlscreen.qm_len = qlscreen.linel * qlscreen.yres;

		qlscreen.qm_lo = 128 * 1024;
		qlscreen.qm_hi = 128 * 1024 + qlscreen.qm_len;
		if (qlscreen.qm_len > 0x8000) {
			if (((long)RTOP - qlscreen.qm_len) <
			    256 * 1024 + 8192) {
				/*RTOP+=qlscreen.qm_len;*/
				printf("sorry, not enough RAM for such a big screen\n");
				goto bsfb;
			}
			qlscreen.qm_lo = ((RTOP - qlscreen.qm_len) >> 15)
					 << 15; /* RTOP MUST BE 32K aligned.. */
			qlscreen.qm_hi = qlscreen.qm_lo + qlscreen.qm_len;
			RTOP = qlscreen.qm_lo;
		}
	} else /* JS doesn't handle big screen */
	{
	bsfb:
		qlscreen.linel = 128;
		qlscreen.yres = 256;
		qlscreen.xres = 512;

		qlscreen.qm_lo = 128 * 1024;
		qlscreen.qm_hi = 128 * 1024 + 32 * 1024;
		qlscreen.qm_len = 0x8000;
	}

	if (V1 && (atof(emulatorOptionString("speed")) > 0.0))
		printf("Emulation Speed: %s\n", emulatorOptionString("speed"));
	else if (V1)
		printf("Emulation Speed: FULL\n");

	int speaker, psg;
	soundVolumes(emulatorOptionString("sound"), &speaker, &psg);
	if (V1 && (speaker || psg))
		printf("sound enabled, volume %i, PSG %i.\n", speaker, psg);

	if (!isMinerva) {
		qlux_table[IPC_CMD_CODE] = UseIPC; /* install pseudoops */
		qlux_table[IPCR_CMD_CODE] = ReadIPC;
		qlux_table[IPCW_CMD_CODE] = WriteIPC;
		qlux_table[KEYTRANS_CMD_CODE] = QL_KeyTrans;

		qlux_table[FSTART_CMD_CODE] = FastStartup;
	}
	qlux_table[ROMINIT_CMD_CODE] = InitROM;
	qlux_table[MDVIO_CMD_CODE] = MdvIO;
	qlux_table[MDVO_CMD_CODE] = MdvOpen;
	qlux_table[MDVC_CMD_CODE] = MdvClose;
	qlux_table[MDVSL_CMD_CODE] = MdvSlaving;
	qlux_table[MDVFO_CMD_CODE] = MdvFormat;
	qlux_table[POLL_CMD_CODE] = PollCmd;

#ifdef SERIAL
#ifndef NEWSERIAL
	qlux_table[OSERIO_CMD_CODE] = SerIO;
	qlux_table[OSERO_CMD_CODE] = SerOpen;
	qlux_table[OSERC_CMD_CODE] = SerClose;
#endif
#endif

	qlux_table[SCHEDULER_CMD_CODE] = SchedulerCmd;
	if (isMinerva) {
		qlux_table[MIPC_CMD_CODE] = KbdCmd;
		qlux_table[KBENC_CMD_CODE] = KBencCmd;
	}
	qlux_table[BASEXT_CMD_CODE] = BASEXTCmd;

	if (emulatorOptionInt("skip_boot"))
		qlux_table[0x4e43] = btrap3;

	emulatorStartCPU();

	QLdone = 0;
}

/*
 * Reset of the QL, as with the button of the real machine. It runs in the
 * emulation thread, between two instructions (see QLRun): the 68008 and the
 * 8049 start again, the ZX8302 drops its pending interrupts and the ROM
 * boots. The RAM keeps its contents until the ROM tests or clears it, the
 * ZX8301 goes on with its frame and the microdrive tapes keep turning.
 *
 * The host side of the emulator starts again as well: the files and channels
 * that the QL had open are closed, the ROMs are put back as they were loaded
 * and patched again, so that the ROM calls InitROM() once more and the
 * device drivers and the BASIC extensions are linked into the new system.
 */
void emulatorReset(void)
{
	/* while the memory of the QL still describes what it had open */
	ResetDrivers();
	ResetFileDrivers();

	if (rom_image)
		memcpy(memBase, rom_image, ROM_IMAGE_SIZE);
	/* the ROM is back in memBase; the 1K RAM keeps its data */
	if (qict_mapped)
		qict_reset();
	FOR_CARDS(c)
		if (c->image)
			memcpy((char *)memBase + c->base, c->image, CARD_SIZE);
	LoadMainRom();
	extendRomScan();

	/* btrap3() replaces itself once the F1/F2 question is answered */
	if (emulatorOptionInt("skip_boot"))
		qlux_table[0x4e43] = btrap3;

	/* the ROM finds the system variables again (Minerva moves them with a
	 * second screen) */
	ql_sysvars = 0x28000;

	ql_hw_reset();
	MouseReset();
	/* the latches of the QIMI and the PIA of the THOR mouse are cleared
	 * by the reset line: no step or interrupt pending until the driver
	 * enables them again */
	if (trump_mapped)
		trump_reset();
	if (qimi_mapped)
		qimi_init();
	if (thor_mapped)
		thor_init();
	FOR_CARDS(c)
		if (c->base && c->reset)
			c->reset();
	if (qliont_ay_mapped)
		qsound_reset();
	if (!ipc_lle_active())
		KillSound();

	/* The warm start of Minerva skips the RAM test and expects the RAM
	 * as the test leaves it; FastStartup() does the same for the other
	 * ROMs. */
	if (isMinerva)
		memset((char *)memBase + 131072, 0, RTOP - 131072);

	emulatorStartCPU();
}
