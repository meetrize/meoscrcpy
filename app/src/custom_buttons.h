#ifndef SC_CUSTOM_BUTTONS_H
#define SC_CUSTOM_BUTTONS_H

#include "common.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SC_CUSTOM_BUTTON_MAX 8
#define SC_CUSTOM_MACRO_STEP_MAX 64
#define SC_CUSTOM_BUTTON_ID_MAX 16
#define SC_CUSTOM_BUTTON_LABEL_MAX 64
#define SC_CUSTOM_BUTTON_PACKAGE_MAX 128
#define SC_CUSTOM_BUTTON_ICON_MAX 512
#define SC_CUSTOM_BUTTON_DEFAULT_LAUNCH_WAIT_MS 800

struct sc_macro_step {
    float x_norm; // relative to frame width, 0..1
    float y_norm; // relative to frame height, 0..1
    uint32_t delay_ms; // delay after previous step (0 for first)
};

struct sc_custom_button {
    char id[SC_CUSTOM_BUTTON_ID_MAX];
    char label[SC_CUSTOM_BUTTON_LABEL_MAX];
    char package[SC_CUSTOM_BUTTON_PACKAGE_MAX];
    char icon_path[SC_CUSTOM_BUTTON_ICON_MAX];
    uint32_t launch_wait_ms;
    struct sc_macro_step steps[SC_CUSTOM_MACRO_STEP_MAX];
    size_t step_count;
};

struct sc_custom_buttons {
    struct sc_custom_button buttons[SC_CUSTOM_BUTTON_MAX];
    size_t count;
};

void
sc_custom_buttons_init(struct sc_custom_buttons *store);

void
sc_custom_buttons_clear(struct sc_custom_buttons *store);

// Load from ~/.config/scrcpy/custom_buttons.conf (or XDG_CONFIG_HOME)
bool
sc_custom_buttons_load(struct sc_custom_buttons *store);

bool
sc_custom_buttons_save(const struct sc_custom_buttons *store);

// Return index, or -1 on failure
int
sc_custom_buttons_add(struct sc_custom_buttons *store,
                      const struct sc_custom_button *btn);

bool
sc_custom_buttons_update(struct sc_custom_buttons *store, size_t index,
                         const struct sc_custom_button *btn);

bool
sc_custom_buttons_remove(struct sc_custom_buttons *store, size_t index);

const struct sc_custom_button *
sc_custom_buttons_get(const struct sc_custom_buttons *store, size_t index);

// Generate a short unique id into out (size SC_CUSTOM_BUTTON_ID_MAX)
void
sc_custom_buttons_generate_id(const struct sc_custom_buttons *store,
                              char *out, size_t out_size);

void
sc_custom_button_init(struct sc_custom_button *btn);

void
sc_custom_button_copy(struct sc_custom_button *dst,
                      const struct sc_custom_button *src);

bool
sc_custom_button_add_step(struct sc_custom_button *btn, float x_norm,
                          float y_norm, uint32_t delay_ms);

void
sc_custom_button_clear_steps(struct sc_custom_button *btn);

#ifdef __cplusplus
}
#endif

#endif
