#pragma once

#include "panel/tray/tr_panel_tray.h"

#ifdef TAILREMOTE_HAS_SDBUS
#include <systemd/sd-bus.h>

#define TR_PANEL_BUS_NAME   "com.tailremote.Panel"
#define TR_PANEL_BUS_PATH   "/com/tailremote/Panel"
#define TR_SNI_PATH         "/StatusNotifierItem"
#define TR_SNI_IFACE        "org.kde.StatusNotifierItem"
#define TR_WATCHER_DEST     "org.kde.StatusNotifierWatcher"
#define TR_WATCHER_PATH     "/StatusNotifierWatcher"
#define TR_WATCHER_IFACE    "org.kde.StatusNotifierWatcher"
#define TR_KDED6_NAME       "org.kde.kded6"
#define TR_KDED5_NAME       "org.kde.kded5"
#define TR_HOST_PREFIX      "org.kde.StatusNotifierHost-"
#define TR_MENU_PATH        "/Menu"
#define TR_MENU_IFACE       "com.canonical.dbusmenu"

#define TR_MAX_HOSTS        32
#define TR_DBUS_NAME_CAP    256

typedef struct {
    int size;
    uint8_t *argb_be;
    size_t byte_len;
} tr_tray_pixmap_t;

struct tr_panel_tray {
    sd_bus *bus;
    sd_bus_slot *slot_panel;
    sd_bus_slot *slot_sni;
    sd_bus_slot *slot_menu;
    sd_bus_slot *slot_match_noc;
    sd_bus_slot *slot_match_host_reg;
    sd_bus_slot *slot_match_host_unreg;
    sd_bus_slot *slot_list_names;
    sd_bus_slot *slot_register;
    sd_bus_slot *slot_host_prop;
    sd_bus_slot *slot_owner_watcher;
    sd_bus_slot *slot_owner_kded6;
    sd_bus_slot *slot_owner_kded5;

    tr_panel_tray_callbacks_t callbacks;
    void *userdata;

    bool bus_lost;
    bool visible;
    bool watcher_present;
    bool registered;
    bool watcher_reports_host;
    bool saw_named_host;
    bool watcher_is_kded;
    bool watcher_owner_pending;
    bool kded6_pending;
    bool kded5_pending;
    bool tray_active;
    uint32_t menu_revision;

    char watcher_owner[TR_DBUS_NAME_CAP];
    char kded6_owner[TR_DBUS_NAME_CAP];
    char kded5_owner[TR_DBUS_NAME_CAP];

    char host_names[TR_MAX_HOSTS][TR_DBUS_NAME_CAP];
    size_t host_count;

    char icon_name[64];
    tr_tray_pixmap_t pixmaps[3];
    bool pixmaps_ready;

    char activation_token[256];
};

extern const sd_bus_vtable tr_panel_tray_menu_vtable[];
void tr_panel_tray_menu_emit_label_updated(tr_panel_tray_t *t);

#endif
