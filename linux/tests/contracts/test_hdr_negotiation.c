#ifdef TAILREMOTE_HAS_PIPEWIRE
#include "capture/tr_capture_pipewire_internal.h"
#include <spa/param/buffers.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/filter.h>
#include <spa/pod/iter.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)

void test_hdr_negotiation(void) {
    const uint32_t keys[] = {SPA_FORMAT_VIDEO_colorPrimaries, SPA_FORMAT_VIDEO_transferFunction,
        SPA_FORMAT_VIDEO_colorMatrix, SPA_FORMAT_VIDEO_colorRange};
    const uint32_t values[] = {SPA_VIDEO_COLOR_PRIMARIES_BT2020, TR_SPA_VIDEO_TRANSFER_SMPTE2084,
        SPA_VIDEO_COLOR_MATRIX_BT2020, SPA_VIDEO_COLOR_RANGE_16_235};
    for (unsigned fixed = 0; fixed < 2; fixed++) {
        for (unsigned omitted = 0; omitted <= 5; omitted++) {
            uint8_t producer_buf[1024], consumer_buf[8192], result_buf[4096];
            struct spa_pod_builder producer = SPA_POD_BUILDER_INIT(producer_buf, sizeof(producer_buf));
            struct spa_pod_builder consumer = SPA_POD_BUILDER_INIT(consumer_buf, sizeof(consumer_buf));
            struct spa_pod_frame object;
            struct spa_rectangle size = SPA_RECTANGLE(1920, 1080);
            struct spa_fraction fps = SPA_FRACTION(30, 1);
            spa_pod_builder_push_object(&producer, &object, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
            spa_pod_builder_add(&producer,
                SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
                SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
                SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(3,
                    SPA_VIDEO_FORMAT_P010_10LE, SPA_VIDEO_FORMAT_P010_10LE, SPA_VIDEO_FORMAT_BGRA),
                SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&size),
                SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&fps), 0);
            for (unsigned i = 0; i < 4; i++) {
                if (omitted == 0 || omitted == i + 1) continue;
                spa_pod_builder_prop(&producer, keys[i], 0);
                spa_pod_builder_id(&producer, values[i]);
            }
            const struct spa_pod *offer = spa_pod_builder_pop(&producer, &object);
            const struct spa_pod *params[8];
            uint32_t count = tr_pw_build_hdr_params(&consumer, params, 30, false, fixed != 0, 0,
                SPA_VIDEO_FORMAT_P010_10LE, &size, &fps, 0, 0, true);
            bool matched = false;
            for (uint32_t i = 0; i < count; i++) {
                struct spa_pod_builder result = SPA_POD_BUILDER_INIT(result_buf, sizeof(result_buf));
                struct spa_pod *filtered = NULL;
                if (spa_pod_filter(&result, &filtered, offer, params[i]) < 0) continue;
                CHECK(spa_pod_fixate(filtered) == 0);
                struct spa_video_info_raw info = {0};
                CHECK(spa_format_video_raw_parse(filtered, &info) >= 0);
                bool hdr = info.format == SPA_VIDEO_FORMAT_P010_10LE &&
                    info.color_primaries == SPA_VIDEO_COLOR_PRIMARIES_BT2020 &&
                    (uint32_t)info.transfer_function == TR_SPA_VIDEO_TRANSFER_SMPTE2084 &&
                    info.color_matrix == SPA_VIDEO_COLOR_MATRIX_BT2020 &&
                    info.color_range == SPA_VIDEO_COLOR_RANGE_16_235;
                CHECK(hdr == (omitted == 5));
                CHECK(hdr || info.format == SPA_VIDEO_FORMAT_BGRA);
                matched = true;
                break;
            }
            CHECK(matched);
        }
    }

    for (unsigned hdr = 0; hdr < 2; hdr++) {
        for (unsigned sized = 0; sized < 2; sized++) {
            uint8_t shm_buf[8192], dma_buf[8192];
            struct spa_pod_builder b_shm = SPA_POD_BUILDER_INIT(shm_buf, sizeof(shm_buf));
            struct spa_pod_builder b_dma = SPA_POD_BUILDER_INIT(dma_buf, sizeof(dma_buf));
            const struct spa_pod *shm_params[8], *dma_params[8];
            uint32_t req_w = sized ? 1920u : 0u;
            uint32_t req_h = sized ? 1080u : 0u;

            uint32_t n_shm = tr_pw_build_hdr_params(&b_shm, shm_params, 60, false, false, 0,
                SPA_VIDEO_FORMAT_UNKNOWN, NULL, NULL, req_w, req_h, hdr != 0);
            CHECK(n_shm > 0);
            for (uint32_t i = 0; i < n_shm; i++) {
                CHECK(spa_pod_find_prop(shm_params[i], NULL, SPA_FORMAT_VIDEO_modifier) == NULL);
            }

            uint32_t n_dma = tr_pw_build_hdr_params(&b_dma, dma_params, 60, true, false, 0,
                SPA_VIDEO_FORMAT_UNKNOWN, NULL, NULL, req_w, req_h, hdr != 0);
            CHECK(n_dma > 0);
            bool saw_modifier = false;
            for (uint32_t i = 0; i < n_dma; i++) {
                if (spa_pod_find_prop(dma_params[i], NULL, SPA_FORMAT_VIDEO_modifier) != NULL) {
                    saw_modifier = true;
                }
            }
            CHECK(saw_modifier);
        }
    }

    for (unsigned allow = 0; allow < 2; allow++) {
        uint8_t meta_buf[4096];
        struct spa_pod_builder b = SPA_POD_BUILDER_INIT(meta_buf, sizeof(meta_buf));
        const struct spa_pod *meta_params[4];
        uint32_t n = tr_pw_build_buffer_meta_params(&b, meta_params, allow != 0);
        CHECK(n == 3u);
        const struct spa_pod_prop *dt = spa_pod_find_prop(meta_params[0], NULL, SPA_PARAM_BUFFERS_dataType);
        CHECK(dt != NULL);
        uint32_t n_vals = 0, choice = 0;
        const struct spa_pod *val_pod = spa_pod_get_values(&dt->value, &n_vals, &choice);
        CHECK(val_pod != NULL && val_pod->type == SPA_TYPE_Int && n_vals >= 1u);
        const int32_t *vals = (const int32_t *)SPA_POD_BODY_CONST(val_pod);
        bool has_dmabuf = (((uint32_t)vals[0]) & (1u << SPA_DATA_DmaBuf)) != 0u;
        CHECK(has_dmabuf == (allow != 0));
    }

    puts("test_hdr_negotiation: SPA HDR & DMA-BUF/SHM negotiation contracts passed");
}
#endif
