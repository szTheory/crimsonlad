/* SPDX-License-Identifier: Apache-2.0 */
#include "witness-cart.h"

#include <stddef.h>
#include <string.h>

enum {
    MOV = 0x00, ADD = 0x01, CMP = 0x03, SHL = 0x04, MUL = 0x08, ADD_SHORT = 0x11,
    SHL_IMMEDIATE = 0x14, SAR_IMMEDIATE = 0x17, HALT = 0x1a, LDSR = 0x1c,
    MOVEA = 0x28, ORI = 0x2c, ANDI = 0x2d, MOVHI = 0x2f,
    LOAD_BYTE = 0x30, LOAD_HALF = 0x31, LOAD_WORD = 0x33,
    STORE_BYTE = 0x34, STORE_HALF = 0x35, STORE_WORD = 0x37,
    BE = 2, BR = 5, BNE = 10,
    VIP = 1, RESULT = 4, LEFT0 = 5, LEFT1 = 6, TEMP = 7, COUNT = 8, TEMP2 = 9, INK = 10,
    SLOT = 11, BASE = 12,
    BUSY = 13, /* Status program: four values, BUSY to BUSY + 3. */
    MINUS_ONE = 31, /* The five-bit immediate of the short ADD. */
    PSW = 5, CHCW = 24, /* LDSR system register numbers. */
    /* Route program. */
    ADDRESS = 14, VALUE = 15, READ = 16, OTHER = 17,
    MUL_HIGH = 30,  /* MUL leaves the high word here. */
    /* Pad program. */
    PAD = 18, PAD_HIGH = 19, PASSES = 20, BLINK = 21
};

/* VIP registers, relative to 0x0005f800. */
enum { INTPND = 0x00, INTENB = 0x02, INTCLR = 0x04, DPSTTS = 0x20, DPCTRL = 0x22, XPSTTS = 0x40, XPCTRL = 0x42 };
enum {
    FCLK = 0x0080, SCANRDY = 0x0040,
    ANY_BUSY = 0x003c, LEFT_BUSY = 0x0014, RIGHT_BUSY = 0x0028,
    GAME_START = 0x0008, FRAME_START = 0x0010,
    DRAW_BUSY = 0x000c, DRAW_BUSY_1 = 0x0008
};

#define CODE_END (CL_WITNESS_SIZE - 16u) /* The reset vector follows. */
#define WORLD_31 0x0003dbe0u /* Attributes of the first world drawn. */
#define DRAWN_FRAMES 4u
#define MAX_EXITS 32u
#define FRAMEBUFFER_WORDS 6144u

typedef struct {
    uint8_t *bytes;
    size_t at;
    bool valid;
    size_t exits[MAX_EXITS]; /* Jumps to the finish block, patched last. */
    unsigned exit_count;
} emitter;

static void write_word(uint8_t *bytes, size_t at, uint16_t word)
{
    bytes[at] = (uint8_t)word;
    bytes[at + 1u] = (uint8_t)(word >> 8);
}

static void emit(emitter *e, uint16_t word)
{
    if (e->at < CODE_END)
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
    if (distance < -256 || distance > 254 || from >= CODE_END) {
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

/* JR from `from` to `to`; the displacement is 26 bits and signed. */
static void write_jump(uint8_t *bytes, size_t from, size_t to)
{
    const uint32_t distance = (uint32_t)to - (uint32_t)from;
    write_word(bytes, from, (uint16_t)(0xa800u | ((distance >> 16) & 0x03ffu)));
    write_word(bytes, from + 2u, (uint16_t)distance);
}

static void exit_jump(emitter *e)
{
    if (e->exit_count < MAX_EXITS)
        e->exits[e->exit_count++] = e->at;
    else
        e->valid = false;
    emit(e, 0);
    emit(e, 0);
}

/* Leave for the finish block unless the flags satisfy `condition`. */
static void require(emitter *e, unsigned condition)
{
    const size_t from = e->at;
    emit(e, 0);
    exit_jump(e);
    patch_branch(e, from, e->at, condition);
}

static void require_bits(emitter *e, unsigned mask, bool set)
{
    long_op(e, ANDI, TEMP, TEMP2, mask);
    require(e, set ? BNE : BE);
}

/* Poll a VIP register until any masked bit is set, or until all are clear.
 * TEMP keeps the masked value of the last read. */
static void wait_bits(emitter *e, unsigned offset, unsigned mask, bool set)
{
    constant(e, COUNT, CL_WITNESS_WAIT_BOUND);
    const size_t loop = e->at;
    long_op(e, LOAD_HALF, VIP, TEMP, offset);
    long_op(e, ANDI, TEMP, TEMP, mask);
    const size_t matched = e->at;
    emit(e, 0);
    short_op(e, ADD_SHORT, MINUS_ONE, COUNT);
    branch(e, loop, BNE);
    exit_jump(e);
    patch_branch(e, matched, e->at, set ? BNE : BE);
}

static void register_write(emitter *e, unsigned offset, unsigned value)
{
    constant(e, TEMP, value);
    long_op(e, STORE_HALF, VIP, TEMP, offset);
}

static void pass(emitter *e, unsigned check)
{
    long_op(e, ORI, RESULT, RESULT, 1u << check);
}

/* Eight columns of one halfword, eight pixels high. */
static void cell(emitter *e, unsigned base, unsigned x, unsigned y)
{
    for (unsigned column = 0; column < CL_WITNESS_CELL_SIZE; ++column)
        long_op(e, STORE_HALF, base, INK, (x + column) * 64u + y / 4u);
}

static void setup(emitter *e)
{
    constant(e, VIP, 0x0005f800u);
    constant(e, LEFT0, 0);
    constant(e, LEFT1, 0x8000u);
    constant(e, RESULT, 0);
}

/* Stop drawing, enable the display and show every result in both left
 * buffers, so that the picture does not depend on which buffer is shown. */
static void finish(emitter *e, unsigned checks)
{
    const size_t block = e->at;
    register_write(e, XPCTRL, 0x0001);
    register_write(e, DPCTRL, 0x0202);
    for (unsigned i = 0; i < checks; ++i) {
        long_op(e, MOVEA, 0, INK, 0x5555);
        long_op(e, ANDI, RESULT, TEMP, 1u << i);
        const size_t failed = e->at;
        emit(e, 0);
        long_op(e, MOVEA, 0, INK, 0xffff);
        patch_branch(e, failed, e->at, BE);
        cell(e, LEFT0, CL_WITNESS_CELL_X(i), CL_WITNESS_CELL_Y);
        cell(e, LEFT1, CL_WITNESS_CELL_X(i), CL_WITNESS_CELL_Y);
    }
    short_op(e, HALT, 0, 0);
    for (unsigned i = 0; i < e->exit_count && e->valid; ++i)
        write_jump(e->bytes, e->exits[i], block);
}

static void status_program(emitter *e, cl_witness_variant variant)
{
    register_write(e, DPCTRL, variant == CL_WITNESS_DISPLAY_OFF ? 0x0200 : 0x0202);
    if (variant != CL_WITNESS_DRAWING_OFF)
        register_write(e, XPCTRL, 0x0002); /* FRMCYC stays 0. */

    wait_bits(e, DPSTTS, SCANRDY, true);
    pass(e, 0);

    wait_bits(e, DPSTTS, FCLK, false);
    wait_bits(e, DPSTTS, FCLK, true);
    wait_bits(e, DPSTTS, FCLK, false);
    pass(e, 1);

    wait_bits(e, DPSTTS, FCLK, false);
    wait_bits(e, DPSTTS, FCLK, true);
    wait_bits(e, DPSTTS, ANY_BUSY, true);
    require_bits(e, RIGHT_BUSY, false);
    require_bits(e, LEFT_BUSY, true);
    wait_bits(e, DPSTTS, ANY_BUSY, false);
    wait_bits(e, DPSTTS, ANY_BUSY, true);
    require_bits(e, LEFT_BUSY, false);
    require_bits(e, RIGHT_BUSY, true);
    wait_bits(e, DPSTTS, ANY_BUSY, false);
    pass(e, 2);

    /* In each game frame drawing is busy, after GAMESTART, then idle. */
    wait_bits(e, XPSTTS, DRAW_BUSY, false);
    for (unsigned frame = 0; frame < DRAWN_FRAMES; ++frame) {
        register_write(e, INTCLR, GAME_START | FRAME_START);
        wait_bits(e, XPSTTS, DRAW_BUSY, true);
        short_op(e, MOV, TEMP, BUSY + frame);
        long_op(e, LOAD_HALF, VIP, TEMP, INTPND);
        require_bits(e, GAME_START, true);
        wait_bits(e, XPSTTS, DRAW_BUSY, false);
    }
    pass(e, 3);
    /* Each drawing took the other buffer. */
    for (unsigned frame = 1; frame < DRAWN_FRAMES; ++frame) {
        short_op(e, CMP, BUSY + frame - 1u, BUSY + frame);
        require(e, BNE);
    }
    pass(e, 4);

    finish(e, 5);
}

/* A frame start is enabled as an interrupt source. With PSW ID set the guest
 * keeps running; unmasked, the core stops it and the second cell stays dark. */
static void interrupt_program(emitter *e, cl_witness_variant variant)
{
    register_write(e, DPCTRL, 0x0202);
    long_op(e, MOVEA, 0, INK, 0xffff);
    cell(e, LEFT0, CL_WITNESS_CELL_X(0), CL_WITNESS_CELL_Y);
    register_write(e, INTCLR, 0xffff);
    register_write(e, INTENB, FRAME_START);
    constant(e, TEMP, variant == CL_WITNESS_INTERRUPTS_OPEN ? 0 : 0x1000);
    short_op(e, LDSR, PSW, TEMP);
    for (unsigned frame = 0; frame < 2; ++frame) {
        wait_bits(e, INTPND, FRAME_START, true);
        register_write(e, INTCLR, FRAME_START);
    }
    pass(e, 0);
    pass(e, 1);

    finish(e, 2);
}

/* Wait for drawing to name a buffer, then wait for it to end and write one
 * cell into that buffer. The control writes while drawing is still busy. */
static void buffers_program(emitter *e, cl_witness_variant variant)
{
    const unsigned slot_bytes = (CL_WITNESS_MOVING_X(1) - CL_WITNESS_MOVING_X(0)) * 64u;
    register_write(e, DPCTRL, 0x0202);
    if (variant == CL_WITNESS_DRAWABLE_WORLD) {
        constant(e, BASE, WORLD_31);
        constant(e, TEMP, 0x8000); /* LON */
        long_op(e, STORE_HALF, BASE, TEMP, 0);
    }
    register_write(e, XPCTRL, 0x0002);
    long_op(e, MOVEA, 0, INK, 0xffff);
    constant(e, SLOT, 0);
    const size_t loop = e->at;
    wait_bits(e, XPSTTS, DRAW_BUSY, true);
    /* Bit 3 names framebuffer 1; shifted, it is that buffer's address. */
    long_op(e, ANDI, TEMP, BASE, DRAW_BUSY_1);
    short_op(e, SHL_IMMEDIATE, 12, BASE);
    short_op(e, ADD, SLOT, BASE);
    if (variant == CL_WITNESS_EARLY_WRITE)
        cell(e, BASE, CL_WITNESS_MOVING_X(0), CL_WITNESS_MOVING_Y);
    wait_bits(e, XPSTTS, DRAW_BUSY, false);
    if (variant != CL_WITNESS_EARLY_WRITE)
        cell(e, BASE, CL_WITNESS_MOVING_X(0), CL_WITNESS_MOVING_Y);
    long_op(e, MOVEA, SLOT, SLOT, slot_bytes);
    long_op(e, ANDI, SLOT, SLOT, (CL_WITNESS_MOVING_SLOTS - 1u) * slot_bytes);
    branch(e, loop, BR);

    finish(e, 1); /* Only a wait that gives up comes here. */
}

/* Writes framebuffer 0 alone, again after each drawing, as a program that
 * never follows the swap does. Without XPEN it draws once. */
static void single_program(emitter *e, cl_witness_variant variant)
{
    register_write(e, DPCTRL, 0x0202);
    if (variant != CL_WITNESS_DRAWING_OFF)
        register_write(e, XPCTRL, 0x0002);
    long_op(e, MOVEA, 0, INK, 0xffff);
    cell(e, LEFT0, CL_WITNESS_SINGLE_X, CL_WITNESS_SINGLE_Y);
    if (variant == CL_WITNESS_DRAWING_OFF) {
        short_op(e, HALT, 0, 0);
        return;
    }
    const size_t loop = e->at;
    wait_bits(e, XPSTTS, DRAW_BUSY, true);
    wait_bits(e, XPSTTS, DRAW_BUSY, false);
    cell(e, LEFT0, CL_WITNESS_SINGLE_X, CL_WITNESS_SINGLE_Y);
    branch(e, loop, BR);

    finish(e, 1); /* Only a wait that gives up comes here. */
}

/* Set check's result bit only if each compared pair is equal. `unequal` holds
 * the branches taken by the comparisons that differ. */
typedef struct {
    size_t unequal[2];
    unsigned count;
} comparison;

static void compare(emitter *e, comparison *c, unsigned reg1, unsigned reg2)
{
    short_op(e, CMP, reg1, reg2);
    if (c->count < sizeof(c->unequal) / sizeof(c->unequal[0]))
        c->unequal[c->count++] = e->at;
    else
        e->valid = false;
    emit(e, 0);
}

static void pass_if_equal(emitter *e, comparison *c, unsigned check)
{
    pass(e, check);
    for (unsigned i = 0; i < c->count; ++i)
        patch_branch(e, c->unequal[i], e->at, BNE);
    c->count = 0;
}

static void store_byte(emitter *e, unsigned base, unsigned offset, unsigned value)
{
    constant(e, VALUE, value);
    long_op(e, STORE_BYTE, base, VALUE, offset);
}

/* Read the pad by software, as the diagnostic does, and keep its high byte. */
static void read_pad(emitter *e)
{
    store_byte(e, PAD, 0x28, 0x84);
    const size_t busy = e->at;
    long_op(e, LOAD_BYTE, PAD, TEMP, 0x28);
    long_op(e, ANDI, TEMP, TEMP, 2);
    branch(e, busy, BNE);
    long_op(e, LOAD_BYTE, PAD, PAD_HIGH, 0x14);
}

/* Light every pixel of left framebuffer 0, then halt. */
static void uniform_program(emitter *e)
{
    constant(e, ADDRESS, 0);
    constant(e, VALUE, 0xffffffffu);
    constant(e, COUNT, FRAMEBUFFER_WORDS);
    const size_t loop = e->at;
    long_op(e, STORE_WORD, ADDRESS, VALUE, 0);
    long_op(e, MOVEA, ADDRESS, ADDRESS, 4);
    short_op(e, ADD_SHORT, MINUS_ONE, COUNT);
    branch(e, loop, BNE);
    short_op(e, HALT, 0, 0);
}

/* What a variant does by itself, once in each pass of the pad loop. PASSES
 * counts all passes for drift, and consecutive held passes for the two held
 * variants. PAD_HIGH still holds the pad's high byte. */
static void pad_fault(emitter *e, cl_witness_variant variant)
{
    if (variant == CL_WITNESS_DRIFT) {
        short_op(e, ADD_SHORT, 1, PASSES);
    } else {
        long_op(e, ANDI, PAD_HIGH, TEMP, 0x0f);
        const size_t released = e->at;
        emit(e, 0);
        short_op(e, ADD_SHORT, 1, PASSES);
        const size_t counted = e->at;
        emit(e, 0);
        patch_branch(e, released, e->at, BE);
        short_op(e, MOV, 0, PASSES);
        patch_branch(e, counted, e->at, BR);
    }

    long_op(e, MOVEA, 0, TEMP, CL_WITNESS_PAD_DELAY);
    short_op(e, CMP, TEMP, PASSES);
    const size_t early = e->at;
    emit(e, 0);
    if (variant == CL_WITNESS_DRIFT) {
        /* The same move that holding Up makes. */
        long_op(e, MOVEA, 0, INK, 0);
        cell(e, LEFT0, CL_WITNESS_MOVING_X(0), CL_WITNESS_MOVING_Y);
        long_op(e, MOVEA, 0, INK, 0xffff);
        cell(e, LEFT0, CL_WITNESS_MOVING_X(1), CL_WITNESS_MOVING_Y);
    } else if (variant == CL_WITNESS_HELD_STOP) {
        store_byte(e, PAD, 0x20, 0x01); /* TCR */
    } else {
        long_op(e, MOVEA, 0, BLINK, 1);
    }
    patch_branch(e, early, e->at, BNE);

    if (variant != CL_WITNESS_HELD_RESTLESS)
        return;
    /* Once BLINK is set it counts on, and its low bit lights the cell. */
    long_op(e, ANDI, BLINK, TEMP, 0xffff);
    const size_t quiet = e->at;
    emit(e, 0);
    short_op(e, ADD_SHORT, 1, BLINK);
    long_op(e, MOVEA, 0, INK, 0);
    long_op(e, ANDI, BLINK, TEMP, 1);
    const size_t dark = e->at;
    emit(e, 0);
    long_op(e, MOVEA, 0, INK, 0xffff);
    patch_branch(e, dark, e->at, BE);
    cell(e, LEFT0, CL_WITNESS_SINGLE_X, CL_WITNESS_SINGLE_Y);
    long_op(e, MOVEA, 0, INK, 0xffff);
    patch_branch(e, quiet, e->at, BE);
}

/* Nothing is drawing: the cells go straight into framebuffer 0, which stays on
 * display. The picture stays black until the third frame start. */
static void pad_program(emitter *e, cl_witness_variant variant)
{
    /* Up, Down, Left and Right in the pad's high byte. */
    static const unsigned bits[] = {0x08, 0x04, 0x02, 0x01};
    const unsigned directions = sizeof(bits) / sizeof(bits[0]);
    register_write(e, DPCTRL, 0x0202);
    if (variant == CL_WITNESS_BLANK) {
        short_op(e, HALT, 0, 0);
        return;
    }
    if (variant == CL_WITNESS_UNIFORM) {
        uniform_program(e);
        return;
    }
    for (unsigned frame = 0; frame < 3; ++frame) {
        register_write(e, INTCLR, FRAME_START);
        wait_bits(e, INTPND, FRAME_START, true);
    }
    long_op(e, MOVEA, 0, INK, 0xffff);
    for (unsigned d = 0; d < directions; ++d)
        cell(e, LEFT0, CL_WITNESS_MOVING_X(2u * d), CL_WITNESS_MOVING_Y);
    if (variant == CL_WITNESS_FLICKER) {
        /* Show the whole picture, then the Up cell dark, then restore it. */
        for (unsigned lit = 0; lit < 2; ++lit) {
            register_write(e, INTCLR, FRAME_START);
            wait_bits(e, INTPND, FRAME_START, true);
            long_op(e, MOVEA, 0, INK, lit != 0 ? 0xffff : 0);
            cell(e, LEFT0, CL_WITNESS_MOVING_X(0), CL_WITNESS_MOVING_Y);
        }
    }

    constant(e, PAD, 0x02000000u);
    short_op(e, MOV, 0, PASSES);
    short_op(e, MOV, 0, BLINK);
    const size_t loop = e->at;
    register_write(e, INTCLR, FRAME_START);
    wait_bits(e, INTPND, FRAME_START, true);
    read_pad(e);
    for (unsigned d = 0; d < directions; ++d) {
        if (variant == CL_WITNESS_DEAD_UP && d == 0)
            continue;
        long_op(e, ANDI, PAD_HIGH, TEMP, bits[d]);
        const size_t released = e->at;
        emit(e, 0);
        long_op(e, MOVEA, 0, INK, 0);
        cell(e, LEFT0, CL_WITNESS_MOVING_X(2u * d), CL_WITNESS_MOVING_Y);
        long_op(e, MOVEA, 0, INK, 0xffff);
        cell(e, LEFT0, CL_WITNESS_MOVING_X(2u * d + 1u), CL_WITNESS_MOVING_Y);
        patch_branch(e, released, e->at, BE);
    }
    if (variant != CL_WITNESS_POSITIVE && variant != CL_WITNESS_DEAD_UP &&
        variant != CL_WITNESS_FLICKER)
        pad_fault(e, variant);
    /* The loop is longer than a conditional branch reaches. */
    const size_t back = e->at;
    emit(e, 0);
    emit(e, 0);
    if (e->valid)
        write_jump(e->bytes, back, loop);

    finish(e, 0); /* Only a wait that gives up comes here. */
}

/* One cell for each storage, idle register and instruction behavior that has no
 * picture of its own. A comparison that fails leaves its cell dim and the
 * program goes on. */
static void route_program(emitter *e, cl_witness_variant variant)
{
    comparison c = {0};

    /* The first and last column table halfwords. */
    constant(e, ADDRESS, 0x0003dc00u);
    constant(e, BASE, 0x0003dffeu);
    constant(e, VALUE, 0x1234);
    constant(e, OTHER, 0x5a5a);
    long_op(e, STORE_HALF, ADDRESS, VALUE, 0);
    long_op(e, STORE_HALF, BASE, OTHER, 0);
    long_op(e, LOAD_HALF, ADDRESS, READ, 0);
    compare(e, &c, VALUE, READ);
    long_op(e, LOAD_HALF, BASE, READ, 0);
    compare(e, &c, OTHER, READ);
    pass_if_equal(e, &c, 0);

    /* A write to the cartridge leaves its word unchanged. */
    constant(e, ADDRESS, 0x07000000u);
    long_op(e, LOAD_WORD, ADDRESS, VALUE, 0);
    short_op(e, MOV, VALUE, OTHER);
    short_op(e, ADD_SHORT, 1, OTHER);
    long_op(e, STORE_WORD, ADDRESS, OTHER, 0);
    long_op(e, LOAD_WORD, ADDRESS, READ, 0);
    compare(e, &c, VALUE, READ);
    pass_if_equal(e, &c, 1);

    /* Character RAM, a word and a byte. */
    constant(e, ADDRESS, 0x0000ffc8u);
    constant(e, VALUE, 0xa55a3cc3u);
    long_op(e, STORE_WORD, ADDRESS, VALUE, 0);
    long_op(e, LOAD_WORD, ADDRESS, READ, 0);
    compare(e, &c, VALUE, READ);
    constant(e, ADDRESS, 0x00006009u);
    store_byte(e, ADDRESS, 0, 0x5a);
    long_op(e, LOAD_BYTE, ADDRESS, READ, 0);
    compare(e, &c, VALUE, READ);
    pass_if_equal(e, &c, 2);

    /* Idle link, timer and sound writes. Reaching the next one is the pass. */
    constant(e, ADDRESS, 0x02000000u);
    store_byte(e, ADDRESS, 0x00, 0x14); /* CCR: external-clock start. */
    store_byte(e, ADDRESS, 0x04, 0xff); /* CCSR */
    store_byte(e, ADDRESS, 0x08, 0x80); /* CDTR */
    store_byte(e, ADDRESS, 0x20, variant == CL_WITNESS_TIMER_ENABLE ? 0x01 : 0x00); /* TCR */
    constant(e, ADDRESS, 0x01000000u);
    for (unsigned channel = 0x440; channel <= 0x540; channel += 0x40) {
        store_byte(e, ADDRESS, channel, 0);     /* INT, channels 2 to 6. */
        store_byte(e, ADDRESS, channel + 4, 0); /* LRV */
    }
    pass(e, 3);

    constant(e, VALUE, 3);
    constant(e, OTHER, 31);
    short_op(e, SHL, OTHER, VALUE);
    constant(e, READ, 0x80000000u);
    compare(e, &c, READ, VALUE);
    pass_if_equal(e, &c, 4);

    constant(e, VALUE, 0x80000000u);
    short_op(e, SAR_IMMEDIATE, 31, VALUE);
    constant(e, READ, 0xffffffffu);
    compare(e, &c, READ, VALUE);
    pass_if_equal(e, &c, 5);

    constant(e, VALUE, 0xfffffffdu); /* -3 */
    constant(e, OTHER, 5);
    short_op(e, MUL, VALUE, OTHER);
    constant(e, READ,
             variant == CL_WITNESS_WRONG_EXPECTATION ? 0xfffffff0u : 0xfffffff1u);
    compare(e, &c, READ, OTHER);
    constant(e, READ, 0xffffffffu);
    compare(e, &c, READ, MUL_HIGH);
    pass_if_equal(e, &c, 6);

    /* PSW 0x8001 keeps NP and sets Z, which the arithmetic had cleared. Then
     * the cache control register takes its enable bit. */
    constant(e, VALUE, 0x8001);
    constant(e, OTHER, 2);
    constant(e, READ, 1);
    short_op(e, ADD_SHORT, 1, READ);
    short_op(e, LDSR, PSW, VALUE);
    const size_t clear = e->at;
    emit(e, 0);
    short_op(e, LDSR, CHCW, OTHER);
    pass(e, 7);
    patch_branch(e, clear, e->at, BNE);

    finish(e, CL_WITNESS_CELLS);
}

bool cl_make_witness(uint8_t rom[static CL_WITNESS_SIZE], cl_witness_kind kind,
                     cl_witness_variant variant)
{
    bool supported = variant == CL_WITNESS_POSITIVE;
    switch (kind) {
    case CL_WITNESS_STATUS:
        supported |= variant == CL_WITNESS_DISPLAY_OFF || variant == CL_WITNESS_DRAWING_OFF;
        break;
    case CL_WITNESS_INTERRUPT: supported |= variant == CL_WITNESS_INTERRUPTS_OPEN; break;
    case CL_WITNESS_BUFFERS:
        supported |= variant == CL_WITNESS_EARLY_WRITE || variant == CL_WITNESS_DRAWABLE_WORLD;
        break;
    case CL_WITNESS_SINGLE: supported |= variant == CL_WITNESS_DRAWING_OFF; break;
    case CL_WITNESS_ROUTE:
        supported |= variant == CL_WITNESS_WRONG_EXPECTATION ||
                     variant == CL_WITNESS_TIMER_ENABLE;
        break;
    case CL_WITNESS_PAD:
        supported |= variant == CL_WITNESS_BLANK || variant == CL_WITNESS_UNIFORM ||
                     variant == CL_WITNESS_DRIFT || variant == CL_WITNESS_HELD_STOP ||
                     variant == CL_WITNESS_HELD_RESTLESS || variant == CL_WITNESS_DEAD_UP ||
                     variant == CL_WITNESS_FLICKER;
        break;
    default: supported = false; break;
    }
    if (!supported)
        return false;
    memset(rom, 0, CL_WITNESS_SIZE);
    emitter e = { .bytes = rom, .valid = true };
    setup(&e);
    switch (kind) {
    case CL_WITNESS_STATUS: status_program(&e, variant); break;
    case CL_WITNESS_INTERRUPT: interrupt_program(&e, variant); break;
    case CL_WITNESS_BUFFERS: buffers_program(&e, variant); break;
    case CL_WITNESS_SINGLE: single_program(&e, variant); break;
    case CL_WITNESS_ROUTE: route_program(&e, variant); break;
    case CL_WITNESS_PAD: pad_program(&e, variant); break;
    }
    write_jump(rom, CODE_END, 0); /* The reset vector enters at offset 0. */
    return e.valid;
}
