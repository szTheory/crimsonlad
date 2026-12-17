/* SPDX-License-Identifier: Apache-2.0 */
#ifndef CRIMSONLAD_DEVICES_H
#define CRIMSONLAD_DEVICES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CL_CLOCK_HZ UINT32_C(20000000)
/* Sourced: one display frame is 20 ms, 50 Hz. */
#define CL_FRAME_CLOCKS UINT32_C(400000)
#define CL_AUDIO_RATE UINT32_C(48000)
#define CL_PAD_READ_CLOCKS UINT32_C(10240)
#define CL_WIDTH 384u
#define CL_HEIGHT 224u
#define CL_PACKED_EYE (CL_WIDTH * (CL_HEIGHT / 4u))
#define CL_AUDIO_CAPACITY 2048u
#define CL_VIP_WORLD_WORDS (32u * 16u)
#define CL_VIP_COLUMN_WORDS 512u /* Both eyes, 256 entries each. */
#define CL_VSU_IDLE_CHANNELS 5u /* Channels 2 to 6, which make no sound yet. */

enum {
    CL_PAD_A = 0x0004, CL_PAD_B = 0x0008,
    CL_PAD_R = 0x0010, CL_PAD_L = 0x0020,
    CL_PAD_RIGHT_UP = 0x0040, CL_PAD_RIGHT_RIGHT = 0x0080,
    CL_PAD_LEFT_RIGHT = 0x0100, CL_PAD_LEFT_LEFT = 0x0200,
    CL_PAD_LEFT_DOWN = 0x0400, CL_PAD_LEFT_UP = 0x0800,
    CL_PAD_START = 0x1000, CL_PAD_SELECT = 0x2000,
    CL_PAD_RIGHT_LEFT = 0x4000, CL_PAD_RIGHT_DOWN = 0x8000
};

typedef enum {
    CL_EYE_LEFT,
    CL_EYE_RIGHT
} cl_eye;

typedef struct {
    uint8_t vram[0x20000];
    uint16_t world_words[CL_VIP_WORLD_WORDS];
    uint16_t column_words[CL_VIP_COLUMN_WORDS];
    uint8_t eye[2][CL_PACKED_EYE];
    uint16_t control;
    uint16_t pending;
    uint16_t enable;
    uint8_t brightness[3];
    uint8_t rest_duration;
    uint16_t bg_palette[4];       /* GPLT0 to GPLT3 */
    uint16_t obj_palette[4];      /* JPLT0 to JPLT3 */
    uint16_t object_group_end[4]; /* SPT0 to SPT3 */
    uint16_t background_color[1]; /* BKCOL */
    uint8_t repeats;
    uint8_t repeat_count;
    uint32_t frame_clock;
    uint64_t frame_number;
    uint64_t game_number;
    uint64_t last_game_frame;
    bool display_latched; /* DISP and SYNCE at the last frame boundary. */
    bool draw_enabled;    /* XPEN. */
    bool drawing;         /* From a game-frame boundary to the end of drawing. */
    bool drawn;           /* A finished picture waits for a game frame. */
    uint8_t shown;        /* Framebuffer 0 or 1 on the display. */
    uint8_t target;       /* Framebuffer 0 or 1 being drawn. */
    uint8_t eye_buffer;   /* The framebuffer that eye[] was copied from. */
    bool eye_from_drawing; /* eye[] was published with display and XPEN on. */
    uint8_t clear_color;   /* BKCOL of the previous drawing. */
    bool world_fault;      /* A drawing started with a world that would show. */
} cl_vip;

typedef struct {
    uint16_t buttons;
    uint16_t sample;
    uint16_t received;
    uint8_t control;
    uint32_t remaining;
} cl_pad;

typedef struct {
    uint8_t wave[5][32];
    bool enabled;
    uint8_t volume;
    uint16_t frequency;
    uint8_t envelope;
    uint8_t bank;
    uint8_t position;
    uint32_t wave_clock;
    uint32_t sample_phase;
    size_t first;
    size_t count;
    int16_t samples[CL_AUDIO_CAPACITY * 2u];
    uint8_t channel_int[CL_VSU_IDLE_CHANNELS]; /* Index 0 is channel 2. */
    uint8_t channel_lrv[CL_VSU_IDLE_CHANNELS];
} cl_vsu;

typedef struct {
    cl_vip vip;
    cl_pad pad;
    cl_vsu vsu;
    bool link_pending; /* An external-clock transfer that never completes. */
} cl_devices;

/* Clocks to the next drawing end, display window end or frame boundary; at
 * least 1. */
uint32_t cl_devices_until_event(const cl_devices *devices);
void cl_devices_advance(cl_devices *devices, uint32_t clocks);
bool cl_devices_read(const cl_devices *devices, uint32_t address, unsigned width,
                     uint32_t *value);
bool cl_devices_write(cl_devices *devices, uint32_t address, unsigned width,
                      uint32_t value);
/* Eye identity stays fixed. Pixel values are guest palette indices 0..3. */
uint8_t cl_eye_pixel(const cl_vip *vip, cl_eye eye, unsigned x, unsigned y);
void cl_set_pad(cl_pad *pad, uint16_t buttons);
/* Output is interleaved signed stereo. A very long unconsumed run keeps the
 * newest samples, with bounded storage. The caller supplies 2 * frames slots. */
size_t cl_take_audio(cl_vsu *vsu, int16_t *output, size_t frames);

#endif
