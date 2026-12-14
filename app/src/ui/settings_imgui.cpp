#include "ui/settings_imgui.h"

#include <cstdio>
#include <cstring>

#include "imgui.h"

#include "ui/sc_imgui_host.h"

extern "C" {
#include "screen.h"
#include "toolbar.h"
#include "util/log.h"
}

static const char *const PHONE_ICON_LABELS[] = {
    "默认", "Android", "iPhone", "手机", "平板", "多设备", "互联",
};

static const char *const PHONE_ICON_FILES[] = {
    "phone_icons/default.png",
    "phone_icons/android.png",
    "phone_icons/iphone.png",
    "phone_icons/smartphone.png",
    "phone_icons/tablet.png",
    "phone_icons/devices.png",
    "phone_icons/phonelink.png",
};

enum { SC_SETTINGS_ICON_PX = 40 };

struct sc_settings_imgui {
    sc_imgui_host *host;
    SDL_Texture *icon_tex[SC_PHONE_ICON_COUNT];
    char title_buf[SC_TITLE_MAX];
};

static void
destroy_icons(sc_settings_imgui *s) {
    for (int i = 0; i < SC_PHONE_ICON_COUNT; ++i) {
        if (s->icon_tex[i]) {
            SDL_DestroyTexture(s->icon_tex[i]);
            s->icon_tex[i] = nullptr;
        }
    }
}

void
sc_settings_imgui_close(struct sc_toolbar *tb) {
    if (!tb || !tb->settings_imgui) {
        return;
    }
    sc_settings_imgui *s = (sc_settings_imgui *) tb->settings_imgui;
    destroy_icons(s);
    sc_imgui_host_destroy(s->host);
    delete s;
    tb->settings_imgui = nullptr;
    tb->show_settings_panel = false;
    tb->settings_window = nullptr;
    tb->settings_renderer = nullptr;
}

bool
sc_settings_imgui_open(struct sc_toolbar *tb) {
    if (!tb) {
        return false;
    }
    if (tb->settings_imgui) {
        SDL_Window *w =
            sc_imgui_host_window(((sc_settings_imgui *) tb->settings_imgui)->host);
        if (w) {
            SDL_RaiseWindow(w);
        }
        return true;
    }

    int x = 100, y = 100;
    sc_toolbar_popup_initial_position(tb, 420, 360, &x, &y);

    SDL_Window *parent =
        (tb->screen && tb->screen->window) ? tb->screen->window : nullptr;
    sc_imgui_host *host =
        sc_imgui_host_create("设置", 420, 360, parent, tb->always_on_top, x, y);
    if (!host) {
        return false;
    }

    sc_settings_imgui *s = new sc_settings_imgui();
    memset(s, 0, sizeof(*s));
    s->host = host;

    if (!tb->custom_title[0] && tb->screen && tb->screen->window) {
        const char *cur = SDL_GetWindowTitle(tb->screen->window);
        if (cur) {
            snprintf(tb->custom_title, sizeof(tb->custom_title), "%s", cur);
        }
    }
    snprintf(s->title_buf, sizeof(s->title_buf), "%s",
             tb->custom_title[0] ? tb->custom_title : "");

    SDL_Renderer *r = sc_imgui_host_renderer(host);
    for (int i = 0; i < SC_PHONE_ICON_COUNT; ++i) {
        s->icon_tex[i] =
            sc_toolbar_load_icon_texture(r, PHONE_ICON_FILES[i]);
    }

    tb->settings_imgui = s;
    tb->show_settings_panel = true;
    tb->settings_window = sc_imgui_host_window(host);
    tb->settings_renderer = r;
    return true;
}

bool
sc_settings_imgui_is_open(const struct sc_toolbar *tb) {
    return tb && tb->settings_imgui;
}

bool
sc_settings_imgui_handle_event(struct sc_toolbar *tb, const SDL_Event *event) {
    if (!tb || !tb->settings_imgui) {
        return false;
    }
    sc_settings_imgui *s = (sc_settings_imgui *) tb->settings_imgui;
    bool handled = sc_imgui_host_handle_event(s->host, event);
    if (sc_imgui_host_close_requested(s->host)) {
        sc_settings_imgui_close(tb);
        return true;
    }
    if (handled
            && event->type == SDL_EVENT_KEY_DOWN
            && event->key.key == SDLK_ESCAPE
            && !event->key.repeat) {
        sc_settings_imgui_close(tb);
        return true;
    }
    // Immediate redraw so InputText focus / caret respond without waiting
    // for the next video-frame toolbar tick.
    if (handled) {
        sc_settings_imgui_render(tb);
    }
    return handled;
}

void
sc_settings_imgui_render(struct sc_toolbar *tb) {
    if (!tb || !tb->settings_imgui) {
        return;
    }
    sc_settings_imgui *s = (sc_settings_imgui *) tb->settings_imgui;
    if (!sc_imgui_host_begin(s->host)) {
        sc_settings_imgui_close(tb);
        return;
    }

    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
        | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse
        | ImGuiWindowFlags_NoBringToFrontOnFocus;

    ImGui::Begin("settings_root", nullptr, flags);

    ImGui::TextUnformatted("窗口标题");
    ImGui::SetNextItemWidth(-1.0f);
    bool title_submit = ImGui::InputText(
        "##title", s->title_buf, sizeof(s->title_buf),
        ImGuiInputTextFlags_EnterReturnsTrue);
    if (title_submit || ImGui::IsItemDeactivatedAfterEdit()) {
        sc_toolbar_apply_window_title(tb, s->title_buf);
    }
    if (ImGui::Button("应用标题", ImVec2(120, 0))) {
        sc_toolbar_apply_window_title(tb, s->title_buf);
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextUnformatted("窗口图标");
    ImGui::TextDisabled("点击选择，悬停查看名称");

    const ImGuiStyle &style = ImGui::GetStyle();
    const float icon_sz = (float) SC_SETTINGS_ICON_PX;
    // ImageButton adds FramePadding on each side.
    const float btn_sz = icon_sz + style.FramePadding.x * 2.0f;

    for (int i = 0; i < SC_PHONE_ICON_COUNT; ++i) {
        ImGui::PushID(i);
        bool selected = (tb->selected_phone_icon == i);
        if (selected) {
            ImGui::PushStyleColor(ImGuiCol_Button,
                                 ImVec4(0.75f, 0.85f, 1.0f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                                 ImVec4(0.65f, 0.78f, 1.0f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                                 ImVec4(0.55f, 0.70f, 0.95f, 1.0f));
        }

        ImTextureID tex = s->icon_tex[i]
                              ? (ImTextureID)(intptr_t) s->icon_tex[i]
                              : (ImTextureID)0;
        bool clicked = false;
        if (tex) {
            clicked = ImGui::ImageButton("##icon", tex, ImVec2(icon_sz, icon_sz));
        } else {
            clicked = ImGui::Button("?", ImVec2(btn_sz, btn_sz));
        }
        if (clicked) {
            sc_toolbar_apply_phone_icon(tb, i);
        }

        if (selected) {
            ImGui::PopStyleColor(3);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", PHONE_ICON_LABELS[i]);
        }

        // Wrap when the next icon would cross the window's right padding.
        float window_x2 = ImGui::GetWindowPos().x + ImGui::GetWindowSize().x
                          - style.WindowPadding.x;
        float next_x2 =
            ImGui::GetItemRectMax().x + style.ItemSpacing.x + btn_sz;
        if (i + 1 < SC_PHONE_ICON_COUNT && next_x2 < window_x2) {
            ImGui::SameLine();
        }
        ImGui::PopID();
    }

    if (tb->selected_phone_icon >= 0
            && tb->selected_phone_icon < SC_PHONE_ICON_COUNT) {
        ImGui::Spacing();
        ImGui::Text("当前: %s", PHONE_ICON_LABELS[tb->selected_phone_icon]);
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextDisabled(
        "提示: 贴边隐藏支持左/右/上边缘，鼠标移到该边滑出");

    ImGui::End();
    sc_imgui_host_end(s->host);
}
