#ifndef FD2_AUDIO_H
#define FD2_AUDIO_H

#include "common/audio/audio.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int sample_rate, open_device, allow_null;
    /* 固定 48 kHz 混音仅在完整毫秒边界离线渲染，每次渲染 48 的倍数帧。 */
    int original_mixer;
} fd2_audio_config;

fd2_audio *fd2_audio_create(const fd2_audio_config *config);
fd2_audio *fd2_audio_create_with_output(const fd2_audio_config *config, const struct fd_audio_output *output);
/* 固定原 profile 接点，FillUp 使用当前共享边界。 */
int fd2_audio_is_original_mixer(const fd2_audio *audio);
int fd2_audio_original_fill_up(fd2_audio *audio);
struct fd2_audio_dig;
struct fd2_dig_external_sb16;
int fd2_audio_bind_dig(fd2_audio *audio, struct fd2_audio_dig *dig,
                       struct fd2_dig_external_sb16 *external);
/* 提交旧声音前缀并停止缓冲，Main 在 clock_close 之前调用。 */
int fd2_audio_quiesce_dig(fd2_audio *audio);

#ifdef __cplusplus
}
#endif

#endif
