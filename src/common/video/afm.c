/* AFM V1.00：帧布局依据 animation_play @0x20421（原登记 FUN_0001db69），
 * 指令依据 FD2 中的 anim_exec_bytecode @0x36ff4（原登记 FUN_0003473c）。 */
#include "afm.h"

#include <string.h>

enum { AFM_HEADER_BYTES = 0xad, AFM_FRAME_HEADER_BYTES = 8 };

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

int fd_afm_open(fd_afm_reader *reader, const uint8_t *data, size_t size,
                uint16_t width, uint16_t height) {
    size_t pixels = (size_t)width * height;
    if (!reader || !data || !pixels || size < AFM_HEADER_BYTES ||
        memcmp(data, "AFM - Animation File Manager", 28) ||
        read_le16(data + 0xa7) != width || read_le16(data + 0xa9) != height ||
        read_le16(data + 0xab) != pixels)
        return -1;
    *reader = (fd_afm_reader){data + AFM_HEADER_BYTES, size - AFM_HEADER_BYTES, pixels,
                             read_le16(data + 0xa5)};
    return 0;
}

/* 独立影片头字段见 docs/fdps/data-formats.md 的 AFM 样本核验。 */
int fd_afm_fixed_rate(const fd_afm_reader *reader, uint32_t *rate) {
    if (!reader || !rate || !reader->next || !reader->frames_left ||
        reader->remaining < AFM_FRAME_HEADER_BYTES) return -1;
    const uint8_t *next = reader->next;
    const uint8_t *encoded_rate = next + 4;
    uint32_t fps = (uint32_t)read_le16(encoded_rate) |
                   ((uint32_t)read_le16(encoded_rate + 2) << 16);
    if (!fps) return -1;
    size_t remaining = reader->remaining;
    for (uint16_t frames = reader->frames_left; frames; --frames) {
        if (remaining < AFM_FRAME_HEADER_BYTES || memcmp(next + 4, encoded_rate, 4)) return -1;
        size_t span = AFM_FRAME_HEADER_BYTES + (size_t)read_le16(next);
        if (span > remaining) return -1;
        next += span;
        remaining -= span;
    }
    if (remaining) return -1;
    *rate = fps;
    return 0;
}

static int decode_rle(uint8_t *dst, size_t dst_len, const uint8_t *src, size_t len, size_t *pos) {
    /* FUN_0003466c 与 FUN_000345ad 使用同一编码，run 次数为低 6 位。 */
    size_t out = 0;
    while (out < dst_len) {
        if (*pos >= len) return -1;
        uint8_t c = src[(*pos)++];
        if ((c & 0xc0) == 0xc0) {
            size_t count = c & 0x3f;
            if (*pos >= len || count > dst_len - out) return -1;
            memset(dst + out, src[(*pos)++], count);
            out += count;
        } else {
            dst[out++] = c;
        }
    }
    return 0;
}

static int decode_frame(uint8_t *pixels, size_t pixel_count,
                        void (*set_palette)(void *, const uint8_t[FD_AFM_PALETTE_BYTES]), void *userdata,
                        const uint8_t *data, size_t len, uint16_t command_count) {
    size_t pos = 0;
    for (uint16_t cmd = 0; cmd < command_count; ++cmd) {
        if (pos >= len) return -1;
        switch (data[pos++]) {
        case 0:
            break;
        case 1:
            /* FUN_0003459f：直接写入 0x300 字节调色板。 */
            if (len - pos < FD_AFM_PALETTE_BYTES) return -1;
            set_palette(userdata, data + pos);
            pos += FD_AFM_PALETTE_BYTES;
            break;
        case 2: {
            uint8_t palette[FD_AFM_PALETTE_BYTES];
            if (decode_rle(palette, sizeof(palette), data, len, &pos) != 0) return -1;
            set_palette(userdata, palette);
            break;
        }
        case 4:
            /* FUN_00034628：单字节填充整块显存。 */
            if (pos >= len) return -1;
            memset(pixels, data[pos++], pixel_count);
            break;
        case 5:
            /* FUN_00034650：直接复制整块显存。 */
            if (len - pos < pixel_count) return -1;
            memcpy(pixels, data + pos, pixel_count);
            pos += pixel_count;
            break;
        case 6:
            if (decode_rle(pixels, pixel_count, data, len, &pos) != 0) return -1;
            break;
        case 7: {
            /* FUN_000346b1：count 个 (offset:u16, value:u8)。 */
            if (len - pos < 2) return -1;
            uint16_t count = read_le16(data + pos);
            pos += 2;
            for (uint16_t i = 0; i < count; ++i) {
                if (len - pos < 3) return -1;
                uint16_t off = read_le16(data + pos);
                uint8_t value = data[pos + 2];
                pos += 3;
                if (off < pixel_count) pixels[off] = value;
            }
            break;
        }
        case 8: {
            /* FUN_000346ca：count 个 (offset:u16, run:u8, value:u8)。 */
            if (len - pos < 2) return -1;
            uint16_t count = read_le16(data + pos);
            pos += 2;
            for (uint16_t i = 0; i < count; ++i) {
                if (len - pos < 4) return -1;
                uint16_t off = read_le16(data + pos);
                size_t run = data[pos + 2];
                uint8_t value = data[pos + 3];
                pos += 4;
                if (off < pixel_count) {
                    if (run > pixel_count - off) run = pixel_count - off;
                    memset(pixels + off, value, run);
                }
            }
            break;
        }
        case 9: {
            /* FUN_000346f4：count 个 (offset:u16, len:u8, literal[len])。 */
            if (len - pos < 2) return -1;
            uint16_t count = read_le16(data + pos);
            pos += 2;
            for (uint16_t i = 0; i < count; ++i) {
                if (len - pos < 3) return -1;
                uint16_t off = read_le16(data + pos);
                size_t run = data[pos + 2];
                pos += 3;
                if (len - pos < run) return -1;
                if (off < pixel_count) {
                    size_t available = pixel_count - off;
                    memcpy(pixels + off, data + pos, run < available ? run : available);
                }
                pos += run;
            }
            break;
        }
        default:
            return -1;
        }
    }
    return pos == len ? 0 : -1;
}

int fd_afm_next(fd_afm_reader *reader, uint8_t *pixels, size_t capacity,
                void (*set_palette)(void *, const uint8_t[FD_AFM_PALETTE_BYTES]), void *userdata) {
    if (!reader || !reader->frames_left || reader->remaining < AFM_FRAME_HEADER_BYTES ||
        !pixels || capacity < reader->pixels || !set_palette)
        return -1;
    uint16_t length = read_le16(reader->next);
    uint16_t commands = read_le16(reader->next + 2);
    size_t span = AFM_FRAME_HEADER_BYTES + (size_t)length;
    if (span > reader->remaining ||
        decode_frame(pixels, reader->pixels, set_palette, userdata,
                     reader->next + AFM_FRAME_HEADER_BYTES, length, commands) != 0)
        return -1;
    reader->next += span;
    reader->remaining -= span;
    --reader->frames_left;
    return 0;
}
