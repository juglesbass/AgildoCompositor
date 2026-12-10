#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE

#include "xdg-shell-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "agildo-shell-v1-client-protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

struct TestApp {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct xdg_wm_base *wm_base;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct agildo_shell_v1 *agildo_shell;
    uint32_t agildo_shell_version;
    bool has_settings;
    uint32_t scale_percent;
    uint32_t minimize_effect;
    bool has_wallpaper;
    char wallpaper_path[512];
    bool has_cursor_cfg;
    char cursor_theme[128];
    uint32_t cursor_size;
    bool has_pointer_cfg;
    int32_t pointer_speed;
    uint32_t pointer_accel;
    uint32_t natural_scroll;
    uint32_t tap_to_click;
    bool has_keyboard_cfg;
    char keyboard_layout[64];
    char keyboard_variant[64];
    uint32_t repeat_rate;
    uint32_t repeat_delay;
    bool topbar_revealed;
    bool saw_topbar_revealed;
    bool saw_topbar_hidden;
};

struct XdgState {
    bool surface_configured;
    bool toplevel_configured;
    int32_t conf_width;
    int32_t conf_height;
    bool maximized;
};

struct LayerState {
    bool configured;
    bool closed;
    uint32_t width;
    uint32_t height;
};

struct FrameWait {
    bool done;
};

static uint64_t now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static struct wl_buffer *create_shm_buffer(struct wl_shm *shm, int w, int h) {
    if (shm == NULL || w <= 0 || h <= 0) {
        return NULL;
    }
    int stride = w * 4;
    size_t size = (size_t)stride * (size_t)h;
    int fd = memfd_create("agildo-blur-topbar-test", MFD_CLOEXEC);
    if (fd < 0) {
        return NULL;
    }
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return NULL;
    }
    void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data != MAP_FAILED) {
        memset(data, 0x60, size);
        munmap(data, size);
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
    struct wl_buffer *buffer = wl_shm_pool_create_buffer(
        pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888
    );
    wl_shm_pool_destroy(pool);
    close(fd);
    return buffer;
}

static void pump_wayland_ms(struct wl_display *display, int duration_ms) {
    uint64_t end = now_ms() + (uint64_t)(duration_ms > 0 ? duration_ms : 0);
    int fd = wl_display_get_fd(display);
    while (now_ms() < end) {
        while (wl_display_prepare_read(display) != 0) {
            if (wl_display_dispatch_pending(display) < 0) {
                return;
            }
        }
        wl_display_flush(display);
        int rem = (int)(end - now_ms());
        if (rem < 1) {
            rem = 1;
        }
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        int rc = poll(&pfd, 1, rem > 50 ? 50 : rem);
        if (rc > 0) {
            wl_display_read_events(display);
            wl_display_dispatch_pending(display);
        } else {
            wl_display_cancel_read(display);
        }
    }
    wl_display_roundtrip(display);
}

static void frame_done_cb(void *data, struct wl_callback *cb, uint32_t time) {
    (void)time;
    struct FrameWait *fw = data;
    fw->done = true;
    wl_callback_destroy(cb);
}

static const struct wl_callback_listener frame_listener = {
    .done = frame_done_cb,
};

static void commit_and_wait_frames(
    struct wl_display *display,
    struct wl_surface *surface,
    int count
) {
    for (int i = 0; i < count; ++i) {
        struct FrameWait fw = {0};
        struct wl_callback *cb = wl_surface_frame(surface);
        wl_callback_add_listener(cb, &frame_listener, &fw);
        wl_surface_commit(surface);
        wl_display_flush(display);

        uint64_t deadline = now_ms() + 800ULL;
        int fd = wl_display_get_fd(display);
        while (!fw.done && now_ms() < deadline) {
            while (wl_display_prepare_read(display) != 0) {
                if (wl_display_dispatch_pending(display) < 0) {
                    break;
                }
            }
            wl_display_flush(display);
            struct pollfd pfd = {.fd = fd, .events = POLLIN};
            if (poll(&pfd, 1, 50) > 0) {
                wl_display_read_events(display);
                wl_display_dispatch_pending(display);
            } else {
                wl_display_cancel_read(display);
            }
        }
        if (!fw.done) {
            wl_callback_destroy(cb);
        }
    }
}

static bool send_fifo_cmd(const char *fifo_path, const char *cmd) {
    if (fifo_path == NULL || fifo_path[0] == '\0' || cmd == NULL) {
        return true;
    }
    for (int i = 0; i < 20; ++i) {
        int fd = open(fifo_path, O_WRONLY | O_NONBLOCK);
        if (fd >= 0) {
            size_t len = strlen(cmd);
            ssize_t w = write(fd, cmd, len);
            close(fd);
            return w == (ssize_t)len;
        }
        if (errno != ENXIO && errno != EAGAIN) {
            break;
        }
        struct timespec req = {.tv_sec = 0, .tv_nsec = 10 * 1000 * 1000L};
        nanosleep(&req, NULL);
    }
    return false;
}

static void wm_base_ping(void *data, struct xdg_wm_base *wm_base, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
    .ping = wm_base_ping,
};

static void agildo_dock_occlusion_cb(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t occluded,
    uint32_t active_maximized,
    uint32_t active_fullscreen
) {
    (void)data;
    (void)shell;
    (void)occluded;
    (void)active_maximized;
    (void)active_fullscreen;
}

static void agildo_focused_toplevel_cb(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t id,
    const char *app_id,
    const char *title,
    uint32_t pid,
    uint32_t maximized,
    uint32_t fullscreen
) {
    (void)data;
    (void)shell;
    (void)id;
    (void)app_id;
    (void)title;
    (void)pid;
    (void)maximized;
    (void)fullscreen;
}

static void agildo_thumbnail_frame_cb(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t id,
    const char *app_id,
    const char *title,
    int32_t fd,
    uint32_t format,
    uint32_t width,
    uint32_t height,
    uint32_t stride
) {
    (void)data;
    (void)shell;
    (void)id;
    (void)app_id;
    (void)title;
    (void)format;
    (void)width;
    (void)height;
    (void)stride;
    if (fd >= 0) {
        close(fd);
    }
}

static void agildo_dismiss_popups_cb(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t reason
) {
    (void)data;
    (void)shell;
    (void)reason;
}

static void agildo_compositor_settings_cb(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t scale_percent,
    uint32_t minimize_effect
) {
    (void)shell;
    struct TestApp *app = data;
    app->has_settings = true;
    app->scale_percent = scale_percent;
    app->minimize_effect = minimize_effect;
}

static void agildo_topbar_reveal_changed_cb(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t revealed
) {
    (void)shell;
    struct TestApp *app = data;
    app->topbar_revealed = (revealed != 0);
    if (app->topbar_revealed) {
        app->saw_topbar_revealed = true;
    } else {
        app->saw_topbar_hidden = true;
    }
}

static void agildo_wallpaper_changed_cb(
    void *data,
    struct agildo_shell_v1 *shell,
    const char *path
) {
    (void)shell;
    struct TestApp *app = data;
    app->has_wallpaper = true;
    snprintf(app->wallpaper_path, sizeof(app->wallpaper_path), "%s", path ? path : "");
}

static void agildo_cursor_config_changed_cb(
    void *data,
    struct agildo_shell_v1 *shell,
    const char *theme,
    uint32_t size
) {
    (void)shell;
    struct TestApp *app = data;
    app->has_cursor_cfg = true;
    snprintf(app->cursor_theme, sizeof(app->cursor_theme), "%s", theme ? theme : "");
    app->cursor_size = size;
}

static void agildo_pointer_config_changed_cb(
    void *data,
    struct agildo_shell_v1 *shell,
    int32_t speed_percent,
    uint32_t accel_profile,
    uint32_t natural_scroll,
    uint32_t tap_to_click
) {
    (void)shell;
    struct TestApp *app = data;
    app->has_pointer_cfg = true;
    app->pointer_speed = speed_percent;
    app->pointer_accel = accel_profile;
    app->natural_scroll = natural_scroll;
    app->tap_to_click = tap_to_click;
}

static void agildo_keyboard_config_changed_cb(
    void *data,
    struct agildo_shell_v1 *shell,
    const char *layout,
    const char *variant,
    uint32_t repeat_rate,
    uint32_t repeat_delay
) {
    (void)shell;
    struct TestApp *app = data;
    app->has_keyboard_cfg = true;
    snprintf(app->keyboard_layout, sizeof(app->keyboard_layout), "%s", layout ? layout : "");
    snprintf(app->keyboard_variant, sizeof(app->keyboard_variant), "%s", variant ? variant : "");
    app->repeat_rate = repeat_rate;
    app->repeat_delay = repeat_delay;
}

static void agildo_toplevel_foreign_mapping_cb(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t id,
    uint32_t foreign_object_id,
    uint32_t pid
) {
    (void)data;
    (void)shell;
    (void)id;
    (void)foreign_object_id;
    (void)pid;
}

static const struct agildo_shell_v1_listener agildo_shell_listener = {
    .dock_occlusion_changed = agildo_dock_occlusion_cb,
    .focused_toplevel_changed = agildo_focused_toplevel_cb,
    .toplevel_thumbnail_frame = agildo_thumbnail_frame_cb,
    .dismiss_popups = agildo_dismiss_popups_cb,
    .compositor_settings = agildo_compositor_settings_cb,
    .topbar_reveal_changed = agildo_topbar_reveal_changed_cb,
    .wallpaper_changed = agildo_wallpaper_changed_cb,
    .cursor_config_changed = agildo_cursor_config_changed_cb,
    .pointer_config_changed = agildo_pointer_config_changed_cb,
    .keyboard_config_changed = agildo_keyboard_config_changed_cb,
    .toplevel_foreign_mapping = agildo_toplevel_foreign_mapping_cb,
};

static void registry_global(
    void *data,
    struct wl_registry *registry,
    uint32_t name,
    const char *interface,
    uint32_t version
) {
    struct TestApp *app = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        app->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
    } else if (strcmp(interface, wl_shm_interface.name) == 0) {
        app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    } else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
        app->wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface, 3);
        xdg_wm_base_add_listener(app->wm_base, &wm_base_listener, app);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        uint32_t v = version < 4 ? version : 4;
        app->layer_shell = wl_registry_bind(
            registry, name, &zwlr_layer_shell_v1_interface, v
        );
    } else if (strcmp(interface, agildo_shell_v1_interface.name) == 0) {
        uint32_t v = version < 8 ? version : 8;
        app->agildo_shell = wl_registry_bind(registry, name, &agildo_shell_v1_interface, v);
        app->agildo_shell_version = v;
        agildo_shell_v1_add_listener(app->agildo_shell, &agildo_shell_listener, app);
    }
}

static void registry_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data;
    (void)reg;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static void xdg_surface_configure(void *data, struct xdg_surface *surface, uint32_t serial) {
    struct XdgState *st = data;
    st->surface_configured = true;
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
    (void)toplevel;
    struct XdgState *st = data;
    st->toplevel_configured = true;
    st->conf_width = width;
    st->conf_height = height;
    bool max_flag = false;
    uint32_t *state = NULL;
    wl_array_for_each(state, states) {
        if (*state == XDG_TOPLEVEL_STATE_MAXIMIZED) {
            max_flag = true;
        }
    }
    st->maximized = max_flag;
}

static void xdg_toplevel_close(void *data, struct xdg_toplevel *toplevel) {
    (void)data;
    (void)toplevel;
}

static const struct xdg_toplevel_listener xdg_toplevel_listener = {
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

static void layer_configure(
    void *data,
    struct zwlr_layer_surface_v1 *ls,
    uint32_t serial,
    uint32_t width,
    uint32_t height
) {
    struct LayerState *st = data;
    st->configured = true;
    st->width = width;
    st->height = height;
    zwlr_layer_surface_v1_ack_configure(ls, serial);
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
    (void)ls;
    struct LayerState *st = data;
    st->closed = true;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = layer_configure,
    .closed = layer_closed,
};

static int run_blur_lifecycle_test(struct TestApp *app) {
    struct wl_buffer *buf_win = create_shm_buffer(app->shm, 500, 360);
    struct wl_buffer *buf_pop = create_shm_buffer(app->shm, 160, 100);
    struct wl_buffer *buf_lay = create_shm_buffer(app->shm, 240, 160);
    if (buf_win == NULL || buf_pop == NULL || buf_lay == NULL) {
        fprintf(stderr, "blur_topbar_test: falha ao alocar buffers cenario A.\n");
        return 1;
    }

    /* 1. Toplevel + popup + overlay layer_surface all with blur active */
    struct XdgState st_win = {0};
    struct wl_surface *wl_win = wl_compositor_create_surface(app->compositor);
    struct xdg_surface *xdg_win = xdg_wm_base_get_xdg_surface(app->wm_base, wl_win);
    xdg_surface_add_listener(xdg_win, &xdg_surface_listener, &st_win);
    struct xdg_toplevel *top_win = xdg_surface_get_toplevel(xdg_win);
    xdg_toplevel_add_listener(top_win, &xdg_toplevel_listener, &st_win);
    xdg_toplevel_set_app_id(top_win, "agildo-blur-test");
    wl_surface_commit(wl_win);
    wl_display_roundtrip(app->display);
    if (!st_win.surface_configured) {
        fprintf(stderr, "blur_topbar_test: toplevel A nao recebeu configure.\n");
        return 1;
    }
    wl_surface_attach(wl_win, buf_win, 0, 0);
    agildo_shell_v1_set_blur_region(app->agildo_shell, wl_win, 0, 0, 500, 360, 16, 2, 1);
    commit_and_wait_frames(app->display, wl_win, 2);

    struct XdgState st_pop = {0};
    struct wl_surface *wl_pop = wl_compositor_create_surface(app->compositor);
    struct xdg_surface *xdg_pop = xdg_wm_base_get_xdg_surface(app->wm_base, wl_pop);
    xdg_surface_add_listener(xdg_pop, &xdg_surface_listener, &st_pop);
    struct xdg_positioner *pos = xdg_wm_base_create_positioner(app->wm_base);
    xdg_positioner_set_size(pos, 160, 100);
    xdg_positioner_set_anchor_rect(pos, 20, 20, 10, 10);
    xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
    xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    struct xdg_popup *popup = xdg_surface_get_popup(xdg_pop, xdg_win, pos);
    xdg_popup_add_listener(popup, &popup_listener, NULL);
    xdg_positioner_destroy(pos);
    wl_surface_commit(wl_pop);
    wl_display_roundtrip(app->display);
    if (!st_pop.surface_configured) {
        fprintf(stderr, "blur_topbar_test: popup nao recebeu configure.\n");
        return 1;
    }
    wl_surface_attach(wl_pop, buf_pop, 0, 0);
    agildo_shell_v1_set_blur_region(app->agildo_shell, wl_pop, 0, 0, 160, 100, 12, 2, 1);
    commit_and_wait_frames(app->display, wl_pop, 2);

    struct LayerState st_lay = {0};
    struct wl_surface *wl_lay = wl_compositor_create_surface(app->compositor);
    struct zwlr_layer_surface_v1 *ls = zwlr_layer_shell_v1_get_layer_surface(
        app->layer_shell,
        wl_lay,
        NULL,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        "agildodock-topbar-popup"
    );
    zwlr_layer_surface_v1_add_listener(ls, &layer_listener, &st_lay);
    zwlr_layer_surface_v1_set_size(ls, 240, 160);
    zwlr_layer_surface_v1_set_anchor(
        ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT
    );
    wl_surface_commit(wl_lay);
    wl_display_roundtrip(app->display);
    if (!st_lay.configured) {
        fprintf(stderr, "blur_topbar_test: overlay layer nao recebeu configure.\n");
        return 1;
    }
    wl_surface_attach(wl_lay, buf_lay, 0, 0);
    agildo_shell_v1_set_blur_region(app->agildo_shell, wl_lay, 0, 0, 240, 160, 14, 2, 1);
    /* Exercise rect-only update without changing state flags */
    agildo_shell_v1_set_blur_region(app->agildo_shell, wl_lay, 2, 2, 236, 156, 14, 2, 1);
    commit_and_wait_frames(app->display, wl_lay, 2);

    /* 2. Unmap and remap overlay layer_surface with active blur */
    wl_surface_attach(wl_lay, NULL, 0, 0);
    commit_and_wait_frames(app->display, wl_win, 2);
    wl_surface_attach(wl_lay, buf_lay, 0, 0);
    commit_and_wait_frames(app->display, wl_lay, 2);

    /* 3. Destroy popup & layer_surface abruptly WITHOUT disabling blur */
    xdg_popup_destroy(popup);
    xdg_surface_destroy(xdg_pop);
    wl_surface_destroy(wl_pop);
    zwlr_layer_surface_v1_destroy(ls);
    wl_surface_destroy(wl_lay);
    wl_display_roundtrip(app->display);
    commit_and_wait_frames(app->display, wl_win, 2);

    /* 4. Exact coredump 31823 reproducer: destroy xdg_toplevel role while wl_surface stays alive */
    xdg_toplevel_destroy(top_win);
    xdg_surface_destroy(xdg_win);
    wl_display_roundtrip(app->display);
    pump_wayland_ms(app->display, 60);

    wl_surface_destroy(wl_win);
    wl_display_roundtrip(app->display);
    pump_wayland_ms(app->display, 40);

    wl_buffer_destroy(buf_win);
    wl_buffer_destroy(buf_pop);
    wl_buffer_destroy(buf_lay);
    printf("[blur_topbar_test] PASS cenario A: ciclo blur e destruicao abrupta sem SIGSEGV\n");
    return 0;
}

static int run_topbar_and_maximize_test(struct TestApp *app, const char *fifo_path) {
    /* Map agildodock-topbar layer_surface with initial exclusive_zone=28 */
    struct LayerState st_tb = {0};
    struct wl_surface *wl_tb = wl_compositor_create_surface(app->compositor);
    struct zwlr_layer_surface_v1 *ls_tb = zwlr_layer_shell_v1_get_layer_surface(
        app->layer_shell,
        wl_tb,
        NULL,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP,
        "agildodock-topbar"
    );
    zwlr_layer_surface_v1_add_listener(ls_tb, &layer_listener, &st_tb);
    zwlr_layer_surface_v1_set_size(ls_tb, 0, 28);
    zwlr_layer_surface_v1_set_anchor(
        ls_tb,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT
    );
    zwlr_layer_surface_v1_set_exclusive_zone(ls_tb, 28);
    wl_surface_commit(wl_tb);
    wl_display_roundtrip(app->display);
    if (!st_tb.configured || st_tb.width == 0 || st_tb.height == 0) {
        fprintf(stderr, "blur_topbar_test: topbar nao recebeu configure valido.\n");
        return 1;
    }

    struct wl_buffer *buf_tb = create_shm_buffer(
        app->shm, (int)st_tb.width, (int)st_tb.height
    );
    if (buf_tb == NULL) {
        return 1;
    }
    wl_surface_attach(wl_tb, buf_tb, 0, 0);
    agildo_shell_v1_set_blur_region(
        app->agildo_shell, wl_tb, 0, 0, (int)st_tb.width, (int)st_tb.height, 0, 2, 1
    );
    commit_and_wait_frames(app->display, wl_tb, 2);

    /* Map toplevel (simulating Dolphin 600x400) */
    struct wl_buffer *buf_restored = create_shm_buffer(app->shm, 600, 400);
    struct XdgState st = {0};
    struct wl_surface *wl_win = wl_compositor_create_surface(app->compositor);
    struct xdg_surface *xdg_win = xdg_wm_base_get_xdg_surface(app->wm_base, wl_win);
    xdg_surface_add_listener(xdg_win, &xdg_surface_listener, &st);
    struct xdg_toplevel *top = xdg_surface_get_toplevel(xdg_win);
    xdg_toplevel_add_listener(top, &xdg_toplevel_listener, &st);
    xdg_toplevel_set_app_id(top, "org.kde.dolphin-smoke");
    xdg_toplevel_set_title(top, "DolphinSmoke");
    wl_surface_commit(wl_win);
    wl_display_roundtrip(app->display);
    if (!st.surface_configured) {
        fprintf(stderr, "blur_topbar_test: dolphin smoke nao recebeu configure.\n");
        return 1;
    }
    wl_surface_attach(wl_win, buf_restored, 0, 0);
    commit_and_wait_frames(app->display, wl_win, 2);

    /* Ensure cursor is away from top edge before maximize */
    send_fifo_cmd(fifo_path, "move_cursor 200 300\n");
    pump_wayland_ms(app->display, 50);

    struct wl_buffer *buf_max = NULL;
    for (int cycle = 0; cycle < 2; ++cycle) {
        st.toplevel_configured = false;
        xdg_toplevel_set_maximized(top);
        /* Mirror DockTopBarWindow.qml: dodgeMaximized releases exclusiveZone to 0 */
        zwlr_layer_surface_v1_set_exclusive_zone(ls_tb, 0);
        wl_surface_commit(wl_tb);
        wl_display_roundtrip(app->display);
        pump_wayland_ms(app->display, 60);

        if (!st.maximized || st.conf_width <= 600 || st.conf_height <= 400) {
            fprintf(
                stderr,
                "blur_topbar_test: ciclo %d falha ao maximizar (%dx%d max=%d).\n",
                cycle,
                st.conf_width,
                st.conf_height,
                st.maximized ? 1 : 0
            );
            return 1;
        }
        if (buf_max == NULL) {
            buf_max = create_shm_buffer(app->shm, st.conf_width, st.conf_height);
        }
        if (buf_max == NULL) {
            return 1;
        }
        wl_surface_attach(wl_win, buf_max, 0, 0);
        commit_and_wait_frames(app->display, wl_win, 2);
        /* Let morph anim finish */
        pump_wayland_ms(app->display, 240);

        if (cycle == 0) {
            app->saw_topbar_revealed = false;
            app->saw_topbar_hidden = false;
            /* Dwell at top edge y=0 -> 80ms dwell + 180ms reveal anim */
            if (!send_fifo_cmd(fifo_path, "move_cursor 200 0\n")) {
                fprintf(stderr, "blur_topbar_test: falha ao enviar move_cursor top.\n");
                return 1;
            }
            pump_wayland_ms(app->display, 420);
            if (!app->saw_topbar_revealed || !app->topbar_revealed) {
                fprintf(
                    stderr,
                    "blur_topbar_test: topbar_reveal_changed(1) nao recebido ao revelar topbar.\n"
                );
                return 1;
            }

            /* Leave revealed band -> retract anim 180ms */
            if (!send_fifo_cmd(fifo_path, "move_cursor 200 300\n")) {
                fprintf(stderr, "blur_topbar_test: falha ao enviar move_cursor leave.\n");
                return 1;
            }
            pump_wayland_ms(app->display, 340);
            if (!app->saw_topbar_hidden || app->topbar_revealed) {
                fprintf(
                    stderr,
                    "blur_topbar_test: topbar_reveal_changed(0) nao recebido ao retrair topbar.\n"
                );
                return 1;
            }
        }

        /* Unmaximize + restore TopBar exclusive zone */
        st.toplevel_configured = false;
        xdg_toplevel_unset_maximized(top);
        zwlr_layer_surface_v1_set_exclusive_zone(ls_tb, 28);
        wl_surface_commit(wl_tb);
        wl_display_roundtrip(app->display);
        pump_wayland_ms(app->display, 60);

        if (st.maximized || st.conf_width != 600 || st.conf_height != 400) {
            fprintf(
                stderr,
                "blur_topbar_test: ciclo %d falha ao desmaximizar: esperado 600x400, obtido %dx%d (max=%d).\n",
                cycle,
                st.conf_width,
                st.conf_height,
                st.maximized ? 1 : 0
            );
            return 1;
        }
        wl_surface_attach(wl_win, buf_restored, 0, 0);
        commit_and_wait_frames(app->display, wl_win, 2);
        pump_wayland_ms(app->display, 240);
    }

    xdg_toplevel_destroy(top);
    xdg_surface_destroy(xdg_win);
    wl_surface_destroy(wl_win);
    zwlr_layer_surface_v1_destroy(ls_tb);
    wl_surface_destroy(wl_tb);
    wl_display_roundtrip(app->display);

    if (buf_max != NULL) wl_buffer_destroy(buf_max);
    wl_buffer_destroy(buf_restored);
    wl_buffer_destroy(buf_tb);
    printf("[blur_topbar_test] PASS cenario B: topbar hide/reveal/retract + 2x maximize/unmaximize 600x400\n");
    return 0;
}

static int run_scale_and_minimize_effect_test(struct TestApp *app) {
    if (!app->has_settings || app->scale_percent != 100 || app->minimize_effect != 0) {
        fprintf(
            stderr,
            "blur_topbar_test: settings iniciais inesperadas (has=%d scale=%u effect=%u).\n",
            app->has_settings ? 1 : 0,
            app->scale_percent,
            app->minimize_effect
        );
        return 1;
    }

    struct wl_buffer *buf_win = create_shm_buffer(app->shm, 500, 340);
    struct wl_buffer *buf_lay = create_shm_buffer(app->shm, 200, 120);
    if (buf_win == NULL || buf_lay == NULL) {
        return 1;
    }

    struct XdgState st = {0};
    struct wl_surface *wl_win = wl_compositor_create_surface(app->compositor);
    struct xdg_surface *xdg_win = xdg_wm_base_get_xdg_surface(app->wm_base, wl_win);
    xdg_surface_add_listener(xdg_win, &xdg_surface_listener, &st);
    struct xdg_toplevel *top = xdg_surface_get_toplevel(xdg_win);
    xdg_toplevel_add_listener(top, &xdg_toplevel_listener, &st);
    xdg_toplevel_set_app_id(top, "agildo-scale-squash-test");
    wl_surface_commit(wl_win);
    wl_display_roundtrip(app->display);
    wl_surface_attach(wl_win, buf_win, 0, 0);
    commit_and_wait_frames(app->display, wl_win, 2);

    struct LayerState st_lay = {0};
    struct wl_surface *wl_lay = wl_compositor_create_surface(app->compositor);
    struct zwlr_layer_surface_v1 *ls = zwlr_layer_shell_v1_get_layer_surface(
        app->layer_shell,
        wl_lay,
        NULL,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP,
        "agildo-scale-blur-layer"
    );
    zwlr_layer_surface_v1_add_listener(ls, &layer_listener, &st_lay);
    zwlr_layer_surface_v1_set_size(ls, 200, 120);
    zwlr_layer_surface_v1_set_anchor(
        ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT
    );
    wl_surface_commit(wl_lay);
    wl_display_roundtrip(app->display);
    wl_surface_attach(wl_lay, buf_lay, 0, 0);
    agildo_shell_v1_set_blur_region(app->agildo_shell, wl_lay, 0, 0, 200, 120, 12, 2, 1);
    commit_and_wait_frames(app->display, wl_lay, 2);

    /* Live scale change 100 -> 150 -> 100 with active window + blur layer */
    agildo_shell_v1_set_output_scale(app->agildo_shell, 150);
    wl_display_roundtrip(app->display);
    pump_wayland_ms(app->display, 60);
    if (app->scale_percent != 150) {
        fprintf(stderr, "blur_topbar_test: escala esperada 150, obtida %u.\n", app->scale_percent);
        return 1;
    }

    agildo_shell_v1_set_output_scale(app->agildo_shell, 100);
    wl_display_roundtrip(app->display);
    pump_wayland_ms(app->display, 60);
    if (app->scale_percent != 100) {
        fprintf(stderr, "blur_topbar_test: escala esperada 100, obtida %u.\n", app->scale_percent);
        return 1;
    }

    /* Switch minimize effect to squash (1), minimize, wait, and restore to magic_lamp (0) */
    agildo_shell_v1_set_minimize_effect(
        app->agildo_shell, AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH
    );
    wl_display_roundtrip(app->display);
    if (app->minimize_effect != 1) {
        fprintf(stderr, "blur_topbar_test: efeito esperado 1 (squash), obtido %u.\n", app->minimize_effect);
        return 1;
    }

    xdg_toplevel_set_minimized(top);
    pump_wayland_ms(app->display, 320);

    agildo_shell_v1_set_minimize_effect(
        app->agildo_shell, AGILDO_SHELL_V1_MINIMIZE_EFFECT_MAGIC_LAMP
    );
    wl_display_roundtrip(app->display);
    if (app->minimize_effect != 0) {
        fprintf(stderr, "blur_topbar_test: efeito esperado 0 (magic_lamp), obtido %u.\n", app->minimize_effect);
        return 1;
    }

    zwlr_layer_surface_v1_destroy(ls);
    wl_surface_destroy(wl_lay);
    xdg_toplevel_destroy(top);
    xdg_surface_destroy(xdg_win);
    wl_surface_destroy(wl_win);
    wl_display_roundtrip(app->display);
    wl_buffer_destroy(buf_win);
    wl_buffer_destroy(buf_lay);
    printf("[blur_topbar_test] PASS cenario C: set_output_scale ao vivo + alternancia magic_lamp/squash\n");
    return 0;
}

static int run_wallpaper_and_blur_presentation_test(
    struct TestApp *app,
    const char *new_wallpaper_path
) {
    if (!app->has_wallpaper || app->wallpaper_path[0] == '\0') {
        fprintf(stderr, "blur_topbar_test: wallpaper_changed inicial nao recebido.\n");
        return 1;
    }

    struct wl_buffer *buf = create_shm_buffer(app->shm, 240, 160);
    if (buf == NULL) {
        return 1;
    }

    struct LayerState st = {0};
    struct wl_surface *wl_surf = wl_compositor_create_surface(app->compositor);
    struct zwlr_layer_surface_v1 *ls = zwlr_layer_shell_v1_get_layer_surface(
        app->layer_shell,
        wl_surf,
        NULL,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        "agildodock-appmenu"
    );
    zwlr_layer_surface_v1_add_listener(ls, &layer_listener, &st);
    zwlr_layer_surface_v1_set_size(ls, 240, 160);
    zwlr_layer_surface_v1_set_anchor(ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        ls, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND
    );
    wl_surface_commit(wl_surf);
    wl_display_roundtrip(app->display);
    wl_surface_attach(wl_surf, buf, 0, 0);

    /* Fade-in e fade-out sincronizados de blur sem realocacao */
    agildo_shell_v1_set_blur_region(app->agildo_shell, wl_surf, 16, 16, 208, 128, 18, 2, 1);
    agildo_shell_v1_set_blur_presentation(app->agildo_shell, wl_surf, 22, 26, 196, 120, 0);
    commit_and_wait_frames(app->display, wl_surf, 1);

    agildo_shell_v1_set_blur_presentation(app->agildo_shell, wl_surf, 19, 21, 202, 124, 500);
    pump_wayland_ms(app->display, 35);

    agildo_shell_v1_set_blur_presentation(app->agildo_shell, wl_surf, 16, 16, 208, 128, 1000);
    pump_wayland_ms(app->display, 35);

    if (new_wallpaper_path != NULL && new_wallpaper_path[0] != '\0') {
        agildo_shell_v1_set_wallpaper(app->agildo_shell, new_wallpaper_path);
        pump_wayland_ms(app->display, 80);
        if (strcmp(app->wallpaper_path, new_wallpaper_path) != 0) {
            fprintf(
                stderr,
                "blur_topbar_test: wallpaper esperado '%s', obtido '%s'.\n",
                new_wallpaper_path,
                app->wallpaper_path
            );
            return 1;
        }
        /* Caminho invalido deve preservar o wallpaper ativo */
        agildo_shell_v1_set_wallpaper(app->agildo_shell, "/nonexistent/agildo_invalid_wall.png");
        wl_display_roundtrip(app->display);
        if (strcmp(app->wallpaper_path, new_wallpaper_path) != 0) {
            fprintf(stderr, "blur_topbar_test: wallpaper invalido sobrescreveu o estado ativo.\n");
            return 1;
        }
    }

    agildo_shell_v1_set_blur_presentation(app->agildo_shell, wl_surf, 19, 21, 202, 124, 450);
    pump_wayland_ms(app->display, 35);
    agildo_shell_v1_set_blur_presentation(app->agildo_shell, wl_surf, 22, 26, 196, 120, 0);
    pump_wayland_ms(app->display, 35);
    agildo_shell_v1_set_blur_region(app->agildo_shell, wl_surf, 0, 0, 0, 0, 0, 2, 0);

    zwlr_layer_surface_v1_destroy(ls);
    wl_surface_destroy(wl_surf);
    wl_display_roundtrip(app->display);
    wl_buffer_destroy(buf);
    printf("[blur_topbar_test] PASS cenario D: wallpaper_changed, set_wallpaper ao vivo e set_blur_presentation\n");
    return 0;
}

static int run_system_input_and_blurred_toplevel_test(struct TestApp *app) {
    if (!app->has_cursor_cfg || !app->has_pointer_cfg || !app->has_keyboard_cfg) {
        fprintf(
            stderr,
            "blur_topbar_test: configs v8 iniciais ausentes (cur=%d ptr=%d kb=%d).\n",
            app->has_cursor_cfg ? 1 : 0,
            app->has_pointer_cfg ? 1 : 0,
            app->has_keyboard_cfg ? 1 : 0
        );
        return 1;
    }

    agildo_shell_v1_set_cursor_config(app->agildo_shell, "breeze_cursors", 32);
    agildo_shell_v1_set_pointer_config(app->agildo_shell, 80, 0, 1, 1);
    agildo_shell_v1_set_keyboard_config(app->agildo_shell, "br", "", 30, 450);
    wl_display_roundtrip(app->display);

    if (strcmp(app->cursor_theme, "breeze_cursors") != 0 || app->cursor_size != 32) {
        fprintf(
            stderr,
            "blur_topbar_test: cursor esperado breeze_cursors@32, obtido %s@%u.\n",
            app->cursor_theme,
            app->cursor_size
        );
        return 1;
    }
    if (app->pointer_speed != 80 || app->pointer_accel != 0 ||
        app->natural_scroll != 1 || app->tap_to_click != 1) {
        fprintf(stderr, "blur_topbar_test: pointer_config_changed divergente.\n");
        return 1;
    }
    if (strcmp(app->keyboard_layout, "br") != 0 || app->repeat_rate != 30 ||
        app->repeat_delay != 450) {
        fprintf(stderr, "blur_topbar_test: keyboard_config_changed divergente.\n");
        return 1;
    }

    /* Janela xdg_toplevel com blur ativado no open_anim (cenario Settings) */
    struct wl_buffer *buf = create_shm_buffer(app->shm, 520, 360);
    if (buf == NULL) {
        return 1;
    }
    struct XdgState st = {0};
    struct wl_surface *wl_win = wl_compositor_create_surface(app->compositor);
    struct xdg_surface *xdg_win = xdg_wm_base_get_xdg_surface(app->wm_base, wl_win);
    xdg_surface_add_listener(xdg_win, &xdg_surface_listener, &st);
    struct xdg_toplevel *top = xdg_surface_get_toplevel(xdg_win);
    xdg_toplevel_add_listener(top, &xdg_toplevel_listener, &st);
    xdg_toplevel_set_app_id(top, "agildo-settings-blur-open-test");
    wl_surface_commit(wl_win);
    wl_display_roundtrip(app->display);

    wl_surface_attach(wl_win, buf, 0, 0);
    agildo_shell_v1_set_blur_region(app->agildo_shell, wl_win, 0, 0, 520, 360, 12, 2, 1);
    wl_surface_commit(wl_win);
    pump_wayland_ms(app->display, 260);

    xdg_toplevel_destroy(top);
    xdg_surface_destroy(xdg_win);
    wl_surface_destroy(wl_win);
    wl_display_roundtrip(app->display);
    wl_buffer_destroy(buf);

    printf("[blur_topbar_test] PASS cenario E: cursor/pointer/keyboard v8 + toplevel com blur no open_anim\n");
    return 0;
}

int main(int argc, char **argv) {
    const char *fifo_path = NULL;
    const char *new_wallpaper_path = NULL;
    for (int i = 1; i + 1 < argc; ++i) {
        if (strcmp(argv[i], "--fifo") == 0) {
            fifo_path = argv[i + 1];
        } else if (strcmp(argv[i], "--wallpaper") == 0) {
            new_wallpaper_path = argv[i + 1];
        }
    }

    struct TestApp app = {0};
    app.display = wl_display_connect(NULL);
    if (app.display == NULL) {
        fprintf(stderr, "blur_topbar_test: falha ao conectar ao display Wayland.\n");
        return 1;
    }

    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, &app);
    wl_display_roundtrip(app.display);
    wl_display_roundtrip(app.display);

    if (app.compositor == NULL || app.shm == NULL || app.wm_base == NULL ||
        app.layer_shell == NULL || app.agildo_shell == NULL || app.agildo_shell_version < 8) {
        fprintf(
            stderr,
            "blur_topbar_test: globais obrigatorios ausentes (agildo_shell v%u).\n",
            app.agildo_shell_version
        );
        return 1;
    }

    if (run_blur_lifecycle_test(&app) != 0) {
        return 1;
    }
    if (run_topbar_and_maximize_test(&app, fifo_path) != 0) {
        return 1;
    }
    if (run_scale_and_minimize_effect_test(&app) != 0) {
        return 1;
    }
    if (run_wallpaper_and_blur_presentation_test(&app, new_wallpaper_path) != 0) {
        return 1;
    }
    if (run_system_input_and_blurred_toplevel_test(&app) != 0) {
        return 1;
    }

    agildo_shell_v1_destroy(app.agildo_shell);
    zwlr_layer_shell_v1_destroy(app.layer_shell);
    xdg_wm_base_destroy(app.wm_base);
    wl_shm_destroy(app.shm);
    wl_compositor_destroy(app.compositor);
    wl_registry_destroy(app.registry);
    wl_display_disconnect(app.display);
    return 0;
}
