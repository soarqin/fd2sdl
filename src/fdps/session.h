#ifndef FDPS_SESSION_H
#define FDPS_SESSION_H

#include "resume.h"
#include "profile.h"

typedef struct fdps_scene_route fdps_scene_route;
enum { FDPS_EXPERIENCE_PER_LEVEL = 100, FDPS_PLAYER_SIDE = 2, FDPS_ATTACK_MAX_STRIKES = 2 };

typedef struct {
    uint64_t classes, icons[(UINT8_MAX + 1) / 64];
    bool configured;
} fdps_status_immunity;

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
    uint64_t random_state;
    bool random_seeded;
    uint32_t field_random_state; /* Watcom rand，存档不包含该状态。 */
    unsigned field_attack_actor; /* 待结束攻击的单位槽加一。零表示没有演出。 */
    bool final_victory, field_event_defeat;
    uint8_t experience_per_action; /* 自定义关卡奖励，成功替换快照后由新场景重新配置。 */
    bool learn_spells_on_level_up, stat_attacks, weapon_effects;
    fdps_status_immunity weapon_immunity;
} fdps_session;

typedef struct {
    unsigned x, y, width, height;
} fdps_grid_view;

typedef enum {
    FDPS_ROUTE_NONE,
    FDPS_ROUTE_STOP,
    FDPS_ROUTE_TRANSIT,
    FDPS_ROUTE_CONTROL_STOP
} fdps_route_cell_kind;

typedef struct {
    uint16_t strike, counter;
    bool countered; /* 反击执行且伤害为零时，由结算函数设置。 */
} fdps_attack_damage;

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

typedef struct {
    uint16_t damage_min, damage_max;
    uint8_t hit_chance, critical_chance, strikes;
} fdps_attack_forecast;

typedef struct {
    uint16_t hp, mp;
} fdps_recovery;

typedef enum {
    FDPS_SPELL_DAMAGE, FDPS_SPELL_RECOVER, FDPS_SPELL_HINDER, FDPS_SPELL_DRAIN,
    FDPS_SPELL_BOOST, FDPS_SPELL_DISPEL, FDPS_SPELL_REVIVE
} fdps_spell_kind;

enum {
    FDPS_BOOST_ATTACK = 1, FDPS_BOOST_DEFENSE = 2, FDPS_BOOST_ACCURACY = 4,
    FDPS_BOOST_ALL = FDPS_BOOST_ATTACK | FDPS_BOOST_DEFENSE | FDPS_BOOST_ACCURACY
};

typedef struct {
    uint16_t mp_cost, amount, mp_amount; /* amount 和 mp_amount 分别为 HP、MP 效果上限。 */
    int16_t damage_power;
    uint8_t range, radius, landing_budget; /* 表内零射程使用落点周围的地形耗费上限。 */
    fdps_spell_kind kind;
    uint8_t class_id, min_level, boosts, side_mode;
    uint8_t hp_min_percent, hp_max_percent; /* 两个值均为 0 时使用固定回复量。 */
    uint8_t learned_slot; /* 1 至 40 对应习得位图，0 时不限。 */
    uint8_t hit_chance;
    bool requires_class, range_from_table, radius_from_table, has_hit_chance, damage_from_table;
    fdps_status_immunity immunity;
} fdps_spell;

typedef struct {
    fdps_saved_cell cell;
    uint8_t actor, boosts;
    uint16_t damage, damage_min, mp_loss, recovery_hp_min;
    uint32_t damage_base; /* 波动以未截断至目标 HP 的基值计算。 */
    fdps_recovery recovery;
    bool immune;
} fdps_spell_effect;

typedef enum {
    FDPS_CAST_REJECTED, FDPS_CAST_APPLIED, FDPS_CAST_PARTIAL, FDPS_CAST_MISSED, FDPS_CAST_IMMUNITY
} fdps_cast_result;

typedef enum { FDPS_ITEM_NONE, FDPS_ITEM_HEAL, FDPS_ITEM_GIVE, FDPS_ITEM_EQUIP, FDPS_ITEM_DISCARD } fdps_item_kind;

typedef struct {
    fdps_item_kind kind;
    uint16_t restore_hp, restore_mp;
    uint8_t id, range;
} fdps_item_action;

typedef enum { FDPS_FIELD_CURE_HP = 11, FDPS_FIELD_CURE_POISON = 22, FDPS_FIELD_CURE_LOCK = 24 } fdps_field_cure_kind;

typedef struct {
    fdps_saved_cell cell;
    unsigned target, slot;
    uint8_t id;
    fdps_field_cure_kind kind;
    bool had_status;
} fdps_field_cure;

typedef struct {
    uint16_t price;
    fdps_recovery limit;
} fdps_recovery_service;

typedef struct {
    uint8_t slot, min_level, required_item;
    bool requires_item;
} fdps_promotion_service;

typedef struct {
    unsigned actor, roster;
    fdps_saved_unit before[2], after[2]; /* 按活动单位、名册角色顺序。 */
} fdps_promotion_quote;

typedef bool (*fdps_attack_resolver)(const fdps_saved_unit *attacker, fdps_saved_cell landing,
                                    const fdps_saved_unit *defender, fdps_attack_damage *damage, void *userdata);

enum { FDPS_ACTION_WAIT = -1 };

typedef struct {
    unsigned stage, turn, actor;
    fdps_saved_cell landing;
    int target; /* 活动记录编号，FDPS_ACTION_WAIT 表示待机。 */
} fdps_enemy_action;

typedef enum { FDPS_ENEMY_DEFAULT, FDPS_ENEMY_WAIT, FDPS_ENEMY_GUARD, FDPS_ENEMY_PURSUE } fdps_enemy_mode;

typedef enum { FDPS_VICTORY_CLEAR, FDPS_VICTORY_REACH, FDPS_VICTORY_TURN } fdps_victory_kind;

typedef struct {
    fdps_victory_kind kind;
    fdps_saved_cell cell;
    uint8_t turn;
} fdps_victory_condition;

/* 0 为活动快照，1 至 3 为手工槽。准备期间仍可显示当前场景。 */
bool fdps_session_begin_load(fdps_session *session, const char *path, unsigned entry);
/* 内存交接复制调用方提交的完整快照。 */
bool fdps_session_begin_active(fdps_session *session, const fdps_active_snapshot *snapshot);
/* 从下一关模板准备候选，按配置承接己方进度。失败保留 next 和当前会话。 */
bool fdps_session_load_next(const fdps_session *session, const char *path, bool carry_party,
                            fdps_active_snapshot *next);
/* 提交失败保留候选、当前场景与光盘，允许再次确认。 */
fdps_disc_result fdps_session_commit(fdps_session *session, int (*release)(void *), void *userdata);
void fdps_session_cancel(fdps_session *session);
void fdps_session_close(fdps_session *session);

fdps_saved_cell fdps_session_cursor(const fdps_session *session);
bool fdps_session_contains_cell(const fdps_session *session, fdps_saved_cell cell);
bool fdps_session_move_cursor(fdps_session *session, int dx, int dy);
/* 按行、列循环定位在场单位，占用同一格的记录只停留一次。 */
bool fdps_session_focus_actor(fdps_session *session, bool backward);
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
bool fdps_session_commit_wait(fdps_session *session);
/* 原版单位移动到拟定落点时保留朝向，行动提交前仍使用起点作为存档坐标。 */
void fdps_session_face_route_actor(fdps_session *session, uint8_t facing);
bool fdps_session_commit_field_wait(fdps_session *session, bool *restored_hp);
/* 原版阵营行动。8 号策略无需行动，其他策略须准备实际路线。 */
bool fdps_session_field_actor_ready(const fdps_session *session, unsigned index, uint8_t side);
bool fdps_session_field_round_ready(const fdps_session *session);
size_t fdps_session_field_round_rest_slots(const fdps_session *session, unsigned slots[FDPS_SAVE_ACTOR_CAPACITY]);
void fdps_session_apply_field_round_rest(fdps_session *session, const unsigned *slots, size_t count);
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
/* 战斗演出读取已选中心和有序目标。 */
const fdps_field_spell_choice *fdps_session_field_spell(const fdps_session *session);
/* 扣费与每个命中点分开处理，演出结束前保留活动记录。 */
bool fdps_session_charge_field_spell(fdps_session *session, uint16_t *mp);
bool fdps_session_roll_field_spell_hit(fdps_session *session, unsigned target, uint16_t *hp, bool *hit);
bool fdps_session_spell_on_map(const fdps_session *session);
typedef struct {
    unsigned value;
    enum { FDPS_MAP_SPELL_NONE, FDPS_MAP_SPELL_DAMAGE, FDPS_MAP_SPELL_HEAL, FDPS_MAP_SPELL_MISS,
           FDPS_MAP_SPELL_CURE } kind;
} fdps_map_spell_result;
bool fdps_session_resolve_map_spell(fdps_session *session, fdps_map_spell_result results[FDPS_SAVE_ACTOR_CAPACITY]);
bool fdps_session_commit_field_spell(fdps_session *session);
uint8_t fdps_session_field_spell_experience(const fdps_session *session);
/* 敌方优先遍历只为高分道具及法术候选准备行动，零分的扫描耗时也会返回。 */
bool fdps_session_begin_field_ai(fdps_session *session, unsigned index, bool priority, uint64_t *work_ns);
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
    FDPS_FIELD_DEFEATED_BY_EVENT
} fdps_field_outcome;
fdps_field_outcome fdps_session_field_outcome(const fdps_session *session);
bool fdps_session_stage26_bad_ending(const fdps_active_snapshot *snapshot);
/* 最终关的胜利事件已执行后，原版让仍在场的敌人进入倒地演出。 */
void fdps_session_finish_final_enemies(fdps_session *session);
/* 生成胜利演出使用的队伍副本，保留原战场直至演出资源就绪。 */
bool fdps_session_prepare_victory(const fdps_session *session, fdps_active_snapshot *result);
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
    bool hold_camera, landing_cursor;
    const struct fdps_field_turn_followup *followup;
    const struct fdps_field_turn_step *turn_step, *turn_end;
} fdps_field_event_action;

/* 每阵营从 next = 0 依次扫描活动 MAP。播放 fragment 或 script 后继续当前事件。 */
bool fdps_session_next_field_event(fdps_session *session, uint8_t side, unsigned *next, fdps_field_event_action *action);
bool fdps_session_continue_field_event(fdps_session *session, fdps_field_event_action *action);
bool fdps_session_field_arrival(const fdps_session *session, fdps_saved_cell cell, unsigned mode,
                                fdps_field_event_action *action);
bool fdps_session_begin_field_landing(fdps_session *session, unsigned actor, fdps_field_event_action *action);
bool fdps_session_answer_field_landing(fdps_field_event_action *action, bool refused);
bool fdps_session_commit_field_march(fdps_session *session, fdps_field_event_action *arrival);
bool fdps_session_commit_field_ai_wait(fdps_session *session, fdps_field_event_action *arrival);
bool fdps_session_finish_field_status(fdps_session *session, uint8_t side);
void fdps_session_clear_field_actions(fdps_session *session);
/* 从待定落点准备物品行动。换装和弃置使用自己的库存，交接或回复可选接收单位。 */
bool fdps_session_begin_item(fdps_session *session, fdps_item_action item);
fdps_item_kind fdps_session_item_preview(const fdps_session *session, uint8_t *id, fdps_recovery *gain);
bool fdps_session_item_preview_equipped(const fdps_session *session);
void fdps_session_cancel_item(fdps_session *session);
/* 复核物品、目标和路线，再提交效果、库存及行动。 */
bool fdps_session_commit_item(fdps_session *session);
bool fdps_session_field_can_give(const fdps_session *session);
/* 保留原物品槽，按 ITEM.DAT 射程和阵营准备可用目标。 */
bool fdps_session_begin_field_cure(fdps_session *session, unsigned slot);
bool fdps_session_field_cure(const fdps_session *session, fdps_field_cure *cure);
/* 回复效果命中后写入生命值，返回演出显示的未截顶数值。 */
bool fdps_session_apply_field_hp_recovery(fdps_session *session, unsigned *amount);
bool fdps_session_commit_field_cure(fdps_session *session);
/* 从预定落点准备目标，暂存于路线对象。取消后光标返回落点。 */
bool fdps_session_begin_targets(fdps_session *session);
bool fdps_session_has_attack_target(const fdps_session *session);
/* 表内射程可表示地形预算或单向距离。 */
unsigned fdps_spell_line_length(const fdps_spell *spell);
bool fdps_spell_valid_range(const fdps_spell *spell);
/* 核对参数是否就绪以及习得、职业和等级资格。 */
bool fdps_spell_available(const fdps_spell *spell, const fdps_saved_unit *caster);
/* 从同一个预定落点选择自定义法术的目标，确认前保留 MP 和快照。 */
bool fdps_session_begin_spell_targets(fdps_session *session, fdps_spell spell);
/* 含从落点施法的预览，此时没有单独可选的目标。 */
bool fdps_session_has_spell_targets(const fdps_session *session);
/* 预览所选范围内的单位和效果值。选择失效时返回零，保留输出。 */
unsigned fdps_session_spell_effects(const fdps_session *session, fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY]);
void fdps_session_cancel_targets(fdps_session *session);
unsigned fdps_session_target_count(const fdps_session *session);
bool fdps_session_target_cell(const fdps_session *session, unsigned x, unsigned y);
bool fdps_session_select_target(fdps_session *session, unsigned x, unsigned y);
bool fdps_session_focus_target(fdps_session *session, bool backward);
/* 借用当前行动方与目标记录，失败时保留输出。 */
bool fdps_session_target_pair(const fdps_session *session, const fdps_saved_unit **attacker,
                              const fdps_saved_unit **target);
/* 复核当前选择，按落点判断是否可预览反向射程内的动作。 */
bool fdps_session_prepare_attack_preview(const fdps_session *session, fdps_attack_animation *preview);
/* 用当前选择和已读的武器参数计算数值预览，无文件读取或随机取值。 */
bool fdps_session_attack_forecast(const fdps_session *session, fdps_attack_forecast *forecast);
/* 复核路线与选中目标后结算。resolve 为空时使用已启用的数值规则，失败保留输出。 */
bool fdps_session_commit_attack(fdps_session *session, fdps_attack_resolver resolve, void *userdata,
                                fdps_attack_animation *animation);
/* 入场前复核当前目标的反击条件，仅读武器射程。 */
bool fdps_session_field_counter_available(const fdps_session *session, bool *counter);
/* 普攻按实际出手时钟取随机值，演出结束后一次提交临时攻防状态。 */
bool fdps_session_begin_field_attack(fdps_session *session);
fdps_field_attack_step fdps_session_field_attack_next(const fdps_session *session);
bool fdps_session_roll_field_attack(fdps_session *session, fdps_field_attack_step step, fdps_attack_hit *hit);
bool fdps_session_commit_field_encounter(fdps_session *session, fdps_attack_animation *animation);
/* 用已记录的演出间隔连续执行同一组攻防步骤。 */
/* 简短模式传 NULL，在同一时钟内按完整的出手和反击顺序结算。 */
bool fdps_session_commit_field_attack(fdps_session *session, const fdps_field_attack_timing *timing,
                                      fdps_attack_animation *animation, uint64_t *elapsed);
/* 倒地、奖励和升级演出结束后，登记攻击者已行动。 */
void fdps_session_finish_field_attack(fdps_session *session);
enum { FDPS_FIELD_LOOT_ITEM = 0, FDPS_FIELD_LOOT_FUNDS = 1, FDPS_FIELD_LOOT_VICTORY = 4, FDPS_FIELD_LOOT_NONE = 255 };
typedef struct {
    unsigned source;
    uint8_t kind;
    int16_t value;
} fdps_field_loot;
/* 在倒地演出移除单位前，按其槽位顺序读取奖励记录。 */
size_t fdps_session_field_loot(const fdps_session *session,
                               fdps_field_loot loot[FDPS_SAVE_ACTOR_CAPACITY]);
bool fdps_session_commit_final_victory(fdps_session *session, const fdps_field_loot *event);
bool fdps_session_replace_field_loot(fdps_session *session, unsigned actor, unsigned slot, unsigned item);
/* sub_1DD30 @0x1dd30 在经验浮字结束后结算成长。演出结束时才写入余额。 */
bool fdps_session_apply_field_growth(fdps_session *session, unsigned actor, uint8_t amount, uint8_t *balance);
/* 复核路线、射程和 MP 后一次提交移动与法术效果。失败保留预览和快照。 */
bool fdps_spell_supports_hit_chance(fdps_spell_kind kind);
fdps_cast_result fdps_session_commit_spell(fdps_session *session);
/* 处理调用方在当前敌方阶段给出的单次行动。攻击成功后才写入演出参数。 */
bool fdps_session_commit_enemy_action(fdps_session *session, const fdps_enemy_action *action,
                                      fdps_attack_resolver resolve, void *userdata, fdps_attack_animation *animation);
/* 为自定义敌方回合选取下一条移动、待机或普通攻击指令，保留当前快照。 */
bool fdps_session_prepare_enemy_action(const fdps_session *session, fdps_enemy_mode mode, fdps_enemy_action *action);
/* 战场的手动回合交接要求在场单位均已行动，并有己方单位在场。 */
bool fdps_session_round_ready(const fdps_session *session);
/* 有在场己方单位且在场己方单位均已行动时，可进入敌方阶段。 */
bool fdps_session_player_phase_ready(const fdps_session *session);
/* 自定义敌方回合只等待己方和敌方可行动单位。 */
bool fdps_session_configured_round_ready(const fdps_session *session, bool player_only);
/* 对方阶段结算后，按预期关卡和回合交接至下一回合。 */
bool fdps_session_finish_round(fdps_session *session, unsigned stage, unsigned turn);
uint32_t fdps_session_funds(const fdps_session *session);
/* 对已提交的快照调整资金，越界或等待其他操作时保留原值。 */
bool fdps_session_adjust_funds(fdps_session *session, int32_t delta);
const fdps_saved_unit *fdps_session_preparation_actor(const fdps_session *session, unsigned index);
/* 自定义战前商店操作活动单位区。负值买入，正值卖出。预览只校验。 */
bool fdps_session_shop_trade(fdps_session *session, unsigned index, unsigned id, int32_t delta, bool commit);
typedef enum {
    FDPS_VILLAGE_TRADE_ERROR, FDPS_VILLAGE_TRADE_READY, FDPS_VILLAGE_TRADE_FULL, FDPS_VILLAGE_TRADE_FUNDS
} fdps_village_trade_result;
uint32_t fdps_session_village_funds(const fdps_active_snapshot *party);
bool fdps_session_village_revive(fdps_active_snapshot *party, uint16_t costs[FDPS_SAVE_ROSTER_CAPACITY]);
const char *fdps_session_church_glow(uint8_t class_id);
/* 买入时选择货品编号，卖出时选择名册成员的实际物品槽。 */
fdps_village_trade_result fdps_session_village_trade(const fdps_disc *disc, fdps_active_snapshot *party,
                                                     unsigned member, unsigned selection, bool sell,
                                                     bool trade_in, bool commit, int *price);
fdps_village_trade_result fdps_session_village_transfer(const fdps_disc *disc, fdps_active_snapshot *party,
                                                        unsigned sender, unsigned slot, unsigned recipient);
/* 预览写出实际回复量，确认时复核这份报价再提交扣款与回复。 */
bool fdps_session_preparation_recover(fdps_session *session, unsigned index, fdps_recovery_service service,
                                      fdps_recovery *quote, bool commit);
/* 预览保留快照。确认复核两份角色记录、数值表和图标，再一起提交。 */
bool fdps_session_preparation_promote(fdps_session *session, unsigned index, fdps_promotion_service service,
                                      fdps_promotion_quote *quote, bool commit);
/* 按活动记录下标检查单位是否在有效地图内且存活。下标无效或会话未提交时保留输出。 */
bool fdps_session_unit_alive(const fdps_session *session, unsigned index, bool *alive);
/* 按活动记录下标对在场单位施加剧情伤害，沿用战斗的 HP 和离场写入。 */
bool fdps_session_damage_unit(fdps_session *session, unsigned index, uint16_t damage);
/* 在第一处空槽放入未装备的物品。目标离场或满包时沿未领取分支。 */
bool fdps_session_award_item(fdps_session *session, unsigned index, unsigned item, bool commit, bool *awarded);
/* 检查到达格是否位于已准备或已提交的场景内。 */
bool fdps_session_validate_victory(const fdps_resume_state *scene, const fdps_victory_condition *victory);
/* 仅按已提交的快照判断自定义战斗的过关条件。 */
bool fdps_session_victory_reached(const fdps_session *session, const fdps_victory_condition *victory);
/* 按当前光标和视图容量计算 DTL 中的可见范围。 */
fdps_grid_view fdps_session_grid_view(const fdps_session *session, unsigned columns, unsigned rows);
/* 用临时显示坐标计算同一可见范围。 */
fdps_grid_view fdps_session_grid_view_at(const fdps_session *session, fdps_saved_cell cursor,
                                       unsigned columns, unsigned rows);
/* 活动记录的离场位优先于行动位。此检查不依赖单位坐标。 */
bool fdps_session_has_acted_unit(const fdps_session *session);
bool fdps_session_can_save(const fdps_session *session, unsigned entry);
fd2_replace_result fdps_session_save(const fdps_session *session, const char *path, unsigned entry);

#endif
