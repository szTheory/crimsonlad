/* SPDX-License-Identifier: Apache-2.0 */
#ifndef CRIMSONLAD_WITNESS_CART_H
#define CRIMSONLAD_WITNESS_CART_H

/* No project headers: the installed probe compiles this without -Isrc. */
#include <stdbool.h>
#include <stdint.h>

#define CL_WITNESS_SIZE 8192u

/* Result cell i is a square of this many pixels in the left eye. A set check
 * is drawn at full intensity and a clear one at the lowest lit intensity. */
#define CL_WITNESS_CELL_SIZE 8u
#define CL_WITNESS_CELL_X(i) (16u + 24u * (i))
#define CL_WITNESS_CELL_Y 16u
#define CL_WITNESS_CELLS 8u

/* The double-buffer program moves one cell through these left-eye slots, one
 * slot for each game frame. */
#define CL_WITNESS_MOVING_X(slot) (64u + 32u * (slot))
#define CL_WITNESS_MOVING_Y 64u
#define CL_WITNESS_MOVING_SLOTS 8u

/* The single-buffer program redraws one cell in framebuffer 0 only. */
#define CL_WITNESS_SINGLE_X CL_WITNESS_MOVING_X(0)
#define CL_WITNESS_SINGLE_Y 112u

/* The pad program draws one cell for Up, Down, Left and Right at moving slot
 * 2 * direction, after three frame starts, and moves a direction's cell to the
 * next slot while that direction is held. */

/* The pad variants that act by themselves do so after this many frame starts. */
#define CL_WITNESS_PAD_DELAY 30u

/* Iterations of one guest wait before it gives up and shows the results. */
#define CL_WITNESS_WAIT_BOUND 100000u

typedef enum {
    CL_WITNESS_STATUS,   /* Cells: scanner ready, frame clock, left then right,
                          * drawing in each game frame, buffers alternating. */
    CL_WITNESS_INTERRUPT, /* Cells: running, survived two frame starts. */
    CL_WITNESS_BUFFERS,   /* One moving cell, drawn into the hidden buffer. */
    CL_WITNESS_SINGLE,    /* One still cell, drawn into framebuffer 0 only. */
    CL_WITNESS_ROUTE,     /* Cells: column table, ROM write, direct VRAM, idle
                           * writes, SHL, SAR, MUL, LDSR. */
    CL_WITNESS_PAD        /* One cell for each left D-pad direction. */
} cl_witness_kind;

typedef enum {
    CL_WITNESS_POSITIVE,
    CL_WITNESS_DISPLAY_OFF,     /* Status: sync enabled, display disabled. */
    CL_WITNESS_INTERRUPTS_OPEN, /* Interrupt: PSW leaves interrupts unmasked. */
    CL_WITNESS_EARLY_WRITE,     /* Buffers: write before drawing is idle. */
    CL_WITNESS_DRAWING_OFF,     /* Status and single: XPEN is never set. */
    CL_WITNESS_DRAWABLE_WORLD,  /* Buffers: world 31 would show. */
    CL_WITNESS_WRONG_EXPECTATION, /* Route: the MUL low word is expected wrong. */
    CL_WITNESS_TIMER_ENABLE,      /* Route: the timer is enabled, which stops. */
    /* Pad variants that a picture check must refuse. */
    CL_WITNESS_BLANK,         /* The display is on and nothing is drawn. */
    CL_WITNESS_UNIFORM,       /* All of left framebuffer 0 is lit. */
    CL_WITNESS_DRIFT,         /* The Up cell moves once without input. */
    CL_WITNESS_HELD_STOP,     /* A long hold enables the timer, which stops. */
    CL_WITNESS_HELD_RESTLESS, /* After a long hold one more cell keeps blinking. */
    CL_WITNESS_DEAD_UP,       /* Up is ignored. */
    CL_WITNESS_FLICKER        /* The Up cell goes dark for one frame, once. */
} cl_witness_variant;

/* Emit an original raw V810 cartridge with a reset vector. Returns false for
 * an unsupported pair or when the program does not fit. */
bool cl_make_witness(uint8_t rom[static CL_WITNESS_SIZE], cl_witness_kind kind,
                     cl_witness_variant variant);

#endif
