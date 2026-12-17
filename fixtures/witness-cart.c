/* SPDX-License-Identifier: Apache-2.0 */
#include "witness-cart.h"

#include <stddef.h>
#include <string.h>

enum {
    MOV = 0x00, ADD = 0x01, CMP = 0x03, ADD_SHORT = 0x11, SHL_IMMEDIATE = 0x14, HALT = 0x1a, LDSR = 0x1c,
    MOVEA = 0x28, ORI = 0x2c, ANDI = 0x2d, MOVHI = 0x2f,
    LOAD_HALF = 0x31, STORE_HALF = 0x35,
    BE = 2, BR = 5, BNE = 10,
    VIP = 1, RESULT = 4, LEFT0 = 5, LEFT1 = 6, TEMP = 7, COUNT = 8, TEMP2 = 9, INK = 10,
    SLOT = 11, BASE = 12,
    BUSY = 13, /* Status program: four values, BUSY to BUSY + 3. */
    MINUS_ONE = 31, /* The five-bit immediate of the short ADD. */
    PSW = 5         /* The LDSR system register number. */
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
    }
    write_jump(rom, CODE_END, 0); /* The reset vector enters at offset 0. */
    return e.valid;
}
