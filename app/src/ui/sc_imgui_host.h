#ifndef SC_IMGUI_HOST_H
#define SC_IMGUI_HOST_H

#include "common.h"

#include <stdbool.h>
#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

struct sc_imgui_host;

struct sc_imgui_host *
sc_imgui_host_create(const char *title, int width, int height,
                     SDL_Window *parent, bool always_on_top,
                     int x, int y);

void
sc_imgui_host_destroy(struct sc_imgui_host *host);

SDL_Window *
sc_imgui_host_window(struct sc_imgui_host *host);

SDL_Renderer *
sc_imgui_host_renderer(struct sc_imgui_host *host);

// Process an SDL event. Returns true if the event belongs to this host window.
bool
sc_imgui_host_handle_event(struct sc_imgui_host *host, const SDL_Event *event);

// Begin a new ImGui frame for this host. Returns false if the host was closed.
bool
sc_imgui_host_begin(struct sc_imgui_host *host);

// Render ImGui draw data and present.
void
sc_imgui_host_end(struct sc_imgui_host *host);

// True after the user clicked the window close button (cleared on destroy).
bool
sc_imgui_host_close_requested(const struct sc_imgui_host *host);

#ifdef __cplusplus
}
#endif

#endif
