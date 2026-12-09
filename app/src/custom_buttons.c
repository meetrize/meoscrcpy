#include "custom_buttons.h"

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "util/file.h"
#include "util/log.h"
#include "util/str.h"

#ifdef _WIN32
# include <direct.h>
# define sc_mkdir(path) _mkdir(path)
#else
# include <unistd.h>
# define sc_mkdir(path) mkdir((path), 0755)
#endif

void
sc_custom_button_init(struct sc_custom_button *btn) {
    memset(btn, 0, sizeof(*btn));
    btn->launch_wait_ms = SC_CUSTOM_BUTTON_DEFAULT_LAUNCH_WAIT_MS;
}

void
sc_custom_button_copy(struct sc_custom_button *dst,
                      const struct sc_custom_button *src) {
    *dst = *src;
}

void
sc_custom_button_clear_steps(struct sc_custom_button *btn) {
    btn->step_count = 0;
}

bool
sc_custom_button_add_step(struct sc_custom_button *btn, float x_norm,
                          float y_norm, uint32_t delay_ms) {
    if (btn->step_count >= SC_CUSTOM_MACRO_STEP_MAX) {
        return false;
    }
    if (x_norm < 0.f) {
        x_norm = 0.f;
    } else if (x_norm > 1.f) {
        x_norm = 1.f;
    }
    if (y_norm < 0.f) {
        y_norm = 0.f;
    } else if (y_norm > 1.f) {
        y_norm = 1.f;
    }

    struct sc_macro_step *step = &btn->steps[btn->step_count++];
    step->x_norm = x_norm;
    step->y_norm = y_norm;
    step->delay_ms = delay_ms;
    return true;
}

void
sc_custom_buttons_init(struct sc_custom_buttons *store) {
    memset(store, 0, sizeof(*store));
}

void
sc_custom_buttons_clear(struct sc_custom_buttons *store) {
    store->count = 0;
}

const struct sc_custom_button *
sc_custom_buttons_get(const struct sc_custom_buttons *store, size_t index) {
    if (index >= store->count) {
        return NULL;
    }
    return &store->buttons[index];
}

static bool
id_exists(const struct sc_custom_buttons *store, const char *id) {
    for (size_t i = 0; i < store->count; ++i) {
        if (!strcmp(store->buttons[i].id, id)) {
            return true;
        }
    }
    return false;
}

void
sc_custom_buttons_generate_id(const struct sc_custom_buttons *store,
                              char *out, size_t out_size) {
    assert(out_size >= SC_CUSTOM_BUTTON_ID_MAX);
    for (int attempt = 0; attempt < 64; ++attempt) {
        unsigned v = (unsigned) time(NULL) ^ (unsigned) (attempt * 2654435761u)
                   ^ (unsigned) (uintptr_t) store;
        snprintf(out, out_size, "b%08x", v + (unsigned) attempt);
        if (!id_exists(store, out)) {
            return;
        }
    }
    snprintf(out, out_size, "b%zu", store->count);
}

int
sc_custom_buttons_add(struct sc_custom_buttons *store,
                      const struct sc_custom_button *btn) {
    if (store->count >= SC_CUSTOM_BUTTON_MAX) {
        LOGW("Custom button limit reached (%d)", SC_CUSTOM_BUTTON_MAX);
        return -1;
    }
    if (!btn->package[0]) {
        LOGW("Custom button requires a package name");
        return -1;
    }

    size_t index = store->count;
    store->buttons[index] = *btn;
    if (!store->buttons[index].id[0]) {
        sc_custom_buttons_generate_id(store, store->buttons[index].id,
                                      sizeof(store->buttons[index].id));
    }
    if (!store->buttons[index].label[0]) {
        sc_strncpy(store->buttons[index].label, btn->package,
                   sizeof(store->buttons[index].label));
    }
    if (!store->buttons[index].launch_wait_ms) {
        store->buttons[index].launch_wait_ms =
            SC_CUSTOM_BUTTON_DEFAULT_LAUNCH_WAIT_MS;
    }
    store->count++;
    return (int) index;
}

bool
sc_custom_buttons_update(struct sc_custom_buttons *store, size_t index,
                         const struct sc_custom_button *btn) {
    if (index >= store->count) {
        return false;
    }
    if (!btn->package[0]) {
        return false;
    }
    char id[SC_CUSTOM_BUTTON_ID_MAX];
    sc_strncpy(id, store->buttons[index].id, sizeof(id));
    store->buttons[index] = *btn;
    sc_strncpy(store->buttons[index].id, id,
               sizeof(store->buttons[index].id));
    if (!store->buttons[index].launch_wait_ms) {
        store->buttons[index].launch_wait_ms =
            SC_CUSTOM_BUTTON_DEFAULT_LAUNCH_WAIT_MS;
    }
    return true;
}

bool
sc_custom_buttons_remove(struct sc_custom_buttons *store, size_t index) {
    if (index >= store->count) {
        return false;
    }
    for (size_t i = index + 1; i < store->count; ++i) {
        store->buttons[i - 1] = store->buttons[i];
    }
    store->count--;
    return true;
}

static char *
config_dir_path(void) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) {
        return sc_file_build_path(xdg, "scrcpy");
    }
    const char *home = getenv("HOME");
    if (!home || !home[0]) {
#ifdef _WIN32
        home = getenv("USERPROFILE");
#endif
    }
    if (!home || !home[0]) {
        return NULL;
    }
    char *config = sc_file_build_path(home, ".config");
    if (!config) {
        return NULL;
    }
    char *dir = sc_file_build_path(config, "scrcpy");
    free(config);
    return dir;
}

static char *
config_file_path(void) {
    char *dir = config_dir_path();
    if (!dir) {
        return NULL;
    }
    char *path = sc_file_build_path(dir, "custom_buttons.conf");
    free(dir);
    return path;
}

static bool
ensure_parent_dir(const char *file_path) {
    char *dir = config_dir_path();
    if (!dir) {
        return false;
    }
    // mkdir -p style: create .config then scrcpy
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (!xdg || !xdg[0]) {
        const char *home = getenv("HOME");
#ifdef _WIN32
        if (!home || !home[0]) {
            home = getenv("USERPROFILE");
        }
#endif
        if (home && home[0]) {
            char *config = sc_file_build_path(home, ".config");
            if (config) {
                sc_mkdir(config);
                free(config);
            }
        }
    }
    int r = sc_mkdir(dir);
    free(dir);
    if (r != 0 && errno != EEXIST) {
        LOGW("Could not create config dir: %s", strerror(errno));
        return false;
    }
    (void) file_path;
    return true;
}

static void
trim_inplace(char *s) {
    if (!s) {
        return;
    }
    char *start = s;
    while (*start && isspace((unsigned char) *start)) {
        start++;
    }
    if (start != s) {
        memmove(s, start, strlen(start) + 1);
    }
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char) s[n - 1])) {
        s[--n] = '\0';
    }
}

static bool
parse_kv(char *line, char **key, char **value) {
    char *eq = strchr(line, '=');
    if (!eq) {
        return false;
    }
    *eq = '\0';
    *key = line;
    *value = eq + 1;
    trim_inplace(*key);
    trim_inplace(*value);
    return (*key)[0] != '\0';
}

bool
sc_custom_buttons_load(struct sc_custom_buttons *store) {
    sc_custom_buttons_clear(store);

    char *path = config_file_path();
    if (!path) {
        return false;
    }

    FILE *f = fopen(path, "r");
    if (!f) {
        free(path);
        return true; // no file yet is OK
    }

    struct sc_custom_button current;
    bool in_button = false;
    sc_custom_button_init(&current);

    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p && isspace((unsigned char) *p)) {
            p++;
        }
        if (*p == '\0' || *p == '#') {
            continue;
        }
        // strip newline
        size_t len = strlen(p);
        while (len > 0 && (p[len - 1] == '\n' || p[len - 1] == '\r')) {
            p[--len] = '\0';
        }

        if (!strcmp(p, "button")) {
            if (in_button && current.package[0]) {
                sc_custom_buttons_add(store, &current);
            }
            sc_custom_button_init(&current);
            in_button = true;
            continue;
        }

        if (!in_button) {
            continue;
        }

        char *key;
        char *value;
        if (!parse_kv(p, &key, &value)) {
            continue;
        }

        if (!strcmp(key, "id")) {
            sc_strncpy(current.id, value, sizeof(current.id));
        } else if (!strcmp(key, "label")) {
            sc_strncpy(current.label, value, sizeof(current.label));
        } else if (!strcmp(key, "package")) {
            sc_strncpy(current.package, value, sizeof(current.package));
        } else if (!strcmp(key, "icon")) {
            sc_strncpy(current.icon_path, value, sizeof(current.icon_path));
        } else if (!strcmp(key, "launch_wait_ms")) {
            current.launch_wait_ms = (uint32_t) strtoul(value, NULL, 10);
        } else if (!strcmp(key, "step")) {
            float x = 0, y = 0;
            unsigned delay = 0;
            if (sscanf(value, "%f %f %u", &x, &y, &delay) >= 2) {
                sc_custom_button_add_step(&current, x, y, delay);
            }
        }
    }

    if (in_button && current.package[0]) {
        sc_custom_buttons_add(store, &current);
    }

    fclose(f);
    LOGI("Loaded %zu custom button(s) from %s", store->count, path);
    free(path);
    return true;
}

bool
sc_custom_buttons_save(const struct sc_custom_buttons *store) {
    char *path = config_file_path();
    if (!path) {
        LOGW("Could not resolve custom buttons config path");
        return false;
    }
    if (!ensure_parent_dir(path)) {
        free(path);
        return false;
    }

    FILE *f = fopen(path, "w");
    if (!f) {
        LOGW("Could not write %s: %s", path, strerror(errno));
        free(path);
        return false;
    }

    fprintf(f, "# scrcpy custom buttons v1\n");
    for (size_t i = 0; i < store->count; ++i) {
        const struct sc_custom_button *btn = &store->buttons[i];
        fprintf(f, "\nbutton\n");
        fprintf(f, "id=%s\n", btn->id);
        fprintf(f, "label=%s\n", btn->label);
        fprintf(f, "package=%s\n", btn->package);
        if (btn->icon_path[0]) {
            fprintf(f, "icon=%s\n", btn->icon_path);
        }
        fprintf(f, "launch_wait_ms=%" PRIu32 "\n", btn->launch_wait_ms);
        for (size_t s = 0; s < btn->step_count; ++s) {
            const struct sc_macro_step *step = &btn->steps[s];
            fprintf(f, "step=%.6f %.6f %" PRIu32 "\n",
                    step->x_norm, step->y_norm, step->delay_ms);
        }
    }

    fclose(f);
    LOGI("Saved %zu custom button(s) to %s", store->count, path);
    free(path);
    return true;
}
