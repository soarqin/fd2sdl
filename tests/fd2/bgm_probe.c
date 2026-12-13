/* 复用 bgm_test 的时钟夹具，离线生成结算曲目候选。仅用于录音辨认，
 * 不调整音色与音量。曲目顺序另按 field_hotel_menu_execute @0x29300
 * 和原版片尾脚本核对。标准输出为 48 kHz、双声道、本机 float 样本。 */
#include "bgm.h"
#include "audio_clock_fixture.h"

#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    char *end;
    long track = strtol(argv[1], &end, 10);
    if (*end || end == argv[1] || track < 1 || track > 19) return 2;
    long seconds = strtol(argv[2], &end, 10);
    if (*end || end == argv[2] || seconds < 1 || seconds > 120) return 2;
#ifdef _WIN32
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) return 1;
#endif
    fd2_audio_config config = {.sample_rate = 48000, .allow_null = 1};
    fd2_audio *audio = fd2_audio_create(&config);
    if (!audio) return 1;
    fd2_bgm_config music = {
        .fdmus_path = "original_game/FDMUS.DAT",
        .ail_bank_path = "original_game/SAMPLE.AD",
        .sample_rate = 48000,
    };
    int status = 1;
    fd2_bgm_player *player = NULL;
    if (fd2_test_audio_clock_prepare(audio) != 0) goto done;
    player = fd2_bgm_create(audio, &music);
    if (!player || fd2_test_audio_clock_after_mdi(audio) != 0) goto done;
    if (!fd2_bgm_track_valid(player, (int)track)) {
        status = 3;
        goto done;
    }
    if (fd2_bgm_play(player, (int)track, 0) != 0 || fd2_bgm_current_track(player) != track) goto done;
    for (long i = 0; i < seconds * 100; ++i) {
        float buffer[480 * 2];
        if (fd2_audio_render_offline(audio, buffer, 480) != 480 ||
            fwrite(buffer, sizeof(buffer), 1, stdout) != 1) goto done;
    }
    status = fflush(stdout) == 0 ? 0 : 1;
done:
    if (fd2_bios_clock_close() != 0) status = 1;
    fd2_audio_destroy(audio);
    if (player) fd2_bgm_destroy(player);
    return status;
}
