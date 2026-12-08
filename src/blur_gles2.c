#include "blur_gles2.h"

#include <EGL/egl.h>
#include <GLES2/gl2ext.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/render/egl.h>
#include <wlr/render/gles2.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/util/log.h>

#ifndef GL_TEXTURE_EXTERNAL_OES
#define GL_TEXTURE_EXTERNAL_OES 0x8D65
#endif

struct AgildoEglSaved {
    EGLDisplay cur_dpy;
    EGLContext cur_ctx;
    EGLSurface cur_draw;
    EGLSurface cur_read;
    EGLDisplay blur_dpy;
    bool switched;
};

static bool blur_egl_make_current(
    struct AgildoBlurContext *ctx,
    struct AgildoEglSaved *saved
) {
    if (ctx == NULL || ctx->wlr_egl == NULL || saved == NULL) {
        return false;
    }
    EGLDisplay dpy = wlr_egl_get_display(ctx->wlr_egl);
    EGLContext egl_ctx = wlr_egl_get_context(ctx->wlr_egl);
    if (dpy == EGL_NO_DISPLAY || egl_ctx == EGL_NO_CONTEXT) {
        return false;
    }

    saved->cur_dpy = eglGetCurrentDisplay();
    saved->cur_ctx = eglGetCurrentContext();
    saved->cur_draw = eglGetCurrentSurface(EGL_DRAW);
    saved->cur_read = eglGetCurrentSurface(EGL_READ);
    saved->blur_dpy = dpy;
    saved->switched = false;

    if (saved->cur_dpy == dpy && saved->cur_ctx == egl_ctx &&
        saved->cur_draw == EGL_NO_SURFACE && saved->cur_read == EGL_NO_SURFACE) {
        return true;
    }

    if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, egl_ctx)) {
        return false;
    }
    saved->switched = true;
    return true;
}

static void blur_egl_restore(const struct AgildoEglSaved *saved) {
    if (saved == NULL || !saved->switched || saved->blur_dpy == EGL_NO_DISPLAY) {
        return;
    }
    if (saved->cur_dpy != EGL_NO_DISPLAY && saved->cur_ctx != EGL_NO_CONTEXT) {
        eglMakeCurrent(saved->cur_dpy, saved->cur_draw, saved->cur_read, saved->cur_ctx);
    } else {
        eglMakeCurrent(saved->blur_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
}

static GLuint compile_shader(GLenum type, const char *src, bool optional) {
    GLuint shader = glCreateShader(type);
    if (shader == 0) {
        return 0;
    }
    glShaderSource(shader, 1, &src, NULL);
    glCompileShader(shader);

    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == GL_FALSE) {
        char log_buf[512];
        GLsizei len = 0;
        glGetShaderInfoLog(shader, (GLsizei)sizeof(log_buf), &len, log_buf);
        wlr_log(
            optional ? WLR_DEBUG : WLR_ERROR,
            "[agildo:blur] erro compilando shader: %.*s",
            (int)len,
            log_buf
        );
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static GLuint link_program(const char *vert_src, const char *frag_src, bool optional) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vert_src, optional);
    if (vs == 0) {
        return 0;
    }
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, frag_src, optional);
    if (fs == 0) {
        glDeleteShader(vs);
        return 0;
    }

    GLuint prog = glCreateProgram();
    if (prog == 0) {
        glDeleteShader(vs);
        glDeleteShader(fs);
        return 0;
    }
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, 0, "a_pos");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (ok == GL_FALSE) {
        char log_buf[512];
        GLsizei len = 0;
        glGetProgramInfoLog(prog, (GLsizei)sizeof(log_buf), &len, log_buf);
        wlr_log(
            optional ? WLR_DEBUG : WLR_ERROR,
            "[agildo:blur] erro linkando programa: %.*s",
            (int)len,
            log_buf
        );
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

static const char *k_quad_vert_src =
    "attribute vec2 a_pos;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "    v_uv = a_pos * 0.5 + 0.5;\n"
    "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "}\n";

static const char *k_down_2d_frag_src =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec2 u_halfpixel;\n"
    "uniform float u_offset;\n"
    "void main() {\n"
    "    vec2 d = u_halfpixel * u_offset;\n"
    "    vec4 sum = texture2D(u_tex, v_uv) * 4.0;\n"
    "    sum += texture2D(u_tex, clamp(v_uv - d, vec2(0.0), vec2(1.0)));\n"
    "    sum += texture2D(u_tex, clamp(v_uv + d, vec2(0.0), vec2(1.0)));\n"
    "    sum += texture2D(u_tex, clamp(v_uv + vec2(d.x, -d.y), vec2(0.0), vec2(1.0)));\n"
    "    sum += texture2D(u_tex, clamp(v_uv - vec2(d.x, -d.y), vec2(0.0), vec2(1.0)));\n"
    "    gl_FragColor = sum / 8.0;\n"
    "}\n";

static const char *k_down_ext_frag_src =
    "#extension GL_OES_EGL_image_external : require\n"
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform samplerExternalOES u_tex;\n"
    "uniform vec2 u_halfpixel;\n"
    "uniform float u_offset;\n"
    "void main() {\n"
    "    vec2 d = u_halfpixel * u_offset;\n"
    "    vec4 sum = texture2D(u_tex, v_uv) * 4.0;\n"
    "    sum += texture2D(u_tex, clamp(v_uv - d, vec2(0.0), vec2(1.0)));\n"
    "    sum += texture2D(u_tex, clamp(v_uv + d, vec2(0.0), vec2(1.0)));\n"
    "    sum += texture2D(u_tex, clamp(v_uv + vec2(d.x, -d.y), vec2(0.0), vec2(1.0)));\n"
    "    sum += texture2D(u_tex, clamp(v_uv - vec2(d.x, -d.y), vec2(0.0), vec2(1.0)));\n"
    "    gl_FragColor = sum / 8.0;\n"
    "}\n";

static const char *k_up_frag_src =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec2 u_halfpixel;\n"
    "uniform float u_offset;\n"
    "void main() {\n"
    "    vec2 d = u_halfpixel * u_offset;\n"
    "    vec4 sum = texture2D(u_tex, clamp(v_uv + vec2(-d.x * 2.0, 0.0), vec2(0.0), vec2(1.0)));\n"
    "    sum += texture2D(u_tex, clamp(v_uv + vec2(-d.x, d.y), vec2(0.0), vec2(1.0))) * 2.0;\n"
    "    sum += texture2D(u_tex, clamp(v_uv + vec2(0.0, d.y * 2.0), vec2(0.0), vec2(1.0)));\n"
    "    sum += texture2D(u_tex, clamp(v_uv + vec2(d.x, d.y), vec2(0.0), vec2(1.0))) * 2.0;\n"
    "    sum += texture2D(u_tex, clamp(v_uv + vec2(d.x * 2.0, 0.0), vec2(0.0), vec2(1.0)));\n"
    "    sum += texture2D(u_tex, clamp(v_uv + vec2(d.x, -d.y), vec2(0.0), vec2(1.0))) * 2.0;\n"
    "    sum += texture2D(u_tex, clamp(v_uv + vec2(0.0, -d.y * 2.0), vec2(0.0), vec2(1.0)));\n"
    "    sum += texture2D(u_tex, clamp(v_uv + vec2(-d.x, -d.y), vec2(0.0), vec2(1.0))) * 2.0;\n"
    "    gl_FragColor = sum / 12.0;\n"
    "}\n";

static const char *k_corner_frag_src =
    "precision mediump float;\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "uniform vec4 u_uv_rect;\n"
    "uniform vec2 u_rect_size;\n"
    "uniform float u_radius;\n"
    "void main() {\n"
    "    vec2 sample_uv = clamp(u_uv_rect.xy + v_uv * u_uv_rect.zw, vec2(0.0), vec2(1.0));\n"
    "    vec4 col = texture2D(u_tex, sample_uv);\n"
    "    float alpha = 1.0;\n"
    "    if (u_radius > 0.5) {\n"
    "        vec2 half_size = u_rect_size * 0.5;\n"
    "        float r = min(u_radius, min(half_size.x, half_size.y));\n"
    "        vec2 px = v_uv * u_rect_size;\n"
    "        vec2 q = abs(px - half_size) - (half_size - vec2(r));\n"
    "        float dist = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
    "        alpha = 1.0 - smoothstep(-0.75, 0.75, dist);\n"
    "        if (alpha <= 0.001) {\n"
    "            discard;\n"
    "        }\n"
    "    }\n"
    "    gl_FragColor = vec4(col.rgb * alpha, alpha);\n"
    "}\n";

static void draw_fullscreen_quad(struct AgildoBlurContext *ctx) {
    glBindBuffer(GL_ARRAY_BUFFER, ctx->quad_vbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (const void *)0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static void prepare_gl_state_for_blur(void) {
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glActiveTexture(GL_TEXTURE0);
}

bool agildo_blur_init(struct AgildoBlurContext *ctx, struct wlr_renderer *renderer) {
    if (ctx == NULL) {
        return false;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->renderer = renderer;

    if (renderer == NULL || !wlr_renderer_is_gles2(renderer)) {
        wlr_log(
            WLR_INFO,
            "[agildo:blur] renderer nao e GLES2; blur desativado (fallback no-op)"
        );
        return false;
    }

    ctx->wlr_egl = wlr_gles2_renderer_get_egl(renderer);
    struct AgildoEglSaved saved = {0};
    if (!blur_egl_make_current(ctx, &saved)) {
        wlr_log(
            WLR_ERROR,
            "[agildo:blur] falha em eglMakeCurrent durante init; blur desativado"
        );
        return false;
    }

    ctx->down_prog_2d = link_program(k_quad_vert_src, k_down_2d_frag_src, false);
    ctx->down_prog_ext = link_program(k_quad_vert_src, k_down_ext_frag_src, true);
    ctx->up_prog = link_program(k_quad_vert_src, k_up_frag_src, false);
    ctx->corner_prog = link_program(k_quad_vert_src, k_corner_frag_src, false);

    if (ctx->down_prog_2d == 0 || ctx->up_prog == 0 || ctx->corner_prog == 0) {
        blur_egl_restore(&saved);
        agildo_blur_finish(ctx);
        wlr_log(WLR_ERROR, "[agildo:blur] falha compilando shaders Dual-Kawase GLES2");
        return false;
    }

    ctx->down2d_tex = glGetUniformLocation(ctx->down_prog_2d, "u_tex");
    ctx->down2d_halfpixel = glGetUniformLocation(ctx->down_prog_2d, "u_halfpixel");
    ctx->down2d_offset = glGetUniformLocation(ctx->down_prog_2d, "u_offset");

    if (ctx->down_prog_ext != 0) {
        ctx->downext_tex = glGetUniformLocation(ctx->down_prog_ext, "u_tex");
        ctx->downext_halfpixel = glGetUniformLocation(ctx->down_prog_ext, "u_halfpixel");
        ctx->downext_offset = glGetUniformLocation(ctx->down_prog_ext, "u_offset");
    }

    ctx->up_tex = glGetUniformLocation(ctx->up_prog, "u_tex");
    ctx->up_halfpixel = glGetUniformLocation(ctx->up_prog, "u_halfpixel");
    ctx->up_offset = glGetUniformLocation(ctx->up_prog, "u_offset");

    ctx->corner_tex = glGetUniformLocation(ctx->corner_prog, "u_tex");
    ctx->corner_uv_rect = glGetUniformLocation(ctx->corner_prog, "u_uv_rect");
    ctx->corner_rect_size = glGetUniformLocation(ctx->corner_prog, "u_rect_size");
    ctx->corner_radius = glGetUniformLocation(ctx->corner_prog, "u_radius");

    static const GLfloat k_verts[8] = {
        -1.0f, -1.0f,
         1.0f, -1.0f,
        -1.0f,  1.0f,
         1.0f,  1.0f,
    };
    glGenBuffers(1, &ctx->quad_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, ctx->quad_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(k_verts), k_verts, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    blur_egl_restore(&saved);

    if (ctx->quad_vbo == 0) {
        agildo_blur_finish(ctx);
        return false;
    }

    ctx->available = true;
    wlr_log(
        WLR_INFO,
        "[agildo:blur] shaders Dual-Kawase GLES2 inicializados com sucesso (oes_ext=%d)",
        ctx->down_prog_ext != 0 ? 1 : 0
    );
    return true;
}

void agildo_blur_pyramid_finish(
    struct AgildoBlurContext *ctx,
    struct AgildoBlurPyramid *pyr
) {
    if (pyr == NULL) {
        return;
    }
    struct AgildoEglSaved saved = {0};
    bool has_egl = (ctx != NULL && blur_egl_make_current(ctx, &saved));
    if (has_egl) {
        for (int i = 0; i < 3; ++i) {
            if (pyr->fbo[i] != 0) {
                glDeleteFramebuffers(1, &pyr->fbo[i]);
            }
            if (pyr->tex[i] != 0) {
                glDeleteTextures(1, &pyr->tex[i]);
            }
        }
        blur_egl_restore(&saved);
    }
    memset(pyr, 0, sizeof(*pyr));
}

void agildo_blur_finish(struct AgildoBlurContext *ctx) {
    if (ctx == NULL) {
        return;
    }
    struct AgildoEglSaved saved = {0};
    bool has_egl = blur_egl_make_current(ctx, &saved);
    if (has_egl) {
        if (ctx->down_prog_2d != 0) glDeleteProgram(ctx->down_prog_2d);
        if (ctx->down_prog_ext != 0) glDeleteProgram(ctx->down_prog_ext);
        if (ctx->up_prog != 0) glDeleteProgram(ctx->up_prog);
        if (ctx->corner_prog != 0) glDeleteProgram(ctx->corner_prog);
        if (ctx->quad_vbo != 0) glDeleteBuffers(1, &ctx->quad_vbo);
        blur_egl_restore(&saved);
    }
    memset(ctx, 0, sizeof(*ctx));
}

static bool ensure_blur_pyramid(
    struct AgildoBlurPyramid *pyr,
    int base_w,
    int base_h
) {
    if (pyr == NULL || base_w <= 0 || base_h <= 0) {
        return false;
    }
    if (pyr->width == base_w && pyr->height == base_h &&
        pyr->fbo[0] != 0 && pyr->tex[0] != 0) {
        return true;
    }

    for (int i = 0; i < 3; ++i) {
        if (pyr->fbo[i] != 0) {
            glDeleteFramebuffers(1, &pyr->fbo[i]);
            pyr->fbo[i] = 0;
        }
        if (pyr->tex[i] != 0) {
            glDeleteTextures(1, &pyr->tex[i]);
            pyr->tex[i] = 0;
        }
    }

    int w = base_w;
    int h = base_h;
    for (int i = 0; i < 3; ++i) {
        w = w / 2;
        h = h / 2;
        if (w < 16) w = 16;
        if (h < 16) h = 16;
        pyr->mip_w[i] = w;
        pyr->mip_h[i] = h;

        glGenTextures(1, &pyr->tex[i]);
        glBindTexture(GL_TEXTURE_2D, pyr->tex[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

        glGenFramebuffers(1, &pyr->fbo[i]);
        glBindFramebuffer(GL_FRAMEBUFFER, pyr->fbo[i]);
        glFramebufferTexture2D(
            GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, pyr->tex[i], 0
        );
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glBindTexture(GL_TEXTURE_2D, 0);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            for (int j = 0; j <= i; ++j) {
                if (pyr->fbo[j] != 0) glDeleteFramebuffers(1, &pyr->fbo[j]);
                if (pyr->tex[j] != 0) glDeleteTextures(1, &pyr->tex[j]);
            }
            memset(pyr, 0, sizeof(*pyr));
            return false;
        }
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    pyr->width = base_w;
    pyr->height = base_h;
    return true;
}

static void run_downsample_pass(
    struct AgildoBlurContext *ctx,
    GLuint dst_fbo,
    int dst_w,
    int dst_h,
    GLenum src_target,
    GLuint src_tex,
    int src_w,
    int src_h,
    float offset
) {
    bool use_ext = (src_target == GL_TEXTURE_EXTERNAL_OES);
    GLuint prog = use_ext ? ctx->down_prog_ext : ctx->down_prog_2d;
    GLint loc_tex = use_ext ? ctx->downext_tex : ctx->down2d_tex;
    GLint loc_hp = use_ext ? ctx->downext_halfpixel : ctx->down2d_halfpixel;
    GLint loc_off = use_ext ? ctx->downext_offset : ctx->down2d_offset;

    glBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);
    glViewport(0, 0, dst_w, dst_h);
    glUseProgram(prog);
    glBindTexture(src_target, src_tex);
    glTexParameteri(src_target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(src_target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(src_target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(src_target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glUniform1i(loc_tex, 0);
    glUniform2f(loc_hp, 0.5f / (float)src_w, 0.5f / (float)src_h);
    glUniform1f(loc_off, offset);
    draw_fullscreen_quad(ctx);
    glBindTexture(src_target, 0);
}

static void run_upsample_pass(
    struct AgildoBlurContext *ctx,
    GLuint dst_fbo,
    int dst_w,
    int dst_h,
    GLuint src_tex,
    int src_w,
    int src_h,
    float offset
) {
    glBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);
    glViewport(0, 0, dst_w, dst_h);
    glUseProgram(ctx->up_prog);
    glBindTexture(GL_TEXTURE_2D, src_tex);
    glUniform1i(ctx->up_tex, 0);
    glUniform2f(ctx->up_halfpixel, 0.5f / (float)src_w, 0.5f / (float)src_h);
    glUniform1f(ctx->up_offset, offset);
    draw_fullscreen_quad(ctx);
    glBindTexture(GL_TEXTURE_2D, 0);
}

bool agildo_blur_run_kawase(
    struct AgildoBlurContext *ctx,
    struct AgildoBlurPyramid *pyr,
    struct wlr_texture *backdrop_tex,
    uint32_t strength
) {
    if (ctx == NULL || !ctx->available || pyr == NULL || backdrop_tex == NULL ||
        backdrop_tex->width == 0 || backdrop_tex->height == 0 ||
        !wlr_texture_is_gles2(backdrop_tex)) {
        return false;
    }

    struct wlr_gles2_texture_attribs attribs = {0};
    wlr_gles2_texture_get_attribs(backdrop_tex, &attribs);
    if (attribs.tex == 0) {
        return false;
    }
    if (attribs.target == GL_TEXTURE_EXTERNAL_OES && ctx->down_prog_ext == 0) {
        return false;
    }
    if (attribs.target != GL_TEXTURE_2D && attribs.target != GL_TEXTURE_EXTERNAL_OES) {
        return false;
    }

    struct AgildoEglSaved saved = {0};
    if (!blur_egl_make_current(ctx, &saved)) {
        return false;
    }

    if (!ensure_blur_pyramid(pyr, (int)backdrop_tex->width, (int)backdrop_tex->height)) {
        blur_egl_restore(&saved);
        return false;
    }

    prepare_gl_state_for_blur();

    float offset = 1.75f;
    int levels = 3;
    if (strength <= 1) {
        levels = 2;
        offset = 1.25f;
    } else if (strength >= 3) {
        levels = 3;
        offset = 2.40f;
    }

    run_downsample_pass(
        ctx,
        pyr->fbo[0],
        pyr->mip_w[0],
        pyr->mip_h[0],
        attribs.target,
        attribs.tex,
        (int)backdrop_tex->width,
        (int)backdrop_tex->height,
        offset
    );
    run_downsample_pass(
        ctx,
        pyr->fbo[1],
        pyr->mip_w[1],
        pyr->mip_h[1],
        GL_TEXTURE_2D,
        pyr->tex[0],
        pyr->mip_w[0],
        pyr->mip_h[0],
        offset
    );
    if (levels >= 3) {
        run_downsample_pass(
            ctx,
            pyr->fbo[2],
            pyr->mip_w[2],
            pyr->mip_h[2],
            GL_TEXTURE_2D,
            pyr->tex[1],
            pyr->mip_w[1],
            pyr->mip_h[1],
            offset
        );
        run_upsample_pass(
            ctx,
            pyr->fbo[1],
            pyr->mip_w[1],
            pyr->mip_h[1],
            pyr->tex[2],
            pyr->mip_w[2],
            pyr->mip_h[2],
            offset
        );
    }
    run_upsample_pass(
        ctx,
        pyr->fbo[0],
        pyr->mip_w[0],
        pyr->mip_h[0],
        pyr->tex[1],
        pyr->mip_w[1],
        pyr->mip_h[1],
        offset
    );

    glUseProgram(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    blur_egl_restore(&saved);
    return true;
}

bool agildo_blur_render_rounded_region(
    struct AgildoBlurContext *ctx,
    struct AgildoBlurPyramid *pyr,
    struct wlr_buffer *dst_buf,
    float u0,
    float v0,
    float du,
    float dv,
    float radius_px
) {
    if (ctx == NULL || !ctx->available || pyr == NULL || pyr->tex[0] == 0 ||
        dst_buf == NULL || dst_buf->width <= 0 || dst_buf->height <= 0 ||
        du <= 0.0f || dv <= 0.0f) {
        return false;
    }

    struct AgildoEglSaved saved = {0};
    if (!blur_egl_make_current(ctx, &saved)) {
        return false;
    }

    GLuint dst_fbo = wlr_gles2_renderer_get_buffer_fbo(ctx->renderer, dst_buf);
    if (dst_fbo == 0) {
        blur_egl_restore(&saved);
        return false;
    }

    prepare_gl_state_for_blur();
    glBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);
    glViewport(0, 0, dst_buf->width, dst_buf->height);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glUseProgram(ctx->corner_prog);
    glBindTexture(GL_TEXTURE_2D, pyr->tex[0]);
    glUniform1i(ctx->corner_tex, 0);
    glUniform4f(ctx->corner_uv_rect, u0, v0, du, dv);
    glUniform2f(ctx->corner_rect_size, (float)dst_buf->width, (float)dst_buf->height);
    glUniform1f(ctx->corner_radius, radius_px);
    draw_fullscreen_quad(ctx);

    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    blur_egl_restore(&saved);
    return true;
}
