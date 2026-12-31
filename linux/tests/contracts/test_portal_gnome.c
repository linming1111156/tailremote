#include "capture/tr_portal_internal.h"

#ifdef TAILREMOTE_HAS_SDBUS
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
#define SESSION "/org/freedesktop/login1/session/c1"
#define SAVER "org.gnome.ScreenSaver"

enum scenario { IDLE, LOCKED, LOCK_DURING_QUERY, UNKNOWN, INACTIVE, TWICE, CANCELLED, START, X11, NO_MUTTER, NO_SAVER, DENIED, STALE, FRESH };
struct desktop {
    sd_bus *bus;
    atomic_bool stop;
    enum scenario scenario;
    int creates, wakes, closes, selects, starts;
    bool locked;
};

static int portal_response(sd_bus_message *m, struct desktop *d) {
    const char *member = sd_bus_message_get_member(m);
    bool create = !strcmp(member, "CreateSession");
    bool start = !strcmp(member, "Start");
    bool video_only = d->scenario == STALE || d->scenario == FRESH;
    if (create) {
        d->creates++;
        if (video_only && d->creates == 2) {
            CHECK(d->closes == 1);
            CHECK(access(getenv("TAILREMOTE_PORTAL_TOKEN_PATH"), F_OK) < 0 && errno == ENOENT);
        }
    } else CHECK(sd_bus_message_skip(m, start ? "os" : "o") > 0);
    const char *key, *token;
    CHECK(sd_bus_message_enter_container(m, 'a', "{sv}") > 0);
    CHECK(sd_bus_message_enter_container(m, 'e', "sv") > 0);
    CHECK(sd_bus_message_read(m, "sv", &key, "s", &token) > 0 && !strcmp(key, "handle_token"));
    if (video_only && !strcmp(member, "SelectDevices")) {
        d->selects++;
        const char *restore = NULL;
        uint32_t types = 0;
        CHECK(sd_bus_message_exit_container(m) > 0);
        while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
            CHECK(sd_bus_message_read(m, "s", &key) > 0);
            if (!strcmp(key, "restore_token")) CHECK(sd_bus_message_read(m, "v", "s", &restore) > 0);
            else if (!strcmp(key, "types")) CHECK(sd_bus_message_read(m, "v", "u", &types) > 0);
            else CHECK(sd_bus_message_skip(m, "v") > 0);
            CHECK(sd_bus_message_exit_container(m) > 0);
        }
        CHECK(types == 3);
        if (d->scenario == STALE && d->creates == 1) CHECK(restore && !strcmp(restore, "saved"));
        else CHECK(!restore);
    }
    char path[256];
    snprintf(path, sizeof(path), TR_PORTAL_PATH "/request/%s/%s", sd_bus_message_get_sender(m) + 1, token);
    for (char *p = path; *p; ++p) if (*p == '.') *p = '_';
    CHECK(sd_bus_reply_method_return(m, "o", path) >= 0);

    unsigned code = 0;
    if (create && d->scenario == CANCELLED) code = 1;
    else if (create && d->scenario == TWICE) code = 2;
    else if (!video_only && d->creates == 1 && (d->scenario == START ? start : create)) code = 2;
    int r;
    if (!code && create)
        r = sd_bus_emit_signal(d->bus, path, TR_PORTAL_IFACE_REQ, "Response", "ua{sv}",
                               0u, 1, "session_handle", "s", "/session/test");
    else if (video_only && start) {
        d->starts++;
        bool grant = d->scenario == STALE && d->starts == 2;
        r = sd_bus_emit_signal(d->bus, path, TR_PORTAL_IFACE_REQ, "Response", "ua{sv}",
                               0u, 3, "devices", "u", grant ? 3u : 0u,
                               "restore_token", "s", grant ? "new" : "video",
                               "streams", "a(ua{sv})", 1, grant ? 43u : 42u, 0);
    } else if (!code && start)
        r = sd_bus_emit_signal(d->bus, path, TR_PORTAL_IFACE_REQ, "Response", "ua{sv}",
                               0u, 1, "streams", "a(ua{sv})", 1, 42u, 0);
    else
        r = sd_bus_emit_signal(d->bus, path, TR_PORTAL_IFACE_REQ, "Response", "ua{sv}", code, 0);
    CHECK(r >= 0);
    return 1;
}

static int dispatch(sd_bus_message *m, void *data, sd_bus_error *error) {
    (void)error;
    struct desktop *d = data;
    if (!sd_bus_message_is_method_call(m, NULL, NULL)) return 0;
    if (d->scenario == NO_MUTTER) CHECK(!strcmp(sd_bus_message_get_destination(m), TR_PORTAL_DEST));
    if (sd_bus_message_is_method_call(m, TR_PORTAL_IFACE_RD, "ConnectToEIS"))
        return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_UNKNOWN_METHOD, "Unavailable");
    if (sd_bus_message_is_method_call(m, TR_PORTAL_IFACE_CLIP, NULL))
        return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_UNKNOWN_INTERFACE, "Unavailable");
    if (sd_bus_message_is_method_call(m, "org.freedesktop.DBus.Properties", "Get")) {
        const char *iface, *prop;
        CHECK(sd_bus_message_read(m, "ss", &iface, &prop) > 0);
        if (!strcmp(prop, "Display"))
            return sd_bus_reply_method_return(m, "v", "(so)", "c1", SESSION);
        if (!strcmp(prop, "Type"))
            return sd_bus_reply_method_return(m, "v", "s", d->scenario == X11 ? "x11" : "wayland");
        if (!strcmp(prop, "AvailableCursorModes"))
            return sd_bus_reply_method_return(m, "v", "u", 1u);
        CHECK(!strcmp(prop, "LockedHint") && !strcmp(sd_bus_message_get_path(m), SESSION));
        if (d->scenario == UNKNOWN)
            return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_ACCESS_DENIED, "Unavailable");
        return sd_bus_reply_method_return(m, "v", "b", d->locked);
    }
    if (sd_bus_message_is_method_call(m, SAVER, "GetActive")) {
        if (d->scenario == LOCK_DURING_QUERY) d->locked = true;
        return sd_bus_reply_method_return(m, "b", d->scenario != INACTIVE);
    }
    if (sd_bus_message_is_method_call(m, SAVER, "SetActive")) {
        int active;
        CHECK(sd_bus_message_read(m, "b", &active) > 0 && !active && !d->locked);
        d->wakes++;
        if (d->scenario == DENIED)
            return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_ACCESS_DENIED, "Denied");
        return sd_bus_reply_method_return(m, "");
    }
    if (sd_bus_message_is_method_call(m, TR_PORTAL_IFACE_SC, "OpenPipeWireRemote")) {
        int fd = eventfd(0, EFD_CLOEXEC);
        CHECK(fd >= 0);
        int r = sd_bus_reply_method_return(m, "h", fd);
        close(fd);
        return r;
    }
    if (sd_bus_message_is_method_call(m, TR_PORTAL_IFACE_SESS, "Close")) {
        CHECK(!strcmp(sd_bus_message_get_path(m), "/session/test"));
        d->closes++;
    }
    if (!strcmp(sd_bus_message_get_member(m), "Close")) return sd_bus_reply_method_return(m, "");
    return portal_response(m, d);
}

static void *serve(void *data) {
    struct desktop *d = data;
    while (!atomic_load(&d->stop)) {
        int r = sd_bus_process(d->bus, NULL);
        CHECK(r >= 0);
        if (!r) CHECK(sd_bus_wait(d->bus, 20000) >= 0);
    }
    return NULL;
}

static void run(enum scenario scenario, int creates, int wakes, bool success) {
    struct desktop d = {.scenario = scenario, .locked = scenario == LOCKED};
    CHECK(sd_bus_open_user(&d.bus) >= 0);
    CHECK(sd_bus_request_name(d.bus, TR_PORTAL_DEST, 0) > 0);
    CHECK(sd_bus_request_name(d.bus, "org.freedesktop.login1", 0) > 0);
    if (scenario != NO_MUTTER) CHECK(sd_bus_request_name(d.bus, "org.gnome.Mutter.RemoteDesktop", 0) > 0);
    if (scenario != NO_SAVER) CHECK(sd_bus_request_name(d.bus, SAVER, 0) > 0);
    CHECK(sd_bus_add_filter(d.bus, NULL, dispatch, &d) >= 0);
    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, serve, &d) == 0);
    tr_portal_startup_t startup = {0};
    tr_portal_session_t *ps = tr_portal_session_open(false, &startup);
    CHECK((ps != NULL) == success);
    if (ps) {
        CHECK(tr_portal_session_is_open(ps) && !startup.error[0]);
        CHECK(tr_portal_session_stream_node_id(ps) == (scenario == STALE ? 43u : 42u));
        tr_portal_session_unref(ps);
    }
    atomic_store(&d.stop, true);
    CHECK(pthread_join(thread, NULL) == 0);
    sd_bus_flush_close_unref(d.bus);
    if (scenario == STALE || scenario == FRESH) CHECK(d.selects == creates && d.starts == creates);
    CHECK(d.creates == creates && d.wakes == wakes);
}

void test_portal_gnome(void) {
    CHECK(unsetenv("XDG_CURRENT_DESKTOP") == 0);
    CHECK(getenv("DBUS_SESSION_BUS_ADDRESS"));
    CHECK(setenv("DBUS_SYSTEM_BUS_ADDRESS", getenv("DBUS_SESSION_BUS_ADDRESS"), 1) == 0);
    CHECK(setenv("TAILREMOTE_PORTAL_TOKEN_PATH", "/dev/null/token", 1) == 0);
    run(IDLE, 2, 1, true);
    run(LOCKED, 1, 0, false);
    run(LOCK_DURING_QUERY, 1, 0, false);
    run(UNKNOWN, 1, 0, false);
    run(INACTIVE, 1, 0, false);
    run(TWICE, 2, 1, false);
    run(CANCELLED, 1, 0, false);
    run(X11, 1, 0, false);
    run(NO_MUTTER, 1, 0, false);
    run(NO_SAVER, 1, 0, false);
    run(DENIED, 1, 1, false);
    char file[] = "/tmp/tr-gnome-token-XXXXXX";
    int fd = mkstemp(file);
    CHECK(fd >= 0 && write(fd, "saved", 5) == 5);
    close(fd);
    CHECK(setenv("TAILREMOTE_PORTAL_TOKEN_PATH", file, 1) == 0);
    run(START, 2, 1, true);
    char token[32];
    CHECK(tr_portal_token_load(token, sizeof(token)) && !strcmp(token, "saved"));
    run(STALE, 2, 0, true);
    CHECK(tr_portal_token_load(token, sizeof(token)) && !strcmp(token, "new"));
    CHECK(unlink(file) == 0);
    run(FRESH, 1, 0, true);
    CHECK(access(file, F_OK) < 0 && errno == ENOENT);
}
#endif
