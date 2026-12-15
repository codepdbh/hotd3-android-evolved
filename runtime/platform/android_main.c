/*
 * android_main.c - the APK's side: SDL3 window and OpenGL ES 3 context, the frame swap and events, then the lifted
 * game on this same thread (it is the thread that calls Direct3D, so the GL context stays current there).
 *
 * Game files: <app external files>/game (the import puts them there; adb can push them too). Writable: the app's
 * internal files (drive C:, saves). Input: a finger is the mouse (down = shoot: the game's mouse mode), Back = Escape.
 */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dirent.h>
#include <signal.h>
#include <dlfcn.h>
#include <unistd.h>
#include "hotd3_input.h"

static int g_profile;   /* --profile 1: sample_profiler.c */
void hotd3_profile_start(void);
void hotd3_profile_report(void);

int hotd3_main(const char* game, const char* writable);

static SDL_Window* g_win;
static SDL_ThreadID g_sdl_thread;
static int g_keep_aspect;

void hotd3_platform_window_size(int* w, int* h) { SDL_GetWindowSizeInPixels(g_win, w, h); }

void hotd3_platform_viewport(int ww, int wh, int source_w, int source_h, int area[4])
{
    int w = ww, h = wh;
    if (g_keep_aspect && ww * source_h > wh * source_w) w = wh * source_w / source_h;
    else if (g_keep_aspect) h = ww * source_h / source_w;
    area[0] = (ww - w) / 2;
    area[1] = (wh - h) / 2;
    area[2] = w;
    area[3] = h;
}

/* Input goes to the game the way a Windows mouse and keyboard would: win32hle's hle_input_* (the cursor position
 * GetCursorPos reads; WM_LBUTTONDOWN / WM_RBUTTONDOWN / WM_KEYDOWN to the game's window: its window procedure takes
 * clicks and Enter there, sub 0x4B2950) and DirectInput's state (hotd3_input, for play). Everything here runs on the
 * game's thread (pump, from Present); the overlay's buttons only record their state (JNI, Android's UI thread). */
#include "win32hle.h"
#define WM_MOUSEMOVE 0x200u
#define WM_LBUTTONDOWN 0x201u
#define WM_LBUTTONUP 0x202u
#define WM_RBUTTONDOWN 0x204u
#define WM_RBUTTONUP 0x205u

static int g_cursor_x = 320, g_cursor_y = 240;
static float g_pad_x = 320, g_pad_y = 240;   /* the gamepad's sight, unrounded */
static SDL_FingerID g_aim_finger;
static int g_aiming;
static unsigned g_mouse_sources, g_mouse_sent;
static Uint64 g_mouse_release_after[2];
enum { MOUSE_AIM = 1, MOUSE_SECOND_FINGER = 2, MOUSE_RELOAD_BUTTON = 4, MOUSE_PAD_SHOOT = 8, MOUSE_PAD_RELOAD = 16 };
#define BUTTON_MIN_HOLD_MS 100u

void hotd3_platform_cursor(int* x, int* y) { *x = g_cursor_x, *y = g_cursor_y; }

/* a point on the window -> the game's 640 x 480 picture, as Present places it (4:3 with bars, or stretched) */
static void to_game(float fx, float fy, int* gx, int* gy)
{
    int ww = 0, wh = 0, area[4];
    hotd3_platform_window_size(&ww, &wh);
    hotd3_platform_viewport(ww, wh, 640, 480, area);
    if (area[2] <= 0 || area[3] <= 0) { *gx = g_cursor_x; *gy = g_cursor_y; return; }
    float x = (fx * ww - area[0]) * 640.0f / area[2];
    float y = (fy * wh - area[1]) * 480.0f / area[3];
    *gx = (int)(x < 0 ? 0 : x > 639 ? 639 : x);
    *gy = (int)(y < 0 ? 0 : y > 479 ? 479 : y);
}

static void mouse_source(unsigned source, int down)
{
    if (down) {
        g_mouse_sources |= source;
        g_mouse_release_after[!(source & (MOUSE_AIM | MOUSE_PAD_SHOOT))] = SDL_GetTicks() + BUTTON_MIN_HOLD_MS;
    } else {
        g_mouse_sources &= ~source;
    }
}

static void mouse_buttons(void)
{
    Uint64 now = SDL_GetTicks();
    for (int right = 0; right < 2; right++) {
        unsigned bit = 1u << right;
        unsigned sources = right ? MOUSE_SECOND_FINGER | MOUSE_RELOAD_BUTTON | MOUSE_PAD_RELOAD : MOUSE_AIM | MOUSE_PAD_SHOOT;
        int down = (g_mouse_sources & sources) || now < g_mouse_release_after[right];
        if (down == ((g_mouse_sent & bit) != 0)) continue;
        hle_input_mouse(right ? (down ? WM_RBUTTONDOWN : WM_RBUTTONUP) : (down ? WM_LBUTTONDOWN : WM_LBUTTONUP),
                        g_cursor_x, g_cursor_y);
        if (down) {
            hotd3_input_press(bit);
            g_mouse_sent |= bit;
        } else {
            hotd3_input_release(bit);
            g_mouse_sent &= ~bit;
        }
    }
}

/* the aiming finger: the cursor follows it, its touch is the left button (shoot); a second finger: the right button
 * (reload), as in the other Android Evolved ports */
static void finger(const SDL_TouchFingerEvent* f, int down, int up)
{
    if (down && !g_aiming) g_aiming = 1, g_aim_finger = f->fingerID;
    else if (f->fingerID != g_aim_finger) {
        if (down || up) mouse_source(MOUSE_SECOND_FINGER, down);
        return;
    }
    int x, y;
    to_game(f->x, f->y, &x, &y);
    __atomic_add_fetch(&hotd3_input.mouse_dx, x - g_cursor_x, __ATOMIC_ACQ_REL);
    __atomic_add_fetch(&hotd3_input.mouse_dy, y - g_cursor_y, __ATOMIC_ACQ_REL);
    g_cursor_x = x, g_cursor_y = y;
    g_pad_x = (float)x, g_pad_y = (float)y;
    hle_input_mouse(WM_MOUSEMOVE, x, y);
    if (down) mouse_source(MOUSE_AIM, 1);
    if (up) { mouse_source(MOUSE_AIM, 0); g_aiming = 0; }
}

/* The overlay's buttons (GameActivity.java), held while touched: 0 reload, 1 START, 2 pause. JNI runs on Android's
 * UI thread: it only records them; pump() turns the changes into input on the game's thread. */
#include <jni.h>
static unsigned g_button_state, g_buttons_sent;
static Uint64 g_button_release_after[3];
#define BUTTON_MASK 7u
#define BUTTON_PRESS_SHIFT 3
JNIEXPORT void JNICALL Java_com_codepdbh_hotd3evolved_GameActivity_nativeButton(JNIEnv* env, jclass cls, jint which, jboolean down)
{
    (void)env, (void)cls;
    if (which < 0 || which >= 3) return;
    unsigned bit = 1u << which;
    if (down) __atomic_fetch_or(&g_button_state, bit | (bit << BUTTON_PRESS_SHIFT), __ATOMIC_RELEASE);
    else __atomic_fetch_and(&g_button_state, ~bit, __ATOMIC_RELEASE);
}

static void key(uint32_t vk, uint32_t scan, int down)
{
    hle_input_key(down, vk, scan);
    hotd3_input.keys[scan & 0xFF] = down ? 1 : 0;
}

static void buttons(void)
{
    // The guest can read both Win32 messages before its next frame. Hold short taps long enough to see the down state.
    unsigned snapshot = __atomic_fetch_and(&g_button_state, BUTTON_MASK, __ATOMIC_ACQ_REL);
    Uint64 now = SDL_GetTicks();
    if (snapshot & (1u << BUTTON_PRESS_SHIFT)) mouse_source(MOUSE_RELOAD_BUTTON, 1);
    if (!(snapshot & 1)) mouse_source(MOUSE_RELOAD_BUTTON, 0);
    for (int i = 1; i < 3; i++) {
        unsigned bit = 1u << i;
        if (snapshot & (bit << BUTTON_PRESS_SHIFT)) g_button_release_after[i] = now + BUTTON_MIN_HOLD_MS;
        int want = (snapshot & bit) || now < g_button_release_after[i];
        if (want == ((g_buttons_sent & bit) != 0)) continue;
        if (want) g_buttons_sent |= bit;
        else g_buttons_sent &= ~bit;
        switch (i) {
        case 1: key(0x0D, 0x1C, want); key(0x31, 0x02, want); break;    /* START: Enter and 1 */
        case 2: key(0x1B, 0x01, want); break;                         /* pause: Escape */
        }
    }
}

/* A gamepad: the left stick moves the sight (faster the further it leans), A or the right trigger shoots, B, X or the
 * left trigger reloads, START is START and Back / Select pauses. It shares the mouse's buttons with the touch screen. */
#define PAD_DEAD_ZONE 7000
#define PAD_SPEED 900.0f   /* pixels of the 640 x 480 picture per second at full lean */
static SDL_Gamepad* g_pad;
static Uint64 g_pad_last;
static int g_pad_trigger[2];

static void pad_open(SDL_JoystickID id)
{
    if (g_pad) return;
    g_pad = SDL_OpenGamepad(id);
    if (g_pad) fprintf(stderr, "[hotd3] gamepad: %s\n", SDL_GetGamepadName(g_pad));
}

static void pad_button(int button, int down)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: mouse_source(MOUSE_PAD_SHOOT, down); break;
    case SDL_GAMEPAD_BUTTON_EAST: case SDL_GAMEPAD_BUTTON_WEST: case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        mouse_source(MOUSE_PAD_RELOAD, down); break;
    case SDL_GAMEPAD_BUTTON_START: Java_com_codepdbh_hotd3evolved_GameActivity_nativeButton(NULL, NULL, 1, (jboolean)down); break;
    case SDL_GAMEPAD_BUTTON_BACK: Java_com_codepdbh_hotd3evolved_GameActivity_nativeButton(NULL, NULL, 2, (jboolean)down); break;
    default: break;
    }
}

static void pad_axis(int axis, int value)
{
    int which = axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER ? 0 : axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? 1 : -1;
    if (which < 0) return;
    int down = value > 16000;
    if (down == g_pad_trigger[which]) return;
    g_pad_trigger[which] = down;
    mouse_source(which ? MOUSE_PAD_RELOAD : MOUSE_PAD_SHOOT, down);
}

static float pad_lean(Sint16 v)
{
    int a = v < 0 ? -v : v;
    if (a < PAD_DEAD_ZONE) return 0;
    float t = (float)(a - PAD_DEAD_ZONE) / (32767.0f - PAD_DEAD_ZONE);
    t = t > 1 ? 1 : t * t;   /* fine aim near the centre */
    return v < 0 ? -t : t;
}

static void pad_aim(void)
{
    Uint64 now = SDL_GetTicks();
    float dt = g_pad_last ? (float)(now - g_pad_last) / 1000.0f : 0;
    g_pad_last = now;
    if (!g_pad || dt <= 0 || dt > 0.25f) return;
    float lx = pad_lean(SDL_GetGamepadAxis(g_pad, SDL_GAMEPAD_AXIS_LEFTX));
    float ly = pad_lean(SDL_GetGamepadAxis(g_pad, SDL_GAMEPAD_AXIS_LEFTY));
    if (lx == 0 && ly == 0) return;
    if (g_aiming) return;   /* a finger on the screen has the sight */
    g_pad_x += lx * PAD_SPEED * dt, g_pad_y += ly * PAD_SPEED * dt;
    g_pad_x = g_pad_x < 0 ? 0 : g_pad_x > 639 ? 639 : g_pad_x;
    g_pad_y = g_pad_y < 0 ? 0 : g_pad_y > 479 ? 479 : g_pad_y;
    int x = (int)g_pad_x, y = (int)g_pad_y;
    if (x == g_cursor_x && y == g_cursor_y) return;
    __atomic_add_fetch(&hotd3_input.mouse_dx, x - g_cursor_x, __ATOMIC_ACQ_REL);
    __atomic_add_fetch(&hotd3_input.mouse_dy, y - g_cursor_y, __ATOMIC_ACQ_REL);
    g_cursor_x = x, g_cursor_y = y;
    hle_input_mouse(WM_MOUSEMOVE, x, y);
}

static void pump(void)
{
    if (SDL_GetCurrentThreadID() != g_sdl_thread) return;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT: exit(0);
        case SDL_EVENT_FINGER_DOWN: finger(&e.tfinger, 1, 0); break;
        case SDL_EVENT_FINGER_MOTION: finger(&e.tfinger, 0, 0); break;
        case SDL_EVENT_FINGER_UP: case SDL_EVENT_FINGER_CANCELED: finger(&e.tfinger, 0, 1); break;
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP:
            if (e.key.key == SDLK_AC_BACK || e.key.key == SDLK_ESCAPE) key(0x1B, 0x01, e.type == SDL_EVENT_KEY_DOWN);
            break;
        case SDL_EVENT_GAMEPAD_ADDED: pad_open(e.gdevice.which); break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (g_pad && SDL_GetGamepadID(g_pad) == e.gdevice.which) {
                SDL_CloseGamepad(g_pad), g_pad = NULL;
                mouse_source(MOUSE_PAD_SHOOT, 0), mouse_source(MOUSE_PAD_RELOAD, 0);
                g_pad_trigger[0] = g_pad_trigger[1] = 0;
            }
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP:
            if (g_pad && SDL_GetGamepadID(g_pad) == e.gbutton.which) pad_button(e.gbutton.button, e.gbutton.down);
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if (g_pad && SDL_GetGamepadID(g_pad) == e.gaxis.which) pad_axis(e.gaxis.axis, e.gaxis.value);
            break;
        default: break;
        }
    }
    pad_aim();
    buttons();
    mouse_buttons();
}

/* Android's performance hints (API 33+, looked up at run time): each frame tells the system how long it took against
 * the game's 1/60 s, so the CPU's clock rises before frames are lost rather than after. Nothing on older systems. */
#include <dlfcn.h>
#include <time.h>
#include <unistd.h>
typedef void* (*hint_manager_fn)(void);
typedef void* (*hint_session_fn)(void*, const int32_t*, size_t, int64_t);
typedef int (*hint_report_fn)(void*, int64_t);
static int g_hints = 1;   /* --hints 0: none */
static void performance_hint(void)
{
    static int tried;
    static void* session;
    static hint_report_fn report;
    static int64_t last;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int64_t now = (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec;
    if (!tried) {
        tried = 1;
        if (!g_hints) { fprintf(stderr, "[hotd3] performance hints: off\n"); return; }
        void* lib = dlopen("libandroid.so", RTLD_NOW);
        hint_manager_fn manager = lib ? (hint_manager_fn)dlsym(lib, "APerformanceHint_getManager") : NULL;
        hint_session_fn create = lib ? (hint_session_fn)dlsym(lib, "APerformanceHint_createSession") : NULL;
        report = lib ? (hint_report_fn)dlsym(lib, "APerformanceHint_reportActualWorkDuration") : NULL;
        void* m = manager ? manager() : NULL;
        int32_t tid = (int32_t)gettid();
        session = m && create && report ? create(m, &tid, 1, 16666667ll) : NULL;
        fprintf(stderr, "[hotd3] performance hints: %s\n", session ? "on (1/60 s target)" : "not available");
    }
    if (session && last && now - last > 0 && now - last < 1000000000ll) report(session, now - last);
    last = now;
}

void hotd3_platform_swap(void)
{
    SDL_GL_SwapWindow(g_win);
    performance_hint();
    if (g_profile) hotd3_profile_report();
    pump();
}

/* Sound: an SDL3 stream at 48 kHz stereo float, filled by the game's DirectSound buffers (dsound8_hle.c's mixer)
 * as the device asks for more; the mixer moving the play cursors is what keeps CRI ADX's streams in step */
void hotd3_dsound_mix(float* out, int frames, int rate);
#define AUDIO_RATE 48000
static void SDLCALL audio_more(void* user, SDL_AudioStream* stream, int additional, int total)
{
    (void)user, (void)total;
    static float buf[4096 * 2];
    while (additional > 0) {
        int frames = additional / (int)(2 * sizeof(float));
        if (frames > 4096) frames = 4096;
        if (frames <= 0) break;
        memset(buf, 0, (size_t)frames * 2 * sizeof(float));
        hotd3_dsound_mix(buf, frames, AUDIO_RATE);
        for (int i = 0; i < frames * 2; i++) buf[i] = buf[i] > 1.0f ? 1.0f : buf[i] < -1.0f ? -1.0f : buf[i];
        SDL_PutAudioStreamData(stream, buf, frames * 2 * (int)sizeof(float));
        additional -= frames * 2 * (int)sizeof(float);
    }
}

static void start_audio(void)
{
    SDL_AudioSpec spec = {SDL_AUDIO_F32, 2, AUDIO_RATE};
    SDL_AudioStream* s = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, audio_more, NULL);
    if (!s) { fprintf(stderr, "[hotd3] audio: %s\n", SDL_GetError()); return; }
    SDL_ResumeAudioStreamDevice(s);
    fprintf(stderr, "[hotd3] audio: %d Hz stereo\n", AUDIO_RATE);
}

extern int hotd3_language, hotd3_framerate;
int hotd3_render_height = 0;  /* d3d8_backend_gles.c: 0 = automatic, -1 = the screen's own, else 480 / 720 / 1080 */
int hotd3_msaa = 0;          /* samples: 0 = automatic (4), -1 = off */
extern int hle_priority_enabled, hle_read_unlocked, hle_yield_every_mult;
int hotd3_cap_catch_up = 1;   /* host_lite.c, kernel32_ext.c: experiments */
int hotd3_persistent = 1;    /* 0: stream vertices without GL_EXT_buffer_storage (as on drivers without it) */
int hotd3_adaptive = 1;      /* quality steps down by itself unless --height fixes it */

static const char* g_game;        /* --game <folder>: the game's files (the launcher: hotd3androidevolved/ or the private copy) */
static const char* g_gl_driver;   /* --gl-driver <folder>: a custom OpenGL ES driver (LauncherActivity installs it) */

/* A custom driver: every .so in its folder loaded (RTLD_GLOBAL, in whatever order their dependencies allow, since
 * the app's linker namespace does not search that folder), then SDL told which are its EGL and GLES libraries.
 * 0 when it can't be used: the system driver is used instead. */
static int custom_driver(const char* dir)
{
    static char egl[1024], gles[1024];
    char names[32][256], path[1024];
    int n = 0;
    egl[0] = gles[0] = 0;
    DIR* d = opendir(dir);
    if (!d) { fprintf(stderr, "[hotd3] GL driver: cannot open its folder\n"); return 0; }
    for (struct dirent* e; n < 32 && (e = readdir(d));) {
        size_t len = strlen(e->d_name);
        if (len > 3 && len < sizeof names[0] && !strcmp(e->d_name + len - 3, ".so")) strcpy(names[n++], e->d_name);
    }
    closedir(d);
    int loaded[32] = {0}, left = n;
    for (int progress = 1; left && progress;) {
        progress = 0;
        for (int i = 0; i < n; i++) {
            if (loaded[i]) continue;
            snprintf(path, sizeof path, "%s/%s", dir, names[i]);
            if (!dlopen(path, RTLD_NOW | RTLD_GLOBAL)) continue;
            loaded[i] = 1, left--, progress = 1;
            if (!strncmp(names[i], "libEGL", 6)) snprintf(egl, sizeof egl, "%s", path);
            if (!strncmp(names[i], "libGLESv2", 9) || !strncmp(names[i], "libGLESv3", 9)) snprintf(gles, sizeof gles, "%s", path);
        }
    }
    for (int i = 0; i < n; i++) {
        if (loaded[i]) continue;
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        dlopen(path, RTLD_NOW | RTLD_GLOBAL);
        const char* why = dlerror();
        fprintf(stderr, "[hotd3] GL driver: %s does not load: %s\n", names[i], why ? why : "?");
    }
    if (!egl[0] || !gles[0]) {
        fprintf(stderr, "[hotd3] GL driver: no libEGL / libGLESv2 that loads, using the system's\n");
        return 0;
    }
    SDL_SetHint(SDL_HINT_EGL_LIBRARY, egl);
    SDL_SetHint(SDL_HINT_OPENGL_LIBRARY, gles);
    fprintf(stderr, "[hotd3] GL driver: custom, %d of %d libraries loaded\n", n - left, n);
    return 1;
}

static int open_window(void)
{
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
    g_win = SDL_CreateWindow("The House of the Dead III", 0, 0, SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN);
    if (g_win && SDL_GL_CreateContext(g_win)) return 1;
    fprintf(stderr, "[hotd3] window / GL context: %s\n", SDL_GetError());
    if (g_win) SDL_DestroyWindow(g_win);
    g_win = NULL;
    return 0;
}

/* A crash: its signal, address and place written to hotd3.log (the launcher offers to report it), then the
 * handler that was there before (Android's, for the tombstone and the exit reason) */
static struct sigaction g_old_action[32];
static void on_crash(int sig, siginfo_t* info, void* context)
{
    char line[512];
    uintptr_t pc = 0;
#if defined(__aarch64__)
    pc = (uintptr_t)((ucontext_t*)context)->uc_mcontext.pc;
#else
    (void)context;
#endif
    Dl_info where = {0};
    int known = pc && dladdr((void*)pc, &where) && where.dli_fname;
    const char* lib = known ? strrchr(where.dli_fname, '/') : NULL;
    int len = snprintf(line, sizeof line, "[hotd3] crash: signal %d (%s), address %p, pc %s+0x%lx%s%s\n", sig,
                       sig == SIGSEGV ? "SIGSEGV" : sig == SIGBUS ? "SIGBUS" : sig == SIGILL ? "SIGILL"
                       : sig == SIGFPE ? "SIGFPE" : sig == SIGABRT ? "SIGABRT" : "?", info->si_addr,
                       known ? (lib ? lib + 1 : where.dli_fname) : "?", (unsigned long)(known ? pc - (uintptr_t)where.dli_fbase : pc),
                       known && where.dli_sname ? " " : "", known && where.dli_sname ? where.dli_sname : "");
    if (len > 0) write(2, line, (size_t)(len < (int)sizeof line ? len : (int)sizeof line - 1));
    sigaction(sig, &g_old_action[sig], NULL);
    if (info->si_code <= 0) raise(sig);   /* sent (abort): send again; a fault happens again on return */
}

static void catch_crashes(void)
{
    const int sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, &g_old_action[sigs[i]]);
}

int hotd3_gl_load(void* (*proc)(const char*), void* (*current)(void));
static void* gl_proc(const char* name) { return (void*)SDL_GL_GetProcAddress(name); }
static void* gl_current(void) { return (void*)SDL_GL_GetCurrentContext(); }

static void option(const char* name, const char* value, const char** aspect)
{
    if (!strcmp(name, "--gl-driver")) g_gl_driver = value;
    else if (!strcmp(name, "--game")) g_game = value;
    if (!strcmp(name, "--aspect")) *aspect = value;
    else if (!strcmp(name, "--language")) hotd3_language = atoi(value);
    else if (!strcmp(name, "--framerate")) hotd3_framerate = atoi(value);
    else if (!strcmp(name, "--height")) hotd3_render_height = atoi(value), hotd3_adaptive = !hotd3_render_height;
    else if (!strcmp(name, "--msaa")) hotd3_msaa = atoi(value);
    else if (!strcmp(name, "--adaptive")) hotd3_adaptive = atoi(value);
    else if (!strcmp(name, "--persistent")) hotd3_persistent = atoi(value);
    else if (!strcmp(name, "--hints")) g_hints = atoi(value);
    else if (!strcmp(name, "--catchup-cap")) hotd3_cap_catch_up = atoi(value);
    else if (!strcmp(name, "--yield-mult")) hle_yield_every_mult = atoi(value);
    else if (!strcmp(name, "--priority")) hle_priority_enabled = atoi(value);
    else if (!strcmp(name, "--read-unlocked")) hle_read_unlocked = atoi(value);
    else if (!strcmp(name, "--profile")) g_profile = atoi(value);
}

int main(int argc, char** argv)
{
    /* the launcher's choices (LauncherActivity -> GameActivity.getArguments): --aspect 4:3|stretch, --language 0-3 */
    const char* aspect = getenv("HOTD3_ASPECT");
    for (int i = 1; i + 1 < argc; i += 2) option(argv[i], argv[i + 1], &aspect);
    {   /* for testing over adb: more "--name value" pairs in <external files>/extra_args */
        const char* ext = SDL_GetAndroidExternalStoragePath();
        char path[1024], name[64];
        static char values[8][64];   /* kept: --aspect's value is used later */
        int n = 0;
        snprintf(path, sizeof path, "%s/extra_args", ext ? ext : ".");
        FILE* f = fopen(path, "r");
        while (f && n < 8 && fscanf(f, "%63s %63s", name, values[n]) == 2) option(name, values[n], &aspect), n++;
        if (f) fclose(f);
    }
    const char* ext = SDL_GetAndroidExternalStoragePath();
    const char* in = SDL_GetAndroidInternalStoragePath();
    char log[1024];   /* stderr (the runtime's and the game's log) to a file adb can pull and the launcher reports */
    snprintf(log, sizeof log, "%s/hotd3.log", ext ? ext : ".");
    if (freopen(log, "w", stderr)) setvbuf(stderr, NULL, _IOLBF, 0);
    catch_crashes();
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "[hotd3] SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    g_sdl_thread = SDL_GetCurrentThreadID();
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    int custom = g_gl_driver && custom_driver(g_gl_driver);
    int opened = open_window();
    if (!opened && custom) {
        fprintf(stderr, "[hotd3] GL driver: the custom one failed, using the system's\n");
        SDL_ResetHint(SDL_HINT_EGL_LIBRARY);
        SDL_ResetHint(SDL_HINT_OPENGL_LIBRARY);
        SDL_GL_UnloadLibrary();
        custom = 0;
        opened = open_window();
    }
    if (!opened) return 1;
    if (hotd3_gl_load(gl_proc, gl_current)) {
        fprintf(stderr, "[hotd3] GL driver: OpenGL ES 3.0 entry points missing\n");
        return 1;
    }
    {
        const unsigned char* (*get_string)(unsigned) = (const unsigned char* (*)(unsigned))gl_proc("glGetString");
        fprintf(stderr, "[hotd3] GL driver: %s, %s | %s\n", custom ? "custom" : "system",
                (const char*)get_string(0x1F01 /* GL_RENDERER */), (const char*)get_string(0x1F02 /* GL_VERSION */));
    }
    SDL_GL_SetSwapInterval(1);
    g_keep_aspect = aspect && !strcmp(aspect, "4:3");
    char game[1024], writable[1024], probe[1100];
    /* the game folder: the launcher's choice, else the app's private storage (where the import puts it, and run-as
     * can), then its external files folder */
    snprintf(game, sizeof game, "%s", g_game ? g_game : "");
    snprintf(probe, sizeof probe, "%s/exe/hod3pc.exe", game);
    if (!g_game || access(probe, R_OK)) {
        if (g_game) fprintf(stderr, "[hotd3] %s is not readable, looking in the app's own folders\n", probe);
        snprintf(game, sizeof game, "%s/game", in ? in : ".");
        snprintf(probe, sizeof probe, "%s/exe/hod3pc.exe", game);
    }
    if (!SDL_GetPathInfo(probe, NULL)) snprintf(game, sizeof game, "%s/game", ext ? ext : ".");
    snprintf(writable, sizeof writable, "%s/hotd3", in ? in : ".");
    char dump[1024];   /* adb shell touch <this> writes the next frame's draws to the log (d3d8_backend_gles.c) */
    snprintf(dump, sizeof dump, "%s/dump", ext ? ext : ".");
    setenv("HOTD3_DUMP", dump, 0);
    fprintf(stderr, "[hotd3] game files %s, writable %s, aspect %s, language %d\n", game, writable,
            g_keep_aspect ? "4:3" : "stretch", hotd3_language);
    start_audio();
    if (g_profile) hotd3_profile_start();
    hle_set_pump_hook(pump);
    return hotd3_main(game, writable);
}
