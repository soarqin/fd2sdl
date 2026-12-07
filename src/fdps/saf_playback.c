/* SAF 帧和样本引用见 sub_14140 @0x14140 与 sub_142D0 @0x142d0。
 * 调用方提供播放帧率，共用混音器采样时钟推进画面和音效。 */
#include "saf_playback.h"

#include <SDL3/SDL_error.h>

static bool enter_frame(fdps_saf_audio *sfx, fd2_audio *audio, const fdps_saf *saf,
                        size_t index, float gain, fdps_saf_frame *frame) {
    fdps_saf_frame next;
    if (fdps_saf_read_frame(saf, index, &next) != 0 ||
        fdps_saf_audio_enter(sfx, audio, saf, index, gain) < 0)
        return SDL_SetError("cannot enter SAF frame %zu", index);
    *frame = next;
    return true;
}

bool fdps_saf_playback_start(fdps_saf_playback *playback, fd2_audio *audio, const fdps_saf *clips, size_t count,
                             uint32_t fps, float gain, fdps_saf_frame *frame) {
    int rate = fd2_audio_sample_rate(audio);
    if (!playback || playback->sfx.audio || !clips || !count || !frame || !fps || rate <= 0)
        return SDL_SetError("invalid SAF playback start");
    uint32_t total_frames = 0;
    for (size_t i = 0; i < count; ++i) {
        unsigned frames = clips[i].info.entries[FDPS_SAF_FRAMES];
        if (!clips[i].data || !frames || frames > UINT32_MAX - total_frames)
            return SDL_SetError("invalid SAF playback clip %zu", i + 1);
        total_frames += frames;
    }
    if (fd2_audio_sync(audio) != 0)
        return SDL_SetError("cannot synchronize the SAF playback clock");
    if (!enter_frame(&playback->sfx, audio, clips, 0, gain, frame)) return false;

    playback->start = fd2_audio_committed_frames(audio);
    playback->duration = ((uint64_t)total_frames * (uint32_t)rate + fps - 1u) / fps;
    playback->fps = fps;
    playback->output_rate = (uint32_t)rate;
    playback->first_frame = 0;
    playback->gain = gain;
    return true;
}

fdps_saf_playback_result fdps_saf_playback_poll(fdps_saf_playback *playback, fdps_saf_frame *frame) {
    if (!playback || !frame || !playback->sfx.audio || fd2_audio_sync(playback->sfx.audio) != 0) {
        SDL_SetError("cannot advance the SAF playback clock");
        return FDPS_SAF_PLAYBACK_ERROR;
    }
    uint64_t elapsed = fd2_audio_committed_frames(playback->sfx.audio) - playback->start;
    if (elapsed >= playback->duration)
        return fdps_saf_playback_close(playback) ? FDPS_SAF_PLAYBACK_FINISHED : FDPS_SAF_PLAYBACK_ERROR;

    uint32_t absolute_frame = (uint32_t)(elapsed * playback->fps / playback->output_rate);
    uint32_t index = absolute_frame - playback->first_frame;
    const fdps_saf *clip = playback->sfx.saf;
    fd2_audio *audio = playback->sfx.audio;
    /* 片段边界来自同一帧序号，轮询迟到时跳过已过去的整段和帧。 */
    while (index >= clip->info.entries[FDPS_SAF_FRAMES]) {
        index -= clip->info.entries[FDPS_SAF_FRAMES];
        ++clip;
    }
    if (clip == playback->sfx.saf) {
        if (index == playback->sfx.frame_index) return FDPS_SAF_PLAYBACK_WAIT;
    } else if (fdps_saf_audio_close(&playback->sfx) != 0) {
        SDL_SetError("cannot stop the previous SAF clip");
        return FDPS_SAF_PLAYBACK_ERROR;
    }
    playback->first_frame = absolute_frame - index;
    if (!enter_frame(&playback->sfx, audio, clip, index, playback->gain, frame)) return FDPS_SAF_PLAYBACK_ERROR;
    return FDPS_SAF_PLAYBACK_FRAME;
}

bool fdps_saf_playback_close(fdps_saf_playback *playback) {
    if (!playback || fdps_saf_audio_close(&playback->sfx) != 0)
        return SDL_SetError("cannot close SAF playback");
    *playback = (fdps_saf_playback){0};
    return true;
}
