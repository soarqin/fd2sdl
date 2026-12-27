#ifndef FDPS_OPENING_H
#define FDPS_OPENING_H

#include "session.h"

typedef struct fdps_opening fdps_opening;

typedef struct {
    uint8_t stage, alternate;
    int8_t next_stage;
    const char *script;
} fdps_victory_script;

typedef enum {
    FDPS_OPENING_FRAME, FDPS_OPENING_DIALOGUE, FDPS_OPENING_ANIMATION, FDPS_OPENING_MUSIC,
    FDPS_OPENING_PALETTE, FDPS_OPENING_BRIGHTEN, FDPS_OPENING_CHAPTER, FDPS_OPENING_FINISHED, FDPS_OPENING_AWARD,
    FDPS_OPENING_ITEM, FDPS_OPENING_DELAY, FDPS_OPENING_DAMAGE_NUMBER, FDPS_OPENING_EXPLOSION
} fdps_opening_step_kind;

typedef struct {
    fdps_opening_step_kind kind;
    /* 地图帧的 value 为产生该帧的 ICON 指令。 */
    unsigned value, wait_ms;
    size_t script_offset;
    unsigned choice_portrait;
    unsigned frame;
    fdps_saved_cell cell;
} fdps_opening_step;

typedef struct { fdps_saved_cell origin, tip; } fdps_opening_ray;

typedef struct {
    const fdps_resume_state *scene;
    int camera_x, camera_y;
    int cursor_x, cursor_y;
    const fdps_opening_ray *ray;
} fdps_opening_view;

typedef struct {
    fdps_opening_view view;
    int start_x, start_y, dx, dy, step, steps;
} fdps_opening_motion;

/* 从安装归档开始新游戏，过场对象借用 disc，由调用方关闭。 */
fdps_opening *fdps_opening_begin(const fdps_disc *disc, bool animations, bool terrain_info);
/* sub_2AC10 @0x2ac10 的标题演示只借用安装资源，不读档或切换战役盘片。 */
typedef struct {
    unsigned passes, clear_after;
    bool skip;
} fdps_demo;
bool fdps_opening_prepare_demo(const fdps_disc *disc, fdps_resume_state *field, fdps_demo *demo);
/* 从胜利战场继续，沿用本次结算选定的剧本和下一关。 */
fdps_opening *fdps_opening_begin_victory(const fdps_disc *disc, const fdps_active_snapshot *battle,
                                        int camera_x, int camera_y, bool alternate);
const fdps_victory_script *fdps_opening_victory_info(const fdps_opening *opening);
fdps_opening *fdps_opening_begin_epilogue(const fdps_disc *disc, fdps_opening_view last);
/* 从关间准备携带名册与设置进入 ICON01.DAT。 */
fdps_opening *fdps_opening_begin_chapter(const fdps_disc *disc, const fdps_active_snapshot *party, unsigned stage);
/* 按当前战场的模板与安装归档的 COD 加入增援。失败保留当前状态。 */
bool fdps_opening_spawn_field_group(const fdps_disc *disc, fdps_resume_state *active, unsigned group,
                                   unsigned minimum_actors);
/* sub_39840 和 sub_398C0 在终战按 COD 原坐标替换倒地的敌人。 */
bool fdps_opening_spawn_fixed_group(const fdps_disc *disc, fdps_resume_state *active, unsigned group);
/* 借用当前战场，只播放一个原版对白片段。 */
fdps_opening *fdps_opening_begin_field_dialogue(fdps_opening_view field, unsigned fragment);
/* 演出借用并修改活动战场，关闭演出时由会话继续持有战场。 */
fdps_opening *fdps_opening_begin_field_script(const fdps_disc *disc, fdps_resume_state *active,
                                             fdps_opening_view view, unsigned script);
void fdps_opening_close(fdps_opening *opening);
/* 当前演出步由宿主消费，等待、对白或动画结束后再推进。 */
bool fdps_opening_next(fdps_opening *opening, fdps_opening_step *step);
/* 只消费当前已经显示的一个房间问题。拒绝后可能接续第二次提问。 */
bool fdps_opening_answer_room(fdps_opening *opening, bool refused);
/* 只在剧本道具的决策或命中点调用。随机数沿用当前战斗时钟。 */
bool fdps_opening_resolve_item(fdps_opening *opening, fdps_session *owner);
bool fdps_opening_stage26_award(fdps_opening *opening, uint32_t *random, fd_growth_mode mode,
                                fdps_saved_unit *before);
fdps_opening_view fdps_opening_current(const fdps_opening *opening);
bool fdps_opening_chapter_focus(const fdps_active_snapshot *snapshot, fdps_saved_cell *cell);
/* sub_20A70 / sub_2D7C0 计算说话人镜头，逐步显示需要重绘的中间帧。 */
void fdps_opening_focus(fdps_opening *opening, fdps_saved_cell cell, fdps_opening_motion *motion);
fdps_opening_motion fdps_opening_focus_path(fdps_opening_view view, fdps_saved_cell cell);
bool fdps_opening_motion_next(fdps_opening_motion *motion, bool draw_cursor);
bool fdps_opening_focus_frame(fdps_opening_motion *motion, uint8_t *hold);
/* sub_2BAE0 @0x2bae0 在方向键移动后把活动光标限制在战场的镜头留边内。 */
void fdps_field_follow_cursor(const fdps_resume_layer *layer, fdps_saved_cell cell, int *camera_x, int *camera_y);
void fdps_field_focus_camera(const fdps_resume_layer *layer, fdps_saved_cell cell, int *camera_x, int *camera_y);
bool fdps_field_focus_pixels(const fdps_resume_layer *layer, int x, int y, int *camera_x, int *camera_y);

#endif
