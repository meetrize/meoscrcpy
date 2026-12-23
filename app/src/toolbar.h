#ifndef SC_TOOLBAR_H
#define SC_TOOLBAR_H

#include "common.h"

#include <stdbool.h>
#include <stdint.h>
#include <SDL3/SDL.h>

#include "controller.h"
#include "custom_button_ui.h"
#include "custom_buttons.h"
#include "util/process.h"

#define SC_TOOLBAR_WIDTH 40
#define SC_TOOLBAR_BTN_COUNT 22
#define SC_PHONE_ICON_COUNT 7
#define SC_TITLE_MAX 128
#define SC_TOAST_PATH_MAX 512
#define SC_TB_DEVICES_MAX 16
#define SC_TB_DEVICE_SERIAL_MAX 64
#define SC_TB_DEVICE_MODEL_MAX 64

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

enum sc_macro_play_phase {
    SC_MACRO_PLAY_IDLE = 0,
    SC_MACRO_PLAY_WAIT_LAUNCH,
    SC_MACRO_PLAY_WAIT_STEP,
    SC_MACRO_PLAY_DOWN,
    SC_MACRO_PLAY_UP,
};

struct sc_macro_playback {
    enum sc_macro_play_phase phase;
    int button_index;
    size_t step_index;
    uint32_t next_at_ms;
    float pending_x;
    float pending_y;
};

struct sc_toolbar {
    struct sc_screen *screen;
    struct sc_controller *controller;
    char *serial;

    // This window's AI Control API (for binding WebUI to the right phone)
    bool ai_api_enabled;
    uint16_t ai_api_port;

    bool enabled;
    bool always_on_top;
    bool privacy_mode;
    bool notification_open; // notification shade expanded
    bool recording;
    bool collapsed; // only the fold button remains visible
    bool show_opacity_slider;
    bool show_info_panel;
    bool show_settings_panel;
    bool show_devices_panel;
    bool show_api_panel;
    bool opacity_dragging;

    // Screenshot toast: auto-hides in 2s unless pinned by clicking the toast
    bool show_toast;
    bool toast_pinned;
    uint32_t toast_hide_at_ms;
    char toast_path[SC_TOAST_PATH_MAX];

    // e2e: SCRCPY_TEST_SCREENSHOT=1 takes one shot after startup
    uint32_t test_screenshot_at_ms;
    bool pending_screenshot;
    bool pending_toast;
    bool inside_render; // true while called from sc_screen_render

    float opacity; // 0.2 .. 1.0
    int hover_index; // -1 if none
    int pressed_index; // -1 if none
    int selected_phone_icon; // index into phone icons

    sc_pid record_pid;
    sc_pid ai_ui_pid; // AI WebUI helper (open_ui.sh), if spawned

    struct sc_device_info info;

    char custom_title[SC_TITLE_MAX];

    void *font; // TTF_Font*
    bool font_owned;

    // Separate window docked to the right of the main window
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *icons[SC_TOOLBAR_BTN_COUNT];
    SDL_Texture *icon_privacy_off; // eye-with-slash when privacy mode is on

    // Optional popups (owned)
    SDL_Window *opacity_window;
    SDL_Renderer *opacity_renderer;
    SDL_Window *info_window;
    SDL_Renderer *info_renderer;
    SDL_Window *settings_window; // alias of ImGui host window (non-owning)
    SDL_Renderer *settings_renderer; // alias of ImGui host renderer
    void *settings_imgui; // opaque sc_settings_imgui*
    void *api_imgui; // opaque sc_api_imgui*
    SDL_Window *toast_window;
    SDL_Renderer *toast_renderer;
    SDL_Window *devices_window;
    SDL_Renderer *devices_renderer;
    SDL_Window *api_window; // alias of API ImGui host window (non-owning)
    SDL_Renderer *api_renderer; // alias of API ImGui host renderer

    // Connected adb devices (for devices popup)
    struct {
        char serial[SC_TB_DEVICE_SERIAL_MAX];
        char model[SC_TB_DEVICE_MODEL_MAX];
        char state[24];
        bool current;
        bool connectable;
    } devices[SC_TB_DEVICES_MAX];
    int devices_count;
    int devices_hover; // row index, -1 if none

    // Custom app buttons
    struct sc_custom_buttons custom;
    SDL_Texture *custom_icons[SC_CUSTOM_BUTTON_MAX];
    struct sc_custom_button_editor editor;
    struct sc_macro_playback macro_play;
};

struct sc_toolbar_params {
    struct sc_screen *screen;
    struct sc_controller *controller;
    const char *serial;
    bool always_on_top;
    bool enabled;
    bool ai_api_enabled;
    uint16_t ai_api_port;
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

// Periodic toolbar update (kept for future use)
void
sc_toolbar_tick(struct sc_toolbar *tb);

// Run deferred work (e.g. screenshot) after the render cycle finishes
void
sc_toolbar_flush_pending(struct sc_toolbar *tb);

// Return true if the event was consumed by the toolbar / its popups
bool
sc_toolbar_handle_event(struct sc_toolbar *tb, const SDL_Event *event);

// Reload custom button icon textures after store changes
void
sc_toolbar_reload_custom_icons(struct sc_toolbar *tb);

// Request device app list (GET_APPS)
void
sc_toolbar_request_apps(struct sc_toolbar *tb);

// Helpers shared with custom button editor
void
sc_toolbar_popup_initial_position(struct sc_toolbar *tb, int popup_w,
                                  int popup_h, int *out_x, int *out_y);

void
sc_toolbar_render_text_line(struct sc_toolbar *tb, SDL_Renderer *renderer,
                            const char *text, float x, float y,
                            SDL_Color color);

SDL_Texture *
sc_toolbar_load_icon_texture(SDL_Renderer *renderer, const char *relative);

SDL_Texture *
sc_toolbar_load_icon_file(SDL_Renderer *renderer, const char *path);

void
sc_toolbar_apply_window_title(struct sc_toolbar *tb, const char *title);

void
sc_toolbar_apply_phone_icon(struct sc_toolbar *tb, int index);

#endif
