#ifndef SC_AI_FRAME_SINK_H
#define SC_AI_FRAME_SINK_H

#include "common.h"

#include <stdbool.h>
#include <stdint.h>

#include <libavutil/frame.h>

#include "coords.h"
#include "trait/frame_sink.h"
#include "util/thread.h"
#include "util/tick.h"

struct sc_ai_frame_sink {
    struct sc_frame_sink frame_sink; // frame sink trait

    sc_mutex mutex;
    sc_cond cond;

    AVFrame *pending; // software frame, owned
    uint64_t seq;
    sc_tick last_push_time;
    sc_tick last_jpeg_time;
    bool opened;
    bool stopped;

    /* Cached JPEG of the pending frame (seq-matched) */
    uint8_t *jpeg;
    size_t jpeg_size;
    uint64_t jpeg_seq;

    uint8_t jpeg_quality; // 1-100
    sc_tick min_frame_interval; // from --ai-max-fps
};

struct sc_ai_frame_sink_params {
    uint8_t jpeg_quality; // 1-100, default 80
    unsigned max_fps; // 0 = unlimited, default 5
};

bool
sc_ai_frame_sink_init(struct sc_ai_frame_sink *s,
                      const struct sc_ai_frame_sink_params *params);

void
sc_ai_frame_sink_destroy(struct sc_ai_frame_sink *s);

/**
 * Copy the latest JPEG into out_buf/out_size (caller frees with free()).
 * If wait_new and since_seq are set, block until a newer frame or timeout.
 * Returns false on timeout / no frame / encode failure.
 */
bool
sc_ai_frame_sink_copy_jpeg(struct sc_ai_frame_sink *s,
                           uint8_t **out_buf, size_t *out_size,
                           uint64_t *out_seq, struct sc_size *out_size_px,
                           sc_tick *out_ts,
                           bool wait_new, uint64_t since_seq,
                           sc_tick timeout);

bool
sc_ai_frame_sink_get_info(struct sc_ai_frame_sink *s,
                          uint64_t *out_seq, struct sc_size *out_size_px,
                          sc_tick *out_ts);

#endif
