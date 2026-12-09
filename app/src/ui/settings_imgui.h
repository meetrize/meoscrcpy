#ifndef SC_SETTINGS_IMGUI_H
#define SC_SETTINGS_IMGUI_H

#include "common.h"

#include <stdbool.h>
#include <SDL3/SDL.h>

struct sc_toolbar;

#ifdef __cplusplus
extern "C" {
#endif

bool
sc_settings_imgui_open(struct sc_toolbar *tb);

void
sc_settings_imgui_close(struct sc_toolbar *tb);

void
sc_settings_imgui_render(struct sc_toolbar *tb);

bool
sc_settings_imgui_handle_event(struct sc_toolbar *tb, const SDL_Event *event);

bool
sc_settings_imgui_is_open(const struct sc_toolbar *tb);

#ifdef __cplusplus
}
#endif

#endif
