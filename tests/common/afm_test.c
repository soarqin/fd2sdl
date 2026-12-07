#include "common/video/afm.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "afm:%d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

typedef struct {
    uint8_t colors[FD_AFM_PALETTE_BYTES];
    unsigned updates;
} palette_state;

static void set_palette(void *owner, const uint8_t colors[FD_AFM_PALETTE_BYTES]) {
    palette_state *palette = owner;
    memcpy(palette->colors, colors, sizeof(palette->colors));
    ++palette->updates;
}

static size_t put_frame(uint8_t *output, const uint8_t *payload, size_t size, uint8_t commands) {
    output[0] = (uint8_t)size;
    output[1] = (uint8_t)(size >> 8);
    output[2] = commands;
    memcpy(output + 8, payload, size);
    return 8 + size;
}

int main(void) {
    const uint8_t delta[] = {
        0,
        2, 0xff, 22, 0xff, 22, 0xff, 22, 0xff, 22, 0xff, 22, 0xff, 22,
           0xff, 22, 0xff, 22, 0xff, 22, 0xff, 22, 0xff, 22, 0xff, 22, 0xcc, 22,
        6, 0xc8, 7,
        7, 2, 0, 2, 0, 40, 8, 0, 99,
        9, 1, 0, 5, 0, 4, 51, 52, 53, 54,
        8, 1, 0, 7, 0, 2, 42
    };
    const uint8_t plain[] = {
        [0] = 1, [1] = 63, [FD_AFM_PALETTE_BYTES] = 62,
        [1 + FD_AFM_PALETTE_BYTES] = 5, 11, 12, 13, 14, 15, 16, 17, 18
    };
    uint8_t blob[0xad + 16 + sizeof(delta) + sizeof(plain)] = {
        [0xa5] = 2, [0xa7] = 4, [0xa9] = 2, [0xab] = 8
    };
    memcpy(blob, "AFM - Animation File Manager", 28);
    size_t next = 0xad + put_frame(blob + 0xad, delta, sizeof(delta), 6);
    put_frame(blob + next, plain, sizeof(plain), 2);

    fd_afm_reader reader = {0};
    uint8_t pixels[9] = {[8] = 0x99};
    palette_state palette = {0};
    CHECK(fd_afm_open(&reader, blob, sizeof(blob), 2, 4) < 0 && !reader.next);
    CHECK(fd_afm_open(&reader, blob, sizeof(blob), 4, 2) == 0 && reader.frames_left == 2);
    CHECK(fd_afm_next(&reader, pixels, 7, set_palette, &palette) < 0);
    CHECK(reader.frames_left == 2 && !palette.updates);
    CHECK(fd_afm_next(&reader, pixels, 8, set_palette, &palette) == 0);
    const uint8_t want_delta[] = {7, 7, 40, 7, 7, 51, 52, 42, 0x99};
    CHECK(!memcmp(pixels, want_delta, sizeof(pixels)));
    for (size_t i = 0; i < sizeof(palette.colors); ++i) CHECK(palette.colors[i] == 22);
    CHECK(palette.updates == 1 && reader.frames_left == 1);

    fd_afm_reader truncated = reader;
    --truncated.remaining;
    CHECK(fd_afm_next(&truncated, pixels, 8, set_palette, &palette) < 0);
    CHECK(truncated.frames_left == 1 && palette.updates == 1);
    CHECK(!memcmp(pixels, want_delta, sizeof(pixels)));
    CHECK(fd_afm_next(&reader, pixels, 8, set_palette, &palette) == 0);
    const uint8_t want_plain[] = {11, 12, 13, 14, 15, 16, 17, 18, 0x99};
    CHECK(!memcmp(pixels, want_plain, sizeof(pixels)));
    CHECK(palette.updates == 2 && palette.colors[0] == 63 && palette.colors[767] == 62);
    CHECK(reader.frames_left == 0 && fd_afm_next(&reader, pixels, 8, set_palette, &palette) < 0);

    const uint8_t unsupported[] = {4, 33, 255};
    put_frame(blob + next, unsupported, sizeof(unsupported), 2);
    CHECK(fd_afm_open(&reader, blob, sizeof(blob), 4, 2) == 0);
    CHECK(fd_afm_next(&reader, pixels, 8, set_palette, &palette) == 0);
    CHECK(fd_afm_next(&reader, pixels, 8, set_palette, &palette) < 0);
    CHECK(reader.next == blob + next && reader.frames_left == 1);
    for (size_t i = 0; i < 8; ++i) CHECK(pixels[i] == 33);
    CHECK(pixels[8] == 0x99);
    puts("afm: palette, RLE and sparse updates, bounds and malformed frame behavior passed");
    return 0;
}
