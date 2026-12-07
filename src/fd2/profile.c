#include "profile.h"

#include "settings.h"

const char fd2_save_filename[] = "FD2.SAV";

const char *const fd2_asset_names[FD2_ASSET_COUNT] = {
    "ANI.DAT", "BG.DAT", "DATO.DAT", "FDFIELD.DAT", "FDICON.B24", "FDMUS.DAT",
    "FDOTHER.DAT", "FDSHAP.DAT", "FDTXT.DAT", "FIGANI.DAT", "SAMPLE.AD", "TAI.DAT"
};

const fd_game_profile fd2_game_profile = {
    .name = "fd2sdl",
    .environment_prefix = "FD2SDL",
    .config_filename = "fd2sdl.cfg",
    .config_environment = "FD2SDL_CONFIG",
    .save_filename = fd2_save_filename,
    .save_environment = "FD2SDL_SAVE_PATH",
    .required_assets = fd2_asset_names,
    .required_asset_count = FD2_ASSET_COUNT
};
