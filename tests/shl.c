/* SPDX-License-Identifier: Apache-2.0 */
#include "machine.h"
#include "shl-witness.h"

#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define GUEST_BUDGET UINT32_C(200)
#define ROM_PC (CL_RESET_PC + 16u - CL_SHL_ROM_SIZE)

int main(void)
{
    if (signal(SIGALRM, SIG_DFL) == SIG_ERR)
        return 1;
    alarm(15);
    cl_machine machine = {0};
    if (cl_load(&machine, cl_shl_cartridge, sizeof(cl_shl_cartridge)) != CL_CART_OK)
        return 1;
    const cl_run_result result = cl_run(&machine, GUEST_BUDGET);
    if (result != CL_RUN_BUDGET) {
        fprintf(stderr, "%s at PC=%08" PRIx32 " instruction=%04" PRIx16
                        " guest clocks=%" PRIu64 "\n",
                cl_run_result_name(result), machine.cpu.pc, machine.cpu.instruction,
                machine.clock);
        return 1;
    }

    static const uint8_t pass[] = {0x21, 0x4c, 0x48, 0x53};
    if (!machine.cpu.halted || memcmp(machine.wram, pass, sizeof(pass)) != 0) {
        fputs("Immediate SHL guest assertion failed\n", stderr);
        return 1;
    }

    uint8_t wrong[sizeof(cl_shl_cartridge)];
    memcpy(wrong, cl_shl_cartridge, sizeof(wrong));
    /* Count 2 produces 0x80000004 with the same flags as count 1. */
    wrong[CL_SHL_FIRST_OFFSET] = 0x62;
    if (cl_load(&machine, wrong, sizeof(wrong)) != CL_CART_OK ||
        cl_run(&machine, GUEST_BUDGET) != CL_RUN_BUDGET || !machine.cpu.halted ||
        machine.cpu.pc != ROM_PC + CL_SHL_WRONG_RESULT_PC_OFFSET ||
        memcmp(machine.wram, pass, sizeof(pass)) == 0) {
        fputs("Immediate SHL wrong-result control did not stop at the guest comparison\n",
              stderr);
        return 1;
    }
    puts("Immediate SHL guest assertions passed and rejected the wrong-result control");
    return 0;
}
