/* SPDX-License-Identifier: Apache-2.0 */
#ifndef CRIMSONLAD_SHR_WITNESS_H
#define CRIMSONLAD_SHR_WITNESS_H

#include <stdint.h>

enum {
    CL_SHR_ROM_SIZE = 1024,
    CL_SHR_FIRST_OFFSET = 0x12,
    CL_SHR_WRONG_RESULT_PC_OFFSET = 0x32,
    CL_SHR_MARKER_X = 64,
    CL_SHR_MARKER_Y = 48
};

/* Encode original V810 guest instructions directly as little-endian bytes.
 * SHR results and flag expectations follow NEC U10082EJ1V0UM00, p. 93. */
#define CL_SHR_WORD(word) (uint8_t)(word), (uint8_t)((word) >> 8)
#define CL_SHR_OP(op, low, dest) CL_SHR_WORD(((op) << 10) | ((dest) << 5) | (low))
#define CL_SHR_LONG(op, base, dest, imm) CL_SHR_OP(op, base, dest), CL_SHR_WORD(imm)
#define CL_SHR_MOVHI(dest, imm) CL_SHR_LONG(0x2f, 0, dest, imm)
#define CL_SHR_ORI(dest, imm) CL_SHR_LONG(0x2c, dest, dest, imm)
/* The expected condition branches over a HALT. Branches preserve the flags. */
#define CL_SHR_REQUIRE(condition) CL_SHR_WORD(0x8004u | ((condition) << 9)), CL_SHR_WORD(0x6800)
#define CL_SHR_FLAGS(carry, sign, zero) \
    CL_SHR_REQUIRE((carry) ? 1u : 9u), CL_SHR_REQUIRE(8u), \
    CL_SHR_REQUIRE((sign) ? 4u : 12u), CL_SHR_REQUIRE((zero) ? 2u : 10u)
#define CL_SHR_COMPARE(reg) CL_SHR_OP(0x03, reg, 3), CL_SHR_REQUIRE(2u)

static const uint8_t cl_shr_cartridge[CL_SHR_ROM_SIZE] = {
    CL_SHR_MOVHI(3, 0x8000), CL_SHR_ORI(3, 3),
    CL_SHR_MOVHI(4, 0x7fff), CL_SHR_ORI(4, 0xffff),
    CL_SHR_OP(0x11, 1, 4), /* Seed overflow and sign before the first SHR. */

    [CL_SHR_FIRST_OFFSET] = CL_SHR_OP(0x15, 1, 3),
    CL_SHR_FLAGS(1, 0, 0), /* 0x80000003 by 1 gives 0x40000001. */
    CL_SHR_MOVHI(5, 0x4000), CL_SHR_ORI(5, 1), CL_SHR_COMPARE(5),

    CL_SHR_MOVHI(3, 0x8000),
    CL_SHR_OP(0x10, 31, 4), CL_SHR_OP(0x11, 1, 4), /* Seed carry and zero. */
    CL_SHR_OP(0x15, 0, 3),
    CL_SHR_FLAGS(0, 1, 0), /* Count zero preserves 0x80000000. */
    CL_SHR_MOVHI(5, 0x8000), CL_SHR_COMPARE(5),

    CL_SHR_OP(0x15, 31, 3),
    CL_SHR_FLAGS(0, 0, 0), /* 0x80000000 by 31 gives 1. */
    CL_SHR_OP(0x10, 1, 5), CL_SHR_COMPARE(5),

    CL_SHR_MOVHI(3, 0x7fff), CL_SHR_ORI(3, 0xffff),
    CL_SHR_OP(0x15, 31, 3),
    CL_SHR_FLAGS(1, 0, 1), /* 0x7fffffff by 31 gives 0. */
    CL_SHR_COMPARE(0),

    /* Success markers in WRAM and the left VIP framebuffer. */
    CL_SHR_MOVHI(1, 0x0500), CL_SHR_MOVHI(2, 0x5348), CL_SHR_ORI(2, 0x5221),
    CL_SHR_LONG(0x37, 1, 2, 0),
    CL_SHR_LONG(0x28, 0, 2, 0xe4),
    CL_SHR_LONG(0x34, 0, 2, CL_SHR_MARKER_X * 64 + CL_SHR_MARKER_Y / 4),
    CL_SHR_MOVHI(1, 5), CL_SHR_ORI(1, 0xf800),
    CL_SHR_LONG(0x28, 0, 2, 0x0202), CL_SHR_LONG(0x35, 1, 2, 0x22),
    CL_SHR_WORD(0x6800),

    /* Normal reset at the last 16 bytes jumps to the ROM mirror at offset 0. */
    [CL_SHR_ROM_SIZE - 16] = CL_SHR_WORD(0xabff), CL_SHR_WORD(0xfc10)
};

#undef CL_SHR_COMPARE
#undef CL_SHR_FLAGS
#undef CL_SHR_REQUIRE
#undef CL_SHR_ORI
#undef CL_SHR_MOVHI
#undef CL_SHR_LONG
#undef CL_SHR_OP
#undef CL_SHR_WORD

#endif
