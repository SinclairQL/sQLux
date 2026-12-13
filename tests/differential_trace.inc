/* Included by SDL3screen.c only in isolated differential-test builds. */
#include <limits.h>

static uint64_t sqlux_diff_present_count;

void sqlux_diff_trace_frame(uint64_t now, uint64_t frame_len)
{
	static FILE *trace;
	static uint64_t observed;
	static uint64_t captured;
	static unsigned stable_frames;
	static unsigned target;
	static unsigned startup_limit = 5000;
	static unsigned warmup_frames;
	static bool options_loaded;
	static bool started;
	static bool require_flash = true;
	static uint32_t *pixels;
	static uint64_t previous_raw_hash;
	const char *path = getenv("SQLUX_DIFF_TRACE");
	int front = snap_front;
	unsigned mode8_lines = 0;
	unsigned flashbits = 0;
	uint64_t raw_hash = UINT64_C(14695981039346656037);
	uint64_t pixel_hash = UINT64_C(14695981039346656037);
	size_t pixel_count;

	if (!path || front < 0)
		return;
	if (!options_loaded) {
		const char *value = getenv("SQLUX_DIFF_FRAMES");
		char *end = NULL;
		unsigned long parsed = value ? strtoul(value, &end, 10) : 1000;
		if (!value || !*value || !end || *end || parsed == 0 ||
		    parsed > UINT_MAX) {
			fprintf(stderr, "SQLUX_DIFF_TRACE invalid SQLUX_DIFF_FRAMES\n");
			exit(2);
		}
		target = (unsigned)parsed;
		value = getenv("SQLUX_DIFF_STARTUP_FRAMES");
		if (value && *value) {
			parsed = strtoul(value, &end, 10);
			if (!end || *end || parsed == 0 || parsed > UINT_MAX) {
				fprintf(stderr,
					"SQLUX_DIFF_TRACE invalid SQLUX_DIFF_STARTUP_FRAMES\n");
				exit(2);
			}
			startup_limit = (unsigned)parsed;
		}
		value = getenv("SQLUX_DIFF_WARMUP_FRAMES");
		if (value && *value) {
			parsed = strtoul(value, &end, 10);
			if (!end || *end || parsed > UINT_MAX) {
				fprintf(stderr,
					"SQLUX_DIFF_TRACE invalid SQLUX_DIFF_WARMUP_FRAMES\n");
				exit(2);
			}
			warmup_frames = (unsigned)parsed;
		}
		value = getenv("SQLUX_DIFF_REQUIRE_FLASH");
		if (value && !strcmp(value, "0"))
			require_flash = false;
		options_loaded = true;
	}
	if (!trace) {
		trace = fopen(path, "w");
		if (!trace) {
			fprintf(stderr, "SQLUX_DIFF_TRACE cannot open %s\n", path);
			exit(3);
		}
		fputs("capture,frame,snapshot,now,frame_len,flash_phase,mode8_lines,"
		      "flashbits,raw_fnv64,pixel_fnv64\n", trace);
	}

	observed++;
	for (int line = 0; line < snap_lines; line++) {
		const uint8_t *row = snap_buf[front] + (size_t)line * qlscreen.linel;
		uint8_t mode = snap_mode[front][line];
		uint8_t blank = snap_blank[front][line];
		raw_hash = (raw_hash ^ mode) * UINT64_C(1099511628211);
		raw_hash = (raw_hash ^ blank) * UINT64_C(1099511628211);
		if (mode != 8)
			continue;
		mode8_lines++;
		if (blank)
			continue;
		for (int offset = 0; offset < qlscreen.linel; offset += 2) {
			uint8_t bits = row[offset] & 0x55;
			for (; bits; bits &= (uint8_t)(bits - 1))
				flashbits++;
		}
	}
	for (size_t i = 0; i < snap_buf_len; i++)
		raw_hash = (raw_hash ^ snap_buf[front][i]) *
			UINT64_C(1099511628211);

	if (!started) {
		if (require_flash) {
			if (mode8_lines != (unsigned)qlscreen.yres || !flashbits) {
				if (observed >= startup_limit) {
					fprintf(stderr,
						"SQLUX_DIFF_TRACE no active Mode 8 screen after "
						"%" PRIu64 " frames (lines=%u flashbits=%u)\n",
						observed, mode8_lines, flashbits);
					exit(4);
				}
				return;
			}
			if (raw_hash == previous_raw_hash)
				stable_frames++;
			else {
				previous_raw_hash = raw_hash;
				stable_frames = 1;
			}
			if (stable_frames < 8) {
				if (observed >= startup_limit) {
					fprintf(stderr,
						"SQLUX_DIFF_TRACE screen did not stabilize after "
						"%" PRIu64 " frames\n", observed);
					exit(4);
				}
				return;
			}
		} else if (observed <= warmup_frames) {
			return;
		}
		started = true;
	}

	pixel_count = (size_t)qlscreen.xres * qlscreen.yres;
	if (!pixels) {
		pixels = calloc(pixel_count, sizeof(*pixels));
		if (!pixels) {
			fprintf(stderr, "SQLUX_DIFF_TRACE pixel allocation failed\n");
			exit(5);
		}
	}
	#ifdef SQLUX_MCP_BRIDGE
	emulatorUpdatePixelBufferQL(pixels, snap_buf[front],
				    snap_buf[front] + snap_buf_len,
				    snap_mode[front], snap_blank[front], SDLcolors,
				    snap_flash[front]);
	#else
	emulatorUpdatePixelBufferQL(pixels, snap_buf[front],
				    snap_buf[front] + snap_buf_len,
				    snap_mode[front], snap_blank[front],
				    snap_flash[front]);
	#endif
	for (size_t i = 0; i < pixel_count * sizeof(*pixels); i++)
		pixel_hash = (pixel_hash ^ ((const uint8_t *)pixels)[i]) *
			UINT64_C(1099511628211);

	captured++;
	fprintf(trace,
		"%" PRIu64 ",%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64
		",%u,%u,%u,%016" PRIx64 ",%016" PRIx64 "\n",
		captured, snap_frames, sqlux_diff_present_count, now, frame_len,
		(unsigned)snap_flash[front], mode8_lines, flashbits,
		raw_hash, pixel_hash);
	fflush(trace);
	if (captured == target) {
		fprintf(stderr,
			"SQLUX_DIFF_TRACE_COMPLETE frames=%" PRIu64
			" observed=%" PRIu64 "\n", captured, observed);
		fflush(NULL);
		exit(0);
	}
}

void sqlux_diff_trace_present(void)
{
	/* Called once whenever a completed video snapshot becomes the front buffer. */
	/* The frame trace stores this count to expose sparse presentations. */
	sqlux_diff_present_count++;
}
