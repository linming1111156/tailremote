#include "tailvision.h"
#include "tailrtc_bwe.h"
#include <float.h>
#include <fenv.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "Contract failed at line %d\n", __LINE__); exit(1); } } while (0)

static unsigned heap_calls;
void *checked_malloc(size_t size) { ++heap_calls; return malloc(size); }
void *checked_calloc(size_t n, size_t size) { ++heap_calls; return calloc(n, size); }
void *checked_realloc(void *p, size_t size) { ++heap_calls; return realloc(p, size); }
void checked_free(void *p) { ++heap_calls; free(p); }

static void valid(tailvision_setting setting, tailvision_control control) {
    CHECK(isfinite(setting.quality) && setting.quality >= 0 && setting.quality <= 1);
    CHECK(control == TAILVISION_QUALITY ? setting.bits_per_second == 0 : setting.bits_per_second > 0);
}

static void sessions(tailvision_control control) {
    tailvision_config cfg = { .stream_id = 1, .height = 4320, .bits_per_second = UINT32_MAX,
                              .fps = 3, .control = control, .ten_bit = true };
    CHECK(!tailvision_create(&cfg));
    cfg.width = 7680;
    tailvision_session *s = tailvision_create(&cfg);
    cfg.stream_id++;
    tailvision_session *other = tailvision_create(&cfg);
    CHECK(s && other);
    unsigned before = heap_calls;
    tailvision_frame f = { .fps = UINT16_MAX, .time_ns = UINT64_MAX, .source_ns = UINT64_MAX,
                           .content = { NAN, INFINITY, -DBL_MAX, 0, true, NAN } };
    tailvision_decision d;
    CHECK(!tailvision_decide(s, &f, &d));
    tailvision_ticket id[5];
    tailvision_result r = { .sent = true, .time_ns = UINT64_MAX, .bytes = UINT32_MAX,
                            .has_error = true, .rms_error = INFINITY };
    for (unsigned i = 0; i < 5; ++i) {
        f.time_ns = f.source_ns = (i & 1u) ? i : UINT64_MAX;
        f.bits_per_second = (i & 1u) ? UINT32_MAX : 1;
        f.timestamp = UINT32_MAX;
        CHECK(tailvision_decide(s, &f, &d));
        valid(d.setting, control);
        CHECK(isfinite(d.budget_bytes) && d.budget_bytes >= 0);
        CHECK(isfinite(d.ideal_quality) && d.ideal_quality >= 0 && d.ideal_quality <= 1);
        CHECK(isfinite(d.period) && d.period > 0);
        id[i] = d.ticket;
        CHECK(tailvision_submit(s, id[i], i != 1, i ? DBL_MAX : NAN, i));
        valid(tailvision_current(s), control);
        double wait = NAN;
        bool active = tailvision_next_refresh(s, f.time_ns, &wait);
        CHECK(isfinite(wait) && wait >= 0 && (active || wait == 0));
    }
    CHECK(!tailvision_complete(s, id[0], &r));
    CHECK(!tailvision_complete(other, id[3], &r));
    CHECK(tailvision_complete(s, id[3], &r));
    CHECK(!tailvision_complete(s, id[3], &r));
    r.time_ns = 1;
    CHECK(tailvision_complete(s, id[2], &r));
    tailvision_reset(s);
    f.content = (tailvision_content){ .available = true };
    uint64_t signaling = UINT64_C(0x7ff0000000000001);
    memcpy(&f.content.gradient, &signaling, sizeof(signaling));
    CHECK(feclearexcept(FE_INVALID) == 0);
    CHECK(tailvision_decide(s, &f, &d));
    CHECK(!fetestexcept(FE_INVALID));
    CHECK(tailvision_submit(s, d.ticket, true, 0, 0));
    CHECK(!tailvision_complete(s, id[4], &r));
    CHECK(tailvision_complete(s, d.ticket, &r));
    valid(tailvision_current(s), control);
    double wait = NAN;
    CHECK(!tailvision_next_refresh(NULL, 0, &wait));
    CHECK(!tailvision_next_refresh(s, UINT64_MAX, NULL));
    (void)tailvision_next_refresh(s, UINT64_MAX, &wait);
    CHECK(isfinite(wait) && wait >= 0);
    CHECK(before == heap_calls);
    tailvision_destroy(s);
    tailvision_destroy(other);
}

static void refresh_progress(void) {
    tailvision_config cfg = { .stream_id = 1, .width = 1920, .height = 1200,
                              .bits_per_second = 4000000, .fps = 60, .control = TAILVISION_BITRATE };
    tailvision_session *s = tailvision_create(&cfg);
    CHECK(s);
    tailvision_frame f = { .time_ns = 1000000000, .fps = cfg.fps, .bits_per_second = cfg.bits_per_second,
                           .content = { .available = true, .luma_span = 1 } };
    tailvision_result r = { .sent = true, .bytes = 1000, .has_error = true };
    const double errors[] = {3.01, 3, 3};
    for (unsigned i = 0; i < 3; ++i) {
        tailvision_decision d;
        CHECK(tailvision_decide(s, &f, &d));
        CHECK(tailvision_submit(s, d.ticket, true, 0, 0));
        r.time_ns = f.time_ns + 8000000;
        r.rms_error = errors[i];
        CHECK(tailvision_complete(s, d.ticket, &r));
        double wait;
        CHECK(tailvision_next_refresh(s, r.time_ns, &wait) == (i < 2));
        f.time_ns = r.time_ns + (uint64_t)ceil(wait * 1e9);
        f.refresh = true;
    }
    tailvision_destroy(s);
}

static void planes(void) {
    uint8_t bytes[19] = {0};
    tailvision_analyzer *a = tailvision_analyzer_create();
    CHECK(a);
    unsigned before = heap_calls;
    for (uint8_t size = 1; size <= 2; ++size) {
        uint32_t width = 8u / size;
        CHECK(!tailvision_analyze(a, bytes, sizeof(bytes), 10, 0, 0, size).available);
        CHECK(!tailvision_analyze(a, bytes, sizeof(bytes), SIZE_MAX, width, UINT32_MAX, size).available);
        CHECK(!tailvision_analyze(a, bytes + 1, 17, 10, width, 2, size).available);
        tailvision_content c = tailvision_analyze(a, bytes + 1, 18, 10, width, 2, size);
        CHECK(c.available && isfinite(c.gradient) && isfinite(c.changed) && isfinite(c.moved));
        CHECK(isfinite(c.distance) && isfinite(c.luma_span));
        tailvision_analyzer_reset(a);
    }
    CHECK(before == heap_calls);
    tailvision_analyzer_destroy(a);
}

static void limits(void) {
    unsigned before = heap_calls;
    for (unsigned mode = 0; mode < 2; ++mode) {
        CHECK(!tailvision_bitrate_limit(mode, 0, 0, 0, 0));
        CHECK(tailvision_bitrate_limit(mode, 7680, 4320, UINT16_MAX, 1) == 1);
        uint32_t ceiling = UINT32_MAX - 1u;
        uint32_t value = tailvision_bitrate_limit(mode, UINT32_MAX, UINT32_MAX, UINT16_MAX, ceiling);
        CHECK(value && value <= ceiling);
    }
    CHECK(before == heap_calls);
}

static void feedback(tailrtc_bwe_t *bwe, uint16_t seq, uint8_t count, int64_t sent, int64_t received,
                     bool reordered) {
    CHECK(count == 1 || count == 16);
    uint32_t ref = (uint32_t)(received / 64000);
    size_t len = (22u + count + 3u) & ~3u;
    uint8_t packet[40] = {
        0x8f, 205, 0, (uint8_t)(len / 4 - 1), 0, 0, 0, 1, 0, 0, 0, 2,
        (uint8_t)(seq >> 8), (uint8_t)seq, 0, count,
        (uint8_t)(ref >> 16), (uint8_t)(ref >> 8), (uint8_t)ref, (uint8_t)seq,
        0x20, count, (uint8_t)((received % 64000) / 250)
    };
    for (uint8_t i = 0; i < count; ++i) {
        tailrtc_bwe_on_packet_sent(bwe, seq + i, sent + i * 100, count == 1 ? 1042 : 1200, 0);
        if (i) packet[22 + i] = 8;
    }
    int64_t now = received + (count - 1) * 2000 + 10000;
    if (reordered) {
        packet[20] = 0;
        CHECK(tailrtc_bwe_on_twcc_feedback(bwe, packet, len, now - 1000, NULL) >= 0);
        packet[20] = 0x20;
        packet[19]++;
    }
    CHECK(tailrtc_bwe_on_twcc_feedback(bwe, packet, len, now, NULL) >= 0);
}

static void delivery_recovery(bool reorder) {
    tailrtc_bwe_t bwe;
    tailrtc_bwe_init(&bwe, 300000, 25000000);
    feedback(&bwe, 0, 16, 1000000, 1010000, false);
    uint32_t limited = tailrtc_bwe_burst_bps(&bwe);
    CHECK(limited > 4000000 && limited < 5000000);
    for (int i = 0; i < 260; ++i) {
        int64_t sent = 1100000 + i * 1000000 / 60;
        int64_t queue = i < 120 ? 100000 + i * 1000 : (142 - i) * 10000;
        if (queue < 0) queue = 0;
        feedback(&bwe, 16 + i, 1, sent, sent + 10000 + queue, reorder && i % 60 == 0);
        if (i < 200) CHECK(tailrtc_bwe_burst_bps(&bwe) == limited);
    }
    CHECK(tailrtc_bwe_burst_bps(&bwe) == 0);
}

int main(void) {
    delivery_recovery(false);
    delivery_recovery(true);
    limits();
    sessions(TAILVISION_QUALITY);
    sessions(TAILVISION_BITRATE);
    refresh_progress();
    planes();
    return 0;
}
