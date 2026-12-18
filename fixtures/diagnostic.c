/* SPDX-License-Identifier: Apache-2.0 */
#include "diagnostic.h"

#include <stddef.h>
#include <string.h>

enum {
    MOV = 0x00, OR = 0x0c, XOR = 0x0e, INC = 0x11,
    MOVEA = 0x28, ADDI = 0x29, ORI = 0x2c, ANDI = 0x2d, MOVHI = 0x2f,
    LOAD_BYTE = 0x30, LOAD_HALF = 0x31,
    STORE_BYTE = 0x34, STORE_HALF = 0x35, STORE_WORD = 0x37,
    BE = 2, BNE = 10,
    VIP = 1, PAD = 2, VSU = 3, WRAM = 4, LEFT = 5, RIGHT = 6,
    TEMP = 7, TEMP2 = 8, PAD_LO = 9, PAD_HI = 10, LAST_PAD = 11,
    GENERATION = 12, COLUMN_LEFT = 13, COLUMN_RIGHT = 14, INK = 15,
    INVERT = 16, COLUMNS = 17, PAD_STATE = 18
};

/* Left D-pad up, down, left, right, then the right D-pad and buttons. */
static const uint16_t input_masks[] = {
    0x0800, 0x0400, 0x0200, 0x0100, 0x0040, 0x8000, 0x4000,
    0x0080, 0x0004, 0x0008, 0x0020, 0x0010, 0x2000, 0x1000
};

#define TITLE_OFFSET (CL_DIAGNOSTIC_SIZE - 0x220u)

typedef struct {
    uint8_t *bytes;
    size_t at;
    bool valid;
} emitter;

static void write_word(uint8_t *bytes, size_t at, uint16_t word)
{
    bytes[at] = (uint8_t)word;
    bytes[at + 1u] = (uint8_t)(word >> 8);
}

static void emit(emitter *e, uint16_t word)
{
    if (e->at < TITLE_OFFSET)
        write_word(e->bytes, e->at, word);
    else
        e->valid = false;
    e->at += 2;
}

static void short_op(emitter *e, unsigned op, unsigned reg1, unsigned reg2)
{
    emit(e, (uint16_t)((op << 10) | (reg2 << 5) | reg1));
}

static void long_op(emitter *e, unsigned op, unsigned reg1, unsigned reg2, unsigned imm)
{
    short_op(e, op, reg1, reg2);
    emit(e, (uint16_t)imm);
}

static void constant(emitter *e, unsigned reg, uint32_t n)
{
    long_op(e, MOVHI, 0, reg, n >> 16);
    if ((n & 0xffffu) != 0)
        long_op(e, ORI, reg, reg, n & 0xffffu);
}

static void patch_branch(emitter *e, size_t from, size_t to, unsigned condition)
{
    const ptrdiff_t distance = (ptrdiff_t)to - (ptrdiff_t)from;
    if (distance < -256 || distance > 254 || from >= TITLE_OFFSET) {
        e->valid = false;
        return;
    }
    write_word(e->bytes, from, (uint16_t)(0x8000u | (condition << 9) |
                                         ((unsigned)distance & 0x1feu)));
}

static void branch(emitter *e, size_t target, unsigned condition)
{
    const size_t from = e->at;
    emit(e, 0);
    patch_branch(e, from, target, condition);
}

static void jump(emitter *e, size_t target)
{
    const uint32_t distance = (uint32_t)target - (uint32_t)e->at;
    emit(e, (uint16_t)(0xa800u | ((distance >> 16) & 0x03ffu)));
    emit(e, (uint16_t)distance);
}

static void rectangle(emitter *e, unsigned x, unsigned y, unsigned width, unsigned rows,
                      unsigned eye_planes, unsigned ink)
{
    const unsigned offset = x * 64u + y / 4u;
    if ((eye_planes & 1u) != 0)
        long_op(e, MOVEA, LEFT, COLUMN_LEFT, offset);
    if ((eye_planes & 2u) != 0)
        long_op(e, MOVEA, RIGHT, COLUMN_RIGHT, offset);
    long_op(e, MOVEA, 0, COLUMNS, width);
    const size_t loop = e->at;
    for (unsigned row = 0; row < rows; row += 16) {
        if ((eye_planes & 1u) != 0)
            long_op(e, STORE_WORD, COLUMN_LEFT, ink, row / 4u);
        if ((eye_planes & 2u) != 0)
            long_op(e, STORE_WORD, COLUMN_RIGHT, ink, row / 4u);
    }
    if ((eye_planes & 1u) != 0)
        long_op(e, MOVEA, COLUMN_LEFT, COLUMN_LEFT, 64);
    if ((eye_planes & 2u) != 0)
        long_op(e, MOVEA, COLUMN_RIGHT, COLUMN_RIGHT, 64);
    short_op(e, INC, 31, COLUMNS); /* Signed immediate -1. */
    branch(e, loop, BNE);
}

static void register_write(emitter *e, unsigned op, unsigned base, unsigned offset, unsigned value)
{
    constant(e, TEMP, value);
    long_op(e, op, base, TEMP, offset);
}

static void setup(emitter *e, uint8_t repeat)
{
    constant(e, VIP, 0x0005f800u);
    constant(e, PAD, 0x02000000u);
    constant(e, VSU, 0x01000000u);
    constant(e, WRAM, 0x05000000u);
    constant(e, LEFT, 0);
    constant(e, RIGHT, 0x10000u);
    constant(e, LAST_PAD, 0);
    constant(e, GENERATION, UINT32_C(0x55555555));
    constant(e, INVERT, UINT32_MAX);

    rectangle(e, 0, 0, 384, 224, 3, 0);
    rectangle(e, 64, 48, 32, 32, 1, INVERT);
    constant(e, INK, UINT32_C(0xaaaaaaaa));
    rectangle(e, 96, 48, 32, 32, 2, INK);
    rectangle(e, 352, 16, 16, 16, 3, GENERATION);

    register_write(e, STORE_HALF, VIP, 0x2e, repeat);
    register_write(e, STORE_HALF, VIP, 0x24, 40);
    register_write(e, STORE_HALF, VIP, 0x26, 80);
    register_write(e, STORE_HALF, VIP, 0x28, 40);
    register_write(e, STORE_HALF, VIP, 0x22, 0x0302);
    register_write(e, STORE_HALF, VIP, 4, 0xffff);
    register_write(e, STORE_BYTE, VSU, 0x580, 1);
    for (unsigned i = 0; i < 32; ++i)
        register_write(e, STORE_BYTE, VSU, 4u * i, i < 16 ? 4u * i : 4u * (31u - i));
    register_write(e, STORE_BYTE, VSU, 0x404, 0xf8);
    register_write(e, STORE_BYTE, VSU, 0x408, 1720u & 255u);
    register_write(e, STORE_BYTE, VSU, 0x40c, 1720u >> 8);
    register_write(e, STORE_BYTE, VSU, 0x410, 0xf0);
    register_write(e, STORE_BYTE, VSU, 0x418, 0);
}

static void read_pad(emitter *e)
{
    register_write(e, STORE_BYTE, PAD, 0x28, 0x84);
    const size_t busy = e->at;
    long_op(e, LOAD_BYTE, PAD, TEMP, 0x28);
    long_op(e, ANDI, TEMP, TEMP, 2);
    branch(e, busy, BNE);
    long_op(e, LOAD_BYTE, PAD, PAD_LO, 0x10);
    long_op(e, LOAD_BYTE, PAD, PAD_HI, 0x14);
    long_op(e, STORE_BYTE, WRAM, PAD_LO, 0);
    long_op(e, STORE_BYTE, WRAM, PAD_HI, 1);
}

static void update_tone(emitter *e)
{
    long_op(e, ANDI, PAD_LO, PAD_STATE, 0xfc);
    long_op(e, ANDI, PAD_HI, TEMP, 0xff);
    short_op(e, OR, TEMP, PAD_STATE);
    short_op(e, MOV, PAD_STATE, TEMP2);
    short_op(e, XOR, LAST_PAD, TEMP2);
    const size_t unchanged = e->at;
    emit(e, 0);
    short_op(e, MOV, PAD_STATE, LAST_PAD);
    long_op(e, ANDI, PAD_STATE, TEMP, 0xffff);
    const size_t stop = e->at;
    emit(e, 0);
    constant(e, TEMP, 0x80);
    patch_branch(e, stop, e->at, BE);
    long_op(e, STORE_BYTE, VSU, TEMP, 0x400);
    patch_branch(e, unchanged, e->at, BE);
}

static void input_ink(emitter *e, uint16_t mask)
{
    const bool high = mask > 0xff;
    const unsigned value = high ? (unsigned)(mask >> 8) : (unsigned)mask;
    constant(e, INK, UINT32_C(0x55555555));
    long_op(e, ANDI, high ? PAD_HI : PAD_LO, TEMP, value);
    const size_t idle = e->at;
    emit(e, 0);
    short_op(e, MOV, INVERT, INK);
    patch_branch(e, idle, e->at, BE);
}

static void draw_dpad(emitter *e)
{
    /* Four large arrows in a D-pad cross, each built from 16-row bands.
       The apex points away from the centre: narrow at the outer end. */
    input_ink(e, input_masks[0]); /* Left D-pad up: narrow top, wide bottom. */
    rectangle(e, 64, 80, 8, 16, 3, INK);
    rectangle(e, 58, 96, 20, 16, 3, INK);
    rectangle(e, 52, 112, 32, 16, 3, INK);

    input_ink(e, input_masks[1]); /* Down: wide top, narrow bottom. */
    rectangle(e, 52, 160, 32, 16, 3, INK);
    rectangle(e, 58, 176, 20, 16, 3, INK);
    rectangle(e, 64, 192, 8, 16, 3, INK);

    input_ink(e, input_masks[2]); /* Left. */
    rectangle(e, 0, 144, 16, 16, 3, INK);
    rectangle(e, 16, 128, 16, 48, 3, INK);
    rectangle(e, 32, 112, 16, 80, 3, INK);

    input_ink(e, input_masks[3]); /* Right. */
    rectangle(e, 128, 144, 16, 16, 3, INK);
    rectangle(e, 112, 128, 16, 48, 3, INK);
    rectangle(e, 96, 112, 16, 80, 3, INK);
}

static void draw_inputs(emitter *e)
{
    /* The left D-pad is the cross above; right D-pad and buttons are cells. */
    draw_dpad(e);
    for (unsigned i = 4; i < sizeof(input_masks) / sizeof(input_masks[0]); ++i) {
        input_ink(e, input_masks[i]);
        rectangle(e, 150u + 20u * (i - 4u), 144, 12, 32, 3, INK);
    }
}

bool cl_make_diagnostic(uint8_t rom[static CL_DIAGNOSTIC_SIZE], uint8_t repeat)
{
    memset(rom, 0, CL_DIAGNOSTIC_SIZE);
    emitter e = { .bytes = rom, .at = 0, .valid = true };
    setup(&e, repeat);
    draw_inputs(&e);
    const size_t frame_loop = e.at;
    long_op(&e, LOAD_HALF, VIP, TEMP, 0);
    long_op(&e, ANDI, TEMP, TEMP, 0x10);
    branch(&e, frame_loop, BE);
    register_write(&e, STORE_HALF, VIP, 4, 0x10);
    read_pad(&e);
    update_tone(&e);
    draw_inputs(&e);
    long_op(&e, ADDI, GENERATION, GENERATION, 0x101);
    rectangle(&e, 352, 16, 16, 16, 3, GENERATION);
    jump(&e, frame_loop);

    memcpy(rom + TITLE_OFFSET, "CRIMSONLAD PULSE", 16);
    /* Reset JR has a signed byte displacement relative to its own address. */
    e.at = CL_DIAGNOSTIC_SIZE - 16u;
    const uint32_t displacement = 0u - (uint32_t)e.at;
    write_word(rom, e.at, (uint16_t)(0xa800u | ((displacement >> 16) & 0x03ffu)));
    write_word(rom, e.at + 2u, (uint16_t)displacement);
    return e.valid;
}
