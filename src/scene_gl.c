/*
 * scene_gl.c — the GL renderer of a scene graph (src/scene.c).
 *
 * Everything loads at run time through the window's context
 * (fdk_window_gl_proc); libfdk links nothing new. A window with a
 * context keeps its GPU resources in win->scene_gl: two small shader
 * programs, a vertex buffer, a frame texture that holds the window's
 * picture between frames (so a partial redraw is possible), a texture
 * per image node and per rasterised path, and an offscreen framebuffer
 * per layer node.
 *
 * Drawing model: the shaders output premultiplied colours and every
 * blend is a function of them (source-over is ONE, ONE_MINUS_SRC_ALPHA;
 * plus is ONE, ONE), so a layer accumulates correctly over nothing.
 * The frame is cleared to the scene's background and drawn into the
 * window with the source-over blend, which is exact over an opaque
 * frame.
 *
 * Shapes (rectangles, rounded rectangles, circles) are batches of
 * quads: the fragment shader evaluates the shape's signed distance in
 * the shape's own units and turns it into coverage, so a shape stays
 * crisp under any affine transform. Images are textured quads,
 * filtered premultiplied like the canvas does. Paths are rasterised
 * with the canvas in device pixels, in window-aligned axes (never
 * resampled), once per content, transform and place, and kept as
 * textures. A layer is drawn into a framebuffer sized to its box and
 * composited as one quad. A frame that cannot be completed (a texture
 * or framebuffer that could not be made) is drawn by the CPU instead.
 *
 * What goes to the CPU instead: a blend mode other than source-over or
 * plus, a clip under a rotated or skewed transform (a scissor is a
 * rectangle in window pixels), a layer when framebuffer objects are
 * not available. fdk__scene_gl_present answers before drawing
 * anything, and the caller presents through the canvas then.
 */
#include "fdk_internal.h"
#include "scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* GL constants used here (no GL header: everything by value) */
#define GL_TRIANGLES 0x0004u
#define GL_ONE 1u
#define GL_ZERO 0u
#define GL_ONE_MINUS_SRC_ALPHA 0x0303u
#define GL_BLEND 0x0BE2u
#define GL_SCISSOR_TEST 0x0C11u
#define GL_FLOAT_ 0x1406u
#define GL_UNPACK_ALIGNMENT 0x0CF5u
#define GL_TEXTURE_2D 0x0DE1u
#define GL_UNSIGNED_BYTE 0x1401u
#define GL_RGBA 0x1908u
#define GL_LINEAR 0x2601u
#define GL_TEXTURE_MAG_FILTER 0x2800u
#define GL_TEXTURE_MIN_FILTER 0x2801u
#define GL_TEXTURE_WRAP_S 0x2802u
#define GL_TEXTURE_WRAP_T 0x2803u
#define GL_COLOR_BUFFER_BIT 0x4000u
#define GL_TEXTURE0 0x84C0u
#define GL_TEXTURE1 0x84C1u
#define GL_CLAMP_TO_EDGE 0x812Fu
#define GL_ARRAY_BUFFER 0x8892u
#define GL_STREAM_DRAW 0x88E0u
#define GL_FRAGMENT_SHADER 0x8B30u
#define GL_VERTEX_SHADER 0x8B31u
#define GL_COMPILE_STATUS 0x8B81u
#define GL_LINK_STATUS 0x8B82u
#define GL_COLOR_ATTACHMENT0 0x8CE0u
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5u
#define GL_FRAMEBUFFER 0x8D40u
#define GL_PROJECTION 0x1701u
#define GL_MODELVIEW 0x1700u

/* the blend modes as the shader numbers them: the public enum's order
 * (checked below, so a new mode in fdk.h cannot silently shift them) */
#define GLM_MULTIPLY 12
#define GLM_SCREEN 13
#define GLM_OVERLAY 14
#define GLM_DARKEN 15
#define GLM_LIGHTEN 16
#define GLM_COLOR_DODGE 17
#define GLM_COLOR_BURN 18
#define GLM_HARD_LIGHT 19
#define GLM_SOFT_LIGHT 20
#define GLM_DIFFERENCE 21
#define GLM_EXCLUSION 22
#define GLM_PLUS 23
#define GLM_HUE 24
#define GLM_SATURATION 25
#define GLM_COLOR 26
#define GLM_LUMINOSITY 27
#define GLM_XOR 11

_Static_assert(FDK_BLEND_MULTIPLY == GLM_MULTIPLY && FDK_BLEND_SCREEN == GLM_SCREEN &&
                   FDK_BLEND_OVERLAY == GLM_OVERLAY && FDK_BLEND_DARKEN == GLM_DARKEN &&
                   FDK_BLEND_LIGHTEN == GLM_LIGHTEN &&
                   FDK_BLEND_COLOR_DODGE == GLM_COLOR_DODGE &&
                   FDK_BLEND_COLOR_BURN == GLM_COLOR_BURN &&
                   FDK_BLEND_HARD_LIGHT == GLM_HARD_LIGHT &&
                   FDK_BLEND_SOFT_LIGHT == GLM_SOFT_LIGHT &&
                   FDK_BLEND_DIFFERENCE == GLM_DIFFERENCE &&
                   FDK_BLEND_EXCLUSION == GLM_EXCLUSION && FDK_BLEND_PLUS == GLM_PLUS &&
                   FDK_BLEND_HUE == GLM_HUE && FDK_BLEND_SATURATION == GLM_SATURATION &&
                   FDK_BLEND_COLOR == GLM_COLOR && FDK_BLEND_LUMINOSITY == GLM_LUMINOSITY &&
                   FDK_BLEND_XOR == GLM_XOR,
               "the shader's blend mode numbers follow fdk_blend_mode");

typedef char GLchar_;
typedef unsigned int GLenum_;
typedef int GLint_;
typedef unsigned int GLuint_;
typedef int GLsizei_;
typedef unsigned char GLboolean_;
typedef float GLfloat_;
typedef void GLvoid_;
typedef ptrdiff_t GLsizeiptr_;

#define FDK_GL_FUNCS(X)                                                                           \
    X(GLuint_, CreateShader, (GLenum_))                                                           \
    X(void, ShaderSource, (GLuint_, GLsizei_, const GLchar_ *const *, const GLint_ *))             \
    X(void, CompileShader, (GLuint_))                                                             \
    X(void, GetShaderiv, (GLuint_, GLenum_, GLint_ *))                                            \
    X(void, GetShaderInfoLog, (GLuint_, GLsizei_, GLsizei_ *, GLchar_ *))                         \
    X(void, DeleteShader, (GLuint_))                                                              \
    X(GLuint_, CreateProgram, (void))                                                             \
    X(void, AttachShader, (GLuint_, GLuint_))                                                     \
    X(void, BindAttribLocation, (GLuint_, GLuint_, const GLchar_ *))                               \
    X(void, LinkProgram, (GLuint_))                                                               \
    X(void, GetProgramiv, (GLuint_, GLenum_, GLint_ *))                                           \
    X(void, GetProgramInfoLog, (GLuint_, GLsizei_, GLsizei_ *, GLchar_ *))                         \
    X(void, DeleteProgram, (GLuint_))                                                             \
    X(void, UseProgram, (GLuint_))                                                                \
    X(GLint_, GetUniformLocation, (GLuint_, const GLchar_ *))                                      \
    X(void, Uniform1i, (GLint_, GLint_))                                                          \
    X(void, Uniform1f, (GLint_, GLfloat_))                                                        \
    X(void, ActiveTexture, (GLenum_))                                                             \
    X(void, EnableVertexAttribArray, (GLuint_))                                                   \
    X(void, DisableVertexAttribArray, (GLuint_))                                                  \
    X(void, VertexAttribPointer, (GLuint_, GLint_, GLenum_, GLboolean_, GLsizei_,                 \
                                  const GLvoid_ *))                                                \
    X(void, DrawArrays, (GLenum_, GLint_, GLsizei_))                                               \
    X(void, GenBuffers, (GLsizei_, GLuint_ *))                                                    \
    X(void, DeleteBuffers, (GLsizei_, const GLuint_ *))                                           \
    X(void, BindBuffer, (GLenum_, GLuint_))                                                       \
    X(void, BufferData, (GLenum_, GLsizeiptr_, const GLvoid_ *, GLenum_))                          \
    X(void, GenTextures, (GLsizei_, GLuint_ *))                                                   \
    X(void, DeleteTextures, (GLsizei_, const GLuint_ *))                                          \
    X(void, BindTexture, (GLenum_, GLuint_))                                                      \
    X(void, TexParameteri, (GLenum_, GLenum_, GLint_))                                            \
    X(void, TexImage2D, (GLenum_, GLint_, GLint_, GLsizei_, GLsizei_, GLint_, GLenum_, GLenum_,  \
                         const GLvoid_ *))                                                        \
    X(void, TexSubImage2D, (GLenum_, GLint_, GLint_, GLint_, GLsizei_, GLsizei_, GLenum_,       \
                            GLenum_, const GLvoid_ *))                                             \
    X(void, PixelStorei, (GLenum_, GLint_))                                                       \
    X(void, Enable, (GLenum_))                                                                    \
    X(void, Disable, (GLenum_))                                                                   \
    X(void, BlendFunc, (GLenum_, GLenum_))                                                        \
    X(void, Scissor, (GLint_, GLint_, GLsizei_, GLsizei_))                                        \
    X(void, Viewport, (GLint_, GLint_, GLsizei_, GLsizei_))                                       \
    X(void, ClearColor, (GLfloat_, GLfloat_, GLfloat_, GLfloat_))                                 \
    X(void, Clear, (unsigned))                                                                    \
    X(void, ReadPixels, (GLint_, GLint_, GLsizei_, GLsizei_, GLenum_, GLenum_, void *))            \
    X(void, MatrixMode, (GLenum_))                                                                \
    X(void, LoadIdentity, (void))                                                                 \
    X(void, Ortho, (double, double, double, double, double, double))                               \
    X(void, Flush, (void))
/* the framebuffer objects: core names, or the EXT names on older GL */
#define FDK_GL_FBO_FUNCS(X)                                                                       \
    X(void, GenFramebuffers, (GLsizei_, GLuint_ *))                                               \
    X(void, DeleteFramebuffers, (GLsizei_, const GLuint_ *))                                      \
    X(void, BindFramebuffer, (GLenum_, GLuint_))                                                  \
    X(void, FramebufferTexture2D, (GLenum_, GLenum_, GLenum_, GLuint_, GLint_))                    \
    X(GLenum_, CheckFramebufferStatus, (GLenum_))

#define FDK_GL_DECLARE(type, name, args) static type (*p##name) args;
FDK_GL_FUNCS(FDK_GL_DECLARE)
FDK_GL_FBO_FUNCS(FDK_GL_DECLARE)
#undef FDK_GL_DECLARE

typedef struct {
    fdk_node *node;
    uint64_t serial; /* the node's: a destroyed node's entry is not reused */
    uint64_t version;
    int raster;     /* a path rasterised in device pixels; otherwise an image */
    fdk_matrix m;   /* the raster's matrix: node units to window pixels */
    int x0, y0;     /* a raster's origin in window pixels */
    unsigned tex;
    int w, h;
    unsigned char atlas; /* the raster is in an atlas page: page, class, slot */
    unsigned char page, cls;
    unsigned short slot;
} scene_texture;

/* ------------------------------------------------------------- the atlas ---
 * Small path rasters (up to 254 x 254) live in pages of one texture, in
 * square slots of a power-of-two side with a transparent ring of one
 * texel, and the quads that show them are drawn in one call per page
 * (flush_tex). A raster that changes is drawn into its slot again — one
 * sub-image upload, no texture reallocated — while it fits, and takes
 * another slot when it does not; a raster without a slot keeps a texture
 * of its own. A page is 1024 x 1024 in four bands: 32-pixel slots (256 of
 * them), 64 (64), 128 (16) and 256 (4). FDK_SCENE_ATLAS=0 turns it off. */
#define ATLAS_PAGE 1024
#define ATLAS_PAGES 4
#define ATLAS_CLASSES 4
#define ATLAS_MIN 32
#define ATLAS_MAX 256
#define ATLAS_SLOTS(c) (ATLAS_PAGE / atlas_side(c) * (ATLAS_PAGE / ATLAS_CLASSES) / atlas_side(c))
#define ATLAS_BYTES 32 /* 256 slots of the smallest class, as bits */

typedef struct {
    fdk_node *node;
    uint64_t serial;
    unsigned fbo, tex;
    int w, h;
} scene_layer;

/* floats per vertex of a shape: position, local position, shape, normal
 * matrix, colour */
#define SHAPE_FLOATS 15

typedef struct {
    fdk_window *win;    /* the window whose context holds everything below */
    int loaded;
    int fbos; /* framebuffer objects are available (layers) */
    unsigned shape_prog, tex_prog, blend_prog;
    int blend_ok; /* the blend program linked: every blend mode on the GPU */
    GLint_ blend_dst, blend_src, blend_mode;
    GLuint_ shape_pos, shape_local, shape_shape, shape_nt, shape_color;
    GLuint_ tex_pos, tex_uv, tex_color;
    GLint_ tex_sampler;
    unsigned vbo;
    unsigned frame_tex, frame_fbo;
    int frame_w, frame_h;
    unsigned scratch_tex, scratch_fbo; /* the blend pass writes here before
                                        * it copies over the target */
    int scratch_w, scratch_h;
    unsigned chrome_tex; /* the window's own chrome (the canvas's pixels
                          * around the content area), drawn over the frame */
    int chrome_stale;    /* the texture was (re)made: every strip is uploaded */
    scene_texture *textures;
    int n_textures, cap_textures;
    scene_layer *layers;
    int n_layers, cap_layers;
    /* what the context did: fdk_scene_stats (read: reset) */
    uint64_t st_frames, st_batches, st_quads, st_textures, st_uploads, st_offscreen;
    /* the draw in progress */
    float *verts;
    int n_verts, cap_verts;
    /* the atlas pages and their slots, and the texture quads waiting */
    unsigned atlas_tex[ATLAS_PAGES];
    unsigned char atlas_used[ATLAS_PAGES][ATLAS_CLASSES][ATLAS_BYTES];
    int use_atlas;
    float *tex_verts;
    int tex_n, tex_cap;
    unsigned tex_batch; /* the page the waiting quads show (0: none) */
    uint64_t st_atlas_uploads, st_tex_batches;
    int failed;          /* a resource could not be made: the frame goes to the CPU */
    int scissor[4];      /* the clip in the target's pixels, top-left origin */
    fdk_rect area;       /* the window pixels being redrawn this pass:
                          * nodes outside it are skipped */
    unsigned target;     /* the framebuffer being drawn */
    unsigned target_tex; /* its colour texture (the backdrop of a blend) */
    int target_w, target_h;
    int off_x, off_y;    /* the window pixels the target's origin is at */
} scene_gl;

static unsigned new_texture(void);
static bool device_box(scene_gl *g, fdk_node *n, fdk_rect *out);
static void atlas_release(scene_gl *g, int page, int cls, int slot);

/* ------------------------------------------------------------ shaders */

static const char *shape_vs =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_local;\n"
    "attribute vec3 a_shape;\n"
    "attribute vec4 a_nt;\n"
    "attribute vec4 a_color;\n"
    "varying vec2 v_local;\n"
    "varying vec3 v_shape;\n"
    "varying vec4 v_nt;\n"
    "varying vec4 v_color;\n"
    "void main() {\n"
    "    gl_Position = gl_ModelViewProjectionMatrix * vec4(a_pos, 0.0, 1.0);\n"
    "    v_local = a_local;\n"
    "    v_shape = a_shape;\n"
    "    v_nt = a_nt;\n"
    "    v_color = a_color;\n"
    "}\n";

/* The signed distance of a rounded box (half size b, corner radius r)
 * in its own units, with the outward normal at the point: along the
 * nearest axis inside the box, radial in a corner. The normal and the
 * distance are taken to device pixels by the inverse transpose of the
 * shape's matrix (a_nt), so a straight edge is a half-plane however it
 * is transformed, and the coverage is the exact part of the pixel it
 * covers (the distribution of a*x + b*y over a unit square is a
 * trapezoid). Along an arc the tangent half-plane stands in. */
static const char *shape_fs =
    "varying vec2 v_local;\n"
    "varying vec3 v_shape;\n"
    "varying vec4 v_nt;\n"
    "varying vec4 v_color;\n"
    "float sdBox(vec2 p, vec2 b, float r, out vec2 n) {\n"
    "    vec2 s = vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);\n"
    "    vec2 q = abs(p) - (b - vec2(r));\n"
    "    vec2 o = max(q, 0.0);\n"
    "    float l = length(o);\n"
    "    if (l > 0.0) {\n"
    "        n = s * o / l;\n"
    "        return l - r;\n"
    "    }\n"
    "    if (q.x > q.y) {\n"
    "        n = vec2(s.x, 0.0);\n"
    "        return q.x - r;\n"
    "    }\n"
    "    n = vec2(0.0, s.y);\n"
    "    return q.y - r;\n"
    "}\n"
    "float halfPlane(vec2 n, float d) {\n"
    "    float a = max(abs(n.x), abs(n.y)), b = min(abs(n.x), abs(n.y));\n"
    "    float hi = 0.5 * (a + b), lo = 0.5 * (a - b), t = -d;\n"
    "    if (t <= -hi) return 0.0;\n"
    "    if (t >= hi) return 1.0;\n"
    "    if (t < -lo) { float u = t + hi; return u * u / (2.0 * a * b); }\n"
    "    if (t > lo) { float u = hi - t; return 1.0 - u * u / (2.0 * a * b); }\n"
    "    return 0.5 + t / a;\n"
    "}\n"
    "void main() {\n"
    "    vec2 b = max(v_shape.xy, vec2(0.0));\n"
    "    float r = clamp(v_shape.z, 0.0, min(b.x, b.y));\n"
    "    vec2 n;\n"
    "    float d = sdBox(v_local, b, r, n);\n"
    "    vec2 g = vec2(v_nt.x * n.x + v_nt.z * n.y, v_nt.y * n.x + v_nt.w * n.y);\n"
    "    float gl = length(g);\n"
    "    float cov = gl > 0.0 ? halfPlane(g / gl, d / gl) : step(d, 0.0);\n"
    "    float a = v_color.a * cov;\n"
    "    gl_FragColor = vec4(v_color.rgb * a, a);\n"
    "}\n";

static const char *tex_vs =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "attribute vec4 a_color;\n"
    "varying vec2 v_uv;\n"
    "varying vec4 v_color;\n"
    "void main() {\n"
    "    gl_Position = gl_ModelViewProjectionMatrix * vec4(a_pos, 0.0, 1.0);\n"
    "    v_uv = a_uv;\n"
    "    v_color = a_color;\n"
    "}\n";

/* textures hold premultiplied colour (images are premultiplied on
 * upload), so linear filtering never bleeds the colour of transparent
 * texels into their neighbours — the canvas filters the same way */
static const char *tex_fs =
    "uniform sampler2D u_tex;\n"
    "varying vec2 v_uv;\n"
    "varying vec4 v_color;\n"
    "void main() {\n"
    "    gl_FragColor = texture2D(u_tex, v_uv) * v_color;\n"
    "}\n";

/* The W3C compositing and blending formulas, as src/composite.c applies
 * them, on premultiplied colours: the backdrop is the target's own
 * texture, the source a buffer holding the node's subtree. */
static const char *blend_vs =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_src;\n"
    "attribute vec2 a_dst;\n"
    "varying vec2 v_src;\n"
    "varying vec2 v_dst;\n"
    "void main() {\n"
    "    gl_Position = gl_ModelViewProjectionMatrix * vec4(a_pos, 0.0, 1.0);\n"
    "    v_src = a_src;\n"
    "    v_dst = a_dst;\n"
    "}\n";

static const char *blend_fs =
    "uniform sampler2D u_dst;\n"
    "uniform sampler2D u_src;\n"
    "uniform int u_mode;\n"
    "varying vec2 v_src;\n"
    "varying vec2 v_dst;\n"
    "bool porterDuff(int m, float as, float ab, out float fa, out float fb) {\n"
    "    if (m == 1) { fa = 0.0; fb = 0.0; }\n"
    "    else if (m == 2) { fa = 1.0; fb = 0.0; }\n"
    "    else if (m == 3) { fa = 0.0; fb = 1.0; }\n"
    "    else if (m == 4) { fa = 1.0; fb = 1.0 - as; }\n"
    "    else if (m == 5) { fa = 1.0 - ab; fb = 1.0; }\n"
    "    else if (m == 6) { fa = ab; fb = 0.0; }\n"
    "    else if (m == 7) { fa = 0.0; fb = as; }\n"
    "    else if (m == 8) { fa = 1.0 - ab; fb = 0.0; }\n"
    "    else if (m == 9) { fa = 0.0; fb = 1.0 - as; }\n"
    "    else if (m == 10) { fa = ab; fb = 1.0 - as; }\n"
    "    else if (m == 11) { fa = 1.0 - ab; fb = 1.0 - as; }\n"
    "    else return false;\n"
    "    return true;\n"
    "}\n"
    "float bScreen(float cb, float cs) { return cb + cs - cb * cs; }\n"
    "float bHardLight(float cb, float cs) {\n"
    "    return cs <= 0.5 ? cb * 2.0 * cs : bScreen(cb, 2.0 * cs - 1.0);\n"
    "}\n"
    "float bOverlay(float cb, float cs) { return bHardLight(cs, cb); }\n"
    "float bColorDodge(float cb, float cs) {\n"
    "    if (cb <= 0.0) return 0.0;\n"
    "    if (cs >= 1.0) return 1.0;\n"
    "    return min(1.0, cb / (1.0 - cs));\n"
    "}\n"
    "float bColorBurn(float cb, float cs) {\n"
    "    if (cb >= 1.0) return 1.0;\n"
    "    if (cs <= 0.0) return 0.0;\n"
    "    return max(0.0, 1.0 - (1.0 - cb) / cs);\n"
    "}\n"
    "float bSoftLight(float cb, float cs) {\n"
    "    float d = cb <= 0.25 ? ((16.0 * cb - 12.0) * cb + 4.0) * cb : sqrt(cb);\n"
    "    return cs <= 0.5 ? cb - (1.0 - 2.0 * cs) * cb * (1.0 - cb)\n"
    "                     : cb + (2.0 * cs - 1.0) * (d - cb);\n"
    "}\n"
    "float channelBlend(float cb, float cs, int m) {\n"
    "    if (m == 12) return cb * cs;\n"
    "    if (m == 13) return bScreen(cb, cs);\n"
    "    if (m == 14) return bOverlay(cb, cs);\n"
    "    if (m == 15) return min(cb, cs);\n"
    "    if (m == 16) return max(cb, cs);\n"
    "    if (m == 17) return bColorDodge(cb, cs);\n"
    "    if (m == 18) return bColorBurn(cb, cs);\n"
    "    if (m == 19) return bHardLight(cb, cs);\n"
    "    if (m == 20) return bSoftLight(cb, cs);\n"
    "    if (m == 21) return abs(cb - cs);\n"
    "    if (m == 22) return cb + cs - 2.0 * cb * cs;\n"
    "    return min(1.0, cb + cs);\n"
    "}\n"
    "float lum(vec3 c) { return 0.3 * c.r + 0.59 * c.g + 0.11 * c.b; }\n"
    "float sat(vec3 c) { return max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b)); }\n"
    "vec3 clipColor(vec3 c) {\n"
    "    float l = lum(c);\n"
    "    float n = min(c.r, min(c.g, c.b)), x = max(c.r, max(c.g, c.b));\n"
    "    if (n < 0.0) {\n"
    "        float k = l / (l - n);\n"
    "        return vec3(l) + (c - vec3(l)) * k;\n"
    "    }\n"
    "    if (x > 1.0) {\n"
    "        float k = (1.0 - l) / (x - l);\n"
    "        return vec3(l) + (c - vec3(l)) * k;\n"
    "    }\n"
    "    return c;\n"
    "}\n"
    "vec3 setLum(vec3 c, float l) { return clipColor(c + vec3(l - lum(c))); }\n"
    "/* SetSat: the largest component becomes s, the smallest 0, the middle\n"
    " * one keeps its proportion between them (stable for equal values) */\n"
    "vec3 setSat(vec3 c, float s) {\n"
    "    float v[3];\n"
    "    v[0] = c.r; v[1] = c.g; v[2] = c.b;\n"
    "    int lo = 0, mid = 1, hi = 2, t;\n"
    "    if (v[lo] > v[mid]) { t = lo; lo = mid; mid = t; }\n"
    "    if (v[mid] > v[hi]) { t = mid; mid = hi; hi = t; }\n"
    "    if (v[lo] > v[mid]) { t = lo; lo = mid; mid = t; }\n"
    "    float mx = v[hi], mn = v[lo], m = v[mid];\n"
    "    float o[3];\n"
    "    o[hi] = s;\n"
    "    o[lo] = 0.0;\n"
    "    o[mid] = mx <= mn ? 0.0 : (m - mn) * s / (mx - mn);\n"
    "    return vec3(o[0], o[1], o[2]);\n"
    "}\n"
    "vec3 colourBlend(int m, vec3 cb, vec3 cs) {\n"
    "    if (m == 24) return setLum(setSat(cs, sat(cb)), lum(cb));\n"
    "    if (m == 25) return setLum(setSat(cb, sat(cs)), lum(cb));\n"
    "    if (m == 26) return setLum(cs, lum(cb));\n"
    "    return setLum(cb, lum(cs));\n"
    "}\n"
    "void main() {\n"
    "    vec4 d = texture2D(u_dst, v_dst);\n"
    "    vec4 s = texture2D(u_src, v_src);\n"
    "    float as = s.a, ab = d.a;\n"
    "    vec3 o;\n"
    "    float ao, fa, fb;\n"
    "    if (porterDuff(u_mode, as, ab, fa, fb)) {\n"
    "        o = fa * s.rgb + fb * d.rgb;\n"
    "        ao = fa * as + fb * ab;\n"
    "    } else {\n"
    "        vec3 cb = ab > 0.0 ? d.rgb / ab : vec3(0.0);\n"
    "        vec3 cs = as > 0.0 ? s.rgb / as : vec3(0.0);\n"
    "        vec3 b = u_mode >= 24 ? colourBlend(u_mode, cb, cs)\n"
    "                              : vec3(channelBlend(cb.r, cs.r, u_mode),\n"
    "                                     channelBlend(cb.g, cs.g, u_mode),\n"
    "                                     channelBlend(cb.b, cs.b, u_mode));\n"
    "        o = (1.0 - ab) * s.rgb + (1.0 - as) * d.rgb + as * ab * b;\n"
    "        ao = as + ab * (1.0 - as);\n"
    "    }\n"
    "    gl_FragColor = vec4(o, ao);\n"
    "}\n";

static unsigned compile(unsigned kind, const char *text)
{
    GLuint_ sh = pCreateShader((GLenum_)kind);
    if (!sh)
        return 0;
    pShaderSource(sh, 1, &text, NULL);
    pCompileShader(sh);
    GLint_ ok = 0;
    pGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        log[0] = 0;
        pGetShaderInfoLog(sh, sizeof log - 1, NULL, log);
        fprintf(stderr, "scene: shader compilation failed: %s\n", log);
        pDeleteShader(sh);
        return 0;
    }
    return sh;
}

static unsigned program(const char *vs, const char *fs, const char *const *names, int n_attribs)
{
    unsigned v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) {
        if (v)
            pDeleteShader(v);
        if (f)
            pDeleteShader(f);
        return 0;
    }
    GLuint_ prog = pCreateProgram();
    if (!prog) {
        pDeleteShader(v);
        pDeleteShader(f);
        return 0;
    }
    pAttachShader(prog, v);
    pAttachShader(prog, f);
    /* the attributes are bound to their indices, so a batch's layout
     * is fixed */
    for (int i = 0; i < n_attribs; i++)
        pBindAttribLocation(prog, (GLuint_)i, names[i]);
    pLinkProgram(prog);
    GLint_ ok = 0;
    pGetProgramiv(prog, GL_LINK_STATUS, &ok);
    pDeleteShader(v);
    pDeleteShader(f);
    if (!ok) {
        char log[1024];
        log[0] = 0;
        pGetProgramInfoLog(prog, sizeof log - 1, NULL, log);
        fprintf(stderr, "scene: program link failed: %s\n", log);
        pDeleteProgram(prog);
        return 0;
    }
    return prog;
}

/* --------------------------------------------------------------- setup */

static scene_gl *ensure(fdk_window *win)
{
    scene_gl *g = win->scene_gl;
    if (g)
        return g->loaded ? g : NULL;
    g = calloc(1, sizeof *g);
    if (g) {
        const char *atlas = getenv("FDK_SCENE_ATLAS");
        g->use_atlas = !atlas || strcmp(atlas, "0") != 0;
    }
    if (!g)
        return NULL;
    g->win = win;
    win->scene_gl = g;
    if (!fdk_window_gl_make_current(win))
        return NULL;
    int missing = 0;
#define FDK_GL_LOAD(type, name, args)                                                                          \
    do {                                                                                           \
        p##name = (type (*) args)fdk_window_gl_proc(win, "gl" #name);                            \
        if (!p##name)                                                                              \
            missing++;                                                                             \
    } while (0);
    FDK_GL_FUNCS(FDK_GL_LOAD)
#undef FDK_GL_LOAD
#define FDK_GL_LOAD_FBO(type, name, args)                                                                      \
    do {                                                                                           \
        p##name = (type (*) args)fdk_window_gl_proc(win, "gl" #name);                            \
        if (!p##name)                                                                              \
            p##name = (type (*) args)fdk_window_gl_proc(win, "gl" #name "EXT");                  \
        if (!p##name)                                                                              \
            g->fbos = 0;                                                                           \
    } while (0);
    g->fbos = 1;
    FDK_GL_FBO_FUNCS(FDK_GL_LOAD_FBO)
#undef FDK_GL_LOAD_FBO
    if (missing) {
        fprintf(stderr, "scene: %d GL functions are missing; the scene is drawn by the CPU\n",
                missing);
        return NULL;
    }
    static const char *shape_names[] = { "a_pos", "a_local", "a_shape", "a_nt", "a_color" };
    static const char *tex_names[] = { "a_pos", "a_uv", "a_color" };
    static const char *blend_names[] = { "a_pos", "a_src", "a_dst" };
    g->shape_prog = program(shape_vs, shape_fs, shape_names, 5);
    g->tex_prog = program(tex_vs, tex_fs, tex_names, 3);
    g->blend_prog = program(blend_vs, blend_fs, blend_names, 3);
    if (!g->shape_prog || !g->tex_prog)
        return NULL;
    /* without the blend program a node with a blend mode of its own
     * sends the frame to the CPU */
    g->blend_ok = g->blend_prog != 0;
    if (g->blend_prog) {
        g->blend_dst = pGetUniformLocation(g->blend_prog, "u_dst");
        g->blend_src = pGetUniformLocation(g->blend_prog, "u_src");
        g->blend_mode = pGetUniformLocation(g->blend_prog, "u_mode");
    }
    g->shape_pos = 0;
    g->shape_local = 1;
    g->shape_shape = 2;
    g->shape_nt = 3;
    g->shape_color = 4;
    g->tex_pos = 0;
    g->tex_uv = 1;
    g->tex_color = 2;
    g->tex_sampler = pGetUniformLocation(g->tex_prog, "u_tex");
    pGenBuffers(1, &g->vbo);
    pEnable(GL_BLEND);
    pPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    g->loaded = 1;
    return g;
}

void fdk__scene_gl_free(fdk_window *win)
{
    scene_gl *g = win->scene_gl;
    if (!g)
        return;
    if (g->loaded && fdk_window_gl_make_current(win)) {
        for (int i = 0; i < g->n_textures; i++)
            pDeleteTextures(1, &g->textures[i].tex);
        for (int i = 0; i < g->n_layers; i++) {
            if (g->fbos)
                pDeleteFramebuffers(1, &g->layers[i].fbo);
            pDeleteTextures(1, &g->layers[i].tex);
        }
        if (g->frame_fbo && g->fbos)
            pDeleteFramebuffers(1, &g->frame_fbo);
        if (g->frame_tex)
            pDeleteTextures(1, &g->frame_tex);
        if (g->chrome_tex)
            pDeleteTextures(1, &g->chrome_tex);
        if (g->scratch_fbo && g->fbos)
            pDeleteFramebuffers(1, &g->scratch_fbo);
        if (g->scratch_tex)
            pDeleteTextures(1, &g->scratch_tex);
        if (g->vbo)
            pDeleteBuffers(1, &g->vbo);
        pDeleteProgram(g->shape_prog);
        pDeleteProgram(g->tex_prog);
        pDeleteProgram(g->blend_prog);
    }
    if (g->loaded)
        for (int p = 0; p < ATLAS_PAGES; p++)
            if (g->atlas_tex[p])
                pDeleteTextures(1, &g->atlas_tex[p]);
    free(g->tex_verts);
    free(g->textures);
    free(g->layers);
    free(g->verts);
    free(g);
    win->scene_gl = NULL;
}

void fdk__scene_gl_forget_node(fdk_window *win, uint64_t serial)
{
    scene_gl *g = win->scene_gl;
    if (!g)
        return;
    bool live = g->loaded && fdk_window_gl_make_current(win);
    for (int i = 0; i < g->n_textures;) {
        if (g->textures[i].serial == serial) {
            if (g->textures[i].atlas)
                atlas_release(g, g->textures[i].page, g->textures[i].cls, g->textures[i].slot);
            else if (live)
                pDeleteTextures(1, &g->textures[i].tex);
            g->textures[i] = g->textures[--g->n_textures];
        } else {
            i++;
        }
    }
    for (int i = 0; i < g->n_layers;) {
        if (g->layers[i].serial == serial) {
            if (live) {
                if (g->fbos)
                    pDeleteFramebuffers(1, &g->layers[i].fbo);
                pDeleteTextures(1, &g->layers[i].tex);
            }
            g->layers[i] = g->layers[--g->n_layers];
        } else {
            i++;
        }
    }
}

void fdk__scene_gl_capabilities(fdk_window *win, fdk_scene_caps *caps)
{
    scene_gl *g = ensure(win);
    if (!g) {
        caps->gpu = false;
        return;
    }
    caps->gpu = true;
    caps->shapes = true;
    caps->images = true;
    caps->raster_paths = true;
    caps->blend_modes = g->blend_ok && g->fbos != 0;
    caps->layers = g->fbos != 0;
    caps->clip_transformed = false;
}

/* ------------------------------------------------------ what the GPU does */

/* whether every node of the subtree can be drawn through GL: clips
 * only under axis-aligned transforms; layers, and nodes with a blend
 * mode of their own (composited like a layer), only with framebuffer
 * objects and the blend program. `dev` maps the parent's units to
 * window pixels. */
static bool gpu_able(fdk_node *n, const fdk_matrix *dev, bool layers)
{
    for (; n; n = n->next) {
        if (!n->visible)
            continue;
        fdk_matrix m = fdk_matrix_multiply(*dev, n->transform);
        if ((n->layer || (n->blend >= 0 && n->blend != FDK_BLEND_SOURCE_OVER)) && !layers)
            return false;
        if (n->clip && (m.b != 0 || m.c != 0))
            return false;
        if (n->layer && !layers)
            return false;
        if (!gpu_able(n->first, &m, layers))
            return false;
    }
    return true;
}

/* ---------------------------------------------------------- the frame */

static bool make_frame(scene_gl *g, int w, int h)
{
    if (g->frame_w == w && g->frame_h == h)
        return true;
    if (g->frame_fbo)
        pDeleteFramebuffers(1, &g->frame_fbo);
    if (g->frame_tex)
        pDeleteTextures(1, &g->frame_tex);
    g->frame_fbo = g->frame_tex = 0;
    g->frame_w = g->frame_h = 0;
    if (g->chrome_tex)
        pDeleteTextures(1, &g->chrome_tex);
    g->chrome_tex = new_texture();
    /* its storage: the whole window, uploaded part by part */
    pTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    g->chrome_stale = 1;
    pGenTextures(1, &g->frame_tex);
    pBindTexture(GL_TEXTURE_2D, g->frame_tex);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    pTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    pGenFramebuffers(1, &g->frame_fbo);
    pBindFramebuffer(GL_FRAMEBUFFER, g->frame_fbo);
    pFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g->frame_tex, 0);
    GLenum_ status = pCheckFramebufferStatus(GL_FRAMEBUFFER);
    pBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        pDeleteFramebuffers(1, &g->frame_fbo);
        pDeleteTextures(1, &g->frame_tex);
        g->frame_fbo = g->frame_tex = 0;
        return false;
    }
    g->frame_w = w;
    g->frame_h = h;
    return true;
}

/* shapes and textures are premultiplied and composite source-over; a
 * copy from a buffer replaces the target */
static void blend_for(bool replace)
{
    if (replace)
        pBlendFunc(GL_ONE, GL_ZERO);
    else
        pBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

/* the framebuffer drawn into next: the window (0, no texture) or an
 * offscreen buffer with its colour texture. Each target has its own
 * size, its own projection (pixels, top-left origin) and its own place
 * in the window's pixels. */
static void set_target(scene_gl *g, unsigned fbo, unsigned tex, int w, int h, int off_x, int off_y)
{
    pBindFramebuffer(GL_FRAMEBUFFER, fbo);
    g->target = fbo;
    g->target_tex = tex;
    g->target_w = w;
    g->target_h = h;
    g->off_x = off_x;
    g->off_y = off_y;
    pViewport(0, 0, w, h);
    pMatrixMode(GL_PROJECTION);
    pLoadIdentity();
    pOrtho(0, w, h, 0, -1, 1);
    pMatrixMode(GL_MODELVIEW);
    pLoadIdentity();
}

/* the clip of the target, in its pixels with a top-left origin; an
 * empty rectangle disables drawing (GL cannot scissor to nothing) */
static void set_scissor(scene_gl *g, int x, int y, int w, int h)
{
    g->scissor[0] = x;
    g->scissor[1] = y;
    g->scissor[2] = w;
    g->scissor[3] = h;
    if (w > 0 && h > 0) {
        pEnable(GL_SCISSOR_TEST);
        pScissor(x, g->target_h - (y + h), w, h);
    } else {
        /* keep the test on with a rectangle outside the target */
        pScissor(0, g->target_h + 1, 1, 1);
    }
}

static bool reserve_verts(scene_gl *g, int more)
{
    if (g->n_verts + more <= g->cap_verts)
        return true;
    int cap = g->cap_verts ? g->cap_verts * 2 : 256;
    while (cap < g->n_verts + more)
        cap *= 2;
    float *v = realloc(g->verts, (size_t)cap * SHAPE_FLOATS * sizeof *v);
    if (!v)
        return false;
    g->verts = v;
    g->cap_verts = cap;
    return true;
}

/* the shapes collected so far, in one draw */
/* the texture quads waiting (atlas rasters of one page) in one call;
 * the vertices are those of tex_quad */
static void flush_tex(scene_gl *g)
{
    if (!g->tex_n)
        return;
    pUseProgram(g->tex_prog);
    pActiveTexture(GL_TEXTURE0);
    pBindTexture(GL_TEXTURE_2D, g->tex_batch);
    pUniform1i(g->tex_sampler, 0);
    blend_for(false);
    pBindBuffer(GL_ARRAY_BUFFER, g->vbo);
    pBufferData(GL_ARRAY_BUFFER, (GLsizeiptr_)(g->tex_n * 8 * (int)sizeof(float)), g->tex_verts,
                GL_STREAM_DRAW);
    GLsizei_ stride = 8 * (GLsizei_)sizeof(float);
    pEnableVertexAttribArray(g->tex_pos);
    pVertexAttribPointer(g->tex_pos, 2, GL_FLOAT_, 0, stride, (const GLvoid_ *)0);
    pEnableVertexAttribArray(g->tex_uv);
    pVertexAttribPointer(g->tex_uv, 2, GL_FLOAT_, 0, stride, (const GLvoid_ *)(2 * sizeof(float)));
    pEnableVertexAttribArray(g->tex_color);
    pVertexAttribPointer(g->tex_color, 4, GL_FLOAT_, 0, stride,
                         (const GLvoid_ *)(4 * sizeof(float)));
    pDrawArrays(GL_TRIANGLES, 0, g->tex_n);
    g->st_tex_batches++;
    g->tex_n = 0;
    g->tex_batch = 0;
}

static void flush_batch(scene_gl *g);

static void flush_shapes(scene_gl *g)
{
    if (!g->n_verts)
        return;
    pUseProgram(g->shape_prog);
    blend_for(false);
    pBindBuffer(GL_ARRAY_BUFFER, g->vbo);
    pBufferData(GL_ARRAY_BUFFER, (GLsizeiptr_)(g->n_verts * SHAPE_FLOATS * (int)sizeof(float)),
                g->verts, GL_STREAM_DRAW);
    GLsizei_ stride = SHAPE_FLOATS * (GLsizei_)sizeof(float);
    pEnableVertexAttribArray(g->shape_pos);
    pVertexAttribPointer(g->shape_pos, 2, GL_FLOAT_, 0, stride, (const GLvoid_ *)0);
    pEnableVertexAttribArray(g->shape_local);
    pVertexAttribPointer(g->shape_local, 2, GL_FLOAT_, 0, stride,
                         (const GLvoid_ *)(2 * sizeof(float)));
    pEnableVertexAttribArray(g->shape_shape);
    pVertexAttribPointer(g->shape_shape, 3, GL_FLOAT_, 0, stride,
                         (const GLvoid_ *)(4 * sizeof(float)));
    pEnableVertexAttribArray(g->shape_nt);
    pVertexAttribPointer(g->shape_nt, 4, GL_FLOAT_, 0, stride, (const GLvoid_ *)(7 * sizeof(float)));
    pEnableVertexAttribArray(g->shape_color);
    pVertexAttribPointer(g->shape_color, 4, GL_FLOAT_, 0, stride,
                         (const GLvoid_ *)(11 * sizeof(float)));
    pDrawArrays(GL_TRIANGLES, 0, g->n_verts);
    g->st_batches++;
    g->st_quads += (uint64_t)g->n_verts / 6;
    g->n_verts = 0;
}

/* everything waiting, in the order it was added */
static void flush_batch(scene_gl *g)
{
    flush_shapes(g);
    flush_tex(g);
}

/* a rounded box of half size (hw, hh) and corner radius, centred at
 * (cx, cy) in the node's units; `m` maps them to the target's pixels.
 * The quad is the box grown by a pixel and a half on every side, so
 * the centres of the pixels along a rotated or fractional edge lie
 * inside it and are anti-aliased. */
static void shape_quad(scene_gl *g, const fdk_matrix *m, double cx, double cy, double hw,
                       double hh, double radius, fdk_color color, double opacity)
{
    flush_tex(g); /* what waits was drawn before this quad */
    if (!reserve_verts(g, 6))
        return;
    double det = m->a * m->d - m->b * m->c;
    if (!(fabs(det) > 0) || !isfinite(det))
        return;
    /* the inverse transpose of the linear part, for normals */
    double ntx = m->d / det, nty = -m->b / det, ntx2 = -m->c / det, nty2 = m->a / det;
    double pad_x = 1.5 / sqrt(m->a * m->a + m->b * m->b);
    double pad_y = 1.5 / sqrt(m->c * m->c + m->d * m->d);
    float r = (float)(fdk_color_r(color) / 255.), gc = (float)(fdk_color_g(color) / 255.),
          b = (float)(fdk_color_b(color) / 255.), a = (float)(fdk_color_a(color) / 255. * opacity);
    static const double corners[6][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 },
                                          { -1, -1 }, { 1, 1 },  { -1, 1 } };
    for (int i = 0; i < 6; i++) {
        double lx = corners[i][0] * (hw + pad_x), ly = corners[i][1] * (hh + pad_y);
        double px = cx + lx, py = cy + ly;
        fdk__matrix_map(m, &px, &py);
        float *v = g->verts + (size_t)g->n_verts * SHAPE_FLOATS;
        v[0] = (float)(px - g->off_x);
        v[1] = (float)(py - g->off_y);
        v[2] = (float)lx;
        v[3] = (float)ly;
        v[4] = (float)hw;
        v[5] = (float)hh;
        v[6] = (float)radius;
        v[7] = (float)ntx;
        v[8] = (float)nty;
        v[9] = (float)ntx2;
        v[10] = (float)nty2;
        v[11] = r;
        v[12] = gc;
        v[13] = b;
        v[14] = a;
        g->n_verts++;
    }
}

static unsigned new_texture(void)
{
    unsigned tex = 0;
    pGenTextures(1, &tex);
    pBindTexture(GL_TEXTURE_2D, tex);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return tex;
}

/* an image as RGBA bytes, premultiplied when asked (the canvas stores
 * straight ARGB8888: B, G, R, A bytes); rasters and the chrome's picture
 * are premultiplied on upload */
static unsigned char *rgba_of(const fdk_image *img, int premultiply)
{
    size_t n = (size_t)img->w * (size_t)img->h;
    unsigned char *rgba = malloc(n * 4);
    if (!rgba)
        return NULL;
    for (size_t i = 0; i < n; i++) {
        uint32_t c = img->pixels[i];
        unsigned a = (c >> 24) & 255, r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
        if (premultiply) {
            rgba[4 * i] = (unsigned char)(r * a / 255);
            rgba[4 * i + 1] = (unsigned char)(g * a / 255);
            rgba[4 * i + 2] = (unsigned char)(b * a / 255);
        } else {
            rgba[4 * i] = (unsigned char)r;
            rgba[4 * i + 1] = (unsigned char)g;
            rgba[4 * i + 2] = (unsigned char)b;
        }
        rgba[4 * i + 3] = (unsigned char)a;
    }
    return rgba;
}

/* a whole texture */
static void flush_tex(scene_gl *g);

static void upload_texture(unsigned tex, const fdk_image *img, int premultiply)
{
    unsigned char *rgba = rgba_of(img, premultiply);
    if (!rgba)
        return;
    pBindTexture(GL_TEXTURE_2D, tex);
    pTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img->w, img->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    free(rgba);
}

static int atlas_side(int cls)
{
    return ATLAS_MIN << cls;
}

/* a slot's place in its page */
static void atlas_place(int cls, int slot, int *x, int *y)
{
    int side = atlas_side(cls), cols = ATLAS_PAGE / side;
    *x = (slot % cols) * side;
    *y = cls * (ATLAS_PAGE / ATLAS_CLASSES) + (slot / cols) * side;
}

static bool atlas_bit(const unsigned char *used, int slot)
{
    return (used[slot >> 3] >> (slot & 7)) & 1;
}

static void atlas_set_bit(unsigned char *used, int slot, bool on)
{
    if (on)
        used[slot >> 3] |= (unsigned char)(1u << (slot & 7));
    else
        used[slot >> 3] &= (unsigned char)~(1u << (slot & 7));
}

static void atlas_release(scene_gl *g, int page, int cls, int slot)
{
    atlas_set_bit(g->atlas_used[page][cls], slot, false);
}

/* the page's texture, made on first use and cleared; 0 when it could
 * not be made */
static unsigned atlas_page_tex(scene_gl *g, int page)
{
    if (g->atlas_tex[page])
        return g->atlas_tex[page];
    unsigned tex = new_texture();
    if (!tex)
        return 0;
    /* undefined until written: the slots are cleared as they are taken */
    pTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ATLAS_PAGE, ATLAS_PAGE, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    g->atlas_tex[page] = tex;
    g->st_textures++;
    return tex;
}

/* a slot for a raster of w x h (the ring included): the page, class and
 * slot, and the texture; false when no page has room, or when the raster
 * is too large for an atlas. The slot comes cleared. */
static bool atlas_alloc(scene_gl *g, int w, int h, int *page, int *cls, int *slot, unsigned *tex)
{
    int need = (w > h ? w : h) + 2;
    int c = 0;
    while (c < ATLAS_CLASSES && atlas_side(c) < need)
        c++;
    if (c >= ATLAS_CLASSES)
        return false;
    *cls = c;
    for (int p = 0; p < ATLAS_PAGES; p++) {
        *tex = atlas_page_tex(g, p);
        if (!*tex)
            return false;
        for (int i = 0; i < ATLAS_SLOTS(c); i++) {
            if (atlas_bit(g->atlas_used[p][c], i))
                continue;
            atlas_set_bit(g->atlas_used[p][c], i, true);
            *page = p;
            *slot = i;
            int x, y;
            atlas_place(c, i, &x, &y);
            static const unsigned char zeros[ATLAS_MAX * ATLAS_MAX * 4];
            pBindTexture(GL_TEXTURE_2D, *tex);
            pTexSubImage2D(GL_TEXTURE_2D, 0, x, y, atlas_side(c), atlas_side(c), GL_RGBA,
                           GL_UNSIGNED_BYTE, zeros);
            return true;
        }
    }
    return false;
}

/* a raster into its slot's interior (the ring stays transparent) */
static void atlas_upload(scene_gl *g, const scene_texture *t, const fdk_image *img)
{
    unsigned char *rgba = rgba_of(img, 1);
    if (!rgba)
        return;
    int x, y;
    atlas_place(t->cls, t->slot, &x, &y);
    flush_tex(g); /* the waiting quads show the slot as it was */
    pBindTexture(GL_TEXTURE_2D, t->tex);
    pTexSubImage2D(GL_TEXTURE_2D, 0, x + 1, y + 1, img->w, img->h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    free(rgba);
    g->st_atlas_uploads++;
}

/* a textured quad over (x0, y0)..(x1, y1) of a coordinate space, as
 * the target's pixels through `m`, showing the part (u0, v0)..(u1, v1)
 * of the texture (0..1 for all of it); the texture is premultiplied.
 * An uploaded texture has its first row at the top of the picture; one
 * rendered through a framebuffer (fbo_tex) has it at the bottom, so
 * its rows are taken in reverse. `replace` copies instead of
 * compositing. */
static void tex_quad(scene_gl *g, unsigned tex, int fbo_tex, const fdk_matrix *m, double x0,
                     double y0, double x1, double y1, double u0, double v0, double u1, double v1,
                     double opacity, bool replace)
{
    flush_batch(g);
    pUseProgram(g->tex_prog);
    pActiveTexture(GL_TEXTURE0);
    pBindTexture(GL_TEXTURE_2D, tex);
    pUniform1i(g->tex_sampler, 0);
    blend_for(replace);
    float v[6][8];
    static const double c[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
    float op = (float)opacity;
    for (int i = 0; i < 6; i++) {
        double px = x0 + (x1 - x0) * c[i][0], py = y0 + (y1 - y0) * c[i][1];
        fdk__matrix_map(m, &px, &py);
        v[i][0] = (float)(px - g->off_x);
        v[i][1] = (float)(py - g->off_y);
        v[i][2] = (float)(u0 + (u1 - u0) * c[i][0]);
        double tv = v0 + (v1 - v0) * c[i][1];
        v[i][3] = (float)(fbo_tex ? 1 - tv : tv);
        v[i][4] = v[i][5] = v[i][6] = v[i][7] = op;
    }
    pBindBuffer(GL_ARRAY_BUFFER, g->vbo);
    pBufferData(GL_ARRAY_BUFFER, (GLsizeiptr_)sizeof v, v, GL_STREAM_DRAW);
    GLsizei_ stride = 8 * (GLsizei_)sizeof(float);
    pEnableVertexAttribArray(g->tex_pos);
    pVertexAttribPointer(g->tex_pos, 2, GL_FLOAT_, 0, stride, (const GLvoid_ *)0);
    pEnableVertexAttribArray(g->tex_uv);
    pVertexAttribPointer(g->tex_uv, 2, GL_FLOAT_, 0, stride,
                         (const GLvoid_ *)(2 * sizeof(float)));
    pEnableVertexAttribArray(g->tex_color);
    pVertexAttribPointer(g->tex_color, 4, GL_FLOAT_, 0, stride,
                         (const GLvoid_ *)(4 * sizeof(float)));
    pDrawArrays(GL_TRIANGLES, 0, 6);
}

/* an atlas raster over (x0, y0)..(x1, y1) of the target, one texel per
 * pixel: the quad's pixels are the raster's texels, so every sample lands
 * on a texel's centre and the slot's ring (transparent) and its
 * neighbours are never mixed in */
static void atlas_quad(scene_gl *g, const scene_texture *t, int x0, int y0, int x1, int y1,
                       double opacity)
{
    flush_shapes(g); /* drawn before this quad */
    if (g->tex_n && g->tex_batch != t->tex)
        flush_tex(g);
    if (g->tex_n + 6 > g->tex_cap) {
        int cap = g->tex_cap ? g->tex_cap * 2 : 6 * 64;
        while (cap < g->tex_n + 6)
            cap *= 2;
        float *v = realloc(g->tex_verts, (size_t)cap * 8 * sizeof *v);
        if (!v)
            return;
        g->tex_verts = v;
        g->tex_cap = cap;
    }
    g->tex_batch = t->tex;
    int sx, sy;
    atlas_place(t->cls, t->slot, &sx, &sy);
    double u0 = (sx + 1) / (double)ATLAS_PAGE, v0 = (sy + 1) / (double)ATLAS_PAGE;
    double u1 = (sx + 1 + t->w) / (double)ATLAS_PAGE, v1 = (sy + 1 + t->h) / (double)ATLAS_PAGE;
    static const double c[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
    float op = (float)opacity;
    for (int i = 0; i < 6; i++) {
        float *v = g->tex_verts + (size_t)(g->tex_n + i) * 8;
        v[0] = (float)(x0 + (x1 - x0) * c[i][0] - g->off_x);
        v[1] = (float)(y0 + (y1 - y0) * c[i][1] - g->off_y);
        v[2] = (float)(u0 + (u1 - u0) * c[i][0]);
        v[3] = (float)(v0 + (v1 - v0) * c[i][1]);
        v[4] = v[5] = v[6] = v[7] = op;
    }
    g->tex_n += 6;
}

static bool textures_reserve(scene_gl *g)
{
    if (g->n_textures < g->cap_textures)
        return true;
    int cap = g->cap_textures ? g->cap_textures * 2 : 16;
    scene_texture *t = realloc(g->textures, (size_t)cap * sizeof *t);
    if (!t)
        return false;
    g->textures = t;
    g->cap_textures = cap;
    return true;
}

/* the texture of an image node, uploaded once per content change */
static unsigned image_texture(scene_gl *g, fdk_node *n)
{
    uint64_t version = fdk__node_content_version(n);
    for (int i = 0; i < g->n_textures; i++)
        if (g->textures[i].serial == n->serial && !g->textures[i].raster) {
            if (g->textures[i].version == version)
                return g->textures[i].tex;
            upload_texture(g->textures[i].tex, &n->image, 1);
            g->st_uploads++;
            g->textures[i].version = version;
            return g->textures[i].tex;
        }
    if (!textures_reserve(g))
        return 0;
    unsigned tex = new_texture();
    if (!tex)
        return 0;
    upload_texture(tex, &n->image, 1);
    g->st_uploads++;
    g->st_textures++;
    g->textures[g->n_textures] =
        (scene_texture){ .node = n, .serial = n->serial, .version = version, .tex = tex,
                         .w = n->image.w, .h = n->image.h };
    g->n_textures++;
    return tex;
}

/* the texture of a path node: rasterised with the canvas at device
 * pixels, in window-aligned axes, so the picture is the canvas's own
 * whatever the transform (a rotated texture would be resampled and
 * blurred). Rasterised once per content change, transform and place;
 * the texture is premultiplied on upload. `m` maps the node's units to
 * window pixels. NULL when there is nothing to draw, or when a resource
 * could not be made (then g->failed is set and the frame goes to the
 * CPU). */
static scene_texture *raster_texture(scene_gl *g, fdk_node *n, const fdk_matrix *m)
{
    uint64_t version = fdk__node_content_version(n);
    double x, y, w, h;
    fdk_path_bounds(n->path, &x, &y, &w, &h);
    /* the bounds in window pixels: the four corners of the box */
    double cx[4] = { x, x + w, x, x + w }, cy[4] = { y, y, y + h, y + h };
    double x0 = HUGE_VAL, y0 = HUGE_VAL, x1 = -HUGE_VAL, y1 = -HUGE_VAL;
    for (int i = 0; i < 4; i++) {
        fdk__matrix_map(m, &cx[i], &cy[i]);
        x0 = fmin(x0, cx[i]);
        y0 = fmin(y0, cy[i]);
        x1 = fmax(x1, cx[i]);
        y1 = fmax(y1, cy[i]);
    }
    /* room for the stroke and for anti-aliased edges, in device pixels */
    double scale = sqrt(fabs(m->a * m->d - m->b * m->c));
    double grow = fdk_color_a(n->stroke) && n->stroke_width > 0 ? n->stroke_width * scale / 2 + 1 : 1;
    int bx0 = (int)floor(x0 - grow), by0 = (int)floor(y0 - grow);
    int bx1 = (int)ceil(x1 + grow), by1 = (int)ceil(y1 + grow);
    /* the part of it the target shows */
    if (bx0 < g->off_x)
        bx0 = g->off_x;
    if (by0 < g->off_y)
        by0 = g->off_y;
    if (bx1 > g->off_x + g->target_w)
        bx1 = g->off_x + g->target_w;
    if (by1 > g->off_y + g->target_h)
        by1 = g->off_y + g->target_h;
    if (bx1 <= bx0 || by1 <= by0)
        return NULL;
    int tw = bx1 - bx0, th = by1 - by0;
    scene_texture *t = NULL;
    for (int i = 0; i < g->n_textures; i++)
        if (g->textures[i].serial == n->serial && g->textures[i].raster) {
            t = &g->textures[i];
            break;
        }
    if (t && t->version == version && t->x0 == bx0 && t->y0 == by0 && t->w == tw && t->h == th &&
        t->m.a == m->a && t->m.b == m->b && t->m.c == m->c && t->m.d == m->d && t->m.e == m->e &&
        t->m.f == m->f)
        return t;
    if (tw > 8192 || th > 8192) {
        g->failed = 1;
        return NULL;
    }
    fdk_canvas *cv = fdk_canvas_create(tw, th);
    if (!cv) {
        g->failed = 1;
        return NULL;
    }
    /* the node's units → the raster's pixels */
    fdk_canvas_set_matrix(cv, fdk_matrix_multiply(fdk_matrix_translation(-bx0, -by0), *m));
    if (fdk_color_a(n->fill))
        fdk_canvas_fill_path(cv, n->path, FDK_FILL_NONZERO, n->fill);
    if (fdk_color_a(n->stroke) && n->stroke_width > 0) {
        fdk_stroke_style style = FDK_STROKE_STYLE_INIT;
        style.width = n->stroke_width;
        fdk_canvas_stroke_path(cv, n->path, &style, n->stroke);
    }
    if (!t) {
        if (!textures_reserve(g)) {
            fdk_canvas_destroy(cv);
            g->failed = 1;
            return NULL;
        }
        t = &g->textures[g->n_textures++];
        *t = (scene_texture){ .node = n, .serial = n->serial, .raster = 1 };
    }
    fdk_image img = { tw, th, fdk_canvas_pixels(cv) };
    if (t->atlas) {
        /* its slot again while the raster fits, another one when it does
         * not, a texture of its own when no page has room */
        int side = atlas_side(t->cls);
        if (tw + 2 <= side && th + 2 <= side) {
            atlas_upload(g, t, &img);
            fdk_canvas_destroy(cv);
            t->version = version;
            t->m = *m;
            t->x0 = bx0;
            t->y0 = by0;
            t->w = tw;
            t->h = th;
            return t;
        }
        atlas_release(g, t->page, t->cls, t->slot);
        t->atlas = 0;
        t->tex = 0;
    }
    if (!t->tex && g->use_atlas && tw + 2 <= ATLAS_MAX && th + 2 <= ATLAS_MAX) {
        int page, cls, slot;
        unsigned tex;
        if (atlas_alloc(g, tw, th, &page, &cls, &slot, &tex)) {
            t->atlas = 1;
            t->page = (unsigned char)page;
            t->cls = (unsigned char)cls;
            t->slot = (unsigned short)slot;
            t->tex = tex;
            atlas_upload(g, t, &img);
            fdk_canvas_destroy(cv);
            t->version = version;
            t->m = *m;
            t->x0 = bx0;
            t->y0 = by0;
            t->w = tw;
            t->h = th;
            return t;
        }
    }
    if (!t->tex) {
        unsigned tex = new_texture();
        if (!tex) {
            fdk_canvas_destroy(cv);
            g->failed = 1;
            return NULL;
        }
        t->tex = tex;
        g->st_textures++;
    }
    upload_texture(t->tex, &img, 1);
    g->st_uploads++;
    fdk_canvas_destroy(cv);
    t->version = version;
    t->m = *m;
    t->x0 = bx0;
    t->y0 = by0;
    t->w = tw;
    t->h = th;
    return t;
}

/* the offscreen buffer of a layer node at a size (kept across frames) */
static scene_layer *layer_buffer(scene_gl *g, fdk_node *n, int w, int h)
{
    for (int i = 0; i < g->n_layers; i++)
        if (g->layers[i].serial == n->serial) {
            if (g->layers[i].w == w && g->layers[i].h == h)
                return &g->layers[i];
            pDeleteFramebuffers(1, &g->layers[i].fbo);
            pDeleteTextures(1, &g->layers[i].tex);
            g->layers[i] = g->layers[--g->n_layers];
            break;
        }
    if (g->n_layers == g->cap_layers) {
        int cap = g->cap_layers ? g->cap_layers * 2 : 8;
        scene_layer *l = realloc(g->layers, (size_t)cap * sizeof *l);
        if (!l)
            return NULL;
        g->layers = l;
        g->cap_layers = cap;
    }
    unsigned tex = new_texture();
    pTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    unsigned fbo = 0;
    pGenFramebuffers(1, &fbo);
    pBindFramebuffer(GL_FRAMEBUFFER, fbo);
    pFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    GLenum_ status = pCheckFramebufferStatus(GL_FRAMEBUFFER);
    pBindFramebuffer(GL_FRAMEBUFFER, g->target);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        pDeleteFramebuffers(1, &fbo);
        pDeleteTextures(1, &tex);
        return NULL;
    }
    g->layers[g->n_layers] = (scene_layer){ n, n->serial, fbo, tex, w, h };
    return &g->layers[g->n_layers++];
}

static void draw_node(fdk_scene *sc, scene_gl *g, fdk_node *n, const fdk_matrix *dev,
                      double opacity);

static void draw_children(fdk_scene *sc, scene_gl *g, fdk_node *n, const fdk_matrix *dev,
                          double opacity)
{
    for (fdk_node *c = n->first; c; c = c->next)
        draw_node(sc, g, c, dev, opacity);
}

/* a buffer for a blend pass (kept across frames, replaced when a
 * larger one is needed) */
static bool make_scratch(scene_gl *g, int w, int h)
{
    if (g->scratch_fbo && w <= g->scratch_w && h <= g->scratch_h)
        return true;
    if (w > 8192 || h > 8192)
        return false;
    unsigned tex = new_texture();
    pTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    unsigned fbo = 0;
    pGenFramebuffers(1, &fbo);
    pBindFramebuffer(GL_FRAMEBUFFER, fbo);
    pFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    GLenum_ status = pCheckFramebufferStatus(GL_FRAMEBUFFER);
    pBindFramebuffer(GL_FRAMEBUFFER, g->target);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        pDeleteFramebuffers(1, &fbo);
        pDeleteTextures(1, &tex);
        return false;
    }
    if (g->scratch_fbo)
        pDeleteFramebuffers(1, &g->scratch_fbo);
    if (g->scratch_tex)
        pDeleteTextures(1, &g->scratch_tex);
    g->scratch_fbo = fbo;
    g->scratch_tex = tex;
    g->scratch_w = w;
    g->scratch_h = h;
    return true;
}

/* composite the buffer of an isolated node (its texture, box-sized, at
 * `box` in window pixels) over the current target with the blend mode
 * `mode`, by the W3C formulas: the shader reads the target's own
 * texture, so the pass writes a scratch buffer first, which is then
 * copied over the box under the clip in force. False when the buffers
 * could not be made (the frame goes to the CPU). */
static bool blend_pass(scene_gl *g, unsigned src_tex, const fdk_rect *box, int mode)
{
    if (!make_scratch(g, box->w, box->h))
        return false;
    unsigned saved_target = g->target, saved_tex = g->target_tex;
    int saved_w = g->target_w, saved_h = g->target_h, saved_off_x = g->off_x, saved_off_y = g->off_y;
    int saved[4];
    memcpy(saved, g->scissor, sizeof saved);
    flush_batch(g);
    set_target(g, g->scratch_fbo, g->scratch_tex, box->w, box->h, box->x, box->y);
    /* the clip, in the buffer's pixels */
    set_scissor(g, saved[0] + saved_off_x - box->x, saved[1] + saved_off_y - box->y, saved[2],
                saved[3]);
    pUseProgram(g->blend_prog);
    pActiveTexture(GL_TEXTURE0);
    pBindTexture(GL_TEXTURE_2D, saved_tex);
    pUniform1i(g->blend_dst, 0);
    pActiveTexture(GL_TEXTURE1);
    pBindTexture(GL_TEXTURE_2D, src_tex);
    pUniform1i(g->blend_src, 1);
    pUniform1i(g->blend_mode, mode);
    pDisable(GL_BLEND);
    float v[6][6];
    static const double c[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
    for (int i = 0; i < 6; i++) {
        /* both textures were rendered through framebuffers: row 0 is
         * the bottom of their picture */
        float x = (float)(c[i][0] * box->w), y = (float)(c[i][1] * box->h);
        v[i][0] = x;
        v[i][1] = y;
        v[i][2] = (float)c[i][0];
        v[i][3] = (float)(1 - c[i][1]);
        v[i][4] = (float)((box->x - saved_off_x + x) / saved_w);
        v[i][5] = (float)(1 - (box->y - saved_off_y + y) / saved_h);
    }
    pBindBuffer(GL_ARRAY_BUFFER, g->vbo);
    pBufferData(GL_ARRAY_BUFFER, (GLsizeiptr_)sizeof v, v, GL_STREAM_DRAW);
    GLsizei_ stride = 6 * (GLsizei_)sizeof(float);
    pEnableVertexAttribArray(0);
    pVertexAttribPointer(0, 2, GL_FLOAT_, 0, stride, (const GLvoid_ *)0);
    pEnableVertexAttribArray(1);
    pVertexAttribPointer(1, 2, GL_FLOAT_, 0, stride, (const GLvoid_ *)(2 * sizeof(float)));
    pEnableVertexAttribArray(2);
    pVertexAttribPointer(2, 2, GL_FLOAT_, 0, stride, (const GLvoid_ *)(4 * sizeof(float)));
    pDrawArrays(GL_TRIANGLES, 0, 6);
    pEnable(GL_BLEND);
    pActiveTexture(GL_TEXTURE0);
    /* the result over the box, replacing it */
    set_target(g, saved_target, saved_tex, saved_w, saved_h, saved_off_x, saved_off_y);
    set_scissor(g, saved[0], saved[1], saved[2], saved[3]);
    fdk_matrix id = fdk_matrix_identity();
    tex_quad(g, g->scratch_tex, 1, &id, box->x, box->y, box->x + box->w, box->y + box->h, 0, 0, 1,
             1, 1, true);
    return true;
}

/* the node's own drawing (not its children), in the node's units */
/* the node's own drawing (not its children), in the node's units; it
 * composites source-over: a blend mode of the node's own applies when
 * its buffer is composited */
static void draw_content(scene_gl *g, fdk_node *n, const fdk_matrix *m, double opacity)
{
    switch (n->kind) {
    case FDK_NODE_RECT:
        if (n->w > 0 && n->h > 0 && fdk_color_a(n->fill))
            shape_quad(g, m, n->x + n->w / 2, n->y + n->h / 2, n->w / 2, n->h / 2, n->radius,
                       n->fill, opacity);
        break;
    case FDK_NODE_CIRCLE:
        if (n->radius > 0 && fdk_color_a(n->fill))
            shape_quad(g, m, n->x, n->y, n->radius, n->radius, n->radius, n->fill, opacity);
        break;
    case FDK_NODE_PATH: {
        if (!n->path || !fdk_path_command_count(n->path))
            break;
        scene_texture *t = raster_texture(g, n, m);
        if (!t)
            break;
        /* the raster is in window pixels: drawn one texel per pixel */
        if (t->atlas) {
            atlas_quad(g, t, t->x0, t->y0, t->x0 + t->w, t->y0 + t->h, opacity);
        } else {
            fdk_matrix id = fdk_matrix_identity();
            tex_quad(g, t->tex, 0, &id, t->x0, t->y0, t->x0 + t->w, t->y0 + t->h, 0, 0, 1, 1,
                     opacity, false);
        }
        break;
    }
    case FDK_NODE_IMAGE:
        if (n->image.pixels && n->w > 0 && n->h > 0) {
            unsigned tex = image_texture(g, n);
            if (tex)
                tex_quad(g, tex, 0, m, n->x, n->y, n->x + n->w, n->y + n->h, 0, 0, 1, 1, opacity,
                         false);
            else
                g->failed = 1;
        }
        break;
    case FDK_NODE_GROUP:
        break;
    }
}

/* draw a node into the current target; `dev` maps the node's units to
 * window pixels */
static void draw_node(fdk_scene *sc, scene_gl *g, fdk_node *n, const fdk_matrix *dev,
                      double opacity)
{
    if (!n->visible)
        return;
    /* a partial frame draws this pass for one place: a subtree that is
     * not there is skipped altogether */
    fdk_rect box;
    if (!device_box(g, n, &box) || box.x >= g->area.x + g->area.w ||
        box.y >= g->area.y + g->area.h || box.x + box.w <= g->area.x ||
        box.y + box.h <= g->area.y)
        return;
    fdk_matrix m = n->transform;
    double op = opacity * n->opacity;
    int saved[4];
    memcpy(saved, g->scissor, sizeof saved);
    /* the clip, in window pixels, met with the clip in force */
    int clip[4] = { g->off_x + g->scissor[0], g->off_y + g->scissor[1], g->scissor[2],
                    g->scissor[3] };
    /* dev is the parent's mapping: the node's units through m then dev */
    fdk_matrix full = fdk_matrix_multiply(*dev, m);
    if (n->clip) {
        /* the clip is in the node's units: through the whole chain */
        double p0[2] = { n->clip_x, n->clip_y },
               p1[2] = { n->clip_x + n->clip_w, n->clip_y + n->clip_h };
        fdk__matrix_map(&full, &p0[0], &p0[1]);
        fdk__matrix_map(&full, &p1[0], &p1[1]);
        int x0 = (int)floor(fmin(p0[0], p1[0])), y0 = (int)floor(fmin(p0[1], p1[1]));
        int x1 = (int)ceil(fmax(p0[0], p1[0])), y1 = (int)ceil(fmax(p0[1], p1[1]));
        clip[0] = fmax(clip[0], x0);
        clip[1] = fmax(clip[1], y0);
        clip[2] = fmin(clip[0] + clip[2], x1) - clip[0];
        clip[3] = fmin(clip[1] + clip[3], y1) - clip[1];
    }
    /* a layer, or a node with a blend mode of its own, composites its
     * subtree as a unit: drawn into a buffer the size of its box (the
     * node's own state applies when the buffer is composited), then
     * one quad with the node's opacity and blend */
    int own_blend = n->blend >= 0 ? n->blend : FDK_BLEND_SOURCE_OVER;
    if (n->layer || own_blend != FDK_BLEND_SOURCE_OVER) {
        fdk_rect box;
        if (device_box(g, n, &box) && box.x < clip[0] + clip[2] && box.y < clip[1] + clip[3] &&
            box.x + box.w > clip[0] && box.y + box.h > clip[1]) {
            /* the part of the box inside the clip is drawn; the
             * buffer covers the whole box */
            flush_batch(g);
            scene_layer *layer = layer_buffer(g, n, box.w, box.h);
            bool ok = layer != NULL;
            if (ok) {
                unsigned saved_target = g->target, saved_tex = g->target_tex;
                int saved_w = g->target_w, saved_h = g->target_h, saved_off_x = g->off_x,
                    saved_off_y = g->off_y;
                set_target(g, layer->fbo, layer->tex, box.w, box.h, box.x, box.y);
                /* the clip, in the buffer's pixels */
                set_scissor(g, clip[0] - box.x, clip[1] - box.y, clip[2], clip[3]);
                pClearColor(0, 0, 0, 0);
                pClear(GL_COLOR_BUFFER_BIT);
                draw_content(g, n, &full, 1);
                draw_children(sc, g, n, &full, 1);
                flush_batch(g);
                set_target(g, saved_target, saved_tex, saved_w, saved_h, saved_off_x, saved_off_y);
                set_scissor(g, saved[0], saved[1], saved[2], saved[3]);
                /* the buffer as one quad, in window pixels */
                fdk_matrix id = fdk_matrix_identity();
                if (own_blend == FDK_BLEND_SOURCE_OVER)
                    tex_quad(g, layer->tex, 1, &id, box.x, box.y, box.x + box.w, box.y + box.h, 0, 0,
                             1, 1, op, false);
                else if (!blend_pass(g, layer->tex, &box, own_blend))
                    ok = false;
            }
            if (!ok)
                g->failed = 1; /* the buffer cannot be composited here: the CPU draws the frame */
        }
        return;
    }
    if (clip[2] <= 0 || clip[3] <= 0)
        return;
    bool clipped = clip[0] != g->off_x + saved[0] || clip[1] != g->off_y + saved[1] ||
                   clip[2] != saved[2] || clip[3] != saved[3];
    if (clipped) {
        flush_batch(g);
        set_scissor(g, clip[0] - g->off_x, clip[1] - g->off_y, clip[2], clip[3]);
    }
    draw_content(g, n, &full, op);
    draw_children(sc, g, n, &full, op);
    if (clipped) {
        flush_batch(g);
        set_scissor(g, saved[0], saved[1], saved[2], saved[3]);
    }
}

/* the window's content area: where the scene's pixels are */
static void content_rect(scene_gl *g, fdk_rect *out)
{
    fdk__deco_content_rect(g->win, &out->x, &out->y, &out->w, &out->h);
}

/* the box of a node's subtree in window pixels, within the content
 * area; false when nothing of it shows */
static bool device_box(scene_gl *g, fdk_node *n, fdk_rect *out)
{
    fdk_rect content;
    content_rect(g, &content);
    if (content.w <= 0 || content.h <= 0)
        return false;
    if (!fdk__node_device_box(g->win->scene, n, content.w, content.h, out))
        return false;
    out->x += content.x;
    out->y += content.y;
    return true;
}

/* the whole scene into the current target, within the area (window
 * pixels) */
static void draw_scene(fdk_scene *sc, scene_gl *g, const fdk_rect *area)
{
    g->n_verts = 0;
    fdk_rect content;
    content_rect(g, &content);
    /* the root's transform maps the root's units to the content area's
     * pixels, which lie at the content rectangle of the window */
    fdk_matrix root = fdk_matrix_multiply(fdk_matrix_translation(content.x, content.y),
                                          sc->root->transform);
    fdk_rect a = *area;
    int x0 = fmax(a.x, content.x), y0 = fmax(a.y, content.y);
    int x1 = fmin(a.x + a.w, content.x + content.w), y1 = fmin(a.y + a.h, content.y + content.h);
    if (x1 <= x0 || y1 <= y0)
        return;
    set_scissor(g, x0 - g->off_x, y0 - g->off_y, x1 - x0, y1 - y0);
    g->area = (fdk_rect){ x0, y0, x1 - x0, y1 - y0 };
    pClearColor(fdk_color_r(sc->background) / 255.f, fdk_color_g(sc->background) / 255.f,
                fdk_color_b(sc->background) / 255.f, 1.f);
    pClear(GL_COLOR_BUFFER_BIT);
    for (fdk_node *c = sc->root->first; c; c = c->next)
        draw_node(sc, g, c, &root, 1);
    flush_batch(g);
}

/* the window's chrome over the frame: the canvas holds it (the window
 * repaints it there when its look changes), so the damaged parts of the
 * strips around the content area are uploaded and drawn */
static void draw_chrome(scene_gl *g, const fdk_rect *rects, int n)
{
    fdk_window *win = g->win;
    if (!win->csd || !g->chrome_tex)
        return;
    fdk_canvas *cv = &win->canvas;
    fdk_rect content;
    content_rect(g, &content);
    if (!cv->pixels || cv->w <= 0 || cv->h <= 0)
        return;
    int W = cv->w, H = cv->h;
    /* the chrome lies outside the content area, which the scene's clip
     * bounds: nothing of the clip in force applies to it */
    pDisable(GL_SCISSOR_TEST);
    /* the title bar, then the strips left, right and below */
    fdk_rect strips[4] = {
        { 0, 0, W, content.y },
        { 0, content.y, content.x, H - content.y },
        { content.x + content.w, content.y, W - content.x - content.w, H - content.y },
        { content.x, content.y + content.h, content.w, H - content.y - content.h }
    };
    fdk_rect whole = { 0, 0, W, H };
    for (int s = 0; s < 4; s++) {
        fdk_rect strip = strips[s];
        if (strip.w <= 0 || strip.h <= 0)
            continue;
        for (int i = 0; i < n; i++) {
            fdk_rect r = g->chrome_stale ? whole : rects[i];
            int x0 = fmax(r.x, strip.x), y0 = fmax(r.y, strip.y);
            int x1 = fmin(r.x + r.w, strip.x + strip.w), y1 = fmin(r.y + r.h, strip.y + strip.h);
            if (x1 <= x0 || y1 <= y0)
                continue;
            /* the canvas pixels, premultiplied RGBA */
            size_t count = (size_t)(x1 - x0) * (size_t)(y1 - y0);
            unsigned char *rgba = malloc(count * 4);
            if (!rgba) {
                g->failed = 1;
                return;
            }
            for (int y = y0; y < y1; y++) {
                const fdk_color *row = cv->pixels + (size_t)y * (cv->stride / 4);
                unsigned char *out = rgba + (size_t)(y - y0) * (x1 - x0) * 4;
                for (int x = x0; x < x1; x++) {
                    uint32_t c = row[x];
                    unsigned a = (c >> 24) & 255;
                    out[0] = (unsigned char)(((c >> 16) & 255) * a / 255);
                    out[1] = (unsigned char)(((c >> 8) & 255) * a / 255);
                    out[2] = (unsigned char)((c & 255) * a / 255);
                    out[3] = (unsigned char)a;
                    out += 4;
                }
            }
            pBindTexture(GL_TEXTURE_2D, g->chrome_tex);
            pTexSubImage2D(GL_TEXTURE_2D, 0, x0, y0, x1 - x0, y1 - y0, GL_RGBA, GL_UNSIGNED_BYTE,
                           rgba);
            free(rgba);
            fdk_matrix id = fdk_matrix_identity();
            tex_quad(g, g->chrome_tex, 0, &id, x0, y0, x1, y1, (double)x0 / W, (double)y0 / H,
                     (double)x1 / W, (double)y1 / H, 1, false);
        }
    }
    g->chrome_stale = 0;
}

bool fdk__scene_gl_present(fdk_window *win, const fdk_rect *rects, int n)
{
    fdk_scene *sc = win->scene;
    if (!sc)
        return false;
    if (!fdk_window_gl_make_current(win))
        return false;
    scene_gl *g = ensure(win);
    if (!g)
        return false;
    fdk_canvas *cv = &win->canvas;
    fdk_matrix root = sc->root->transform;
    if (!gpu_able(sc->root->first, &root, g->fbos != 0 && g->blend_ok))
        return false;
    /* more nested buffers than the canvas holds: the CPU refuses the
     * frame with an error, and so does this path */
    if (fdk__scene_layers_too_deep(sc))
        return false;
    if (!make_frame(g, cv->w, cv->h))
        return false;
    g->failed = 0;
    /* the frame is the target; the window's picture is read from it */
    set_target(g, g->frame_fbo, g->frame_tex, cv->w, cv->h, 0, 0);
    fdk_rect whole = { 0, 0, cv->w, cv->h };
    /* after a frame drawn by the CPU (or before the first) the buffer
     * holds an older picture: the whole scene is drawn again */
    bool full = sc->all_changed || n <= 0 || win->scene_path != FDK_SCENE_GPU;
    if (full) {
        draw_scene(sc, g, &whole);
        fdk__scene_frame_done(sc);
    } else {
        for (int i = 0; i < n; i++)
            draw_scene(sc, g, &rects[i]);
        fdk__scene_frame_done(sc);
    }
    if (g->failed) {
        /* the changes were drawn into a buffer the CPU does not use:
         * everything is drawn again, by the CPU */
        fdk_scene_invalidate_all(sc);
        return false;
    }
    /* the window's chrome over the frame (the canvas holds it) */
    if (full) {
        fdk_rect whole_canvas = { 0, 0, cv->w, cv->h };
        draw_chrome(g, &whole_canvas, 1);
    } else {
        draw_chrome(g, rects, n);
    }
    if (g->failed)
        return false;
    /* the frame to the window */
    set_target(g, 0, 0, cv->w, cv->h, 0, 0);
    pDisable(GL_SCISSOR_TEST);
    pClearColor(0, 0, 0, 1);
    pClear(GL_COLOR_BUFFER_BIT);
    fdk_matrix id = fdk_matrix_identity();
    tex_quad(g, g->frame_tex, 1, &id, 0, 0, cv->w, cv->h, 0, 0, 1, 1, 1, false);
    pFlush();
    g->st_frames++;
    win->scene_path = FDK_SCENE_GPU;
    fdk__scene_frame_path(sc, FDK_SCENE_GPU);
    return fdk_window_gl_swap(win);
}

/* the frame the GPU holds, as an image (GL rows come bottom first) */
bool fdk__scene_gl_readback(fdk_window *win, fdk_image *out)
{
    scene_gl *g = win->scene_gl;
    if (!g || !g->loaded || !g->frame_fbo || !fdk_window_gl_make_current(win))
        return false;
    int w = g->frame_w, h = g->frame_h;
    unsigned char *rgba = malloc((size_t)w * h * 4);
    uint32_t *pixels = malloc((size_t)w * h * sizeof *pixels);
    if (!rgba || !pixels) {
        free(rgba);
        free(pixels);
        fdk__set_error("scene: out of memory");
        return false;
    }
    pBindFramebuffer(GL_FRAMEBUFFER, g->frame_fbo);
    pPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    pReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    pBindFramebuffer(GL_FRAMEBUFFER, g->target);
    /* premultiplied in the frame: undo it for the straight image */
    for (int y = 0; y < h; y++) {
        const unsigned char *row = rgba + (size_t)(h - 1 - y) * w * 4;
        uint32_t *line = pixels + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            unsigned r = row[4 * x], g = row[4 * x + 1], b = row[4 * x + 2], a = row[4 * x + 3];
            if (a && a != 255) {
                r = r * 255 / a;
                g = g * 255 / a;
                b = b * 255 / a;
            }
            line[x] = ((uint32_t)a << 24) | (r > 255 ? 255u : r) << 16 |
                      ((g > 255 ? 255u : g) << 8) | (b > 255 ? 255u : b);
        }
    }
    free(rgba);
    out->w = w;
    out->h = h;
    out->pixels = pixels;
    return true;
}

bool fdk_scene_get_stats(const fdk_window *win, fdk_scene_stats *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof *out);
    if (!win)
        return false;
    if (win->scene)
        out->frames_cpu = win->scene->frames_cpu;
    scene_gl *g = win->scene_gl;
    if (!g || !g->loaded)
        return true;
    out->frames_gl = g->st_frames;
    out->batches = g->st_batches;
    out->quads = g->st_quads;
    out->textures_created = g->st_textures;
    out->texture_uploads = g->st_uploads;
    out->offscreen_passes = g->st_offscreen;
    out->atlas_uploads = g->st_atlas_uploads;
    out->texture_batches = g->st_tex_batches;
    for (int i = 0; i < g->n_textures; i++)
        if (!g->textures[i].atlas)
            out->texture_bytes += (uint64_t)g->textures[i].w * (uint64_t)g->textures[i].h * 4;
    for (int p = 0; p < ATLAS_PAGES; p++)
        if (g->atlas_tex[p])
            out->texture_bytes += (uint64_t)ATLAS_PAGE * ATLAS_PAGE * 4;
    for (int i = 0; i < g->n_layers; i++)
        out->texture_bytes += ((uint64_t)g->layers[i].w * (uint64_t)g->layers[i].h * 4) * 2;
    /* read: the counters start again, the held bytes stay what they are */
    g->st_frames = g->st_batches = g->st_quads = g->st_textures = g->st_uploads = g->st_offscreen = 0;
    g->st_atlas_uploads = g->st_tex_batches = 0;
    win->scene->frames_cpu = 0;
    return true;
}

/* The window's context was lost and made anew: the names held here
 * belong to the old one. They are dropped without GL calls; the next
 * frame makes everything again. */
void fdk__scene_gl_reset(fdk_window *win)
{
    scene_gl *g = win->scene_gl;
    if (!g)
        return;
    free(g->textures);
    free(g->layers);
    free(g->verts);
    free(g);
    win->scene_gl = NULL;
}
