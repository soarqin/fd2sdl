#include "fdps/media.h"
#include <SDL3/SDL_main.h>

static void print_hdd(const fdps_disc *disc, const fdps_media_status *status) {
    for (size_t i = 0; i < FDPS_HDD_ASSET_COUNT; ++i) {
        if (!status->hdd_file_present[i]) fprintf(stderr, "HDD: missing or empty %s\n", fdps_hdd_assets[i]);
    }
    printf("HDD: %u/%u required files at %s\n", status->hdd_files, (unsigned)FDPS_HDD_ASSET_COUNT, disc->roots[0]);
}

static void print_disc(const fdps_disc *disc, int number, const fdps_disc_status *status) {
    static const char *const errors[] = {
        [FDPS_DISC_UNAVAILABLE] = "unavailable",
        [FDPS_DISC_BAD_PACK] = "invalid VFS directory or missing disc marker",
        [FDPS_DISC_WRONG_DISC] = "wrong disc marker",
        [FDPS_DISC_BUSY] = "disc in use",
        [FDPS_DISC_INVALID] = "invalid disc path"
    };
    if (status->pack == FDPS_DISC_OK) {
        printf("CD%d: PACK.VFS verified at %s\n", number, disc->roots[number]);
        printf("CD%d: %u/%u cutscene files present\n", number, status->cutscene_files,
               (unsigned)FDPS_CUTSCENE_FILE_COUNT);
    } else {
        fprintf(stderr, "CD%d: PACK.VFS %s at %s\n", number, errors[status->pack], disc->roots[number]);
    }
    printf("CD%d: %u/%u audio tracks present\n", number, status->audio_tracks, fdps_disc_last_track(number) - 1);
}

int main(int argc, char **argv) {
    fd_config_file config;
    if (!fd_config_file_open(&config, &fdps_game_profile, &argc, argv)) {
        fprintf(stderr, "%s\n", SDL_GetError());
        fd_config_file_close(&config);
        return 2;
    }
    int result = 2;
    fdps_paths paths;
    fdps_disc disc = {0};
    if (argc > 2 || (argc == 2 && argv[1][0] == '-')) {
        fputs("usage: fdps_media_check [--config FILE | --no-config] [GAME_DIR_OR_ZIP]\n", stderr);
    } else if (config.unreadable) {
        fprintf(stderr, "Cannot examine media using unreadable configuration %s\n", config.path);
    } else if (!fdps_paths_read(&paths, config.source) ||
               fdps_disc_init(&disc, argc == 2 ? argv[1] : paths.game_dir, paths.cd1_dir, paths.cd2_dir) != 0) {
        fprintf(stderr, "Cannot initialize media paths: %s\n", SDL_GetError());
    } else {
        printf("Save path: %s\n", fdps_save_path(&paths));
        fdps_media_status status;
        result = fdps_media_probe(&disc, &status) ? 0 : 1;
        print_hdd(&disc, &status);
        for (int number = 1; number <= 2; ++number) print_disc(&disc, number, &status.cd[number - 1]);
    }
    fdps_disc_close(&disc);
    fd_config_file_close(&config);
    return result;
}
