#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "capture/tr_portal_internal.h"
#include "tr_input.h"
#include "transfer/tr_transfer.h"

#ifdef TAILREMOTE_HAS_SDBUS
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#define CHECK(x) do { \
    if (!(x)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
        exit(1); \
    } \
} while (0)

struct clip_portal_mock {
    sd_bus *bus;
    atomic_bool stop;
    pthread_mutex_t bus_mu;
    pthread_mutex_t mu;
    bool grant_clipboard;
    bool request_called;
    bool cancel_start;
    bool emit_pw_on_start;
    bool emit_pw_during_read;
    bool emit_external_before_set_reply;
    int create_calls;
    int read_delay_ms;
    int write_delay_ms;
    char session_handle[128];
    char start_restore_token[128];
    char seen_select_token[128];
    char host_mime[128];
    char host_payload[256];

    int set_selection_calls;
    char set_mimes[8][64];
    size_t set_mime_count;

    int xfer_read_fd;
    uint32_t xfer_write_serials[128];
    size_t xfer_write_len;
    uint32_t xfer_done_serials[128];
    int xfer_done_results[128];
    size_t xfer_done_len;
    atomic_int xfer_done_count;
};

static void send_owner_signal_locked(struct clip_portal_mock *d, bool gnome46_tuple,
                                     bool session_is_owner, const char *const *mimes, size_t count) {
    sd_bus_message *sig = NULL;
    CHECK(sd_bus_message_new_signal(d->bus, &sig, TR_PORTAL_PATH, TR_PORTAL_IFACE_CLIP,
                                    "SelectionOwnerChanged") >= 0);
    CHECK(sd_bus_message_append(sig, "o", d->session_handle) >= 0);
    CHECK(sd_bus_message_open_container(sig, 'a', "{sv}") >= 0);
    CHECK(sd_bus_message_append(sig, "{sv}", "session_is_owner", "b", session_is_owner ? 1 : 0) >= 0);
    if (count > 0) {
        CHECK(sd_bus_message_open_container(sig, 'e', "sv") >= 0);
        CHECK(sd_bus_message_append(sig, "s", "mime_types") >= 0);
        if (gnome46_tuple) {
            CHECK(sd_bus_message_open_container(sig, 'v', "(as)") >= 0);
            CHECK(sd_bus_message_open_container(sig, 'r', "as") >= 0);
        } else {
            CHECK(sd_bus_message_open_container(sig, 'v', "as") >= 0);
        }
        CHECK(sd_bus_message_open_container(sig, 'a', "s") >= 0);
        for (size_t i = 0; i < count; ++i) {
            CHECK(sd_bus_message_append(sig, "s", mimes[i]) >= 0);
        }
        CHECK(sd_bus_message_close_container(sig) >= 0);
        if (gnome46_tuple) CHECK(sd_bus_message_close_container(sig) >= 0);
        CHECK(sd_bus_message_close_container(sig) >= 0);
        CHECK(sd_bus_message_close_container(sig) >= 0);
    }
    CHECK(sd_bus_message_close_container(sig) >= 0);
    CHECK(sd_bus_send(d->bus, sig, NULL) >= 0);
    CHECK(sd_bus_flush(d->bus) >= 0);
    sd_bus_message_unref(sig);
}

static int mock_portal_response(sd_bus_message *m, struct clip_portal_mock *d) {
    const char *member = sd_bus_message_get_member(m);
    bool create = strcmp(member, "CreateSession") == 0;
    bool select_dev = strcmp(member, "SelectDevices") == 0;
    bool start = strcmp(member, "Start") == 0;
    if (!create) CHECK(sd_bus_message_skip(m, start ? "os" : "o") > 0);
    char tok_buf[128] = {0};
    char sel_tok[128] = {0};
    CHECK(sd_bus_message_enter_container(m, 'a', "{sv}") > 0);
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
        const char *key = NULL;
        CHECK(sd_bus_message_read(m, "s", &key) > 0);
        if (strcmp(key, "handle_token") == 0) {
            const char *val = NULL;
            CHECK(sd_bus_message_read(m, "v", "s", &val) > 0 && val);
            snprintf(tok_buf, sizeof(tok_buf), "%s", val);
        } else if (select_dev && strcmp(key, "restore_token") == 0) {
            const char *val = NULL;
            CHECK(sd_bus_message_read(m, "v", "s", &val) > 0 && val);
            snprintf(sel_tok, sizeof(sel_tok), "%s", val);
        } else {
            CHECK(sd_bus_message_skip(m, "v") >= 0);
        }
        sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
    CHECK(tok_buf[0] != '\0');
    if (select_dev) {
        pthread_mutex_lock(&d->mu);
        snprintf(d->seen_select_token, sizeof(d->seen_select_token), "%s", sel_tok);
        pthread_mutex_unlock(&d->mu);
    }

    char path[256];
    snprintf(path, sizeof(path), TR_PORTAL_PATH "/request/%s/%s",
             sd_bus_message_get_sender(m) + 1, tok_buf);
    for (char *p = path; *p; ++p) if (*p == '.') *p = '_';
    CHECK(sd_bus_reply_method_return(m, "o", path) >= 0);

    int r = 0;
    if (create) {
        pthread_mutex_lock(&d->mu);
        d->create_calls++;
        pthread_mutex_unlock(&d->mu);
        r = sd_bus_emit_signal(d->bus, path, TR_PORTAL_IFACE_REQ, "Response", "ua{sv}",
                               0u, 1, "session_handle", "s", d->session_handle);
    } else if (start) {
        pthread_mutex_lock(&d->mu);
        bool grant = d->grant_clipboard;
        bool cancel = d->cancel_start;
        bool emit_pw = d->emit_pw_on_start;
        char rtok[128];
        snprintf(rtok, sizeof(rtok), "%s", d->start_restore_token);
        pthread_mutex_unlock(&d->mu);
        if (cancel) {
            r = sd_bus_emit_signal(d->bus, path, TR_PORTAL_IFACE_REQ, "Response", "ua{sv}", 1u, 0);
            CHECK(r >= 0);
            return 1;
        }
        if (rtok[0]) {
            r = sd_bus_emit_signal(d->bus, path, TR_PORTAL_IFACE_REQ, "Response", "ua{sv}",
                                   0u, 3,
                                   "clipboard_enabled", "b", grant ? 1 : 0,
                                   "restore_token", "s", rtok,
                                   "streams", "a(ua{sv})", 1, 77u, 0);
        } else {
            r = sd_bus_emit_signal(d->bus, path, TR_PORTAL_IFACE_REQ, "Response", "ua{sv}",
                                   0u, 2,
                                   "clipboard_enabled", "b", grant ? 1 : 0,
                                   "streams", "a(ua{sv})", 1, 77u, 0);
        }
        CHECK(r >= 0);
        if (emit_pw) {
            const char *pw_mimes[] = { "text/plain;charset=utf-8", "x-kde-passwordManagerHint" };
            send_owner_signal_locked(d, false, false, pw_mimes, 2);
        }
        return 1;
    } else {
        r = sd_bus_emit_signal(d->bus, path, TR_PORTAL_IFACE_REQ, "Response", "ua{sv}", 0u, 0);
    }
    CHECK(r >= 0);
    return 1;
}

static int mock_dispatch(sd_bus_message *m, void *data, sd_bus_error *err) {
    (void)err;
    struct clip_portal_mock *d = (struct clip_portal_mock *)data;
    if (!sd_bus_message_is_method_call(m, NULL, NULL)) return 0;

    if (sd_bus_message_is_method_call(m, TR_PORTAL_IFACE_RD, "ConnectToEIS")) {
        return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_UNKNOWN_METHOD, "Unavailable");
    }
    if (sd_bus_message_is_method_call(m, "org.freedesktop.DBus.Properties", "Get")) {
        const char *iface = NULL, *prop = NULL;
        CHECK(sd_bus_message_read(m, "ss", &iface, &prop) > 0);
        if (strcmp(prop, "AvailableCursorModes") == 0) {
            return sd_bus_reply_method_return(m, "v", "u", 1u);
        }
        return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_UNKNOWN_PROPERTY, "Unknown");
    }
    if (sd_bus_message_is_method_call(m, TR_PORTAL_IFACE_SC, "OpenPipeWireRemote")) {
        int fd = eventfd(0, EFD_CLOEXEC);
        CHECK(fd >= 0);
        int r = sd_bus_reply_method_return(m, "h", fd);
        close(fd);
        return r;
    }
    if (sd_bus_message_is_method_call(m, TR_PORTAL_IFACE_CLIP, "RequestClipboard")) {
        const char *handle = NULL;
        CHECK(sd_bus_message_read(m, "o", &handle) > 0);
        CHECK(strcmp(handle, d->session_handle) == 0);
        pthread_mutex_lock(&d->mu);
        d->request_called = true;
        pthread_mutex_unlock(&d->mu);
        return sd_bus_reply_method_return(m, "");
    }
    if (sd_bus_message_is_method_call(m, TR_PORTAL_IFACE_CLIP, "SelectionRead")) {
        const char *handle = NULL, *mime = NULL;
        CHECK(sd_bus_message_read(m, "os", &handle, &mime) > 0);
        CHECK(strcmp(handle, d->session_handle) == 0);
        pthread_mutex_lock(&d->mu);
        bool match = d->host_mime[0] && strcmp(mime, d->host_mime) == 0;
        int delay = d->read_delay_ms;
        bool emit_pw = d->emit_pw_during_read;
        d->emit_pw_during_read = false;
        char payload[256];
        snprintf(payload, sizeof(payload), "%s", d->host_payload);
        pthread_mutex_unlock(&d->mu);
        if (delay > 0) usleep((useconds_t)delay * 1000u);
        if (!match) {
            return sd_bus_reply_method_errorf(m, SD_BUS_ERROR_FAILED, "Unsupported MIME");
        }
        if (emit_pw) {
            const char *pw_race[] = { "text/plain;charset=utf-8", "x-kde-passwordManagerHint" };
            send_owner_signal_locked(d, false, false, pw_race, 2);
        }
        int pfd[2];
        CHECK(pipe2(pfd, O_CLOEXEC) == 0);
        size_t n = strlen(payload);
        CHECK(write(pfd[1], payload, n) == (ssize_t)n);
        close(pfd[1]);
        int r = sd_bus_reply_method_return(m, "h", pfd[0]);
        close(pfd[0]);
        return r;
    }
    if (sd_bus_message_is_method_call(m, TR_PORTAL_IFACE_CLIP, "SetSelection")) {
        const char *handle = NULL;
        CHECK(sd_bus_message_read(m, "o", &handle) > 0);
        CHECK(strcmp(handle, d->session_handle) == 0);
        pthread_mutex_lock(&d->mu);
        d->set_selection_calls++;
        d->set_mime_count = 0;
        bool emit_ext = d->emit_external_before_set_reply;
        d->emit_external_before_set_reply = false;
        CHECK(sd_bus_message_enter_container(m, 'a', "{sv}") > 0);
        while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
            const char *key = NULL;
            CHECK(sd_bus_message_read(m, "s", &key) > 0);
            if (strcmp(key, "mime_types") == 0) {
                CHECK(sd_bus_message_enter_container(m, 'v', "as") > 0);
                CHECK(sd_bus_message_enter_container(m, 'a', "s") > 0);
                const char *mt = NULL;
                while (sd_bus_message_read(m, "s", &mt) > 0) {
                    if (d->set_mime_count < 8) {
                        snprintf(d->set_mimes[d->set_mime_count++], 64, "%s", mt);
                    }
                }
                sd_bus_message_exit_container(m);
                sd_bus_message_exit_container(m);
            } else {
                sd_bus_message_skip(m, "v");
            }
            sd_bus_message_exit_container(m);
        }
        sd_bus_message_exit_container(m);
        pthread_mutex_unlock(&d->mu);
        if (emit_ext) {
            const char *ext_mimes[] = { "text/plain;charset=utf-8" };
            send_owner_signal_locked(d, false, false, ext_mimes, 1);
        }
        return sd_bus_reply_method_return(m, "");
    }
    if (sd_bus_message_is_method_call(m, TR_PORTAL_IFACE_CLIP, "SelectionWrite")) {
        const char *handle = NULL;
        uint32_t serial = 0;
        CHECK(sd_bus_message_read(m, "ou", &handle, &serial) > 0);
        CHECK(strcmp(handle, d->session_handle) == 0);
        pthread_mutex_lock(&d->mu);
        int delay = d->write_delay_ms;
        if (d->xfer_write_len < 128) d->xfer_write_serials[d->xfer_write_len++] = serial;
        pthread_mutex_unlock(&d->mu);
        if (delay > 0) usleep((useconds_t)delay * 1000u);
        int pfd[2];
        CHECK(pipe2(pfd, O_CLOEXEC | O_NONBLOCK) == 0);
        pthread_mutex_lock(&d->mu);
        if (d->xfer_read_fd >= 0) close(d->xfer_read_fd);
        d->xfer_read_fd = pfd[0];
        pthread_mutex_unlock(&d->mu);
        int r = sd_bus_reply_method_return(m, "h", pfd[1]);
        close(pfd[1]);
        return r;
    }
    if (sd_bus_message_is_method_call(m, TR_PORTAL_IFACE_CLIP, "SelectionWriteDone")) {
        const char *handle = NULL;
        uint32_t serial = 0;
        int success = 0;
        CHECK(sd_bus_message_read(m, "oub", &handle, &serial, &success) > 0);
        CHECK(strcmp(handle, d->session_handle) == 0);
        pthread_mutex_lock(&d->mu);
        if (d->xfer_done_len < 128) {
            d->xfer_done_serials[d->xfer_done_len] = serial;
            d->xfer_done_results[d->xfer_done_len] = success;
            d->xfer_done_len++;
        }
        pthread_mutex_unlock(&d->mu);
        atomic_fetch_add(&d->xfer_done_count, 1);
        return 1;
    }
    if (strcmp(sd_bus_message_get_member(m), "Close") == 0) {
        return sd_bus_reply_method_return(m, "");
    }
    return mock_portal_response(m, d);
}

static void *mock_serve(void *arg) {
    struct clip_portal_mock *d = (struct clip_portal_mock *)arg;
    while (!atomic_load(&d->stop)) {
        pthread_mutex_lock(&d->bus_mu);
        int r = sd_bus_process(d->bus, NULL);
        int fd = (r == 0) ? sd_bus_get_fd(d->bus) : -1;
        pthread_mutex_unlock(&d->bus_mu);
        CHECK(r >= 0);
        if (r == 0 && fd >= 0) {
            struct pollfd pfd = { .fd = fd, .events = POLLIN };
            (void)poll(&pfd, 1, 10);
        }
    }
    return NULL;
}

static void emit_owner_changed(struct clip_portal_mock *d, bool gnome46_tuple,
                               bool session_is_owner, const char *const *mimes, size_t count) {
    pthread_mutex_lock(&d->bus_mu);
    send_owner_signal_locked(d, gnome46_tuple, session_is_owner, mimes, count);
    pthread_mutex_unlock(&d->bus_mu);
}

static void emit_selection_transfer(struct clip_portal_mock *d, const char *mime, uint32_t serial) {
    pthread_mutex_lock(&d->bus_mu);
    CHECK(sd_bus_emit_signal(d->bus, TR_PORTAL_PATH, TR_PORTAL_IFACE_CLIP, "SelectionTransfer",
                             "osu", d->session_handle, mime, serial) >= 0);
    CHECK(sd_bus_flush(d->bus) >= 0);
    pthread_mutex_unlock(&d->bus_mu);
}

static void on_clip_changed(void *ctx) {
    atomic_fetch_add((atomic_int *)ctx, 1);
}

static void *bg_read_thread(void *arg) {
    atomic_bool *done = (atomic_bool *)arg;
    char mime[128] = {0};
    uint8_t *data = NULL;
    size_t len = 0;
    CHECK(tr_clipboard_read_ex(mime, sizeof(mime), &data, &len, NULL) == 0);
    CHECK(len == 11 && strcmp((const char *)data, "delayed-txt") == 0);
    free(data);
    atomic_store(done, true);
    return NULL;
}

static void *signal_fd_soon_thread(void *arg) {
    int fd = *(int *)arg;
    usleep(30000);
    tr_portal_clipboard_signal_stop_fd(fd);
    return NULL;
}

static void test_fd_boundaries(void) {
    int pfd[2];
    uint8_t *data = NULL;
    size_t len = 0;

    CHECK(pipe2(pfd, O_CLOEXEC) == 0);
    CHECK(write(pfd[1], "exact16bytesdata", 16) == 16);
    close(pfd[1]);
    CHECK(tr_portal_clipboard_read_fd(pfd[0], 16, 500, -1, &data, &len) == 0);
    CHECK(len == 16 && memcmp(data, "exact16bytesdata", 16) == 0 && data[16] == '\0');
    free(data);

    CHECK(pipe2(pfd, O_CLOEXEC) == 0);
    CHECK(write(pfd[1], "exceeds16bytes!!X", 17) == 17);
    close(pfd[1]);
    CHECK(tr_portal_clipboard_read_fd(pfd[0], 16, 500, -1, &data, &len) == -1);
    CHECK(data == NULL && len == 0);

    CHECK(pipe2(pfd, O_CLOEXEC) == 0);
    CHECK(tr_portal_clipboard_read_fd(pfd[0], 64, 40, -1, &data, &len) == -1);
    CHECK(data == NULL && len == 0);
    close(pfd[1]);

    CHECK(pipe2(pfd, O_CLOEXEC) == 0);
    close(pfd[0]);
    CHECK(!tr_portal_clipboard_write_fd(pfd[1], (const uint8_t *)"broken-pipe", 11, 200, -1));

    CHECK(pipe2(pfd, O_CLOEXEC) == 0);
    CHECK(tr_portal_clipboard_write_fd(pfd[1], (const uint8_t *)"hello-fd", 8, 500, -1));
    char buf[16] = {0};
    CHECK(read(pfd[0], buf, sizeof(buf)) == 8 && strcmp(buf, "hello-fd") == 0);
    close(pfd[0]);

    int stop_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    CHECK(stop_fd >= 0 && pipe2(pfd, O_CLOEXEC) == 0);
    pthread_t st;
    int64_t t0 = tr_portal_clipboard_mono_ms();
    CHECK(pthread_create(&st, NULL, signal_fd_soon_thread, &stop_fd) == 0);
    CHECK(tr_portal_clipboard_read_fd(pfd[0], 64, 1500, stop_fd, &data, &len) == -1);
    CHECK(tr_portal_clipboard_mono_ms() - t0 < 500);
    CHECK(pthread_join(st, NULL) == 0);
    close(pfd[1]);
    close(stop_fd);
}

struct export_events {
    atomic_int probes;
    atomic_int frames;
};

static bool receive_clipboard(void *ctx, const uint8_t *frame, size_t len, uint64_t revision) {
    struct export_events *events = ctx;
    if (!frame) {
        atomic_fetch_add(&events->probes, 1);
        return true;
    }
    int n = atomic_load(&events->frames);
    const uint8_t empty[] = {0x12, 0, 0, 0, 0, 0};
    const uint8_t text[] = {0x12, 0, 2, 0, 0, 0, 'o', 'k'};
    if (!n) CHECK(len == sizeof(empty) && !memcmp(frame, empty, len));
    else CHECK(len == sizeof(text) && !memcmp(frame, text, len));
    CHECK(revision == (uint64_t)n + 1);
    atomic_fetch_add(&events->frames, 1);
    return true;
}

static void wait_for_count(atomic_int *count, int expected) {
    for (int i = 0; i < 100 && atomic_load(count) < expected; i++) usleep(10000);
    CHECK(atomic_load(count) == expected);
}

static void check_clipboard_export(struct clip_portal_mock *d, atomic_int *changes) {
    int before = atomic_load(changes);
    emit_owner_changed(d, false, false, NULL, 0);
    for (int i = 0; i < 100 && atomic_load(changes) == before; i++) usleep(10000);
    CHECK(atomic_load(changes) > before);
    pthread_mutex_lock(&d->mu);
    strcpy(d->host_mime, "text/plain;charset=utf-8");
    strcpy(d->host_payload, "ok");
    pthread_mutex_unlock(&d->mu);

    tr_transfer_t *transfer = tr_transfer_create();
    CHECK(transfer);
    struct export_events events = {0};
    tr_transfer_monitor_clipboard(transfer, receive_clipboard, &events);
    wait_for_count(&events.frames, 1);

    const char *types[] = {"text/plain;charset=utf-8"};
    emit_owner_changed(d, false, false, types, 1);
    wait_for_count(&events.frames, 2);
    emit_owner_changed(d, false, false, types, 1);
    wait_for_count(&events.frames, 3);

    tr_transfer_clipboard_begin(transfer);
    CHECK(tr_transfer_clipboard_set_text(transfer, "ok", 2) == 0);
    tr_transfer_clipboard_suppress(transfer);
    emit_owner_changed(d, false, true, types, 1);
    int probes = atomic_load(&events.probes);
    tr_clipboard_notify_changed();
    wait_for_count(&events.probes, probes + 1);
    CHECK(atomic_load(&events.frames) == 3);

    emit_owner_changed(d, false, false, types, 1);
    wait_for_count(&events.frames, 4);
    tr_transfer_destroy(transfer);
}

void test_portal_clipboard(void) {
    test_fd_boundaries();

    CHECK(getenv("DBUS_SESSION_BUS_ADDRESS"));
    char tok_file[] = "/tmp/tr-clip-tok-XXXXXX";
    int tfd = mkstemp(tok_file);
    CHECK(tfd >= 0 && write(tfd, "legacy-tok", 10) == 10);
    close(tfd);
    CHECK(setenv("TAILREMOTE_PORTAL_TOKEN_PATH", tok_file, 1) == 0);

    struct clip_portal_mock d;
    memset(&d, 0, sizeof(d));
    pthread_mutex_init(&d.bus_mu, NULL);
    pthread_mutex_init(&d.mu, NULL);
    d.grant_clipboard = true;
    d.emit_pw_on_start = true;
    d.xfer_read_fd = -1;
    snprintf(d.session_handle, sizeof(d.session_handle), "/session/clip1");
    snprintf(d.start_restore_token, sizeof(d.start_restore_token), "new-tok-1");
    snprintf(d.host_mime, sizeof(d.host_mime), "text/plain;charset=utf-8");
    snprintf(d.host_payload, sizeof(d.host_payload), "secret-pw");
    CHECK(sd_bus_open_user(&d.bus) >= 0);
    CHECK(sd_bus_request_name(d.bus, TR_PORTAL_DEST, 0) > 0);
    CHECK(sd_bus_add_filter(d.bus, NULL, mock_dispatch, &d) >= 0);
    pthread_t srv;
    CHECK(pthread_create(&srv, NULL, mock_serve, &d) == 0);

    atomic_int changes = 0;
    tr_clipboard_set_change_cb(on_clip_changed, &changes);

    tr_portal_startup_t startup = {0};
    pthread_mutex_lock(&d.mu);
    d.cancel_start = true;
    pthread_mutex_unlock(&d.mu);
    CHECK(tr_portal_session_open(false, &startup) == NULL);
    pthread_mutex_lock(&d.mu);
    CHECK(d.create_calls == 1);
    d.cancel_start = false;
    pthread_mutex_unlock(&d.mu);
    char loaded_tok[64] = {0};
    bool has_clip_meta = false;
    CHECK(tr_portal_token_load_at_ex(tok_file, loaded_tok, sizeof(loaded_tok), &has_clip_meta));
    CHECK(strcmp(loaded_tok, "legacy-tok") == 0 && !has_clip_meta);

    tr_portal_session_t *ps = tr_portal_session_open(false, &startup);
    CHECK(ps != NULL && d.request_called && tr_clipboard_has_event_backend());
    CHECK(d.seen_select_token[0] == '\0');

    CHECK(tr_portal_token_load_at_ex(tok_file, loaded_tok, sizeof(loaded_tok), &has_clip_meta));
    CHECK(strcmp(loaded_tok, "new-tok-1") == 0 && has_clip_meta);

    char mime[128] = {0};
    uint8_t *data = NULL;
    size_t len = 0;
    tr_clipboard_info_t info;
    CHECK(tr_clipboard_read_ex(mime, sizeof(mime), &data, &len, &info) == -1);
    CHECK(!info.empty && data == NULL);

    int before = atomic_load(&changes);
    pthread_mutex_lock(&d.mu);
    snprintf(d.host_mime, sizeof(d.host_mime), "text/plain;charset=utf-8");
    snprintf(d.host_payload, sizeof(d.host_payload), "gnome46-copied-text");
    pthread_mutex_unlock(&d.mu);
    const char *g46_mimes[] = { "text/plain;charset=utf-8", "UTF8_STRING" };
    emit_owner_changed(&d, true, false, g46_mimes, 2);
    for (int i = 0; i < 100 && atomic_load(&changes) == before; ++i) usleep(10000);
    CHECK(atomic_load(&changes) > before);

    snprintf(mime, sizeof(mime), "text/uri-list");
    CHECK(tr_clipboard_read_ex(mime, sizeof(mime), &data, &len, &info) == 0);
    CHECK(!info.empty && strcmp(mime, "text/plain;charset=utf-8") == 0);
    CHECK(len == 19 && strcmp((const char *)data, "gnome46-copied-text") == 0);
    free(data);

    pthread_mutex_lock(&d.mu);
    snprintf(d.host_payload, sizeof(d.host_payload), "delayed-txt");
    d.read_delay_ms = 120;
    pthread_mutex_unlock(&d.mu);
    atomic_bool read_done = false;
    pthread_t rt;
    CHECK(pthread_create(&rt, NULL, bg_read_thread, &read_done) == 0);
    usleep(30000);
    CHECK(!atomic_load(&read_done));
    CHECK(pthread_mutex_trylock(&ps->mu) == 0);
    pthread_mutex_unlock(&ps->mu);
    CHECK(pthread_join(rt, NULL) == 0);

    before = atomic_load(&changes);
    pthread_mutex_lock(&d.mu);
    snprintf(d.host_payload, sizeof(d.host_payload), "raced-secret");
    d.read_delay_ms = 0;
    d.emit_pw_during_read = true;
    pthread_mutex_unlock(&d.mu);
    mime[0] = '\0';
    CHECK(tr_clipboard_read_ex(mime, sizeof(mime), &data, &len, &info) == -1);
    CHECK(!info.empty && data == NULL && len == 0);
    for (int i = 0; i < 100 && atomic_load(&changes) == before; ++i) usleep(10000);

    before = atomic_load(&changes);
    pthread_mutex_lock(&d.mu);
    snprintf(d.host_mime, sizeof(d.host_mime), "image/png");
    snprintf(d.host_payload, sizeof(d.host_payload), "\x89PNG-fake");
    pthread_mutex_unlock(&d.mu);
    const char *png_mimes[] = { "image/png" };
    emit_owner_changed(&d, false, false, png_mimes, 1);
    for (int i = 0; i < 100 && atomic_load(&changes) == before; ++i) usleep(10000);
    mime[0] = '\0';
    CHECK(tr_clipboard_read_ex(mime, sizeof(mime), &data, &len, &info) == 0);
    CHECK(strcmp(mime, "image/png") == 0 && len == 9 && memcmp(data, "\x89PNG-fake", 9) == 0);
    free(data);

    before = atomic_load(&changes);
    emit_owner_changed(&d, false, false, NULL, 0);
    for (int i = 0; i < 100 && atomic_load(&changes) == before; ++i) usleep(10000);
    mime[0] = '\0';
    CHECK(tr_clipboard_read_ex(mime, sizeof(mime), &data, &len, &info) == -1);
    CHECK(info.empty && data == NULL);

    pthread_mutex_lock(&d.mu);
    d.emit_external_before_set_reply = true;
    pthread_mutex_unlock(&d.mu);
    CHECK(tr_clipboard_write_html("<b>hi</b>", 9, "hi", 2) == 0);
    pthread_mutex_lock(&d.mu);
    CHECK(d.set_selection_calls == 1 && d.set_mime_count == 4);
    CHECK(strcmp(d.set_mimes[0], "text/html") == 0);
    pthread_mutex_unlock(&d.mu);

    const char *stale_ext[] = { "text/plain;charset=utf-8" };
    emit_owner_changed(&d, false, false, stale_ext, 1);
    usleep(30000);
    const char *own_mimes[] = { "text/html", "text/plain;charset=utf-8" };
    emit_owner_changed(&d, false, true, own_mimes, 2);
    usleep(30000);

    snprintf(mime, sizeof(mime), "text/html");
    CHECK(tr_clipboard_read_ex(mime, sizeof(mime), &data, &len, &info) == 0);
    CHECK(strcmp(mime, "text/html") == 0 && len == 9 && strcmp((const char *)data, "<b>hi</b>") == 0);
    free(data);

    int done_before = atomic_load(&d.xfer_done_count);
    emit_selection_transfer(&d, "text/html", 101u);
    for (int i = 0; i < 100 && atomic_load(&d.xfer_done_count) == done_before; ++i) usleep(10000);
    pthread_mutex_lock(&d.mu);
    CHECK(d.xfer_done_len > 0 && d.xfer_done_serials[d.xfer_done_len - 1] == 101u &&
          d.xfer_done_results[d.xfer_done_len - 1] == 1 && d.xfer_read_fd >= 0);
    char pasted[64] = {0};
    CHECK(read(d.xfer_read_fd, pasted, sizeof(pasted) - 1) == 9 && strcmp(pasted, "<b>hi</b>") == 0);
    close(d.xfer_read_fd);
    d.xfer_read_fd = -1;
    pthread_mutex_unlock(&d.mu);

    done_before = atomic_load(&d.xfer_done_count);
    emit_selection_transfer(&d, "UTF8_STRING", 102u);
    for (int i = 0; i < 100 && atomic_load(&d.xfer_done_count) == done_before; ++i) usleep(10000);
    pthread_mutex_lock(&d.mu);
    CHECK(d.xfer_done_serials[d.xfer_done_len - 1] == 102u &&
          d.xfer_done_results[d.xfer_done_len - 1] == 1 && d.xfer_read_fd >= 0);
    memset(pasted, 0, sizeof(pasted));
    CHECK(read(d.xfer_read_fd, pasted, sizeof(pasted) - 1) == 2 && strcmp(pasted, "hi") == 0);
    close(d.xfer_read_fd);
    d.xfer_read_fd = -1;
    pthread_mutex_unlock(&d.mu);

    done_before = atomic_load(&d.xfer_done_count);
    emit_selection_transfer(&d, "image/png", 103u);
    for (int i = 0; i < 100 && atomic_load(&d.xfer_done_count) == done_before; ++i) usleep(10000);
    pthread_mutex_lock(&d.mu);
    CHECK(d.xfer_done_serials[d.xfer_done_len - 1] == 103u &&
          d.xfer_done_results[d.xfer_done_len - 1] == 0);
    bool wrote_103 = false;
    for (size_t i = 0; i < d.xfer_write_len; ++i) {
        if (d.xfer_write_serials[i] == 103u) wrote_103 = true;
    }
    CHECK(wrote_103);
    d.xfer_done_len = 0;
    d.xfer_write_len = 0;
    d.write_delay_ms = 2;
    pthread_mutex_unlock(&d.mu);

    atomic_store(&d.xfer_done_count, 0);
    enum { transfer_count = 102 };
    for (uint32_t s = 200u; s < 200u + transfer_count; ++s) {
        emit_selection_transfer(&d, "text/html", s);
    }
    for (int i = 0; i < 600 && atomic_load(&d.xfer_done_count) < transfer_count; ++i) usleep(10000);
    pthread_mutex_lock(&d.mu);
    d.write_delay_ms = 0;
    CHECK(atomic_load(&d.xfer_done_count) == transfer_count);
    size_t evicted_consumed = 0;
    for (size_t i = 0; i < d.xfer_done_len; ++i) {
        if (d.xfer_done_results[i] == 0) {
            bool wrote = false;
            for (size_t j = 0; j < d.xfer_write_len; ++j) {
                if (d.xfer_write_serials[j] == d.xfer_done_serials[i]) wrote = true;
            }
            CHECK(wrote);
            evicted_consumed++;
        }
    }
    CHECK(evicted_consumed > 0);
    if (d.xfer_read_fd >= 0) {
        close(d.xfer_read_fd);
        d.xfer_read_fd = -1;
    }
    pthread_mutex_unlock(&d.mu);

    check_clipboard_export(&d, &changes);
    tr_portal_session_close(ps);
    CHECK(!tr_clipboard_has_event_backend());
    tr_portal_session_unref(ps);

    pthread_mutex_lock(&d.mu);
    d.grant_clipboard = false;
    d.emit_pw_on_start = false;
    d.request_called = false;
    d.seen_select_token[0] = '\0';
    snprintf(d.session_handle, sizeof(d.session_handle), "/session/clip2");
    snprintf(d.start_restore_token, sizeof(d.start_restore_token), "denied-tok");
    pthread_mutex_unlock(&d.mu);
    ps = tr_portal_session_open(false, &startup);
    CHECK(ps != NULL && d.request_called && !tr_clipboard_has_event_backend());
    CHECK(strcmp(d.seen_select_token, "new-tok-1") == 0);
    tr_portal_session_unref(ps);

    pthread_mutex_lock(&d.mu);
    d.seen_select_token[0] = '\0';
    snprintf(d.session_handle, sizeof(d.session_handle), "/session/clip3");
    snprintf(d.start_restore_token, sizeof(d.start_restore_token), "denied-tok-2");
    pthread_mutex_unlock(&d.mu);
    ps = tr_portal_session_open(false, &startup);
    CHECK(ps != NULL && !tr_clipboard_has_event_backend());
    CHECK(strcmp(d.seen_select_token, "denied-tok") == 0);
    tr_portal_session_unref(ps);

    tr_clipboard_clear_change_cb(on_clip_changed, &changes);
    atomic_store(&d.stop, true);
    CHECK(pthread_join(srv, NULL) == 0);
    if (d.xfer_read_fd >= 0) close(d.xfer_read_fd);
    sd_bus_flush_close_unref(d.bus);
    pthread_mutex_destroy(&d.mu);
    pthread_mutex_destroy(&d.bus_mu);
    char lock_file[256];
    snprintf(lock_file, sizeof(lock_file), "%s.lock", tok_file);
    (void)unlink(lock_file);
    (void)unlink(tok_file);
    puts("test_portal_clipboard: OK");
}
#endif
