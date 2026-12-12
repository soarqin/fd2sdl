/* DOS 取日期和时间的两个入口均使用宿主本地日历。 */
#include "calendar.h"

bool fdps_local_time(SDL_DateTime *local) {
    SDL_Time now;
    return SDL_GetCurrentTime(&now) && SDL_TimeToDateTime(now, local, true);
}
