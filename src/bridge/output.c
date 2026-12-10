#include "wlr_internal.h"

static void destroy_xdg_output_clients_for_output(
    struct AgildoServer *server,
    struct wlr_output *wlr_output
);

void schedule_output_frames(struct AgildoServer *server) {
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

const struct wlr_buffer_impl pixel_buffer_impl = {
    .destroy = pixel_buffer_destroy,
    .begin_data_ptr_access = pixel_buffer_begin_data_ptr_access,
    .end_data_ptr_access = pixel_buffer_end_data_ptr_access,
};

struct wlr_buffer *load_wallpaper_buffer(const char *path) {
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

void update_output_wallpaper(struct AgildoOutput *output) {
    if (output == NULL || output->server == NULL ||
        output->server->destroying || output->server->bg_tree == NULL) {
        return;
    }

    if (output->server->wallpaper_buffer == NULL) {
        if (output->bg_rect != NULL) {
            wlr_scene_node_set_enabled(&output->bg_rect->node, true);
        }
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
    } else {
        wlr_scene_buffer_set_buffer(
            output->bg_wallpaper, output->server->wallpaper_buffer
        );
    }

    if (output->bg_rect != NULL) {
        wlr_scene_node_place_above(
            &output->bg_wallpaper->node, &output->bg_rect->node
        );
        wlr_scene_node_set_enabled(&output->bg_rect->node, false);
    }
    wlr_scene_node_set_enabled(&output->bg_wallpaper->node, true);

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

    clamp_fbox_to_dims(&src_box, buf_w, buf_h);
    wlr_scene_buffer_set_source_box(output->bg_wallpaper, &src_box);
    wlr_scene_buffer_set_dest_size(output->bg_wallpaper, eff_w, eff_h);
    wlr_scene_node_set_position(&output->bg_wallpaper->node, out_box.x, out_box.y);
    mark_backdrop_dirty(output->server);

    wlr_log(
        WLR_DEBUG,
        "[agildo:wallpaper] output=%s scale=%.2f dst=(%d,%d %dx%d) src=(%.1f,%.1f %.1fx%.1f)",
        output->wlr_output->name ? output->wlr_output->name : "",
        output->wlr_output->scale,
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

void update_output_manager_config(struct AgildoServer *server) {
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
    update_xdg_outputs(server);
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
        struct AgildoOutput *primary = get_primary_output(server);
        if (primary != NULL && primary->wlr_output != NULL && primary->wlr_output->scale > 0.0f) {
            server->output_scale = primary->wlr_output->scale;
            server->current_scale_percent = clamp_scale_percent_u32(
                (uint32_t)lroundf(primary->wlr_output->scale * 100.0f)
            );
        }
        reposition_visible_toplevels_for_work_area(server);
        update_dock_occlusion(server);
        update_output_manager_config(server);
        update_xwayland_workarea(server);
        reapply_all_xwayland_scales(server);
    }

    if (ok) {
        wlr_output_configuration_v1_send_succeeded(config);
    } else {
        wlr_output_configuration_v1_send_failed(config);
    }
    wlr_output_configuration_v1_destroy(config);
}

void handle_output_manager_apply(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, output_manager_apply);
    apply_or_test_output_config(server, data, true);
}

void handle_output_manager_test(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, output_manager_test);
    apply_or_test_output_config(server, data, false);
}

void handle_output_layout_change(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, output_layout_change);
    if (!server->destroying) {
        struct AgildoOutput *output = NULL;
        wl_list_for_each(output, &server->outputs, link) {
            struct wlr_box out_box = {0};
            wlr_output_layout_get_box(server->output_layout, output->wlr_output, &out_box);
            if (output->bg_rect != NULL) {
                wlr_scene_node_set_position(&output->bg_rect->node, out_box.x, out_box.y);
            }
            update_output_wallpaper(output);
        }
    }
    update_output_manager_config(server);
    update_xwayland_workarea(server);
}

struct AgildoFrameDoneCtx {
    struct timespec now;
};

static void send_surface_frame_done_cb(
    struct wlr_surface *surface,
    int sx,
    int sy,
    void *data
) {
    (void)sx;
    (void)sy;
    const struct AgildoFrameDoneCtx *ctx = data;
    if (surface != NULL) {
        wlr_surface_send_frame_done(surface, &ctx->now);
    }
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

    struct wlr_surface *scanout_surf = find_active_fullscreen_scanout_surface(output);
    bool scanout_active = (scanout_surf != NULL);
    bool want_tearing = false;
    if (scanout_surf != NULL && output->server->tearing_control_mgr != NULL) {
        want_tearing = (wlr_tearing_control_manager_v1_surface_hint_from_surface(
            output->server->tearing_control_mgr,
            scanout_surf
        ) == WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC);
    }

    if (!scanout_active) {
        update_output_blur_regions(output);
    }

    if (scanout_active != output->direct_scanout_active) {
        output->direct_scanout_active = scanout_active;
        wlr_log(
            WLR_DEBUG,
            "[agildo:scanout] output=%s fullscreen_direct=%d tearing=%d",
            (output->wlr_output != NULL && output->wlr_output->name != NULL)
                ? output->wlr_output->name : "",
            scanout_active ? 1 : 0,
            want_tearing ? 1 : 0
        );
    }

    if (want_tearing) {
        struct wlr_output_state pending;
        wlr_output_state_init(&pending);
        if (wlr_scene_output_build_state(scene_output, &pending, NULL)) {
            pending.tearing_page_flip = true;
            if (!wlr_output_test_state(output->wlr_output, &pending)) {
                pending.tearing_page_flip = false;
            }
            wlr_output_commit_state(output->wlr_output, &pending);
        } else {
            wlr_scene_output_commit(scene_output, NULL);
        }
        wlr_output_state_finish(&pending);
    } else {
        wlr_scene_output_commit(scene_output, NULL);
    }

    clock_gettime(CLOCK_MONOTONIC, &now);
    wlr_scene_output_send_frame_done(scene_output, &now);
    if (output->server != NULL && output->server->xw_cursor_surface != NULL) {
        wlr_surface_send_frame_done(output->server->xw_cursor_surface, &now);
    }

    struct AgildoFrameDoneCtx fctx = {.now = now};
    struct AgildoMorphAnim *manim = NULL;
    wl_list_for_each(manim, &output->server->morph_anims, link) {
        if (manim->state == AGILDO_MORPH_WAITING_COMMIT &&
            manim->toplevel != NULL &&
            manim->toplevel->xdg_toplevel != NULL &&
            manim->toplevel->xdg_toplevel->base != NULL &&
            get_toplevel_output(manim->toplevel) == output) {
            wlr_xdg_surface_for_each_surface(
                manim->toplevel->xdg_toplevel->base,
                send_surface_frame_done_cb,
                &fctx
            );
        }
    }

    if (has_active_thumbnail_client(output->server) &&
        output->server->dock_reveal.state != AGILDO_TOPBAR_HIDDEN) {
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
                wlr_xdg_surface_for_each_surface(
                    min_t->xdg_toplevel->base,
                    send_surface_frame_done_cb,
                    &fctx
                );
            }
        }

        struct AgildoXwaylandView *min_xv = NULL;
        wl_list_for_each(min_xv, &output->server->xwayland_views, link) {
            if (min_xv->mapped && min_xv->minimized && !min_xv->override_redirect &&
                min_xv->anim_kind == AGILDO_ANIM_NONE &&
                min_xv->xsurface != NULL && min_xv->xsurface->surface != NULL &&
                get_xwayland_output(min_xv) == output &&
                (min_xv->last_min_frame_done_ms == 0 ||
                 (now_ms - min_xv->last_min_frame_done_ms) >= 350ULL)) {
                min_xv->last_min_frame_done_ms = now_ms;
                wlr_surface_for_each_surface(
                    min_xv->xsurface->surface,
                    send_surface_frame_done_cb,
                    &fctx
                );
            }
        }
    }

    if (animating || !wl_list_empty(&output->server->switch_anims)) {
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
    destroy_xdg_output_clients_for_output(server, output->wlr_output);

    for (size_t i = 0; i < AGILDO_LAYER_COUNT; ++i) {
        struct AgildoLayerSurface *layer = NULL;
        struct AgildoLayerSurface *tmp = NULL;
        wl_list_for_each_safe(layer, tmp, &output->layers[i], link) {
            layer->output = NULL;
            wlr_layer_surface_v1_destroy(layer->layer_surface);
        }
    }

    if (server->topbar_reveal.output == output) {
        reset_topbar_reveal(server, "output_destroy");
    }
    if (server->dock_reveal.output == output) {
        reset_dock_reveal(server, "output_destroy");
    }
    struct AgildoMorphAnim *manim = NULL;
    wl_list_for_each(manim, &server->morph_anims, link) {
        if (manim->output == output) {
            manim->output = NULL;
            manim->slide_topbar = false;
            manim->topbar = NULL;
            manim->slide_dock = false;
            manim->dock = NULL;
        }
    }
    destroy_output_blur_resources(output);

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

void server_new_output(struct wl_listener *listener, void *data) {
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
    } else if (wlr_output_is_headless(wlr_output)) {
        const char *hs_env = getenv("AGILDO_HEADLESS_SIZE");
        int hw = 0;
        int hh = 0;
        if (hs_env != NULL && sscanf(hs_env, "%dx%d", &hw, &hh) == 2 &&
            hw >= 320 && hw <= 7680 && hh >= 240 && hh <= 4320) {
            wlr_output_state_set_custom_mode(&state, hw, hh, 0);
        }
    }

    float target_scale = server->has_saved_scale_percent
        ? ((float)server->saved_scale_percent / 100.0f)
        : server->output_scale;
    if (target_scale <= 0.0f) {
        const char *scale_env = getenv("AGILDO_SCALE");
        if (scale_env != NULL && scale_env[0] != '\0') {
            target_scale = strtof(scale_env, NULL);
        }
    }
    if (target_scale < 0.5f || target_scale > 4.0f) {
        target_scale = 1.0f;
    }
    if (target_scale >= 0.5f && target_scale <= 4.0f) {
        wlr_output_state_set_scale(&state, target_scale);
    }

    if (!wlr_output_commit_state(wlr_output, &state)) {
        wlr_log(WLR_ERROR, "Falha em wlr_output_commit_state para %s", wlr_output->name);
    }
    wlr_output_state_finish(&state);

    uint32_t committed_pct = clamp_scale_percent_u32(
        (uint32_t)lroundf((wlr_output->scale > 0.0f ? wlr_output->scale : 1.0f) * 100.0f)
    );
    server->current_scale_percent = committed_pct;

    wlr_log(
        WLR_INFO,
        "[agildo:scale] output=%s scale=%.2f (%u%%)",
        wlr_output->name ? wlr_output->name : "",
        wlr_output->scale,
        server->current_scale_percent
    );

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

    struct wlr_output_layout_output *l_output =
        wlr_output_layout_add_auto(server->output_layout, wlr_output);
    struct wlr_scene_output *scene_output =
        wlr_scene_output_create(server->scene, wlr_output);
    if (l_output != NULL && scene_output != NULL) {
        wlr_scene_output_layout_add_output(server->scene_layout, l_output, scene_output);
    }

    if (output->bg_rect != NULL && l_output != NULL) {
        wlr_scene_node_set_position(&output->bg_rect->node, l_output->x, l_output->y);
    }
    update_output_wallpaper(output);
    if (server->cursor_mgr != NULL) {
        wlr_xcursor_manager_load(
            server->cursor_mgr, wlr_output->scale > 0.0f ? wlr_output->scale : 1.0f
        );
    }
    if (wl_list_length(&server->outputs) == 1) {
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
        if (eff_w > 0 && eff_h > 0 && l_output != NULL) {
            wlr_cursor_warp(
                server->cursor, NULL, l_output->x + eff_w * 0.5, l_output->y + eff_h * 0.5
            );
        }
    }

    get_output_full_box(output, &output->usable_area);
    arrange_layers(output);
    update_output_manager_config(server);
}

static void handle_xdg_output_resource_destroy(struct wl_resource *resource) {
    struct AgildoXdgOutputClient *entry = wl_resource_get_user_data(resource);
    if (entry == NULL) {
        return;
    }
    if (entry->output_resource != NULL) {
        wl_list_remove(&entry->output_resource_destroy.link);
        entry->output_resource = NULL;
    }
    wl_list_remove(&entry->link);
    free(entry);
}

static void handle_xdg_output_target_destroy(struct wl_listener *listener, void *data) {
    struct AgildoXdgOutputClient *entry =
        wl_container_of(listener, entry, output_resource_destroy);
    (void)data;
    wl_list_remove(&entry->output_resource_destroy.link);
    entry->output_resource = NULL;
    entry->wlr_output = NULL;
}

static void xdg_output_v1_handle_destroy(
    struct wl_client *client,
    struct wl_resource *resource
) {
    (void)client;
    wl_resource_destroy(resource);
}

static const struct zxdg_output_v1_interface xdg_output_v1_impl = {
    .destroy = xdg_output_v1_handle_destroy,
};

static void send_xdg_output_state_to_client(
    struct AgildoXdgOutputClient *entry,
    bool send_static
) {
    if (entry == NULL || entry->server == NULL || entry->server->destroying ||
        entry->resource == NULL || entry->wlr_output == NULL ||
        !entry->wlr_output->enabled) {
        return;
    }
    struct wlr_box box = {0};
    wlr_output_layout_get_box(entry->server->output_layout, entry->wlr_output, &box);
    if (wlr_box_empty(&box)) {
        return;
    }
    bool for_xwayland = is_client_xwayland(
        entry->server, wl_resource_get_client(entry->resource)
    );
    int32_t lx = box.x;
    int32_t ly = box.y;
    int32_t lw = box.width;
    int32_t lh = box.height;
    if (for_xwayland) {
        float out_scale = entry->wlr_output->scale > 0.0f
            ? entry->wlr_output->scale
            : 1.0f;
        int phys_w = 0;
        int phys_h = 0;
        wlr_output_transformed_resolution(entry->wlr_output, &phys_w, &phys_h);
        lx = (int32_t)lround((double)box.x * (double)out_scale);
        ly = (int32_t)lround((double)box.y * (double)out_scale);
        lw = phys_w > 0 ? phys_w : (int32_t)lround((double)box.width * (double)out_scale);
        lh = phys_h > 0 ? phys_h : (int32_t)lround((double)box.height * (double)out_scale);
    }
    zxdg_output_v1_send_logical_position(entry->resource, lx, ly);
    zxdg_output_v1_send_logical_size(entry->resource, lw, lh);
    uint32_t ver = wl_resource_get_version(entry->resource);
    if (send_static) {
        if (ver >= ZXDG_OUTPUT_V1_NAME_SINCE_VERSION && entry->wlr_output->name != NULL) {
            zxdg_output_v1_send_name(entry->resource, entry->wlr_output->name);
        }
        if (ver >= ZXDG_OUTPUT_V1_DESCRIPTION_SINCE_VERSION &&
            entry->wlr_output->description != NULL) {
            zxdg_output_v1_send_description(entry->resource, entry->wlr_output->description);
        }
    }
    if (ver < 3u) {
        zxdg_output_v1_send_done(entry->resource);
    } else {
        wlr_output_schedule_done(entry->wlr_output);
    }
}

void update_xdg_outputs(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoXdgOutputClient *entry = NULL;
    wl_list_for_each(entry, &server->xdg_output_clients, link) {
        send_xdg_output_state_to_client(entry, false);
    }
}

static void destroy_xdg_output_clients_for_output(
    struct AgildoServer *server,
    struct wlr_output *wlr_output
) {
    if (server == NULL || wlr_output == NULL) {
        return;
    }
    struct AgildoXdgOutputClient *entry = NULL;
    wl_list_for_each(entry, &server->xdg_output_clients, link) {
        if (entry->wlr_output == wlr_output) {
            entry->wlr_output = NULL;
        }
    }
}

static void xdg_output_manager_destroy_req(
    struct wl_client *client,
    struct wl_resource *resource
) {
    (void)client;
    wl_resource_destroy(resource);
}

static void xdg_output_manager_get_xdg_output(
    struct wl_client *client,
    struct wl_resource *resource,
    uint32_t id,
    struct wl_resource *output_resource
) {
    struct AgildoServer *server = wl_resource_get_user_data(resource);
    if (server == NULL) {
        wl_resource_post_no_memory(resource);
        return;
    }
    struct AgildoXdgOutputClient *entry = calloc(1, sizeof(*entry));
    if (entry == NULL) {
        wl_resource_post_no_memory(resource);
        return;
    }
    uint32_t ver = wl_resource_get_version(resource);
    struct wl_resource *xdg_res =
        wl_resource_create(client, &zxdg_output_v1_interface, ver, id);
    if (xdg_res == NULL) {
        free(entry);
        wl_resource_post_no_memory(resource);
        return;
    }
    entry->server = server;
    entry->resource = xdg_res;
    entry->output_resource = output_resource;
    entry->wlr_output = wlr_output_from_resource(output_resource);
    if (output_resource != NULL) {
        entry->output_resource_destroy.notify = handle_xdg_output_target_destroy;
        wl_resource_add_destroy_listener(output_resource, &entry->output_resource_destroy);
    }
    wl_list_insert(&server->xdg_output_clients, &entry->link);
    wl_resource_set_implementation(
        xdg_res, &xdg_output_v1_impl, entry, handle_xdg_output_resource_destroy
    );
    send_xdg_output_state_to_client(entry, true);
}

static const struct zxdg_output_manager_v1_interface xdg_output_manager_impl = {
    .destroy = xdg_output_manager_destroy_req,
    .get_xdg_output = xdg_output_manager_get_xdg_output,
};

void bind_xdg_output_manager(
    struct wl_client *client,
    void *data,
    uint32_t version,
    uint32_t id
) {
    struct AgildoServer *server = data;
    struct wl_resource *resource =
        wl_resource_create(client, &zxdg_output_manager_v1_interface, version, id);
    if (resource == NULL) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &xdg_output_manager_impl, server, NULL);
}
