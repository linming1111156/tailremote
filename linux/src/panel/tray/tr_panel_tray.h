#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tr_panel_tray tr_panel_tray_t;

typedef struct {
    void (*on_activate)(void *userdata);
    void (*on_show)(void *userdata, const char *activation_token);
    void (*on_quit)(void *userdata);
    void (*on_availability_changed)(void *userdata, bool active);
} tr_panel_tray_callbacks_t;

typedef struct {
    tr_panel_tray_callbacks_t callbacks;
    void *userdata;
    bool initially_visible;
    const char *startup_activation_token;
} tr_panel_tray_config_t;

/*
 * Initialize session D-Bus single-instance service, StatusNotifierItem, and DBusMenu.
 * If another panel instance already owns com.tailremote.Panel, sends Show() to it,
 * sets *out_activated_existing = true, and returns NULL.
 */
tr_panel_tray_t *tr_panel_tray_create(const tr_panel_tray_config_t *cfg,
                                      bool *out_activated_existing);

void tr_panel_tray_destroy(tr_panel_tray_t *tray);

bool tr_panel_tray_is_active(const tr_panel_tray_t *tray);

void tr_panel_tray_set_visible(tr_panel_tray_t *tray, bool visible);

bool tr_panel_tray_take_activation_token(tr_panel_tray_t *tray, char *out, size_t cap);
void tr_panel_tray_consume_env_activation_token(char *out, size_t cap);

bool tr_panel_tray_get_poll(tr_panel_tray_t *tray, int *out_fd, short *out_events, int *out_timeout_ms);

void tr_panel_tray_process(tr_panel_tray_t *tray);

/* Internal icon helpers shared between tr_panel_tray.c and icon renderer */
void tr_panel_tray_resolve_icon_name(char *out, size_t cap);
void tr_panel_tray_render_pixmap(int size, uint8_t *out_argb_be);

#ifdef __cplusplus
}
#endif
