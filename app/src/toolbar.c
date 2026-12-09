#include "toolbar.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3_ttf/SDL_ttf.h>

#include "android/input.h"
#include "android/keycodes.h"
#include "adb/adb.h"
#include "config.h"
#include "control_msg.h"
#include "screen.h"
#include "util/env.h"
#include "util/file.h"
#include "util/log.h"
#include "util/process.h"
#include "util/sdl.h"

enum sc_toolbar_action {
    SC_TB_SCREENSHOT = 0,
    SC_TB_RECORD,
    SC_TB_FULLSCREEN,
    SC_TB_PRIVACY,
    SC_TB_ROTATE,
    SC_TB_NOTIFICATION,
    SC_TB_VOLUME_UP,
    SC_TB_VOLUME_DOWN,
    SC_TB_POWER,
    SC_TB_BACK,
    SC_TB_HOME,
    SC_TB_MENU,
    SC_TB_PIN,
    SC_TB_OPACITY,
    SC_TB_INFO,
};

static const char *const ICON_FILES[SC_TOOLBAR_BTN_COUNT] = {
    "toolbar/screenshot.png",
    "toolbar/record.png",
    "toolbar/fullscreen.png",
    "toolbar/privacy.png",
    "toolbar/rotate.png",
    "toolbar/notification.png",
    "toolbar/volume_up.png",
    "toolbar/volume_down.png",
    "toolbar/power.png",
    "toolbar/back.png",
    "toolbar/home.png",
    "toolbar/menu.png",
    "toolbar/pin.png",
    "toolbar/opacity.png",
    "toolbar/info.png",
};

#define SC_TB_ICON_SIZE 22
#define SC_TB_OPACITY_W 140
#define SC_TB_OPACITY_H 40
#define SC_TB_INFO_W 300
#define SC_TB_INFO_H 340

static void
inject_keycode(struct sc_toolbar *tb, enum android_keycode keycode) {
    if (!tb->controller) {
        return;
    }

    struct sc_control_msg msg;
    msg.type = SC_CONTROL_MSG_TYPE_INJECT_KEYCODE;
    msg.inject_keycode.keycode = keycode;
    msg.inject_keycode.metastate = 0;
    msg.inject_keycode.repeat = 0;

    msg.inject_keycode.action = AKEY_EVENT_ACTION_DOWN;
    if (!sc_controller_push_msg(tb->controller, &msg)) {
        LOGW("Toolbar: could not inject key down");
        return;
    }

    msg.inject_keycode.action = AKEY_EVENT_ACTION_UP;
    if (!sc_controller_push_msg(tb->controller, &msg)) {
        LOGW("Toolbar: could not inject key up");
    }
}

static void
push_control(struct sc_toolbar *tb, struct sc_control_msg *msg) {
    if (!tb->controller) {
        return;
    }
    if (!sc_controller_push_msg(tb->controller, msg)) {
        LOGW("Toolbar: could not push control message");
    }
}

static char *
adb_shell_output(const char *serial, const char *command) {
    assert(serial);
    assert(command);

    const char *const argv[] = {
        sc_adb_get_executable(), "-s", serial, "shell", command, NULL,
    };

    sc_pid pid;
    sc_pipe pout;
    enum sc_process_result r =
        sc_process_execute_p(argv, &pid, SC_PROCESS_NO_STDERR, NULL, &pout,
                             NULL);
    if (r != SC_PROCESS_SUCCESS) {
        return NULL;
    }

    char buf[4096];
    ssize_t n = sc_pipe_read_all(pout, buf, sizeof(buf) - 1);
    sc_pipe_close(pout);
    sc_process_close(pid);

    if (n <= 0) {
        return NULL;
    }

    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'
                     || buf[n - 1] == ' ')) {
        buf[--n] = '\0';
    }
    return strdup(buf);
}

static void
trim_inplace(char *s) {
    if (!s) {
        return;
    }
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r'
                       || s[len - 1] == ' ')) {
        s[--len] = '\0';
    }
    char *p = s;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (p != s) {
        memmove(s, p, strlen(p) + 1);
    }
}

static void
copy_field(char *dst, size_t dst_size, const char *src) {
    if (!src || !*src) {
        snprintf(dst, dst_size, "N/A");
        return;
    }
    snprintf(dst, dst_size, "%s", src);
}

static void
parse_battery_info(struct sc_device_info *info, const char *dumpsys) {
    copy_field(info->battery, sizeof(info->battery), "N/A");
    copy_field(info->voltage, sizeof(info->voltage), "N/A");
    copy_field(info->temperature, sizeof(info->temperature), "N/A");
    if (!dumpsys) {
        return;
    }

    const char *level = strstr(dumpsys, "level:");
    const char *voltage = strstr(dumpsys, "voltage:");
    const char *temp = strstr(dumpsys, "temperature:");

    if (level) {
        int v = 0;
        if (sscanf(level, "level: %d", &v) == 1) {
            snprintf(info->battery, sizeof(info->battery), "%d%%", v);
        }
    }
    if (voltage) {
        int v = 0;
        if (sscanf(voltage, "voltage: %d", &v) == 1) {
            snprintf(info->voltage, sizeof(info->voltage), "%.2f V",
                     v / 1000.0);
        }
    }
    if (temp) {
        int v = 0;
        if (sscanf(temp, "temperature: %d", &v) == 1) {
            snprintf(info->temperature, sizeof(info->temperature), "%.1f °C",
                     v / 10.0);
        }
    }
}

static void
parse_storage_info(struct sc_device_info *info, const char *df) {
    copy_field(info->storage, sizeof(info->storage), "N/A");
    if (!df) {
        return;
    }

    const char *line = strstr(df, "/data");
    if (!line) {
        line = df;
    } else {
        while (line > df && line[-1] != '\n') {
            --line;
        }
    }

    char fs[64], size[32], used[32], avail[32], usep[16], mount[64];
    if (sscanf(line, "%63s %31s %31s %31s %15s %63s",
               fs, size, used, avail, usep, mount) >= 5) {
        snprintf(info->storage, sizeof(info->storage), "%s 已用 %s",
                 size, usep);
    }
}

static void
parse_memory_info(struct sc_device_info *info, const char *meminfo) {
    copy_field(info->memory, sizeof(info->memory), "N/A");
    if (!meminfo) {
        return;
    }

    long total_kb = 0;
    long avail_kb = 0;
    const char *t = strstr(meminfo, "MemTotal:");
    const char *a = strstr(meminfo, "MemAvailable:");
    if (t) {
        sscanf(t, "MemTotal: %ld", &total_kb);
    }
    if (a) {
        sscanf(a, "MemAvailable: %ld", &avail_kb);
    }
    if (total_kb > 0) {
        long used_kb = total_kb - avail_kb;
        if (used_kb < 0) {
            used_kb = 0;
        }
        int pct = (int) ((used_kb * 100) / total_kb);
        snprintf(info->memory, sizeof(info->memory),
                 "%.1f GB / %.1f GB (%d%%)",
                 used_kb / (1024.0 * 1024.0),
                 total_kb / (1024.0 * 1024.0),
                 pct);
    }
}

static void
refresh_device_info(struct sc_toolbar *tb) {
    struct sc_device_info *info = &tb->info;
    memset(info, 0, sizeof(*info));
    if (!tb->serial) {
        return;
    }

    char *brand = adb_shell_output(tb->serial, "getprop ro.product.brand");
    char *model = adb_shell_output(tb->serial, "getprop ro.product.model");
    char *android =
        adb_shell_output(tb->serial, "getprop ro.build.version.release");
    char *serial = adb_shell_output(tb->serial, "getprop ro.serialno");
    char *kernel = adb_shell_output(tb->serial, "uname -r");
    char *ip = adb_shell_output(tb->serial,
        "ip -f inet addr show wlan0 2>/dev/null | "
        "awk '/inet / {print $2}' | cut -d/ -f1 | head -n1");
    char *battery = adb_shell_output(tb->serial, "dumpsys battery");
    char *storage = adb_shell_output(tb->serial, "df -h /data");
    char *memory = adb_shell_output(tb->serial, "cat /proc/meminfo");

    trim_inplace(brand);
    trim_inplace(model);
    trim_inplace(android);
    trim_inplace(serial);
    trim_inplace(kernel);
    trim_inplace(ip);

    copy_field(info->brand, sizeof(info->brand), brand);
    copy_field(info->model, sizeof(info->model), model);
    copy_field(info->android, sizeof(info->android), android);
    copy_field(info->serial, sizeof(info->serial),
               serial && serial[0] ? serial : tb->serial);
    copy_field(info->kernel, sizeof(info->kernel), kernel);
    copy_field(info->ip, sizeof(info->ip), ip);
    parse_battery_info(info, battery);
    parse_storage_info(info, storage);
    parse_memory_info(info, memory);
    info->valid = true;

    free(brand);
    free(model);
    free(android);
    free(serial);
    free(kernel);
    free(ip);
    free(battery);
    free(storage);
    free(memory);
}

static char *
make_timestamped_path(const char *prefix, const char *ext) {
    time_t now = time(NULL);
    struct tm tm_now;
#ifdef _WIN32
    localtime_s(&tm_now, &now);
#else
    localtime_r(&now, &tm_now);
#endif
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm_now);

#ifdef _WIN32
    const char *home = getenv("USERPROFILE");
#else
    const char *home = getenv("HOME");
#endif
    char *path = NULL;
    if (home) {
#ifdef _WIN32
        if (asprintf(&path, "%s\\Desktop\\%s-%s.%s", home, prefix, stamp, ext)
                < 0) {
            return NULL;
        }
#else
        if (asprintf(&path, "%s/Desktop/%s-%s.%s", home, prefix, stamp, ext)
                < 0) {
            return NULL;
        }
#endif
    } else if (asprintf(&path, "%s-%s.%s", prefix, stamp, ext) < 0) {
        return NULL;
    }
    return path;
}

static char *
make_timestamped_path_fallback_home(const char *prefix, const char *ext) {
#ifdef _WIN32
    const char *home = getenv("USERPROFILE");
#else
    const char *home = getenv("HOME");
#endif
    if (!home) {
        return NULL;
    }

    time_t now = time(NULL);
    struct tm tm_now;
#ifdef _WIN32
    localtime_s(&tm_now, &now);
#else
    localtime_r(&now, &tm_now);
#endif
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm_now);

    char *path;
#ifdef _WIN32
    if (asprintf(&path, "%s\\%s-%s.%s", home, prefix, stamp, ext) < 0) {
#else
    if (asprintf(&path, "%s/%s-%s.%s", home, prefix, stamp, ext) < 0) {
#endif
        return NULL;
    }
    return path;
}

static void
action_screenshot(struct sc_toolbar *tb) {
    if (!tb->serial) {
        LOGW("Screenshot: no device serial");
        return;
    }

    char *path = make_timestamped_path("scrcpy", "png");
    if (!path) {
        LOG_OOM();
        return;
    }

    const char *const argv[] = {
        sc_adb_get_executable(), "-s", tb->serial, "exec-out", "screencap",
        "-p", NULL,
    };

    sc_pid pid;
    sc_pipe pout;
    enum sc_process_result r =
        sc_process_execute_p(argv, &pid, SC_PROCESS_NO_STDERR, NULL, &pout,
                             NULL);
    if (r != SC_PROCESS_SUCCESS) {
        LOGE("Screenshot failed to start");
        free(path);
        return;
    }

    FILE *f = fopen(path, "wb");
    if (!f) {
        char *fallback = make_timestamped_path_fallback_home("scrcpy", "png");
        if (fallback) {
            free(path);
            path = fallback;
            f = fopen(path, "wb");
        }
    }
    if (!f) {
        LOGE("Could not create screenshot file: %s", path);
        sc_pipe_close(pout);
        sc_process_close(pid);
        free(path);
        return;
    }

    char buf[8192];
    ssize_t n;
    size_t total = 0;
    while ((n = sc_pipe_read(pout, buf, sizeof(buf))) > 0) {
        fwrite(buf, 1, (size_t) n, f);
        total += (size_t) n;
    }
    fclose(f);
    sc_pipe_close(pout);
    sc_process_close(pid);

    if (total == 0) {
        LOGE("Screenshot produced empty file");
        remove(path);
    } else {
        LOGI("Screenshot saved: %s (%zu bytes)", path, total);
    }
    free(path);
}

static void
action_record_toggle(struct sc_toolbar *tb) {
    if (!tb->serial) {
        return;
    }

    if (tb->recording) {
        const char *const kill_argv[] = {
            sc_adb_get_executable(), "-s", tb->serial, "shell",
            "pkill", "-INT", "screenrecord", NULL,
        };
        sc_adb_execute(kill_argv, SC_ADB_SILENT);

        if (tb->record_pid != SC_PROCESS_NONE) {
            sc_process_close(tb->record_pid);
            tb->record_pid = SC_PROCESS_NONE;
        }

        char *path = make_timestamped_path("scrcpy-record", "mp4");
        if (path) {
            const char *const pull_argv[] = {
                sc_adb_get_executable(), "-s", tb->serial, "pull",
                "/data/local/tmp/scrcpy-record.mp4", path, NULL,
            };
            sc_pid pull_pid = sc_adb_execute(pull_argv, 0);
            if (pull_pid != SC_PROCESS_NONE) {
                sc_process_close(pull_pid);
                LOGI("Recording saved: %s", path);
            }
            const char *const rm_argv[] = {
                sc_adb_get_executable(), "-s", tb->serial, "shell",
                "rm", "-f", "/data/local/tmp/scrcpy-record.mp4", NULL,
            };
            sc_pid rm_pid = sc_adb_execute(rm_argv, SC_ADB_SILENT);
            if (rm_pid != SC_PROCESS_NONE) {
                sc_process_close(rm_pid);
            }
            free(path);
        }

        tb->recording = false;
        LOGI("Recording stopped");
        return;
    }

    const char *const rm_argv[] = {
        sc_adb_get_executable(), "-s", tb->serial, "shell",
        "rm", "-f", "/data/local/tmp/scrcpy-record.mp4", NULL,
    };
    sc_pid rm_pid = sc_adb_execute(rm_argv, SC_ADB_SILENT);
    if (rm_pid != SC_PROCESS_NONE) {
        sc_process_close(rm_pid);
    }

    const char *const argv[] = {
        sc_adb_get_executable(), "-s", tb->serial, "shell",
        "screenrecord", "--bit-rate", "8000000",
        "/data/local/tmp/scrcpy-record.mp4", NULL,
    };

    sc_pid pid;
    enum sc_process_result r =
        sc_process_execute(argv, &pid,
                           SC_PROCESS_NO_STDOUT | SC_PROCESS_NO_STDERR);
    if (r != SC_PROCESS_SUCCESS) {
        LOGE("Could not start screenrecord");
        return;
    }

    tb->record_pid = pid;
    tb->recording = true;
    LOGI("Recording started");
}

static void
action_privacy_toggle(struct sc_toolbar *tb) {
    tb->privacy_mode = !tb->privacy_mode;
    struct sc_control_msg msg;
    msg.type = SC_CONTROL_MSG_TYPE_SET_DISPLAY_POWER;
    msg.set_display_power.on = !tb->privacy_mode;
    push_control(tb, &msg);
    LOGI("Privacy mode %s", tb->privacy_mode ? "on" : "off");
}

static void
action_rotate(struct sc_toolbar *tb) {
    struct sc_control_msg msg;
    msg.type = SC_CONTROL_MSG_TYPE_ROTATE_DEVICE;
    push_control(tb, &msg);
}

static void
action_notification(struct sc_toolbar *tb) {
    struct sc_control_msg msg;
    msg.type = SC_CONTROL_MSG_TYPE_EXPAND_NOTIFICATION_PANEL;
    push_control(tb, &msg);
}

static void
action_pin_toggle(struct sc_toolbar *tb) {
    tb->always_on_top = !tb->always_on_top;
    bool ok = SDL_SetWindowAlwaysOnTop(tb->screen->window, tb->always_on_top);
    if (!ok) {
        LOGW("Could not set always-on-top: %s", SDL_GetError());
        tb->always_on_top = !tb->always_on_top;
        return;
    }
    // Follow the main window: only stay on top when the user pinned the app
    if (tb->window) {
        SDL_SetWindowAlwaysOnTop(tb->window, tb->always_on_top);
    }
    if (tb->opacity_window) {
        SDL_SetWindowAlwaysOnTop(tb->opacity_window, tb->always_on_top);
    }
    if (tb->info_window) {
        SDL_SetWindowAlwaysOnTop(tb->info_window, tb->always_on_top);
    }
    LOGI("Always on top %s", tb->always_on_top ? "enabled" : "disabled");
}

static void
apply_opacity(struct sc_toolbar *tb) {
    if (tb->opacity < 0.2f) {
        tb->opacity = 0.2f;
    }
    if (tb->opacity > 1.0f) {
        tb->opacity = 1.0f;
    }
    bool ok = SDL_SetWindowOpacity(tb->screen->window, tb->opacity);
    if (!ok) {
        LOGW("Could not set window opacity: %s", SDL_GetError());
    }
}

static char *
resolve_icon_path(const char *relative) {
    char *icon_dir = sc_get_env("SCRCPY_ICON_DIR");
    if (icon_dir) {
        char *path = sc_file_build_path(icon_dir, relative);
        free(icon_dir);
        return path;
    }

#ifndef PORTABLE
    // Install layout: PREFIX/share/scrcpy/toolbar/...
    // relative already contains "toolbar/xxx.png"
    char *base = NULL;
    if (asprintf(&base, "%s/share/scrcpy", PREFIX) < 0) {
        return NULL;
    }
    char *path = sc_file_build_path(base, relative);
    free(base);
    return path;
#else
    return sc_file_get_local_path(relative);
#endif
}

static SDL_Texture *
load_icon_texture(SDL_Renderer *renderer, const char *relative) {
    char *path = resolve_icon_path(relative);
    if (!path) {
        return NULL;
    }

    SDL_Surface *surf = SDL_LoadPNG(path);
    if (!surf) {
        LOGW("Could not load toolbar icon %s: %s", path, SDL_GetError());
        free(path);
        return NULL;
    }
    free(path);

    SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer, surf);
    SDL_DestroySurface(surf);
    if (!tex) {
        LOGW("Could not create toolbar icon texture: %s", SDL_GetError());
        return NULL;
    }
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    return tex;
}

static void
get_button_rect(int window_h, int index, SDL_FRect *rect) {
    float top = 8.0f;
    float bottom_reserved = 8.0f;
    float available = window_h - top - bottom_reserved;
    float step = available / SC_TOOLBAR_BTN_COUNT;
    float size = SC_TB_ICON_SIZE + 8;
    if (size > step - 2) {
        size = step - 2;
    }
    if (size < 18) {
        size = 18;
    }

    rect->w = size;
    rect->h = size;
    rect->x = (SC_TOOLBAR_WIDTH - size) / 2.0f;
    rect->y = top + index * step + (step - size) / 2.0f;
}

static int
hit_test_button(int window_h, float x, float y) {
    for (int i = 0; i < SC_TOOLBAR_BTN_COUNT; ++i) {
        SDL_FRect r;
        get_button_rect(window_h, i, &r);
        // Expand hit area slightly
        if (x >= 0 && x < SC_TOOLBAR_WIDTH
                && y >= r.y - 2 && y < r.y + r.h + 2) {
            return i;
        }
    }
    return -1;
}

static void
close_opacity_popup(struct sc_toolbar *tb) {
    if (tb->opacity_renderer) {
        SDL_DestroyRenderer(tb->opacity_renderer);
        tb->opacity_renderer = NULL;
    }
    if (tb->opacity_window) {
        SDL_DestroyWindow(tb->opacity_window);
        tb->opacity_window = NULL;
    }
    tb->show_opacity_slider = false;
    tb->opacity_dragging = false;
}

static void
close_info_popup(struct sc_toolbar *tb) {
    if (tb->info_renderer) {
        SDL_DestroyRenderer(tb->info_renderer);
        tb->info_renderer = NULL;
    }
    if (tb->info_window) {
        SDL_DestroyWindow(tb->info_window);
        tb->info_window = NULL;
    }
    tb->show_info_panel = false;
}

static void
open_opacity_popup(struct sc_toolbar *tb) {
    close_info_popup(tb);
    if (tb->opacity_window) {
        return;
    }

    int mx, my, mw, mh;
    SDL_GetWindowPosition(tb->window, &mx, &my);
    SDL_GetWindowSize(tb->window, &mw, &mh);
    (void) mh;

    int x = mx - SC_TB_OPACITY_W - 6;
    int y = my + mh / 2 - SC_TB_OPACITY_H / 2;
    // Place near opacity button
    SDL_FRect btn;
    get_button_rect(mh, SC_TB_OPACITY, &btn);
    y = my + (int) btn.y - 4;

    uint32_t flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_UTILITY
                   | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (tb->always_on_top) {
        flags |= SDL_WINDOW_ALWAYS_ON_TOP;
    }
    tb->opacity_window =
        sc_sdl_create_window("scrcpy-opacity", x, y, SC_TB_OPACITY_W,
                             SC_TB_OPACITY_H, flags);
    if (!tb->opacity_window) {
        LOGW("Could not create opacity popup: %s", SDL_GetError());
        return;
    }
    SDL_SetWindowParent(tb->opacity_window, tb->window);
    tb->opacity_renderer = SDL_CreateRenderer(tb->opacity_window, NULL);
    if (!tb->opacity_renderer) {
        LOGW("Could not create opacity renderer: %s", SDL_GetError());
        close_opacity_popup(tb);
        return;
    }
    tb->show_opacity_slider = true;
}

static void
open_info_popup(struct sc_toolbar *tb) {
    close_opacity_popup(tb);
    refresh_device_info(tb);

    if (tb->info_window) {
        return;
    }

    int mx, my, mw, mh;
    SDL_GetWindowPosition(tb->window, &mx, &my);
    SDL_GetWindowSize(tb->window, &mw, &mh);
    (void) mw;

    int x = mx - SC_TB_INFO_W - 6;
    int y = my + (mh - SC_TB_INFO_H) / 2;
    if (y < my) {
        y = my;
    }

    uint32_t flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_UTILITY
                   | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (tb->always_on_top) {
        flags |= SDL_WINDOW_ALWAYS_ON_TOP;
    }
    tb->info_window =
        sc_sdl_create_window("scrcpy-info", x, y, SC_TB_INFO_W, SC_TB_INFO_H,
                             flags);
    if (!tb->info_window) {
        LOGW("Could not create info popup: %s", SDL_GetError());
        return;
    }
    SDL_SetWindowParent(tb->info_window, tb->window);
    tb->info_renderer = SDL_CreateRenderer(tb->info_window, NULL);
    if (!tb->info_renderer) {
        LOGW("Could not create info renderer: %s", SDL_GetError());
        close_info_popup(tb);
        return;
    }
    tb->show_info_panel = true;
}

static void
render_text_line(struct sc_toolbar *tb, SDL_Renderer *renderer,
                 const char *text, float x, float y, SDL_Color color) {
    if (!tb->font || !text) {
        return;
    }
    SDL_Surface *surf =
        TTF_RenderText_Blended((TTF_Font *) tb->font, text, 0, color);
    if (!surf) {
        return;
    }
    SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer, surf);
    if (tex) {
        SDL_FRect dst = {x, y, (float) surf->w, (float) surf->h};
        SDL_RenderTexture(renderer, tex, NULL, &dst);
        SDL_DestroyTexture(tex);
    }
    SDL_DestroySurface(surf);
}

static void
render_opacity_popup(struct sc_toolbar *tb) {
    if (!tb->opacity_window || !tb->opacity_renderer) {
        return;
    }

    SDL_Renderer *r = tb->opacity_renderer;
    float scale = SDL_GetWindowPixelDensity(tb->opacity_window);
    if (scale == 0) {
        scale = 1.0f;
    }
    SDL_SetRenderScale(r, scale, scale);

    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    SDL_RenderClear(r);
    SDL_SetRenderDrawColor(r, 180, 180, 180, 255);
    SDL_FRect border = {0, 0, SC_TB_OPACITY_W, SC_TB_OPACITY_H};
    SDL_RenderRect(r, &border);

    SDL_FRect track = {12, SC_TB_OPACITY_H / 2.f - 2, SC_TB_OPACITY_W - 24, 4};
    SDL_SetRenderDrawColor(r, 200, 200, 200, 255);
    SDL_RenderFillRect(r, &track);

    float t = (tb->opacity - 0.2f) / 0.8f;
    float kx = track.x + t * track.w;
    SDL_SetRenderDrawColor(r, 66, 66, 66, 255);
    SDL_FRect knob = {kx - 6, 10, 12, SC_TB_OPACITY_H - 20};
    SDL_RenderFillRect(r, &knob);

    SDL_RenderPresent(r);
}

static void
render_info_popup(struct sc_toolbar *tb) {
    if (!tb->info_window || !tb->info_renderer) {
        return;
    }

    SDL_Renderer *r = tb->info_renderer;
    float scale = SDL_GetWindowPixelDensity(tb->info_window);
    if (scale == 0) {
        scale = 1.0f;
    }
    SDL_SetRenderScale(r, scale, scale);

    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    SDL_RenderClear(r);
    SDL_SetRenderDrawColor(r, 180, 180, 180, 255);
    SDL_FRect border = {0, 0, SC_TB_INFO_W, SC_TB_INFO_H};
    SDL_RenderRect(r, &border);

    SDL_Color fg = {40, 40, 40, 255};
    SDL_Color title = {20, 20, 20, 255};
    float x = 14;
    float y = 12;
    float lh = 24;

    render_text_line(tb, r, "手机信息", x, y, title);
    y += lh + 6;

    if (!tb->info.valid) {
        render_text_line(tb, r, "加载中…", x, y, fg);
        SDL_RenderPresent(r);
        return;
    }

    char line[192];
#define SC_TB_INFO_LINE(label, field) do { \
        snprintf(line, sizeof(line), "%s: %s", label, tb->info.field); \
        render_text_line(tb, r, line, x, y, fg); \
        y += lh; \
    } while (0)

    SC_TB_INFO_LINE("品牌", brand);
    SC_TB_INFO_LINE("型号", model);
    SC_TB_INFO_LINE("安卓", android);
    SC_TB_INFO_LINE("序列号", serial);
    SC_TB_INFO_LINE("内核", kernel);
    SC_TB_INFO_LINE("IP", ip);
    SC_TB_INFO_LINE("电量", battery);
    SC_TB_INFO_LINE("电压", voltage);
    SC_TB_INFO_LINE("温度", temperature);
    SC_TB_INFO_LINE("存储", storage);
    SC_TB_INFO_LINE("内存", memory);
#undef SC_TB_INFO_LINE

    SDL_RenderPresent(r);
}

static void
activate_button(struct sc_toolbar *tb, int index) {
    switch ((enum sc_toolbar_action) index) {
        case SC_TB_SCREENSHOT:
            action_screenshot(tb);
            break;
        case SC_TB_RECORD:
            action_record_toggle(tb);
            break;
        case SC_TB_FULLSCREEN:
            sc_screen_toggle_fullscreen(tb->screen);
            break;
        case SC_TB_PRIVACY:
            action_privacy_toggle(tb);
            break;
        case SC_TB_ROTATE:
            action_rotate(tb);
            break;
        case SC_TB_NOTIFICATION:
            action_notification(tb);
            break;
        case SC_TB_VOLUME_UP:
            inject_keycode(tb, AKEYCODE_VOLUME_UP);
            break;
        case SC_TB_VOLUME_DOWN:
            inject_keycode(tb, AKEYCODE_VOLUME_DOWN);
            break;
        case SC_TB_POWER:
            inject_keycode(tb, AKEYCODE_POWER);
            break;
        case SC_TB_BACK:
            inject_keycode(tb, AKEYCODE_BACK);
            break;
        case SC_TB_HOME:
            inject_keycode(tb, AKEYCODE_HOME);
            break;
        case SC_TB_MENU:
            inject_keycode(tb, AKEYCODE_APP_SWITCH);
            break;
        case SC_TB_PIN:
            action_pin_toggle(tb);
            break;
        case SC_TB_OPACITY:
            if (tb->show_opacity_slider) {
                close_opacity_popup(tb);
            } else {
                open_opacity_popup(tb);
            }
            break;
        case SC_TB_INFO:
            if (tb->show_info_panel) {
                close_info_popup(tb);
            } else {
                open_info_popup(tb);
            }
            break;
    }
    sc_toolbar_render(tb);
}

bool
sc_toolbar_init(struct sc_toolbar *tb, const struct sc_toolbar_params *params) {
    assert(params);
    memset(tb, 0, sizeof(*tb));

    tb->screen = params->screen;
    tb->controller = params->controller;
    tb->enabled = params->enabled;
    tb->always_on_top = params->always_on_top;
    tb->opacity = 1.0f;
    tb->hover_index = -1;
    tb->pressed_index = -1;
    tb->record_pid = SC_PROCESS_NONE;

    if (!tb->enabled) {
        return true;
    }

    if (params->serial) {
        tb->serial = strdup(params->serial);
        if (!tb->serial) {
            LOG_OOM();
            return false;
        }
    }

    if (!TTF_Init()) {
        LOGW("SDL_ttf init failed: %s", SDL_GetError());
    } else {
#ifdef __APPLE__
        const char *candidates[] = {
            "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
            "/System/Library/Fonts/Hiragino Sans GB.ttc",
            "/System/Library/Fonts/STHeiti Light.ttc",
            NULL,
        };
#elif defined(_WIN32)
        const char *candidates[] = {
            "C:\\Windows\\Fonts\\msyh.ttc",
            "C:\\Windows\\Fonts\\arial.ttf",
            NULL,
        };
#else
        const char *candidates[] = {
            "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            NULL,
        };
#endif
        for (int i = 0; candidates[i]; ++i) {
            TTF_Font *font = TTF_OpenFont(candidates[i], 14);
            if (font) {
                tb->font = font;
                tb->font_owned = true;
                break;
            }
        }
    }

    // Separate utility window docked outside the video window.
    // Do NOT use ALWAYS_ON_TOP by default — it must follow the main window
    // stacking order (via SDL_SetWindowParent).
    uint32_t flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIDDEN
                   | SDL_WINDOW_UTILITY | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (tb->always_on_top) {
        flags |= SDL_WINDOW_ALWAYS_ON_TOP;
    }
    tb->window = sc_sdl_create_window("scrcpy-toolbar", 0, 0, SC_TOOLBAR_WIDTH,
                                      400, flags);
    if (!tb->window) {
        LOGE("Could not create toolbar window: %s", SDL_GetError());
        return false;
    }

    // Attach to the main window so z-order / focus follow the parent
    if (tb->screen && tb->screen->window) {
        if (!SDL_SetWindowParent(tb->window, tb->screen->window)) {
            LOGW("Could not parent toolbar window: %s", SDL_GetError());
        }
    }

    tb->renderer = SDL_CreateRenderer(tb->window, NULL);
    if (!tb->renderer) {
        LOGE("Could not create toolbar renderer: %s", SDL_GetError());
        SDL_DestroyWindow(tb->window);
        tb->window = NULL;
        return false;
    }

    for (int i = 0; i < SC_TOOLBAR_BTN_COUNT; ++i) {
        tb->icons[i] = load_icon_texture(tb->renderer, ICON_FILES[i]);
    }

    return true;
}

void
sc_toolbar_destroy(struct sc_toolbar *tb) {
    if (!tb->enabled) {
        return;
    }

    if (tb->recording && tb->serial) {
        const char *const kill_argv[] = {
            sc_adb_get_executable(), "-s", tb->serial, "shell",
            "pkill", "-INT", "screenrecord", NULL,
        };
        sc_adb_execute(kill_argv, SC_ADB_SILENT);
    }
    if (tb->record_pid != SC_PROCESS_NONE) {
        sc_process_terminate(tb->record_pid);
        sc_process_close(tb->record_pid);
        tb->record_pid = SC_PROCESS_NONE;
    }

    close_opacity_popup(tb);
    close_info_popup(tb);

    for (int i = 0; i < SC_TOOLBAR_BTN_COUNT; ++i) {
        if (tb->icons[i]) {
            SDL_DestroyTexture(tb->icons[i]);
            tb->icons[i] = NULL;
        }
    }

    if (tb->renderer) {
        SDL_DestroyRenderer(tb->renderer);
        tb->renderer = NULL;
    }
    if (tb->window) {
        SDL_DestroyWindow(tb->window);
        tb->window = NULL;
    }

    if (tb->font_owned && tb->font) {
        TTF_CloseFont(tb->font);
        tb->font = NULL;
    }
    TTF_Quit();
    free(tb->serial);
    tb->serial = NULL;
}

uint16_t
sc_toolbar_width(const struct sc_toolbar *tb) {
    // Toolbar is outside the video window
    (void) tb;
    return 0;
}

void
sc_toolbar_sync(struct sc_toolbar *tb) {
    if (!tb || !tb->enabled || !tb->window || !tb->screen
            || !tb->screen->window || !tb->screen->window_shown) {
        return;
    }

    int mx, my, mw, mh;
    SDL_GetWindowPosition(tb->screen->window, &mx, &my);
    SDL_GetWindowSize(tb->screen->window, &mw, &mh);

    // Stick to the right edge of the main window
    int tx = mx + mw;
    int ty = my;
    int tw = SC_TOOLBAR_WIDTH;
    int th = mh;

    SDL_SetWindowSize(tb->window, tw, th);
    SDL_SetWindowPosition(tb->window, tx, ty);

    if (SDL_GetWindowFlags(tb->window) & SDL_WINDOW_HIDDEN) {
        sc_sdl_show_window(tb->window);
    }

    // Keep popups aligned
    if (tb->opacity_window) {
        SDL_FRect btn;
        get_button_rect(th, SC_TB_OPACITY, &btn);
        SDL_SetWindowPosition(tb->opacity_window,
                              tx - SC_TB_OPACITY_W - 6,
                              ty + (int) btn.y - 4);
    }
    if (tb->info_window) {
        int iy = ty + (th - SC_TB_INFO_H) / 2;
        if (iy < ty) {
            iy = ty;
        }
        SDL_SetWindowPosition(tb->info_window, tx - SC_TB_INFO_W - 6, iy);
    }
}

void
sc_toolbar_render(struct sc_toolbar *tb) {
    if (!tb || !tb->enabled || !tb->window || !tb->renderer) {
        return;
    }

    sc_toolbar_sync(tb);

    int tw, th;
    SDL_GetWindowSize(tb->window, &tw, &th);

    float scale = SDL_GetWindowPixelDensity(tb->window);
    if (scale == 0) {
        scale = 1.0f;
    }
    SDL_SetRenderScale(tb->renderer, scale, scale);

    SDL_SetRenderDrawColor(tb->renderer, 245, 245, 245, 255);
    SDL_RenderClear(tb->renderer);

    SDL_SetRenderDrawColor(tb->renderer, 210, 210, 210, 255);
    SDL_RenderLine(tb->renderer, 0, 0, 0, (float) th);

    for (int i = 0; i < SC_TOOLBAR_BTN_COUNT; ++i) {
        SDL_FRect btn;
        get_button_rect(th, i, &btn);

        bool active = (i == SC_TB_RECORD && tb->recording)
                   || (i == SC_TB_PRIVACY && tb->privacy_mode)
                   || (i == SC_TB_PIN && tb->always_on_top)
                   || (i == SC_TB_OPACITY && tb->show_opacity_slider)
                   || (i == SC_TB_INFO && tb->show_info_panel);

        if (i == tb->hover_index || i == tb->pressed_index || active) {
            SDL_SetRenderDrawColor(tb->renderer,
                                   active ? 255 : 230,
                                   active ? 230 : 230,
                                   active ? 230 : 230, 255);
            SDL_FRect bg = {2, btn.y - 2, SC_TOOLBAR_WIDTH - 4, btn.h + 4};
            SDL_RenderFillRect(tb->renderer, &bg);
        }

        if (tb->icons[i]) {
            float icon = SC_TB_ICON_SIZE;
            if (icon > btn.w) {
                icon = btn.w;
            }
            SDL_FRect dst = {
                btn.x + (btn.w - icon) / 2.0f,
                btn.y + (btn.h - icon) / 2.0f,
                icon,
                icon,
            };
            if (active && i == SC_TB_RECORD) {
                SDL_SetTextureColorMod(tb->icons[i], 220, 40, 40);
            } else {
                SDL_SetTextureColorMod(tb->icons[i], 66, 66, 66);
            }
            SDL_RenderTexture(tb->renderer, tb->icons[i], NULL, &dst);
        }

        if (i == SC_TB_POWER) {
            float y = btn.y + btn.h + 4;
            SDL_SetRenderDrawColor(tb->renderer, 200, 200, 200, 255);
            SDL_RenderLine(tb->renderer, 10, y, SC_TOOLBAR_WIDTH - 10, y);
        }
    }

    SDL_RenderPresent(tb->renderer);

    render_opacity_popup(tb);
    render_info_popup(tb);
}

bool
sc_toolbar_handle_event(struct sc_toolbar *tb, const SDL_Event *event) {
    if (!tb || !tb->enabled || !tb->window) {
        return false;
    }

    SDL_WindowID tb_id = SDL_GetWindowID(tb->window);
    SDL_WindowID opacity_id =
        tb->opacity_window ? SDL_GetWindowID(tb->opacity_window) : 0;
    SDL_WindowID info_id =
        tb->info_window ? SDL_GetWindowID(tb->info_window) : 0;

    // Keep docked / stacking in sync with the main window
    if (tb->screen && tb->screen->window) {
        SDL_WindowID main_id = SDL_GetWindowID(tb->screen->window);
        if (event->window.windowID == main_id) {
            switch (event->type) {
                case SDL_EVENT_WINDOW_MOVED:
                case SDL_EVENT_WINDOW_RESIZED:
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
                case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
                    sc_toolbar_sync(tb);
                    sc_toolbar_render(tb);
                    break;
                case SDL_EVENT_WINDOW_FOCUS_GAINED:
                    // Raise toolbar with the main window (no always-on-top)
                    if (tb->window && !tb->always_on_top) {
                        SDL_RaiseWindow(tb->window);
                    }
                    break;
                case SDL_EVENT_WINDOW_FOCUS_LOST:
                    // Nothing special: without ALWAYS_ON_TOP the OS stacks
                    // the parented toolbar with the main window.
                    break;
                default:
                    break;
            }
        }
    }

    switch (event->type) {
        case SDL_EVENT_MOUSE_MOTION: {
            SDL_WindowID wid = event->motion.windowID;
            if (wid == opacity_id && tb->opacity_dragging) {
                float t = (event->motion.x - 12) / (float) (SC_TB_OPACITY_W - 24);
                if (t < 0) t = 0;
                if (t > 1) t = 1;
                tb->opacity = 0.2f + t * 0.8f;
                apply_opacity(tb);
                render_opacity_popup(tb);
                return true;
            }
            if (wid != tb_id) {
                return wid == opacity_id || wid == info_id;
            }
            int tw, th;
            SDL_GetWindowSize(tb->window, &tw, &th);
            (void) tw;
            int prev = tb->hover_index;
            tb->hover_index =
                hit_test_button(th, event->motion.x, event->motion.y);
            if (prev != tb->hover_index) {
                sc_toolbar_render(tb);
            }
            return true;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            if (event->button.button != SDL_BUTTON_LEFT) {
                return false;
            }
            SDL_WindowID wid = event->button.windowID;
            if (wid == opacity_id) {
                float t = (event->button.x - 12)
                        / (float) (SC_TB_OPACITY_W - 24);
                if (t < 0) t = 0;
                if (t > 1) t = 1;
                tb->opacity = 0.2f + t * 0.8f;
                tb->opacity_dragging = true;
                apply_opacity(tb);
                render_opacity_popup(tb);
                return true;
            }
            if (wid == info_id) {
                return true;
            }
            if (wid != tb_id) {
                // Click outside closes popups
                if (tb->show_opacity_slider || tb->show_info_panel) {
                    close_opacity_popup(tb);
                    close_info_popup(tb);
                    sc_toolbar_render(tb);
                }
                return false;
            }
            int tw, th;
            SDL_GetWindowSize(tb->window, &tw, &th);
            (void) tw;
            tb->pressed_index =
                hit_test_button(th, event->button.x, event->button.y);
            sc_toolbar_render(tb);
            return true;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            if (event->button.button != SDL_BUTTON_LEFT) {
                return false;
            }
            if (tb->opacity_dragging) {
                tb->opacity_dragging = false;
                return true;
            }
            SDL_WindowID wid = event->button.windowID;
            if (wid != tb_id) {
                return wid == opacity_id || wid == info_id;
            }
            int pressed = tb->pressed_index;
            tb->pressed_index = -1;
            int tw, th;
            SDL_GetWindowSize(tb->window, &tw, &th);
            (void) tw;
            int idx = hit_test_button(th, event->button.x, event->button.y);
            if (pressed >= 0 && idx == pressed) {
                activate_button(tb, idx);
            } else {
                sc_toolbar_render(tb);
            }
            return true;
        }
        default:
            break;
    }

    return false;
}
