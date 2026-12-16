/* SPDX-License-Identifier: Apache-2.0 */
#include "machine.h"

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define WITNESS_CLOCKS UINT32_C(100)

/*
 * Original reset ROM. At offset 0:
 *   MOV 7,r3; CMP 7,r3; BE +4; reserved opcode
 *   MOVHI 0x0500,r0,r1; MOVHI 0xcafe,r0,r2; ORI 0xbabe,r2,r2
 *   ST.W r2,4[r1]; HALT
 * At the reset mirror: JR to offset 0.
 */
static const uint8_t cartridge[CL_ROM_MIN] = {
    0x67, 0x40, 0x67, 0x4c, 0x04, 0x84, 0x00, 0x6c,
    0x20, 0xbc, 0x00, 0x05, 0x40, 0xbc, 0xfe, 0xca,
    0x42, 0xb0, 0xbe, 0xba, 0x41, 0xdc, 0x04, 0x00,
    0x00, 0x68,
    [CL_ROM_MIN - 16] = 0xff, 0xab, 0x10, 0xfc
};

static void check_witness(const cl_machine *m)
{
    static const uint8_t expected[] = {0xbe, 0xba, 0xfe, 0xca};
    assert(m->cpu.halted);
    assert(m->cpu.regs[0] == 0 && m->cpu.regs[3] == 7);
    assert(memcmp(m->wram + 4, expected, sizeof(expected)) == 0);
    assert(m->clock == WITNESS_CLOCKS);
}

static void check_generated_inputs(uint8_t *bytes, size_t capacity)
{
    uint32_t seed = UINT32_C(0x1a6d992b);
    for (unsigned sample = 0; sample < 256; ++sample) {
        cl_machine m = {0};
        for (size_t i = 0; i < capacity; ++i) {
            seed = seed * UINT32_C(1664525) + UINT32_C(1013904223);
            bytes[i] = (uint8_t)(seed >> 24);
        }
        const size_t length = sample % 2 == 0 ? capacity : seed % capacity;
        if (cl_load(&m, bytes, length) != CL_CART_OK)
            continue;
        const cl_run_result result = cl_run(&m, WITNESS_CLOCKS);
        assert(result == CL_RUN_BUDGET || result == CL_RUN_UNSUPPORTED_OPCODE ||
               result == CL_RUN_UNMAPPED_BUS);
        assert(m.clock <= WITNESS_CLOCKS && m.cpu.regs[0] == 0);
    }
}

int main(void)
{
    /* The test runner is POSIX. Keep its watchdog independent of guest time. */
    if (signal(SIGALRM, SIG_DFL) == SIG_ERR)
        return 1;
    alarm(15);
    cl_machine m = {0};
    uint8_t variant[2 * CL_ROM_MIN] = {0};

    assert(cl_run(&m, WITNESS_CLOCKS) == CL_RUN_NO_CARTRIDGE);
    assert(cl_load(&m, NULL, sizeof(cartridge)) == CL_CART_MALFORMED);
    assert(cl_load(&m, cartridge, CL_ROM_MIN - 1) == CL_CART_MALFORMED);
    assert(cl_load(&m, variant, CL_ROM_MIN + 1) == CL_CART_UNSUPPORTED);
    assert(cl_load(&m, cartridge, (size_t)CL_ROM_MAX * 2u) == CL_CART_UNSUPPORTED);

    assert(cl_load(&m, cartridge, sizeof(cartridge)) == CL_CART_OK);
    assert(m.cpu.pc == CL_RESET_PC && m.cpu.psw == 0x8000u);
    assert(cl_run(&m, 0) == CL_RUN_BUDGET && m.cpu.pc == CL_RESET_PC);
    assert(cl_run(&m, 1) == CL_RUN_BUDGET);
    assert(m.cpu.pc == CL_RESET_PC);
    assert(cl_run(&m, 2) == CL_RUN_BUDGET);
    assert(m.cpu.pc == UINT32_C(0xfffffc00));
    assert(cl_run(&m, 11) == CL_RUN_BUDGET && m.wram[4] == 0);
    assert(cl_run(&m, 1) == CL_RUN_BUDGET && m.wram[4] == 0xbe);
    assert(cl_run(&m, WITNESS_CLOCKS - 15) == CL_RUN_BUDGET);
    check_witness(&m);

    assert(cl_load(&m, variant, CL_ROM_MIN + 1) == CL_CART_UNSUPPORTED);
    check_witness(&m);
    cl_reset(&m);
    assert(m.clock == 0 && m.wram[4] == 0);
    assert(cl_run(&m, WITNESS_CLOCKS) == CL_RUN_BUDGET);
    check_witness(&m);

    memcpy(variant, cartridge, sizeof(cartridge));
    variant[CL_ROM_MIN - 16] = 0;
    variant[CL_ROM_MIN - 15] = 0x6c;
    assert(cl_load(&m, variant, CL_ROM_MIN) == CL_CART_OK);
    assert(cl_run(&m, WITNESS_CLOCKS) == CL_RUN_UNSUPPORTED_OPCODE);
    assert(m.cpu.pc == CL_RESET_PC && m.clock == 1 && m.wram[4] == 0);
    assert(cl_run(&m, WITNESS_CLOCKS) == CL_RUN_UNSUPPORTED_OPCODE);

    m = (cl_machine){0};
    variant[CL_ROM_MIN - 15] = 0x8a; /* BR with zero displacement. */
    assert(cl_load(&m, variant, CL_ROM_MIN) == CL_CART_OK);
    assert(cl_run(&m, WITNESS_CLOCKS) == CL_RUN_BUDGET);
    assert(m.cpu.pc == CL_RESET_PC && m.wram[4] == 0 && m.clock == WITNESS_CLOCKS);

    /* A 2 KiB cart with the original program at the end exercises a second mask. */
    m = (cl_machine){0};
    memset(variant, 0, CL_ROM_MIN);
    memcpy(variant + CL_ROM_MIN, cartridge, CL_ROM_MIN);
    assert(cl_load(&m, variant, sizeof(variant)) == CL_CART_OK);
    assert(cl_run(&m, WITNESS_CLOCKS) == CL_RUN_BUDGET);
    check_witness(&m);

    assert(strcmp(cl_cart_result_name(CL_CART_MALFORMED), "malformed cartridge") == 0);
    assert(strcmp(cl_cart_result_name(CL_CART_UNSUPPORTED), "unsupported cartridge geometry") == 0);
    assert(strcmp(cl_run_result_name(CL_RUN_UNSUPPORTED_OPCODE), "unsupported guest opcode") == 0);
    assert(strcmp(cl_run_result_name(CL_RUN_BUDGET), "guest budget exhausted") == 0);
    m = (cl_machine){0};
    check_generated_inputs(variant, sizeof(variant));
    puts("Cartridge reset witness and negative controls passed");
    return 0;
}
