#ifndef FD_TEST_REPLAY_H
#define FD_TEST_REPLAY_H

#include <SDL3/SDL.h>

/* 每个逻辑帧先核对游戏所在位置并保存离屏画面，再向本进程投递一个短按或退出。 */
SDL_Renderer *replay_open(int count, char **steps);
bool replay_frame(Uint64 now_ns, const char *format, ...);
void replay_watch_last_action(void);
bool replay_close(void);

#endif
