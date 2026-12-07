#include "wlr_bridge.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/box.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

enum AgildoCursorMode {
    AGILDO_CURSOR_PASSTHROUGH = 0,
    AGILDO_CURSOR_MOVE,
    AGILDO_CURSOR_RESIZE,
};

struct AgildoToplevel;

struct AgildoServer {
    struct wl_display *wl_display;
    struct wlr_backend *backend;
    struct wlr_renderer *renderer;
    struct wlr_allocator *allocator;
    struct wlr_scene *scene;
    struct wlr_scene_output_layout *scene_layout;
    struct wlr_scene_tree *bg_tree;
    struct wlr_scene_tree *windows_tree;

    struct wlr_xdg_shell *xdg_shell;
    struct wl_listener new_xdg_toplevel;
    struct wl_listener new_xdg_popup;
    struct wl_list toplevels;
    struct AgildoToplevel *focused_toplevel;
    uint32_t next_toplevel_id;

    struct wlr_cursor *cursor;
    struct wlr_xcursor_manager *cursor_mgr;
    struct wl_listener cursor_motion;
    struct wl_listener cursor_motion_absolute;
    struct wl_listener cursor_button;
    struct wl_listener cursor_axis;
    struct wl_listener cursor_frame;

    struct wlr_seat *seat;
    struct wl_listener new_input;
    struct wl_listener request_cursor;
    struct wl_listener request_set_selection;
    struct wl_listener request_set_primary_selection;
    struct wl_list keyboards;

    enum AgildoCursorMode cursor_mode;
    struct AgildoToplevel *grabbed_toplevel;
    bool compositor_grab;
    double grab_x;
    double grab_y;
    struct wlr_box grab_geobox;
    uint32_t resize_edges;

    struct wlr_output_layout *output_layout;
    struct wl_list outputs;
    struct wl_listener new_output;

    struct wl_event_source *sigint_source;
    struct wl_event_source *sigterm_source;
    int control_fifo_fd;
    struct wl_event_source *control_fifo_source;

    char *xkb_layout;
    char *xkb_model;
    char *xkb_variant;
    char *xkb_options;
    int32_t repeat_rate;
    int32_t repeat_delay;

    int cascade_index;
    bool listeners_attached;
    bool destroying;
};

struct AgildoOutput {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_output *wlr_output;
    struct wlr_scene_rect *bg_rect;
    struct wl_listener frame;
    struct wl_listener request_state;
    struct wl_listener destroy;
};

struct AgildoToplevel {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_xdg_toplevel *xdg_toplevel;
    struct wlr_scene_tree *scene_tree;
    struct wlr_scene_rect *backdrop;
    struct wlr_scene_tree *xdg_tree;
    uint32_t id;
    bool mapped;
    bool maximized;
    bool has_saved_geometry;
    struct wlr_box saved_geometry;
    int last_logged_width;
    int last_logged_height;

    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener commit;
    struct wl_listener destroy;
    struct wl_listener request_move;
    struct wl_listener request_resize;
    struct wl_listener request_maximize;
    struct wl_listener request_fullscreen;
};

struct AgildoPopup {
    struct wlr_xdg_popup *xdg_popup;
    struct wl_listener commit;
    struct wl_listener destroy;
};

struct AgildoKeyboard {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_keyboard *wlr_keyboard;

    struct wl_listener modifiers;
    struct wl_listener key;
    struct wl_listener destroy;
};

struct AgildoBackend {
    struct AgildoServer server;
};

static bool get_toplevel_output_box(
    struct AgildoToplevel *toplevel,
    struct wlr_box *out_box
) {
    struct AgildoServer *server = toplevel->server;
    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    double cx = toplevel->scene_tree->node.x + geo.x + geo.width * 0.5;
    double cy = toplevel->scene_tree->node.y + geo.y + geo.height * 0.5;

    struct wlr_output *output =
        wlr_output_layout_output_at(server->output_layout, cx, cy);
    if (output == NULL) {
        output = wlr_output_layout_get_center_output(server->output_layout);
    }
    if (output == NULL && !wl_list_empty(&server->outputs)) {
        struct AgildoOutput *first =
            wl_container_of(server->outputs.next, first, link);
        output = first->wlr_output;
    }
    if (output == NULL) {
        return false;
    }

    wlr_output_layout_get_box(server->output_layout, output, out_box);
    if (out_box->width <= 0 || out_box->height <= 0) {
        wlr_output_effective_resolution(output, &out_box->width, &out_box->height);
    }
    return out_box->width > 0 && out_box->height > 0;
}

static void set_toplevel_maximized(struct AgildoToplevel *toplevel, bool maximize) {
    if (toplevel == NULL || toplevel->server == NULL || toplevel->server->destroying) {
        return;
    }

    struct wlr_xdg_surface *xdg_surface = toplevel->xdg_toplevel->base;
    if (!xdg_surface->initialized) {
        return;
    }

    if (maximize == toplevel->maximized) {
        wlr_xdg_surface_schedule_configure(xdg_surface);
        return;
    }

    if (maximize) {
        struct wlr_box output_box = {0};
        if (!get_toplevel_output_box(toplevel, &output_box)) {
            wlr_xdg_surface_schedule_configure(xdg_surface);
            return;
        }

        struct wlr_box geo = xdg_surface->geometry;
        int cur_w = geo.width > 0 ? geo.width : 800;
        int cur_h = geo.height > 0 ? geo.height : 600;
        toplevel->saved_geometry = (struct wlr_box){
            .x = toplevel->scene_tree->node.x,
            .y = toplevel->scene_tree->node.y,
            .width = cur_w,
            .height = cur_h,
        };
        toplevel->has_saved_geometry = true;
        toplevel->maximized = true;

        wlr_scene_node_set_position(&toplevel->scene_tree->node, output_box.x, output_box.y);
        wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, true);
        wlr_xdg_toplevel_set_size(
            toplevel->xdg_toplevel, output_box.width, output_box.height
        );

        wlr_log(
            WLR_DEBUG,
            "[agildo:maximize] id=%u maximized=1 saved=(%d,%d %dx%d) target=(%d,%d %dx%d)",
            toplevel->id,
            toplevel->saved_geometry.x,
            toplevel->saved_geometry.y,
            toplevel->saved_geometry.width,
            toplevel->saved_geometry.height,
            output_box.x,
            output_box.y,
            output_box.width,
            output_box.height
        );
    } else {
        int rx = 40;
        int ry = 40;
        int rw = 0;
        int rh = 0;
        if (toplevel->has_saved_geometry) {
            rx = toplevel->saved_geometry.x;
            ry = toplevel->saved_geometry.y;
            rw = toplevel->saved_geometry.width;
            rh = toplevel->saved_geometry.height;
        }

        toplevel->maximized = false;
        wlr_scene_node_set_position(&toplevel->scene_tree->node, rx, ry);
        wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, false);
        wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, rw, rh);

        wlr_log(
            WLR_DEBUG,
            "[agildo:restore] id=%u maximized=0 restored=(%d,%d %dx%d)",
            toplevel->id,
            rx,
            ry,
            rw,
            rh
        );
    }
}

static void focus_toplevel(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL ||
        toplevel->server->destroying || !toplevel->mapped) {
        return;
    }

    struct AgildoServer *server = toplevel->server;
    struct wlr_seat *seat = server->seat;
    struct AgildoToplevel *prev = server->focused_toplevel;
    struct wlr_surface *surface = toplevel->xdg_toplevel->base->surface;

    if (prev == toplevel) {
        wlr_scene_node_raise_to_top(&toplevel->scene_tree->node);
        return;
    }

    uint32_t prev_id = 0;
    if (prev != NULL) {
        prev_id = prev->id;
        wlr_xdg_toplevel_set_activated(prev->xdg_toplevel, false);
    }

    wlr_scene_node_raise_to_top(&toplevel->scene_tree->node);
    wl_list_remove(&toplevel->link);
    wl_list_insert(&server->toplevels, &toplevel->link);
    wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, true);
    server->focused_toplevel = toplevel;

    struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
    if (keyboard != NULL) {
        wlr_seat_keyboard_notify_enter(
            seat,
            surface,
            keyboard->keycodes,
            keyboard->num_keycodes,
            &keyboard->modifiers
        );
    }

    const char *title = toplevel->xdg_toplevel->title
        ? toplevel->xdg_toplevel->title
        : "";
    wlr_log(
        WLR_DEBUG,
        "[agildo:focus] id=%u prev_id=%u title='%s' raised=1",
        toplevel->id,
        prev_id,
        title
    );
}

static void cycle_focus(struct AgildoServer *server) {
    int total = wl_list_length(&server->toplevels);
    if (total < 2) {
        wlr_log(
            WLR_DEBUG,
            "[agildo:cycle] Apenas %d janela(s) mapeada(s), alternancia ignorada.",
            total
        );
        return;
    }

    struct AgildoToplevel *current =
        wl_container_of(server->toplevels.next, current, link);
    wl_list_remove(&current->link);
    wl_list_insert(server->toplevels.prev, &current->link);

    struct AgildoToplevel *next =
        wl_container_of(server->toplevels.next, next, link);
    wlr_log(
        WLR_DEBUG,
        "[agildo:cycle] Alternando foco: %u -> %u (total=%d)",
        current->id,
        next->id,
        total
    );
    focus_toplevel(next);
}

static struct AgildoToplevel *desktop_toplevel_at(
    struct AgildoServer *server,
    double lx,
    double ly,
    struct wlr_surface **surface,
    double *sx,
    double *sy
) {
    struct wlr_scene_node *node =
        wlr_scene_node_at(&server->windows_tree->node, lx, ly, sx, sy);
    if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER) {
        return NULL;
    }

    struct wlr_scene_buffer *scene_buffer = wlr_scene_buffer_from_node(node);
    struct wlr_scene_surface *scene_surface =
        wlr_scene_surface_try_from_buffer(scene_buffer);
    if (scene_surface == NULL) {
        return NULL;
    }

    *surface = scene_surface->surface;

    struct wlr_scene_tree *tree = node->parent;
    while (tree != NULL && tree->node.data == NULL) {
        tree = tree->node.parent;
    }
    if (tree == NULL) {
        return NULL;
    }

    return (struct AgildoToplevel *)tree->node.data;
}

static void reset_cursor_mode(struct AgildoServer *server) {
    server->cursor_mode = AGILDO_CURSOR_PASSTHROUGH;
    server->grabbed_toplevel = NULL;
    server->compositor_grab = false;
    server->resize_edges = 0;
}

static void begin_interactive(
    struct AgildoToplevel *toplevel,
    enum AgildoCursorMode mode,
    uint32_t edges,
    bool compositor_initiated
) {
    struct AgildoServer *server = toplevel->server;
    struct wlr_surface *focused_surface = server->seat->pointer_state.focused_surface;

    if (!compositor_initiated &&
        focused_surface != NULL &&
        toplevel->xdg_toplevel->base->surface !=
            wlr_surface_get_root_surface(focused_surface)) {
        return;
    }

    if (toplevel->maximized) {
        toplevel->maximized = false;
        wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, false);
    }

    server->grabbed_toplevel = toplevel;
    server->cursor_mode = mode;
    server->compositor_grab = compositor_initiated;

    if (mode == AGILDO_CURSOR_MOVE) {
        server->grab_x = server->cursor->x - toplevel->scene_tree->node.x;
        server->grab_y = server->cursor->y - toplevel->scene_tree->node.y;
    } else if (mode == AGILDO_CURSOR_RESIZE) {
        struct wlr_box geo_box = toplevel->xdg_toplevel->base->geometry;
        double border_x = (toplevel->scene_tree->node.x + geo_box.x) +
            ((edges & WLR_EDGE_RIGHT) ? geo_box.width : 0);
        double border_y = (toplevel->scene_tree->node.y + geo_box.y) +
            ((edges & WLR_EDGE_BOTTOM) ? geo_box.height : 0);
        server->grab_x = server->cursor->x - border_x;
        server->grab_y = server->cursor->y - border_y;

        server->grab_geobox = geo_box;
        server->grab_geobox.x += toplevel->scene_tree->node.x;
        server->grab_geobox.y += toplevel->scene_tree->node.y;
        server->resize_edges = edges;
    }
}

static void process_cursor_move(struct AgildoServer *server) {
    struct AgildoToplevel *toplevel = server->grabbed_toplevel;
    if (toplevel == NULL) {
        reset_cursor_mode(server);
        return;
    }

    wlr_scene_node_set_position(
        &toplevel->scene_tree->node,
        (int)(server->cursor->x - server->grab_x),
        (int)(server->cursor->y - server->grab_y)
    );
}

static void process_cursor_resize(struct AgildoServer *server) {
    struct AgildoToplevel *toplevel = server->grabbed_toplevel;
    if (toplevel == NULL) {
        reset_cursor_mode(server);
        return;
    }

    double border_x = server->cursor->x - server->grab_x;
    double border_y = server->cursor->y - server->grab_y;
    int new_left = server->grab_geobox.x;
    int new_right = server->grab_geobox.x + server->grab_geobox.width;
    int new_top = server->grab_geobox.y;
    int new_bottom = server->grab_geobox.y + server->grab_geobox.height;

    const int min_size = 100;

    if (server->resize_edges & WLR_EDGE_TOP) {
        new_top = (int)border_y;
        if (new_top >= new_bottom - min_size) {
            new_top = new_bottom - min_size;
        }
    } else if (server->resize_edges & WLR_EDGE_BOTTOM) {
        new_bottom = (int)border_y;
        if (new_bottom <= new_top + min_size) {
            new_bottom = new_top + min_size;
        }
    }

    if (server->resize_edges & WLR_EDGE_LEFT) {
        new_left = (int)border_x;
        if (new_left >= new_right - min_size) {
            new_left = new_right - min_size;
        }
    } else if (server->resize_edges & WLR_EDGE_RIGHT) {
        new_right = (int)border_x;
        if (new_right <= new_left + min_size) {
            new_right = new_left + min_size;
        }
    }

    struct wlr_box geo_box = toplevel->xdg_toplevel->base->geometry;
    wlr_scene_node_set_position(
        &toplevel->scene_tree->node,
        new_left - geo_box.x,
        new_top - geo_box.y
    );

    int new_width = new_right - new_left;
    int new_height = new_bottom - new_top;
    wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, new_width, new_height);
}

static void process_cursor_motion(struct AgildoServer *server, uint32_t time) {
    if (server->cursor_mode == AGILDO_CURSOR_MOVE) {
        process_cursor_move(server);
        return;
    }
    if (server->cursor_mode == AGILDO_CURSOR_RESIZE) {
        process_cursor_resize(server);
        return;
    }

    double sx = 0.0;
    double sy = 0.0;
    struct wlr_seat *seat = server->seat;
    struct wlr_surface *surface = NULL;
    struct AgildoToplevel *toplevel =
        desktop_toplevel_at(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy);

    if (toplevel == NULL) {
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    }

    if (surface != NULL) {
        wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
        wlr_seat_pointer_notify_motion(seat, time, sx, sy);
    } else {
        wlr_seat_pointer_clear_focus(seat);
    }
}

static void server_cursor_motion(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, cursor_motion);
    struct wlr_pointer_motion_event *event = data;
    wlr_cursor_move(server->cursor, &event->pointer->base, event->delta_x, event->delta_y);
    process_cursor_motion(server, event->time_msec);
}

static void server_cursor_motion_absolute(struct wl_listener *listener, void *data) {
    struct AgildoServer *server =
        wl_container_of(listener, server, cursor_motion_absolute);
    struct wlr_pointer_motion_absolute_event *event = data;
    wlr_cursor_warp_absolute(server->cursor, &event->pointer->base, event->x, event->y);
    process_cursor_motion(server, event->time_msec);
}

static uint32_t compute_resize_edges(
    struct AgildoToplevel *toplevel,
    double cursor_x,
    double cursor_y
) {
    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    double win_x = toplevel->scene_tree->node.x + geo.x;
    double win_y = toplevel->scene_tree->node.y + geo.y;
    double mid_x = win_x + geo.width * 0.5;
    double mid_y = win_y + geo.height * 0.5;

    uint32_t edges = 0;
    edges |= (cursor_x < mid_x) ? WLR_EDGE_LEFT : WLR_EDGE_RIGHT;
    edges |= (cursor_y < mid_y) ? WLR_EDGE_TOP : WLR_EDGE_BOTTOM;
    return edges;
}

static void server_cursor_button(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, cursor_button);
    struct wlr_pointer_button_event *event = data;

    if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
        if (server->cursor_mode != AGILDO_CURSOR_PASSTHROUGH) {
            bool was_compositor_grab = server->compositor_grab;
            reset_cursor_mode(server);
            wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
            if (was_compositor_grab) {
                return;
            }
        }
        wlr_seat_pointer_notify_button(
            server->seat, event->time_msec, event->button, event->state
        );
        return;
    }

    double sx = 0.0;
    double sy = 0.0;
    struct wlr_surface *surface = NULL;
    struct AgildoToplevel *toplevel =
        desktop_toplevel_at(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy);

    if (toplevel != NULL) {
        focus_toplevel(toplevel);

        struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
        uint32_t mods = keyboard != NULL ? wlr_keyboard_get_modifiers(keyboard) : 0;

        if ((mods & WLR_MODIFIER_ALT) != 0) {
            if (event->button == BTN_LEFT) {
                begin_interactive(toplevel, AGILDO_CURSOR_MOVE, 0, true);
                return;
            }
            if (event->button == BTN_RIGHT) {
                uint32_t edges =
                    compute_resize_edges(toplevel, server->cursor->x, server->cursor->y);
                begin_interactive(toplevel, AGILDO_CURSOR_RESIZE, edges, true);
                return;
            }
        }
    }

    wlr_seat_pointer_notify_button(
        server->seat, event->time_msec, event->button, event->state
    );
}

static void server_cursor_axis(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, cursor_axis);
    struct wlr_pointer_axis_event *event = data;
    wlr_seat_pointer_notify_axis(
        server->seat,
        event->time_msec,
        event->orientation,
        event->delta,
        event->delta_discrete,
        event->source,
        event->relative_direction
    );
}

static void server_cursor_frame(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, cursor_frame);
    wlr_seat_pointer_notify_frame(server->seat);
}

static void seat_request_cursor(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, request_cursor);
    struct wlr_seat_pointer_request_set_cursor_event *event = data;
    struct wlr_seat_client *focused_client = server->seat->pointer_state.focused_client;

    if (focused_client == event->seat_client) {
        wlr_cursor_set_surface(
            server->cursor, event->surface, event->hotspot_x, event->hotspot_y
        );
    }
}

static void seat_request_set_selection(struct wl_listener *listener, void *data) {
    struct AgildoServer *server =
        wl_container_of(listener, server, request_set_selection);
    struct wlr_seat_request_set_selection_event *event = data;
    wlr_seat_set_selection(server->seat, event->source, event->serial);
}

static void seat_request_set_primary_selection(struct wl_listener *listener, void *data) {
    struct AgildoServer *server =
        wl_container_of(listener, server, request_set_primary_selection);
    struct wlr_seat_request_set_primary_selection_event *event = data;
    wlr_seat_set_primary_selection(server->seat, event->source, event->serial);
}

static bool handle_keybinding(struct AgildoServer *server, uint32_t mods, xkb_keysym_t sym) {
    bool alt = (mods & WLR_MODIFIER_ALT) != 0;
    bool shift = (mods & WLR_MODIFIER_SHIFT) != 0;

    if (alt && shift && (sym == XKB_KEY_q || sym == XKB_KEY_Q)) {
        wlr_log(WLR_INFO, "[agildo:quit] Atalho Alt+Shift+Q acionado: encerrando compositor.");
        wl_display_terminate(server->wl_display);
        return true;
    }

    if ((alt && shift && (sym == XKB_KEY_c || sym == XKB_KEY_C)) ||
        (alt && sym == XKB_KEY_F4)) {
        if (server->focused_toplevel != NULL) {
            wlr_log(
                WLR_DEBUG,
                "[agildo:close] Solicitando fechamento da janela id=%u",
                server->focused_toplevel->id
            );
            wlr_xdg_toplevel_send_close(server->focused_toplevel->xdg_toplevel);
        }
        return true;
    }

    if (alt && !shift && (sym == XKB_KEY_m || sym == XKB_KEY_M)) {
        if (server->focused_toplevel != NULL) {
            set_toplevel_maximized(
                server->focused_toplevel, !server->focused_toplevel->maximized
            );
        }
        return true;
    }

    if ((alt && (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab)) ||
        (alt && !shift && (sym == XKB_KEY_j || sym == XKB_KEY_J))) {
        cycle_focus(server);
        return true;
    }

    return false;
}

static void keyboard_handle_modifiers(struct wl_listener *listener, void *data) {
    struct AgildoKeyboard *keyboard = wl_container_of(listener, keyboard, modifiers);
    wlr_seat_set_keyboard(keyboard->server->seat, keyboard->wlr_keyboard);
    wlr_seat_keyboard_notify_modifiers(
        keyboard->server->seat, &keyboard->wlr_keyboard->modifiers
    );
}

static void keyboard_handle_key(struct wl_listener *listener, void *data) {
    struct AgildoKeyboard *keyboard = wl_container_of(listener, keyboard, key);
    struct AgildoServer *server = keyboard->server;
    struct wlr_keyboard_key_event *event = data;
    struct wlr_seat *seat = server->seat;

    uint32_t keycode = event->keycode + 8;
    const xkb_keysym_t *syms = NULL;
    int nsyms = xkb_state_key_get_syms(keyboard->wlr_keyboard->xkb_state, keycode, &syms);

    bool handled = false;
    uint32_t modifiers = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard);
    if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        for (int i = 0; i < nsyms; ++i) {
            if (handle_keybinding(server, modifiers, syms[i])) {
                handled = true;
                break;
            }
        }
        if (!handled && (modifiers & WLR_MODIFIER_ALT) != 0 &&
            keyboard->wlr_keyboard->keymap != NULL) {
            const xkb_keysym_t *base_syms = NULL;
            int nbase = xkb_keymap_key_get_syms_by_level(
                keyboard->wlr_keyboard->keymap, keycode, 0, 0, &base_syms
            );
            for (int i = 0; i < nbase; ++i) {
                if (handle_keybinding(server, modifiers, base_syms[i])) {
                    handled = true;
                    break;
                }
            }
        }
    }

    if (!handled) {
        wlr_seat_set_keyboard(seat, keyboard->wlr_keyboard);
        wlr_seat_keyboard_notify_key(seat, event->time_msec, event->keycode, event->state);
    }
}

static void keyboard_handle_destroy(struct wl_listener *listener, void *data) {
    struct AgildoKeyboard *keyboard = wl_container_of(listener, keyboard, destroy);
    wl_list_remove(&keyboard->modifiers.link);
    wl_list_remove(&keyboard->key.link);
    wl_list_remove(&keyboard->destroy.link);
    wl_list_remove(&keyboard->link);
    free(keyboard);
}

static void server_new_keyboard(
    struct AgildoServer *server,
    struct wlr_input_device *device
) {
    struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);
    struct AgildoKeyboard *keyboard = calloc(1, sizeof(*keyboard));
    if (keyboard == NULL) {
        return;
    }

    keyboard->server = server;
    keyboard->wlr_keyboard = wlr_keyboard;

    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *keymap = NULL;
    if (context != NULL) {
        struct xkb_rule_names rules = {
            .model = server->xkb_model,
            .layout = server->xkb_layout ? server->xkb_layout : "br",
            .variant = server->xkb_variant,
            .options = server->xkb_options,
        };
        keymap = xkb_keymap_new_from_names(context, &rules, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (keymap == NULL) {
            wlr_log(
                WLR_ERROR,
                "Falha ao carregar keymap XKB (layout=%s, model=%s); tentando padrao.",
                rules.layout,
                rules.model ? rules.model : "(null)"
            );
            keymap = xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
        }
    }

    if (keymap != NULL) {
        wlr_keyboard_set_keymap(wlr_keyboard, keymap);
        xkb_keymap_unref(keymap);
    }
    if (context != NULL) {
        xkb_context_unref(context);
    }

    wlr_keyboard_set_repeat_info(
        wlr_keyboard,
        server->repeat_rate > 0 ? server->repeat_rate : 25,
        server->repeat_delay > 0 ? server->repeat_delay : 600
    );

    keyboard->modifiers.notify = keyboard_handle_modifiers;
    wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);

    keyboard->key.notify = keyboard_handle_key;
    wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);

    keyboard->destroy.notify = keyboard_handle_destroy;
    wl_signal_add(&device->events.destroy, &keyboard->destroy);

    wlr_seat_set_keyboard(server->seat, wlr_keyboard);
    wl_list_insert(&server->keyboards, &keyboard->link);
}

static void server_new_pointer(
    struct AgildoServer *server,
    struct wlr_input_device *device
) {
    wlr_cursor_attach_input_device(server->cursor, device);
}

static void server_new_input(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, new_input);
    struct wlr_input_device *device = data;

    switch (device->type) {
    case WLR_INPUT_DEVICE_KEYBOARD:
        server_new_keyboard(server, device);
        break;
    case WLR_INPUT_DEVICE_POINTER:
        server_new_pointer(server, device);
        break;
    default:
        break;
    }

    uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
    if (!wl_list_empty(&server->keyboards)) {
        caps |= WL_SEAT_CAPABILITY_KEYBOARD;
    }
    wlr_seat_set_capabilities(server->seat, caps);
}

static void output_frame(struct wl_listener *listener, void *data) {
    struct AgildoOutput *output = wl_container_of(listener, output, frame);
    struct wlr_scene *scene = output->server->scene;
    struct wlr_scene_output *scene_output =
        wlr_scene_get_scene_output(scene, output->wlr_output);
    if (scene_output == NULL) {
        return;
    }

    wlr_scene_output_commit(scene_output, NULL);

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    wlr_scene_output_send_frame_done(scene_output, &now);
}

static void output_request_state(struct wl_listener *listener, void *data) {
    struct AgildoOutput *output = wl_container_of(listener, output, request_state);
    const struct wlr_output_event_request_state *event = data;

    if (wlr_output_commit_state(output->wlr_output, event->state)) {
        if (output->bg_rect != NULL) {
            int eff_w = 0;
            int eff_h = 0;
            wlr_output_effective_resolution(output->wlr_output, &eff_w, &eff_h);
            wlr_scene_rect_set_size(output->bg_rect, eff_w, eff_h);
        }

        struct AgildoToplevel *toplevel = NULL;
        wl_list_for_each(toplevel, &output->server->toplevels, link) {
            if (toplevel->maximized) {
                struct wlr_box output_box = {0};
                if (get_toplevel_output_box(toplevel, &output_box)) {
                    wlr_scene_node_set_position(
                        &toplevel->scene_tree->node, output_box.x, output_box.y
                    );
                    wlr_xdg_toplevel_set_size(
                        toplevel->xdg_toplevel, output_box.width, output_box.height
                    );
                }
            }
        }
    }
}

static void output_destroy(struct wl_listener *listener, void *data) {
    struct AgildoOutput *output = wl_container_of(listener, output, destroy);
    wl_list_remove(&output->frame.link);
    wl_list_remove(&output->request_state.link);
    wl_list_remove(&output->destroy.link);
    wl_list_remove(&output->link);

    if (output->bg_rect != NULL && !output->server->destroying) {
        wlr_scene_node_destroy(&output->bg_rect->node);
        output->bg_rect = NULL;
    }

    free(output);
}

static void server_new_output(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, new_output);
    struct wlr_output *wlr_output = data;

    if (!wlr_output_init_render(wlr_output, server->allocator, server->renderer)) {
        wlr_log(WLR_ERROR, "Falha em wlr_output_init_render para %s", wlr_output->name);
        return;
    }

    struct wlr_output_state state;
    wlr_output_state_init(&state);
    wlr_output_state_set_enabled(&state, true);

    struct wlr_output_mode *mode = wlr_output_preferred_mode(wlr_output);
    if (mode != NULL) {
        wlr_output_state_set_mode(&state, mode);
    }

    if (!wlr_output_commit_state(wlr_output, &state)) {
        wlr_log(WLR_ERROR, "Falha em wlr_output_commit_state para %s", wlr_output->name);
    }
    wlr_output_state_finish(&state);

    struct AgildoOutput *output = calloc(1, sizeof(*output));
    if (output == NULL) {
        return;
    }
    output->wlr_output = wlr_output;
    output->server = server;

    output->frame.notify = output_frame;
    wl_signal_add(&wlr_output->events.frame, &output->frame);

    output->request_state.notify = output_request_state;
    wl_signal_add(&wlr_output->events.request_state, &output->request_state);

    output->destroy.notify = output_destroy;
    wl_signal_add(&wlr_output->events.destroy, &output->destroy);

    wl_list_insert(&server->outputs, &output->link);

    struct wlr_output_layout_output *l_output =
        wlr_output_layout_add_auto(server->output_layout, wlr_output);
    struct wlr_scene_output *scene_output =
        wlr_scene_output_create(server->scene, wlr_output);
    if (l_output != NULL && scene_output != NULL) {
        wlr_scene_output_layout_add_output(server->scene_layout, l_output, scene_output);
    }

    int eff_w = 0;
    int eff_h = 0;
    wlr_output_effective_resolution(wlr_output, &eff_w, &eff_h);
    const float bg_color[4] = {0.11f, 0.12f, 0.15f, 1.0f};
    output->bg_rect = wlr_scene_rect_create(
        server->bg_tree,
        eff_w > 0 ? eff_w : 1280,
        eff_h > 0 ? eff_h : 720,
        bg_color
    );
    if (output->bg_rect != NULL && l_output != NULL) {
        wlr_scene_node_set_position(&output->bg_rect->node, l_output->x, l_output->y);
    }
}

static void update_toplevel_backdrop(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->backdrop == NULL) {
        return;
    }

    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    if (toplevel->mapped && geo.width > 0 && geo.height > 0) {
        wlr_scene_rect_set_size(toplevel->backdrop, geo.width, geo.height);
        wlr_scene_node_set_enabled(&toplevel->backdrop->node, true);
    } else {
        wlr_scene_node_set_enabled(&toplevel->backdrop->node, false);
    }
}

static void xdg_toplevel_map(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, map);
    struct AgildoServer *server = toplevel->server;

    if (!toplevel->mapped) {
        wl_list_insert(&server->toplevels, &toplevel->link);
        toplevel->mapped = true;

        if (!toplevel->maximized) {
            int offset = 40 + (server->cascade_index % 8) * 28;
            server->cascade_index++;
            wlr_scene_node_set_position(&toplevel->scene_tree->node, offset, offset);
        }
    }

    update_toplevel_backdrop(toplevel);

    const char *title = toplevel->xdg_toplevel->title
        ? toplevel->xdg_toplevel->title
        : "";
    const char *app_id = toplevel->xdg_toplevel->app_id
        ? toplevel->xdg_toplevel->app_id
        : "";
    wlr_log(
        WLR_DEBUG,
        "[agildo:map] id=%u title='%s' app_id='%s' pos=(%d,%d)",
        toplevel->id,
        title,
        app_id,
        toplevel->scene_tree->node.x,
        toplevel->scene_tree->node.y
    );

    focus_toplevel(toplevel);
}

static void xdg_toplevel_unmap(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, unmap);
    struct AgildoServer *server = toplevel->server;

    wlr_log(WLR_DEBUG, "[agildo:unmap] id=%u", toplevel->id);

    if (toplevel == server->grabbed_toplevel) {
        reset_cursor_mode(server);
    }

    if (toplevel->mapped) {
        wl_list_remove(&toplevel->link);
        toplevel->mapped = false;
    }
    update_toplevel_backdrop(toplevel);

    bool was_focused = (server->focused_toplevel == toplevel) ||
        (server->seat->keyboard_state.focused_surface ==
            toplevel->xdg_toplevel->base->surface);

    if (server->focused_toplevel == toplevel) {
        server->focused_toplevel = NULL;
    }

    if (!server->destroying && was_focused) {
        wlr_seat_keyboard_clear_focus(server->seat);
        if (!wl_list_empty(&server->toplevels)) {
            struct AgildoToplevel *next =
                wl_container_of(server->toplevels.next, next, link);
            focus_toplevel(next);
        }
    }
}

static void xdg_toplevel_commit(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, commit);
    struct wlr_xdg_surface *xdg_surface = toplevel->xdg_toplevel->base;

    if (xdg_surface->initial_commit) {
        if (toplevel->xdg_toplevel->requested.maximized) {
            set_toplevel_maximized(toplevel, true);
        } else {
            wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, 0, 0);
        }
        return;
    }

    if (toplevel->mapped) {
        update_toplevel_backdrop(toplevel);

        int w = xdg_surface->geometry.width;
        int h = xdg_surface->geometry.height;
        if (w > 0 && h > 0 &&
            (w != toplevel->last_logged_width || h != toplevel->last_logged_height)) {
            toplevel->last_logged_width = w;
            toplevel->last_logged_height = h;
            wlr_log(
                WLR_DEBUG,
                "[agildo:geometry] id=%u pos=(%d,%d) size=%dx%d maximized=%d",
                toplevel->id,
                toplevel->scene_tree->node.x,
                toplevel->scene_tree->node.y,
                w,
                h,
                toplevel->maximized ? 1 : 0
            );
        }
    }
}

static void xdg_toplevel_destroy(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, destroy);
    struct AgildoServer *server = toplevel->server;

    wlr_log(WLR_DEBUG, "[agildo:destroy] id=%u", toplevel->id);

    if (toplevel == server->grabbed_toplevel) {
        reset_cursor_mode(server);
    }
    if (server->focused_toplevel == toplevel) {
        server->focused_toplevel = NULL;
    }
    if (toplevel->mapped) {
        wl_list_remove(&toplevel->link);
        toplevel->mapped = false;
    }
    update_toplevel_backdrop(toplevel);

    wl_list_remove(&toplevel->map.link);
    wl_list_remove(&toplevel->unmap.link);
    wl_list_remove(&toplevel->commit.link);
    wl_list_remove(&toplevel->destroy.link);
    wl_list_remove(&toplevel->request_move.link);
    wl_list_remove(&toplevel->request_resize.link);
    wl_list_remove(&toplevel->request_maximize.link);
    wl_list_remove(&toplevel->request_fullscreen.link);

    if (toplevel->scene_tree != NULL && server->scene != NULL) {
        wlr_scene_node_destroy(&toplevel->scene_tree->node);
        toplevel->scene_tree = NULL;
        toplevel->backdrop = NULL;
        toplevel->xdg_tree = NULL;
    }

    free(toplevel);
}

static void xdg_toplevel_request_move(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, request_move);
    begin_interactive(toplevel, AGILDO_CURSOR_MOVE, 0, false);
}

static void xdg_toplevel_request_resize(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, request_resize);
    struct wlr_xdg_toplevel_resize_event *event = data;
    begin_interactive(toplevel, AGILDO_CURSOR_RESIZE, event->edges, false);
}

static void xdg_toplevel_request_maximize(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, request_maximize);
    if (!toplevel->xdg_toplevel->base->initialized) {
        return;
    }
    set_toplevel_maximized(toplevel, toplevel->xdg_toplevel->requested.maximized);
}

static void xdg_toplevel_request_fullscreen(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, request_fullscreen);
    if (toplevel->xdg_toplevel->base->initialized) {
        wlr_xdg_surface_schedule_configure(toplevel->xdg_toplevel->base);
    }
}

static void server_new_xdg_toplevel(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, new_xdg_toplevel);
    struct wlr_xdg_toplevel *xdg_toplevel = data;

    struct AgildoToplevel *toplevel = calloc(1, sizeof(*toplevel));
    if (toplevel == NULL) {
        return;
    }

    toplevel->server = server;
    toplevel->xdg_toplevel = xdg_toplevel;
    toplevel->id = ++server->next_toplevel_id;
    toplevel->scene_tree = wlr_scene_tree_create(server->windows_tree);
    if (toplevel->scene_tree == NULL) {
        free(toplevel);
        return;
    }

    const float backdrop_color[4] = {0.09f, 0.10f, 0.12f, 1.0f};
    toplevel->backdrop = wlr_scene_rect_create(
        toplevel->scene_tree, 0, 0, backdrop_color
    );
    if (toplevel->backdrop == NULL) {
        wlr_scene_node_destroy(&toplevel->scene_tree->node);
        free(toplevel);
        return;
    }
    wlr_scene_node_set_enabled(&toplevel->backdrop->node, false);

    toplevel->xdg_tree =
        wlr_scene_xdg_surface_create(toplevel->scene_tree, xdg_toplevel->base);
    if (toplevel->xdg_tree == NULL) {
        wlr_scene_node_destroy(&toplevel->scene_tree->node);
        free(toplevel);
        return;
    }

    toplevel->scene_tree->node.data = toplevel;
    xdg_toplevel->base->data = toplevel->xdg_tree;

    toplevel->map.notify = xdg_toplevel_map;
    wl_signal_add(&xdg_toplevel->base->surface->events.map, &toplevel->map);

    toplevel->unmap.notify = xdg_toplevel_unmap;
    wl_signal_add(&xdg_toplevel->base->surface->events.unmap, &toplevel->unmap);

    toplevel->commit.notify = xdg_toplevel_commit;
    wl_signal_add(&xdg_toplevel->base->surface->events.commit, &toplevel->commit);

    toplevel->destroy.notify = xdg_toplevel_destroy;
    wl_signal_add(&xdg_toplevel->events.destroy, &toplevel->destroy);

    toplevel->request_move.notify = xdg_toplevel_request_move;
    wl_signal_add(&xdg_toplevel->events.request_move, &toplevel->request_move);

    toplevel->request_resize.notify = xdg_toplevel_request_resize;
    wl_signal_add(&xdg_toplevel->events.request_resize, &toplevel->request_resize);

    toplevel->request_maximize.notify = xdg_toplevel_request_maximize;
    wl_signal_add(&xdg_toplevel->events.request_maximize, &toplevel->request_maximize);

    toplevel->request_fullscreen.notify = xdg_toplevel_request_fullscreen;
    wl_signal_add(&xdg_toplevel->events.request_fullscreen, &toplevel->request_fullscreen);
}

static void xdg_popup_commit(struct wl_listener *listener, void *data) {
    struct AgildoPopup *popup = wl_container_of(listener, popup, commit);
    if (popup->xdg_popup->base->initial_commit) {
        wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
    }
}

static void xdg_popup_destroy(struct wl_listener *listener, void *data) {
    struct AgildoPopup *popup = wl_container_of(listener, popup, destroy);
    wl_list_remove(&popup->commit.link);
    wl_list_remove(&popup->destroy.link);
    free(popup);
}

static void server_new_xdg_popup(struct wl_listener *listener, void *data) {
    struct wlr_xdg_popup *xdg_popup = data;

    struct AgildoPopup *popup = calloc(1, sizeof(*popup));
    if (popup == NULL) {
        return;
    }

    popup->xdg_popup = xdg_popup;

    if (xdg_popup->parent != NULL) {
        struct wlr_xdg_surface *parent =
            wlr_xdg_surface_try_from_wlr_surface(xdg_popup->parent);
        if (parent != NULL && parent->data != NULL) {
            struct wlr_scene_tree *parent_tree = parent->data;
            xdg_popup->base->data =
                wlr_scene_xdg_surface_create(parent_tree, xdg_popup->base);
        }
    }

    popup->commit.notify = xdg_popup_commit;
    wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);

    popup->destroy.notify = xdg_popup_destroy;
    wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

static int handle_signal(int signal_number, void *data) {
    struct AgildoServer *server = data;
    wlr_log(WLR_INFO, "[agildo:signal] Sinal %d recebido: encerrando compositor.", signal_number);
    wl_display_terminate(server->wl_display);
    return 0;
}

static void dispatch_control_command(struct AgildoServer *server, const char *cmd) {
    if (strcmp(cmd, "alt+j") == 0) {
        handle_keybinding(server, WLR_MODIFIER_ALT, XKB_KEY_j);
    } else if (strcmp(cmd, "alt+tab") == 0) {
        handle_keybinding(server, WLR_MODIFIER_ALT, XKB_KEY_Tab);
    } else if (strcmp(cmd, "alt+m") == 0) {
        handle_keybinding(server, WLR_MODIFIER_ALT, XKB_KEY_m);
    } else if (strcmp(cmd, "alt+shift+c") == 0) {
        handle_keybinding(server, WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, XKB_KEY_c);
    } else if (strcmp(cmd, "alt+shift+q") == 0) {
        handle_keybinding(server, WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, XKB_KEY_q);
    } else {
        wlr_log(WLR_DEBUG, "[agildo:control] Comando desconhecido: '%s'", cmd);
    }
}

static int handle_control_fifo(int fd, uint32_t mask, void *data) {
    struct AgildoServer *server = data;
    if ((mask & WL_EVENT_READABLE) == 0) {
        return 0;
    }

    char buf[512];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    if (n <= 0) {
        return 0;
    }
    buf[n] = '\0';

    char *saveptr = NULL;
    char *line = strtok_r(buf, "\n", &saveptr);
    while (line != NULL) {
        size_t len = strlen(line);
        while (len > 0 && isspace((unsigned char)line[len - 1])) {
            line[--len] = '\0';
        }
        while (*line != '\0' && isspace((unsigned char)*line)) {
            ++line;
        }
        if (*line != '\0') {
            dispatch_control_command(server, line);
        }
        line = strtok_r(NULL, "\n", &saveptr);
    }

    return 0;
}

static char *dup_or_null(const char *s) {
    if (s == NULL || s[0] == '\0') {
        return NULL;
    }
    return strdup(s);
}

AgildoBackend *agildo_backend_create(const AgildoConfig *config) {
    bool debug = (config != NULL) && config->debug_logging;
    wlr_log_init(debug ? WLR_DEBUG : WLR_INFO, NULL);

    struct AgildoBackend *backend_wrap = calloc(1, sizeof(*backend_wrap));
    if (backend_wrap == NULL) {
        return NULL;
    }

    struct AgildoServer *server = &backend_wrap->server;
    server->control_fifo_fd = -1;
    wl_list_init(&server->toplevels);
    wl_list_init(&server->keyboards);
    wl_list_init(&server->outputs);

    if (config != NULL) {
        server->xkb_layout = dup_or_null(config->xkb_layout);
        server->xkb_model = dup_or_null(config->xkb_model);
        server->xkb_variant = dup_or_null(config->xkb_variant);
        server->xkb_options = dup_or_null(config->xkb_options);
        server->repeat_rate = config->repeat_rate;
        server->repeat_delay = config->repeat_delay;
    }
    if (server->xkb_layout == NULL) {
        server->xkb_layout = strdup("br");
    }

    server->wl_display = wl_display_create();
    if (server->wl_display == NULL) {
        goto err_fail;
    }

    struct wl_event_loop *loop = wl_display_get_event_loop(server->wl_display);
    server->sigint_source = wl_event_loop_add_signal(loop, SIGINT, handle_signal, server);
    server->sigterm_source = wl_event_loop_add_signal(loop, SIGTERM, handle_signal, server);

    if (config != NULL && config->control_fifo != NULL && config->control_fifo[0] != '\0') {
        server->control_fifo_fd = open(config->control_fifo, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (server->control_fifo_fd < 0) {
            wlr_log_errno(WLR_ERROR, "Falha ao abrir control-fifo %s", config->control_fifo);
            goto err_fail;
        }
        server->control_fifo_source = wl_event_loop_add_fd(
            loop, server->control_fifo_fd, WL_EVENT_READABLE, handle_control_fifo, server
        );
    }

    server->backend = wlr_backend_autocreate(loop, NULL);
    if (server->backend == NULL) {
        wlr_log(WLR_ERROR, "Falha ao criar wlr_backend");
        goto err_fail;
    }

    server->renderer = wlr_renderer_autocreate(server->backend);
    if (server->renderer == NULL) {
        wlr_log(WLR_ERROR, "Falha ao criar wlr_renderer");
        goto err_fail;
    }

    if (!wlr_renderer_init_wl_display(server->renderer, server->wl_display)) {
        wlr_log(WLR_ERROR, "Falha em wlr_renderer_init_wl_display");
        goto err_fail;
    }

    server->allocator = wlr_allocator_autocreate(server->backend, server->renderer);
    if (server->allocator == NULL) {
        wlr_log(WLR_ERROR, "Falha ao criar wlr_allocator");
        goto err_fail;
    }

    wlr_compositor_create(server->wl_display, 5, server->renderer);
    wlr_subcompositor_create(server->wl_display);
    wlr_data_device_manager_create(server->wl_display);
    wlr_primary_selection_v1_device_manager_create(server->wl_display);
    wlr_data_control_manager_v1_create(server->wl_display);
    wlr_ext_data_control_manager_v1_create(server->wl_display, 1);

    server->output_layout = wlr_output_layout_create(server->wl_display);
    if (server->output_layout == NULL) {
        goto err_fail;
    }

    server->scene = wlr_scene_create();
    if (server->scene == NULL) {
        goto err_fail;
    }

    server->bg_tree = wlr_scene_tree_create(&server->scene->tree);
    server->windows_tree = wlr_scene_tree_create(&server->scene->tree);
    if (server->bg_tree == NULL || server->windows_tree == NULL) {
        goto err_fail;
    }

    server->scene_layout =
        wlr_scene_attach_output_layout(server->scene, server->output_layout);

    server->xdg_shell = wlr_xdg_shell_create(server->wl_display, 3);
    if (server->xdg_shell == NULL) {
        goto err_fail;
    }

    server->cursor = wlr_cursor_create();
    if (server->cursor == NULL) {
        goto err_fail;
    }
    wlr_cursor_attach_output_layout(server->cursor, server->output_layout);

    server->cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
    if (server->cursor_mgr == NULL) {
        goto err_fail;
    }
    wlr_xcursor_manager_load(server->cursor_mgr, 1);

    server->seat = wlr_seat_create(server->wl_display, "seat0");
    if (server->seat == NULL) {
        goto err_fail;
    }

    server->new_output.notify = server_new_output;
    wl_signal_add(&server->backend->events.new_output, &server->new_output);

    server->new_xdg_toplevel.notify = server_new_xdg_toplevel;
    wl_signal_add(&server->xdg_shell->events.new_toplevel, &server->new_xdg_toplevel);

    server->new_xdg_popup.notify = server_new_xdg_popup;
    wl_signal_add(&server->xdg_shell->events.new_popup, &server->new_xdg_popup);

    server->cursor_motion.notify = server_cursor_motion;
    wl_signal_add(&server->cursor->events.motion, &server->cursor_motion);

    server->cursor_motion_absolute.notify = server_cursor_motion_absolute;
    wl_signal_add(
        &server->cursor->events.motion_absolute, &server->cursor_motion_absolute
    );

    server->cursor_button.notify = server_cursor_button;
    wl_signal_add(&server->cursor->events.button, &server->cursor_button);

    server->cursor_axis.notify = server_cursor_axis;
    wl_signal_add(&server->cursor->events.axis, &server->cursor_axis);

    server->cursor_frame.notify = server_cursor_frame;
    wl_signal_add(&server->cursor->events.frame, &server->cursor_frame);

    server->new_input.notify = server_new_input;
    wl_signal_add(&server->backend->events.new_input, &server->new_input);

    server->request_cursor.notify = seat_request_cursor;
    wl_signal_add(&server->seat->events.request_set_cursor, &server->request_cursor);

    server->request_set_selection.notify = seat_request_set_selection;
    wl_signal_add(
        &server->seat->events.request_set_selection, &server->request_set_selection
    );

    server->request_set_primary_selection.notify = seat_request_set_primary_selection;
    wl_signal_add(
        &server->seat->events.request_set_primary_selection,
        &server->request_set_primary_selection
    );

    server->listeners_attached = true;
    return backend_wrap;

err_fail:
    agildo_backend_destroy(backend_wrap);
    return NULL;
}

bool agildo_backend_start(AgildoBackend *backend, const char **out_socket_name) {
    if (backend == NULL) {
        return false;
    }

    struct AgildoServer *server = &backend->server;
    const char *socket = wl_display_add_socket_auto(server->wl_display);
    if (socket == NULL) {
        wlr_log(WLR_ERROR, "Falha em wl_display_add_socket_auto");
        return false;
    }

    if (!wlr_backend_start(server->backend)) {
        wlr_log(WLR_ERROR, "Falha ao iniciar wlr_backend");
        return false;
    }

    if (out_socket_name != NULL) {
        *out_socket_name = socket;
    }

    return true;
}

void agildo_backend_run(AgildoBackend *backend) {
    if (backend == NULL) {
        return;
    }
    wl_display_run(backend->server.wl_display);
}

void agildo_backend_request_quit(AgildoBackend *backend) {
    if (backend == NULL || backend->server.wl_display == NULL) {
        return;
    }
    wl_display_terminate(backend->server.wl_display);
}

void agildo_backend_destroy(AgildoBackend *backend) {
    if (backend == NULL) {
        return;
    }

    struct AgildoServer *server = &backend->server;
    server->destroying = true;

    if (server->control_fifo_source != NULL) {
        wl_event_source_remove(server->control_fifo_source);
        server->control_fifo_source = NULL;
    }
    if (server->control_fifo_fd >= 0) {
        close(server->control_fifo_fd);
        server->control_fifo_fd = -1;
    }
    if (server->sigint_source != NULL) {
        wl_event_source_remove(server->sigint_source);
        server->sigint_source = NULL;
    }
    if (server->sigterm_source != NULL) {
        wl_event_source_remove(server->sigterm_source);
        server->sigterm_source = NULL;
    }

    if (server->wl_display != NULL) {
        wl_display_destroy_clients(server->wl_display);
    }

    if (server->listeners_attached) {
        wl_list_remove(&server->new_output.link);
        wl_list_remove(&server->new_xdg_toplevel.link);
        wl_list_remove(&server->new_xdg_popup.link);
        wl_list_remove(&server->cursor_motion.link);
        wl_list_remove(&server->cursor_motion_absolute.link);
        wl_list_remove(&server->cursor_button.link);
        wl_list_remove(&server->cursor_axis.link);
        wl_list_remove(&server->cursor_frame.link);
        wl_list_remove(&server->new_input.link);
        wl_list_remove(&server->request_cursor.link);
        wl_list_remove(&server->request_set_selection.link);
        wl_list_remove(&server->request_set_primary_selection.link);
        server->listeners_attached = false;
    }

    if (server->cursor_mgr != NULL) {
        wlr_xcursor_manager_destroy(server->cursor_mgr);
        server->cursor_mgr = NULL;
    }

    if (server->cursor != NULL) {
        wlr_cursor_destroy(server->cursor);
        server->cursor = NULL;
    }

    if (server->backend != NULL) {
        wlr_backend_destroy(server->backend);
        server->backend = NULL;
    }

    if (server->scene != NULL) {
        wlr_scene_node_destroy(&server->scene->tree.node);
        server->scene = NULL;
    }

    if (server->allocator != NULL) {
        wlr_allocator_destroy(server->allocator);
        server->allocator = NULL;
    }

    if (server->renderer != NULL) {
        wlr_renderer_destroy(server->renderer);
        server->renderer = NULL;
    }

    if (server->wl_display != NULL) {
        wl_display_destroy(server->wl_display);
        server->wl_display = NULL;
    }

    free(server->xkb_layout);
    free(server->xkb_model);
    free(server->xkb_variant);
    free(server->xkb_options);
    free(backend);

    wlr_log(WLR_INFO, "[agildo:shutdown] Encerramento concluido.");
}
