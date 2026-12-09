#ifndef FDPS_SETUP_H
#define FDPS_SETUP_H
#include "disc.h"
#include "profile.h"

/* checked 入参为空盘，选择启动时由游戏接管，其他返回值时仍为空盘。 */
int fdps_setup_run(fd_config_file *config, fdps_settings *settings, fdps_disc *checked);
#endif
