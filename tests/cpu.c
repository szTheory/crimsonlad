/* SPDX-License-Identifier: Apache-2.0 */
#include "machine.h"

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SHL 0x04u
#define MUL 0x08u
#define SAR 0x17u
#define LDSR 0x1cu
#define PSW_ID 5u
#define CHCW_ID 24u
#define SENTINEL UINT32_C(0xa5a5a5a5)

/* One instruction at the reset vector. `low` is the reg1 number, the SAR count
 * or the LDSR system register ID; `a` is loaded into reg1 for SHL and MUL only. */
typedef struct {
    unsigned op, reg2, low;
    uint32_t a, b, psw;
    uint32_t want, want_r30, want_psw;
    unsigned clocks;
    bool refused;
} row;

static const row rows[] = {
    /* SHL: the count is the low five bits of reg1. */
    {SHL, 2, 1, 1, 0x80000001, 0, 0x00000002, SENTINEL, 0x8, 1, false},
    {SHL, 2, 1, 0, 0x80000001, 0xf, 0x80000001, SENTINEL, 0x2, 1, false},
    {SHL, 2, 1, 32, 0x80000001, 0xf, 0x80000001, SENTINEL, 0x2, 1, false},
    {SHL, 2, 1, 31, 3, 0, 0x80000000, SENTINEL, 0xa, 1, false},
    {SHL, 2, 1, 31, 1, 0x8, 0x80000000, SENTINEL, 0x2, 1, false},
    {SHL, 2, 1, 33, 0x80000001, 0, 0x00000002, SENTINEL, 0x8, 1, false},
    {SHL, 2, 1, 1, 0x80000000, 0x4, 0, SENTINEL, 0x9, 1, false},
    {SHL, 2, 1, 1, 0x80000001, 0x000ff3f4, 2, SENTINEL, 0x000ff3f8, 1, false},

    /* SAR immediate. */
    {SAR, 2, 1, 0, 0x80000001, 0, 0xc0000000, SENTINEL, 0xa, 1, false},
    {SAR, 2, 31, 0, 0x80000000, 0x8, 0xffffffff, SENTINEL, 0x2, 1, false},
    {SAR, 2, 31, 0, 0x7fffffff, 0x4, 0, SENTINEL, 0x9, 1, false},
    {SAR, 2, 0, 0, 0x80000001, 0xf, 0x80000001, SENTINEL, 0x2, 1, false},
    {SAR, 2, 0, 0, 0, 0x8, 0, SENTINEL, 0x1, 1, false},
    {SAR, 2, 1, 0, 6, 0x000ff3f4, 3, SENTINEL, 0x000ff3f0, 1, false},

    /* MUL: r30 takes the high word, then reg2 takes the low word. */
    {MUL, 2, 1, 5, 0xfffffffd, 0, 0xfffffff1, 0xffffffff, 0x2, 13, false},
    {MUL, 2, 1, 6, 7, 0x5, 42, 0, 0, 13, false},
    {MUL, 2, 1, 6, 7, 0x8, 42, 0, 0x8, 13, false},
    {MUL, 2, 1, 0xffffffff, 0x80000000, 0, 0x80000000, 0, 0x6, 13, false},
    {MUL, 2, 1, 0x80000000, 0x80000000, 0, 0, 0x40000000, 0x5, 13, false},
    {MUL, 2, 1, 0x10000, 0x10000, 0, 0, 1, 0x5, 13, false},
    {MUL, 2, 1, 2, 0x80000000, 0x000ff3f8, 0, 0xffffffff, 0x000ff3fd, 13, false},
    /* reg2 = r30: the low word is written last. */
    {MUL, 30, 1, 0x10000, 0x10003, 0, 0x00030000, 0x00030000, 0x4, 13, false},
    /* reg1 = r30: the operand is read before r30 is written. */
    {MUL, 2, 30, 0xfffffffd, 5, 0, 0xfffffff1, 0xffffffff, 0x2, 13, false},
    /* reg2 = r0 reads zero, keeps zero, and r30 is still written. */
    {MUL, 0, 1, 0x80000000, 0, 0x2, 0, 0, 0x1, 13, false},
    {MUL, 2, 2, 0, 0xffff0000, 0, 0, 1, 0x5, 13, false},

    /* LDSR to PSW keeps the defined bits only. */
    {LDSR, 10, PSW_ID, 0, 0xffffffff, 0, 0xffffffff, SENTINEL, 0x000ff3ff, 8, false},
    {LDSR, 10, PSW_ID, 0, 0, 0x000ff3ff, 0, SENTINEL, 0, 8, false},
    {LDSR, 10, PSW_ID, 0, 0x00000c05, 0x2, 0x00000c05, SENTINEL, 0x5, 8, false},
    /* LDSR to CHCW: clear and enable change nothing here. */
    {LDSR, 10, CHCW_ID, 0, 1, 0x800f, 1, SENTINEL, 0x800f, 8, false},
    {LDSR, 10, CHCW_ID, 0, 2, 0x800f, 2, SENTINEL, 0x800f, 8, false},
    /* Cache dump and restore, and every other system register, stop. */
    {LDSR, 10, CHCW_ID, 0, 0x10, 0x800f, 0x10, SENTINEL, 0x800f, 8, true},
    {LDSR, 10, CHCW_ID, 0, 0x20, 0x800f, 0x20, SENTINEL, 0x800f, 8, true},
    {LDSR, 10, 0, 0, 2, 0x800f, 2, SENTINEL, 0x800f, 8, true},
    {LDSR, 10, 1, 0, 2, 0x800f, 2, SENTINEL, 0x800f, 8, true},
    {LDSR, 10, 2, 0, 2, 0x800f, 2, SENTINEL, 0x800f, 8, true},
    {LDSR, 10, 3, 0, 2, 0x800f, 2, SENTINEL, 0x800f, 8, true},
    {LDSR, 10, 4, 0, 2, 0x800f, 2, SENTINEL, 0x800f, 8, true},
    {LDSR, 10, 6, 0, 2, 0x800f, 2, SENTINEL, 0x800f, 8, true},
    {LDSR, 10, 7, 0, 2, 0x800f, 2, SENTINEL, 0x800f, 8, true},
    {LDSR, 10, 25, 0, 2, 0x800f, 2, SENTINEL, 0x800f, 8, true},
    {LDSR, 10, 31, 0, 2, 0x800f, 2, SENTINEL, 0x800f, 8, true},
};

/* Return false on any mismatch so that main can also require rejections. */
static bool check_row(const row *r)
{
    static uint8_t rom[CL_ROM_MIN];
    static cl_machine machine;
    const unsigned instruction = (r->op << 10) | (r->reg2 << 5) | r->low;
    memset(rom, 0, sizeof(rom));
    rom[CL_ROM_MIN - 16] = (uint8_t)instruction;
    rom[CL_ROM_MIN - 15] = (uint8_t)(instruction >> 8);
    if (cl_load(&machine, rom, sizeof(rom)) != CL_CART_OK)
        return false;

    uint32_t *regs = machine.cpu.regs;
    regs[30] = SENTINEL;
    if (r->op == SHL || r->op == MUL)
        regs[r->low] = r->a;
    if (r->reg2 != 0)
        regs[r->reg2] = r->b;
    machine.cpu.psw = r->psw;

    uint32_t want[32];
    memcpy(want, regs, sizeof(want));
    want[30] = r->want_r30;
    if (r->reg2 != 0)
        want[r->reg2] = r->want;

    if (cl_run(&machine, r->clocks - 1u) != CL_RUN_BUDGET ||
        machine.cpu.pc != CL_RESET_PC)
        return false;
    const cl_run_result result = cl_run(&machine, 1);
    if (result != (r->refused ? CL_RUN_UNSUPPORTED_OPCODE : CL_RUN_BUDGET))
        return false;
    return machine.cpu.pc == CL_RESET_PC + (r->refused ? 0u : 2u) &&
           machine.cpu.psw == r->want_psw && machine.clock == r->clocks &&
           memcmp(regs, want, sizeof(want)) == 0;
}

/* A failed fetch must not report the previous instruction's words. */
static bool check_fetch_stop(void)
{
    static uint8_t rom[CL_ROM_MIN];
    static cl_machine machine;
    rom[CL_ROM_MIN - 16] = 10u;           /* JMP [r10] */
    rom[CL_ROM_MIN - 15] = 0x06u << 2;
    if (cl_load(&machine, rom, sizeof(rom)) != CL_CART_OK)
        return false;
    machine.cpu.regs[10] = UINT32_C(0x06000000);
    return cl_run(&machine, 16) == CL_RUN_UNMAPPED_BUS &&
           machine.cpu.pc == UINT32_C(0x06000000) &&
           machine.cpu.instruction == 0 && machine.cpu.operand == 0;
}

int main(void)
{
    if (signal(SIGALRM, SIG_DFL) == SIG_ERR)
        return 1;
    alarm(15);
    bool passed = true;
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
        if (!check_row(&rows[i])) {
            fprintf(stderr, "CPU row %zu failed\n", i);
            passed = false;
        }
    }
    if (!passed)
        return 1;

    /* A checker that accepts anything would pass every row above. */
    row wrong_result = rows[0];
    wrong_result.want ^= 4u;
    row wrong_clocks = rows[0];
    wrong_clocks.clocks += 1u;
    if (check_row(&wrong_result) || check_row(&wrong_clocks)) {
        fputs("CPU row checker accepted a wrong expectation\n", stderr);
        return 1;
    }
    if (!check_fetch_stop()) {
        fputs("Failed fetch kept stale instruction words\n", stderr);
        return 1;
    }
    puts("V810 SHL, SAR, MUL and LDSR rows passed and rejected the wrong-expectation controls");
    return 0;
}
