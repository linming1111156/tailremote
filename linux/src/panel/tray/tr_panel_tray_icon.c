#include "panel/tray/tr_panel_tray.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool icon_dir_has_tailremote(const char *base_dir) {
    if (!base_dir || !base_dir[0]) return false;
    static const char *const kRelPaths[] = {
        "icons/hicolor/scalable/apps/tailremote.svg",
        "icons/hicolor/48x48/apps/tailremote.png",
        "icons/hicolor/32x32/apps/tailremote.png",
        "icons/hicolor/24x24/apps/tailremote.png",
        "icons/hicolor/22x22/apps/tailremote.png",
        "icons/hicolor/16x16/apps/tailremote.png",
    };
    char full[PATH_MAX];
    for (size_t i = 0; i < sizeof(kRelPaths) / sizeof(kRelPaths[0]); ++i) {
        int n = snprintf(full, sizeof(full), "%s/%s", base_dir, kRelPaths[i]);
        if (n > 0 && (size_t)n < sizeof(full) && access(full, R_OK) == 0) {
            return true;
        }
    }
    return false;
}

void tr_panel_tray_resolve_icon_name(char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';

    const char *xdg_home = getenv("XDG_DATA_HOME");
    if (xdg_home && xdg_home[0]) {
        if (icon_dir_has_tailremote(xdg_home)) {
            snprintf(out, cap, "tailremote");
            return;
        }
    } else {
        const char *home = getenv("HOME");
        if (home && home[0]) {
            char local_share[PATH_MAX];
            int n = snprintf(local_share, sizeof(local_share), "%s/.local/share", home);
            if (n > 0 && (size_t)n < sizeof(local_share) && icon_dir_has_tailremote(local_share)) {
                snprintf(out, cap, "tailremote");
                return;
            }
        }
    }

    const char *xdg_dirs = getenv("XDG_DATA_DIRS");
    if (!xdg_dirs || !xdg_dirs[0]) {
        xdg_dirs = "/usr/local/share:/usr/share";
    }
    const char *p = xdg_dirs;
    while (*p) {
        const char *colon = strchr(p, ':');
        size_t len = colon ? (size_t)(colon - p) : strlen(p);
        if (len > 0 && len < PATH_MAX) {
            char dir[PATH_MAX];
            memcpy(dir, p, len);
            dir[len] = '\0';
            if (icon_dir_has_tailremote(dir)) {
                snprintf(out, cap, "tailremote");
                return;
            }
        }
        if (!colon) break;
        p = colon + 1;
    }
}

static float sd_rounded_box(float px, float py, float cx, float cy, float hx, float hy, float r) {
    float qx = fabsf(px - cx) - (hx - r);
    float qy = fabsf(py - cy) - (hy - r);
    float ax = qx > 0.0f ? qx : 0.0f;
    float ay = qy > 0.0f ? qy : 0.0f;
    float m = qx > qy ? qx : qy;
    return sqrtf(ax * ax + ay * ay) + (m < 0.0f ? m : 0.0f) - r;
}

static float sd_segment(float px, float py, float ax, float ay, float bx, float by) {
    float pax = px - ax, pay = py - ay;
    float bax = bx - ax, bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = denom > 1e-6f ? (pax * bax + pay * bay) / denom : 0.0f;
    if (h < 0.0f) h = 0.0f;
    if (h > 1.0f) h = 1.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return sqrtf(dx * dx + dy * dy);
}

static bool point_in_tri(float px, float py,
                         float ax, float ay, float bx, float by, float cx, float cy) {
    float d1 = (px - bx) * (ay - by) - (ax - bx) * (py - by);
    float d2 = (px - cx) * (by - cy) - (bx - cx) * (py - cy);
    float d3 = (px - ax) * (cy - ay) - (cx - ax) * (py - ay);
    bool neg = (d1 < 0.0f) || (d2 < 0.0f) || (d3 < 0.0f);
    bool pos = (d1 > 0.0f) || (d2 > 0.0f) || (d3 > 0.0f);
    return !(neg && pos);
}

static void blend_over(float *r, float *g, float *b, float *a,
                       float sr, float sg, float sb, float sa) {
    float inv = 1.0f - sa;
    *r = sr * sa + (*r) * inv;
    *g = sg * sa + (*g) * inv;
    *b = sb * sa + (*b) * inv;
    *a = sa + (*a) * inv;
}

static void sample_icon(float u, float v, float *r, float *g, float *b, float *a) {
    *r = *g = *b = *a = 0.0f;

    /* Blue gradient squircle background (256x256 normalized coordinates) */
    float bg_d = sd_rounded_box(u, v, 0.5f, 0.5f, 0.435f, 0.435f, 0.21f);
    if (bg_d <= 0.0f) {
        float t = 0.45f * u + 0.55f * v;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        float br = (57.0f * (1.0f - t) + 0.0f * t) / 255.0f;
        float bg = (200.0f * (1.0f - t) + 113.0f * t) / 255.0f;
        float bb = (244.0f * (1.0f - t) + 225.0f * t) / 255.0f;
        blend_over(r, g, b, a, br, bg, bb, 1.0f);
    }

    /* Darker monitor screen interior */
    float scr_d = sd_rounded_box(u, v, 0.5f, 0.485f, 0.24f, 0.175f, 0.055f);
    if (scr_d <= 0.0f) {
        float t = (v - 0.30f) / 0.36f;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        blend_over(r, g, b, a, 0.0f,
                   (141.0f * (1.0f - t) + 98.0f * t) / 255.0f,
                   (198.0f * (1.0f - t) + 167.0f * t) / 255.0f, 1.0f);
    }

    /* White monitor bezel ring with open bottom-right corner for cursor */
    float outer_d = sd_rounded_box(u, v, 0.5f, 0.485f, 0.285f, 0.215f, 0.095f);
    float inner_d = sd_rounded_box(u, v, 0.5f, 0.485f, 0.235f, 0.165f, 0.052f);
    bool cutout = (u > 0.54f && v > 0.55f);
    if (outer_d <= 0.0f && inner_d > 0.0f && !cutout) {
        blend_over(r, g, b, a, 0.96f, 0.97f, 1.0f, 1.0f);
    }

    /* Eyes and smile inside monitor */
    float eye_l = sd_segment(u, v, 0.355f, 0.470f, 0.355f, 0.495f);
    float eye_r = sd_segment(u, v, 0.630f, 0.470f, 0.630f, 0.495f);
    float smile = sd_segment(u, v, 0.445f, 0.525f, 0.540f, 0.525f);
    if (eye_l <= 0.024f || eye_r <= 0.024f || smile <= 0.016f) {
        blend_over(r, g, b, a, 0.94f, 0.98f, 1.0f, 1.0f);
    }

    /* White pointer cursor at bottom-right */
    bool in_arrow = point_in_tri(u, v, 0.57f, 0.57f, 0.80f, 0.66f, 0.63f, 0.78f);
    float stem_d = sd_segment(u, v, 0.68f, 0.68f, 0.77f, 0.79f);
    if (in_arrow || stem_d <= 0.032f) {
        blend_over(r, g, b, a, 0.96f, 0.97f, 1.0f, 1.0f);
    }
}

static uint8_t to_u8(float v) {
    if (v <= 0.0f) return 0;
    if (v >= 1.0f) return 255;
    return (uint8_t)(v * 255.0f + 0.5f);
}

void tr_panel_tray_render_pixmap(int size, uint8_t *out_argb_be) {
    if (size <= 0 || !out_argb_be) return;
    const int ss = 4;
    const float inv_ss = 1.0f / (float)ss;
    const float inv_n = 1.0f / (float)(ss * ss);

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            float sr = 0.0f, sg = 0.0f, sb = 0.0f, sa = 0.0f;
            for (int sy = 0; sy < ss; ++sy) {
                float v = ((float)y + ((float)sy + 0.5f) * inv_ss) / (float)size;
                for (int sx = 0; sx < ss; ++sx) {
                    float u = ((float)x + ((float)sx + 0.5f) * inv_ss) / (float)size;
                    float pr, pg, pb, pa;
                    sample_icon(u, v, &pr, &pg, &pb, &pa);
                    sr += pr * pa;
                    sg += pg * pa;
                    sb += pb * pa;
                    sa += pa;
                }
            }
            float alpha = sa * inv_n;
            float r = 0.0f, g = 0.0f, b = 0.0f;
            if (sa > 1e-6f) {
                r = sr / sa;
                g = sg / sa;
                b = sb / sa;
            }
            size_t off = ((size_t)y * (size_t)size + (size_t)x) * 4U;
            out_argb_be[off + 0] = to_u8(alpha);
            out_argb_be[off + 1] = to_u8(r);
            out_argb_be[off + 2] = to_u8(g);
            out_argb_be[off + 3] = to_u8(b);
        }
    }
}
