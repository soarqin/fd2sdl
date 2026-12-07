#ifndef FDPS_SAF_PLAYBACK_H
#define FDPS_SAF_PLAYBACK_H

#include "common/audio/audio.h"
#include "wav.h"

typedef struct {
    fdps_saf_audio sfx;
    uint64_t start, duration;
    uint32_t fps, output_rate, first_frame;
    float gain;
} fdps_saf_playback;

typedef enum {
    FDPS_SAF_PLAYBACK_ERROR = -1,
    FDPS_SAF_PLAYBACK_WAIT,
    FDPS_SAF_PLAYBACK_FRAME,
    FDPS_SAF_PLAYBACK_FINISHED,
} fdps_saf_playback_result;

/* 零值起步，按数组顺序连续播放。对象地址和混音器有效至关闭，期间只读借用片段数组及缓冲区。 */
bool fdps_saf_playback_start(fdps_saf_playback *playback, fd2_audio *audio, const fdps_saf *clips, size_t count,
                             uint32_t fps, float gain, fdps_saf_frame *frame);
/* FRAME 时返回 sfx.saf 的帧视图。切换片段时停止旧片段音效，全部播完返回 FINISHED。 */
fdps_saf_playback_result fdps_saf_playback_poll(fdps_saf_playback *playback, fdps_saf_frame *frame);
/* 关闭后可重用对象。失败时保留状态供重试。 */
bool fdps_saf_playback_close(fdps_saf_playback *playback);

#endif
