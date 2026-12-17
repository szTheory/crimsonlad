/* SPDX-License-Identifier: Apache-2.0 */
#include "machine.h"

#include <string.h>

#define ADDRESS_MASK UINT32_C(0x07ffffff)
#define FLAG_Z UINT32_C(1)
#define FLAG_S UINT32_C(2)
#define FLAG_OV UINT32_C(4)
#define FLAG_CY UINT32_C(8)
#define SIGN_BIT UINT32_C(0x80000000)
#define PSW_ID UINT32_C(0x1000)
#define PSW_EP UINT32_C(0x4000)
#define PSW_NP UINT32_C(0x8000)
#define VIP_INTERRUPT_LEVEL 4u

static uint32_t extend_sign(uint32_t value, uint32_t sign)
{
    return (value ^ sign) - sign;
}

static bool read_bus(const cl_machine *m, uint32_t address, unsigned width,
                     uint32_t *value)
{
    const uint32_t physical = address & ADDRESS_MASK;
    const uint8_t *bytes;
    uint32_t mask;
    switch (physical >> 24) {
    case 5:
        bytes = m->wram;
        mask = CL_WRAM_SIZE - 1;
        break;
    case 7:
        bytes = m->rom;
        mask = m->rom_mask;
        break;
    default:
        return cl_devices_read(&m->devices, physical, width, value);
    }
    *value = 0;
    for (unsigned byte = 0; byte < width; ++byte)
        *value |= (uint32_t)bytes[(physical + byte) & mask] << (8u * byte);
    return true;
}

static bool write_bus(cl_machine *m, uint32_t address, unsigned width,
                      uint32_t value)
{
    const uint32_t physical = address & ADDRESS_MASK;
    /* Inference: the references describe unmapped and register space, not ROM
       writes. A store to the ROM region has no effect. */
    if ((physical >> 24) == 7)
        return true;
    if ((physical >> 24) != 5)
        return cl_devices_write(&m->devices, physical, width, value);
    for (unsigned byte = 0; byte < width; ++byte)
        m->wram[(address + byte) & (CL_WRAM_SIZE - 1)] = (uint8_t)(value >> (8u * byte));
    return true;
}

static void set_flags(cl_cpu *cpu, uint32_t result, bool overflow, bool carry)
{
    cpu->psw &= ~(FLAG_Z | FLAG_S | FLAG_OV | FLAG_CY);
    if (result == 0)
        cpu->psw |= FLAG_Z;
    if ((result & SIGN_BIT) != 0)
        cpu->psw |= FLAG_S;
    if (overflow)
        cpu->psw |= FLAG_OV;
    if (carry)
        cpu->psw |= FLAG_CY;
}

static uint32_t add(cl_cpu *cpu, uint32_t a, uint32_t b)
{
    const uint32_t result = a + b;
    set_flags(cpu, result, ((a ^ result) & (b ^ result) & SIGN_BIT) != 0, result < a);
    return result;
}

static uint32_t subtract(cl_cpu *cpu, uint32_t a, uint32_t b)
{
    const uint32_t result = a - b;
    set_flags(cpu, result, ((a ^ b) & (a ^ result) & SIGN_BIT) != 0, a < b);
    return result;
}

static uint32_t logic(cl_cpu *cpu, uint32_t result)
{
    const bool carry = (cpu->psw & FLAG_CY) != 0;
    set_flags(cpu, result, false, carry);
    return result;
}

/* The count is below 32. */
static uint32_t shift_left(cl_cpu *cpu, uint32_t value, uint32_t count)
{
    const bool carry = count != 0 && ((value >> (32u - count)) & 1u) != 0;
    const uint32_t result = value << count;
    set_flags(cpu, result, false, carry);
    return result;
}

static uint32_t shift_right_arithmetic(cl_cpu *cpu, uint32_t value, uint32_t count)
{
    const bool carry = count != 0 && ((value >> (count - 1u)) & 1u) != 0;
    uint32_t result = value >> count;
    if (count != 0 && (value & SIGN_BIT) != 0)
        result |= ~(UINT32_MAX >> count);
    set_flags(cpu, result, false, carry);
    return result;
}

/* Signed 32 by 32 multiply. r30 takes the high word; the caller writes the
   low word to reg2 afterwards, so reg2 = r30 ends with the low word. */
static uint32_t multiply(cl_cpu *cpu, uint32_t a, uint32_t b)
{
    const int64_t x = (int64_t)a - ((a & SIGN_BIT) != 0 ? INT64_C(0x100000000) : 0);
    const int64_t y = (int64_t)b - ((b & SIGN_BIT) != 0 ? INT64_C(0x100000000) : 0);
    const uint64_t product = (uint64_t)(x * y);
    const uint32_t result = (uint32_t)product;
    const uint64_t extended =
        result | ((result & SIGN_BIT) != 0 ? UINT64_C(0xffffffff00000000) : 0);
    const bool carry = (cpu->psw & FLAG_CY) != 0;
    set_flags(cpu, result, product != extended, carry);
    cpu->regs[30] = (uint32_t)(product >> 32);
    return result;
}

static bool load_system_register(cl_cpu *cpu, uint32_t id, uint32_t value)
{
    switch (id) {
    case 5:
        /* PSW. The address-trap bit is stored as documented although no trap
           is modelled. No interrupt is delivered: cl_run stops when one would
           be accepted. Only the VIP can raise one here, since the timer enable
           is refused, the link never completes and the standard pad cannot
           raise the key interrupt. */
        cpu->psw = value & UINT32_C(0x000ff3ff);
        return true;
    case 24:
        /* CHCW. No cache is modelled, so clear and enable keep no state.
           Dump and restore would move data and are refused. */
        return (value & 0x30u) == 0;
    default:
        return false;
    }
}

static bool branch_taken(const cl_cpu *cpu, uint32_t condition)
{
    const bool overflow = (cpu->psw & FLAG_OV) != 0;
    const bool carry = (cpu->psw & FLAG_CY) != 0;
    const bool zero = (cpu->psw & FLAG_Z) != 0;
    const bool sign = (cpu->psw & FLAG_S) != 0;
    bool taken;
    switch (condition & 7u) {
    case 0: taken = overflow; break;
    case 1: taken = carry; break;
    case 2: taken = zero; break;
    case 3: taken = carry || zero; break;
    case 4: taken = sign; break;
    case 5: taken = true; break;
    case 6: taken = sign != overflow; break;
    default: taken = zero || (sign != overflow); break;
    }
    return taken != ((condition & 8u) != 0);
}

static bool begin_instruction(cl_machine *m)
{
    cl_cpu *cpu = &m->cpu;
    uint32_t instruction = 0;
    uint32_t operand = 0;
    const bool fetched = read_bus(m, cpu->pc, 2, &instruction) &&
        ((instruction >> 10) < 0x28u || read_bus(m, cpu->pc + 2, 2, &operand));
    /* A failed fetch leaves zero for what it could not read. */
    cpu->instruction = (uint16_t)instruction;
    cpu->operand = (uint16_t)operand;
    if (!fetched) {
        m->stop = CL_RUN_UNMAPPED_BUS;
        return false;
    }
    const uint32_t op = instruction >> 10;
    if ((instruction >> 13) == 4)
        cpu->cycles_left = branch_taken(cpu, (instruction >> 9) & 15u) ? 3u : 1u;
    else if (op == 0x06u || op == 0x2au || op == 0x2bu)
        cpu->cycles_left = 3;
    else if (op == 0x08u)
        cpu->cycles_left = 13;
    else if (op == 0x1cu)
        /* LDSR timing rests on the Sacred Tech Scroll alone. */
        cpu->cycles_left = 8;
    else if (op >= 0x30u && op <= 0x37u && (op & 3u) != 2u)
        cpu->cycles_left = (op & 3u) == 3u ? 4u : 3u;
    else
        cpu->cycles_left = 1;
    return true;
}

static void retire_instruction(cl_machine *m)
{
    cl_cpu *cpu = &m->cpu;
    const uint32_t pc = cpu->pc;
    const uint32_t instruction = cpu->instruction;
    const uint32_t operand = cpu->operand;
    uint32_t next = pc + 2;
    if ((instruction >> 13) == 4) {
        if (branch_taken(cpu, (instruction >> 9) & 15u))
            next = pc + extend_sign(instruction & 0x1feu, 0x100u);
        cpu->pc = next;
        return;
    }

    const uint32_t op = instruction >> 10;
    const uint32_t r1 = instruction & 31u;
    const uint32_t r2 = (instruction >> 5) & 31u;
    const uint32_t a = cpu->regs[r1];
    const uint32_t b = cpu->regs[r2];
    if (op >= 0x28u)
        next += 2;
    uint32_t result = b;
    bool write_register = true;
    switch (op) {
    case 0x00: result = a; break;
    case 0x01: result = add(cpu, b, a); break;
    case 0x02: result = subtract(cpu, b, a); break;
    case 0x03: (void)subtract(cpu, b, a); break;
    case 0x04: result = shift_left(cpu, b, a & 31u); break;
    case 0x06: next = a & ~UINT32_C(1); break;
    case 0x0c: result = logic(cpu, b | a); break;
    case 0x0d: result = logic(cpu, b & a); break;
    case 0x08: result = multiply(cpu, a, b); break;
    case 0x0e: result = logic(cpu, b ^ a); break;
    case 0x10: result = extend_sign(r1, 16); break;
    case 0x11: result = add(cpu, b, extend_sign(r1, 16)); break;
    case 0x13: (void)subtract(cpu, b, extend_sign(r1, 16)); break;
    case 0x14: result = shift_left(cpu, b, r1); break;
    case 0x15: {
        const bool carry = r1 != 0 && ((b >> (r1 - 1u)) & 1u) != 0;
        result = b >> r1;
        set_flags(cpu, result, false, carry);
        break;
    }
    case 0x17: result = shift_right_arithmetic(cpu, b, r1); break;
    case 0x1a: cpu->halted = true; break;
    case 0x1c:
        if (!load_system_register(cpu, r1, b)) {
            m->stop = CL_RUN_UNSUPPORTED_OPCODE;
            return;
        }
        write_register = false;
        break;
    case 0x28: result = a + extend_sign(operand, 0x8000u); break;
    case 0x29: result = add(cpu, a, extend_sign(operand, 0x8000u)); break;
    case 0x2a:
    case 0x2b: {
        const uint32_t displacement = (r2 << 21) | (r1 << 16) | (operand & 0xfffeu);
        if (op == 0x2bu)
            cpu->regs[31] = next;
        next = pc + extend_sign(displacement, UINT32_C(0x02000000));
        write_register = false;
        break;
    }
    case 0x2c: result = logic(cpu, a | operand); break;
    case 0x2d: result = logic(cpu, a & operand); break;
    case 0x2e: result = logic(cpu, a ^ operand); break;
    case 0x2f: result = a + (operand << 16); break;
    case 0x30: case 0x31: case 0x33:
    case 0x34: case 0x35: case 0x37: {
        const unsigned width = 1u + (op & 3u);
        const uint32_t address = (a + extend_sign(operand, 0x8000u)) & ~(uint32_t)(width - 1u);
        const bool store = (op & 4u) != 0;
        const bool mapped = store ? write_bus(m, address, width, b)
                                  : read_bus(m, address, width, &result);
        if (!mapped) {
            m->stop = CL_RUN_UNMAPPED_BUS;
            return;
        }
        if (!store && width < 4)
            result = extend_sign(result, width == 1 ? 0x80u : 0x8000u);
        write_register = !store;
        break;
    }
    default:
        m->stop = CL_RUN_UNSUPPORTED_OPCODE;
        return;
    }
    if (write_register && r2 != 0)
        cpu->regs[r2] = result;
    cpu->pc = next;
}

/* The CPU accepts an interrupt when PSW ID, EP and NP are clear and its mask
   level is not above the source's level. */
static bool interrupt_pending(const cl_machine *m)
{
    const cl_vip *vip = &m->devices.vip;
    return (vip->pending & vip->enable) != 0 &&
           (m->cpu.psw & (PSW_ID | PSW_EP | PSW_NP)) == 0 &&
           ((m->cpu.psw >> 16) & 15u) <= VIP_INTERRUPT_LEVEL;
}

cl_cart_result cl_validate_cart(const uint8_t *rom, size_t length)
{
    if (rom == NULL || length < CL_ROM_MIN)
        return CL_CART_MALFORMED;
    if (length > CL_ROM_MAX || (length & (length - 1u)) != 0)
        return CL_CART_UNSUPPORTED;
    return CL_CART_OK;
}

cl_cart_result cl_load(cl_machine *m, const uint8_t *rom, size_t length)
{
    const cl_cart_result result = cl_validate_cart(rom, length);
    if (result != CL_CART_OK)
        return result;
    m->rom = rom;
    m->rom_mask = (uint32_t)length - 1u;
    cl_reset(m);
    return CL_CART_OK;
}

void cl_reset(cl_machine *m)
{
    m->cpu = (cl_cpu){ .pc = CL_RESET_PC, .psw = 0x8000u };
    memset(m->wram, 0, sizeof(m->wram));
    memset(&m->devices, 0, sizeof(m->devices));
    m->clock = 0;
    m->stop = CL_RUN_BUDGET;
}

cl_run_result cl_run(cl_machine *m, uint32_t cycles)
{
    if (m->rom == NULL)
        return CL_RUN_NO_CARTRIDGE;
    while (cycles != 0 && m->stop == CL_RUN_BUDGET) {
        if (m->cpu.cycles_left == 0 && !m->cpu.halted && !begin_instruction(m))
            break;
        /* No step passes a display event, halted or not, so split and whole
           runs observe the same state. */
        const bool executing = m->cpu.cycles_left != 0;
        uint32_t count = cl_devices_until_event(&m->devices);
        if (count > cycles)
            count = cycles;
        if (executing && count > m->cpu.cycles_left)
            count = m->cpu.cycles_left;
        cycles -= count;
        cl_devices_advance(&m->devices, count);
        m->clock += count;
        /* A drawing start found a world that would show. The instruction in
           flight is not retired. */
        if (m->devices.vip.world_fault) {
            m->stop = CL_RUN_UNSUPPORTED_DRAWING;
            break;
        }
        if (executing) {
            m->cpu.cycles_left -= count;
            if (m->cpu.cycles_left == 0)
                retire_instruction(m);
        }
        /* Between instructions, and only if nothing else stopped the guest. */
        if (m->cpu.cycles_left == 0 && m->stop == CL_RUN_BUDGET && interrupt_pending(m))
            m->stop = CL_RUN_PENDING_INTERRUPT;
    }
    return m->stop;
}

const char *cl_cart_result_name(cl_cart_result result)
{
    switch (result) {
    case CL_CART_OK: return "cart accepted";
    case CL_CART_MALFORMED: return "malformed cartridge";
    case CL_CART_UNSUPPORTED: return "unsupported cartridge geometry";
    }
    return "unknown cartridge result";
}

const char *cl_run_result_name(cl_run_result result)
{
    switch (result) {
    case CL_RUN_BUDGET: return "guest budget exhausted";
    case CL_RUN_NO_CARTRIDGE: return "no cartridge";
    case CL_RUN_UNSUPPORTED_OPCODE: return "unsupported guest opcode";
    case CL_RUN_UNMAPPED_BUS: return "unmapped guest bus access";
    case CL_RUN_PENDING_INTERRUPT: return "undelivered guest interrupt";
    case CL_RUN_UNSUPPORTED_DRAWING: return "unsupported world drawing";
    }
    return "unknown guest result";
}
