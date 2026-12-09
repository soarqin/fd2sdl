/* 炎龙骑士团 2 SDL3 重写 - 普通攻击范围、目标与武器外围效果
 *
 * 逆向依据：field_equipped_item_slot_find @0x1b83d、
 * field_unit_item_id_at @0x1b722 与 field_target_range_build @0x14818。
 * 玩家攻击路径读取武器 record +0x0b/+0x0c，按 profile 0 传播范围，
 * 再以 side_filter=0 保留 side == 0 的可见目标。物理攻击本体同时确认
 * item effect 2 的命中前状态、effect 3 的序列追加、effect 4 的暴击加值、
 * 地形攻防百分比与免疫判定，以及邻接反击条件。
 * 次数分支依据 field_physical_attack_sequence @0x1e856 与
 * sub_2EBE1 @0x2ebe1 / sub_2F7B6 @0x2f7b6：完整演出可叠加至三击，
 * 无演出最多两击；保留原登记名，不把播放 part 数解释成命中数。
 */
#include "field_attack.h"

#include <stdlib.h>

#include "field_item.h"
#include "field_move_profile.h"

/* 地形百分比与profile暴击原表见 data/static/fd2/tables/attack.json。 */
typedef struct {
    int32_t attack_percent, defense_percent;
} fd2_terrain_combat_modifier;

#include "static_data/attack.inc"

#define FD2_FIELD_EQUIPMENT_SLOT_COUNT 8u
#define FD2_FIELD_EQUIPMENT_FLAGS_OFFSET 0x0au
#define FD2_FIELD_EQUIPMENT_ITEM_OFFSET 0x0bu
#define FD2_FIELD_EQUIPMENT_SLOT_SIZE 2u
#define FD2_FIELD_EQUIPPED_FLAG 0x40u
#define FD2_FIELD_ITEM_NON_WEAPON_BASE 0x80u
#define FD2_FIELD_ITEM_EFFECT_TYPE_OFFSET 0x09u
#define FD2_FIELD_ITEM_EFFECT_VALUE_OFFSET 0x0au
#define FD2_FIELD_ITEM_MIN_RANGE_OFFSET 0x0bu
#define FD2_FIELD_ITEM_MAX_RANGE_OFFSET 0x0cu
#define FD2_FIELD_ITEM_PRE_HIT_STATUS_EFFECT 2u
#define FD2_FIELD_ITEM_DOUBLE_STRIKE_EFFECT 3u
#define FD2_FIELD_ITEM_CRITICAL_EFFECT 4u
#define FD2_FIELD_DOUBLE_STRIKE_CHANCE 3u
#define FD2_FIELD_PRE_HIT_STATUS_BASE 2u
#define FD2_FIELD_PRE_HIT_STATUS_COUNT 4u
#define FD2_FIELD_TERRAIN_OVERRIDE_UNIT_ID 28u
#define FD2_FIELD_TERRAIN_IMMUNE_PROFILE 19u
#define FD2_FIELD_TERRAIN_IMMUNE_RACE_1 4u
#define FD2_FIELD_TERRAIN_IMMUNE_RACE_2 5u
#define FD2_FIELD_ATTACK_PROFILE 0u

typedef struct {
    const fd2_field_map *map;
    const fd2_terrain_tileset *terrain;
    const uint8_t *costs;
} fd2_field_attack_range_context;

static int attack_range_query(void *userdata,
                              int from_x, int from_y,
                              int to_x, int to_y,
                              fd2_field_path_step *step) {
    (void)from_x;
    (void)from_y;
    fd2_field_attack_range_context *context = userdata;
    if (!context || !context->map || !context->map->cells ||
        !context->terrain || !context->terrain->attrs || !context->costs ||
        !step || to_x < 0 || to_y < 0 ||
        to_x >= context->map->width || to_y >= context->map->height)
        return -1;

    uint32_t cell = context->map->cells[
        (size_t)to_y * (size_t)context->map->width + (size_t)to_x];
    uint16_t terrain_id = (uint16_t)(cell & 0x03ffu);
    if (terrain_id >= context->terrain->attr_count) return -1;
    uint8_t cost_class =
        context->terrain->attrs[terrain_id].movement_cost_class;
    if (cost_class >= FD2_FIELD_MOVEMENT_COST_CLASS_COUNT) return -1;

    step->cost = context->costs[cost_class];
    step->can_stop = 1;
    step->can_expand = 1;
    return 1;
}

static const uint8_t *equipped_weapon_record(
        const fd2_field_unit *attacker) {
    if (!attacker) return NULL;
    const uint8_t *record = (const uint8_t *)attacker;
    for (size_t slot = 0; slot < FD2_FIELD_EQUIPMENT_SLOT_COUNT; slot++) {
        size_t flags_offset = FD2_FIELD_EQUIPMENT_FLAGS_OFFSET +
                              slot * FD2_FIELD_EQUIPMENT_SLOT_SIZE;
        size_t item_offset = FD2_FIELD_EQUIPMENT_ITEM_OFFSET +
                             slot * FD2_FIELD_EQUIPMENT_SLOT_SIZE;
        if ((record[flags_offset] & FD2_FIELD_EQUIPPED_FLAG) == 0 ||
            record[item_offset] >= FD2_FIELD_ITEM_NON_WEAPON_BASE)
            continue;
        return fd2_field_item_record_get(record[item_offset]);
    }
    return NULL;
}

int fd2_field_attack_weapon_range(const fd2_field_unit *attacker,
                                  uint8_t *min_range,
                                  uint8_t *max_range) {
    if (!min_range || !max_range) return -1;
    const uint8_t *item = equipped_weapon_record(attacker);
    if (!item) return -1;
    *min_range = item[FD2_FIELD_ITEM_MIN_RANGE_OFFSET];
    *max_range = item[FD2_FIELD_ITEM_MAX_RANGE_OFFSET];
    return *min_range <= *max_range ? 0 : -1;
}

int fd2_field_attack_weapon_critical_bonus(const fd2_field_unit *attacker,
                                           uint8_t *bonus) {
    if (!bonus) return -1;
    const uint8_t *item = equipped_weapon_record(attacker);
    if (!item) return -1;
    *bonus = item[FD2_FIELD_ITEM_EFFECT_TYPE_OFFSET] ==
                     FD2_FIELD_ITEM_CRITICAL_EFFECT
                 ? item[FD2_FIELD_ITEM_EFFECT_VALUE_OFFSET]
                 : 0;
    return 0;
}

int fd2_field_attack_apply_pre_hit_effect(
        const fd2_field_unit *attacker,
        fd2_field_unit *defender,
        fd2_field_combat_rng_fn rng,
        void *rng_userdata,
        int *applied) {
    if (!attacker || !defender || !rng || !applied) return -1;
    *applied = 0;
    const uint8_t *item = equipped_weapon_record(attacker);
    if (!item) return -1;
    if (item[FD2_FIELD_ITEM_EFFECT_TYPE_OFFSET] !=
        FD2_FIELD_ITEM_PRE_HIT_STATUS_EFFECT)
        return 0;

    uint32_t effect_roll = rng(rng_userdata) % 100u;
    if (effect_roll >= item[FD2_FIELD_ITEM_EFFECT_VALUE_OFFSET]) return 0;
    defender->detail_status[0] = (uint8_t)(
        rng(rng_userdata) % FD2_FIELD_PRE_HIT_STATUS_COUNT +
        FD2_FIELD_PRE_HIT_STATUS_BASE);
    *applied = 1;
    return 0;
}

int fd2_field_attack_sequence_max_count_for_mode(
        const fd2_field_unit *attacker,
        fd2_field_attack_sequence_mode mode,
        uint8_t *strike_count) {
    if (!attacker || !strike_count ||
        (mode != FD2_FIELD_ATTACK_SEQUENCE_SHORT &&
         mode != FD2_FIELD_ATTACK_SEQUENCE_FULL))
        return -1;
    const uint8_t *item = equipped_weapon_record(attacker);
    if (!item) return -1;
    *strike_count = mode == FD2_FIELD_ATTACK_SEQUENCE_FULL &&
                   item[FD2_FIELD_ITEM_EFFECT_TYPE_OFFSET] ==
                       FD2_FIELD_ITEM_DOUBLE_STRIKE_EFFECT ? 3 : 2;
    return 0;
}

int fd2_field_attack_sequence_count_for_mode(
        const fd2_field_unit *attacker,
        fd2_field_attack_sequence_mode mode,
        fd2_field_combat_rng_fn rng,
        void *rng_userdata,
        uint8_t *strike_count) {
    if (!attacker || !rng || !strike_count ||
        (mode != FD2_FIELD_ATTACK_SEQUENCE_SHORT &&
         mode != FD2_FIELD_ATTACK_SEQUENCE_FULL))
        return -1;
    const uint8_t *item = equipped_weapon_record(attacker);
    if (!item) return -1;
    uint32_t double_roll = rng(rng_userdata) % 100u;
    int extra_roll = double_roll < FD2_FIELD_DOUBLE_STRIKE_CHANCE;
    int extra_weapon = item[FD2_FIELD_ITEM_EFFECT_TYPE_OFFSET] ==
                       FD2_FIELD_ITEM_DOUBLE_STRIKE_EFFECT;
    *strike_count = (uint8_t)(1 + (mode == FD2_FIELD_ATTACK_SEQUENCE_FULL
        ? extra_roll + extra_weapon : (extra_roll || extra_weapon)));
    return 0;
}

int fd2_field_attack_sequence_count(
        const fd2_field_unit *attacker,
        fd2_field_combat_rng_fn rng,
        void *rng_userdata,
        uint8_t *strike_count) {
    return fd2_field_attack_sequence_count_for_mode(
        attacker, FD2_FIELD_ATTACK_SEQUENCE_SHORT, rng, rng_userdata,
        strike_count);
}

int fd2_field_attack_counterattack_is_available(
        const fd2_field_unit *counterattacker,
        const fd2_field_unit *target) {
    if (!counterattacker || !target || counterattacker->detail_status[1] != 0)
        return 0;
    int distance = abs((int)counterattacker->x - (int)target->x) +
                   abs((int)counterattacker->y - (int)target->y);
    if (distance != 1) return 0;
    uint8_t min_range = 0;
    uint8_t max_range = 0;
    return fd2_field_attack_weapon_range(counterattacker, &min_range,
                                         &max_range) == 0 &&
           min_range == 1;
}

int fd2_field_attack_unit_ignores_terrain_modifier(
        const fd2_field_unit *unit) {
    if (!unit || unit->unit_id == FD2_FIELD_TERRAIN_OVERRIDE_UNIT_ID)
        return 0;
    return unit->movement_profile == FD2_FIELD_TERRAIN_IMMUNE_PROFILE ||
           unit->race == FD2_FIELD_TERRAIN_IMMUNE_RACE_1 ||
           unit->race == FD2_FIELD_TERRAIN_IMMUNE_RACE_2;
}

int fd2_field_attack_terrain_modifiers(uint8_t movement_cost_class,
                                       int32_t *attack_percent,
                                       int32_t *defense_percent) {
    if (!attack_percent || !defense_percent || movement_cost_class >=
        sizeof(k_terrain_modifiers) / sizeof(k_terrain_modifiers[0]))
        return -1;
    const fd2_terrain_combat_modifier *modifier = &k_terrain_modifiers[movement_cost_class];
    *attack_percent = modifier->attack_percent;
    *defense_percent = modifier->defense_percent;
    return 0;
}

int fd2_field_attack_apply_terrain_modifier(uint32_t stat,
                                            int32_t percent,
                                            uint32_t *adjusted) {
    if (!adjusted) return -1;
    int64_t result = (int64_t)stat +
                     ((int64_t)stat * (int64_t)percent) / 100;
    if (result < 0 || result > UINT32_MAX) return -1;
    *adjusted = (uint32_t)result;
    return 0;
}

int fd2_field_attack_base_critical_chance(
        const fd2_field_unit *attacker, uint8_t *base_chance) {
    if (!attacker || !base_chance || attacker->movement_profile == 0 ||
        attacker->movement_profile >
            sizeof(k_critical_by_profile) / sizeof(k_critical_by_profile[0]))
        return -1;
    *base_chance = k_critical_by_profile[attacker->movement_profile - 1u];
    return 0;
}

int fd2_field_target_range_compute(fd2_field_path_result *result,
                                   const fd2_field_map *map,
                                   const fd2_terrain_tileset *terrain,
                                   int origin_x, int origin_y,
                                   uint8_t min_range,
                                   uint8_t max_range) {
    if (!result || !map || !map->cells || map->width <= 0 || map->height <= 0 ||
        !terrain || !terrain->attrs || origin_x < 0 || origin_y < 0 ||
        origin_x >= map->width || origin_y >= map->height ||
        min_range > max_range)
        return -1;

    const uint8_t *costs =
        fd2_field_movement_profile_get(FD2_FIELD_ATTACK_PROFILE);
    if (!costs) return -1;

    /* field_target_range_build @0x14818：max>=16是半长max-16的十字，
     * 不走地形传播，也不执行普通分支的minManhattan排除。 */
    if (max_range >= 16u) {
        size_t count = (size_t)map->width * (size_t)map->height;
        if (count > SIZE_MAX / sizeof(fd2_field_path_node)) return -1;
        fd2_field_path_node *nodes = calloc(count, sizeof(*nodes));
        if (!nodes) return -1;
        for (int y = 0; y < map->height; y++) for (int x = 0; x < map->width; x++) {
            fd2_field_path_node *node = &nodes[(size_t)y * (size_t)map->width + (size_t)x];
            int distance = abs(x - origin_x) + abs(y - origin_y);
            node->distance = FD2_FIELD_PATH_UNREACHABLE;
            node->previous = -1;
            if ((x == origin_x || y == origin_y) && distance <= max_range - 16) {
                node->distance = (uint32_t)distance;
                node->can_stop = 1;
            }
        }
        fd2_field_path_close(result);
        result->nodes = nodes; result->width = map->width; result->height = map->height;
        result->start_x = origin_x; result->start_y = origin_y; result->budget = max_range;
        return 0;
    }

    fd2_field_attack_range_context context = {map, terrain, costs};
    if (fd2_field_path_compute(result, map->width, map->height,
                               origin_x, origin_y, max_range,
                               attack_range_query, &context) != 0)
        return -1;

    /* 原函数在 profile 传播后另按曼哈顿距离排除 distance < min_range，
     * 不是按累计地形成本做下限判断。 */
    for (int y = 0; y < result->height; y++) {
        for (int x = 0; x < result->width; x++) {
            int dx = x - origin_x;
            int dy = y - origin_y;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            if (dx + dy >= min_range) continue;
            size_t index = (size_t)y * (size_t)result->width + (size_t)x;
            result->nodes[index].distance = FD2_FIELD_PATH_UNREACHABLE;
            result->nodes[index].can_stop = 0;
            result->nodes[index].can_expand = 0;
        }
    }
    return 0;
}

int fd2_field_attack_range_compute(fd2_field_path_result *result,
                                   const fd2_field_map *map,
                                   const fd2_terrain_tileset *terrain,
                                   const fd2_field_unit *attacker) {
    if (!attacker) return -1;
    uint8_t min_range = 0;
    uint8_t max_range = 0;
    if (fd2_field_attack_weapon_range(attacker, &min_range, &max_range) != 0)
        return -1;
    return fd2_field_target_range_compute(
        result, map, terrain, attacker->x, attacker->y,
        min_range, max_range);
}

int fd2_field_attack_target_matches_filter(
        const fd2_field_unit *target, fd2_field_target_filter filter) {
    if (!target) return 0;
    switch (filter) {
        case FD2_FIELD_TARGET_SIDE_ZERO:
            return target->side == 0;
        case FD2_FIELD_TARGET_SIDE_NONZERO:
            return target->side != 0;
        case FD2_FIELD_TARGET_SIDE_ONE:
            return target->side == 1;
        case FD2_FIELD_TARGET_SIDE_TWO:
            return target->side == 2;
        default:
            return 0;
    }
}

int fd2_field_attack_target_is_legal_for_filter(
        const fd2_field_map *map,
        const fd2_terrain_tileset *terrain,
        const fd2_field_units *units,
        size_t attacker_index,
        size_t target_index,
        fd2_field_target_filter filter) {
    if (!map || !terrain || !units || attacker_index >= units->count ||
        target_index >= units->count || attacker_index == target_index)
        return 0;
    const fd2_field_unit *attacker = &units->items[attacker_index];
    const fd2_field_unit *target = &units->items[target_index];
    if (attacker->hp == 0 || target->hp == 0 ||
        (attacker->flags & FD2_FIELD_UNIT_FLAG_HIDDEN) != 0 ||
        (target->flags & FD2_FIELD_UNIT_FLAG_HIDDEN) != 0 ||
        !fd2_field_attack_target_matches_filter(target, filter))
        return 0;

    fd2_field_path_result range = FD2_FIELD_PATH_RESULT_INITIALIZER;
    int result = fd2_field_attack_range_compute(&range, map, terrain,
                                                attacker);
    int legal = result == 0 &&
                fd2_field_path_is_destination(&range, target->x, target->y);
    fd2_field_path_close(&range);
    return legal;
}

int fd2_field_attack_target_is_legal(const fd2_field_map *map,
                                     const fd2_terrain_tileset *terrain,
                                     const fd2_field_units *units,
                                     size_t attacker_index,
                                     size_t target_index) {
    if (!units || attacker_index >= units->count ||
        units->items[attacker_index].side != 2)
        return 0;
    return fd2_field_attack_target_is_legal_for_filter(
        map, terrain, units, attacker_index, target_index,
        FD2_FIELD_TARGET_SIDE_ZERO);
}
