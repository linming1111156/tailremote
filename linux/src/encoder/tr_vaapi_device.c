#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "tr_vaapi_internal.h"

#include <ctype.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void va_silent_info_cb(void *user_context, const char *message) {
    (void)user_context;
    (void)message;
}

static void va_error_log_cb(void *user_context, const char *message) {
    (void)user_context;
    if (message && message[0] != '\0') {
        fprintf(stderr, "[vaapi] %s", message);
    }
}

static bool str_contains_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle || !needle[0]) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) {
            return true;
        }
    }
    return false;
}

static bool drm_render_node_is_nvidia(int render_idx) {
    char sysfs_path[128];
    snprintf(sysfs_path, sizeof(sysfs_path),
             "/sys/class/drm/renderD%d/device/vendor", render_idx);
    FILE *f = fopen(sysfs_path, "r");
    if (!f) {
        return false;
    }
    char buf[32];
    bool is_nv = false;
    if (fgets(buf, sizeof(buf), f)) {
        unsigned long vendor = strtoul(buf, NULL, 0);
        if (vendor == 0x10deUL) {
            is_nv = true;
        }
    }
    fclose(f);
    return is_nv;
}

void tr_vaapi_unload_libs(vaapi_libs_t *l) {
    if (l->va_drm_so) {
        dlclose(l->va_drm_so);
        l->va_drm_so = NULL;
    }
    if (l->va_so) {
        dlclose(l->va_so);
        l->va_so = NULL;
    }
}

bool tr_vaapi_load_libs(vaapi_libs_t *l) {
    memset(l, 0, sizeof(*l));

    l->va_so = dlopen("libva.so.2", RTLD_LAZY | RTLD_LOCAL);
    if (!l->va_so) {
        return false;
    }
    l->va_drm_so = dlopen("libva-drm.so.2", RTLD_LAZY | RTLD_LOCAL);
    if (!l->va_drm_so) {
        tr_vaapi_unload_libs(l);
        return false;
    }

    l->vaGetDisplayDRM = (PFN_vaGetDisplayDRM)dlsym(l->va_drm_so, "vaGetDisplayDRM");

    l->vaInitialize             = (PFN_vaInitialize)dlsym(l->va_so, "vaInitialize");
    l->vaTerminate              = (PFN_vaTerminate)dlsym(l->va_so, "vaTerminate");
    l->vaErrorStr               = (PFN_vaErrorStr)dlsym(l->va_so, "vaErrorStr");
    l->vaQueryVendorString      = (PFN_vaQueryVendorString)dlsym(l->va_so, "vaQueryVendorString");
    l->vaSetErrorCallback       = (PFN_vaSetErrorCallback)dlsym(l->va_so, "vaSetErrorCallback");
    l->vaSetInfoCallback        = (PFN_vaSetInfoCallback)dlsym(l->va_so, "vaSetInfoCallback");
    l->vaMaxNumProfiles         = (PFN_vaMaxNumProfiles)dlsym(l->va_so, "vaMaxNumProfiles");
    l->vaQueryConfigProfiles    = (PFN_vaQueryConfigProfiles)dlsym(l->va_so, "vaQueryConfigProfiles");
    l->vaMaxNumEntrypoints      = (PFN_vaMaxNumEntrypoints)dlsym(l->va_so, "vaMaxNumEntrypoints");
    l->vaQueryConfigEntrypoints = (PFN_vaQueryConfigEntrypoints)dlsym(l->va_so, "vaQueryConfigEntrypoints");
    l->vaGetConfigAttributes    = (PFN_vaGetConfigAttributes)dlsym(l->va_so, "vaGetConfigAttributes");
    l->vaCreateConfig           = (PFN_vaCreateConfig)dlsym(l->va_so, "vaCreateConfig");
    l->vaDestroyConfig          = (PFN_vaDestroyConfig)dlsym(l->va_so, "vaDestroyConfig");
    l->vaQuerySurfaceAttributes = (PFN_vaQuerySurfaceAttributes)dlsym(l->va_so, "vaQuerySurfaceAttributes");
    l->vaCreateSurfaces         = (PFN_vaCreateSurfaces)dlsym(l->va_so, "vaCreateSurfaces");
    l->vaDestroySurfaces        = (PFN_vaDestroySurfaces)dlsym(l->va_so, "vaDestroySurfaces");
    l->vaSyncSurface            = (PFN_vaSyncSurface)dlsym(l->va_so, "vaSyncSurface");
    l->vaCreateContext          = (PFN_vaCreateContext)dlsym(l->va_so, "vaCreateContext");
    l->vaDestroyContext         = (PFN_vaDestroyContext)dlsym(l->va_so, "vaDestroyContext");
    l->vaCreateBuffer           = (PFN_vaCreateBuffer)dlsym(l->va_so, "vaCreateBuffer");
    l->vaMapBuffer              = (PFN_vaMapBuffer)dlsym(l->va_so, "vaMapBuffer");
    l->vaUnmapBuffer            = (PFN_vaUnmapBuffer)dlsym(l->va_so, "vaUnmapBuffer");
    l->vaDestroyBuffer          = (PFN_vaDestroyBuffer)dlsym(l->va_so, "vaDestroyBuffer");
    l->vaBeginPicture           = (PFN_vaBeginPicture)dlsym(l->va_so, "vaBeginPicture");
    l->vaRenderPicture          = (PFN_vaRenderPicture)dlsym(l->va_so, "vaRenderPicture");
    l->vaEndPicture             = (PFN_vaEndPicture)dlsym(l->va_so, "vaEndPicture");
    l->vaMaxNumImageFormats     = (PFN_vaMaxNumImageFormats)dlsym(l->va_so, "vaMaxNumImageFormats");
    l->vaQueryImageFormats      = (PFN_vaQueryImageFormats)dlsym(l->va_so, "vaQueryImageFormats");
    l->vaDeriveImage            = (PFN_vaDeriveImage)dlsym(l->va_so, "vaDeriveImage");
    l->vaCreateImage            = (PFN_vaCreateImage)dlsym(l->va_so, "vaCreateImage");
    l->vaDestroyImage           = (PFN_vaDestroyImage)dlsym(l->va_so, "vaDestroyImage");
    l->vaPutImage               = (PFN_vaPutImage)dlsym(l->va_so, "vaPutImage");

    if (!l->vaGetDisplayDRM || !l->vaInitialize || !l->vaTerminate ||
        !l->vaMaxNumProfiles || !l->vaQueryConfigProfiles ||
        !l->vaMaxNumEntrypoints || !l->vaQueryConfigEntrypoints ||
        !l->vaGetConfigAttributes || !l->vaCreateConfig || !l->vaDestroyConfig ||
        !l->vaCreateSurfaces || !l->vaDestroySurfaces || !l->vaSyncSurface ||
        !l->vaCreateContext || !l->vaDestroyContext ||
        !l->vaCreateBuffer || !l->vaMapBuffer || !l->vaUnmapBuffer || !l->vaDestroyBuffer ||
        !l->vaBeginPicture || !l->vaRenderPicture || !l->vaEndPicture ||
        !l->vaMaxNumImageFormats || !l->vaQueryImageFormats ||
        !l->vaCreateImage || !l->vaDestroyImage || !l->vaPutImage) {
        tr_vaapi_unload_libs(l);
        return false;
    }

    return true;
}

static bool display_has_profile(const vaapi_libs_t *l, VADisplay dpy, VAProfile target) {
    int max_p = l->vaMaxNumProfiles(dpy);
    if (max_p <= 0 || max_p > 128) {
        return false;
    }
    VAProfile profiles[128];
    int count = 0;
    if (l->vaQueryConfigProfiles(dpy, profiles, &count) != VA_STATUS_SUCCESS) {
        return false;
    }
    for (int i = 0; i < count; i++) {
        if (profiles[i] == target) {
            return true;
        }
    }
    return false;
}

static bool probe_profile_entrypoint(const vaapi_libs_t *l, VADisplay dpy,
                                     VAProfile profile, VAEntrypoint *out_ep,
                                     uint32_t *out_rc, uint32_t *out_packed) {
    if (!display_has_profile(l, dpy, profile)) {
        return false;
    }

    int max_ep = l->vaMaxNumEntrypoints(dpy);
    if (max_ep <= 0 || max_ep > 64) {
        return false;
    }
    VAEntrypoint eps[64];
    int ep_count = 0;
    if (l->vaQueryConfigEntrypoints(dpy, profile, eps, &ep_count) != VA_STATUS_SUCCESS) {
        return false;
    }

    /* Try VAEntrypointEncSliceLP before VAEntrypointEncSlice */
    const VAEntrypoint order[2] = { VAEntrypointEncSliceLP, VAEntrypointEncSlice };
    bool has_fallback = false;
    VAEntrypoint fb_ep = 0;
    uint32_t fb_rc = VA_RC_CQP;
    uint32_t fb_packed = 0;

    for (int k = 0; k < 2; k++) {
        bool found = false;
        for (int i = 0; i < ep_count; i++) {
            if (eps[i] == order[k]) {
                found = true;
                break;
            }
        }
        if (!found) {
            continue;
        }

        VAConfigAttrib attribs[3];
        attribs[0].type  = VAConfigAttribRTFormat;
        attribs[0].value = 0;
        attribs[1].type  = VAConfigAttribRateControl;
        attribs[1].value = 0;
        attribs[2].type  = VAConfigAttribEncPackedHeaders;
        attribs[2].value = 0;

        if (l->vaGetConfigAttributes(dpy, profile, order[k], attribs, 3) != VA_STATUS_SUCCESS) {
            continue;
        }
        if (attribs[0].value == VA_ATTRIB_NOT_SUPPORTED ||
            !(attribs[0].value & (profile == VAProfileHEVCMain10 ? VA_RT_FORMAT_YUV420_10 : VA_RT_FORMAT_YUV420))) {
            continue;
        }

        uint32_t rc = VA_RC_CQP;
        if (attribs[1].value != VA_ATTRIB_NOT_SUPPORTED) {
            if (attribs[1].value & VA_RC_VBR) {
                rc = VA_RC_VBR;
            } else if (attribs[1].value & VA_RC_CBR) {
                rc = VA_RC_CBR;
            } else if (attribs[1].value & VA_RC_CQP) {
                rc = VA_RC_CQP;
            }
        }

        uint32_t packed = 0;
        if (attribs[2].value != VA_ATTRIB_NOT_SUPPORTED) {
            packed = attribs[2].value;
        }

        if (rc == VA_RC_CQP) {
            if (!has_fallback) {
                has_fallback = true;
                fb_ep = order[k];
                fb_rc = rc;
                fb_packed = packed;
            }
            continue;
        }

        if (out_ep) {
            *out_ep = order[k];
        }
        if (out_rc) {
            *out_rc = rc;
        }
        if (out_packed) {
            *out_packed = packed;
        }
        return true;
    }
    if (has_fallback) {
        if (out_ep) {
            *out_ep = fb_ep;
        }
        if (out_rc) {
            *out_rc = fb_rc;
        }
        if (out_packed) {
            *out_packed = fb_packed;
        }
        return true;
    }
    return false;
}

static bool open_vaapi_node_display(const vaapi_libs_t *l, int render_idx,
                                    int *out_fd, VADisplay *out_dpy) {
    if (render_idx < 128 || drm_render_node_is_nvidia(render_idx)) {
        return false;
    }

    char dev_path[64];
    snprintf(dev_path, sizeof(dev_path), "/dev/dri/renderD%d", render_idx);
    int fd = open(dev_path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }

    VADisplay dpy = l->vaGetDisplayDRM(fd);
    if (!dpy) {
        close(fd);
        return false;
    }

    if (l->vaSetInfoCallback) {
        l->vaSetInfoCallback(dpy, va_silent_info_cb, NULL);
    }
    if (l->vaSetErrorCallback) {
        l->vaSetErrorCallback(dpy, va_error_log_cb, NULL);
    }

    int major = 0, minor = 0;
    if (l->vaInitialize(dpy, &major, &minor) != VA_STATUS_SUCCESS) {
        close(fd);
        return false;
    }

    const char *vendor = l->vaQueryVendorString ? l->vaQueryVendorString(dpy) : NULL;
    if (vendor && (str_contains_ci(vendor, "nvidia") || str_contains_ci(vendor, "vdpau"))) {
        l->vaTerminate(dpy);
        close(fd);
        return false;
    }

    *out_fd  = fd;
    *out_dpy = dpy;
    return true;
}

static bool try_open_vaapi_node(const vaapi_libs_t *l, int render_idx,
                                const VAProfile *candidates, int num_candidates,
                                int *out_fd, VADisplay *out_dpy,
                                VAProfile *out_profile, VAEntrypoint *out_ep,
                                uint32_t *out_rc, uint32_t *out_packed) {
    int fd = -1;
    VADisplay dpy = NULL;
    if (!open_vaapi_node_display(l, render_idx, &fd, &dpy)) {
        return false;
    }

    for (int c = 0; c < num_candidates; c++) {
        VAEntrypoint ep = VAEntrypointEncSlice;
        uint32_t rc = VA_RC_CBR;
        uint32_t packed = 0;
        if (probe_profile_entrypoint(l, dpy, candidates[c], &ep, &rc, &packed)) {
            *out_fd      = fd;
            *out_dpy     = dpy;
            *out_profile = candidates[c];
            *out_ep      = ep;
            *out_rc      = rc;
            *out_packed  = packed;
            return true;
        }
    }

    l->vaTerminate(dpy);
    close(fd);
    return false;
}

bool tr_vaapi_open_display(const vaapi_libs_t *l, tr_codec_t codec, uint8_t h264_profile_idc, bool hdr,
                           int preferred_render_idx,
                           int *out_fd, VADisplay *out_dpy,
                           VAProfile *out_profile, VAEntrypoint *out_ep,
                           uint32_t *out_rc, uint32_t *out_packed) {
    VAProfile candidates[3];
    int num_candidates = 0;

    if (codec == TR_CODEC_HEVC) {
        candidates[0] = hdr ? VAProfileHEVCMain10 : VAProfileHEVCMain;
        num_candidates = 1;
    } else if (h264_profile_idc == 66) {
        candidates[0] = VAProfileH264ConstrainedBaseline;
        candidates[1] = VAProfileH264Main;
        candidates[2] = VAProfileH264High;
        num_candidates = 3;
    } else if (h264_profile_idc == 77) {
        candidates[0] = VAProfileH264Main;
        candidates[1] = VAProfileH264High;
        candidates[2] = VAProfileH264ConstrainedBaseline;
        num_candidates = 3;
    } else {
        candidates[0] = VAProfileH264High;
        candidates[1] = VAProfileH264Main;
        candidates[2] = VAProfileH264ConstrainedBaseline;
        num_candidates = 3;
    }

    if (preferred_render_idx >= 128 &&
        try_open_vaapi_node(l, preferred_render_idx, candidates, num_candidates,
                            out_fd, out_dpy, out_profile, out_ep, out_rc, out_packed)) {
        return true;
    }

    for (int idx = 128; idx <= 135; idx++) {
        if (idx == preferred_render_idx) {
            continue;
        }
        if (try_open_vaapi_node(l, idx, candidates, num_candidates,
                                out_fd, out_dpy, out_profile, out_ep, out_rc, out_packed)) {
            return true;
        }
    }

    return false;
}

typedef struct {
    bool probed;
    bool has_h264;
    bool has_hevc;
    bool has_hevc10;
    bool h264_dmabuf;
    bool hevc_dmabuf;
    bool hevc10_dmabuf;
} vaapi_caps_cache_t;

static void vaapi_probe_caps_once(vaapi_caps_cache_t *out) {
    static pthread_mutex_t probe_lock = PTHREAD_MUTEX_INITIALIZER;
    static vaapi_caps_cache_t cache;

    pthread_mutex_lock(&probe_lock);
    if (!cache.probed) {
        vaapi_libs_t libs;
        if (tr_vaapi_load_libs(&libs)) {
            for (int idx = 128; idx <= 135; idx++) {
                if (cache.has_h264 && cache.has_hevc && cache.has_hevc10) {
                    break;
                }
                int fd = -1;
                VADisplay dpy = NULL;
                if (!open_vaapi_node_display(&libs, idx, &fd, &dpy)) {
                    continue;
                }

                bool matched_h264 = false;
                if (!cache.has_h264) {
                    matched_h264 =
                        probe_profile_entrypoint(&libs, dpy, VAProfileH264High, NULL, NULL, NULL) ||
                        probe_profile_entrypoint(&libs, dpy, VAProfileH264Main, NULL, NULL, NULL) ||
                        probe_profile_entrypoint(&libs, dpy, VAProfileH264ConstrainedBaseline, NULL, NULL, NULL);
                }

                bool matched_hevc = false;
                if (!cache.has_hevc) {
                    matched_hevc = probe_profile_entrypoint(&libs, dpy, VAProfileHEVCMain, NULL, NULL, NULL);
                }

                bool matched_hevc10 = false;
                if (!cache.has_hevc10) {
                    uint32_t packed = 0;
                    matched_hevc10 =
                        probe_profile_entrypoint(&libs, dpy, VAProfileHEVCMain10, NULL, NULL, &packed) &&
                        (packed & VA_ENC_PACKED_HEADER_SEQUENCE) != 0u;
                }

                if (matched_h264 || matched_hevc || matched_hevc10) {
                    bool prime2 = tr_vaapi_display_supports_drm_prime2(&libs, dpy);
                    if (matched_h264) {
                        cache.has_h264 = true;
                        cache.h264_dmabuf = prime2;
                    }
                    if (matched_hevc) {
                        cache.has_hevc = true;
                        cache.hevc_dmabuf = prime2;
                    }
                    if (matched_hevc10) {
                        cache.has_hevc10 = true;
                        cache.hevc10_dmabuf = prime2;
                    }
                }

                libs.vaTerminate(dpy);
                close(fd);
            }
            tr_vaapi_unload_libs(&libs);
        }
        cache.probed = true;
    }

    *out = cache;
    pthread_mutex_unlock(&probe_lock);
}

bool tr_vaapi_supports_hevc(void) {
    vaapi_caps_cache_t caps;
    vaapi_probe_caps_once(&caps);
    return caps.has_hevc;
}

bool tr_vaapi_supports_dmabuf(tr_codec_t codec, bool hdr) {
    vaapi_caps_cache_t caps;
    vaapi_probe_caps_once(&caps);
    if (codec == TR_CODEC_HEVC) {
        return hdr ? (caps.hevc10_dmabuf && caps.hevc_dmabuf) : caps.hevc_dmabuf;
    }
    return hdr ? false : caps.h264_dmabuf;
}

bool tr_vaapi_probe(bool *has_h264, bool *has_hevc, char *vendor_out, size_t vendor_cap) {
    if (has_h264) *has_h264 = false;
    if (has_hevc) *has_hevc = false;
    if (vendor_out && vendor_cap > 0) vendor_out[0] = '\0';

    bool h264 = false, hevc = false;
    vaapi_libs_t libs;
    if (tr_vaapi_load_libs(&libs)) {
        int fd = -1;
        VADisplay dpy = NULL;
        VAProfile profile = VAProfileNone;
        VAEntrypoint ep = VAEntrypointEncSlice;
        uint32_t rc = 0, packed = 0;

        if (tr_vaapi_open_display(&libs, TR_CODEC_H264, 0, false, 0, &fd, &dpy, &profile, &ep, &rc, &packed)) {
            h264 = true;
            if (vendor_out && vendor_cap > 0 && libs.vaQueryVendorString) {
                const char *v = libs.vaQueryVendorString(dpy);
                if (v) snprintf(vendor_out, vendor_cap, "%s", v);
            }
            libs.vaTerminate(dpy);
            close(fd);
        }

        fd = -1;
        dpy = NULL;
        if (tr_vaapi_open_display(&libs, TR_CODEC_HEVC, 0, false, 0, &fd, &dpy, &profile, &ep, &rc, &packed)) {
            hevc = true;
            if (vendor_out && vendor_cap > 0 && !vendor_out[0] && libs.vaQueryVendorString) {
                const char *v = libs.vaQueryVendorString(dpy);
                if (v) snprintf(vendor_out, vendor_cap, "%s", v);
            }
            libs.vaTerminate(dpy);
            close(fd);
        }

        tr_vaapi_unload_libs(&libs);
    }

    if (has_h264) *has_h264 = h264;
    if (has_hevc) *has_hevc = hevc;
    return h264 || hevc;
}

static bool vaapi_config_query_drm_prime2(const vaapi_libs_t *l, VADisplay dpy,
                                          VAConfigID cfg_id, bool fail_open) {
    if (!l || !dpy || cfg_id == VA_INVALID_ID || !l->vaQuerySurfaceAttributes) {
        return fail_open;
    }

    unsigned int count = 0;
    if (l->vaQuerySurfaceAttributes(dpy, cfg_id, NULL, &count) != VA_STATUS_SUCCESS ||
        count == 0u || count > 1024u) {
        return fail_open;
    }

    VASurfaceAttrib stack_attribs[64];
    VASurfaceAttrib *attribs = stack_attribs;
    unsigned int cap = 64u;
    if (count > cap) {
        attribs = (VASurfaceAttrib *)calloc(count, sizeof(VASurfaceAttrib));
        if (!attribs) {
            return fail_open;
        }
        cap = count;
    } else {
        memset(stack_attribs, 0, sizeof(stack_attribs));
    }

    bool supported = fail_open;
    unsigned int n = cap;
    if (l->vaQuerySurfaceAttributes(dpy, cfg_id, attribs, &n) == VA_STATUS_SUCCESS) {
        if (n > cap) {
            n = cap;
        }
        bool saw_mem_type = false;
        uint32_t mem_types = 0u;
        for (unsigned int i = 0; i < n; i++) {
            if (attribs[i].type == VASurfaceAttribMemoryType &&
                attribs[i].value.type == VAGenericValueTypeInteger) {
                saw_mem_type = true;
                mem_types |= (uint32_t)attribs[i].value.value.i;
            }
        }
        if (saw_mem_type) {
            supported = (mem_types & VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2) != 0u;
        }
    }

    if (attribs != stack_attribs) {
        free(attribs);
    }
    return supported;
}

bool tr_vaapi_config_supports_drm_prime2(const vaapi_libs_t *l, VADisplay dpy, VAConfigID cfg_id) {
    return vaapi_config_query_drm_prime2(l, dpy, cfg_id, true);
}

bool tr_vaapi_display_supports_drm_prime2(const vaapi_libs_t *l, VADisplay dpy) {
    if (!l || !dpy || !l->vaCreateConfig || !l->vaDestroyConfig) {
        return false;
    }
    VAConfigID vpp_cfg = VA_INVALID_ID;
    if (l->vaCreateConfig(dpy, VAProfileNone, VAEntrypointVideoProc, NULL, 0, &vpp_cfg) != VA_STATUS_SUCCESS ||
        vpp_cfg == VA_INVALID_ID) {
        return false;
    }
    bool supported = vaapi_config_query_drm_prime2(l, dpy, vpp_cfg, false);
    l->vaDestroyConfig(dpy, vpp_cfg);
    return supported;
}
