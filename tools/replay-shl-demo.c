/* SPDX-License-Identifier: Apache-2.0 */
/* Local probe for a cartridge that is not distributed with this project. */
#include "machine.h"

#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

#define DEMO_SIZE 65536u
#define GUEST_BUDGET UINT32_C(4000000)

int main(int argc, char **argv)
{
    if (argc != 2) {
        fputs("Expected one digest-verified demo cartridge\n", stderr);
        return 1;
    }

    if (signal(SIGALRM, SIG_DFL) == SIG_ERR) {
        fputs("Could not set the replay watchdog\n", stderr);
        return 1;
    }
    alarm(5);
    uint8_t rom[DEMO_SIZE];
    FILE *file = fopen(argv[1], "rb");
    if (file == NULL) {
        fputs("Could not open demo cartridge\n", stderr);
        return 1;
    }

    const size_t length = fread(rom, 1, sizeof(rom), file);
    const bool valid = length == sizeof(rom) && fgetc(file) == EOF &&
                       !ferror(file);
    if (fclose(file) != 0 || !valid) {
        fputs("Could not read a 65536-byte demo cartridge\n", stderr);
        return 1;
    }

    cl_machine machine = {0};
    if (cl_load(&machine, rom, length) != CL_CART_OK) {
        fputs("Demo cartridge refused\n", stderr);
        return 1;
    }

    const cl_run_result stop = cl_run(&machine, GUEST_BUDGET);
    printf("%s at PC=%08" PRIx32 " instruction=%04" PRIx16
           " operand=%04" PRIx16 " guest clocks=%" PRIu64 "\n",
           cl_run_result_name(stop), machine.cpu.pc, machine.cpu.instruction,
           machine.cpu.operand, machine.clock);
    return stop == CL_RUN_BUDGET ? 1 : 0;
}
