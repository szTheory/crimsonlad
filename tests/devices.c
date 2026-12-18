/* SPDX-License-Identifier: Apache-2.0 */
#include "diagnostic.h"
#include "machine.h"

#include <assert.h>
#include <inttypes.h>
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
        result.generation |= (uint32_t)cl_eye_pixel(vip, eye, 352, 16 + y) << (2u * y);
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

static void cell_point(unsigned cell, unsigned *x, unsigned *y)
{
    /* The left D-pad is a cross of arrows; the other ten are cells in a row. */
    static const unsigned arrow_x[] = { 60, 60, 8, 136 };
    static const unsigned arrow_y[] = { 120, 168, 150, 150 };
    if (cell < 4) {
        *x = arrow_x[cell];
        *y = arrow_y[cell];
    } else {
        *x = 150u + 20u * (cell - 4u);
        *y = 144;
    }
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
            unsigned x, y;
            cell_point(cell, &x, &y);
            assert(cl_eye_pixel(&m->devices.vip, CL_EYE_LEFT, x, y) == (cell == i ? 3u : 1u));
            assert(cl_eye_pixel(&m->devices.vip, CL_EYE_RIGHT, x, y) == (cell == i ? 3u : 1u));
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

static void check_arrow_orientation(cl_machine *m)
{
    /* Each held arrow must be narrow at its apex and wide at its base. */
    static const struct {
        uint16_t pad;
        unsigned apex_x, apex_y;
        unsigned outside_x, outside_y;
        unsigned base_x, base_y;
    } arrows[] = {
        { CL_PAD_LEFT_UP,    68,  84,  52,  84,  52, 120 },
        { CL_PAD_LEFT_DOWN,  68, 200,  52, 200,  52, 168 },
        { CL_PAD_LEFT_LEFT,   8, 150,   8, 128,  40, 128 },
        { CL_PAD_LEFT_RIGHT,136, 150, 136, 128, 104, 128 },
    };
    for (unsigned i = 0; i < sizeof(arrows) / sizeof(arrows[0]); ++i) {
        cl_set_pad(&m->devices.pad, arrows[i].pad);
        assert(cl_run(m, CL_FRAME_CLOCKS * 2u) == CL_RUN_BUDGET);
        assert(cl_eye_pixel(&m->devices.vip, CL_EYE_LEFT,
                            arrows[i].apex_x, arrows[i].apex_y) == 3u);
        assert(cl_eye_pixel(&m->devices.vip, CL_EYE_LEFT,
                            arrows[i].outside_x, arrows[i].outside_y) == 0u);
        assert(cl_eye_pixel(&m->devices.vip, CL_EYE_LEFT,
                            arrows[i].base_x, arrows[i].base_y) == 3u);
    }
    cl_set_pad(&m->devices.pad, 0);
    assert(cl_run(m, CL_FRAME_CLOCKS * 2u) == CL_RUN_BUDGET);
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
    VIP_WITNESS_ROM_SIZE = 1024,
    WORLD_END_PAYLOAD = 0x12,
    WORLD_END_FAILURE = 0x28
};

/* Original reset witness. Ignore the reserved header bits 4 and 5 on readback. */
#define WORD(value) (uint8_t)(value), (uint8_t)((value) >> 8)
static const uint8_t world_cartridge[VIP_WITNESS_ROM_SIZE] = {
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
    [VIP_WITNESS_ROM_SIZE - 16] = WORD(0xabff), WORD(0xfc10) /* Reset jumps to offset 0. */
};
enum {
    CHARACTER_CLEAR_DISPLACEMENT = 0x6a,
    CHARACTER_CLEAR_FAILURE = 0x74
};

/* MOVHI/ORI form a full bank address. A separate ORI seeds its expected value. */
#define CHARACTER_SETUP(high, low, base, reg, value) \
    WORD(0xbc00 | ((base) << 5)), WORD(high), \
    WORD(0xb000 | ((base) << 5) | (base)), WORD(low), \
    WORD(0xb000 | ((reg) << 5)), WORD(value)
/* LD.H to r9, then CMP and BE over the failure HALT. */
#define CHARACTER_COMPARE(base, expected) \
    WORD(0xc520 | (base)), WORD(0x0000), \
    WORD(0x0d20 | (expected)), WORD(0x8404), WORD(0x6800)
static const uint8_t character_cartridge[VIP_WITNESS_ROM_SIZE] = {
    CHARACTER_SETUP(0, 0x6000, 1, 5, 0x5aa5),
    CHARACTER_SETUP(0, 0xe000, 2, 6, 0x316b),
    CHARACTER_SETUP(1, 0x6000, 3, 7, 0x427c),
    CHARACTER_SETUP(1, 0xe000, 4, 8, 0x538d),
    WORD(0xd4a1), WORD(0x0000), /* ST.H r5, 0[r1] */
    WORD(0xd4c2), WORD(0x0000), /* ST.H r6, 0[r2] */
    WORD(0xd4e3), WORD(0x0000), /* ST.H r7, 0[r3] */
    WORD(0xd504), WORD(0x0000), /* ST.H r8, 0[r4] */
    CHARACTER_COMPARE(1, 5),
    CHARACTER_COMPARE(2, 6),
    CHARACTER_COMPARE(3, 7),
    CHARACTER_COMPARE(4, 8),
    WORD(0xd402),              /* ST.H r0, 0[r2] */
    [CHARACTER_CLEAR_DISPLACEMENT] = WORD(0x0000),
    CHARACTER_COMPARE(2, 0),
    CHARACTER_COMPARE(1, 5),
    CHARACTER_COMPARE(3, 7),
    CHARACTER_COMPARE(4, 8),
    WORD(0xbc20), WORD(0x0500), /* MOVHI 0500, r0, r1 (WRAM) */
    WORD(0xd4a1), WORD(0x0000), /* ST.H r5, 0[r1] (pass signature) */
    WORD(0x6800),
    [VIP_WITNESS_ROM_SIZE - 16] = WORD(0xabff), WORD(0xfc10) /* Reset jumps to offset 0. */
};
#undef CHARACTER_COMPARE
#undef CHARACTER_SETUP

enum {
    DRAWING_RESET_COMMAND = 0x1e,
    DRAWING_RESET_FAILURE = 0x30
};

static const uint8_t drawing_reset_cartridge[VIP_WITNESS_ROM_SIZE] = {
    WORD(0xbc20), WORD(0x0005), /* MOVHI 5, r0, r1 */
    WORD(0xb021), WORD(0xf800), /* ORI f800, r1, r1 (VIP registers) */
    WORD(0xb040), WORD(0xe01f), /* ORI e01f, r0, r2 (drawing and display flags) */
    WORD(0xd441), WORD(0x0002), /* ST.H r2, 2[r1] (INTENB) */
    WORD(0xc461), WORD(0x0002), /* LD.H 2[r1], r3 */
    WORD(0xb463), WORD(0xffff), /* ANDI ffff, r3, r3 (remove sign extension) */
    WORD(0x0c62), WORD(0x8404), /* CMP r2, r3; BE +4 */
    WORD(0x6800),
    [DRAWING_RESET_COMMAND] = WORD(0x4081), /* MOV 1, r4 */
    WORD(0xd481), WORD(0x0042), /* ST.H r4, 42[r1] (XPCTRL) */
    WORD(0xc461), WORD(0x0002), /* LD.H 2[r1], r3 */
    WORD(0xb0a0), WORD(0x001f), /* ORI 001f, r0, r5 (display flags only) */
    WORD(0x0c65), WORD(0x8404), /* CMP r5, r3; BE +4 */
    [DRAWING_RESET_FAILURE] = WORD(0x6800),
    WORD(0xbc20), WORD(0x0500), /* MOVHI 0500, r0, r1 (WRAM) */
    WORD(0xd4a1), WORD(0x0000), /* ST.H r5, 0[r1] (pass signature) */
    WORD(0x6800),
    [VIP_WITNESS_ROM_SIZE - 16] = WORD(0xabff), WORD(0xfc10)
};

enum { REST_CLEAR_OFFSET = 0x28, REST_CLEAR_CLOCK = 21 };

static const uint8_t rest_cartridge[VIP_WITNESS_ROM_SIZE] = {
    WORD(0xbc20), WORD(0x0005), /* MOVHI 5, r0, r1 */
    WORD(0xb021), WORD(0xf800), /* ORI f800, r1, r1 (VIP registers) */
    WORD(0xb040), WORD(0x0011), /* ORI 0011, r0, r2 */
    WORD(0xd441), WORD(0x0024), /* ST.H r2, 24[r1] (BRTA) */
    WORD(0xb040), WORD(0x0022), /* ORI 0022, r0, r2 */
    WORD(0xd441), WORD(0x0026), /* ST.H r2, 26[r1] (BRTB) */
    WORD(0xb040), WORD(0x0033), /* ORI 0033, r0, r2 */
    WORD(0xd441), WORD(0x0028), /* ST.H r2, 28[r1] (BRTC) */
    WORD(0xb040), WORD(0xab95), /* ORI ab95, r0, r2 */
    WORD(0xd441), WORD(0x002a), /* ST.H r2, 2a[r1] (REST) */
    [REST_CLEAR_OFFSET] = WORD(0xd401), WORD(0x002a), /* ST.H r0, 2a[r1] */
    WORD(0x6800),
    [VIP_WITNESS_ROM_SIZE - 16] = WORD(0xabff), WORD(0xfc10)
};

/* Load the palette, mask undefined bits, then skip HALT on equality. */
#define GPLT_COMPARE(offset, expected) \
    WORD(0xc461), WORD(offset), \
    WORD(0xb463), WORD(0x00fc), \
    WORD(0x0c60 | (expected)), WORD(0x8404)
static const uint8_t gplt0_cartridge[VIP_WITNESS_ROM_SIZE] = {
    WORD(0xbc20), WORD(0x0005), /* MOVHI 5, r0, r1 */
    WORD(0xb021), WORD(0xf800), /* ORI f800, r1, r1 (VIP registers) */
    WORD(0xb040), WORD(0x1234), /* ORI 1234, r0, r2 */
    WORD(0xd441), WORD(0x0002), /* ST.H r2, 2[r1] (INTENB sentinel) */
    WORD(0xb040), WORD(0xa5e7), /* ORI a5e7, r0, r2 (defined bits e4) */
    WORD(0xd441), WORD(0x0060), /* ST.H r2, 60[r1] (GPLT0) */
    WORD(0xb080), WORD(0x00e4), /* ORI e4, r0, r4 */
    GPLT_COMPARE(0x0060, 4), WORD(0x6800),
    WORD(0xb040), WORD(0x0018), /* ORI 18, r0, r2 */
    WORD(0xd441), WORD(0x0060), /* ST.H r2, 60[r1] (GPLT0) */
    GPLT_COMPARE(0x0060, 2), WORD(0x6800),
    WORD(0xd401), WORD(0x0060), /* ST.H r0, 60[r1] (GPLT0 overwrite) */
    GPLT_COMPARE(0x0060, 0), WORD(0x6800),
    WORD(0xbc20), WORD(0x0500), /* MOVHI 0500, r0, r1 (WRAM) */
    WORD(0xd481), WORD(0x0000), /* ST.H r4, 0[r1] (pass signature) */
    WORD(0x6800),
    [VIP_WITNESS_ROM_SIZE - 16] = WORD(0xabff), WORD(0xfc10)
};

static const uint8_t gplt1_cartridge[VIP_WITNESS_ROM_SIZE] = {
    WORD(0xbc20), WORD(0x0005), /* MOVHI 5, r0, r1 */
    WORD(0xb021), WORD(0xf800), /* ORI f800, r1, r1 (VIP registers) */
    WORD(0xb040), WORD(0x1234), /* INTENB sentinel */
    WORD(0xd441), WORD(0x0002),
    WORD(0xb080), WORD(0x00e4), /* GPLT0 mapping in r4 */
    WORD(0xd481), WORD(0x0060),
    WORD(0xb0a0), WORD(0x0078), /* Expected GPLT1 mapping in r5 */
    WORD(0xb040), WORD(0xa57b), /* Set defined and undefined GPLT1 bits */
    WORD(0xd441), WORD(0x0062),
    GPLT_COMPARE(0x0060, 4), WORD(0x6800),
    GPLT_COMPARE(0x0062, 5), WORD(0x6800),
    WORD(0xd401), WORD(0x0062), /* ST.H r0, 62[r1] (GPLT1 overwrite) */
    GPLT_COMPARE(0x0062, 0), WORD(0x6800),
    GPLT_COMPARE(0x0060, 4), WORD(0x6800),
    WORD(0xbc20), WORD(0x0500), /* MOVHI 0500, r0, r1 (WRAM) */
    WORD(0xd481), WORD(0x0000), /* ST.H r4, 0[r1] (pass signature) */
    WORD(0x6800),
    [VIP_WITNESS_ROM_SIZE - 16] = WORD(0xabff), WORD(0xfc10)
};
#undef GPLT_COMPARE

/* Byte offsets of the instructions that the controls patch or expect to halt. */
enum {
    BOOT_JPLT0_DISPLACEMENT = 62,
    BOOT_SPT2_STORE = 116,
    BOOT_GPLT2_FAILURE = 144,
    BOOT_SPT2_FAILURE = 306,
    BOOT_GPLT3_CLEAR = 330,
    BOOT_GPLT3_CLEAR_FAILURE = 396
};

#define BOOT_STORE(value, offset) \
    WORD(0xb040), WORD(value), /* ORI value, r0, r2 */ \
    WORD(0xd441), WORD(offset) /* ST.H r2, offset[r1] */
#define BOOT_CLEAR(offset) WORD(0xd401), WORD(offset) /* ST.H r0, offset[r1] */
/* Load a register, mask undefined bits, then skip the following HALT on equality. */
#define BOOT_COMPARE(offset, mask, reg) \
    WORD(0xc461), WORD(offset), \
    WORD(0xb463), WORD(mask), \
    WORD(0x0c60 | (reg)), WORD(0x8404)
#define BOOT_EXPECT(value, offset, mask) \
    WORD(0xb080), WORD(value), /* ORI value, r0, r4 */ \
    BOOT_COMPARE(offset, mask, 4), WORD(0x6800)

/* Sentinels, then write all, compare all, clear all and compare all again.
   SPT values set bits 9 and 8. Palette, BKCOL and SPT values also set
   undefined bits. */
static const uint8_t boot_registers_cartridge[VIP_WITNESS_ROM_SIZE] = {
    WORD(0xbc20), WORD(0x0005), /* MOVHI 5, r0, r1 */
    WORD(0xb021), WORD(0xf800), /* ORI f800, r1, r1 (VIP registers) */
    BOOT_STORE(0x1234, 0x0002), /* INTENB */
    BOOT_STORE(0x0011, 0x0024), /* BRTA */
    BOOT_STORE(0xa5e7, 0x0060), /* GPLT0 */
    BOOT_STORE(0xa57b, 0x0062), /* GPLT1 */

    BOOT_STORE(0xa51f, 0x0064), /* GPLT2 */
    BOOT_STORE(0xa52f, 0x0066), /* GPLT3 */
    BOOT_STORE(0xa543, 0x0068), /* JPLT0 */
    BOOT_STORE(0xa557, 0x006a), /* JPLT1 */
    BOOT_STORE(0xa59b, 0x006c), /* JPLT2 */
    BOOT_STORE(0xa5cf, 0x006e), /* JPLT3 */
    BOOT_STORE(0xa506, 0x0070), /* BKCOL */
    BOOT_STORE(0xff11, 0x0048), /* SPT0 */
    BOOT_STORE(0xff22, 0x004a), /* SPT1 */
    WORD(0xb040), WORD(0xff33),
    [BOOT_SPT2_STORE] = WORD(0xd441), WORD(0x004c), /* SPT2 */
    BOOT_STORE(0xff44, 0x004e), /* SPT3 */

    BOOT_EXPECT(0x001c, 0x0064, 0x00fc),
    BOOT_EXPECT(0x002c, 0x0066, 0x00fc),
    BOOT_EXPECT(0x0040, 0x0068, 0x00fc),
    BOOT_EXPECT(0x0054, 0x006a, 0x00fc),
    BOOT_EXPECT(0x0098, 0x006c, 0x00fc),
    BOOT_EXPECT(0x00cc, 0x006e, 0x00fc),
    BOOT_EXPECT(0x0002, 0x0070, 0x0003),
    BOOT_EXPECT(0x0311, 0x0048, 0x03ff),
    BOOT_EXPECT(0x0322, 0x004a, 0x03ff),
    BOOT_EXPECT(0x0333, 0x004c, 0x03ff),
    BOOT_EXPECT(0x0344, 0x004e, 0x03ff),

    BOOT_CLEAR(0x0064),
    [BOOT_GPLT3_CLEAR] = BOOT_CLEAR(0x0066),
    BOOT_CLEAR(0x0068),
    BOOT_CLEAR(0x006a),
    BOOT_CLEAR(0x006c),
    BOOT_CLEAR(0x006e),
    BOOT_CLEAR(0x0070),
    BOOT_CLEAR(0x0048),
    BOOT_CLEAR(0x004a),
    BOOT_CLEAR(0x004c),
    BOOT_CLEAR(0x004e),

    BOOT_COMPARE(0x0064, 0x00fc, 0), WORD(0x6800),
    BOOT_COMPARE(0x0066, 0x00fc, 0), WORD(0x6800),
    BOOT_COMPARE(0x0068, 0x00fc, 0), WORD(0x6800),
    BOOT_COMPARE(0x006a, 0x00fc, 0), WORD(0x6800),
    BOOT_COMPARE(0x006c, 0x00fc, 0), WORD(0x6800),
    BOOT_COMPARE(0x006e, 0x00fc, 0), WORD(0x6800),
    BOOT_COMPARE(0x0070, 0x0003, 0), WORD(0x6800),
    BOOT_COMPARE(0x0048, 0x03ff, 0), WORD(0x6800),
    BOOT_COMPARE(0x004a, 0x03ff, 0), WORD(0x6800),
    BOOT_COMPARE(0x004c, 0x03ff, 0), WORD(0x6800),
    BOOT_COMPARE(0x004e, 0x03ff, 0), WORD(0x6800),

    BOOT_EXPECT(0x1234, 0x0002, 0xffff), /* INTENB */
    BOOT_EXPECT(0x0011, 0x0024, 0x00ff), /* BRTA */
    BOOT_EXPECT(0x00e4, 0x0060, 0x00fc), /* GPLT0 */
    BOOT_EXPECT(0x0078, 0x0062, 0x00fc), /* GPLT1 */
    WORD(0xbc20), WORD(0x0500), /* MOVHI 0500, r0, r1 (WRAM) */
    WORD(0xd481), WORD(0x0000), /* ST.H r4, 0[r1] (pass signature) */
    WORD(0x6800),
    [VIP_WITNESS_ROM_SIZE - 16] = WORD(0xabff), WORD(0xfc10)
};
#undef BOOT_EXPECT
#undef BOOT_COMPARE
#undef BOOT_CLEAR
#undef BOOT_STORE
enum {
    COLUMN_STORE_DISPLACEMENT = 54,
    COLUMN_COMPARE_FAILURE = 84
};

/* Sentinels, then store 512 distinct halfwords across the column table and
   read each one back. */
static const uint8_t column_cartridge[VIP_WITNESS_ROM_SIZE] = {
    WORD(0xbc20), WORD(0x0005), /* MOVHI 5, r0, r1 */
    WORD(0xb021), WORD(0xf800), /* ORI f800, r1, r1 (VIP registers) */
    WORD(0xb040), WORD(0x1234), /* ORI 1234, r0, r2 */
    WORD(0xd441), WORD(0x0002), /* ST.H r2, 2[r1] (INTENB sentinel) */
    WORD(0xbc20), WORD(0x0003), /* MOVHI 3, r0, r1 */
    WORD(0xb021), WORD(0xdbfe), /* ORI dbfe, r1, r1 (last world table halfword) */
    WORD(0xb040), WORD(0x5a5a), /* ORI 5a5a, r0, r2 */
    WORD(0xd441), WORD(0x0000), /* ST.H r2, 0[r1] (world table sentinel) */
    WORD(0xbc20), WORD(0x0003), /* MOVHI 3, r0, r1 */
    WORD(0xb021), WORD(0xdc00), /* ORI dc00, r1, r1 (column table base) */
    WORD(0xbca0), WORD(0x0003), /* MOVHI 3, r0, r5 */
    WORD(0xb0a5), WORD(0xe000), /* ORI e000, r5, r5 (column table end) */
    WORD(0xb040), WORD(0x1000), /* ORI 1000, r0, r2 (first value) */
    WORD(0xd441), WORD(0x0000), /* ST.H r2, 0[r1] */
    WORD(0x4422),               /* ADD 2, r1 */
    WORD(0x4441),               /* ADD 1, r2 */
    WORD(0x0c25),               /* CMP r5, r1 */
    WORD(0x95f6),               /* BNE -10 */
    WORD(0xbc20), WORD(0x0003), /* MOVHI 3, r0, r1 */
    WORD(0xb021), WORD(0xdc00), /* ORI dc00, r1, r1 */
    WORD(0xb040), WORD(0x1000), /* ORI 1000, r0, r2 */
    WORD(0xc461), WORD(0x0000), /* LD.H 0[r1], r3 */
    WORD(0x0c62), WORD(0x8404), /* CMP r2, r3; BE +4 */
    [COLUMN_COMPARE_FAILURE] = WORD(0x6800), /* HALT on mismatch */
    WORD(0x4422),               /* ADD 2, r1 */
    WORD(0x4441),               /* ADD 1, r2 */
    WORD(0x0c25),               /* CMP r5, r1 */
    WORD(0x95f0),               /* BNE -16 */
    WORD(0xbc20), WORD(0x0500), /* MOVHI 0500, r0, r1 (WRAM) */
    WORD(0xd441), WORD(0x0000), /* ST.H r2, 0[r1] (pass signature 0x1200) */
    WORD(0x6800),
    [VIP_WITNESS_ROM_SIZE - 16] = WORD(0xabff), WORD(0xfc10)
};
enum {
    BUS_ROM_CONSTANT = VIP_WITNESS_ROM_SIZE - 56, /* Where 0xffffffc8 mirrors to. */
    BUS_ROM_ADDRESS_HIGH = 2,
    BUS_ROM_STORE = 16,
    BUS_CHARACTER_STORE = 50,
    BUS_CHARACTER_FAILURE = 62,
    BUS_SECOND_STORE = 94,
    BUS_SECOND_FAILURE = 106
};

/* Store to a ROM address, then word and byte access to character RAM. */
static const uint8_t bus_cartridge[VIP_WITNESS_ROM_SIZE] = {
    WORD(0xbc20), WORD(0xffff), /* MOVHI ffff, r0, r1 */
    WORD(0xb021), WORD(0xffc8), /* ORI ffc8, r1, r1 (ROM address ffffffc8) */
    WORD(0xbc40), WORD(0x1357), /* MOVHI 1357, r0, r2 */
    WORD(0xb042), WORD(0x2468), /* ORI 2468, r2, r2 */
    [BUS_ROM_STORE] = WORD(0xdc41), WORD(0x0000), /* ST.W r2, 0[r1] */
    WORD(0xcc61), WORD(0x0000), /* LD.W 0[r1], r3 */
    WORD(0xbc80), WORD(0x89ab), /* MOVHI 89ab, r0, r4 */
    WORD(0xb084), WORD(0xcdef), /* ORI cdef, r4, r4 (ROM constant) */
    WORD(0x0c64), WORD(0x8404), /* CMP r4, r3; BE +4 */
    WORD(0x6800),
    WORD(0xb020), WORD(0xffc8), /* ORI ffc8, r0, r1 (character RAM) */
    WORD(0xbc40), WORD(0xa55a), /* MOVHI a55a, r0, r2 */
    WORD(0xb042), WORD(0x3cc3), /* ORI 3cc3, r2, r2 */
    [BUS_CHARACTER_STORE] = WORD(0xdc41), WORD(0x0000), /* ST.W r2, 0[r1] */
    WORD(0xcc61), WORD(0x0000), /* LD.W 0[r1], r3 */
    WORD(0x0c62), WORD(0x8404), /* CMP r2, r3; BE +4 */
    [BUS_CHARACTER_FAILURE] = WORD(0x6800),
    WORD(0xb080), WORD(0x005a), /* ORI 005a, r0, r4 */
    WORD(0xd081), WORD(0x0001), /* ST.B r4, 1[r1] */
    WORD(0xc061), WORD(0x0001), /* LD.B 1[r1], r3 */
    WORD(0x0c64), WORD(0x8404), /* CMP r4, r3; BE +4 */
    WORD(0x6800),
    WORD(0xb020), WORD(0x6008), /* ORI 6008, r0, r1 (character RAM) */
    WORD(0xbc40), WORD(0x5ac3), /* MOVHI 5ac3, r0, r2 */
    WORD(0xb042), WORD(0x7e81), /* ORI 7e81, r2, r2 */
    [BUS_SECOND_STORE] = WORD(0xdc41), WORD(0x0000), /* ST.W r2, 0[r1] */
    WORD(0xcc61), WORD(0x0000), /* LD.W 0[r1], r3 */
    WORD(0x0c62), WORD(0x8404), /* CMP r2, r3; BE +4 */
    [BUS_SECOND_FAILURE] = WORD(0x6800),
    WORD(0xbc20), WORD(0x0500), /* MOVHI 0500, r0, r1 (WRAM) */
    WORD(0xd481), WORD(0x0000), /* ST.H r4, 0[r1] (pass signature) */
    WORD(0x6800),
    [BUS_ROM_CONSTANT] = WORD(0xcdef), WORD(0x89ab),
    [VIP_WITNESS_ROM_SIZE - 16] = WORD(0xabff), WORD(0xfc10)
};
enum {
    IDLE_CCR_VALUE = 18, IDLE_CCR_STORE = 20,
    IDLE_TCR_VALUE = 34, IDLE_TCR_STORE = 36,
    IDLE_LRV6_VALUE = 106, IDLE_LRV6_STORE = 108,
    IDLE_INT2_VALUE = 122, IDLE_INT2_STORE = 124,
    IDLE_EXTRA_STORE = 164, IDLE_EXTRA_DISPLACEMENT = 166
};

/* ORI value, r0, r2 and ST.B r2 to link or timer (r1) or sound (r3). */
#define IDLE_VALUE(value) WORD(0xb040), WORD(value)
#define LINK_STORE(offset) WORD(0xd041), WORD(offset)
#define SOUND_STORE(offset) WORD(0xd043), WORD(offset)

static const uint8_t idle_cartridge[VIP_WITNESS_ROM_SIZE] = {
    WORD(0xbc20), WORD(0x0200), /* MOVHI 0200, r0, r1 (link, timer and pad) */
    WORD(0xbc60), WORD(0x0100), /* MOVHI 0100, r0, r3 (VSU) */
    IDLE_VALUE(0x80), LINK_STORE(0x08), /* CDTR */
    IDLE_VALUE(0x14),
    [IDLE_CCR_STORE] = LINK_STORE(0x00), /* CCR: external-clock start */
    IDLE_VALUE(0xff), LINK_STORE(0x04), /* CCSR */
    IDLE_VALUE(0x00),
    [IDLE_TCR_STORE] = LINK_STORE(0x20), /* TCR */
    IDLE_VALUE(0x80), LINK_STORE(0x28), /* SCR */
    IDLE_VALUE(0x01), SOUND_STORE(0x580), /* SSTOP */
    IDLE_VALUE(0x00), SOUND_STORE(0x580),
    IDLE_VALUE(0x00), SOUND_STORE(0x404), /* LRV, channels 1 to 6 */
    IDLE_VALUE(0x00), SOUND_STORE(0x444),
    IDLE_VALUE(0x00), SOUND_STORE(0x484),
    IDLE_VALUE(0x00), SOUND_STORE(0x4c4),
    IDLE_VALUE(0x00), SOUND_STORE(0x504),
    IDLE_VALUE(0x00),
    [IDLE_LRV6_STORE] = SOUND_STORE(0x544),
    IDLE_VALUE(0x00), SOUND_STORE(0x400), /* INT, channels 1 to 6 */
    IDLE_VALUE(0x00),
    [IDLE_INT2_STORE] = SOUND_STORE(0x440),
    IDLE_VALUE(0x00), SOUND_STORE(0x480),
    IDLE_VALUE(0x00), SOUND_STORE(0x4c0),
    IDLE_VALUE(0x00), SOUND_STORE(0x500),
    IDLE_VALUE(0x00), SOUND_STORE(0x540),
    IDLE_VALUE(0x00),
    [IDLE_EXTRA_STORE] = LINK_STORE(0x04), /* CCSR again; a control moves it to CCR */
    WORD(0xb080), WORD(0x005a), /* ORI 005a, r0, r4 */
    WORD(0xbc20), WORD(0x0500), /* MOVHI 0500, r0, r1 (WRAM) */
    WORD(0xd481), WORD(0x0000), /* ST.H r4, 0[r1] (pass signature) */
    WORD(0x6800),
    [VIP_WITNESS_ROM_SIZE - 16] = WORD(0xabff), WORD(0xfc10)
};
#undef SOUND_STORE
#undef LINK_STORE
#undef IDLE_VALUE
#undef WORD

static bool run_vip_cartridge(cl_machine *m, const uint8_t rom[static VIP_WITNESS_ROM_SIZE],
                              uint32_t clocks, const char *name)
{
    if (cl_load(m, rom, VIP_WITNESS_ROM_SIZE) != CL_CART_OK) {
        fprintf(stderr, "VIP %s cartridge refused\n", name);
        return false;
    }
    const cl_run_result stop = cl_run(m, clocks);
    if (stop != CL_RUN_BUDGET) {
        fprintf(stderr, "VIP %s witness: %s\n", name, cl_run_result_name(stop));
        return false;
    }
    return m->cpu.halted;
}

static bool check_world_store(cl_machine *m, uint8_t wrong[static VIP_WITNESS_ROM_SIZE])
{
    if (!run_vip_cartridge(m, world_cartridge, 600, "world") || m->wram[0] != 0x40 || m->wram[1] != 0) {
        fputs("VIP world guest assertion failed\n", stderr);
        return false;
    }
    memcpy(wrong, world_cartridge, sizeof(world_cartridge));
    wrong[WORLD_END_PAYLOAD] = 0;
    /* HALT advances PC by the instruction's two bytes. */
    const uint32_t failure_pc = CL_RESET_PC + 16u - VIP_WITNESS_ROM_SIZE + WORLD_END_FAILURE + 2u;
    if (!run_vip_cartridge(m, wrong, 600, "world") || m->cpu.pc != failure_pc ||
        m->wram[0] != 0 || m->wram[1] != 0) {
        fputs("VIP world wrong-value control missed the guest comparison\n", stderr);
        return false;
    }

    static const struct {
        uint32_t address;
        unsigned width;
    } unmapped[] = {
        {0x3d7fe, 2}, {0x3dbe1, 2}, {0x3dbe0, 1}, {0x3dbe0, 4}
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

static bool check_column_store(cl_machine *m, uint8_t wrong[static VIP_WITNESS_ROM_SIZE])
{
    /* The two 512-element loops need roughly 12000 clocks. */
    if (!run_vip_cartridge(m, column_cartridge, 30000, "column table") ||
        m->wram[0] != 0 || m->wram[1] != 0x12) {
        fputs("VIP column table guest assertion failed\n", stderr);
        return false;
    }
    uint32_t value;
    assert(cl_devices_read(&m->devices, 0x3dbfe, 2, &value) && value == 0x5a5a);
    assert(cl_devices_read(&m->devices, 0x5f802, 2, &value) && value == 0x1234);

    static const struct {
        uint32_t address;
        unsigned width;
    } unmapped[] = {
        {0x3dc00, 1}, {0x3dc00, 4}, {0x3dc01, 2}, {0x3dfff, 1}, {0x3dfff, 2}, {0x3e000, 2}
    };
    for (size_t i = 0; i < sizeof(unmapped) / sizeof(unmapped[0]); ++i) {
        const uint32_t address = unmapped[i].address;
        const unsigned width = unmapped[i].width;
        assert(!cl_devices_read(&m->devices, address, width, &value));
        assert(!cl_devices_write(&m->devices, address, width, 0xffff));
    }

    memcpy(wrong, column_cartridge, sizeof(column_cartridge));
    wrong[COLUMN_STORE_DISPLACEMENT] = 0xfe; /* Displacement -2: every store lands one low. */
    wrong[COLUMN_STORE_DISPLACEMENT + 1] = 0xff;
    const uint32_t failure_pc = CL_RESET_PC + 16u - VIP_WITNESS_ROM_SIZE +
                                COLUMN_COMPARE_FAILURE + 2u;
    if (!run_vip_cartridge(m, wrong, 30000, "column table") || m->cpu.pc != failure_pc ||
        m->wram[0] != 0 || m->wram[1] != 0) {
        fputs("VIP column table redirected store missed the guest comparison\n", stderr);
        return false;
    }
    return true;
}

static bool check_bus_rules(cl_machine *m, uint8_t wrong[static VIP_WITNESS_ROM_SIZE])
{
    static const uint8_t constant[] = {0xef, 0xcd, 0xab, 0x89};
    if (!run_vip_cartridge(m, bus_cartridge, 600, "bus") ||
        m->wram[0] != 0x5a || m->wram[1] != 0 ||
        memcmp(bus_cartridge + BUS_ROM_CONSTANT, constant, sizeof(constant)) != 0) {
        fputs("ROM write and direct VRAM guest assertion failed\n", stderr);
        return false;
    }
    const uint32_t start = CL_RESET_PC + 16u - VIP_WITNESS_ROM_SIZE;

    /* The same store outside the ROM region stops at its own PC. */
    static const uint8_t regions[] = {0x04, 0x06};
    for (size_t i = 0; i < sizeof(regions) / sizeof(regions[0]); ++i) {
        memcpy(wrong, bus_cartridge, sizeof(bus_cartridge));
        wrong[BUS_ROM_ADDRESS_HIGH] = 0x00;
        wrong[BUS_ROM_ADDRESS_HIGH + 1] = regions[i];
        assert(cl_load(m, wrong, VIP_WITNESS_ROM_SIZE) == CL_CART_OK);
        if (cl_run(m, 600) != CL_RUN_UNMAPPED_BUS || m->cpu.pc != start + BUS_ROM_STORE ||
            m->wram[0] != 0 || m->wram[1] != 0) {
            fputs("Unmapped region store control did not stop at the store\n", stderr);
            return false;
        }
    }

    static const struct {
        unsigned store;
        unsigned failure;
    } dropped[] = {
        {BUS_CHARACTER_STORE, BUS_CHARACTER_FAILURE},
        {BUS_SECOND_STORE, BUS_SECOND_FAILURE}
    };
    for (size_t i = 0; i < sizeof(dropped) / sizeof(dropped[0]); ++i) {
        memcpy(wrong, bus_cartridge, sizeof(bus_cartridge));
        memset(wrong + dropped[i].store, 0, 4); /* Two MOV r0, r0. */
        if (!run_vip_cartridge(m, wrong, 600, "bus") ||
            m->cpu.pc != start + dropped[i].failure + 2u ||
            m->wram[0] != 0 || m->wram[1] != 0) {
            fputs("Dropped character store control missed the guest comparison\n", stderr);
            return false;
        }
    }
    return true;
}

static bool check_character_store(cl_machine *m, uint8_t wrong[static VIP_WITNESS_ROM_SIZE])
{
    if (!run_vip_cartridge(m, character_cartridge, 600, "character") ||
        m->wram[0] != 0xa5 || m->wram[1] != 0x5a) {
        fputs("VIP character storage assertion failed\n", stderr);
        return false;
    }
    memcpy(wrong, character_cartridge, sizeof(character_cartridge));
    wrong[CHARACTER_CLEAR_DISPLACEMENT] = 2;
    const uint32_t failure_pc = CL_RESET_PC + 16u - VIP_WITNESS_ROM_SIZE +
                                CHARACTER_CLEAR_FAILURE + 2u;
    if (!run_vip_cartridge(m, wrong, 600, "character") || m->cpu.pc != failure_pc ||
        m->wram[0] != 0 || m->wram[1] != 0) {
        fputs("VIP character redirected clear missed the guest comparison\n", stderr);
        return false;
    }

    static const struct {
        uint32_t address;
        uint32_t expected;
    } boundaries[] = {
        {0x00000, 0x1111}, {0x05ffe, 0x2222}, {0x06000, 0xa105}, {0x07ffe, 0xfedc},
        {0x08000, 0x3333}, {0x0dffe, 0x4444}, {0x0e000, 0xa206}, {0x0fffe, 0xabcd},
        {0x10000, 0x5555}, {0x15ffe, 0x6666}, {0x16000, 0xa307}, {0x17ffe, 0x9876},
        {0x18000, 0x7777}, {0x1dffe, 0x8888}, {0x1e000, 0xa408}, {0x1fffe, 0xcdef}
    };
    for (size_t i = 0; i < sizeof(boundaries) / sizeof(boundaries[0]); ++i) {
        assert(cl_devices_write(&m->devices, boundaries[i].address, 2, boundaries[i].expected));
    }
    for (size_t i = 0; i < sizeof(boundaries) / sizeof(boundaries[0]); ++i) {
        uint32_t value;
        assert(cl_devices_read(&m->devices, boundaries[i].address, 2, &value));
        assert(value == boundaries[i].expected);
    }

    static const struct {
        uint32_t address;
        unsigned width;
    } unmapped[] = {
        {0x00001, 2}, {0x00002, 4},
        {0x05ffe, 4}, {0x06001, 2}, {0x07fff, 2},
        {0x0dffe, 4}, {0x0e001, 2}, {0x0ffff, 2},
        {0x15ffe, 4}, {0x16001, 2}, {0x17fff, 2},
        {0x1dffe, 4}, {0x1e001, 2}, {0x1ffff, 2},
        {0x20000, 2}, {0x78000, 2}
    };
    for (size_t i = 0; i < sizeof(unmapped) / sizeof(unmapped[0]); ++i) {
        const uint32_t address = unmapped[i].address;
        const unsigned width = unmapped[i].width;
        uint32_t value;
        assert(!cl_devices_read(&m->devices, address, width, &value));
        assert(!cl_devices_write(&m->devices, address, width, 0xffff));
    }

    /* Aligned byte and word access reaches framebuffer and character data. */
    static const uint32_t direct[] = {0x00100, 0x06100};
    for (size_t i = 0; i < sizeof(direct) / sizeof(direct[0]); ++i) {
        uint32_t value;
        assert(cl_devices_write(&m->devices, direct[i], 4, UINT32_C(0x44332211)));
        assert(cl_devices_read(&m->devices, direct[i], 4, &value));
        assert(value == UINT32_C(0x44332211));
        assert(cl_devices_write(&m->devices, direct[i] + 1u, 1, 0xa7));
        assert(cl_devices_read(&m->devices, direct[i] + 1u, 1, &value) && value == 0xa7);
        assert(cl_devices_read(&m->devices, direct[i], 4, &value));
        assert(value == UINT32_C(0x4433a711));
    }
    return true;
}

static bool check_drawing_reset(cl_machine *m, uint8_t wrong[static VIP_WITNESS_ROM_SIZE])
{
    if (!run_vip_cartridge(m, drawing_reset_cartridge, 600, "drawing reset") ||
        m->wram[0] != 0x1f || m->wram[1] != 0) {
        fputs("VIP drawing reset guest assertion failed\n", stderr);
        return false;
    }
    memcpy(wrong, drawing_reset_cartridge, sizeof(drawing_reset_cartridge));
    wrong[DRAWING_RESET_COMMAND] = 0x80; /* MOV 0, r4. Retain the same XPCTRL store. */
    const uint32_t failure_pc = CL_RESET_PC + 16u - VIP_WITNESS_ROM_SIZE +
                                DRAWING_RESET_FAILURE + 2u;
    if (!run_vip_cartridge(m, wrong, 600, "drawing reset") || m->cpu.pc != failure_pc ||
        m->wram[0] != 0 || m->wram[1] != 0) {
        fputs("VIP drawing reset clear-bit control missed the guest comparison\n", stderr);
        return false;
    }

    uint32_t value;
    /* The current guest cannot raise drawing events. Seed them at the device boundary. */
    m->devices.vip.pending = 0xe01f;
    assert(!cl_devices_write(&m->devices, 0x5f842, 1, 1));
    assert(!cl_devices_write(&m->devices, 0x5f842, 4, 1));
    assert(!cl_devices_write(&m->devices, 0x5f843, 2, 1));
    assert(!cl_devices_read(&m->devices, 0x5f842, 2, &value));
    assert(cl_devices_read(&m->devices, 0x5f800, 2, &value) && value == 0xe01f);
    assert(cl_devices_read(&m->devices, 0x5f802, 2, &value) && value == 0xe01f);
    /* Only the low halfword of the CPU value reaches this register. */
    assert(cl_devices_write(&m->devices, 0x5f842, 2, 0xffff0001));
    assert(cl_devices_read(&m->devices, 0x5f800, 2, &value) && value == 0x001f);
    assert(cl_devices_read(&m->devices, 0x5f802, 2, &value) && value == 0x001f);
    /* Any halfword is accepted. With the reset strobe set, XPEN stays clear. */
    assert(cl_devices_write(&m->devices, 0x5f842, 2, 3));
    assert(cl_devices_read(&m->devices, 0x5f840, 2, &value) && (value & 0x0002u) == 0);
    return true;
}

static void check_rest(cl_machine *m)
{
    static const uint8_t brightness[] = {0x11, 0x22, 0x33};
    const uint32_t clear_pc = CL_RESET_PC + 16u - VIP_WITNESS_ROM_SIZE + REST_CLEAR_OFFSET;
    assert(cl_load(m, rest_cartridge, sizeof(rest_cartridge)) == CL_CART_OK);
    assert(cl_run(m, REST_CLEAR_CLOCK) == CL_RUN_BUDGET);
    assert(m->cpu.pc == clear_pc && m->cpu.cycles_left == 0);
    assert(m->devices.vip.rest_duration == 0x95);
    assert(memcmp(m->devices.vip.brightness, brightness, sizeof(brightness)) == 0);

    assert(cl_run(m, 3) == CL_RUN_BUDGET);
    assert(m->cpu.pc == clear_pc + 4);
    assert(m->devices.vip.rest_duration == 0);
    assert(memcmp(m->devices.vip.brightness, brightness, sizeof(brightness)) == 0);

    assert(!cl_devices_write(&m->devices, 0x5f82a, 1, 0xff));
    assert(!cl_devices_write(&m->devices, 0x5f82a, 4, 0xff));
    assert(!cl_devices_write(&m->devices, 0x5f82b, 2, 0xff));
    assert(m->devices.vip.rest_duration == 0);
}

static bool check_gplt0(cl_machine *m)
{
    if (!run_vip_cartridge(m, gplt0_cartridge, 600, "GPLT0"))
        return false;
    if (m->wram[0] != 0xe4 || m->wram[1] != 0) {
        fprintf(stderr, "VIP GPLT0 guest comparison failed at PC=%08" PRIx32
                        " masked read=%08" PRIx32 "\n", m->cpu.pc - 2u, m->cpu.regs[3]);
        return false;
    }

    uint32_t value;
    assert(cl_devices_read(&m->devices, 0x5f802, 2, &value) && value == 0x1234);
    assert(m->devices.vip.control == 0 && m->devices.vip.pending == 0);
    assert(!cl_devices_read(&m->devices, 0x5f860, 1, &value));
    assert(!cl_devices_read(&m->devices, 0x5f860, 4, &value));
    assert(!cl_devices_read(&m->devices, 0x5f861, 2, &value));
    assert(!cl_devices_write(&m->devices, 0x5f860, 1, 0xff));
    assert(!cl_devices_write(&m->devices, 0x5f860, 4, 0xff));
    assert(!cl_devices_write(&m->devices, 0x5f861, 2, 0xff));
    assert(cl_devices_read(&m->devices, 0x5f860, 2, &value) && (value & 0xfcu) == 0);
    return true;
}

static bool check_gplt1(cl_machine *m)
{
    if (!run_vip_cartridge(m, gplt1_cartridge, 600, "GPLT1"))
        return false;
    if (m->wram[0] != 0xe4 || m->wram[1] != 0) {
        fprintf(stderr, "VIP GPLT1 guest comparison failed at PC=%08" PRIx32
                        " masked read=%08" PRIx32 "\n", m->cpu.pc - 2u, m->cpu.regs[3]);
        return false;
    }

    uint32_t value;
    assert(cl_devices_read(&m->devices, 0x5f802, 2, &value) && value == 0x1234);
    assert(m->devices.vip.control == 0 && m->devices.vip.pending == 0);
    assert(!cl_devices_read(&m->devices, 0x5f862, 1, &value));
    assert(!cl_devices_read(&m->devices, 0x5f862, 4, &value));
    assert(!cl_devices_read(&m->devices, 0x5f863, 2, &value));
    assert(!cl_devices_write(&m->devices, 0x5f862, 1, 0xff));
    assert(!cl_devices_write(&m->devices, 0x5f862, 4, 0xff));
    assert(!cl_devices_write(&m->devices, 0x5f863, 2, 0xff));
    assert(cl_devices_read(&m->devices, 0x5f862, 2, &value) && (value & 0xfcu) == 0);
    return true;
}

static bool expect_boot_failure(cl_machine *m, const uint8_t wrong[static VIP_WITNESS_ROM_SIZE],
                                unsigned failure, uint32_t masked_read, const char *name)
{
    /* HALT advances PC by the instruction's two bytes. */
    const uint32_t failure_pc = CL_RESET_PC + 16u - VIP_WITNESS_ROM_SIZE + failure + 2u;
    if (!run_vip_cartridge(m, wrong, 600, "boot register") || m->cpu.pc != failure_pc ||
        m->cpu.regs[3] != masked_read || m->wram[0] != 0 || m->wram[1] != 0) {
        fprintf(stderr, "VIP boot register %s control missed the guest comparison: PC=%08"
                        PRIx32 " masked read=%08" PRIx32 "\n",
                name, m->cpu.pc - 2u, m->cpu.regs[3]);
        return false;
    }
    return true;
}

/* The model reads undefined bits as zero, so each write mask is exact. */
static void check_boot_register_masks(cl_devices *d)
{
    static const struct { uint32_t address, mask; } registers[] = {
        {0x5f848, 0x03ff}, {0x5f84a, 0x03ff}, {0x5f84c, 0x03ff}, {0x5f84e, 0x03ff},
        {0x5f860, 0x00fc}, {0x5f862, 0x00fc}, {0x5f864, 0x00fc}, {0x5f866, 0x00fc},
        {0x5f868, 0x00fc}, {0x5f86a, 0x00fc}, {0x5f86c, 0x00fc}, {0x5f86e, 0x00fc},
        {0x5f870, 0x0003}
    };
    for (size_t i = 0; i < sizeof(registers) / sizeof(registers[0]); ++i) {
        uint32_t value;
        assert(cl_devices_write(d, registers[i].address, 2, UINT32_MAX));
        assert(cl_devices_read(d, registers[i].address, 2, &value));
        assert(value == registers[i].mask);
    }
}

static bool check_boot_registers(cl_machine *m, uint8_t wrong[static VIP_WITNESS_ROM_SIZE])
{
    if (!run_vip_cartridge(m, boot_registers_cartridge, 600, "boot register"))
        return false;
    if (m->wram[0] != 0x78 || m->wram[1] != 0) {
        fprintf(stderr, "VIP boot register guest comparison failed at PC=%08" PRIx32
                        " masked read=%08" PRIx32 "\n", m->cpu.pc - 2u, m->cpu.regs[3]);
        return false;
    }
    assert(m->devices.vip.control == 0 && m->devices.vip.pending == 0);

    static const struct {
        uint32_t address;
        uint32_t mask;
    } registers[] = {
        {0x5f864, 0x00fc}, {0x5f866, 0x00fc},
        {0x5f868, 0x00fc}, {0x5f86a, 0x00fc}, {0x5f86c, 0x00fc}, {0x5f86e, 0x00fc},
        {0x5f870, 0x0003},
        {0x5f848, 0x03ff}, {0x5f84a, 0x03ff}, {0x5f84c, 0x03ff}, {0x5f84e, 0x03ff}
    };
    const size_t register_count = sizeof(registers) / sizeof(registers[0]);
    uint32_t value;
    assert(cl_devices_write(&m->devices, 0x3d800, 2, 0x1357));
    assert(cl_devices_write(&m->devices, 0x06000, 2, 0x2468));
    for (size_t i = 0; i < register_count; ++i)
        assert(cl_devices_write(&m->devices, registers[i].address, 2, UINT32_C(0xffffffff)));
    for (size_t i = 0; i < register_count; ++i) {
        assert(cl_devices_read(&m->devices, registers[i].address, 2, &value));
        assert((value & registers[i].mask) == registers[i].mask);
    }

    static const struct {
        uint32_t address;
        unsigned width;
    } unmapped[] = {
        {0x5f844, 2}, {0x5f846, 2}, {0x5f850, 2}, {0x5f85e, 2}, {0x5f872, 2},
        {0x5f849, 2}, {0x5f84f, 2}, {0x5f861, 2}, {0x5f867, 2}, {0x5f869, 2},
        {0x5f86f, 2}, {0x5f871, 2},
        {0x5f848, 1}, {0x5f848, 4}, {0x5f860, 1}, {0x5f860, 4},
        {0x5f868, 1}, {0x5f868, 4}, {0x5f870, 1}, {0x5f870, 4}
    };
    for (size_t i = 0; i < sizeof(unmapped) / sizeof(unmapped[0]); ++i) {
        assert(!cl_devices_read(&m->devices, unmapped[i].address, unmapped[i].width, &value));
        assert(!cl_devices_write(&m->devices, unmapped[i].address, unmapped[i].width, 0));
    }

    for (size_t i = 0; i < register_count; ++i) {
        assert(cl_devices_read(&m->devices, registers[i].address, 2, &value));
        assert((value & registers[i].mask) == registers[i].mask);
    }
    assert(cl_devices_read(&m->devices, 0x5f860, 2, &value) && (value & 0xfcu) == 0xe4);
    assert(cl_devices_read(&m->devices, 0x5f862, 2, &value) && (value & 0xfcu) == 0x78);
    assert(cl_devices_read(&m->devices, 0x5f802, 2, &value) && value == 0x1234);
    assert(cl_devices_read(&m->devices, 0x5f824, 2, &value) && (value & 0xffu) == 0x11);
    assert(cl_devices_read(&m->devices, 0x3d800, 2, &value) && value == 0x1357);
    assert(cl_devices_read(&m->devices, 0x06000, 2, &value) && value == 0x2468);

    memcpy(wrong, boot_registers_cartridge, sizeof(boot_registers_cartridge));
    memset(wrong + BOOT_SPT2_STORE, 0, 4); /* Two MOV r0, r0. */
    if (!expect_boot_failure(m, wrong, BOOT_SPT2_FAILURE, 0, "dropped write"))
        return false;
    memcpy(wrong, boot_registers_cartridge, sizeof(boot_registers_cartridge));
    memset(wrong + BOOT_GPLT3_CLEAR, 0, 4);
    if (!expect_boot_failure(m, wrong, BOOT_GPLT3_CLEAR_FAILURE, 0x2c, "dropped overwrite"))
        return false;
    memcpy(wrong, boot_registers_cartridge, sizeof(boot_registers_cartridge));
    wrong[BOOT_JPLT0_DISPLACEMENT] = 0x64; /* GPLT2 */
    return expect_boot_failure(m, wrong, BOOT_GPLT2_FAILURE, 0x40, "aliased store");
}

static void check_idle_values(cl_devices *d)
{
    /* A value is accepted when it sets none of the refused bits, or has a
       required bit set. */
    static const struct {
        uint32_t address;
        unsigned refused_bits;
        unsigned required_bits;
        unsigned accepted;
    } registers[] = {
        {0x02000000, 0x04, 0x10, 192}, {0x02000004, 0x00, 0, 256},
        {0x02000008, 0x00, 0, 256}, {0x02000020, 0x01, 0, 128},
        {0x01000440, 0x80, 0, 128}, {0x01000480, 0x80, 0, 128},
        {0x010004c0, 0x80, 0, 128}, {0x01000500, 0x80, 0, 128},
        {0x01000540, 0x80, 0, 128}, {0x01000444, 0xff, 0, 1},
        {0x01000484, 0xff, 0, 1}, {0x010004c4, 0xff, 0, 1},
        {0x01000504, 0xff, 0, 1}, {0x01000544, 0xff, 0, 1}
    };
    for (size_t i = 0; i < sizeof(registers) / sizeof(registers[0]); ++i) {
        unsigned accepted = 0;
        for (unsigned value = 0; value < 256; ++value) {
            d->link_pending = false;
            const bool expected = (value & registers[i].refused_bits) == 0 ||
                                  (value & registers[i].required_bits) != 0;
            assert(cl_devices_write(d, registers[i].address, 1, value) == expected);
            accepted += expected;
        }
        assert(accepted == registers[i].accepted);
    }
    d->link_pending = false;
}

static bool check_idle_registers(cl_machine *m, uint8_t wrong[static VIP_WITNESS_ROM_SIZE])
{
    if (!run_vip_cartridge(m, idle_cartridge, 600, "idle register") ||
        m->wram[0] != 0x5a || m->wram[1] != 0) {
        fputs("Idle register guest assertion failed\n", stderr);
        return false;
    }

    static const struct {
        unsigned patch;
        uint8_t value;
        unsigned store;
    } controls[] = {
        {IDLE_CCR_VALUE, 0x04, IDLE_CCR_STORE},     /* Internal-clock start. */
        {IDLE_TCR_VALUE, 0x01, IDLE_TCR_STORE},     /* Timer enable. */
        {IDLE_INT2_VALUE, 0x80, IDLE_INT2_STORE},   /* Channel 2 output enable. */
        {IDLE_LRV6_VALUE, 0x01, IDLE_LRV6_STORE},   /* Channel 6 volume. */
        {IDLE_EXTRA_DISPLACEMENT, 0x00, IDLE_EXTRA_STORE} /* CCR 00 while pending. */
    };
    for (size_t i = 0; i < sizeof(controls) / sizeof(controls[0]); ++i) {
        memcpy(wrong, idle_cartridge, sizeof(idle_cartridge));
        wrong[controls[i].patch] = controls[i].value;
        assert(cl_load(m, wrong, VIP_WITNESS_ROM_SIZE) == CL_CART_OK);
        const uint32_t store_pc = CL_RESET_PC + 16u - VIP_WITNESS_ROM_SIZE + controls[i].store;
        if (cl_run(m, 600) != CL_RUN_UNMAPPED_BUS || m->cpu.pc != store_pc ||
            m->wram[0] != 0 || m->wram[1] != 0) {
            fprintf(stderr, "Idle register control %zu did not stop at its store\n", i);
            return false;
        }
    }

    cl_devices *d = &m->devices;
    cl_reset(m);
    check_idle_values(d);

    cl_reset(m);
    assert(cl_devices_write(d, 0x02000000, 1, 0x14));
    assert(!cl_devices_write(d, 0x02000000, 1, 0x00));
    assert(cl_devices_write(d, 0x02000000, 1, 0x10));
    assert(!cl_devices_write(d, 0x02000000, 1, 0x00));
    cl_reset(m);
    assert(cl_devices_write(d, 0x02000000, 1, 0x00));
    assert(!cl_devices_write(d, 0x02000000, 1, 0x04));
    assert(cl_devices_write(d, 0x02000000, 1, 0x00));

    uint32_t value;
    assert(!cl_devices_write(d, 0x02000000, 2, 0));
    assert(!cl_devices_write(d, 0x02000000, 4, 0));
    assert(!cl_devices_write(d, 0x01000440, 2, 0));
    assert(!cl_devices_write(d, 0x01000440, 4, 0));
    static const uint32_t unreadable[] = {
        0x02000000, 0x02000004, 0x02000008, 0x02000020, 0x01000440
    };
    for (size_t i = 0; i < sizeof(unreadable) / sizeof(unreadable[0]); ++i)
        assert(!cl_devices_read(d, unreadable[i], 1, &value));
    static const uint32_t unwritable[] = {0x0200000c, 0x02000018, 0x0200001c, 0x01000448};
    for (size_t i = 0; i < sizeof(unwritable) / sizeof(unwritable[0]); ++i)
        assert(!cl_devices_write(d, unwritable[i], 1, 0));

    for (unsigned channel = 0; channel < CL_VSU_IDLE_CHANNELS; ++channel) {
        const uint32_t base = 0x01000440 + 0x40u * channel;
        assert(cl_devices_write(d, base, 1, 0x11u * (channel + 1u)));
        d->vsu.channel_lrv[channel] = 0xa5;
        assert(!cl_devices_write(d, base + 4u, 1, 0x01));
        assert(d->vsu.channel_lrv[channel] == 0xa5);
        assert(cl_devices_write(d, base + 4u, 1, 0x00));
        assert(d->vsu.channel_lrv[channel] == 0);
        d->vsu.channel_lrv[channel] = 0xa5;
    }
    for (unsigned channel = 0; channel < CL_VSU_IDLE_CHANNELS; ++channel) {
        assert(d->vsu.channel_int[channel] == 0x11u * (channel + 1u));
        assert(!cl_devices_write(d, 0x01000440 + 0x40u * channel, 1, 0x80));
        assert(d->vsu.channel_int[channel] == 0x11u * (channel + 1u));
    }
    cl_reset(m);
    for (unsigned channel = 0; channel < CL_VSU_IDLE_CHANNELS; ++channel)
        assert(d->vsu.channel_int[channel] == 0 && d->vsu.channel_lrv[channel] == 0);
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
    check_arrow_orientation(&m);
    check_latch();
    if (!check_world_store(&m, rom) || !check_character_store(&m, rom) ||
        !check_drawing_reset(&m, rom) || !check_column_store(&m, rom) ||
        !check_bus_rules(&m, rom) || !check_idle_registers(&m, rom))
        return 1;
    check_rest(&m);
    if (!check_gplt0(&m) || !check_gplt1(&m) || !check_boot_registers(&m, rom))
        return 1;
    check_boot_register_masks(&m.devices);
    puts("Guest stereo, pad, VSU, VIP storage, drawing reset, REST, GPLT0/GPLT1 and boot register, column table, ROM write and direct VRAM and idle link, timer and VSU witnesses passed");
    return 0;
}
