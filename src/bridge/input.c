#include "wlr_internal.h"

void reset_cursor_mode(struct AgildoServer *server) {
    server->cursor_mode = AGILDO_CURSOR_PASSTHROUGH;
    server->grabbed_toplevel = NULL;
    server->grabbed_xwayland = NULL;
    server->compositor_grab = false;
    server->grab_maximized_pending = false;
    server->grab_move_pending = false;
    server->grab_moved = false;
    server->resize_edges = 0;
}

void desktop_node_at_ex(
    struct AgildoServer *server,
    double lx,
    double ly,
    struct wlr_surface **surface,
    double *sx,
    double *sy,
    struct AgildoToplevel **out_toplevel,
    struct AgildoXwaylandView **out_xwayland,
    struct AgildoLayerSurface **out_layer
) {
    *surface = NULL;
    if (out_toplevel != NULL) *out_toplevel = NULL;
    if (out_xwayland != NULL) *out_xwayland = NULL;
    if (out_layer != NULL) *out_layer = NULL;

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
        if (out_toplevel != NULL) *out_toplevel = candidate;
    } else if (tag->kind == AGILDO_NODE_XWAYLAND) {
        struct AgildoXwaylandView *xcandidate = (struct AgildoXwaylandView *)tag->ptr;
        if (xcandidate != NULL && xcandidate->minimized) {
            *surface = NULL;
            return;
        }
        if (xcandidate != NULL &&
            scene_buffer->point_accepts_input != xwayland_scaled_point_accepts_input &&
            xcandidate->visual_scale > 0.0f &&
            fabsf(xcandidate->visual_scale - 1.0f) > 1e-4f) {
            if (sx != NULL) {
                *sx /= (double)xcandidate->visual_scale;
            }
            if (sy != NULL) {
                *sy /= (double)xcandidate->visual_scale;
            }
        }
        if (out_xwayland != NULL) *out_xwayland = xcandidate;
    } else if (tag->kind == AGILDO_NODE_LAYER) {
        if (out_layer != NULL) *out_layer = (struct AgildoLayerSurface *)tag->ptr;
    }
}

void desktop_node_at(
    struct AgildoServer *server,
    double lx,
    double ly,
    struct wlr_surface **surface,
    double *sx,
    double *sy,
    struct AgildoToplevel **out_toplevel,
    struct AgildoLayerSurface **out_layer
) {
    desktop_node_at_ex(
        server, lx, ly, surface, sx, sy, out_toplevel, NULL, out_layer
    );
}

void begin_interactive(
    struct AgildoToplevel *toplevel,
    enum AgildoCursorMode mode,
    uint32_t edges,
    bool compositor_initiated
) {
    if (toplevel == NULL || toplevel->server == NULL || toplevel->server->destroying ||
        !toplevel->mapped || toplevel->minimized || toplevel->fullscreen) {
        return;
    }

    struct AgildoServer *server = toplevel->server;
    if (server->cursor_mode != AGILDO_CURSOR_PASSTHROUGH) {
        return;
    }
    struct wlr_surface *focused_surface = server->seat->pointer_state.focused_surface;

    if (!compositor_initiated) {
        if (focused_surface == NULL || server->seat->pointer_state.button_count == 0) {
            return;
        }
        struct wlr_surface *focused_root = wlr_surface_get_root_surface(focused_surface);
        if (focused_root != toplevel->xdg_toplevel->base->surface ||
            wlr_xdg_popup_try_from_wlr_surface(focused_root) != NULL) {
            return;
        }
    }

    cancel_toplevel_open_animation(toplevel, true);
    cancel_toplevel_morph_animation(toplevel, true);
    cancel_toplevel_switch_animation(toplevel, true);
    toplevel->has_pending_fullscreen_restore = false;
    deactivate_pointer_constraint(server);

    server->grab_maximized_pending = false;
    server->grab_move_pending = false;
    server->grab_moved = false;
    if (toplevel->maximized) {
        if (mode == AGILDO_CURSOR_RESIZE) {
            return;
        }
        server->grabbed_toplevel = toplevel;
        server->cursor_mode = mode;
        server->compositor_grab = compositor_initiated;
        server->grab_maximized_pending = true;
        server->grab_start_x = server->cursor->x;
        server->grab_start_y = server->cursor->y;
        server->grab_x = server->cursor->x - toplevel->scene_tree->node.x;
        server->grab_y = server->cursor->y - toplevel->scene_tree->node.y;
        return;
    }

    server->grabbed_toplevel = toplevel;
    server->cursor_mode = mode;
    server->compositor_grab = compositor_initiated;

    if (mode == AGILDO_CURSOR_MOVE) {
        server->grab_start_x = server->cursor->x;
        server->grab_start_y = server->cursor->y;
        server->grab_move_pending = !compositor_initiated;
        server->grab_x = server->cursor->x - toplevel->scene_tree->node.x;
        server->grab_y = server->cursor->y - toplevel->scene_tree->node.y;
    } else if (mode == AGILDO_CURSOR_RESIZE) {
        struct wlr_box vis = {0};
        if (!get_toplevel_visible_box(toplevel, &vis)) {
            reset_cursor_mode(server);
            return;
        }
        double border_x = vis.x + ((edges & WLR_EDGE_RIGHT) ? vis.width : 0);
        double border_y = vis.y + ((edges & WLR_EDGE_BOTTOM) ? vis.height : 0);
        server->grab_x = server->cursor->x - border_x;
        server->grab_y = server->cursor->y - border_y;

        server->grab_geobox = vis;
        server->resize_edges = edges;
    }
}

static uint32_t compute_xwayland_resize_edges(
    struct AgildoXwaylandView *view,
    double cursor_x,
    double cursor_y
) {
    if (view == NULL || view->scene_tree == NULL || view->xsurface == NULL) {
        return 0;
    }
    int w = 100;
    int h = 100;
    get_xwayland_layout_size(view, &w, &h);
    double mid_x = (double)view->scene_tree->node.x + (double)w * 0.5;
    double mid_y = (double)view->scene_tree->node.y + (double)h * 0.5;
    uint32_t edges = 0;
    edges |= (cursor_x < mid_x) ? WLR_EDGE_LEFT : WLR_EDGE_RIGHT;
    edges |= (cursor_y < mid_y) ? WLR_EDGE_TOP : WLR_EDGE_BOTTOM;
    return edges;
}

void begin_interactive_xwayland(
    struct AgildoXwaylandView *view,
    enum AgildoCursorMode mode,
    uint32_t edges,
    bool compositor_initiated
) {
    if (view == NULL || view->server == NULL || view->server->destroying ||
        !view->mapped || view->minimized || view->fullscreen ||
        view->override_redirect || view->scene_tree == NULL || view->xsurface == NULL) {
        return;
    }
    struct AgildoServer *server = view->server;
    if (server->cursor_mode != AGILDO_CURSOR_PASSTHROUGH) {
        return;
    }
    cancel_xwayland_switch_animation(view, true);
    deactivate_pointer_constraint(server);

    server->grab_maximized_pending = false;
    server->grab_move_pending = false;
    server->grab_moved = false;
    if (view->maximized) {
        if (mode == AGILDO_CURSOR_RESIZE) {
            return;
        }
        server->grabbed_xwayland = view;
        server->cursor_mode = mode;
        server->compositor_grab = compositor_initiated;
        server->grab_maximized_pending = true;
        server->grab_start_x = server->cursor->x;
        server->grab_start_y = server->cursor->y;
        server->grab_x = server->cursor->x - view->scene_tree->node.x;
        server->grab_y = server->cursor->y - view->scene_tree->node.y;
        return;
    }

    server->grabbed_xwayland = view;
    server->cursor_mode = mode;
    server->compositor_grab = compositor_initiated;
    if (mode == AGILDO_CURSOR_MOVE) {
        server->grab_start_x = server->cursor->x;
        server->grab_start_y = server->cursor->y;
        server->grab_move_pending = !compositor_initiated;
        server->grab_x = server->cursor->x - view->scene_tree->node.x;
        server->grab_y = server->cursor->y - view->scene_tree->node.y;
    } else if (mode == AGILDO_CURSOR_RESIZE) {
        int w = 100;
        int h = 100;
        get_xwayland_layout_size(view, &w, &h);
        int vx = view->scene_tree->node.x;
        int vy = view->scene_tree->node.y;
        double border_x = vx + ((edges & WLR_EDGE_RIGHT) ? w : 0);
        double border_y = vy + ((edges & WLR_EDGE_BOTTOM) ? h : 0);
        server->grab_x = server->cursor->x - border_x;
        server->grab_y = server->cursor->y - border_y;
        server->grab_geobox = (struct wlr_box){.x = vx, .y = vy, .width = w, .height = h};
        server->resize_edges = edges;
    }
}

bool clamp_xwayland_position(
    struct AgildoXwaylandView *view,
    int win_w,
    int win_h,
    int *in_out_x,
    int *in_out_y,
    bool strict_inside
) {
    if (view == NULL || view->server == NULL || in_out_x == NULL || in_out_y == NULL ||
        view->fullscreen || view->override_redirect) {
        return false;
    }
    struct AgildoOutput *output = get_xwayland_output(view);
    if (output == NULL) {
        return false;
    }
    struct wlr_box work = {0};
    struct wlr_box full = {0};
    if (!get_output_work_area(output, &work, &full)) {
        return false;
    }
    int w = win_w > 0 ? win_w : 100;
    int h = win_h > 0 ? win_h : 100;
    int orig_x = *in_out_x;
    int orig_y = *in_out_y;
    int x = orig_x;
    int y = orig_y;
    int work_right = work.x + work.width;
    int work_bottom = work.y + work.height;
    int full_bottom = full.y + full.height;
    int full_right = full.x + full.width;

    if (strict_inside) {
        if (w <= work.width) {
            if (x < work.x) x = work.x;
            if (x + w > work_right) x = work_right - w;
        } else {
            x = work.x;
        }
        if (h <= work.height) {
            if (y < work.y) y = work.y;
            if (y + h > work_bottom) y = work_bottom - h;
        } else {
            y = work.y;
        }
    } else {
        if (y < work.y) y = work.y;
        if (work_bottom < full_bottom && h <= work.height && y + h > work_bottom) {
            y = work_bottom - h;
        } else if (y > work_bottom - 40) {
            y = work_bottom - 40;
        }
        if (work.x > full.x && x < work.x) x = work.x;
        if (work_right < full_right && w <= work.width && x + w > work_right) {
            x = work_right - w;
        }
        if (x + w < work.x + 60) x = work.x + 60 - w;
        if (x > work_right - 60) x = work_right - 60;
    }
    *in_out_x = x;
    *in_out_y = y;
    return x != orig_x || y != orig_y;
}

static void process_xwayland_move(struct AgildoServer *server) {
    struct AgildoXwaylandView *view = server->grabbed_xwayland;
    if (view == NULL || !view->mapped || view->xsurface == NULL || view->scene_tree == NULL ||
        (!server->compositor_grab && server->seat->pointer_state.button_count == 0)) {
        reset_cursor_mode(server);
        return;
    }
    if (server->grab_maximized_pending) {
        double dx = server->cursor->x - server->grab_start_x;
        double dy = server->cursor->y - server->grab_start_y;
        if (dx * dx + dy * dy < 64.0) {
            return;
        }
        server->grab_maximized_pending = false;
        if (view->maximized) {
            if (server->topbar_reveal.pushed_xwayland == view) {
                reset_topbar_reveal(server, "xw_drag_unmaximize");
            }
            if (server->dock_reveal.max_xwayland == view) {
                reset_dock_reveal(server, "xw_drag_unmaximize");
            }
            int cur_w = 800;
            int cur_h = 600;
            get_xwayland_layout_size(view, &cur_w, &cur_h);
            struct wlr_box work = {0};
            struct AgildoOutput *out = get_xwayland_output(view);
            if (out != NULL) {
                get_output_work_area(out, &work, NULL);
            }
            int rw = (view->has_saved_geometry && view->saved_geometry.width >= 100)
                ? view->saved_geometry.width
                : (work.width > 0 ? (work.width * 3) / 4 : 960);
            int rh = (view->has_saved_geometry && view->saved_geometry.height >= 100)
                ? view->saved_geometry.height
                : (work.height > 0 ? (work.height * 3) / 4 : 640);
            double ratio = agildo_clamp01(
                (server->cursor->x - (double)view->scene_tree->node.x) / (double)cur_w
            );
            view->maximized = false;
            wlr_xwayland_surface_set_maximized(view->xsurface, false, false);
            if (view->foreign_handle != NULL) {
                wlr_foreign_toplevel_handle_v1_set_maximized(view->foreign_handle, false);
            }
            server->grab_x = ratio * (double)rw;
            server->grab_y = 18.0;
            int nx0 = (int)(server->cursor->x - server->grab_x);
            int ny0 = (int)(server->cursor->y - server->grab_y);
            clamp_xwayland_position(view, rw, rh, &nx0, &ny0, false);
            wlr_scene_node_set_position(&view->scene_tree->node, nx0, ny0);
            int x11_x0 = nx0;
            int x11_y0 = ny0;
            int x11_w0 = rw;
            int x11_h0 = rh;
            xw_layout_to_x11_pos(view, nx0, ny0, &x11_x0, &x11_y0);
            xw_layout_to_x11_size(view, rw, rh, &x11_w0, &x11_h0);
            wlr_xwayland_surface_configure(
                view->xsurface,
                (int16_t)x11_x0,
                (int16_t)x11_y0,
                (uint16_t)x11_w0,
                (uint16_t)x11_h0
            );
            update_dock_occlusion(server);
            broadcast_focused_toplevel(server);
            sync_topbar_reveal_state(server);
            return;
        }
    } else if (server->grab_move_pending) {
        double dx = server->cursor->x - server->grab_start_x;
        double dy = server->cursor->y - server->grab_start_y;
        if (dx * dx + dy * dy < 16.0) {
            return;
        }
        server->grab_move_pending = false;
    }

    int w = 100;
    int h = 100;
    get_xwayland_layout_size(view, &w, &h);
    int nx = (int)(server->cursor->x - server->grab_x);
    int ny = (int)(server->cursor->y - server->grab_y);
    clamp_xwayland_position(view, w, h, &nx, &ny, false);
    server->grab_moved = true;
    wlr_scene_node_set_position(&view->scene_tree->node, nx, ny);
    int x11_x = nx;
    int x11_y = ny;
    xw_layout_to_x11_pos(view, nx, ny, &x11_x, &x11_y);
    wlr_xwayland_surface_configure(
        view->xsurface,
        (int16_t)x11_x,
        (int16_t)x11_y,
        view->xsurface->width,
        view->xsurface->height
    );
    update_dock_occlusion(server);
    mark_backdrop_dirty(server);
}

static void process_xwayland_resize(struct AgildoServer *server) {
    struct AgildoXwaylandView *view = server->grabbed_xwayland;
    if (view == NULL || !view->mapped || view->xsurface == NULL || view->scene_tree == NULL ||
        (!server->compositor_grab && server->seat->pointer_state.button_count == 0)) {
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
    struct AgildoOutput *out = get_xwayland_output(view);
    bool has_work = !view->fullscreen && out != NULL && get_output_work_area(out, &work, &full);
    int work_right = work.x + work.width;
    int work_bottom = work.y + work.height;
    int full_right = full.x + full.width;
    int full_bottom = full.y + full.height;

    if (server->resize_edges & WLR_EDGE_TOP) {
        new_top = (int)border_y;
        if (has_work && new_top < work.y) new_top = work.y;
        if (new_top >= new_bottom - min_size) new_top = new_bottom - min_size;
    } else if (server->resize_edges & WLR_EDGE_BOTTOM) {
        new_bottom = (int)border_y;
        if (has_work && work_bottom < full_bottom && new_bottom > work_bottom) {
            new_bottom = work_bottom;
        }
        if (new_bottom <= new_top + min_size) new_bottom = new_top + min_size;
    }
    if (server->resize_edges & WLR_EDGE_LEFT) {
        new_left = (int)border_x;
        if (has_work && work.x > full.x && new_left < work.x) new_left = work.x;
        if (new_left >= new_right - min_size) new_left = new_right - min_size;
    } else if (server->resize_edges & WLR_EDGE_RIGHT) {
        new_right = (int)border_x;
        if (has_work && work_right < full_right && new_right > work_right) {
            new_right = work_right;
        }
        if (new_right <= new_left + min_size) new_right = new_left + min_size;
    }

    int new_width = new_right - new_left;
    int new_height = new_bottom - new_top;
    server->grab_moved = true;
    wlr_scene_node_set_position(&view->scene_tree->node, new_left, new_top);
    int x11_x = new_left;
    int x11_y = new_top;
    int x11_w = new_width;
    int x11_h = new_height;
    xw_layout_to_x11_pos(view, new_left, new_top, &x11_x, &x11_y);
    xw_layout_to_x11_size(view, new_width, new_height, &x11_w, &x11_h);
    wlr_xwayland_surface_configure(
        view->xsurface,
        (int16_t)x11_x,
        (int16_t)x11_y,
        (uint16_t)x11_w,
        (uint16_t)x11_h
    );
    update_dock_occlusion(server);
    mark_backdrop_dirty(server);
}

static void process_cursor_move(struct AgildoServer *server) {
    if (server->grabbed_xwayland != NULL) {
        process_xwayland_move(server);
        return;
    }
    struct AgildoToplevel *toplevel = server->grabbed_toplevel;
    if (toplevel == NULL ||
        (!server->compositor_grab && server->seat->pointer_state.button_count == 0)) {
        reset_cursor_mode(server);
        return;
    }

    if (server->grab_maximized_pending) {
        double dx = server->cursor->x - server->grab_start_x;
        double dy = server->cursor->y - server->grab_start_y;
        if (dx * dx + dy * dy < 64.0) {
            return;
        }
        server->grab_maximized_pending = false;
        if (toplevel->maximized) {
            if (server->topbar_reveal.pushed_toplevel == toplevel) {
                reset_topbar_reveal(server, "drag_unmaximize");
            }
            struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
            int cur_w = geo.width > 0 ? geo.width : 800;
            struct wlr_box work = {0};
            get_toplevel_work_area(toplevel, &work, NULL);

            int rw = 0;
            int rh = 0;
            if (toplevel->has_saved_geometry &&
                toplevel->saved_geometry.width >= 100 &&
                toplevel->saved_geometry.height >= 100) {
                rw = toplevel->saved_geometry.width;
                rh = toplevel->saved_geometry.height;
            } else {
                const struct AgildoSavedWindowPos *persisted = find_saved_position(
                    server, toplevel->xdg_toplevel->app_id
                );
                if (persisted != NULL && persisted->width >= 100 && persisted->height >= 100) {
                    rw = persisted->width;
                    rh = persisted->height;
                } else if (work.width > 0 && work.height > 0) {
                    rw = (work.width * 3) / 4;
                    rh = (work.height * 3) / 4;
                } else {
                    rw = 960;
                    rh = 640;
                }
            }
            double ratio = agildo_clamp01(
                (server->cursor->x - (double)toplevel->scene_tree->node.x) / (double)cur_w
            );

            toplevel->maximized = false;
            wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, false);
            wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, rw, rh);
            if (toplevel->foreign_handle != NULL) {
                wlr_foreign_toplevel_handle_v1_set_maximized(toplevel->foreign_handle, false);
            }
            server->grab_x = ratio * (double)rw;
            server->grab_y = 18.0;
            update_dock_occlusion(server);
            broadcast_focused_toplevel(server);
            sync_topbar_reveal_state(server);
        }
    } else if (server->grab_move_pending) {
        double dx = server->cursor->x - server->grab_start_x;
        double dy = server->cursor->y - server->grab_start_y;
        if (dx * dx + dy * dy < 16.0) {
            return;
        }
        server->grab_move_pending = false;
    }

    int nx = (int)(server->cursor->x - server->grab_x);
    int ny = (int)(server->cursor->y - server->grab_y);
    clamp_toplevel_position(toplevel, &nx, &ny, true);

    server->grab_moved = true;
    wlr_scene_node_set_position(&toplevel->scene_tree->node, nx, ny);
    update_dock_occlusion(server);
    mark_backdrop_dirty(server);
}

static void process_cursor_resize(struct AgildoServer *server) {
    if (server->grabbed_xwayland != NULL) {
        process_xwayland_resize(server);
        return;
    }
    struct AgildoToplevel *toplevel = server->grabbed_toplevel;
    if (toplevel == NULL ||
        (!server->compositor_grab && server->seat->pointer_state.button_count == 0)) {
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
    bool clamped = false;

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
            clamped = true;
        }
        if (new_top >= new_bottom - min_size) {
            new_top = new_bottom - min_size;
        }
    } else if (server->resize_edges & WLR_EDGE_BOTTOM) {
        new_bottom = (int)border_y;
        if (has_work && work_bottom < full_bottom && new_bottom > work_bottom) {
            new_bottom = work_bottom;
            clamped = true;
        }
        if (new_bottom <= new_top + min_size) {
            new_bottom = new_top + min_size;
        }
    }

    if (server->resize_edges & WLR_EDGE_LEFT) {
        new_left = (int)border_x;
        if (has_work && work.x > full.x && new_left < work.x) {
            new_left = work.x;
            clamped = true;
        }
        if (new_left >= new_right - min_size) {
            new_left = new_right - min_size;
        }
    } else if (server->resize_edges & WLR_EDGE_RIGHT) {
        new_right = (int)border_x;
        if (has_work && work_right < full_right && new_right > work_right) {
            new_right = work_right;
            clamped = true;
        }
        if (new_right <= new_left + min_size) {
            new_right = new_left + min_size;
        }
    }

    wlr_scene_node_set_position(&toplevel->scene_tree->node, new_left, new_top);

    int new_width = new_right - new_left;
    int new_height = new_bottom - new_top;
    if (clamped) {
        struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
        struct wlr_surface *surf = toplevel->xdg_toplevel->base->surface;
        const char *app_id = (toplevel->xdg_toplevel->app_id != NULL)
            ? toplevel->xdg_toplevel->app_id
            : "";
        int sw = surf != NULL ? surf->current.width : 0;
        int sh = surf != NULL ? surf->current.height : 0;
        int dock_top = get_effective_dock_top(server, work_bottom);
        wlr_log(
            WLR_DEBUG,
            "[agildo:collision] id=%u mode=resize app_id='%s' node=(%d,%d) geo=(%d,%d %dx%d) surf=(%dx%d) dock_top=%d work=(%d,%d %dx%d) size=(%dx%d)",
            toplevel->id,
            app_id,
            new_left,
            new_top,
            geo.x,
            geo.y,
            geo.width,
            geo.height,
            sw,
            sh,
            dock_top,
            work.x,
            work.y,
            work.width,
            work.height,
            new_width,
            new_height
        );
    }

    server->grab_moved = true;
    wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, new_width, new_height);
    update_dock_occlusion(server);
    mark_backdrop_dirty(server);
}

static bool is_window_resize_cursor_shape(enum wp_cursor_shape_device_v1_shape shape) {
    switch (shape) {
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_E_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_N_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NE_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NW_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_S_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SE_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SW_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_W_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE:
        return true;
    default:
        return false;
    }
}

static bool cursor_in_dock_reveal_trigger(struct AgildoServer *server) {
    if (server == NULL || server->destroying ||
        server->dock_reveal.state == AGILDO_TOPBAR_IDLE ||
        server->dock_reveal.output == NULL) {
        return false;
    }
    struct AgildoDockReveal *dr = &server->dock_reveal;
    struct wlr_box out_box = {0};
    if (!get_output_full_box(dr->output, &out_box)) {
        return false;
    }
    bool cursor_in_output = server->cursor->x >= (double)out_box.x &&
        server->cursor->x < (double)(out_box.x + out_box.width) &&
        server->cursor->y >= (double)out_box.y &&
        server->cursor->y < (double)(out_box.y + out_box.height);
    if (!cursor_in_output) {
        return false;
    }
    double cx = server->cursor->x - (double)out_box.x;
    double cy = server->cursor->y - (double)out_box.y;
    switch (dr->edge) {
    case AGILDO_SHELL_V1_EDGE_TOP:
        if (cy <= 4.0) {
            return true;
        }
        if (dr->state == AGILDO_TOPBAR_REVEALING &&
            server->cursor->y <= (double)dr->reveal_band_limit) {
            return true;
        }
        return false;
    case AGILDO_SHELL_V1_EDGE_LEFT:
        if (cx <= 4.0) {
            return true;
        }
        if (dr->state == AGILDO_TOPBAR_REVEALING &&
            server->cursor->x <= (double)dr->reveal_band_limit) {
            return true;
        }
        return false;
    case AGILDO_SHELL_V1_EDGE_RIGHT:
        if (cx >= (double)out_box.width - 4.0) {
            return true;
        }
        if (dr->state == AGILDO_TOPBAR_REVEALING &&
            server->cursor->x >= (double)dr->reveal_band_limit) {
            return true;
        }
        return false;
    case AGILDO_SHELL_V1_EDGE_BOTTOM:
    default:
        if (cy >= (double)out_box.height - 4.0) {
            return true;
        }
        if (dr->state == AGILDO_TOPBAR_REVEALING &&
            server->cursor->y >= (double)dr->reveal_band_limit) {
            return true;
        }
        return false;
    }
}

bool surface_belongs_to_dock_reveal(
    struct AgildoServer *server,
    struct wlr_surface *surface
) {
    if (server == NULL || surface == NULL ||
        server->dock_reveal.dock == NULL ||
        server->dock_reveal.dock->layer_surface == NULL ||
        server->dock_reveal.dock->layer_surface->surface == NULL) {
        return false;
    }
    return wlr_surface_get_root_surface(surface) ==
        server->dock_reveal.dock->layer_surface->surface;
}

static bool get_surface_layout_origin(
    struct AgildoServer *server,
    struct wlr_surface *surface,
    double *out_x,
    double *out_y
) {
    if (server == NULL || surface == NULL || out_x == NULL || out_y == NULL) {
        return false;
    }
    struct wlr_surface *root = wlr_surface_get_root_surface(surface);
    struct wlr_xdg_surface *xdg_surface = wlr_xdg_surface_try_from_wlr_surface(root);
    if (xdg_surface != NULL && xdg_surface->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL) {
        struct AgildoToplevel *toplevel = toplevel_from_xdg_surface(xdg_surface);
        if (toplevel != NULL && toplevel->xdg_tree != NULL) {
            int lx = 0;
            int ly = 0;
            if (wlr_scene_node_coords(&toplevel->xdg_tree->node, &lx, &ly)) {
                *out_x = (double)lx;
                *out_y = (double)ly;
                return true;
            }
        }
    }
    struct wlr_layer_surface_v1 *layer_surface = wlr_layer_surface_v1_try_from_wlr_surface(root);
    if (layer_surface != NULL && layer_surface->data != NULL) {
        struct AgildoLayerSurface *layer = layer_surface->data;
        if (layer->scene_layer != NULL && layer->scene_layer->tree != NULL) {
            int lx = 0;
            int ly = 0;
            if (wlr_scene_node_coords(&layer->scene_layer->tree->node, &lx, &ly)) {
                *out_x = (double)lx;
                *out_y = (double)ly;
                return true;
            }
        }
    }
    struct wlr_xwayland_surface *xsurface = wlr_xwayland_surface_try_from_wlr_surface(root);
    if (xsurface != NULL && xsurface->data != NULL) {
        struct AgildoXwaylandView *view = xsurface->data;
        if (view->scene_tree != NULL) {
            int lx = 0;
            int ly = 0;
            if (wlr_scene_node_coords(&view->scene_tree->node, &lx, &ly)) {
                *out_x = (double)lx;
                *out_y = (double)ly;
                return true;
            }
        }
    }
    return false;
}

static void handle_active_constraint_destroy(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, active_constraint_destroy);
    (void)data;
    wl_list_remove(&server->active_constraint_destroy.link);
    server->active_constraint = NULL;
}

double get_surface_visual_scale(struct wlr_surface *surface) {
    if (surface == NULL) {
        return 1.0;
    }
    struct wlr_surface *root = wlr_surface_get_root_surface(surface);
    struct wlr_xwayland_surface *xs = wlr_xwayland_surface_try_from_wlr_surface(root);
    if (xs != NULL && xs->data != NULL) {
        struct AgildoXwaylandView *view = (struct AgildoXwaylandView *)xs->data;
        if (view->visual_scale > 0.0f) {
            return (double)view->visual_scale;
        }
    }
    return 1.0;
}

void deactivate_pointer_constraint(struct AgildoServer *server) {
    if (server == NULL || server->active_constraint == NULL) {
        return;
    }
    struct wlr_pointer_constraint_v1 *prev = server->active_constraint;
    wl_list_remove(&server->active_constraint_destroy.link);
    server->active_constraint = NULL;

    if (!server->destroying &&
        prev->type == WLR_POINTER_CONSTRAINT_V1_LOCKED &&
        prev->current.cursor_hint.enabled &&
        prev->surface != NULL) {
        double ox = 0.0;
        double oy = 0.0;
        if (get_surface_layout_origin(server, prev->surface, &ox, &oy)) {
            double vs = get_surface_visual_scale(prev->surface);
            wlr_cursor_warp_closest(
                server->cursor,
                NULL,
                ox + prev->current.cursor_hint.x * vs,
                oy + prev->current.cursor_hint.y * vs
            );
        }
    }
    wlr_pointer_constraint_v1_send_deactivated(prev);
}

static void update_pointer_constraint_for_surface(
    struct AgildoServer *server,
    struct wlr_surface *surface
) {
    if (server == NULL || server->destroying || server->pointer_constraints == NULL) {
        return;
    }
    if (server->cursor_mode != AGILDO_CURSOR_PASSTHROUGH) {
        deactivate_pointer_constraint(server);
        return;
    }

    struct wlr_pointer_constraint_v1 *next = (surface != NULL)
        ? wlr_pointer_constraints_v1_constraint_for_surface(
            server->pointer_constraints, surface, server->seat
        )
        : NULL;

    if (next == server->active_constraint) {
        return;
    }

    deactivate_pointer_constraint(server);
    if (next != NULL) {
        server->active_constraint = next;
        server->active_constraint_destroy.notify = handle_active_constraint_destroy;
        wl_signal_add(&next->events.destroy, &server->active_constraint_destroy);
        wlr_pointer_constraint_v1_send_activated(next);
        wlr_log(
            WLR_DEBUG,
            "[agildo:pointer_constraint] activated type=%s",
            next->type == WLR_POINTER_CONSTRAINT_V1_LOCKED ? "locked" : "confined"
        );
    }
}

void handle_new_pointer_constraint(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, new_pointer_constraint);
    struct wlr_pointer_constraint_v1 *constraint = data;
    if (constraint != NULL && server->seat != NULL &&
        server->seat->pointer_state.focused_surface == constraint->surface) {
        update_pointer_constraint_for_surface(server, constraint->surface);
    }
}

void process_cursor_motion(struct AgildoServer *server, uint32_t time) {
    if (server->cursor_mode == AGILDO_CURSOR_MOVE) {
        process_cursor_move(server);
        return;
    }
    if (server->cursor_mode == AGILDO_CURSOR_RESIZE) {
        process_cursor_resize(server);
        return;
    }

    sync_topbar_reveal_state(server);

    double sx = 0.0;
    double sy = 0.0;
    struct wlr_seat *seat = server->seat;
    struct wlr_surface *prev_surface = seat->pointer_state.focused_surface;
    struct wlr_surface *surface = NULL;
    struct AgildoToplevel *toplevel = NULL;
    struct AgildoLayerSurface *layer = NULL;
    desktop_node_at(
        server, server->cursor->x, server->cursor->y, &surface, &sx, &sy, &toplevel, &layer
    );

    if (cursor_in_dock_reveal_trigger(server) &&
        (layer == NULL || layer != server->dock_reveal.dock)) {
        update_pointer_constraint_for_surface(server, NULL);
        wlr_seat_pointer_clear_focus(seat);
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
        return;
    }

    if (surface == NULL) {
        update_pointer_constraint_for_surface(server, NULL);
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
        wlr_seat_pointer_clear_focus(seat);
        return;
    }

    if (surface != prev_surface) {
        struct wl_client *prev_client = (prev_surface != NULL && prev_surface->resource != NULL)
            ? wl_resource_get_client(prev_surface->resource)
            : NULL;
        struct wl_client *next_client = (surface->resource != NULL)
            ? wl_resource_get_client(surface->resource)
            : NULL;
        if (prev_client != next_client || layer != NULL) {
            wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
        }
    }

    wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
    wlr_seat_pointer_notify_motion(seat, time, sx, sy);
    update_pointer_constraint_for_surface(server, surface);
}

void server_cursor_motion(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, cursor_motion);
    struct wlr_pointer_motion_event *event = data;

    if (server->relative_pointer_mgr != NULL) {
        wlr_relative_pointer_manager_v1_send_relative_motion(
            server->relative_pointer_mgr,
            server->seat,
            (uint64_t)event->time_msec * 1000ULL,
            event->delta_x,
            event->delta_y,
            event->unaccel_dx,
            event->unaccel_dy
        );
    }

    double dx = event->delta_x;
    double dy = event->delta_y;
    if (server->active_constraint != NULL && server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH) {
        if (server->active_constraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED) {
            return;
        }
        if (server->active_constraint->type == WLR_POINTER_CONSTRAINT_V1_CONFINED &&
            server->active_constraint->surface != NULL) {
            double ox = 0.0;
            double oy = 0.0;
            if (get_surface_layout_origin(server, server->active_constraint->surface, &ox, &oy)) {
                double vs = get_surface_visual_scale(server->active_constraint->surface);
                double sx = (server->cursor->x - ox) / vs;
                double sy = (server->cursor->y - oy) / vs;
                double dx_s = dx / vs;
                double dy_s = dy / vs;
                double cx = sx + dx_s;
                double cy = sy + dy_s;
                if (wlr_region_confine(
                        &server->active_constraint->region,
                        sx,
                        sy,
                        sx + dx_s,
                        sy + dy_s,
                        &cx,
                        &cy
                    )) {
                    dx = (cx - sx) * vs;
                    dy = (cy - sy) * vs;
                }
            }
        }
    }

    wlr_cursor_move(server->cursor, &event->pointer->base, dx, dy);
    process_cursor_motion(server, event->time_msec);
}

void server_cursor_motion_absolute(struct wl_listener *listener, void *data) {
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
    struct wlr_box vis = {0};
    if (!get_toplevel_visible_box(toplevel, &vis)) {
        return 0;
    }
    double mid_x = vis.x + vis.width * 0.5;
    double mid_y = vis.y + vis.height * 0.5;

    uint32_t edges = 0;
    edges |= (cursor_x < mid_x) ? WLR_EDGE_LEFT : WLR_EDGE_RIGHT;
    edges |= (cursor_y < mid_y) ? WLR_EDGE_TOP : WLR_EDGE_BOTTOM;
    return edges;
}

void server_cursor_button(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, cursor_button);
    struct wlr_pointer_button_event *event = data;

    if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
        if (server->cursor_mode != AGILDO_CURSOR_PASSTHROUGH) {
            bool was_compositor_grab = server->compositor_grab;
            if ((server->cursor_mode == AGILDO_CURSOR_MOVE ||
                 server->cursor_mode == AGILDO_CURSOR_RESIZE) &&
                server->grabbed_toplevel != NULL &&
                server->grab_moved) {
                save_toplevel_geometry(server->grabbed_toplevel);
            }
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

    if (server->cursor_mode != AGILDO_CURSOR_PASSTHROUGH) {
        reset_cursor_mode(server);
    }

    double sx = 0.0;
    double sy = 0.0;
    struct wlr_surface *surface = NULL;
    struct AgildoToplevel *toplevel = NULL;
    struct AgildoXwaylandView *xwayland_view = NULL;
    struct AgildoLayerSurface *layer = NULL;
    desktop_node_at_ex(
        server,
        server->cursor->x,
        server->cursor->y,
        &surface,
        &sx,
        &sy,
        &toplevel,
        &xwayland_view,
        &layer
    );

    if (surface == NULL && !wl_list_empty(&server->open_anims)) {
        struct AgildoOpenAnim *oanim = NULL;
        struct AgildoOpenAnim *otmp = NULL;
        wl_list_for_each_safe(oanim, otmp, &server->open_anims, link) {
            if (oanim->toplevel != NULL &&
                server->cursor->x >= (double)oanim->target_box.x &&
                server->cursor->x < (double)(oanim->target_box.x + oanim->target_box.width) &&
                server->cursor->y >= (double)oanim->target_box.y &&
                server->cursor->y < (double)(oanim->target_box.y + oanim->target_box.height)) {
                cancel_toplevel_open_animation(oanim->toplevel, true);
                desktop_node_at_ex(
                    server,
                    server->cursor->x,
                    server->cursor->y,
                    &surface,
                    &sx,
                    &sy,
                    &toplevel,
                    &xwayland_view,
                    &layer
                );
                break;
            }
        }
    }

    if (layer == NULL && !wl_list_empty(&server->switch_anims)) {
        struct AgildoSwitchAnim *sanim = NULL;
        struct AgildoSwitchAnim *stmp = NULL;
        wl_list_for_each_safe(sanim, stmp, &server->switch_anims, link) {
            if (server->cursor->x >= (double)sanim->target_box.x &&
                server->cursor->x < (double)(sanim->target_box.x + sanim->target_box.width) &&
                server->cursor->y >= (double)sanim->target_box.y &&
                server->cursor->y < (double)(sanim->target_box.y + sanim->target_box.height)) {
                cancel_all_switch_anims(server, true);
                desktop_node_at_ex(
                    server,
                    server->cursor->x,
                    server->cursor->y,
                    &surface,
                    &sx,
                    &sy,
                    &toplevel,
                    &xwayland_view,
                    &layer
                );
                break;
            }
        }
    }

    dismiss_xdg_popups_outside(server, surface);

    bool click_in_xdg_popup = (surface != NULL &&
        wlr_xdg_popup_try_from_wlr_surface(wlr_surface_get_root_surface(surface)) != NULL);

    if (layer != NULL) {
        if (layer->layer_surface->current.keyboard_interactive ==
                ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND ||
            layer->layer_surface->current.keyboard_interactive ==
                ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
            focus_layer_surface(layer);
        }
    } else if (toplevel != NULL) {
        if (!click_in_xdg_popup) {
            broadcast_dismiss_popups(server, 2);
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
        }
    } else if (xwayland_view != NULL) {
        if (xwayland_view->override_redirect) {
            if (xwayland_view->xsurface != NULL &&
                xwayland_view->xsurface->surface != NULL &&
                wlr_xwayland_surface_override_redirect_wants_focus(xwayland_view->xsurface)) {
                keyboard_send_enter_surface(server, xwayland_view->xsurface->surface);
            }
        } else {
            broadcast_dismiss_popups(server, 2);
            if (find_exclusive_layer(server) == NULL) {
                focus_xwayland_view(xwayland_view);
            }

            struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
            uint32_t mods = keyboard != NULL ? wlr_keyboard_get_modifiers(keyboard) : 0;

            if ((mods & WLR_MODIFIER_ALT) != 0) {
                if (event->button == BTN_LEFT) {
                    begin_interactive_xwayland(
                        xwayland_view, AGILDO_CURSOR_MOVE, 0, true
                    );
                    return;
                }
                if (event->button == BTN_RIGHT) {
                    uint32_t edges = compute_xwayland_resize_edges(
                        xwayland_view, server->cursor->x, server->cursor->y
                    );
                    begin_interactive_xwayland(
                        xwayland_view, AGILDO_CURSOR_RESIZE, edges, true
                    );
                    return;
                }
            }
        }
    } else if (find_exclusive_layer(server) == NULL) {
        unfocus_desktop(server);
    }

    if (surface != NULL && server->seat->pointer_state.focused_surface != surface) {
        wlr_seat_pointer_notify_enter(server->seat, surface, sx, sy);
    }

    wlr_seat_pointer_notify_button(
        server->seat, event->time_msec, event->button, event->state
    );
}

void server_cursor_axis(struct wl_listener *listener, void *data) {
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

void server_cursor_frame(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, cursor_frame);
    wlr_seat_pointer_notify_frame(server->seat);
}

bool is_xwayland_seat_client(
    struct AgildoServer *server,
    struct wlr_seat_client *seat_client
) {
    return server != NULL &&
        server->xwayland != NULL &&
        server->xwayland->server != NULL &&
        server->xwayland->server->client != NULL &&
        seat_client != NULL &&
        seat_client->client == server->xwayland->server->client;
}

void detach_xwayland_cursor_surface(struct AgildoServer *server) {
    if (server == NULL || server->xw_cursor_surface == NULL) {
        return;
    }
    wl_list_remove(&server->xw_cursor_commit.link);
    wl_list_remove(&server->xw_cursor_destroy.link);
    server->xw_cursor_surface = NULL;
}

void apply_xwayland_cursor_surface(struct AgildoServer *server) {
    if (server == NULL || server->destroying || server->cursor == NULL) {
        return;
    }
    struct wlr_surface *surf = server->xw_cursor_surface;
    if (surf == NULL || surf->buffer == NULL) {
        wlr_cursor_unset_image(server->cursor);
        return;
    }

    float out_scale = 1.0f;
    struct wlr_output *out = NULL;
    if (server->output_layout != NULL) {
        out = wlr_output_layout_output_at(
            server->output_layout, server->cursor->x, server->cursor->y
        );
    }
    if (out == NULL) {
        struct AgildoOutput *primary = get_primary_output(server);
        if (primary != NULL) {
            out = primary->wlr_output;
        }
    }
    if (out != NULL && out->scale > 0.0f) {
        out_scale = out->scale;
    }

    int bw = surf->buffer->base.width;
    int bh = surf->buffer->base.height;
    int max_dim = bw > bh ? bw : bh;
    float base_scale = surf->current.scale > 0 ? (float)surf->current.scale : 1.0f;
    float target_canvas = (float)clamp_cursor_size_u32(server->cursor_size) * 1.3333f;

    float eff_scale = base_scale;
    int32_t hx = server->xw_cursor_hotspot_x;
    int32_t hy = server->xw_cursor_hotspot_y;

    if (surf->current.scale <= 1 && out_scale > 1.25f &&
        (float)max_dim > target_canvas * 1.35f) {
        eff_scale = (float)max_dim / target_canvas;
        float max_scale = out_scale * 1.5f;
        if (max_scale < 3.0f) {
            max_scale = 3.0f;
        }
        if (eff_scale < 1.25f) {
            eff_scale = 1.25f;
        } else if (eff_scale > max_scale) {
            eff_scale = max_scale;
        }
        hx = (int32_t)lroundf((float)server->xw_cursor_hotspot_x / eff_scale);
        hy = (int32_t)lroundf((float)server->xw_cursor_hotspot_y / eff_scale);
    }

    wlr_cursor_set_buffer(server->cursor, &surf->buffer->base, hx, hy, eff_scale);
}

static void handle_xw_cursor_commit(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, xw_cursor_commit);
    (void)data;
    if (server->destroying || server->xw_cursor_surface == NULL || server->seat == NULL) {
        return;
    }
    if (!is_xwayland_seat_client(server, server->seat->pointer_state.focused_client) ||
        server->cursor_mode != AGILDO_CURSOR_PASSTHROUGH ||
        (cursor_in_dock_reveal_trigger(server) &&
         !surface_belongs_to_dock_reveal(
             server, server->seat->pointer_state.focused_surface))) {
        detach_xwayland_cursor_surface(server);
        return;
    }
    apply_xwayland_cursor_surface(server);
}

static void handle_xw_cursor_destroy(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, xw_cursor_destroy);
    (void)data;
    detach_xwayland_cursor_surface(server);
}

void seat_request_cursor(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, request_cursor);
    struct wlr_seat_pointer_request_set_cursor_event *event = data;
    struct wlr_seat_client *focused_client = server->seat->pointer_state.focused_client;

    if (focused_client == event->seat_client) {
        detach_xwayland_cursor_surface(server);
        if (server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH &&
            cursor_in_dock_reveal_trigger(server) &&
            !surface_belongs_to_dock_reveal(
                server, server->seat->pointer_state.focused_surface)) {
            wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
            return;
        }
        if (is_xwayland_seat_client(server, event->seat_client)) {
            if (event->surface == NULL) {
                wlr_cursor_unset_image(server->cursor);
                return;
            }
            server->xw_cursor_surface = event->surface;
            server->xw_cursor_hotspot_x = event->hotspot_x;
            server->xw_cursor_hotspot_y = event->hotspot_y;
            server->xw_cursor_commit.notify = handle_xw_cursor_commit;
            wl_signal_add(&event->surface->events.commit, &server->xw_cursor_commit);
            server->xw_cursor_destroy.notify = handle_xw_cursor_destroy;
            wl_signal_add(&event->surface->events.destroy, &server->xw_cursor_destroy);
            apply_xwayland_cursor_surface(server);
            return;
        }
        wlr_cursor_set_surface(
            server->cursor, event->surface, event->hotspot_x, event->hotspot_y
        );
    }
}

void seat_request_set_selection(struct wl_listener *listener, void *data) {
    struct AgildoServer *server =
        wl_container_of(listener, server, request_set_selection);
    struct wlr_seat_request_set_selection_event *event = data;
    wlr_seat_set_selection(server->seat, event->source, event->serial);
}

void seat_request_set_primary_selection(struct wl_listener *listener, void *data) {
    struct AgildoServer *server =
        wl_container_of(listener, server, request_set_primary_selection);
    struct wlr_seat_request_set_primary_selection_event *event = data;
    wlr_seat_set_primary_selection(server->seat, event->source, event->serial);
}

static void spawn_terminal(void) {
    pid_t pid = fork();
    if (pid == 0) {
        pid_t gc = fork();
        if (gc == 0) {
            setsid();
            unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
            unsetenv("KDE_FULL_SESSION");
            unsetenv("KDE_SESSION_VERSION");
            unsetenv("SWAYSOCK");
            unsetenv("DESKTOP_SESSION");
            setenv("XDG_SESSION_TYPE", "wayland", 1);
            setenv("XDG_CURRENT_DESKTOP", "agildo", 1);
            setenv("QT_QPA_PLATFORM", "wayland", 1);
            if (getenv("QT_QPA_PLATFORMTHEME") == NULL) {
                setenv("QT_QPA_PLATFORMTHEME", "kde", 1);
            }
            execl(
                "/bin/sh",
                "/bin/sh",
                "-c",
                "command -v foot >/dev/null 2>&1 && exec foot || exec konsole",
                (char *)NULL
            );
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, NULL, 0);
    }
}

bool handle_keybinding(struct AgildoServer *server, uint32_t mods, xkb_keysym_t sym) {
    if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
        if (server->session != NULL) {
            unsigned vt = (unsigned)(sym - XKB_KEY_XF86Switch_VT_1 + 1);
            wlr_log(WLR_INFO, "[agildo:vt] Trocando para VT %u", vt);
            wlr_session_change_vt(server->session, vt);
            return true;
        }
        return false;
    }

    bool alt = (mods & WLR_MODIFIER_ALT) != 0;
    bool shift = (mods & WLR_MODIFIER_SHIFT) != 0;

    if (alt && !shift && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter)) {
        wlr_log(WLR_INFO, "[agildo:terminal] Abrindo terminal via Alt+Enter");
        spawn_terminal();
        return true;
    }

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
        } else if (server->focused_xwayland != NULL &&
                   server->focused_xwayland->xsurface != NULL) {
            wlr_log(
                WLR_DEBUG,
                "[agildo:close] Solicitando fechamento XWayland id=%u",
                server->focused_xwayland->id
            );
            wlr_xwayland_surface_close(server->focused_xwayland->xsurface);
        }
        return true;
    }

    if (alt && !shift && (sym == XKB_KEY_m || sym == XKB_KEY_M)) {
        if (server->focused_toplevel != NULL) {
            set_toplevel_maximized(
                server->focused_toplevel, !server->focused_toplevel->maximized
            );
        } else if (server->focused_xwayland != NULL) {
            set_xwayland_maximized(
                server->focused_xwayland, !server->focused_xwayland->maximized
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

static void handle_active_kb_inhibitor_destroy(struct wl_listener *listener, void *data) {
    struct AgildoServer *server =
        wl_container_of(listener, server, active_kb_inhibitor_destroy);
    (void)data;
    wl_list_remove(&server->active_kb_inhibitor_destroy.link);
    server->active_kb_inhibitor = NULL;
}

void deactivate_kb_shortcuts_inhibitor(struct AgildoServer *server) {
    if (server == NULL || server->active_kb_inhibitor == NULL) {
        return;
    }
    struct wlr_keyboard_shortcuts_inhibitor_v1 *prev = server->active_kb_inhibitor;
    wl_list_remove(&server->active_kb_inhibitor_destroy.link);
    server->active_kb_inhibitor = NULL;
    if (!server->destroying) {
        wlr_keyboard_shortcuts_inhibitor_v1_deactivate(prev);
    }
}

void sync_keyboard_shortcuts_inhibitor(
    struct AgildoServer *server,
    struct wlr_surface *surface
) {
    if (server == NULL || server->destroying || server->kb_shortcuts_inhibit_mgr == NULL) {
        return;
    }
    struct wlr_keyboard_shortcuts_inhibitor_v1 *match = NULL;
    if (surface != NULL) {
        struct wlr_keyboard_shortcuts_inhibitor_v1 *inh = NULL;
        wl_list_for_each(inh, &server->kb_shortcuts_inhibit_mgr->inhibitors, link) {
            if (inh->surface == surface && inh->seat == server->seat) {
                match = inh;
                break;
            }
        }
    }
    if (match == server->active_kb_inhibitor) {
        return;
    }
    deactivate_kb_shortcuts_inhibitor(server);
    if (match != NULL) {
        server->active_kb_inhibitor = match;
        server->active_kb_inhibitor_destroy.notify = handle_active_kb_inhibitor_destroy;
        wl_signal_add(&match->events.destroy, &server->active_kb_inhibitor_destroy);
        wlr_keyboard_shortcuts_inhibitor_v1_activate(match);
        wlr_log(WLR_DEBUG, "[agildo:kb_inhibit] shortcuts inhibitor activated");
    }
}

void handle_new_kb_shortcuts_inhibitor(struct wl_listener *listener, void *data) {
    struct AgildoServer *server =
        wl_container_of(listener, server, new_kb_shortcuts_inhibitor);
    struct wlr_keyboard_shortcuts_inhibitor_v1 *inh = data;
    if (inh != NULL && server->seat != NULL &&
        server->seat->keyboard_state.focused_surface == inh->surface) {
        sync_keyboard_shortcuts_inhibitor(server, inh->surface);
    }
}

static void keyboard_handle_key(struct wl_listener *listener, void *data) {
    struct AgildoKeyboard *keyboard = wl_container_of(listener, keyboard, key);
    struct AgildoServer *server = keyboard->server;
    struct wlr_keyboard_key_event *event = data;
    struct wlr_seat *seat = server->seat;

    uint32_t keycode = event->keycode + 8;
    const xkb_keysym_t *syms = NULL;
    int nsyms = xkb_state_key_get_syms(keyboard->wlr_keyboard->xkb_state, keycode, &syms);

    bool shortcuts_inhibited = (server->active_kb_inhibitor != NULL &&
        server->active_kb_inhibitor->active);
    bool handled = false;
    uint32_t modifiers = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard);
    if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        for (int i = 0; i < nsyms; ++i) {
            if (shortcuts_inhibited &&
                !(syms[i] >= XKB_KEY_XF86Switch_VT_1 && syms[i] <= XKB_KEY_XF86Switch_VT_12)) {
                continue;
            }
            if (handle_keybinding(server, modifiers, syms[i])) {
                handled = true;
                break;
            }
        }
        if (!handled && !shortcuts_inhibited && (modifiers & WLR_MODIFIER_ALT) != 0 &&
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

static void pointer_handle_destroy(struct wl_listener *listener, void *data) {
    (void)data;
    struct AgildoPointer *pointer = wl_container_of(listener, pointer, destroy);
    wl_list_remove(&pointer->destroy.link);
    wl_list_remove(&pointer->link);
    free(pointer);
}

void apply_pointer_config_to_device(
    struct AgildoServer *server,
    struct wlr_input_device *device
) {
    if (server == NULL || device == NULL) {
        return;
    }
    if (!wlr_input_device_is_libinput(device)) {
        return;
    }
    struct libinput_device *ldev = wlr_libinput_get_device_handle(device);
    if (ldev == NULL) {
        return;
    }

    if (libinput_device_config_accel_is_available(ldev)) {
        int32_t sp = server->pointer_speed_percent;
        if (sp < -100) sp = -100;
        if (sp > 100) sp = 100;
        libinput_device_config_accel_set_speed(ldev, (double)sp / 100.0);
        libinput_device_config_accel_set_profile(
            ldev,
            server->pointer_accel_profile == 1u
                ? LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT
                : LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE
        );
    }
    if (libinput_device_config_scroll_has_natural_scroll(ldev)) {
        libinput_device_config_scroll_set_natural_scroll_enabled(
            ldev, server->natural_scroll ? 1 : 0
        );
    }
    if (libinput_device_config_tap_get_finger_count(ldev) > 0) {
        libinput_device_config_tap_set_enabled(
            ldev,
            server->tap_to_click
                ? LIBINPUT_CONFIG_TAP_ENABLED
                : LIBINPUT_CONFIG_TAP_DISABLED
        );
    }
}

static void server_new_pointer(
    struct AgildoServer *server,
    struct wlr_input_device *device
) {
    wlr_cursor_attach_input_device(server->cursor, device);
    struct AgildoPointer *pointer = calloc(1, sizeof(*pointer));
    if (pointer != NULL) {
        pointer->server = server;
        pointer->device = device;
        pointer->destroy.notify = pointer_handle_destroy;
        wl_signal_add(&device->events.destroy, &pointer->destroy);
        wl_list_insert(&server->pointers, &pointer->link);
    }
    apply_pointer_config_to_device(server, device);
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
}

void server_new_input(struct wl_listener *listener, void *data) {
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

void handle_cursor_shape_request(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, request_set_shape);
    struct wlr_cursor_shape_manager_v1_request_set_shape_event *event = data;
    if (server->destroying || event == NULL) {
        return;
    }
    struct wlr_seat_client *focused_client = server->seat->pointer_state.focused_client;
    if (focused_client == event->seat_client &&
        event->device_type == WLR_CURSOR_SHAPE_MANAGER_V1_DEVICE_TYPE_POINTER) {
        detach_xwayland_cursor_surface(server);
        if (server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH) {
            struct wlr_surface *focused_surf = server->seat->pointer_state.focused_surface;
            if (cursor_in_dock_reveal_trigger(server) &&
                !surface_belongs_to_dock_reveal(server, focused_surf)) {
                wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
                return;
            }
            if (focused_surf != NULL && is_window_resize_cursor_shape(event->shape)) {
                struct wlr_surface *root = wlr_surface_get_root_surface(focused_surf);
                struct wlr_xdg_surface *xdg_surface =
                    wlr_xdg_surface_try_from_wlr_surface(root);
                struct AgildoToplevel *tl =
                    (xdg_surface != NULL && xdg_surface->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL)
                    ? toplevel_from_xdg_surface(xdg_surface)
                    : NULL;
                if (tl != NULL && (tl->maximized || tl->fullscreen)) {
                    struct AgildoOutput *out = get_toplevel_output(tl);
                    struct wlr_box full_box = {0};
                    if (out != NULL && get_output_full_box(out, &full_box)) {
                        double cx = server->cursor->x;
                        double cy = server->cursor->y;
                        if (cy >= (double)(full_box.y + full_box.height) - 8.0 ||
                            cy <= (double)full_box.y + 8.0 ||
                            cx <= (double)full_box.x + 8.0 ||
                            cx >= (double)(full_box.x + full_box.width) - 8.0) {
                            wlr_cursor_set_xcursor(
                                server->cursor, server->cursor_mgr, "default"
                            );
                            return;
                        }
                    }
                }
            }
        }
        const char *name = wlr_cursor_shape_v1_name(event->shape);
        if (name != NULL) {
            wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, name);
        }
    }
}
