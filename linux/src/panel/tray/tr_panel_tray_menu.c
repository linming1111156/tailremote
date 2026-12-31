#include "panel/tray/tr_panel_tray_internal.h"

#ifdef TAILREMOTE_HAS_SDBUS
#include <errno.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int32_t *data;
    size_t len;
    size_t cap;
} tr_i32_vec_t;

typedef struct {
    const char **data;
    size_t len;
    size_t cap;
} tr_str_vec_t;

static bool i32_vec_push(tr_i32_vec_t *v, int32_t val) {
    if (v->len == v->cap) {
        size_t ncap = v->cap ? v->cap * 2 : 16;
        if (ncap > 65536) return false;
        int32_t *nd = (int32_t *)realloc(v->data, ncap * sizeof(*nd));
        if (!nd) return false;
        v->data = nd;
        v->cap = ncap;
    }
    v->data[v->len++] = val;
    return true;
}

static bool str_vec_push(tr_str_vec_t *v, const char *val) {
    if (v->len == v->cap) {
        size_t ncap = v->cap ? v->cap * 2 : 16;
        if (ncap > 65536) return false;
        const char **nd = (const char **)realloc(v->data, ncap * sizeof(*nd));
        if (!nd) return false;
        v->data = nd;
        v->cap = ncap;
    }
    v->data[v->len++] = val;
    return true;
}

static const char *toggle_item_label(const tr_panel_tray_t *t) {
    return t->visible ? "Hide" : "Show";
}

static bool prop_wanted(const tr_str_vec_t *filter, const char *name) {
    if (!filter || filter->len == 0) return true;
    for (size_t i = 0; i < filter->len; ++i) {
        if (strcmp(filter->data[i], name) == 0) return true;
    }
    return false;
}

static int read_prop_filter(sd_bus_message *m, tr_str_vec_t *out) {
    memset(out, 0, sizeof(*out));
    int r = sd_bus_message_enter_container(m, 'a', "s");
    if (r < 0) return r;
    const char *s = NULL;
    while ((r = sd_bus_message_read(m, "s", &s)) > 0) {
        if (!str_vec_push(out, s)) {
            free(out->data);
            out->data = NULL;
            return -ENOMEM;
        }
    }
    if (r < 0) {
        free(out->data);
        out->data = NULL;
        return r;
    }
    r = sd_bus_message_exit_container(m);
    if (r < 0) {
        free(out->data);
        out->data = NULL;
    }
    return r;
}

static int append_dict_str(sd_bus_message *reply, const char *key, const char *val) {
    int r = sd_bus_message_open_container(reply, 'e', "sv");
    if (r < 0) return r;
    r = sd_bus_message_append(reply, "s", key);
    if (r < 0) return r;
    r = sd_bus_message_open_container(reply, 'v', "s");
    if (r < 0) return r;
    r = sd_bus_message_append(reply, "s", val);
    if (r < 0) return r;
    r = sd_bus_message_close_container(reply);
    if (r < 0) return r;
    return sd_bus_message_close_container(reply);
}

static int append_dict_bool(sd_bus_message *reply, const char *key, int val) {
    int r = sd_bus_message_open_container(reply, 'e', "sv");
    if (r < 0) return r;
    r = sd_bus_message_append(reply, "s", key);
    if (r < 0) return r;
    r = sd_bus_message_open_container(reply, 'v', "b");
    if (r < 0) return r;
    r = sd_bus_message_append(reply, "b", val ? 1 : 0);
    if (r < 0) return r;
    r = sd_bus_message_close_container(reply);
    if (r < 0) return r;
    return sd_bus_message_close_container(reply);
}

static int append_item_props(sd_bus_message *reply, const tr_panel_tray_t *t, int32_t id,
                             const tr_str_vec_t *filter) {
    int r = sd_bus_message_open_container(reply, 'a', "{sv}");
    if (r < 0) return r;
    if (id == 0) {
        if (prop_wanted(filter, "children-display")) {
            r = append_dict_str(reply, "children-display", "submenu");
            if (r < 0) return r;
        }
    } else if (id == 1 || id == 2) {
        if (prop_wanted(filter, "type")) {
            r = append_dict_str(reply, "type", "standard");
            if (r < 0) return r;
        }
        if (prop_wanted(filter, "label")) {
            r = append_dict_str(reply, "label", id == 1 ? toggle_item_label(t) : "Quit");
            if (r < 0) return r;
        }
        if (prop_wanted(filter, "enabled")) {
            r = append_dict_bool(reply, "enabled", 1);
            if (r < 0) return r;
        }
        if (prop_wanted(filter, "visible")) {
            r = append_dict_bool(reply, "visible", 1);
            if (r < 0) return r;
        }
    }
    return sd_bus_message_close_container(reply);
}

static int append_layout_node(sd_bus_message *reply, const tr_panel_tray_t *t,
                              int32_t id, int32_t depth, const tr_str_vec_t *filter) {
    int r = sd_bus_message_open_container(reply, 'r', "ia{sv}av");
    if (r < 0) return r;
    r = sd_bus_message_append(reply, "i", id);
    if (r < 0) return r;
    r = append_item_props(reply, t, id, filter);
    if (r < 0) return r;
    r = sd_bus_message_open_container(reply, 'a', "v");
    if (r < 0) return r;
    if (id == 0 && (depth < 0 || depth > 0)) {
        int32_t next_depth = depth < 0 ? -1 : depth - 1;
        for (int32_t child = 1; child <= 2; ++child) {
            r = sd_bus_message_open_container(reply, 'v', "(ia{sv}av)");
            if (r < 0) return r;
            r = append_layout_node(reply, t, child, next_depth, filter);
            if (r < 0) return r;
            r = sd_bus_message_close_container(reply);
            if (r < 0) return r;
        }
    }
    r = sd_bus_message_close_container(reply);
    if (r < 0) return r;
    return sd_bus_message_close_container(reply);
}

static bool menu_id_valid(int32_t id) {
    return id == 0 || id == 1 || id == 2;
}

static void dispatch_menu_event(tr_panel_tray_t *t, int32_t id, const char *event_id) {
    if (!event_id || strcmp(event_id, "clicked") != 0) return;
    if (id == 1) {
        if (t->callbacks.on_activate) {
            t->callbacks.on_activate(t->userdata);
        }
    } else if (id == 2) {
        if (t->callbacks.on_quit) {
            t->callbacks.on_quit(t->userdata);
        }
    }
}

static int menu_get_layout(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    int32_t parent_id = 0, recursion_depth = 0;
    tr_str_vec_t filter = {0};
    int r = sd_bus_message_read(m, "ii", &parent_id, &recursion_depth);
    if (r < 0) return r;
    r = read_prop_filter(m, &filter);
    if (r < 0) return r;
    if (!menu_id_valid(parent_id)) {
        free(filter.data);
        return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_INVALID_ARGS, "Unknown menu id");
    }

    sd_bus_message *reply = NULL;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) r = sd_bus_message_append(reply, "u", t->menu_revision);
    if (r >= 0) r = append_layout_node(reply, t, parent_id, recursion_depth, &filter);
    if (r >= 0) r = sd_bus_send(t->bus, reply, NULL);
    sd_bus_message_unref(reply);
    free(filter.data);
    return r < 0 ? r : 1;
}

static int menu_get_group_properties(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    tr_i32_vec_t ids = {0};
    tr_str_vec_t filter = {0};

    int r = sd_bus_message_enter_container(m, 'a', "i");
    if (r < 0) return r;
    int32_t id = 0;
    while ((r = sd_bus_message_read(m, "i", &id)) > 0) {
        if (!i32_vec_push(&ids, id)) {
            free(ids.data);
            return -ENOMEM;
        }
    }
    if (r >= 0) r = sd_bus_message_exit_container(m);
    if (r >= 0) r = read_prop_filter(m, &filter);
    if (r < 0) {
        free(ids.data);
        return r;
    }

    if (ids.len == 0) {
        if (!i32_vec_push(&ids, 0) || !i32_vec_push(&ids, 1) || !i32_vec_push(&ids, 2)) {
            free(ids.data);
            free(filter.data);
            return -ENOMEM;
        }
    }

    sd_bus_message *reply = NULL;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) r = sd_bus_message_open_container(reply, 'a', "(ia{sv})");
    for (size_t i = 0; r >= 0 && i < ids.len; ++i) {
        if (!menu_id_valid(ids.data[i])) continue;
        r = sd_bus_message_open_container(reply, 'r', "ia{sv}");
        if (r >= 0) r = sd_bus_message_append(reply, "i", ids.data[i]);
        if (r >= 0) r = append_item_props(reply, t, ids.data[i], &filter);
        if (r >= 0) r = sd_bus_message_close_container(reply);
    }
    if (r >= 0) r = sd_bus_message_close_container(reply);
    if (r >= 0) r = sd_bus_send(t->bus, reply, NULL);
    sd_bus_message_unref(reply);
    free(ids.data);
    free(filter.data);
    return r < 0 ? r : 1;
}

static int menu_get_property(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    int32_t id = 0;
    const char *name = NULL;
    int r = sd_bus_message_read(m, "is", &id, &name);
    if (r < 0) return r;
    if (!menu_id_valid(id) || !name) {
        return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_INVALID_ARGS, "Unknown property");
    }
    if (id == 0 && strcmp(name, "children-display") == 0) {
        return sd_bus_reply_method_return(m, "v", "s", "submenu");
    }
    if (id == 1 || id == 2) {
        if (strcmp(name, "type") == 0) return sd_bus_reply_method_return(m, "v", "s", "standard");
        if (strcmp(name, "label") == 0) {
            return sd_bus_reply_method_return(m, "v", "s", id == 1 ? toggle_item_label(t) : "Quit");
        }
        if (strcmp(name, "enabled") == 0) return sd_bus_reply_method_return(m, "v", "b", 1);
        if (strcmp(name, "visible") == 0) return sd_bus_reply_method_return(m, "v", "b", 1);
    }
    return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_INVALID_ARGS, "Unknown property");
}

static int menu_event(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    int32_t id = 0;
    const char *event_id = NULL;
    uint32_t timestamp = 0;
    int r = sd_bus_message_read(m, "is", &id, &event_id);
    if (r < 0) return r;
    r = sd_bus_message_skip(m, "v");
    if (r < 0) return r;
    r = sd_bus_message_read(m, "u", &timestamp);
    if (r < 0) return r;
    if (menu_id_valid(id)) {
        dispatch_menu_event(t, id, event_id);
    }
    return sd_bus_reply_method_return(m, "");
}

static int menu_event_group(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    tr_i32_vec_t bad_ids = {0};
    size_t total = 0;

    int r = sd_bus_message_enter_container(m, 'a', "(isvu)");
    if (r < 0) return r;
    while ((r = sd_bus_message_enter_container(m, 'r', "isvu")) > 0) {
        int32_t id = 0;
        const char *event_id = NULL;
        uint32_t timestamp = 0;
        r = sd_bus_message_read(m, "is", &id, &event_id);
        if (r >= 0) r = sd_bus_message_skip(m, "v");
        if (r >= 0) r = sd_bus_message_read(m, "u", &timestamp);
        if (r >= 0) r = sd_bus_message_exit_container(m);
        if (r < 0) {
            free(bad_ids.data);
            return r;
        }
        total++;
        if (menu_id_valid(id)) {
            dispatch_menu_event(t, id, event_id);
        } else if (!i32_vec_push(&bad_ids, id)) {
            free(bad_ids.data);
            return -ENOMEM;
        }
    }
    if (r >= 0) r = sd_bus_message_exit_container(m);
    if (r < 0) {
        free(bad_ids.data);
        return r;
    }

    if (total > 0 && bad_ids.len == total) {
        free(bad_ids.data);
        return sd_bus_error_set(err, SD_BUS_ERROR_INVALID_ARGS, "Unknown menu item id");
    }

    sd_bus_message *reply = NULL;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) r = sd_bus_message_append_array(reply, 'i', bad_ids.data, bad_ids.len * sizeof(int32_t));
    if (r >= 0) r = sd_bus_send(t->bus, reply, NULL);
    sd_bus_message_unref(reply);
    free(bad_ids.data);
    return r < 0 ? r : 1;
}

static int menu_about_to_show(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata;
    (void)err;
    int32_t id = 0;
    int r = sd_bus_message_read(m, "i", &id);
    if (r < 0) return r;
    return sd_bus_reply_method_return(m, "b", 0);
}

static int menu_about_to_show_group(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    tr_panel_tray_t *t = (tr_panel_tray_t *)userdata;
    tr_i32_vec_t bad_ids = {0};
    size_t total = 0;

    int r = sd_bus_message_enter_container(m, 'a', "i");
    if (r < 0) return r;
    int32_t id = 0;
    while ((r = sd_bus_message_read(m, "i", &id)) > 0) {
        total++;
        if (!menu_id_valid(id) && !i32_vec_push(&bad_ids, id)) {
            free(bad_ids.data);
            return -ENOMEM;
        }
    }
    if (r >= 0) r = sd_bus_message_exit_container(m);
    if (r < 0) {
        free(bad_ids.data);
        return r;
    }

    if (total > 0 && bad_ids.len == total) {
        free(bad_ids.data);
        return sd_bus_error_set(err, SD_BUS_ERROR_INVALID_ARGS, "Unknown menu item id");
    }

    sd_bus_message *reply = NULL;
    r = sd_bus_message_new_method_return(m, &reply);
    if (r >= 0) r = sd_bus_message_append_array(reply, 'i', NULL, 0);
    if (r >= 0) r = sd_bus_message_append_array(reply, 'i', bad_ids.data, bad_ids.len * sizeof(int32_t));
    if (r >= 0) r = sd_bus_send(t->bus, reply, NULL);
    sd_bus_message_unref(reply);
    free(bad_ids.data);
    return r < 0 ? r : 1;
}

static int menu_prop_version(sd_bus *bus, const char *path, const char *iface,
                             const char *prop, sd_bus_message *reply, void *userdata,
                             sd_bus_error *err) {
    (void)bus; (void)path; (void)iface; (void)prop; (void)userdata; (void)err;
    return sd_bus_message_append(reply, "u", 3U);
}

static int menu_prop_direction(sd_bus *bus, const char *path, const char *iface,
                               const char *prop, sd_bus_message *reply, void *userdata,
                               sd_bus_error *err) {
    (void)bus; (void)path; (void)iface; (void)prop; (void)userdata; (void)err;
    return sd_bus_message_append(reply, "s", "ltr");
}

static int menu_prop_status(sd_bus *bus, const char *path, const char *iface,
                            const char *prop, sd_bus_message *reply, void *userdata,
                            sd_bus_error *err) {
    (void)bus; (void)path; (void)iface; (void)prop; (void)userdata; (void)err;
    return sd_bus_message_append(reply, "s", "normal");
}

static int menu_prop_icon_theme_path(sd_bus *bus, const char *path, const char *iface,
                                     const char *prop, sd_bus_message *reply, void *userdata,
                                     sd_bus_error *err) {
    (void)bus; (void)path; (void)iface; (void)prop; (void)userdata; (void)err;
    int r = sd_bus_message_open_container(reply, 'a', "s");
    if (r < 0) return r;
    return sd_bus_message_close_container(reply);
}

const sd_bus_vtable tr_panel_tray_menu_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("GetLayout", "iias", "u(ia{sv}av)", menu_get_layout, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetGroupProperties", "aias", "a(ia{sv})", menu_get_group_properties, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetProperty", "is", "v", menu_get_property, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Event", "isvu", "", menu_event, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("EventGroup", "a(isvu)", "ai", menu_event_group, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AboutToShow", "i", "b", menu_about_to_show, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AboutToShowGroup", "ai", "aiai", menu_about_to_show_group, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("Version", "u", menu_prop_version, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("TextDirection", "s", menu_prop_direction, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("Status", "s", menu_prop_status, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_PROPERTY("IconThemePath", "as", menu_prop_icon_theme_path, 0, SD_BUS_VTABLE_PROPERTY_CONST),
    SD_BUS_SIGNAL("ItemsPropertiesUpdated", "a(ia{sv})a(ias)", 0),
    SD_BUS_SIGNAL("LayoutUpdated", "ui", 0),
    SD_BUS_SIGNAL("ItemActivationRequested", "iu", 0),
    SD_BUS_VTABLE_END
};

void tr_panel_tray_menu_emit_label_updated(tr_panel_tray_t *t) {
    if (!t || !t->bus || t->bus_lost) return;
    sd_bus_message *sig = NULL;
    int r = sd_bus_message_new_signal(t->bus, &sig, TR_MENU_PATH, TR_MENU_IFACE,
                                      "ItemsPropertiesUpdated");
    if (r < 0) return;
    r = sd_bus_message_open_container(sig, 'a', "(ia{sv})");
    if (r >= 0) r = sd_bus_message_open_container(sig, 'r', "ia{sv}");
    if (r >= 0) r = sd_bus_message_append(sig, "i", 1);
    if (r >= 0) r = sd_bus_message_open_container(sig, 'a', "{sv}");
    if (r >= 0) r = append_dict_str(sig, "label", toggle_item_label(t));
    if (r >= 0) r = sd_bus_message_close_container(sig);
    if (r >= 0) r = sd_bus_message_close_container(sig);
    if (r >= 0) r = sd_bus_message_close_container(sig);
    if (r >= 0) r = sd_bus_message_open_container(sig, 'a', "(ias)");
    if (r >= 0) r = sd_bus_message_close_container(sig);
    if (r >= 0) (void)sd_bus_send(t->bus, sig, NULL);
    sd_bus_message_unref(sig);
}

#endif
