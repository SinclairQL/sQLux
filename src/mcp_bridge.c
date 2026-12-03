/* Private connection to the stdio MCP launcher. No listening socket. */
#include "mcp_bridge.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "QL68000.h"
#include "QL_screen.h"

extern uint32_t mem_limit;
extern int display_mode;
extern volatile bool is_display_blank;

enum { KEY = 1, MEMORY, SCREEN_MEMORY, SCREEN_IMAGE };
enum { OK, INVALID, UNAVAILABLE };
enum { IDLE, CAPTURE_REQUESTED, CAPTURE_READY };

static int bridge_fd = -1;
static SDL_AtomicInt capture_state;
static uint8_t request[12 + 64];
static size_t request_used;
static uint8_t response[8];
static uint8_t *payload;
static size_t response_sent;
static uint32_t payload_size;
static int replying;
static SDL_Keycode held_key;
static Uint64 release_at;

static uint32_t get_word(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
	       ((uint32_t)bytes[2] << 8) | bytes[3];
}

static void put_word(uint8_t *bytes, uint32_t value)
{
	bytes[0] = value >> 24;
	bytes[1] = value >> 16;
	bytes[2] = value >> 8;
	bytes[3] = value;
}

void mcp_bridge_open(void)
{
	const char *value = getenv("SQLUX_MCP_FD");
	if (!value)
		return;

	char *end;
	long fd = strtol(value, &end, 10);
	if (*value && !*end && fd > STDERR_FILENO && fd <= INT_MAX) {
		int flags = fcntl(fd, F_GETFL);
		int type;
		socklen_t length = sizeof(type);
		if (flags >= 0 &&
		    getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &length) == 0 &&
		    type == SOCK_STREAM &&
		    fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0 &&
		    fcntl(fd, F_SETFD, FD_CLOEXEC) == 0) {
#ifdef SO_NOSIGPIPE
			int on = 1;
			setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
			bridge_fd = fd;
		}
	}
	unsetenv("SQLUX_MCP_FD");
}

int mcp_bridge_active(void)
{
	return bridge_fd >= 0;
}

/* Called after the emulation thread has joined. */
void mcp_bridge_close(void)
{
	if (held_key)
		QLSDLMCPKey(held_key, 0, 0);
	if (bridge_fd >= 0)
		close(bridge_fd);
	free(payload);
}

static void set_response(unsigned status, uint32_t size)
{
	put_word(response, status);
	put_word(response + 4, size);
	payload_size = size;
}

/* Only the emulation thread touches guest memory and frame snapshots here. */
void mcp_bridge_capture(void)
{
	if (bridge_fd < 0 || SDL_GetAtomicInt(&capture_state) != CAPTURE_REQUESTED)
		return;

	uint32_t op = get_word(request);
	uint32_t address = get_word(request + 4);
	uint32_t size = get_word(request + 8);
	uint32_t metadata = 0;
	unsigned status = OK;

	switch (op) {
	case MEMORY:
		if (!size || size > 65536)
			status = INVALID;
		break;
	case SCREEN_MEMORY:
		address = qlscreen.qm_lo;
		size = qlscreen.qm_len;
		metadata = 24;
		break;
	case SCREEN_IMAGE:
		/* Two guest bytes encode eight pixels in both QL display modes. */
		size = qlscreen.qm_len <= 4 * 1024 * 1024 ? qlscreen.qm_len * 16 : 0;
		metadata = 8;
		break;
	}

	if (op != SCREEN_IMAGE && (address >= mem_limit || size > mem_limit - address))
		status = INVALID;
	if (status == OK && (!size || !(payload = malloc(size + metadata))))
		status = UNAVAILABLE;

	if (status == OK && op == SCREEN_IMAGE) {
		put_word(payload, qlscreen.xres);
		put_word(payload + 4, qlscreen.yres);
		if (!QLSDLCaptureRGBA((uint32_t *)(payload + metadata)))
			status = UNAVAILABLE;
	} else if (status == OK) {
		if (op == SCREEN_MEMORY) {
			put_word(payload, address);
			put_word(payload + 4, qlscreen.xres);
			put_word(payload + 8, qlscreen.yres);
			put_word(payload + 12, qlscreen.linel);
			put_word(payload + 16, display_mode);
			put_word(payload + 20, is_display_blank);
		}
		memcpy(payload + metadata, (const uint8_t *)memBase + address, size);
	}

	set_response(status, status == OK ? size + metadata : 0);
	SDL_SetAtomicInt(&capture_state, CAPTURE_READY);
}

static int retry_io(void)
{
	return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
}

/* Runs on the SDL thread. A closed connection requests normal emulator exit. */
int mcp_bridge_poll(void)
{
	if (bridge_fd < 0)
		return 1;

	if (held_key) {
		if (SDL_GetTicks() < release_at)
			return 1;
		QLSDLMCPKey(held_key, 0, 0);
		held_key = SDLK_UNKNOWN;
		set_response(OK, 0);
		replying = 1;
	}

	int state = SDL_GetAtomicInt(&capture_state);
	if (state == CAPTURE_REQUESTED)
		return 1;
	if (state == CAPTURE_READY) {
		replying = 1;
		SDL_SetAtomicInt(&capture_state, IDLE);
	}

	if (replying) {
		size_t total = sizeof(response) + payload_size;
		const uint8_t *data = response;
		size_t end = sizeof(response);
		if (response_sent >= end && payload_size) {
			data = payload + (response_sent - end);
			end = total;
		} else {
			data += response_sent;
		}
		int flags = 0;
#ifdef MSG_NOSIGNAL
		flags = MSG_NOSIGNAL;
#endif
		ssize_t sent = send(bridge_fd, data, end - response_sent, flags);
		if (sent <= 0)
			return sent < 0 && retry_io();
		response_sent += sent;
		if (response_sent == total) {
			free(payload);
			payload = NULL;
			request_used = response_sent = 0;
			replying = 0;
		}
		return 1;
	}

	ssize_t received = recv(bridge_fd, request + request_used,
				sizeof(request) - request_used, 0);
	if (received <= 0)
		return received < 0 && retry_io();
	request_used += received;
	if (request_used < sizeof(request))
		return 1;

	uint32_t op = get_word(request);
	if (op >= MEMORY && op <= SCREEN_IMAGE) {
		SDL_SetAtomicInt(&capture_state, CAPTURE_REQUESTED);
		return 1;
	}

	if (op == KEY) {
		request[sizeof(request) - 1] = 0;
		SDL_Keycode key = SDL_GetKeyFromName((char *)request + 12);
		uint32_t duration = get_word(request + 4);
		uint32_t modifiers = get_word(request + 8);
		if (key != SDLK_UNKNOWN && !(key >= SDLK_LCTRL && key <= SDLK_RGUI) &&
		    duration >= 20 && duration <= 1000 && modifiers <= 7 &&
		    QLSDLMCPKey(key, modifiers, 1)) {
			held_key = key;
			release_at = SDL_GetTicks() + duration;
			return 1;
		}
	}
	set_response(INVALID, 0);
	replying = 1;
	return 1;
}
