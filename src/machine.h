/* SPDX-License-Identifier: Apache-2.0 */
#ifndef CRIMSONLAD_MACHINE_H
#define CRIMSONLAD_MACHINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devices.h"
#define CL_RESET_PC UINT32_C(0xfffffff0)
#define CL_WRAM_SIZE UINT32_C(65536)
#define CL_ROM_MIN UINT32_C(1024)
#define CL_ROM_MAX UINT32_C(0x01000000)

typedef enum {
    CL_CART_OK,
    CL_CART_MALFORMED,
    CL_CART_UNSUPPORTED
} cl_cart_result;

typedef enum {
    CL_RUN_BUDGET,
    CL_RUN_NO_CARTRIDGE,
    CL_RUN_UNSUPPORTED_OPCODE,
    CL_RUN_UNMAPPED_BUS,
    CL_RUN_PENDING_INTERRUPT,
    CL_RUN_UNSUPPORTED_DRAWING
} cl_run_result;

typedef struct {
    uint32_t regs[32];
    uint32_t pc;
    uint32_t psw;
    uint16_t instruction;
    uint16_t operand;
    unsigned cycles_left;
    bool halted;
} cl_cpu;

typedef struct {
    cl_cpu cpu;
    cl_devices devices;
    uint8_t wram[CL_WRAM_SIZE];
    const uint8_t *rom;
    uint32_t rom_mask;
    uint64_t clock;
    cl_run_result stop;
} cl_machine;

/* Zero-initialize a machine before first use. A successful load borrows immutable
 * ROM until the next successful load. Rejected loads preserve machine state. */
cl_cart_result cl_validate_cart(const uint8_t *rom, size_t length);
cl_cart_result cl_load(cl_machine *machine, const uint8_t *rom, size_t length);
void cl_reset(cl_machine *machine);
/* Advance by up to this many 20 MHz guest cycles. Instructions commit on
 * retirement. A guest fault keeps its instruction PC until reset. HALT leaves
 * the guest clock running. An interrupt the CPU would accept stops the guest
 * after a retirement or a halted step, with the PC of the next instruction. */
cl_run_result cl_run(cl_machine *machine, uint32_t cycles);
const char *cl_cart_result_name(cl_cart_result result);
const char *cl_run_result_name(cl_run_result result);

#endif
