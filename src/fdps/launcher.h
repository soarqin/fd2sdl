#ifndef FDPS_LAUNCHER_H
#define FDPS_LAUNCHER_H

#include "session.h"
#include "text.h"

typedef enum { FDPS_STAGE_UNCHANGED, FDPS_STAGE_READY, FDPS_STAGE_ERROR } fdps_stage_result;
typedef enum { FDPS_PHASE_PLAYER, FDPS_PHASE_ENEMY } fdps_battle_phase;

typedef struct {
    const char *entry;
    size_t fragment;
    fdps_text_values values;
} fdps_dialogue_ref;

typedef struct {
    fdps_attack_resolver resolve_attack;
    /* 从当前快照提供一条敌方指令。失败时用 SDL_SetError 报告原因。 */
    bool (*choose_enemy_action)(const fdps_active_snapshot *snapshot, fdps_enemy_action *action, void *userdata);
    /* 行动或回合提交后查询。可重试，返回 READY 时提供完整的下一关快照。 */
    fdps_stage_result (*next_stage)(const fdps_active_snapshot *snapshot, fdps_active_snapshot *next, void *userdata);
    void *userdata;
    /* 新快照入场时返回当前盘的物理轨号，0 表示静音。 */
    unsigned (*stage_track)(const fdps_active_snapshot *snapshot, void *userdata);
    /* 入场及阶段提交时优先使用此选曲函数，0 表示静音。 */
    unsigned (*phase_track)(const fdps_active_snapshot *snapshot, fdps_battle_phase phase, void *userdata);
    /* 本关交接前从安装版 MISC.VFS 播放所选动画。 */
    const char *(*stage_outro)(const fdps_active_snapshot *snapshot, void *userdata);
    /* 从安装版 FIELD.VFS 选择一个片段。entry 为 NULL 时跳过对白。 */
    fdps_dialogue_ref (*stage_dialogue)(const fdps_active_snapshot *snapshot, void *userdata);
} fdps_battle_rules;

/* 规则及其上下文由调用方持有，NULL 使用资源浏览和动作预览。 */
int fdps_run(int argc, char **argv, const fdps_battle_rules *rules);

#endif
