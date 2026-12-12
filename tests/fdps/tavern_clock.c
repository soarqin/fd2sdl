/* 以原版手工槽的 DOS 日期和时分运行同一游戏入口，宿主系统时间保持正常。 */
#include "fdps/calendar.h"
#include "fdps/launcher.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

bool fdps_local_time(SDL_DateTime *local) {
    const char *stamp = SDL_getenv("FDPSSDL_REFERENCE_TIME");
    int year, month, day, hour, minute;
    if (!stamp || SDL_sscanf(stamp, "%d-%d-%d %d:%d", &year, &month, &day, &hour, &minute) != 5 ||
        month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59)
        return SDL_SetError("Missing village reference date and time");
    *local = (SDL_DateTime){.year = year, .month = month, .day = day, .hour = hour, .minute = minute};
    return true;
}

int main(int argc, char **argv) {
    return fdps_run(argc, argv);
}
