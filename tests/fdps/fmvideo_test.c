#include "fdps/fmvideo.h"
#include "fdps/saf_playback.h"
#include "common/clock/bios_clock.h"
#include "common/fs/host_files.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "fdps_fmv:%d: %s (%s)\n", __LINE__, #expr, SDL_GetError()); return 1; \
} } while (0)

enum { HEADER = 0xad, FPS = 15, WAVE_RATE = 11025, MIX_RATE = 48000,
       VIDEO_SAMPLES = MIX_RATE / FPS, WAVE_SAMPLES = WAVE_RATE / FPS };
static float pcm[2 * MIX_RATE];
static fd_vga_core view;

static void write_le(uint8_t *out, uint32_t value, size_t bytes) {
    for (size_t i = 0; i < bytes; ++i) {
        out[i] = (uint8_t)value;
        value >>= 8;
    }
}

static size_t add_frame(uint8_t *out, const uint8_t *data, size_t size, uint16_t commands) {
    write_le(out, (uint32_t)size, 2);
    write_le(out + 2, commands, 2);
    write_le(out + 4, FPS, 4);
    memcpy(out + 8, data, size);
    return 8 + size;
}

static size_t make_video(uint8_t *out, size_t *last) {
    memset(out, 0, HEADER);
    static const char signature[] = "AFM - Animation File Manager Version 1.00";
    memcpy(out, signature, sizeof(signature) - 1u);
    write_le(out + 0xa5, 4, 2);
    write_le(out + 0xa7, VGA_W, 2);
    write_le(out + 0xa9, VGA_H, 2);
    write_le(out + 0xab, VGA_W * VGA_H, 2);
    static const uint8_t start[] = {
        [0] = 1, [4] = 63, [8] = 63, [12] = 63,
        [FD_AFM_PALETTE_BYTES + 1] = 4, 1,
    };
    static const uint8_t green[] = {7, 1, 0, 0, 0, 2};
    static const uint8_t blue[] = {8, 1, 0, 1, 0, 2, 3};
    static const uint8_t last_pixel[] = {7, 1, 0, 3, 0, 2};
    size_t offset = HEADER + add_frame(out + HEADER, start, sizeof(start), 2);
    offset += add_frame(out + offset, green, sizeof(green), 1);
    offset += add_frame(out + offset, blue, sizeof(blue), 1);
    *last = offset;
    return offset + add_frame(out + offset, last_pixel, sizeof(last_pixel), 1);
}

static size_t make_wave(uint8_t *out, unsigned segments) {
    static const uint8_t header[] = {
        'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
        'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
        0x11, 0x2b, 0, 0, 0x11, 0x2b, 0, 0, 1, 0, 8, 0,
        'd', 'a', 't', 'a', 0, 0, 0, 0
    };
    unsigned samples = segments * WAVE_SAMPLES;
    memcpy(out, header, sizeof(header));
    write_le(out + 4, 36 + samples, 4);
    write_le(out + 40, samples, 4);
    for (unsigned i = 0; i < segments; ++i)
        memset(out + sizeof(header) + i * WAVE_SAMPLES, 160 + (i % 3) * 32, WAVE_SAMPLES);
    return sizeof(header) + samples;
}

static size_t background(void *userdata, float *stereo, size_t frames) {
    (void)userdata;
    for (size_t i = 0; i < frames * 2; ++i) stereo[i] = 0.125f;
    return frames;
}

static int synthetic(void) {
    uint8_t video[1100], wave[44 + 5 * WAVE_SAMPLES];
    size_t last;
    size_t video_size = make_video(video, &last), wave_size = make_wave(wave, 5);
    fdps_fmv movie = {0};
    CHECK(!fdps_fmv_open(&movie, &view, video, video_size - 1, wave, wave_size));
    CHECK(!fdps_fmv_open(&movie, &view, video, video_size + 1, wave, wave_size));
    CHECK(!fdps_fmv_open(&movie, &view, video, video_size, wave, wave_size - 1));
    video[40] = '1';
    CHECK(!fdps_fmv_open(&movie, &view, video, video_size, wave, wave_size));
    video[40] = '0';
    video[last + 4] = 0;
    CHECK(!fdps_fmv_open(&movie, &view, video, video_size, wave, wave_size) && !movie.view);
    video[last + 4] = FPS;

    const fd_audio_config config = {.sample_rate = MIX_RATE};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    CHECK(audio);
    CHECK(fd2_audio_render_offline(audio, pcm, 37) == 37 && fd2_audio_committed_frames(audio) == 37);
    CHECK(fdps_fmv_open(&movie, &view, video, video_size, wave, wave_size));
    CHECK(movie.fps == FPS && movie.frame_count == 4 && view.framebuffer[0] == 1 && view.dac[3] == 255);
    CHECK(fdps_fmv_start(&movie, audio) && movie.start == 37);
    CHECK(!fdps_fmv_start(&movie, audio));
    CHECK(fd2_audio_render_offline(audio, pcm, VIDEO_SAMPLES - 1) == VIDEO_SAMPLES - 1);
    CHECK(pcm[0] == 0.25f && pcm[1] == 0.25f && fdps_fmv_poll(&movie) == FDPS_FMV_WAIT);
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1);
    CHECK(fdps_fmv_poll(&movie) == FDPS_FMV_FRAME && movie.frame == 1 && view.framebuffer[0] == 2);
    CHECK(fd2_audio_render_offline(audio, pcm, 2 * VIDEO_SAMPLES) == 2 * VIDEO_SAMPLES);
    CHECK(pcm[0] == 0.5f && pcm[2 * VIDEO_SAMPLES] == 0.75f);
    CHECK(fdps_fmv_poll(&movie) == FDPS_FMV_FRAME && movie.frame == 3);
    const uint8_t final_pixels[] = {2, 3, 3, 2, 1};
    CHECK(memcmp(view.framebuffer, final_pixels, sizeof(final_pixels)) == 0);
    CHECK(fd2_audio_render_offline(audio, pcm, VIDEO_SAMPLES) == VIDEO_SAMPLES);
    CHECK(fdps_fmv_poll(&movie) == FDPS_FMV_WAIT); /* 末帧等待剩余音轨。 */
    CHECK(fd2_audio_render_offline(audio, pcm, VIDEO_SAMPLES) == VIDEO_SAMPLES);
    CHECK(fdps_fmv_poll(&movie) == FDPS_FMV_FINISHED);
    fdps_fmv_close(&movie);
    CHECK(fd2_audio_render_offline(audio, pcm, 12) == 12 && pcm[0] == 0.0f);

    wave_size = make_wave(wave, 1);
    CHECK(fdps_fmv_open(&movie, &view, video, video_size, wave, wave_size) && fdps_fmv_start(&movie, audio));
    CHECK(fd2_audio_play_source(audio, FD2_AUDIO_BUS_SFX, (fd2_audio_source){.render = background}, 1.0f) == 0);
    CHECK(fd2_audio_render_offline(audio, pcm, 2 * VIDEO_SAMPLES) == 2 * VIDEO_SAMPLES);
    CHECK(pcm[0] == 0.375f && pcm[2 * VIDEO_SAMPLES] == 0.125f);
    CHECK(fdps_fmv_poll(&movie) == FDPS_FMV_FRAME && movie.frame == 2);
    fdps_fmv_close(&movie);
    wave_size = make_wave(wave, 5);
    CHECK(fdps_fmv_open(&movie, &view, video, video_size, wave, wave_size) && fdps_fmv_start(&movie, audio));
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == 0.375f);
    fdps_fmv_close(&movie);
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == 0.125f);
    CHECK(fd2_audio_stop_bus(audio, FD2_AUDIO_BUS_SFX) == 0);

    video[last + 8] = 255; /* 帧界合法，指令无效。 */
    CHECK(fdps_fmv_open(&movie, &view, video, video_size, wave, wave_size) && fdps_fmv_start(&movie, audio));
    CHECK(fd2_audio_render_offline(audio, pcm, 3 * VIDEO_SAMPLES) == 3 * VIDEO_SAMPLES);
    CHECK(fdps_fmv_poll(&movie) == FDPS_FMV_ERROR && movie.frame == 2);
    fdps_fmv_close(&movie);
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == 0.0f);

    CHECK(fdps_fmv_open(&movie, &view, video, video_size, wave, wave_size) && fdps_fmv_start(&movie, audio));
    CHECK(fd2_bios_clock_close() == 0 && fdps_fmv_poll(&movie) == FDPS_FMV_ERROR);
    fdps_fmv_close(&movie);
    CHECK(fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_STOPPED);
    fd2_audio_destroy(audio);
    puts("fdps_fmv: shared sample clock, delta catch-up, audio tails, skip and failure cleanup passed");
    return 0;
}

static size_t make_saf(uint8_t *out, unsigned first_sample) {
    enum { HEADER_SIZE = 52, FRAME_BYTES = 23, FRAMES = 4 };
    static const uint32_t offset[] = {HEADER_SIZE, 160, 170, 176};
    static const uint16_t count[] = {FRAMES, 1, 1, FRAMES};
    static const uint8_t length[] = {3, 2, 12, 5};
    static const uint8_t level[] = {160, 192, 224, 144};
    memset(out, 0, 256);
    memcpy(out, "SAF\x06", 4);
    write_le(out + 5, HEADER_SIZE, 2);
    write_le(out + 7, 1, 2);
    write_le(out + 9, 1, 2);
    for (size_t section = 0; section < 4; ++section) {
        uint8_t *header = out + 12 + 10 * section;
        write_le(header, count[section], 2);
        write_le(header + 2, offset[section], 4);
        if (section < 3) write_le(header + 6, offset[section + 1] - offset[section], 4);
    }
    for (unsigned i = 0; i < FRAMES; ++i) {
        uint32_t frame = HEADER_SIZE + 4 * FRAMES + i * FRAME_BYTES;
        write_le(out + HEADER_SIZE + 4 * i, frame, 4);
        write_le(out + frame, i ? i : first_sample, 2);
        write_le(out + frame + 8, 1, 2);
        write_le(out + frame + 12, i, 2);
    }
    write_le(out + offset[FDPS_SAF_GRIDS], 164, 4);
    write_le(out + 164, 1, 2);
    write_le(out + 166, 1, 2);
    write_le(out + offset[FDPS_SAF_TILES], 174, 4);
    out[175] = 42;
    uint32_t sample = 192;
    for (unsigned i = 0; i < FRAMES; ++i) {
        write_le(out + offset[FDPS_SAF_SAMPLES] + 4 * i, sample, 4);
        out[sample] = 1;
        out[sample + 1] = 8;
        write_le(out + sample + 2, MIX_RATE, 2);
        write_le(out + sample + 4, length[i], 4);
        memset(out + sample + 8, level[i], length[i]);
        sample += 8 + length[i];
    }
    write_le(out + 48, sample - offset[FDPS_SAF_SAMPLES], 4);
    return sample;
}

static bool saf_frame_pixels(const fdps_saf *saf, const fdps_saf_frame *frame, unsigned expected_x) {
    uint8_t pixels[4] = {0}, expected[4] = {0};
    expected[expected_x] = 42;
    return fdps_saf_blit_frame(saf, frame, pixels, 4, 1, sizeof(pixels), sizeof(pixels), 0, 0, NULL) ==
           FDPS_SAF_BLIT_OK && memcmp(pixels, expected, sizeof(pixels)) == 0;
}

static int synthetic_saf_playback(void) {
    enum { SAF_FPS = 20000 };
    uint8_t bytes[256];
    size_t size = make_saf(bytes, 0);
    fdps_saf saf;
    CHECK(fdps_saf_open(&saf, bytes, size) == 0);
    const fd_audio_config config = {.sample_rate = MIX_RATE};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    CHECK(audio);
    CHECK(fd2_audio_play_music_source(audio, (fd2_audio_source){.render = background}, 1.0f) == 0);
    CHECK(fd2_audio_render_offline(audio, pcm, 37) == 37);

    fdps_saf_playback playback = {0};
    fdps_saf_frame frame = {.sample_index = -1};
    CHECK(!fdps_saf_playback_start(&playback, audio, &saf, 1, 0, 1.0f, &frame));
    CHECK(!playback.sfx.audio && frame.sample_index == -1);
    CHECK(fdps_saf_playback_start(&playback, audio, &saf, 1, SAF_FPS, 1.0f, &frame));
    CHECK(playback.start == 37 && playback.duration == 10 && saf_frame_pixels(&saf, &frame, 0));
    CHECK(!fdps_saf_playback_start(&playback, audio, &saf, 1, SAF_FPS, 1.0f, &frame));
    CHECK(fd2_audio_render_offline(audio, pcm, 2) == 2 && pcm[0] == 0.375f && pcm[3] == 0.375f);
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_WAIT);
    CHECK(saf_frame_pixels(&saf, &frame, 0));
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == 0.375f);
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_FRAME);
    CHECK(saf_frame_pixels(&saf, &frame, 1));

    CHECK(fd2_audio_render_offline(audio, pcm, 5) == 5);
    for (unsigned i = 0; i < 5; ++i) {
        float expected = i < 2 ? 0.625f : 0.125f;
        CHECK(pcm[2 * i] == expected && pcm[2 * i + 1] == expected);
    }
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_FRAME);
    CHECK(saf_frame_pixels(&saf, &frame, 3)); /* 迟到时跳过第 2 帧及其音效。 */
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_WAIT);
    CHECK(fd2_audio_render_offline(audio, pcm, 2) == 2 && pcm[0] == 0.25f && pcm[3] == 0.25f);
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_FINISHED);
    CHECK(!playback.sfx.audio && saf_frame_pixels(&saf, &frame, 3));
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == 0.125f);

    CHECK(fdps_saf_playback_start(&playback, audio, &saf, 1, SAF_FPS, 1.0f, &frame));
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == 0.375f);
    CHECK(fdps_saf_playback_close(&playback) && fdps_saf_playback_close(&playback));
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == 0.125f);

    CHECK(fdps_saf_playback_start(&playback, audio, &saf, 1, SAF_FPS, 1.0f, &frame));
    CHECK(fd2_bios_clock_close() == 0);
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_ERROR);
    CHECK(!fdps_saf_playback_close(&playback) && playback.sfx.audio == audio);
    CHECK(saf_frame_pixels(&saf, &frame, 0));
    fd2_audio_destroy(audio);
    puts("fdps_fmv: SAF frame pixels, shared clock, skipped cues and scoped cleanup passed");
    return 0;
}

static int synthetic_saf_sequence(void) {
    enum { SAF_FPS = 20000 };
    uint8_t bytes[3][256];
    fdps_saf clips[3];
    for (unsigned i = 0; i < 3; ++i) {
        size_t size = make_saf(bytes[i], i ? 0 : 2);
        CHECK(fdps_saf_open(&clips[i], bytes[i], size) == 0);
    }
    const fd_audio_config config = {.sample_rate = MIX_RATE};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    CHECK(audio);
    CHECK(fd2_audio_play_music_source(audio, (fd2_audio_source){.render = background}, 1.0f) == 0);
    uint8_t unrelated[64];
    memset(unrelated, 144, sizeof(unrelated));
    CHECK(fdps_pcm8_play_sfx(audio, unrelated, sizeof(unrelated), MIX_RATE, 0.5f, NULL) == 0);
    const float base = 0.1875f;
    fdps_saf_playback playback = {0};
    fdps_saf_frame frame = {.sample_index = -1};
    fdps_saf invalid[] = {clips[0], {0}};
    CHECK(!fdps_saf_playback_start(&playback, audio, clips, 0, SAF_FPS, 1.0f, &frame));
    CHECK(!fdps_saf_playback_start(&playback, audio, invalid, 2, SAF_FPS, 1.0f, &frame));
    CHECK(!playback.sfx.audio && frame.sample_index == -1);
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == base && pcm[1] == base);

    CHECK(fdps_saf_playback_start(&playback, audio, clips, 3, SAF_FPS, 1.0f, &frame));
    CHECK(playback.duration == 29 && playback.sfx.saf == &clips[0]);
    CHECK(fd2_audio_render_offline(audio, pcm, 9) == 9 && pcm[16] == base + 0.75f);
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_FRAME);
    CHECK(playback.sfx.saf == &clips[0] && saf_frame_pixels(&clips[0], &frame, 3));
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1);
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_FRAME);
    CHECK(playback.sfx.saf == &clips[1] && saf_frame_pixels(&clips[1], &frame, 0));
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == base + 0.25f && pcm[1] == pcm[0]);
    CHECK(fdps_saf_playback_close(&playback));
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == base && pcm[1] == base);

    CHECK(fdps_saf_playback_start(&playback, audio, clips, 3, SAF_FPS, 1.0f, &frame));
    CHECK(fd2_audio_render_offline(audio, pcm, 22) == 22 && pcm[42] == base);
    /* 跨越完整的第二段后，只提交第三段当前帧的音效。 */
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_FRAME);
    CHECK(playback.sfx.saf == &clips[2] && saf_frame_pixels(&clips[2], &frame, 1));
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_WAIT);
    CHECK(fd2_audio_render_offline(audio, pcm, 6) == 6 && pcm[0] == base + 0.5f && pcm[10] == base);
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_FRAME);
    CHECK(saf_frame_pixels(&clips[2], &frame, 3));
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == base + 0.125f);
    CHECK(fdps_saf_playback_poll(&playback, &frame) == FDPS_SAF_PLAYBACK_FINISHED);
    CHECK(!playback.sfx.audio && fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == base);
    fd2_audio_destroy(audio);
    puts("fdps_fmv: three SAF clips, cumulative timing, skipped clip and audio isolation passed");
    return 0;
}

/* 只读核验文件对，离线帧与混音均留在内存。 */
static int probe(const char *video_path, const char *wave_path) {
    size_t video_size, wave_size;
    uint8_t *video = fd2_read_asset_file(video_path, UINT32_MAX, &video_size);
    uint8_t *wave = fd2_read_asset_file(wave_path, UINT32_MAX, &wave_size);
    fdps_fmv movie = {0};
    const fd_audio_config config = {.sample_rate = MIX_RATE};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    int result = 1;
    if (!video || !wave || !audio || !fdps_fmv_open(&movie, &view, video, video_size, wave, wave_size) ||
        !fdps_fmv_start(&movie, audio)) goto done;
    for (uint64_t left = movie.end; left;) {
        size_t chunk = (size_t)SDL_min(left, MIX_RATE);
        if (fd2_audio_render_offline(audio, pcm, chunk) != chunk || fdps_fmv_poll(&movie) == FDPS_FMV_ERROR)
            goto done;
        left -= chunk;
    }
    if (fdps_fmv_poll(&movie) != FDPS_FMV_FINISHED) goto done;
    printf("%u frames at %u fps, %zu samples at %u Hz\n", (unsigned)movie.frame_count, movie.fps,
           movie.soundtrack.wav.sample_count, movie.soundtrack.wav.sample_rate);
    result = 0;
done:
    if (result) fprintf(stderr, "AFM/WAV check: %s\n", SDL_GetError());
    fdps_fmv_close(&movie);
    fd2_audio_destroy(audio);
    SDL_free(wave);
    SDL_free(video);
    return result;
}

int main(int argc, char **argv) {
    if (argc == 3) return probe(argv[1], argv[2]);
    return argc == 1 ? synthetic() || synthetic_saf_sequence() || synthetic_saf_playback() : 2;
}
