/* SPDX-License-Identifier: Apache-2.0 */
#ifndef CRIMSONLAD_DIAGNOSTIC_H
#define CRIMSONLAD_DIAGNOSTIC_H

#include <stdbool.h>
#include <stdint.h>

#define CL_DIAGNOSTIC_SIZE 8192u

/* Emit an original raw V810 cartridge with a reset vector and title. */
bool cl_make_diagnostic(uint8_t rom[static CL_DIAGNOSTIC_SIZE], uint8_t repeat);

#endif
