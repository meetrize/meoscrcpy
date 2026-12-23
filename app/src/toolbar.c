#include "toolbar.h"

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef _WIN32
# include <winsock2.h>
#else
# include <arpa/inet.h>
# include <netinet/in.h>
# include <sys/socket.h>
#endif

#include <SDL3_ttf/SDL_ttf.h>
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>

#include "android/input.h"
#include "android/keycodes.h"
#include "adb/adb.h"
#include "adb/adb_device.h"
#include "config.h"
#include "control_msg.h"
#include "custom_button_ui.h"
#include "custom_buttons.h"
#include "device_msg.h"
#include "events.h"
#include "screen.h"
#include "ui/api_imgui.h"
#include "ui/settings_imgui.h"
#include "util/env.h"
#include "util/file.h"
#include "util/intr.h"
#include "util/log.h"
#include "util/process.h"
#include "util/sdl.h"
#include "util/str.h"
#include "util/tick.h"

#ifdef __APPLE__
# include "sys/macos/app_icon.h"
#endif

enum sc_toolbar_action {
    SC_TB_COLLAPSE = 0,
    SC_TB_SCREENSHOT,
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
    SC_TB_SETTINGS,
    SC_TB_DEVICES,
    SC_TB_AI,
    SC_TB_LOCATION,
    SC_TB_API,
    SC_TB_ADD,
};

// Fixed actions excluding ADD (ADD is drawn after custom buttons)
#define SC_TB_FIXED_BEFORE_CUSTOM SC_TB_ADD

static const char *const ICON_FILES[SC_TOOLBAR_BTN_COUNT] = {
    "toolbar/collapse.png",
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
    "toolbar/settings.png",
    "toolbar/devices.png",
    "toolbar/ai.png",
    "toolbar/location.png",
    "toolbar/api.png",
    "toolbar/add.png",
};

static const char *const PHONE_ICON_FILES[SC_PHONE_ICON_COUNT] = {
    "phone_icons/default.png",
    "phone_icons/android.png",
    "phone_icons/iphone.png",
    "phone_icons/smartphone.png",
    "phone_icons/tablet.png",
    "phone_icons/devices.png",
    "phone_icons/phonelink.png",
};

static const char *const PHONE_ICON_LABELS[SC_PHONE_ICON_COUNT] = {
    "默认",
    "Android",
    "iPhone",
    "手机",
    "平板",
    "多设备",
    "互联",
};

#define SC_TB_ICON_SIZE 18
#define SC_TB_SLOT 26
#define SC_TB_PAD_Y 6
#define SC_TB_OPACITY_W 168
#define SC_TB_OPACITY_H 28
#define SC_TB_INFO_W 300
#define SC_TB_INFO_H 340
#define SC_TB_API_W 460
#define SC_TB_API_H 520
#define SC_TB_DEVICES_W 320
#define SC_TB_DEVICES_ROW_H 48
#define SC_TB_DEVICES_PAD 12
#define SC_TB_TOAST_W 460
#define SC_TB_TOAST_H 68
#define SC_TB_TOAST_TTL_MS 2000
#define SC_APP_ICON_SIZE 256
#define SC_CARET_BLINK_MS 530

static int
toolbar_visible_count(const struct sc_toolbar *tb) {
    if (tb->collapsed) {
        return 1;
    }
    // fixed (0..SETTINGS) + customs + ADD
    return SC_TB_FIXED_BEFORE_CUSTOM + (int) tb->custom.count + 1;
}

static int
toolbar_fixed_height(const struct sc_toolbar *tb) {
    // Collapsed: square chip so it can be a fully rounded capsule
    if (tb->collapsed) {
        return SC_TOOLBAR_WIDTH;
    }
    return SC_TB_PAD_Y * 2 + toolbar_visible_count(tb) * SC_TB_SLOT;
}

// Map visual index -> kind. Returns action enum, or -1 for custom (sets
// *custom_index), or -2 invalid.
static int
visual_index_kind(const struct sc_toolbar *tb, int visual,
                  int *custom_index) {
    if (custom_index) {
        *custom_index = -1;
    }
    if (tb->collapsed) {
        return visual == 0 ? SC_TB_COLLAPSE : -2;
    }
    if (visual < 0) {
        return -2;
    }
    if (visual < SC_TB_FIXED_BEFORE_CUSTOM) {
        return visual; // SC_TB_COLLAPSE .. SC_TB_AI
    }
    int custom_start = SC_TB_FIXED_BEFORE_CUSTOM;
    int custom_count = (int) tb->custom.count;
    if (visual < custom_start + custom_count) {
        if (custom_index) {
            *custom_index = visual - custom_start;
        }
        return -1; // custom
    }
    if (visual == custom_start + custom_count) {
        return SC_TB_ADD;
    }
    return -2;
}

// Signed distance to a rounded rectangle centered at (cx,cy).
static float
sd_round_box(float px, float py, float cx, float cy,
             float half_w, float half_h, float radius) {
    float dx = fabsf(px - cx) - (half_w - radius);
    float dy = fabsf(py - cy) - (half_h - radius);
    float ax = fmaxf(dx, 0.0f);
    float ay = fmaxf(dy, 0.0f);
    return hypotf(ax, ay) + fminf(fmaxf(dx, dy), 0.0f) - radius;
}

static float
clampf_aa(float v, float lo, float hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

// Anti-aliased capsule into an RGBA8888 buffer (premultiplied-ish coverage).
static void
rasterize_capsule_rgba(uint8_t *pixels, int w, int h, float radius,
                       float border_w,
                       Uint8 fr, Uint8 fg, Uint8 fb,
                       Uint8 br, Uint8 bg, Uint8 bb) {
    if (!pixels || w <= 0 || h <= 0) {
        return;
    }
    float max_r = fminf((float) w, (float) h) * 0.5f;
    if (radius > max_r) {
        radius = max_r;
    }
    if (border_w < 0.75f) {
        border_w = 0.75f;
    }
    float cx = (float) w * 0.5f;
    float cy = (float) h * 0.5f;
    float hw = (float) w * 0.5f;
    float hh = (float) h * 0.5f;

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            float sd = sd_round_box((float) x + 0.5f, (float) y + 0.5f,
                                    cx, cy, hw, hh, radius);
            // Coverage of outer shape and of the inset fill (border ring)
            float a_outer = clampf_aa(0.5f - sd, 0.0f, 1.0f);
            float a_inner = clampf_aa(0.5f - (sd + border_w), 0.0f, 1.0f);
            float a_border = a_outer - a_inner;

            float rf = fr * a_inner + br * a_border;
            float gf = fg * a_inner + bg * a_border;
            float bf = fb * a_inner + bb * a_border;
            float af = a_outer;

            int i = (y * w + x) * 4;
            pixels[i + 0] = (uint8_t) (rf + 0.5f);
            pixels[i + 1] = (uint8_t) (gf + 0.5f);
            pixels[i + 2] = (uint8_t) (bf + 0.5f);
            pixels[i + 3] = (uint8_t) (af * 255.0f + 0.5f);
        }
    }
}

static SDL_Texture *
create_capsule_texture(SDL_Renderer *renderer, int w, int h, float radius,
                       float border_w,
                       Uint8 fr, Uint8 fg, Uint8 fb,
                       Uint8 br, Uint8 bg, Uint8 bb) {
    if (!renderer || w <= 0 || h <= 0) {
        return NULL;
    }
    size_t nbytes = (size_t) w * (size_t) h * 4;
    uint8_t *pixels = malloc(nbytes);
    if (!pixels) {
        LOG_OOM();
        return NULL;
    }
    rasterize_capsule_rgba(pixels, w, h, radius, border_w,
                           fr, fg, fb, br, bg, bb);

    SDL_Texture *tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
                                         SDL_TEXTUREACCESS_STATIC, w, h);
    if (!tex) {
        free(pixels);
        return NULL;
    }
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    if (!SDL_UpdateTexture(tex, NULL, pixels, w * 4)) {
        SDL_DestroyTexture(tex);
        free(pixels);
        return NULL;
    }
    free(pixels);
    return tex;
}

enum sc_chip_style {
    SC_CHIP_HOVER = 0,
    SC_CHIP_ACTIVE,
    SC_CHIP_RECORD,
    SC_CHIP_COUNT,
};

// Cached main toolbar capsule + hover chips (rebuild when size changes)
static SDL_Texture *g_toolbar_capsule_tex;
static int g_toolbar_capsule_w;
static int g_toolbar_capsule_h;
static SDL_Texture *g_chip_tex[SC_CHIP_COUNT];
static int g_chip_w;
static int g_chip_h;

static void
toolbar_capsule_cache_clear(void) {
    if (g_toolbar_capsule_tex) {
        SDL_DestroyTexture(g_toolbar_capsule_tex);
        g_toolbar_capsule_tex = NULL;
    }
    g_toolbar_capsule_w = 0;
    g_toolbar_capsule_h = 0;
    for (int i = 0; i < SC_CHIP_COUNT; ++i) {
        if (g_chip_tex[i]) {
            SDL_DestroyTexture(g_chip_tex[i]);
            g_chip_tex[i] = NULL;
        }
    }
    g_chip_w = 0;
    g_chip_h = 0;
}

static void
ensure_chip_textures(SDL_Renderer *r, int logical_w, int logical_h,
                     float scale) {
    if (scale < 1.0f) {
        scale = 1.0f;
    }
    int pw = (int) ceilf((float) logical_w * scale);
    int ph = (int) ceilf((float) logical_h * scale);
    if (g_chip_tex[0] && g_chip_w == pw && g_chip_h == ph) {
        return;
    }
    for (int i = 0; i < SC_CHIP_COUNT; ++i) {
        if (g_chip_tex[i]) {
            SDL_DestroyTexture(g_chip_tex[i]);
            g_chip_tex[i] = NULL;
        }
    }
    float radius = fminf((float) pw, (float) ph) * 0.5f;
    float border = 1.0f * scale;
    g_chip_tex[SC_CHIP_HOVER] =
        create_capsule_texture(r, pw, ph, radius, border,
                               236, 240, 245, 210, 216, 224);
    g_chip_tex[SC_CHIP_ACTIVE] =
        create_capsule_texture(r, pw, ph, radius, border,
                               232, 238, 246, 200, 210, 224);
    g_chip_tex[SC_CHIP_RECORD] =
        create_capsule_texture(r, pw, ph, radius, border,
                               255, 236, 236, 240, 200, 200);
    g_chip_w = pw;
    g_chip_h = ph;
}

static void
draw_chip_aa(SDL_Renderer *r, SDL_FRect rect, enum sc_chip_style style,
             float scale) {
    int lw = (int) ceilf(rect.w);
    int lh = (int) ceilf(rect.h);
    ensure_chip_textures(r, lw, lh, scale);
    SDL_Texture *tex = g_chip_tex[style];
    if (!tex) {
        return;
    }
    SDL_RenderTexture(r, tex, NULL, &rect);
}

static void
draw_toolbar_capsule_cached(SDL_Renderer *r, int tw, int th, float scale) {
    if (scale < 1.0f) {
        scale = 1.0f;
    }
    int pw = (int) ceilf((float) tw * scale);
    int ph = (int) ceilf((float) th * scale);
    if (!g_toolbar_capsule_tex
            || g_toolbar_capsule_w != pw
            || g_toolbar_capsule_h != ph) {
        toolbar_capsule_cache_clear();
        float radius = fminf((float) pw, (float) ph) * 0.5f;
        g_toolbar_capsule_tex =
            create_capsule_texture(r, pw, ph, radius, 1.25f * scale,
                                   250, 251, 252,
                                   205, 210, 218);
        g_toolbar_capsule_w = pw;
        g_toolbar_capsule_h = ph;
    }
    if (!g_toolbar_capsule_tex) {
        return;
    }
    SDL_FRect dst = {0, 0, (float) tw, (float) th};
    SDL_RenderTexture(r, g_toolbar_capsule_tex, NULL, &dst);
}

static char *resolve_icon_path(const char *relative);
static void close_opacity_popup(struct sc_toolbar *tb);
static void close_info_popup(struct sc_toolbar *tb);
static void close_settings_popup(struct sc_toolbar *tb);
static void close_devices_popup(struct sc_toolbar *tb);
static void close_api_popup(struct sc_toolbar *tb);
static void open_api_popup(struct sc_toolbar *tb);
static void render_api_popup(struct sc_toolbar *tb);
static void close_toast(struct sc_toolbar *tb);
static void open_devices_popup(struct sc_toolbar *tb);
static void render_devices_popup(struct sc_toolbar *tb);
static void refresh_devices_list(struct sc_toolbar *tb);
static void connect_selected_device(struct sc_toolbar *tb, int index);
static uint32_t popup_window_flags(struct sc_toolbar *tb);
static void popup_initial_position(struct sc_toolbar *tb, int popup_w,
                                   int popup_h, int *out_x, int *out_y);
static void open_screenshot_toast(struct sc_toolbar *tb, const char *path);
static void render_toast(struct sc_toolbar *tb);
static SDL_FRect toast_open_button_rect(void);
static SDL_FRect toast_close_button_rect(void);
static void popup_initial_position(struct sc_toolbar *tb, int popup_w,
                                   int popup_h, int *out_x, int *out_y);
static void render_text_line(struct sc_toolbar *tb, SDL_Renderer *renderer,
                             const char *text, float x, float y,
                             SDL_Color color);
static SDL_Texture *load_icon_texture(SDL_Renderer *renderer,
                                      const char *relative);
static SDL_Texture *load_icon_file(SDL_Renderer *renderer, const char *path);
static void start_custom_button(struct sc_toolbar *tb, int custom_index);
static void inject_touch_at(struct sc_toolbar *tb, float x_norm, float y_norm,
                            bool down);
static void macro_playback_tick(struct sc_toolbar *tb, uint32_t now);
static void render_settings_popup(struct sc_toolbar *tb);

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

// Convert the latest decoded video frame to an RGB surface.
// Never use SDL_RenderReadPixels / adb screencap — both can tear down the
// Metal/video session or the ADB tunnel on macOS.
static SDL_Surface *
surface_from_video_frame(const AVFrame *frame) {
    if (!frame || !frame->data[0] || frame->width <= 0 || frame->height <= 0) {
        return NULL;
    }

    enum AVPixelFormat src_fmt = (enum AVPixelFormat) frame->format;
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(src_fmt);
    if (!desc || (desc->flags & AV_PIX_FMT_FLAG_HWACCEL)) {
        LOGW("Screenshot: frame is hardware-backed, cannot convert");
        return NULL;
    }
    if (src_fmt == AV_PIX_FMT_YUVJ420P) {
        src_fmt = AV_PIX_FMT_YUV420P;
    } else if (src_fmt == AV_PIX_FMT_YUVJ422P) {
        src_fmt = AV_PIX_FMT_YUV422P;
    } else if (src_fmt == AV_PIX_FMT_YUVJ444P) {
        src_fmt = AV_PIX_FMT_YUV444P;
    }

    SDL_Surface *surf =
        SDL_CreateSurface(frame->width, frame->height, SDL_PIXELFORMAT_RGB24);
    if (!surf) {
        LOGE("Screenshot: CreateSurface failed: %s", SDL_GetError());
        return NULL;
    }

    struct SwsContext *sws =
        sws_getContext(frame->width, frame->height, src_fmt, frame->width,
                       frame->height, AV_PIX_FMT_RGB24, SWS_BILINEAR, NULL,
                       NULL, NULL);
    if (!sws) {
        LOGE("Screenshot: sws_getContext failed");
        SDL_DestroySurface(surf);
        return NULL;
    }

    uint8_t *dst_data[4] = {surf->pixels, NULL, NULL, NULL};
    int dst_linesize[4] = {surf->pitch, 0, 0, 0};
    sws_scale(sws, (const uint8_t *const *) frame->data, frame->linesize, 0,
              frame->height, dst_data, dst_linesize);
    sws_freeContext(sws);
    return surf;
}

static void
screenshot_capture_and_toast(struct sc_toolbar *tb) {
    if (!tb->screen || !tb->screen->frame) {
        LOGW("Screenshot: no decoded frame yet");
        return;
    }

    char *path = make_timestamped_path("scrcpy", "png");
    if (!path) {
        LOG_OOM();
        return;
    }

    SDL_Surface *surf = surface_from_video_frame(tb->screen->frame);
    if (!surf) {
        LOGE("Screenshot: could not convert video frame");
        free(path);
        return;
    }

    bool saved = SDL_SavePNG(surf, path);
    if (!saved) {
        char *fallback = make_timestamped_path_fallback_home("scrcpy", "png");
        if (fallback) {
            free(path);
            path = fallback;
            saved = SDL_SavePNG(surf, path);
        }
    }
    SDL_DestroySurface(surf);

    if (!saved) {
        LOGE("Screenshot: could not save PNG: %s", SDL_GetError());
        free(path);
        return;
    }

    LOGI("Screenshot saved: %s", path);
    // Defer toast window creation to the next flush — creating an SDL window
    // in the same turn as a heavy encode can still stress the session.
    snprintf(tb->toast_path, sizeof(tb->toast_path), "%s", path);
    tb->pending_toast = true;
    free(path);
}

static void
action_screenshot(struct sc_toolbar *tb) {
    // Always defer — never capture or create windows from the click handler.
    tb->pending_screenshot = true;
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

static char *
path_dirname_inplace(char *path) {
    char *slash = strrchr(path, '/');
    if (!slash) {
        // Relative single component (e.g. "x") → parent is cwd
        path[0] = '.';
        path[1] = '\0';
        return path;
    }
    if (slash == path) {
        // "/" only
        path[1] = '\0';
        return path;
    }
    *slash = '\0';
    return path;
}

static char *
make_absolute_path(const char *path) {
    if (!path || !path[0]) {
        return NULL;
    }
    if (path[0] == '/') {
        return strdup(path);
    }
    char cwd[4096];
    if (!getcwd(cwd, sizeof(cwd))) {
        return strdup(path);
    }
    char *out = NULL;
    if (asprintf(&out, "%s/%s", cwd, path) < 0) {
        return NULL;
    }
    return out;
}

static bool
file_is_executable(const char *path) {
    if (!path) {
        return false;
    }
    return access(path, X_OK) == 0;
}

static char *
resolve_ai_script(const char *name) {
    char *env = sc_get_env("SCRCPY_AI_AGENT_DIR");
    if (env && env[0]) {
        char *abs = make_absolute_path(env);
        free(env);
        if (!abs) {
            return NULL;
        }
        char *script = NULL;
        if (asprintf(&script, "%s/%s", abs, name) < 0) {
            free(abs);
            return NULL;
        }
        free(abs);
        return script;
    }

    // From SCRCPY_SERVER_PATH=.../build/server/scrcpy-server
    // → project_root/ai-agent/<name>  (up 3 levels from the file)
    char *server = sc_get_env("SCRCPY_SERVER_PATH");
    if (server && server[0]) {
        char *p = make_absolute_path(server);
        free(server);
        if (!p) {
            return NULL;
        }
        path_dirname_inplace(p); // .../server
        path_dirname_inplace(p); // .../build (e.g. x)
        path_dirname_inplace(p); // project root
        char *script = NULL;
        if (asprintf(&script, "%s/ai-agent/%s", p, name) < 0) {
            free(p);
            return NULL;
        }
        free(p);
        return script;
    }

    char fallback[512];
    snprintf(fallback, sizeof(fallback), "ai-agent/%s", name);
    char *abs = make_absolute_path(fallback);
    return abs ? abs : strdup(fallback);
}

static void
launch_ai_script(struct sc_toolbar *tb, const char *name, const char *log_name) {
    assert(tb);

    char *script = resolve_ai_script(name);
    if (!script) {
        LOG_OOM();
        return;
    }

    if (!file_is_executable(script)) {
        LOGE("%s not found or not executable: %s\n"
             "Set SCRCPY_AI_AGENT_DIR to the ai-agent directory, or run:\n"
             "  cd ai-agent && ./%s",
             name, script, name);
        free(script);
        return;
    }

    LOGI("Opening %s via %s", name, script);

    // Bind the UI to THIS window's AI Control API (multi-device).
    char api_url[64] = {0};
    if (tb->ai_api_enabled && tb->ai_api_port) {
        snprintf(api_url, sizeof(api_url), "http://127.0.0.1:%u",
                 (unsigned) tb->ai_api_port);
        LOGI("%s target: %s (serial=%s)", name, api_url,
             tb->serial ? tb->serial : "?");
    } else {
        LOGW("AI Control API is not enabled on this window; "
             "the UI may talk to another device");
    }

    // Never wait on the script — it may bootstrap a venv / wait for the
    // WebUI (several seconds). Waiting would freeze the toolbar UI.
    char *agent_dir = strdup(script);
    if (!agent_dir) {
        free(script);
        LOG_OOM();
        return;
    }
    char *slash = strrchr(agent_dir, '/');
    if (slash) {
        *slash = '\0';
    }

    char *cmd = NULL;
    int n;
    if (api_url[0]) {
        n = asprintf(&cmd,
                     "mkdir -p \"%s/runs\" && "
                     "SCRCPY_AI_API_URL=\"%s\" "
                     "/bin/bash \"%s\" >>\"%s/runs/%s\" 2>&1 &",
                     agent_dir, api_url, script, agent_dir, log_name);
    } else {
        n = asprintf(&cmd,
                     "mkdir -p \"%s/runs\" && "
                     "/bin/bash \"%s\" >>\"%s/runs/%s\" 2>&1 &",
                     agent_dir, script, agent_dir, log_name);
    }
    free(script);
    free(agent_dir);
    if (n < 0 || !cmd) {
        LOG_OOM();
        return;
    }

    const char *const argv[] = {"/bin/sh", "-c", cmd, NULL};
    sc_pid pid;
    enum sc_process_result r =
        sc_process_execute(argv, &pid,
                           SC_PROCESS_NO_STDOUT | SC_PROCESS_NO_STDERR);
    free(cmd);
    if (r != SC_PROCESS_SUCCESS) {
        LOGE("Could not start %s. "
             "Set SCRCPY_AI_AGENT_DIR or run: cd ai-agent && ./%s",
             name, name);
        return;
    }
    // Only waits for /bin/sh (exits immediately after backgrounding).
    sc_process_close(pid);
    (void) tb;
}

static void
action_ai_assistant(struct sc_toolbar *tb) {
    launch_ai_script(tb, "open_ui.sh", "open_ui-launch.log");
}

static void
action_location(struct sc_toolbar *tb) {
    launch_ai_script(tb, "open_map.sh", "open_map-launch.log");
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
    tb->notification_open = !tb->notification_open;
    if (tb->notification_open) {
        msg.type = SC_CONTROL_MSG_TYPE_EXPAND_NOTIFICATION_PANEL;
        LOGI("Notification panel opened");
    } else {
        msg.type = SC_CONTROL_MSG_TYPE_COLLAPSE_PANELS;
        LOGI("Notification panel closed");
    }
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
    // Opacity slider is a transient borderless control — keep it above
    if (tb->opacity_window) {
        SDL_SetWindowAlwaysOnTop(tb->opacity_window, true);
    }
    if (tb->info_window) {
        SDL_SetWindowAlwaysOnTop(tb->info_window, tb->always_on_top);
    }
    if (tb->api_window) {
        SDL_SetWindowAlwaysOnTop(tb->api_window, tb->always_on_top);
    }
    if (tb->devices_window) {
        SDL_SetWindowAlwaysOnTop(tb->devices_window, tb->always_on_top);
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

void
sc_toolbar_apply_window_title(struct sc_toolbar *tb, const char *title) {
    if (!title || !*title || !tb->screen || !tb->screen->window) {
        return;
    }
    snprintf(tb->custom_title, sizeof(tb->custom_title), "%s", title);
    SDL_SetWindowTitle(tb->screen->window, tb->custom_title);
    LOGI("Window title set to: %s", tb->custom_title);
#ifdef __APPLE__
    sc_macos_notify_window_title(tb->screen->window, tb->custom_title);
#endif
}

// Scale a full-color icon (e.g. default.png) to the Dock size.
static SDL_Surface *
scale_app_icon_surface(SDL_Surface *src) {
    if (!src) {
        return NULL;
    }
    SDL_Surface *out =
        SDL_CreateSurface(SC_APP_ICON_SIZE, SC_APP_ICON_SIZE,
                          SDL_PIXELFORMAT_RGBA32);
    if (!out) {
        return NULL;
    }
    Uint32 clear = SDL_MapSurfaceRGBA(out, 0, 0, 0, 0);
    SDL_FillSurfaceRect(out, NULL, clear);
    if (!SDL_BlitSurfaceScaled(src, NULL, out, NULL, SDL_SCALEMODE_LINEAR)) {
        SDL_DestroySurface(out);
        return NULL;
    }
    return out;
}

// Material glyphs are dark-on-transparent and nearly invisible in the Dock
// without a solid plate and inverted (white) silhouette.
static SDL_Surface *
make_glyph_app_icon_surface(SDL_Surface *src) {
    if (!src) {
        return NULL;
    }

    SDL_Surface *out =
        SDL_CreateSurface(SC_APP_ICON_SIZE, SC_APP_ICON_SIZE,
                          SDL_PIXELFORMAT_RGBA32);
    if (!out) {
        return NULL;
    }

    Uint32 bg = SDL_MapSurfaceRGBA(out, 245, 245, 245, 255);
    SDL_FillSurfaceRect(out, NULL, bg);

    SDL_Rect plate = {
        SC_APP_ICON_SIZE / 10,
        SC_APP_ICON_SIZE / 10,
        SC_APP_ICON_SIZE - SC_APP_ICON_SIZE / 5,
        SC_APP_ICON_SIZE - SC_APP_ICON_SIZE / 5,
    };
    Uint32 plate_color = SDL_MapSurfaceRGBA(out, 66, 133, 244, 255);
    SDL_FillSurfaceRect(out, &plate, plate_color);

    int pad = SC_APP_ICON_SIZE / 5;
    SDL_Rect dst = {
        pad,
        pad,
        SC_APP_ICON_SIZE - 2 * pad,
        SC_APP_ICON_SIZE - 2 * pad,
    };

    SDL_Surface *scaled =
        SDL_CreateSurface(dst.w, dst.h, SDL_PIXELFORMAT_RGBA32);
    if (!scaled) {
        return out;
    }
    if (!SDL_BlitSurfaceScaled(src, NULL, scaled, NULL,
                               SDL_SCALEMODE_LINEAR)) {
        SDL_DestroySurface(scaled);
        return out;
    }

    if (SDL_LockSurface(scaled)) {
        Uint8 *pixels = (Uint8 *) scaled->pixels;
        for (int y = 0; y < scaled->h; ++y) {
            Uint8 *row = pixels + y * scaled->pitch;
            for (int x = 0; x < scaled->w; ++x) {
                Uint8 *p = row + x * 4;
                if (p[3] > 32) {
                    p[0] = 255;
                    p[1] = 255;
                    p[2] = 255;
                }
            }
        }
        SDL_UnlockSurface(scaled);
    }

    SDL_BlitSurface(scaled, NULL, out, &dst);
    SDL_DestroySurface(scaled);
    return out;
}

static void
apply_phone_icon(struct sc_toolbar *tb, int index) {
    if (index < 0 || index >= SC_PHONE_ICON_COUNT || !tb->screen
            || !tb->screen->window) {
        return;
    }
    char *path = resolve_icon_path(PHONE_ICON_FILES[index]);
    if (!path) {
        return;
    }
    SDL_Surface *surf = SDL_LoadPNG(path);
    free(path);
    if (!surf) {
        LOGW("Could not load phone icon: %s", SDL_GetError());
        return;
    }

    // index 0 is the full-color default logo; the rest are Material glyphs
    SDL_Surface *icon = (index == 0) ? scale_app_icon_surface(surf)
                                     : make_glyph_app_icon_surface(surf);
    SDL_DestroySurface(surf);
    if (!icon) {
        LOGW("Could not prepare phone icon surface");
        return;
    }

    if (!SDL_SetWindowIcon(tb->screen->window, icon)) {
        LOGW("Could not set window icon: %s", SDL_GetError());
    }
    if (tb->window) {
        SDL_SetWindowIcon(tb->window, icon);
    }

#ifdef __APPLE__
    if (!sc_macos_set_app_icon_from_surface(icon, tb->screen->window)) {
        LOGW("Could not set macOS Dock icon");
    } else {
        LOGI("macOS Dock icon updated: %s", PHONE_ICON_LABELS[index]);
    }
#endif

    tb->selected_phone_icon = index;
    LOGI("Window icon set to: %s", PHONE_ICON_LABELS[index]);
    SDL_DestroySurface(icon);
}

void
sc_toolbar_apply_phone_icon(struct sc_toolbar *tb, int index) {
    apply_phone_icon(tb, index);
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
load_icon_file(SDL_Renderer *renderer, const char *path) {
    if (!path || !path[0]) {
        return NULL;
    }
    SDL_Surface *surf = SDL_LoadPNG(path);
    if (!surf) {
        LOGW("Could not load icon file %s: %s", path, SDL_GetError());
        return NULL;
    }
    SDL_Texture *tex = SDL_CreateTextureFromSurface(renderer, surf);
    SDL_DestroySurface(surf);
    if (!tex) {
        LOGW("Could not create icon texture: %s", SDL_GetError());
        return NULL;
    }
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
    return tex;
}

static SDL_Texture *
load_icon_texture(SDL_Renderer *renderer, const char *relative) {
    char *path = resolve_icon_path(relative);
    if (!path) {
        return NULL;
    }

    SDL_Texture *tex = load_icon_file(renderer, path);
    free(path);
    return tex;
}

SDL_Texture *
sc_toolbar_load_icon_texture(SDL_Renderer *renderer, const char *relative) {
    return load_icon_texture(renderer, relative);
}

SDL_Texture *
sc_toolbar_load_icon_file(SDL_Renderer *renderer, const char *path) {
    // Absolute path, or fall back to relative resolve
    if (path && (path[0] == '/' || (path[0] && path[1] == ':'))) {
        return load_icon_file(renderer, path);
    }
    return load_icon_texture(renderer, path);
}

void
sc_toolbar_popup_initial_position(struct sc_toolbar *tb, int popup_w,
                                  int popup_h, int *out_x, int *out_y) {
    popup_initial_position(tb, popup_w, popup_h, out_x, out_y);
}

void
sc_toolbar_render_text_line(struct sc_toolbar *tb, SDL_Renderer *renderer,
                            const char *text, float x, float y,
                            SDL_Color color) {
    render_text_line(tb, renderer, text, x, y, color);
}

void
sc_toolbar_reload_custom_icons(struct sc_toolbar *tb) {
    if (!tb || !tb->renderer) {
        return;
    }
    for (int i = 0; i < SC_CUSTOM_BUTTON_MAX; ++i) {
        if (tb->custom_icons[i]) {
            SDL_DestroyTexture(tb->custom_icons[i]);
            tb->custom_icons[i] = NULL;
        }
    }
    for (size_t i = 0; i < tb->custom.count; ++i) {
        const struct sc_custom_button *btn = &tb->custom.buttons[i];
        if (btn->icon_path[0]) {
            tb->custom_icons[i] =
                sc_toolbar_load_icon_file(tb->renderer, btn->icon_path);
        }
        if (!tb->custom_icons[i]) {
            tb->custom_icons[i] =
                load_icon_texture(tb->renderer, "toolbar/add.png");
        }
    }
}

static void
inject_touch_at(struct sc_toolbar *tb, float x_norm, float y_norm, bool down) {
    if (!tb->controller || !tb->screen) {
        return;
    }
    struct sc_size size = tb->screen->frame_size;
    if (!size.width || !size.height) {
        return;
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

    struct sc_control_msg msg;
    msg.type = SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT;
    msg.inject_touch_event.action =
        down ? AMOTION_EVENT_ACTION_DOWN : AMOTION_EVENT_ACTION_UP;
    msg.inject_touch_event.pointer_id = SC_POINTER_ID_GENERIC_FINGER;
    msg.inject_touch_event.position.screen_size = size;
    msg.inject_touch_event.position.point.x =
        (int32_t) (x_norm * (float) size.width);
    msg.inject_touch_event.position.point.y =
        (int32_t) (y_norm * (float) size.height);
    msg.inject_touch_event.pressure = down ? 1.0f : 0.0f;
    msg.inject_touch_event.action_button = 0;
    msg.inject_touch_event.buttons = 0;
    push_control(tb, &msg);
}

static void
stop_macro_playback(struct sc_toolbar *tb) {
    struct sc_macro_playback *pb = &tb->macro_play;
    if (pb->phase == SC_MACRO_PLAY_IDLE) {
        return;
    }
    // If a finger is currently down, release it to avoid a stuck touch.
    if (pb->phase == SC_MACRO_PLAY_UP) {
        inject_touch_at(tb, pb->pending_x, pb->pending_y, false);
    }
    pb->phase = SC_MACRO_PLAY_IDLE;
    pb->button_index = -1;
    pb->step_index = 0;
    LOGI("Custom button macro stopped");
}

static void
start_custom_button(struct sc_toolbar *tb, int custom_index) {
    if (custom_index < 0
            || (size_t) custom_index >= tb->custom.count) {
        return;
    }

    // Clicking the active button again stops the running macro.
    if (tb->macro_play.phase != SC_MACRO_PLAY_IDLE
            && tb->macro_play.button_index == custom_index) {
        stop_macro_playback(tb);
        return;
    }

    // Starting another button cancels the current macro first.
    if (tb->macro_play.phase != SC_MACRO_PLAY_IDLE) {
        stop_macro_playback(tb);
    }

    if (!tb->controller) {
        LOGW("Cannot start app: no controller");
        return;
    }

    const struct sc_custom_button *btn = &tb->custom.buttons[custom_index];
    char *name = strdup(btn->package);
    if (!name) {
        LOG_OOM();
        return;
    }

    struct sc_control_msg msg;
    msg.type = SC_CONTROL_MSG_TYPE_START_APP;
    msg.start_app.name = name;
    if (!sc_controller_push_msg(tb->controller, &msg)) {
        LOGW("Could not start app '%s'", name);
        free(name);
        return;
    }

    LOGI("Custom button: starting %s (%s)", btn->label, btn->package);

    tb->macro_play.phase = SC_MACRO_PLAY_WAIT_LAUNCH;
    tb->macro_play.button_index = custom_index;
    tb->macro_play.step_index = 0;
    tb->macro_play.next_at_ms =
        (uint32_t) SC_TICK_TO_MS(sc_tick_now()) + btn->launch_wait_ms;
}

static void
macro_playback_tick(struct sc_toolbar *tb, uint32_t now) {
    struct sc_macro_playback *pb = &tb->macro_play;
    if (pb->phase == SC_MACRO_PLAY_IDLE) {
        return;
    }
    if (now < pb->next_at_ms) {
        return;
    }

    if (pb->button_index < 0
            || (size_t) pb->button_index >= tb->custom.count) {
        pb->phase = SC_MACRO_PLAY_IDLE;
        return;
    }
    const struct sc_custom_button *btn =
        &tb->custom.buttons[pb->button_index];

    if (pb->phase == SC_MACRO_PLAY_WAIT_LAUNCH) {
        if (btn->step_count == 0) {
            pb->phase = SC_MACRO_PLAY_IDLE;
            return;
        }
        pb->step_index = 0;
        pb->phase = SC_MACRO_PLAY_WAIT_STEP;
        pb->next_at_ms = now + btn->steps[0].delay_ms;
        if (now < pb->next_at_ms) {
            return;
        }
    }

    if (pb->phase == SC_MACRO_PLAY_WAIT_STEP) {
        if (pb->step_index >= btn->step_count) {
            pb->phase = SC_MACRO_PLAY_IDLE;
            return;
        }
        pb->pending_x = btn->steps[pb->step_index].x_norm;
        pb->pending_y = btn->steps[pb->step_index].y_norm;
        inject_touch_at(tb, pb->pending_x, pb->pending_y, true);
        pb->phase = SC_MACRO_PLAY_UP;
        pb->next_at_ms = now + 40; // brief down duration
        return;
    }

    if (pb->phase == SC_MACRO_PLAY_UP) {
        inject_touch_at(tb, pb->pending_x, pb->pending_y, false);
        pb->step_index++;
        if (pb->step_index >= btn->step_count) {
            pb->phase = SC_MACRO_PLAY_IDLE;
            LOGI("Custom button macro finished");
            return;
        }
        pb->phase = SC_MACRO_PLAY_WAIT_STEP;
        pb->next_at_ms = now + btn->steps[pb->step_index].delay_ms;
        return;
    }

    pb->phase = SC_MACRO_PLAY_IDLE;
}

static void
get_button_rect(const struct sc_toolbar *tb, int index, SDL_FRect *rect) {
    float size = (float) SC_TB_ICON_SIZE + 6.0f;
    if (size > (float) SC_TB_SLOT - 2.0f) {
        size = (float) SC_TB_SLOT - 2.0f;
    }
    rect->w = size;
    rect->h = size;
    rect->x = (SC_TOOLBAR_WIDTH - size) / 2.0f;
    if (tb->collapsed) {
        // Center the single fold button inside the square chip
        rect->y = ((float) SC_TOOLBAR_WIDTH - size) / 2.0f;
    } else {
        rect->y = (float) SC_TB_PAD_Y + (float) index * (float) SC_TB_SLOT
                + ((float) SC_TB_SLOT - size) / 2.0f;
    }
}

static int
hit_test_button(const struct sc_toolbar *tb, float x, float y) {
    int count = toolbar_visible_count(tb);
    for (int i = 0; i < count; ++i) {
        SDL_FRect r;
        get_button_rect(tb, i, &r);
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
close_api_popup(struct sc_toolbar *tb) {
    sc_api_imgui_close(tb);
}

static void
close_devices_popup(struct sc_toolbar *tb) {
    if (tb->devices_renderer) {
        SDL_DestroyRenderer(tb->devices_renderer);
        tb->devices_renderer = NULL;
    }
    if (tb->devices_window) {
        SDL_DestroyWindow(tb->devices_window);
        tb->devices_window = NULL;
    }
    tb->show_devices_panel = false;
    tb->devices_hover = -1;
}

static int
devices_popup_height(const struct sc_toolbar *tb) {
    int rows = tb->devices_count > 0 ? tb->devices_count : 1;
    int h = SC_TB_DEVICES_PAD + 28 + rows * SC_TB_DEVICES_ROW_H
          + SC_TB_DEVICES_PAD + 28;
    if (h < 120) {
        h = 120;
    }
    if (h > 520) {
        h = 520;
    }
    return h;
}

static int
devices_hit_row(const struct sc_toolbar *tb, float x, float y) {
    if (x < SC_TB_DEVICES_PAD
            || x >= SC_TB_DEVICES_W - SC_TB_DEVICES_PAD) {
        return -1;
    }
    float top = (float) SC_TB_DEVICES_PAD + 28.0f;
    if (y < top) {
        return -1;
    }
    int row = (int) ((y - top) / (float) SC_TB_DEVICES_ROW_H);
    if (row < 0 || row >= tb->devices_count) {
        return -1;
    }
    return row;
}

static void
refresh_devices_list(struct sc_toolbar *tb) {
    tb->devices_count = 0;
    tb->devices_hover = -1;

    struct sc_intr intr;
    if (!sc_intr_init(&intr)) {
        LOGW("Could not init interruptor for adb devices");
        return;
    }

    struct sc_vec_adb_devices vec = SC_VECTOR_INITIALIZER;
    bool ok = sc_adb_list_devices(&intr, 0, &vec);
    sc_intr_destroy(&intr);
    if (!ok) {
        LOGW("Could not list adb devices");
        sc_adb_devices_destroy(&vec);
        return;
    }

    for (size_t i = 0; i < vec.size && tb->devices_count < SC_TB_DEVICES_MAX;
         ++i) {
        const struct sc_adb_device *d = &vec.data[i];
        if (!d->serial || !d->serial[0]) {
            continue;
        }
        int idx = tb->devices_count++;
        snprintf(tb->devices[idx].serial, sizeof(tb->devices[idx].serial),
                 "%s", d->serial);
        snprintf(tb->devices[idx].model, sizeof(tb->devices[idx].model), "%s",
                 d->model && d->model[0] ? d->model : "未知型号");
        snprintf(tb->devices[idx].state, sizeof(tb->devices[idx].state), "%s",
                 d->state && d->state[0] ? d->state : "?");
        tb->devices[idx].current =
            tb->serial && !strcmp(tb->serial, d->serial);
        tb->devices[idx].connectable =
            d->state && !strcmp(d->state, "device");
    }

    sc_adb_devices_destroy(&vec);
}

static uint16_t
find_free_ai_api_port(void) {
    // Stay clear of scrcpy adb tunnel ports (27183-27199) and the primary
    // AI default (27184). Probe without SO_REUSEADDR so "free" means free.
    for (uint16_t port = 28000; port < 28200; ++port) {
        int fd = (int) socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            break;
        }
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int rc = bind(fd, (struct sockaddr *) &addr, sizeof(addr));
        close(fd);
        if (rc == 0) {
            return port;
        }
    }
    return 28000;
}

static void
connect_selected_device(struct sc_toolbar *tb, int index) {
    if (index < 0 || index >= tb->devices_count) {
        return;
    }
    const char *serial = tb->devices[index].serial;
    if (!serial[0]) {
        return;
    }
    if (tb->devices[index].current) {
        LOGI("Device %s is already connected in this window", serial);
        return;
    }
    if (!tb->devices[index].connectable) {
        LOGW("Device %s is not ready (state=%s)", serial,
             tb->devices[index].state);
        return;
    }

    char *exe = sc_file_get_executable_path();
    if (!exe) {
        LOGE("Could not resolve scrcpy executable path");
        return;
    }

    char title[128];
    if (tb->devices[index].model[0]
            && strcmp(tb->devices[index].model, "未知型号") != 0) {
        snprintf(title, sizeof(title), "%s", tb->devices[index].model);
    } else {
        snprintf(title, sizeof(title), "%s", serial);
    }
    // Strip characters that would break the shell command quoting.
    for (char *p = title; *p; ++p) {
        if (*p == '"' || *p == '`' || *p == '$' || *p == '\\') {
            *p = ' ';
        }
    }

    // Each window gets its own AI Control API port so WebUI can bind to it.
    uint16_t ai_port = find_free_ai_api_port();

    // Prefer bundled server next to this executable when packaged.
    char *server_env = sc_get_env("SCRCPY_SERVER_PATH");
    char server_export[1024] = {0};
    if (server_env && server_env[0]) {
        snprintf(server_export, sizeof(server_export),
                 "SCRCPY_SERVER_PATH=\"%s\" ", server_env);
    }
    free(server_env);

    char *icon_env = sc_get_env("SCRCPY_ICON_DIR");
    char icon_export[1024] = {0};
    if (icon_env && icon_env[0]) {
        snprintf(icon_export, sizeof(icon_export),
                 "SCRCPY_ICON_DIR=\"%s\" ", icon_env);
    }
    free(icon_env);

    char *agent_env = sc_get_env("SCRCPY_AI_AGENT_DIR");
    char agent_export[1024] = {0};
    if (agent_env && agent_env[0]) {
        snprintf(agent_export, sizeof(agent_export),
                 "SCRCPY_AI_AGENT_DIR=\"%s\" ", agent_env);
    }
    free(agent_env);

    // Sanitize serial for log filename (wireless ids contain ':').
    char log_tag[96];
    snprintf(log_tag, sizeof(log_tag), "%s", serial);
    for (char *p = log_tag; *p; ++p) {
        if (*p == '/' || *p == ':' || *p == ' ') {
            *p = '_';
        }
    }

    // Launch in the background via a short-lived shell so this window never
    // waits on the new long-lived scrcpy (sc_process_close = waitpid).
    // Keep a log — silently discarding stderr hid previous second-window crashes.
    char *cmd = NULL;
    int n = asprintf(&cmd,
                     "mkdir -p \"$HOME/Library/Logs\" && "
                     "%s%s%s"
                     "\"%s\" -s \"%s\" --window-title=\"%s\" --stay-awake "
                     "--ai-api=127.0.0.1:%u "
                     ">>\"$HOME/Library/Logs/scrcpy-%s.log\" 2>&1 &",
                     server_export, icon_export, agent_export,
                     exe, serial, title, (unsigned) ai_port, log_tag);
    free(exe);
    if (n < 0 || !cmd) {
        LOG_OOM();
        return;
    }

    LOGI("Connecting to device %s via new scrcpy instance (ai-api=:%u)",
         serial, (unsigned) ai_port);
    const char *const argv[] = {"/bin/sh", "-c", cmd, NULL};
    sc_pid pid;
    enum sc_process_result r =
        sc_process_execute(argv, &pid,
                           SC_PROCESS_NO_STDOUT | SC_PROCESS_NO_STDERR);
    free(cmd);
    if (r != SC_PROCESS_SUCCESS) {
        LOGE("Could not start scrcpy for device %s", serial);
        return;
    }
    // Only waits for /bin/sh (exits immediately after backgrounding).
    sc_process_close(pid);
}

static void
open_devices_popup(struct sc_toolbar *tb) {
    close_opacity_popup(tb);
    close_info_popup(tb);
    close_settings_popup(tb);
    close_api_popup(tb);
    refresh_devices_list(tb);

    int h = devices_popup_height(tb);
    if (tb->devices_window) {
        SDL_SetWindowSize(tb->devices_window, SC_TB_DEVICES_W, h);
        SDL_RaiseWindow(tb->devices_window);
        tb->show_devices_panel = true;
        render_devices_popup(tb);
        return;
    }

    int x, y;
    popup_initial_position(tb, SC_TB_DEVICES_W, h, &x, &y);

    tb->devices_window =
        sc_sdl_create_window("设备列表", x, y, SC_TB_DEVICES_W, h,
                             popup_window_flags(tb));
    if (!tb->devices_window) {
        LOGW("Could not create devices popup: %s", SDL_GetError());
        return;
    }
    tb->devices_renderer = SDL_CreateRenderer(tb->devices_window, NULL);
    if (!tb->devices_renderer) {
        LOGW("Could not create devices renderer: %s", SDL_GetError());
        close_devices_popup(tb);
        return;
    }
    tb->show_devices_panel = true;
    tb->devices_hover = -1;
    render_devices_popup(tb);
}

static void
render_devices_popup(struct sc_toolbar *tb) {
    if (!tb->devices_window || !tb->devices_renderer) {
        return;
    }

    int ww, wh;
    SDL_GetWindowSize(tb->devices_window, &ww, &wh);

    SDL_Renderer *r = tb->devices_renderer;
    float scale = SDL_GetWindowPixelDensity(tb->devices_window);
    if (scale == 0) {
        scale = 1.0f;
    }
    SDL_SetRenderScale(r, scale, scale);

    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    SDL_RenderClear(r);
    SDL_SetRenderDrawColor(r, 180, 180, 180, 255);
    SDL_FRect border = {0, 0, (float) ww, (float) wh};
    SDL_RenderRect(r, &border);

    SDL_Color title_c = {20, 20, 20, 255};
    SDL_Color fg = {40, 40, 40, 255};
    SDL_Color muted = {120, 120, 120, 255};
    SDL_Color accent = {66, 133, 244, 255};
    float x = (float) SC_TB_DEVICES_PAD;
    float y = (float) SC_TB_DEVICES_PAD;

    render_text_line(tb, r, "已连接设备", x, y, title_c);
    y += 28.0f;

    if (tb->devices_count == 0) {
        render_text_line(tb, r, "未检测到设备", x, y, muted);
        SDL_RenderPresent(r);
        return;
    }

    for (int i = 0; i < tb->devices_count; ++i) {
        bool hover = (i == tb->devices_hover);
        bool current = tb->devices[i].current;
        SDL_FRect row = {
            (float) SC_TB_DEVICES_PAD - 4.0f,
            y,
            (float) ww - 2.0f * SC_TB_DEVICES_PAD + 8.0f,
            (float) SC_TB_DEVICES_ROW_H - 4.0f,
        };
        if (current) {
            SDL_SetRenderDrawColor(r, 232, 240, 254, 255);
            SDL_RenderFillRect(r, &row);
        } else if (hover) {
            SDL_SetRenderDrawColor(r, 245, 247, 250, 255);
            SDL_RenderFillRect(r, &row);
        }

        char line1[128];
        snprintf(line1, sizeof(line1), "%s%s", tb->devices[i].model,
                 current ? "  (当前)" : "");
        render_text_line(tb, r, line1, x, y + 4.0f,
                         current ? accent : fg);

        char line2[160];
        snprintf(line2, sizeof(line2), "%s  ·  %s", tb->devices[i].serial,
                 tb->devices[i].state);
        render_text_line(tb, r, line2, x, y + 24.0f, muted);

        if (!tb->devices[i].connectable && !current) {
            render_text_line(tb, r, "不可用",
                             (float) ww - SC_TB_DEVICES_PAD - 48.0f,
                             y + 12.0f, muted);
        } else if (!current) {
            render_text_line(tb, r, "连接",
                             (float) ww - SC_TB_DEVICES_PAD - 36.0f,
                             y + 12.0f, accent);
        }

        y += (float) SC_TB_DEVICES_ROW_H;
    }

    render_text_line(tb, r, "点击设备可新开窗口连接", x,
                     (float) wh - SC_TB_DEVICES_PAD - 18.0f, muted);

    SDL_RenderPresent(r);
}

static void
close_settings_popup(struct sc_toolbar *tb) {
    sc_settings_imgui_close(tb);
}

static void
close_toast(struct sc_toolbar *tb) {
    if (tb->toast_renderer) {
        SDL_DestroyRenderer(tb->toast_renderer);
        tb->toast_renderer = NULL;
    }
    if (tb->toast_window) {
        SDL_DestroyWindow(tb->toast_window);
        tb->toast_window = NULL;
    }
    tb->show_toast = false;
    tb->toast_pinned = false;
    tb->toast_hide_at_ms = 0;
    tb->toast_path[0] = '\0';
}

static SDL_FRect
toast_close_button_rect(void) {
    return (SDL_FRect){
        (float) SC_TB_TOAST_W - 30.0f,
        6.0f,
        22.0f,
        22.0f,
    };
}

static SDL_FRect
toast_open_button_rect(void) {
    return (SDL_FRect){
        (float) SC_TB_TOAST_W - 78.0f,
        30.0f,
        64.0f,
        30.0f,
    };
}

static void
reveal_file_in_folder(const char *path) {
    if (!path || !path[0]) {
        return;
    }
#ifdef __APPLE__
    const char *const argv[] = {"/usr/bin/open", "-R", path, NULL};
#elif defined(_WIN32)
    char select[SC_TOAST_PATH_MAX + 16];
    snprintf(select, sizeof(select), "/select,%s", path);
    const char *const argv[] = {"explorer", select, NULL};
#else
    // Open the containing directory
    char dir[SC_TOAST_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) {
        *slash = '\0';
    }
    const char *const argv[] = {"xdg-open", dir, NULL};
#endif
    sc_pid pid = SC_PROCESS_NONE;
    if (sc_process_execute(argv, &pid,
                           SC_PROCESS_NO_STDOUT | SC_PROCESS_NO_STDERR)
            == SC_PROCESS_SUCCESS) {
        sc_process_close(pid);
    } else {
        LOGW("Could not open folder for: %s", path);
    }
}

static void
open_screenshot_toast(struct sc_toolbar *tb, const char *path) {
    if (!path || !path[0]) {
        return;
    }
    // Copy first: callers may pass tb->toast_path, and close_toast() clears it.
    char path_copy[SC_TOAST_PATH_MAX];
    snprintf(path_copy, sizeof(path_copy), "%s", path);

    close_toast(tb);

    snprintf(tb->toast_path, sizeof(tb->toast_path), "%s", path_copy);
    tb->show_toast = true;
    tb->toast_pinned = false;
    tb->toast_hide_at_ms =
        (uint32_t) SC_TICK_TO_MS(sc_tick_now()) + SC_TB_TOAST_TTL_MS;

    // Always outside the main window: to the right of the toolbar, top-aligned
    int x = 100;
    int y = 80;
    if (tb->screen && tb->screen->window) {
        int mx, my, mw, mh;
        SDL_GetWindowPosition(tb->screen->window, &mx, &my);
        SDL_GetWindowSize(tb->screen->window, &mw, &mh);
        (void) mh;
#ifdef __APPLE__
        int fx, fy, fw, fh;
        if (sc_macos_get_window_frame(tb->screen->window, &fx, &fy, &fw, &fh)) {
            x = fx + fw + SC_TOOLBAR_WIDTH + 12;
            y = fy;
        } else {
            x = mx + mw + SC_TOOLBAR_WIDTH + 12;
            y = my;
        }
#else
        x = mx + mw + SC_TOOLBAR_WIDTH + 12;
        y = my;
#endif
        if (y < 40) {
            y = 40;
        }
    } else {
        popup_initial_position(tb, SC_TB_TOAST_W, SC_TB_TOAST_H, &x, &y);
    }

    uint32_t flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_UTILITY
                   | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_ALWAYS_ON_TOP;
    tb->toast_window =
        sc_sdl_create_window("截图已保存", x, y, SC_TB_TOAST_W, SC_TB_TOAST_H,
                             flags);
    if (!tb->toast_window) {
        LOGW("Could not create toast: %s", SDL_GetError());
        tb->show_toast = false;
        return;
    }
    tb->toast_renderer = SDL_CreateRenderer(tb->toast_window, NULL);
    if (!tb->toast_renderer) {
        LOGW("Could not create toast renderer: %s", SDL_GetError());
        close_toast(tb);
        return;
    }
    render_toast(tb);
}

static void
render_toast(struct sc_toolbar *tb) {
    if (!tb->toast_window || !tb->toast_renderer) {
        return;
    }
    SDL_Renderer *r = tb->toast_renderer;
    float scale = SDL_GetWindowPixelDensity(tb->toast_window);
    if (scale == 0) {
        scale = 1.0f;
    }
    SDL_SetRenderScale(r, scale, scale);

    SDL_SetRenderDrawColor(r, 40, 44, 52, 255);
    SDL_RenderClear(r);
    SDL_SetRenderDrawColor(r, 70, 78, 92, 255);
    SDL_FRect border = {0, 0, SC_TB_TOAST_W, SC_TB_TOAST_H};
    SDL_RenderRect(r, &border);

    SDL_Color title = {245, 247, 250, 255};
    SDL_Color path_c = {180, 188, 200, 255};
    SDL_Color btn_fg = {255, 255, 255, 255};
    SDL_Color close_fg = {210, 216, 224, 255};

    render_text_line(tb, r, "截图已保存", 14, 8, title);

    // Close (×) button
    SDL_FRect close_btn = toast_close_button_rect();
    SDL_SetRenderDrawColor(r, 60, 66, 76, 255);
    SDL_RenderFillRect(r, &close_btn);
    render_text_line(tb, r, "×", close_btn.x + 5, close_btn.y + 1, close_fg);

    // Ellipsize path if needed
    char shown[SC_TOAST_PATH_MAX];
    snprintf(shown, sizeof(shown), "%s", tb->toast_path);
    if (tb->font) {
        int tw = 0, th = 0;
        int max_w = SC_TB_TOAST_W - 100;
        TTF_GetStringSize((TTF_Font *) tb->font, shown, 0, &tw, &th);
        (void) th;
        if (tw > max_w && strlen(shown) > 24) {
            // keep start…end
            char head[40], tail[40];
            snprintf(head, sizeof(head), "%.18s", shown);
            const char *base = strrchr(shown, '/');
#ifdef _WIN32
            const char *base2 = strrchr(shown, '\\');
            if (!base || (base2 && base2 > base)) {
                base = base2;
            }
#endif
            if (base && base[1]) {
                snprintf(tail, sizeof(tail), "%s", base + 1);
            } else {
                size_t n = strlen(shown);
                snprintf(tail, sizeof(tail), "%s",
                         shown + (n > 18 ? n - 18 : 0));
            }
            snprintf(shown, sizeof(shown), "%s…/%s", head, tail);
        }
    }
    render_text_line(tb, r, shown, 14, 36, path_c);

    SDL_FRect btn = toast_open_button_rect();
    SDL_SetRenderDrawColor(r, 66, 133, 244, 255);
    SDL_RenderFillRect(r, &btn);
    render_text_line(tb, r, "打开", btn.x + 16, btn.y + 5, btn_fg);

    SDL_RenderPresent(r);
}

// Place popups to the right of the toolbar (outside the phone window).
static void
popup_initial_position(struct sc_toolbar *tb, int popup_w, int popup_h,
                       int *out_x, int *out_y) {
    (void) popup_w;
    int mx = 100;
    int my = 100;
    int mw = 0;
    int mh = 400;
    if (tb->screen && tb->screen->window) {
        SDL_GetWindowPosition(tb->screen->window, &mx, &my);
        SDL_GetWindowSize(tb->screen->window, &mw, &mh);
    }
    *out_x = mx + mw + SC_TOOLBAR_WIDTH + 12;
    *out_y = my + (mh - popup_h) / 2;
    if (*out_y < 40) {
        *out_y = 40;
    }
}

static uint32_t
popup_window_flags(struct sc_toolbar *tb) {
    // Independent top-level window with system title bar (draggable).
    // Do NOT parent to the main/toolbar window — that clips into the phone view.
    uint32_t flags = SDL_WINDOW_UTILITY | SDL_WINDOW_HIGH_PIXEL_DENSITY
                   | SDL_WINDOW_RESIZABLE;
    if (tb->always_on_top) {
        flags |= SDL_WINDOW_ALWAYS_ON_TOP;
    }
    return flags;
}

static uint32_t
opacity_slider_flags(struct sc_toolbar *tb) {
    // Borderless floating slider only — no title bar / chrome.
    uint32_t flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_UTILITY
                   | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_ALWAYS_ON_TOP;
    (void) tb;
    return flags;
}

static void
opacity_slider_position(struct sc_toolbar *tb, int *out_x, int *out_y) {
    int x = 100;
    int y = 100;
    if (tb->window) {
        int tw, th;
        SDL_GetWindowPosition(tb->window, &x, &y);
        SDL_GetWindowSize(tb->window, &tw, &th);
        SDL_FRect btn;
        get_button_rect(tb, SC_TB_OPACITY, &btn);
        x = x + tw + 8;
        y = y + (int) btn.y + (int) ((btn.h - SC_TB_OPACITY_H) / 2);
    } else {
        popup_initial_position(tb, SC_TB_OPACITY_W, SC_TB_OPACITY_H, &x, &y);
    }
    if (y < 40) {
        y = 40;
    }
    *out_x = x;
    *out_y = y;
}

static void
open_opacity_popup(struct sc_toolbar *tb) {
    close_info_popup(tb);
    close_settings_popup(tb);
    close_devices_popup(tb);
    close_api_popup(tb);
    if (tb->opacity_window) {
        SDL_RaiseWindow(tb->opacity_window);
        return;
    }

    int x, y;
    opacity_slider_position(tb, &x, &y);

    tb->opacity_window =
        sc_sdl_create_window("", x, y, SC_TB_OPACITY_W, SC_TB_OPACITY_H,
                             opacity_slider_flags(tb));
    if (!tb->opacity_window) {
        LOGW("Could not create opacity slider: %s", SDL_GetError());
        return;
    }
    // Keep the thin slider from taking keyboard focus away from the phone
    SDL_SetWindowFocusable(tb->opacity_window, false);
    tb->opacity_renderer = SDL_CreateRenderer(tb->opacity_window, NULL);
    if (!tb->opacity_renderer) {
        LOGW("Could not create opacity renderer: %s", SDL_GetError());
        close_opacity_popup(tb);
        return;
    }
    tb->show_opacity_slider = true;
}

static void
open_api_popup(struct sc_toolbar *tb) {
    close_opacity_popup(tb);
    close_info_popup(tb);
    close_settings_popup(tb);
    close_devices_popup(tb);
    if (!sc_api_imgui_open(tb)) {
        LOGW("Could not open API popup (ImGui)");
    }
}

static void
open_info_popup(struct sc_toolbar *tb) {
    close_opacity_popup(tb);
    close_settings_popup(tb);
    close_devices_popup(tb);
    close_api_popup(tb);
    refresh_device_info(tb);

    if (tb->info_window) {
        SDL_RaiseWindow(tb->info_window);
        return;
    }

    int x, y;
    popup_initial_position(tb, SC_TB_INFO_W, SC_TB_INFO_H, &x, &y);

    tb->info_window =
        sc_sdl_create_window("手机信息", x, y, SC_TB_INFO_W, SC_TB_INFO_H,
                             popup_window_flags(tb));
    if (!tb->info_window) {
        LOGW("Could not create info popup: %s", SDL_GetError());
        return;
    }
    tb->info_renderer = SDL_CreateRenderer(tb->info_window, NULL);
    if (!tb->info_renderer) {
        LOGW("Could not create info renderer: %s", SDL_GetError());
        close_info_popup(tb);
        return;
    }
    tb->show_info_panel = true;
}

static void
open_settings_popup(struct sc_toolbar *tb) {
    close_opacity_popup(tb);
    close_info_popup(tb);
    close_devices_popup(tb);
    close_api_popup(tb);
    if (!sc_settings_imgui_open(tb)) {
        LOGW("Could not open settings (ImGui)");
    }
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

    int ww, wh;
    SDL_GetWindowSize(tb->opacity_window, &ww, &wh);

    SDL_Renderer *r = tb->opacity_renderer;
    float scale = SDL_GetWindowPixelDensity(tb->opacity_window);
    if (scale == 0) {
        scale = 1.0f;
    }
    SDL_SetRenderScale(r, scale, scale);

    // Compact floating bar: light background + track + knob + %
    SDL_SetRenderDrawColor(r, 250, 250, 250, 255);
    SDL_RenderClear(r);
    SDL_SetRenderDrawColor(r, 200, 200, 200, 255);
    SDL_FRect border = {0, 0, (float) ww, (float) wh};
    SDL_RenderRect(r, &border);

    float track_x = 12;
    float track_w = (float) ww - 52;
    float track_y = wh / 2.f - 3;
    SDL_FRect track = {track_x, track_y, track_w, 6};
    SDL_SetRenderDrawColor(r, 210, 210, 210, 255);
    SDL_RenderFillRect(r, &track);

    float t = (tb->opacity - 0.2f) / 0.8f;
    float kx = track.x + t * track.w;
    SDL_SetRenderDrawColor(r, 66, 133, 244, 255);
    SDL_FRect filled = {track.x, track.y, t * track.w, track.h};
    SDL_RenderFillRect(r, &filled);

    SDL_SetRenderDrawColor(r, 66, 66, 66, 255);
    SDL_FRect knob = {kx - 6, track.y - 5, 12, track.h + 10};
    SDL_RenderFillRect(r, &knob);

    char pct[16];
    snprintf(pct, sizeof(pct), "%d%%", (int) (tb->opacity * 100 + 0.5f));
    SDL_Color fg = {80, 80, 80, 255};
    render_text_line(tb, r, pct, (float) ww - 36, wh / 2.f - 8, fg);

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
render_api_popup(struct sc_toolbar *tb) {
    sc_api_imgui_render(tb);
}

static void
render_settings_popup(struct sc_toolbar *tb) {
    sc_settings_imgui_render(tb);
}

static void
activate_button(struct sc_toolbar *tb, int visual_index) {
    int custom_index = -1;
    int kind = visual_index_kind(tb, visual_index, &custom_index);
    if (kind == -2) {
        return;
    }
    if (kind == -1) {
        start_custom_button(tb, custom_index);
        sc_toolbar_render(tb);
        return;
    }

    switch ((enum sc_toolbar_action) kind) {
        case SC_TB_COLLAPSE:
            tb->collapsed = !tb->collapsed;
            tb->hover_index = -1;
            tb->pressed_index = -1;
            if (tb->collapsed) {
                close_opacity_popup(tb);
                close_info_popup(tb);
                close_settings_popup(tb);
                close_devices_popup(tb);
                close_api_popup(tb);
                close_toast(tb);
                sc_cb_editor_close(tb);
            }
            LOGI("Toolbar %s", tb->collapsed ? "collapsed" : "expanded");
            break;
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
        case SC_TB_SETTINGS:
            if (tb->show_settings_panel) {
                close_settings_popup(tb);
            } else {
                open_settings_popup(tb);
            }
            break;
        case SC_TB_DEVICES:
            if (tb->show_devices_panel) {
                close_devices_popup(tb);
            } else {
                open_devices_popup(tb);
            }
            break;
        case SC_TB_AI:
            action_ai_assistant(tb);
            break;
        case SC_TB_LOCATION:
            action_location(tb);
            break;
        case SC_TB_API:
            if (tb->show_api_panel) {
                close_api_popup(tb);
            } else {
                open_api_popup(tb);
            }
            break;
        case SC_TB_ADD:
            if (tb->editor.open) {
                sc_cb_editor_close(tb);
            } else {
                sc_cb_editor_open_new(tb);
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
    tb->ai_api_enabled = params->ai_api_enabled;
    tb->ai_api_port = params->ai_api_port;
    tb->opacity = 1.0f;
    tb->hover_index = -1;
    tb->pressed_index = -1;
    tb->devices_hover = -1;
    tb->record_pid = SC_PROCESS_NONE;
    tb->ai_ui_pid = SC_PROCESS_NONE;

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

    sc_custom_buttons_init(&tb->custom);
    sc_custom_buttons_load(&tb->custom);
    sc_cb_editor_init(&tb->editor);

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
                   | SDL_WINDOW_UTILITY | SDL_WINDOW_HIGH_PIXEL_DENSITY
                   | SDL_WINDOW_TRANSPARENT;
    if (tb->always_on_top) {
        flags |= SDL_WINDOW_ALWAYS_ON_TOP;
    }
    tb->window = sc_sdl_create_window("scrcpy-toolbar", 0, 0, SC_TOOLBAR_WIDTH,
                                      toolbar_fixed_height(tb), flags);
    if (!tb->window) {
        LOGE("Could not create toolbar window: %s", SDL_GetError());
        return false;
    }
#ifdef __APPLE__
    sc_macos_set_window_transparent(tb->window, true);
#endif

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
    SDL_SetRenderDrawBlendMode(tb->renderer, SDL_BLENDMODE_BLEND);

    for (int i = 0; i < SC_TOOLBAR_BTN_COUNT; ++i) {
        tb->icons[i] = load_icon_texture(tb->renderer, ICON_FILES[i]);
    }
    tb->icon_privacy_off =
        load_icon_texture(tb->renderer, "toolbar/privacy_off.png");

    sc_toolbar_reload_custom_icons(tb);

    // Optional e2e: SCRCPY_TEST_PHONE_ICON=<0..6> applies that icon at startup
    // so MeoLaunch taskbar / Dock updates can be verified without UI clicks.
    const char *test_icon = getenv("SCRCPY_TEST_PHONE_ICON");
    if (test_icon && *test_icon) {
        int idx = atoi(test_icon);
        if (idx >= 0 && idx < SC_PHONE_ICON_COUNT) {
            apply_phone_icon(tb, idx);
        }
    }

    const char *test_shot = getenv("SCRCPY_TEST_SCREENSHOT");
    if (test_shot && test_shot[0] && strcmp(test_shot, "0") != 0) {
        tb->test_screenshot_at_ms =
            (uint32_t) SC_TICK_TO_MS(sc_tick_now()) + 2000;
        LOGI("Screenshot: scheduled test capture via SCRCPY_TEST_SCREENSHOT");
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
    close_settings_popup(tb);
    close_devices_popup(tb);
    close_api_popup(tb);
    close_toast(tb);
    sc_cb_editor_close(tb);
    sc_cb_editor_destroy(&tb->editor);

    toolbar_capsule_cache_clear();

    for (int i = 0; i < SC_TOOLBAR_BTN_COUNT; ++i) {
        if (tb->icons[i]) {
            SDL_DestroyTexture(tb->icons[i]);
            tb->icons[i] = NULL;
        }
    }
    if (tb->icon_privacy_off) {
        SDL_DestroyTexture(tb->icon_privacy_off);
        tb->icon_privacy_off = NULL;
    }
    for (int i = 0; i < SC_CUSTOM_BUTTON_MAX; ++i) {
        if (tb->custom_icons[i]) {
            SDL_DestroyTexture(tb->custom_icons[i]);
            tb->custom_icons[i] = NULL;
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
    sc_custom_buttons_clear(&tb->custom);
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

    // Fixed compact size, flush with the main window's top + right outer edge
    int tw = SC_TOOLBAR_WIDTH;
    int th = toolbar_fixed_height(tb);
    int tx = mx + mw;
    int ty = my;
#ifdef __APPLE__
    // Use the real NSWindow frame so we align with the title-bar top, not
    // just the SDL client area.
    int fx, fy, fw, fh;
    if (sc_macos_get_window_frame(tb->screen->window, &fx, &fy, &fw, &fh)) {
        tx = fx + fw;
        ty = fy;
    }
#else
    int border_top = 0, border_left = 0, border_bottom = 0, border_right = 0;
    if (SDL_GetWindowBordersSize(tb->screen->window, &border_top, &border_left,
                                 &border_bottom, &border_right)) {
        tx = mx + mw + border_right;
        ty = my - border_top;
    }
    (void) border_left;
    (void) border_bottom;
#endif
    (void) mh;

    SDL_SetWindowSize(tb->window, tw, th);
    SDL_SetWindowPosition(tb->window, tx, ty);

    if (SDL_GetWindowFlags(tb->window) & SDL_WINDOW_HIDDEN) {
        sc_sdl_show_window(tb->window);
    }

    // Keep the thin opacity slider docked beside the toolbar button
    if (tb->opacity_window && !tb->collapsed) {
        int ox, oy;
        opacity_slider_position(tb, &ox, &oy);
        SDL_SetWindowPosition(tb->opacity_window, ox, oy);
    }

    // Info / settings stay where the user dragged them.
    (void) tw;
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

    // Transparent outside the capsule
    SDL_SetRenderDrawColor(tb->renderer, 0, 0, 0, 0);
    SDL_RenderClear(tb->renderer);

    draw_toolbar_capsule_cached(tb->renderer, tw, th, scale);

    int visible = toolbar_visible_count(tb);
    for (int i = 0; i < visible; ++i) {
        SDL_FRect btn;
        get_button_rect(tb, i, &btn);

        int custom_index = -1;
        int kind = visual_index_kind(tb, i, &custom_index);

        bool active = (kind == SC_TB_RECORD && tb->recording)
                   || (kind == SC_TB_PRIVACY && tb->privacy_mode)
                   || (kind == SC_TB_NOTIFICATION && tb->notification_open)
                   || (kind == SC_TB_PIN && tb->always_on_top)
                   || (kind == SC_TB_OPACITY && tb->show_opacity_slider)
                   || (kind == SC_TB_INFO && tb->show_info_panel)
                   || (kind == SC_TB_SETTINGS && tb->show_settings_panel)
                   || (kind == SC_TB_DEVICES && tb->show_devices_panel)
                   || (kind == SC_TB_API && tb->show_api_panel)
                   || (kind == SC_TB_ADD && tb->editor.open)
                   || (kind == -1 && tb->macro_play.phase != SC_MACRO_PLAY_IDLE
                       && tb->macro_play.button_index == custom_index);
        bool hovered = (i == tb->hover_index || i == tb->pressed_index);

        if (hovered || active) {
            SDL_FRect chip = {
                4.0f,
                btn.y - 2.0f,
                (float) SC_TOOLBAR_WIDTH - 8.0f,
                btn.h + 4.0f,
            };
            enum sc_chip_style style = SC_CHIP_HOVER;
            if (active && kind == SC_TB_RECORD) {
                style = SC_CHIP_RECORD;
            } else if (active) {
                style = SC_CHIP_ACTIVE;
            }
            draw_chip_aa(tb->renderer, chip, style, scale);
        }

        SDL_Texture *icon_tex = NULL;
        if (kind == -1 && custom_index >= 0
                && custom_index < SC_CUSTOM_BUTTON_MAX) {
            icon_tex = tb->custom_icons[custom_index];
        } else if (kind >= 0 && kind < SC_TOOLBAR_BTN_COUNT) {
            icon_tex = tb->icons[kind];
            if (kind == SC_TB_PRIVACY && tb->privacy_mode
                    && tb->icon_privacy_off) {
                icon_tex = tb->icon_privacy_off;
            }
        }
        if (icon_tex) {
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
            if (active && kind == SC_TB_RECORD) {
                SDL_SetTextureColorMod(icon_tex, 220, 40, 40);
            } else {
                SDL_SetTextureColorMod(icon_tex, 70, 74, 82);
            }
            // Collapse icon faces left when expanded; flip when collapsed
            if (kind == SC_TB_COLLAPSE && tb->collapsed) {
                SDL_RenderTextureRotated(tb->renderer, icon_tex, NULL,
                                         &dst, 180.0, NULL, SDL_FLIP_NONE);
            } else {
                SDL_RenderTexture(tb->renderer, icon_tex, NULL, &dst);
            }
        }

        // Separators: after collapse, after power, and between home-group & pin
        if (!tb->collapsed
                && (kind == SC_TB_COLLAPSE || kind == SC_TB_POWER
                    || kind == SC_TB_MENU
                    || kind == SC_TB_SETTINGS
                    || kind == SC_TB_DEVICES
                    || kind == SC_TB_AI
                    || kind == SC_TB_API)) {
            float y = btn.y + btn.h + 3;
            SDL_SetRenderDrawColor(tb->renderer, 220, 224, 230, 255);
            SDL_RenderLine(tb->renderer, 10, y, SC_TOOLBAR_WIDTH - 10, y);
        }
    }

    SDL_RenderPresent(tb->renderer);

    render_opacity_popup(tb);
    render_info_popup(tb);
    render_api_popup(tb);
    render_settings_popup(tb);
    render_devices_popup(tb);
    render_toast(tb);
    sc_cb_editor_render(tb);
}

void
sc_toolbar_tick(struct sc_toolbar *tb) {
    if (!tb || !tb->enabled) {
        return;
    }

    uint32_t now = (uint32_t) SC_TICK_TO_MS(sc_tick_now());

    if (tb->test_screenshot_at_ms && now >= tb->test_screenshot_at_ms) {
        tb->test_screenshot_at_ms = 0;
        // Always defer — tick runs inside sc_screen_render
        tb->pending_screenshot = true;
    }

    if (tb->show_toast && !tb->toast_pinned && tb->toast_hide_at_ms) {
        if (now >= tb->toast_hide_at_ms) {
            close_toast(tb);
        }
    }

    macro_playback_tick(tb, now);

    // Refresh ImGui panels (input caret, loading state, etc.)
    if (tb->editor.open) {
        sc_cb_editor_render(tb);
    }
    if (tb->show_settings_panel) {
        sc_settings_imgui_render(tb);
    }
}

void
sc_toolbar_flush_pending(struct sc_toolbar *tb) {
    if (!tb || !tb->enabled) {
        return;
    }
    if (tb->pending_screenshot) {
        tb->pending_screenshot = false;
        screenshot_capture_and_toast(tb);
        // Toast opens on the next flush so CreateWindow is not same-turn.
        return;
    }
    if (tb->pending_toast) {
        tb->pending_toast = false;
        if (tb->toast_path[0]) {
            open_screenshot_toast(tb, tb->toast_path);
        }
    }
}

bool
sc_toolbar_handle_event(struct sc_toolbar *tb, const SDL_Event *event) {
    if (event->type == SC_EVENT_APP_LIST) {
        struct sc_device_app_list *list = event->user.data1;
        if (tb && tb->enabled) {
            sc_cb_editor_set_app_list(tb, list);
        } else if (list) {
            sc_device_app_list_destroy(list);
            free(list);
        }
        return true;
    }

    if (!tb || !tb->enabled || !tb->window) {
        return false;
    }

    // Esc stops a running custom-button macro (from any focused window).
    if (event->type == SDL_EVENT_KEY_DOWN
            && event->key.key == SDLK_ESCAPE
            && !event->key.repeat
            && tb->macro_play.phase != SC_MACRO_PLAY_IDLE) {
        stop_macro_playback(tb);
        sc_toolbar_render(tb);
        return true;
    }

    if (sc_settings_imgui_handle_event(tb, event)) {
        return true;
    }

    if (sc_api_imgui_handle_event(tb, event)) {
        return true;
    }

    if (sc_cb_editor_handle_event(tb, event)) {
        return true;
    }

    SDL_WindowID tb_id = SDL_GetWindowID(tb->window);
    SDL_WindowID opacity_id =
        tb->opacity_window ? SDL_GetWindowID(tb->opacity_window) : 0;
    SDL_WindowID info_id =
        tb->info_window ? SDL_GetWindowID(tb->info_window) : 0;
    SDL_WindowID api_id =
        tb->api_window ? SDL_GetWindowID(tb->api_window) : 0;
    SDL_WindowID settings_id =
        tb->settings_window ? SDL_GetWindowID(tb->settings_window) : 0;
    SDL_WindowID toast_id =
        tb->toast_window ? SDL_GetWindowID(tb->toast_window) : 0;
    SDL_WindowID devices_id =
        tb->devices_window ? SDL_GetWindowID(tb->devices_window) : 0;

    // Keep docked / stacking in sync with the main window
    if (tb->screen && tb->screen->window) {
        SDL_WindowID main_id = SDL_GetWindowID(tb->screen->window);
        if (event->type >= SDL_EVENT_WINDOW_FIRST
                && event->type <= SDL_EVENT_WINDOW_LAST
                && event->window.windowID == main_id) {
            switch (event->type) {
                case SDL_EVENT_WINDOW_MOVED:
                case SDL_EVENT_WINDOW_RESIZED:
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
                case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
                    sc_toolbar_sync(tb);
                    sc_toolbar_render(tb);
                    break;
                default:
                    break;
            }
        }
    }

    // Close independent popups via the window close button
    if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        SDL_WindowID wid = event->window.windowID;
        if (wid == opacity_id) {
            close_opacity_popup(tb);
            sc_toolbar_render(tb);
            return true;
        }
        if (wid == info_id) {
            close_info_popup(tb);
            sc_toolbar_render(tb);
            return true;
        }
        if (wid == api_id) {
            close_api_popup(tb);
            sc_toolbar_render(tb);
            return true;
        }
        if (wid == devices_id) {
            close_devices_popup(tb);
            sc_toolbar_render(tb);
            return true;
        }
        if (wid == settings_id) {
            close_settings_popup(tb);
            sc_toolbar_render(tb);
            return true;
        }
        if (wid == toast_id) {
            close_toast(tb);
            return true;
        }
    }

    switch (event->type) {
        case SDL_EVENT_MOUSE_MOTION: {
            SDL_WindowID wid = event->motion.windowID;
            if (wid == opacity_id && tb->opacity_dragging) {
                int ww, wh;
                SDL_GetWindowSize(tb->opacity_window, &ww, &wh);
                (void) wh;
                float track_w = (float) ww - 52;
                if (track_w < 1) {
                    track_w = 1;
                }
                float t = (event->motion.x - 12) / track_w;
                if (t < 0) t = 0;
                if (t > 1) t = 1;
                tb->opacity = 0.2f + t * 0.8f;
                apply_opacity(tb);
                render_opacity_popup(tb);
                return true;
            }
            if (wid == devices_id) {
                int prev = tb->devices_hover;
                tb->devices_hover =
                    devices_hit_row(tb, event->motion.x, event->motion.y);
                if (prev != tb->devices_hover) {
                    render_devices_popup(tb);
                }
                return true;
            }
            if (wid != tb_id) {
                return wid == opacity_id || wid == info_id || wid == api_id
                    || wid == settings_id || wid == toast_id
                    || wid == devices_id;
            }
            int prev = tb->hover_index;
            tb->hover_index =
                hit_test_button(tb, event->motion.x, event->motion.y);
            if (prev != tb->hover_index) {
                sc_toolbar_render(tb);
            }
            return true;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            SDL_WindowID wid = event->button.windowID;
            if (event->button.button == SDL_BUTTON_RIGHT
                    && wid == tb_id && !tb->collapsed) {
                int idx = hit_test_button(tb, event->button.x, event->button.y);
                int custom_index = -1;
                int kind = visual_index_kind(tb, idx, &custom_index);
                if (kind == -1 && custom_index >= 0) {
                    sc_cb_editor_open_edit(tb, custom_index);
                    return true;
                }
                return true;
            }
            if (event->button.button != SDL_BUTTON_LEFT) {
                return false;
            }

            // Click outside the screenshot toast dismisses it
            if (tb->show_toast && toast_id && wid != toast_id) {
                close_toast(tb);
            }

            if (wid == toast_id) {
                SDL_FRect open_btn = toast_open_button_rect();
                SDL_FRect close_btn = toast_close_button_rect();
                float x = event->button.x;
                float y = event->button.y;
                if (x >= close_btn.x && x < close_btn.x + close_btn.w
                        && y >= close_btn.y && y < close_btn.y + close_btn.h) {
                    close_toast(tb);
                    return true;
                }
                if (x >= open_btn.x && x < open_btn.x + open_btn.w
                        && y >= open_btn.y && y < open_btn.y + open_btn.h) {
                    reveal_file_in_folder(tb->toast_path);
                    tb->toast_pinned = true;
                    tb->toast_hide_at_ms = 0;
                } else {
                    // Clicking the toast body pins it (keeps showing)
                    tb->toast_pinned = true;
                    tb->toast_hide_at_ms = 0;
                }
                render_toast(tb);
                return true;
            }

            if (wid == opacity_id) {
                int ww, wh;
                SDL_GetWindowSize(tb->opacity_window, &ww, &wh);
                (void) wh;
                float track_w = (float) ww - 52;
                if (track_w < 1) {
                    track_w = 1;
                }
                float t = (event->button.x - 12) / track_w;
                if (t < 0) t = 0;
                if (t > 1) t = 1;
                tb->opacity = 0.2f + t * 0.8f;
                tb->opacity_dragging = true;
                apply_opacity(tb);
                render_opacity_popup(tb);
                return true;
            }
            if (wid == info_id || wid == api_id) {
                return true;
            }
            if (wid == devices_id) {
                int row =
                    devices_hit_row(tb, event->button.x, event->button.y);
                if (row >= 0) {
                    connect_selected_device(tb, row);
                    // Close popup so focus returns to the live mirror window.
                    close_devices_popup(tb);
                    sc_toolbar_render(tb);
                }
                return true;
            }
            if (wid == settings_id) {
                // Settings UI is fully handled by ImGui above.
                return true;
            }
            if (wid != tb_id) {
                // Independent popups stay open until closed explicitly
                return false;
            }
            tb->pressed_index =
                hit_test_button(tb, event->button.x, event->button.y);
            sc_toolbar_render(tb);
            return true;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            if (event->button.button != SDL_BUTTON_LEFT) {
                return false;
            }
            SDL_WindowID wid = event->button.windowID;
            // Never swallow mouse-up for the phone window — that leaves a
            // stuck finger and the content keeps following the cursor.
            if (tb->screen && tb->screen->window
                    && wid == SDL_GetWindowID(tb->screen->window)) {
                tb->opacity_dragging = false;
                tb->pressed_index = -1;
                return false;
            }
            if (tb->opacity_dragging) {
                tb->opacity_dragging = false;
                return wid == opacity_id || wid == tb_id;
            }
            if (wid == opacity_id || wid == info_id || wid == api_id
                    || wid == settings_id || wid == toast_id
                    || wid == devices_id) {
                return true;
            }
            if (wid != tb_id) {
                return false;
            }
            int pressed = tb->pressed_index;
            tb->pressed_index = -1;
            int idx = hit_test_button(tb, event->button.x, event->button.y);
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
