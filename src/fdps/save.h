#ifndef FDPS_SAVE_H
#define FDPS_SAVE_H

#include "common/fs/host_files.h"
#include <stdint.h>

enum {
    FDPS_SAVE_MANUAL_SLOTS = 3,
    FDPS_SAVE_ACTOR_CAPACITY = 96,
    FDPS_SAVE_ROSTER_CAPACITY = 32,
    FDPS_SAVE_STAGE_META_BYTES = 0x8a3,
    FDPS_SAVE_TERRAIN_STATE_BYTES = 0x20,
    FDPS_SAVE_SPELL_BYTES = 5,
    FDPS_SAVE_SPELL_COUNT = FDPS_SAVE_SPELL_BYTES * 8
};

typedef enum {
    FDPS_SAVE_OK, FDPS_SAVE_MISSING, FDPS_SAVE_IO, FDPS_SAVE_SIZE, FDPS_SAVE_CHECKSUM
} fdps_save_result;

typedef enum {
    FDPS_SAVE_EMPTY, FDPS_SAVE_VALID, FDPS_SAVE_INVALID_COUNT
} fdps_save_entry_state;

typedef struct {
    fdps_save_entry_state state;
    unsigned stage, roster_count;
} fdps_save_slot_info;

typedef struct {
    uint32_t checksum;
    fdps_save_slot_info active;
    unsigned turn, actor_count;
    fdps_save_slot_info manual[FDPS_SAVE_MANUAL_SLOTS];
} fdps_save_info;

typedef struct {
    uint8_t x, y;
} fdps_saved_cell;

/* sub_1C2E0 @0x1c2e0 在横向与纵向位移相等时优先采用纵向朝向。 */
static inline uint8_t fdps_saved_cell_facing(fdps_saved_cell from, fdps_saved_cell to) {
    const int dx = (int)to.x - from.x, dy = (int)to.y - from.y;
    const int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    return (uint8_t)(ax > ay ? (dx > 0 ? 3 : 1) : (dy < 0 ? 2 : 0));
}

/* FDPS.EXE sub_14EA0（LE VA 0x14ea0）检查活动单位记录的 +5。 */
enum { FDPS_SAVED_UNIT_ABSENT = 0x01, FDPS_SAVED_UNIT_ACTED = 0x80 };
enum { FDPS_SAVED_ITEM_EQUIPPED = 0x40, FDPS_SAVED_ITEM_EMPTY = 0x80, FDPS_SAVED_ITEM_SLOTS = 8 };

typedef struct {
    uint8_t flags, id;
} fdps_saved_item;

typedef struct {
    fdps_saved_cell cell;
    uint8_t cache_slot, bytes_03_04[2], flags, side, icon_id;
    uint8_t character_id, byte_09; /* sub_23BC0 @0x23bc0 初始化角色编号。 */
    /* sub_25140 @0x25140 从 +0x0a 扫描八组装备标志与物品编号。 */
    fdps_saved_item items[FDPS_SAVED_ITEM_SLOTS];
    /* sub_27840 @0x27840 枚举 +0x1a 至 +0x1e，sub_282B0 @0x282b0 设置对应位。 */
    uint8_t learned_spells[FDPS_SAVE_SPELL_BYTES], byte_1f;
    /* sub_119E0 @0x119e0 读取 +0x20 的职业编号和 +0x3b 的移动力。 */
    uint8_t class_id, level;
    /* sub_24D70 @0x24d70 使用三个非零状态标志修正派生属性。 */
    uint8_t attack_boost, defense_boost, accuracy_boost;
    uint8_t poison_turns; /* sub_1FA30 @0x1fa30 读取并递减 +0x25 的中毒计数。 */
    /* sub_2BAE0 @0x2bae0 在接受单位命令前检查 +0x26 是否为零。 */
    uint8_t action_lock, bytes_27_36[0x10];
    /* sub_24D70 @0x24d70 读取有符号的攻击、防御及命中与回避基值。 */
    uint8_t base_attack_le[2], base_defense_le[2], movement_points;
    uint8_t experience, byte_3d, base_accuracy_le[2]; /* sub_1DD30 @0x1dd30 读写 +0x3c 的经验。 */
    /* sub_232B0 @0x232b0 在 0x237ea、0x237f4、0x237fe 初始化 HP、HP 上限和 MP。 */
    uint8_t hp_le[2], max_hp_le[2], mp_le[2], max_mp_le[2];
    uint8_t attack_le[2], defense_le[2], accuracy_le[2], evasion_le[2];
} fdps_saved_unit;

typedef struct {
    int16_t attack, defense, accuracy;
} fdps_base_stats;

typedef struct {
    int32_t attack, defense, accuracy, evasion;
} fdps_combat_stats;

typedef struct {
    uint8_t turn, actor_count, stage;
    fdps_saved_cell camera, cursor;
    uint8_t reserved[2], roster_count, funds_le[4];
    /* sub_23E20 @0x23e20 从 0x30d1 起恢复战斗演出、地形栏、CD 和取样音效开关。 */
    uint8_t battle_animations, show_terrain_info, cd_music, wave_effects;
} fdps_saved_active_header;

typedef struct {
    fdps_saved_active_header header;
    uint8_t stage_metadata[FDPS_SAVE_STAGE_META_BYTES];
    fdps_saved_unit roster[FDPS_SAVE_ROSTER_CAPACITY];
    fdps_saved_unit actors[FDPS_SAVE_ACTOR_CAPACITY];
    uint8_t terrain_state[FDPS_SAVE_TERRAIN_STATE_BYTES];
} fdps_active_snapshot;

typedef struct {
    uint8_t stage, roster_count, bytes_02_09[8];
} fdps_saved_manual_header;

typedef struct {
    fdps_saved_manual_header header;
    fdps_saved_unit roster[FDPS_SAVE_ROSTER_CAPACITY];
} fdps_manual_slot;

/* 核验完整文件，再分别报告快照和各手工槽的头部。失败保留 info。 */
fdps_save_result fdps_save_inspect(const char *path, fdps_save_info *info);
const char *fdps_save_error_text(fdps_save_result result);

/* 读取快照的场景元数据、完整角色区、有效单位记录及状态块。失败保留 snapshot。 */
bool fdps_save_load_active(const char *path, fdps_active_snapshot *snapshot);

/* 核对内存快照的空标记和记录数。 */
bool fdps_save_validate_active(const fdps_active_snapshot *snapshot);
void fdps_save_clear_actions(fdps_active_snapshot *snapshot);

static inline bool fdps_save_item_occupied(const fdps_saved_unit *unit, unsigned slot) {
    return slot < FDPS_SAVED_ITEM_SLOTS && !(unit->items[slot].flags & FDPS_SAVED_ITEM_EMPTY);
}
void fdps_save_remove_item(fdps_saved_unit *unit, unsigned slot);
unsigned fdps_save_unit_item_count(const fdps_saved_unit *unit);
fdps_base_stats fdps_save_unit_base_stats(const fdps_saved_unit *unit);
void fdps_save_set_unit_base_stats(fdps_saved_unit *unit, fdps_base_stats stats);
fdps_combat_stats fdps_save_unit_combat_stats(const fdps_saved_unit *unit);
void fdps_save_set_unit_combat_stats(fdps_saved_unit *unit, fdps_combat_stats stats);
uint16_t fdps_save_unit_hp(const fdps_saved_unit *unit);
uint16_t fdps_save_unit_max_hp(const fdps_saved_unit *unit);
void fdps_save_set_unit_hp(fdps_saved_unit *unit, uint16_t hp);
void fdps_save_set_unit_max_hp(fdps_saved_unit *unit, uint16_t hp);
uint16_t fdps_save_unit_mp(const fdps_saved_unit *unit);
uint16_t fdps_save_unit_max_mp(const fdps_saved_unit *unit);
void fdps_save_set_unit_mp(fdps_saved_unit *unit, uint16_t mp);
void fdps_save_set_unit_max_mp(fdps_saved_unit *unit, uint16_t mp);

/* 读取编号 1 至 3 的手工槽。保留角色区及槽头前 10 字节，失败保留 saved。 */
bool fdps_save_load_manual(const char *path, unsigned slot, fdps_manual_slot *saved);
/* sub_24830 @0x24830 从同一份文件生成三槽底图。首次存档时可接受文件缺失。 */
bool fdps_save_read_slots(const char *path, bool allow_missing, fdps_manual_slot slots[FDPS_SAVE_MANUAL_SLOTS]);

/* 按 policy 将活动快照写入新文件。base_path 为 NULL 时创建首份存档。
 * 给出基底时，沿用活动区以外及未使用单位的字节。 */
bool fdps_save_write_active(const char *base_path, const fdps_active_snapshot *snapshot,
                            const char *output, const fd2_output_policy *policy);

/* 按 policy 把手工槽写入新文件。base_path 为 NULL 时以空容器起始。
 * 给出基底时，保留槽尾、其他槽和活动快照。 */
bool fdps_save_write_manual(const char *base_path, unsigned slot, const fdps_manual_slot *saved,
                            const char *output, const fd2_output_policy *policy);

/* 锁定存档路径后读取最新版本并更新一项。缺失时创建，校验失败时保留原文件。 */
fd2_replace_result fdps_save_update_active(const char *path, const fdps_active_snapshot *snapshot,
                                          const fd2_output_policy *policy);
fd2_replace_result fdps_save_update_manual(const char *path, unsigned slot, const fdps_manual_slot *saved,
                                          const fd2_output_policy *policy);

/* entry 为 0 时恢复活动快照，1 至 3 时恢复同编号手工槽。输出为新文件。 */
bool fdps_save_merge(const char *base_path, const char *source_path, unsigned entry,
                     const char *output, const fd2_output_policy *policy);

#endif
