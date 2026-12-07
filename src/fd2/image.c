/* 图像解码依据 blit_image_clipped（旧名 FUN_0004c0d5）@0x4e98d。 */
#include "image.h"
#include "common/video/indexed_rle.h"

#include <stdlib.h>
#include <string.h>

static uint16_t rd_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

size_t fd2_image_read_rle_frame(uint8_t *dst, int width, int height,
                                const uint8_t *src, size_t src_len) {
    return fd_indexed_rle_read_frame(dst, (size_t)width, width, height, src, src_len);
}

int fd2_image_decode_rle_pixels(uint8_t *dst, int width, int height,
                                const uint8_t *src, size_t src_len) {
    if (!dst || !src_len) return -1;
    return fd2_image_read_rle_frame(dst, width, height, src, src_len) == src_len
        ? 0 : -1;
}

int fd2_image_decode_buf(fd2_image *img, const uint8_t *buf, size_t len) {
    if (!img) return -1;
    memset(img, 0, sizeof(*img));
    if (!buf || len < 4) return -1;

    int w = rd_u16_le(buf);
    int h = rd_u16_le(buf + 2);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return -1;

    img->width = w;
    img->height = h;
    img->pixels = malloc((size_t)w * h);
    if (!img->pixels) {
        memset(img, 0, sizeof(*img));
        return -1;
    }
    memset(img->pixels, 0, (size_t)w * h);  /* SKIP 指令依赖清零 */

    if (fd2_image_decode_rle_pixels(img->pixels, w, h, buf + 4, len - 4) != 0) {
        fd2_image_free(img);
        return -1;
    }
    return 0;
}

int fd2_image_decode_entry(fd2_image *img, const fd2_archive *ar, size_t idx) {
    if (!img) return -1;
    memset(img, 0, sizeof(*img));
    const uint8_t *buf;
    size_t len;
    if (fd2_archive_get(ar, idx, &buf, &len) != 0) return -1;
    return fd2_image_decode_buf(img, buf, len);
}

void fd2_image_free(fd2_image *img) {
    free(img->pixels);
    img->pixels = NULL;
    img->width = img->height = 0;
}
