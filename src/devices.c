/* SPDX-License-Identifier: Apache-2.0 */
#include "devices.h"

#include <stddef.h>
#include <string.h>

enum {
    VIP_VRM_END = 0x20000,
    VIP_WORLD_BASE = 0x3d800,
    VIP_WORLD_END = VIP_WORLD_BASE + 2u * CL_VIP_WORLD_WORDS,
    VIP_COLUMN_BASE = 0x3dc00,
    VIP_COLUMN_END = VIP_COLUMN_BASE + 2u * CL_VIP_COLUMN_WORDS,
    VIP_PENDING = 0x5f800,
    VIP_ENABLE = 0x5f802,
    VIP_CLEAR = 0x5f804,
    VIP_STATUS = 0x5f820,
    VIP_CONTROL = 0x5f822,
    VIP_BRIGHT_A = 0x5f824,
    VIP_BRIGHT_C = 0x5f828,
    VIP_REST = 0x5f82a,
    VIP_REPEAT = 0x5f82e,
    VIP_DRAW_STATUS = 0x5f840,
    VIP_DRAW_CONTROL = 0x5f842,
    VIP_DRAW_RESET = 0x0001,
    VIP_DRAW_ENABLE = 0x0002, /* XPEN, in both drawing registers. */
    VIP_DRAW_BUSY_SHIFT = 2,  /* F0BSY, then F1BSY. */
    VIP_DRAW_END_PENDING = 0x4000, /* XPEND */
    VIP_FRAMEBUFFER_BYTES = 0x8000, /* FB0 to FB1, for each eye. */
    VIP_RIGHT_BASE = 0x10000,
    VIP_DRAWN_COLUMN_BYTES = CL_HEIGHT / 4, /* Of the 64 in a column. */
    VIP_CLEAR_LATE_BYTES = 2, /* Rows 0 to 7 of a column. */
    VIP_WORLDS = 32,
    VIP_WORLD_LEFT_ON = 0x8000,  /* LON */
    VIP_WORLD_RIGHT_ON = 0x4000, /* RON */
    VIP_WORLD_LAST = 0x0040,     /* END */
    VIP_DRAW_INTERRUPTS = 0xe000, /* TIMEERR, XPEND and SBHIT. */
    VIP_OBJECT_GROUPS = 0x5f848,
    VIP_BG_PALETTES = 0x5f860,
    VIP_OBJ_PALETTES = 0x5f868,
    VIP_BACKGROUND = 0x5f870,
    VIP_PALETTE_FIELDS = 0x00fc, /* Two bits each for character pixel codes 1–3. */
    VIP_OBJECT_END_FIELDS = 0x03ff,
    VIP_BACKGROUND_FIELDS = 0x0003,
    VIP_GAME_START = 0x0008,
    VIP_FRAME_START = 0x0010,
    VIP_DISPLAY = 0x0002,
    VIP_SYNC = 0x0200,
    VIP_CONTROL_FIELDS = 0x0702, /* LOCK, SYNCE, RE and DISP are stored. */
    VIP_DISPLAY_RESET = 0x0001,
    VIP_DISPLAY_INTERRUPTS = 0x801f, /* TIMEERR, frame, game, eye ends and SCANERR. */
    VIP_SCAN_READY = 0x0040,
    VIP_FRAME_CLOCK = 0x0080,
    VIP_EYE_BUSY_SHIFT = 2, /* L0BSY, then R0BSY, for framebuffer 0. */
    VIP_LEFT_END = 0x0002,  /* LFBEND */
    VIP_RIGHT_END = 0x0004, /* RFBEND */
    LINK_CONTROL = 0x02000000,
    LINK_AUXILIARY = 0x02000004,
    LINK_SEND = 0x02000008,
    LINK_START = 0x04,
    LINK_EXTERNAL_CLOCK = 0x10,
    TIMER_CONTROL = 0x02000020,
    TIMER_ENABLE = 0x01,
    PAD_LOW = 0x02000010,
    PAD_HIGH = 0x02000014,
    PAD_CONTROL = 0x02000028,
    PAD_BUSY = 2,
    PAD_READ = 4,
    PAD_ABORT = 1,
    VSU_BASE = 0x01000000,
    VSU_IDLE_BASE = 0x440, /* Channel 2 registers, relative to VSU_BASE. */
    VSU_CHANNEL_STRIDE = 0x40,
    VSU_IDLE_END = VSU_IDLE_BASE + CL_VSU_IDLE_CHANNELS * VSU_CHANNEL_STRIDE,
    VSU_OUTPUT_ENABLE = 0x80
};

/* Display timeline in guest clocks from the frame boundary. The frame period
   is CL_FRAME_CLOCKS. Tests check the order of these states, not the edges. */
enum {
    /* Chosen: the first boundary, and with it SCANRDY, comes one whole frame
       after reset. SCANRDY then stays set. */
    VIP_FIRST_READY_FRAME = 1,
    VIP_FCLK_HIGH_END = 200000,   /* Sourced, nominal: FCLK is high for 10 ms. */
    VIP_LEFT_BUSY_START = 60000,  /* Sourced, nominal: 3 ms; the edge is chosen. */
    VIP_LEFT_BUSY_END = 160000,   /* Sourced, nominal: 8 ms; the edge is chosen. */
    VIP_RIGHT_BUSY_START = 260000, /* Sourced, nominal: 13 ms; the edge is chosen. */
    VIP_RIGHT_BUSY_END = 360000,  /* Sourced, nominal: 18 ms; the edge is chosen. */
    /* Sourced, approximate: drawing that only erases takes about 2.8 ms; the
       edge is chosen. Chosen: drawing starts at the game-frame boundary with
       framebuffer 1, and the clear takes effect when drawing ends. */
    VIP_DRAW_END = 56000
    /* Sourced: DISP and SYNCE take effect at the next boundary, so they are
       latched there. Chosen: DPSTTS reads a new control value at once. */
};

/* Framebuffer and character data take aligned byte, halfword and word access.
   Alignment keeps each access inside one of these windows. */
static bool direct_vram(uint32_t address, unsigned width)
{
    return (width == 1 || width == 2 || width == 4) &&
           (address & (width - 1u)) == 0 && address < VIP_VRM_END;
}

/* CPU halfword access to the world table. Drawing does not render it. */
static bool world_halfword(uint32_t address, unsigned width)
{
    return width == 2 && (address & 1u) == 0 &&
           address >= VIP_WORLD_BASE && address < VIP_WORLD_END;
}

/* CPU halfword access to the column table. No display timing reads it yet. */
static bool column_halfword(uint32_t address, unsigned width)
{
    return width == 2 && (address & 1u) == 0 &&
           address >= VIP_COLUMN_BASE && address < VIP_COLUMN_END;
}

/* Idle halfword registers that only store their defined bits. */
static const struct {
    uint32_t base;
    uint32_t count;
    size_t offset; /* First uint16_t element in cl_vip. */
    uint16_t mask;
} vip_blocks[] = {
    {VIP_OBJECT_GROUPS, 4, offsetof(cl_vip, object_group_end), VIP_OBJECT_END_FIELDS},
    {VIP_BG_PALETTES, 4, offsetof(cl_vip, bg_palette), VIP_PALETTE_FIELDS},
    {VIP_OBJ_PALETTES, 4, offsetof(cl_vip, obj_palette), VIP_PALETTE_FIELDS},
    {VIP_BACKGROUND, 1, offsetof(cl_vip, background_color), VIP_BACKGROUND_FIELDS}
};

/* Only an aligned halfword inside a block selects an element. */
static bool block_register(uint32_t address, unsigned width, size_t *offset,
                           uint16_t *mask)
{
    if (width != 2 || (address & 1u) != 0)
        return false;
    for (size_t i = 0; i < sizeof(vip_blocks) / sizeof(vip_blocks[0]); ++i) {
        const uint32_t distance = address - vip_blocks[i].base; /* Wraps below base. */
        if (distance < 2u * vip_blocks[i].count) {
            *offset = vip_blocks[i].offset + distance / 2u * sizeof(uint16_t);
            *mask = vip_blocks[i].mask;
            return true;
        }
    }
    return false;
}

static uint32_t read_bytes(const uint8_t *data, unsigned width)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < width; ++i)
        value |= (uint32_t)data[i] << (8u * i);
    return value;
}

/* Status is computed from the frame position when it is read. */
static uint16_t display_status(const cl_vip *vip)
{
    uint16_t status = vip->control;
    if (vip->frame_number < VIP_FIRST_READY_FRAME)
        return status;
    status |= VIP_SCAN_READY;
    if (vip->frame_clock < VIP_FCLK_HIGH_END)
        status |= VIP_FRAME_CLOCK;
    if (!vip->display_latched)
        return status;
    if (vip->frame_clock >= VIP_LEFT_BUSY_START && vip->frame_clock < VIP_LEFT_BUSY_END)
        status |= (uint16_t)(1u << (VIP_EYE_BUSY_SHIFT + 2 * vip->shown + CL_EYE_LEFT));
    else if (vip->frame_clock >= VIP_RIGHT_BUSY_START && vip->frame_clock < VIP_RIGHT_BUSY_END)
        status |= (uint16_t)(1u << (VIP_EYE_BUSY_SHIFT + 2 * vip->shown + CL_EYE_RIGHT));
    return status;
}

static uint16_t drawing_status(const cl_vip *vip)
{
    uint16_t status = vip->draw_enabled ? VIP_DRAW_ENABLE : 0;
    if (vip->drawing)
        status |= (uint16_t)(1u << (VIP_DRAW_BUSY_SHIFT + vip->target));
    return status;
}

static bool vip_register(const cl_vip *vip, uint32_t address, uint16_t *value)
{
    switch (address) {
    case VIP_PENDING: *value = vip->pending; return true;
    case VIP_ENABLE: *value = vip->enable; return true;
    case VIP_STATUS: *value = display_status(vip); return true;
    case VIP_CONTROL: *value = vip->control; return true;
    case VIP_REPEAT: *value = vip->repeats; return true;
    case VIP_DRAW_STATUS: *value = drawing_status(vip); return true;
    default:
        if (address < VIP_BRIGHT_A || address > VIP_BRIGHT_C)
            return false;
        *value = vip->brightness[(address - VIP_BRIGHT_A) / 2u];
        return true;
    }
}

static bool vip_write(cl_vip *vip, uint32_t address, unsigned width, uint32_t value)
{
    if (direct_vram(address, width)) {
        for (unsigned i = 0; i < width; ++i)
            vip->vram[address + i] = (uint8_t)(value >> (8u * i));
        return true;
    }
    if (world_halfword(address, width)) {
        vip->world_words[(address - VIP_WORLD_BASE) / 2u] = (uint16_t)value;
        return true;
    }
    if (column_halfword(address, width)) {
        vip->column_words[(address - VIP_COLUMN_BASE) / 2u] = (uint16_t)value;
        return true;
    }
    if (width != 2)
        return false;
    size_t offset;
    uint16_t mask;
    if (block_register(address, width, &offset, &mask)) {
        const uint16_t word = (uint16_t)(value & mask);
        memcpy((unsigned char *)vip + offset, &word, sizeof(word));
        return true;
    }
    switch (address) {
    case VIP_CLEAR: vip->pending &= (uint16_t)~value; return true;
    case VIP_ENABLE: vip->enable = (uint16_t)value; return true;
    case VIP_CONTROL:
        /* Guests write status bits back with their changes, so bits without a
           stored meaning are ignored. The reset strobe leaves SCANRDY set. */
        vip->control = (uint16_t)(value & VIP_CONTROL_FIELDS);
        if ((value & VIP_DISPLAY_RESET) != 0) {
            vip->enable &= (uint16_t)~VIP_DISPLAY_INTERRUPTS;
            vip->pending &= (uint16_t)~VIP_DISPLAY_INTERRUPTS;
        }
        return true;
    case VIP_REST: vip->rest_duration = (uint8_t)value; return true;
    case VIP_REPEAT: vip->repeats = (uint8_t)(value & 15u); return true;
    case VIP_DRAW_CONTROL:
        /* Guests write status bits back, so no value is refused. The object
           compare bits have no effect. */
        if ((value & VIP_DRAW_RESET) != 0) {
            /* Chosen: the reset wins over XPEN in the same write. An aborted
               drawing neither clears nor raises XPEND. */
            vip->draw_enabled = false;
            vip->drawing = false;
            vip->enable &= (uint16_t)~VIP_DRAW_INTERRUPTS;
            vip->pending &= (uint16_t)~VIP_DRAW_INTERRUPTS;
        } else {
            vip->draw_enabled = (value & VIP_DRAW_ENABLE) != 0;
        }
        return true;
    default:
        if (address < VIP_BRIGHT_A || address > VIP_BRIGHT_C)
            return false;
        vip->brightness[(address - VIP_BRIGHT_A) / 2u] = (uint8_t)value;
        return true;
    }
}

/* Worlds are read from 31 down to the first END. No world is rendered, so one
   that would show is a fault; a dummy world draws nothing. */
static bool drawable_world(const cl_vip *vip)
{
    for (unsigned world = VIP_WORLDS; world-- != 0;) {
        const uint16_t attributes = vip->world_words[world * (CL_VIP_WORLD_WORDS / VIP_WORLDS)];
        if ((attributes & VIP_WORLD_LAST) != 0)
            return false;
        if ((attributes & (VIP_WORLD_LEFT_ON | VIP_WORLD_RIGHT_ON)) != 0)
            return true;
    }
    return false;
}

static void draw_start(cl_vip *vip)
{
    if (drawable_world(vip))
        vip->world_fault = true;
    vip->target = vip->shown ^ 1u;
    vip->drawing = true;
}

/* Only the clear is drawn: every column of both eyes, rows 0 to 223. */
static void draw_end(cl_vip *vip)
{
    /* Sourced, Sacred Tech Scroll only: a changed BKCOL reaches the first
       eight rows one drawing late. */
    const uint8_t color = (uint8_t)(vip->background_color[0] & VIP_BACKGROUND_FIELDS);
    const uint8_t late = (uint8_t)(vip->clear_color * 0x55u);
    const uint8_t fill = (uint8_t)(color * 0x55u);
    uint8_t *left = vip->vram + vip->target * (size_t)VIP_FRAMEBUFFER_BYTES;
    for (size_t x = 0; x < 2u * CL_WIDTH; ++x) {
        uint8_t *column = left + (x < CL_WIDTH ? 0 : VIP_RIGHT_BASE) + x % CL_WIDTH * 64u;
        memset(column, late, VIP_CLEAR_LATE_BYTES);
        memset(column + VIP_CLEAR_LATE_BYTES, fill,
               VIP_DRAWN_COLUMN_BYTES - VIP_CLEAR_LATE_BYTES);
    }
    vip->clear_color = color;
    vip->drawing = false;
    vip->drawn = true;
    vip->pending |= VIP_DRAW_END_PENDING;
}

/* Chosen: the displayed buffer is copied at the boundary, not scanned during
   the eye windows. No optics. */
static void publish(cl_vip *vip)
{
    vip->eye_buffer = vip->shown;
    vip->eye_from_drawing = vip->display_latched && vip->draw_enabled;
    if (!vip->display_latched) {
        memset(vip->eye, 0, sizeof(vip->eye));
        return;
    }
    const uint8_t *left = vip->vram + vip->shown * (size_t)VIP_FRAMEBUFFER_BYTES;
    for (size_t x = 0; x < CL_WIDTH; ++x) {
        const size_t dest = x * (CL_HEIGHT / 4u);
        memcpy(vip->eye[CL_EYE_LEFT] + dest, left + x * 64u, CL_HEIGHT / 4u);
        memcpy(vip->eye[CL_EYE_RIGHT] + dest, left + VIP_RIGHT_BASE + x * 64u, CL_HEIGHT / 4u);
    }
}

static void vip_frame(cl_vip *vip)
{
    ++vip->frame_number;
    /* Frame and game starts run whether or not the display is enabled. */
    vip->pending |= VIP_FRAME_START;
    if (vip->repeat_count >= vip->repeats) {
        vip->repeat_count = 0;
        vip->pending |= VIP_GAME_START;
        ++vip->game_number;
        vip->last_game_frame = vip->frame_number;
        /* A finished picture is shown first, so drawing takes the other
           buffer. Without XPEN there is no further swap. */
        if (vip->drawn) {
            vip->shown = vip->target;
            vip->drawn = false;
        }
        if (vip->draw_enabled)
            draw_start(vip);
    } else {
        ++vip->repeat_count;
    }

    vip->display_latched =
        (vip->control & (VIP_SYNC | VIP_DISPLAY)) == (VIP_SYNC | VIP_DISPLAY);
    publish(vip);
}

uint8_t cl_eye_pixel(const cl_vip *vip, cl_eye eye, unsigned x, unsigned y)
{
    if ((eye != CL_EYE_LEFT && eye != CL_EYE_RIGHT) || x >= CL_WIDTH || y >= CL_HEIGHT)
        return 0;
    const uint8_t packed = vip->eye[eye][x * (CL_HEIGHT / 4u) + y / 4u];
    return (uint8_t)((packed >> (2u * (y % 4u))) & 3);
}

static void pad_write(cl_pad *pad, uint8_t value)
{
    pad->control = (uint8_t)(value & 0xb1u);
    if ((value & PAD_ABORT) != 0) {
        pad->remaining = 0;
    } else if ((value & PAD_READ) != 0 && pad->remaining == 0) {
        pad->sample = (uint16_t)(pad->buttons | 2u);
        pad->remaining = CL_PAD_READ_CLOCKS;
    }
}

void cl_set_pad(cl_pad *pad, uint16_t buttons)
{
    pad->buttons = (uint16_t)(buttons & 0xfffcu);
}

/* Channels 2 to 6 only keep values that leave them silent. */
static bool idle_channel_write(cl_vsu *vsu, uint32_t address, uint8_t value)
{
    const uint32_t channel = (address - VSU_IDLE_BASE) / VSU_CHANNEL_STRIDE;
    switch ((address - VSU_IDLE_BASE) % VSU_CHANNEL_STRIDE) {
    case 0x0: /* SxINT */
        if ((value & VSU_OUTPUT_ENABLE) != 0)
            return false;
        vsu->channel_int[channel] = value;
        return true;
    case 0x4: /* SxLRV */
        if (value != 0)
            return false;
        vsu->channel_lrv[channel] = value;
        return true;
    default: return false;
    }
}

static bool vsu_write(cl_vsu *vsu, uint32_t address, uint8_t value)
{
    if (address < 0x280u && address % 4u == 0) {
        if (!vsu->enabled)
            vsu->wave[address / 128u][(address / 4u) % 32u] = (uint8_t)(value & 63u);
        return true;
    }
    if (address >= VSU_IDLE_BASE && address < VSU_IDLE_END)
        return idle_channel_write(vsu, address, value);
    switch (address) {
    case 0x400:
        vsu->enabled = (value & 0x80u) != 0;
        vsu->position = 0;
        vsu->wave_clock = 0;
        return true;
    case 0x404: vsu->volume = value; return true;
    case 0x408: vsu->frequency = (uint16_t)((vsu->frequency & 0x700u) | value); return true;
    case 0x40c: vsu->frequency = (uint16_t)((vsu->frequency & 0xffu) | ((value & 7u) << 8)); return true;
    case 0x410: vsu->envelope = value >> 4; return true;
    case 0x414: return value == 0; /* Fixed envelope. */
    case 0x418: vsu->bank = (uint8_t)(value & 7u); return true;
    case 0x580:
        if ((value & 1u) != 0)
            vsu->enabled = false;
        return true;
    default: return false;
    }
}

static void advance_wave(cl_vsu *vsu, uint32_t clocks)
{
    if (!vsu->enabled)
        return;
    const uint32_t period = 5u * (2048u - vsu->frequency);
    vsu->wave_clock += clocks;
    if (vsu->wave_clock >= period) {
        vsu->position = (uint8_t)((vsu->position + vsu->wave_clock / period) % 32u);
        vsu->wave_clock %= period;
    }
}

static void audio_sample(cl_vsu *vsu)
{
    int sample = 0;
    if (vsu->enabled && vsu->bank < 5) {
        sample = ((int)vsu->wave[vsu->bank][vsu->position] - 32) * vsu->envelope;
    }
    if (vsu->count == CL_AUDIO_CAPACITY) {
        vsu->first = (vsu->first + 1u) % CL_AUDIO_CAPACITY;
        --vsu->count;
    }
    const size_t slot = ((vsu->first + vsu->count) % CL_AUDIO_CAPACITY) * 2u;
    vsu->samples[slot] = (int16_t)(sample * (vsu->volume >> 4) * 4);
    vsu->samples[slot + 1u] = (int16_t)(sample * (vsu->volume & 15) * 4);
    ++vsu->count;
}

size_t cl_take_audio(cl_vsu *vsu, int16_t *output, size_t frames)
{
    if (frames > vsu->count)
        frames = vsu->count;
    for (size_t i = 0; i < frames; ++i) {
        const size_t slot = ((vsu->first + i) % CL_AUDIO_CAPACITY) * 2u;
        output[i * 2u] = vsu->samples[slot];
        output[i * 2u + 1u] = vsu->samples[slot + 1u];
    }
    vsu->first = (vsu->first + frames) % CL_AUDIO_CAPACITY;
    vsu->count -= frames;
    return frames;
}

bool cl_devices_read(const cl_devices *d, uint32_t address, unsigned width,
                     uint32_t *value)
{
    if (direct_vram(address, width)) {
        *value = read_bytes(d->vip.vram + address, width);
        return true;
    }
    if (world_halfword(address, width)) {
        *value = d->vip.world_words[(address - VIP_WORLD_BASE) / 2u];
        return true;
    }
    if (column_halfword(address, width)) {
        *value = d->vip.column_words[(address - VIP_COLUMN_BASE) / 2u];
        return true;
    }
    size_t offset;
    uint16_t mask;
    if (block_register(address, width, &offset, &mask)) {
        uint16_t word;
        memcpy(&word, (const unsigned char *)&d->vip + offset, sizeof(word));
        *value = word;
        return true;
    }
    if (address < VSU_BASE) {
        uint16_t word;
        if ((width != 1 && width != 2) ||
            !vip_register(&d->vip, address & ~UINT32_C(1), &word))
            return false;
        *value = width == 2 ? word : ((uint32_t)word >> (8u * (address & 1u))) & 0xffu;
        return true;
    }
    if (width != 1)
        return false;
    switch (address) {
    case PAD_LOW: *value = d->pad.received & 0xffu; return true;
    case PAD_HIGH: *value = d->pad.received >> 8; return true;
    case PAD_CONTROL:
        *value = d->pad.control | (d->pad.remaining != 0 ? PAD_BUSY : 0u);
        return true;
    default: return false;
    }
}

/* Link, timer and pad byte registers. No link peer or running timer exists. */
static bool hardware_write(cl_devices *d, uint32_t address, uint8_t value)
{
    switch (address) {
    case LINK_CONTROL:
        /* A transfer cannot be canceled, and selecting the internal clock while
           one is pending would carry it out. With the external clock and no
           peer it never completes. */
        if (((value & LINK_START) != 0 || d->link_pending) &&
            (value & LINK_EXTERNAL_CLOCK) == 0)
            return false;
        if ((value & LINK_START) != 0)
            d->link_pending = true;
        return true;
    case LINK_AUXILIARY: case LINK_SEND:
        return true; /* Only a completed transfer would use these. */
    case TIMER_CONTROL:
        return (value & TIMER_ENABLE) == 0;
    case PAD_CONTROL:
        pad_write(&d->pad, value);
        return true;
    default: return false;
    }
}

bool cl_devices_write(cl_devices *d, uint32_t address, unsigned width, uint32_t value)
{
    if (address < VSU_BASE)
        return vip_write(&d->vip, address, width, value);
    if (width != 1)
        return false;
    if (address < VSU_BASE + 0x600u)
        return vsu_write(&d->vsu, address - VSU_BASE, (uint8_t)value);
    return hardware_write(d, address, (uint8_t)value);
}

uint32_t cl_devices_until_event(const cl_devices *d)
{
    const uint32_t at = d->vip.frame_clock;
    if (d->vip.drawing && at < VIP_DRAW_END)
        return VIP_DRAW_END - at;
    if (at < VIP_LEFT_BUSY_END)
        return VIP_LEFT_BUSY_END - at;
    if (at < VIP_RIGHT_BUSY_END)
        return VIP_RIGHT_BUSY_END - at;
    return CL_FRAME_CLOCKS - at;
}

/* Status is computed when read. Only pending bits, the clear and publication
   happen at an event, so the caller must not advance past one in a single
   step. */
static void vip_event(cl_vip *vip)
{
    if (vip->frame_clock == CL_FRAME_CLOCKS) {
        vip->frame_clock = 0;
        vip_frame(vip);
    } else if (vip->drawing && vip->frame_clock == VIP_DRAW_END) {
        draw_end(vip);
    } else if (vip->display_latched && vip->frame_clock == VIP_LEFT_BUSY_END) {
        vip->pending |= VIP_LEFT_END;
    } else if (vip->display_latched && vip->frame_clock == VIP_RIGHT_BUSY_END) {
        vip->pending |= VIP_RIGHT_END;
    }
}

void cl_devices_advance(cl_devices *d, uint32_t clocks)
{
    while (clocks != 0) {
        uint32_t next = (CL_CLOCK_HZ - d->vsu.sample_phase + CL_AUDIO_RATE - 1u) / CL_AUDIO_RATE;
        const uint32_t until_event = cl_devices_until_event(d);
        if (next > until_event)
            next = until_event;
        if (d->pad.remaining != 0 && next > d->pad.remaining)
            next = d->pad.remaining;
        if (next > clocks)
            next = clocks;
        clocks -= next;

        d->vip.frame_clock += next;
        vip_event(&d->vip);
        if (d->pad.remaining != 0) {
            d->pad.remaining -= next;
            if (d->pad.remaining == 0)
                d->pad.received = d->pad.sample;
        }
        advance_wave(&d->vsu, next);
        d->vsu.sample_phase += next * CL_AUDIO_RATE;
        if (d->vsu.sample_phase >= CL_CLOCK_HZ) {
            d->vsu.sample_phase -= CL_CLOCK_HZ;
            audio_sample(&d->vsu);
        }
    }
}
