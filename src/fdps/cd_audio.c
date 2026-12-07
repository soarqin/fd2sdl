/* 盘号校验与物理轨号依据 docs/fdps/cd-and-audio.md 的只读记录。 */
#include "cd_audio.h"
#include "common/audio/cdda_vorbis.h"
#include <SDL3/SDL.h>

int fdps_cd_audio_release_music(void *audio) {
    int result = fd2_audio_stop_music(audio);
    if (result == 0) SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS CD stopped");
    return result;
}

fdps_disc_result fdps_cd_audio_mount(fdps_cd_audio *cd, int number) {
    return fdps_disc_mount(cd->disc, number, fdps_cd_audio_release_music, cd->audio);
}

fdps_cd_result fdps_cd_audio_play(fdps_cd_audio *cd, unsigned track, int loop) {
    int active = cd->disc->active;
    if (!cd->disc->pack || track < 2 || track > fdps_disc_last_track(active)) return FDPS_CD_INVALID_TRACK;
    char *path = fdps_disc_track_path(cd->disc, track);
    if (!path) return FDPS_CD_AUDIO_ERROR;
    fd_cdda_result decoded = fd_cdda_vorbis_play(cd->audio, path, loop);
    if (decoded == FD_CDDA_OK)
        SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS CD source CD%d/%02u %s", active, track, path);
    SDL_free(path);
    if (decoded == FD_CDDA_OK) return FDPS_CD_PLAYED;
    if (decoded != FD_CDDA_UNAVAILABLE || fdps_cd_audio_release_music(cd->audio) < 0) return FDPS_CD_AUDIO_ERROR;
    uint32_t bit = UINT32_C(1) << track;
    if (!(cd->unavailable[active - 1] & bit)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "CD%d track%02u.ogg missing or invalid", active, track);
        cd->unavailable[active - 1] |= bit;
    }
    return FDPS_CD_SILENT;
}
