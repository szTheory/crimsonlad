/* SPDX-License-Identifier: Apache-2.0 */
/* Check a cartridge's picture through the libretro callbacks against a stated
   expectation. The output is numbers and fixed text, so that local paths and
   names stay out of logs. No file is written.
   Exit status: 0 passed, 2 check failed or timed out, 1 usage, file or
   refusal error. */
#include "libretro.h"
#include "machine.h" /* CL_ROM_MAX only: every pixel comes from the adapter. */

#include <ctype.h>
#include <inttypes.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define WIDTH 384u
#define HEIGHT 224u
#define PIXELS (WIDTH * HEIGHT)
#define FRAME_LIMIT 10000u
#define LINE_SIZE 128
#define DIRECTIONS 4u
#define PATTERN_FRAMES 60u

/* A set of pixels: how many, and the bounds of them. All zero when empty. */
typedef struct {
    uint32_t count, x0, y0, x1, y1;
} region;

typedef struct {
    uint32_t budget, press, after_press, hold, after_hold;
    region picture;
    uint64_t hash;
    region removed[DIRECTIONS], added[DIRECTIONS];
} expectation;

typedef struct {
    region lit;
    unsigned colors; /* Distinct values, counted up to MAX_COLORS. */
    uint64_t hash;
} statistics;

#define MAX_COLORS 8u

/* The frontend. The last picture, with the unused byte of each pixel cleared. */
static uint32_t screen[PIXELS];
static unsigned long delivered;
static bool bad_frame;
static char stop_line[256];
static int held = -1; /* The joypad id held on port 0, or -1. */

static void log_line(enum retro_log_level level, const char *format, ...)
{
    (void)level;
    char line[sizeof(stop_line)];
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (strstr(line, " at PC=") != NULL) {
        line[strcspn(line, "\n")] = '\0';
        memcpy(stop_line, line, sizeof(stop_line));
    }
}

static bool environment(unsigned command, void *data)
{
    switch (command) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *(const enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = log_line;
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
        return true;
    default: /* Also GET_VARIABLE: every option keeps its default. */
        return false;
    }
}

static void video(const void *data, unsigned width, unsigned height, size_t pitch)
{
    if (data == NULL || width != WIDTH || height != HEIGHT ||
        pitch < WIDTH * sizeof(screen[0])) {
        bad_frame = true;
        return;
    }
    for (unsigned y = 0; y < HEIGHT; ++y) {
        uint32_t *row = screen + y * WIDTH;
        memcpy(row, (const unsigned char *)data + y * pitch, WIDTH * sizeof(*row));
        for (unsigned x = 0; x < WIDTH; ++x)
            row[x] &= 0xffffffu;
    }
    ++delivered;
}

static void input_poll(void) {}

static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
    return port == 0 && device == RETRO_DEVICE_JOYPAD && index == 0 && held >= 0 &&
           id == (unsigned)held;
}

/* Every frame must bring a picture: a stale one would look steady. */
static void run_frame(void)
{
    const unsigned long before = delivered;
    retro_run();
    if (delivered == before || bad_frame) {
        fputs("bad video frame\n", stderr);
        exit(2);
    }
}

/* Numbers. */
static void add_pixel(region *r, uint32_t x, uint32_t y)
{
    if (r->count == 0) {
        r->x0 = r->x1 = x;
        r->y0 = r->y1 = y;
    } else {
        if (x < r->x0) r->x0 = x;
        if (x > r->x1) r->x1 = x;
        if (y < r->y0) r->y0 = y;
        if (y > r->y1) r->y1 = y;
    }
    ++r->count;
}

static bool same_region(const region *a, const region *b)
{
    return a->count == b->count && a->x0 == b->x0 && a->y0 == b->y0 &&
           a->x1 == b->x1 && a->y1 == b->y1;
}

static statistics measure(const uint32_t *pixels)
{
    statistics s = { .hash = UINT64_C(14695981039346656037) };
    uint32_t colors[MAX_COLORS];
    for (uint32_t i = 0; i < PIXELS; ++i) {
        const uint32_t pixel = pixels[i];
        s.hash = (s.hash ^ pixel) * UINT64_C(1099511628211);
        if (pixel != 0)
            add_pixel(&s.lit, i % WIDTH, i / WIDTH);
        unsigned known = 0;
        while (known < s.colors && colors[known] != pixel)
            ++known;
        if (known == s.colors && s.colors < MAX_COLORS)
            colors[s.colors++] = pixel;
    }
    return s;
}

/* The expectation: one line for each key, every field checked. */
static bool field(const char **at, uint32_t maximum, uint32_t *out)
{
    /* strtoull also takes space and a sign; require one space and a digit. */
    const char *text = *at;
    if (text[0] != ' ' || !isdigit((unsigned char)text[1]))
        return false;
    char *end;
    /* An overflowing value saturates and fails the range check. */
    const unsigned long long value = strtoull(text + 1, &end, 10);
    if (value > maximum)
        return false;
    *out = (uint32_t)value;
    *at = end;
    return true;
}

static bool region_fields(const char **at, region *r)
{
    if (!field(at, PIXELS, &r->count) || !field(at, WIDTH - 1u, &r->x0) ||
        !field(at, HEIGHT - 1u, &r->y0) || !field(at, WIDTH - 1u, &r->x1) ||
        !field(at, HEIGHT - 1u, &r->y1))
        return false;
    if (r->count == 0)
        return r->x0 == 0 && r->y0 == 0 && r->x1 == 0 && r->y1 == 0;
    return r->x0 <= r->x1 && r->y0 <= r->y1;
}

static bool hash_field(const char **at, uint64_t *hash)
{
    const char *text = *at;
    if (text[0] != ' ')
        return false;
    ++text;
    unsigned digits = 0;
    while (digits < 16 && isxdigit((unsigned char)text[digits]))
        ++digits;
    if (digits != 16 || text[16] != '\0')
        return false;
    *hash = strtoull(text, NULL, 16);
    *at = text + 16;
    return true;
}

enum { INTEGER_KEYS = 5, PICTURE_KEY = INTEGER_KEYS, FIRST_DIRECTION_KEY, KEYS = 10 };

static const char *const keys[KEYS] = {
    "budget", "press", "after_press", "hold", "after_hold", "picture",
    "up", "down", "left", "right"
};

static bool parse_line(const char *line, expectation *e, unsigned *seen)
{
    const size_t length = strcspn(line, " ");
    unsigned key = 0;
    while (key < KEYS &&
           (strlen(keys[key]) != length || memcmp(keys[key], line, length) != 0))
        ++key;
    if (key == KEYS || (*seen & (1u << key)) != 0)
        return false;
    *seen |= 1u << key;

    const char *at = line + length;
    if (key < INTEGER_KEYS) {
        uint32_t *const values[INTEGER_KEYS] = {
            &e->budget, &e->press, &e->after_press, &e->hold, &e->after_hold
        };
        /* The settle rule needs two released frames. */
        const uint32_t minimum =
            values[key] == &e->after_press || values[key] == &e->after_hold ? 2 : 1;
        if (!field(&at, FRAME_LIMIT, values[key]) || *values[key] < minimum)
            return false;
    } else if (key == PICTURE_KEY) {
        if (!region_fields(&at, &e->picture) || !hash_field(&at, &e->hash))
            return false;
    } else {
        const unsigned direction = key - FIRST_DIRECTION_KEY;
        if (!region_fields(&at, &e->removed[direction]) ||
            !region_fields(&at, &e->added[direction]))
            return false;
        /* A direction that changes nothing would let a dead one pass. */
        if (e->removed[direction].count == 0 && e->added[direction].count == 0)
            return false;
    }
    return *at == '\0';
}

/* 1 for a line, 0 at the end, -1 for an overlong line or a zero byte. */
static int read_line(FILE *file, char line[static LINE_SIZE])
{
    size_t length = 0;
    int c;
    while ((c = fgetc(file)) != EOF && c != '\n') {
        if (c == '\0' || length == LINE_SIZE - 1)
            return -1;
        line[length++] = (char)c;
    }
    line[length] = '\0';
    return c != EOF || length != 0;
}

static bool read_expectation(const char *path, expectation *e)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        fputs("Could not read the expectation\n", stderr);
        return false;
    }
    char line[LINE_SIZE] = {0};
    unsigned seen = 0;
    bool valid = true;
    int found = 0;
    while (valid && (found = read_line(file, line)) > 0)
        valid = parse_line(line, e, &seen);
    const bool failed = ferror(file) != 0;
    if (fclose(file) != 0 || failed) {
        fputs("Could not read the expectation\n", stderr);
        return false;
    }
    if (!valid || found < 0 || seen != (1u << KEYS) - 1u) {
        fputs("Bad expectation\n", stderr);
        return false;
    }
    return true;
}

/* The buffer holds CL_ROM_MAX bytes. A longer file is refused. */
static bool read_cartridge(const char *path, uint8_t *rom, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL)
        return false;
    *length = fread(rom, 1, CL_ROM_MAX, file);
    bool complete = !ferror(file);
    /* A full buffer has not reached the end of the file yet. */
    if (complete && !feof(file))
        complete = fgetc(file) == EOF && !ferror(file);
    return fclose(file) == 0 && complete;
}

/* A session from reset. */
static void load(const uint8_t *rom, size_t length)
{
    const struct retro_game_info game = { .data = rom, .size = length };
    stop_line[0] = '\0';
    held = -1;
    if (!retro_load_game(&game)) {
        fputs("Cartridge refused\n", stderr);
        exit(1);
    }
}

/* The checks. Each prints its numbers before it judges them. */
static bool fail(const char *message)
{
    fprintf(stderr, "%s\n", message);
    return false;
}

static bool guest_stopped(void)
{
    if (stop_line[0] == '\0')
        return false;
    fprintf(stderr, "guest stopped\nguest stop: %s\n", stop_line);
    return true;
}

static void print_box(const region *r)
{
    printf("box=%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32, r->x0, r->y0, r->x1, r->y1);
}

/* The picture must be there at the end of the budget and, from the first frame
 * that matches, never change. */
static bool check_still_picture(const expectation *e, uint32_t reference[static PIXELS])
{
    static uint32_t first[PIXELS];
    uint32_t first_frame = 0;
    bool changed = false, matches = false;
    statistics s = {0};
    for (uint32_t frame = 1; frame <= e->budget; ++frame) {
        run_frame();
        s = measure(screen);
        matches = same_region(&s.lit, &e->picture) && s.hash == e->hash;
        if (first_frame != 0) {
            changed |= memcmp(first, screen, sizeof(first)) != 0;
        } else if (matches) {
            first_frame = frame;
            memcpy(first, screen, sizeof(first));
        }
    }
    printf("picture: first_frame=%" PRIu32 " lit=%" PRIu32 " colors=%u ", first_frame,
           s.lit.count, s.colors);
    print_box(&s.lit);
    printf(" hash=%016" PRIx64 "\n", s.hash);
    if (guest_stopped())
        return false;
    /* Whatever the expectation says, one color is no picture. */
    if (s.colors < 2)
        return fail("blank picture");
    if (!matches)
        return fail("picture does not match");
    if (changed)
        return fail("picture not steady");
    memcpy(reference, screen, PIXELS * sizeof(*reference));
    return true;
}

static bool same_picture(const uint32_t *a, const uint32_t *b)
{
    return memcmp(a, b, PIXELS * sizeof(*a)) == 0;
}

/* Run released frames. Return the last one that differs from the frame before
 * it, counted from 1, or 0 if none does. */
static uint32_t settle(uint32_t frames)
{
    static uint32_t previous[PIXELS];
    uint32_t last = 0;
    memcpy(previous, screen, sizeof(previous));
    for (uint32_t frame = 1; frame <= frames; ++frame) {
        run_frame();
        if (!same_picture(previous, screen)) {
            last = frame;
            memcpy(previous, screen, sizeof(previous));
        }
    }
    return last;
}

/* A change in the last half of the released frames has not settled. */
static bool settled(uint32_t last_change, uint32_t frames)
{
    return last_change <= frames / 2u;
}

static bool check_no_input(const expectation *e, const uint32_t reference[static PIXELS])
{
    const uint32_t frames = e->hold + e->after_hold;
    bool changed = false;
    for (uint32_t frame = 1; frame <= frames; ++frame) {
        run_frame();
        changed |= !same_picture(reference, screen);
    }
    printf("no input: frames=%" PRIu32 "\n", frames);
    if (guest_stopped())
        return false;
    return !changed || fail("picture changed without input");
}

static const unsigned joypad_ids[DIRECTIONS] = {
    RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN,
    RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT
};

static bool direction_fail(unsigned direction, const char *what)
{
    fprintf(stderr, "%s %s\n", keys[FIRST_DIRECTION_KEY + direction], what);
    return false;
}

/* A short press from the reference picture. "removed" pixels are darker than in
 * the reference and "added" ones brighter. */
static bool check_press(const expectation *e, unsigned direction,
                        const uint32_t reference[static PIXELS])
{
    for (uint32_t frame = 1; frame <= e->budget; ++frame)
        run_frame();
    if (!same_picture(reference, screen))
        return fail("picture does not match");

    held = (int)joypad_ids[direction];
    uint32_t first_change = 0;
    for (uint32_t frame = 1; frame <= e->press; ++frame) {
        run_frame();
        if (first_change == 0 && !same_picture(reference, screen))
            first_change = frame;
    }
    held = -1;
    const uint32_t last_change = settle(e->after_press);

    region removed = {0}, added = {0};
    for (uint32_t i = 0; i < PIXELS; ++i) {
        if (screen[i] < reference[i])
            add_pixel(&removed, i % WIDTH, i / WIDTH);
        else if (screen[i] > reference[i])
            add_pixel(&added, i % WIDTH, i / WIDTH);
    }
    printf("%s press: first_change=%" PRIu32 " settled_after=%" PRIu32
           " removed=%" PRIu32 " ",
           keys[FIRST_DIRECTION_KEY + direction], first_change, last_change, removed.count);
    print_box(&removed);
    printf(" added=%" PRIu32 " ", added.count);
    print_box(&added);
    putchar('\n');
    if (guest_stopped())
        return false;
    if (measure(screen).colors < 2)
        return fail("blank picture");
    if (!same_region(&removed, &e->removed[direction]) ||
        !same_region(&added, &e->added[direction]))
        return direction_fail(direction, "change does not match");
    return settled(last_change, e->after_press) || direction_fail(direction, "did not settle");
}

/* A long hold. Black frames are recorded, not judged: a held picture may flash. */
static bool check_hold(const expectation *e, unsigned direction)
{
    for (uint32_t frame = 1; frame <= e->budget; ++frame)
        run_frame();

    held = (int)joypad_ids[direction];
    /* A long hold is sampled after the first 100 frames. */
    const uint32_t start = e->hold > 160 ? 101 : 1;
    char pattern[PATTERN_FRAMES + 1u] = {0};
    size_t sampled = 0;
    uint32_t black = 0;
    for (uint32_t frame = 1; frame <= e->hold; ++frame) {
        run_frame();
        const bool lit = measure(screen).lit.count != 0;
        black += !lit;
        if (frame >= start && sampled < PATTERN_FRAMES)
            pattern[sampled++] = lit ? '1' : '0';
    }
    held = -1;
    const uint32_t last_change = settle(e->after_hold);

    const statistics s = measure(screen);
    printf("%s hold: frames=%" PRIu32 " black=%" PRIu32 " pattern=%s settled_after=%" PRIu32
           " lit=%" PRIu32 "\n",
           keys[FIRST_DIRECTION_KEY + direction], e->hold, black, pattern, last_change,
           s.lit.count);
    if (guest_stopped())
        return false;
    if (s.colors < 2)
        return fail("blank picture");
    return settled(last_change, e->after_hold) || direction_fail(direction, "did not settle");
}

static int check(const expectation *e, const uint8_t *rom, size_t length)
{
    static uint32_t reference[PIXELS];
    load(rom, length);
    if (!check_still_picture(e, reference) || !check_no_input(e, reference))
        return 2;
    for (unsigned direction = 0; direction < DIRECTIONS; ++direction) {
        load(rom, length);
        if (!check_press(e, direction, reference))
            return 2;
    }
    for (unsigned direction = 0; direction < DIRECTIONS; ++direction) {
        load(rom, length);
        if (!check_hold(e, direction))
            return 2;
    }
    puts("picture check passed");
    return 0;
}

/* The frame limits allow more than the watchdog does on a slow host, so say
 * that it was the watchdog. Only async-signal-safe calls belong here. */
static void timed_out(int signal_number)
{
    (void)signal_number;
    static const char message[] = "picture check timed out\n";
    const ssize_t written = write(STDERR_FILENO, message, sizeof(message) - 1u);
    (void)written;
    _exit(2);
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fputs("usage: check-picture ROM EXPECTATION\n", stderr);
        return 1;
    }
    /* Numbers stay ahead of the message that judges them in a shared log. */
    if (setvbuf(stdout, NULL, _IOLBF, BUFSIZ) != 0 ||
        signal(SIGALRM, timed_out) == SIG_ERR) {
        fputs("Could not set up the picture check\n", stderr);
        return 1;
    }
    alarm(120);

    static expectation expected;
    if (!read_expectation(argv[2], &expected))
        return 1;
    uint8_t *rom = malloc(CL_ROM_MAX);
    if (rom == NULL) {
        fputs("Could not allocate the cartridge buffer\n", stderr);
        return 1;
    }
    size_t length = 0;
    int status = 1;
    if (read_cartridge(argv[1], rom, &length)) {
        retro_set_environment(environment);
        retro_set_video_refresh(video);
        retro_set_input_poll(input_poll);
        retro_set_input_state(input_state);
        retro_init();
        status = check(&expected, rom, length);
        retro_unload_game();
        retro_deinit();
    } else {
        fputs("Could not read the cartridge\n", stderr);
    }
    free(rom);
    return status;
}
