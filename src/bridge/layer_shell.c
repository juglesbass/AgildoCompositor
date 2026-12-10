#include "wlr_internal.h"

void notify_surface_preferred_scale(
    struct wlr_surface *surface,
    struct AgildoOutput *output
) {
    if (surface == NULL || output == NULL || output->wlr_output == NULL) {
        return;
    }
    float scale = output->wlr_output->scale;
    if (scale <= 0.0f) {
        scale = 1.0f;
    }
    wlr_fractional_scale_v1_notify_scale(surface, (double)scale);
    wlr_surface_set_preferred_buffer_scale(surface, (int32_t)ceilf(scale));
}

struct AgildoOutput *get_popup_output(
    struct AgildoServer *server,
    struct wlr_xdg_popup *xdg_popup
) {
    if (server == NULL || xdg_popup == NULL) {
        return server != NULL ? get_primary_output(server) : NULL;
    }
    struct wlr_surface *cur = xdg_popup->parent;
    int depth = 0;
    while (cur != NULL && depth < 32) {
        struct wlr_surface *root_cur = wlr_surface_get_root_surface(cur);
        struct wlr_xdg_popup *parent_popup = wlr_xdg_popup_try_from_wlr_surface(root_cur);
        if (parent_popup == NULL) {
            cur = root_cur;
            break;
        }
        cur = parent_popup->parent;
        depth++;
    }
    struct AgildoOutput *output = NULL;
    if (cur != NULL) {
        struct wlr_xdg_surface *root_xdg = wlr_xdg_surface_try_from_wlr_surface(cur);
        struct AgildoToplevel *toplevel =
            (root_xdg != NULL && root_xdg->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL)
            ? toplevel_from_xdg_surface(root_xdg)
            : NULL;
        if (toplevel != NULL && toplevel->scene_tree != NULL) {
            output = get_toplevel_output(toplevel);
        } else {
            struct wlr_layer_surface_v1 *root_ls =
                wlr_layer_surface_v1_try_from_wlr_surface(cur);
            if (root_ls != NULL && root_ls->data != NULL) {
                struct AgildoLayerSurface *layer = root_ls->data;
                output = layer->output;
            }
        }
    }
    return output != NULL ? output : get_primary_output(server);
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

void arrange_layers(struct AgildoOutput *output) {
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
        update_xwayland_workarea(server);
    }

    if (server->topbar_reveal.state != AGILDO_TOPBAR_IDLE &&
        server->topbar_reveal.output == output) {
        if (find_maximized_dodge_toplevel(server, NULL, NULL, NULL, NULL)) {
            apply_topbar_reveal_positions(server);
        } else {
            reset_topbar_reveal(server, "arrange_layers");
        }
    } else if (server->topbar_reveal.state == AGILDO_TOPBAR_IDLE &&
               find_maximized_dodge_toplevel(server, NULL, NULL, NULL, NULL)) {
        sync_topbar_reveal_state(server);
    }
    if (server->dock_reveal.state != AGILDO_TOPBAR_IDLE &&
        server->dock_reveal.output == output) {
        sync_dock_reveal_state(server);
        if (server->dock_reveal.state != AGILDO_TOPBAR_IDLE) {
            apply_dock_reveal_positions(server);
        }
    } else if (server->dock_reveal.state == AGILDO_TOPBAR_IDLE) {
        sync_dock_reveal_state(server);
    }
    reapply_active_morph_layer_positions(server, output);
    mark_backdrop_dirty(server);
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
    } else if (layer->current_layer == ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY &&
               layer->layer_surface->current.keyboard_interactive ==
                   ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
        focus_layer_surface(layer);
    }
    mark_backdrop_dirty(layer->server);
    sync_topbar_reveal_state(layer->server);
}

static void layer_surface_unmap(struct wl_listener *listener, void *data) {
    struct AgildoLayerSurface *layer = wl_container_of(listener, layer, unmap);
    struct AgildoServer *server = layer->server;
    layer->mapped = false;

    if (layer->layer_surface != NULL) {
        detach_blur_node_for_surface(server, layer->layer_surface->surface);
    }
    detach_layer_from_morph_anims(server, layer);
    if (server->topbar_reveal.topbar == layer) {
        reset_topbar_reveal(server, "topbar_unmap");
    }
    if (server->dock_reveal.dock == layer) {
        reset_dock_reveal(server, "dock_unmap");
    }
    if (server->focused_layer == layer) {
        clear_layer_focus(server);
    }
    if (layer->output != NULL) {
        arrange_layers(layer->output);
    }
    mark_backdrop_dirty(server);
    sync_topbar_reveal_state(server);
}

static void attach_topbar_to_active_maximize_morph(
    struct AgildoServer *server,
    struct AgildoLayerSurface *layer
) {
    if (server == NULL || layer == NULL || server->destroying ||
        !layer_is_topbar(layer) || layer->layer_surface == NULL ||
        layer->layer_surface->current.exclusive_zone != 0 ||
        layer->output == NULL ||
        layer->scene_layer == NULL || layer->scene_layer->tree == NULL) {
        return;
    }

    int tbh = (int)layer->layer_surface->current.actual_height;
    if (tbh < 16) {
        tbh = (int)layer->layer_surface->current.desired_height;
    }
    if (tbh < 16) {
        tbh = 28;
    }

    struct wlr_box full_box = {0};
    if (!get_output_full_box(layer->output, &full_box)) {
        return;
    }
    int topbar_hidden_y = full_box.y - tbh;

    struct AgildoMorphAnim *anim = NULL;
    bool attached = false;
    wl_list_for_each(anim, &server->morph_anims, link) {
        if (anim->is_maximize && anim->output == layer->output && !anim->slide_topbar) {
            anim->slide_topbar = true;
            anim->topbar = layer;
            anim->topbar_start_y = layer->scene_layer->tree->node.y;
            anim->topbar_end_y = topbar_hidden_y;
            apply_morph_layer_positions(anim, anim->last_eased);
            attached = true;
        }
    }
    if (attached) {
        schedule_output_frames(server);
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
        if (wlr_ls->initial_commit) {
            notify_surface_preferred_scale(wlr_ls->surface, layer->output);
        }
        attach_topbar_to_active_maximize_morph(layer->server, layer);
        arrange_layers(layer->output);
        sync_topbar_reveal_state(layer->server);
    }
    mark_backdrop_dirty(layer->server);
}

static void layer_surface_destroy(struct wl_listener *listener, void *data) {
    struct AgildoLayerSurface *layer = wl_container_of(listener, layer, destroy);
    struct AgildoServer *server = layer->server;
    struct AgildoOutput *output = layer->output;

    if (layer->layer_surface != NULL) {
        detach_blur_node_for_surface(server, layer->layer_surface->surface);
    }
    detach_layer_from_morph_anims(server, layer);
    if (server->topbar_reveal.topbar == layer) {
        reset_topbar_reveal(server, "topbar_destroy");
    }
    if (server->dock_reveal.dock == layer) {
        reset_dock_reveal(server, "dock_destroy");
    }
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

void unconstrain_xdg_popup(
    struct AgildoServer *server,
    struct wlr_xdg_popup *xdg_popup
) {
    if (server == NULL || xdg_popup == NULL) {
        return;
    }

    struct wlr_surface *cur = xdg_popup->parent;
    int depth = 0;
    while (cur != NULL && depth < 32) {
        struct wlr_surface *root_cur = wlr_surface_get_root_surface(cur);
        struct wlr_xdg_popup *parent_popup = wlr_xdg_popup_try_from_wlr_surface(root_cur);
        if (parent_popup == NULL) {
            cur = root_cur;
            break;
        }
        cur = parent_popup->parent;
        depth++;
    }

    struct AgildoOutput *output = NULL;
    int base_x = 0;
    int base_y = 0;

    if (cur != NULL) {
        struct wlr_xdg_surface *root_xdg = wlr_xdg_surface_try_from_wlr_surface(cur);
        struct AgildoToplevel *toplevel =
            (root_xdg != NULL && root_xdg->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL)
            ? toplevel_from_xdg_surface(root_xdg)
            : NULL;
        if (toplevel != NULL && toplevel->scene_tree != NULL) {
            output = get_toplevel_output(toplevel);
            base_x = toplevel->scene_tree->node.x;
            base_y = toplevel->scene_tree->node.y;
        } else {
            struct wlr_layer_surface_v1 *root_ls =
                wlr_layer_surface_v1_try_from_wlr_surface(cur);
            if (root_ls != NULL && root_ls->data != NULL) {
                struct AgildoLayerSurface *layer = root_ls->data;
                output = layer->output;
                if (layer->scene_layer != NULL) {
                    base_x = layer->scene_layer->tree->node.x;
                    base_y = layer->scene_layer->tree->node.y;
                }
            }
        }
    }

    if (output == NULL) {
        output = get_primary_output(server);
    }

    struct wlr_box full_area = {0};
    if (output != NULL && get_output_full_box(output, &full_area)) {
        struct wlr_box box = {
            .x = full_area.x - base_x,
            .y = full_area.y - base_y,
            .width = full_area.width,
            .height = full_area.height,
        };
        wlr_xdg_popup_unconstrain_from_box(xdg_popup, &box);
    }
}

static void layer_popup_commit(struct wl_listener *listener, void *data) {
    struct AgildoLayerPopup *popup = wl_container_of(listener, popup, commit);
    if (popup == NULL || popup->xdg_popup == NULL || popup->xdg_popup->base == NULL) {
        return;
    }
    struct wlr_xdg_surface *xdg_surface = popup->xdg_popup->base;

    if (!xdg_surface->initial_commit) {
        return;
    }

    notify_surface_preferred_scale(
        xdg_surface->surface,
        get_popup_output(popup->server, popup->xdg_popup)
    );
    unconstrain_xdg_popup(popup->server, popup->xdg_popup);
    wlr_xdg_surface_schedule_configure(xdg_surface);
}

static void layer_popup_destroy(struct wl_listener *listener, void *data) {
    struct AgildoLayerPopup *popup = wl_container_of(listener, popup, destroy);
    if (popup->xdg_popup != NULL && popup->xdg_popup->base != NULL) {
        detach_blur_node_for_surface(popup->server, popup->xdg_popup->base->surface);
    }
    wl_list_remove(&popup->track.link);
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

    popup->server = layer->server;
    popup->xdg_popup = xdg_popup;
    popup->track.xdg_popup = xdg_popup;
    wl_list_insert(&layer->server->xdg_popups, &popup->track.link);
    if (layer->popups != NULL) {
        xdg_popup->base->data =
            wlr_scene_xdg_surface_create(layer->popups, xdg_popup->base);
    }

    popup->commit.notify = layer_popup_commit;
    wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);

    popup->destroy.notify = layer_popup_destroy;
    wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

void server_new_layer_surface(struct wl_listener *listener, void *data) {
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
    notify_surface_preferred_scale(layer_surface->surface, output);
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
