#ifndef FDPS_FMVIDEO_H
#define FDPS_FMVIDEO_H

#include "common/audio/audio.h"
#include "common/video/afm.h"
#include "common/video/vga_core.h"
#include "wav.h"

typedef struct {
    fd_afm_reader reader;
    fdps_wav_cursor soundtrack;
    fd_vga_core *view;
    fd2_audio *audio;
    uint64_t start, video_end, end;
    uint32_t fps;
    uint16_t frame_count, frame;
} fdps_fmv;

typedef enum {
    FDPS_FMV_ERROR = -1, FDPS_FMV_WAIT, FDPS_FMV_FRAME, FDPS_FMV_FINISHED
} fdps_fmv_result;

/* 零值起步，借用两个缓冲区和独立显示面，准备首帧。 */
bool fdps_fmv_open(fdps_fmv *fmv, fd_vga_core *view,
                   const uint8_t *video, size_t video_size, const uint8_t *wave, size_t wave_size);
/* 离屏解码已打开影片的剩余帧。调用方随后关闭预检对象。 */
bool fdps_fmv_check_frames(fdps_fmv *fmv);
/* 安装影片音乐源并开始计时。从 start 到 close 须保持 fmv 地址和 audio 有效。 */
bool fdps_fmv_start(fdps_fmv *fmv, fd2_audio *audio);
/* 解码所有到期的增量帧。调用方呈现 FRAME，终态与错误后调用 close。 */
fdps_fmv_result fdps_fmv_poll(fdps_fmv *fmv);
/* 从混音器解绑本片音轨，保留其他音源。 */
void fdps_fmv_close(fdps_fmv *fmv);

#endif
