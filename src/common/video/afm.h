#ifndef FD_AFM_H
#define FD_AFM_H

#include <stddef.h>
#include <stdint.h>

enum { FD_AFM_PALETTE_BYTES = 768 };

typedef struct {
    const uint8_t *next;
    size_t remaining, pixels;
    uint16_t frames_left;
} fd_afm_reader;

/* 借用输入缓冲区。调用方以输出表面的尺寸校验文件头。 */
int fd_afm_open(fd_afm_reader *reader, const uint8_t *data, size_t size,
                uint16_t width, uint16_t height);

/* 检查完整的定帧率片段。帧头的 u32le 帧率必须一致，片段末尾须恰好对齐。 */
int fd_afm_fixed_rate(const fd_afm_reader *reader, uint32_t *rate);

/* 成功时推进帧游标。解码失败可能已写入像素或调色板，游标保留在该帧。 */
int fd_afm_next(fd_afm_reader *reader, uint8_t *pixels, size_t capacity,
                void (*set_palette)(void *, const uint8_t[FD_AFM_PALETTE_BYTES]),
                void *userdata);

#endif
