#include "wlr_bridge.h"
#include "agildo-shell-v1-protocol.h"

#include <ctype.h>
#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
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
#define AGILDO_GENIE_SLICES 28
#define AGILDO_PI 3.14159265358979323846

enum AgildoCursorMode {
    AGILDO_CURSOR_PASSTHROUGH = 0,
    AGILDO_CURSOR_MOVE,
    AGILDO_CURSOR_RESIZE,
};

enum AgildoSceneNodeKind {
    AGILDO_NODE_TOPLEVEL = 1,
    AGILDO_NODE_LAYER = 2,
};

enum AgildoAnimKind {
    AGILDO_ANIM_NONE = 0,
    AGILDO_ANIM_MINIMIZING = 1,
    AGILDO_ANIM_RESTORING = 2,
};

struct AgildoShellClient {
    struct wl_list link;
    struct AgildoServer *server;
    struct wl_resource *resource;
};

struct AgildoDockGeometry {
    bool valid;
    struct wlr_output *output;
    struct wlr_box layout_box;
    uint32_t edge;
    uint32_t mode;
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

    struct wl_global *agildo_shell_global;
    struct wl_list agildo_shell_resources;
    struct AgildoDockGeometry dock_geom;
    bool has_sent_occlusion;
    bool last_dock_occluded;
    bool last_active_maximized;
    bool last_active_fullscreen;
    bool has_sent_focused;
    uint32_t last_focused_id;
    uint32_t last_focused_pid;
    bool last_focused_maximized;
    bool last_focused_fullscreen;
    char *last_focused_app_id;
    char *last_focused_title;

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
    struct wlr_buffer *wallpaper_buffer;
    bool listeners_attached;
    bool destroying;
};

struct AgildoOutput {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_output *wlr_output;
    struct wlr_scene_rect *bg_rect;
    struct wlr_scene_buffer *bg_wallpaper;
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
    bool fullscreen;
    bool minimized;
    bool has_saved_geometry;
    struct wlr_box saved_geometry;
    bool was_maximized_before_fullscreen;
    bool has_saved_fullscreen_geometry;
    struct wlr_box saved_fullscreen_geometry;
    bool has_minimize_target;
    struct wlr_box minimize_target_local;
    struct wlr_box minimize_target;
    enum AgildoAnimKind anim_kind;
    struct timespec anim_start;
    int anim_duration_ms;
    bool anim_clock_started;
    double anim_start_progress;
    double anim_last_progress;
    bool anim_horizontal;
    struct wlr_box anim_win_box;
    struct wlr_box anim_icon_box;
    int anim_restore_x;
    int anim_restore_y;
    struct wlr_scene_tree *anim_tree;
    struct wlr_buffer *anim_buffer;
    struct wlr_scene_buffer *anim_slices[AGILDO_GENIE_SLICES];
    struct wlr_scene_rect *anim_fallback_rect;
    uint8_t *thumb_pixels;
    uint32_t thumb_width;
    uint32_t thumb_height;
    uint32_t thumb_stride;
    uint64_t last_thumb_capture_ms;
    uint64_t last_min_frame_done_ms;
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
static void update_dock_occlusion(struct AgildoServer *server);
static void broadcast_focused_toplevel(struct AgildoServer *server);
static bool clamp_toplevel_position(
    struct AgildoToplevel *toplevel,
    int *in_out_x,
    int *in_out_y,
    bool log_collision
);
static void cancel_toplevel_animation(struct AgildoToplevel *toplevel);
static void capture_and_broadcast_toplevel_thumbnail(
    struct AgildoToplevel *toplevel,
    bool force
);
static bool has_agildo_shell_v2_client(struct AgildoServer *server);
static void send_toplevel_thumbnail_to_resource(
    struct AgildoToplevel *toplevel,
    struct wl_resource *resource
);
static void update_output_wallpaper(struct AgildoOutput *output);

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

static bool get_output_work_area(
    struct AgildoOutput *output,
    struct wlr_box *out_work,
    struct wlr_box *out_full
) {
    if (output == NULL) {
        return false;
    }

    struct wlr_box full = {0};
    if (!get_output_full_box(output, &full)) {
        return false;
    }

    struct wlr_box work = full;
    if (output->usable_area.width > 0 && output->usable_area.height > 0) {
        work = output->usable_area;
    }

    struct AgildoServer *server = output->server;
    if (server != NULL &&
        server->dock_geom.valid &&
        server->dock_geom.mode == AGILDO_SHELL_V1_DOCK_MODE_FIXED &&
        (server->dock_geom.output == NULL ||
         server->dock_geom.output == output->wlr_output)) {
        const struct wlr_box *dock = &server->dock_geom.layout_box;
        switch (server->dock_geom.edge) {
        case AGILDO_SHELL_V1_EDGE_BOTTOM: {
            int new_bottom = dock->y;
            if (new_bottom < work.y + work.height && new_bottom - work.y >= 120) {
                work.height = new_bottom - work.y;
            }
            break;
        }
        case AGILDO_SHELL_V1_EDGE_TOP: {
            int new_top = dock->y + dock->height;
            int work_bottom = work.y + work.height;
            if (new_top > work.y && work_bottom - new_top >= 120) {
                work.y = new_top;
                work.height = work_bottom - new_top;
            }
            break;
        }
        case AGILDO_SHELL_V1_EDGE_LEFT: {
            int new_left = dock->x + dock->width;
            int work_right = work.x + work.width;
            if (new_left > work.x && work_right - new_left >= 200) {
                work.x = new_left;
                work.width = work_right - new_left;
            }
            break;
        }
        case AGILDO_SHELL_V1_EDGE_RIGHT: {
            int new_right = dock->x;
            if (new_right < work.x + work.width && new_right - work.x >= 200) {
                work.width = new_right - work.x;
            }
            break;
        }
        default:
            break;
        }
    }

    *out_work = work;
    if (out_full != NULL) {
        *out_full = full;
    }
    return work.width > 0 && work.height > 0;
}

static bool get_toplevel_work_area(
    struct AgildoToplevel *toplevel,
    struct wlr_box *out_work,
    struct wlr_box *out_full
) {
    if (toplevel == NULL) {
        return false;
    }
    struct AgildoOutput *output = get_toplevel_output(toplevel);
    if (output == NULL) {
        return false;
    }
    return get_output_work_area(output, out_work, out_full);
}

static bool clamp_toplevel_position(
    struct AgildoToplevel *toplevel,
    int *in_out_x,
    int *in_out_y,
    bool log_collision
) {
    if (toplevel == NULL || in_out_x == NULL || in_out_y == NULL || toplevel->fullscreen) {
        return false;
    }

    struct wlr_box work = {0};
    struct wlr_box full = {0};
    if (!get_toplevel_work_area(toplevel, &work, &full)) {
        return false;
    }

    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int win_w = geo.width > 0 ? geo.width : 100;
    int win_h = geo.height > 0 ? geo.height : 100;

    int orig_x = *in_out_x;
    int orig_y = *in_out_y;
    int x = orig_x;
    int y = orig_y;

    int work_right = work.x + work.width;
    int work_bottom = work.y + work.height;
    int full_right = full.x + full.width;
    int full_bottom = full.y + full.height;

    if (y < work.y) {
        y = work.y;
    }
    if (work_bottom < full_bottom) {
        if (win_h <= work.height) {
            if (y + win_h > work_bottom) {
                y = work_bottom - win_h;
            }
        } else if (y > work.y) {
            y = work.y;
        }
    }

    if (work.x > full.x && x < work.x) {
        x = work.x;
    }
    if (work_right < full_right) {
        if (win_w <= work.width) {
            if (x + win_w > work_right) {
                x = work_right - win_w;
            }
        } else if (x > work.x) {
            x = work.x;
        }
    }

    bool changed = (x != orig_x || y != orig_y);
    if (changed) {
        *in_out_x = x;
        *in_out_y = y;
        if (log_collision) {
            wlr_log(
                WLR_DEBUG,
                "[agildo:collision] id=%u clamped=(%d,%d)->(%d,%d) work=(%d,%d %dx%d)",
                toplevel->id,
                orig_x,
                orig_y,
                x,
                y,
                work.x,
                work.y,
                work.width,
                work.height
            );
        }
    }
    return changed;
}

static bool boxes_intersect(const struct wlr_box *a, const struct wlr_box *b) {
    return a->width > 0 && a->height > 0 &&
        b->width > 0 && b->height > 0 &&
        a->x < b->x + b->width &&
        a->x + a->width > b->x &&
        a->y < b->y + b->height &&
        a->y + a->height > b->y;
}

static bool get_toplevel_layout_box(struct AgildoToplevel *t, struct wlr_box *out) {
    if (t == NULL || !t->mapped || t->minimized ||
        t->anim_kind == AGILDO_ANIM_MINIMIZING) {
        return false;
    }
    struct wlr_box geo = t->xdg_toplevel->base->geometry;
    out->x = (t->anim_kind == AGILDO_ANIM_RESTORING)
        ? t->anim_restore_x
        : t->scene_tree->node.x;
    out->y = (t->anim_kind == AGILDO_ANIM_RESTORING)
        ? t->anim_restore_y
        : t->scene_tree->node.y;
    out->width = geo.width > 0 ? geo.width : 100;
    out->height = geo.height > 0 ? geo.height : 100;
    return true;
}

static void send_dock_occlusion_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    agildo_shell_v1_send_dock_occlusion_changed(
        resource,
        server->last_dock_occluded ? 1u : 0u,
        server->last_active_maximized ? 1u : 0u,
        server->last_active_fullscreen ? 1u : 0u
    );
}

static void send_focused_toplevel_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    agildo_shell_v1_send_focused_toplevel_changed(
        resource,
        server->last_focused_id,
        server->last_focused_app_id ? server->last_focused_app_id : "",
        server->last_focused_title ? server->last_focused_title : "",
        server->last_focused_pid,
        server->last_focused_maximized ? 1u : 0u,
        server->last_focused_fullscreen ? 1u : 0u
    );
}

static void compute_dock_occlusion_state(
    struct AgildoServer *server,
    bool *out_occluded,
    bool *out_active_maximized,
    bool *out_active_fullscreen
) {
    bool any_fullscreen = false;
    bool any_maximized = false;
    bool any_intersects_dock = false;
    bool any_max_intersects_dock = false;

    const struct wlr_box *dock = &server->dock_geom.layout_box;
    bool has_dock = server->dock_geom.valid;

    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        struct wlr_box win_box = {0};
        if (!get_toplevel_layout_box(t, &win_box)) {
            continue;
        }
        if (t->fullscreen) {
            any_fullscreen = true;
            any_maximized = true;
        } else if (t->maximized) {
            any_maximized = true;
        }
        if (has_dock && boxes_intersect(&win_box, dock)) {
            any_intersects_dock = true;
            if (t->maximized || t->fullscreen) {
                any_max_intersects_dock = true;
            }
        }
    }

    bool active_max = false;
    struct AgildoToplevel *focused = server->focused_toplevel;
    if (focused != NULL && focused->mapped && !focused->minimized) {
        active_max = focused->maximized || focused->fullscreen;
    } else {
        active_max = any_maximized;
    }

    bool occluded = false;
    if (any_fullscreen) {
        occluded = true;
    } else if (has_dock) {
        switch (server->dock_geom.mode) {
        case AGILDO_SHELL_V1_DOCK_MODE_DODGE_MAXIMIZED:
            occluded = active_max || any_max_intersects_dock;
            break;
        case AGILDO_SHELL_V1_DOCK_MODE_DODGE_ACTIVE: {
            struct wlr_box focus_box = {0};
            if (focused != NULL && get_toplevel_layout_box(focused, &focus_box)) {
                occluded = boxes_intersect(&focus_box, dock);
            } else {
                occluded = any_intersects_dock;
            }
            break;
        }
        case AGILDO_SHELL_V1_DOCK_MODE_FIXED:
        case AGILDO_SHELL_V1_DOCK_MODE_AUTO_HIDE:
        default:
            occluded = any_intersects_dock;
            break;
        }
    }

    *out_occluded = occluded;
    *out_active_maximized = active_max;
    *out_active_fullscreen = any_fullscreen;
}

static void update_dock_occlusion(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }

    bool occluded = false;
    bool active_max = false;
    bool active_full = false;
    compute_dock_occlusion_state(server, &occluded, &active_max, &active_full);

    if (server->has_sent_occlusion &&
        server->last_dock_occluded == occluded &&
        server->last_active_maximized == active_max &&
        server->last_active_fullscreen == active_full) {
        return;
    }

    server->has_sent_occlusion = true;
    server->last_dock_occluded = occluded;
    server->last_active_maximized = active_max;
    server->last_active_fullscreen = active_full;

    wlr_log(
        WLR_DEBUG,
        "[agildo:occlusion] occluded=%d max=%d full=%d",
        occluded ? 1 : 0,
        active_max ? 1 : 0,
        active_full ? 1 : 0
    );

    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        send_dock_occlusion_to_resource(server, client->resource);
    }
}

static void broadcast_focused_toplevel(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }

    uint32_t id = 0;
    const char *app_id = "";
    const char *title = "";
    uint32_t pid = 0;
    bool maximized = false;
    bool fullscreen = false;

    struct AgildoToplevel *focused = server->focused_toplevel;
    if (focused != NULL && focused->mapped && !focused->minimized &&
        server->focused_layer == NULL) {
        id = focused->id;
        app_id = focused->xdg_toplevel->app_id ? focused->xdg_toplevel->app_id : "";
        title = focused->xdg_toplevel->title ? focused->xdg_toplevel->title : "";
        maximized = focused->maximized;
        fullscreen = focused->fullscreen;
        if (focused->xdg_toplevel->resource != NULL) {
            pid_t cpid = 0;
            wl_client_get_credentials(
                wl_resource_get_client(focused->xdg_toplevel->resource),
                &cpid,
                NULL,
                NULL
            );
            if (cpid > 0) {
                pid = (uint32_t)cpid;
            }
        }
    }

    const char *prev_app = server->last_focused_app_id ? server->last_focused_app_id : "";
    const char *prev_title = server->last_focused_title ? server->last_focused_title : "";
    if (server->has_sent_focused &&
        server->last_focused_id == id &&
        server->last_focused_pid == pid &&
        server->last_focused_maximized == maximized &&
        server->last_focused_fullscreen == fullscreen &&
        strcmp(prev_app, app_id) == 0 &&
        strcmp(prev_title, title) == 0) {
        return;
    }

    server->has_sent_focused = true;
    server->last_focused_id = id;
    server->last_focused_pid = pid;
    server->last_focused_maximized = maximized;
    server->last_focused_fullscreen = fullscreen;
    free(server->last_focused_app_id);
    server->last_focused_app_id = strdup(app_id);
    free(server->last_focused_title);
    server->last_focused_title = strdup(title);

    wlr_log(
        WLR_DEBUG,
        "[agildo:shell] focused id=%u pid=%u app_id='%s' max=%d full=%d",
        id,
        pid,
        app_id,
        maximized ? 1 : 0,
        fullscreen ? 1 : 0
    );

    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        send_focused_toplevel_to_resource(server, client->resource);
    }
}

static void reposition_visible_toplevels_for_work_area(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }

    struct AgildoToplevel *toplevel = NULL;
    wl_list_for_each(toplevel, &server->toplevels, link) {
        if (!toplevel->mapped || toplevel->minimized || toplevel->fullscreen ||
            toplevel->anim_kind != AGILDO_ANIM_NONE) {
            continue;
        }
        if (toplevel->maximized) {
            struct wlr_box work = {0};
            if (get_toplevel_work_area(toplevel, &work, NULL)) {
                wlr_scene_node_set_position(
                    &toplevel->scene_tree->node, work.x, work.y
                );
                wlr_xdg_toplevel_set_size(
                    toplevel->xdg_toplevel, work.width, work.height
                );
            }
        } else {
            int nx = toplevel->scene_tree->node.x;
            int ny = toplevel->scene_tree->node.y;
            if (clamp_toplevel_position(toplevel, &nx, &ny, false)) {
                wlr_scene_node_set_position(&toplevel->scene_tree->node, nx, ny);
            }
        }
    }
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
    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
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
    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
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

    if (toplevel->fullscreen) {
        wlr_xdg_surface_schedule_configure(xdg_surface);
        return;
    }

    if (maximize == toplevel->maximized) {
        wlr_xdg_surface_schedule_configure(xdg_surface);
        return;
    }

    if (maximize) {
        struct wlr_box usable_box = {0};
        if (!get_toplevel_work_area(toplevel, &usable_box, NULL)) {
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
        clamp_toplevel_position(toplevel, &rx, &ry, false);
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

    update_dock_occlusion(toplevel->server);
    broadcast_focused_toplevel(toplevel->server);
}

static void set_toplevel_fullscreen(struct AgildoToplevel *toplevel, bool fullscreen) {
    if (toplevel == NULL || toplevel->server == NULL || toplevel->server->destroying) {
        return;
    }

    struct wlr_xdg_surface *xdg_surface = toplevel->xdg_toplevel->base;
    if (!xdg_surface->initialized) {
        return;
    }

    if (fullscreen == toplevel->fullscreen) {
        wlr_xdg_surface_schedule_configure(xdg_surface);
        return;
    }

    struct AgildoOutput *output = get_toplevel_output(toplevel);
    if (output == NULL) {
        wlr_xdg_surface_schedule_configure(xdg_surface);
        return;
    }

    if (fullscreen) {
        struct wlr_box full_box = {0};
        if (!get_output_full_box(output, &full_box)) {
            wlr_xdg_surface_schedule_configure(xdg_surface);
            return;
        }

        struct wlr_box geo = xdg_surface->geometry;
        int cur_w = geo.width > 0 ? geo.width : 800;
        int cur_h = geo.height > 0 ? geo.height : 600;
        toplevel->was_maximized_before_fullscreen = toplevel->maximized;
        toplevel->saved_fullscreen_geometry = (struct wlr_box){
            .x = toplevel->scene_tree->node.x,
            .y = toplevel->scene_tree->node.y,
            .width = cur_w,
            .height = cur_h,
        };
        toplevel->has_saved_fullscreen_geometry = true;
        toplevel->fullscreen = true;

        wlr_scene_node_set_position(&toplevel->scene_tree->node, full_box.x, full_box.y);
        wlr_xdg_toplevel_set_fullscreen(toplevel->xdg_toplevel, true);
        wlr_xdg_toplevel_set_size(
            toplevel->xdg_toplevel, full_box.width, full_box.height
        );
        if (toplevel->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_fullscreen(toplevel->foreign_handle, true);
        }

        wlr_log(
            WLR_DEBUG,
            "[agildo:fullscreen] id=%u fullscreen=1 target=(%d,%d %dx%d)",
            toplevel->id,
            full_box.x,
            full_box.y,
            full_box.width,
            full_box.height
        );
    } else {
        toplevel->fullscreen = false;
        wlr_xdg_toplevel_set_fullscreen(toplevel->xdg_toplevel, false);
        if (toplevel->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_fullscreen(toplevel->foreign_handle, false);
        }

        if (toplevel->was_maximized_before_fullscreen) {
            struct wlr_box work = {0};
            if (get_output_work_area(output, &work, NULL)) {
                toplevel->maximized = true;
                wlr_scene_node_set_position(&toplevel->scene_tree->node, work.x, work.y);
                wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, work.width, work.height);
            }
        } else {
            int rx = 40;
            int ry = 40;
            int rw = 0;
            int rh = 0;
            if (toplevel->has_saved_fullscreen_geometry) {
                rx = toplevel->saved_fullscreen_geometry.x;
                ry = toplevel->saved_fullscreen_geometry.y;
                rw = toplevel->saved_fullscreen_geometry.width;
                rh = toplevel->saved_fullscreen_geometry.height;
            }
            clamp_toplevel_position(toplevel, &rx, &ry, false);
            wlr_scene_node_set_position(&toplevel->scene_tree->node, rx, ry);
            wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, rw, rh);
        }

        wlr_log(WLR_DEBUG, "[agildo:fullscreen] id=%u fullscreen=0", toplevel->id);
    }

    update_dock_occlusion(toplevel->server);
    broadcast_focused_toplevel(toplevel->server);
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
        update_dock_occlusion(server);
        broadcast_focused_toplevel(server);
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

    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
}

static void reset_cursor_mode(struct AgildoServer *server) {
    server->cursor_mode = AGILDO_CURSOR_PASSTHROUGH;
    server->grabbed_toplevel = NULL;
    server->compositor_grab = false;
    server->resize_edges = 0;
}

static double agildo_clamp01(double v) {
    if (v < 0.0) {
        return 0.0;
    }
    if (v > 1.0) {
        return 1.0;
    }
    return v;
}

static double agildo_smoothstep(double t) {
    t = agildo_clamp01(t);
    return t * t * (3.0 - 2.0 * t);
}

static void cancel_toplevel_animation(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL) {
        return;
    }

    if (toplevel->anim_tree != NULL) {
        if (toplevel->server != NULL &&
            toplevel->server->scene != NULL &&
            !toplevel->server->destroying) {
            wlr_scene_node_destroy(&toplevel->anim_tree->node);
        }
        toplevel->anim_tree = NULL;
        toplevel->anim_fallback_rect = NULL;
        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            toplevel->anim_slices[i] = NULL;
        }
    }
    if (toplevel->anim_buffer != NULL) {
        wlr_buffer_unlock(toplevel->anim_buffer);
        toplevel->anim_buffer = NULL;
    }
    toplevel->anim_kind = AGILDO_ANIM_NONE;
    toplevel->anim_clock_started = false;
    toplevel->anim_start_progress = 0.0;
    toplevel->anim_last_progress = 0.0;
}

static bool create_toplevel_genie_tree(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL ||
        toplevel->server->windows_tree == NULL) {
        return false;
    }

    if (toplevel->anim_tree != NULL) {
        if (!toplevel->server->destroying && toplevel->server->scene != NULL) {
            wlr_scene_node_destroy(&toplevel->anim_tree->node);
        }
        toplevel->anim_tree = NULL;
        toplevel->anim_fallback_rect = NULL;
        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            toplevel->anim_slices[i] = NULL;
        }
    }
    if (toplevel->anim_buffer != NULL) {
        wlr_buffer_unlock(toplevel->anim_buffer);
        toplevel->anim_buffer = NULL;
    }

    toplevel->anim_tree = wlr_scene_tree_create(toplevel->server->windows_tree);
    if (toplevel->anim_tree == NULL) {
        return false;
    }
    wlr_scene_node_raise_to_top(&toplevel->anim_tree->node);

    struct wlr_surface *surface = toplevel->xdg_toplevel->base->surface;
    if (surface != NULL && surface->buffer != NULL) {
        toplevel->anim_buffer = wlr_buffer_lock(&surface->buffer->base);
    }

    if (toplevel->anim_buffer != NULL && surface != NULL) {
        struct wlr_fbox src_box = {0};
        wlr_surface_get_buffer_source_box(surface, &src_box);
        if (src_box.width <= 0.0 || src_box.height <= 0.0) {
            src_box.x = 0.0;
            src_box.y = 0.0;
            src_box.width = (double)toplevel->anim_buffer->width;
            src_box.height = (double)toplevel->anim_buffer->height;
        }

        struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
        int surf_w = surface->current.width;
        int surf_h = surface->current.height;
        if (surf_w > 0 && surf_h > 0 && geo.width > 0 && geo.height > 0 &&
            (geo.x > 0 || geo.y > 0 || geo.width < surf_w || geo.height < surf_h)) {
            double rx = (double)geo.x / (double)surf_w;
            double ry = (double)geo.y / (double)surf_h;
            double rw = (double)geo.width / (double)surf_w;
            double rh = (double)geo.height / (double)surf_h;
            if (rx < 0.0) rx = 0.0;
            if (ry < 0.0) ry = 0.0;
            if (rx + rw > 1.0) rw = 1.0 - rx;
            if (ry + rh > 1.0) rh = 1.0 - ry;
            if (rw > 0.05 && rh > 0.05) {
                src_box.x += src_box.width * rx;
                src_box.y += src_box.height * ry;
                src_box.width *= rw;
                src_box.height *= rh;
            }
        }

        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            struct wlr_scene_buffer *slice =
                wlr_scene_buffer_create(toplevel->anim_tree, toplevel->anim_buffer);
            if (slice == NULL) {
                continue;
            }

            struct wlr_fbox slice_src = src_box;
            if (toplevel->anim_horizontal) {
                double f0 = (double)i / (double)AGILDO_GENIE_SLICES;
                double f1 = (double)(i + 1) / (double)AGILDO_GENIE_SLICES;
                slice_src.x = src_box.x + src_box.width * f0;
                slice_src.width = src_box.width * (f1 - f0);
                if (slice_src.width < 1.0) {
                    slice_src.width = 1.0;
                }
            } else {
                double f0 = (double)i / (double)AGILDO_GENIE_SLICES;
                double f1 = (double)(i + 1) / (double)AGILDO_GENIE_SLICES;
                slice_src.y = src_box.y + src_box.height * f0;
                slice_src.height = src_box.height * (f1 - f0);
                if (slice_src.height < 1.0) {
                    slice_src.height = 1.0;
                }
            }

            wlr_scene_buffer_set_source_box(slice, &slice_src);
            wlr_scene_buffer_set_transform(slice, surface->current.transform);
            wlr_scene_buffer_set_filter_mode(slice, WLR_SCALE_FILTER_BILINEAR);
            toplevel->anim_slices[i] = slice;
        }
        return true;
    }

    const float fallback_color[4] = {0.09f, 0.10f, 0.12f, 1.0f};
    toplevel->anim_fallback_rect = wlr_scene_rect_create(
        toplevel->anim_tree,
        toplevel->anim_win_box.width > 0 ? toplevel->anim_win_box.width : 100,
        toplevel->anim_win_box.height > 0 ? toplevel->anim_win_box.height : 100,
        fallback_color
    );
    return toplevel->anim_fallback_rect != NULL;
}

static void apply_toplevel_genie_progress(struct AgildoToplevel *toplevel, double progress) {
    if (toplevel == NULL || toplevel->anim_tree == NULL) {
        return;
    }

    progress = agildo_clamp01(progress);
    toplevel->anim_last_progress = progress;

    double p = (toplevel->anim_kind == AGILDO_ANIM_MINIMIZING)
        ? progress
        : (1.0 - progress);

    double pinch = agildo_smoothstep(p / 0.42);
    double slide = agildo_smoothstep((p - 0.16) / 0.84);
    double reach_t = agildo_clamp01(p / 0.46);
    double reach = 1.0 - (1.0 - reach_t) * (1.0 - reach_t);
    float opacity = (p > 0.82)
        ? (float)(1.0 - ((p - 0.82) / 0.18) * 0.85)
        : 1.0f;

    double win_x = (double)toplevel->anim_win_box.x;
    double win_y = (double)toplevel->anim_win_box.y;
    double win_w = (double)(toplevel->anim_win_box.width > 16 ? toplevel->anim_win_box.width : 16);
    double win_h = (double)(toplevel->anim_win_box.height > 16 ? toplevel->anim_win_box.height : 16);

    double icon_x = (double)toplevel->anim_icon_box.x;
    double icon_y = (double)toplevel->anim_icon_box.y;
    double icon_w = (double)(toplevel->anim_icon_box.width > 8 ? toplevel->anim_icon_box.width : 8);
    double icon_h = (double)(toplevel->anim_icon_box.height > 8 ? toplevel->anim_icon_box.height : 8);

    if (toplevel->anim_fallback_rect != NULL) {
        double eased = agildo_smoothstep(p);
        int fx = (int)round(win_x + (icon_x - win_x) * eased);
        int fy = (int)round(win_y + (icon_y - win_y) * eased);
        int fw = (int)round(win_w + (icon_w - win_w) * eased);
        int fh = (int)round(win_h + (icon_h - win_h) * eased);
        if (fw < 4) fw = 4;
        if (fh < 4) fh = 4;
        const float col[4] = {
            0.09f * opacity,
            0.10f * opacity,
            0.12f * opacity,
            opacity,
        };
        wlr_scene_node_set_position(&toplevel->anim_fallback_rect->node, fx, fy);
        wlr_scene_rect_set_size(toplevel->anim_fallback_rect, fw, fh);
        wlr_scene_rect_set_color(toplevel->anim_fallback_rect, col);
        return;
    }

    if (!toplevel->anim_horizontal) {
        bool toward_bottom = (icon_y + icon_h * 0.5) >= (win_y + win_h * 0.5);
        double cur_top = toward_bottom
            ? win_y + (icon_y - win_y) * slide
            : win_y + (icon_y - win_y) * reach;
        double cur_bot = toward_bottom
            ? (win_y + win_h) + ((icon_y + icon_h) - (win_y + win_h)) * reach
            : (win_y + win_h) + ((icon_y + icon_h) - (win_y + win_h)) * slide;
        if (cur_bot <= cur_top + 1.0) {
            cur_bot = cur_top + 1.0;
        }
        double funnel_start = toward_bottom ? win_y : icon_y;
        double funnel_end = toward_bottom ? (icon_y + icon_h) : (win_y + win_h);
        double funnel_span = funnel_end - funnel_start;
        if (funnel_span < 1.0) {
            funnel_span = 1.0;
        }

        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            struct wlr_scene_buffer *slice = toplevel->anim_slices[i];
            if (slice == NULL) {
                continue;
            }
            double y0 = cur_top + (cur_bot - cur_top) * ((double)i / (double)AGILDO_GENIE_SLICES);
            double y1 = cur_top + (cur_bot - cur_top) * ((double)(i + 1) / (double)AGILDO_GENIE_SLICES);
            int iy0 = (int)round(y0);
            int iy1 = (int)round(y1);
            int ih = iy1 - iy0;
            if (ih < 1) {
                ih = 1;
            }

            double mid_y = 0.5 * (y0 + y1);
            double v = agildo_clamp01((mid_y - funnel_start) / funnel_span);
            if (!toward_bottom) {
                v = 1.0 - v;
            }
            double s = 0.5 - 0.5 * cos(AGILDO_PI * v);
            double w_curve = pinch * s;
            double factor = w_curve + (1.0 - w_curve) * (slide * slide);

            double left_x = win_x + (icon_x - win_x) * factor;
            double right_x = (win_x + win_w) + ((icon_x + icon_w) - (win_x + win_w)) * factor;
            int ix = (int)round(left_x);
            int iw = (int)round(right_x - left_x);
            if (iw < 1) {
                iw = 1;
            }

            wlr_scene_node_set_position(&slice->node, ix, iy0);
            wlr_scene_buffer_set_dest_size(slice, iw, ih);
            wlr_scene_buffer_set_opacity(slice, opacity);
        }
    } else {
        bool toward_right = (icon_x + icon_w * 0.5) >= (win_x + win_w * 0.5);
        double cur_left = toward_right
            ? win_x + (icon_x - win_x) * slide
            : win_x + (icon_x - win_x) * reach;
        double cur_right = toward_right
            ? (win_x + win_w) + ((icon_x + icon_w) - (win_x + win_w)) * reach
            : (win_x + win_w) + ((icon_x + icon_w) - (win_x + win_w)) * slide;
        if (cur_right <= cur_left + 1.0) {
            cur_right = cur_left + 1.0;
        }
        double funnel_start = toward_right ? win_x : icon_x;
        double funnel_end = toward_right ? (icon_x + icon_w) : (win_x + win_w);
        double funnel_span = funnel_end - funnel_start;
        if (funnel_span < 1.0) {
            funnel_span = 1.0;
        }

        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            struct wlr_scene_buffer *slice = toplevel->anim_slices[i];
            if (slice == NULL) {
                continue;
            }
            double x0 = cur_left + (cur_right - cur_left) * ((double)i / (double)AGILDO_GENIE_SLICES);
            double x1 = cur_left + (cur_right - cur_left) * ((double)(i + 1) / (double)AGILDO_GENIE_SLICES);
            int ix0 = (int)round(x0);
            int ix1 = (int)round(x1);
            int iw = ix1 - ix0;
            if (iw < 1) {
                iw = 1;
            }

            double mid_x = 0.5 * (x0 + x1);
            double v = agildo_clamp01((mid_x - funnel_start) / funnel_span);
            if (!toward_right) {
                v = 1.0 - v;
            }
            double s = 0.5 - 0.5 * cos(AGILDO_PI * v);
            double w_curve = pinch * s;
            double factor = w_curve + (1.0 - w_curve) * (slide * slide);

            double top_y = win_y + (icon_y - win_y) * factor;
            double bot_y = (win_y + win_h) + ((icon_y + icon_h) - (win_y + win_h)) * factor;
            int iy = (int)round(top_y);
            int ih = (int)round(bot_y - top_y);
            if (ih < 1) {
                ih = 1;
            }

            wlr_scene_node_set_position(&slice->node, ix0, iy);
            wlr_scene_buffer_set_dest_size(slice, iw, ih);
            wlr_scene_buffer_set_opacity(slice, opacity);
        }
    }
}

static void schedule_output_frames(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoOutput *output = NULL;
    wl_list_for_each(output, &server->outputs, link) {
        if (output->wlr_output != NULL && output->wlr_output->enabled) {
            wlr_output_schedule_frame(output->wlr_output);
        }
    }
}

static struct wlr_box get_minimize_target_box(struct AgildoToplevel *toplevel) {
    if (toplevel->has_minimize_target &&
        toplevel->minimize_target.width > 0 &&
        toplevel->minimize_target.height > 0) {
        return toplevel->minimize_target;
    }

    if (toplevel->server->dock_geom.valid &&
        toplevel->server->dock_geom.layout_box.width > 0 &&
        toplevel->server->dock_geom.layout_box.height > 0) {
        const struct wlr_box *d = &toplevel->server->dock_geom.layout_box;
        return (struct wlr_box){
            .x = d->x + d->width / 2 - 24,
            .y = d->y + d->height / 2 - 24,
            .width = 48,
            .height = 48,
        };
    }

    struct wlr_box full = {0, 0, 1280, 720};
    struct AgildoOutput *output = get_toplevel_output(toplevel);
    if (output != NULL) {
        get_output_full_box(output, &full);
    }
    return (struct wlr_box){
        .x = full.x + full.width / 2 - 24,
        .y = full.y + full.height - 56,
        .width = 48,
        .height = 48,
    };
}

static uint64_t monotonic_ms_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

struct AgildoPixelBuffer {
    struct wlr_buffer base;
    uint8_t *data;
    uint32_t format;
    size_t stride;
};

static void pixel_buffer_destroy(struct wlr_buffer *wlr_buffer) {
    struct AgildoPixelBuffer *buf = wl_container_of(wlr_buffer, buf, base);
    wlr_buffer_finish(&buf->base);
    free(buf->data);
    free(buf);
}

static bool pixel_buffer_begin_data_ptr_access(
    struct wlr_buffer *wlr_buffer,
    uint32_t flags,
    void **data,
    uint32_t *format,
    size_t *stride
) {
    if ((flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE) != 0) {
        return false;
    }
    struct AgildoPixelBuffer *buf = wl_container_of(wlr_buffer, buf, base);
    *data = buf->data;
    *format = buf->format;
    *stride = buf->stride;
    return buf->data != NULL;
}

static void pixel_buffer_end_data_ptr_access(struct wlr_buffer *wlr_buffer) {
    (void)wlr_buffer;
}

static const struct wlr_buffer_impl pixel_buffer_impl = {
    .destroy = pixel_buffer_destroy,
    .begin_data_ptr_access = pixel_buffer_begin_data_ptr_access,
    .end_data_ptr_access = pixel_buffer_end_data_ptr_access,
};

static struct wlr_buffer *load_wallpaper_buffer(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return NULL;
    }

    GError *err = NULL;
    GdkPixbuf *raw = gdk_pixbuf_new_from_file(path, &err);
    if (raw == NULL) {
        wlr_log(
            WLR_ERROR,
            "[agildo:wallpaper] Falha ao carregar '%s': %s",
            path,
            err != NULL ? err->message : "erro desconhecido"
        );
        if (err != NULL) {
            g_error_free(err);
        }
        return NULL;
    }

    GdkPixbuf *oriented = gdk_pixbuf_apply_embedded_orientation(raw);
    g_object_unref(raw);
    if (oriented == NULL) {
        wlr_log(WLR_ERROR, "[agildo:wallpaper] Falha ao orientar imagem '%s'", path);
        return NULL;
    }

    int width = gdk_pixbuf_get_width(oriented);
    int height = gdk_pixbuf_get_height(oriented);
    int n_channels = gdk_pixbuf_get_n_channels(oriented);
    int rowstride = gdk_pixbuf_get_rowstride(oriented);
    const guint8 *src_pixels = gdk_pixbuf_get_pixels(oriented);

    if (width <= 0 || height <= 0 || src_pixels == NULL ||
        (n_channels != 3 && n_channels != 4)) {
        wlr_log(
            WLR_ERROR,
            "[agildo:wallpaper] Formato de imagem invalido (%dx%d ch=%d) em '%s'",
            width,
            height,
            n_channels,
            path
        );
        g_object_unref(oriented);
        return NULL;
    }

    size_t dst_stride = (size_t)width * 4u;
    if ((size_t)height > SIZE_MAX / dst_stride) {
        g_object_unref(oriented);
        return NULL;
    }

    uint8_t *dst_pixels = malloc(dst_stride * (size_t)height);
    if (dst_pixels == NULL) {
        g_object_unref(oriented);
        return NULL;
    }

    for (int y = 0; y < height; ++y) {
        const guint8 *row = src_pixels + (size_t)y * (size_t)rowstride;
        uint8_t *out = dst_pixels + (size_t)y * dst_stride;
        for (int x = 0; x < width; ++x) {
            const guint8 *px = row + x * n_channels;
            uint32_t r = px[0];
            uint32_t g = px[1];
            uint32_t b = px[2];
            if (n_channels == 4 && px[3] < 255) {
                uint32_t a = px[3];
                uint32_t inv_a = 255u - a;
                r = (r * a + 23u * inv_a) / 255u;
                g = (g * a + 26u * inv_a) / 255u;
                b = (b * a + 31u * inv_a) / 255u;
            }
            out[x * 4 + 0] = (uint8_t)b;
            out[x * 4 + 1] = (uint8_t)g;
            out[x * 4 + 2] = (uint8_t)r;
            out[x * 4 + 3] = 255u;
        }
    }

    g_object_unref(oriented);

    struct AgildoPixelBuffer *buf = calloc(1, sizeof(*buf));
    if (buf == NULL) {
        free(dst_pixels);
        return NULL;
    }
    buf->data = dst_pixels;
    buf->format = DRM_FORMAT_XRGB8888;
    buf->stride = dst_stride;
    wlr_buffer_init(&buf->base, &pixel_buffer_impl, width, height);

    wlr_log(
        WLR_INFO,
        "[agildo:wallpaper] loaded path='%s' size=%dx%d",
        path,
        width,
        height
    );
    return &buf->base;
}

static void update_output_wallpaper(struct AgildoOutput *output) {
    if (output == NULL || output->server == NULL ||
        output->server->destroying || output->server->wallpaper_buffer == NULL ||
        output->server->bg_tree == NULL) {
        return;
    }

    int eff_w = 0;
    int eff_h = 0;
    wlr_output_effective_resolution(output->wlr_output, &eff_w, &eff_h);
    if (eff_w <= 0 || eff_h <= 0) {
        return;
    }

    struct wlr_box out_box = {0};
    wlr_output_layout_get_box(output->server->output_layout, output->wlr_output, &out_box);

    if (output->bg_wallpaper == NULL) {
        output->bg_wallpaper = wlr_scene_buffer_create(
            output->server->bg_tree, output->server->wallpaper_buffer
        );
        if (output->bg_wallpaper == NULL) {
            return;
        }
        wlr_scene_buffer_set_filter_mode(
            output->bg_wallpaper, WLR_SCALE_FILTER_BILINEAR
        );
        if (output->bg_rect != NULL) {
            wlr_scene_node_place_above(
                &output->bg_wallpaper->node, &output->bg_rect->node
            );
        }
    }

    double buf_w = (double)output->server->wallpaper_buffer->width;
    double buf_h = (double)output->server->wallpaper_buffer->height;
    double img_aspect = buf_w / buf_h;
    double out_aspect = (double)eff_w / (double)eff_h;

    struct wlr_fbox src_box = {0};
    if (img_aspect > out_aspect) {
        src_box.height = buf_h;
        src_box.width = buf_h * out_aspect;
        src_box.x = (buf_w - src_box.width) * 0.5;
        src_box.y = 0.0;
    } else {
        src_box.width = buf_w;
        src_box.height = buf_w / out_aspect;
        src_box.x = 0.0;
        src_box.y = (buf_h - src_box.height) * 0.5;
    }

    wlr_scene_buffer_set_source_box(output->bg_wallpaper, &src_box);
    wlr_scene_buffer_set_dest_size(output->bg_wallpaper, eff_w, eff_h);
    wlr_scene_node_set_position(&output->bg_wallpaper->node, out_box.x, out_box.y);

    wlr_log(
        WLR_DEBUG,
        "[agildo:wallpaper] output=%s dst=(%d,%d %dx%d) src=(%.1f,%.1f %.1fx%.1f)",
        output->wlr_output->name ? output->wlr_output->name : "",
        out_box.x,
        out_box.y,
        eff_w,
        eff_h,
        src_box.x,
        src_box.y,
        src_box.width,
        src_box.height
    );
}

static bool has_agildo_shell_v2_client(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return false;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        if (wl_resource_get_version(client->resource) >= 2) {
            return true;
        }
    }
    return false;
}

static void send_toplevel_thumbnail_to_resource(
    struct AgildoToplevel *toplevel,
    struct wl_resource *resource
) {
    if (toplevel == NULL || resource == NULL ||
        wl_resource_get_version(resource) < 2 ||
        toplevel->thumb_pixels == NULL ||
        toplevel->thumb_width == 0 ||
        toplevel->thumb_height == 0 ||
        toplevel->thumb_stride == 0) {
        return;
    }

    size_t byte_size = (size_t)toplevel->thumb_stride * (size_t)toplevel->thumb_height;
    int fd = memfd_create("agildo-thumb", MFD_CLOEXEC);
    if (fd < 0) {
        return;
    }
    if (ftruncate(fd, (off_t)byte_size) < 0) {
        close(fd);
        return;
    }

    void *mapped = mmap(NULL, byte_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
        close(fd);
        return;
    }
    memcpy(mapped, toplevel->thumb_pixels, byte_size);
    munmap(mapped, byte_size);

    const char *app_id = toplevel->xdg_toplevel->app_id ? toplevel->xdg_toplevel->app_id : "";
    const char *title = toplevel->xdg_toplevel->title ? toplevel->xdg_toplevel->title : "";
    agildo_shell_v1_send_toplevel_thumbnail_frame(
        resource,
        toplevel->id,
        app_id,
        title,
        fd,
        DRM_FORMAT_ARGB8888,
        toplevel->thumb_width,
        toplevel->thumb_height,
        toplevel->thumb_stride
    );
    close(fd);
}

static void broadcast_toplevel_thumbnail(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL || toplevel->server->destroying ||
        toplevel->thumb_pixels == NULL) {
        return;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &toplevel->server->agildo_shell_resources, link) {
        if (wl_resource_get_version(client->resource) >= 2) {
            send_toplevel_thumbnail_to_resource(toplevel, client->resource);
        }
    }
}

static void capture_and_broadcast_toplevel_thumbnail(
    struct AgildoToplevel *toplevel,
    bool force
) {
    if (toplevel == NULL || toplevel->server == NULL ||
        toplevel->server->destroying || !toplevel->mapped) {
        return;
    }

    uint64_t now_ms = monotonic_ms_now();
    if (!force && toplevel->last_thumb_capture_ms > 0 &&
        (now_ms - toplevel->last_thumb_capture_ms) < 350ULL) {
        return;
    }

    struct wlr_surface *surface = toplevel->xdg_toplevel->base->surface;
    if (surface == NULL) {
        return;
    }
    struct wlr_texture *tex = wlr_surface_get_texture(surface);
    if (tex == NULL || tex->width == 0 || tex->height == 0) {
        return;
    }

    int src_x = 0;
    int src_y = 0;
    int src_w = (int)tex->width;
    int src_h = (int)tex->height;

    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int surf_w = surface->current.width;
    int surf_h = surface->current.height;
    if (surf_w > 0 && surf_h > 0 && geo.width > 0 && geo.height > 0 &&
        (geo.x > 0 || geo.y > 0 || geo.width < surf_w || geo.height < surf_h)) {
        int gx = (int)round((double)geo.x * ((double)tex->width / (double)surf_w));
        int gy = (int)round((double)geo.y * ((double)tex->height / (double)surf_h));
        int gw = (int)round((double)geo.width * ((double)tex->width / (double)surf_w));
        int gh = (int)round((double)geo.height * ((double)tex->height / (double)surf_h));
        if (gx < 0) gx = 0;
        if (gy < 0) gy = 0;
        if (gx < (int)tex->width && gy < (int)tex->height && gw > 4 && gh > 4) {
            if (gx + gw > (int)tex->width) gw = (int)tex->width - gx;
            if (gy + gh > (int)tex->height) gh = (int)tex->height - gy;
            if (gw > 4 && gh > 4) {
                src_x = gx;
                src_y = gy;
                src_w = gw;
                src_h = gh;
            }
        }
    }

    if (src_w <= 0 || src_h <= 0) {
        return;
    }

    size_t src_stride = (size_t)src_w * 4u;
    uint8_t *src_pixels = malloc(src_stride * (size_t)src_h);
    if (src_pixels == NULL) {
        return;
    }

    bool swap_rb = false;
    struct wlr_texture_read_pixels_options opts_argb = {
        .data = src_pixels,
        .format = DRM_FORMAT_ARGB8888,
        .stride = (uint32_t)src_stride,
        .dst_x = 0,
        .dst_y = 0,
        .src_box = {src_x, src_y, src_w, src_h},
    };
    if (!wlr_texture_read_pixels(tex, &opts_argb)) {
        struct wlr_texture_read_pixels_options opts_abgr = {
            .data = src_pixels,
            .format = DRM_FORMAT_ABGR8888,
            .stride = (uint32_t)src_stride,
            .dst_x = 0,
            .dst_y = 0,
            .src_box = {src_x, src_y, src_w, src_h},
        };
        if (!wlr_texture_read_pixels(tex, &opts_abgr)) {
            free(src_pixels);
            return;
        }
        swap_rb = true;
    }

    const int max_w = 240;
    const int max_h = 150;
    int dst_w = src_w;
    int dst_h = src_h;
    if (dst_w > max_w || dst_h > max_h) {
        double scale_w = (double)max_w / (double)src_w;
        double scale_h = (double)max_h / (double)src_h;
        double scale = scale_w < scale_h ? scale_w : scale_h;
        dst_w = (int)round((double)src_w * scale);
        dst_h = (int)round((double)src_h * scale);
    }
    if (dst_w < 16) dst_w = src_w < 16 ? src_w : 16;
    if (dst_h < 16) dst_h = src_h < 16 ? src_h : 16;

    uint32_t dst_stride = (uint32_t)dst_w * 4u;
    size_t dst_bytes = (size_t)dst_stride * (size_t)dst_h;
    if (toplevel->thumb_pixels == NULL ||
        toplevel->thumb_width != (uint32_t)dst_w ||
        toplevel->thumb_height != (uint32_t)dst_h) {
        uint8_t *resized = realloc(toplevel->thumb_pixels, dst_bytes);
        if (resized == NULL) {
            free(src_pixels);
            return;
        }
        toplevel->thumb_pixels = resized;
        toplevel->thumb_width = (uint32_t)dst_w;
        toplevel->thumb_height = (uint32_t)dst_h;
        toplevel->thumb_stride = dst_stride;
    }

    bool force_opaque =
        surface->buffer != NULL && wlr_buffer_is_opaque(&surface->buffer->base);

    for (int dy = 0; dy < dst_h; ++dy) {
        int sy0 = (dy * src_h) / dst_h;
        int sy1 = ((dy + 1) * src_h) / dst_h;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        if (sy1 > src_h) sy1 = src_h;

        uint8_t *dst_row = toplevel->thumb_pixels + (size_t)dy * dst_stride;
        for (int dx = 0; dx < dst_w; ++dx) {
            int sx0 = (dx * src_w) / dst_w;
            int sx1 = ((dx + 1) * src_w) / dst_w;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            if (sx1 > src_w) sx1 = src_w;

            uint32_t sum_b = 0;
            uint32_t sum_g = 0;
            uint32_t sum_r = 0;
            uint32_t sum_a = 0;
            uint32_t count = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                const uint8_t *row = src_pixels + (size_t)sy * src_stride;
                for (int sx = sx0; sx < sx1; ++sx) {
                    const uint8_t *p = row + (size_t)sx * 4u;
                    uint32_t c0 = p[0];
                    uint32_t c1 = p[1];
                    uint32_t c2 = p[2];
                    uint32_t ca = force_opaque ? 255u : p[3];
                    sum_b += swap_rb ? c2 : c0;
                    sum_g += c1;
                    sum_r += swap_rb ? c0 : c2;
                    sum_a += ca;
                    count++;
                }
            }

            uint32_t b = sum_b / count;
            uint32_t g = sum_g / count;
            uint32_t r = sum_r / count;
            uint32_t a = sum_a / count;
            if (a < 255u) {
                uint32_t inv_a = 255u - a;
                b += (31u * inv_a) / 255u;
                g += (26u * inv_a) / 255u;
                r += (23u * inv_a) / 255u;
                if (b > 255u) b = 255u;
                if (g > 255u) g = 255u;
                if (r > 255u) r = 255u;
            }
            dst_row[dx * 4 + 0] = (uint8_t)b;
            dst_row[dx * 4 + 1] = (uint8_t)g;
            dst_row[dx * 4 + 2] = (uint8_t)r;
            dst_row[dx * 4 + 3] = 255u;
        }
    }

    free(src_pixels);
    toplevel->last_thumb_capture_ms = now_ms;

    wlr_log(
        WLR_DEBUG,
        "[agildo:thumb] id=%u size=%dx%d force=%d",
        toplevel->id,
        dst_w,
        dst_h,
        force ? 1 : 0
    );
    broadcast_toplevel_thumbnail(toplevel);
}

static void set_toplevel_minimized(struct AgildoToplevel *toplevel, bool minimize) {
    if (toplevel == NULL || toplevel->server == NULL || !toplevel->mapped) {
        return;
    }

    struct AgildoServer *server = toplevel->server;
    if (toplevel->minimized == minimize) {
        return;
    }

    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int base_w = geo.width > 0 ? geo.width : 100;
    int base_h = geo.height > 0 ? geo.height : 100;
    struct wlr_box icon_box = get_minimize_target_box(toplevel);

    double start_progress = 0.0;
    enum AgildoAnimKind prev_kind = toplevel->anim_kind;
    if (prev_kind != AGILDO_ANIM_NONE) {
        start_progress = agildo_clamp01(1.0 - toplevel->anim_last_progress);
    }

    toplevel->minimized = minimize;
    toplevel->anim_duration_ms = 300;
    toplevel->anim_horizontal = server->dock_geom.valid &&
        (server->dock_geom.edge == AGILDO_SHELL_V1_EDGE_LEFT ||
         server->dock_geom.edge == AGILDO_SHELL_V1_EDGE_RIGHT);

    const char *app_id = toplevel->xdg_toplevel->app_id
        ? toplevel->xdg_toplevel->app_id
        : "";

    if (minimize) {
        capture_and_broadcast_toplevel_thumbnail(toplevel, true);
        if (toplevel == server->grabbed_toplevel) {
            reset_cursor_mode(server);
        }
        if (prev_kind != AGILDO_ANIM_RESTORING) {
            toplevel->anim_restore_x = toplevel->scene_tree->node.x;
            toplevel->anim_restore_y = toplevel->scene_tree->node.y;
        }
        toplevel->anim_win_box = (struct wlr_box){
            .x = toplevel->anim_restore_x,
            .y = toplevel->anim_restore_y,
            .width = base_w,
            .height = base_h,
        };
        toplevel->anim_icon_box = icon_box;
        toplevel->anim_kind = AGILDO_ANIM_MINIMIZING;
        toplevel->anim_clock_started = false;
        toplevel->anim_start_progress = start_progress;
        toplevel->anim_last_progress = start_progress;

        wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
        create_toplevel_genie_tree(toplevel);
        apply_toplevel_genie_progress(toplevel, start_progress);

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
        wlr_log(
            WLR_DEBUG,
            "[agildo:anim] id=%u type=minimize start from=(%d,%d %dx%d) to=(%d,%d %dx%d) duration_ms=%d",
            toplevel->id,
            toplevel->anim_win_box.x,
            toplevel->anim_win_box.y,
            toplevel->anim_win_box.width,
            toplevel->anim_win_box.height,
            toplevel->anim_icon_box.x,
            toplevel->anim_icon_box.y,
            toplevel->anim_icon_box.width,
            toplevel->anim_icon_box.height,
            toplevel->anim_duration_ms
        );
        update_dock_occlusion(server);
        broadcast_focused_toplevel(server);
        schedule_output_frames(server);
    } else {
        int rx = toplevel->anim_restore_x;
        int ry = toplevel->anim_restore_y;
        clamp_toplevel_position(toplevel, &rx, &ry, false);
        toplevel->anim_restore_x = rx;
        toplevel->anim_restore_y = ry;
        wlr_scene_node_set_position(&toplevel->scene_tree->node, rx, ry);

        toplevel->anim_win_box = (struct wlr_box){
            .x = rx,
            .y = ry,
            .width = base_w,
            .height = base_h,
        };
        toplevel->anim_icon_box = icon_box;
        toplevel->anim_kind = AGILDO_ANIM_RESTORING;
        toplevel->anim_clock_started = false;
        toplevel->anim_start_progress = start_progress;
        toplevel->anim_last_progress = start_progress;

        wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
        create_toplevel_genie_tree(toplevel);
        apply_toplevel_genie_progress(toplevel, start_progress);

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
        wlr_log(
            WLR_DEBUG,
            "[agildo:anim] id=%u type=restore start from=(%d,%d %dx%d) to=(%d,%d %dx%d) duration_ms=%d",
            toplevel->id,
            toplevel->anim_icon_box.x,
            toplevel->anim_icon_box.y,
            toplevel->anim_icon_box.width,
            toplevel->anim_icon_box.height,
            toplevel->anim_win_box.x,
            toplevel->anim_win_box.y,
            toplevel->anim_win_box.width,
            toplevel->anim_win_box.height,
            toplevel->anim_duration_ms
        );
        focus_toplevel(toplevel);
        if (toplevel->anim_tree != NULL) {
            wlr_scene_node_raise_to_top(&toplevel->anim_tree->node);
        }
        schedule_output_frames(server);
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
        struct AgildoToplevel *candidate = (struct AgildoToplevel *)tag->ptr;
        if (candidate != NULL && candidate->minimized) {
            *surface = NULL;
            return;
        }
        *out_toplevel = candidate;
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
        update_dock_occlusion(server);
        broadcast_focused_toplevel(server);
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

    int nx = (int)(server->cursor->x - server->grab_x);
    int ny = (int)(server->cursor->y - server->grab_y);
    clamp_toplevel_position(toplevel, &nx, &ny, true);

    wlr_scene_node_set_position(&toplevel->scene_tree->node, nx, ny);
    update_dock_occlusion(server);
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

    struct wlr_box work = {0};
    struct wlr_box full = {0};
    bool has_work = !toplevel->fullscreen && get_toplevel_work_area(toplevel, &work, &full);
    int work_right = work.x + work.width;
    int work_bottom = work.y + work.height;
    int full_right = full.x + full.width;
    int full_bottom = full.y + full.height;

    if (server->resize_edges & WLR_EDGE_TOP) {
        new_top = (int)border_y;
        if (has_work && new_top < work.y) {
            new_top = work.y;
        }
        if (new_top >= new_bottom - min_size) {
            new_top = new_bottom - min_size;
        }
    } else if (server->resize_edges & WLR_EDGE_BOTTOM) {
        new_bottom = (int)border_y;
        if (has_work && work_bottom < full_bottom && new_bottom > work_bottom) {
            new_bottom = work_bottom;
        }
        if (new_bottom <= new_top + min_size) {
            new_bottom = new_top + min_size;
        }
    }

    if (server->resize_edges & WLR_EDGE_LEFT) {
        new_left = (int)border_x;
        if (has_work && work.x > full.x && new_left < work.x) {
            new_left = work.x;
        }
        if (new_left >= new_right - min_size) {
            new_left = new_right - min_size;
        }
    } else if (server->resize_edges & WLR_EDGE_RIGHT) {
        new_right = (int)border_x;
        if (has_work && work_right < full_right && new_right > work_right) {
            new_right = work_right;
        }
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
    update_dock_occlusion(server);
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

        reposition_visible_toplevels_for_work_area(server);
        update_dock_occlusion(server);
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
                update_output_wallpaper(output);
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

static bool tick_toplevel_animations(
    struct AgildoServer *server,
    const struct timespec *now
) {
    if (server == NULL || server->destroying) {
        return false;
    }

    bool any_active = false;
    struct AgildoToplevel *toplevel = NULL;
    struct AgildoToplevel *tmp = NULL;
    wl_list_for_each_safe(toplevel, tmp, &server->toplevels, link) {
        if (toplevel->anim_kind == AGILDO_ANIM_NONE) {
            continue;
        }

        if (!toplevel->anim_clock_started) {
            toplevel->anim_start = *now;
            toplevel->anim_clock_started = true;
            double first_t = toplevel->anim_start_progress;
            if (first_t < 0.03) {
                first_t = 0.03;
            }
            apply_toplevel_genie_progress(toplevel, first_t);
            any_active = true;
            continue;
        }

        double elapsed_ms =
            (double)(now->tv_sec - toplevel->anim_start.tv_sec) * 1000.0 +
            (double)(now->tv_nsec - toplevel->anim_start.tv_nsec) / 1000000.0;
        int duration = toplevel->anim_duration_ms > 0 ? toplevel->anim_duration_ms : 300;
        double span = 1.0 - toplevel->anim_start_progress;
        if (span < 0.01) {
            span = 0.01;
        }
        double rem_duration = (double)duration * span;
        double t = toplevel->anim_start_progress + span * (elapsed_ms / rem_duration);

        if (t >= 1.0) {
            enum AgildoAnimKind finished_kind = toplevel->anim_kind;
            cancel_toplevel_animation(toplevel);
            wlr_scene_node_set_position(
                &toplevel->scene_tree->node,
                toplevel->anim_restore_x,
                toplevel->anim_restore_y
            );
            if (finished_kind == AGILDO_ANIM_MINIMIZING) {
                wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
            } else {
                wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);
                wlr_scene_node_raise_to_top(&toplevel->scene_tree->node);
                update_toplevel_backdrop(toplevel);
            }
            wlr_log(
                WLR_DEBUG,
                "[agildo:anim] id=%u type=%s done",
                toplevel->id,
                finished_kind == AGILDO_ANIM_MINIMIZING ? "minimize" : "restore"
            );
        } else {
            apply_toplevel_genie_progress(toplevel, t);
            any_active = true;
        }
    }

    return any_active;
}

static void output_frame(struct wl_listener *listener, void *data) {
    struct AgildoOutput *output = wl_container_of(listener, output, frame);
    struct wlr_scene *scene = output->server->scene;
    struct wlr_scene_output *scene_output =
        wlr_scene_get_scene_output(scene, output->wlr_output);
    if (scene_output == NULL) {
        return;
    }

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    bool animating = tick_toplevel_animations(output->server, &now);

    wlr_scene_output_commit(scene_output, NULL);

    clock_gettime(CLOCK_MONOTONIC, &now);
    wlr_scene_output_send_frame_done(scene_output, &now);

    if (has_agildo_shell_v2_client(output->server)) {
        uint64_t now_ms =
            (uint64_t)now.tv_sec * 1000ULL + (uint64_t)(now.tv_nsec / 1000000L);
        struct AgildoToplevel *min_t = NULL;
        wl_list_for_each(min_t, &output->server->toplevels, link) {
            if (min_t->mapped && min_t->minimized &&
                min_t->anim_kind == AGILDO_ANIM_NONE &&
                get_toplevel_output(min_t) == output &&
                (min_t->last_min_frame_done_ms == 0 ||
                 (now_ms - min_t->last_min_frame_done_ms) >= 350ULL)) {
                min_t->last_min_frame_done_ms = now_ms;
                wlr_surface_send_frame_done(min_t->xdg_toplevel->base->surface, &now);
            }
        }
    }

    if (animating) {
        wlr_output_schedule_frame(output->wlr_output);
    }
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
        update_output_wallpaper(output);

        arrange_layers(output);
        reposition_visible_toplevels_for_work_area(output->server);
        update_dock_occlusion(output->server);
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

    if (server->dock_geom.output == output->wlr_output) {
        server->dock_geom.output = NULL;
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

    if (output->bg_wallpaper != NULL && !server->destroying) {
        wlr_scene_node_destroy(&output->bg_wallpaper->node);
        output->bg_wallpaper = NULL;
    }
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
    update_output_wallpaper(output);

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
    struct wlr_foreign_toplevel_handle_v1_fullscreen_event *event = data;
    if (toplevel->minimized && event->fullscreen) {
        set_toplevel_minimized(toplevel, false);
    }
    set_toplevel_fullscreen(toplevel, event->fullscreen);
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
    if (toplevel->anim_kind != AGILDO_ANIM_NONE) {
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

        if (!toplevel->maximized && !toplevel->fullscreen) {
            struct wlr_box usable = {0};
            int base_x = 0;
            int base_y = 0;
            if (get_toplevel_work_area(toplevel, &usable, NULL)) {
                base_x = usable.x;
                base_y = usable.y;
            }
            int offset = 40 + (server->cascade_index % 8) * 28;
            server->cascade_index++;
            int pos_x = base_x + offset;
            int pos_y = base_y + offset;
            clamp_toplevel_position(toplevel, &pos_x, &pos_y, false);
            wlr_scene_node_set_position(&toplevel->scene_tree->node, pos_x, pos_y);
            toplevel->anim_restore_x = pos_x;
            toplevel->anim_restore_y = pos_y;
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
    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
}

static void xdg_toplevel_unmap(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, unmap);
    struct AgildoServer *server = toplevel->server;

    wlr_log(WLR_DEBUG, "[agildo:unmap] id=%u", toplevel->id);

    if (toplevel->anim_kind != AGILDO_ANIM_NONE) {
        cancel_toplevel_animation(toplevel);
    }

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
    free(toplevel->thumb_pixels);
    toplevel->thumb_pixels = NULL;
    toplevel->thumb_width = 0;
    toplevel->thumb_height = 0;
    toplevel->thumb_stride = 0;
    toplevel->last_thumb_capture_ms = 0;
    toplevel->last_min_frame_done_ms = 0;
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

    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
}

static void xdg_toplevel_commit(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, commit);
    struct wlr_xdg_surface *xdg_surface = toplevel->xdg_toplevel->base;

    if (xdg_surface->initial_commit) {
        if (toplevel->xdg_toplevel->requested.fullscreen) {
            set_toplevel_fullscreen(toplevel, true);
        } else if (toplevel->xdg_toplevel->requested.maximized) {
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
            bool first_size = (toplevel->last_logged_width == 0 && toplevel->last_logged_height == 0);
            toplevel->last_logged_width = w;
            toplevel->last_logged_height = h;
            if (first_size && !toplevel->maximized && !toplevel->fullscreen &&
                toplevel->anim_kind == AGILDO_ANIM_NONE) {
                int cx = toplevel->scene_tree->node.x;
                int cy = toplevel->scene_tree->node.y;
                if (clamp_toplevel_position(toplevel, &cx, &cy, false)) {
                    wlr_scene_node_set_position(&toplevel->scene_tree->node, cx, cy);
                }
            }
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
            update_dock_occlusion(toplevel->server);
        }
        if (toplevel->minimized && has_agildo_shell_v2_client(toplevel->server)) {
            capture_and_broadcast_toplevel_thumbnail(toplevel, false);
        }
    }
}

static void xdg_toplevel_destroy(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, destroy);
    struct AgildoServer *server = toplevel->server;

    wlr_log(WLR_DEBUG, "[agildo:destroy] id=%u", toplevel->id);

    cancel_toplevel_animation(toplevel);
    destroy_foreign_handle(toplevel);
    free(toplevel->thumb_pixels);
    toplevel->thumb_pixels = NULL;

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
    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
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
    if (!toplevel->xdg_toplevel->base->initialized) {
        return;
    }
    set_toplevel_fullscreen(toplevel, toplevel->xdg_toplevel->requested.fullscreen);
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
    if (toplevel->server->focused_toplevel == toplevel) {
        broadcast_focused_toplevel(toplevel->server);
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
    if (toplevel->server->focused_toplevel == toplevel) {
        broadcast_focused_toplevel(toplevel->server);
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
    int arg_x = 0;
    int arg_y = 0;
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
    } else if (sscanf(cmd, "move_focused %d %d", &arg_x, &arg_y) == 2) {
        struct AgildoToplevel *t = server->focused_toplevel;
        if (t != NULL && t->mapped && !t->minimized) {
            int nx = arg_x;
            int ny = arg_y;
            clamp_toplevel_position(t, &nx, &ny, true);
            wlr_scene_node_set_position(&t->scene_tree->node, nx, ny);
            wlr_log(
                WLR_DEBUG,
                "[agildo:move] id=%u pos=(%d,%d)",
                t->id,
                nx,
                ny
            );
            update_dock_occlusion(server);
        }
    } else if (sscanf(cmd, "resize_focused %d %d", &arg_x, &arg_y) == 2) {
        struct AgildoToplevel *t = server->focused_toplevel;
        if (t != NULL && t->mapped && !t->minimized) {
            int rw = arg_x > 100 ? arg_x : 100;
            int rh = arg_y > 100 ? arg_y : 100;
            struct wlr_box work = {0};
            if (!t->fullscreen && get_toplevel_work_area(t, &work, NULL)) {
                int max_w = work.x + work.width - t->scene_tree->node.x;
                int max_h = work.y + work.height - t->scene_tree->node.y;
                if (max_w >= 100 && rw > max_w) {
                    rw = max_w;
                }
                if (max_h >= 100 && rh > max_h) {
                    rh = max_h;
                }
            }
            wlr_xdg_toplevel_set_size(t->xdg_toplevel, rw, rh);
            update_dock_occlusion(server);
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

static void agildo_shell_set_dock_geometry(
    struct wl_client *client,
    struct wl_resource *resource,
    struct wl_resource *output_resource,
    struct wl_resource *surface_resource,
    int32_t x,
    int32_t y,
    int32_t width,
    int32_t height,
    uint32_t edge,
    uint32_t mode
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->destroying) {
        return;
    }

    struct AgildoServer *server = shell_client->server;
    struct wlr_output *target_output = NULL;
    if (output_resource != NULL) {
        target_output = wlr_output_from_resource(output_resource);
    }

    if (width <= 0 || height <= 0) {
        server->dock_geom.valid = false;
        server->dock_geom.output = target_output;
        server->dock_geom.layout_box = (struct wlr_box){0};
        server->dock_geom.edge = edge;
        server->dock_geom.mode = mode;
        wlr_log(
            WLR_DEBUG,
            "[agildo:shell] set_dock_geometry cleared edge=%u mode=%u",
            edge,
            mode
        );
        reposition_visible_toplevels_for_work_area(server);
        update_dock_occlusion(server);
        return;
    }

    int layout_x = x;
    int layout_y = y;
    bool offset_applied = false;
    if (surface_resource != NULL) {
        struct wlr_surface *wlr_surface = wlr_surface_from_resource(surface_resource);
        if (wlr_surface != NULL) {
            struct wlr_layer_surface_v1 *layer_surface =
                wlr_layer_surface_v1_try_from_wlr_surface(wlr_surface);
            if (layer_surface != NULL && layer_surface->data != NULL) {
                struct AgildoLayerSurface *layer = layer_surface->data;
                if (layer->scene_layer != NULL) {
                    layout_x += layer->scene_layer->tree->node.x;
                    layout_y += layer->scene_layer->tree->node.y;
                    offset_applied = true;
                }
                if (target_output == NULL && layer->output != NULL) {
                    target_output = layer->output->wlr_output;
                }
            } else {
                struct wlr_xdg_surface *xdg_surface =
                    wlr_xdg_surface_try_from_wlr_surface(wlr_surface);
                if (xdg_surface != NULL && xdg_surface->data != NULL) {
                    struct wlr_scene_tree *tree = xdg_surface->data;
                    int nx = 0;
                    int ny = 0;
                    if (wlr_scene_node_coords(&tree->node, &nx, &ny)) {
                        layout_x += nx;
                        layout_y += ny;
                        offset_applied = true;
                    }
                }
            }
        }
    }

    if (!offset_applied && target_output != NULL) {
        struct wlr_box out_box = {0};
        wlr_output_layout_get_box(server->output_layout, target_output, &out_box);
        layout_x += out_box.x;
        layout_y += out_box.y;
    }

    server->dock_geom.valid = true;
    server->dock_geom.output = target_output;
    server->dock_geom.layout_box = (struct wlr_box){
        .x = layout_x,
        .y = layout_y,
        .width = width,
        .height = height,
    };
    server->dock_geom.edge = edge;
    server->dock_geom.mode = mode;

    wlr_log(
        WLR_DEBUG,
        "[agildo:shell] set_dock_geometry layout=(%d,%d %dx%d) edge=%u mode=%u",
        layout_x,
        layout_y,
        width,
        height,
        edge,
        mode
    );

    if (mode == AGILDO_SHELL_V1_DOCK_MODE_FIXED) {
        reposition_visible_toplevels_for_work_area(server);
    }
    update_dock_occlusion(server);
}

static void agildo_shell_handle_destroy(
    struct wl_client *client,
    struct wl_resource *resource
) {
    (void)client;
    wl_resource_destroy(resource);
}

static const struct agildo_shell_v1_interface agildo_shell_impl = {
    .set_dock_geometry = agildo_shell_set_dock_geometry,
    .destroy = agildo_shell_handle_destroy,
};

static void agildo_shell_resource_destroy(struct wl_resource *resource) {
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client != NULL) {
        wl_list_remove(&shell_client->link);
        free(shell_client);
    }
}

static void agildo_shell_bind(
    struct wl_client *client,
    void *data,
    uint32_t version,
    uint32_t id
) {
    struct AgildoServer *server = data;
    struct wl_resource *resource =
        wl_resource_create(client, &agildo_shell_v1_interface, version, id);
    if (resource == NULL) {
        wl_client_post_no_memory(client);
        return;
    }

    struct AgildoShellClient *shell_client = calloc(1, sizeof(*shell_client));
    if (shell_client == NULL) {
        wl_resource_destroy(resource);
        wl_client_post_no_memory(client);
        return;
    }

    shell_client->server = server;
    shell_client->resource = resource;
    wl_list_insert(&server->agildo_shell_resources, &shell_client->link);
    wl_resource_set_implementation(
        resource, &agildo_shell_impl, shell_client, agildo_shell_resource_destroy
    );

    pid_t pid = 0;
    wl_client_get_credentials(client, &pid, NULL, NULL);
    wlr_log(
        WLR_DEBUG,
        "[agildo:shell] bind agildo_shell_v1 client_pid=%d version=%u",
        (int)pid,
        version
    );

    bool occluded = false;
    bool active_max = false;
    bool active_full = false;
    compute_dock_occlusion_state(server, &occluded, &active_max, &active_full);
    server->has_sent_occlusion = true;
    server->last_dock_occluded = occluded;
    server->last_active_maximized = active_max;
    server->last_active_fullscreen = active_full;
    send_dock_occlusion_to_resource(server, resource);
    if (!server->has_sent_focused) {
        broadcast_focused_toplevel(server);
    } else {
        send_focused_toplevel_to_resource(server, resource);
    }
    if (version >= 2) {
        struct AgildoToplevel *t = NULL;
        wl_list_for_each(t, &server->toplevels, link) {
            if (t->mapped && t->minimized && t->thumb_pixels != NULL) {
                send_toplevel_thumbnail_to_resource(t, resource);
            }
        }
    }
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
    wl_list_init(&server->agildo_shell_resources);

    if (config != NULL) {
        server->xkb_layout = dup_or_null(config->xkb_layout);
        server->xkb_model = dup_or_null(config->xkb_model);
        server->xkb_variant = dup_or_null(config->xkb_variant);
        server->xkb_options = dup_or_null(config->xkb_options);
        server->repeat_rate = config->repeat_rate;
        server->repeat_delay = config->repeat_delay;
        if (config->wallpaper_path != NULL && config->wallpaper_path[0] != '\0') {
            server->wallpaper_buffer = load_wallpaper_buffer(config->wallpaper_path);
        }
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

    server->agildo_shell_global = wl_global_create(
        server->wl_display, &agildo_shell_v1_interface, 2, server, agildo_shell_bind
    );
    if (server->agildo_shell_global == NULL) {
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

    if (server->agildo_shell_global != NULL) {
        wl_global_destroy(server->agildo_shell_global);
        server->agildo_shell_global = NULL;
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

    if (server->wallpaper_buffer != NULL) {
        wlr_buffer_drop(server->wallpaper_buffer);
        server->wallpaper_buffer = NULL;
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

    free(server->last_focused_app_id);
    free(server->last_focused_title);
    free(server->xkb_layout);
    free(server->xkb_model);
    free(server->xkb_variant);
    free(server->xkb_options);
    free(backend);

    wlr_log(WLR_INFO, "[agildo:shutdown] Encerramento concluido.");
}
