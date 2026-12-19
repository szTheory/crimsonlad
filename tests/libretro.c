/* SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "diagnostic.h"
#include "libretro.h"
#include "shr-witness.h"
#include "witness-cart.h"

#include <assert.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Every control in this file is an assert, including the side effects inside
   some of them. A release build that defines NDEBUG would silently remove
   both the checks and those calls, so refuse to compile. */
#ifdef NDEBUG
#error "The libretro controls are assertions; build without NDEBUG."
#endif

static bool analog_left;
static unsigned video_frames;
static unsigned input_polls;
static size_t audio_frames;
static size_t nonzero_frames;
static uint32_t locator;
static uint32_t left_cell;
static uint32_t right_cell;

/* The per-frame audio stream the host acknowledges, bounded by two runs. */
enum { STREAM_CAPACITY = 4096 };
static uint32_t stream_hash[STREAM_CAPACITY];
static uint32_t reference_stream[STREAM_CAPACITY];
static size_t stream_count;
static size_t reference_count;
static size_t nonzero_stream_frames;
static unsigned audio_batch_calls;
static bool stream_recording;
static uint8_t diagnostic_rom[CL_DIAGNOSTIC_SIZE];

typedef enum {
    AUDIO_FULL,          /* Acknowledge every frame. */
    AUDIO_PARTIAL,       /* Acknowledge at most 7 frames per call. */
    AUDIO_ZERO_FIRST,    /* Refuse the first batch. */
    AUDIO_ZERO_AFTER,    /* Acknowledge one 7-frame batch, refuse once, then accept. */
    AUDIO_OVERRETURN,    /* After a partial batch, return a wrapping count once. */
    AUDIO_REPLAY_RECORD, /* Record one frame twice (failing control). */
    AUDIO_DROP_RECORD    /* Acknowledge one frame without recording it. */
} audio_mode;

static audio_mode host_audio_mode = AUDIO_FULL;
/* Zero-after stages: 0 = no call yet, 1 = one 7-frame batch accepted,
   2 = next call refused, 3 = accept normally. */
static unsigned audio_zero_stage;
/* Over-return stages: 0 = no call yet, 1 = partial batch accepted,
   2 = wrapping count returned, 3 = accept normally. */
static unsigned audio_overreturn_stage;

/* The ten RetroPad controls the diagnostic draws, in its cell order. */
enum { CONTROL_COUNT = 10 };
static const unsigned control_ids[CONTROL_COUNT] = {
    RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN,
    RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT,
    RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_B,
    RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_R,
    RETRO_DEVICE_ID_JOYPAD_SELECT, RETRO_DEVICE_ID_JOYPAD_START
};
static const struct { unsigned x, y; } control_at[CONTROL_COUNT] = {
    {60, 120}, {60, 168}, {8, 152}, {136, 152}, {236, 160},
    {256, 160}, {276, 160}, {296, 160}, {316, 160}, {336, 160}
};
static bool control_active[CONTROL_COUNT];
static uint32_t control_pixels[CONTROL_COUNT];
/* The previous callback's snapshot: a host that samples one call late sees
   this and misses the press. */
static uint32_t previous_control_pixels[CONTROL_COUNT];
static uint32_t shr_marker[4];
static uint32_t witness_cells[CL_WITNESS_CELLS];
static uint32_t witness_image[384u * 224u];
static unsigned stop_messages;
static char last_stop[128];
/* The core's requests to show a message, and what the frontend answers. */
static unsigned messages_shown;
static char last_message[sizeof(last_stop)];
static unsigned last_message_frames;
static bool messages_refused;

/* The slow-host control: a bounded spin in the witness video callback makes a
   run measurably slower without changing what it does. */
static bool slow_host;
static volatile uint32_t slow_sink;
/* The last margin run's core CPU seconds per guest second. Printed, never gated. */
static double last_cpu_ratio;

#define AVERAGE_KEY "crimsonlad_frame_average"

/* What the frontend answers when the core reads its option. */
static bool option_supported;
static const char *option_value;
static bool option_updated;
static unsigned option_registrations;

/* Count the core's guest stop messages and keep the last one. */
static void host_log(enum retro_log_level level, const char *format, ...)
{
    char line[sizeof(last_stop)];
    va_list arguments;
    va_start(arguments, format);
    const int length = vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    assert(level <= RETRO_LOG_ERROR && length >= 0 && (size_t)length < sizeof(line));
    if (strstr(line, " at PC=") != NULL) {
        /* Copy only the initialized prefix and its NUL, not the whole buffer. */
        memcpy(last_stop, line, (size_t)length + 1u);
        ++stop_messages;
    }
}

static bool host_environment(unsigned command, void *data)
{
    if (command == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT)
        return *(const enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888;
    if (command == RETRO_ENVIRONMENT_GET_LOG_INTERFACE) {
        ((struct retro_log_callback *)data)->log = host_log;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_VARIABLES) {
        const struct retro_variable *variables = data;
        assert(strcmp(variables[0].key, AVERAGE_KEY) == 0);
        assert(strcmp(variables[0].value, "Average displayed buffers; enabled|disabled") == 0);
        assert(variables[1].key == NULL && variables[1].value == NULL);
        ++option_registrations;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_VARIABLE) {
        struct retro_variable *variable = data;
        assert(strcmp(variable->key, AVERAGE_KEY) == 0);
        if (!option_supported)
            return false;
        variable->value = option_value;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE) {
        *(bool *)data = option_updated;
        option_updated = false;
        return true;
    }
    if (command == RETRO_ENVIRONMENT_SET_MESSAGE) {
        const struct retro_message *message = data;
        const int length = snprintf(last_message, sizeof(last_message), "%s", message->msg);
        assert(length >= 0 && (size_t)length < sizeof(last_message));
        last_message_frames = message->frames;
        ++messages_shown;
        return !messages_refused;
    }
    return command == RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS;
}

static uint32_t pixel(const uint8_t *image, size_t pitch, unsigned x, unsigned y)
{
    uint32_t result;
    memcpy(&result, image + pitch * y + sizeof(result) * x, sizeof(result));
    return result;
}

static void host_video(const void *data, unsigned width, unsigned height, size_t pitch)
{
    assert(data != NULL && width == 384 && height == 224 && pitch == 384 * sizeof(uint32_t));
    memcpy(previous_control_pixels, control_pixels, sizeof(control_pixels));
    locator = pixel(data, pitch, 64, 48);
    left_cell = pixel(data, pitch, 60, 120);
    right_cell = pixel(data, pitch, 190, 144);
    for (unsigned i = 0; i < CONTROL_COUNT; ++i)
        control_pixels[i] = pixel(data, pitch, control_at[i].x, control_at[i].y);
    ++video_frames;
}

static void load_diagnostic(void)
{
    retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    retro_set_video_refresh(host_video);
    const struct retro_game_info game = { .data = diagnostic_rom, .size = sizeof(diagnostic_rom) };
    assert(retro_load_game(&game));
    stop_messages = 0;
    messages_shown = 0;
    stream_recording = false;
}

static void host_shr_video(const void *data, unsigned width, unsigned height, size_t pitch)
{
    assert(data != NULL && width == 384 && height == 224 && pitch == 384 * sizeof(uint32_t));
    for (unsigned i = 0; i < sizeof(shr_marker) / sizeof(shr_marker[0]); ++i)
        shr_marker[i] = pixel(data, pitch, CL_SHR_MARKER_X, CL_SHR_MARKER_Y + i);
    ++video_frames;
}

static void host_witness_video(const void *data, unsigned width, unsigned height, size_t pitch)
{
    assert(data != NULL && width == 384 && height == 224 && pitch == 384 * sizeof(uint32_t));
    for (unsigned i = 0; i < CL_WITNESS_CELLS; ++i)
        witness_cells[i] = pixel(data, pitch, CL_WITNESS_CELL_X(i) + 2, CL_WITNESS_CELL_Y + 2);
    memcpy(witness_image, data, sizeof(witness_image));
    if (slow_host) {
        for (unsigned i = 0; i < 5000000u; ++i)
            slow_sink += i;
    }
    ++video_frames;
}

static uint32_t frame_signature(int left, int right)
{
    return ((uint32_t)(uint16_t)left << 16) | (uint32_t)(uint16_t)right;
}

static void reset_stream(void)
{
    stream_count = 0;
    nonzero_stream_frames = 0;
    audio_batch_calls = 0;
    audio_zero_stage = 0;
    audio_overreturn_stage = 0;
    stream_recording = true;
}

static void stop_stream(void) { stream_recording = false; }

static size_t host_audio(const int16_t *samples, size_t frames)
{
    assert(samples != NULL && frames != 0);
    audio_frames += frames;
    size_t accepted = frames;
    size_t returned = frames;
    if (host_audio_mode == AUDIO_PARTIAL)
        accepted = frames < 7u ? frames : 7u;
    if (host_audio_mode == AUDIO_ZERO_FIRST)
        accepted = 0;
    /* Zero-after: accept one 7-frame batch, refuse the next call, then accept
       normally so that a replay of the refused remainder on the following run
       shifts the recorded window and fails the continuation comparison. */
    if (host_audio_mode == AUDIO_ZERO_AFTER) {
        if (audio_zero_stage == 0) {
            accepted = frames < 7u ? frames : 7u;
            returned = accepted;
            audio_zero_stage = 1;
        } else if (audio_zero_stage == 1) {
            accepted = 0;
            returned = 0;
            audio_zero_stage = 2;
        }
    }
    /* Over-return: accept a 7-frame partial batch, then return a count that
       wraps an unchecked accepted += count to zero. An unguarded adapter then
       re-offers the whole batch; a guarded one stops on the oversized count. */
    if (host_audio_mode == AUDIO_OVERRETURN) {
        if (audio_overreturn_stage == 0) {
            accepted = frames < 7u ? frames : 7u;
            returned = accepted;
            audio_overreturn_stage = 1;
        } else if (audio_overreturn_stage == 1) {
            accepted = 0;
            returned = SIZE_MAX - 7u + 1u;
            audio_overreturn_stage = 2;
        }
    }
    for (size_t frame = 0; frame < accepted; ++frame) {
        const int left = samples[frame * 2u];
        const int right = samples[frame * 2u + 1u];
        assert(left * 8 == right * 15);
        nonzero_frames += left != 0;
        if (!stream_recording)
            continue;
        if (host_audio_mode == AUDIO_DROP_RECORD && frame == 0)
            continue;
        nonzero_stream_frames += left != 0;
        assert(stream_count < STREAM_CAPACITY);
        stream_hash[stream_count++] = frame_signature(left, right);
        if (host_audio_mode == AUDIO_REPLAY_RECORD && frame == 0) {
            assert(stream_count < STREAM_CAPACITY);
            stream_hash[stream_count++] = frame_signature(left, right);
        }
    }
    ++audio_batch_calls;
    if (host_audio_mode == AUDIO_ZERO_FIRST)
        return 0;
    if (host_audio_mode == AUDIO_ZERO_AFTER)
        return returned;
    if (host_audio_mode == AUDIO_OVERRETURN)
        return returned;
    return accepted;
}

static void host_poll(void) { ++input_polls; }

static int control_dead = -1;

static int16_t host_input(unsigned port, unsigned device, unsigned index, unsigned id)
{
    assert(port == 0);
    if (device == RETRO_DEVICE_JOYPAD) {
        for (unsigned i = 0; i < CONTROL_COUNT; ++i)
            if (id == control_ids[i] && control_active[i] && control_dead != (int)i)
                return 1;
        return 0;
    }
    if (device == RETRO_DEVICE_ANALOG && index == RETRO_DEVICE_INDEX_ANALOG_RIGHT &&
        id == RETRO_DEVICE_ID_ANALOG_X && analog_left)
        return -20000;
    return 0;
}

static void run_pair(void)
{
    retro_run();
    retro_run();
}

/* Hold each control and require its own indicator to light and every other
   one to stay idle, then require the indicator to return. A host that drops
   one control must make this fail. */
static bool controls_respond(void)
{
    for (unsigned i = 0; i < CONTROL_COUNT; ++i) {
        control_active[i] = true;
        run_pair();
        const bool lit = control_pixels[i] == 0xff2020;
        bool others_idle = true;
        for (unsigned j = 0; j < CONTROL_COUNT; ++j)
            if (j != i && control_pixels[j] != 0x580000)
                others_idle = false;
        control_active[i] = false;
        run_pair();
        const bool idle = control_pixels[i] == 0x580000;
        if (!lit || !others_idle || !idle)
            return false;
    }
    return true;
}

static void load_witness(cl_witness_kind kind, cl_witness_variant variant)
{
    uint8_t rom[CL_WITNESS_SIZE];
    assert(cl_make_witness(rom, kind, variant));
    const struct retro_game_info game = { .data = rom, .size = sizeof(rom) };
    retro_set_video_refresh(host_witness_video);
    assert(retro_load_game(&game));
    stop_messages = 0;
    messages_shown = 0;
}

typedef struct {
    unsigned lit;   /* Non-black pixels in the whole picture. */
    uint32_t color; /* Their one colour. */
    unsigned slots; /* The cell slots that hold any of them. */
} picture;

/* Run one frame and look at every pixel. Anything lit outside the row of cell
 * slots at y, or in a second colour, fails. */
static picture run_cells(unsigned y)
{
    retro_run();
    picture result = {0};
    for (unsigned i = 0; i < 384u * 224u; ++i) {
        const uint32_t color = witness_image[i];
        if (color == 0)
            continue;
        assert(result.lit == 0 || color == result.color);
        result.color = color;
        ++result.lit;
        const unsigned x = i % 384u - CL_WITNESS_MOVING_X(0);
        const unsigned pitch = CL_WITNESS_MOVING_X(1) - CL_WITNESS_MOVING_X(0);
        assert(i % 384u >= CL_WITNESS_MOVING_X(0) && x % pitch < CL_WITNESS_CELL_SIZE);
        assert(x / pitch < CL_WITNESS_MOVING_SLOTS);
        assert(i / 384u >= y && i / 384u < y + CL_WITNESS_CELL_SIZE);
        result.slots |= 1u << (x / pitch);
    }
    return result;
}

/* The slots one step further along. */
static unsigned next_slots(unsigned slots)
{
    return ((slots << 1) | (slots >> (CL_WITNESS_MOVING_SLOTS - 1u))) &
           ((1u << CL_WITNESS_MOVING_SLOTS) - 1u);
}

/* Run an authored cartridge long enough for every bounded guest wait, then
 * return the result cells of its last picture. */
static void run_witness(cl_witness_kind kind, cl_witness_variant variant,
                        unsigned frames, uint32_t cells[static CL_WITNESS_CELLS])
{
    uint8_t rom[CL_WITNESS_SIZE];
    assert(cl_make_witness(rom, kind, variant));
    const struct retro_game_info game = { .data = rom, .size = sizeof(rom) };
    retro_set_video_refresh(host_witness_video);
    assert(retro_load_game(&game));
    const unsigned first = video_frames;
    static uint32_t first_image[384u * 224u];
    stop_messages = 0;
    for (unsigned i = 0; i < frames; ++i) {
        retro_run();
        if (i == 0)
            memcpy(first_image, witness_image, sizeof(first_image));
    }
    assert(video_frames == first + frames);
    /* A stopped guest keeps the picture it had when it stopped. */
    if (stop_messages != 0)
        assert(memcmp(first_image, witness_image, sizeof(first_image)) == 0);
    memcpy(cells, witness_cells, sizeof(witness_cells));
    retro_unload_game();
}

static void set_option(const char *value)
{
    option_supported = true;
    option_value = value;
}

static void check_status_witness(void)
{
    uint32_t cells[CL_WITNESS_CELLS];
    run_witness(CL_WITNESS_STATUS, CL_WITNESS_POSITIVE, 40, cells);
    for (unsigned i = 0; i < 5; ++i)
        assert(cells[i] == 0xff2020);
    assert(stop_messages == 0);
    /* A display that never reports busy: the bounded wait shows a fail cell. */
    run_witness(CL_WITNESS_STATUS, CL_WITNESS_DISPLAY_OFF, 40, cells);
    assert(cells[0] == 0xff2020 && cells[1] == 0xff2020);
    for (unsigned i = 2; i < 5; ++i)
        assert(cells[i] == 0x580000);
    assert(stop_messages == 0);
    /* Without XPEN there is no drawing to wait for. */
    run_witness(CL_WITNESS_STATUS, CL_WITNESS_DRAWING_OFF, 40, cells);
    for (unsigned i = 0; i < 3; ++i)
        assert(cells[i] == 0xff2020);
    assert(cells[3] == 0x580000 && cells[4] == 0x580000 && stop_messages == 0);
    puts("Libretro status witness passed");
}

static void check_interrupt_witness(void)
{
    uint32_t cells[CL_WITNESS_CELLS];
    run_witness(CL_WITNESS_INTERRUPT, CL_WITNESS_POSITIVE, 10, cells);
    assert(cells[0] == 0xff2020 && cells[1] == 0xff2020 && stop_messages == 0);
    /* Unmasked: one stop message, and the survived cell is never drawn. */
    run_witness(CL_WITNESS_INTERRUPT, CL_WITNESS_INTERRUPTS_OPEN, 10, cells);
    assert(cells[0] == 0xff2020 && cells[1] == 0 && stop_messages == 1);
    assert(strstr(last_stop, "undelivered guest interrupt at PC=") != NULL);
    puts("Libretro interrupt witness passed");
}

static void run_frames(unsigned frames)
{
    for (unsigned i = 0; i < frames; ++i)
        retro_run();
}

/* The player is told of a guest stop once per session, without a path. */
static void check_stop_message(void)
{
    static const char prefix[] = "CrimsonLad: undelivered guest interrupt at PC=";
    load_witness(CL_WITNESS_INTERRUPT, CL_WITNESS_POSITIVE);
    run_frames(10);
    assert(messages_shown == 0);
    retro_unload_game();

    load_witness(CL_WITNESS_INTERRUPT, CL_WITNESS_INTERRUPTS_OPEN);
    run_frames(10);
    assert(messages_shown == 1 && stop_messages == 1);
    assert(strncmp(last_message, prefix, sizeof(prefix) - 1) == 0);
    assert(strchr(last_message, '/') == NULL && strchr(last_message, '\\') == NULL);
    assert(last_message_frames == 300);
    /* The log line is the same text with its newline. */
    const size_t length = strlen(last_message);
    assert(strncmp(last_stop, last_message, length) == 0);
    assert(strcmp(last_stop + length, "\n") == 0);

    retro_reset();
    run_frames(10);
    assert(messages_shown == 2);
    /* Loaded here, not by load_witness, so that the count carries over. */
    uint8_t rom[CL_WITNESS_SIZE];
    assert(cl_make_witness(rom, CL_WITNESS_INTERRUPT, CL_WITNESS_INTERRUPTS_OPEN));
    const struct retro_game_info game = { .data = rom, .size = sizeof(rom) };
    assert(retro_load_game(&game));
    run_frames(10);
    assert(messages_shown == 3 && stop_messages == 3);
    retro_unload_game();

    /* A frontend without messages: asked once, and the log is unchanged. */
    char logged[sizeof(last_stop)];
    memcpy(logged, last_stop, sizeof(logged));
    messages_refused = true;
    load_witness(CL_WITNESS_INTERRUPT, CL_WITNESS_INTERRUPTS_OPEN);
    run_frames(10);
    assert(messages_shown == 1 && stop_messages == 1);
    assert(strcmp(last_stop, logged) == 0);
    messages_refused = false;
    retro_unload_game();
    puts("Libretro stop message passed");
}

/* Raw output: after warm-up every frame holds exactly one cell, one slot on. */
static void check_double_buffer(void)
{
    load_witness(CL_WITNESS_BUFFERS, CL_WITNESS_POSITIVE);
    for (unsigned i = 0; i < 4; ++i)
        retro_run();
    unsigned previous = 0;
    for (unsigned i = 0; i < 16; ++i) {
        const picture seen = run_cells(CL_WITNESS_MOVING_Y);
        assert(seen.lit == 64 && seen.color == 0xff2020);
        assert((seen.slots & (seen.slots - 1u)) == 0);
        assert(i == 0 || seen.slots == next_slots(previous));
        previous = seen.slots;
    }
    assert(stop_messages == 0);
    retro_unload_game();
    /* A cell written while drawing is busy is cleared before it is shown. */
    load_witness(CL_WITNESS_BUFFERS, CL_WITNESS_EARLY_WRITE);
    for (unsigned i = 0; i < 4; ++i)
        retro_run();
    for (unsigned i = 0; i < 16; ++i)
        assert(run_cells(CL_WITNESS_MOVING_Y).lit == 0);
    assert(stop_messages == 0);
    retro_unload_game();
    puts("Libretro double-buffer witness passed");
}

/* One full-intensity cell, its average with black, or nothing. */
typedef enum { SEEN_FULL, SEEN_HALF, SEEN_BLACK } single_frame;

static void expect_single(single_frame expected)
{
    const picture seen = run_cells(CL_WITNESS_SINGLE_Y);
    if (expected == SEEN_BLACK) {
        assert(seen.lit == 0);
        return;
    }
    assert(seen.lit == 64 && seen.slots == 1u);
    assert(seen.color == (expected == SEEN_FULL ? 0xff2020u : 0x7f1010u));
}

/* Framebuffer 0 is shown in every other frame: averaged, a constant half. */
static void check_single_averaged(void)
{
    load_witness(CL_WITNESS_SINGLE, CL_WITNESS_POSITIVE);
    expect_single(SEEN_FULL);
    for (unsigned i = 0; i < 12; ++i)
        expect_single(SEEN_HALF);
    assert(stop_messages == 0);
    retro_unload_game();
}

static void check_single_raw(void)
{
    load_witness(CL_WITNESS_SINGLE, CL_WITNESS_POSITIVE);
    for (unsigned i = 0; i < 12; ++i)
        expect_single(i % 2u == 0 ? SEEN_FULL : SEEN_BLACK);
    assert(stop_messages == 0);
    retro_unload_game();
}

/* An update switches mid-session; a reset or load forgets the earlier buffer,
 * and a rejected load does not. */
static void check_single_session(void)
{
    set_option("enabled");
    load_witness(CL_WITNESS_SINGLE, CL_WITNESS_POSITIVE);
    expect_single(SEEN_FULL);
    expect_single(SEEN_HALF);
    set_option("disabled");
    option_updated = true;
    expect_single(SEEN_FULL);
    expect_single(SEEN_BLACK);
    set_option("enabled");
    option_updated = true;
    expect_single(SEEN_HALF);

    static const uint8_t short_cart[16];
    const struct retro_game_info rejected = { .data = short_cart, .size = sizeof(short_cart) };
    assert(!retro_load_game(&rejected));
    expect_single(SEEN_HALF);
    retro_reset();
    expect_single(SEEN_FULL);
    expect_single(SEEN_HALF);
    load_witness(CL_WITNESS_SINGLE, CL_WITNESS_POSITIVE);
    expect_single(SEEN_FULL);
    retro_unload_game();
}

/* Without XPEN the option changes nothing. */
static void check_single_drawing_off(const char *value)
{
    set_option(value);
    load_witness(CL_WITNESS_SINGLE, CL_WITNESS_DRAWING_OFF);
    for (unsigned i = 0; i < 6; ++i)
        expect_single(SEEN_FULL);
    assert(stop_messages == 0);
    retro_unload_game();
}

/* Averaged, the moving cell shows at its two latest positions. */
static void check_double_buffer_averaged(void)
{
    load_witness(CL_WITNESS_BUFFERS, CL_WITNESS_POSITIVE);
    for (unsigned i = 0; i < 4; ++i)
        retro_run();
    unsigned previous = 0;
    for (unsigned i = 0; i < 16; ++i) {
        const picture seen = run_cells(CL_WITNESS_MOVING_Y);
        assert(seen.lit == 128 && seen.color == 0x7f1010);
        /* Two neighbouring slots, one step on from the last frame. */
        unsigned adjacent = 0;
        for (unsigned slot = 0; slot < CL_WITNESS_MOVING_SLOTS; ++slot)
            adjacent |= seen.slots == ((1u << slot) | next_slots(1u << slot));
        assert(adjacent);
        assert(i == 0 || seen.slots == next_slots(previous));
        previous = seen.slots;
    }
    assert(stop_messages == 0);
    retro_unload_game();
}

static void check_drawable_world(void)
{
    load_witness(CL_WITNESS_BUFFERS, CL_WITNESS_DRAWABLE_WORLD);
    for (unsigned i = 0; i < 10; ++i)
        assert(run_cells(CL_WITNESS_MOVING_Y).lit == 0);
    assert(stop_messages == 1);
    assert(strstr(last_stop, "unsupported world drawing at PC=") != NULL);
    retro_unload_game();
}

static void check_presentation(void)
{
    /* A frontend that does not answer, or answers without a value. */
    option_supported = false;
    check_single_averaged();
    set_option(NULL);
    check_single_averaged();
    set_option("enabled");
    check_double_buffer_averaged();
    set_option("disabled");
    check_single_raw();
    check_single_session();
    check_single_drawing_off("enabled");
    check_single_drawing_off("disabled");
    set_option("enabled");
    check_drawable_world();
    puts("Libretro drawing and presentation witnesses passed");
}

static void check_route_witness(void)
{
    uint32_t cells[CL_WITNESS_CELLS];
    run_witness(CL_WITNESS_ROUTE, CL_WITNESS_POSITIVE, 5, cells);
    for (unsigned i = 0; i < CL_WITNESS_CELLS; ++i)
        assert(cells[i] == 0xff2020);
    assert(stop_messages == 0);
    /* One wrong expected value dims its own cell, the MUL one, alone. */
    run_witness(CL_WITNESS_ROUTE, CL_WITNESS_WRONG_EXPECTATION, 5, cells);
    for (unsigned i = 0; i < CL_WITNESS_CELLS; ++i)
        assert(cells[i] == (i == 6 ? 0x580000u : 0xff2020u));
    assert(stop_messages == 0);
    /* A refused value stops the guest before any cell is drawn. */
    run_witness(CL_WITNESS_ROUTE, CL_WITNESS_TIMER_ENABLE, 5, cells);
    for (unsigned i = 0; i < CL_WITNESS_CELLS; ++i)
        assert(cells[i] == 0);
    assert(stop_messages == 1);
    assert(strstr(last_stop, "unmapped guest bus access at PC=") != NULL);
    puts("Libretro route witness passed");
}

static bool stream_matches(const uint32_t *reference, size_t count)
{
    return stream_count == count &&
           memcmp(reference, stream_hash, stream_count * sizeof(reference[0])) == 0;
}

/* A host that accepts part of a batch receives every frame exactly once: the
 * concatenated stream equals the full-host reference. A replaying or dropping
 * recorder fails the comparison. */
static void check_audio_batch(void)
{
    load_diagnostic();
    control_active[0] = true;
    reset_stream();
    host_audio_mode = AUDIO_FULL;
    retro_run();
    retro_run();
    reference_count = stream_count;
    memcpy(reference_stream, stream_hash, stream_count * sizeof(stream_hash[0]));
    stop_stream();
    retro_unload_game();

    load_diagnostic();
    control_active[0] = true;
    reset_stream();
    host_audio_mode = AUDIO_PARTIAL;
    retro_run();
    retro_run();
    assert(stream_matches(reference_stream, reference_count));
    assert(audio_batch_calls > 2u);
    stop_stream();
    retro_unload_game();

    load_diagnostic();
    control_active[0] = true;
    reset_stream();
    host_audio_mode = AUDIO_REPLAY_RECORD;
    retro_run();
    retro_run();
    assert(!stream_matches(reference_stream, reference_count));
    stop_stream();
    retro_unload_game();
    puts("Libretro audio batch partial delivery passed");

    /* Zero-first: the host refuses the first batch, so nothing is delivered,
       and the following run must not deliver the refused batch either. */
    load_diagnostic();
    control_active[0] = true;
    reset_stream();
    host_audio_mode = AUDIO_ZERO_FIRST;
    retro_run();
    assert(stream_count == 0);
    assert(audio_batch_calls == 1);
    retro_run();
    assert(stream_count == 0);
    assert(audio_batch_calls == 2);
    stop_stream();
    retro_unload_game();

    /* Zero-after: one 7-frame batch, the next call refused, then the following
       run accepted. A replayed remainder shifts the window, so the recorded
       continuation no longer matches the full-host reference's second batch. */
    load_diagnostic();
    control_active[0] = true;
    reset_stream();
    host_audio_mode = AUDIO_ZERO_AFTER;
    retro_run();
    assert(stream_count == 7u);
    assert(audio_batch_calls == 2);
    retro_run();
    assert(stream_count == 7u + reference_count / 2u);
    assert(memcmp(stream_hash + 7u, reference_stream + reference_count / 2u,
                  (reference_count / 2u) * sizeof(reference_stream[0])) == 0);
    stop_stream();
    retro_unload_game();

    /* Over-return: after a partial batch, a count that would wrap an unchecked
       accepted += count is refused without underflow, and the next run delivers
       the fresh batch. An unguarded adapter wraps, re-offers the whole batch
       and records extra frames, failing the count and continuation checks. */
    load_diagnostic();
    control_active[0] = true;
    reset_stream();
    host_audio_mode = AUDIO_OVERRETURN;
    retro_run();
    assert(stream_count == 7u);
    assert(audio_batch_calls == 2);
    retro_run();
    assert(stream_count == 7u + reference_count / 2u);
    assert(memcmp(stream_hash + 7u, reference_stream + reference_count / 2u,
                  (reference_count / 2u) * sizeof(reference_stream[0])) == 0);
    stop_stream();
    retro_unload_game();

    /* Drop-record: acknowledging a frame without recording it fails. */
    load_diagnostic();
    control_active[0] = true;
    reset_stream();
    host_audio_mode = AUDIO_DROP_RECORD;
    retro_run();
    retro_run();
    assert(!stream_matches(reference_stream, reference_count));
    stop_stream();
    retro_unload_game();

    host_audio_mode = AUDIO_FULL;
    control_active[0] = false;
    puts("Libretro audio batch stop controls passed");
}

/* After an audible run and a reload, the first batch is absent or all-zero; a
 * following press is audible. The positive control fails a core silent
 * everywhere. */
static void check_reload_silence(void)
{
    load_diagnostic();
    control_active[0] = true;
    host_audio_mode = AUDIO_FULL;
    reset_stream();
    retro_run();
    retro_run();
    assert(nonzero_stream_frames > 0);
    stop_stream();
    retro_unload_game();

    load_diagnostic();
    control_active[0] = false;
    reset_stream();
    retro_run();
    assert(nonzero_stream_frames == 0);
    stop_stream();

    reset_stream();
    control_active[0] = true;
    retro_run();
    assert(nonzero_stream_frames > 0);
    stop_stream();
    control_active[0] = false;
    retro_unload_game();

    host_audio_mode = AUDIO_FULL;
    puts("Libretro reload silence passed");
}

/* A press is visible in the same callback after one retro_run; the previous
 * callback's snapshot stays idle, so a host that samples one call late sees
 * no change and fails this check. */
static void check_one_call_input(void)
{
    set_option("disabled"); /* Raw output, so the indicator is not averaged. */
    load_diagnostic();
    control_active[0] = false;
    /* Two warm-up calls: the guest handles the frame boundary at the start of
       the next call, so one warm-up call is not enough. */
    retro_run();
    retro_run();
    assert(control_pixels[0] == 0x580000);
    control_active[0] = true;
    retro_run(); /* One call, and the same callback must show the press. */
    assert(control_pixels[0] == 0xff2020);
    assert(previous_control_pixels[0] == 0x580000);
    control_active[0] = false;
    retro_run(); /* Settle. */
    retro_unload_game();
    puts("Libretro one-call input passed");
}

/* Guest time over host time for a drawing program under the default option.
 * The floor is chosen and applies to the installed probe only, which is given a
 * cartridge path and is always an optimized, unsanitized build. */
static bool check_margin(bool enforce, bool slow)
{
    const unsigned timed_frames = 150; /* Three guest seconds. */
    option_supported = false;
    load_witness(CL_WITNESS_BUFFERS, CL_WITNESS_POSITIVE);
    struct timespec start, end;
#if defined(CLOCK_PROCESS_CPUTIME_ID)
    struct timespec cpu_start, cpu_end;
    assert(clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu_start) == 0);
#else
    const clock_t cpu_start = clock();
#endif
    slow_host = slow;
    assert(timespec_get(&start, TIME_UTC) == TIME_UTC);
    for (unsigned i = 0; i < timed_frames; ++i)
        retro_run();
    assert(timespec_get(&end, TIME_UTC) == TIME_UTC);
#if defined(CLOCK_PROCESS_CPUTIME_ID)
    assert(clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu_end) == 0);
    const double cpu_seconds = (double)(cpu_end.tv_sec - cpu_start.tv_sec) +
                               (double)(cpu_end.tv_nsec - cpu_start.tv_nsec) / 1e9;
#else
    const double cpu_seconds = (double)(clock() - cpu_start) / (double)CLOCKS_PER_SEC;
#endif
    slow_host = false;
    assert(stop_messages == 0);
    retro_unload_game();
    const double elapsed = (double)(end.tv_sec - start.tv_sec) +
                           (double)(end.tv_nsec - start.tv_nsec) / 1e9;
    assert(elapsed > 0);
    const double margin = timed_frames / 50.0 / elapsed;
    const double guest_seconds = (double)timed_frames / 50.0;
    last_cpu_ratio = cpu_seconds / guest_seconds;
    printf("Real-time margin: %.1fx\n", margin);
    printf("Core CPU seconds per guest second: %.3f\n", last_cpu_ratio);
    /* The CPU figure is evidence only: never compared to a threshold. The
       only gate remains the wall-margin floor below. */
    if (enforce && margin < 1.0) {
        fputs("Core runs slower than real time\n", stderr);
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (signal(SIGALRM, SIG_DFL) == SIG_ERR)
        return 1;
    alarm(60);
    uint8_t cart[CL_DIAGNOSTIC_SIZE];
    if (argc == 2) {
        FILE *file = fopen(argv[1], "rb");
        assert(file != NULL);
        assert(fread(cart, 1, sizeof(cart), file) == sizeof(cart));
        assert(fgetc(file) == EOF && !ferror(file));
        assert(fclose(file) == 0);
    } else {
        assert(argc == 1 && cl_make_diagnostic(cart, 0));
    }

    assert(retro_api_version() == RETRO_API_VERSION);
    retro_set_environment(host_environment);
    retro_set_video_refresh(host_video);
    retro_set_audio_sample_batch(host_audio);
    retro_set_input_poll(host_poll);
    retro_set_input_state(host_input);
    assert(option_registrations == 1);
    retro_init();

    struct retro_system_info info;
    struct retro_system_av_info av;
    retro_get_system_info(&info);
    retro_get_system_av_info(&av);
    assert(strcmp(info.library_name, "CrimsonLad") == 0);
    assert(!info.need_fullpath && strcmp(info.valid_extensions, "vb|vboy") == 0);
    assert(av.timing.fps == 50.0 && av.timing.sample_rate == 48000);
    struct retro_game_info game = { .data = cart, .size = sizeof(cart) };
    assert(retro_load_game(&game));
    memcpy(diagnostic_rom, cart, sizeof(diagnostic_rom));
    memset(cart, 0, sizeof(cart)); /* The frontend is free to reclaim its buffer. */
    run_pair();
    assert(locator == 0xff2020 && left_cell == 0x580000 && right_cell == 0x580000);
    assert(nonzero_frames == 0 && video_frames == 2 && input_polls == 2);
    assert(audio_frames == 1920);

    game.size = 16;
    assert(!retro_load_game(&game));
    control_active[0] = true;
    run_pair();
    assert(left_cell == 0xff2020 && right_cell == 0x580000 && nonzero_frames != 0);

    control_active[0] = false;
    analog_left = true;
    run_pair();
    assert(left_cell == 0x580000 && right_cell == 0xff2020);

    analog_left = false;
    assert(controls_respond());
    control_dead = 5;
    assert(!controls_respond());
    control_dead = -1;
    assert(controls_respond());
    puts("Libretro all four D-pad directions and six buttons passed with a dropped-control control");

    retro_set_controller_port_device(0, RETRO_DEVICE_NONE);
    run_pair();
    assert(left_cell == 0x580000 && right_cell == 0x580000);
    retro_reset();
    run_pair();
    assert(locator == 0xff2020 && left_cell == 0x580000);
    assert(retro_serialize_size() == 0);
    retro_unload_game();
    const unsigned previous_frames = video_frames;
    retro_run();
    assert(video_frames == previous_frames);
    puts("Libretro guest video, input and PCM passed");

    retro_set_video_refresh(host_shr_video);
    const struct retro_game_info shr = { .data = cl_shr_cartridge, .size = sizeof(cl_shr_cartridge) };
    assert(retro_load_game(&shr));
    run_pair();
    static const uint32_t expected[] = {0x000000, 0x580000, 0xaa0808, 0xff2020};
    assert(video_frames == previous_frames + 2);
    assert(memcmp(shr_marker, expected, sizeof(expected)) == 0);
    retro_unload_game();
    puts("Libretro immediate SHR guest pass marker observed");

    check_status_witness();
    check_interrupt_witness();
    check_stop_message();
    set_option("disabled"); /* Raw output, so averaging cannot hide a swap fault. */
    check_double_buffer();
    check_presentation();
    check_route_witness();
    check_audio_batch();
    check_reload_silence();
    check_one_call_input();
    const bool fast_enough = check_margin(argc == 2, false);
    const double normal_cpu = last_cpu_ratio;
    const bool slow_ok = check_margin(false, true);
    assert(slow_ok && last_cpu_ratio > normal_cpu);
    puts("Libretro CPU time reporting passed");
    retro_deinit();
    return fast_enough ? 0 : 1;
}
