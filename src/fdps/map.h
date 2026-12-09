#ifndef FDPS_MAP_H
#define FDPS_MAP_H

#include "common/fs/asset_io.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* FDPS.EXE 的主线分派表从 0x60304 起共 30 项，过场换图可使用其他编号。 */
enum { FDPS_CAMPAIGN_STAGE_COUNT = 30, FDPS_MAP_PREFIX_BYTES = 131, FDPS_MAP_TEMPLATE_BYTES = 26 };

typedef struct {
    unsigned deployment_slots, templates;
} fdps_map_info;

/* prefix 为 MAP 或存档元数据的前三个字节，size 为整个记录区长度。 */
int fdps_map_inspect(fdps_map_info *out, const uint8_t prefix[3], size_t size);
int fdps_map_inspect_file(fdps_map_info *out, SDL_IOStream *file, size_t size);

typedef struct {
    SDL_IOStream *file;
    Sint64 records_offset;
    unsigned revision, count;
} fdps_cod;

typedef struct {
    uint16_t leading_word;
    int32_t x, y;
} fdps_cod_position;

/* 以当前流位置为起点读取一个 COD 条目。流由调用方持有。 */
int fdps_cod_open(fdps_cod *out, SDL_IOStream *file, size_t size);
int fdps_cod_position_at(const fdps_cod *cod, unsigned index, fdps_cod_position *out);

#endif
