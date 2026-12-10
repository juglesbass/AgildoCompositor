#define _POSIX_C_SOURCE 200809L

#include "agildo-shell-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

static void sleep_ms(int ms) {
    struct timespec ts = {
        .tv_sec = ms / 1000,
        .tv_nsec = (long)(ms % 1000) * 1000000L,
    };
    nanosleep(&ts, NULL);
}

struct TestToplevel {
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    char *title;
    char *app_id;
    bool maximized;
    bool minimized;
    bool activated;
    bool closed;
    uint32_t done_seq;
    struct TestToplevel *next;
};

struct TestMapping {
    uint32_t id;
    uint32_t foreign_object_id;
    uint32_t pid;
};

struct TestApp {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_seat *seat;
    struct zwlr_foreign_toplevel_manager_v1 *manager;
    struct agildo_shell_v1 *agildo_shell;
    uint32_t agildo_shell_version;
    struct wl_surface *surface;
    struct TestToplevel *toplevels;

    bool has_occlusion;
    uint32_t occlusion_seq;
    uint32_t occluded;
    uint32_t active_maximized;
    uint32_t active_fullscreen;

    bool has_focused;
    uint32_t focused_seq;
    uint32_t focused_id;
    char *focused_app_id;
    char *focused_title;
    uint32_t focused_pid;

    uint32_t thumb_frames_received;
    uint32_t last_thumb_w;
    uint32_t last_thumb_h;

    struct TestMapping mappings[32];
    size_t mapping_count;
};

static void toplevel_handle_title(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    const char *title
) {
    struct TestToplevel *t = data;
    free(t->title);
    t->title = strdup(title ? title : "");
}

static void toplevel_handle_app_id(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    const char *app_id
) {
    struct TestToplevel *t = data;
    free(t->app_id);
    t->app_id = strdup(app_id ? app_id : "");
}

static void toplevel_handle_output_enter(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct wl_output *output
) {
    (void)data;
    (void)handle;
    (void)output;
}

static void toplevel_handle_output_leave(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct wl_output *output
) {
    (void)data;
    (void)handle;
    (void)output;
}

static void toplevel_handle_state(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct wl_array *state
) {
    struct TestToplevel *t = data;
    t->maximized = false;
    t->minimized = false;
    t->activated = false;

    uint32_t *entry = NULL;
    wl_array_for_each(entry, state) {
        switch (*entry) {
        case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED:
            t->maximized = true;
            break;
        case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED:
            t->minimized = true;
            break;
        case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED:
            t->activated = true;
            break;
        default:
            break;
        }
    }
}

static void toplevel_handle_done(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle
) {
    struct TestToplevel *t = data;
    t->done_seq++;
}

static void toplevel_handle_closed(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle
) {
    struct TestToplevel *t = data;
    t->closed = true;
}

static void toplevel_handle_parent(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct zwlr_foreign_toplevel_handle_v1 *parent
) {
    (void)data;
    (void)handle;
    (void)parent;
}

static const struct zwlr_foreign_toplevel_handle_v1_listener toplevel_listener = {
    .title = toplevel_handle_title,
    .app_id = toplevel_handle_app_id,
    .output_enter = toplevel_handle_output_enter,
    .output_leave = toplevel_handle_output_leave,
    .state = toplevel_handle_state,
    .done = toplevel_handle_done,
    .closed = toplevel_handle_closed,
    .parent = toplevel_handle_parent,
};

static void manager_handle_toplevel(
    void *data,
    struct zwlr_foreign_toplevel_manager_v1 *manager,
    struct zwlr_foreign_toplevel_handle_v1 *handle
) {
    struct TestApp *app = data;
    struct TestToplevel *t = calloc(1, sizeof(*t));
    if (t == NULL) {
        return;
    }
    t->handle = handle;
    t->next = app->toplevels;
    app->toplevels = t;
    zwlr_foreign_toplevel_handle_v1_add_listener(handle, &toplevel_listener, t);
}

static void manager_handle_finished(
    void *data,
    struct zwlr_foreign_toplevel_manager_v1 *manager
) {
    (void)data;
    (void)manager;
}

static const struct zwlr_foreign_toplevel_manager_v1_listener manager_listener = {
    .toplevel = manager_handle_toplevel,
    .finished = manager_handle_finished,
};

static void shell_handle_dock_occlusion_changed(
    void *data,
    struct agildo_shell_v1 *agildo_shell_v1,
    uint32_t occluded,
    uint32_t active_maximized,
    uint32_t active_fullscreen
) {
    (void)agildo_shell_v1;
    struct TestApp *app = data;
    app->has_occlusion = true;
    app->occlusion_seq++;
    app->occluded = occluded;
    app->active_maximized = active_maximized;
    app->active_fullscreen = active_fullscreen;
}

static void shell_handle_focused_toplevel_changed(
    void *data,
    struct agildo_shell_v1 *agildo_shell_v1,
    uint32_t id,
    const char *app_id,
    const char *title,
    uint32_t pid,
    uint32_t maximized,
    uint32_t fullscreen
) {
    (void)agildo_shell_v1;
    (void)maximized;
    (void)fullscreen;
    struct TestApp *app = data;
    app->has_focused = true;
    app->focused_seq++;
    app->focused_id = id;
    app->focused_pid = pid;
    free(app->focused_app_id);
    app->focused_app_id = strdup(app_id ? app_id : "");
    free(app->focused_title);
    app->focused_title = strdup(title ? title : "");
}

static void shell_handle_toplevel_thumbnail_frame(
    void *data,
    struct agildo_shell_v1 *agildo_shell_v1,
    uint32_t id,
    const char *app_id,
    const char *title,
    int32_t fd,
    uint32_t format,
    uint32_t width,
    uint32_t height,
    uint32_t stride
) {
    (void)agildo_shell_v1;
    (void)id;
    (void)app_id;
    (void)title;
    (void)format;
    struct TestApp *app = data;
    if (fd >= 0 && width > 0 && height > 0 && stride >= width * 4u) {
        size_t byte_size = (size_t)stride * (size_t)height;
        void *mapped = mmap(NULL, byte_size, PROT_READ, MAP_SHARED, fd, 0);
        if (mapped != MAP_FAILED) {
            volatile uint8_t first_byte = ((const uint8_t *)mapped)[0];
            (void)first_byte;
            munmap(mapped, byte_size);
            app->thumb_frames_received++;
            app->last_thumb_w = width;
            app->last_thumb_h = height;
        }
    }
    if (fd >= 0) {
        close(fd);
    }
}

static void shell_handle_dismiss_popups(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t reason
) {
    (void)data; (void)shell; (void)reason;
}

static void shell_handle_compositor_settings(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t scale_percent,
    uint32_t minimize_effect
) {
    (void)data; (void)shell; (void)scale_percent; (void)minimize_effect;
}

static void shell_handle_topbar_reveal_changed(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t revealed
) {
    (void)data; (void)shell; (void)revealed;
}

static void shell_handle_wallpaper_changed(
    void *data,
    struct agildo_shell_v1 *shell,
    const char *path
) {
    (void)data; (void)shell; (void)path;
}

static void shell_handle_cursor_config_changed(
    void *data,
    struct agildo_shell_v1 *shell,
    const char *theme,
    uint32_t size
) {
    (void)data; (void)shell; (void)theme; (void)size;
}

static void shell_handle_pointer_config_changed(
    void *data,
    struct agildo_shell_v1 *shell,
    int32_t speed_percent,
    uint32_t accel_profile,
    uint32_t natural_scroll,
    uint32_t tap_to_click
) {
    (void)data; (void)shell; (void)speed_percent; (void)accel_profile;
    (void)natural_scroll; (void)tap_to_click;
}

static void shell_handle_keyboard_config_changed(
    void *data,
    struct agildo_shell_v1 *shell,
    const char *layout,
    const char *variant,
    uint32_t repeat_rate,
    uint32_t repeat_delay
) {
    (void)data; (void)shell; (void)layout; (void)variant;
    (void)repeat_rate; (void)repeat_delay;
}

static void shell_handle_toplevel_foreign_mapping(
    void *data,
    struct agildo_shell_v1 *shell,
    uint32_t id,
    uint32_t foreign_object_id,
    uint32_t pid
) {
    (void)shell;
    struct TestApp *app = data;
    for (size_t i = 0; i < app->mapping_count; ++i) {
        if (app->mappings[i].id == id) {
            app->mappings[i].foreign_object_id = foreign_object_id;
            app->mappings[i].pid = pid;
            return;
        }
    }
    if (app->mapping_count < 32) {
        app->mappings[app->mapping_count++] = (struct TestMapping){
            .id = id,
            .foreign_object_id = foreign_object_id,
            .pid = pid,
        };
    }
}

static const struct agildo_shell_v1_listener shell_listener = {
    .dock_occlusion_changed = shell_handle_dock_occlusion_changed,
    .focused_toplevel_changed = shell_handle_focused_toplevel_changed,
    .toplevel_thumbnail_frame = shell_handle_toplevel_thumbnail_frame,
    .dismiss_popups = shell_handle_dismiss_popups,
    .compositor_settings = shell_handle_compositor_settings,
    .topbar_reveal_changed = shell_handle_topbar_reveal_changed,
    .wallpaper_changed = shell_handle_wallpaper_changed,
    .cursor_config_changed = shell_handle_cursor_config_changed,
    .pointer_config_changed = shell_handle_pointer_config_changed,
    .keyboard_config_changed = shell_handle_keyboard_config_changed,
    .toplevel_foreign_mapping = shell_handle_toplevel_foreign_mapping,
};

static void registry_global(
    void *data,
    struct wl_registry *registry,
    uint32_t name,
    const char *interface,
    uint32_t version
) {
    struct TestApp *app = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        app->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 1);
    } else if (strcmp(interface, wl_seat_interface.name) == 0) {
        app->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
    } else if (strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
        uint32_t v = version < 3 ? version : 3;
        app->manager = wl_registry_bind(
            registry, name, &zwlr_foreign_toplevel_manager_v1_interface, v
        );
        zwlr_foreign_toplevel_manager_v1_add_listener(app->manager, &manager_listener, app);
    } else if (strcmp(interface, agildo_shell_v1_interface.name) == 0) {
        uint32_t v = version < 9 ? version : 9;
        app->agildo_shell = wl_registry_bind(
            registry, name, &agildo_shell_v1_interface, v
        );
        app->agildo_shell_version = v;
        agildo_shell_v1_add_listener(app->agildo_shell, &shell_listener, app);
    }
}

static void registry_global_remove(
    void *data,
    struct wl_registry *registry,
    uint32_t name
) {
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static struct TestToplevel *find_by_title(struct TestApp *app, const char *title) {
    for (struct TestToplevel *t = app->toplevels; t != NULL; t = t->next) {
        if (t->title != NULL && strcmp(t->title, title) == 0) {
            return t;
        }
    }
    return NULL;
}

static bool wait_for_condition(
    struct TestApp *app,
    struct TestToplevel *t,
    uint32_t min_seq,
    bool want_minimized,
    bool want_activated
) {
    for (int i = 0; i < 64; ++i) {
        if (t->closed) {
            fprintf(stderr, "ERRO: foreign handle foi fechado inesperadamente!\n");
            return false;
        }
        if (t->done_seq > min_seq &&
            t->minimized == want_minimized &&
            t->activated == want_activated) {
            return true;
        }
        if (wl_display_dispatch(app->display) < 0) {
            fprintf(stderr, "ERRO: wl_display_dispatch falhou\n");
            return false;
        }
    }
    fprintf(
        stderr,
        "ERRO: timeout aguardando estado minimized=%d activated=%d (atual: min=%d act=%d seq=%u)\n",
        want_minimized ? 1 : 0,
        want_activated ? 1 : 0,
        t->minimized ? 1 : 0,
        t->activated ? 1 : 0,
        t->done_seq
    );
    return false;
}

static bool wait_for_occlusion(
    struct TestApp *app,
    uint32_t want_occluded
) {
    for (int i = 0; i < 64; ++i) {
        if (app->has_occlusion && app->occluded == want_occluded) {
            return true;
        }
        if (wl_display_dispatch(app->display) < 0) {
            fprintf(stderr, "ERRO: wl_display_dispatch falhou em wait_for_occlusion\n");
            return false;
        }
    }
    fprintf(
        stderr,
        "ERRO: timeout aguardando occluded=%u (atual=%u)\n",
        want_occluded,
        app->occluded
    );
    return false;
}

static void write_fifo_cmd(const char *fifo_path, const char *cmd) {
    FILE *f = fopen(fifo_path, "w");
    if (f == NULL) {
        perror("fopen fifo");
        exit(1);
    }
    fprintf(f, "%s\n", cmd);
    fclose(f);
}

int main(int argc, char **argv) {
    const char *target_title = NULL;
    const char *fifo_path = NULL;
    bool expect_denied = false;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--title") == 0 && i + 1 < argc) {
            target_title = argv[++i];
        } else if (strcmp(argv[i], "--fifo") == 0 && i + 1 < argc) {
            fifo_path = argv[++i];
        } else if (strcmp(argv[i], "--expect-denied") == 0) {
            expect_denied = true;
        }
    }

    if (!expect_denied && (target_title == NULL || fifo_path == NULL)) {
        fprintf(stderr, "Uso: %s --title <titulo> --fifo <caminho> [--expect-denied]\n", argv[0]);
        return 1;
    }

    struct TestApp app = {0};
    app.display = wl_display_connect(NULL);
    if (app.display == NULL) {
        fprintf(stderr, "ERRO: falha em wl_display_connect\n");
        return 1;
    }

    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, &app);
    wl_display_roundtrip(app.display);
    wl_display_roundtrip(app.display);

    if (expect_denied) {
        int rc = (app.agildo_shell == NULL) ? 0 : 1;
        if (rc != 0) {
            fprintf(stderr, "ERRO: cliente nao autorizado conseguiu enxergar agildo_shell_v1!\n");
            agildo_shell_v1_destroy(app.agildo_shell);
        }
        if (app.manager) zwlr_foreign_toplevel_manager_v1_destroy(app.manager);
        if (app.seat) wl_seat_destroy(app.seat);
        if (app.compositor) wl_compositor_destroy(app.compositor);
        wl_registry_destroy(app.registry);
        wl_display_disconnect(app.display);
        return rc;
    }

    if (app.manager == NULL || app.agildo_shell == NULL ||
        app.seat == NULL || app.compositor == NULL || app.agildo_shell_version < 9) {
        fprintf(stderr, "ERRO: globais Wayland ausentes ou versao < 9 no cliente de teste.\n");
        return 1;
    }

    agildo_shell_v1_sync_foreign_mappings(app.agildo_shell);
    agildo_shell_v1_set_thumbnails_active(app.agildo_shell, 0);
    agildo_shell_v1_set_thumbnails_active(app.agildo_shell, 1);
    wl_display_roundtrip(app.display);

    if (!app.has_focused || app.focused_id == 0 || app.focused_pid == 0 ||
        app.focused_app_id == NULL || strcmp(app.focused_app_id, "foot") != 0) {
        fprintf(
            stderr,
            "ERRO: focused_toplevel_changed invalido (id=%u pid=%u app_id=%s)\n",
            app.focused_id,
            app.focused_pid,
            app.focused_app_id ? app.focused_app_id : "(null)"
        );
        return 1;
    }

    /* 0a. Colisao fisica com dock fixa na borda inferior (y=660) */
    agildo_shell_v1_set_dock_geometry(
        app.agildo_shell,
        NULL,
        NULL,
        0,
        660,
        1280,
        60,
        AGILDO_SHELL_V1_EDGE_BOTTOM,
        AGILDO_SHELL_V1_DOCK_MODE_FIXED
    );
    wl_display_roundtrip(app.display);
    write_fifo_cmd(fifo_path, "move_focused 100 650");
    wl_display_roundtrip(app.display);

    /* 0b. Modo dodge_active: mover janela sobre a dock dispara occluded=1 e afastar -> occluded=0 */
    agildo_shell_v1_set_dock_geometry(
        app.agildo_shell,
        NULL,
        NULL,
        0,
        660,
        1280,
        60,
        AGILDO_SHELL_V1_EDGE_BOTTOM,
        AGILDO_SHELL_V1_DOCK_MODE_DODGE_ACTIVE
    );
    wl_display_roundtrip(app.display);
    write_fifo_cmd(fifo_path, "move_focused 100 650");
    if (!wait_for_occlusion(&app, 1)) {
        return 1;
    }
    write_fifo_cmd(fifo_path, "move_focused 68 68");
    if (!wait_for_occlusion(&app, 0)) {
        return 1;
    }

    agildo_shell_v1_set_dock_geometry(
        app.agildo_shell, NULL, NULL, 0, 0, 0, 0, 0, 0
    );
    wl_display_roundtrip(app.display);

    struct TestToplevel *target = find_by_title(&app, target_title);
    for (int i = 0; i < 32 && (target == NULL || target->done_seq == 0); ++i) {
        wl_display_dispatch(app.display);
        target = find_by_title(&app, target_title);
    }
    if (target == NULL || target->closed) {
        fprintf(stderr, "ERRO: janela '%s' nao encontrada.\n", target_title);
        return 1;
    }
    if (target->app_id == NULL || strcmp(target->app_id, "foot") != 0) {
        fprintf(
            stderr,
            "ERRO: app_id esperado 'foot', obtido '%s'\n",
            target->app_id ? target->app_id : "(null)"
        );
        return 1;
    }

    uint32_t target_proxy_id = wl_proxy_get_id((struct wl_proxy *)target->handle);
    bool found_mapping = false;
    for (size_t i = 0; i < app.mapping_count; ++i) {
        if (app.mappings[i].id == app.focused_id &&
            app.mappings[i].foreign_object_id == target_proxy_id &&
            app.mappings[i].pid == app.focused_pid) {
            found_mapping = true;
            break;
        }
    }
    if (!found_mapping) {
        fprintf(
            stderr,
            "ERRO: toplevel_foreign_mapping nao correspondeu para id=%u proxy=%u pid=%u (count=%zu)\n",
            app.focused_id,
            target_proxy_id,
            app.focused_pid,
            app.mapping_count
        );
        return 1;
    }

    app.surface = wl_compositor_create_surface(app.compositor);
    zwlr_foreign_toplevel_handle_v1_set_rectangle(
        target->handle, app.surface, 100, 650, 48, 48
    );
    wl_display_roundtrip(app.display);

    /* 1. Minimiza via xdg_toplevel->events.request_minimize */
    uint32_t seq = target->done_seq;
    write_fifo_cmd(fifo_path, "xdg_minimize");
    if (!wait_for_condition(&app, target, seq, true, false)) {
        return 1;
    }
    sleep_ms(380);
    wl_display_roundtrip(app.display);
    if (strcmp(target->app_id, "foot") != 0) {
        fprintf(stderr, "ERRO: app_id perdido apos xdg_minimize.\n");
        return 1;
    }
    if (app.thumb_frames_received < 1 || app.last_thumb_w == 0 || app.last_thumb_h == 0) {
        fprintf(
            stderr,
            "ERRO: toplevel_thumbnail_frame nao recebido apos minimizar (count=%u %ux%u)\n",
            app.thumb_frames_received,
            app.last_thumb_w,
            app.last_thumb_h
        );
        return 1;
    }

    /* 2. Restaura via foreign_toplevel->activate */
    seq = target->done_seq;
    zwlr_foreign_toplevel_handle_v1_activate(target->handle, app.seat);
    wl_display_flush(app.display);
    if (!wait_for_condition(&app, target, seq, false, true)) {
        return 1;
    }
    sleep_ms(380);
    wl_display_roundtrip(app.display);
    if (strcmp(target->app_id, "foot") != 0) {
        fprintf(stderr, "ERRO: app_id perdido apos activate.\n");
        return 1;
    }

    /* 3. Minimiza via foreign_toplevel->set_minimized */
    seq = target->done_seq;
    zwlr_foreign_toplevel_handle_v1_set_minimized(target->handle);
    wl_display_flush(app.display);
    if (!wait_for_condition(&app, target, seq, true, false)) {
        return 1;
    }
    sleep_ms(380);
    wl_display_roundtrip(app.display);

    /* 4. Restaura via foreign_toplevel->unset_minimized (minimized=false) */
    seq = target->done_seq;
    zwlr_foreign_toplevel_handle_v1_unset_minimized(target->handle);
    wl_display_flush(app.display);
    if (!wait_for_condition(&app, target, seq, false, true)) {
        return 1;
    }
    sleep_ms(380);
    wl_display_roundtrip(app.display);

    /* 5. Alternancia entre janelas via activate() (animacao direcional estilo Hyprland) */
    struct TestToplevel *other = NULL;
    for (struct TestToplevel *it = app.toplevels; it != NULL; it = it->next) {
        if (it != target && !it->closed && it->handle != NULL) {
            other = it;
            break;
        }
    }
    if (other != NULL) {
        zwlr_foreign_toplevel_handle_v1_set_rectangle(
            other->handle, app.surface, 260, 650, 48, 48
        );
        wl_display_roundtrip(app.display);

        seq = other->done_seq;
        zwlr_foreign_toplevel_handle_v1_activate(other->handle, app.seat);
        wl_display_flush(app.display);
        if (!wait_for_condition(&app, other, seq, false, true)) {
            return 1;
        }
        sleep_ms(380);
        wl_display_roundtrip(app.display);

        seq = target->done_seq;
        zwlr_foreign_toplevel_handle_v1_activate(target->handle, app.seat);
        wl_display_flush(app.display);
        if (!wait_for_condition(&app, target, seq, false, true)) {
            return 1;
        }
        sleep_ms(380);
        wl_display_roundtrip(app.display);
    }

    while (app.toplevels != NULL) {
        struct TestToplevel *next = app.toplevels->next;
        zwlr_foreign_toplevel_handle_v1_destroy(app.toplevels->handle);
        free(app.toplevels->title);
        free(app.toplevels->app_id);
        free(app.toplevels);
        app.toplevels = next;
    }
    free(app.focused_app_id);
    free(app.focused_title);
    wl_surface_destroy(app.surface);
    agildo_shell_v1_destroy(app.agildo_shell);
    zwlr_foreign_toplevel_manager_v1_stop(app.manager);
    wl_display_roundtrip(app.display);
    zwlr_foreign_toplevel_manager_v1_destroy(app.manager);
    wl_seat_destroy(app.seat);
    wl_compositor_destroy(app.compositor);
    wl_registry_destroy(app.registry);
    wl_display_disconnect(app.display);
    return 0;
}
