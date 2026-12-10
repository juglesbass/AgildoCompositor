#include "wlr_internal.h"

static int handle_signal(int signal_number, void *data) {
    struct AgildoServer *server = data;
    wlr_log(WLR_INFO, "[agildo:signal] Sinal %d recebido: encerrando compositor.", signal_number);
    wl_display_terminate(server->wl_display);
    return 0;
}

static char *dup_or_null(const char *s) {
    if (s == NULL || s[0] == '\0') {
        return NULL;
    }
    return strdup(s);
}

AgildoBackend *agildo_backend_create(const AgildoConfig *config) {
    signal(SIGPIPE, SIG_IGN);
    bool debug = (config != NULL) && config->debug_logging;
    wlr_log_init(debug ? WLR_DEBUG : WLR_INFO, NULL);

    struct AgildoBackend *backend_wrap = calloc(1, sizeof(*backend_wrap));
    if (backend_wrap == NULL) {
        return NULL;
    }

    struct AgildoServer *server = &backend_wrap->server;
    server->control_fifo_fd = -1;
    wl_list_init(&server->toplevels);
    wl_list_init(&server->xwayland_views);
    wl_list_init(&server->xdg_popups);
    wl_list_init(&server->open_anims);
    wl_list_init(&server->morph_anims);
    wl_list_init(&server->close_anims);
    wl_list_init(&server->switch_anims);
    wl_list_init(&server->blur_surfaces);
    wl_list_init(&server->keyboards);
    wl_list_init(&server->pointers);
    wl_list_init(&server->outputs);
    wl_list_init(&server->agildo_shell_resources);
    wl_list_init(&server->agildo_settings_resources);
    wl_list_init(&server->xdg_output_clients);
    server->backdrop_dirty_seq = 1;
    server->cursor_size = 24u;
    server->tap_to_click = true;
    server->repeat_rate = 25;
    server->repeat_delay = 600;

    server->positions_path = resolve_positions_file_path();
    load_window_positions(server);
    server->compositor_config_path = resolve_compositor_config_path();
    load_compositor_config(server);

    if (!server->has_saved_cursor_size) {
        const char *csz_env = getenv("XCURSOR_SIZE");
        if (csz_env != NULL && csz_env[0] != '\0') {
            long env_sz = strtol(csz_env, NULL, 10);
            if (env_sz >= 16 && env_sz <= 64) {
                server->cursor_size = (uint32_t)env_sz;
            }
        }
    }
    if (server->cursor_theme == NULL) {
        const char *cth_env = getenv("XCURSOR_THEME");
        if (cth_env != NULL && cth_env[0] != '\0') {
            server->cursor_theme = strdup(cth_env);
        }
    }
    export_cursor_env(server);

    if (server->saved_wallpaper_path != NULL && server->saved_wallpaper_path[0] != '\0') {
        server->wallpaper_buffer = load_wallpaper_buffer(server->saved_wallpaper_path);
        if (server->wallpaper_buffer != NULL) {
            server->wallpaper_path = strdup(server->saved_wallpaper_path);
        }
    }
    if (config != NULL) {
        if (!server->has_saved_keyboard_config || server->xkb_layout == NULL) {
            free(server->xkb_layout);
            server->xkb_layout = dup_or_null(config->xkb_layout);
        }
        server->xkb_model = dup_or_null(config->xkb_model);
        if (!server->has_saved_keyboard_config) {
            free(server->xkb_variant);
            server->xkb_variant = dup_or_null(config->xkb_variant);
        }
        server->xkb_options = dup_or_null(config->xkb_options);
        if (!server->has_saved_keyboard_config && config->repeat_rate > 0) {
            server->repeat_rate = config->repeat_rate;
        }
        if (!server->has_saved_keyboard_config && config->repeat_delay > 0) {
            server->repeat_delay = config->repeat_delay;
        }
        server->output_scale = config->output_scale;
        if (server->wallpaper_buffer == NULL &&
            config->wallpaper_path != NULL && config->wallpaper_path[0] != '\0') {
            server->wallpaper_buffer = load_wallpaper_buffer(config->wallpaper_path);
            if (server->wallpaper_buffer != NULL) {
                server->wallpaper_path = strdup(config->wallpaper_path);
            }
        }
    }
    float init_scale = server->has_saved_scale_percent
        ? ((float)server->saved_scale_percent / 100.0f)
        : server->output_scale;
    if (init_scale <= 0.0f) {
        const char *scale_env = getenv("AGILDO_SCALE");
        if (scale_env != NULL && scale_env[0] != '\0') {
            init_scale = strtof(scale_env, NULL);
        }
    }
    if (init_scale < 0.5f || init_scale > 4.0f) {
        init_scale = 1.0f;
    }
    server->current_scale_percent = clamp_scale_percent_u32(
        (uint32_t)lroundf(init_scale * 100.0f)
    );
    if (server->xkb_layout == NULL) {
        server->xkb_layout = strdup("br");
    }

    server->wl_display = wl_display_create();
    if (server->wl_display == NULL) {
        goto err_fail;
    }

    struct wl_event_loop *loop = wl_display_get_event_loop(server->wl_display);
    server->sigint_source = wl_event_loop_add_signal(loop, SIGINT, handle_signal, server);
    server->sigterm_source = wl_event_loop_add_signal(loop, SIGTERM, handle_signal, server);
    server->topbar_reveal.dwell_timer =
        wl_event_loop_add_timer(loop, handle_topbar_dwell_timer, server);
    server->dock_reveal.dwell_timer =
        wl_event_loop_add_timer(loop, handle_dock_dwell_timer, server);
    server->dock_reveal.leave_timer =
        wl_event_loop_add_timer(loop, handle_dock_leave_timer, server);

    if (config != NULL && config->control_fifo != NULL && config->control_fifo[0] != '\0') {
        server->control_fifo_fd = open(config->control_fifo, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (server->control_fifo_fd < 0) {
            wlr_log_errno(WLR_ERROR, "Falha ao abrir control-fifo %s", config->control_fifo);
            goto err_fail;
        }
        server->control_fifo_source = wl_event_loop_add_fd(
            loop, server->control_fifo_fd, WL_EVENT_READABLE, handle_control_fifo, server
        );
    }

    server->backend = wlr_backend_autocreate(loop, &server->session);
    if (server->backend == NULL) {
        wlr_log(WLR_ERROR, "Falha ao criar wlr_backend");
        goto err_fail;
    }

    server->renderer = wlr_renderer_autocreate(server->backend);
    if (server->renderer == NULL) {
        wlr_log(WLR_ERROR, "Falha ao criar wlr_renderer");
        goto err_fail;
    }
    agildo_blur_init(&server->blur, server->renderer);

    if (!wlr_renderer_init_wl_shm(server->renderer, server->wl_display)) {
        wlr_log(WLR_ERROR, "Falha em wlr_renderer_init_wl_shm");
        goto err_fail;
    }

    if (wlr_renderer_get_texture_formats(server->renderer, WLR_BUFFER_CAP_DMABUF) != NULL) {
        server->linux_dmabuf = wlr_linux_dmabuf_v1_create_with_renderer(
            server->wl_display, 4, server->renderer
        );
    }

    int drm_fd = wlr_backend_get_drm_fd(server->backend);
    if (drm_fd >= 0 && server->renderer->features.timeline &&
        server->backend->features.timeline) {
        wlr_linux_drm_syncobj_manager_v1_create(server->wl_display, 1, drm_fd);
    }

    server->allocator = wlr_allocator_autocreate(server->backend, server->renderer);
    if (server->allocator == NULL) {
        wlr_log(WLR_ERROR, "Falha ao criar wlr_allocator");
        goto err_fail;
    }

    server->compositor = wlr_compositor_create(server->wl_display, 6, server->renderer);
    if (server->compositor == NULL) {
        goto err_fail;
    }
    wlr_subcompositor_create(server->wl_display);
    wlr_data_device_manager_create(server->wl_display);
    wlr_primary_selection_v1_device_manager_create(server->wl_display);
    wlr_data_control_manager_v1_create(server->wl_display);
    wlr_ext_data_control_manager_v1_create(server->wl_display, 1);
    wlr_viewporter_create(server->wl_display);
    wlr_fractional_scale_manager_v1_create(server->wl_display, 1);
    wlr_single_pixel_buffer_manager_v1_create(server->wl_display);
    wlr_presentation_create(server->wl_display, server->backend, 2);

    server->output_layout = wlr_output_layout_create(server->wl_display);
    if (server->output_layout == NULL) {
        goto err_fail;
    }

    server->xdg_output_global = wl_global_create(
        server->wl_display,
        &zxdg_output_manager_v1_interface,
        3,
        server,
        bind_xdg_output_manager
    );
    server->output_manager = wlr_output_manager_v1_create(server->wl_display);
    if (server->xdg_output_global == NULL || server->output_manager == NULL) {
        goto err_fail;
    }

    server->scene = wlr_scene_create();
    if (server->scene == NULL) {
        goto err_fail;
    }

    server->bg_tree = wlr_scene_tree_create(&server->scene->tree);
    server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND] =
        wlr_scene_tree_create(&server->scene->tree);
    server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM] =
        wlr_scene_tree_create(&server->scene->tree);
    server->windows_tree = wlr_scene_tree_create(&server->scene->tree);
    /* Dedicated animation layer: above toplevels, below layer_top/overlay so
     * minimize/restore/close animations are never covered by a window that
     * gains focus mid-animation. */
    server->anim_layer = wlr_scene_tree_create(&server->scene->tree);
    server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_TOP] =
        wlr_scene_tree_create(&server->scene->tree);
    server->fullscreen_tree = wlr_scene_tree_create(&server->scene->tree);
    server->xwayland_or_tree = wlr_scene_tree_create(&server->scene->tree);
    server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY] =
        wlr_scene_tree_create(&server->scene->tree);
    server->popup_tree = wlr_scene_tree_create(&server->scene->tree);

    if (server->bg_tree == NULL ||
        server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND] == NULL ||
        server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM] == NULL ||
        server->windows_tree == NULL ||
        server->anim_layer == NULL ||
        server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_TOP] == NULL ||
        server->fullscreen_tree == NULL ||
        server->xwayland_or_tree == NULL ||
        server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY] == NULL ||
        server->popup_tree == NULL) {
        goto err_fail;
    }

    server->scene_layout =
        wlr_scene_attach_output_layout(server->scene, server->output_layout);
    if (server->linux_dmabuf != NULL) {
        wlr_scene_set_linux_dmabuf_v1(server->scene, server->linux_dmabuf);
    }

    server->xdg_shell = wlr_xdg_shell_create(server->wl_display, 6);
    if (server->xdg_shell == NULL) {
        goto err_fail;
    }

    server->layer_shell = wlr_layer_shell_v1_create(server->wl_display, 5);
    if (server->layer_shell == NULL) {
        goto err_fail;
    }

    server->foreign_toplevel_manager =
        wlr_foreign_toplevel_manager_v1_create(server->wl_display);
    if (server->foreign_toplevel_manager == NULL) {
        goto err_fail;
    }

    server->xdg_activation = wlr_xdg_activation_v1_create(server->wl_display);
    server->xdg_decoration_mgr = wlr_xdg_decoration_manager_v1_create(server->wl_display);
    server->cursor_shape_mgr = wlr_cursor_shape_manager_v1_create(server->wl_display, 1);
    if (server->xdg_activation == NULL ||
        server->xdg_decoration_mgr == NULL ||
        server->cursor_shape_mgr == NULL) {
        goto err_fail;
    }

    /* Fase 5A: captura de tela (xdg-desktop-portal-wlr / OBS / grim) + input/scanout de jogos */
    wlr_screencopy_manager_v1_create(server->wl_display);
    wlr_export_dmabuf_manager_v1_create(server->wl_display);
    wlr_ext_image_copy_capture_manager_v1_create(server->wl_display, 1);
    wlr_ext_output_image_capture_source_manager_v1_create(server->wl_display, 1);

    server->relative_pointer_mgr = wlr_relative_pointer_manager_v1_create(server->wl_display);
    server->pointer_constraints = wlr_pointer_constraints_v1_create(server->wl_display);
    server->idle_inhibit_mgr = wlr_idle_inhibit_v1_create(server->wl_display);
    server->tearing_control_mgr = wlr_tearing_control_manager_v1_create(server->wl_display, 1);
    server->kb_shortcuts_inhibit_mgr =
        wlr_keyboard_shortcuts_inhibit_v1_create(server->wl_display);

    server->agildo_shell_global = wl_global_create(
        server->wl_display, &agildo_shell_v1_interface, 9, server, agildo_shell_bind
    );
    if (server->agildo_shell_global == NULL) {
        goto err_fail;
    }

    server->agildo_settings_global = wl_global_create(
        server->wl_display, &agildo_settings_v1_interface, 1, server, agildo_settings_bind
    );
    if (server->agildo_settings_global == NULL) {
        goto err_fail;
    }
    wl_display_set_global_filter(server->wl_display, agildo_global_filter, server);

    server->cursor = wlr_cursor_create();
    if (server->cursor == NULL) {
        goto err_fail;
    }
    wlr_cursor_attach_output_layout(server->cursor, server->output_layout);

    server->cursor_mgr = wlr_xcursor_manager_create(
        (server->cursor_theme && server->cursor_theme[0] != '\0') ? server->cursor_theme : NULL,
        clamp_cursor_size_u32(server->cursor_size)
    );
    if (server->cursor_mgr == NULL && server->cursor_theme != NULL) {
        server->cursor_mgr = wlr_xcursor_manager_create(
            NULL, clamp_cursor_size_u32(server->cursor_size)
        );
    }
    if (server->cursor_mgr == NULL) {
        goto err_fail;
    }
    wlr_xcursor_manager_load(server->cursor_mgr, 1);

    server->seat = wlr_seat_create(server->wl_display, "seat0");
    if (server->seat == NULL) {
        goto err_fail;
    }
    wlr_seat_set_capabilities(server->seat, WL_SEAT_CAPABILITY_POINTER);

    server->new_output.notify = server_new_output;
    wl_signal_add(&server->backend->events.new_output, &server->new_output);

    server->output_layout_change.notify = handle_output_layout_change;
    wl_signal_add(&server->output_layout->events.change, &server->output_layout_change);

    server->output_manager_apply.notify = handle_output_manager_apply;
    wl_signal_add(&server->output_manager->events.apply, &server->output_manager_apply);

    server->output_manager_test.notify = handle_output_manager_test;
    wl_signal_add(&server->output_manager->events.test, &server->output_manager_test);

    server->new_xdg_toplevel.notify = server_new_xdg_toplevel;
    wl_signal_add(&server->xdg_shell->events.new_toplevel, &server->new_xdg_toplevel);

    server->new_xdg_popup.notify = server_new_xdg_popup;
    wl_signal_add(&server->xdg_shell->events.new_popup, &server->new_xdg_popup);

    server->new_layer_surface.notify = server_new_layer_surface;
    wl_signal_add(&server->layer_shell->events.new_surface, &server->new_layer_surface);

    server->cursor_motion.notify = server_cursor_motion;
    wl_signal_add(&server->cursor->events.motion, &server->cursor_motion);

    server->cursor_motion_absolute.notify = server_cursor_motion_absolute;
    wl_signal_add(
        &server->cursor->events.motion_absolute, &server->cursor_motion_absolute
    );

    server->cursor_button.notify = server_cursor_button;
    wl_signal_add(&server->cursor->events.button, &server->cursor_button);

    server->cursor_axis.notify = server_cursor_axis;
    wl_signal_add(&server->cursor->events.axis, &server->cursor_axis);

    server->cursor_frame.notify = server_cursor_frame;
    wl_signal_add(&server->cursor->events.frame, &server->cursor_frame);

    server->new_input.notify = server_new_input;
    wl_signal_add(&server->backend->events.new_input, &server->new_input);

    server->request_cursor.notify = seat_request_cursor;
    wl_signal_add(&server->seat->events.request_set_cursor, &server->request_cursor);

    server->request_set_selection.notify = seat_request_set_selection;
    wl_signal_add(
        &server->seat->events.request_set_selection, &server->request_set_selection
    );

    server->request_set_primary_selection.notify = seat_request_set_primary_selection;
    wl_signal_add(
        &server->seat->events.request_set_primary_selection,
        &server->request_set_primary_selection
    );

    server->client_created.notify = server_client_created;
    wl_display_add_client_created_listener(server->wl_display, &server->client_created);

    server->request_activate.notify = handle_xdg_activation_request;
    wl_signal_add(&server->xdg_activation->events.request_activate, &server->request_activate);

    server->new_toplevel_decoration.notify = handle_new_toplevel_decoration;
    wl_signal_add(
        &server->xdg_decoration_mgr->events.new_toplevel_decoration,
        &server->new_toplevel_decoration
    );

    server->request_set_shape.notify = handle_cursor_shape_request;
    wl_signal_add(&server->cursor_shape_mgr->events.request_set_shape, &server->request_set_shape);

    if (server->pointer_constraints != NULL) {
        server->new_pointer_constraint.notify = handle_new_pointer_constraint;
        wl_signal_add(
            &server->pointer_constraints->events.new_constraint,
            &server->new_pointer_constraint
        );
    }

    if (server->kb_shortcuts_inhibit_mgr != NULL) {
        server->new_kb_shortcuts_inhibitor.notify = handle_new_kb_shortcuts_inhibitor;
        wl_signal_add(
            &server->kb_shortcuts_inhibit_mgr->events.new_inhibitor,
            &server->new_kb_shortcuts_inhibitor
        );
    }

    server->xwayland = wlr_xwayland_create(server->wl_display, server->compositor, true);
    if (server->xwayland != NULL) {
        wlr_xwayland_set_seat(server->xwayland, server->seat);
        if (server->xwayland->display_name != NULL &&
            server->xwayland->display_name[0] != '\0') {
            setenv("DISPLAY", server->xwayland->display_name, 1);
        }
        server->xwayland_ready.notify = handle_xwayland_ready;
        wl_signal_add(&server->xwayland->events.ready, &server->xwayland_ready);
        server->new_xwayland_surface.notify = server_new_xwayland_surface;
        wl_signal_add(&server->xwayland->events.new_surface, &server->new_xwayland_surface);
        wlr_log(
            WLR_INFO,
            "[agildo:xwayland] initialized DISPLAY=%s",
            server->xwayland->display_name ? server->xwayland->display_name : "(null)"
        );
    } else {
        wlr_log(WLR_INFO, "[agildo:xwayland] unavailable (sem Xwayland)");
    }

    server->listeners_attached = true;
    return backend_wrap;

err_fail:
    agildo_backend_destroy(backend_wrap);
    return NULL;
}

bool agildo_backend_start(AgildoBackend *backend, const char **out_socket_name) {
    if (backend == NULL) {
        return false;
    }

    struct AgildoServer *server = &backend->server;
    const char *socket = wl_display_add_socket_auto(server->wl_display);
    if (socket == NULL) {
        wlr_log(WLR_ERROR, "Falha em wl_display_add_socket_auto");
        return false;
    }

    if (!wlr_backend_start(server->backend)) {
        wlr_log(WLR_ERROR, "Falha ao iniciar wlr_backend");
        return false;
    }

    if (out_socket_name != NULL) {
        *out_socket_name = socket;
    }

    return true;
}

void agildo_backend_run(AgildoBackend *backend) {
    if (backend == NULL) {
        return;
    }
    wl_display_run(backend->server.wl_display);
}

void agildo_backend_request_quit(AgildoBackend *backend) {
    if (backend == NULL || backend->server.wl_display == NULL) {
        return;
    }
    wl_display_terminate(backend->server.wl_display);
}

void agildo_backend_destroy(AgildoBackend *backend) {
    if (backend == NULL) {
        return;
    }

    struct AgildoServer *server = &backend->server;
    save_all_toplevel_geometries(server);
    reset_topbar_reveal(server, "shutdown");
    reset_dock_reveal(server, "shutdown");
    server->destroying = true;
    detach_xwayland_cursor_surface(server);
    if (server->active_constraint != NULL) {
        wl_list_remove(&server->active_constraint_destroy.link);
        server->active_constraint = NULL;
    }
    if (server->active_kb_inhibitor != NULL) {
        wl_list_remove(&server->active_kb_inhibitor_destroy.link);
        server->active_kb_inhibitor = NULL;
    }
    destroy_all_open_anims(server);
    destroy_all_morph_anims(server);
    destroy_all_close_anims(server);
    destroy_all_switch_anims(server);
    struct AgildoXwaylandView *xv_anim_it = NULL;
    wl_list_for_each(xv_anim_it, &server->xwayland_views, link) {
        cancel_xwayland_animation(xv_anim_it);
    }
    destroy_all_blur_surfaces(server);

    struct AgildoOutput *out_it = NULL;
    wl_list_for_each(out_it, &server->outputs, link) {
        destroy_output_blur_resources(out_it);
    }

    if (server->topbar_reveal.dwell_timer != NULL) {
        wl_event_source_remove(server->topbar_reveal.dwell_timer);
        server->topbar_reveal.dwell_timer = NULL;
    }
    if (server->dock_reveal.dwell_timer != NULL) {
        wl_event_source_remove(server->dock_reveal.dwell_timer);
        server->dock_reveal.dwell_timer = NULL;
    }
    if (server->dock_reveal.leave_timer != NULL) {
        wl_event_source_remove(server->dock_reveal.leave_timer);
        server->dock_reveal.leave_timer = NULL;
    }

    if (server->control_fifo_source != NULL) {
        wl_event_source_remove(server->control_fifo_source);
        server->control_fifo_source = NULL;
    }
    if (server->control_fifo_fd >= 0) {
        close(server->control_fifo_fd);
        server->control_fifo_fd = -1;
    }
    if (server->sigint_source != NULL) {
        wl_event_source_remove(server->sigint_source);
        server->sigint_source = NULL;
    }
    if (server->sigterm_source != NULL) {
        wl_event_source_remove(server->sigterm_source);
        server->sigterm_source = NULL;
    }

    if (server->xwayland != NULL) {
        wl_list_remove(&server->xwayland_ready.link);
        wl_list_remove(&server->new_xwayland_surface.link);
        wlr_xwayland_destroy(server->xwayland);
        server->xwayland = NULL;
    }
    if (server->xwayland_cursor_buffer != NULL) {
        wlr_buffer_drop(server->xwayland_cursor_buffer);
        server->xwayland_cursor_buffer = NULL;
    }

    if (server->wl_display != NULL) {
        wl_display_destroy_clients(server->wl_display);
    }

    if (server->agildo_shell_global != NULL) {
        wl_global_destroy(server->agildo_shell_global);
        server->agildo_shell_global = NULL;
    }
    if (server->agildo_settings_global != NULL) {
        wl_global_destroy(server->agildo_settings_global);
        server->agildo_settings_global = NULL;
    }
    if (server->xdg_output_global != NULL) {
        wl_global_destroy(server->xdg_output_global);
        server->xdg_output_global = NULL;
    }

    if (server->listeners_attached) {
        wl_list_remove(&server->new_output.link);
        wl_list_remove(&server->output_layout_change.link);
        wl_list_remove(&server->output_manager_apply.link);
        wl_list_remove(&server->output_manager_test.link);
        wl_list_remove(&server->new_xdg_toplevel.link);
        wl_list_remove(&server->new_xdg_popup.link);
        wl_list_remove(&server->new_layer_surface.link);
        wl_list_remove(&server->cursor_motion.link);
        wl_list_remove(&server->cursor_motion_absolute.link);
        wl_list_remove(&server->cursor_button.link);
        wl_list_remove(&server->cursor_axis.link);
        wl_list_remove(&server->cursor_frame.link);
        wl_list_remove(&server->new_input.link);
        wl_list_remove(&server->request_cursor.link);
        wl_list_remove(&server->request_set_selection.link);
        wl_list_remove(&server->request_set_primary_selection.link);
        wl_list_remove(&server->client_created.link);
        wl_list_remove(&server->request_activate.link);
        wl_list_remove(&server->new_toplevel_decoration.link);
        wl_list_remove(&server->request_set_shape.link);
        if (server->pointer_constraints != NULL) {
            wl_list_remove(&server->new_pointer_constraint.link);
        }
        if (server->kb_shortcuts_inhibit_mgr != NULL) {
            wl_list_remove(&server->new_kb_shortcuts_inhibitor.link);
        }
        server->listeners_attached = false;
    }

    if (server->cursor_mgr != NULL) {
        wlr_xcursor_manager_destroy(server->cursor_mgr);
        server->cursor_mgr = NULL;
    }

    struct AgildoPointer *ptr = NULL;
    struct AgildoPointer *ptr_tmp = NULL;
    wl_list_for_each_safe(ptr, ptr_tmp, &server->pointers, link) {
        wl_list_remove(&ptr->destroy.link);
        wl_list_remove(&ptr->link);
        free(ptr);
    }

    if (server->cursor != NULL) {
        wlr_cursor_destroy(server->cursor);
        server->cursor = NULL;
    }

    if (server->backend != NULL) {
        wlr_backend_destroy(server->backend);
        server->backend = NULL;
    }

    if (server->scene != NULL) {
        wlr_scene_node_destroy(&server->scene->tree.node);
        server->scene = NULL;
    }

    if (server->wallpaper_blur_tex != NULL) {
        wlr_texture_destroy(server->wallpaper_blur_tex);
        server->wallpaper_blur_tex = NULL;
    }

    if (server->wallpaper_buffer != NULL) {
        wlr_buffer_drop(server->wallpaper_buffer);
        server->wallpaper_buffer = NULL;
    }

    agildo_blur_finish(&server->blur);

    if (server->allocator != NULL) {
        wlr_allocator_destroy(server->allocator);
        server->allocator = NULL;
    }

    if (server->renderer != NULL) {
        wlr_renderer_destroy(server->renderer);
        server->renderer = NULL;
    }

    if (server->wl_display != NULL) {
        wl_display_destroy(server->wl_display);
        server->wl_display = NULL;
    }
    server->session = NULL;

    free_saved_positions(server);
    free_xwayland_scale_rules(server);
    free(server->compositor_config_path);
    server->compositor_config_path = NULL;
    free(server->saved_wallpaper_path);
    server->saved_wallpaper_path = NULL;
    free(server->wallpaper_path);
    server->wallpaper_path = NULL;
    free(server->cursor_theme);
    server->cursor_theme = NULL;
    free(server->last_focused_app_id);
    free(server->last_focused_title);
    free(server->xkb_layout);
    free(server->xkb_model);
    free(server->xkb_variant);
    free(server->xkb_options);
    free(backend);

    wlr_log(WLR_INFO, "[agildo:shutdown] Encerramento concluido.");
}
