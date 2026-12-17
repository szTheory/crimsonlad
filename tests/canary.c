/* SPDX-License-Identifier: Apache-2.0 */
/* Authored faults that the sanitized build must report. Exiting 0 means the
   sanitizer is inert. */
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc != 2)
        return 0;
    if (strcmp(argv[1], "heap") == 0) {
        volatile size_t length = 4; /* Keeps the overrun unknown at compile time. */
        volatile uint8_t sink;
        /* Reloading the pointer hides its object size, so ASan sees the read
           before the UBSan object-size check can. */
        uint8_t *volatile block = calloc(length, 1);
        if (block == NULL)
            return 0;
        sink = block[length];
        (void)sink;
        free(block);
    } else if (strcmp(argv[1], "overflow") == 0) {
        volatile int value = INT_MAX;
        value = value + 1;
    }
    return 0;
}
