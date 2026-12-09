#include "custom_button_ui.h"

#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3_ttf/SDL_ttf.h>

#include "control_msg.h"
#include "events.h"
#include "screen.h"
#include "toolbar.h"
#include "util/log.h"
#include "util/str.h"
#include "util/tick.h"

static const char *const PRESET_ICON_FILES[SC_CB_PRESET_ICON_COUNT] = {
    "phone_icons/default.png",
    "phone_icons/android.png",
    "phone_icons/iphone.png",
    "phone_icons/smartphone.png",
    "phone_icons/tablet.png",
    "phone_icons/devices.png",
    "phone_icons/phonelink.png",
};

void
sc_cb_editor_init(struct sc_custom_button_editor *ed) {
    memset(ed, 0, sizeof(*ed));
    ed->edit_index = -1;
    ed->selected_app = -1;
    ed->selected_preset = 0;
    sc_custom_button_init(&ed->draft);
}

static void
destroy_preset_textures(struct sc_custom_button_editor *ed) {
    for (int i = 0; i < SC_CB_PRESET_ICON_COUNT; ++i) {
        if (ed->preset_tex[i]) {
            SDL_DestroyTexture(ed->preset_tex[i]);
            ed->preset_tex[i] = NULL;
        }
    }
}

void
sc_cb_editor_close(struct sc_toolbar *tb) {
    struct sc_custom_button_editor *ed = &tb->editor;
    ed->recording = false;
    if (ed->filter_editing && ed->window) {
        SDL_StopTextInput(ed->window);
    }
    ed->filter_editing = false;
    destroy_preset_textures(ed);
    sc_device_app_list_destroy(&ed->apps);
    if (ed->renderer) {
        SDL_DestroyRenderer(ed->renderer);
        ed->renderer = NULL;
    }
    if (ed->window) {
        SDL_DestroyWindow(ed->window);
        ed->window = NULL;
    }
    ed->open = false;
}

void
sc_cb_editor_destroy(struct sc_custom_button_editor *ed) {
    // toolbar destroy calls close first; ensure clean
    sc_device_app_list_destroy(&ed->apps);
    destroy_preset_textures(ed);
    if (ed->renderer) {
        SDL_DestroyRenderer(ed->renderer);
        ed->renderer = NULL;
    }
    if (ed->window) {
        SDL_DestroyWindow(ed->window);
        ed->window = NULL;
    }
    memset(ed, 0, sizeof(*ed));
}

static void
request_apps(struct sc_toolbar *tb) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (!tb->controller) {
        snprintf(ed->status, sizeof(ed->status), "无控制通道，无法拉取应用");
        return;
    }
    sc_device_app_list_destroy(&ed->apps);
    ed->apps_loaded = false;
    ed->apps_loading = true;
    ed->selected_app = -1;
    ed->scroll_offset = 0;
    snprintf(ed->status, sizeof(ed->status), "正在加载应用列表…");

    struct sc_control_msg msg;
    msg.type = SC_CONTROL_MSG_TYPE_GET_APPS;
    if (!sc_controller_push_msg(tb->controller, &msg)) {
        ed->apps_loading = false;
        snprintf(ed->status, sizeof(ed->status), "请求应用列表失败");
    }
}

void
sc_toolbar_request_apps(struct sc_toolbar *tb) {
    request_apps(tb);
}

static bool
open_editor_window(struct sc_toolbar *tb, const char *title) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (ed->open && ed->window) {
        SDL_SetWindowTitle(ed->window, title);
        return true;
    }

    int x, y;
    sc_toolbar_popup_initial_position(tb, SC_CB_EDITOR_W, SC_CB_EDITOR_H,
                                      &x, &y);
    uint32_t flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (tb->always_on_top) {
        flags |= SDL_WINDOW_ALWAYS_ON_TOP;
    }
    ed->window = SDL_CreateWindow(title, SC_CB_EDITOR_W, SC_CB_EDITOR_H, flags);
    if (!ed->window) {
        LOGE("Could not create custom button editor: %s", SDL_GetError());
        return false;
    }
    SDL_SetWindowPosition(ed->window, x, y);
    if (tb->screen && tb->screen->window) {
        SDL_SetWindowParent(ed->window, tb->screen->window);
    }
    ed->renderer = SDL_CreateRenderer(ed->window, NULL);
    if (!ed->renderer) {
        LOGE("Could not create editor renderer: %s", SDL_GetError());
        SDL_DestroyWindow(ed->window);
        ed->window = NULL;
        return false;
    }
    SDL_SetRenderDrawBlendMode(ed->renderer, SDL_BLENDMODE_BLEND);

    for (int i = 0; i < SC_CB_PRESET_ICON_COUNT; ++i) {
        ed->preset_tex[i] =
            sc_toolbar_load_icon_texture(ed->renderer, PRESET_ICON_FILES[i]);
    }

    ed->open = true;
    return true;
}

bool
sc_cb_editor_open_new(struct sc_toolbar *tb) {
    if (tb->custom.count >= SC_CUSTOM_BUTTON_MAX) {
        LOGW("Custom button limit reached");
        return false;
    }
    sc_cb_editor_close(tb);
    sc_cb_editor_init(&tb->editor);
    struct sc_custom_button_editor *ed = &tb->editor;
    ed->editing_existing = false;
    ed->edit_index = -1;
    sc_custom_button_init(&ed->draft);
    sc_custom_buttons_generate_id(&tb->custom, ed->draft.id,
                                  sizeof(ed->draft.id));
    if (!open_editor_window(tb, "添加自定义按钮")) {
        return false;
    }
    request_apps(tb);
    sc_cb_editor_render(tb);
    return true;
}

bool
sc_cb_editor_open_edit(struct sc_toolbar *tb, int button_index) {
    if (button_index < 0
            || (size_t) button_index >= tb->custom.count) {
        return false;
    }
    sc_cb_editor_close(tb);
    sc_cb_editor_init(&tb->editor);
    struct sc_custom_button_editor *ed = &tb->editor;
    ed->editing_existing = true;
    ed->edit_index = button_index;
    sc_custom_button_copy(&ed->draft, &tb->custom.buttons[button_index]);
    ed->selected_preset = ed->draft.icon_path[0] ? -1 : 0;
    if (!open_editor_window(tb, "编辑自定义按钮")) {
        return false;
    }
    request_apps(tb);
    sc_cb_editor_render(tb);
    return true;
}

void
sc_cb_editor_set_app_list(struct sc_toolbar *tb,
                          struct sc_device_app_list *list) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (!ed->open) {
        sc_device_app_list_destroy(list);
        free(list);
        return;
    }
    sc_device_app_list_destroy(&ed->apps);
    ed->apps = *list;
    free(list);
    ed->apps_loading = false;
    ed->apps_loaded = true;
    ed->scroll_offset = 0;
    ed->selected_app = -1;

    // Preselect matching package if editing
    if (ed->draft.package[0]) {
        for (size_t i = 0; i < ed->apps.count; ++i) {
            if (!strcmp(ed->apps.apps[i].package, ed->draft.package)) {
                ed->selected_app = (int) i;
                break;
            }
        }
    }

    snprintf(ed->status, sizeof(ed->status), "已加载 %zu 个应用",
             ed->apps.count);
    sc_cb_editor_render(tb);
}

bool
sc_cb_editor_is_recording(const struct sc_toolbar *tb) {
    return tb->editor.open && tb->editor.recording;
}

void
sc_cb_editor_on_click_recorded(struct sc_toolbar *tb, float x_norm,
                               float y_norm) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (!ed->open || !ed->recording) {
        return;
    }
    uint32_t now = (uint32_t) SC_TICK_TO_MS(sc_tick_now());
    uint32_t delay = 0;
    if (ed->draft.step_count > 0 && ed->last_step_ms) {
        delay = now - ed->last_step_ms;
    }
    if (!sc_custom_button_add_step(&ed->draft, x_norm, y_norm, delay)) {
        snprintf(ed->status, sizeof(ed->status), "宏步数已达上限");
        ed->recording = false;
    } else {
        ed->last_step_ms = now;
        snprintf(ed->status, sizeof(ed->status), "录制中… 已记录 %zu 步",
                 ed->draft.step_count);
    }
    sc_cb_editor_render(tb);
}

static bool
app_matches_filter(const struct sc_device_app *app, const char *filter) {
    if (!filter || !filter[0]) {
        return true;
    }
    // case-insensitive substring on name or package
    char f[64];
    char hay[256];
    sc_strncpy(f, filter, sizeof(f));
    for (char *p = f; *p; ++p) {
        *p = (char) tolower((unsigned char) *p);
    }
    snprintf(hay, sizeof(hay), "%s %s", app->name ? app->name : "",
             app->package ? app->package : "");
    for (char *p = hay; *p; ++p) {
        *p = (char) tolower((unsigned char) *p);
    }
    return strstr(hay, f) != NULL;
}

static int
filtered_app_count(const struct sc_custom_button_editor *ed) {
    int n = 0;
    for (size_t i = 0; i < ed->apps.count; ++i) {
        if (app_matches_filter(&ed->apps.apps[i], ed->filter)) {
            n++;
        }
    }
    return n;
}

static int
filtered_to_real(const struct sc_custom_button_editor *ed, int filtered_index) {
    int n = 0;
    for (size_t i = 0; i < ed->apps.count; ++i) {
        if (!app_matches_filter(&ed->apps.apps[i], ed->filter)) {
            continue;
        }
        if (n == filtered_index) {
            return (int) i;
        }
        n++;
    }
    return -1;
}

static SDL_FRect
rect_btn(float x, float y, float w, float h) {
    SDL_FRect r = {x, y, w, h};
    return r;
}

static bool
point_in(const SDL_FRect *r, float x, float y) {
    return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

static void
draw_button(struct sc_toolbar *tb, SDL_Renderer *r, const SDL_FRect *rect,
            const char *label, bool active) {
    SDL_SetRenderDrawColor(r, active ? 66 : 245, active ? 133 : 245,
                           active ? 244 : 245, 255);
    SDL_RenderFillRect(r, rect);
    SDL_SetRenderDrawColor(r, active ? 40 : 180, active ? 90 : 180,
                           active ? 200 : 180, 255);
    SDL_RenderRect(r, rect);
    SDL_Color fg = active ? (SDL_Color){255, 255, 255, 255}
                          : (SDL_Color){40, 40, 40, 255};
    sc_toolbar_render_text_line(tb, r, label, rect->x + 8, rect->y + 6, fg);
}

void
sc_cb_editor_render(struct sc_toolbar *tb) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (!ed->open || !ed->window || !ed->renderer) {
        return;
    }

    SDL_Renderer *r = ed->renderer;
    float scale = SDL_GetWindowPixelDensity(ed->window);
    if (scale == 0) {
        scale = 1.0f;
    }
    SDL_SetRenderScale(r, scale, scale);

    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    SDL_RenderClear(r);
    SDL_SetRenderDrawColor(r, 180, 180, 180, 255);
    SDL_FRect border = {0, 0, SC_CB_EDITOR_W, SC_CB_EDITOR_H};
    SDL_RenderRect(r, &border);

    SDL_Color fg = {40, 40, 40, 255};
    SDL_Color hint = {120, 120, 120, 255};

    float y = 12;
    sc_toolbar_render_text_line(tb, r, "1. 选择应用（搜索后点击）", 16, y,
                                hint);
    y += 22;

    SDL_FRect filter = rect_btn(16, y, SC_CB_EDITOR_W - 120, 28);
    SDL_SetRenderDrawColor(r, 245, 245, 245, 255);
    SDL_RenderFillRect(r, &filter);
    SDL_SetRenderDrawColor(r, ed->filter_editing ? 66 : 180,
                           ed->filter_editing ? 133 : 180,
                           ed->filter_editing ? 244 : 180, 255);
    SDL_RenderRect(r, &filter);
    if (ed->filter[0]) {
        sc_toolbar_render_text_line(tb, r, ed->filter, filter.x + 8,
                                    filter.y + 6, fg);
    } else {
        sc_toolbar_render_text_line(tb, r, "搜索应用名或包名…", filter.x + 8,
                                    filter.y + 6, hint);
    }

    SDL_FRect refresh = rect_btn(SC_CB_EDITOR_W - 96, y, 80, 28);
    draw_button(tb, r, &refresh, "刷新", false);
    y += 36;

    // App list area
    float list_top = y;
    float list_h = 180;
    SDL_FRect list_bg = {16, list_top, SC_CB_EDITOR_W - 32, list_h};
    SDL_SetRenderDrawColor(r, 250, 250, 250, 255);
    SDL_RenderFillRect(r, &list_bg);
    SDL_SetRenderDrawColor(r, 200, 200, 200, 255);
    SDL_RenderRect(r, &list_bg);

    const float row_h = 22;
    int visible_rows = (int) (list_h / row_h);
    int filtered = filtered_app_count(ed);
    if (ed->apps_loading) {
        sc_toolbar_render_text_line(tb, r, "加载中…", 24, list_top + 8, hint);
    } else if (!ed->apps_loaded) {
        sc_toolbar_render_text_line(tb, r, "点击刷新加载应用列表", 24,
                                    list_top + 8, hint);
    } else if (filtered == 0) {
        sc_toolbar_render_text_line(tb, r, "无匹配应用", 24, list_top + 8,
                                    hint);
    } else {
        if (ed->scroll_offset > filtered - visible_rows) {
            ed->scroll_offset = filtered - visible_rows;
        }
        if (ed->scroll_offset < 0) {
            ed->scroll_offset = 0;
        }
        for (int row = 0; row < visible_rows; ++row) {
            int fi = ed->scroll_offset + row;
            if (fi >= filtered) {
                break;
            }
            int ri = filtered_to_real(ed, fi);
            if (ri < 0) {
                break;
            }
            const struct sc_device_app *app = &ed->apps.apps[ri];
            float ry = list_top + row * row_h;
            bool sel = (ri == ed->selected_app);
            if (sel) {
                SDL_FRect hi = {17, ry, SC_CB_EDITOR_W - 34, row_h};
                SDL_SetRenderDrawColor(r, 220, 235, 255, 255);
                SDL_RenderFillRect(r, &hi);
            }
            char line[192];
            snprintf(line, sizeof(line), "%s%s  (%s)",
                     app->system ? "[系统] " : "",
                     app->name ? app->name : "?",
                     app->package ? app->package : "?");
            sc_toolbar_render_text_line(tb, r, line, 24, ry + 3,
                                        sel ? fg : hint);
        }
    }
    y = list_top + list_h + 10;

    char selected[160];
    if (ed->draft.package[0]) {
        snprintf(selected, sizeof(selected), "已选: %s [%s]",
                 ed->draft.label[0] ? ed->draft.label : "?",
                 ed->draft.package);
    } else {
        snprintf(selected, sizeof(selected), "已选: （未选择）");
    }
    sc_toolbar_render_text_line(tb, r, selected, 16, y, fg);
    y += 26;

    sc_toolbar_render_text_line(tb, r, "2. 点击宏（可选）", 16, y, hint);
    y += 22;
    SDL_FRect rec = rect_btn(16, y, 90, 28);
    SDL_FRect stop = rect_btn(114, y, 90, 28);
    SDL_FRect clear = rect_btn(212, y, 90, 28);
    draw_button(tb, r, &rec, ed->recording ? "录制中" : "开始录制",
                ed->recording);
    draw_button(tb, r, &stop, "停止", false);
    draw_button(tb, r, &clear, "清除", false);
    char steps[64];
    snprintf(steps, sizeof(steps), "%zu 步", ed->draft.step_count);
    sc_toolbar_render_text_line(tb, r, steps, 320, y + 6, fg);
    y += 36;

    sc_toolbar_render_text_line(tb, r, "3. 按钮图标", 16, y, hint);
    y += 22;
    for (int i = 0; i < SC_CB_PRESET_ICON_COUNT; ++i) {
        SDL_FRect ir = {16 + i * 44.f, y, 36, 36};
        bool sel = (ed->selected_preset == i);
        SDL_SetRenderDrawColor(r, sel ? 220 : 245, sel ? 235 : 245,
                               sel ? 255 : 245, 255);
        SDL_RenderFillRect(r, &ir);
        SDL_SetRenderDrawColor(r, sel ? 66 : 200, sel ? 133 : 200,
                               sel ? 244 : 200, 255);
        SDL_RenderRect(r, &ir);
        if (ed->preset_tex[i]) {
            SDL_FRect dst = {ir.x + 6, ir.y + 6, 24, 24};
            SDL_SetTextureColorMod(ed->preset_tex[i], 40, 40, 40);
            SDL_RenderTexture(r, ed->preset_tex[i], NULL, &dst);
        }
    }
    y += 44;
    SDL_FRect browse = rect_btn(16, y, 140, 28);
    draw_button(tb, r, &browse, "选择本地 PNG", ed->selected_preset < 0);
    if (ed->draft.icon_path[0] && ed->selected_preset < 0) {
        sc_toolbar_render_text_line(tb, r, ed->draft.icon_path, 168, y + 6,
                                    hint);
    }
    y += 40;

    if (ed->status[0]) {
        sc_toolbar_render_text_line(tb, r, ed->status, 16, y, hint);
    }
    y = SC_CB_EDITOR_H - 48;

    SDL_FRect save = rect_btn(16, y, 100, 32);
    SDL_FRect cancel = rect_btn(128, y, 100, 32);
    draw_button(tb, r, &save, "保存", true);
    draw_button(tb, r, &cancel, "取消", false);
    if (ed->editing_existing) {
        SDL_FRect del = rect_btn(SC_CB_EDITOR_W - 116, y, 100, 32);
        SDL_SetRenderDrawColor(r, 220, 60, 60, 255);
        SDL_RenderFillRect(r, &del);
        SDL_Color white = {255, 255, 255, 255};
        sc_toolbar_render_text_line(tb, r, "删除", del.x + 32, del.y + 7,
                                    white);
    }

    SDL_RenderPresent(r);
}

static void
apply_preset_icon_path(struct sc_custom_button_editor *ed, int preset) {
    ed->selected_preset = preset;
    if (preset >= 0 && preset < SC_CB_PRESET_ICON_COUNT) {
        // Store relative path so load works via resolve_icon_path
        snprintf(ed->draft.icon_path, sizeof(ed->draft.icon_path), "%s",
                 PRESET_ICON_FILES[preset]);
    }
}

static void
save_editor(struct sc_toolbar *tb) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (!ed->draft.package[0]) {
        snprintf(ed->status, sizeof(ed->status), "请先选择一个应用");
        sc_cb_editor_render(tb);
        return;
    }
    if (ed->selected_preset >= 0) {
        apply_preset_icon_path(ed, ed->selected_preset);
    }
    ed->recording = false;

    bool ok;
    if (ed->editing_existing && ed->edit_index >= 0) {
        ok = sc_custom_buttons_update(&tb->custom, (size_t) ed->edit_index,
                                      &ed->draft);
    } else {
        ok = sc_custom_buttons_add(&tb->custom, &ed->draft) >= 0;
    }
    if (!ok) {
        snprintf(ed->status, sizeof(ed->status), "保存失败");
        sc_cb_editor_render(tb);
        return;
    }
    sc_custom_buttons_save(&tb->custom);
    sc_toolbar_reload_custom_icons(tb);
    sc_cb_editor_close(tb);
    sc_toolbar_sync(tb);
    sc_toolbar_render(tb);
}

static void
delete_editor_button(struct sc_toolbar *tb) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (!ed->editing_existing || ed->edit_index < 0) {
        return;
    }
    sc_custom_buttons_remove(&tb->custom, (size_t) ed->edit_index);
    sc_custom_buttons_save(&tb->custom);
    sc_toolbar_reload_custom_icons(tb);
    sc_cb_editor_close(tb);
    sc_toolbar_sync(tb);
    sc_toolbar_render(tb);
}

static void
SDLCALL
icon_file_callback(void *userdata, const char * const *filelist,
                   int filter) {
    (void) filter;
    struct sc_toolbar *tb = userdata;
    struct sc_custom_button_editor *ed = &tb->editor;
    ed->picking_icon_file = false;
    if (!filelist || !filelist[0]) {
        return;
    }
    sc_strncpy(ed->draft.icon_path, filelist[0], sizeof(ed->draft.icon_path));
    ed->selected_preset = -1;
    snprintf(ed->status, sizeof(ed->status), "已选择自定义图标");
    sc_cb_editor_render(tb);
}

bool
sc_cb_editor_handle_event(struct sc_toolbar *tb, const SDL_Event *event) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (!ed->open || !ed->window) {
        return false;
    }

    SDL_WindowID eid = SDL_GetWindowID(ed->window);

    switch (event->type) {
        case SC_EVENT_APP_LIST:
            // handled in toolbar_handle_event before this
            return false;
        case SDL_EVENT_MOUSE_WHEEL:
            if (event->wheel.windowID != eid) {
                return false;
            }
            if (event->wheel.y > 0) {
                ed->scroll_offset -= 3;
            } else if (event->wheel.y < 0) {
                ed->scroll_offset += 3;
            }
            if (ed->scroll_offset < 0) {
                ed->scroll_offset = 0;
            }
            sc_cb_editor_render(tb);
            return true;
        case SDL_EVENT_TEXT_INPUT:
            if (event->text.windowID != eid || !ed->filter_editing) {
                return false;
            }
            {
                size_t cur = strlen(ed->filter);
                size_t add = strlen(event->text.text);
                if (cur + add < sizeof(ed->filter)) {
                    memcpy(ed->filter + cur, event->text.text, add + 1);
                    ed->scroll_offset = 0;
                    sc_cb_editor_render(tb);
                }
            }
            return true;
        case SDL_EVENT_KEY_DOWN:
            if (event->key.windowID != eid) {
                return false;
            }
            if (ed->filter_editing) {
                if (event->key.key == SDLK_BACKSPACE) {
                    size_t n = strlen(ed->filter);
                    if (n > 0) {
                        // erase one UTF-8 codepoint roughly
                        do {
                            ed->filter[--n] = '\0';
                        } while (n > 0
                                 && ((unsigned char) ed->filter[n] & 0xC0)
                                        == 0x80);
                        ed->scroll_offset = 0;
                        sc_cb_editor_render(tb);
                    }
                    return true;
                }
                if (event->key.key == SDLK_RETURN
                        || event->key.key == SDLK_ESCAPE) {
                    ed->filter_editing = false;
                    SDL_StopTextInput(ed->window);
                    sc_cb_editor_render(tb);
                    return true;
                }
            }
            if (event->key.key == SDLK_ESCAPE) {
                sc_cb_editor_close(tb);
                return true;
            }
            return true;
        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            if (event->button.windowID != eid) {
                return false;
            }
            float x = event->button.x;
            float y = event->button.y;

            SDL_FRect filter = rect_btn(16, 34, SC_CB_EDITOR_W - 120, 28);
            SDL_FRect refresh = rect_btn(SC_CB_EDITOR_W - 96, 34, 80, 28);
            if (point_in(&filter, x, y)) {
                ed->filter_editing = true;
                SDL_StartTextInput(ed->window);
                sc_cb_editor_render(tb);
                return true;
            }
            if (ed->filter_editing) {
                ed->filter_editing = false;
                SDL_StopTextInput(ed->window);
            }
            if (point_in(&refresh, x, y)) {
                request_apps(tb);
                sc_cb_editor_render(tb);
                return true;
            }

            float list_top = 70;
            float list_h = 180;
            float row_h = 22;
            int visible_rows = (int) (list_h / row_h);
            if (x >= 16 && x < SC_CB_EDITOR_W - 16
                    && y >= list_top && y < list_top + list_h) {
                int row = (int) ((y - list_top) / row_h);
                if (row >= 0 && row < visible_rows) {
                    int fi = ed->scroll_offset + row;
                    int ri = filtered_to_real(ed, fi);
                    if (ri >= 0) {
                        ed->selected_app = ri;
                        const struct sc_device_app *app = &ed->apps.apps[ri];
                        sc_strncpy(ed->draft.package, app->package,
                                   sizeof(ed->draft.package));
                        sc_strncpy(ed->draft.label, app->name,
                                   sizeof(ed->draft.label));
                        sc_cb_editor_render(tb);
                    }
                }
                return true;
            }

            // Macro buttons roughly at y ~ 292
            float my = 70 + 180 + 10 + 26 + 22;
            SDL_FRect rec = rect_btn(16, my, 90, 28);
            SDL_FRect stop = rect_btn(114, my, 90, 28);
            SDL_FRect clear = rect_btn(212, my, 90, 28);
            if (point_in(&rec, x, y)) {
                ed->recording = true;
                ed->last_step_ms = 0;
                snprintf(ed->status, sizeof(ed->status),
                         "录制中：请在手机画面上点击");
                sc_cb_editor_render(tb);
                return true;
            }
            if (point_in(&stop, x, y)) {
                ed->recording = false;
                snprintf(ed->status, sizeof(ed->status), "已停止录制（%zu 步）",
                         ed->draft.step_count);
                sc_cb_editor_render(tb);
                return true;
            }
            if (point_in(&clear, x, y)) {
                sc_custom_button_clear_steps(&ed->draft);
                ed->recording = false;
                snprintf(ed->status, sizeof(ed->status), "已清除宏");
                sc_cb_editor_render(tb);
                return true;
            }

            float iy = my + 36 + 22;
            for (int i = 0; i < SC_CB_PRESET_ICON_COUNT; ++i) {
                SDL_FRect ir = {16 + i * 44.f, iy, 36, 36};
                if (point_in(&ir, x, y)) {
                    apply_preset_icon_path(ed, i);
                    sc_cb_editor_render(tb);
                    return true;
                }
            }

            float by = iy + 44;
            SDL_FRect browse = rect_btn(16, by, 140, 28);
            if (point_in(&browse, x, y)) {
                if (!ed->picking_icon_file) {
                    ed->picking_icon_file = true;
                    static const SDL_DialogFileFilter filters[] = {
                        { "PNG images", "png" },
                        { "All files", "*" },
                    };
                    SDL_ShowOpenFileDialog(icon_file_callback, tb, ed->window,
                                           filters, 2, NULL, false);
                }
                return true;
            }

            float fy = SC_CB_EDITOR_H - 48;
            SDL_FRect save = rect_btn(16, fy, 100, 32);
            SDL_FRect cancel = rect_btn(128, fy, 100, 32);
            SDL_FRect del = rect_btn(SC_CB_EDITOR_W - 116, fy, 100, 32);
            if (point_in(&save, x, y)) {
                save_editor(tb);
                return true;
            }
            if (point_in(&cancel, x, y)) {
                sc_cb_editor_close(tb);
                return true;
            }
            if (ed->editing_existing && point_in(&del, x, y)) {
                delete_editor_button(tb);
                return true;
            }
            return true;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP:
            return event->button.windowID == eid;
        case SDL_EVENT_MOUSE_MOTION:
            return event->motion.windowID == eid;
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (event->window.windowID == eid) {
                sc_cb_editor_close(tb);
                return true;
            }
            break;
        default:
            break;
    }
    return false;
}
