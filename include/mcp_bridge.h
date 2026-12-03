#pragma once

#include <SDL3/SDL.h>

void mcp_bridge_open(void);
void mcp_bridge_close(void);
int mcp_bridge_active(void);
int mcp_bridge_poll(void);
void mcp_bridge_capture(void);

/* SDL input and display hooks used by the bridge. */
int QLSDLMCPKey(SDL_Keycode key, unsigned modifiers, int pressed);
int QLSDLCaptureRGBA(uint32_t *pixels);
