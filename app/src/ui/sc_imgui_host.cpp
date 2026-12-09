#include "ui/sc_imgui_host.h"

#include <stdio.h>
#include <string.h>

#include "imgui.h"
#include "backends/imgui_impl_sdl3.h"
#include "backends/imgui_impl_sdlrenderer3.h"

extern "C" {
#include "util/log.h"
#include "util/sdl.h"
}

struct sc_imgui_host {
    SDL_Window *window;
    SDL_Renderer *renderer;
    ImGuiContext *ctx;
    bool close_requested;
    bool owns_window;
};

static const char *
find_cjk_font(void) {
#ifdef __APPLE__
    static const char *candidates[] = {
        "/System/Library/Fonts/PingFang.ttc",
        "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
        "/System/Library/Fonts/Hiragino Sans GB.ttc",
        "/System/Library/Fonts/STHeiti Light.ttc",
        NULL,
    };
#elif defined(_WIN32)
    static const char *candidates[] = {
        "C:\\Windows\\Fonts\\msyh.ttc",
        "C:\\Windows\\Fonts\\msyhbd.ttc",
        "C:\\Windows\\Fonts\\simhei.ttf",
        NULL,
    };
#else
    static const char *candidates[] = {
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
        NULL,
    };
#endif
    for (int i = 0; candidates[i]; ++i) {
        FILE *f = fopen(candidates[i], "rb");
        if (f) {
            fclose(f);
            return candidates[i];
        }
    }
    return NULL;
}

static void
setup_style_and_font(void) {
    ImGuiStyle &style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.GrabRounding = 3.0f;
    style.ScrollbarRounding = 6.0f;
    style.WindowPadding = ImVec2(14, 14);
    style.FramePadding = ImVec2(10, 6);
    style.ItemSpacing = ImVec2(10, 8);
    ImGui::StyleColorsLight();

    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;

    float dpi_scale = 1.0f;
    // Font size in points; renderer backend handles DPI via DisplayFramebufferScale
    float font_size = 17.0f;

    const char *font_path = find_cjk_font();
    if (font_path) {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        cfg.OversampleV = 2;
        cfg.PixelSnapH = true;
        io.Fonts->AddFontFromFileTTF(font_path, font_size * dpi_scale, &cfg,
                                     io.Fonts->GetGlyphRangesChineseFull());
        LOGI("ImGui font: %s", font_path);
    } else {
        io.Fonts->AddFontDefault();
        LOGW("ImGui: no CJK font found, falling back to default");
    }
}

struct sc_imgui_host *
sc_imgui_host_create(const char *title, int width, int height,
                     SDL_Window *parent, bool always_on_top,
                     int x, int y) {
    uint32_t flags = SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE;
    if (always_on_top) {
        flags |= SDL_WINDOW_ALWAYS_ON_TOP;
    }

    SDL_Window *window = SDL_CreateWindow(title, width, height, flags);
    if (!window) {
        LOGE("ImGui host window: %s", SDL_GetError());
        return nullptr;
    }
    SDL_SetWindowPosition(window, x, y);
    if (parent) {
        SDL_SetWindowParent(window, parent);
    }

    SDL_Renderer *renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) {
        LOGE("ImGui host renderer: %s", SDL_GetError());
        SDL_DestroyWindow(window);
        return nullptr;
    }
    SDL_SetRenderVSync(renderer, 1);

    sc_imgui_host *host = new sc_imgui_host();
    host->window = window;
    host->renderer = renderer;
    host->close_requested = false;
    host->owns_window = true;

    host->ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(host->ctx);
    setup_style_and_font();

    if (!ImGui_ImplSDL3_InitForSDLRenderer(window, renderer)) {
        LOGE("ImGui_ImplSDL3_InitForSDLRenderer failed");
        sc_imgui_host_destroy(host);
        return nullptr;
    }
    if (!ImGui_ImplSDLRenderer3_Init(renderer)) {
        LOGE("ImGui_ImplSDLRenderer3_Init failed");
        sc_imgui_host_destroy(host);
        return nullptr;
    }

    return host;
}

void
sc_imgui_host_destroy(struct sc_imgui_host *host) {
    if (!host) {
        return;
    }
    if (host->ctx) {
        ImGui::SetCurrentContext(host->ctx);
        ImGui_ImplSDLRenderer3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext(host->ctx);
        host->ctx = nullptr;
    }
    if (host->renderer) {
        SDL_DestroyRenderer(host->renderer);
        host->renderer = nullptr;
    }
    if (host->owns_window && host->window) {
        SDL_DestroyWindow(host->window);
        host->window = nullptr;
    }
    delete host;
}

SDL_Window *
sc_imgui_host_window(struct sc_imgui_host *host) {
    return host ? host->window : nullptr;
}

SDL_Renderer *
sc_imgui_host_renderer(struct sc_imgui_host *host) {
    return host ? host->renderer : nullptr;
}

bool
sc_imgui_host_handle_event(struct sc_imgui_host *host, const SDL_Event *event) {
    if (!host || !host->window || !event) {
        return false;
    }

    SDL_WindowID wid = SDL_GetWindowID(host->window);
    bool for_us = false;
    switch (event->type) {
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (event->window.windowID == wid) {
                host->close_requested = true;
                for_us = true;
            }
            break;
        case SDL_EVENT_MOUSE_MOTION:
            for_us = event->motion.windowID == wid;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            for_us = event->button.windowID == wid;
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            for_us = event->wheel.windowID == wid;
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            for_us = event->key.windowID == wid;
            break;
        case SDL_EVENT_TEXT_INPUT:
            for_us = event->text.windowID == wid;
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_EXPOSED:
            for_us = event->window.windowID == wid;
            break;
        default:
            break;
    }

    if (!for_us && event->type != SDL_EVENT_TEXT_INPUT
            && event->type != SDL_EVENT_KEY_DOWN
            && event->type != SDL_EVENT_KEY_UP) {
        // Still let ImGui see global events when our window is focused
        if (SDL_GetWindowFlags(host->window) & SDL_WINDOW_INPUT_FOCUS) {
            for_us = true;
        }
    }

    if (for_us && host->ctx) {
        ImGui::SetCurrentContext(host->ctx);
        ImGui_ImplSDL3_ProcessEvent(event);
    }
    return for_us;
}

bool
sc_imgui_host_begin(struct sc_imgui_host *host) {
    if (!host || !host->window || host->close_requested) {
        return false;
    }
    ImGui::SetCurrentContext(host->ctx);
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    return true;
}

void
sc_imgui_host_end(struct sc_imgui_host *host) {
    if (!host || !host->ctx) {
        return;
    }
    ImGui::SetCurrentContext(host->ctx);
    ImGui::Render();

    float scale = SDL_GetWindowPixelDensity(host->window);
    if (scale <= 0) {
        scale = 1.0f;
    }
    SDL_SetRenderScale(host->renderer, scale, scale);
    SDL_SetRenderDrawColor(host->renderer, 245, 246, 248, 255);
    SDL_RenderClear(host->renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(),
                                          host->renderer);
    SDL_RenderPresent(host->renderer);
}

bool
sc_imgui_host_close_requested(const struct sc_imgui_host *host) {
    return host && host->close_requested;
}
