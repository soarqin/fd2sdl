#ifndef FDPS_RESUME_H
#define FDPS_RESUME_H

#include "disc.h"
#include "save.h"
#include "common/settings/options.h"
#include "common/video/palette.h"

enum { FDPS_RESUME_LAYER_CAPACITY = 6 };
enum { FDPS_TILE_PREVIEW_SIDE = 24 };
enum { FDPS_MOVEMENT_CLASS_COUNT = 40, FDPS_MOVEMENT_TERRAIN_COUNT = 8 };
enum { FDPS_ATTACK_AXIAL_RANGE = 16 };
enum { FDPS_ITEM_COUNT = 251 };
enum { FDPS_PROMOTION_SLOT_COUNT = 4, FDPS_GROWTH_RECORD_COUNT = 60 };

typedef struct {
    uint8_t rgba[FDPS_TILE_PREVIEW_SIDE * FDPS_TILE_PREVIEW_SIDE * 4];
    uint8_t indices[FDPS_TILE_PREVIEW_SIDE * FDPS_TILE_PREVIEW_SIDE];
} fdps_tile_preview;

typedef struct {
    uint8_t flags;
    uint8_t bytes_1_3[3];
} fdps_tile_attribute;

typedef struct {
    unsigned width, height;
    uint16_t *tiles;
    unsigned attribute_count;
    fdps_tile_attribute *attributes;
} fdps_resume_layer;

typedef struct {
    unsigned width, height;
    uint8_t *cells;
} fdps_resume_detail;

typedef struct {
    unsigned count;
    uint8_t ids[FDPS_SAVE_ACTOR_CAPACITY]; /* 按槽号排列的图标编号。 */
    uint8_t actor_slots[FDPS_SAVE_ACTOR_CAPACITY]; /* 按活动单位顺序排列的槽号。 */
    fdps_tile_preview *previews; /* 每槽保留该图标的首帧。 */
} fdps_resume_icons;

typedef struct {
    fdps_active_snapshot snapshot;
    unsigned layer_count;
    fdps_resume_layer layers[FDPS_RESUME_LAYER_CAPACITY];
    fdps_resume_detail detail;
    fdps_resume_icons icons;
    fdps_tile_preview *base_tiles;
    unsigned base_tile_count;
    uint8_t palette[FD2_PALETTE_SIZE];
    bool has_movement_costs, has_item_table;
    uint8_t attack_costs[FDPS_MOVEMENT_TERRAIN_COUNT];
    uint8_t movement_costs[FDPS_MOVEMENT_CLASS_COUNT][FDPS_MOVEMENT_TERRAIN_COUNT];
    uint8_t critical_chance[FDPS_MOVEMENT_CLASS_COUNT];
    uint8_t spell_damage_percent[FDPS_MOVEMENT_CLASS_COUNT];
} fdps_resume_state;

enum {
    FDPS_WEAPON_EFFECT_LOCK = 1, FDPS_WEAPON_EFFECT_DOUBLE, FDPS_WEAPON_EFFECT_CRITICAL, FDPS_WEAPON_EFFECT_POISON
};

typedef struct {
    uint8_t minimum, maximum, effect, effect_value;
} fdps_weapon_range;

typedef enum {
    FDPS_WEAPON_RANGE_ERROR = -1, FDPS_WEAPON_RANGE_NONE, FDPS_WEAPON_RANGE_OK
} fdps_weapon_range_status;

/* 读取首件已装备武器的射程。仅在返回 OK 时写入 range。 */
fdps_weapon_range_status fdps_resume_weapon_range(const fdps_disc *disc, const fdps_saved_unit *unit,
                                                 fdps_weapon_range *range);
/* 重新计算装备与状态修正后的属性。失败保留单位。 */
bool fdps_resume_refresh_combat_stats(const fdps_disc *disc, fdps_saved_unit *unit);
/* 共用一个装备表重算候选记录。失败时由调用方丢弃这些候选。 */
bool fdps_resume_refresh_combat_stats_batch(const fdps_disc *disc, fdps_saved_unit *units, unsigned count);
unsigned fdps_resume_level_limit(unsigned icon);
bool fdps_resume_field_experience(const fdps_disc *disc, fdps_saved_unit *unit, unsigned amount, uint32_t *random,
                                  fd_growth_mode mode, uint8_t *balance);
bool fdps_resume_sync_victory(const fdps_disc *disc, fdps_active_snapshot *snapshot);
bool fdps_resume_enemy_reward(const fdps_disc *disc, unsigned stage, unsigned icon, unsigned *reward);
typedef struct {
    int16_t power;
    uint8_t hit_chance, range, area, mp_cost, side_mode;
} fdps_spell_parameters;
/* 按原始编号读取法术参数。失败保留输出。 */
bool fdps_resume_read_spell_parameters(const fdps_disc *disc, fdps_spell_parameters parameters[FDPS_SAVE_SPELL_COUNT]);
typedef struct {
    int16_t attack, defense, accuracy, evasion, power;
    uint16_t price;
    uint8_t type, effect, range, ai_side_mode, area, side_mode;
} fdps_item_parameters;
/* sub_252B0 @0x252b0 和 sub_13040 @0x13040 按持有的物品编号读表。 */
bool fdps_resume_read_items(const fdps_disc *disc, const fdps_saved_unit *unit,
                            fdps_item_parameters parameters[FDPS_SAVED_ITEM_SLOTS]);
enum { FDPS_SHOP_ITEM, FDPS_SHOP_WEAPON, FDPS_SHOP_HIDDEN, FDPS_SHOP_COUNT,
       FDPS_VILLAGE_CHURCH = FDPS_SHOP_COUNT, FDPS_VILLAGE_TAVERN, FDPS_SHOP_OFFER_CAPACITY = 12 };
typedef struct {
    unsigned count;
    uint8_t ids[FDPS_SHOP_OFFER_CAPACITY];
    fdps_item_parameters items[FDPS_SHOP_OFFER_CAPACITY];
} fdps_village_stock;
bool fdps_resume_read_village_stock(const fdps_disc *disc, unsigned stage, unsigned group,
                                    fdps_village_stock *stock);
typedef struct {
    fdps_combat_stats stats;
    unsigned replace_slot;
    uint16_t old_price;
    uint8_t replace_mask;
    bool eligible;
} fdps_village_equipment;
bool fdps_resume_village_equipment(const fdps_disc *disc, const fdps_saved_unit *unit,
                                   const fdps_item_parameters *item, fdps_village_equipment *preview);
bool fdps_resume_equip_item(const fdps_disc *disc, fdps_saved_unit *unit, unsigned slot, bool *equipped);
/* 从安装表投影活动单位和名册记录。两个输出全部成功后才写回。 */
bool fdps_resume_project_promotion(const fdps_disc *disc, unsigned slot,
                                   const fdps_saved_unit before[2], fdps_saved_unit after[2]);
bool fdps_resume_project_church_rank(const fdps_disc *disc, const fdps_saved_unit *before, fdps_saved_unit *after);
/* 重建图标索引，成功后与单位记录一起替换。 */
bool fdps_resume_replace_actor(fdps_resume_state *state, const fdps_disc *disc, unsigned index, const fdps_saved_unit *actor);
bool fdps_resume_refresh_actor_icons(fdps_resume_state *state, const fdps_disc *disc);

typedef struct fdps_resume_pending fdps_resume_pending;

/* 读取并准备活动快照，保持当前挂载及读取位置。成功时可返回目标盘号。
 * 待恢复对象借用同一主线程的 disc，须在 disc 关闭前提交或取消。 */
fdps_resume_pending *fdps_resume_begin(fdps_disc *disc, const char *path, int *target_disc);

/* 复制内存快照并准备场景，沿用相同的确认、取消和换盘重试流程。失败保留 target_disc。 */
fdps_resume_pending *fdps_resume_begin_active(fdps_disc *disc, const fdps_active_snapshot *snapshot, int *target_disc);

/* sub_30CC0 @0x30cc0 在进入战场和离村时共用关号对应的盘号。 */
int fdps_stage_disc(unsigned stage);

/* 为待读快照选择目标盘目录，保留当前场景。确认时核验，失败后保留选择供重试。 */
bool fdps_resume_select_directory(fdps_resume_pending *pending, const char *directory);
const char *fdps_resume_selected_directory(const fdps_resume_pending *pending);
/* 借用已准备的活动场景，提交或取消时失效。没有活动候选时返回 NULL。 */
const fdps_resume_state *fdps_resume_pending_scene(const fdps_resume_pending *pending);
/* 借用待读活动快照的头部。没有候选或候选是手工槽时返回 NULL。 */
const fdps_saved_active_header *fdps_resume_pending_active_header(const fdps_resume_pending *pending);

/* 确认时检查并挂载目标盘，再交接场景。state 须初始化为零。
 * 失败保留 state、待恢复对象和旧盘，可重试。提交成功或取消会清空 *pending。 */
fdps_disc_result fdps_resume_commit(fdps_resume_pending **pending, fdps_resume_state *state,
                                   int (*release)(void *), void *userdata);

/* 准备手工槽及对应资源。读取成功后冻结角色区和槽头，保留原挂载。 */
fdps_resume_pending *fdps_resume_begin_manual(fdps_disc *disc, const char *path, unsigned slot, int *target_disc);
/* 提交手工槽及目标盘。失败保留 prepared、待恢复对象和原挂载。 */
fdps_disc_result fdps_resume_commit_manual(fdps_resume_pending **pending, fdps_manual_slot *prepared,
                                          int (*release)(void *), void *userdata);
void fdps_resume_cancel(fdps_resume_pending **pending);

/* 核验活动快照和安装归档，再按盘号交接挂载。失败保留旧盘、读取位置及 prepared。 */
bool fdps_resume_prepare(fdps_disc *disc, const char *path, fdps_active_snapshot *prepared,
                         int (*release)(void *), void *userdata);

/* 交接原始快照、图层索引、DTL 和单位图标索引。state 须初始化为零，失败保留 state 和旧盘。 */
bool fdps_resume_load(fdps_disc *disc, const char *path, fdps_resume_state *state,
                      int (*release)(void *), void *userdata);
/* 从安装归档准备过场地图。接续战场时传入活动快照的地形状态。 */
bool fdps_resume_load_icon_map(const fdps_disc *disc, unsigned stage, const uint8_t *terrain_state,
                              fdps_resume_state *state);
/* 应用剧情地形状态，失败时保留场景和快照。 */
bool fdps_resume_set_terrain_state(fdps_resume_state *scene, const fdps_disc *disc, unsigned index, uint8_t value);
/* 查询应用存档状态后的图块属性，返回值借用图层。图层以外返回 NULL。 */
const fdps_tile_attribute *fdps_resume_attribute_at(const fdps_resume_layer *layer, unsigned x, unsigned y);
fdps_saved_cell fdps_resume_field_cursor(const fdps_resume_state *state);
/* 读取格内的地形攻防百分比，失败保留输出。 */
bool fdps_resume_terrain_modifiers(const fdps_resume_state *state, fdps_saved_cell cell,
                                   int32_t *attack, int32_t *defense);
/* 借用底层图块的 RGBA 预览。格子超出底层或没有预览时返回 NULL。 */
const fdps_tile_preview *fdps_resume_tile_at(const fdps_resume_state *state, unsigned x, unsigned y);
/* 按活动单位顺序借用图标预览。 */
const fdps_tile_preview *fdps_resume_icon_at(const fdps_resume_state *state, unsigned actor);
const fdps_saved_unit *fdps_resume_actor_at(const fdps_resume_state *state, unsigned x, unsigned y);
/* sub_13670 从行动者下一格起按距离收集在场单位，沿射线经过异阵营时继续向前。 */
unsigned fdps_resume_ray_targets(const fdps_resume_state *state, fdps_saved_cell origin, fdps_saved_cell adjacent,
                                 unsigned distance, bool enemies, uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY]);
void fdps_resume_close(fdps_resume_state *state);

/* 核验手工槽及目标关卡的安装资源，再交接盘片和持久角色区。失败保留旧盘和 prepared。 */
bool fdps_resume_prepare_manual(fdps_disc *disc, const char *path, unsigned slot, fdps_manual_slot *prepared,
                                int (*release)(void *), void *userdata);

#endif
