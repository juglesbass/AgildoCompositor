#include "wlr_internal.h"

void clamp_fbox_to_dims(
    struct wlr_fbox *box,
    double max_w,
    double max_h
) {
    if (box == NULL) {
        return;
    }
    if (max_w <= 0.0 || max_h <= 0.0) {
        box->x = 0.0;
        box->y = 0.0;
        box->width = 0.0;
        box->height = 0.0;
        return;
    }
    if (box->x < 0.0) {
        box->width += box->x;
        box->x = 0.0;
    }
    if (box->y < 0.0) {
        box->height += box->y;
        box->y = 0.0;
    }
    if (box->x > max_w) {
        box->x = max_w;
    }
    if (box->y > max_h) {
        box->y = max_h;
    }
    if (box->width < 0.0) {
        box->width = 0.0;
    }
    if (box->height < 0.0) {
        box->height = 0.0;
    }
    if (box->x + box->width > max_w) {
        box->width = max_w - box->x;
    }
    if (box->y + box->height > max_h) {
        box->height = max_h - box->y;
    }
    if (box->width < 0.0) {
        box->width = 0.0;
    }
    if (box->height < 0.0) {
        box->height = 0.0;
    }
    int ix = (int)floor(box->x);
    int iy = (int)floor(box->y);
    int ex = (int)ceil(box->x + box->width);
    int ey = (int)ceil(box->y + box->height);
    if (ex > (int)max_w) {
        box->width = (double)((int)max_w - ix);
        if (box->width < 0.0) {
            box->width = 0.0;
        }
    }
    if (ey > (int)max_h) {
        box->height = (double)((int)max_h - iy);
        if (box->height < 0.0) {
            box->height = 0.0;
        }
    }
}

double agildo_clamp01(double v) {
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

static void cancel_anim_tree_resources(
    struct AgildoServer *server,
    struct wlr_scene_tree **tree_io,
    struct wlr_scene_buffer *slices[AGILDO_GENIE_SLICES],
    struct wlr_scene_rect **fallback_rect_io,
    struct wlr_buffer **buffer_io
) {
    if (tree_io != NULL && *tree_io != NULL) {
        if (server != NULL && server->scene != NULL && !server->destroying) {
            wlr_scene_node_destroy(&(*tree_io)->node);
        }
        *tree_io = NULL;
    }
    if (fallback_rect_io != NULL) {
        *fallback_rect_io = NULL;
    }
    if (slices != NULL) {
        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            slices[i] = NULL;
        }
    }
    if (buffer_io != NULL && *buffer_io != NULL) {
        wlr_buffer_unlock(*buffer_io);
        *buffer_io = NULL;
    }
}

void cancel_toplevel_animation(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL) {
        return;
    }
    cancel_anim_tree_resources(
        toplevel->server,
        &toplevel->anim_tree,
        toplevel->anim_slices,
        &toplevel->anim_fallback_rect,
        &toplevel->anim_buffer
    );
    toplevel->anim_kind = AGILDO_ANIM_NONE;
    toplevel->anim_clock_started = false;
    toplevel->anim_start_progress = 0.0;
    toplevel->anim_last_progress = 0.0;
}

void cancel_xwayland_animation(struct AgildoXwaylandView *view) {
    if (view == NULL) {
        return;
    }
    cancel_anim_tree_resources(
        view->server,
        &view->anim_tree,
        view->anim_slices,
        &view->anim_fallback_rect,
        &view->anim_buffer
    );
    view->anim_kind = AGILDO_ANIM_NONE;
    view->anim_clock_started = false;
    view->anim_start_progress = 0.0;
    view->anim_last_progress = 0.0;
}

struct AgildoBestSurfaceCtx {
    struct wlr_surface *root_surface;
    struct wlr_surface *best_surface;
    int best_tier;
    uint64_t best_area;
};

static void pick_best_buffered_surface_fallback(
    struct wlr_surface *surface,
    int sx,
    int sy,
    void *data
) {
    (void)sx;
    (void)sy;
    struct AgildoBestSurfaceCtx *ctx = data;
    if (surface == NULL || surface->buffer == NULL) {
        return;
    }
    int bw = surface->buffer->base.width;
    int bh = surface->buffer->base.height;
    if (bw <= 0 || bh <= 0 || (bw <= 1 && bh <= 1)) {
        return;
    }

    bool is_child = (surface != ctx->root_surface);
    bool has_opaque = wlr_buffer_is_opaque(&surface->buffer->base) ||
        pixman_region32_not_empty(&surface->current.opaque);
    int tier = (is_child ? 2 : 0) + (has_opaque ? 1 : 0);
    uint64_t area = (uint64_t)bw * (uint64_t)bh;

    if (tier > ctx->best_tier || (tier == ctx->best_tier && area > ctx->best_area)) {
        ctx->best_tier = tier;
        ctx->best_area = area;
        ctx->best_surface = surface;
    }
}

static struct wlr_surface *find_best_toplevel_surface_fallback(
    struct AgildoToplevel *toplevel
) {
    if (toplevel == NULL || toplevel->xdg_toplevel == NULL ||
        toplevel->xdg_toplevel->base == NULL ||
        toplevel->xdg_toplevel->base->surface == NULL) {
        return NULL;
    }
    struct wlr_surface *root = toplevel->xdg_toplevel->base->surface;
    struct AgildoBestSurfaceCtx ctx = {
        .root_surface = root,
        .best_surface = NULL,
        .best_tier = -1,
        .best_area = 0,
    };
    wlr_xdg_surface_for_each_surface(
        toplevel->xdg_toplevel->base, pick_best_buffered_surface_fallback, &ctx
    );
    if (ctx.best_surface != NULL) {
        return ctx.best_surface;
    }
    return (root != NULL && root->buffer != NULL) ? root : NULL;
}

struct AgildoRenderCountCtx {
    int count;
};

static void count_renderable_surface(
    struct wlr_surface *surface,
    int sx,
    int sy,
    void *data
) {
    (void)sx;
    (void)sy;
    struct AgildoRenderCountCtx *ctx = data;
    if (surface == NULL || surface->current.width <= 0 || surface->current.height <= 0) {
        return;
    }
    if (wlr_surface_get_texture(surface) != NULL) {
        ctx->count++;
    }
}

struct AgildoCompositeCtx {
    struct wlr_render_pass *pass;
    struct wlr_box geo;
    double eff_scale;
    int px_w;
    int px_h;
    int surface_count;
};

static void render_surface_into_snapshot(
    struct wlr_surface *surface,
    int sx,
    int sy,
    void *data
) {
    struct AgildoCompositeCtx *ctx = data;
    if (surface == NULL || surface->current.width <= 0 || surface->current.height <= 0) {
        return;
    }
    struct wlr_texture *tex = wlr_surface_get_texture(surface);
    if (tex == NULL) {
        return;
    }

    double lx = (double)(sx - ctx->geo.x) * ctx->eff_scale;
    double ly = (double)(sy - ctx->geo.y) * ctx->eff_scale;
    int x0 = (int)round(lx);
    int y0 = (int)round(ly);
    int x1 = (int)round(lx + (double)surface->current.width * ctx->eff_scale);
    int y1 = (int)round(ly + (double)surface->current.height * ctx->eff_scale);
    struct wlr_box dst_box = {
        .x = x0,
        .y = y0,
        .width = x1 - x0,
        .height = y1 - y0,
    };
    if (dst_box.width <= 0 || dst_box.height <= 0) {
        return;
    }
    if (dst_box.x + dst_box.width <= 0 || dst_box.y + dst_box.height <= 0 ||
        dst_box.x >= ctx->px_w || dst_box.y >= ctx->px_h) {
        return;
    }

    struct wlr_fbox src_box = {0};
    wlr_surface_get_buffer_source_box(surface, &src_box);
    clamp_fbox_to_dims(&src_box, (double)tex->width, (double)tex->height);
    if (src_box.width <= 0.0 || src_box.height <= 0.0) {
        return;
    }

    wlr_render_pass_add_texture(
        ctx->pass,
        &(struct wlr_render_texture_options){
            .texture = tex,
            .src_box = src_box,
            .dst_box = dst_box,
            .transform = wlr_output_transform_invert(surface->current.transform),
            .filter_mode = WLR_SCALE_FILTER_BILINEAR,
            .blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
        }
    );
    ctx->surface_count++;
}

static bool alloc_offscreen_render_target(
    struct AgildoServer *server,
    int px_w,
    int px_h,
    struct wlr_buffer **out_buffer,
    struct wlr_render_pass **out_pass
) {
    *out_buffer = NULL;
    *out_pass = NULL;
    if (server == NULL || server->renderer == NULL || server->allocator == NULL ||
        px_w <= 0 || px_h <= 0) {
        return false;
    }

    const struct wlr_drm_format_set *tex_formats = wlr_renderer_get_texture_formats(
        server->renderer, server->allocator->buffer_caps
    );

    uint64_t fallback_mods[2] = {DRM_FORMAT_MOD_LINEAR, DRM_FORMAT_MOD_INVALID};
    struct wlr_drm_format fallback_argb = {
        .format = DRM_FORMAT_ARGB8888,
        .len = 2,
        .capacity = 2,
        .modifiers = fallback_mods,
    };
    struct wlr_drm_format fallback_xrgb = {
        .format = DRM_FORMAT_XRGB8888,
        .len = 2,
        .capacity = 2,
        .modifiers = fallback_mods,
    };

    const struct wlr_drm_format *candidates[4] = {
        tex_formats != NULL ? wlr_drm_format_set_get(tex_formats, DRM_FORMAT_ARGB8888) : NULL,
        &fallback_argb,
        tex_formats != NULL ? wlr_drm_format_set_get(tex_formats, DRM_FORMAT_XRGB8888) : NULL,
        &fallback_xrgb,
    };

    for (size_t i = 0; i < 4; ++i) {
        if (candidates[i] == NULL) {
            continue;
        }
        struct wlr_buffer *buf =
            wlr_allocator_create_buffer(server->allocator, px_w, px_h, candidates[i]);
        if (buf == NULL) {
            continue;
        }
        struct wlr_render_pass *pass =
            wlr_renderer_begin_buffer_pass(server->renderer, buf, NULL);
        if (pass != NULL) {
            *out_buffer = buf;
            *out_pass = pass;
            return true;
        }
        wlr_buffer_drop(buf);
    }
    return false;
}

bool capture_toplevel_snapshot(
    struct AgildoToplevel *toplevel,
    int max_dim,
    struct AgildoToplevelSnapshot *out
) {
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (toplevel == NULL || toplevel->server == NULL || toplevel->xdg_toplevel == NULL ||
        toplevel->xdg_toplevel->base == NULL ||
        toplevel->xdg_toplevel->base->surface == NULL || out == NULL) {
        return false;
    }

    struct AgildoServer *server = toplevel->server;
    struct wlr_xdg_surface *xdg_surface = toplevel->xdg_toplevel->base;
    struct wlr_surface *root_surface = xdg_surface->surface;

    struct wlr_box geo = xdg_surface->geometry;
    if (geo.width <= 0 || geo.height <= 0) {
        geo = (struct wlr_box){
            .x = 0,
            .y = 0,
            .width = root_surface->current.width,
            .height = root_surface->current.height,
        };
    }
    if (geo.width <= 0 || geo.height <= 0) {
        return false;
    }

    int limit = max_dim > 0 ? max_dim : 2048;
    float scale = 1.0f;
    struct AgildoOutput *output = get_toplevel_output(toplevel);
    if (output != NULL && output->wlr_output != NULL && output->wlr_output->scale > 0.0f) {
        scale = output->wlr_output->scale;
    }

    double eff_scale = (double)scale;
    int px_w = (int)round((double)geo.width * eff_scale);
    int px_h = (int)round((double)geo.height * eff_scale);
    if (px_w > limit || px_h > limit) {
        int longest = px_w > px_h ? px_w : px_h;
        eff_scale *= (double)limit / (double)longest;
        px_w = (int)round((double)geo.width * eff_scale);
        px_h = (int)round((double)geo.height * eff_scale);
    }
    if (px_w < 1) px_w = 1;
    if (px_h < 1) px_h = 1;

    struct AgildoRenderCountCtx count_ctx = {0};
    wlr_xdg_surface_for_each_surface(xdg_surface, count_renderable_surface, &count_ctx);
    if (count_ctx.count > 0 && server->renderer != NULL && server->allocator != NULL) {
        struct wlr_buffer *offscreen = NULL;
        struct wlr_render_pass *pass = NULL;
        if (alloc_offscreen_render_target(server, px_w, px_h, &offscreen, &pass)) {
            struct wlr_render_color snap_bg = {0.0f, 0.0f, 0.0f, 0.0f};
            if (toplevel->backdrop != NULL) {
                snap_bg = (struct wlr_render_color){
                    .r = toplevel->backdrop->color[0],
                    .g = toplevel->backdrop->color[1],
                    .b = toplevel->backdrop->color[2],
                    .a = toplevel->backdrop->color[3],
                };
            }
            wlr_render_pass_add_rect(
                pass,
                &(struct wlr_render_rect_options){
                    .box = {0, 0, px_w, px_h},
                    .color = snap_bg,
                    .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
                }
            );
            struct AgildoCompositeCtx rctx = {
                .pass = pass,
                .geo = geo,
                .eff_scale = eff_scale,
                .px_w = px_w,
                .px_h = px_h,
                .surface_count = 0,
            };
            wlr_xdg_surface_for_each_surface(
                xdg_surface, render_surface_into_snapshot, &rctx
            );
            bool submitted = wlr_render_pass_submit(pass);
            if (submitted && rctx.surface_count > 0) {
                wlr_buffer_lock(offscreen);
                wlr_buffer_drop(offscreen);
                out->buffer = offscreen;
                out->src_box = (struct wlr_fbox){
                    .x = 0.0,
                    .y = 0.0,
                    .width = (double)px_w,
                    .height = (double)px_h,
                };
                out->transform = WL_OUTPUT_TRANSFORM_NORMAL;
                out->logical_width = geo.width;
                out->logical_height = geo.height;
                out->surface_count = rctx.surface_count;
                out->is_composite = true;
                out->is_opaque = false;
                return true;
            }
            wlr_buffer_drop(offscreen);
        }
    }

    struct wlr_surface *fallback = find_best_toplevel_surface_fallback(toplevel);
    if (fallback != NULL && fallback->buffer != NULL) {
        out->buffer = wlr_buffer_lock(&fallback->buffer->base);
        if (out->buffer != NULL) {
            struct wlr_fbox src_box = {0};
            wlr_surface_get_buffer_source_box(fallback, &src_box);
            if (src_box.width <= 0.0 || src_box.height <= 0.0) {
                src_box.x = 0.0;
                src_box.y = 0.0;
                src_box.width = (double)out->buffer->width;
                src_box.height = (double)out->buffer->height;
            }
            if (fallback == root_surface) {
                int surf_w = fallback->current.width;
                int surf_h = fallback->current.height;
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
            }
            out->src_box = src_box;
            clamp_fbox_to_dims(
                &out->src_box, (double)out->buffer->width, (double)out->buffer->height
            );
            out->transform = fallback->current.transform;
            out->logical_width = geo.width;
            out->logical_height = geo.height;
            out->surface_count = 1;
            out->is_composite = false;
            out->is_opaque = wlr_buffer_is_opaque(&fallback->buffer->base);
            return true;
        }
    }

    return false;
}

static bool capture_xwayland_snapshot(
    struct AgildoXwaylandView *view,
    int max_dim,
    struct AgildoToplevelSnapshot *out
) {
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (view == NULL || view->server == NULL || view->xsurface == NULL ||
        view->xsurface->surface == NULL || out == NULL) {
        return false;
    }

    struct AgildoServer *server = view->server;
    struct wlr_xwayland_surface *xs = view->xsurface;
    struct wlr_surface *root_surface = xs->surface;

    int geo_w = root_surface->current.width > 0 ? root_surface->current.width : (int)xs->width;
    int geo_h = root_surface->current.height > 0 ? root_surface->current.height : (int)xs->height;
    if (geo_w <= 0 || geo_h <= 0) {
        return false;
    }
    struct wlr_box geo = {.x = 0, .y = 0, .width = geo_w, .height = geo_h};

    int limit = max_dim > 0 ? max_dim : 2048;
    float scale = 1.0f;
    struct AgildoOutput *output = get_xwayland_output(view);
    if (output != NULL && output->wlr_output != NULL && output->wlr_output->scale > 0.0f) {
        scale = output->wlr_output->scale;
    }

    double eff_scale = (double)scale;
    int px_w = (int)round((double)geo.width * eff_scale);
    int px_h = (int)round((double)geo.height * eff_scale);
    if (px_w > limit || px_h > limit) {
        int longest = px_w > px_h ? px_w : px_h;
        eff_scale *= (double)limit / (double)longest;
        px_w = (int)round((double)geo.width * eff_scale);
        px_h = (int)round((double)geo.height * eff_scale);
    }
    if (px_w < 1) px_w = 1;
    if (px_h < 1) px_h = 1;

    struct AgildoRenderCountCtx count_ctx = {0};
    wlr_surface_for_each_surface(root_surface, count_renderable_surface, &count_ctx);
    if (count_ctx.count > 0 && server->renderer != NULL && server->allocator != NULL) {
        struct wlr_buffer *offscreen = NULL;
        struct wlr_render_pass *pass = NULL;
        if (alloc_offscreen_render_target(server, px_w, px_h, &offscreen, &pass)) {
            struct wlr_render_color snap_bg = {0.0f, 0.0f, 0.0f, 0.0f};
            wlr_render_pass_add_rect(
                pass,
                &(struct wlr_render_rect_options){
                    .box = {0, 0, px_w, px_h},
                    .color = snap_bg,
                    .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
                }
            );
            struct AgildoCompositeCtx rctx = {
                .pass = pass,
                .geo = geo,
                .eff_scale = eff_scale,
                .px_w = px_w,
                .px_h = px_h,
                .surface_count = 0,
            };
            wlr_surface_for_each_surface(
                root_surface, render_surface_into_snapshot, &rctx
            );
            bool submitted = wlr_render_pass_submit(pass);
            if (submitted && rctx.surface_count > 0) {
                wlr_buffer_lock(offscreen);
                wlr_buffer_drop(offscreen);
                out->buffer = offscreen;
                out->src_box = (struct wlr_fbox){
                    .x = 0.0,
                    .y = 0.0,
                    .width = (double)px_w,
                    .height = (double)px_h,
                };
                out->transform = WL_OUTPUT_TRANSFORM_NORMAL;
                int lay_w = geo.width;
                int lay_h = geo.height;
                get_xwayland_layout_size(view, &lay_w, &lay_h);
                out->logical_width = lay_w;
                out->logical_height = lay_h;
                out->surface_count = rctx.surface_count;
                out->is_composite = true;
                out->is_opaque = false;
                return true;
            }
            wlr_buffer_drop(offscreen);
        }
    }

    struct AgildoBestSurfaceCtx bctx = {
        .root_surface = root_surface,
        .best_surface = NULL,
        .best_tier = -1,
        .best_area = 0,
    };
    wlr_surface_for_each_surface(root_surface, pick_best_buffered_surface_fallback, &bctx);
    struct wlr_surface *fallback = bctx.best_surface != NULL
        ? bctx.best_surface
        : (root_surface->buffer != NULL ? root_surface : NULL);
    if (fallback != NULL && fallback->buffer != NULL) {
        out->buffer = wlr_buffer_lock(&fallback->buffer->base);
        if (out->buffer != NULL) {
            struct wlr_fbox src_box = {0};
            wlr_surface_get_buffer_source_box(fallback, &src_box);
            if (src_box.width <= 0.0 || src_box.height <= 0.0) {
                src_box.x = 0.0;
                src_box.y = 0.0;
                src_box.width = (double)out->buffer->width;
                src_box.height = (double)out->buffer->height;
            }
            out->src_box = src_box;
            clamp_fbox_to_dims(
                &out->src_box, (double)out->buffer->width, (double)out->buffer->height
            );
            out->transform = fallback->current.transform;
            int lay_w = geo.width;
            int lay_h = geo.height;
            get_xwayland_layout_size(view, &lay_w, &lay_h);
            out->logical_width = lay_w;
            out->logical_height = lay_h;
            out->surface_count = 1;
            out->is_composite = false;
            out->is_opaque = wlr_buffer_is_opaque(&fallback->buffer->base);
            return true;
        }
    }

    return false;
}

static void destroy_open_anim(struct AgildoOpenAnim *anim) {
    if (anim == NULL) {
        return;
    }
    wl_list_remove(&anim->link);
    if (anim->toplevel != NULL && anim->toplevel->open_anim == anim) {
        anim->toplevel->open_anim = NULL;
        if (anim->server != NULL && anim->toplevel->xdg_toplevel != NULL &&
            anim->toplevel->xdg_toplevel->base != NULL &&
            anim->toplevel->xdg_toplevel->base->surface != NULL) {
            struct AgildoBlurSurface *bentry = find_blur_surface_entry(
                anim->server, anim->toplevel->xdg_toplevel->base->surface
            );
            if (bentry != NULL) {
                bentry->has_anim_rect = false;
                bentry->opacity = 1.0f;
                bentry->dirty = true;
                detach_blur_node_from_entry(bentry, true);
            }
        }
    }
    if (anim->tree != NULL && anim->server != NULL &&
        anim->server->scene != NULL && !anim->server->destroying) {
        wlr_scene_node_destroy(&anim->tree->node);
    }
    anim->tree = NULL;
    anim->scene_buf = NULL;
    anim->fallback_rect = NULL;
    if (anim->buffer != NULL) {
        wlr_buffer_unlock(anim->buffer);
        anim->buffer = NULL;
    }
    free(anim);
}

void cancel_toplevel_open_animation(
    struct AgildoToplevel *toplevel,
    bool show_live
) {
    if (toplevel == NULL) {
        return;
    }
    toplevel->pending_open_anim = false;
    if (toplevel->open_anim != NULL) {
        destroy_open_anim(toplevel->open_anim);
    }
    if (show_live && toplevel->mapped && !toplevel->minimized &&
        toplevel->anim_kind == AGILDO_ANIM_NONE && toplevel->morph_anim == NULL &&
        toplevel->switch_anim == NULL &&
        toplevel->scene_tree != NULL && toplevel->server != NULL &&
        !toplevel->server->destroying) {
        wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);
        update_toplevel_backdrop(toplevel);
        sync_topbar_reveal_state(toplevel->server);
        if (toplevel->server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH) {
            process_cursor_motion(toplevel->server, (uint32_t)monotonic_ms_now());
        }
    }
}

void destroy_all_open_anims(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    struct AgildoOpenAnim *anim = NULL;
    struct AgildoOpenAnim *tmp = NULL;
    wl_list_for_each_safe(anim, tmp, &server->open_anims, link) {
        destroy_open_anim(anim);
    }
}

static void apply_open_anim_progress(struct AgildoOpenAnim *anim, double eased) {
    if (anim == NULL || anim->tree == NULL) {
        return;
    }
    double scale = 0.92 + 0.08 * eased;
    float alpha = (float)agildo_clamp01(eased);
    int nw = (int)round((double)anim->target_box.width * scale);
    int nh = (int)round((double)anim->target_box.height * scale);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    int nx = anim->target_box.x + (anim->target_box.width - nw) / 2;
    int ny = anim->target_box.y + (anim->target_box.height - nh) / 2;

    wlr_scene_node_set_position(&anim->tree->node, nx, ny);
    if (anim->scene_buf != NULL) {
        wlr_scene_buffer_set_dest_size(anim->scene_buf, nw, nh);
        wlr_scene_buffer_set_opacity(anim->scene_buf, alpha);
    } else if (anim->fallback_rect != NULL) {
        wlr_scene_rect_set_size(anim->fallback_rect, nw, nh);
        const float col[4] = {0.10f * alpha, 0.11f * alpha, 0.14f * alpha, alpha};
        wlr_scene_rect_set_color(anim->fallback_rect, col);
    }
    if (anim->server != NULL && anim->toplevel != NULL &&
        anim->toplevel->xdg_toplevel != NULL &&
        anim->toplevel->xdg_toplevel->base != NULL &&
        anim->toplevel->xdg_toplevel->base->surface != NULL) {
        struct AgildoBlurSurface *bentry = find_blur_surface_entry(
            anim->server, anim->toplevel->xdg_toplevel->base->surface
        );
        if (bentry != NULL) {
            int bx = (int)round((double)bentry->x * scale);
            int by = (int)round((double)bentry->y * scale);
            int bw = (int)round((double)bentry->width * scale);
            int bh = (int)round((double)bentry->height * scale);
            if (bw < 1) bw = 1;
            if (bh < 1) bh = 1;
            bentry->has_anim_rect = true;
            bentry->anim_x = bx;
            bentry->anim_y = by;
            bentry->anim_width = bw;
            bentry->anim_height = bh;
            bentry->opacity = alpha;
            if (bentry->blur_node != NULL) {
                apply_blur_node_presentation(bentry);
            }
        }
    }
}

bool start_toplevel_open_animation(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL || toplevel->server->destroying ||
        !toplevel->mapped || toplevel->minimized || toplevel->fullscreen ||
        toplevel->anim_kind != AGILDO_ANIM_NONE ||
        toplevel->morph_anim != NULL || toplevel->open_anim != NULL ||
        toplevel->scene_tree == NULL || toplevel->xdg_toplevel == NULL ||
        toplevel->xdg_toplevel->base == NULL) {
        return false;
    }

    struct AgildoServer *server = toplevel->server;
    if (server->windows_tree == NULL) {
        return false;
    }

    struct AgildoToplevelSnapshot snap = {0};
    if (!capture_toplevel_snapshot(toplevel, 2048, &snap) ||
        snap.logical_width < 16 || snap.logical_height < 16) {
        if (snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        return false;
    }

    struct AgildoOpenAnim *anim = calloc(1, sizeof(*anim));
    if (anim == NULL) {
        if (snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        return false;
    }

    anim->server = server;
    anim->toplevel = toplevel;
    anim->duration_ms = 200;
    anim->target_box = (struct wlr_box){
        .x = toplevel->scene_tree->node.x,
        .y = toplevel->scene_tree->node.y,
        .width = snap.logical_width,
        .height = snap.logical_height,
    };

    anim->tree = wlr_scene_tree_create(server->windows_tree);
    if (anim->tree == NULL) {
        if (snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        free(anim);
        return false;
    }
    wlr_scene_node_place_above(&anim->tree->node, &toplevel->scene_tree->node);

    anim->buffer = snap.buffer;
    if (anim->buffer != NULL) {
        anim->scene_buf = wlr_scene_buffer_create(anim->tree, anim->buffer);
        if (anim->scene_buf != NULL) {
            clamp_fbox_to_dims(
                &snap.src_box, (double)anim->buffer->width, (double)anim->buffer->height
            );
            wlr_scene_buffer_set_source_box(anim->scene_buf, &snap.src_box);
            wlr_scene_buffer_set_transform(anim->scene_buf, snap.transform);
            wlr_scene_buffer_set_filter_mode(anim->scene_buf, WLR_SCALE_FILTER_BILINEAR);
        }
    }

    if (anim->scene_buf == NULL) {
        const float col[4] = {0.10f, 0.11f, 0.14f, 1.0f};
        anim->fallback_rect = wlr_scene_rect_create(
            anim->tree, snap.logical_width, snap.logical_height, col
        );
        if (anim->fallback_rect == NULL) {
            wlr_scene_node_destroy(&anim->tree->node);
            if (anim->buffer != NULL) {
                wlr_buffer_unlock(anim->buffer);
            }
            free(anim);
            return false;
        }
    }

    wl_list_insert(&server->open_anims, &anim->link);
    toplevel->open_anim = anim;
    apply_open_anim_progress(anim, 0.0);
    wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
    if (toplevel->xdg_toplevel->base->surface != NULL) {
        struct AgildoBlurSurface *bentry = find_blur_surface_entry(
            server, toplevel->xdg_toplevel->base->surface
        );
        if (bentry != NULL) {
            bentry->dirty = true;
            detach_blur_node_from_entry(bentry, true);
        }
    }

    wlr_log(
        WLR_DEBUG,
        "[agildo:open_anim] id=%u start pos=(%d,%d) size=%dx%d duration_ms=%d surfaces=%d",
        toplevel->id,
        anim->target_box.x,
        anim->target_box.y,
        anim->target_box.width,
        anim->target_box.height,
        anim->duration_ms,
        snap.surface_count
    );
    schedule_output_frames(server);
    return true;
}

static void destroy_morph_anim(struct AgildoMorphAnim *anim) {
    if (anim == NULL) {
        return;
    }
    struct AgildoServer *server = anim->server;
    struct AgildoOutput *output = anim->output;
    bool had_layers = anim->slide_topbar || anim->slide_dock;
    bool slid_topbar_hidden =
        (anim->slide_topbar && anim->is_maximize && anim->last_eased >= 0.95);
    struct AgildoLayerSurface *topbar = anim->topbar;
    struct AgildoLayerSurface *dock = anim->dock;

    wl_list_remove(&anim->link);
    if (anim->toplevel != NULL && anim->toplevel->morph_anim == anim) {
        anim->toplevel->morph_anim = NULL;
    }
    if (anim->tree != NULL && server != NULL &&
        server->scene != NULL && !server->destroying) {
        wlr_scene_node_destroy(&anim->tree->node);
    }
    anim->tree = NULL;
    anim->old_buf_node = NULL;
    anim->new_buf_node = NULL;
    anim->topbar = NULL;
    anim->dock = NULL;
    if (anim->old_buffer != NULL) {
        wlr_buffer_unlock(anim->old_buffer);
        anim->old_buffer = NULL;
    }
    if (anim->new_buffer != NULL) {
        wlr_buffer_unlock(anim->new_buffer);
        anim->new_buffer = NULL;
    }
    free(anim);

    if (had_layers && server != NULL && !server->destroying) {
        if (!slid_topbar_hidden && topbar != NULL && topbar->mapped &&
            topbar->scene_layer != NULL && topbar->scene_layer->tree != NULL) {
            wlr_scene_node_set_enabled(&topbar->scene_layer->tree->node, true);
        }
        if (dock != NULL && dock->mapped &&
            dock->scene_layer != NULL && dock->scene_layer->tree != NULL) {
            wlr_scene_node_set_enabled(&dock->scene_layer->tree->node, true);
        }
        if (slid_topbar_hidden) {
            server->topbar_hidden_by_morph = true;
        }
        if (output != NULL) {
            arrange_layers(output);
        }
        sync_topbar_reveal_state(server);
        server->topbar_hidden_by_morph = false;
    }
}

void cancel_toplevel_morph_animation(
    struct AgildoToplevel *toplevel,
    bool show_live
) {
    if (toplevel == NULL || toplevel->morph_anim == NULL) {
        return;
    }
    struct AgildoServer *server = toplevel->server;
    struct AgildoMorphAnim *manim = toplevel->morph_anim;

    if (show_live && toplevel->mapped && !toplevel->minimized &&
        toplevel->anim_kind == AGILDO_ANIM_NONE && toplevel->open_anim == NULL &&
        toplevel->switch_anim == NULL &&
        toplevel->scene_tree != NULL && server != NULL && !server->destroying) {
        if (!toplevel->maximized && !toplevel->fullscreen) {
            int cx = toplevel->scene_tree->node.x;
            int cy = toplevel->scene_tree->node.y;
            if (clamp_toplevel_position(toplevel, &cx, &cy, false)) {
                wlr_scene_node_set_position(&toplevel->scene_tree->node, cx, cy);
            }
        }
        wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);
        update_toplevel_backdrop(toplevel);
        destroy_morph_anim(manim);
        update_dock_occlusion(server);
        broadcast_focused_toplevel(server);
        sync_topbar_reveal_state(server);
        if (server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH) {
            process_cursor_motion(server, (uint32_t)monotonic_ms_now());
        }
    } else {
        destroy_morph_anim(manim);
    }
}

void destroy_all_morph_anims(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    struct AgildoMorphAnim *anim = NULL;
    struct AgildoMorphAnim *tmp = NULL;
    wl_list_for_each_safe(anim, tmp, &server->morph_anims, link) {
        destroy_morph_anim(anim);
    }
}

void apply_morph_layer_positions(struct AgildoMorphAnim *anim, double eased) {
    if (anim == NULL || anim->server == NULL || anim->server->destroying) {
        return;
    }
    eased = agildo_clamp01(eased);
    anim->last_eased = eased;
    struct AgildoServer *server = anim->server;

    if (anim->slide_topbar && anim->topbar != NULL && anim->topbar->mapped &&
        anim->topbar->scene_layer != NULL && anim->topbar->scene_layer->tree != NULL) {
        int tbh = 28;
        if (anim->topbar->layer_surface != NULL) {
            tbh = (int)anim->topbar->layer_surface->current.actual_height;
            if (tbh < 16) {
                tbh = (int)anim->topbar->layer_surface->current.desired_height;
            }
            if (tbh < 16) {
                tbh = 28;
            }
        }
        int bx = anim->topbar->scene_layer->tree->node.x;
        int by = (int)round(
            (double)anim->topbar_start_y +
            (double)(anim->topbar_end_y - anim->topbar_start_y) * eased
        );
        bool hidden = (by + tbh <= anim->out_box.y);
        wlr_scene_node_set_position(&anim->topbar->scene_layer->tree->node, bx, by);
        wlr_scene_node_set_enabled(&anim->topbar->scene_layer->tree->node, !hidden);
        if (anim->topbar->popups != NULL) {
            wlr_scene_node_set_position(&anim->topbar->popups->node, bx, by);
        }
        if (hidden && server->seat != NULL && anim->topbar->layer_surface != NULL &&
            server->seat->pointer_state.focused_surface == anim->topbar->layer_surface->surface) {
            wlr_seat_pointer_clear_focus(server->seat);
        }
    }

    if (anim->slide_dock && anim->dock != NULL && anim->dock->mapped &&
        anim->dock->scene_layer != NULL && anim->dock->scene_layer->tree != NULL) {
        bool is_horiz = (anim->dock_edge == AGILDO_SHELL_V1_EDGE_LEFT ||
                         anim->dock_edge == AGILDO_SHELL_V1_EDGE_RIGHT);
        bool neg_hide = (anim->dock_edge == AGILDO_SHELL_V1_EDGE_TOP ||
                         anim->dock_edge == AGILDO_SHELL_V1_EDGE_LEFT);
        int cur_pos = (int)round(
            (double)anim->dock_start_pos +
            (double)(anim->dock_end_pos - anim->dock_start_pos) * eased
        );
        int dx = is_horiz ? cur_pos : anim->dock->scene_layer->tree->node.x;
        int dy = is_horiz ? anim->dock->scene_layer->tree->node.y : cur_pos;
        bool hidden = false;
        if (anim->is_maximize) {
            hidden = neg_hide ? (cur_pos <= anim->dock_end_pos)
                              : (cur_pos >= anim->dock_end_pos);
        } else {
            hidden = neg_hide
                ? (anim->dock_start_pos < anim->dock_end_pos && cur_pos <= anim->dock_start_pos)
                : (anim->dock_start_pos > anim->dock_end_pos && cur_pos >= anim->dock_start_pos);
        }
        wlr_scene_node_set_position(&anim->dock->scene_layer->tree->node, dx, dy);
        wlr_scene_node_set_enabled(&anim->dock->scene_layer->tree->node, !hidden);
        if (anim->dock->popups != NULL) {
            wlr_scene_node_set_position(&anim->dock->popups->node, dx, dy);
        }
        if (hidden && server->seat != NULL && anim->dock->layer_surface != NULL &&
            server->seat->pointer_state.focused_surface == anim->dock->layer_surface->surface) {
            wlr_seat_pointer_clear_focus(server->seat);
        }
    }
    mark_backdrop_dirty(server);
}

void reapply_active_morph_layer_positions(
    struct AgildoServer *server,
    struct AgildoOutput *output
) {
    if (server == NULL || output == NULL || server->destroying) {
        return;
    }
    struct AgildoMorphAnim *anim = NULL;
    wl_list_for_each(anim, &server->morph_anims, link) {
        if (anim->output == output && (anim->slide_topbar || anim->slide_dock)) {
            apply_morph_layer_positions(anim, anim->last_eased);
        }
    }
}

void detach_layer_from_morph_anims(
    struct AgildoServer *server,
    struct AgildoLayerSurface *layer
) {
    if (server == NULL || layer == NULL) {
        return;
    }
    struct AgildoMorphAnim *anim = NULL;
    wl_list_for_each(anim, &server->morph_anims, link) {
        if (anim->topbar == layer) {
            anim->topbar = NULL;
            anim->slide_topbar = false;
        }
        if (anim->dock == layer) {
            anim->dock = NULL;
            anim->slide_dock = false;
        }
    }
}

static void apply_morph_anim_progress(struct AgildoMorphAnim *anim, double eased) {
    if (anim == NULL || anim->tree == NULL) {
        return;
    }
    eased = agildo_clamp01(eased);
    int cx = (int)round(
        (double)anim->old_rect.x +
        (double)(anim->new_rect.x - anim->old_rect.x) * eased
    );
    int cy = (int)round(
        (double)anim->old_rect.y +
        (double)(anim->new_rect.y - anim->old_rect.y) * eased
    );
    int cw = (int)round(
        (double)anim->old_rect.width +
        (double)(anim->new_rect.width - anim->old_rect.width) * eased
    );
    int ch = (int)round(
        (double)anim->old_rect.height +
        (double)(anim->new_rect.height - anim->old_rect.height) * eased
    );
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;

    wlr_scene_node_set_position(&anim->tree->node, cx, cy);
    if (anim->old_buf_node != NULL) {
        wlr_scene_buffer_set_dest_size(anim->old_buf_node, cw, ch);
        wlr_scene_buffer_set_opacity(anim->old_buf_node, 1.0f);
    }
    if (anim->new_buf_node != NULL) {
        wlr_scene_buffer_set_dest_size(anim->new_buf_node, cw, ch);
        wlr_scene_buffer_set_opacity(anim->new_buf_node, (float)eased);
    }
    apply_morph_layer_positions(anim, eased);
}

void begin_morph_animation_phase(
    struct AgildoMorphAnim *anim,
    bool timed_out
) {
    if (anim == NULL || anim->state != AGILDO_MORPH_WAITING_COMMIT ||
        anim->toplevel == NULL || anim->server == NULL || anim->server->destroying) {
        return;
    }

    struct AgildoToplevel *toplevel = anim->toplevel;
    struct wlr_box new_rect = anim->target_rect;
    if (!timed_out && toplevel->xdg_toplevel != NULL &&
        toplevel->xdg_toplevel->base != NULL && toplevel->scene_tree != NULL) {
        struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
        if (geo.width > 0 && geo.height > 0) {
            new_rect = (struct wlr_box){
                .x = toplevel->scene_tree->node.x,
                .y = toplevel->scene_tree->node.y,
                .width = geo.width,
                .height = geo.height,
            };
        }
    }
    if (new_rect.width < 16) new_rect.width = anim->old_rect.width;
    if (new_rect.height < 16) new_rect.height = anim->old_rect.height;
    anim->new_rect = new_rect;

    if (!timed_out && anim->tree != NULL) {
        struct AgildoToplevelSnapshot new_snap = {0};
        if (capture_toplevel_snapshot(toplevel, 2048, &new_snap) &&
            new_snap.buffer != NULL) {
            anim->new_buf_node = wlr_scene_buffer_create(anim->tree, new_snap.buffer);
            if (anim->new_buf_node != NULL) {
                anim->new_buffer = new_snap.buffer;
                if (anim->old_buf_node != NULL) {
                    wlr_scene_node_place_above(
                        &anim->new_buf_node->node, &anim->old_buf_node->node
                    );
                }
                clamp_fbox_to_dims(
                    &new_snap.src_box,
                    (double)anim->new_buffer->width,
                    (double)anim->new_buffer->height
                );
                wlr_scene_buffer_set_source_box(anim->new_buf_node, &new_snap.src_box);
                wlr_scene_buffer_set_transform(anim->new_buf_node, new_snap.transform);
                wlr_scene_buffer_set_filter_mode(
                    anim->new_buf_node, WLR_SCALE_FILTER_BILINEAR
                );
                wlr_scene_buffer_set_dest_size(
                    anim->new_buf_node, anim->old_rect.width, anim->old_rect.height
                );
                wlr_scene_buffer_set_opacity(anim->new_buf_node, 0.0f);
            } else {
                wlr_buffer_unlock(new_snap.buffer);
            }
        }
    }

    anim->state = AGILDO_MORPH_ANIMATING;
    anim->clock_started = false;
    apply_morph_anim_progress(anim, 0.0);

    wlr_log(
        WLR_DEBUG,
        "[agildo:morph_anim] id=%u type=%s %s from=(%d,%d %dx%d) to=(%d,%d %dx%d) duration_ms=%d",
        toplevel->id,
        anim->is_maximize ? "maximize" : "unmaximize",
        timed_out ? "timeout_start" : "start",
        anim->old_rect.x,
        anim->old_rect.y,
        anim->old_rect.width,
        anim->old_rect.height,
        anim->new_rect.x,
        anim->new_rect.y,
        anim->new_rect.width,
        anim->new_rect.height,
        anim->duration_ms
    );
    schedule_output_frames(anim->server);
}

static void destroy_close_anim(struct AgildoCloseAnim *anim) {
    if (anim == NULL) {
        return;
    }
    wl_list_remove(&anim->link);
    if (anim->tree != NULL && anim->server != NULL &&
        anim->server->scene != NULL && !anim->server->destroying) {
        wlr_scene_node_destroy(&anim->tree->node);
    }
    anim->tree = NULL;
    anim->scene_buf = NULL;
    anim->fallback_rect = NULL;
    if (anim->buffer != NULL) {
        wlr_buffer_unlock(anim->buffer);
        anim->buffer = NULL;
    }
    free(anim);
}

void destroy_all_close_anims(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    struct AgildoCloseAnim *anim = NULL;
    struct AgildoCloseAnim *tmp = NULL;
    wl_list_for_each_safe(anim, tmp, &server->close_anims, link) {
        destroy_close_anim(anim);
    }
}

void start_toplevel_close_animation(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL || toplevel->server->destroying ||
        !toplevel->mapped || toplevel->minimized ||
        toplevel->anim_kind != AGILDO_ANIM_NONE ||
        toplevel->scene_tree == NULL || toplevel->xdg_toplevel == NULL ||
        toplevel->xdg_toplevel->base == NULL) {
        return;
    }

    struct AgildoServer *server = toplevel->server;
    if (server->anim_layer == NULL) {
        return;
    }

    struct AgildoToplevelSnapshot snap = {0};
    bool has_snap = capture_toplevel_snapshot(toplevel, 2048, &snap);

    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int bw = has_snap && snap.logical_width > 0 ? snap.logical_width : geo.width;
    int bh = has_snap && snap.logical_height > 0 ? snap.logical_height : geo.height;
    struct wlr_surface *root_surface = toplevel->xdg_toplevel->base->surface;
    if ((bw <= 0 || bh <= 0) && root_surface != NULL) {
        bw = root_surface->current.width;
        bh = root_surface->current.height;
    }
    if (bw < 16 || bh < 16) {
        if (has_snap && snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        return;
    }

    struct AgildoCloseAnim *anim = calloc(1, sizeof(*anim));
    if (anim == NULL) {
        if (has_snap && snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        return;
    }
    anim->server = server;
    anim->duration_ms = 160;
    anim->start_box = (struct wlr_box){
        .x = toplevel->scene_tree->node.x,
        .y = toplevel->scene_tree->node.y,
        .width = bw,
        .height = bh,
    };

    anim->tree = wlr_scene_tree_create(server->anim_layer);
    if (anim->tree == NULL) {
        if (has_snap && snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        free(anim);
        return;
    }
    wlr_scene_node_set_position(&anim->tree->node, anim->start_box.x, anim->start_box.y);
    wlr_scene_node_raise_to_top(&anim->tree->node);

    if (has_snap && snap.buffer != NULL) {
        anim->buffer = snap.buffer;
        anim->scene_buf = wlr_scene_buffer_create(anim->tree, anim->buffer);
        if (anim->scene_buf != NULL) {
            clamp_fbox_to_dims(
                &snap.src_box, (double)anim->buffer->width, (double)anim->buffer->height
            );
            wlr_scene_buffer_set_source_box(anim->scene_buf, &snap.src_box);
            wlr_scene_buffer_set_dest_size(anim->scene_buf, bw, bh);
            wlr_scene_buffer_set_transform(anim->scene_buf, snap.transform);
            wlr_scene_buffer_set_filter_mode(anim->scene_buf, WLR_SCALE_FILTER_BILINEAR);
        }
    }

    if (anim->scene_buf == NULL) {
        const float col[4] = {0.10f, 0.11f, 0.14f, 1.0f};
        anim->fallback_rect = wlr_scene_rect_create(anim->tree, bw, bh, col);
        if (anim->fallback_rect == NULL) {
            wlr_scene_node_destroy(&anim->tree->node);
            if (anim->buffer != NULL) {
                wlr_buffer_unlock(anim->buffer);
            }
            free(anim);
            return;
        }
    }

    wl_list_insert(&server->close_anims, &anim->link);
    wlr_log(
        WLR_DEBUG,
        "[agildo:close_anim] id=%u start pos=(%d,%d) size=%dx%d duration_ms=%d",
        toplevel->id,
        anim->start_box.x,
        anim->start_box.y,
        bw,
        bh,
        anim->duration_ms
    );
    schedule_output_frames(server);
}

static double agildo_hypr_bezier(double t) {
    if (t <= 0.0) {
        return 0.0;
    }
    if (t >= 1.0) {
        return 1.0;
    }
    /* Hyprland-style cubic-bezier(0.05, 0.90, 0.10, 1.00) */
    const double x1 = 0.05;
    const double y1 = 0.90;
    const double x2 = 0.10;
    const double y2 = 1.00;
    double u = t;
    for (int i = 0; i < 6; ++i) {
        double iu = 1.0 - u;
        double bx = 3.0 * iu * iu * u * x1 + 3.0 * iu * u * u * x2 + u * u * u;
        double dbx = 3.0 * iu * iu * x1 +
            6.0 * iu * u * (x2 - x1) +
            3.0 * u * u * (1.0 - x2);
        if (fabs(dbx) < 1e-6) {
            break;
        }
        u -= (bx - t) / dbx;
        if (u < 0.0) u = 0.0;
        if (u > 1.0) u = 1.0;
    }
    double iu = 1.0 - u;
    return 3.0 * iu * iu * u * y1 + 3.0 * iu * u * u * y2 + u * u * u;
}

static void destroy_switch_anim(struct AgildoSwitchAnim *anim) {
    if (anim == NULL) {
        return;
    }
    wl_list_remove(&anim->link);
    if (anim->toplevel != NULL && anim->toplevel->switch_anim == anim) {
        anim->toplevel->switch_anim = NULL;
        if (anim->server != NULL && !anim->server->destroying &&
            anim->toplevel->xdg_toplevel != NULL &&
            anim->toplevel->xdg_toplevel->base != NULL &&
            anim->toplevel->xdg_toplevel->base->surface != NULL) {
            struct AgildoBlurSurface *bentry = find_blur_surface_entry(
                anim->server, anim->toplevel->xdg_toplevel->base->surface
            );
            if (bentry != NULL) {
                bentry->has_anim_rect = false;
                bentry->opacity = 1.0f;
                bentry->dirty = true;
                detach_blur_node_from_entry(bentry, true);
            }
        }
    }
    if (anim->xwayland_view != NULL && anim->xwayland_view->switch_anim == anim) {
        anim->xwayland_view->switch_anim = NULL;
    }
    if (anim->tree != NULL && anim->server != NULL &&
        anim->server->scene != NULL && !anim->server->destroying) {
        wlr_scene_node_destroy(&anim->tree->node);
    }
    anim->tree = NULL;
    anim->scene_buf = NULL;
    anim->fallback_rect = NULL;
    if (anim->buffer != NULL) {
        wlr_buffer_unlock(anim->buffer);
        anim->buffer = NULL;
    }
    free(anim);
}

void cancel_toplevel_switch_animation(
    struct AgildoToplevel *toplevel,
    bool show_live
) {
    if (toplevel == NULL) {
        return;
    }
    if (toplevel->switch_anim != NULL) {
        destroy_switch_anim(toplevel->switch_anim);
    }
    if (show_live && toplevel->mapped && !toplevel->minimized &&
        toplevel->anim_kind == AGILDO_ANIM_NONE &&
        toplevel->open_anim == NULL &&
        toplevel->morph_anim == NULL &&
        toplevel->scene_tree != NULL &&
        toplevel->server != NULL && !toplevel->server->destroying) {
        wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);
        update_toplevel_backdrop(toplevel);
        sync_topbar_reveal_state(toplevel->server);
        if (toplevel->server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH) {
            process_cursor_motion(toplevel->server, (uint32_t)monotonic_ms_now());
        }
    }
}

void cancel_xwayland_switch_animation(
    struct AgildoXwaylandView *view,
    bool show_live
) {
    if (view == NULL) {
        return;
    }
    if (view->switch_anim != NULL) {
        destroy_switch_anim(view->switch_anim);
    }
    if (show_live && view->mapped && !view->minimized &&
        view->anim_kind == AGILDO_ANIM_NONE &&
        view->scene_tree != NULL &&
        view->server != NULL && !view->server->destroying) {
        wlr_scene_node_set_enabled(&view->scene_tree->node, true);
        apply_xwayland_scene_scale(view);
        if (view->server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH) {
            process_cursor_motion(view->server, (uint32_t)monotonic_ms_now());
        }
    }
}

void cancel_all_switch_anims(struct AgildoServer *server, bool show_live) {
    if (server == NULL) {
        return;
    }
    struct AgildoSwitchAnim *anim = NULL;
    struct AgildoSwitchAnim *tmp = NULL;
    wl_list_for_each_safe(anim, tmp, &server->switch_anims, link) {
        if (anim->toplevel != NULL) {
            cancel_toplevel_switch_animation(anim->toplevel, show_live);
        } else if (anim->xwayland_view != NULL) {
            cancel_xwayland_switch_animation(anim->xwayland_view, show_live);
        } else {
            destroy_switch_anim(anim);
        }
    }
}

void destroy_all_switch_anims(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    struct AgildoSwitchAnim *anim = NULL;
    struct AgildoSwitchAnim *tmp = NULL;
    wl_list_for_each_safe(anim, tmp, &server->switch_anims, link) {
        destroy_switch_anim(anim);
    }
}

static void apply_switch_anim_progress(struct AgildoSwitchAnim *anim, double raw_t) {
    if (anim == NULL || anim->tree == NULL) {
        return;
    }
    double t = agildo_clamp01(raw_t);
    double eased = agildo_hypr_bezier(t);
    double scale = 0.94 + 0.06 * eased;
    double dy = 18.0 * (1.0 - eased);

    double tf = agildo_clamp01(t / 0.45);
    double inv_f = 1.0 - tf;
    float alpha = (float)agildo_clamp01(1.0 - inv_f * inv_f * inv_f);

    int nw = (int)lround((double)anim->target_box.width * scale);
    int nh = (int)lround((double)anim->target_box.height * scale);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    int nx = anim->target_box.x + (anim->target_box.width - nw) / 2;
    int ny = anim->target_box.y + (anim->target_box.height - nh) / 2 + (int)lround(dy);

    wlr_scene_node_set_position(&anim->tree->node, nx, ny);
    if (anim->scene_buf != NULL) {
        wlr_scene_buffer_set_dest_size(anim->scene_buf, nw, nh);
        wlr_scene_buffer_set_opacity(anim->scene_buf, alpha);
    } else if (anim->fallback_rect != NULL) {
        wlr_scene_rect_set_size(anim->fallback_rect, nw, nh);
        const float col[4] = {0.10f * alpha, 0.11f * alpha, 0.14f * alpha, alpha};
        wlr_scene_rect_set_color(anim->fallback_rect, col);
    }
}

static struct AgildoSwitchAnim *spawn_switch_anim_node(
    struct AgildoServer *server,
    struct AgildoToplevel *tl,
    struct AgildoXwaylandView *xv
) {
    if (server == NULL || server->destroying || server->anim_layer == NULL ||
        (tl == NULL && xv == NULL)) {
        return NULL;
    }
    struct wlr_scene_tree *win_tree = tl != NULL ? tl->scene_tree : xv->scene_tree;
    if (win_tree == NULL) {
        return NULL;
    }

    struct AgildoToplevelSnapshot snap = {0};
    bool ok = tl != NULL
        ? capture_toplevel_snapshot(tl, 2048, &snap)
        : capture_xwayland_snapshot(xv, 2048, &snap);
    if (!ok || snap.logical_width < 16 || snap.logical_height < 16) {
        if (snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        return NULL;
    }

    struct AgildoSwitchAnim *anim = calloc(1, sizeof(*anim));
    if (anim == NULL) {
        if (snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        return NULL;
    }

    anim->server = server;
    anim->toplevel = tl;
    anim->xwayland_view = xv;
    anim->duration_ms = 280;
    anim->target_box = (struct wlr_box){
        .x = win_tree->node.x,
        .y = win_tree->node.y,
        .width = snap.logical_width,
        .height = snap.logical_height,
    };

    anim->tree = wlr_scene_tree_create(server->anim_layer);
    if (anim->tree == NULL) {
        if (snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        free(anim);
        return NULL;
    }

    anim->buffer = snap.buffer;
    if (anim->buffer != NULL) {
        anim->scene_buf = wlr_scene_buffer_create(anim->tree, anim->buffer);
        if (anim->scene_buf != NULL) {
            clamp_fbox_to_dims(
                &snap.src_box, (double)anim->buffer->width, (double)anim->buffer->height
            );
            wlr_scene_buffer_set_source_box(anim->scene_buf, &snap.src_box);
            wlr_scene_buffer_set_transform(anim->scene_buf, snap.transform);
            wlr_scene_buffer_set_filter_mode(anim->scene_buf, WLR_SCALE_FILTER_BILINEAR);
        }
    }

    if (anim->scene_buf == NULL) {
        const float col[4] = {0.10f, 0.11f, 0.14f, 1.0f};
        anim->fallback_rect = wlr_scene_rect_create(
            anim->tree, snap.logical_width, snap.logical_height, col
        );
        if (anim->fallback_rect == NULL) {
            wlr_scene_node_destroy(&anim->tree->node);
            if (anim->buffer != NULL) {
                wlr_buffer_unlock(anim->buffer);
            }
            free(anim);
            return NULL;
        }
    }

    wl_list_insert(&server->switch_anims, &anim->link);
    if (tl != NULL) {
        tl->switch_anim = anim;
        if (tl->xdg_toplevel != NULL && tl->xdg_toplevel->base != NULL &&
            tl->xdg_toplevel->base->surface != NULL) {
            struct AgildoBlurSurface *bentry = find_blur_surface_entry(
                server, tl->xdg_toplevel->base->surface
            );
            if (bentry != NULL) {
                bentry->dirty = true;
                detach_blur_node_from_entry(bentry, true);
            }
        }
    } else {
        xv->switch_anim = anim;
    }

    apply_switch_anim_progress(anim, 0.0);
    wlr_scene_node_set_enabled(&win_tree->node, false);

    uint32_t wid = tl != NULL ? tl->id : xv->id;
    wlr_log(
        WLR_DEBUG,
        "[agildo:switch_anim] id=%u start pos=(%d,%d) size=%dx%d duration_ms=%d",
        wid,
        anim->target_box.x,
        anim->target_box.y,
        anim->target_box.width,
        anim->target_box.height,
        anim->duration_ms
    );
    schedule_output_frames(server);
    return anim;
}

void trigger_dock_switch_animation(
    struct AgildoServer *server,
    struct AgildoToplevel *target_tl,
    struct AgildoXwaylandView *target_xv
) {
    if (server == NULL || server->destroying ||
        (target_tl == NULL && target_xv == NULL)) {
        return;
    }

    cancel_all_switch_anims(server, true);

    struct AgildoToplevel *prev_tl = server->focused_toplevel;
    struct AgildoXwaylandView *prev_xv = server->focused_xwayland;
    bool already_focused =
        (target_tl != NULL && prev_tl == target_tl && prev_xv == NULL) ||
        (target_xv != NULL && prev_xv == target_xv && prev_tl == NULL);

    if (target_tl != NULL) {
        focus_toplevel(target_tl);
    } else {
        focus_xwayland_view(target_xv);
    }

    if (already_focused || find_exclusive_layer(server) != NULL) {
        return;
    }

    if (target_tl != NULL) {
        if (!target_tl->mapped || target_tl->minimized || target_tl->fullscreen ||
            target_tl->anim_kind != AGILDO_ANIM_NONE ||
            target_tl->open_anim != NULL || target_tl->morph_anim != NULL) {
            return;
        }
    } else {
        if (!target_xv->mapped || target_xv->minimized || target_xv->fullscreen ||
            target_xv->override_redirect || target_xv->anim_kind != AGILDO_ANIM_NONE) {
            return;
        }
    }

    struct AgildoSwitchAnim *incoming = spawn_switch_anim_node(
        server, target_tl, target_xv
    );
    if (incoming != NULL && incoming->tree != NULL) {
        wlr_scene_node_raise_to_top(&incoming->tree->node);
    }
}

static bool create_genie_slices_tree(
    struct AgildoServer *server,
    uint32_t id,
    const struct AgildoToplevelSnapshot *snap_in,
    bool has_snap,
    uint32_t effect_mode,
    bool horizontal,
    struct wlr_box *win_box_io,
    struct wlr_scene_tree **tree_io,
    struct wlr_buffer **buffer_io,
    struct wlr_scene_buffer *slices[AGILDO_GENIE_SLICES],
    struct wlr_scene_rect **fallback_rect_io
) {
    if (server == NULL || server->anim_layer == NULL || tree_io == NULL ||
        buffer_io == NULL || fallback_rect_io == NULL || win_box_io == NULL) {
        return false;
    }

    cancel_anim_tree_resources(server, tree_io, slices, fallback_rect_io, buffer_io);

    *tree_io = wlr_scene_tree_create(server->anim_layer);
    if (*tree_io == NULL) {
        return false;
    }
    wlr_scene_node_raise_to_top(&(*tree_io)->node);

    if (has_snap && snap_in != NULL && snap_in->buffer != NULL) {
        *buffer_io = snap_in->buffer;
        if (snap_in->logical_width > 0 && snap_in->logical_height > 0) {
            win_box_io->width = snap_in->logical_width;
            win_box_io->height = snap_in->logical_height;
        }
        wlr_log(
            WLR_DEBUG,
            "[agildo:genie] id=%u mode=%s snapshot=%dx%d logical=%dx%d surfaces=%d",
            id,
            snap_in->is_composite ? "composite" : "fallback",
            (*buffer_io)->width,
            (*buffer_io)->height,
            snap_in->logical_width,
            snap_in->logical_height,
            snap_in->surface_count
        );

        struct wlr_fbox src_box = snap_in->src_box;
        if (effect_mode == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) {
            struct wlr_scene_buffer *slice =
                wlr_scene_buffer_create(*tree_io, *buffer_io);
            if (slice == NULL) {
                return false;
            }
            clamp_fbox_to_dims(
                &src_box,
                (double)(*buffer_io)->width,
                (double)(*buffer_io)->height
            );
            wlr_scene_buffer_set_source_box(slice, &src_box);
            wlr_scene_buffer_set_transform(slice, snap_in->transform);
            wlr_scene_buffer_set_filter_mode(slice, WLR_SCALE_FILTER_BILINEAR);
            slices[0] = slice;
            return true;
        }

        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            struct wlr_scene_buffer *slice =
                wlr_scene_buffer_create(*tree_io, *buffer_io);
            if (slice == NULL) {
                continue;
            }

            struct wlr_fbox slice_src = src_box;
            double f0 = (double)i / (double)AGILDO_GENIE_SLICES;
            double f1 = (double)(i + 1) / (double)AGILDO_GENIE_SLICES;
            if (horizontal) {
                slice_src.x = src_box.x + src_box.width * f0;
                slice_src.width = src_box.width * (f1 - f0);
                if (slice_src.width < 1.0) {
                    slice_src.width = 1.0;
                }
            } else {
                slice_src.y = src_box.y + src_box.height * f0;
                slice_src.height = src_box.height * (f1 - f0);
                if (slice_src.height < 1.0) {
                    slice_src.height = 1.0;
                }
            }

            clamp_fbox_to_dims(
                &slice_src,
                (double)(*buffer_io)->width,
                (double)(*buffer_io)->height
            );
            wlr_scene_buffer_set_source_box(slice, &slice_src);
            wlr_scene_buffer_set_transform(slice, snap_in->transform);
            wlr_scene_buffer_set_filter_mode(slice, WLR_SCALE_FILTER_BILINEAR);
            slices[i] = slice;
        }
        return true;
    }

    wlr_log(
        WLR_DEBUG,
        "[agildo:genie] id=%u mode=rect snapshot=0x0 logical=%dx%d surfaces=0",
        id,
        win_box_io->width,
        win_box_io->height
    );
    const float fallback_color[4] = {0.09f, 0.10f, 0.12f, 1.0f};
    *fallback_rect_io = wlr_scene_rect_create(
        *tree_io,
        win_box_io->width > 0 ? win_box_io->width : 100,
        win_box_io->height > 0 ? win_box_io->height : 100,
        fallback_color
    );
    return *fallback_rect_io != NULL;
}

bool create_toplevel_genie_tree(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL) {
        return false;
    }
    struct AgildoToplevelSnapshot snap = {0};
    bool has_snap = capture_toplevel_snapshot(toplevel, 2048, &snap);
    return create_genie_slices_tree(
        toplevel->server,
        toplevel->id,
        &snap,
        has_snap,
        toplevel->anim_effect_mode,
        toplevel->anim_horizontal,
        &toplevel->anim_win_box,
        &toplevel->anim_tree,
        &toplevel->anim_buffer,
        toplevel->anim_slices,
        &toplevel->anim_fallback_rect
    );
}

bool create_xwayland_genie_tree(struct AgildoXwaylandView *view) {
    if (view == NULL || view->server == NULL) {
        return false;
    }
    struct AgildoToplevelSnapshot snap = {0};
    bool has_snap = capture_xwayland_snapshot(view, 2048, &snap);
    return create_genie_slices_tree(
        view->server,
        view->id,
        &snap,
        has_snap,
        view->anim_effect_mode,
        view->anim_horizontal,
        &view->anim_win_box,
        &view->anim_tree,
        &view->anim_buffer,
        view->anim_slices,
        &view->anim_fallback_rect
    );
}

static void apply_genie_tree_progress(
    enum AgildoAnimKind anim_kind,
    uint32_t effect_mode,
    bool horizontal,
    const struct wlr_box *win_box,
    const struct wlr_box *icon_box,
    struct wlr_scene_tree *anim_tree,
    struct wlr_scene_rect *fallback_rect,
    struct wlr_scene_buffer *slices[AGILDO_GENIE_SLICES],
    double progress,
    double *last_progress_out
) {
    if (anim_tree == NULL || win_box == NULL || icon_box == NULL) {
        return;
    }

    progress = agildo_clamp01(progress);
    if (last_progress_out != NULL) {
        *last_progress_out = progress;
    }

    double p = (anim_kind == AGILDO_ANIM_MINIMIZING)
        ? progress
        : (1.0 - progress);

    double pinch = agildo_smoothstep(p / 0.42);
    double slide = agildo_smoothstep((p - 0.16) / 0.84);
    double reach_t = agildo_clamp01(p / 0.46);
    double reach = 1.0 - (1.0 - reach_t) * (1.0 - reach_t);
    /* Magic lamp keeps full opacity during the whole trajectory. */
    float opacity = 1.0f;

    double win_x = (double)win_box->x;
    double win_y = (double)win_box->y;
    double win_w = (double)(win_box->width > 16 ? win_box->width : 16);
    double win_h = (double)(win_box->height > 16 ? win_box->height : 16);

    double icon_x = (double)icon_box->x;
    double icon_y = (double)icon_box->y;
    double icon_w = (double)(icon_box->width > 8 ? icon_box->width : 8);
    double icon_h = (double)(icon_box->height > 8 ? icon_box->height : 8);

    if (fallback_rect != NULL) {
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
        wlr_scene_node_set_position(&fallback_rect->node, fx, fy);
        wlr_scene_rect_set_size(fallback_rect, fw, fh);
        wlr_scene_rect_set_color(fallback_rect, col);
        return;
    }

    if (effect_mode == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) {
        struct wlr_scene_buffer *buf_node = slices[0];
        if (buf_node == NULL) {
            return;
        }
        double eased = agildo_smoothstep(p);
        int sx = (int)round(win_x + (icon_x - win_x) * eased);
        int sy = (int)round(win_y + (icon_y - win_y) * eased);
        int sw = (int)round(win_w + (icon_w - win_w) * eased);
        int sh = (int)round(win_h + (icon_h - win_h) * eased);
        if (sw < 4) sw = 4;
        if (sh < 4) sh = 4;
        wlr_scene_node_set_position(&buf_node->node, sx, sy);
        wlr_scene_buffer_set_dest_size(buf_node, sw, sh);
        wlr_scene_buffer_set_opacity(buf_node, 1.0f);
        return;
    }

    if (!horizontal) {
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
            struct wlr_scene_buffer *slice = slices[i];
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
            struct wlr_scene_buffer *slice = slices[i];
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

void apply_toplevel_genie_progress(struct AgildoToplevel *toplevel, double progress) {
    if (toplevel == NULL) {
        return;
    }
    apply_genie_tree_progress(
        toplevel->anim_kind,
        toplevel->anim_effect_mode,
        toplevel->anim_horizontal,
        &toplevel->anim_win_box,
        &toplevel->anim_icon_box,
        toplevel->anim_tree,
        toplevel->anim_fallback_rect,
        toplevel->anim_slices,
        progress,
        &toplevel->anim_last_progress
    );
}

void apply_xwayland_genie_progress(struct AgildoXwaylandView *view, double progress) {
    if (view == NULL) {
        return;
    }
    apply_genie_tree_progress(
        view->anim_kind,
        view->anim_effect_mode,
        view->anim_horizontal,
        &view->anim_win_box,
        &view->anim_icon_box,
        view->anim_tree,
        view->anim_fallback_rect,
        view->anim_slices,
        progress,
        &view->anim_last_progress
    );
}

static struct wlr_box compute_fallback_minimize_target_box(
    struct AgildoServer *server,
    struct AgildoOutput *output,
    bool has_target,
    struct wlr_box target
) {
    if (has_target && target.width > 0 && target.height > 0) {
        return target;
    }

    if (server != NULL && server->dock_geom.valid &&
        server->dock_geom.layout_box.width > 0 &&
        server->dock_geom.layout_box.height > 0) {
        const struct wlr_box *d = &server->dock_geom.layout_box;
        return (struct wlr_box){
            .x = d->x + d->width / 2 - 24,
            .y = d->y + d->height / 2 - 24,
            .width = 48,
            .height = 48,
        };
    }

    struct wlr_box full = {0, 0, 1280, 720};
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

struct wlr_box get_minimize_target_box(struct AgildoToplevel *toplevel) {
    return compute_fallback_minimize_target_box(
        toplevel->server,
        get_toplevel_output(toplevel),
        toplevel->has_minimize_target,
        toplevel->minimize_target
    );
}

struct wlr_box get_xwayland_minimize_target_box(struct AgildoXwaylandView *view) {
    return compute_fallback_minimize_target_box(
        view->server,
        get_xwayland_output(view),
        view->has_minimize_target,
        view->minimize_target
    );
}

uint64_t monotonic_ms_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

bool has_agildo_shell_v2_client(struct AgildoServer *server) {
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

bool has_active_thumbnail_client(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return false;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        if (wl_resource_get_version(client->resource) >= 2 && client->thumbnails_active) {
            return true;
        }
    }
    return false;
}

static void send_thumbnail_fd_to_resource(
    uint32_t id,
    const char *app_id,
    const char *title,
    const uint8_t *pixels,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    struct wl_resource *resource
) {
    if (resource == NULL ||
        wl_resource_get_version(resource) < 2 ||
        pixels == NULL || width == 0 || height == 0 || stride == 0) {
        return;
    }

    size_t byte_size = (size_t)stride * (size_t)height;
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
    memcpy(mapped, pixels, byte_size);
    munmap(mapped, byte_size);

    agildo_shell_v1_send_toplevel_thumbnail_frame(
        resource,
        id,
        app_id ? app_id : "",
        title ? title : "",
        fd,
        DRM_FORMAT_ARGB8888,
        width,
        height,
        stride
    );
    close(fd);
}

void send_toplevel_thumbnail_to_resource(
    struct AgildoToplevel *toplevel,
    struct wl_resource *resource
) {
    if (toplevel == NULL || toplevel->xdg_toplevel == NULL) {
        return;
    }
    send_thumbnail_fd_to_resource(
        toplevel->id,
        toplevel->xdg_toplevel->app_id ? toplevel->xdg_toplevel->app_id : "",
        toplevel->xdg_toplevel->title ? toplevel->xdg_toplevel->title : "",
        toplevel->thumb_pixels,
        toplevel->thumb_width,
        toplevel->thumb_height,
        toplevel->thumb_stride,
        resource
    );
}

void send_xwayland_thumbnail_to_resource(
    struct AgildoXwaylandView *view,
    struct wl_resource *resource
) {
    if (view == NULL || view->xsurface == NULL) {
        return;
    }
    send_thumbnail_fd_to_resource(
        view->id,
        xwayland_effective_app_id(view->xsurface),
        view->xsurface->title ? view->xsurface->title : "",
        view->thumb_pixels,
        view->thumb_width,
        view->thumb_height,
        view->thumb_stride,
        resource
    );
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

void broadcast_xwayland_thumbnail(struct AgildoXwaylandView *view) {
    if (view == NULL || view->server == NULL || view->server->destroying ||
        view->thumb_pixels == NULL) {
        return;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &view->server->agildo_shell_resources, link) {
        if (wl_resource_get_version(client->resource) >= 2) {
            send_xwayland_thumbnail_to_resource(view, client->resource);
        }
    }
}

static bool encode_snapshot_to_thumbnail_pixels(
    struct AgildoServer *server,
    struct AgildoToplevelSnapshot *snap,
    uint8_t **pixels_io,
    uint32_t *w_io,
    uint32_t *h_io,
    uint32_t *stride_io
) {
    if (server == NULL || server->renderer == NULL || snap == NULL ||
        snap->buffer == NULL || pixels_io == NULL || w_io == NULL ||
        h_io == NULL || stride_io == NULL) {
        return false;
    }

    struct wlr_texture *tex = wlr_texture_from_buffer(server->renderer, snap->buffer);
    if (tex == NULL || tex->width == 0 || tex->height == 0) {
        if (tex != NULL) {
            wlr_texture_destroy(tex);
        }
        return false;
    }

    int src_x = (int)floor(snap->src_box.x);
    int src_y = (int)floor(snap->src_box.y);
    int src_w = (int)round(snap->src_box.width);
    int src_h = (int)round(snap->src_box.height);
    if (src_x < 0) src_x = 0;
    if (src_y < 0) src_y = 0;
    if (src_x >= (int)tex->width) src_x = 0;
    if (src_y >= (int)tex->height) src_y = 0;
    if (src_w <= 0 || src_x + src_w > (int)tex->width) {
        src_w = (int)tex->width - src_x;
    }
    if (src_h <= 0 || src_y + src_h > (int)tex->height) {
        src_h = (int)tex->height - src_y;
    }

    if (src_w <= 0 || src_h <= 0) {
        wlr_texture_destroy(tex);
        return false;
    }

    size_t src_stride = (size_t)src_w * 4u;
    uint8_t *src_pixels = malloc(src_stride * (size_t)src_h);
    if (src_pixels == NULL) {
        wlr_texture_destroy(tex);
        return false;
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
            wlr_texture_destroy(tex);
            return false;
        }
        swap_rb = true;
    }
    wlr_texture_destroy(tex);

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
    if (*pixels_io == NULL ||
        *w_io != (uint32_t)dst_w ||
        *h_io != (uint32_t)dst_h) {
        uint8_t *resized = realloc(*pixels_io, dst_bytes);
        if (resized == NULL) {
            free(src_pixels);
            return false;
        }
        *pixels_io = resized;
        *w_io = (uint32_t)dst_w;
        *h_io = (uint32_t)dst_h;
        *stride_io = dst_stride;
    }

    bool force_opaque = snap->is_opaque;

    for (int dy = 0; dy < dst_h; ++dy) {
        int sy0 = (dy * src_h) / dst_h;
        int sy1 = ((dy + 1) * src_h) / dst_h;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        if (sy1 > src_h) sy1 = src_h;

        uint8_t *dst_row = *pixels_io + (size_t)dy * dst_stride;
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
    return true;
}

void capture_and_broadcast_toplevel_thumbnail(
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

    struct AgildoToplevelSnapshot snap = {0};
    if (!capture_toplevel_snapshot(toplevel, 480, &snap) || snap.buffer == NULL) {
        return;
    }

    bool ok = encode_snapshot_to_thumbnail_pixels(
        toplevel->server,
        &snap,
        &toplevel->thumb_pixels,
        &toplevel->thumb_width,
        &toplevel->thumb_height,
        &toplevel->thumb_stride
    );
    wlr_buffer_unlock(snap.buffer);
    if (!ok) {
        return;
    }

    toplevel->last_thumb_capture_ms = now_ms;
    wlr_log(
        WLR_DEBUG,
        "[agildo:thumb] id=%u size=%dx%d force=%d",
        toplevel->id,
        (int)toplevel->thumb_width,
        (int)toplevel->thumb_height,
        force ? 1 : 0
    );
    broadcast_toplevel_thumbnail(toplevel);
}

void capture_and_broadcast_xwayland_thumbnail(
    struct AgildoXwaylandView *view,
    bool force
) {
    if (view == NULL || view->server == NULL ||
        view->server->destroying || !view->mapped || view->override_redirect) {
        return;
    }

    uint64_t now_ms = monotonic_ms_now();
    uint64_t interval_ms = view->minimized ? 350ULL : 1200ULL;
    if (!force && view->last_thumb_capture_ms > 0 &&
        (now_ms - view->last_thumb_capture_ms) < interval_ms) {
        return;
    }

    struct AgildoToplevelSnapshot snap = {0};
    if (!capture_xwayland_snapshot(view, 480, &snap) || snap.buffer == NULL) {
        return;
    }

    bool ok = encode_snapshot_to_thumbnail_pixels(
        view->server,
        &snap,
        &view->thumb_pixels,
        &view->thumb_width,
        &view->thumb_height,
        &view->thumb_stride
    );
    wlr_buffer_unlock(snap.buffer);
    if (!ok) {
        return;
    }

    view->last_thumb_capture_ms = now_ms;
    wlr_log(
        WLR_DEBUG,
        "[agildo:xw_thumb] id=%u size=%dx%d force=%d minimized=%d",
        view->id,
        (int)view->thumb_width,
        (int)view->thumb_height,
        force ? 1 : 0,
        view->minimized ? 1 : 0
    );
    broadcast_xwayland_thumbnail(view);
}

void set_tree_opacity_cb(
    struct wlr_scene_buffer *buffer,
    int sx,
    int sy,
    void *data
) {
    (void)sx;
    (void)sy;
    const float *alpha = data;
    if (buffer != NULL && alpha != NULL) {
        wlr_scene_buffer_set_opacity(buffer, *alpha);
    }
}

bool tick_toplevel_animations(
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

    struct AgildoXwaylandView *xw_anim = NULL;
    struct AgildoXwaylandView *xw_tmp = NULL;
    wl_list_for_each_safe(xw_anim, xw_tmp, &server->xwayland_views, link) {
        if (xw_anim->anim_kind == AGILDO_ANIM_NONE) {
            continue;
        }

        if (!xw_anim->anim_clock_started) {
            xw_anim->anim_start = *now;
            xw_anim->anim_clock_started = true;
            double first_t = xw_anim->anim_start_progress;
            if (first_t < 0.03) {
                first_t = 0.03;
            }
            apply_xwayland_genie_progress(xw_anim, first_t);
            any_active = true;
            continue;
        }

        double elapsed_ms =
            (double)(now->tv_sec - xw_anim->anim_start.tv_sec) * 1000.0 +
            (double)(now->tv_nsec - xw_anim->anim_start.tv_nsec) / 1000000.0;
        int duration = xw_anim->anim_duration_ms > 0 ? xw_anim->anim_duration_ms : 300;
        double span = 1.0 - xw_anim->anim_start_progress;
        if (span < 0.01) {
            span = 0.01;
        }
        double rem_duration = (double)duration * span;
        double t = xw_anim->anim_start_progress + span * (elapsed_ms / rem_duration);

        if (t >= 1.0) {
            enum AgildoAnimKind finished_kind = xw_anim->anim_kind;
            cancel_xwayland_animation(xw_anim);
            if (xw_anim->scene_tree != NULL) {
                if (finished_kind == AGILDO_ANIM_MINIMIZING) {
                    wlr_scene_node_set_enabled(&xw_anim->scene_tree->node, false);
                } else {
                    if (!xw_anim->maximized && !xw_anim->fullscreen) {
                        wlr_scene_node_set_position(
                            &xw_anim->scene_tree->node,
                            xw_anim->anim_restore_x,
                            xw_anim->anim_restore_y
                        );
                    }
                    wlr_scene_node_set_enabled(&xw_anim->scene_tree->node, true);
                    wlr_scene_node_raise_to_top(&xw_anim->scene_tree->node);
                }
            }
            wlr_log(
                WLR_DEBUG,
                "[agildo:xw_anim] id=%u type=%s done",
                xw_anim->id,
                finished_kind == AGILDO_ANIM_MINIMIZING ? "minimize" : "restore"
            );
        } else {
            apply_xwayland_genie_progress(xw_anim, t);
            any_active = true;
        }
    }

    struct AgildoOpenAnim *oanim = NULL;
    struct AgildoOpenAnim *otmp = NULL;
    wl_list_for_each_safe(oanim, otmp, &server->open_anims, link) {
        if (!oanim->clock_started) {
            oanim->start_time = *now;
            oanim->clock_started = true;
            any_active = true;
            continue;
        }

        double elapsed_ms =
            (double)(now->tv_sec - oanim->start_time.tv_sec) * 1000.0 +
            (double)(now->tv_nsec - oanim->start_time.tv_nsec) / 1000000.0;
        double duration = oanim->duration_ms > 0 ? (double)oanim->duration_ms : 160.0;
        double t = agildo_clamp01(elapsed_ms / duration);
        if (t >= 1.0) {
            uint32_t oid = oanim->toplevel != NULL ? oanim->toplevel->id : 0;
            wlr_log(WLR_DEBUG, "[agildo:open_anim] id=%u done", oid);
            if (oanim->toplevel != NULL) {
                cancel_toplevel_open_animation(oanim->toplevel, true);
            } else {
                destroy_open_anim(oanim);
            }
            continue;
        }

        double inv = 1.0 - t;
        double eased = 1.0 - inv * inv * inv;
        apply_open_anim_progress(oanim, eased);
        any_active = true;
    }

    struct AgildoSwitchAnim *sanim = NULL;
    struct AgildoSwitchAnim *stmp = NULL;
    wl_list_for_each_safe(sanim, stmp, &server->switch_anims, link) {
        if (!sanim->clock_started) {
            sanim->start_time = *now;
            sanim->clock_started = true;
            any_active = true;
            continue;
        }

        double elapsed_ms =
            (double)(now->tv_sec - sanim->start_time.tv_sec) * 1000.0 +
            (double)(now->tv_nsec - sanim->start_time.tv_nsec) / 1000000.0;
        double duration = sanim->duration_ms > 0 ? (double)sanim->duration_ms : 280.0;
        double t = agildo_clamp01(elapsed_ms / duration);
        if (t >= 1.0) {
            uint32_t sid = sanim->toplevel != NULL ? sanim->toplevel->id
                : (sanim->xwayland_view != NULL ? sanim->xwayland_view->id : 0);
            wlr_log(WLR_DEBUG, "[agildo:switch_anim] id=%u done", sid);
            if (sanim->toplevel != NULL) {
                cancel_toplevel_switch_animation(sanim->toplevel, true);
            } else if (sanim->xwayland_view != NULL) {
                cancel_xwayland_switch_animation(sanim->xwayland_view, true);
            } else {
                destroy_switch_anim(sanim);
            }
            continue;
        }

        apply_switch_anim_progress(sanim, t);
        any_active = true;
    }

    uint64_t now_ms =
        (uint64_t)now->tv_sec * 1000ULL + (uint64_t)(now->tv_nsec / 1000000L);
    struct AgildoMorphAnim *manim = NULL;
    struct AgildoMorphAnim *mtmp = NULL;
    wl_list_for_each_safe(manim, mtmp, &server->morph_anims, link) {
        if (manim->state == AGILDO_MORPH_WAITING_COMMIT) {
            if (manim->wait_start_ms > 0 &&
                (now_ms - manim->wait_start_ms) >= (uint64_t)manim->wait_timeout_ms) {
                begin_morph_animation_phase(manim, true);
            }
            any_active = true;
            continue;
        }

        if (!manim->clock_started) {
            manim->start_time = *now;
            manim->clock_started = true;
            any_active = true;
            continue;
        }

        double elapsed_ms =
            (double)(now->tv_sec - manim->start_time.tv_sec) * 1000.0 +
            (double)(now->tv_nsec - manim->start_time.tv_nsec) / 1000000.0;
        double duration = manim->duration_ms > 0 ? (double)manim->duration_ms : 160.0;
        double t = agildo_clamp01(elapsed_ms / duration);
        if (t >= 1.0) {
            uint32_t mid = manim->toplevel != NULL ? manim->toplevel->id : 0;
            wlr_log(
                WLR_DEBUG,
                "[agildo:morph_anim] id=%u type=%s done",
                mid,
                manim->is_maximize ? "maximize" : "unmaximize"
            );
            if (manim->toplevel != NULL) {
                cancel_toplevel_morph_animation(manim->toplevel, true);
            } else {
                destroy_morph_anim(manim);
            }
            continue;
        }

        double inv = 1.0 - t;
        double eased = 1.0 - inv * inv * inv * inv;
        apply_morph_anim_progress(manim, eased);
        any_active = true;
    }

    struct AgildoCloseAnim *canim = NULL;
    struct AgildoCloseAnim *ctmp = NULL;
    wl_list_for_each_safe(canim, ctmp, &server->close_anims, link) {
        if (!canim->clock_started) {
            canim->start_time = *now;
            canim->clock_started = true;
            any_active = true;
            continue;
        }

        double elapsed_ms =
            (double)(now->tv_sec - canim->start_time.tv_sec) * 1000.0 +
            (double)(now->tv_nsec - canim->start_time.tv_nsec) / 1000000.0;
        double duration = canim->duration_ms > 0 ? (double)canim->duration_ms : 160.0;
        double t = agildo_clamp01(elapsed_ms / duration);
        if (t >= 1.0) {
            wlr_log(WLR_DEBUG, "[agildo:close_anim] done");
            destroy_close_anim(canim);
            continue;
        }

        double inv = 1.0 - t;
        double eased = 1.0 - inv * inv * inv;
        double scale = 1.0 - 0.06 * eased;
        float alpha = (float)(1.0 - eased);
        int nw = (int)round((double)canim->start_box.width * scale);
        int nh = (int)round((double)canim->start_box.height * scale);
        if (nw < 1) nw = 1;
        if (nh < 1) nh = 1;
        int nx = canim->start_box.x + (canim->start_box.width - nw) / 2;
        int ny = canim->start_box.y + (canim->start_box.height - nh) / 2;

        if (canim->tree != NULL) {
            wlr_scene_node_set_position(&canim->tree->node, nx, ny);
        }
        if (canim->scene_buf != NULL) {
            wlr_scene_buffer_set_dest_size(canim->scene_buf, nw, nh);
            wlr_scene_buffer_set_opacity(canim->scene_buf, alpha);
        } else if (canim->fallback_rect != NULL) {
            wlr_scene_rect_set_size(canim->fallback_rect, nw, nh);
            const float col[4] = {0.10f * alpha, 0.11f * alpha, 0.14f * alpha, alpha};
            wlr_scene_rect_set_color(canim->fallback_rect, col);
        }
        any_active = true;
    }

    if (server->topbar_reveal.state == AGILDO_TOPBAR_REVEALING ||
        server->topbar_reveal.state == AGILDO_TOPBAR_RETRACTING) {
        struct AgildoTopbarReveal *tr = &server->topbar_reveal;
        if (!tr->clock_started) {
            tr->anim_start = *now;
            tr->clock_started = true;
            any_active = true;
        } else {
            double elapsed_ms =
                (double)(now->tv_sec - tr->anim_start.tv_sec) * 1000.0 +
                (double)(now->tv_nsec - tr->anim_start.tv_nsec) / 1000000.0;
            double duration = tr->duration_ms > 0 ? (double)tr->duration_ms : 180.0;
            double t = agildo_clamp01(elapsed_ms / duration);
            if (t >= 1.0) {
                tr->offset_y = tr->target_offset;
                bool revealed = (tr->state == AGILDO_TOPBAR_REVEALING);
                tr->state = revealed ? AGILDO_TOPBAR_REVEALED : AGILDO_TOPBAR_HIDDEN;
                tr->clock_started = false;
                if (!revealed) {
                    tr->suppress_window_push = false;
                }
                apply_topbar_reveal_positions(server);
                broadcast_topbar_reveal_state(server);
                uint32_t tid = tr->pushed_toplevel != NULL
                    ? tr->pushed_toplevel->id
                    : (tr->pushed_xwayland != NULL ? tr->pushed_xwayland->id : 0);
                wlr_log(
                    WLR_DEBUG,
                    "[agildo:topbar_reveal] id=%u %s",
                    tid,
                    revealed ? "revealed" : "hidden"
                );
                if (server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH) {
                    process_cursor_motion(server, (uint32_t)now_ms);
                }
            } else {
                double inv = 1.0 - t;
                double eased = 1.0 - inv * inv * inv;
                tr->offset_y = tr->start_offset +
                    (tr->target_offset - tr->start_offset) * eased;
                apply_topbar_reveal_positions(server);
                any_active = true;
            }
        }
    }

    if (server->dock_reveal.state == AGILDO_TOPBAR_REVEALING ||
        server->dock_reveal.state == AGILDO_TOPBAR_RETRACTING) {
        struct AgildoDockReveal *dr = &server->dock_reveal;
        if (!dr->clock_started) {
            dr->anim_start = *now;
            dr->clock_started = true;
            any_active = true;
        } else {
            double elapsed_ms =
                (double)(now->tv_sec - dr->anim_start.tv_sec) * 1000.0 +
                (double)(now->tv_nsec - dr->anim_start.tv_nsec) / 1000000.0;
            double default_dur =
                (dr->state == AGILDO_TOPBAR_RETRACTING) ? 300.0 : 260.0;
            double duration = dr->duration_ms > 0 ? (double)dr->duration_ms : default_dur;
            double t = agildo_clamp01(elapsed_ms / duration);
            if (t >= 1.0) {
                dr->offset_y = dr->target_offset;
                bool revealed = (dr->state == AGILDO_TOPBAR_REVEALING);
                dr->state = revealed ? AGILDO_TOPBAR_REVEALED : AGILDO_TOPBAR_HIDDEN;
                dr->clock_started = false;
                apply_dock_reveal_positions(server);
                uint32_t tid = dr->max_toplevel != NULL
                    ? dr->max_toplevel->id
                    : (dr->max_xwayland != NULL ? dr->max_xwayland->id : 0);
                wlr_log(
                    WLR_DEBUG,
                    "[agildo:dock_reveal] id=%u %s",
                    tid,
                    revealed ? "revealed" : "hidden"
                );
                if (server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH) {
                    process_cursor_motion(server, (uint32_t)now_ms);
                }
            } else {
                double eased = 0.0;
                if (dr->state == AGILDO_TOPBAR_RETRACTING) {
                    double inv_t = t;
                    eased = inv_t * inv_t * inv_t;
                } else {
                    double inv = 1.0 - t;
                    eased = 1.0 - inv * inv * inv;
                }
                dr->offset_y = dr->start_offset +
                    (dr->target_offset - dr->start_offset) * eased;
                apply_dock_reveal_positions(server);
                if (dr->state == AGILDO_TOPBAR_REVEALING &&
                    server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH &&
                    dr->dock != NULL && dr->dock->layer_surface != NULL) {
                    double hsx = 0.0;
                    double hsy = 0.0;
                    struct wlr_surface *hit_surf = NULL;
                    struct AgildoToplevel *hit_tl = NULL;
                    struct AgildoLayerSurface *hit_layer = NULL;
                    desktop_node_at(
                        server,
                        server->cursor->x,
                        server->cursor->y,
                        &hit_surf,
                        &hsx,
                        &hsy,
                        &hit_tl,
                        &hit_layer
                    );
                    if (hit_layer == dr->dock &&
                        server->seat->pointer_state.focused_surface !=
                            dr->dock->layer_surface->surface) {
                        process_cursor_motion(server, (uint32_t)now_ms);
                    }
                }
                any_active = true;
            }
        }
    }

    if (any_active) {
        mark_backdrop_dirty(server);
    }

    struct AgildoXwaylandView *xv = NULL;
    wl_list_for_each(xv, &server->xwayland_views, link) {
        if (!xv->open_fade_active || !xv->mapped || xv->scene_tree == NULL) {
            xv->open_fade_active = false;
            continue;
        }
        double elapsed_ms =
            (double)(now->tv_sec - xv->open_fade_start.tv_sec) * 1000.0 +
            (double)(now->tv_nsec - xv->open_fade_start.tv_nsec) / 1000000.0;
        double t = agildo_clamp01(elapsed_ms / 140.0);
        if (t >= 1.0) {
            float full_alpha = 1.0f;
            wlr_scene_node_for_each_buffer(&xv->scene_tree->node, set_tree_opacity_cb, &full_alpha);
            xv->open_fade_active = false;
        } else {
            double inv = 1.0 - t;
            float alpha = (float)(1.0 - inv * inv * inv);
            wlr_scene_node_for_each_buffer(&xv->scene_tree->node, set_tree_opacity_cb, &alpha);
            any_active = true;
        }
    }

    return any_active;
}
