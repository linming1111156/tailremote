#include "host/tr_host_internal.h"
#include "host/tr_tailscale_proxy_peer.h"
#include "tr_json.h"
#include "tr_settings.h"
#include "wol/tr_wol.h"

#undef NDEBUG
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

void tr_transfer_clipboard_begin(tr_transfer_t *t) { (void)t; }
void tr_transfer_clipboard_suppress(tr_transfer_t *t) { (void)t; }
void tr_transfer_download(tr_transfer_t *t, tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    (void)t; (void)req;
    tailhttp_send_error(conn, 404, "File is no longer available.", NULL, false);
}

static bool g_trusted_proxy = true;

bool tr_tailscale_is_trusted_loopback_proxy(const char *peer_ip, uint16_t peer_port,
                                            uint16_t server_port) {
    (void)peer_ip;
    (void)peer_port;
    (void)server_port;
    return g_trusted_proxy;
}

/* Minimal stubs for non-/api/peers host symbols referenced by tr_host_http.c */
uint64_t tr_host_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
int tr_host_generate_direct_token(char *out, size_t cap) {
    snprintf(out, cap, "A3K9M7");
    return 0;
}
bool tr_host_direct_token_matches(const char *candidate, const char *expected) {
    return candidate && expected && strcmp(candidate, expected) == 0;
}
void tr_host_refresh_idle_inhibit_locked(tr_host_t *host) { (void)host; }
void tr_host_sync_sleep_inhibit(tr_host_t *host) { (void)host; }
void tr_host_sync_direct_mdns(tr_host_t *host) { (void)host; }
bool tr_host_detach_session_locked(tr_host_t *host, tr_session_t *s) { (void)host; (void)s; return false; }
void tr_host_wake_reaper(tr_host_t *host) { (void)host; }
bool tr_host_update_idle_state_locked(tr_host_t *host) { (void)host; return false; }
void tr_host_teardown_session_resources(tr_session_t *s) { (void)s; }
void tr_host_handle_status(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r, bool d) {
    (void)h; (void)r; (void)d;
    tailhttp_send_json(c, 200, "{}", 2, NULL);
}
void tr_host_handle_update_install(tr_host_t *h, tailhttp_conn_t *c) {
    (void)h;
    tailhttp_send_error(c, 409, "No update.", NULL, false);
}
void tr_host_handle_index_html(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r,
                               bool d, bool i, const char *e) {
    (void)h; (void)r; (void)d; (void)i; (void)e;
    tailhttp_send_bytes(c, 200, "text/html", "", 0, NULL);
}
void tr_host_handle_device(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r, bool d) {
    (void)h; (void)r; (void)d;
    tailhttp_send_json(c, 200, "{}", 2, NULL);
}
void tr_host_handle_wake(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r, bool d, bool l) {
    (void)h; (void)r; (void)d; (void)l;
    tailhttp_send_json(c, 200, "{}", 2, NULL);
}
void tr_host_handle_unlock(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    (void)host; (void)req;
    tailhttp_send_json(conn, 200, "{}", 2, NULL);
}

void tr_host_handle_offer(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r, bool d, uint64_t g) {
    (void)h; (void)r; (void)d; (void)g;
    tailhttp_send_error(c, 400, "stub", NULL, false);
}
void tr_host_handle_control_state(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r, bool d) {
    (void)h; (void)r; (void)d;
    tailhttp_send_json(c, 200, "{}", 2, NULL);
}
void tr_host_handle_session_routes(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r, bool d) {
    (void)h; (void)r; (void)d;
    tailhttp_send_error(c, 404, "stub", NULL, false);
}
void tr_host_handle_displays(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r) {
    (void)h; (void)r;
    tailhttp_send_error(c, 404, "stub", NULL, false);
}
void tr_host_handle_drop_target(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r) {
    (void)h; (void)r;
    tailhttp_send_error(c, 404, "stub", NULL, false);
}
void tr_host_handle_clipboard(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r) {
    (void)h; (void)r;
    tailhttp_send_error(c, 404, "stub", NULL, false);
}
void tr_host_handle_upload(tr_host_t *h, tailhttp_conn_t *c, const tailhttp_req_t *r) {
    (void)h; (void)r;
    tailhttp_send_error(c, 404, "stub", NULL, false);
}

typedef struct {
    int status;
    int discovery_complete;
    char body[4096];
} http_reply_t;

static http_reply_t send_http(uint16_t port, const char *raw_req) {
    http_reply_t rep;
    memset(&rep, 0, sizeof(rep));

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    assert(inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) == 1);
    assert(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);

    size_t len = strlen(raw_req);
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, raw_req + off, len - off);
        assert(n > 0);
        off += (size_t)n;
    }

    char buf[8192];
    size_t total = 0;
    while (total + 1 < sizeof(buf)) {
        ssize_t n = read(fd, buf + total, sizeof(buf) - 1 - total);
        if (n <= 0) break;
        total += (size_t)n;
    }
    buf[total] = '\0';
    close(fd);

    rep.discovery_complete = strstr(buf, "X-Discovery-Complete: 1\r\n") ? 1 :
                             strstr(buf, "X-Discovery-Complete: 0\r\n") ? 0 : -1;
    char *sp = strchr(buf, ' ');
    if (sp) rep.status = atoi(sp + 1);
    char *sep = strstr(buf, "\r\n\r\n");
    if (sep) {
        snprintf(rep.body, sizeof(rep.body), "%s", sep + 4);
    }
    return rep;
}

static void assert_peer_row_json(const char *body) {
    tr_jv_t *arr = tr_json_parse(body, strlen(body));
    assert(tr_jv_is_arr(arr));
    assert(tr_jv_len(arr) == 1);
    const tr_jv_t *row = tr_jv_at(arr, 0);
    assert(tr_jv_is_obj(row));
    assert(strcmp(tr_jv_str(tr_jv_get(row, "id"), ""), "peer-1") == 0);
    assert(strcmp(tr_jv_str(tr_jv_get(row, "name"), ""), "Studio") == 0);
    assert(strcmp(tr_jv_str(tr_jv_get(row, "dns"), ""), "studio.ts.net") == 0);
    assert(strcmp(tr_jv_str(tr_jv_get(row, "os"), ""), "macOS") == 0);
    assert(strcmp(tr_jv_str(tr_jv_get(row, "url"), ""), "https://studio.ts.net:7443") == 0);
    assert(strcmp(tr_jv_str(tr_jv_get(row, "deviceType"), ""), "desktop") == 0);
    assert(tr_jv_bool(tr_jv_get(row, "available"), true) == false);
    assert(tr_jv_bool(tr_jv_get(row, "canWake"), false) == true);
    assert(tr_jv_bool(tr_jv_get(row, "viewing"), true) == false);
    tr_json_free(arr);
}

static double precise_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000 + (double)ts.tv_nsec / 1000000;
}

static atomic_int probe_count;
static void *slow_tls_peer(void *arg) {
    int listener = *(int *)arg;
    for (;;) {
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) break;
        atomic_fetch_add(&probe_count, 1);
        usleep(300000);
        close(fd);
    }
    return NULL;
}
typedef struct { uint16_t port; const char *request; const char *last_seen; } peer_call_t;
static void *concurrent_peers(void *arg) {
    peer_call_t *call = arg;
    http_reply_t reply = send_http(call->port, call->request);
    assert(reply.status == 200);
    assert_peer_row_json(reply.body);
    tr_jv_t *json = tr_json_parse(reply.body, strlen(reply.body));
    assert(strcmp(tr_jv_str(tr_jv_get(tr_jv_at(json, 0), "lastSeen"), ""), call->last_seen) == 0);
    tr_json_free(json);
    return NULL;
}

int main(void) {
    alarm(20);
    char tmpl[] = "/tmp/tr-peers-auth-XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir != NULL);
    char settings_path[512];
    snprintf(settings_path, sizeof(settings_path), "%s/settings.json", dir);
    assert(setenv("TAILREMOTE_SETTINGS_PATH", settings_path, 1) == 0);

    tr_wol_cached_peer_t cached;
    memset(&cached, 0, sizeof(cached));
    snprintf(cached.id, sizeof(cached.id), "peer-1");
    snprintf(cached.dns, sizeof(cached.dns), "studio.ts.net");
    snprintf(cached.name, sizeof(cached.name), "Studio");
    snprintf(cached.host_name, sizeof(cached.host_name), "Studio");
    snprintf(cached.device_type, sizeof(cached.device_type), "desktop");
    tr_lan_iface_t cached_lan = {0};
    cached.lans = &cached_lan;
    cached.lan_count = 1;
    snprintf(cached.lans[0].mac, sizeof(cached.lans[0].mac), "aa:bb:cc:dd:ee:ff");
    snprintf(cached.lans[0].broadcast, sizeof(cached.lans[0].broadcast), "192.168.1.255");
    snprintf(cached.lans[0].subnet, sizeof(cached.lans[0].subnet), "192.168.1.0/24");
    assert(tr_wol_cache_merge_and_save(&cached, 1));

    tr_host_t *host = (tr_host_t *)calloc(1, sizeof(*host));
    assert(host != NULL);
    pthread_mutex_init(&host->mu, NULL);
    pthread_mutex_init(&host->direct_ctrl_mu, NULL);
    snprintf(host->local_key, sizeof(host->local_key),
             "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    snprintf(host->direct_token, sizeof(host->direct_token), "A3K9M7");
    host->ts.running = true;
    snprintf(host->ts.url, sizeof(host->ts.url), "https://linux.ts.net:7443");
    host->ts.peers = calloc(601, sizeof(*host->ts.peers));
    assert(host->ts.peers != NULL);
    host->ts.peer_count = 601;
    for (size_t i = 0; i < host->ts.peer_count; ++i) {
        host->ts.peers[i].online = true;
        host->ts.peers[i].mullvad_exit_node = true;
        snprintf(host->ts.peers[i].os, sizeof(host->ts.peers[i].os), "linux");
        snprintf(host->ts.peers[i].dns, sizeof(host->ts.peers[i].dns), "exit%zu.mullvad.ts.net", i);
    }
    host->ts.peers[254].mullvad_exit_node = false;
    host->ts.peers[255].mullvad_exit_node = false;
    host->ts.peers[580].mullvad_exit_node = false;
    snprintf(host->ts.peers[580].os, sizeof(host->ts.peers[580].os), "ios");
    snprintf(host->ts.peers[254].id, sizeof(host->ts.peers[254].id), "peer-1");
    snprintf(host->ts.peers[254].hostname, sizeof(host->ts.peers[254].hostname), "Studio");
    snprintf(host->ts.peers[254].dns, sizeof(host->ts.peers[254].dns), "studio.ts.net");
    snprintf(host->ts.peers[254].os, sizeof(host->ts.peers[254].os), "macOS");
    host->ts.peers[254].online = false;

    int slow = socket(AF_INET, SOCK_STREAM, 0);
    assert(slow >= 0);
    int reuse = 1;
    setsockopt(slow, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct sockaddr_in slow_addr = {.sin_family = AF_INET, .sin_port = htons(7443)};
    slow_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(bind(slow, (struct sockaddr *)&slow_addr, sizeof(slow_addr)) == 0);
    assert(listen(slow, 16) == 0);
    pthread_t slow_thread;
    assert(pthread_create(&slow_thread, NULL, slow_tls_peer, &slow) == 0);
    snprintf(host->ts.peers[255].id, sizeof(host->ts.peers[255].id), "slow-peer");
    snprintf(host->ts.peers[255].dns, sizeof(host->ts.peers[255].dns), "127.0.0.1");
    snprintf(host->ts.peers[255].os, sizeof(host->ts.peers[255].os), "linux");
    host->ts.peers[255].online = true;

    assert(tr_host_start_http(host) == 0);
    uint16_t main_port = tailhttp_port(host->http);
    assert(main_port > 0);

    host->direct_http = tr_host_start_direct_listener(host, 0);
    assert(host->direct_http != NULL);
    uint16_t direct_port = tailhttp_port(host->direct_http);
    assert(direct_port > 0);

    char req[1024];

    /* 1. Local panel request -> 200 */
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\n"
             "X-TailRemote-Local: %s\r\n"
             "Connection: close\r\n\r\n",
             (unsigned)main_port, host->local_key);
    snprintf(host->ts.peers[254].last_seen, sizeof(host->ts.peers[254].last_seen), "first");
    peer_call_t first = {main_port, req, "first"};
    peer_call_t call = {main_port, req, "second"};
    pthread_t callers[8];
    double cold_start = precise_ms();
    assert(pthread_create(&callers[0], NULL, concurrent_peers, &first) == 0);
    while (atomic_load(&probe_count) == 0) usleep(1000);
    pthread_mutex_lock(&host->mu);
    snprintf(host->ts.peers[254].last_seen, sizeof(host->ts.peers[254].last_seen), "second");
    pthread_mutex_unlock(&host->mu);
    for (size_t i = 1; i < 8; ++i)
        assert(pthread_create(&callers[i], NULL, concurrent_peers, &call) == 0);
    for (size_t i = 0; i < 8; ++i) pthread_join(callers[i], NULL);
    double cold_ms = precise_ms() - cold_start;
    assert(cold_ms >= 250);
    assert(atomic_load(&probe_count) == 1);
    double warm_start = precise_ms();
    http_reply_t r = send_http(main_port, req);
    assert(r.status == 200);
    assert(r.discovery_complete == 1);
    assert_peer_row_json(r.body);

    double warm_ms = precise_ms() - warm_start;
    assert(warm_ms < 10);
    assert(atomic_load(&probe_count) == 1);
    char manual[1024];
    snprintf(manual, sizeof(manual), "GET /api/peers?refresh=1 HTTP/1.1\r\n"
        "Host: 127.0.0.1:%u\r\nX-TailRemote-Local: %s\r\nConnection: close\r\n\r\n",
        (unsigned)main_port, host->local_key);
    warm_start = precise_ms();
    assert(send_http(main_port, manual).status == 200);
    assert(precise_ms() - warm_start < 10);
    for (size_t i = 0; i < 8; ++i) assert(send_http(main_port, manual).status == 200);
    usleep(400000);
    assert(atomic_load(&probe_count) == 2);
    usleep(5100000);
    warm_start = precise_ms();
    assert(send_http(main_port, req).status == 200);
    assert(precise_ms() - warm_start < 10);
    usleep(400000);
    assert(atomic_load(&probe_count) == 3);
    printf("peer cache: cold=%.3f ms warm=%.3f ms, 8 cold callers=1 sweep, manual/stale refresh=1 sweep each\n",
           cold_ms, warm_ms);

    /* 2. Tailscale-authenticated remote request -> 200 */
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "X-Forwarded-For: 100.64.0.99\r\n"
             "Connection: close\r\n\r\n");
    r = send_http(main_port, req);
    assert(r.status == 200);
    assert_peer_row_json(r.body);

    snprintf(req, sizeof(req), "POST /api/unlock HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\nOrigin: http://127.0.0.1:%u\r\n"
             "Content-Length: 2\r\nConnection: close\r\n\r\n{}",
             (unsigned)direct_port, (unsigned)direct_port);
    assert(send_http(direct_port, req).status == 401);
    snprintf(req, sizeof(req), "POST /api/unlock HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\nOrigin: https://other.example\r\n"
             "Cookie: tr_auth=%s\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}",
             (unsigned)direct_port, host->direct_token);
    assert(send_http(direct_port, req).status == 403);
    snprintf(req, sizeof(req), "POST /api/unlock HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\nOrigin: http://127.0.0.1:%u\r\n"
             "Cookie: tr_auth=%s\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}",
             (unsigned)direct_port, (unsigned)direct_port, host->direct_token);
    assert(send_http(direct_port, req).status == 200);

    /* 3. Direct Network authenticated remote request -> 403 */
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\n"
             "Cookie: tr_auth=%s\r\n"
             "Connection: close\r\n\r\n",
             (unsigned)direct_port, host->direct_token);
    r = send_http(direct_port, req);
    assert(r.status == 403);

    /* 4. Direct Network unauthenticated remote request -> 401 */
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: 127.0.0.1:%u\r\n"
             "Connection: close\r\n\r\n",
             (unsigned)direct_port);
    r = send_http(direct_port, req);
    assert(r.status == 401);

    /* 5. Unauthenticated / untrusted remote requests on main listener -> 403 */
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "Connection: close\r\n\r\n");
    assert(send_http(main_port, req).status == 403);

    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: other.ts.net:7443\r\n"
             "X-Forwarded-For: 100.64.0.99\r\n"
             "Connection: close\r\n\r\n");
    assert(send_http(main_port, req).status == 403);

    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "X-Forwarded-For: 192.168.1.50\r\n"
             "Connection: close\r\n\r\n");
    assert(send_http(main_port, req).status == 403);

    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "X-Forwarded-For: 100.64.0.99\r\n"
             "Tailscale-Funnel-Request: ?1\r\n"
             "Connection: close\r\n\r\n");
    assert(send_http(main_port, req).status == 403);

    g_trusted_proxy = false;
    snprintf(req, sizeof(req),
             "GET /api/peers HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "X-Forwarded-For: 100.64.0.99\r\n"
             "Connection: close\r\n\r\n");
    assert(send_http(main_port, req).status == 403);
    g_trusted_proxy = true;

    /* 6. Local-only admin route remains 403 for Tailscale remote viewer */
    snprintf(req, sizeof(req),
             "POST /api/direct HTTP/1.1\r\n"
             "Host: linux.ts.net:7443\r\n"
             "X-Forwarded-For: 100.64.0.99\r\n"
             "Origin: https://linux.ts.net:7443\r\n"
             "Content-Type: application/json\r\n"
             "Content-Length: 17\r\n"
             "Connection: close\r\n\r\n"
             "{\"enabled\":false}");
    assert(send_http(main_port, req).status == 403);

    tr_host_peers_stop(host);
    for (size_t i = 0; i < host->ts.peer_count; ++i) {
        if (i == 254) continue;
        tr_ts_peer_t *peer = &host->ts.peers[i];
        peer->mullvad_exit_node = false;
        snprintf(peer->os, sizeof(peer->os), "linux");
        snprintf(peer->dns, sizeof(peer->dns), "127.0.0.1");
    }
    double large_start = precise_ms();
    r = send_http(main_port, manual);
    double large_ms = precise_ms() - large_start;
    assert(r.status == 200);
    assert_peer_row_json(r.body);
    assert(r.discovery_complete == 0);
    assert(large_ms < 1000);
    peer_call_t pending = {main_port, manual, "second"};
    pthread_t pending_thread;
    assert(pthread_create(&pending_thread, NULL, concurrent_peers, &pending) == 0);
    usleep(20000);
    uint64_t stop_start = tr_host_now_ms();
    pthread_mutex_lock(&host->mu);
    host->stopping = true;
    pthread_mutex_unlock(&host->mu);
    tr_host_peers_cancel(host);
    tailhttp_stop(host->direct_http);
    tailhttp_destroy(host->direct_http);
    tailhttp_stop(host->http);
    tailhttp_destroy(host->http);
    tr_host_peers_stop(host);
    pthread_join(pending_thread, NULL);
    uint64_t stop_ms = tr_host_now_ms() - stop_start;
    assert(stop_ms < 250);
    printf("large sweep: first response=%.3f ms, in-flight request and probe shutdown=%llu ms\n",
           large_ms, (unsigned long long)stop_ms);
    pthread_mutex_destroy(&host->direct_ctrl_mu);
    pthread_mutex_destroy(&host->mu);
    tr_ts_status_free(&host->ts);
    free(host);
    shutdown(slow, SHUT_RDWR);
    close(slow);
    pthread_join(slow_thread, NULL);

    char wol_path[512];
    snprintf(wol_path, sizeof(wol_path), "%s/wol-cache.json", dir);
    (void)unlink(wol_path);
    (void)unlink(settings_path);
    (void)rmdir(dir);
    unsetenv("TAILREMOTE_SETTINGS_PATH");

    printf("test_peers_auth: PASS\n");
    return 0;
}
