#include "wlr_internal.h"

char *resolve_positions_file_path(void) {
    const char *xdg_state = getenv("XDG_STATE_HOME");
    const char *home = getenv("HOME");
    char base[1024];
    if (xdg_state != NULL && xdg_state[0] != '\0') {
        snprintf(base, sizeof(base), "%s/agildo/window_positions.json", xdg_state);
    } else if (home != NULL && home[0] != '\0') {
        snprintf(base, sizeof(base), "%s/.local/state/agildo/window_positions.json", home);
    } else {
        return NULL;
    }
    return strdup(base);
}

static bool ensure_parent_dirs(const char *file_path) {
    if (file_path == NULL || file_path[0] == '\0') {
        return false;
    }
    char *copy = strdup(file_path);
    if (copy == NULL) {
        return false;
    }
    for (char *p = copy + 1; *p != '\0'; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(copy, 0755) != 0 && errno != EEXIST) {
                free(copy);
                return false;
            }
            *p = '/';
        }
    }
    free(copy);
    return true;
}

void free_saved_positions(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    for (size_t i = 0; i < server->saved_positions_count; ++i) {
        free(server->saved_positions[i].app_id);
    }
    free(server->saved_positions);
    server->saved_positions = NULL;
    server->saved_positions_count = 0;
    server->saved_positions_cap = 0;
    free(server->positions_path);
    server->positions_path = NULL;
}

const struct AgildoSavedWindowPos *find_saved_position(
    struct AgildoServer *server,
    const char *app_id
) {
    if (server == NULL || app_id == NULL || app_id[0] == '\0') {
        return NULL;
    }
    for (size_t i = 0; i < server->saved_positions_count; ++i) {
        if (server->saved_positions[i].app_id != NULL &&
            strcmp(server->saved_positions[i].app_id, app_id) == 0) {
            return &server->saved_positions[i];
        }
    }
    return NULL;
}

bool upsert_saved_position(
    struct AgildoServer *server,
    const char *app_id,
    int x,
    int y,
    int width,
    int height
) {
    if (server == NULL || app_id == NULL || app_id[0] == '\0' ||
        width < 100 || height < 100) {
        return false;
    }
    for (size_t i = 0; i < server->saved_positions_count; ++i) {
        if (server->saved_positions[i].app_id != NULL &&
            strcmp(server->saved_positions[i].app_id, app_id) == 0) {
            bool changed = server->saved_positions[i].x != x ||
                server->saved_positions[i].y != y ||
                server->saved_positions[i].width != width ||
                server->saved_positions[i].height != height;
            server->saved_positions[i].x = x;
            server->saved_positions[i].y = y;
            server->saved_positions[i].width = width;
            server->saved_positions[i].height = height;
            return changed;
        }
    }
    if (server->saved_positions_count >= server->saved_positions_cap) {
        size_t new_cap = server->saved_positions_cap == 0 ? 16 : server->saved_positions_cap * 2;
        struct AgildoSavedWindowPos *grown = realloc(
            server->saved_positions, new_cap * sizeof(*grown)
        );
        if (grown == NULL) {
            return false;
        }
        server->saved_positions = grown;
        server->saved_positions_cap = new_cap;
    }
    char *dup = strdup(app_id);
    if (dup == NULL) {
        return false;
    }
    server->saved_positions[server->saved_positions_count++] = (struct AgildoSavedWindowPos){
        .app_id = dup,
        .x = x,
        .y = y,
        .width = width,
        .height = height,
    };
    return true;
}

static const char *skip_json_ws(const char *p) {
    while (p != NULL && *p != '\0' && isspace((unsigned char)*p)) {
        ++p;
    }
    return p;
}

static const char *parse_json_string(const char *p, char *out, size_t out_cap) {
    p = skip_json_ws(p);
    if (p == NULL || *p != '"') {
        return NULL;
    }
    ++p;
    size_t len = 0;
    while (*p != '\0' && *p != '"') {
        unsigned char c = (unsigned char)*p++;
        if (c == '\\') {
            if (*p == '\0') {
                return NULL;
            }
            char esc = *p++;
            switch (esc) {
            case '"':
            case '\\':
            case '/':
                c = (unsigned char)esc;
                break;
            case 'n':
                c = '\n';
                break;
            case 'r':
                c = '\r';
                break;
            case 't':
                c = '\t';
                break;
            default:
                c = (unsigned char)esc;
                break;
            }
        }
        if (len + 1 < out_cap) {
            out[len++] = (char)c;
        }
    }
    if (*p != '"') {
        return NULL;
    }
    out[len] = '\0';
    return p + 1;
}

void load_window_positions(struct AgildoServer *server) {
    if (server == NULL || server->positions_path == NULL) {
        return;
    }
    FILE *fp = fopen(server->positions_path, "rb");
    if (fp == NULL) {
        return;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return;
    }
    long fsize = ftell(fp);
    if (fsize <= 0 || fsize > 512 * 1024) {
        fclose(fp);
        return;
    }
    rewind(fp);
    char *buf = malloc((size_t)fsize + 1u);
    if (buf == NULL) {
        fclose(fp);
        return;
    }
    size_t nread = fread(buf, 1, (size_t)fsize, fp);
    fclose(fp);
    buf[nread] = '\0';

    const char *p = skip_json_ws(buf);
    if (*p != '{') {
        free(buf);
        return;
    }
    ++p;
    for (;;) {
        p = skip_json_ws(p);
        if (*p == '\0' || *p == '}') {
            break;
        }
        if (*p == ',') {
            ++p;
            continue;
        }
        char app_id[256];
        p = parse_json_string(p, app_id, sizeof(app_id));
        if (p == NULL) {
            break;
        }
        p = skip_json_ws(p);
        if (*p != ':') {
            break;
        }
        ++p;
        p = skip_json_ws(p);
        if (*p != '{') {
            break;
        }
        ++p;
        int vx = 0;
        int vy = 0;
        int vw = 0;
        int vh = 0;
        bool has_x = false;
        bool has_y = false;
        bool has_w = false;
        bool has_h = false;
        for (;;) {
            p = skip_json_ws(p);
            if (*p == '\0' || *p == '}') {
                if (*p == '}') {
                    ++p;
                }
                break;
            }
            if (*p == ',') {
                ++p;
                continue;
            }
            char key[64];
            p = parse_json_string(p, key, sizeof(key));
            if (p == NULL) {
                break;
            }
            p = skip_json_ws(p);
            if (*p != ':') {
                break;
            }
            ++p;
            p = skip_json_ws(p);
            char *endptr = NULL;
            long val = strtol(p, &endptr, 10);
            if (endptr == p) {
                break;
            }
            p = endptr;
            if (strcmp(key, "x") == 0) {
                vx = (int)val;
                has_x = true;
            } else if (strcmp(key, "y") == 0) {
                vy = (int)val;
                has_y = true;
            } else if (strcmp(key, "width") == 0) {
                vw = (int)val;
                has_w = true;
            } else if (strcmp(key, "height") == 0) {
                vh = (int)val;
                has_h = true;
            }
        }
        if (has_x && has_y && has_w && has_h && vw >= 100 && vh >= 100) {
            upsert_saved_position(server, app_id, vx, vy, vw, vh);
        }
    }
    free(buf);
    wlr_log(
        WLR_DEBUG,
        "[agildo:positions] loaded %zu entries from '%s'",
        server->saved_positions_count,
        server->positions_path
    );
}

static void write_json_escaped(FILE *fp, const char *s) {
    fputc('"', fp);
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; ++p) {
        if (*p == '"' || *p == '\\') {
            fputc('\\', fp);
            fputc(*p, fp);
        } else if (*p == '\n') {
            fputs("\\n", fp);
        } else if (*p == '\r') {
            fputs("\\r", fp);
        } else if (*p == '\t') {
            fputs("\\t", fp);
        } else if (*p >= 0x20) {
            fputc(*p, fp);
        }
    }
    fputc('"', fp);
}

void write_window_positions_file(struct AgildoServer *server) {
    if (server == NULL || server->positions_path == NULL) {
        return;
    }
    if (!ensure_parent_dirs(server->positions_path)) {
        return;
    }
    size_t path_len = strlen(server->positions_path);
    char *tmp_path = malloc(path_len + 8u);
    if (tmp_path == NULL) {
        return;
    }
    snprintf(tmp_path, path_len + 8u, "%s.tmp", server->positions_path);

    FILE *fp = fopen(tmp_path, "wb");
    if (fp == NULL) {
        free(tmp_path);
        return;
    }
    fputs("{\n", fp);
    for (size_t i = 0; i < server->saved_positions_count; ++i) {
        const struct AgildoSavedWindowPos *e = &server->saved_positions[i];
        fputs("  ", fp);
        write_json_escaped(fp, e->app_id ? e->app_id : "");
        fprintf(
            fp,
            ": { \"x\": %d, \"y\": %d, \"width\": %d, \"height\": %d }%s\n",
            e->x,
            e->y,
            e->width,
            e->height,
            (i + 1 < server->saved_positions_count) ? "," : ""
        );
    }
    fputs("}\n", fp);
    fflush(fp);
    fclose(fp);
    rename(tmp_path, server->positions_path);
    free(tmp_path);
}

char *resolve_compositor_config_path(void) {
    const char *xdg_config = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char base[1024];
    if (xdg_config != NULL && xdg_config[0] != '\0') {
        snprintf(base, sizeof(base), "%s/agildo/compositor.json", xdg_config);
    } else if (home != NULL && home[0] != '\0') {
        snprintf(base, sizeof(base), "%s/.config/agildo/compositor.json", home);
    } else {
        return NULL;
    }
    return strdup(base);
}

uint32_t clamp_scale_percent_u32(uint32_t pct) {
    if (pct < 100u) return 100u;
    if (pct > 300u) return 300u;
    return pct;
}

uint32_t clamp_xwayland_scale_percent_u32(uint32_t scale_percent) {
    if (scale_percent == 0u) {
        return 0u;
    }
    if (scale_percent < 50u) {
        return 50u;
    }
    if (scale_percent > 300u) {
        return 300u;
    }
    return scale_percent;
}

static const char *xw_match_type_to_str(enum AgildoXwaylandMatchType match_type) {
    switch (match_type) {
    case AGILDO_XW_MATCH_INSTANCE:
        return "instance";
    case AGILDO_XW_MATCH_TITLE:
        return "title";
    case AGILDO_XW_MATCH_CLASS:
    default:
        return "class";
    }
}

enum AgildoXwaylandMatchType xw_match_type_from_str(const char *s) {
    if (s != NULL) {
        if (strcasecmp(s, "instance") == 0) {
            return AGILDO_XW_MATCH_INSTANCE;
        }
        if (strcasecmp(s, "title") == 0) {
            return AGILDO_XW_MATCH_TITLE;
        }
    }
    return AGILDO_XW_MATCH_CLASS;
}

static bool wildcard_match_ci(const char *pat, const char *str) {
    if (pat == NULL || str == NULL) {
        return false;
    }
    const char *p = pat;
    const char *s = str;
    const char *star = NULL;
    const char *ss = NULL;
    while (*s != '\0') {
        if (*p == '*') {
            star = p++;
            ss = s;
        } else if (tolower((unsigned char)*p) == tolower((unsigned char)*s)) {
            ++p;
            ++s;
        } else if (star != NULL) {
            p = star + 1;
            s = ++ss;
        } else {
            return false;
        }
    }
    while (*p == '*') {
        ++p;
    }
    return *p == '\0';
}

static const char *xw_surface_field_for_match(
    const struct wlr_xwayland_surface *xs,
    enum AgildoXwaylandMatchType match_type
) {
    if (xs == NULL) {
        return NULL;
    }
    switch (match_type) {
    case AGILDO_XW_MATCH_CLASS:
        return xs->class;
    case AGILDO_XW_MATCH_INSTANCE:
        return xs->instance;
    case AGILDO_XW_MATCH_TITLE:
        return xs->title;
    }
    return NULL;
}

static bool xw_rule_matches_exact(
    const struct AgildoXwaylandScaleRule *rule,
    const struct wlr_xwayland_surface *xs
) {
    if (rule == NULL || rule->pattern == NULL || rule->pattern[0] == '\0' || xs == NULL) {
        return false;
    }
    const char *cand = xw_surface_field_for_match(xs, rule->match_type);
    if (cand == NULL || cand[0] == '\0') {
        return false;
    }
    return strcasecmp(cand, rule->pattern) == 0;
}

static bool xw_rule_matches_pattern(
    const struct AgildoXwaylandScaleRule *rule,
    const struct wlr_xwayland_surface *xs
) {
    if (rule == NULL || rule->pattern == NULL || rule->pattern[0] == '\0' || xs == NULL) {
        return false;
    }
    const char *cand = xw_surface_field_for_match(xs, rule->match_type);
    if (cand == NULL || cand[0] == '\0') {
        return false;
    }
    if (strchr(rule->pattern, '*') != NULL) {
        return wildcard_match_ci(rule->pattern, cand);
    }
    if (strncasecmp(cand, "steam_app_", 10) == 0 &&
        (strcasecmp(rule->pattern, "steam") == 0 ||
         strcasecmp(rule->pattern, "steamwebhelper") == 0)) {
        return false;
    }
    return strcasestr(cand, rule->pattern) != NULL;
}

static bool match_xwayland_rules_for_surface(
    const struct AgildoServer *server,
    const struct wlr_xwayland_surface *xs,
    uint32_t *out_scale_percent
) {
    if (server == NULL || xs == NULL || out_scale_percent == NULL ||
        server->xwayland_scale_rules == NULL || server->xwayland_scale_rules_count == 0) {
        return false;
    }
    for (size_t i = 0; i < server->xwayland_scale_rules_count; ++i) {
        const struct AgildoXwaylandScaleRule *r = &server->xwayland_scale_rules[i];
        if (xw_rule_matches_exact(r, xs)) {
            *out_scale_percent = clamp_xwayland_scale_percent_u32(r->scale_percent);
            return true;
        }
    }
    size_t best_len = 0;
    const struct AgildoXwaylandScaleRule *best_rule = NULL;
    for (size_t i = 0; i < server->xwayland_scale_rules_count; ++i) {
        const struct AgildoXwaylandScaleRule *r = &server->xwayland_scale_rules[i];
        if (xw_rule_matches_pattern(r, xs)) {
            size_t plen = strlen(r->pattern);
            if (best_rule == NULL || plen > best_len) {
                best_len = plen;
                best_rule = r;
            }
        }
    }
    if (best_rule != NULL) {
        *out_scale_percent = clamp_xwayland_scale_percent_u32(best_rule->scale_percent);
        return true;
    }
    return false;
}

uint32_t resolve_xwayland_scale_percent(const struct AgildoXwaylandView *view) {
    if (view == NULL || view->server == NULL || view->xsurface == NULL) {
        return 0u;
    }
    struct AgildoServer *server = view->server;
    struct wlr_xwayland_surface *xs = view->xsurface;
    uint32_t matched = 0u;
    if (match_xwayland_rules_for_surface(server, xs, &matched)) {
        return matched;
    }

    for (struct wlr_xwayland_surface *p = xs->parent; p != NULL; p = p->parent) {
        if (match_xwayland_rules_for_surface(server, p, &matched)) {
            return matched;
        }
        if (p->data != NULL) {
            const struct AgildoXwaylandView *pv = (const struct AgildoXwaylandView *)p->data;
            if (pv->scale_percent > 0u) {
                return pv->scale_percent;
            }
        }
    }

    if (view->override_redirect || xs->parent != NULL) {
        if (xs->pid > 0) {
            if (server->focused_xwayland != NULL &&
                server->focused_xwayland != view &&
                server->focused_xwayland->mapped &&
                server->focused_xwayland->xsurface != NULL &&
                server->focused_xwayland->xsurface->pid == xs->pid) {
                return server->focused_xwayland->scale_percent;
            }
            struct AgildoXwaylandView *it = NULL;
            wl_list_for_each(it, &server->xwayland_views, link) {
                if (it != view && it->mapped && !it->override_redirect &&
                    it->xsurface != NULL && it->xsurface->pid == xs->pid) {
                    return it->scale_percent;
                }
            }
        }
        if (view->override_redirect &&
            server->focused_xwayland != NULL &&
            server->focused_xwayland != view &&
            server->focused_xwayland->mapped) {
            return server->focused_xwayland->scale_percent;
        }
    }

    return clamp_xwayland_scale_percent_u32(server->xwayland_default_scale_percent);
}

void free_xwayland_scale_rules(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    for (size_t i = 0; i < server->xwayland_scale_rules_count; ++i) {
        free(server->xwayland_scale_rules[i].pattern);
        server->xwayland_scale_rules[i].pattern = NULL;
    }
    free(server->xwayland_scale_rules);
    server->xwayland_scale_rules = NULL;
    server->xwayland_scale_rules_count = 0;
    server->xwayland_scale_rules_cap = 0;
}

static bool upsert_xwayland_scale_rule_internal(
    struct AgildoServer *server,
    const char *pattern,
    enum AgildoXwaylandMatchType match_type,
    uint32_t scale_percent
) {
    if (server == NULL || pattern == NULL || pattern[0] == '\0') {
        return false;
    }
    uint32_t clamped = clamp_xwayland_scale_percent_u32(scale_percent);
    for (size_t i = 0; i < server->xwayland_scale_rules_count; ++i) {
        struct AgildoXwaylandScaleRule *r = &server->xwayland_scale_rules[i];
        if (r->match_type == match_type && r->pattern != NULL &&
            strcasecmp(r->pattern, pattern) == 0) {
            char *dup = strdup(pattern);
            if (dup != NULL) {
                free(r->pattern);
                r->pattern = dup;
            }
            r->scale_percent = clamped;
            return true;
        }
    }
    if (server->xwayland_scale_rules_count >= server->xwayland_scale_rules_cap) {
        size_t next_cap = server->xwayland_scale_rules_cap > 0
            ? server->xwayland_scale_rules_cap * 2u
            : 8u;
        struct AgildoXwaylandScaleRule *resized = realloc(
            server->xwayland_scale_rules, next_cap * sizeof(*resized)
        );
        if (resized == NULL) {
            return false;
        }
        server->xwayland_scale_rules = resized;
        server->xwayland_scale_rules_cap = next_cap;
    }
    char *pat_dup = strdup(pattern);
    if (pat_dup == NULL) {
        return false;
    }
    server->xwayland_scale_rules[server->xwayland_scale_rules_count++] =
        (struct AgildoXwaylandScaleRule){
            .pattern = pat_dup,
            .match_type = match_type,
            .scale_percent = clamped,
        };
    return true;
}

static bool json_get_int64_field(
    struct json_object *obj,
    const char *key,
    int64_t *out_val
) {
    struct json_object *val = NULL;
    if (obj == NULL || key == NULL || out_val == NULL ||
        !json_object_object_get_ex(obj, key, &val) || val == NULL) {
        return false;
    }
    if (json_object_is_type(val, json_type_int)) {
        *out_val = json_object_get_int64(val);
        return true;
    }
    if (json_object_is_type(val, json_type_boolean)) {
        *out_val = json_object_get_boolean(val) ? 1 : 0;
        return true;
    }
    return false;
}

static bool json_get_string_field(
    struct json_object *obj,
    const char *key,
    const char **out_str
) {
    struct json_object *val = NULL;
    if (obj == NULL || key == NULL || out_str == NULL ||
        !json_object_object_get_ex(obj, key, &val) || val == NULL) {
        return false;
    }
    if (!json_object_is_type(val, json_type_string)) {
        return false;
    }
    *out_str = json_object_get_string(val);
    return *out_str != NULL;
}

void load_compositor_config(struct AgildoServer *server) {
    if (server == NULL || server->compositor_config_path == NULL) {
        return;
    }
    struct stat st = {0};
    if (stat(server->compositor_config_path, &st) != 0 ||
        !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 262144) {
        return;
    }
    struct json_object *root = json_object_from_file(server->compositor_config_path);
    if (root == NULL) {
        wlr_log(
            WLR_INFO,
            "[agildo:config] falha ao parsear JSON '%s'",
            server->compositor_config_path
        );
        return;
    }
    if (!json_object_is_type(root, json_type_object)) {
        json_object_put(root);
        return;
    }

    const char *strval = NULL;
    if (json_get_string_field(root, "wallpaper_path", &strval) && strval[0] != '\0') {
        free(server->saved_wallpaper_path);
        server->saved_wallpaper_path = strdup(strval);
    }
    if (json_get_string_field(root, "cursor_theme", &strval)) {
        free(server->cursor_theme);
        server->cursor_theme = strval[0] != '\0' ? strdup(strval) : NULL;
    }
    if (json_get_string_field(root, "keyboard_layout", &strval) && strval[0] != '\0') {
        free(server->xkb_layout);
        server->xkb_layout = strdup(strval);
        server->has_saved_keyboard_config = true;
    }
    if (json_get_string_field(root, "keyboard_variant", &strval)) {
        free(server->xkb_variant);
        server->xkb_variant = strval[0] != '\0' ? strdup(strval) : NULL;
        server->has_saved_keyboard_config = true;
    }

    int64_t val = 0;
    if (json_get_int64_field(root, "scale_percent", &val) && val >= 100 && val <= 300) {
        server->has_saved_scale_percent = true;
        server->saved_scale_percent = (uint32_t)val;
    }
    if (json_get_int64_field(root, "minimize_effect", &val)) {
        server->minimize_effect =
            (val == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) ? 1u : 0u;
    }
    if (json_get_int64_field(root, "cursor_size", &val) && val >= 16 && val <= 64) {
        server->cursor_size = (uint32_t)val;
        server->has_saved_cursor_size = true;
    }
    if (json_get_int64_field(root, "pointer_speed_percent", &val) &&
        val >= -100 && val <= 100) {
        server->pointer_speed_percent = (int32_t)val;
    }
    if (json_get_int64_field(root, "pointer_accel_profile", &val)) {
        server->pointer_accel_profile = (val == 1) ? 1u : 0u;
    }
    if (json_get_int64_field(root, "natural_scroll", &val)) {
        server->natural_scroll = (val != 0);
    }
    if (json_get_int64_field(root, "tap_to_click", &val)) {
        server->tap_to_click = (val != 0);
    }
    if (json_get_int64_field(root, "repeat_rate", &val) && val >= 10 && val <= 100) {
        server->repeat_rate = (int32_t)val;
        server->has_saved_keyboard_config = true;
    }
    if (json_get_int64_field(root, "repeat_delay", &val) && val >= 150 && val <= 1500) {
        server->repeat_delay = (int32_t)val;
        server->has_saved_keyboard_config = true;
    }
    if (json_get_int64_field(root, "xwayland_default_scale", &val) &&
        val >= 0 && val <= 1000) {
        server->xwayland_default_scale_percent =
            clamp_xwayland_scale_percent_u32((uint32_t)val);
    }

    struct json_object *rules_arr = NULL;
    if (json_object_object_get_ex(root, "xwayland_scale_rules", &rules_arr) &&
        rules_arr != NULL && json_object_is_type(rules_arr, json_type_array)) {
        size_t len = json_object_array_length(rules_arr);
        for (size_t i = 0; i < len; ++i) {
            struct json_object *item = json_object_array_get_idx(rules_arr, i);
            if (item == NULL || !json_object_is_type(item, json_type_object)) {
                continue;
            }
            const char *pattern = NULL;
            const char *match_str = "class";
            int64_t rscale = -1;
            if (!json_get_string_field(item, "pattern", &pattern) ||
                pattern[0] == '\0' || strlen(pattern) >= 256) {
                continue;
            }
            json_get_string_field(item, "match", &match_str);
            if (!json_get_int64_field(item, "scale_percent", &rscale) ||
                rscale < 0 || rscale > 1000) {
                continue;
            }
            upsert_xwayland_scale_rule_internal(
                server,
                pattern,
                xw_match_type_from_str(match_str),
                clamp_xwayland_scale_percent_u32((uint32_t)rscale)
            );
        }
    }

    json_object_put(root);
    wlr_log(
        WLR_DEBUG,
        "[agildo:config] loaded '%s' saved_scale=%u (has=%d) minimize_effect=%u saved_wallpaper='%s' cursor='%s'@%u xw_default=%u xw_rules=%zu",
        server->compositor_config_path,
        server->saved_scale_percent,
        server->has_saved_scale_percent ? 1 : 0,
        server->minimize_effect,
        server->saved_wallpaper_path ? server->saved_wallpaper_path : "",
        server->cursor_theme ? server->cursor_theme : "",
        server->cursor_size,
        server->xwayland_default_scale_percent,
        server->xwayland_scale_rules_count
    );
}

void write_compositor_config(struct AgildoServer *server) {
    if (server == NULL || server->compositor_config_path == NULL) {
        return;
    }
    if (!ensure_parent_dirs(server->compositor_config_path)) {
        return;
    }
    struct json_object *root = json_object_new_object();
    if (root == NULL) {
        return;
    }

    uint32_t pct = clamp_scale_percent_u32(server->current_scale_percent);
    uint32_t eff = (server->minimize_effect == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) ? 1u : 0u;
    uint32_t csize = server->cursor_size > 0 ? server->cursor_size : 24u;
    int32_t pspeed = server->pointer_speed_percent;
    if (pspeed < -100) pspeed = -100;
    if (pspeed > 100) pspeed = 100;
    uint32_t paccel = server->pointer_accel_profile == 1u ? 1u : 0u;
    int32_t rrate = server->repeat_rate > 0 ? server->repeat_rate : 25;
    int32_t rdelay = server->repeat_delay > 0 ? server->repeat_delay : 600;
    uint32_t xw_def = clamp_xwayland_scale_percent_u32(server->xwayland_default_scale_percent);

    json_object_object_add(root, "scale_percent", json_object_new_int64((int64_t)pct));
    json_object_object_add(root, "minimize_effect", json_object_new_int64((int64_t)eff));
    json_object_object_add(root, "cursor_size", json_object_new_int64((int64_t)csize));
    json_object_object_add(
        root, "pointer_speed_percent", json_object_new_int64((int64_t)pspeed)
    );
    json_object_object_add(
        root, "pointer_accel_profile", json_object_new_int64((int64_t)paccel)
    );
    json_object_object_add(
        root, "natural_scroll", json_object_new_int64(server->natural_scroll ? 1 : 0)
    );
    json_object_object_add(
        root, "tap_to_click", json_object_new_int64(server->tap_to_click ? 1 : 0)
    );
    json_object_object_add(root, "repeat_rate", json_object_new_int64((int64_t)rrate));
    json_object_object_add(root, "repeat_delay", json_object_new_int64((int64_t)rdelay));
    json_object_object_add(
        root, "xwayland_default_scale", json_object_new_int64((int64_t)xw_def)
    );
    json_object_object_add(
        root, "cursor_theme", json_object_new_string(server->cursor_theme ? server->cursor_theme : "")
    );
    json_object_object_add(
        root, "keyboard_layout", json_object_new_string(server->xkb_layout ? server->xkb_layout : "br")
    );
    json_object_object_add(
        root, "keyboard_variant", json_object_new_string(server->xkb_variant ? server->xkb_variant : "")
    );
    if (server->saved_wallpaper_path != NULL && server->saved_wallpaper_path[0] != '\0') {
        json_object_object_add(
            root, "wallpaper_path", json_object_new_string(server->saved_wallpaper_path)
        );
    }

    struct json_object *rules_arr = json_object_new_array();
    if (rules_arr != NULL) {
        for (size_t i = 0; i < server->xwayland_scale_rules_count; ++i) {
            const struct AgildoXwaylandScaleRule *r = &server->xwayland_scale_rules[i];
            if (r->pattern == NULL || r->pattern[0] == '\0') {
                continue;
            }
            struct json_object *entry = json_object_new_object();
            if (entry == NULL) {
                continue;
            }
            json_object_object_add(entry, "pattern", json_object_new_string(r->pattern));
            json_object_object_add(
                entry, "match", json_object_new_string(xw_match_type_to_str(r->match_type))
            );
            json_object_object_add(
                entry,
                "scale_percent",
                json_object_new_int64((int64_t)clamp_xwayland_scale_percent_u32(r->scale_percent))
            );
            json_object_array_add(rules_arr, entry);
        }
        json_object_object_add(root, "xwayland_scale_rules", rules_arr);
    }

    const char *serialized = json_object_to_json_string_ext(
        root,
        JSON_C_TO_STRING_PRETTY | JSON_C_TO_STRING_SPACED | JSON_C_TO_STRING_NOSLASHESCAPE
    );
    if (serialized == NULL) {
        json_object_put(root);
        return;
    }

    size_t path_len = strlen(server->compositor_config_path);
    char *tmp_path = malloc(path_len + 8u);
    if (tmp_path == NULL) {
        json_object_put(root);
        return;
    }
    snprintf(tmp_path, path_len + 8u, "%s.tmp", server->compositor_config_path);

    FILE *fp = fopen(tmp_path, "wb");
    if (fp == NULL) {
        free(tmp_path);
        json_object_put(root);
        return;
    }
    size_t slen = strlen(serialized);
    bool write_ok = (fwrite(serialized, 1, slen, fp) == slen) &&
        (fputc('\n', fp) == '\n') &&
        (fflush(fp) == 0) &&
        (fsync(fileno(fp)) == 0);
    if (fclose(fp) != 0) {
        write_ok = false;
    }
    if (!write_ok || rename(tmp_path, server->compositor_config_path) != 0) {
        unlink(tmp_path);
    }
    free(tmp_path);
    json_object_put(root);
}

bool apply_xwayland_default_scale(
    struct AgildoServer *server,
    uint32_t scale_percent,
    bool persist
) {
    if (server == NULL || server->destroying) {
        return false;
    }
    server->xwayland_default_scale_percent =
        clamp_xwayland_scale_percent_u32(scale_percent);
    reapply_all_xwayland_scales(server);
    if (persist) {
        write_compositor_config(server);
    }
    broadcast_settings_xwayland_default_scale(server);
    wlr_log(
        WLR_INFO,
        "[agildo:xw_scale] default_scale=%u",
        server->xwayland_default_scale_percent
    );
    return true;
}

bool upsert_xwayland_scale_rule(
    struct AgildoServer *server,
    const char *pattern,
    enum AgildoXwaylandMatchType match_type,
    uint32_t scale_percent,
    bool persist
) {
    if (!upsert_xwayland_scale_rule_internal(server, pattern, match_type, scale_percent)) {
        return false;
    }
    reapply_all_xwayland_scales(server);
    if (persist) {
        write_compositor_config(server);
    }
    broadcast_settings_xwayland_rules(server);
    wlr_log(
        WLR_INFO,
        "[agildo:xw_scale] rule upsert match=%s pattern='%s' scale=%u",
        xw_match_type_to_str(match_type),
        pattern,
        clamp_xwayland_scale_percent_u32(scale_percent)
    );
    return true;
}

bool remove_xwayland_scale_rule(
    struct AgildoServer *server,
    const char *pattern,
    enum AgildoXwaylandMatchType match_type,
    bool persist
) {
    if (server == NULL || pattern == NULL || pattern[0] == '\0') {
        return false;
    }
    bool removed = false;
    for (size_t i = 0; i < server->xwayland_scale_rules_count; ++i) {
        struct AgildoXwaylandScaleRule *r = &server->xwayland_scale_rules[i];
        if (r->match_type == match_type && r->pattern != NULL &&
            strcasecmp(r->pattern, pattern) == 0) {
            free(r->pattern);
            for (size_t j = i + 1; j < server->xwayland_scale_rules_count; ++j) {
                server->xwayland_scale_rules[j - 1] = server->xwayland_scale_rules[j];
            }
            server->xwayland_scale_rules_count--;
            removed = true;
            break;
        }
    }
    if (!removed) {
        return false;
    }
    reapply_all_xwayland_scales(server);
    if (persist) {
        write_compositor_config(server);
    }
    broadcast_settings_xwayland_rules(server);
    wlr_log(
        WLR_INFO,
        "[agildo:xw_scale] rule remove match=%s pattern='%s'",
        xw_match_type_to_str(match_type),
        pattern
    );
    return true;
}

bool clear_xwayland_scale_rules(struct AgildoServer *server, bool persist) {
    if (server == NULL || server->destroying) {
        return false;
    }
    free_xwayland_scale_rules(server);
    reapply_all_xwayland_scales(server);
    if (persist) {
        write_compositor_config(server);
    }
    broadcast_settings_xwayland_rules(server);
    wlr_log(WLR_INFO, "[agildo:xw_scale] rules cleared");
    return true;
}
