#ifndef FDPS_SETUP_H
#define FDPS_SETUP_H
#include "profile.h"

typedef struct fd_game_zip fd_game_zip;

int fdps_setup_run(fd_config_file *config, fdps_settings *settings, fd_game_zip **keep_zip);
#endif
