#include "custom_button_ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imgui.h"

#include "ui/sc_imgui_host.h"

extern "C" {
#include "control_msg.h"
#include "screen.h"
#include "toolbar.h"
#include "util/log.h"
#include "util/str.h"
#include "util/tick.h"
}

// Keep count in sync with header preset_tex[7]
enum { SC_CB_PRESET_ICON_COUNT = 7 };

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
destroy_preset_tex(struct sc_custom_button_editor *ed) {
    for (int i = 0; i < SC_CB_PRESET_ICON_COUNT; ++i) {
        if (ed->preset_tex[i]) {
            SDL_DestroyTexture((SDL_Texture *) ed->preset_tex[i]);
            ed->preset_tex[i] = nullptr;
        }
    }
}

void
sc_cb_editor_close(struct sc_toolbar *tb) {
    if (!tb) {
        return;
    }
    struct sc_custom_button_editor *ed = &tb->editor;
    ed->recording = false;
    destroy_preset_tex(ed);
    sc_device_app_list_destroy(&ed->apps);
    if (ed->host) {
        sc_imgui_host_destroy((sc_imgui_host *) ed->host);
        ed->host = nullptr;
    }
    ed->open = false;
}

void
sc_cb_editor_destroy(struct sc_custom_button_editor *ed) {
    destroy_preset_tex(ed);
    sc_device_app_list_destroy(&ed->apps);
    if (ed->host) {
        sc_imgui_host_destroy((sc_imgui_host *) ed->host);
        ed->host = nullptr;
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
open_host(struct sc_toolbar *tb, const char *title) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (ed->host) {
        SDL_Window *w = sc_imgui_host_window((sc_imgui_host *) ed->host);
        if (w) {
            SDL_SetWindowTitle(w, title);
            SDL_RaiseWindow(w);
        }
        return true;
    }

    int x = 100, y = 80;
    sc_toolbar_popup_initial_position(tb, 460, 620, &x, &y);
    SDL_Window *parent =
        (tb->screen && tb->screen->window) ? tb->screen->window : nullptr;
    sc_imgui_host *host = sc_imgui_host_create(title, 460, 620, parent,
                                               tb->always_on_top, x, y);
    if (!host) {
        return false;
    }
    ed->host = host;

    SDL_Renderer *r = sc_imgui_host_renderer(host);
    for (int i = 0; i < SC_CB_PRESET_ICON_COUNT; ++i) {
        ed->preset_tex[i] =
            sc_toolbar_load_icon_texture(r, PRESET_ICON_FILES[i]);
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
    if (!open_host(tb, "添加自定义按钮")) {
        return false;
    }
    request_apps(tb);
    return true;
}

bool
sc_cb_editor_open_edit(struct sc_toolbar *tb, int button_index) {
    if (button_index < 0 || (size_t) button_index >= tb->custom.count) {
        return false;
    }
    sc_cb_editor_close(tb);
    sc_cb_editor_init(&tb->editor);
    struct sc_custom_button_editor *ed = &tb->editor;
    ed->editing_existing = true;
    ed->edit_index = button_index;
    sc_custom_button_copy(&ed->draft, &tb->custom.buttons[button_index]);
    ed->selected_preset = ed->draft.icon_path[0] ? -1 : 0;
    if (!open_host(tb, "编辑自定义按钮")) {
        return false;
    }
    request_apps(tb);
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
    ed->selected_app = -1;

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
}

static bool
app_matches(const struct sc_device_app *app, const char *filter) {
    if (!filter || !filter[0]) {
        return true;
    }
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
    return strstr(hay, f) != nullptr;
}

static void
apply_preset(struct sc_custom_button_editor *ed, int preset) {
    ed->selected_preset = preset;
    if (preset >= 0 && preset < SC_CB_PRESET_ICON_COUNT) {
        snprintf(ed->draft.icon_path, sizeof(ed->draft.icon_path), "%s",
                 PRESET_ICON_FILES[preset]);
    }
}

static void
SDLCALL
icon_file_callback(void *userdata, const char *const *filelist, int filter) {
    (void) filter;
    struct sc_toolbar *tb = (struct sc_toolbar *) userdata;
    struct sc_custom_button_editor *ed = &tb->editor;
    ed->picking_icon_file = false;
    if (!filelist || !filelist[0]) {
        return;
    }
    sc_strncpy(ed->draft.icon_path, filelist[0], sizeof(ed->draft.icon_path));
    ed->selected_preset = -1;
    snprintf(ed->status, sizeof(ed->status), "已选择自定义图标");
}

// Apply save without destroying the ImGui host (must not run mid-frame).
static bool
apply_save_editor(struct sc_toolbar *tb) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (!ed->draft.package[0]) {
        snprintf(ed->status, sizeof(ed->status), "请先选择一个应用");
        return false;
    }
    if (ed->selected_preset >= 0) {
        apply_preset(ed, ed->selected_preset);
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
        return false;
    }
    sc_custom_buttons_save(&tb->custom);
    sc_toolbar_reload_custom_icons(tb);
    return true;
}

// Apply delete without destroying the ImGui host (must not run mid-frame).
static bool
apply_delete_editor_button(struct sc_toolbar *tb) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (!ed->editing_existing || ed->edit_index < 0) {
        return false;
    }
    // Stop macro if it was playing this button
    if (tb->macro_play.phase != SC_MACRO_PLAY_IDLE
            && tb->macro_play.button_index == ed->edit_index) {
        tb->macro_play.phase = SC_MACRO_PLAY_IDLE;
        tb->macro_play.button_index = -1;
    }
    sc_custom_buttons_remove(&tb->custom, (size_t) ed->edit_index);
    sc_custom_buttons_save(&tb->custom);
    sc_toolbar_reload_custom_icons(tb);
    return true;
}

bool
sc_cb_editor_handle_event(struct sc_toolbar *tb, const SDL_Event *event) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (!ed->open || !ed->host) {
        return false;
    }
    bool handled =
        sc_imgui_host_handle_event((sc_imgui_host *) ed->host, event);
    if (sc_imgui_host_close_requested((sc_imgui_host *) ed->host)) {
        sc_cb_editor_close(tb);
        return true;
    }
    return handled;
}

void
sc_cb_editor_render(struct sc_toolbar *tb) {
    struct sc_custom_button_editor *ed = &tb->editor;
    if (!ed->open || !ed->host) {
        return;
    }
    sc_imgui_host *host = (sc_imgui_host *) ed->host;
    if (!sc_imgui_host_begin(host)) {
        sc_cb_editor_close(tb);
        return;
    }

    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
        | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse
        | ImGuiWindowFlags_NoBringToFrontOnFocus;

    ImGui::Begin("custom_btn_root", nullptr, flags);

    ImGui::TextUnformatted("1. 选择应用");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 90);
    ImGui::InputTextWithHint("##filter", "搜索应用名或包名…", ed->filter,
                             sizeof(ed->filter));
    ImGui::SameLine();
    if (ImGui::Button("刷新", ImVec2(80, 0))) {
        request_apps(tb);
    }

    ImGui::BeginChild("applist", ImVec2(0, 220), ImGuiChildFlags_Borders);
    if (ed->apps_loading) {
        ImGui::TextDisabled("加载中…");
    } else if (!ed->apps_loaded) {
        ImGui::TextDisabled("点击刷新加载应用列表");
    } else {
        int shown = 0;
        for (size_t i = 0; i < ed->apps.count; ++i) {
            const struct sc_device_app *app = &ed->apps.apps[i];
            if (!app_matches(app, ed->filter)) {
                continue;
            }
            shown++;
            char label[256];
            snprintf(label, sizeof(label), "%s%s\n%s",
                     app->system ? "[系统] " : "",
                     app->name ? app->name : "?",
                     app->package ? app->package : "?");
            bool selected = ((int) i == ed->selected_app);
            if (ImGui::Selectable(label, selected)) {
                ed->selected_app = (int) i;
                sc_strncpy(ed->draft.package, app->package,
                           sizeof(ed->draft.package));
                sc_strncpy(ed->draft.label, app->name,
                           sizeof(ed->draft.label));
            }
        }
        if (shown == 0) {
            ImGui::TextDisabled("无匹配应用");
        }
    }
    ImGui::EndChild();

    if (ed->draft.package[0]) {
        ImGui::Text("已选: %s  [%s]",
                    ed->draft.label[0] ? ed->draft.label : "?",
                    ed->draft.package);
    } else {
        ImGui::TextDisabled("已选: （未选择）");
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextUnformatted("2. 点击宏（可选）");
    if (ed->recording) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.25f, 0.25f, 1));
    }
    if (ImGui::Button(ed->recording ? "录制中…" : "开始录制",
                      ImVec2(110, 0))) {
        ed->recording = true;
        ed->last_step_ms = 0;
        snprintf(ed->status, sizeof(ed->status),
                 "录制中：请在手机画面上点击");
    }
    if (ed->recording) {
        ImGui::PopStyleColor();
    }
    ImGui::SameLine();
    if (ImGui::Button("停止", ImVec2(80, 0))) {
        ed->recording = false;
        snprintf(ed->status, sizeof(ed->status), "已停止录制（%zu 步）",
                 ed->draft.step_count);
    }
    ImGui::SameLine();
    if (ImGui::Button("清除", ImVec2(80, 0))) {
        sc_custom_button_clear_steps(&ed->draft);
        ed->recording = false;
        snprintf(ed->status, sizeof(ed->status), "已清除宏");
    }
    ImGui::SameLine();
    ImGui::Text("%zu 步", ed->draft.step_count);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextUnformatted("3. 按钮图标");
    for (int i = 0; i < SC_CB_PRESET_ICON_COUNT; ++i) {
        ImGui::PushID(i);
        bool sel = (ed->selected_preset == i);
        if (sel) {
            ImGui::PushStyleColor(ImGuiCol_Button,
                                 ImVec4(0.75f, 0.85f, 1.0f, 1.0f));
        }
        SDL_Texture *tex = (SDL_Texture *) ed->preset_tex[i];
        if (tex) {
            if (ImGui::ImageButton("##p", (ImTextureID)(intptr_t) tex,
                                   ImVec2(28, 28))) {
                apply_preset(ed, i);
            }
        } else if (ImGui::Button("?", ImVec2(40, 40))) {
            apply_preset(ed, i);
        }
        if (sel) {
            ImGui::PopStyleColor();
        }
        ImGui::SameLine();
        ImGui::PopID();
    }
    ImGui::NewLine();
    if (ImGui::Button("选择本地 PNG…", ImVec2(160, 0))) {
        if (!ed->picking_icon_file) {
            ed->picking_icon_file = true;
            static const SDL_DialogFileFilter filters[] = {
                {"PNG images", "png"},
                {"All files", "*"},
            };
            SDL_ShowOpenFileDialog(
                icon_file_callback, tb,
                sc_imgui_host_window(host), filters, 2, nullptr, false);
        }
    }
    if (ed->selected_preset < 0 && ed->draft.icon_path[0]) {
        ImGui::TextDisabled("%s", ed->draft.icon_path);
    }

    if (ed->status[0]) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", ed->status);
    }

    // Never destroy the ImGui host while a frame is open — defer actions.
    enum {
        CB_ACTION_NONE = 0,
        CB_ACTION_SAVE,
        CB_ACTION_CANCEL,
        CB_ACTION_DELETE,
    } action = CB_ACTION_NONE;

    ImGui::Spacing();
    ImGui::Separator();
    if (ImGui::Button("保存", ImVec2(100, 0))) {
        action = CB_ACTION_SAVE;
    }
    ImGui::SameLine();
    if (ImGui::Button("取消", ImVec2(100, 0))) {
        action = CB_ACTION_CANCEL;
    }
    if (ed->editing_existing) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.2f, 0.2f, 1));
        if (ImGui::Button("删除", ImVec2(100, 0))) {
            action = CB_ACTION_DELETE;
        }
        ImGui::PopStyleColor();
    }

    ImGui::End();
    sc_imgui_host_end(host);

    // Host is still alive here; close only after the frame is finished.
    if (action == CB_ACTION_SAVE) {
        if (apply_save_editor(tb)) {
            sc_cb_editor_close(tb);
            sc_toolbar_sync(tb);
        }
    } else if (action == CB_ACTION_DELETE) {
        if (apply_delete_editor_button(tb)) {
            sc_cb_editor_close(tb);
            sc_toolbar_sync(tb);
        }
    } else if (action == CB_ACTION_CANCEL) {
        sc_cb_editor_close(tb);
    }
}
