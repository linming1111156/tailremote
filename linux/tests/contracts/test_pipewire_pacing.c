#include "capture/tr_capture_pipewire_internal.h"
#include "capture/tr_portal_internal.h"
#include <drm_fourcc.h>
#include <spa/buffer/meta.h>
#include <time.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static struct pw_buffer *incoming;
static int64_t now_us(void) {
    struct timespec ts;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
    return ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}

struct pw_buffer *__wrap_pw_stream_dequeue_buffer(struct pw_stream *stream) {
    (void)stream;
    struct pw_buffer *b = incoming;
    incoming = NULL;
    return b;
}

int __wrap_pw_stream_queue_buffer(struct pw_stream *stream, struct pw_buffer *b) {
    (void)stream;
    (void)b;
    return 0;
}

enum pw_stream_state __wrap_pw_stream_get_state(struct pw_stream *stream, const char **error) {
    (void)stream;
    (void)error;
    return PW_STREAM_STATE_STREAMING;
}

struct sample {
    struct pw_buffer buffer;
    struct spa_buffer spa;
    struct spa_meta meta;
    struct spa_meta_header header;
    struct spa_data data;
    struct spa_chunk chunk;
    uint32_t pixel;
};

struct fixture {
    tr_capture_pw_t pw;
    tr_portal_session_t portal;
    struct pw_loop *loop;
    struct sample samples[2];
    unsigned input, content, step;
    uint32_t pixel;
    int64_t pts_us, delivered_us;
};

static void observe(const tr_frame_t *frame, void *userdata) {
    struct fixture *f = userdata;
    f->delivered_us = now_us();
    f->pts_us = frame->pts_us;
    f->step = frame->settle_step;
    if (!f->step) f->content++;
    memcpy(&f->pixel, frame->shm_data, sizeof(f->pixel));
}

static void setup(struct fixture *f, int fps) {
    f->portal.open = true;
    f->pw = (tr_capture_pw_t){.width = 1, .height = 1, .drm_format = DRM_FORMAT_XRGB8888,
        .portal = &f->portal, .target_fps = fps, .has_format = true, .on_frame = observe, .userdata = f};
    f->pw.stream = (struct pw_stream *)f;
    f->pw.loop = pw_thread_loop_new("pacing-test", NULL);
    CHECK(f->pw.loop && tr_pw_refresh_start(&f->pw));
    f->loop = pw_thread_loop_get_loop(f->pw.loop);
    pw_thread_loop_lock(f->pw.loop);
    pw_loop_enter(f->loop);
    for (unsigned i = 0; i < 2; i++) {
        struct sample *s = &f->samples[i];
        s->chunk = (struct spa_chunk){.size = 4, .stride = 4};
        s->data = (struct spa_data){.type = SPA_DATA_MemPtr, .data = &s->pixel, .maxsize = 4, .chunk = &s->chunk};
        s->meta = (struct spa_meta){.type = SPA_META_Header, .size = sizeof(s->header), .data = &s->header};
        s->spa = (struct spa_buffer){.n_datas = 1, .datas = &s->data, .n_metas = 1, .metas = &s->meta};
        s->buffer.buffer = &s->spa;
    }
}

static void teardown(struct fixture *f) {
    tr_pw_refresh_stop(&f->pw, f->loop);
    pw_loop_leave(f->loop);
    pw_thread_loop_unlock(f->pw.loop);
    pw_thread_loop_destroy(f->pw.loop);
}

static void produce(void *userdata, uint64_t expirations) {
    struct fixture *f = userdata;
    struct sample *s = &f->samples[f->input % 2];
    (void)expirations;
    f->input++;
    s->pixel = f->input;
    s->header.pts = (now_us() - 1000) * 1000;
    incoming = &s->buffer;
    tr_pw_on_process(&f->pw);
}

static void check_rate(unsigned hz, unsigned fps) {
    struct fixture f = {0};
    setup(&f, fps);
    produce(&f, 1);
    CHECK(f.content == 1 && f.pixel == 1);
    int64_t start = f.delivered_us;
    struct spa_source *producer = pw_loop_add_timer(f.loop, produce, &f);
    struct timespec period = {.tv_nsec = 1000000000 / hz};
    CHECK(producer && pw_loop_update_timer(f.loop, producer, &period, &period, false) == 0);
    while (now_us() - start < 1000000) {
        CHECK(pw_loop_iterate(f.loop, 200) > 0);
    }
    pw_loop_destroy_source(f.loop, producer);
    int64_t elapsed = now_us() - start;
    unsigned expected = (unsigned)(elapsed * fps / 1000000);
    CHECK(f.input > expected && f.content >= expected - 3 && f.content <= expected + 1);
    printf("%u Hz to %u fps: %u inputs, %u content frames in %.3f seconds\n",
           hz, fps, f.input, f.content, elapsed / 1000000.0);
    teardown(&f);
}

static void check_pending(void) {
    struct fixture f = {0};
    setup(&f, 10);
    produce(&f, 1);
    CHECK(f.content == 1);
    int64_t first = f.delivered_us;
    usleep(40000);
    produce(&f, 1);
    CHECK(f.content == 1);
    int64_t captured = f.samples[1].header.pts / 1000;
    tr_capture_pw_request_settle(&f.pw);
    CHECK(pw_loop_iterate(f.loop, 0) >= 0);
    CHECK(f.content == 2 && f.pixel == 2 && f.step == 0 && f.pts_us == captured);
    CHECK(f.delivered_us - first < 100000);
    int64_t refreshed = f.delivered_us;

    produce(&f, 1);
    CHECK(f.content == 2);
    captured = f.samples[0].header.pts / 1000;
    while (f.content == 2) {
        CHECK(pw_loop_iterate(f.loop, 150) >= 0 && now_us() - refreshed < 150000);
    }
    CHECK(f.pixel == 3 && f.step == 0 && f.pts_us == captured);
    CHECK(f.delivered_us - refreshed >= 99000);

    tr_capture_pw_request_settle(&f.pw);
    CHECK(pw_loop_iterate(f.loop, 0) >= 0 && f.step == 1);
    usleep(120000);
    produce(&f, 1);
    CHECK(f.content == 4 && f.step == 0 && f.pixel == 4);
    teardown(&f);
}

int main(void) {
    pw_init(NULL, NULL);
    check_pending();
    check_rate(75, 60);
    check_rate(120, 60);
    check_rate(144, 60);
    check_rate(120, 30);
    pw_deinit();
    return 0;
}
