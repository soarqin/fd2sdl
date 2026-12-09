#ifndef FDPS_CEL_H
#define FDPS_CEL_H

#include "common/fs/asset_io.h"
#include "common/video/indexed_rle.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    uint16_t width, height, frames;
    uint16_t format_field;
    size_t index_offset, first_frame;
} fdps_cel_info;

typedef struct {
    fdps_cel_info info;
    const uint8_t *data;
} fdps_cel;

typedef struct {
    uint32_t plain, mixed, tinted, recolored;
} fdps_cel_raster_work;

/* 检查 CEL 1.00 帧索引。失败时保留 out。 */
int fdps_cel_inspect(fdps_cel_info *out, const uint8_t *data, size_t size);
/* 从当前流位置检查 size 字节范围内的索引。只读取头和偏移表，失败保留 out。 */
int fdps_cel_inspect_file(fdps_cel_info *out, SDL_IOStream *file, size_t size);

/* 检查索引并借用只读缓冲区。失败时保留 out。 */
int fdps_cel_open(fdps_cel *out, const uint8_t *data, size_t size);
/* 按索引写入目标，保留透明像素和行填充。输入和目标不能重叠。失败时保留目标。 */
int fdps_cel_decode(const fdps_cel *cel, size_t frame, uint8_t *pixels, size_t pitch, size_t capacity);
/* 格式 2 的混色逐点转换。目标与普通绘图使用同一个透明规则。 */
int fdps_cel_decode_mixed(const fdps_cel *cel, size_t frame, uint8_t *pixels, size_t pitch, size_t capacity,
                          fd_indexed_rle_mix_pixel mix, const void *context);
/* 估算格式 2 帧的绘制耗时，单位为原版对照的客体周期。 */
int fdps_cel_frame_work(const fdps_cel *cel, size_t frame, fdps_cel_raster_work *out);

#endif
