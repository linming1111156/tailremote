#include "panel/tray/tr_panel_tray.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>

#define CHECK(x) do { \
    if (!(x)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
        exit(1); \
    } \
} while (0)

typedef struct {
    sd_bus *bus;
    pthread_t thread;
    atomic_bool stop;
    atomic_int reg_count;
    atomic_bool host_registered;
    char last_sender[128];
    char last_service[128];
    pthread_mutex_t mu;
} mock_watcher_t;

static int watcher_dispatch(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    mock_watcher_t *w = (mock_watcher_t *)userdata;
    if (sd_bus_message_is_method_call(m, "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem")) {
        const char *svc = NULL;
        CHECK(sd_bus_message_read(m, "s", &svc) >= 0);
        pthread_mutex_lock(&w->mu);
        snprintf(w->last_sender, sizeof(w->last_sender), "%s", sd_bus_message_get_sender(m));
        snprintf(w->last_service, sizeof(w->last_service), "%s", svc ? svc : "");
        pthread_mutex_unlock(&w->mu);
        atomic_fetch_add(&w->reg_count, 1);
        return sd_bus_reply_method_return(m, "");
    }
    if (sd_bus_message_is_method_call(m, "org.freedesktop.DBus.Properties", "Get")) {
        const char *iface = NULL, *prop = NULL;
        CHECK(sd_bus_message_read(m, "ss", &iface, &prop) >= 0);
        if (strcmp(prop, "IsStatusNotifierHostRegistered") == 0) {
            int val = atomic_load(&w->host_registered) ? 1 : 0;
            return sd_bus_reply_method_return(m, "v", "b", val);
        }
    }
    return 0;
}

static void *watcher_thread(void *arg) {
    mock_watcher_t *w = (mock_watcher_t *)arg;
    while (!atomic_load(&w->stop)) {
        int r = sd_bus_process(w->bus, NULL);
        if (r < 0) break;
        if (r == 0) (void)sd_bus_wait(w->bus, 10000);
    }
    return NULL;
}

static void watcher_start_ex(mock_watcher_t *w, bool host_reg, const char *extra_name) {
    memset(w, 0, sizeof(*w));
    pthread_mutex_init(&w->mu, NULL);
    atomic_init(&w->stop, false);
    atomic_init(&w->reg_count, 0);
    atomic_init(&w->host_registered, host_reg);
    CHECK(sd_bus_open_user(&w->bus) >= 0);
    CHECK(sd_bus_add_filter(w->bus, NULL, watcher_dispatch, w) >= 0);
    if (extra_name) CHECK(sd_bus_request_name(w->bus, extra_name, 0) >= 0);
    CHECK(sd_bus_request_name(w->bus, "org.kde.StatusNotifierWatcher", 0) >= 0);
    CHECK(pthread_create(&w->thread, NULL, watcher_thread, w) == 0);
}

static void watcher_stop(mock_watcher_t *w) {
    atomic_store(&w->stop, true);
    pthread_join(w->thread, NULL);
    sd_bus_flush_close_unref(w->bus);
    w->bus = NULL;
    pthread_mutex_destroy(&w->mu);
}

typedef struct {
    tr_panel_tray_t *tray;
    bool visible;
    bool active;
    int activate_count;
    int show_count;
    int quit_count;
    int avail_changes;
    int auto_restores;
    char last_show_token[128];
} test_app_t;

static void app_on_activate(void *ud) {
    test_app_t *a = (test_app_t *)ud;
    a->activate_count++;
    a->visible = !a->visible;
    tr_panel_tray_set_visible(a->tray, a->visible);
}

static void app_on_show(void *ud, const char *tok) {
    test_app_t *a = (test_app_t *)ud;
    a->show_count++;
    snprintf(a->last_show_token, sizeof(a->last_show_token), "%s", tok ? tok : "");
    a->visible = true;
    tr_panel_tray_set_visible(a->tray, true);
}

static void app_on_quit(void *ud) {
    ((test_app_t *)ud)->quit_count++;
}

static void app_on_avail(void *ud, bool active) {
    test_app_t *a = (test_app_t *)ud;
    a->active = active;
    a->avail_changes++;
    if (!active && !a->visible) {
        a->visible = true;
        a->auto_restores++;
        tr_panel_tray_set_visible(a->tray, true);
    }
}

static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void pump_tray(tr_panel_tray_t *tray, sd_bus *client, int ms) {
    int64_t deadline = mono_ms() + ms;
    while (mono_ms() < deadline) {
        if (tray) tr_panel_tray_process(tray);
        if (client) while (sd_bus_process(client, NULL) > 0) {}
        struct pollfd pfds[2];
        nfds_t nfds = 0;
        int tfd = -1, ttmo = -1;
        short tev = 0;
        if (tray && tr_panel_tray_get_poll(tray, &tfd, &tev, &ttmo)) {
            pfds[nfds++] = (struct pollfd){ .fd = tfd, .events = tev };
        }
        if (client) {
            int cfd = sd_bus_get_fd(client), cev = sd_bus_get_events(client);
            if (cfd >= 0 && cev >= 0) pfds[nfds++] = (struct pollfd){ .fd = cfd, .events = (short)cev };
        }
        int64_t rem = deadline - mono_ms();
        if (rem <= 0) break;
        int wait_ms = rem > 10 ? 10 : (int)rem;
        if (ttmo >= 0 && ttmo < wait_ms) wait_ms = ttmo;
        if (nfds > 0) (void)poll(pfds, nfds, wait_ms);
        else usleep(2000);
    }
    if (tray) tr_panel_tray_process(tray);
    if (client) while (sd_bus_process(client, NULL) > 0) {}
}

typedef struct {
    tr_panel_tray_t *tray;
    atomic_bool stop;
} pump_ctx_t;

static void *tray_pump_thread(void *arg) {
    pump_ctx_t *ctx = (pump_ctx_t *)arg;
    while (!atomic_load(&ctx->stop)) pump_tray(ctx->tray, NULL, 10);
    return NULL;
}

static char *call_get_str_prop(sd_bus *bus, const char *dest, const char *path,
                               const char *iface, const char *prop) {
    sd_bus_message *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    CHECK(sd_bus_call_method(bus, dest, path, "org.freedesktop.DBus.Properties", "Get",
                             &err, &reply, "ss", iface, prop) >= 0);
    const char *val = NULL;
    CHECK(sd_bus_message_enter_container(reply, 'v', "s") > 0);
    CHECK(sd_bus_message_read(reply, "s", &val) > 0);
    char *copy = strdup(val);
    sd_bus_message_unref(reply);
    sd_bus_error_free(&err);
    return copy;
}

typedef struct {
    int count;
    char last_label[64];
} signal_watch_t;

static int on_items_props_updated(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)err;
    signal_watch_t *sw = (signal_watch_t *)userdata;
    CHECK(sd_bus_message_enter_container(m, 'a', "(ia{sv})") > 0);
    while (sd_bus_message_enter_container(m, 'r', "ia{sv}") > 0) {
        int32_t id = 0;
        CHECK(sd_bus_message_read(m, "i", &id) > 0);
        CHECK(sd_bus_message_enter_container(m, 'a', "{sv}") > 0);
        while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
            const char *key = NULL;
            CHECK(sd_bus_message_read(m, "s", &key) > 0);
            if (id == 1 && strcmp(key, "label") == 0) {
                const char *val = NULL;
                CHECK(sd_bus_message_enter_container(m, 'v', "s") > 0);
                CHECK(sd_bus_message_read(m, "s", &val) > 0);
                snprintf(sw->last_label, sizeof(sw->last_label), "%s", val);
                sw->count++;
                CHECK(sd_bus_message_exit_container(m) >= 0);
            } else {
                CHECK(sd_bus_message_skip(m, "v") >= 0);
            }
            CHECK(sd_bus_message_exit_container(m) >= 0);
        }
        CHECK(sd_bus_message_exit_container(m) >= 0);
        CHECK(sd_bus_message_exit_container(m) >= 0);
    }
    CHECK(sd_bus_message_exit_container(m) >= 0);
    return 0;
}

static void verify_group_edge_cases(sd_bus *cli, const char *dest) {
    sd_bus_message *m = NULL, *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;

    /* EventGroup with all unknown IDs returns D-Bus INVALID_ARGS error */
    CHECK(sd_bus_call_method(cli, dest, "/Menu", "com.canonical.dbusmenu", "EventGroup",
                             &err, &reply, "a(isvu)", 2,
                             88, "clicked", "s", "", 0U,
                             99, "clicked", "s", "", 0U) < 0);
    CHECK(sd_bus_error_has_name(&err, SD_BUS_ERROR_INVALID_ARGS));
    sd_bus_error_free(&err);

    /* AboutToShowGroup with all unknown IDs returns D-Bus INVALID_ARGS error */
    CHECK(sd_bus_call_method(cli, dest, "/Menu", "com.canonical.dbusmenu", "AboutToShowGroup",
                             &err, &reply, "ai", 2, 88, 99) < 0);
    CHECK(sd_bus_error_has_name(&err, SD_BUS_ERROR_INVALID_ARGS));
    sd_bus_error_free(&err);

    /* EventGroup with 40 unknown IDs + 1 valid ID returns all 40 without truncation */
    CHECK(sd_bus_message_new_method_call(cli, &m, dest, "/Menu", "com.canonical.dbusmenu", "EventGroup") >= 0);
    CHECK(sd_bus_message_open_container(m, 'a', "(isvu)") >= 0);
    CHECK(sd_bus_message_append(m, "(isvu)", 1, "hovered", "s", "", 0U) >= 0);
    for (int32_t i = 0; i < 40; ++i) {
        CHECK(sd_bus_message_append(m, "(isvu)", 100 + i, "clicked", "s", "", 0U) >= 0);
    }
    CHECK(sd_bus_message_close_container(m) >= 0);
    CHECK(sd_bus_call(cli, m, 0, &err, &reply) >= 0);
    const void *ptr = NULL;
    size_t len = 0;
    CHECK(sd_bus_message_read_array(reply, 'i', &ptr, &len) >= 0);
    CHECK(len == 40U * sizeof(int32_t) && ((const int32_t *)ptr)[39] == 139);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);

    /* AboutToShowGroup with 40 unknown IDs + 1 valid ID returns all 40 without truncation */
    int32_t atsg_ids[41];
    atsg_ids[0] = 0;
    for (int i = 0; i < 40; ++i) atsg_ids[i + 1] = 200 + i;
    CHECK(sd_bus_message_new_method_call(cli, &m, dest, "/Menu", "com.canonical.dbusmenu", "AboutToShowGroup") >= 0);
    CHECK(sd_bus_message_append_array(m, 'i', atsg_ids, sizeof(atsg_ids)) >= 0);
    CHECK(sd_bus_call(cli, m, 0, &err, &reply) >= 0);
    const void *uptr = NULL, *eptr = NULL;
    size_t ulen = 0, elen = 0;
    CHECK(sd_bus_message_read_array(reply, 'i', &uptr, &ulen) >= 0);
    CHECK(sd_bus_message_read_array(reply, 'i', &eptr, &elen) >= 0);
    CHECK(ulen == 0 && elen == 40U * sizeof(int32_t) && ((const int32_t *)eptr)[39] == 239);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);

    /* GetGroupProperties with 20 IDs returns valid items past index 16 */
    int32_t ggp_ids[20];
    for (int i = 0; i < 18; ++i) ggp_ids[i] = 300 + i;
    ggp_ids[18] = 1;
    ggp_ids[19] = 2;
    CHECK(sd_bus_message_new_method_call(cli, &m, dest, "/Menu", "com.canonical.dbusmenu", "GetGroupProperties") >= 0);
    CHECK(sd_bus_message_append_array(m, 'i', ggp_ids, sizeof(ggp_ids)) >= 0);
    CHECK(sd_bus_message_append(m, "as", 1, "label") >= 0);
    CHECK(sd_bus_call(cli, m, 0, &err, &reply) >= 0);
    CHECK(sd_bus_message_enter_container(reply, 'a', "(ia{sv})") > 0);
    int seen = 0;
    while (sd_bus_message_enter_container(reply, 'r', "ia{sv}") > 0) {
        int32_t gid = 0;
        CHECK(sd_bus_message_read(reply, "i", &gid) > 0 && (gid == 1 || gid == 2));
        CHECK(sd_bus_message_skip(reply, "a{sv}") >= 0);
        CHECK(sd_bus_message_exit_container(reply) >= 0);
        seen++;
    }
    CHECK(seen == 2);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(m);
    sd_bus_error_free(&err);
}

static void verify_sni_and_menu(sd_bus *cli, const char *dest, test_app_t *app, signal_watch_t *sigw) {
    char *cat = call_get_str_prop(cli, dest, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "Category");
    char *id = call_get_str_prop(cli, dest, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "Id");
    char *title = call_get_str_prop(cli, dest, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "Title");
    char *status = call_get_str_prop(cli, dest, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "Status");
    char *icon = call_get_str_prop(cli, dest, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "IconName");
    CHECK(strcmp(cat, "ApplicationStatus") == 0 && strcmp(id, "tailremote") == 0);
    CHECK(strcmp(title, "TailRemote") == 0 && strcmp(status, "Active") == 0 && strcmp(icon, "") == 0);
    free(cat); free(id); free(title); free(status); free(icon);

    sd_bus_message *reply = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    CHECK(sd_bus_call_method(cli, dest, "/StatusNotifierItem", "org.freedesktop.DBus.Properties", "Get",
                             &err, &reply, "ss", "org.kde.StatusNotifierItem", "ItemIsMenu") >= 0);
    int is_menu = 1;
    CHECK(sd_bus_message_enter_container(reply, 'v', "b") > 0 && sd_bus_message_read(reply, "b", &is_menu) > 0 && is_menu == 0);
    sd_bus_message_unref(reply);

    CHECK(sd_bus_call_method(cli, dest, "/StatusNotifierItem", "org.freedesktop.DBus.Properties", "Get",
                             &err, &reply, "ss", "org.kde.StatusNotifierItem", "Menu") >= 0);
    const char *menu_path = NULL;
    CHECK(sd_bus_message_enter_container(reply, 'v', "o") > 0 && sd_bus_message_read(reply, "o", &menu_path) > 0);
    CHECK(strcmp(menu_path, "/Menu") == 0);
    sd_bus_message_unref(reply);

    CHECK(sd_bus_call_method(cli, dest, "/StatusNotifierItem", "org.freedesktop.DBus.Properties", "Get",
                             &err, &reply, "ss", "org.kde.StatusNotifierItem", "IconPixmap") >= 0);
    CHECK(sd_bus_message_enter_container(reply, 'v', "a(iiay)") > 0);
    CHECK(sd_bus_message_enter_container(reply, 'a', "(iiay)") > 0);
    int expected_sizes[3] = { 22, 32, 48 }, pix_count = 0;
    while (sd_bus_message_enter_container(reply, 'r', "iiay") > 0) {
        int32_t w = 0, h = 0;
        const void *bytes = NULL;
        size_t nbytes = 0;
        CHECK(sd_bus_message_read(reply, "ii", &w, &h) > 0);
        CHECK(sd_bus_message_read_array(reply, 'y', &bytes, &nbytes) >= 0);
        CHECK(pix_count < 3 && w == expected_sizes[pix_count] && h == expected_sizes[pix_count]);
        CHECK(nbytes == (size_t)w * (size_t)h * 4U);
        const uint8_t *px = (const uint8_t *)bytes;
        CHECK(px[((size_t)(h / 2) * (size_t)w + (size_t)(w / 2)) * 4U] == 255);
        CHECK(sd_bus_message_exit_container(reply) >= 0);
        pix_count++;
    }
    CHECK(pix_count == 3);
    sd_bus_message_unref(reply);

    CHECK(sd_bus_call_method(cli, dest, "/StatusNotifierItem", "org.kde.StatusNotifierItem",
                             "ProvideXdgActivationToken", &err, &reply, "s", "tok-sni-123") >= 0);
    sd_bus_message_unref(reply);
    char tok[64] = {0};
    CHECK(tr_panel_tray_take_activation_token(app->tray, tok, sizeof(tok)) && strcmp(tok, "tok-sni-123") == 0);
    CHECK(!tr_panel_tray_take_activation_token(app->tray, tok, sizeof(tok)));

    CHECK(sd_bus_call_method(cli, dest, "/StatusNotifierItem", "org.kde.StatusNotifierItem",
                             "SecondaryActivate", &err, &reply, "ii", 0, 0) >= 0);
    sd_bus_message_unref(reply);
    CHECK(sd_bus_call_method(cli, dest, "/StatusNotifierItem", "org.kde.StatusNotifierItem",
                             "ContextMenu", &err, &reply, "ii", 0, 0) >= 0);
    sd_bus_message_unref(reply);
    CHECK(sd_bus_call_method(cli, dest, "/StatusNotifierItem", "org.kde.StatusNotifierItem",
                             "Scroll", &err, &reply, "is", 1, "vertical") >= 0);
    sd_bus_message_unref(reply);
    CHECK(app->activate_count == 0);

    CHECK(sd_bus_call_method(cli, dest, "/StatusNotifierItem", "org.kde.StatusNotifierItem",
                             "Activate", &err, &reply, "ii", 10, 20) >= 0);
    sd_bus_message_unref(reply);
    CHECK(app->activate_count == 1 && !app->visible);
    while (sd_bus_process(cli, NULL) > 0) {}
    if (sigw->count < 1) {
        (void)sd_bus_wait(cli, 100000);
        while (sd_bus_process(cli, NULL) > 0) {}
    }
    CHECK(sigw->count >= 1 && strcmp(sigw->last_label, "Show") == 0);

    CHECK(sd_bus_call_method(cli, dest, "/Menu", "org.freedesktop.DBus.Properties", "Get",
                             &err, &reply, "ss", "com.canonical.dbusmenu", "Version") >= 0);
    uint32_t ver = 0;
    CHECK(sd_bus_message_enter_container(reply, 'v', "u") > 0 && sd_bus_message_read(reply, "u", &ver) > 0 && ver == 3U);
    sd_bus_message_unref(reply);
    char *mstatus = call_get_str_prop(cli, dest, "/Menu", "com.canonical.dbusmenu", "Status");
    char *mdir = call_get_str_prop(cli, dest, "/Menu", "com.canonical.dbusmenu", "TextDirection");
    CHECK(strcmp(mstatus, "normal") == 0 && strcmp(mdir, "ltr") == 0);
    free(mstatus); free(mdir);

    CHECK(sd_bus_call_method(cli, dest, "/Menu", "com.canonical.dbusmenu", "GetLayout",
                             &err, &reply, "iias", 0, -1, 0) >= 0);
    uint32_t rev = 0;
    int32_t root_id = -1;
    CHECK(sd_bus_message_read(reply, "u", &rev) > 0 && rev >= 1U);
    CHECK(sd_bus_message_enter_container(reply, 'r', "ia{sv}av") > 0 && sd_bus_message_read(reply, "i", &root_id) > 0 && root_id == 0);
    CHECK(sd_bus_message_skip(reply, "a{sv}") >= 0 && sd_bus_message_enter_container(reply, 'a', "v") > 0);
    int child_count = 0;
    while (sd_bus_message_enter_container(reply, 'v', "(ia{sv}av)") > 0) {
        int32_t cid = -1;
        CHECK(sd_bus_message_enter_container(reply, 'r', "ia{sv}av") > 0 && sd_bus_message_read(reply, "i", &cid) > 0 && cid == child_count + 1);
        CHECK(sd_bus_message_skip(reply, "a{sv}av") >= 0 && sd_bus_message_exit_container(reply) >= 0 && sd_bus_message_exit_container(reply) >= 0);
        child_count++;
    }
    CHECK(child_count == 2);
    sd_bus_message_unref(reply);

    CHECK(sd_bus_call_method(cli, dest, "/Menu", "com.canonical.dbusmenu", "AboutToShow",
                             &err, &reply, "i", 0) >= 0);
    int need = 1;
    CHECK(sd_bus_message_read(reply, "b", &need) > 0 && need == 0);
    sd_bus_message_unref(reply);

    CHECK(sd_bus_call_method(cli, dest, "/Menu", "com.canonical.dbusmenu", "Event",
                             &err, &reply, "isvu", 1, "hovered", "s", "", 0U) >= 0);
    sd_bus_message_unref(reply);
    CHECK(app->activate_count == 1);

    CHECK(sd_bus_call_method(cli, dest, "/Menu", "com.canonical.dbusmenu", "Event",
                             &err, &reply, "isvu", 1, "clicked", "s", "", 1U) >= 0);
    sd_bus_message_unref(reply);
    CHECK(app->activate_count == 2 && app->visible);

    CHECK(sd_bus_call_method(cli, dest, "/Menu", "com.canonical.dbusmenu", "EventGroup",
                             &err, &reply, "a(isvu)", 3,
                             1, "opened", "s", "", 0U,
                             1, "clicked", "s", "", 2U,
                             77, "clicked", "s", "", 3U) >= 0);
    const void *bad_ptr = NULL;
    size_t bad_len = 0;
    CHECK(sd_bus_message_read_array(reply, 'i', &bad_ptr, &bad_len) >= 0);
    CHECK(bad_len == sizeof(int32_t) && ((const int32_t *)bad_ptr)[0] == 77);
    CHECK(app->activate_count == 3 && !app->visible);
    sd_bus_message_unref(reply);

    verify_group_edge_cases(cli, dest);

    CHECK(sd_bus_call_method(cli, dest, "/Menu", "com.canonical.dbusmenu", "Event",
                             &err, &reply, "isvu", 2, "clicked", "s", "", 4U) >= 0);
    sd_bus_message_unref(reply);
    CHECK(app->quit_count == 1);
    sd_bus_error_free(&err);
}

static int failing_show_dispatch(sd_bus_message *m, void *userdata, sd_bus_error *err) {
    (void)userdata; (void)err;
    if (sd_bus_message_is_method_call(m, "com.tailremote.Panel", "Show")) {
        return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_FAILED, "Busy");
    }
    return 0;
}

static void test_slow_existing_instance_no_duplicate(void) {
    mock_watcher_t fake_owner;
    memset(&fake_owner, 0, sizeof(fake_owner));
    atomic_init(&fake_owner.stop, false);
    CHECK(sd_bus_open_user(&fake_owner.bus) >= 0);
    CHECK(sd_bus_add_filter(fake_owner.bus, NULL, failing_show_dispatch, &fake_owner) >= 0);
    CHECK(sd_bus_request_name(fake_owner.bus, "com.tailremote.Panel", 0) >= 0);
    CHECK(pthread_create(&fake_owner.thread, NULL, watcher_thread, &fake_owner) == 0);

    bool activated_existing = false;
    tr_panel_tray_t *t = tr_panel_tray_create(NULL, &activated_existing);
    CHECK(t == NULL && activated_existing);

    atomic_store(&fake_owner.stop, true);
    pthread_join(fake_owner.thread, NULL);
    sd_bus_flush_close_unref(fake_owner.bus);
}

static void test_kded_requires_named_host(void) {
    mock_watcher_t kded;
    watcher_start_ex(&kded, true, "org.kde.kded6");

    test_app_t app = { .visible = true };
    tr_panel_tray_config_t cfg = {
        .callbacks = { app_on_activate, app_on_show, app_on_quit, app_on_avail },
        .userdata = &app,
        .initially_visible = true,
    };
    bool existing = true;
    app.tray = tr_panel_tray_create(&cfg, &existing);
    CHECK(app.tray != NULL && !existing);

    /* KDED without StatusNotifierHost-* must NOT enable close-to-tray on startup */
    pump_tray(app.tray, NULL, 80);
    CHECK(atomic_load(&kded.reg_count) == 1);
    CHECK(!tr_panel_tray_is_active(app.tray));

    /* Long (>127-byte) Plasma tray host appears and drops cleanly without truncation */
    char long_host[220];
    snprintf(long_host, sizeof(long_host), "org.kde.StatusNotifierHost-%0180d", 100);
    sd_bus *host_bus = NULL;
    CHECK(sd_bus_open_user(&host_bus) >= 0);
    CHECK(sd_bus_request_name(host_bus, long_host, 0) >= 0);
    for (int i = 0; i < 40 && !tr_panel_tray_is_active(app.tray); ++i) pump_tray(app.tray, NULL, 10);
    CHECK(tr_panel_tray_is_active(app.tray));

    /* Plasma tray host drops -> tray becomes inactive */
    sd_bus_flush_close_unref(host_bus);
    for (int i = 0; i < 40 && tr_panel_tray_is_active(app.tray); ++i) pump_tray(app.tray, NULL, 10);
    CHECK(!tr_panel_tray_is_active(app.tray));

    /* KDED restarts while Plasma tray is still absent -> must remain inactive */
    watcher_stop(&kded);
    pump_tray(app.tray, NULL, 30);
    watcher_start_ex(&kded, true, "org.kde.kded6");
    pump_tray(app.tray, NULL, 80);
    CHECK(atomic_load(&kded.reg_count) == 1);
    CHECK(!tr_panel_tray_is_active(app.tray));

    tr_panel_tray_destroy(app.tray);
    watcher_stop(&kded);
}

int main(void) {
    CHECK(getenv("DBUS_SESSION_BUS_ADDRESS") != NULL);

    char empty_xdg[128];
    snprintf(empty_xdg, sizeof(empty_xdg), "/tmp/tr-tray-xdg-XXXXXX");
    CHECK(mkdtemp(empty_xdg) != NULL);
    CHECK(setenv("XDG_DATA_HOME", empty_xdg, 1) == 0 && setenv("XDG_DATA_DIRS", empty_xdg, 1) == 0);

    /* 1. Vanilla desktop with no watcher + startup activation token consumption */
    {
        CHECK(setenv("XDG_ACTIVATION_TOKEN", "tok-primary-001", 1) == 0);
        CHECK(setenv("DESKTOP_STARTUP_ID", "legacy-startup-001", 1) == 0);
        test_app_t app = { .visible = true };
        tr_panel_tray_config_t cfg = {
            .callbacks = { app_on_activate, app_on_show, app_on_quit, app_on_avail },
            .userdata = &app,
            .initially_visible = true,
        };
        bool existing = true;
        app.tray = tr_panel_tray_create(&cfg, &existing);
        CHECK(app.tray != NULL && !existing);
        CHECK(getenv("XDG_ACTIVATION_TOKEN") == NULL && getenv("DESKTOP_STARTUP_ID") == NULL);
        char startup_tok[64] = {0};
        CHECK(tr_panel_tray_take_activation_token(app.tray, startup_tok, sizeof(startup_tok)));
        CHECK(strcmp(startup_tok, "tok-primary-001") == 0);
        CHECK(!tr_panel_tray_take_activation_token(app.tray, startup_tok, sizeof(startup_tok)));
        pump_tray(app.tray, NULL, 40);
        CHECK(!tr_panel_tray_is_active(app.tray) && app.avail_changes == 0);
        tr_panel_tray_destroy(app.tray);
    }

    /* 2. Slow/failing existing instance never spawns a duplicate trayless panel */
    test_slow_existing_instance_no_duplicate();

    /* 3. KDED without StatusNotifierHost-* stays inactive on startup and watcher restart */
    test_kded_requires_named_host();

    /* 4. Full SNI + DBusMenu + Host-loss + Watcher-restart + Single-instance suite */
    mock_watcher_t watcher;
    watcher_start_ex(&watcher, true, NULL);
    sd_bus *host_bus = NULL;
    CHECK(sd_bus_open_user(&host_bus) >= 0);
    CHECK(sd_bus_request_name(host_bus, "org.kde.StatusNotifierHost-1", 0) >= 0);

    test_app_t app = { .visible = true };
    tr_panel_tray_config_t cfg = {
        .callbacks = { app_on_activate, app_on_show, app_on_quit, app_on_avail },
        .userdata = &app,
        .initially_visible = true,
    };
    bool existing = true;
    app.tray = tr_panel_tray_create(&cfg, &existing);
    CHECK(app.tray != NULL && !existing);
    for (int i = 0; i < 40 && !tr_panel_tray_is_active(app.tray); ++i) pump_tray(app.tray, NULL, 10);
    CHECK(tr_panel_tray_is_active(app.tray) && atomic_load(&watcher.reg_count) == 1);

    pthread_mutex_lock(&watcher.mu);
    char dest[128];
    snprintf(dest, sizeof(dest), "%s", watcher.last_sender);
    CHECK(strcmp(watcher.last_service, "/StatusNotifierItem") == 0);
    pthread_mutex_unlock(&watcher.mu);

    sd_bus *cli = NULL;
    CHECK(sd_bus_open_user(&cli) >= 0);
    signal_watch_t sigw = {0};
    CHECK(sd_bus_add_match(cli, NULL,
                           "type='signal',interface='com.canonical.dbusmenu',member='ItemsPropertiesUpdated'",
                           on_items_props_updated, &sigw) >= 0);

    pump_ctx_t pctx = { .tray = app.tray };
    atomic_init(&pctx.stop, false);
    pthread_t pthr;
    CHECK(pthread_create(&pthr, NULL, tray_pump_thread, &pctx) == 0);

    verify_sni_and_menu(cli, dest, &app, &sigw);

    CHECK(setenv("XDG_ACTIVATION_TOKEN", "tok-launch-456", 1) == 0);
    bool existing2 = false;
    tr_panel_tray_t *dup = tr_panel_tray_create(&cfg, &existing2);
    CHECK(dup == NULL && existing2);
    CHECK(app.show_count == 1 && strcmp(app.last_show_token, "tok-launch-456") == 0 && app.visible);
    char tok2[64] = {0};
    CHECK(tr_panel_tray_take_activation_token(app.tray, tok2, sizeof(tok2)) && strcmp(tok2, "tok-launch-456") == 0);

    atomic_store(&pctx.stop, true);
    pthread_join(pthr, NULL);
    sd_bus_flush_close_unref(cli);

    /* Host drops while watcher stays up -> auto-restores */
    app.visible = false;
    tr_panel_tray_set_visible(app.tray, false);
    sd_bus_flush_close_unref(host_bus);
    host_bus = NULL;
    for (int i = 0; i < 40 && tr_panel_tray_is_active(app.tray); ++i) pump_tray(app.tray, NULL, 10);
    CHECK(!tr_panel_tray_is_active(app.tray) && app.visible && app.auto_restores == 1);

    CHECK(sd_bus_open_user(&host_bus) >= 0);
    CHECK(sd_bus_request_name(host_bus, "org.kde.StatusNotifierHost-2", 0) >= 0);
    for (int i = 0; i < 40 && !tr_panel_tray_is_active(app.tray); ++i) pump_tray(app.tray, NULL, 10);
    CHECK(tr_panel_tray_is_active(app.tray));

    /* Watcher dies while hidden -> auto-restores, then watcher restarts -> re-registers */
    app.visible = false;
    tr_panel_tray_set_visible(app.tray, false);
    watcher_stop(&watcher);
    for (int i = 0; i < 40 && tr_panel_tray_is_active(app.tray); ++i) pump_tray(app.tray, NULL, 10);
    CHECK(!tr_panel_tray_is_active(app.tray) && app.visible && app.auto_restores == 2);

    watcher_start_ex(&watcher, true, NULL);
    for (int i = 0; i < 40 && !tr_panel_tray_is_active(app.tray); ++i) pump_tray(app.tray, NULL, 10);
    CHECK(tr_panel_tray_is_active(app.tray) && atomic_load(&watcher.reg_count) == 1);

    tr_panel_tray_destroy(app.tray);
    sd_bus_flush_close_unref(host_bus);
    watcher_stop(&watcher);

    /* 5. Installed hicolor icon resolves IconName="tailremote" */
    char p[256];
    snprintf(p, sizeof(p), "%s/icons", empty_xdg); CHECK(mkdir(p, 0700) == 0);
    snprintf(p, sizeof(p), "%s/icons/hicolor", empty_xdg); CHECK(mkdir(p, 0700) == 0);
    snprintf(p, sizeof(p), "%s/icons/hicolor/scalable", empty_xdg); CHECK(mkdir(p, 0700) == 0);
    snprintf(p, sizeof(p), "%s/icons/hicolor/scalable/apps", empty_xdg); CHECK(mkdir(p, 0700) == 0);
    snprintf(p, sizeof(p), "%s/icons/hicolor/scalable/apps/tailremote.svg", empty_xdg);
    FILE *f = fopen(p, "w"); CHECK(f != NULL); fputs("<svg/>", f); fclose(f);

    char resolved[64] = {0};
    tr_panel_tray_resolve_icon_name(resolved, sizeof(resolved));
    CHECK(strcmp(resolved, "tailremote") == 0);

    unlink(p);
    snprintf(p, sizeof(p), "%s/icons/hicolor/scalable/apps", empty_xdg); rmdir(p);
    snprintf(p, sizeof(p), "%s/icons/hicolor/scalable", empty_xdg); rmdir(p);
    snprintf(p, sizeof(p), "%s/icons/hicolor", empty_xdg); rmdir(p);
    snprintf(p, sizeof(p), "%s/icons", empty_xdg); rmdir(p);
    rmdir(empty_xdg);

    printf("test_panel_tray PASS\n");
    return 0;
}
