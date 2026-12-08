/* 帧率与音轨依据 docs/fdps/data-formats.md 的 AFM / RIFF WAVE 样本核验。 */
#include "fmvideo.h"

static void set_palette(void *view, const uint8_t colors[FD_AFM_PALETTE_BYTES]) {
    fd_vga_core_set_palette(view, colors);
}

static int decode_frame(fdps_fmv *fmv) {
    return fd_afm_next(&fmv->reader, fmv->view->framebuffer, sizeof(fmv->view->framebuffer),
                       set_palette, fmv->view);
}

static bool decode_through(fdps_fmv *fmv, uint16_t target) {
    while (fmv->frame < target) {
        if (decode_frame(fmv) != 0) return SDL_SetError("invalid AFM frame %u", (unsigned)fmv->frame + 2u);
        ++fmv->frame;
    }
    return true;
}

bool fdps_fmv_open(fdps_fmv *fmv, fd_vga_core *view,
                   const uint8_t *video, size_t video_size, const uint8_t *wave, size_t wave_size) {
    fdps_fmv candidate = {.view = view};
    if (!fmv || fmv->view || !view) return SDL_SetError("invalid AFM playback state");
    if (fd_afm_open(&candidate.reader, video, video_size, VGA_W, VGA_H) != 0 ||
        SDL_memcmp(video + 28, " Version 1.00", 13) != 0 ||
        fd_afm_fixed_rate(&candidate.reader, &candidate.fps) != 0)
        return SDL_SetError("invalid AFM frame layout or frame rate");
    if (fdps_wav_open_mem(&candidate.soundtrack.wav, wave, wave_size) != FDPS_WAV_OK)
        return SDL_SetError("invalid or unsupported WAV soundtrack");

    candidate.frame_count = candidate.reader.frames_left;
    const uint8_t black[FD_AFM_PALETTE_BYTES] = {0};
    fd_vga_core_clear(view, 0);
    fd_vga_core_set_palette(view, black);
    if (decode_frame(&candidate) != 0) return SDL_SetError("invalid AFM frame 1");
    *fmv = candidate;
    return true;
}

bool fdps_fmv_check_frames(fdps_fmv *fmv) {
    if (!fmv || !fmv->view || fmv->audio) return SDL_SetError("invalid AFM preflight state");
    return decode_through(fmv, (uint16_t)(fmv->frame_count - 1));
}

static fd2_audio_source soundtrack(fdps_fmv *fmv) {
    return (fd2_audio_source){fdps_wav_render, NULL, &fmv->soundtrack};
}

bool fdps_fmv_start(fdps_fmv *fmv, fd2_audio *audio) {
    int rate = fd2_audio_sample_rate(audio);
    if (!fmv || !fmv->view || fmv->audio || fmv->frame || rate <= 0)
        return SDL_SetError("invalid FMV start");

    fmv->soundtrack.output_rate = (uint32_t)rate;
    if (fd2_audio_play_music_source(audio, soundtrack(fmv), 1.0f) != 0)
        return SDL_SetError("cannot start the WAV soundtrack");
    if (fd2_audio_music_status(audio) != FD2_AUDIO_MUSIC_PLAYING) {
        (void)fd2_audio_abandon_source(audio, soundtrack(fmv));
        return SDL_SetError("cannot start the WAV soundtrack");
    }

    /* 安装前缀先提交旧声音。下一采样帧与首张画面使用同一起点。 */
    fmv->audio = audio;
    fmv->start = fd2_audio_committed_frames(audio);
    fmv->video_end = ((uint64_t)fmv->frame_count * rate + fmv->fps - 1) / fmv->fps;
    const fdps_wav *wav = &fmv->soundtrack.wav;
    uint64_t audio_end = ((uint64_t)wav->sample_count * rate + wav->sample_rate - 1) / wav->sample_rate;
    fmv->end = SDL_max(fmv->video_end, audio_end);
    return true;
}

fdps_fmv_result fdps_fmv_poll(fdps_fmv *fmv) {
    if (!fmv || !fmv->audio || fd2_audio_sync(fmv->audio) != 0) {
        SDL_SetError("cannot advance the FMV clock");
        return FDPS_FMV_ERROR;
    }
    uint64_t elapsed = fd2_audio_committed_frames(fmv->audio) - fmv->start;
    uint16_t target = fmv->frame_count - 1;
    if (elapsed < fmv->video_end)
        target = (uint16_t)(elapsed * fmv->fps / fmv->soundtrack.output_rate);
    bool changed = fmv->frame < target;
    if (!decode_through(fmv, target)) return FDPS_FMV_ERROR;
    if (changed) return FDPS_FMV_FRAME;
    return elapsed >= fmv->end ? FDPS_FMV_FINISHED : FDPS_FMV_WAIT;
}

void fdps_fmv_close(fdps_fmv *fmv) {
    if (!fmv) return;
    if (fmv->audio) {
        /* 若时钟已失败，仍须先解除借用再释放 PCM 缓冲区。 */
        (void)fd2_audio_sync(fmv->audio);
        (void)fd2_audio_abandon_source(fmv->audio, soundtrack(fmv));
    }
    *fmv = (fdps_fmv){0};
}
