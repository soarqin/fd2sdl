#ifndef FD_INDEXED_RLE_H
#define FD_INDEXED_RLE_H

#include <stddef.h>
#include <stdint.h>

/* 返回完整帧消耗的字节数，失败返回 0。dst 可为空以检查编码。
 * 跳过指令保留目标像素。失败前可能写过部分像素。 */
size_t fd_indexed_rle_read_frame(uint8_t *dst, size_t pitch, int width, int height,
                                 const uint8_t *src, size_t src_len);

typedef struct {
    int x, y, width, height;
} fd_indexed_rle_region;

typedef uint8_t (*fd_indexed_rle_mix_pixel)(const void *context, uint8_t source, uint8_t destination);

/* 验证完整编码，将区域内像素写到 dst 的左上角。pitch 须容纳区域宽度。
 * mix 可为空，只在写入像素的位置调用。 */
size_t fd_indexed_rle_read_region(uint8_t *dst, size_t pitch, int width, int height,
                                  fd_indexed_rle_region region, const uint8_t *src, size_t src_len,
                                  fd_indexed_rle_mix_pixel mix, const void *context);

#endif
