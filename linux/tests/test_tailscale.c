#include "tr_tailscale.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern bool tr_tailscale_is_trusted_dir_stat(const char *dir, const struct stat *st);
extern bool check_trusted_parent_dirs(const char *path);
extern int tr_tailscale_query_with_bin(const char *ts_bin, tr_ts_status_t *out, uint16_t https_port);
extern int tr_tailscale_serve_start_with_bin(const char *ts_bin, uint16_t local_port,
                                             uint16_t https_port, char *err_out, size_t err_cap);
extern int tr_tailscale_serve_stop_with_bin(const char *ts_bin, uint16_t https_port);
extern bool tr_tailscale_serve_is_active_with_bin(const char *ts_bin, uint16_t https_port);

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

static int write_script(const char *dir, const char *name, const char *body, char *out_path, size_t cap) {
    int n = snprintf(out_path, cap, "%s/%s", dir, name);
    if (n <= 0 || (size_t)n >= cap) return -1;
    FILE *f = fopen(out_path, "w");
    if (!f) return -1;
    if (fputs(body, f) == EOF) {
        fclose(f);
        return -1;
    }
    if (fclose(f) != 0) return -1;
    return chmod(out_path, 0700);
}

static int test_large_tailnet(const char *dir) {
    char path[512];
    snprintf(path, sizeof(path), "%s/ts_large.sh", dir);
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    CHECK(fputs("#!/bin/sh\ncat <<'EOF'\n{\"BackendState\":\"Running\",\"Peer\":{", f) >= 0);
    char padding[4097];
    memset(padding, 'x', sizeof(padding) - 1);
    padding[sizeof(padding) - 1] = '\0';
    for (int i = 0; i < 600; ++i) {
        bool desktop = i == 254;
        bool mobile = i == 580;
        const char *domain = (desktop || mobile || i % 2) ? "tailnet.ts.net" : "mullvad.ts.net";
        CHECK(fprintf(f,
            "%s\"peer%d\":{\"ID\":\"p%d\",\"HostName\":\"peer%d\","
            "\"DNSName\":\"peer%d.%s.\",\"OS\":\"%s\",\"Online\":true,"
            "\"TailscaleIPs\":[\"100.64.%d.%d\",\"fd7a:115c:a1e0::%x\"],"
            "\"Tags\":[%s],\"CurAddr\":\"%s\",\"Relay\":\"fra\",\"Padding\":\"%s\"}",
            i ? "," : "", i, i, i, i, domain, mobile ? "ios" : "linux",
            i / 256, i % 256, i + 1,
            (!desktop && !mobile && i % 2) ? "\"tag:mullvad-exit-node\"" : "",
            desktop ? "192.168.1.5:41641" : "", padding) > 0);
    }
    CHECK(fputs("}}\nEOF\n", f) >= 0);
    CHECK(ftell(f) > 2 * 1024 * 1024);
    CHECK(fclose(f) == 0);
    CHECK(chmod(path, 0700) == 0);
    tr_ts_status_t st = {0}, snapshot = {0};
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == 0);
    CHECK(st.peer_count == 600);
    CHECK(strcmp(st.peers[254].id, "p254") == 0);
    CHECK(!st.peers[254].mullvad_exit_node);
    CHECK(strcmp(st.peers[580].os, "ios") == 0);
    CHECK(!st.peers[580].mullvad_exit_node);
    for (size_t i = 0; i < st.peer_count; ++i)
        CHECK(st.peers[i].mullvad_exit_node == (i != 254 && i != 580));
    char network_path[96];
    CHECK(tr_tailscale_peer_network_path(&st, "100.64.0.254", network_path, sizeof(network_path)));
    CHECK(strcmp(network_path, "direct") == 0);
    CHECK(tr_tailscale_peer_network_path(&st, "100.64.2.68", network_path, sizeof(network_path)));
    CHECK(strcmp(network_path, "relay:fra") == 0);
    CHECK(tr_ts_status_copy(&snapshot, &st));
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == 0);
    tr_ts_status_free(&st);
    CHECK(tr_tailscale_peer_network_path(&snapshot, "fd7a:115c:a1e0::245", network_path, sizeof(network_path)));
    CHECK(strcmp(network_path, "relay:fra") == 0);
    tr_ts_status_free(&snapshot);
    tr_ts_status_free(&snapshot);
    CHECK(st.peers == NULL && st.peer_count == 0);
    unlink(path);
    return 0;
}

static int copy_self_exe(const char *dst_path) {
    char self_path[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", self_path, sizeof(self_path) - 1);
    if (n <= 0 || (size_t)n >= sizeof(self_path)) return -1;
    self_path[n] = '\0';

    if (link(self_path, dst_path) == 0) return 0;

    int src_fd = open(self_path, O_RDONLY);
    if (src_fd < 0) return -1;
    int dst_fd = open(dst_path, O_WRONLY | O_CREAT | O_TRUNC, 0700);
    if (dst_fd < 0) {
        close(src_fd);
        return -1;
    }
    char buf[8192];
    for (;;) {
        ssize_t r = read(src_fd, buf, sizeof(buf));
        if (r == 0) break;
        if (r < 0) {
            if (errno == EINTR) continue;
            close(src_fd);
            close(dst_fd);
            unlink(dst_path);
            return -1;
        }
        size_t off = 0;
        while (off < (size_t)r) {
            ssize_t w = write(dst_fd, buf + off, (size_t)r - off);
            if (w < 0) {
                if (errno == EINTR) continue;
                close(src_fd);
                close(dst_fd);
                unlink(dst_path);
                return -1;
            }
            off += (size_t)w;
        }
    }
    close(src_fd);
    if (close(dst_fd) != 0) {
        unlink(dst_path);
        return -1;
    }
    return chmod(dst_path, 0700);
}

static int run_multicall_mock(int argc, char **argv) {
    if (strcmp(argv[0], "tailscale") != 0) {
        fprintf(stderr, "unexpected argv[0]: %s\n", argv[0]);
        return 2;
    }
    if (argc >= 3 && strcmp(argv[1], "status") == 0 && strcmp(argv[2], "--json") == 0) {
        printf("{\"BackendState\":\"Running\",\"Self\":{\"HostName\":\"%s\","
               "\"DNSName\":\"nixos-box.tailnet.ts.net.\",\"TailscaleIPs\":[\"100.64.0.42\"]}}\n",
               argv[0]);
        return 0;
    }
    if (argc >= 4 && strcmp(argv[1], "serve") == 0 &&
        strcmp(argv[2], "status") == 0 && strcmp(argv[3], "--json") == 0) {
        puts("{\"Web\":{\"nixos-box.tailnet.ts.net:7443\":{}}}");
        return 0;
    }
    if (argc >= 4 && strcmp(argv[1], "serve") == 0 && strcmp(argv[3], "off") == 0) {
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "serve") == 0 && strcmp(argv[2], "--bg") == 0) {
        return 0;
    }
    fprintf(stderr, "unexpected subcommand\n");
    return 2;
}

static int test_multicall_argv0_contract(const char *dir) {
    char target[PATH_MAX];
    char link_path[PATH_MAX];
    char resolved[PATH_MAX];
    CHECK(snprintf(target, sizeof(target), "%s/tailscaled", dir) < (int)sizeof(target));
    CHECK(snprintf(link_path, sizeof(link_path), "%s/tailscale", dir) < (int)sizeof(link_path));

    CHECK(copy_self_exe(target) == 0);
    CHECK(symlink("tailscaled", link_path) == 0);
    CHECK(realpath(link_path, resolved) != NULL);

    const char *base = strrchr(resolved, '/');
    CHECK(base != NULL && strcmp(base + 1, "tailscaled") == 0);

    tr_ts_status_t st = {0};
    CHECK(tr_tailscale_query_with_bin(resolved, &st, 7443) == 0);
    CHECK(st.available && st.running);
    CHECK(strcmp(st.hostname, "tailscale") == 0);
    CHECK(strcmp(st.dns, "nixos-box.tailnet.ts.net") == 0);
    tr_ts_status_free(&st);

    char err[256] = {0};
    CHECK(tr_tailscale_serve_start_with_bin(resolved, 7442, 7443, err, sizeof(err)) == 0);
    CHECK(tr_tailscale_serve_is_active_with_bin(resolved, 7443));
    CHECK(tr_tailscale_serve_stop_with_bin(resolved, 7443) == 0);

    CHECK(tr_tailscale_serve_stop_with_bin(NULL, 7443) == -1);
    CHECK(!tr_tailscale_serve_is_active_with_bin(NULL, 7443));

    unlink(link_path);
    unlink(target);
    return 0;
}

static int test_trusted_parent_dir_contract(const char *dir) {
    struct stat st;
    memset(&st, 0, sizeof(st));
    st.st_uid = 0;

    st.st_mode = S_IFDIR | 0755;
    CHECK(tr_tailscale_is_trusted_dir_stat("/", &st));
    CHECK(tr_tailscale_is_trusted_dir_stat("/usr/bin", &st));
    CHECK(tr_tailscale_is_trusted_dir_stat("/nix", &st));
    CHECK(tr_tailscale_is_trusted_dir_stat("/nix/store", &st));

    st.st_mode = S_IFDIR | 0555;
    CHECK(tr_tailscale_is_trusted_dir_stat("/nix/store/abc-tailscale/bin", &st));

    /* Non-/nix/store group-writable directories are rejected, even with sticky bit */
    st.st_mode = S_IFDIR | 0775;
    CHECK(!tr_tailscale_is_trusted_dir_stat("/usr/bin", &st));
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix", &st));
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix/store/abc-tailscale", &st));

    st.st_mode = S_IFDIR | S_ISVTX | 0775;
    CHECK(!tr_tailscale_is_trusted_dir_stat("/usr/bin", &st));
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix", &st));
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix/store/abc-tailscale", &st));
    CHECK(!tr_tailscale_is_trusted_dir_stat("/var/nix/store", &st));
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix/store/", &st));

    /* /nix/store requires root ownership, sticky bit, and no world write */
    st.st_mode = S_IFDIR | S_ISVTX | 0775;
    CHECK(tr_tailscale_is_trusted_dir_stat("/nix/store", &st));

    st.st_mode = S_IFDIR | S_ISVTX | 0777;
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix/store", &st));

    st.st_mode = S_IFDIR | 0777;
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix/store", &st));

    st.st_mode = S_IFDIR | S_ISVTX | 0757;
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix/store", &st));

    st.st_mode = S_IFDIR | 0775;
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix/store", &st));

    st.st_mode = S_IFDIR | S_ISGID | 0775;
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix/store", &st));

    st.st_uid = 1000;
    st.st_mode = S_IFDIR | S_ISVTX | 0775;
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix/store", &st));

    st.st_uid = 0;
    st.st_mode = S_IFREG | S_ISVTX | 0775;
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix/store", &st));

    st.st_mode = S_IFLNK | S_ISVTX | 0775;
    CHECK(!tr_tailscale_is_trusted_dir_stat("/nix/store", &st));

    /* Group-writable and sticky non-/nix/store parent dirs fail, including before symlinks to / */
    CHECK(check_trusted_parent_dirs("/tailscale"));
    char gw_dir[PATH_MAX];
    char gw_bin[PATH_MAX];
    char sym_dir[PATH_MAX];
    char sym_bin[PATH_MAX];
    CHECK(snprintf(gw_dir, sizeof(gw_dir), "%s/gw_dir", dir) < (int)sizeof(gw_dir));
    CHECK(snprintf(gw_bin, sizeof(gw_bin), "%s/tailscale", gw_dir) < (int)sizeof(gw_bin));
    CHECK(snprintf(sym_dir, sizeof(sym_dir), "%s/root_link", gw_dir) < (int)sizeof(sym_dir));
    CHECK(snprintf(sym_bin, sizeof(sym_bin), "%s/tailscale", sym_dir) < (int)sizeof(sym_bin));
    CHECK(mkdir(gw_dir, 0755) == 0);
    CHECK(chmod(gw_dir, 01775) == 0);
    CHECK(!check_trusted_parent_dirs(gw_bin));
    CHECK(symlink("/", sym_dir) == 0);
    CHECK(!check_trusted_parent_dirs(sym_bin));
    unlink(sym_dir);
    rmdir(gw_dir);

    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && (strcmp(argv[1], "status") == 0 || strcmp(argv[1], "serve") == 0)) {
        return run_multicall_mock(argc, argv);
    }

    char tmpdir[] = "/tmp/tr-tailscale-test-XXXXXX";
    if (!mkdtemp(tmpdir)) {
        perror("mkdtemp");
        return 1;
    }

    CHECK(test_trusted_parent_dir_contract(tmpdir) == 0);
    CHECK(test_multicall_argv0_contract(tmpdir) == 0);
    CHECK(test_large_tailnet(tmpdir) == 0);
    char path[512];

    /* 1. Valid status JSON on stdout + version warning on stderr, exit 0 */
    const char *ok_warn_script =
        "#!/bin/sh\n"
        "echo 'Warning: client version \"1.104.7\" != tailscaled server version \"1.106.4\"' >&2\n"
        "cat <<'EOF'\n"
        "{\n"
        "  \"BackendState\": \"Running\",\n"
        "  \"Self\": {\n"
        "    \"HostName\": \"arch-box\",\n"
        "    \"DNSName\": \"arch-box.tailnet.ts.net.\",\n"
        "    \"TailscaleIPs\": [\"100.64.0.10\", \"fd7a:115c:a1e0::10\"]\n"
        "  },\n"
        "  \"Peer\": {\n"
        "    \"peer1\": {\n"
        "      \"ID\": \"p1\",\n"
        "      \"HostName\": \"laptop\",\n"
        "      \"DNSName\": \"laptop.tailnet.ts.net.\",\n"
        "      \"OS\": \"macOS\",\n"
        "      \"TailscaleIPs\": [\"100.64.0.11\"],\n"
        "      \"CurAddr\": \"192.168.1.5:41641\",\n"
        "      \"PeerRelay\": \"198.51.100.1:41641:vni:123\",\n"
        "      \"Relay\": \"tok\",\n"
        "      \"Online\": true\n"
        "    },\n"
        "    \"peer2\": {\n"
        "      \"ID\": \"p2\",\n"
        "      \"HostName\": \"relay-box\",\n"
        "      \"DNSName\": \"relay-box.tailnet.ts.net.\",\n"
        "      \"OS\": \"linux\",\n"
        "      \"TailscaleIPs\": [\"100.64.0.12\"],\n"
        "      \"CurAddr\": \"\",\n"
        "      \"PeerRelay\": \"198.51.100.1:41641:vni:123\",\n"
        "      \"Relay\": \"fra\",\n"
        "      \"Online\": true\n"
        "    }\n"
        "  }\n"
        "}\n"
        "EOF\n";
    CHECK(write_script(tmpdir, "ts_ok_warn.sh", ok_warn_script, path, sizeof(path)) == 0);
    tr_ts_status_t st = {0};
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == 0);
    CHECK(st.available);
    CHECK(st.running);
    CHECK(strcmp(st.hostname, "arch-box") == 0);
    CHECK(strcmp(st.dns, "arch-box.tailnet.ts.net") == 0);
    CHECK(strcmp(st.ipv4, "100.64.0.10") == 0);
    CHECK(strcmp(st.ipv6, "fd7a:115c:a1e0::10") == 0);
    CHECK(strcmp(st.url, "https://arch-box.tailnet.ts.net:7443") == 0);
    CHECK(st.peer_count == 2);
    CHECK(strcmp(st.peers[0].hostname, "laptop") == 0);
    CHECK(st.peers[0].online);
    char peer_path[96] = {0};
    CHECK(tr_tailscale_peer_network_path(&st, "100.64.0.11", peer_path, sizeof(peer_path)));
    CHECK(strcmp(peer_path, "direct") == 0);
    CHECK(tr_tailscale_peer_network_path(&st, "100.64.0.12", peer_path, sizeof(peer_path)));
    CHECK(strcmp(peer_path, "peer-relay") == 0);
    unlink(path);

    /* 2. Malformed stdout, exit 0 */
    const char *bad_json_script =
        "#!/bin/sh\n"
        "echo 'not valid json'\n";
    CHECK(write_script(tmpdir, "ts_bad_json.sh", bad_json_script, path, sizeof(path)) == 0);
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == -1);
    CHECK(st.available);
    CHECK(strcmp(st.error, "Invalid tailscale status JSON") == 0);
    unlink(path);

    /* 3. Nonzero exit (1 and 127) with stderr text and no stdout */
    const char *fail_script =
        "#!/bin/sh\n"
        "echo 'failed to connect to local tailscaled' >&2\n"
        "exit 1\n";
    CHECK(write_script(tmpdir, "ts_fail.sh", fail_script, path, sizeof(path)) == 0);
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == -1);
    CHECK(strcmp(st.error, "tailscale is not running") == 0);
    unlink(path);

    const char *notfound_script =
        "#!/bin/sh\n"
        "exit 127\n";
    CHECK(write_script(tmpdir, "ts_127.sh", notfound_script, path, sizeof(path)) == 0);
    CHECK(tr_tailscale_query_with_bin(path, &st, 7443) == -1);
    CHECK(strcmp(st.error, "Cannot run tailscale CLI") == 0);
    unlink(path);

    CHECK(tr_tailscale_query_with_bin(NULL, &st, 7443) == -1);
    CHECK(strcmp(st.error, "tailscale CLI not found") == 0);

    /* 4. Serve failure preserves stderr diagnostics with trailing newlines stripped */
    const char *serve_fail_script =
        "#!/bin/sh\n"
        "printf 'sending serve config: 401 Unauthorized: must be root to serve a path or Unix socket\\n\\n' >&2\n"
        "exit 1\n";
    CHECK(write_script(tmpdir, "ts_serve_fail.sh", serve_fail_script, path, sizeof(path)) == 0);
    char err[256] = {0};
    CHECK(tr_tailscale_serve_start_with_bin(path, 7442, 7443, err, sizeof(err)) == -1);
    CHECK(strcmp(err, "sending serve config: 401 Unauthorized: must be root to serve a path or Unix socket") == 0);
    unlink(path);

    /* 5. Serve success with stderr warning, exit 0 */
    const char *serve_ok_script =
        "#!/bin/sh\n"
        "echo 'Warning: client version mismatch' >&2\n"
        "exit 0\n";
    CHECK(write_script(tmpdir, "ts_serve_ok.sh", serve_ok_script, path, sizeof(path)) == 0);
    err[0] = '\0';
    CHECK(tr_tailscale_serve_start_with_bin(path, 7442, 7443, err, sizeof(err)) == 0);
    unlink(path);

    tr_ts_status_free(&st);
    rmdir(tmpdir);

    puts("test_tailscale: all checks passed");
    return 0;
}
