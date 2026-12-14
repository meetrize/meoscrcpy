#ifndef SC_MACOS_APP_ICON_H
#define SC_MACOS_APP_ICON_H

#include "common.h"

#include <stdbool.h>
#include <SDL3/SDL.h>

#ifdef __APPLE__
// Update Dock / Cmd+Tab app icon (and optional window miniwindow icon).
// Also notifies MeoLaunch with the PNG path and optional window title.
bool
sc_macos_set_app_icon_from_surface(SDL_Surface *surface, SDL_Window *window);

// Notify MeoLaunch of the current window title for taskbar chips.
// Pass the SDL window so MeoLaunch can scope the title to that window/process.
void
sc_macos_notify_window_title(SDL_Window *window, const char *title);

// Outer NSWindow frame in SDL top-left screen coordinates (includes title bar).
bool
sc_macos_get_window_frame(SDL_Window *window, int *x, int *y, int *w, int *h);

// Make an SDL window truly transparent outside drawn content (rounded UI).
void
sc_macos_set_window_transparent(SDL_Window *window, bool transparent);

#endif

#endif
