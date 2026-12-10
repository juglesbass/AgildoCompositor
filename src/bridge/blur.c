#include "wlr_internal.h"

void detach_blur_node_from_entry(
    struct AgildoBlurSurface *entry,
    bool destroy_node
) {
    if (entry == NULL) {
        return;
    }
    if (entry->blur_node_listener_active) {
        wl_list_remove(&entry->blur_node_destroy.link);
        wl_list_init(&entry->blur_node_destroy.link);
        entry->blur_node_listener_active = false;
    }
    struct wlr_scene_buffer *node = entry->blur_node;
    entry->blur_node = NULL;
    entry->blur_parent = NULL;
    if (node != NULL && destroy_node &&
        entry->server != NULL && entry->server->scene != NULL) {
        wlr_scene_buffer_set_buffer(node, NULL);
        if (!entry->server->destroying) {
            wlr_scene_node_destroy(&node->node);
        }
    }
    entry->dirty = true;
}

static void blur_node_handle_destroy(struct wl_listener *listener, void *data) {
    (void)data;
    struct AgildoBlurSurface *entry =
        wl_container_of(listener, entry, blur_node_destroy);
    detach_blur_node_from_entry(entry, false);
}

void blur_surface_handle_unmap(struct wl_listener *listener, void *data) {
    (void)data;
    struct AgildoBlurSurface *entry =
        wl_container_of(listener, entry, surface_unmap);
    struct AgildoServer *server = entry->server;
    detach_blur_node_from_entry(entry, true);
    if (server != NULL && !server->destroying) {
        schedule_output_frames(server);
    }
}

void destroy_blur_surface_entry(struct AgildoBlurSurface *entry) {
    if (entry == NULL) {
        return;
    }
    wl_list_remove(&entry->surface_destroy.link);
    wl_list_remove(&entry->surface_unmap.link);
    wl_list_remove(&entry->link);

    detach_blur_node_from_entry(entry, true);
    for (int i = 0; i < 2; ++i) {
        if (entry->blur_buf[i] != NULL) {
            wlr_buffer_unlock(entry->blur_buf[i]);
            entry->blur_buf[i] = NULL;
        }
    }
    free(entry);
}

void destroy_all_blur_surfaces(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    struct AgildoBlurSurface *entry = NULL;
    struct AgildoBlurSurface *tmp = NULL;
    wl_list_for_each_safe(entry, tmp, &server->blur_surfaces, link) {
        destroy_blur_surface_entry(entry);
    }
}

void destroy_output_blur_resources(struct AgildoOutput *output) {
    if (output == NULL) {
        return;
    }
    struct AgildoBlurContext *blur_ctx =
        output->server != NULL ? &output->server->blur : NULL;
    agildo_blur_pyramid_finish(blur_ctx, &output->blur.pyramid);
    if (output->blur.backdrop_buf != NULL) {
        wlr_buffer_unlock(output->blur.backdrop_buf);
        output->blur.backdrop_buf = NULL;
    }
    output->blur.backdrop_w = 0;
    output->blur.backdrop_h = 0;
    output->blur.last_backdrop_seq = 0;
}

void blur_surface_handle_destroy(struct wl_listener *listener, void *data) {
    (void)data;
    struct AgildoBlurSurface *entry =
        wl_container_of(listener, entry, surface_destroy);
    destroy_blur_surface_entry(entry);
}

struct AgildoBlurSurface *find_blur_surface_entry(
    struct AgildoServer *server,
    struct wlr_surface *surface
) {
    struct AgildoBlurSurface *entry = NULL;
    wl_list_for_each(entry, &server->blur_surfaces, link) {
        if (entry->surface == surface) {
            return entry;
        }
    }
    return NULL;
}

void detach_blur_node_for_surface(
    struct AgildoServer *server,
    struct wlr_surface *surface
) {
    if (server == NULL || surface == NULL) {
        return;
    }
    struct AgildoBlurSurface *entry = find_blur_surface_entry(server, surface);
    if (entry != NULL) {
        detach_blur_node_from_entry(entry, true);
    }
}

static struct wlr_buffer *alloc_persistent_gpu_buffer(
    struct AgildoServer *server,
    int px_w,
    int px_h
) {
    if (server == NULL || server->renderer == NULL || server->allocator == NULL ||
        px_w <= 0 || px_h <= 0) {
        return NULL;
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

    const struct wlr_drm_format *candidates[2] = {
        tex_formats != NULL ? wlr_drm_format_set_get(tex_formats, DRM_FORMAT_ARGB8888) : NULL,
        &fallback_argb,
    };

    for (size_t i = 0; i < 2; ++i) {
        if (candidates[i] == NULL) {
            continue;
        }
        struct wlr_buffer *buf =
            wlr_allocator_create_buffer(server->allocator, px_w, px_h, candidates[i]);
        if (buf == NULL) {
            continue;
        }
        if (wlr_gles2_renderer_get_buffer_fbo(server->renderer, buf) != 0) {
            wlr_buffer_lock(buf);
            wlr_buffer_drop(buf);
            return buf;
        }
        wlr_buffer_drop(buf);
    }
    return NULL;
}

struct AgildoBackdropDrawCtx {
    struct wlr_render_pass *pass;
    double base_x;
    double base_y;
    double scale_x;
    double scale_y;
    int dst_w;
    int dst_h;
};

static void render_surface_into_backdrop_pass(
    struct wlr_surface *surface,
    int sx,
    int sy,
    void *data
) {
    struct AgildoBackdropDrawCtx *ctx = data;
    if (surface == NULL || surface->current.width <= 0 || surface->current.height <= 0) {
        return;
    }
    struct wlr_texture *tex = wlr_surface_get_texture(surface);
    if (tex == NULL) {
        return;
    }

    double lx = (ctx->base_x + (double)sx) * ctx->scale_x;
    double ly = (ctx->base_y + (double)sy) * ctx->scale_y;
    int x0 = (int)round(lx);
    int y0 = (int)round(ly);
    int x1 = (int)round(lx + (double)surface->current.width * ctx->scale_x);
    int y1 = (int)round(ly + (double)surface->current.height * ctx->scale_y);
    struct wlr_box dst = {x0, y0, x1 - x0, y1 - y0};
    if (dst.width <= 0 || dst.height <= 0 ||
        dst.x + dst.width <= 0 || dst.y + dst.height <= 0 ||
        dst.x >= ctx->dst_w || dst.y >= ctx->dst_h) {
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
            .dst_box = dst,
            .transform = wlr_output_transform_invert(surface->current.transform),
            .filter_mode = WLR_SCALE_FILTER_BILINEAR,
            .blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
        }
    );
}

void apply_blur_node_presentation(struct AgildoBlurSurface *entry) {
    if (entry == NULL || entry->blur_node == NULL) {
        return;
    }
    int px = entry->has_anim_rect ? entry->anim_x : entry->x;
    int py = entry->has_anim_rect ? entry->anim_y : entry->y;
    int pw = entry->has_anim_rect ? entry->anim_width : entry->width;
    int ph = entry->has_anim_rect ? entry->anim_height : entry->height;
    if (pw < 1) pw = 1;
    if (ph < 1) ph = 1;
    float op = entry->opacity;
    if (op < 0.0f) op = 0.0f;
    if (op > 1.0f) op = 1.0f;

    wlr_scene_node_set_position(&entry->blur_node->node, px, py);
    wlr_scene_buffer_set_dest_size(entry->blur_node, pw, ph);
    wlr_scene_buffer_set_opacity(entry->blur_node, op);
    wlr_scene_node_set_enabled(&entry->blur_node->node, op > 0.001f);
}

static bool resolve_blur_target(
    struct AgildoBlurSurface *entry,
    struct wlr_scene_tree **out_parent,
    struct wlr_scene_node **out_below_node,
    struct AgildoOutput **out_output,
    int *out_layout_x,
    int *out_layout_y,
    bool *out_visible
) {
    *out_parent = NULL;
    *out_below_node = NULL;
    *out_output = NULL;
    *out_layout_x = 0;
    *out_layout_y = 0;
    *out_visible = false;

    if (entry == NULL || entry->surface == NULL) {
        return false;
    }

    struct wlr_layer_surface_v1 *ls =
        wlr_layer_surface_v1_try_from_wlr_surface(entry->surface);
    if (ls != NULL && ls->data != NULL) {
        struct AgildoLayerSurface *layer = ls->data;
        if (layer->scene_layer == NULL || layer->scene_layer->tree == NULL ||
            layer->layer_surface == NULL || layer->layer_surface->surface == NULL) {
            return false;
        }
        *out_parent = layer->scene_layer->tree;
        *out_output = layer->output;
        int nx = 0;
        int ny = 0;
        if (wlr_scene_node_coords(&layer->scene_layer->tree->node, &nx, &ny)) {
            *out_layout_x = nx + entry->x;
            *out_layout_y = ny + entry->y;
        } else {
            *out_layout_x = layer->scene_layer->tree->node.x + entry->x;
            *out_layout_y = layer->scene_layer->tree->node.y + entry->y;
        }
        *out_visible = layer->mapped &&
            layer->layer_surface->surface->mapped &&
            layer->scene_layer->tree->node.enabled &&
            entry->enabled &&
            entry->width >= 4 && entry->height >= 4;
        if (*out_visible && layer->output != NULL) {
            struct wlr_box out_box = {0};
            if (get_output_full_box(layer->output, &out_box) &&
                (*out_layout_x + entry->width <= out_box.x ||
                 *out_layout_y + entry->height <= out_box.y ||
                 *out_layout_x >= out_box.x + out_box.width ||
                 *out_layout_y >= out_box.y + out_box.height)) {
                *out_visible = false;
            }
        }
        return true;
    }

    struct wlr_xdg_surface *xdg = wlr_xdg_surface_try_from_wlr_surface(entry->surface);
    if (xdg != NULL && xdg->data != NULL) {
        if (xdg->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL) {
            struct AgildoToplevel *tl = toplevel_from_xdg_surface(xdg);
            if (tl == NULL || tl->scene_tree == NULL || xdg->surface == NULL) {
                return false;
            }
            if (tl->open_anim != NULL && tl->open_anim->tree != NULL) {
                *out_parent = tl->open_anim->tree;
                *out_below_node = tl->open_anim->scene_buf != NULL
                    ? &tl->open_anim->scene_buf->node
                    : (tl->open_anim->fallback_rect != NULL
                        ? &tl->open_anim->fallback_rect->node
                        : NULL);
                *out_output = get_toplevel_output(tl);
                *out_layout_x = tl->open_anim->tree->node.x + entry->x;
                *out_layout_y = tl->open_anim->tree->node.y + entry->y;
                *out_visible = tl->mapped && !tl->minimized &&
                    xdg->surface->mapped &&
                    entry->enabled && entry->width >= 4 && entry->height >= 4;
                return true;
            }
            *out_parent = tl->scene_tree;
            *out_below_node = tl->xdg_tree != NULL ? &tl->xdg_tree->node : NULL;
            *out_output = get_toplevel_output(tl);
            *out_layout_x = tl->scene_tree->node.x + entry->x;
            *out_layout_y = tl->scene_tree->node.y + entry->y;
            *out_visible = tl->mapped && !tl->minimized &&
                tl->scene_tree->node.enabled &&
                xdg->surface->mapped &&
                tl->anim_kind == AGILDO_ANIM_NONE &&
                tl->morph_anim == NULL &&
                entry->enabled && entry->width >= 4 && entry->height >= 4;
            return true;
        }
        if (xdg->role == WLR_XDG_SURFACE_ROLE_POPUP) {
            struct wlr_scene_tree *ptree = xdg->data;
            if (ptree == NULL || xdg->surface == NULL) {
                return false;
            }
            *out_parent = ptree;
            struct AgildoServer *srv = entry->server;
            *out_output = srv != NULL ? get_popup_output(srv, xdg->popup) : NULL;
            int nx = 0;
            int ny = 0;
            if (wlr_scene_node_coords(&ptree->node, &nx, &ny)) {
                *out_layout_x = nx + entry->x;
                *out_layout_y = ny + entry->y;
            }
            *out_visible = xdg->surface->mapped &&
                ptree->node.enabled &&
                entry->enabled &&
                entry->width >= 4 && entry->height >= 4;
            return true;
        }
    }
    return false;
}

static bool render_output_backdrop_for_blur(
    struct AgildoOutput *output,
    int bd_w,
    int bd_h,
    int eff_w,
    int eff_h,
    const struct wlr_box *out_box,
    uint32_t max_strength
) {
    struct AgildoServer *server = output->server;
    if (output->blur.backdrop_buf == NULL ||
        output->blur.backdrop_w != bd_w ||
        output->blur.backdrop_h != bd_h) {
        if (output->blur.backdrop_buf != NULL) {
            wlr_buffer_unlock(output->blur.backdrop_buf);
            output->blur.backdrop_buf = NULL;
        }
        output->blur.backdrop_buf = alloc_persistent_gpu_buffer(server, bd_w, bd_h);
        if (output->blur.backdrop_buf == NULL) {
            output->blur.backdrop_w = 0;
            output->blur.backdrop_h = 0;
            return false;
        }
        output->blur.backdrop_w = bd_w;
        output->blur.backdrop_h = bd_h;
    }

    struct wlr_render_pass *pass =
        wlr_renderer_begin_buffer_pass(server->renderer, output->blur.backdrop_buf, NULL);
    if (pass == NULL) {
        return false;
    }

    wlr_render_pass_add_rect(
        pass,
        &(struct wlr_render_rect_options){
            .box = {0, 0, bd_w, bd_h},
            .color = {23.0f / 255.0f, 26.0f / 255.0f, 31.0f / 255.0f, 1.0f},
            .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
        }
    );

    if (server->wallpaper_buffer != NULL && server->wallpaper_blur_tex == NULL) {
        server->wallpaper_blur_tex =
            wlr_texture_from_buffer(server->renderer, server->wallpaper_buffer);
    }
    if (server->wallpaper_blur_tex != NULL) {
        double buf_w = (double)server->wallpaper_blur_tex->width;
        double buf_h = (double)server->wallpaper_blur_tex->height;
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
        wlr_render_pass_add_texture(
            pass,
            &(struct wlr_render_texture_options){
                .texture = server->wallpaper_blur_tex,
                .src_box = src_box,
                .dst_box = {0, 0, bd_w, bd_h},
                .filter_mode = WLR_SCALE_FILTER_BILINEAR,
                .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
            }
        );
    }

    double sx_ratio = (double)bd_w / (double)eff_w;
    double sy_ratio = (double)bd_h / (double)eff_h;

    static const enum zwlr_layer_shell_v1_layer bg_layers[2] = {
        ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND,
        ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM,
    };
    for (size_t li = 0; li < 2; ++li) {
        struct AgildoLayerSurface *ls = NULL;
        wl_list_for_each(ls, &output->layers[bg_layers[li]], link) {
            if (!ls->mapped || ls->layer_surface == NULL ||
                ls->scene_layer == NULL || ls->scene_layer->tree == NULL) {
                continue;
            }
            struct AgildoBackdropDrawCtx dctx = {
                .pass = pass,
                .base_x = (double)(ls->scene_layer->tree->node.x - out_box->x),
                .base_y = (double)(ls->scene_layer->tree->node.y - out_box->y),
                .scale_x = sx_ratio,
                .scale_y = sy_ratio,
                .dst_w = bd_w,
                .dst_h = bd_h,
            };
            wlr_layer_surface_v1_for_each_surface(
                ls->layer_surface, render_surface_into_backdrop_pass, &dctx
            );
        }
    }

    if (server->windows_tree != NULL) {
        struct wlr_scene_node *child = NULL;
        wl_list_for_each(child, &server->windows_tree->children, link) {
            if (!child->enabled || child->data == NULL) {
                continue;
            }
            struct AgildoSceneData *sd = (struct AgildoSceneData *)child->data;
            if (sd->kind == AGILDO_NODE_TOPLEVEL) {
                struct AgildoToplevel *t = (struct AgildoToplevel *)sd->ptr;
                if (t == NULL || !t->mapped || t->minimized || t->scene_tree == NULL ||
                    t->anim_kind != AGILDO_ANIM_NONE || t->morph_anim != NULL ||
                    t->open_anim != NULL || t->xdg_toplevel == NULL ||
                    t->xdg_toplevel->base == NULL) {
                    continue;
                }
                struct wlr_box geo = t->xdg_toplevel->base->geometry;
                struct AgildoBackdropDrawCtx dctx = {
                    .pass = pass,
                    .base_x = (double)(t->scene_tree->node.x - geo.x - out_box->x),
                    .base_y = (double)(t->scene_tree->node.y - geo.y - out_box->y),
                    .scale_x = sx_ratio,
                    .scale_y = sy_ratio,
                    .dst_w = bd_w,
                    .dst_h = bd_h,
                };
                wlr_xdg_surface_for_each_surface(
                    t->xdg_toplevel->base, render_surface_into_backdrop_pass, &dctx
                );
            } else if (sd->kind == AGILDO_NODE_XWAYLAND) {
                struct AgildoXwaylandView *xv = (struct AgildoXwaylandView *)sd->ptr;
                if (xv == NULL || !xv->mapped || xv->minimized || xv->override_redirect ||
                    xv->scene_tree == NULL || xv->anim_kind != AGILDO_ANIM_NONE ||
                    xv->xsurface == NULL || xv->xsurface->surface == NULL) {
                    continue;
                }
                double vs = xv->visual_scale > 0.0f ? (double)xv->visual_scale : 1.0;
                struct AgildoBackdropDrawCtx dctx = {
                    .pass = pass,
                    .base_x = (double)(xv->scene_tree->node.x - out_box->x) / vs,
                    .base_y = (double)(xv->scene_tree->node.y - out_box->y) / vs,
                    .scale_x = sx_ratio * vs,
                    .scale_y = sy_ratio * vs,
                    .dst_w = bd_w,
                    .dst_h = bd_h,
                };
                wlr_surface_for_each_surface(
                    xv->xsurface->surface, render_surface_into_backdrop_pass, &dctx
                );
            }
        }
    }

    if (!wlr_render_pass_submit(pass)) {
        return false;
    }

    struct wlr_texture *bd_tex =
        wlr_texture_from_buffer(server->renderer, output->blur.backdrop_buf);
    if (bd_tex == NULL) {
        return false;
    }
    bool kawase_ok = agildo_blur_run_kawase(
        &server->blur, &output->blur.pyramid, bd_tex, max_strength
    );
    wlr_texture_destroy(bd_tex);
    return kawase_ok;
}

void update_output_blur_regions(struct AgildoOutput *output) {
    if (output == NULL || output->wlr_output == NULL ||
        output->server == NULL || output->server->destroying ||
        output->server->scene == NULL) {
        return;
    }
    struct AgildoServer *server = output->server;
    if (!server->blur.available ||
        wlr_scene_get_scene_output(server->scene, output->wlr_output) == NULL) {
        return;
    }

    int eff_w = 0;
    int eff_h = 0;
    wlr_output_effective_resolution(output->wlr_output, &eff_w, &eff_h);
    if (eff_w <= 0 || eff_h <= 0) {
        return;
    }
    struct wlr_box out_box = {0};
    if (!get_output_full_box(output, &out_box)) {
        return;
    }

    bool any_visible = false;
    bool need_reblur = false;
    uint32_t max_strength = 2;

    struct AgildoBlurSurface *entry = NULL;
    struct AgildoBlurSurface *tmp = NULL;
    wl_list_for_each_safe(entry, tmp, &server->blur_surfaces, link) {
        struct wlr_scene_tree *parent = NULL;
        struct wlr_scene_node *below = NULL;
        struct AgildoOutput *target_out = NULL;
        int lx = 0;
        int ly = 0;
        bool visible = false;
        if (!resolve_blur_target(entry, &parent, &below, &target_out, &lx, &ly, &visible)) {
            if (entry->blur_node != NULL) {
                detach_blur_node_from_entry(entry, true);
            }
            continue;
        }
        if (target_out != NULL && target_out != output) {
            continue;
        }
        if (!visible) {
            if (entry->blur_node != NULL) {
                wlr_scene_node_set_enabled(&entry->blur_node->node, false);
            }
            continue;
        }

        any_visible = true;
        if (entry->strength > max_strength) {
            max_strength = entry->strength;
        }
        if (entry->dirty ||
            entry->last_layout_x != lx ||
            entry->last_layout_y != ly ||
            entry->last_rendered_seq != server->backdrop_dirty_seq) {
            need_reblur = true;
        }
    }

    if (!any_visible) {
        return;
    }

    if (output->blur.last_backdrop_seq != server->backdrop_dirty_seq ||
        output->blur.pyramid.tex[0] == 0) {
        float scale = output->wlr_output->scale > 0.0f ? output->wlr_output->scale : 1.0f;
        int bd_w = (int)round((double)eff_w * (double)scale);
        int bd_h = (int)round((double)eff_h * (double)scale);
        if (bd_w > 1920 || bd_h > 1080) {
            double rx = 1920.0 / (double)bd_w;
            double ry = 1080.0 / (double)bd_h;
            double r = rx < ry ? rx : ry;
            bd_w = (int)round((double)bd_w * r);
            bd_h = (int)round((double)bd_h * r);
        }
        if (bd_w < 32) bd_w = 32;
        if (bd_h < 32) bd_h = 32;

        if (!render_output_backdrop_for_blur(
                output, bd_w, bd_h, eff_w, eff_h, &out_box, max_strength)) {
            return;
        }
        output->blur.last_backdrop_seq = server->backdrop_dirty_seq;
        need_reblur = true;
    }

    if (!need_reblur) {
        return;
    }

    float scale = output->wlr_output->scale > 0.0f ? output->wlr_output->scale : 1.0f;
    wl_list_for_each_safe(entry, tmp, &server->blur_surfaces, link) {
        struct wlr_scene_tree *parent = NULL;
        struct wlr_scene_node *below = NULL;
        struct AgildoOutput *target_out = NULL;
        int lx = 0;
        int ly = 0;
        bool visible = false;
        if (!resolve_blur_target(entry, &parent, &below, &target_out, &lx, &ly, &visible)) {
            continue;
        }
        if ((target_out != NULL && target_out != output) || !visible || parent == NULL) {
            continue;
        }

        if (!entry->dirty &&
            entry->last_layout_x == lx &&
            entry->last_layout_y == ly &&
            entry->last_rendered_seq == server->backdrop_dirty_seq) {
            continue;
        }

        int px_w = (int)round((double)entry->width * (double)scale);
        int px_h = (int)round((double)entry->height * (double)scale);
        if (px_w > 1920 || px_h > 1080) {
            double rx = 1920.0 / (double)px_w;
            double ry = 1080.0 / (double)px_h;
            double r = rx < ry ? rx : ry;
            px_w = (int)round((double)px_w * r);
            px_h = (int)round((double)px_h * r);
        }
        if (px_w < 4) px_w = 4;
        if (px_h < 4) px_h = 4;

        if (entry->blur_node != NULL && entry->blur_parent != parent) {
            detach_blur_node_from_entry(entry, true);
        }

        if (entry->blur_buf[0] == NULL || entry->blur_buf[1] == NULL ||
            entry->blur_buf_w != px_w || entry->blur_buf_h != px_h) {
            if (entry->blur_node != NULL) {
                wlr_scene_buffer_set_buffer(entry->blur_node, NULL);
            }
            for (int i = 0; i < 2; ++i) {
                if (entry->blur_buf[i] != NULL) {
                    wlr_buffer_unlock(entry->blur_buf[i]);
                    entry->blur_buf[i] = NULL;
                }
                entry->blur_buf[i] = alloc_persistent_gpu_buffer(server, px_w, px_h);
            }
            entry->blur_buf_w = px_w;
            entry->blur_buf_h = px_h;
            entry->active_buf = 0;
        }
        if (entry->blur_buf[0] == NULL || entry->blur_buf[1] == NULL) {
            continue;
        }

        int next_idx = 1 - entry->active_buf;
        if (entry->blur_buf[next_idx] == NULL) {
            continue;
        }
        float u0 = (float)(lx - out_box.x) / (float)eff_w;
        float v0 = (float)(ly - out_box.y) / (float)eff_h;
        float du = (float)entry->width / (float)eff_w;
        float dv = (float)entry->height / (float)eff_h;
        float rad_px = (float)entry->corner_radius * ((float)px_w / (float)entry->width);

        if (!agildo_blur_render_rounded_region(
                &server->blur,
                &output->blur.pyramid,
                entry->blur_buf[next_idx],
                u0,
                v0,
                du,
                dv,
                rad_px)) {
            continue;
        }

        if (entry->blur_node == NULL) {
            entry->blur_node = wlr_scene_buffer_create(parent, entry->blur_buf[next_idx]);
            if (entry->blur_node == NULL) {
                continue;
            }
            entry->blur_parent = parent;
            entry->blur_node_destroy.notify = blur_node_handle_destroy;
            wl_signal_add(&entry->blur_node->node.events.destroy, &entry->blur_node_destroy);
            entry->blur_node_listener_active = true;
            if (below != NULL) {
                wlr_scene_node_place_below(&entry->blur_node->node, below);
            } else {
                wlr_scene_node_lower_to_bottom(&entry->blur_node->node);
            }
        } else {
            wlr_scene_buffer_set_buffer(entry->blur_node, entry->blur_buf[next_idx]);
        }

        entry->active_buf = next_idx;
        wlr_scene_buffer_set_filter_mode(entry->blur_node, WLR_SCALE_FILTER_BILINEAR);
        apply_blur_node_presentation(entry);

        entry->dirty = false;
        entry->last_layout_x = lx;
        entry->last_layout_y = ly;
        entry->last_rendered_seq = server->backdrop_dirty_seq;
    }
}
