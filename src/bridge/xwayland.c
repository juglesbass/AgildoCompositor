#include "wlr_internal.h"

static void set_xwayland_minimized(struct AgildoXwaylandView *view, bool minimize);

struct AgildoOutput *get_xwayland_output(struct AgildoXwaylandView *view) {
    if (view == NULL || view->server == NULL) {
        return NULL;
    }
    struct AgildoServer *server = view->server;
    int vx = view->scene_tree != NULL ? view->scene_tree->node.x
        : (view->xsurface != NULL ? view->xsurface->x : 0);
    int vy = view->scene_tree != NULL ? view->scene_tree->node.y
        : (view->xsurface != NULL ? view->xsurface->y : 0);
    int vw = 100;
    int vh = 100;
    if (view->scene_tree != NULL) {
        get_xwayland_layout_size(view, &vw, &vh);
    } else if (view->xsurface != NULL) {
        if (view->xsurface->width > 0) vw = view->xsurface->width;
        if (view->xsurface->height > 0) vh = view->xsurface->height;
    }
    double cx = (double)vx + (double)vw * 0.5;
    double cy = (double)vy + (double)vh * 0.5;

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

void update_xwayland_cursor(struct AgildoServer *server) {
    if (server == NULL || server->destroying ||
        server->xwayland == NULL || server->cursor_mgr == NULL) {
        return;
    }
    struct wlr_xcursor *xc =
        wlr_xcursor_manager_get_xcursor(server->cursor_mgr, "default", 1.0f);
    if (xc == NULL) {
        xc = wlr_xcursor_manager_get_xcursor(server->cursor_mgr, "left_ptr", 1.0f);
    }
    if (xc == NULL || xc->image_count == 0 || xc->images[0] == NULL) {
        return;
    }
    struct wlr_xcursor_image *img = xc->images[0];
    if (img->width == 0 || img->height == 0 || img->buffer == NULL) {
        return;
    }
    size_t stride = (size_t)img->width * 4u;
    size_t bytes = stride * (size_t)img->height;
    uint8_t *copy = malloc(bytes);
    struct AgildoPixelBuffer *pbuf = calloc(1, sizeof(*pbuf));
    if (copy == NULL || pbuf == NULL) {
        free(copy);
        free(pbuf);
        return;
    }
    memcpy(copy, img->buffer, bytes);
    wlr_buffer_init(&pbuf->base, &pixel_buffer_impl, (int)img->width, (int)img->height);
    pbuf->data = copy;
    pbuf->format = DRM_FORMAT_ARGB8888;
    pbuf->stride = stride;
    if (server->xwayland_cursor_buffer != NULL) {
        wlr_buffer_drop(server->xwayland_cursor_buffer);
    }
    server->xwayland_cursor_buffer = &pbuf->base;
    wlr_xwayland_set_cursor(
        server->xwayland,
        server->xwayland_cursor_buffer,
        (int32_t)img->hotspot_x,
        (int32_t)img->hotspot_y
    );
}

void update_xwayland_xresources(struct AgildoServer *server) {
    if (server == NULL || server->destroying || server->xwayland == NULL ||
        server->xwayland->xwm == NULL) {
        return;
    }
    xcb_connection_t *conn = wlr_xwayland_get_xwm_connection(server->xwayland);
    if (conn == NULL) {
        return;
    }
    const xcb_setup_t *setup = xcb_get_setup(conn);
    if (setup == NULL) {
        return;
    }
    xcb_screen_iterator_t iter = xcb_setup_roots_iterator(setup);
    if (iter.rem == 0 || iter.data == NULL) {
        return;
    }

    uint32_t sz = clamp_cursor_size_u32(server->cursor_size);
    const char *theme = (server->cursor_theme != NULL && server->cursor_theme[0] != '\0')
        ? server->cursor_theme
        : getenv("XCURSOR_THEME");

    char buf[256];
    int len = 0;
    if (theme != NULL && theme[0] != '\0') {
        len = snprintf(buf, sizeof(buf), "Xcursor.theme: %s\nXcursor.size: %u\n", theme, sz);
    } else {
        len = snprintf(buf, sizeof(buf), "Xcursor.size: %u\n", sz);
    }
    if (len <= 0 || (size_t)len >= sizeof(buf)) {
        return;
    }

    xcb_change_property(
        conn,
        XCB_PROP_MODE_REPLACE,
        iter.data->root,
        XCB_ATOM_RESOURCE_MANAGER,
        XCB_ATOM_STRING,
        8,
        (uint32_t)len,
        buf
    );
    xcb_flush(conn);
}

/*
 * Semantica de escala XWayland:
 *   0 (Auto)  -> acompanha a escala do monitor (logical_factor = 1.0).
 *   50..300   -> escala FISICA real no monitor:
 *                logical_factor = (scale_percent / 100.0) / output_scale.
 */
static float compute_xwayland_visual_scale(
    const struct AgildoServer *server,
    const struct AgildoOutput *output,
    uint32_t scale_percent
) {
    scale_percent = clamp_xwayland_scale_percent_u32(scale_percent);
    if (scale_percent == 0u) {
        return 1.0f;
    }
    float out_scale = 1.0f;
    if (output != NULL && output->wlr_output != NULL && output->wlr_output->scale > 0.0f) {
        out_scale = output->wlr_output->scale;
    } else if (server != NULL && server->current_scale_percent >= 100u) {
        out_scale = (float)server->current_scale_percent / 100.0f;
    }
    float vs = ((float)scale_percent / 100.0f) / out_scale;
    if (vs < 0.1f) vs = 0.1f;
    if (vs > 6.0f) vs = 6.0f;
    return vs;
}

bool get_xwayland_layout_size(
    const struct AgildoXwaylandView *view,
    int *out_w,
    int *out_h
) {
    if (view == NULL || view->xsurface == NULL) {
        return false;
    }
    const struct wlr_xwayland_surface *xs = view->xsurface;
    int raw_w = (xs->surface != NULL && xs->surface->current.width > 0)
        ? xs->surface->current.width
        : (xs->width > 0 ? (int)xs->width : 0);
    int raw_h = (xs->surface != NULL && xs->surface->current.height > 0)
        ? xs->surface->current.height
        : (xs->height > 0 ? (int)xs->height : 0);
    double vs = (view->visual_scale > 0.0f) ? (double)view->visual_scale : 1.0;
    int lw = raw_w > 0 ? (int)lround((double)raw_w * vs) : 100;
    int lh = raw_h > 0 ? (int)lround((double)raw_h * vs) : 100;
    if (lw < 1) lw = 1;
    if (lh < 1) lh = 1;
    if (out_w != NULL) *out_w = lw;
    if (out_h != NULL) *out_h = lh;
    return true;
}

static void get_xwayland_output_origins(
    const struct AgildoXwaylandView *view,
    int *out_lay_x,
    int *out_lay_y,
    int *out_x11_x,
    int *out_x11_y
) {
    int lx = 0;
    int ly = 0;
    int xx = 0;
    int xy = 0;
    if (view != NULL && view->server != NULL && view->server->output_layout != NULL) {
        struct AgildoOutput *out = get_xwayland_output((struct AgildoXwaylandView *)view);
        if (out != NULL && out->wlr_output != NULL) {
            struct wlr_box ob = {0};
            wlr_output_layout_get_box(view->server->output_layout, out->wlr_output, &ob);
            float os = out->wlr_output->scale > 0.0f ? out->wlr_output->scale : 1.0f;
            lx = ob.x;
            ly = ob.y;
            xx = (int)lround((double)ob.x * (double)os);
            xy = (int)lround((double)ob.y * (double)os);
        }
    }
    if (out_lay_x != NULL) *out_lay_x = lx;
    if (out_lay_y != NULL) *out_lay_y = ly;
    if (out_x11_x != NULL) *out_x11_x = xx;
    if (out_x11_y != NULL) *out_x11_y = xy;
}

static void xw_x11_to_layout_pos(
    const struct AgildoXwaylandView *view,
    int x11_x,
    int x11_y,
    int *out_lx,
    int *out_ly
) {
    int olx = 0;
    int oly = 0;
    int oxx = 0;
    int oxy = 0;
    get_xwayland_output_origins(view, &olx, &oly, &oxx, &oxy);
    double vs = (view != NULL && view->visual_scale > 0.0f) ? (double)view->visual_scale : 1.0;
    if (out_lx != NULL) {
        *out_lx = olx + (int)lround((double)(x11_x - oxx) * vs);
    }
    if (out_ly != NULL) {
        *out_ly = oly + (int)lround((double)(x11_y - oxy) * vs);
    }
}

static void xw_phys_x11_to_layout_pos(
    const struct AgildoXwaylandView *view,
    int x11_x,
    int x11_y,
    int *out_lx,
    int *out_ly
) {
    int olx = 0;
    int oly = 0;
    int oxx = 0;
    int oxy = 0;
    get_xwayland_output_origins(view, &olx, &oly, &oxx, &oxy);
    float out_scale = 1.0f;
    struct AgildoOutput *out = get_xwayland_output((struct AgildoXwaylandView *)view);
    if (out != NULL && out->wlr_output != NULL && out->wlr_output->scale > 0.0f) {
        out_scale = out->wlr_output->scale;
    } else if (view != NULL && view->server != NULL && view->server->current_scale_percent >= 100u) {
        out_scale = (float)view->server->current_scale_percent / 100.0f;
    }
    if (out_lx != NULL) {
        *out_lx = olx + (int)lround((double)(x11_x - oxx) / (double)out_scale);
    }
    if (out_ly != NULL) {
        *out_ly = oly + (int)lround((double)(x11_y - oxy) / (double)out_scale);
    }
}

void xw_layout_to_x11_pos(
    const struct AgildoXwaylandView *view,
    int lx,
    int ly,
    int *out_x11_x,
    int *out_x11_y
) {
    int olx = 0;
    int oly = 0;
    int oxx = 0;
    int oxy = 0;
    get_xwayland_output_origins(view, &olx, &oly, &oxx, &oxy);
    double vs = (view != NULL && view->visual_scale > 0.0f) ? (double)view->visual_scale : 1.0;
    if (out_x11_x != NULL) {
        *out_x11_x = oxx + (int)lround((double)(lx - olx) / vs);
    }
    if (out_x11_y != NULL) {
        *out_x11_y = oxy + (int)lround((double)(ly - oly) / vs);
    }
}

void xw_layout_to_x11_size(
    const struct AgildoXwaylandView *view,
    int lw,
    int lh,
    int *out_x11_w,
    int *out_x11_h
) {
    double vs = (view != NULL && view->visual_scale > 0.0f) ? (double)view->visual_scale : 1.0;
    int w = (int)lround((double)lw / vs);
    int h = (int)lround((double)lh / vs);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (out_x11_w != NULL) *out_x11_w = w;
    if (out_x11_h != NULL) *out_x11_h = h;
}

void compute_xwayland_maximized_x11_rect(
    struct AgildoXwaylandView *view,
    struct AgildoOutput *output,
    const struct wlr_box *work,
    int *out_x,
    int *out_y,
    int *out_w,
    int *out_h
) {
    int x11_x = 0;
    int x11_y = 0;
    int x11_w = 100;
    int x11_h = 100;
    if (work != NULL) {
        xw_layout_to_x11_pos(view, work->x, work->y, &x11_x, &x11_y);
        xw_layout_to_x11_size(view, work->width, work->height, &x11_w, &x11_h);
        if (view != NULL && view->scale_percent > 0u &&
            output != NULL && output->wlr_output != NULL) {
            struct wlr_box full = {0};
            int phys_w = 0;
            int phys_h = 0;
            wlr_output_transformed_resolution(output->wlr_output, &phys_w, &phys_h);
            if (get_output_full_box(output, &full)) {
                if (work->width == full.width && phys_w > 0) {
                    int pw = (int)lround((double)phys_w * 100.0 / (double)view->scale_percent);
                    if (pw >= 1) x11_w = pw;
                }
                if (work->height == full.height && phys_h > 0) {
                    int ph = (int)lround((double)phys_h * 100.0 / (double)view->scale_percent);
                    if (ph >= 1) x11_h = ph;
                }
            }
        }
    }
    if (out_x != NULL) *out_x = x11_x;
    if (out_y != NULL) *out_y = x11_y;
    if (out_w != NULL) *out_w = x11_w;
    if (out_h != NULL) *out_h = x11_h;
}

bool xwayland_scaled_point_accepts_input(
    struct wlr_scene_buffer *buffer,
    double *sx,
    double *sy
) {
    if (buffer == NULL || sx == NULL || sy == NULL) {
        return false;
    }
    struct wlr_scene_surface *scene_surface = wlr_scene_surface_try_from_buffer(buffer);
    if (scene_surface == NULL || scene_surface->surface == NULL) {
        return false;
    }
    double vs = get_surface_visual_scale(scene_surface->surface);
    double ux = *sx / vs;
    double uy = *sy / vs;
    if (!wlr_surface_point_accepts_input(scene_surface->surface, ux, uy)) {
        return false;
    }
    *sx = ux;
    *sy = uy;
    return true;
}

void apply_xwayland_scene_scale(struct AgildoXwaylandView *view) {
    if (view == NULL || view->scene_surface == NULL ||
        view->scene_surface->buffer == NULL || view->xsurface == NULL ||
        view->xsurface->surface == NULL) {
        return;
    }
    struct wlr_scene_buffer *buf = view->scene_surface->buffer;
    struct wlr_surface *root = view->xsurface->surface;
    double vs = view->visual_scale > 0.0f ? (double)view->visual_scale : 1.0;
    bool scaled = fabs(vs - 1.0) > 1e-4;

    buf->point_accepts_input = xwayland_scaled_point_accepts_input;
    wlr_scene_buffer_set_filter_mode(buf, WLR_SCALE_FILTER_BILINEAR);

    if (!scaled || root->current.width <= 0 || root->current.height <= 0) {
        wlr_scene_buffer_set_dest_size(buf, 0, 0);
        wlr_scene_buffer_set_opaque_region(buf, &root->opaque_region);
        return;
    }

    int dst_w = (int)lround((double)root->current.width * vs);
    int dst_h = (int)lround((double)root->current.height * vs);
    if (dst_w < 1) dst_w = 1;
    if (dst_h < 1) dst_h = 1;
    wlr_scene_buffer_set_dest_size(buf, dst_w, dst_h);

    pixman_region32_t scaled_opaque;
    pixman_region32_init(&scaled_opaque);
    if (pixman_region32_not_empty(&root->opaque_region)) {
        wlr_region_scale(&scaled_opaque, &root->opaque_region, (float)vs);
    }
    wlr_scene_buffer_set_opaque_region(buf, &scaled_opaque);
    pixman_region32_fini(&scaled_opaque);
}

static void xwayland_scale_commit(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, scale_commit);
    (void)data;
    apply_xwayland_scene_scale(view);
}

static void apply_xwayland_scale_for_view(
    struct AgildoXwaylandView *view,
    bool reconfigure
) {
    if (view == NULL || view->server == NULL || view->server->destroying ||
        view->xsurface == NULL) {
        return;
    }
    struct AgildoOutput *output = get_xwayland_output(view);
    uint32_t new_pct = resolve_xwayland_scale_percent(view);
    float new_vs = compute_xwayland_visual_scale(view->server, output, new_pct);
    bool changed = (view->scale_percent != new_pct) ||
        (fabsf(view->visual_scale - new_vs) > 1e-4f);
    view->scale_percent = new_pct;
    view->visual_scale = new_vs;

    if (view->xsurface->surface != NULL) {
        wlr_surface_set_preferred_buffer_scale(view->xsurface->surface, 1);
    }
    if (view->scene_surface != NULL) {
        apply_xwayland_scene_scale(view);
    }

    if (!reconfigure || !view->mapped || view->scene_tree == NULL) {
        return;
    }
    struct wlr_xwayland_surface *xs = view->xsurface;
    if (view->override_redirect) {
        int lx = xs->x;
        int ly = xs->y;
        xw_x11_to_layout_pos(view, xs->x, xs->y, &lx, &ly);
        wlr_scene_node_set_position(&view->scene_tree->node, lx, ly);
    } else if (view->fullscreen && output != NULL && output->wlr_output != NULL) {
        struct wlr_box full_box = {0};
        if (get_output_full_box(output, &full_box)) {
            int x11_x = 0;
            int x11_y = 0;
            int x11_w = 0;
            int x11_h = 0;
            xw_layout_to_x11_pos(view, full_box.x, full_box.y, &x11_x, &x11_y);
            if (view->scale_percent > 0u) {
                int phys_w = 0;
                int phys_h = 0;
                wlr_output_transformed_resolution(output->wlr_output, &phys_w, &phys_h);
                x11_w = phys_w > 0
                    ? (int)lround((double)phys_w * 100.0 / (double)view->scale_percent)
                    : 0;
                x11_h = phys_h > 0
                    ? (int)lround((double)phys_h * 100.0 / (double)view->scale_percent)
                    : 0;
            }
            if (x11_w < 1 || x11_h < 1) {
                xw_layout_to_x11_size(
                    view, full_box.width, full_box.height, &x11_w, &x11_h
                );
            }
            wlr_scene_node_set_position(&view->scene_tree->node, full_box.x, full_box.y);
            wlr_xwayland_surface_configure(
                xs,
                (int16_t)x11_x,
                (int16_t)x11_y,
                (uint16_t)x11_w,
                (uint16_t)x11_h
            );
        }
    } else if (view->maximized && output != NULL) {
        struct wlr_box work = {0};
        if (get_output_work_area(output, &work, NULL)) {
            int x11_x = 0;
            int x11_y = 0;
            int x11_w = 0;
            int x11_h = 0;
            compute_xwayland_maximized_x11_rect(view, output, &work, &x11_x, &x11_y, &x11_w, &x11_h);
            wlr_scene_node_set_position(&view->scene_tree->node, work.x, work.y);
            wlr_xwayland_surface_configure(
                xs,
                (int16_t)x11_x,
                (int16_t)x11_y,
                (uint16_t)x11_w,
                (uint16_t)x11_h
            );
        }
    } else {
        int lw = 100;
        int lh = 100;
        get_xwayland_layout_size(view, &lw, &lh);
        int lx = view->scene_tree->node.x;
        int ly = view->scene_tree->node.y;
        clamp_xwayland_position(view, lw, lh, &lx, &ly, true);
        wlr_scene_node_set_position(&view->scene_tree->node, lx, ly);
        int x11_x = lx;
        int x11_y = ly;
        xw_layout_to_x11_pos(view, lx, ly, &x11_x, &x11_y);
        wlr_xwayland_surface_configure(
            xs,
            (int16_t)x11_x,
            (int16_t)x11_y,
            xs->width,
            xs->height
        );
    }

    if (changed) {
        update_dock_occlusion(view->server);
        mark_backdrop_dirty(view->server);
        schedule_output_frames(view->server);
        wlr_log(
            WLR_INFO,
            "[agildo:xw_scale] view id=%u class='%s' scale_percent=%u visual_scale=%.4f",
            view->id,
            xs->class ? xs->class : "",
            view->scale_percent,
            view->visual_scale
        );
    }
}

void reapply_all_xwayland_scales(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoXwaylandView *xv = NULL;
    wl_list_for_each(xv, &server->xwayland_views, link) {
        if (!xv->override_redirect) {
            apply_xwayland_scale_for_view(xv, true);
        }
    }
    wl_list_for_each(xv, &server->xwayland_views, link) {
        if (xv->override_redirect) {
            apply_xwayland_scale_for_view(xv, true);
        }
    }
}

bool is_client_xwayland(
    const struct AgildoServer *server,
    const struct wl_client *client
) {
    return server != NULL && server->xwayland != NULL &&
        server->xwayland->server != NULL && client != NULL &&
        client == server->xwayland->server->client;
}

void update_xwayland_workarea(struct AgildoServer *server) {
    if (server == NULL || server->destroying || server->xwayland == NULL ||
        server->xwayland->xwm == NULL ||
        wlr_xwayland_get_xwm_connection(server->xwayland) == NULL) {
        return;
    }
    struct AgildoOutput *primary = get_primary_output(server);
    if (primary == NULL || primary->wlr_output == NULL) {
        return;
    }
    struct wlr_box work = {0};
    if (!get_output_work_area(primary, &work, NULL)) {
        return;
    }
    float out_scale = primary->wlr_output->scale > 0.0f ? primary->wlr_output->scale : 1.0f;
    struct wlr_box xw_work = {
        .x = (int)lround((double)work.x * (double)out_scale),
        .y = (int)lround((double)work.y * (double)out_scale),
        .width = (int)lround((double)work.width * (double)out_scale),
        .height = (int)lround((double)work.height * (double)out_scale),
    };
    int phys_w = 0;
    int phys_h = 0;
    wlr_output_transformed_resolution(primary->wlr_output, &phys_w, &phys_h);
    if (phys_w > 0 && xw_work.width > phys_w) {
        xw_work.width = phys_w;
    }
    if (phys_h > 0 && xw_work.height > phys_h) {
        xw_work.height = phys_h;
    }
    wlr_xwayland_set_workareas(server->xwayland, &xw_work, 1);
}

void handle_xwayland_ready(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, xwayland_ready);
    (void)data;
    if (server == NULL || server->destroying || server->xwayland == NULL) {
        return;
    }
    if (server->xwayland->display_name != NULL && server->xwayland->display_name[0] != '\0') {
        setenv("DISPLAY", server->xwayland->display_name, 1);
    }
    if (server->seat != NULL) {
        wlr_xwayland_set_seat(server->xwayland, server->seat);
    }
    update_xwayland_cursor(server);
    update_xwayland_xresources(server);
    update_xdg_outputs(server);
    update_xwayland_workarea(server);
    wlr_log(
        WLR_INFO,
        "[agildo:xwayland] ready DISPLAY=%s",
        server->xwayland->display_name ? server->xwayland->display_name : "(null)"
    );
}

static void xw_foreign_handle_request_maximize(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view =
        wl_container_of(listener, view, foreign_request_maximize);
    struct wlr_foreign_toplevel_handle_v1_maximized_event *event = data;
    if (view->minimized && event->maximized) {
        set_xwayland_minimized(view, false);
    }
    set_xwayland_maximized(view, event->maximized);
}

static void xw_foreign_handle_request_minimize(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view =
        wl_container_of(listener, view, foreign_request_minimize);
    struct wlr_foreign_toplevel_handle_v1_minimized_event *event = data;
    if (!event->minimized &&
        view->server->focused_layer != NULL &&
        view->server->focused_layer->layer_surface->current.keyboard_interactive ==
            ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
        view->server->focused_layer = NULL;
    }
    set_xwayland_minimized(view, event->minimized);
}

static void xw_foreign_handle_request_activate(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view =
        wl_container_of(listener, view, foreign_request_activate);
    (void)data;
    if (view->server->focused_layer != NULL &&
        view->server->focused_layer->layer_surface->current.keyboard_interactive ==
            ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
        view->server->focused_layer = NULL;
    }
    if (view->minimized) {
        set_xwayland_minimized(view, false);
    } else {
        trigger_dock_switch_animation(view->server, NULL, view);
    }
}

static void xw_foreign_handle_request_fullscreen(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view =
        wl_container_of(listener, view, foreign_request_fullscreen);
    struct wlr_foreign_toplevel_handle_v1_fullscreen_event *event = data;
    if (view->minimized && event->fullscreen) {
        set_xwayland_minimized(view, false);
    }
    set_xwayland_fullscreen(view, event->fullscreen);
}

static void xw_foreign_handle_request_close(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view =
        wl_container_of(listener, view, foreign_request_close);
    (void)data;
    if (view->xsurface != NULL) {
        wlr_xwayland_surface_close(view->xsurface);
    }
}

const char *xwayland_effective_app_id(const struct wlr_xwayland_surface *xs) {
    if (xs == NULL) {
        return "";
    }
    if (xs->class != NULL && xs->class[0] != '\0') {
        return xs->class;
    }
    if (xs->instance != NULL && xs->instance[0] != '\0') {
        return xs->instance;
    }
    return "";
}

static bool xwayland_should_skip_taskbar(const struct AgildoXwaylandView *view) {
    if (view == NULL || view->xsurface == NULL) {
        return true;
    }
    const struct wlr_xwayland_surface *xs = view->xsurface;
    if (view->override_redirect || xs->override_redirect || xs->skip_taskbar) {
        return true;
    }
    if (xs->width <= 2 && xs->height <= 2) {
        return true;
    }
    if (wlr_xwayland_surface_has_window_type(xs, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DESKTOP) ||
        wlr_xwayland_surface_has_window_type(xs, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DOCK) ||
        wlr_xwayland_surface_has_window_type(xs, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_TOOLBAR) ||
        wlr_xwayland_surface_has_window_type(xs, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_MENU) ||
        wlr_xwayland_surface_has_window_type(xs, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_SPLASH) ||
        wlr_xwayland_surface_has_window_type(xs, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DROPDOWN_MENU) ||
        wlr_xwayland_surface_has_window_type(xs, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_POPUP_MENU) ||
        wlr_xwayland_surface_has_window_type(xs, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_TOOLTIP) ||
        wlr_xwayland_surface_has_window_type(xs, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_NOTIFICATION) ||
        wlr_xwayland_surface_has_window_type(xs, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_COMBO) ||
        wlr_xwayland_surface_has_window_type(xs, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DND)) {
        return true;
    }
    return false;
}

static struct AgildoXwaylandView *find_xwayland_view_by_surface(
    struct AgildoServer *server,
    struct wlr_xwayland_surface *xs
) {
    if (server == NULL || xs == NULL) {
        return NULL;
    }
    struct AgildoXwaylandView *it = NULL;
    wl_list_for_each(it, &server->xwayland_views, link) {
        if (it->xsurface == xs) {
            return it;
        }
    }
    return NULL;
}

static void sync_xwayland_foreign_parent(struct AgildoXwaylandView *view) {
    if (view == NULL || view->server == NULL || view->foreign_handle == NULL ||
        view->xsurface == NULL) {
        return;
    }
    struct wlr_foreign_toplevel_handle_v1 *parent_handle = NULL;
    if (view->xsurface->parent != NULL) {
        struct AgildoXwaylandView *pview =
            find_xwayland_view_by_surface(view->server, view->xsurface->parent);
        if (pview != NULL && pview != view) {
            parent_handle = pview->foreign_handle;
        }
    }
    wlr_foreign_toplevel_handle_v1_set_parent(view->foreign_handle, parent_handle);
}

static void xw_foreign_handle_set_rectangle(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view =
        wl_container_of(listener, view, foreign_set_rectangle);
    struct wlr_foreign_toplevel_handle_v1_set_rectangle_event *event = data;
    apply_foreign_set_rectangle_event(
        view->server,
        view->id,
        event,
        &view->has_minimize_target,
        &view->minimize_target_local,
        &view->minimize_target
    );
}

static void create_xwayland_foreign_handle(struct AgildoXwaylandView *view) {
    if (view == NULL || view->server == NULL || view->xsurface == NULL ||
        xwayland_should_skip_taskbar(view) ||
        view->foreign_handle != NULL || view->server->foreign_toplevel_manager == NULL) {
        return;
    }
    struct wlr_foreign_toplevel_handle_v1 *handle =
        wlr_foreign_toplevel_handle_v1_create(view->server->foreign_toplevel_manager);
    if (handle == NULL) {
        return;
    }
    view->foreign_handle = handle;
    if (view->xsurface->title != NULL) {
        wlr_foreign_toplevel_handle_v1_set_title(handle, view->xsurface->title);
    }
    const char *app_id = xwayland_effective_app_id(view->xsurface);
    if (app_id[0] != '\0') {
        wlr_foreign_toplevel_handle_v1_set_app_id(handle, app_id);
    }
    wlr_foreign_toplevel_handle_v1_set_maximized(handle, view->maximized);
    wlr_foreign_toplevel_handle_v1_set_minimized(handle, view->minimized);
    wlr_foreign_toplevel_handle_v1_set_fullscreen(handle, view->fullscreen);
    wlr_foreign_toplevel_handle_v1_set_activated(
        handle, view->server->focused_xwayland == view && view->server->focused_layer == NULL
    );

    struct AgildoOutput *output = get_xwayland_output(view);
    if (output != NULL && output->wlr_output != NULL) {
        view->foreign_output = output->wlr_output;
        wlr_foreign_toplevel_handle_v1_output_enter(handle, output->wlr_output);
    }

    view->foreign_request_maximize.notify = xw_foreign_handle_request_maximize;
    wl_signal_add(&handle->events.request_maximize, &view->foreign_request_maximize);

    view->foreign_request_minimize.notify = xw_foreign_handle_request_minimize;
    wl_signal_add(&handle->events.request_minimize, &view->foreign_request_minimize);

    view->foreign_request_activate.notify = xw_foreign_handle_request_activate;
    wl_signal_add(&handle->events.request_activate, &view->foreign_request_activate);

    view->foreign_request_fullscreen.notify = xw_foreign_handle_request_fullscreen;
    wl_signal_add(&handle->events.request_fullscreen, &view->foreign_request_fullscreen);

    view->foreign_request_close.notify = xw_foreign_handle_request_close;
    wl_signal_add(&handle->events.request_close, &view->foreign_request_close);

    view->foreign_set_rectangle.notify = xw_foreign_handle_set_rectangle;
    wl_signal_add(&handle->events.set_rectangle, &view->foreign_set_rectangle);

    sync_xwayland_foreign_parent(view);
    struct AgildoXwaylandView *child = NULL;
    wl_list_for_each(child, &view->server->xwayland_views, link) {
        if (child != view && child->foreign_handle != NULL &&
            child->xsurface != NULL && child->xsurface->parent == view->xsurface) {
            wlr_foreign_toplevel_handle_v1_set_parent(child->foreign_handle, handle);
        }
    }
    broadcast_foreign_mapping_for_xwayland(view);
}

static void destroy_xwayland_foreign_handle(struct AgildoXwaylandView *view) {
    if (view == NULL || view->foreign_handle == NULL) {
        return;
    }
    struct wlr_foreign_toplevel_handle_v1 *handle = view->foreign_handle;
    if (view->server != NULL && view->xsurface != NULL) {
        struct AgildoXwaylandView *child = NULL;
        wl_list_for_each(child, &view->server->xwayland_views, link) {
            if (child != view && child->foreign_handle != NULL &&
                child->xsurface != NULL && child->xsurface->parent == view->xsurface) {
                wlr_foreign_toplevel_handle_v1_set_parent(child->foreign_handle, NULL);
            }
        }
    }
    view->foreign_handle = NULL;
    view->foreign_output = NULL;

    wl_list_remove(&view->foreign_request_maximize.link);
    wl_list_remove(&view->foreign_request_minimize.link);
    wl_list_remove(&view->foreign_request_activate.link);
    wl_list_remove(&view->foreign_request_fullscreen.link);
    wl_list_remove(&view->foreign_request_close.link);
    wl_list_remove(&view->foreign_set_rectangle.link);

    wlr_foreign_toplevel_handle_v1_destroy(handle);
}

static void sync_xwayland_foreign_handle(struct AgildoXwaylandView *view) {
    if (view == NULL || view->server == NULL || view->server->destroying) {
        return;
    }
    if (!view->mapped || xwayland_should_skip_taskbar(view)) {
        destroy_xwayland_foreign_handle(view);
    } else if (view->foreign_handle == NULL) {
        create_xwayland_foreign_handle(view);
    } else {
        sync_xwayland_foreign_parent(view);
    }
}

void focus_xwayland_view(struct AgildoXwaylandView *view) {
    if (view == NULL || view->server == NULL || view->server->destroying ||
        !view->mapped || view->minimized || view->xsurface == NULL) {
        return;
    }
    struct AgildoServer *server = view->server;
    if (view->override_redirect) {
        if (view->xsurface->surface != NULL &&
            wlr_xwayland_surface_override_redirect_wants_focus(view->xsurface)) {
            keyboard_send_enter_surface(server, view->xsurface->surface);
        }
        return;
    }
    if (find_exclusive_layer(server) != NULL) {
        return;
    }
    if (server->focused_layer != NULL) {
        server->focused_layer = NULL;
    }

    if (server->focused_toplevel != NULL) {
        struct AgildoToplevel *prev_tl = server->focused_toplevel;
        wlr_xdg_toplevel_set_activated(prev_tl->xdg_toplevel, false);
        if (prev_tl->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(prev_tl->foreign_handle, false);
        }
        server->focused_toplevel = NULL;
    }
    if (server->focused_xwayland != NULL && server->focused_xwayland != view) {
        struct AgildoXwaylandView *prev_xv = server->focused_xwayland;
        if (prev_xv->xsurface != NULL) {
            wlr_xwayland_surface_activate(prev_xv->xsurface, false);
        }
        if (prev_xv->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(prev_xv->foreign_handle, false);
        }
    }

    server->focused_xwayland = view;
    sync_fullscreen_tree_stacking(server);
    if (view->scene_tree != NULL && view->anim_kind != AGILDO_ANIM_RESTORING) {
        wlr_scene_node_set_enabled(&view->scene_tree->node, true);
        wlr_scene_node_raise_to_top(&view->scene_tree->node);
    }
    if (view->anim_tree != NULL) {
        wlr_scene_node_raise_to_top(&view->anim_tree->node);
    }
    wlr_xwayland_surface_restack(view->xsurface, NULL, XCB_STACK_MODE_ABOVE);

    enum wlr_xwayland_icccm_input_model im =
        wlr_xwayland_surface_icccm_input_model(view->xsurface);
    if (im == WLR_ICCCM_INPUT_MODEL_GLOBAL) {
        wlr_xwayland_surface_offer_focus(view->xsurface);
    } else {
        wlr_xwayland_surface_activate(view->xsurface, true);
    }

    if (view->foreign_handle != NULL) {
        wlr_foreign_toplevel_handle_v1_set_activated(view->foreign_handle, true);
    }

    if (view->xsurface->surface != NULL) {
        if (server->active_constraint != NULL &&
            wlr_surface_get_root_surface(server->active_constraint->surface) !=
                view->xsurface->surface) {
            deactivate_pointer_constraint(server);
        }
        keyboard_send_enter_surface(server, view->xsurface->surface);
    }

    wl_list_remove(&view->link);
    wl_list_insert(&server->xwayland_views, &view->link);

    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
    mark_backdrop_dirty(server);
    sync_topbar_reveal_state(server);
}

void set_xwayland_maximized(struct AgildoXwaylandView *view, bool maximize) {
    if (view == NULL || view->server == NULL || view->server->destroying ||
        view->override_redirect || view->xsurface == NULL || view->scene_tree == NULL) {
        return;
    }
    if (view->fullscreen || maximize == view->maximized) {
        return;
    }
    cancel_xwayland_switch_animation(view, true);
    struct AgildoOutput *output = get_xwayland_output(view);
    if (output == NULL) {
        return;
    }
    if (maximize) {
        struct wlr_box work = {0};
        if (!get_output_work_area(output, &work, NULL)) {
            return;
        }
        int lay_w = 0;
        int lay_h = 0;
        get_xwayland_layout_size(view, &lay_w, &lay_h);
        if (lay_w >= 100 && lay_h >= 100) {
            view->saved_geometry = (struct wlr_box){
                .x = view->scene_tree->node.x,
                .y = view->scene_tree->node.y,
                .width = lay_w,
                .height = lay_h,
            };
            view->has_saved_geometry = true;
        }
        view->maximized = true;
        wlr_xwayland_surface_set_maximized(view->xsurface, true, true);
        wlr_scene_node_set_position(&view->scene_tree->node, work.x, work.y);
        int x11_x = work.x;
        int x11_y = work.y;
        int x11_w = work.width;
        int x11_h = work.height;
        compute_xwayland_maximized_x11_rect(view, output, &work, &x11_x, &x11_y, &x11_w, &x11_h);
        wlr_xwayland_surface_configure(
            view->xsurface,
            (int16_t)x11_x,
            (int16_t)x11_y,
            (uint16_t)x11_w,
            (uint16_t)x11_h
        );
    } else {
        if (view->server->topbar_reveal.pushed_xwayland == view) {
            reset_topbar_reveal(view->server, "xw_unmaximize");
        }
        if (view->server->dock_reveal.max_xwayland == view) {
            reset_dock_reveal(view->server, "xw_unmaximize");
        }
        view->maximized = false;
        wlr_xwayland_surface_set_maximized(view->xsurface, false, false);
        struct wlr_box work = {0};
        get_output_work_area(output, &work, NULL);
        int rw = (view->has_saved_geometry && view->saved_geometry.width >= 100)
            ? view->saved_geometry.width
            : (work.width > 0 ? (work.width * 3) / 4 : 960);
        int rh = (view->has_saved_geometry && view->saved_geometry.height >= 100)
            ? view->saved_geometry.height
            : (work.height > 0 ? (work.height * 3) / 4 : 640);
        int rx = view->has_saved_geometry ? view->saved_geometry.x : work.x + (work.width - rw) / 2;
        int ry = view->has_saved_geometry ? view->saved_geometry.y : work.y + (work.height - rh) / 2;
        clamp_xwayland_position(view, rw, rh, &rx, &ry, true);
        wlr_scene_node_set_position(&view->scene_tree->node, rx, ry);
        int x11_x = rx;
        int x11_y = ry;
        int x11_w = rw;
        int x11_h = rh;
        xw_layout_to_x11_pos(view, rx, ry, &x11_x, &x11_y);
        xw_layout_to_x11_size(view, rw, rh, &x11_w, &x11_h);
        wlr_xwayland_surface_configure(
            view->xsurface,
            (int16_t)x11_x,
            (int16_t)x11_y,
            (uint16_t)x11_w,
            (uint16_t)x11_h
        );
    }
    if (view->foreign_handle != NULL) {
        wlr_foreign_toplevel_handle_v1_set_maximized(view->foreign_handle, view->maximized);
    }
    update_dock_occlusion(view->server);
    broadcast_focused_toplevel(view->server);
    mark_backdrop_dirty(view->server);
    sync_topbar_reveal_state(view->server);
}

void set_xwayland_fullscreen(struct AgildoXwaylandView *view, bool fullscreen) {
    if (view == NULL || view->server == NULL || view->server->destroying ||
        view->override_redirect || view->xsurface == NULL || view->scene_tree == NULL) {
        return;
    }
    if (fullscreen == view->fullscreen) {
        return;
    }
    cancel_xwayland_switch_animation(view, true);
    struct AgildoOutput *output = get_xwayland_output(view);
    if (output == NULL) {
        return;
    }
    if (fullscreen) {
        struct wlr_box full_box = {0};
        if (!get_output_full_box(output, &full_box)) {
            return;
        }
        view->was_maximized_before_fullscreen = view->maximized;
        int lay_w = 0;
        int lay_h = 0;
        get_xwayland_layout_size(view, &lay_w, &lay_h);
        if (lay_w >= 100 && lay_h >= 100) {
            view->saved_fullscreen_geometry = (struct wlr_box){
                .x = view->scene_tree->node.x,
                .y = view->scene_tree->node.y,
                .width = lay_w,
                .height = lay_h,
            };
            view->has_saved_fullscreen_geometry = true;
        }
        view->fullscreen = true;
        view->open_fade_active = false;
        reset_topbar_reveal(view->server, "fullscreen");
        reset_dock_reveal(view->server, "fullscreen");
        wlr_xwayland_surface_set_fullscreen(view->xsurface, true);
        wlr_scene_node_set_position(&view->scene_tree->node, full_box.x, full_box.y);
        int x11_x = full_box.x;
        int x11_y = full_box.y;
        int x11_w = 0;
        int x11_h = 0;
        xw_layout_to_x11_pos(view, full_box.x, full_box.y, &x11_x, &x11_y);
        if (view->scale_percent > 0u && output->wlr_output != NULL) {
            int phys_w = 0;
            int phys_h = 0;
            wlr_output_transformed_resolution(output->wlr_output, &phys_w, &phys_h);
            x11_w = phys_w > 0
                ? (int)lround((double)phys_w * 100.0 / (double)view->scale_percent)
                : 0;
            x11_h = phys_h > 0
                ? (int)lround((double)phys_h * 100.0 / (double)view->scale_percent)
                : 0;
        }
        if (x11_w < 1 || x11_h < 1) {
            xw_layout_to_x11_size(
                view, full_box.width, full_box.height, &x11_w, &x11_h
            );
        }
        wlr_xwayland_surface_configure(
            view->xsurface,
            (int16_t)x11_x,
            (int16_t)x11_y,
            (uint16_t)x11_w,
            (uint16_t)x11_h
        );
    } else {
        view->fullscreen = false;
        wlr_xwayland_surface_set_fullscreen(view->xsurface, false);
        if (view->was_maximized_before_fullscreen) {
            struct wlr_box work = {0};
            if (get_output_work_area(output, &work, NULL)) {
                view->maximized = true;
                wlr_xwayland_surface_set_maximized(view->xsurface, true, true);
                wlr_scene_node_set_position(&view->scene_tree->node, work.x, work.y);
                int x11_x = work.x;
                int x11_y = work.y;
                int x11_w = work.width;
                int x11_h = work.height;
                compute_xwayland_maximized_x11_rect(view, output, &work, &x11_x, &x11_y, &x11_w, &x11_h);
                wlr_xwayland_surface_configure(
                    view->xsurface,
                    (int16_t)x11_x,
                    (int16_t)x11_y,
                    (uint16_t)x11_w,
                    (uint16_t)x11_h
                );
            }
        } else {
            struct wlr_box work = {0};
            get_output_work_area(output, &work, NULL);
            int rw = (view->has_saved_fullscreen_geometry &&
                      view->saved_fullscreen_geometry.width >= 100)
                ? view->saved_fullscreen_geometry.width
                : (work.width > 0 ? (work.width * 3) / 4 : 960);
            int rh = (view->has_saved_fullscreen_geometry &&
                      view->saved_fullscreen_geometry.height >= 100)
                ? view->saved_fullscreen_geometry.height
                : (work.height > 0 ? (work.height * 3) / 4 : 640);
            int rx = view->has_saved_fullscreen_geometry
                ? view->saved_fullscreen_geometry.x
                : work.x + (work.width - rw) / 2;
            int ry = view->has_saved_fullscreen_geometry
                ? view->saved_fullscreen_geometry.y
                : work.y + (work.height - rh) / 2;
            clamp_xwayland_position(view, rw, rh, &rx, &ry, true);
            wlr_scene_node_set_position(&view->scene_tree->node, rx, ry);
            int x11_x = rx;
            int x11_y = ry;
            int x11_w = rw;
            int x11_h = rh;
            xw_layout_to_x11_pos(view, rx, ry, &x11_x, &x11_y);
            xw_layout_to_x11_size(view, rw, rh, &x11_w, &x11_h);
            wlr_xwayland_surface_configure(
                view->xsurface,
                (int16_t)x11_x,
                (int16_t)x11_y,
                (uint16_t)x11_w,
                (uint16_t)x11_h
            );
        }
    }
    if (view->foreign_handle != NULL) {
        wlr_foreign_toplevel_handle_v1_set_fullscreen(view->foreign_handle, view->fullscreen);
        wlr_foreign_toplevel_handle_v1_set_maximized(view->foreign_handle, view->maximized);
    }
    sync_fullscreen_tree_stacking(view->server);
    update_dock_occlusion(view->server);
    broadcast_focused_toplevel(view->server);
    mark_backdrop_dirty(view->server);
    sync_topbar_reveal_state(view->server);
}

static void set_xwayland_minimized(struct AgildoXwaylandView *view, bool minimize) {
    if (view == NULL || view->server == NULL || view->server->destroying ||
        !view->mapped || view->override_redirect || view->xsurface == NULL ||
        view->scene_tree == NULL) {
        return;
    }
    if (minimize == view->minimized) {
        return;
    }
    cancel_xwayland_switch_animation(view, false);
    struct AgildoServer *server = view->server;
    if (view->open_fade_active) {
        float full_alpha = 1.0f;
        wlr_scene_node_for_each_buffer(&view->scene_tree->node, set_tree_opacity_cb, &full_alpha);
        view->open_fade_active = false;
    }

    struct wlr_surface *root_surface = view->xsurface->surface;
    int base_w = 100;
    int base_h = 100;
    get_xwayland_layout_size(view, &base_w, &base_h);
    struct wlr_box icon_box = get_xwayland_minimize_target_box(view);

    double start_progress = 0.0;
    enum AgildoAnimKind prev_kind = view->anim_kind;
    if (prev_kind != AGILDO_ANIM_NONE) {
        start_progress = agildo_clamp01(1.0 - view->anim_last_progress);
    }

    view->minimized = minimize;
    view->anim_effect_mode = server->minimize_effect;
    view->anim_duration_ms =
        (view->anim_effect_mode == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) ? 280 : 300;
    const char *effect_name =
        (view->anim_effect_mode == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH)
        ? "squash"
        : "magic_lamp";
    view->anim_horizontal = server->dock_geom.valid &&
        (server->dock_geom.edge == AGILDO_SHELL_V1_EDGE_LEFT ||
         server->dock_geom.edge == AGILDO_SHELL_V1_EDGE_RIGHT);
    const char *app_id = xwayland_effective_app_id(view->xsurface);

    if (minimize) {
        if (server->topbar_reveal.pushed_xwayland == view) {
            reset_topbar_reveal(server, "xw_minimize");
        }
        if (server->dock_reveal.max_xwayland == view) {
            reset_dock_reveal(server, "xw_minimize");
        }
        capture_and_broadcast_xwayland_thumbnail(view, true);
        if (server->grabbed_xwayland == view) {
            reset_cursor_mode(server);
        }
        if (server->active_constraint != NULL && root_surface != NULL &&
            wlr_surface_get_root_surface(server->active_constraint->surface) == root_surface) {
            deactivate_pointer_constraint(server);
        }
        if (server->active_kb_inhibitor != NULL && root_surface != NULL &&
            wlr_surface_get_root_surface(server->active_kb_inhibitor->surface) == root_surface) {
            deactivate_kb_shortcuts_inhibitor(server);
        }
        if (prev_kind != AGILDO_ANIM_RESTORING) {
            view->anim_restore_x = view->scene_tree->node.x;
            view->anim_restore_y = view->scene_tree->node.y;
        }
        view->anim_win_box = (struct wlr_box){
            .x = view->anim_restore_x,
            .y = view->anim_restore_y,
            .width = base_w,
            .height = base_h,
        };
        view->anim_icon_box = icon_box;
        view->anim_kind = AGILDO_ANIM_MINIMIZING;
        view->anim_clock_started = false;
        view->anim_start_progress = start_progress;
        view->anim_last_progress = start_progress;

        wlr_xwayland_surface_set_minimized(view->xsurface, true);
        wlr_scene_node_set_enabled(&view->scene_tree->node, false);
        if (create_xwayland_genie_tree(view)) {
            apply_xwayland_genie_progress(view, start_progress);
        } else {
            cancel_xwayland_animation(view);
        }

        if (view->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_minimized(view->foreign_handle, true);
            wlr_foreign_toplevel_handle_v1_set_activated(view->foreign_handle, false);
        }
        if (server->focused_xwayland == view) {
            wlr_xwayland_surface_activate(view->xsurface, false);
            server->focused_xwayland = NULL;
            if (!server->destroying && server->focused_layer == NULL) {
                focus_next_visible_fallback(server, NULL, view);
            }
        }
        wlr_log(
            WLR_DEBUG,
            "[agildo:xw_minimize] id=%u app_id='%s' minimized=1 handle_alive=%d",
            view->id,
            app_id,
            view->foreign_handle != NULL ? 1 : 0
        );
        wlr_log(
            WLR_DEBUG,
            "[agildo:xw_anim] id=%u type=minimize start from=(%d,%d %dx%d) to=(%d,%d %dx%d) duration_ms=%d effect=%s",
            view->id,
            view->anim_win_box.x,
            view->anim_win_box.y,
            view->anim_win_box.width,
            view->anim_win_box.height,
            view->anim_icon_box.x,
            view->anim_icon_box.y,
            view->anim_icon_box.width,
            view->anim_icon_box.height,
            view->anim_duration_ms,
            effect_name
        );
        sync_fullscreen_tree_stacking(server);
        update_dock_occlusion(server);
        broadcast_focused_toplevel(server);
        mark_backdrop_dirty(server);
        sync_topbar_reveal_state(server);
        schedule_output_frames(server);
    } else {
        wlr_xwayland_surface_set_minimized(view->xsurface, false);
        if (!view->maximized && !view->fullscreen) {
            int rx = view->anim_restore_x;
            int ry = view->anim_restore_y;
            clamp_xwayland_position(view, base_w, base_h, &rx, &ry, true);
            view->anim_restore_x = rx;
            view->anim_restore_y = ry;
            wlr_scene_node_set_position(&view->scene_tree->node, rx, ry);
        } else {
            view->anim_restore_x = view->scene_tree->node.x;
            view->anim_restore_y = view->scene_tree->node.y;
        }

        view->anim_win_box = (struct wlr_box){
            .x = view->anim_restore_x,
            .y = view->anim_restore_y,
            .width = base_w,
            .height = base_h,
        };
        view->anim_icon_box = icon_box;
        view->anim_kind = AGILDO_ANIM_RESTORING;
        view->anim_clock_started = false;
        view->anim_start_progress = start_progress;
        view->anim_last_progress = start_progress;

        wlr_scene_node_set_enabled(&view->scene_tree->node, false);
        if (create_xwayland_genie_tree(view)) {
            apply_xwayland_genie_progress(view, start_progress);
        } else {
            cancel_xwayland_animation(view);
            wlr_scene_node_set_enabled(&view->scene_tree->node, true);
        }

        if (view->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_minimized(view->foreign_handle, false);
        }
        if (server->focused_layer != NULL &&
            server->focused_layer->layer_surface->current.keyboard_interactive ==
                ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
            server->focused_layer = NULL;
        }
        wlr_log(
            WLR_DEBUG,
            "[agildo:xw_minimize] id=%u app_id='%s' minimized=0 handle_alive=%d",
            view->id,
            app_id,
            view->foreign_handle != NULL ? 1 : 0
        );
        wlr_log(
            WLR_DEBUG,
            "[agildo:xw_anim] id=%u type=restore start from=(%d,%d %dx%d) to=(%d,%d %dx%d) duration_ms=%d effect=%s",
            view->id,
            view->anim_icon_box.x,
            view->anim_icon_box.y,
            view->anim_icon_box.width,
            view->anim_icon_box.height,
            view->anim_win_box.x,
            view->anim_win_box.y,
            view->anim_win_box.width,
            view->anim_win_box.height,
            view->anim_duration_ms,
            effect_name
        );
        focus_xwayland_view(view);
        if (view->anim_tree != NULL) {
            wlr_scene_node_raise_to_top(&view->anim_tree->node);
        }
        sync_fullscreen_tree_stacking(server);
        mark_backdrop_dirty(server);
        sync_topbar_reveal_state(server);
        schedule_output_frames(server);
    }
}

static void xwayland_cleanup_unmapped(struct AgildoXwaylandView *view) {
    if (view == NULL || !view->mapped) {
        return;
    }
    struct AgildoServer *server = view->server;
    if (server->topbar_reveal.pushed_xwayland == view) {
        reset_topbar_reveal(server, "xw_unmap");
    }
    if (server->dock_reveal.max_xwayland == view) {
        reset_dock_reveal(server, "xw_unmap");
    }
    view->mapped = false;
    view->open_fade_active = false;
    cancel_xwayland_switch_animation(view, false);
    cancel_xwayland_animation(view);

    if (server->grabbed_xwayland == view) {
        reset_cursor_mode(server);
    }
    if (server->active_constraint != NULL &&
        view->xsurface != NULL && view->xsurface->surface != NULL &&
        wlr_surface_get_root_surface(server->active_constraint->surface) ==
            view->xsurface->surface) {
        deactivate_pointer_constraint(server);
    }

    destroy_xwayland_foreign_handle(view);
    if (!wl_list_empty(&view->scale_commit.link)) {
        wl_list_remove(&view->scale_commit.link);
        wl_list_init(&view->scale_commit.link);
    }
    wl_list_remove(&view->link);

    if (view->scene_tree != NULL && server->scene != NULL && !server->destroying) {
        wlr_scene_node_destroy(&view->scene_tree->node);
    }
    view->scene_tree = NULL;
    view->scene_surface = NULL;

    bool was_focused = (server->focused_xwayland == view) ||
        (view->xsurface != NULL && view->xsurface->surface != NULL &&
         server->seat != NULL &&
         server->seat->keyboard_state.focused_surface == view->xsurface->surface);

    if (server->focused_xwayland == view) {
        server->focused_xwayland = NULL;
    }
    sync_fullscreen_tree_stacking(server);

    if (!server->destroying && was_focused && server->focused_layer == NULL) {
        if (server->focused_xwayland != NULL &&
            server->focused_xwayland->mapped &&
            !server->focused_xwayland->minimized) {
            focus_xwayland_view(server->focused_xwayland);
        } else if (server->focused_toplevel != NULL &&
                   server->focused_toplevel->mapped &&
                   !server->focused_toplevel->minimized) {
            focus_toplevel(server->focused_toplevel);
        } else if (view->xsurface != NULL &&
                   view->xsurface->parent != NULL &&
                   view->xsurface->parent->data != NULL) {
            struct AgildoXwaylandView *parent_view =
                (struct AgildoXwaylandView *)view->xsurface->parent->data;
            if (parent_view->mapped && !parent_view->override_redirect &&
                !parent_view->minimized) {
                focus_xwayland_view(parent_view);
            } else {
                focus_next_visible_fallback(server, NULL, NULL);
            }
        } else {
            focus_next_visible_fallback(server, NULL, NULL);
        }
    }

    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
    mark_backdrop_dirty(server);
    sync_topbar_reveal_state(server);
}

static void xwayland_map(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, map);
    (void)data;
    if (view == NULL || view->mapped || view->server == NULL ||
        view->server->destroying ||
        view->xsurface == NULL || view->xsurface->surface == NULL) {
        return;
    }
    struct AgildoServer *server = view->server;
    struct wlr_xwayland_surface *xs = view->xsurface;

    view->override_redirect = xs->override_redirect;
    if (!view->override_redirect && view->id == 0) {
        view->id = ++server->next_toplevel_id;
    }
    view->mapped = true;
    view->minimized = xs->minimized;
    wl_list_insert(&server->xwayland_views, &view->link);

    struct wlr_scene_tree *parent_tree =
        view->override_redirect ? server->xwayland_or_tree : server->windows_tree;
    view->scene_tree = wlr_scene_tree_create(parent_tree);
    if (view->scene_tree == NULL) {
        view->mapped = false;
        wl_list_remove(&view->link);
        return;
    }
    view->scene_data.kind = AGILDO_NODE_XWAYLAND;
    view->scene_data.ptr = view;
    view->scene_tree->node.data = &view->scene_data;

    view->scene_surface = wlr_scene_surface_create(view->scene_tree, xs->surface);
    if (view->scene_surface == NULL) {
        wlr_scene_node_destroy(&view->scene_tree->node);
        view->scene_tree = NULL;
        view->mapped = false;
        wl_list_remove(&view->link);
        return;
    }

    if (wl_list_empty(&view->scale_commit.link)) {
        view->scale_commit.notify = xwayland_scale_commit;
        wl_signal_add(&xs->surface->events.commit, &view->scale_commit);
    }

    struct AgildoOutput *output = get_xwayland_output(view);
    apply_xwayland_scale_for_view(view, false);

    if (view->override_redirect) {
        int lx = xs->x;
        int ly = xs->y;
        xw_x11_to_layout_pos(view, xs->x, xs->y, &lx, &ly);
        wlr_scene_node_set_position(&view->scene_tree->node, lx, ly);
        wlr_scene_node_raise_to_top(&view->scene_tree->node);
        if (wlr_xwayland_surface_override_redirect_wants_focus(xs)) {
            keyboard_send_enter_surface(server, xs->surface);
        }
        wlr_log(
            WLR_DEBUG,
            "[agildo:xwayland_map] id=%u OR pos=(%d,%d)->(%d,%d) size=%ux%u scale=%u%% (%.4f)",
            view->id,
            (int)xs->x,
            (int)xs->y,
            lx,
            ly,
            (unsigned)xs->width,
            (unsigned)xs->height,
            view->scale_percent,
            view->visual_scale
        );
        return;
    }

    if (xs->fullscreen) {
        set_xwayland_fullscreen(view, true);
    } else if (xs->maximized_horz || xs->maximized_vert) {
        set_xwayland_maximized(view, true);
    } else {
        struct wlr_box work = {0};
        if (output != NULL && get_output_work_area(output, &work, NULL)) {
            int w = 640;
            int h = 480;
            get_xwayland_layout_size(view, &w, &h);
            int px = 0;
            int py = 0;
            if (xs->parent != NULL) {
                xw_x11_to_layout_pos(view, xs->x, xs->y, &px, &py);
            } else {
                xw_phys_x11_to_layout_pos(view, xs->x, xs->y, &px, &py);
            }
            int work_right = work.x + work.width;
            int work_bottom = work.y + work.height;
            bool out_of_work = (px < work.x) || (py < work.y) ||
                (px >= work_right) || (py >= work_bottom) ||
                (w <= work.width && px + w > work_right) ||
                (h <= work.height && py + h > work_bottom);
            if ((xs->x == 0 && xs->y == 0) || out_of_work) {
                px = work.x + (work.width - w) / 2;
                py = work.y + (work.height - h) / 2;
            }
            clamp_xwayland_position(view, w, h, &px, &py, true);
            wlr_scene_node_set_position(&view->scene_tree->node, px, py);
            int x11_x = px;
            int x11_y = py;
            xw_layout_to_x11_pos(view, px, py, &x11_x, &x11_y);
            if (x11_x != xs->x || x11_y != xs->y) {
                wlr_xwayland_surface_configure(
                    xs, (int16_t)x11_x, (int16_t)x11_y, xs->width, xs->height
                );
            }
        } else {
            int lx = xs->x;
            int ly = xs->y;
            xw_x11_to_layout_pos(view, xs->x, xs->y, &lx, &ly);
            wlr_scene_node_set_position(&view->scene_tree->node, lx, ly);
        }
    }

    sync_xwayland_foreign_handle(view);
    if (view->scene_tree != NULL) {
        view->anim_restore_x = view->scene_tree->node.x;
        view->anim_restore_y = view->scene_tree->node.y;
        if (view->minimized) {
            wlr_scene_node_set_enabled(&view->scene_tree->node, false);
        }
    }
    if (!view->minimized) {
        focus_xwayland_view(view);
    }

    if (!view->fullscreen && !view->minimized) {
        float alpha = 0.0f;
        wlr_scene_node_for_each_buffer(&view->scene_tree->node, set_tree_opacity_cb, &alpha);
        clock_gettime(CLOCK_MONOTONIC, &view->open_fade_start);
        view->open_fade_active = true;
        schedule_output_frames(server);
    }
    if (!view->minimized && view->foreign_handle != NULL &&
        has_agildo_shell_v2_client(server)) {
        capture_and_broadcast_xwayland_thumbnail(view, true);
    }

    wlr_log(
        WLR_DEBUG,
        "[agildo:xwayland_map] id=%u class='%s' title='%s' pos=(%d,%d) size=%ux%u",
        view->id,
        xs->class ? xs->class : "",
        xs->title ? xs->title : "",
        view->scene_tree->node.x,
        view->scene_tree->node.y,
        (unsigned)xs->width,
        (unsigned)xs->height
    );
}

static void xwayland_unmap(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, unmap);
    (void)data;
    xwayland_cleanup_unmapped(view);
}

static void xwayland_surface_commit(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, commit);
    (void)data;
    if (view == NULL || view->server == NULL || view->server->destroying ||
        !view->mapped) {
        return;
    }
    if (!view->minimized) {
        mark_backdrop_dirty(view->server);
    }
    if (view->override_redirect || view->foreign_handle == NULL ||
        !has_agildo_shell_v2_client(view->server)) {
        return;
    }
    if (view->minimized) {
        capture_and_broadcast_xwayland_thumbnail(view, false);
    } else if (!view->fullscreen) {
        capture_and_broadcast_xwayland_thumbnail(view, view->thumb_pixels == NULL);
    }
}

static void xwayland_associate(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, associate);
    (void)data;
    if (view == NULL || view->associated ||
        view->xsurface == NULL || view->xsurface->surface == NULL) {
        return;
    }
    view->map.notify = xwayland_map;
    wl_signal_add(&view->xsurface->surface->events.map, &view->map);
    view->unmap.notify = xwayland_unmap;
    wl_signal_add(&view->xsurface->surface->events.unmap, &view->unmap);
    view->commit.notify = xwayland_surface_commit;
    wl_signal_add(&view->xsurface->surface->events.commit, &view->commit);
    view->associated = true;
    if (view->xsurface->surface->mapped && !view->mapped) {
        xwayland_map(&view->map, NULL);
    }
}

static void xwayland_dissociate(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, dissociate);
    (void)data;
    if (view == NULL) {
        return;
    }
    if (view->mapped) {
        xwayland_cleanup_unmapped(view);
    }
    if (view->associated) {
        wl_list_remove(&view->map.link);
        wl_list_remove(&view->unmap.link);
        wl_list_remove(&view->commit.link);
        view->associated = false;
    }
}

static void xwayland_destroy(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, destroy);
    (void)data;
    if (view == NULL) {
        return;
    }
    if (view->mapped) {
        xwayland_cleanup_unmapped(view);
    } else {
        cancel_xwayland_switch_animation(view, false);
        cancel_xwayland_animation(view);
    }
    if (view->associated) {
        wl_list_remove(&view->map.link);
        wl_list_remove(&view->unmap.link);
        wl_list_remove(&view->commit.link);
        view->associated = false;
    }
    if (!wl_list_empty(&view->scale_commit.link)) {
        wl_list_remove(&view->scale_commit.link);
        wl_list_init(&view->scale_commit.link);
    }
    free(view->thumb_pixels);
    view->thumb_pixels = NULL;
    if (view->xsurface != NULL) {
        view->xsurface->data = NULL;
    }
    wl_list_remove(&view->associate.link);
    wl_list_remove(&view->dissociate.link);
    wl_list_remove(&view->destroy.link);
    wl_list_remove(&view->request_configure.link);
    wl_list_remove(&view->request_move.link);
    wl_list_remove(&view->request_resize.link);
    wl_list_remove(&view->request_maximize.link);
    wl_list_remove(&view->request_fullscreen.link);
    wl_list_remove(&view->request_minimize.link);
    wl_list_remove(&view->request_activate.link);
    wl_list_remove(&view->request_skip_taskbar.link);
    wl_list_remove(&view->set_title.link);
    wl_list_remove(&view->set_class.link);
    wl_list_remove(&view->set_parent.link);
    wl_list_remove(&view->set_window_type.link);
    wl_list_remove(&view->set_override_redirect.link);
    wl_list_remove(&view->set_geometry.link);
    free(view);
}

static void xwayland_request_configure(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, request_configure);
    struct wlr_xwayland_surface_configure_event *ev = data;
    if (view == NULL || view->xsurface == NULL || ev == NULL) {
        return;
    }
    struct wlr_xwayland_surface *xs = view->xsurface;
    if (!view->mapped || view->override_redirect) {
        wlr_xwayland_surface_configure(xs, ev->x, ev->y, ev->width, ev->height);
        if (view->mapped && view->scene_tree != NULL) {
            int lx = ev->x;
            int ly = ev->y;
            xw_x11_to_layout_pos(view, ev->x, ev->y, &lx, &ly);
            wlr_scene_node_set_position(&view->scene_tree->node, lx, ly);
        }
        return;
    }
    if (view->fullscreen || view->maximized || view == view->server->grabbed_xwayland) {
        int cur_lx = view->scene_tree != NULL ? view->scene_tree->node.x : 0;
        int cur_ly = view->scene_tree != NULL ? view->scene_tree->node.y : 0;
        int cur_x11_x = xs->x;
        int cur_x11_y = xs->y;
        xw_layout_to_x11_pos(view, cur_lx, cur_ly, &cur_x11_x, &cur_x11_y);
        int cur_x11_w = xs->width;
        int cur_x11_h = xs->height;
        struct AgildoOutput *output = get_xwayland_output(view);
        if (view->fullscreen && output != NULL && output->wlr_output != NULL) {
            struct wlr_box fb = {0};
            if (get_output_full_box(output, &fb)) {
                xw_layout_to_x11_pos(view, fb.x, fb.y, &cur_x11_x, &cur_x11_y);
                if (view->scale_percent > 0u) {
                    int phys_w = 0;
                    int phys_h = 0;
                    wlr_output_transformed_resolution(output->wlr_output, &phys_w, &phys_h);
                    if (phys_w > 0 && phys_h > 0) {
                        cur_x11_w = (int)lround(
                            (double)phys_w * 100.0 / (double)view->scale_percent
                        );
                        cur_x11_h = (int)lround(
                            (double)phys_h * 100.0 / (double)view->scale_percent
                        );
                    }
                } else {
                    xw_layout_to_x11_size(view, fb.width, fb.height, &cur_x11_w, &cur_x11_h);
                }
            }
        } else if (view->maximized && output != NULL) {
            struct wlr_box work = {0};
            if (get_output_work_area(output, &work, NULL)) {
                compute_xwayland_maximized_x11_rect(
                    view, output, &work, &cur_x11_x, &cur_x11_y, &cur_x11_w, &cur_x11_h
                );
            }
        }
        wlr_xwayland_surface_configure(
            xs,
            (int16_t)cur_x11_x,
            (int16_t)cur_x11_y,
            (uint16_t)cur_x11_w,
            (uint16_t)cur_x11_h
        );
        return;
    }
    uint16_t req_w = ((ev->mask & XCB_CONFIG_WINDOW_WIDTH) && ev->width > 0)
        ? ev->width : xs->width;
    uint16_t req_h = ((ev->mask & XCB_CONFIG_WINDOW_HEIGHT) && ev->height > 0)
        ? ev->height : xs->height;
    if (req_w < 1) req_w = 1;
    if (req_h < 1) req_h = 1;

    int nx = view->scene_tree != NULL ? view->scene_tree->node.x : 0;
    int ny = view->scene_tree != NULL ? view->scene_tree->node.y : 0;
    double vs = view->visual_scale > 0.0f ? (double)view->visual_scale : 1.0;
    int nw = (int)lround((double)req_w * vs);
    int nh = (int)lround((double)req_h * vs);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;

    bool req_x = ((ev->mask & XCB_CONFIG_WINDOW_X) != 0) && (ev->x != xs->x);
    bool req_y = ((ev->mask & XCB_CONFIG_WINDOW_Y) != 0) && (ev->y != xs->y);
    if (req_x || req_y) {
        int cand_x = nx;
        int cand_y = ny;
        xw_x11_to_layout_pos(view, ev->x, ev->y, &cand_x, &cand_y);
        if (xs->parent == NULL) {
            struct AgildoOutput *output = get_xwayland_output(view);
            struct wlr_box work = {0};
            if (output != NULL && output->wlr_output != NULL &&
                output->wlr_output->scale > 1.01f &&
                get_output_work_area(output, &work, NULL)) {
                int work_right = work.x + work.width;
                int work_bottom = work.y + work.height;
                bool out_bounds =
                    (req_x && (cand_x < work.x || cand_x >= work_right ||
                               (nw <= work.width && cand_x + nw > work_right))) ||
                    (req_y && (cand_y < work.y || cand_y >= work_bottom ||
                               (nh <= work.height && cand_y + nh > work_bottom)));
                if (out_bounds) {
                    int px_phys = cand_x;
                    int py_phys = cand_y;
                    xw_phys_x11_to_layout_pos(view, ev->x, ev->y, &px_phys, &py_phys);
                    if (req_x) cand_x = px_phys;
                    if (req_y) cand_y = py_phys;
                }
            }
        }
        if (req_x) nx = cand_x;
        if (req_y) ny = cand_y;
    }

    clamp_xwayland_position(view, nw, nh, &nx, &ny, true);
    if (view->scene_tree != NULL) {
        wlr_scene_node_set_position(&view->scene_tree->node, nx, ny);
    }
    int out_x11_x = ev->x;
    int out_x11_y = ev->y;
    xw_layout_to_x11_pos(view, nx, ny, &out_x11_x, &out_x11_y);
    wlr_xwayland_surface_configure(
        xs, (int16_t)out_x11_x, (int16_t)out_x11_y, req_w, req_h
    );
    update_dock_occlusion(view->server);
    if (view->server->cursor != NULL &&
        view->server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH) {
        process_cursor_motion(view->server, (uint32_t)monotonic_ms_now());
    }
}

static void xwayland_request_move(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, request_move);
    (void)data;
    begin_interactive_xwayland(view, AGILDO_CURSOR_MOVE, 0, false);
}

static void xwayland_request_resize(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, request_resize);
    struct wlr_xwayland_resize_event *ev = data;
    begin_interactive_xwayland(view, AGILDO_CURSOR_RESIZE, ev ? ev->edges : 0, false);
}

static void xwayland_request_maximize(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, request_maximize);
    (void)data;
    if (view == NULL || view->xsurface == NULL) {
        return;
    }
    bool max = view->xsurface->maximized_horz || view->xsurface->maximized_vert;
    set_xwayland_maximized(view, max);
}

static void xwayland_request_fullscreen(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, request_fullscreen);
    (void)data;
    if (view == NULL || view->xsurface == NULL) {
        return;
    }
    set_xwayland_fullscreen(view, view->xsurface->fullscreen);
}

static void xwayland_request_minimize(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, request_minimize);
    struct wlr_xwayland_minimize_event *ev = data;
    if (view == NULL || ev == NULL) {
        return;
    }
    if (!view->mapped) {
        view->minimized = ev->minimize;
        if (view->xsurface != NULL) {
            wlr_xwayland_surface_set_minimized(view->xsurface, ev->minimize);
        }
        return;
    }
    set_xwayland_minimized(view, ev->minimize);
}

static void xwayland_request_activate(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, request_activate);
    (void)data;
    if (view == NULL || !view->mapped) {
        return;
    }
    if (view->minimized) {
        set_xwayland_minimized(view, false);
    } else {
        trigger_dock_switch_animation(view->server, NULL, view);
    }
}

static void xwayland_set_title(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, set_title);
    (void)data;
    if (view == NULL || view->xsurface == NULL) {
        return;
    }
    if (view->foreign_handle != NULL && view->xsurface->title != NULL) {
        wlr_foreign_toplevel_handle_v1_set_title(view->foreign_handle, view->xsurface->title);
    }
    if (view->mapped && resolve_xwayland_scale_percent(view) != view->scale_percent) {
        apply_xwayland_scale_for_view(view, true);
    }
    if (view->server != NULL && view->server->focused_xwayland == view) {
        broadcast_focused_toplevel(view->server);
    }
}

static void xwayland_set_class(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, set_class);
    (void)data;
    if (view == NULL || view->xsurface == NULL) {
        return;
    }
    const char *app_id = xwayland_effective_app_id(view->xsurface);
    if (view->foreign_handle != NULL && app_id[0] != '\0') {
        wlr_foreign_toplevel_handle_v1_set_app_id(view->foreign_handle, app_id);
    }
    if (view->mapped && resolve_xwayland_scale_percent(view) != view->scale_percent) {
        apply_xwayland_scale_for_view(view, true);
    }
    if (view->server != NULL && view->server->focused_xwayland == view) {
        broadcast_focused_toplevel(view->server);
    }
    if (view->mapped && !view->override_redirect && view->thumb_pixels != NULL &&
        view->server != NULL && has_agildo_shell_v2_client(view->server)) {
        broadcast_xwayland_thumbnail(view);
    }
}

static void xwayland_request_skip_taskbar(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view =
        wl_container_of(listener, view, request_skip_taskbar);
    (void)data;
    if (view == NULL || view->xsurface == NULL) {
        return;
    }
    wlr_xwayland_surface_set_skip_taskbar(view->xsurface, view->xsurface->skip_taskbar);
    sync_xwayland_foreign_handle(view);
}

static void xwayland_set_parent(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, set_parent);
    (void)data;
    sync_xwayland_foreign_parent(view);
}

static void xwayland_set_window_type(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, set_window_type);
    (void)data;
    sync_xwayland_foreign_handle(view);
}

static void xwayland_set_override_redirect(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, set_override_redirect);
    (void)data;
    if (view == NULL || view->xsurface == NULL || view->server == NULL) {
        return;
    }
    view->override_redirect = view->xsurface->override_redirect;
    if (!view->mapped || view->scene_tree == NULL) {
        return;
    }
    struct wlr_scene_tree *target = view->override_redirect
        ? view->server->xwayland_or_tree
        : (view->fullscreen ? view->server->fullscreen_tree : view->server->windows_tree);
    if (target != NULL && view->scene_tree->node.parent != target) {
        wlr_scene_node_reparent(&view->scene_tree->node, target);
    }
    sync_xwayland_foreign_handle(view);
}

static void xwayland_set_geometry(struct wl_listener *listener, void *data) {
    struct AgildoXwaylandView *view = wl_container_of(listener, view, set_geometry);
    (void)data;
    if (view == NULL || !view->mapped || view->xsurface == NULL || view->scene_tree == NULL) {
        return;
    }
    if (view->override_redirect) {
        int lx = view->xsurface->x;
        int ly = view->xsurface->y;
        xw_x11_to_layout_pos(view, view->xsurface->x, view->xsurface->y, &lx, &ly);
        wlr_scene_node_set_position(&view->scene_tree->node, lx, ly);
        apply_xwayland_scene_scale(view);
        update_dock_occlusion(view->server);
    } else if (!view->fullscreen && !view->maximized && view != view->server->grabbed_xwayland) {
        int lx = view->xsurface->x;
        int ly = view->xsurface->y;
        xw_x11_to_layout_pos(view, view->xsurface->x, view->xsurface->y, &lx, &ly);
        int lw = 100;
        int lh = 100;
        get_xwayland_layout_size(view, &lw, &lh);
        bool clamped = clamp_xwayland_position(view, lw, lh, &lx, &ly, true);
        wlr_scene_node_set_position(&view->scene_tree->node, lx, ly);
        apply_xwayland_scene_scale(view);
        if (clamped) {
            int x11_x = lx;
            int x11_y = ly;
            xw_layout_to_x11_pos(view, lx, ly, &x11_x, &x11_y);
            if (x11_x != view->xsurface->x || x11_y != view->xsurface->y) {
                wlr_xwayland_surface_configure(
                    view->xsurface,
                    (int16_t)x11_x,
                    (int16_t)x11_y,
                    view->xsurface->width,
                    view->xsurface->height
                );
            }
        }
        update_dock_occlusion(view->server);
        if (view->server->cursor != NULL &&
            view->server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH) {
            process_cursor_motion(view->server, (uint32_t)monotonic_ms_now());
        }
    }
}

void server_new_xwayland_surface(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, new_xwayland_surface);
    struct wlr_xwayland_surface *xsurface = data;
    if (server == NULL || server->destroying || xsurface == NULL) {
        return;
    }

    struct AgildoXwaylandView *view = calloc(1, sizeof(*view));
    if (view == NULL) {
        return;
    }
    view->server = server;
    view->xsurface = xsurface;
    view->override_redirect = xsurface->override_redirect;
    view->visual_scale = 1.0f;
    wl_list_init(&view->scale_commit.link);
    xsurface->data = view;

    view->associate.notify = xwayland_associate;
    wl_signal_add(&xsurface->events.associate, &view->associate);

    view->dissociate.notify = xwayland_dissociate;
    wl_signal_add(&xsurface->events.dissociate, &view->dissociate);

    view->destroy.notify = xwayland_destroy;
    wl_signal_add(&xsurface->events.destroy, &view->destroy);

    view->request_configure.notify = xwayland_request_configure;
    wl_signal_add(&xsurface->events.request_configure, &view->request_configure);

    view->request_move.notify = xwayland_request_move;
    wl_signal_add(&xsurface->events.request_move, &view->request_move);

    view->request_resize.notify = xwayland_request_resize;
    wl_signal_add(&xsurface->events.request_resize, &view->request_resize);

    view->request_maximize.notify = xwayland_request_maximize;
    wl_signal_add(&xsurface->events.request_maximize, &view->request_maximize);

    view->request_fullscreen.notify = xwayland_request_fullscreen;
    wl_signal_add(&xsurface->events.request_fullscreen, &view->request_fullscreen);

    view->request_minimize.notify = xwayland_request_minimize;
    wl_signal_add(&xsurface->events.request_minimize, &view->request_minimize);

    view->request_activate.notify = xwayland_request_activate;
    wl_signal_add(&xsurface->events.request_activate, &view->request_activate);

    view->request_skip_taskbar.notify = xwayland_request_skip_taskbar;
    wl_signal_add(&xsurface->events.request_skip_taskbar, &view->request_skip_taskbar);

    view->set_title.notify = xwayland_set_title;
    wl_signal_add(&xsurface->events.set_title, &view->set_title);

    view->set_class.notify = xwayland_set_class;
    wl_signal_add(&xsurface->events.set_class, &view->set_class);

    view->set_parent.notify = xwayland_set_parent;
    wl_signal_add(&xsurface->events.set_parent, &view->set_parent);

    view->set_window_type.notify = xwayland_set_window_type;
    wl_signal_add(&xsurface->events.set_window_type, &view->set_window_type);

    view->set_override_redirect.notify = xwayland_set_override_redirect;
    wl_signal_add(&xsurface->events.set_override_redirect, &view->set_override_redirect);

    view->set_geometry.notify = xwayland_set_geometry;
    wl_signal_add(&xsurface->events.set_geometry, &view->set_geometry);
    if (xsurface->surface != NULL) {
        xwayland_associate(&view->associate, NULL);
    }
}
