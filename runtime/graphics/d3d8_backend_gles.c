/*
 * d3d8_backend_gles.c - Direct3D 8's fixed-function pipeline on OpenGL ES 3.0, as The House of the Dead III uses it
 * (measured on the device: HOTD3_D3D_PROFILE). No shaders of the game's own: one program emulates
 *   - the 7 vertex formats (pre-transformed XYZRHW, and XYZ with world / view / projection), D3DCOLOR diffuse and
 *     specular, normals, one texture coordinate;
 *   - vertex lighting: directional and point lights, the material and its colour-vertex sources, global ambient;
 *   - two texture stages (modulate, select, add, blend by texture / diffuse / factor / current alpha ...);
 *   - alpha test, linear table fog, specular add;
 * and sets blending, depth, stencil (the game's shadows) and culling as the render states say.
 *
 * The game draws to a 640 x 480 colour + depth / stencil target (its back buffer), which Present scales into the
 * phone's window with the aspect the player chose (hotd3_platform_*: the APK's SDL3 side).
 * Textures are decoded to RGBA8 on upload (tex_decode.c: DXT and the 16-bit formats).
 */
#include <GLES3/gl3.h>
#include <EGL/egl.h>
#include <math.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "d3d8_backend.h"
#include "tex_decode.h"

/* the platform (APK): the window's size in pixels, and showing the finished frame (swap + events) */
void hotd3_platform_window_size(int* w, int* h);
void hotd3_platform_swap(void);
void hotd3_platform_viewport(int ww, int wh, int source_w, int source_h, int area[4]);

static GLuint g_prog, g_fbo, g_color, g_depth, g_vao;
/* The draws' vertices and indices go into a ring of RING buffers, one per frame in flight, written at increasing
 * offsets and never while the GPU may still read them (a fence per buffer). glBufferSubData into a buffer the GPU is
 * using made the Adreno driver allocate and free a copy on every draw (~600 a frame in play: most of a Redmi Note 8's
 * CPU, in libgsl). With GL_EXT_buffer_storage the buffers stay mapped (persistent, coherent): one memcpy a draw.
 * Without it, an unsynchronized map of the range. */
#define RING 3
typedef struct {
    GLenum target;
    GLuint buffer[RING];
    uint8_t* mapped[RING];
    GLsync fence[RING];
    size_t capacity[RING], used;
    int slot;
} StreamBuffer;
typedef void (*buffer_storage_fn)(GLenum target, GLsizeiptr size, const void* data, GLbitfield flags);
static buffer_storage_fn g_buffer_storage;
#define MAP_PERSISTENT 0x0040
#define MAP_COHERENT 0x0080
static void stream_init(StreamBuffer* st, GLenum target, size_t size);
static void stream_next_frame(StreamBuffer* st);
static StreamBuffer g_vertex_stream, g_index_stream;
static int g_w = 640, g_h = 480;
/* Quality, all on the GPU: the game's 640 x 480 is drawn at g_fw x g_fh (a height such as 720 or 1080, the width
 * following the picture's shape on screen, so a stretched picture is drawn at its final size) with g_samples MSAA
 * samples, resolved and scaled into the window at Present; mipmapped textures get anisotropic filtering. */
static int g_fw = 640, g_fh = 480, g_samples = 1;
static float g_sx = 1, g_sy = 1;   /* guest pixel -> back buffer pixel */
static float g_shape = 4.0f / 3.0f;   /* the picture's width / height on screen */
static int g_client_arrays;
/* per frame, for the hitch log: textures decoded and uploaded, and the time that took */
static unsigned g_frame_uploads, g_frame_textures_new;
static uint64_t g_frame_upload_ns;
extern volatile uint64_t hle_read_bytes;
uint64_t hle_thread_mach_wait_ns(void);
void hle_set_priority_thread(void);
static void cap_catch_up(void);   /* the game's catching up after a stall, bounded (below, with guest memory) */
static uint64_t now_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }   /* vertices from client memory (no GL_EXT_buffer_storage), see stream_data */
static int g_stencil_ever;   /* the game has used the stencil test (else the stencil's contents never matter) */
static float g_aniso;
static GLuint g_resolve_fbo, g_resolve_color;
extern int hotd3_render_height, hotd3_msaa, hotd3_persistent;   /* the platform's (launcher) choices: 0 = automatic */
static void quality_set(int level);
void hotd3_platform_window_size(int* w, int* h);
static uint8_t* g_scratch;
static size_t g_scratch_size;

static void* scratch(size_t n)
{
    if (n > g_scratch_size) {
        free(g_scratch);
        g_scratch_size = n + n / 2;
        g_scratch = (uint8_t*)malloc(g_scratch_size);
    }
    return g_scratch;
}

/* a frame's draws to the log, on request: the file named by HOTD3_DUMP appears (adb shell touch), the next frame is
 * written out and the file removed */
static int g_dump;
static unsigned g_draws, g_draws_last;
#include <unistd.h>

/* --- the program ---------------------------------------------------------------------------------------------- */
static const char* VS =
    "#version 300 es\n"
    "layout(location=0) in vec4 a_pos;\n"        /* xyz, rhw (pre-transformed) or 1 */
    "layout(location=1) in vec3 a_normal;\n"
    "layout(location=2) in vec4 a_diffuse;\n"    /* D3DCOLOR bytes B, G, R, A, normalized */
    "layout(location=3) in vec4 a_specular;\n"
    "layout(location=4) in vec2 a_tex;\n"
    "uniform bool u_rhw, u_has_normal, u_has_diffuse, u_has_specular, u_lighting, u_colorvertex;\n"
    "uniform int u_diffuse_src, u_ambient_src, u_emissive_src;\n"
    "uniform vec4 u_viewport;\n"                 /* x, y, width, height (D3D, top-left origin) */
    "uniform mat4 u_world, u_view, u_proj;\n"    /* D3D's row-major matrices as they are: GLSL reads the transpose */
    "uniform vec4 u_mat_diffuse, u_mat_ambient, u_mat_emissive, u_global_ambient;\n"
    "uniform int u_nlights;\n"
    "uniform int u_ltype[8];\n"                  /* 1 point, 2 spot (as point), 3 directional */
    "uniform vec4 u_ldiffuse[8], u_lambient[8];\n"
    "uniform vec3 u_lpos[8], u_ldir[8], u_latten[8];\n"   /* view space */
    "uniform float u_lrange[8];\n"
    "out vec4 v_diffuse, v_specular;\n"
    "out vec2 v_tex;\n"
    "out float v_fogz;\n"
    "void main() {\n"
    "  vec4 dif = u_has_diffuse ? a_diffuse.zyxw : vec4(1.0);\n"
    "  v_specular = u_has_specular ? a_specular.zyxw : vec4(0.0);\n"
    "  v_tex = a_tex;\n"
    "  if (u_rhw) {\n"
    "    float w = a_pos.w > 0.0 ? 1.0 / a_pos.w : 1.0;\n"
    "    vec2 ndc = vec2((a_pos.x - u_viewport.x) / u_viewport.z * 2.0 - 1.0, 1.0 - (a_pos.y - u_viewport.y) / u_viewport.w * 2.0);\n"
    "    gl_Position = vec4(ndc * w, (a_pos.z * 2.0 - 1.0) * w, w);\n"
    "    v_diffuse = dif;\n"
    "    v_fogz = w;\n"
    "    return;\n"
    "  }\n"
    "  vec4 wp = u_world * vec4(a_pos.xyz, 1.0);\n"
    "  vec4 vp = u_view * wp;\n"
    "  vec4 cp = u_proj * vp;\n"
    "  gl_Position = vec4(cp.x, cp.y, cp.z * 2.0 - cp.w, cp.w);\n"   /* D3D's 0..w depth to GL's -w..w */
    "  v_fogz = vp.z;\n"
    "  if (!u_lighting) { v_diffuse = dif; return; }\n"
    "  vec4 md = (u_colorvertex && u_has_diffuse && u_diffuse_src == 1) ? dif : u_mat_diffuse;\n"
    "  vec4 ma = (u_colorvertex && u_has_diffuse && u_ambient_src == 1) ? dif : u_mat_ambient;\n"
    "  vec4 me = (u_colorvertex && u_has_diffuse && u_emissive_src == 1) ? dif : u_mat_emissive;\n"
    "  vec3 n = u_has_normal ? normalize(mat3(u_view) * (mat3(u_world) * a_normal)) : vec3(0.0, 0.0, -1.0);\n"
    "  vec3 amb = u_global_ambient.rgb, sum = vec3(0.0);\n"
    "  for (int i = 0; i < 8; i++) {\n"
    "    if (i >= u_nlights) break;\n"
    "    vec3 l; float att = 1.0;\n"
    "    if (u_ltype[i] == 3) l = -u_ldir[i];\n"
    "    else {\n"
    "      vec3 d = u_lpos[i] - vp.xyz; float dist = length(d);\n"
    "      if (dist > u_lrange[i]) continue;\n"
    "      l = d / max(dist, 1e-6);\n"
    "      att = 1.0 / max(u_latten[i].x + u_latten[i].y * dist + u_latten[i].z * dist * dist, 1e-6);\n"
    "    }\n"
    "    amb += u_lambient[i].rgb * att;\n"
    "    sum += u_ldiffuse[i].rgb * max(dot(n, normalize(l)), 0.0) * att;\n"
    "  }\n"
    "  v_diffuse = vec4(clamp(me.rgb + ma.rgb * amb + md.rgb * sum, 0.0, 1.0), md.a);\n"
    "}\n";

static const char* FS =
    "#version 300 es\n"
    /* colours in mediump (16 bits on Adreno, Mali and PowerVR: twice as fast); texture coordinates and fog distances
     * in highp, where 16 bits would wobble on tiled textures and far walls */
    "precision mediump float;\n"
    "in vec4 v_diffuse, v_specular;\n"
    "in highp vec2 v_tex;\n"
    "in highp float v_fogz;\n"
    "uniform sampler2D u_tex0, u_tex1;\n"
    "uniform bool u_has_tex0, u_has_tex1, u_specular_add, u_fog;\n"
    "uniform int u_cop[2], u_ca1[2], u_ca2[2], u_aop[2], u_aa1[2], u_aa2[2];\n"
    "uniform vec4 u_tfactor, u_fog_color;\n"
    "uniform highp float u_fog_start, u_fog_end;\n"
    "uniform int u_alpha_func;\n"                 /* D3DCMPFUNC, 8 = always */
    "uniform float u_alpha_ref;\n"
    "out vec4 o_color;\n"
    "vec4 arg(int a, vec4 cur, vec4 tex) {\n"
    "  vec4 v; int s = a & 15;\n"
    "  if (s == 0) v = v_diffuse; else if (s == 1) v = cur; else if (s == 2) v = tex; else if (s == 3) v = u_tfactor;\n"
    "  else if (s == 4) v = v_specular; else v = cur;\n"
    "  if ((a & 16) != 0) v = vec4(1.0) - v;\n"
    "  if ((a & 32) != 0) v = vec4(v.a);\n"
    "  return v;\n"
    "}\n"
    "vec4 op(int o, vec4 a1, vec4 a2, vec4 cur, vec4 tex) {\n"
    "  if (o == 2) return a1; if (o == 3) return a2;\n"
    "  if (o == 4) return a1 * a2; if (o == 5) return a1 * a2 * 2.0; if (o == 6) return a1 * a2 * 4.0;\n"
    "  if (o == 7) return a1 + a2; if (o == 8) return a1 + a2 - 0.5; if (o == 9) return (a1 + a2 - 0.5) * 2.0;\n"
    "  if (o == 10) return a1 - a2; if (o == 11) return a1 + a2 - a1 * a2;\n"
    "  if (o == 12) return mix(a2, a1, v_diffuse.a); if (o == 13) return mix(a2, a1, tex.a);\n"
    "  if (o == 14) return mix(a2, a1, u_tfactor.a); if (o == 15) return a1 + a2 * (1.0 - tex.a);\n"
    "  if (o == 16) return mix(a2, a1, cur.a);\n"
    "  if (o == 24) return vec4(clamp(dot(a1.rgb - 0.5, a2.rgb - 0.5) * 4.0, 0.0, 1.0));\n"
    "  return a1 * a2;\n"
    "}\n"
    "bool alpha_pass(float a) {\n"
    "  if (u_alpha_func == 1) return false; if (u_alpha_func == 2) return a < u_alpha_ref;\n"
    "  if (u_alpha_func == 3) return abs(a - u_alpha_ref) < 0.002; if (u_alpha_func == 4) return a <= u_alpha_ref + 0.002;\n"
    "  if (u_alpha_func == 5) return a > u_alpha_ref; if (u_alpha_func == 6) return abs(a - u_alpha_ref) >= 0.002;\n"
    "  if (u_alpha_func == 7) return a >= u_alpha_ref - 0.002; return true;\n"
    "}\n"
    "void main() {\n"
    "  vec4 cur = v_diffuse;\n"
    "  for (int i = 0; i < 2; i++) {\n"
    "    if (u_cop[i] == 1) break;\n"
    "    vec4 tex = i == 0 ? (u_has_tex0 ? texture(u_tex0, v_tex) : vec4(1.0)) : (u_has_tex1 ? texture(u_tex1, v_tex) : vec4(1.0));\n"
    "    vec3 c = op(u_cop[i], arg(u_ca1[i], cur, tex), arg(u_ca2[i], cur, tex), cur, tex).rgb;\n"
    "    float a = u_aop[i] == 1 ? cur.a : op(u_aop[i], arg(u_aa1[i], cur, tex), arg(u_aa2[i], cur, tex), cur, tex).a;\n"
    "    cur = clamp(vec4(c, a), 0.0, 1.0);\n"
    "  }\n"
    "  if (u_specular_add) cur.rgb = min(cur.rgb + v_specular.rgb, 1.0);\n"
    "  if (!alpha_pass(cur.a)) discard;\n"
    "  if (u_fog) { highp float f = (u_fog_end - v_fogz) / max(u_fog_end - u_fog_start, 1e-4);\n"
    "    cur.rgb = mix(u_fog_color.rgb, cur.rgb, clamp(f, 0.0, 1.0)); }\n"
    "  o_color = cur;\n"
    "}\n";

static GLuint compile(GLenum type, const char* src)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "[gles] shader: %s\n", log);
    }
    return s;
}

/* uniform locations */
static GLint U(const char* n) { return glGetUniformLocation(g_prog, n); }
static struct {
    GLint rhw, has_normal, has_diffuse, has_specular, lighting, colorvertex, diffuse_src, ambient_src, emissive_src, viewport;
    GLint world, view, proj, mat_diffuse, mat_ambient, mat_emissive, global_ambient, nlights, ltype, ldiffuse, lambient;
    GLint lpos, ldir, latten, lrange, tex0, tex1, has_tex0, has_tex1, specular_add, fog, cop, ca1, ca2, aop, aa1, aa2;
    GLint tfactor, fog_color, fog_start, fog_end, alpha_func, alpha_ref;
} L;

/* --- quality levels -------------------------------------------------------------------------------------------- */
static struct { int height, samples; } g_level[8];
static int g_levels, g_level_now;
extern int hotd3_adaptive;   /* the platform's: 1 = step down by itself (nothing forced by the launcher) */
static int g_adaptive;

static void quality_add(int height, int samples)
{
    for (int i = 0; i < g_levels; i++) if (g_level[i].height == height && g_level[i].samples == samples) return;
    if (g_levels < 8) g_level[g_levels].height = height, g_level[g_levels].samples = samples, g_levels++;
}

/* a guest rectangle (D3D: top-left origin) in back buffer pixels (GL: bottom-left), edges rounded so that rectangles
 * side by side stay side by side at any size */
static void to_fbo(int32_t l, int32_t t, int32_t r, int32_t b, GLint* out)
{
    GLint x0 = (GLint)lroundf(l * g_sx), x1 = (GLint)lroundf(r * g_sx);
    GLint y0 = (GLint)lroundf((g_h - b) * g_sy), y1 = (GLint)lroundf((g_h - t) * g_sy);
    out[0] = x0, out[1] = y0, out[2] = x1 - x0, out[3] = y1 - y0;
}

/* (re)makes the back buffer for a level. The guest uses X8R8G8B8: its destination alpha is opaque even after an
 * alpha-zero clear. MSAA is resolved into g_resolve_fbo, which is then scaled into the window. */
static void quality_set(int level)
{
    g_level_now = level;
    g_samples = g_level[level].samples;
    g_fh = g_level[level].height;
    g_fw = (int)lroundf(g_fh * g_shape);
    GLint max_size = 0;
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &max_size);
    if (g_fw > max_size) g_fh = (int)(g_fh * (float)max_size / g_fw), g_fw = max_size;
    if (g_fh > max_size) g_fh = max_size;
    g_sx = (float)g_fw / g_w, g_sy = (float)g_fh / g_h;
    if (g_samples > 1) {   /* what this GPU takes for both formats (PowerVR / Mali may differ from GL_MAX_SAMPLES) */
        GLint color_max = 0, depth_max = 0;
        glGetInternalformativ(GL_RENDERBUFFER, GL_RGB8, GL_SAMPLES, 1, &color_max);
        glGetInternalformativ(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, GL_SAMPLES, 1, &depth_max);
        GLint most = color_max < depth_max ? color_max : depth_max;
        if (most > 0 && g_samples > most) g_samples = most;
    }
retry:
    glBindRenderbuffer(GL_RENDERBUFFER, g_color);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, g_samples > 1 ? g_samples : 0, GL_RGB8, g_fw, g_fh);
    glBindRenderbuffer(GL_RENDERBUFFER, g_depth);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, g_samples > 1 ? g_samples : 0, GL_DEPTH24_STENCIL8, g_fw, g_fh);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, g_color);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_depth);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "[gles] back buffer %dx%d MSAA %dx incomplete (0x%x)\n", g_fw, g_fh, g_samples, status);
        if (g_samples > 1) { g_samples = 1; goto retry; }   /* without MSAA, which every OpenGL ES 3 takes */
    }
    if (g_samples > 1) {
        glBindRenderbuffer(GL_RENDERBUFFER, g_resolve_color);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGB8, g_fw, g_fh);
        glBindFramebuffer(GL_FRAMEBUFFER, g_resolve_fbo);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, g_resolve_color);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glClearColor(0, 0, 0, 1);
    glClearDepthf(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    fprintf(stderr, "[gles] quality level %d/%d: drawn at %dx%d, MSAA %dx\n", level + 1, g_levels, g_fw, g_fh, g_samples);
}

/* Adaptive quality, judged every 3 s of play (not while loading: few draws). It starts at 720p; when the swap (where
 * the driver waits for the GPU) is a real share of the frame twice running, one level down, and the levels above are
 * closed for good; when the GPU idles three times running, it tries one level up. */
static int g_level_cap;   /* the best level still allowed */
static void quality_adapt(uint64_t now, uint64_t present_ns, unsigned frames, unsigned draws)
{
    static uint64_t window_start, gpu_ns;
    static unsigned window_frames, window_draws;
    static int slow_runs, idle_runs;
    if (!g_adaptive) return;
    if (!window_start) window_start = now;
    gpu_ns += present_ns, window_frames += frames, window_draws += draws;
    if (now - window_start < 3000000000ull) return;
    double fps = window_frames / ((now - window_start) / 1e9), gpu_ms = gpu_ns / 1e6 / (window_frames ? window_frames : 1);
    unsigned per_frame = window_frames ? window_draws / window_frames : 0;
    window_start = now, gpu_ns = 0, window_frames = window_draws = 0;
    if (per_frame < 40) return;
    /* the GPU is the brake when its wait is a real share of the frame; if the game's own (CPU) time dominates, less
     * quality would cost the picture and gain nothing */
    double share = gpu_ms * fps / 1000.0;
    slow_runs = fps < 55 && gpu_ms > 4.0 && share > 0.18 ? slow_runs + 1 : 0;
    idle_runs = gpu_ms < 2.5 && share < 0.08 ? idle_runs + 1 : 0;
    if (slow_runs >= 2 && g_level_now + 1 < g_levels) {
        slow_runs = idle_runs = 0;
        g_level_cap = g_level_now + 1;
        fprintf(stderr, "[gles] the GPU holds frames back (%.1f ms a frame at %.1f fps): one quality level down\n", gpu_ms, fps);
        quality_set(g_level_now + 1);
    } else if (idle_runs >= 3 && g_level_now > g_level_cap) {
        slow_runs = idle_runs = 0;
        fprintf(stderr, "[gles] the GPU has room (%.1f ms a frame at %.1f fps): one quality level up\n", gpu_ms, fps);
        quality_set(g_level_now - 1);
    }
}

void d3d8_backend_init(uint32_t w, uint32_t h)
{
    g_adaptive = hotd3_adaptive;
    g_w = (int)w, g_h = (int)h;
    g_prog = glCreateProgram();
    glAttachShader(g_prog, compile(GL_VERTEX_SHADER, VS));
    glAttachShader(g_prog, compile(GL_FRAGMENT_SHADER, FS));
    glLinkProgram(g_prog);
    GLint ok = 0;
    glGetProgramiv(g_prog, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(g_prog, sizeof log, NULL, log); fprintf(stderr, "[gles] link: %s\n", log); }
    glUseProgram(g_prog);
#define LOC(f, n) L.f = U(n)
    LOC(rhw, "u_rhw"); LOC(has_normal, "u_has_normal"); LOC(has_diffuse, "u_has_diffuse"); LOC(has_specular, "u_has_specular");
    LOC(lighting, "u_lighting"); LOC(colorvertex, "u_colorvertex"); LOC(diffuse_src, "u_diffuse_src");
    LOC(ambient_src, "u_ambient_src"); LOC(emissive_src, "u_emissive_src"); LOC(viewport, "u_viewport");
    LOC(world, "u_world"); LOC(view, "u_view"); LOC(proj, "u_proj"); LOC(mat_diffuse, "u_mat_diffuse");
    LOC(mat_ambient, "u_mat_ambient"); LOC(mat_emissive, "u_mat_emissive"); LOC(global_ambient, "u_global_ambient");
    LOC(nlights, "u_nlights"); LOC(ltype, "u_ltype"); LOC(ldiffuse, "u_ldiffuse"); LOC(lambient, "u_lambient");
    LOC(lpos, "u_lpos"); LOC(ldir, "u_ldir"); LOC(latten, "u_latten"); LOC(lrange, "u_lrange");
    LOC(tex0, "u_tex0"); LOC(tex1, "u_tex1"); LOC(has_tex0, "u_has_tex0"); LOC(has_tex1, "u_has_tex1");
    LOC(specular_add, "u_specular_add"); LOC(fog, "u_fog"); LOC(cop, "u_cop"); LOC(ca1, "u_ca1"); LOC(ca2, "u_ca2");
    LOC(aop, "u_aop"); LOC(aa1, "u_aa1"); LOC(aa2, "u_aa2"); LOC(tfactor, "u_tfactor"); LOC(fog_color, "u_fog_color");
    LOC(fog_start, "u_fog_start"); LOC(fog_end, "u_fog_end"); LOC(alpha_func, "u_alpha_func"); LOC(alpha_ref, "u_alpha_ref");
#undef LOC
    glUniform1i(L.tex0, 0);
    glUniform1i(L.tex1, 1);

    /* the internal resolution: the launcher's height (480, 720, 1080, or the screen's own: -1), or automatic: the
     * screen's own up to 1080, stepping down while the GPU holds frames back */
    int ww = 0, wh = 0, area[4];
    hotd3_platform_window_size(&ww, &wh);
    if (ww < wh) { int t = ww; ww = wh, wh = t; }   /* the game is landscape only */
    hotd3_platform_viewport(ww, wh, g_w, g_h, area);
    if (area[2] > 0 && area[3] > 0) g_shape = (float)area[2] / area[3];
    int screen_h = area[3] > 0 ? area[3] : g_h;
    GLint max_samples = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
    int top = hotd3_render_height > 0 ? hotd3_render_height : hotd3_render_height < 0 ? screen_h
            : screen_h < 1080 ? screen_h : 1080;
    if (top < g_h) top = g_h;
    int samples = hotd3_msaa > 0 ? hotd3_msaa : hotd3_msaa < 0 ? 1 : 4;
    if (samples > max_samples) samples = max_samples;
    if (samples < 1) samples = 1;
    /* the quality levels, best first: each height with the samples asked for, then without; fixed has only the first */
    g_levels = 0;
    quality_add(top, samples);
    if (g_adaptive) {
        static const int heights[] = {1080, 720, 480};
        quality_add(top, 1);
        for (int i = 0; i < 3; i++) if (heights[i] < top) quality_add(heights[i], samples), quality_add(heights[i], 1);
    }
    const char* ext = (const char*)glGetString(GL_EXTENSIONS);
    if (ext && strstr(ext, "GL_EXT_texture_filter_anisotropic")) {
        glGetFloatv(0x84FF /* MAX_TEXTURE_MAX_ANISOTROPY */, &g_aniso);
        if (g_aniso > 16) g_aniso = 16;
    }
    fprintf(stderr, "[gles] S3TC %s, anisotropy %.0f, quality %s (%d levels)\n", ext && strstr(ext, "texture_compression_s3tc") ? "yes" : "no",
            g_aniso, g_adaptive ? "adaptive" : "fixed", g_levels);
    glGenFramebuffers(1, &g_fbo);
    glGenRenderbuffers(1, &g_color);
    glGenRenderbuffers(1, &g_depth);
    glGenFramebuffers(1, &g_resolve_fbo);
    glGenRenderbuffers(1, &g_resolve_color);
    int start = 0;   /* adaptive: from 720p (or the best below it), climbing if the GPU has room */
    while (g_adaptive && start + 1 < g_levels && g_level[start].height > 720) start++;
    quality_set(start);
    glGenVertexArrays(1, &g_vao);
    glBindVertexArray(g_vao);
    if (ext && strstr(ext, "GL_EXT_buffer_storage") && hotd3_persistent)
        g_buffer_storage = (buffer_storage_fn)eglGetProcAddress("glBufferStorageEXT");
    if (g_buffer_storage) {
        stream_init(&g_vertex_stream, GL_ARRAY_BUFFER, 4u << 20);
        stream_init(&g_index_stream, GL_ELEMENT_ARRAY_BUFFER, 1u << 20);
    } else {
        g_client_arrays = 1;
        glBindVertexArray(0);
        glDeleteVertexArrays(1, &g_vao);
        g_vao = 0;
    }
    fprintf(stderr, "[gles] vertex streaming: %s\n", g_buffer_storage ? "persistent mapped ring" : "client-side arrays");
    fprintf(stderr, "[gles] %s / %s, back buffer %dx%d\n", glGetString(GL_RENDERER), glGetString(GL_VERSION), g_w, g_h);
}

/* Direct3D accepts resource calls from loading threads. Only the SDL render
 * thread owns the EGL context. Guest calls are serialized by win32hle. Keep
 * the latest unlocked pixels for each level until that thread can upload them. */
typedef struct Texture {
    GLuint image;
    uint32_t width, height, levels, format, uploaded;
    struct Texture* retired_next;
    uint8_t* pending[];
} Texture;

static Texture** g_textures;
static size_t g_texture_capacity, g_free_texture;
static Texture* g_retired_textures;

static Texture* texture_at(uint32_t handle)
{
    return handle && handle <= g_texture_capacity ? g_textures[handle - 1] : NULL;
}

static void texture_bind(Texture* t)
{
    if (t->image) {
        glBindTexture(GL_TEXTURE_2D, t->image);
        return;
    }
    glGenTextures(1, &t->image);
    glBindTexture(GL_TEXTURE_2D, t->image);
    glTexStorage2D(GL_TEXTURE_2D, (GLsizei)t->levels, GL_RGBA8, (GLsizei)t->width, (GLsizei)t->height);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (GLint)t->levels - 1);
}

static void texture_upload_bound(const Texture* t, uint32_t level, const uint8_t* rgba)
{
    uint32_t w = t->width >> level, h = t->height >> level;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, (GLint)level, 0, 0, w ? (GLsizei)w : 1, h ? (GLsizei)h : 1,
                    GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

static GLuint texture_for_draw(uint32_t handle)
{
    Texture* t = texture_at(handle);
    if (!t) return 0;
    if (!t->uploaded && !t->pending[0]) {
        static int said;
        if (said++ < 12) fprintf(stderr, "[gles] texture %u (%ux%u, format %u) drawn before any upload\n", handle, t->width, t->height, t->format);
    }
    texture_bind(t);
    for (uint32_t level = 0; level < t->levels; level++) {
        if (!t->pending[level]) continue;
        uint64_t began = now_ns();
        texture_upload_bound(t, level, t->pending[level]);
        g_frame_upload_ns += now_ns() - began, g_frame_uploads++;
        free(t->pending[level]);
        t->pending[level] = NULL;
    }
    return t->image;
}

uint32_t d3d8_backend_texture_new(uint32_t guest, uint32_t w, uint32_t h, uint32_t levels, uint32_t format)
{
    (void)guest;
    if (g_free_texture == g_texture_capacity) {
        size_t capacity = g_texture_capacity ? g_texture_capacity * 2 : 256;
        Texture** textures = realloc(g_textures, capacity * sizeof(*textures));
        if (!textures) return 0;
        memset(textures + g_texture_capacity, 0, (capacity - g_texture_capacity) * sizeof(*textures));
        g_textures = textures;
        g_texture_capacity = capacity;
    }
    Texture* t = calloc(1, sizeof(*t) + levels * sizeof(t->pending[0]));
    if (!t) return 0;
    g_frame_textures_new++;
    t->width = w;
    t->height = h;
    t->levels = levels;
    t->format = format;
    size_t slot = g_free_texture;
    g_textures[slot] = t;
    while (g_free_texture < g_texture_capacity && g_textures[g_free_texture]) g_free_texture++;
    return (uint32_t)slot + 1;
}

void d3d8_backend_texture_free(uint32_t handle)
{
    Texture* t = texture_at(handle);
    if (!t) return;
    size_t slot = handle - 1;
    g_textures[slot] = NULL;
    if (slot < g_free_texture) g_free_texture = slot;
    for (uint32_t level = 0; level < t->levels; level++) free(t->pending[level]);
    if (!t->image) {
        free(t);
    } else if (eglGetCurrentContext() != EGL_NO_CONTEXT) {
        glDeleteTextures(1, &t->image);
        free(t);
    } else {
        t->retired_next = g_retired_textures;
        g_retired_textures = t;
    }
}

void d3d8_backend_texture_upload(uint32_t handle, uint32_t guest, uint32_t level, uint32_t w, uint32_t h, uint32_t format,
                                 const void* data, uint32_t pitch)
{
    (void)guest;
    Texture* t = texture_at(handle);
    if (!t || level >= t->levels || !data) return;
    uint64_t began = now_ns();
    g_frame_uploads++;
    const int deferred = eglGetCurrentContext() == EGL_NO_CONTEXT;
    const size_t size = (size_t)w * h * 4;
    uint8_t* rgba = deferred ? malloc(size) : scratch(size);
    if (!rgba) return;
    if (!tex_decode_rgba8(format, data, pitch, w, h, rgba)) {
        static uint32_t said[8];
        int known = 0;
        for (int i = 0; i < 8; i++) if (said[i] == format + 1) known = 1;
        for (int i = 0; i < 8 && !known; i++) if (!said[i]) { said[i] = format + 1; fprintf(stderr, "[gles] no decoder for texture format %u (%ux%u)\n", format, w, h); break; }
        if (deferred) free(rgba);
        return;
    }
    free(t->pending[level]);
    t->pending[level] = NULL;
    if (level == 0) t->uploaded = 1;
    if (deferred) {
        static int reported;
        if (!reported) {
            fprintf(stderr, "[gles] deferring texture uploads from the game's loading thread\n");
            reported = 1;
        }
        t->pending[level] = rgba;
    } else {
        texture_bind(t);
        texture_upload_bound(t, level, rgba);
    }
    g_frame_upload_ns += now_ns() - began;
}

/* --- state -------------------------------------------------------------------------------------------------- */
static const GLenum k_cmp[9] = {GL_ALWAYS, GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
static GLenum blend_factor(uint32_t b)
{
    switch (b) {
    case 1: return GL_ZERO; case 2: return GL_ONE; case 3: return GL_SRC_COLOR; case 4: return GL_ONE_MINUS_SRC_COLOR;
    case 5: return GL_SRC_ALPHA; case 6: return GL_ONE_MINUS_SRC_ALPHA; case 7: return GL_DST_ALPHA;
    case 8: return GL_ONE_MINUS_DST_ALPHA; case 9: return GL_DST_COLOR; case 10: return GL_ONE_MINUS_DST_COLOR;
    case 11: return GL_SRC_ALPHA_SATURATE; default: return GL_ONE;
    }
}
static GLenum stencil_op(uint32_t o)
{
    switch (o) {
    case 2: return GL_ZERO; case 3: return GL_REPLACE; case 4: return GL_INCR; case 5: return GL_DECR;
    case 6: return GL_INVERT; case 7: return GL_INCR_WRAP; case 8: return GL_DECR_WRAP; default: return GL_KEEP;
    }
}
static GLenum wrap(uint32_t a) { return a == 2 ? GL_MIRRORED_REPEAT : a == 3 || a == 4 ? GL_CLAMP_TO_EDGE : GL_REPEAT; }
static void color4(uint32_t c, float* o) { o[0] = (c >> 16 & 255) / 255.0f, o[1] = (c >> 8 & 255) / 255.0f, o[2] = (c & 255) / 255.0f, o[3] = (c >> 24) / 255.0f; }
static float fbits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t guest_texture_handle(uint32_t t);   /* d3d8_hle.c's object -> this backend's handle */

static void apply_state(const d3d8_state_t* s, int rhw)
{
    const uint32_t* rs = s->render_state;
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    const uint32_t* vp = s->viewport;
    if (vp[2] && vp[3]) {
        GLint r[4];
        to_fbo((int32_t)vp[0], (int32_t)vp[1], (int32_t)(vp[0] + vp[2]), (int32_t)(vp[1] + vp[3]), r);
        glViewport(r[0], r[1], r[2], r[3]);
        glDepthRangef(fbits(vp[4]), fbits(vp[5]) > 0 ? fbits(vp[5]) : 1.0f);
        glUniform4f(L.viewport, (float)vp[0], (float)vp[1], (float)vp[2], (float)vp[3]);
    } else {
        glViewport(0, 0, g_fw, g_fh);
        glDepthRangef(0, 1);
        glUniform4f(L.viewport, 0, 0, (float)g_w, (float)g_h);
    }
    /* depth */
    if (rs[7]) { glEnable(GL_DEPTH_TEST); glDepthFunc(rs[23] <= 8 ? k_cmp[rs[23]] : GL_LEQUAL); } else glDisable(GL_DEPTH_TEST);
    glDepthMask(rs[14] ? GL_TRUE : GL_FALSE);
    /* blending, colour writes */
    if (rs[27]) { glEnable(GL_BLEND); glBlendFunc(blend_factor(rs[19]), blend_factor(rs[20])); } else glDisable(GL_BLEND);
    glColorMask(rs[168] & 1 ? 1 : 0, rs[168] & 2 ? 1 : 0, rs[168] & 4 ? 1 : 0, rs[168] & 8 ? 1 : 0);
    /* The GL viewport and the XYZRHW conversion preserve the visible winding.
     * D3DCULL_CCW therefore leaves clockwise triangles facing the viewer. */
    if (rs[22] == 1) glDisable(GL_CULL_FACE);
    else { glEnable(GL_CULL_FACE); glCullFace(GL_BACK); glFrontFace(rs[22] == 3 ? GL_CW : GL_CCW); }
    /* stencil */
    if (rs[52]) {
        g_stencil_ever = 1;
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(rs[56] <= 8 ? k_cmp[rs[56]] : GL_ALWAYS, (GLint)rs[57], rs[58]);
        glStencilOp(stencil_op(rs[53]), stencil_op(rs[54]), stencil_op(rs[55]));
        glStencilMask(rs[59]);
    } else glDisable(GL_STENCIL_TEST);
    /* alpha test, fog, specular, texture factor */
    glUniform1i(L.alpha_func, rs[15] ? (GLint)rs[25] : 8);
    glUniform1f(L.alpha_ref, (rs[24] & 255) / 255.0f);
    glUniform1i(L.fog, rs[28] && rs[35] ? 1 : 0);
    float c[4];
    color4(rs[34], c); glUniform4fv(L.fog_color, 1, c);
    glUniform1f(L.fog_start, fbits(rs[36]));
    glUniform1f(L.fog_end, fbits(rs[37]));
    glUniform1i(L.specular_add, rs[29] ? 1 : 0);
    color4(rs[60], c); glUniform4fv(L.tfactor, 1, c);
    /* texture stages 0 and 1 */
    GLint cop[2], ca1[2], ca2[2], aop[2], aa1[2], aa2[2];
    for (int i = 0; i < 2; i++) {
        const uint32_t* t = s->stage_state + i * 32;
        cop[i] = (GLint)t[1], ca1[i] = (GLint)t[2], ca2[i] = (GLint)t[3], aop[i] = (GLint)t[4], aa1[i] = (GLint)t[5], aa2[i] = (GLint)t[6];
        glActiveTexture(GL_TEXTURE0 + (GLenum)i);
        GLuint h = s->textures[i] ? texture_for_draw(guest_texture_handle(s->textures[i])) : 0;
        if (!h) glBindTexture(GL_TEXTURE_2D, 0);
        glUniform1i(i ? L.has_tex1 : L.has_tex0, h ? 1 : 0);
        if (h) {
            int lin_mag = t[16] >= 2, lin_min = t[17] >= 2, mip = (int)t[18];
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, lin_mag ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, !mip ? (lin_min ? GL_LINEAR : GL_NEAREST)
                            : mip == 1 ? (lin_min ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_NEAREST)
                            : (lin_min ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR));
            if (g_aniso > 1) glTexParameterf(GL_TEXTURE_2D, 0x84FE /* TEXTURE_MAX_ANISOTROPY */, mip && lin_min ? g_aniso : 1.0f);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)wrap(t[13]));
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)wrap(t[14]));
        }
    }
    glActiveTexture(GL_TEXTURE0);
    glUniform1iv(L.cop, 2, cop); glUniform1iv(L.ca1, 2, ca1); glUniform1iv(L.ca2, 2, ca2);
    glUniform1iv(L.aop, 2, aop); glUniform1iv(L.aa1, 2, aa1); glUniform1iv(L.aa2, 2, aa2);
    /* transforms and lighting (the 3D formats) */
    glUniform1i(L.rhw, rhw);
    if (rhw) return;
    glUniformMatrix4fv(L.world, 1, GL_FALSE, s->transforms + 256 * 16);
    glUniformMatrix4fv(L.view, 1, GL_FALSE, s->transforms + 2 * 16);
    glUniformMatrix4fv(L.proj, 1, GL_FALSE, s->transforms + 3 * 16);
    glUniform1i(L.lighting, rs[137] ? 1 : 0);
    if (!rs[137]) return;
    glUniform1i(L.colorvertex, rs[141] ? 1 : 0);
    glUniform1i(L.diffuse_src, (GLint)rs[145]);
    glUniform1i(L.ambient_src, (GLint)rs[147]);
    glUniform1i(L.emissive_src, (GLint)rs[148]);
    glUniform4fv(L.mat_diffuse, 1, s->material);
    glUniform4fv(L.mat_ambient, 1, s->material + 4);
    glUniform4fv(L.mat_emissive, 1, s->material + 12);
    color4(rs[139], c); glUniform4fv(L.global_ambient, 1, c);
    /* the enabled lights, in view space */
    const float* v = s->transforms + 2 * 16;
    GLint type[8]; float dif[8][4], amb[8][4], pos[8][3], dir[8][3], att[8][3], range[8];
    int n = 0;
    for (int i = 0; i < 8; i++) {
        if (!s->light_on[i]) continue;
        const float* l = s->lights + i * 26;
        uint32_t t; memcpy(&t, l, 4);
        type[n] = (GLint)t;
        memcpy(dif[n], l + 1, 16);
        memcpy(amb[n], l + 9, 16);
        const float* p = l + 13, *d = l + 16;   /* Position, Direction (world): row vector times the view matrix */
        for (int k = 0; k < 3; k++) {
            pos[n][k] = p[0] * v[k] + p[1] * v[4 + k] + p[2] * v[8 + k] + v[12 + k];
            dir[n][k] = d[0] * v[k] + d[1] * v[4 + k] + d[2] * v[8 + k];
        }
        range[n] = l[19] > 0 ? l[19] : 1e30f;
        att[n][0] = l[21], att[n][1] = l[22], att[n][2] = l[23];
        if (att[n][0] + att[n][1] + att[n][2] == 0) att[n][0] = 1;
        n++;
    }
    glUniform1i(L.nlights, n);
    if (n) {
        glUniform1iv(L.ltype, n, type);
        glUniform4fv(L.ldiffuse, n, &dif[0][0]);
        glUniform4fv(L.lambient, n, &amb[0][0]);
        glUniform3fv(L.lpos, n, &pos[0][0]);
        glUniform3fv(L.ldir, n, &dir[0][0]);
        glUniform3fv(L.latten, n, &att[0][0]);
        glUniform1fv(L.lrange, n, range);
    }
}

/* --- drawing ------------------------------------------------------------------------------------------------ */
static uint32_t vertex_count(uint32_t type, uint32_t prims)
{
    switch (type) {
    case 1: return prims; case 2: return prims * 2; case 3: return prims + 1;
    case 4: return prims * 3; case 5: case 6: return prims + 2; default: return 0;
    }
}
static const GLenum k_prim[7] = {GL_TRIANGLES, GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN};

/* (re)makes the current slot's buffer with room for size bytes; draws already made keep the old one (GL frees it) */
static void stream_alloc(StreamBuffer* st, size_t size)
{
    int k = st->slot;
    if (st->buffer[k]) {
        if (st->mapped[k]) { glBindBuffer(st->target, st->buffer[k]); glUnmapBuffer(st->target); }
        glDeleteBuffers(1, &st->buffer[k]);
    }
    glGenBuffers(1, &st->buffer[k]);
    glBindBuffer(st->target, st->buffer[k]);
    st->mapped[k] = NULL;
    if (g_buffer_storage) {
        g_buffer_storage(st->target, (GLsizeiptr)size, NULL, GL_MAP_WRITE_BIT | MAP_PERSISTENT | MAP_COHERENT);
        st->mapped[k] = (uint8_t*)glMapBufferRange(st->target, 0, (GLsizeiptr)size, GL_MAP_WRITE_BIT | MAP_PERSISTENT | MAP_COHERENT);
    } else {
        glBufferData(st->target, (GLsizeiptr)size, NULL, GL_STREAM_DRAW);
    }
    st->capacity[k] = size;
    st->used = 0;
}

static void stream_init(StreamBuffer* st, GLenum target, size_t size)
{
    st->target = target;
    for (st->slot = 0; st->slot < RING; st->slot++) stream_alloc(st, size);
    st->slot = 0;
}

/* the next frame's buffer: once the GPU has finished the frame that last used it */
static void stream_next_frame(StreamBuffer* st)
{
    st->fence[st->slot] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    st->slot = (st->slot + 1) % RING;
    if (st->fence[st->slot]) {
        glClientWaitSync(st->fence[st->slot], GL_SYNC_FLUSH_COMMANDS_BIT, 200000000ull);
        glDeleteSync(st->fence[st->slot]);
        st->fence[st->slot] = 0;
    }
    st->used = 0;
}

/* Without GL_EXT_buffer_storage: client-side arrays (the default vertex array object), which the driver copies at the
 * draw on its own fast path; mapping a buffer range per draw instead cost ~3/4 of the frame rate on Adreno. */
static uintptr_t stream_data(StreamBuffer* st, const void* data, size_t bytes)
{
    if (g_client_arrays) {
        glBindBuffer(st->target, 0);
        return (uintptr_t)data;
    }
    size_t aligned = (bytes + 15) & ~(size_t)15;
    int k = st->slot;
    if (aligned > st->capacity[k] - st->used) {
        size_t size = st->capacity[k] * 2;
        while (size < aligned) size *= 2;
        stream_alloc(st, size);
    } else {
        glBindBuffer(st->target, st->buffer[k]);
    }
    uintptr_t offset = st->used;
    if (st->mapped[k]) {
        memcpy(st->mapped[k] + offset, data, bytes);
    } else {
        void* p = glMapBufferRange(st->target, (GLintptr)offset, (GLsizeiptr)bytes,
                                   GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
        if (p) { memcpy(p, data, bytes); glUnmapBuffer(st->target); }
        else glBufferSubData(st->target, (GLintptr)offset, (GLsizeiptr)bytes, data);
    }
    st->used += aligned;
    return offset;
}

void d3d8_backend_draw(const d3d8_state_t* s, uint32_t type, uint32_t prims, const void* vertices, uint32_t stride,
                       uint32_t base_vertex, const void* indices, uint32_t index_size, uint32_t first_index)
{
    uint32_t n = vertex_count(type, prims), fvf = s->fvf;
    if (!n || !vertices || type > 6 || fvf > 0xFFFFu) return;   /* (a handle, not an FVF: no shaders here) */
    uint32_t pos = fvf & 0xE;
    int rhw = pos == 4;
    uint32_t off = pos == 2 ? 12 : pos == 4 ? 16 : pos == 6 ? 16 : pos == 8 ? 20 : pos == 0xA ? 24 : pos == 0xC ? 28 : 32;
    uint32_t o_normal = 0, o_diffuse = 0, o_specular = 0, o_tex = 0;
    if (fvf & 0x10) o_normal = off, off += 12;
    if (fvf & 0x20) off += 4;                 /* PSIZE */
    if (fvf & 0x40) o_diffuse = off, off += 4;
    if (fvf & 0x80) o_specular = off, off += 4;
    if (fvf >> 8 & 0xF) o_tex = off;
    if (!stride) stride = off + ((fvf >> 8 & 0xF) ? 8 : 0);

    /* the vertices this draw reaches, and its indices rebased onto them */
    uint32_t lo = 0, hi = n - 1;
    uintptr_t index_offset = 0;
    glBindVertexArray(g_vao);
    if (indices) {
        lo = 0xFFFFFFFFu, hi = 0;
        uint16_t* out = (uint16_t*)scratch((size_t)n * 2 + 16);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t k = index_size == 4 ? ((const uint32_t*)indices)[first_index + i] : ((const uint16_t*)indices)[first_index + i];
            if (k < lo) lo = k;
            if (k > hi) hi = k;
        }
        if (hi - lo > 0xFFFF) return;
        for (uint32_t i = 0; i < n; i++)
            out[i] = (uint16_t)((index_size == 4 ? ((const uint32_t*)indices)[first_index + i] : ((const uint16_t*)indices)[first_index + i]) - lo);
        index_offset = stream_data(&g_index_stream, out, (size_t)n * 2);
    }
    const uint8_t* vbase = (const uint8_t*)vertices + (size_t)(base_vertex + lo) * stride;
    uint32_t nv = hi - lo + 1;
    uintptr_t vertex_offset = stream_data(&g_vertex_stream, vbase, (size_t)nv * stride);

    glVertexAttribPointer(0, rhw ? 4 : 3, GL_FLOAT, GL_FALSE, (GLsizei)stride, (void*)vertex_offset);
    glEnableVertexAttribArray(0);
    if (!rhw) glVertexAttrib4f(0, 0, 0, 0, 1);
    if (o_normal) { glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, (GLsizei)stride, (void*)(vertex_offset + o_normal)); glEnableVertexAttribArray(1); }
    else glDisableVertexAttribArray(1);
    if (o_diffuse) { glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, (GLsizei)stride, (void*)(vertex_offset + o_diffuse)); glEnableVertexAttribArray(2); }
    else glDisableVertexAttribArray(2);
    if (o_specular) { glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, (GLsizei)stride, (void*)(vertex_offset + o_specular)); glEnableVertexAttribArray(3); }
    else glDisableVertexAttribArray(3);
    if (o_tex) { glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, (GLsizei)stride, (void*)(vertex_offset + o_tex)); glEnableVertexAttribArray(4); }
    else { glDisableVertexAttribArray(4); glVertexAttrib2f(4, 0, 0); }

    if (g_dump) {
        const uint32_t* rs = s->render_state;
        const float* v0 = (const float*)vbase;
        uint32_t tex = s->textures[0], th = tex ? guest_texture_handle(tex) : 0;
        Texture* t = texture_at(th);
        fprintf(stderr, "[dump] draw type %u n %u fvf %X stride %u%s tex %u %ux%u f%u | z %u/%u w%u blend %u %u,%u at %u/%u ref %u cull %u st %u | "
                "op0 %u(%X,%X) a %u(%X,%X) op1 %u fog %u/%u | vp %u,%u %ux%u | v0 %.1f %.1f %.4f %.4f",
                type, n, fvf, stride, indices ? " idx" : "", th, t ? t->width : 0, t ? t->height : 0, t ? t->format : 0,
                rs[7], rs[23], rs[14], rs[27], rs[19], rs[20], rs[15], rs[25], rs[24] & 255, rs[22], rs[52],
                s->stage_state[1], s->stage_state[2], s->stage_state[3], s->stage_state[4], s->stage_state[5], s->stage_state[6],
                s->stage_state[33], rs[28], rs[35], s->viewport[0], s->viewport[1], s->viewport[2], s->viewport[3],
                v0[0], v0[1], v0[2], rhw ? v0[3] : 1.0f);
        if (o_diffuse) fprintf(stderr, " c %08X", *(const uint32_t*)(vbase + o_diffuse));
        if (o_tex) fprintf(stderr, " uv %.3f %.3f", *(const float*)(vbase + o_tex), *(const float*)(vbase + o_tex + 4));
        if (nv > 2) { const float* v2 = (const float*)(vbase + 2 * stride); fprintf(stderr, " v2 %.1f %.1f %.4f", v2[0], v2[1], v2[2]); }
        fputc(10, stderr);
    }
    g_draws++;
    glUseProgram(g_prog);
    glUniform1i(L.has_normal, o_normal ? 1 : 0);
    glUniform1i(L.has_diffuse, o_diffuse ? 1 : 0);
    glUniform1i(L.has_specular, o_specular ? 1 : 0);
    apply_state(s, rhw);
    if (indices) glDrawElements(k_prim[type], (GLsizei)n, GL_UNSIGNED_SHORT, (void*)index_offset);
    else glDrawArrays(k_prim[type], 0, (GLsizei)n);
}

/* one clear area (D3D: top-left origin, right / bottom exclusive) clipped to the viewport, through the scissor */
/* the buffers this frame cleared whole: the game draws them anew every frame, so at Present their contents can be
 * dropped (glInvalidateFramebuffer) instead of written back to memory: tiled GPUs (Adreno, Mali, PowerVR) then skip
 * storing and reloading them, most of their memory traffic at 1080p */
static GLbitfield g_full_clears, g_discardable, g_discardable_last;

static void clear_area(GLbitfield m, int32_t l, int32_t t, int32_t r, int32_t b, const uint32_t* vp)
{
    int32_t vx = 0, vy = 0, vw = g_w, vh = g_h;
    if (vp && vp[2] && vp[3]) vx = (int32_t)vp[0], vy = (int32_t)vp[1], vw = (int32_t)vp[2], vh = (int32_t)vp[3];
    if (l < vx) l = vx;
    if (t < vy) t = vy;
    if (r > vx + vw) r = vx + vw;
    if (b > vy + vh) b = vy + vh;
    if (r <= l || b <= t) return;
    if (l == 0 && t == 0 && r >= g_w && b >= g_h) glDisable(GL_SCISSOR_TEST), g_full_clears |= m;
    else {
        GLint box[4];
        to_fbo(l, t, r, b, box);
        glEnable(GL_SCISSOR_TEST);
        glScissor(box[0], box[1], box[2], box[3]);
    }
    glClear(m);
}

void d3d8_backend_clear(uint32_t flags, uint32_t color, uint32_t z_bits, uint32_t stencil, const uint32_t* viewport,
                        uint32_t rect_count, const int32_t* rects)
{
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    GLbitfield m = 0;
    if (flags & 1) { float c[4]; color4(color, c); glClearColor(c[0], c[1], c[2], c[3]); glColorMask(1, 1, 1, 1); m |= GL_COLOR_BUFFER_BIT; }
    if (flags & 2) { glClearDepthf(fbits(z_bits)); glDepthMask(GL_TRUE); m |= GL_DEPTH_BUFFER_BIT; }
    if (flags & 4) { glClearStencil((GLint)stencil); glStencilMask(0xFF); m |= GL_STENCIL_BUFFER_BIT; }
    if (g_dump) fprintf(stderr, "[dump] clear flags %u color %08X rects %u viewport %u,%u %ux%u\n", flags, color, rect_count,
                        viewport ? viewport[0] : 0, viewport ? viewport[1] : 0, viewport ? viewport[2] : 0, viewport ? viewport[3] : 0);
    if (m) {
        if (!rects || !rect_count) clear_area(m, 0, 0, g_w, g_h, viewport);
        else for (uint32_t i = 0; i < rect_count && i < 256; i++)
            clear_area(m, rects[i * 4], rects[i * 4 + 1], rects[i * 4 + 2], rects[i * 4 + 3], viewport);
    }
    glDisable(GL_SCISSOR_TEST);
}

/* the frame: the back buffer scaled into the window (4:3 with bars, or stretched), then the platform's swap */
void d3d8_backend_present(void)
{
    while (g_retired_textures) {
        Texture* t = g_retired_textures;
        g_retired_textures = t->retired_next;
        glDeleteTextures(1, &t->image);
        free(t);
    }
    int ww = 0, wh = 0;
    hotd3_platform_window_size(&ww, &wh);
    int area[4];
    hotd3_platform_viewport(ww, wh, g_w, g_h, area);
    int x = area[0], y = wh - area[1] - area[3], w = area[2], h = area[3];
    GLuint source = g_fbo;
    if (g_samples > 1) {   /* resolve the samples (same size: the GPU's own resolve) */
        glBindFramebuffer(GL_READ_FRAMEBUFFER, g_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_resolve_fbo);
        glBlitFramebuffer(0, 0, g_fw, g_fh, 0, 0, g_fw, g_fh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        source = g_resolve_fbo;
    }
    {   /* what the next frame clears anyway (seen cleared whole two frames running) */
        g_discardable = g_full_clears & g_discardable_last;
        g_discardable_last = g_full_clears, g_full_clears = 0;
        GLenum drop[2];
        GLsizei n = 0;
        if ((g_discardable & GL_DEPTH_BUFFER_BIT) && (!g_stencil_ever || (g_discardable & GL_STENCIL_BUFFER_BIT)))
            drop[n++] = GL_DEPTH_STENCIL_ATTACHMENT;
        if (g_samples > 1 && (g_discardable & GL_COLOR_BUFFER_BIT)) drop[n++] = GL_COLOR_ATTACHMENT0;
        if (n) {
            glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
            glInvalidateFramebuffer(GL_FRAMEBUFFER, n, drop);
        }
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, source);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glViewport(0, 0, ww, wh);
    glClearColor(0, 0, 0, 1);
    glColorMask(1, 1, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBlitFramebuffer(0, 0, g_fw, g_fh, x, y, x + w, y + h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    cap_catch_up();
    hle_set_priority_thread();   /* the thread that draws gets the machine first while it draws (host_lite.c) */
    {   /* frames per second and where the time goes, every 5 s: the game (lifted code + HLE) vs. present + swap */
        static uint64_t window_start, game_ns, present_ns, last_end;
        static unsigned window_frames, draws_at_start;
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t before = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
        hotd3_platform_swap();
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t after = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
        if (last_end) game_ns += before - last_end;
        present_ns += after - before;
        quality_adapt(after, after - before, 1, g_draws - g_draws_last), g_draws_last = g_draws;
        {   /* a frame far over its 1/60 s: the game then skips drawing and races to catch up */
            static uint64_t prev_after, read_before, wait_before;
            uint64_t read_now = hle_read_bytes, wait_now = hle_thread_mach_wait_ns();
            if (prev_after && after - prev_after > 50000000ull)
                fprintf(stderr, "[hitch] %.0f ms: game %.1f ms (%.1f waiting for other guest threads), swap %.1f ms, "
                        "%u textures new, %u uploads (%.1f ms), %llu KB read\n",
                        (after - prev_after) / 1e6, last_end ? (before - last_end) / 1e6 : 0.0, (wait_now - wait_before) / 1e6,
                        (after - before) / 1e6, g_frame_textures_new, g_frame_uploads, g_frame_upload_ns / 1e6,
                        (unsigned long long)((read_now - read_before) >> 10));
            prev_after = after, read_before = read_now, wait_before = wait_now;
            g_frame_uploads = g_frame_textures_new = 0, g_frame_upload_ns = 0;
        }
        last_end = after;
        if (!window_start) window_start = after, draws_at_start = g_draws;
        window_frames++;
        if (after - window_start >= 5000000000ull) {
            double secs = (double)(after - window_start) / 1e9;
            fprintf(stderr, "[perf] %.1f fps, game %.1f ms, present %.1f ms, %u draws/frame\n", window_frames / secs,
                    game_ns / 1e6 / window_frames, present_ns / 1e6 / window_frames, (g_draws - draws_at_start) / window_frames);
            window_start = after, window_frames = 0, game_ns = present_ns = 0, draws_at_start = g_draws;
        }
    }
    static unsigned frames;
    const char* trigger = getenv("HOTD3_DUMP");
    if (g_dump) { g_dump = 0; fprintf(stderr, "[dump] end of frame\n"); }
    else if (trigger && ++frames % 30 == 0 && access(trigger, F_OK) == 0) {
        unlink(trigger);
        g_dump = 1;
        fprintf(stderr, "[dump] frame %u\n", frames);
    }
    if (!g_client_arrays) {
        stream_next_frame(&g_vertex_stream);
        stream_next_frame(&g_index_stream);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
}

/* d3d8_hle.c keeps the backend handle at the object's O_BACKEND (60) */
#include "win32hle.h"
static uint32_t guest_texture_handle(uint32_t t) { return MEM32(t + 60); }

/* The game (hod3pc.exe EU, its frame loop at 0x4B30E0-0x4B3427) steps its world once a frame against a fixed 1/60 s
 * and, after a frame over that, keeps the excess as a debt (float at 0x9D4A50) that it pays by not sleeping and by
 * skipping draws (count at 0x936364) until caught up: after a stall on a phone (a load mid-play) the play raced.
 * Capped at three frames' time, a stall is just a pause; slow frames (30-45 fps) still keep the game's speed.
 * (Taking the stall out of QueryPerformanceCounter instead slowed the clock the game's own fades and waits run on:
 * loads grew from 0.6 to 3 s.) */
static void cap_catch_up(void)
{
    extern int hotd3_cap_catch_up;
    if (!hotd3_cap_catch_up) return;
    const float most = 3.0f / 60.0f;
    if (MEMF(0x9D4A50u) > most) MEMF(0x9D4A50u) = most;
}
