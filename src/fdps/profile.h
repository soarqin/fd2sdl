#ifndef FDPS_PROFILE_H
#define FDPS_PROFILE_H

#include "common/settings/settings_core.h"

enum { FDPS_PATH_SIZE = 4096, FDPS_HDD_ASSET_COUNT = 10 };
enum { FDPS_HDD_PATH, FDPS_CD1_PATH, FDPS_CD2_PATH, FDPS_SAVE_PATH, FDPS_PATH_COUNT };

typedef struct {
    char game_dir[FDPS_PATH_SIZE], cd1_dir[FDPS_PATH_SIZE], cd2_dir[FDPS_PATH_SIZE];
    char save_path[FDPS_PATH_SIZE];
} fdps_paths;

extern const fd_game_profile fdps_game_profile;
extern const char *const fdps_hdd_assets[FDPS_HDD_ASSET_COUNT];

bool fdps_paths_read(fdps_paths *paths, const char *source);
bool fdps_paths_set_directory(fdps_paths *paths, int directory, const char *value);
fd2_replace_result fdps_paths_write(fd_config_file *file, fdps_paths *paths);
const char *fdps_save_path(const fdps_paths *paths);

#endif
