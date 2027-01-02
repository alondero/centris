#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#else
#define SDL_MAIN_HANDLED 1
#include <SDL.h>
#endif
#include "sound_format.h"
#include "settings.h"

enum { nullCmd = 0, quietCmd = 3, flushCmd = 4, callBackCmd = 13, soundCmd = 80, bufferCmd = 81 };

enum { queueFull = -203, resProblem = -204, badChannel = -205, badFileFormat = -208, channelBusy = -209, channelNotBusy = -211 };
enum { SELECTION_START = 4, SELECTION_END = 8, unitTypeSeconds = 0 };
enum { START_FILE_PLAY = 0x00000008, PAUSE_FILE_PLAY = 0x00040008, STOP_FILE_PLAY = 0x00080008 };
enum { SC_CHANNEL_PAUSED = 14 };
#define COMMAND_QUEUE_LENGTH 128

enum { DBH_CHANNELS = 0, DBH_SAMPLE_SIZE = 2, DBH_COMPRESSION = 4, DBH_RATE = 8, DBH_BUFFERS = 12, DBH_PROC = 20 };
enum { DB_FRAMES = 0, DB_FLAGS = 4, DB_DATA = 16 };
enum { dbBufferReady = 1, dbLastBuffer = 4 };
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
    WaveChunk *chunks;
#endif
    uint8_t *pcm;
    uint32_t pcm_bytes;
    int playing;
    bool from_file, paused;
    uint32_t file_completion, ticks_left;
    uint32_t done_tick;      /* headless or no audio device: tick at which playback ends */
    uint8_t pending[COMMAND_QUEUE_LENGTH][8];
    int npending;
    uint32_t dbl;            /* SndDoubleBufferHeader being played, or 0 */
    int dbl_next;            /* which of its two buffers comes next */
    WaveFormat dbl_format;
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
    WaveFormat format;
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

static int same_format(WaveFormat a, WaveFormat b) {
    return a.rate == b.rate && a.channels == b.channels && a.bits == b.bits;
}

enum { FULL_VOLUME = 100 };
static bool host_unfocused;

static int host_volume(void) {
    if (!setting_is_known("audio.volume")) return FULL_VOLUME;
    return host_unfocused && setting_value("audio.mute_in_background") ? 0 : setting_value("audio.volume");
}

static void apply_host_volume(int unused);

void sound_register_settings(void) {
    settings_register(&(Setting){.key = "audio.volume", .page = SETTINGS_AUDIO, .kind = SETTING_SLIDER, .label = "Volume",
                                 .hint = "On top of the system volume", .fallback = FULL_VOLUME, .most = FULL_VOLUME, .step = 5,
                                 .unit = "%", .changed = apply_host_volume});
    settings_register(&(Setting){.key = "audio.mute_in_background", .page = SETTINGS_AUDIO, .kind = SETTING_TOGGLE,
                                 .label = "Mute in the background", .hint = "Silence while another program is in front",
                                 .changed = apply_host_volume});
}

void sound_host_focus(bool focused) {
    if (host_unfocused == !focused) return;
    host_unfocused = !focused;
    apply_host_volume(0);
}

#ifndef _WIN32
static uint8_t *at_host_volume(const uint8_t *samples, uint32_t bytes, int bits) {
    enum { SILENT_BYTE = 128 };
    uint8_t *out = (uint8_t *)malloc(bytes ? bytes : 1);
    int volume = host_volume();
    if (!out) return NULL;
    if (volume == FULL_VOLUME) {
        memcpy(out, samples, bytes);
    } else if (bits == 8) {
        for (uint32_t i = 0; i < bytes; i++) out[i] = (uint8_t)(SILENT_BYTE + (samples[i] - SILENT_BYTE) * volume / FULL_VOLUME);
    } else {
        for (uint32_t i = 0; i + 1 < bytes; i += 2) {
            int16_t sample;
            memcpy(&sample, samples + i, sizeof sample);
            sample = (int16_t)(sample * volume / FULL_VOLUME);
            memcpy(out + i, &sample, sizeof sample);
        }
    }
    return out;
}

static int queue_at_host_volume(SDL_AudioDeviceID dev, const uint8_t *samples, uint32_t bytes, int bits) {
    uint8_t *out = at_host_volume(samples, bytes, bits);
    int failed = !out || SDL_QueueAudio(dev, out, bytes) != 0;
    free(out);
    return !failed;
}
#endif

static int acquire_wave_device(WaveFormat format) {
    int empty = -1, reusable = -1;
    for (int i = 0; i < MAXWAVEDEV; i++) {
        if (wave_devs[i].inuse) continue;
        if (wave_open(&wave_devs[i]) && same_format(wave_devs[i].format, format)) {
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
    WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, (WORD)format.channels, format.rate, format.rate * frame_bytes(format),
                        (WORD)frame_bytes(format), (WORD)format.bits, 0};
    if (waveOutOpen(&wave_devs[slot].wo, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) return -1;
    DWORD each = (DWORD)(host_volume() * 0xFFFF / FULL_VOLUME);
    waveOutSetVolume(wave_devs[slot].wo, each << 16 | each);
#else
    if (wave_devs[slot].dev) SDL_CloseAudioDevice(wave_devs[slot].dev);
    wave_devs[slot].dev = 0;
    if (!SDL_WasInit(SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return -1;
    SDL_AudioSpec want, got;
    SDL_zero(want);
    want.freq = (int)format.rate;
    want.format = format.bits == 16 ? AUDIO_S16SYS : AUDIO_U8;
    want.channels = (Uint8)format.channels;
    want.samples = 512;
    want.callback = NULL;
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &got, 0);
    if (!dev) return -1;
    SDL_PauseAudioDevice(dev, 0);
    wave_devs[slot].dev = dev;
#endif
    wave_devs[slot].format = format;
    wave_devs[slot].inuse = 1;
    return slot;
}

static Chan *chan_of(uint32_t p) {
    for (int i = 0; i < MAXCHAN; i++)
        if (chans[i].chan == p && p) return &chans[i];
    return NULL;
}

static void apply_host_volume(int unused) {
#ifdef _WIN32
    DWORD each = (DWORD)(host_volume() * 0xFFFF / FULL_VOLUME);
    for (int i = 0; i < MAXWAVEDEV; i++)
        if (wave_open(&wave_devs[i])) waveOutSetVolume(wave_devs[i].wo, each << 16 | each);
#else
    for (int i = 0; i < MAXCHAN; i++) {
        Chan *c = &chans[i];
        if (!c->playing || c->dev < 0 || !c->pcm || !c->pcm_bytes) continue;
        WaveDevice *wd = &wave_devs[c->dev];
        SDL_LockAudioDevice(wd->dev);
        uint32_t left = SDL_GetQueuedAudioSize(wd->dev);
        bool ours = left <= c->pcm_bytes;
        if (ours) SDL_ClearQueuedAudio(wd->dev);
        SDL_UnlockAudioDevice(wd->dev);
        left -= left % frame_bytes(wd->format);
        if (ours) queue_at_host_volume(wd->dev, c->pcm + c->pcm_bytes - left, left, wd->format.bits);
    }
#endif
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
    c->pcm_bytes = 0;
    c->playing = 0;
    c->paused = false;
    c->dbl = 0;
}

#ifdef _WIN32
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
    if (c->paused) return 0;
    if (c->dbl) return 0;
    if (plat_headless || c->dev < 0) return plat_ticks() >= c->done_tick;
#ifdef _WIN32
    if (!c->prepared) return chunks_queued(c) == 0;
    return (c->hdr.dwFlags & WHDR_DONE) != 0;
#else
    return SDL_GetQueuedAudioSize(wave_devs[c->dev].dev) == 0;
#endif
}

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

static void play(Chan *c, const SampledSound *sound) {
    uint32_t rate = sound->format.rate, bytes = sound->frames * frame_bytes(sound->format);
    stop(c);
    c->playing = 1;
    uint32_t duration = (uint32_t)((uint64_t)sound->frames * 60 / rate) + 1;
    c->done_tick = plat_ticks() + duration;
    if (rt_trace_traps) rt_log("sound start samples=%u rate=%u ticks=%u", sound->frames, rate, duration);
    if (plat_headless) return;
    rt_lag("snd acquire before");
    c->dev = acquire_wave_device(sound->format);
    rt_lag("snd acquire dev=%d", c->dev);
    if (c->dev < 0) return;
    c->pcm = sound_host_samples(sound);
    if (!c->pcm) {
        stop(c);
        c->playing = 1;
        return;
    }
#ifdef _WIN32
    memset(&c->hdr, 0, sizeof c->hdr);
    c->hdr.lpData = (LPSTR)c->pcm;
    c->hdr.dwBufferLength = bytes;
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
    c->pcm_bytes = bytes;
    if (!queue_at_host_volume(wd->dev, c->pcm, bytes, wd->format.bits)) {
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

static bool sound_from_resource(uint32_t handle, SampledSound *sound) {
    uint32_t resource = deref(handle), len = mm_handle_size(handle), offset;
    if (!find_sound_header(mem + resource, len, &offset)) {
        rt_warn_once("sndfmt", "unsupported 'snd ' resource layout");
        return false;
    }
    return sound_from_header(resource + offset, resource + len, sound);
}

static void end_file_play(Chan *c) {
    if (!c->from_file) return;
    c->from_file = false;
    if (!c->file_completion) return;
    GuestState *saved = guest_state_save();
    guest_call(c->file_completion, 'V', "L", c->chan);
    guest_state_restore(saved);
}

static void start_buffer(Chan *c, uint32_t header) {
    SampledSound sound;
    if (!header || !sound_from_header(header, 0, &sound)) return;
    play(c, &sound);
    end_file_play(c);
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

static void copy_samples_to_host(uint8_t *out, uint32_t samples, uint32_t bytes, int bits) {
    if (bits == 8) {
        memcpy(out, mem + samples, bytes);
        return;
    }
    for (uint32_t i = 0; i + 1 < bytes; i += 2) {
        uint16_t sample = (uint16_t)RD16(samples + i);
        memcpy(out + i, &sample, sizeof sample);
    }
}

static void dbl_play(Chan *c, uint32_t buf, uint32_t frames) {
    c->dbl_due_us += (uint64_t)frames * 1000000 / c->dbl_format.rate;
    c->done_tick = plat_ticks() + frames * 60 / c->dbl_format.rate + 1;
    if (plat_headless || c->dev < 0 || !frames) return;
    uint32_t samples = (buf + DB_DATA) & ADDR_MASK, frame = frame_bytes(c->dbl_format);
    uint32_t available = (ADDR_MASK + 1 - samples) / frame;
    uint32_t bytes = (frames < available ? frames : available) * frame;
#ifdef _WIN32
    WaveChunk *k = (WaveChunk *)calloc(1, sizeof *k + bytes);
    if (!k) return;
    uint8_t *out = k->data;
#else
    uint8_t *out = (uint8_t *)malloc(bytes);
    if (!out) return;
#endif
    copy_samples_to_host(out, samples, bytes, c->dbl_format.bits);
#ifdef _WIN32
    HWAVEOUT wo = wave_devs[c->dev].wo;
    k->hdr.lpData = (LPSTR)k->data;
    k->hdr.dwBufferLength = bytes;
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
    queue_at_host_volume(wave_devs[c->dev].dev, out, bytes, c->dbl_format.bits);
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
    return queued < c->dbl_format.rate * DBL_QUEUE_MS / 1000 * frame_bytes(c->dbl_format);
}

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
    uint32_t rate = RD16(header + DBH_RATE);
    c->dbl_format = (WaveFormat){rate < 1000 ? 22254 : rate, channels, bits};
    if (rt_trace_traps) rt_log("sound double buffer channels=%d bits=%d rate=%u", channels, bits, c->dbl_format.rate);
    if (!plat_headless) c->dev = acquire_wave_device(c->dbl_format);
    c->dbl = header;
    c->dbl_next = 0;
    c->dbl_due_us = plat_microseconds();
    c->playing = 1;
    end_file_play(c);
    return 0;
}

static uint32_t command_param2(const uint8_t cmd[8]) {
    return ((uint32_t)cmd[4] << 24) | ((uint32_t)cmd[5] << 16) | ((uint32_t)cmd[6] << 8) | cmd[7];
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
        uint32_t chan = c->chan;
        end_file_play(c);
        while (c->chan == chan && c->npending > 0 && finished(c)) {
            uint8_t cmd[8];
            memcpy(cmd, c->pending[0], 8);
            memmove(c->pending[0], c->pending[1], 8 * (c->npending - 1));
            c->npending--;
            int number = (cmd[0] << 8) | cmd[1];
            if (number == callBackCmd) run_callback(c, cmd);
            else if (number == bufferCmd) start_buffer(c, command_param2(cmd));
        }
    }
    in_idle = 0;
}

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
        c->npending = 0;
        end_file_play(c);
        c->chan = 0;
    }
    ret_w(0);
}

static void wait_until_finished(Chan *c) {
    while (!finished(c)) {
        plat_pump(5);
        if (plat_headless) plat_sleep_ms(1);
    }
    stop(c);
}

void t_SndPlay(uint32_t op) {
    (void)op;
    rt_lag("SndPlay begin");
    int async = pop_bool();
    uint32_t snd = pop_l(), ch = pop_l();
    Chan tmp = {.dev = -1}, *c = ch ? chan_of(ch) : &tmp;
    if (!c) { ret_w((uint16_t)-205); return; }
    SampledSound sound;
    if (sound_from_resource(snd, &sound)) {
        play(c, &sound);
        end_file_play(c);
    }
    if (!async || !ch) wait_until_finished(c);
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

static void warn_unsupported_command(int cmd) {
    if (cmd == nullCmd) return;
    char key[24];
    snprintf(key, sizeof key, "sndcmd%d", cmd);
    rt_warn_once(key, "Sound Manager command %d not implemented", cmd);
}

static int enqueue(Chan *c, uint32_t cmdp, int no_wait) {
    uint32_t chan = c->chan;
    while (c->npending == COMMAND_QUEUE_LENGTH) {
        if (no_wait || in_idle) return queueFull;
        plat_pump(5);
        sound_idle();
        if (c->chan != chan) return -205;
    }
    for (int i = 0; i < 8; i++) c->pending[c->npending][i] = (uint8_t)RD8(cmdp + i);
    c->npending++;
    return 0;
}

void t_SndDoCommand(uint32_t op) {
    (void)op;
    int no_wait = pop_bool(), result = 0;
    uint32_t cmdp = pop_l(), ch = pop_l();
    Chan *c = chan_of(ch);
    if (!c) { ret_w((uint16_t)-205); return; }
    int cmd = (int)RD16(cmdp);
    if (rt_trace_traps) rt_log("SndDoCommand cmd=%d param1=%d param2=%08X", cmd, (int16_t)RD16(cmdp + 2), RD32(cmdp + 4));
    if (cmd == quietCmd || cmd == flushCmd) {
        stop(c);
        c->npending = 0;
    } else if (cmd == bufferCmd && !c->npending && finished(c)) {
        start_buffer(c, RD32(cmdp + 4));
    } else if (cmd == callBackCmd || cmd == bufferCmd) {
        result = enqueue(c, cmdp, no_wait);
    } else {
        warn_unsupported_command(cmd);
    }
    ret_w((uint16_t)result);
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
    } else if (cmd == bufferCmd) {
        start_buffer(c, RD32(cmdp + 4));
    } else {
        warn_unsupported_command(cmd);
    }
    ret_w(0);
}

static bool busy(Chan *c) { return !finished(c) || c->npending; }

static uint32_t frame_at(uint32_t fixed_seconds, const SampledSound *sound) {
    uint64_t frame = ((uint64_t)fixed_seconds * sound->format.rate) >> 16;
    return frame < sound->frames ? (uint32_t)frame : sound->frames;
}

static void select_seconds(uint32_t selection, SampledSound *sound) {
    if (!selection || RD32(selection) != unitTypeSeconds) return;
    uint32_t start = frame_at(RD32(selection + SELECTION_START), sound), end = frame_at(RD32(selection + SELECTION_END), sound);
    sound->samples += start * frame_bytes(sound->format);
    sound->frames = end > start ? end - start : 0;
}

static int start_file_play(uint32_t chan, int16_t file, int16_t resource, uint32_t selection, uint32_t completion, int async) {
    Chan tmp = {.dev = -1}, *c = chan ? chan_of(chan) : &tmp;
    if (!c || (async && !chan)) return badChannel;
    if (c->from_file || busy(c)) return channelBusy;
    SampledSound sound;
    uint32_t size = 0, handle = file ? 0 : rsrc_get(FOURCC('s', 'n', 'd', ' '), resource);
    if (!file && !handle) return resProblem;
    uint8_t *contents = file ? file_contents(file, &size) : NULL;
    bool known = file ? contents && sound_from_aiff(contents, size, &sound) : sound_from_resource(handle, &sound);
    if (known) {
        select_seconds(selection, &sound);
        play(c, &sound);
    }
    free(contents);
    if (!known) return badFileFormat;
    if (async) {
        c->from_file = true;
        c->file_completion = completion;
    } else {
        wait_until_finished(c);
    }
    return 0;
}

static int toggle_file_pause(Chan *c) {
    if (!c) return badChannel;
    if (!c->from_file || !c->playing) return channelNotBusy;
    c->paused = !c->paused;
    if (c->paused) c->ticks_left = c->done_tick > plat_ticks() ? c->done_tick - plat_ticks() : 0;
    else c->done_tick = plat_ticks() + c->ticks_left;
    if (c->dev < 0) return 0;
#ifdef _WIN32
    if (c->paused) waveOutPause(wave_devs[c->dev].wo);
    else waveOutRestart(wave_devs[c->dev].wo);
#else
    SDL_PauseAudioDevice(wave_devs[c->dev].dev, c->paused);
#endif
    return 0;
}

static int stop_file_play(Chan *c, int at_once) {
    if (!c) return badChannel;
    if (!c->from_file) return 0;
    if (at_once || c->paused) stop(c);
    else wait_until_finished(c);
    end_file_play(c);
    return 0;
}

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
        st[12] = busy(c); /* scChannelBusy */
        st[SC_CHANNEL_PAUSED] = c->paused;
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
    case START_FILE_PLAY: {
        int async = pop_bool();
        uint32_t completion = pop_l(), selection = pop_l();
        pop_l();
        pop_l();
        int16_t resource = pop_w(), file = pop_w();
        ret_w((uint16_t)start_file_play(pop_l(), file, resource, selection, completion, async));
        break;
    }
    case PAUSE_FILE_PLAY:
        ret_w((uint16_t)toggle_file_pause(chan_of(pop_l())));
        break;
    case STOP_FILE_PLAY: {
        int at_once = pop_bool();
        ret_w((uint16_t)stop_file_play(chan_of(pop_l()), at_once));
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
