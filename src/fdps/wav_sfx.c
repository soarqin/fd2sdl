/* WAV 格式与采样率取自已核验样本。音效与影片音轨共用采样插值。
 * sub_304E0 @0x304e0 分配 8 个数字音效句柄，sub_30A00 @0x30a00 满载时拒绝新请求。
 * sub_2A1F0 @0x2a1f0 从已加载的基础音效归档取得 WAV。
 * SAF 样本索引见 sub_14140 @0x14140 和 sub_142D0 @0x142d0。 */
#include "common/fs/asset_io.h"
#include "wav.h"
#include "common/audio/audio.h"
#include "common/fs/host_files.h"

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

enum { FDPS_WAV_SFX_VOICE_COUNT = 8 };

typedef struct {
    fdps_wav_cursor cursor;
    uint8_t data[];
} wav_voice;

size_t fdps_wav_render(void *userdata, float *stereo, size_t frames) {
    fdps_wav_cursor *voice = userdata;
    size_t written = 0;
    while (written < frames) {
        uint64_t index = voice->position / voice->output_rate;
        if (index >= voice->wav.sample_count) break;
        float fraction = (float)(voice->position % voice->output_rate) /
                         (float)voice->output_rate;
        int value = voice->wav.samples[index];
        int next = index + 1 < voice->wav.sample_count ? voice->wav.samples[index + 1] : value;
        float sample = ((float)(value - 128) + (float)(next - value) * fraction) / 128.0f;
        stereo[2u * written] = sample;
        stereo[2u * written + 1u] = sample;
        voice->position += voice->wav.sample_rate;
        written++;
    }
    return written;
}

static void retire(void *userdata, fd2_audio_retire_reason reason) {
    (void)reason;
    free((wav_voice *)userdata);
}

static wav_voice *allocate_voice(size_t size) {
    if (size > SIZE_MAX - sizeof(wav_voice)) return NULL;
    return malloc(sizeof(wav_voice) + size);
}

static int play_voice(struct fd2_audio *audio, wav_voice *voice, fdps_wav wav,
                      float gain, const void *sfx_group, uint64_t *voice_id) {
    int rate = fd2_audio_sample_rate(audio);
    if (rate <= 0) {
        free(voice);
        return -1;
    }
    voice->cursor = (fdps_wav_cursor){.wav = wav, .output_rate = (uint32_t)rate};
    fd2_audio_source source = {fdps_wav_render, retire, &voice->cursor};
    int result = fd2_audio_try_play_sfx(audio, source, gain, FDPS_WAV_SFX_VOICE_COUNT, sfx_group, voice_id);
    if (result != 0) free(voice);
    return result;
}

static int play_pcm8_sfx(struct fd2_audio *audio, fdps_wav pcm,
                        float gain, const void *sfx_group, uint64_t *voice_id) {
    if (!pcm.samples || !pcm.sample_count || pcm.sample_count > UINT32_MAX || !pcm.sample_rate) return -1;
    wav_voice *voice = allocate_voice(pcm.sample_count);
    if (!voice) return -1;
    memcpy(voice->data, pcm.samples, pcm.sample_count);
    pcm.samples = voice->data;
    return play_voice(audio, voice, pcm, gain, sfx_group, voice_id);
}

int fdps_pcm8_play_sfx(struct fd2_audio *audio, const uint8_t *samples, size_t sample_count,
                      uint32_t sample_rate, float gain, uint64_t *voice_id) {
    fdps_wav pcm = {.samples = samples, .sample_count = sample_count, .sample_rate = sample_rate};
    return play_pcm8_sfx(audio, pcm, gain, NULL, voice_id);
}

int fdps_wav_play_sfx(struct fd2_audio *audio, const uint8_t *data, size_t size,
                     float gain, uint64_t *voice_id) {
    fdps_wav wav;
    if (fdps_wav_open_mem(&wav, data, size) != FDPS_WAV_OK) return -1;
    return play_pcm8_sfx(audio, wav, gain, NULL, voice_id);
}

static int play_saf_frame_sfx(struct fd2_audio *audio, const fdps_saf *saf, size_t frame_index,
                              float gain, const void *sfx_group, uint64_t *voice_id) {
    fdps_saf_frame frame;
    if (!audio || fdps_saf_read_frame(saf, frame_index, &frame) != 0) return -1;
    if (frame.sample_index < 0) return FDPS_SAF_SFX_NO_SAMPLE;
    fdps_saf_sample sample;
    if (fdps_saf_read_sample(saf, (size_t)frame.sample_index, &sample) != 0 ||
        sample.channels != 1 || sample.bits_per_sample != 8) return -1;
    fdps_wav pcm = {.samples = sample.pcm, .sample_count = sample.byte_count, .sample_rate = sample.sample_rate};
    return play_pcm8_sfx(audio, pcm, gain, sfx_group, voice_id);
}

int fdps_saf_play_frame_sfx(struct fd2_audio *audio, const fdps_saf *saf, size_t frame_index,
                           float gain, uint64_t *voice_id) {
    return play_saf_frame_sfx(audio, saf, frame_index, gain, NULL, voice_id);
}

static int saf_audio_frame(fdps_saf_audio *sequence, struct fd2_audio *audio, const fdps_saf *saf,
                           size_t frame_index, float gain, bool repeat) {
    if (!sequence || !audio || !saf) return -1;
    if (sequence->audio) {
        if (sequence->audio != audio || sequence->saf != saf) return -1;
        if (!repeat && sequence->frame_index == frame_index) return FDPS_SAF_SFX_SAME_FRAME;
    }
    int result = play_saf_frame_sfx(audio, saf, frame_index, gain, sequence, NULL);
    if (result >= 0) *sequence = (fdps_saf_audio){.audio = audio, .saf = saf, .frame_index = frame_index};
    return result;
}

int fdps_saf_audio_enter(fdps_saf_audio *sequence, struct fd2_audio *audio, const fdps_saf *saf,
                         size_t frame_index, float gain) {
    return saf_audio_frame(sequence, audio, saf, frame_index, gain, false);
}

int fdps_saf_audio_tick(fdps_saf_audio *sequence, struct fd2_audio *audio, const fdps_saf *saf,
                        size_t frame_index, float gain) {
    return saf_audio_frame(sequence, audio, saf, frame_index, gain, true);
}

int fdps_saf_audio_close(fdps_saf_audio *sequence) {
    if (!sequence) return -1;
    if (sequence->audio && fd2_audio_stop_sfx_group(sequence->audio, sequence) < 0) return -1;
    *sequence = (fdps_saf_audio){0};
    return 0;
}

int fdps_wav_play_vfs_sfx(struct fd2_audio *audio, SDL_IOStream *file, const fdps_vfs_entry *entry,
                         float gain, uint64_t *voice_id) {
    if (!file || !entry || !entry->size || (uint64_t)entry->offset + entry->size > LONG_MAX)
        return -1;
    Sint64 position = SDL_TellIO(file);
    if (position < 0) return -1;
    wav_voice *voice = allocate_voice(entry->size);
    if (!voice) return -1;
    bool read = SDL_SeekIO(file, (long)entry->offset, SDL_IO_SEEK_SET) >= 0 &&
                SDL_ReadIO(file, voice->data, entry->size) == entry->size;
    fdps_wav wav;
    if (SDL_SeekIO(file, position, SDL_IO_SEEK_SET) < 0 || !read ||
        fdps_wav_open_mem(&wav, voice->data, entry->size) != FDPS_WAV_OK) {
        free(voice);
        return -1;
    }
    return play_voice(audio, voice, wav, gain, NULL, voice_id);
}

static bool open_nested_bank(fdps_vfs *index, SDL_IOStream *file, const char *name) {
    fdps_vfs nested = {0};
    if (fdps_vfs_open_nested(&nested, file, fdps_vfs_find(index, name)) != 0) return false;
    fdps_vfs_close(index);
    *index = nested;
    return true;
}

int fdps_wav_play_misc_sfx(struct fd2_audio *audio, const fdps_disc *disc, int number,
                          bool in_base, const char *name, float gain, uint64_t *voice_id) {
    if (!audio || !disc || !name || !*name || number < 0 || number > 2) return -1;
    SDL_IOStream *file = NULL;
    if (!number) {
        char *path = fdps_disc_hdd_path(disc, "MISC.VFS");
        if (path) file = fd_open_asset(path);
        SDL_free(path);
    } else if (number == disc->active) {
        file = disc->pack;
    }
    if (!file) return -1;

    int result = -1;
    fdps_vfs index = {0};
    Sint64 position = SDL_TellIO(file);
    if (position >= 0) {
        bool indexed = fdps_vfs_open(&index, file) == 0 &&
                       (!number || open_nested_bank(&index, file, "MISC.VFS")) &&
                       (!in_base || open_nested_bank(&index, file, "BASEWAV.VFS"));
        if (SDL_SeekIO(file, position, SDL_IO_SEEK_SET) >= 0 && indexed)
            result = fdps_wav_play_vfs_sfx(audio, file, fdps_vfs_find(&index, name), gain, voice_id);
    }
    fdps_vfs_close(&index);
    if (!number) SDL_CloseIO(file);
    if (result == 0) {
        const char *root = number ? fdps_disc_directory(disc, number) : disc->roots[0];
        SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS WAV source %s/%sMISC.VFS/%s%s", root,
                     number ? "PACK.VFS/" : "", in_base ? "BASEWAV.VFS/" : "", name);
    }
    return result;
}
