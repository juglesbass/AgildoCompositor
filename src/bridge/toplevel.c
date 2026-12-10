#include "wlr_internal.h"

void set_toplevel_maximized(struct AgildoToplevel *toplevel, bool maximize) {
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

    cancel_toplevel_open_animation(toplevel, true);
    cancel_toplevel_morph_animation(toplevel, true);
    cancel_toplevel_switch_animation(toplevel, true);

    struct AgildoServer *server = toplevel->server;
    if (toplevel == server->grabbed_toplevel) {
        reset_cursor_mode(server);
    }
    toplevel->has_pending_fullscreen_restore = false;
    struct AgildoOutput *morph_output = get_toplevel_output(toplevel);
    struct wlr_box usable_box = {0};
    struct wlr_box full_box = {0};
    if (!get_toplevel_work_area(toplevel, &usable_box, &full_box)) {
        if (maximize) {
            wlr_xdg_surface_schedule_configure(xdg_surface);
            return;
        }
    }

    struct AgildoLayerSurface *morph_topbar =
        morph_output != NULL ? find_output_topbar_layer(morph_output) : NULL;
    if (morph_topbar != NULL && (morph_topbar->layer_surface == NULL ||
        morph_topbar->layer_surface->current.exclusive_zone != 0)) {
        morph_topbar = NULL;
    }
    struct AgildoLayerSurface *morph_dock =
        (morph_output != NULL && dock_should_dodge_maximized(server))
        ? find_output_dock_layer(morph_output)
        : NULL;

    bool have_topbar_reveal = (server->topbar_reveal.state != AGILDO_TOPBAR_IDLE &&
        server->topbar_reveal.topbar == morph_topbar);
    bool have_dock_reveal = (server->dock_reveal.state != AGILDO_TOPBAR_IDLE &&
        server->dock_reveal.dock == morph_dock);

    int saved_topbar_y = (morph_topbar != NULL && morph_topbar->scene_layer != NULL &&
        morph_topbar->scene_layer->tree != NULL)
        ? morph_topbar->scene_layer->tree->node.y
        : full_box.y;
    int saved_dock_x = (morph_dock != NULL && morph_dock->scene_layer != NULL &&
        morph_dock->scene_layer->tree != NULL)
        ? morph_dock->scene_layer->tree->node.x
        : full_box.x;
    int saved_dock_y = (morph_dock != NULL && morph_dock->scene_layer != NULL &&
        morph_dock->scene_layer->tree != NULL)
        ? morph_dock->scene_layer->tree->node.y
        : (full_box.y + full_box.height);

    if (!maximize && server->topbar_reveal.pushed_toplevel == toplevel) {
        reset_topbar_reveal(server, "unmaximize");
    }
    if (!maximize && server->dock_reveal.max_toplevel == toplevel) {
        reset_dock_reveal(server, "unmaximize");
    }

    struct AgildoMorphAnim *morph = NULL;
    if (toplevel->mapped && !toplevel->minimized &&
        toplevel->anim_kind == AGILDO_ANIM_NONE &&
        server->windows_tree != NULL &&
        toplevel->scene_tree != NULL) {
        struct wlr_box old_geo = xdg_surface->geometry;
        int old_w = old_geo.width;
        int old_h = old_geo.height;
        if ((old_w <= 0 || old_h <= 0) && xdg_surface->surface != NULL) {
            old_w = xdg_surface->surface->current.width;
            old_h = xdg_surface->surface->current.height;
        }
        if (old_w >= 16 && old_h >= 16) {
            struct AgildoToplevelSnapshot old_snap = {0};
            if (capture_toplevel_snapshot(toplevel, 2048, &old_snap) &&
                old_snap.buffer != NULL) {
                morph = calloc(1, sizeof(*morph));
                if (morph != NULL) {
                    morph->server = server;
                    morph->toplevel = toplevel;
                    morph->state = AGILDO_MORPH_WAITING_COMMIT;
                    morph->is_maximize = maximize;
                    morph->wait_timeout_ms = 120;
                    morph->duration_ms = maximize ? 280 : 260;
                    morph->output = morph_output;
                    morph->out_box = full_box;
                    /* wlroots 0.20 translates xdg_tree by (-geo.x, -geo.y), so
                     * scene_tree->node.(x,y) already matches the cropped snapshot. */
                    morph->old_rect = (struct wlr_box){
                        .x = toplevel->scene_tree->node.x,
                        .y = toplevel->scene_tree->node.y,
                        .width = old_w,
                        .height = old_h,
                    };
                    morph->tree = wlr_scene_tree_create(server->windows_tree);
                    if (morph->tree != NULL) {
                        wlr_scene_node_set_position(
                            &morph->tree->node, morph->old_rect.x, morph->old_rect.y
                        );
                        wlr_scene_node_place_above(
                            &morph->tree->node, &toplevel->scene_tree->node
                        );
                        morph->old_buffer = old_snap.buffer;
                        morph->old_buf_node =
                            wlr_scene_buffer_create(morph->tree, morph->old_buffer);
                        if (morph->old_buf_node != NULL) {
                            clamp_fbox_to_dims(
                                &old_snap.src_box,
                                (double)morph->old_buffer->width,
                                (double)morph->old_buffer->height
                            );
                            wlr_scene_buffer_set_source_box(
                                morph->old_buf_node, &old_snap.src_box
                            );
                            wlr_scene_buffer_set_transform(
                                morph->old_buf_node, old_snap.transform
                            );
                            wlr_scene_buffer_set_filter_mode(
                                morph->old_buf_node, WLR_SCALE_FILTER_BILINEAR
                            );
                            wlr_scene_buffer_set_dest_size(
                                morph->old_buf_node, old_w, old_h
                            );
                            wlr_scene_buffer_set_opacity(morph->old_buf_node, 1.0f);
                            wlr_scene_node_set_enabled(&morph->tree->node, true);
                        } else {
                            wlr_scene_node_destroy(&morph->tree->node);
                            wlr_buffer_unlock(morph->old_buffer);
                            free(morph);
                            morph = NULL;
                        }
                    } else {
                        wlr_buffer_unlock(old_snap.buffer);
                        free(morph);
                        morph = NULL;
                    }
                } else {
                    wlr_buffer_unlock(old_snap.buffer);
                }
            } else if (old_snap.buffer != NULL) {
                wlr_buffer_unlock(old_snap.buffer);
            }
        }
    }

    uint32_t size_serial = 0;
    struct wlr_box target_rect = {0};

    if (maximize) {
        if (full_box.width > 0 && full_box.height > 0 &&
            dock_should_dodge_maximized(server) &&
            (morph_topbar == NULL || morph_topbar->layer_surface->current.exclusive_zone == 0)) {
            usable_box = full_box;
        }
        struct wlr_box geo = xdg_surface->geometry;
        int cur_x = toplevel->scene_tree->node.x;
        int cur_y = toplevel->scene_tree->node.y;
        int cur_w = geo.width;
        int cur_h = geo.height;
        if (cur_w < 100 || cur_h < 100) {
            const struct AgildoSavedWindowPos *persisted = find_saved_position(
                toplevel->server, toplevel->xdg_toplevel->app_id
            );
            if (persisted != NULL && persisted->width >= 100 && persisted->height >= 100) {
                cur_x = persisted->x;
                cur_y = persisted->y;
                cur_w = persisted->width;
                cur_h = persisted->height;
            } else {
                cur_w = usable_box.width > 1200 ? 960 : (usable_box.width * 3) / 4;
                cur_h = usable_box.height > 800 ? 640 : (usable_box.height * 3) / 4;
                if (cur_w < 400) cur_w = usable_box.width > 400 ? 400 : usable_box.width;
                if (cur_h < 300) cur_h = usable_box.height > 300 ? 300 : usable_box.height;
                cur_x = usable_box.x + (usable_box.width - cur_w) / 2;
                cur_y = usable_box.y + (usable_box.height - cur_h) / 2;
            }
        }
        bool cur_is_full_work = (usable_box.width > 16 && usable_box.height > 16 &&
            cur_w >= usable_box.width - 8 && cur_h >= usable_box.height - 8);
        if (!toplevel->has_saved_geometry ||
            toplevel->saved_geometry.width < 100 ||
            toplevel->saved_geometry.height < 100 ||
            !cur_is_full_work) {
            toplevel->saved_geometry = (struct wlr_box){
                .x = cur_x,
                .y = cur_y,
                .width = cur_w,
                .height = cur_h,
            };
            toplevel->has_saved_geometry = true;
        }
        toplevel->maximized = true;

        wlr_scene_node_set_position(&toplevel->scene_tree->node, usable_box.x, usable_box.y);
        wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, true);
        size_serial = wlr_xdg_toplevel_set_size(
            toplevel->xdg_toplevel, usable_box.width, usable_box.height
        );
        target_rect = usable_box;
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
        if (toplevel->has_saved_geometry &&
            toplevel->saved_geometry.width >= 100 &&
            toplevel->saved_geometry.height >= 100) {
            rx = toplevel->saved_geometry.x;
            ry = toplevel->saved_geometry.y;
            rw = toplevel->saved_geometry.width;
            rh = toplevel->saved_geometry.height;
        } else {
            const struct AgildoSavedWindowPos *persisted = find_saved_position(
                toplevel->server, toplevel->xdg_toplevel->app_id
            );
            if (persisted != NULL && persisted->width >= 100 && persisted->height >= 100) {
                rx = persisted->x;
                ry = persisted->y;
                rw = persisted->width;
                rh = persisted->height;
            } else if (usable_box.width > 0 && usable_box.height > 0) {
                rw = (usable_box.width * 3) / 4;
                rh = (usable_box.height * 3) / 4;
                if (rw < 400) rw = usable_box.width > 400 ? 400 : usable_box.width;
                if (rh < 300) rh = usable_box.height > 300 ? 300 : usable_box.height;
                rx = usable_box.x + (usable_box.width - rw) / 2;
                ry = usable_box.y + (usable_box.height - rh) / 2;
            }
        }

        toplevel->maximized = false;
        clamp_toplevel_position_for_size(toplevel, rw, rh, &rx, &ry, false);
        wlr_scene_node_set_position(&toplevel->scene_tree->node, rx, ry);
        wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, false);
        size_serial = wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, rw, rh);
        target_rect = (struct wlr_box){
            .x = rx,
            .y = ry,
            .width = rw > 0 ? rw : (morph != NULL ? morph->old_rect.width : 800),
            .height = rh > 0 ? rh : (morph != NULL ? morph->old_rect.height : 600),
        };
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

    if (morph != NULL) {
        if (morph_output != NULL && full_box.width > 0 && full_box.height > 0) {
            if (morph_topbar != NULL && morph_topbar->mapped &&
                morph_topbar->scene_layer != NULL && morph_topbar->scene_layer->tree != NULL) {
                int tbh = (int)morph_topbar->layer_surface->current.actual_height;
                if (tbh < 16) {
                    tbh = (int)morph_topbar->layer_surface->current.desired_height;
                }
                if (tbh < 16) {
                    tbh = 28;
                }
                int tmargin = (int)morph_topbar->layer_surface->current.margin.top;
                if (tmargin < 0) {
                    tmargin = 0;
                }
                int topbar_base_y = full_box.y + tmargin;
                int topbar_hidden_y = full_box.y - tbh;
                morph->slide_topbar = true;
                morph->topbar = morph_topbar;
                if (maximize) {
                    morph->topbar_start_y = have_topbar_reveal ? saved_topbar_y : topbar_base_y;
                    morph->topbar_end_y = topbar_hidden_y;
                } else {
                    morph->topbar_start_y = have_topbar_reveal ? saved_topbar_y : topbar_hidden_y;
                    morph->topbar_end_y = topbar_base_y;
                }
            }

            if (morph_dock != NULL && morph_dock->mapped &&
                morph_dock->scene_layer != NULL && morph_dock->scene_layer->tree != NULL) {
                uint32_t dock_edge = AGILDO_SHELL_V1_EDGE_BOTTOM;
                int dock_base_pos = 0;
                int dock_hidden_pos = 0;
                compute_dock_slide_metrics(
                    server,
                    morph_output,
                    morph_dock,
                    &full_box,
                    &dock_edge,
                    &dock_base_pos,
                    &dock_hidden_pos,
                    NULL
                );
                bool is_horiz = (dock_edge == AGILDO_SHELL_V1_EDGE_LEFT ||
                                 dock_edge == AGILDO_SHELL_V1_EDGE_RIGHT);
                int saved_dock_pos = is_horiz ? saved_dock_x : saved_dock_y;
                int min_pos = dock_base_pos < dock_hidden_pos ? dock_base_pos : dock_hidden_pos;
                int max_pos = dock_base_pos > dock_hidden_pos ? dock_base_pos : dock_hidden_pos;
                morph->slide_dock = true;
                morph->dock = morph_dock;
                morph->dock_edge = dock_edge;
                if (maximize) {
                    morph->dock_start_pos =
                        (have_dock_reveal && saved_dock_pos >= min_pos &&
                         saved_dock_pos <= max_pos)
                        ? saved_dock_pos
                        : dock_base_pos;
                    morph->dock_end_pos = dock_hidden_pos;
                } else {
                    morph->dock_start_pos =
                        (have_dock_reveal && saved_dock_pos >= min_pos &&
                         saved_dock_pos <= max_pos)
                        ? saved_dock_pos
                        : dock_hidden_pos;
                    morph->dock_end_pos = dock_base_pos;
                }
            }
        }

        if (morph->slide_topbar && server->topbar_reveal.state != AGILDO_TOPBAR_IDLE) {
            reset_topbar_reveal(server, "morph_takeover");
        }
        if (morph->slide_dock && server->dock_reveal.state != AGILDO_TOPBAR_IDLE) {
            reset_dock_reveal(server, "morph_takeover");
        }

        morph->configure_serial = size_serial;
        morph->target_rect = target_rect;
        morph->wait_start_ms = monotonic_ms_now();
        wl_list_insert(&server->morph_anims, &morph->link);
        toplevel->morph_anim = morph;
        wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
        apply_morph_layer_positions(morph, 0.0);
        schedule_output_frames(server);
    }

    update_dock_occlusion(toplevel->server);
    broadcast_focused_toplevel(toplevel->server);
    mark_backdrop_dirty(toplevel->server);
    sync_topbar_reveal_state(toplevel->server);
}

void set_toplevel_fullscreen(struct AgildoToplevel *toplevel, bool fullscreen) {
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

    cancel_toplevel_open_animation(toplevel, true);
    cancel_toplevel_morph_animation(toplevel, true);
    cancel_toplevel_switch_animation(toplevel, true);

    if (toplevel == toplevel->server->grabbed_toplevel) {
        reset_cursor_mode(toplevel->server);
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

        toplevel->has_pending_fullscreen_restore = false;
        struct wlr_box geo = xdg_surface->geometry;
        int cur_x = toplevel->scene_tree->node.x;
        int cur_y = toplevel->scene_tree->node.y;
        int cur_w = geo.width;
        int cur_h = geo.height;
        if (cur_w < 100 || cur_h < 100) {
            if (toplevel->has_saved_geometry &&
                toplevel->saved_geometry.width >= 100 &&
                toplevel->saved_geometry.height >= 100) {
                cur_x = toplevel->saved_geometry.x;
                cur_y = toplevel->saved_geometry.y;
                cur_w = toplevel->saved_geometry.width;
                cur_h = toplevel->saved_geometry.height;
            } else {
                const struct AgildoSavedWindowPos *persisted = find_saved_position(
                    toplevel->server, toplevel->xdg_toplevel->app_id
                );
                if (persisted != NULL && persisted->width >= 100 && persisted->height >= 100) {
                    cur_x = persisted->x;
                    cur_y = persisted->y;
                    cur_w = persisted->width;
                    cur_h = persisted->height;
                } else {
                    if (cur_w < 100) cur_w = 800;
                    if (cur_h < 100) cur_h = 600;
                }
            }
        }
        toplevel->was_maximized_before_fullscreen = toplevel->maximized;
        toplevel->saved_fullscreen_geometry = (struct wlr_box){
            .x = cur_x,
            .y = cur_y,
            .width = cur_w,
            .height = cur_h,
        };
        toplevel->has_saved_fullscreen_geometry = true;
        toplevel->fullscreen = true;
        reset_topbar_reveal(toplevel->server, "fullscreen");
        reset_dock_reveal(toplevel->server, "fullscreen");

        wlr_scene_node_set_position(&toplevel->scene_tree->node, full_box.x, full_box.y);
        sync_fullscreen_tree_stacking(toplevel->server);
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
                toplevel->has_pending_fullscreen_restore = false;
                wlr_scene_node_set_position(&toplevel->scene_tree->node, work.x, work.y);
                wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, true);
                wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, work.width, work.height);
                if (toplevel->foreign_handle != NULL) {
                    wlr_foreign_toplevel_handle_v1_set_maximized(toplevel->foreign_handle, true);
                }
            }
        } else {
            int rx = 40;
            int ry = 40;
            int rw = 0;
            int rh = 0;
            if (toplevel->has_saved_fullscreen_geometry &&
                toplevel->saved_fullscreen_geometry.width >= 100 &&
                toplevel->saved_fullscreen_geometry.height >= 100) {
                rx = toplevel->saved_fullscreen_geometry.x;
                ry = toplevel->saved_fullscreen_geometry.y;
                rw = toplevel->saved_fullscreen_geometry.width;
                rh = toplevel->saved_fullscreen_geometry.height;
            } else {
                const struct AgildoSavedWindowPos *persisted = find_saved_position(
                    toplevel->server, toplevel->xdg_toplevel->app_id
                );
                if (persisted != NULL && persisted->width >= 100 && persisted->height >= 100) {
                    rx = persisted->x;
                    ry = persisted->y;
                    rw = persisted->width;
                    rh = persisted->height;
                }
            }
            clamp_toplevel_position_for_size(toplevel, rw, rh, &rx, &ry, false);
            wlr_scene_node_set_position(&toplevel->scene_tree->node, rx, ry);
            wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, false);
            uint32_t restore_serial = wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, rw, rh);
            toplevel->has_pending_fullscreen_restore = (rw >= 100 && rh >= 100);
            toplevel->pending_fullscreen_restore_serial = restore_serial;
            toplevel->pending_fullscreen_restore_box = (struct wlr_box){
                .x = rx,
                .y = ry,
                .width = rw,
                .height = rh,
            };
        }

        wlr_log(WLR_DEBUG, "[agildo:fullscreen] id=%u fullscreen=0", toplevel->id);
        sync_fullscreen_tree_stacking(toplevel->server);
    }

    update_dock_occlusion(toplevel->server);
    broadcast_focused_toplevel(toplevel->server);
    mark_backdrop_dirty(toplevel->server);
    sync_topbar_reveal_state(toplevel->server);
}

void focus_toplevel(struct AgildoToplevel *toplevel) {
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
        sync_fullscreen_tree_stacking(server);
        wlr_scene_node_raise_to_top(&toplevel->scene_tree->node);
        if (toplevel->open_anim != NULL && toplevel->open_anim->tree != NULL) {
            wlr_scene_node_place_above(
                &toplevel->open_anim->tree->node, &toplevel->scene_tree->node
            );
        }
        if (toplevel->morph_anim != NULL && toplevel->morph_anim->tree != NULL) {
            wlr_scene_node_place_above(
                &toplevel->morph_anim->tree->node, &toplevel->scene_tree->node
            );
        }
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
    if (server->focused_xwayland != NULL) {
        struct AgildoXwaylandView *prev_xv = server->focused_xwayland;
        if (prev_id == 0) {
            prev_id = prev_xv->id;
        }
        if (prev_xv->xsurface != NULL) {
            wlr_xwayland_surface_activate(prev_xv->xsurface, false);
        }
        if (prev_xv->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(prev_xv->foreign_handle, false);
        }
        server->focused_xwayland = NULL;
    }

    wlr_scene_node_raise_to_top(&toplevel->scene_tree->node);
    if (toplevel->open_anim != NULL && toplevel->open_anim->tree != NULL) {
        wlr_scene_node_place_above(
            &toplevel->open_anim->tree->node, &toplevel->scene_tree->node
        );
    }
    if (toplevel->morph_anim != NULL && toplevel->morph_anim->tree != NULL) {
        wlr_scene_node_place_above(
            &toplevel->morph_anim->tree->node, &toplevel->scene_tree->node
        );
    }
    wl_list_remove(&toplevel->link);
    wl_list_insert(&server->toplevels, &toplevel->link);
    wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, true);
    if (toplevel->foreign_handle != NULL) {
        wlr_foreign_toplevel_handle_v1_set_activated(toplevel->foreign_handle, true);
    }
    server->focused_toplevel = toplevel;
    if (server->active_constraint != NULL &&
        wlr_surface_get_root_surface(server->active_constraint->surface) != surface) {
        deactivate_pointer_constraint(server);
    }
    sync_fullscreen_tree_stacking(server);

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
    mark_backdrop_dirty(server);
    sync_topbar_reveal_state(server);
}

static void set_toplevel_minimized(struct AgildoToplevel *toplevel, bool minimize) {
    if (toplevel == NULL || toplevel->server == NULL || !toplevel->mapped) {
        return;
    }

    struct AgildoServer *server = toplevel->server;
    if (toplevel->minimized == minimize) {
        return;
    }

    cancel_toplevel_open_animation(toplevel, false);
    cancel_toplevel_morph_animation(toplevel, false);
    cancel_toplevel_switch_animation(toplevel, false);

    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    struct wlr_surface *root_surface = toplevel->xdg_toplevel->base->surface;
    int base_w = geo.width > 0
        ? geo.width
        : (root_surface != NULL && root_surface->current.width > 0
            ? root_surface->current.width
            : 100);
    int base_h = geo.height > 0
        ? geo.height
        : (root_surface != NULL && root_surface->current.height > 0
            ? root_surface->current.height
            : 100);
    struct wlr_box icon_box = get_minimize_target_box(toplevel);

    double start_progress = 0.0;
    enum AgildoAnimKind prev_kind = toplevel->anim_kind;
    if (prev_kind != AGILDO_ANIM_NONE) {
        start_progress = agildo_clamp01(1.0 - toplevel->anim_last_progress);
    }

    toplevel->minimized = minimize;
    toplevel->anim_effect_mode = server->minimize_effect;
    toplevel->anim_duration_ms =
        (toplevel->anim_effect_mode == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) ? 280 : 300;
    const char *effect_name =
        (toplevel->anim_effect_mode == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH)
        ? "squash"
        : "magic_lamp";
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
        /* wlroots 0.20 translates xdg_tree by (-geo.x, -geo.y), so
         * scene_tree->node.(x,y) already matches the cropped snapshot origin. */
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
                focus_next_visible_fallback(server, toplevel, NULL);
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
            "[agildo:anim] id=%u type=minimize start from=(%d,%d %dx%d) to=(%d,%d %dx%d) duration_ms=%d effect=%s",
            toplevel->id,
            toplevel->anim_win_box.x,
            toplevel->anim_win_box.y,
            toplevel->anim_win_box.width,
            toplevel->anim_win_box.height,
            toplevel->anim_icon_box.x,
            toplevel->anim_icon_box.y,
            toplevel->anim_icon_box.width,
            toplevel->anim_icon_box.height,
            toplevel->anim_duration_ms,
            effect_name
        );
        update_dock_occlusion(server);
        broadcast_focused_toplevel(server);
        mark_backdrop_dirty(server);
        sync_topbar_reveal_state(server);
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
            "[agildo:anim] id=%u type=restore start from=(%d,%d %dx%d) to=(%d,%d %dx%d) duration_ms=%d effect=%s",
            toplevel->id,
            toplevel->anim_icon_box.x,
            toplevel->anim_icon_box.y,
            toplevel->anim_icon_box.width,
            toplevel->anim_icon_box.height,
            toplevel->anim_win_box.x,
            toplevel->anim_win_box.y,
            toplevel->anim_win_box.width,
            toplevel->anim_win_box.height,
            toplevel->anim_duration_ms,
            effect_name
        );
        focus_toplevel(toplevel);
        if (toplevel->anim_tree != NULL) {
            wlr_scene_node_raise_to_top(&toplevel->anim_tree->node);
        }
        mark_backdrop_dirty(server);
        sync_topbar_reveal_state(server);
        schedule_output_frames(server);
    }
}

void cycle_focus(struct AgildoServer *server) {
    struct AgildoWindowSlot {
        bool is_xw;
        uint32_t id;
        union {
            struct AgildoToplevel *tl;
            struct AgildoXwaylandView *xv;
        } ptr;
    };

    int visible_count = 0;
    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        if (t->mapped && !t->minimized) {
            visible_count++;
        }
    }
    struct AgildoXwaylandView *xv = NULL;
    wl_list_for_each(xv, &server->xwayland_views, link) {
        if (xv->mapped && !xv->minimized && !xv->override_redirect) {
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

    /* Caso clássico puro Wayland: preserva rotação direta da lista server->toplevels */
    if (find_next_visible_xwayland(server, NULL) == NULL) {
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
        return;
    }

    struct AgildoWindowSlot *slots = calloc((size_t)visible_count, sizeof(*slots));
    if (slots == NULL) {
        return;
    }
    int idx = 0;
    wl_list_for_each(t, &server->toplevels, link) {
        if (t->mapped && !t->minimized) {
            slots[idx++] = (struct AgildoWindowSlot){
                .is_xw = false, .id = t->id, .ptr.tl = t
            };
        }
    }
    wl_list_for_each(xv, &server->xwayland_views, link) {
        if (xv->mapped && !xv->minimized && !xv->override_redirect) {
            slots[idx++] = (struct AgildoWindowSlot){
                .is_xw = true, .id = xv->id, .ptr.xv = xv
            };
        }
    }

    int cur_idx = 0;
    for (int i = 0; i < idx; ++i) {
        if ((!slots[i].is_xw && slots[i].ptr.tl == server->focused_toplevel) ||
            (slots[i].is_xw && slots[i].ptr.xv == server->focused_xwayland)) {
            cur_idx = i;
            break;
        }
    }
    int next_idx = (cur_idx + 1) % idx;
    uint32_t cur_id = slots[cur_idx].id;
    uint32_t next_id = slots[next_idx].id;
    struct AgildoWindowSlot target = slots[next_idx];
    free(slots);

    wlr_log(
        WLR_DEBUG,
        "[agildo:cycle] Alternando foco: %u -> %u (total=%d)",
        cur_id,
        next_id,
        visible_count
    );
    if (target.is_xw) {
        focus_xwayland_view(target.ptr.xv);
    } else {
        focus_toplevel(target.ptr.tl);
    }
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
        trigger_dock_switch_animation(toplevel->server, toplevel, NULL);
    }
}

void send_foreign_mapping_for_handle(
    struct wl_resource *shell_res,
    uint32_t id,
    uint32_t pid,
    struct wlr_foreign_toplevel_handle_v1 *handle
) {
    if (shell_res == NULL || handle == NULL || id == 0 ||
        wl_resource_get_version(shell_res) < 9) {
        return;
    }
    struct wl_client *target_client = wl_resource_get_client(shell_res);
    struct wl_resource *fres = NULL;
    wl_resource_for_each(fres, &handle->resources) {
        if (wl_resource_get_client(fres) == target_client) {
            agildo_shell_v1_send_toplevel_foreign_mapping(
                shell_res, id, wl_resource_get_id(fres), pid
            );
            break;
        }
    }
}

uint32_t toplevel_client_pid(const struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->xdg_toplevel == NULL ||
        toplevel->xdg_toplevel->resource == NULL) {
        return 0;
    }
    pid_t cpid = 0;
    wl_client_get_credentials(
        wl_resource_get_client(toplevel->xdg_toplevel->resource),
        &cpid,
        NULL,
        NULL
    );
    return cpid > 0 ? (uint32_t)cpid : 0;
}

static void broadcast_foreign_mapping_for_toplevel(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL || toplevel->server->destroying ||
        toplevel->foreign_handle == NULL) {
        return;
    }
    uint32_t pid = toplevel_client_pid(toplevel);
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &toplevel->server->agildo_shell_resources, link) {
        send_foreign_mapping_for_handle(
            client->resource, toplevel->id, pid, toplevel->foreign_handle
        );
    }
}

void broadcast_foreign_mapping_for_xwayland(struct AgildoXwaylandView *view) {
    if (view == NULL || view->server == NULL || view->server->destroying ||
        view->foreign_handle == NULL || view->xsurface == NULL) {
        return;
    }
    uint32_t pid = view->xsurface->pid > 0 ? (uint32_t)view->xsurface->pid : 0;
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &view->server->agildo_shell_resources, link) {
        send_foreign_mapping_for_handle(
            client->resource, view->id, pid, view->foreign_handle
        );
    }
}

bool get_layer_resting_origin(
    struct AgildoServer *server,
    struct AgildoLayerSurface *layer,
    int *out_x,
    int *out_y
) {
    if (layer == NULL || layer->scene_layer == NULL || layer->scene_layer->tree == NULL) {
        return false;
    }
    int bx = layer->scene_layer->tree->node.x;
    int by = layer->scene_layer->tree->node.y;
    if (server != NULL &&
        server->dock_reveal.state != AGILDO_TOPBAR_IDLE &&
        server->dock_reveal.dock == layer) {
        if (server->dock_reveal.edge == AGILDO_SHELL_V1_EDGE_LEFT ||
            server->dock_reveal.edge == AGILDO_SHELL_V1_EDGE_RIGHT) {
            bx = server->dock_reveal.dock_base_pos;
        } else {
            by = server->dock_reveal.dock_base_pos;
        }
    }
    if (out_x != NULL) *out_x = bx;
    if (out_y != NULL) *out_y = by;
    return true;
}

bool apply_foreign_set_rectangle_event(
    struct AgildoServer *server,
    uint32_t id,
    const struct wlr_foreign_toplevel_handle_v1_set_rectangle_event *event,
    bool *out_has_target,
    struct wlr_box *out_local,
    struct wlr_box *out_layout
) {
    if (event == NULL || out_has_target == NULL ||
        out_local == NULL || out_layout == NULL) {
        return false;
    }

    if (event->width <= 0 || event->height <= 0) {
        *out_has_target = false;
        *out_local = (struct wlr_box){0};
        *out_layout = (struct wlr_box){0};
        wlr_log(WLR_DEBUG, "[agildo:foreign] set_rectangle id=%u cleared", id);
        return false;
    }

    *out_local = (struct wlr_box){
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
            int bx = 0;
            int by = 0;
            if (get_layer_resting_origin(server, layer, &bx, &by)) {
                layout_x += bx;
                layout_y += by;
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

    *out_layout = (struct wlr_box){
        .x = layout_x,
        .y = layout_y,
        .width = event->width,
        .height = event->height,
    };
    *out_has_target = true;

    wlr_log(
        WLR_DEBUG,
        "[agildo:foreign] set_rectangle id=%u rect=(%d,%d %dx%d) layout=(%d,%d %dx%d)",
        id,
        event->x,
        event->y,
        event->width,
        event->height,
        layout_x,
        layout_y,
        event->width,
        event->height
    );
    return true;
}

static void foreign_handle_set_rectangle(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel =
        wl_container_of(listener, toplevel, foreign_set_rectangle);
    struct wlr_foreign_toplevel_handle_v1_set_rectangle_event *event = data;
    apply_foreign_set_rectangle_event(
        toplevel->server,
        toplevel->id,
        event,
        &toplevel->has_minimize_target,
        &toplevel->minimize_target_local,
        &toplevel->minimize_target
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

    broadcast_foreign_mapping_for_toplevel(toplevel);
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

void update_toplevel_backdrop(struct AgildoToplevel *toplevel) {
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

static void clamp_box_to_work_area_for_size(
    struct AgildoToplevel *toplevel,
    int win_w_arg,
    int win_h_arg,
    int *in_out_x,
    int *in_out_y
) {
    struct wlr_box work = {0};
    if (!get_toplevel_work_area(toplevel, &work, NULL)) {
        return;
    }
    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int win_w = win_w_arg > 0 ? win_w_arg : (geo.width > 0 ? geo.width : 100);
    int win_h = win_h_arg > 0 ? win_h_arg : (geo.height > 0 ? geo.height : 100);
    int min_x = work.x;
    int max_x = work.x + work.width - win_w;
    int min_y = work.y;
    int max_y = work.y + work.height - win_h;
    if (max_x < min_x) {
        max_x = min_x;
    }
    if (max_y < min_y) {
        max_y = min_y;
    }
    if (*in_out_x < min_x) {
        *in_out_x = min_x;
    } else if (*in_out_x > max_x) {
        *in_out_x = max_x;
    }
    if (*in_out_y < min_y) {
        *in_out_y = min_y;
    } else if (*in_out_y > max_y) {
        *in_out_y = max_y;
    }
    clamp_toplevel_position_for_size(toplevel, win_w, win_h, in_out_x, in_out_y, false);
}

static void clamp_box_to_work_area(
    struct AgildoToplevel *toplevel,
    int *in_out_x,
    int *in_out_y
) {
    clamp_box_to_work_area_for_size(toplevel, 0, 0, in_out_x, in_out_y);
}

static void center_toplevel_in_work_area(
    struct AgildoToplevel *toplevel,
    int *out_x,
    int *out_y
) {
    struct wlr_box usable = {0};
    if (!get_toplevel_work_area(toplevel, &usable, NULL)) {
        *out_x = 40;
        *out_y = 40;
        return;
    }
    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int win_w = geo.width > 0 ? geo.width : 800;
    int win_h = geo.height > 0 ? geo.height : 600;
    int cx = usable.x + (usable.width - win_w) / 2;
    int cy = usable.y + (usable.height - win_h) / 2;
    clamp_box_to_work_area(toplevel, &cx, &cy);
    *out_x = cx;
    *out_y = cy;
}

static void xdg_toplevel_map(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, map);
    struct AgildoServer *server = toplevel->server;

    const char *app_id_cur = toplevel->xdg_toplevel->app_id
        ? toplevel->xdg_toplevel->app_id
        : "";

    if (!toplevel->mapped) {
        wl_list_insert(&server->toplevels, &toplevel->link);
        toplevel->mapped = true;

        if (!toplevel->maximized && !toplevel->fullscreen) {
            const struct AgildoSavedWindowPos *saved =
                find_saved_position(server, app_id_cur);
            if (saved != NULL) {
                int pos_x = saved->x;
                int pos_y = saved->y;
                int rw = saved->width;
                int rh = saved->height;
                if (rw >= 100 && rh >= 100) {
                    struct wlr_box usable = {0};
                    if (get_toplevel_work_area(toplevel, &usable, NULL)) {
                        if (rw > usable.width) rw = usable.width;
                        if (rh > usable.height) rh = usable.height;
                    }
                    clamp_box_to_work_area_for_size(toplevel, rw, rh, &pos_x, &pos_y);
                } else {
                    clamp_box_to_work_area(toplevel, &pos_x, &pos_y);
                }
                wlr_scene_node_set_position(&toplevel->scene_tree->node, pos_x, pos_y);
                toplevel->anim_restore_x = pos_x;
                toplevel->anim_restore_y = pos_y;
                toplevel->has_restored_pos = true;
                toplevel->needs_initial_center = false;
                if (!toplevel->applied_saved_size &&
                    rw >= 100 && rh >= 100) {
                    wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, rw, rh);
                    toplevel->applied_saved_size = true;
                }
                wlr_log(
                    WLR_DEBUG,
                    "[agildo:placement] id=%u app_id='%s' mode=restored pos=(%d,%d) size=%dx%d",
                    toplevel->id,
                    app_id_cur,
                    pos_x,
                    pos_y,
                    saved->width,
                    saved->height
                );
            } else {
                struct wlr_box usable = {0};
                get_toplevel_work_area(toplevel, &usable, NULL);
                int pos_x = 0;
                int pos_y = 0;
                center_toplevel_in_work_area(toplevel, &pos_x, &pos_y);
                struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
                toplevel->needs_initial_center = (geo.width <= 0 || geo.height <= 0);
                toplevel->has_restored_pos = false;
                wlr_scene_node_set_position(&toplevel->scene_tree->node, pos_x, pos_y);
                toplevel->anim_restore_x = pos_x;
                toplevel->anim_restore_y = pos_y;
                wlr_log(
                    WLR_DEBUG,
                    "[agildo:placement] id=%u app_id='%s' mode=centered pos=(%d,%d) work=(%d,%d %dx%d)",
                    toplevel->id,
                    app_id_cur,
                    pos_x,
                    pos_y,
                    usable.x,
                    usable.y,
                    usable.width,
                    usable.height
                );
            }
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
    if (!server->destroying && !toplevel->minimized && !toplevel->fullscreen) {
        toplevel->map_time_ms = monotonic_ms_now();
        struct wlr_xdg_surface *xdg_surface = toplevel->xdg_toplevel->base;
        int w = xdg_surface->geometry.width;
        int h = xdg_surface->geometry.height;
        if (w <= 0 && xdg_surface->surface != NULL) {
            w = xdg_surface->surface->current.width;
            h = xdg_surface->surface->current.height;
        }
        if (w >= 16 && h >= 16 && start_toplevel_open_animation(toplevel)) {
            toplevel->pending_open_anim = false;
        } else {
            toplevel->pending_open_anim = true;
        }
    }
    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
    mark_backdrop_dirty(server);
    sync_topbar_reveal_state(server);
}

static void xdg_toplevel_unmap(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, unmap);
    struct AgildoServer *server = toplevel->server;

    wlr_log(WLR_DEBUG, "[agildo:unmap] id=%u", toplevel->id);

    if (toplevel->xdg_toplevel != NULL && toplevel->xdg_toplevel->base != NULL) {
        detach_blur_node_for_surface(server, toplevel->xdg_toplevel->base->surface);
    }
    if (server->topbar_reveal.pushed_toplevel == toplevel) {
        reset_topbar_reveal(server, "toplevel_unmap");
    }
    if (server->dock_reveal.max_toplevel == toplevel) {
        reset_dock_reveal(server, "toplevel_unmap");
    }
    cancel_toplevel_open_animation(toplevel, false);
    cancel_toplevel_morph_animation(toplevel, false);
    cancel_toplevel_switch_animation(toplevel, false);
    if (toplevel->anim_kind != AGILDO_ANIM_NONE) {
        cancel_toplevel_animation(toplevel);
    }

    if (toplevel->mapped && !server->destroying) {
        save_toplevel_geometry(toplevel);
        start_toplevel_close_animation(toplevel);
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
    toplevel->has_pending_fullscreen_restore = false;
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

    if (server->active_constraint != NULL &&
        toplevel->xdg_toplevel != NULL && toplevel->xdg_toplevel->base != NULL &&
        wlr_surface_get_root_surface(server->active_constraint->surface) ==
            toplevel->xdg_toplevel->base->surface) {
        deactivate_pointer_constraint(server);
    }

    if (server->focused_toplevel == toplevel) {
        server->focused_toplevel = NULL;
    }
    sync_fullscreen_tree_stacking(server);

    if (!server->destroying && was_focused && server->focused_layer == NULL) {
        focus_next_visible_fallback(server, NULL, NULL);
    }

    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
    mark_backdrop_dirty(server);
    sync_topbar_reveal_state(server);
}

static void xdg_toplevel_commit(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, commit);
    struct wlr_xdg_surface *xdg_surface = toplevel->xdg_toplevel->base;

    if (xdg_surface->initial_commit) {
        notify_surface_preferred_scale(
            xdg_surface->surface,
            get_primary_output(toplevel->server)
        );
        if (toplevel->decoration != NULL) {
            wlr_xdg_toplevel_decoration_v1_set_mode(
                toplevel->decoration, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE
            );
        }
        wlr_xdg_toplevel_set_wm_capabilities(
            toplevel->xdg_toplevel,
            WLR_XDG_TOPLEVEL_WM_CAPABILITIES_WINDOW_MENU |
            WLR_XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE |
            WLR_XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN |
            WLR_XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE
        );
        if (toplevel->xdg_toplevel->requested.fullscreen) {
            set_toplevel_fullscreen(toplevel, true);
        } else if (toplevel->xdg_toplevel->requested.maximized) {
            set_toplevel_maximized(toplevel, true);
        } else {
            const struct AgildoSavedWindowPos *saved = find_saved_position(
                toplevel->server, toplevel->xdg_toplevel->app_id
            );
            if (saved != NULL && saved->width >= 100 && saved->height >= 100) {
                struct wlr_box usable = {0};
                int rw = saved->width;
                int rh = saved->height;
                if (get_toplevel_work_area(toplevel, &usable, NULL)) {
                    if (rw > usable.width) rw = usable.width;
                    if (rh > usable.height) rh = usable.height;
                }
                if (rw >= 100 && rh >= 100) {
                    wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, rw, rh);
                    toplevel->applied_saved_size = true;
                    return;
                }
            }
            wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, 0, 0);
        }
        return;
    }

    if (toplevel->mapped) {
        update_toplevel_backdrop(toplevel);

        int w = xdg_surface->geometry.width;
        int h = xdg_surface->geometry.height;
        if (toplevel->has_pending_fullscreen_restore && !toplevel->fullscreen &&
            !toplevel->maximized) {
            uint32_t commit_serial = xdg_surface->current.configure_serial;
            bool serial_ack = (toplevel->pending_fullscreen_restore_serial != 0 &&
                (int32_t)(commit_serial - toplevel->pending_fullscreen_restore_serial) >= 0);
            bool size_match = (w > 0 && h > 0 &&
                abs(w - toplevel->pending_fullscreen_restore_box.width) <= 4 &&
                abs(h - toplevel->pending_fullscreen_restore_box.height) <= 4);
            if (serial_ack || size_match) {
                int rx = toplevel->pending_fullscreen_restore_box.x;
                int ry = toplevel->pending_fullscreen_restore_box.y;
                toplevel->has_pending_fullscreen_restore = false;
                clamp_toplevel_position_for_size(toplevel, w, h, &rx, &ry, false);
                wlr_scene_node_set_position(&toplevel->scene_tree->node, rx, ry);
            }
        }
        if (w > 0 && h > 0 &&
            (w != toplevel->last_logged_width || h != toplevel->last_logged_height)) {
            bool first_size = (toplevel->last_logged_width == 0 && toplevel->last_logged_height == 0);
            toplevel->last_logged_width = w;
            toplevel->last_logged_height = h;
            if (first_size && !toplevel->maximized && !toplevel->fullscreen &&
                toplevel->anim_kind == AGILDO_ANIM_NONE) {
                if (toplevel->needs_initial_center && !toplevel->has_restored_pos) {
                    int cx = 0;
                    int cy = 0;
                    center_toplevel_in_work_area(toplevel, &cx, &cy);
                    wlr_scene_node_set_position(&toplevel->scene_tree->node, cx, cy);
                    toplevel->anim_restore_x = cx;
                    toplevel->anim_restore_y = cy;
                    toplevel->needs_initial_center = false;
                } else {
                    int cx = toplevel->scene_tree->node.x;
                    int cy = toplevel->scene_tree->node.y;
                    if (clamp_toplevel_position(toplevel, &cx, &cy, false)) {
                        wlr_scene_node_set_position(&toplevel->scene_tree->node, cx, cy);
                        toplevel->anim_restore_x = cx;
                        toplevel->anim_restore_y = cy;
                    }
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

        if (toplevel->morph_anim != NULL &&
            toplevel->morph_anim->state == AGILDO_MORPH_WAITING_COMMIT) {
            struct AgildoMorphAnim *manim = toplevel->morph_anim;
            uint32_t commit_serial = xdg_surface->current.configure_serial;
            bool serial_ack = (manim->configure_serial != 0 &&
                (int32_t)(commit_serial - manim->configure_serial) >= 0);
            bool size_changed = (w > 0 && h > 0 &&
                (abs(w - manim->old_rect.width) > 4 ||
                 abs(h - manim->old_rect.height) > 4));
            if (serial_ack || size_changed) {
                begin_morph_animation_phase(manim, false);
            }
        }

        if (toplevel->pending_open_anim) {
            uint64_t now_ms = monotonic_ms_now();
            if (toplevel->minimized || toplevel->fullscreen ||
                toplevel->anim_kind != AGILDO_ANIM_NONE ||
                toplevel->morph_anim != NULL ||
                (now_ms - toplevel->map_time_ms) > 800ULL) {
                toplevel->pending_open_anim = false;
            } else {
                struct wlr_surface *root_surface = xdg_surface->surface;
                int check_w = w > 0 ? w : (root_surface != NULL ? root_surface->current.width : 0);
                int check_h = h > 0 ? h : (root_surface != NULL ? root_surface->current.height : 0);
                if (check_w >= 16 && check_h >= 16) {
                    if (start_toplevel_open_animation(toplevel)) {
                        toplevel->pending_open_anim = false;
                    }
                }
            }
        }

        if (toplevel->minimized && has_agildo_shell_v2_client(toplevel->server)) {
            capture_and_broadcast_toplevel_thumbnail(toplevel, false);
        }
        mark_backdrop_dirty(toplevel->server);
    }
}

struct AgildoToplevel *toplevel_from_xdg_surface(struct wlr_xdg_surface *xdg_surface) {
    if (xdg_surface == NULL || xdg_surface->data == NULL) {
        return NULL;
    }
    struct wlr_scene_tree *xdg_tree = xdg_surface->data;
    if (xdg_tree->node.parent == NULL || xdg_tree->node.parent->node.data == NULL) {
        return NULL;
    }
    struct AgildoSceneData *tag = (struct AgildoSceneData *)xdg_tree->node.parent->node.data;
    if (tag->kind != AGILDO_NODE_TOPLEVEL) {
        return NULL;
    }
    return (struct AgildoToplevel *)tag->ptr;
}

static void xdg_toplevel_destroy(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, destroy);
    struct AgildoServer *server = toplevel->server;

    wlr_log(WLR_DEBUG, "[agildo:destroy] id=%u", toplevel->id);

    if (toplevel->xdg_toplevel != NULL && toplevel->xdg_toplevel->base != NULL) {
        detach_blur_node_for_surface(server, toplevel->xdg_toplevel->base->surface);
    }
    if (server->topbar_reveal.pushed_toplevel == toplevel) {
        reset_topbar_reveal(server, "toplevel_destroy");
    }
    if (server->dock_reveal.max_toplevel == toplevel) {
        reset_dock_reveal(server, "toplevel_destroy");
    }
    cancel_toplevel_open_animation(toplevel, false);
    cancel_toplevel_morph_animation(toplevel, false);
    cancel_toplevel_switch_animation(toplevel, false);
    cancel_toplevel_animation(toplevel);
    destroy_foreign_handle(toplevel);
    free(toplevel->thumb_pixels);
    toplevel->thumb_pixels = NULL;

    if (toplevel == server->grabbed_toplevel) {
        reset_cursor_mode(server);
    }
    if (server->active_constraint != NULL &&
        toplevel->xdg_toplevel != NULL && toplevel->xdg_toplevel->base != NULL &&
        wlr_surface_get_root_surface(server->active_constraint->surface) ==
            toplevel->xdg_toplevel->base->surface) {
        deactivate_pointer_constraint(server);
    }

    if (server->focused_toplevel == toplevel) {
        server->focused_toplevel = NULL;
    }
    sync_fullscreen_tree_stacking(server);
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

    if (toplevel->xdg_toplevel != NULL && toplevel->xdg_toplevel->base != NULL) {
        toplevel->xdg_toplevel->base->data = NULL;
    }
    toplevel->decoration = NULL;
    free(toplevel);
    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
}

static void xdg_toplevel_request_move(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, request_move);
    struct wlr_xdg_toplevel_move_event *event = data;
    if (event == NULL || toplevel->server == NULL || toplevel->server->seat == NULL) {
        return;
    }
    struct wlr_seat *seat = toplevel->server->seat;
    if (seat->pointer_state.button_count == 0 ||
        seat->pointer_state.focused_client != event->seat ||
        !wlr_seat_validate_pointer_grab_serial(seat, NULL, event->serial)) {
        wlr_log(
            WLR_DEBUG,
            "[agildo:move] ignorando request_move invalido id=%u serial=%u buttons=%zu",
            toplevel->id,
            event->serial,
            seat->pointer_state.button_count
        );
        return;
    }
    begin_interactive(toplevel, AGILDO_CURSOR_MOVE, 0, false);
}

static void xdg_toplevel_request_resize(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, request_resize);
    struct wlr_xdg_toplevel_resize_event *event = data;
    if (event == NULL || toplevel->server == NULL || toplevel->server->seat == NULL) {
        return;
    }
    struct wlr_seat *seat = toplevel->server->seat;
    if (seat->pointer_state.button_count == 0 ||
        seat->pointer_state.focused_client != event->seat ||
        !wlr_seat_validate_pointer_grab_serial(seat, NULL, event->serial)) {
        wlr_log(
            WLR_DEBUG,
            "[agildo:resize] ignorando request_resize invalido id=%u serial=%u buttons=%zu",
            toplevel->id,
            event->serial,
            seat->pointer_state.button_count
        );
        return;
    }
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

void server_new_xdg_toplevel(struct wl_listener *listener, void *data) {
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

static void xdg_popup_destroy(struct wl_listener *listener, void *data) {
    struct AgildoPopup *popup = wl_container_of(listener, popup, destroy);
    if (popup->xdg_popup != NULL && popup->xdg_popup->base != NULL) {
        detach_blur_node_for_surface(popup->server, popup->xdg_popup->base->surface);
    }
    wl_list_remove(&popup->track.link);
    wl_list_remove(&popup->commit.link);
    wl_list_remove(&popup->destroy.link);
    free(popup);
}

void server_new_xdg_popup(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, new_xdg_popup);
    struct wlr_xdg_popup *xdg_popup = data;

    if (xdg_popup->parent != NULL &&
        wlr_layer_surface_v1_try_from_wlr_surface(xdg_popup->parent) != NULL) {
        return;
    }

    struct AgildoPopup *popup = calloc(1, sizeof(*popup));
    if (popup == NULL) {
        return;
    }

    popup->server = server;
    popup->xdg_popup = xdg_popup;
    popup->track.xdg_popup = xdg_popup;
    wl_list_insert(&server->xdg_popups, &popup->track.link);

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

void handle_xdg_activation_request(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, request_activate);
    struct wlr_xdg_activation_v1_request_activate_event *event = data;
    if (server->destroying || event == NULL || event->surface == NULL) {
        return;
    }
    struct wlr_surface *root = wlr_surface_get_root_surface(event->surface);
    struct wlr_xdg_surface *xdg_surface = wlr_xdg_surface_try_from_wlr_surface(root);
    if (xdg_surface == NULL || xdg_surface->role != WLR_XDG_SURFACE_ROLE_TOPLEVEL) {
        return;
    }
    struct AgildoToplevel *toplevel = toplevel_from_xdg_surface(xdg_surface);
    if (toplevel == NULL || !toplevel->mapped) {
        return;
    }
    if (toplevel->minimized) {
        set_toplevel_minimized(toplevel, false);
    } else {
        trigger_dock_switch_animation(toplevel->server, toplevel, NULL);
    }
}

static void handle_decoration_request_mode(struct wl_listener *listener, void *data) {
    struct AgildoDecoration *dec = wl_container_of(listener, dec, request_mode);
    if (dec->wlr_decoration != NULL &&
        dec->wlr_decoration->toplevel != NULL &&
        dec->wlr_decoration->toplevel->base != NULL &&
        dec->wlr_decoration->toplevel->base->initialized) {
        wlr_xdg_toplevel_decoration_v1_set_mode(
            dec->wlr_decoration, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE
        );
    }
}

static void handle_decoration_destroy(struct wl_listener *listener, void *data) {
    struct AgildoDecoration *dec = wl_container_of(listener, dec, destroy);
    if (dec->wlr_decoration != NULL && dec->wlr_decoration->toplevel != NULL) {
        struct AgildoToplevel *toplevel =
            toplevel_from_xdg_surface(dec->wlr_decoration->toplevel->base);
        if (toplevel != NULL && toplevel->decoration == dec->wlr_decoration) {
            toplevel->decoration = NULL;
        }
    }
    wl_list_remove(&dec->request_mode.link);
    wl_list_remove(&dec->destroy.link);
    free(dec);
}

void handle_new_toplevel_decoration(struct wl_listener *listener, void *data) {
    (void)listener;
    struct wlr_xdg_toplevel_decoration_v1 *wlr_dec = data;
    struct AgildoDecoration *dec = calloc(1, sizeof(*dec));
    if (dec == NULL) {
        return;
    }
    dec->wlr_decoration = wlr_dec;
    dec->request_mode.notify = handle_decoration_request_mode;
    wl_signal_add(&wlr_dec->events.request_mode, &dec->request_mode);
    dec->destroy.notify = handle_decoration_destroy;
    wl_signal_add(&wlr_dec->events.destroy, &dec->destroy);

    if (wlr_dec->toplevel != NULL) {
        struct AgildoToplevel *toplevel =
            toplevel_from_xdg_surface(wlr_dec->toplevel->base);
        if (toplevel != NULL) {
            toplevel->decoration = wlr_dec;
        }
    }
    if (wlr_dec->toplevel != NULL &&
        wlr_dec->toplevel->base != NULL &&
        wlr_dec->toplevel->base->initialized) {
        wlr_xdg_toplevel_decoration_v1_set_mode(
            wlr_dec, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE
        );
    }
}
