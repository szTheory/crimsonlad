/* SPDX-License-Identifier: Apache-2.0 */
/* Run a cartridge under a guest clock budget and a host watchdog. Messages are
   fixed text so that local paths stay out of logs.
   Exit status: 0 budget reached, 2 guest stop, 1 usage or file error. */
#include "machine.h"

#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define WATCHDOG_SECONDS 60u

static bool parse_clocks(const char *text, uint32_t *clocks)
{
    /* strtoull also takes space and a sign; require a leading digit. */
    if (text[0] < '0' || text[0] > '9')
        return false;
    char *end;
    /* An overflowing value saturates and fails the range check. */
    const unsigned long long value = strtoull(text, &end, 10);
    if (*end != '\0' || value == 0 || value > UINT32_MAX)
        return false;
    *clocks = (uint32_t)value;
    return true;
}

/* The buffer holds CL_ROM_MAX bytes. A longer file is refused. */
static bool read_cartridge(const char *path, uint8_t *rom, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL)
        return false;
    *length = fread(rom, 1, CL_ROM_MAX, file);
    bool complete = !ferror(file);
    /* A full buffer has not reached the end of the file yet. */
    if (complete && !feof(file))
        complete = fgetc(file) == EOF && !ferror(file);
    return fclose(file) == 0 && complete;
}

static int replay(const uint8_t *rom, size_t length, uint32_t clocks)
{
    static cl_machine machine;
    if (cl_load(&machine, rom, length) != CL_CART_OK) {
        fputs("Cartridge refused\n", stderr);
        return 1;
    }
    const cl_run_result stop = cl_run(&machine, clocks);
    printf("%s at PC=%08" PRIx32 " instruction=%04" PRIx16
           " operand=%04" PRIx16 " guest clocks=%" PRIu64 "\n",
           cl_run_result_name(stop), machine.cpu.pc, machine.cpu.instruction,
           machine.cpu.operand, machine.clock);
    return stop == CL_RUN_BUDGET ? 0 : 2;
}

int main(int argc, char **argv)
{
    uint32_t clocks;
    if (argc != 3 || !parse_clocks(argv[2], &clocks)) {
        fputs("usage: replay ROM CLOCKS (1 to 4294967295)\n", stderr);
        return 1;
    }
    if (signal(SIGALRM, SIG_DFL) == SIG_ERR) {
        fputs("Could not set the replay watchdog\n", stderr);
        return 1;
    }
    alarm(WATCHDOG_SECONDS);

    uint8_t *rom = malloc(CL_ROM_MAX);
    if (rom == NULL) {
        fputs("Could not allocate the cartridge buffer\n", stderr);
        return 1;
    }
    size_t length = 0;
    int status = 1;
    if (read_cartridge(argv[1], rom, &length))
        status = replay(rom, length, clocks);
    else
        fputs("Could not read the cartridge\n", stderr);
    free(rom);
    return status;
}
