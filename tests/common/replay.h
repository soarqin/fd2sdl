#ifndef FD_TEST_REPLAY_H
#define FD_TEST_REPLAY_H

#include <SDL3/SDL.h>

/* 每个逻辑帧先核对游戏所在位置并保存离屏画面，再向本进程投递一个短按或退出。 */
SDL_Renderer *replay_open(int count, char **steps);
bool replay_frame(Uint64 now_ns, const char *format, ...);
bool replay_menu_frame(Uint64 now_ns, const char *point, int mode, Uint16 rng);
void replay_watch_scene(void);
bool replay_scene_prompt(Uint64 now_ns, const char *point);
void replay_watch_last_action(void);
/* 在指定读键点之前筛选已提交的整帧。比较器仍需核对完整像素。 */
bool replay_watch_frames(bool intro);
/* 仅当游戏自己走完退出路径时调用，不伪造 SDL_QUIT。 */
bool replay_game_exited(void);
bool replay_close(void);

#endif
