/* SPDX-License-Identifier: Apache-2.0 */
#include "diagnostic.h"

#include <stdio.h>

int main(int argc, char **argv)
{
    if (argc != 2) {
        fputs("usage: make-diagnostic OUTPUT.vb\n", stderr);
        return 1;
    }
    uint8_t rom[CL_DIAGNOSTIC_SIZE];
    if (!cl_make_diagnostic(rom, 0))
        return 1;
    FILE *output = fopen(argv[1], "wb");
    if (output == NULL)
        return 1;
    const bool written = fwrite(rom, 1, sizeof(rom), output) == sizeof(rom);
    return fclose(output) == 0 && written ? 0 : 1;
}
