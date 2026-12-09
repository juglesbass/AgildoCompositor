#define _POSIX_C_SOURCE 200809L

#include "agildo-shell-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xcb/xcb.h>

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static void msleep(int ms) {
    struct timespec req = {
        .tv_sec = ms / 1000,
        .tv_nsec = (long)(ms % 1000) * 1000000L,
    };
    nanosleep(&req, NULL);
}

struct TestToplevel {
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    char *app_id;
    char *title;
    bool maximized;
    bool closed;
    struct TestToplevel *next;
};

struct TestApp {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_seat *seat;
    struct zwlr_foreign_toplevel_manager_v1 *manager;
    struct TestToplevel *toplevels;
};

static void tl_title(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    const char *title
) {
    (void)handle;
    struct TestToplevel *t = data;
    free(t->title);
    t->title = strdup(title ? title : "");
}

static void tl_app_id(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    const char *app_id
) {
    (void)handle;
    struct TestToplevel *t = data;
    free(t->app_id);
    t->app_id = strdup(app_id ? app_id : "");
}

static void tl_output_enter(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct wl_output *output
) {
    (void)data;
    (void)handle;
    (void)output;
}

static void tl_output_leave(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct wl_output *output
) {
    (void)data;
    (void)handle;
    (void)output;
}

static void tl_state(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct wl_array *state
) {
    (void)handle;
    struct TestToplevel *t = data;
    t->maximized = false;
    uint32_t *entry = NULL;
    wl_array_for_each(entry, state) {
        if (*entry == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED) {
            t->maximized = true;
        }
    }
}

static void tl_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle) {
    (void)data;
    (void)handle;
}

static void tl_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle) {
    (void)handle;
    struct TestToplevel *t = data;
    t->maximized = false;
    t->closed = true;
}

static void tl_parent(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct zwlr_foreign_toplevel_handle_v1 *parent
) {
    (void)data;
    (void)handle;
    (void)parent;
}

static const struct zwlr_foreign_toplevel_handle_v1_listener tl_listener = {
    .title = tl_title,
    .app_id = tl_app_id,
    .output_enter = tl_output_enter,
    .output_leave = tl_output_leave,
    .state = tl_state,
    .done = tl_done,
    .closed = tl_closed,
    .parent = tl_parent,
};

static void mgr_toplevel(
    void *data,
    struct zwlr_foreign_toplevel_manager_v1 *mgr,
    struct zwlr_foreign_toplevel_handle_v1 *handle
) {
    (void)mgr;
    struct TestApp *app = data;
    struct TestToplevel *t = calloc(1, sizeof(*t));
    t->handle = handle;
    t->next = app->toplevels;
    app->toplevels = t;
    zwlr_foreign_toplevel_handle_v1_add_listener(handle, &tl_listener, t);
}

static void mgr_finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *mgr) {
    (void)data;
    (void)mgr;
}

static const struct zwlr_foreign_toplevel_manager_v1_listener mgr_listener = {
    .toplevel = mgr_toplevel,
    .finished = mgr_finished,
};

static void reg_global(
    void *data,
    struct wl_registry *reg,
    uint32_t name,
    const char *interface,
    uint32_t version
) {
    struct TestApp *app = data;
    if (strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
        uint32_t v = version < 3 ? version : 3;
        app->manager = wl_registry_bind(
            reg, name, &zwlr_foreign_toplevel_manager_v1_interface, v
        );
        zwlr_foreign_toplevel_manager_v1_add_listener(app->manager, &mgr_listener, app);
    } else if (strcmp(interface, wl_seat_interface.name) == 0 && app->seat == NULL) {
        app->seat = wl_registry_bind(reg, name, &wl_seat_interface, 1);
    }
}

static void reg_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data;
    (void)reg;
    (void)name;
}

static const struct wl_registry_listener reg_listener = {
    .global = reg_global,
    .global_remove = reg_global_remove,
};

static struct TestToplevel *find_toplevel_by_app_id(struct TestApp *app, const char *app_id) {
    for (struct TestToplevel *t = app->toplevels; t != NULL; t = t->next) {
        if (!t->closed && t->app_id != NULL && strcmp(t->app_id, app_id) == 0) {
            return t;
        }
    }
    return NULL;
}

static bool send_fifo(const char *fifo_path, const char *cmd) {
    int fd = open(fifo_path, O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        fprintf(stderr, "xwayland_scale_test: falha ao abrir fifo '%s': %s\n", fifo_path, strerror(errno));
        return false;
    }
    size_t len = strlen(cmd);
    ssize_t wr = write(fd, cmd, len);
    close(fd);
    return wr == (ssize_t)len;
}

static void pump_wayland(struct TestApp *app, int ms) {
    uint64_t end = monotonic_ms() + (uint64_t)ms;
    while (monotonic_ms() < end) {
        wl_display_dispatch_pending(app->display);
        wl_display_flush(app->display);
        struct pollfd pfd = {
            .fd = wl_display_get_fd(app->display),
            .events = POLLIN,
        };
        if (poll(&pfd, 1, 20) > 0 && (pfd.revents & POLLIN) != 0) {
            wl_display_dispatch(app->display);
        }
    }
}

static void paint_window(
    xcb_connection_t *conn,
    xcb_window_t win,
    uint32_t color,
    uint16_t w,
    uint16_t h
) {
    xcb_gcontext_t gc = xcb_generate_id(conn);
    uint32_t values[1] = {color};
    xcb_create_gc(conn, gc, win, XCB_GC_FOREGROUND, values);
    xcb_rectangle_t rect = {0, 0, w, h};
    xcb_poly_fill_rectangle(conn, win, gc, 1, &rect);
    xcb_free_gc(conn, gc);
}

static xcb_window_t create_x11_window(
    xcb_connection_t *conn,
    xcb_screen_t *screen,
    int16_t x,
    int16_t y,
    uint16_t w,
    uint16_t h,
    const char *wm_class,
    const char *title,
    bool override_redirect
) {
    xcb_window_t win = xcb_generate_id(conn);
    uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK;
    uint32_t vals[3] = {
        screen->white_pixel,
        override_redirect ? 1u : 0u,
        XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY |
            XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE |
            XCB_EVENT_MASK_POINTER_MOTION,
    };
    xcb_create_window(
        conn,
        XCB_COPY_FROM_PARENT,
        win,
        screen->root,
        x,
        y,
        w,
        h,
        0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT,
        screen->root_visual,
        mask,
        vals
    );
    if (wm_class != NULL) {
        size_t len = strlen(wm_class);
        size_t total = len * 2 + 2;
        char *buf = malloc(total);
        memcpy(buf, wm_class, len + 1);
        memcpy(buf + len + 1, wm_class, len + 1);
        xcb_change_property(
            conn,
            XCB_PROP_MODE_REPLACE,
            win,
            XCB_ATOM_WM_CLASS,
            XCB_ATOM_STRING,
            8,
            (uint32_t)total,
            buf
        );
        free(buf);
    }
    if (title != NULL) {
        xcb_change_property(
            conn,
            XCB_PROP_MODE_REPLACE,
            win,
            XCB_ATOM_WM_NAME,
            XCB_ATOM_STRING,
            8,
            (uint32_t)strlen(title),
            title
        );
    }
    xcb_map_window(conn, win);
    paint_window(conn, win, override_redirect ? 0x00FFD030u : 0x002874F0u, w, h);
    xcb_flush(conn);
    return win;
}

static void drain_xcb(xcb_connection_t *conn) {
    xcb_generic_event_t *ev = NULL;
    while ((ev = xcb_poll_for_event(conn)) != NULL) {
        free(ev);
    }
}

static bool get_x11_window_root_rect(
    xcb_connection_t *conn,
    xcb_screen_t *screen,
    xcb_window_t win,
    int *out_x,
    int *out_y,
    int *out_w,
    int *out_h
) {
    xcb_get_geometry_cookie_t gc = xcb_get_geometry(conn, win);
    xcb_translate_coordinates_cookie_t tc =
        xcb_translate_coordinates(conn, win, screen->root, 0, 0);
    xcb_get_geometry_reply_t *gr = xcb_get_geometry_reply(conn, gc, NULL);
    xcb_translate_coordinates_reply_t *tr = xcb_translate_coordinates_reply(conn, tc, NULL);
    if (gr == NULL || tr == NULL) {
        free(gr);
        free(tr);
        return false;
    }
    if (out_x != NULL) *out_x = tr->dst_x;
    if (out_y != NULL) *out_y = tr->dst_y;
    if (out_w != NULL) *out_w = gr->width;
    if (out_h != NULL) *out_h = gr->height;
    free(gr);
    free(tr);
    return true;
}

static bool wait_button_press(
    struct TestApp *app,
    xcb_connection_t *conn,
    xcb_window_t target_win,
    int *out_x,
    int *out_y,
    int timeout_ms
) {
    uint64_t deadline = monotonic_ms() + (uint64_t)timeout_ms;
    while (monotonic_ms() < deadline) {
        wl_display_dispatch_pending(app->display);
        wl_display_flush(app->display);
        xcb_generic_event_t *ev = NULL;
        while ((ev = xcb_poll_for_event(conn)) != NULL) {
            uint8_t type = ev->response_type & ~0x80;
            if (type == XCB_BUTTON_PRESS) {
                xcb_button_press_event_t *bp = (xcb_button_press_event_t *)ev;
                if (bp->event == target_win) {
                    *out_x = bp->event_x;
                    *out_y = bp->event_y;
                    free(ev);
                    return true;
                }
            }
            free(ev);
        }
        msleep(15);
    }
    return false;
}

static bool click_and_verify(
    struct TestApp *app,
    xcb_connection_t *conn,
    xcb_window_t win,
    const char *fifo_path,
    int layout_x,
    int layout_y,
    int expected_x11_x,
    int expected_x11_y,
    const char *label
) {
    drain_xcb(conn);
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "click_cursor %d %d\n", layout_x, layout_y);
    if (!send_fifo(fifo_path, cmd)) {
        return false;
    }
    int got_x = -9999;
    int got_y = -9999;
    if (!wait_button_press(app, conn, win, &got_x, &got_y, 2000)) {
        fprintf(
            stderr,
            "xwayland_scale_test: timeout aguardando ButtonPress (%s) layout=(%d,%d)\n",
            label,
            layout_x,
            layout_y
        );
        return false;
    }
    if (abs(got_x - expected_x11_x) > 3 || abs(got_y - expected_x11_y) > 3) {
        fprintf(
            stderr,
            "xwayland_scale_test: coords divergentes (%s): esperado (%d,%d), obtido (%d,%d) para layout (%d,%d)\n",
            label,
            expected_x11_x,
            expected_x11_y,
            got_x,
            got_y,
            layout_x,
            layout_y
        );
        return false;
    }
    printf(
        "[xwayland_scale_test] PASS %s: layout=(%d,%d) -> x11=(%d,%d) (esperado %d,%d)\n",
        label,
        layout_x,
        layout_y,
        got_x,
        got_y,
        expected_x11_x,
        expected_x11_y
    );
    return true;
}

static bool assert_inside_logical_workarea(
    int sx,
    int sy,
    int sw,
    int sh,
    double vs,
    int log_w,
    int log_h,
    const char *label
) {
    int lx = (int)lround((double)sx * vs);
    int ly = (int)lround((double)sy * vs);
    int lw = (int)lround((double)sw * vs);
    int lh = (int)lround((double)sh * vs);
    if (lx < 0 || ly < 0 || lx + lw > log_w || ly + lh > log_h) {
        fprintf(
            stderr,
            "xwayland_scale_test: (%s) janela escapou da area util logica (%dx%d): layout=(%d,%d %dx%d) X11=(%d,%d %dx%d) vs=%.3f\n",
            label,
            log_w,
            log_h,
            lx,
            ly,
            lw,
            lh,
            sx,
            sy,
            sw,
            sh,
            vs
        );
        return false;
    }
    printf(
        "[xwayland_scale_test] PASS %s: layout=(%d,%d %dx%d) contido em 0..%dx%d (X11=%d,%d %dx%d vs=%.3f)\n",
        label,
        lx,
        ly,
        lw,
        lh,
        log_w,
        log_h,
        sx,
        sy,
        sw,
        sh,
        vs
    );
    return true;
}

static int run_hidpi_suite(
    struct TestApp *app,
    xcb_connection_t *conn,
    xcb_screen_t *screen,
    const char *fifo_path,
    int output_scale_pct
) {
    double out_scale = (double)output_scale_pct / 100.0;
    int phys_w = (int)screen->width_in_pixels;
    int phys_h = (int)screen->height_in_pixels;
    int log_w = (int)lround((double)phys_w / out_scale);
    int log_h = (int)lround((double)phys_h / out_scale);
    printf(
        "[xwayland_scale_test] HiDPI suite: output_scale=%d%% phys=%dx%d log=%dx%d\n",
        output_scale_pct,
        phys_w,
        phys_h,
        log_w,
        log_h
    );

    uint16_t win_w = (log_w >= 480) ? 400u : (uint16_t)((log_w * 5) / 10);
    uint16_t win_h = (log_h >= 360) ? 300u : (uint16_t)((log_h * 5) / 10);
    if (win_w < 160u) win_w = 160u;
    if (win_h < 120u) win_h = 120u;
    int click_in_x = (int)lround((double)win_w * 0.65);
    int click_in_y = (int)lround((double)win_h * 0.60);

    if (!send_fifo(fifo_path, "xw_default_scale 0\n") ||
        !send_fifo(fifo_path, "xw_rule_set class steam 150\n") ||
        !send_fifo(fifo_path, "xw_rule_set class steam_app_* 100\n")) {
        return 1;
    }
    pump_wayland(app, 120);

    /* (a1) Steam 150% on 200% output -> logical_factor = 0.75 (sem dupla escala) */
    double vs_150 = 1.5 / out_scale;
    xcb_window_t win_steam = create_x11_window(
        conn, screen, 0, 0, win_w, win_h, "steam", "Steam HiDPI Test", false
    );
    pump_wayland(app, 200);

    int sx = 0, sy = 0, sw = 0, sh = 0;
    if (!get_x11_window_root_rect(conn, screen, win_steam, &sx, &sy, &sw, &sh)) {
        return 1;
    }
    if (!click_and_verify(
            app,
            conn,
            win_steam,
            fifo_path,
            (int)lround((double)(sx + click_in_x) * vs_150),
            (int)lround((double)(sy + click_in_y) * vs_150),
            click_in_x,
            click_in_y,
            "hidpi_steam_150"
        )) {
        return 1;
    }

    /* OR popup inherits steam 150% -> vs = 0.75 */
    xcb_window_t win_popup = create_x11_window(
        conn, screen, (int16_t)(sx + 30), (int16_t)(sy + 40), 160, 120, NULL, NULL, true
    );
    pump_wayland(app, 150);
    if (!click_and_verify(
            app,
            conn,
            win_popup,
            fifo_path,
            (int)lround((double)(sx + 30 + 100) * vs_150),
            (int)lround((double)(sy + 40 + 70) * vs_150),
            100,
            70,
            "hidpi_popup_150"
        )) {
        return 1;
    }
    xcb_destroy_window(conn, win_popup);
    xcb_flush(conn);
    pump_wayland(app, 100);

    /* Maximize Steam at 150% -> X11 must be ~ phys * (100/150) (e.g. ~1707x960 at 2560x1440) */
    struct TestToplevel *tl_steam = find_toplevel_by_app_id(app, "steam");
    if (tl_steam == NULL || tl_steam->handle == NULL) {
        fprintf(stderr, "xwayland_scale_test: handle 'steam' nao encontrado em HiDPI.\n");
        return 1;
    }
    zwlr_foreign_toplevel_handle_v1_set_maximized(tl_steam->handle);
    wl_display_flush(app->display);
    pump_wayland(app, 250);
    if (!get_x11_window_root_rect(conn, screen, win_steam, &sx, &sy, &sw, &sh)) {
        return 1;
    }
    int exp_max_w_150 = (int)lround((double)phys_w * 100.0 / 150.0);
    int exp_max_h_150 = (int)lround((double)phys_h * 100.0 / 150.0);
    if (abs(sw - exp_max_w_150) > 8 || abs(sh - exp_max_h_150) > 8) {
        fprintf(
            stderr,
            "xwayland_scale_test: HiDPI steam_150 maximizado esperado ~%dx%d, obtido %dx%d\n",
            exp_max_w_150,
            exp_max_h_150,
            sw,
            sh
        );
        return 1;
    }
    int mx = sw / 2;
    int my = sh / 2;
    if (!click_and_verify(
            app,
            conn,
            win_steam,
            fifo_path,
            (int)lround((double)(sx + mx) * vs_150),
            (int)lround((double)(sy + my) * vs_150),
            mx,
            my,
            "hidpi_steam_max_150"
        )) {
        return 1;
    }

    /* (a2) Live rescale maximized Steam 150% -> 200% (logical_factor = 1.0, ~log_w x log_h) */
    if (!send_fifo(fifo_path, "xw_rule_set class steam 200\n")) {
        return 1;
    }
    pump_wayland(app, 220);
    if (!get_x11_window_root_rect(conn, screen, win_steam, &sx, &sy, &sw, &sh)) {
        return 1;
    }
    double vs_200 = 2.0 / out_scale;
    int exp_max_w_200 = (int)lround((double)phys_w * 100.0 / 200.0);
    int exp_max_h_200 = (int)lround((double)phys_h * 100.0 / 200.0);
    if (abs(sw - exp_max_w_200) > 8 || abs(sh - exp_max_h_200) > 8) {
        fprintf(
            stderr,
            "xwayland_scale_test: HiDPI steam_200 maximizado esperado ~%dx%d, obtido %dx%d\n",
            exp_max_w_200,
            exp_max_h_200,
            sw,
            sh
        );
        return 1;
    }
    mx = sw / 2;
    my = sh / 2;
    if (!click_and_verify(
            app,
            conn,
            win_steam,
            fifo_path,
            (int)lround((double)(sx + mx) * vs_200),
            (int)lround((double)(sy + my) * vs_200),
            mx,
            my,
            "hidpi_steam_max_200"
        )) {
        return 1;
    }

    xcb_destroy_window(conn, win_steam);
    xcb_flush(conn);
    pump_wayland(app, 120);

    /* (b) Physical coordinate initial request (x=1100, y=500) must map inside logical work area */
    const char *pos_classes[2] = {"steam", "steam_auto"};
    const char *pos_labels[2] = {"hidpi_pos_200", "hidpi_pos_auto"};
    for (int i = 0; i < 2; ++i) {
        xcb_window_t wpos = create_x11_window(
            conn, screen, 1100, 500, win_w, win_h, pos_classes[i], "Steam Pos Test", false
        );
        pump_wayland(app, 200);
        if (!get_x11_window_root_rect(conn, screen, wpos, &sx, &sy, &sw, &sh)) {
            return 1;
        }
        if (!assert_inside_logical_workarea(sx, sy, sw, sh, 1.0, log_w, log_h, pos_labels[i])) {
            return 1;
        }
        int expected_lx = (int)lround(1100.0 / out_scale);
        int expected_ly = (int)lround(500.0 / out_scale);
        if (expected_lx + (int)win_w <= log_w && expected_ly + (int)win_h <= log_h) {
            if (abs(sx - expected_lx) > 6 || abs(sy - expected_ly) > 6) {
                fprintf(
                    stderr,
                    "xwayland_scale_test: (%s) esperado proximo de (%d,%d), obtido (%d,%d)\n",
                    pos_labels[i],
                    expected_lx,
                    expected_ly,
                    sx,
                    sy
                );
                return 1;
            }
        }
        if (!click_and_verify(
                app,
                conn,
                wpos,
                fifo_path,
                sx + click_in_x,
                sy + click_in_y,
                click_in_x,
                click_in_y,
                pos_labels[i]
            )) {
            return 1;
        }

        /* Also attempt out-of-bounds ConfigureRequest near physical bottom-right */
        uint32_t cfg_vals[2] = {(uint32_t)(phys_w - 80), (uint32_t)(phys_h - 80)};
        xcb_configure_window(
            conn, wpos, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, cfg_vals
        );
        xcb_flush(conn);
        pump_wayland(app, 180);
        if (!get_x11_window_root_rect(conn, screen, wpos, &sx, &sy, &sw, &sh)) {
            return 1;
        }
        if (!assert_inside_logical_workarea(sx, sy, sw, sh, 1.0, log_w, log_h, "hidpi_cfg_clamp")) {
            return 1;
        }
        if (!click_and_verify(
                app,
                conn,
                wpos,
                fifo_path,
                sx + click_in_x,
                sy + click_in_y,
                click_in_x,
                click_in_y,
                "hidpi_cfg_clamp_click"
            )) {
            return 1;
        }

        xcb_destroy_window(conn, wpos);
        xcb_flush(conn);
        pump_wayland(app, 100);
    }

    /* (c) Rule 100% preserves 1:1 physical pixels on scaled 200% output */
    double vs_100 = 1.0 / out_scale;
    xcb_window_t win_game = create_x11_window(
        conn, screen, 0, 0, win_w, win_h, "steam_app_1091500", "Cyberpunk HiDPI", false
    );
    pump_wayland(app, 200);
    if (!get_x11_window_root_rect(conn, screen, win_game, &sx, &sy, &sw, &sh)) {
        return 1;
    }
    if (!click_and_verify(
            app,
            conn,
            win_game,
            fifo_path,
            (int)lround((double)(sx + click_in_x) * vs_100),
            (int)lround((double)(sy + click_in_y) * vs_100),
            click_in_x,
            click_in_y,
            "hidpi_game_100"
        )) {
        return 1;
    }

    struct TestToplevel *tl_game = find_toplevel_by_app_id(app, "steam_app_1091500");
    if (tl_game == NULL || tl_game->handle == NULL) {
        fprintf(stderr, "xwayland_scale_test: handle 'steam_app_1091500' nao encontrado em HiDPI.\n");
        return 1;
    }
    zwlr_foreign_toplevel_handle_v1_set_maximized(tl_game->handle);
    wl_display_flush(app->display);
    pump_wayland(app, 250);
    if (!get_x11_window_root_rect(conn, screen, win_game, &sx, &sy, &sw, &sh)) {
        return 1;
    }
    if (abs(sw - phys_w) > 8 || abs(sh - phys_h) > 8) {
        fprintf(
            stderr,
            "xwayland_scale_test: HiDPI game_100 maximizado esperado ~%dx%d (1:1 fisico), obtido %dx%d\n",
            phys_w,
            phys_h,
            sw,
            sh
        );
        return 1;
    }
    mx = sw / 2;
    my = sh / 2;
    if (!click_and_verify(
            app,
            conn,
            win_game,
            fifo_path,
            (int)lround((double)(sx + mx) * vs_100),
            (int)lround((double)(sy + my) * vs_100),
            mx,
            my,
            "hidpi_game_max_100"
        )) {
        return 1;
    }

    xcb_destroy_window(conn, win_game);
    xcb_flush(conn);
    pump_wayland(app, 120);

    /* (d) Repeated dock switches (including rapid mid-animation interruption) preserve XWayland logical_factor */
    if (app->seat == NULL) {
        fprintf(stderr, "xwayland_scale_test: wl_seat ausente para testar activate.\n");
        return 1;
    }
    if (!send_fifo(fifo_path, "xw_rule_set class steam 150\n")) {
        return 1;
    }
    pump_wayland(app, 100);

    xcb_window_t w_sw_game = create_x11_window(
        conn, screen, 0, 0, win_w, win_h, "steam_app_1091500", "Switch Game", false
    );
    pump_wayland(app, 160);
    xcb_window_t w_sw_steam = create_x11_window(
        conn, screen, 0, 0, win_w, win_h, "steam", "Switch Steam", false
    );
    pump_wayland(app, 200);

    struct TestToplevel *tl_sw_g = find_toplevel_by_app_id(app, "steam_app_1091500");
    struct TestToplevel *tl_sw_s = find_toplevel_by_app_id(app, "steam");
    if (tl_sw_g == NULL || tl_sw_s == NULL || tl_sw_g->handle == NULL || tl_sw_s->handle == NULL) {
        fprintf(stderr, "xwayland_scale_test: handles ausentes no subteste (d).\n");
        return 1;
    }

    zwlr_foreign_toplevel_handle_v1_activate(tl_sw_g->handle, app->seat);
    wl_display_flush(app->display);
    pump_wayland(app, 80);
    zwlr_foreign_toplevel_handle_v1_activate(tl_sw_s->handle, app->seat);
    wl_display_flush(app->display);
    pump_wayland(app, 80);
    zwlr_foreign_toplevel_handle_v1_activate(tl_sw_g->handle, app->seat);
    wl_display_flush(app->display);
    pump_wayland(app, 380);

    if (!get_x11_window_root_rect(conn, screen, w_sw_game, &sx, &sy, &sw, &sh)) {
        return 1;
    }
    if (!click_and_verify(
            app,
            conn,
            w_sw_game,
            fifo_path,
            (int)lround((double)(sx + click_in_x) * vs_100),
            (int)lround((double)(sy + click_in_y) * vs_100),
            click_in_x,
            click_in_y,
            "hidpi_switch_game_100"
        )) {
        return 1;
    }

    zwlr_foreign_toplevel_handle_v1_activate(tl_sw_s->handle, app->seat);
    wl_display_flush(app->display);
    pump_wayland(app, 380);

    if (!get_x11_window_root_rect(conn, screen, w_sw_steam, &sx, &sy, &sw, &sh)) {
        return 1;
    }
    if (!click_and_verify(
            app,
            conn,
            w_sw_steam,
            fifo_path,
            (int)lround((double)(sx + click_in_x) * vs_150),
            (int)lround((double)(sy + click_in_y) * vs_150),
            click_in_x,
            click_in_y,
            "hidpi_switch_steam_150"
        )) {
        return 1;
    }

    xcb_destroy_window(conn, w_sw_steam);
    xcb_destroy_window(conn, w_sw_game);
    xcb_flush(conn);
    pump_wayland(app, 100);
    return 0;
}

int main(int argc, char **argv) {
    const char *fifo_path = getenv("AGILDO_CONTROL_FIFO");
    int output_scale_pct = 100;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (strcmp(argv[i], "--fifo") == 0) {
            fifo_path = argv[i + 1];
        } else if (strcmp(argv[i], "--output-scale") == 0) {
            output_scale_pct = atoi(argv[i + 1]);
            if (output_scale_pct < 100) {
                output_scale_pct = 100;
            }
        }
    }
    if (fifo_path == NULL || fifo_path[0] == '\0') {
        fprintf(stderr, "xwayland_scale_test: informe --fifo <caminho>.\n");
        return 1;
    }

    struct TestApp app = {0};
    app.display = wl_display_connect(NULL);
    if (app.display == NULL) {
        fprintf(stderr, "xwayland_scale_test: falha wl_display_connect.\n");
        return 1;
    }
    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &reg_listener, &app);
    wl_display_roundtrip(app.display);
    wl_display_roundtrip(app.display);

    int screen_num = 0;
    xcb_connection_t *conn = xcb_connect(NULL, &screen_num);
    if (conn == NULL || xcb_connection_has_error(conn) != 0) {
        fprintf(stderr, "xwayland_scale_test: falha xcb_connect.\n");
        wl_display_disconnect(app.display);
        return 1;
    }
    xcb_screen_t *screen = xcb_setup_roots_iterator(xcb_get_setup(conn)).data;

    if (output_scale_pct > 100) {
        int rc = run_hidpi_suite(&app, conn, screen, fifo_path, output_scale_pct);
        xcb_disconnect(conn);
        wl_display_disconnect(app.display);
        return rc;
    }

    /* 1. Configure default scale and per-app rules dynamically */
    if (!send_fifo(fifo_path, "xw_default_scale 125\n") ||
        !send_fifo(fifo_path, "xw_rule_set class steam 150\n") ||
        !send_fifo(fifo_path, "xw_rule_set class steam_app_* 100\n")) {
        return 1;
    }
    pump_wayland(&app, 120);

    /* 2. Create Steam window (400x300 X11 -> 600x450 layout at 150%) */
    xcb_window_t win_steam = create_x11_window(
        conn, screen, 0, 0, 400, 300, "steam", "Steam Scale Test", false
    );
    pump_wayland(&app, 180);

    int sx = 0, sy = 0, sw = 0, sh = 0;
    if (!get_x11_window_root_rect(conn, screen, win_steam, &sx, &sy, &sw, &sh)) {
        fprintf(stderr, "xwayland_scale_test: falha geometry win_steam.\n");
        return 1;
    }

    int click_lx = (int)lround((double)(sx + 260) * 1.5);
    int click_ly = (int)lround((double)(sy + 180) * 1.5);
    if (!click_and_verify(&app, conn, win_steam, fifo_path, click_lx, click_ly, 260, 180, "steam_150")) {
        return 1;
    }

    /* 3. Override-redirect popup belonging to same app at 150% */
    xcb_window_t win_popup = create_x11_window(
        conn, screen, (int16_t)(sx + 40), (int16_t)(sy + 50), 160, 120, NULL, NULL, true
    );
    pump_wayland(&app, 150);
    int pop_lx = (int)lround((double)(sx + 40 + 110) * 1.5);
    int pop_ly = (int)lround((double)(sy + 50 + 80) * 1.5);
    if (!click_and_verify(&app, conn, win_popup, fifo_path, pop_lx, pop_ly, 110, 80, "popup_150")) {
        return 1;
    }
    xcb_destroy_window(conn, win_popup);
    xcb_flush(conn);
    pump_wayland(&app, 100);

    /* 4. Live rescale Steam 150% -> 200% */
    if (!send_fifo(fifo_path, "xw_rule_set class steam 200\n")) {
        return 1;
    }
    pump_wayland(&app, 200);
    if (!get_x11_window_root_rect(conn, screen, win_steam, &sx, &sy, &sw, &sh)) {
        return 1;
    }
    click_lx = (int)lround((double)(sx + 260) * 2.0);
    click_ly = (int)lround((double)(sy + 180) * 2.0);
    if (!click_and_verify(&app, conn, win_steam, fifo_path, click_lx, click_ly, 260, 180, "steam_200_live")) {
        return 1;
    }

    /* 5. Maximize Steam at 200% (1280x720@1.0 workarea -> ~640x360 in X11) */
    struct TestToplevel *tl_steam = find_toplevel_by_app_id(&app, "steam");
    if (tl_steam == NULL || tl_steam->handle == NULL) {
        fprintf(stderr, "xwayland_scale_test: foreign handle 'steam' nao encontrado.\n");
        return 1;
    }
    zwlr_foreign_toplevel_handle_v1_set_maximized(tl_steam->handle);
    wl_display_flush(app.display);
    pump_wayland(&app, 250);
    if (!get_x11_window_root_rect(conn, screen, win_steam, &sx, &sy, &sw, &sh)) {
        return 1;
    }
    if (abs(sw - 640) > 8 || abs(sh - 360) > 8) {
        fprintf(
            stderr,
            "xwayland_scale_test: tamanho maximizado esperado ~640x360 em 200%%, obtido %dx%d\n",
            sw,
            sh
        );
        return 1;
    }
    printf("[xwayland_scale_test] PASS steam_maximize_200: X11=%dx%d (~640x360)\n", sw, sh);

    xcb_destroy_window(conn, win_steam);
    xcb_flush(conn);
    pump_wayland(&app, 120);

    /* 6. Wildcard game window steam_app_1091500 matches 100%, NOT steam 200% */
    xcb_window_t win_game = create_x11_window(
        conn, screen, 0, 0, 400, 300, "steam_app_1091500", "Cyberpunk 2077", false
    );
    pump_wayland(&app, 180);
    if (!get_x11_window_root_rect(conn, screen, win_game, &sx, &sy, &sw, &sh)) {
        return 1;
    }
    if (!click_and_verify(
            &app, conn, win_game, fifo_path, sx + 260, sy + 180, 260, 180, "game_wildcard_100"
        )) {
        return 1;
    }

    xcb_destroy_window(conn, win_game);
    xcb_flush(conn);
    pump_wayland(&app, 100);

    xcb_disconnect(conn);
    wl_display_disconnect(app.display);
    return 0;
}
