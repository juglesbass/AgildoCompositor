#ifndef AGILDO_BLUR_GLES2_H
#define AGILDO_BLUR_GLES2_H

#include <GLES2/gl2.h>
#include <stdbool.h>
#include <stdint.h>

struct wlr_buffer;
struct wlr_egl;
struct wlr_renderer;
struct wlr_texture;

struct AgildoBlurContext {
    bool available;
    struct wlr_renderer *renderer;
    struct wlr_egl *wlr_egl;

    GLuint down_prog_2d;
    GLuint down_prog_ext;
    GLuint up_prog;
    GLuint corner_prog;
    GLuint quad_vbo;

    GLint down2d_tex;
    GLint down2d_halfpixel;
    GLint down2d_offset;

    GLint downext_tex;
    GLint downext_halfpixel;
    GLint downext_offset;

    GLint up_tex;
    GLint up_halfpixel;
    GLint up_offset;

    GLint corner_tex;
    GLint corner_uv_rect;
    GLint corner_rect_size;
    GLint corner_radius;
};

struct AgildoBlurPyramid {
    int width;
    int height;
    GLuint fbo[3];
    GLuint tex[3];
    int mip_w[3];
    int mip_h[3];
};

bool agildo_blur_init(struct AgildoBlurContext *ctx, struct wlr_renderer *renderer);
void agildo_blur_finish(struct AgildoBlurContext *ctx);
void agildo_blur_pyramid_finish(
    struct AgildoBlurContext *ctx,
    struct AgildoBlurPyramid *pyr
);

bool agildo_blur_run_kawase(
    struct AgildoBlurContext *ctx,
    struct AgildoBlurPyramid *pyr,
    struct wlr_texture *backdrop_tex,
    uint32_t strength
);

bool agildo_blur_render_rounded_region(
    struct AgildoBlurContext *ctx,
    struct AgildoBlurPyramid *pyr,
    struct wlr_buffer *dst_buf,
    float u0,
    float v0,
    float du,
    float dv,
    float radius_px
);

#endif
