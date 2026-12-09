#ifndef SC_CUSTOM_BUTTON_UI_H
#define SC_CUSTOM_BUTTON_UI_H

#include "common.h"

#include <stdbool.h>
#include <SDL3/SDL.h>

#include "custom_buttons.h"
#include "device_msg.h"

struct sc_toolbar;

#define SC_CB_EDITOR_W 420
#define SC_CB_EDITOR_H 560
#define SC_CB_PRESET_ICON_COUNT 7

struct sc_custom_button_editor {
    bool open;
    bool editing_existing;
    int edit_index; // index into custom store, or -1 for new

    SDL_Window *window;
    SDL_Renderer *renderer;

    struct sc_custom_button draft;

    // App list from device
    struct sc_device_app_list apps;
    bool apps_loading;
    bool apps_loaded;
    char filter[64];
    bool filter_editing;
    int scroll_offset; // first visible app index
    int selected_app; // index into apps, or -1

    // Macro recording
    bool recording;
    uint32_t last_step_ms;

    // Icon presets (textures owned by editor renderer)
    SDL_Texture *preset_tex[SC_CB_PRESET_ICON_COUNT];
    int selected_preset; // -1 if using custom path
    bool picking_icon_file;

    // Status line
    char status[128];
};

void
sc_cb_editor_init(struct sc_custom_button_editor *ed);

void
sc_cb_editor_destroy(struct sc_custom_button_editor *ed);

bool
sc_cb_editor_open_new(struct sc_toolbar *tb);

bool
sc_cb_editor_open_edit(struct sc_toolbar *tb, int button_index);

void
sc_cb_editor_close(struct sc_toolbar *tb);

void
sc_cb_editor_render(struct sc_toolbar *tb);

// Return true if consumed
bool
sc_cb_editor_handle_event(struct sc_toolbar *tb, const SDL_Event *event);

void
sc_cb_editor_set_app_list(struct sc_toolbar *tb,
                          struct sc_device_app_list *list);

// Called from input_manager when a click is injected while recording
void
sc_cb_editor_on_click_recorded(struct sc_toolbar *tb, float x_norm,
                               float y_norm);

bool
sc_cb_editor_is_recording(const struct sc_toolbar *tb);

#endif
