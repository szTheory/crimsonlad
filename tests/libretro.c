/* SPDX-License-Identifier: Apache-2.0 */
#include "diagnostic.h"
#include "libretro.h"
#include "shr-witness.h"

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static bool up;
static bool analog_left;
static unsigned video_frames;
static unsigned input_polls;
static size_t audio_frames;
static size_t nonzero_frames;
static uint32_t locator;
static uint32_t left_cell;
static uint32_t right_cell;
static uint32_t shr_marker[4];

static bool host_environment(unsigned command, void *data)
{
    if (command == RETRO_ENVIRONMENT_SET_PIXEL_FORMAT)
        return *(const enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888;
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
    locator = pixel(data, pitch, 64, 48);
    left_cell = pixel(data, pitch, 54, 144);
    right_cell = pixel(data, pitch, 174, 144);
    ++video_frames;
}

static void host_shr_video(const void *data, unsigned width, unsigned height, size_t pitch)
{
    assert(data != NULL && width == 384 && height == 224 && pitch == 384 * sizeof(uint32_t));
    for (unsigned i = 0; i < sizeof(shr_marker) / sizeof(shr_marker[0]); ++i)
        shr_marker[i] = pixel(data, pitch, CL_SHR_MARKER_X, CL_SHR_MARKER_Y + i);
    ++video_frames;
}

static size_t host_audio(const int16_t *samples, size_t frames)
{
    assert(samples != NULL && frames != 0);
    audio_frames += frames;
    for (size_t frame = 0; frame < frames; ++frame) {
        const int left = samples[frame * 2u];
        const int right = samples[frame * 2u + 1u];
        assert(left * 8 == right * 15);
        nonzero_frames += left != 0;
    }
    return frames;
}

static void host_poll(void) { ++input_polls; }

static int16_t host_input(unsigned port, unsigned device, unsigned index, unsigned id)
{
    assert(port == 0);
    if (device == RETRO_DEVICE_JOYPAD && id == RETRO_DEVICE_ID_JOYPAD_UP)
        return (int16_t)up;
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

int main(int argc, char **argv)
{
    if (signal(SIGALRM, SIG_DFL) == SIG_ERR)
        return 1;
    alarm(15);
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
    retro_init();

    struct retro_system_info info;
    struct retro_system_av_info av;
    retro_get_system_info(&info);
    retro_get_system_av_info(&av);
    assert(strcmp(info.library_name, "CrimsonLad") == 0);
    assert(!info.need_fullpath && strcmp(info.valid_extensions, "vb|vboy") == 0);
    assert(av.timing.fps > 50.2 && av.timing.fps < 50.3 && av.timing.sample_rate == 48000);
    struct retro_game_info game = { .data = cart, .size = sizeof(cart) };
    assert(retro_load_game(&game));
    memset(cart, 0, sizeof(cart)); /* The frontend is free to reclaim its buffer. */
    run_pair();
    assert(locator == 0xff2020 && left_cell == 0x580000 && right_cell == 0x580000);
    assert(nonzero_frames == 0 && video_frames == 2 && input_polls == 2);
    assert(audio_frames == 1909);

    game.size = 16;
    assert(!retro_load_game(&game));
    up = true;
    run_pair();
    assert(left_cell == 0xff2020 && right_cell == 0x580000 && nonzero_frames != 0);

    up = false;
    analog_left = true;
    run_pair();
    assert(left_cell == 0x580000 && right_cell == 0xff2020);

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
    retro_deinit();
    puts("Libretro immediate SHR guest pass marker observed");
    return 0;
}
