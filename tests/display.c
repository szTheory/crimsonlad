/* SPDX-License-Identifier: Apache-2.0 */
#include "machine.h"

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define VIP_PENDING UINT32_C(0x5f800)
#define VIP_ENABLE UINT32_C(0x5f802)
#define VIP_CLEAR UINT32_C(0x5f804)
#define VIP_STATUS UINT32_C(0x5f820)
#define VIP_CONTROL UINT32_C(0x5f822)
#define VIP_REPEAT UINT32_C(0x5f82e)
#define VIP_DRAW_STATUS UINT32_C(0x5f840)
#define VIP_DRAW_CONTROL UINT32_C(0x5f842)
#define VIP_BACKGROUND UINT32_C(0x5f870)
#define VIP_WORLD UINT32_C(0x3d800)

/* Status bits of XPSTTS and drawing bits of INTPND. */
#define XPEN 0x0002u
#define F0BSY 0x0004u
#define F1BSY 0x0008u
#define OVERTIME 0x0010u
#define GAMESTART 0x0008u
#define SBHIT 0x2000u
#define XPEND 0x4000u
#define TIMEERR 0x8000u

/* Framebuffer offsets in VRAM. */
#define LEFT_FB0 0x00000u
#define LEFT_FB1 0x08000u
#define RIGHT_FB0 0x10000u
#define RIGHT_FB1 0x18000u
#define FRAMEBUFFER_SIZE 0x6000u

#define ROM_SIZE 1024u
#define SAMPLE_CLOCKS 1000u
#define MAX_STATES 64u
#define LOG_WORDS 64u

/* Status bits of DPSTTS. */
#define SCANRDY 0x0040u
#define FCLK 0x0080u
#define LEFT0 0x0004u
#define RIGHT0 0x0008u
#define ANY_BUSY 0x003cu
#define STATUS_BITS 0x00fcu

static uint16_t read_register(const cl_devices *d, uint32_t address)
{
    uint32_t value = 0;
    assert(cl_devices_read(d, address, 2, &value));
    return (uint16_t)value;
}

static void write_register(cl_devices *d, uint32_t address, uint16_t value)
{
    assert(cl_devices_write(d, address, 2, value));
}

/* Sample DPSTTS from reset and keep only the changes. */
static size_t observe(cl_devices *d, uint16_t control, unsigned frames,
                      uint16_t states[static MAX_STATES])
{
    memset(d, 0, sizeof(*d));
    write_register(d, VIP_CONTROL, control);
    size_t count = 0;
    for (uint32_t at = 0; at < frames * CL_FRAME_CLOCKS; at += SAMPLE_CLOCKS) {
        const uint16_t state = (uint16_t)(read_register(d, VIP_STATUS) & STATUS_BITS);
        if (count == 0 || states[count - 1u] != state) {
            assert(count < MAX_STATES);
            states[count++] = state;
        }
        cl_devices_advance(d, SAMPLE_CLOCKS);
    }
    return count;
}

static bool same_order(const uint16_t *observed, size_t count,
                       const uint16_t *expected, size_t length)
{
    return count == length &&
           memcmp(observed, expected, length * sizeof(*expected)) == 0;
}

static void check_order(cl_devices *d)
{
#define CYCLE(first, second) \
    SCANRDY | FCLK, SCANRDY | FCLK | (first), SCANRDY | FCLK, \
    SCANRDY, SCANRDY | (second), SCANRDY
    static const uint16_t ordered[] = {0, CYCLE(LEFT0, RIGHT0), CYCLE(LEFT0, RIGHT0)};
    static const uint16_t swapped[] = {0, CYCLE(RIGHT0, LEFT0), CYCLE(RIGHT0, LEFT0)};
#undef CYCLE
    uint16_t states[MAX_STATES];
    const size_t count = observe(d, 0x0202, 3, states);
    assert(same_order(states, count, ordered, sizeof(ordered) / sizeof(ordered[0])));
    assert(!same_order(states, count, swapped, sizeof(swapped) / sizeof(swapped[0])));

    /* Without DISP, or without SYNCE, the scanner never reports busy. */
    static const uint16_t off[] = {0x0200, 0x0002};
    for (size_t i = 0; i < sizeof(off) / sizeof(off[0]); ++i) {
        const size_t changes = observe(d, off[i], 3, states);
        assert(changes > 1);
        for (size_t state = 0; state < changes; ++state)
            assert((states[state] & ANY_BUSY) == 0);
    }
}

static void check_boundary(cl_devices *d)
{
    memset(d, 0, sizeof(*d));
    assert(CL_FRAME_CLOCKS == 400000u);
    cl_devices_advance(d, 399999);
    assert(d->vip.frame_number == 0 && read_register(d, VIP_STATUS) == 0);
    assert(read_register(d, VIP_PENDING) == 0);
    cl_devices_advance(d, 1);
    assert(d->vip.frame_number == 1);
    assert((read_register(d, VIP_STATUS) & SCANRDY) != 0);
}

static void check_masks(cl_devices *d)
{
    memset(d, 0, sizeof(*d));
    write_register(d, VIP_CONTROL, 0xffff);
    assert(read_register(d, VIP_STATUS) == 0x0702);
    assert(read_register(d, VIP_CONTROL) == 0x0702);
    cl_devices_advance(d, CL_FRAME_CLOCKS);
    assert(read_register(d, VIP_STATUS) == (0x0702 | SCANRDY | FCLK));
    assert(read_register(d, VIP_CONTROL) == 0x0702);
    uint32_t byte = 0;
    assert(cl_devices_read(d, VIP_STATUS, 1, &byte) && byte == (0x02 | SCANRDY | FCLK));
    assert(!cl_devices_write(d, VIP_STATUS, 2, 0));
    assert(!cl_devices_write(d, VIP_STATUS, 2, 0xffff));
    assert(read_register(d, VIP_CONTROL) == 0x0702);

    d->vip.pending = 0xffff;
    d->vip.enable = 0xffff;
    write_register(d, VIP_CONTROL, 0x0703 & ~0x0001u);
    assert(d->vip.pending == 0xffff && d->vip.enable == 0xffff);
    write_register(d, VIP_CONTROL, 0x0001);
    assert(d->vip.pending == 0x7fe0 && d->vip.enable == 0x7fe0);
    assert((read_register(d, VIP_STATUS) & SCANRDY) != 0);
}

/* FRAMESTART at every boundary and GAMESTART every FRMCYC+1 boundaries, with
 * the display disabled and nothing enabled. */
static void check_starts(cl_devices *d, unsigned repeat)
{
    memset(d, 0, sizeof(*d));
    write_register(d, VIP_REPEAT, (uint16_t)repeat);
    for (unsigned frame = 1; frame <= 9; ++frame) {
        write_register(d, VIP_CLEAR, 0xffff);
        cl_devices_advance(d, CL_FRAME_CLOCKS);
        const uint16_t game = frame % (repeat + 1u) == 0 ? 0x0008 : 0;
        assert(read_register(d, VIP_PENDING) == (0x0010 | game));
        assert(d->vip.frame_number == frame);
        assert(d->vip.game_number == frame / (repeat + 1u));
    }
}

static void check_eye_ends(cl_devices *d)
{
    memset(d, 0, sizeof(*d));
    write_register(d, VIP_CONTROL, 0x0202);
    /* The display is latched at the first boundary, not before it. */
    cl_devices_advance(d, CL_FRAME_CLOCKS - 1u);
    assert(read_register(d, VIP_PENDING) == 0);
    cl_devices_advance(d, 1);
    write_register(d, VIP_CLEAR, 0xffff);
    cl_devices_advance(d, 159999);
    assert(read_register(d, VIP_PENDING) == 0);
    cl_devices_advance(d, 1);
    assert(read_register(d, VIP_PENDING) == 0x0002);
    cl_devices_advance(d, 199999);
    assert(read_register(d, VIP_PENDING) == 0x0002);
    cl_devices_advance(d, 1);
    assert(read_register(d, VIP_PENDING) == 0x0006);

    /* One long advance passes both window ends. */
    write_register(d, VIP_CLEAR, 0xffff);
    cl_devices_advance(d, CL_FRAME_CLOCKS);
    assert((read_register(d, VIP_PENDING) & 0x0006) == 0x0006);

    memset(d, 0, sizeof(*d));
    write_register(d, VIP_CONTROL, 0x0200);
    cl_devices_advance(d, 3u * CL_FRAME_CLOCKS);
    assert(read_register(d, VIP_PENDING) == 0x0018);
}

static void check_until_event(cl_devices *d)
{
    memset(d, 0, sizeof(*d));
    static const struct { uint32_t at, until; } rows[] = {
        {0, 160000}, {159999, 1}, {160000, 200000}, {359999, 1},
        {360000, 40000}, {399999, 1}
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
        d->vip.frame_clock = rows[i].at;
        assert(cl_devices_until_event(d) == rows[i].until);
    }
    /* A drawing in progress adds its end as an event. */
    static const struct { uint32_t at, until; } drawing[] = {
        {0, 56000}, {55999, 1}, {56000, 104000}
    };
    d->vip.drawing = true;
    for (size_t i = 0; i < sizeof(drawing) / sizeof(drawing[0]); ++i) {
        d->vip.frame_clock = drawing[i].at;
        assert(cl_devices_until_event(d) == drawing[i].until);
    }
}

typedef struct {
    uint8_t rom[ROM_SIZE];
    size_t at;
} program;

static void emit(program *p, uint16_t word)
{
    assert(p->at < ROM_SIZE - 16u);
    p->rom[p->at++] = (uint8_t)word;
    p->rom[p->at++] = (uint8_t)(word >> 8);
}

static void short_op(program *p, unsigned op, unsigned reg1, unsigned reg2)
{
    emit(p, (uint16_t)((op << 10) | (reg2 << 5) | reg1));
}

static void long_op(program *p, unsigned op, unsigned reg1, unsigned reg2, unsigned imm)
{
    short_op(p, op, reg1, reg2);
    emit(p, (uint16_t)imm);
}

/* A backward or forward branch to a byte offset in the program. */
static void branch(program *p, unsigned condition, size_t target)
{
    const unsigned distance = (unsigned)target - (unsigned)p->at;
    emit(p, (uint16_t)(0x8000u | (condition << 9) | (distance & 0x1feu)));
}

enum {
    MOV = 0x00, CMP = 0x03, ADD_SHORT = 0x11,
    HALT = 0x1a, LDSR = 0x1c,
    MOVEA = 0x28, ORI = 0x2c, ANDI = 0x2d, MOVHI = 0x2f,
    LOAD_HALF = 0x31, STORE_HALF = 0x35,
    BE = 2, BR = 5,
    PSW_SYSTEM_REGISTER = 5,
    VIP = 1, WRAM = 2, VALUE = 3, LAST = 4, NOW = 5
};

/* Every program starts with the VIP and WRAM bases in VIP and WRAM. */
static void begin(program *p)
{
    memset(p, 0, sizeof(*p));
    long_op(p, MOVHI, 0, VIP, 0x0006);
    long_op(p, MOVEA, VIP, VIP, 0xf800); /* Sign extended: 0x0005f800. */
    long_op(p, MOVHI, 0, WRAM, 0x0500);
}

static void store(program *p, uint16_t value, unsigned offset)
{
    long_op(p, MOVEA, 0, VALUE, value);
    long_op(p, STORE_HALF, VIP, VALUE, offset);
}

/* Reset JR back to the start of the image. */
static void finish(program *p)
{
    const uint32_t distance = 0u - (ROM_SIZE - 16u);
    const uint16_t first = (uint16_t)(0xa800u | ((distance >> 16) & 0x03ffu));
    p->rom[ROM_SIZE - 16u] = (uint8_t)first;
    p->rom[ROM_SIZE - 15u] = (uint8_t)(first >> 8);
    p->rom[ROM_SIZE - 14u] = (uint8_t)distance;
    p->rom[ROM_SIZE - 13u] = (uint8_t)(distance >> 8);
}

/* Enable the display, then log every changed DPSTTS status to WRAM. With
 * draw, also clear a new picture to BKCOL 2 every display frame. */
static void status_logger(program *p, bool draw)
{
    begin(p);
    if (draw) {
        store(p, 2, VIP_BACKGROUND - VIP_PENDING);
        store(p, XPEN, VIP_DRAW_CONTROL - VIP_PENDING);
    }
    store(p, 0x0202, VIP_CONTROL - VIP_PENDING);
    long_op(p, STORE_HALF, 0, VALUE, 0); /* Something to publish. */
    long_op(p, MOVEA, 0, LAST, 0xffff);
    const size_t loop = p->at;
    long_op(p, LOAD_HALF, VIP, NOW, VIP_STATUS - VIP_PENDING);
    long_op(p, ANDI, NOW, NOW, STATUS_BITS);
    short_op(p, CMP, LAST, NOW);
    branch(p, BE, loop);
    short_op(p, MOV, NOW, LAST);
    long_op(p, STORE_HALF, WRAM, NOW, 0);
    short_op(p, ADD_SHORT, 2, WRAM);
    branch(p, BR, loop);
    finish(p);
}

static void load(cl_machine *m, const program *p)
{
    memset(m, 0, sizeof(*m));
    assert(cl_load(m, p->rom, ROM_SIZE) == CL_CART_OK);
    /* After reset no status is set and nothing is pending. */
    assert(read_register(&m->devices, VIP_STATUS) == 0);
    assert(read_register(&m->devices, VIP_PENDING) == 0);
    assert(read_register(&m->devices, VIP_ENABLE) == 0);
}

/* Run in irregular chunks, the same sequence on every host. */
static cl_run_result run_split(cl_machine *m, uint32_t clocks)
{
    uint32_t state = 1;
    cl_run_result result = CL_RUN_BUDGET;
    while (clocks != 0) {
        state = state * UINT32_C(1103515245) + 12345u;
        uint32_t chunk = 1u + (state >> 16) % 4999u;
        if (chunk > clocks)
            chunk = clocks;
        result = cl_run(m, chunk);
        clocks -= chunk;
    }
    return result;
}

static bool same_cpu(const cl_cpu *a, const cl_cpu *b)
{
    return memcmp(a->regs, b->regs, sizeof(a->regs)) == 0 && a->pc == b->pc &&
           a->psw == b->psw && a->instruction == b->instruction &&
           a->operand == b->operand && a->cycles_left == b->cycles_left &&
           a->halted == b->halted;
}

static bool same_drawing(const cl_vip *a, const cl_vip *b)
{
    return memcmp(a->vram, b->vram, sizeof(a->vram)) == 0 &&
           memcmp(a->eye, b->eye, sizeof(a->eye)) == 0 &&
           a->frame_clock == b->frame_clock && a->draw_enabled == b->draw_enabled &&
           a->drawing == b->drawing && a->drawn == b->drawn &&
           a->shown == b->shown && a->target == b->target &&
           a->eye_buffer == b->eye_buffer &&
           a->eye_from_drawing == b->eye_from_drawing &&
           a->clear_color == b->clear_color;
}

static bool same_observations(const cl_machine *a, const cl_machine *b)
{
    return same_cpu(&a->cpu, &b->cpu) &&
           same_drawing(&a->devices.vip, &b->devices.vip) &&
           memcmp(a->wram, b->wram, sizeof(a->wram)) == 0 &&
           a->devices.vip.pending == b->devices.vip.pending &&
           a->clock == b->clock && a->stop == b->stop &&
           a->devices.vip.frame_number == b->devices.vip.frame_number &&
           a->devices.vip.game_number == b->devices.vip.game_number;
}

/* A comparison that accepted one changed field would prove nothing. */
static void check_comparison(const cl_machine *whole, cl_machine *split)
{
    uint8_t *const bytes[] = {
        &split->wram[2], &split->devices.vip.vram[LEFT_FB1],
        &split->devices.vip.shown, &split->devices.vip.target
    };
    for (size_t i = 0; i < sizeof(bytes) / sizeof(bytes[0]); ++i) {
        *bytes[i] ^= 1u;
        assert(!same_observations(whole, split));
        *bytes[i] ^= 1u;
    }
    uint32_t *const words[] = {
        &split->cpu.pc, &split->cpu.psw, &split->cpu.regs[NOW]
    };
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); ++i) {
        *words[i] ^= 2u;
        assert(!same_observations(whole, split));
        *words[i] ^= 2u;
    }
    bool *const flags[] = {
        &split->devices.vip.drawing, &split->devices.vip.drawn
    };
    for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); ++i) {
        *flags[i] = !*flags[i];
        assert(!same_observations(whole, split));
        *flags[i] = !*flags[i];
    }
    assert(same_observations(whole, split));
}

/* Each run ends 1,234 clocks into the fifth display frame. */
static void check_split(cl_machine *whole, cl_machine *split, bool draw)
{
    program p;
    status_logger(&p, draw);
    const uint32_t clocks = 4u * CL_FRAME_CLOCKS + 1234u;
    load(whole, &p);
    load(split, &p);
    assert(cl_run(whole, clocks) == CL_RUN_BUDGET);
    assert(run_split(split, clocks) == CL_RUN_BUDGET);
    assert(same_observations(whole, split));

    /* The log holds the initial zero and the cycle for each later frame. */
    unsigned left[2] = {0};
    unsigned right[2] = {0};
    for (unsigned i = 0; i < LOG_WORDS; ++i) {
        const unsigned word = whole->wram[2u * i] | (unsigned)whole->wram[2u * i + 1u] << 8;
        for (unsigned buffer = 0; buffer < 2; ++buffer) {
            left[buffer] += (word & ANY_BUSY) == LEFT0 << (2u * buffer);
            right[buffer] += (word & ANY_BUSY) == RIGHT0 << (2u * buffer);
        }
    }
    /* Drawing swaps the shown buffer at every later game frame. */
    assert(left[0] == (draw ? 2u : 3u) && left[1] == (draw ? 1u : 0u));
    assert(right[0] == left[0] && right[1] == left[1]);
    assert(cl_eye_pixel(&whole->devices.vip, CL_EYE_LEFT, 0, 0) == 2);
    /* Three drawings ended and three swaps followed; a fourth is in progress. */
    const cl_vip *vip = &whole->devices.vip;
    assert(vip->drawing == draw && !vip->drawn);
    assert(vip->shown == (draw ? 1u : 0u));
    assert(((vip->pending & XPEND) != 0) == draw);
    assert(vip->vram[LEFT_FB0 + 2u] == (draw ? 0xaau : 0u));

    check_comparison(whole, split);
}

/* LDSR a whole 32-bit value into PSW. Returns the LDSR's offset. */
static size_t load_psw(program *p, uint32_t psw)
{
    long_op(p, MOVHI, 0, VALUE, psw >> 16);
    long_op(p, ORI, VALUE, VALUE, psw & 0xffffu);
    const size_t at = p->at;
    short_op(p, LDSR, PSW_SYSTEM_REGISTER, VALUE);
    return at;
}

static void wait_frame_start(program *p)
{
    const size_t loop = p->at;
    long_op(p, LOAD_HALF, VIP, NOW, 0);
    long_op(p, ANDI, NOW, NOW, 0x0010);
    branch(p, BE, loop);
}

static uint32_t guest_address(size_t offset)
{
    return CL_RESET_PC + 16u - ROM_SIZE + (uint32_t)offset;
}

/* Enable INTENB bits and load PSW, then HALT or spin. Returns the offset of
 * the instruction after that one. */
static size_t interrupt_guest(program *p, uint32_t psw, uint16_t enable, bool halt)
{
    begin(p);
    store(p, enable, VIP_ENABLE - VIP_PENDING);
    (void)load_psw(p, psw);
    const size_t at = p->at;
    if (halt)
        short_op(p, HALT, 0, 0);
    else
        branch(p, BR, at);
    finish(p);
    return at + 2u;
}

static void check_interrupt_rows(cl_machine *m)
{
    /* Each running row differs from a stopping row in one named field. */
    static const struct {
        uint32_t psw;
        uint16_t enable;
        cl_run_result result;
    } rows[] = {
        {0, 0x0010, CL_RUN_PENDING_INTERRUPT},
        {0x1000, 0x0010, CL_RUN_BUDGET},  /* ID */
        {0x4000, 0x0010, CL_RUN_BUDGET},  /* EP */
        {0x8000, 0x0010, CL_RUN_BUDGET},  /* NP */
        {0x50000, 0x0010, CL_RUN_BUDGET}, /* Level 5 */
        {0x40000, 0x0010, CL_RUN_PENDING_INTERRUPT}, /* Level 4 */
        {0, 0x0000, CL_RUN_BUDGET}        /* INTENB clear */
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
        program p;
        (void)interrupt_guest(&p, rows[i].psw, rows[i].enable, true);
        load(m, &p);
        assert(cl_run(m, 2u * CL_FRAME_CLOCKS) == rows[i].result);
        assert(m->clock == (rows[i].result == CL_RUN_BUDGET ? 2u : 1u) *
                               (uint64_t)CL_FRAME_CLOCKS);
        assert((m->devices.vip.pending & 0x0010u) != 0);
    }
}

static void check_interrupt_stop(cl_machine *whole, cl_machine *split)
{
    assert(strcmp(cl_run_result_name(CL_RUN_PENDING_INTERRUPT),
                  "undelivered guest interrupt") == 0);

    /* From HALT: at the boundary itself. */
    program p;
    const size_t after_halt = interrupt_guest(&p, 0, 0x0010, true);
    load(whole, &p);
    assert(cl_run(whole, 2u * CL_FRAME_CLOCKS) == CL_RUN_PENDING_INTERRUPT);
    assert(whole->clock == CL_FRAME_CLOCKS);
    assert(whole->cpu.pc == guest_address(after_halt));
    load(split, &p);
    assert(cl_run(split, CL_FRAME_CLOCKS - 1u) == CL_RUN_BUDGET);
    assert(cl_run(split, 1) == CL_RUN_PENDING_INTERRUPT);
    assert(split->clock == whole->clock && split->cpu.pc == whole->cpu.pc);
    assert(cl_run(split, CL_FRAME_CLOCKS) == CL_RUN_PENDING_INTERRUPT);
    assert(split->clock == CL_FRAME_CLOCKS && split->devices.vip.frame_clock == 0);
    cl_reset(split);
    assert(cl_run(split, 1) == CL_RUN_BUDGET && split->clock == 1);

    /* Spinning: at the first retirement at or after the boundary. */
    (void)interrupt_guest(&p, 0, 0x0010, false);
    load(whole, &p);
    load(split, &p);
    assert(cl_run(whole, 2u * CL_FRAME_CLOCKS) == CL_RUN_PENDING_INTERRUPT);
    assert(whole->clock >= CL_FRAME_CLOCKS && whole->clock < CL_FRAME_CLOCKS + 3u);
    assert(whole->cpu.cycles_left == 0);
    assert(run_split(split, 2u * CL_FRAME_CLOCKS) == CL_RUN_PENDING_INTERRUPT);
    assert(split->clock == whole->clock && split->cpu.pc == whole->cpu.pc);

    /* Unmasking with the bit already pending stops at that LDSR. */
    begin(&p);
    store(&p, 0x0010, VIP_ENABLE - VIP_PENDING);
    (void)load_psw(&p, 0x1000);
    wait_frame_start(&p);
    const size_t unmask = load_psw(&p, 0);
    short_op(&p, HALT, 0, 0);
    finish(&p);
    load(whole, &p);
    assert(cl_run(whole, 2u * CL_FRAME_CLOCKS) == CL_RUN_PENDING_INTERRUPT);
    assert(whole->cpu.pc == guest_address(unmask + 2u) && !whole->cpu.halted);
    assert(whole->clock > CL_FRAME_CLOCKS && whole->clock < CL_FRAME_CLOCKS + 100u);

    /* So does enabling a source that is already pending. */
    begin(&p);
    (void)load_psw(&p, 0);
    wait_frame_start(&p);
    long_op(&p, MOVEA, 0, VALUE, 0x0010);
    const size_t enable = p.at;
    long_op(&p, STORE_HALF, VIP, VALUE, VIP_ENABLE - VIP_PENDING);
    short_op(&p, HALT, 0, 0);
    finish(&p);
    load(whole, &p);
    assert(cl_run(whole, 2u * CL_FRAME_CLOCKS) == CL_RUN_PENDING_INTERRUPT);
    assert(whole->cpu.pc == guest_address(enable + 4u) && !whole->cpu.halted);
    assert(whole->clock > CL_FRAME_CLOCKS && whole->clock < CL_FRAME_CLOCKS + 100u);
}

typedef struct {
    unsigned cycles;     /* Busy, then idle again. */
    unsigned starts;     /* GAMESTART seen. */
    unsigned ends;       /* XPEND seen. */
    uint16_t order[16];  /* The busy bit of each cycle. */
} drawing_log;

/* Sample XPSTTS and INTPND, clearing what was pending after each sample. */
static drawing_log watch_drawing(cl_devices *d, uint32_t clocks)
{
    drawing_log log = {0};
    uint16_t busy = 0;
    for (uint32_t at = 0; at < clocks; at += SAMPLE_CLOCKS) {
        const uint16_t status = read_register(d, VIP_DRAW_STATUS);
        const uint16_t pending = read_register(d, VIP_PENDING);
        write_register(d, VIP_CLEAR, 0xffff);
        assert((status & OVERTIME) == 0 && (pending & (TIMEERR | SBHIT)) == 0);
        const uint16_t now = status & (F0BSY | F1BSY);
        log.starts += (pending & GAMESTART) != 0;
        log.ends += (pending & XPEND) != 0;
        if (busy == 0 && now != 0) {
            assert(log.cycles < 16 && (pending & GAMESTART) != 0);
            log.order[log.cycles] = now;
        }
        log.cycles += busy != 0 && now == 0;
        busy = now;
        cl_devices_advance(d, SAMPLE_CLOCKS);
    }
    return log;
}

static void check_drawing_cycles(cl_devices *d, unsigned repeat)
{
    memset(d, 0, sizeof(*d));
    write_register(d, VIP_REPEAT, (uint16_t)repeat);
    write_register(d, VIP_DRAW_CONTROL, XPEN);
    /* Past the sixth drawing, before a seventh can start. */
    const drawing_log log =
        watch_drawing(d, 6u * (repeat + 1u) * CL_FRAME_CLOCKS + 100000u);
    assert(log.cycles == 6 && log.starts == 6 && log.ends == 6);
    for (unsigned i = 0; i < 6; ++i)
        assert(log.order[i] == (i % 2u == 0 ? F1BSY : F0BSY));
}

/* Without XPEN: no drawing, no swap, no clear, and framebuffer 0 is shown. */
static void check_drawing_off(cl_devices *d)
{
    memset(d, 0, sizeof(*d));
    write_register(d, VIP_CONTROL, 0x0202);
    memset(d->vip.vram + LEFT_FB0, 0x1b, FRAMEBUFFER_SIZE);
    memset(d->vip.vram + RIGHT_FB0, 0x2c, FRAMEBUFFER_SIZE);
    memset(d->vip.vram + LEFT_FB1, 0xff, FRAMEBUFFER_SIZE);
    memset(d->vip.vram + RIGHT_FB1, 0xff, FRAMEBUFFER_SIZE);
    const drawing_log log = watch_drawing(d, 4u * CL_FRAME_CLOCKS);
    assert(log.cycles == 0 && log.ends == 0 && log.starts == 3);
    for (size_t i = 0; i < CL_PACKED_EYE; ++i)
        assert(d->vip.eye[CL_EYE_LEFT][i] == 0x1b && d->vip.eye[CL_EYE_RIGHT][i] == 0x2c);
    assert(d->vip.vram[LEFT_FB0] == 0x1b && d->vip.vram[LEFT_FB1] == 0xff);
}

/* Enable drawing and stop 1,000 clocks into the first one, on framebuffer 1. */
static void start_drawing(cl_devices *d)
{
    memset(d, 0, sizeof(*d));
    write_register(d, VIP_CONTROL, 0x0202);
    write_register(d, VIP_DRAW_CONTROL, XPEN);
    memset(d->vip.vram, 0xff, sizeof(d->vip.vram));
    cl_devices_advance(d, CL_FRAME_CLOCKS + 1000u);
    assert(read_register(d, VIP_DRAW_STATUS) == (XPEN | F1BSY));
    write_register(d, VIP_CLEAR, 0xffff);
}

static void check_disable(cl_devices *d)
{
    start_drawing(d);
    write_register(d, VIP_DRAW_CONTROL, 0);
    assert(read_register(d, VIP_DRAW_STATUS) == F1BSY);
    cl_devices_advance(d, CL_FRAME_CLOCKS - 1000u);
    assert((read_register(d, VIP_PENDING) & XPEND) != 0);
    assert(d->vip.vram[LEFT_FB1] == 0 && d->vip.eye[CL_EYE_LEFT][0] == 0);
    /* The finished picture is shown once, at the next game frame. */
    d->vip.vram[LEFT_FB0] = 0x55;
    d->vip.vram[LEFT_FB1] = 0xaa;
    write_register(d, VIP_CLEAR, 0xffff);
    for (unsigned frame = 0; frame < 3; ++frame) {
        cl_devices_advance(d, CL_FRAME_CLOCKS);
        assert(read_register(d, VIP_DRAW_STATUS) == 0);
        assert(d->vip.eye[CL_EYE_LEFT][0] == 0xaa);
    }
    assert((read_register(d, VIP_PENDING) & XPEND) == 0);
    assert(d->vip.vram[LEFT_FB0] == 0x55 && d->vip.vram[LEFT_FB1] == 0xaa);
}

static void check_abort(cl_devices *d)
{
    start_drawing(d);
    write_register(d, VIP_DRAW_CONTROL, 0x0001);
    assert(read_register(d, VIP_DRAW_STATUS) == 0);
    cl_devices_advance(d, 2u * CL_FRAME_CLOCKS);
    assert((read_register(d, VIP_PENDING) & XPEND) == 0);
    for (size_t i = 0; i < FRAMEBUFFER_SIZE; ++i)
        assert(d->vip.vram[LEFT_FB1 + i] == 0xff && d->vip.vram[RIGHT_FB1 + i] == 0xff);

    /* The reset strobe wins over XPEN in the same write. */
    start_drawing(d);
    write_register(d, VIP_DRAW_CONTROL, 0x0003);
    assert(read_register(d, VIP_DRAW_STATUS) == 0);
    cl_devices_advance(d, 2u * CL_FRAME_CLOCKS);
    assert(read_register(d, VIP_DRAW_STATUS) == 0);

    /* A picture finished before the reset is still shown. */
    start_drawing(d);
    cl_devices_advance(d, 100000);
    write_register(d, VIP_DRAW_CONTROL, 0x0001);
    d->vip.vram[LEFT_FB1] = 0xaa;
    cl_devices_advance(d, CL_FRAME_CLOCKS);
    assert(d->vip.eye[CL_EYE_LEFT][0] == 0xaa);

    /* Status bits written back and compare bits are accepted. */
    memset(d, 0, sizeof(*d));
    write_register(d, VIP_DRAW_CONTROL, 0x001e);
    assert(read_register(d, VIP_DRAW_STATUS) == XPEN);
    write_register(d, VIP_DRAW_CONTROL, 0xffff);
    assert(read_register(d, VIP_DRAW_STATUS) == 0);
    uint32_t value = 0;
    assert(!cl_devices_read(d, VIP_DRAW_CONTROL, 2, &value));
    assert(!cl_devices_write(d, VIP_DRAW_STATUS, 2, XPEN));
}

/* Rows 0 to 223 of the drawn buffer take the fill; nothing else changes. */
static void check_clear_range(cl_devices *d)
{
    start_drawing(d);
    cl_devices_advance(d, 100000);
    for (size_t i = 0; i < sizeof(d->vip.vram); ++i) {
        const bool drawn = (i >= LEFT_FB1 && i < LEFT_FB1 + FRAMEBUFFER_SIZE) ||
                           (i >= RIGHT_FB1 && i < RIGHT_FB1 + FRAMEBUFFER_SIZE);
        assert(d->vip.vram[i] == (drawn && i % 64u < 56u ? 0 : 0xff));
    }
}

/* The first eight rows of a clear use the background color of the one before. */
static void check_clear_color(cl_devices *d)
{
    memset(d, 0, sizeof(*d));
    write_register(d, VIP_DRAW_CONTROL, XPEN);
    write_register(d, VIP_BACKGROUND, 2);
    cl_devices_advance(d, CL_FRAME_CLOCKS + 100000u);
    for (size_t x = 0; x < CL_WIDTH; ++x)
        for (size_t row = 0; row < 56; ++row) {
            const uint8_t expected = row < 2 ? 0 : 0xaa;
            assert(d->vip.vram[LEFT_FB1 + x * 64u + row] == expected);
            assert(d->vip.vram[RIGHT_FB1 + x * 64u + row] == expected);
        }
    cl_devices_advance(d, CL_FRAME_CLOCKS);
    for (size_t x = 0; x < CL_WIDTH; ++x)
        for (size_t row = 0; row < 56; ++row) {
            assert(d->vip.vram[LEFT_FB0 + x * 64u + row] == 0xaa);
            assert(d->vip.vram[RIGHT_FB0 + x * 64u + row] == 0xaa);
        }
}

typedef struct {
    unsigned world;
    uint16_t attributes;
} world_entry;

/* Load a halting or spinning guest, then set up drawing and two worlds. */
static void load_worlds(cl_machine *m, const program *p, uint16_t control,
                        const world_entry entries[static 2])
{
    load(m, p);
    write_register(&m->devices, VIP_BACKGROUND, 1);
    write_register(&m->devices, VIP_DRAW_CONTROL, control);
    for (size_t i = 0; i < 2; ++i)
        write_register(&m->devices, VIP_WORLD + 32u * entries[i].world,
                       entries[i].attributes);
}

static void check_world_stop(cl_machine *whole, cl_machine *split)
{
    static const struct {
        uint16_t control;
        world_entry entries[2];
        cl_run_result result;
    } rows[] = {
        {XPEN, {{31, 0x8000}, {0, 0}}, CL_RUN_UNSUPPORTED_DRAWING},       /* LON */
        {XPEN, {{31, 0x4000}, {0, 0}}, CL_RUN_UNSUPPORTED_DRAWING},       /* RON */
        {XPEN, {{31, 0x0040}, {30, 0xc000}}, CL_RUN_BUDGET},              /* END first */
        {XPEN, {{31, 0xc040}, {30, 0xc000}}, CL_RUN_BUDGET},              /* END is drawable */
        {XPEN, {{30, 0xc000}, {29, 0x0040}}, CL_RUN_UNSUPPORTED_DRAWING}, /* Above END */
        {XPEN, {{0, 0x8000}, {31, 0}}, CL_RUN_UNSUPPORTED_DRAWING},       /* Last scanned */
        {XPEN, {{31, 0}, {0, 0}}, CL_RUN_BUDGET},                         /* All dummy */
        {0, {{31, 0xc000}, {0, 0}}, CL_RUN_BUDGET}                        /* No XPEN */
    };
    program halting;
    begin(&halting);
    short_op(&halting, HALT, 0, 0);
    finish(&halting);
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
        const bool stops = rows[i].result != CL_RUN_BUDGET;
        load_worlds(whole, &halting, rows[i].control, rows[i].entries);
        load_worlds(split, &halting, rows[i].control, rows[i].entries);
        const uint32_t clocks = CL_FRAME_CLOCKS + 100000u;
        assert(cl_run(whole, clocks) == rows[i].result);
        assert(run_split(split, clocks) == rows[i].result);
        assert(whole->clock == (stops ? CL_FRAME_CLOCKS : clocks));
        assert(split->clock == whole->clock);
        /* A drawing that was not stopped filled the buffer with BKCOL. */
        if (!stops && rows[i].control == XPEN)
            assert(whole->devices.vip.vram[LEFT_FB1 + 2u] == 0x55);
    }

    /* The instruction in flight at the drawing start is not retired. */
    program spinning;
    begin(&spinning);
    const size_t at = spinning.at;
    branch(&spinning, BR, at);
    finish(&spinning);
    load_worlds(whole, &spinning, XPEN, rows[0].entries);
    assert(cl_run(whole, 2u * CL_FRAME_CLOCKS) == CL_RUN_UNSUPPORTED_DRAWING);
    assert(whole->clock == CL_FRAME_CLOCKS && whole->cpu.cycles_left != 0);
    assert(whole->cpu.pc == guest_address(at));
    assert(cl_run(whole, 1) == CL_RUN_UNSUPPORTED_DRAWING);
    assert(whole->clock == CL_FRAME_CLOCKS);
    assert(strcmp(cl_run_result_name(CL_RUN_UNSUPPORTED_DRAWING),
                  "unsupported world drawing") == 0);
    cl_reset(whole);
    assert(cl_run(whole, 2u * CL_FRAME_CLOCKS) == CL_RUN_BUDGET);
}

int main(void)
{
    if (signal(SIGALRM, SIG_DFL) == SIG_ERR)
        return 1;
    alarm(30);
    static cl_machine first;
    static cl_machine second;
    check_order(&first.devices);
    check_boundary(&first.devices);
    check_masks(&first.devices);
    check_starts(&first.devices, 0);
    check_starts(&first.devices, 2);
    check_eye_ends(&first.devices);
    check_until_event(&first.devices);
    check_split(&first, &second, false);
    check_split(&first, &second, true);
    puts("Display status order and event checks passed");
    check_interrupt_rows(&first);
    check_interrupt_stop(&first, &second);
    puts("Interrupt stop checks passed");
    check_drawing_cycles(&first.devices, 0);
    check_drawing_cycles(&first.devices, 2);
    check_drawing_off(&first.devices);
    check_disable(&first.devices);
    check_abort(&first.devices);
    check_clear_range(&first.devices);
    check_clear_color(&first.devices);
    check_world_stop(&first, &second);
    puts("Drawing swap, clear and world stop checks passed");
    return 0;
}
