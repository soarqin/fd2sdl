#ifndef FDPS_DISC_H
#define FDPS_DISC_H

#include "common/fs/asset_io.h"
#include <stdio.h>

typedef struct {
    char *roots[3]; /* 安装目录、CD1、CD2。 */
    char *selected_roots[2]; /* 会话内通过核验的替代光盘目录。 */
    struct fd_game_zip *zip;
    int active;
    SDL_IOStream *pack;
} fdps_disc;

typedef enum {
    FDPS_DISC_OK = 0,
    FDPS_DISC_UNAVAILABLE,
    FDPS_DISC_BAD_PACK,
    FDPS_DISC_WRONG_DISC,
    FDPS_DISC_BUSY,
    FDPS_DISC_INVALID
} fdps_disc_result;

/* 初始化零值对象。路径归对象所有，空光盘路径使用默认子目录。 */
int fdps_disc_init(fdps_disc *disc, const char *game_dir, const char *cd1, const char *cd2);
/* 设置写入只需路径，无须打开旧介质。 */
int fdps_disc_init_paths(fdps_disc *disc, const char *game_dir, const char *cd1, const char *cd2);
void fdps_disc_close(fdps_disc *disc);

/* 只读校验指定盘，保留当前挂载与读取位置。 */
fdps_disc_result fdps_disc_probe(const fdps_disc *disc, int number);

/* 先校验同一个候选 PACK 句柄，再请宿主释放旧盘的音源和外部借用。
 * release 失败时保留旧资源与原挂载。无外部借用时可传 NULL。
 * 成功切换或关闭会使旧 pack 借用失效。 */
fdps_disc_result fdps_disc_mount(fdps_disc *disc, int number,
                                int (*release)(void *), void *userdata);
/* 选择目录时重新校验 PACK，挂载成功后该目录用于本会话的后续读取。 */
fdps_disc_result fdps_disc_mount_from(fdps_disc *disc, int number, const char *directory,
                                     int (*release)(void *), void *userdata);
const char *fdps_disc_directory(const fdps_disc *disc, int number);

/* 返回由 SDL_free 释放的路径。文件名只接受单个路径分量。 */
char *fdps_disc_path(const fdps_disc *disc, const char *name);
char *fdps_disc_file_path_for(const fdps_disc *disc, int number, const char *name);
char *fdps_disc_hdd_path(const fdps_disc *disc, const char *name);
char *fdps_disc_track_path(const fdps_disc *disc, unsigned track);
/* 介质检查可枚举尚未挂载的光盘中的音轨。 */
unsigned fdps_disc_last_track(int number);
char *fdps_disc_track_path_for(const fdps_disc *disc, int number, unsigned track);

#endif
