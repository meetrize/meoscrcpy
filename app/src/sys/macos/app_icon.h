#ifndef SC_MACOS_APP_ICON_H
#define SC_MACOS_APP_ICON_H

#include "common.h"

#include <stdbool.h>
#include <SDL3/SDL.h>

#ifdef __APPLE__
// Update Dock / Cmd+Tab app icon (and optional window miniwindow icon).
bool
sc_macos_set_app_icon_from_surface(SDL_Surface *surface, SDL_Window *window);
#endif

#endif
