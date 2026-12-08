#ifndef FDPS_OPENING_H
#define FDPS_OPENING_H

#include "resume.h"

typedef struct fdps_opening fdps_opening;

typedef enum {
    FDPS_OPENING_FRAME, FDPS_OPENING_DIALOGUE, FDPS_OPENING_ANIMATION, FDPS_OPENING_MUSIC,
    FDPS_OPENING_PALETTE, FDPS_OPENING_BRIGHTEN, FDPS_OPENING_CHAPTER, FDPS_OPENING_FINISHED, FDPS_OPENING_AWARD
} fdps_opening_step_kind;

typedef struct {
    fdps_opening_step_kind kind;
    /* 地图帧的 value 为产生该帧的 ICON 指令。 */
    unsigned value, wait_ms;
    size_t script_offset;
} fdps_opening_step;

typedef struct {
    const fdps_resume_state *scene;
    int camera_x, camera_y;
    int cursor_x, cursor_y;
} fdps_opening_view;

typedef struct {
    fdps_opening_view view;
    int start_x, start_y, dx, dy, step, steps;
} fdps_opening_motion;

/* 从安装归档开始新游戏，过场对象借用 disc，由调用方关闭。 */
fdps_opening *fdps_opening_begin(const fdps_disc *disc, bool animations, bool terrain_info);
/* 由首关或最终关胜利战场进入安装归档中的过关演出。 */
fdps_opening *fdps_opening_begin_victory(const fdps_disc *disc, const fdps_active_snapshot *battle,
                                        int camera_x, int camera_y);
fdps_opening *fdps_opening_begin_stage26_result(const fdps_disc *disc, const fdps_active_snapshot *battle,
                                               int camera_x, int camera_y, bool bad);
fdps_opening *fdps_opening_begin_epilogue(const fdps_disc *disc, fdps_opening_view last);
/* 从关间准备携带名册与设置进入 ICON01.DAT。 */
fdps_opening *fdps_opening_begin_second(const fdps_disc *disc, const fdps_active_snapshot *party);
fdps_opening *fdps_opening_begin_chapter(const fdps_disc *disc, const fdps_active_snapshot *party, unsigned stage);
/* 按当前战场的模板与安装归档的 COD 加入增援。失败保留当前状态。 */
bool fdps_opening_spawn_field_group(const fdps_disc *disc, fdps_resume_state *active, unsigned group,
                                   unsigned minimum_actors);
/* 借用当前战场，只播放一个原版对白片段。 */
fdps_opening *fdps_opening_begin_field_dialogue(fdps_opening_view field, unsigned fragment);
/* 演出借用并修改活动战场，关闭演出时由会话继续持有战场。 */
fdps_opening *fdps_opening_begin_field_script(const fdps_disc *disc, fdps_resume_state *active,
                                             fdps_opening_view view, unsigned script);
void fdps_opening_close(fdps_opening *opening);
/* 当前演出步由宿主消费，等待、对白或动画结束后再推进。 */
bool fdps_opening_next(fdps_opening *opening, fdps_opening_step *step);
bool fdps_opening_stage26_award(fdps_opening *opening, uint32_t *random, fd_growth_mode mode,
                                fdps_saved_unit *before);
fdps_opening_view fdps_opening_current(const fdps_opening *opening);
/* sub_20A70 / sub_2D7C0 计算说话人镜头，逐步显示需要重绘的中间帧。 */
void fdps_opening_focus(fdps_opening *opening, fdps_saved_cell cell, fdps_opening_motion *motion);
fdps_opening_motion fdps_opening_focus_path(fdps_opening_view view, fdps_saved_cell cell);
bool fdps_opening_motion_next(fdps_opening_motion *motion, bool draw_cursor);
/* sub_2BAE0 @0x2bae0 在方向键移动后把活动光标限制在战场的镜头留边内。 */
void fdps_field_follow_cursor(const fdps_resume_layer *layer, fdps_saved_cell cell, int *camera_x, int *camera_y);
void fdps_field_focus_camera(const fdps_resume_layer *layer, fdps_saved_cell cell, int *camera_x, int *camera_y);

#endif
