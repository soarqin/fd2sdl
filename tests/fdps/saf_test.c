#include "fdps/saf.h"

#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "fdps_saf:%d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static int synthetic(void) {
    const uint8_t source[] = {
        'S','A','F',6,0,52,0,24,0,24,0,0,
        2,0,52,0,0,0,10,0,0,0,
        0,0,62,0,0,0,0,0,0,0,
        1,0,62,0,0,0,5,0,0,0,
        0,0,67,0,0,0,0,0,0,0,
        60,0,0,0,61,0,0,0,1,2,
        66,0,0,0,3
    };
    fdps_saf_info info = {0};
    CHECK(fdps_saf_inspect(&info, source, sizeof(source)) == 0);
    CHECK(info.width_field == 24 && info.height_field == 24);
    CHECK(info.entries[0] == 2 && info.entries[1] == 0 && info.entries[2] == 1 && info.entries[3] == 0);
    for (size_t n = 0; n < sizeof(source); n++)
        CHECK(fdps_saf_inspect(&info, source, n) != 0);
    const uint8_t invalid[][2] = {
        {3,5}, {11,1}, {18,7}, {24,61}, {28,1}, {52,59}, {56,60}, {56,62}, {62,67},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        uint8_t bytes[sizeof(source)];
        memcpy(bytes, source, sizeof(bytes));
        bytes[invalid[i][0]] = invalid[i][1];
        CHECK(fdps_saf_inspect(&info, bytes, sizeof(bytes)) != 0);
        CHECK(info.entries[0] == 2 && info.entries[2] == 1);
    }
    puts("fdps_saf: section bounds, empty sections, indexes, and truncation passed");
    return 0;
}

static int decoded_records(void) {
    enum { FRAME = 56, GRID = 83, TILE = 95, SAMPLE = 106 };
    const uint8_t source[] = {
        'S', 'A', 'F', 6, 0, 52, 0, 3, 0, 2, 0, 0,
        1, 0, 52, 0, 0, 0, 27, 0, 0, 0,
        1, 0, 79, 0, 0, 0, 12, 0, 0, 0,
        1, 0, 91, 0, 0, 0, 11, 0, 0, 0,
        1, 0, 102, 0, 0, 0, 16, 0, 0, 0,
        FRAME, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 1, 0,
        0, 0, 0xf9, 0xff, 2, 0, 1, 16, 0, 10, 11, 12, 13,
        GRID, 0, 0, 0, 2, 0, 1, 0, 0, 0, 0xff, 0xff,
        TILE, 0, 0, 0, 0x40, 11, 0xc0, 0x82, 3, 0, 7,
        SAMPLE, 0, 0, 0, 1, 8, 0x11, 0x2b, 4, 0, 0, 0, 130, 5, 255, 128,
    };
    fdps_saf saf = {0};
    CHECK(fdps_saf_open(&saf, source, sizeof(source)) == 0);
    fdps_saf_frame frame = {0};
    CHECK(fdps_saf_read_frame(&saf, 0, &frame) == 0);
    CHECK(frame.sample_index == 0 && frame.layer_count == 1);
    CHECK(fdps_saf_read_frame(&saf, 1, &frame) != 0 && frame.layer_count == 1);
    fdps_saf_layer layer = {0};
    CHECK(fdps_saf_read_layer(&frame, 0, &layer) == 0);
    CHECK(layer.grid_index == 0 && layer.x == -7 && layer.y == 2);
    CHECK(layer.draw_mode == 1 && layer.draw_parameter == 16);
    CHECK(fdps_saf_read_layer(&frame, 1, &layer) != 0 && layer.x == -7);

    fdps_saf_grid grid = {0};
    CHECK(fdps_saf_read_grid(&saf, 0, &grid) == 0 && grid.columns == 2 && grid.rows == 1);
    CHECK(fdps_saf_read_grid(&saf, 1, &grid) != 0 && grid.columns == 2);
    int16_t tile = 2;
    CHECK(fdps_saf_grid_tile(&grid, 0, 0, &tile) == 0 && tile == 0);
    CHECK(fdps_saf_grid_tile(&grid, 1, 0, &tile) == 0 && tile == -1);
    CHECK(fdps_saf_grid_tile(&grid, 2, 0, &tile) != 0 && tile == -1);
    CHECK(fdps_saf_grid_tile(&grid, 1, 1, &tile) != 0 && tile == -1);

    uint8_t pixels[10], untouched[10];
    memset(untouched, 0xa5, sizeof(untouched));
    memcpy(pixels, untouched, sizeof(pixels));
    CHECK(fdps_saf_decode_tile(&saf, 1, pixels, 5, sizeof(pixels)) != 0);
    CHECK(fdps_saf_decode_tile(&saf, 0, pixels, 2, sizeof(pixels)) != 0);
    CHECK(fdps_saf_decode_tile(&saf, 0, pixels, 5, 7) != 0);
    CHECK(!memcmp(pixels, untouched, sizeof(pixels)));
    CHECK(fdps_saf_decode_tile(&saf, 0, pixels, 5, 8) == 0);
    const uint8_t expected[] = {0xa5, 11, 0xa5, 0xa5, 0xa5, 3, 0, 7, 0xa5, 0xa5};
    CHECK(!memcmp(pixels, expected, sizeof(expected)));

    fdps_saf_sample sample = {0};
    CHECK(fdps_saf_read_sample(&saf, 0, &sample) == 0);
    CHECK(sample.pcm == source + SAMPLE + 8 && sample.byte_count == 4 && sample.sample_rate == 11025);
    CHECK(sample.channels == 1 && sample.bits_per_sample == 8);
    CHECK(fdps_saf_read_sample(&saf, 1, &sample) != 0 && sample.byte_count == 4);

    uint8_t bytes[sizeof(source)];
    memcpy(bytes, source, sizeof(bytes));
    bytes[FRAME] = 0xff;
    bytes[FRAME + 1] = 0xff;
    bytes[SAMPLE] = 2;
    bytes[SAMPLE + 1] = 16;
    fdps_saf alternate = {0};
    CHECK(fdps_saf_open(&alternate, bytes, sizeof(bytes)) == 0);
    CHECK(fdps_saf_read_frame(&alternate, 0, &frame) == 0 && frame.sample_index == -1);
    CHECK(fdps_saf_read_sample(&alternate, 0, &sample) == 0);
    CHECK(sample.channels == 2 && sample.bits_per_sample == 16 && sample.byte_count == 4);

    const uint8_t invalid[][2] = {
        {FRAME, 1}, {FRAME + 8, 2}, {FRAME + 10, 1}, {FRAME + 16, 2}, {FRAME + 17, 17},
        {GRID, 3}, {GRID + 4, 1}, {TILE + 3, 0x83}, {TILE + 3, 0x02},
        {SAMPLE, 0}, {SAMPLE + 1, 9}, {SAMPLE + 4, 3},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        memcpy(bytes, source, sizeof(bytes));
        bytes[invalid[i][0]] = invalid[i][1];
        fdps_saf_info info;
        CHECK(fdps_saf_inspect(&info, bytes, sizeof(bytes)) == 0);
        CHECK(fdps_saf_open(&saf, bytes, sizeof(bytes)) != 0);
        CHECK(saf.data == source && saf.info.entries[FDPS_SAF_FRAMES] == 1);
    }
    puts("fdps_saf: frame layers, grid references, indexed RLE tiles and PCM records passed");
    return 0;
}

static int composited_frame(void) {
    enum { FRAME = 56, GRID = 100, TILE = 126, WIDTH = 5, HEIGHT = 2, PITCH = 7 };
    const uint8_t source[] = {
        'S', 'A', 'F', 6, 0, 52, 0, 4, 0, 2, 0, 0,
        1, 0, 52, 0, 0, 0, 40, 0, 0, 0,
        2, 0, 92, 0, 0, 0, 26, 0, 0, 0,
        2, 0, 118, 0, 0, 0, 23, 0, 0, 0,
        0, 0, 141, 0, 0, 0, 0, 0, 0, 0,
        FRAME, 0, 0, 0, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 2, 0,
        0, 0, 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0,
        1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        GRID, 0, 0, 0, GRID + 12, 0, 0, 0,
        2, 0, 2, 0, 0, 0, 0xff, 0xff, 1, 0, 1, 0,
        1, 0, 1, 0, 1, 0,
        TILE, 0, 0, 0, TILE + 7, 0, 0, 0,
        0x03, 40, 0x83, 3, 4, 5, 6,
        0x41, 11, 0xc0, 0x81, 0, 255, 0x00, 12,
    };
    fdps_saf saf;
    fdps_saf_frame frame;
    CHECK(fdps_saf_open(&saf, source, sizeof(source)) == 0);
    CHECK(fdps_saf_read_frame(&saf, 0, &frame) == 0);
    uint8_t pixels[PITCH * HEIGHT], background[sizeof(pixels)];
    const uint8_t expected[] = {4, 11, 6, 11, 0xa5, 0xa5, 0xa5, 11, 0, 255, 12, 11, 0xa5, 0xa5};
    const uint8_t moved[] = {40, 40, 40, 0xa5, 0xa5, 0xa5, 0xa5, 4, 11, 6, 11, 0xa5, 0xa5, 0xa5};
    memset(background, 0xa5, sizeof(background));
    memcpy(pixels, background, sizeof(pixels));
    size_t drawn_tiles = SIZE_MAX, blended_tiles = SIZE_MAX;
    CHECK(fdps_saf_blit_frame_counted(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, PITCH + WIDTH - 1,
                                      0, 0, NULL, &drawn_tiles, &blended_tiles) == FDPS_SAF_BLIT_INVALID);
    CHECK(drawn_tiles == SIZE_MAX && blended_tiles == SIZE_MAX);
    CHECK(fdps_saf_blit_frame_counted(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, sizeof(pixels),
                                      INT_MIN, INT_MAX, NULL, &drawn_tiles, &blended_tiles) == FDPS_SAF_BLIT_OK);
    CHECK(drawn_tiles == 0 && blended_tiles == 0);
    CHECK(memcmp(pixels, background, sizeof(pixels)) == 0);
    CHECK(fdps_saf_blit_frame_counted(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, PITCH + WIDTH,
                                      0, 0, NULL, &drawn_tiles, &blended_tiles) == FDPS_SAF_BLIT_OK);
    CHECK(drawn_tiles == 4 && blended_tiles == 0);
    CHECK(memcmp(pixels, expected, sizeof(pixels)) == 0);

    memcpy(pixels, background, sizeof(pixels));
    CHECK(fdps_saf_blit_frame(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, PITCH + WIDTH, 0, 1, NULL) ==
          FDPS_SAF_BLIT_OK);
    CHECK(memcmp(pixels, moved, sizeof(pixels)) == 0);

    /* 第二层缺少混色调色板时，第一层也不得覆盖目标。 */
    uint8_t alternate[sizeof(source)];
    enum { MODE = FRAME + 10 + 13 + 6 };
    memcpy(alternate, source, sizeof(alternate));
    alternate[MODE] = 1;
    alternate[MODE + 1] = 8;
    CHECK(fdps_saf_open(&saf, alternate, sizeof(alternate)) == 0);
    CHECK(fdps_saf_read_frame(&saf, 0, &frame) == 0);
    CHECK(fdps_saf_blit_frame(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, sizeof(pixels), 0, 0, NULL) ==
          FDPS_SAF_BLIT_NEEDS_PALETTE);
    CHECK(memcmp(pixels, moved, sizeof(pixels)) == 0);

    uint8_t rgb[768] = {0};
    for (size_t i = 0; i < 16; ++i) memset(rgb + 3 * i, (int)(4 * i), 3);
    memset(rgb + 3 * 0xa5, 32, 3);
    memset(rgb + 3 * 255, 60, 3);
    fdps_saf_palette palette;
    CHECK(fdps_saf_palette_init(&palette, rgb, sizeof(rgb)) == 0);
    CHECK(fdps_saf_palette_init(&palette, rgb, sizeof(rgb) - 1) != 0);
    rgb[0] = 64;
    CHECK(fdps_saf_palette_init(&palette, rgb, sizeof(rgb)) != 0);

    const uint8_t mixed[] = {4, 8, 6, 9, 0xa5, 0xa5, 0xa5, 11, 4, 13, 10, 11, 0xa5, 0xa5};
    const uint8_t cropped[] = {8, 6, 9, 0xa5, 0xa5, 0xa5, 0xa5, 4, 13, 10, 11, 0xa5, 0xa5, 0xa5};
    memcpy(pixels, background, sizeof(pixels));
    CHECK(fdps_saf_blit_frame_counted(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, PITCH + WIDTH,
                                      0, 0, &palette, &drawn_tiles, &blended_tiles) == FDPS_SAF_BLIT_OK);
    CHECK(drawn_tiles == 4 && blended_tiles == 1);
    CHECK(memcmp(pixels, mixed, sizeof(pixels)) == 0);
    memcpy(pixels, background, sizeof(pixels));
    CHECK(fdps_saf_blit_frame(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, PITCH + WIDTH, -1, 0, &palette) ==
          FDPS_SAF_BLIT_OK);
    CHECK(memcmp(pixels, cropped, sizeof(pixels)) == 0);

    alternate[MODE + 1] = 0;
    CHECK(fdps_saf_open(&saf, alternate, sizeof(alternate)) == 0);
    CHECK(fdps_saf_read_frame(&saf, 0, &frame) == 0);
    memcpy(pixels, background, sizeof(pixels));
    CHECK(fdps_saf_blit_frame(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, PITCH + WIDTH, 0, 0, &palette) ==
          FDPS_SAF_BLIT_OK);
    CHECK(pixels[3] == 8 && pixels[4] == 0xa5 && pixels[PITCH + 1] == 8);

    memcpy(pixels, background, sizeof(pixels));
    CHECK(fdps_saf_blit_frame_mixed(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, sizeof(pixels), 0, 0, &palette, 17) ==
          FDPS_SAF_BLIT_INVALID);
    CHECK(memcmp(pixels, background, sizeof(pixels)) == 0);
    CHECK(fdps_saf_blit_frame_mixed(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, sizeof(pixels), 0, 0, &palette, 8) ==
          FDPS_SAF_BLIT_OK);
    CHECK(pixels[0] == 6 && pixels[4] == 0xa5);

    const uint8_t tinted[] = {41, 40, 43, 40, 0xa5, 0xa5, 0xa5, 40, 41, 40, 41, 40, 0xa5, 0xa5};
    memcpy(pixels, background, sizeof(pixels));
    CHECK(fdps_saf_blit_frame_tinted(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, sizeof(pixels), 0, 0, 40, 1, 3, NULL) ==
          FDPS_SAF_BLIT_OK);
    CHECK(memcmp(pixels, tinted, sizeof(pixels)) == 0);
    const uint8_t impact[] = {128, 130, 130, 130, 0xa5, 0xa5, 0xa5, 130, 128, 130, 128, 130, 0xa5, 0xa5};
    memcpy(pixels, background, sizeof(pixels));
    drawn_tiles = 0;
    CHECK(fdps_saf_blit_frame_tinted(&saf, &frame, pixels, WIDTH, HEIGHT, PITCH, sizeof(pixels),
                                    0, 0, 128, 0, 2, &drawn_tiles) == FDPS_SAF_BLIT_OK);
    CHECK(drawn_tiles == 4);
    CHECK(memcmp(pixels, impact, sizeof(pixels)) == 0);
    puts("fdps_saf: layered blit, palette blend and impact tints preserve clipping, transparency and pitch");
    return 0;
}

static bool tile_checksum(const fdps_saf *saf, uint64_t *digest) {
    size_t width = saf->info.width_field;
    size_t size = width * saf->info.height_field;
    if (size > 16u * 1024u * 1024u) return false;
    uint8_t *pixels = malloc(size);
    if (!pixels) return false;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < saf->info.entries[FDPS_SAF_TILES]; ++i) {
        memset(pixels, 0xa5, size);
        if (fdps_saf_decode_tile(saf, i, pixels, width, size) != 0) {
            free(pixels);
            return false;
        }
        for (size_t p = 0; p < size; ++p) hash = (hash ^ pixels[p]) * UINT64_C(1099511628211);
    }
    free(pixels);
    *digest = hash;
    return true;
}

static int probe(size_t size, bool records) {
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) == -1) return 1;
#endif
    uint8_t *bytes = malloc(size);
    if (!bytes) return 1;
    fdps_saf_info info;
    uint64_t hash = 0;
    bool ok = fread(bytes, 1, size, stdin) == size;
    if (ok && records) {
        fdps_saf saf;
        ok = fdps_saf_open(&saf, bytes, size) == 0 && tile_checksum(&saf, &hash);
        if (ok) info = saf.info;
    } else if (ok) {
        ok = fdps_saf_inspect(&info, bytes, size) == 0;
    }
    if (ok) {
        printf("%u %u %u %u %u %u", (unsigned)info.width_field, (unsigned)info.height_field,
               (unsigned)info.entries[0], (unsigned)info.entries[1],
               (unsigned)info.entries[2], (unsigned)info.entries[3]);
        if (records) printf(" %016" PRIx64, hash);
        puts("");
    }
    free(bytes);
    return !ok;
}

int main(int argc, char **argv) {
    if (argc == 1) return synthetic() || decoded_records() || composited_frame();
    bool records = argc == 3 && !strcmp(argv[1], "--records");
    int size_arg = records ? 2 : 1;
    if (argc != size_arg + 1) return 1;
    char *end;
    unsigned long size = strtoul(argv[size_arg], &end, 10);
    if (!size || *end || size > 16u * 1024u * 1024u) return 1;
    return probe(size, records);
}
