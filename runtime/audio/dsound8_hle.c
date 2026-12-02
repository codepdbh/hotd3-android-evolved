/*
 * dsound8_hle.c - DirectSound 8 for the lifted hod3pc.exe (DSOUND.dll ordinal 11, DirectSoundCreate8).
 *
 * Buffers keep their bytes in guest memory (the game and CRI ADX write into what Lock returns). The play cursor of
 * a playing buffer advances in real time at its format's rate, which is what ADX's streaming waits on. Mixing to the
 * phone's speaker goes through hotd3_audio_mix (runtime/audio, SDL3) reading the same buffers; without it, silence.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "win32hle.h"

#define DS_OK 0u
#define DSERR_INVALIDPARAM 0x80070057u
#define E_NOINTERFACE 0x80004002u
#define FIRST(name) do { static int seen; if (!seen) { seen = 1; fprintf(stderr, "[dsound8] %s\n", name); } } while (0)

static uint32_t g_vt_ds, g_vt_buf, g_ds;
/* buffer: [4] ref [8] size [12] data [16] flags [20] playing (1 once, 3 looping) [24] start position
 * [28] rate bytes/s [32..47] WAVEFORMATEX copy [48] volume [52] pan [56] frequency [64] start time ms (64-bit) */
enum { O_REF = 4, O_SIZE = 8, O_DATA = 12, O_FLAGS = 16, O_PLAY = 20, O_START = 24, O_RATE = 28, O_FMT = 32,
       O_VOL = 48, O_PAN = 52, O_FREQ = 56, O_T0 = 64, O_END = 80 };

static uint64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}
static uint64_t t0_of(uint32_t b) { uint64_t t; memcpy(&t, hle_ptr(b + O_T0), 8); return t; }
static void set_t0(uint32_t b, uint64_t t) { memcpy(hle_ptr(b + O_T0), &t, 8); }

/* --- the mixer --------------------------------------------------------------------------------------------------
 * Every secondary buffer is a voice. While a mixer runs (hotd3_dsound_mix, called by the platform's audio stream),
 * it alone moves a playing voice's position, so the play cursor the game (and CRI ADX) reads is what has really been
 * played; without one (the adb test build) the cursor follows the clock (play_position below). */
#include <math.h>
#include <pthread.h>
#define MAX_VOICES 256
static struct { uint32_t buf; double pos; } g_voice[MAX_VOICES];
static int g_nvoice;
static pthread_mutex_t g_mix_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_mixing;   /* a mixer has run: positions are its */

static int voice_of(uint32_t b)
{
    for (int i = 0; i < g_nvoice; i++) if (g_voice[i].buf == b) return i;
    return -1;
}
static void voice_add(uint32_t b)
{
    pthread_mutex_lock(&g_mix_lock);
    if (g_nvoice < MAX_VOICES) g_voice[g_nvoice].buf = b, g_voice[g_nvoice].pos = 0, g_nvoice++;
    pthread_mutex_unlock(&g_mix_lock);
}
static void voice_remove(uint32_t b)
{
    pthread_mutex_lock(&g_mix_lock);
    int i = voice_of(b);
    if (i >= 0) g_voice[i] = g_voice[--g_nvoice];
    pthread_mutex_unlock(&g_mix_lock);
}
static void voice_seek(uint32_t b, uint32_t pos)
{
    pthread_mutex_lock(&g_mix_lock);
    int i = voice_of(b);
    if (i >= 0) g_voice[i].pos = pos;
    pthread_mutex_unlock(&g_mix_lock);
}

static float db_gain(int32_t hundredths) { return hundredths >= 0 ? 1.0f : hundredths <= -10000 ? 0.0f : powf(10.0f, (float)hundredths / 2000.0f); }

/* Mix every playing voice into out (stereo float, frames at rate), adding to what is there. */
void hotd3_dsound_mix(float* out, int frames, int rate)
{
    g_mixing = 1;
    pthread_mutex_lock(&g_mix_lock);
    for (int v = 0; v < g_nvoice; v++) {
        uint32_t b = g_voice[v].buf, size = MEM32(b + O_SIZE), state = MEM32(b + O_PLAY);
        if (!state || !size || !MEM32(b + O_DATA)) continue;
        uint32_t ch = MEM16(b + O_FMT + 2) ? MEM16(b + O_FMT + 2) : 1, bits = MEM16(b + O_FMT + 14), align = MEM16(b + O_FMT + 12);
        if (!align) align = ch * (bits / 8 ? bits / 8 : 1);
        const uint8_t* data = (const uint8_t*)hle_ptr(MEM32(b + O_DATA));
        double step = (double)MEM32(b + O_FREQ) / rate, pos = g_voice[v].pos / align;   /* in frames */
        uint32_t nframes = size / align;
        float gain = db_gain((int32_t)MEM32(b + O_VOL)), pan = (float)(int32_t)MEM32(b + O_PAN);
        float gl = gain * (pan > 0 ? db_gain((int32_t)-pan) : 1.0f), gr = gain * (pan < 0 ? db_gain((int32_t)pan) : 1.0f);
        for (int i = 0; i < frames; i++) {
            uint32_t f = (uint32_t)pos;
            if (f >= nframes) {
                if (state == 3) { pos -= nframes; f = (uint32_t)pos; if (f >= nframes) pos = 0, f = 0; }
                else { MEM32(b + O_PLAY) = 0; pos = 0; break; }   /* a one-shot buffer played out */
            }
            const uint8_t* p = data + (size_t)f * align;
            float l, r;
            if (bits == 16) { l = (int16_t)(p[0] | p[1] << 8) / 32768.0f; r = ch > 1 ? (int16_t)(p[2] | p[3] << 8) / 32768.0f : l; }
            else { l = (p[0] - 128) / 128.0f; r = ch > 1 ? (p[1] - 128) / 128.0f : l; }
            out[2 * i] += l * gl, out[2 * i + 1] += r * gr;
            pos += step;
        }
        g_voice[v].pos = pos * align;
    }
    pthread_mutex_unlock(&g_mix_lock);
}

static uint32_t mixer_position(uint32_t b, int* found)
{
    pthread_mutex_lock(&g_mix_lock);
    int i = voice_of(b);
    uint32_t p = i >= 0 ? (uint32_t)g_voice[i].pos : 0;
    pthread_mutex_unlock(&g_mix_lock);
    *found = i >= 0;
    return p;
}

static uint32_t play_position(uint32_t b)
{
    if (g_mixing && !(MEM32(b + O_FLAGS) & 1u)) {   /* the mixer's position, aligned to a sample frame */
        int found;
        uint32_t p = mixer_position(b, &found), align = MEM16(b + O_FMT + 12) ? MEM16(b + O_FMT + 12) : 1;
        if (found) return MEM32(b + O_SIZE) ? p % MEM32(b + O_SIZE) / align * align : 0;
    }
    uint32_t size = MEM32(b + O_SIZE), state = MEM32(b + O_PLAY), rate = MEM32(b + O_RATE);
    if (!size) return 0;
    if (!state || !rate) return MEM32(b + O_START);
    uint64_t moved = (now_ms() - t0_of(b)) * rate / 1000u, pos = MEM32(b + O_START) + moved;
    if (state == 1 && pos >= size) { MEM32(b + O_PLAY) = 0; MEM32(b + O_START) = 0; return 0; }
    uint32_t align = MEM16(b + O_FMT + 12) ? MEM16(b + O_FMT + 12) : 1;
    return (uint32_t)(pos % size) / align * align;
}

static void com_AddRef(void) { RET(++MEM32(A32(0) + O_REF), 1); }
static void com_Release(void) { uint32_t o = A32(0); RET(MEM32(o + O_REF) ? --MEM32(o + O_REF) : 0, 1); }

/* IDirectSound8 */
static void ds_QueryInterface(void) { uint32_t o = A32(0); if (A32(2)) MEM32(A32(2)) = o; MEM32(o + O_REF)++; RET(DS_OK, 3); }
static void ds_CreateSoundBuffer(void)
{
    FIRST("IDirectSound8::CreateSoundBuffer");
    uint32_t desc = A32(1), out = A32(2);
    if (!desc || !out) RET(DSERR_INVALIDPARAM, 4);
    uint32_t flags = MEM32(desc + 4), bytes = MEM32(desc + 8), wfx = MEM32(desc + 16);
    uint32_t b = hle_com_new(g_vt_buf, O_END);
    MEM32(b + O_REF) = 1, MEM32(b + O_FLAGS) = flags, MEM32(b + O_VOL) = 0;
    if (flags & 1u) bytes = 0;   /* DSBCAPS_PRIMARYBUFFER: no data of its own */
    MEM32(b + O_SIZE) = bytes;
    MEM32(b + O_DATA) = bytes ? hle_va(hle_alloc(bytes)) : 0;
    if (wfx) memcpy(hle_ptr(b + O_FMT), hle_ptr(wfx), 16);
    else MEM16(b + O_FMT) = 1, MEM16(b + O_FMT + 2) = 2, MEM32(b + O_FMT + 4) = 44100, MEM32(b + O_FMT + 8) = 176400, MEM16(b + O_FMT + 12) = 4,
         MEM16(b + O_FMT + 14) = 16;
    MEM32(b + O_RATE) = MEM32(b + O_FMT + 8);
    MEM32(b + O_FREQ) = MEM32(b + O_FMT + 4);
    if (!(flags & 1u)) voice_add(b);   /* (the primary buffer is not mixed: it has no data) */
    MEM32(out) = b;
    RET(DS_OK, 4);
}
static void ds_GetCaps(void) { RET(DS_OK, 2); }
static void ds_DuplicateSoundBuffer(void)
{
    FIRST("IDirectSound8::DuplicateSoundBuffer");
    uint32_t src = A32(1), out = A32(2);
    if (!src || !out) RET(DSERR_INVALIDPARAM, 3);
    uint32_t b = hle_com_new(g_vt_buf, O_END);
    memcpy(hle_ptr(b + 8), hle_ptr(src + 8), O_END - 8);   /* the same data, its own cursor and state */
    MEM32(b + O_REF) = 1, MEM32(b + O_PLAY) = 0, MEM32(b + O_START) = 0;
    voice_add(b);
    MEM32(out) = b;
    RET(DS_OK, 3);
}
static void ds_SetCooperativeLevel(void) { FIRST("IDirectSound8::SetCooperativeLevel"); RET(DS_OK, 3); }
static void ds_Compact(void) { RET(DS_OK, 1); }
static void ds_GetSpeakerConfig(void) { if (A32(1)) MEM32(A32(1)) = 4 /* STEREO */; RET(DS_OK, 2); }
static void ds_SetSpeakerConfig(void) { RET(DS_OK, 2); }
static void ds_Initialize(void) { RET(DS_OK, 2); }
static void ds_VerifyCertification(void) { if (A32(1)) MEM32(A32(1)) = 0; RET(DS_OK, 2); }

/* The 3D interfaces and notifications: accepted and kept for later (positional audio is not mixed yet). Objects of
 * their own, with each method's stdcall argument count right. */
static uint32_t g_vt_listener, g_vt_3dbuf, g_vt_notify;
static void ok1(void) { RET(DS_OK, 1); }
static void ok2(void) { RET(DS_OK, 2); }
static void ok3(void) { RET(DS_OK, 3); }
static void ok4(void) { RET(DS_OK, 4); }
static void ok5(void) { RET(DS_OK, 5); }
static void ok8(void) { RET(DS_OK, 8); }
static void sub_QueryInterface(void) { uint32_t o = A32(0); if (A32(2)) MEM32(A32(2)) = o; MEM32(o + O_REF)++; RET(DS_OK, 3); }
static void get_float_zero(void) { if (A32(1)) MEM32(A32(1)) = 0; RET(DS_OK, 2); }
static void make_sub_vtables(void)
{
    static const win32hle_shim li[] = {
        {"IDirectSound3DListener::QueryInterface", sub_QueryInterface}, {"IDirectSound3DListener::AddRef", com_AddRef},
        {"IDirectSound3DListener::Release", com_Release}, {"IDirectSound3DListener::GetAllParameters", ok2},
        {"IDirectSound3DListener::GetDistanceFactor", get_float_zero}, {"IDirectSound3DListener::GetDopplerFactor", get_float_zero},
        {"IDirectSound3DListener::GetOrientation", ok3}, {"IDirectSound3DListener::GetPosition", ok2},
        {"IDirectSound3DListener::GetRolloffFactor", get_float_zero}, {"IDirectSound3DListener::GetVelocity", ok2},
        {"IDirectSound3DListener::SetAllParameters", ok3}, {"IDirectSound3DListener::SetDistanceFactor", ok3},
        {"IDirectSound3DListener::SetDopplerFactor", ok3}, {"IDirectSound3DListener::SetOrientation", ok8},
        {"IDirectSound3DListener::SetPosition", ok5}, {"IDirectSound3DListener::SetRolloffFactor", ok3},
        {"IDirectSound3DListener::SetVelocity", ok5}, {"IDirectSound3DListener::CommitDeferredSettings", ok1}, {0, 0}};
    static const win32hle_shim b3[] = {
        {"IDirectSound3DBuffer::QueryInterface", sub_QueryInterface}, {"IDirectSound3DBuffer::AddRef", com_AddRef},
        {"IDirectSound3DBuffer::Release", com_Release}, {"IDirectSound3DBuffer::GetAllParameters", ok2},
        {"IDirectSound3DBuffer::GetConeAngles", ok3}, {"IDirectSound3DBuffer::GetConeOrientation", ok2},
        {"IDirectSound3DBuffer::GetConeOutsideVolume", get_float_zero}, {"IDirectSound3DBuffer::GetMaxDistance", get_float_zero},
        {"IDirectSound3DBuffer::GetMinDistance", get_float_zero}, {"IDirectSound3DBuffer::GetMode", get_float_zero},
        {"IDirectSound3DBuffer::GetPosition", ok2}, {"IDirectSound3DBuffer::GetVelocity", ok2},
        {"IDirectSound3DBuffer::SetAllParameters", ok3}, {"IDirectSound3DBuffer::SetConeAngles", ok4},
        {"IDirectSound3DBuffer::SetConeOrientation", ok5}, {"IDirectSound3DBuffer::SetConeOutsideVolume", ok3},
        {"IDirectSound3DBuffer::SetMaxDistance", ok3}, {"IDirectSound3DBuffer::SetMinDistance", ok3},
        {"IDirectSound3DBuffer::SetMode", ok3}, {"IDirectSound3DBuffer::SetPosition", ok5},
        {"IDirectSound3DBuffer::SetVelocity", ok5}, {0, 0}};
    static const win32hle_shim nt[] = {
        {"IDirectSoundNotify::QueryInterface", sub_QueryInterface}, {"IDirectSoundNotify::AddRef", com_AddRef},
        {"IDirectSoundNotify::Release", com_Release}, {"IDirectSoundNotify::SetNotificationPositions", ok3}, {0, 0}};
    g_vt_listener = hle_com_vtable(li);
    g_vt_3dbuf = hle_com_vtable(b3);
    g_vt_notify = hle_com_vtable(nt);
}

/* IDirectSoundBuffer8 */
static void buf_QueryInterface(void)
{
    uint32_t o = A32(0), iid = A32(1), out = A32(2), d1 = iid ? MEM32(iid) : 0;
    /* IDirectSoundBuffer {279AFA85-...}, IDirectSoundBuffer8 {6825A449-...}: this object */
    if (d1 == 0x279AFA85u || d1 == 0x6825A449u) { if (out) MEM32(out) = o; MEM32(o + O_REF)++; RET(DS_OK, 3); }
    /* IDirectSound3DListener {279AFA84}, IDirectSound3DBuffer {279AFA86}, IDirectSoundNotify {B0210783}: their own
     * objects */
    uint32_t vt = d1 == 0x279AFA84u ? g_vt_listener : d1 == 0x279AFA86u ? g_vt_3dbuf : d1 == 0xB0210783u ? g_vt_notify : 0;
    if (vt) {
        uint32_t s = hle_com_new(vt, 16);
        MEM32(s + O_REF) = 1;
        if (out) MEM32(out) = s;
        RET(DS_OK, 3);
    }
    fprintf(stderr, "[dsound8] IDirectSoundBuffer::QueryInterface {%08X-...}: not supported\n", d1);
    if (out) MEM32(out) = 0;
    RET(E_NOINTERFACE, 3);
}
static void buf_Release(void)
{
    uint32_t o = A32(0), n = MEM32(o + O_REF) ? --MEM32(o + O_REF) : 0;
    if (!n) { MEM32(o + O_PLAY) = 0; voice_remove(o); }
    RET(n, 1);
}
static void buf_GetCaps(void)
{
    uint32_t b = A32(0), c = A32(1);
    if (c) MEM32(c + 4) = MEM32(b + O_FLAGS), MEM32(c + 8) = MEM32(b + O_SIZE), MEM32(c + 12) = 0, MEM32(c + 16) = 0;
    RET(DS_OK, 2);
}
static void buf_GetCurrentPosition(void)
{
    uint32_t b = A32(0), pos = play_position(b), size = MEM32(b + O_SIZE);
    if (A32(1)) MEM32(A32(1)) = pos;
    /* the write cursor: ~15 ms ahead of the play cursor, as hardware buffers report */
    if (A32(2)) MEM32(A32(2)) = size ? (pos + MEM32(b + O_RATE) * 15 / 1000) % size : 0;
    RET(DS_OK, 3);
}
static void buf_GetFormat(void)
{
    uint32_t b = A32(0), w = A32(1), n = A32(2);
    if (w && n >= 16) memcpy(hle_ptr(w), hle_ptr(b + O_FMT), 16);
    if (w && n >= 18) MEM16(w + 16) = 0;
    if (A32(3)) MEM32(A32(3)) = 18;
    RET(DS_OK, 4);
}
static void buf_GetVolume(void) { if (A32(1)) MEM32(A32(1)) = MEM32(A32(0) + O_VOL); RET(DS_OK, 2); }
static void buf_GetPan(void) { if (A32(1)) MEM32(A32(1)) = MEM32(A32(0) + O_PAN); RET(DS_OK, 2); }
static void buf_GetFrequency(void) { if (A32(1)) MEM32(A32(1)) = MEM32(A32(0) + O_FREQ); RET(DS_OK, 2); }
static void buf_GetStatus(void)
{
    uint32_t b = A32(0);
    play_position(b);   /* (a one-shot buffer that ran out stops here) */
    uint32_t s = MEM32(b + O_PLAY);
    if (A32(1)) MEM32(A32(1)) = s ? (1u | (s == 3 ? 4u : 0u)) : 0;   /* PLAYING, LOOPING */
    RET(DS_OK, 2);
}
static void buf_Initialize(void) { RET(DS_OK, 3); }
/* Lock(this, offset, bytes, &p1, &n1, &p2, &n2, flags) */
static void buf_Lock(void)
{
    uint32_t b = A32(0), off = A32(1), n = A32(2), p1 = A32(3), n1 = A32(4), p2 = A32(5), n2 = A32(6), fl = A32(7);
    uint32_t size = MEM32(b + O_SIZE), data = MEM32(b + O_DATA);
    if (!size) RET(DSERR_INVALIDPARAM, 8);
    if (fl & 1u) off = play_position(b) + MEM32(b + O_RATE) * 15 / 1000;   /* DSBLOCK_FROMWRITECURSOR */
    if (fl & 2u) n = size;                                                 /* DSBLOCK_ENTIREBUFFER */
    off %= size;
    if (n > size) n = size;
    uint32_t first = off + n <= size ? n : size - off;
    if (p1) MEM32(p1) = data + off;
    if (n1) MEM32(n1) = first;
    if (p2) MEM32(p2) = first < n ? data : 0;
    if (n2) MEM32(n2) = n - first;
    RET(DS_OK, 8);
}
static void buf_Play(void)
{
    FIRST("IDirectSoundBuffer8::Play");
    uint32_t b = A32(0), fl = A32(3);
    if (!MEM32(b + O_PLAY)) set_t0(b, now_ms());
    else MEM32(b + O_START) = play_position(b), set_t0(b, now_ms());
    MEM32(b + O_PLAY) = fl & 1u ? 3 : 1;   /* DSBPLAY_LOOPING */
    RET(DS_OK, 4);
}
static void buf_SetCurrentPosition(void) { uint32_t b = A32(0); MEM32(b + O_START) = MEM32(b + O_SIZE) ? A32(1) % MEM32(b + O_SIZE) : 0; set_t0(b, now_ms()); voice_seek(b, MEM32(b + O_START)); RET(DS_OK, 2); }
static void buf_SetFormat(void) { uint32_t b = A32(0); if (A32(1)) memcpy(hle_ptr(b + O_FMT), hle_ptr(A32(1)), 16); RET(DS_OK, 2); }
static void buf_SetVolume(void) { MEM32(A32(0) + O_VOL) = A32(1); RET(DS_OK, 2); }
static void buf_SetPan(void) { MEM32(A32(0) + O_PAN) = A32(1); RET(DS_OK, 2); }
static void buf_SetFrequency(void)
{
    uint32_t b = A32(0), f = A32(1);
    if (!f) f = MEM32(b + O_FMT + 4);
    MEM32(b + O_START) = play_position(b), set_t0(b, now_ms());
    MEM32(b + O_FREQ) = f;
    MEM32(b + O_RATE) = f * (MEM16(b + O_FMT + 12) ? MEM16(b + O_FMT + 12) : 1);
    RET(DS_OK, 2);
}
static void buf_Stop(void) { uint32_t b = A32(0); MEM32(b + O_START) = play_position(b); MEM32(b + O_PLAY) = 0; RET(DS_OK, 1); }
static void buf_Unlock(void) { RET(DS_OK, 5); }
static void buf_Restore(void) { RET(DS_OK, 1); }
static void buf_SetFX(void) { RET(DS_OK, 4); }
static void buf_AcquireResources(void) { RET(DS_OK, 4); }
static void buf_GetObjectInPath(void) { RET(E_NOINTERFACE, 5); }

static void DirectSoundCreate8(void)
{
    FIRST("DirectSoundCreate8");
    static int ready;
    if (!ready) {
        ready = 1;
        static const win32hle_shim ds[] = {
            {"IDirectSound8::QueryInterface", ds_QueryInterface}, {"IDirectSound8::AddRef", com_AddRef},
            {"IDirectSound8::Release", com_Release}, {"IDirectSound8::CreateSoundBuffer", ds_CreateSoundBuffer},
            {"IDirectSound8::GetCaps", ds_GetCaps}, {"IDirectSound8::DuplicateSoundBuffer", ds_DuplicateSoundBuffer},
            {"IDirectSound8::SetCooperativeLevel", ds_SetCooperativeLevel}, {"IDirectSound8::Compact", ds_Compact},
            {"IDirectSound8::GetSpeakerConfig", ds_GetSpeakerConfig}, {"IDirectSound8::SetSpeakerConfig", ds_SetSpeakerConfig},
            {"IDirectSound8::Initialize", ds_Initialize}, {"IDirectSound8::VerifyCertification", ds_VerifyCertification}, {0, 0}};
        static const win32hle_shim bf[] = {
            {"IDirectSoundBuffer8::QueryInterface", buf_QueryInterface}, {"IDirectSoundBuffer8::AddRef", com_AddRef},
            {"IDirectSoundBuffer8::Release", buf_Release}, {"IDirectSoundBuffer8::GetCaps", buf_GetCaps},
            {"IDirectSoundBuffer8::GetCurrentPosition", buf_GetCurrentPosition}, {"IDirectSoundBuffer8::GetFormat", buf_GetFormat},
            {"IDirectSoundBuffer8::GetVolume", buf_GetVolume}, {"IDirectSoundBuffer8::GetPan", buf_GetPan},
            {"IDirectSoundBuffer8::GetFrequency", buf_GetFrequency}, {"IDirectSoundBuffer8::GetStatus", buf_GetStatus},
            {"IDirectSoundBuffer8::Initialize", buf_Initialize}, {"IDirectSoundBuffer8::Lock", buf_Lock},
            {"IDirectSoundBuffer8::Play", buf_Play}, {"IDirectSoundBuffer8::SetCurrentPosition", buf_SetCurrentPosition},
            {"IDirectSoundBuffer8::SetFormat", buf_SetFormat}, {"IDirectSoundBuffer8::SetVolume", buf_SetVolume},
            {"IDirectSoundBuffer8::SetPan", buf_SetPan}, {"IDirectSoundBuffer8::SetFrequency", buf_SetFrequency},
            {"IDirectSoundBuffer8::Stop", buf_Stop}, {"IDirectSoundBuffer8::Unlock", buf_Unlock},
            {"IDirectSoundBuffer8::Restore", buf_Restore}, {"IDirectSoundBuffer8::SetFX", buf_SetFX},
            {"IDirectSoundBuffer8::AcquireResources", buf_AcquireResources},
            {"IDirectSoundBuffer8::GetObjectInPath", buf_GetObjectInPath}, {0, 0}};
        make_sub_vtables();
        g_vt_ds = hle_com_vtable(ds);
        g_vt_buf = hle_com_vtable(bf);
        g_ds = hle_com_new(g_vt_ds, 16);
        MEM32(g_ds + O_REF) = 1;
    }
    /* (lpcGuidDevice, ppDS8, pUnkOuter) */
    if (A32(1)) MEM32(A32(1)) = g_ds;
    RET(DS_OK, 3);
}

void hotd3_dsound8_register(void)
{
    /* by ordinal, as hod3pc.exe imports it (win32hle names it "dsound.dll#11") */
    static const win32hle_shim mod[] = {{"dsound.dll#11", DirectSoundCreate8}, {"DSOUND.dll#11", DirectSoundCreate8}, {"DirectSoundCreate8", DirectSoundCreate8}, {0, 0}};
    win32hle_register(mod);
}
