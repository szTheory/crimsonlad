/* SPDX-License-Identifier: Apache-2.0 */
#include "machine.h"
#include "shr-witness.h"

#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define GUEST_BUDGET UINT32_C(200)
#define ROM_PC (CL_RESET_PC + 16u - CL_SHR_ROM_SIZE)

static int run_witness(bool baseline)
{
    cl_machine machine = {0};
    if (cl_load(&machine, cl_shr_cartridge, sizeof(cl_shr_cartridge)) != CL_CART_OK)
        return 1;
    const cl_run_result result = cl_run(&machine, GUEST_BUDGET);
    if (result != CL_RUN_BUDGET) {
        fprintf(stderr, "%s at PC=%08" PRIx32 " instruction=%04" PRIx16
                        " guest clocks=%" PRIu64 "\n",
                cl_run_result_name(result), machine.cpu.pc, machine.cpu.instruction,
                machine.clock);
    }
    if (baseline) {
        return result == CL_RUN_UNSUPPORTED_OPCODE &&
               machine.cpu.pc == ROM_PC + CL_SHR_FIRST_OFFSET &&
               machine.cpu.instruction == 0x5461 && machine.clock == 9 ? 0 : 1;
    }

    static const uint8_t pass[] = {0x21, 0x52, 0x48, 0x53};
    if (result != CL_RUN_BUDGET || !machine.cpu.halted ||
        memcmp(machine.wram, pass, sizeof(pass)) != 0) {
        fputs("Immediate SHR guest assertion failed\n", stderr);
        return 1;
    }

    uint8_t wrong[sizeof(cl_shr_cartridge)];
    memcpy(wrong, cl_shr_cartridge, sizeof(wrong));
    /* Shift by 2 instead of 1. Both discard a 1 last, but the results differ.
     * The stopping PC must be immediately after the result assertion's HALT. */
    wrong[CL_SHR_FIRST_OFFSET] = 0x62;
    if (cl_load(&machine, wrong, sizeof(wrong)) != CL_CART_OK ||
        cl_run(&machine, GUEST_BUDGET) != CL_RUN_BUDGET || !machine.cpu.halted ||
        machine.cpu.pc != ROM_PC + CL_SHR_WRONG_RESULT_PC_OFFSET ||
        memcmp(machine.wram, pass, sizeof(pass)) == 0) {
        fputs("Immediate SHR wrong-result control did not stop at the guest comparison\n",
              stderr);
        return 1;
    }
    puts("Immediate SHR guest assertions passed and rejected the wrong-result control");
    return 0;
}

int main(int argc, char **argv)
{
    if ((argc != 1 && (argc != 2 || strcmp(argv[1], "--baseline") != 0)) ||
        signal(SIGALRM, SIG_DFL) == SIG_ERR)
        return 1;
    alarm(15);
    return run_witness(argc == 2);
}
