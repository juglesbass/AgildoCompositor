#include "wlr_internal.h"

void mark_backdrop_dirty(struct AgildoServer *server) {
    if (server != NULL && !server->destroying) {
        server->backdrop_dirty_seq++;
    }
}

bool layer_is_topbar(struct AgildoLayerSurface *layer) {
    if (layer == NULL || !layer->mapped || layer->layer_surface == NULL ||
        layer->scene_layer == NULL || layer->scene_layer->tree == NULL ||
        layer->current_layer != ZWLR_LAYER_SHELL_V1_LAYER_TOP) {
        return false;
    }
    uint32_t anchor = layer->layer_surface->current.anchor;
    if ((anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) == 0 ||
        (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM) != 0) {
        return false;
    }
    if (layer->layer_surface->namespace != NULL &&
        strcmp(layer->layer_surface->namespace, "agildodock-topbar") == 0) {
        return true;
    }
    int h = (int)layer->layer_surface->current.actual_height;
    if (h <= 0) {
        h = (int)layer->layer_surface->current.desired_height;
    }
    return h >= 16 && h <= 64;
}

struct AgildoLayerSurface *find_output_topbar_layer(
    struct AgildoOutput *output
) {
    if (output == NULL) {
        return NULL;
    }
    struct AgildoLayerSurface *layer = NULL;
    wl_list_for_each(layer, &output->layers[ZWLR_LAYER_SHELL_V1_LAYER_TOP], link) {
        if (layer_is_topbar(layer)) {
            return layer;
        }
    }
    return NULL;
}

static bool has_fullscreen_on_output(
    struct AgildoServer *server,
    struct AgildoOutput *output
) {
    if (server == NULL || output == NULL) {
        return false;
    }
    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        if (t->mapped && !t->minimized && t->fullscreen &&
            get_toplevel_output(t) == output) {
            return true;
        }
    }
    struct AgildoXwaylandView *xv = NULL;
    wl_list_for_each(xv, &server->xwayland_views, link) {
        if (xv->mapped && !xv->minimized && !xv->override_redirect &&
            xv->fullscreen && get_xwayland_output(xv) == output) {
            return true;
        }
    }
    return false;
}

static bool has_open_topbar_popup(
    struct AgildoServer *server,
    struct AgildoOutput *output,
    struct AgildoLayerSurface *topbar
) {
    if (server == NULL || output == NULL) {
        return false;
    }
    struct wlr_box full = {0};
    get_output_full_box(output, &full);

    struct AgildoLayerSurface *layer = NULL;
    wl_list_for_each(layer, &output->layers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY], link) {
        if (!layer->mapped || layer->layer_surface == NULL) {
            continue;
        }
        const char *ns = layer->layer_surface->namespace;
        bool is_topbar_scope =
            (ns != NULL && strstr(ns, "agildodock-topbar-popup") != NULL);
        bool interactive =
            (layer->layer_surface->current.keyboard_interactive !=
                ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        int lh = (int)layer->layer_surface->current.actual_height;
        if ((is_topbar_scope || interactive) && (full.height <= 0 || lh < full.height - 20)) {
            return true;
        }
    }

    if (topbar != NULL && topbar->layer_surface != NULL &&
        topbar->layer_surface->surface != NULL) {
        struct wlr_surface *tb_surf = topbar->layer_surface->surface;
        struct AgildoTrackedPopup *tp = NULL;
        wl_list_for_each(tp, &server->xdg_popups, link) {
            if (tp->xdg_popup != NULL && tp->xdg_popup->base != NULL &&
                tp->xdg_popup->base->surface != NULL &&
                tp->xdg_popup->base->surface->mapped &&
                tp->xdg_popup->parent == tb_surf) {
                return true;
            }
        }
    }
    return false;
}

bool find_maximized_dodge_toplevel(
    struct AgildoServer *server,
    struct AgildoOutput **out_output,
    struct AgildoLayerSurface **out_topbar,
    struct AgildoToplevel **out_toplevel,
    struct AgildoXwaylandView **out_xwayland
) {
    if (out_output != NULL) *out_output = NULL;
    if (out_topbar != NULL) *out_topbar = NULL;
    if (out_toplevel != NULL) *out_toplevel = NULL;
    if (out_xwayland != NULL) *out_xwayland = NULL;
    if (server == NULL || server->destroying) {
        return false;
    }

    struct AgildoToplevel *cand_tl = NULL;
    struct AgildoXwaylandView *cand_xv = NULL;
    if (server->focused_toplevel != NULL && server->focused_toplevel->mapped &&
        !server->focused_toplevel->minimized) {
        cand_tl = server->focused_toplevel;
    } else if (server->focused_xwayland != NULL && server->focused_xwayland->mapped &&
               !server->focused_xwayland->minimized &&
               !server->focused_xwayland->override_redirect) {
        cand_xv = server->focused_xwayland;
    } else {
        cand_tl = find_next_visible_toplevel(server, NULL);
        if (cand_tl == NULL) {
            cand_xv = find_next_visible_xwayland(server, NULL);
        }
    }

    struct AgildoOutput *output = NULL;
    if (cand_tl != NULL) {
        if (!cand_tl->mapped || cand_tl->minimized || !cand_tl->maximized ||
            cand_tl->fullscreen || cand_tl->anim_kind != AGILDO_ANIM_NONE ||
            cand_tl->open_anim != NULL || cand_tl->morph_anim != NULL) {
            return false;
        }
        output = get_toplevel_output(cand_tl);
    } else if (cand_xv != NULL) {
        if (!cand_xv->mapped || cand_xv->minimized || cand_xv->override_redirect ||
            !cand_xv->maximized || cand_xv->fullscreen ||
            cand_xv->anim_kind != AGILDO_ANIM_NONE) {
            return false;
        }
        output = get_xwayland_output(cand_xv);
    } else {
        return false;
    }

    if (output == NULL || has_fullscreen_on_output(server, output)) {
        return false;
    }

    struct AgildoLayerSurface *topbar = find_output_topbar_layer(output);
    if (topbar == NULL || topbar->layer_surface == NULL ||
        topbar->layer_surface->current.exclusive_zone != 0) {
        return false;
    }

    if (out_output != NULL) *out_output = output;
    if (out_topbar != NULL) *out_topbar = topbar;
    if (out_toplevel != NULL) *out_toplevel = cand_tl;
    if (out_xwayland != NULL) *out_xwayland = cand_xv;
    return true;
}

void apply_topbar_reveal_positions(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoTopbarReveal *tr = &server->topbar_reveal;
    if (tr->state == AGILDO_TOPBAR_IDLE || tr->output == NULL ||
        tr->topbar == NULL ||
        (tr->pushed_toplevel == NULL && tr->pushed_xwayland == NULL)) {
        return;
    }

    struct wlr_box out_box = {0};
    if (!get_output_full_box(tr->output, &out_box)) {
        return;
    }

    int off = (int)round(tr->offset_y);
    int shift = tr->topbar_height + tr->top_margin;
    bool hidden = (tr->state == AGILDO_TOPBAR_HIDDEN && off <= 0);

    if (tr->topbar->scene_layer != NULL && tr->topbar->scene_layer->tree != NULL) {
        int bar_x = tr->topbar->scene_layer->tree->node.x;
        int bar_y = out_box.y + tr->top_margin - shift + off;
        wlr_scene_node_set_position(&tr->topbar->scene_layer->tree->node, bar_x, bar_y);
        wlr_scene_node_set_enabled(&tr->topbar->scene_layer->tree->node, !hidden);
        if (tr->topbar->popups != NULL) {
            wlr_scene_node_set_position(&tr->topbar->popups->node, bar_x, bar_y);
        }
        if (hidden && server->seat != NULL && tr->topbar->layer_surface != NULL &&
            server->seat->pointer_state.focused_surface == tr->topbar->layer_surface->surface) {
            wlr_seat_pointer_clear_focus(server->seat);
        }
    }

    if (tr->pushed_toplevel != NULL &&
        tr->pushed_toplevel->scene_tree != NULL &&
        tr->pushed_toplevel->mapped && !tr->pushed_toplevel->minimized &&
        tr->pushed_toplevel->maximized && !tr->pushed_toplevel->fullscreen &&
        tr->pushed_toplevel->anim_kind == AGILDO_ANIM_NONE &&
        tr->pushed_toplevel->morph_anim == NULL) {
        struct wlr_box work = {0};
        if (get_toplevel_work_area(tr->pushed_toplevel, &work, NULL)) {
            int win_y = tr->suppress_window_push ? work.y : (work.y + off);
            wlr_scene_node_set_position(
                &tr->pushed_toplevel->scene_tree->node, work.x, win_y
            );
        }
    } else if (tr->pushed_xwayland != NULL &&
               tr->pushed_xwayland->scene_tree != NULL &&
               tr->pushed_xwayland->mapped && !tr->pushed_xwayland->minimized &&
               tr->pushed_xwayland->maximized && !tr->pushed_xwayland->fullscreen &&
               tr->pushed_xwayland->anim_kind == AGILDO_ANIM_NONE) {
        struct wlr_box work = {0};
        if (get_output_work_area(tr->output, &work, NULL)) {
            int win_y = tr->suppress_window_push ? work.y : (work.y + off);
            wlr_scene_node_set_position(
                &tr->pushed_xwayland->scene_tree->node, work.x, win_y
            );
        }
    }
    mark_backdrop_dirty(server);
}

void reset_topbar_reveal(struct AgildoServer *server, const char *reason) {
    if (server == NULL) {
        return;
    }
    struct AgildoTopbarReveal *tr = &server->topbar_reveal;
    if (tr->dwell_timer != NULL) {
        wl_event_source_timer_update(tr->dwell_timer, 0);
    }
    if (tr->state == AGILDO_TOPBAR_IDLE) {
        broadcast_topbar_reveal_state(server);
        return;
    }

    struct AgildoOutput *out = tr->output;
    struct AgildoLayerSurface *saved_topbar = tr->topbar;
    struct AgildoToplevel *pushed = tr->pushed_toplevel;
    struct AgildoXwaylandView *pushed_xw = tr->pushed_xwayland;
    bool was_displaced = (tr->offset_y > 0.5 || tr->state == AGILDO_TOPBAR_HIDDEN);

    tr->state = AGILDO_TOPBAR_IDLE;
    tr->output = NULL;
    tr->topbar = NULL;
    tr->pushed_toplevel = NULL;
    tr->pushed_xwayland = NULL;
    tr->clock_started = false;
    tr->suppress_window_push = false;
    tr->start_offset = 0.0;
    tr->offset_y = 0.0;
    tr->target_offset = 0.0;
    broadcast_topbar_reveal_state(server);

    if (!server->destroying) {
        if (saved_topbar != NULL && saved_topbar->mapped &&
            saved_topbar->scene_layer != NULL && saved_topbar->scene_layer->tree != NULL) {
            wlr_scene_node_set_enabled(&saved_topbar->scene_layer->tree->node, true);
        }
        if (pushed != NULL && pushed->mapped && !pushed->minimized &&
            pushed->maximized && !pushed->fullscreen &&
            pushed->anim_kind == AGILDO_ANIM_NONE &&
            pushed->morph_anim == NULL &&
            pushed->scene_tree != NULL) {
            struct wlr_box work = {0};
            if (get_toplevel_work_area(pushed, &work, NULL)) {
                wlr_scene_node_set_position(&pushed->scene_tree->node, work.x, work.y);
            }
        }
        if (pushed_xw != NULL && pushed_xw->mapped && !pushed_xw->minimized &&
            pushed_xw->maximized && !pushed_xw->fullscreen &&
            pushed_xw->anim_kind == AGILDO_ANIM_NONE &&
            pushed_xw->scene_tree != NULL && out != NULL) {
            struct wlr_box work = {0};
            if (get_output_work_area(out, &work, NULL)) {
                wlr_scene_node_set_position(&pushed_xw->scene_tree->node, work.x, work.y);
            }
        }
        if (out != NULL) {
            arrange_layers(out);
        }
        if (was_displaced) {
            wlr_log(
                WLR_DEBUG,
                "[agildo:topbar_reveal] reset reason=%s",
                reason ? reason : "unknown"
            );
        }
        mark_backdrop_dirty(server);
    }
}

void sync_topbar_reveal_state(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }

    struct AgildoOutput *output = NULL;
    struct AgildoLayerSurface *topbar = NULL;
    struct AgildoToplevel *max_tl = NULL;
    struct AgildoXwaylandView *max_xv = NULL;
    if (!find_maximized_dodge_toplevel(server, &output, &topbar, &max_tl, &max_xv) ||
        output == NULL || topbar == NULL) {
        reset_topbar_reveal(server, "inactive");
        sync_dock_reveal_state(server);
        return;
    }

    uint32_t max_id = max_tl != NULL ? max_tl->id : (max_xv != NULL ? max_xv->id : 0);
    struct AgildoTopbarReveal *tr = &server->topbar_reveal;
    if (tr->state != AGILDO_TOPBAR_IDLE &&
        (tr->output != output || tr->topbar != topbar ||
         tr->pushed_toplevel != max_tl || tr->pushed_xwayland != max_xv)) {
        reset_topbar_reveal(server, "target_changed");
    }

    int tbh = (int)topbar->layer_surface->current.actual_height;
    if (tbh < 16) {
        tbh = (int)topbar->layer_surface->current.desired_height;
    }
    if (tbh < 16) {
        tbh = 28;
    }
    int tmargin = (int)topbar->layer_surface->current.margin.top;
    if (tmargin < 0) {
        tmargin = 0;
    }

    tr->output = output;
    tr->topbar = topbar;
    tr->pushed_toplevel = max_tl;
    tr->pushed_xwayland = max_xv;
    tr->topbar_height = tbh;
    tr->top_margin = tmargin;
    tr->duration_ms = 180;

    if (tr->state == AGILDO_TOPBAR_IDLE) {
        if (tr->dwell_timer != NULL) {
            wl_event_source_timer_update(tr->dwell_timer, 0);
        }
        if (server->topbar_hidden_by_morph) {
            tr->state = AGILDO_TOPBAR_HIDDEN;
            tr->offset_y = 0.0;
            tr->start_offset = 0.0;
            tr->target_offset = 0.0;
            tr->clock_started = false;
            tr->suppress_window_push = false;
            apply_topbar_reveal_positions(server);
            broadcast_topbar_reveal_state(server);
            wlr_log(WLR_DEBUG, "[agildo:topbar_reveal] id=%u hidden", max_id);
        } else {
            int shift = tbh + tmargin;
            tr->state = AGILDO_TOPBAR_RETRACTING;
            tr->start_offset = (double)shift;
            tr->offset_y = (double)shift;
            tr->target_offset = 0.0;
            tr->duration_ms = 220;
            tr->clock_started = false;
            tr->suppress_window_push = true;
            apply_topbar_reveal_positions(server);
            broadcast_topbar_reveal_state(server);
            wlr_log(
                WLR_DEBUG,
                "[agildo:topbar_reveal] id=%u retract_start from_y=%.1f",
                max_id,
                tr->offset_y
            );
            schedule_output_frames(server);
        }
        sync_dock_reveal_state(server);
        return;
    }

    struct wlr_box out_box = {0};
    if (!get_output_full_box(output, &out_box)) {
        sync_dock_reveal_state(server);
        return;
    }

    int shift = tbh + tmargin;
    double cy = server->cursor->y - (double)out_box.y;
    bool cursor_in_output = server->cursor->x >= (double)out_box.x &&
        server->cursor->x < (double)(out_box.x + out_box.width) &&
        server->cursor->y >= (double)out_box.y &&
        server->cursor->y < (double)(out_box.y + out_box.height);
    bool at_top_edge = cursor_in_output && (cy <= 1.0);
    bool inside_revealed_band = cursor_in_output && (cy <= (double)shift + 8.0);
    bool popup_open = has_open_topbar_popup(server, output, topbar);

    if (popup_open) {
        if (tr->dwell_timer != NULL) {
            wl_event_source_timer_update(tr->dwell_timer, 0);
        }
        if (tr->state == AGILDO_TOPBAR_HIDDEN || tr->state == AGILDO_TOPBAR_RETRACTING) {
            tr->state = AGILDO_TOPBAR_REVEALING;
            tr->suppress_window_push = false;
            tr->start_offset = tr->offset_y;
            tr->target_offset = (double)shift;
            tr->clock_started = false;
            broadcast_topbar_reveal_state(server);
            schedule_output_frames(server);
        }
        sync_dock_reveal_state(server);
        return;
    }

    if (tr->state == AGILDO_TOPBAR_HIDDEN || tr->state == AGILDO_TOPBAR_RETRACTING) {
        if (at_top_edge) {
            if (tr->dwell_timer != NULL) {
                wl_event_source_timer_update(tr->dwell_timer, 80);
            }
        } else {
            if (tr->dwell_timer != NULL) {
                wl_event_source_timer_update(tr->dwell_timer, 0);
            }
        }
    } else if (tr->state == AGILDO_TOPBAR_REVEALING || tr->state == AGILDO_TOPBAR_REVEALED) {
        if (!inside_revealed_band) {
            tr->state = AGILDO_TOPBAR_RETRACTING;
            tr->suppress_window_push = false;
            tr->start_offset = tr->offset_y;
            tr->target_offset = 0.0;
            tr->clock_started = false;
            broadcast_topbar_reveal_state(server);
            wlr_log(
                WLR_DEBUG,
                "[agildo:topbar_reveal] id=%u retract_start from_y=%.1f",
                max_id,
                tr->offset_y
            );
            schedule_output_frames(server);
        }
    }
    sync_dock_reveal_state(server);
}

static uint32_t layer_dock_edge(struct AgildoLayerSurface *layer) {
    if (layer == NULL || layer->layer_surface == NULL) {
        return AGILDO_SHELL_V1_EDGE_BOTTOM;
    }
    uint32_t anchor = layer->layer_surface->current.anchor;
    bool top = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) != 0;
    bool bottom = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM) != 0;
    bool left = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT) != 0;
    bool right = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT) != 0;
    if (bottom && !top) return AGILDO_SHELL_V1_EDGE_BOTTOM;
    if (top && !bottom) return AGILDO_SHELL_V1_EDGE_TOP;
    if (left && !right) return AGILDO_SHELL_V1_EDGE_LEFT;
    if (right && !left) return AGILDO_SHELL_V1_EDGE_RIGHT;
    return AGILDO_SHELL_V1_EDGE_BOTTOM;
}

static bool layer_is_dock(struct AgildoLayerSurface *layer) {
    if (layer == NULL || !layer->mapped || layer->layer_surface == NULL ||
        layer->scene_layer == NULL || layer->scene_layer->tree == NULL) {
        return false;
    }
    if (layer->current_layer != ZWLR_LAYER_SHELL_V1_LAYER_TOP &&
        layer->current_layer != ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY) {
        return false;
    }
    if (layer_is_topbar(layer)) {
        return false;
    }
    uint32_t anchor = layer->layer_surface->current.anchor;
    bool top = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) != 0;
    bool bottom = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM) != 0;
    bool left = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT) != 0;
    bool right = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT) != 0;
    bool has_single_edge = (bottom && !top) || (top && !bottom) ||
                           (left && !right) || (right && !left);
    if (!has_single_edge) {
        return false;
    }
    const char *ns = layer->layer_surface->namespace;
    if (ns != NULL) {
        if (strncmp(ns, "agildodock-topbar", 17) == 0 ||
            strcmp(ns, "agildodock-preview") == 0 ||
            strcmp(ns, "agildodock-tooltip") == 0) {
            return false;
        }
        if (strcmp(ns, "agildodock") == 0 || strcmp(ns, "dock") == 0) {
            return true;
        }
    }
    if (!bottom || top) {
        return false;
    }
    int h = (int)layer->layer_surface->current.actual_height;
    if (h <= 0) {
        h = (int)layer->layer_surface->current.desired_height;
    }
    return h >= 24 && h <= 240;
}

struct AgildoLayerSurface *find_output_dock_layer(
    struct AgildoOutput *output
) {
    if (output == NULL) {
        return NULL;
    }
    static const enum zwlr_layer_shell_v1_layer search_layers[2] = {
        ZWLR_LAYER_SHELL_V1_LAYER_TOP,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
    };
    for (size_t i = 0; i < 2; ++i) {
        struct AgildoLayerSurface *layer = NULL;
        wl_list_for_each(layer, &output->layers[search_layers[i]], link) {
            if (layer_is_dock(layer)) {
                return layer;
            }
        }
    }
    return NULL;
}

bool dock_should_dodge_maximized(struct AgildoServer *server) {
    if (server == NULL) {
        return false;
    }
    if (!server->dock_geom.valid) {
        return true;
    }
    return server->dock_geom.mode == AGILDO_SHELL_V1_DOCK_MODE_DODGE_MAXIMIZED ||
        server->dock_geom.mode == AGILDO_SHELL_V1_DOCK_MODE_DODGE_ACTIVE;
}

static bool has_open_dock_popup(
    struct AgildoServer *server,
    struct AgildoOutput *output,
    struct AgildoLayerSurface *dock
) {
    if (server == NULL || output == NULL) {
        return false;
    }
    struct wlr_box full = {0};
    get_output_full_box(output, &full);

    struct AgildoLayerSurface *layer = NULL;
    wl_list_for_each(layer, &output->layers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY], link) {
        if (!layer->mapped || layer->layer_surface == NULL || layer == dock) {
            continue;
        }
        const char *ns = layer->layer_surface->namespace;
        if (ns != NULL && strncmp(ns, "agildodock-topbar", 17) == 0) {
            continue;
        }
        bool is_dock_scope =
            (ns != NULL && (strcmp(ns, "agildodock-preview") == 0 ||
                            strcmp(ns, "agildodock-tooltip") == 0 ||
                            strstr(ns, "agildodock") != NULL));
        bool interactive =
            (layer->layer_surface->current.keyboard_interactive !=
                ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        int lh = (int)layer->layer_surface->current.actual_height;
        if ((is_dock_scope || interactive) && (full.height <= 0 || lh < full.height - 20)) {
            return true;
        }
    }

    if (dock != NULL && dock->layer_surface != NULL &&
        dock->layer_surface->surface != NULL) {
        struct wlr_surface *dock_surf = dock->layer_surface->surface;
        struct AgildoTrackedPopup *tp = NULL;
        wl_list_for_each(tp, &server->xdg_popups, link) {
            if (tp->xdg_popup != NULL && tp->xdg_popup->base != NULL &&
                tp->xdg_popup->base->surface != NULL &&
                tp->xdg_popup->base->surface->mapped &&
                tp->xdg_popup->parent == dock_surf) {
                return true;
            }
        }
    }
    return false;
}

static bool find_maximized_dodge_dock_toplevel(
    struct AgildoServer *server,
    struct AgildoOutput **out_output,
    struct AgildoLayerSurface **out_dock,
    struct AgildoToplevel **out_toplevel,
    struct AgildoXwaylandView **out_xwayland
) {
    if (out_output != NULL) *out_output = NULL;
    if (out_dock != NULL) *out_dock = NULL;
    if (out_toplevel != NULL) *out_toplevel = NULL;
    if (out_xwayland != NULL) *out_xwayland = NULL;
    if (server == NULL || server->destroying || !dock_should_dodge_maximized(server)) {
        return false;
    }

    struct AgildoToplevel *cand_tl = NULL;
    struct AgildoXwaylandView *cand_xv = NULL;
    if (server->focused_toplevel != NULL && server->focused_toplevel->mapped &&
        !server->focused_toplevel->minimized) {
        cand_tl = server->focused_toplevel;
    } else if (server->focused_xwayland != NULL && server->focused_xwayland->mapped &&
               !server->focused_xwayland->minimized &&
               !server->focused_xwayland->override_redirect) {
        cand_xv = server->focused_xwayland;
    } else {
        cand_tl = find_next_visible_toplevel(server, NULL);
        if (cand_tl == NULL) {
            cand_xv = find_next_visible_xwayland(server, NULL);
        }
    }

    struct AgildoOutput *output = NULL;
    if (cand_tl != NULL) {
        if (!cand_tl->mapped || cand_tl->minimized || !cand_tl->maximized ||
            cand_tl->fullscreen || cand_tl->anim_kind != AGILDO_ANIM_NONE ||
            cand_tl->open_anim != NULL || cand_tl->morph_anim != NULL) {
            return false;
        }
        output = get_toplevel_output(cand_tl);
    } else if (cand_xv != NULL) {
        if (!cand_xv->mapped || cand_xv->minimized || cand_xv->override_redirect ||
            !cand_xv->maximized || cand_xv->fullscreen ||
            cand_xv->anim_kind != AGILDO_ANIM_NONE) {
            return false;
        }
        output = get_xwayland_output(cand_xv);
    } else {
        return false;
    }

    if (output == NULL || has_fullscreen_on_output(server, output)) {
        return false;
    }

    struct AgildoLayerSurface *dock = find_output_dock_layer(output);
    if (dock == NULL || dock->layer_surface == NULL) {
        return false;
    }

    if (out_output != NULL) *out_output = output;
    if (out_dock != NULL) *out_dock = dock;
    if (out_toplevel != NULL) *out_toplevel = cand_tl;
    if (out_xwayland != NULL) *out_xwayland = cand_xv;
    return true;
}

void compute_dock_slide_metrics(
    struct AgildoServer *server,
    struct AgildoOutput *output,
    struct AgildoLayerSurface *dock,
    const struct wlr_box *out_box,
    uint32_t *out_edge,
    int *out_base_pos,
    int *out_hidden_pos,
    int *out_reveal_band_limit
) {
    uint32_t edge = layer_dock_edge(dock);
    if (server != NULL && server->dock_geom.valid &&
        (server->dock_geom.output == NULL || output == NULL ||
         server->dock_geom.output == output->wlr_output)) {
        edge = server->dock_geom.edge;
    }

    bool is_horiz = (edge == AGILDO_SHELL_V1_EDGE_LEFT || edge == AGILDO_SHELL_V1_EDGE_RIGHT);
    int dock_depth = 72;
    int margin = 0;
    if (dock != NULL && dock->layer_surface != NULL) {
        dock_depth = is_horiz
            ? (int)dock->layer_surface->current.actual_width
            : (int)dock->layer_surface->current.actual_height;
        if (dock_depth < 16) {
            dock_depth = is_horiz
                ? (int)dock->layer_surface->current.desired_width
                : (int)dock->layer_surface->current.desired_height;
        }
        if (dock_depth < 16) {
            dock_depth = 72;
        }
        switch (edge) {
        case AGILDO_SHELL_V1_EDGE_TOP:
            margin = (int)dock->layer_surface->current.margin.top;
            break;
        case AGILDO_SHELL_V1_EDGE_LEFT:
            margin = (int)dock->layer_surface->current.margin.left;
            break;
        case AGILDO_SHELL_V1_EDGE_RIGHT:
            margin = (int)dock->layer_surface->current.margin.right;
            break;
        case AGILDO_SHELL_V1_EDGE_BOTTOM:
        default:
            margin = (int)dock->layer_surface->current.margin.bottom;
            break;
        }
        if (margin < 0) {
            margin = 0;
        }
    }

    int full_shift = dock_depth + margin;
    if (full_shift < 16) {
        full_shift = 16;
    }
    int vis_shift = full_shift;
    int base_pos = 0;
    int hidden_pos = 0;
    int band_limit = 0;

    bool has_dock_geom = (server != NULL && output != NULL && server->dock_geom.valid &&
        server->dock_geom.edge == edge &&
        (server->dock_geom.output == NULL ||
         server->dock_geom.output == output->wlr_output));

    switch (edge) {
    case AGILDO_SHELL_V1_EDGE_TOP:
        base_pos = out_box->y + margin;
        band_limit = base_pos + dock_depth + 8;
        if (has_dock_geom && server->dock_geom.layout_box.height > 0) {
            int vis_bottom = server->dock_geom.layout_box.y +
                             server->dock_geom.layout_box.height;
            if (vis_bottom > out_box->y) {
                int candidate = vis_bottom - out_box->y + 16;
                if (candidate < 32) candidate = 32;
                if (candidate > full_shift) candidate = full_shift;
                vis_shift = candidate;
                int cand_band = vis_bottom + 36;
                if (cand_band < band_limit) {
                    band_limit = cand_band;
                }
            }
        }
        hidden_pos = base_pos - vis_shift;
        break;
    case AGILDO_SHELL_V1_EDGE_LEFT:
        base_pos = out_box->x + margin;
        band_limit = base_pos + dock_depth + 8;
        if (has_dock_geom && server->dock_geom.layout_box.width > 0) {
            int vis_right = server->dock_geom.layout_box.x +
                            server->dock_geom.layout_box.width;
            if (vis_right > out_box->x) {
                int candidate = vis_right - out_box->x + 16;
                if (candidate < 32) candidate = 32;
                if (candidate > full_shift) candidate = full_shift;
                vis_shift = candidate;
                int cand_band = vis_right + 36;
                if (cand_band < band_limit) {
                    band_limit = cand_band;
                }
            }
        }
        hidden_pos = base_pos - vis_shift;
        break;
    case AGILDO_SHELL_V1_EDGE_RIGHT:
        base_pos = out_box->x + out_box->width - dock_depth - margin;
        band_limit = base_pos - 8;
        if (has_dock_geom && server->dock_geom.layout_box.width > 0) {
            int vis_left = server->dock_geom.layout_box.x;
            if (vis_left < out_box->x + out_box->width) {
                int candidate = (out_box->x + out_box->width) - vis_left + 16;
                if (candidate < 32) candidate = 32;
                if (candidate > full_shift) candidate = full_shift;
                vis_shift = candidate;
                int cand_band = vis_left - 36;
                if (cand_band > band_limit) {
                    band_limit = cand_band;
                }
            }
        }
        hidden_pos = base_pos + vis_shift;
        break;
    case AGILDO_SHELL_V1_EDGE_BOTTOM:
    default:
        base_pos = out_box->y + out_box->height - dock_depth - margin;
        band_limit = base_pos - 8;
        if (has_dock_geom && server->dock_geom.layout_box.height > 0) {
            int vis_top = server->dock_geom.layout_box.y;
            if (vis_top < out_box->y + out_box->height) {
                int candidate = (out_box->y + out_box->height) - vis_top + 16;
                if (candidate < 32) candidate = 32;
                if (candidate > full_shift) candidate = full_shift;
                vis_shift = candidate;
                int cand_band = vis_top - 36;
                if (cand_band > band_limit) {
                    band_limit = cand_band;
                }
            }
        }
        hidden_pos = base_pos + vis_shift;
        break;
    }

    if (out_edge != NULL) *out_edge = edge;
    if (out_base_pos != NULL) *out_base_pos = base_pos;
    if (out_hidden_pos != NULL) *out_hidden_pos = hidden_pos;
    if (out_reveal_band_limit != NULL) *out_reveal_band_limit = band_limit;
}

void apply_dock_reveal_positions(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoDockReveal *dr = &server->dock_reveal;
    if (dr->state == AGILDO_TOPBAR_IDLE || dr->output == NULL || dr->dock == NULL) {
        return;
    }

    int off = (int)round(dr->offset_y);
    bool hidden = (dr->state == AGILDO_TOPBAR_HIDDEN && off <= 0);

    if (dr->dock->scene_layer != NULL && dr->dock->scene_layer->tree != NULL) {
        int dock_x = dr->dock->scene_layer->tree->node.x;
        int dock_y = dr->dock->scene_layer->tree->node.y;
        switch (dr->edge) {
        case AGILDO_SHELL_V1_EDGE_TOP:
            dock_y = dr->dock_hidden_pos + off;
            break;
        case AGILDO_SHELL_V1_EDGE_LEFT:
            dock_x = dr->dock_hidden_pos + off;
            break;
        case AGILDO_SHELL_V1_EDGE_RIGHT:
            dock_x = dr->dock_hidden_pos - off;
            break;
        case AGILDO_SHELL_V1_EDGE_BOTTOM:
        default:
            dock_y = dr->dock_hidden_pos - off;
            break;
        }
        wlr_scene_node_set_position(&dr->dock->scene_layer->tree->node, dock_x, dock_y);
        wlr_scene_node_set_enabled(&dr->dock->scene_layer->tree->node, !hidden);
        if (dr->dock->popups != NULL) {
            wlr_scene_node_set_position(&dr->dock->popups->node, dock_x, dock_y);
        }
        if (hidden && server->seat != NULL && dr->dock->layer_surface != NULL &&
            server->seat->pointer_state.focused_surface == dr->dock->layer_surface->surface) {
            wlr_seat_pointer_clear_focus(server->seat);
        }
    }
    mark_backdrop_dirty(server);
}

void reset_dock_reveal(struct AgildoServer *server, const char *reason) {
    if (server == NULL) {
        return;
    }
    struct AgildoDockReveal *dr = &server->dock_reveal;
    if (dr->dwell_timer != NULL) {
        wl_event_source_timer_update(dr->dwell_timer, 0);
    }
    if (dr->leave_timer != NULL) {
        wl_event_source_timer_update(dr->leave_timer, 0);
    }
    dr->leave_timer_armed = false;
    if (dr->state == AGILDO_TOPBAR_IDLE) {
        return;
    }

    struct AgildoOutput *out = dr->output;
    struct AgildoLayerSurface *saved_dock = dr->dock;
    bool was_displaced = (dr->offset_y > 0.5 || dr->state == AGILDO_TOPBAR_HIDDEN);

    dr->state = AGILDO_TOPBAR_IDLE;
    dr->output = NULL;
    dr->dock = NULL;
    dr->max_toplevel = NULL;
    dr->max_xwayland = NULL;
    dr->clock_started = false;
    dr->edge = AGILDO_SHELL_V1_EDGE_BOTTOM;
    dr->dock_base_pos = 0;
    dr->dock_hidden_pos = 0;
    dr->reveal_band_limit = 0;
    dr->start_offset = 0.0;
    dr->offset_y = 0.0;
    dr->target_offset = 0.0;

    if (!server->destroying) {
        if (saved_dock != NULL && saved_dock->mapped &&
            saved_dock->scene_layer != NULL && saved_dock->scene_layer->tree != NULL) {
            wlr_scene_node_set_enabled(&saved_dock->scene_layer->tree->node, true);
        }
        if (out != NULL) {
            arrange_layers(out);
        }
        if (was_displaced) {
            wlr_log(
                WLR_DEBUG,
                "[agildo:dock_reveal] reset reason=%s",
                reason ? reason : "unknown"
            );
        }
        mark_backdrop_dirty(server);
    }
}

static bool dock_cursor_at_edge(
    uint32_t edge,
    const struct wlr_box *out_box,
    double cursor_x,
    double cursor_y
) {
    double cx = cursor_x - (double)out_box->x;
    double cy = cursor_y - (double)out_box->y;
    switch (edge) {
    case AGILDO_SHELL_V1_EDGE_TOP:
        return cy <= 2.0;
    case AGILDO_SHELL_V1_EDGE_LEFT:
        return cx <= 2.0;
    case AGILDO_SHELL_V1_EDGE_RIGHT:
        return cx >= (double)out_box->width - 2.0;
    case AGILDO_SHELL_V1_EDGE_BOTTOM:
    default:
        return cy >= (double)out_box->height - 2.0;
    }
}

static bool dock_cursor_inside_revealed_band(
    uint32_t edge,
    int reveal_band_limit,
    double cursor_x,
    double cursor_y
) {
    switch (edge) {
    case AGILDO_SHELL_V1_EDGE_TOP:
        return cursor_y <= (double)reveal_band_limit;
    case AGILDO_SHELL_V1_EDGE_LEFT:
        return cursor_x <= (double)reveal_band_limit;
    case AGILDO_SHELL_V1_EDGE_RIGHT:
        return cursor_x >= (double)reveal_band_limit;
    case AGILDO_SHELL_V1_EDGE_BOTTOM:
    default:
        return cursor_y >= (double)reveal_band_limit;
    }
}

void sync_dock_reveal_state(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }

    struct AgildoOutput *output = NULL;
    struct AgildoLayerSurface *dock = NULL;
    struct AgildoToplevel *max_tl = NULL;
    struct AgildoXwaylandView *max_xv = NULL;
    if (!find_maximized_dodge_dock_toplevel(server, &output, &dock, &max_tl, &max_xv) ||
        output == NULL || dock == NULL) {
        reset_dock_reveal(server, "inactive");
        return;
    }

    uint32_t max_id = max_tl != NULL ? max_tl->id : (max_xv != NULL ? max_xv->id : 0);
    struct AgildoDockReveal *dr = &server->dock_reveal;
    if (dr->state != AGILDO_TOPBAR_IDLE &&
        (dr->output != output || dr->dock != dock)) {
        reset_dock_reveal(server, "target_changed");
    }

    struct wlr_box out_box = {0};
    if (!get_output_full_box(output, &out_box)) {
        return;
    }

    uint32_t edge = AGILDO_SHELL_V1_EDGE_BOTTOM;
    int dock_base_pos = 0;
    int dock_hidden_pos = 0;
    int reveal_band_limit = 0;
    compute_dock_slide_metrics(
        server,
        output,
        dock,
        &out_box,
        &edge,
        &dock_base_pos,
        &dock_hidden_pos,
        &reveal_band_limit
    );
    int shift = abs(dock_hidden_pos - dock_base_pos);

    dr->output = output;
    dr->dock = dock;
    dr->max_toplevel = max_tl;
    dr->max_xwayland = max_xv;
    dr->edge = edge;
    dr->dock_base_pos = dock_base_pos;
    dr->dock_hidden_pos = dock_hidden_pos;
    dr->reveal_band_limit = reveal_band_limit;

    if (dr->state == AGILDO_TOPBAR_IDLE) {
        dr->state = AGILDO_TOPBAR_HIDDEN;
        dr->offset_y = 0.0;
        dr->start_offset = 0.0;
        dr->target_offset = 0.0;
        dr->duration_ms = 260;
        dr->clock_started = false;
        if (dr->dwell_timer != NULL) {
            wl_event_source_timer_update(dr->dwell_timer, 0);
        }
        if (dr->leave_timer != NULL) {
            wl_event_source_timer_update(dr->leave_timer, 0);
        }
        dr->leave_timer_armed = false;
        apply_dock_reveal_positions(server);
        wlr_log(WLR_DEBUG, "[agildo:dock_reveal] id=%u edge=%u hidden", max_id, edge);
        return;
    }

    if (dr->state == AGILDO_TOPBAR_REVEALED) {
        dr->offset_y = (double)shift;
        dr->target_offset = (double)shift;
    } else if (dr->state == AGILDO_TOPBAR_REVEALING) {
        dr->target_offset = (double)shift;
    }

    bool cursor_in_output = server->cursor->x >= (double)out_box.x &&
        server->cursor->x < (double)(out_box.x + out_box.width) &&
        server->cursor->y >= (double)out_box.y &&
        server->cursor->y < (double)(out_box.y + out_box.height);
    bool at_dock_edge = cursor_in_output &&
        dock_cursor_at_edge(edge, &out_box, server->cursor->x, server->cursor->y);
    bool inside_revealed_band = cursor_in_output &&
        dock_cursor_inside_revealed_band(
            edge, dr->reveal_band_limit, server->cursor->x, server->cursor->y
        );
    bool popup_open = has_open_dock_popup(server, output, dock);

    if (popup_open) {
        if (dr->dwell_timer != NULL) {
            wl_event_source_timer_update(dr->dwell_timer, 0);
        }
        if (dr->leave_timer != NULL) {
            wl_event_source_timer_update(dr->leave_timer, 0);
        }
        dr->leave_timer_armed = false;
        if (dr->state == AGILDO_TOPBAR_HIDDEN || dr->state == AGILDO_TOPBAR_RETRACTING) {
            dr->state = AGILDO_TOPBAR_REVEALING;
            dr->start_offset = dr->offset_y;
            dr->target_offset = (double)shift;
            dr->duration_ms = 260;
            dr->clock_started = false;
            schedule_output_frames(server);
        }
        return;
    }

    if (dr->state == AGILDO_TOPBAR_RETRACTING &&
        (at_dock_edge || inside_revealed_band)) {
        if (dr->dwell_timer != NULL) {
            wl_event_source_timer_update(dr->dwell_timer, 0);
        }
        if (dr->leave_timer != NULL) {
            wl_event_source_timer_update(dr->leave_timer, 0);
        }
        dr->leave_timer_armed = false;
        dr->state = AGILDO_TOPBAR_REVEALING;
        dr->start_offset = dr->offset_y;
        dr->target_offset = (double)shift;
        dr->duration_ms = 260;
        dr->clock_started = false;
        wlr_log(
            WLR_DEBUG,
            "[agildo:dock_reveal] id=%u re_reveal_start from_off=%.1f",
            max_id,
            dr->offset_y
        );
        schedule_output_frames(server);
    } else if (dr->state == AGILDO_TOPBAR_HIDDEN || dr->state == AGILDO_TOPBAR_RETRACTING) {
        if (at_dock_edge) {
            if (dr->dwell_timer != NULL) {
                wl_event_source_timer_update(dr->dwell_timer, 80);
            }
        } else {
            if (dr->dwell_timer != NULL) {
                wl_event_source_timer_update(dr->dwell_timer, 0);
            }
        }
    } else if (dr->state == AGILDO_TOPBAR_REVEALING || dr->state == AGILDO_TOPBAR_REVEALED) {
        if (inside_revealed_band) {
            if (dr->leave_timer != NULL && dr->leave_timer_armed) {
                wl_event_source_timer_update(dr->leave_timer, 0);
            }
            dr->leave_timer_armed = false;
        } else {
            if (dr->leave_timer != NULL) {
                if (!dr->leave_timer_armed) {
                    wl_event_source_timer_update(dr->leave_timer, 240);
                    dr->leave_timer_armed = true;
                }
            } else {
                dr->state = AGILDO_TOPBAR_RETRACTING;
                dr->start_offset = dr->offset_y;
                dr->target_offset = 0.0;
                dr->duration_ms = 300;
                dr->clock_started = false;
                wlr_log(
                    WLR_DEBUG,
                    "[agildo:dock_reveal] id=%u retract_start from_off=%.1f",
                    max_id,
                    dr->offset_y
                );
                schedule_output_frames(server);
            }
        }
    }
}

int handle_dock_dwell_timer(void *data) {
    struct AgildoServer *server = data;
    if (server == NULL || server->destroying) {
        return 0;
    }
    struct AgildoDockReveal *dr = &server->dock_reveal;
    if (dr->state != AGILDO_TOPBAR_HIDDEN && dr->state != AGILDO_TOPBAR_RETRACTING) {
        return 0;
    }
    if (dr->output == NULL || dr->dock == NULL ||
        (dr->max_toplevel == NULL && dr->max_xwayland == NULL)) {
        return 0;
    }

    struct wlr_box out_box = {0};
    if (!get_output_full_box(dr->output, &out_box)) {
        return 0;
    }
    bool cursor_in_output = server->cursor->x >= (double)out_box.x &&
        server->cursor->x < (double)(out_box.x + out_box.width) &&
        server->cursor->y >= (double)out_box.y &&
        server->cursor->y < (double)(out_box.y + out_box.height);
    if (!cursor_in_output ||
        !dock_cursor_at_edge(dr->edge, &out_box, server->cursor->x, server->cursor->y)) {
        return 0;
    }

    if (dr->leave_timer != NULL) {
        wl_event_source_timer_update(dr->leave_timer, 0);
    }
    dr->leave_timer_armed = false;

    int shift = abs(dr->dock_hidden_pos - dr->dock_base_pos);
    if (shift < 16) {
        shift = 72;
    }
    dr->state = AGILDO_TOPBAR_REVEALING;
    dr->start_offset = dr->offset_y;
    dr->target_offset = (double)shift;
    dr->duration_ms = 260;
    dr->clock_started = false;
    if (server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH &&
        !surface_belongs_to_dock_reveal(
            server, server->seat->pointer_state.focused_surface)) {
        wlr_seat_pointer_clear_focus(server->seat);
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    }
    uint32_t max_id = dr->max_toplevel != NULL ? dr->max_toplevel->id : dr->max_xwayland->id;
    wlr_log(
        WLR_DEBUG,
        "[agildo:dock_reveal] id=%u reveal_start shift=%d",
        max_id,
        shift
    );
    schedule_output_frames(server);
    return 0;
}

int handle_dock_leave_timer(void *data) {
    struct AgildoServer *server = data;
    if (server == NULL || server->destroying) {
        return 0;
    }
    struct AgildoDockReveal *dr = &server->dock_reveal;
    dr->leave_timer_armed = false;
    if (dr->state != AGILDO_TOPBAR_REVEALING && dr->state != AGILDO_TOPBAR_REVEALED) {
        return 0;
    }
    if (dr->output == NULL || dr->dock == NULL ||
        (dr->max_toplevel == NULL && dr->max_xwayland == NULL)) {
        return 0;
    }

    struct wlr_box out_box = {0};
    if (!get_output_full_box(dr->output, &out_box)) {
        return 0;
    }

    bool cursor_in_output = server->cursor->x >= (double)out_box.x &&
        server->cursor->x < (double)(out_box.x + out_box.width) &&
        server->cursor->y >= (double)out_box.y &&
        server->cursor->y < (double)(out_box.y + out_box.height);
    bool inside_revealed_band = cursor_in_output &&
        dock_cursor_inside_revealed_band(
            dr->edge, dr->reveal_band_limit, server->cursor->x, server->cursor->y
        );
    if (inside_revealed_band || has_open_dock_popup(server, dr->output, dr->dock)) {
        return 0;
    }

    dr->state = AGILDO_TOPBAR_RETRACTING;
    dr->start_offset = dr->offset_y;
    dr->target_offset = 0.0;
    dr->duration_ms = 300;
    dr->clock_started = false;
    uint32_t max_id = dr->max_toplevel != NULL ? dr->max_toplevel->id : dr->max_xwayland->id;
    wlr_log(
        WLR_DEBUG,
        "[agildo:dock_reveal] id=%u retract_start from_off=%.1f",
        max_id,
        dr->offset_y
    );
    schedule_output_frames(server);
    return 0;
}

int handle_topbar_dwell_timer(void *data) {
    struct AgildoServer *server = data;
    if (server == NULL || server->destroying) {
        return 0;
    }
    struct AgildoTopbarReveal *tr = &server->topbar_reveal;
    if (tr->state != AGILDO_TOPBAR_HIDDEN && tr->state != AGILDO_TOPBAR_RETRACTING) {
        return 0;
    }
    if (tr->output == NULL || tr->topbar == NULL ||
        (tr->pushed_toplevel == NULL && tr->pushed_xwayland == NULL)) {
        return 0;
    }

    struct wlr_box out_box = {0};
    if (!get_output_full_box(tr->output, &out_box)) {
        return 0;
    }
    double cy = server->cursor->y - (double)out_box.y;
    bool cursor_in_output = server->cursor->x >= (double)out_box.x &&
        server->cursor->x < (double)(out_box.x + out_box.width) &&
        server->cursor->y >= (double)out_box.y &&
        server->cursor->y < (double)(out_box.y + out_box.height);
    if (!cursor_in_output || cy > 1.0) {
        return 0;
    }

    int shift = tr->topbar_height + tr->top_margin;
    tr->state = AGILDO_TOPBAR_REVEALING;
    tr->suppress_window_push = false;
    tr->start_offset = tr->offset_y;
    tr->target_offset = (double)shift;
    tr->duration_ms = 180;
    tr->clock_started = false;
    broadcast_topbar_reveal_state(server);
    uint32_t tid = tr->pushed_toplevel != NULL ? tr->pushed_toplevel->id : tr->pushed_xwayland->id;
    wlr_log(
        WLR_DEBUG,
        "[agildo:topbar_reveal] id=%u reveal_start push=%d",
        tid,
        shift
    );
    schedule_output_frames(server);
    return 0;
}
