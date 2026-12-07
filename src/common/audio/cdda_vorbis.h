#ifndef FD_CDDA_VORBIS_H
#define FD_CDDA_VORBIS_H

#include "audio.h"
#include <stdbool.h>

typedef enum { FD_CDDA_OK, FD_CDDA_UNAVAILABLE = -1, FD_CDDA_AUDIO_ERROR = -2 } fd_cdda_result;
/* 只读检查轨道格式与首帧，不创建音源。 */
bool fd_cdda_vorbis_probe(const char *path);
/* 将 UTF-8 路径的 44,100 Hz 双声道 Vorbis 交给 MUSIC 总线。成功后混音器接管流。 */
fd_cdda_result fd_cdda_vorbis_play(fd2_audio *audio, const char *path, int loop);

#endif
