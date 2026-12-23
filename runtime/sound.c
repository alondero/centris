/* Sound Manager: sampled 'snd ' playback through waveOut (Windows) or SDL audio (POSIX),
 * with callBackCmd support, and double-buffered playback (SndPlayDoubleBuffer), where the program
 * generates its sound a buffer at a time. */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#else
#define SDL_MAIN_HANDLED 1
#include <SDL.h>
#endif
#include "runtime.h"

enum { nullCmd = 0, quietCmd = 3, flushCmd = 4, callBackCmd = 13, soundCmd = 80, bufferCmd = 81 };

/* SndDoubleBufferHeader and SndDoubleBuffer records */
enum { DBH_CHANNELS = 0, DBH_SAMPLE_SIZE = 2, DBH_COMPRESSION = 4, DBH_RATE = 8, DBH_BUFFERS = 12, DBH_PROC = 20 };
enum { DB_FRAMES = 0, DB_FLAGS = 4, DB_DATA = 16 };
enum { dbBufferReady = 1, dbLastBuffer = 4 };
/* How much double-buffered sound to keep queued on the host. The program refills its buffers when
 * the runtime polls, not at interrupt time, so this has to cover the longest gap between polls. */
#define DBL_QUEUE_MS 100

#ifdef _WIN32
typedef struct WaveChunk {
    WAVEHDR hdr;
    struct WaveChunk *next;
    uint8_t data[];
} WaveChunk;
#endif

typedef struct {
    uint32_t chan;           /* SndChannel pointer in 68k memory */
    uint32_t user_routine;
    int dev;
#ifdef _WIN32
    WAVEHDR hdr;
    int prepared;
    WaveChunk *chunks;       /* double-buffered sound handed to waveOut */
#endif
    uint8_t *pcm;
    int playing;
    uint32_t done_tick;      /* headless or no audio device: tick at which playback ends */
    uint8_t pending[8][8];   /* commands waiting for playback to finish */
    int npending;
    uint32_t dbl;            /* SndDoubleBufferHeader being played, or 0 */
    int dbl_next;            /* which of its two buffers comes next */
    uint32_t dbl_rate;
    uint64_t dbl_due_us;     /* headless or no audio device: when the current buffer ends */
} Chan;

#define MAXCHAN 8
static Chan chans[MAXCHAN];

typedef struct {
#ifdef _WIN32
    HWAVEOUT wo;
#else
    SDL_AudioDeviceID dev;
#endif
    uint32_t rate;
    int inuse;
} WaveDevice;

#define MAXWAVEDEV 8
static WaveDevice wave_devs[MAXWAVEDEV];

static int wave_open(const WaveDevice *wd) {
#ifdef _WIN32
    return wd->wo != NULL;
#else
    return wd->dev != 0;
#endif
}

static int acquire_wave_device(uint32_t rate) {
    int empty = -1, reusable = -1;
    for (int i = 0; i < MAXWAVEDEV; i++) {
        if (wave_devs[i].inuse) continue;
        if (wave_open(&wave_devs[i]) && wave_devs[i].rate == rate) {
            wave_devs[i].inuse = 1;
            return i;
        }
        if (!wave_open(&wave_devs[i]) && empty < 0) empty = i;
        else if (reusable < 0) reusable = i;
    }
    int slot = empty >= 0 ? empty : reusable;
    if (slot < 0) return -1;
#ifdef _WIN32
    if (wave_devs[slot].wo) waveOutClose(wave_devs[slot].wo);
    wave_devs[slot].wo = NULL;
    WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 1, rate, rate, 1, 8, 0};
    if (waveOutOpen(&wave_devs[slot].wo, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) return -1;
#else
    if (wave_devs[slot].dev) SDL_CloseAudioDevice(wave_devs[slot].dev);
    wave_devs[slot].dev = 0;
    if (!SDL_WasInit(SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return -1;
    SDL_AudioSpec want, got;
    SDL_zero(want);
    want.freq = (int)rate;
    want.format = AUDIO_U8;
    want.channels = 1;
    want.samples = 512;
    want.callback = NULL;
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &got, 0);
    if (!dev) return -1;
    SDL_PauseAudioDevice(dev, 0);
    wave_devs[slot].dev = dev;
#endif
    wave_devs[slot].rate = rate;
    wave_devs[slot].inuse = 1;
    return slot;
}

static Chan *chan_of(uint32_t p) {
    for (int i = 0; i < MAXCHAN; i++)
        if (chans[i].chan == p && p) return &chans[i];
    return NULL;
}

static void stop(Chan *c) {
    if (c->dev >= 0) {
        WaveDevice *wd = &wave_devs[c->dev];
#ifdef _WIN32
        waveOutReset(wd->wo);
        if (c->prepared) waveOutUnprepareHeader(wd->wo, &c->hdr, sizeof c->hdr);
        c->prepared = 0;
        while (c->chunks) {
            WaveChunk *k = c->chunks;
            c->chunks = k->next;
            waveOutUnprepareHeader(wd->wo, &k->hdr, sizeof k->hdr);
            free(k);
        }
#else
        SDL_ClearQueuedAudio(wd->dev);
        SDL_CloseAudioDevice(wd->dev);
        wd->dev = 0;
#endif
        wd->inuse = 0;
        c->dev = -1;
    }
    free(c->pcm);
    c->pcm = NULL;
    c->playing = 0;
    c->dbl = 0;
}

#ifdef _WIN32
/* Bytes of double-buffered sound waveOut still has to play; releases the finished ones. */
static uint32_t chunks_queued(Chan *c) {
    uint32_t n = 0;
    for (WaveChunk **at = &c->chunks; *at;) {
        WaveChunk *k = *at;
        if (!(k->hdr.dwFlags & WHDR_DONE)) {
            n += k->hdr.dwBufferLength;
            at = &k->next;
            continue;
        }
        *at = k->next;
        waveOutUnprepareHeader(wave_devs[c->dev].wo, &k->hdr, sizeof k->hdr);
        free(k);
    }
    return n;
}
#endif

static int finished(Chan *c) {
    if (!c->playing) return 1;
    if (c->dbl) return 0;
    if (plat_headless || c->dev < 0) return plat_ticks() >= c->done_tick;
#ifdef _WIN32
    if (!c->prepared) return chunks_queued(c) == 0;
    return (c->hdr.dwFlags & WHDR_DONE) != 0;
#else
    return SDL_GetQueuedAudioSize(wave_devs[c->dev].dev) == 0;
#endif
}

/* Locate the sampled-sound header inside a 'snd ' resource. */
static int find_sound_header(const uint8_t *d, uint32_t len, uint32_t *hdr_off) {
#define B16(o) ((uint32_t)((d[o] << 8) | d[(o) + 1]))
#define B32(o) ((B16(o) << 16) | B16((o) + 2))
    uint32_t p;
    if (len < 6) return 0;
    if (B16(0) == 1) {
        int nmods = (int)B16(2);
        p = 4 + 6 * nmods;
    } else if (B16(0) == 2) {
        p = 4;
    } else {
        return 0;
    }
    int ncmds = (int)B16(p);
    p += 2;
    for (int i = 0; i < ncmds && p + 8 <= len; i++, p += 8) {
        int cmd = (int)(B16(p) & 0x7FFF);
        if (cmd == soundCmd || cmd == bufferCmd) {
            *hdr_off = B32(p + 4);
            return *hdr_off + 22 <= len;
        }
    }
    return 0;
#undef B16
#undef B32
}

static void start(Chan *c, const uint8_t *d, uint32_t len) {
    uint32_t h;
    if (!find_sound_header(d, len, &h)) {
        rt_warn_once("sndfmt", "unsupported 'snd ' resource layout");
        return;
    }
    const uint8_t *sh = d + h;
    uint32_t n = ((uint32_t)sh[4] << 24) | ((uint32_t)sh[5] << 16) | ((uint32_t)sh[6] << 8) | sh[7];
    uint32_t rate = (((uint32_t)sh[8] << 8) | sh[9]);
    int encode = sh[20];
    const uint8_t *samples = sh + 22;
    if (encode != 0) {
        rt_warn_once("sndenc", "unsupported sound encoding %d", encode);
        return;
    }
    if (samples + n > d + len) n = (uint32_t)(d + len - samples);
    if (rate < 1000) rate = 22254;
    stop(c);
    c->playing = 1;
    c->done_tick = plat_ticks() + (n * 60) / rate + 1;
    if (rt_trace_traps) rt_log("sound start samples=%u rate=%u ticks=%u", n, rate, (n * 60) / rate + 1);
    if (plat_headless) return;
    rt_lag("snd acquire before");
    c->dev = acquire_wave_device(rate);
    rt_lag("snd acquire dev=%d", c->dev);
    if (c->dev < 0) return;
    c->pcm = (uint8_t *)malloc(n ? n : 1);
    if (!c->pcm) {
        stop(c);
        c->playing = 1;
        return;
    }
    memcpy(c->pcm, samples, n);
#ifdef _WIN32
    memset(&c->hdr, 0, sizeof c->hdr);
    c->hdr.lpData = (LPSTR)c->pcm;
    c->hdr.dwBufferLength = n;
    rt_lag("snd prepare before");
    if (waveOutPrepareHeader(wave_devs[c->dev].wo, &c->hdr, sizeof c->hdr) != MMSYSERR_NOERROR) {
        stop(c);
        c->playing = 1;
        return;
    }
    c->prepared = 1;
    rt_lag("snd write before");
    waveOutWrite(wave_devs[c->dev].wo, &c->hdr, sizeof c->hdr);
    rt_lag("snd write after");
#else
    WaveDevice *wd = &wave_devs[c->dev];
    if (SDL_QueueAudio(wd->dev, c->pcm, (Uint32)n) != 0) {
        SDL_ClearQueuedAudio(wd->dev);
        SDL_CloseAudioDevice(wd->dev);
        wd->dev = 0;
        wd->inuse = 0;
        c->dev = -1;
        free(c->pcm);
        c->pcm = NULL;
        c->playing = 1;
    }
#endif
}

static void run_callback(Chan *c, const uint8_t cmd[8]) {
    if (!c->user_routine) return;
    static uint32_t cmd_addr;
    if (!cmd_addr) cmd_addr = sys_alloc(8);
    for (int i = 0; i < 8; i++) WR8(cmd_addr + i, cmd[i]);
    GuestState *saved = guest_state_save();
    guest_call(c->user_routine, 'V', "LL", c->chan, cmd_addr);
    guest_state_restore(saved);
}

/* ---- double-buffered playback ---------------------------------------------------------------- */
/* Host devices are opened as 8-bit mono, so other formats are reduced to that. */
static uint8_t dbl_sample(uint32_t frame, int channels, int bytes) {
    int32_t sum = 0;
    for (int i = 0; i < channels; i++)
        sum += bytes == 2 ? ((int16_t)RD16(frame + 2 * i) >> 8) + 128 : (int32_t)RD8(frame + i);
    return (uint8_t)(sum / channels);
}

/* Hand one buffer to the host. */
static void dbl_play(Chan *c, uint32_t buf, uint32_t frames) {
    c->dbl_due_us += (uint64_t)frames * 1000000 / c->dbl_rate;
    c->done_tick = plat_ticks() + frames * 60 / c->dbl_rate + 1;
    if (plat_headless || c->dev < 0 || !frames) return;
    int channels = (int)RD16(c->dbl + DBH_CHANNELS), bytes = RD16(c->dbl + DBH_SAMPLE_SIZE) / 8;
#ifdef _WIN32
    WaveChunk *k = (WaveChunk *)calloc(1, sizeof *k + frames);
    if (!k) return;
    uint8_t *out = k->data;
#else
    uint8_t *out = (uint8_t *)malloc(frames);
    if (!out) return;
#endif
    for (uint32_t i = 0; i < frames; i++)
        out[i] = dbl_sample(buf + DB_DATA + i * (uint32_t)(channels * bytes), channels, bytes);
#ifdef _WIN32
    HWAVEOUT wo = wave_devs[c->dev].wo;
    k->hdr.lpData = (LPSTR)k->data;
    k->hdr.dwBufferLength = frames;
    if (waveOutPrepareHeader(wo, &k->hdr, sizeof k->hdr) != MMSYSERR_NOERROR) {
        free(k);
        return;
    }
    if (waveOutWrite(wo, &k->hdr, sizeof k->hdr) != MMSYSERR_NOERROR) {
        waveOutUnprepareHeader(wo, &k->hdr, sizeof k->hdr);
        free(k);
        return;
    }
    WaveChunk **tail = &c->chunks;
    while (*tail) tail = &(*tail)->next;
    *tail = k;
#else
    SDL_QueueAudio(wave_devs[c->dev].dev, out, (Uint32)frames);
    free(out);
#endif
}

static int dbl_wants_more(Chan *c) {
    if (plat_headless || c->dev < 0) return plat_microseconds() >= c->dbl_due_us;
#ifdef _WIN32
    uint32_t queued = chunks_queued(c);
#else
    uint32_t queued = SDL_GetQueuedAudioSize(wave_devs[c->dev].dev);
#endif
    return queued < c->dbl_rate * DBL_QUEUE_MS / 1000;
}

/* Play each buffer the program has marked ready and ask it for another. */
static void dbl_service(Chan *c) {
    uint32_t chan = c->chan;
    while (c->chan == chan && c->dbl && dbl_wants_more(c)) {
        uint32_t header = c->dbl, buf = RD32(header + DBH_BUFFERS + 4 * (uint32_t)c->dbl_next);
        uint32_t flags = RD32(buf + DB_FLAGS), frames = RD32(buf + DB_FRAMES);
        if (!(flags & dbBufferReady)) {
            c->dbl_due_us = plat_microseconds();
            return;
        }
        dbl_play(c, buf, frames);
        WR32(buf + DB_FLAGS, flags & ~(uint32_t)dbBufferReady);
        if (flags & dbLastBuffer) {
            c->dbl = 0;
            return;
        }
        c->dbl_next ^= 1;
        GuestState *saved = guest_state_save();
        guest_call(RD32(header + DBH_PROC), 'V', "LL", chan, buf);
        guest_state_restore(saved);
        if (!frames) return;
    }
}

static int dbl_start(Chan *c, uint32_t header) {
    int channels = (int)RD16(header + DBH_CHANNELS), bits = (int)RD16(header + DBH_SAMPLE_SIZE);
    if (RD16(header + DBH_COMPRESSION) || channels < 1 || channels > 2 || (bits != 8 && bits != 16))
        return -206; /* badFormat */
    stop(c);
    c->dbl_rate = RD16(header + DBH_RATE);
    if (c->dbl_rate < 1000) c->dbl_rate = 22254;
    if (rt_trace_traps) rt_log("sound double buffer channels=%d bits=%d rate=%u", channels, bits, c->dbl_rate);
    if (!plat_headless) c->dev = acquire_wave_device(c->dbl_rate);
    c->dbl = header;
    c->dbl_next = 0;
    c->dbl_due_us = plat_microseconds();
    c->playing = 1;
    return 0;
}

static int in_idle;

void sound_idle(void) {
    if (in_idle) return;
    in_idle = 1;
    for (int i = 0; i < MAXCHAN; i++) {
        Chan *c = &chans[i];
        if (c->chan && c->dbl) dbl_service(c);
        if (!c->chan || !finished(c)) continue;
        if (c->playing) stop(c);
        while (c->npending > 0 && finished(c)) {
            uint8_t cmd[8];
            memcpy(cmd, c->pending[0], 8);
            memmove(c->pending[0], c->pending[1], 8 * (c->npending - 1));
            c->npending--;
            if (((cmd[0] << 8) | cmd[1]) == callBackCmd) run_callback(c, cmd);
        }
    }
    in_idle = 0;
}

/* ---- traps ---------------------------------------------------------------------------------- */
void t_SndNewChannel(uint32_t op) {
    (void)op;
    uint32_t routine = pop_l();
    pop_l();
    pop_w();
    uint32_t chanp = pop_l();
    Chan *c = NULL;
    for (int i = 0; i < MAXCHAN; i++)
        if (!chans[i].chan) { c = &chans[i]; break; }
    if (!c) { ret_w((uint16_t)-205); return; }
    memset(c, 0, sizeof *c);
    c->dev = -1;
    uint32_t ch = RD32(chanp);
    if (!ch) {
        ch = mm_new_ptr(1060);
        memset(mem + ch, 0, 1060);
        WR32(chanp, ch);
    }
    WR32(ch + 8, routine);
    c->chan = ch;
    c->user_routine = routine;
    ret_w(0);
}

void t_SndDisposeChannel(uint32_t op) {
    (void)op;
    pop_bool();
    uint32_t ch = pop_l();
    Chan *c = chan_of(ch);
    if (c) {
        stop(c);
        c->chan = 0;
    }
    ret_w(0);
}

void t_SndPlay(uint32_t op) {
    (void)op;
    rt_lag("SndPlay begin");
    int async = pop_bool();
    uint32_t snd = pop_l(), ch = pop_l();
    uint32_t len = mm_handle_size(snd);
    const uint8_t *d = mem + deref(snd);
    Chan tmp = {.dev = -1}, *c = ch ? chan_of(ch) : &tmp;
    if (!c) { ret_w((uint16_t)-205); return; }
    start(c, d, len);
    if (!async || !ch) {
        while (!finished(c)) {
            plat_pump(5);
            if (plat_headless) plat_sleep_ms(1);
        }
        stop(c);
    }
    rt_lag("SndPlay end");
    ret_w(0);
}

void t_SndAddModifier(uint32_t op) {
    (void)op;
    pop_l();
    pop_w();
    pop_l();
    pop_l();
    ret_w(0);
}

void t_SndControl(uint32_t op) {
    (void)op;
    pop_l();
    pop_w();
    ret_w(0);
}

void t_SndDoCommand(uint32_t op) {
    (void)op;
    pop_bool();
    uint32_t cmdp = pop_l(), ch = pop_l();
    Chan *c = chan_of(ch);
    if (!c) { ret_w((uint16_t)-205); return; }
    int cmd = (int)RD16(cmdp);
    if (rt_trace_traps) rt_log("SndDoCommand cmd=%d param1=%d param2=%08X", cmd, (int16_t)RD16(cmdp + 2), RD32(cmdp + 4));
    if (cmd == quietCmd || cmd == flushCmd) {
        stop(c);
        c->npending = 0;
    } else if (cmd == callBackCmd && c->npending < 8) {
        for (int i = 0; i < 8; i++) c->pending[c->npending][i] = (uint8_t)RD8(cmdp + i);
        c->npending++;
    }
    ret_w(0);
}

void t_SndDoImmediate(uint32_t op) {
    (void)op;
    uint32_t cmdp = pop_l(), ch = pop_l();
    Chan *c = chan_of(ch);
    if (!c) { ret_w((uint16_t)-205); return; }
    int cmd = (int)RD16(cmdp);
    if (rt_trace_traps) rt_log("SndDoImmediate cmd=%d param1=%d param2=%08X", cmd, (int16_t)RD16(cmdp + 2), RD32(cmdp + 4));
    if (cmd == quietCmd || cmd == flushCmd) {
        stop(c);
        c->npending = 0;
    } else if (cmd == callBackCmd) {
        uint8_t bytes[8];
        for (int i = 0; i < 8; i++) bytes[i] = (uint8_t)RD8(cmdp + i);
        run_callback(c, bytes);
    }
    ret_w(0);
}

/* Trap A800 finds its routine from D0: the low word names the family (8 = Sound Manager, 0x10 =
 * MACE, 0x14 = sound input), the low byte of the high word the routine, and in most interfaces the
 * byte above that the size of the arguments in words. */
void t_SoundDispatch(uint32_t op) {
    (void)op;
    uint32_t selector = D(0) & 0x00FFFFFFu;
    uint32_t arg_words = D(0) >> 24;
    switch (selector) {
    case 0x000C0008: /* SndSoundManagerVersion */
    case 0x00000010: /* MACEVersion */
    case 0x00000014: /* SPBVersion */
        D(0) = SOUND_VERSION;
        ret_l(SOUND_VERSION);
        break;
    case 0x00180008: /* SndGetSysBeepState */
        WR16(pop_l(), 1); /* sysBeepEnable */
        break;
    case 0x001C0008: /* SndSetSysBeepState */
        pop_w();
        ret_w(0);
        break;
    case 0x00100008: { /* SndChannelStatus */
        uint32_t status = pop_l();
        uint32_t len = pop_w();
        Chan *c = chan_of(pop_l());
        if (!c) { ret_w((uint16_t)-205); break; }
        uint8_t st[24] = {0};
        st[12] = (uint8_t)!finished(c); /* scChannelBusy */
        for (uint32_t i = 0; i < len && i < sizeof st; i++) WR8(status + i, st[i]);
        ret_w(0);
        break;
    }
    case 0x00140008: { /* SndManagerStatus */
        uint32_t status = pop_l();
        uint32_t len = pop_w();
        int open = 0;
        for (int i = 0; i < MAXCHAN; i++) open += chans[i].chan != 0;
        uint8_t st[6] = {0, 100, 0, (uint8_t)open, 0, 0}; /* maximum load, channels, current load */
        for (uint32_t i = 0; i < len && i < sizeof st; i++) WR8(status + i, st[i]);
        ret_w(0);
        break;
    }
    case 0x00200008: { /* SndPlayDoubleBuffer */
        uint32_t header = pop_l();
        Chan *c = chan_of(pop_l());
        ret_w((uint16_t)(c ? dbl_start(c, header) : -205));
        break;
    }
    default:
        rt_warn_once("snddispatch", "SoundDispatch selector %08X not implemented", D(0));
        for (uint32_t i = 0; i < arg_words; i++) pop_w();
        if (arg_words && (selector & 0xFFFF) == 8) ret_w((uint16_t)-4); /* unimpErr */
        D(0) = 0;
        break;
    }
}

void t_SysBeep(uint32_t op) { (void)op; pop_w(); plat_beep(); }

void sound_register(void) {
    TB(0xA800, t_SoundDispatch);
    TB(0xA802, t_SndAddModifier);
    TB(0xA806, t_SndControl);
    TB(0xA807, t_SndNewChannel);
    TB(0xA801, t_SndDisposeChannel);
    TB(0xA805, t_SndPlay);
    TB(0xA803, t_SndDoCommand);
    TB(0xA804, t_SndDoImmediate);
    TB(0xA9C8, t_SysBeep);
}
