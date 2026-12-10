#include "wlr_internal.h"

struct AgildoOutput *get_primary_output(struct AgildoServer *server) {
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

bool get_toplevel_visible_box(
    struct AgildoToplevel *toplevel,
    struct wlr_box *out_vis
) {
    if (toplevel == NULL || out_vis == NULL || toplevel->scene_tree == NULL ||
        toplevel->xdg_toplevel == NULL || toplevel->xdg_toplevel->base == NULL) {
        return false;
    }
    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int vis_w = geo.width > 0 ? geo.width : 100;
    int vis_h = geo.height > 0 ? geo.height : 100;
    /* wlroots 0.20 wlr_scene_xdg_surface_create() already translates the
     * internal subsurface tree by (-geo.x, -geo.y), so scene_tree->node.(x,y)
     * is the exact layout origin of the visible xdg_surface geometry. */
    *out_vis = (struct wlr_box){
        .x = toplevel->scene_tree->node.x,
        .y = toplevel->scene_tree->node.y,
        .width = vis_w,
        .height = vis_h,
    };
    return true;
}

int get_effective_dock_top(struct AgildoServer *server, int fallback_bottom) {
    if (server != NULL && server->dock_geom.valid &&
        server->dock_geom.edge == AGILDO_SHELL_V1_EDGE_BOTTOM) {
        return server->dock_geom.layout_box.y;
    }
    return fallback_bottom;
}

struct AgildoOutput *get_toplevel_output(struct AgildoToplevel *toplevel) {
    struct wlr_box vis = {0};
    if (!get_toplevel_visible_box(toplevel, &vis)) {
        return NULL;
    }

    struct AgildoServer *server = toplevel->server;
    double cx = vis.x + vis.width * 0.5;
    double cy = vis.y + vis.height * 0.5;

    struct wlr_output *output = NULL;
    if (server->output_layout != NULL) {
        output = wlr_output_layout_output_at(server->output_layout, cx, cy);
        if (output == NULL) {
            output = wlr_output_layout_get_center_output(server->output_layout);
        }
    }
    if (output != NULL && output->data != NULL) {
        return (struct AgildoOutput *)output->data;
    }
    return get_primary_output(server);
}

bool get_output_full_box(struct AgildoOutput *output, struct wlr_box *out_box) {
    if (output == NULL || output->wlr_output == NULL || output->server == NULL ||
        out_box == NULL) {
        return false;
    }
    if (output->server->output_layout != NULL) {
        wlr_output_layout_get_box(output->server->output_layout, output->wlr_output, out_box);
    } else {
        *out_box = (struct wlr_box){0};
    }
    if (out_box->width <= 0 || out_box->height <= 0) {
        wlr_output_effective_resolution(
            output->wlr_output, &out_box->width, &out_box->height
        );
    }
    return out_box->width > 0 && out_box->height > 0;
}

bool get_output_work_area(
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

    if (out_work != NULL) {
        *out_work = work;
    }
    if (out_full != NULL) {
        *out_full = full;
    }
    return work.width > 0 && work.height > 0;
}

bool get_toplevel_work_area(
    struct AgildoToplevel *toplevel,
    struct wlr_box *out_work,
    struct wlr_box *out_full
) {
    if (toplevel == NULL || toplevel->server == NULL) {
        return false;
    }
    struct AgildoOutput *output = get_toplevel_output(toplevel);
    if (output == NULL) {
        return false;
    }
    return get_output_work_area(output, out_work, out_full);
}

bool clamp_toplevel_position_for_size(
    struct AgildoToplevel *toplevel,
    int vis_w_arg,
    int vis_h_arg,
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
    int vis_w = vis_w_arg > 0 ? vis_w_arg : (geo.width > 0 ? geo.width : 100);
    int vis_h = vis_h_arg > 0 ? vis_h_arg : (geo.height > 0 ? geo.height : 100);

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
        if (vis_h <= work.height) {
            if (y + vis_h > work_bottom) {
                y = work_bottom - vis_h;
            }
        } else if (y > work.y) {
            y = work.y;
        }
    }

    if (work.x > full.x && x < work.x) {
        x = work.x;
    }
    if (work_right < full_right) {
        if (vis_w <= work.width) {
            if (x + vis_w > work_right) {
                x = work_right - vis_w;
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
            const char *app_id = (toplevel->xdg_toplevel != NULL &&
                toplevel->xdg_toplevel->app_id != NULL)
                ? toplevel->xdg_toplevel->app_id
                : "";
            struct wlr_surface *surf = toplevel->xdg_toplevel->base->surface;
            int sw = surf != NULL ? surf->current.width : 0;
            int sh = surf != NULL ? surf->current.height : 0;
            int dock_top = get_effective_dock_top(toplevel->server, work_bottom);
            wlr_log(
                WLR_DEBUG,
                "[agildo:collision] id=%u clamped=(%d,%d)->(%d,%d) app_id='%s' node=(%d,%d) geo=(%d,%d %dx%d) surf=(%dx%d) dock_top=%d work=(%d,%d %dx%d)",
                toplevel->id,
                orig_x,
                orig_y,
                x,
                y,
                app_id,
                x,
                y,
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
                work.height
            );
        }
    }
    return changed;
}

bool clamp_toplevel_position(
    struct AgildoToplevel *toplevel,
    int *in_out_x,
    int *in_out_y,
    bool log_collision
) {
    return clamp_toplevel_position_for_size(
        toplevel, 0, 0, in_out_x, in_out_y, log_collision
    );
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
    if (!get_toplevel_visible_box(t, out)) {
        return false;
    }
    if (t->anim_kind == AGILDO_ANIM_RESTORING) {
        out->x = t->anim_restore_x;
        out->y = t->anim_restore_y;
    }
    return true;
}

void send_dock_occlusion_to_resource(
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

void send_focused_toplevel_to_resource(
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

void compute_dock_occlusion_state(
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
    struct wlr_output *dock_output = has_dock ? server->dock_geom.output : NULL;

    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        struct wlr_box win_box = {0};
        if (!get_toplevel_layout_box(t, &win_box)) {
            continue;
        }
        if (dock_output != NULL) {
            struct AgildoOutput *t_out = get_toplevel_output(t);
            if (t_out != NULL && t_out->wlr_output != dock_output) {
                continue;
            }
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

    struct AgildoXwaylandView *xv = NULL;
    wl_list_for_each(xv, &server->xwayland_views, link) {
        if (!xv->mapped || xv->minimized || xv->override_redirect ||
            xv->scene_tree == NULL || xv->xsurface == NULL) {
            continue;
        }
        if (dock_output != NULL) {
            struct AgildoOutput *x_out = get_xwayland_output(xv);
            if (x_out != NULL && x_out->wlr_output != dock_output) {
                continue;
            }
        }
        int xw = 100;
        int xh = 100;
        get_xwayland_layout_size(xv, &xw, &xh);
        struct wlr_box xwin_box = {
            .x = xv->scene_tree->node.x,
            .y = xv->scene_tree->node.y,
            .width = xw,
            .height = xh,
        };
        if (xv->fullscreen) {
            any_fullscreen = true;
            any_maximized = true;
        } else if (xv->maximized) {
            any_maximized = true;
        }
        if (has_dock && boxes_intersect(&xwin_box, dock)) {
            any_intersects_dock = true;
            if (xv->maximized || xv->fullscreen) {
                any_max_intersects_dock = true;
            }
        }
    }

    bool active_max = false;
    struct AgildoToplevel *focused = server->focused_toplevel;
    struct AgildoXwaylandView *focused_xv = server->focused_xwayland;
    bool focused_on_dock_out = true;
    if (dock_output != NULL && focused != NULL && focused->mapped && !focused->minimized) {
        struct AgildoOutput *f_out = get_toplevel_output(focused);
        if (f_out != NULL && f_out->wlr_output != dock_output) {
            focused_on_dock_out = false;
        }
    } else if (dock_output != NULL && focused_xv != NULL && focused_xv->mapped &&
               !focused_xv->minimized && !focused_xv->override_redirect) {
        struct AgildoOutput *fx_out = get_xwayland_output(focused_xv);
        if (fx_out != NULL && fx_out->wlr_output != dock_output) {
            focused_on_dock_out = false;
        }
    }

    if (focused_on_dock_out && focused != NULL && focused->mapped && !focused->minimized) {
        active_max = focused->maximized || focused->fullscreen;
    } else if (focused_on_dock_out && focused_xv != NULL && focused_xv->mapped &&
               !focused_xv->minimized && !focused_xv->override_redirect) {
        active_max = focused_xv->maximized || focused_xv->fullscreen;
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
            if (focused_on_dock_out && focused != NULL &&
                get_toplevel_layout_box(focused, &focus_box)) {
                occluded = boxes_intersect(&focus_box, dock);
            } else if (focused_on_dock_out && focused_xv != NULL &&
                       focused_xv->mapped && !focused_xv->minimized &&
                       !focused_xv->override_redirect &&
                       focused_xv->scene_tree != NULL && focused_xv->xsurface != NULL) {
                int fxw = 100;
                int fxh = 100;
                get_xwayland_layout_size(focused_xv, &fxw, &fxh);
                struct wlr_box xfocus_box = {
                    .x = focused_xv->scene_tree->node.x,
                    .y = focused_xv->scene_tree->node.y,
                    .width = fxw,
                    .height = fxh,
                };
                occluded = boxes_intersect(&xfocus_box, dock);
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

void update_dock_occlusion(struct AgildoServer *server) {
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

void broadcast_focused_toplevel(struct AgildoServer *server) {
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
    struct AgildoXwaylandView *focused_xv = server->focused_xwayland;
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
    } else if (focused_xv != NULL && focused_xv->mapped && !focused_xv->minimized &&
               !focused_xv->override_redirect && server->focused_layer == NULL &&
               focused_xv->xsurface != NULL) {
        id = focused_xv->id;
        app_id = xwayland_effective_app_id(focused_xv->xsurface);
        title = focused_xv->xsurface->title ? focused_xv->xsurface->title : "";
        maximized = focused_xv->maximized;
        fullscreen = focused_xv->fullscreen;
        if (focused_xv->xsurface->pid > 0) {
            pid = (uint32_t)focused_xv->xsurface->pid;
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

void send_topbar_reveal_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    if (server == NULL || resource == NULL) {
        return;
    }
    if (wl_resource_get_version(resource) >= 6) {
        agildo_shell_v1_send_topbar_reveal_changed(
            resource, server->last_topbar_revealed ? 1u : 0u
        );
    }
}

bool compute_topbar_revealed_over_maximized(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return false;
    }
    const struct AgildoTopbarReveal *tr = &server->topbar_reveal;
    return tr->state == AGILDO_TOPBAR_REVEALING ||
        tr->state == AGILDO_TOPBAR_REVEALED ||
        (tr->state == AGILDO_TOPBAR_RETRACTING && !tr->suppress_window_push);
}

void broadcast_topbar_reveal_state(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    bool revealed = compute_topbar_revealed_over_maximized(server);
    if (server->has_sent_topbar_reveal && server->last_topbar_revealed == revealed) {
        return;
    }
    server->has_sent_topbar_reveal = true;
    server->last_topbar_revealed = revealed;
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        send_topbar_reveal_to_resource(server, client->resource);
    }
}

void broadcast_dismiss_popups(struct AgildoServer *server, uint32_t reason) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        if (wl_resource_get_version(client->resource) >= 3) {
            agildo_shell_v1_send_dismiss_popups(client->resource, reason);
        }
    }
}

static bool surface_is_in_popup_subtree(
    struct wlr_xdg_popup *popup,
    struct wlr_surface *target
) {
    if (popup == NULL || popup->base == NULL || target == NULL) {
        return false;
    }
    struct wlr_surface *cur = wlr_surface_get_root_surface(target);
    while (cur != NULL) {
        if (cur == popup->base->surface) {
            return true;
        }
        struct wlr_xdg_popup *p = wlr_xdg_popup_try_from_wlr_surface(cur);
        if (p == NULL) {
            break;
        }
        cur = p->parent != NULL ? wlr_surface_get_root_surface(p->parent) : NULL;
    }
    return false;
}

void dismiss_xdg_popups_outside(
    struct AgildoServer *server,
    struct wlr_surface *clicked_surface
) {
    if (server == NULL || server->destroying) {
        return;
    }
    for (;;) {
        struct wlr_xdg_popup *victim = NULL;
        struct AgildoTrackedPopup *track = NULL;
        wl_list_for_each(track, &server->xdg_popups, link) {
            if (track->xdg_popup != NULL &&
                !surface_is_in_popup_subtree(track->xdg_popup, clicked_surface)) {
                victim = track->xdg_popup;
                break;
            }
        }
        if (victim == NULL) {
            break;
        }
        wlr_xdg_popup_destroy(victim);
    }
}

void unfocus_desktop(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }

    dismiss_xdg_popups_outside(server, NULL);
    server->focused_layer = NULL;
    deactivate_pointer_constraint(server);

    if (server->focused_toplevel != NULL) {
        struct AgildoToplevel *prev = server->focused_toplevel;
        wlr_xdg_toplevel_set_activated(prev->xdg_toplevel, false);
        if (prev->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(prev->foreign_handle, false);
        }
        server->focused_toplevel = NULL;
    }
    if (server->focused_xwayland != NULL) {
        struct AgildoXwaylandView *prev_xv = server->focused_xwayland;
        if (prev_xv->xsurface != NULL) {
            wlr_xwayland_surface_activate(prev_xv->xsurface, false);
        }
        if (prev_xv->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(prev_xv->foreign_handle, false);
        }
        server->focused_xwayland = NULL;
    }

    sync_fullscreen_tree_stacking(server);

    if (server->seat != NULL) {
        deactivate_kb_shortcuts_inhibitor(server);
        wlr_seat_keyboard_clear_focus(server->seat);
    }

    broadcast_dismiss_popups(server, 1);
    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
    wlr_log(WLR_DEBUG, "[agildo:desktop_click] foco limpo e popups fechados");
}

static bool record_toplevel_geometry(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL ||
        !toplevel->mapped || toplevel->maximized || toplevel->fullscreen ||
        toplevel->minimized || toplevel->anim_kind != AGILDO_ANIM_NONE) {
        return false;
    }
    const char *app_id = toplevel->xdg_toplevel->app_id;
    if (app_id == NULL || app_id[0] == '\0') {
        return false;
    }
    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    if (geo.width < 100 || geo.height < 100) {
        return false;
    }
    return upsert_saved_position(
        toplevel->server,
        app_id,
        toplevel->scene_tree->node.x,
        toplevel->scene_tree->node.y,
        geo.width,
        geo.height
    );
}

void save_toplevel_geometry(struct AgildoToplevel *toplevel) {
    if (record_toplevel_geometry(toplevel)) {
        write_window_positions_file(toplevel->server);
    }
}

void save_all_toplevel_geometries(struct AgildoServer *server) {
    if (server == NULL || server->positions_path == NULL) {
        return;
    }
    bool any = false;
    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        if (record_toplevel_geometry(t)) {
            any = true;
        }
    }
    if (any) {
        write_window_positions_file(server);
    }
}

void reposition_visible_toplevels_for_work_area(struct AgildoServer *server) {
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
        } else if (toplevel->morph_anim == NULL) {
            struct wlr_box work = {0};
            struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
            int cw = geo.width;
            int ch = geo.height;
            if (toplevel->has_pending_fullscreen_restore) {
                cw = toplevel->pending_fullscreen_restore_box.width;
                ch = toplevel->pending_fullscreen_restore_box.height;
            } else if (toplevel->xdg_toplevel->scheduled.width > 0 &&
                       toplevel->xdg_toplevel->scheduled.height > 0) {
                cw = toplevel->xdg_toplevel->scheduled.width;
                ch = toplevel->xdg_toplevel->scheduled.height;
            }
            if (get_toplevel_work_area(toplevel, &work, NULL)) {
                bool shrink = false;
                if (work.width >= 100 && cw > work.width) {
                    cw = work.width;
                    shrink = true;
                }
                if (work.height >= 100 && ch > work.height) {
                    ch = work.height;
                    shrink = true;
                }
                if (shrink && toplevel->xdg_toplevel != NULL) {
                    uint32_t shrink_serial = wlr_xdg_toplevel_set_size(
                        toplevel->xdg_toplevel, cw, ch
                    );
                    if (toplevel->has_pending_fullscreen_restore) {
                        toplevel->pending_fullscreen_restore_box.width = cw;
                        toplevel->pending_fullscreen_restore_box.height = ch;
                        if (shrink_serial != 0) {
                            toplevel->pending_fullscreen_restore_serial = shrink_serial;
                        }
                    }
                }
            }
            int nx = toplevel->scene_tree->node.x;
            int ny = toplevel->scene_tree->node.y;
            if (clamp_toplevel_position_for_size(toplevel, cw, ch, &nx, &ny, false)) {
                wlr_scene_node_set_position(&toplevel->scene_tree->node, nx, ny);
            }
            if (toplevel->has_pending_fullscreen_restore) {
                toplevel->pending_fullscreen_restore_box.x = nx;
                toplevel->pending_fullscreen_restore_box.y = ny;
            }
        }
    }

    struct AgildoXwaylandView *xv = NULL;
    wl_list_for_each(xv, &server->xwayland_views, link) {
        if (!xv->mapped || xv->minimized || xv->fullscreen || xv->override_redirect ||
            xv->scene_tree == NULL || xv->xsurface == NULL) {
            continue;
        }
        struct AgildoOutput *out = get_xwayland_output(xv);
        struct wlr_box work = {0};
        if (out == NULL || !get_output_work_area(out, &work, NULL)) {
            continue;
        }
        if (xv->maximized) {
            int x11_x = 0;
            int x11_y = 0;
            int x11_w = 100;
            int x11_h = 100;
            compute_xwayland_maximized_x11_rect(xv, out, &work, &x11_x, &x11_y, &x11_w, &x11_h);
            wlr_scene_node_set_position(&xv->scene_tree->node, work.x, work.y);
            wlr_xwayland_surface_configure(
                xv->xsurface,
                (int16_t)x11_x,
                (int16_t)x11_y,
                (uint16_t)x11_w,
                (uint16_t)x11_h
            );
        } else {
            int lw = 100;
            int lh = 100;
            get_xwayland_layout_size(xv, &lw, &lh);
            int nx = xv->scene_tree->node.x;
            int ny = xv->scene_tree->node.y;
            if (clamp_xwayland_position(xv, lw, lh, &nx, &ny, true)) {
                wlr_scene_node_set_position(&xv->scene_tree->node, nx, ny);
                int x11_x = nx;
                int x11_y = ny;
                xw_layout_to_x11_pos(xv, nx, ny, &x11_x, &x11_y);
                wlr_xwayland_surface_configure(
                    xv->xsurface,
                    (int16_t)x11_x,
                    (int16_t)x11_y,
                    xv->xsurface->width,
                    xv->xsurface->height
                );
            }
        }
    }
}

void keyboard_send_enter_surface(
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
    sync_keyboard_shortcuts_inhibitor(server, surface);
}

struct AgildoXwaylandView *find_next_visible_xwayland(
    struct AgildoServer *server,
    struct AgildoXwaylandView *exclude
) {
    struct AgildoXwaylandView *xv = NULL;
    wl_list_for_each(xv, &server->xwayland_views, link) {
        if (xv != exclude && xv->mapped && !xv->minimized && !xv->override_redirect) {
            return xv;
        }
    }
    return NULL;
}

void focus_next_visible_fallback(
    struct AgildoServer *server,
    struct AgildoToplevel *exclude_tl,
    struct AgildoXwaylandView *exclude_xv
) {
    struct AgildoToplevel *next_tl = find_next_visible_toplevel(server, exclude_tl);
    if (next_tl != NULL) {
        focus_toplevel(next_tl);
        return;
    }
    struct AgildoXwaylandView *next_xv = find_next_visible_xwayland(server, exclude_xv);
    if (next_xv != NULL) {
        focus_xwayland_view(next_xv);
        return;
    }
    deactivate_kb_shortcuts_inhibitor(server);
    if (server->seat != NULL) {
        wlr_seat_keyboard_clear_focus(server->seat);
    }
}

void focus_layer_surface(struct AgildoLayerSurface *layer) {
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
    if (server->focused_xwayland != NULL) {
        if (server->focused_xwayland->xsurface != NULL) {
            wlr_xwayland_surface_activate(server->focused_xwayland->xsurface, false);
        }
        if (server->focused_xwayland->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(
                server->focused_xwayland->foreign_handle, false
            );
        }
    }

    server->focused_layer = layer;
    if (server->active_constraint != NULL &&
        wlr_surface_get_root_surface(server->active_constraint->surface) !=
            layer->layer_surface->surface) {
        deactivate_pointer_constraint(server);
    }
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

struct AgildoToplevel *find_next_visible_toplevel(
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

void clear_layer_focus(struct AgildoServer *server) {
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
    } else if (server->focused_xwayland != NULL &&
               server->focused_xwayland->mapped &&
               !server->focused_xwayland->minimized &&
               !server->focused_xwayland->override_redirect) {
        focus_xwayland_view(server->focused_xwayland);
        return;
    } else {
        focus_next_visible_fallback(server, NULL, NULL);
        return;
    }
    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
}

struct AgildoLayerSurface *find_exclusive_layer(struct AgildoServer *server) {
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

void update_exclusive_layer_focus(struct AgildoServer *server) {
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

void sync_fullscreen_tree_stacking(struct AgildoServer *server) {
    if (server == NULL || server->destroying ||
        server->windows_tree == NULL || server->fullscreen_tree == NULL) {
        return;
    }
    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        if (t->scene_tree == NULL) {
            continue;
        }
        bool want_fs_tree = t->mapped && !t->minimized && t->fullscreen &&
            (server->focused_toplevel == t ||
             (server->focused_toplevel == NULL && server->focused_xwayland == NULL));
        struct wlr_scene_tree *target_parent =
            want_fs_tree ? server->fullscreen_tree : server->windows_tree;
        if (t->scene_tree->node.parent != target_parent) {
            wlr_scene_node_reparent(&t->scene_tree->node, target_parent);
            if (want_fs_tree) {
                wlr_scene_node_raise_to_top(&t->scene_tree->node);
            }
        }
    }
    struct AgildoXwaylandView *xv = NULL;
    wl_list_for_each(xv, &server->xwayland_views, link) {
        if (xv->scene_tree == NULL || xv->override_redirect) {
            continue;
        }
        bool want_fs_tree = xv->mapped && !xv->minimized && xv->fullscreen &&
            (server->focused_xwayland == xv ||
             (server->focused_toplevel == NULL && server->focused_xwayland == NULL));
        struct wlr_scene_tree *target_parent =
            want_fs_tree ? server->fullscreen_tree : server->windows_tree;
        if (xv->scene_tree->node.parent != target_parent) {
            wlr_scene_node_reparent(&xv->scene_tree->node, target_parent);
            if (want_fs_tree) {
                wlr_scene_node_raise_to_top(&xv->scene_tree->node);
            }
        }
    }
}

struct wlr_surface *find_active_fullscreen_scanout_surface(
    struct AgildoOutput *output
) {
    if (output == NULL || output->server == NULL || output->server->destroying) {
        return NULL;
    }
    struct AgildoServer *server = output->server;
    if (!wl_list_empty(&server->xdg_popups) ||
        !wl_list_empty(&server->close_anims) ||
        !wl_list_empty(&server->switch_anims)) {
        return NULL;
    }
    struct AgildoLayerSurface *layer = NULL;
    wl_list_for_each(layer, &output->layers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY], link) {
        if (layer->mapped) {
            return NULL;
        }
    }
    struct AgildoToplevel *t = server->focused_toplevel;
    if (t != NULL && t->mapped && !t->minimized && t->fullscreen &&
        t->scene_tree != NULL && t->scene_tree->node.parent == server->fullscreen_tree &&
        t->anim_kind == AGILDO_ANIM_NONE && t->open_anim == NULL && t->morph_anim == NULL &&
        get_toplevel_output(t) == output &&
        t->xdg_toplevel != NULL && t->xdg_toplevel->base != NULL) {
        return t->xdg_toplevel->base->surface;
    }
    struct AgildoXwaylandView *xv = server->focused_xwayland;
    if (xv != NULL && xv->mapped && !xv->minimized && !xv->override_redirect &&
        xv->fullscreen && xv->scene_tree != NULL &&
        xv->scene_tree->node.parent == server->fullscreen_tree &&
        get_xwayland_output(xv) == output &&
        xv->xsurface != NULL) {
        return xv->xsurface->surface;
    }
    return NULL;
}
