#include "host/tr_host_internal.h"
#include "tr_settings.h"
#include "host/tr_tailscale_proxy_peer.h"

#undef NDEBUG
#include <assert.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool tr_tailscale_is_trusted_loopback_proxy(const char *ip, uint16_t peer, uint16_t server) {
    (void)peer;
    (void)server;
    return !strcmp(ip, "127.0.0.1");
}

bool tr_prompt_available(void) { return true; }

pid_t tr_prompt_open(const char *name, const char *ip) {
    assert(!strcmp(name, "iPad"));
    assert(!strcmp(ip, "127.0.0.1"));
    pid_t pid = fork();
    if (pid) return pid;
    closefrom(3);
    char c;
    if (read(STDIN_FILENO, &c, 1) != 1) _exit(1);
    _exit(c == 'y' ? TR_PROMPT_TRUST : c == 'o' ? TR_PROMPT_ONCE : c == 'n' ? TR_PROMPT_DENY : 1);
}

int tr_test_displays(tr_display_t *out, int cap) {
    assert(cap > 0);
    out[0] = (tr_display_t){ .id = "monitor", .width = 1280, .height = 720 };
    return 1;
}

size_t tr_test_addresses(char ips[][64], size_t cap) {
    assert(cap >= 2);
    strcpy(ips[0], "100.64.0.1");
    strcpy(ips[1], "192.168.0.5");
    return 2;
}

void *tr_host_start_media(void *data) {
    tr_session_t *s = data;
    assert(s->tailscale_only == (!s->direct && !s->host->direct_http));
    return NULL;
}

int main(int argc, char **argv) {
    tr_host_config_t cfg = { .direct_token = "A3K9M7", .no_serve = true };
    cfg.direct_mode = argc > 1 && !strcmp(argv[1], "direct");
    tr_host_t *h = tr_host_create(&cfg);
    assert(h);
    h->cfg.port = 0;
    strcpy(h->ts.ipv4, "100.64.0.1");
    strcpy(h->ts.url, "https://desk.ts.net:7443");
    if (argc > 2) {
        tr_ts_peer_t peers[] = {
            { .ipv4 = "100.64.0.2", .os = "iOS", .dns = "127.0.0.1" },
            { .ipv4 = "100.64.0.3", .os = "android", .dns = "127.0.0.1" },
            { .ipv4 = "100.64.0.4", .os = "windows", .dns = "127.0.0.1" },
        };
        h->cfg.https_port = (uint16_t)atoi(argv[2]);
        h->ts.running = true;
        h->ts.peer_count = sizeof(peers) / sizeof(peers[0]);
        h->ts.peers = malloc(sizeof(peers));
        assert(h->ts.peers);
        memcpy(h->ts.peers, peers, sizeof(peers));
    }
    h->session_inactive = argc > 1 && !strcmp(argv[1], "inactive");
    h->session_locked = argc > 1 && !strcmp(argv[1], "locked");
    assert(tr_host_generate_random_hex(h->local_key, TR_LOCAL_KEY_BYTES));
    assert(tr_host_start_http(h) == 0);
    assert(tr_settings_write_local_key(h->local_key));
    h->local_key_written = true;
    if (!cfg.direct_mode && (argc == 1 || strcmp(argv[1], "off"))) {
        h->direct_http = tr_host_start_direct_listener(h, 0);
        assert(h->direct_http);
    }
    printf("%u %u\n", tailhttp_port(h->http), tailhttp_port(cfg.direct_mode ? h->http : h->direct_http));
    fflush(stdout);
    for (;;) {
        struct pollfd input = { .fd = STDIN_FILENO };
        if (poll(&input, 1, 1000) > 0 && (input.revents & POLLHUP)) break;
    }
    pthread_mutex_lock(&h->mu);
    for (int i = 0; i < TR_MAX_SESSIONS; ++i)
        if (h->sessions[i]) puts(h->sessions[i]->id);
    pthread_mutex_unlock(&h->mu);
    tr_host_destroy(h);
    return 0;
}
