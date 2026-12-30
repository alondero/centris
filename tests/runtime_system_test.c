#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "runtime.h"
#include "sound_format.h"
#include "display.h"
#include "qd.h"
#include "wm.h"

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)
#define CHECK_EQ(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a != _b) { fprintf(stderr, "FAIL %s:%d: %s = %lld, expected %lld\n", __FILE__, __LINE__, #a, _a, _b); failures++; } \
} while (0)

#define REFILL 0x20000u
#define PLAYED 0x20010u
#define FILE_ENDED 0x20020u
static int refills, module_calls;
static uint32_t refill_channel, module_base;

static void refill(void) {
    uint32_t back = POP32(), buffer = POP32();
    refill_channel = POP32();
    refills++;
    WR32(buffer, 370);
    WR32(buffer + 4, RD32(buffer + 4) | 1u | (refills == 3 ? 4u : 0u));
    cpu.pc = back;
}
static void module_entry(void) {
    module_calls++;
    module_base = rt_module_base;
    cpu.pc = POP32();
}

static int callbacks;
static uint32_t callback_tick, callback_param;
static void (*on_callback)(uint32_t chan);

static void played(void) {
    uint32_t back = POP32(), command = POP32(), chan = POP32();
    callbacks++;
    callback_tick = plat_ticks();
    callback_param = RD32(command + 4);
    if (on_callback) on_callback(chan);
    cpu.pc = back;
}

static int files_ended;
static uint32_t ended_channel;

static void file_ended(void) {
    uint32_t back = POP32();
    ended_channel = POP32();
    files_ended++;
    cpu.pc = back;
}

const FuncEntry rt_functions[] = {{REFILL, refill}, {PLAYED, played}, {FILE_ENDED, file_ended}};
const int rt_function_count = 3;
const ImageBlob rt_blobs[] = {{0, 0, NULL}};
const int rt_blob_count = 0;
const MdefEntry rt_mdefs[] = {{0, 0}};
const int rt_mdef_count = 0;
const DefEntry rt_defs[] = {{0, 0, 0}};
const int rt_def_count = 0;
const uint32_t rt_entry_point = 0;

static const uint8_t module_code[] = {0x70, 0x2A, 0x4E, 0x71, 0x4E, 0x75};
static const FuncEntry module_functions[] = {{0, module_entry}};
static const CodeRange module_ranges[] = {{0, 4}, {8, 2}};
const CodeModule rt_modules[] = {{"test module", 10, module_functions, 1, module_ranges, 2, module_code}};
const int rt_module_count = 1;

#define EMPTY_RSRC_FORK_BYTES \
    0,0,0,16, 0,0,0,16, 0,0,0,0, 0,0,0,30, \
    0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, \
    0,0,0,0, 0,0,0,0, \
    0,28, 0,30, 0xFF, 0xFF
const uint8_t rt_rsrc_fork[] = {EMPTY_RSRC_FORK_BYTES};
const uint8_t rt_rsrc_fork_end[] = {0};
const uint32_t rt_jump_table_offset = 0, rt_jump_table_size = 0;
const uint32_t rt_below_a5 = 0x20000, rt_above_a5 = 0x20000;

const RtGame rt_game = {
    .name = "system test",
    .data_dir = ".",
    .default_save = "save.dat",
    .default_scale = 1,
    .screen_depth = 8,
    .null_event_ms = 50,
};

static uint32_t call_trap(uint32_t op, char ret, const char *sig, ...) {
    uint32_t save = cpu.a[7];
    va_list ap;
    va_start(ap, sig);
    if (ret == 'L') PUSH32(0);
    else if (ret != 'V') PUSH16(0);
    for (int i = 0; sig[i]; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (sig[i] == 'L') PUSH32(v);
        else if (sig[i] == 'B') PUSH16(v ? 0x0100u : 0u);
        else PUSH16(v & 0xFFFFu);
    }
    va_end(ap);
    TRAP(op);
    uint32_t r = 0;
    if (ret == 'L') r = POP32();
    else if (ret == 'W') r = POP16();
    else if (ret == 'B') r = (POP16() >> 8) & 1;
    CHECK_EQ(cpu.a[7], save);
    cpu.a[7] = save;
    return r;
}

static void test_sound_versions_and_status(void) {
    static const uint32_t selectors[] = {0x000C0008, 0x00000010, 0x00000014};
    for (int i = 0; i < 3; i++) {
        D(0) = selectors[i];
        CHECK_EQ(call_trap(0xA800, 'L', "") >> 24, 3);
    }
    uint32_t chanp = mm_new_ptr(4), status = mm_new_ptr(24);
    WR32(chanp, 0);
    CHECK_EQ(call_trap(0xA807, 'W', "LWLL", chanp, 5, 0, 0), 0);
    D(0) = 0x00100008;                                           /* SndChannelStatus, older interfaces */
    CHECK_EQ(call_trap(0xA800, 'W', "LWL", RD32(chanp), 24, status), 0);
    CHECK_EQ(RD8(status + 12), 0);
    D(0) = 0x05100008;                                           /* and with the argument size */
    CHECK_EQ(call_trap(0xA800, 'W', "LWL", RD32(chanp), 24, status), 0);
    D(0) = 0x03140008;                                           /* SndManagerStatus */
    CHECK_EQ(call_trap(0xA800, 'W', "WL", 6, status), 0);
    CHECK_EQ(RD16(status + 2), 1);
    CHECK_EQ(call_trap(0xA801, 'W', "LB", RD32(chanp), 1), 0);
    mm_dispose_ptr(status);
    mm_dispose_ptr(chanp);
}

static void test_double_buffered_sound(void) {
    uint32_t chanp = mm_new_ptr(4), header = mm_new_ptr(24), buffers[2], status = mm_new_ptr(24);
    WR32(chanp, 0);
    CHECK_EQ(call_trap(0xA807, 'W', "LWLL", chanp, 5, 0, 0), 0);
    uint32_t chan = RD32(chanp);
    memset(mem + header, 0, 24);
    WR16(header, 1);                    /* channels */
    WR16(header + 2, 8);                /* bits */
    WR32(header + 8, 22254u << 16);
    WR32(header + 20, REFILL);
    for (int i = 0; i < 2; i++) {
        buffers[i] = mm_new_ptr(16 + 370);
        memset(mem + buffers[i], 0x80, 16 + 370);
        WR32(buffers[i], 370);
        WR32(buffers[i] + 4, 1);
        WR32(header + 12 + 4 * i, buffers[i]);
    }
    refills = 0;
    D(0) = 0x00200008;                  /* SndPlayDoubleBuffer */
    CHECK_EQ(call_trap(0xA800, 'W', "LL", chan, header), 0);
    D(0) = 0x00100008;
    CHECK_EQ(call_trap(0xA800, 'W', "LWL", chan, 24, status), 0);
    CHECK_EQ(RD8(status + 12), 1);
    uint32_t start = plat_ticks();
    while (refills < 4 && plat_ticks() - start < 60) TRAP(0xA9B4);
    CHECK_EQ(refills, 4);
    CHECK_EQ(refill_channel, chan);
    CHECK(plat_ticks() - start <= 8);
    while (plat_ticks() - start < 60) TRAP(0xA9B4);
    CHECK_EQ(refills, 4);
    D(0) = 0x00100008;
    CHECK_EQ(call_trap(0xA800, 'W', "LWL", chan, 24, status), 0);
    CHECK_EQ(RD8(status + 12), 0);
    CHECK_EQ(call_trap(0xA801, 'W', "LB", chan, 1), 0);
    WR16(header + 4, 3);                /* a compressed format */
    D(0) = 0x04200008;
    CHECK((int16_t)call_trap(0xA800, 'W', "LL", chan, header) < 0);
}

enum { flushCmd = 4, quietCmd = 3, callBackCmd = 13, bufferCmd = 81, queueFull = -203, badChannel = -205 };
enum { SAMPLE_RATE = 11127, HALF_SECOND = SAMPLE_RATE / 2, QUEUE_LENGTH = 128 };

static uint32_t command_record(int cmd, uint32_t param) {
    static uint32_t record;
    if (!record) record = mm_new_ptr(8);
    WR16(record, (uint32_t)cmd);
    WR16(record + 2, 0);
    WR32(record + 4, param);
    return record;
}

static int send_command(uint32_t trap, uint32_t chan, int cmd, uint32_t param) {
    uint32_t record = command_record(cmd, param);
    uint32_t result = trap == 0xA803 ? call_trap(trap, 'W', "LLB", chan, record, 1)
                                     : call_trap(trap, 'W', "LL", chan, record);
    return (int16_t)result;
}

static int send_command_waiting_for_room(uint32_t chan, int cmd, uint32_t param) {
    return (int16_t)call_trap(0xA803, 'W', "LLB", chan, command_record(cmd, param), 0);
}

static uint32_t new_channel(void) {
    uint32_t chanp = mm_new_ptr(4);
    WR32(chanp, 0);
    CHECK_EQ(call_trap(0xA807, 'W', "LWLL", chanp, 5, 0, PLAYED), 0);
    uint32_t chan = RD32(chanp);
    mm_dispose_ptr(chanp);
    return chan;
}

static void dispose_channel(uint32_t chan) {
    CHECK_EQ(call_trap(0xA801, 'W', "LB", chan, 1), 0);
}

static int channel_busy(uint32_t chan) {
    static uint32_t status;
    if (!status) status = mm_new_ptr(24);
    D(0) = 0x00100008;
    CHECK_EQ(call_trap(0xA800, 'W', "LWL", chan, 24, status), 0);
    return (int)RD8(status + 12);
}

static void wait_ticks(uint32_t ticks) {
    uint32_t start = plat_ticks();
    while (plat_ticks() - start < ticks) TRAP(0xA9B4);
}

static uint32_t new_sound_header(uint32_t samples, uint32_t length) {
    uint32_t header = mm_new_ptr(22);
    memset(mem + header, 0, 22);
    WR32(header, samples);
    WR32(header + 4, length);
    WR32(header + 8, (uint32_t)SAMPLE_RATE << 16);
    WR8(header + 21, 60);
    return header;
}

static void test_buffer_commands_play_in_order(void) {
    uint32_t samples = mm_new_ptr(HALF_SECOND);
    memset(mem + samples, 0x80, HALF_SECOND);
    uint32_t header = new_sound_header(samples, HALF_SECOND);
    uint32_t chan = new_channel(), start = plat_ticks();
    CHECK_EQ(send_command(0xA803, chan, bufferCmd, header), 0);
    CHECK_EQ(channel_busy(chan), 1);
    CHECK_EQ(send_command(0xA803, chan, bufferCmd, header), 0);
    callbacks = 0;
    CHECK_EQ(send_command(0xA803, chan, callBackCmd, 0xC0DE), 0);
    wait_ticks(40);
    CHECK_EQ(channel_busy(chan), 1);
    CHECK_EQ(callbacks, 0);
    wait_ticks(40);
    CHECK_EQ(callbacks, 1);
    CHECK_EQ(callback_param, 0xC0DE);
    CHECK(callback_tick - start >= 58 && callback_tick - start <= 66);
    CHECK_EQ(channel_busy(chan), 0);

    static const int stopping[] = {quietCmd, flushCmd};
    for (int i = 0; i < 2; i++) {
        CHECK_EQ(send_command(0xA804, chan, bufferCmd, header), 0);
        CHECK_EQ(send_command(0xA803, chan, bufferCmd, header), 0);
        CHECK_EQ(channel_busy(chan), 1);
        CHECK_EQ(send_command(0xA804, chan, stopping[i], 0), 0);
        CHECK_EQ(channel_busy(chan), 0);
    }

    CHECK_EQ(send_command(0xA803, chan, bufferCmd, 0), 0);
    CHECK_EQ(channel_busy(chan), 0);
    CHECK_EQ(send_command(0xA804, chan, bufferCmd, 0), 0);
    CHECK_EQ(channel_busy(chan), 0);
    dispose_channel(chan);
}

static uint32_t channel_with_full_queue(void) {
    uint32_t samples = mm_new_ptr(HALF_SECOND), chan = new_channel();
    memset(mem + samples, 0x80, HALF_SECOND);
    CHECK_EQ(send_command(0xA803, chan, bufferCmd, new_sound_header(samples, HALF_SECOND)), 0);
    for (int i = 0; i < QUEUE_LENGTH; i++)
        CHECK_EQ(send_command(0xA803, chan, callBackCmd, 0), 0);
    callbacks = 0;
    return chan;
}

static void test_full_command_queue(void) {
    uint32_t start = plat_ticks(), chan = channel_with_full_queue();
    CHECK_EQ(send_command(0xA803, chan, callBackCmd, 0), queueFull);
    CHECK_EQ(callbacks, 0);
    CHECK_EQ(send_command_waiting_for_room(chan, callBackCmd, 0xC0DE), 0);
    CHECK(plat_ticks() - start >= 29 && plat_ticks() - start <= 33);
    CHECK_EQ(callbacks, QUEUE_LENGTH);
    wait_ticks(2);
    CHECK_EQ(callbacks, QUEUE_LENGTH + 1);
    CHECK_EQ(callback_param, 0xC0DE);
    dispose_channel(chan);

    chan = channel_with_full_queue();
    on_callback = dispose_channel;
    CHECK_EQ(send_command_waiting_for_room(chan, callBackCmd, 0), badChannel);
    on_callback = NULL;
    CHECK_EQ(callbacks, 1);
}

static uint32_t replacement;

static void replace_channel(uint32_t chan) {
    on_callback = NULL;
    dispose_channel(chan);
    replacement = new_channel();
    CHECK_EQ(send_command(0xA803, replacement, callBackCmd, 0), 0);
}

static void test_callback_replaces_its_channel(void) {
    uint32_t chan = new_channel();
    CHECK_EQ(send_command(0xA803, chan, callBackCmd, 0), 0);
    callbacks = 0;
    on_callback = replace_channel;
    sound_idle();
    CHECK_EQ(callbacks, 1);
    sound_idle();
    CHECK_EQ(callbacks, 2);
    dispose_channel(replacement);
}

enum { AUDIBLE_LENGTH = 1000 };

static void fill_samples(uint32_t samples, uint8_t first) {
    for (int i = 0; i < AUDIBLE_LENGTH; i++) WR8(samples + i, (uint32_t)(first + i % 100));
}

static void play_audibly(int samples_follow_header) {
    uint32_t header = mm_new_ptr(22 + AUDIBLE_LENGTH), elsewhere = mm_new_ptr(AUDIBLE_LENGTH);
    memset(mem + header, 0, 22);
    WR32(header, samples_follow_header ? 0 : elsewhere);
    WR32(header + 4, AUDIBLE_LENGTH);
    WR32(header + 8, (uint32_t)SAMPLE_RATE << 16);
    fill_samples(header + 22, 1);
    fill_samples(elsewhere, 151);
    uint32_t chan = new_channel();
    plat_headless = false;
    CHECK_EQ(send_command(0xA803, chan, bufferCmd, header), 0);
    for (int waited = 0; channel_busy(chan) && waited < 5000; waited += 5) plat_sleep_ms(5);
    CHECK_EQ(channel_busy(chan), 0);
    dispose_channel(chan);
    plat_headless = true;
}

enum { TUNE_FRAMES = 1000, TUNE_RATE = 22050, resProblem = -204, badFileFormat = -208, channelBusy = -209, channelNotBusy = -211 };

static uint32_t tune_sample(int frame, int channel) { return (uint32_t)((channel ? 0x90 : 0x10) << 8 | frame % 251); }

static void put16(FILE *f, uint32_t v) { fputc((int)(v >> 8 & 0xFF), f); fputc((int)(v & 0xFF), f); }
static void put32(FILE *f, uint32_t v) { put16(f, v >> 16); put16(f, v & 0xFFFF); }

static void write_tune(uint32_t compression, int channels, int bits, int frames) {
    FILE *f = fopen("Tune", "wb");
    CHECK(f != NULL);
    if (!f) return;
    uint32_t bytes = (uint32_t)(frames * channels * bits / 8), describing = compression ? 24 : 18;
    put32(f, FOURCC('F', 'O', 'R', 'M'));
    put32(f, 4 + 8 + describing + 8 + 8 + 2 + bytes);
    put32(f, compression ? FOURCC('A', 'I', 'F', 'C') : FOURCC('A', 'I', 'F', 'F'));
    put32(f, FOURCC('C', 'O', 'M', 'M'));
    put32(f, describing);
    put16(f, (uint32_t)channels);
    put32(f, (uint32_t)frames);
    put16(f, (uint32_t)bits);
    put16(f, 16383 + 14);
    put32(f, (uint32_t)TUNE_RATE << 17);
    put32(f, 0);
    if (compression) { put32(f, compression); put16(f, 0); }
    put32(f, FOURCC('S', 'S', 'N', 'D'));
    put32(f, 8 + 2 + bytes);
    put32(f, 2);
    put32(f, 0);
    put16(f, 0xDEAD);
    for (int frame = 0; frame < frames; frame++)
        for (int channel = 0; channel < channels; channel++) {
            uint32_t sample = tune_sample(frame, channel);
            if (bits == 8) fputc((int)((sample & 0xFF) ^ 0x80), f);
            else if (compression == FOURCC('s', 'o', 'w', 't')) { fputc((int)(sample & 0xFF), f); fputc((int)(sample >> 8), f); }
            else put16(f, sample);
        }
    fclose(f);
}

static int16_t open_tune(void) {
    uint32_t pb = mm_new_ptr(128), name = mm_new_ptr(8);
    memset(mem + pb, 0, 128);
    c_to_pstr("Tune", name);
    WR32(pb + 18, name);
    WR8(pb + 27, 1);
    cpu.a[0] = pb;
    TRAP(0xA000);
    CHECK_EQ((int16_t)RD16(pb + 16), 0);
    return (int16_t)RD16(pb + 24);
}

static void close_tune(int16_t file) {
    uint32_t pb = mm_new_ptr(128);
    memset(mem + pb, 0, 128);
    WR16(pb + 24, (uint16_t)file);
    cpu.a[0] = pb;
    TRAP(0xA001);
}

static int start_file(uint32_t chan, int16_t file, int resource, uint32_t selection, int async) {
    D(0) = 0x0D000008;
    return (int16_t)call_trap(0xA800, 'W', "LWWLLLLB", chan, (uint32_t)file, (uint32_t)resource, 20480, 0, selection, FILE_ENDED, async);
}

static int pause_file(uint32_t chan) {
    D(0) = 0x02040008;
    return (int16_t)call_trap(0xA800, 'W', "L", chan);
}

static int stop_file(uint32_t chan, int at_once) {
    D(0) = 0x03080008;
    return (int16_t)call_trap(0xA800, 'W', "LB", chan, at_once);
}

static int channel_paused(uint32_t chan) {
    uint32_t status = mm_new_ptr(24);
    D(0) = 0x00100008;
    CHECK_EQ(call_trap(0xA800, 'W', "LWL", chan, 24, status), 0);
    int paused = (int)RD8(status + 14);
    mm_dispose_ptr(status);
    return paused;
}

static uint32_t buffer_command(uint32_t frames) {
    uint32_t header = mm_new_ptr(22 + frames), command = mm_new_ptr(8);
    memset(mem + header, 0, 22);
    memset(mem + header + 22, 0x80, frames);
    WR32(header + 4, frames);
    WR32(header + 8, (uint32_t)TUNE_RATE << 16);
    WR16(command, 81);
    WR16(command + 2, 0);
    WR32(command + 4, header);
    return command;
}

static void test_files_and_buffers_share_a_channel(void) {
    write_tune(0, 1, 16, TUNE_RATE);
    int16_t file = open_tune();
    uint32_t chan = new_channel(), command = buffer_command(TUNE_RATE / 2);
    files_ended = 0;
    CHECK_EQ(call_trap(0xA803, 'W', "LLB", chan, command, 0), 0);
    CHECK_EQ(start_file(chan, file, 0, 0, 1), channelBusy);
    wait_ticks(40);
    CHECK_EQ(channel_busy(chan), 0);

    CHECK_EQ(start_file(chan, file, 0, 0, 1), 0);
    CHECK_EQ(channel_paused(chan), 0);
    CHECK_EQ(pause_file(chan), 0);
    CHECK_EQ(channel_paused(chan), 1);
    CHECK_EQ(pause_file(chan), 0);
    CHECK_EQ(channel_paused(chan), 0);

    CHECK_EQ(call_trap(0xA804, 'W', "LL", chan, command), 0);
    CHECK_EQ(files_ended, 1);
    CHECK_EQ(channel_busy(chan), 1);
    CHECK_EQ(pause_file(chan), channelNotBusy);
    wait_ticks(40);
    CHECK_EQ(files_ended, 1);
    CHECK_EQ(channel_busy(chan), 0);
    dispose_channel(chan);
    close_tune(file);
}

static void test_sound_files_play_from_disk(void) {
    write_tune(0, 2, 16, TUNE_RATE / 2);
    int16_t file = open_tune();
    uint32_t chan = new_channel(), start = plat_ticks();
    files_ended = 0;
    CHECK_EQ(pause_file(chan), channelNotBusy);
    CHECK_EQ(stop_file(chan, 1), 0);
    CHECK_EQ(files_ended, 0);
    CHECK_EQ(start_file(chan, file, 0, 0, 1), 0);
    CHECK_EQ(channel_busy(chan), 1);
    CHECK_EQ(start_file(chan, file, 0, 0, 1), channelBusy);
    while (!files_ended && plat_ticks() - start < 100) TRAP(0xA9B4);
    CHECK(plat_ticks() - start >= 29 && plat_ticks() - start <= 33);
    CHECK_EQ(files_ended, 1);
    CHECK_EQ(ended_channel, chan);
    CHECK_EQ(channel_busy(chan), 0);

    CHECK_EQ(start_file(chan, file, 0, 0, 1), 0);
    wait_ticks(10);
    CHECK_EQ(pause_file(chan), 0);
    wait_ticks(60);
    CHECK_EQ(files_ended, 1);
    CHECK_EQ(channel_busy(chan), 1);
    CHECK_EQ(pause_file(chan), 0);
    wait_ticks(10);
    CHECK_EQ(files_ended, 1);
    wait_ticks(20);
    CHECK_EQ(files_ended, 2);

    CHECK_EQ(start_file(chan, file, 0, 0, 1), 0);
    CHECK_EQ(stop_file(chan, 1), 0);
    CHECK_EQ(files_ended, 3);
    CHECK_EQ(channel_busy(chan), 0);
    start = plat_ticks();
    CHECK_EQ(start_file(chan, file, 0, 0, 1), 0);
    CHECK_EQ(stop_file(chan, 0), 0);
    CHECK_EQ(files_ended, 4);
    CHECK(plat_ticks() - start >= 29);

    uint32_t selection = mm_new_ptr(12);
    WR32(selection, 0);
    WR32(selection + 4, 0x4000);
    WR32(selection + 8, 0x6000);
    start = plat_ticks();
    CHECK_EQ(start_file(0, file, 0, selection, 0), 0);
    CHECK(plat_ticks() - start >= 7 && plat_ticks() - start <= 10);
    CHECK_EQ(files_ended, 4);

    CHECK_EQ(start_file(0, file, 0, 0, 1), badChannel);
    CHECK_EQ(start_file(chan, 0, 12345, 0, 1), resProblem);
    CHECK_EQ(start_file(chan, file, 0, 0, 1), 0);
    dispose_channel(chan);
    CHECK_EQ(files_ended, 5);
    close_tune(file);

    write_tune(FOURCC('M', 'A', 'C', '3'), 1, 8, 100);
    file = open_tune();
    CHECK_EQ(start_file(0, file, 0, 0, 0), badFileFormat);
    close_tune(file);
}

static void test_sample_sizes(void) {
    enum { DATA = 64, extSH = 0xFF, TWELVE_BITS = 12 };
    static const uint8_t twelve_bit_file[] = {
        'F', 'O', 'R', 'M', 0, 0, 0, 50, 'A', 'I', 'F', 'F',
        'C', 'O', 'M', 'M', 0, 0, 0, 18, 0, 1, 0, 0, 0, 2, 0, TWELVE_BITS, 0x40, 0x0D, 0xAC, 0x44, 0, 0, 0, 0, 0, 0,
        'S', 'S', 'N', 'D', 0, 0, 0, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x30, 0xFE, 0xD0,
    };
    SampledSound sound;
    CHECK(sound_from_aiff(twelve_bit_file, sizeof twelve_bit_file, &sound));
    CHECK_EQ(sound.frames, 2);
    uint8_t *samples = sound_host_samples(&sound);
    CHECK_EQ(((int16_t *)samples)[0], 0x1230);
    CHECK_EQ(((int16_t *)samples)[1], -0x0130);
    free(samples);

    uint32_t header = mm_new_ptr(DATA + 16);
    memset(mem + header, 0, DATA + 16);
    WR32(header + 4, 1);
    WR32(header + 8, (uint32_t)TUNE_RATE << 16);
    WR8(header + 20, extSH);
    WR32(header + 22, 4);
    for (uint32_t bits = 1; bits <= 32; bits++) {
        WR16(header + 48, bits);
        CHECK_EQ(sound_from_header(header, 0, &sound), bits == 8 || bits == 16);
    }
    mm_dispose_ptr(header);
}

static void play_file_audibly(const char *compression, int channels, int bits) {
    write_tune(strlen(compression) == 4 ? FOURCC(compression[0], compression[1], compression[2], compression[3]) : 0, channels, bits,
               TUNE_FRAMES);
    int16_t file = open_tune();
    plat_headless = false;
    CHECK_EQ(start_file(0, file, 0, 0, 0), 0);
    plat_headless = true;
    close_tune(file);
}

static void play_extended_header_audibly(int channels, int bits) {
    enum { DATA = 64, extSH = 0xFF };
    uint32_t bytes = (uint32_t)bits / 8, header = mm_new_ptr(DATA + TUNE_FRAMES * (uint32_t)channels * bytes), at = header + DATA;
    memset(mem + header, 0, DATA);
    WR32(header + 4, (uint32_t)channels);
    WR32(header + 8, (uint32_t)TUNE_RATE << 16);
    WR8(header + 20, extSH);
    WR32(header + 22, TUNE_FRAMES);
    WR16(header + 48, (uint32_t)bits);
    for (int frame = 0; frame < TUNE_FRAMES; frame++)
        for (int channel = 0; channel < channels; channel++, at += bytes) {
            if (bytes == 2) WR16(at, tune_sample(frame, channel));
            else WR8(at, tune_sample(frame, channel) & 0xFF);
        }
    uint32_t chan = new_channel();
    plat_headless = false;
    CHECK_EQ(send_command(0xA803, chan, bufferCmd, header), 0);
    for (int waited = 0; channel_busy(chan) && waited < 5000; waited += 5) plat_sleep_ms(5);
    CHECK_EQ(channel_busy(chan), 0);
    dispose_channel(chan);
    plat_headless = true;
}

enum { DOUBLE_BUFFER_FRAMES = 500, DOUBLE_BUFFER_RATE = 22050, LAST_BUFFER_READY = 5 };

static uint32_t distinct_sample(int buffer, int frame, int channel) {
    return (uint32_t)(((channel ? 0x90 : 0x10) + buffer) << 8 | frame % 251);
}

static void play_double_buffer_audibly(int channels, int bits) {
    uint32_t header = mm_new_ptr(24), bytes = (uint32_t)bits / 8;
    memset(mem + header, 0, 24);
    WR16(header, (uint32_t)channels);
    WR16(header + 2, (uint32_t)bits);
    WR32(header + 8, (uint32_t)DOUBLE_BUFFER_RATE << 16);
    WR32(header + 20, REFILL);
    for (int i = 0; i < 2; i++) {
        uint32_t buffer = mm_new_ptr(16 + DOUBLE_BUFFER_FRAMES * (uint32_t)channels * bytes), at = buffer + 16;
        WR32(buffer, DOUBLE_BUFFER_FRAMES);
        WR32(buffer + 4, i ? LAST_BUFFER_READY : 1);
        WR32(header + 12 + 4 * i, buffer);
        for (int frame = 0; frame < DOUBLE_BUFFER_FRAMES; frame++)
            for (int channel = 0; channel < channels; channel++, at += bytes) {
                uint32_t sample = distinct_sample(i, frame, channel);
                if (bytes == 2) WR16(at, sample);
                else WR8(at, sample & 0xFF);
            }
    }
    uint32_t chan = new_channel();
    plat_headless = false;
    D(0) = 0x00200008;
    CHECK_EQ(call_trap(0xA800, 'W', "LL", chan, header), 0);
    for (int waited = 0; channel_busy(chan) && waited < 5000; waited += 5) {
        sound_idle();
        plat_sleep_ms(5);
    }
    CHECK_EQ(channel_busy(chan), 0);
    dispose_channel(chan);
    plat_headless = true;
}

static void test_sound_low_memory(void) {
    uint32_t base = RD32(0x266);
    CHECK(base >= LAYOUT_HEAP_START || base > 0x1000);
    uint16_t mask = (uint16_t)RD16(LM_SysEvtMask);
    for (int i = 0; i < 370; i++) WR16(base + 2 * i, 0x8000);
    CHECK_EQ(RD16(LM_SysEvtMask), mask);
    CHECK(RD8(0x260) != 0);
}

static void test_posted_event_is_rewritten_in_place(void) {
    uint32_t ev = mm_new_ptr(16);
    uint32_t save = cpu.a[7];
    A(0) = 12;                          /* app1Evt */
    D(0) = 0x1234;
    TRAP(0xA12F);
    CHECK_EQ(D(0), 0);
    uint32_t element = A(0);
    CHECK(element != 0);
    WR16(element + 16, 77);             /* evtQWhere */
    WR16(element + 18, 99);
    cpu.a[7] = save;
    CHECK_EQ(call_trap(0xA970, 'B', "WL", 0xFFFF, ev), 1);
    CHECK_EQ(RD16(ev), 12);
    CHECK_EQ(RD32(ev + 2), 0x1234);
    CHECK_EQ(RD16(ev + 10), 77);
    CHECK_EQ(RD16(ev + 12), 99);
    uint16_t mask = (uint16_t)RD16(LM_SysEvtMask);
    WR16(LM_SysEvtMask, 0);
    A(0) = 12;
    TRAP(0xA12F);
    CHECK_EQ(D(0), 1);                  /* evtNotEnb */
    WR16(LM_SysEvtMask, mask);
    cpu.a[7] = save;

    call_trap(0xA860, 'B', "WLLL", 0, ev, 0, 0);
    uint64_t start = plat_microseconds();
    for (int i = 0; i < 10; i++) CHECK_EQ(call_trap(0xA860, 'B', "WLLL", 0, ev, 0, 0), 0);
    CHECK(plat_microseconds() - start >= 450000);
    CHECK(plat_microseconds() - start < 700000);
    mm_dispose_ptr(ev);
}

static void test_loaded_module(void) {
    uint32_t block = mm_new_ptr(64);
    memset(mem + block, 0, 64);
    memcpy(mem + block + 6, module_code, 4);
    memcpy(mem + block + 14, module_code + 4, 2);
    WR32(block + 10, 0xDEADBEEF);
    uint32_t save = cpu.a[7];
    PUSH32(0x1234);
    rt_call(block + 6);
    CHECK_EQ(module_calls, 1);
    CHECK_EQ(module_base, block + 6);
    CHECK_EQ(cpu.a[7], save);
    CHECK(rt_lookup(block + 8) == NULL);
    WR8(block + 15, 0);
    CHECK(rt_lookup(block + 6) == NULL);
    cpu.a[7] = save;
    mm_dispose_ptr(block);
}

static void test_addressing_mode(void) {
    D(0) = 1;
    TRAP(0xA05D);
    CHECK_EQ(D(0) & 0xFF, 0);
    CHECK_EQ(rt_addr_mask, ADDR_MASK_32);
    D(0) = 0;
    TRAP(0xA05D);
    CHECK_EQ(D(0) & 0xFF, 1);
    CHECK_EQ(rt_addr_mask, ADDR_MASK_24);
}

static void test_explicit_palette_entries(void) {
    Rect bounds = display_bounds();
    uint32_t win = wm_new_window(0, bounds, "explicit", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    CHECK(win != 0);
    qd_set_port(win);
    uint32_t pal = call_trap(0xAA91, 'L', "WLWW", 40, 0, 0x000A, 0);     /* pmTolerant + pmExplicit */
    uint32_t c = mm_new_ptr(8), usage = mm_new_ptr(4);
    WR16(c, 0x1200); WR16(c + 2, 0x3400); WR16(c + 4, 0x5600);
    call_trap(0xAA9C, 'V', "LWL", pal, 37, c);
    call_trap(0xAA95, 'V', "LLB", win, pal, 1);
    call_trap(0xAA94, 'V', "L", win);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 37), 0x123456);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 0), 0xFFFFFF);
    CHECK_EQ(qd_raw_to_rgb(8, qd_display_ctab(), 255), 0x000000);

    call_trap(0xAA9E, 'V', "LWWW", pal, 5, 4, (uint32_t)-1);
    call_trap(0xAA9D, 'V', "LWLL", pal, 5, usage, usage + 2);
    CHECK_EQ(RD16(usage), 4);
    CHECK_EQ(RD16(usage + 2), 0);

    uint32_t spec = mm_new_ptr(8);
    qd_set_port(win);
    call_trap(0xAA14, 'V', "L", c);
    D(0) = 0x040D;
    call_trap(0xAAA2, 'V', "L", spec);
    WR16(c, 0);
    call_trap(0xAA14, 'V', "L", c);
    D(0) = 0x040F;
    call_trap(0xAAA2, 'V', "L", spec);
    call_trap(0xAA19, 'V', "L", c);
    CHECK_EQ(RD16(c) >> 8, 0x12);
    call_trap(0xAA93, 'V', "L", pal);
    wm_dispose(win, 1);
}

static void test_script_line_layout(void) {
    static const char text[] = "one two three  ";
    uint32_t t = mm_new_ptr(32), width = mm_new_ptr(4), offset = mm_new_ptr(4);
    uint32_t win = wm_new_window(0, display_bounds(), "text", 1, 0, 0xFFFFFFFFu, 0, 0, 1);
    qd_set_port(win);
    memcpy(mem + t, text, sizeof text);
    D(0) = 0;
    CHECK_EQ(call_trap(0xA8B5, 'L', "LLL", t, 15, 0x84080028), 13);     /* VisibleLength */
    int one_two = (int16_t)call_trap(0xA886, 'W', "LWW", t, 0, 7);
    WR32(width, (uint32_t)(one_two + 3) << 16);
    WR32(offset, 1);
    uint32_t save = cpu.a[7];
    PUSH16(0);                                                  /* StyledLineBreak: a byte result */
    PUSH32(t); PUSH32(15); PUSH32(0); PUSH32(15); PUSH32(0); PUSH32(width); PUSH32(offset);
    PUSH32(0x821CFFFE);
    TRAP(0xA8B5);
    CHECK_EQ(RD8(A(7)), 0);                                     /* smBreakWord */
    CHECK_EQ(cpu.a[7], save - 2);
    cpu.a[7] = save;
    CHECK_EQ(RD32(offset), 8);
    wm_dispose(win, 1);
}

static void test_printing_is_cancelled(void) {
    uint32_t record = mm_new_handle(120);
    memset(mem + RD32(record), 0, 120);
    call_trap(0xA8FD, 'V', "LL", record, 0x20040480);           /* PrintDefault */
    CHECK_EQ(RD16(RD32(record)), 3);
    CHECK(RD16(RD32(record) + 12) > 0);
    CHECK_EQ(call_trap(0xA8FD, 'B', "LL", record, 0x32040488), 0);      /* PrJobDialog */
    mm_dispose_handle(record);
}

#define TYPE FOURCC('T', 'e', 's', 't')
static void test_own_resources(int second) {
    uint32_t h = call_trap(0xA9A0, 'L', "LW", TYPE, 128);
    if (second) {
        CHECK(h != 0);
        if (h) CHECK_EQ(RD32(RD32(h)), 0xCAFEF00D);
        call_trap(0xA9AD, 'V', "L", h);
        CHECK(call_trap(0xA9A0, 'L', "LW", TYPE, 128) == 0);
        return;
    }
    CHECK(h == 0);
    h = mm_new_handle(4);
    WR32(RD32(h), 0x12345678);
    uint32_t name = mm_new_ptr(2);
    WR8(name, 0);
    call_trap(0xA9AB, 'V', "LLWL", h, TYPE, 128, name);
    WR32(RD32(h), 0xCAFEF00D);
    call_trap(0xA9AA, 'V', "L", h);
    call_trap(0xA9B0, 'V', "L", h);
    CHECK_EQ(RD16(LM_ResErr), 0);
}

int main(int argc, char **argv) {
    int second = argc > 1 && !strcmp(argv[1], "second");
    rt_init(true, 1, NULL);
    call_trap(0xA86E, 'V', "L", mm_new_ptr(512) + 256);
    int follow = argc > 1 && !strcmp(argv[1], "play-following-samples");
    int elsewhere = argc > 1 && !strcmp(argv[1], "play-samples-elsewhere");
    if (follow || elsewhere) play_audibly(follow);
    else if (argc > 3 && !strcmp(argv[1], "play-double-buffer")) play_double_buffer_audibly(atoi(argv[2]), atoi(argv[3]));
    else if (argc > 4 && !strcmp(argv[1], "play-file")) play_file_audibly(argv[2], atoi(argv[3]), atoi(argv[4]));
    else if (argc > 3 && !strcmp(argv[1], "play-extended-header")) play_extended_header_audibly(atoi(argv[2]), atoi(argv[3]));
    else test_own_resources(second);
    if (argc == 1) {
        test_sound_versions_and_status();
        test_double_buffered_sound();
        test_buffer_commands_play_in_order();
        test_full_command_queue();
        test_callback_replaces_its_channel();
        test_sound_files_play_from_disk();
    test_files_and_buffers_share_a_channel();
    test_sample_sizes();
        test_sound_low_memory();
        test_posted_event_is_rewritten_in_place();
        test_loaded_module();
        test_addressing_mode();
        test_explicit_palette_entries();
        test_script_line_layout();
        test_printing_is_cancelled();
    }
    if (failures)
        fprintf(stderr, "system tests: %d failure(s)\n", failures);
    else
        printf("system tests: ok\n");
    return failures ? 1 : 0;
}
