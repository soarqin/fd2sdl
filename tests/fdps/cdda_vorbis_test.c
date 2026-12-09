#include "common/fs/asset_io.h"
#include "common/audio/cdda_vorbis.h"
#include "common/clock/bios_clock.h"
#include "fdps/cd_audio.h"
#include <SDL3/SDL.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "cdda_vorbis:%d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

enum { TRACK_FRAMES = 4800, TOTAL_FRAMES = 9600 };
static float once[TOTAL_FRAMES * 2], loop[TOTAL_FRAMES * 2];

static void SDLCALL write_log(void *unused, int category, SDL_LogPriority priority, const char *message) {
    (void)unused;
    if (category == SDL_LOG_CATEGORY_APPLICATION && priority == SDL_LOG_PRIORITY_WARN)
        fprintf(stderr, "%s\n", message);
}

static size_t sfx(void *unused, float *stereo, size_t frames) {
    (void)unused;
    for (size_t i = 0; i < frames * 2; ++i) stereo[i] = 0.125f;
    return frames;
}

static int expect_silence(fd2_audio *audio) {
    CHECK(fd2_audio_render_offline(audio, loop, 32) == 32);
    for (size_t i = 0; i < 64; ++i) CHECK(loop[i] == 0);
    return 0;
}

static int check_disc_audio(fd2_audio *audio) {
    fdps_disc disc = {0};
    fdps_cd_audio cd = {.disc = &disc, .audio = audio};
    CHECK(fdps_disc_init(&disc, ".", NULL, NULL) == 0);
    CHECK(fdps_cd_audio_play(&cd, 2, 0) == FDPS_CD_INVALID_TRACK);
    CHECK(fdps_cd_audio_mount(&cd, 1) == FDPS_DISC_OK);
    CHECK(fdps_cd_audio_play(&cd, 2, 1) == FDPS_CD_PLAYED);
    CHECK(fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_PLAYING);
    CHECK(fd2_audio_render_offline(audio, loop, 137) == 137 && !memcmp(loop, once, 274 * sizeof(float)));

    CHECK(fd2_audio_pause_music(audio, 1) == 0 && fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_PAUSED);
    CHECK(fd2_audio_play_source(audio, FD2_AUDIO_BUS_SFX, (fd2_audio_source){sfx, NULL, NULL}, 1) == 0);
    CHECK(fd2_audio_render_offline(audio, loop, 87) == 87);
    for (size_t i = 0; i < 174; ++i) CHECK(loop[i] == 0.125f);
    CHECK(fd2_audio_stop_bus(audio, FD2_AUDIO_BUS_SFX) == 0);
    CHECK(fd2_audio_pause_music(audio, 0) == 0 && fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_PLAYING);
    CHECK(fd2_audio_render_offline(audio, loop, 128) == 128 && !memcmp(loop, once + 274, 256 * sizeof(float)));

    SDL_IOStream *old = disc.pack;
    CHECK(fd_asset_get_byte(old) == 'V');
    CHECK(fdps_cd_audio_mount(&cd, 2) == FDPS_DISC_WRONG_DISC);
    CHECK(disc.active == 1 && disc.pack == old && SDL_TellIO(old) == 1);
    CHECK(fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_PLAYING);
    CHECK(fd2_audio_render_offline(audio, loop, 64) == 64 && !memcmp(loop, once + 530, 128 * sizeof(float)));
    CHECK(fdps_disc_mount_from(&disc, 2, "replacement CD2", fdps_cd_audio_release_music, audio) == FDPS_DISC_OK);
    CHECK(disc.active == 2);
    CHECK(fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_STOPPED && expect_silence(audio) == 0);

    CHECK(fdps_cd_audio_play(&cd, 2, 1) == FDPS_CD_PLAYED);
    CHECK(fdps_cd_audio_play(&cd, 22, 1) == FDPS_CD_INVALID_TRACK);
    CHECK(fd2_audio_render_offline(audio, loop, 128) == 128 && once[54] > 0.2f && loop[54] < -0.2f);
    old = disc.pack;
    CHECK(fdps_disc_mount_from(&disc, 2, "cd2", fdps_cd_audio_release_music, audio) == FDPS_DISC_WRONG_DISC);
    CHECK(disc.pack == old && fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_PLAYING);
    CHECK(fdps_cd_audio_play(&cd, 3, 1) == FDPS_CD_SILENT);
    CHECK(fdps_cd_audio_play(&cd, 3, 1) == FDPS_CD_SILENT);
    CHECK(fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_STOPPED && expect_silence(audio) == 0);
    CHECK(fdps_cd_audio_play(&cd, 2, 1) == FDPS_CD_PLAYED);
    CHECK(fdps_cd_audio_play(&cd, 4, 0) == FDPS_CD_SILENT && expect_silence(audio) == 0);

    CHECK(fdps_cd_audio_mount(&cd, 1) == FDPS_DISC_OK && disc.active == 1);
    CHECK(fdps_cd_audio_play(&cd, 2, 0) == FDPS_CD_PLAYED);
    CHECK(fd2_audio_render_offline(audio, loop, 64) == 64 && !memcmp(loop, once, 128 * sizeof(float)));
    CHECK(fd2_bios_clock_close() == 0);
    old = disc.pack;
    CHECK(fdps_cd_audio_mount(&cd, 2) == FDPS_DISC_BUSY && disc.active == 1 && disc.pack == old);
    fdps_disc_close(&disc);
    return 0;
}

int main(void) {
    SDL_SetLogPriority(SDL_LOG_CATEGORY_APPLICATION, SDL_LOG_PRIORITY_WARN);
    SDL_SetLogOutputFunction(write_log, NULL);
    const fd_audio_config config = {.sample_rate = 48000};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    CHECK(audio);
    CHECK(!fd_cdda_vorbis_probe("missing.ogg") && !fd_cdda_vorbis_probe("corrupt.ogg"));
    CHECK(fd_cdda_vorbis_probe("测试.ogg"));
    CHECK(fd_cdda_vorbis_play(audio, "missing.ogg", 0) == FD_CDDA_UNAVAILABLE);
    CHECK(fd_cdda_vorbis_play(audio, "corrupt.ogg", 0) == FD_CDDA_UNAVAILABLE);
    CHECK(fd_cdda_vorbis_play(audio, "测试.ogg", 0) == 0);
    CHECK(fd2_audio_render_offline(audio, once, TOTAL_FRAMES) == TOTAL_FRAMES);
    CHECK(fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_STOPPED);
    CHECK(fabsf(once[100]) > 0.01f && fabsf(once[100] - once[101]) > 0.01f);
    for (int i = TRACK_FRAMES * 2; i < TOTAL_FRAMES * 2; i++)
        CHECK(once[i] == 0);

    CHECK(fd_cdda_vorbis_play(audio, "测试.ogg", 1) == 0);
    CHECK(fd_cdda_vorbis_play(audio, "corrupt.ogg", 1) == FD_CDDA_UNAVAILABLE);
    CHECK(fd2_audio_render_offline(audio, loop, 137) == 137);
    CHECK(fd2_audio_render_offline(audio, loop + 137 * 2, TOTAL_FRAMES - 137) ==
          TOTAL_FRAMES - 137);
    /* 排除末帧连接处。循环播放在此处插值到下一轮的首帧。 */
    for (int i = 0; i < (TRACK_FRAMES - 2) * 2; i++) {
        CHECK(fabsf(once[i] - loop[i]) < 0.00001f);
        CHECK(fabsf(loop[i] - loop[i + TRACK_FRAMES * 2]) < 0.00001f);
    }
    CHECK(fd2_audio_stop_music(audio) == 0);
    CHECK(expect_silence(audio) == 0);
    /* SFX 占满音源时，播放失败仍保留所有音效。 */
    for (int i = 0; i < 32; ++i)
        CHECK(fd2_audio_play_source(audio, FD2_AUDIO_BUS_SFX, (fd2_audio_source){sfx, NULL, NULL}, 0.25f) == 0);
    CHECK(fd_cdda_vorbis_play(audio, "测试.ogg", 1) == FD_CDDA_AUDIO_ERROR);
    CHECK(fd2_audio_render_offline(audio, loop, 1) == 1 && loop[0] == 0.5f && loop[1] == 0.5f);
    CHECK(fd2_audio_stop_bus(audio, FD2_AUDIO_BUS_SFX) == 0);
    fdps_disc disc = {0};
    fdps_cd_audio cd = {.disc = &disc, .audio = audio};
    CHECK(fdps_disc_init(&disc, "media.zip", NULL, NULL) == 0);
    CHECK(fdps_cd_audio_mount(&cd, 1) == FDPS_DISC_OK);
    CHECK(fdps_cd_audio_play(&cd, 2, 0) == FDPS_CD_PLAYED);
    CHECK(fd2_audio_render_offline(audio, loop, 128) == 128 && !memcmp(loop, once, 256 * sizeof(float)));
    CHECK(fdps_cd_audio_mount(&cd, 2) == FDPS_DISC_OK);
    CHECK(fdps_cd_audio_play(&cd, 2, 0) == FDPS_CD_PLAYED);
    fdps_disc_close(&disc);
    /* 当前音轨的解码器在归档释放后仍持有有效数据。 */
    CHECK(fd2_audio_render_offline(audio, loop, 128) == 128 && loop[54] < -0.2f);
    CHECK(fd2_audio_stop_music(audio) == 0);
    CHECK(check_disc_audio(audio) == 0);
    fd2_audio_destroy(audio);
    puts("cdda_vorbis: read-only probe, resample, pause, SFX, silent failure and replacement CD2 routing passed");
    return 0;
}
