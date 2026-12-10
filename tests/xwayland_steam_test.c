#define _POSIX_C_SOURCE 200809L

#include "agildo-shell-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"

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
#include <xcb/xcb.h>
#include <xcb/xcb_icccm.h>

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

struct TestToplevel {
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    char *title;
    char *app_id;
    bool maximized;
    bool minimized;
    bool activated;
    bool closed;
    uint32_t done_seq;
    struct TestToplevel *next;
};

struct TestApp {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_seat *seat;
    struct zwlr_foreign_toplevel_manager_v1 *manager;
    struct agildo_shell_v1 *agildo_shell;
    struct TestToplevel *toplevels;

    uint32_t focused_id;
    char *focused_app_id;
    uint32_t focused_seq;

    uint32_t thumb_seq;
    uint32_t last_thumb_id;
    char *last_thumb_app_id;
    uint32_t last_thumb_w;
    uint32_t last_thumb_h;
    bool last_thumb_nonblack;
};

static void toplevel_handle_title(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    const char *title
) {
    (void)handle;
    struct TestToplevel *t = data;
    free(t->title);
    t->title = strdup(title ? title : "");
}

static void toplevel_handle_app_id(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    const char *app_id
) {
    (void)handle;
    struct TestToplevel *t = data;
    free(t->app_id);
    t->app_id = strdup(app_id ? app_id : "");
}

static void toplevel_handle_output_enter(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct wl_output *output
) {
    (void)data;
    (void)handle;
    (void)output;
}

static void toplevel_handle_output_leave(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct wl_output *output
) {
    (void)data;
    (void)handle;
    (void)output;
}

static void toplevel_handle_state(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct wl_array *state
) {
    (void)handle;
    struct TestToplevel *t = data;
    t->maximized = false;
    t->minimized = false;
    t->activated = false;

    uint32_t *entry = NULL;
    wl_array_for_each(entry, state) {
        switch (*entry) {
        case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED:
            t->maximized = true;
            break;
        case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED:
            t->minimized = true;
            break;
        case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED:
            t->activated = true;
            break;
        default:
            break;
        }
    }
}

static void toplevel_handle_done(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle
) {
    (void)handle;
    struct TestToplevel *t = data;
    t->done_seq++;
}

static void toplevel_handle_closed(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle
) {
    (void)handle;
    struct TestToplevel *t = data;
    t->closed = true;
}

static void toplevel_handle_parent(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct zwlr_foreign_toplevel_handle_v1 *parent
) {
    (void)data;
    (void)handle;
    (void)parent;
}

static const struct zwlr_foreign_toplevel_handle_v1_listener toplevel_listener = {
    .title = toplevel_handle_title,
    .app_id = toplevel_handle_app_id,
    .output_enter = toplevel_handle_output_enter,
    .output_leave = toplevel_handle_output_leave,
    .state = toplevel_handle_state,
    .done = toplevel_handle_done,
    .closed = toplevel_handle_closed,
    .parent = toplevel_handle_parent,
};

static void manager_handle_toplevel(
    void *data,
    struct zwlr_foreign_toplevel_manager_v1 *manager,
    struct zwlr_foreign_toplevel_handle_v1 *handle
) {
    (void)manager;
    struct TestApp *app = data;
    struct TestToplevel *t = calloc(1, sizeof(*t));
    if (t == NULL) {
        exit(1);
    }
    t->handle = handle;
    t->title = strdup("");
    t->app_id = strdup("");
    t->next = app->toplevels;
    app->toplevels = t;
    zwlr_foreign_toplevel_handle_v1_add_listener(handle, &toplevel_listener, t);
}

static void manager_handle_finished(
    void *data,
    struct zwlr_foreign_toplevel_manager_v1 *manager
) {
    (void)data;
    (void)manager;
}

static const struct zwlr_foreign_toplevel_manager_v1_listener manager_listener = {
    .toplevel = manager_handle_toplevel,
    .finished = manager_handle_finished,
};

static void shell_dock_occlusion_changed(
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

static void shell_focused_toplevel_changed(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t id,
    const char *app_id,
    const char *title,
    uint32_t pid,
    uint32_t maximized,
    uint32_t fullscreen
) {
    (void)shell;
    (void)title;
    (void)pid;
    (void)maximized;
    (void)fullscreen;
    struct TestApp *app = data;
    app->focused_id = id;
    free(app->focused_app_id);
    app->focused_app_id = strdup(app_id ? app_id : "");
    app->focused_seq++;
}

static void shell_toplevel_thumbnail_frame(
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
    (void)shell;
    (void)title;
    (void)format;
    struct TestApp *app = data;
    bool non_black = false;
    if (fd >= 0 && width > 0 && height > 0 && stride >= width * 4u) {
        size_t bytes = (size_t)stride * (size_t)height;
        const uint8_t *px = mmap(NULL, bytes, PROT_READ, MAP_SHARED, fd, 0);
        if (px != MAP_FAILED) {
            uint32_t sy = height / 2u;
            uint32_t sx = width / 2u;
            const uint8_t *p = px + (size_t)sy * stride + (size_t)sx * 4u;
            if ((uint32_t)p[0] + (uint32_t)p[1] + (uint32_t)p[2] > 9u) {
                non_black = true;
            }
            munmap((void *)px, bytes);
        }
    }
    if (fd >= 0) {
        close(fd);
    }

    if (app_id != NULL && strcmp(app_id, "steam") == 0) {
        app->thumb_seq++;
        app->last_thumb_id = id;
        free(app->last_thumb_app_id);
        app->last_thumb_app_id = strdup(app_id);
        app->last_thumb_w = width;
        app->last_thumb_h = height;
        app->last_thumb_nonblack = non_black;
    }
}

static void shell_dismiss_popups(void *data, struct agildo_shell_v1 *shell, uint32_t reason) {
    (void)data;
    (void)shell;
    (void)reason;
}

static void shell_compositor_settings(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t scale_percent,
    uint32_t minimize_effect
) {
    (void)data;
    (void)shell;
    (void)scale_percent;
    (void)minimize_effect;
}

static void shell_topbar_reveal_changed(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t revealed
) {
    (void)data;
    (void)shell;
    (void)revealed;
}

static void shell_wallpaper_changed(
    void *data,
    struct agildo_shell_v1 *shell,
    const char *path
) {
    (void)data;
    (void)shell;
    (void)path;
}

static void shell_cursor_config_changed(
    void *data,
    struct agildo_shell_v1 *shell,
    const char *theme,
    uint32_t size
) {
    (void)data;
    (void)shell;
    (void)theme;
    (void)size;
}

static void shell_pointer_config_changed(
    void *data,
    struct agildo_shell_v1 *shell,
    int32_t speed_percent,
    uint32_t accel_profile,
    uint32_t natural_scroll,
    uint32_t tap_to_click
) {
    (void)data;
    (void)shell;
    (void)speed_percent;
    (void)accel_profile;
    (void)natural_scroll;
    (void)tap_to_click;
}

static void shell_keyboard_config_changed(
    void *data,
    struct agildo_shell_v1 *shell,
    const char *layout,
    const char *variant,
    uint32_t repeat_rate,
    uint32_t repeat_delay
) {
    (void)data;
    (void)shell;
    (void)layout;
    (void)variant;
    (void)repeat_rate;
    (void)repeat_delay;
}

static void shell_toplevel_foreign_mapping(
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
    .dock_occlusion_changed = shell_dock_occlusion_changed,
    .focused_toplevel_changed = shell_focused_toplevel_changed,
    .toplevel_thumbnail_frame = shell_toplevel_thumbnail_frame,
    .dismiss_popups = shell_dismiss_popups,
    .compositor_settings = shell_compositor_settings,
    .topbar_reveal_changed = shell_topbar_reveal_changed,
    .wallpaper_changed = shell_wallpaper_changed,
    .cursor_config_changed = shell_cursor_config_changed,
    .pointer_config_changed = shell_pointer_config_changed,
    .keyboard_config_changed = shell_keyboard_config_changed,
    .toplevel_foreign_mapping = shell_toplevel_foreign_mapping,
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
    } else if (strcmp(interface, wl_seat_interface.name) == 0) {
        app->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
    } else if (strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
        uint32_t v = version < 3 ? version : 3;
        app->manager =
            wl_registry_bind(registry, name, &zwlr_foreign_toplevel_manager_v1_interface, v);
        zwlr_foreign_toplevel_manager_v1_add_listener(app->manager, &manager_listener, app);
    } else if (strcmp(interface, agildo_shell_v1_interface.name) == 0) {
        uint32_t v = version < 8 ? version : 8;
        app->agildo_shell = wl_registry_bind(registry, name, &agildo_shell_v1_interface, v);
        agildo_shell_v1_add_listener(app->agildo_shell, &agildo_shell_listener, app);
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

static void dispatch_events(struct TestApp *app, xcb_connection_t *xconn, int timeout_ms) {
    if (xconn != NULL) {
        xcb_generic_event_t *ev = NULL;
        while ((ev = xcb_poll_for_event(xconn)) != NULL) {
            free(ev);
        }
        xcb_flush(xconn);
    }
    wl_display_dispatch_pending(app->display);
    wl_display_flush(app->display);

    struct pollfd pfd = {
        .fd = wl_display_get_fd(app->display),
        .events = POLLIN,
    };
    if (poll(&pfd, 1, timeout_ms) > 0) {
        wl_display_dispatch(app->display);
    } else {
        wl_display_dispatch_pending(app->display);
    }
}

static struct TestToplevel *find_steam_toplevel(struct TestApp *app, int *out_count) {
    int count = 0;
    struct TestToplevel *found = NULL;
    for (struct TestToplevel *t = app->toplevels; t != NULL; t = t->next) {
        if (t->closed) {
            continue;
        }
        if (t->app_id != NULL && strcmp(t->app_id, "steam") == 0) {
            count++;
            if (found == NULL) {
                found = t;
            }
        }
    }
    if (out_count != NULL) {
        *out_count = count;
    }
    return found;
}

static xcb_atom_t intern_atom(xcb_connection_t *conn, const char *name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, (uint16_t)strlen(name), name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(conn, cookie, NULL);
    xcb_atom_t atom = XCB_ATOM_NONE;
    if (reply != NULL) {
        atom = reply->atom;
        free(reply);
    }
    return atom;
}

static void paint_window(xcb_connection_t *conn, xcb_window_t win, uint32_t color, uint16_t w, uint16_t h) {
    xcb_gcontext_t gc = xcb_generate_id(conn);
    uint32_t values[1] = {color};
    xcb_create_gc(conn, gc, win, XCB_GC_FOREGROUND, values);
    xcb_rectangle_t rect = {0, 0, w, h};
    xcb_poly_fill_rectangle(conn, win, gc, 1, &rect);
    xcb_free_gc(conn, gc);
    xcb_flush(conn);
}

int main(void) {
    const char *x_disp = getenv("DISPLAY");
    if (x_disp == NULL || x_disp[0] == '\0') {
        fprintf(stderr, "DISPLAY nao definido para xwayland_steam_test\n");
        return 1;
    }

    struct TestApp app = {0};
    app.display = wl_display_connect(NULL);
    if (app.display == NULL) {
        fprintf(stderr, "Falha ao conectar no display Wayland\n");
        return 1;
    }
    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, &app);
    wl_display_roundtrip(app.display);
    wl_display_roundtrip(app.display);

    if (app.manager == NULL || app.agildo_shell == NULL || app.seat == NULL) {
        fprintf(stderr, "Globais necessarios ausentes (foreign_toplevel / agildo_shell / seat)\n");
        return 1;
    }

    int screen_num = 0;
    xcb_connection_t *xconn = xcb_connect(x_disp, &screen_num);
    if (xconn == NULL || xcb_connection_has_error(xconn)) {
        fprintf(stderr, "Falha ao conectar no XWayland DISPLAY=%s\n", x_disp);
        return 1;
    }
    const xcb_setup_t *setup = xcb_get_setup(xconn);
    xcb_screen_iterator_t sit = xcb_setup_roots_iterator(setup);
    for (int i = 0; i < screen_num; ++i) {
        xcb_screen_next(&sit);
    }
    xcb_screen_t *screen = sit.data;
    if (screen == NULL) {
        fprintf(stderr, "X11 screen nula\n");
        return 1;
    }

    /* Janela principal simulando Steam (instance=steamwebhelper, class=steam) */
    xcb_window_t steam_win = xcb_generate_id(xconn);
    uint32_t win_vals[2] = {0x002874F0u, XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY};
    xcb_create_window(
        xconn,
        XCB_COPY_FROM_PARENT,
        steam_win,
        screen->root,
        120,
        90,
        400,
        300,
        0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT,
        screen->root_visual,
        XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK,
        win_vals
    );
    const char wm_class[] = "steamwebhelper\0steam";
    xcb_change_property(
        xconn, XCB_PROP_MODE_REPLACE, steam_win, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8,
        (uint32_t)sizeof(wm_class), wm_class
    );
    const char wm_name[] = "Steam";
    xcb_change_property(
        xconn, XCB_PROP_MODE_REPLACE, steam_win, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8,
        (uint32_t)(sizeof(wm_name) - 1), wm_name
    );

    /* Popup override_redirect auxiliar da Steam (NAO deve virar toplevel na dock) */
    xcb_window_t or_win = xcb_generate_id(xconn);
    uint32_t or_vals[3] = {
        0x00FFD030u,
        1u,
        XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY,
    };
    xcb_create_window(
        xconn,
        XCB_COPY_FROM_PARENT,
        or_win,
        screen->root,
        160,
        140,
        120,
        80,
        0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT,
        screen->root_visual,
        XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK,
        or_vals
    );
    const char or_class[] = "steamwebhelper\0steam";
    xcb_change_property(
        xconn, XCB_PROP_MODE_REPLACE, or_win, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8,
        (uint32_t)sizeof(or_class), or_class
    );

    xcb_map_window(xconn, steam_win);
    xcb_flush(xconn);

    struct TestToplevel *steam_tl = NULL;
    uint64_t deadline = monotonic_ms() + 3000ULL;
    bool or_mapped = false;
    bool painted = false;
    while (monotonic_ms() < deadline) {
        if (xconn != NULL) {
            xcb_generic_event_t *ev = NULL;
            while ((ev = xcb_poll_for_event(xconn)) != NULL) {
                uint8_t etype = ev->response_type & ~0x80;
                if (etype == XCB_MAP_NOTIFY || etype == XCB_EXPOSE) {
                    paint_window(xconn, steam_win, 0x002874F0u, 400, 300);
                    painted = true;
                }
                free(ev);
            }
            if (!painted) {
                paint_window(xconn, steam_win, 0x002874F0u, 400, 300);
            }
        }
        dispatch_events(&app, xconn, 30);
        int count = 0;
        struct TestToplevel *cand = find_steam_toplevel(&app, &count);
        if (cand != NULL && !or_mapped) {
            or_mapped = true;
            xcb_map_window(xconn, or_win);
            paint_window(xconn, or_win, 0x00FFD030u, 120, 80);
            xcb_flush(xconn);
        }
        if (cand != NULL && count == 1 && cand->done_seq > 0 && cand->activated &&
            app.thumb_seq > 0 && app.last_thumb_nonblack) {
            steam_tl = cand;
            break;
        }
    }

    int final_count = 0;
    find_steam_toplevel(&app, &final_count);
    if (steam_tl == NULL || final_count != 1) {
        fprintf(
            stderr,
            "Falha ao mapear Steam unica ou receber thumbnail inicial (count=%d thumb_seq=%u nonblack=%d)\n",
            final_count,
            app.thumb_seq,
            app.last_thumb_nonblack ? 1 : 0
        );
        return 1;
    }

    uint32_t steam_focused_id = app.focused_id;
    uint32_t base_thumb_seq = app.thumb_seq;

    /* 1. Minimizar via WM_CHANGE_STATE (IconicState) disparado pela propria Steam */
    xcb_atom_t wm_change_state = intern_atom(xconn, "WM_CHANGE_STATE");
    if (wm_change_state == XCB_ATOM_NONE) {
        fprintf(stderr, "Falha ao resolver atom WM_CHANGE_STATE\n");
        return 1;
    }
    xcb_client_message_event_t cm = {0};
    cm.response_type = XCB_CLIENT_MESSAGE;
    cm.format = 32;
    cm.window = steam_win;
    cm.type = wm_change_state;
    cm.data.data32[0] = XCB_ICCCM_WM_STATE_ICONIC;
    xcb_send_event(
        xconn,
        0,
        screen->root,
        XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
        (const char *)&cm
    );
    xcb_flush(xconn);

    bool min1_ok = false;
    deadline = monotonic_ms() + 2500ULL;
    while (monotonic_ms() < deadline) {
        dispatch_events(&app, xconn, 30);
        if (steam_tl->minimized && !steam_tl->activated &&
            app.thumb_seq > base_thumb_seq && app.last_thumb_nonblack &&
            app.focused_id != steam_focused_id) {
            min1_ok = true;
            break;
        }
    }
    if (!min1_ok || steam_tl->closed) {
        fprintf(
            stderr,
            "Falha ao minimizar Steam via WM_CHANGE_STATE (min=%d act=%d closed=%d thumb=%u->%u nonblack=%d focus=%u)\n",
            steam_tl->minimized ? 1 : 0,
            steam_tl->activated ? 1 : 0,
            steam_tl->closed ? 1 : 0,
            base_thumb_seq,
            app.thumb_seq,
            app.last_thumb_nonblack ? 1 : 0,
            app.focused_id
        );
        return 1;
    }

    /* Aguarda conclusao da animacao de minimizar (~300ms) */
    deadline = monotonic_ms() + 450ULL;
    while (monotonic_ms() < deadline) {
        dispatch_events(&app, xconn, 30);
    }

    /* 2. Restaurar pela Dock via unset_minimized + activate */
    zwlr_foreign_toplevel_handle_v1_unset_minimized(steam_tl->handle);
    zwlr_foreign_toplevel_handle_v1_activate(steam_tl->handle, app.seat);
    wl_display_flush(app.display);

    bool rest1_ok = false;
    deadline = monotonic_ms() + 2500ULL;
    while (monotonic_ms() < deadline) {
        dispatch_events(&app, xconn, 30);
        if (!steam_tl->minimized && steam_tl->activated && app.focused_id == steam_focused_id) {
            rest1_ok = true;
            break;
        }
    }
    if (!rest1_ok) {
        fprintf(stderr, "Falha ao restaurar Steam apos WM_CHANGE_STATE\n");
        return 1;
    }

    deadline = monotonic_ms() + 450ULL;
    while (monotonic_ms() < deadline) {
        dispatch_events(&app, xconn, 30);
    }

    /* 3. Minimizar e restaurar pelo protocolo da Dock (foreign_toplevel) */
    uint32_t thumb_before_dock_min = app.thumb_seq;
    zwlr_foreign_toplevel_handle_v1_set_minimized(steam_tl->handle);
    wl_display_flush(app.display);

    bool min2_ok = false;
    deadline = monotonic_ms() + 2500ULL;
    while (monotonic_ms() < deadline) {
        dispatch_events(&app, xconn, 30);
        if (steam_tl->minimized && !steam_tl->activated &&
            app.thumb_seq > thumb_before_dock_min && app.last_thumb_nonblack) {
            min2_ok = true;
            break;
        }
    }
    if (!min2_ok) {
        fprintf(stderr, "Falha ao minimizar Steam via foreign_toplevel\n");
        return 1;
    }

    deadline = monotonic_ms() + 450ULL;
    while (monotonic_ms() < deadline) {
        dispatch_events(&app, xconn, 30);
    }

    zwlr_foreign_toplevel_handle_v1_activate(steam_tl->handle, app.seat);
    wl_display_flush(app.display);

    bool rest2_ok = false;
    deadline = monotonic_ms() + 2500ULL;
    while (monotonic_ms() < deadline) {
        dispatch_events(&app, xconn, 30);
        if (!steam_tl->minimized && steam_tl->activated) {
            rest2_ok = true;
            break;
        }
    }
    if (!rest2_ok) {
        fprintf(stderr, "Falha ao restaurar Steam apenas via activate()\n");
        return 1;
    }

    deadline = monotonic_ms() + 450ULL;
    while (monotonic_ms() < deadline) {
        dispatch_events(&app, xconn, 30);
    }

    /* Limpeza */
    xcb_destroy_window(xconn, or_win);
    xcb_destroy_window(xconn, steam_win);
    xcb_flush(xconn);
    xcb_disconnect(xconn);

    for (struct TestToplevel *t = app.toplevels; t != NULL;) {
        struct TestToplevel *next = t->next;
        zwlr_foreign_toplevel_handle_v1_destroy(t->handle);
        free(t->title);
        free(t->app_id);
        free(t);
        t = next;
    }
    free(app.focused_app_id);
    free(app.last_thumb_app_id);
    agildo_shell_v1_destroy(app.agildo_shell);
    zwlr_foreign_toplevel_manager_v1_destroy(app.manager);
    wl_seat_destroy(app.seat);
    wl_compositor_destroy(app.compositor);
    wl_registry_destroy(app.registry);
    wl_display_flush(app.display);
    wl_display_disconnect(app.display);
    return 0;
}
