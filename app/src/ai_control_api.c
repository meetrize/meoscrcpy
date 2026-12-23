#include "ai_control_api.h"

#include <assert.h>
#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "adb/adb.h"
#include "android/input.h"
#include "android/keycodes.h"
#include "control_msg.h"
#include "util/log.h"
#include "util/process.h"
#include "util/tick.h"

#define SC_AI_HTTP_BUF_SIZE (64 * 1024)
#define SC_AI_HTTP_MAX_BODY (16 * 1024)

static uint64_t
next_write_seq(struct sc_ai_control_api *api) {
    sc_mutex_lock(&api->mutex);
    uint64_t seq = ++api->write_seq;
    sc_mutex_unlock(&api->mutex);
    return seq;
}

static bool
send_all(sc_socket socket, const void *buf, size_t len) {
    return net_send_all(socket, buf, len) == (ssize_t) len;
}

static bool
http_send_response(sc_socket socket, int status, const char *status_text,
                   const char *content_type, const void *body, size_t body_len,
                   const char *extra_headers) {
    char header[1024];
    int n = snprintf(header, sizeof(header),
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %zu\r\n"
                     "Connection: close\r\n"
                     "Access-Control-Allow-Origin: *\r\n"
                     "%s"
                     "\r\n",
                     status, status_text, content_type, body_len,
                     extra_headers ? extra_headers : "");
    if (n < 0 || (size_t) n >= sizeof(header)) {
        return false;
    }
    if (!send_all(socket, header, (size_t) n)) {
        return false;
    }
    if (body_len && body) {
        return send_all(socket, body, body_len);
    }
    return true;
}

static bool
http_send_json(sc_socket socket, int status, const char *status_text,
               const char *json) {
    return http_send_response(socket, status, status_text, "application/json",
                              json, strlen(json), NULL);
}

static void
json_escape(const char *in, char *out, size_t out_size) {
    size_t j = 0;
    for (size_t i = 0; in && in[i] && j + 2 < out_size; ++i) {
        char c = in[i];
        if (c == '"' || c == '\\') {
            if (j + 3 >= out_size) {
                break;
            }
            out[j++] = '\\';
            out[j++] = c;
        } else if ((unsigned char) c < 0x20) {
            continue;
        } else {
            out[j++] = c;
        }
    }
    out[j] = '\0';
}

static const char *
find_header_value(const char *headers, const char *name) {
    size_t name_len = strlen(name);
    const char *p = headers;
    while (p && *p) {
        const char *line_end = strstr(p, "\r\n");
        size_t line_len = line_end ? (size_t) (line_end - p) : strlen(p);
        if (line_len >= name_len + 1
                && !SDL_strncasecmp(p, name, name_len)
                && p[name_len] == ':') {
            const char *v = p + name_len + 1;
            while (*v == ' ' || *v == '\t') {
                ++v;
            }
            return v;
        }
        if (!line_end) {
            break;
        }
        p = line_end + 2;
    }
    return NULL;
}

static bool
check_auth(struct sc_ai_control_api *api, const char *headers) {
    if (!api->token || !api->token[0]) {
        return true;
    }
    const char *auth = find_header_value(headers, "Authorization");
    if (!auth) {
        return false;
    }
    // Value may include trailing \r from line; compare carefully
    const char *prefix = "Bearer ";
    size_t plen = strlen(prefix);
    if (SDL_strncasecmp(auth, prefix, plen) != 0) {
        return false;
    }
    const char *tok = auth + plen;
    size_t tlen = strlen(api->token);
    // Stop at CR
    size_t got = 0;
    while (tok[got] && tok[got] != '\r' && tok[got] != '\n') {
        ++got;
    }
    return got == tlen && strncmp(tok, api->token, tlen) == 0;
}

static bool
query_get_bool(const char *query, const char *key, bool *out) {
    if (!query) {
        return false;
    }
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        if (!strncmp(p, key, klen) && p[klen] == '=') {
            *out = p[klen + 1] == '1' || p[klen + 1] == 't'
                || p[klen + 1] == 'T' || p[klen + 1] == 'y';
            return true;
        }
        p = strchr(p, '&');
        if (!p) {
            break;
        }
        ++p;
    }
    return false;
}

static bool
query_get_u64(const char *query, const char *key, uint64_t *out) {
    if (!query) {
        return false;
    }
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        if (!strncmp(p, key, klen) && p[klen] == '=') {
            *out = strtoull(p + klen + 1, NULL, 10);
            return true;
        }
        p = strchr(p, '&');
        if (!p) {
            break;
        }
        ++p;
    }
    return false;
}

static bool
json_get_number(const char *json, const char *key, double *out) {
    char pattern[64];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char *p = strstr(json, pattern);
    if (!p) {
        return false;
    }
    p = strchr(p + strlen(pattern), ':');
    if (!p) {
        return false;
    }
    ++p;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    char *end = NULL;
    double v = strtod(p, &end);
    if (end == p) {
        return false;
    }
    *out = v;
    return true;
}

static bool
json_get_bool(const char *json, const char *key, bool *out) {
    char pattern[64];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char *p = strstr(json, pattern);
    if (!p) {
        return false;
    }
    p = strchr(p + strlen(pattern), ':');
    if (!p) {
        return false;
    }
    ++p;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (!strncmp(p, "true", 4)) {
        *out = true;
        return true;
    }
    if (!strncmp(p, "false", 5)) {
        *out = false;
        return true;
    }
    // Numeric fallback (0 / 1)
    char *end = NULL;
    double v = strtod(p, &end);
    if (end == p) {
        return false;
    }
    *out = v != 0;
    return true;
}

static bool
json_utf8_append(char *out, size_t out_size, size_t *j, unsigned codepoint) {
    if (codepoint <= 0x7F) {
        if (*j + 1 >= out_size) {
            return false;
        }
        out[(*j)++] = (char) codepoint;
    } else if (codepoint <= 0x7FF) {
        if (*j + 2 >= out_size) {
            return false;
        }
        out[(*j)++] = (char) (0xC0 | (codepoint >> 6));
        out[(*j)++] = (char) (0x80 | (codepoint & 0x3F));
    } else if (codepoint <= 0xFFFF) {
        if (*j + 3 >= out_size) {
            return false;
        }
        out[(*j)++] = (char) (0xE0 | (codepoint >> 12));
        out[(*j)++] = (char) (0x80 | ((codepoint >> 6) & 0x3F));
        out[(*j)++] = (char) (0x80 | (codepoint & 0x3F));
    } else if (codepoint <= 0x10FFFF) {
        if (*j + 4 >= out_size) {
            return false;
        }
        out[(*j)++] = (char) (0xF0 | (codepoint >> 18));
        out[(*j)++] = (char) (0x80 | ((codepoint >> 12) & 0x3F));
        out[(*j)++] = (char) (0x80 | ((codepoint >> 6) & 0x3F));
        out[(*j)++] = (char) (0x80 | (codepoint & 0x3F));
    } else {
        return false;
    }
    return true;
}

static int
json_hex4(const char *p) {
    int v = 0;
    for (int i = 0; i < 4; ++i) {
        char c = p[i];
        int d;
        if (c >= '0' && c <= '9') {
            d = c - '0';
        } else if (c >= 'a' && c <= 'f') {
            d = c - 'a' + 10;
        } else if (c >= 'A' && c <= 'F') {
            d = c - 'A' + 10;
        } else {
            return -1;
        }
        v = (v << 4) | d;
    }
    return v;
}

static bool
json_get_string(const char *json, const char *key, char *out, size_t out_size) {
    char pattern[64];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char *p = strstr(json, pattern);
    if (!p) {
        return false;
    }
    p = strchr(p + strlen(pattern), ':');
    if (!p) {
        return false;
    }
    ++p;
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (*p != '"') {
        return false;
    }
    ++p;
    size_t j = 0;
    while (*p && *p != '"' && j + 1 < out_size) {
        if (*p == '\\' && p[1]) {
            ++p;
            if (*p == 'u') {
                // JSON \uXXXX (and surrogate pairs) → UTF-8
                int cu1 = json_hex4(p + 1);
                if (cu1 < 0) {
                    return false;
                }
                p += 5;
                unsigned codepoint = (unsigned) cu1;
                if (cu1 >= 0xD800 && cu1 <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                    int cu2 = json_hex4(p + 2);
                    if (cu2 >= 0xDC00 && cu2 <= 0xDFFF) {
                        codepoint = 0x10000
                            + (((unsigned) cu1 - 0xD800) << 10)
                            + ((unsigned) cu2 - 0xDC00);
                        p += 6;
                    }
                }
                if (!json_utf8_append(out, out_size, &j, codepoint)) {
                    return false;
                }
                continue;
            }
            char ch = *p++;
            switch (ch) {
                case '"':
                case '\\':
                case '/':
                    out[j++] = ch;
                    break;
                case 'b':
                    out[j++] = '\b';
                    break;
                case 'f':
                    out[j++] = '\f';
                    break;
                case 'n':
                    out[j++] = '\n';
                    break;
                case 'r':
                    out[j++] = '\r';
                    break;
                case 't':
                    out[j++] = '\t';
                    break;
                default:
                    out[j++] = ch;
                    break;
            }
            continue;
        }
        out[j++] = *p++;
    }
    out[j] = '\0';
    return j > 0 || (p && *p == '"');
}

static bool
push_touch(struct sc_ai_control_api *api, enum android_motionevent_action action,
           int32_t x, int32_t y, struct sc_size screen_size, float pressure) {
    if (!api->control_enabled || !api->controller) {
        return false;
    }
    struct sc_control_msg msg = {
        .type = SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT,
        .inject_touch_event = {
            .action = action,
            .pointer_id = SC_POINTER_ID_GENERIC_FINGER,
            .position = {
                .screen_size = screen_size,
                .point = { .x = x, .y = y },
            },
            .pressure = pressure,
            .action_button = 0,
            .buttons = 0,
        },
    };
    return sc_controller_push_msg(api->controller, &msg);
}

static bool
inject_tap(struct sc_ai_control_api *api, int32_t x, int32_t y,
           struct sc_size screen_size, uint32_t duration_ms) {
    if (!push_touch(api, AMOTION_EVENT_ACTION_DOWN, x, y, screen_size, 1.f)) {
        return false;
    }
    if (duration_ms > 0) {
        SDL_Delay(duration_ms);
    }
    return push_touch(api, AMOTION_EVENT_ACTION_UP, x, y, screen_size, 0.f);
}

static bool
inject_swipe(struct sc_ai_control_api *api, int32_t x1, int32_t y1, int32_t x2,
             int32_t y2, struct sc_size screen_size, uint32_t duration_ms) {
    if (duration_ms < 50) {
        duration_ms = 50;
    }
    unsigned steps = duration_ms / 16;
    if (steps < 2) {
        steps = 2;
    }
    if (steps > 64) {
        steps = 64;
    }

    if (!push_touch(api, AMOTION_EVENT_ACTION_DOWN, x1, y1, screen_size, 1.f)) {
        return false;
    }
    for (unsigned i = 1; i < steps; ++i) {
        int32_t x = x1 + (int32_t) ((int64_t) (x2 - x1) * (int) i / (int) steps);
        int32_t y = y1 + (int32_t) ((int64_t) (y2 - y1) * (int) i / (int) steps);
        if (!push_touch(api, AMOTION_EVENT_ACTION_MOVE, x, y, screen_size,
                        1.f)) {
            return false;
        }
        SDL_Delay(duration_ms / steps);
    }
    return push_touch(api, AMOTION_EVENT_ACTION_UP, x2, y2, screen_size, 0.f);
}

static bool
inject_key_click(struct sc_ai_control_api *api, enum android_keycode keycode) {
    if (!api->control_enabled || !api->controller) {
        return false;
    }
    struct sc_control_msg down = {
        .type = SC_CONTROL_MSG_TYPE_INJECT_KEYCODE,
        .inject_keycode = {
            .action = AKEY_EVENT_ACTION_DOWN,
            .keycode = keycode,
            .repeat = 0,
            .metastate = 0,
        },
    };
    struct sc_control_msg up = down;
    up.inject_keycode.action = AKEY_EVENT_ACTION_UP;
    return sc_controller_push_msg(api->controller, &down)
        && sc_controller_push_msg(api->controller, &up);
}

static bool
inject_text(struct sc_ai_control_api *api, const char *text) {
    if (!api->control_enabled || !api->controller) {
        return false;
    }
    char *copy = strdup(text);
    if (!copy) {
        LOG_OOM();
        return false;
    }
    struct sc_control_msg msg = {
        .type = SC_CONTROL_MSG_TYPE_INJECT_TEXT,
        .inject_text = { .text = copy },
    };
    if (!sc_controller_push_msg(api->controller, &msg)) {
        free(copy);
        return false;
    }
    return true;
}

static bool
parse_keycode(const char *body, enum android_keycode *out) {
    double num = 0;
    if (json_get_number(body, "keycode", &num)) {
        *out = (enum android_keycode) (int) num;
        return true;
    }
    char name[64];
    if (!json_get_string(body, "keycode", name, sizeof(name))) {
        return false;
    }
    if (!SDL_strcasecmp(name, "BACK")) {
        *out = AKEYCODE_BACK;
    } else if (!SDL_strcasecmp(name, "HOME")) {
        *out = AKEYCODE_HOME;
    } else if (!SDL_strcasecmp(name, "ENTER")) {
        *out = AKEYCODE_ENTER;
    } else if (!SDL_strcasecmp(name, "VOLUME_UP")) {
        *out = AKEYCODE_VOLUME_UP;
    } else if (!SDL_strcasecmp(name, "VOLUME_DOWN")) {
        *out = AKEYCODE_VOLUME_DOWN;
    } else if (!SDL_strcasecmp(name, "POWER")) {
        *out = AKEYCODE_POWER;
    } else if (!SDL_strcasecmp(name, "APP_SWITCH")) {
        *out = AKEYCODE_APP_SWITCH;
    } else {
        return false;
    }
    return true;
}

static void
handle_status(struct sc_ai_control_api *api, sc_socket client) {
    char name_esc[128];
    char serial_esc[128];
    json_escape(api->device_name ? api->device_name : "", name_esc,
                sizeof(name_esc));
    json_escape(api->serial ? api->serial : "", serial_esc, sizeof(serial_esc));

    uint64_t seq = 0;
    struct sc_size size = {0};
    sc_tick ts = 0;
    bool have_frame =
        sc_ai_frame_sink_get_info(api->frame_sink, &seq, &size, &ts);

    char json[1024];
    if (have_frame) {
        snprintf(json, sizeof(json),
                 "{\"ok\":true,\"device_name\":\"%s\",\"serial\":\"%s\","
                 "\"control\":%s,\"video\":true,"
                 "\"frame\":{\"width\":%u,\"height\":%u,\"seq\":%" PRIu64
                 ",\"ts\":%" PRItick "},\"api_version\":1}",
                 name_esc, serial_esc, api->control_enabled ? "true" : "false",
                 size.width, size.height, seq, (sc_tick) SC_TICK_TO_MS(ts));
    } else {
        snprintf(json, sizeof(json),
                 "{\"ok\":true,\"device_name\":\"%s\",\"serial\":\"%s\","
                 "\"control\":%s,\"video\":true,\"frame\":null,"
                 "\"api_version\":1}",
                 name_esc, serial_esc,
                 api->control_enabled ? "true" : "false");
    }
    http_send_json(client, 200, "OK", json);
}

static void
handle_frame(struct sc_ai_control_api *api, sc_socket client,
             const char *query) {
    bool wait_new = false;
    query_get_bool(query, "wait_new", &wait_new);
    uint64_t since_seq = 0;
    query_get_u64(query, "since_seq", &since_seq);
    uint64_t timeout_ms = 5000;
    query_get_u64(query, "timeout_ms", &timeout_ms);

    uint8_t *jpeg = NULL;
    size_t jpeg_size = 0;
    uint64_t seq = 0;
    struct sc_size size = {0};
    sc_tick ts = 0;
    bool ok = sc_ai_frame_sink_copy_jpeg(
        api->frame_sink, &jpeg, &jpeg_size, &seq, &size, &ts, wait_new,
        since_seq, SC_TICK_FROM_MS(timeout_ms));
    if (!ok) {
        http_send_json(client, 404, "Not Found",
                       "{\"ok\":false,\"error\":\"NO_FRAME\","
                       "\"message\":\"no frame available\"}");
        return;
    }

    char extra[256];
    snprintf(extra, sizeof(extra),
             "X-Frame-Seq: %" PRIu64 "\r\n"
             "X-Frame-Width: %u\r\n"
             "X-Frame-Height: %u\r\n"
             "X-Frame-Ts: %" PRItick "\r\n",
             seq, size.width, size.height, (sc_tick) SC_TICK_TO_MS(ts));
    http_send_response(client, 200, "OK", "image/jpeg", jpeg, jpeg_size, extra);
    free(jpeg);
}

static void
send_write_ok(sc_socket client, uint64_t seq) {
    char json[128];
    snprintf(json, sizeof(json),
             "{\"ok\":true,\"seq\":%" PRIu64 ",\"ts\":%" PRItick "}", seq,
             (sc_tick) SC_TICK_TO_MS(sc_tick_now()));
    http_send_json(client, 200, "OK", json);
}

static void
send_error(sc_socket client, int status, const char *code, const char *msg) {
    char json[256];
    char msg_esc[128];
    json_escape(msg, msg_esc, sizeof(msg_esc));
    snprintf(json, sizeof(json),
             "{\"ok\":false,\"error\":\"%s\",\"message\":\"%s\",\"ts\":%" PRItick
             "}",
             code, msg_esc, (sc_tick) SC_TICK_TO_MS(sc_tick_now()));
    const char *st = status == 401   ? "Unauthorized"
                     : status == 400 ? "Bad Request"
                     : status == 503 ? "Service Unavailable"
                                     : "Error";
    http_send_json(client, status, st, json);
}

static bool
frame_size_or_error(struct sc_ai_control_api *api, sc_socket client,
                    struct sc_size *out) {
    uint64_t seq = 0;
    sc_tick ts = 0;
    if (!sc_ai_frame_sink_get_info(api->frame_sink, &seq, out, &ts)
            || !out->width || !out->height) {
        send_error(client, 404, "NO_FRAME", "no frame size yet");
        return false;
    }
    return true;
}

static bool
coords_in_bounds(struct sc_size size, int32_t x, int32_t y) {
    return x >= 0 && y >= 0 && x < size.width && y < size.height;
}

static void
handle_tap(struct sc_ai_control_api *api, sc_socket client, const char *body) {
    if (!api->control_enabled) {
        send_error(client, 503, "NO_CONTROL", "control disabled");
        return;
    }
    struct sc_size size;
    if (!frame_size_or_error(api, client, &size)) {
        return;
    }
    double x = 0, y = 0, duration = 0;
    if (!json_get_number(body, "x", &x) || !json_get_number(body, "y", &y)) {
        send_error(client, 400, "BAD_REQUEST", "x and y required");
        return;
    }
    json_get_number(body, "duration_ms", &duration);
    int32_t ix = (int32_t) x;
    int32_t iy = (int32_t) y;
    if (!coords_in_bounds(size, ix, iy)) {
        send_error(client, 400, "BAD_COORD", "x/y out of frame bounds");
        return;
    }
    if (!inject_tap(api, ix, iy, size, (uint32_t) duration)) {
        send_error(client, 503, "BUSY", "could not inject tap");
        return;
    }
    send_write_ok(client, next_write_seq(api));
}

static void
handle_swipe(struct sc_ai_control_api *api, sc_socket client, const char *body) {
    if (!api->control_enabled) {
        send_error(client, 503, "NO_CONTROL", "control disabled");
        return;
    }
    struct sc_size size;
    if (!frame_size_or_error(api, client, &size)) {
        return;
    }
    double x1 = 0, y1 = 0, x2 = 0, y2 = 0, duration = 300;
    if (!json_get_number(body, "x1", &x1) || !json_get_number(body, "y1", &y1)
            || !json_get_number(body, "x2", &x2)
            || !json_get_number(body, "y2", &y2)) {
        send_error(client, 400, "BAD_REQUEST", "x1,y1,x2,y2 required");
        return;
    }
    json_get_number(body, "duration_ms", &duration);
    int32_t ix1 = (int32_t) x1, iy1 = (int32_t) y1;
    int32_t ix2 = (int32_t) x2, iy2 = (int32_t) y2;
    if (!coords_in_bounds(size, ix1, iy1) || !coords_in_bounds(size, ix2, iy2)) {
        send_error(client, 400, "BAD_COORD", "coordinates out of bounds");
        return;
    }
    if (!inject_swipe(api, ix1, iy1, ix2, iy2, size, (uint32_t) duration)) {
        send_error(client, 503, "BUSY", "could not inject swipe");
        return;
    }
    send_write_ok(client, next_write_seq(api));
}

static void
clamp_coords(struct sc_size size, int32_t *x, int32_t *y) {
    if (*x < 0) {
        *x = 0;
    } else if (*x >= (int32_t) size.width) {
        *x = (int32_t) size.width - 1;
    }
    if (*y < 0) {
        *y = 0;
    } else if (*y >= (int32_t) size.height) {
        *y = (int32_t) size.height - 1;
    }
}

static void
handle_touch(struct sc_ai_control_api *api, sc_socket client, const char *body) {
    if (!api->control_enabled) {
        send_error(client, 503, "NO_CONTROL", "control disabled");
        return;
    }
    struct sc_size size;
    if (!frame_size_or_error(api, client, &size)) {
        return;
    }
    char action[16];
    double x = 0, y = 0;
    if (!json_get_string(body, "action", action, sizeof(action))
            || !json_get_number(body, "x", &x)
            || !json_get_number(body, "y", &y)) {
        send_error(client, 400, "BAD_REQUEST", "action, x, y required");
        return;
    }
    enum android_motionevent_action motion;
    float pressure;
    if (!strcmp(action, "down")) {
        motion = AMOTION_EVENT_ACTION_DOWN;
        pressure = 1.f;
    } else if (!strcmp(action, "move")) {
        motion = AMOTION_EVENT_ACTION_MOVE;
        pressure = 1.f;
    } else if (!strcmp(action, "up")) {
        motion = AMOTION_EVENT_ACTION_UP;
        pressure = 0.f;
    } else if (!strcmp(action, "cancel")) {
        motion = AMOTION_EVENT_ACTION_CANCEL;
        pressure = 0.f;
    } else {
        send_error(client, 400, "BAD_REQUEST",
                   "action must be down|move|up|cancel");
        return;
    }
    int32_t ix = (int32_t) x;
    int32_t iy = (int32_t) y;
    // Live drag often leaves the image edge; clamp instead of rejecting.
    clamp_coords(size, &ix, &iy);
    if (!push_touch(api, motion, ix, iy, size, pressure)) {
        send_error(client, 503, "BUSY", "could not inject touch");
        return;
    }
    send_write_ok(client, next_write_seq(api));
}

static void
handle_key(struct sc_ai_control_api *api, sc_socket client, const char *body) {
    if (!api->control_enabled) {
        send_error(client, 503, "NO_CONTROL", "control disabled");
        return;
    }
    enum android_keycode keycode;
    if (!parse_keycode(body, &keycode)) {
        send_error(client, 400, "BAD_REQUEST", "keycode required");
        return;
    }
    if (!inject_key_click(api, keycode)) {
        send_error(client, 503, "BUSY", "could not inject key");
        return;
    }
    send_write_ok(client, next_write_seq(api));
}

static void
handle_text(struct sc_ai_control_api *api, sc_socket client, const char *body) {
    if (!api->control_enabled) {
        send_error(client, 503, "NO_CONTROL", "control disabled");
        return;
    }
    char text[SC_CONTROL_MSG_INJECT_TEXT_MAX_LENGTH + 1];
    if (!json_get_string(body, "text", text, sizeof(text))) {
        send_error(client, 400, "BAD_REQUEST", "text required");
        return;
    }
    if (!inject_text(api, text)) {
        send_error(client, 503, "BUSY", "could not inject text");
        return;
    }
    send_write_ok(client, next_write_seq(api));
}

static void
handle_back(struct sc_ai_control_api *api, sc_socket client) {
    if (!api->control_enabled) {
        send_error(client, 503, "NO_CONTROL", "control disabled");
        return;
    }
    struct sc_control_msg msg = {
        .type = SC_CONTROL_MSG_TYPE_BACK_OR_SCREEN_ON,
        .back_or_screen_on = { .action = AKEY_EVENT_ACTION_DOWN },
    };
    struct sc_control_msg up = msg;
    up.back_or_screen_on.action = AKEY_EVENT_ACTION_UP;
    if (!sc_controller_push_msg(api->controller, &msg)
            || !sc_controller_push_msg(api->controller, &up)) {
        send_error(client, 503, "BUSY", "could not inject back");
        return;
    }
    send_write_ok(client, next_write_seq(api));
}

static void
handle_home(struct sc_ai_control_api *api, sc_socket client) {
    if (!api->control_enabled) {
        send_error(client, 503, "NO_CONTROL", "control disabled");
        return;
    }
    if (!inject_key_click(api, AKEYCODE_HOME)) {
        send_error(client, 503, "BUSY", "could not inject home");
        return;
    }
    send_write_ok(client, next_write_seq(api));
}

static void
handle_rotate(struct sc_ai_control_api *api, sc_socket client) {
    if (!api->control_enabled) {
        send_error(client, 503, "NO_CONTROL", "control disabled");
        return;
    }
    struct sc_control_msg msg = {
        .type = SC_CONTROL_MSG_TYPE_ROTATE_DEVICE,
    };
    if (!sc_controller_push_msg(api->controller, &msg)) {
        send_error(client, 503, "BUSY", "could not rotate");
        return;
    }
    send_write_ok(client, next_write_seq(api));
}

static void
handle_notification(struct sc_ai_control_api *api, sc_socket client,
                    const char *body) {
    if (!api->control_enabled) {
        send_error(client, 503, "NO_CONTROL", "control disabled");
        return;
    }
    char action[16] = "toggle";
    json_get_string(body, "action", action, sizeof(action));
    struct sc_control_msg msg;
    if (!strcmp(action, "collapse") || !strcmp(action, "close")) {
        msg.type = SC_CONTROL_MSG_TYPE_COLLAPSE_PANELS;
    } else {
        // open / expand / toggle → expand
        msg.type = SC_CONTROL_MSG_TYPE_EXPAND_NOTIFICATION_PANEL;
    }
    if (!sc_controller_push_msg(api->controller, &msg)) {
        send_error(client, 503, "BUSY", "could not toggle notification");
        return;
    }
    send_write_ok(client, next_write_seq(api));
}

static void
handle_app_start(struct sc_ai_control_api *api, sc_socket client,
                 const char *body) {
    if (!api->control_enabled) {
        send_error(client, 503, "NO_CONTROL", "control disabled");
        return;
    }
    char name[256];
    if (!json_get_string(body, "name", name, sizeof(name))
            && !json_get_string(body, "package", name, sizeof(name))) {
        send_error(client, 400, "BAD_REQUEST", "name or package required");
        return;
    }
    char *copy = strdup(name);
    if (!copy) {
        LOG_OOM();
        send_error(client, 503, "BUSY", "oom");
        return;
    }
    struct sc_control_msg msg = {
        .type = SC_CONTROL_MSG_TYPE_START_APP,
        .start_app = { .name = copy },
    };
    if (!sc_controller_push_msg(api->controller, &msg)) {
        free(copy);
        send_error(client, 503, "BUSY", "could not start app");
        return;
    }
    send_write_ok(client, next_write_seq(api));
}

static void
handle_location(struct sc_ai_control_api *api, sc_socket client,
                const char *body) {
    if (!api->control_enabled || !api->controller) {
        send_error(client, 503, "NO_CONTROL", "control disabled");
        return;
    }
    bool enabled = true;
    json_get_bool(body, "enabled", &enabled);

    double lat = 0, lng = 0, accuracy = 10;
    if (enabled) {
        if (!json_get_number(body, "lat", &lat)
                || !json_get_number(body, "lng", &lng)) {
            send_error(client, 400, "BAD_REQUEST", "lat and lng required");
            return;
        }
        if (lat < -90 || lat > 90 || lng < -180 || lng > 180) {
            send_error(client, 400, "BAD_COORD", "lat/lng out of range");
            return;
        }
    }
    json_get_number(body, "accuracy", &accuracy);
    if (accuracy < 0) {
        accuracy = 0;
    }

    struct sc_control_msg msg = {
        .type = SC_CONTROL_MSG_TYPE_SET_FAKE_LOCATION,
        .set_fake_location = {
            .enabled = enabled,
            .lat = lat,
            .lng = lng,
            .accuracy = (float) accuracy,
        },
    };
    if (!sc_controller_push_msg(api->controller, &msg)) {
        send_error(client, 503, "BUSY", "could not set fake location");
        return;
    }
    send_write_ok(client, next_write_seq(api));
}

static char *
adb_shell_capture(const char *serial, const char *command, size_t max_size) {
    assert(serial);
    assert(command);
    assert(max_size > 1);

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

    char *buf = malloc(max_size);
    if (!buf) {
        sc_pipe_close(pout);
        sc_process_close(pid);
        return NULL;
    }
    ssize_t n = sc_pipe_read_all(pout, buf, max_size - 1);
    sc_pipe_close(pout);
    sc_process_close(pid);
    if (n < 0) {
        free(buf);
        return NULL;
    }
    buf[n] = '\0';
    return buf;
}

static bool
adb_shell_run(const char *serial, const char *command) {
    const char *const argv[] = {
        sc_adb_get_executable(), "-s", serial, "shell", command, NULL,
    };
    sc_pid pid = sc_adb_execute(argv, SC_ADB_SILENT);
    if (pid == SC_PROCESS_NONE) {
        return false;
    }
    sc_exit_code code = sc_process_wait(pid, true);
    return code == 0;
}

static bool
shell_quote_single(const char *in, char *out, size_t out_size) {
    if (!in || out_size < 3) {
        return false;
    }
    size_t j = 0;
    out[j++] = '\'';
    for (size_t i = 0; in[i]; ++i) {
        if (in[i] == '\'') {
            // end quote, insert '"'"', reopen quote
            if (j + 5 >= out_size) {
                return false;
            }
            out[j++] = '\'';
            out[j++] = '"';
            out[j++] = '\'';
            out[j++] = '"';
            out[j++] = '\'';
        } else {
            if (j + 2 >= out_size) {
                return false;
            }
            out[j++] = in[i];
        }
    }
    if (j + 1 >= out_size) {
        return false;
    }
    out[j++] = '\'';
    out[j] = '\0';
    return true;
}

static bool
normalize_phone(const char *in, char *out, size_t out_size) {
    if (!in || out_size < 2) {
        return false;
    }
    size_t j = 0;
    for (size_t i = 0; in[i]; ++i) {
        unsigned char c = (unsigned char) in[i];
        if (c == ' ' || c == '-' || c == '(' || c == ')') {
            continue;
        }
        if (!(isdigit(c) || (c == '+' && j == 0))) {
            return false;
        }
        if (j + 1 >= out_size) {
            return false;
        }
        out[j++] = (char) c;
    }
    out[j] = '\0';
    return j >= 5;
}

static bool
find_node_center_by_text(const char *xml, const char *needle, int *cx,
                         int *cy) {
    if (!xml || !needle || !cx || !cy) {
        return false;
    }
    const char *p = xml;
    size_t nlen = strlen(needle);
    while ((p = strstr(p, needle))) {
        const char *node = p;
        while (node > xml && strncmp(node, "<node ", 6) != 0) {
            --node;
        }
        if (strncmp(node, "<node ", 6) != 0) {
            p += nlen;
            continue;
        }
        const char *gt = strchr(node, '>');
        if (!gt || p > gt) {
            p += nlen;
            continue;
        }
        const char *b = strstr(node, "bounds=\"");
        if (!b || b > gt) {
            p += nlen;
            continue;
        }
        int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
        if (sscanf(b, "bounds=\"[%d,%d][%d,%d]\"", &x1, &y1, &x2, &y2) == 4) {
            *cx = (x1 + x2) / 2;
            *cy = (y1 + y2) / 2;
            return true;
        }
        p += nlen;
    }
    return false;
}

static bool
send_sms_via_adb(const char *serial, const char *to, const char *body,
                 char *err, size_t err_size) {
    if (!serial || !serial[0]) {
        snprintf(err, err_size, "no device serial on this window");
        return false;
    }
    char phone[64];
    if (!normalize_phone(to, phone, sizeof(phone))) {
        snprintf(err, err_size, "invalid phone number");
        return false;
    }
    if (!body || !body[0]) {
        snprintf(err, err_size, "body required");
        return false;
    }
    if (strlen(body) > 600) {
        snprintf(err, err_size, "body too long");
        return false;
    }

    char body_q[1400];
    if (!shell_quote_single(body, body_q, sizeof(body_q))) {
        snprintf(err, err_size, "could not escape body");
        return false;
    }

    char start_cmd[1800];
    int n = snprintf(start_cmd, sizeof(start_cmd),
                     "am start -W -a android.intent.action.SENDTO "
                     "-d smsto:%s --es sms_body %s -p com.android.mms",
                     phone, body_q);
    if (n < 0 || (size_t) n >= sizeof(start_cmd)) {
        snprintf(err, err_size, "compose command too long");
        return false;
    }
    if (!adb_shell_run(serial, start_cmd)) {
        // am start -W may return non-zero even when UI opened; continue.
        LOGW("SMS compose start returned non-zero; continuing");
    }

    SDL_Delay(1200);
    adb_shell_run(serial, "uiautomator dump /sdcard/scrcpy_sms.xml");
    char *xml = adb_shell_capture(serial, "cat /sdcard/scrcpy_sms.xml",
                                  512 * 1024);
    if (!xml) {
        snprintf(err, err_size, "could not dump SMS UI");
        return false;
    }

    int cx = 0, cy = 0;
    // Prefer the send action label used by ColorOS / Oplus Messaging.
    bool found = find_node_center_by_text(xml, "发送信息", &cx, &cy)
              || find_node_center_by_text(xml, "发送", &cx, &cy)
              || find_node_center_by_text(xml, "Send", &cx, &cy);
    free(xml);
    if (!found) {
        snprintf(err, err_size, "send button not found in SMS UI");
        return false;
    }

    char tap_cmd[64];
    snprintf(tap_cmd, sizeof(tap_cmd), "input tap %d %d", cx, cy);
    if (!adb_shell_run(serial, tap_cmd)) {
        snprintf(err, err_size, "could not tap send");
        return false;
    }

    SDL_Delay(1500);
    adb_shell_run(serial, "uiautomator dump /sdcard/scrcpy_sms.xml");
    xml = adb_shell_capture(serial, "cat /sdcard/scrcpy_sms.xml", 512 * 1024);
    bool delivered = false;
    if (xml) {
        delivered = strstr(xml, "已送达") != NULL
                 || strstr(xml, "已发送") != NULL
                 || strstr(xml, "Delivered") != NULL
                 || strstr(xml, "Sent") != NULL;
        // Message body still visible in conversation is a weak success signal.
        if (!delivered && body[0] && strstr(xml, body)) {
            delivered = true;
        }
        free(xml);
    }
    if (!delivered) {
        snprintf(err, err_size, "send tapped but delivery not confirmed");
        return false;
    }
    return true;
}

static void
handle_sms_send(struct sc_ai_control_api *api, sc_socket client,
                const char *body) {
    char to[64];
    char text[700];
    if (!json_get_string(body, "to", to, sizeof(to))
            && !json_get_string(body, "phone", to, sizeof(to))
            && !json_get_string(body, "number", to, sizeof(to))) {
        send_error(client, 400, "BAD_REQUEST", "to required");
        return;
    }
    if (!json_get_string(body, "body", text, sizeof(text))
            && !json_get_string(body, "text", text, sizeof(text))
            && !json_get_string(body, "message", text, sizeof(text))) {
        send_error(client, 400, "BAD_REQUEST", "body required");
        return;
    }

    char err[160] = {0};
    if (!send_sms_via_adb(api->serial, to, text, err, sizeof(err))) {
        send_error(client, 503, "SMS_FAILED", err[0] ? err : "sms send failed");
        return;
    }

    char to_esc[128];
    char serial_esc[128];
    json_escape(to, to_esc, sizeof(to_esc));
    json_escape(api->serial ? api->serial : "", serial_esc, sizeof(serial_esc));
    char json[384];
    snprintf(json, sizeof(json),
             "{\"ok\":true,\"serial\":\"%s\",\"to\":\"%s\",\"delivered\":true,"
             "\"seq\":%" PRIu64 ",\"ts\":%" PRItick "}",
             serial_esc, to_esc, next_write_seq(api),
             (sc_tick) SC_TICK_TO_MS(sc_tick_now()));
    http_send_json(client, 200, "OK", json);
}

static void
handle_help(struct sc_ai_control_api *api, sc_socket client) {
    char serial_esc[128];
    json_escape(api->serial ? api->serial : "", serial_esc, sizeof(serial_esc));
    char json[2048];
    snprintf(json, sizeof(json),
             "{"
             "\"ok\":true,"
             "\"base_url\":\"http://127.0.0.1:%u\","
             "\"serial\":\"%s\","
             "\"auth\":%s,"
             "\"endpoints\":["
             "{\"method\":\"GET\",\"path\":\"/v1/status\","
             "\"params\":{},"
             "\"returns\":{\"ok\":true,\"serial\":\"...\",\"control\":true}},"
             "{\"method\":\"GET\",\"path\":\"/v1/help\","
             "\"params\":{},"
             "\"returns\":{\"ok\":true,\"endpoints\":[]}},"
             "{\"method\":\"POST\",\"path\":\"/v1/sms/send\","
             "\"params\":{\"to\":\"15312083732\",\"body\":\"测试\"},"
             "\"returns\":{\"ok\":true,\"serial\":\"...\",\"to\":\"...\","
             "\"delivered\":true}}"
             "]"
             "}",
             (unsigned) api->bind_port, serial_esc,
             (api->token && api->token[0]) ? "\"Bearer <token>\"" : "null");
    http_send_json(client, 200, "OK", json);
}

static void
handle_client(struct sc_ai_control_api *api, sc_socket client) {
    char *buf = malloc(SC_AI_HTTP_BUF_SIZE);
    if (!buf) {
        LOG_OOM();
        net_close(client);
        return;
    }

    size_t got = 0;
    while (got + 1 < SC_AI_HTTP_BUF_SIZE) {
        ssize_t r = net_recv(client, buf + got, SC_AI_HTTP_BUF_SIZE - 1 - got);
        if (r <= 0) {
            break;
        }
        got += (size_t) r;
        buf[got] = '\0';
        if (strstr(buf, "\r\n\r\n")) {
            break;
        }
    }
    buf[got] = '\0';

    char method[16] = {0};
    char target[512] = {0};
    if (sscanf(buf, "%15s %511s", method, target) != 2) {
        send_error(client, 400, "BAD_REQUEST", "malformed request");
        free(buf);
        net_close(client);
        return;
    }

    char *headers = strstr(buf, "\r\n");
    if (headers) {
        headers += 2;
    } else {
        headers = buf + got;
    }

    if (!check_auth(api, headers)) {
        send_error(client, 401, "UNAUTHORIZED", "invalid or missing token");
        free(buf);
        net_close(client);
        return;
    }

    char *body = strstr(buf, "\r\n\r\n");
    if (body) {
        body += 4;
    } else {
        body = "";
    }

    // Content-Length may require reading more body bytes
    const char *cl_hdr = find_header_value(headers, "Content-Length");
    size_t content_length = cl_hdr ? (size_t) strtoul(cl_hdr, NULL, 10) : 0;
    if (content_length > SC_AI_HTTP_MAX_BODY) {
        send_error(client, 400, "BAD_REQUEST", "body too large");
        free(buf);
        net_close(client);
        return;
    }
    size_t body_have = body ? strlen(body) : 0;
    // Note: body may not be null-safe if binary; for our JSON APIs it is text.
    while (body_have < content_length && got + 1 < SC_AI_HTTP_BUF_SIZE) {
        ssize_t r = net_recv(client, buf + got, SC_AI_HTTP_BUF_SIZE - 1 - got);
        if (r <= 0) {
            break;
        }
        got += (size_t) r;
        buf[got] = '\0';
        body = strstr(buf, "\r\n\r\n");
        if (body) {
            body += 4;
            body_have = got - (size_t) (body - buf);
        }
    }

    char path[512];
    char *query = NULL;
    snprintf(path, sizeof(path), "%s", target);
    char *qmark = strchr(path, '?');
    if (qmark) {
        *qmark = '\0';
        query = qmark + 1;
    }

    if (!strcmp(method, "GET") && !strcmp(path, "/v1/status")) {
        handle_status(api, client);
    } else if (!strcmp(method, "GET") && !strcmp(path, "/v1/frame.jpg")) {
        handle_frame(api, client, query);
    } else if (!strcmp(method, "POST") && !strcmp(path, "/v1/input/tap")) {
        handle_tap(api, client, body ? body : "");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/v1/input/swipe")) {
        handle_swipe(api, client, body ? body : "");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/v1/input/touch")) {
        handle_touch(api, client, body ? body : "");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/v1/input/key")) {
        handle_key(api, client, body ? body : "");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/v1/input/text")) {
        handle_text(api, client, body ? body : "");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/v1/input/back")) {
        handle_back(api, client);
    } else if (!strcmp(method, "POST") && !strcmp(path, "/v1/input/home")) {
        handle_home(api, client);
    } else if (!strcmp(method, "POST") && !strcmp(path, "/v1/input/rotate")) {
        handle_rotate(api, client);
    } else if (!strcmp(method, "POST")
               && !strcmp(path, "/v1/input/notification")) {
        handle_notification(api, client, body ? body : "");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/v1/app/start")) {
        handle_app_start(api, client, body ? body : "");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/v1/location")) {
        handle_location(api, client, body ? body : "");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/v1/sms/send")) {
        handle_sms_send(api, client, body ? body : "");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/v1/help")) {
        handle_help(api, client);
    } else if (!strcmp(method, "OPTIONS")) {
        http_send_response(client, 204, "No Content", "text/plain", NULL, 0,
                           "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                           "Access-Control-Allow-Headers: Authorization, "
                           "Content-Type\r\n");
    } else {
        send_error(client, 404, "BAD_REQUEST", "unknown path");
    }

    free(buf);
    net_close(client);
}

struct sc_ai_client_job {
    struct sc_ai_control_api *api;
    sc_socket client;
};

static int
run_ai_client(void *userdata) {
    struct sc_ai_client_job *job = userdata;
    struct sc_ai_control_api *api = job->api;
    sc_socket client = job->client;
    free(job);

    handle_client(api, client);

    sc_mutex_lock(&api->mutex);
    assert(api->client_threads > 0);
    --api->client_threads;
    if (api->client_threads == 0) {
        sc_cond_signal(&api->clients_done);
    }
    sc_mutex_unlock(&api->mutex);
    return 0;
}

static int
run_ai_control_api(void *userdata) {
    struct sc_ai_control_api *api = userdata;

    for (;;) {
        sc_mutex_lock(&api->mutex);
        bool stopped = api->stopped;
        sc_mutex_unlock(&api->mutex);
        if (stopped) {
            break;
        }

        sc_socket client = net_accept(api->server_socket);
        if (client == SC_SOCKET_NONE) {
            break;
        }

        // Handle each connection on its own thread so a long-polling
        // /v1/frame.jpg does not block /v1/input/touch (macOS RST / Errno 54).
        struct sc_ai_client_job *job = malloc(sizeof(*job));
        if (!job) {
            LOG_OOM();
            handle_client(api, client);
            continue;
        }
        job->api = api;
        job->client = client;

        sc_mutex_lock(&api->mutex);
        ++api->client_threads;
        sc_mutex_unlock(&api->mutex);

        SDL_Thread *t = SDL_CreateThread(run_ai_client, "scrcpy-ai-cli", job);
        if (!t) {
            sc_mutex_lock(&api->mutex);
            --api->client_threads;
            if (api->client_threads == 0) {
                sc_cond_signal(&api->clients_done);
            }
            sc_mutex_unlock(&api->mutex);
            LOGW("AI API: could not spawn client thread, handling inline");
            handle_client(api, client);
            free(job);
            continue;
        }
        SDL_DetachThread(t);
    }
    return 0;
}

bool
sc_ai_control_api_init(struct sc_ai_control_api *api,
                       const struct sc_ai_control_api_params *params) {
    assert(params);
    assert(params->frame_sink);
    assert(params->bind_port);

    *api = (struct sc_ai_control_api) {0};
    api->frame_sink = params->frame_sink;
    api->controller = params->controller;
    api->control_enabled = params->control_enabled;
    api->device_name = params->device_name;
    api->serial = params->serial;
    api->bind_addr = params->bind_addr ? params->bind_addr : IPV4_LOCALHOST;
    api->bind_port = params->bind_port;
    api->server_socket = SC_SOCKET_NONE;

    if (params->token && params->token[0]) {
        api->token = strdup(params->token);
        if (!api->token) {
            LOG_OOM();
            return false;
        }
    }

    if (!sc_mutex_init(&api->mutex)) {
        free(api->token);
        return false;
    }
    if (!sc_cond_init(&api->clients_done)) {
        sc_mutex_destroy(&api->mutex);
        free(api->token);
        return false;
    }
    return true;
}

bool
sc_ai_control_api_start(struct sc_ai_control_api *api) {
    api->server_socket = net_socket();
    if (api->server_socket == SC_SOCKET_NONE) {
        LOGE("AI API: could not create socket");
        return false;
    }

    // Large backlog: WebUI opens many short-lived sockets (frame + touch + CORS).
    if (!net_listen(api->server_socket, api->bind_addr, api->bind_port, 128)) {
        LOGE("AI API: could not listen on port %" PRIu16, api->bind_port);
        net_close(api->server_socket);
        api->server_socket = SC_SOCKET_NONE;
        return false;
    }

    if (!sc_thread_create(&api->thread, run_ai_control_api, "scrcpy-ai-api",
                          api)) {
        LOGE("AI API: could not start thread");
        net_close(api->server_socket);
        api->server_socket = SC_SOCKET_NONE;
        return false;
    }

    char ip[16];
    // bind_addr is host-order uint32
    uint32_t a = api->bind_addr;
    snprintf(ip, sizeof(ip), "%u.%u.%u.%u", (a >> 24) & 0xff, (a >> 16) & 0xff,
             (a >> 8) & 0xff, a & 0xff);
    LOGI("AI control API listening on http://%s:%" PRIu16, ip, api->bind_port);
    return true;
}

void
sc_ai_control_api_stop(struct sc_ai_control_api *api) {
    sc_mutex_lock(&api->mutex);
    api->stopped = true;
    sc_mutex_unlock(&api->mutex);
    if (api->server_socket != SC_SOCKET_NONE) {
        net_interrupt(api->server_socket);
    }
}

void
sc_ai_control_api_join(struct sc_ai_control_api *api) {
    if (api->server_socket != SC_SOCKET_NONE) {
        sc_thread_join(&api->thread, NULL);
        // Wait for per-connection workers so destroy is safe.
        sc_mutex_lock(&api->mutex);
        while (api->client_threads > 0) {
            sc_cond_wait(&api->clients_done, &api->mutex);
        }
        sc_mutex_unlock(&api->mutex);
    }
}

void
sc_ai_control_api_destroy(struct sc_ai_control_api *api) {
    if (api->server_socket != SC_SOCKET_NONE) {
        net_close(api->server_socket);
        api->server_socket = SC_SOCKET_NONE;
    }
    free(api->token);
    api->token = NULL;
    sc_cond_destroy(&api->clients_done);
    sc_mutex_destroy(&api->mutex);
}
