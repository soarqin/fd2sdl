#ifndef FDPS_WAV_H
#define FDPS_WAV_H

#include "common/fs/asset_io.h"
#include "disc.h"
#include "saf.h"
#include "vfs.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *samples; /* 借用输入缓冲区，保存无符号单声道 PCM。 */
    size_t sample_count;
    uint32_t sample_rate;
} fdps_wav;

typedef enum {
    FDPS_WAV_OK = 0,
    FDPS_WAV_MALFORMED,
    FDPS_WAV_UNSUPPORTED
} fdps_wav_result;

/* 成功才提交 view，输入缓冲区须覆盖 view 的使用期。 */
fdps_wav_result fdps_wav_open_mem(fdps_wav *wav, const uint8_t *data, size_t size);

/* 从零位置开始，借用 WAV 样本。output_rate 为混音器采样率。 */
typedef struct {
    fdps_wav wav;
    uint32_t output_rate;
    uint64_t position;
} fdps_wav_cursor;
size_t fdps_wav_render(void *userdata, float *stereo, size_t frames);

struct fd2_audio;
/* 提交无符号单声道 8 位 PCM，与 WAV 共用音效通道。采样率以 Hz 计，
 * 样本数最大为 UINT32_MAX。返回值、样本所有权和 voice_id 同 WAV 入口。 */
int fdps_pcm8_play_sfx(struct fd2_audio *audio, const uint8_t *samples, size_t sample_count,
                      uint32_t sample_rate, float gain, uint64_t *voice_id);
/* 播放一次。返回 0 为已提交，1 为通道已满，-1 为输入或播放错误。
 * 混音器只接管样本副本，调用方可在返回后释放输入。
 * voice_id 可为空，提交成功时写入编号，可用 fd2_audio_stop_sfx 停止。 */
int fdps_wav_play_sfx(struct fd2_audio *audio, const uint8_t *data, size_t size,
                     float gain, uint64_t *voice_id);
enum { FDPS_SAF_SFX_NO_SAMPLE = 2, FDPS_SAF_SFX_SAME_FRAME = 3 };
/* 进入已校验 SAF 的指定帧时，提交它引用的单声道 8 位 PCM。
 * 静音帧返回 FDPS_SAF_SFX_NO_SAMPLE，其余返回值及编号语义同 WAV。 */
int fdps_saf_play_frame_sfx(struct fd2_audio *audio, const fdps_saf *saf, size_t frame_index,
                           float gain, uint64_t *voice_id);

typedef struct {
    struct fd2_audio *audio;
    const fdps_saf *saf;
    size_t frame_index;
} fdps_saf_audio;

/* 从零值起步。首次进入后至 close，保持对象地址及借用的 SAF、混音器有效。
 * 重绘当前帧返回 FDPS_SAF_SFX_SAME_FRAME。静音和通道满载仍记为已进入该帧。 */
int fdps_saf_audio_enter(fdps_saf_audio *sequence, struct fd2_audio *audio, const fdps_saf *saf,
                         size_t frame_index, float gain);
/* 原版 sub_14140 @0x14140 的施法调用每个计时步都提交当前帧的采样。 */
int fdps_saf_audio_tick(fdps_saf_audio *sequence, struct fd2_audio *audio, const fdps_saf *saf,
                        size_t frame_index, float gain);
/* 停止本段动画提交的音效并清空状态。失败留待重试。 */
int fdps_saf_audio_close(fdps_saf_audio *sequence);

/* entry 来自同一流的已校验 VFS 目录。先恢复流位置，再提交已独立持有的样本。
 * 返回值同 fdps_wav_play_sfx。 */
int fdps_wav_play_vfs_sfx(struct fd2_audio *audio, SDL_IOStream *file, const fdps_vfs_entry *entry,
                         float gain, uint64_t *voice_id);
/* number 为 0 时读安装目录，1 或 2 时只借用对应的已挂载光盘。
 * in_base 为真时查 BASEWAV.VFS，否则查 MISC.VFS 的直接条目。
 * 调用期间独占借用 PACK，提交前恢复读取位置。返回值同 fdps_wav_play_sfx。 */
int fdps_wav_play_misc_sfx(struct fd2_audio *audio, const fdps_disc *disc, int number,
                          bool in_base, const char *name, float gain, uint64_t *voice_id);

#endif
