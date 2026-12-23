#include "ui/api_imgui.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>

#include "imgui.h"

#include "ui/sc_imgui_host.h"

extern "C" {
#include "screen.h"
#include "toolbar.h"
#include "util/log.h"
#include "util/net.h"
#include "util/thread.h"
}

struct sc_api_imgui;

struct sc_api_send_job {
    sc_api_imgui *ui;
    uint16_t port;
    char phone[64];
    char body[700];
};

struct sc_api_imgui {
    sc_imgui_host *host;
    char phone[64];
    char body[700];
    char status[320];
    bool status_ok;
    char docs[2048];
    uint16_t docs_port;
    char docs_serial[64];

    sc_mutex mutex;
    std::atomic_bool closed;
    std::atomic_bool worker_done;
    bool worker_running;
    sc_thread worker;
};

static void
refresh_docs(sc_api_imgui *ui, struct sc_toolbar *tb) {
    const char *serial =
        (tb->serial && tb->serial[0]) ? tb->serial : "(unknown)";
    uint16_t port = tb->ai_api_enabled ? tb->ai_api_port : 0;
    if (port == ui->docs_port && !strcmp(ui->docs_serial, serial)
            && ui->docs[0]) {
        return;
    }
    ui->docs_port = port;
    snprintf(ui->docs_serial, sizeof(ui->docs_serial), "%s", serial);

    if (!port) {
        snprintf(ui->docs, sizeof(ui->docs),
                 "API 未启用\n\n"
                 "请使用 --ai-api=127.0.0.1:PORT 启动窗口。\n"
                 "每个投屏窗口会绑定当前手机的独立 API 端口。\n");
        return;
    }

    snprintf(ui->docs, sizeof(ui->docs),
             "本机 API（当前手机）\n"
             "====================\n"
             "Base URL : http://127.0.0.1:%u\n"
             "Serial   : %s\n"
             "Auth     : 默认无需 Token\n"
             "\n"
             "GET /v1/status\n"
             "  参数: 无\n"
             "  返回: {\"ok\":true,\"serial\":\"...\",\"control\":true,...}\n"
             "\n"
             "GET /v1/help\n"
             "  参数: 无\n"
             "  返回: 接口列表 JSON（含 base_url / endpoints）\n"
             "\n"
             "POST /v1/sms/send\n"
             "  参数 JSON:\n"
             "    {\"to\":\"15312083732\",\"body\":\"测试\"}\n"
             "  也可使用字段 phone/number、text/message\n"
             "  返回 JSON:\n"
             "    {\"ok\":true,\"delivered\":true,\"serial\":\"...\",\"to\":\"...\"}\n"
             "\n"
             "curl 示例\n"
             "---------\n"
             "curl -s http://127.0.0.1:%u/v1/help\n"
             "\n"
             "curl -s -X POST http://127.0.0.1:%u/v1/sms/send \\\n"
             "  -H 'Content-Type: application/json' \\\n"
             "  -d '{\"to\":\"15312083732\",\"body\":\"测试\"}'\n",
             (unsigned) port, serial, (unsigned) port, (unsigned) port);
}

static bool
json_escape(const char *in, char *out, size_t out_size) {
    if (!in || out_size < 1) {
        return false;
    }
    size_t j = 0;
    for (size_t i = 0; in[i]; ++i) {
        unsigned char c = (unsigned char) in[i];
        if (c == '"' || c == '\\') {
            if (j + 3 >= out_size) {
                return false;
            }
            out[j++] = '\\';
            out[j++] = (char) c;
        } else if (c < 0x20) {
            continue;
        } else {
            if (j + 2 >= out_size) {
                return false;
            }
            out[j++] = (char) c;
        }
    }
    out[j] = '\0';
    return true;
}

static bool
http_post_sms(uint16_t port, const char *phone, const char *body,
              char *out_msg, size_t out_msg_size) {
    char phone_esc[128];
    char body_esc[1600];
    if (!json_escape(phone, phone_esc, sizeof(phone_esc))
            || !json_escape(body, body_esc, sizeof(body_esc))) {
        snprintf(out_msg, out_msg_size, "参数转义失败");
        return false;
    }

    char json[1800];
    int jn = snprintf(json, sizeof(json),
                      "{\"to\":\"%s\",\"body\":\"%s\"}", phone_esc, body_esc);
    if (jn < 0 || (size_t) jn >= sizeof(json)) {
        snprintf(out_msg, out_msg_size, "请求体过长");
        return false;
    }

    char req[2200];
    int rn = snprintf(req, sizeof(req),
                      "POST /v1/sms/send HTTP/1.1\r\n"
                      "Host: 127.0.0.1:%u\r\n"
                      "Content-Type: application/json; charset=utf-8\r\n"
                      "Content-Length: %d\r\n"
                      "Connection: close\r\n"
                      "\r\n"
                      "%s",
                      (unsigned) port, jn, json);
    if (rn < 0 || (size_t) rn >= sizeof(req)) {
        snprintf(out_msg, out_msg_size, "HTTP 请求构建失败");
        return false;
    }

    sc_socket sock = net_socket();
    if (sock == SC_SOCKET_NONE) {
        snprintf(out_msg, out_msg_size, "无法创建网络连接");
        return false;
    }
    if (!net_connect(sock, IPV4_LOCALHOST, port)) {
        net_close(sock);
        snprintf(out_msg, out_msg_size, "无法连接本机 API :%u",
                 (unsigned) port);
        return false;
    }
    if (net_send_all(sock, req, (size_t) rn) != (ssize_t) rn) {
        net_close(sock);
        snprintf(out_msg, out_msg_size, "发送请求失败");
        return false;
    }

    char resp[4096];
    size_t got = 0;
    while (got + 1 < sizeof(resp)) {
        ssize_t r = net_recv(sock, resp + got, sizeof(resp) - 1 - got);
        if (r <= 0) {
            break;
        }
        got += (size_t) r;
    }
    net_close(sock);
    resp[got] = '\0';

    const char *payload = strstr(resp, "\r\n\r\n");
    if (payload) {
        payload += 4;
    } else {
        payload = resp;
    }

    bool ok = strstr(resp, "HTTP/1.1 200") == resp
           || strstr(resp, "HTTP/1.0 200") == resp;
    if (strstr(payload, "\"ok\":true") || strstr(payload, "\"ok\": true")) {
        ok = true;
    }
    if (strstr(payload, "\"ok\":false") || strstr(payload, "\"ok\": false")) {
        ok = false;
    }

    const char *msg_key = strstr(payload, "\"message\":\"");
    if (msg_key) {
        msg_key += 11;
        char extracted[240];
        size_t k = 0;
        while (*msg_key && *msg_key != '"' && k + 1 < sizeof(extracted)) {
            if (*msg_key == '\\' && msg_key[1]) {
                msg_key++;
            }
            extracted[k++] = *msg_key++;
        }
        extracted[k] = '\0';
        if (extracted[0]) {
            snprintf(out_msg, out_msg_size, "%s", extracted);
            return ok;
        }
    }

    if (ok) {
        snprintf(out_msg, out_msg_size, "发送成功");
    } else {
        // Truncate raw payload for status line
        char brief[240];
        snprintf(brief, sizeof(brief), "%s",
                 payload[0] ? payload : "发送失败");
        snprintf(out_msg, out_msg_size, "%s", brief);
    }
    return ok;
}

static int
run_sms_send(void *userdata) {
    sc_api_send_job *job = (sc_api_send_job *) userdata;
    sc_api_imgui *ui = job->ui;

    char msg[320];
    bool ok = http_post_sms(job->port, job->phone, job->body, msg, sizeof(msg));

    if (!ui->closed.load()) {
        sc_mutex_lock(&ui->mutex);
        ui->status_ok = ok;
        snprintf(ui->status, sizeof(ui->status), "%s", msg);
        sc_mutex_unlock(&ui->mutex);
    }
    ui->worker_done.store(true);

    delete job;
    return ok ? 0 : 1;
}

void
sc_api_imgui_close(struct sc_toolbar *tb) {
    if (!tb || !tb->api_imgui) {
        return;
    }
    sc_api_imgui *ui = (sc_api_imgui *) tb->api_imgui;
    ui->closed.store(true);
    if (ui->worker_running) {
        sc_thread_join(&ui->worker, nullptr);
        ui->worker_running = false;
    }
    sc_imgui_host_destroy(ui->host);
    sc_mutex_destroy(&ui->mutex);
    delete ui;
    tb->api_imgui = nullptr;
    tb->show_api_panel = false;
    tb->api_window = nullptr;
    tb->api_renderer = nullptr;
}

bool
sc_api_imgui_open(struct sc_toolbar *tb) {
    if (!tb) {
        return false;
    }
    if (tb->api_imgui) {
        SDL_Window *w =
            sc_imgui_host_window(((sc_api_imgui *) tb->api_imgui)->host);
        if (w) {
            SDL_RaiseWindow(w);
        }
        return true;
    }

    const int w = 480;
    const int h = 620;
    int x = 100, y = 100;
    sc_toolbar_popup_initial_position(tb, w, h, &x, &y);

    SDL_Window *parent =
        (tb->screen && tb->screen->window) ? tb->screen->window : nullptr;
    sc_imgui_host *host =
        sc_imgui_host_create("API 接口", w, h, parent, tb->always_on_top, x, y);
    if (!host) {
        return false;
    }

    sc_api_imgui *ui = new (std::nothrow) sc_api_imgui();
    if (!ui) {
        sc_imgui_host_destroy(host);
        return false;
    }
    memset(ui, 0, sizeof(*ui));
    ui->host = host;
    ui->closed.store(false);
    ui->worker_done.store(false);
    ui->status_ok = true;
    snprintf(ui->status, sizeof(ui->status), "填写号码与内容后点击发送");
    if (!sc_mutex_init(&ui->mutex)) {
        sc_imgui_host_destroy(host);
        delete ui;
        return false;
    }

    tb->api_imgui = ui;
    tb->show_api_panel = true;
    tb->api_window = sc_imgui_host_window(host);
    tb->api_renderer = sc_imgui_host_renderer(host);
    return true;
}

bool
sc_api_imgui_is_open(const struct sc_toolbar *tb) {
    return tb && tb->api_imgui;
}

bool
sc_api_imgui_handle_event(struct sc_toolbar *tb, const SDL_Event *event) {
    if (!tb || !tb->api_imgui) {
        return false;
    }
    sc_api_imgui *ui = (sc_api_imgui *) tb->api_imgui;
    bool handled = sc_imgui_host_handle_event(ui->host, event);
    if (sc_imgui_host_close_requested(ui->host)) {
        sc_api_imgui_close(tb);
        return true;
    }
    if (handled && event->type == SDL_EVENT_KEY_DOWN
            && event->key.key == SDLK_ESCAPE && !event->key.repeat) {
        sc_api_imgui_close(tb);
        return true;
    }
    if (handled) {
        sc_api_imgui_render(tb);
    }
    return handled;
}

static void
start_send(struct sc_toolbar *tb, sc_api_imgui *ui) {
    if (!tb->ai_api_enabled || !tb->ai_api_port) {
        sc_mutex_lock(&ui->mutex);
        ui->status_ok = false;
        snprintf(ui->status, sizeof(ui->status),
                 "API 未启用，请用 --ai-api 启动");
        sc_mutex_unlock(&ui->mutex);
        return;
    }
    if (!ui->phone[0]) {
        sc_mutex_lock(&ui->mutex);
        ui->status_ok = false;
        snprintf(ui->status, sizeof(ui->status), "请填写接收手机号");
        sc_mutex_unlock(&ui->mutex);
        return;
    }
    if (!ui->body[0]) {
        sc_mutex_lock(&ui->mutex);
        ui->status_ok = false;
        snprintf(ui->status, sizeof(ui->status), "请填写短信内容");
        sc_mutex_unlock(&ui->mutex);
        return;
    }
    if (ui->worker_running) {
        // Previous job still running
        return;
    }

    sc_api_send_job *job = new (std::nothrow) sc_api_send_job();
    if (!job) {
        sc_mutex_lock(&ui->mutex);
        ui->status_ok = false;
        snprintf(ui->status, sizeof(ui->status), "内存不足");
        sc_mutex_unlock(&ui->mutex);
        return;
    }
    job->ui = ui;
    job->port = tb->ai_api_port;
    snprintf(job->phone, sizeof(job->phone), "%s", ui->phone);
    snprintf(job->body, sizeof(job->body), "%s", ui->body);

    sc_mutex_lock(&ui->mutex);
    ui->status_ok = true;
    snprintf(ui->status, sizeof(ui->status), "发送中…");
    sc_mutex_unlock(&ui->mutex);

    ui->worker_done.store(false);
    if (!sc_thread_create(&ui->worker, run_sms_send, "scrcpy-sms", job)) {
        delete job;
        sc_mutex_lock(&ui->mutex);
        ui->status_ok = false;
        snprintf(ui->status, sizeof(ui->status), "无法启动发送线程");
        sc_mutex_unlock(&ui->mutex);
        return;
    }
    ui->worker_running = true;
}

void
sc_api_imgui_render(struct sc_toolbar *tb) {
    if (!tb || !tb->api_imgui) {
        return;
    }
    sc_api_imgui *ui = (sc_api_imgui *) tb->api_imgui;

    // Reap finished worker so the send button unlocks.
    if (ui->worker_running && ui->worker_done.load()) {
        sc_thread_join(&ui->worker, nullptr);
        ui->worker_running = false;
    }

    if (!sc_imgui_host_begin(ui->host)) {
        sc_api_imgui_close(tb);
        return;
    }

    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize
        | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse
        | ImGuiWindowFlags_NoBringToFrontOnFocus;

    ImGui::Begin("api_root", nullptr, flags);

    // ---- SMS form (top) ----
    ImGui::TextUnformatted("发送短信");
    ImGui::Spacing();

    ImGui::TextUnformatted("接收手机号");
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##phone", "例如 15312083732", ui->phone,
                             sizeof(ui->phone));

    ImGui::TextUnformatted("短信内容");
    ImGui::InputTextMultiline("##body", ui->body, sizeof(ui->body),
                              ImVec2(-1.0f, 80.0f));

    bool busy = ui->worker_running;
    if (busy) {
        ImGui::BeginDisabled();
    }
    if (ImGui::Button("发送短信", ImVec2(-1.0f, 36.0f))) {
        start_send(tb, ui);
    }
    if (busy) {
        ImGui::EndDisabled();
    }

    char status_copy[320];
    bool status_ok;
    sc_mutex_lock(&ui->mutex);
    snprintf(status_copy, sizeof(status_copy), "%s", ui->status);
    status_ok = ui->status_ok;
    sc_mutex_unlock(&ui->mutex);

    ImGui::Spacing();
    if (status_ok) {
        ImGui::TextColored(ImVec4(0.15f, 0.55f, 0.25f, 1.0f), "%s",
                           status_copy);
    } else {
        ImGui::TextColored(ImVec4(0.85f, 0.25f, 0.2f, 1.0f), "%s", status_copy);
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // ---- API docs panel (selectable + copyable) ----
    refresh_docs(ui, tb);
    ImGui::TextUnformatted("API 说明");
    ImGui::SameLine();
    ImGui::TextDisabled("（可选择、复制）");
    if (ImGui::Button("复制全部说明")) {
        ImGui::SetClipboardText(ui->docs);
    }

    // Read-only multiline allows mouse selection + Ctrl/Cmd+C.
    ImGui::InputTextMultiline(
        "##docs", ui->docs, sizeof(ui->docs),
        ImVec2(-1.0f, -1.0f),
        ImGuiInputTextFlags_ReadOnly);

    ImGui::End();
    sc_imgui_host_end(ui->host);
}
