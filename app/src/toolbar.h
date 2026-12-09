#ifndef SC_TOOLBAR_H
#define SC_TOOLBAR_H

#include "common.h"

#include <stdbool.h>
#include <stdint.h>
#include <SDL3/SDL.h>

#include "controller.h"
#include "util/process.h"

#define SC_TOOLBAR_WIDTH 48
#define SC_TOOLBAR_BTN_COUNT 17
#define SC_PHONE_ICON_COUNT 7
#define SC_TITLE_MAX 128

struct sc_screen;

struct sc_device_info {
    char brand[64];
    char model[64];
    char android[32];
    char serial[64];
    char kernel[128];
    char ip[64];
    char battery[32];
    char voltage[32];
    char temperature[32];
    char storage[64];
    char memory[64];
    bool valid;
};

enum sc_edge_side {
    SC_EDGE_NONE = 0,
    SC_EDGE_LEFT,
    SC_EDGE_RIGHT,
    SC_EDGE_TOP,
    SC_EDGE_BOTTOM,
};

struct sc_toolbar {
    struct sc_screen *screen;
    struct sc_controller *controller;
    char *serial;

    bool enabled;
    bool always_on_top;
    bool privacy_mode;
    bool recording;
    bool edge_auto_hide;
    bool edge_hidden;
    bool show_opacity_slider;
    bool show_info_panel;
    bool show_settings_panel;
    bool opacity_dragging;
    bool title_editing;

    float opacity; // 0.2 .. 1.0
    int hover_index; // -1 if none
    int pressed_index; // -1 if none
    int selected_phone_icon; // index into phone icons

    sc_pid record_pid;

    struct sc_device_info info;

    char custom_title[SC_TITLE_MAX];
    char title_draft[SC_TITLE_MAX];

    void *font; // TTF_Font*
    bool font_owned;

    // Separate window docked to the right of the main window
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *icons[SC_TOOLBAR_BTN_COUNT];
    SDL_Texture *phone_icon_tex[SC_PHONE_ICON_COUNT];

    // Optional popups (owned)
    SDL_Window *opacity_window;
    SDL_Renderer *opacity_renderer;
    SDL_Window *info_window;
    SDL_Renderer *info_renderer;
    SDL_Window *settings_window;
    SDL_Renderer *settings_renderer;

    // Edge auto-hide state
    enum sc_edge_side hide_edge;
    int saved_x;
    int saved_y;
    int saved_w;
    int saved_h;
    uint32_t hide_after_ms; // timestamp after which we may hide
};

struct sc_toolbar_params {
    struct sc_screen *screen;
    struct sc_controller *controller;
    const char *serial;
    bool always_on_top;
    bool enabled;
};

bool
sc_toolbar_init(struct sc_toolbar *tb, const struct sc_toolbar_params *params);

void
sc_toolbar_destroy(struct sc_toolbar *tb);

// Always 0: toolbar lives in its own window outside the video window
uint16_t
sc_toolbar_width(const struct sc_toolbar *tb);

// Keep the toolbar glued to the right edge of the main window
void
sc_toolbar_sync(struct sc_toolbar *tb);

// Draw the toolbar (and open popups)
void
sc_toolbar_render(struct sc_toolbar *tb);

// Periodic update for edge auto-hide (mouse near edge to restore)
void
sc_toolbar_tick(struct sc_toolbar *tb);

// Return true if the event was consumed by the toolbar / its popups
bool
sc_toolbar_handle_event(struct sc_toolbar *tb, const SDL_Event *event);

#endif
