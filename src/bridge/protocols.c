#include "wlr_internal.h"

static bool client_is_allowed_agildo_shell(
    const struct AgildoServer *server,
    const struct wl_client *client,
    bool warn_on_deny
);
static void broadcast_settings_output_scale(struct AgildoServer *server);
static void broadcast_settings_minimize_effect(struct AgildoServer *server);
static void broadcast_settings_wallpaper(struct AgildoServer *server);
static void broadcast_settings_cursor_config(struct AgildoServer *server);
static void broadcast_settings_pointer_config(struct AgildoServer *server);
static void broadcast_settings_keyboard_config(struct AgildoServer *server);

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
            cancel_toplevel_open_animation(t, true);
            cancel_toplevel_morph_animation(t, true);
            cancel_toplevel_switch_animation(t, true);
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
            save_toplevel_geometry(t);
            update_dock_occlusion(server);
            mark_backdrop_dirty(server);
        }
    } else if (strcmp(cmd, "click_desktop") == 0) {
        unfocus_desktop(server);
        mark_backdrop_dirty(server);
    } else if (sscanf(cmd, "resize_focused %d %d", &arg_x, &arg_y) == 2) {
        struct AgildoToplevel *t = server->focused_toplevel;
        if (t != NULL && t->mapped && !t->minimized) {
            int rw = arg_x > 100 ? arg_x : 100;
            int rh = arg_y > 100 ? arg_y : 100;
            struct wlr_box work = {0};
            struct wlr_box vis = {0};
            if (!t->fullscreen &&
                get_toplevel_work_area(t, &work, NULL) &&
                get_toplevel_visible_box(t, &vis)) {
                int max_w = work.x + work.width - vis.x;
                int max_h = work.y + work.height - vis.y;
                if (max_w >= 100 && rw > max_w) {
                    rw = max_w;
                }
                if (max_h >= 100 && rh > max_h) {
                    rh = max_h;
                }
            }
            wlr_xdg_toplevel_set_size(t->xdg_toplevel, rw, rh);
            update_dock_occlusion(server);
            mark_backdrop_dirty(server);
        }
    } else if (sscanf(cmd, "move_cursor %d %d", &arg_x, &arg_y) == 2) {
        wlr_cursor_warp_closest(server->cursor, NULL, (double)arg_x, (double)arg_y);
        process_cursor_motion(server, (uint32_t)monotonic_ms_now());
    } else if (sscanf(cmd, "click_cursor %d %d", &arg_x, &arg_y) == 2) {
        wlr_cursor_warp_closest(server->cursor, NULL, (double)arg_x, (double)arg_y);
        uint32_t now_ms = (uint32_t)monotonic_ms_now();
        process_cursor_motion(server, now_ms);
        double csx = 0.0;
        double csy = 0.0;
        struct wlr_surface *csurface = NULL;
        struct AgildoToplevel *ctoplevel = NULL;
        struct AgildoXwaylandView *cxv = NULL;
        struct AgildoLayerSurface *clayer = NULL;
        desktop_node_at_ex(
            server,
            server->cursor->x,
            server->cursor->y,
            &csurface,
            &csx,
            &csy,
            &ctoplevel,
            &cxv,
            &clayer
        );
        if (cxv != NULL) {
            if (cxv->override_redirect) {
                if (cxv->xsurface != NULL && cxv->xsurface->surface != NULL &&
                    wlr_xwayland_surface_override_redirect_wants_focus(cxv->xsurface)) {
                    keyboard_send_enter_surface(server, cxv->xsurface->surface);
                }
            } else if (find_exclusive_layer(server) == NULL) {
                focus_xwayland_view(cxv);
            }
        } else if (ctoplevel != NULL && find_exclusive_layer(server) == NULL) {
            focus_toplevel(ctoplevel);
        }
        wlr_log(
            WLR_DEBUG,
            "[agildo:control] click_cursor=(%d,%d) surface=%p xv=%p (vs=%.3f) local=(%.2f,%.2f)",
            arg_x,
            arg_y,
            (void *)csurface,
            (void *)cxv,
            cxv ? cxv->visual_scale : 0.0f,
            csx,
            csy
        );
        if (csurface != NULL) {
            wlr_seat_pointer_notify_enter(server->seat, csurface, csx, csy);
            wlr_seat_pointer_notify_motion(server->seat, now_ms, csx, csy);
            wlr_seat_pointer_notify_frame(server->seat);
        }
        wlr_seat_pointer_notify_button(
            server->seat, now_ms, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED
        );
        wlr_seat_pointer_notify_frame(server->seat);
        wlr_seat_pointer_notify_button(
            server->seat, now_ms + 1u, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED
        );
        wlr_seat_pointer_notify_frame(server->seat);
    } else if (sscanf(cmd, "xw_default_scale %d", &arg_x) == 1 && arg_x >= 0) {
        apply_xwayland_default_scale(server, (uint32_t)arg_x, true);
    } else if (strncmp(cmd, "xw_rule_set ", 12) == 0) {
        char match_buf[32] = {0};
        char pat_buf[256] = {0};
        int rule_scale = 0;
        if (sscanf(cmd + 12, "%31s %255s %d", match_buf, pat_buf, &rule_scale) == 3 &&
            rule_scale >= 0) {
            upsert_xwayland_scale_rule(
                server, pat_buf, xw_match_type_from_str(match_buf), (uint32_t)rule_scale, true
            );
        }
    } else if (strncmp(cmd, "xw_rule_del ", 12) == 0) {
        char match_buf[32] = {0};
        char pat_buf[256] = {0};
        if (sscanf(cmd + 12, "%31s %255s", match_buf, pat_buf) == 2) {
            remove_xwayland_scale_rule(
                server, pat_buf, xw_match_type_from_str(match_buf), true
            );
        }
    } else if (strcmp(cmd, "toggle_fullscreen") == 0) {
        struct AgildoToplevel *t = server->focused_toplevel;
        if (t != NULL && t->mapped && !t->minimized) {
            set_toplevel_fullscreen(t, !t->fullscreen);
        } else if (server->focused_xwayland != NULL &&
                   server->focused_xwayland->mapped &&
                   !server->focused_xwayland->minimized) {
            set_xwayland_fullscreen(
                server->focused_xwayland, !server->focused_xwayland->fullscreen
            );
        }
    } else if (strcmp(cmd, "alt+shift+c") == 0) {
        handle_keybinding(server, WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, XKB_KEY_c);
    } else if (strcmp(cmd, "alt+shift+q") == 0) {
        handle_keybinding(server, WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, XKB_KEY_q);
    } else {
        wlr_log(WLR_DEBUG, "[agildo:control] Comando desconhecido: '%s'", cmd);
    }
}

int handle_control_fifo(int fd, uint32_t mask, void *data) {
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
                int base_x = 0;
                int base_y = 0;
                if (get_layer_resting_origin(server, layer, &base_x, &base_y)) {
                    layout_x += base_x;
                    layout_y += base_y;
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

static void agildo_shell_request_logout(
    struct wl_client *client,
    struct wl_resource *resource
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->wl_display == NULL) {
        return;
    }
    wlr_log(WLR_INFO, "[agildo:logout] Encerramento limpo solicitado via agildo_shell_v1");
    wl_display_terminate(shell_client->server->wl_display);
}

static void agildo_shell_set_blur_region(
    struct wl_client *client,
    struct wl_resource *resource,
    struct wl_resource *surface_resource,
    int32_t x,
    int32_t y,
    int32_t width,
    int32_t height,
    int32_t corner_radius,
    uint32_t strength,
    uint32_t enabled
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->destroying || surface_resource == NULL) {
        return;
    }
    struct AgildoServer *server = shell_client->server;
    struct wlr_surface *wlr_surface = wlr_surface_from_resource(surface_resource);
    if (wlr_surface == NULL) {
        return;
    }

    struct AgildoBlurSurface *entry = find_blur_surface_entry(server, wlr_surface);
    if (enabled == 0 || width <= 0 || height <= 0) {
        if (entry != NULL) {
            wlr_log(
                WLR_DEBUG,
                "[agildo:blur] regiao removida surf=%p",
                (void *)wlr_surface
            );
            destroy_blur_surface_entry(entry);
            schedule_output_frames(server);
        }
        return;
    }

    bool created = false;
    if (entry == NULL) {
        entry = calloc(1, sizeof(*entry));
        if (entry == NULL) {
            return;
        }
        entry->server = server;
        entry->surface = wlr_surface;
        wl_list_init(&entry->blur_node_destroy.link);
        entry->blur_node_listener_active = false;
        entry->surface_destroy.notify = blur_surface_handle_destroy;
        wl_signal_add(&wlr_surface->events.destroy, &entry->surface_destroy);
        entry->surface_unmap.notify = blur_surface_handle_unmap;
        wl_signal_add(&wlr_surface->events.unmap, &entry->surface_unmap);
        entry->opacity = 1.0f;
        entry->has_anim_rect = false;
        wl_list_insert(&server->blur_surfaces, &entry->link);
        created = true;
    }

    uint32_t clamped_strength = strength;
    if (clamped_strength == 0) clamped_strength = 2;
    if (clamped_strength > 3) clamped_strength = 3;
    int clamped_radius = corner_radius > 0 ? corner_radius : 0;

    if (!created && entry->enabled &&
        entry->x == x && entry->y == y &&
        entry->width == width && entry->height == height &&
        entry->corner_radius == clamped_radius &&
        entry->strength == clamped_strength) {
        return;
    }

    bool state_changed = created || !entry->enabled ||
        entry->corner_radius != clamped_radius ||
        entry->strength != clamped_strength;

    entry->x = x;
    entry->y = y;
    entry->width = width;
    entry->height = height;
    entry->corner_radius = clamped_radius;
    entry->strength = clamped_strength;
    entry->enabled = true;
    entry->dirty = true;

    if (state_changed) {
        wlr_log(
            WLR_DEBUG,
            "[agildo:blur] regiao %s surf=%p rect=(%d,%d %dx%d) radius=%d strength=%u gpu=%d",
            created ? "registrada" : "atualizada",
            (void *)wlr_surface,
            x,
            y,
            width,
            height,
            clamped_radius,
            clamped_strength,
            server->blur.available ? 1 : 0
        );
    }
    schedule_output_frames(server);
}

static void agildo_shell_set_blur_presentation(
    struct wl_client *client,
    struct wl_resource *resource,
    struct wl_resource *surface_resource,
    int32_t x,
    int32_t y,
    int32_t width,
    int32_t height,
    uint32_t opacity_permille
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->destroying || surface_resource == NULL) {
        return;
    }
    struct AgildoServer *server = shell_client->server;
    struct wlr_surface *wlr_surface = wlr_surface_from_resource(surface_resource);
    if (wlr_surface == NULL) {
        return;
    }
    struct AgildoBlurSurface *entry = find_blur_surface_entry(server, wlr_surface);
    if (entry == NULL) {
        return;
    }
    uint32_t clamped_permille = opacity_permille > 1000u ? 1000u : opacity_permille;
    entry->opacity = (float)clamped_permille / 1000.0f;
    if (width >= 4 && height >= 4) {
        entry->has_anim_rect = true;
        entry->anim_x = x;
        entry->anim_y = y;
        entry->anim_width = width;
        entry->anim_height = height;
    } else {
        entry->has_anim_rect = false;
    }
    if (entry->blur_node != NULL) {
        apply_blur_node_presentation(entry);
    }
    schedule_output_frames(server);
}

static void send_compositor_settings_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    if (server == NULL || resource == NULL) {
        return;
    }
    if (wl_resource_get_version(resource) < 5) {
        return;
    }
    uint32_t pct = clamp_scale_percent_u32(server->current_scale_percent);
    uint32_t eff = (server->minimize_effect == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) ? 1u : 0u;
    agildo_shell_v1_send_compositor_settings(resource, pct, eff);
}

static void broadcast_compositor_settings(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        send_compositor_settings_to_resource(server, client->resource);
    }
}

static void apply_output_scale_percent(
    struct AgildoServer *server,
    uint32_t scale_percent,
    bool persist
) {
    if (server == NULL || server->destroying) {
        return;
    }
    uint32_t clamped_pct = clamp_scale_percent_u32(scale_percent);
    float new_scale = (float)clamped_pct / 100.0f;
    server->current_scale_percent = clamped_pct;
    server->output_scale = new_scale;
    if (persist) {
        server->has_saved_scale_percent = true;
        server->saved_scale_percent = clamped_pct;
        write_compositor_config(server);
    }

    struct AgildoToplevel *tl = NULL;
    struct AgildoToplevel *tl_tmp = NULL;
    wl_list_for_each_safe(tl, tl_tmp, &server->toplevels, link) {
        cancel_toplevel_open_animation(tl, true);
        cancel_toplevel_morph_animation(tl, true);
        cancel_toplevel_switch_animation(tl, true);
    }
    cancel_all_switch_anims(server, true);

    struct AgildoOutput *output = NULL;
    wl_list_for_each(output, &server->outputs, link) {
        if (output->wlr_output == NULL) {
            continue;
        }
        if (server->topbar_reveal.output == output) {
            reset_topbar_reveal(server, "scale_changed");
        }
        if (server->dock_reveal.output == output) {
            reset_dock_reveal(server, "scale_changed");
        }
        struct wlr_output_state state;
        wlr_output_state_init(&state);
        wlr_output_state_set_scale(&state, new_scale);
        if (!wlr_output_commit_state(output->wlr_output, &state)) {
            wlr_log(
                WLR_ERROR,
                "[agildo:scale] falha em wlr_output_commit_state output=%s scale=%.2f",
                output->wlr_output->name ? output->wlr_output->name : "",
                new_scale
            );
        }
        wlr_output_state_finish(&state);

        destroy_output_blur_resources(output);
        if (output->bg_rect != NULL) {
            int eff_w = 0;
            int eff_h = 0;
            wlr_output_effective_resolution(output->wlr_output, &eff_w, &eff_h);
            if (eff_w > 0 && eff_h > 0) {
                wlr_scene_rect_set_size(output->bg_rect, eff_w, eff_h);
            }
        }
        update_output_wallpaper(output);
        for (size_t li = 0; li < AGILDO_LAYER_COUNT; ++li) {
            struct AgildoLayerSurface *layer = NULL;
            wl_list_for_each(layer, &output->layers[li], link) {
                if (layer->layer_surface != NULL && layer->layer_surface->surface != NULL) {
                    notify_surface_preferred_scale(layer->layer_surface->surface, output);
                }
            }
        }
        arrange_layers(output);
    }

    if (server->cursor_mgr != NULL) {
        wlr_xcursor_manager_load(server->cursor_mgr, new_scale);
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    }

    struct AgildoBlurSurface *bentry = NULL;
    wl_list_for_each(bentry, &server->blur_surfaces, link) {
        bentry->dirty = true;
    }

    reposition_visible_toplevels_for_work_area(server);
    update_dock_occlusion(server);
    update_output_manager_config(server);
    update_xwayland_workarea(server);
    reapply_all_xwayland_scales(server);
    mark_backdrop_dirty(server);
    sync_topbar_reveal_state(server);
    broadcast_compositor_settings(server);
    broadcast_settings_output_scale(server);
    schedule_output_frames(server);

    wlr_log(
        WLR_INFO,
        "[agildo:scale] live scale_percent=%u (%.2f)",
        clamped_pct,
        new_scale
    );
}

static void apply_minimize_effect(
    struct AgildoServer *server,
    uint32_t effect_mode,
    bool persist
) {
    if (server == NULL || server->destroying) {
        return;
    }
    uint32_t clamped_effect =
        (effect_mode == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) ? 1u : 0u;
    server->minimize_effect = clamped_effect;
    if (persist) {
        write_compositor_config(server);
    }
    broadcast_compositor_settings(server);
    broadcast_settings_minimize_effect(server);
    wlr_log(
        WLR_INFO,
        "[agildo:settings] minimize_effect=%u (%s)",
        clamped_effect,
        clamped_effect == 1u ? "squash" : "magic_lamp"
    );
}

/* deprecated: migrated to agildo_settings_v1; removed in Fase 2.4 */
static void agildo_shell_set_output_scale(
    struct wl_client *client,
    struct wl_resource *resource,
    uint32_t scale_percent
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->destroying) {
        return;
    }
    apply_output_scale_percent(shell_client->server, scale_percent, true);
}

/* deprecated: migrated to agildo_settings_v1; removed in Fase 2.4 */
static void agildo_shell_set_minimize_effect(
    struct wl_client *client,
    struct wl_resource *resource,
    uint32_t effect_mode
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->destroying) {
        return;
    }
    apply_minimize_effect(shell_client->server, effect_mode, true);
}

static void send_wallpaper_changed_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    if (server == NULL || resource == NULL) {
        return;
    }
    if (wl_resource_get_version(resource) < 7) {
        return;
    }
    agildo_shell_v1_send_wallpaper_changed(
        resource,
        server->wallpaper_path ? server->wallpaper_path : ""
    );
}

static void broadcast_wallpaper_changed(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        send_wallpaper_changed_to_resource(server, client->resource);
    }
    broadcast_settings_wallpaper(server);
}

static bool apply_wallpaper_path(
    struct AgildoServer *server,
    const char *path,
    bool persist
) {
    if (server == NULL || server->destroying ||
        path == NULL || path[0] == '\0' || strlen(path) >= 2048) {
        return false;
    }

    struct wlr_buffer *new_buf = load_wallpaper_buffer(path);
    if (new_buf == NULL) {
        wlr_log(
            WLR_ERROR,
            "[agildo:wallpaper] Nao foi possivel trocar para '%s'; mantendo wallpaper atual.",
            path
        );
        return false;
    }

    if (server->wallpaper_blur_tex != NULL) {
        wlr_texture_destroy(server->wallpaper_blur_tex);
        server->wallpaper_blur_tex = NULL;
    }

    struct wlr_buffer *old_buf = server->wallpaper_buffer;
    server->wallpaper_buffer = new_buf;

    char *new_path = strdup(path);
    if (new_path != NULL) {
        free(server->wallpaper_path);
        server->wallpaper_path = new_path;
    }

    if (persist) {
        char *saved_copy = strdup(path);
        if (saved_copy != NULL) {
            free(server->saved_wallpaper_path);
            server->saved_wallpaper_path = saved_copy;
        }
        write_compositor_config(server);
    }

    struct AgildoOutput *output = NULL;
    wl_list_for_each(output, &server->outputs, link) {
        update_output_wallpaper(output);
    }

    if (old_buf != NULL) {
        wlr_buffer_drop(old_buf);
    }

    struct AgildoBlurSurface *bentry = NULL;
    wl_list_for_each(bentry, &server->blur_surfaces, link) {
        bentry->dirty = true;
    }

    mark_backdrop_dirty(server);
    broadcast_wallpaper_changed(server);
    schedule_output_frames(server);

    wlr_log(
        WLR_INFO,
        "[agildo:wallpaper] switched path='%s' persist=%d",
        server->wallpaper_path ? server->wallpaper_path : path,
        persist ? 1 : 0
    );
    return true;
}

/* deprecated: migrated to agildo_settings_v1; removed in Fase 2.4 */
static void agildo_shell_set_wallpaper(
    struct wl_client *client,
    struct wl_resource *resource,
    const char *path
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->destroying) {
        return;
    }
    apply_wallpaper_path(shell_client->server, path, true);
}

uint32_t clamp_cursor_size_u32(uint32_t size) {
    if (size < 16u) return 16u;
    if (size > 64u) return 64u;
    return size;
}

static void send_cursor_config_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    if (server == NULL || resource == NULL || wl_resource_get_version(resource) < 8) {
        return;
    }
    agildo_shell_v1_send_cursor_config_changed(
        resource,
        server->cursor_theme ? server->cursor_theme : "",
        clamp_cursor_size_u32(server->cursor_size)
    );
}

static void broadcast_cursor_config(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        send_cursor_config_to_resource(server, client->resource);
    }
    broadcast_settings_cursor_config(server);
}

void export_cursor_env(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    if (server->cursor_theme != NULL && server->cursor_theme[0] != '\0') {
        setenv("XCURSOR_THEME", server->cursor_theme, 1);
    } else {
        unsetenv("XCURSOR_THEME");
    }
    char sz_buf[16];
    snprintf(sz_buf, sizeof(sz_buf), "%u", clamp_cursor_size_u32(server->cursor_size));
    setenv("XCURSOR_SIZE", sz_buf, 1);
}

static void apply_cursor_config(
    struct AgildoServer *server,
    const char *theme,
    uint32_t size,
    bool persist
) {
    if (server == NULL || server->destroying) {
        return;
    }
    uint32_t clamped_size = clamp_cursor_size_u32(size);
    const char *clean_theme = (theme != NULL && theme[0] != '\0') ? theme : NULL;

    struct wlr_xcursor_manager *new_mgr = wlr_xcursor_manager_create(clean_theme, clamped_size);
    if (new_mgr == NULL && clean_theme != NULL) {
        new_mgr = wlr_xcursor_manager_create(NULL, clamped_size);
    }
    if (new_mgr == NULL) {
        return;
    }

    wlr_xcursor_manager_load(new_mgr, 1.0f);
    struct AgildoOutput *output = NULL;
    wl_list_for_each(output, &server->outputs, link) {
        if (output->wlr_output != NULL) {
            float sc = output->wlr_output->scale > 0.0f ? output->wlr_output->scale : 1.0f;
            wlr_xcursor_manager_load(new_mgr, sc);
        }
    }

    if (server->cursor_mgr != NULL) {
        wlr_xcursor_manager_destroy(server->cursor_mgr);
    }
    server->cursor_mgr = new_mgr;
    server->cursor_size = clamped_size;
    server->has_saved_cursor_size = true;

    free(server->cursor_theme);
    server->cursor_theme = clean_theme ? strdup(clean_theme) : NULL;

    export_cursor_env(server);
    if (server->cursor != NULL) {
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
    }
    update_xwayland_cursor(server);
    update_xwayland_xresources(server);
    if (server->xw_cursor_surface != NULL && server->seat != NULL &&
        is_xwayland_seat_client(server, server->seat->pointer_state.focused_client)) {
        apply_xwayland_cursor_surface(server);
    }
    if (persist) {
        write_compositor_config(server);
    }
    broadcast_cursor_config(server);
    wlr_log(
        WLR_INFO,
        "[agildo:cursor] theme='%s' size=%u",
        server->cursor_theme ? server->cursor_theme : "(default)",
        server->cursor_size
    );
}

static void send_pointer_config_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    if (server == NULL || resource == NULL || wl_resource_get_version(resource) < 8) {
        return;
    }
    agildo_shell_v1_send_pointer_config_changed(
        resource,
        server->pointer_speed_percent,
        server->pointer_accel_profile == 1u ? 1u : 0u,
        server->natural_scroll ? 1u : 0u,
        server->tap_to_click ? 1u : 0u
    );
}

static void broadcast_pointer_config(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        send_pointer_config_to_resource(server, client->resource);
    }
    broadcast_settings_pointer_config(server);
}

static void apply_pointer_config(
    struct AgildoServer *server,
    int32_t speed_percent,
    uint32_t accel_profile,
    bool natural_scroll,
    bool tap_to_click,
    bool persist
) {
    if (server == NULL || server->destroying) {
        return;
    }
    if (speed_percent < -100) speed_percent = -100;
    if (speed_percent > 100) speed_percent = 100;
    server->pointer_speed_percent = speed_percent;
    server->pointer_accel_profile = (accel_profile == 1u) ? 1u : 0u;
    server->natural_scroll = natural_scroll;
    server->tap_to_click = tap_to_click;

    struct AgildoPointer *ptr = NULL;
    wl_list_for_each(ptr, &server->pointers, link) {
        apply_pointer_config_to_device(server, ptr->device);
    }

    if (persist) {
        write_compositor_config(server);
    }
    broadcast_pointer_config(server);
    wlr_log(
        WLR_INFO,
        "[agildo:pointer] speed=%d%% accel=%s natural_scroll=%d tap=%d",
        (int)server->pointer_speed_percent,
        server->pointer_accel_profile == 1u ? "flat" : "adaptive",
        server->natural_scroll ? 1 : 0,
        server->tap_to_click ? 1 : 0
    );
}

static void send_keyboard_config_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    if (server == NULL || resource == NULL || wl_resource_get_version(resource) < 8) {
        return;
    }
    int32_t rrate = server->repeat_rate > 0 ? server->repeat_rate : 25;
    int32_t rdelay = server->repeat_delay > 0 ? server->repeat_delay : 600;
    agildo_shell_v1_send_keyboard_config_changed(
        resource,
        server->xkb_layout ? server->xkb_layout : "br",
        server->xkb_variant ? server->xkb_variant : "",
        (uint32_t)rrate,
        (uint32_t)rdelay
    );
}

static void broadcast_keyboard_config(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        send_keyboard_config_to_resource(server, client->resource);
    }
    broadcast_settings_keyboard_config(server);
}

static bool apply_keyboard_config(
    struct AgildoServer *server,
    const char *layout,
    const char *variant,
    uint32_t repeat_rate,
    uint32_t repeat_delay,
    bool persist
) {
    if (server == NULL || server->destroying) {
        return false;
    }
    const char *next_layout = (layout != NULL && layout[0] != '\0')
        ? layout
        : (server->xkb_layout ? server->xkb_layout : "br");
    const char *next_variant = (variant != NULL && variant[0] != '\0') ? variant : NULL;
    if (repeat_rate < 10u) repeat_rate = 10u;
    if (repeat_rate > 100u) repeat_rate = 100u;
    if (repeat_delay < 150u) repeat_delay = 150u;
    if (repeat_delay > 1500u) repeat_delay = 1500u;

    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (context == NULL) {
        return false;
    }
    struct xkb_rule_names rules = {
        .model = server->xkb_model,
        .layout = next_layout,
        .variant = next_variant,
        .options = server->xkb_options,
    };
    struct xkb_keymap *keymap =
        xkb_keymap_new_from_names(context, &rules, XKB_KEYMAP_COMPILE_NO_FLAGS);
    xkb_context_unref(context);
    if (keymap == NULL) {
        wlr_log(
            WLR_ERROR,
            "[agildo:keyboard] keymap XKB invalido (layout='%s' variant='%s')",
            next_layout,
            next_variant ? next_variant : ""
        );
        return false;
    }

    char *layout_copy = strdup(next_layout);
    char *variant_copy = next_variant ? strdup(next_variant) : NULL;
    if (layout_copy != NULL) {
        free(server->xkb_layout);
        server->xkb_layout = layout_copy;
    }
    free(server->xkb_variant);
    server->xkb_variant = variant_copy;
    server->repeat_rate = (int32_t)repeat_rate;
    server->repeat_delay = (int32_t)repeat_delay;
    server->has_saved_keyboard_config = true;

    struct AgildoKeyboard *kb = NULL;
    wl_list_for_each(kb, &server->keyboards, link) {
        if (kb->wlr_keyboard != NULL) {
            wlr_keyboard_set_keymap(kb->wlr_keyboard, keymap);
            wlr_keyboard_set_repeat_info(
                kb->wlr_keyboard, server->repeat_rate, server->repeat_delay
            );
        }
    }
    xkb_keymap_unref(keymap);

    if (persist) {
        write_compositor_config(server);
    }
    broadcast_keyboard_config(server);
    wlr_log(
        WLR_INFO,
        "[agildo:keyboard] layout='%s' variant='%s' rate=%d delay=%d",
        server->xkb_layout ? server->xkb_layout : "br",
        server->xkb_variant ? server->xkb_variant : "",
        (int)server->repeat_rate,
        (int)server->repeat_delay
    );
    return true;
}

/* deprecated: migrated to agildo_settings_v1; removed in Fase 2.4 */
static void agildo_shell_set_cursor_config(
    struct wl_client *client,
    struct wl_resource *resource,
    const char *theme,
    uint32_t size
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->destroying) {
        return;
    }
    apply_cursor_config(shell_client->server, theme, size, true);
}

/* deprecated: migrated to agildo_settings_v1; removed in Fase 2.4 */
static void agildo_shell_set_pointer_config(
    struct wl_client *client,
    struct wl_resource *resource,
    int32_t speed_percent,
    uint32_t accel_profile,
    uint32_t natural_scroll,
    uint32_t tap_to_click
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->destroying) {
        return;
    }
    apply_pointer_config(
        shell_client->server,
        speed_percent,
        accel_profile,
        natural_scroll != 0u,
        tap_to_click != 0u,
        true
    );
}

/* deprecated: migrated to agildo_settings_v1; removed in Fase 2.4 */
static void agildo_shell_set_keyboard_config(
    struct wl_client *client,
    struct wl_resource *resource,
    const char *layout,
    const char *variant,
    uint32_t repeat_rate,
    uint32_t repeat_delay
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->destroying) {
        return;
    }
    apply_keyboard_config(
        shell_client->server,
        layout,
        variant,
        repeat_rate,
        repeat_delay,
        true
    );
}

static void emit_all_foreign_mappings_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    if (server == NULL || resource == NULL || server->destroying ||
        wl_resource_get_version(resource) < 9) {
        return;
    }
    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        if (t->mapped && t->foreign_handle != NULL) {
            send_foreign_mapping_for_handle(
                resource, t->id, toplevel_client_pid(t), t->foreign_handle
            );
        }
    }
    struct AgildoXwaylandView *xv = NULL;
    wl_list_for_each(xv, &server->xwayland_views, link) {
        if (xv->mapped && !xv->override_redirect && xv->foreign_handle != NULL &&
            xv->xsurface != NULL) {
            uint32_t pid = xv->xsurface->pid > 0 ? (uint32_t)xv->xsurface->pid : 0;
            send_foreign_mapping_for_handle(resource, xv->id, pid, xv->foreign_handle);
        }
    }
}

static void agildo_shell_set_thumbnails_active(
    struct wl_client *client,
    struct wl_resource *resource,
    uint32_t active
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->destroying) {
        return;
    }
    bool next = (active != 0u);
    if (shell_client->thumbnails_active != next) {
        shell_client->thumbnails_active = next;
        wlr_log(
            WLR_DEBUG,
            "[agildo:shell] thumbnails_active=%d",
            next ? 1 : 0
        );
    }
}

static void agildo_shell_sync_foreign_mappings(
    struct wl_client *client,
    struct wl_resource *resource
) {
    (void)client;
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client == NULL || shell_client->server == NULL ||
        shell_client->server->destroying) {
        return;
    }
    emit_all_foreign_mappings_to_resource(shell_client->server, resource);
}

static const struct agildo_shell_v1_interface agildo_shell_impl = {
    .set_dock_geometry = agildo_shell_set_dock_geometry,
    .destroy = agildo_shell_handle_destroy,
    .request_logout = agildo_shell_request_logout,
    .set_blur_region = agildo_shell_set_blur_region,
    .set_output_scale = agildo_shell_set_output_scale,
    .set_minimize_effect = agildo_shell_set_minimize_effect,
    .set_wallpaper = agildo_shell_set_wallpaper,
    .set_blur_presentation = agildo_shell_set_blur_presentation,
    .set_cursor_config = agildo_shell_set_cursor_config,
    .set_pointer_config = agildo_shell_set_pointer_config,
    .set_keyboard_config = agildo_shell_set_keyboard_config,
    .set_thumbnails_active = agildo_shell_set_thumbnails_active,
    .sync_foreign_mappings = agildo_shell_sync_foreign_mappings,
};

static void agildo_shell_resource_destroy(struct wl_resource *resource) {
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client != NULL) {
        struct AgildoServer *server = shell_client->server;
        wl_list_remove(&shell_client->link);
        free(shell_client);
        if (server != NULL && !server->destroying &&
            wl_list_empty(&server->agildo_shell_resources)) {
            server->dock_geom = (struct AgildoDockGeometry){0};
            reset_dock_reveal(server, "shell_disconnect");
            reposition_visible_toplevels_for_work_area(server);
            update_xwayland_workarea(server);
            update_dock_occlusion(server);
            wlr_log(
                WLR_DEBUG,
                "[agildo:shell] last client disconnected; dock_geom cleared"
            );
        }
    }
}

void agildo_shell_bind(
    struct wl_client *client,
    void *data,
    uint32_t version,
    uint32_t id
) {
    struct AgildoServer *server = data;
    if (!client_is_allowed_agildo_shell(server, client, true)) {
        wl_client_post_no_memory(client);
        return;
    }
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
    shell_client->thumbnails_active = true;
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
            if (t->mapped && t->thumb_pixels != NULL) {
                send_toplevel_thumbnail_to_resource(t, resource);
            }
        }
        struct AgildoXwaylandView *xv = NULL;
        wl_list_for_each(xv, &server->xwayland_views, link) {
            if (xv->mapped && !xv->override_redirect && xv->thumb_pixels != NULL) {
                send_xwayland_thumbnail_to_resource(xv, resource);
            }
        }
    }
    send_compositor_settings_to_resource(server, resource);
    send_wallpaper_changed_to_resource(server, resource);
    send_cursor_config_to_resource(server, resource);
    send_pointer_config_to_resource(server, resource);
    send_keyboard_config_to_resource(server, resource);
    if (!server->has_sent_topbar_reveal) {
        server->has_sent_topbar_reveal = true;
        server->last_topbar_revealed = compute_topbar_revealed_over_maximized(server);
    }
    send_topbar_reveal_to_resource(server, resource);
    if (version >= 9) {
        emit_all_foreign_mappings_to_resource(server, resource);
    }
}

static bool resolve_client_exe_path(
    const struct wl_client *client,
    const char *log_tag,
    bool warn_on_deny,
    pid_t *out_pid,
    char *out_exe,
    size_t out_cap
) {
    if (client == NULL || out_exe == NULL || out_cap == 0) {
        return false;
    }
    pid_t pid = 0;
    uid_t uid = (uid_t)-1;
    gid_t gid = (gid_t)-1;
    wl_client_get_credentials((struct wl_client *)client, &pid, &uid, &gid);
    if (out_pid != NULL) {
        *out_pid = pid;
    }
    if (pid <= 0 || uid != getuid()) {
        if (warn_on_deny) {
            wlr_log(
                WLR_INFO,
                "%s denied pid=%d uid=%u (expected uid=%u)",
                log_tag,
                (int)pid,
                (unsigned)uid,
                (unsigned)getuid()
            );
        }
        return false;
    }

    char proc_link[64];
    snprintf(proc_link, sizeof(proc_link), "/proc/%d/exe", (int)pid);
    ssize_t exe_len = readlink(proc_link, out_exe, out_cap - 1u);
    if (exe_len <= 0) {
        if (warn_on_deny) {
            wlr_log(WLR_INFO, "%s denied pid=%d (readlink failed)", log_tag, (int)pid);
        }
        return false;
    }
    out_exe[exe_len] = '\0';

    const char *deleted_suffix = " (deleted)";
    size_t del_len = strlen(deleted_suffix);
    if ((size_t)exe_len > del_len &&
        strcmp(out_exe + (size_t)exe_len - del_len, deleted_suffix) == 0) {
        if (warn_on_deny) {
            wlr_log(WLR_INFO, "%s denied deleted binary '%s'", log_tag, out_exe);
        }
        return false;
    }
    return true;
}

static bool resolve_self_exe_dir(char *out_dir, size_t out_cap) {
    if (out_dir == NULL || out_cap == 0) {
        return false;
    }
    ssize_t self_len = readlink("/proc/self/exe", out_dir, out_cap - 1u);
    if (self_len <= 0) {
        return false;
    }
    out_dir[self_len] = '\0';
    char *slash = strrchr(out_dir, '/');
    if (slash == NULL) {
        return false;
    }
    *slash = '\0';
    return true;
}

static bool exe_matches_joined(const char *exe_path, const char *dir, const char *rel) {
    char cand[4096];
    int n = snprintf(cand, sizeof(cand), "%s/%s", dir, rel);
    return n > 0 && (size_t)n < sizeof(cand) && strcmp(exe_path, cand) == 0;
}

static bool client_is_allowed_agildo_shell(
    const struct AgildoServer *server,
    const struct wl_client *client,
    bool warn_on_deny
) {
    (void)server;
    pid_t pid = 0;
    char exe_path[4096];
    if (!resolve_client_exe_path(
            client, "[agildo:shell_acl]", warn_on_deny, &pid, exe_path, sizeof(exe_path))) {
        return false;
    }

    bool allowed = (strcmp(exe_path, "/usr/bin/agildoshell") == 0) ||
        (strcmp(exe_path, "/usr/local/bin/agildoshell") == 0) ||
        (strcmp(exe_path, "/usr/bin/agildodock") == 0) ||
        (strcmp(exe_path, "/usr/local/bin/agildodock") == 0);

    const char *home = getenv("HOME");
    if (!allowed && home != NULL && home[0] != '\0') {
        if (exe_matches_joined(exe_path, home, ".local/bin/agildoshell") ||
            exe_matches_joined(exe_path, home, ".local/bin/agildodock") ||
            exe_matches_joined(exe_path, home, "AgildoShell/build/agildodock") ||
            exe_matches_joined(exe_path, home, "AgildoShell/build/agildoshell")) {
            allowed = true;
        }
    }

    char self_dir[4096];
    if (!allowed && resolve_self_exe_dir(self_dir, sizeof(self_dir))) {
        if (exe_matches_joined(exe_path, self_dir, "agildoshell") ||
            exe_matches_joined(exe_path, self_dir, "agildodock")) {
            allowed = true;
        }
        const char *allow_test = getenv("AGILDO_ALLOW_SHELL_TEST");
        if (!allowed && allow_test != NULL && strcmp(allow_test, "1") == 0) {
            if (exe_matches_joined(exe_path, self_dir, "agildo-foreign-test") ||
                exe_matches_joined(exe_path, self_dir, "agildo-blur-topbar-test") ||
                exe_matches_joined(exe_path, self_dir, "agildo-xwayland-steam-test") ||
                exe_matches_joined(exe_path, self_dir, "agildo-xwayland-scale-test")) {
                allowed = true;
            }
        }
    }

    if (!allowed) {
        wlr_log(
            warn_on_deny ? WLR_INFO : WLR_DEBUG,
            "[agildo:shell_acl] denied pid=%d exe='%s'",
            (int)pid,
            exe_path
        );
    }
    return allowed;
}

static bool client_is_allowed_agildo_settings(
    const struct AgildoServer *server,
    const struct wl_client *client,
    bool warn_on_deny
) {
    (void)server;
    pid_t pid = 0;
    char exe_path[4096];
    if (!resolve_client_exe_path(
            client, "[agildo:settings_acl]", warn_on_deny, &pid, exe_path, sizeof(exe_path))) {
        return false;
    }

    bool allowed = (strcmp(exe_path, "/usr/bin/agildo-settings") == 0) ||
        (strcmp(exe_path, "/usr/local/bin/agildo-settings") == 0);

    const char *home = getenv("HOME");
    if (!allowed && home != NULL && home[0] != '\0') {
        if (exe_matches_joined(exe_path, home, ".local/bin/agildo-settings")) {
            allowed = true;
        }
    }

    char self_dir[4096];
    if (!allowed && resolve_self_exe_dir(self_dir, sizeof(self_dir))) {
        if (exe_matches_joined(exe_path, self_dir, "agildo-settings") ||
            exe_matches_joined(exe_path, self_dir, "settings/agildo-settings")) {
            allowed = true;
        }
        const char *allow_test = getenv("AGILDO_ALLOW_SETTINGS_TEST");
        if (!allowed && allow_test != NULL && strcmp(allow_test, "1") == 0) {
            if (exe_matches_joined(exe_path, self_dir, "agildo-settings-protocol-test")) {
                allowed = true;
            }
        }
    }

    if (!allowed) {
        wlr_log(
            warn_on_deny ? WLR_INFO : WLR_DEBUG,
            "[agildo:settings_acl] denied pid=%d exe='%s'",
            (int)pid,
            exe_path
        );
    }
    return allowed;
}

bool agildo_global_filter(
    const struct wl_client *client,
    const struct wl_global *global,
    void *data
) {
    struct AgildoServer *server = data;
    if (server == NULL || global == NULL) {
        return true;
    }
    if (global == server->agildo_shell_global) {
        return client_is_allowed_agildo_shell(server, client, false);
    }
    if (global == server->agildo_settings_global) {
        return client_is_allowed_agildo_settings(server, client, false);
    }
    return true;
}

static void send_settings_state_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    if (server == NULL || resource == NULL) {
        return;
    }
    uint32_t pct = clamp_scale_percent_u32(server->current_scale_percent);
    uint32_t eff = (server->minimize_effect == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH)
        ? AGILDO_SETTINGS_V1_MINIMIZE_EFFECT_SQUASH
        : AGILDO_SETTINGS_V1_MINIMIZE_EFFECT_MAGIC_LAMP;
    uint32_t csize = clamp_cursor_size_u32(server->cursor_size);
    int32_t pspeed = server->pointer_speed_percent;
    if (pspeed < -100) pspeed = -100;
    if (pspeed > 100) pspeed = 100;
    uint32_t paccel = (server->pointer_accel_profile == 1u)
        ? AGILDO_SETTINGS_V1_ACCEL_PROFILE_FLAT
        : AGILDO_SETTINGS_V1_ACCEL_PROFILE_ADAPTIVE;
    int32_t rrate = server->repeat_rate > 0 ? server->repeat_rate : 25;
    int32_t rdelay = server->repeat_delay > 0 ? server->repeat_delay : 600;
    uint32_t xw_def = clamp_xwayland_scale_percent_u32(server->xwayland_default_scale_percent);

    agildo_settings_v1_send_state(
        resource,
        pct,
        eff,
        server->wallpaper_path ? server->wallpaper_path : "",
        server->cursor_theme ? server->cursor_theme : "",
        csize,
        pspeed,
        paccel,
        server->natural_scroll ? 1u : 0u,
        server->tap_to_click ? 1u : 0u,
        server->xkb_layout ? server->xkb_layout : "br",
        server->xkb_variant ? server->xkb_variant : "",
        (uint32_t)rrate,
        (uint32_t)rdelay,
        xw_def
    );
}

static void send_settings_xwayland_rules_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    if (server == NULL || resource == NULL) {
        return;
    }
    agildo_settings_v1_send_xwayland_scale_rules_reset(resource);
    for (size_t i = 0; i < server->xwayland_scale_rules_count; ++i) {
        const struct AgildoXwaylandScaleRule *r = &server->xwayland_scale_rules[i];
        if (r->pattern == NULL || r->pattern[0] == '\0') {
            continue;
        }
        agildo_settings_v1_send_xwayland_scale_rule(
            resource,
            (uint32_t)r->match_type,
            r->pattern,
            clamp_xwayland_scale_percent_u32(r->scale_percent)
        );
    }
    agildo_settings_v1_send_xwayland_scale_rules_done(resource);
}

static void broadcast_settings_output_scale(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    uint32_t pct = clamp_scale_percent_u32(server->current_scale_percent);
    struct AgildoSettingsClient *c = NULL;
    wl_list_for_each(c, &server->agildo_settings_resources, link) {
        agildo_settings_v1_send_output_scale_changed(c->resource, pct);
    }
}

static void broadcast_settings_minimize_effect(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    uint32_t eff = (server->minimize_effect == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH)
        ? AGILDO_SETTINGS_V1_MINIMIZE_EFFECT_SQUASH
        : AGILDO_SETTINGS_V1_MINIMIZE_EFFECT_MAGIC_LAMP;
    struct AgildoSettingsClient *c = NULL;
    wl_list_for_each(c, &server->agildo_settings_resources, link) {
        agildo_settings_v1_send_minimize_effect_changed(c->resource, eff);
    }
}

static void broadcast_settings_wallpaper(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    const char *path = server->wallpaper_path ? server->wallpaper_path : "";
    struct AgildoSettingsClient *c = NULL;
    wl_list_for_each(c, &server->agildo_settings_resources, link) {
        agildo_settings_v1_send_wallpaper_changed(c->resource, path);
    }
}

static void broadcast_settings_cursor_config(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    const char *theme = server->cursor_theme ? server->cursor_theme : "";
    uint32_t size = clamp_cursor_size_u32(server->cursor_size);
    struct AgildoSettingsClient *c = NULL;
    wl_list_for_each(c, &server->agildo_settings_resources, link) {
        agildo_settings_v1_send_cursor_config_changed(c->resource, theme, size);
    }
}

static void broadcast_settings_pointer_config(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    uint32_t paccel = (server->pointer_accel_profile == 1u)
        ? AGILDO_SETTINGS_V1_ACCEL_PROFILE_FLAT
        : AGILDO_SETTINGS_V1_ACCEL_PROFILE_ADAPTIVE;
    struct AgildoSettingsClient *c = NULL;
    wl_list_for_each(c, &server->agildo_settings_resources, link) {
        agildo_settings_v1_send_pointer_config_changed(
            c->resource,
            server->pointer_speed_percent,
            paccel,
            server->natural_scroll ? 1u : 0u,
            server->tap_to_click ? 1u : 0u
        );
    }
}

static void broadcast_settings_keyboard_config(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    int32_t rrate = server->repeat_rate > 0 ? server->repeat_rate : 25;
    int32_t rdelay = server->repeat_delay > 0 ? server->repeat_delay : 600;
    const char *layout = server->xkb_layout ? server->xkb_layout : "br";
    const char *variant = server->xkb_variant ? server->xkb_variant : "";
    struct AgildoSettingsClient *c = NULL;
    wl_list_for_each(c, &server->agildo_settings_resources, link) {
        agildo_settings_v1_send_keyboard_config_changed(
            c->resource, layout, variant, (uint32_t)rrate, (uint32_t)rdelay
        );
    }
}

void broadcast_settings_xwayland_default_scale(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    uint32_t xw_def = clamp_xwayland_scale_percent_u32(server->xwayland_default_scale_percent);
    struct AgildoSettingsClient *c = NULL;
    wl_list_for_each(c, &server->agildo_settings_resources, link) {
        agildo_settings_v1_send_xwayland_default_scale_changed(c->resource, xw_def);
    }
}

void broadcast_settings_xwayland_rules(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoSettingsClient *c = NULL;
    wl_list_for_each(c, &server->agildo_settings_resources, link) {
        send_settings_xwayland_rules_to_resource(server, c->resource);
    }
}

static void agildo_settings_handle_destroy(
    struct wl_client *client,
    struct wl_resource *resource
) {
    (void)client;
    wl_resource_destroy(resource);
}

static void agildo_settings_set_output_scale(
    struct wl_client *client,
    struct wl_resource *resource,
    uint32_t scale_percent
) {
    (void)client;
    struct AgildoSettingsClient *sc = wl_resource_get_user_data(resource);
    if (sc == NULL || sc->server == NULL || sc->server->destroying) {
        return;
    }
    uint32_t clamped = clamp_scale_percent_u32(scale_percent);
    if (clamped != scale_percent) {
        wlr_log(
            WLR_INFO,
            "[agildo:settings] scale_percent=%u out of range [100..300], clamped to %u",
            scale_percent,
            clamped
        );
    }
    apply_output_scale_percent(sc->server, clamped, true);
}

static void agildo_settings_set_minimize_effect(
    struct wl_client *client,
    struct wl_resource *resource,
    uint32_t effect_mode
) {
    (void)client;
    struct AgildoSettingsClient *sc = wl_resource_get_user_data(resource);
    if (sc == NULL || sc->server == NULL || sc->server->destroying) {
        return;
    }
    if (effect_mode > AGILDO_SETTINGS_V1_MINIMIZE_EFFECT_SQUASH) {
        wlr_log(
            WLR_INFO,
            "[agildo:settings] minimize_effect=%u out of range, clamped to 0",
            effect_mode
        );
        effect_mode = AGILDO_SETTINGS_V1_MINIMIZE_EFFECT_MAGIC_LAMP;
    }
    apply_minimize_effect(sc->server, effect_mode, true);
}

static void agildo_settings_set_wallpaper(
    struct wl_client *client,
    struct wl_resource *resource,
    const char *path
) {
    (void)client;
    struct AgildoSettingsClient *sc = wl_resource_get_user_data(resource);
    if (sc == NULL || sc->server == NULL || sc->server->destroying) {
        return;
    }
    if (!apply_wallpaper_path(sc->server, path, true)) {
        wlr_log(
            WLR_INFO,
            "[agildo:settings] wallpaper rejeitado ('%s'); reenviando atual",
            path ? path : ""
        );
        agildo_settings_v1_send_wallpaper_changed(
            resource, sc->server->wallpaper_path ? sc->server->wallpaper_path : ""
        );
    }
}

static void agildo_settings_set_cursor_config(
    struct wl_client *client,
    struct wl_resource *resource,
    const char *theme,
    uint32_t size
) {
    (void)client;
    struct AgildoSettingsClient *sc = wl_resource_get_user_data(resource);
    if (sc == NULL || sc->server == NULL || sc->server->destroying) {
        return;
    }
    uint32_t clamped = clamp_cursor_size_u32(size);
    if (clamped != size) {
        wlr_log(
            WLR_INFO,
            "[agildo:settings] cursor_size=%u out of range [16..64], clamped to %u",
            size,
            clamped
        );
    }
    apply_cursor_config(sc->server, theme, clamped, true);
}

static void agildo_settings_set_pointer_config(
    struct wl_client *client,
    struct wl_resource *resource,
    int32_t speed_percent,
    uint32_t accel_profile,
    uint32_t natural_scroll,
    uint32_t tap_to_click
) {
    (void)client;
    struct AgildoSettingsClient *sc = wl_resource_get_user_data(resource);
    if (sc == NULL || sc->server == NULL || sc->server->destroying) {
        return;
    }
    int32_t clamped_speed = speed_percent;
    if (clamped_speed < -100) clamped_speed = -100;
    if (clamped_speed > 100) clamped_speed = 100;
    if (clamped_speed != speed_percent) {
        wlr_log(
            WLR_INFO,
            "[agildo:settings] pointer_speed_percent=%d clamped to %d",
            (int)speed_percent,
            (int)clamped_speed
        );
    }
    uint32_t clamped_accel = (accel_profile == AGILDO_SETTINGS_V1_ACCEL_PROFILE_FLAT)
        ? AGILDO_SETTINGS_V1_ACCEL_PROFILE_FLAT
        : AGILDO_SETTINGS_V1_ACCEL_PROFILE_ADAPTIVE;
    if (accel_profile > AGILDO_SETTINGS_V1_ACCEL_PROFILE_FLAT) {
        wlr_log(
            WLR_INFO,
            "[agildo:settings] accel_profile=%u clamped to adaptive",
            accel_profile
        );
    }
    apply_pointer_config(
        sc->server,
        clamped_speed,
        clamped_accel,
        natural_scroll != 0u,
        tap_to_click != 0u,
        true
    );
}

static void agildo_settings_set_keyboard_config(
    struct wl_client *client,
    struct wl_resource *resource,
    const char *layout,
    const char *variant,
    uint32_t repeat_rate,
    uint32_t repeat_delay
) {
    (void)client;
    struct AgildoSettingsClient *sc = wl_resource_get_user_data(resource);
    if (sc == NULL || sc->server == NULL || sc->server->destroying) {
        return;
    }
    uint32_t rr = repeat_rate;
    uint32_t rd = repeat_delay;
    if (rr < 10u) rr = 10u;
    if (rr > 100u) rr = 100u;
    if (rd < 150u) rd = 150u;
    if (rd > 1500u) rd = 1500u;
    if (rr != repeat_rate || rd != repeat_delay) {
        wlr_log(
            WLR_INFO,
            "[agildo:settings] keyboard repeat=(%u,%u) clamped to (%u,%u)",
            repeat_rate,
            repeat_delay,
            rr,
            rd
        );
    }
    if (!apply_keyboard_config(sc->server, layout, variant, rr, rd, true)) {
        agildo_settings_v1_send_keyboard_config_changed(
            resource,
            sc->server->xkb_layout ? sc->server->xkb_layout : "br",
            sc->server->xkb_variant ? sc->server->xkb_variant : "",
            (uint32_t)(sc->server->repeat_rate > 0 ? sc->server->repeat_rate : 25),
            (uint32_t)(sc->server->repeat_delay > 0 ? sc->server->repeat_delay : 600)
        );
    }
}

static void agildo_settings_set_xwayland_default_scale(
    struct wl_client *client,
    struct wl_resource *resource,
    uint32_t scale_percent
) {
    (void)client;
    struct AgildoSettingsClient *sc = wl_resource_get_user_data(resource);
    if (sc == NULL || sc->server == NULL || sc->server->destroying) {
        return;
    }
    uint32_t clamped = clamp_xwayland_scale_percent_u32(scale_percent);
    if (clamped != scale_percent) {
        wlr_log(
            WLR_INFO,
            "[agildo:settings] xwayland_default_scale=%u clamped to %u",
            scale_percent,
            clamped
        );
    }
    apply_xwayland_default_scale(sc->server, clamped, true);
}

static void agildo_settings_set_xwayland_scale_rule(
    struct wl_client *client,
    struct wl_resource *resource,
    uint32_t match_type,
    const char *pattern,
    uint32_t scale_percent
) {
    (void)client;
    struct AgildoSettingsClient *sc = wl_resource_get_user_data(resource);
    if (sc == NULL || sc->server == NULL || sc->server->destroying) {
        return;
    }
    if (match_type > AGILDO_SETTINGS_V1_XWAYLAND_MATCH_TYPE_TITLE) {
        wl_resource_post_error(
            resource,
            AGILDO_SETTINGS_V1_ERROR_INVALID_VALUE,
            "Invalid XWayland match_type: %u",
            match_type
        );
        return;
    }
    if (pattern == NULL || pattern[0] == '\0' || strlen(pattern) >= 256) {
        wl_resource_post_error(
            resource,
            AGILDO_SETTINGS_V1_ERROR_INVALID_PATTERN,
            "XWayland rule pattern must be non-empty and < 256 bytes"
        );
        return;
    }
    uint32_t clamped = clamp_xwayland_scale_percent_u32(scale_percent);
    if (clamped != scale_percent) {
        wlr_log(
            WLR_INFO,
            "[agildo:settings] rule scale_percent=%u clamped to %u",
            scale_percent,
            clamped
        );
    }
    upsert_xwayland_scale_rule(
        sc->server, pattern, (enum AgildoXwaylandMatchType)match_type, clamped, true
    );
}

static void agildo_settings_remove_xwayland_scale_rule(
    struct wl_client *client,
    struct wl_resource *resource,
    uint32_t match_type,
    const char *pattern
) {
    (void)client;
    struct AgildoSettingsClient *sc = wl_resource_get_user_data(resource);
    if (sc == NULL || sc->server == NULL || sc->server->destroying) {
        return;
    }
    if (match_type > AGILDO_SETTINGS_V1_XWAYLAND_MATCH_TYPE_TITLE) {
        wl_resource_post_error(
            resource,
            AGILDO_SETTINGS_V1_ERROR_INVALID_VALUE,
            "Invalid XWayland match_type: %u",
            match_type
        );
        return;
    }
    if (pattern == NULL || pattern[0] == '\0' || strlen(pattern) >= 256) {
        wl_resource_post_error(
            resource,
            AGILDO_SETTINGS_V1_ERROR_INVALID_PATTERN,
            "XWayland rule pattern must be non-empty and < 256 bytes"
        );
        return;
    }
    remove_xwayland_scale_rule(
        sc->server, pattern, (enum AgildoXwaylandMatchType)match_type, true
    );
}

static void agildo_settings_clear_xwayland_scale_rules(
    struct wl_client *client,
    struct wl_resource *resource
) {
    (void)client;
    struct AgildoSettingsClient *sc = wl_resource_get_user_data(resource);
    if (sc == NULL || sc->server == NULL || sc->server->destroying) {
        return;
    }
    clear_xwayland_scale_rules(sc->server, true);
}

static const struct agildo_settings_v1_interface agildo_settings_impl = {
    .destroy = agildo_settings_handle_destroy,
    .set_output_scale = agildo_settings_set_output_scale,
    .set_minimize_effect = agildo_settings_set_minimize_effect,
    .set_wallpaper = agildo_settings_set_wallpaper,
    .set_cursor_config = agildo_settings_set_cursor_config,
    .set_pointer_config = agildo_settings_set_pointer_config,
    .set_keyboard_config = agildo_settings_set_keyboard_config,
    .set_xwayland_default_scale = agildo_settings_set_xwayland_default_scale,
    .set_xwayland_scale_rule = agildo_settings_set_xwayland_scale_rule,
    .remove_xwayland_scale_rule = agildo_settings_remove_xwayland_scale_rule,
    .clear_xwayland_scale_rules = agildo_settings_clear_xwayland_scale_rules,
};

static void agildo_settings_resource_destroy(struct wl_resource *resource) {
    struct AgildoSettingsClient *sc = wl_resource_get_user_data(resource);
    if (sc != NULL) {
        wl_list_remove(&sc->link);
        free(sc);
    }
}

void agildo_settings_bind(
    struct wl_client *client,
    void *data,
    uint32_t version,
    uint32_t id
) {
    struct AgildoServer *server = data;
    if (!client_is_allowed_agildo_settings(server, client, true)) {
        wl_client_post_no_memory(client);
        return;
    }
    struct wl_resource *resource =
        wl_resource_create(client, &agildo_settings_v1_interface, version, id);
    if (resource == NULL) {
        wl_client_post_no_memory(client);
        return;
    }
    struct AgildoSettingsClient *sc = calloc(1, sizeof(*sc));
    if (sc == NULL) {
        wl_resource_destroy(resource);
        wl_client_post_no_memory(client);
        return;
    }
    sc->server = server;
    sc->resource = resource;
    wl_list_insert(&server->agildo_settings_resources, &sc->link);
    wl_resource_set_implementation(
        resource, &agildo_settings_impl, sc, agildo_settings_resource_destroy
    );

    pid_t pid = 0;
    wl_client_get_credentials(client, &pid, NULL, NULL);
    wlr_log(
        WLR_DEBUG,
        "[agildo:settings] bind agildo_settings_v1 pid=%d version=%u",
        (int)pid,
        version
    );

    send_settings_state_to_resource(server, resource);
    send_settings_xwayland_rules_to_resource(server, resource);
    agildo_settings_v1_send_done(resource);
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

void server_client_created(struct wl_listener *listener, void *data) {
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
