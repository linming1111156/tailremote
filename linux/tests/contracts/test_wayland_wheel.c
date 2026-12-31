#include "tr_input.h"
#include "capture/tr_portal_session.h"

#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-server.h>

#include "wlr-virtual-pointer-unstable-v1-server-protocol.h"

/* Minimal stubs for portal route hooks linked by tr_input_wayland.c. */
uint32_t tr_portal_session_stream_node_id(const tr_portal_session_t *s) {
    (void)s;
    return 0u;
}
void *tr_portal_session_create_route(tr_portal_session_t *s, uint32_t node_id) {
    (void)s;
    (void)node_id;
    return NULL;
}

typedef enum {
    OP_AXIS_V = 1,
    OP_AXIS_H = 2,
    OP_SOURCE = 3,
} axis_op_t;

typedef struct {
    bool valid[2];
    wl_fixed_t value[2];
    uint32_t source[2];
    axis_op_t ops[8];
    int op_count;
} recorded_frame_t;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;

    /* selected_axis persists across frames; axis_source applies to selected_axis. */
    uint32_t selected_axis;
    bool pending_valid[2];
    wl_fixed_t pending_value[2];
    uint32_t pending_source[2];
    axis_op_t pending_ops[8];
    int pending_op_count;

    recorded_frame_t frames[32];
    int frame_count;
} mock_vptr_state_t;

static void vptr_motion(struct wl_client *c, struct wl_resource *r,
                        uint32_t t, wl_fixed_t dx, wl_fixed_t dy) {
    (void)c; (void)r; (void)t; (void)dx; (void)dy;
}
static void vptr_motion_abs(struct wl_client *c, struct wl_resource *r,
                            uint32_t t, uint32_t x, uint32_t y,
                            uint32_t xe, uint32_t ye) {
    (void)c; (void)r; (void)t; (void)x; (void)y; (void)xe; (void)ye;
}
static void vptr_button(struct wl_client *c, struct wl_resource *r,
                        uint32_t t, uint32_t b, uint32_t s) {
    (void)c; (void)r; (void)t; (void)b; (void)s;
}
static void vptr_axis_stop(struct wl_client *c, struct wl_resource *r,
                           uint32_t t, uint32_t a) {
    (void)c; (void)r; (void)t; (void)a;
}
static void vptr_axis_discrete(struct wl_client *c, struct wl_resource *r,
                               uint32_t t, uint32_t a, wl_fixed_t v, int32_t d) {
    (void)c; (void)r; (void)t; (void)a; (void)v; (void)d;
}
static void vptr_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void vptr_axis(struct wl_client *c, struct wl_resource *r,
                      uint32_t time, uint32_t axis, wl_fixed_t value) {
    (void)c; (void)time;
    mock_vptr_state_t *st = (mock_vptr_state_t *)wl_resource_get_user_data(r);
    assert(axis == WL_POINTER_AXIS_VERTICAL_SCROLL ||
           axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL);
    pthread_mutex_lock(&st->mu);
    st->selected_axis = axis;
    st->pending_valid[axis] = true;
    st->pending_value[axis] = value;
    assert(st->pending_op_count < 8);
    st->pending_ops[st->pending_op_count++] =
        (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) ? OP_AXIS_V : OP_AXIS_H;
    pthread_mutex_unlock(&st->mu);
}

static void vptr_axis_source(struct wl_client *c, struct wl_resource *r,
                             uint32_t axis_source) {
    (void)c;
    mock_vptr_state_t *st = (mock_vptr_state_t *)wl_resource_get_user_data(r);
    pthread_mutex_lock(&st->mu);
    st->pending_source[st->selected_axis] = axis_source;
    assert(st->pending_op_count < 8);
    st->pending_ops[st->pending_op_count++] = OP_SOURCE;
    pthread_mutex_unlock(&st->mu);
}

static void vptr_frame(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    mock_vptr_state_t *st = (mock_vptr_state_t *)wl_resource_get_user_data(r);
    pthread_mutex_lock(&st->mu);
    if (st->pending_valid[0] || st->pending_valid[1]) {
        if (st->pending_valid[0] && st->pending_valid[1]) {
            assert(st->pending_source[0] == st->pending_source[1]);
        }
        assert(st->frame_count < 32);
        recorded_frame_t *f = &st->frames[st->frame_count++];
        for (int i = 0; i < 2; i++) {
            f->valid[i] = st->pending_valid[i];
            f->value[i] = st->pending_value[i];
            f->source[i] = st->pending_source[i];
            st->pending_valid[i] = false;
            st->pending_value[i] = 0;
            st->pending_source[i] = WL_POINTER_AXIS_SOURCE_WHEEL;
        }
        f->op_count = st->pending_op_count;
        memcpy(f->ops, st->pending_ops, sizeof(f->ops));
        st->pending_op_count = 0;
        pthread_cond_broadcast(&st->cv);
    }
    pthread_mutex_unlock(&st->mu);
}

static const struct zwlr_virtual_pointer_v1_interface k_vptr_impl = {
    .motion = vptr_motion,
    .motion_absolute = vptr_motion_abs,
    .button = vptr_button,
    .axis = vptr_axis,
    .frame = vptr_frame,
    .axis_source = vptr_axis_source,
    .axis_stop = vptr_axis_stop,
    .axis_discrete = vptr_axis_discrete,
    .destroy = vptr_destroy,
};

static void mgr_create_vptr(struct wl_client *client, struct wl_resource *mgr,
                            struct wl_resource *seat, uint32_t id) {
    (void)seat;
    mock_vptr_state_t *st = (mock_vptr_state_t *)wl_resource_get_user_data(mgr);
    struct wl_resource *res = wl_resource_create(
        client, &zwlr_virtual_pointer_v1_interface, wl_resource_get_version(mgr), id);
    assert(res);
    wl_resource_set_implementation(res, &k_vptr_impl, st, NULL);
}

static void mgr_destroy(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    wl_resource_destroy(r);
}

static void mgr_create_vptr_with_output(struct wl_client *client, struct wl_resource *mgr,
                                        struct wl_resource *seat, struct wl_resource *out,
                                        uint32_t id) {
    (void)out;
    mgr_create_vptr(client, mgr, seat, id);
}

static const struct zwlr_virtual_pointer_manager_v1_interface k_mgr_impl = {
    .create_virtual_pointer = mgr_create_vptr,
    .destroy = mgr_destroy,
    .create_virtual_pointer_with_output = mgr_create_vptr_with_output,
};

static void bind_mgr(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    struct wl_resource *res = wl_resource_create(
        client, &zwlr_virtual_pointer_manager_v1_interface, version, id);
    assert(res);
    wl_resource_set_implementation(res, &k_mgr_impl, data, NULL);
}

static void *serve_display(void *arg) {
    wl_display_run((struct wl_display *)arg);
    return NULL;
}

static recorded_frame_t wait_for_frame(mock_vptr_state_t *st, int index) {
    pthread_mutex_lock(&st->mu);
    while (st->frame_count <= index) {
        pthread_cond_wait(&st->cv, &st->mu);
    }
    recorded_frame_t copy = st->frames[index];
    pthread_mutex_unlock(&st->mu);
    return copy;
}

int main(void) {
    char tmpdir[] = "/tmp/tr-wayland-wheel-XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);
    assert(setenv("XDG_RUNTIME_DIR", tmpdir, 1) == 0);
    assert(setenv("WAYLAND_DISPLAY", "test-wheel", 1) == 0);
    assert(unsetenv("WAYLAND_SOCKET") == 0);

    mock_vptr_state_t st;
    memset(&st, 0, sizeof(st));
    assert(pthread_mutex_init(&st.mu, NULL) == 0);
    assert(pthread_cond_init(&st.cv, NULL) == 0);

    struct wl_display *dpy = wl_display_create();
    assert(dpy && wl_display_add_socket(dpy, "test-wheel") == 0);
    assert(wl_global_create(dpy, &zwlr_virtual_pointer_manager_v1_interface, 2, &st, bind_mgr));

    pthread_t th;
    assert(pthread_create(&th, NULL, serve_display, dpy) == 0);

    tr_input_t *in = tr_input_create();
    assert(in);

    /* 1. Diagonal scroll: single frame, both axes CONTINUOUS, exact wire order. */
    tr_input_mouse_wheel(in, 10.0, 20.0);
    recorded_frame_t f0 = wait_for_frame(&st, 0);
    assert(f0.valid[0] && f0.valid[1]);
    assert(f0.source[0] == WL_POINTER_AXIS_SOURCE_CONTINUOUS);
    assert(f0.source[1] == WL_POINTER_AXIS_SOURCE_CONTINUOUS);
    assert(f0.value[0] == wl_fixed_from_double(20.0 * 0.30));
    assert(f0.value[1] == wl_fixed_from_double(10.0 * 0.30));
    assert(f0.op_count == 4);
    assert(f0.ops[0] == OP_AXIS_V && f0.ops[1] == OP_SOURCE &&
           f0.ops[2] == OP_AXIS_H && f0.ops[3] == OP_SOURCE);

    /* 2. Vertical-only after diagonal (selected_axis == HORIZONTAL). */
    tr_input_mouse_wheel(in, 0.0, -15.0);
    recorded_frame_t f1 = wait_for_frame(&st, 1);
    assert(f1.valid[0] && !f1.valid[1]);
    assert(f1.source[0] == WL_POINTER_AXIS_SOURCE_CONTINUOUS);
    assert(f1.value[0] == wl_fixed_from_double(-15.0 * 0.30));

    /* 3. Horizontal-only after vertical (selected_axis == VERTICAL). */
    tr_input_mouse_wheel(in, 12.0, 0.0);
    recorded_frame_t f2 = wait_for_frame(&st, 2);
    assert(!f2.valid[0] && f2.valid[1]);
    assert(f2.source[1] == WL_POINTER_AXIS_SOURCE_CONTINUOUS);
    assert(f2.value[1] == wl_fixed_from_double(12.0 * 0.30));

    /* 4. Diagonal scroll starting from selected_axis == HORIZONTAL. */
    tr_input_mouse_wheel(in, -8.0, 6.0);
    recorded_frame_t f3 = wait_for_frame(&st, 3);
    assert(f3.valid[0] && f3.valid[1]);
    assert(f3.source[0] == WL_POINTER_AXIS_SOURCE_CONTINUOUS);
    assert(f3.source[1] == WL_POINTER_AXIS_SOURCE_CONTINUOUS);

    /* 5. Tiny sub-unit diagonal clamps to +/-1 wl_fixed_t on both axes. */
    tr_input_mouse_wheel(in, -0.001, 0.001);
    recorded_frame_t f4 = wait_for_frame(&st, 4);
    assert(f4.valid[0] && f4.valid[1]);
    assert(f4.value[0] == 1 && f4.value[1] == -1);
    assert(f4.source[0] == WL_POINTER_AXIS_SOURCE_CONTINUOUS);
    assert(f4.source[1] == WL_POINTER_AXIS_SOURCE_CONTINUOUS);

    /* 6. Zero and NaN deltas emit zero frames; followed by horizontal scroll. */
    tr_input_mouse_wheel(in, 0.0, 0.0);
    tr_input_mouse_wheel(in, NAN, 0.0);
    tr_input_mouse_wheel(in, 4.0, 0.0);
    recorded_frame_t f5 = wait_for_frame(&st, 5);
    assert(!f5.valid[0] && f5.valid[1]);
    assert(f5.source[1] == WL_POINTER_AXIS_SOURCE_CONTINUOUS);

    /* 7. Magnify right after horizontal scroll (selected_axis == HORIZONTAL). */
    tr_input_magnify(in, TR_MAGNIFY_CHANGE, false, 0.0, 0.0, 0.25);
    recorded_frame_t f6 = wait_for_frame(&st, 6);
    assert(f6.valid[0] && !f6.valid[1]);
    assert(f6.source[0] == WL_POINTER_AXIS_SOURCE_CONTINUOUS);
    assert(f6.value[0] == wl_fixed_from_double(-25.0));

    pthread_mutex_lock(&st.mu);
    assert(st.frame_count == 7);
    pthread_mutex_unlock(&st.mu);

    tr_input_destroy(in);
    wl_display_terminate(dpy);
    assert(pthread_join(th, NULL) == 0);
    wl_display_destroy_clients(dpy);
    wl_display_destroy(dpy);
    pthread_cond_destroy(&st.cv);
    pthread_mutex_destroy(&st.mu);

    char sock[512], lock[512];
    snprintf(sock, sizeof(sock), "%s/test-wheel", tmpdir);
    snprintf(lock, sizeof(lock), "%s/test-wheel.lock", tmpdir);
    unlink(sock);
    unlink(lock);
    rmdir(tmpdir);
    printf("test_wayland_wheel: all 7 cases passed\n");
    return 0;
}
