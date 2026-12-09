#ifndef SC_CUSTOM_BUTTON_UI_H
#define SC_CUSTOM_BUTTON_UI_H

#include "common.h"

#include <stdbool.h>
#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "custom_buttons.h"
#include "device_msg.h"

struct sc_toolbar;

struct sc_custom_button_editor {
    bool open;
    bool editing_existing;
    int edit_index;

    struct sc_custom_button draft;

    struct sc_device_app_list apps;
    bool apps_loading;
    bool apps_loaded;
    char filter[64];
    int selected_app;

    bool recording;
    uint32_t last_step_ms;

    int selected_preset; // -1 if custom path
    bool picking_icon_file;
    char status[128];

    // Opaque ImGui host (sc_imgui_host *)
    void *host;
    // Opaque SDL_Texture* array for presets
    void *preset_tex[7];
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

bool
sc_cb_editor_handle_event(struct sc_toolbar *tb, const SDL_Event *event);

void
sc_cb_editor_set_app_list(struct sc_toolbar *tb,
                          struct sc_device_app_list *list);

void
sc_cb_editor_on_click_recorded(struct sc_toolbar *tb, float x_norm,
                               float y_norm);

bool
sc_cb_editor_is_recording(const struct sc_toolbar *tb);

#ifdef __cplusplus
}
#endif

#endif
