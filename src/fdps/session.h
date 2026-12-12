#ifndef FDPS_SESSION_H
#define FDPS_SESSION_H

#include "resume.h"
#include "profile.h"
#include "common/static_flow.h"

typedef struct fdps_scene_route fdps_scene_route;
typedef struct {
    const fd2_static_flow *flow;
    int node;
} fdps_field_story;
enum { FDPS_EXPERIENCE_PER_LEVEL = 100, FDPS_PLAYER_SIDE = 2, FDPS_ATTACK_MAX_STRIKES = 2 };

/* 以 .disc 初始化，关闭会话后可沿用同一介质对象。 */
typedef struct {
    fdps_disc *disc;
    fdps_rule_options rule_options;
    fdps_resume_state active;
    fdps_manual_slot manual;
    unsigned loaded_slot;
    fdps_resume_pending *pending;
    unsigned pending_slot;
    int target_disc;
    fdps_scene_route *route;
    uint32_t field_random_state; /* Watcom rand，存档不包含该状态。 */
    unsigned field_attack_actor; /* 待结束攻击的单位槽加一。零表示没有演出。 */
    bool field_ai_after_spell; /* 模式 11 的法术结束后仍由同一单位选择普攻或追击。 */
    bool field_ai_after_item; /* 模式 10 使用道具后仍由同一单位选择普攻或追击。 */
    bool field_victory, field_event_defeat, victory_retreat_started;
    fdps_field_story victory_dialogue;
} fdps_session;

typedef enum {
    FDPS_ROUTE_NONE,
    FDPS_ROUTE_STOP,
    FDPS_ROUTE_TRANSIT,
    FDPS_ROUTE_CONTROL_STOP
} fdps_route_cell_kind;

typedef struct {
    unsigned damage;
    bool missed, critical;
} fdps_attack_hit;

typedef struct {
    uint8_t attacker_icon, defender_icon;
    bool counter, missed, critical;
    uint8_t strikes, counterstrikes; /* 为零时，沿用单段攻击及 counter 标志。 */
    uint8_t experience, experience_actor, loot_actor;
    fdps_attack_hit hits[2][FDPS_ATTACK_MAX_STRIKES]; /* 先手与反击各自保留逐次结果。 */
} fdps_attack_animation;

typedef struct {
    unsigned action[2], settle;
} fdps_field_attack_timing;

typedef enum { FDPS_FIELD_STRIKE, FDPS_FIELD_COUNTER, FDPS_FIELD_ATTACK_DONE } fdps_field_attack_step;

typedef enum {
    FDPS_FIELD_DAMAGE_1 = 1, FDPS_FIELD_DAMAGE_2, FDPS_FIELD_DAMAGE_3, FDPS_FIELD_DAMAGE_QUAKE,
    FDPS_FIELD_REUSABLE_DAMAGE_1 = 7, FDPS_FIELD_REUSABLE_DAMAGE_2, FDPS_FIELD_REUSABLE_DAMAGE_3,
    FDPS_FIELD_REUSABLE_QUAKE = 10,
    FDPS_FIELD_CURE_HP = 11, FDPS_FIELD_CURE_MP = 12,
    FDPS_FIELD_BOOST_MAX_HP = 15, FDPS_FIELD_BOOST_MAX_MP, FDPS_FIELD_BOOST_ATTACK,
    FDPS_FIELD_BOOST_DEFENSE, FDPS_FIELD_BOOST_ACCURACY, FDPS_FIELD_BOOST_MOVEMENT,
    FDPS_FIELD_CURE_POISON = 22, FDPS_FIELD_CURE_LOCK = 24, FDPS_FIELD_RAY_DAMAGE = 30, FDPS_FIELD_REUSABLE_HP = 32,
    FDPS_FIELD_STORY_GROWTH = 33, FDPS_FIELD_STORY_HP, FDPS_FIELD_STORY_TRADE
} fdps_field_cure_kind;

static inline bool fdps_field_damage_item(unsigned kind) {
    return (kind >= FDPS_FIELD_DAMAGE_1 && kind <= FDPS_FIELD_DAMAGE_QUAKE) ||
           (kind >= FDPS_FIELD_REUSABLE_DAMAGE_1 && kind <= FDPS_FIELD_REUSABLE_DAMAGE_3) || kind == FDPS_FIELD_RAY_DAMAGE;
}

static inline bool fdps_field_story_item(unsigned kind) {
    return kind >= FDPS_FIELD_STORY_GROWTH && kind <= FDPS_FIELD_STORY_TRADE;
}

static inline bool fdps_field_item_boost(fdps_field_cure_kind kind) {
    return kind >= FDPS_FIELD_BOOST_MAX_HP && kind <= FDPS_FIELD_BOOST_MOVEMENT;
}

/* sub_262A0 @0x262a0 中未派发效果的四个原表编号。 */
static inline bool fdps_field_item_without_effect(unsigned effect) {
    return effect == 5 || effect == 6 || effect == 13 || effect == 27;
}

typedef struct {
    fdps_saved_cell cell, ray_end;
    unsigned target, slot;
    uint8_t id;
    uint8_t count, targets[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_field_cure_kind kind;
    bool had_status, missed;
} fdps_field_cure;

typedef enum { FDPS_QUAKE_SOUND, FDPS_QUAKE_DRAW, FDPS_QUAKE_RESTORE, FDPS_FIELD_EFFECT_END,
               FDPS_QUAKE_FILM, FDPS_QUAKE_FADE_IN, FDPS_SPELL_MAP_OVERLAY } fdps_field_effect_phase;
typedef struct {
    fdps_field_effect_phase phase;
    int dx, dy;
    unsigned resource, steps, shade_step;
} fdps_field_effect_step;

/* sub_27180 @0x27180 的单目标直线道具行动。终点可越过目标格。 */
typedef struct {
    unsigned actor, target, item, power;
    fdps_saved_cell end;
} fdps_item_shot;
bool fdps_session_plan_script_item(const fdps_session *owner, const fdps_resume_state *scene,
                                   unsigned actor, unsigned side, fdps_item_shot *shot);

/* 0 为活动快照，1 至 3 为手工槽。准备期间仍可显示当前场景。 */
bool fdps_session_begin_load(fdps_session *session, const char *path, unsigned entry);
/* 内存交接复制调用方提交的完整快照。 */
bool fdps_session_begin_active(fdps_session *session, const fdps_active_snapshot *snapshot);
/* 提交失败保留候选、当前场景与光盘，允许再次确认。 */
fdps_disc_result fdps_session_commit(fdps_session *session, int (*release)(void *), void *userdata);
void fdps_session_cancel(fdps_session *session);
void fdps_session_close(fdps_session *session);

fdps_saved_cell fdps_session_cursor(const fdps_session *session);
bool fdps_session_move_cursor(fdps_session *session, int dx, int dy);
bool fdps_session_move_field_cursor(fdps_session *session, int dx, int dy);
/* 返回该格第一条在场记录。指针借用当前已提交快照。 */
const fdps_saved_unit *fdps_session_actor_at(const fdps_session *session, unsigned x, unsigned y);
/* 从底层地图内的当前单位准备四邻域路线。选点只修改预览坐标。 */
bool fdps_session_can_begin_route(const fdps_session *session);
bool fdps_session_begin_route(fdps_session *session);
bool fdps_session_begin_field_route(fdps_session *session);
uint64_t fdps_session_field_route_spread_ns(const fdps_session *session);
void fdps_session_cancel_route(fdps_session *session);
/* 区分可停留、仅可经过和进入后须停留的格。没有预览时返回 FDPS_ROUTE_NONE。 */
fdps_route_cell_kind fdps_session_route_cell(const fdps_session *session, unsigned x, unsigned y);
/* 查询可作路线终点的格。仅可经过的占用格返回 false。 */
bool fdps_session_route_reachable(const fdps_session *session, unsigned x, unsigned y);
bool fdps_session_attack_reachable(const fdps_session *session, unsigned x, unsigned y);
/* 从可停留的目标回溯到起点，包含两端。没有可停留的路线时返回零。 */
size_t fdps_session_route_cells(const fdps_session *session, const fdps_saved_cell **cells);
/* 借用当前路线的行动方。路线失效时返回 NULL。 */
const fdps_saved_unit *fdps_session_route_actor(const fdps_session *session);
/* 目标有路线且会话有地形耗费表时，返回耗费和移动力。否则保留输出。 */
bool fdps_session_route_movement(const fdps_session *session, unsigned *cost, unsigned *budget);
/* 提交预览目标并待机。失败保留场景和预览。 */
bool fdps_session_can_commit_wait(const fdps_session *session);
bool fdps_session_field_wait_recovers(const fdps_session *session);
/* 原版单位移动到拟定落点时保留朝向，行动提交前仍使用起点作为存档坐标。 */
void fdps_session_face_route_actor(fdps_session *session, uint8_t facing);
bool fdps_session_commit_field_wait(fdps_session *session, bool *restored_hp);
typedef struct {
    unsigned index;
    int value;
    bool funds, full, hidden;
} fdps_field_chest;
/* 宝箱对白结束前只提交落点和原地回血，行动位由完成入口写入。 */
bool fdps_session_commit_player_field_wait(fdps_session *session, bool *restored_hp, unsigned *chest_actor);
bool fdps_session_field_chest(const fdps_session *session, unsigned actor, fdps_field_chest *chest);
bool fdps_session_commit_field_chest(fdps_session *session, unsigned actor, int exchange_slot);
void fdps_session_finish_field_chest(fdps_session *session, unsigned actor);
/* 原版阵营行动。8 号策略无需行动，其他策略须准备实际路线。 */
bool fdps_session_field_actor_ready(const fdps_session *session, unsigned index, uint8_t side);
bool fdps_session_field_round_ready(const fdps_session *session);
size_t fdps_session_field_round_rest_slots(const fdps_session *session, unsigned slots[FDPS_SAVE_ACTOR_CAPACITY]);
void fdps_session_apply_field_round_rest(fdps_session *session, const unsigned *slots, size_t count);
/* 游标从零开始。每次成功提交一名单位的被动回魔，返回未截断的浮字数值。 */
bool fdps_session_next_field_mp_recovery(fdps_session *session, unsigned *next, unsigned *slot, unsigned *amount);
typedef struct {
    fdps_saved_cell cell;
    fdps_spell_parameters parameters;
    unsigned id, score, count;
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
} fdps_field_spell_choice;
/* 从单位当前位置评分。零分表示无候选，读取失败时保留输出。 */
bool fdps_session_score_field_spell(const fdps_session *session, unsigned index, fdps_field_spell_choice *choice);
/* 原版玩家从行走落点取施法射程，再从中心格取作用对象。 */
bool fdps_session_begin_field_spell(fdps_session *session, unsigned id, fdps_spell_parameters spell);
bool fdps_session_select_field_spell(fdps_session *session, fdps_saved_cell center);
bool fdps_session_spell_needs_destination(const fdps_session *session);
/* 战斗演出读取已选中心和有序目标。 */
const fdps_field_spell_choice *fdps_session_field_spell(const fdps_session *session);
/* 扣费与每个命中点分开处理，演出结束前保留活动记录。 */
bool fdps_session_charge_field_spell(fdps_session *session, uint16_t *mp);
bool fdps_session_roll_field_spell_hit(fdps_session *session, unsigned target, uint16_t *hp, bool *hit);
bool fdps_session_spell_on_map(const fdps_session *session);
bool fdps_spell_has_backdrop(unsigned id);
bool fdps_session_field_spell_intro(const fdps_session *session);
typedef struct {
    unsigned value;
    enum { FDPS_MAP_SPELL_NONE, FDPS_MAP_SPELL_DAMAGE, FDPS_MAP_SPELL_HEAL, FDPS_MAP_SPELL_MISS,
           FDPS_MAP_SPELL_CURE, FDPS_MAP_SPELL_BOOST, FDPS_MAP_SPELL_MOVE, FDPS_MAP_SPELL_REPEAT } kind;
} fdps_map_spell_result;
bool fdps_session_map_spell_pending(const fdps_session *session);
bool fdps_session_resolve_map_spell(fdps_session *session, fdps_map_spell_result results[FDPS_SAVE_ACTOR_CAPACITY]);
bool fdps_session_commit_field_spell(fdps_session *session);
uint8_t fdps_session_field_spell_experience(const fdps_session *session);
/* 敌方优先遍历只为高分道具及法术候选准备行动，零分的扫描耗时也会返回。 */
bool fdps_session_begin_field_ai(fdps_session *session, unsigned index, bool priority, uint64_t *work_ns);
bool fdps_session_continue_field_ai(fdps_session *session, uint64_t *work_ns);
typedef struct {
    enum { FDPS_REVIVAL_FOCUS, FDPS_REVIVAL_FLASH, FDPS_REVIVAL_SAF } phase;
    fdps_saved_cell cell;
    unsigned target, brightness, delay_ms;
} fdps_field_revival;
const fdps_field_revival *fdps_session_field_revival(const fdps_session *session);
/* 每次推进一个已播完的步骤。最后一名单位复活后按当前占格重新规划首领行动。 */
bool fdps_session_advance_field_revival(fdps_session *session);
uint64_t fdps_session_take_field_pursuit_work(fdps_session *session);
bool fdps_session_begin_field_march(fdps_session *session, unsigned index, fdps_saved_cell goal, uint64_t *work_ns);
bool fdps_session_field_ai_shows_cursor(const fdps_session *session);
/* 模式 7 到达指定格时先提交落点，离场演出结束后设置行动及离场位。 */
bool fdps_session_field_ai_exits(const fdps_session *session);
void fdps_session_finish_field_ai_exit(fdps_session *session, unsigned index);
/* 已确认结算范围内的同阵营中毒，保持单位在场至演出结束。 */
bool fdps_session_field_poison(const fdps_session *session, unsigned index, uint8_t side, unsigned *damage);
void fdps_session_apply_field_poison(fdps_session *session, unsigned index, unsigned damage);
size_t fdps_session_field_fallen(const fdps_session *session, unsigned slots[FDPS_SAVE_ACTOR_CAPACITY]);
void fdps_session_remove_field_fallen(fdps_session *session, const unsigned *slots, size_t count);
typedef enum {
    FDPS_FIELD_UNRESOLVED, FDPS_FIELD_LEADER_FALLEN, FDPS_FIELD_ALLY_FALLEN, FDPS_FIELD_WON,
    FDPS_FIELD_DEFEATED_BY_EVENT, FDPS_FIELD_VICTORY_DIALOGUE, FDPS_FIELD_VICTORY_STORY
} fdps_field_outcome;
fdps_field_outcome fdps_session_query_field_outcome(const fdps_session *session, uint8_t *fragment);
bool fdps_session_check_field_outcome(fdps_session *session, fdps_field_outcome *result, uint8_t *fragment);
static inline fdps_field_outcome fdps_session_field_outcome(const fdps_session *session) {
    return fdps_session_query_field_outcome(session, NULL);
}
bool fdps_session_finish_victory_dialogue(fdps_session *session, unsigned fragment);
typedef enum {
    FDPS_CHAPTER_UNKNOWN, FDPS_CHAPTER_VILLAGE, FDPS_CHAPTER_SAVE, FDPS_CHAPTER_SCRIPT
} fdps_chapter_entry;
fdps_chapter_entry fdps_session_chapter_entry(unsigned stage, bool from_manual_slot);
bool fdps_session_stage26_bad_ending(const fdps_active_snapshot *snapshot);
/* sub_39E10 @0x39e10 清零敌方生命。仍在场的敌人随后进入倒地演出。 */
void fdps_session_clear_enemy_hp(fdps_active_snapshot *snapshot);
bool fdps_session_begin_victory_retreat(fdps_session *session);
/* 生成胜利演出使用的队伍副本，保留原战场直至演出资源就绪。 */
bool fdps_session_prepare_victory(const fdps_session *session, fdps_active_snapshot *result, bool *alternate_script);
typedef enum {
    FDPS_FIELD_EVENT_DONE = -1, FDPS_FIELD_EVENT_REINFORCE_CHAIN = 0, FDPS_FIELD_EVENT_ARRIVAL_REINFORCEMENT = 1,
    FDPS_FIELD_EVENT_RELEASE_AI = 3,
    FDPS_FIELD_EVENT_REINFORCE_DEFEAT = 5,
    FDPS_FIELD_EVENT_STAGE_3_REINFORCEMENT = 6,
    FDPS_FIELD_EVENT_RELEASE_AI_GROUP = 9, FDPS_FIELD_EVENT_STAGE_7 = 10, FDPS_FIELD_EVENT_STAGE_8_REINFORCEMENT = 14,
    FDPS_FIELD_EVENT_STAGE_9_REINFORCEMENT = 15,
    FDPS_FIELD_EVENT_STAGE_10_REINFORCEMENT = 17,
    FDPS_FIELD_EVENT_STAGE_13_REINFORCEMENT = 19,
    FDPS_FIELD_EVENT_RELEASE_AI_BY_TURN = 23,
    FDPS_FIELD_EVENT_REINFORCE_SUCCESSIVE = 24,
    FDPS_FIELD_EVENT_REINFORCE_TURN = 25, FDPS_FIELD_EVENT_REINFORCE_DIALOGUE = 26,
    FDPS_FIELD_EVENT_STAGE_21_REINFORCEMENT = 31, FDPS_FIELD_EVENT_STAGE_22_REINFORCEMENT = 34,
    FDPS_FIELD_EVENT_STAGE_23_DIALOGUE = 36,
    FDPS_FIELD_EVENT_STAGE_25_RELEASE_AI = 40,
    FDPS_FIELD_EVENT_REINFORCE_FOCUS = 44, FDPS_FIELD_EVENT_FINAL_ARRIVAL = 47
} fdps_field_event;

typedef struct {
    fdps_field_event code;
    uint8_t fragment, group, fragment_after, result, actor_after;
    uint8_t group_before;
    uint8_t script, strategy_actor, strategy_mode;
    fdps_saved_cell focus_cell, next_focus_cell;
    uint8_t focus_frames, next_focus_frames;
    uint32_t spawn_us;
    const struct fdps_field_arrival_sequence *arrival_sequence;
    const struct fdps_field_arrival_strategy *arrival_strategy;
    const struct fdps_field_arrival_script *arrival_script;
    const struct fdps_field_arrival_departure *arrival_departure;
    uint8_t departure_actor;
    const struct fdps_field_landing *landing;
    uint8_t landing_actor, landing_next, portrait, choice_step;
    bool hold_camera, show_cursor, opened_chest;
    const struct fdps_field_turn_followup *followup;
    const struct fdps_field_turn_step *turn_step, *turn_end;
} fdps_field_event_action;

/* 每阵营从 next = 0 依次扫描活动 MAP。播放 fragment 或 script 后继续当前事件。 */
bool fdps_session_next_field_event(fdps_session *session, uint8_t side, unsigned *next, fdps_field_event_action *action);
bool fdps_session_continue_field_event(fdps_session *session, fdps_field_event_action *action);
bool fdps_session_field_arrival(const fdps_session *session, fdps_saved_cell cell, unsigned mode,
                                fdps_field_event_action *action);
bool fdps_session_field_walk_event(const fdps_session *session, fdps_field_event_action *action);
bool fdps_session_begin_field_landing(fdps_session *session, unsigned actor, fdps_field_event walk_event,
                                      fdps_field_event_action *action);
bool fdps_session_answer_field_landing(fdps_field_event_action *action, bool refused);
bool fdps_session_commit_field_march(fdps_session *session, fdps_field_event_action *arrival);
bool fdps_session_commit_field_ai_wait(fdps_session *session, fdps_field_event_action *arrival);
bool fdps_session_finish_field_status(fdps_session *session, uint8_t side);
void fdps_session_clear_field_actions(fdps_session *session);
bool fdps_session_field_can_give(const fdps_session *session);
bool fdps_session_begin_field_give(fdps_session *session, unsigned slot);
const fdps_saved_unit *fdps_session_field_give_recipient(const fdps_session *session, bool *full);
bool fdps_session_commit_field_give(fdps_session *session, int exchange_slot);
bool fdps_session_field_gave_item(const fdps_session *session);
bool fdps_session_finish_field_give(fdps_session *session);
bool fdps_session_discard_field_item(fdps_session *session, int slot);
bool fdps_session_equip_field_item(fdps_session *session, unsigned slot, bool *equipped);
/* 保留原物品槽，按 ITEM.DAT 射程和阵营准备可用目标。 */
bool fdps_session_begin_field_cure(fdps_session *session, unsigned slot);
bool fdps_session_select_field_item(fdps_session *session, fdps_saved_cell center);
bool fdps_session_next_field_effect(fdps_session *session, fdps_field_effect_step *step);
bool fdps_session_field_cure(const fdps_session *session, fdps_field_cure *cure);
bool fdps_session_face_field_item_ray(fdps_session *session);
/* 闪白结束时写入 HP 或 MP，返回浮字显示的未截顶数值。MP 道具在浮字前扣除。 */
bool fdps_session_apply_field_hp_recovery(fdps_session *session, unsigned *amount);
bool fdps_session_apply_field_item_result(fdps_session *session, fdps_field_cure_kind kind, unsigned *amount);
bool fdps_session_apply_reusable_hp(fdps_session *session, unsigned amounts[FDPS_SAVE_ACTOR_CAPACITY]);
bool fdps_session_begin_damage_item(fdps_session *session, unsigned *saf);
bool fdps_session_apply_damage_item(fdps_session *session, unsigned amounts[FDPS_SAVE_ACTOR_CAPACITY]);
bool fdps_session_settle_damage_item(fdps_session *session);
bool fdps_session_begin_story_item(fdps_session *session, unsigned *fragment, uint8_t *portrait);
void fdps_session_abort_item_presentation(fdps_session *session);
bool fdps_session_apply_story_item(fdps_session *session);
bool fdps_session_commit_field_cure(fdps_session *session);
bool fdps_session_use_field_item_without_effect(fdps_session *session, fdps_saved_cell center);
/* 从预定落点准备目标，暂存于路线对象。取消后光标返回落点。 */
bool fdps_session_begin_targets(fdps_session *session);
bool fdps_session_has_attack_target(const fdps_session *session);
void fdps_session_cancel_targets(fdps_session *session);
unsigned fdps_session_target_count(const fdps_session *session);
bool fdps_session_target_cell(const fdps_session *session, unsigned x, unsigned y);
bool fdps_session_select_target(fdps_session *session, unsigned x, unsigned y);
bool fdps_session_focus_target(fdps_session *session, bool backward);
/* 借用当前行动方与目标记录，失败时保留输出。 */
bool fdps_session_target_pair(const fdps_session *session, const fdps_saved_unit **attacker,
                              const fdps_saved_unit **target);
/* 入场前复核当前目标的反击条件，仅读武器射程。 */
bool fdps_session_field_counter_available(const fdps_session *session, bool *counter);
/* 普攻按实际出手时钟取随机值，演出结束后一次提交临时攻防状态。 */
bool fdps_session_begin_field_attack(fdps_session *session);
fdps_field_attack_step fdps_session_field_attack_next(const fdps_session *session);
bool fdps_session_prepare_short_strike(fdps_session *session, fdps_field_attack_step step);
bool fdps_session_short_weapon_status(fdps_session *session, fdps_field_attack_step step, bool *inflicted);
bool fdps_session_short_aim(fdps_session *session, fdps_field_attack_step step, bool *critical);
bool fdps_session_roll_field_attack(fdps_session *session, fdps_field_attack_step step, fdps_attack_hit *hit);
bool fdps_session_commit_field_encounter(fdps_session *session, fdps_attack_animation *animation);
/* 离线用已记录的演出间隔连续执行攻防，传 NULL 时不插入演出间隔。 */
bool fdps_session_commit_field_attack(fdps_session *session, const fdps_field_attack_timing *timing,
                                      fdps_attack_animation *animation, uint64_t *elapsed);
/* 倒地、奖励和升级演出结束后，登记攻击者已行动。 */
void fdps_session_finish_field_attack(fdps_session *session);
enum { FDPS_FIELD_LOOT_ITEM = 0, FDPS_FIELD_LOOT_FUNDS = 1, FDPS_FIELD_LOOT_EVENT = 2, FDPS_FIELD_LOOT_DIALOGUE = 3,
       FDPS_FIELD_LOOT_VICTORY = 4, FDPS_FIELD_LOOT_DEFEAT = 5, FDPS_FIELD_LOOT_NONE = 255 };
typedef struct {
    unsigned source;
    uint8_t kind;
    int16_t value;
} fdps_field_loot;
typedef struct {
    enum { FDPS_STORY_DONE, FDPS_STORY_COLLAPSE, FDPS_STORY_DIALOGUE, FDPS_STORY_QUESTION } kind;
    uint8_t fragment, portrait;
} fdps_field_story_step;
/* sub_3AE80 @0x3ae80 在胜利判定后增援、询问，也可撤回胜利并返回战场。 */
bool fdps_session_step_victory_story(fdps_session *session, bool refused, fdps_field_story_step *step);
/* 首次传入零游标。倒地、对白或答复演出完成后，继续同一条记录。 */
bool fdps_session_step_fallen_event(fdps_session *session, const fdps_field_loot *event, unsigned recipient, fdps_field_story *story,
                                    bool refused, fdps_field_story_step *step);
/* 在倒地演出移除单位前，按其槽位顺序读取奖励记录。 */
size_t fdps_session_field_loot(const fdps_session *session,
                               fdps_field_loot loot[FDPS_SAVE_ACTOR_CAPACITY]);
bool fdps_session_commit_fallen_result(fdps_session *session, const fdps_field_loot *event);
bool fdps_session_replace_field_loot(fdps_session *session, unsigned actor, unsigned slot, unsigned item);
/* sub_1DD30 @0x1dd30 在经验浮字结束后结算成长。演出结束时才写入余额。 */
bool fdps_session_apply_field_growth(fdps_session *session, unsigned actor, uint8_t amount, uint8_t *balance);
uint32_t fdps_session_funds(const fdps_session *session);
/* 对已提交的快照调整资金，越界或等待其他操作时保留原值。 */
bool fdps_session_adjust_funds(fdps_session *session, int32_t delta);
typedef enum {
    FDPS_VILLAGE_TRADE_ERROR, FDPS_VILLAGE_TRADE_READY, FDPS_VILLAGE_TRADE_FULL, FDPS_VILLAGE_TRADE_FUNDS
} fdps_village_trade_result;
uint32_t fdps_session_village_funds(const fdps_active_snapshot *party);
bool fdps_session_village_gift(fdps_active_snapshot *party, unsigned item, unsigned from_stage, unsigned excluded_member);
bool fdps_session_village_revive(fdps_active_snapshot *party, uint16_t costs[FDPS_SAVE_ROSTER_CAPACITY]);
const char *fdps_session_church_glow(uint8_t class_id);
/* 买入时选择货品编号，卖出时选择名册成员的实际物品槽。 */
fdps_village_trade_result fdps_session_village_trade(const fdps_disc *disc, fdps_active_snapshot *party,
                                                     unsigned member, unsigned selection, bool sell,
                                                     bool trade_in, bool commit, int *price);
fdps_village_trade_result fdps_session_village_transfer(const fdps_disc *disc, fdps_active_snapshot *party,
                                                        unsigned sender, unsigned slot, unsigned recipient);
/* 按活动记录下标检查单位是否在有效地图内且存活。下标无效或会话未提交时保留输出。 */
bool fdps_session_unit_alive(const fdps_session *session, unsigned index, bool *alive);
/* 在第一处空槽放入未装备的物品。目标离场或满包时沿未领取分支。 */
bool fdps_session_award_item(fdps_session *session, unsigned index, unsigned item, bool commit, bool *awarded);
/* 活动记录的离场位优先于行动位。此检查不依赖单位坐标。 */
bool fdps_session_has_acted_unit(const fdps_session *session);
bool fdps_session_toggle_field_setting(fdps_session *session, unsigned choice, uint8_t *value);
bool fdps_session_can_save(const fdps_session *session, unsigned entry);
fd2_replace_result fdps_session_save(const fdps_session *session, const char *path, unsigned entry);

#endif
