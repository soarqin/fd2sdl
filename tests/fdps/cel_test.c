#include "fdps/cel.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "fdps_cel:%d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static int synthetic(void) {
    const uint8_t source[] = {
        'C', 'E', 'L', 1, 0, 15, 0, 24, 0, 24, 0, 2, 0, 2, 0,
        28, 0, 0, 0, 30, 0, 0, 0, 31, 0, 0, 0,
        0xab, /* 表尾到首帧之间的字节。 */
        3, 4, 5,
    };
    fdps_cel_info info = {0};
    CHECK(fdps_cel_inspect(&info, source, sizeof(source)) == 0);
    CHECK(info.width == 24 && info.height == 24 && info.frames == 2);
    CHECK(info.index_offset == 15 && info.first_frame == 28 && info.format_field == 2);
    for (size_t n = 0; n < sizeof(source); n++)
        CHECK(fdps_cel_inspect(&info, source, n) != 0);
    static const uint8_t invalid[][2] = {
        {5, 14}, {7, 0}, {11, 0}, {13, 3}, {15, 26}, {19, 28}, {23, 30}, {23, 32},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        uint8_t bytes[sizeof(source)];
        memcpy(bytes, source, sizeof(bytes));
        bytes[invalid[i][0]] = invalid[i][1];
        CHECK(fdps_cel_inspect(&info, bytes, sizeof(bytes)) != 0);
        CHECK(info.first_frame == 28 && info.frames == 2);
    }
    puts("fdps_cel: frame index, gap, truncation, and bounds passed");
    return 0;
}

static size_t make_frame(uint8_t *blob, uint8_t kind, const uint8_t *commands, size_t size) {
    const uint8_t header[] = {
        'C', 'E', 'L', 1, 0, 15, 0, 7, 0, 2, 0, 1, 0, kind, 0,
        23, 0, 0, 0, (uint8_t)(23 + size), 0, 0, 0
    };
    memcpy(blob, header, sizeof(header));
    memcpy(blob + sizeof(header), commands, size);
    return sizeof(header) + size;
}

static int decoded_frames(void) {
    const uint8_t fixed[] = {
        0x01, 17, 0x40, 42, 0x80, 0, 0xc1,
        0x41, 61, 0x82, 1, 2, 3
    };
    const uint8_t terminated[] = {
        0x38, 0x81, 0, 215, 0xc1, 254, 0,
        0
    };
    uint8_t blob[64], pixels[18], untouched[18];
    memset(untouched, 0xa5, sizeof(untouched));
    fdps_cel cel = {0};
    size_t size = make_frame(blob, 2, fixed, sizeof(fixed));
    CHECK(fdps_cel_open(&cel, blob, size) == 0 && cel.info.format_field == 2);
    memcpy(pixels, untouched, sizeof(pixels));
    CHECK(fdps_cel_decode(&cel, 1, pixels, 9, sizeof(pixels)) != 0);
    CHECK(fdps_cel_decode(&cel, 0, pixels, 6, sizeof(pixels)) != 0);
    CHECK(fdps_cel_decode(&cel, 0, pixels, 9, 15) != 0);
    CHECK(!memcmp(pixels, untouched, sizeof(pixels)));
    /* 最后一行宽度加上上一行的行距，末行无需额外填充。 */
    CHECK(fdps_cel_decode(&cel, 0, pixels, 9, 16) == 0);
    const uint8_t fixed_pixels[] = {
        17, 17, 0xa5, 42, 0, 0xa5, 0xa5, 0xa5, 0xa5,
        0xa5, 61, 0xa5, 61, 1, 2, 3, 0xa5, 0xa5
    };
    CHECK(!memcmp(pixels, fixed_pixels, sizeof(pixels)));

    memcpy(pixels, untouched, sizeof(pixels));
    for (size_t n = 1; n < sizeof(fixed); ++n) {
        size = make_frame(blob, 2, fixed, n);
        CHECK(fdps_cel_open(&cel, blob, size) == 0);
        CHECK(fdps_cel_decode(&cel, 0, pixels, 9, sizeof(pixels)) != 0);
        CHECK(!memcmp(pixels, untouched, sizeof(pixels)));
    }
    size = make_frame(blob, 2, fixed, sizeof(fixed));
    blob[size - 4] = 0xc4;
    CHECK(fdps_cel_open(&cel, blob, size) == 0);
    CHECK(fdps_cel_decode(&cel, 0, pixels, 9, sizeof(pixels)) != 0);
    CHECK(!memcmp(pixels, untouched, sizeof(pixels)));

    size = make_frame(blob, 1, terminated, sizeof(terminated));
    CHECK(fdps_cel_open(&cel, blob, size) == 0);
    CHECK(fdps_cel_decode(&cel, 0, pixels, 9, sizeof(pixels)) == 0);
    const uint8_t terminated_pixels[] = {
        56, 0, 215, 254, 254, 0xa5, 0xa5, 0xa5, 0xa5,
        0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5
    };
    CHECK(!memcmp(pixels, terminated_pixels, sizeof(pixels)));
    memcpy(pixels, untouched, sizeof(pixels));
    size = make_frame(blob, 1, terminated, sizeof(terminated) - 1u);
    CHECK(fdps_cel_open(&cel, blob, size) == 0);
    CHECK(fdps_cel_decode(&cel, 0, pixels, 9, sizeof(pixels)) != 0);
    CHECK(!memcmp(pixels, untouched, sizeof(pixels)));
    size = make_frame(blob, 1, terminated, sizeof(terminated));
    blob[size++] = 0;
    ++blob[19];
    CHECK(fdps_cel_open(&cel, blob, size) == 0);
    CHECK(fdps_cel_decode(&cel, 0, pixels, 9, sizeof(pixels)) != 0);
    CHECK(!memcmp(pixels, untouched, sizeof(pixels)));
    puts("fdps_cel: both frame encodings, transparency, stride and atomic failure passed");
    return 0;
}

static bool frame_checksum(const fdps_cel *cel, uint64_t *digest) {
    size_t size = (size_t)cel->info.width * cel->info.height;
    if (size > 16u * 1024u * 1024u) return false;
    uint8_t *pixels = malloc(size);
    if (!pixels) return false;
    uint64_t value = UINT64_C(14695981039346656037);
    for (size_t frame = 0; frame < cel->info.frames; ++frame) {
        memset(pixels, 0xa5, size);
        if (fdps_cel_decode(cel, frame, pixels, cel->info.width, size) != 0) {
            fprintf(stderr, "invalid CEL frame %zu\n", frame);
            free(pixels);
            return false;
        }
        for (size_t i = 0; i < size; ++i) value = (value ^ pixels[i]) * UINT64_C(1099511628211);
    }
    free(pixels);
    *digest = value;
    return true;
}

static int probe(size_t size, bool frames) {
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) == -1) return 1;
#endif
    uint8_t *bytes = malloc(size);
    if (!bytes) return 1;
    fdps_cel cel;
    int ok = fread(bytes, 1, size, stdin) == size &&
        fdps_cel_open(&cel, bytes, size) == 0;
    uint64_t digest;
    if (ok && frames) ok = frame_checksum(&cel, &digest);
    if (ok) {
        const fdps_cel_info *info = &cel.info;
        printf("%u %u %u %u %zu %zu", (unsigned)info->width, (unsigned)info->height,
               (unsigned)info->frames, (unsigned)info->format_field,
               info->index_offset, info->first_frame);
        if (frames) printf(" %016" PRIx64, digest);
        puts("");
    }
    free(bytes);
    return !ok;
}

int main(int argc, char **argv) {
    if (argc == 1) return synthetic() || decoded_frames();
    bool frames = argc == 3 && !strcmp(argv[1], "--frames");
    int size_arg = frames ? 2 : 1;
    if (argc != size_arg + 1) return 1;
    char *end;
    unsigned long size = strtoul(argv[size_arg], &end, 10);
    if (!size || *end || size > 16u * 1024u * 1024u) return 1;
    return probe(size, frames);
}
