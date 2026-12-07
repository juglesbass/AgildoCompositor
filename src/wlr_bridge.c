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
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/box.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

#define AGILDO_LAYER_COUNT 4

enum AgildoCursorMode {
    AGILDO_CURSOR_PASSTHROUGH = 0,
    AGILDO_CURSOR_MOVE,
    AGILDO_CURSOR_RESIZE,
};

enum AgildoSceneNodeKind {
    AGILDO_NODE_TOPLEVEL = 1,
    AGILDO_NODE_LAYER = 2,
};

struct AgildoSceneData {
    enum AgildoSceneNodeKind kind;
    void *ptr;
};

struct AgildoToplevel;
struct AgildoLayerSurface;

struct AgildoServer {
    struct wl_display *wl_display;
    struct wlr_backend *backend;
    struct wlr_renderer *renderer;
    struct wlr_allocator *allocator;
    struct wlr_scene *scene;
    struct wlr_scene_output_layout *scene_layout;
    struct wlr_scene_tree *bg_tree;
    struct wlr_scene_tree *layer_trees[AGILDO_LAYER_COUNT];
    struct wlr_scene_tree *windows_tree;
    struct wlr_scene_tree *popup_tree;

    struct wlr_xdg_shell *xdg_shell;
    struct wl_listener new_xdg_toplevel;
    struct wl_listener new_xdg_popup;
    struct wl_list toplevels;
    struct AgildoToplevel *focused_toplevel;
    uint32_t next_toplevel_id;

    struct wlr_layer_shell_v1 *layer_shell;
    struct wl_listener new_layer_surface;
    struct AgildoLayerSurface *focused_layer;

    struct wlr_foreign_toplevel_manager_v1 *foreign_toplevel_manager;
    struct wl_listener client_created;

    struct wlr_xdg_output_manager_v1 *xdg_output_manager;
    struct wlr_output_manager_v1 *output_manager;
    struct wl_listener output_manager_apply;
    struct wl_listener output_manager_test;
    struct wl_listener output_layout_change;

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
    struct wlr_box usable_area;
    struct wl_list layers[AGILDO_LAYER_COUNT];
    struct wl_listener frame;
    struct wl_listener request_state;
    struct wl_listener destroy;
};

struct AgildoLayerSurface {
    struct wl_list link;
    struct AgildoServer *server;
    struct AgildoOutput *output;
    struct wlr_layer_surface_v1 *layer_surface;
    struct wlr_scene_layer_surface_v1 *scene_layer;
    struct wlr_scene_tree *popups;
    struct AgildoSceneData scene_data;
    enum zwlr_layer_shell_v1_layer current_layer;
    bool mapped;

    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener commit;
    struct wl_listener destroy;
    struct wl_listener new_popup;
};

struct AgildoLayerPopup {
    struct wlr_xdg_popup *xdg_popup;
    struct wl_listener commit;
    struct wl_listener destroy;
};

struct AgildoToplevel {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_xdg_toplevel *xdg_toplevel;
    struct wlr_scene_tree *scene_tree;
    struct wlr_scene_rect *backdrop;
    struct wlr_scene_tree *xdg_tree;
    struct AgildoSceneData scene_data;
    uint32_t id;
    bool mapped;
    bool maximized;
    bool minimized;
    bool has_saved_geometry;
    struct wlr_box saved_geometry;
    bool has_minimize_target;
    struct wlr_box minimize_target_local;
    struct wlr_box minimize_target;
    int last_logged_width;
    int last_logged_height;

    struct wlr_output *foreign_output;
    struct wlr_foreign_toplevel_handle_v1 *foreign_handle;

    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener commit;
    struct wl_listener destroy;
    struct wl_listener request_move;
    struct wl_listener request_resize;
    struct wl_listener request_maximize;
    struct wl_listener request_fullscreen;
    struct wl_listener request_minimize;
    struct wl_listener set_title;
    struct wl_listener set_app_id;

    struct wl_listener foreign_request_activate;
    struct wl_listener foreign_request_minimize;
    struct wl_listener foreign_request_maximize;
    struct wl_listener foreign_request_fullscreen;
    struct wl_listener foreign_request_close;
    struct wl_listener foreign_set_rectangle;
};

struct AgildoClientWatch {
    struct wl_client *client;
    struct wl_listener resource_created;
    struct wl_listener client_destroy;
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

static void focus_toplevel(struct AgildoToplevel *toplevel);
static void arrange_layers(struct AgildoOutput *output);
static void update_output_manager_config(struct AgildoServer *server);
static void update_toplevel_backdrop(struct AgildoToplevel *toplevel);

static struct AgildoOutput *get_primary_output(struct AgildoServer *server) {
    struct wlr_output *wlr_output =
        wlr_output_layout_output_at(server->output_layout, server->cursor->x, server->cursor->y);
    if (wlr_output == NULL) {
        wlr_output = wlr_output_layout_get_center_output(server->output_layout);
    }
    if (wlr_output != NULL && wlr_output->data != NULL) {
        return (struct AgildoOutput *)wlr_output->data;
    }
    if (!wl_list_empty(&server->outputs)) {
        struct AgildoOutput *first =
            wl_container_of(server->outputs.next, first, link);
        return first;
    }
    return NULL;
}

static struct AgildoOutput *get_toplevel_output(struct AgildoToplevel *toplevel) {
    struct AgildoServer *server = toplevel->server;
    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    double cx = toplevel->scene_tree->node.x + geo.x + geo.width * 0.5;
    double cy = toplevel->scene_tree->node.y + geo.y + geo.height * 0.5;

    struct wlr_output *output =
        wlr_output_layout_output_at(server->output_layout, cx, cy);
    if (output == NULL) {
        output = wlr_output_layout_get_center_output(server->output_layout);
    }
    if (output != NULL && output->data != NULL) {
        return (struct AgildoOutput *)output->data;
    }
    if (!wl_list_empty(&server->outputs)) {
        struct AgildoOutput *first =
            wl_container_of(server->outputs.next, first, link);
        return first;
    }
    return NULL;
}

static bool get_output_full_box(struct AgildoOutput *output, struct wlr_box *out_box) {
    if (output == NULL || output->wlr_output == NULL) {
        return false;
    }
    wlr_output_layout_get_box(output->server->output_layout, output->wlr_output, out_box);
    if (out_box->width <= 0 || out_box->height <= 0) {
        wlr_output_effective_resolution(
            output->wlr_output, &out_box->width, &out_box->height
        );
    }
    return out_box->width > 0 && out_box->height > 0;
}

static bool get_toplevel_usable_box(
    struct AgildoToplevel *toplevel,
    struct wlr_box *out_box
) {
    struct AgildoOutput *output = get_toplevel_output(toplevel);
    if (output == NULL) {
        return false;
    }
    if (output->usable_area.width > 0 && output->usable_area.height > 0) {
        *out_box = output->usable_area;
        return true;
    }
    return get_output_full_box(output, out_box);
}

static void keyboard_send_enter_surface(
    struct AgildoServer *server,
    struct wlr_surface *surface
) {
    struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
    if (keyboard != NULL) {
        wlr_seat_keyboard_notify_enter(
            server->seat,
            surface,
            keyboard->keycodes,
            keyboard->num_keycodes,
            &keyboard->modifiers
        );
    }
}

static void focus_layer_surface(struct AgildoLayerSurface *layer) {
    if (layer == NULL || layer->server == NULL ||
        layer->server->destroying || !layer->mapped) {
        return;
    }

    struct AgildoServer *server = layer->server;
    if (layer->layer_surface->current.keyboard_interactive ==
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
        return;
    }

    if (server->focused_toplevel != NULL) {
        wlr_xdg_toplevel_set_activated(server->focused_toplevel->xdg_toplevel, false);
        if (server->focused_toplevel->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(
                server->focused_toplevel->foreign_handle, false
            );
        }
    }

    server->focused_layer = layer;
    keyboard_send_enter_surface(server, layer->layer_surface->surface);
    wlr_log(
        WLR_DEBUG,
        "[agildo:layer_focus] namespace='%s' layer=%u interactivity=%u",
        layer->layer_surface->namespace ? layer->layer_surface->namespace : "",
        layer->current_layer,
        layer->layer_surface->current.keyboard_interactive
    );
}

static struct AgildoToplevel *find_next_visible_toplevel(
    struct AgildoServer *server,
    struct AgildoToplevel *exclude
) {
    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        if (t != exclude && t->mapped && !t->minimized) {
            return t;
        }
    }
    return NULL;
}

static void clear_layer_focus(struct AgildoServer *server) {
    if (server->focused_layer == NULL) {
        return;
    }

    server->focused_layer = NULL;
    if (server->destroying) {
        return;
    }

    struct AgildoToplevel *target = server->focused_toplevel;
    if (target == NULL || !target->mapped || target->minimized) {
        target = find_next_visible_toplevel(server, NULL);
    }

    if (target != NULL) {
        wlr_xdg_toplevel_set_activated(target->xdg_toplevel, true);
        if (target->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(target->foreign_handle, true);
        }
        server->focused_toplevel = target;
        keyboard_send_enter_surface(server, target->xdg_toplevel->base->surface);
    } else {
        wlr_seat_keyboard_clear_focus(server->seat);
    }
}

static struct AgildoLayerSurface *find_exclusive_layer(struct AgildoServer *server) {
    static const enum zwlr_layer_shell_v1_layer check_layers[2] = {
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP,
    };

    struct AgildoOutput *output = NULL;
    wl_list_for_each(output, &server->outputs, link) {
        for (size_t i = 0; i < 2; ++i) {
            struct AgildoLayerSurface *layer = NULL;
            wl_list_for_each(layer, &output->layers[check_layers[i]], link) {
                if (layer->mapped &&
                    layer->layer_surface->current.keyboard_interactive ==
                        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
                    return layer;
                }
            }
        }
    }
    return NULL;
}

static void update_exclusive_layer_focus(struct AgildoServer *server) {
    if (server->destroying) {
        return;
    }

    struct AgildoLayerSurface *exclusive = find_exclusive_layer(server);
    if (exclusive != NULL) {
        if (server->focused_layer != exclusive) {
            focus_layer_surface(exclusive);
        }
        return;
    }

    if (server->focused_layer != NULL &&
        (!server->focused_layer->mapped ||
         server->focused_layer->layer_surface->current.keyboard_interactive ==
             ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE ||
         server->focused_layer->layer_surface->current.keyboard_interactive ==
             ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE)) {
        clear_layer_focus(server);
    }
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
        struct wlr_box usable_box = {0};
        if (!get_toplevel_usable_box(toplevel, &usable_box)) {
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

        wlr_scene_node_set_position(&toplevel->scene_tree->node, usable_box.x, usable_box.y);
        wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, true);
        wlr_xdg_toplevel_set_size(
            toplevel->xdg_toplevel, usable_box.width, usable_box.height
        );
        if (toplevel->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_maximized(toplevel->foreign_handle, true);
        }

        wlr_log(
            WLR_DEBUG,
            "[agildo:maximize] id=%u maximized=1 saved=(%d,%d %dx%d) target=(%d,%d %dx%d)",
            toplevel->id,
            toplevel->saved_geometry.x,
            toplevel->saved_geometry.y,
            toplevel->saved_geometry.width,
            toplevel->saved_geometry.height,
            usable_box.x,
            usable_box.y,
            usable_box.width,
            usable_box.height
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
        if (toplevel->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_maximized(toplevel->foreign_handle, false);
        }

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
        toplevel->server->destroying || !toplevel->mapped || toplevel->minimized) {
        return;
    }

    struct AgildoServer *server = toplevel->server;
    if (find_exclusive_layer(server) != NULL) {
        return;
    }
    if (server->focused_layer != NULL) {
        server->focused_layer = NULL;
    }

    struct AgildoToplevel *prev = server->focused_toplevel;
    struct wlr_surface *surface = toplevel->xdg_toplevel->base->surface;

    if (prev == toplevel &&
        server->seat->keyboard_state.focused_surface == surface) {
        wlr_scene_node_raise_to_top(&toplevel->scene_tree->node);
        wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, true);
        if (toplevel->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(toplevel->foreign_handle, true);
        }
        return;
    }

    uint32_t prev_id = 0;
    if (prev != NULL && prev != toplevel) {
        prev_id = prev->id;
        wlr_xdg_toplevel_set_activated(prev->xdg_toplevel, false);
        if (prev->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(prev->foreign_handle, false);
        }
    }

    wlr_scene_node_raise_to_top(&toplevel->scene_tree->node);
    wl_list_remove(&toplevel->link);
    wl_list_insert(&server->toplevels, &toplevel->link);
    wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, true);
    if (toplevel->foreign_handle != NULL) {
        wlr_foreign_toplevel_handle_v1_set_activated(toplevel->foreign_handle, true);
    }
    server->focused_toplevel = toplevel;

    keyboard_send_enter_surface(server, surface);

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

static void reset_cursor_mode(struct AgildoServer *server) {
    server->cursor_mode = AGILDO_CURSOR_PASSTHROUGH;
    server->grabbed_toplevel = NULL;
    server->compositor_grab = false;
    server->resize_edges = 0;
}

static void set_toplevel_minimized(struct AgildoToplevel *toplevel, bool minimize) {
    if (toplevel == NULL || toplevel->server == NULL || !toplevel->mapped) {
        return;
    }

    struct AgildoServer *server = toplevel->server;
    if (toplevel->minimized == minimize) {
        return;
    }

    toplevel->minimized = minimize;
    wlr_scene_node_set_enabled(&toplevel->scene_tree->node, !minimize);

    const char *app_id = toplevel->xdg_toplevel->app_id
        ? toplevel->xdg_toplevel->app_id
        : "";

    if (minimize) {
        if (toplevel == server->grabbed_toplevel) {
            reset_cursor_mode(server);
        }
        if (toplevel->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_minimized(toplevel->foreign_handle, true);
            wlr_foreign_toplevel_handle_v1_set_activated(toplevel->foreign_handle, false);
        }
        if (server->focused_toplevel == toplevel) {
            wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, false);
            server->focused_toplevel = NULL;
            if (!server->destroying && server->focused_layer == NULL) {
                wlr_seat_keyboard_clear_focus(server->seat);
                struct AgildoToplevel *next = find_next_visible_toplevel(server, toplevel);
                if (next != NULL) {
                    focus_toplevel(next);
                }
            }
        }
        wlr_log(
            WLR_DEBUG,
            "[agildo:minimize] id=%u app_id='%s' minimized=1 handle_alive=%d",
            toplevel->id,
            app_id,
            toplevel->foreign_handle != NULL ? 1 : 0
        );
    } else {
        update_toplevel_backdrop(toplevel);
        if (toplevel->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_minimized(toplevel->foreign_handle, false);
        }
        if (server->focused_layer != NULL &&
            server->focused_layer->layer_surface->current.keyboard_interactive ==
                ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
            server->focused_layer = NULL;
        }
        wlr_log(
            WLR_DEBUG,
            "[agildo:minimize] id=%u app_id='%s' minimized=0 handle_alive=%d",
            toplevel->id,
            app_id,
            toplevel->foreign_handle != NULL ? 1 : 0
        );
        focus_toplevel(toplevel);
    }
}

static void cycle_focus(struct AgildoServer *server) {
    int visible_count = 0;
    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        if (t->mapped && !t->minimized) {
            visible_count++;
        }
    }

    if (visible_count < 2) {
        wlr_log(
            WLR_DEBUG,
            "[agildo:cycle] Apenas %d janela(s) visivel(eis), alternancia ignorada.",
            visible_count
        );
        return;
    }

    struct AgildoToplevel *current = find_next_visible_toplevel(server, NULL);
    if (current == NULL) {
        return;
    }

    wl_list_remove(&current->link);
    wl_list_insert(server->toplevels.prev, &current->link);

    struct AgildoToplevel *next = find_next_visible_toplevel(server, NULL);
    if (next == NULL || next == current) {
        return;
    }

    wlr_log(
        WLR_DEBUG,
        "[agildo:cycle] Alternando foco: %u -> %u (total=%d)",
        current->id,
        next->id,
        visible_count
    );
    focus_toplevel(next);
}

static void desktop_node_at(
    struct AgildoServer *server,
    double lx,
    double ly,
    struct wlr_surface **surface,
    double *sx,
    double *sy,
    struct AgildoToplevel **out_toplevel,
    struct AgildoLayerSurface **out_layer
) {
    *surface = NULL;
    *out_toplevel = NULL;
    *out_layer = NULL;

    struct wlr_scene_node *node =
        wlr_scene_node_at(&server->scene->tree.node, lx, ly, sx, sy);
    if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER) {
        return;
    }

    struct wlr_scene_buffer *scene_buffer = wlr_scene_buffer_from_node(node);
    struct wlr_scene_surface *scene_surface =
        wlr_scene_surface_try_from_buffer(scene_buffer);
    if (scene_surface == NULL) {
        return;
    }

    *surface = scene_surface->surface;

    struct wlr_scene_tree *tree = node->parent;
    while (tree != NULL && tree->node.data == NULL) {
        tree = tree->node.parent;
    }
    if (tree == NULL) {
        return;
    }

    struct AgildoSceneData *tag = (struct AgildoSceneData *)tree->node.data;
    if (tag->kind == AGILDO_NODE_TOPLEVEL) {
        *out_toplevel = (struct AgildoToplevel *)tag->ptr;
    } else if (tag->kind == AGILDO_NODE_LAYER) {
        *out_layer = (struct AgildoLayerSurface *)tag->ptr;
    }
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
        if (toplevel->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_maximized(toplevel->foreign_handle, false);
        }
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
    struct AgildoToplevel *toplevel = NULL;
    struct AgildoLayerSurface *layer = NULL;
    desktop_node_at(
        server, server->cursor->x, server->cursor->y, &surface, &sx, &sy, &toplevel, &layer
    );

    if (surface == NULL) {
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
        wlr_seat_pointer_clear_focus(seat);
        return;
    }

    wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
    wlr_seat_pointer_notify_motion(seat, time, sx, sy);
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
    struct AgildoToplevel *toplevel = NULL;
    struct AgildoLayerSurface *layer = NULL;
    desktop_node_at(
        server, server->cursor->x, server->cursor->y, &surface, &sx, &sy, &toplevel, &layer
    );

    if (layer != NULL) {
        if (layer->layer_surface->current.keyboard_interactive ==
                ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND ||
            layer->layer_surface->current.keyboard_interactive ==
                ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
            focus_layer_surface(layer);
        }
    } else if (toplevel != NULL) {
        if (find_exclusive_layer(server) == NULL) {
            focus_toplevel(toplevel);
        }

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
    } else if (find_exclusive_layer(server) == NULL &&
               server->focused_layer != NULL &&
               server->focused_layer->layer_surface->current.keyboard_interactive ==
                   ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
        clear_layer_focus(server);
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

static void arrange_layer_list(
    struct AgildoOutput *output,
    enum zwlr_layer_shell_v1_layer layer_id,
    const struct wlr_box *full_area,
    struct wlr_box *usable_area,
    bool exclusive
) {
    struct AgildoLayerSurface *layer = NULL;
    wl_list_for_each(layer, &output->layers[layer_id], link) {
        if (!layer->layer_surface->initialized) {
            continue;
        }
        bool is_exclusive = layer->layer_surface->current.exclusive_zone > 0;
        if (is_exclusive != exclusive) {
            continue;
        }

        wlr_scene_layer_surface_v1_configure(layer->scene_layer, full_area, usable_area);
        if (layer->popups != NULL) {
            wlr_scene_node_set_position(
                &layer->popups->node,
                layer->scene_layer->tree->node.x,
                layer->scene_layer->tree->node.y
            );
        }
    }
}

static void arrange_layers(struct AgildoOutput *output) {
    if (output == NULL || output->server == NULL || output->server->destroying) {
        return;
    }

    struct AgildoServer *server = output->server;
    struct wlr_box full_area = {0};
    if (!get_output_full_box(output, &full_area)) {
        return;
    }

    struct wlr_box usable_area = full_area;
    static const enum zwlr_layer_shell_v1_layer order[AGILDO_LAYER_COUNT] = {
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP,
        ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM,
        ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND,
    };

    for (size_t i = 0; i < AGILDO_LAYER_COUNT; ++i) {
        arrange_layer_list(output, order[i], &full_area, &usable_area, true);
    }
    for (size_t i = 0; i < AGILDO_LAYER_COUNT; ++i) {
        arrange_layer_list(output, order[i], &full_area, &usable_area, false);
    }

    if (usable_area.width < 100) {
        usable_area.width = full_area.width;
    }
    if (usable_area.height < 100) {
        usable_area.height = full_area.height;
    }

    bool changed = output->usable_area.x != usable_area.x ||
        output->usable_area.y != usable_area.y ||
        output->usable_area.width != usable_area.width ||
        output->usable_area.height != usable_area.height;

    output->usable_area = usable_area;

    if (changed) {
        wlr_log(
            WLR_DEBUG,
            "[agildo:usable_area] output=%s area=(%d,%d %dx%d)",
            output->wlr_output->name ? output->wlr_output->name : "",
            usable_area.x,
            usable_area.y,
            usable_area.width,
            usable_area.height
        );

        struct AgildoToplevel *toplevel = NULL;
        wl_list_for_each(toplevel, &server->toplevels, link) {
            if (toplevel->maximized && get_toplevel_output(toplevel) == output) {
                wlr_scene_node_set_position(
                    &toplevel->scene_tree->node, usable_area.x, usable_area.y
                );
                wlr_xdg_toplevel_set_size(
                    toplevel->xdg_toplevel, usable_area.width, usable_area.height
                );
            }
        }
    }

    update_exclusive_layer_focus(server);
}

static void layer_surface_map(struct wl_listener *listener, void *data) {
    struct AgildoLayerSurface *layer = wl_container_of(listener, layer, map);
    layer->mapped = true;

    wlr_log(
        WLR_DEBUG,
        "[agildo:layer_map] namespace='%s' layer=%u exclusive=%d",
        layer->layer_surface->namespace ? layer->layer_surface->namespace : "",
        layer->current_layer,
        layer->layer_surface->current.exclusive_zone
    );

    if (layer->output != NULL) {
        arrange_layers(layer->output);
    }
    if (layer->layer_surface->current.keyboard_interactive ==
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
        update_exclusive_layer_focus(layer->server);
    }
}

static void layer_surface_unmap(struct wl_listener *listener, void *data) {
    struct AgildoLayerSurface *layer = wl_container_of(listener, layer, unmap);
    struct AgildoServer *server = layer->server;
    layer->mapped = false;

    if (server->focused_layer == layer) {
        clear_layer_focus(server);
    }
    if (layer->output != NULL) {
        arrange_layers(layer->output);
    }
}

static void layer_surface_commit(struct wl_listener *listener, void *data) {
    struct AgildoLayerSurface *layer = wl_container_of(listener, layer, commit);
    struct wlr_layer_surface_v1 *wlr_ls = layer->layer_surface;

    if (layer->output == NULL || !wlr_ls->initialized) {
        return;
    }

    uint32_t committed = wlr_ls->current.committed;
    if ((committed & WLR_LAYER_SURFACE_V1_STATE_LAYER) != 0 &&
        wlr_ls->current.layer < AGILDO_LAYER_COUNT &&
        layer->current_layer != wlr_ls->current.layer) {
        layer->current_layer = wlr_ls->current.layer;
        wlr_scene_node_reparent(
            &layer->scene_layer->tree->node,
            layer->server->layer_trees[layer->current_layer]
        );
        wl_list_remove(&layer->link);
        wl_list_insert(&layer->output->layers[layer->current_layer], &layer->link);
    }

    if (wlr_ls->initial_commit || committed != 0) {
        arrange_layers(layer->output);
    }
}

static void layer_surface_destroy(struct wl_listener *listener, void *data) {
    struct AgildoLayerSurface *layer = wl_container_of(listener, layer, destroy);
    struct AgildoServer *server = layer->server;
    struct AgildoOutput *output = layer->output;

    if (server->focused_layer == layer) {
        clear_layer_focus(server);
    }

    layer->layer_surface->data = NULL;
    wl_list_remove(&layer->map.link);
    wl_list_remove(&layer->unmap.link);
    wl_list_remove(&layer->commit.link);
    wl_list_remove(&layer->destroy.link);
    wl_list_remove(&layer->new_popup.link);
    wl_list_remove(&layer->link);

    if (layer->popups != NULL && server->scene != NULL && !server->destroying) {
        wlr_scene_node_destroy(&layer->popups->node);
        layer->popups = NULL;
    }

    free(layer);

    if (output != NULL && !server->destroying) {
        arrange_layers(output);
    }
}

static void layer_popup_commit(struct wl_listener *listener, void *data) {
    struct AgildoLayerPopup *popup = wl_container_of(listener, popup, commit);
    struct wlr_xdg_surface *xdg_surface = popup->xdg_popup->base;

    if (!xdg_surface->initial_commit) {
        return;
    }

    if (popup->xdg_popup->parent != NULL) {
        struct wlr_layer_surface_v1 *parent_ls =
            wlr_layer_surface_v1_try_from_wlr_surface(popup->xdg_popup->parent);
        if (parent_ls != NULL && parent_ls->data != NULL) {
            struct AgildoLayerSurface *layer = parent_ls->data;
            struct wlr_box full_area = {0};
            if (layer->output != NULL && get_output_full_box(layer->output, &full_area)) {
                struct wlr_box box = {
                    .x = full_area.x - layer->scene_layer->tree->node.x,
                    .y = full_area.y - layer->scene_layer->tree->node.y,
                    .width = full_area.width,
                    .height = full_area.height,
                };
                wlr_xdg_popup_unconstrain_from_box(popup->xdg_popup, &box);
            }
        }
    }

    wlr_xdg_surface_schedule_configure(xdg_surface);
}

static void layer_popup_destroy(struct wl_listener *listener, void *data) {
    struct AgildoLayerPopup *popup = wl_container_of(listener, popup, destroy);
    wl_list_remove(&popup->commit.link);
    wl_list_remove(&popup->destroy.link);
    free(popup);
}

static void layer_surface_new_popup(struct wl_listener *listener, void *data) {
    struct AgildoLayerSurface *layer = wl_container_of(listener, layer, new_popup);
    struct wlr_xdg_popup *xdg_popup = data;

    struct AgildoLayerPopup *popup = calloc(1, sizeof(*popup));
    if (popup == NULL) {
        return;
    }

    popup->xdg_popup = xdg_popup;
    if (layer->popups != NULL) {
        xdg_popup->base->data =
            wlr_scene_xdg_surface_create(layer->popups, xdg_popup->base);
    }

    popup->commit.notify = layer_popup_commit;
    wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);

    popup->destroy.notify = layer_popup_destroy;
    wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

static void server_new_layer_surface(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, new_layer_surface);
    struct wlr_layer_surface_v1 *layer_surface = data;

    if (layer_surface->output == NULL) {
        struct AgildoOutput *primary = get_primary_output(server);
        if (primary == NULL) {
            wlr_layer_surface_v1_destroy(layer_surface);
            return;
        }
        layer_surface->output = primary->wlr_output;
    }

    struct AgildoOutput *output = (struct AgildoOutput *)layer_surface->output->data;
    if (output == NULL) {
        wlr_layer_surface_v1_destroy(layer_surface);
        return;
    }

    enum zwlr_layer_shell_v1_layer layer_id = layer_surface->pending.layer;
    if (layer_id >= AGILDO_LAYER_COUNT) {
        layer_id = ZWLR_LAYER_SHELL_V1_LAYER_TOP;
    }

    struct AgildoLayerSurface *layer = calloc(1, sizeof(*layer));
    if (layer == NULL) {
        wlr_layer_surface_v1_destroy(layer_surface);
        return;
    }

    layer->server = server;
    layer->output = output;
    layer->layer_surface = layer_surface;
    layer->current_layer = layer_id;
    layer->scene_data.kind = AGILDO_NODE_LAYER;
    layer->scene_data.ptr = layer;

    layer->scene_layer = wlr_scene_layer_surface_v1_create(
        server->layer_trees[layer_id], layer_surface
    );
    if (layer->scene_layer == NULL) {
        free(layer);
        wlr_layer_surface_v1_destroy(layer_surface);
        return;
    }

    layer->popups = wlr_scene_tree_create(server->popup_tree);
    if (layer->popups != NULL) {
        layer->popups->node.data = &layer->scene_data;
    }

    layer->scene_layer->tree->node.data = &layer->scene_data;
    layer_surface->data = layer;

    layer->map.notify = layer_surface_map;
    wl_signal_add(&layer_surface->surface->events.map, &layer->map);

    layer->unmap.notify = layer_surface_unmap;
    wl_signal_add(&layer_surface->surface->events.unmap, &layer->unmap);

    layer->commit.notify = layer_surface_commit;
    wl_signal_add(&layer_surface->surface->events.commit, &layer->commit);

    layer->destroy.notify = layer_surface_destroy;
    wl_signal_add(&layer_surface->events.destroy, &layer->destroy);

    layer->new_popup.notify = layer_surface_new_popup;
    wl_signal_add(&layer_surface->events.new_popup, &layer->new_popup);

    wl_list_insert(&output->layers[layer_id], &layer->link);
}

static void update_output_manager_config(struct AgildoServer *server) {
    if (server->destroying || server->output_manager == NULL) {
        return;
    }

    struct wlr_output_configuration_v1 *config = wlr_output_configuration_v1_create();
    if (config == NULL) {
        return;
    }

    struct AgildoOutput *output = NULL;
    wl_list_for_each(output, &server->outputs, link) {
        struct wlr_output_configuration_head_v1 *head =
            wlr_output_configuration_head_v1_create(config, output->wlr_output);
        if (head == NULL) {
            wlr_output_configuration_v1_destroy(config);
            return;
        }

        struct wlr_output_layout_output *l_output =
            wlr_output_layout_get(server->output_layout, output->wlr_output);
        if (l_output != NULL) {
            head->state.x = l_output->x;
            head->state.y = l_output->y;
        }
    }

    wlr_output_manager_v1_set_configuration(server->output_manager, config);
}

static void apply_or_test_output_config(
    struct AgildoServer *server,
    struct wlr_output_configuration_v1 *config,
    bool apply
) {
    size_t states_len = 0;
    struct wlr_backend_output_state *states =
        wlr_output_configuration_v1_build_state(config, &states_len);
    if (states == NULL && states_len > 0) {
        wlr_output_configuration_v1_send_failed(config);
        wlr_output_configuration_v1_destroy(config);
        return;
    }

    bool ok = true;
    if (states_len > 0) {
        ok = apply
            ? wlr_backend_commit(server->backend, states, states_len)
            : wlr_backend_test(server->backend, states, states_len);
        for (size_t i = 0; i < states_len; ++i) {
            wlr_output_state_finish(&states[i].base);
        }
    }
    free(states);

    if (ok && apply) {
        struct wlr_output_configuration_head_v1 *head = NULL;
        wl_list_for_each(head, &config->heads, link) {
            struct wlr_output *wlr_output = head->state.output;
            if (head->state.enabled) {
                wlr_output_layout_add(
                    server->output_layout, wlr_output, head->state.x, head->state.y
                );
            } else {
                wlr_output_layout_remove(server->output_layout, wlr_output);
            }

            if (wlr_output->data != NULL) {
                struct AgildoOutput *output = (struct AgildoOutput *)wlr_output->data;
                if (output->bg_rect != NULL) {
                    int eff_w = 0;
                    int eff_h = 0;
                    wlr_output_effective_resolution(wlr_output, &eff_w, &eff_h);
                    wlr_scene_rect_set_size(output->bg_rect, eff_w, eff_h);
                    wlr_scene_node_set_position(
                        &output->bg_rect->node, head->state.x, head->state.y
                    );
                }
                arrange_layers(output);
            }
        }
        update_output_manager_config(server);
    }

    if (ok) {
        wlr_output_configuration_v1_send_succeeded(config);
    } else {
        wlr_output_configuration_v1_send_failed(config);
    }
    wlr_output_configuration_v1_destroy(config);
}

static void handle_output_manager_apply(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, output_manager_apply);
    apply_or_test_output_config(server, data, true);
}

static void handle_output_manager_test(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, output_manager_test);
    apply_or_test_output_config(server, data, false);
}

static void handle_output_layout_change(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, output_layout_change);
    update_output_manager_config(server);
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

        arrange_layers(output);

        struct AgildoToplevel *toplevel = NULL;
        wl_list_for_each(toplevel, &output->server->toplevels, link) {
            if (toplevel->maximized && get_toplevel_output(toplevel) == output) {
                struct wlr_box usable_box = {0};
                if (get_toplevel_usable_box(toplevel, &usable_box)) {
                    wlr_scene_node_set_position(
                        &toplevel->scene_tree->node, usable_box.x, usable_box.y
                    );
                    wlr_xdg_toplevel_set_size(
                        toplevel->xdg_toplevel, usable_box.width, usable_box.height
                    );
                }
            }
        }

        update_output_manager_config(output->server);
    }
}

static void output_destroy(struct wl_listener *listener, void *data) {
    struct AgildoOutput *output = wl_container_of(listener, output, destroy);
    struct AgildoServer *server = output->server;

    for (size_t i = 0; i < AGILDO_LAYER_COUNT; ++i) {
        struct AgildoLayerSurface *layer = NULL;
        struct AgildoLayerSurface *tmp = NULL;
        wl_list_for_each_safe(layer, tmp, &output->layers[i], link) {
            layer->output = NULL;
            wlr_layer_surface_v1_destroy(layer->layer_surface);
        }
    }

    struct AgildoToplevel *toplevel = NULL;
    wl_list_for_each(toplevel, &server->toplevels, link) {
        if (toplevel->foreign_output == output->wlr_output) {
            toplevel->foreign_output = NULL;
        }
    }

    output->wlr_output->data = NULL;
    wl_list_remove(&output->frame.link);
    wl_list_remove(&output->request_state.link);
    wl_list_remove(&output->destroy.link);
    wl_list_remove(&output->link);

    if (output->bg_rect != NULL && !server->destroying) {
        wlr_scene_node_destroy(&output->bg_rect->node);
        output->bg_rect = NULL;
    }

    free(output);

    if (!server->destroying) {
        update_output_manager_config(server);
    }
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
    wlr_output->data = output;
    for (size_t i = 0; i < AGILDO_LAYER_COUNT; ++i) {
        wl_list_init(&output->layers[i]);
    }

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

    get_output_full_box(output, &output->usable_area);
    arrange_layers(output);
    update_output_manager_config(server);
}

static void foreign_handle_request_maximize(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel =
        wl_container_of(listener, toplevel, foreign_request_maximize);
    struct wlr_foreign_toplevel_handle_v1_maximized_event *event = data;
    if (toplevel->minimized && event->maximized) {
        set_toplevel_minimized(toplevel, false);
    }
    set_toplevel_maximized(toplevel, event->maximized);
}

static void foreign_handle_request_minimize(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel =
        wl_container_of(listener, toplevel, foreign_request_minimize);
    struct wlr_foreign_toplevel_handle_v1_minimized_event *event = data;
    const char *app_id = toplevel->xdg_toplevel->app_id
        ? toplevel->xdg_toplevel->app_id
        : "";
    wlr_log(
        WLR_DEBUG,
        "[agildo:foreign] request_minimize id=%u app_id='%s' minimized=%d",
        toplevel->id,
        app_id,
        event->minimized ? 1 : 0
    );
    if (!event->minimized &&
        toplevel->server->focused_layer != NULL &&
        toplevel->server->focused_layer->layer_surface->current.keyboard_interactive ==
            ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
        toplevel->server->focused_layer = NULL;
    }
    set_toplevel_minimized(toplevel, event->minimized);
}

static void foreign_handle_request_activate(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel =
        wl_container_of(listener, toplevel, foreign_request_activate);
    const char *app_id = toplevel->xdg_toplevel->app_id
        ? toplevel->xdg_toplevel->app_id
        : "";
    wlr_log(
        WLR_DEBUG,
        "[agildo:foreign] request_activate id=%u app_id='%s' was_minimized=%d",
        toplevel->id,
        app_id,
        toplevel->minimized ? 1 : 0
    );
    if (toplevel->server->focused_layer != NULL &&
        toplevel->server->focused_layer->layer_surface->current.keyboard_interactive ==
            ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
        toplevel->server->focused_layer = NULL;
    }
    if (toplevel->minimized) {
        set_toplevel_minimized(toplevel, false);
    } else {
        focus_toplevel(toplevel);
    }
}

static void foreign_handle_set_rectangle(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel =
        wl_container_of(listener, toplevel, foreign_set_rectangle);
    struct wlr_foreign_toplevel_handle_v1_set_rectangle_event *event = data;

    if (event->width <= 0 || event->height <= 0) {
        toplevel->has_minimize_target = false;
        toplevel->minimize_target_local = (struct wlr_box){0};
        toplevel->minimize_target = (struct wlr_box){0};
        wlr_log(WLR_DEBUG, "[agildo:foreign] set_rectangle id=%u cleared", toplevel->id);
        return;
    }

    toplevel->minimize_target_local = (struct wlr_box){
        .x = event->x,
        .y = event->y,
        .width = event->width,
        .height = event->height,
    };

    int layout_x = event->x;
    int layout_y = event->y;
    if (event->surface != NULL) {
        struct wlr_layer_surface_v1 *layer_surface =
            wlr_layer_surface_v1_try_from_wlr_surface(event->surface);
        if (layer_surface != NULL && layer_surface->data != NULL) {
            struct AgildoLayerSurface *layer = layer_surface->data;
            if (layer->scene_layer != NULL) {
                layout_x += layer->scene_layer->tree->node.x;
                layout_y += layer->scene_layer->tree->node.y;
            }
        } else {
            struct wlr_xdg_surface *xdg_surface =
                wlr_xdg_surface_try_from_wlr_surface(event->surface);
            if (xdg_surface != NULL && xdg_surface->data != NULL) {
                struct wlr_scene_tree *tree = xdg_surface->data;
                int nx = 0;
                int ny = 0;
                if (wlr_scene_node_coords(&tree->node, &nx, &ny)) {
                    layout_x += nx;
                    layout_y += ny;
                }
            }
        }
    }

    toplevel->minimize_target = (struct wlr_box){
        .x = layout_x,
        .y = layout_y,
        .width = event->width,
        .height = event->height,
    };
    toplevel->has_minimize_target = true;

    wlr_log(
        WLR_DEBUG,
        "[agildo:foreign] set_rectangle id=%u rect=(%d,%d %dx%d) layout=(%d,%d %dx%d)",
        toplevel->id,
        event->x,
        event->y,
        event->width,
        event->height,
        layout_x,
        layout_y,
        event->width,
        event->height
    );
}

static void foreign_handle_request_fullscreen(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel =
        wl_container_of(listener, toplevel, foreign_request_fullscreen);
    if (toplevel->xdg_toplevel->base->initialized) {
        wlr_xdg_surface_schedule_configure(toplevel->xdg_toplevel->base);
    }
}

static void foreign_handle_request_close(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel =
        wl_container_of(listener, toplevel, foreign_request_close);
    wlr_xdg_toplevel_send_close(toplevel->xdg_toplevel);
}

static void create_foreign_handle(struct AgildoToplevel *toplevel) {
    struct AgildoServer *server = toplevel->server;
    if (toplevel->foreign_handle != NULL || server->foreign_toplevel_manager == NULL) {
        return;
    }

    struct wlr_foreign_toplevel_handle_v1 *handle =
        wlr_foreign_toplevel_handle_v1_create(server->foreign_toplevel_manager);
    if (handle == NULL) {
        return;
    }

    toplevel->foreign_handle = handle;
    const char *title = toplevel->xdg_toplevel->title ? toplevel->xdg_toplevel->title : "";
    const char *app_id = toplevel->xdg_toplevel->app_id ? toplevel->xdg_toplevel->app_id : "";
    if (toplevel->xdg_toplevel->title != NULL) {
        wlr_foreign_toplevel_handle_v1_set_title(handle, toplevel->xdg_toplevel->title);
    }
    if (toplevel->xdg_toplevel->app_id != NULL) {
        wlr_foreign_toplevel_handle_v1_set_app_id(handle, toplevel->xdg_toplevel->app_id);
    }
    wlr_foreign_toplevel_handle_v1_set_maximized(handle, toplevel->maximized);
    wlr_foreign_toplevel_handle_v1_set_minimized(handle, toplevel->minimized);
    wlr_foreign_toplevel_handle_v1_set_activated(
        handle, server->focused_toplevel == toplevel && server->focused_layer == NULL
    );

    wlr_log(
        WLR_DEBUG,
        "[agildo:foreign] handle_create id=%u app_id='%s' title='%s'",
        toplevel->id,
        app_id,
        title
    );

    struct AgildoOutput *output = get_toplevel_output(toplevel);
    if (output != NULL && output->wlr_output != NULL) {
        toplevel->foreign_output = output->wlr_output;
        wlr_foreign_toplevel_handle_v1_output_enter(handle, output->wlr_output);
    }

    toplevel->foreign_request_maximize.notify = foreign_handle_request_maximize;
    wl_signal_add(&handle->events.request_maximize, &toplevel->foreign_request_maximize);

    toplevel->foreign_request_minimize.notify = foreign_handle_request_minimize;
    wl_signal_add(&handle->events.request_minimize, &toplevel->foreign_request_minimize);

    toplevel->foreign_request_activate.notify = foreign_handle_request_activate;
    wl_signal_add(&handle->events.request_activate, &toplevel->foreign_request_activate);

    toplevel->foreign_request_fullscreen.notify = foreign_handle_request_fullscreen;
    wl_signal_add(
        &handle->events.request_fullscreen, &toplevel->foreign_request_fullscreen
    );

    toplevel->foreign_request_close.notify = foreign_handle_request_close;
    wl_signal_add(&handle->events.request_close, &toplevel->foreign_request_close);

    toplevel->foreign_set_rectangle.notify = foreign_handle_set_rectangle;
    wl_signal_add(&handle->events.set_rectangle, &toplevel->foreign_set_rectangle);
}

static void destroy_foreign_handle(struct AgildoToplevel *toplevel) {
    if (toplevel->foreign_handle == NULL) {
        return;
    }

    wlr_log(WLR_DEBUG, "[agildo:foreign] handle_destroy id=%u", toplevel->id);

    struct wlr_foreign_toplevel_handle_v1 *handle = toplevel->foreign_handle;
    toplevel->foreign_handle = NULL;
    toplevel->foreign_output = NULL;

    wl_list_remove(&toplevel->foreign_request_maximize.link);
    wl_list_remove(&toplevel->foreign_request_minimize.link);
    wl_list_remove(&toplevel->foreign_request_activate.link);
    wl_list_remove(&toplevel->foreign_request_fullscreen.link);
    wl_list_remove(&toplevel->foreign_request_close.link);
    wl_list_remove(&toplevel->foreign_set_rectangle.link);

    wlr_foreign_toplevel_handle_v1_destroy(handle);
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
            struct wlr_box usable = {0};
            int base_x = 0;
            int base_y = 0;
            if (get_toplevel_usable_box(toplevel, &usable)) {
                base_x = usable.x;
                base_y = usable.y;
            }
            int offset = 40 + (server->cascade_index % 8) * 28;
            server->cascade_index++;
            wlr_scene_node_set_position(
                &toplevel->scene_tree->node, base_x + offset, base_y + offset
            );
        }
    }

    update_toplevel_backdrop(toplevel);
    create_foreign_handle(toplevel);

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

    destroy_foreign_handle(toplevel);

    if (toplevel == server->grabbed_toplevel) {
        reset_cursor_mode(server);
    }

    if (toplevel->mapped) {
        wl_list_remove(&toplevel->link);
        toplevel->mapped = false;
    }
    toplevel->minimized = false;
    toplevel->has_minimize_target = false;
    update_toplevel_backdrop(toplevel);

    bool was_focused = (server->focused_toplevel == toplevel) ||
        (server->seat->keyboard_state.focused_surface ==
            toplevel->xdg_toplevel->base->surface);

    if (server->focused_toplevel == toplevel) {
        server->focused_toplevel = NULL;
    }

    if (!server->destroying && was_focused && server->focused_layer == NULL) {
        wlr_seat_keyboard_clear_focus(server->seat);
        struct AgildoToplevel *next = find_next_visible_toplevel(server, NULL);
        if (next != NULL) {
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

    destroy_foreign_handle(toplevel);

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

    wl_list_remove(&toplevel->map.link);
    wl_list_remove(&toplevel->unmap.link);
    wl_list_remove(&toplevel->commit.link);
    wl_list_remove(&toplevel->destroy.link);
    wl_list_remove(&toplevel->request_move.link);
    wl_list_remove(&toplevel->request_resize.link);
    wl_list_remove(&toplevel->request_maximize.link);
    wl_list_remove(&toplevel->request_fullscreen.link);
    wl_list_remove(&toplevel->request_minimize.link);
    wl_list_remove(&toplevel->set_title.link);
    wl_list_remove(&toplevel->set_app_id.link);

    if (toplevel->scene_tree != NULL && server->scene != NULL && !server->destroying) {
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

static void xdg_toplevel_request_minimize(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, request_minimize);
    const char *app_id = toplevel->xdg_toplevel->app_id
        ? toplevel->xdg_toplevel->app_id
        : "";
    wlr_log(
        WLR_DEBUG,
        "[agildo:xdg] request_minimize id=%u app_id='%s'",
        toplevel->id,
        app_id
    );
    set_toplevel_minimized(toplevel, true);
}

static void xdg_toplevel_set_title(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, set_title);
    const char *title = toplevel->xdg_toplevel->title ? toplevel->xdg_toplevel->title : "";
    wlr_log(WLR_DEBUG, "[agildo:toplevel] set_title id=%u title='%s'", toplevel->id, title);
    if (toplevel->foreign_handle != NULL && toplevel->xdg_toplevel->title != NULL) {
        wlr_foreign_toplevel_handle_v1_set_title(
            toplevel->foreign_handle, toplevel->xdg_toplevel->title
        );
    }
}

static void xdg_toplevel_set_app_id(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, set_app_id);
    const char *app_id = toplevel->xdg_toplevel->app_id ? toplevel->xdg_toplevel->app_id : "";
    wlr_log(WLR_DEBUG, "[agildo:toplevel] set_app_id id=%u app_id='%s'", toplevel->id, app_id);
    if (toplevel->foreign_handle != NULL && toplevel->xdg_toplevel->app_id != NULL) {
        wlr_foreign_toplevel_handle_v1_set_app_id(
            toplevel->foreign_handle, toplevel->xdg_toplevel->app_id
        );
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

    toplevel->scene_data.kind = AGILDO_NODE_TOPLEVEL;
    toplevel->scene_data.ptr = toplevel;
    toplevel->scene_tree->node.data = &toplevel->scene_data;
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

    toplevel->request_minimize.notify = xdg_toplevel_request_minimize;
    wl_signal_add(&xdg_toplevel->events.request_minimize, &toplevel->request_minimize);

    toplevel->set_title.notify = xdg_toplevel_set_title;
    wl_signal_add(&xdg_toplevel->events.set_title, &toplevel->set_title);

    toplevel->set_app_id.notify = xdg_toplevel_set_app_id;
    wl_signal_add(&xdg_toplevel->events.set_app_id, &toplevel->set_app_id);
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

    if (xdg_popup->parent != NULL &&
        wlr_layer_surface_v1_try_from_wlr_surface(xdg_popup->parent) != NULL) {
        return;
    }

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
    } else if (strcmp(cmd, "xdg_minimize") == 0) {
        if (server->focused_toplevel != NULL) {
            server->focused_toplevel->xdg_toplevel->requested.minimized = true;
            wl_signal_emit_mutable(
                &server->focused_toplevel->xdg_toplevel->events.request_minimize, NULL
            );
        }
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

static void client_resource_created(struct wl_listener *listener, void *data) {
    struct AgildoClientWatch *watch = wl_container_of(listener, watch, resource_created);
    struct wl_resource *resource = data;
    const char *cls = wl_resource_get_class(resource);
    if (cls != NULL && strcmp(cls, "zwlr_foreign_toplevel_manager_v1") == 0) {
        pid_t pid = 0;
        wl_client_get_credentials(watch->client, &pid, NULL, NULL);
        wlr_log(
            WLR_DEBUG,
            "[agildo:foreign] bind zwlr_foreign_toplevel_manager_v1 client_pid=%d version=%d",
            (int)pid,
            wl_resource_get_version(resource)
        );
    }
}

static void client_watch_destroy(struct wl_listener *listener, void *data) {
    struct AgildoClientWatch *watch = wl_container_of(listener, watch, client_destroy);
    wl_list_remove(&watch->resource_created.link);
    wl_list_remove(&watch->client_destroy.link);
    free(watch);
}

static void server_client_created(struct wl_listener *listener, void *data) {
    struct wl_client *client = data;
    struct AgildoClientWatch *watch = calloc(1, sizeof(*watch));
    if (watch == NULL) {
        return;
    }

    watch->client = client;
    watch->resource_created.notify = client_resource_created;
    wl_client_add_resource_created_listener(client, &watch->resource_created);

    watch->client_destroy.notify = client_watch_destroy;
    wl_client_add_destroy_listener(client, &watch->client_destroy);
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

    server->xdg_output_manager =
        wlr_xdg_output_manager_v1_create(server->wl_display, server->output_layout);
    server->output_manager = wlr_output_manager_v1_create(server->wl_display);
    if (server->xdg_output_manager == NULL || server->output_manager == NULL) {
        goto err_fail;
    }

    server->scene = wlr_scene_create();
    if (server->scene == NULL) {
        goto err_fail;
    }

    server->bg_tree = wlr_scene_tree_create(&server->scene->tree);
    server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND] =
        wlr_scene_tree_create(&server->scene->tree);
    server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM] =
        wlr_scene_tree_create(&server->scene->tree);
    server->windows_tree = wlr_scene_tree_create(&server->scene->tree);
    server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_TOP] =
        wlr_scene_tree_create(&server->scene->tree);
    server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY] =
        wlr_scene_tree_create(&server->scene->tree);
    server->popup_tree = wlr_scene_tree_create(&server->scene->tree);

    if (server->bg_tree == NULL ||
        server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND] == NULL ||
        server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM] == NULL ||
        server->windows_tree == NULL ||
        server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_TOP] == NULL ||
        server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY] == NULL ||
        server->popup_tree == NULL) {
        goto err_fail;
    }

    server->scene_layout =
        wlr_scene_attach_output_layout(server->scene, server->output_layout);

    server->xdg_shell = wlr_xdg_shell_create(server->wl_display, 3);
    if (server->xdg_shell == NULL) {
        goto err_fail;
    }

    server->layer_shell = wlr_layer_shell_v1_create(server->wl_display, 5);
    if (server->layer_shell == NULL) {
        goto err_fail;
    }

    server->foreign_toplevel_manager =
        wlr_foreign_toplevel_manager_v1_create(server->wl_display);
    if (server->foreign_toplevel_manager == NULL) {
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

    server->output_layout_change.notify = handle_output_layout_change;
    wl_signal_add(&server->output_layout->events.change, &server->output_layout_change);

    server->output_manager_apply.notify = handle_output_manager_apply;
    wl_signal_add(&server->output_manager->events.apply, &server->output_manager_apply);

    server->output_manager_test.notify = handle_output_manager_test;
    wl_signal_add(&server->output_manager->events.test, &server->output_manager_test);

    server->new_xdg_toplevel.notify = server_new_xdg_toplevel;
    wl_signal_add(&server->xdg_shell->events.new_toplevel, &server->new_xdg_toplevel);

    server->new_xdg_popup.notify = server_new_xdg_popup;
    wl_signal_add(&server->xdg_shell->events.new_popup, &server->new_xdg_popup);

    server->new_layer_surface.notify = server_new_layer_surface;
    wl_signal_add(&server->layer_shell->events.new_surface, &server->new_layer_surface);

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

    server->client_created.notify = server_client_created;
    wl_display_add_client_created_listener(server->wl_display, &server->client_created);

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
        wl_list_remove(&server->output_layout_change.link);
        wl_list_remove(&server->output_manager_apply.link);
        wl_list_remove(&server->output_manager_test.link);
        wl_list_remove(&server->new_xdg_toplevel.link);
        wl_list_remove(&server->new_xdg_popup.link);
        wl_list_remove(&server->new_layer_surface.link);
        wl_list_remove(&server->cursor_motion.link);
        wl_list_remove(&server->cursor_motion_absolute.link);
        wl_list_remove(&server->cursor_button.link);
        wl_list_remove(&server->cursor_axis.link);
        wl_list_remove(&server->cursor_frame.link);
        wl_list_remove(&server->new_input.link);
        wl_list_remove(&server->request_cursor.link);
        wl_list_remove(&server->request_set_selection.link);
        wl_list_remove(&server->request_set_primary_selection.link);
        wl_list_remove(&server->client_created.link);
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
