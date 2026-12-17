/* SPDX-License-Identifier: Apache-2.0 */
#ifndef CRIMSONLAD_SHL_WITNESS_H
#define CRIMSONLAD_SHL_WITNESS_H

#include <stdint.h>

enum {
    CL_SHL_ROM_SIZE = 1024,
    CL_SHL_FIRST_OFFSET = 0x12,
    CL_SHL_WRONG_RESULT_PC_OFFSET = 0x32
};

/* Original guest instructions. Expectations follow NEC U10082EJ1V0UM00, p. 92. */
#define CL_SHL_WORD(word) (uint8_t)(word), (uint8_t)((word) >> 8)
#define CL_SHL_OP(op, low, dest) CL_SHL_WORD(((op) << 10) | ((dest) << 5) | (low))
#define CL_SHL_LONG(op, base, dest, imm) CL_SHL_OP(op, base, dest), CL_SHL_WORD(imm)
#define CL_SHL_MOVHI(dest, imm) CL_SHL_LONG(0x2f, 0, dest, imm)
#define CL_SHL_ORI(dest, imm) CL_SHL_LONG(0x2c, dest, dest, imm)
/* Branch over HALT only when the asserted condition holds. */
#define CL_SHL_REQUIRE(condition) CL_SHL_WORD(0x8004u | ((condition) << 9)), CL_SHL_WORD(0x6800)
#define CL_SHL_FLAGS(carry, sign, zero) \
    CL_SHL_REQUIRE((carry) ? 1u : 9u), CL_SHL_REQUIRE(8u), \
    CL_SHL_REQUIRE((sign) ? 4u : 12u), CL_SHL_REQUIRE((zero) ? 2u : 10u)
#define CL_SHL_COMPARE(reg) CL_SHL_OP(0x03, reg, 3), CL_SHL_REQUIRE(2u)

static const uint8_t cl_shl_cartridge[CL_SHL_ROM_SIZE] = {
    CL_SHL_MOVHI(3, 0xe000), CL_SHL_ORI(3, 1),
    CL_SHL_MOVHI(4, 0x7fff), CL_SHL_ORI(4, 0xffff),
    CL_SHL_OP(0x11, 1, 4), /* Seed OV before the first SHL. */

    [CL_SHL_FIRST_OFFSET] = CL_SHL_OP(0x14, 1, 3),
    CL_SHL_FLAGS(1, 1, 0), /* 0xe0000001 by 1 gives 0xc0000002. */
    CL_SHL_MOVHI(5, 0xc000), CL_SHL_ORI(5, 2), CL_SHL_COMPARE(5),

    CL_SHL_MOVHI(3, 0x8000),
    CL_SHL_OP(0x10, 31, 4), CL_SHL_OP(0x11, 1, 4), /* Seed CY and Z. */
    CL_SHL_OP(0x14, 0, 3),
    CL_SHL_FLAGS(0, 1, 0), /* Count zero preserves 0x80000000. */
    CL_SHL_MOVHI(5, 0x8000), CL_SHL_COMPARE(5),

    CL_SHL_OP(0x10, 1, 3), CL_SHL_OP(0x14, 31, 3),
    CL_SHL_FLAGS(0, 1, 0), /* 1 by 31 gives 0x80000000. */
    CL_SHL_COMPARE(5),

    CL_SHL_OP(0x10, 2, 3), CL_SHL_OP(0x14, 31, 3),
    CL_SHL_FLAGS(1, 0, 1), /* 2 by 31 gives zero. */
    CL_SHL_COMPARE(0),

    CL_SHL_MOVHI(1, 0x0500), CL_SHL_MOVHI(2, 0x5348), CL_SHL_ORI(2, 0x4c21),
    CL_SHL_LONG(0x37, 1, 2, 0),
    CL_SHL_WORD(0x6800),

    /* Normal reset at the last 16 bytes jumps to the ROM mirror at offset 0. */
    [CL_SHL_ROM_SIZE - 16] = CL_SHL_WORD(0xabff), CL_SHL_WORD(0xfc10)
};

#undef CL_SHL_COMPARE
#undef CL_SHL_FLAGS
#undef CL_SHL_REQUIRE
#undef CL_SHL_ORI
#undef CL_SHL_MOVHI
#undef CL_SHL_LONG
#undef CL_SHL_OP
#undef CL_SHL_WORD

#endif
