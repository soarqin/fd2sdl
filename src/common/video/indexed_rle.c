/* 行定宽索引 RLE：FD2 blit_image_clipped @0x4e98d（FUN_0004c0d5）
 * 与 FDPS.EXE 无调色变换的绘制入口 sub_56A0D（LE VA 0x56a0d）。 */
#include "indexed_rle.h"

#include <string.h>

size_t fd_indexed_rle_read_region(uint8_t *dst, size_t pitch, int width, int height,
                                  fd_indexed_rle_region region, const uint8_t *src, size_t src_len,
                                  fd_indexed_rle_mix_pixel mix, const void *context) {
    if (!src || region.x < 0 || region.y < 0 || region.width <= 0 || region.height <= 0 ||
        region.width > width || region.height > height ||
        region.x > width - region.width || region.y > height - region.height ||
        pitch < (size_t)region.width ||
        (size_t)(region.height - 1) > (SIZE_MAX - (size_t)region.width) / pitch)
        return 0;
    int right = region.x + region.width, bottom = region.y + region.height;
    size_t si = 0;
    for (int row = 0; row < height; row++) {
        int col = 0;
        uint8_t *d = dst && row >= region.y && row < bottom ? dst + (size_t)(row - region.y) * pitch : NULL;
        while (col < width) {
            if (si >= src_len) return 0;
            uint8_t c = src[si++];
            int count = (c & 0x3f) + 1, operation = c >> 6;
            int span = operation == 1 ? count * 2 : count;
            if (span > width - col) return 0;
            size_t payload = operation < 2 ? 1u : operation == 2 ? (size_t)count : 0u;
            if (payload > src_len - si) return 0;
            if (d && payload) {
                int first = region.x > col ? region.x - col : 0;
                int end = right - col < span ? right - col : span;
                if (first < end) {
                    uint8_t *out = d + (col + first - region.x);
                    if (mix) {
                        int start = operation == 1 ? (first | 1) : first;
                        int step = operation == 1 ? 2 : 1;
                        for (int k = start; k < end; k += step) {
                            uint8_t source = src[si + (operation == 2 ? (size_t)k : 0)];
                            out[k - first] = mix(context, source, out[k - first]);
                        }
                    } else if (operation == 0) {
                        memset(out, src[si], (size_t)(end - first));
                    } else if (operation == 1) {
                        /* 裁切后仍按编码段原有的奇数位置写入。 */
                        for (int k = first | 1; k < end; k += 2) out[k - first] = src[si];
                    } else {
                        memcpy(out, src + si + first, (size_t)(end - first));
                    }
                }
            }
            si += payload;
            col += span;
        }
    }
    return si;
}

size_t fd_indexed_rle_read_frame(uint8_t *dst, size_t pitch, int width, int height,
                                 const uint8_t *src, size_t src_len) {
    return fd_indexed_rle_read_region(dst, pitch, width, height,
                                      (fd_indexed_rle_region){0, 0, width, height}, src, src_len, NULL, NULL);
}
