#include "panel/tr_panel_internal.h"
#include "panel/tray/tr_panel_tray.h"
#ifdef TAILREMOTE_HAS_XDG_ACTIVATION
#include "xdg-activation-v1-client-protocol.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

void tr_panel_activation_bind(tr_wl_panel_t *p, struct wl_registry *reg,
                              uint32_t name, const char *iface, uint32_t version) {
#ifdef TAILREMOTE_HAS_XDG_ACTIVATION
    if (!p || !iface || p->activation_mgr) return;
    if (strcmp(iface, xdg_activation_v1_interface.name) == 0) {
        (void)version;
        p->activation_mgr = (struct xdg_activation_v1 *)wl_registry_bind(
            reg, name, &xdg_activation_v1_interface, 1);
    }
#else
    (void)p; (void)reg; (void)name; (void)iface; (void)version;
#endif
}

void tr_panel_activation_disconnect(tr_wl_panel_t *p) {
#ifdef TAILREMOTE_HAS_XDG_ACTIVATION
    if (!p) return;
    if (p->activation_mgr) {
        xdg_activation_v1_destroy(p->activation_mgr);
        p->activation_mgr = NULL;
    }
#else
    (void)p;
#endif
}

void tr_panel_apply_activation_token(tr_wl_panel_t *p) {
    if (!p || !p->surface) return;
    char token[256] = {0};
    if (p->startup_activation_token[0]) {
        snprintf(token, sizeof(token), "%s", p->startup_activation_token);
        p->startup_activation_token[0] = '\0';
        if (p->tray) {
            (void)tr_panel_tray_take_activation_token(p->tray, NULL, 0);
        }
    } else if (!p->tray || !tr_panel_tray_take_activation_token(p->tray, token, sizeof(token))) {
        return;
    }
#ifdef TAILREMOTE_HAS_XDG_ACTIVATION
    if (p->activation_mgr && token[0]) {
        xdg_activation_v1_activate(p->activation_mgr, token, p->surface);
        if (p->display) wl_display_flush(p->display);
    }
#endif
}

void tr_panel_hide_to_tray(tr_wl_panel_t *p) {
    if (!p || p->hidden) return;
    tr_panel_wayland_destroy_window(p);
    if (p->display) wl_display_flush(p->display);

    p->hidden = true;
    p->configured = false;
    p->suspended = false;
    p->dirty = false;
    p->mapped_traced = false;
    p->compositor_sized = false;
    p->has_pending_decoration_mode = false;
    p->pending_decoration_mode = 0;
    p->state.server_decorations = false;
    p->ptr_inside = false;
    p->scroll_dragging = false;
    p->hovered = (tr_hit_t){ TR_HIT_NONE, -1 };
    p->pressed = (tr_hit_t){ TR_HIT_NONE, -1 };
    p->focused = (tr_hit_t){ TR_HIT_NONE, -1 };
    p->kbd_mods = 0;
    p->cursor_is_pointer = false;
    p->state.port_editing = false;
    p->state.port_err = false;
    p->state.update_sheet_open = false;

    if (p->trace_mapped && p->display) {
        if (wl_display_roundtrip(p->display) >= 0 && wl_display_get_error(p->display) == 0) {
            printf("[panel] hidden\n");
            fflush(stdout);
        }
    }

    if (p->tray) {
        tr_panel_tray_set_visible(p->tray, false);
    }
}

void tr_panel_restore_from_tray(tr_wl_panel_t *p) {
    if (!p) return;
    if (!p->hidden) {
        tr_panel_apply_activation_token(p);
        if (p->cfg.fuzz_steps == 0) {
            tr_panel_start_refresh_async(p);
        }
        return;
    }

    p->hidden = false;
    p->configured = false;
    p->suspended = false;
    p->dirty = false;
    p->mapped_traced = false;

    if (!tr_panel_wayland_create_window(p)) {
        p->running = false;
        return;
    }
    tr_panel_apply_activation_token(p);

    if (p->cfg.fuzz_steps == 0) {
        tr_panel_start_refresh_async(p);
        if (p->probe_mu_init && !p->probe_thread_active) {
            p->next_probe_ms = tr_panel_monotonic_ms();
        }
    }
    if (p->tray) {
        tr_panel_tray_set_visible(p->tray, true);
    }
}

void tr_panel_request_close(tr_wl_panel_t *p) {
    if (!p) return;
    if (p->tray && tr_panel_tray_is_active(p->tray)) {
        tr_panel_hide_to_tray(p);
    } else {
        p->running = false;
    }
}

static void on_tray_activate(void *userdata) {
    tr_wl_panel_t *p = (tr_wl_panel_t *)userdata;
    if (!p) return;
    if (p->hidden) {
        tr_panel_restore_from_tray(p);
    } else if (tr_panel_tray_is_active(p->tray)) {
        tr_panel_hide_to_tray(p);
    }
}

static void on_tray_show(void *userdata, const char *activation_token) {
    (void)activation_token;
    tr_wl_panel_t *p = (tr_wl_panel_t *)userdata;
    if (!p) return;
    tr_panel_restore_from_tray(p);
}

static void on_tray_quit(void *userdata) {
    tr_wl_panel_t *p = (tr_wl_panel_t *)userdata;
    if (!p) return;
    p->running = false;
}

static void on_tray_availability_changed(void *userdata, bool active) {
    tr_wl_panel_t *p = (tr_wl_panel_t *)userdata;
    if (!p) return;
    if (!active && p->hidden) {
        tr_panel_restore_from_tray(p);
    }
}

void tr_panel_tray_init_panel(tr_wl_panel_t *p, bool *out_activated_existing) {
    if (out_activated_existing) *out_activated_existing = false;
    if (!p) return;
    tr_panel_tray_consume_env_activation_token(p->startup_activation_token, sizeof(p->startup_activation_token));
    const char *no_tray_env = getenv("TAILREMOTE_PANEL_NO_TRAY");
    if (p->cfg.no_tray || p->cfg.fuzz_steps > 0 || (no_tray_env && no_tray_env[0] != '\0')) {
        return;
    }

    tr_panel_tray_config_t tcfg;
    memset(&tcfg, 0, sizeof(tcfg));
    tcfg.callbacks.on_activate = on_tray_activate;
    tcfg.callbacks.on_show = on_tray_show;
    tcfg.callbacks.on_quit = on_tray_quit;
    tcfg.callbacks.on_availability_changed = on_tray_availability_changed;
    tcfg.userdata = p;
    tcfg.initially_visible = true;
    tcfg.startup_activation_token = p->startup_activation_token;

    p->tray = tr_panel_tray_create(&tcfg, out_activated_existing);
}

void tr_panel_tray_cleanup_panel(tr_wl_panel_t *p) {
    if (!p || !p->tray) return;
    tr_panel_tray_destroy(p->tray);
    p->tray = NULL;
}
