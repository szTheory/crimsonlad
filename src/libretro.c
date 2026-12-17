/* SPDX-License-Identifier: Apache-2.0 */
#include "libretro.h"
#include "machine.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CORE_VERSION "0.2.0"
/* Frontends save this key in their config files, so it must not change. */
#define AVERAGE_KEY "crimsonlad_frame_average"

static retro_environment_t environment;
static retro_log_printf_t logger;
static retro_video_refresh_t video_refresh;
static retro_audio_sample_t audio_sample;
static retro_audio_sample_batch_t audio_batch;
static retro_input_poll_t input_poll;
static retro_input_state_t input_state;
static unsigned port_device = RETRO_DEVICE_JOYPAD;

/* The libretro ABI provides no instance handle. This session owns the
   machine and its media copy. The portable machine uses no adapter state. */
static cl_machine *machine;
static uint8_t *rom;
static bool stopped;

/* Presentation only, never guest state: the latest left-eye picture of each
   framebuffer, for a guest that shows different pictures in the two. */
static bool average = true;
static uint8_t history[2][CL_PACKED_EYE];
static bool history_valid[2];
static uint64_t history_frame; /* The last frame recorded. */

static void clear_history(void)
{
    history_valid[0] = false;
    history_valid[1] = false;
    history_frame = 0;
}

static void record_history(const cl_vip *vip)
{
    if (vip->frame_number == history_frame)
        return;
    history_frame = vip->frame_number;
    if (!vip->eye_from_drawing) { /* Display or XPEN off. */
        history_valid[0] = false;
        history_valid[1] = false;
        return;
    }
    memcpy(history[vip->eye_buffer], vip->eye[CL_EYE_LEFT], CL_PACKED_EYE);
    history_valid[vip->eye_buffer] = true;
}

/* On unless the frontend answers "disabled". */
static void read_options(void)
{
    struct retro_variable variable = { .key = AVERAGE_KEY };
    average = !(environment(RETRO_ENVIRONMENT_GET_VARIABLE, &variable) &&
                variable.value != NULL && strcmp(variable.value, "disabled") == 0);
}

/* Log the first guest stop and ask the frontend to show it: a stopped guest is
   otherwise only a frozen picture. The text names no path. */
static void report_stop(cl_run_result result)
{
    /* Static: the frontend may keep the pointer after the call. */
    static char text[128];
    (void)snprintf(text, sizeof(text), "CrimsonLad: %s at PC=%08" PRIx32,
                   cl_run_result_name(result), machine->cpu.pc);
    if (logger != NULL)
        logger(RETRO_LOG_ERROR, "%s\n", text);
    struct retro_message message = { .msg = text, .frames = 300 }; /* 6 s. */
    (void)environment(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
}

static void report(const char *message)
{
    if (logger != NULL)
        logger(RETRO_LOG_ERROR, "CrimsonLad: %s\n", message);
}

void retro_set_environment(retro_environment_t callback)
{
    environment = callback;
    if (environment == NULL)
        return;

    static const struct retro_input_descriptor description[] = {
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "Left pad up"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "Left pad down"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left pad left"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Left pad right"},
        {0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Right pad left / right"},
        {0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Right pad up / down"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "A"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "B"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "Left trigger"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "Right trigger"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Select"},
        {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start"},
        {0, 0, 0, 0, NULL}
    };
    (void)environment(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)description);
    static const struct retro_variable variables[] = {
        {AVERAGE_KEY, "Average displayed buffers; enabled|disabled"},
        {NULL, NULL}
    };
    (void)environment(RETRO_ENVIRONMENT_SET_VARIABLES, (void *)variables);
}

void retro_set_video_refresh(retro_video_refresh_t callback)
{
    video_refresh = callback;
}

void retro_set_audio_sample(retro_audio_sample_t callback)
{
    audio_sample = callback;
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t callback)
{
    audio_batch = callback;
}

void retro_set_input_poll(retro_input_poll_t callback)
{
    input_poll = callback;
}

void retro_set_input_state(retro_input_state_t callback)
{
    input_state = callback;
}

void retro_init(void)
{
    struct retro_log_callback log = {0};
    logger = environment != NULL && environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log)
             ? log.log : NULL;
}

void retro_unload_game(void)
{
    free(machine);
    free(rom);
    machine = NULL;
    rom = NULL;
    stopped = false;
    clear_history();
}

void retro_deinit(void)
{
    retro_unload_game();
    logger = NULL;
    average = true;
    port_device = RETRO_DEVICE_JOYPAD;
}

unsigned retro_api_version(void)
{
    return RETRO_API_VERSION;
}

void retro_get_system_info(struct retro_system_info *info)
{
    *info = (struct retro_system_info){
        .library_name = "CrimsonLad",
        .library_version = CORE_VERSION,
        .valid_extensions = "vb|vboy",
        .need_fullpath = false,
        .block_extract = false
    };
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
    *info = (struct retro_system_av_info){
        .geometry = {
            .base_width = CL_WIDTH,
            .base_height = CL_HEIGHT,
            .max_width = CL_WIDTH,
            .max_height = CL_HEIGHT,
            .aspect_ratio = (float)CL_WIDTH / (float)CL_HEIGHT
        },
        .timing = {
            .fps = (double)CL_CLOCK_HZ / CL_FRAME_CLOCKS,
            .sample_rate = CL_AUDIO_RATE
        }
    };
}

void retro_set_controller_port_device(unsigned port, unsigned device)
{
    if (port == 0)
        port_device = device & RETRO_DEVICE_MASK;
}

unsigned retro_get_region(void)
{
    return RETRO_REGION_NTSC;
}

bool retro_load_game(const struct retro_game_info *game)
{
    if (game == NULL) {
        report("no cartridge");
        return false;
    }

    const cl_cart_result result = cl_validate_cart(game->data, game->size);
    if (result != CL_CART_OK) {
        report(cl_cart_result_name(result));
        return false;
    }

    enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    if (environment == NULL || !environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
        report("frontend rejected XRGB8888");
        return false;
    }

    uint8_t *new_rom = malloc(game->size);
    cl_machine *new_machine = calloc(1, sizeof(*new_machine));
    if (new_rom == NULL || new_machine == NULL) {
        free(new_rom);
        free(new_machine);
        report("unable to allocate cartridge session");
        return false;
    }
    memcpy(new_rom, game->data, game->size);
    (void)cl_load(new_machine, new_rom, game->size);
    retro_unload_game();
    machine = new_machine;
    rom = new_rom;
    read_options();
    return true;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info *info, size_t count)
{
    (void)type;
    (void)info;
    (void)count;
    return false;
}

void retro_reset(void)
{
    if (machine != NULL) {
        cl_reset(machine);
        stopped = false;
        clear_history();
    }
}

static uint16_t poll_buttons(void)
{
    if (input_poll != NULL)
        input_poll();
    if (input_state == NULL || (port_device != RETRO_DEVICE_JOYPAD && port_device != RETRO_DEVICE_ANALOG))
        return 0;
    static const struct { unsigned id; uint16_t mask; } bindings[] = {
        {RETRO_DEVICE_ID_JOYPAD_A, CL_PAD_A}, {RETRO_DEVICE_ID_JOYPAD_B, CL_PAD_B},
        {RETRO_DEVICE_ID_JOYPAD_L, CL_PAD_L}, {RETRO_DEVICE_ID_JOYPAD_R, CL_PAD_R},
        {RETRO_DEVICE_ID_JOYPAD_SELECT, CL_PAD_SELECT}, {RETRO_DEVICE_ID_JOYPAD_START, CL_PAD_START},
        {RETRO_DEVICE_ID_JOYPAD_UP, CL_PAD_LEFT_UP}, {RETRO_DEVICE_ID_JOYPAD_DOWN, CL_PAD_LEFT_DOWN},
        {RETRO_DEVICE_ID_JOYPAD_LEFT, CL_PAD_LEFT_LEFT}, {RETRO_DEVICE_ID_JOYPAD_RIGHT, CL_PAD_LEFT_RIGHT}
    };
    uint16_t result = 0;
    for (size_t i = 0; i < sizeof(bindings) / sizeof(bindings[0]); ++i)
        if (input_state(0, RETRO_DEVICE_JOYPAD, 0, bindings[i].id))
            result |= bindings[i].mask;
    const int16_t x = input_state(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X);
    const int16_t y = input_state(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y);
    if (x < -16384) result |= CL_PAD_RIGHT_LEFT;
    if (x > 16384) result |= CL_PAD_RIGHT_RIGHT;
    if (y < -16384) result |= CL_PAD_RIGHT_UP;
    if (y > 16384) result |= CL_PAD_RIGHT_DOWN;
    return result;
}

static uint32_t color(const uint8_t *eye, unsigned x, unsigned y)
{
    static const uint32_t palette[] = {0x000000u, 0x580000u, 0xaa0808u, 0xff2020u};
    return palette[(eye[x * (CL_HEIGHT / 4u) + y / 4u] >> (2u * (y % 4u))) & 3];
}

/* The mean of each XRGB channel, rounded down. */
static uint32_t mean(uint32_t a, uint32_t b)
{
    return (a & b) + (((a ^ b) & 0xfefefefeu) >> 1);
}

static void present(void)
{
    if (video_refresh == NULL)
        return;
    static uint32_t pixels[CL_WIDTH * CL_HEIGHT];
    const cl_vip *vip = &machine->devices.vip;
    const uint8_t *eye = vip->eye[CL_EYE_LEFT];
    /* Averaged, not the maximum, so that the duty cycle stays visible. */
    const uint8_t *other =
        average && vip->eye_from_drawing && history_valid[0] && history_valid[1]
            ? history[vip->eye_buffer ^ 1u] : NULL;
    for (unsigned x = 0; x < CL_WIDTH; ++x) {
        for (unsigned y = 0; y < CL_HEIGHT; ++y) {
            uint32_t pixel = color(eye, x, y);
            if (other != NULL)
                pixel = mean(pixel, color(other, x, y));
            pixels[y * CL_WIDTH + x] = pixel;
        }
    }
    video_refresh(pixels, CL_WIDTH, CL_HEIGHT, CL_WIDTH * sizeof(*pixels));
}

static void send_audio(void)
{
    static int16_t samples[CL_AUDIO_CAPACITY * 2u];
    const size_t frames = cl_take_audio(&machine->devices.vsu, samples, CL_AUDIO_CAPACITY);
    if (frames == 0)
        return;
    if (audio_batch != NULL) {
        size_t accepted = 0;
        while (accepted < frames) {
            const size_t count = audio_batch(samples + accepted * 2u, frames - accepted);
            if (count == 0 || count > frames - accepted)
                break;
            accepted += count;
        }
    } else if (audio_sample != NULL) {
        for (size_t i = 0; i < frames; ++i)
            audio_sample(samples[i * 2u], samples[i * 2u + 1u]);
    }
}

void retro_run(void)
{
    if (machine == NULL)
        return;
    bool updated = false;
    if (environment(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated)
        read_options();
    cl_set_pad(&machine->devices.pad, poll_buttons());
    const cl_run_result result = cl_run(machine, CL_FRAME_CLOCKS);
    if (result != CL_RUN_BUDGET && !stopped) {
        stopped = true;
        report_stop(result);
    }
    record_history(&machine->devices.vip);
    present();
    send_audio();
}

size_t retro_serialize_size(void) { return 0; }
bool retro_serialize(void *data, size_t size) { (void)data; (void)size; return false; }
bool retro_unserialize(const void *data, size_t size) { (void)data; (void)size; return false; }
void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned index, bool enabled, const char *code)
{
    (void)index;
    (void)enabled;
    (void)code;
}
void *retro_get_memory_data(unsigned id) { (void)id; return NULL; }
size_t retro_get_memory_size(unsigned id) { (void)id; return 0; }
