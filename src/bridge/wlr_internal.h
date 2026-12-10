#ifndef AGILDO_WLR_INTERNAL_H
#define AGILDO_WLR_INTERNAL_H

#include "wlr_bridge.h"
#include "agildo-shell-v1-protocol.h"
#include "agildo-settings-v1-protocol.h"
#include "blur_gles2.h"

#include <ctype.h>
#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <json-c/json.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/headless.h>
#include <wlr/backend/libinput.h>
#include <wlr/backend/session.h>
#include <libinput.h>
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
#include <wlr/types/wlr_export_dmabuf_v1.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard_shortcuts_inhibit_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_tearing_control_v1.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include "xdg-output-unstable-v1-protocol.h"
#include <wlr/util/box.h>
#include <wlr/util/edges.h>
#include <wlr/util/log.h>
#include <wlr/util/region.h>
#include <wlr/xwayland.h>
#include <wlr/xwayland/server.h>
#include <xcb/xcb.h>
#include <xcb/xcb_icccm.h>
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

enum AgildoXwaylandMatchType {
    AGILDO_XW_MATCH_CLASS = 0,
    AGILDO_XW_MATCH_INSTANCE = 1,
    AGILDO_XW_MATCH_TITLE = 2,
};

struct AgildoXwaylandScaleRule {
    char *pattern;
    enum AgildoXwaylandMatchType match_type;
    uint32_t scale_percent;
};

struct AgildoXdgOutputClient {
    struct wl_list link;
    struct AgildoServer *server;
    struct wl_resource *resource;
    struct wl_resource *output_resource;
    struct wlr_output *wlr_output;
    struct wl_listener output_resource_destroy;
};

enum AgildoSceneNodeKind {
    AGILDO_NODE_TOPLEVEL = 1,
    AGILDO_NODE_LAYER = 2,
    AGILDO_NODE_XWAYLAND = 3,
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
    float opacity;
    bool has_anim_rect;
    int anim_x;
    int anim_y;
    int anim_width;
    int anim_height;
    int last_layout_x;
    int last_layout_y;
    uint64_t last_rendered_seq;
};

struct AgildoTopbarReveal {
    enum AgildoTopbarRevealState state;
    struct AgildoOutput *output;
    struct AgildoLayerSurface *topbar;
    struct AgildoToplevel *pushed_toplevel;
    struct AgildoXwaylandView *pushed_xwayland;
    struct wl_event_source *dwell_timer;
    struct timespec anim_start;
    bool clock_started;
    bool suppress_window_push;
    int topbar_height;
    int top_margin;
    double start_offset;
    double offset_y;
    double target_offset;
    int duration_ms;
};

struct AgildoDockReveal {
    enum AgildoTopbarRevealState state;
    struct AgildoOutput *output;
    struct AgildoLayerSurface *dock;
    struct AgildoToplevel *max_toplevel;
    struct AgildoXwaylandView *max_xwayland;
    struct wl_event_source *dwell_timer;
    struct wl_event_source *leave_timer;
    bool leave_timer_armed;
    struct timespec anim_start;
    bool clock_started;
    uint32_t edge;
    int dock_base_pos;
    int dock_hidden_pos;
    int reveal_band_limit;
    double start_offset;
    double offset_y;
    double target_offset;
    int duration_ms;
};

struct AgildoShellClient {
    struct wl_list link;
    struct AgildoServer *server;
    struct wl_resource *resource;
    bool thumbnails_active;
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
struct AgildoXwaylandView;
struct AgildoLayerSurface;
struct AgildoOpenAnim;
struct AgildoMorphAnim;
struct AgildoSwitchAnim;

struct AgildoServer {
    struct wl_display *wl_display;
    struct wlr_backend *backend;
    struct wlr_session *session;
    struct wlr_renderer *renderer;
    struct wlr_allocator *allocator;
    struct wlr_linux_dmabuf_v1 *linux_dmabuf;
    struct wlr_scene *scene;
    struct wlr_compositor *compositor;
    struct wlr_scene_output_layout *scene_layout;
    struct wlr_scene_tree *bg_tree;
    struct wlr_scene_tree *layer_trees[AGILDO_LAYER_COUNT];
    struct wlr_scene_tree *windows_tree;
    struct wlr_scene_tree *anim_layer;
    struct wlr_scene_tree *fullscreen_tree;
    struct wlr_scene_tree *xwayland_or_tree;
    struct wlr_scene_tree *popup_tree;

    struct wlr_xdg_shell *xdg_shell;
    struct wl_listener new_xdg_toplevel;
    struct wl_listener new_xdg_popup;
    struct wl_list toplevels;
    struct wl_list xdg_popups;
    struct wl_list open_anims;
    struct wl_list morph_anims;
    struct wl_list close_anims;
    struct wl_list switch_anims;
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

    struct wlr_relative_pointer_manager_v1 *relative_pointer_mgr;
    struct wlr_pointer_constraints_v1 *pointer_constraints;
    struct wl_listener new_pointer_constraint;
    struct wlr_pointer_constraint_v1 *active_constraint;
    struct wl_listener active_constraint_destroy;
    struct wlr_idle_inhibit_manager_v1 *idle_inhibit_mgr;
    struct wlr_tearing_control_manager_v1 *tearing_control_mgr;
    struct wlr_keyboard_shortcuts_inhibit_manager_v1 *kb_shortcuts_inhibit_mgr;
    struct wl_listener new_kb_shortcuts_inhibitor;
    struct wlr_keyboard_shortcuts_inhibitor_v1 *active_kb_inhibitor;
    struct wl_listener active_kb_inhibitor_destroy;

    struct wlr_xwayland *xwayland;
    struct wlr_buffer *xwayland_cursor_buffer;
    struct wlr_surface *xw_cursor_surface;
    int32_t xw_cursor_hotspot_x;
    int32_t xw_cursor_hotspot_y;
    struct wl_listener xw_cursor_commit;
    struct wl_listener xw_cursor_destroy;
    struct wl_listener xwayland_ready;
    struct wl_listener new_xwayland_surface;
    struct wl_list xwayland_views;
    struct AgildoXwaylandView *focused_xwayland;
    struct AgildoXwaylandView *grabbed_xwayland;

    struct wl_global *xdg_output_global;
    struct wl_list xdg_output_clients;
    struct wlr_output_manager_v1 *output_manager;
    struct wl_listener output_manager_apply;
    struct wl_listener output_manager_test;
    struct wl_listener output_layout_change;

    struct wl_global *agildo_shell_global;
    struct wl_list agildo_shell_resources;
    struct wl_global *agildo_settings_global;
    struct wl_list agildo_settings_resources;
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
    bool has_sent_topbar_reveal;
    bool last_topbar_revealed;
    bool topbar_hidden_by_morph;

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
    struct wl_list pointers;

    enum AgildoCursorMode cursor_mode;
    struct AgildoToplevel *grabbed_toplevel;
    bool compositor_grab;
    bool grab_maximized_pending;
    bool grab_move_pending;
    bool grab_moved;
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
    char *saved_wallpaper_path;
    char *wallpaper_path;
    char *cursor_theme;
    uint32_t cursor_size;
    bool has_saved_cursor_size;
    int32_t pointer_speed_percent;
    uint32_t pointer_accel_profile;
    bool natural_scroll;
    bool tap_to_click;
    bool has_saved_keyboard_config;
    bool has_saved_scale_percent;
    uint32_t saved_scale_percent;
    uint32_t current_scale_percent;
    uint32_t minimize_effect;
    uint32_t xwayland_default_scale_percent;
    struct AgildoXwaylandScaleRule *xwayland_scale_rules;
    size_t xwayland_scale_rules_count;
    size_t xwayland_scale_rules_cap;

    int cascade_index;
    struct wlr_buffer *wallpaper_buffer;
    struct wlr_texture *wallpaper_blur_tex;
    struct AgildoBlurContext blur;
    struct wl_list blur_surfaces;
    uint64_t backdrop_dirty_seq;
    struct AgildoTopbarReveal topbar_reveal;
    struct AgildoDockReveal dock_reveal;
    struct AgildoSavedWindowPos *saved_positions;
    size_t saved_positions_count;
    size_t saved_positions_cap;
    char *positions_path;
    bool listeners_attached;
    bool destroying;
};

struct AgildoSettingsClient {
    struct wl_list link;
    struct AgildoServer *server;
    struct wl_resource *resource;
};

struct AgildoOutput {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_output *wlr_output;
    struct wlr_scene_rect *bg_rect;
    struct wlr_scene_buffer *bg_wallpaper;
    struct wlr_box usable_area;
    struct AgildoOutputBlur blur;
    bool direct_scanout_active;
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
    bool has_pending_fullscreen_restore;
    uint32_t pending_fullscreen_restore_serial;
    struct wlr_box pending_fullscreen_restore_box;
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
    struct AgildoSwitchAnim *switch_anim;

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

struct AgildoXwaylandView {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_xwayland_surface *xsurface;
    struct wlr_scene_tree *scene_tree;
    struct wlr_scene_surface *scene_surface;
    struct AgildoSceneData scene_data;
    uint32_t id;
    bool associated;
    bool mapped;
    bool override_redirect;
    bool maximized;
    bool fullscreen;
    bool minimized;
    bool has_saved_geometry;
    struct wlr_box saved_geometry;
    bool was_maximized_before_fullscreen;
    bool has_saved_fullscreen_geometry;
    struct wlr_box saved_fullscreen_geometry;
    bool open_fade_active;
    struct timespec open_fade_start;

    bool has_minimize_target;
    struct wlr_box minimize_target_local;
    struct wlr_box minimize_target;

    enum AgildoAnimKind anim_kind;
    uint32_t anim_effect_mode;
    int anim_duration_ms;
    struct timespec anim_start;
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

    struct wlr_output *foreign_output;
    struct wlr_foreign_toplevel_handle_v1 *foreign_handle;

    uint32_t scale_percent;
    float visual_scale;
    struct wl_listener scale_commit;
    struct AgildoSwitchAnim *switch_anim;

    struct wl_listener associate;
    struct wl_listener dissociate;
    struct wl_listener map;
    struct wl_listener unmap;
    struct wl_listener commit;
    struct wl_listener destroy;
    struct wl_listener request_configure;
    struct wl_listener request_move;
    struct wl_listener request_resize;
    struct wl_listener request_maximize;
    struct wl_listener request_fullscreen;
    struct wl_listener request_minimize;
    struct wl_listener request_activate;
    struct wl_listener request_skip_taskbar;
    struct wl_listener set_title;
    struct wl_listener set_class;
    struct wl_listener set_parent;
    struct wl_listener set_window_type;
    struct wl_listener set_override_redirect;
    struct wl_listener set_geometry;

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
    struct AgildoOutput *output;
    struct wlr_box out_box;
    bool slide_topbar;
    struct AgildoLayerSurface *topbar;
    int topbar_start_y;
    int topbar_end_y;
    bool slide_dock;
    struct AgildoLayerSurface *dock;
    uint32_t dock_edge;
    int dock_start_pos;
    int dock_end_pos;
    double last_eased;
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

struct AgildoSwitchAnim {
    struct wl_list link;
    struct AgildoServer *server;
    struct AgildoToplevel *toplevel;
    struct AgildoXwaylandView *xwayland_view;
    struct wlr_scene_tree *tree;
    struct wlr_scene_buffer *scene_buf;
    struct wlr_scene_rect *fallback_rect;
    struct wlr_buffer *buffer;
    struct wlr_box target_box;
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

struct AgildoPointer {
    struct wl_list link;
    struct AgildoServer *server;
    struct wlr_input_device *device;
    struct wl_listener destroy;
};

struct AgildoBackend {
    struct AgildoServer server;
};


/* Shared internal types and tables */
struct AgildoPixelBuffer {
    struct wlr_buffer base;
    uint8_t *data;
    uint32_t format;
    size_t stride;
};

extern const struct wlr_buffer_impl pixel_buffer_impl;

/* Cross-module internal declarations */

/* config.c */
char *resolve_positions_file_path(void);
void free_saved_positions(struct AgildoServer *server);
const struct AgildoSavedWindowPos *find_saved_position(
    struct AgildoServer *server,
    const char *app_id
);
bool upsert_saved_position(
    struct AgildoServer *server,
    const char *app_id,
    int x,
    int y,
    int width,
    int height
);
void load_window_positions(struct AgildoServer *server);
void write_window_positions_file(struct AgildoServer *server);
char *resolve_compositor_config_path(void);
uint32_t clamp_scale_percent_u32(uint32_t pct);
uint32_t clamp_xwayland_scale_percent_u32(uint32_t scale_percent);
enum AgildoXwaylandMatchType xw_match_type_from_str(const char *s);
uint32_t resolve_xwayland_scale_percent(const struct AgildoXwaylandView *view);
void free_xwayland_scale_rules(struct AgildoServer *server);
void load_compositor_config(struct AgildoServer *server);
void write_compositor_config(struct AgildoServer *server);
bool apply_xwayland_default_scale(
    struct AgildoServer *server,
    uint32_t scale_percent,
    bool persist
);
bool upsert_xwayland_scale_rule(
    struct AgildoServer *server,
    const char *pattern,
    enum AgildoXwaylandMatchType match_type,
    uint32_t scale_percent,
    bool persist
);
bool remove_xwayland_scale_rule(
    struct AgildoServer *server,
    const char *pattern,
    enum AgildoXwaylandMatchType match_type,
    bool persist
);
bool clear_xwayland_scale_rules(struct AgildoServer *server, bool persist);

/* workspace.c */
struct AgildoOutput *get_primary_output(struct AgildoServer *server);
bool get_toplevel_visible_box(
    struct AgildoToplevel *toplevel,
    struct wlr_box *out_vis
);
int get_effective_dock_top(struct AgildoServer *server, int fallback_bottom);
struct AgildoOutput *get_toplevel_output(struct AgildoToplevel *toplevel);
bool get_output_full_box(struct AgildoOutput *output, struct wlr_box *out_box);
bool get_output_work_area(
    struct AgildoOutput *output,
    struct wlr_box *out_work,
    struct wlr_box *out_full
);
bool get_toplevel_work_area(
    struct AgildoToplevel *toplevel,
    struct wlr_box *out_work,
    struct wlr_box *out_full
);
bool clamp_toplevel_position_for_size(
    struct AgildoToplevel *toplevel,
    int vis_w_arg,
    int vis_h_arg,
    int *in_out_x,
    int *in_out_y,
    bool log_collision
);
bool clamp_toplevel_position(
    struct AgildoToplevel *toplevel,
    int *in_out_x,
    int *in_out_y,
    bool log_collision
);
void send_dock_occlusion_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
);
void send_focused_toplevel_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
);
void compute_dock_occlusion_state(
    struct AgildoServer *server,
    bool *out_occluded,
    bool *out_active_maximized,
    bool *out_active_fullscreen
);
void update_dock_occlusion(struct AgildoServer *server);
void broadcast_focused_toplevel(struct AgildoServer *server);
void send_topbar_reveal_to_resource(
    struct AgildoServer *server,
    struct wl_resource *resource
);
bool compute_topbar_revealed_over_maximized(struct AgildoServer *server);
void broadcast_topbar_reveal_state(struct AgildoServer *server);
void broadcast_dismiss_popups(struct AgildoServer *server, uint32_t reason);
void dismiss_xdg_popups_outside(
    struct AgildoServer *server,
    struct wlr_surface *clicked_surface
);
void unfocus_desktop(struct AgildoServer *server);
void save_toplevel_geometry(struct AgildoToplevel *toplevel);
void save_all_toplevel_geometries(struct AgildoServer *server);
void reposition_visible_toplevels_for_work_area(struct AgildoServer *server);
void keyboard_send_enter_surface(
    struct AgildoServer *server,
    struct wlr_surface *surface
);
struct AgildoXwaylandView *find_next_visible_xwayland(
    struct AgildoServer *server,
    struct AgildoXwaylandView *exclude
);
void focus_next_visible_fallback(
    struct AgildoServer *server,
    struct AgildoToplevel *exclude_tl,
    struct AgildoXwaylandView *exclude_xv
);
void focus_layer_surface(struct AgildoLayerSurface *layer);
struct AgildoToplevel *find_next_visible_toplevel(
    struct AgildoServer *server,
    struct AgildoToplevel *exclude
);
void clear_layer_focus(struct AgildoServer *server);
struct AgildoLayerSurface *find_exclusive_layer(struct AgildoServer *server);
void update_exclusive_layer_focus(struct AgildoServer *server);
void sync_fullscreen_tree_stacking(struct AgildoServer *server);
struct wlr_surface *find_active_fullscreen_scanout_surface(
    struct AgildoOutput *output
);

/* animations.c */
void clamp_fbox_to_dims(
    struct wlr_fbox *box,
    double max_w,
    double max_h
);
double agildo_clamp01(double v);
void cancel_toplevel_animation(struct AgildoToplevel *toplevel);
void cancel_xwayland_animation(struct AgildoXwaylandView *view);
bool capture_toplevel_snapshot(
    struct AgildoToplevel *toplevel,
    int max_dim,
    struct AgildoToplevelSnapshot *out
);
void cancel_toplevel_open_animation(
    struct AgildoToplevel *toplevel,
    bool show_live
);
void destroy_all_open_anims(struct AgildoServer *server);
bool start_toplevel_open_animation(struct AgildoToplevel *toplevel);
void cancel_toplevel_morph_animation(
    struct AgildoToplevel *toplevel,
    bool show_live
);
void destroy_all_morph_anims(struct AgildoServer *server);
void apply_morph_layer_positions(struct AgildoMorphAnim *anim, double eased);
void reapply_active_morph_layer_positions(
    struct AgildoServer *server,
    struct AgildoOutput *output
);
void detach_layer_from_morph_anims(
    struct AgildoServer *server,
    struct AgildoLayerSurface *layer
);
void begin_morph_animation_phase(
    struct AgildoMorphAnim *anim,
    bool timed_out
);
void destroy_all_close_anims(struct AgildoServer *server);
void start_toplevel_close_animation(struct AgildoToplevel *toplevel);
void cancel_toplevel_switch_animation(
    struct AgildoToplevel *toplevel,
    bool show_live
);
void cancel_xwayland_switch_animation(
    struct AgildoXwaylandView *view,
    bool show_live
);
void cancel_all_switch_anims(struct AgildoServer *server, bool show_live);
void destroy_all_switch_anims(struct AgildoServer *server);
void trigger_dock_switch_animation(
    struct AgildoServer *server,
    struct AgildoToplevel *target_tl,
    struct AgildoXwaylandView *target_xv
);
bool create_toplevel_genie_tree(struct AgildoToplevel *toplevel);
bool create_xwayland_genie_tree(struct AgildoXwaylandView *view);
void apply_toplevel_genie_progress(struct AgildoToplevel *toplevel, double progress);
void apply_xwayland_genie_progress(struct AgildoXwaylandView *view, double progress);
struct wlr_box get_minimize_target_box(struct AgildoToplevel *toplevel);
struct wlr_box get_xwayland_minimize_target_box(struct AgildoXwaylandView *view);
uint64_t monotonic_ms_now(void);
bool has_agildo_shell_v2_client(struct AgildoServer *server);
bool has_active_thumbnail_client(struct AgildoServer *server);
void send_toplevel_thumbnail_to_resource(
    struct AgildoToplevel *toplevel,
    struct wl_resource *resource
);
void send_xwayland_thumbnail_to_resource(
    struct AgildoXwaylandView *view,
    struct wl_resource *resource
);
void broadcast_xwayland_thumbnail(struct AgildoXwaylandView *view);
void capture_and_broadcast_toplevel_thumbnail(
    struct AgildoToplevel *toplevel,
    bool force
);
void capture_and_broadcast_xwayland_thumbnail(
    struct AgildoXwaylandView *view,
    bool force
);
void set_tree_opacity_cb(
    struct wlr_scene_buffer *buffer,
    int sx,
    int sy,
    void *data
);
bool tick_toplevel_animations(
    struct AgildoServer *server,
    const struct timespec *now
);

/* input.c */
void reset_cursor_mode(struct AgildoServer *server);
void desktop_node_at_ex(
    struct AgildoServer *server,
    double lx,
    double ly,
    struct wlr_surface **surface,
    double *sx,
    double *sy,
    struct AgildoToplevel **out_toplevel,
    struct AgildoXwaylandView **out_xwayland,
    struct AgildoLayerSurface **out_layer
);
void desktop_node_at(
    struct AgildoServer *server,
    double lx,
    double ly,
    struct wlr_surface **surface,
    double *sx,
    double *sy,
    struct AgildoToplevel **out_toplevel,
    struct AgildoLayerSurface **out_layer
);
void begin_interactive(
    struct AgildoToplevel *toplevel,
    enum AgildoCursorMode mode,
    uint32_t edges,
    bool compositor_initiated
);
void begin_interactive_xwayland(
    struct AgildoXwaylandView *view,
    enum AgildoCursorMode mode,
    uint32_t edges,
    bool compositor_initiated
);
bool clamp_xwayland_position(
    struct AgildoXwaylandView *view,
    int win_w,
    int win_h,
    int *in_out_x,
    int *in_out_y,
    bool strict_inside
);
bool surface_belongs_to_dock_reveal(
    struct AgildoServer *server,
    struct wlr_surface *surface
);
double get_surface_visual_scale(struct wlr_surface *surface);
void deactivate_pointer_constraint(struct AgildoServer *server);
void handle_new_pointer_constraint(struct wl_listener *listener, void *data);
void process_cursor_motion(struct AgildoServer *server, uint32_t time);
void server_cursor_motion(struct wl_listener *listener, void *data);
void server_cursor_motion_absolute(struct wl_listener *listener, void *data);
void server_cursor_button(struct wl_listener *listener, void *data);
void server_cursor_axis(struct wl_listener *listener, void *data);
void server_cursor_frame(struct wl_listener *listener, void *data);
bool is_xwayland_seat_client(
    struct AgildoServer *server,
    struct wlr_seat_client *seat_client
);
void detach_xwayland_cursor_surface(struct AgildoServer *server);
void apply_xwayland_cursor_surface(struct AgildoServer *server);
void seat_request_cursor(struct wl_listener *listener, void *data);
void seat_request_set_selection(struct wl_listener *listener, void *data);
void seat_request_set_primary_selection(struct wl_listener *listener, void *data);
bool handle_keybinding(struct AgildoServer *server, uint32_t mods, xkb_keysym_t sym);
void deactivate_kb_shortcuts_inhibitor(struct AgildoServer *server);
void sync_keyboard_shortcuts_inhibitor(
    struct AgildoServer *server,
    struct wlr_surface *surface
);
void handle_new_kb_shortcuts_inhibitor(struct wl_listener *listener, void *data);
void apply_pointer_config_to_device(
    struct AgildoServer *server,
    struct wlr_input_device *device
);
void server_new_input(struct wl_listener *listener, void *data);
void handle_cursor_shape_request(struct wl_listener *listener, void *data);

/* output.c */
void schedule_output_frames(struct AgildoServer *server);
struct wlr_buffer *load_wallpaper_buffer(const char *path);
void update_output_wallpaper(struct AgildoOutput *output);
void update_output_manager_config(struct AgildoServer *server);
void handle_output_manager_apply(struct wl_listener *listener, void *data);
void handle_output_manager_test(struct wl_listener *listener, void *data);
void handle_output_layout_change(struct wl_listener *listener, void *data);
void server_new_output(struct wl_listener *listener, void *data);
void update_xdg_outputs(struct AgildoServer *server);
void bind_xdg_output_manager(
    struct wl_client *client,
    void *data,
    uint32_t version,
    uint32_t id
);

/* layer_shell.c */
void notify_surface_preferred_scale(
    struct wlr_surface *surface,
    struct AgildoOutput *output
);
struct AgildoOutput *get_popup_output(
    struct AgildoServer *server,
    struct wlr_xdg_popup *xdg_popup
);
void arrange_layers(struct AgildoOutput *output);
void unconstrain_xdg_popup(
    struct AgildoServer *server,
    struct wlr_xdg_popup *xdg_popup
);
void server_new_layer_surface(struct wl_listener *listener, void *data);

/* reveal.c */
void mark_backdrop_dirty(struct AgildoServer *server);
bool layer_is_topbar(struct AgildoLayerSurface *layer);
struct AgildoLayerSurface *find_output_topbar_layer(
    struct AgildoOutput *output
);
bool find_maximized_dodge_toplevel(
    struct AgildoServer *server,
    struct AgildoOutput **out_output,
    struct AgildoLayerSurface **out_topbar,
    struct AgildoToplevel **out_toplevel,
    struct AgildoXwaylandView **out_xwayland
);
void apply_topbar_reveal_positions(struct AgildoServer *server);
void reset_topbar_reveal(struct AgildoServer *server, const char *reason);
void sync_topbar_reveal_state(struct AgildoServer *server);
struct AgildoLayerSurface *find_output_dock_layer(
    struct AgildoOutput *output
);
bool dock_should_dodge_maximized(struct AgildoServer *server);
void compute_dock_slide_metrics(
    struct AgildoServer *server,
    struct AgildoOutput *output,
    struct AgildoLayerSurface *dock,
    const struct wlr_box *out_box,
    uint32_t *out_edge,
    int *out_base_pos,
    int *out_hidden_pos,
    int *out_reveal_band_limit
);
void apply_dock_reveal_positions(struct AgildoServer *server);
void reset_dock_reveal(struct AgildoServer *server, const char *reason);
void sync_dock_reveal_state(struct AgildoServer *server);
int handle_dock_dwell_timer(void *data);
int handle_dock_leave_timer(void *data);
int handle_topbar_dwell_timer(void *data);

/* blur.c */
void detach_blur_node_from_entry(
    struct AgildoBlurSurface *entry,
    bool destroy_node
);
void blur_surface_handle_unmap(struct wl_listener *listener, void *data);
void destroy_blur_surface_entry(struct AgildoBlurSurface *entry);
void destroy_all_blur_surfaces(struct AgildoServer *server);
void destroy_output_blur_resources(struct AgildoOutput *output);
void blur_surface_handle_destroy(struct wl_listener *listener, void *data);
struct AgildoBlurSurface *find_blur_surface_entry(
    struct AgildoServer *server,
    struct wlr_surface *surface
);
void detach_blur_node_for_surface(
    struct AgildoServer *server,
    struct wlr_surface *surface
);
void apply_blur_node_presentation(struct AgildoBlurSurface *entry);
void update_output_blur_regions(struct AgildoOutput *output);

/* toplevel.c */
void set_toplevel_maximized(struct AgildoToplevel *toplevel, bool maximize);
void set_toplevel_fullscreen(struct AgildoToplevel *toplevel, bool fullscreen);
void focus_toplevel(struct AgildoToplevel *toplevel);
void cycle_focus(struct AgildoServer *server);
void send_foreign_mapping_for_handle(
    struct wl_resource *shell_res,
    uint32_t id,
    uint32_t pid,
    struct wlr_foreign_toplevel_handle_v1 *handle
);
uint32_t toplevel_client_pid(const struct AgildoToplevel *toplevel);
void broadcast_foreign_mapping_for_xwayland(struct AgildoXwaylandView *view);
bool get_layer_resting_origin(
    struct AgildoServer *server,
    struct AgildoLayerSurface *layer,
    int *out_x,
    int *out_y
);
bool apply_foreign_set_rectangle_event(
    struct AgildoServer *server,
    uint32_t id,
    const struct wlr_foreign_toplevel_handle_v1_set_rectangle_event *event,
    bool *out_has_target,
    struct wlr_box *out_local,
    struct wlr_box *out_layout
);
void update_toplevel_backdrop(struct AgildoToplevel *toplevel);
struct AgildoToplevel *toplevel_from_xdg_surface(struct wlr_xdg_surface *xdg_surface);
void server_new_xdg_toplevel(struct wl_listener *listener, void *data);
void server_new_xdg_popup(struct wl_listener *listener, void *data);
void handle_xdg_activation_request(struct wl_listener *listener, void *data);
void handle_new_toplevel_decoration(struct wl_listener *listener, void *data);

/* xwayland.c */
struct AgildoOutput *get_xwayland_output(struct AgildoXwaylandView *view);
void update_xwayland_cursor(struct AgildoServer *server);
void update_xwayland_xresources(struct AgildoServer *server);
bool get_xwayland_layout_size(
    const struct AgildoXwaylandView *view,
    int *out_w,
    int *out_h
);
void xw_layout_to_x11_pos(
    const struct AgildoXwaylandView *view,
    int lx,
    int ly,
    int *out_x11_x,
    int *out_x11_y
);
void xw_layout_to_x11_size(
    const struct AgildoXwaylandView *view,
    int lw,
    int lh,
    int *out_x11_w,
    int *out_x11_h
);
void compute_xwayland_maximized_x11_rect(
    struct AgildoXwaylandView *view,
    struct AgildoOutput *output,
    const struct wlr_box *work,
    int *out_x,
    int *out_y,
    int *out_w,
    int *out_h
);
bool xwayland_scaled_point_accepts_input(
    struct wlr_scene_buffer *buffer,
    double *sx,
    double *sy
);
void apply_xwayland_scene_scale(struct AgildoXwaylandView *view);
void reapply_all_xwayland_scales(struct AgildoServer *server);
bool is_client_xwayland(
    const struct AgildoServer *server,
    const struct wl_client *client
);
void update_xwayland_workarea(struct AgildoServer *server);
void handle_xwayland_ready(struct wl_listener *listener, void *data);
const char *xwayland_effective_app_id(const struct wlr_xwayland_surface *xs);
void focus_xwayland_view(struct AgildoXwaylandView *view);
void set_xwayland_maximized(struct AgildoXwaylandView *view, bool maximize);
void set_xwayland_fullscreen(struct AgildoXwaylandView *view, bool fullscreen);
void server_new_xwayland_surface(struct wl_listener *listener, void *data);

/* protocols.c */
int handle_control_fifo(int fd, uint32_t mask, void *data);
uint32_t clamp_cursor_size_u32(uint32_t size);
void export_cursor_env(struct AgildoServer *server);
void agildo_shell_bind(
    struct wl_client *client,
    void *data,
    uint32_t version,
    uint32_t id
);
bool agildo_global_filter(
    const struct wl_client *client,
    const struct wl_global *global,
    void *data
);
void broadcast_settings_xwayland_default_scale(struct AgildoServer *server);
void broadcast_settings_xwayland_rules(struct AgildoServer *server);
void agildo_settings_bind(
    struct wl_client *client,
    void *data,
    uint32_t version,
    uint32_t id
);
void server_client_created(struct wl_listener *listener, void *data);

#endif /* AGILDO_WLR_INTERNAL_H */
