#ifndef FDPS_CD_AUDIO_H
#define FDPS_CD_AUDIO_H

#include "common/audio/audio.h"
#include "disc.h"

typedef struct {
    fdps_disc *disc;
    fd2_audio *audio;
    uint32_t unavailable[2]; /* 同一挂载会话内每盘每轨报告一次。 */
} fdps_cd_audio;

typedef enum {
    FDPS_CD_PLAYED, FDPS_CD_SILENT, FDPS_CD_INVALID_TRACK, FDPS_CD_AUDIO_ERROR
} fdps_cd_result;

/* 借用同一主线程的 disc / audio。通过校验后先停止旧盘音乐，再提交新盘。 */
fdps_disc_result fdps_cd_audio_mount(fdps_cd_audio *cd, int number);
/* 供分步读档使用的旧盘音乐释放回调，audio 为 fd2_audio。 */
int fdps_cd_audio_release_music(void *audio);
/* 有效轨缺失或无效时停止旧音乐。音源安装故障与盘片/轨号无效单独返回。 */
fdps_cd_result fdps_cd_audio_play(fdps_cd_audio *cd, unsigned track, int loop);

#endif
