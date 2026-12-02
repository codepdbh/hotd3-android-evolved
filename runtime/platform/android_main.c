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
#include "hotd3_input.h"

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
static SDL_FingerID g_aim_finger;
static int g_aiming;
static unsigned g_mouse_sources, g_mouse_sent;
static Uint64 g_mouse_release_after[2];
enum { MOUSE_AIM = 1, MOUSE_SECOND_FINGER = 2, MOUSE_RELOAD_BUTTON = 4 };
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
        g_mouse_release_after[source != MOUSE_AIM] = SDL_GetTicks() + BUTTON_MIN_HOLD_MS;
    } else {
        g_mouse_sources &= ~source;
    }
}

static void mouse_buttons(void)
{
    Uint64 now = SDL_GetTicks();
    for (int right = 0; right < 2; right++) {
        unsigned bit = 1u << right;
        unsigned sources = right ? MOUSE_SECOND_FINGER | MOUSE_RELOAD_BUTTON : MOUSE_AIM;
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
        default: break;
        }
    }
    buttons();
    mouse_buttons();
}

void hotd3_platform_swap(void)
{
    SDL_GL_SwapWindow(g_win);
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

int main(int argc, char** argv)
{
    (void)argc, (void)argv;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "[hotd3] SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    g_sdl_thread = SDL_GetCurrentThreadID();
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
    g_win = SDL_CreateWindow("The House of the Dead III", 0, 0, SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN);
    if (!g_win || !SDL_GL_CreateContext(g_win)) {
        fprintf(stderr, "[hotd3] window / GL context: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    const char* ext = SDL_GetAndroidExternalStoragePath();
    const char* in = SDL_GetAndroidInternalStoragePath();
    const char* aspect = getenv("HOTD3_ASPECT");
    g_keep_aspect = aspect && !strcmp(aspect, "4:3");
    char game[1024], writable[1024], probe[1100];
    /* the game folder: the app's private storage first (where the import puts it, and run-as can), then its
     * external files folder */
    snprintf(game, sizeof game, "%s/game", in ? in : ".");
    snprintf(probe, sizeof probe, "%s/exe/hod3pc.exe", game);
    if (!SDL_GetPathInfo(probe, NULL)) snprintf(game, sizeof game, "%s/game", ext ? ext : ".");
    snprintf(writable, sizeof writable, "%s/hotd3", in ? in : ".");
    char log[1024];   /* stderr (the runtime's and the game's log) to a file adb can pull */
    snprintf(log, sizeof log, "%s/hotd3.log", ext ? ext : ".");
    if (freopen(log, "w", stderr)) setvbuf(stderr, NULL, _IOLBF, 0);
    fprintf(stderr, "[hotd3] game files %s, writable %s\n", game, writable);
    start_audio();
    hle_set_pump_hook(pump);
    return hotd3_main(game, writable);
}
