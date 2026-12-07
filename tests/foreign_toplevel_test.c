#define _POSIX_C_SOURCE 200809L

#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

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

struct TestApp {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_seat *seat;
    struct zwlr_foreign_toplevel_manager_v1 *manager;
    struct wl_surface *surface;
    struct TestToplevel *toplevels;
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

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--title") == 0 && i + 1 < argc) {
            target_title = argv[++i];
        } else if (strcmp(argv[i], "--fifo") == 0 && i + 1 < argc) {
            fifo_path = argv[++i];
        }
    }

    if (target_title == NULL || fifo_path == NULL) {
        fprintf(stderr, "Uso: %s --title <titulo> --fifo <caminho>\n", argv[0]);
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

    if (app.manager == NULL || app.seat == NULL || app.compositor == NULL) {
        fprintf(stderr, "ERRO: globais Wayland ausentes no cliente de teste.\n");
        return 1;
    }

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
    if (strcmp(target->app_id, "foot") != 0) {
        fprintf(stderr, "ERRO: app_id perdido apos xdg_minimize.\n");
        return 1;
    }

    /* 2. Restaura via foreign_toplevel->activate */
    seq = target->done_seq;
    zwlr_foreign_toplevel_handle_v1_activate(target->handle, app.seat);
    wl_display_flush(app.display);
    if (!wait_for_condition(&app, target, seq, false, true)) {
        return 1;
    }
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

    /* 4. Restaura via foreign_toplevel->unset_minimized (minimized=false) */
    seq = target->done_seq;
    zwlr_foreign_toplevel_handle_v1_unset_minimized(target->handle);
    wl_display_flush(app.display);
    if (!wait_for_condition(&app, target, seq, false, true)) {
        return 1;
    }

    while (app.toplevels != NULL) {
        struct TestToplevel *next = app.toplevels->next;
        zwlr_foreign_toplevel_handle_v1_destroy(app.toplevels->handle);
        free(app.toplevels->title);
        free(app.toplevels->app_id);
        free(app.toplevels);
        app.toplevels = next;
    }
    wl_surface_destroy(app.surface);
    zwlr_foreign_toplevel_manager_v1_stop(app.manager);
    wl_display_roundtrip(app.display);
    zwlr_foreign_toplevel_manager_v1_destroy(app.manager);
    wl_seat_destroy(app.seat);
    wl_compositor_destroy(app.compositor);
    wl_registry_destroy(app.registry);
    wl_display_disconnect(app.display);
    return 0;
}
