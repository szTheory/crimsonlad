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
    MOVEA = 0x28, ANDI = 0x2d, MOVHI = 0x2f,
    LOAD_HALF = 0x31, STORE_HALF = 0x35,
    BE = 2, BR = 5,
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

/* Enable the display, then log every changed DPSTTS status to WRAM. */
static void status_logger(program *p)
{
    begin(p);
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

static bool same_observations(const cl_machine *a, const cl_machine *b)
{
    return memcmp(a->wram, b->wram, sizeof(a->wram)) == 0 &&
           a->devices.vip.pending == b->devices.vip.pending &&
           a->clock == b->clock &&
           a->devices.vip.frame_number == b->devices.vip.frame_number &&
           a->devices.vip.game_number == b->devices.vip.game_number &&
           memcmp(a->devices.vip.eye, b->devices.vip.eye, sizeof(a->devices.vip.eye)) == 0;
}

static void check_split(cl_machine *whole, cl_machine *split)
{
    program p;
    status_logger(&p);
    const uint32_t clocks = 4u * CL_FRAME_CLOCKS + 1234u;
    load(whole, &p);
    load(split, &p);
    assert(cl_run(whole, clocks) == CL_RUN_BUDGET);
    assert(run_split(split, clocks) == CL_RUN_BUDGET);
    assert(same_observations(whole, split));

    /* The log holds the initial zero and the cycle for each later frame. */
    unsigned left = 0;
    unsigned right = 0;
    for (unsigned i = 0; i < LOG_WORDS; ++i) {
        const unsigned word = whole->wram[2u * i] | (unsigned)whole->wram[2u * i + 1u] << 8;
        left += (word & ANY_BUSY) == LEFT0;
        right += (word & ANY_BUSY) == RIGHT0;
    }
    assert(left == 3 && right == 3);
    assert(cl_eye_pixel(&whole->devices.vip, CL_EYE_LEFT, 0, 0) == 2);

    /* A comparison that accepted one changed log word would prove nothing. */
    split->wram[2] ^= 1u;
    assert(!same_observations(whole, split));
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
    check_split(&first, &second);
    puts("Display status order and event checks passed");
    return 0;
}
