#define _POSIX_C_SOURCE 200809L

#include "agildo-settings-v1-client-protocol.h"

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

struct RuleEntry {
    uint32_t match_type;
    char pattern[256];
    uint32_t scale_percent;
};

struct SettingsClient {
    struct wl_display *display;
    struct wl_registry *registry;
    struct agildo_settings_v1 *settings;

    bool got_state;
    bool got_done;
    bool building_rules;

    uint32_t scale_percent;
    uint32_t minimize_effect;
    char wallpaper[512];
    char cursor_theme[128];
    uint32_t cursor_size;
    int32_t pointer_speed;
    uint32_t accel_profile;
    uint32_t natural_scroll;
    uint32_t tap_to_click;
    char kb_layout[64];
    char kb_variant[64];
    uint32_t repeat_rate;
    uint32_t repeat_delay;
    uint32_t xw_default_scale;

    struct RuleEntry rules[16];
    size_t rules_count;
    struct RuleEntry pending_rules[16];
    size_t pending_count;

    uint32_t scale_seq;
    uint32_t min_seq;
    uint32_t wall_seq;
    uint32_t cur_seq;
    uint32_t ptr_seq;
    uint32_t kb_seq;
    uint32_t xw_def_seq;
    uint32_t rules_seq;
};

static void on_state(
    void *data,
    struct agildo_settings_v1 *proxy,
    uint32_t scale_percent,
    uint32_t minimize_effect,
    const char *wallpaper_path,
    const char *cursor_theme,
    uint32_t cursor_size,
    int32_t pointer_speed_percent,
    uint32_t pointer_accel_profile,
    uint32_t natural_scroll,
    uint32_t tap_to_click,
    const char *keyboard_layout,
    const char *keyboard_variant,
    uint32_t repeat_rate,
    uint32_t repeat_delay,
    uint32_t xwayland_default_scale
) {
    (void)proxy;
    struct SettingsClient *c = data;
    c->got_state = true;
    c->scale_percent = scale_percent;
    c->minimize_effect = minimize_effect;
    snprintf(c->wallpaper, sizeof(c->wallpaper), "%s", wallpaper_path ? wallpaper_path : "");
    snprintf(c->cursor_theme, sizeof(c->cursor_theme), "%s", cursor_theme ? cursor_theme : "");
    c->cursor_size = cursor_size;
    c->pointer_speed = pointer_speed_percent;
    c->accel_profile = pointer_accel_profile;
    c->natural_scroll = natural_scroll;
    c->tap_to_click = tap_to_click;
    snprintf(c->kb_layout, sizeof(c->kb_layout), "%s", keyboard_layout ? keyboard_layout : "");
    snprintf(c->kb_variant, sizeof(c->kb_variant), "%s", keyboard_variant ? keyboard_variant : "");
    c->repeat_rate = repeat_rate;
    c->repeat_delay = repeat_delay;
    c->xw_default_scale = xwayland_default_scale;
}

static void on_rules_reset(void *data, struct agildo_settings_v1 *proxy) {
    (void)proxy;
    struct SettingsClient *c = data;
    c->building_rules = true;
    c->pending_count = 0;
}

static void on_rule(
    void *data,
    struct agildo_settings_v1 *proxy,
    uint32_t match_type,
    const char *pattern,
    uint32_t scale_percent
) {
    (void)proxy;
    struct SettingsClient *c = data;
    if (!c->building_rules || c->pending_count >= 16) {
        return;
    }
    struct RuleEntry *r = &c->pending_rules[c->pending_count++];
    r->match_type = match_type;
    snprintf(r->pattern, sizeof(r->pattern), "%s", pattern ? pattern : "");
    r->scale_percent = scale_percent;
}

static void on_rules_done(void *data, struct agildo_settings_v1 *proxy) {
    (void)proxy;
    struct SettingsClient *c = data;
    c->building_rules = false;
    c->rules_count = c->pending_count;
    if (c->rules_count > 0) {
        memcpy(c->rules, c->pending_rules, c->rules_count * sizeof(c->rules[0]));
    }
    c->rules_seq++;
}

static void on_done(void *data, struct agildo_settings_v1 *proxy) {
    (void)proxy;
    struct SettingsClient *c = data;
    c->got_done = true;
}

static void on_scale_changed(
    void *data,
    struct agildo_settings_v1 *proxy,
    uint32_t scale_percent
) {
    (void)proxy;
    struct SettingsClient *c = data;
    c->scale_percent = scale_percent;
    c->scale_seq++;
}

static void on_min_changed(
    void *data,
    struct agildo_settings_v1 *proxy,
    uint32_t effect_mode
) {
    (void)proxy;
    struct SettingsClient *c = data;
    c->minimize_effect = effect_mode;
    c->min_seq++;
}

static void on_wall_changed(
    void *data,
    struct agildo_settings_v1 *proxy,
    const char *path
) {
    (void)proxy;
    struct SettingsClient *c = data;
    snprintf(c->wallpaper, sizeof(c->wallpaper), "%s", path ? path : "");
    c->wall_seq++;
}

static void on_cur_changed(
    void *data,
    struct agildo_settings_v1 *proxy,
    const char *theme,
    uint32_t size
) {
    (void)proxy;
    struct SettingsClient *c = data;
    snprintf(c->cursor_theme, sizeof(c->cursor_theme), "%s", theme ? theme : "");
    c->cursor_size = size;
    c->cur_seq++;
}

static void on_ptr_changed(
    void *data,
    struct agildo_settings_v1 *proxy,
    int32_t speed_percent,
    uint32_t accel_profile,
    uint32_t natural_scroll,
    uint32_t tap_to_click
) {
    (void)proxy;
    struct SettingsClient *c = data;
    c->pointer_speed = speed_percent;
    c->accel_profile = accel_profile;
    c->natural_scroll = natural_scroll;
    c->tap_to_click = tap_to_click;
    c->ptr_seq++;
}

static void on_kb_changed(
    void *data,
    struct agildo_settings_v1 *proxy,
    const char *layout,
    const char *variant,
    uint32_t repeat_rate,
    uint32_t repeat_delay
) {
    (void)proxy;
    struct SettingsClient *c = data;
    snprintf(c->kb_layout, sizeof(c->kb_layout), "%s", layout ? layout : "");
    snprintf(c->kb_variant, sizeof(c->kb_variant), "%s", variant ? variant : "");
    c->repeat_rate = repeat_rate;
    c->repeat_delay = repeat_delay;
    c->kb_seq++;
}

static void on_xw_def_changed(
    void *data,
    struct agildo_settings_v1 *proxy,
    uint32_t scale_percent
) {
    (void)proxy;
    struct SettingsClient *c = data;
    c->xw_default_scale = scale_percent;
    c->xw_def_seq++;
}

static const struct agildo_settings_v1_listener settings_listener = {
    .state = on_state,
    .xwayland_scale_rules_reset = on_rules_reset,
    .xwayland_scale_rule = on_rule,
    .xwayland_scale_rules_done = on_rules_done,
    .done = on_done,
    .output_scale_changed = on_scale_changed,
    .minimize_effect_changed = on_min_changed,
    .wallpaper_changed = on_wall_changed,
    .cursor_config_changed = on_cur_changed,
    .pointer_config_changed = on_ptr_changed,
    .keyboard_config_changed = on_kb_changed,
    .xwayland_default_scale_changed = on_xw_def_changed,
};

static void reg_global(
    void *data,
    struct wl_registry *reg,
    uint32_t name,
    const char *interface,
    uint32_t version
) {
    struct SettingsClient *c = data;
    if (strcmp(interface, agildo_settings_v1_interface.name) == 0) {
        uint32_t v = version < 1 ? version : 1;
        c->settings = wl_registry_bind(reg, name, &agildo_settings_v1_interface, v);
        agildo_settings_v1_add_listener(c->settings, &settings_listener, c);
    }
}

static void reg_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data;
    (void)reg;
    (void)name;
}

static const struct wl_registry_listener reg_listener = {
    .global = reg_global,
    .global_remove = reg_global_remove,
};

static bool connect_client(struct SettingsClient *c, bool expect_bound) {
    memset(c, 0, sizeof(*c));
    c->display = wl_display_connect(NULL);
    if (c->display == NULL) {
        fprintf(stderr, "settings_protocol_test: wl_display_connect falhou.\n");
        return false;
    }
    c->registry = wl_display_get_registry(c->display);
    wl_registry_add_listener(c->registry, &reg_listener, c);
    wl_display_roundtrip(c->display);
    wl_display_roundtrip(c->display);
    if (expect_bound && (c->settings == NULL || !c->got_state || !c->got_done)) {
        fprintf(
            stderr,
            "settings_protocol_test: bind/snapshot incompleto (settings=%p state=%d done=%d).\n",
            (void *)c->settings,
            c->got_state ? 1 : 0,
            c->got_done ? 1 : 0
        );
        return false;
    }
    return true;
}

static void disconnect_client(struct SettingsClient *c) {
    if (c->settings != NULL) {
        agildo_settings_v1_destroy(c->settings);
        c->settings = NULL;
    }
    if (c->registry != NULL) {
        wl_registry_destroy(c->registry);
        c->registry = NULL;
    }
    if (c->display != NULL) {
        wl_display_disconnect(c->display);
        c->display = NULL;
    }
}

static bool sync_both(struct SettingsClient *primary, struct SettingsClient *observer, uint32_t *seq_ptr, uint32_t prev_seq) {
    wl_display_flush(primary->display);
    uint64_t deadline = monotonic_ms() + 2500ULL;
    while (*seq_ptr == prev_seq && monotonic_ms() < deadline) {
        wl_display_dispatch_pending(primary->display);
        wl_display_dispatch_pending(observer->display);
        wl_display_roundtrip(primary->display);
        wl_display_roundtrip(observer->display);
    }
    return *seq_ptr > prev_seq;
}

static const struct RuleEntry *find_rule(
    const struct SettingsClient *c,
    uint32_t match_type,
    const char *pattern
) {
    for (size_t i = 0; i < c->rules_count; ++i) {
        if (c->rules[i].match_type == match_type &&
            strcmp(c->rules[i].pattern, pattern) == 0) {
            return &c->rules[i];
        }
    }
    return NULL;
}

static int verify_persisted_state(const struct SettingsClient *c, const char *wall_path) {
    if (c->scale_percent != 125u ||
        c->minimize_effect != AGILDO_SETTINGS_V1_MINIMIZE_EFFECT_SQUASH ||
        strcmp(c->wallpaper, wall_path) != 0 ||
        strcmp(c->cursor_theme, "breeze_cursors") != 0 ||
        c->cursor_size != 36u ||
        c->pointer_speed != 40 ||
        c->accel_profile != AGILDO_SETTINGS_V1_ACCEL_PROFILE_FLAT ||
        c->natural_scroll != 1u ||
        c->tap_to_click != 0u ||
        strcmp(c->kb_layout, "us") != 0 ||
        strcmp(c->kb_variant, "intl") != 0 ||
        c->repeat_rate != 35u ||
        c->repeat_delay != 420u ||
        c->xw_default_scale != 125u ||
        c->rules_count != 2u) {
        fprintf(
            stderr,
            "settings_protocol_test: estado persistido divergente: scale=%u min=%u wall='%s' cur='%s'@%u ptr=(%d,%u,%u,%u) kb=('%s','%s',%u,%u) xw_def=%u rules=%zu\n",
            c->scale_percent,
            c->minimize_effect,
            c->wallpaper,
            c->cursor_theme,
            c->cursor_size,
            c->pointer_speed,
            c->accel_profile,
            c->natural_scroll,
            c->tap_to_click,
            c->kb_layout,
            c->kb_variant,
            c->repeat_rate,
            c->repeat_delay,
            c->xw_default_scale,
            c->rules_count
        );
        return 1;
    }
    const struct RuleEntry *r1 =
        find_rule(c, AGILDO_SETTINGS_V1_XWAYLAND_MATCH_TYPE_CLASS, "steam");
    const struct RuleEntry *r2 =
        find_rule(c, AGILDO_SETTINGS_V1_XWAYLAND_MATCH_TYPE_CLASS, "steam_app_*");
    if (r1 == NULL || r1->scale_percent != 150u || r2 == NULL || r2->scale_percent != 100u) {
        fprintf(stderr, "settings_protocol_test: regras XWayland persistidas invalidas.\n");
        return 1;
    }
    printf("[settings_protocol_test] PASS persisted state after restart OK\n");
    return 0;
}

int main(int argc, char **argv) {
    bool expect_denied = false;
    bool verify_persisted = false;
    const char *wall_path = NULL;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--expect-denied") == 0) {
            expect_denied = true;
        } else if (strcmp(argv[i], "--verify-persisted") == 0) {
            verify_persisted = true;
        } else if (strcmp(argv[i], "--wallpaper") == 0 && i + 1 < argc) {
            wall_path = argv[++i];
        }
    }

    if (expect_denied) {
        struct SettingsClient c;
        if (!connect_client(&c, false)) {
            return 1;
        }
        if (c.settings != NULL) {
            fprintf(stderr, "settings_protocol_test: ERRO cliente nao autorizado conseguiu bind.\n");
            disconnect_client(&c);
            return 1;
        }
        printf("[settings_protocol_test] PASS ACL denied unauthorized binary\n");
        disconnect_client(&c);
        return 0;
    }

    if (wall_path == NULL || wall_path[0] == '\0') {
        fprintf(stderr, "settings_protocol_test: informe --wallpaper <caminho>.\n");
        return 1;
    }

    if (verify_persisted) {
        struct SettingsClient c;
        if (!connect_client(&c, true)) {
            return 1;
        }
        int rc = verify_persisted_state(&c, wall_path);
        disconnect_client(&c);
        return rc;
    }

    struct SettingsClient primary;
    struct SettingsClient observer;
    if (!connect_client(&primary, true) || !connect_client(&observer, true)) {
        return 1;
    }

    /* 1. Output scale + clamp validation */
    uint32_t s = observer.scale_seq;
    agildo_settings_v1_set_output_scale(primary.settings, 150u);
    if (!sync_both(&primary, &observer, &observer.scale_seq, s) || observer.scale_percent != 150u) {
        fprintf(stderr, "settings_protocol_test: falha output_scale=150.\n");
        return 1;
    }
    s = observer.scale_seq;
    agildo_settings_v1_set_output_scale(primary.settings, 999u);
    if (!sync_both(&primary, &observer, &observer.scale_seq, s) || observer.scale_percent != 300u) {
        fprintf(stderr, "settings_protocol_test: falha clamp scale 999->300.\n");
        return 1;
    }
    s = observer.scale_seq;
    agildo_settings_v1_set_output_scale(primary.settings, 125u);
    if (!sync_both(&primary, &observer, &observer.scale_seq, s) || observer.scale_percent != 125u) {
        fprintf(stderr, "settings_protocol_test: falha output_scale=125.\n");
        return 1;
    }
    printf("[settings_protocol_test] PASS output_scale + broadcast + clamp\n");

    /* 2. Minimize effect */
    s = observer.min_seq;
    agildo_settings_v1_set_minimize_effect(primary.settings, AGILDO_SETTINGS_V1_MINIMIZE_EFFECT_SQUASH);
    if (!sync_both(&primary, &observer, &observer.min_seq, s) || observer.minimize_effect != 1u) {
        fprintf(stderr, "settings_protocol_test: falha minimize_effect.\n");
        return 1;
    }
    printf("[settings_protocol_test] PASS minimize_effect + broadcast\n");

    /* 3. Wallpaper valid + invalid rejection */
    s = primary.wall_seq;
    agildo_settings_v1_set_wallpaper(primary.settings, "/nonexistent/agildo_invalid_wall.png");
    wl_display_roundtrip(primary.display);
    if (primary.wall_seq <= s) {
        fprintf(stderr, "settings_protocol_test: wallpaper invalido deveria reenviar valor atual.\n");
        return 1;
    }
    s = observer.wall_seq;
    agildo_settings_v1_set_wallpaper(primary.settings, wall_path);
    if (!sync_both(&primary, &observer, &observer.wall_seq, s) ||
        strcmp(observer.wallpaper, wall_path) != 0) {
        fprintf(stderr, "settings_protocol_test: falha set_wallpaper.\n");
        return 1;
    }
    printf("[settings_protocol_test] PASS wallpaper + invalid fallback\n");

    /* 4. Cursor + clamp */
    s = observer.cur_seq;
    agildo_settings_v1_set_cursor_config(primary.settings, "breeze_cursors", 4u);
    if (!sync_both(&primary, &observer, &observer.cur_seq, s) || observer.cursor_size != 16u) {
        fprintf(stderr, "settings_protocol_test: falha clamp cursor 4->16.\n");
        return 1;
    }
    s = observer.cur_seq;
    agildo_settings_v1_set_cursor_config(primary.settings, "breeze_cursors", 36u);
    if (!sync_both(&primary, &observer, &observer.cur_seq, s) ||
        strcmp(observer.cursor_theme, "breeze_cursors") != 0 || observer.cursor_size != 36u) {
        fprintf(stderr, "settings_protocol_test: falha cursor_config.\n");
        return 1;
    }
    printf("[settings_protocol_test] PASS cursor_config + clamp + broadcast\n");

    /* 5. Pointer */
    s = observer.ptr_seq;
    agildo_settings_v1_set_pointer_config(
        primary.settings, 40, AGILDO_SETTINGS_V1_ACCEL_PROFILE_FLAT, 1u, 0u
    );
    if (!sync_both(&primary, &observer, &observer.ptr_seq, s) ||
        observer.pointer_speed != 40 || observer.accel_profile != 1u ||
        observer.natural_scroll != 1u || observer.tap_to_click != 0u) {
        fprintf(stderr, "settings_protocol_test: falha pointer_config.\n");
        return 1;
    }
    printf("[settings_protocol_test] PASS pointer_config + broadcast\n");

    /* 6. Keyboard + clamp */
    s = observer.kb_seq;
    agildo_settings_v1_set_keyboard_config(primary.settings, "br", "", 999u, 50u);
    if (!sync_both(&primary, &observer, &observer.kb_seq, s) ||
        observer.repeat_rate != 100u || observer.repeat_delay != 150u) {
        fprintf(stderr, "settings_protocol_test: falha keyboard clamp.\n");
        return 1;
    }
    s = observer.kb_seq;
    agildo_settings_v1_set_keyboard_config(primary.settings, "us", "intl", 35u, 420u);
    if (!sync_both(&primary, &observer, &observer.kb_seq, s) ||
        strcmp(observer.kb_layout, "us") != 0 || strcmp(observer.kb_variant, "intl") != 0 ||
        observer.repeat_rate != 35u || observer.repeat_delay != 420u) {
        fprintf(stderr, "settings_protocol_test: falha keyboard_config.\n");
        return 1;
    }
    printf("[settings_protocol_test] PASS keyboard_config + clamp + broadcast\n");

    /* 7. XWayland default scale & rules CRUD */
    s = observer.xw_def_seq;
    agildo_settings_v1_set_xwayland_default_scale(primary.settings, 125u);
    if (!sync_both(&primary, &observer, &observer.xw_def_seq, s) ||
        observer.xw_default_scale != 125u) {
        fprintf(stderr, "settings_protocol_test: falha xwayland_default_scale.\n");
        return 1;
    }
    s = observer.rules_seq;
    agildo_settings_v1_clear_xwayland_scale_rules(primary.settings);
    if (!sync_both(&primary, &observer, &observer.rules_seq, s) || observer.rules_count != 0u) {
        fprintf(stderr, "settings_protocol_test: falha clear inicial.\n");
        return 1;
    }
    s = observer.rules_seq;
    agildo_settings_v1_set_xwayland_scale_rule(
        primary.settings, AGILDO_SETTINGS_V1_XWAYLAND_MATCH_TYPE_CLASS, "steam", 150u
    );
    if (!sync_both(&primary, &observer, &observer.rules_seq, s) || observer.rules_count != 1u) {
        fprintf(stderr, "settings_protocol_test: falha rule steam.\n");
        return 1;
    }
    s = observer.rules_seq;
    agildo_settings_v1_set_xwayland_scale_rule(
        primary.settings, AGILDO_SETTINGS_V1_XWAYLAND_MATCH_TYPE_CLASS, "steam_app_*", 100u
    );
    if (!sync_both(&primary, &observer, &observer.rules_seq, s) || observer.rules_count != 2u) {
        fprintf(stderr, "settings_protocol_test: falha rule steam_app_*.\n");
        return 1;
    }
    s = observer.rules_seq;
    agildo_settings_v1_set_xwayland_scale_rule(
        primary.settings, AGILDO_SETTINGS_V1_XWAYLAND_MATCH_TYPE_TITLE, "TestApp", 175u
    );
    if (!sync_both(&primary, &observer, &observer.rules_seq, s) || observer.rules_count != 3u) {
        fprintf(stderr, "settings_protocol_test: falha rule title TestApp.\n");
        return 1;
    }
    s = observer.rules_seq;
    agildo_settings_v1_remove_xwayland_scale_rule(
        primary.settings, AGILDO_SETTINGS_V1_XWAYLAND_MATCH_TYPE_TITLE, "TestApp"
    );
    if (!sync_both(&primary, &observer, &observer.rules_seq, s) || observer.rules_count != 2u) {
        fprintf(stderr, "settings_protocol_test: falha remove rule TestApp.\n");
        return 1;
    }
    s = observer.rules_seq;
    agildo_settings_v1_clear_xwayland_scale_rules(primary.settings);
    if (!sync_both(&primary, &observer, &observer.rules_seq, s) || observer.rules_count != 0u) {
        fprintf(stderr, "settings_protocol_test: falha clear rules.\n");
        return 1;
    }
    s = observer.rules_seq;
    agildo_settings_v1_set_xwayland_scale_rule(
        primary.settings, AGILDO_SETTINGS_V1_XWAYLAND_MATCH_TYPE_CLASS, "steam", 150u
    );
    if (!sync_both(&primary, &observer, &observer.rules_seq, s)) {
        return 1;
    }
    s = observer.rules_seq;
    agildo_settings_v1_set_xwayland_scale_rule(
        primary.settings, AGILDO_SETTINGS_V1_XWAYLAND_MATCH_TYPE_CLASS, "steam_app_*", 100u
    );
    if (!sync_both(&primary, &observer, &observer.rules_seq, s) || observer.rules_count != 2u) {
        fprintf(stderr, "settings_protocol_test: falha re-add rules.\n");
        return 1;
    }
    printf("[settings_protocol_test] PASS XWayland rules CRUD + broadcast\n");

    /* 8. Invalid pattern triggers protocol error without disturbing active clients */
    struct SettingsClient err_client;
    if (!connect_client(&err_client, true)) {
        return 1;
    }
    agildo_settings_v1_set_xwayland_scale_rule(
        err_client.settings, AGILDO_SETTINGS_V1_XWAYLAND_MATCH_TYPE_CLASS, "", 150u
    );
    int rt_rc = wl_display_roundtrip(err_client.display);
    int proto_err = wl_display_get_error(err_client.display);
    if (rt_rc >= 0 && proto_err == 0) {
        fprintf(stderr, "settings_protocol_test: esperado protocol error para pattern vazio.\n");
        return 1;
    }
    disconnect_client(&err_client);

    if (wl_display_roundtrip(primary.display) < 0 || wl_display_roundtrip(observer.display) < 0) {
        fprintf(stderr, "settings_protocol_test: clientes validos afetados apos protocol error.\n");
        return 1;
    }
    printf("[settings_protocol_test] PASS protocol error enforcement + isolation\n");

    disconnect_client(&observer);
    disconnect_client(&primary);
    return 0;
}
