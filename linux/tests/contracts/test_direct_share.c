#include "host/tr_host.h"
#include "panel/tr_panel_state.h"

#undef NDEBUG
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    char dir[] = "/tmp/tr-direct-share-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    assert(!setenv("TAILREMOTE_SETTINGS_PATH", "settings.json", 1));
    tr_host_config_t cfg = { .port = 7442 };
    for (int enabled = 0; enabled <= 1; ++enabled) {
        tr_direct_settings_t ds = { .enabled = enabled, .port = 7455, .token = "0123456789abcdef" };
        assert(tr_settings_save_direct(&ds));
        tr_host_t *host = tr_host_create(&cfg);
        assert(host && tr_host_is_short_direct_token(tr_host_direct_token(host)));
        tr_settings_load_direct(&ds);
        assert(ds.enabled == enabled && ds.port == 7455);
        assert(!strcmp(ds.token, tr_host_direct_token(host)));
        tr_host_destroy(host);
    }
    cfg.direct_token = "explicit-cli-token";
    tr_host_t *host = tr_host_create(&cfg);
    assert(host && !strcmp(tr_host_direct_token(host), cfg.direct_token));
    tr_host_destroy(host);

    tr_panel_state_t panel = {
        .direct_enabled = true, .direct_token = "A3K9M7", .direct_addr_count = 1,
        .direct_addrs = { "192.168.1.20" }
    };
    tr_panel_update_direct_url_and_qr(&panel);
    assert(panel.direct_qr_valid && miniqr_getSize(panel.direct_qr_buf) > 0);
    assert(!strcmp(panel.direct_qr_url, "http://192.168.1.20:7444/T/A3K9M7"));
    assert(!unlink("settings.json") && !unlink("settings.json.lock"));
    assert(!chdir("/") && !rmdir(dir));
    return 0;
}
