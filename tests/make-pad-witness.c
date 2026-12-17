/* SPDX-License-Identifier: Apache-2.0 */
/* Write one variant of the authored pad cartridge for the picture checker. */
#include "witness-cart.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    static const struct { const char *name; cl_witness_variant variant; } variants[] = {
        {"positive", CL_WITNESS_POSITIVE},
        {"blank", CL_WITNESS_BLANK},
        {"uniform", CL_WITNESS_UNIFORM},
        {"drift", CL_WITNESS_DRIFT},
        {"held-stop", CL_WITNESS_HELD_STOP},
        {"held-restless", CL_WITNESS_HELD_RESTLESS},
        {"dead-up", CL_WITNESS_DEAD_UP},
        {"flicker", CL_WITNESS_FLICKER}
    };
    if (argc != 3) {
        fputs("usage: make-pad-witness VARIANT OUTPUT\n", stderr);
        return 1;
    }
    static uint8_t rom[CL_WITNESS_SIZE];
    for (size_t i = 0; i < sizeof(variants) / sizeof(variants[0]); ++i) {
        if (strcmp(argv[1], variants[i].name) != 0)
            continue;
        if (!cl_make_witness(rom, CL_WITNESS_PAD, variants[i].variant))
            return 1;
        FILE *output = fopen(argv[2], "wb");
        if (output == NULL)
            return 1;
        const bool written = fwrite(rom, 1, sizeof(rom), output) == sizeof(rom);
        return fclose(output) == 0 && written ? 0 : 1;
    }
    return 1;
}
