#include "tailrtc_internal.h"
#include "test_common.h"

#include <stdlib.h>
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

void test_media_clock_contract(void)
{
    tailrtc_t *rtc = calloc(1, sizeof(*rtc));
    CHECK(rtc != NULL);
    tailrtc_mutex_init(&rtc->send_lock);
    tailrtc_rtp_sender_init(&rtc->rtp_sender, 123u, 104u, 1180u);
    tailrtc_rtp_sender_set_playout_delay(&rtc->rtp_sender, 5u);
    atomic_store(&rtc->audio_enabled, 1);
    tailrtc_update_playout_delay(rtc, 1.0);
    check_playout(rtc, 0u);

    rtc->last_audio_send_us = tailrtc_now_us();
    tailrtc_update_playout_delay(rtc, 16.0);
    check_playout(rtc, 35u);
    atomic_store(&rtc->audio_enabled, 0);
    tailrtc_drain_audio_ring(rtc);
    check_playout(rtc, 0u);
    tailrtc_update_playout_delay(rtc, 16.0);
    check_playout(rtc, 0u);

    atomic_store(&rtc->audio_enabled, 1);
    rtc->last_audio_send_us = tailrtc_now_us();
    tailrtc_update_playout_delay(rtc, 16.0);
    check_playout(rtc, 35u);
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
