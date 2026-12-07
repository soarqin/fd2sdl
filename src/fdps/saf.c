/* SAF 6：FDPS.EXE 的帧入口 sub_14140（LE VA 0x14140）、网格与图块入口
 * sub_13FD0、sub_13ED0（LE VA 0x13fd0、0x13ed0），音效入口 sub_142D0（LE VA 0x142d0）。
 * 混色依据调色表生成 sub_2AF60 @0x2af60、最近色查询 sub_2B1B0 @0x2b1b0
 * 与 RLE 混色绘制 sub_5761B @0x5761b。 */
#include "saf.h"
#include "common/video/indexed_rle.h"
#include "common/video/palette.h"

#include <limits.h>
#include <string.h>

enum {
    HEADER_SIZE = 52, SECTION_TABLE = 12, SECTION_STRIDE = 10,
    FRAME_HEADER = 10, LAYER_STRIDE = 13, GRID_HEADER = 4, SAMPLE_HEADER = 8
};

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)read_le16(p) | ((uint32_t)read_le16(p + 2) << 16);
}

static int16_t read_signed_le16(const uint8_t *p) {
    int32_t value = read_le16(p);
    return (int16_t)(value <= INT16_MAX ? value : value - 0x10000);
}

static int read_index(fdps_saf_info *out, const uint8_t *data, size_t size) {
    if (!out || !data || size < HEADER_SIZE || size > UINT32_MAX ||
        memcmp(data, "SAF\x06\0", 5) || read_le16(data + 5) != HEADER_SIZE || data[11])
        return -1;

    fdps_saf_info info = {.width_field = read_le16(data + 7), .height_field = read_le16(data + 9)};
    if (!info.width_field || !info.height_field) return -1;
    size_t next = HEADER_SIZE;
    for (size_t i = 0; i < FDPS_SAF_SECTION_COUNT; i++) {
        const uint8_t *section = data + SECTION_TABLE + SECTION_STRIDE * i;
        uint16_t count = read_le16(section);
        uint32_t offset = read_le32(section + 2);
        uint32_t length = read_le32(section + 6);
        if (offset != next || length > size - next || (!count && length)) return -1;
        next += length;
        size_t table_size = 4u * (size_t)count;
        if (count && table_size >= length) return -1;
        size_t first = offset + table_size;
        size_t previous = 0;
        for (size_t j = 0; j < count; j++) {
            uint32_t entry = read_le32(data + offset + 4u * j);
            if ((j ? entry <= previous : entry != first) || entry >= next) return -1;
            previous = entry;
        }
        info.entries[i] = count;
    }
    if (next != size) return -1;
    *out = info;
    return 0;
}

typedef struct {
    const uint8_t *bytes;
    size_t size;
} saf_record;

static saf_record record_at(const fdps_saf *saf, size_t section, size_t index) {
    if (!saf || !saf->data || index >= saf->info.entries[section]) return (saf_record){0};
    const uint8_t *descriptor = saf->data + SECTION_TABLE + SECTION_STRIDE * section;
    uint32_t start = read_le32(descriptor + 2);
    const uint8_t *entry = saf->data + start + 4u * index;
    uint32_t offset = read_le32(entry);
    uint32_t end = index + 1u < saf->info.entries[section]
        ? read_le32(entry + 4) : start + read_le32(descriptor + 6);
    return (saf_record){.bytes = saf->data + offset, .size = end - offset};
}

static int check_frame(const fdps_saf_info *info, saf_record record) {
    if (record.size < FRAME_HEADER) return -1;
    unsigned layers = read_le16(record.bytes + 8);
    if (layers > INT16_MAX || record.size - FRAME_HEADER != LAYER_STRIDE * layers ||
        read_signed_le16(record.bytes) >= info->entries[FDPS_SAF_SAMPLES]) return -1;

    const uint8_t *layer = record.bytes + FRAME_HEADER;
    for (unsigned i = 0; i < layers; ++i, layer += LAYER_STRIDE) {
        if (read_le16(layer) >= info->entries[FDPS_SAF_GRIDS] || layer[6] > 1 ||
            (layer[6] == 1 && read_le16(layer + 7) > 16)) return -1;
    }
    return 0;
}

static int check_grid(const fdps_saf_info *info, saf_record record) {
    if (record.size < GRID_HEADER) return -1;
    int columns = read_signed_le16(record.bytes);
    int rows = read_signed_le16(record.bytes + 2);
    if (columns < 1 || rows < 1 || record.size - GRID_HEADER != 2u * (size_t)columns * (size_t)rows)
        return -1;

    for (size_t i = GRID_HEADER; i < record.size; i += 2) {
        if (read_signed_le16(record.bytes + i) >= info->entries[FDPS_SAF_TILES]) return -1;
    }
    return 0;
}

static int check_sample(saf_record record) {
    if (record.size <= SAMPLE_HEADER) return -1;
    unsigned channels = record.bytes[0];
    unsigned bits = record.bytes[1];
    size_t length = record.size - SAMPLE_HEADER;
    if ((channels != 1 && channels != 2) || (bits != 8 && bits != 16) ||
        !read_le16(record.bytes + 2) || length != read_le32(record.bytes + 4) ||
        length % (channels * (bits / 8u))) return -1;
    return 0;
}

int fdps_saf_inspect(fdps_saf_info *out, const uint8_t *data, size_t size) {
    return read_index(out, data, size);
}

int fdps_saf_open(fdps_saf *out, const uint8_t *data, size_t size) {
    fdps_saf saf = {.data = data, .size = size};
    if (!out || read_index(&saf.info, data, size) != 0) return -1;

    const unsigned width = saf.info.width_field, height = saf.info.height_field;
    for (size_t i = 0; i < saf.info.entries[FDPS_SAF_FRAMES]; ++i) {
        if (check_frame(&saf.info, record_at(&saf, FDPS_SAF_FRAMES, i)) != 0) return -1;
    }
    for (size_t i = 0; i < saf.info.entries[FDPS_SAF_GRIDS]; ++i) {
        if (check_grid(&saf.info, record_at(&saf, FDPS_SAF_GRIDS, i)) != 0) return -1;
    }
    for (size_t i = 0; i < saf.info.entries[FDPS_SAF_TILES]; ++i) {
        saf_record record = record_at(&saf, FDPS_SAF_TILES, i);
        if (fd_indexed_rle_read_frame(NULL, width, (int)width, (int)height, record.bytes, record.size) != record.size)
            return -1;
    }
    for (size_t i = 0; i < saf.info.entries[FDPS_SAF_SAMPLES]; ++i) {
        if (check_sample(record_at(&saf, FDPS_SAF_SAMPLES, i)) != 0) return -1;
    }
    *out = saf;
    return 0;
}

int fdps_saf_read_frame(const fdps_saf *saf, size_t index, fdps_saf_frame *out) {
    const uint8_t *frame = record_at(saf, FDPS_SAF_FRAMES, index).bytes;
    if (!out || !frame) return -1;
    *out = (fdps_saf_frame){.layers = frame + FRAME_HEADER, .layer_count = read_le16(frame + 8),
                            .sample_index = read_signed_le16(frame), .duration_ticks = read_signed_le16(frame + 2),
                            .arena_entry_frames = frame[4], .impact = frame[5]};
    return 0;
}

int fdps_saf_read_layer(const fdps_saf_frame *frame, size_t index, fdps_saf_layer *out) {
    if (!out || !frame || !frame->layers || index >= frame->layer_count) return -1;
    const uint8_t *layer = frame->layers + LAYER_STRIDE * index;
    *out = (fdps_saf_layer){.grid_index = read_le16(layer), .x = read_signed_le16(layer + 2),
                           .y = read_signed_le16(layer + 4), .draw_mode = layer[6],
                           .draw_parameter = read_signed_le16(layer + 7)};
    return 0;
}

int fdps_saf_read_grid(const fdps_saf *saf, size_t index, fdps_saf_grid *out) {
    const uint8_t *grid = record_at(saf, FDPS_SAF_GRIDS, index).bytes;
    if (!out || !grid) return -1;
    *out = (fdps_saf_grid){.tiles = grid + GRID_HEADER, .columns = read_le16(grid), .rows = read_le16(grid + 2)};
    return 0;
}

int fdps_saf_grid_tile(const fdps_saf_grid *grid, size_t column, size_t row, int16_t *out) {
    if (!out || !grid || !grid->tiles || column >= grid->columns || row >= grid->rows) return -1;
    *out = read_signed_le16(grid->tiles + 2u * (row * grid->columns + column));
    return 0;
}

int fdps_saf_read_sample(const fdps_saf *saf, size_t index, fdps_saf_sample *out) {
    saf_record record = record_at(saf, FDPS_SAF_SAMPLES, index);
    if (!out || !record.bytes) return -1;
    const uint8_t *sample = record.bytes;
    *out = (fdps_saf_sample){.pcm = sample + SAMPLE_HEADER, .byte_count = record.size - SAMPLE_HEADER,
                            .sample_rate = read_le16(sample + 2), .channels = sample[0], .bits_per_sample = sample[1]};
    return 0;
}

int fdps_saf_decode_tile(const fdps_saf *saf, size_t index, uint8_t *pixels, size_t pitch, size_t capacity) {
    saf_record record = record_at(saf, FDPS_SAF_TILES, index);
    if (!record.bytes || !pixels) return -1;
    uint16_t width = saf->info.width_field, height = saf->info.height_field;
    if (pitch < width || capacity < width || (height - 1u) > (capacity - width) / pitch) return -1;
    return fd_indexed_rle_read_frame(pixels, pitch, width, height, record.bytes, record.size) == record.size ? 0 : -1;
}

int fdps_saf_palette_init(fdps_saf_palette *out, const uint8_t *rgb, size_t size) {
    if (!out || !rgb || size < FD2_PALETTE_SIZE) return -1;
    for (size_t i = 0; i < FD2_PALETTE_SIZE; ++i) if (rgb[i] > 63) return -1;

    fdps_saf_palette palette;
    for (size_t i = 0; i < 256; ++i) {
        const uint8_t *color = rgb + i * 3;
        palette.packed[i] = ((uint32_t)(color[0] >> 2) << 16) |
                            ((uint32_t)(color[1] >> 2) << 8) | (uint32_t)(color[2] >> 2);
    }

    /* 查表键的高、中、低半字节依次为绿、红、蓝。最近色在原 6 位色空间比较。 */
    for (int key = 0; key < 4096; ++key) {
        int r = ((key >> 4) & 15) * 4;
        int g = (key >> 8) * 4;
        int b = (key & 15) * 4;
        int best_distance = INT_MAX;
        uint8_t best = 0;
        for (size_t i = 0; i < 256; ++i) {
            const uint8_t *color = rgb + i * 3;
            int dr = r - color[0], dg = g - color[1], db = b - color[2];
            int distance = dr * dr + dg * dg + db * db;
            if (distance < best_distance) {
                best_distance = distance;
                best = (uint8_t)i;
            }
        }
        palette.nearest[key] = best;
    }
    *out = palette;
    return 0;
}

typedef struct {
    const fdps_saf_palette *palette;
    uint32_t source_weight;
} saf_blend;

typedef struct {
    uint8_t base, mask;
    unsigned phase;
} saf_tint;

uint8_t fdps_saf_palette_mix(const fdps_saf_palette *palette, uint8_t source, uint8_t destination,
                            unsigned source_weight) {
    /* 每个分量的加权和至多为 240，三个字节之间不会进位。 */
    uint32_t sum = palette->packed[source] * source_weight +
                   palette->packed[destination] * (16u - source_weight);
    uint32_t mixed = (sum >> 4) & UINT32_C(0x0f0f0f);
    return palette->nearest[(mixed & UINT32_C(0xffff)) | (mixed >> 12)];
}

static uint8_t blend_pixel(const void *context, uint8_t source, uint8_t destination) {
    const saf_blend *blend = context;
    return fdps_saf_palette_mix(blend->palette, source, destination, blend->source_weight);
}

/* sub_568DB @0x568db 分派模式 3。sub_56BB7 @0x56bb7 对有色像素加相位并按位取色。 */
static uint8_t tint_pixel(const void *context, uint8_t source, uint8_t destination) {
    const saf_tint *tint = context;
    (void)destination;
    return (uint8_t)(tint->base + ((source + tint->phase) & tint->mask));
}

static fdps_saf_blit_result blit_frame(const fdps_saf *saf, const fdps_saf_frame *frame,
                                      uint8_t *pixels, int width, int height, size_t pitch, size_t capacity,
                                      int origin_x, int origin_y, const fdps_saf_palette *palette, int weight,
                                      const saf_tint *tint, size_t *drawn_tiles, size_t *blended_tiles) {
    if (!saf || !saf->data || !frame || !pixels || width <= 0 || height <= 0 ||
        pitch < (size_t)width || capacity < (size_t)width ||
        (size_t)(height - 1) > (capacity - (size_t)width) / pitch)
        return FDPS_SAF_BLIT_INVALID;

    int tile_width = saf->info.width_field, tile_height = saf->info.height_field;
    size_t tiles = 0, blended = 0;
    for (size_t i = 0; i < frame->layer_count; ++i) {
        fdps_saf_layer layer;
        if (fdps_saf_read_layer(frame, i, &layer) != 0 || layer.grid_index >= saf->info.entries[FDPS_SAF_GRIDS])
            return FDPS_SAF_BLIT_INVALID;
        if (!tint && (weight >= 0 || layer.draw_mode == 1) && !palette) return FDPS_SAF_BLIT_NEEDS_PALETTE;
    }

    for (size_t i = 0; i < frame->layer_count; ++i) {
        fdps_saf_layer layer;
        fdps_saf_grid grid;
        if (fdps_saf_read_layer(frame, i, &layer) != 0 || fdps_saf_read_grid(saf, layer.grid_index, &grid) != 0)
            return FDPS_SAF_BLIT_INVALID;

        saf_blend blend = {.palette = palette,
                           .source_weight = (uint32_t)(weight >= 0 ? weight : layer.draw_parameter)};
        fd_indexed_rle_mix_pixel mix = weight >= 0 || layer.draw_mode == 1 ? blend_pixel : NULL;
        const void *context = &blend;
        if (tint) {
            mix = tint_pixel;
            context = tint;
        }
        int64_t x = (int64_t)origin_x + layer.x, y = (int64_t)origin_y + layer.y;
        int64_t left = x < 0 ? 0 : x, top = y < 0 ? 0 : y;
        int64_t right = x + (int64_t)grid.columns * tile_width;
        int64_t bottom = y + (int64_t)grid.rows * tile_height;
        if (right > width) right = width;
        if (bottom > height) bottom = height;
        if (left >= right || top >= bottom) continue;

        size_t first_column = (size_t)((left - x) / tile_width);
        size_t first_row = (size_t)((top - y) / tile_height);
        size_t end_column = (size_t)((right - x - 1) / tile_width + 1);
        size_t end_row = (size_t)((bottom - y - 1) / tile_height + 1);
        const size_t layer_start = tiles;
        for (size_t row = first_row; row < end_row; ++row) {
            int64_t tile_y = y + (int64_t)row * tile_height;
            int64_t py = tile_y < top ? top : tile_y;
            int64_t end_y = tile_y + tile_height < bottom ? tile_y + tile_height : bottom;
            for (size_t column = first_column; column < end_column; ++column) {
                int16_t tile;
                if (fdps_saf_grid_tile(&grid, column, row, &tile) != 0) return FDPS_SAF_BLIT_INVALID;
                if (tile < 0) continue;

                int64_t tile_x = x + (int64_t)column * tile_width;
                int64_t px = tile_x < left ? left : tile_x;
                int64_t end_x = tile_x + tile_width < right ? tile_x + tile_width : right;
                fd_indexed_rle_region region = {(int)(px - tile_x), (int)(py - tile_y),
                                                (int)(end_x - px), (int)(end_y - py)};
                saf_record record = record_at(saf, FDPS_SAF_TILES, (size_t)tile);
                uint8_t *destination = pixels + (size_t)py * pitch + (size_t)px;
                if (!record.bytes || fd_indexed_rle_read_region(destination, pitch, tile_width, tile_height,
                                                               region, record.bytes, record.size, mix, context) !=
                    record.size)
                    return FDPS_SAF_BLIT_INVALID;
                ++tiles;
            }
        }
        if (mix == blend_pixel) blended += tiles - layer_start;
    }
    if (drawn_tiles) *drawn_tiles = tiles;
    if (blended_tiles) *blended_tiles = blended;
    return FDPS_SAF_BLIT_OK;
}

fdps_saf_blit_result fdps_saf_blit_frame(const fdps_saf *saf, const fdps_saf_frame *frame,
                                        uint8_t *pixels, int width, int height, size_t pitch, size_t capacity,
                                        int origin_x, int origin_y, const fdps_saf_palette *palette) {
    return fdps_saf_blit_frame_counted(saf, frame, pixels, width, height, pitch, capacity,
                                      origin_x, origin_y, palette, NULL, NULL);
}

fdps_saf_blit_result fdps_saf_blit_frame_counted(const fdps_saf *saf, const fdps_saf_frame *frame,
                                                uint8_t *pixels, int width, int height, size_t pitch, size_t capacity,
                                                int origin_x, int origin_y, const fdps_saf_palette *palette,
                                                size_t *drawn_tiles, size_t *blended_tiles) {
    return blit_frame(saf, frame, pixels, width, height, pitch, capacity, origin_x, origin_y,
                      palette, -1, NULL, drawn_tiles, blended_tiles);
}

fdps_saf_blit_result fdps_saf_blit_frame_mixed(const fdps_saf *saf, const fdps_saf_frame *frame,
                                              uint8_t *pixels, int width, int height, size_t pitch, size_t capacity,
                                              int origin_x, int origin_y, const fdps_saf_palette *palette,
                                              unsigned source_weight) {
    if (source_weight > 16) return FDPS_SAF_BLIT_INVALID;
    return blit_frame(saf, frame, pixels, width, height, pitch, capacity,
                      origin_x, origin_y, palette, (int)source_weight, NULL, NULL, NULL);
}

fdps_saf_blit_result fdps_saf_blit_frame_tinted(const fdps_saf *saf, const fdps_saf_frame *frame,
                                               uint8_t *pixels, int width, int height, size_t pitch, size_t capacity,
                                               int origin_x, int origin_y, uint8_t base, unsigned phase, uint8_t mask,
                                               size_t *drawn_tiles) {
    const saf_tint tint = {base, mask, phase};
    return blit_frame(saf, frame, pixels, width, height, pitch, capacity, origin_x, origin_y,
                      NULL, -1, &tint, drawn_tiles, NULL);
}
