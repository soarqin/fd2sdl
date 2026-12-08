/* 16×16 字模和阴影写序，依据 font_glyph_blit_16x16 @0x4ed7a
 *（原登记 FUN_0004c4c2）。 */

#include "glyph16.h"

static int put_pixel(const fd_glyph16_target *target, int col, int row, uint8_t color) {
    int64_t at;
    if (target->width > 0) {
        int64_t x = (int64_t)target->x + col;
        int64_t y = (int64_t)target->y + row;
        if (x < 0 || x >= target->width || y < 0 || y >= target->height)
            return 0;
        at = y * target->stride + x;
    } else {
        int64_t delta = (int64_t)row * target->stride + col;
        if ((delta > 0 && target->offset > INT64_MAX - delta) ||
            (delta < 0 && target->offset < INT64_MIN - delta))
            return -1;
        at = target->offset + delta;
    }
    if (at < 0 || (uint64_t)at >= target->size) return -1;
    target->pixels[(size_t)at] = color;
    return 0;
}

int fd_glyph16_clear(const fd_glyph16_target *target, uint8_t bg) {
    if (!target || !target->pixels) return -1;
    for (int row = 0; row < 16; row++)
        for (int col = 0; col < 16; col++)
            if (put_pixel(target, col, row, bg) != 0) return -1;
    return 0;
}

int fd_glyph16_draw(const fd_glyph16_target *target, const uint8_t *glyph,
                    size_t glyph_size, uint8_t fg, uint8_t shadow) {
    if (!target || !target->pixels || !glyph) return -1;
    for (int row = 0; row < 16; row++) {
        size_t source = 2u * (size_t)row;
        if (source + 2u > glyph_size) return -1;
        uint16_t bits = (uint16_t)(((uint16_t)glyph[source] << 8) | glyph[source + 1u]);
        for (int col = 0; col < 16; col++) {
            if (bits & 0x8000u) {
                /* 主色、左下阴影、正下阴影。颜色 0 同样写入。 */
                if (put_pixel(target, col, row, fg) != 0 ||
                    put_pixel(target, col - 1, row + 1, shadow) != 0 ||
                    put_pixel(target, col, row + 1, shadow) != 0) return -1;
            }
            bits <<= 1;
        }
    }
    return 0;
}
