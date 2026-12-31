#include "tailrtc_internal.h"
#include "test_common.h"

#include <stdlib.h>
#include <string.h>
#if defined(__APPLE__)
#include <time.h>
#endif

typedef struct {
    uint8_t packet[128];
    unsigned expected_max;
    int count;
} playout_packet_t;

static uint8_t *acquire_packet(void *ctx, size_t *cap)
{
    playout_packet_t *packet = ctx;
    *cap = sizeof(packet->packet);
    return packet->packet;
}

static int check_packet(void *ctx, size_t len)
{
    playout_packet_t *packet = ctx;
    const uint8_t *p = packet->packet;
    CHECK(len >= 21u && p[0] == 0x90u);
    CHECK(tailrtc_rd_be16(p + 12) == 0xBEDEu);
    CHECK(p[16] == 0x52u && p[17] == 0u);
    CHECK((((unsigned)p[18] & 15u) << 8 | p[19]) == packet->expected_max);
    packet->count++;
    return 0;
}

static void check_playout(tailrtc_t *rtc, unsigned max_10ms)
{
    playout_packet_t packet = {.expected_max = max_10ms};
    const uint8_t frame[] = {0, 0, 0, 1, 0x41, 0x80};
    CHECK(tailrtc_h264_packetize_frame(&rtc->rtp_sender, frame, sizeof(frame),
          0, 90000u, 0, NULL, 0, NULL, 0, acquire_packet, check_packet, &packet) == 1);
    CHECK(packet.count == 1);
}

static tailrtc_t *loopback_video(void)
{
    tailrtc_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    tailrtc_t *rtc = tailrtc_create(&cfg);
    CHECK(rtc != NULL);

    tailrtc_srtp_keys_t keys;
    memset(&keys, 0x33, sizeof(keys));
    keys.profile = TAILRTC_SRTP_AES128_CM_HMAC_SHA1_80;
    keys.local_key_len = 30u;
    keys.remote_key_len = 30u;
    tailrtc_srtp_t *srtp = tailrtc_srtp_create(&keys);
    CHECK(srtp != NULL);

    struct sockaddr_storage norm;
    socklen_t norm_len = 0;
    struct sockaddr_in dst4;
    memset(&dst4, 0, sizeof(dst4));
    dst4.sin_family = AF_INET;
    dst4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    dst4.sin_port = htons(tailrtc_local_port(rtc));
    struct sockaddr_storage raw;
    memset(&raw, 0, sizeof(raw));
    memcpy(&raw, &dst4, sizeof(dst4));
    CHECK(tailrtc_normalize_peer_addr(rtc, &raw, &norm, &norm_len) == 0);

    rtc->remote_addr = norm;
    rtc->remote_addr_len = norm_len;
    rtc->has_remote_addr = 1;
    rtc->io_rtt_ms = 2.0;
    rtc->bwe.min_rtt_ms = 2.0;
    rtc->bwe.target_bps = 4000000u;
    atomic_store(&rtc->srtp, srtp);
    atomic_store(&rtc->connected, 1);
    atomic_store(&rtc->video_enabled, 1);
    tailrtc_rtp_sender_init(&rtc->rtp_sender, 0x11223344u, 96u, 1180u);

    return rtc;
}

typedef struct {
    tailrtc_t *rtc;
    tailrtc_video_frame_t frame;
    int packets;
} frame_writer_t;

#if defined(_WIN32)
static DWORD WINAPI send_idr(void *arg)
#else
static void *send_idr(void *arg)
#endif
{
    frame_writer_t *writer = arg;
    writer->packets = tailrtc_send_video_frame_ex(writer->rtc, &writer->frame);
    return 0;
}

static void test_video_expiry_frame_boundary(void)
{
    tailrtc_t *rtc = loopback_video();
    static const uint8_t idr[96000] = {0, 0, 0, 1, 0x26, 0x01, 0x80};
    tailrtc_video_frame_t frame = {.codec = TAILRTC_CODEC_H265, .data = idr, .len = 7,
                                  .rtp_timestamp_90khz = 90000, .is_keyframe = 1};
    CHECK(tailrtc_send_video_frame_ex(rtc, &frame) == 1);
    uint32_t idx;
    tailrtc_slab_slot_t *old = tailrtc_slab_peek_slot(&rtc->tx_slab, &idx);
    CHECK(old != NULL);
    old->enqueue_ms -= 300;

    frame_writer_t writer = {.rtc = rtc, .frame = frame};
    writer.frame.len = sizeof(idr);
    writer.frame.rtp_timestamp_90khz += 1500;
    const uint16_t first = rtc->rtp_sender.seq;
#if defined(_WIN32)
    HANDLE thread = CreateThread(NULL, 0, send_idr, &writer, 0, NULL);
    CHECK(thread != NULL);
#else
    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, send_idr, &writer) == 0);
#endif
    uint64_t deadline = tailrtc_now_ms() + 1000;
    while (tailrtc_slab_used(&rtc->tx_slab) < 2) CHECK(tailrtc_now_ms() < deadline);
    rtc->bwe.target_bps = 300000u;
    rtc->pacer_last_us = tailrtc_now_us();
    rtc->pacer_tokens_bytes = -16384;
    tailrtc_drain_tx_slab(rtc);
#if defined(_WIN32)
    CHECK(WaitForSingleObject(thread, 1000) == WAIT_OBJECT_0);
    CloseHandle(thread);
#else
    CHECK(pthread_join(thread, NULL) == 0);
#endif
    CHECK(writer.packets > 1);

    frame.rtp_timestamp_90khz += 3000;
    CHECK(tailrtc_send_video_frame_ex(rtc, &frame) == 1);
    int received = 0;
    uint8_t packet[2048];
    deadline = tailrtc_now_ms() + 1000;
    for (;;) {
        CHECK(tailrtc_now_ms() < deadline);
        if (tailrtc_slab_used(&rtc->tx_slab)) {
            rtc->pacer_tokens_bytes = 65536;
            tailrtc_drain_tx_slab(rtc);
        }
        ssize_t n = tailrtc_recvfrom(rtc->sock, packet, sizeof(packet), 0, NULL, NULL);
        if (n < 0) continue;
        CHECK(n >= 12);
        uint32_t stamp = tailrtc_rd_be32(packet + 4);
        if (stamp == frame.rtp_timestamp_90khz) break;
        CHECK(stamp == writer.frame.rtp_timestamp_90khz);
        CHECK(tailrtc_rd_be16(packet + 2) == (uint16_t)(first + received));
        received++;
    }
    CHECK(received == 0 || received == writer.packets);
    tailrtc_destroy(rtc);
}

static void test_clean_lan_post_idr_pacer_debt_bound(void)
{
    tailrtc_t *rtc = loopback_video();
    const size_t idr_len = 560000u;
    uint8_t *idr = (uint8_t *)calloc(1, 4u + idr_len);
    CHECK(idr != NULL);
    idr[3] = 1u;
    idr[4] = 0x65u;
    tailrtc_video_frame_t vf;
    memset(&vf, 0, sizeof(vf));
    vf.codec = TAILRTC_CODEC_H264;
    vf.data = idr;
    vf.len = 4u + idr_len;
    vf.rtp_timestamp_90khz = 90000u;
    vf.is_keyframe = 1;

    CHECK(tailrtc_send_video_frame_ex(rtc, &vf) > 450);
    CHECK(tailrtc_drain_tx_slab(rtc) == 0);
    CHECK(tailrtc_slab_used(&rtc->tx_slab) == 0u);
    CHECK(rtc->pacer_tokens_bytes >= -32768.0);

    uint8_t sink[2048];
    while (tailrtc_recvfrom(rtc->sock, sink, sizeof(sink), 0, NULL, NULL) > 0) {}

    rtc->pacer_last_us -= 5000ULL;
    const size_t p_len = 16000u;
    idr[4] = 0x41u;
    vf.len = 4u + p_len;
    vf.rtp_timestamp_90khz = 91500u;
    vf.is_keyframe = 0;
    CHECK(tailrtc_send_video_frame_ex(rtc, &vf) > 10);
    CHECK(tailrtc_drain_tx_slab(rtc) == 0);
    CHECK(tailrtc_slab_used(&rtc->tx_slab) == 0u);
    CHECK(rtc->pacer_next_wait_us == 0ULL);

    atomic_store(&rtc->audio_enabled, 1);
    rtc->last_audio_send_us = tailrtc_now_us();
    rtc->bwe.burst_delivery_bps = 150000000.0;
    idr[4] = 0x65u;
    vf.len = 4u + idr_len;
    vf.rtp_timestamp_90khz = 93000u;
    vf.is_keyframe = 1;
    CHECK(tailrtc_send_video_frame_ex(rtc, &vf) > 450);
    do {
        rtc->pacer_last_us -= 50000ULL;
        uint64_t before = rtc->bytes_sent;
        int result = tailrtc_drain_tx_slab(rtc);
        uint64_t burst = rtc->bytes_sent - before;
        CHECK(burst > 0 && burst <= 16384u);
        while (tailrtc_recvfrom(rtc->sock, sink, sizeof(sink), 0, NULL, NULL) > 0) {}
        if (result == 0) break;
        CHECK(result == 3);
    } while (1);
    CHECK(tailrtc_slab_used(&rtc->tx_slab) == 0u);

    free(idr);
    tailrtc_destroy(rtc);
}

static void test_refinement_then_motion(bool resume)
{
    tailrtc_t *rtc = loopback_video();
    rtc->io_rtt_ms = rtc->bwe.min_rtt_ms = 40;
    rtc->bwe.acked_bps = rtc->bwe.target_bps;
    rtc->bwe.last_send_us = tailrtc_now_us();
    static const uint8_t idr[200 * 1024] = {0, 0, 0, 1, 0x26, 0x01, 0x80};
    static const uint8_t motion[5500] = {0, 0, 0, 1, 0x02, 0x01, 0x80};
    tailrtc_video_frame_t frame = {.codec = TAILRTC_CODEC_H265, .data = idr, .len = sizeof(idr),
                                   .rtp_timestamp_90khz = 90000, .is_keyframe = 1, .is_refinement = 1};
    int packets = tailrtc_send_video_frame_ex(rtc, &frame);
    CHECK(packets > 0);
    CHECK(tailrtc_drain_tx_slab(rtc) == 3);
    if (resume) {
        frame.data = motion;
        frame.len = sizeof(motion);
        frame.is_keyframe = frame.is_refinement = 0;
        frame.rtp_timestamp_90khz += 1500;
        int more = tailrtc_send_video_frame_ex(rtc, &frame);
        CHECK(more > 0);
        packets += more;
    }

    unsigned elapsed = 0;
    uint8_t sink[2048];
    while (tailrtc_slab_used(&rtc->tx_slab) && elapsed < 500) {
        while (tailrtc_recvfrom(rtc->sock, sink, sizeof(sink), 0, NULL, NULL) > 0) {}
        uint64_t queued = tailrtc_now_ms() - ++elapsed;
        uint32_t tail = atomic_load(&rtc->tx_slab.tail);
        uint32_t head = atomic_load(&rtc->tx_slab.head);
        for (uint32_t i = tail; i != head; ++i)
            rtc->tx_slab.slots[i & TAILRTC_SLAB_MASK].enqueue_ms = queued;
        rtc->pacer_last_us = tailrtc_now_us() - 1000;
        tailrtc_drain_tx_slab(rtc);
    }
    CHECK(atomic_load(&rtc->tx_slab.drops) == 0);
    CHECK(tailrtc_slab_used(&rtc->tx_slab) == 0);
    CHECK(atomic_load(&rtc->packets_sent) == (uint64_t)packets);
    CHECK(resume ? elapsed <= 250 : elapsed >= 350);
    tailrtc_destroy(rtc);
}

void test_media_clock_contract(void)
{
    test_refinement_then_motion(false);
    test_refinement_then_motion(true);
    test_clean_lan_post_idr_pacer_debt_bound();
    test_video_expiry_frame_boundary();

    tailrtc_t *rtc = calloc(1, sizeof(*rtc));
    CHECK(rtc != NULL);
    tailrtc_mutex_init(&rtc->send_lock);
    tailrtc_rtp_sender_init(&rtc->rtp_sender, 123u, 104u, 1180u);
    tailrtc_rtp_sender_set_playout_delay(&rtc->rtp_sender, 5u);
    atomic_store(&rtc->audio_enabled, 1);
    tailrtc_update_playout_delay(rtc, 1.0);
    check_playout(rtc, 0u);

    rtc->last_audio_send_us = tailrtc_now_us();
    tailrtc_update_playout_delay(rtc, 1.0);
    check_playout(rtc, 8u);
    tailrtc_update_playout_delay(rtc, 16.0);
    check_playout(rtc, 11u);
    tailrtc_update_playout_delay(rtc, 60.0);
    check_playout(rtc, 20u);
    tailrtc_update_playout_delay(rtc, 140.0);
    check_playout(rtc, 35u);
    rtc->bwe.qdelay_ms = 25.0;
    tailrtc_update_playout_delay(rtc, 2.0);
    check_playout(rtc, 35u);
    rtc->bwe.qdelay_ms = 0.0;

    atomic_store(&rtc->audio_enabled, 0);
    tailrtc_drain_audio_ring(rtc);
    check_playout(rtc, 0u);
    tailrtc_update_playout_delay(rtc, 16.0);
    check_playout(rtc, 0u);

    atomic_store(&rtc->audio_enabled, 1);
    rtc->last_audio_send_us = tailrtc_now_us();
    tailrtc_update_playout_delay(rtc, 16.0);
    check_playout(rtc, 11u);
    rtc->last_audio_send_us = tailrtc_now_us() - 2000001ULL;
    tailrtc_drain_audio_ring(rtc);
    check_playout(rtc, 0u);
    tailrtc_update_playout_delay(rtc, 16.0);
    check_playout(rtc, 0u);

#if defined(__APPLE__)
    uint64_t host_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
    uint64_t host_ns = tailrtc_now_ms() * 1000000ULL;
#endif
    host_ns -= 17000000ULL;
    tailrtc_set_media_clock(rtc, host_ns);
    uint64_t anchor_ms = rtc->rtp_sender.clock_mono_ms;
    CHECK(anchor_ms == host_ns / 1000000ULL);
    uint64_t now_ms;
    do {
        now_ms = tailrtc_media_now_ms();
    } while (now_ms < anchor_ms + 2u);
    CHECK(now_ms - anchor_ms < 1000u);
    uint8_t sr[28];
    const uint32_t rates[] = {90000u, 48000u};
    const uint64_t ticks[] = {now_ms, now_ms + 17u, now_ms + 2000u};
    for (size_t stream = 0; stream < 2u; stream++) {
        tailrtc_rtp_sender_t *sender = stream ? &rtc->audio_rtp_sender : &rtc->rtp_sender;
        uint32_t rate = rates[stream];
        uint32_t anchor = (uint32_t)((host_ns / 1000000000ULL) * rate +
                          (host_ns % 1000000000ULL) * rate / 1000000000ULL);
        sender->last_rtp_ts = 0xDEADBEEFu;
        sender->last_rtp_mono_ms = now_ms;
        for (size_t tick = 0; tick < 3u; tick++) {
            CHECK(tailrtc_rtcp_build_sr_clock(sender, rate, 1700000000000000ULL + tick * 10000000ULL,
                  ticks[tick], sr, sizeof(sr)) == 28);
            uint32_t expected = anchor + (uint32_t)((ticks[tick] - anchor_ms) * rate / 1000ULL);
            CHECK(tailrtc_rd_be32(sr + 16) == expected);
        }
    }
    tailrtc_mutex_destroy(&rtc->send_lock);
    free(rtc);
}
