/* SPDX-License-Identifier: Apache-2.0 */
#include "diagnostic.h"
#include "machine.h"

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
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

enum {
    WORLD_ROM_SIZE = 1024,
    WORLD_END_PAYLOAD = 0x12,
    WORLD_END_FAILURE = 0x28
};

/* Original reset witness. Ignore the reserved header bits 4 and 5 on readback. */
#define WORD(value) (uint8_t)(value), (uint8_t)((value) >> 8)
static const uint8_t world_cartridge[WORLD_ROM_SIZE] = {
    WORD(0xbc20), WORD(0x0003), /* MOVHI 3, r0, r1 */
    WORD(0xb021), WORD(0xd800), /* ORI d800, r1, r1 (world table base) */
    WORD(0xb040), WORD(0x0141), /* ORI 0141, r0, r2 */
    WORD(0xd441), WORD(0x0000), /* ST.H r2, 0[r1] (world 0) */
    WORD(0xb040),
    [WORLD_END_PAYLOAD] = WORD(0x0040), /* ORI 0040, r0, r2 (END) */
    WORD(0xd441), WORD(0x03e0), /* ST.H r2, 3e0[r1] (world 31) */
    WORD(0xc461), WORD(0x03e0), /* LD.H 3e0[r1], r3 */
    WORD(0xb463), WORD(0xffcf), /* ANDI ffcf, r3, r3 */
    WORD(0xb080), WORD(0x0040), /* ORI 0040, r0, r4 (expected) */
    WORD(0x0c64), WORD(0x8404), /* CMP r4, r3; BE +4 */
    [WORLD_END_FAILURE] = WORD(0x6800), /* HALT on mismatch */
    WORD(0xc461), WORD(0x0000), /* LD.H 0[r1], r3 (world 0 unchanged) */
    WORD(0xb463), WORD(0xffcf), /* ANDI ffcf, r3, r3 */
    WORD(0xb080), WORD(0x0141), /* ORI 0141, r0, r4 (expected) */
    WORD(0x0c64), WORD(0x8404), /* CMP r4, r3; BE +4 */
    WORD(0x6800),              /* HALT on mismatch */
    WORD(0xbc20), WORD(0x0500), /* MOVHI 0500, r0, r1 (WRAM) */
    WORD(0xd441), WORD(0x0000), /* ST.H r2, 0[r1] (pass signature) */
    WORD(0x6800),
    [WORLD_ROM_SIZE - 16] = WORD(0xabff), WORD(0xfc10) /* Reset jumps to offset 0. */
};
#undef WORD

static bool run_world_cartridge(cl_machine *m, const uint8_t rom[static WORLD_ROM_SIZE])
{
    if (cl_load(m, rom, WORLD_ROM_SIZE) != CL_CART_OK) {
        fputs("VIP world cartridge refused\n", stderr);
        return false;
    }
    const cl_run_result stop = cl_run(m, 200);
    if (stop != CL_RUN_BUDGET) {
        fprintf(stderr, "VIP world witness: %s\n", cl_run_result_name(stop));
        return false;
    }
    return m->cpu.halted;
}

static bool check_world_store(cl_machine *m, uint8_t wrong[static WORLD_ROM_SIZE])
{
    if (!run_world_cartridge(m, world_cartridge) || m->wram[0] != 0x40 || m->wram[1] != 0) {
        fputs("VIP world guest assertion failed\n", stderr);
        return false;
    }
    memcpy(wrong, world_cartridge, sizeof(world_cartridge));
    wrong[WORLD_END_PAYLOAD] = 0;
    /* HALT advances PC by the instruction's two bytes. */
    const uint32_t failure_pc = CL_RESET_PC + 16u - WORLD_ROM_SIZE + WORLD_END_FAILURE + 2u;
    if (!run_world_cartridge(m, wrong) || m->cpu.pc != failure_pc ||
        m->wram[0] != 0 || m->wram[1] != 0) {
        fputs("VIP world wrong-value control missed the guest comparison\n", stderr);
        return false;
    }

    static const struct {
        uint32_t address;
        unsigned width;
    } unmapped[] = {
        {0x3d7fe, 2}, {0x3dc00, 2}, {0x3dbe1, 2}, {0x3dbe0, 1}, {0x3dbe0, 4}
    };
    for (size_t i = 0; i < sizeof(unmapped) / sizeof(unmapped[0]); ++i) {
        const uint32_t address = unmapped[i].address;
        const unsigned width = unmapped[i].width;
        uint32_t value;
        assert(!cl_devices_read(&m->devices, address, width, &value));
        assert(!cl_devices_write(&m->devices, address, width, 0xffff));
    }
    return true;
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
    if (!check_world_store(&m, rom))
        return 1;
    puts("Guest stereo, pad, VSU and VIP world witnesses passed");
    return 0;
}
