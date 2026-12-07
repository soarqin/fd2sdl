#ifndef FD_AUDIO_INTERNAL_H
#define FD_AUDIO_INTERNAL_H

#include "audio.h"
#include "audio_pcm_capture.h"
#include "output.h"

#define FD2_AUDIO_MAX_VOICES 16u
#define FD2_AUDIO_MIX_CHUNK 512u

/* 专用混音器以 fd2_audio 为实例的首成员，和共用 owner 同时分配与释放。
 * 它接管前缀生成，直接混入单路原始音乐源。设备和取证仍由共用层管理。 */
typedef struct {
    size_t owner_size;
    int sample_rate;
    int (*prepare)(fd2_audio *audio);
    void (*prefix)(fd2_audio *audio, uint64_t whole, uint32_t fraction);
    int (*fill_up)(fd2_audio *audio);
    bool (*can_render_offline)(const fd2_audio *audio, size_t frames);
    int (*quiesce)(fd2_audio *audio);
    void (*close)(fd2_audio *audio);
} fd_audio_mixer;

typedef struct {
    int active, paused;
    fd2_audio_bus bus;
    fd2_audio_source source;
    float gain;
    uint64_t serial;
    const void *sfx_group;
} fd2_audio_voice;

struct fd2_audio {
    int sample_rate, offline, test_quiet;
    SDL_ThreadID thread;
    SDL_AudioStream *stream;
    fd2_audio_pcm_capture *capture;
    fd2_audio_voice voices[FD2_AUDIO_MAX_VOICES];
    float bus_gain[FD2_AUDIO_BUS_COUNT], master_gain;
    fd2_audio_error first_error;
    uint64_t queue_samples, queue_peak_bytes, successful_puts, backlog_drop_chunks;
    uint64_t next_serial, origin_ns, now_ns, closed_frames, edge_ns;
    uint32_t edge_fraction;
    int in_callback, closing, prefix_bound;
    const fd_audio_mixer *mixer;
    bool mixer_busy, quiesced;
    /* 离线混音直接写入调用方缓冲区。 */
    float *offline_output;
    size_t offline_capacity, offline_written;
    float source_buffer[FD2_AUDIO_MIX_CHUNK * 2u];
    float mix_buffer[FD2_AUDIO_MIX_CHUNK * 2u];
};

fd2_audio *fd_audio_create_with_mixer(const fd_audio_config *config, const fd_audio_output *output,
                                      const fd_audio_mixer *mixer);
bool fd_audio_is_owner(const fd2_audio *audio, bool allow_callback);
void fd_audio_record_error(fd2_audio *audio, fd2_audio_error error);
void fd_audio_retire_voice(fd2_audio *audio, fd2_audio_voice *voice, fd2_audio_retire_reason reason);
void fd_audio_submit_chunk(fd2_audio *audio, size_t frames);

#endif
