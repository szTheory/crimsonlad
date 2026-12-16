/* SPDX-License-Identifier: Apache-2.0 */
#include "diagnostic.h"
#include "machine.h"

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

typedef struct {
    uint8_t left_marker;
    uint8_t right_marker;
    uint32_t generation;
} eye_sample;

static eye_sample sample_eye(const cl_vip *vip, cl_eye eye)
{
    eye_sample result = {
        .left_marker = cl_eye_pixel(vip, eye, 64, 48),
        .right_marker = cl_eye_pixel(vip, eye, 96, 48)
    };
    for (unsigned y = 0; y < 16; ++y)
        result.generation |= (uint32_t)cl_eye_pixel(vip, eye, 180, 96 + y) << (2u * y);
    return result;
}

static bool expected_pair(eye_sample left, eye_sample right, uint32_t generation)
{
    return left.left_marker == 3 && left.right_marker == 0 &&
           right.left_marker == 0 && right.right_marker == 2 &&
           left.generation == generation && right.generation == generation;
}

static void check_stereo(cl_machine *m, uint8_t rom[static CL_DIAGNOSTIC_SIZE])
{
    assert(cl_make_diagnostic(rom, 1));
    assert(cl_load(m, rom, CL_DIAGNOSTIC_SIZE) == CL_CART_OK);
    assert(cl_run(m, CL_FRAME_CLOCKS - 1) == CL_RUN_BUDGET);
    assert(m->devices.vip.frame_number == 0);
    assert(cl_run(m, 1) == CL_RUN_BUDGET);
    assert(m->devices.vip.frame_number == 1 && m->devices.vip.game_number == 0);
    assert((m->devices.vip.pending & 0x18u) == 0x10u);
    const eye_sample first_left = sample_eye(&m->devices.vip, CL_EYE_LEFT);
    const eye_sample first_right = sample_eye(&m->devices.vip, CL_EYE_RIGHT);
    assert(expected_pair(first_left, first_right, UINT32_C(0x55555555)));
    assert(!expected_pair(first_right, first_left, UINT32_C(0x55555555)));
    assert(!expected_pair(first_left, first_left, UINT32_C(0x55555555)));

    assert(cl_run(m, CL_FRAME_CLOCKS) == CL_RUN_BUDGET);
    assert(m->clock == UINT64_C(2) * CL_FRAME_CLOCKS);
    assert(m->devices.vip.frame_number == 2 && m->devices.vip.game_number == 1);
    assert((m->devices.vip.pending & 0x18u) == 0x18u);
    const eye_sample left = sample_eye(&m->devices.vip, CL_EYE_LEFT);
    const eye_sample right = sample_eye(&m->devices.vip, CL_EYE_RIGHT);
    assert(expected_pair(left, right, UINT32_C(0x55555656)));
    assert(!expected_pair(left, first_right, UINT32_C(0x55555656)));

    assert(cl_run(m, CL_FRAME_CLOCKS * 2) == CL_RUN_BUDGET);
    assert(m->devices.vip.frame_number == 4 && m->devices.vip.game_number == 2);
    assert(m->devices.vip.last_game_frame == 4);
}

static void check_audio(cl_vsu *vsu, bool audible)
{
    int16_t pcm[CL_AUDIO_CAPACITY * 2u];
    const size_t frames = cl_take_audio(vsu, pcm, CL_AUDIO_CAPACITY);
    assert(frames > 0);
    bool positive = false;
    bool negative = false;
    for (size_t i = 0; i < frames; ++i) {
        const int left = pcm[i * 2u];
        const int right = pcm[i * 2u + 1u];
        assert(left * 8 == right * 15);
        positive |= left > 0;
        negative |= left < 0;
    }
    if (audible)
        assert(positive && negative);
    else
        assert(!positive && !negative);
}

static void check_input_audio(cl_machine *m, uint8_t rom[static CL_DIAGNOSTIC_SIZE])
{
    static const uint16_t inputs[] = {
        CL_PAD_LEFT_UP, CL_PAD_LEFT_DOWN, CL_PAD_LEFT_LEFT, CL_PAD_LEFT_RIGHT,
        CL_PAD_RIGHT_UP, CL_PAD_RIGHT_DOWN, CL_PAD_RIGHT_LEFT, CL_PAD_RIGHT_RIGHT,
        CL_PAD_A, CL_PAD_B, CL_PAD_L, CL_PAD_R, CL_PAD_SELECT, CL_PAD_START
    };
    assert(cl_make_diagnostic(rom, 0));
    assert(cl_load(m, rom, CL_DIAGNOSTIC_SIZE) == CL_CART_OK);
    assert(cl_run(m, CL_FRAME_CLOCKS * 2u) == CL_RUN_BUDGET);
    assert(m->devices.vip.game_number == 2);
    assert(m->wram[0] == 2 && m->wram[1] == 0);
    check_audio(&m->devices.vsu, false);

    for (unsigned i = 0; i < sizeof(inputs) / sizeof(inputs[0]); ++i) {
        cl_set_pad(&m->devices.pad, inputs[i]);
        assert(cl_run(m, CL_FRAME_CLOCKS * 2u) == CL_RUN_BUDGET);
        assert(m->wram[0] == ((inputs[i] & 255u) | 2u));
        assert(m->wram[1] == (inputs[i] >> 8));
        for (unsigned cell = 0; cell < sizeof(inputs) / sizeof(inputs[0]); ++cell) {
            const unsigned x = 54u + cell * 20u;
            assert(cl_eye_pixel(&m->devices.vip, CL_EYE_LEFT, x, 144) == (cell == i ? 3u : 1u));
            assert(cl_eye_pixel(&m->devices.vip, CL_EYE_RIGHT, x, 144) == (cell == i ? 3u : 1u));
        }
        check_audio(&m->devices.vsu, true);
    }
    cl_set_pad(&m->devices.pad, CL_PAD_LEFT_UP | CL_PAD_RIGHT_DOWN);
    assert(cl_run(m, CL_FRAME_CLOCKS * 2u) == CL_RUN_BUDGET);
    assert(m->wram[0] == 2u && m->wram[1] == 0x88u);

    cl_set_pad(&m->devices.pad, 0);
    assert(cl_run(m, CL_FRAME_CLOCKS * 2u) == CL_RUN_BUDGET);
    int16_t discarded[CL_AUDIO_CAPACITY * 2u];
    (void)cl_take_audio(&m->devices.vsu, discarded, CL_AUDIO_CAPACITY);
    assert(cl_run(m, CL_FRAME_CLOCKS) == CL_RUN_BUDGET);
    check_audio(&m->devices.vsu, false);
}

static void check_latch(void)
{
    cl_devices d = {0};
    uint32_t result;
    cl_set_pad(&d.pad, CL_PAD_A);
    assert(cl_devices_write(&d, 0x02000028, 1, 0x84));
    cl_devices_advance(&d, CL_PAD_READ_CLOCKS - 1);
    cl_set_pad(&d.pad, CL_PAD_B);
    assert(cl_devices_read(&d, 0x02000028, 1, &result) && (result & 2u) != 0);
    cl_devices_advance(&d, 1);
    assert(cl_devices_read(&d, 0x02000028, 1, &result) && (result & 2u) == 0);
    assert(cl_devices_read(&d, 0x02000010, 1, &result) && result == (CL_PAD_A | 2u));
    assert(cl_devices_write(&d, 0x02000028, 1, 0x84));
    assert(cl_devices_write(&d, 0x02000028, 1, 0x81));
    cl_devices_advance(&d, CL_PAD_READ_CLOCKS);
    assert(cl_devices_read(&d, 0x02000010, 1, &result) && result == (CL_PAD_A | 2u));
}

int main(void)
{
    if (signal(SIGALRM, SIG_DFL) == SIG_ERR)
        return 1;
    alarm(15);
    cl_machine m = {0};
    uint8_t rom[CL_DIAGNOSTIC_SIZE];
    check_stereo(&m, rom);
    m = (cl_machine){0};
    check_input_audio(&m, rom);
    check_latch();
    puts("Guest stereo, pad and VSU witnesses passed");
    return 0;
}
