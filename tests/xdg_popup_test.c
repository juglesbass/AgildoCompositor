#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE

#include "xdg-shell-client-protocol.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

struct PopupTestApp {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct xdg_wm_base *wm_base;
};

struct SurfaceState {
    bool configured;
    uint32_t serial;
};

static struct wl_buffer *create_shm_buffer(struct wl_shm *shm, int w, int h) {
    int stride = w * 4;
    size_t size = (size_t)stride * (size_t)h;
    int fd = memfd_create("agildo-popup-test", MFD_CLOEXEC);
    if (fd < 0) {
        return NULL;
    }
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return NULL;
    }
    void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data != MAP_FAILED) {
        memset(data, 0x7f, size);
        munmap(data, size);
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
    struct wl_buffer *buffer = wl_shm_pool_create_buffer(
        pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888
    );
    wl_shm_pool_destroy(pool);
    close(fd);
    return buffer;
}

static void wm_base_ping(void *data, struct xdg_wm_base *wm_base, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
    .ping = wm_base_ping,
};

static void registry_global(
    void *data,
    struct wl_registry *registry,
    uint32_t name,
    const char *interface,
    uint32_t version
) {
    (void)version;
    struct PopupTestApp *app = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        app->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
    } else if (strcmp(interface, wl_shm_interface.name) == 0) {
        app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    } else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
        app->wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface, 3);
        xdg_wm_base_add_listener(app->wm_base, &wm_base_listener, app);
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static void xdg_surface_configure(void *data, struct xdg_surface *surface, uint32_t serial) {
    struct SurfaceState *st = data;
    st->configured = true;
    st->serial = serial;
    xdg_surface_ack_configure(surface, serial);
}

static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = xdg_surface_configure,
};

static void xdg_toplevel_configure(
    void *data,
    struct xdg_toplevel *toplevel,
    int32_t width,
    int32_t height,
    struct wl_array *states
) {
    (void)data;
    (void)toplevel;
    (void)width;
    (void)height;
    (void)states;
}

static void xdg_toplevel_close(void *data, struct xdg_toplevel *toplevel) {
    (void)data;
    (void)toplevel;
}

static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = xdg_toplevel_configure,
    .close = xdg_toplevel_close,
};

static void xdg_popup_configure(
    void *data,
    struct xdg_popup *popup,
    int32_t x,
    int32_t y,
    int32_t width,
    int32_t height
) {
    (void)data;
    (void)popup;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}

static void xdg_popup_done(void *data, struct xdg_popup *popup) {
    (void)data;
    (void)popup;
}

static const struct xdg_popup_listener popup_listener = {
    .configure = xdg_popup_configure,
    .popup_done = xdg_popup_done,
};

static struct xdg_positioner *make_positioner(struct xdg_wm_base *wm_base, int w, int h) {
    struct xdg_positioner *pos = xdg_wm_base_create_positioner(wm_base);
    xdg_positioner_set_size(pos, w, h);
    xdg_positioner_set_anchor_rect(pos, 10, 10, 10, 10);
    xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
    xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    return pos;
}

int main(void) {
    struct PopupTestApp app = {0};
    app.display = wl_display_connect(NULL);
    if (app.display == NULL) {
        fprintf(stderr, "xdg_popup_test: falha ao conectar Wayland.\n");
        return 1;
    }

    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, &app);
    wl_display_roundtrip(app.display);

    if (app.compositor == NULL || app.shm == NULL || app.wm_base == NULL) {
        fprintf(stderr, "xdg_popup_test: globais obrigatorios ausentes.\n");
        return 1;
    }

    struct wl_buffer *buf_top = create_shm_buffer(app.shm, 240, 180);
    struct wl_buffer *buf_p1 = create_shm_buffer(app.shm, 120, 80);
    struct wl_buffer *buf_p2 = create_shm_buffer(app.shm, 80, 60);
    if (buf_top == NULL || buf_p1 == NULL || buf_p2 == NULL) {
        fprintf(stderr, "xdg_popup_test: falha ao alocar buffers shm.\n");
        return 1;
    }

    /* 1. Create and map toplevel */
    struct SurfaceState st_top = {0};
    struct wl_surface *wl_top = wl_compositor_create_surface(app.compositor);
    struct xdg_surface *xdg_top = xdg_wm_base_get_xdg_surface(app.wm_base, wl_top);
    xdg_surface_add_listener(xdg_top, &xdg_surface_listener, &st_top);
    struct xdg_toplevel *toplevel = xdg_surface_get_toplevel(xdg_top);
    xdg_toplevel_add_listener(toplevel, &toplevel_listener, NULL);
    xdg_toplevel_set_app_id(toplevel, "agildo-popup-test");
    xdg_toplevel_set_title(toplevel, "PopupTest");
    wl_surface_commit(wl_top);
    wl_display_roundtrip(app.display);
    if (!st_top.configured) {
        fprintf(stderr, "xdg_popup_test: toplevel nao recebeu configure.\n");
        return 1;
    }
    wl_surface_attach(wl_top, buf_top, 0, 0);
    wl_surface_commit(wl_top);
    wl_display_roundtrip(app.display);

    /* 2. Child popup on toplevel */
    struct SurfaceState st_p1 = {0};
    struct wl_surface *wl_p1 = wl_compositor_create_surface(app.compositor);
    struct xdg_surface *xdg_p1 = xdg_wm_base_get_xdg_surface(app.wm_base, wl_p1);
    xdg_surface_add_listener(xdg_p1, &xdg_surface_listener, &st_p1);
    struct xdg_positioner *pos1 = make_positioner(app.wm_base, 120, 80);
    struct xdg_popup *p1 = xdg_surface_get_popup(xdg_p1, xdg_top, pos1);
    xdg_popup_add_listener(p1, &popup_listener, NULL);
    xdg_positioner_destroy(pos1);
    wl_surface_commit(wl_p1);
    if (wl_display_roundtrip(app.display) < 0 || !st_p1.configured) {
        fprintf(stderr, "xdg_popup_test: popup filho nao recebeu configure.\n");
        return 1;
    }
    wl_surface_attach(wl_p1, buf_p1, 0, 0);
    wl_surface_commit(wl_p1);
    wl_display_roundtrip(app.display);

    /* 3. Nested child popup (popup -> popup -> toplevel) */
    struct SurfaceState st_p2 = {0};
    struct wl_surface *wl_p2 = wl_compositor_create_surface(app.compositor);
    struct xdg_surface *xdg_p2 = xdg_wm_base_get_xdg_surface(app.wm_base, wl_p2);
    xdg_surface_add_listener(xdg_p2, &xdg_surface_listener, &st_p2);
    struct xdg_positioner *pos2 = make_positioner(app.wm_base, 80, 60);
    struct xdg_popup *p2 = xdg_surface_get_popup(xdg_p2, xdg_p1, pos2);
    xdg_popup_add_listener(p2, &popup_listener, NULL);
    xdg_positioner_destroy(pos2);
    wl_surface_commit(wl_p2);
    if (wl_display_roundtrip(app.display) < 0 || !st_p2.configured) {
        fprintf(stderr, "xdg_popup_test: popup aninhado nao recebeu configure.\n");
        return 1;
    }
    wl_surface_attach(wl_p2, buf_p2, 0, 0);
    wl_surface_commit(wl_p2);
    wl_display_roundtrip(app.display);

    /* 4. Null-parent popup on an isolated client connection:
     * wlroots rejects parent==NULL via Wayland protocol error rather than
     * crashing in unconstrain/get_output_work_area. Verify compositor stays alive. */
    struct PopupTestApp orphan_app = {0};
    orphan_app.display = wl_display_connect(NULL);
    if (orphan_app.display == NULL) {
        fprintf(stderr, "xdg_popup_test: falha ao abrir segunda conexao Wayland.\n");
        return 1;
    }
    orphan_app.registry = wl_display_get_registry(orphan_app.display);
    wl_registry_add_listener(orphan_app.registry, &registry_listener, &orphan_app);
    wl_display_roundtrip(orphan_app.display);
    if (orphan_app.compositor != NULL && orphan_app.wm_base != NULL) {
        struct SurfaceState st_orphan = {0};
        struct wl_surface *wl_orphan = wl_compositor_create_surface(orphan_app.compositor);
        struct xdg_surface *xdg_orphan = xdg_wm_base_get_xdg_surface(orphan_app.wm_base, wl_orphan);
        xdg_surface_add_listener(xdg_orphan, &xdg_surface_listener, &st_orphan);
        struct xdg_positioner *pos_o = make_positioner(orphan_app.wm_base, 100, 60);
        struct xdg_popup *p_orphan = xdg_surface_get_popup(xdg_orphan, NULL, pos_o);
        xdg_popup_add_listener(p_orphan, &popup_listener, NULL);
        xdg_positioner_destroy(pos_o);
        wl_surface_commit(wl_orphan);
        wl_display_roundtrip(orphan_app.display);
        xdg_popup_destroy(p_orphan);
        xdg_surface_destroy(xdg_orphan);
        wl_surface_destroy(wl_orphan);
        xdg_wm_base_destroy(orphan_app.wm_base);
    }
    if (orphan_app.shm != NULL) {
        wl_shm_destroy(orphan_app.shm);
    }
    if (orphan_app.compositor != NULL) {
        wl_compositor_destroy(orphan_app.compositor);
    }
    wl_registry_destroy(orphan_app.registry);
    wl_display_disconnect(orphan_app.display);

    if (wl_display_roundtrip(app.display) < 0) {
        fprintf(stderr, "xdg_popup_test: compositor nao respondeu apos popup sem pai.\n");
        return 1;
    }

    xdg_popup_destroy(p2);
    xdg_surface_destroy(xdg_p2);
    wl_surface_destroy(wl_p2);

    xdg_popup_destroy(p1);
    xdg_surface_destroy(xdg_p1);
    wl_surface_destroy(wl_p1);

    xdg_toplevel_destroy(toplevel);
    xdg_surface_destroy(xdg_top);
    wl_surface_destroy(wl_top);

    wl_buffer_destroy(buf_p2);
    wl_buffer_destroy(buf_p1);
    wl_buffer_destroy(buf_top);

    wl_display_roundtrip(app.display);
    xdg_wm_base_destroy(app.wm_base);
    wl_shm_destroy(app.shm);
    wl_compositor_destroy(app.compositor);
    wl_registry_destroy(app.registry);
    wl_display_disconnect(app.display);
    return 0;
}
