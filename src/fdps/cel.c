/* CEL 1.00：索引和格式 1 依据样本，格式 2 依据 FDPS.EXE 的 sub_56A0D（LE VA 0x56a0d）。
 * 范围与样本见 docs/fdps/data-formats.md。 */
#include "cel.h"
#include "common/video/indexed_rle.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)read_le16(p) | ((uint32_t)read_le16(p + 2) << 16);
}

enum { HEADER_SIZE = 15, INDEX_STRIDE = 4 };

static int parse_header(fdps_cel_info *out, const uint8_t *data, size_t size) {
    if (size < HEADER_SIZE || size > UINT32_MAX || memcmp(data, "CEL\x01\0", 5) != 0) return -1;
    fdps_cel_info info = {
        .index_offset = read_le16(data + 5),
        .width = read_le16(data + 7), .height = read_le16(data + 9),
        .frames = read_le16(data + 11), .format_field = read_le16(data + 13),
    };
    if (!info.width || !info.height || !info.frames ||
        (info.format_field != 1 && info.format_field != 2) ||
        info.index_offset < HEADER_SIZE || info.index_offset > size ||
        (size_t)info.frames + 1u > (size - info.index_offset) / INDEX_STRIDE)
        return -1;
    *out = info;
    return 0;
}

static int parse_index(fdps_cel_info *info, const uint8_t *index, size_t size) {
    uint32_t previous = read_le32(index);
    size_t table_end = info->index_offset + INDEX_STRIDE * ((size_t)info->frames + 1u);
    /* 部分安装地图的帧索引表与帧体之间有额外区域。 */
    if (previous < table_end || previous >= size) return -1;
    info->first_frame = previous;
    for (size_t i = 1; i <= info->frames; i++) {
        uint32_t offset = read_le32(index + INDEX_STRIDE * i);
        if (offset <= previous || offset > size) return -1;
        previous = offset;
    }
    return previous == size ? 0 : -1;
}

int fdps_cel_open(fdps_cel *out, const uint8_t *data, size_t size) {
    fdps_cel_info info;
    if (!out || !data || parse_header(&info, data, size) != 0 ||
        parse_index(&info, data + info.index_offset, size) != 0) return -1;
    *out = (fdps_cel){.info = info, .data = data};
    return 0;
}

int fdps_cel_inspect(fdps_cel_info *out, const uint8_t *data, size_t size) {
    fdps_cel cel;
    if (!out || fdps_cel_open(&cel, data, size) != 0) return -1;
    *out = cel.info;
    return 0;
}

int fdps_cel_inspect_file(fdps_cel_info *out, FILE *file, size_t size) {
    if (!out || !file || size < HEADER_SIZE) return -1;
    long start = ftell(file);
    uint8_t header[HEADER_SIZE];
    fdps_cel_info info;
    if (start < 0 || size > (size_t)(LONG_MAX - start) ||
        fread(header, 1, sizeof(header), file) != sizeof(header) ||
        parse_header(&info, header, size) != 0) return -1;

    size_t bytes = INDEX_STRIDE * ((size_t)info.frames + 1u);
    uint8_t *index = malloc(bytes);
    if (!index) return -1;
    int result = -1;
    if (fseek(file, start + (long)info.index_offset, SEEK_SET) == 0 &&
        fread(index, 1, bytes, file) == bytes)
        result = parse_index(&info, index, size);
    free(index);
    if (!result) *out = info;
    return result;
}

static size_t read_terminated_rows(uint8_t *dst, size_t pitch, int width, int height,
                                    const uint8_t *src, size_t size) {
    size_t offset = 0;
    for (int y = 0; y < height; ++y) {
        uint8_t *row = dst ? dst + (size_t)y * pitch : NULL;
        size_t x = 0;
        for (;;) {
            if (offset == size) return 0;
            uint8_t code = src[offset++];
            if (!code) break;
            size_t count = code < 0x80 ? 1 : (code & 0x3f) + 1;
            if (count > (size_t)width - x) return 0;
            if (code < 0x80) {
                if (row) row[x] = code;
            } else if (code < 0xc0) {
                if (count > size - offset) return 0;
                if (row) memcpy(row + x, src + offset, count);
                offset += count;
            } else {
                if (offset == size) return 0;
                if (row) memset(row + x, src[offset], count);
                ++offset;
            }
            x += count;
        }
    }
    return offset;
}

int fdps_cel_decode_mixed(const fdps_cel *cel, size_t frame, uint8_t *pixels, size_t pitch, size_t capacity,
                          fd_indexed_rle_mix_pixel mix, const void *context) {
    if (!cel || !cel->data || !pixels || frame >= cel->info.frames) return -1;
    const fdps_cel_info *info = &cel->info;
    if (mix && info->format_field != 2) return -1;
    size_t width = info->width;
    if (pitch < width || capacity < width || (info->height - 1u) > (capacity - width) / pitch)
        return -1;
    const uint8_t *index = cel->data + info->index_offset + INDEX_STRIDE * frame;
    uint32_t from = read_le32(index);
    size_t span = read_le32(index + INDEX_STRIDE) - from;
    const uint8_t *source = cel->data + from;
    size_t (*read_frame)(uint8_t *, size_t, int, int, const uint8_t *, size_t) =
        info->format_field == 1 ? read_terminated_rows : fd_indexed_rle_read_frame;
    /* 先检查整帧，避免后续损坏行让目标只更新一部分。 */
    if (read_frame(NULL, pitch, info->width, info->height, source, span) != span) return -1;
    if (mix) {
        fd_indexed_rle_region region = {0, 0, info->width, info->height};
        return fd_indexed_rle_read_region(pixels, pitch, info->width, info->height, region,
                                           source, span, mix, context) == span ? 0 : -1;
    }
    return read_frame(pixels, pitch, info->width, info->height, source, span) == span ? 0 : -1;
}

int fdps_cel_decode(const fdps_cel *cel, size_t frame, uint8_t *pixels, size_t pitch, size_t capacity) {
    return fdps_cel_decode_mixed(cel, frame, pixels, pitch, capacity, NULL, NULL);
}

/* sub_56A0D @0x56a0d 和 sub_57793 @0x57793 的循环分别执行普通绘制和选区染色。
 * 模式 10 对透明段的原有像素也做混色，不能以固定增量替代。周期按末关原版实测校准。 */
int fdps_cel_frame_work(const fdps_cel *cel, size_t frame, fdps_cel_raster_work *out) {
    if (!cel || !out || !cel->data || frame >= cel->info.frames || cel->info.format_field != 2) return -1;
    const unsigned width = cel->info.width, height = cel->info.height;
    if (!width || !height || width > UINT_MAX / 64u / height) return -1;
    const uint8_t *index = cel->data + cel->info.index_offset + INDEX_STRIDE * frame;
    const uint32_t from = read_le32(index);
    const size_t span = read_le32(index + INDEX_STRIDE) - from;
    const uint8_t *source = cel->data + from;
    if (fd_indexed_rle_read_frame(NULL, width, width, height, source, span) != span) return -1;

    /* sub_568DB @0x568db 分派模式 0、9、10、11。混色写入按编码段的原指令循环计时。 */
    static const unsigned plain_run[] = {22, 17, 17, 12}, plain_pixel[] = {1, 3, 1, 0};
    static const unsigned mix_run[] = {21, 18, 15, 12}, mix_pixel[] = {17, 18, 21, 0};
    static const unsigned tint_run[] = {31, 26, 15, 11}, tint_pixel[] = {1, 3, 18, 16};
    static const unsigned recolor_run[] = {30, 26, 15, 12}, recolor_pixel[] = {1, 3, 16, 0};
    const unsigned rows = 4 * height;
    fdps_cel_raster_work work = {.plain = rows, .mixed = rows, .tinted = rows + 210, .recolored = rows};
    unsigned column = 0;
    for (size_t i = 0; i < span;) {
        const uint8_t code = source[i++];
        const unsigned operation = code >> 6, count = (code & 0x3fu) + 1u;
        i += operation < 2 ? 1u : operation == 2 ? count : 0u;
        column += operation == 1 ? count * 2u : count;
        const unsigned row_jump = (column == width && operation != 3);
        work.plain += plain_run[operation] + plain_pixel[operation] * count + row_jump;
        work.mixed += mix_run[operation] + mix_pixel[operation] * count + row_jump;
        work.tinted += tint_run[operation] + tint_pixel[operation] * count + row_jump;
        work.recolored += recolor_run[operation] + recolor_pixel[operation] * count + row_jump;
        if (column == width) column = 0;
    }
    *out = work;
    return 0;
}
