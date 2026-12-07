#ifndef FDPS_SAF_H
#define FDPS_SAF_H

#include <stddef.h>
#include <stdint.h>

enum {
    FDPS_SAF_FRAMES, FDPS_SAF_GRIDS, FDPS_SAF_TILES, FDPS_SAF_SAMPLES,
    FDPS_SAF_SECTION_COUNT
};

typedef struct {
    uint16_t width_field, height_field;
    uint16_t entries[FDPS_SAF_SECTION_COUNT];
} fdps_saf_info;

typedef struct {
    fdps_saf_info info;
    const uint8_t *data;
    size_t size;
} fdps_saf;

typedef struct {
    const uint8_t *layers;
    uint16_t layer_count;
    int16_t sample_index, duration_ticks;
    uint8_t arena_entry_frames, impact;
} fdps_saf_frame;

typedef struct {
    uint16_t grid_index;
    int16_t x, y;
    uint8_t draw_mode;
    int16_t draw_parameter;
} fdps_saf_layer;

typedef struct {
    const uint8_t *tiles;
    uint16_t columns, rows;
} fdps_saf_grid;

typedef struct {
    const uint8_t *pcm;
    size_t byte_count;
    uint16_t sample_rate;
    uint8_t channels, bits_per_sample;
} fdps_saf_sample;

/* 检查 SAF 6 文件头、段边界与段内索引。失败时保留 out。 */
int fdps_saf_inspect(fdps_saf_info *out, const uint8_t *data, size_t size);

/* 检查全部记录与引用。输入缓冲区须保持只读，存活至所有视图使用结束。 */
int fdps_saf_open(fdps_saf *out, const uint8_t *data, size_t size);
/* 下列接口从已打开的视图取记录，失败时保留 out。负索引表示无音效或不绘制图块。 */
int fdps_saf_read_frame(const fdps_saf *saf, size_t index, fdps_saf_frame *out);
int fdps_saf_read_layer(const fdps_saf_frame *frame, size_t index, fdps_saf_layer *out);
int fdps_saf_read_grid(const fdps_saf *saf, size_t index, fdps_saf_grid *out);
int fdps_saf_grid_tile(const fdps_saf_grid *grid, size_t column, size_t row, int16_t *out);
int fdps_saf_read_sample(const fdps_saf *saf, size_t index, fdps_saf_sample *out);
/* 输入与目标不能重叠。跳过指令保留目标像素。 */
int fdps_saf_decode_tile(const fdps_saf *saf, size_t index, uint8_t *pixels, size_t pitch, size_t capacity);

typedef struct {
    uint32_t packed[256];
    uint8_t nearest[4096];
} fdps_saf_palette;

/* 从前 768 字节的 VGA 6 位 RGB 调色板生成混色查表。失败时保留 out。 */
int fdps_saf_palette_init(fdps_saf_palette *out, const uint8_t *rgb, size_t size);
/* 两个调色板色号混合。source_weight 的范围为 0 至 16。 */
uint8_t fdps_saf_palette_mix(const fdps_saf_palette *palette, uint8_t source, uint8_t destination,
                            unsigned source_weight);

typedef enum {
    FDPS_SAF_BLIT_OK = 0,
    FDPS_SAF_BLIT_INVALID = -1,
    FDPS_SAF_BLIT_NEEDS_PALETTE = -2,
} fdps_saf_blit_result;

/* frame 来自同一个已打开的 SAF。按层叠画，透明位置保留目标像素。
 * 目标与 SAF 或调色板不能重叠。目标参数无效或混色图层缺少调色板时不写像素。 */
fdps_saf_blit_result fdps_saf_blit_frame(const fdps_saf *saf, const fdps_saf_frame *frame,
                                         uint8_t *pixels, int width, int height, size_t pitch, size_t capacity,
                                         int origin_x, int origin_y, const fdps_saf_palette *palette);
/* 成功时报告经过裁剪后实际解码的非空图块数及其中的混色图块数。 */
fdps_saf_blit_result fdps_saf_blit_frame_counted(const fdps_saf *saf, const fdps_saf_frame *frame,
                                                uint8_t *pixels, int width, int height, size_t pitch, size_t capacity,
                                                int origin_x, int origin_y, const fdps_saf_palette *palette,
                                                size_t *drawn_tiles, size_t *blended_tiles);
/* 原版绘制模式 9 可覆盖一个 SAF 帧的所有图层混合权重。 */
fdps_saf_blit_result fdps_saf_blit_frame_mixed(const fdps_saf *saf, const fdps_saf_frame *frame,
                                              uint8_t *pixels, int width, int height, size_t pitch, size_t capacity,
                                              int origin_x, int origin_y, const fdps_saf_palette *palette,
                                              unsigned source_weight);
/* 模式 3 将有色像素映射到指定色带，成功时可报告裁剪后解码的图块数。 */
fdps_saf_blit_result fdps_saf_blit_frame_tinted(const fdps_saf *saf, const fdps_saf_frame *frame,
                                               uint8_t *pixels, int width, int height, size_t pitch, size_t capacity,
                                               int origin_x, int origin_y, uint8_t base, unsigned phase, uint8_t mask,
                                               size_t *drawn_tiles);

#endif
