#include "wlr_bridge.h"
#include "agildo-shell-v1-protocol.h"
#include "blur_gles2.h"

#include <ctype.h>
#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/session.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/gles2.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/util/transform.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/box.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#define AGILDO_LAYER_COUNT 4
#define AGILDO_GENIE_SLICES 28
#define AGILDO_PI 3.14159265358979323846

enum AgildoCursorMode {
    AGILDO_CURSOR_PASSTHROUGH = 0,
    AGILDO_CURSOR_MOVE,
    AGILDO_CURSOR_RESIZE,
};

enum AgildoSceneNodeKind {
    AGILDO_NODE_TOPLEVEL = 1,
    AGILDO_NODE_LAYER = 2,
};

enum AgildoAnimKind {
    AGILDO_ANIM_NONE = 0,
    AGILDO_ANIM_MINIMIZING = 1,
    AGILDO_ANIM_RESTORING = 2,
};

enum AgildoTopbarRevealState {
    AGILDO_TOPBAR_IDLE = 0,
    AGILDO_TOPBAR_HIDDEN,
    AGILDO_TOPBAR_REVEALING,
    AGILDO_TOPBAR_REVEALED,
    AGILDO_TOPBAR_RETRACTING,
};

struct AgildoOutputBlur {
    struct wlr_buffer *backdrop_buf;
    int backdrop_w;
    int backdrop_h;
    struct AgildoBlurPyramid pyramid;
    uint64_t last_backdrop_seq;
};

struct AgildoBlurSurface {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_surface *surface;
    struct wl_listener surface_destroy;
    struct wl_listener surface_unmap;
    struct wl_listener blur_node_destroy;
    bool blur_node_listener_active;
    struct wlr_scene_tree *blur_parent;
    struct wlr_scene_buffer *blur_node;
    struct wlr_buffer *blur_buf[2];
    int blur_buf_w;
    int blur_buf_h;
    int active_buf;
    int x;
    int y;
    int width;
    int height;
    int corner_radius;
    uint32_t strength;
    bool enabled;
    bool dirty;
    int last_layout_x;
    int last_layout_y;
    uint64_t last_rendered_seq;
};

struct AgildoTopbarReveal {
    enum AgildoTopbarRevealState state;
    struct AgildoOutput *output;
    struct AgildoLayerSurface *topbar;
    struct AgildoToplevel *pushed_toplevel;
    struct wl_event_source *dwell_timer;
    struct timespec anim_start;
    bool clock_started;
    int topbar_height;
    int top_margin;
    double start_offset;
    double offset_y;
    double target_offset;
    int duration_ms;
};

struct AgildoShellClient {
    struct wl_list link;
    struct AgildoServer *server;
    struct wl_resource *resource;
};

struct AgildoDockGeometry {
    bool valid;
    struct wlr_output *output;
    struct wlr_box layout_box;
    uint32_t edge;
    uint32_t mode;
};

struct AgildoSceneData {
    enum AgildoSceneNodeKind kind;
    void *ptr;
};

struct AgildoSavedWindowPos {
    char *app_id;
    int x;
    int y;
    int width;
    int height;
};

struct AgildoToplevel;
struct AgildoLayerSurface;
struct AgildoOpenAnim;
struct AgildoMorphAnim;

struct AgildoServer {
    struct wl_display *wl_display;
    struct wlr_backend *backend;
    struct wlr_session *session;
    struct wlr_renderer *renderer;
    struct wlr_allocator *allocator;
    struct wlr_linux_dmabuf_v1 *linux_dmabuf;
    struct wlr_scene *scene;
    struct wlr_scene_output_layout *scene_layout;
    struct wlr_scene_tree *bg_tree;
    struct wlr_scene_tree *layer_trees[AGILDO_LAYER_COUNT];
    struct wlr_scene_tree *windows_tree;
    struct wlr_scene_tree *anim_layer;
    struct wlr_scene_tree *popup_tree;

    struct wlr_xdg_shell *xdg_shell;
    struct wl_listener new_xdg_toplevel;
    struct wl_listener new_xdg_popup;
    struct wl_list toplevels;
    struct wl_list xdg_popups;
    struct wl_list open_anims;
    struct wl_list morph_anims;
    struct wl_list close_anims;
    struct AgildoToplevel *focused_toplevel;
    uint32_t next_toplevel_id;

    struct wlr_layer_shell_v1 *layer_shell;
    struct wl_listener new_layer_surface;
    struct AgildoLayerSurface *focused_layer;

    struct wlr_foreign_toplevel_manager_v1 *foreign_toplevel_manager;
    struct wl_listener client_created;

    struct wlr_xdg_activation_v1 *xdg_activation;
    struct wl_listener request_activate;

    struct wlr_xdg_decoration_manager_v1 *xdg_decoration_mgr;
    struct wl_listener new_toplevel_decoration;

    struct wlr_cursor_shape_manager_v1 *cursor_shape_mgr;
    struct wl_listener request_set_shape;

    struct wlr_xdg_output_manager_v1 *xdg_output_manager;
    struct wlr_output_manager_v1 *output_manager;
    struct wl_listener output_manager_apply;
    struct wl_listener output_manager_test;
    struct wl_listener output_layout_change;

    struct wl_global *agildo_shell_global;
    struct wl_list agildo_shell_resources;
    struct AgildoDockGeometry dock_geom;
    bool has_sent_occlusion;
    bool last_dock_occluded;
    bool last_active_maximized;
    bool last_active_fullscreen;
    bool has_sent_focused;
    uint32_t last_focused_id;
    uint32_t last_focused_pid;
    bool last_focused_maximized;
    bool last_focused_fullscreen;
    char *last_focused_app_id;
    char *last_focused_title;

    struct wlr_cursor *cursor;
    struct wlr_xcursor_manager *cursor_mgr;
    struct wl_listener cursor_motion;
    struct wl_listener cursor_motion_absolute;
    struct wl_listener cursor_button;
    struct wl_listener cursor_axis;
    struct wl_listener cursor_frame;

    struct wlr_seat *seat;
    struct wl_listener new_input;
    struct wl_listener request_cursor;
    struct wl_listener request_set_selection;
    struct wl_listener request_set_primary_selection;
    struct wl_list keyboards;

    enum AgildoCursorMode cursor_mode;
    struct AgildoToplevel *grabbed_toplevel;
    bool compositor_grab;
    bool grab_maximized_pending;
    double grab_start_x;
    double grab_start_y;
    double grab_x;
    double grab_y;
    struct wlr_box grab_geobox;
    uint32_t resize_edges;

    struct wlr_output_layout *output_layout;
    struct wl_list outputs;
    struct wl_listener new_output;

    struct wl_event_source *sigint_source;
    struct wl_event_source *sigterm_source;
    int control_fifo_fd;
    struct wl_event_source *control_fifo_source;

    char *xkb_layout;
    char *xkb_model;
    char *xkb_variant;
    char *xkb_options;
    int32_t repeat_rate;
    int32_t repeat_delay;
    float output_scale;
    char *compositor_config_path;
    bool has_saved_scale_percent;
    uint32_t saved_scale_percent;
    uint32_t current_scale_percent;
    uint32_t minimize_effect;

    int cascade_index;
    struct wlr_buffer *wallpaper_buffer;
    struct wlr_texture *wallpaper_blur_tex;
    struct AgildoBlurContext blur;
    struct wl_list blur_surfaces;
    uint64_t backdrop_dirty_seq;
    struct AgildoTopbarReveal topbar_reveal;
    struct AgildoSavedWindowPos *saved_positions;
    size_t saved_positions_count;
    size_t saved_positions_cap;
    char *positions_path;
    bool listeners_attached;
    bool destroying;
};

struct AgildoOutput {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_output *wlr_output;
    struct wlr_scene_rect *bg_rect;
    struct wlr_scene_buffer *bg_wallpaper;
    struct wlr_box usable_area;
    struct AgildoOutputBlur blur;
    struct wl_list layers[AGILDO_LAYER_COUNT];
    struct wl_listener frame;
    struct wl_listener request_state;
    struct wl_listener destroy;
};

struct AgildoLayerSurface {
    struct wl_list link;
    struct AgildoServer *server;
    struct AgildoOutput *output;
    struct wlr_layer_surface_v1 *layer_surface;
    struct wlr_scene_layer_surface_v1 *scene_layer;
    struct wlr_scene_tree *popups;
    struct AgildoSceneData scene_data;
    enum zwlr_layer_shell_v1_layer current_layer;
    bool mapped;

    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener commit;
    struct wl_listener destroy;
    struct wl_listener new_popup;
};

struct AgildoTrackedPopup {
    struct wl_list link;
    struct wlr_xdg_popup *xdg_popup;
};

struct AgildoLayerPopup {
    struct AgildoTrackedPopup track;
    struct AgildoServer *server;
    struct wlr_xdg_popup *xdg_popup;
    struct wl_listener commit;
    struct wl_listener destroy;
};

struct AgildoToplevel {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_xdg_toplevel *xdg_toplevel;
    struct wlr_scene_tree *scene_tree;
    struct wlr_scene_rect *backdrop;
    struct wlr_scene_tree *xdg_tree;
    struct AgildoSceneData scene_data;
    uint32_t id;
    bool mapped;
    bool maximized;
    bool fullscreen;
    bool minimized;
    bool has_saved_geometry;
    struct wlr_box saved_geometry;
    bool was_maximized_before_fullscreen;
    bool has_saved_fullscreen_geometry;
    struct wlr_box saved_fullscreen_geometry;
    bool has_minimize_target;
    struct wlr_box minimize_target_local;
    struct wlr_box minimize_target;
    enum AgildoAnimKind anim_kind;
    uint32_t anim_effect_mode;
    struct timespec anim_start;
    int anim_duration_ms;
    bool anim_clock_started;
    double anim_start_progress;
    double anim_last_progress;
    bool anim_horizontal;
    struct wlr_box anim_win_box;
    struct wlr_box anim_icon_box;
    int anim_restore_x;
    int anim_restore_y;
    struct wlr_scene_tree *anim_tree;
    struct wlr_buffer *anim_buffer;
    struct wlr_scene_buffer *anim_slices[AGILDO_GENIE_SLICES];
    struct wlr_scene_rect *anim_fallback_rect;
    uint8_t *thumb_pixels;
    uint32_t thumb_width;
    uint32_t thumb_height;
    uint32_t thumb_stride;
    uint64_t last_thumb_capture_ms;
    uint64_t last_min_frame_done_ms;
    int last_logged_width;
    int last_logged_height;
    bool has_restored_pos;
    bool needs_initial_center;
    bool applied_saved_size;
    bool pending_open_anim;
    uint64_t map_time_ms;
    struct AgildoOpenAnim *open_anim;
    struct AgildoMorphAnim *morph_anim;

    struct wlr_output *foreign_output;
    struct wlr_foreign_toplevel_handle_v1 *foreign_handle;
    struct wlr_xdg_toplevel_decoration_v1 *decoration;

    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener commit;
    struct wl_listener destroy;
    struct wl_listener request_move;
    struct wl_listener request_resize;
    struct wl_listener request_maximize;
    struct wl_listener request_fullscreen;
    struct wl_listener request_minimize;
    struct wl_listener set_title;
    struct wl_listener set_app_id;

    struct wl_listener foreign_request_activate;
    struct wl_listener foreign_request_minimize;
    struct wl_listener foreign_request_maximize;
    struct wl_listener foreign_request_fullscreen;
    struct wl_listener foreign_request_close;
    struct wl_listener foreign_set_rectangle;
};

struct AgildoClientWatch {
    struct wl_client *client;
    struct wl_listener resource_created;
    struct wl_listener client_destroy;
};

struct AgildoPopup {
    struct AgildoTrackedPopup track;
    struct AgildoServer *server;
    struct wlr_xdg_popup *xdg_popup;
    struct wl_listener commit;
    struct wl_listener destroy;
};

struct AgildoDecoration {
    struct wlr_xdg_toplevel_decoration_v1 *wlr_decoration;
    struct wl_listener request_mode;
    struct wl_listener destroy;
};

struct AgildoToplevelSnapshot {
    struct wlr_buffer *buffer;
    struct wlr_fbox src_box;
    enum wl_output_transform transform;
    int logical_width;
    int logical_height;
    int surface_count;
    bool is_composite;
    bool is_opaque;
};

enum AgildoMorphState {
    AGILDO_MORPH_WAITING_COMMIT = 0,
    AGILDO_MORPH_ANIMATING = 1,
};

struct AgildoOpenAnim {
    struct wl_list link;
    struct AgildoServer *server;
    struct AgildoToplevel *toplevel;
    struct wlr_scene_tree *tree;
    struct wlr_scene_buffer *scene_buf;
    struct wlr_scene_rect *fallback_rect;
    struct wlr_buffer *buffer;
    struct wlr_box target_box;
    struct timespec start_time;
    bool clock_started;
    int duration_ms;
};

struct AgildoMorphAnim {
    struct wl_list link;
    struct AgildoServer *server;
    struct AgildoToplevel *toplevel;
    enum AgildoMorphState state;
    bool is_maximize;
    uint32_t configure_serial;
    struct wlr_scene_tree *tree;
    struct wlr_scene_buffer *old_buf_node;
    struct wlr_scene_buffer *new_buf_node;
    struct wlr_buffer *old_buffer;
    struct wlr_buffer *new_buffer;
    struct wlr_box old_rect;
    struct wlr_box target_rect;
    struct wlr_box new_rect;
    uint64_t wait_start_ms;
    int wait_timeout_ms;
    struct timespec start_time;
    bool clock_started;
    int duration_ms;
};

struct AgildoCloseAnim {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_scene_tree *tree;
    struct wlr_scene_buffer *scene_buf;
    struct wlr_scene_rect *fallback_rect;
    struct wlr_buffer *buffer;
    struct wlr_box start_box;
    struct timespec start_time;
    bool clock_started;
    int duration_ms;
};

struct AgildoKeyboard {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_keyboard *wlr_keyboard;

    struct wl_listener modifiers;
    struct wl_listener key;
    struct wl_listener destroy;
};

struct AgildoBackend {
    struct AgildoServer server;
};

static void focus_toplevel(struct AgildoToplevel *toplevel);
static void arrange_layers(struct AgildoOutput *output);
static void update_output_manager_config(struct AgildoServer *server);
static void update_toplevel_backdrop(struct AgildoToplevel *toplevel);
static void update_dock_occlusion(struct AgildoServer *server);
static void broadcast_focused_toplevel(struct AgildoServer *server);
static bool clamp_toplevel_position_for_size(
    struct AgildoToplevel *toplevel,
    int vis_w,
    int vis_h,
    int *in_out_x,
    int *in_out_y,
    bool log_collision
);
static bool clamp_toplevel_position(
    struct AgildoToplevel *toplevel,
    int *in_out_x,
    int *in_out_y,
    bool log_collision
);
static void cancel_toplevel_animation(struct AgildoToplevel *toplevel);
static void cancel_toplevel_open_animation(struct AgildoToplevel *toplevel, bool show_live);
static void cancel_toplevel_morph_animation(struct AgildoToplevel *toplevel, bool show_live);
static bool capture_toplevel_snapshot(
    struct AgildoToplevel *toplevel,
    int max_dim,
    struct AgildoToplevelSnapshot *out
);
static uint64_t monotonic_ms_now(void);
static void capture_and_broadcast_toplevel_thumbnail(
    struct AgildoToplevel *toplevel,
    bool force
);
static bool has_agildo_shell_v2_client(struct AgildoServer *server);
static void send_toplevel_thumbnail_to_resource(
    struct AgildoToplevel *toplevel,
    struct wl_resource *resource
);
static void update_output_wallpaper(struct AgildoOutput *output);
static void broadcast_dismiss_popups(struct AgildoServer *server, uint32_t reason);
static void dismiss_xdg_popups_outside(
    struct AgildoServer *server,
    struct wlr_surface *clicked_surface
);
static void unfocus_desktop(struct AgildoServer *server);
static void save_toplevel_geometry(struct AgildoToplevel *toplevel);
static void save_all_toplevel_geometries(struct AgildoServer *server);
static void schedule_output_frames(struct AgildoServer *server);
static struct AgildoToplevel *toplevel_from_xdg_surface(struct wlr_xdg_surface *xdg_surface);
static void mark_backdrop_dirty(struct AgildoServer *server);
static void sync_topbar_reveal_state(struct AgildoServer *server);
static void apply_topbar_reveal_positions(struct AgildoServer *server);
static void reset_topbar_reveal(struct AgildoServer *server, const char *reason);
static struct AgildoToplevel *find_maximized_dodge_toplevel(
    struct AgildoServer *server,
    struct AgildoOutput **out_output,
    struct AgildoLayerSurface **out_topbar
);
static void update_output_blur_regions(struct AgildoOutput *output);
static void destroy_output_blur_resources(struct AgildoOutput *output);
static void destroy_all_blur_surfaces(struct AgildoServer *server);
static void detach_blur_node_for_surface(
    struct AgildoServer *server,
    struct wlr_surface *surface
);
static void clamp_fbox_to_dims(
    struct wlr_fbox *box,
    double max_w,
    double max_h
);
static const struct AgildoSavedWindowPos *find_saved_position(
    struct AgildoServer *server,
    const char *app_id
);

static struct AgildoOutput *get_primary_output(struct AgildoServer *server) {
    struct wlr_output *wlr_output =
        wlr_output_layout_output_at(server->output_layout, server->cursor->x, server->cursor->y);
    if (wlr_output == NULL) {
        wlr_output = wlr_output_layout_get_center_output(server->output_layout);
    }
    if (wlr_output != NULL && wlr_output->data != NULL) {
        return (struct AgildoOutput *)wlr_output->data;
    }
    if (!wl_list_empty(&server->outputs)) {
        struct AgildoOutput *first =
            wl_container_of(server->outputs.next, first, link);
        return first;
    }
    return NULL;
}

static bool get_toplevel_visible_box(
    struct AgildoToplevel *toplevel,
    struct wlr_box *out_vis
) {
    if (toplevel == NULL || out_vis == NULL || toplevel->scene_tree == NULL ||
        toplevel->xdg_toplevel == NULL || toplevel->xdg_toplevel->base == NULL) {
        return false;
    }
    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int vis_w = geo.width > 0 ? geo.width : 100;
    int vis_h = geo.height > 0 ? geo.height : 100;
    /* wlroots 0.20 wlr_scene_xdg_surface_create() already translates the
     * internal subsurface tree by (-geo.x, -geo.y), so scene_tree->node.(x,y)
     * is the exact layout origin of the visible xdg_surface geometry. */
    *out_vis = (struct wlr_box){
        .x = toplevel->scene_tree->node.x,
        .y = toplevel->scene_tree->node.y,
        .width = vis_w,
        .height = vis_h,
    };
    return true;
}

static int get_effective_dock_top(struct AgildoServer *server, int fallback_bottom) {
    if (server != NULL && server->dock_geom.valid &&
        server->dock_geom.edge == AGILDO_SHELL_V1_EDGE_BOTTOM) {
        return server->dock_geom.layout_box.y;
    }
    return fallback_bottom;
}

static struct AgildoOutput *get_toplevel_output(struct AgildoToplevel *toplevel) {
    struct wlr_box vis = {0};
    if (!get_toplevel_visible_box(toplevel, &vis)) {
        return NULL;
    }

    struct AgildoServer *server = toplevel->server;
    double cx = vis.x + vis.width * 0.5;
    double cy = vis.y + vis.height * 0.5;

    struct wlr_output *output = NULL;
    if (server->output_layout != NULL) {
        output = wlr_output_layout_output_at(server->output_layout, cx, cy);
        if (output == NULL) {
            output = wlr_output_layout_get_center_output(server->output_layout);
        }
    }
    if (output != NULL && output->data != NULL) {
        return (struct AgildoOutput *)output->data;
    }
    return get_primary_output(server);
}

static bool get_output_full_box(struct AgildoOutput *output, struct wlr_box *out_box) {
    if (output == NULL || output->wlr_output == NULL || output->server == NULL ||
        out_box == NULL) {
        return false;
    }
    if (output->server->output_layout != NULL) {
        wlr_output_layout_get_box(output->server->output_layout, output->wlr_output, out_box);
    } else {
        *out_box = (struct wlr_box){0};
    }
    if (out_box->width <= 0 || out_box->height <= 0) {
        wlr_output_effective_resolution(
            output->wlr_output, &out_box->width, &out_box->height
        );
    }
    return out_box->width > 0 && out_box->height > 0;
}

static bool get_output_work_area(
    struct AgildoOutput *output,
    struct wlr_box *out_work,
    struct wlr_box *out_full
) {
    if (output == NULL) {
        return false;
    }

    struct wlr_box full = {0};
    if (!get_output_full_box(output, &full)) {
        return false;
    }

    struct wlr_box work = full;
    if (output->usable_area.width > 0 && output->usable_area.height > 0) {
        work = output->usable_area;
    }

    struct AgildoServer *server = output->server;
    if (server != NULL &&
        server->dock_geom.valid &&
        server->dock_geom.mode == AGILDO_SHELL_V1_DOCK_MODE_FIXED &&
        (server->dock_geom.output == NULL ||
         server->dock_geom.output == output->wlr_output)) {
        const struct wlr_box *dock = &server->dock_geom.layout_box;
        switch (server->dock_geom.edge) {
        case AGILDO_SHELL_V1_EDGE_BOTTOM: {
            int new_bottom = dock->y;
            if (new_bottom < work.y + work.height && new_bottom - work.y >= 120) {
                work.height = new_bottom - work.y;
            }
            break;
        }
        case AGILDO_SHELL_V1_EDGE_TOP: {
            int new_top = dock->y + dock->height;
            int work_bottom = work.y + work.height;
            if (new_top > work.y && work_bottom - new_top >= 120) {
                work.y = new_top;
                work.height = work_bottom - new_top;
            }
            break;
        }
        case AGILDO_SHELL_V1_EDGE_LEFT: {
            int new_left = dock->x + dock->width;
            int work_right = work.x + work.width;
            if (new_left > work.x && work_right - new_left >= 200) {
                work.x = new_left;
                work.width = work_right - new_left;
            }
            break;
        }
        case AGILDO_SHELL_V1_EDGE_RIGHT: {
            int new_right = dock->x;
            if (new_right < work.x + work.width && new_right - work.x >= 200) {
                work.width = new_right - work.x;
            }
            break;
        }
        default:
            break;
        }
    }

    if (out_work != NULL) {
        *out_work = work;
    }
    if (out_full != NULL) {
        *out_full = full;
    }
    return work.width > 0 && work.height > 0;
}

static bool get_toplevel_work_area(
    struct AgildoToplevel *toplevel,
    struct wlr_box *out_work,
    struct wlr_box *out_full
) {
    if (toplevel == NULL || toplevel->server == NULL) {
        return false;
    }
    struct AgildoOutput *output = get_toplevel_output(toplevel);
    if (output == NULL) {
        return false;
    }
    return get_output_work_area(output, out_work, out_full);
}

static bool clamp_toplevel_position_for_size(
    struct AgildoToplevel *toplevel,
    int vis_w_arg,
    int vis_h_arg,
    int *in_out_x,
    int *in_out_y,
    bool log_collision
) {
    if (toplevel == NULL || in_out_x == NULL || in_out_y == NULL || toplevel->fullscreen) {
        return false;
    }

    struct wlr_box work = {0};
    struct wlr_box full = {0};
    if (!get_toplevel_work_area(toplevel, &work, &full)) {
        return false;
    }

    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int vis_w = vis_w_arg > 0 ? vis_w_arg : (geo.width > 0 ? geo.width : 100);
    int vis_h = vis_h_arg > 0 ? vis_h_arg : (geo.height > 0 ? geo.height : 100);

    int orig_x = *in_out_x;
    int orig_y = *in_out_y;
    int x = orig_x;
    int y = orig_y;

    int work_right = work.x + work.width;
    int work_bottom = work.y + work.height;
    int full_right = full.x + full.width;
    int full_bottom = full.y + full.height;

    if (y < work.y) {
        y = work.y;
    }
    if (work_bottom < full_bottom) {
        if (vis_h <= work.height) {
            if (y + vis_h > work_bottom) {
                y = work_bottom - vis_h;
            }
        } else if (y > work.y) {
            y = work.y;
        }
    }

    if (work.x > full.x && x < work.x) {
        x = work.x;
    }
    if (work_right < full_right) {
        if (vis_w <= work.width) {
            if (x + vis_w > work_right) {
                x = work_right - vis_w;
            }
        } else if (x > work.x) {
            x = work.x;
        }
    }

    bool changed = (x != orig_x || y != orig_y);
    if (changed) {
        *in_out_x = x;
        *in_out_y = y;
        if (log_collision) {
            const char *app_id = (toplevel->xdg_toplevel != NULL &&
                toplevel->xdg_toplevel->app_id != NULL)
                ? toplevel->xdg_toplevel->app_id
                : "";
            struct wlr_surface *surf = toplevel->xdg_toplevel->base->surface;
            int sw = surf != NULL ? surf->current.width : 0;
            int sh = surf != NULL ? surf->current.height : 0;
            int dock_top = get_effective_dock_top(toplevel->server, work_bottom);
            wlr_log(
                WLR_DEBUG,
                "[agildo:collision] id=%u clamped=(%d,%d)->(%d,%d) app_id='%s' node=(%d,%d) geo=(%d,%d %dx%d) surf=(%dx%d) dock_top=%d work=(%d,%d %dx%d)",
                toplevel->id,
                orig_x,
                orig_y,
                x,
                y,
                app_id,
                x,
                y,
                geo.x,
                geo.y,
                geo.width,
                geo.height,
                sw,
                sh,
                dock_top,
                work.x,
                work.y,
                work.width,
                work.height
            );
        }
    }
    return changed;
}

static bool clamp_toplevel_position(
    struct AgildoToplevel *toplevel,
    int *in_out_x,
    int *in_out_y,
    bool log_collision
) {
    return clamp_toplevel_position_for_size(
        toplevel, 0, 0, in_out_x, in_out_y, log_collision
    );
}

static bool boxes_intersect(const struct wlr_box *a, const struct wlr_box *b) {
    return a->width > 0 && a->height > 0 &&
        b->width > 0 && b->height > 0 &&
        a->x < b->x + b->width &&
        a->x + a->width > b->x &&
        a->y < b->y + b->height &&
        a->y + a->height > b->y;
}

static bool get_toplevel_layout_box(struct AgildoToplevel *t, struct wlr_box *out) {
    if (t == NULL || !t->mapped || t->minimized ||
        t->anim_kind == AGILDO_ANIM_MINIMIZING) {
        return false;
    }
    if (!get_toplevel_visible_box(t, out)) {
        return false;
    }
    if (t->anim_kind == AGILDO_ANIM_RESTORING) {
        out->x = t->anim_restore_x;
        out->y = t->anim_restore_y;
    }
    return true;
}

static void send_dock_occlusion_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    agildo_shell_v1_send_dock_occlusion_changed(
        resource,
        server->last_dock_occluded ? 1u : 0u,
        server->last_active_maximized ? 1u : 0u,
        server->last_active_fullscreen ? 1u : 0u
    );
}

static void send_focused_toplevel_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
) {
    agildo_shell_v1_send_focused_toplevel_changed(
        resource,
        server->last_focused_id,
        server->last_focused_app_id ? server->last_focused_app_id : "",
        server->last_focused_title ? server->last_focused_title : "",
        server->last_focused_pid,
        server->last_focused_maximized ? 1u : 0u,
        server->last_focused_fullscreen ? 1u : 0u
    );
}

static void compute_dock_occlusion_state(
    struct AgildoServer *server,
    bool *out_occluded,
    bool *out_active_maximized,
    bool *out_active_fullscreen
) {
    bool any_fullscreen = false;
    bool any_maximized = false;
    bool any_intersects_dock = false;
    bool any_max_intersects_dock = false;

    const struct wlr_box *dock = &server->dock_geom.layout_box;
    bool has_dock = server->dock_geom.valid;

    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        struct wlr_box win_box = {0};
        if (!get_toplevel_layout_box(t, &win_box)) {
            continue;
        }
        if (t->fullscreen) {
            any_fullscreen = true;
            any_maximized = true;
        } else if (t->maximized) {
            any_maximized = true;
        }
        if (has_dock && boxes_intersect(&win_box, dock)) {
            any_intersects_dock = true;
            if (t->maximized || t->fullscreen) {
                any_max_intersects_dock = true;
            }
        }
    }

    bool active_max = false;
    struct AgildoToplevel *focused = server->focused_toplevel;
    if (focused != NULL && focused->mapped && !focused->minimized) {
        active_max = focused->maximized || focused->fullscreen;
    } else {
        active_max = any_maximized;
    }

    bool occluded = false;
    if (any_fullscreen) {
        occluded = true;
    } else if (has_dock) {
        switch (server->dock_geom.mode) {
        case AGILDO_SHELL_V1_DOCK_MODE_DODGE_MAXIMIZED:
            occluded = active_max || any_max_intersects_dock;
            break;
        case AGILDO_SHELL_V1_DOCK_MODE_DODGE_ACTIVE: {
            struct wlr_box focus_box = {0};
            if (focused != NULL && get_toplevel_layout_box(focused, &focus_box)) {
                occluded = boxes_intersect(&focus_box, dock);
            } else {
                occluded = any_intersects_dock;
            }
            break;
        }
        case AGILDO_SHELL_V1_DOCK_MODE_FIXED:
        case AGILDO_SHELL_V1_DOCK_MODE_AUTO_HIDE:
        default:
            occluded = any_intersects_dock;
            break;
        }
    }

    *out_occluded = occluded;
    *out_active_maximized = active_max;
    *out_active_fullscreen = any_fullscreen;
}

static void update_dock_occlusion(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }

    bool occluded = false;
    bool active_max = false;
    bool active_full = false;
    compute_dock_occlusion_state(server, &occluded, &active_max, &active_full);

    if (server->has_sent_occlusion &&
        server->last_dock_occluded == occluded &&
        server->last_active_maximized == active_max &&
        server->last_active_fullscreen == active_full) {
        return;
    }

    server->has_sent_occlusion = true;
    server->last_dock_occluded = occluded;
    server->last_active_maximized = active_max;
    server->last_active_fullscreen = active_full;

    wlr_log(
        WLR_DEBUG,
        "[agildo:occlusion] occluded=%d max=%d full=%d",
        occluded ? 1 : 0,
        active_max ? 1 : 0,
        active_full ? 1 : 0
    );

    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        send_dock_occlusion_to_resource(server, client->resource);
    }
}

static void broadcast_focused_toplevel(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }

    uint32_t id = 0;
    const char *app_id = "";
    const char *title = "";
    uint32_t pid = 0;
    bool maximized = false;
    bool fullscreen = false;

    struct AgildoToplevel *focused = server->focused_toplevel;
    if (focused != NULL && focused->mapped && !focused->minimized &&
        server->focused_layer == NULL) {
        id = focused->id;
        app_id = focused->xdg_toplevel->app_id ? focused->xdg_toplevel->app_id : "";
        title = focused->xdg_toplevel->title ? focused->xdg_toplevel->title : "";
        maximized = focused->maximized;
        fullscreen = focused->fullscreen;
        if (focused->xdg_toplevel->resource != NULL) {
            pid_t cpid = 0;
            wl_client_get_credentials(
                wl_resource_get_client(focused->xdg_toplevel->resource),
                &cpid,
                NULL,
                NULL
            );
            if (cpid > 0) {
                pid = (uint32_t)cpid;
            }
        }
    }

    const char *prev_app = server->last_focused_app_id ? server->last_focused_app_id : "";
    const char *prev_title = server->last_focused_title ? server->last_focused_title : "";
    if (server->has_sent_focused &&
        server->last_focused_id == id &&
        server->last_focused_pid == pid &&
        server->last_focused_maximized == maximized &&
        server->last_focused_fullscreen == fullscreen &&
        strcmp(prev_app, app_id) == 0 &&
        strcmp(prev_title, title) == 0) {
        return;
    }

    server->has_sent_focused = true;
    server->last_focused_id = id;
    server->last_focused_pid = pid;
    server->last_focused_maximized = maximized;
    server->last_focused_fullscreen = fullscreen;
    free(server->last_focused_app_id);
    server->last_focused_app_id = strdup(app_id);
    free(server->last_focused_title);
    server->last_focused_title = strdup(title);

    wlr_log(
        WLR_DEBUG,
        "[agildo:shell] focused id=%u pid=%u app_id='%s' max=%d full=%d",
        id,
        pid,
        app_id,
        maximized ? 1 : 0,
        fullscreen ? 1 : 0
    );

    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        send_focused_toplevel_to_resource(server, client->resource);
    }
}

static void broadcast_dismiss_popups(struct AgildoServer *server, uint32_t reason) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        if (wl_resource_get_version(client->resource) >= 3) {
            agildo_shell_v1_send_dismiss_popups(client->resource, reason);
        }
    }
}

static bool surface_is_in_popup_subtree(
    struct wlr_xdg_popup *popup,
    struct wlr_surface *target
) {
    if (popup == NULL || popup->base == NULL || target == NULL) {
        return false;
    }
    struct wlr_surface *cur = wlr_surface_get_root_surface(target);
    while (cur != NULL) {
        if (cur == popup->base->surface) {
            return true;
        }
        struct wlr_xdg_popup *p = wlr_xdg_popup_try_from_wlr_surface(cur);
        if (p == NULL) {
            break;
        }
        cur = p->parent != NULL ? wlr_surface_get_root_surface(p->parent) : NULL;
    }
    return false;
}

static void dismiss_xdg_popups_outside(
    struct AgildoServer *server,
    struct wlr_surface *clicked_surface
) {
    if (server == NULL || server->destroying) {
        return;
    }
    for (;;) {
        struct wlr_xdg_popup *victim = NULL;
        struct AgildoTrackedPopup *track = NULL;
        wl_list_for_each(track, &server->xdg_popups, link) {
            if (track->xdg_popup != NULL &&
                !surface_is_in_popup_subtree(track->xdg_popup, clicked_surface)) {
                victim = track->xdg_popup;
                break;
            }
        }
        if (victim == NULL) {
            break;
        }
        wlr_xdg_popup_destroy(victim);
    }
}

static void unfocus_desktop(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }

    dismiss_xdg_popups_outside(server, NULL);
    server->focused_layer = NULL;

    if (server->focused_toplevel != NULL) {
        struct AgildoToplevel *prev = server->focused_toplevel;
        wlr_xdg_toplevel_set_activated(prev->xdg_toplevel, false);
        if (prev->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(prev->foreign_handle, false);
        }
        server->focused_toplevel = NULL;
    }

    if (server->seat != NULL) {
        wlr_seat_keyboard_clear_focus(server->seat);
    }

    broadcast_dismiss_popups(server, 1);
    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
    wlr_log(WLR_DEBUG, "[agildo:desktop_click] foco limpo e popups fechados");
}

static char *resolve_positions_file_path(void) {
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

static void free_saved_positions(struct AgildoServer *server) {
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

static const struct AgildoSavedWindowPos *find_saved_position(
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

static bool upsert_saved_position(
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

static void load_window_positions(struct AgildoServer *server) {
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

static void write_window_positions_file(struct AgildoServer *server) {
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

static char *resolve_compositor_config_path(void) {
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

static uint32_t clamp_scale_percent_u32(uint32_t pct) {
    if (pct < 100u) return 100u;
    if (pct > 300u) return 300u;
    return pct;
}

static void load_compositor_config(struct AgildoServer *server) {
    if (server == NULL || server->compositor_config_path == NULL) {
        return;
    }
    FILE *fp = fopen(server->compositor_config_path, "rb");
    if (fp == NULL) {
        return;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return;
    }
    long sz = ftell(fp);
    if (sz <= 0 || sz > 65536) {
        fclose(fp);
        return;
    }
    rewind(fp);
    char *buf = malloc((size_t)sz + 1u);
    if (buf == NULL) {
        fclose(fp);
        return;
    }
    size_t nread = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[nread] = '\0';

    const char *p = skip_json_ws(buf);
    if (*p == '{') {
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
            if (strcmp(key, "scale_percent") == 0 && val >= 100 && val <= 300) {
                server->has_saved_scale_percent = true;
                server->saved_scale_percent = (uint32_t)val;
            } else if (strcmp(key, "minimize_effect") == 0) {
                server->minimize_effect =
                    (val == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) ? 1u : 0u;
            }
        }
    }
    free(buf);
    wlr_log(
        WLR_DEBUG,
        "[agildo:config] loaded '%s' saved_scale=%u (has=%d) minimize_effect=%u",
        server->compositor_config_path,
        server->saved_scale_percent,
        server->has_saved_scale_percent ? 1 : 0,
        server->minimize_effect
    );
}

static void write_compositor_config(struct AgildoServer *server) {
    if (server == NULL || server->compositor_config_path == NULL) {
        return;
    }
    if (!ensure_parent_dirs(server->compositor_config_path)) {
        return;
    }
    size_t path_len = strlen(server->compositor_config_path);
    char *tmp_path = malloc(path_len + 8u);
    if (tmp_path == NULL) {
        return;
    }
    snprintf(tmp_path, path_len + 8u, "%s.tmp", server->compositor_config_path);

    FILE *fp = fopen(tmp_path, "wb");
    if (fp == NULL) {
        free(tmp_path);
        return;
    }
    uint32_t pct = clamp_scale_percent_u32(server->current_scale_percent);
    uint32_t eff = (server->minimize_effect == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) ? 1u : 0u;
    fprintf(fp, "{\n  \"scale_percent\": %u,\n  \"minimize_effect\": %u\n}\n", pct, eff);
    fflush(fp);
    fclose(fp);
    if (rename(tmp_path, server->compositor_config_path) != 0) {
        unlink(tmp_path);
    }
    free(tmp_path);
}

static bool record_toplevel_geometry(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL ||
        !toplevel->mapped || toplevel->maximized || toplevel->fullscreen ||
        toplevel->minimized || toplevel->anim_kind != AGILDO_ANIM_NONE) {
        return false;
    }
    const char *app_id = toplevel->xdg_toplevel->app_id;
    if (app_id == NULL || app_id[0] == '\0') {
        return false;
    }
    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    if (geo.width < 100 || geo.height < 100) {
        return false;
    }
    return upsert_saved_position(
        toplevel->server,
        app_id,
        toplevel->scene_tree->node.x,
        toplevel->scene_tree->node.y,
        geo.width,
        geo.height
    );
}

static void save_toplevel_geometry(struct AgildoToplevel *toplevel) {
    if (record_toplevel_geometry(toplevel)) {
        write_window_positions_file(toplevel->server);
    }
}

static void save_all_toplevel_geometries(struct AgildoServer *server) {
    if (server == NULL || server->positions_path == NULL) {
        return;
    }
    bool any = false;
    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        if (record_toplevel_geometry(t)) {
            any = true;
        }
    }
    if (any) {
        write_window_positions_file(server);
    }
}

static void reposition_visible_toplevels_for_work_area(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }

    struct AgildoToplevel *toplevel = NULL;
    wl_list_for_each(toplevel, &server->toplevels, link) {
        if (!toplevel->mapped || toplevel->minimized || toplevel->fullscreen ||
            toplevel->anim_kind != AGILDO_ANIM_NONE) {
            continue;
        }
        if (toplevel->maximized) {
            struct wlr_box work = {0};
            if (get_toplevel_work_area(toplevel, &work, NULL)) {
                wlr_scene_node_set_position(
                    &toplevel->scene_tree->node, work.x, work.y
                );
                wlr_xdg_toplevel_set_size(
                    toplevel->xdg_toplevel, work.width, work.height
                );
            }
        } else if (toplevel->morph_anim == NULL) {
            struct wlr_box work = {0};
            struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
            if (get_toplevel_work_area(toplevel, &work, NULL)) {
                int cw = geo.width;
                int ch = geo.height;
                bool shrink = false;
                if (work.width >= 100 && cw > work.width) {
                    cw = work.width;
                    shrink = true;
                }
                if (work.height >= 100 && ch > work.height) {
                    ch = work.height;
                    shrink = true;
                }
                if (shrink && toplevel->xdg_toplevel != NULL) {
                    wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, cw, ch);
                }
            }
            int nx = toplevel->scene_tree->node.x;
            int ny = toplevel->scene_tree->node.y;
            if (clamp_toplevel_position(toplevel, &nx, &ny, false)) {
                wlr_scene_node_set_position(&toplevel->scene_tree->node, nx, ny);
            }
        }
    }
}

static void keyboard_send_enter_surface(
    struct AgildoServer *server,
    struct wlr_surface *surface
) {
    struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
    if (keyboard != NULL) {
        wlr_seat_keyboard_notify_enter(
            server->seat,
            surface,
            keyboard->keycodes,
            keyboard->num_keycodes,
            &keyboard->modifiers
        );
    }
}

static void focus_layer_surface(struct AgildoLayerSurface *layer) {
    if (layer == NULL || layer->server == NULL ||
        layer->server->destroying || !layer->mapped) {
        return;
    }

    struct AgildoServer *server = layer->server;
    if (layer->layer_surface->current.keyboard_interactive ==
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
        return;
    }

    if (server->focused_toplevel != NULL) {
        wlr_xdg_toplevel_set_activated(server->focused_toplevel->xdg_toplevel, false);
        if (server->focused_toplevel->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(
                server->focused_toplevel->foreign_handle, false
            );
        }
    }

    server->focused_layer = layer;
    keyboard_send_enter_surface(server, layer->layer_surface->surface);
    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
    wlr_log(
        WLR_DEBUG,
        "[agildo:layer_focus] namespace='%s' layer=%u interactivity=%u",
        layer->layer_surface->namespace ? layer->layer_surface->namespace : "",
        layer->current_layer,
        layer->layer_surface->current.keyboard_interactive
    );
}

static struct AgildoToplevel *find_next_visible_toplevel(
    struct AgildoServer *server,
    struct AgildoToplevel *exclude
) {
    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        if (t != exclude && t->mapped && !t->minimized) {
            return t;
        }
    }
    return NULL;
}

static void clear_layer_focus(struct AgildoServer *server) {
    if (server->focused_layer == NULL) {
        return;
    }

    server->focused_layer = NULL;
    if (server->destroying) {
        return;
    }

    struct AgildoToplevel *target = server->focused_toplevel;
    if (target == NULL || !target->mapped || target->minimized) {
        target = find_next_visible_toplevel(server, NULL);
    }

    if (target != NULL) {
        wlr_xdg_toplevel_set_activated(target->xdg_toplevel, true);
        if (target->foreign_handle != NULL) {
            wlr_foreign_toplevel_handle_v1_set_activated(target->foreign_handle, true);
        }
        server->focused_toplevel = target;
        keyboard_send_enter_surface(server, target->xdg_toplevel->base->surface);
    } else {
        wlr_seat_keyboard_clear_focus(server->seat);
    }
    update_dock_occlusion(server);
    broadcast_focused_toplevel(server);
}

static struct AgildoLayerSurface *find_exclusive_layer(struct AgildoServer *server) {
    static const enum zwlr_layer_shell_v1_layer check_layers[2] = {
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP,
    };

    struct AgildoOutput *output = NULL;
    wl_list_for_each(output, &server->outputs, link) {
        for (size_t i = 0; i < 2; ++i) {
            struct AgildoLayerSurface *layer = NULL;
            wl_list_for_each(layer, &output->layers[check_layers[i]], link) {
                if (layer->mapped &&
                    layer->layer_surface->current.keyboard_interactive ==
                        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
                    return layer;
                }
            }
        }
    }
    return NULL;
}

static void update_exclusive_layer_focus(struct AgildoServer *server) {
    if (server->destroying) {
        return;
    }

    struct AgildoLayerSurface *exclusive = find_exclusive_layer(server);
    if (exclusive != NULL) {
        if (server->focused_layer != exclusive) {
            focus_layer_surface(exclusive);
        }
        return;
    }

    if (server->focused_layer != NULL &&
        (!server->focused_layer->mapped ||
         server->focused_layer->layer_surface->current.keyboard_interactive ==
             ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE ||
         server->focused_layer->layer_surface->current.keyboard_interactive ==
             ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE)) {
        clear_layer_focus(server);
    }
}

static void set_toplevel_maximized(struct AgildoToplevel *toplevel, bool maximize) {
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

    if (!maximize && toplevel->server->topbar_reveal.pushed_toplevel == toplevel) {
        reset_topbar_reveal(toplevel->server, "unmaximize");
    }

    struct wlr_box usable_box = {0};
    if (!get_toplevel_work_area(toplevel, &usable_box, NULL)) {
        if (maximize) {
            wlr_xdg_surface_schedule_configure(xdg_surface);
            return;
        }
    }

    struct AgildoMorphAnim *morph = NULL;
    if (toplevel->mapped && !toplevel->minimized &&
        toplevel->anim_kind == AGILDO_ANIM_NONE &&
        toplevel->server->windows_tree != NULL &&
        toplevel->scene_tree != NULL) {
        struct wlr_box old_geo = xdg_surface->geometry;
        int old_w = old_geo.width;
        int old_h = old_geo.height;
        if ((old_w <= 0 || old_h <= 0) && xdg_surface->surface != NULL) {
            old_w = xdg_surface->surface->current.width;
            old_h = xdg_surface->surface->current.height;
            old_geo.x = 0;
            old_geo.y = 0;
        }
        if (old_w >= 16 && old_h >= 16) {
            struct AgildoToplevelSnapshot old_snap = {0};
            if (capture_toplevel_snapshot(toplevel, 2048, &old_snap) &&
                old_snap.buffer != NULL) {
                morph = calloc(1, sizeof(*morph));
                if (morph != NULL) {
                    morph->server = toplevel->server;
                    morph->toplevel = toplevel;
                    morph->state = AGILDO_MORPH_WAITING_COMMIT;
                    morph->is_maximize = maximize;
                    morph->wait_timeout_ms = 120;
                    morph->duration_ms = 160;
                    morph->old_rect = (struct wlr_box){
                        .x = toplevel->scene_tree->node.x + old_geo.x,
                        .y = toplevel->scene_tree->node.y + old_geo.y,
                        .width = old_w,
                        .height = old_h,
                    };
                    morph->tree = wlr_scene_tree_create(toplevel->server->windows_tree);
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
        morph->configure_serial = size_serial;
        morph->target_rect = target_rect;
        morph->wait_start_ms = monotonic_ms_now();
        wl_list_insert(&toplevel->server->morph_anims, &morph->link);
        toplevel->morph_anim = morph;
        wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
        schedule_output_frames(toplevel->server);
    }

    update_dock_occlusion(toplevel->server);
    broadcast_focused_toplevel(toplevel->server);
    mark_backdrop_dirty(toplevel->server);
    sync_topbar_reveal_state(toplevel->server);
}

static void set_toplevel_fullscreen(struct AgildoToplevel *toplevel, bool fullscreen) {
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

        struct wlr_box geo = xdg_surface->geometry;
        int cur_w = geo.width > 0 ? geo.width : 800;
        int cur_h = geo.height > 0 ? geo.height : 600;
        toplevel->was_maximized_before_fullscreen = toplevel->maximized;
        toplevel->saved_fullscreen_geometry = (struct wlr_box){
            .x = toplevel->scene_tree->node.x,
            .y = toplevel->scene_tree->node.y,
            .width = cur_w,
            .height = cur_h,
        };
        toplevel->has_saved_fullscreen_geometry = true;
        toplevel->fullscreen = true;

        wlr_scene_node_set_position(&toplevel->scene_tree->node, full_box.x, full_box.y);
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
                wlr_scene_node_set_position(&toplevel->scene_tree->node, work.x, work.y);
                wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, work.width, work.height);
            }
        } else {
            int rx = 40;
            int ry = 40;
            int rw = 0;
            int rh = 0;
            if (toplevel->has_saved_fullscreen_geometry) {
                rx = toplevel->saved_fullscreen_geometry.x;
                ry = toplevel->saved_fullscreen_geometry.y;
                rw = toplevel->saved_fullscreen_geometry.width;
                rh = toplevel->saved_fullscreen_geometry.height;
            }
            clamp_toplevel_position(toplevel, &rx, &ry, false);
            wlr_scene_node_set_position(&toplevel->scene_tree->node, rx, ry);
            wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, rw, rh);
        }

        wlr_log(WLR_DEBUG, "[agildo:fullscreen] id=%u fullscreen=0", toplevel->id);
    }

    update_dock_occlusion(toplevel->server);
    broadcast_focused_toplevel(toplevel->server);
    mark_backdrop_dirty(toplevel->server);
    sync_topbar_reveal_state(toplevel->server);
}

static void focus_toplevel(struct AgildoToplevel *toplevel) {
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

static void reset_cursor_mode(struct AgildoServer *server) {
    server->cursor_mode = AGILDO_CURSOR_PASSTHROUGH;
    server->grabbed_toplevel = NULL;
    server->compositor_grab = false;
    server->grab_maximized_pending = false;
    server->resize_edges = 0;
}

static void clamp_fbox_to_dims(
    struct wlr_fbox *box,
    double max_w,
    double max_h
) {
    if (box == NULL) {
        return;
    }
    if (max_w <= 0.0 || max_h <= 0.0) {
        box->x = 0.0;
        box->y = 0.0;
        box->width = 0.0;
        box->height = 0.0;
        return;
    }
    if (box->x < 0.0) {
        box->width += box->x;
        box->x = 0.0;
    }
    if (box->y < 0.0) {
        box->height += box->y;
        box->y = 0.0;
    }
    if (box->x > max_w) {
        box->x = max_w;
    }
    if (box->y > max_h) {
        box->y = max_h;
    }
    if (box->width < 0.0) {
        box->width = 0.0;
    }
    if (box->height < 0.0) {
        box->height = 0.0;
    }
    if (box->x + box->width > max_w) {
        box->width = max_w - box->x;
    }
    if (box->y + box->height > max_h) {
        box->height = max_h - box->y;
    }
    if (box->width < 0.0) {
        box->width = 0.0;
    }
    if (box->height < 0.0) {
        box->height = 0.0;
    }
    int ix = (int)floor(box->x);
    int iy = (int)floor(box->y);
    int ex = (int)ceil(box->x + box->width);
    int ey = (int)ceil(box->y + box->height);
    if (ex > (int)max_w) {
        box->width = (double)((int)max_w - ix);
        if (box->width < 0.0) {
            box->width = 0.0;
        }
    }
    if (ey > (int)max_h) {
        box->height = (double)((int)max_h - iy);
        if (box->height < 0.0) {
            box->height = 0.0;
        }
    }
}

static double agildo_clamp01(double v) {
    if (v < 0.0) {
        return 0.0;
    }
    if (v > 1.0) {
        return 1.0;
    }
    return v;
}

static double agildo_smoothstep(double t) {
    t = agildo_clamp01(t);
    return t * t * (3.0 - 2.0 * t);
}

static void cancel_toplevel_animation(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL) {
        return;
    }

    if (toplevel->anim_tree != NULL) {
        if (toplevel->server != NULL &&
            toplevel->server->scene != NULL &&
            !toplevel->server->destroying) {
            wlr_scene_node_destroy(&toplevel->anim_tree->node);
        }
        toplevel->anim_tree = NULL;
        toplevel->anim_fallback_rect = NULL;
        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            toplevel->anim_slices[i] = NULL;
        }
    }
    if (toplevel->anim_buffer != NULL) {
        wlr_buffer_unlock(toplevel->anim_buffer);
        toplevel->anim_buffer = NULL;
    }
    toplevel->anim_kind = AGILDO_ANIM_NONE;
    toplevel->anim_clock_started = false;
    toplevel->anim_start_progress = 0.0;
    toplevel->anim_last_progress = 0.0;
}

struct AgildoBestSurfaceCtx {
    struct wlr_surface *root_surface;
    struct wlr_surface *best_surface;
    int best_tier;
    uint64_t best_area;
};

static void pick_best_buffered_surface_fallback(
    struct wlr_surface *surface,
    int sx,
    int sy,
    void *data
) {
    (void)sx;
    (void)sy;
    struct AgildoBestSurfaceCtx *ctx = data;
    if (surface == NULL || surface->buffer == NULL) {
        return;
    }
    int bw = surface->buffer->base.width;
    int bh = surface->buffer->base.height;
    if (bw <= 0 || bh <= 0 || (bw <= 1 && bh <= 1)) {
        return;
    }

    bool is_child = (surface != ctx->root_surface);
    bool has_opaque = wlr_buffer_is_opaque(&surface->buffer->base) ||
        pixman_region32_not_empty(&surface->current.opaque);
    int tier = (is_child ? 2 : 0) + (has_opaque ? 1 : 0);
    uint64_t area = (uint64_t)bw * (uint64_t)bh;

    if (tier > ctx->best_tier || (tier == ctx->best_tier && area > ctx->best_area)) {
        ctx->best_tier = tier;
        ctx->best_area = area;
        ctx->best_surface = surface;
    }
}

static struct wlr_surface *find_best_toplevel_surface_fallback(
    struct AgildoToplevel *toplevel
) {
    if (toplevel == NULL || toplevel->xdg_toplevel == NULL ||
        toplevel->xdg_toplevel->base == NULL ||
        toplevel->xdg_toplevel->base->surface == NULL) {
        return NULL;
    }
    struct wlr_surface *root = toplevel->xdg_toplevel->base->surface;
    struct AgildoBestSurfaceCtx ctx = {
        .root_surface = root,
        .best_surface = NULL,
        .best_tier = -1,
        .best_area = 0,
    };
    wlr_xdg_surface_for_each_surface(
        toplevel->xdg_toplevel->base, pick_best_buffered_surface_fallback, &ctx
    );
    if (ctx.best_surface != NULL) {
        return ctx.best_surface;
    }
    return (root != NULL && root->buffer != NULL) ? root : NULL;
}

struct AgildoRenderCountCtx {
    int count;
};

static void count_renderable_surface(
    struct wlr_surface *surface,
    int sx,
    int sy,
    void *data
) {
    (void)sx;
    (void)sy;
    struct AgildoRenderCountCtx *ctx = data;
    if (surface == NULL || surface->current.width <= 0 || surface->current.height <= 0) {
        return;
    }
    if (wlr_surface_get_texture(surface) != NULL) {
        ctx->count++;
    }
}

struct AgildoCompositeCtx {
    struct wlr_render_pass *pass;
    struct wlr_box geo;
    double eff_scale;
    int px_w;
    int px_h;
    int surface_count;
};

static void render_surface_into_snapshot(
    struct wlr_surface *surface,
    int sx,
    int sy,
    void *data
) {
    struct AgildoCompositeCtx *ctx = data;
    if (surface == NULL || surface->current.width <= 0 || surface->current.height <= 0) {
        return;
    }
    struct wlr_texture *tex = wlr_surface_get_texture(surface);
    if (tex == NULL) {
        return;
    }

    double lx = (double)(sx - ctx->geo.x) * ctx->eff_scale;
    double ly = (double)(sy - ctx->geo.y) * ctx->eff_scale;
    int x0 = (int)round(lx);
    int y0 = (int)round(ly);
    int x1 = (int)round(lx + (double)surface->current.width * ctx->eff_scale);
    int y1 = (int)round(ly + (double)surface->current.height * ctx->eff_scale);
    struct wlr_box dst_box = {
        .x = x0,
        .y = y0,
        .width = x1 - x0,
        .height = y1 - y0,
    };
    if (dst_box.width <= 0 || dst_box.height <= 0) {
        return;
    }
    if (dst_box.x + dst_box.width <= 0 || dst_box.y + dst_box.height <= 0 ||
        dst_box.x >= ctx->px_w || dst_box.y >= ctx->px_h) {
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
            .dst_box = dst_box,
            .transform = wlr_output_transform_invert(surface->current.transform),
            .filter_mode = WLR_SCALE_FILTER_BILINEAR,
            .blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
        }
    );
    ctx->surface_count++;
}

static bool alloc_offscreen_render_target(
    struct AgildoServer *server,
    int px_w,
    int px_h,
    struct wlr_buffer **out_buffer,
    struct wlr_render_pass **out_pass
) {
    *out_buffer = NULL;
    *out_pass = NULL;
    if (server == NULL || server->renderer == NULL || server->allocator == NULL ||
        px_w <= 0 || px_h <= 0) {
        return false;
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
    struct wlr_drm_format fallback_xrgb = {
        .format = DRM_FORMAT_XRGB8888,
        .len = 2,
        .capacity = 2,
        .modifiers = fallback_mods,
    };

    const struct wlr_drm_format *candidates[4] = {
        tex_formats != NULL ? wlr_drm_format_set_get(tex_formats, DRM_FORMAT_ARGB8888) : NULL,
        &fallback_argb,
        tex_formats != NULL ? wlr_drm_format_set_get(tex_formats, DRM_FORMAT_XRGB8888) : NULL,
        &fallback_xrgb,
    };

    for (size_t i = 0; i < 4; ++i) {
        if (candidates[i] == NULL) {
            continue;
        }
        struct wlr_buffer *buf =
            wlr_allocator_create_buffer(server->allocator, px_w, px_h, candidates[i]);
        if (buf == NULL) {
            continue;
        }
        struct wlr_render_pass *pass =
            wlr_renderer_begin_buffer_pass(server->renderer, buf, NULL);
        if (pass != NULL) {
            *out_buffer = buf;
            *out_pass = pass;
            return true;
        }
        wlr_buffer_drop(buf);
    }
    return false;
}

static bool capture_toplevel_snapshot(
    struct AgildoToplevel *toplevel,
    int max_dim,
    struct AgildoToplevelSnapshot *out
) {
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (toplevel == NULL || toplevel->server == NULL || toplevel->xdg_toplevel == NULL ||
        toplevel->xdg_toplevel->base == NULL ||
        toplevel->xdg_toplevel->base->surface == NULL || out == NULL) {
        return false;
    }

    struct AgildoServer *server = toplevel->server;
    struct wlr_xdg_surface *xdg_surface = toplevel->xdg_toplevel->base;
    struct wlr_surface *root_surface = xdg_surface->surface;

    struct wlr_box geo = xdg_surface->geometry;
    if (geo.width <= 0 || geo.height <= 0) {
        geo = (struct wlr_box){
            .x = 0,
            .y = 0,
            .width = root_surface->current.width,
            .height = root_surface->current.height,
        };
    }
    if (geo.width <= 0 || geo.height <= 0) {
        return false;
    }

    int limit = max_dim > 0 ? max_dim : 2048;
    float scale = 1.0f;
    struct AgildoOutput *output = get_toplevel_output(toplevel);
    if (output != NULL && output->wlr_output != NULL && output->wlr_output->scale > 0.0f) {
        scale = output->wlr_output->scale;
    }

    double eff_scale = (double)scale;
    int px_w = (int)round((double)geo.width * eff_scale);
    int px_h = (int)round((double)geo.height * eff_scale);
    if (px_w > limit || px_h > limit) {
        int longest = px_w > px_h ? px_w : px_h;
        eff_scale *= (double)limit / (double)longest;
        px_w = (int)round((double)geo.width * eff_scale);
        px_h = (int)round((double)geo.height * eff_scale);
    }
    if (px_w < 1) px_w = 1;
    if (px_h < 1) px_h = 1;

    struct AgildoRenderCountCtx count_ctx = {0};
    wlr_xdg_surface_for_each_surface(xdg_surface, count_renderable_surface, &count_ctx);
    if (count_ctx.count > 0 && server->renderer != NULL && server->allocator != NULL) {
        struct wlr_buffer *offscreen = NULL;
        struct wlr_render_pass *pass = NULL;
        if (alloc_offscreen_render_target(server, px_w, px_h, &offscreen, &pass)) {
            wlr_render_pass_add_rect(
                pass,
                &(struct wlr_render_rect_options){
                    .box = {0, 0, px_w, px_h},
                    .color = {0.0f, 0.0f, 0.0f, 0.0f},
                    .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
                }
            );
            struct AgildoCompositeCtx rctx = {
                .pass = pass,
                .geo = geo,
                .eff_scale = eff_scale,
                .px_w = px_w,
                .px_h = px_h,
                .surface_count = 0,
            };
            wlr_xdg_surface_for_each_surface(
                xdg_surface, render_surface_into_snapshot, &rctx
            );
            bool submitted = wlr_render_pass_submit(pass);
            if (submitted && rctx.surface_count > 0) {
                wlr_buffer_lock(offscreen);
                wlr_buffer_drop(offscreen);
                out->buffer = offscreen;
                out->src_box = (struct wlr_fbox){
                    .x = 0.0,
                    .y = 0.0,
                    .width = (double)px_w,
                    .height = (double)px_h,
                };
                out->transform = WL_OUTPUT_TRANSFORM_NORMAL;
                out->logical_width = geo.width;
                out->logical_height = geo.height;
                out->surface_count = rctx.surface_count;
                out->is_composite = true;
                out->is_opaque = false;
                return true;
            }
            wlr_buffer_drop(offscreen);
        }
    }

    struct wlr_surface *fallback = find_best_toplevel_surface_fallback(toplevel);
    if (fallback != NULL && fallback->buffer != NULL) {
        out->buffer = wlr_buffer_lock(&fallback->buffer->base);
        if (out->buffer != NULL) {
            struct wlr_fbox src_box = {0};
            wlr_surface_get_buffer_source_box(fallback, &src_box);
            if (src_box.width <= 0.0 || src_box.height <= 0.0) {
                src_box.x = 0.0;
                src_box.y = 0.0;
                src_box.width = (double)out->buffer->width;
                src_box.height = (double)out->buffer->height;
            }
            if (fallback == root_surface) {
                int surf_w = fallback->current.width;
                int surf_h = fallback->current.height;
                if (surf_w > 0 && surf_h > 0 && geo.width > 0 && geo.height > 0 &&
                    (geo.x > 0 || geo.y > 0 || geo.width < surf_w || geo.height < surf_h)) {
                    double rx = (double)geo.x / (double)surf_w;
                    double ry = (double)geo.y / (double)surf_h;
                    double rw = (double)geo.width / (double)surf_w;
                    double rh = (double)geo.height / (double)surf_h;
                    if (rx < 0.0) rx = 0.0;
                    if (ry < 0.0) ry = 0.0;
                    if (rx + rw > 1.0) rw = 1.0 - rx;
                    if (ry + rh > 1.0) rh = 1.0 - ry;
                    if (rw > 0.05 && rh > 0.05) {
                        src_box.x += src_box.width * rx;
                        src_box.y += src_box.height * ry;
                        src_box.width *= rw;
                        src_box.height *= rh;
                    }
                }
            }
            out->src_box = src_box;
            clamp_fbox_to_dims(
                &out->src_box, (double)out->buffer->width, (double)out->buffer->height
            );
            out->transform = fallback->current.transform;
            out->logical_width = geo.width;
            out->logical_height = geo.height;
            out->surface_count = 1;
            out->is_composite = false;
            out->is_opaque = wlr_buffer_is_opaque(&fallback->buffer->base);
            return true;
        }
    }

    return false;
}

static void destroy_open_anim(struct AgildoOpenAnim *anim) {
    if (anim == NULL) {
        return;
    }
    wl_list_remove(&anim->link);
    if (anim->toplevel != NULL && anim->toplevel->open_anim == anim) {
        anim->toplevel->open_anim = NULL;
    }
    if (anim->tree != NULL && anim->server != NULL &&
        anim->server->scene != NULL && !anim->server->destroying) {
        wlr_scene_node_destroy(&anim->tree->node);
    }
    anim->tree = NULL;
    anim->scene_buf = NULL;
    anim->fallback_rect = NULL;
    if (anim->buffer != NULL) {
        wlr_buffer_unlock(anim->buffer);
        anim->buffer = NULL;
    }
    free(anim);
}

static void cancel_toplevel_open_animation(
    struct AgildoToplevel *toplevel,
    bool show_live
) {
    if (toplevel == NULL) {
        return;
    }
    toplevel->pending_open_anim = false;
    if (toplevel->open_anim != NULL) {
        destroy_open_anim(toplevel->open_anim);
    }
    if (show_live && toplevel->mapped && !toplevel->minimized &&
        toplevel->anim_kind == AGILDO_ANIM_NONE && toplevel->morph_anim == NULL &&
        toplevel->scene_tree != NULL && toplevel->server != NULL &&
        !toplevel->server->destroying) {
        wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);
        update_toplevel_backdrop(toplevel);
        sync_topbar_reveal_state(toplevel->server);
    }
}

static void destroy_all_open_anims(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    struct AgildoOpenAnim *anim = NULL;
    struct AgildoOpenAnim *tmp = NULL;
    wl_list_for_each_safe(anim, tmp, &server->open_anims, link) {
        destroy_open_anim(anim);
    }
}

static void apply_open_anim_progress(struct AgildoOpenAnim *anim, double eased) {
    if (anim == NULL || anim->tree == NULL) {
        return;
    }
    double scale = 0.92 + 0.08 * eased;
    float alpha = (float)agildo_clamp01(eased);
    int nw = (int)round((double)anim->target_box.width * scale);
    int nh = (int)round((double)anim->target_box.height * scale);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    int nx = anim->target_box.x + (anim->target_box.width - nw) / 2;
    int ny = anim->target_box.y + (anim->target_box.height - nh) / 2;

    wlr_scene_node_set_position(&anim->tree->node, nx, ny);
    if (anim->scene_buf != NULL) {
        wlr_scene_buffer_set_dest_size(anim->scene_buf, nw, nh);
        wlr_scene_buffer_set_opacity(anim->scene_buf, alpha);
    } else if (anim->fallback_rect != NULL) {
        wlr_scene_rect_set_size(anim->fallback_rect, nw, nh);
        const float col[4] = {0.10f * alpha, 0.11f * alpha, 0.14f * alpha, alpha};
        wlr_scene_rect_set_color(anim->fallback_rect, col);
    }
}

static bool start_toplevel_open_animation(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL || toplevel->server->destroying ||
        !toplevel->mapped || toplevel->minimized || toplevel->fullscreen ||
        toplevel->anim_kind != AGILDO_ANIM_NONE ||
        toplevel->morph_anim != NULL || toplevel->open_anim != NULL ||
        toplevel->scene_tree == NULL || toplevel->xdg_toplevel == NULL ||
        toplevel->xdg_toplevel->base == NULL) {
        return false;
    }

    struct AgildoServer *server = toplevel->server;
    if (server->windows_tree == NULL) {
        return false;
    }

    struct AgildoToplevelSnapshot snap = {0};
    if (!capture_toplevel_snapshot(toplevel, 2048, &snap) ||
        snap.logical_width < 16 || snap.logical_height < 16) {
        if (snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        return false;
    }

    struct AgildoOpenAnim *anim = calloc(1, sizeof(*anim));
    if (anim == NULL) {
        if (snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        return false;
    }

    anim->server = server;
    anim->toplevel = toplevel;
    anim->duration_ms = 160;
    anim->target_box = (struct wlr_box){
        .x = toplevel->scene_tree->node.x,
        .y = toplevel->scene_tree->node.y,
        .width = snap.logical_width,
        .height = snap.logical_height,
    };

    anim->tree = wlr_scene_tree_create(server->windows_tree);
    if (anim->tree == NULL) {
        if (snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        free(anim);
        return false;
    }
    wlr_scene_node_place_above(&anim->tree->node, &toplevel->scene_tree->node);

    anim->buffer = snap.buffer;
    if (anim->buffer != NULL) {
        anim->scene_buf = wlr_scene_buffer_create(anim->tree, anim->buffer);
        if (anim->scene_buf != NULL) {
            clamp_fbox_to_dims(
                &snap.src_box, (double)anim->buffer->width, (double)anim->buffer->height
            );
            wlr_scene_buffer_set_source_box(anim->scene_buf, &snap.src_box);
            wlr_scene_buffer_set_transform(anim->scene_buf, snap.transform);
            wlr_scene_buffer_set_filter_mode(anim->scene_buf, WLR_SCALE_FILTER_BILINEAR);
        }
    }

    if (anim->scene_buf == NULL) {
        const float col[4] = {0.10f, 0.11f, 0.14f, 1.0f};
        anim->fallback_rect = wlr_scene_rect_create(
            anim->tree, snap.logical_width, snap.logical_height, col
        );
        if (anim->fallback_rect == NULL) {
            wlr_scene_node_destroy(&anim->tree->node);
            if (anim->buffer != NULL) {
                wlr_buffer_unlock(anim->buffer);
            }
            free(anim);
            return false;
        }
    }

    apply_open_anim_progress(anim, 0.0);
    wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);

    wl_list_insert(&server->open_anims, &anim->link);
    toplevel->open_anim = anim;

    wlr_log(
        WLR_DEBUG,
        "[agildo:open_anim] id=%u start pos=(%d,%d) size=%dx%d duration_ms=%d surfaces=%d",
        toplevel->id,
        anim->target_box.x,
        anim->target_box.y,
        anim->target_box.width,
        anim->target_box.height,
        anim->duration_ms,
        snap.surface_count
    );
    schedule_output_frames(server);
    return true;
}

static void destroy_morph_anim(struct AgildoMorphAnim *anim) {
    if (anim == NULL) {
        return;
    }
    wl_list_remove(&anim->link);
    if (anim->toplevel != NULL && anim->toplevel->morph_anim == anim) {
        anim->toplevel->morph_anim = NULL;
    }
    if (anim->tree != NULL && anim->server != NULL &&
        anim->server->scene != NULL && !anim->server->destroying) {
        wlr_scene_node_destroy(&anim->tree->node);
    }
    anim->tree = NULL;
    anim->old_buf_node = NULL;
    anim->new_buf_node = NULL;
    if (anim->old_buffer != NULL) {
        wlr_buffer_unlock(anim->old_buffer);
        anim->old_buffer = NULL;
    }
    if (anim->new_buffer != NULL) {
        wlr_buffer_unlock(anim->new_buffer);
        anim->new_buffer = NULL;
    }
    free(anim);
}

static void cancel_toplevel_morph_animation(
    struct AgildoToplevel *toplevel,
    bool show_live
) {
    if (toplevel == NULL || toplevel->morph_anim == NULL) {
        return;
    }
    struct AgildoServer *server = toplevel->server;
    struct AgildoMorphAnim *manim = toplevel->morph_anim;

    if (show_live && toplevel->mapped && !toplevel->minimized &&
        toplevel->anim_kind == AGILDO_ANIM_NONE && toplevel->open_anim == NULL &&
        toplevel->scene_tree != NULL && server != NULL && !server->destroying) {
        if (!toplevel->maximized && !toplevel->fullscreen) {
            int cx = toplevel->scene_tree->node.x;
            int cy = toplevel->scene_tree->node.y;
            if (clamp_toplevel_position(toplevel, &cx, &cy, false)) {
                wlr_scene_node_set_position(&toplevel->scene_tree->node, cx, cy);
            }
        }
        wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);
        update_toplevel_backdrop(toplevel);
        destroy_morph_anim(manim);
        update_dock_occlusion(server);
        broadcast_focused_toplevel(server);
        sync_topbar_reveal_state(server);
    } else {
        destroy_morph_anim(manim);
    }
}

static void destroy_all_morph_anims(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    struct AgildoMorphAnim *anim = NULL;
    struct AgildoMorphAnim *tmp = NULL;
    wl_list_for_each_safe(anim, tmp, &server->morph_anims, link) {
        destroy_morph_anim(anim);
    }
}

static void apply_morph_anim_progress(struct AgildoMorphAnim *anim, double eased) {
    if (anim == NULL || anim->tree == NULL) {
        return;
    }
    eased = agildo_clamp01(eased);
    int cx = (int)round(
        (double)anim->old_rect.x +
        (double)(anim->new_rect.x - anim->old_rect.x) * eased
    );
    int cy = (int)round(
        (double)anim->old_rect.y +
        (double)(anim->new_rect.y - anim->old_rect.y) * eased
    );
    int cw = (int)round(
        (double)anim->old_rect.width +
        (double)(anim->new_rect.width - anim->old_rect.width) * eased
    );
    int ch = (int)round(
        (double)anim->old_rect.height +
        (double)(anim->new_rect.height - anim->old_rect.height) * eased
    );
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;

    wlr_scene_node_set_position(&anim->tree->node, cx, cy);
    if (anim->old_buf_node != NULL) {
        wlr_scene_buffer_set_dest_size(anim->old_buf_node, cw, ch);
        wlr_scene_buffer_set_opacity(anim->old_buf_node, 1.0f);
    }
    if (anim->new_buf_node != NULL) {
        wlr_scene_buffer_set_dest_size(anim->new_buf_node, cw, ch);
        wlr_scene_buffer_set_opacity(anim->new_buf_node, (float)eased);
    }
}

static void begin_morph_animation_phase(
    struct AgildoMorphAnim *anim,
    bool timed_out
) {
    if (anim == NULL || anim->state != AGILDO_MORPH_WAITING_COMMIT ||
        anim->toplevel == NULL || anim->server == NULL || anim->server->destroying) {
        return;
    }

    struct AgildoToplevel *toplevel = anim->toplevel;
    struct wlr_box new_rect = anim->target_rect;
    if (!timed_out && toplevel->xdg_toplevel != NULL &&
        toplevel->xdg_toplevel->base != NULL && toplevel->scene_tree != NULL) {
        struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
        if (geo.width > 0 && geo.height > 0) {
            new_rect = (struct wlr_box){
                .x = toplevel->scene_tree->node.x + geo.x,
                .y = toplevel->scene_tree->node.y + geo.y,
                .width = geo.width,
                .height = geo.height,
            };
        }
    }
    if (new_rect.width < 16) new_rect.width = anim->old_rect.width;
    if (new_rect.height < 16) new_rect.height = anim->old_rect.height;
    anim->new_rect = new_rect;

    if (!timed_out && anim->tree != NULL) {
        struct AgildoToplevelSnapshot new_snap = {0};
        if (capture_toplevel_snapshot(toplevel, 2048, &new_snap) &&
            new_snap.buffer != NULL) {
            anim->new_buf_node = wlr_scene_buffer_create(anim->tree, new_snap.buffer);
            if (anim->new_buf_node != NULL) {
                anim->new_buffer = new_snap.buffer;
                if (anim->old_buf_node != NULL) {
                    wlr_scene_node_place_above(
                        &anim->new_buf_node->node, &anim->old_buf_node->node
                    );
                }
                clamp_fbox_to_dims(
                    &new_snap.src_box,
                    (double)anim->new_buffer->width,
                    (double)anim->new_buffer->height
                );
                wlr_scene_buffer_set_source_box(anim->new_buf_node, &new_snap.src_box);
                wlr_scene_buffer_set_transform(anim->new_buf_node, new_snap.transform);
                wlr_scene_buffer_set_filter_mode(
                    anim->new_buf_node, WLR_SCALE_FILTER_BILINEAR
                );
                wlr_scene_buffer_set_dest_size(
                    anim->new_buf_node, anim->old_rect.width, anim->old_rect.height
                );
                wlr_scene_buffer_set_opacity(anim->new_buf_node, 0.0f);
            } else {
                wlr_buffer_unlock(new_snap.buffer);
            }
        }
    }

    anim->state = AGILDO_MORPH_ANIMATING;
    anim->clock_started = false;
    apply_morph_anim_progress(anim, 0.0);

    wlr_log(
        WLR_DEBUG,
        "[agildo:morph_anim] id=%u type=%s %s from=(%d,%d %dx%d) to=(%d,%d %dx%d) duration_ms=%d",
        toplevel->id,
        anim->is_maximize ? "maximize" : "unmaximize",
        timed_out ? "timeout_start" : "start",
        anim->old_rect.x,
        anim->old_rect.y,
        anim->old_rect.width,
        anim->old_rect.height,
        anim->new_rect.x,
        anim->new_rect.y,
        anim->new_rect.width,
        anim->new_rect.height,
        anim->duration_ms
    );
    schedule_output_frames(anim->server);
}

static void destroy_close_anim(struct AgildoCloseAnim *anim) {
    if (anim == NULL) {
        return;
    }
    wl_list_remove(&anim->link);
    if (anim->tree != NULL && anim->server != NULL &&
        anim->server->scene != NULL && !anim->server->destroying) {
        wlr_scene_node_destroy(&anim->tree->node);
    }
    anim->tree = NULL;
    anim->scene_buf = NULL;
    anim->fallback_rect = NULL;
    if (anim->buffer != NULL) {
        wlr_buffer_unlock(anim->buffer);
        anim->buffer = NULL;
    }
    free(anim);
}

static void destroy_all_close_anims(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    struct AgildoCloseAnim *anim = NULL;
    struct AgildoCloseAnim *tmp = NULL;
    wl_list_for_each_safe(anim, tmp, &server->close_anims, link) {
        destroy_close_anim(anim);
    }
}

static void start_toplevel_close_animation(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL || toplevel->server->destroying ||
        !toplevel->mapped || toplevel->minimized ||
        toplevel->anim_kind != AGILDO_ANIM_NONE ||
        toplevel->scene_tree == NULL || toplevel->xdg_toplevel == NULL ||
        toplevel->xdg_toplevel->base == NULL) {
        return;
    }

    struct AgildoServer *server = toplevel->server;
    if (server->anim_layer == NULL) {
        return;
    }

    struct AgildoToplevelSnapshot snap = {0};
    bool has_snap = capture_toplevel_snapshot(toplevel, 2048, &snap);

    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int bw = has_snap && snap.logical_width > 0 ? snap.logical_width : geo.width;
    int bh = has_snap && snap.logical_height > 0 ? snap.logical_height : geo.height;
    struct wlr_surface *root_surface = toplevel->xdg_toplevel->base->surface;
    if ((bw <= 0 || bh <= 0) && root_surface != NULL) {
        bw = root_surface->current.width;
        bh = root_surface->current.height;
    }
    if (bw < 16 || bh < 16) {
        if (has_snap && snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        return;
    }

    struct AgildoCloseAnim *anim = calloc(1, sizeof(*anim));
    if (anim == NULL) {
        if (has_snap && snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        return;
    }
    anim->server = server;
    anim->duration_ms = 160;
    anim->start_box = (struct wlr_box){
        .x = toplevel->scene_tree->node.x,
        .y = toplevel->scene_tree->node.y,
        .width = bw,
        .height = bh,
    };

    anim->tree = wlr_scene_tree_create(server->anim_layer);
    if (anim->tree == NULL) {
        if (has_snap && snap.buffer != NULL) {
            wlr_buffer_unlock(snap.buffer);
        }
        free(anim);
        return;
    }
    wlr_scene_node_set_position(&anim->tree->node, anim->start_box.x, anim->start_box.y);
    wlr_scene_node_raise_to_top(&anim->tree->node);

    if (has_snap && snap.buffer != NULL) {
        anim->buffer = snap.buffer;
        anim->scene_buf = wlr_scene_buffer_create(anim->tree, anim->buffer);
        if (anim->scene_buf != NULL) {
            clamp_fbox_to_dims(
                &snap.src_box, (double)anim->buffer->width, (double)anim->buffer->height
            );
            wlr_scene_buffer_set_source_box(anim->scene_buf, &snap.src_box);
            wlr_scene_buffer_set_dest_size(anim->scene_buf, bw, bh);
            wlr_scene_buffer_set_transform(anim->scene_buf, snap.transform);
            wlr_scene_buffer_set_filter_mode(anim->scene_buf, WLR_SCALE_FILTER_BILINEAR);
        }
    }

    if (anim->scene_buf == NULL) {
        const float col[4] = {0.10f, 0.11f, 0.14f, 1.0f};
        anim->fallback_rect = wlr_scene_rect_create(anim->tree, bw, bh, col);
        if (anim->fallback_rect == NULL) {
            wlr_scene_node_destroy(&anim->tree->node);
            if (anim->buffer != NULL) {
                wlr_buffer_unlock(anim->buffer);
            }
            free(anim);
            return;
        }
    }

    wl_list_insert(&server->close_anims, &anim->link);
    wlr_log(
        WLR_DEBUG,
        "[agildo:close_anim] id=%u start pos=(%d,%d) size=%dx%d duration_ms=%d",
        toplevel->id,
        anim->start_box.x,
        anim->start_box.y,
        bw,
        bh,
        anim->duration_ms
    );
    schedule_output_frames(server);
}

static bool create_toplevel_genie_tree(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL ||
        toplevel->server->anim_layer == NULL) {
        return false;
    }

    if (toplevel->anim_tree != NULL) {
        if (!toplevel->server->destroying && toplevel->server->scene != NULL) {
            wlr_scene_node_destroy(&toplevel->anim_tree->node);
        }
        toplevel->anim_tree = NULL;
        toplevel->anim_fallback_rect = NULL;
        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            toplevel->anim_slices[i] = NULL;
        }
    }
    if (toplevel->anim_buffer != NULL) {
        wlr_buffer_unlock(toplevel->anim_buffer);
        toplevel->anim_buffer = NULL;
    }

    toplevel->anim_tree = wlr_scene_tree_create(toplevel->server->anim_layer);
    if (toplevel->anim_tree == NULL) {
        return false;
    }
    wlr_scene_node_raise_to_top(&toplevel->anim_tree->node);

    struct AgildoToplevelSnapshot snap = {0};
    if (capture_toplevel_snapshot(toplevel, 2048, &snap) && snap.buffer != NULL) {
        toplevel->anim_buffer = snap.buffer;
        wlr_log(
            WLR_DEBUG,
            "[agildo:genie] id=%u mode=%s snapshot=%dx%d logical=%dx%d surfaces=%d",
            toplevel->id,
            snap.is_composite ? "composite" : "fallback",
            toplevel->anim_buffer->width,
            toplevel->anim_buffer->height,
            snap.logical_width,
            snap.logical_height,
            snap.surface_count
        );

        struct wlr_fbox src_box = snap.src_box;
        if (toplevel->anim_effect_mode == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) {
            struct wlr_scene_buffer *slice =
                wlr_scene_buffer_create(toplevel->anim_tree, toplevel->anim_buffer);
            if (slice == NULL) {
                return false;
            }
            clamp_fbox_to_dims(
                &src_box,
                (double)toplevel->anim_buffer->width,
                (double)toplevel->anim_buffer->height
            );
            wlr_scene_buffer_set_source_box(slice, &src_box);
            wlr_scene_buffer_set_transform(slice, snap.transform);
            wlr_scene_buffer_set_filter_mode(slice, WLR_SCALE_FILTER_BILINEAR);
            toplevel->anim_slices[0] = slice;
            return true;
        }

        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            struct wlr_scene_buffer *slice =
                wlr_scene_buffer_create(toplevel->anim_tree, toplevel->anim_buffer);
            if (slice == NULL) {
                continue;
            }

            struct wlr_fbox slice_src = src_box;
            if (toplevel->anim_horizontal) {
                double f0 = (double)i / (double)AGILDO_GENIE_SLICES;
                double f1 = (double)(i + 1) / (double)AGILDO_GENIE_SLICES;
                slice_src.x = src_box.x + src_box.width * f0;
                slice_src.width = src_box.width * (f1 - f0);
                if (slice_src.width < 1.0) {
                    slice_src.width = 1.0;
                }
            } else {
                double f0 = (double)i / (double)AGILDO_GENIE_SLICES;
                double f1 = (double)(i + 1) / (double)AGILDO_GENIE_SLICES;
                slice_src.y = src_box.y + src_box.height * f0;
                slice_src.height = src_box.height * (f1 - f0);
                if (slice_src.height < 1.0) {
                    slice_src.height = 1.0;
                }
            }

            clamp_fbox_to_dims(
                &slice_src,
                (double)toplevel->anim_buffer->width,
                (double)toplevel->anim_buffer->height
            );
            wlr_scene_buffer_set_source_box(slice, &slice_src);
            wlr_scene_buffer_set_transform(slice, snap.transform);
            wlr_scene_buffer_set_filter_mode(slice, WLR_SCALE_FILTER_BILINEAR);
            toplevel->anim_slices[i] = slice;
        }
        return true;
    }

    wlr_log(
        WLR_DEBUG,
        "[agildo:genie] id=%u mode=rect snapshot=0x0 logical=%dx%d surfaces=0",
        toplevel->id,
        toplevel->anim_win_box.width,
        toplevel->anim_win_box.height
    );
    const float fallback_color[4] = {0.09f, 0.10f, 0.12f, 1.0f};
    toplevel->anim_fallback_rect = wlr_scene_rect_create(
        toplevel->anim_tree,
        toplevel->anim_win_box.width > 0 ? toplevel->anim_win_box.width : 100,
        toplevel->anim_win_box.height > 0 ? toplevel->anim_win_box.height : 100,
        fallback_color
    );
    return toplevel->anim_fallback_rect != NULL;
}

static void apply_toplevel_genie_progress(struct AgildoToplevel *toplevel, double progress) {
    if (toplevel == NULL || toplevel->anim_tree == NULL) {
        return;
    }

    progress = agildo_clamp01(progress);
    toplevel->anim_last_progress = progress;

    double p = (toplevel->anim_kind == AGILDO_ANIM_MINIMIZING)
        ? progress
        : (1.0 - progress);

    double pinch = agildo_smoothstep(p / 0.42);
    double slide = agildo_smoothstep((p - 0.16) / 0.84);
    double reach_t = agildo_clamp01(p / 0.46);
    double reach = 1.0 - (1.0 - reach_t) * (1.0 - reach_t);
    /* Magic lamp keeps full opacity during the whole trajectory. */
    float opacity = 1.0f;

    double win_x = (double)toplevel->anim_win_box.x;
    double win_y = (double)toplevel->anim_win_box.y;
    double win_w = (double)(toplevel->anim_win_box.width > 16 ? toplevel->anim_win_box.width : 16);
    double win_h = (double)(toplevel->anim_win_box.height > 16 ? toplevel->anim_win_box.height : 16);

    double icon_x = (double)toplevel->anim_icon_box.x;
    double icon_y = (double)toplevel->anim_icon_box.y;
    double icon_w = (double)(toplevel->anim_icon_box.width > 8 ? toplevel->anim_icon_box.width : 8);
    double icon_h = (double)(toplevel->anim_icon_box.height > 8 ? toplevel->anim_icon_box.height : 8);

    if (toplevel->anim_fallback_rect != NULL) {
        double eased = agildo_smoothstep(p);
        int fx = (int)round(win_x + (icon_x - win_x) * eased);
        int fy = (int)round(win_y + (icon_y - win_y) * eased);
        int fw = (int)round(win_w + (icon_w - win_w) * eased);
        int fh = (int)round(win_h + (icon_h - win_h) * eased);
        if (fw < 4) fw = 4;
        if (fh < 4) fh = 4;
        const float col[4] = {
            0.09f * opacity,
            0.10f * opacity,
            0.12f * opacity,
            opacity,
        };
        wlr_scene_node_set_position(&toplevel->anim_fallback_rect->node, fx, fy);
        wlr_scene_rect_set_size(toplevel->anim_fallback_rect, fw, fh);
        wlr_scene_rect_set_color(toplevel->anim_fallback_rect, col);
        return;
    }

    if (toplevel->anim_effect_mode == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) {
        struct wlr_scene_buffer *buf_node = toplevel->anim_slices[0];
        if (buf_node == NULL) {
            return;
        }
        double eased = (p < 0.5)
            ? (4.0 * p * p * p)
            : (1.0 - pow(-2.0 * p + 2.0, 3.0) / 2.0);
        int sx = (int)round(win_x + (icon_x - win_x) * eased);
        int sy = (int)round(win_y + (icon_y - win_y) * eased);
        int sw = (int)round(win_w + (icon_w - win_w) * eased);
        int sh = (int)round(win_h + (icon_h - win_h) * eased);
        if (sw < 4) sw = 4;
        if (sh < 4) sh = 4;
        float sq_alpha = (p > 0.72)
            ? (float)(1.0 - ((p - 0.72) / 0.28) * 0.92)
            : 1.0f;
        wlr_scene_node_set_position(&buf_node->node, sx, sy);
        wlr_scene_buffer_set_dest_size(buf_node, sw, sh);
        wlr_scene_buffer_set_opacity(buf_node, sq_alpha);
        return;
    }

    if (!toplevel->anim_horizontal) {
        bool toward_bottom = (icon_y + icon_h * 0.5) >= (win_y + win_h * 0.5);
        double cur_top = toward_bottom
            ? win_y + (icon_y - win_y) * slide
            : win_y + (icon_y - win_y) * reach;
        double cur_bot = toward_bottom
            ? (win_y + win_h) + ((icon_y + icon_h) - (win_y + win_h)) * reach
            : (win_y + win_h) + ((icon_y + icon_h) - (win_y + win_h)) * slide;
        if (cur_bot <= cur_top + 1.0) {
            cur_bot = cur_top + 1.0;
        }
        double funnel_start = toward_bottom ? win_y : icon_y;
        double funnel_end = toward_bottom ? (icon_y + icon_h) : (win_y + win_h);
        double funnel_span = funnel_end - funnel_start;
        if (funnel_span < 1.0) {
            funnel_span = 1.0;
        }

        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            struct wlr_scene_buffer *slice = toplevel->anim_slices[i];
            if (slice == NULL) {
                continue;
            }
            double y0 = cur_top + (cur_bot - cur_top) * ((double)i / (double)AGILDO_GENIE_SLICES);
            double y1 = cur_top + (cur_bot - cur_top) * ((double)(i + 1) / (double)AGILDO_GENIE_SLICES);
            int iy0 = (int)round(y0);
            int iy1 = (int)round(y1);
            int ih = iy1 - iy0;
            if (ih < 1) {
                ih = 1;
            }

            double mid_y = 0.5 * (y0 + y1);
            double v = agildo_clamp01((mid_y - funnel_start) / funnel_span);
            if (!toward_bottom) {
                v = 1.0 - v;
            }
            double s = 0.5 - 0.5 * cos(AGILDO_PI * v);
            double w_curve = pinch * s;
            double factor = w_curve + (1.0 - w_curve) * (slide * slide);

            double left_x = win_x + (icon_x - win_x) * factor;
            double right_x = (win_x + win_w) + ((icon_x + icon_w) - (win_x + win_w)) * factor;
            int ix = (int)round(left_x);
            int iw = (int)round(right_x - left_x);
            if (iw < 1) {
                iw = 1;
            }

            wlr_scene_node_set_position(&slice->node, ix, iy0);
            wlr_scene_buffer_set_dest_size(slice, iw, ih);
            wlr_scene_buffer_set_opacity(slice, opacity);
        }
    } else {
        bool toward_right = (icon_x + icon_w * 0.5) >= (win_x + win_w * 0.5);
        double cur_left = toward_right
            ? win_x + (icon_x - win_x) * slide
            : win_x + (icon_x - win_x) * reach;
        double cur_right = toward_right
            ? (win_x + win_w) + ((icon_x + icon_w) - (win_x + win_w)) * reach
            : (win_x + win_w) + ((icon_x + icon_w) - (win_x + win_w)) * slide;
        if (cur_right <= cur_left + 1.0) {
            cur_right = cur_left + 1.0;
        }
        double funnel_start = toward_right ? win_x : icon_x;
        double funnel_end = toward_right ? (icon_x + icon_w) : (win_x + win_w);
        double funnel_span = funnel_end - funnel_start;
        if (funnel_span < 1.0) {
            funnel_span = 1.0;
        }

        for (int i = 0; i < AGILDO_GENIE_SLICES; ++i) {
            struct wlr_scene_buffer *slice = toplevel->anim_slices[i];
            if (slice == NULL) {
                continue;
            }
            double x0 = cur_left + (cur_right - cur_left) * ((double)i / (double)AGILDO_GENIE_SLICES);
            double x1 = cur_left + (cur_right - cur_left) * ((double)(i + 1) / (double)AGILDO_GENIE_SLICES);
            int ix0 = (int)round(x0);
            int ix1 = (int)round(x1);
            int iw = ix1 - ix0;
            if (iw < 1) {
                iw = 1;
            }

            double mid_x = 0.5 * (x0 + x1);
            double v = agildo_clamp01((mid_x - funnel_start) / funnel_span);
            if (!toward_right) {
                v = 1.0 - v;
            }
            double s = 0.5 - 0.5 * cos(AGILDO_PI * v);
            double w_curve = pinch * s;
            double factor = w_curve + (1.0 - w_curve) * (slide * slide);

            double top_y = win_y + (icon_y - win_y) * factor;
            double bot_y = (win_y + win_h) + ((icon_y + icon_h) - (win_y + win_h)) * factor;
            int iy = (int)round(top_y);
            int ih = (int)round(bot_y - top_y);
            if (ih < 1) {
                ih = 1;
            }

            wlr_scene_node_set_position(&slice->node, ix0, iy);
            wlr_scene_buffer_set_dest_size(slice, iw, ih);
            wlr_scene_buffer_set_opacity(slice, opacity);
        }
    }
}

static void schedule_output_frames(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoOutput *output = NULL;
    wl_list_for_each(output, &server->outputs, link) {
        if (output->wlr_output != NULL && output->wlr_output->enabled) {
            wlr_output_schedule_frame(output->wlr_output);
        }
    }
}

static struct wlr_box get_minimize_target_box(struct AgildoToplevel *toplevel) {
    if (toplevel->has_minimize_target &&
        toplevel->minimize_target.width > 0 &&
        toplevel->minimize_target.height > 0) {
        return toplevel->minimize_target;
    }

    if (toplevel->server->dock_geom.valid &&
        toplevel->server->dock_geom.layout_box.width > 0 &&
        toplevel->server->dock_geom.layout_box.height > 0) {
        const struct wlr_box *d = &toplevel->server->dock_geom.layout_box;
        return (struct wlr_box){
            .x = d->x + d->width / 2 - 24,
            .y = d->y + d->height / 2 - 24,
            .width = 48,
            .height = 48,
        };
    }

    struct wlr_box full = {0, 0, 1280, 720};
    struct AgildoOutput *output = get_toplevel_output(toplevel);
    if (output != NULL) {
        get_output_full_box(output, &full);
    }
    return (struct wlr_box){
        .x = full.x + full.width / 2 - 24,
        .y = full.y + full.height - 56,
        .width = 48,
        .height = 48,
    };
}

static uint64_t monotonic_ms_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

struct AgildoPixelBuffer {
    struct wlr_buffer base;
    uint8_t *data;
    uint32_t format;
    size_t stride;
};

static void pixel_buffer_destroy(struct wlr_buffer *wlr_buffer) {
    struct AgildoPixelBuffer *buf = wl_container_of(wlr_buffer, buf, base);
    wlr_buffer_finish(&buf->base);
    free(buf->data);
    free(buf);
}

static bool pixel_buffer_begin_data_ptr_access(
    struct wlr_buffer *wlr_buffer,
    uint32_t flags,
    void **data,
    uint32_t *format,
    size_t *stride
) {
    if ((flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE) != 0) {
        return false;
    }
    struct AgildoPixelBuffer *buf = wl_container_of(wlr_buffer, buf, base);
    *data = buf->data;
    *format = buf->format;
    *stride = buf->stride;
    return buf->data != NULL;
}

static void pixel_buffer_end_data_ptr_access(struct wlr_buffer *wlr_buffer) {
    (void)wlr_buffer;
}

static const struct wlr_buffer_impl pixel_buffer_impl = {
    .destroy = pixel_buffer_destroy,
    .begin_data_ptr_access = pixel_buffer_begin_data_ptr_access,
    .end_data_ptr_access = pixel_buffer_end_data_ptr_access,
};

static struct wlr_buffer *load_wallpaper_buffer(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return NULL;
    }

    GError *err = NULL;
    GdkPixbuf *raw = gdk_pixbuf_new_from_file(path, &err);
    if (raw == NULL) {
        wlr_log(
            WLR_ERROR,
            "[agildo:wallpaper] Falha ao carregar '%s': %s",
            path,
            err != NULL ? err->message : "erro desconhecido"
        );
        if (err != NULL) {
            g_error_free(err);
        }
        return NULL;
    }

    GdkPixbuf *oriented = gdk_pixbuf_apply_embedded_orientation(raw);
    g_object_unref(raw);
    if (oriented == NULL) {
        wlr_log(WLR_ERROR, "[agildo:wallpaper] Falha ao orientar imagem '%s'", path);
        return NULL;
    }

    int width = gdk_pixbuf_get_width(oriented);
    int height = gdk_pixbuf_get_height(oriented);
    int n_channels = gdk_pixbuf_get_n_channels(oriented);
    int rowstride = gdk_pixbuf_get_rowstride(oriented);
    const guint8 *src_pixels = gdk_pixbuf_get_pixels(oriented);

    if (width <= 0 || height <= 0 || src_pixels == NULL ||
        (n_channels != 3 && n_channels != 4)) {
        wlr_log(
            WLR_ERROR,
            "[agildo:wallpaper] Formato de imagem invalido (%dx%d ch=%d) em '%s'",
            width,
            height,
            n_channels,
            path
        );
        g_object_unref(oriented);
        return NULL;
    }

    size_t dst_stride = (size_t)width * 4u;
    if ((size_t)height > SIZE_MAX / dst_stride) {
        g_object_unref(oriented);
        return NULL;
    }

    uint8_t *dst_pixels = malloc(dst_stride * (size_t)height);
    if (dst_pixels == NULL) {
        g_object_unref(oriented);
        return NULL;
    }

    for (int y = 0; y < height; ++y) {
        const guint8 *row = src_pixels + (size_t)y * (size_t)rowstride;
        uint8_t *out = dst_pixels + (size_t)y * dst_stride;
        for (int x = 0; x < width; ++x) {
            const guint8 *px = row + x * n_channels;
            uint32_t r = px[0];
            uint32_t g = px[1];
            uint32_t b = px[2];
            if (n_channels == 4 && px[3] < 255) {
                uint32_t a = px[3];
                uint32_t inv_a = 255u - a;
                r = (r * a + 23u * inv_a) / 255u;
                g = (g * a + 26u * inv_a) / 255u;
                b = (b * a + 31u * inv_a) / 255u;
            }
            out[x * 4 + 0] = (uint8_t)b;
            out[x * 4 + 1] = (uint8_t)g;
            out[x * 4 + 2] = (uint8_t)r;
            out[x * 4 + 3] = 255u;
        }
    }

    g_object_unref(oriented);

    struct AgildoPixelBuffer *buf = calloc(1, sizeof(*buf));
    if (buf == NULL) {
        free(dst_pixels);
        return NULL;
    }
    buf->data = dst_pixels;
    buf->format = DRM_FORMAT_XRGB8888;
    buf->stride = dst_stride;
    wlr_buffer_init(&buf->base, &pixel_buffer_impl, width, height);

    wlr_log(
        WLR_INFO,
        "[agildo:wallpaper] loaded path='%s' size=%dx%d",
        path,
        width,
        height
    );
    return &buf->base;
}

static void update_output_wallpaper(struct AgildoOutput *output) {
    if (output == NULL || output->server == NULL ||
        output->server->destroying || output->server->bg_tree == NULL) {
        return;
    }

    if (output->server->wallpaper_buffer == NULL) {
        if (output->bg_rect != NULL) {
            wlr_scene_node_set_enabled(&output->bg_rect->node, true);
        }
        return;
    }

    int eff_w = 0;
    int eff_h = 0;
    wlr_output_effective_resolution(output->wlr_output, &eff_w, &eff_h);
    if (eff_w <= 0 || eff_h <= 0) {
        return;
    }

    struct wlr_box out_box = {0};
    wlr_output_layout_get_box(output->server->output_layout, output->wlr_output, &out_box);

    if (output->bg_wallpaper == NULL) {
        output->bg_wallpaper = wlr_scene_buffer_create(
            output->server->bg_tree, output->server->wallpaper_buffer
        );
        if (output->bg_wallpaper == NULL) {
            return;
        }
        wlr_scene_buffer_set_filter_mode(
            output->bg_wallpaper, WLR_SCALE_FILTER_BILINEAR
        );
    }

    if (output->bg_rect != NULL) {
        wlr_scene_node_place_above(
            &output->bg_wallpaper->node, &output->bg_rect->node
        );
        wlr_scene_node_set_enabled(&output->bg_rect->node, false);
    }
    wlr_scene_node_set_enabled(&output->bg_wallpaper->node, true);

    double buf_w = (double)output->server->wallpaper_buffer->width;
    double buf_h = (double)output->server->wallpaper_buffer->height;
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

    clamp_fbox_to_dims(&src_box, buf_w, buf_h);
    wlr_scene_buffer_set_source_box(output->bg_wallpaper, &src_box);
    wlr_scene_buffer_set_dest_size(output->bg_wallpaper, eff_w, eff_h);
    wlr_scene_node_set_position(&output->bg_wallpaper->node, out_box.x, out_box.y);
    mark_backdrop_dirty(output->server);

    wlr_log(
        WLR_DEBUG,
        "[agildo:wallpaper] output=%s scale=%.2f dst=(%d,%d %dx%d) src=(%.1f,%.1f %.1fx%.1f)",
        output->wlr_output->name ? output->wlr_output->name : "",
        output->wlr_output->scale,
        out_box.x,
        out_box.y,
        eff_w,
        eff_h,
        src_box.x,
        src_box.y,
        src_box.width,
        src_box.height
    );
}

static bool has_agildo_shell_v2_client(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return false;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &server->agildo_shell_resources, link) {
        if (wl_resource_get_version(client->resource) >= 2) {
            return true;
        }
    }
    return false;
}

static void send_toplevel_thumbnail_to_resource(
    struct AgildoToplevel *toplevel,
    struct wl_resource *resource
) {
    if (toplevel == NULL || resource == NULL ||
        wl_resource_get_version(resource) < 2 ||
        toplevel->thumb_pixels == NULL ||
        toplevel->thumb_width == 0 ||
        toplevel->thumb_height == 0 ||
        toplevel->thumb_stride == 0) {
        return;
    }

    size_t byte_size = (size_t)toplevel->thumb_stride * (size_t)toplevel->thumb_height;
    int fd = memfd_create("agildo-thumb", MFD_CLOEXEC);
    if (fd < 0) {
        return;
    }
    if (ftruncate(fd, (off_t)byte_size) < 0) {
        close(fd);
        return;
    }

    void *mapped = mmap(NULL, byte_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
        close(fd);
        return;
    }
    memcpy(mapped, toplevel->thumb_pixels, byte_size);
    munmap(mapped, byte_size);

    const char *app_id = toplevel->xdg_toplevel->app_id ? toplevel->xdg_toplevel->app_id : "";
    const char *title = toplevel->xdg_toplevel->title ? toplevel->xdg_toplevel->title : "";
    agildo_shell_v1_send_toplevel_thumbnail_frame(
        resource,
        toplevel->id,
        app_id,
        title,
        fd,
        DRM_FORMAT_ARGB8888,
        toplevel->thumb_width,
        toplevel->thumb_height,
        toplevel->thumb_stride
    );
    close(fd);
}

static void broadcast_toplevel_thumbnail(struct AgildoToplevel *toplevel) {
    if (toplevel == NULL || toplevel->server == NULL || toplevel->server->destroying ||
        toplevel->thumb_pixels == NULL) {
        return;
    }
    struct AgildoShellClient *client = NULL;
    wl_list_for_each(client, &toplevel->server->agildo_shell_resources, link) {
        if (wl_resource_get_version(client->resource) >= 2) {
            send_toplevel_thumbnail_to_resource(toplevel, client->resource);
        }
    }
}

static void capture_and_broadcast_toplevel_thumbnail(
    struct AgildoToplevel *toplevel,
    bool force
) {
    if (toplevel == NULL || toplevel->server == NULL ||
        toplevel->server->destroying || !toplevel->mapped) {
        return;
    }

    uint64_t now_ms = monotonic_ms_now();
    if (!force && toplevel->last_thumb_capture_ms > 0 &&
        (now_ms - toplevel->last_thumb_capture_ms) < 350ULL) {
        return;
    }

    struct AgildoToplevelSnapshot snap = {0};
    if (!capture_toplevel_snapshot(toplevel, 480, &snap) || snap.buffer == NULL) {
        return;
    }

    struct wlr_texture *tex =
        wlr_texture_from_buffer(toplevel->server->renderer, snap.buffer);
    if (tex == NULL || tex->width == 0 || tex->height == 0) {
        if (tex != NULL) {
            wlr_texture_destroy(tex);
        }
        wlr_buffer_unlock(snap.buffer);
        return;
    }

    int src_x = (int)floor(snap.src_box.x);
    int src_y = (int)floor(snap.src_box.y);
    int src_w = (int)round(snap.src_box.width);
    int src_h = (int)round(snap.src_box.height);
    if (src_x < 0) src_x = 0;
    if (src_y < 0) src_y = 0;
    if (src_x >= (int)tex->width) src_x = 0;
    if (src_y >= (int)tex->height) src_y = 0;
    if (src_w <= 0 || src_x + src_w > (int)tex->width) {
        src_w = (int)tex->width - src_x;
    }
    if (src_h <= 0 || src_y + src_h > (int)tex->height) {
        src_h = (int)tex->height - src_y;
    }

    if (src_w <= 0 || src_h <= 0) {
        wlr_texture_destroy(tex);
        wlr_buffer_unlock(snap.buffer);
        return;
    }

    size_t src_stride = (size_t)src_w * 4u;
    uint8_t *src_pixels = malloc(src_stride * (size_t)src_h);
    if (src_pixels == NULL) {
        wlr_texture_destroy(tex);
        wlr_buffer_unlock(snap.buffer);
        return;
    }

    bool swap_rb = false;
    struct wlr_texture_read_pixels_options opts_argb = {
        .data = src_pixels,
        .format = DRM_FORMAT_ARGB8888,
        .stride = (uint32_t)src_stride,
        .dst_x = 0,
        .dst_y = 0,
        .src_box = {src_x, src_y, src_w, src_h},
    };
    if (!wlr_texture_read_pixels(tex, &opts_argb)) {
        struct wlr_texture_read_pixels_options opts_abgr = {
            .data = src_pixels,
            .format = DRM_FORMAT_ABGR8888,
            .stride = (uint32_t)src_stride,
            .dst_x = 0,
            .dst_y = 0,
            .src_box = {src_x, src_y, src_w, src_h},
        };
        if (!wlr_texture_read_pixels(tex, &opts_abgr)) {
            free(src_pixels);
            wlr_texture_destroy(tex);
            wlr_buffer_unlock(snap.buffer);
            return;
        }
        swap_rb = true;
    }
    wlr_texture_destroy(tex);
    wlr_buffer_unlock(snap.buffer);

    const int max_w = 240;
    const int max_h = 150;
    int dst_w = src_w;
    int dst_h = src_h;
    if (dst_w > max_w || dst_h > max_h) {
        double scale_w = (double)max_w / (double)src_w;
        double scale_h = (double)max_h / (double)src_h;
        double scale = scale_w < scale_h ? scale_w : scale_h;
        dst_w = (int)round((double)src_w * scale);
        dst_h = (int)round((double)src_h * scale);
    }
    if (dst_w < 16) dst_w = src_w < 16 ? src_w : 16;
    if (dst_h < 16) dst_h = src_h < 16 ? src_h : 16;

    uint32_t dst_stride = (uint32_t)dst_w * 4u;
    size_t dst_bytes = (size_t)dst_stride * (size_t)dst_h;
    if (toplevel->thumb_pixels == NULL ||
        toplevel->thumb_width != (uint32_t)dst_w ||
        toplevel->thumb_height != (uint32_t)dst_h) {
        uint8_t *resized = realloc(toplevel->thumb_pixels, dst_bytes);
        if (resized == NULL) {
            free(src_pixels);
            return;
        }
        toplevel->thumb_pixels = resized;
        toplevel->thumb_width = (uint32_t)dst_w;
        toplevel->thumb_height = (uint32_t)dst_h;
        toplevel->thumb_stride = dst_stride;
    }

    bool force_opaque = snap.is_opaque;

    for (int dy = 0; dy < dst_h; ++dy) {
        int sy0 = (dy * src_h) / dst_h;
        int sy1 = ((dy + 1) * src_h) / dst_h;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        if (sy1 > src_h) sy1 = src_h;

        uint8_t *dst_row = toplevel->thumb_pixels + (size_t)dy * dst_stride;
        for (int dx = 0; dx < dst_w; ++dx) {
            int sx0 = (dx * src_w) / dst_w;
            int sx1 = ((dx + 1) * src_w) / dst_w;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            if (sx1 > src_w) sx1 = src_w;

            uint32_t sum_b = 0;
            uint32_t sum_g = 0;
            uint32_t sum_r = 0;
            uint32_t sum_a = 0;
            uint32_t count = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                const uint8_t *row = src_pixels + (size_t)sy * src_stride;
                for (int sx = sx0; sx < sx1; ++sx) {
                    const uint8_t *p = row + (size_t)sx * 4u;
                    uint32_t c0 = p[0];
                    uint32_t c1 = p[1];
                    uint32_t c2 = p[2];
                    uint32_t ca = force_opaque ? 255u : p[3];
                    sum_b += swap_rb ? c2 : c0;
                    sum_g += c1;
                    sum_r += swap_rb ? c0 : c2;
                    sum_a += ca;
                    count++;
                }
            }

            uint32_t b = sum_b / count;
            uint32_t g = sum_g / count;
            uint32_t r = sum_r / count;
            uint32_t a = sum_a / count;
            if (a < 255u) {
                uint32_t inv_a = 255u - a;
                b += (31u * inv_a) / 255u;
                g += (26u * inv_a) / 255u;
                r += (23u * inv_a) / 255u;
                if (b > 255u) b = 255u;
                if (g > 255u) g = 255u;
                if (r > 255u) r = 255u;
            }
            dst_row[dx * 4 + 0] = (uint8_t)b;
            dst_row[dx * 4 + 1] = (uint8_t)g;
            dst_row[dx * 4 + 2] = (uint8_t)r;
            dst_row[dx * 4 + 3] = 255u;
        }
    }

    free(src_pixels);
    toplevel->last_thumb_capture_ms = now_ms;

    wlr_log(
        WLR_DEBUG,
        "[agildo:thumb] id=%u size=%dx%d force=%d",
        toplevel->id,
        dst_w,
        dst_h,
        force ? 1 : 0
    );
    broadcast_toplevel_thumbnail(toplevel);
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

    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int base_w = geo.width > 0 ? geo.width : 100;
    int base_h = geo.height > 0 ? geo.height : 100;
    struct wlr_box icon_box = get_minimize_target_box(toplevel);

    double start_progress = 0.0;
    enum AgildoAnimKind prev_kind = toplevel->anim_kind;
    if (prev_kind != AGILDO_ANIM_NONE) {
        start_progress = agildo_clamp01(1.0 - toplevel->anim_last_progress);
    }

    toplevel->minimized = minimize;
    toplevel->anim_effect_mode = server->minimize_effect;
    toplevel->anim_duration_ms =
        (toplevel->anim_effect_mode == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) ? 220 : 300;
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
        toplevel->anim_win_box = (struct wlr_box){
            .x = toplevel->anim_restore_x + geo.x,
            .y = toplevel->anim_restore_y + geo.y,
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
                wlr_seat_keyboard_clear_focus(server->seat);
                struct AgildoToplevel *next = find_next_visible_toplevel(server, toplevel);
                if (next != NULL) {
                    focus_toplevel(next);
                }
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
            .x = rx + geo.x,
            .y = ry + geo.y,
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

static void cycle_focus(struct AgildoServer *server) {
    int visible_count = 0;
    struct AgildoToplevel *t = NULL;
    wl_list_for_each(t, &server->toplevels, link) {
        if (t->mapped && !t->minimized) {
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
}

static void desktop_node_at(
    struct AgildoServer *server,
    double lx,
    double ly,
    struct wlr_surface **surface,
    double *sx,
    double *sy,
    struct AgildoToplevel **out_toplevel,
    struct AgildoLayerSurface **out_layer
) {
    *surface = NULL;
    *out_toplevel = NULL;
    *out_layer = NULL;

    struct wlr_scene_node *node =
        wlr_scene_node_at(&server->scene->tree.node, lx, ly, sx, sy);
    if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER) {
        return;
    }

    struct wlr_scene_buffer *scene_buffer = wlr_scene_buffer_from_node(node);
    struct wlr_scene_surface *scene_surface =
        wlr_scene_surface_try_from_buffer(scene_buffer);
    if (scene_surface == NULL) {
        return;
    }

    *surface = scene_surface->surface;

    struct wlr_scene_tree *tree = node->parent;
    while (tree != NULL && tree->node.data == NULL) {
        tree = tree->node.parent;
    }
    if (tree == NULL) {
        return;
    }

    struct AgildoSceneData *tag = (struct AgildoSceneData *)tree->node.data;
    if (tag->kind == AGILDO_NODE_TOPLEVEL) {
        struct AgildoToplevel *candidate = (struct AgildoToplevel *)tag->ptr;
        if (candidate != NULL && candidate->minimized) {
            *surface = NULL;
            return;
        }
        *out_toplevel = candidate;
    } else if (tag->kind == AGILDO_NODE_LAYER) {
        *out_layer = (struct AgildoLayerSurface *)tag->ptr;
    }
}

static void begin_interactive(
    struct AgildoToplevel *toplevel,
    enum AgildoCursorMode mode,
    uint32_t edges,
    bool compositor_initiated
) {
    struct AgildoServer *server = toplevel->server;
    struct wlr_surface *focused_surface = server->seat->pointer_state.focused_surface;

    if (!compositor_initiated &&
        focused_surface != NULL &&
        toplevel->xdg_toplevel->base->surface !=
            wlr_surface_get_root_surface(focused_surface)) {
        return;
    }

    cancel_toplevel_open_animation(toplevel, true);
    cancel_toplevel_morph_animation(toplevel, true);

    server->grab_maximized_pending = false;
    if (toplevel->maximized) {
        if (mode == AGILDO_CURSOR_RESIZE) {
            return;
        }
        server->grabbed_toplevel = toplevel;
        server->cursor_mode = mode;
        server->compositor_grab = compositor_initiated;
        server->grab_maximized_pending = true;
        server->grab_start_x = server->cursor->x;
        server->grab_start_y = server->cursor->y;
        server->grab_x = server->cursor->x - toplevel->scene_tree->node.x;
        server->grab_y = server->cursor->y - toplevel->scene_tree->node.y;
        return;
    }

    server->grabbed_toplevel = toplevel;
    server->cursor_mode = mode;
    server->compositor_grab = compositor_initiated;

    if (mode == AGILDO_CURSOR_MOVE) {
        server->grab_x = server->cursor->x - toplevel->scene_tree->node.x;
        server->grab_y = server->cursor->y - toplevel->scene_tree->node.y;
    } else if (mode == AGILDO_CURSOR_RESIZE) {
        struct wlr_box vis = {0};
        if (!get_toplevel_visible_box(toplevel, &vis)) {
            reset_cursor_mode(server);
            return;
        }
        double border_x = vis.x + ((edges & WLR_EDGE_RIGHT) ? vis.width : 0);
        double border_y = vis.y + ((edges & WLR_EDGE_BOTTOM) ? vis.height : 0);
        server->grab_x = server->cursor->x - border_x;
        server->grab_y = server->cursor->y - border_y;

        server->grab_geobox = vis;
        server->resize_edges = edges;
    }
}

static void process_cursor_move(struct AgildoServer *server) {
    struct AgildoToplevel *toplevel = server->grabbed_toplevel;
    if (toplevel == NULL) {
        reset_cursor_mode(server);
        return;
    }

    if (server->grab_maximized_pending) {
        double dx = server->cursor->x - server->grab_start_x;
        double dy = server->cursor->y - server->grab_start_y;
        if (dx * dx + dy * dy < 64.0) {
            return;
        }
        server->grab_maximized_pending = false;
        if (toplevel->maximized) {
            if (server->topbar_reveal.pushed_toplevel == toplevel) {
                reset_topbar_reveal(server, "drag_unmaximize");
            }
            struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
            int cur_w = geo.width > 0 ? geo.width : 800;
            struct wlr_box work = {0};
            get_toplevel_work_area(toplevel, &work, NULL);

            int rw = 0;
            int rh = 0;
            if (toplevel->has_saved_geometry &&
                toplevel->saved_geometry.width >= 100 &&
                toplevel->saved_geometry.height >= 100) {
                rw = toplevel->saved_geometry.width;
                rh = toplevel->saved_geometry.height;
            } else {
                const struct AgildoSavedWindowPos *persisted = find_saved_position(
                    server, toplevel->xdg_toplevel->app_id
                );
                if (persisted != NULL && persisted->width >= 100 && persisted->height >= 100) {
                    rw = persisted->width;
                    rh = persisted->height;
                } else if (work.width > 0 && work.height > 0) {
                    rw = (work.width * 3) / 4;
                    rh = (work.height * 3) / 4;
                } else {
                    rw = 960;
                    rh = 640;
                }
            }
            double ratio = agildo_clamp01(
                (server->cursor->x - (double)toplevel->scene_tree->node.x) / (double)cur_w
            );

            toplevel->maximized = false;
            wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, false);
            wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, rw, rh);
            if (toplevel->foreign_handle != NULL) {
                wlr_foreign_toplevel_handle_v1_set_maximized(toplevel->foreign_handle, false);
            }
            server->grab_x = ratio * (double)rw;
            server->grab_y = 18.0;
            update_dock_occlusion(server);
            broadcast_focused_toplevel(server);
            sync_topbar_reveal_state(server);
        }
    }

    int nx = (int)(server->cursor->x - server->grab_x);
    int ny = (int)(server->cursor->y - server->grab_y);
    clamp_toplevel_position(toplevel, &nx, &ny, true);

    wlr_scene_node_set_position(&toplevel->scene_tree->node, nx, ny);
    update_dock_occlusion(server);
    mark_backdrop_dirty(server);
}

static void process_cursor_resize(struct AgildoServer *server) {
    struct AgildoToplevel *toplevel = server->grabbed_toplevel;
    if (toplevel == NULL) {
        reset_cursor_mode(server);
        return;
    }

    double border_x = server->cursor->x - server->grab_x;
    double border_y = server->cursor->y - server->grab_y;
    int new_left = server->grab_geobox.x;
    int new_right = server->grab_geobox.x + server->grab_geobox.width;
    int new_top = server->grab_geobox.y;
    int new_bottom = server->grab_geobox.y + server->grab_geobox.height;

    const int min_size = 100;
    bool clamped = false;

    struct wlr_box work = {0};
    struct wlr_box full = {0};
    bool has_work = !toplevel->fullscreen && get_toplevel_work_area(toplevel, &work, &full);
    int work_right = work.x + work.width;
    int work_bottom = work.y + work.height;
    int full_right = full.x + full.width;
    int full_bottom = full.y + full.height;

    if (server->resize_edges & WLR_EDGE_TOP) {
        new_top = (int)border_y;
        if (has_work && new_top < work.y) {
            new_top = work.y;
            clamped = true;
        }
        if (new_top >= new_bottom - min_size) {
            new_top = new_bottom - min_size;
        }
    } else if (server->resize_edges & WLR_EDGE_BOTTOM) {
        new_bottom = (int)border_y;
        if (has_work && work_bottom < full_bottom && new_bottom > work_bottom) {
            new_bottom = work_bottom;
            clamped = true;
        }
        if (new_bottom <= new_top + min_size) {
            new_bottom = new_top + min_size;
        }
    }

    if (server->resize_edges & WLR_EDGE_LEFT) {
        new_left = (int)border_x;
        if (has_work && work.x > full.x && new_left < work.x) {
            new_left = work.x;
            clamped = true;
        }
        if (new_left >= new_right - min_size) {
            new_left = new_right - min_size;
        }
    } else if (server->resize_edges & WLR_EDGE_RIGHT) {
        new_right = (int)border_x;
        if (has_work && work_right < full_right && new_right > work_right) {
            new_right = work_right;
            clamped = true;
        }
        if (new_right <= new_left + min_size) {
            new_right = new_left + min_size;
        }
    }

    wlr_scene_node_set_position(&toplevel->scene_tree->node, new_left, new_top);

    int new_width = new_right - new_left;
    int new_height = new_bottom - new_top;
    if (clamped) {
        struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
        struct wlr_surface *surf = toplevel->xdg_toplevel->base->surface;
        const char *app_id = (toplevel->xdg_toplevel->app_id != NULL)
            ? toplevel->xdg_toplevel->app_id
            : "";
        int sw = surf != NULL ? surf->current.width : 0;
        int sh = surf != NULL ? surf->current.height : 0;
        int dock_top = get_effective_dock_top(server, work_bottom);
        wlr_log(
            WLR_DEBUG,
            "[agildo:collision] id=%u mode=resize app_id='%s' node=(%d,%d) geo=(%d,%d %dx%d) surf=(%dx%d) dock_top=%d work=(%d,%d %dx%d) size=(%dx%d)",
            toplevel->id,
            app_id,
            new_left,
            new_top,
            geo.x,
            geo.y,
            geo.width,
            geo.height,
            sw,
            sh,
            dock_top,
            work.x,
            work.y,
            work.width,
            work.height,
            new_width,
            new_height
        );
    }

    wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, new_width, new_height);
    update_dock_occlusion(server);
    mark_backdrop_dirty(server);
}

static void process_cursor_motion(struct AgildoServer *server, uint32_t time) {
    if (server->cursor_mode == AGILDO_CURSOR_MOVE) {
        process_cursor_move(server);
        return;
    }
    if (server->cursor_mode == AGILDO_CURSOR_RESIZE) {
        process_cursor_resize(server);
        return;
    }

    sync_topbar_reveal_state(server);

    double sx = 0.0;
    double sy = 0.0;
    struct wlr_seat *seat = server->seat;
    struct wlr_surface *surface = NULL;
    struct AgildoToplevel *toplevel = NULL;
    struct AgildoLayerSurface *layer = NULL;
    desktop_node_at(
        server, server->cursor->x, server->cursor->y, &surface, &sx, &sy, &toplevel, &layer
    );

    if (surface == NULL) {
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
        wlr_seat_pointer_clear_focus(seat);
        return;
    }

    wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
    wlr_seat_pointer_notify_motion(seat, time, sx, sy);
}

static void server_cursor_motion(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, cursor_motion);
    struct wlr_pointer_motion_event *event = data;
    wlr_cursor_move(server->cursor, &event->pointer->base, event->delta_x, event->delta_y);
    process_cursor_motion(server, event->time_msec);
}

static void server_cursor_motion_absolute(struct wl_listener *listener, void *data) {
    struct AgildoServer *server =
        wl_container_of(listener, server, cursor_motion_absolute);
    struct wlr_pointer_motion_absolute_event *event = data;
    wlr_cursor_warp_absolute(server->cursor, &event->pointer->base, event->x, event->y);
    process_cursor_motion(server, event->time_msec);
}

static uint32_t compute_resize_edges(
    struct AgildoToplevel *toplevel,
    double cursor_x,
    double cursor_y
) {
    struct wlr_box vis = {0};
    if (!get_toplevel_visible_box(toplevel, &vis)) {
        return 0;
    }
    double mid_x = vis.x + vis.width * 0.5;
    double mid_y = vis.y + vis.height * 0.5;

    uint32_t edges = 0;
    edges |= (cursor_x < mid_x) ? WLR_EDGE_LEFT : WLR_EDGE_RIGHT;
    edges |= (cursor_y < mid_y) ? WLR_EDGE_TOP : WLR_EDGE_BOTTOM;
    return edges;
}

static void server_cursor_button(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, cursor_button);
    struct wlr_pointer_button_event *event = data;

    if (event->state == WL_POINTER_BUTTON_STATE_RELEASED) {
        if (server->cursor_mode != AGILDO_CURSOR_PASSTHROUGH) {
            bool was_compositor_grab = server->compositor_grab;
            if ((server->cursor_mode == AGILDO_CURSOR_MOVE ||
                 server->cursor_mode == AGILDO_CURSOR_RESIZE) &&
                server->grabbed_toplevel != NULL) {
                save_toplevel_geometry(server->grabbed_toplevel);
            }
            reset_cursor_mode(server);
            wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
            if (was_compositor_grab) {
                return;
            }
        }
        wlr_seat_pointer_notify_button(
            server->seat, event->time_msec, event->button, event->state
        );
        return;
    }

    double sx = 0.0;
    double sy = 0.0;
    struct wlr_surface *surface = NULL;
    struct AgildoToplevel *toplevel = NULL;
    struct AgildoLayerSurface *layer = NULL;
    desktop_node_at(
        server, server->cursor->x, server->cursor->y, &surface, &sx, &sy, &toplevel, &layer
    );

    dismiss_xdg_popups_outside(server, surface);

    bool click_in_xdg_popup = (surface != NULL &&
        wlr_xdg_popup_try_from_wlr_surface(wlr_surface_get_root_surface(surface)) != NULL);

    if (layer != NULL) {
        if (layer->layer_surface->current.keyboard_interactive ==
                ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND ||
            layer->layer_surface->current.keyboard_interactive ==
                ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
            focus_layer_surface(layer);
        }
    } else if (toplevel != NULL) {
        if (!click_in_xdg_popup) {
            broadcast_dismiss_popups(server, 2);
            if (find_exclusive_layer(server) == NULL) {
                focus_toplevel(toplevel);
            }

            struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
            uint32_t mods = keyboard != NULL ? wlr_keyboard_get_modifiers(keyboard) : 0;

            if ((mods & WLR_MODIFIER_ALT) != 0) {
                if (event->button == BTN_LEFT) {
                    begin_interactive(toplevel, AGILDO_CURSOR_MOVE, 0, true);
                    return;
                }
                if (event->button == BTN_RIGHT) {
                    uint32_t edges =
                        compute_resize_edges(toplevel, server->cursor->x, server->cursor->y);
                    begin_interactive(toplevel, AGILDO_CURSOR_RESIZE, edges, true);
                    return;
                }
            }
        }
    } else if (find_exclusive_layer(server) == NULL) {
        unfocus_desktop(server);
    }

    wlr_seat_pointer_notify_button(
        server->seat, event->time_msec, event->button, event->state
    );
}

static void server_cursor_axis(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, cursor_axis);
    struct wlr_pointer_axis_event *event = data;
    wlr_seat_pointer_notify_axis(
        server->seat,
        event->time_msec,
        event->orientation,
        event->delta,
        event->delta_discrete,
        event->source,
        event->relative_direction
    );
}

static void server_cursor_frame(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, cursor_frame);
    wlr_seat_pointer_notify_frame(server->seat);
}

static void seat_request_cursor(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, request_cursor);
    struct wlr_seat_pointer_request_set_cursor_event *event = data;
    struct wlr_seat_client *focused_client = server->seat->pointer_state.focused_client;

    if (focused_client == event->seat_client) {
        wlr_cursor_set_surface(
            server->cursor, event->surface, event->hotspot_x, event->hotspot_y
        );
    }
}

static void seat_request_set_selection(struct wl_listener *listener, void *data) {
    struct AgildoServer *server =
        wl_container_of(listener, server, request_set_selection);
    struct wlr_seat_request_set_selection_event *event = data;
    wlr_seat_set_selection(server->seat, event->source, event->serial);
}

static void seat_request_set_primary_selection(struct wl_listener *listener, void *data) {
    struct AgildoServer *server =
        wl_container_of(listener, server, request_set_primary_selection);
    struct wlr_seat_request_set_primary_selection_event *event = data;
    wlr_seat_set_primary_selection(server->seat, event->source, event->serial);
}

static void spawn_terminal(void) {
    pid_t pid = fork();
    if (pid == 0) {
        pid_t gc = fork();
        if (gc == 0) {
            setsid();
            unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
            unsetenv("KDE_FULL_SESSION");
            unsetenv("KDE_SESSION_VERSION");
            unsetenv("SWAYSOCK");
            unsetenv("DESKTOP_SESSION");
            setenv("XDG_SESSION_TYPE", "wayland", 1);
            setenv("XDG_CURRENT_DESKTOP", "agildo", 1);
            setenv("QT_QPA_PLATFORM", "wayland", 1);
            if (getenv("QT_QPA_PLATFORMTHEME") == NULL) {
                setenv("QT_QPA_PLATFORMTHEME", "kde", 1);
            }
            execl(
                "/bin/sh",
                "/bin/sh",
                "-c",
                "command -v foot >/dev/null 2>&1 && exec foot || exec konsole",
                (char *)NULL
            );
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, NULL, 0);
    }
}

static bool handle_keybinding(struct AgildoServer *server, uint32_t mods, xkb_keysym_t sym) {
    if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
        if (server->session != NULL) {
            unsigned vt = (unsigned)(sym - XKB_KEY_XF86Switch_VT_1 + 1);
            wlr_log(WLR_INFO, "[agildo:vt] Trocando para VT %u", vt);
            wlr_session_change_vt(server->session, vt);
            return true;
        }
        return false;
    }

    bool alt = (mods & WLR_MODIFIER_ALT) != 0;
    bool shift = (mods & WLR_MODIFIER_SHIFT) != 0;

    if (alt && !shift && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter)) {
        wlr_log(WLR_INFO, "[agildo:terminal] Abrindo terminal via Alt+Enter");
        spawn_terminal();
        return true;
    }

    if (alt && shift && (sym == XKB_KEY_q || sym == XKB_KEY_Q)) {
        wlr_log(WLR_INFO, "[agildo:quit] Atalho Alt+Shift+Q acionado: encerrando compositor.");
        wl_display_terminate(server->wl_display);
        return true;
    }

    if ((alt && shift && (sym == XKB_KEY_c || sym == XKB_KEY_C)) ||
        (alt && sym == XKB_KEY_F4)) {
        if (server->focused_toplevel != NULL) {
            wlr_log(
                WLR_DEBUG,
                "[agildo:close] Solicitando fechamento da janela id=%u",
                server->focused_toplevel->id
            );
            wlr_xdg_toplevel_send_close(server->focused_toplevel->xdg_toplevel);
        }
        return true;
    }

    if (alt && !shift && (sym == XKB_KEY_m || sym == XKB_KEY_M)) {
        if (server->focused_toplevel != NULL) {
            set_toplevel_maximized(
                server->focused_toplevel, !server->focused_toplevel->maximized
            );
        }
        return true;
    }

    if ((alt && (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab)) ||
        (alt && !shift && (sym == XKB_KEY_j || sym == XKB_KEY_J))) {
        cycle_focus(server);
        return true;
    }

    return false;
}

static void keyboard_handle_modifiers(struct wl_listener *listener, void *data) {
    struct AgildoKeyboard *keyboard = wl_container_of(listener, keyboard, modifiers);
    wlr_seat_set_keyboard(keyboard->server->seat, keyboard->wlr_keyboard);
    wlr_seat_keyboard_notify_modifiers(
        keyboard->server->seat, &keyboard->wlr_keyboard->modifiers
    );
}

static void keyboard_handle_key(struct wl_listener *listener, void *data) {
    struct AgildoKeyboard *keyboard = wl_container_of(listener, keyboard, key);
    struct AgildoServer *server = keyboard->server;
    struct wlr_keyboard_key_event *event = data;
    struct wlr_seat *seat = server->seat;

    uint32_t keycode = event->keycode + 8;
    const xkb_keysym_t *syms = NULL;
    int nsyms = xkb_state_key_get_syms(keyboard->wlr_keyboard->xkb_state, keycode, &syms);

    bool handled = false;
    uint32_t modifiers = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard);
    if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        for (int i = 0; i < nsyms; ++i) {
            if (handle_keybinding(server, modifiers, syms[i])) {
                handled = true;
                break;
            }
        }
        if (!handled && (modifiers & WLR_MODIFIER_ALT) != 0 &&
            keyboard->wlr_keyboard->keymap != NULL) {
            const xkb_keysym_t *base_syms = NULL;
            int nbase = xkb_keymap_key_get_syms_by_level(
                keyboard->wlr_keyboard->keymap, keycode, 0, 0, &base_syms
            );
            for (int i = 0; i < nbase; ++i) {
                if (handle_keybinding(server, modifiers, base_syms[i])) {
                    handled = true;
                    break;
                }
            }
        }
    }

    if (!handled) {
        wlr_seat_set_keyboard(seat, keyboard->wlr_keyboard);
        wlr_seat_keyboard_notify_key(seat, event->time_msec, event->keycode, event->state);
    }
}

static void keyboard_handle_destroy(struct wl_listener *listener, void *data) {
    struct AgildoKeyboard *keyboard = wl_container_of(listener, keyboard, destroy);
    wl_list_remove(&keyboard->modifiers.link);
    wl_list_remove(&keyboard->key.link);
    wl_list_remove(&keyboard->destroy.link);
    wl_list_remove(&keyboard->link);
    free(keyboard);
}

static void server_new_keyboard(
    struct AgildoServer *server,
    struct wlr_input_device *device
) {
    struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);
    struct AgildoKeyboard *keyboard = calloc(1, sizeof(*keyboard));
    if (keyboard == NULL) {
        return;
    }

    keyboard->server = server;
    keyboard->wlr_keyboard = wlr_keyboard;

    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_keymap *keymap = NULL;
    if (context != NULL) {
        struct xkb_rule_names rules = {
            .model = server->xkb_model,
            .layout = server->xkb_layout ? server->xkb_layout : "br",
            .variant = server->xkb_variant,
            .options = server->xkb_options,
        };
        keymap = xkb_keymap_new_from_names(context, &rules, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (keymap == NULL) {
            wlr_log(
                WLR_ERROR,
                "Falha ao carregar keymap XKB (layout=%s, model=%s); tentando padrao.",
                rules.layout,
                rules.model ? rules.model : "(null)"
            );
            keymap = xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
        }
    }

    if (keymap != NULL) {
        wlr_keyboard_set_keymap(wlr_keyboard, keymap);
        xkb_keymap_unref(keymap);
    }
    if (context != NULL) {
        xkb_context_unref(context);
    }

    wlr_keyboard_set_repeat_info(
        wlr_keyboard,
        server->repeat_rate > 0 ? server->repeat_rate : 25,
        server->repeat_delay > 0 ? server->repeat_delay : 600
    );

    keyboard->modifiers.notify = keyboard_handle_modifiers;
    wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);

    keyboard->key.notify = keyboard_handle_key;
    wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);

    keyboard->destroy.notify = keyboard_handle_destroy;
    wl_signal_add(&device->events.destroy, &keyboard->destroy);

    wlr_seat_set_keyboard(server->seat, wlr_keyboard);
    wl_list_insert(&server->keyboards, &keyboard->link);
}

static void server_new_pointer(
    struct AgildoServer *server,
    struct wlr_input_device *device
) {
    wlr_cursor_attach_input_device(server->cursor, device);
    wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
}

static void server_new_input(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, new_input);
    struct wlr_input_device *device = data;

    switch (device->type) {
    case WLR_INPUT_DEVICE_KEYBOARD:
        server_new_keyboard(server, device);
        break;
    case WLR_INPUT_DEVICE_POINTER:
        server_new_pointer(server, device);
        break;
    default:
        break;
    }

    uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
    if (!wl_list_empty(&server->keyboards)) {
        caps |= WL_SEAT_CAPABILITY_KEYBOARD;
    }
    wlr_seat_set_capabilities(server->seat, caps);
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

static void arrange_layers(struct AgildoOutput *output) {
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
    }

    if (server->topbar_reveal.state != AGILDO_TOPBAR_IDLE &&
        server->topbar_reveal.output == output) {
        if (find_maximized_dodge_toplevel(server, NULL, NULL) != NULL) {
            apply_topbar_reveal_positions(server);
        } else {
            reset_topbar_reveal(server, "arrange_layers");
        }
    } else if (server->topbar_reveal.state == AGILDO_TOPBAR_IDLE &&
               find_maximized_dodge_toplevel(server, NULL, NULL) != NULL) {
        sync_topbar_reveal_state(server);
    }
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
    if (server->topbar_reveal.topbar == layer) {
        reset_topbar_reveal(server, "topbar_unmap");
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
    if (server->topbar_reveal.topbar == layer) {
        reset_topbar_reveal(server, "topbar_destroy");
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

static void unconstrain_xdg_popup(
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

static void server_new_layer_surface(struct wl_listener *listener, void *data) {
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

static void update_output_manager_config(struct AgildoServer *server) {
    if (server->destroying || server->output_manager == NULL) {
        return;
    }

    struct wlr_output_configuration_v1 *config = wlr_output_configuration_v1_create();
    if (config == NULL) {
        return;
    }

    struct AgildoOutput *output = NULL;
    wl_list_for_each(output, &server->outputs, link) {
        struct wlr_output_configuration_head_v1 *head =
            wlr_output_configuration_head_v1_create(config, output->wlr_output);
        if (head == NULL) {
            wlr_output_configuration_v1_destroy(config);
            return;
        }

        struct wlr_output_layout_output *l_output =
            wlr_output_layout_get(server->output_layout, output->wlr_output);
        if (l_output != NULL) {
            head->state.x = l_output->x;
            head->state.y = l_output->y;
        }
    }

    wlr_output_manager_v1_set_configuration(server->output_manager, config);
}

static void apply_or_test_output_config(
    struct AgildoServer *server,
    struct wlr_output_configuration_v1 *config,
    bool apply
) {
    size_t states_len = 0;
    struct wlr_backend_output_state *states =
        wlr_output_configuration_v1_build_state(config, &states_len);
    if (states == NULL && states_len > 0) {
        wlr_output_configuration_v1_send_failed(config);
        wlr_output_configuration_v1_destroy(config);
        return;
    }

    bool ok = true;
    if (states_len > 0) {
        ok = apply
            ? wlr_backend_commit(server->backend, states, states_len)
            : wlr_backend_test(server->backend, states, states_len);
        for (size_t i = 0; i < states_len; ++i) {
            wlr_output_state_finish(&states[i].base);
        }
    }
    free(states);

    if (ok && apply) {
        struct wlr_output_configuration_head_v1 *head = NULL;
        wl_list_for_each(head, &config->heads, link) {
            struct wlr_output *wlr_output = head->state.output;
            if (head->state.enabled) {
                wlr_output_layout_add(
                    server->output_layout, wlr_output, head->state.x, head->state.y
                );
            } else {
                wlr_output_layout_remove(server->output_layout, wlr_output);
            }

            if (wlr_output->data != NULL) {
                struct AgildoOutput *output = (struct AgildoOutput *)wlr_output->data;
                if (output->bg_rect != NULL) {
                    int eff_w = 0;
                    int eff_h = 0;
                    wlr_output_effective_resolution(wlr_output, &eff_w, &eff_h);
                    wlr_scene_rect_set_size(output->bg_rect, eff_w, eff_h);
                    wlr_scene_node_set_position(
                        &output->bg_rect->node, head->state.x, head->state.y
                    );
                }
                update_output_wallpaper(output);
                arrange_layers(output);
            }
        }
        update_output_manager_config(server);
    }

    if (ok) {
        wlr_output_configuration_v1_send_succeeded(config);
    } else {
        wlr_output_configuration_v1_send_failed(config);
    }
    wlr_output_configuration_v1_destroy(config);
}

static void handle_output_manager_apply(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, output_manager_apply);
    apply_or_test_output_config(server, data, true);
}

static void handle_output_manager_test(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, output_manager_test);
    apply_or_test_output_config(server, data, false);
}

static void handle_output_layout_change(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, output_layout_change);
    if (!server->destroying) {
        struct AgildoOutput *output = NULL;
        wl_list_for_each(output, &server->outputs, link) {
            struct wlr_box out_box = {0};
            wlr_output_layout_get_box(server->output_layout, output->wlr_output, &out_box);
            if (output->bg_rect != NULL) {
                wlr_scene_node_set_position(&output->bg_rect->node, out_box.x, out_box.y);
            }
            update_output_wallpaper(output);
        }
    }
    update_output_manager_config(server);
}

static bool tick_toplevel_animations(
    struct AgildoServer *server,
    const struct timespec *now
) {
    if (server == NULL || server->destroying) {
        return false;
    }

    bool any_active = false;
    struct AgildoToplevel *toplevel = NULL;
    struct AgildoToplevel *tmp = NULL;
    wl_list_for_each_safe(toplevel, tmp, &server->toplevels, link) {
        if (toplevel->anim_kind == AGILDO_ANIM_NONE) {
            continue;
        }

        if (!toplevel->anim_clock_started) {
            toplevel->anim_start = *now;
            toplevel->anim_clock_started = true;
            double first_t = toplevel->anim_start_progress;
            if (first_t < 0.03) {
                first_t = 0.03;
            }
            apply_toplevel_genie_progress(toplevel, first_t);
            any_active = true;
            continue;
        }

        double elapsed_ms =
            (double)(now->tv_sec - toplevel->anim_start.tv_sec) * 1000.0 +
            (double)(now->tv_nsec - toplevel->anim_start.tv_nsec) / 1000000.0;
        int duration = toplevel->anim_duration_ms > 0 ? toplevel->anim_duration_ms : 300;
        double span = 1.0 - toplevel->anim_start_progress;
        if (span < 0.01) {
            span = 0.01;
        }
        double rem_duration = (double)duration * span;
        double t = toplevel->anim_start_progress + span * (elapsed_ms / rem_duration);

        if (t >= 1.0) {
            enum AgildoAnimKind finished_kind = toplevel->anim_kind;
            cancel_toplevel_animation(toplevel);
            wlr_scene_node_set_position(
                &toplevel->scene_tree->node,
                toplevel->anim_restore_x,
                toplevel->anim_restore_y
            );
            if (finished_kind == AGILDO_ANIM_MINIMIZING) {
                wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
            } else {
                wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);
                wlr_scene_node_raise_to_top(&toplevel->scene_tree->node);
                update_toplevel_backdrop(toplevel);
            }
            wlr_log(
                WLR_DEBUG,
                "[agildo:anim] id=%u type=%s done",
                toplevel->id,
                finished_kind == AGILDO_ANIM_MINIMIZING ? "minimize" : "restore"
            );
        } else {
            apply_toplevel_genie_progress(toplevel, t);
            any_active = true;
        }
    }

    struct AgildoOpenAnim *oanim = NULL;
    struct AgildoOpenAnim *otmp = NULL;
    wl_list_for_each_safe(oanim, otmp, &server->open_anims, link) {
        if (!oanim->clock_started) {
            oanim->start_time = *now;
            oanim->clock_started = true;
            any_active = true;
            continue;
        }

        double elapsed_ms =
            (double)(now->tv_sec - oanim->start_time.tv_sec) * 1000.0 +
            (double)(now->tv_nsec - oanim->start_time.tv_nsec) / 1000000.0;
        double duration = oanim->duration_ms > 0 ? (double)oanim->duration_ms : 160.0;
        double t = agildo_clamp01(elapsed_ms / duration);
        if (t >= 1.0) {
            uint32_t oid = oanim->toplevel != NULL ? oanim->toplevel->id : 0;
            wlr_log(WLR_DEBUG, "[agildo:open_anim] id=%u done", oid);
            if (oanim->toplevel != NULL) {
                cancel_toplevel_open_animation(oanim->toplevel, true);
            } else {
                destroy_open_anim(oanim);
            }
            continue;
        }

        double inv = 1.0 - t;
        double eased = 1.0 - inv * inv * inv;
        apply_open_anim_progress(oanim, eased);
        any_active = true;
    }

    uint64_t now_ms =
        (uint64_t)now->tv_sec * 1000ULL + (uint64_t)(now->tv_nsec / 1000000L);
    struct AgildoMorphAnim *manim = NULL;
    struct AgildoMorphAnim *mtmp = NULL;
    wl_list_for_each_safe(manim, mtmp, &server->morph_anims, link) {
        if (manim->state == AGILDO_MORPH_WAITING_COMMIT) {
            if (manim->wait_start_ms > 0 &&
                (now_ms - manim->wait_start_ms) >= (uint64_t)manim->wait_timeout_ms) {
                begin_morph_animation_phase(manim, true);
            }
            any_active = true;
            continue;
        }

        if (!manim->clock_started) {
            manim->start_time = *now;
            manim->clock_started = true;
            any_active = true;
            continue;
        }

        double elapsed_ms =
            (double)(now->tv_sec - manim->start_time.tv_sec) * 1000.0 +
            (double)(now->tv_nsec - manim->start_time.tv_nsec) / 1000000.0;
        double duration = manim->duration_ms > 0 ? (double)manim->duration_ms : 160.0;
        double t = agildo_clamp01(elapsed_ms / duration);
        if (t >= 1.0) {
            uint32_t mid = manim->toplevel != NULL ? manim->toplevel->id : 0;
            wlr_log(
                WLR_DEBUG,
                "[agildo:morph_anim] id=%u type=%s done",
                mid,
                manim->is_maximize ? "maximize" : "unmaximize"
            );
            if (manim->toplevel != NULL) {
                cancel_toplevel_morph_animation(manim->toplevel, true);
            } else {
                destroy_morph_anim(manim);
            }
            continue;
        }

        double inv = 1.0 - t;
        double eased = 1.0 - inv * inv * inv;
        apply_morph_anim_progress(manim, eased);
        any_active = true;
    }

    struct AgildoCloseAnim *canim = NULL;
    struct AgildoCloseAnim *ctmp = NULL;
    wl_list_for_each_safe(canim, ctmp, &server->close_anims, link) {
        if (!canim->clock_started) {
            canim->start_time = *now;
            canim->clock_started = true;
            any_active = true;
            continue;
        }

        double elapsed_ms =
            (double)(now->tv_sec - canim->start_time.tv_sec) * 1000.0 +
            (double)(now->tv_nsec - canim->start_time.tv_nsec) / 1000000.0;
        double duration = canim->duration_ms > 0 ? (double)canim->duration_ms : 160.0;
        double t = agildo_clamp01(elapsed_ms / duration);
        if (t >= 1.0) {
            wlr_log(WLR_DEBUG, "[agildo:close_anim] done");
            destroy_close_anim(canim);
            continue;
        }

        double inv = 1.0 - t;
        double eased = 1.0 - inv * inv * inv;
        double scale = 1.0 - 0.06 * eased;
        float alpha = (float)(1.0 - eased);
        int nw = (int)round((double)canim->start_box.width * scale);
        int nh = (int)round((double)canim->start_box.height * scale);
        if (nw < 1) nw = 1;
        if (nh < 1) nh = 1;
        int nx = canim->start_box.x + (canim->start_box.width - nw) / 2;
        int ny = canim->start_box.y + (canim->start_box.height - nh) / 2;

        if (canim->tree != NULL) {
            wlr_scene_node_set_position(&canim->tree->node, nx, ny);
        }
        if (canim->scene_buf != NULL) {
            wlr_scene_buffer_set_dest_size(canim->scene_buf, nw, nh);
            wlr_scene_buffer_set_opacity(canim->scene_buf, alpha);
        } else if (canim->fallback_rect != NULL) {
            wlr_scene_rect_set_size(canim->fallback_rect, nw, nh);
            const float col[4] = {0.10f * alpha, 0.11f * alpha, 0.14f * alpha, alpha};
            wlr_scene_rect_set_color(canim->fallback_rect, col);
        }
        any_active = true;
    }

    if (server->topbar_reveal.state == AGILDO_TOPBAR_REVEALING ||
        server->topbar_reveal.state == AGILDO_TOPBAR_RETRACTING) {
        struct AgildoTopbarReveal *tr = &server->topbar_reveal;
        if (!tr->clock_started) {
            tr->anim_start = *now;
            tr->clock_started = true;
            any_active = true;
        } else {
            double elapsed_ms =
                (double)(now->tv_sec - tr->anim_start.tv_sec) * 1000.0 +
                (double)(now->tv_nsec - tr->anim_start.tv_nsec) / 1000000.0;
            double duration = tr->duration_ms > 0 ? (double)tr->duration_ms : 180.0;
            double t = agildo_clamp01(elapsed_ms / duration);
            if (t >= 1.0) {
                tr->offset_y = tr->target_offset;
                bool revealed = (tr->state == AGILDO_TOPBAR_REVEALING);
                tr->state = revealed ? AGILDO_TOPBAR_REVEALED : AGILDO_TOPBAR_HIDDEN;
                tr->clock_started = false;
                apply_topbar_reveal_positions(server);
                uint32_t tid = tr->pushed_toplevel != NULL ? tr->pushed_toplevel->id : 0;
                wlr_log(
                    WLR_DEBUG,
                    "[agildo:topbar_reveal] id=%u %s",
                    tid,
                    revealed ? "revealed" : "hidden"
                );
                if (server->cursor_mode == AGILDO_CURSOR_PASSTHROUGH) {
                    process_cursor_motion(server, (uint32_t)now_ms);
                }
            } else {
                double inv = 1.0 - t;
                double eased = 1.0 - inv * inv * inv;
                tr->offset_y = tr->start_offset +
                    (tr->target_offset - tr->start_offset) * eased;
                apply_topbar_reveal_positions(server);
                any_active = true;
            }
        }
    }

    if (any_active) {
        mark_backdrop_dirty(server);
    }

    return any_active;
}

struct AgildoFrameDoneCtx {
    struct timespec now;
};

static void send_surface_frame_done_cb(
    struct wlr_surface *surface,
    int sx,
    int sy,
    void *data
) {
    (void)sx;
    (void)sy;
    const struct AgildoFrameDoneCtx *ctx = data;
    if (surface != NULL) {
        wlr_surface_send_frame_done(surface, &ctx->now);
    }
}

static void output_frame(struct wl_listener *listener, void *data) {
    struct AgildoOutput *output = wl_container_of(listener, output, frame);
    struct wlr_scene *scene = output->server->scene;
    struct wlr_scene_output *scene_output =
        wlr_scene_get_scene_output(scene, output->wlr_output);
    if (scene_output == NULL) {
        return;
    }

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    bool animating = tick_toplevel_animations(output->server, &now);

    update_output_blur_regions(output);
    wlr_scene_output_commit(scene_output, NULL);

    clock_gettime(CLOCK_MONOTONIC, &now);
    wlr_scene_output_send_frame_done(scene_output, &now);

    struct AgildoFrameDoneCtx fctx = {.now = now};
    struct AgildoMorphAnim *manim = NULL;
    wl_list_for_each(manim, &output->server->morph_anims, link) {
        if (manim->state == AGILDO_MORPH_WAITING_COMMIT &&
            manim->toplevel != NULL &&
            manim->toplevel->xdg_toplevel != NULL &&
            manim->toplevel->xdg_toplevel->base != NULL &&
            get_toplevel_output(manim->toplevel) == output) {
            wlr_xdg_surface_for_each_surface(
                manim->toplevel->xdg_toplevel->base,
                send_surface_frame_done_cb,
                &fctx
            );
        }
    }

    if (has_agildo_shell_v2_client(output->server)) {
        uint64_t now_ms =
            (uint64_t)now.tv_sec * 1000ULL + (uint64_t)(now.tv_nsec / 1000000L);
        struct AgildoToplevel *min_t = NULL;
        wl_list_for_each(min_t, &output->server->toplevels, link) {
            if (min_t->mapped && min_t->minimized &&
                min_t->anim_kind == AGILDO_ANIM_NONE &&
                get_toplevel_output(min_t) == output &&
                (min_t->last_min_frame_done_ms == 0 ||
                 (now_ms - min_t->last_min_frame_done_ms) >= 350ULL)) {
                min_t->last_min_frame_done_ms = now_ms;
                wlr_xdg_surface_for_each_surface(
                    min_t->xdg_toplevel->base,
                    send_surface_frame_done_cb,
                    &fctx
                );
            }
        }
    }

    if (animating) {
        wlr_output_schedule_frame(output->wlr_output);
    }
}

static void output_request_state(struct wl_listener *listener, void *data) {
    struct AgildoOutput *output = wl_container_of(listener, output, request_state);
    const struct wlr_output_event_request_state *event = data;

    if (wlr_output_commit_state(output->wlr_output, event->state)) {
        if (output->bg_rect != NULL) {
            int eff_w = 0;
            int eff_h = 0;
            wlr_output_effective_resolution(output->wlr_output, &eff_w, &eff_h);
            wlr_scene_rect_set_size(output->bg_rect, eff_w, eff_h);
        }
        update_output_wallpaper(output);

        arrange_layers(output);
        reposition_visible_toplevels_for_work_area(output->server);
        update_dock_occlusion(output->server);
        update_output_manager_config(output->server);
    }
}

static void output_destroy(struct wl_listener *listener, void *data) {
    struct AgildoOutput *output = wl_container_of(listener, output, destroy);
    struct AgildoServer *server = output->server;

    for (size_t i = 0; i < AGILDO_LAYER_COUNT; ++i) {
        struct AgildoLayerSurface *layer = NULL;
        struct AgildoLayerSurface *tmp = NULL;
        wl_list_for_each_safe(layer, tmp, &output->layers[i], link) {
            layer->output = NULL;
            wlr_layer_surface_v1_destroy(layer->layer_surface);
        }
    }

    if (server->topbar_reveal.output == output) {
        reset_topbar_reveal(server, "output_destroy");
    }
    destroy_output_blur_resources(output);

    if (server->dock_geom.output == output->wlr_output) {
        server->dock_geom.output = NULL;
    }

    struct AgildoToplevel *toplevel = NULL;
    wl_list_for_each(toplevel, &server->toplevels, link) {
        if (toplevel->foreign_output == output->wlr_output) {
            toplevel->foreign_output = NULL;
        }
    }

    output->wlr_output->data = NULL;
    wl_list_remove(&output->frame.link);
    wl_list_remove(&output->request_state.link);
    wl_list_remove(&output->destroy.link);
    wl_list_remove(&output->link);

    if (output->bg_wallpaper != NULL && !server->destroying) {
        wlr_scene_node_destroy(&output->bg_wallpaper->node);
        output->bg_wallpaper = NULL;
    }
    if (output->bg_rect != NULL && !server->destroying) {
        wlr_scene_node_destroy(&output->bg_rect->node);
        output->bg_rect = NULL;
    }

    free(output);

    if (!server->destroying) {
        update_output_manager_config(server);
    }
}

static void server_new_output(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, new_output);
    struct wlr_output *wlr_output = data;

    if (!wlr_output_init_render(wlr_output, server->allocator, server->renderer)) {
        wlr_log(WLR_ERROR, "Falha em wlr_output_init_render para %s", wlr_output->name);
        return;
    }

    struct wlr_output_state state;
    wlr_output_state_init(&state);
    wlr_output_state_set_enabled(&state, true);

    struct wlr_output_mode *mode = wlr_output_preferred_mode(wlr_output);
    if (mode != NULL) {
        wlr_output_state_set_mode(&state, mode);
    }

    float target_scale = server->output_scale;
    if (target_scale <= 0.0f && server->has_saved_scale_percent) {
        target_scale = (float)server->saved_scale_percent / 100.0f;
    }
    if (target_scale <= 0.0f) {
        const char *scale_env = getenv("AGILDO_SCALE");
        if (scale_env != NULL && scale_env[0] != '\0') {
            target_scale = strtof(scale_env, NULL);
        }
    }
    if (target_scale < 0.5f || target_scale > 4.0f) {
        target_scale = 1.0f;
    }
    if (target_scale >= 0.5f && target_scale <= 4.0f) {
        wlr_output_state_set_scale(&state, target_scale);
    }

    if (!wlr_output_commit_state(wlr_output, &state)) {
        wlr_log(WLR_ERROR, "Falha em wlr_output_commit_state para %s", wlr_output->name);
    }
    wlr_output_state_finish(&state);

    uint32_t committed_pct = clamp_scale_percent_u32(
        (uint32_t)lroundf((wlr_output->scale > 0.0f ? wlr_output->scale : 1.0f) * 100.0f)
    );
    server->current_scale_percent = committed_pct;

    wlr_log(
        WLR_INFO,
        "[agildo:scale] output=%s scale=%.2f (%u%%)",
        wlr_output->name ? wlr_output->name : "",
        wlr_output->scale,
        server->current_scale_percent
    );

    struct AgildoOutput *output = calloc(1, sizeof(*output));
    if (output == NULL) {
        return;
    }
    output->wlr_output = wlr_output;
    output->server = server;
    wlr_output->data = output;
    for (size_t i = 0; i < AGILDO_LAYER_COUNT; ++i) {
        wl_list_init(&output->layers[i]);
    }

    output->frame.notify = output_frame;
    wl_signal_add(&wlr_output->events.frame, &output->frame);

    output->request_state.notify = output_request_state;
    wl_signal_add(&wlr_output->events.request_state, &output->request_state);

    output->destroy.notify = output_destroy;
    wl_signal_add(&wlr_output->events.destroy, &output->destroy);

    wl_list_insert(&server->outputs, &output->link);

    int eff_w = 0;
    int eff_h = 0;
    wlr_output_effective_resolution(wlr_output, &eff_w, &eff_h);
    const float bg_color[4] = {0.11f, 0.12f, 0.15f, 1.0f};
    output->bg_rect = wlr_scene_rect_create(
        server->bg_tree,
        eff_w > 0 ? eff_w : 1280,
        eff_h > 0 ? eff_h : 720,
        bg_color
    );

    struct wlr_output_layout_output *l_output =
        wlr_output_layout_add_auto(server->output_layout, wlr_output);
    struct wlr_scene_output *scene_output =
        wlr_scene_output_create(server->scene, wlr_output);
    if (l_output != NULL && scene_output != NULL) {
        wlr_scene_output_layout_add_output(server->scene_layout, l_output, scene_output);
    }

    if (output->bg_rect != NULL && l_output != NULL) {
        wlr_scene_node_set_position(&output->bg_rect->node, l_output->x, l_output->y);
    }
    update_output_wallpaper(output);
    if (server->cursor_mgr != NULL) {
        wlr_xcursor_manager_load(
            server->cursor_mgr, wlr_output->scale > 0.0f ? wlr_output->scale : 1.0f
        );
    }
    if (wl_list_length(&server->outputs) == 1) {
        wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
        if (eff_w > 0 && eff_h > 0 && l_output != NULL) {
            wlr_cursor_warp(
                server->cursor, NULL, l_output->x + eff_w * 0.5, l_output->y + eff_h * 0.5
            );
        }
    }

    get_output_full_box(output, &output->usable_area);
    arrange_layers(output);
    update_output_manager_config(server);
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
        focus_toplevel(toplevel);
    }
}

static void foreign_handle_set_rectangle(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel =
        wl_container_of(listener, toplevel, foreign_set_rectangle);
    struct wlr_foreign_toplevel_handle_v1_set_rectangle_event *event = data;

    if (event->width <= 0 || event->height <= 0) {
        toplevel->has_minimize_target = false;
        toplevel->minimize_target_local = (struct wlr_box){0};
        toplevel->minimize_target = (struct wlr_box){0};
        wlr_log(WLR_DEBUG, "[agildo:foreign] set_rectangle id=%u cleared", toplevel->id);
        return;
    }

    toplevel->minimize_target_local = (struct wlr_box){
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
            if (layer->scene_layer != NULL) {
                layout_x += layer->scene_layer->tree->node.x;
                layout_y += layer->scene_layer->tree->node.y;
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

    toplevel->minimize_target = (struct wlr_box){
        .x = layout_x,
        .y = layout_y,
        .width = event->width,
        .height = event->height,
    };
    toplevel->has_minimize_target = true;

    wlr_log(
        WLR_DEBUG,
        "[agildo:foreign] set_rectangle id=%u rect=(%d,%d %dx%d) layout=(%d,%d %dx%d)",
        toplevel->id,
        event->x,
        event->y,
        event->width,
        event->height,
        layout_x,
        layout_y,
        event->width,
        event->height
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

static void update_toplevel_backdrop(struct AgildoToplevel *toplevel) {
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

static void clamp_box_to_work_area(
    struct AgildoToplevel *toplevel,
    int *in_out_x,
    int *in_out_y
) {
    struct wlr_box work = {0};
    if (!get_toplevel_work_area(toplevel, &work, NULL)) {
        return;
    }
    struct wlr_box geo = toplevel->xdg_toplevel->base->geometry;
    int win_w = geo.width > 0 ? geo.width : 100;
    int win_h = geo.height > 0 ? geo.height : 100;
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
    clamp_toplevel_position(toplevel, in_out_x, in_out_y, false);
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
                clamp_box_to_work_area(toplevel, &pos_x, &pos_y);
                wlr_scene_node_set_position(&toplevel->scene_tree->node, pos_x, pos_y);
                toplevel->anim_restore_x = pos_x;
                toplevel->anim_restore_y = pos_y;
                toplevel->has_restored_pos = true;
                toplevel->needs_initial_center = false;
                if (!toplevel->applied_saved_size &&
                    saved->width >= 100 && saved->height >= 100) {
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
                    }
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
        toplevel->pending_open_anim = true;
        toplevel->map_time_ms = monotonic_ms_now();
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
    cancel_toplevel_open_animation(toplevel, false);
    cancel_toplevel_morph_animation(toplevel, false);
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

    if (server->focused_toplevel == toplevel) {
        server->focused_toplevel = NULL;
    }

    if (!server->destroying && was_focused && server->focused_layer == NULL) {
        wlr_seat_keyboard_clear_focus(server->seat);
        struct AgildoToplevel *next = find_next_visible_toplevel(server, NULL);
        if (next != NULL) {
            focus_toplevel(next);
        }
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
        if (toplevel->decoration != NULL) {
            wlr_xdg_toplevel_decoration_v1_set_mode(
                toplevel->decoration, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE
            );
        }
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

static struct AgildoToplevel *toplevel_from_xdg_surface(struct wlr_xdg_surface *xdg_surface) {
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
    cancel_toplevel_open_animation(toplevel, false);
    cancel_toplevel_morph_animation(toplevel, false);
    cancel_toplevel_animation(toplevel);
    destroy_foreign_handle(toplevel);
    free(toplevel->thumb_pixels);
    toplevel->thumb_pixels = NULL;

    if (toplevel == server->grabbed_toplevel) {
        reset_cursor_mode(server);
    }
    if (server->focused_toplevel == toplevel) {
        server->focused_toplevel = NULL;
    }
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
    begin_interactive(toplevel, AGILDO_CURSOR_MOVE, 0, false);
}

static void xdg_toplevel_request_resize(struct wl_listener *listener, void *data) {
    struct AgildoToplevel *toplevel = wl_container_of(listener, toplevel, request_resize);
    struct wlr_xdg_toplevel_resize_event *event = data;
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

static void server_new_xdg_toplevel(struct wl_listener *listener, void *data) {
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

static void server_new_xdg_popup(struct wl_listener *listener, void *data) {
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

static int handle_signal(int signal_number, void *data) {
    struct AgildoServer *server = data;
    wlr_log(WLR_INFO, "[agildo:signal] Sinal %d recebido: encerrando compositor.", signal_number);
    wl_display_terminate(server->wl_display);
    return 0;
}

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
    } else if (strcmp(cmd, "alt+shift+c") == 0) {
        handle_keybinding(server, WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, XKB_KEY_c);
    } else if (strcmp(cmd, "alt+shift+q") == 0) {
        handle_keybinding(server, WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, XKB_KEY_q);
    } else {
        wlr_log(WLR_DEBUG, "[agildo:control] Comando desconhecido: '%s'", cmd);
    }
}

static int handle_control_fifo(int fd, uint32_t mask, void *data) {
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
                if (layer->scene_layer != NULL) {
                    layout_x += layer->scene_layer->tree->node.x;
                    layout_y += layer->scene_layer->tree->node.y;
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

static void mark_backdrop_dirty(struct AgildoServer *server) {
    if (server != NULL && !server->destroying) {
        server->backdrop_dirty_seq++;
    }
}

static bool layer_is_topbar(struct AgildoLayerSurface *layer) {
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

static struct AgildoLayerSurface *find_output_topbar_layer(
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

static struct AgildoToplevel *find_maximized_dodge_toplevel(
    struct AgildoServer *server,
    struct AgildoOutput **out_output,
    struct AgildoLayerSurface **out_topbar
) {
    if (out_output != NULL) *out_output = NULL;
    if (out_topbar != NULL) *out_topbar = NULL;
    if (server == NULL || server->destroying) {
        return NULL;
    }

    struct AgildoToplevel *candidate = server->focused_toplevel;
    if (candidate == NULL || !candidate->mapped || candidate->minimized) {
        candidate = find_next_visible_toplevel(server, NULL);
    }
    if (candidate == NULL || !candidate->mapped || candidate->minimized ||
        !candidate->maximized || candidate->fullscreen ||
        candidate->anim_kind != AGILDO_ANIM_NONE ||
        candidate->open_anim != NULL) {
        return NULL;
    }

    struct AgildoOutput *output = get_toplevel_output(candidate);
    if (output == NULL || has_fullscreen_on_output(server, output)) {
        return NULL;
    }

    struct AgildoLayerSurface *topbar = find_output_topbar_layer(output);
    if (topbar == NULL || topbar->layer_surface == NULL ||
        topbar->layer_surface->current.exclusive_zone != 0) {
        return NULL;
    }

    if (out_output != NULL) *out_output = output;
    if (out_topbar != NULL) *out_topbar = topbar;
    return candidate;
}

static void apply_topbar_reveal_positions(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }
    struct AgildoTopbarReveal *tr = &server->topbar_reveal;
    if (tr->state == AGILDO_TOPBAR_IDLE || tr->output == NULL ||
        tr->topbar == NULL || tr->pushed_toplevel == NULL) {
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

    if (tr->pushed_toplevel->scene_tree != NULL &&
        tr->pushed_toplevel->mapped && !tr->pushed_toplevel->minimized &&
        tr->pushed_toplevel->maximized && !tr->pushed_toplevel->fullscreen &&
        tr->pushed_toplevel->anim_kind == AGILDO_ANIM_NONE &&
        tr->pushed_toplevel->morph_anim == NULL) {
        struct wlr_box work = {0};
        if (get_toplevel_work_area(tr->pushed_toplevel, &work, NULL)) {
            wlr_scene_node_set_position(
                &tr->pushed_toplevel->scene_tree->node, work.x, work.y + off
            );
        }
    }
    mark_backdrop_dirty(server);
}

static void reset_topbar_reveal(struct AgildoServer *server, const char *reason) {
    if (server == NULL) {
        return;
    }
    struct AgildoTopbarReveal *tr = &server->topbar_reveal;
    if (tr->dwell_timer != NULL) {
        wl_event_source_timer_update(tr->dwell_timer, 0);
    }
    if (tr->state == AGILDO_TOPBAR_IDLE) {
        return;
    }

    struct AgildoOutput *out = tr->output;
    struct AgildoLayerSurface *saved_topbar = tr->topbar;
    struct AgildoToplevel *pushed = tr->pushed_toplevel;
    bool was_displaced = (tr->offset_y > 0.5 || tr->state == AGILDO_TOPBAR_HIDDEN);

    tr->state = AGILDO_TOPBAR_IDLE;
    tr->output = NULL;
    tr->topbar = NULL;
    tr->pushed_toplevel = NULL;
    tr->clock_started = false;
    tr->start_offset = 0.0;
    tr->offset_y = 0.0;
    tr->target_offset = 0.0;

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

static void sync_topbar_reveal_state(struct AgildoServer *server) {
    if (server == NULL || server->destroying) {
        return;
    }

    struct AgildoOutput *output = NULL;
    struct AgildoLayerSurface *topbar = NULL;
    struct AgildoToplevel *max_tl =
        find_maximized_dodge_toplevel(server, &output, &topbar);

    if (max_tl == NULL || output == NULL || topbar == NULL) {
        reset_topbar_reveal(server, "inactive");
        return;
    }

    struct AgildoTopbarReveal *tr = &server->topbar_reveal;
    if (tr->state != AGILDO_TOPBAR_IDLE &&
        (tr->output != output || tr->topbar != topbar || tr->pushed_toplevel != max_tl)) {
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
    tr->topbar_height = tbh;
    tr->top_margin = tmargin;
    tr->duration_ms = 180;

    if (tr->state == AGILDO_TOPBAR_IDLE) {
        tr->state = AGILDO_TOPBAR_HIDDEN;
        tr->offset_y = 0.0;
        tr->start_offset = 0.0;
        tr->target_offset = 0.0;
        tr->clock_started = false;
        if (tr->dwell_timer != NULL) {
            wl_event_source_timer_update(tr->dwell_timer, 0);
        }
        apply_topbar_reveal_positions(server);
        wlr_log(WLR_DEBUG, "[agildo:topbar_reveal] id=%u hidden", max_tl->id);
        return;
    }

    struct wlr_box out_box = {0};
    if (!get_output_full_box(output, &out_box)) {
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
            tr->start_offset = tr->offset_y;
            tr->target_offset = (double)shift;
            tr->clock_started = false;
            schedule_output_frames(server);
        }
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
            tr->start_offset = tr->offset_y;
            tr->target_offset = 0.0;
            tr->clock_started = false;
            wlr_log(
                WLR_DEBUG,
                "[agildo:topbar_reveal] id=%u retract_start from_y=%.1f",
                max_tl->id,
                tr->offset_y
            );
            schedule_output_frames(server);
        }
    }
}

static int handle_topbar_dwell_timer(void *data) {
    struct AgildoServer *server = data;
    if (server == NULL || server->destroying) {
        return 0;
    }
    struct AgildoTopbarReveal *tr = &server->topbar_reveal;
    if (tr->state != AGILDO_TOPBAR_HIDDEN && tr->state != AGILDO_TOPBAR_RETRACTING) {
        return 0;
    }
    if (tr->output == NULL || tr->topbar == NULL || tr->pushed_toplevel == NULL) {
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
    tr->start_offset = tr->offset_y;
    tr->target_offset = (double)shift;
    tr->clock_started = false;
    wlr_log(
        WLR_DEBUG,
        "[agildo:topbar_reveal] id=%u reveal_start push=%d",
        tr->pushed_toplevel->id,
        shift
    );
    schedule_output_frames(server);
    return 0;
}

static void detach_blur_node_from_entry(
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

static void blur_surface_handle_unmap(struct wl_listener *listener, void *data) {
    (void)data;
    struct AgildoBlurSurface *entry =
        wl_container_of(listener, entry, surface_unmap);
    struct AgildoServer *server = entry->server;
    detach_blur_node_from_entry(entry, true);
    if (server != NULL && !server->destroying) {
        schedule_output_frames(server);
    }
}

static void destroy_blur_surface_entry(struct AgildoBlurSurface *entry) {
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

static void destroy_all_blur_surfaces(struct AgildoServer *server) {
    if (server == NULL) {
        return;
    }
    struct AgildoBlurSurface *entry = NULL;
    struct AgildoBlurSurface *tmp = NULL;
    wl_list_for_each_safe(entry, tmp, &server->blur_surfaces, link) {
        destroy_blur_surface_entry(entry);
    }
}

static void destroy_output_blur_resources(struct AgildoOutput *output) {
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

static void blur_surface_handle_destroy(struct wl_listener *listener, void *data) {
    (void)data;
    struct AgildoBlurSurface *entry =
        wl_container_of(listener, entry, surface_destroy);
    destroy_blur_surface_entry(entry);
}

static struct AgildoBlurSurface *find_blur_surface_entry(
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

static void detach_blur_node_for_surface(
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
                tl->open_anim == NULL &&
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
            *out_output = srv != NULL ? get_primary_output(srv) : NULL;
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

    struct AgildoToplevel *t = NULL;
    wl_list_for_each_reverse(t, &server->toplevels, link) {
        if (!t->mapped || t->minimized || t->scene_tree == NULL ||
            t->anim_kind != AGILDO_ANIM_NONE || t->morph_anim != NULL ||
            t->open_anim != NULL) {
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

static void update_output_blur_regions(struct AgildoOutput *output) {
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
        wlr_scene_node_set_position(&entry->blur_node->node, entry->x, entry->y);
        wlr_scene_buffer_set_dest_size(entry->blur_node, entry->width, entry->height);
        wlr_scene_buffer_set_filter_mode(entry->blur_node, WLR_SCALE_FILTER_BILINEAR);
        wlr_scene_node_set_enabled(&entry->blur_node->node, true);

        entry->dirty = false;
        entry->last_layout_x = lx;
        entry->last_layout_y = ly;
        entry->last_rendered_seq = server->backdrop_dirty_seq;
    }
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
    }

    struct AgildoOutput *output = NULL;
    wl_list_for_each(output, &server->outputs, link) {
        if (output->wlr_output == NULL) {
            continue;
        }
        if (server->topbar_reveal.output == output) {
            reset_topbar_reveal(server, "scale_changed");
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
        arrange_layers(output);
    }

    struct AgildoBlurSurface *bentry = NULL;
    wl_list_for_each(bentry, &server->blur_surfaces, link) {
        bentry->dirty = true;
    }

    reposition_visible_toplevels_for_work_area(server);
    update_dock_occlusion(server);
    update_output_manager_config(server);
    mark_backdrop_dirty(server);
    sync_topbar_reveal_state(server);
    broadcast_compositor_settings(server);
    schedule_output_frames(server);

    wlr_log(
        WLR_INFO,
        "[agildo:scale] live scale_percent=%u (%.2f)",
        clamped_pct,
        new_scale
    );
}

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
    struct AgildoServer *server = shell_client->server;
    uint32_t clamped_effect =
        (effect_mode == AGILDO_SHELL_V1_MINIMIZE_EFFECT_SQUASH) ? 1u : 0u;
    server->minimize_effect = clamped_effect;
    write_compositor_config(server);
    broadcast_compositor_settings(server);
    wlr_log(
        WLR_INFO,
        "[agildo:settings] minimize_effect=%u (%s)",
        clamped_effect,
        clamped_effect == 1u ? "squash" : "magic_lamp"
    );
}

static const struct agildo_shell_v1_interface agildo_shell_impl = {
    .set_dock_geometry = agildo_shell_set_dock_geometry,
    .destroy = agildo_shell_handle_destroy,
    .request_logout = agildo_shell_request_logout,
    .set_blur_region = agildo_shell_set_blur_region,
    .set_output_scale = agildo_shell_set_output_scale,
    .set_minimize_effect = agildo_shell_set_minimize_effect,
};

static void agildo_shell_resource_destroy(struct wl_resource *resource) {
    struct AgildoShellClient *shell_client = wl_resource_get_user_data(resource);
    if (shell_client != NULL) {
        wl_list_remove(&shell_client->link);
        free(shell_client);
    }
}

static void agildo_shell_bind(
    struct wl_client *client,
    void *data,
    uint32_t version,
    uint32_t id
) {
    struct AgildoServer *server = data;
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
            if (t->mapped && t->minimized && t->thumb_pixels != NULL) {
                send_toplevel_thumbnail_to_resource(t, resource);
            }
        }
    }
    send_compositor_settings_to_resource(server, resource);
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

static void server_client_created(struct wl_listener *listener, void *data) {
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

static void handle_xdg_activation_request(struct wl_listener *listener, void *data) {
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
        focus_toplevel(toplevel);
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

static void handle_new_toplevel_decoration(struct wl_listener *listener, void *data) {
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

static void handle_cursor_shape_request(struct wl_listener *listener, void *data) {
    struct AgildoServer *server = wl_container_of(listener, server, request_set_shape);
    struct wlr_cursor_shape_manager_v1_request_set_shape_event *event = data;
    if (server->destroying || event == NULL) {
        return;
    }
    struct wlr_seat_client *focused_client = server->seat->pointer_state.focused_client;
    if (focused_client == event->seat_client &&
        event->device_type == WLR_CURSOR_SHAPE_MANAGER_V1_DEVICE_TYPE_POINTER) {
        const char *name = wlr_cursor_shape_v1_name(event->shape);
        if (name != NULL) {
            wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, name);
        }
    }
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
    wl_list_init(&server->xdg_popups);
    wl_list_init(&server->open_anims);
    wl_list_init(&server->morph_anims);
    wl_list_init(&server->close_anims);
    wl_list_init(&server->blur_surfaces);
    wl_list_init(&server->keyboards);
    wl_list_init(&server->outputs);
    wl_list_init(&server->agildo_shell_resources);
    server->backdrop_dirty_seq = 1;

    server->positions_path = resolve_positions_file_path();
    load_window_positions(server);
    server->compositor_config_path = resolve_compositor_config_path();
    load_compositor_config(server);

    if (config != NULL) {
        server->xkb_layout = dup_or_null(config->xkb_layout);
        server->xkb_model = dup_or_null(config->xkb_model);
        server->xkb_variant = dup_or_null(config->xkb_variant);
        server->xkb_options = dup_or_null(config->xkb_options);
        server->repeat_rate = config->repeat_rate;
        server->repeat_delay = config->repeat_delay;
        server->output_scale = config->output_scale;
        if (config->wallpaper_path != NULL && config->wallpaper_path[0] != '\0') {
            server->wallpaper_buffer = load_wallpaper_buffer(config->wallpaper_path);
        }
    }
    float init_scale = server->output_scale;
    if (init_scale <= 0.0f && server->has_saved_scale_percent) {
        init_scale = (float)server->saved_scale_percent / 100.0f;
    }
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

    wlr_compositor_create(server->wl_display, 6, server->renderer);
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

    server->xdg_output_manager =
        wlr_xdg_output_manager_v1_create(server->wl_display, server->output_layout);
    server->output_manager = wlr_output_manager_v1_create(server->wl_display);
    if (server->xdg_output_manager == NULL || server->output_manager == NULL) {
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
    server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY] =
        wlr_scene_tree_create(&server->scene->tree);
    server->popup_tree = wlr_scene_tree_create(&server->scene->tree);

    if (server->bg_tree == NULL ||
        server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND] == NULL ||
        server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM] == NULL ||
        server->windows_tree == NULL ||
        server->anim_layer == NULL ||
        server->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_TOP] == NULL ||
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

    server->agildo_shell_global = wl_global_create(
        server->wl_display, &agildo_shell_v1_interface, 5, server, agildo_shell_bind
    );
    if (server->agildo_shell_global == NULL) {
        goto err_fail;
    }

    server->cursor = wlr_cursor_create();
    if (server->cursor == NULL) {
        goto err_fail;
    }
    wlr_cursor_attach_output_layout(server->cursor, server->output_layout);

    server->cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
    if (server->cursor_mgr == NULL) {
        goto err_fail;
    }
    wlr_xcursor_manager_load(server->cursor_mgr, 1);

    server->seat = wlr_seat_create(server->wl_display, "seat0");
    if (server->seat == NULL) {
        goto err_fail;
    }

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
    server->destroying = true;
    destroy_all_open_anims(server);
    destroy_all_morph_anims(server);
    destroy_all_close_anims(server);
    destroy_all_blur_surfaces(server);

    struct AgildoOutput *out_it = NULL;
    wl_list_for_each(out_it, &server->outputs, link) {
        destroy_output_blur_resources(out_it);
    }

    if (server->topbar_reveal.dwell_timer != NULL) {
        wl_event_source_remove(server->topbar_reveal.dwell_timer);
        server->topbar_reveal.dwell_timer = NULL;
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

    if (server->wl_display != NULL) {
        wl_display_destroy_clients(server->wl_display);
    }

    if (server->agildo_shell_global != NULL) {
        wl_global_destroy(server->agildo_shell_global);
        server->agildo_shell_global = NULL;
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
        server->listeners_attached = false;
    }

    if (server->cursor_mgr != NULL) {
        wlr_xcursor_manager_destroy(server->cursor_mgr);
        server->cursor_mgr = NULL;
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
    free(server->compositor_config_path);
    server->compositor_config_path = NULL;
    free(server->last_focused_app_id);
    free(server->last_focused_title);
    free(server->xkb_layout);
    free(server->xkb_model);
    free(server->xkb_variant);
    free(server->xkb_options);
    free(backend);

    wlr_log(WLR_INFO, "[agildo:shutdown] Encerramento concluido.");
}
