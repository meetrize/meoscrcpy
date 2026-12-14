#ifndef SC_AI_CONTROL_API_H
#define SC_AI_CONTROL_API_H

#include "common.h"

#include <stdbool.h>
#include <stdint.h>

#include "ai_frame_sink.h"
#include "controller.h"
#include "util/net.h"
#include "util/thread.h"

struct sc_ai_control_api {
    struct sc_ai_frame_sink *frame_sink;
    struct sc_controller *controller; // may be NULL if !control
    bool control_enabled;

    const char *device_name; // points to server.info.device_name
    const char *serial; // points to server.serial (may be NULL)

    uint32_t bind_addr; // host order, typically IPV4_LOCALHOST
    uint16_t bind_port;
    char *token; // owned, may be NULL

    sc_socket server_socket;
    sc_thread thread;
    sc_mutex mutex;
    sc_cond clients_done;
    bool stopped;
    unsigned client_threads; // in-flight per-connection workers
    uint64_t write_seq;
};

struct sc_ai_control_api_params {
    uint32_t bind_addr;
    uint16_t bind_port;
    const char *token; // copied if non-NULL
    struct sc_ai_frame_sink *frame_sink;
    struct sc_controller *controller; // NULL if control disabled
    bool control_enabled;
    const char *device_name;
    const char *serial;
};

bool
sc_ai_control_api_init(struct sc_ai_control_api *api,
                       const struct sc_ai_control_api_params *params);

bool
sc_ai_control_api_start(struct sc_ai_control_api *api);

void
sc_ai_control_api_stop(struct sc_ai_control_api *api);

void
sc_ai_control_api_join(struct sc_ai_control_api *api);

void
sc_ai_control_api_destroy(struct sc_ai_control_api *api);

#endif
