#include "ai_frame_sink.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include <stdio.h>

#include <libavcodec/avcodec.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>

#include "util/log.h"

/** Downcast frame_sink to sc_ai_frame_sink */
#define DOWNCAST(SINK) container_of(SINK, struct sc_ai_frame_sink, frame_sink)

static bool
is_hw_frame(const AVFrame *frame) {
    const AVPixFmtDescriptor *desc =
        av_pix_fmt_desc_get((enum AVPixelFormat) frame->format);
    return desc && (desc->flags & AV_PIX_FMT_FLAG_HWACCEL);
}

static enum AVPixelFormat
normalize_yuvj(enum AVPixelFormat fmt) {
    if (fmt == AV_PIX_FMT_YUVJ420P) {
        return AV_PIX_FMT_YUV420P;
    }
    if (fmt == AV_PIX_FMT_YUVJ422P) {
        return AV_PIX_FMT_YUV422P;
    }
    if (fmt == AV_PIX_FMT_YUVJ444P) {
        return AV_PIX_FMT_YUV444P;
    }
    return fmt;
}

static bool
encode_frame_to_jpeg(const AVFrame *frame, uint8_t jpeg_quality,
                     uint8_t **out_buf, size_t *out_size) {
    assert(frame);
    assert(out_buf);
    assert(out_size);

    if (!frame->data[0] || frame->width <= 0 || frame->height <= 0) {
        return false;
    }

    if (is_hw_frame(frame)) {
        LOGW("AI frame sink: hardware frame cannot be encoded (use software "
             "decoding)");
        return false;
    }

    const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
    if (!codec) {
        LOGE("AI frame sink: MJPEG encoder not found");
        return false;
    }

    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) {
        LOG_OOM();
        return false;
    }

    ctx->width = frame->width;
    ctx->height = frame->height;
    ctx->pix_fmt = AV_PIX_FMT_YUVJ420P;
    ctx->time_base = (AVRational) {1, 25};
    // Map 1-100 → ffmpeg-style qscale 2..31 (lower is higher quality)
    int q = 31 - (jpeg_quality * 29) / 100;
    if (q < 2) {
        q = 2;
    }
    if (q > 31) {
        q = 31;
    }
    ctx->qmin = q;
    ctx->qmax = q;

    AVDictionary *opts = NULL;
    char qstr[8];
    snprintf(qstr, sizeof(qstr), "%d", q);
    av_dict_set(&opts, "q", qstr, 0);

    int open_ret = avcodec_open2(ctx, codec, &opts);
    av_dict_free(&opts);
    if (open_ret < 0) {
        LOGE("AI frame sink: could not open MJPEG encoder");
        avcodec_free_context(&ctx);
        return false;
    }

    enum AVPixelFormat src_fmt =
        normalize_yuvj((enum AVPixelFormat) frame->format);

    AVFrame *yuv = av_frame_alloc();
    if (!yuv) {
        LOG_OOM();
        avcodec_free_context(&ctx);
        return false;
    }

    yuv->format = AV_PIX_FMT_YUVJ420P;
    yuv->width = frame->width;
    yuv->height = frame->height;
    if (av_frame_get_buffer(yuv, 32) < 0) {
        LOG_OOM();
        av_frame_free(&yuv);
        avcodec_free_context(&ctx);
        return false;
    }

    struct SwsContext *sws =
        sws_getContext(frame->width, frame->height, src_fmt, frame->width,
                       frame->height, AV_PIX_FMT_YUVJ420P, SWS_BILINEAR, NULL,
                       NULL, NULL);
    if (!sws) {
        LOGE("AI frame sink: sws_getContext failed");
        av_frame_free(&yuv);
        avcodec_free_context(&ctx);
        return false;
    }

    sws_scale(sws, (const uint8_t *const *) frame->data, frame->linesize, 0,
              frame->height, yuv->data, yuv->linesize);
    sws_freeContext(sws);

    AVPacket *pkt = av_packet_alloc();
    if (!pkt) {
        LOG_OOM();
        av_frame_free(&yuv);
        avcodec_free_context(&ctx);
        return false;
    }

    bool ok = false;
    int ret = avcodec_send_frame(ctx, yuv);
    if (ret >= 0) {
        ret = avcodec_receive_packet(ctx, pkt);
        if (ret >= 0 && pkt->size > 0) {
            uint8_t *buf = malloc((size_t) pkt->size);
            if (!buf) {
                LOG_OOM();
            } else {
                memcpy(buf, pkt->data, (size_t) pkt->size);
                *out_buf = buf;
                *out_size = (size_t) pkt->size;
                ok = true;
            }
        }
    }

    if (!ok) {
        LOGE("AI frame sink: JPEG encode failed");
    }

    av_packet_free(&pkt);
    av_frame_free(&yuv);
    avcodec_free_context(&ctx);
    return ok;
}

static bool
sc_ai_frame_sink_open(struct sc_frame_sink *sink, const AVCodecContext *ctx,
                      const struct sc_stream_session *session) {
    (void) ctx;
    (void) session;
    struct sc_ai_frame_sink *s = DOWNCAST(sink);

    sc_mutex_lock(&s->mutex);
    s->opened = true;
    s->stopped = false;
    sc_mutex_unlock(&s->mutex);
    return true;
}

static void
sc_ai_frame_sink_close(struct sc_frame_sink *sink) {
    struct sc_ai_frame_sink *s = DOWNCAST(sink);

    sc_mutex_lock(&s->mutex);
    s->opened = false;
    s->stopped = true;
    sc_cond_broadcast(&s->cond);
    sc_mutex_unlock(&s->mutex);
}

static enum sc_sink_result
sc_ai_frame_sink_push(struct sc_frame_sink *sink, const AVFrame *frame) {
    struct sc_ai_frame_sink *s = DOWNCAST(sink);

    if (is_hw_frame(frame)) {
        // Skip silently; status will show no usable frame until software
        // decode is used.
        return SC_SINK_OK;
    }

    sc_tick now = sc_tick_now();

    sc_mutex_lock(&s->mutex);
    if (s->stopped) {
        sc_mutex_unlock(&s->mutex);
        return SC_SINK_STOPPED;
    }

    if (s->min_frame_interval > 0 && s->last_push_time
            && now - s->last_push_time < s->min_frame_interval) {
        sc_mutex_unlock(&s->mutex);
        return SC_SINK_OK;
    }

    if (!s->pending) {
        s->pending = av_frame_alloc();
        if (!s->pending) {
            sc_mutex_unlock(&s->mutex);
            LOG_OOM();
            return SC_SINK_KO;
        }
    }

    // Replace pending frame contents
    av_frame_unref(s->pending);
    if (av_frame_ref(s->pending, frame) < 0) {
        sc_mutex_unlock(&s->mutex);
        LOGE("AI frame sink: av_frame_ref failed");
        return SC_SINK_KO;
    }

    s->seq++;
    s->last_push_time = now;
    // Invalidate JPEG cache
    free(s->jpeg);
    s->jpeg = NULL;
    s->jpeg_size = 0;
    s->jpeg_seq = 0;

    sc_cond_broadcast(&s->cond);
    sc_mutex_unlock(&s->mutex);
    return SC_SINK_OK;
}

bool
sc_ai_frame_sink_init(struct sc_ai_frame_sink *s,
                      const struct sc_ai_frame_sink_params *params) {
    assert(params);

    *s = (struct sc_ai_frame_sink) {0};

    if (!sc_mutex_init(&s->mutex)) {
        return false;
    }
    if (!sc_cond_init(&s->cond)) {
        sc_mutex_destroy(&s->mutex);
        return false;
    }

    s->jpeg_quality = params->jpeg_quality ? params->jpeg_quality : 80;
    if (s->jpeg_quality < 1) {
        s->jpeg_quality = 1;
    }
    if (s->jpeg_quality > 100) {
        s->jpeg_quality = 100;
    }

    if (params->max_fps > 0) {
        s->min_frame_interval = SC_TICK_FROM_SEC(1) / params->max_fps;
    }

    static const struct sc_frame_sink_ops ops = {
        .open = sc_ai_frame_sink_open,
        .close = sc_ai_frame_sink_close,
        .push = sc_ai_frame_sink_push,
    };
    s->frame_sink.ops = &ops;
    return true;
}

void
sc_ai_frame_sink_destroy(struct sc_ai_frame_sink *s) {
    sc_mutex_lock(&s->mutex);
    s->stopped = true;
    sc_cond_broadcast(&s->cond);
    sc_mutex_unlock(&s->mutex);

    if (s->pending) {
        av_frame_free(&s->pending);
    }
    free(s->jpeg);
    s->jpeg = NULL;

    sc_cond_destroy(&s->cond);
    sc_mutex_destroy(&s->mutex);
}

bool
sc_ai_frame_sink_get_info(struct sc_ai_frame_sink *s, uint64_t *out_seq,
                          struct sc_size *out_size_px, sc_tick *out_ts) {
    sc_mutex_lock(&s->mutex);
    bool ok = s->pending && s->pending->data[0];
    if (ok) {
        if (out_seq) {
            *out_seq = s->seq;
        }
        if (out_size_px) {
            out_size_px->width = (uint16_t) s->pending->width;
            out_size_px->height = (uint16_t) s->pending->height;
        }
        if (out_ts) {
            *out_ts = s->last_push_time;
        }
    }
    sc_mutex_unlock(&s->mutex);
    return ok;
}

bool
sc_ai_frame_sink_copy_jpeg(struct sc_ai_frame_sink *s, uint8_t **out_buf,
                           size_t *out_size, uint64_t *out_seq,
                           struct sc_size *out_size_px, sc_tick *out_ts,
                           bool wait_new, uint64_t since_seq,
                           sc_tick timeout) {
    assert(out_buf);
    assert(out_size);

    sc_tick deadline = timeout > 0 ? sc_tick_now() + timeout : 0;

    sc_mutex_lock(&s->mutex);

    while (true) {
        if (s->stopped) {
            sc_mutex_unlock(&s->mutex);
            return false;
        }

        bool have = s->pending && s->pending->data[0];
        bool fresh = have && (!wait_new || s->seq > since_seq);
        if (fresh) {
            break;
        }

        if (!wait_new) {
            sc_mutex_unlock(&s->mutex);
            return false;
        }

        if (timeout > 0) {
            sc_tick now = sc_tick_now();
            if (now >= deadline) {
                sc_mutex_unlock(&s->mutex);
                return false;
            }
            sc_cond_timedwait(&s->cond, &s->mutex, deadline);
        } else {
            sc_cond_wait(&s->cond, &s->mutex);
        }
    }

    // Serve cached JPEG if still valid
    if (s->jpeg && s->jpeg_seq == s->seq) {
        uint8_t *buf = malloc(s->jpeg_size);
        if (!buf) {
            sc_mutex_unlock(&s->mutex);
            LOG_OOM();
            return false;
        }
        memcpy(buf, s->jpeg, s->jpeg_size);
        *out_buf = buf;
        *out_size = s->jpeg_size;
        if (out_seq) {
            *out_seq = s->seq;
        }
        if (out_size_px) {
            out_size_px->width = (uint16_t) s->pending->width;
            out_size_px->height = (uint16_t) s->pending->height;
        }
        if (out_ts) {
            *out_ts = s->last_push_time;
        }
        sc_mutex_unlock(&s->mutex);
        return true;
    }

    // Encode under lock would block the decoder; copy frame ref then encode
    // outside.
    AVFrame *copy = av_frame_alloc();
    if (!copy) {
        sc_mutex_unlock(&s->mutex);
        LOG_OOM();
        return false;
    }
    if (av_frame_ref(copy, s->pending) < 0) {
        av_frame_free(&copy);
        sc_mutex_unlock(&s->mutex);
        return false;
    }
    uint64_t seq = s->seq;
    uint16_t w = (uint16_t) s->pending->width;
    uint16_t h = (uint16_t) s->pending->height;
    sc_tick ts = s->last_push_time;
    uint8_t quality = s->jpeg_quality;
    sc_mutex_unlock(&s->mutex);

    uint8_t *jpeg = NULL;
    size_t jpeg_size = 0;
    bool ok = encode_frame_to_jpeg(copy, quality, &jpeg, &jpeg_size);
    av_frame_free(&copy);
    if (!ok) {
        return false;
    }

    // Cache
    sc_mutex_lock(&s->mutex);
    if (s->seq == seq) {
        free(s->jpeg);
        s->jpeg = malloc(jpeg_size);
        if (s->jpeg) {
            memcpy(s->jpeg, jpeg, jpeg_size);
            s->jpeg_size = jpeg_size;
            s->jpeg_seq = seq;
            s->last_jpeg_time = sc_tick_now();
        }
    }
    sc_mutex_unlock(&s->mutex);

    *out_buf = jpeg;
    *out_size = jpeg_size;
    if (out_seq) {
        *out_seq = seq;
    }
    if (out_size_px) {
        out_size_px->width = w;
        out_size_px->height = h;
    }
    if (out_ts) {
        *out_ts = ts;
    }
    return true;
}
