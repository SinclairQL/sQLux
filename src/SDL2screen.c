/*
 * Copyright (c) 2020-2021 Graeme Gregory
 *
 * SPDX: Zlib
 */

#include "GPUshaders.h" // Needs to be before math.h
#include <inttypes.h>
#include <math.h>
#include <SDL.h>
#include <stdio.h>
#include <string.h>

#include "debug.h"
#include "emulator_options.h"
#include "QL_hardware.h"
#include "QL68000.h"
#include "SDL2screen.h"
#include "qlkeys.h"
#include "qlmouse.h"
#include "QL_screen.h"
#include "unixstuff.h"
#include "QL_sound.h"

#ifdef SQLUX_MCP_BRIDGE
#include "mcp_bridge.h"
#endif

#define SWAP_SHIFT 0x100
#define SWAP_CNTRL 0x200
#define SWAP_ALT 0x400
#define BIT(nr) (1UL << (nr))

static SDL_Window *ql_window = NULL;
static uint32_t ql_windowid = 0;
static SDL_Surface *ql_screen = NULL;
static SDL_Renderer *ql_renderer = NULL;
static SDL_Texture *ql_texture = NULL;
static SDL_Rect dest_rect;
static SDL_TimerID fiftyhz_timer;
static bool renderer_idle = true;
static const char *sdl_video_driver;
static char sdl_win_name[128];
bool ql_fullscreen = false;
double ql_screen_ratio = 1.0;

extern volatile bool is_display_blank;		// Boolean to handle bit 1 of port $18063

SDL_atomic_t doPoll;
bool shaders_selected = false;

SDL_sem *sem50Hz = NULL;
extern SDL_atomic_t speed_toggle_request;   // unixstuff.c (F10)
extern void emulatorRequestReset(void);     // unixstuff.c (F12)

/* =============================================================== */
/*   LINE BY LINE SCREEN CAPTURE IN EMULATED TIME                  */
/*                                                                 */
/*   On a real QL line L is fetched when the beam reaches it. Here */
/*   every line is copied when it starts, counting lines of 64 us  */
/*   (480 cycles at SPEED = 1) from the vertical sync: see         */
/*   zx8301_line_time(). One buffer is filled while the renderer   */
/*   draws the other one.                                          */
/* =============================================================== */

// PAL/NTSC frame geometry: see zx8301.c
#include "zx8301.h"
#include "ipc.h"
#define QL_ACTIVE_LINES ZX_VISIBLE_LINES

extern int display_mode;
extern uint64_t ql_cycles;
#include "qimsi.h"
#include "qimi.h"
#include "ice.h"
#include "thor.h"

uint64_t ql_snapshot_at = UINT64_MAX;  // cycle at which to copy the next line

static uint8_t *snap_buf[2] = { NULL, NULL };
static uint32_t snap_buf_len = 0;
// Display mode and blank bit of $18063 when each line was captured, so that
// programs that change them in the middle of the screen are drawn as on a QL
/* The line the beam is scanning: its memory, as QL addresses, and the cycle
 * at which it starts. The ZX8301 fetches its words one by one as the beam
 * reaches them, so a write by the CPU to a word not fetched yet still shows
 * in this frame (memaccess.c calls QLSDLScreenWrite). */
uint32_t snap_hot_lo = 0, snap_hot_hi = 0;
static uint32_t snap_hot_off = 0;       /* offset of the line in snap_buf */
static int snap_hot_line = -1;
static uint64_t snap_hot_t0 = 0;
static uint8_t *snap_mode[2] = { NULL, NULL };
static uint8_t *snap_blank[2] = { NULL, NULL };
static int snap_lines = 0;
static volatile int snap_front = -1;   // buffer drawn by the renderer (-1 = none)
static int snap_back = 0;              // buffer being filled
static int snap_line = 0;              // next line to copy
static bool snap_active = false;       // a frame capture is in progress
static uint64_t snap_base = 0;         // cycle of the frame interrupt
static uint64_t snap_frame_len = 0;    // cycles per frame (0 = unlimited speed)
static bool snapshot_blank = false;

static uint64_t snap_time_for_line(int line)
{
	// With larger resolutions the lines are spread over the 256 active ones.
	unsigned vline = (unsigned)((uint64_t)line * QL_ACTIVE_LINES / qlscreen.yres);
	return zx8301_line_time(snap_base, snap_frame_len, vline) + 1;
}

static bool snap_ensure_buffers(void)
{
	if (snap_buf_len == qlscreen.qm_len)
		return true;

	snap_front = -1;
	for (int i = 0; i < 2; i++) {
		free(snap_buf[i]);
		free(snap_mode[i]);
		free(snap_blank[i]);
		snap_buf[i] = calloc(1, qlscreen.qm_len);
		snap_mode[i] = calloc(1, qlscreen.yres);
		snap_blank[i] = calloc(1, qlscreen.yres);
	}
	if (!snap_buf[0] || !snap_buf[1] || !snap_mode[0] || !snap_mode[1] ||
	    !snap_blank[0] || !snap_blank[1]) {
		for (int i = 0; i < 2; i++) {
			free(snap_buf[i]);
			free(snap_mode[i]);
			free(snap_blank[i]);
			snap_buf[i] = snap_mode[i] = snap_blank[i] = NULL;
		}
		snap_buf_len = 0;
		snap_lines = 0;
		return false;
	}
	snap_buf_len = qlscreen.qm_len;
	snap_lines = qlscreen.yres;
	return true;
}

static void snap_copy_line(int line)
{
	uint32_t off = (uint32_t)line * qlscreen.linel;

	if (off + qlscreen.linel > snap_buf_len || line >= snap_lines)
		return;
	memcpy(snap_buf[snap_back] + off,
	       (uint8_t *)memBase + qlscreen.qm_lo + off, qlscreen.linel);
	snap_mode[snap_back][line] = (uint8_t)display_mode;
	snap_blank[snap_back][line] = is_display_blank;

	// From now on the beam scans this line
	snap_hot_line = line;
	snap_hot_t0 = snap_time_for_line(line);
	snap_hot_lo = qlscreen.qm_lo + off;
	snap_hot_hi = snap_hot_lo + qlscreen.linel;
	snap_hot_off = off;
}

/* The CPU wrote n bytes at addr, in the line the beam is scanning: the
 * words the ZX8301 has not fetched yet take the new value. Each word covers
 * 8 pixel clocks (8 pixels in MODE 4, 4 double pixels in MODE 8). */
void QLSDLScreenWrite(uint32_t addr, unsigned n)
{
	unsigned i;

	if (snap_hot_line < 0 || !snap_buf[snap_back])
		return;
	for (i = 0; i < n; i++) {
		uint32_t a = addr + i;
		uint64_t word, fetch;

		if (a < snap_hot_lo || a >= snap_hot_hi)
			continue;
		word = (a - snap_hot_lo) >> 1;
		fetch = snap_hot_t0 + zx8301_px_cycles(snap_frame_len,
			(uint64_t)zx8301_fetch_px + 8 * word);
		/* relative to the line as it was copied: the screen base may have
		 * changed since (double buffering, $18063 bit 7) */
		if (ql_cycles < fetch &&
		    snap_hot_off + (a - snap_hot_lo) < snap_buf_len)
			snap_buf[snap_back][snap_hot_off + (a - snap_hot_lo)] =
				*((uint8_t *)memBase + a);
	}
}

static void snap_present(void)
{
	snap_hot_lo = snap_hot_hi = 0;
	snap_hot_line = -1;
	// The whole screen is hidden only if every line was blanked
	bool all_blank = snap_lines > 0;
	for (int i = 0; i < snap_lines && all_blank; i++)
		all_blank = snap_blank[snap_back][i] != 0;
	snapshot_blank = all_blank;
	snap_front = snap_back;
	snap_back ^= 1;
	snap_active = false;

	if (renderer_idle) {
		SDL_Event event;
		event.type = SDL_USEREVENT;
		event.user.type = SDL_USEREVENT;
		event.user.code = USER_CODE_SCREENREFRESH;
		event.user.data1 = NULL;
		event.user.data2 = NULL;
		SDL_PushEvent(&event);
	}
}

// Called from FrameInt (emulation thread): a new frame starts.
void QLSDLFrameStart(uint64_t now, uint64_t frame_len)
{
	if (!snap_ensure_buffers()) {
		ql_snapshot_at = UINT64_MAX;
		return;
	}

	// If the previous frame was not completed (the CPU was stopped and
	// time did not advance), copy the remaining lines: video memory does
	// not change while the CPU is stopped.
	if (snap_active) {
		while (snap_line < qlscreen.yres)
			snap_copy_line(snap_line++);
		snap_present();
	}

	snap_line = 0;
	snap_active = true;
	snap_base = now;
	snap_frame_len = frame_len;
	ql_snapshot_at = snap_time_for_line(0);
}

// Called from ExecuteLoop when ql_cycles >= ql_snapshot_at.
// Copies every line whose time has come.
void QLSDLSnapshotLine(void)
{
	if (!snap_active) {
		ql_snapshot_at = UINT64_MAX;
		return;
	}

	while (snap_line < qlscreen.yres &&
	       snap_time_for_line(snap_line) <= ql_cycles)
		snap_copy_line(snap_line++);

	if (snap_line >= qlscreen.yres) {
		snap_present();
		ql_snapshot_at = UINT64_MAX;
	} else {
		ql_snapshot_at = snap_time_for_line(snap_line);
	}
}

typedef enum {
	KEY_US,
	KEY_GB,
	KEY_DE,
	KEY_GB_CH,
	KEY_ES,
	KEY_IT,
	KEY_PT,
} KeyboardType;

typedef enum {
	KEY_ACTION_NONE,
	KEY_ACTION_DIA,
	KEY_ACTION_CIR,
} KeyboardAction;

typedef struct DeadKey {
	int id; // Dead key id
	bool ignore; // True if dead key release should not be sent to ROM
	int replace_code; // Key code sent to ROM to generate accented char
	KeyboardAction
		action; // Indicates if dead key active, and if so, the type of accent to be added
} DeadKey;

KeyboardType keyboard = KEY_US;
DeadKey dkey;

struct QLcolor {
	int r;
	int g;
	int b;
};

struct QLcolor QLcolors[16] = {
	{ 0x00, 0x00, 0x00 }, { 0x00, 0x00, 0xFF }, { 0xFF, 0x00, 0x00 },
	{ 0xFF, 0x00, 0xFF }, { 0x00, 0xFF, 0x00 }, { 0x00, 0xFF, 0xFF },
	{ 0xFF, 0xFF, 0x00 }, { 0xFF, 0xFF, 0xFF }, { 0x3f, 0x3f, 0x3f },
	{ 0x00, 0x00, 0x7f }, { 0x7f, 0x00, 0x00 }, { 0x7f, 0x00, 0x7f },
	{ 0x00, 0x7f, 0x00 }, { 0x00, 0x7f, 0x7f }, { 0x7f, 0x7f, 0x00 },
	{ 0x7f, 0x7f, 0x7f },
};

struct QLcolor QLcolors_unsat[16] = {
	{ 0x00, 0x00, 0x00 }, { 0x00, 0x00, 0xB0 }, { 0xB0, 0x00, 0x00 },
	{ 0xB0, 0x00, 0xB0 }, { 0x00, 0xB0, 0x00 }, { 0x00, 0xB0, 0xB0 },
	{ 0xB0, 0xB0, 0x00 }, { 0xB0, 0xB0, 0xB0 }, { 0x3f, 0x3f, 0x3f },
	{ 0x00, 0x00, 0x7f }, { 0x7f, 0x00, 0x00 }, { 0x7f, 0x00, 0x7f },
	{ 0x00, 0x7f, 0x00 }, { 0x00, 0x7f, 0x7f }, { 0x7f, 0x7f, 0x00 },
	{ 0x7f, 0x7f, 0x7f },
};

struct QLcolor QLcolors_gray[16] = {
	{ 0x00, 0x00, 0x00 }, { 0x12, 0x12, 0x12 }, { 0x36, 0x36, 0x36 },
	{ 0x48, 0x48, 0x48 }, { 0xB6, 0xB6, 0xB6 }, { 0xC8, 0xC8, 0xC8 },
	{ 0xEC, 0xEC, 0x00 }, { 0xFF, 0xFF, 0xFF }, { 0x3f, 0x3f, 0x3f },
	{ 0x09, 0x09, 0x09 }, { 0x1B, 0x1B, 0x1B }, { 0x24, 0x00, 0x24 },
	{ 0x5A, 0x5A, 0x5A }, { 0x63, 0x63, 0x63 }, { 0x75, 0x75, 0x75 },
	{ 0x7f, 0x7f, 0x7f },
};

uint32_t SDLcolors[16];

struct SDLQLMap {
	SDL_Keycode sdl_kc;
	int code;
};

struct SDLQLMap_f {
	int mod;
	SDL_Keycode sdl_kc;
	int code;
};

#define MOD_NONE (0x0)
#define MOD_ALT (1 << 0)
#define MOD_CTRL (1 << 1)
#define MOD_SHIFT (1 << 2)
#define MOD_WILD (1 << 3)
#define MOD_GRF (1 << 4)
#define MOD_CSFT (MOD_CTRL | MOD_SHIFT)

static struct SDLQLMap_f *sdlqlmap = NULL;
static void setKeyboardLayout(void);

/* GIMP RGBA C-Source image dump (sQLuxLogo2.c) */

static const struct {
	unsigned width;
	unsigned height;
	unsigned bytes_per_pixel; /* 2:RGB16, 3:RGB, 4:RGBA */
	uint8_t pixel_data[32 * 32 * 4 + 1];
} sqluxlogo = {
	32,
	32,
	4,
	"\377\377\377\377\000\000\000\377\377\377\377\377\000\000\000\377\377\377\377\377\000\000"
	"\000\377\377\377\377\377\000\000\000\377\377\377\377\377\000\000\000\377\377\377\377\377"
	"\000\000\000\377\377\377\377\377\000\000\000\377\377\377\377\377\000\000\000\377\377\377\377"
	"\377\000\000\000\377\377\377\377\377\000\000\000\377\377\377\377\377\000\000\000\377\377\377"
	"\377\377\000\000\000\377\377\377\377\377\000\000\000\377\377\377\377\377\000\000\000\377\377"
	"\377\377\377\000\000\000\377\377\377\377\377\000\000\000\377\000\000\000\377\377\377\377\377"
	"\000\000\000\377\377\377\377\377\000\000\000\377\377\377\377\377\000\000\000\377\377\377\377"
	"\377\000\000\000\377\377\377\377\377\000\000\000\377\377\377\377\377\000\000\000\377\377\377"
	"\377\377\000\000\000\377\377\377\377\377\000\000\000\377\377\000\000\377\000\000\000\377\377\000"
	"\000\377\000\000\000\377\377\000\000\377\000\000\000\377\377\000\000\377\000\000\000\377\377\000\000\377"
	"\000\000\000\377\377\000\000\377\000\000\000\377\377\000\000\377\000\000\000\377\377\377\377\377\377"
	"\377\377\377\000\000\000\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\000\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\000\000\000"
	"\377\000\000\000\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\000\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\000\000\000\377\377\377"
	"\377\377\377\377\377\377\000\000\000\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\000\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\000\000\000\377\000\000\000\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\000\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\000\000"
	"\000\377\377\377\377\377\377\377\377\377\000\000\000\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\000\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\000\000\000\377\000\000\000\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\000\000\000\377"
	"\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377"
	"\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377"
	"\377\000\000\377\000\000\000\377\377\377\377\377\377\377\377\377\000\000\000\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\000\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377"
	"\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377"
	"\377\000\000\377\377\000\000\377\377\000\000\377\000\000\000\377\000\000\000\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\000\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\000\000\000\377\377\377\377\377\377\377\377\377"
	"\000\000\000\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\000\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\000\000\000\377\000\000\000\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\000\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\000\000\000\377\377\377\377\377\377"
	"\377\377\377\000\000\000\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\000\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\000\000\000"
	"\377\000\000\000\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\000\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\000\000\000\377\377\377"
	"\377\377\377\377\377\377\000\000\000\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\000\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\000\000\000\377\000\000\000\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\000\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\000\000"
	"\000\377\377\377\377\377\377\377\377\377\000\000\000\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\000\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377"
	"\000\000\377\377\000\000\377\000\000\000\377\011\000\000\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\000\000\000\377"
	"\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377"
	"\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377"
	"\377\000\000\377\000\000\000\377\377\377\377\377\377\377\377\377\000\000\000\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\000\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377"
	"\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377"
	"\377\000\000\377\377\000\000\377\377\000\000\377\000\000\000\377\000\000\000\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377"
	"\377\377\000\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000\000\377\377\000"
	"\000\377\377\000\000\377\377\000\000\377\000\000\000\377\377\377\377\377\000\000\000\377\000\000\000"
	"\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000"
	"\000\000\377\000\000\000\377\377\000\000\377\000\000\000\377\377\000\000\377\000\000\000\377\377\000\000\377"
	"\000\000\000\377\377\000\000\377\000\000\000\377\377\000\000\377\000\000\000\377\377\000\000\377\000\000\000"
	"\377\377\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000"
	"\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000"
	"\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000"
	"\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000"
	"\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000"
	"\377\000\377\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000"
	"\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000"
	"\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000"
	"\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377"
	"\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000"
	"\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000"
	"\000\377\000\377\000\377\000\377\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\377\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\377\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\377\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\377\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377"
	"\000\000\000\377\000\377\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\377\000\377\000\377\000\377\000\377\000\377\000\000\000\377\000\000\000"
	"\377\000\377\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000"
	"\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\377\000\377\000\000\000\377"
	"\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\377\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377\000\377\000\377\000\000\000"
	"\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\377\000\377\000\377"
	"\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\377\000\377\000\000\000\377\000"
	"\377\000\377\000\000\000\377\000\377\000\377\000\377\000\377\000\377\000\377\000\377\000\377\000\377"
	"\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\377\000\377\000\377\000\377\000\377\000\377"
	"\000\000\000\377\000\377\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\377\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000"
	"\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000"
	"\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000"
	"\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000"
	"\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000"
	"\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000"
	"\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000"
	"\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000"
	"\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000"
	"\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377"
	"\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000\000\000\377\000"
	"\000\000\377\000\000\000\377\000\000\000\377",
};

#ifndef SDL_JOYSTICK_DISABLED
typedef struct {
	SDL_Joystick *sdl_id; // Assigned SDL handle
	int which; // Index into SDL joysticks list
	int left_axis; // SDL axis id for left / right
	int up_axis; // SDL axis id for up / down
} joy_data;

int joy_char[2][5] = { { 49, 52, 50, 55, 54 }, // left, right, up, down, fire
		       { 57, 60, 56, 59, 61 } };

static joy_data joy[2] = { { NULL, -1, 0, 1 }, { NULL, -1, 0, 1 } };
#endif

static bool QLSDLCreateDisplay(int w, int h, int ly, uint32_t *id,
			       const char *name, uint32_t sdl_window_mode);
static void QLSDLUpdateScreen();
static void QLSDLUpdatePixelBuffer();

static void QLSDLInitJoystick(void);
static void QLSDLOpenJoystick(int index, int which);
static void QLProcessJoystickAxis(Sint32 which, Uint8 axis, Sint16 value);
static void QLProcessJoystickButton(Sint32 which, Sint16 button,
				    Sint16 pressed);
static int QLConvertWhichToIndex(Sint32 which);

/* =============================================================== */
/*           NEW HIGH PRECISION (50.000 Hz) PULSE                  */
/* 				(Replaces legacy QLSDL50Hz)"                       */
/* =============================================================== */
static int active_metronome = 1;
extern int schedCount;

int Pulse50Thread(void *ptr) {
    Uint64 frequency = SDL_GetPerformanceFrequency();
    // A frame is a whole number of lines: 19.968 ms PAL (50.08 Hz),
    // 16.558 ms NTSC (60.39 Hz)
    Uint64 ticks_por_frame = frequency * zx8301_frame_cycles() / ZX_CPU_HZ;

    Uint64 next_frame = SDL_GetPerformanceCounter();

    while (active_metronome) {
        Uint64 Now = SDL_GetPerformanceCounter();

        // VSYNC EDGE (ULA Line 271): Triggers CPU interrupt
        if (Now >= next_frame) {
            SDL_AtomicSet(&doPoll, 1);
            schedCount = 0;

            if (sem50Hz) {
                if (!SDL_SemValue(sem50Hz)) {
                    SDL_SemPost(sem50Hz);
                }
            }

            // Next frame at 20ms
            next_frame += ticks_por_frame;
            if (Now > next_frame + frequency) {
                next_frame = Now + ticks_por_frame;
            }
        }

        // The screen refresh is no longer triggered here: it is triggered
        // by the line by line capture in emulated time (QLSDLSnapshotLine).

        Now = SDL_GetPerformanceCounter();
        Uint64 target = next_frame;

        if (Now < target) {
            Uint64 remaining_ticks = target - Now;
            double ms_remaining = ((double)remaining_ticks * 1000.0) / frequency;

            // If more than 1.2ms remain, sleep to save CPU cycles
            if (ms_remaining > 1.2) {
                SDL_Delay((Uint32)(ms_remaining - 1.0));
            } else {
                // If remaining time is very short, use busy-wait for maximum precision
                SDL_Delay(0); 
            }
        }
    }
    return 0;
}



void QLSDLScreen(void)
{
	SDL_DisplayMode sdl_mode;
	uint32_t sdl_window_mode;
	int i, w, h;
	double ay;
	const char *sysrom = emulatorOptionString("sysrom");
	const char *win_size, *shader_str;

	snprintf(sdl_win_name, 128, "sQLux - %s, %dK", sysrom, RTOP / 1024);

	Uint32 flags = SDL_INIT_VIDEO | SDL_INIT_TIMER;
#ifndef SDL_JOYSTICK_DISABLED
	flags |= SDL_INIT_JOYSTICK;
#endif
	if (SDL_Init(flags) < 0) {
		printf("SDL_Init Error: %s\n", SDL_GetError());
		exit(-1);
	}

	sdl_video_driver = SDL_GetCurrentVideoDriver();
	SDL_GetCurrentDisplayMode(0, &sdl_mode);

	if (V1)
		printf("Video Driver %s xres %d yres %d\n", sdl_video_driver,
		       sdl_mode.w, sdl_mode.h);

	/* only allow fixaspect on QL screen modes */
	if (qlscreen.xres != 512 || qlscreen.yres != 256) {
		ql_screen_ratio = 1.0;
	} else {
		/* Fix the aspect ratio to more like real hardware
	   Note 1.355 is the ratio used in QL Roms (see Minerva disassembly) */
		int aspect = emulatorOptionInt("fixaspect");
		if (aspect == 1) {
			ql_screen_ratio = (3.0 / 2.0);
		} else if (aspect == 2) {
			ql_screen_ratio = 1.355;
		} else if (aspect == 3) {
			ql_screen_ratio = 2.0;
		} else {
			ql_screen_ratio = 1.0;
		}
	}

	/* Ensure width and height are always initialised to sane values */
	ay = (double)(qlscreen.yres * ql_screen_ratio);
	w = qlscreen.xres;
	h = (int)lrint(ay);

	/* Initialize keyboard table (doesn't belong here, but was convenient...) */
	setKeyboardLayout();

	if (sdl_video_driver != NULL &&
		    (strcmp(sdl_video_driver, "x11") == 0) ||
	    (strcmp(sdl_video_driver, "cocoa") == 0) ||
	    (strcmp(sdl_video_driver, "windows") == 0) ||
	    (strcmp(sdl_video_driver, "emscripten") == 0) ||
	    (strcmp(sdl_video_driver, "wayland") == 0) && sdl_mode.w >= 800 &&
		    sdl_mode.h >= 600) {
		sdl_window_mode = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;

		win_size = emulatorOptionString("win_size");
		if (!strcmp("2x", win_size)) {
			w = qlscreen.xres * 2;
			h = lrint(ay * 2.0);
		} else if (!strcmp("3x", win_size)) {
			w = qlscreen.xres * 3;
			h = lrint(ay * 3.0);
		} else if (!strcmp("max", win_size)) {
			sdl_window_mode |= SDL_WINDOW_MAXIMIZED;
		} else if (!strcmp("full", win_size)) {
			sdl_window_mode |= SDL_WINDOW_FULLSCREEN_DESKTOP;
			ql_fullscreen = true;
		}
	} else {
		sdl_window_mode = SDL_WINDOW_FULLSCREEN_DESKTOP;
	}

	int shader = 0;
#ifdef ENABLE_SHADERS
	shader = emulatorOptionInt("shader");
	if (shader != 0) {
		shaders_selected = true;
	}
#endif

	bool created = false;
	if (shaders_selected) {
		shader_str = emulatorOptionString("shader_file");
		created = QLGPUCreateDisplay(w, h, (int)lrint(ay), &ql_windowid,
					     sdl_win_name, sdl_window_mode,
					     shader, shader_str);
	} else {
		created = QLSDLCreateDisplay(w, h, (int)lrint(ay), &ql_windowid,
					     sdl_win_name, sdl_window_mode);
	}

	if (!created) {
		printf("Window creation failed\n");
		exit(-1);
	}

	SDL_SetHint(SDL_HINT_GRAB_KEYBOARD, "1");
	SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");

	QLSDLInitJoystick();

	SDL_AtomicSet(&doPoll, 0);
	sem50Hz = SDL_CreateSemaphore(0);

	SDL_CreateThread(Pulse50Thread, "MetronomoQL", NULL);
}

static bool QLSDLCreateDisplay(int w, int h, int ly, uint32_t *id,
			       const char *name, uint32_t sdl_window_mode)
{
	ql_window =
		SDL_CreateWindow(name, SDL_WINDOWPOS_CENTERED,
				 SDL_WINDOWPOS_CENTERED, w, h, sdl_window_mode);

	if (ql_window == NULL) {
		printf("SDL_CreateWindow Error: %s\n", SDL_GetError());
		return false;
	}

	QLSDLCreateIcon(ql_window);
	ql_windowid = SDL_GetWindowID(ql_window);

	ql_renderer = SDL_CreateRenderer(ql_window, -1,
					 SDL_RENDERER_ACCELERATED |
						 SDL_RENDERER_PRESENTVSYNC);

#ifdef SQLUX_MCP_BRIDGE
	/* SDL's dummy video driver only supplies a software renderer. */
	if (!ql_renderer && strcmp(sdl_video_driver, "dummy") == 0)
		ql_renderer = SDL_CreateRenderer(ql_window, -1, SDL_RENDERER_SOFTWARE);
#endif
	SDL_RenderSetLogicalSize(ql_renderer, qlscreen.xres, ly);

	dest_rect.x = dest_rect.y = 0;
	dest_rect.w = qlscreen.xres;
	dest_rect.h = ly;

	if (emulatorOptionInt("filter"))
		SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");

	ql_screen = SDL_CreateRGBSurfaceWithFormat(
		0, qlscreen.xres, qlscreen.yres, 32, SDL_PIXELFORMAT_RGBA32);

	if (ql_screen == NULL) {
		printf("Error Creating Surface\n");
		return false;
	}

	ql_texture = SDL_CreateTexture(ql_renderer, SDL_PIXELFORMAT_RGBA32,
				       SDL_TEXTUREACCESS_STREAMING,
				       ql_screen->w, ql_screen->h);

	if (ql_texture == NULL) {
		printf("Error Creating texture\n");
		return false;
	}
	QLSDLCreatePalette(ql_screen->format);
	return true;
}

void QLSDLCreateIcon(SDL_Window *window)
{
	SDL_Surface *icon;
	uint32_t rmask, gmask, bmask, amask;

#if SDL_BYTEORDER == SDL_BIG_ENDIAN
	int shift = (sqluxlogo.bytes_per_pixel == 3) ? 8 : 0;
	rmask = 0xff000000 >> shift;
	gmask = 0x00ff0000 >> shift;
	bmask = 0x0000ff00 >> shift;
	amask = 0x000000ff >> shift;
#else // little endian, like x86
	rmask = 0x000000ff;
	gmask = 0x0000ff00;
	bmask = 0x00ff0000;
	amask = (sqluxlogo.bytes_per_pixel == 3) ? 0 : 0xff000000;
#endif
	icon = SDL_CreateRGBSurfaceFrom(
		(void *)sqluxlogo.pixel_data, sqluxlogo.width, sqluxlogo.height,
		sqluxlogo.bytes_per_pixel * 8,
		sqluxlogo.bytes_per_pixel * sqluxlogo.width, rmask, gmask,
		bmask, amask);

	SDL_SetWindowIcon(window, icon);
	SDL_FreeSurface(icon);
}

static void create_palette(const SDL_PixelFormat *format, uint32_t *colors)
{
	int option = emulatorOptionInt("palette");
	for (int i = 0; i < 16; i++) {
		if (option == 2) {
			colors[i] = SDL_MapRGB(format, QLcolors_gray[i].r,
						  QLcolors_gray[i].g,
						  QLcolors_gray[i].b);
		} else if (option == 1) {
			colors[i] = SDL_MapRGB(format, QLcolors_unsat[i].r,
						  QLcolors_unsat[i].g,
						  QLcolors_unsat[i].b);
		} else {
			colors[i] = SDL_MapRGB(format, QLcolors[i].r,
						  QLcolors[i].g, QLcolors[i].b);
		}
	}
}

void QLSDLCreatePalette(const SDL_PixelFormat *format)
{
	create_palette(format, SDLcolors);
}

// Updated by the renderer and sampled by MCP captures.
static SDL_atomic_t curframe;

static void emulatorUpdatePixelBufferQL(uint32_t *pixelPtr32,
					uint8_t *emulatorScreenPtr,
					uint8_t *emulatorScreenPtrEnd,
					const uint8_t *line_mode,
					const uint8_t *line_blank,
					const uint32_t *colors, int frame)
{
	int line = 0;

	while (emulatorScreenPtr < emulatorScreenPtrEnd) {
		// Each line is decoded with the mode it had when captured
		uint8_t *lineEnd = emulatorScreenPtr + qlscreen.linel;
		int mode = line_mode[line];
		bool blank = line_blank[line] != 0;
	uint32_t flashbg = 0;
	int flashon = 0;

		if (lineEnd > emulatorScreenPtrEnd)
			lineEnd = emulatorScreenPtrEnd;

		if (blank) {
			// A blanked line is black, whatever the mode
			while (emulatorScreenPtr < lineEnd) {
				emulatorScreenPtr += 2;
				for (int i = 0; i < 8; i++)
					*pixelPtr32++ = colors[0];
			}
			line++;
			continue;
		}

		while (emulatorScreenPtr < lineEnd) {
		uint8_t t1 = *emulatorScreenPtr++;
		uint8_t t2 = *emulatorScreenPtr++;

			switch (mode) {
		case 8:
			for (int i = 6; i > -2; i -= 2) {
				uint8_t p1 = (t1 >> i) & 0x03;
				uint8_t p2 = (t2 >> i) & 0x03;

				int color = ((p1 & 2) << 1) + ((p2 & 3));
				int flashbit = (p1 & 1);

				uint32_t x = colors[color];

				if ((frame & BIT(5)) && flashon) {
					x = flashbg;
				}

				*pixelPtr32++ = x;
				*pixelPtr32++ = x;

					// flash happens after the pixel; it ends
					// at the end of the line
				if (flashbit) {
					if (flashon == 0) {
						flashbg = x;
						flashon = 1;
					} else {
						flashon = 0;
					}
				}
			}
			break;
		case 1:
		case 4:
			default:
			for (int i = 7; i > -1; i--) {
				uint8_t p1 = (t1 >> i) & 0x01;
				uint8_t p2 = (t2 >> i) & 0x01;

				int color = ((p1 & 1) << 2) + ((p2 & 1) << 1) +
					    ((p1 & 1) & (p2 & 1));

				uint32_t x = colors[color];

				*pixelPtr32++ = x;
			}
			break;
		}
	}
		line++;
	}
}

#ifdef SQLUX_MCP_BRIDGE
int QLSDLCaptureRGBA(uint32_t *pixels)
{
	/* The emulation thread owns the buffers while it captures this frame. */
	int front = snap_front;
	if (front < 0)
		return 0;

	SDL_PixelFormat *format = SDL_AllocFormat(SDL_PIXELFORMAT_RGBA32);
	if (!format)
		return 0;
	uint32_t colors[16];
	create_palette(format, colors);
	SDL_FreeFormat(format);

	emulatorUpdatePixelBufferQL(pixels, snap_buf[front],
				    snap_buf[front] + snap_buf_len,
				    snap_mode[front], snap_blank[front],
				    colors, SDL_AtomicGet(&curframe));
	return 1;
}
#endif

static void QLSDLUpdatePixelBuffer()
{
	int front = snap_front;
	if (front < 0)
		return;
	uint8_t *emulatorScreenPtr = snap_buf[front];
	uint8_t *emulatorScreenPtrEnd = emulatorScreenPtr + snap_buf_len;

	if (SDL_MUSTLOCK(ql_screen)) {
		SDL_LockSurface(ql_screen);
	}


	emulatorUpdatePixelBufferQL(ql_screen->pixels, emulatorScreenPtr,
				    emulatorScreenPtrEnd, snap_mode[front],
				    snap_blank[front], SDLcolors,
				    SDL_AtomicAdd(&curframe, 1));

	if (SDL_MUSTLOCK(ql_screen)) {
		SDL_UnlockSurface(ql_screen);
	}
}

// Needed for the shader code
void QLSDLWritePixels(uint32_t *pixelPtr32)
{
	int front = snap_front;
	if (front < 0)
		return;
	uint8_t *emulatorScreenPtr = snap_buf[front];
	uint8_t *emulatorScreenPtrEnd = emulatorScreenPtr + snap_buf_len;

	emulatorUpdatePixelBufferQL(pixelPtr32, emulatorScreenPtr,
				    emulatorScreenPtrEnd, snap_mode[front],
				    snap_blank[front], SDLcolors,
				    SDL_AtomicAdd(&curframe, 1));
}

void QLSDLRenderScreen(void)
{
	void *texture_buffer;
	int pitch;
	int w, h;
	SDL_PixelFormat pixelformat;

	SDL_UpdateTexture(ql_texture, NULL, ql_screen->pixels,
			  ql_screen->pitch);
	SDL_RenderClear(ql_renderer);
	if (!snapshot_blank) {
		SDL_RenderCopyEx(ql_renderer, ql_texture, NULL, &dest_rect, 0, NULL,
				 SDL_FLIP_NONE);
	}

	SDL_RenderPresent(ql_renderer);
}

void SDLQLFullScreen(void)
{
	int w, h;

	ql_fullscreen = !ql_fullscreen;

	if (shaders_selected) {
		QLGPUSetFullscreen();
	} else {
		SDL_SetWindowFullscreen(
			ql_window,
			ql_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
	}
}

static void QLSDLUpdateScreen()
{
	renderer_idle = false;
	if (shaders_selected) {
		QLGPUUpdateDisplay();
	} else {
		QLSDLUpdatePixelBuffer();
		QLSDLRenderScreen();
	}
	renderer_idle = true;
}

static void QLSDLInitJoystick(void)
{
#ifndef SDL_JOYSTICK_DISABLED
	// Open joystick 1 and 2, if defined
	QLSDLOpenJoystick(0, emulatorOptionInt("joy1"));
	QLSDLOpenJoystick(1, emulatorOptionInt("joy2"));
#endif
}

static void QLSDLOpenJoystick(int index, int which)
{
#ifndef SDL_JOYSTICK_DISABLED
	if ((which > 0) && (which < 9)) {
		// Convert from 1-base to 0-base
		int which0 = which - 1;
		int joysticks = SDL_NumJoysticks();

		if (joysticks) {
			// Check for duplicate indexes
			if (QLConvertWhichToIndex(which0) == -1) {
				if (joysticks > which0) {
					joy[index].sdl_id =
						SDL_JoystickOpen(which0);
					if (joy[index].sdl_id == NULL) {
						if (V1)
							printf("Joystick %i initialisation failed\n",
							       index + 1);
					} else {
						joy[index].which = which0;
						if (V1)
							printf("Joystick %i initialised\n",
							       index + 1);
					}
				} else {
					if (V1)
						printf("Joystick %i initialisation failed. Index %i too high\n",
						       index + 1, which);
				}
			} else {
				if (V1)
					printf("Joystick %i initialisation failed. Duplicate index %i\n",
					       index + 1, which);
			}
		} else {
			if (V1)
				printf("No joysticks detected by SDL2\n");
		}
	} else {
		if ((V1) && which)
			printf("Joystick %i initialisation failed. Unknown index: %i\n",
			       index + 1, which);
	}
#endif
}

/* Store the keys pressed */
unsigned int sdl_keyrow[] = { 0, 0, 0, 0, 0, 0, 0, 0 };
static int sdl_shiftstate, sdl_controlstate, sdl_altstate, sdl_grfstate;
#ifdef SQLUX_MCP_BRIDGE
static SDL_atomic_t mcp_modifiers;
#endif
int usegrfstate = 0;

/*
 * Low level IPC: the 8049 scans the keyboard matrix itself. Every change of
 * a key is queued for it in order (ipc_lle_key); SHIFT, CTRL and ALT are
 * QL codes 0, 1 and 2, and follow the keys physically held. Only a key
 * that the host keyboard handling translates into a QL key with other
 * modifiers (a symbol that is in another place on the QL keyboard) must
 * appear together with the modifiers of its translation: they are queued
 * before the key and the physical ones are restored after its release, so
 * the 8049 never sees both change in the same scan. Any other key leaves
 * the modifiers alone, so that they can be pressed and released while it is
 * held, as a game expects.
 */
static int lle_mods = 0;                /* modifiers queued: ALT 1, CTRL 2, SHIFT 4 */
static int lle_forced_code = -1;        /* translated key held, -1 = none */

int QLSDLKeyModifiers(void)
{
	int modifiers = sdl_altstate | (sdl_controlstate << 1) | (sdl_shiftstate << 2);
#ifdef SQLUX_MCP_BRIDGE
	modifiers |= SDL_AtomicGet(&mcp_modifiers);
#endif
	return modifiers;
}

static void SDLQLSetMods(int mods)
{
	static const struct { int bit, code; } m[3] = { { 4, 0 }, { 2, 1 }, { 1, 2 } };
	int i;

	for (i = 0; i < 3; i++)
		if ((mods ^ lle_mods) & m[i].bit)
			ipc_lle_key(m[i].code, mods & m[i].bit);
	lle_mods = mods;
}

static void SDLQLKeyrowChg(int code, int press)
{
	code &= 0xff; // Make sure that array bounds are not exceeded
	int row = 7 - code / 8;
	int col = 0x1 << (code % 8);
	int was = (sdl_keyrow[row] & col) != 0;

	if (press)
		sdl_keyrow[row] |= col;
	else
		sdl_keyrow[row] &= ~col;

	if (ipc_lle_active() && was != (press != 0))
		ipc_lle_key(code, press);
}

/* Called when a physical modifier changes */
static void SDLQLModsChanged(void)
{
	if (ipc_lle_active() && lle_forced_code < 0)
		SDLQLSetMods(QLSDLKeyModifiers());
}

/*
 * A key translated into a QL key code with modifiers. With the high level
 * IPC only the keyrow state is updated (if hle_row); with the low level IPC
 * the modifiers and the key are queued in the right order.
 */
static void SDLQLKeyEvent(int mod, int code, int pressed, int hle_row)
{
	if (!ipc_lle_active()) {
		if (hle_row)
			SDLQLKeyrowChg(code, pressed);
		return;
	}
	if (pressed) {
		if (code == lle_forced_code)
			return;         /* key repeat */
		if ((mod & 7) != QLSDLKeyModifiers()) {
			/* translated key: with the modifiers of its translation */
			SDLQLSetMods(mod & 7);
			lle_forced_code = code;
		} else if (lle_forced_code >= 0) {
			/* a key with the physical modifiers ends the translation */
			lle_forced_code = -1;
			SDLQLSetMods(QLSDLKeyModifiers());
		}
		SDLQLKeyrowChg(code, 1);
	} else {
		SDLQLKeyrowChg(code, 0);
		if (code == lle_forced_code) {
			lle_forced_code = -1;
			SDLQLSetMods(QLSDLKeyModifiers());
		}
	}
}

// Adjust for Windows and X11 generating different scan codes for dead keys
#ifdef __WIN32__
#define SDL_DEADKEY_1 SDLK_BACKQUOTE
#else
#define SDL_DEADKEY_1 SDLK_SLASH
#endif
#define SDL_DEADKEY_2 180

// Note this is the Windows keymap. Modified from MacOS with no test
static struct SDLQLMap_f sdlqlmap_DE[] = {
	// These should be valid for all platforms
	{ MOD_WILD, SDLK_z, QL_Y }, // Y	OK
	{ MOD_WILD, SDLK_y, QL_Z }, // Z	OK
	{ MOD_WILD, SDLK_MINUS, QL_SS }, // ß?	OK
	{ MOD_WILD, 0xE4, QL_QUOTE }, // Ää 	OK
	{ MOD_WILD, 0xF6, QL_SEMICOLON }, // Öö	OK
	{ MOD_WILD, 0xFC, QL_LBRACKET }, // Üü 	OK
	{ MOD_WILD, 0x3c, QL_BACKSLASH }, // <>	OK
	{ MOD_WILD, 0x23, QL_EQUAL }, // #' 	OK
	{ MOD_SHIFT, 0xb4, (SWAP_CNTRL | QL_SLASH) }, // ` 	OK
	{ MOD_NONE, 0xb4, (SWAP_SHIFT | QL_EQUAL) }, // ' on acc key OK
	{ MOD_NONE, 0x5e, (SWAP_SHIFT | QL_BACKSLASH) }, // ^ 	NOK
	{ MOD_SHIFT, 0x5e, (SWAP_CNTRL | QL_Y) }, // °	OK
	{ MOD_WILD, 0x2B, QL_RBRACKET }, // + OK */
	{ MOD_WILD, 0xDF, QL_MINUS }, // ß OK */
	{ MOD_NONE, SDLK_KP_DIVIDE, (SWAP_SHIFT | QL_7) },
	{ MOD_NONE, SDLK_KP_MINUS, QL_SLASH },
	{ MOD_NONE, SDLK_KP_PLUS, QL_RBRACKET },
	{ MOD_NONE, SDLK_KP_MULTIPLY, (SWAP_SHIFT | QL_RBRACKET) },

	// The following are Windows-specific (Alt-GR-based)
	{ MOD_ALT, SDLK_LESS, (SWAP_ALT | SWAP_CNTRL | QL_8) }, // |	OK
	{ MOD_ALT, SDLK_8, (SWAP_ALT | SWAP_CNTRL | QL_9) }, // [	OK
	{ MOD_ALT, SDLK_9, (SWAP_ALT | SWAP_CNTRL | QL_0) }, // ]	OK
	{ MOD_ALT, SDLK_7, (SWAP_ALT | SWAP_CNTRL | QL_MINUS) }, // {	OK
	{ MOD_ALT, SDLK_0, (SWAP_ALT | SWAP_CNTRL | QL_EQUAL) }, // }	OK
	{ MOD_ALT, SDLK_PLUS, (SWAP_CNTRL | QL_COMMA) }, // ~	OK
	{ MOD_ALT, SDLK_2, (SWAP_CNTRL | QL_BACKSLASH) }, // @	OK

	{ 0x0, 0x0, 0x0 }
};

// This is the MacOS keymap. Mostly identical with the Windows one
static struct SDLQLMap_f sdlqlmap_DE_MacOS[] = {
	// These should be valid for all platforms
	{ MOD_WILD, SDLK_z, QL_Y }, // Y	OK
	{ MOD_WILD, SDLK_y, QL_Z }, // Z	OK
	{ MOD_WILD, SDLK_MINUS, QL_SS }, // ß?	OK
	{ MOD_WILD, 0xE4, QL_QUOTE }, // Ää 	OK
	{ MOD_WILD, 0xF6, QL_SEMICOLON }, // Öö	OK
	{ MOD_WILD, 0xFC, QL_LBRACKET }, // Üü 	OK
	{ MOD_WILD, 0x3c, QL_BACKSLASH }, // <>	OK
	{ MOD_WILD, 0x23, QL_EQUAL }, // #' 	OK
	{ MOD_SHIFT, 0xb4, (SWAP_CNTRL | QL_SLASH) }, // ` 	OK
	{ MOD_NONE, 0xb4, (SWAP_SHIFT | QL_EQUAL) }, // ' on acc key OK
	{ MOD_NONE, 0x5e, (SWAP_SHIFT | QL_BACKSLASH) }, // ^ 	NOK
	{ MOD_SHIFT, 0x5e, (SWAP_CNTRL | QL_Y) }, // °	OK
	{ MOD_WILD, 0x2B, QL_RBRACKET }, // + OK */
	{ MOD_WILD, 0xDF, QL_MINUS }, // ß OK */
	{ MOD_NONE, SDLK_KP_DIVIDE, (SWAP_SHIFT | QL_7) },
	{ MOD_NONE, SDLK_KP_MINUS, QL_SLASH },
	{ MOD_NONE, SDLK_KP_PLUS, QL_RBRACKET },
	{ MOD_NONE, SDLK_KP_MULTIPLY, (SWAP_SHIFT | QL_RBRACKET) },

	// The following are MacOS-specific ("Option"-based)
	{ MOD_ALT, SDLK_7, (SWAP_ALT | SWAP_CNTRL | QL_8) }, // |	OK
	{ MOD_ALT, SDLK_5, (SWAP_ALT | SWAP_CNTRL | QL_9) }, // [	OK
	{ MOD_ALT, SDLK_6, (SWAP_ALT | SWAP_CNTRL | QL_0) }, // ]	OK
	{ MOD_ALT, SDLK_8, (SWAP_ALT | SWAP_CNTRL | QL_MINUS) }, // {	OK
	{ MOD_ALT, SDLK_9, (SWAP_ALT | SWAP_CNTRL | QL_EQUAL) }, // }	OK
	{ MOD_ALT, SDLK_n,
	  (SWAP_ALT | SWAP_CNTRL | QL_BACKSLASH) }, // ~	OK
	{ MOD_ALT, SDLK_l, (SWAP_ALT | SWAP_CNTRL | QL_COMMA) }, // @	NOK

	{ 0x0, 0x0, 0x0 }
};

static struct SDLQLMap_f sdlqlmap_GB_ch[] = {
	{ MOD_NONE, 167, (SWAP_SHIFT | SWAP_CNTRL | QL_V) }, // §
	{ MOD_SHIFT, 167, (SWAP_CNTRL | QL_Z) }, // °
	{ MOD_SHIFT, SDLK_1, QL_EQUAL }, // +
	{ MOD_CTRL, SDLK_1, (SWAP_SHIFT | SWAP_CNTRL | QL_BACKSLASH) }, // |
	{ MOD_SHIFT, SDLK_2, QL_QUOTE }, // "
	{ MOD_CTRL, SDLK_2, (SWAP_SHIFT | SWAP_CNTRL | QL_2) }, // @
	{ MOD_SHIFT, SDLK_3, QLSH_8 }, // *
	{ MOD_CTRL, SDLK_3, (SWAP_SHIFT | SWAP_CNTRL | QL_3) }, // #
	{ MOD_SHIFT, SDLK_4, (SWAP_CNTRL | QLSH_9) }, // ç
	{ MOD_SHIFT, SDLK_6, QL_7 }, // &
	{ MOD_SHIFT, SDLK_7, (SWAP_SHIFT | QL_SLASH) }, // slash
	{ MOD_CTRL, SDLK_7, (SWAP_SHIFT | SWAP_CNTRL | QL_BACKSLASH) }, // |
	{ MOD_SHIFT, SDLK_8, QL_9 }, // (
	{ MOD_SHIFT, SDLK_9, QL_0 }, // )
	{ MOD_SHIFT, SDLK_0, (SWAP_SHIFT | QL_EQUAL) }, // =
	{ MOD_NONE, 39, QL_QUOTE }, // '
	{ MOD_SHIFT, 39, QLSH_SLASH }, // ?
	{ MOD_NONE, 94, (SWAP_SHIFT | QL_6) }, // ^
	{ MOD_SHIFT, 94, (SWAP_CNTRL | QLSH_SLASH) }, // `
	{ MOD_WILD, 94, (SWAP_SHIFT | SWAP_CNTRL | QL_SHIFT | QL_POUND) }, // ~
	{ MOD_NONE, 252, (SWAP_CNTRL | QL_QUOTE) }, // ü
	{ MOD_SHIFT, 252, (SWAP_CNTRL | QL_SHIFT | QL_G) }, // Ü
	{ MOD_CTRL, 252, (QL_CTRL | QL_LBRACKET) }, // [
	{ MOD_NONE, 168, (SWAP_SHIFT | QL_1) }, // !
	{ MOD_SHIFT, 168, QLSH_QUOTE }, // ¨
	{ MOD_CTRL, 168, (QL_CTRL | QL_RBRACKET) }, // ]
	{ MOD_NONE, 246, (SWAP_CNTRL | SWAP_SHIFT | QL_4) }, // ö
	{ MOD_SHIFT, 246, (SWAP_CNTRL | QL_SHIFT | QL_D) }, // Ö
	{ MOD_NONE, 228, (SWAP_CNTRL | QL_ESCAPE) }, // ä
	{ MOD_SHIFT, 228, (SWAP_CNTRL | QL_SHIFT) | QL_2 }, // Ä
	{ MOD_CTRL, 228, (SWAP_SHIFT | QL_CTRL | QL_LBRACKET) }, // {
	{ MOD_NONE, 36, (SWAP_SHIFT | QL_4) }, // $
	{ MOD_SHIFT, 36, (SWAP_SHIFT | QL_POUND) }, // £
	{ MOD_CTRL, 36, (SWAP_SHIFT | QL_CTRL | QL_RBRACKET) }, // }
	{ MOD_NONE, 60, (SWAP_SHIFT | QL_PERIOD) }, // <
	{ MOD_SHIFT, 60, QL_COMMA }, // >
	{ MOD_CTRL, 60, (QL_CTRL | QL_BACKSLASH) }, // bash
	{ MOD_SHIFT, SDLK_PERIOD, QL_SEMICOLON }, // ;
	{ MOD_SHIFT, SDLK_COMMA, (SWAP_SHIFT | QL_SEMICOLON) }, // :
	{ MOD_NONE, SDLK_MINUS, QL_MINUS }, // -
	{ 0x0, 0x0, 0x0 }
};

static struct SDLQLMap_f sdlqlmap_GB[] = {
	{ MOD_NONE, SDLK_BACKQUOTE, (SWAP_SHIFT | QL_3) }, // For UK Mac
	{ MOD_SHIFT, SDLK_3, (SWAP_SHIFT | QL_POUND) },
	{ MOD_SHIFT, SDLK_QUOTE, QL_2 },
	{ MOD_SHIFT, SDLK_2, QL_QUOTE },
	{ MOD_NONE, SDLK_HASH, (SWAP_SHIFT | QL_3) },
	{ MOD_SHIFT, SDLK_HASH, QL_POUND },
	{ MOD_NONE, SDLK_KP_PLUS, (SWAP_SHIFT | QL_EQUAL) },
	{ MOD_NONE, SDLK_KP_MULTIPLY, (SWAP_SHIFT | QL_8) },
	{ 0x0, 0x0, 0x0 }
};

static struct SDLQLMap_f sdlqlmap_ES[] = {
	{ MOD_SHIFT, SDLK_1, QLSH_PERIOD }, // !
	{ MOD_SHIFT, SDLK_2, (QL_LBRACKET) }, // "
	{ MOD_SHIFT, SDLK_3, (SWAP_SHIFT | QL_PERIOD) }, // .
	{ MOD_SHIFT, SDLK_6, QL_7 }, // &
	{ MOD_SHIFT, SDLK_7, QL_6 }, // /
	{ MOD_SHIFT, SDLK_8, QL_9 }, // (
	{ MOD_SHIFT, SDLK_9, QL_0 }, // )
	{ MOD_SHIFT, SDLK_0, (SWAP_SHIFT | QL_EQUAL) }, // =
	{ MOD_SHIFT, SDLK_PERIOD, QL_QUOTE }, // :
	{ MOD_SHIFT, SDLK_COMMA, (SWAP_SHIFT | QL_QUOTE) }, // ;
	{ MOD_NONE, 161, (SWAP_SHIFT | QL_1) }, // ¡
	{ MOD_SHIFT, 161, QLSH_2 }, // ¿
	{ MOD_NONE, 186, (SWAP_SHIFT | SWAP_CNTRL | QL_Z) }, // º
	{ MOD_SHIFT, 186, (SWAP_CNTRL | QL_Z) }, // º as no ª
	{ MOD_NONE, SDLK_QUOTE, (SWAP_CNTRL | QL_LBRACKET) }, // '
	{ MOD_SHIFT, SDLK_QUOTE, QLSH_COMMA }, // ?
	{ MOD_NONE, SDLK_PLUS, (SWAP_SHIFT | QL_EQUAL) }, // +
	{ MOD_SHIFT, SDLK_PLUS, QL_8 }, // *
	{ MOD_NONE, SDL_DEADKEY_2, QL_LBRACKET }, // ´
	{ MOD_NONE, SDL_DEADKEY_1, QL_RBRACKET }, // `
	{ MOD_NONE, 231, (SWAP_SHIFT | QL_POUND) }, // ç
	{ MOD_SHIFT, 231, (SWAP_CNTRL | QL_H) }, // Ç
	{ MOD_WILD, 241, QL_SEMICOLON }, // ñ Ñ û
	{ MOD_WILD, SDLK_LESS, QL_SLASH }, // < >
	{ MOD_CTRL, SDLK_PLUS, (SWAP_SHIFT | QL_RBRACKET) }, // down arrow
	{ MOD_CSFT, SDLK_PLUS, QL_LBRACKET }, // Up arrow
	{ MOD_CTRL, 231, QL_QUOTE }, // right arrow
	{ MOD_CSFT, 231, QL_QUOTE }, // left arrow
	{ MOD_GRF, SDLK_1, (SWAP_CNTRL | QL_0) }, // |
	{ MOD_GRF, SDLK_2, (SWAP_CNTRL | QL_8) }, // @
	{ MOD_GRF, SDLK_3, (SWAP_SHIFT | QL_3) }, // #
	{ MOD_GRF, SDL_DEADKEY_1, QL_POUND }, // [
	{ MOD_GRF, SDLK_PLUS, QL_BACKSLASH }, // ]
	{ MOD_GRF, 231, (SWAP_CNTRL | QL_POUND) }, // }
	{ MOD_GRF, SDL_DEADKEY_2, (SWAP_CNTRL | QL_EQUAL) }, // {
	{ MOD_GRF, 186, (SWAP_CNTRL | QL_9) }, // backslash
	{ MOD_GRF, SDLK_z, (SWAP_CNTRL | SWAP_SHIFT | QL_X) }, // «
	{ MOD_GRF, SDLK_x, (SWAP_CNTRL | SWAP_SHIFT | QL_Y) }, // »
	{ MOD_NONE, SDLK_KP_DIVIDE, (SWAP_SHIFT | QL_6) },
	{ MOD_NONE, SDLK_KP_PLUS, (SWAP_SHIFT | QL_EQUAL) },
	{ MOD_NONE, SDLK_KP_MULTIPLY, (SWAP_SHIFT | QL_8) },
	{ 0x0, 0x0, 0x0 }
};

static struct SDLQLMap_f sdlqlmap_IT[] = {
	{ MOD_SHIFT, SDLK_0, (SWAP_SHIFT | QL_EQUAL) },
	{ MOD_SHIFT, SDLK_9, (QLSH_0) },
	{ MOD_SHIFT, SDLK_8, (QLSH_9) },
	{ MOD_SHIFT, SDLK_7, (SWAP_SHIFT | QL_SLASH) },
	{ MOD_SHIFT, SDLK_6, (QLSH_7) },
	{ MOD_SHIFT, SDLK_3, (SWAP_SHIFT | QL_POUND) },
	{ MOD_SHIFT, SDLK_2, QL_QUOTE },
	{ MOD_SHIFT, SDLK_QUOTE, QL_SLASH },
	{ MOD_SHIFT, 0xec, (QLSH_6) },
	{ MOD_GRF, 0x2b, QL_RBRACKET }, // ]
	{ MOD_GRF, 0xe8, QL_LBRACKET }, // [
	{ MOD_SHIFT | MOD_GRF, 0x2b, (QLSH_RBRACKET) }, // }
	{ MOD_NONE, 0x2b, (SWAP_SHIFT | QL_EQUAL) }, // +
	{ MOD_SHIFT, 0x2b, (QL_8) }, // *
	{ MOD_SHIFT | MOD_GRF, 0xe8, (QLSH_LBRACKET) }, // {
	{ MOD_NONE, 0xec, (SWAP_CNTRL | QL_CTRL | QL_4) }, // ì
	{ MOD_NONE, 0x00e0, (SWAP_CNTRL | QL_MINUS) }, // à
	{ MOD_NONE, 0x00f2, (SWAP_CNTRL | QL_7) }, // ò
	{ MOD_GRF, 0x00f2, (SWAP_SHIFT | QL_2) }, // @
	{ MOD_SHIFT, 0x00e0, (SWAP_CNTRL | QL_Z) }, // °
	{ MOD_GRF, 0x00e0, (SWAP_SHIFT | QL_3) }, // #
	{ MOD_NONE, 0xe8, (SWAP_CNTRL | QL_0) }, // è
	{ MOD_SHIFT, 0xe8, (SWAP_CNTRL | QL_3) }, // é
	{ MOD_SHIFT, SDLK_PERIOD, QL_SEMICOLON }, // :
	{ MOD_SHIFT, SDLK_COMMA, SWAP_SHIFT | QL_SEMICOLON }, // ;
	{ MOD_NONE, 0x3c, SWAP_SHIFT | QL_COMMA }, // <
	{ MOD_SHIFT, 0x3c, QL_PERIOD }, // >
	{ MOD_SHIFT, 249, (SWAP_CNTRL | QL_V) }, // §
	{ MOD_NONE, 249,
	  (SWAP_CNTRL |
	   QL_9) }, // wrong accented 'u' - couldn't find how to reproduce it from the international QL keymap
	{ 0x0, 0x0, 0x0 }
};

// For the Portuguese ROM, which has its own dead keys: ' is acute, £ is grave,
// shift £ is tilde and shift 6 is circumflex, followed by the letter or SPACE.
// Host keysyms are those of the macOS and Windows Portuguese layouts.
#define SDL_DEADKEY_TILDE 126

static struct SDLQLMap_f sdlqlmap_PT[] = {
	{ MOD_SHIFT, SDLK_2, QL_QUOTE }, // "
	{ MOD_SHIFT, SDLK_6, QL_7 }, // &
	{ MOD_SHIFT, SDLK_7, (SWAP_SHIFT | QL_SLASH) }, // /
	{ MOD_SHIFT, SDLK_8, QL_9 }, // (
	{ MOD_SHIFT, SDLK_9, QL_0 }, // )
	{ MOD_SHIFT, SDLK_0, (SWAP_SHIFT | QL_EQUAL) }, // =
	{ MOD_NONE, SDLK_QUOTE, QL_QUOTE }, // ' (dead acute, then SPACE)
	{ MOD_SHIFT, SDLK_QUOTE, QL_SLASH }, // ?
	{ MOD_NONE, SDLK_PLUS, (SWAP_SHIFT | QL_EQUAL) }, // +
	{ MOD_SHIFT, SDLK_PLUS, QL_8 }, // *
	{ MOD_NONE, SDL_DEADKEY_2, QL_QUOTE }, // dead acute
	{ MOD_SHIFT, SDL_DEADKEY_2, (SWAP_SHIFT | QL_POUND) }, // dead grave
	{ MOD_NONE, SDL_DEADKEY_TILDE, (SWAP_SHIFT | QL_POUND) }, // dead tilde
	{ MOD_SHIFT, SDL_DEADKEY_TILDE, QL_6 }, // dead circumflex
	{ MOD_NONE, 231, (SWAP_SHIFT | SWAP_CNTRL | QL_9) }, // ç
	{ MOD_SHIFT, 231, (SWAP_CNTRL | QL_H) }, // Ç
	{ MOD_NONE, 186, (SWAP_SHIFT | SWAP_CNTRL | QL_Z) }, // º
	{ MOD_SHIFT, 186, (SWAP_CNTRL | QL_Z) }, // º as no ª
	{ MOD_NONE, 171, (SWAP_SHIFT | SWAP_CNTRL | QL_X) }, // « (Windows)
	{ MOD_SHIFT, 171, (SWAP_CNTRL | QL_Y) }, // » (Windows)
	{ MOD_NONE, 167, (SWAP_SHIFT | SWAP_CNTRL | QL_V) }, // § (macOS)
	{ MOD_NONE, SDLK_LESS, (SWAP_SHIFT | QL_COMMA) }, // <
	{ MOD_SHIFT, SDLK_LESS, QL_PERIOD }, // >
	{ MOD_SHIFT, SDLK_COMMA, (SWAP_SHIFT | QL_SEMICOLON) }, // ;
	{ MOD_SHIFT, SDLK_PERIOD, QL_SEMICOLON }, // :
	{ MOD_NONE, SDLK_KP_PLUS, (SWAP_SHIFT | QL_EQUAL) },
	{ MOD_NONE, SDLK_KP_MULTIPLY, (SWAP_SHIFT | QL_8) },
#if defined(__APPLE__) && defined(__MACH__)
	// macOS ("Option"-based)
	{ MOD_ALT, SDLK_2, (SWAP_ALT | SWAP_SHIFT | QL_2) }, // @
	{ MOD_ALT, SDLK_8, (SWAP_ALT | QL_LBRACKET) }, // [
	{ MOD_ALT, SDLK_9, (SWAP_ALT | QL_RBRACKET) }, // ]
	{ MOD_ALT | MOD_SHIFT, SDLK_8, (SWAP_ALT | QL_LBRACKET) }, // {
	{ MOD_ALT | MOD_SHIFT, SDLK_9, (SWAP_ALT | QL_RBRACKET) }, // }
	{ MOD_ALT, SDLK_QUOTE, (SWAP_ALT | SWAP_SHIFT | SWAP_CNTRL | QL_V) }, // §
	{ MOD_ALT, SDLK_x, (SWAP_ALT | SWAP_SHIFT | SWAP_CNTRL | QL_X) }, // «
	{ MOD_ALT | MOD_SHIFT, SDLK_x, (SWAP_ALT | SWAP_CNTRL | QL_Y) }, // »
#else
	// Windows and Linux (Alt-GR-based)
	{ MOD_GRF, SDLK_2, (SWAP_SHIFT | QL_2) }, // @
	{ MOD_GRF, SDLK_4, (SWAP_SHIFT | SWAP_CNTRL | QL_V) }, // §
	{ MOD_GRF, SDLK_7, (SWAP_SHIFT | QL_LBRACKET) }, // {
	{ MOD_GRF, SDLK_8, QL_LBRACKET }, // [
	{ MOD_GRF, SDLK_9, QL_RBRACKET }, // ]
	{ MOD_GRF, SDLK_0, (SWAP_SHIFT | QL_RBRACKET) }, // }
#endif
	{ 0x0, 0x0, 0x0 }
};

static struct SDLQLMap sdlqlmap_default[] = { { SDLK_LEFT, QL_LEFT },
					      { SDLK_UP, QL_UP },
					      { SDLK_RIGHT, QL_RIGHT },
					      { SDLK_DOWN, QL_DOWN },

					      { SDLK_F1, QL_F1 },
					      { SDLK_F2, QL_F2 },
					      { SDLK_F3, QL_F3 },
					      { SDLK_F4, QL_F4 },
					      { SDLK_F5, QL_F5 },

					      { SDLK_RETURN, QL_ENTER },
					      { SDLK_SPACE, QL_SPACE },
					      { SDLK_TAB, QL_TAB },
					      { SDLK_ESCAPE, QL_ESCAPE },
					      { SDLK_CAPSLOCK, QL_CAPSLOCK },
					      { SDLK_RIGHTBRACKET,
						QL_RBRACKET },
					      { SDLK_LEFTBRACKET, QL_LBRACKET },
					      { SDLK_PERIOD, QL_PERIOD },
					      { SDLK_BACKQUOTE, QL_POUND },
					      { SDLK_QUOTE, QL_QUOTE },
					      { SDLK_BACKSLASH, QL_BACKSLASH },
					      { SDLK_EQUALS, QL_EQUAL },
					      { SDLK_SEMICOLON, QL_SEMICOLON },
					      { SDLK_MINUS, QL_MINUS },
					      { SDLK_SLASH, QL_SLASH },
					      { SDLK_COMMA, QL_COMMA },

					      { SDLK_0, QL_0 },
					      { SDLK_1, QL_1 },
					      { SDLK_2, QL_2 },
					      { SDLK_3, QL_3 },
					      { SDLK_4, QL_4 },
					      { SDLK_5, QL_5 },
					      { SDLK_6, QL_6 },
					      { SDLK_7, QL_7 },
					      { SDLK_8, QL_8 },
					      { SDLK_9, QL_9 },

					      { SDLK_a, QL_A },
					      { SDLK_b, QL_B },
					      { SDLK_c, QL_C },
					      { SDLK_d, QL_D },
					      { SDLK_e, QL_E },
					      { SDLK_f, QL_F },
					      { SDLK_g, QL_G },
					      { SDLK_h, QL_H },
					      { SDLK_i, QL_I },
					      { SDLK_j, QL_J },
					      { SDLK_k, QL_K },
					      { SDLK_l, QL_L },
					      { SDLK_m, QL_M },
					      { SDLK_n, QL_N },
					      { SDLK_o, QL_O },
					      { SDLK_p, QL_P },
					      { SDLK_q, QL_Q },
					      { SDLK_r, QL_R },
					      { SDLK_s, QL_S },
					      { SDLK_t, QL_T },
					      { SDLK_u, QL_U },
					      { SDLK_v, QL_V },
					      { SDLK_w, QL_W },
					      { SDLK_y, QL_Y },
					      { SDLK_x, QL_X },
					      { SDLK_z, QL_Z },
					      /* Map keypad */
					      { SDLK_KP_DIVIDE, QL_SLASH },
					      { SDLK_KP_MINUS, QL_MINUS },
					      { SDLK_KP_ENTER, QL_ENTER },
					      { SDLK_KP_1, QL_1 },
					      { SDLK_KP_2, QL_2 },
					      { SDLK_KP_3, QL_3 },
					      { SDLK_KP_4, QL_4 },
					      { SDLK_KP_5, QL_5 },
					      { SDLK_KP_6, QL_6 },
					      { SDLK_KP_7, QL_7 },
					      { SDLK_KP_8, QL_8 },
					      { SDLK_KP_9, QL_9 },
					      { SDLK_KP_0, QL_0 },
					      { SDLK_KP_PERIOD, QL_PERIOD },
					      { 0x0, 0x0 } };

static bool QLSDProcessKey(SDL_Keysym *keysym, int pressed)
{
	int i = 0;
	//printf("Key %8x Scan %8x P: %i SH: %d ALT: %d CTRL: %d GRF: %d\n",
	//	keysym->sym, keysym->scancode, pressed,
	// 	sdl_shiftstate, sdl_altstate, sdl_controlstate,
	//	sdl_grfstate); fflush(stdout);

	/* Handle key pad entries that require shift - with the US keyboard */
	if ((keysym->sym == SDLK_KP_MULTIPLY) && !sdlqlmap) {
		if (pressed)
		queueKey(1 << 2, QL_8, 0);
		SDLQLKeyEvent(1 << 2, QL_8, pressed, 0);
		return true;
	}
	if ((keysym->sym == SDLK_KP_PLUS) && !sdlqlmap) {
		if (pressed)
		queueKey(1 << 2, QL_EQUAL, 0);
		SDLQLKeyEvent(1 << 2, QL_EQUAL, pressed, 0);
		return true;
	}

	/* Convert keypad entries that depend on num lock not being set */
	if (((SDL_GetModState() & KMOD_NUM) != (KMOD_NUM)) && pressed) {
		switch (keysym->sym) {
		case SDLK_KP_1:
			keysym->sym = SDLK_END;
			break;
		case SDLK_KP_2:
			keysym->sym = SDLK_DOWN;
			break;
		case SDLK_KP_3:
			keysym->sym = SDLK_PAGEDOWN;
			break;
		case SDLK_KP_4:
			keysym->sym = SDLK_LEFT;
			break;
		case SDLK_KP_5:
			return false;
		case SDLK_KP_6:
			keysym->sym = SDLK_RIGHT;
			break;
		case SDLK_KP_7:
			keysym->sym = SDLK_HOME;
			break;
		case SDLK_KP_8:
			keysym->sym = SDLK_UP;
			break;
		case SDLK_KP_9:
			keysym->sym = SDLK_PAGEUP;
			break;
		case SDLK_KP_0:
			keysym->sym = SDLK_INSERT;
			break;
		case SDLK_KP_PERIOD:
			keysym->sym = SDLK_DELETE;
			break;
		}
	}

	/* Handle extended cursor keys */
	/* backspace maps to control left */
	if (keysym->sym == SDLK_BACKSPACE) {
		if (pressed)
		queueKey(1 << 1, 49, 0);
		SDLQLKeyEvent(1 << 1, 49, pressed, 0);
		return true;
	}
	/* Delete maps to control right */
	if (keysym->sym == SDLK_DELETE) {
		if (pressed)
		queueKey(1 << 1, 52, 0);
		SDLQLKeyEvent(1 << 1, 52, pressed, 0);
		return true;
	}
	/* Home maps to alt left */
	if (keysym->sym == SDLK_HOME) {
		if (pressed)
		queueKey(1 << 0, 49, 0);
		SDLQLKeyEvent(1 << 0, 49, pressed, 0);
		return true;
	}
	/* End maps to alt right */
	if (keysym->sym == SDLK_END) {
		if (pressed)
		queueKey(1 << 0, 52, 0);
		SDLQLKeyEvent(1 << 0, 52, pressed, 0);
		return true;
	}
	/* Insert maps to shift F4 */
	if (keysym->sym == SDLK_INSERT) {
		if (pressed)
		queueKey(1 << 2, 56, 0);
		SDLQLKeyEvent(1 << 2, 56, pressed, 0);
		return true;
	}
	/* Page Up maps to shift down */
	if (keysym->sym == SDLK_PAGEUP) {
		if (pressed)
		queueKey(1 << 2, 50, 0);
		SDLQLKeyEvent(1 << 2, 50, pressed, 0);
		return true;
	}
	/* Page Down maps to shift down */
	if (keysym->sym == SDLK_PAGEDOWN) {
		if (pressed)
		queueKey(1 << 2, 55, 0);
		SDLQLKeyEvent(1 << 2, 55, pressed, 0);
		return true;
	}

	switch (keysym->sym) {
	case SDLK_LSHIFT:
	case SDLK_RSHIFT:
		sdl_shiftstate = pressed;
		SDLQLModsChanged();
		return true;
	case SDLK_LCTRL:
	case SDLK_RCTRL:
		sdl_controlstate = pressed;
		SDLQLModsChanged();
		return true;
	case SDLK_RALT:
		if (usegrfstate) {
			sdl_grfstate = pressed;
			return true;
		}
		// else drop through
	case SDLK_LALT:
		sdl_altstate = pressed;
		SDLQLModsChanged();
		return true;
	case SDLK_F11:
		if (pressed)
			SDLQLFullScreen();
		return true;
	case SDLK_F10:          /* toggle configured speed / unlimited speed */
		if (pressed)
			SDL_AtomicSet(&speed_toggle_request, 1);
		return true;
	case SDLK_F12: {        /* reset the QL (once per press) */
		static int f12_down = 0;

		if (pressed && !f12_down)
			emulatorRequestReset();
		f12_down = pressed;
		return true;
	}
	}

	int modifiers = QLSDLKeyModifiers();
	int alt = modifiers & 1;
	int control = (modifiers >> 1) & 1;
	int shift = (modifiers >> 2) & 1;

#ifndef __WIN32__
	// Convert X11 dead keys
	if (keysym->sym == 0x40000000) {
		keysym->sym = keysym->scancode;
		// Avoid spanish deadkey clash with keycode for 4
		if ((keyboard == KEY_ES) && (keysym->sym == SDLK_4)) {
			keysym->sym = SDL_DEADKEY_2;
		}
		// Portuguese dead keys right of + and right of º
		if (keyboard == KEY_PT) {
			if (keysym->scancode == SDL_SCANCODE_RIGHTBRACKET)
				keysym->sym = SDL_DEADKEY_2;
			else if ((keysym->scancode == SDL_SCANCODE_BACKSLASH) ||
				 (keysym->scancode == SDL_SCANCODE_NONUSHASH))
				keysym->sym = SDL_DEADKEY_TILDE;
		}
	}
#endif

	// Action Spanish deadkeys not processed in MGE ROM
	if ((keyboard == KEY_ES) && (!sdl_grfstate) && (!control)) {
		if (pressed) {
			if (((keysym->sym == SDL_DEADKEY_1) &&
			     shift) ||
			    ((keysym->sym == SDL_DEADKEY_2) &&
			     shift)) {
				dkey.id = keysym->sym;
				dkey.action = (keysym->sym == SDL_DEADKEY_2) ?
						      KEY_ACTION_DIA :
						      KEY_ACTION_CIR;
				dkey.ignore = true;
				return true;
			}
		} else {
			if ((dkey.id == keysym->sym) && dkey.ignore) {
				dkey.id = 0;
				dkey.ignore = false;
				return true;
			}
		}
	}

	// Is a dead key active?
	if (dkey.action != KEY_ACTION_NONE) {
		if (pressed) {
			int replace_mod;

			if ((keysym->sym == SDLK_a) ||
			    (keysym->sym == SDLK_e) ||
			    (keysym->sym == SDLK_i) ||
			    (keysym->sym == SDLK_o) ||
			    (keysym->sym == SDLK_u)) {
				// determine what key combination to send
				if (dkey.action == KEY_ACTION_CIR) {
					switch (keysym->sym) {
					case SDLK_a:
						replace_mod = 0x02;
						dkey.replace_code = QL_PERIOD;
						break;
					case SDLK_e:
						replace_mod = 0x06;
						dkey.replace_code = QL_L;
						break;
					case SDLK_i:
						replace_mod = 0x06;
						dkey.replace_code = QL_P;
						break;
					case SDLK_o:
						replace_mod = 0x06;
						dkey.replace_code =
							QL_SEMICOLON;
						break;
					case SDLK_u:
						replace_mod = 0x02;
						dkey.replace_code =
							QL_SEMICOLON;
						break;
					}
				} else if (dkey.action == KEY_ACTION_DIA) {
					replace_mod = 0x06;
					switch (keysym->sym) {
					case SDLK_a:
						dkey.replace_code =
							shift ?
								QL_SLASH :
								QL_R;
						break;
					case SDLK_e:
						dkey.replace_code = QL_S;
						break;
					case SDLK_i:
						dkey.replace_code = QL_M;
						break;
					case SDLK_o:
						dkey.replace_code =
							shift ? QL_D :
									 QL_4;
						break;
					case SDLK_u:
						if (!shift)
							replace_mod = 0x04;
						dkey.replace_code =
							shift ?
								QL_G :
								QL_BACKSLASH;
						break;
					}
				}

				// Need to detect the release of the translated key
				dkey.id = keysym->sym;
				dkey.ignore = false;
			} else {
				// Need to send base key
				if (dkey.action == KEY_ACTION_CIR) // ^
				{
					dkey.replace_code = QL_RBRACKET;
					replace_mod = 0x04;
				} else if (dkey.action == KEY_ACTION_DIA) // "
				{
					dkey.replace_code = QL_LBRACKET;
					replace_mod = 0x04;
				}
			}

			// Clear the deadkey
			dkey.action = KEY_ACTION_NONE;

			// Press the key
			queueKey(replace_mod, dkey.replace_code, 0);
			SDLQLKeyrowChg(dkey.replace_code, pressed);
			return true;
		}
	}

	// Check for releasing a translated dead key
	if (!pressed && (dkey.id == keysym->sym) && !dkey.ignore) {
		SDLQLKeyrowChg(dkey.replace_code, pressed);
		dkey.replace_code = 0;
		dkey.id = 0;
		return true;
	} else {
		if (sdlqlmap) {
#ifdef __WIN32__
			// Windows always sets the control key when alt Gr is pressed
			int mod = alt |
				  ((control && (!sdl_grfstate)) ? 2 :
									   0) |
				  shift << 2 | sdl_grfstate << 4;
#else
			int mod = alt | (control << 1) |
				  shift << 2 | sdl_grfstate << 4;
#endif
			while (sdlqlmap[i].sdl_kc != 0) {
				if ((keysym->sym == sdlqlmap[i].sdl_kc) &&
				    ((sdlqlmap[i].mod == MOD_WILD) ||
				     (mod == sdlqlmap[i].mod))) {
					int code = sdlqlmap[i].code;

					/* Code requires a change in shift state? */
					if (SWAP_SHIFT & code) {
						code &= ~SWAP_SHIFT;
						mod ^= (0x1 << 2);
					}
					/* Code requires a change in control state? */
					if (SWAP_CNTRL & code) {
						code &= ~SWAP_CNTRL;
						mod ^= (0x1 << 1);
					}
					/* Code requires a change in alt state? */
					if (SWAP_ALT & code) {
						code &= ~SWAP_ALT;
						mod ^= 0x1;
					}
					if (pressed) {
						queueKey(mod, code, 0);
					}
					SDLQLKeyEvent(mod, code, pressed, 1);
					return true; // Only one key can be mapped
				}
				i++;
			}
		}
	}
	// Reset the search
	i = 0;

	// Merge back alt Gr and Alt
	int sdl_altcomstate = (alt | sdl_grfstate) ? 1 : 0;

	while (sdlqlmap_default[i].sdl_kc != 0) {
		if (keysym->sym == sdlqlmap_default[i].sdl_kc) {
			int mod = sdl_altcomstate | control << 1 |
				  shift << 2;

			int code = sdlqlmap_default[i].code;

			if (pressed) {
				queueKey(mod, code, 0);
			}
			SDLQLKeyEvent(mod, code, pressed, 1);
			return true; // Only one key can be mapped
		}
		i++;
	}
	return false;
}

#ifdef SQLUX_MCP_BRIDGE
int QLSDLMCPKey(SDL_Keycode key, unsigned modifiers, int pressed)
{
	SDL_Keysym keysym = { .scancode = SDL_GetScancodeFromKey(key), .sym = key };
	if (pressed) {
		SDL_AtomicSet(&mcp_modifiers, modifiers);
		SDLQLModsChanged();
	}
	bool handled = QLSDProcessKey(&keysym, pressed);
	if (!pressed || !handled) {
		SDL_AtomicSet(&mcp_modifiers, 0);
		SDLQLModsChanged();
	}
	return handled;
}
#endif

static void setKeyboardLayout(void)
{
	const char *kbd_string = emulatorOptionString("kbd");
	usegrfstate = 0;
	keyboard = KEY_US;

	if (!strncasecmp("GB_ch", kbd_string, 5)) {
		sdlqlmap = sdlqlmap_GB_ch;
		keyboard = KEY_GB_CH;
		if (V1)
			printf("Using GB_ch keymap.\n");
	} else if (!strncasecmp("DE", kbd_string, 2)) {
// MacOS receives a specific keymap...
#if defined(__APPLE__) && defined(__MACH__)
		sdlqlmap = sdlqlmap_DE_MacOS;
#else
		sdlqlmap = sdlqlmap_DE;
#endif
		keyboard = KEY_DE;
		if (V1)
			printf("Using DE keymap.\n");
	} else if (!strncasecmp("GB", kbd_string, 2)) {
		sdlqlmap = sdlqlmap_GB;
		keyboard = KEY_GB;
		if (V1)
			printf("Using GB keymap.\n");
	} else if (!strncasecmp("ES", kbd_string, 2)) {
		sdlqlmap = sdlqlmap_ES;
		keyboard = KEY_ES;
		usegrfstate = 1;
		if (V1)
			printf("Using ES keymap.\n");
	} else if (!strncasecmp("IT", kbd_string, 2)) {
		sdlqlmap = sdlqlmap_IT;
		keyboard = KEY_IT;
		usegrfstate = 1;
		if (V1)
			printf("Using IT keymap.\n");
	} else if (!strncasecmp("PT", kbd_string, 2)) {
		sdlqlmap = sdlqlmap_PT;
		keyboard = KEY_PT;
#if !(defined(__APPLE__) && defined(__MACH__))
		usegrfstate = 1;
#endif
		if (V1)
			printf("Using PT keymap.\n");
	} else if (!strncasecmp("US", kbd_string, 2)) {
		if (V1)
			printf("Using US keymap.\n");
		sdlqlmap = NULL;
	} else {
		if (V1)
			printf("Using default keymap. (use KBD=<countrycode> in sqlux.ini to change)\n");
		sdlqlmap = NULL;
	}
}

static void QLSDLProcessMouse(int *qlx, int *qly, int x, int y)
{
	*qlx = 0;
	*qly = 0;
	float x_ratio, y_ratio;

	if (SDL_GetWindowFlags(ql_window) & SDL_WINDOW_ALLOW_HIGHDPI) {
		x *= 2;
		y *= 2;
	}

	if (x < dest_rect.x) {
		*qlx = 0;
	} else if (x > (dest_rect.w + dest_rect.x)) {
		*qlx = qlscreen.xres - 1;
	} else {
		x_ratio = (float)dest_rect.w / (float)qlscreen.xres;

		x -= dest_rect.x;

		*qlx = ((float)x / x_ratio);
	}

	if (y < dest_rect.y) {
		*qly = 0;
	} else if (y > (dest_rect.h + dest_rect.y)) {
		*qly = qlscreen.yres - 1;
	} else {
		y_ratio = (float)dest_rect.h / (float)qlscreen.yres;

		y -= dest_rect.y;

		*qly = ((float)y / y_ratio);
	}
}

static void QLProcessMouse(int x, int y)
{
	int qlx = 0, qly = 0;

	if (shaders_selected)
		QLGPUProcessMouse(&qlx, &qly, x, y);
	else
		QLSDLProcessMouse(&qlx, &qly, x, y);

	QLMovePointer(qlx, qly);
}

static int qimsi_buttons_down;

static void QLQimsiButton(int sdl_button, int press)
{
	int bit;

	switch (sdl_button) {
	case SDL_BUTTON_LEFT:
		bit = 1;
		break;
	case SDL_BUTTON_RIGHT:
		bit = 2;
		break;
	case SDL_BUTTON_MIDDLE:
		bit = 4;
		break;
	default:
		return;
	}
	if (press)
		qimsi_buttons_down |= bit;
	else
		qimsi_buttons_down &= ~bit;
	if (qimsi_mapped)
		qimsi_buttons(qimsi_buttons_down);
	if (qimi_mapped)
		qimi_buttons(qimsi_buttons_down);
	if (ice_mapped)
		ice_buttons(qimsi_buttons_down);
	if (thor_mapped)
		thor_buttons(qimsi_buttons_down);
}

#ifndef SDL_JOYSTICK_DISABLED
static int QLConvertWhichToIndex(Sint32 which)
{
	for (int i = 0; i < 2; ++i) {
		if (joy[i].which == which)
			return i;
	}
	return -1;
}

static void QLProcessJoystickAxis(Sint32 which, Uint8 axis, Sint16 value)
{
	int index = QLConvertWhichToIndex(which);

	if (index > -1) {
		int offset = -1;
		if (axis == joy[index].left_axis)
			offset = 0;
		else if (axis == joy[index].up_axis)
			offset = 2;

		if (offset != -1) {
			if (value < -10000) {
				queueKey(0, joy_char[index][offset], 0);
				SDLQLKeyrowChg(joy_char[index][offset], 1);
				SDLQLKeyrowChg(joy_char[index][offset + 1], 0);
			} else if (value > 10000) {
				queueKey(0, joy_char[index][offset + 1], 0);
				SDLQLKeyrowChg(joy_char[index][offset + 1], 1);
				SDLQLKeyrowChg(joy_char[index][offset], 0);
			} else {
				SDLQLKeyrowChg(joy_char[index][offset], 0);
				SDLQLKeyrowChg(joy_char[index][offset + 1], 0);
			}
		}
	}
}

static void QLProcessJoystickButton(Sint32 which, Sint16 button, Sint16 pressed)
{
	int index = QLConvertWhichToIndex(which);

	if (index > -1) {
		// Allow any button to represent fire
		if (pressed)
			queueKey(0, joy_char[index][4], 0);
		SDLQLKeyrowChg(joy_char[index][4], pressed);
	}
}
#endif

void QLSDLProcessEvents(void)
{
	SDL_Event event;
	int keypressed;
	int w, h;

#if __EMSCRIPTEN__
	if (!SDL_PollEvent(&event)) {
		return;
	}
#else
	while (1) {
#ifdef SQLUX_MCP_BRIDGE
		if (!mcp_bridge_poll())
			return;
#endif
		// Blocking wait: without events the thread sleeps instead of
		// spinning (polling SDL_PollEvent kept a whole core busy). Key
		// events and the refresh request (SDL_USEREVENT) wake it up at
		// once; the timeout is only a safety net.
		if (!SDL_WaitEventTimeout(&event, 10)) {
			continue;
		}
#endif
	switch (event.type) {
	case SDL_KEYDOWN:
		QLSDProcessKey(&event.key.keysym, 1);
		break;
	case SDL_KEYUP:
		QLSDProcessKey(&event.key.keysym, 0);
		break;
#ifndef SDL_JOYSTICK_DISABLED
	case SDL_JOYAXISMOTION:
		QLProcessJoystickAxis(event.jaxis.which, event.jaxis.axis,
				      event.jaxis.value);

		break;
	case SDL_JOYBUTTONDOWN:
		QLProcessJoystickButton(event.jbutton.which,
					event.jbutton.button, 1);
		break;
	case SDL_JOYBUTTONUP:
		QLProcessJoystickButton(event.jbutton.which,
					event.jbutton.button, 0);
		break;
#endif
	case SDL_QUIT:
		return;
		break;
	case SDL_MOUSEMOTION:
		if (qimsi_mapped)
			qimsi_move(event.motion.xrel, event.motion.yrel);
		else if (qimi_mapped)
			qimi_move(event.motion.xrel, event.motion.yrel);
		else if (ice_mapped)
			ice_move(event.motion.xrel, event.motion.yrel);
		else if (thor_mapped)
			thor_move(event.motion.xrel, event.motion.yrel);
		else
			QLProcessMouse(event.motion.x, event.motion.y);
		//inside=1;
		break;
	case SDL_MOUSEBUTTONDOWN:
		if (qimsi_mapped || qimi_mapped || ice_mapped ||
		    thor_mapped)
			QLQimsiButton(event.button.button, 1);
		else
			QLButton(event.button.button, 1);
		break;
	case SDL_MOUSEBUTTONUP:
		if (qimsi_mapped || qimi_mapped || ice_mapped ||
		    thor_mapped)
			QLQimsiButton(event.button.button, 0);
		else
			QLButton(event.button.button, 0);
		break;
	case SDL_MOUSEWHEEL:
		if (qimsi_mapped)
			qimsi_scroll(-event.wheel.y);
		break;
	case SDL_WINDOWEVENT:
		if (event.window.windowID == ql_windowid) {
			switch (event.window.event) {
			case SDL_WINDOWEVENT_ENTER:
				SDL_ShowCursor(SDL_DISABLE);
				break;
			case SDL_WINDOWEVENT_LEAVE:
				SDL_ShowCursor(SDL_ENABLE);
				break;
			case SDL_WINDOWEVENT_RESIZED:
				if (shaders_selected)
					QLGPUSetSize(event.window.data1,
						     event.window.data2);
				QLSDLUpdateScreen();
				break;
			case SDL_WINDOWEVENT_SIZE_CHANGED:
				break;
			case SDL_WINDOWEVENT_EXPOSED:
				QLSDLUpdateScreen();
				break;
			}
		}
		break;
	case SDL_USEREVENT:
		switch (event.user.code) {
		case USER_CODE_SCREENREFRESH:
			QLSDLUpdateScreen();
			break;
		case USER_CODE_EMUEXIT:
			return;
		}
		break;
	default:
		break;
	}
#if !__EMSCRIPTEN__
}
#endif
}

void QLSDLExit(void)
{
	closeSound();

#ifndef SDL_JOYSTICK_DISABLED
	for (int i = 0; i < 2; ++i) {
		if (joy[i].sdl_id)
			SDL_JoystickClose(joy[i].sdl_id);
	}
#endif


	active_metronome = 0; // <-- Detiene el bucle del hilo suavemente
	if (shaders_selected) {
		QLGPUClean();
	}
}