#ifndef FD_GLYPH16_H
#define FD_GLYPH16_H

#include <stddef.h>
#include <stdint.h>

#define FD_GLYPH16_SIZE 32u

/* 借用目的缓冲区。width > 0 时逐点按矩形裁切，否则使用线性 offset。 */
typedef struct {
    uint8_t *pixels;
    size_t size;
    uint16_t stride;
    int x, y, width, height;
    int64_t offset;
} fd_glyph16_target;

/* 越过缓冲区或字模截断时返回 -1，保留此前写入的像素。 */
int fd_glyph16_clear(const fd_glyph16_target *target, uint8_t bg);
int fd_glyph16_draw(const fd_glyph16_target *target, const uint8_t *glyph,
                    size_t glyph_size, uint8_t fg, uint8_t shadow);

#endif
