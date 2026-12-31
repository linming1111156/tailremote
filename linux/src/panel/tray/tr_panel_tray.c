#include "panel/tray/tr_panel_tray_internal.h"

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void tr_panel_tray_consume_env_activation_token(char *out, size_t cap) {
    if (out && cap > 0) out[0] = '\0';
    const char *tok = getenv("XDG_ACTIVATION_TOKEN");
    if (!tok || !tok[0]) tok = getenv("DESKTOP_STARTUP_ID");
    if (tok && tok[0] && out && cap > 0) {
        snprintf(out, cap, "%s", tok);
    }
    unsetenv("XDG_ACTIVATION_TOKEN");
    unsetenv("DESKTOP_STARTUP_ID");
}

#ifdef TAILREMOTE_HAS_SDBUS

static const int kIconSizes[3] = { 22, 32, 48 };

static bool is_sni_host_name(const char *name) {
    if (!name) return false;
    return strncmp(name, TR_HOST_PREFIX, strlen(TR_HOST_PREFIX)) == 0 ||
           strcmp(name, "org.kde.StatusNotifierHost") == 0;
}

static void host_set_add(tr_panel_tray_t *t, const char *name) {
    if (!is_sni_host_name(name)) return;
    t->saw_named_host = true;
    for (size_t i = 0; i < t->host_count; ++i) {
        if (strcmp(t->host_names[i], name) == 0) return;
    }
    if (t->host_count < TR_MAX_HOSTS) {
        snprintf(t->host_names[t->host_count], sizeof(t->host_names[0]), "%s", name);
        t->host_count++;
    }
}

static void host_set_remove(tr_panel_tray_t *t, const char *name) {
    if (!is_sni_host_name(name)) return;
    for (size_t i = 0; i < t->host_count; ++i) {
        if (strcmp(t->host_names[i], name) == 0) {
            t->host_count--;
            if (i < t->host_count) {
                memcpy(t->host_names[i], t->host_names[t->host_count], sizeof(t->host_names[0]));
            }
            return;
        }
    }
}

static void refresh_watcher_is_kded(tr_panel_tray_t *t) {
    t->watcher_is_kded = t->watcher_owner[0] != '\0' &&
        ((t->kded6_owner[0] != '\0' && strcmp(t->watcher_owner, t->kded6_owner) == 0) ||
         (t->kded5_owner[0] != '\0' && strcmp(t->watcher_owner, t->kded5_owner) == 0));
}

static bool compute_tray_active(const tr_panel_tray_t *t) {
    if (!t || t->bus_lost || !t->watcher_present || !t->registered) return false;
    if (t->watcher_owner_pending || t->kded6_pending || t->kded5_pending) return false;
    if (t->host_count > 0) return true;
    if (t->watcher_is_kded) return false;
    if (t->saw_named_host) return false;
    return t->watcher_reports_host;
}

static void update_tray_active(tr_panel_tray_t *t) {
    bool next = compute_tray_active(t);
    if (next == t->tray_active) return;
    t->tray_active = next;
    if (t->callbacks.on_availability_changed) {
        t->callbacks.on_availability_changed(t->userdata, next);
    }
}

static void ensure_pixmaps(tr_panel_tray_t *t) {
    if (t->pixmaps_ready) return;
    t->pixmaps_ready = true;
    for (size_t i = 0; i < 3; ++i) {
        int sz = kIconSizes[i];
        size_t len = (size_t)sz * (size_t)sz * 4U;
        uint8_t *buf = (uint8_t *)malloc(len);
        if (!buf) continue;
        tr_panel_tray_render_pixmap(sz, buf);
        t->pixmaps[i].size = sz;
        t->pixmaps[i].argb_be = buf;
        t->pixmaps[i].byte_len = len;
    }
}

static void store_activation_token(tr_panel_tray_t *t, const char *token) {
    if (!t) return;
    if (token && token[0]) {
        snprintf(t->activation_token, sizeof(t->activation_token), "%s", token);
    }
}

/* ============================================================================
 * Single-instance com.tailremote.Panel interface
 * ============================================================================ */

static int panel_method_show(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    const char *token = "";
    int r = sd_bus_message_read(m, "s", &token);
    if (r < 0) return r;
    store_activation_token(t, token);
    if (t->callbacks.on_show) {
        t->callbacks.on_show(t->userdata, token ? token : "");
    }
    return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable g_panel_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Show", "s", "", panel_method_show, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END
};

/* ============================================================================
 * org.kde.StatusNotifierItem interface (/StatusNotifierItem)
 * ============================================================================ */

static int sni_method_noop_ii(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    (void)err;
    int32_t x = 0, y = 0;
    int r = sd_bus_message_read(m, "ii", &x, &y);
    if (r < 0) return r;
    return sd_bus_reply_method_return(m, "");
}

static int sni_method_activate(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    int32_t x = 0, y = 0;
    int r = sd_bus_message_read(m, "ii", &x, &y);
    if (r < 0) return r;
    if (t->callbacks.on_activate) {
        t->callbacks.on_activate(t->userdata);
    }
    return sd_bus_reply_method_return(m, "");
}

static int sni_method_scroll(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    (void)err;
    int32_t delta = 0;
    const char *orientation = NULL;
    int r = sd_bus_message_read(m, "is", &delta, &orientation);
    if (r < 0) return r;
    return sd_bus_reply_method_return(m, "");
}

static int sni_method_activation_token(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    const char *token = "";
    int r = sd_bus_message_read(m, "s", &token);
    if (r < 0) return r;
    store_activation_token(t, token);
    return sd_bus_reply_method_return(m, "");
}

static int sni_prop_str(sd_bus *bus, const char *path, const char *iface,
                        const char *prop, sd_bus_message *reply, void *userdata,
                        sd_bus_error *err) {
    (void)bus; (void)path; (void)iface; (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    if (strcmp(prop, "Category") == 0) return sd_bus_message_append(reply, "s", "ApplicationStatus");
    if (strcmp(prop, "Id") == 0) return sd_bus_message_append(reply, "s", "tailremote");
    if (strcmp(prop, "Title") == 0) return sd_bus_message_append(reply, "s", "TailRemote");
    if (strcmp(prop, "Status") == 0) return sd_bus_message_append(reply, "s", "Active");
    if (strcmp(prop, "IconName") == 0) return sd_bus_message_append(reply, "s", t->icon_name);
    return sd_bus_message_append(reply, "s", "");
}

static int sni_prop_window_id(sd_bus *bus, const char *path, const char *iface,
                              const char *prop, sd_bus_message *reply, void *userdata,
                              sd_bus_error *err) {
    (void)bus; (void)path; (void)iface; (void)prop; (void)userdata; (void)err;
    return sd_bus_message_append(reply, "u", 0U);
}

static int sni_prop_icon_pixmap(sd_bus *bus, const char *path, const char *iface,
                                const char *prop, sd_bus_message *reply, void *userdata,
                                sd_bus_error *err) {
    (void)bus; (void)path; (void)iface; (void)prop; (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    ensure_pixmaps(t);
    int r = sd_bus_message_open_container(reply, 'a', "(iiay)");
    if (r < 0) return r;
    for (size_t i = 0; i < 3; ++i) {
        if (!t->pixmaps[i].argb_be) continue;
        r = sd_bus_message_open_container(reply, 'r', "iiay");
        if (r < 0) return r;
        r = sd_bus_message_append(reply, "ii", (int32_t)t->pixmaps[i].size,
                                  (int32_t)t->pixmaps[i].size);
        if (r < 0) return r;
        r = sd_bus_message_append_array(reply, 'y', t->pixmaps[i].argb_be,
                                        t->pixmaps[i].byte_len);
        if (r < 0) return r;
        r = sd_bus_message_close_container(reply);
        if (r < 0) return r;
    }
    return sd_bus_message_close_container(reply);
}

static int sni_prop_empty_pixmap(sd_bus *bus, const char *path, const char *iface,
                                 const char *prop, sd_bus_message *reply, void *userdata,
                                 sd_bus_error *err) {
    (void)bus; (void)path; (void)iface; (void)prop; (void)userdata; (void)err;
    int r = sd_bus_message_open_container(reply, 'a', "(iiay)");
    if (r < 0) return r;
    return sd_bus_message_close_container(reply);
}

static int sni_prop_tooltip(sd_bus *bus, const char *path, const char *iface,
                            const char *prop, sd_bus_message *reply, void *userdata,
                            sd_bus_error *err) {
    (void)bus; (void)path; (void)iface; (void)prop; (void)userdata; (void)err;
    int r = sd_bus_message_open_container(reply, 'r', "sa(iiay)ss");
    if (r < 0) return r;
    r = sd_bus_message_append(reply, "s", "");
    if (r < 0) return r;
    r = sd_bus_message_open_container(reply, 'a', "(iiay)");
    if (r < 0) return r;
    r = sd_bus_message_close_container(reply);
    if (r < 0) return r;
    r = sd_bus_message_append(reply, "ss", "TailRemote", "");
    if (r < 0) return r;
    return sd_bus_message_close_container(reply);
}

static int sni_prop_item_is_menu(sd_bus *bus, const char *path, const char *iface,
                                 const char *prop, sd_bus_message *reply, void *userdata,
                                 sd_bus_error *err) {
    (void)bus; (void)path; (void)iface; (void)prop; (void)userdata; (void)err;
    return sd_bus_message_append(reply, "b", 0);
}

static int sni_prop_menu(sd_bus *bus, const char *path, const char *iface,
                         const char *prop, sd_bus_message *reply, void *userdata,
                         sd_bus_error *err) {
    (void)bus; (void)path; (void)iface; (void)prop; (void)userdata; (void)err;
    return sd_bus_message_append(reply, "o", TR_MENU_PATH);
}

static const sd_bus_vtable g_sni_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("ContextMenu", "ii", "", sni_method_noop_ii, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Activate", "ii", "", sni_method_activate, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SecondaryActivate", "ii", "", sni_method_noop_ii, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Scroll", "is", "", sni_method_scroll, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ProvideXdgActivationToken", "s", "", sni_method_activation_token, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("Category", "s", sni_prop_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Id", "s", sni_prop_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Title", "s", sni_prop_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Status", "s", sni_prop_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("WindowId", "u", sni_prop_window_id, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("IconName", "s", sni_prop_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("IconThemePath", "s", sni_prop_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("IconPixmap", "a(iiay)", sni_prop_icon_pixmap, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("OverlayIconName", "s", sni_prop_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("OverlayIconPixmap", "a(iiay)", sni_prop_empty_pixmap, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("AttentionIconName", "s", sni_prop_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("AttentionIconPixmap", "a(iiay)", sni_prop_empty_pixmap, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("AttentionMovieName", "s", sni_prop_str, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("ToolTip", "(sa(iiay)ss)", sni_prop_tooltip, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("ItemIsMenu", "b", sni_prop_item_is_menu, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Menu", "o", sni_prop_menu, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_SIGNAL("NewTitle", "", 0),
    SD_BUS_SIGNAL("NewIcon", "", 0),
    SD_BUS_SIGNAL("NewAttentionIcon", "", 0),
    SD_BUS_SIGNAL("NewOverlayIcon", "", 0),
    SD_BUS_SIGNAL("NewToolTip", "", 0),
    SD_BUS_SIGNAL("NewStatus", "s", 0),
    SD_BUS_VTABLE_END
};

/* ============================================================================
 * StatusNotifierWatcher & StatusNotifierHost-* async lifecycle
 * ============================================================================ */

static int on_register_reply(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    t->slot_register = sd_bus_slot_unref(t->slot_register);
    if (!t->watcher_present) return 0;
    t->registered = !sd_bus_message_is_method_error(m, NULL);
    update_tray_active(t);
    return 0;
}

static int on_host_prop_reply(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    t->slot_host_prop = sd_bus_slot_unref(t->slot_host_prop);
    if (!t->watcher_present || sd_bus_message_is_method_error(m, NULL)) return 0;
    int reg = 0;
    if (sd_bus_message_enter_container(m, 'v', "b") > 0 &&
        sd_bus_message_read(m, "b", &reg) > 0) {
        (void)sd_bus_message_exit_container(m);
        t->watcher_reports_host = (reg != 0);
        update_tray_active(t);
    }
    return 0;
}

static int on_owner_watcher_reply(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    t->slot_owner_watcher = sd_bus_slot_unref(t->slot_owner_watcher);
    t->watcher_owner_pending = false;
    if (!sd_bus_message_is_method_error(m, NULL)) {
        const char *owner = NULL;
        if (sd_bus_message_read(m, "s", &owner) > 0 && owner && owner[0]) {
            snprintf(t->watcher_owner, sizeof(t->watcher_owner), "%s", owner);
        }
    }
    refresh_watcher_is_kded(t);
    update_tray_active(t);
    return 0;
}

static int on_owner_kded6_reply(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    t->slot_owner_kded6 = sd_bus_slot_unref(t->slot_owner_kded6);
    t->kded6_pending = false;
    if (!sd_bus_message_is_method_error(m, NULL)) {
        const char *owner = NULL;
        if (sd_bus_message_read(m, "s", &owner) > 0 && owner && owner[0]) {
            snprintf(t->kded6_owner, sizeof(t->kded6_owner), "%s", owner);
        }
    }
    refresh_watcher_is_kded(t);
    update_tray_active(t);
    return 0;
}

static int on_owner_kded5_reply(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    t->slot_owner_kded5 = sd_bus_slot_unref(t->slot_owner_kded5);
    t->kded5_pending = false;
    if (!sd_bus_message_is_method_error(m, NULL)) {
        const char *owner = NULL;
        if (sd_bus_message_read(m, "s", &owner) > 0 && owner && owner[0]) {
            snprintf(t->kded5_owner, sizeof(t->kded5_owner), "%s", owner);
        }
    }
    refresh_watcher_is_kded(t);
    update_tray_active(t);
    return 0;
}

static void start_watcher_registration(tr_panel_tray_t *t) {
    if (!t || !t->bus || t->bus_lost) return;
    t->slot_register = sd_bus_slot_unref(t->slot_register);
    t->slot_host_prop = sd_bus_slot_unref(t->slot_host_prop);
    t->registered = false;
    t->watcher_reports_host = false;

    (void)sd_bus_call_method_async(
        t->bus, &t->slot_register,
        TR_WATCHER_DEST, TR_WATCHER_PATH, TR_WATCHER_IFACE,
        "RegisterStatusNotifierItem",
        on_register_reply, t, "s", TR_SNI_PATH);

    (void)sd_bus_call_method_async(
        t->bus, &t->slot_host_prop,
        TR_WATCHER_DEST, TR_WATCHER_PATH, "org.freedesktop.DBus.Properties",
        "Get",
        on_host_prop_reply, t, "ss", TR_WATCHER_IFACE, "IsStatusNotifierHostRegistered");
}

static int on_name_owner_changed(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    const char *name = NULL, *old_owner = NULL, *new_owner = NULL;
    if (sd_bus_message_read(m, "sss", &name, &old_owner, &new_owner) < 0 || !name) {
        return 0;
    }
    if (strcmp(name, TR_WATCHER_DEST) == 0) {
        t->slot_owner_watcher = sd_bus_slot_unref(t->slot_owner_watcher);
        t->watcher_owner_pending = false;
        if (!new_owner || !new_owner[0]) {
            t->watcher_present = false;
            t->watcher_owner[0] = '\0';
            t->registered = false;
            t->watcher_reports_host = false;
            t->slot_register = sd_bus_slot_unref(t->slot_register);
            t->slot_host_prop = sd_bus_slot_unref(t->slot_host_prop);
            refresh_watcher_is_kded(t);
            update_tray_active(t);
        } else {
            t->watcher_present = true;
            snprintf(t->watcher_owner, sizeof(t->watcher_owner), "%s", new_owner);
            t->saw_named_host = (t->host_count > 0);
            refresh_watcher_is_kded(t);
            start_watcher_registration(t);
            update_tray_active(t);
        }
    } else if (strcmp(name, TR_KDED6_NAME) == 0) {
        t->slot_owner_kded6 = sd_bus_slot_unref(t->slot_owner_kded6);
        t->kded6_pending = false;
        snprintf(t->kded6_owner, sizeof(t->kded6_owner), "%s", (new_owner && new_owner[0]) ? new_owner : "");
        refresh_watcher_is_kded(t);
        update_tray_active(t);
    } else if (strcmp(name, TR_KDED5_NAME) == 0) {
        t->slot_owner_kded5 = sd_bus_slot_unref(t->slot_owner_kded5);
        t->kded5_pending = false;
        snprintf(t->kded5_owner, sizeof(t->kded5_owner), "%s", (new_owner && new_owner[0]) ? new_owner : "");
        refresh_watcher_is_kded(t);
        update_tray_active(t);
    } else if (is_sni_host_name(name)) {
        if (new_owner && new_owner[0]) {
            host_set_add(t, name);
        } else {
            host_set_remove(t, name);
        }
        update_tray_active(t);
    }
    return 0;
}

static int on_host_registered_signal(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)m; (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    if (!t->watcher_present) return 0;
    t->watcher_reports_host = true;
    if (t->host_count == 0) t->saw_named_host = false;
    update_tray_active(t);
    return 0;
}

static int on_host_unregistered_signal(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)m; (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    t->watcher_reports_host = false;
    update_tray_active(t);
    return 0;
}

static int on_list_names_reply(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    t->slot_list_names = sd_bus_slot_unref(t->slot_list_names);
    if (sd_bus_message_is_method_error(m, NULL)) return 0;
    if (sd_bus_message_enter_container(m, 'a', "s") < 0) return 0;

    bool found_watcher = false, found_kded6 = false, found_kded5 = false;
    const char *name = NULL;
    while (sd_bus_message_read(m, "s", &name) > 0) {
        if (strcmp(name, TR_WATCHER_DEST) == 0) {
            found_watcher = true;
        } else if (strcmp(name, TR_KDED6_NAME) == 0) {
            found_kded6 = true;
        } else if (strcmp(name, TR_KDED5_NAME) == 0) {
            found_kded5 = true;
        } else if (is_sni_host_name(name)) {
            host_set_add(t, name);
        }
    }
    (void)sd_bus_message_exit_container(m);

    if (found_kded6 && !t->kded6_owner[0] && !t->slot_owner_kded6) {
        t->kded6_pending = true;
        if (sd_bus_call_method_async(
                t->bus, &t->slot_owner_kded6,
                "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                "GetNameOwner", on_owner_kded6_reply, t, "s", TR_KDED6_NAME) < 0) {
            t->kded6_pending = false;
        }
    }
    if (found_kded5 && !t->kded5_owner[0] && !t->slot_owner_kded5) {
        t->kded5_pending = true;
        if (sd_bus_call_method_async(
                t->bus, &t->slot_owner_kded5,
                "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                "GetNameOwner", on_owner_kded5_reply, t, "s", TR_KDED5_NAME) < 0) {
            t->kded5_pending = false;
        }
    }
    if (found_watcher && !t->watcher_present) {
        t->watcher_present = true;
        if (!t->watcher_owner[0] && !t->slot_owner_watcher) {
            t->watcher_owner_pending = true;
            if (sd_bus_call_method_async(
                    t->bus, &t->slot_owner_watcher,
                    "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                    "GetNameOwner", on_owner_watcher_reply, t, "s", TR_WATCHER_DEST) < 0) {
                t->watcher_owner_pending = false;
            }
        }
        start_watcher_registration(t);
    }
    refresh_watcher_is_kded(t);
    update_tray_active(t);
    return 0;
}

static int call_existing_instance_show(sd_bus *bus, const char *token) {
    sd_bus_message *m = NULL;
    sd_bus_message *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    int r = sd_bus_message_new_method_call(bus, &m, TR_PANEL_BUS_NAME,
                                           TR_PANEL_BUS_PATH, TR_PANEL_BUS_NAME, "Show");
    if (r < 0) return r;
    r = sd_bus_message_append(m, "s", token ? token : "");
    if (r >= 0) {
        r = sd_bus_call(bus, m, 5000000ULL, &err, &reply);
    }
    sd_bus_error_free(&err);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
    return r;
}

tr_panel_tray_t *tr_panel_tray_create(const tr_panel_tray_config_t *cfg,
                                      bool *out_activated_existing) {
    if (out_activated_existing) *out_activated_existing = false;
    char startup_token[256];
    if (cfg && cfg->startup_activation_token && cfg->startup_activation_token[0]) {
        snprintf(startup_token, sizeof(startup_token), "%s", cfg->startup_activation_token);
    } else {
        tr_panel_tray_consume_env_activation_token(startup_token, sizeof(startup_token));
    }

    sd_bus *bus = NULL;
    if (sd_bus_open_user(&bus) < 0 || !bus) {
        return NULL;
    }

    tr_panel_tray_t *t = (tr_panel_tray_t *)calloc(1, sizeof(*t));
    if (!t) {
        sd_bus_flush_close_unref(bus);
        return NULL;
    }
    t->bus = bus;
    t->menu_revision = 1;
    if (cfg) {
        t->callbacks = cfg->callbacks;
        t->userdata = cfg->userdata;
        t->visible = cfg->initially_visible;
    } else {
        t->visible = true;
    }
    store_activation_token(t, startup_token);
    tr_panel_tray_resolve_icon_name(t->icon_name, sizeof(t->icon_name));

    if (sd_bus_add_object_vtable(bus, &t->slot_panel, TR_PANEL_BUS_PATH,
                                 TR_PANEL_BUS_NAME, g_panel_vtable, t) < 0 ||
        sd_bus_add_object_vtable(bus, &t->slot_sni, TR_SNI_PATH,
                                 TR_SNI_IFACE, g_sni_vtable, t) < 0 ||
        sd_bus_add_object_vtable(bus, &t->slot_menu, TR_MENU_PATH,
                                 TR_MENU_IFACE, tr_panel_tray_menu_vtable, t) < 0) {
        tr_panel_tray_destroy(t);
        return NULL;
    }

    int rn = sd_bus_request_name(bus, TR_PANEL_BUS_NAME, 0);
    if (rn == -EEXIST || rn == -EALREADY) {
        int cr = call_existing_instance_show(bus, startup_token);
        if (cr >= 0) {
            if (out_activated_existing) *out_activated_existing = true;
            tr_panel_tray_destroy(t);
            return NULL;
        }
        rn = sd_bus_request_name(bus, TR_PANEL_BUS_NAME, 0);
        if (rn == -EEXIST || rn == -EALREADY) {
            (void)call_existing_instance_show(bus, startup_token);
            if (out_activated_existing) *out_activated_existing = true;
            tr_panel_tray_destroy(t);
            return NULL;
        }
    }
    if (rn < 0) {
        tr_panel_tray_destroy(t);
        return NULL;
    }

    (void)sd_bus_add_match(
        bus, &t->slot_match_noc,
        "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
        "member='NameOwnerChanged',arg0namespace='org.kde'",
        on_name_owner_changed, t);
    (void)sd_bus_add_match(
        bus, &t->slot_match_host_reg,
        "type='signal',interface='" TR_WATCHER_IFACE "',path='" TR_WATCHER_PATH "',"
        "member='StatusNotifierHostRegistered'",
        on_host_registered_signal, t);
    (void)sd_bus_add_match(
        bus, &t->slot_match_host_unreg,
        "type='signal',interface='" TR_WATCHER_IFACE "',path='" TR_WATCHER_PATH "',"
        "member='StatusNotifierHostUnregistered'",
        on_host_unregistered_signal, t);

    (void)sd_bus_call_method_async(
        bus, &t->slot_list_names,
        "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "ListNames", on_list_names_reply, t, "");

    return t;
}

void tr_panel_tray_destroy(tr_panel_tray_t *t) {
    if (!t) return;
    t->slot_list_names = sd_bus_slot_unref(t->slot_list_names);
    t->slot_register = sd_bus_slot_unref(t->slot_register);
    t->slot_host_prop = sd_bus_slot_unref(t->slot_host_prop);
    t->slot_owner_watcher = sd_bus_slot_unref(t->slot_owner_watcher);
    t->slot_owner_kded6 = sd_bus_slot_unref(t->slot_owner_kded6);
    t->slot_owner_kded5 = sd_bus_slot_unref(t->slot_owner_kded5);
    t->slot_match_noc = sd_bus_slot_unref(t->slot_match_noc);
    t->slot_match_host_reg = sd_bus_slot_unref(t->slot_match_host_reg);
    t->slot_match_host_unreg = sd_bus_slot_unref(t->slot_match_host_unreg);
    t->slot_menu = sd_bus_slot_unref(t->slot_menu);
    t->slot_sni = sd_bus_slot_unref(t->slot_sni);
    t->slot_panel = sd_bus_slot_unref(t->slot_panel);
    if (t->bus) {
        sd_bus_flush_close_unref(t->bus);
        t->bus = NULL;
    }
    for (size_t i = 0; i < 3; ++i) {
        free(t->pixmaps[i].argb_be);
        t->pixmaps[i].argb_be = NULL;
    }
    free(t);
}

bool tr_panel_tray_is_active(const tr_panel_tray_t *t) {
    return t && t->tray_active;
}

void tr_panel_tray_set_visible(tr_panel_tray_t *t, bool visible) {
    if (!t || t->visible == visible) return;
    t->visible = visible;
    tr_panel_tray_menu_emit_label_updated(t);
}

bool tr_panel_tray_take_activation_token(tr_panel_tray_t *t, char *out, size_t cap) {
    if (!t || !t->activation_token[0]) return false;
    if (out && cap > 0) {
        snprintf(out, cap, "%s", t->activation_token);
    }
    t->activation_token[0] = '\0';
    return true;
}

bool tr_panel_tray_get_poll(tr_panel_tray_t *t, int *out_fd, short *out_events, int *out_timeout_ms) {
    if (out_fd) *out_fd = -1;
    if (out_events) *out_events = 0;
    if (out_timeout_ms) *out_timeout_ms = -1;
    if (!t || !t->bus || t->bus_lost) return false;

    int fd = sd_bus_get_fd(t->bus);
    int ev = sd_bus_get_events(t->bus);
    if (fd < 0 || ev < 0) return false;

    uint64_t timeout_usec = UINT64_MAX;
    int tr = sd_bus_get_timeout(t->bus, &timeout_usec);
    int timeout_ms = -1;
    if (tr >= 0 && timeout_usec != UINT64_MAX) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t now_usec = (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
        if (timeout_usec <= now_usec) {
            timeout_ms = 0;
        } else {
            uint64_t diff_ms = (timeout_usec - now_usec + 999ULL) / 1000ULL;
            timeout_ms = diff_ms > (uint64_t)INT_MAX ? INT_MAX : (int)diff_ms;
        }
    }

    if (out_fd) *out_fd = fd;
    if (out_events) *out_events = (short)ev;
    if (out_timeout_ms) *out_timeout_ms = timeout_ms;
    return true;
}

void tr_panel_tray_process(tr_panel_tray_t *t) {
    if (!t || !t->bus || t->bus_lost) return;
    int r = 0;
    while ((r = sd_bus_process(t->bus, NULL)) > 0) {
    }
    if (r < 0 && r != -EAGAIN && r != -EINTR) {
        t->bus_lost = true;
        t->watcher_present = false;
        t->registered = false;
        t->watcher_reports_host = false;
        t->host_count = 0;
        update_tray_active(t);
    }
}

#else

tr_panel_tray_t *tr_panel_tray_create(const tr_panel_tray_config_t *cfg,
                                      bool *out_activated_existing) {
    (void)cfg;
    unsetenv("XDG_ACTIVATION_TOKEN");
    unsetenv("DESKTOP_STARTUP_ID");
    if (out_activated_existing) *out_activated_existing = false;
    return NULL;
}

void tr_panel_tray_destroy(tr_panel_tray_t *tray) { (void)tray; }
bool tr_panel_tray_is_active(const tr_panel_tray_t *tray) { (void)tray; return false; }
void tr_panel_tray_set_visible(tr_panel_tray_t *tray, bool visible) { (void)tray; (void)visible; }
bool tr_panel_tray_take_activation_token(tr_panel_tray_t *tray, char *out, size_t cap) {
    (void)tray; (void)out; (void)cap; return false;
}
bool tr_panel_tray_get_poll(tr_panel_tray_t *tray, int *out_fd, short *out_events, int *out_timeout_ms) {
    (void)tray;
    if (out_fd) *out_fd = -1;
    if (out_events) *out_events = 0;
    if (out_timeout_ms) *out_timeout_ms = -1;
    return false;
}
void tr_panel_tray_process(tr_panel_tray_t *tray) { (void)tray; }

#endif
