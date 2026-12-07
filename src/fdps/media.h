#ifndef FDPS_MEDIA_H
#define FDPS_MEDIA_H

#include "disc.h"
#include "map.h"
#include "profile.h"
#include "save.h"
#include "common/video/palette.h"

enum { FDPS_CUTSCENE_FILE_COUNT = 6, FDPS_TERRAIN_COLORS_MAX = 15 };

typedef struct {
    const char *name, *video, *wave;
} fdps_cutscene;

typedef struct {
    fdps_disc_result pack;
    unsigned cutscene_files, audio_tracks;
    bool opening_pair_present;
} fdps_disc_status;

typedef struct {
    bool hdd_file_present[FDPS_HDD_ASSET_COUNT];
    unsigned hdd_files;
    fdps_disc_status cd[2];
} fdps_media_status;

typedef struct {
    uint8_t first, count;
    uint8_t colors[FDPS_TERRAIN_COLORS_MAX][3];
} fdps_terrain_colors;

typedef struct {
    Uint64 clock;
    unsigned phase;
} fdps_terrain_clock;

typedef struct {
    uint8_t battle_tracks[FDPS_CAMPAIGN_STAGE_COUNT][2]; /* 每关的玩家及敌方阶段物理轨号。 */
    fdps_terrain_colors terrain[FDPS_CAMPAIGN_STAGE_COUNT];
    uint8_t spell_tints[FDPS_SAVE_SPELL_COUNT];
} fdps_media_program;

/* 返回已找到的必需安装文件数，逐项记录是否存在。 */
unsigned fdps_media_probe_hdd(const fdps_disc *disc, bool present[FDPS_HDD_ASSET_COUNT]);
/* 返回两盘共用的影片文件名，名称须为 FD1、FD2 或 END。 */
const fdps_cutscene *fdps_media_cutscene(const char *name);
/* 输入为已解析的目录。返回必需安装文件及两盘归档是否齐全，保留现有挂载。 */
bool fdps_media_probe(const fdps_disc *disc, fdps_media_status *status);
/* 只读提取已核验安装版的音轨及颜色表。文件缺失或版本不符时保留调用方的数据。 */
bool fdps_media_load_program(const fdps_disc *disc, fdps_media_program *program);
/* 使用安装程序的地形颜色，写入关卡相应的 DAC 区间。 */
void fdps_media_terrain_palette(const fdps_media_program *program, unsigned stage, unsigned phase,
                               uint8_t palette[FD2_PALETTE_SIZE]);
/* 每次观察到新时钟时更新循环色。无循环色的关卡也记录时钟。 */
const fdps_terrain_colors *fdps_media_cycle_terrain(const fdps_media_program *program, unsigned stage, Uint64 clock,
                                                   fdps_terrain_clock *terrain, uint8_t palette[FD2_PALETTE_SIZE]);

#endif
