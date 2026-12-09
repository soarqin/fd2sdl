/* 读档与内存快照交接共用 resume 的换盘提交，场景及存档归会话管理。
 * 路线预览读取 sub_119E0 @0x119e0 的职业和移动力字段。
 * 地形类别取 sub_2BA00 @0x2ba00 写出的 ATTR +2，见 sub_10DE0 @0x10de0。
 * sub_10B90 @0x10b90 区分阵营，sub_10C30 @0x10c30 标记对方格及控制区。
 * sub_118F0 @0x118f0 从停留目标排除同阵营占用格。
 * sub_2BAE0 @0x2bae0 检查单位命令资格，sub_119B0 @0x119b0 设置行动位。
 * sub_11E50 @0x11e50 按耗费和阵营枚举目标，sub_27C20 @0x27c20 从落点搜索并从所选格再搜索。
 * 0x1e5fd 递增回合号，sub_2DB50 @0x2db50 清除活动记录的行动位。
 * 资金字段见 sub_33B80 @0x33b80 读写活动快照头部 +0x0a。
 * 自定义队伍交接按 sub_23BC0 @0x23bc0 初始化的角色编号匹配名册。
 * 物品槽复核依据 sub_25240 @0x25240，移除槽位的数据布局依据 sub_25CC0 @0x25cc0。
 * sub_345A0 @0x345a0 确认道具转职后调用 sub_25CC0，自定义转职由配置提供物品编号。
 * sub_232B0 @0x232b0 初始化单位的当前 MP 与 MP 上限，自定义回复沿用这两个存档字段。
 * 自定义强化沿用 sub_24D70 @0x24d70 读取的 +0x22 至 +0x24 状态字段。
 * 自定义限制行动沿用 sub_28F70 @0x28f70 的命中在先、免疫在后的顺序。
 * sub_29080 @0x29080 按职业或图标判断免疫，自定义关卡提供编号。
 * 生命值和离场字段见关卡 17 的 sub_1C2E0 @0x1c2e0 攻击前后单位转储。 */
#include "session.h"
#include "field_rng.h"
#include "opening.h"
#include "profile.h"
#include "fdps_village.inc"
#include "fdps_battle.inc"
#include "static_ids.h"
#include "common/static_flow.h"
#include "campaign_flows.inc"
#include "field_turn_flows.inc"
#include <SDL3/SDL.h>
#include <inttypes.h>
#include <limits.h>
#include <string.h>

enum { ROUTE_UNVISITED = -1 };
enum { ROUTE_OCCUPIED = 1, ROUTE_BLOCKED = 2, ROUTE_CONTROLLED = 4 };
enum { ENEMY_SIDE = 0, CUSTOM_LEVEL_LIMIT = 40, CHARACTER_ID_COUNT = UINT8_MAX + 1 };
enum { SPELL_SIDE_ENEMY, SPELL_SIDE_NON_ENEMY, SPELL_SIDE_NEUTRAL, SPELL_SIDE_PLAYER };
/* 固定 20000 cycles 的原版取样：sub_10DE0 @0x10de0 传播耗费，sub_10B20 @0x10b20 清空地图，
 * sub_11DA0 @0x11da0 列举落点，sub_11E50 @0x11e50 扫描最小射程及单位。 */
enum { ROUTE_NEIGHBOR_NS = 7250, ROUTE_CLEAR_CELL_NS = 653, ROUTE_LIST_CELL_NS = 680,
       ROUTE_MIN_RANGE_CELL_NS = 1667, ROUTE_TARGET_SLOT_NS = 2800 };

typedef struct {
    int previous;
    unsigned cost;
    uint8_t flags;
    bool queued;
} route_node;

typedef struct {
    fdps_field_spell_choice choice;
    uint16_t hp[FDPS_SAVE_ACTOR_CAPACITY], mp;
    uint8_t status[FDPS_SAVE_ACTOR_CAPACITY];
    unsigned resolved, experience;
    bool charged;
} field_damage_spell;

typedef struct field_physical_attack field_physical_attack;

struct fdps_scene_route {
    int width, height;
    route_node *nodes;
    uint64_t spread_ns, planning_ns, pursuit_route_ns;
    unsigned budget, actor_index;
    uint8_t command_side;
    fdps_saved_cell target;
    uint8_t target_count, selected_target, targets[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_weapon_range attack_weapon;
    fdps_scene_route *attack_reach;
    uint8_t spell_directions[SDL_arraysize(route_dx)];
    fdps_spell spell;
    field_damage_spell *field_spell;
    field_physical_attack *field_attack;
    fdps_item_action item;
    uint8_t item_slot, item_flags;
    uint8_t field_cure_kind, field_cure_side, field_cure_id;
    uint8_t field_recovery_target; /* 已回复的目标槽加一。 */
    uint16_t field_cure_power;
    bool field_ai_wait_without_rest;
    bool original_field, field_ai_cursor;
    size_t length;
    fdps_saved_cell cells[];
};

static void free_route(fdps_scene_route *route) {
    if (!route) return;
    free_route(route->attack_reach);
    SDL_free(route->field_spell);
    SDL_free(route->field_attack);
    SDL_free(route->nodes);
    SDL_free(route);
}

void fdps_session_cancel_route(fdps_session *session) {
    free_route(session->route);
    session->route = NULL;
}

bool fdps_session_begin_active(fdps_session *session, const fdps_active_snapshot *snapshot) {
    if (session->pending) return SDL_SetError("A snapshot is already waiting for confirmation");
    session->pending = fdps_resume_begin_active(session->disc, snapshot, &session->target_disc);
    return session->pending != NULL;
}

bool fdps_session_begin_load(fdps_session *session, const char *path, unsigned entry) {
    if (session->pending) return SDL_SetError("A snapshot is already waiting for confirmation");
    if (!entry) {
        fdps_active_snapshot snapshot;
        return fdps_save_load_active(path, &snapshot) && fdps_session_begin_active(session, &snapshot);
    }
    session->pending = fdps_resume_begin_manual(session->disc, path, entry, &session->target_disc);
    if (!session->pending) return false;
    session->pending_slot = entry;
    return true;
}

/* 名册决定持久成员。已部署时用活动记录中的最新状态。 */
static bool collect_party_progress(const fdps_active_snapshot *snapshot, const fdps_saved_unit *party[CHARACTER_ID_COUNT]) {
    for (unsigned i = 0; i < snapshot->header.roster_count; ++i) {
        const fdps_saved_unit *member = &snapshot->roster[i];
        const unsigned id = member->character_id;
        if (party[id])
            return SDL_SetError("Duplicate roster character %u in stage %u", id, (unsigned)snapshot->header.stage);
        party[id] = member;
    }
    bool deployed[CHARACTER_ID_COUNT] = {0};
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        const unsigned id = unit->character_id;
        if (unit->side != FDPS_PLAYER_SIDE || !party[id]) continue;
        if (deployed[id])
            return SDL_SetError("Duplicate deployed character %u in stage %u", id, (unsigned)snapshot->header.stage);
        deployed[id] = true;
        party[id] = unit;
    }
    return true;
}

static bool copy_party_progress(fdps_saved_unit *unit, const fdps_saved_unit *member) {
    const uint16_t hp = fdps_save_unit_hp(member), max_hp = fdps_save_unit_max_hp(member);
    const uint16_t mp = fdps_save_unit_mp(member), max_mp = fdps_save_unit_max_mp(member);
    if (hp > max_hp || mp > max_mp)
        return SDL_SetError("Invalid HP or MP for campaign character %u", (unsigned)member->character_id);
    unit->icon_id = member->icon_id;
    unit->class_id = member->class_id;
    unit->level = member->level;
    unit->experience = member->experience;
    unit->movement_points = member->movement_points;
    SDL_memcpy(unit->items, member->items, sizeof(unit->items));
    SDL_memcpy(unit->learned_spells, member->learned_spells, sizeof(unit->learned_spells));
    fdps_save_set_unit_base_stats(unit, fdps_save_unit_base_stats(member));
    fdps_save_set_unit_hp(unit, hp);
    fdps_save_set_unit_max_hp(unit, max_hp);
    fdps_save_set_unit_mp(unit, mp);
    fdps_save_set_unit_max_mp(unit, max_mp);
    if (!hp) unit->flags |= FDPS_SAVED_UNIT_ABSENT;
    return true;
}

bool fdps_session_load_next(const fdps_session *session, const char *path, bool carry_party,
                            fdps_active_snapshot *next) {
    fdps_active_snapshot candidate;
    if (!fdps_save_load_active(path, &candidate)) return false;
    if (carry_party) {
        const fdps_active_snapshot *current = &session->active.snapshot;
        const fdps_saved_unit *current_party[CHARACTER_ID_COUNT] = {0}, *next_party[CHARACTER_ID_COUNT] = {0};
        if (!fdps_save_validate_active(current) || !collect_party_progress(current, current_party) ||
            !collect_party_progress(&candidate, next_party)) return false;

        fdps_saved_unit *slots[FDPS_SAVE_ROSTER_CAPACITY + FDPS_SAVE_ACTOR_CAPACITY];
        unsigned count = 0;
        for (unsigned i = 0; i < candidate.header.roster_count; ++i) {
            fdps_saved_unit *member = &candidate.roster[i];
            if (current_party[member->character_id]) slots[count++] = member;
        }
        for (unsigned i = 0; i < candidate.header.actor_count; ++i) {
            fdps_saved_unit *unit = &candidate.actors[i];
            const unsigned id = unit->character_id;
            if (next_party[id] == unit && current_party[id]) slots[count++] = unit;
        }
        fdps_saved_unit updated[SDL_arraysize(slots)];
        for (unsigned i = 0; i < count; ++i) {
            updated[i] = *slots[i];
            if (!copy_party_progress(&updated[i], current_party[updated[i].character_id])) return false;
        }
        /* 按目标关卡的状态位及承接的装备重算派生属性。 */
        if (count && !fdps_resume_refresh_combat_stats_batch(session->disc, updated, count)) return false;
        for (unsigned i = 0; i < count; ++i) *slots[i] = updated[i];
        SDL_memcpy(candidate.header.funds_le, current->header.funds_le, sizeof(candidate.header.funds_le));
    }
    *next = candidate;
    return true;
}

fdps_disc_result fdps_session_commit(fdps_session *session, int (*release)(void *), void *userdata) {
    const unsigned entry = session->pending_slot;
    fdps_disc_result result = entry
        ? fdps_resume_commit_manual(&session->pending, &session->manual, release, userdata)
        : fdps_resume_commit(&session->pending, &session->active, release, userdata);
    if (result != FDPS_DISC_OK) return result;
    if (entry) fdps_resume_close(&session->active);
    fdps_session_cancel_route(session);
    session->field_attack_actor = 0;
    session->final_victory = false;
    session->field_event_defeat = false;
    session->experience_per_action = 0;
    session->learn_spells_on_level_up = false;
    session->stat_attacks = false;
    session->weapon_effects = false;
    session->weapon_immunity = (fdps_status_immunity){0};
    session->loaded_slot = entry;
    session->pending_slot = 0;
    session->target_disc = 0;
    return FDPS_DISC_OK;
}

void fdps_session_cancel(fdps_session *session) {
    fdps_resume_cancel(&session->pending);
    session->pending_slot = 0;
    session->target_disc = 0;
}

void fdps_session_close(fdps_session *session) {
    fdps_session_cancel(session);
    fdps_session_cancel_route(session);
    fdps_resume_close(&session->active);
    *session = (fdps_session){.disc = session->disc, .field_random_state = session->field_random_state,
                              .rule_options = session->rule_options};
}

/* 自身作为目标时使用预定落点，确认前保留快照中的单位坐标。 */
static fdps_saved_cell target_position(const fdps_session *session, unsigned actor_index) {
    const fdps_scene_route *route = session->route;
    return actor_index == route->actor_index ? route->target : session->active.snapshot.actors[actor_index].cell;
}

fdps_saved_cell fdps_session_cursor(const fdps_session *session) {
    const fdps_scene_route *route = session->route;
    if (!route) return session->active.snapshot.header.cursor;
    if (route->target_count) return target_position(session, route->targets[route->selected_target]);
    return route->target;
}

static int route_index(const fdps_scene_route *route, int x, int y) {
    if (x < 0 || y < 0 || x >= route->width || y >= route->height) return -1;
    return y * route->width + x;
}

static void trace_route(fdps_scene_route *route, fdps_saved_cell cell, bool long_distance) {
    route->target = cell;
    route->length = 0;
    int at = route_index(route, cell.x, cell.y);
    if (at < 0 || route->nodes[at].previous < 0 || (route->nodes[at].flags & ROUTE_OCCUPIED)) return;
    unsigned direction = SDL_arraysize(route_dx);
    for (;;) {
        const int x = at % route->width, y = at / route->width;
        route->cells[route->length++] = (fdps_saved_cell){(uint8_t)x, (uint8_t)y};
        int previous = route->nodes[at].previous;
        if (previous == at) break;
        if (route->original_field) {
            /* sub_11460 @0x11460 按北、东、南、西回溯。模式 1 在等耗费时允许改方向。 */
            unsigned best = route->nodes[at].cost;
            unsigned chosen = direction;
            previous = ROUTE_UNVISITED;
            for (unsigned i = 0; i < SDL_arraysize(route_dx); ++i) {
                const unsigned d = (i + 3u) % SDL_arraysize(route_dx);
                const int next = route_index(route, x + route_dx[d], y + route_dy[d]);
                if (next < 0 || route->nodes[next].previous < 0) continue;
                const unsigned cost = route->nodes[next].cost;
                if (cost >= best && !(long_distance && cost == best && previous >= 0 &&
                                      direction < SDL_arraysize(route_dx) && direction != d)) continue;
                best = cost;
                previous = next;
                chosen = d;
            }
            if (previous == ROUTE_UNVISITED) {
                route->length = 0;
                return;
            }
            direction = chosen;
        }
        at = previous;
    }
}

/* 活动快照使用格坐标，参见 FDPS.EXE 的 sub_23E20（LE VA 0x23e20）。 */
bool fdps_session_move_cursor(fdps_session *session, int dx, int dy) {
    const fdps_resume_detail *grid = &session->active.detail;
    const fdps_saved_cell cursor = fdps_session_cursor(session);
    int64_t x = (int64_t)cursor.x + dx, y = (int64_t)cursor.y + dy;
    if (session->pending || fdps_session_target_count(session) || fdps_session_has_spell_targets(session) ||
        fdps_session_item_preview(session, NULL, NULL) ||
        !grid->cells ||
        x < 0 || y < 0 || x > UINT8_MAX || y > UINT8_MAX ||
        x >= grid->width || y >= grid->height) return false;
    const fdps_saved_cell cell = {(uint8_t)x, (uint8_t)y};
    if (session->route) trace_route(session->route, cell, false);
    else session->active.snapshot.header.cursor = cell;
    return true;
}

/* 记录坐标见 sub_2DAA0（LE VA 0x2daa0）。sub_14EA0（0x14ea0）以标志最低位排除离场记录。 */
static bool actor_on_grid(const fdps_saved_unit *actor, const fdps_resume_detail *grid) {
    return !(actor->flags & FDPS_SAVED_UNIT_ABSENT) && actor->cell.x < grid->width && actor->cell.y < grid->height;
}

const fdps_saved_unit *fdps_session_actor_at(const fdps_session *session, unsigned x, unsigned y) {
    return fdps_resume_actor_at(&session->active, x, y);
}

bool fdps_session_focus_actor(fdps_session *session, bool backward) {
    const fdps_resume_detail *grid = &session->active.detail;
    if (session->pending || session->route || !grid->cells) return false;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    const fdps_saved_cell cursor = snapshot->header.cursor;
    unsigned origin = ((unsigned)cursor.y << 8) | cursor.x;
    unsigned nearest = UINT16_MAX + 1u;
    const fdps_saved_unit *chosen = NULL;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *actor = &snapshot->actors[i];
        if (!actor_on_grid(actor, grid)) continue;
        unsigned position = ((unsigned)actor->cell.y << 8) | actor->cell.x;
        /* 16 位差值按格坐标的行优先顺序循环。 */
        unsigned distance = (uint16_t)(backward ? origin - position : position - origin);
        if (distance && distance < nearest) {
            nearest = distance;
            chosen = actor;
        }
    }
    return chosen && fdps_session_move_cursor(session, (int)chosen->cell.x - cursor.x, (int)chosen->cell.y - cursor.y);
}

static bool cell_in_base_map(const fdps_resume_state *scene, fdps_saved_cell cell) {
    const fdps_resume_layer *base = &scene->layers[0];
    return base->tiles && cell.x < base->width && cell.y < base->height &&
           cell.x < scene->detail.width && cell.y < scene->detail.height;
}

bool fdps_session_contains_cell(const fdps_session *session, fdps_saved_cell cell) {
    return cell_in_base_map(&session->active, cell);
}

static unsigned cell_distance(fdps_saved_cell from, fdps_saved_cell to) {
    return (unsigned)(SDL_abs((int)from.x - to.x) + SDL_abs((int)from.y - to.y));
}

static bool target_in_range(const fdps_session *session, unsigned index, fdps_saved_cell origin, unsigned range) {
    const fdps_resume_state *scene = &session->active;
    const fdps_saved_unit *unit = &scene->snapshot.actors[index];
    return actor_on_grid(unit, &scene->detail) && cell_in_base_map(scene, unit->cell) &&
           cell_distance(origin, target_position(session, index)) <= range;
}

static bool can_act_in_place(const fdps_session *session, const fdps_saved_unit *actor) {
    const fdps_resume_state *scene = &session->active;
    return cell_in_base_map(scene, actor->cell) &&
           !actor->action_lock && fdps_save_unit_hp(actor) &&
           (!scene->has_movement_costs || actor->class_id < FDPS_MOVEMENT_CLASS_COUNT) &&
           fdps_session_actor_at(session, actor->cell.x, actor->cell.y) == actor;
}

static const fdps_saved_unit *route_actor(const fdps_session *session) {
    const fdps_saved_cell start = session->active.snapshot.header.cursor;
    if (session->pending || session->route || !cell_in_base_map(&session->active, start)) return NULL;
    return fdps_session_actor_at(session, start.x, start.y);
}

bool fdps_session_can_begin_route(const fdps_session *session) {
    const fdps_saved_unit *actor = route_actor(session);
    return actor && (!session->active.has_movement_costs || actor->class_id < FDPS_MOVEMENT_CLASS_COUNT);
}

static bool hostile_sides(uint8_t side, uint8_t other_side) {
    return (side == ENEMY_SIDE) != (other_side == ENEMY_SIDE);
}

static unsigned route_neighbors(const fdps_scene_route *route, int x, int y) {
    return (x > 0) + (y > 0) + (x + 1 < route->width) + (y + 1 < route->height);
}

static void mark_route_occupancy(fdps_scene_route *route, const fdps_active_snapshot *snapshot, uint8_t side) {
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        int at = route_index(route, unit->cell.x, unit->cell.y);
        if (at < 0 || (unit->flags & FDPS_SAVED_UNIT_ABSENT)) continue;
        route->nodes[at].flags |= ROUTE_OCCUPIED;
        if (!hostile_sides(side, unit->side)) continue;
        route->nodes[at].flags |= ROUTE_BLOCKED;
        for (unsigned d = 0; d < SDL_arraysize(route_dx); ++d) {
            int adjacent = route_index(route, unit->cell.x + route_dx[d], unit->cell.y + route_dy[d]);
            if (adjacent >= 0) route->nodes[adjacent].flags |= ROUTE_CONTROLLED;
        }
    }
}

/* 在底层地图内传播较低的耗费。队列在搜索完成后存放回溯坐标。 */
static fdps_scene_route *spread_route(const fdps_resume_state *scene, fdps_saved_cell start,
                                     const uint8_t *costs, unsigned budget, const fdps_saved_unit *actor,
                                     bool original_field) {
    const fdps_active_snapshot *snapshot = &scene->snapshot;
    const fdps_resume_detail *grid = &scene->detail;
    const fdps_resume_layer *base = &scene->layers[0];
    int width = (int)SDL_min(SDL_min(grid->width, base->width), UINT8_MAX + 1u);
    int height = (int)SDL_min(SDL_min(grid->height, base->height), UINT8_MAX + 1u);
    if (start.x >= width || start.y >= height) {
        SDL_SetError("The origin is outside the current grid");
        return NULL;
    }
    int count = width * height;
    fdps_scene_route *route = SDL_malloc(sizeof(*route) + (size_t)count * sizeof(route->cells[0]));
    route_node *nodes = SDL_calloc((size_t)count, sizeof(*nodes));
    if (!route || !nodes) {
        SDL_free(route);
        SDL_free(nodes);
        SDL_OutOfMemory();
        return NULL;
    }
    *route = (fdps_scene_route){.width = width, .height = height, .nodes = nodes, .budget = budget,
                              .original_field = original_field};
    for (int i = 0; i < count; ++i) nodes[i].previous = ROUTE_UNVISITED;
    if (actor) {
        route->actor_index = (unsigned)(actor - snapshot->actors);
        mark_route_occupancy(route, snapshot, actor->side);
    }
    int origin = route_index(route, start.x, start.y);
    /* 已在控制区的单位仍能从当前位置出发。 */
    nodes[origin] = (route_node){.previous = origin, .queued = true};
    route->cells[0] = start;
    int head = 0, tail = 1 % count, queued = 1;
    uint64_t neighbors = route_neighbors(route, start.x, start.y);
    while (queued) {
        fdps_saved_cell from = route->cells[head];
        int at = from.y * width + from.x;
        head = (head + 1) % count;
        --queued;
        nodes[at].queued = false;
        for (unsigned d = 0; d < SDL_arraysize(route_dx); ++d) {
            int x = from.x + route_dx[d], y = from.y + route_dy[d];
            int next = route_index(route, x, y);
            if (next < 0) continue;
            route_node *node = &nodes[next];
            const unsigned flags = node->flags;
            if ((flags & ROUTE_BLOCKED) ||
                (!original_field &&
                 (flags & (ROUTE_OCCUPIED | ROUTE_CONTROLLED)) == (ROUTE_OCCUPIED | ROUTE_CONTROLLED))) continue;
            unsigned step = 1;
            if (costs) {
                const fdps_tile_attribute *attr = fdps_resume_attribute_at(base, (unsigned)x, (unsigned)y);
                if (!attr || attr->bytes_1_3[1] >= FDPS_MOVEMENT_TERRAIN_COUNT) continue;
                step = costs[attr->bytes_1_3[1]];
                if (step == UINT8_MAX) continue;
            }
            unsigned cost = nodes[at].cost + step;
            if (cost > route->budget || (node->previous >= 0 && cost >= node->cost)) continue;
            /* 原版把每次更新的格子加入下一层队列，包括已排队的格和控制区终点。 */
            neighbors += route_neighbors(route, x, y);
            /* sub_10DE0 @0x10de0 将原版控制区终点的耗费填到移动力上限。 */
            node->cost = original_field && (flags & ROUTE_CONTROLLED) ? budget : cost;
            node->previous = at;
            if (!node->queued && !(flags & ROUTE_CONTROLLED)) {
                node->queued = true;
                route->cells[tail] = (fdps_saved_cell){(uint8_t)x, (uint8_t)y};
                tail = (tail + 1) % count;
                ++queued;
            }
        }
    }
    route->spread_ns = neighbors * ROUTE_NEIGHBOR_NS;
    trace_route(route, start, false);
    return route;
}

static fdps_scene_route *build_route(const fdps_resume_state *scene, const fdps_saved_unit *actor,
                                    bool original_field) {
    const uint8_t *costs = scene->has_movement_costs ? scene->movement_costs[actor->class_id] : NULL;
    return spread_route(scene, actor->cell, costs, costs ? actor->movement_points : UINT_MAX, actor, original_field);
}

static bool begin_route(fdps_session *session, bool original_field) {
    if (session->pending || session->route || session->field_attack_actor)
        return SDL_SetError("A scene action is already pending");
    const fdps_saved_unit *actor = route_actor(session);
    if (!actor) return SDL_SetError("Select a unit within the base map to preview a route");
    if (session->active.has_movement_costs && actor->class_id >= FDPS_MOVEMENT_CLASS_COUNT)
        return SDL_SetError("Class %u has no PROMAP movement row", (unsigned)actor->class_id);
    session->route = build_route(&session->active, actor, original_field);
    if (!session->route) return false;
    session->route->command_side = FDPS_PLAYER_SIDE;
    return true;
}

bool fdps_session_begin_route(fdps_session *session) {
    return begin_route(session, false);
}

bool fdps_session_begin_field_route(fdps_session *session) {
    if (!begin_route(session, true)) return false;
    /* sub_15470 @0x15470 在每次提示选落点前调用 sub_2DF90。 */
    (void)fdps_field_random(&session->field_random_state);
    return true;
}

uint64_t fdps_session_field_route_spread_ns(const fdps_session *session) {
    return session->route ? session->route->spread_ns : 0;
}

fdps_route_cell_kind fdps_session_route_cell(const fdps_session *session, unsigned x, unsigned y) {
    const fdps_scene_route *route = session->route;
    if (!route || x >= (unsigned)route->width || y >= (unsigned)route->height) return FDPS_ROUTE_NONE;
    const route_node *node = &route->nodes[(size_t)y * route->width + x];
    if (node->previous < 0) return FDPS_ROUTE_NONE;
    if (node->flags & ROUTE_OCCUPIED) return FDPS_ROUTE_TRANSIT;
    return node->flags & ROUTE_CONTROLLED ? FDPS_ROUTE_CONTROL_STOP : FDPS_ROUTE_STOP;
}

bool fdps_session_route_reachable(const fdps_session *session, unsigned x, unsigned y) {
    fdps_route_cell_kind kind = fdps_session_route_cell(session, x, y);
    return kind == FDPS_ROUTE_STOP || kind == FDPS_ROUTE_CONTROL_STOP;
}

size_t fdps_session_route_cells(const fdps_session *session, const fdps_saved_cell **cells) {
    if (cells) *cells = session->route ? session->route->cells : NULL;
    return session->route ? session->route->length : 0;
}

bool fdps_session_route_movement(const fdps_session *session, unsigned *cost, unsigned *budget) {
    const fdps_scene_route *route = session->route;
    if (!route || !route->length || route->budget == UINT_MAX) return false;
    if (cost) *cost = route->nodes[route->target.y * route->width + route->target.x].cost;
    if (budget) *budget = route->budget;
    return true;
}

static bool can_commit_route(const fdps_session *session) {
    const fdps_scene_route *route = session->route;
    const fdps_resume_state *scene = &session->active;
    const fdps_active_snapshot *snapshot = &scene->snapshot;
    if (session->pending || !route || !route->length || snapshot->header.actor_count > FDPS_SAVE_ACTOR_CAPACITY ||
        route->actor_index >= snapshot->header.actor_count)
        return false;
    const fdps_saved_cell start = route->cells[route->length - 1];
    const fdps_saved_unit *actor = &snapshot->actors[route->actor_index];
    const fdps_resume_layer *base = &scene->layers[0];
    if (actor != fdps_session_actor_at(session, start.x, start.y) || actor->side != route->command_side ||
        (actor->flags & FDPS_SAVED_UNIT_ACTED) || actor->action_lock ||
        !base->tiles || start.x >= base->width || start.y >= base->height) return false;
    return route->length == 1 || (route->budget != UINT_MAX && scene->has_movement_costs &&
                                  actor->class_id < FDPS_MOVEMENT_CLASS_COUNT);
}

bool fdps_session_can_commit_wait(const fdps_session *session) {
    return !fdps_session_target_count(session) && !fdps_session_has_spell_targets(session) &&
           !fdps_session_item_preview(session, NULL, NULL) && !(session->route && session->route->field_spell) &&
           can_commit_route(session);
}

const fdps_saved_unit *fdps_session_route_actor(const fdps_session *session) {
    if (!can_commit_route(session)) return NULL;
    return &session->active.snapshot.actors[session->route->actor_index];
}

/* sub_2D360 至 sub_2D6A0 写入朝向，sub_15470 取消时仅撤回格坐标。 */
void fdps_session_face_route_actor(fdps_session *session, uint8_t facing) {
    if (facing >= 4 || !can_commit_route(session)) return;
    fdps_saved_unit *actor = &session->active.snapshot.actors[session->route->actor_index];
    actor->bytes_03_04[0] = facing;
    actor->bytes_03_04[1] = 0;
}

/* 提交行动前复核占位、地形及移动力。 */
static bool recheck_route(const fdps_session *session) {
    const fdps_scene_route *route = session->route;
    if (route->length == 1) return true;
    const fdps_saved_unit *actor = &session->active.snapshot.actors[route->actor_index];
    fdps_scene_route *current = build_route(&session->active, actor, route->original_field);
    if (!current) return false;
    const fdps_saved_cell target = route->target;
    trace_route(current, target, false);
    int at = route_index(current, target.x, target.y);
    int before = route_index(route, target.x, target.y);
    bool matches = current->length == route->length && current->budget == route->budget &&
        current->nodes[at].cost == route->nodes[before].cost &&
        SDL_memcmp(current->cells, route->cells, route->length * sizeof(target)) == 0;
    free_route(current);
    return matches || SDL_SetError("The previewed route changed");
}

static void commit_route(fdps_session *session, bool mark_acted) {
    const fdps_scene_route *route = session->route;
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    fdps_saved_unit *actor = &snapshot->actors[route->actor_index];
    actor->cell = route->target;
    if (mark_acted) actor->flags |= FDPS_SAVED_UNIT_ACTED;
    if (route->command_side == FDPS_PLAYER_SIDE) snapshot->header.cursor = route->target;
    fdps_session_cancel_route(session);
}

bool fdps_session_commit_wait(fdps_session *session) {
    if (!fdps_session_can_commit_wait(session)) return SDL_SetError("This route cannot be committed");
    if (!recheck_route(session)) return false;
    commit_route(session, true);
    return true;
}

/* sub_120D0 @0x120d0 在满血、中毒或行动受限时跳过回血演出。 */
static bool field_wait_recovers(const fdps_session *session, const fdps_saved_unit *actor) {
    const fdps_scene_route *route = session->route;
    return !session->rule_options.disable_rest_healing && route->length == 1 && !route->field_ai_wait_without_rest &&
           fdps_save_unit_hp(actor) < fdps_save_unit_max_hp(actor) && !actor->poison_turns && !actor->action_lock;
}

bool fdps_session_field_wait_recovers(const fdps_session *session) {
    return fdps_session_can_commit_wait(session) &&
           field_wait_recovers(session, &session->active.snapshot.actors[session->route->actor_index]);
}

static void restore_field_wait_hp(fdps_saved_unit *actor) {
    const unsigned hp = fdps_save_unit_hp(actor), maximum = fdps_save_unit_max_hp(actor);
    fdps_save_set_unit_hp(actor, (uint16_t)SDL_min(maximum, hp + maximum / 5u));
}

/* sub_15D00 @0x15d00 和 sub_10010 @0x10010 在原地待机时调用 sub_120D0 @0x120d0 回血。 */
bool fdps_session_commit_field_wait(fdps_session *session, bool *restored_hp) {
    *restored_hp = false;
    if (!fdps_session_can_commit_wait(session)) return SDL_SetError("This route cannot be committed");
    fdps_saved_unit *actor = &session->active.snapshot.actors[session->route->actor_index];
    const bool rest = field_wait_recovers(session, actor);
    if (!recheck_route(session)) return false;
    commit_route(session, !fdps_session_field_ai_exits(session));
    if (rest) restore_field_wait_hp(actor);
    *restored_hp = rest;
    return true;
}

static uint16_t capped_recovery(uint16_t current, uint16_t maximum, uint16_t amount) {
    return current < maximum ? (uint16_t)SDL_min((unsigned)amount, (unsigned)maximum - current) : 0;
}

static uint16_t recoverable_hp(const fdps_saved_unit *unit, uint16_t amount) {
    const uint16_t hp = fdps_save_unit_hp(unit);
    return hp ? capped_recovery(hp, fdps_save_unit_max_hp(unit), amount) : 0;
}

static fdps_recovery unit_recovery(const fdps_saved_unit *unit, uint16_t hp, uint16_t mp) {
    return (fdps_recovery){
        .hp = recoverable_hp(unit, hp),
        .mp = capped_recovery(fdps_save_unit_mp(unit), fdps_save_unit_max_mp(unit), mp),
    };
}

static void apply_recovery(fdps_saved_unit *unit, fdps_recovery gain) {
    if (gain.hp) fdps_save_set_unit_hp(unit, (uint16_t)(fdps_save_unit_hp(unit) + gain.hp));
    if (gain.mp) fdps_save_set_unit_mp(unit, (uint16_t)(fdps_save_unit_mp(unit) + gain.mp));
}

static bool item_slot_matches(const fdps_saved_item *slot, fdps_item_action item) {
    uint8_t mask = UINT8_MAX;
    if (item.kind == FDPS_ITEM_EQUIP) mask = FDPS_SAVED_ITEM_EMPTY | FDPS_SAVED_ITEM_EQUIPPED;
    if (item.kind == FDPS_ITEM_DISCARD) mask = FDPS_SAVED_ITEM_EMPTY;
    return !(slot->flags & mask) && slot->id == item.id;
}

static void remove_item_slot(fdps_saved_unit *unit, unsigned slot) {
    /* 后续原始槽位前移，末槽只写空槽标志。 */
    if (slot + 1u < FDPS_SAVED_ITEM_SLOTS)
        SDL_memmove(&unit->items[slot], &unit->items[slot + 1],
                    (FDPS_SAVED_ITEM_SLOTS - 1u - slot) * sizeof(unit->items[0]));
    unit->items[FDPS_SAVED_ITEM_SLOTS - 1].flags = FDPS_SAVED_ITEM_EMPTY;
}

static unsigned first_empty_item_slot(const fdps_saved_unit *unit) {
    unsigned slot = 0;
    while (slot < FDPS_SAVED_ITEM_SLOTS && !(unit->items[slot].flags & FDPS_SAVED_ITEM_EMPTY)) ++slot;
    return slot;
}

static unsigned first_unequipped_item_slot(const fdps_saved_unit *unit, unsigned id) {
    const uint8_t mask = FDPS_SAVED_ITEM_EMPTY | FDPS_SAVED_ITEM_EQUIPPED;
    for (unsigned slot = 0; slot < FDPS_SAVED_ITEM_SLOTS; ++slot) {
        const fdps_saved_item item = unit->items[slot];
        if (!(item.flags & mask) && item.id == id) return slot;
    }
    return FDPS_SAVED_ITEM_SLOTS;
}

static void set_targets(fdps_scene_route *route, const uint8_t *targets, uint8_t count) {
    SDL_memcpy(route->targets, targets, count);
    route->target_count = count;
    route->selected_target = 0;
}

static const fdps_saved_unit *item_recipient(const fdps_session *session, unsigned index, fdps_item_action item) {
    const fdps_scene_route *route = session->route;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (index >= snapshot->header.actor_count || (item.kind == FDPS_ITEM_GIVE && index == route->actor_index)) return NULL;
    const fdps_saved_unit *target = &snapshot->actors[index];
    if (item.range && (target->side != snapshot->actors[route->actor_index].side ||
                       !target_in_range(session, index, route->target, item.range)))
        return NULL;
    return fdps_save_unit_hp(target) ? target : NULL;
}

static unsigned item_target_index(const fdps_scene_route *route) {
    return route->item.range ? route->targets[route->selected_target] : route->actor_index;
}

bool fdps_session_begin_item(fdps_session *session, fdps_item_action item) {
    const bool supported = (item.kind == FDPS_ITEM_HEAL && (item.restore_hp || item.restore_mp)) ||
                           (item.kind == FDPS_ITEM_GIVE && item.range) ||
                           ((item.kind == FDPS_ITEM_EQUIP || item.kind == FDPS_ITEM_DISCARD) && !item.range);
    if (!supported || item.id >= FDPS_ITEM_COUNT || !fdps_session_can_commit_wait(session))
        return SDL_SetError("Select an available unit and landing cell for the item");
    fdps_scene_route *route = session->route;
    const fdps_saved_unit *unit = &session->active.snapshot.actors[route->actor_index];
    uint8_t slot = 0;
    while (slot < FDPS_SAVED_ITEM_SLOTS && !item_slot_matches(&unit->items[slot], item)) ++slot;
    if (slot == FDPS_SAVED_ITEM_SLOTS)
        return SDL_SetError(item.kind == FDPS_ITEM_DISCARD ? "The unit has no matching item" : "The unit has no matching unequipped item");
    if (!fdps_save_unit_hp(unit)) return SDL_SetError("The unit cannot use items with zero HP");
    if (item.kind == FDPS_ITEM_EQUIP) {
        fdps_saved_unit preview = *unit;
        if (!fdps_resume_equip_weapon(session->disc, &preview, slot)) return false;
    } else if (item.range) {
        uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
        uint8_t count = 0;
        for (unsigned i = 0; i < session->active.snapshot.header.actor_count; ++i) {
            const fdps_saved_unit *recipient = item_recipient(session, i, item);
            if (!recipient) continue;
            if (item.kind == FDPS_ITEM_GIVE) {
                if (first_empty_item_slot(recipient) == FDPS_SAVED_ITEM_SLOTS) continue;
            } else {
                const fdps_recovery gain = unit_recovery(recipient, item.restore_hp, item.restore_mp);
                if (!gain.hp && !gain.mp) continue;
            }
            targets[count++] = (uint8_t)i;
        }
        if (!count) return SDL_SetError(item.kind == FDPS_ITEM_GIVE ? "No ally with a free slot in the item range" :
                                                                     "No eligible unit in the item range");
        set_targets(route, targets, count);
    } else if (item.kind == FDPS_ITEM_HEAL) {
        const fdps_recovery gain = unit_recovery(unit, item.restore_hp, item.restore_mp);
        if (!gain.hp && !gain.mp) return SDL_SetError("The unit cannot recover HP or MP with this item");
    }
    route->item = item;
    route->item_slot = slot;
    route->item_flags = unit->items[slot].flags;
    return true;
}

fdps_item_kind fdps_session_item_preview(const fdps_session *session, uint8_t *id, fdps_recovery *gain) {
    const fdps_scene_route *route = session->route;
    if (!route || !route->item.kind) return FDPS_ITEM_NONE;
    if (id) *id = route->item.id;
    if (gain) {
        const fdps_saved_unit *target = route->item.kind == FDPS_ITEM_HEAL ?
            item_recipient(session, item_target_index(route), route->item) : NULL;
        *gain = target ? unit_recovery(target, route->item.restore_hp, route->item.restore_mp) : (fdps_recovery){0};
    }
    return route->item.kind;
}

bool fdps_session_item_preview_equipped(const fdps_session *session) {
    const fdps_scene_route *route = session->route;
    return route && route->item.kind && (route->item_flags & FDPS_SAVED_ITEM_EQUIPPED);
}

void fdps_session_cancel_item(fdps_session *session) {
    if (!fdps_session_item_preview(session, NULL, NULL)) return;
    session->route->target_count = 0;
    session->route->item = (fdps_item_action){0};
}

bool fdps_session_commit_item(fdps_session *session) {
    const fdps_item_kind kind = fdps_session_item_preview(session, NULL, NULL);
    if (!kind || !can_commit_route(session)) return SDL_SetError("An eligible item must be selected");
    const fdps_scene_route *route = session->route;
    fdps_saved_unit *unit = &session->active.snapshot.actors[route->actor_index];
    const uint8_t slot = route->item_slot;
    if (!item_slot_matches(&unit->items[slot], route->item) ||
        (kind == FDPS_ITEM_DISCARD && unit->items[slot].flags != route->item_flags))
        return SDL_SetError("The selected item slot changed");
    if (!fdps_save_unit_hp(unit)) return SDL_SetError("The unit cannot use items with zero HP");
    if (kind == FDPS_ITEM_EQUIP) {
        if (!recheck_route(session) || !fdps_resume_equip_weapon(session->disc, unit, slot)) return false;
        commit_route(session, true);
        return true;
    }
    if (kind == FDPS_ITEM_DISCARD) {
        if (!recheck_route(session)) return false;
        const bool equipped = (unit->items[slot].flags & FDPS_SAVED_ITEM_EQUIPPED) != 0;
        fdps_saved_unit projected = *unit;
        remove_item_slot(&projected, slot);
        if (equipped && !fdps_resume_refresh_combat_stats(session->disc, &projected)) return false;
        *unit = projected;
        commit_route(session, true);
        return true;
    }
    const unsigned index = item_target_index(route);
    const fdps_saved_unit *recipient = item_recipient(session, index, route->item);
    if (!recipient) return SDL_SetError("The selected item target is no longer eligible");
    unsigned empty_slot = FDPS_SAVED_ITEM_SLOTS;
    fdps_recovery gain = {0};
    if (kind == FDPS_ITEM_GIVE) {
        empty_slot = first_empty_item_slot(recipient);
        if (empty_slot == FDPS_SAVED_ITEM_SLOTS) return SDL_SetError("The selected ally has no free slot");
    } else {
        gain = unit_recovery(recipient, route->item.restore_hp, route->item.restore_mp);
        if (!gain.hp && !gain.mp) return SDL_SetError("The selected unit cannot recover HP or MP with this item");
    }
    if (!recheck_route(session)) return false;

    fdps_saved_unit *target = &session->active.snapshot.actors[index];
    if (kind == FDPS_ITEM_GIVE) target->items[empty_slot] = (fdps_saved_item){.id = route->item.id};
    apply_recovery(target, gain);
    remove_item_slot(unit, slot);
    commit_route(session, true);
    return true;
}

unsigned fdps_session_target_count(const fdps_session *session) {
    return session->route ? session->route->target_count : 0;
}

static bool build_target_reach(const fdps_resume_state *scene, fdps_saved_cell origin, unsigned range,
                               fdps_scene_route **reach) {
    *reach = NULL;
    if (range >= FDPS_ATTACK_AXIAL_RANGE) return true;
    if (!scene->has_movement_costs) return SDL_SetError("Terrain range needs PROMAP.DAT");
    *reach = spread_route(scene, origin, scene->attack_costs, range, NULL, false);
    return *reach != NULL;
}

static bool reachable_cell(const fdps_scene_route *reach, fdps_saved_cell target) {
    const int at = route_index(reach, target.x, target.y);
    return at >= 0 && reach->nodes[at].previous >= 0;
}

static bool in_attack_range(fdps_weapon_range weapon, const fdps_scene_route *reach,
                            fdps_saved_cell origin, fdps_saved_cell target) {
    const int dx = SDL_abs((int)target.x - origin.x), dy = SDL_abs((int)target.y - origin.y);
    if (!reach) return !(dx && dy) && dx + dy <= weapon.maximum - FDPS_ATTACK_AXIAL_RANGE;
    return dx + dy >= weapon.minimum && reachable_cell(reach, target);
}

static int collect_targets_in_range(const fdps_resume_state *scene, const fdps_saved_unit *attacker,
                                   fdps_saved_cell landing, fdps_weapon_range weapon,
                                   uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY], fdps_scene_route **attack_reach,
                                   fdps_scene_route *planning) {
    const fdps_active_snapshot *snapshot = &scene->snapshot;
    fdps_scene_route *reach;
    if (!build_target_reach(scene, landing, weapon.maximum, &reach)) return -1;
    if (planning) {
        const unsigned cells = (unsigned)(planning->width * planning->height);
        planning->planning_ns += (uint64_t)cells * ROUTE_CLEAR_CELL_NS +
                                 snapshot->header.actor_count * ROUTE_TARGET_SLOT_NS;
        if (reach) {
            planning->planning_ns += reach->spread_ns;
            /* sub_11E50 @0x11e50 逐格清除未达最低射程的位置。 */
            if (weapon.minimum) planning->planning_ns += (uint64_t)cells * ROUTE_MIN_RANGE_CELL_NS;
        } else {
            planning->planning_ns += (planning->width + planning->height) * ROUTE_MIN_RANGE_CELL_NS;
        }
    }
    int count = 0;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        if (!actor_on_grid(unit, &scene->detail) || !hostile_sides(attacker->side, unit->side) ||
            !cell_in_base_map(scene, unit->cell)) continue;
        if (in_attack_range(weapon, reach, landing, unit->cell)) targets[count++] = (uint8_t)i;
    }
    if (count && attack_reach) *attack_reach = reach;
    else free_route(reach);
    return count;
}

static int collect_targets(const fdps_session *session, const fdps_saved_unit *attacker, fdps_saved_cell landing,
                           uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY], fdps_weapon_range *selected_weapon,
                           fdps_scene_route **attack_reach) {
    fdps_weapon_range weapon;
    fdps_weapon_range_status status = fdps_resume_weapon_range(session->disc, attacker, &weapon);
    if (status == FDPS_WEAPON_RANGE_NONE) SDL_SetError("The unit has no equipped weapon");
    if (status != FDPS_WEAPON_RANGE_OK) return -1;
    if (selected_weapon) *selected_weapon = weapon;
    return collect_targets_in_range(&session->active, attacker, landing, weapon, targets, attack_reach, NULL);
}

bool fdps_session_begin_targets(fdps_session *session) {
    if (!fdps_session_can_commit_wait(session)) return SDL_SetError("Select an available unit and landing cell");
    fdps_scene_route *route = session->route;
    const fdps_saved_unit *attacker = &session->active.snapshot.actors[route->actor_index];
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_weapon_range weapon;
    const int count = collect_targets(session, attacker, route->target, targets, &weapon,
                                      route->original_field ? &route->attack_reach : NULL);
    if (count < 0) return false;
    if (!count) return SDL_SetError("No targets in the equipped weapon range");
    set_targets(route, targets, (uint8_t)count);
    route->attack_weapon = weapon;
    return true;
}

bool fdps_session_has_attack_target(const fdps_session *session) {
    const fdps_saved_unit *actor = fdps_session_route_actor(session);
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
    return actor && collect_targets(session, actor, session->route->target, targets, NULL, NULL) > 0;
}

/* sub_11E50 @0x11e50 的射程格用于地图着色，未占用的格也可显示。 */
bool fdps_session_attack_reachable(const fdps_session *session, unsigned x, unsigned y) {
    const fdps_scene_route *route = session->route;
    if (!route || !route->original_field || (!route->target_count && !route->field_spell) ||
        x > UINT8_MAX || y > UINT8_MAX) return false;
    const fdps_saved_cell cell = {(uint8_t)x, (uint8_t)y};
    return cell_in_base_map(&session->active, cell) &&
           in_attack_range(route->attack_weapon, route->attack_reach, route->target, cell);
}

static bool target_side_matches(uint8_t caster, uint8_t target, bool friendly) {
    return friendly ? caster == target : hostile_sides(caster, target);
}

static bool spell_targets_allies(fdps_spell_kind kind) {
    return kind == FDPS_SPELL_RECOVER || kind == FDPS_SPELL_BOOST || kind == FDPS_SPELL_REVIVE;
}

/* sub_11E50（LE VA 0x11e50）用表内模式分别筛选初选目标和受影响单位。 */
static bool table_side_matches(uint8_t mode, uint8_t target) {
    switch (mode) {
    case SPELL_SIDE_ENEMY: return target == ENEMY_SIDE;
    case SPELL_SIDE_NON_ENEMY: return target != ENEMY_SIDE;
    case SPELL_SIDE_NEUTRAL: return target == 1;
    case SPELL_SIDE_PLAYER: return target == FDPS_PLAYER_SIDE;
    default: return false;
    }
}

static bool spell_side_matches(fdps_spell spell, uint8_t caster, uint8_t target) {
    return spell.radius_from_table ? table_side_matches(spell.side_mode, target) :
                                    target_side_matches(caster, target, spell_targets_allies(spell.kind));
}

bool fdps_session_field_can_give(const fdps_session *session) {
    if (!fdps_session_can_commit_wait(session)) return false;
    const fdps_scene_route *route = session->route;
    fdps_scene_route *reach;
    if (!build_target_reach(&session->active, route->target, 1, &reach)) return false;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    bool found = false;
    for (unsigned i = 0; i < snapshot->header.actor_count && !found; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        found = unit->side == FDPS_PLAYER_SIDE && !(unit->flags & FDPS_SAVED_UNIT_ABSENT) &&
                in_attack_range((fdps_weapon_range){.minimum = 1, .maximum = 1}, reach,
                                route->target, target_position(session, i));
    }
    free_route(reach);
    return found;
}

/* sub_252B0 @0x252b0 从落点绘制道具射程，sub_11E50 @0x11e50 用实占格和阵营筛选。 */
bool fdps_session_begin_field_cure(fdps_session *session, unsigned slot) {
    const fdps_saved_unit *actor = fdps_session_route_actor(session);
    if (!actor || !fdps_session_can_commit_wait(session) || !session->route->original_field ||
        slot >= FDPS_SAVED_ITEM_SLOTS || (actor->items[slot].flags & FDPS_SAVED_ITEM_EMPTY))
        return SDL_SetError("Select an occupied item slot and valid landing cell");
    fdps_item_parameters rows[FDPS_SAVED_ITEM_SLOTS];
    if (!fdps_resume_read_items(session->disc, actor, rows)) return false;
    const fdps_item_parameters item = rows[slot];
    if ((item.effect != FDPS_FIELD_CURE_HP && item.effect != FDPS_FIELD_CURE_POISON && item.effect != FDPS_FIELD_CURE_LOCK) ||
        item.area || item.range >= FDPS_ATTACK_AXIAL_RANGE || item.side_mode > SPELL_SIDE_PLAYER)
        return SDL_SetError("Original field effect %u is unresolved for item %u", item.effect, actor->items[slot].id);
    if (item.effect == FDPS_FIELD_CURE_HP && item.power < 0)
        return SDL_SetError("Invalid HP recovery power for item %u", actor->items[slot].id);

    fdps_scene_route *route = session->route, *reach;
    if (!build_target_reach(&session->active, route->target, item.range, &reach)) return false;
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
    uint8_t count = 0;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        if (!(unit->flags & FDPS_SAVED_UNIT_ABSENT) && table_side_matches(item.side_mode, unit->side) &&
            reachable_cell(reach, target_position(session, i))) targets[count++] = (uint8_t)i;
    }
    if (!count) {
        free_route(reach);
        return SDL_SetError("No unit in the original item range");
    }
    set_targets(route, targets, count);
    route->attack_reach = reach;
    route->attack_weapon = (fdps_weapon_range){.maximum = item.range};
    route->item_slot = (uint8_t)slot;
    route->item_flags = actor->items[slot].flags;
    route->field_cure_kind = item.effect;
    route->field_cure_side = item.side_mode;
    route->field_cure_id = actor->items[slot].id;
    if (item.effect == FDPS_FIELD_CURE_HP) route->field_cure_power = (uint16_t)item.power;
    return true;
}

bool fdps_session_field_cure(const fdps_session *session, fdps_field_cure *cure) {
    if (!can_commit_route(session)) return false;
    const fdps_scene_route *route = session->route;
    if (!route->field_cure_kind || !route->target_count) return false;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    const fdps_saved_item source = snapshot->actors[route->actor_index].items[route->item_slot];
    const unsigned target = route->targets[route->selected_target];
    if (source.flags != route->item_flags || source.id != route->field_cure_id || target >= snapshot->header.actor_count)
        return false;
    const fdps_saved_unit *unit = &snapshot->actors[target];
    const fdps_saved_cell cell = target_position(session, target);
    if ((unit->flags & FDPS_SAVED_UNIT_ABSENT) || !table_side_matches(route->field_cure_side, unit->side) ||
        !reachable_cell(route->attack_reach, cell)) return false;
    const fdps_field_cure_kind kind = (fdps_field_cure_kind)route->field_cure_kind;
    *cure = (fdps_field_cure){.cell = cell, .target = target, .slot = route->item_slot, .id = source.id, .kind = kind,
                             .had_status = (kind == FDPS_FIELD_CURE_POISON && unit->poison_turns) ||
                                           (kind == FDPS_FIELD_CURE_LOCK && unit->action_lock)};
    return true;
}

/* sub_27070 @0x27070 在闪烁结束后取数、回复，并由 sub_1F510 显示截顶前的回复量。 */
bool fdps_session_apply_field_hp_recovery(fdps_session *session, unsigned *amount) {
    fdps_field_cure cure;
    if (!amount || !fdps_session_field_cure(session, &cure) || cure.kind != FDPS_FIELD_CURE_HP ||
        session->route->field_recovery_target)
        return SDL_SetError("A pending HP recovery and its original target are required");
    if (!recheck_route(session)) return false;
    fdps_saved_unit *unit = &session->active.snapshot.actors[cure.target];
    const unsigned max_hp = fdps_save_unit_max_hp(unit);
    if (!max_hp || max_hp > INT16_MAX) return SDL_SetError("Invalid original HP recovery target");
    const unsigned power = session->route->field_cure_power;
    const unsigned roll = fdps_field_random(&session->field_random_state) % 100u;
    const unsigned restored = power * 9u / 10u + power * roll / 1000u;
    fdps_save_set_unit_hp(unit, (uint16_t)SDL_min(max_hp, (unsigned)fdps_save_unit_hp(unit) + restored));
    session->route->field_recovery_target = (uint8_t)(cure.target + 1u);
    *amount = restored;
    return true;
}

/* sub_262A0 @0x262a0 清除指定状态，sub_25CC0 @0x25cc0 在演出结束后压紧库存。 */
bool fdps_session_commit_field_cure(fdps_session *session) {
    fdps_field_cure cure;
    if (!fdps_session_field_cure(session, &cure)) return SDL_SetError("The selected cure or target changed");
    if (cure.kind == FDPS_FIELD_CURE_HP && session->route->field_recovery_target != cure.target + 1u)
        return SDL_SetError("The HP recovery animation must resolve the original target first");
    if (!recheck_route(session)) return false;
    fdps_saved_unit *actors = session->active.snapshot.actors;
    if (cure.kind == FDPS_FIELD_CURE_POISON) actors[cure.target].poison_turns = 0;
    else if (cure.kind == FDPS_FIELD_CURE_LOCK) actors[cure.target].action_lock = 0;
    remove_item_slot(&actors[session->route->actor_index], cure.slot);
    commit_route(session, true);
    return true;
}

/* 自定义复活沿用 write_damage 写入的离场位与零 HP。 */
static bool can_revive(const fdps_session *session, const fdps_saved_unit *unit) {
    const fdps_saved_cell cell = unit->cell, landing = session->route->target;
    return (unit->flags & FDPS_SAVED_UNIT_ABSENT) && !fdps_save_unit_hp(unit) && fdps_save_unit_max_hp(unit) &&
           cell_in_base_map(&session->active, cell) && (cell.x != landing.x || cell.y != landing.y) &&
           !fdps_session_actor_at(session, cell.x, cell.y);
}

static uint8_t unit_boosts(const fdps_saved_unit *unit) {
    return (uint8_t)((unit->attack_boost ? FDPS_BOOST_ATTACK : 0) |
                     (unit->defense_boost ? FDPS_BOOST_DEFENSE : 0) |
                     (unit->accuracy_boost ? FDPS_BOOST_ACCURACY : 0));
}

static uint16_t spell_hp_at_percent(uint16_t amount, unsigned percent) {
    return (uint16_t)SDL_max(1u, (unsigned)amount * percent / 100u);
}

static bool status_target_immune(const fdps_status_immunity *immunity, const fdps_saved_unit *target) {
    const unsigned job = target->class_id, icon = target->icon_id;
    return immunity->configured &&
           ((job < FDPS_MOVEMENT_CLASS_COUNT && (immunity->classes & (UINT64_C(1) << job))) ||
            (immunity->icons[icon / 64] & (UINT64_C(1) << (icon % 64))));
}

/* 法术伤害基值取自 sub_28320 @0x28320。正值按职业修正，负值按实战攻防换算。 */
static uint32_t spell_damage_base(const fdps_resume_state *scene, int32_t power,
                                  const fdps_saved_unit *caster, const fdps_saved_unit *target) {
    if (!power) return 0;
    if (power > 0) return (uint32_t)power * scene->spell_damage_percent[target->class_id] / 100;
    const int32_t attack = fdps_save_unit_combat_stats(caster).attack;
    const int32_t defense = fdps_save_unit_combat_stats(target).defense;
    return (uint32_t)SDL_max(0, attack * -power / 100 - defense);
}

/* sub_28460 @0x28460 的两项分别截断。自定义结算使用会话随机数与目标当前 HP。 */
static uint16_t spell_damage_at_roll(uint32_t base, unsigned roll, uint16_t hp) {
    const uint32_t damage = base * 9 / 10 + base * roll / 1000;
    return (uint16_t)SDL_min(damage, hp);
}

/* 调用方先检查施法者的 MP。自身回复以扣除费用后的 MP 计算。 */
static bool spell_target_effect(const fdps_session *session, const fdps_saved_unit *caster,
                                unsigned index, fdps_spell spell, fdps_saved_cell origin, unsigned distance,
                                const fdps_scene_route *reach, fdps_spell_effect *effect) {
    const fdps_resume_state *scene = &session->active;
    const fdps_saved_unit *target = &scene->snapshot.actors[index];
    const uint16_t hp = fdps_save_unit_hp(target);
    if (!spell_side_matches(spell, caster->side, target->side)) return false;
    fdps_spell_effect outcome = {.cell = target_position(session, index), .actor = (uint8_t)index};
    if (reach ? !reachable_cell(reach, outcome.cell) : cell_distance(origin, outcome.cell) > distance) return false;
    if (spell.kind == FDPS_SPELL_REVIVE) {
        if (!can_revive(session, target)) return false;
        outcome.recovery.hp = SDL_min(fdps_save_unit_max_hp(target), spell.amount);
        *effect = outcome;
        return true;
    }
    if (!hp || !actor_on_grid(target, &scene->detail) || !cell_in_base_map(scene, target->cell)) return false;
    if (spell.kind == FDPS_SPELL_RECOVER) {
        const unsigned cost = caster == target ? spell.mp_cost : 0;
        const uint16_t mp = (uint16_t)(fdps_save_unit_mp(target) - cost);
        const uint16_t hp_limit = spell.hp_min_percent ? spell_hp_at_percent(spell.amount, spell.hp_max_percent) : spell.amount;
        outcome.recovery = (fdps_recovery){
            .hp = capped_recovery(hp, fdps_save_unit_max_hp(target), hp_limit),
            .mp = capped_recovery(mp, fdps_save_unit_max_mp(target), spell.mp_amount),
        };
        outcome.recovery_hp_min = spell.hp_min_percent ?
            SDL_min(outcome.recovery.hp, spell_hp_at_percent(spell.amount, spell.hp_min_percent)) : outcome.recovery.hp;
        if (!outcome.recovery.hp && !outcome.recovery.mp) return false;
    } else if (spell.kind == FDPS_SPELL_HINDER) {
        if ((target->flags & FDPS_SAVED_UNIT_ACTED) || !can_act_in_place(session, target)) return false;
        outcome.immune = status_target_immune(&spell.immunity, target);
    } else if (spell.boosts) {
        const uint8_t active = unit_boosts(target);
        outcome.boosts = (uint8_t)(spell.boosts & (spell.kind == FDPS_SPELL_BOOST ? ~active : active));
        if (!outcome.boosts) return false;
    } else {
        if (spell.kind == FDPS_SPELL_DRAIN) {
            outcome.damage = SDL_min(hp, spell.amount);
            outcome.mp_loss = SDL_min(fdps_save_unit_mp(target), spell.mp_amount);
            if (!spell.damage_from_table && !outcome.damage && !outcome.mp_loss) return false;
        } else outcome.damage = spell.amount;
        outcome.damage_min = outcome.damage;
        if (spell.damage_from_table) {
            if (spell.damage_power > 0 && (!scene->has_movement_costs || target->class_id >= FDPS_MOVEMENT_CLASS_COUNT))
                return false;
            outcome.damage_base = spell_damage_base(scene, spell.damage_power, caster, target);
            outcome.damage_min = spell_damage_at_roll(outcome.damage_base, 0, hp);
            outcome.damage = spell_damage_at_roll(outcome.damage_base, 99, hp);
        }
    }
    *effect = outcome;
    return true;
}

unsigned fdps_spell_line_length(const fdps_spell *spell) {
    return spell->range_from_table && spell->range > FDPS_ATTACK_AXIAL_RANGE ?
           (unsigned)spell->range - FDPS_ATTACK_AXIAL_RANGE : 0;
}

bool fdps_spell_valid_range(const fdps_spell *spell) {
    if (spell->landing_budget) {
        if (!spell->range_from_table || spell->range || spell->landing_budget >= FDPS_ATTACK_AXIAL_RANGE)
            return false;
    } else if (!spell->range || (spell->range_from_table && spell->range == FDPS_ATTACK_AXIAL_RANGE)) return false;
    const bool friendly = spell_targets_allies(spell->kind);
    if (spell->landing_budget || fdps_spell_line_length(spell))
        return !spell->radius && !spell->radius_from_table && !friendly;
    if (!spell->radius_from_table) return true;
    return spell->radius < FDPS_ATTACK_AXIAL_RANGE && spell->side_mode <= SPELL_SIDE_PLAYER &&
           (spell->side_mode != SPELL_SIDE_ENEMY) == friendly;
}

/* 零射程：sub_27C20（LE VA 0x27c20）在选定落点后用记录 +4 的耗费上限收集受影响单位。 */
static int collect_spell_candidates(const fdps_session *session, const fdps_saved_unit *caster, fdps_spell spell,
                                    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY]) {
    const fdps_resume_state *scene = &session->active;
    const fdps_saved_cell origin = session->route->target;
    const unsigned range = spell.landing_budget ? spell.landing_budget : spell.range;
    fdps_scene_route *reach = NULL;
    if (spell.range_from_table && !build_target_reach(scene, origin, range, &reach)) return -1;
    int count = 0;
    for (unsigned i = 0; i < scene->snapshot.header.actor_count; ++i) {
        if (spell_target_effect(session, caster, i, spell, origin, range, reach, &effects[count])) ++count;
    }
    free_route(reach);
    return count;
}

/* DIR：sub_27C20（LE VA 0x27c20）调用 sub_13670（0x13670）沿一条轴线收集单位。 */
static unsigned collect_line_spell_effects(const fdps_session *session, const fdps_saved_unit *caster,
                                          fdps_spell spell, unsigned direction, unsigned length,
                                          fdps_spell_effect *effects, unsigned capacity) {
    const fdps_resume_state *scene = &session->active;
    int x = session->route->target.x, y = session->route->target.y;
    unsigned count = 0;
    for (unsigned step = 0; step < length && count < capacity; ++step) {
        x += route_dx[direction];
        y += route_dy[direction];
        if (x < 0 || y < 0 || x > UINT8_MAX || y > UINT8_MAX) break;
        const fdps_saved_cell cell = {(uint8_t)x, (uint8_t)y};
        if (!cell_in_base_map(scene, cell)) break;
        const fdps_saved_unit *unit = fdps_session_actor_at(session, cell.x, cell.y);
        if (unit && spell_target_effect(session, caster, (unsigned)(unit - scene->snapshot.actors),
                                        spell, cell, 0, NULL, &effects[count])) ++count;
    }
    return count;
}

bool fdps_spell_available(const fdps_spell *spell, const fdps_saved_unit *caster) {
    if (!caster || !spell->mp_cost || !fdps_spell_valid_range(spell) || caster->level < spell->min_level ||
        (spell->requires_class && caster->class_id != spell->class_id)) return false;
    if (!spell->learned_slot) return true;
    const unsigned id = spell->learned_slot - 1;
    return id < FDPS_SAVE_SPELL_COUNT && (caster->learned_spells[id / 8] & (1u << (id % 8)));
}

bool fdps_spell_supports_hit_chance(fdps_spell_kind kind) {
    return kind == FDPS_SPELL_DAMAGE || kind == FDPS_SPELL_DRAIN || kind == FDPS_SPELL_HINDER;
}

static bool valid_spell_effect(fdps_spell spell) {
    if (spell.has_hit_chance && (spell.hit_chance > 100 || !fdps_spell_supports_hit_chance(spell.kind))) return false;
    if (spell.immunity.configured && spell.kind != FDPS_SPELL_HINDER) return false;
    if (spell.damage_from_table && (spell.amount || (spell.kind != FDPS_SPELL_DAMAGE && spell.kind != FDPS_SPELL_DRAIN)))
        return false;
    if ((spell.hp_min_percent || spell.hp_max_percent) &&
        (spell.kind != FDPS_SPELL_RECOVER || !spell.amount || !spell.hp_min_percent ||
         spell.hp_min_percent >= spell.hp_max_percent || spell.hp_max_percent > 100)) return false;
    if (spell.kind == FDPS_SPELL_BOOST || spell.kind == FDPS_SPELL_DISPEL)
        return spell.boosts && spell.boosts <= FDPS_BOOST_ALL && !spell.amount && !spell.mp_amount;
    if (spell.boosts) return false;
    switch (spell.kind) {
    case FDPS_SPELL_DAMAGE: return (spell.amount || spell.damage_from_table) && !spell.mp_amount;
    case FDPS_SPELL_REVIVE: return spell.amount && !spell.mp_amount && !spell.radius && !spell.radius_from_table;
    case FDPS_SPELL_RECOVER: return spell.amount || spell.mp_amount;
    case FDPS_SPELL_DRAIN: return spell.amount || spell.mp_amount || spell.damage_from_table;
    case FDPS_SPELL_HINDER: return !spell.amount && !spell.mp_amount;
    default: return false;
    }
}

bool fdps_session_begin_spell_targets(fdps_session *session, fdps_spell spell) {
    if (!spell.mp_cost || !fdps_spell_valid_range(&spell) ||
        !valid_spell_effect(spell) || !fdps_session_can_commit_wait(session))
        return SDL_SetError("Select an available unit and landing cell for the spell");
    fdps_scene_route *route = session->route;
    const fdps_saved_unit *caster = &session->active.snapshot.actors[route->actor_index];
    if (!fdps_spell_available(&spell, caster)) return SDL_SetError("The unit has not learned this spell");
    if (!fdps_save_unit_hp(caster)) return SDL_SetError("The unit cannot cast with zero HP");
    if (fdps_save_unit_mp(caster) < spell.mp_cost) return SDL_SetError("Not enough MP for the spell");
    if (spell.radius_from_table && !session->active.has_movement_costs) return SDL_SetError("Terrain range needs PROMAP.DAT");
    if (spell.damage_from_table && spell.damage_power > 0 && !session->active.has_movement_costs)
        return SDL_SetError("Table spell damage needs PROMAP.DAT");
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
    int count = 0;
    const unsigned length = fdps_spell_line_length(&spell);
    if (length) {
        for (unsigned direction = 0; direction < SDL_arraysize(route_dx); ++direction) {
            fdps_spell_effect first;
            if (collect_line_spell_effects(session, caster, spell, direction, length, &first, 1)) {
                targets[count] = first.actor;
                route->spell_directions[count++] = (uint8_t)direction;
            }
        }
    } else {
        fdps_spell_effect candidates[FDPS_SAVE_ACTOR_CAPACITY];
        count = collect_spell_candidates(session, caster, spell, candidates);
        if (count < 0) return false;
        if (!spell.landing_budget)
            for (int i = 0; i < count; ++i) targets[i] = candidates[i].actor;
    }
    if (!count) return SDL_SetError("No targets in the spell range");
    set_targets(route, targets, spell.landing_budget ? 0 : (uint8_t)count);
    route->spell = spell;
    return true;
}

bool fdps_session_has_spell_targets(const fdps_session *session) {
    return session->route && session->route->spell.mp_cost;
}

void fdps_session_cancel_targets(fdps_session *session) {
    if (!session->route || session->route->field_recovery_target) return;
    if (session->route->item.range) {
        fdps_session_cancel_item(session);
        return;
    }
    session->route->target_count = 0;
    session->route->spell = (fdps_spell){0};
    SDL_free(session->route->field_spell);
    session->route->field_spell = NULL;
    session->route->field_cure_kind = 0;
    free_route(session->route->attack_reach);
    session->route->attack_reach = NULL;
}

static int target_at(const fdps_session *session, unsigned x, unsigned y) {
    const fdps_scene_route *route = session->route;
    const unsigned count = fdps_session_target_count(session);
    for (unsigned i = 0; i < count; ++i) {
        const fdps_saved_cell cell = target_position(session, route->targets[i]);
        if (cell.x == x && cell.y == y) return (int)i;
    }
    return -1;
}

bool fdps_session_target_cell(const fdps_session *session, unsigned x, unsigned y) {
    return target_at(session, x, y) >= 0;
}

bool fdps_session_select_target(fdps_session *session, unsigned x, unsigned y) {
    if (session->pending || (session->route && session->route->field_recovery_target)) return false;
    int chosen = target_at(session, x, y);
    if (chosen < 0) return false;
    session->route->selected_target = (uint8_t)chosen;
    return true;
}

bool fdps_session_focus_target(fdps_session *session, bool backward) {
    unsigned count = fdps_session_target_count(session);
    if (session->pending || count < 2 || session->route->field_recovery_target) return false;
    fdps_scene_route *route = session->route;
    unsigned step = backward ? count - 1 : 1;
    route->selected_target = (uint8_t)((route->selected_target + step) % count);
    return true;
}

bool fdps_session_target_pair(const fdps_session *session, const fdps_saved_unit **attacker,
                              const fdps_saved_unit **target) {
    if (!fdps_session_target_count(session) || !can_commit_route(session)) return false;
    const fdps_scene_route *route = session->route;
    if (route->field_cure_kind) return false;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    const unsigned index = route->targets[route->selected_target];
    if (index >= snapshot->header.actor_count) return false;
    const fdps_saved_unit *actors = snapshot->actors;
    const fdps_saved_unit *chosen = &actors[index];
    const uint8_t side = actors[route->actor_index].side;
    const bool matches = route->spell.mp_cost ? spell_side_matches(route->spell, side, chosen->side) :
                                               target_side_matches(side, chosen->side, route->item.range != 0);
    if (!matches) return false;
    if (route->spell.kind == FDPS_SPELL_REVIVE ? !can_revive(session, chosen) :
        !actor_on_grid(chosen, &session->active.detail)) return false;
    if (attacker) *attacker = &actors[route->actor_index];
    if (target) *target = chosen;
    return true;
}

static const fdps_saved_unit *spell_caster(const fdps_session *session, unsigned *center) {
    if (!fdps_session_has_spell_targets(session)) return NULL;
    *center = 0;
    if (session->route->spell.landing_budget) return fdps_session_route_actor(session);
    const fdps_saved_unit *caster, *target;
    if (!fdps_session_target_pair(session, &caster, &target)) return NULL;
    *center = (unsigned)(target - session->active.snapshot.actors);
    return caster;
}

/* 按所选射程和范围规则复核受影响单位。 */
static int collect_spell_effects(const fdps_session *session, const fdps_saved_unit *caster, unsigned center,
                                 fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY]) {
    const fdps_scene_route *route = session->route;
    const fdps_spell spell = route->spell;
    if (spell.landing_budget) return collect_spell_candidates(session, caster, spell, effects);
    const unsigned length = fdps_spell_line_length(&spell);
    if (length) {
        fdps_spell_effect line[FDPS_SAVE_ACTOR_CAPACITY];
        const unsigned direction = route->spell_directions[route->selected_target];
        const unsigned count = collect_line_spell_effects(session, caster, spell, direction, length,
                                                          line, SDL_arraysize(line));
        if (!count || line[0].actor != center) return 0;
        SDL_memcpy(effects, line, count * sizeof(*line));
        return (int)count;
    }
    fdps_scene_route *reach = NULL;
    if (spell.range_from_table && !build_target_reach(&session->active, route->target, spell.range, &reach)) return -1;
    fdps_spell_effect primary;
    const bool eligible = spell_target_effect(session, caster, center, spell, route->target, spell.range, reach, &primary);
    free_route(reach);
    if (!eligible) return 0;
    /* sub_27C20（LE VA 0x27c20）在 0x27f1a 从已选格按表内耗费再次收集单位。 */
    fdps_scene_route *area = NULL;
    if (spell.radius_from_table && !build_target_reach(&session->active, primary.cell, spell.radius, &area)) return -1;
    effects[0] = primary;
    int count = 1;
    if (!spell.radius && !area) return count;
    for (unsigned i = 0; i < session->active.snapshot.header.actor_count; ++i) {
        if (i != center && spell_target_effect(session, caster, i, spell, primary.cell, spell.radius, area, &effects[count]))
            ++count;
    }
    free_route(area);
    return count;
}

unsigned fdps_session_spell_effects(const fdps_session *session, fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY]) {
    unsigned center;
    const fdps_saved_unit *caster = spell_caster(session, &center);
    if (!caster) return 0;
    const fdps_spell *spell = &session->route->spell;
    if (!fdps_spell_available(spell, caster) || !fdps_save_unit_hp(caster) ||
        fdps_save_unit_mp(caster) < spell->mp_cost) return 0;
    const int count = collect_spell_effects(session, caster, center, effects);
    return count > 0 ? (unsigned)count : 0;
}

static bool check_selected_attack(const fdps_session *session, const fdps_saved_unit **attacker,
                                  const fdps_saved_unit **defender, fdps_weapon_range *weapon) {
    if (fdps_session_has_spell_targets(session) || fdps_session_item_preview(session, NULL, NULL) ||
        !fdps_session_target_pair(session, attacker, defender))
        return SDL_SetError("An eligible attack must be selected");
    if (!recheck_route(session)) return false;

    const unsigned index = (unsigned)(*defender - session->active.snapshot.actors);
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
    const int count = collect_targets(session, *attacker, session->route->target, targets, weapon, NULL);
    if (count < 0) return false;
    return memchr(targets, (int)index, (size_t)count) != NULL || SDL_SetError("The target is no longer in range");
}

bool fdps_session_prepare_attack_preview(const fdps_session *session, fdps_attack_animation *preview) {
    const fdps_saved_unit *attacker, *defender;
    if (!check_selected_attack(session, &attacker, &defender, NULL)) return false;
    fdps_attack_animation result = {.attacker_icon = attacker->icon_id, .defender_icon = defender->icon_id};
    if (fdps_save_unit_hp(defender)) {
        fdps_weapon_range weapon;
        fdps_weapon_range_status status = fdps_resume_weapon_range(session->disc, defender, &weapon);
        if (status == FDPS_WEAPON_RANGE_ERROR) return false;
        if (status == FDPS_WEAPON_RANGE_OK) {
            fdps_scene_route *reach;
            if (!build_target_reach(&session->active, defender->cell, weapon.maximum, &reach)) return false;
            result.counter = in_attack_range(weapon, reach, defender->cell, session->route->target);
            free_route(reach);
        }
    }
    *preview = result;
    return true;
}

typedef struct {
    unsigned normal_base, critical_base;
    uint16_t target_hp;
    uint8_t hit_chance, critical_chance;
} fdps_stat_strike;

struct field_physical_attack {
    fdps_saved_unit units[2];
    fdps_stat_strike strike[2];
    fdps_weapon_range weapon[2];
    fdps_attack_animation result;
    uint8_t planned[2];
    unsigned target;
    bool can_counter;
};

/* sub_19F80 @0x19f80 从落点和目标格的 ATTR +2 取地形修正。
 * sub_12550 @0x12550 列出的职业沿用未经地形换算的数值。 */
static bool adjust_attack_stat(const fdps_resume_state *scene, fdps_saved_cell cell, unsigned job,
                               uint16_t value, bool attacking, int32_t *adjusted) {
    *adjusted = value;
    if (fdps_has_id(terrain_exempt_classes, sizeof(terrain_exempt_classes), job)) return true;
    int32_t attack, defense;
    if (!fdps_resume_terrain_modifiers(scene, cell, &attack, &defense)) return false;
    *adjusted += (int32_t)value * (attacking ? attack : defense) / 100;
    return true;
}

static bool stat_strike_parameters(const fdps_session *session, const fdps_saved_unit *attacker,
                                   fdps_saved_cell from, const fdps_saved_unit *defender, fdps_saved_cell to,
                                   fdps_weapon_range weapon, bool weapon_effects, fdps_stat_strike *strike) {
    const fdps_resume_state *scene = &session->active;
    if (!scene->has_movement_costs) return SDL_SetError("Stat attacks need PROMAP.DAT");
    if (attacker->class_id >= FDPS_MOVEMENT_CLASS_COUNT || defender->class_id >= FDPS_MOVEMENT_CLASS_COUNT)
        return SDL_SetError("Invalid unit class for attack calculation");
    if (weapon_effects && weapon.effect > FDPS_WEAPON_EFFECT_POISON)
        return SDL_SetError("Unsupported weapon effect %u", (unsigned)weapon.effect);
    const fdps_combat_stats offense = fdps_save_unit_combat_stats(attacker);
    const fdps_combat_stats defense = fdps_save_unit_combat_stats(defender);
    int32_t attack, guard;
    /* 普通攻击无符号读取实战属性字。武器暴击加值与职业阈值相加。 */
    if (!adjust_attack_stat(scene, from, attacker->class_id, (uint16_t)offense.attack, true, &attack) ||
        !adjust_attack_stat(scene, to, defender->class_id, (uint16_t)defense.defense, false, &guard))
        return false;
    const int hit = (int)(uint16_t)offense.accuracy - (int)(uint16_t)defense.evasion;
    unsigned critical = scene->critical_chance[attacker->class_id];
    if (weapon.effect == FDPS_WEAPON_EFFECT_CRITICAL) critical += weapon.effect_value;
    *strike = (fdps_stat_strike){
        .normal_base = (unsigned)SDL_max(0, attack - guard) * 9 / 10,
        .critical_base = (unsigned)SDL_max(0, attack - guard / 2) * 9 / 10,
        .target_hp = fdps_save_unit_hp(defender),
        .hit_chance = (uint8_t)SDL_clamp(hit, 0, 100),
        .critical_chance = (uint8_t)SDL_min(critical, 100u),
    };
    return true;
}

static uint8_t stat_strike_count(const fdps_session *session, fdps_weapon_range weapon) {
    return session->weapon_effects && weapon.effect == FDPS_WEAPON_EFFECT_DOUBLE ? FDPS_ATTACK_MAX_STRIKES : 1;
}

bool fdps_session_attack_forecast(const fdps_session *session, fdps_attack_forecast *forecast) {
    const fdps_saved_unit *attacker, *defender;
    if (!forecast || !session->stat_attacks || fdps_session_has_spell_targets(session) ||
        fdps_session_item_preview(session, NULL, NULL) || !fdps_session_target_pair(session, &attacker, &defender) ||
        !fdps_save_unit_hp(attacker) || !fdps_save_unit_hp(defender)) return false;
    const fdps_scene_route *route = session->route;
    fdps_stat_strike strike;
    if (!stat_strike_parameters(session, attacker, route->target, defender, defender->cell,
                                route->attack_weapon, session->weapon_effects, &strike)) return false;
    unsigned minimum = strike.critical_chance == 100 ? strike.critical_base : strike.normal_base;
    unsigned maximum = strike.critical_chance ? strike.critical_base : strike.normal_base;
    if (!strike.hit_chance) minimum = maximum = 0;
    /* 波动范围是 [0, 基伤 / 9)，且最多扣除目标当前 HP。 */
    if (maximum / 9) maximum += maximum / 9 - 1;
    *forecast = (fdps_attack_forecast){(uint16_t)SDL_min(minimum, strike.target_hp),
                                      (uint16_t)SDL_min(maximum, strike.target_hp),
                                      strike.hit_chance, strike.critical_chance,
                                      stat_strike_count(session, route->attack_weapon)};
    return true;
}

static void write_damage(fdps_saved_unit *unit, uint16_t hp, uint16_t damage) {
    const uint16_t remaining = hp > damage ? (uint16_t)(hp - damage) : 0;
    fdps_save_set_unit_hp(unit, remaining);
    if (!remaining) unit->flags |= FDPS_SAVED_UNIT_ABSENT;
}

/* 自定义固定经验只写入行动方的候选记录。原版经验字段见 sub_1DD30 @0x1dd30。 */
static bool award_experience(const fdps_session *session, fdps_saved_unit *unit) {
    const unsigned reward = session->experience_per_action;
    if (!reward || unit->side != FDPS_PLAYER_SIDE || !fdps_save_unit_hp(unit) || !unit->level ||
        unit->level >= CUSTOM_LEVEL_LIMIT || unit->icon_id >= FDPS_GROWTH_RECORD_COUNT) return true;
    if (unit->experience >= FDPS_EXPERIENCE_PER_LEVEL || reward > FDPS_EXPERIENCE_PER_LEVEL)
        return SDL_SetError("Level experience is out of range");

    unsigned experience = unit->experience + reward;
    if (experience >= FDPS_EXPERIENCE_PER_LEVEL) {
        if (!fdps_resume_grow_level(session->disc, unit, session->learn_spells_on_level_up,
                                    session->rule_options.level_up_growth)) return false;
        ++unit->level;
        experience = unit->level == CUSTOM_LEVEL_LIMIT ? 0 : experience - FDPS_EXPERIENCE_PER_LEVEL;
    }
    unit->experience = (uint8_t)experience;
    return true;
}

static bool apply_spell_boosts(fdps_session *session, fdps_saved_unit *caster,
                                const fdps_spell_effect *effects, unsigned count) {
    fdps_saved_unit pending[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_saved_unit *destinations[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_saved_unit *actors = session->active.snapshot.actors;
    const fdps_scene_route *route = session->route;
    const uint8_t value = route->spell.kind == FDPS_SPELL_BOOST ? 1 : 0;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t actor = effects[i].actor, boosts = effects[i].boosts;
        destinations[i] = actor == route->actor_index ? caster : &actors[actor];
        pending[i] = *destinations[i];
        if (boosts & FDPS_BOOST_ATTACK) pending[i].attack_boost = value;
        if (boosts & FDPS_BOOST_DEFENSE) pending[i].defense_boost = value;
        if (boosts & FDPS_BOOST_ACCURACY) pending[i].accuracy_boost = value;
    }
    /* 所有候选记录重算完成后才写回，晚到的装备错误也可重试。 */
    if (!fdps_resume_refresh_combat_stats_batch(session->disc, pending, count)) return false;
    for (unsigned i = 0; i < count; ++i) *destinations[i] = pending[i];
    return true;
}

/* 所有可能失败的检查完成后才取值。 */
static unsigned roll_battle_value(fdps_session *session, int bound) {
    if (!session->random_seeded) {
        session->random_state = SDL_GetPerformanceCounter();
        session->random_seeded = true;
    }
    return (unsigned)SDL_rand_r(&session->random_state, bound);
}

static uint16_t roll_recovery_hp(fdps_session *session, const fdps_spell *spell, uint16_t cap) {
    if (!cap || !spell->hp_min_percent) return cap;
    const int span = spell->hp_max_percent - spell->hp_min_percent + 1;
    const unsigned percent = spell->hp_min_percent + roll_battle_value(session, span);
    return SDL_min(cap, spell_hp_at_percent(spell->amount, percent));
}

static bool spell_hits(fdps_session *session, const fdps_spell *spell) {
    return !spell->has_hit_chance || spell->hit_chance == 100 ||
           (spell->hit_chance && roll_battle_value(session, 100) < spell->hit_chance);
}

fdps_cast_result fdps_session_commit_spell(fdps_session *session) {
    unsigned center;
    const fdps_saved_unit *caster = spell_caster(session, &center);
    if (!caster) {
        SDL_SetError("An eligible spell target must be selected");
        return FDPS_CAST_REJECTED;
    }
    const fdps_scene_route *route = session->route;
    const fdps_spell spell = route->spell;
    if (!fdps_spell_available(&spell, caster)) {
        SDL_SetError("The unit has not learned this spell");
        return FDPS_CAST_REJECTED;
    }
    const uint16_t mp = fdps_save_unit_mp(caster);
    if (!fdps_save_unit_hp(caster) || mp < spell.mp_cost) {
        SDL_SetError("The caster no longer has enough HP or MP");
        return FDPS_CAST_REJECTED;
    }
    fdps_saved_unit *actors = session->active.snapshot.actors;
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    const int affected = collect_spell_effects(session, caster, center, effects);
    if (affected < 0) return FDPS_CAST_REJECTED;
    if (!affected) {
        SDL_SetError("The spell target is no longer eligible or in range");
        return FDPS_CAST_REJECTED;
    }
    if (!recheck_route(session)) return FDPS_CAST_REJECTED;

    const unsigned count = (unsigned)affected;
    fdps_saved_unit projected = *caster;
    fdps_save_set_unit_mp(&projected, (uint16_t)(mp - spell.mp_cost));
    if (!award_experience(session, &projected)) return FDPS_CAST_REJECTED;
    unsigned misses = 0;
    bool immune = false;
    if (spell.boosts) {
        if (!apply_spell_boosts(session, &projected, effects, count)) return FDPS_CAST_REJECTED;
    } else {
        for (unsigned i = 0; i < count; ++i) {
            if (!spell_hits(session, &spell)) {
                ++misses;
                continue;
            }
            const fdps_spell_effect *effect = &effects[i];
            if (effect->immune) {
                immune = true;
                continue;
            }
            fdps_saved_unit *unit = &actors[effect->actor];
            if (spell.kind == FDPS_SPELL_RECOVER) {
                if (effect->actor == route->actor_index) unit = &projected;
                fdps_recovery gain = effect->recovery;
                gain.hp = roll_recovery_hp(session, &spell, gain.hp);
                apply_recovery(unit, gain);
            } else if (spell.kind == FDPS_SPELL_REVIVE) {
                fdps_save_set_unit_hp(unit, effect->recovery.hp);
                /* 复活后的单位到下一回合方可行动。 */
                unit->flags = (uint8_t)((unit->flags & ~FDPS_SAVED_UNIT_ABSENT) | FDPS_SAVED_UNIT_ACTED);
            } else if (spell.kind == FDPS_SPELL_HINDER) {
                /* 回合交接时统一清除行动位。 */
                unit->flags |= FDPS_SAVED_UNIT_ACTED;
            } else {
                const uint16_t hp = fdps_save_unit_hp(unit);
                const uint16_t damage = spell.damage_from_table ?
                    spell_damage_at_roll(effect->damage_base, roll_battle_value(session, 100), hp) : effect->damage;
                if (damage) write_damage(unit, hp, damage);
                if (spell.kind == FDPS_SPELL_DRAIN) {
                    if (effect->mp_loss)
                        fdps_save_set_unit_mp(unit, (uint16_t)(fdps_save_unit_mp(unit) - effect->mp_loss));
                    /* 逐个按实际扣除量回复，累计结果受施法者的上限约束。 */
                    apply_recovery(&projected, unit_recovery(&projected, damage, effect->mp_loss));
                }
            }
        }
    }
    actors[route->actor_index] = projected;
    commit_route(session, true);
    if (immune) return FDPS_CAST_IMMUNITY;
    if (!misses) return FDPS_CAST_APPLIED;
    return misses == count ? FDPS_CAST_MISSED : FDPS_CAST_PARTIAL;
}

static unsigned roll_attack_value(fdps_session *session, uint32_t *field_random, int bound) {
    return field_random ? fdps_field_random(field_random) % (unsigned)bound : roll_battle_value(session, bound);
}

/* sub_19F80 @0x19f80 先判命中，命中后才取暴击和伤害波动。 */
static unsigned roll_stat_strike(fdps_session *session, uint32_t *field_random, const fdps_stat_strike *strike,
                                 bool *missed, bool *critical) {
    *missed = roll_attack_value(session, field_random, 100) >= strike->hit_chance;
    *critical = !*missed && roll_attack_value(session, field_random, 100) < strike->critical_chance;
    if (*missed) return 0;
    unsigned damage = *critical ? strike->critical_base : strike->normal_base;
    if (damage / 9) damage += roll_attack_value(session, field_random, (int)(damage / 9));
    return damage;
}

static bool status_spell_immune(const fdps_saved_unit *unit) {
    /* sub_29080 @0x29080 在命中与未受同类状态之后检查职业和图标。 */
    const unsigned class_id = unit->class_id, icon = unit->icon_id;
    return fdps_has_id(status_immune_classes, sizeof(status_immune_classes), class_id) ||
           fdps_has_id(status_immune_icons, sizeof(status_immune_icons), icon);
}

/* sub_19F80 @0x19f80 在命中前投异常并查 sub_29080 @0x29080 的免疫。 */
static void roll_weapon_status(fdps_session *session, uint32_t *field_random, fdps_weapon_range weapon,
                               fdps_saved_unit *target) {
    if (weapon.effect != FDPS_WEAPON_EFFECT_LOCK && weapon.effect != FDPS_WEAPON_EFFECT_POISON) return;
    if (roll_attack_value(session, field_random, 100) >= weapon.effect_value) return;
    const bool immune = field_random ? status_spell_immune(target) : status_target_immune(&session->weapon_immunity, target);
    if (immune) return;
    if (weapon.effect == FDPS_WEAPON_EFFECT_LOCK)
        target->action_lock = (uint8_t)(2 + roll_attack_value(session, field_random, 2));
    else target->poison_turns = (uint8_t)(2 + roll_attack_value(session, field_random, 4));
}

static fdps_attack_hit apply_stat_strike(fdps_session *session, uint32_t *field_random, fdps_saved_unit *target,
                                       fdps_weapon_range weapon, const fdps_stat_strike *strike) {
    if (field_random || session->weapon_effects) roll_weapon_status(session, field_random, weapon, target);
    fdps_attack_hit hit;
    hit.damage = roll_stat_strike(session, field_random, strike, &hit.missed, &hit.critical);
    const uint16_t hp = fdps_save_unit_hp(target);
    const uint16_t damage = (uint16_t)SDL_min(hit.damage, hp);
    if (field_random) fdps_save_set_unit_hp(target, (uint16_t)(hp - damage));
    else write_damage(target, hp, damage);
    return hit;
}

static uint8_t apply_stat_strikes(fdps_session *session, fdps_saved_unit *target, fdps_weapon_range weapon,
                                  const fdps_stat_strike *strike, fdps_attack_hit hits[FDPS_ATTACK_MAX_STRIKES]) {
    const uint8_t planned = stat_strike_count(session, weapon);
    uint8_t performed = 0;
    for (; performed < planned && fdps_save_unit_hp(target); ++performed)
        hits[performed] = apply_stat_strike(session, NULL, target, weapon, strike);
    return performed;
}

/* sub_137E0 @0x137e0 检查相邻、行动限制以及防守方武器的最小射程。 */
static bool prepare_counter(const fdps_session *session, const fdps_saved_unit *attacker, fdps_saved_cell landing,
                            const fdps_saved_unit *defender, bool weapon_effects, fdps_weapon_range *weapon,
                            fdps_stat_strike *strike, bool *can_counter) {
    *can_counter = false;
    if (defender->action_lock || cell_distance(landing, defender->cell) != 1) return true;
    const fdps_weapon_range_status status = fdps_resume_weapon_range(session->disc, defender, weapon);
    if (status == FDPS_WEAPON_RANGE_ERROR) return false;
    *can_counter = status == FDPS_WEAPON_RANGE_OK && weapon->minimum == 1;
    return !*can_counter || !strike ||
           stat_strike_parameters(session, defender, defender->cell, attacker, landing, *weapon, weapon_effects, strike);
}

bool fdps_session_field_counter_available(const fdps_session *session, bool *counter) {
    const fdps_saved_unit *attacker, *defender;
    fdps_weapon_range weapon;
    bool available;
    if (!counter || !fdps_session_target_pair(session, &attacker, &defender))
        return SDL_SetError("An eligible attack must be selected");
    if (!prepare_counter(session, attacker, session->route->target, defender, true, &weapon, NULL, &available))
        return false;
    *counter = available;
    return true;
}

static bool resolve_stat_attack(fdps_session *session, fdps_saved_unit *attacker, fdps_saved_cell landing,
                                fdps_saved_unit *defender, fdps_weapon_range weapon, fdps_attack_animation *animation) {
    fdps_stat_strike strike, reply;
    fdps_weapon_range defender_weapon;
    bool can_counter;
    if (!stat_strike_parameters(session, attacker, landing, defender, defender->cell, weapon, session->weapon_effects, &strike) ||
        !prepare_counter(session, attacker, landing, defender, session->weapon_effects, &defender_weapon, &reply,
                         &can_counter)) return false;
    animation->strikes = apply_stat_strikes(session, defender, weapon, &strike, animation->hits[0]);
    animation->missed = true;
    for (unsigned i = 0; i < animation->strikes; ++i) {
        animation->missed &= animation->hits[0][i].missed;
        animation->critical |= animation->hits[0][i].critical;
    }
    if (can_counter && !defender->action_lock && fdps_save_unit_hp(defender)) {
        animation->counter = true;
        animation->counterstrikes = apply_stat_strikes(session, attacker, defender_weapon, &reply, animation->hits[1]);
    }
    return true;
}

bool fdps_session_begin_field_attack(fdps_session *session) {
    fdps_scene_route *route = session->route;
    if (session->field_attack_actor || !route || !route->original_field || route->field_attack)
        return SDL_SetError("Original field attack requires an active route");
    const fdps_saved_unit *attacker, *defender;
    field_physical_attack attack = {0};
    if (!check_selected_attack(session, &attacker, &defender, &attack.weapon[0])) return false;
    if (!fdps_save_unit_hp(attacker) || !fdps_save_unit_hp(defender))
        return SDL_SetError("Both units must have HP before the attack");
    if (!stat_strike_parameters(session, attacker, route->target, defender, defender->cell, attack.weapon[0], true,
                                 &attack.strike[0]) ||
        !prepare_counter(session, attacker, route->target, defender, true, &attack.weapon[1], &attack.strike[1],
                         &attack.can_counter)) return false;
    attack.units[0] = *attacker;
    attack.units[1] = *defender;
    attack.target = (unsigned)(defender - session->active.snapshot.actors);
    attack.result = (fdps_attack_animation){.attacker_icon = attacker->icon_id, .defender_icon = defender->icon_id,
                                            .missed = true};
    route->field_attack = SDL_malloc(sizeof(attack));
    if (!route->field_attack) return SDL_OutOfMemory();
    *route->field_attack = attack;
    return true;
}

fdps_field_attack_step fdps_session_field_attack_next(const fdps_session *session) {
    const field_physical_attack *attack = session->route ? session->route->field_attack : NULL;
    if (!attack) return FDPS_FIELD_ATTACK_DONE;
    const fdps_attack_animation *result = &attack->result;
    if (fdps_save_unit_hp(&attack->units[1]) && (!result->strikes || result->strikes < attack->planned[0]))
        return FDPS_FIELD_STRIKE;
    if (attack->can_counter && !attack->units[1].action_lock && fdps_save_unit_hp(&attack->units[1]) &&
        fdps_save_unit_hp(&attack->units[0]) && (!result->counterstrikes || result->counterstrikes < attack->planned[1]))
        return FDPS_FIELD_COUNTER;
    return FDPS_FIELD_ATTACK_DONE;
}

/* sub_196D0 @0x196d0 在每方开始时检查两次 3% 连击，在每次出手前调用 sub_19F80。 */
bool fdps_session_roll_field_attack(fdps_session *session, fdps_field_attack_step step, fdps_attack_hit *hit) {
    if (!hit || step == FDPS_FIELD_ATTACK_DONE || step != fdps_session_field_attack_next(session))
        return SDL_SetError("Original attack must resolve in presentation order");
    field_physical_attack *attack = session->route->field_attack;
    fdps_attack_animation *result = &attack->result;
    const unsigned side = (unsigned)step;
    uint8_t *count = side ? &result->counterstrikes : &result->strikes;
    uint32_t *random = &session->field_random_state;
    const fdps_weapon_range weapon = attack->weapon[side];
    if (!*count) {
        const bool first = fdps_field_random(random) % 100u < 3u;
        const bool second = fdps_field_random(random) % 100u < 3u;
        attack->planned[side] = first || second || weapon.effect == FDPS_WEAPON_EFFECT_DOUBLE ? FDPS_ATTACK_MAX_STRIKES : 1;
    }
    /* sub_196D0 @0x1987c 在连击判定完成后调用 sub_19F80；这里的随机状态对应原版该调用。 */
    const uint32_t seed = *random;
    *hit = apply_stat_strike(session, random, &attack->units[1u - side], weapon, &attack->strike[side]);
    SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field strike side=%u index=%u RNG=0x%08" PRIx32 " damage=%u",
                 side, (unsigned)*count, seed, hit->damage);
    result->hits[side][(*count)++] = *hit;
    if (side) result->counter = true;
    else {
        result->missed &= hit->missed;
        result->critical |= hit->critical;
    }
    return true;
}

/* sub_19F80 @0x19f80 依据最后一击及其结果给经验，sub_15D00 @0x15d00 再乘 1.5。 */
static bool field_experience(const fdps_session *session, const fdps_saved_unit *attacker,
                             const fdps_saved_unit *defender, unsigned damage, unsigned actor,
                             fdps_attack_animation *result) {
    const unsigned limit = fdps_resume_level_limit(attacker->icon_id);
    if (attacker->side != FDPS_PLAYER_SIDE || defender->side != ENEMY_SIDE || !damage ||
        !fdps_save_unit_hp(attacker) || attacker->level >= limit) return true;
    const unsigned maximum = fdps_save_unit_max_hp(defender);
    if (!attacker->level || !maximum) return SDL_SetError("Invalid unit stats for field experience");
    unsigned reward;
    if (!fdps_resume_enemy_reward(session->disc, defender->icon_id, &reward)) return false;
    reward = reward * defender->level / (attacker->level + (attacker->icon_id > 10 ? 30u : 0u));
    if (fdps_save_unit_hp(defender)) reward = damage * reward / maximum;
    result->experience = (uint8_t)SDL_min(reward * 15u / 10u, 99u);
    result->experience_actor = (uint8_t)actor;
    return true;
}

bool fdps_session_apply_field_growth(fdps_session *session, unsigned actor, uint8_t amount, uint8_t *balance) {
    if (session->pending || session->route || actor >= session->active.snapshot.header.actor_count ||
        !amount || amount > 99u || !balance)
        return SDL_SetError("Invalid field experience recipient or amount");
    fdps_saved_unit *unit = &session->active.snapshot.actors[actor];
    if (!fdps_save_unit_hp(unit) || (unit->flags & FDPS_SAVED_UNIT_ABSENT) || unit->side != FDPS_PLAYER_SIDE)
        return SDL_SetError("The unit cannot receive field experience");
    return fdps_resume_field_experience(session->disc, unit, amount, &session->field_random_state,
                                        session->rule_options.level_up_growth, balance);
}

bool fdps_session_commit_attack(fdps_session *session, fdps_attack_resolver resolve, void *userdata,
                                fdps_attack_animation *animation) {
    const fdps_saved_unit *attacker, *defender;
    if (!resolve && !session->stat_attacks) return SDL_SetError("An attack resolver is required");
    fdps_weapon_range weapon;
    if (!check_selected_attack(session, &attacker, &defender, &weapon)) return false;

    const uint16_t attacker_hp = fdps_save_unit_hp(attacker), defender_hp = fdps_save_unit_hp(defender);
    if (!attacker_hp || !defender_hp) return SDL_SetError("Both units must have HP before the attack");
    fdps_saved_unit projected = *attacker, projected_defender = *defender;
    fdps_attack_animation result = {.attacker_icon = attacker->icon_id, .defender_icon = defender->icon_id};
    const Uint64 random_state = session->random_state;
    const bool random_seeded = session->random_seeded;
    const fdps_saved_cell landing = session->route->target;
    if (resolve) {
        fdps_attack_damage damage = {0};
        if (!resolve(attacker, session->route->target, defender, &damage, userdata)) return false;
        result.counter = damage.countered || damage.counter != 0;
        if (damage.strike >= defender_hp && result.counter) return SDL_SetError("A defeated unit cannot counterattack");
        write_damage(&projected, attacker_hp, damage.counter);
        write_damage(&projected_defender, defender_hp, damage.strike);
    } else if (!resolve_stat_attack(session, &projected, landing, &projected_defender, weapon, &result)) {
        return false;
    }

    if (fdps_save_unit_hp(&projected_defender) < defender_hp && !award_experience(session, &projected)) {
        /* 成长失败时攻击尚未提交，随机状态与路线一起保留。 */
        if (!resolve) {
            session->random_state = random_state;
            session->random_seeded = random_seeded;
        }
        return false;
    }
    fdps_saved_unit *actors = session->active.snapshot.actors;
    actors[defender - actors] = projected_defender;
    actors[session->route->actor_index] = projected;
    commit_route(session, true);
    if (animation) *animation = result;
    return true;
}

bool fdps_session_commit_field_encounter(fdps_session *session, fdps_attack_animation *animation) {
    const fdps_scene_route *route = session->route;
    if (!animation || !can_commit_route(session) || !route->field_attack || !route->field_attack->result.strikes ||
        route->field_attack->target >= session->active.snapshot.header.actor_count ||
        fdps_session_field_attack_next(session) != FDPS_FIELD_ATTACK_DONE)
        return SDL_SetError("Original attack still has unresolved strikes");
    const field_physical_attack *attack = route->field_attack;
    const unsigned actor = route->actor_index, target = attack->target;
    fdps_saved_unit attacker = attack->units[0], defender = attack->units[1];
    fdps_attack_animation result = attack->result;
    /* sub_15D00 @0x15d00 传入主动玩家。sub_12E50 @0x12e50 传入电脑行动的目标。 */
    result.loot_actor = (uint8_t)(attacker.side == FDPS_PLAYER_SIDE ? actor : target);
    if (!field_experience(session, &attacker, &defender, result.hits[0][result.strikes - 1u].damage, actor, &result) ||
        (result.counterstrikes && !field_experience(session, &defender, &attacker,
            result.hits[1][result.counterstrikes - 1u].damage, target, &result))) return false;
    /* sub_1C2E0 @0x1c2e0 在平手时优先采用纵向。倒下单位由 sub_1D6C0 演出后移除。 */
    const int dx = (int)defender.cell.x - route->target.x, dy = (int)defender.cell.y - route->target.y;
    attacker.bytes_03_04[0] = SDL_abs(dx) > SDL_abs(dy) ? (dx > 0 ? 3 : 1) : (dy < 0 ? 2 : 0);
    const bool player_turn = route->command_side == FDPS_PLAYER_SIDE;
    fdps_saved_unit *actors = session->active.snapshot.actors;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field attack actor=%u target=%u HP=%u/%u->%u/%u exp=%u strikes=%u counter=%u",
                 actor, target, (unsigned)fdps_save_unit_hp(&actors[actor]), (unsigned)fdps_save_unit_hp(&actors[target]),
                 (unsigned)fdps_save_unit_hp(&attacker), (unsigned)fdps_save_unit_hp(&defender),
                 (unsigned)result.experience, (unsigned)result.strikes, (unsigned)result.counterstrikes);
    actors[target] = defender;
    actors[actor] = attacker;
    session->field_attack_actor = actor + 1;
    commit_route(session, false);
    if (!player_turn || !result.experience) session->active.snapshot.header.cursor = defender.cell;
    *animation = result;
    return true;
}

bool fdps_session_commit_field_attack(fdps_session *session, const fdps_field_attack_timing *timing,
                                      fdps_attack_animation *animation, uint64_t *elapsed) {
    if (!animation || !elapsed || (timing && (!timing->action[0] || !timing->action[1])))
        return SDL_SetError("Invalid field attack timing or output");
    if (!fdps_session_begin_field_attack(session)) return false;
    const uint32_t initial = session->field_random_state;
    const field_physical_attack *attack = session->route->field_attack;
    uint64_t advance = 0;
    for (fdps_field_attack_step step; (step = fdps_session_field_attack_next(session)) != FDPS_FIELD_ATTACK_DONE;) {
        uint64_t gap = 0;
        if (timing && step == FDPS_FIELD_STRIKE && attack->result.strikes) gap = timing->action[0] - 1u;
        if (timing && step == FDPS_FIELD_COUNTER) {
            gap = attack->result.counterstrikes ? timing->action[1] - 1u :
                (uint64_t)timing->action[0] + timing->settle - (attack->result.strikes == 1u);
        }
        fdps_field_random_advance(&session->field_random_state, gap);
        advance += gap;
        fdps_attack_hit hit;
        if (!fdps_session_roll_field_attack(session, step, &hit)) break;
    }
    if (!fdps_session_commit_field_encounter(session, animation)) {
        SDL_free(session->route->field_attack);
        session->route->field_attack = NULL;
        session->field_random_state = initial;
        return false;
    }
    *elapsed = advance;
    return true;
}

/* sub_10010 @0x10010 等 sub_12E50 返回后才为主动单位设置 0x80。 */
void fdps_session_finish_field_attack(fdps_session *session) {
    if (!session->field_attack_actor) return;
    session->active.snapshot.actors[session->field_attack_actor - 1].flags |= FDPS_SAVED_UNIT_ACTED;
    session->field_attack_actor = 0;
}

bool fdps_session_commit_enemy_action(fdps_session *session, const fdps_enemy_action *action,
                                      fdps_attack_resolver resolve, void *userdata, fdps_attack_animation *animation) {
    const fdps_resume_state *scene = &session->active;
    const fdps_saved_active_header *header = &scene->snapshot.header;
    if (!action || session->pending || session->route || !scene->detail.cells || !scene->layers[0].tiles ||
        action->stage != header->stage || action->turn != header->turn ||
        header->actor_count > FDPS_SAVE_ACTOR_CAPACITY || action->actor >= header->actor_count ||
        action->target < FDPS_ACTION_WAIT ||
        (action->target >= 0 && (unsigned)action->target >= header->actor_count))
        return SDL_SetError("Invalid enemy action for the current round");
    const fdps_saved_unit *actor = &scene->snapshot.actors[action->actor];
    if (actor->side != ENEMY_SIDE || !actor_on_grid(actor, &scene->detail) ||
        (actor->flags & FDPS_SAVED_UNIT_ACTED) || actor->action_lock ||
        (scene->has_movement_costs && actor->class_id >= FDPS_MOVEMENT_CLASS_COUNT))
        return SDL_SetError("This enemy unit cannot act");

    fdps_scene_route *route = build_route(scene, actor, false);
    if (!route) return false;
    route->command_side = ENEMY_SIDE;
    trace_route(route, action->landing, false);
    session->route = route;
    bool ok;
    if (action->target == FDPS_ACTION_WAIT) ok = fdps_session_commit_wait(session);
    else {
        route->target_count = 1;
        route->targets[0] = (uint8_t)action->target;
        ok = fdps_session_commit_attack(session, resolve, userdata, animation);
    }
    if (!ok) fdps_session_cancel_route(session);
    return ok;
}

static bool round_available(const fdps_session *session) {
    return !session->pending && !session->route && !session->field_attack_actor && session->active.detail.cells &&
           session->active.snapshot.header.turn < UINT8_MAX;
}

static bool round_units_ready(const fdps_session *session, bool all_sides, bool configured) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (!round_available(session) || snapshot->header.actor_count > FDPS_SAVE_ACTOR_CAPACITY) return false;

    bool player_present = false;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *actor = &snapshot->actors[i];
        if (actor->flags & FDPS_SAVED_UNIT_ABSENT) continue;
        if (!all_sides && actor->side != FDPS_PLAYER_SIDE) continue;
        if (configured && (actor->side != FDPS_PLAYER_SIDE && actor->side != ENEMY_SIDE)) continue;
        if (configured && (!actor_on_grid(actor, &session->active.detail) || !fdps_save_unit_hp(actor))) continue;
        player_present |= actor->side == FDPS_PLAYER_SIDE;
        if (configured && !can_act_in_place(session, actor)) continue;
        if (session->weapon_effects && actor->action_lock) continue;
        if (!(actor->flags & FDPS_SAVED_UNIT_ACTED)) return false;
    }
    return player_present;
}

bool fdps_session_round_ready(const fdps_session *session) {
    return round_units_ready(session, true, false);
}

bool fdps_session_player_phase_ready(const fdps_session *session) {
    return round_units_ready(session, false, false);
}

bool fdps_session_configured_round_ready(const fdps_session *session, bool player_only) {
    return round_units_ready(session, !player_only, true);
}

/* sub_2EA10 @0x2ea10 检查玩家行动位和行动限制。sub_12960 / sub_12B20 对电脑阵营用相同条件。 */
bool fdps_session_field_actor_ready(const fdps_session *session, unsigned index, uint8_t side) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (index >= snapshot->header.actor_count || index >= FDPS_SAVE_ACTOR_CAPACITY) return false;
    const fdps_saved_unit *actor = &snapshot->actors[index];
    return actor->side == side && !(actor->flags & (FDPS_SAVED_UNIT_ABSENT | FDPS_SAVED_UNIT_ACTED)) &&
           !actor->action_lock;
}

bool fdps_session_field_round_ready(const fdps_session *session) {
    if (!round_available(session)) return false;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (snapshot->header.actor_count > FDPS_SAVE_ACTOR_CAPACITY) return false;
    bool player_present = false;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *actor = &snapshot->actors[i];
        if (actor->flags & FDPS_SAVED_UNIT_ABSENT) continue;
        if (fdps_session_field_actor_ready(session, i, FDPS_PLAYER_SIDE)) return false;
        player_present |= actor->side == FDPS_PLAYER_SIDE;
    }
    return player_present;
}

/* sub_1E3F0 @0x1e449 按槽位回复未行动、未中毒、未受限的玩家单位。
 * 行军跳过的 +5 位 0x04 在此仍可回复。 */
size_t fdps_session_field_round_rest_slots(const fdps_session *session, unsigned slots[FDPS_SAVE_ACTOR_CAPACITY]) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    size_t count = 0;
    for (unsigned i = 0; i < snapshot->header.actor_count && i < FDPS_SAVE_ACTOR_CAPACITY; ++i) {
        const fdps_saved_unit *actor = &snapshot->actors[i];
        if (fdps_session_field_actor_ready(session, i, FDPS_PLAYER_SIDE) && !actor->poison_turns &&
            fdps_save_unit_hp(actor) != fdps_save_unit_max_hp(actor)) slots[count++] = i;
    }
    return count;
}

void fdps_session_apply_field_round_rest(fdps_session *session, const unsigned *slots, size_t count) {
    for (size_t i = 0; i < count; ++i) restore_field_wait_hp(&session->active.snapshot.actors[slots[i]]);
}

/* sub_1FA30 @0x1fa30 先逐个扣生命值并播放效果，之后才移除死亡单位并递减状态。 */
bool fdps_session_field_poison(const fdps_session *session, unsigned index, uint8_t side, unsigned *damage) {
    if (index >= session->active.snapshot.header.actor_count) return false;
    const fdps_saved_unit *actor = &session->active.snapshot.actors[index];
    if (actor->side != side || (actor->flags & FDPS_SAVED_UNIT_ABSENT) || !actor->poison_turns) return false;
    *damage = fdps_save_unit_max_hp(actor) / 10u;
    return true;
}

void fdps_session_apply_field_poison(fdps_session *session, unsigned index, unsigned damage) {
    fdps_saved_unit *actor = &session->active.snapshot.actors[index];
    unsigned hp = fdps_save_unit_hp(actor);
    fdps_save_set_unit_hp(actor, (uint16_t)(damage < hp ? hp - damage : 0));
}

/* sub_1D6C0 @0x1d6c0 按存档槽位顺序收集在场的零生命单位。 */
size_t fdps_session_field_fallen(const fdps_session *session, unsigned slots[FDPS_SAVE_ACTOR_CAPACITY]) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    size_t count = 0;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *actor = &snapshot->actors[i];
        if (!(actor->flags & FDPS_SAVED_UNIT_ABSENT) && !fdps_save_unit_hp(actor)) slots[count++] = i;
    }
    return count;
}

/* sub_26180 @0x26180 从在场的倒地单位读取 +0x31 的类型和 +0x32 的有符号值。 */
size_t fdps_session_field_loot(const fdps_session *session, fdps_field_loot loot[FDPS_SAVE_ACTOR_CAPACITY]) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    size_t count = 0;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        const uint8_t *record = unit->bytes_27_36 + 0x31 - 0x27;
        if ((unit->flags & FDPS_SAVED_UNIT_ABSENT) || (int16_t)fdps_save_unit_hp(unit) > 0 ||
            record[0] == FDPS_FIELD_LOOT_NONE) continue;
        const int16_t value = (int16_t)((uint16_t)record[1] | (uint16_t)record[2] << 8);
        loot[count++] = (fdps_field_loot){i, record[0], value};
    }
    return count;
}

void fdps_session_remove_field_fallen(fdps_session *session, const unsigned *slots, size_t count) {
    fdps_saved_unit *actors = session->active.snapshot.actors;
    for (size_t i = 0; i < count; ++i) {
        actors[slots[i]].bytes_03_04[0] = 0;
        actors[slots[i]].flags = FDPS_SAVED_UNIT_ABSENT;
    }
}

/* sub_1D990 @0x1d990 从倒地事件 4 写入胜利结果。仅接入已核验的最终关无前置对白分支。 */
bool fdps_session_commit_final_victory(fdps_session *session, const fdps_field_loot *event) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (snapshot->header.stage != 29 || event->kind != FDPS_FIELD_LOOT_VICTORY ||
        (event->value != -1 && event->value != UINT8_MAX) || event->source >= snapshot->header.actor_count)
        return SDL_SetError("Unsupported field defeat event %u (unit %u, value %d)",
                            (unsigned)event->kind, event->source, (int)event->value);
    const fdps_saved_unit *source = &snapshot->actors[event->source];
    if (!(source->flags & FDPS_SAVED_UNIT_ABSENT) || fdps_save_unit_hp(source))
        return SDL_SetError("Victory event requires a fallen unit");
    session->final_victory = true;
    return true;
}

static const fd2_static_flow *numbered_flow(const fd2_static_flow *flows, size_t count,
                                           const char *kind, unsigned number) {
    char id[32];
    SDL_snprintf(id, sizeof(id), "%s.%u", kind, number);
    return fd2_static_flow_find(flows, count, id);
}

static unsigned find_item_slot(const fdps_saved_unit *unit, unsigned id);

static int campaign_query(const fdps_active_snapshot *snapshot, bool victory_latched,
                          const char *kind, unsigned stage, int fallback) {
    const fd2_static_flow *flow = numbered_flow(k_campaign_flows, FD2_CAMPAIGN_FLOW_COUNT, kind, stage);
    if (!flow) return fallback;
    int pc = flow->entry;
    for (unsigned i = 0; i < flow->count; ++i) {
        const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
        if (!node) break;
        const int32_t *args = node->args;
        bool yes;
        if (!strcmp(node->op, "result")) return args[0];
        if (!strcmp(node->op, "count_at_least")) yes = snapshot->header.actor_count >= args[0];
        else if (!strcmp(node->op, "absent")) yes = (snapshot->actors[args[0]].flags & FDPS_SAVED_UNIT_ABSENT) != 0;
        else if (!strcmp(node->op, "has_item"))
            yes = find_item_slot(&snapshot->actors[args[0]], (unsigned)args[1]) != FDPS_SAVED_ITEM_SLOTS;
        else if (!strcmp(node->op, "victory_latched")) yes = victory_latched;
        else if (!strcmp(node->op, "enemies_remain")) {
            yes = false;
            for (unsigned slot = 0; slot < snapshot->header.actor_count; ++slot) {
                const fdps_saved_unit *unit = &snapshot->actors[slot];
                if (unit->side == ENEMY_SIDE && !(unit->flags & FDPS_SAVED_UNIT_ABSENT)) { yes = true; break; }
            }
        } else break;
        pc = node->edges[yes ? FD2_FLOW_YES : FD2_FLOW_NO];
    }
    return fallback;
}

/* sub_3A3B0 @0x3a3b0、sub_3B8A0 @0x3b8a0、sub_3BA50 @0x3ba50 的结果优先级见 campaign.json。 */
fdps_field_outcome fdps_session_field_outcome(const fdps_session *session) {
    if (session->field_event_defeat) return FDPS_FIELD_DEFEATED_BY_EVENT;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    return (fdps_field_outcome)campaign_query(snapshot, session->final_victory, "outcome",
                                              snapshot->header.stage, FDPS_FIELD_UNRESOLVED);
}

/* sub_34520 @0x34520 在 sub_25240 返回的已用槽位中按物品编号查找。 */
static unsigned find_item_slot(const fdps_saved_unit *unit, unsigned id) {
    const unsigned count = first_empty_item_slot(unit);
    for (unsigned i = 0; i < count; ++i)
        if (unit->items[i].id == id) return i;
    return FDPS_SAVED_ITEM_SLOTS;
}

/* sub_3B8F0 @0x3b8f0 查询活动槽，两个条件都满足才进入 WINGA26。 */
bool fdps_session_stage26_bad_ending(const fdps_active_snapshot *snapshot) {
    return campaign_query(snapshot, false, "bad_ending", 26, 1) != 0;
}

/* sub_39E10 @0x39e10 将敌人生命值清零，调用 sub_1D6C0 播放剩余敌人的倒地。 */
void fdps_session_finish_final_enemies(fdps_session *session) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i)
        if (snapshot->actors[i].side == ENEMY_SIDE) fdps_save_set_unit_hp(&snapshot->actors[i], 0);
}

/* sub_3A410 @0x3a410 先由 sub_282B0 习得首个法术。首关及最终关均由 sub_23980 @0x23980 同步名册。 */
bool fdps_session_prepare_victory(const fdps_session *session, fdps_active_snapshot *result) {
    if (fdps_session_field_outcome(session) != FDPS_FIELD_WON)
        return SDL_SetError("The battle has not been won");
    fdps_active_snapshot next = session->active.snapshot;
    const fd2_static_flow *flow = numbered_flow(k_campaign_flows, FD2_CAMPAIGN_FLOW_COUNT, "prepare", next.header.stage);
    if (!flow) return SDL_SetError("Missing victory flow for stage %u", (unsigned)next.header.stage);
    int pc = flow->entry;
    for (unsigned i = 0; i < flow->count; ++i) {
        const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
        if (!node) break;
        const int32_t *args = node->args;
        unsigned port = FD2_FLOW_NEXT;
        if (!strcmp(node->op, "end")) {
            *result = next;
            return true;
        }
        if (!strcmp(node->op, "bad_ending"))
            port = fdps_session_stage26_bad_ending(&next) ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "remove_item")) {
            fdps_saved_unit *unit = &next.actors[args[0]];
            unsigned slot = find_item_slot(unit, (unsigned)args[1]);
            if (slot == FDPS_SAVED_ITEM_SLOTS) return SDL_SetError("Victory item missing");
            remove_item_slot(unit, slot);
        } else if (!strcmp(node->op, "learn_spell"))
            next.actors[args[0]].learned_spells[args[1] / 8] |= (uint8_t)(1u << (args[1] % 8));
        else if (!strcmp(node->op, "sync_roster")) {
            if (!fdps_resume_sync_victory(session->disc, &next)) return false;
        } else break;
        pc = node->edges[port];
    }
    return SDL_SetError("Invalid victory flow for stage %u", (unsigned)next.header.stage);
}

/* sub_36BB0 @0x36bb0、sub_36F10 @0x36f10、sub_36F70 @0x36f70、sub_372D0 @0x372d0、sub_37730 @0x37730、sub_378F0 @0x378f0、
 * sub_37A50 @0x37a50、sub_38180 @0x38180、sub_38CC0 @0x38cc0、sub_39190 @0x39190。
 * 活动 MAP 给出触发条件，零值跳过相应步骤。 */
typedef struct {
    uint8_t stage, turn, side, event, dialogue_before, group, dialogue_after, result;
} fdps_field_turn_sequence;
typedef struct {
    uint8_t stage, turn, side, event, script, strategy_actor, strategy_mode;
} fdps_field_turn_script;
typedef struct fdps_field_turn_followup {
    uint8_t stage, turn, side, event, focus_slot, focus_frames;
    uint8_t next_focus_slot, next_focus_frames;
    uint8_t release_first, release_end, release_second_first, release_second_end;
} fdps_field_turn_followup;
typedef struct fdps_field_turn_step {
    uint8_t stage, turn, side, event, group, fragment;
    uint8_t focus_x, focus_y, focus_frames, strategy_first, strategy_end, strategy_mode;
} fdps_field_turn_step;
typedef struct fdps_field_arrival_sequence {
    uint8_t stage, event, state_byte, dialogue, group_before, group_after;
    uint8_t focus_x, focus_y, next_focus_x, next_focus_y, focus_frames, latch_after_dialogue, mover_sides;
    uint8_t release_first, release_end;
    uint32_t spawn_us;
} fdps_field_arrival_sequence;
/* sub_370E0 @0x370e0、sub_395D0 @0x395d0、sub_39670 @0x39670 在行军落点改写策略。
 * 255 表示不限移动单位的阵营或不使用一次性标记。 */
typedef struct fdps_field_arrival_strategy {
    uint8_t stage, event, mover_side, state_byte;
    uint8_t first, end, mode, second_first, second_end, second_mode;
} fdps_field_arrival_strategy;
typedef struct fdps_field_arrival_script {
    uint8_t stage, event, state_byte, script;
    uint8_t strategy_first, strategy_end, strategy_mode, goal_actor, goal_x, goal_y;
} fdps_field_arrival_script;
typedef struct fdps_field_arrival_departure {
    uint8_t stage, event, state_byte, first, end, dialogue_first, dialogue_split;
    uint8_t dialogue_low, dialogue_high, reward_actor, reward_two, reward_three, reward_four;
} fdps_field_arrival_departure;
typedef struct fdps_field_landing {
    uint8_t stage, event, mode, actor, character, sides, turn_limit, state_byte, required_item, needs_space;
    uint8_t first, end;
    uint16_t minimum_funds;
} fdps_field_landing;
typedef struct {
    uint8_t op;
    uint16_t a;
    uint8_t b, c;
} fdps_field_landing_step;
/* 操作编号由 fdps_turn_events 冷表生成契约校验。 */
enum { LANDING_SPAWN, LANDING_FOCUS, LANDING_DIALOGUE, LANDING_LATCH,
       LANDING_EXCHANGE, LANDING_STRATEGY, LANDING_SHOW_LAST_ACTOR, LANDING_GRANT,
       LANDING_CHECK_ITEM, LANDING_JUMP, LANDING_CHOICE, LANDING_REMOVE, LANDING_FUNDS, LANDING_REFRESH_STATS };
#include "fdps_turn_events.inc"

/* sub_2D210 @0x2d210 按固定槽位寻址，包括当前未纳入单位计数的槽位。 */
static void set_field_strategy(fdps_active_snapshot *snapshot, unsigned first, unsigned end, uint8_t mode) {
    for (unsigned slot = first; slot < end; ++slot) {
        uint8_t *strategy = &snapshot->actors[slot].bytes_27_36[0x34 - 0x27];
        *strategy = (uint8_t)((*strategy & 0xf0u) | mode);
    }
}

static bool prepare_field_landing(const fdps_session *session, unsigned index, fdps_field_event_action *action) {
    const fdps_field_landing *landing = action->landing;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    const fdps_saved_unit *actor = &snapshot->actors[index];
    if ((landing->actor != UINT8_MAX && index != landing->actor) ||
        (landing->character != UINT8_MAX && actor->character_id != landing->character) ||
        actor->side > FDPS_PLAYER_SIDE || !(landing->sides & (1u << actor->side)) ||
        (landing->turn_limit && snapshot->header.turn > landing->turn_limit) ||
        (landing->state_byte != UINT8_MAX && snapshot->terrain_state[landing->state_byte]) ||
        (landing->required_item != UINT8_MAX &&
         find_item_slot(actor, landing->required_item) == FDPS_SAVED_ITEM_SLOTS) ||
        (landing->needs_space && first_empty_item_slot(actor) == FDPS_SAVED_ITEM_SLOTS) ||
        fdps_session_funds(session) < landing->minimum_funds) {
        action->landing = NULL;
        return true;
    }
    const fdps_resume_layer *layer = &session->active.layers[0];
    for (unsigned i = landing->first; i < landing->end; ++i) {
        const fdps_field_landing_step *step = &k_fdps_field_landing_steps[i];
        if (step->op == LANDING_FOCUS && (step->a >= layer->width || step->b >= layer->height))
            return SDL_SetError("Landing event %d focus is outside the map", (int)action->code);
    }
    action->landing_actor = (uint8_t)index;
    action->landing_next = landing->first;
    return true;
}

/* sub_37CD0 @0x37cd0、sub_381D0 @0x381d0、sub_382F0 @0x382f0、sub_38B60 @0x38b60、sub_38E60 @0x38e60、
 * sub_38FD0 @0x38fd0、sub_39060 @0x39060、sub_39230 @0x39230 按对白、选择和镜头返回点提交落点效果。 */
static bool advance_field_landing(fdps_session *session, fdps_field_event_action *action) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    fdps_saved_unit *actor = &snapshot->actors[action->landing_actor];
    if (action->choice_step) return SDL_SetError("Landing event %d is awaiting an answer", (int)action->code);
    action->fragment = action->focus_frames = action->portrait = 0;
    action->hold_camera = action->landing_cursor = false;
    while (action->landing_next < action->landing->end) {
        const fdps_field_landing_step *step = &k_fdps_field_landing_steps[action->landing_next++];
        switch (step->op) {
        case LANDING_SPAWN:
            if (!fdps_opening_spawn_field_group(session->disc, &session->active, step->a, 0)) return false;
            break;
        case LANDING_FOCUS:
            action->focus_cell = (fdps_saved_cell){(uint8_t)step->a, step->b};
            action->focus_frames = step->c;
            return true;
        case LANDING_DIALOGUE:
            action->fragment = (uint8_t)step->a;
            action->portrait = step->b;
            action->landing_cursor = step->c != 0;
            return true;
        case LANDING_CHOICE:
            action->fragment = (uint8_t)step->a;
            action->portrait = step->b;
            action->landing_cursor = true;
            action->choice_step = step->c;
            return true;
        case LANDING_LATCH:
            snapshot->terrain_state[step->a] = 1;
            break;
        case LANDING_REMOVE:
        case LANDING_EXCHANGE: {
            const unsigned slot = find_item_slot(actor, (uint8_t)step->a);
            if (slot == FDPS_SAVED_ITEM_SLOTS)
                return SDL_SetError("Landing event %d lost item %u", (int)action->code, (unsigned)step->a);
            fdps_saved_unit next = *actor;
            remove_item_slot(&next, slot);
            if (step->op == LANDING_EXCHANGE) {
                next.items[first_empty_item_slot(&next)] = (fdps_saved_item){.id = step->b};
                if (!fdps_resume_refresh_combat_stats(session->disc, &next)) return false;
            }
            *actor = next;
            break;
        }
        case LANDING_STRATEGY:
            set_field_strategy(snapshot, step->a, step->b ? step->b : snapshot->header.actor_count, step->c);
            break;
        case LANDING_SHOW_LAST_ACTOR:
            snapshot->actors[snapshot->header.actor_count - 1].flags = (uint8_t)step->a;
            action->hold_camera = true;
            action->focus_frames = step->b;
            return true;
        case LANDING_GRANT: {
            const unsigned slot = first_empty_item_slot(actor);
            if (slot == FDPS_SAVED_ITEM_SLOTS)
                return SDL_SetError("Landing event %d has no free item slot", (int)action->code);
            actor->items[slot] = (fdps_saved_item){.id = (uint8_t)step->a};
            break;
        }
        case LANDING_FUNDS:
            if (!fdps_session_adjust_funds(session, step->b ? -(int32_t)step->a : (int32_t)step->a))
                return false;
            break;
        case LANDING_REFRESH_STATS:
            if (!fdps_resume_refresh_combat_stats(session->disc, actor)) return false;
            break;
        case LANDING_CHECK_ITEM:
            if (find_item_slot(actor, (uint8_t)step->a) == FDPS_SAVED_ITEM_SLOTS)
                action->landing_next = step->b;
            break;
        case LANDING_JUMP:
            action->landing_next = (uint8_t)step->a;
            break;
        default:
            return SDL_SetError("Unknown landing event step %u", (unsigned)step->op);
        }
    }
    const unsigned state_byte = action->landing->state_byte;
    action->landing = NULL;
    if (action->actor_after) {
        snapshot->actors[action->actor_after - 1].flags |= FDPS_SAVED_UNIT_ACTED;
        action->actor_after = 0;
    }
    if (SDL_GetLogPriority(SDL_LOG_CATEGORY_APPLICATION) <= SDL_LOG_PRIORITY_TRACE) {
        char items[FDPS_SAVED_ITEM_SLOTS * 2u + 1u] = {0};
        size_t offset = 0;
        for (unsigned slot = 0; slot < FDPS_SAVED_ITEM_SLOTS; ++slot) {
            if (actor->items[slot].flags & FDPS_SAVED_ITEM_EMPTY) continue;
            SDL_snprintf(items + offset, 3, "%02x", (unsigned)actor->items[slot].id);
            offset += 2;
        }
        const unsigned latch = state_byte == UINT8_MAX ? 0 : snapshot->terrain_state[state_byte];
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS field landing completed event=%d actor=%u count=%u funds=%" PRIu32 " state=%u latch=%u items=%s",
                     (int)action->code, (unsigned)action->landing_actor, (unsigned)snapshot->header.actor_count,
                     fdps_session_funds(session), state_byte, latch, items);
    }
    return true;
}

bool fdps_session_answer_field_landing(fdps_field_event_action *action, bool refused) {
    if (!action->choice_step) return SDL_SetError("No pending landing event choice");
    if (refused) action->landing_next = action->choice_step;
    action->choice_step = 0;
    return true;
}

static const fdps_field_turn_sequence *field_turn_sequence(const fdps_saved_active_header *header,
                                                          unsigned side, unsigned code) {
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_turn_sequences); ++i) {
        const fdps_field_turn_sequence *event = &k_fdps_field_turn_sequences[i];
        if (event->stage == header->stage && event->turn == header->turn &&
            event->side == side && event->event == code) return event;
    }
    return NULL;
}

/* sub_37780 @0x37780、sub_384E0 @0x384e0 和 sub_38A30 @0x38a30 在镜头或对白结束后继续同一回合事件。 */
static bool advance_field_turn_steps(fdps_session *session, fdps_field_event_action *action) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (; action->turn_step != action->turn_end; ++action->turn_step) {
        const fdps_field_turn_step *step = action->turn_step;
        const fdps_resume_layer *layer = &session->active.layers[0];
        if (step->focus_frames && (step->focus_x >= layer->width || step->focus_y >= layer->height))
            return SDL_SetError("Turn event %d focus is outside the active map", (int)action->code);
        if (step->group && !fdps_opening_spawn_field_group(session->disc, &session->active, step->group, 0))
            return false;
        set_field_strategy(snapshot, step->strategy_first, step->strategy_end, step->strategy_mode);
        if (step->fragment || step->focus_frames) {
            action->fragment = step->fragment;
            action->focus_cell = (fdps_saved_cell){step->focus_x, step->focus_y};
            action->focus_frames = step->focus_frames;
            ++action->turn_step;
            return true;
        }
    }
    action->fragment = action->focus_frames = 0;
    return true;
}

/* sub_37600 @0x37600 在第一段对白后统计离场单位，在最后一段对白后提交物品及离场标记。 */
static void continue_field_departure(fdps_active_snapshot *snapshot, fdps_field_event_action *action) {
    const fdps_field_arrival_departure *departure = action->arrival_departure;
    const unsigned mover = action->departure_actor;
    const unsigned count = snapshot->terrain_state[departure->state_byte];
    if (action->fragment == departure->dialogue_first + mover - departure->first) {
        unsigned absent = 0;
        for (unsigned i = departure->first; i < departure->end; ++i)
            absent += (snapshot->actors[i].flags & FDPS_SAVED_UNIT_ABSENT) != 0;
        if (absent == departure->end - departure->first - 1u && count > 1) {
            action->fragment = mover < departure->dialogue_split ? departure->dialogue_low : departure->dialogue_high;
            return;
        }
    } else {
        fdps_saved_unit *recipient = &snapshot->actors[departure->reward_actor];
        const unsigned slot = first_empty_item_slot(recipient);
        const uint8_t item = count == 2 ? departure->reward_two :
                             count == 3 ? departure->reward_three : departure->reward_four;
        /* sub_25D20 @0x25d20 写入第一个空槽，背包已满时不改变任何槽位。 */
        if (slot < FDPS_SAVED_ITEM_SLOTS) recipient->items[slot] = (fdps_saved_item){.id = item};
    }
    snapshot->actors[mover].flags = FDPS_SAVED_UNIT_ABSENT;
    if (action->actor_after) snapshot->actors[mover].flags |= FDPS_SAVED_UNIT_ACTED;
    action->arrival_departure = NULL;
    action->fragment = 0;
    action->actor_after = 0;
}

/* 增援提交一次，结果在最后一段对白关闭后提交。sub_29220 @0x29220 在 0x29389 处理战败结果 1。 */
bool fdps_session_continue_field_event(fdps_session *session, fdps_field_event_action *action) {
    if (action->landing) return advance_field_landing(session, action);
    if (action->turn_step) return advance_field_turn_steps(session, action);
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (action->arrival_departure) {
        continue_field_departure(snapshot, action);
        return true;
    }
    const fdps_field_turn_followup *followup = action->followup;
    const unsigned required = followup ? SDL_max(followup->release_end, followup->release_second_end) : 0;
    if (action->arrival_script) {
        /* sub_374E0 @0x374e0 在 ICON7-3 返回后分配目标格和移动策略。 */
        const fdps_field_arrival_script *arrival = action->arrival_script;
        uint8_t *goal = snapshot->actors[arrival->goal_actor].bytes_27_36 + (0x35 - 0x27);
        goal[0] = arrival->goal_x;
        goal[1] = arrival->goal_y;
        set_field_strategy(snapshot, arrival->strategy_first, arrival->strategy_end, arrival->strategy_mode);
        set_field_strategy(snapshot, arrival->goal_actor, arrival->goal_actor + 1u, 0);
        action->arrival_script = NULL;
    } else if (action->script && action->strategy_actor != UINT8_MAX) {
        if (action->strategy_actor >= snapshot->header.actor_count)
            return SDL_SetError("Turn event %d requires actor slot %u", (int)action->code, action->strategy_actor);
        /* sub_372D0 @0x372d0 在 ICON7-2 返回后改写策略的低半字节。 */
        uint8_t *strategy = &snapshot->actors[action->strategy_actor].bytes_27_36[0x34 - 0x27];
        *strategy = (uint8_t)((*strategy & 0xf0u) | action->strategy_mode);
    }
    action->script = 0;
    if (action->group) {
        const bool focus = followup && followup->focus_frames;
        const bool next_focus = followup && followup->next_focus_frames;
        const unsigned minimum = SDL_max(required, SDL_max(focus ? followup->focus_slot + 1u : 0,
                                                          next_focus ? followup->next_focus_slot + 1u : 0));
        if (!fdps_opening_spawn_field_group(session->disc, &session->active, action->group, minimum)) return false;
        if (focus) {
            action->focus_cell = snapshot->actors[followup->focus_slot].cell;
            action->focus_frames = followup->focus_frames;
        }
        if (next_focus) {
            action->next_focus_cell = snapshot->actors[followup->next_focus_slot].cell;
            action->next_focus_frames = followup->next_focus_frames;
        }
    } else if (snapshot->header.actor_count < required) {
        return SDL_SetError("Turn event %d requires actor slot %u", (int)action->code, required - 1);
    } else {
        action->focus_frames = 0;
        action->next_focus_frames = 0;
    }
    action->group = 0;
    action->fragment = action->fragment_after;
    action->fragment_after = 0;
    if (!action->fragment) {
        if (action->arrival_sequence) {
            const fdps_field_arrival_sequence *arrival = action->arrival_sequence;
            if (arrival->latch_after_dialogue) snapshot->terrain_state[arrival->state_byte] = 1;
            /* sub_38400 @0x38400 在对白和置标记之后，清除固定槽位的策略低半字节。 */
            set_field_strategy(snapshot, arrival->release_first, arrival->release_end, 0);
            action->arrival_sequence = NULL;
        }
        if (followup) {
            /* sub_36F70 @0x36f70 和 sub_39190 @0x39190 在对白结束后清除指定槽位的策略低半字节。 */
            for (unsigned i = followup->release_first; i < followup->release_end; ++i)
                snapshot->actors[i].bytes_27_36[0x34 - 0x27] &= 0xf0u;
            for (unsigned i = followup->release_second_first; i < followup->release_second_end; ++i)
                snapshot->actors[i].bytes_27_36[0x34 - 0x27] &= 0xf0u;
            action->followup = NULL;
        }
        if (action->result == 1) {
            session->field_event_defeat = true;
            action->result = 0;
        }
        if (action->actor_after) {
            session->active.snapshot.actors[action->actor_after - 1].flags |= FDPS_SAVED_UNIT_ACTED;
            action->actor_after = 0;
        }
    }
    return true;
}

/* sub_2E030 @0x2e030 按移动模式匹配。sub_36C70 @0x36c70 先置标记，sub_39770 @0x39770 在对白结束后置标记。 */
bool fdps_session_field_arrival(const fdps_session *session, fdps_saved_cell cell, unsigned mode,
                                fdps_field_event_action *action) {
    *action = (fdps_field_event_action){.code = FDPS_FIELD_EVENT_DONE};
    const fdps_resume_state *scene = &session->active;
    if (cell.x >= scene->detail.width || cell.y >= scene->detail.height || !scene->detail.cells)
        return SDL_SetError("Missing original field detail at (%u,%u)", (unsigned)cell.x, (unsigned)cell.y);
    const unsigned detail = scene->detail.cells[(size_t)cell.y * scene->detail.width + cell.x];
    if (!detail) return true;
    const fdps_tile_attribute *attr = fdps_resume_attribute_at(&scene->layers[0], cell.x, cell.y);
    if (!attr) return SDL_SetError("Missing original field attributes at (%u,%u)", (unsigned)cell.x, (unsigned)cell.y);
    const fdps_active_snapshot *snapshot = &scene->snapshot;
    if (detail >= (sizeof(snapshot->stage_metadata) - 49) / 2)
        return SDL_SetError("Invalid original field detail %u", detail);
    const uint8_t *event = snapshot->stage_metadata + 49 + detail * 2;
    if ((attr->flags & 0x60u) || event[0] == UINT8_MAX || event[1] != mode) return true;
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_landings); ++i) {
        const fdps_field_landing *landing = &k_fdps_field_landings[i];
        if (landing->stage != snapshot->header.stage || landing->event != event[0] || landing->mode != mode)
            continue;
        action->code = (fdps_field_event)event[0];
        action->landing = landing;
        return true;
    }
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_arrival_sequences); ++i) {
        const fdps_field_arrival_sequence *arrival = &k_fdps_field_arrival_sequences[i];
        if (arrival->stage != snapshot->header.stage || arrival->event != event[0]) continue;
        action->code = (fdps_field_event)event[0];
        if (!snapshot->terrain_state[arrival->state_byte])
            *action = (fdps_field_event_action){.code = (fdps_field_event)event[0], .fragment = arrival->dialogue,
                .group_before = arrival->group_before, .group = arrival->group_after,
                .focus_cell = {arrival->focus_x, arrival->focus_y},
                .next_focus_cell = {arrival->next_focus_x, arrival->next_focus_y},
                .focus_frames = arrival->focus_frames, .next_focus_frames = arrival->focus_frames,
                .arrival_sequence = arrival, .spawn_us = arrival->spawn_us};
        return true;
    }
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_arrival_strategies); ++i) {
        const fdps_field_arrival_strategy *strategy = &k_fdps_field_arrival_strategies[i];
        if (strategy->stage != snapshot->header.stage || strategy->event != event[0]) continue;
        action->code = (fdps_field_event)event[0];
        action->arrival_strategy = strategy;
        return true;
    }
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_arrival_scripts); ++i) {
        const fdps_field_arrival_script *arrival = &k_fdps_field_arrival_scripts[i];
        if (arrival->stage != snapshot->header.stage || arrival->event != event[0]) continue;
        action->code = (fdps_field_event)event[0];
        if (!snapshot->terrain_state[arrival->state_byte]) {
            action->script = arrival->script;
            action->arrival_script = arrival;
        }
        return true;
    }
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_arrival_departures); ++i) {
        const fdps_field_arrival_departure *arrival = &k_fdps_field_arrival_departures[i];
        if (arrival->stage != snapshot->header.stage || arrival->event != event[0]) continue;
        action->code = (fdps_field_event)event[0];
        action->arrival_departure = arrival;
        return true;
    }
    return SDL_SetError("Original cell event %u needs a handler at (%u,%u)",
                        (unsigned)event[0], (unsigned)cell.x, (unsigned)cell.y);
}

/* sub_14AB0 @0x14ab0 在落点事件之后写入行动标记。sub_12B20 @0x12b20 在同盟行动提交后分派落点事件。 */
static bool commit_field_arrival(fdps_session *session, fdps_field_event_action *arrival, bool march) {
    if (!fdps_session_can_commit_wait(session)) return SDL_SetError("This field move cannot be committed");
    const fdps_scene_route *route = session->route;
    *arrival = (fdps_field_event_action){.code = FDPS_FIELD_EVENT_DONE};
    /* sub_2D360 等移动结束后记录最后一个模式 0 事件，由行军调用者分派。 */
    for (size_t i = 0; i + 1 < route->length; ++i) {
        if (!fdps_session_field_arrival(session, route->cells[i], 0, arrival)) return false;
        if (arrival->code != FDPS_FIELD_EVENT_DONE) break;
    }
    if (!recheck_route(session)) return false;
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    fdps_saved_unit *mover = &snapshot->actors[route->actor_index];
    if (arrival->landing) {
        if (!prepare_field_landing(session, route->actor_index, arrival)) return false;
        if (arrival->landing) {
            const fdps_saved_cell origin = mover->cell;
            mover->cell = route->target;
            if (!advance_field_landing(session, arrival)) {
                mover->cell = origin;
                return false;
            }
        }
    }
    /* sub_36EA0 @0x36ea0、sub_378A0 @0x378a0 接受非敌方，sub_38380 @0x38380、sub_38400 @0x38400 只接受我方。 */
    const fdps_field_arrival_sequence *sequence = arrival->arrival_sequence;
    if (sequence && (mover->side > FDPS_PLAYER_SIDE || !(sequence->mover_sides & (1u << mover->side)))) {
        *arrival = (fdps_field_event_action){.code = arrival->code};
        sequence = NULL;
    }
    const fdps_field_arrival_strategy *strategy = arrival->arrival_strategy;
    if (strategy && (strategy->mover_side == UINT8_MAX || mover->side == strategy->mover_side) &&
        (strategy->state_byte == UINT8_MAX || !snapshot->terrain_state[strategy->state_byte])) {
        if (strategy->state_byte != UINT8_MAX) snapshot->terrain_state[strategy->state_byte] = 1;
        set_field_strategy(snapshot, strategy->first, strategy->end, strategy->mode);
        set_field_strategy(snapshot, strategy->second_first, strategy->second_end, strategy->second_mode);
    }
    const bool spawn_now = arrival->group_before != 0;
    if (spawn_now) {
        const fdps_resume_layer *layer = &session->active.layers[0];
        if (arrival->focus_frames && (arrival->focus_cell.x >= layer->width ||
            arrival->focus_cell.y >= layer->height || arrival->next_focus_cell.x >= layer->width ||
            arrival->next_focus_cell.y >= layer->height))
            return SDL_SetError("Arrival event %d focus is outside the active map", (int)arrival->code);
        /* sub_378A0 与 sub_39770 @0x39770 以行军后的单位占位择取增援落点。 */
        const fdps_saved_cell origin = mover->cell;
        mover->cell = route->target;
        if (!fdps_opening_spawn_field_group(session->disc, &session->active, arrival->group_before, 0)) {
            mover->cell = origin;
            return false;
        }
        arrival->group_before = 0;
    }
    if (sequence && !sequence->latch_after_dialogue) snapshot->terrain_state[sequence->state_byte] = 1;
    if (arrival->arrival_script) snapshot->terrain_state[arrival->arrival_script->state_byte] = 1;
    const fdps_field_arrival_departure *departure = arrival->arrival_departure;
    if (departure) {
        const unsigned index = route->actor_index;
        if (index >= departure->first && index < departure->end) {
            ++snapshot->terrain_state[departure->state_byte];
            arrival->fragment = (uint8_t)(departure->dialogue_first + index - departure->first);
            arrival->departure_actor = (uint8_t)index;
        } else arrival->arrival_departure = NULL;
    }
    const bool defer = march && (arrival->fragment || arrival->script || arrival->focus_frames);
    if (defer) arrival->actor_after = (uint8_t)(route->actor_index + 1);
    commit_route(session, !defer);
    return true;
}

bool fdps_session_commit_field_march(fdps_session *session, fdps_field_event_action *arrival) {
    return commit_field_arrival(session, arrival, true);
}

/* sub_15470 @0x15839 在移动和指令提交后分派模式 1 的落点事件。 */
bool fdps_session_begin_field_landing(fdps_session *session, unsigned index, fdps_field_event_action *action) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (session->pending || session->route || index >= snapshot->header.actor_count ||
        !(snapshot->actors[index].flags & FDPS_SAVED_UNIT_ACTED))
        return SDL_SetError("Landing event requires a committed actor");
    if (!fdps_session_field_arrival(session, snapshot->actors[index].cell, 1, action)) return false;
    if (!action->landing) return true;
    if (!prepare_field_landing(session, index, action)) return false;
    return !action->landing || advance_field_landing(session, action);
}

bool fdps_session_commit_field_ai_wait(fdps_session *session, fdps_field_event_action *arrival) {
    const fdps_scene_route *route = session->route;
    /* 同盟的普通移动返回 sub_12B20 分派。敌军的行动由另一轮循环处理。 */
    if (route && route->command_side == 1 && route->length > 1 && !fdps_session_field_ai_exits(session))
        return commit_field_arrival(session, arrival, false);
    *arrival = (fdps_field_event_action){.code = FDPS_FIELD_EVENT_DONE};
    bool restored_hp;
    return fdps_session_commit_field_wait(session, &restored_hp);
}

/* sub_36D00 @0x36d00、sub_37250 @0x37250、sub_38020 @0x38020、sub_38110 @0x38110、
 * sub_38150 @0x38150、sub_39550 @0x39550 的即时回合编排。MAP 仍决定触发的回合和阵营。 */
static bool run_immediate_turn(fdps_session *session, uint8_t side, fdps_field_event_action *action) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    unsigned turn = snapshot->header.turn;
    const fd2_static_flow *flow = numbered_flow(k_field_turn_flows, FD2_FIELD_TURN_FLOW_COUNT,
                                                "turn", (unsigned)action->code);
    if (!flow) return SDL_SetError("Unconfirmed sequence for turn event %u (stage %u, turn %u, side %u)",
                                   (unsigned)action->code, (unsigned)snapshot->header.stage, turn, (unsigned)side);
    /* 即时图至多 254 个节点。先核对所选分支的槽位，增援成功后再按原顺序写回。 */
    uint8_t releases[UINT8_MAX];
    unsigned release_count = 0;
    int pc = flow->entry;
    for (unsigned i = 0; i < flow->count; ++i) {
        const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
        if (!node) break;
        const int32_t *args = node->args;
        unsigned port = FD2_FLOW_NEXT;
        if (!strcmp(node->op, "end")) {
            for (unsigned j = 0; j < release_count; ++j) {
                const int32_t *range = flow->nodes[releases[j]].args;
                set_field_strategy(snapshot, (unsigned)range[0], (unsigned)range[1], 0);
            }
            return true;
        }
        if (!strcmp(node->op, "turn_is")) port = turn == (unsigned)args[0] ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "release")) {
            if (snapshot->header.actor_count < args[1])
                return SDL_SetError("Turn event %u requires actor slot %u", (unsigned)action->code, (unsigned)args[1] - 1);
            if (release_count >= SDL_arraysize(releases) || (unsigned)pc > UINT8_MAX) break;
            releases[release_count++] = (uint8_t)pc;
        } else if (!strcmp(node->op, "spawn_by_turn")) {
            if (turn < (unsigned)args[0])
                return SDL_SetError("Turn event %u requires turn %u or later", (unsigned)action->code, (unsigned)args[0]);
            unsigned group = (turn - (unsigned)args[0]) / (unsigned)args[1];
            if (!fdps_opening_spawn_field_group(session->disc, &session->active, group, 0)) return false;
        } else if (!strcmp(node->op, "focus")) {
            action->focus_cell = (fdps_saved_cell){(uint8_t)args[0], (uint8_t)args[1]};
            action->focus_frames = (uint8_t)args[2];
        } else break;
        pc = node->edges[port];
    }
    return SDL_SetError("Invalid turn flow %u", (unsigned)action->code);
}

/* 按活动 MAP 的四个键选择一种已校验的定义，同一触发点只会匹配一种编排。 */
static bool begin_field_turn(fdps_session *session, uint8_t side, fdps_field_event_action *action) {
    const fdps_saved_active_header *header = &session->active.snapshot.header;
    const unsigned code = (unsigned)action->code;
    const fdps_field_turn_sequence *event = field_turn_sequence(header, side, code);
    if (event) {
        action->fragment = event->dialogue_before;
        action->group = event->group;
        action->fragment_after = event->dialogue_after;
        action->result = event->result;
        for (size_t i = 0; i < SDL_arraysize(k_fdps_field_turn_followups); ++i) {
            const fdps_field_turn_followup *followup = &k_fdps_field_turn_followups[i];
            if (followup->stage == header->stage && followup->turn == header->turn &&
                followup->side == side && followup->event == code) {
                action->followup = followup;
                break;
            }
        }
        return action->fragment || fdps_session_continue_field_event(session, action);
    }
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_turn_scripts); ++i) {
        const fdps_field_turn_script *script = &k_fdps_field_turn_scripts[i];
        if (script->stage != header->stage || script->turn != header->turn ||
            script->side != side || script->event != code) continue;
        if (script->strategy_actor != UINT8_MAX && script->strategy_actor >= header->actor_count)
            return SDL_SetError("Turn event %u requires actor slot %u", code, (unsigned)script->strategy_actor);
        action->script = script->script;
        action->strategy_actor = script->strategy_actor;
        action->strategy_mode = script->strategy_mode;
        return true;
    }
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_turn_steps); ++i) {
        const fdps_field_turn_step *step = &k_fdps_field_turn_steps[i];
        if (step->stage != header->stage || step->turn != header->turn || step->side != side || step->event != code) {
            if (action->turn_step) break;
            continue;
        }
        if (step->strategy_end > header->actor_count)
            return SDL_SetError("Turn event %u requires actor slot %u", code, (unsigned)step->strategy_end - 1);
        if (!action->turn_step) action->turn_step = step;
        action->turn_end = step + 1;
    }
    if (action->turn_step) return advance_field_turn_steps(session, action);
    return run_immediate_turn(session, side, action);
}

/* sub_2E0C0 @0x2e0c0 依次比较活动 MAP 的 16 组回合、事件和阵营。 */
bool fdps_session_next_field_event(fdps_session *session, uint8_t side, unsigned *next, fdps_field_event_action *action) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    unsigned i = *next;
    for (; i < 16; ++i) {
        const uint8_t *entry = snapshot->stage_metadata + 3 + 3 * i;
        if (entry[0] != snapshot->header.turn || entry[2] != side) continue;
        fdps_field_event_action selected = {.code = (fdps_field_event)entry[1]};
        if (!begin_field_turn(session, side, &selected)) return false;
        *next = i + 1;
        *action = selected;
        return true;
    }
    *next = i;
    *action = (fdps_field_event_action){.code = FDPS_FIELD_EVENT_DONE};
    return true;
}

bool fdps_session_finish_field_status(fdps_session *session, uint8_t side) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    fdps_saved_unit changed[FDPS_SAVE_ACTOR_CAPACITY];
    unsigned slots[FDPS_SAVE_ACTOR_CAPACITY], count = 0;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *actor = &actors[i];
        if (actor->side != side || (actor->flags & FDPS_SAVED_UNIT_ABSENT)) continue;
        if (!fdps_save_unit_hp(actor)) return SDL_SetError("Unit %u requires the original death event", i);
        fdps_saved_unit next = *actor;
        uint8_t *statuses[] = {&next.attack_boost, &next.defense_boost, &next.accuracy_boost,
                              &next.poison_turns, &next.action_lock, &next.bytes_27_36[0]};
        bool expired = false;
        for (size_t j = 0; j < SDL_arraysize(statuses); ++j)
            if (*statuses[j] && !--*statuses[j]) expired = true;
        if (expired && !fdps_resume_refresh_combat_stats(session->disc, &next)) return false;
        slots[count] = i;
        changed[count++] = next;
    }
    for (unsigned i = 0; i < count; ++i) actors[slots[i]] = changed[i];
    return true;
}

void fdps_session_clear_field_actions(fdps_session *session) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i)
        snapshot->actors[i].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
}

/* sub_119E0 @0x119e0 先找远程路线中最后可达格，再按距离、轴差和行列次序选落点。 */
static bool approach_field_cell(const fdps_resume_state *scene, const fdps_saved_unit *actor,
                                fdps_scene_route *route, fdps_saved_cell goal) {
    const uint64_t cell_count = (unsigned)(route->width * route->height);
    const uint64_t clear = cell_count * ROUTE_CLEAR_CELL_NS;
    /* sub_119E0 @0x119e0 的初查、落点选择与回溯前各传播一次，SDL 复用同一份短程结果。 */
    route->planning_ns += 3 * (clear + route->spread_ns) + cell_count * ROUTE_LIST_CELL_NS;
    /* @0x11d3a 在开始走动前仍调用 sub_10B20 清除最后一次传播。 */
    route->planning_ns += clear;
    if (!reachable_cell(route, goal)) {
        fdps_scene_route *far = spread_route(scene, actor->cell, scene->movement_costs[actor->class_id], 100, NULL, true);
        if (!far) return false;
        trace_route(far, goal, true);
        route->planning_ns += clear + far->spread_ns;
        if (far->length) route->planning_ns += clear + route->spread_ns;
        /* sub_119E0 @0x119e0 向前走一格后才检查可达性，起点不参与截取目标。 */
        for (size_t i = 0; i + 1 < far->length; ++i) {
            if (!reachable_cell(route, far->cells[i])) continue;
            goal = far->cells[i];
            break;
        }
        free_route(far);
    }
    fdps_saved_cell landing = actor->cell;
    int nearest = INT_MAX, balance = INT_MAX;
    for (int at = 0; at < route->width * route->height; ++at) {
        const route_node *node = &route->nodes[at];
        if (node->previous < 0 || (node->flags & ROUTE_OCCUPIED)) continue;
        const fdps_saved_cell cell = {(uint8_t)(at % route->width), (uint8_t)(at / route->width)};
        int dx = SDL_abs((int)cell.x - goal.x), dy = SDL_abs((int)cell.y - goal.y);
        int distance = dx + dy, imbalance = SDL_abs(dx - dy);
        if (distance > nearest || (distance == nearest && imbalance >= balance)) continue;
        landing = cell;
        nearest = distance;
        balance = imbalance;
    }
    trace_route(route, landing, false);
    return route->length != 0 || SDL_SetError("Cannot trace the selected AI landing");
}

/* sub_14AB0 @0x14ab0 调用 sub_119E0 向确认时的光标格行军。 */
bool fdps_session_begin_field_march(fdps_session *session, unsigned index, fdps_saved_cell goal, uint64_t *work_ns) {
    const fdps_resume_state *scene = &session->active;
    if (session->pending || session->route || session->field_attack_actor || !scene->has_movement_costs ||
        !fdps_session_field_actor_ready(session, index, FDPS_PLAYER_SIDE))
        return SDL_SetError("Cannot prepare field march for unit %u", index);
    const fdps_saved_unit *actor = &scene->snapshot.actors[index];
    if (!can_act_in_place(session, actor))
        return SDL_SetError("Cannot march from the current position of unit %u", index);
    fdps_scene_route *route = build_route(scene, actor, true);
    if (!route) return false;
    route->command_side = FDPS_PLAYER_SIDE;
    if (!approach_field_cell(scene, actor, route, goal)) {
        free_route(route);
        return false;
    }
    session->route = route;
    if (work_ns) *work_ns = route->planning_ns;
    return true;
}

/* sub_126B0 @0x126b0 以职业号（不加一）选耗费最近的敌人，sub_127C0 @0x127c0 再按格距找目标。 */
static bool pursue_field_opponent(const fdps_resume_state *scene, const fdps_saved_unit *actor,
                                  fdps_scene_route *route, bool fallback) {
    const fdps_active_snapshot *snapshot = &scene->snapshot;
    const uint8_t *costs = actor->class_id ? scene->movement_costs[actor->class_id - 1] : scene->attack_costs;
    fdps_scene_route *reach = spread_route(scene, actor->cell, costs, 100, NULL, true);
    if (!reach) return false;
    route->planning_ns += reach->spread_ns + (uint64_t)route->width * route->height * ROUTE_CLEAR_CELL_NS;
    const fdps_saved_unit *weighted = NULL, *closest = NULL;
    unsigned cost = UINT_MAX, distance = UINT_MAX;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        if ((unit->flags & FDPS_SAVED_UNIT_ABSENT) || !hostile_sides(actor->side, unit->side)) continue;
        int at = route_index(reach, unit->cell.x, unit->cell.y);
        if (at < 0) continue;
        if (reach->nodes[at].previous >= 0 && reach->nodes[at].cost < cost) {
            cost = reach->nodes[at].cost;
            weighted = unit;
        }
        unsigned steps = cell_distance(actor->cell, unit->cell);
        if (steps < distance) {
            distance = steps;
            closest = unit;
        }
    }
    free_route(reach);
    if (weighted && cell_distance(actor->cell, weighted->cell)) {
        route->field_ai_cursor = true;
        /* sub_126B0 @0x1277b 先移动镜头，返回后由 sub_119E0 计算落点和路线。 */
        const uint64_t before_route = route->planning_ns;
        if (!approach_field_cell(scene, actor, route, weighted->cell)) return false;
        route->pursuit_route_ns += route->planning_ns - before_route;
    }
    if (route->length > 1 || !fallback || !closest || !cell_distance(actor->cell, closest->cell)) return true;
    route->field_ai_cursor = true;
    /* sub_127C0 @0x1290c 在格距回退分支也先调用 sub_2DA50 移动镜头。 */
    const uint64_t before_route = route->planning_ns;
    if (!approach_field_cell(scene, actor, route, closest->cell)) return false;
    route->pursuit_route_ns += route->planning_ns - before_route;
    return true;
}

static bool unit_knows_field_spell(const fdps_saved_unit *unit) {
    for (unsigned i = 0; i < FDPS_SAVE_SPELL_BYTES; ++i)
        if (unit->learned_spells[i]) return true;
    return false;
}

/* sub_13920 @0x13920 按每个作用对象累计分数，主角伤害权重取 0x61571 的 1.5。 */
static unsigned field_spell_target_score(unsigned id, int power, const fdps_saved_unit *unit) {
    if ((id >= 14 && id <= 16) || id == 33) {
        const unsigned hp = fdps_save_unit_hp(unit), maximum = fdps_save_unit_max_hp(unit);
        const unsigned score = hp < maximum / 3 ? 8u : hp < maximum / 2 ? 3u : 0;
        return unit->bytes_27_36[13] & 1u ? score * 2 : score;
    }
    switch (id) {
    case 17: return unit_knows_field_spell(unit) && !unit->bytes_27_36[0] ? 6u : 0;
    case 18: return unit->poison_turns ? 0 : 10u;
    case 19: return unit->action_lock ? 0 : 10u;
    case 20: return unit->accuracy_boost ? 0 : 4u;
    case 24: return unit->poison_turns || unit->action_lock || unit->bytes_27_36[0] ? 6u : 0;
    default: break;
    }
    /* sub_12550 @0x12550 让地震系列忽略这些职业。 */
    const unsigned job = unit->class_id;
    if ((id == 10 || id == 11) && fdps_has_id(terrain_exempt_classes, sizeof(terrain_exempt_classes), job)) return 0;
    const unsigned score = (int16_t)fdps_save_unit_hp(unit) < power ? 24u : 8u;
    return unit->character_id ? score : score * 3 / 2;
}

/* sub_13420 @0x13420 按法术号、行、列扫描中心格，同分仅取较大的有符号威力。 */
bool fdps_session_score_field_spell(const fdps_session *session, unsigned index, fdps_field_spell_choice *choice) {
    const fdps_resume_state *scene = &session->active;
    const fdps_active_snapshot *snapshot = &scene->snapshot;
    if (!choice || index >= snapshot->header.actor_count || snapshot->header.actor_count > FDPS_SAVE_ACTOR_CAPACITY ||
        !scene->has_movement_costs) return SDL_SetError("Original spell scoring needs an active battlefield and caster");
    const fdps_saved_unit *actor = &snapshot->actors[index];
    fdps_field_spell_choice best = {0};
    if (!unit_knows_field_spell(actor) || actor->bytes_27_36[0]) {
        *choice = best;
        return true;
    }
    fdps_spell_parameters spells[FDPS_SAVE_SPELL_COUNT];
    if (!fdps_resume_read_spell_parameters(session->disc, spells)) return false;
    const int mp = (int16_t)fdps_save_unit_mp(actor);
    for (unsigned id = 0; id < FDPS_SAVE_SPELL_COUNT; ++id) {
        const fdps_spell_parameters spell = spells[id];
        if (!(actor->learned_spells[id / 8] & (1u << (id % 8))) || spell.mp_cost > mp) continue;
        const uint8_t side = actor->side == ENEMY_SIDE ? (uint8_t)!spell.side_mode : spell.side_mode;
        uint8_t units[FDPS_SAVE_ACTOR_CAPACITY], scores[FDPS_SAVE_ACTOR_CAPACITY];
        unsigned total = 0, candidates = 0;
        for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
            const fdps_saved_unit *unit = &snapshot->actors[i];
            if (!actor_on_grid(unit, &scene->detail) || !table_side_matches(side, unit->side)) continue;
            const unsigned score = field_spell_target_score(id, spell.power, unit);
            units[candidates] = (uint8_t)i;
            scores[candidates++] = (uint8_t)score;
            total += score;
        }
        if (!total || total < best.score || (total == best.score && spell.power <= best.parameters.power)) continue;

        /* 初次搜索直接用 sub_10DE0 的地形预算。只有第二次 sub_11E50 解释直线范围码。 */
        fdps_scene_route *aim = spread_route(scene, actor->cell, scene->attack_costs, spell.range, NULL, false);
        if (!aim) return false;
        for (int at = 0; at < aim->width * aim->height; ++at) {
            if (aim->nodes[at].previous < 0) continue;
            const fdps_saved_cell cell = {(uint8_t)(at % aim->width), (uint8_t)(at / aim->width)};
            fdps_scene_route *area;
            if (!build_target_reach(scene, cell, spell.area, &area)) {
                free_route(aim);
                return false;
            }
            const fdps_weapon_range range = {.maximum = spell.area};
            fdps_field_spell_choice current = {.cell = cell, .parameters = spell, .id = id};
            for (unsigned i = 0; i < candidates; ++i) {
                const fdps_saved_unit *unit = &snapshot->actors[units[i]];
                if (!in_attack_range(range, area, cell, unit->cell)) continue;
                current.targets[current.count++] = units[i];
                current.score += scores[i];
            }
            free_route(area);
            if (current.score > best.score || (current.score && current.score == best.score &&
                                               spell.power > best.parameters.power)) best = current;
        }
        free_route(aim);
    }
    *choice = best;
    return true;
}

/* sub_1A4C0 @0x1a4c0 的普通伤害分支使用 B、L、E 三段 SAF。 */
static bool spell_always_on_map(unsigned id) {
    return fdps_has_id(map_spells, sizeof(map_spells), id);
}

static bool field_spell_supported(unsigned id, unsigned area) {
    return (area <= 3 && fdps_has_id(damage_spells, sizeof(damage_spells), id)) ||
           spell_always_on_map(id);
}

/* sub_27C20 @0x28083 始终调用 sub_1A4C0；只有 sub_13C90 @0x13d89 先检查动画开关。 */
bool fdps_session_spell_on_map(const fdps_session *session) {
    const fdps_field_spell_choice *spell = fdps_session_field_spell(session);
    const fdps_saved_unit *actor = fdps_session_route_actor(session);
    return spell && actor && (spell_always_on_map(spell->id) ||
           (actor->side != FDPS_PLAYER_SIDE && session->active.snapshot.header.battle_animations != 1));
}

/* sub_27C20 @0x27dce 先计算射程，再由 sub_2B4F0 聚焦第一个可选目标。 */
bool fdps_session_begin_field_spell(fdps_session *session, unsigned id, fdps_spell_parameters spell) {
    if (!fdps_session_can_commit_wait(session) || !session->route->original_field)
        return SDL_SetError("An available original field caster is required");
    fdps_scene_route *route = session->route;
    const fdps_resume_state *scene = &session->active;
    const fdps_saved_unit *caster = &scene->snapshot.actors[route->actor_index];
    if (caster->side != FDPS_PLAYER_SIDE || caster->bytes_27_36[0] || id >= FDPS_SAVE_SPELL_COUNT ||
        !(caster->learned_spells[id / 8] & (1u << (id % 8))) ||
        fdps_save_unit_mp(caster) < spell.mp_cost ||
        (route->length > 1 && caster->character_id != 3 && caster->character_id != 7))
        return SDL_SetError("The caster cannot select original spell %u", id);
    if (!field_spell_supported(id, spell.area) || !spell.range)
        return SDL_SetError("Original spell %u uses a different battle presentation", id);
    field_damage_spell *cast = SDL_calloc(1, sizeof(*cast));
    if (!cast) return SDL_OutOfMemory();
    if (!build_target_reach(scene, route->target, spell.range, &route->attack_reach)) {
        SDL_free(cast);
        return false;
    }
    cast->choice = (fdps_field_spell_choice){.cell = route->target, .id = id, .parameters = spell};
    route->field_spell = cast;
    route->attack_weapon = (fdps_weapon_range){.maximum = spell.range};
    for (unsigned i = 0; i < scene->snapshot.header.actor_count; ++i) {
        const fdps_saved_unit *target = &scene->snapshot.actors[i];
        const fdps_saved_cell cell = i == route->actor_index ? route->target : target->cell;
        if (actor_on_grid(target, &scene->detail) && table_side_matches(spell.side_mode, target->side) &&
            in_attack_range(route->attack_weapon, route->attack_reach, route->target, cell))
            route->targets[route->target_count++] = (uint8_t)i;
    }
    route->selected_target = 0;
    return true;
}

/* sub_27C20 @0x27f1a 对选中的中心格重新搜索作用范围。 */
bool fdps_session_select_field_spell(fdps_session *session, fdps_saved_cell center) {
    if (!can_commit_route(session) || !session->route->field_spell ||
        !fdps_session_attack_reachable(session, center.x, center.y)) return false;
    fdps_scene_route *route = session->route;
    field_damage_spell *cast = route->field_spell;
    if (cast->charged || cast->choice.count) return false;
    const fdps_resume_state *scene = &session->active;
    const fdps_spell_parameters spell = cast->choice.parameters;
    fdps_scene_route *area;
    if (!build_target_reach(scene, center, spell.area, &area)) return false;
    for (unsigned i = 0; i < scene->snapshot.header.actor_count; ++i) {
        const fdps_saved_unit *unit = &scene->snapshot.actors[i];
        const fdps_saved_cell cell = i == route->actor_index ? route->target : unit->cell;
        if (actor_on_grid(unit, &scene->detail) && table_side_matches(spell.side_mode, unit->side) &&
            reachable_cell(area, cell))
            cast->choice.targets[cast->choice.count++] = (uint8_t)i;
    }
    free_route(area);
    cast->choice.cell = center;
    return cast->choice.count != 0;
}

const fdps_field_spell_choice *fdps_session_field_spell(const fdps_session *session) {
    const fdps_scene_route *route = session->route;
    return route && route->field_spell && route->field_spell->choice.count ? &route->field_spell->choice : NULL;
}

/* sub_285C0 @0x285c0 在战斗入场及起手结束后扣一次 MP。 */
bool fdps_session_charge_field_spell(fdps_session *session, uint16_t *mp) {
    if (!mp || !fdps_session_field_spell(session) || !can_commit_route(session) || !recheck_route(session))
        return SDL_SetError("Original spell needs its selected caster and targets");
    field_damage_spell *cast = session->route->field_spell;
    if (cast->charged) return SDL_SetError("Original spell MP is already charged");
    const fdps_saved_unit *caster = &session->active.snapshot.actors[session->route->actor_index];
    const unsigned current = fdps_save_unit_mp(caster), cost = cast->choice.parameters.mp_cost;
    if (current < cost || !fdps_save_unit_hp(caster) || caster->bytes_27_36[0])
        return SDL_SetError("The original caster cannot spend MP");
    const uint8_t mode = cast->choice.parameters.side_mode;
    const uint8_t target_side = caster->side == ENEMY_SIDE ? (uint8_t)!mode : mode;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (unsigned i = 0; i < cast->choice.count; ++i) {
        const unsigned target = cast->choice.targets[i];
        if (target >= snapshot->header.actor_count || (i && target <= cast->choice.targets[i - 1]))
            return SDL_SetError("The original spell target list changed");
        const fdps_saved_unit *unit = &snapshot->actors[target];
        if (!table_side_matches(target_side, unit->side) || unit->flags & FDPS_SAVED_UNIT_ABSENT || !fdps_save_unit_hp(unit) ||
            unit->class_id >= FDPS_MOVEMENT_CLASS_COUNT)
            return SDL_SetError("Unit %u cannot receive the original spell", target);
    }
    cast->mp = (uint16_t)(current - cost);
    cast->charged = true;
    *mp = cast->mp;
    return true;
}

/* sub_28320 @0x28320 在每个目标的演出开始前投命中，命中才进入 sub_28460 @0x28460。 */
bool fdps_session_roll_field_spell_hit(fdps_session *session, unsigned target, uint16_t *hp, bool *hit) {
    if (!hp || !hit || !fdps_session_field_spell(session)) return SDL_SetError("No original spell is pending");
    fdps_scene_route *route = session->route;
    field_damage_spell *cast = route->field_spell;
    if (!cast->charged || cast->resolved == cast->choice.count || target != cast->choice.targets[cast->resolved])
        return SDL_SetError("Original spell targets must resolve in their selected order");
    const fdps_saved_unit *actors = session->active.snapshot.actors;
    const fdps_saved_unit *unit = &actors[target];
    const fdps_spell_parameters spell = cast->choice.parameters;
    const uint16_t before = fdps_save_unit_hp(unit);
    uint32_t random_state = session->field_random_state;
    uint16_t damage = 0;
    if (fdps_field_random(&random_state) % 100u < spell.hit_chance) {
        const uint32_t base = spell_damage_base(&session->active, spell.power, &actors[route->actor_index], unit);
        damage = spell_damage_at_roll(base, fdps_field_random(&random_state) % 100u, before);
    }
    const uint16_t remaining = (uint16_t)(before - damage);
    /* sub_28460 @0x28460 先累加敌人的经验基值，幸存时按受损比例计入。 */
    if (damage && actors[route->actor_index].side == FDPS_PLAYER_SIDE && unit->side == ENEMY_SIDE) {
        unsigned reward;
        if (!fdps_resume_enemy_reward(session->disc, unit->icon_id, &reward)) return false;
        reward *= unit->level;
        const uint16_t max_hp = fdps_save_unit_max_hp(unit);
        if (remaining) {
            if (!max_hp) return SDL_SetError("Target unit has zero maximum HP");
            reward = reward * damage / max_hp;
        }
        cast->experience += reward;
    }
    session->field_random_state = random_state;
    *hp = cast->hp[cast->resolved++] = remaining;
    *hit = damage != 0;
    return true;
}

uint8_t fdps_session_field_spell_experience(const fdps_session *session) {
    const fdps_saved_unit *caster = fdps_session_route_actor(session);
    if (!caster || !fdps_session_field_spell(session) || caster->side != FDPS_PLAYER_SIDE ||
        caster->level >= fdps_resume_level_limit(caster->icon_id)) return 0;
    /* sub_27C20 @0x280e6 在奖励演出前按法师等级折算累计值。 */
    const unsigned divisor = caster->level + (caster->icon_id > 8 ? 30u : 0u);
    return divisor ? (uint8_t)SDL_min(99u, session->route->field_spell->experience / divisor) : 0;
}

/* sub_288F0 @0x288f0 在效果 SAF 后按目标槽位结算，再统一播放浮字。 */
bool fdps_session_resolve_map_spell(fdps_session *session, fdps_map_spell_result results[FDPS_SAVE_ACTOR_CAPACITY]) {
    if (!results || !fdps_session_spell_on_map(session)) return SDL_SetError("A field spell and result buffer are required");
    field_damage_spell *cast = session->route->field_spell;
    if (!cast->charged || cast->resolved) return SDL_SetError("Original spell is not ready to resolve");
    const unsigned id = cast->choice.id;
    /* 群体回复先核对所有目标，再依原顺序投随机数和累计经验。 */
    const bool healing = id >= 14 && id <= 16;
    if (healing) {
        if (cast->choice.parameters.power < 0) return SDL_SetError("Invalid original healing spell %u", id);
        for (unsigned i = 0; i < cast->choice.count; ++i) {
            const fdps_saved_unit *unit = &session->active.snapshot.actors[cast->choice.targets[i]];
            const unsigned maximum = fdps_save_unit_max_hp(unit);
            if (!maximum || fdps_save_unit_hp(unit) > maximum)
                return SDL_SetError("Invalid HP for healing target %u", (unsigned)cast->choice.targets[i]);
        }
    }
    for (unsigned i = 0; i < cast->choice.count; ++i) {
        const unsigned slot = cast->choice.targets[i];
        const fdps_saved_unit *unit = &session->active.snapshot.actors[slot];
        const unsigned before = fdps_save_unit_hp(unit), max_hp = fdps_save_unit_max_hp(unit);
        fdps_map_spell_result show = {0};
        cast->hp[i] = (uint16_t)before;
        if (healing) {
            const int power = cast->choice.parameters.power;
            /* sub_27070 @0x27070：浮字为投出的数值，经验只计算实际恢复量。 */
            const unsigned raw = (unsigned)(9 * power / 10) +
                                 (unsigned)power * (fdps_field_random(&session->field_random_state) % 100u) / 1000u;
            const unsigned after = SDL_min(max_hp, before + raw);
            if (unit->icon_id < 60)
                cast->experience += (after - before) * 25u * (unit->level +
                    (unit->icon_id >= 15 && unit->icon_id < 34 ? 30u : 0u)) / max_hp;
            cast->hp[i] = (uint16_t)after;
            show = (fdps_map_spell_result){raw, FDPS_MAP_SPELL_HEAL};
        } else if (id >= 17 && id <= 19) {
            const uint8_t status = id == 17 ? unit->bytes_27_36[0] : id == 18 ? unit->poison_turns : unit->action_lock;
            if (fdps_field_random(&session->field_random_state) % 100u < cast->choice.parameters.hit_chance &&
                !status && !status_spell_immune(unit)) {
                cast->status[i] = (uint8_t)(2 + fdps_field_random(&session->field_random_state) % 2u);
                cast->experience += 10u * unit->level;
            } else show.kind = FDPS_MAP_SPELL_MISS;
        } else if (id == 24) {
            if (unit->poison_turns || unit->action_lock || unit->bytes_27_36[0]) show.kind = FDPS_MAP_SPELL_CURE;
        } else if (id != 22) {
            uint16_t hp;
            bool hit;
            if (!fdps_session_roll_field_spell_hit(session, slot, &hp, &hit)) return false;
            results[i] = (fdps_map_spell_result){before - hp, hit ? FDPS_MAP_SPELL_DAMAGE : FDPS_MAP_SPELL_MISS};
            continue;
        }
        results[i] = show;
        ++cast->resolved;
    }
    return true;
}

bool fdps_session_commit_field_spell(fdps_session *session) {
    if (!fdps_session_field_spell(session) || !can_commit_route(session))
        return SDL_SetError("No original spell can be committed");
    fdps_scene_route *route = session->route;
    const field_damage_spell *cast = route->field_spell;
    if (!cast->charged || cast->resolved != cast->choice.count)
        return SDL_SetError("All original spell targets must resolve before commit");
    fdps_saved_unit *actors = session->active.snapshot.actors;
    fdps_save_set_unit_mp(&actors[route->actor_index], cast->mp);
    for (unsigned i = 0; i < cast->choice.count; ++i) {
        fdps_saved_unit *unit = &actors[cast->choice.targets[i]];
        fdps_save_set_unit_hp(unit, cast->hp[i]);
        switch (cast->choice.id) {
        case 17: if (cast->status[i]) unit->bytes_27_36[0] = cast->status[i]; break;
        case 18: if (cast->status[i]) unit->poison_turns = cast->status[i]; break;
        case 19: if (cast->status[i]) unit->action_lock = cast->status[i]; break;
        case 22: unit->flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED; break;
        case 24: unit->poison_turns = unit->action_lock = unit->bytes_27_36[0] = 0; break;
        default: break;
        }
    }
    /* sub_10010 @0x10010 在 sub_13C90 返回后标记行动，倒地阶段沿用战斗收尾。 */
    session->field_attack_actor = route->actor_index + 1;
    commit_route(session, false);
    return true;
}

typedef struct {
    fdps_item_parameters item;
    fdps_saved_cell cell;
    unsigned score, slot, count;
    uint8_t side, target;
} field_ai_item;

/* sub_13040 @0x13040 会扫描所有非零效果道具的范围，即使 sub_132B0 @0x132b0 得到零分。 */
static bool select_field_ai_item(const fdps_session *session, const fdps_saved_unit *actor,
                                 field_ai_item *choice, uint64_t *work_ns) {
    const fdps_resume_state *scene = &session->active;
    const fdps_active_snapshot *snapshot = &scene->snapshot;
    fdps_item_parameters items[FDPS_SAVED_ITEM_SLOTS];
    if (!fdps_resume_read_items(session->disc, actor, items)) return false;
    for (size_t slot = 0; slot < SDL_arraysize(items); ++slot) {
        if (actor->items[slot].flags & FDPS_SAVED_ITEM_EMPTY) break;
        fdps_item_parameters item = items[slot];
        if (!item.effect) continue;
        const bool axial = item.range >= FDPS_ATTACK_AXIAL_RANGE;
        const uint8_t side = actor->side == ENEMY_SIDE ? (uint8_t)!item.ai_side_mode : item.ai_side_mode;
        uint8_t scores[FDPS_SAVE_ACTOR_CAPACITY] = {0};
        unsigned total = 0;
        if (item.effect == FDPS_FIELD_CURE_HP || item.effect == 30) {
            for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
                const fdps_saved_unit *unit = &snapshot->actors[i];
                if ((unit->flags & FDPS_SAVED_UNIT_ABSENT) || !table_side_matches(side, unit->side)) continue;
                unsigned hp = fdps_save_unit_hp(unit), maximum = fdps_save_unit_max_hp(unit);
                unsigned score = item.effect == 30 ? (item.power >= 0 && hp <= (unsigned)item.power ? 18u : 8u) :
                                 hp <= maximum / 3u ? 8u : hp <= maximum / 2u ? 3u : 0;
                if (item.effect == FDPS_FIELD_CURE_HP && (unit->bytes_27_36[13] & 0x80u)) score *= 3;
                scores[i] = (uint8_t)score;
                total += score;
            }
        }
        const bool can_choose = total >= 6 && total > choice->score;
        if (can_choose && (axial || item.area >= FDPS_ATTACK_AXIAL_RANGE))
            return SDL_SetError("Original AI item range is unresolved for item %u", (unsigned)actor->items[slot].id);
        fdps_scene_route *aim;
        if (!build_target_reach(scene, actor->cell, axial ? 1u : item.range, &aim)) return false;
        const unsigned cells = (unsigned)(aim->width * aim->height);
        const uint64_t clear = (uint64_t)cells * ROUTE_CLEAR_CELL_NS;
        const uint64_t scan_units = snapshot->header.actor_count * ROUTE_TARGET_SLOT_NS;
        *work_ns += aim->spread_ns + clear + scan_units + (uint64_t)cells * ROUTE_LIST_CELL_NS;
        if (axial) *work_ns += (uint64_t)cells * ROUTE_MIN_RANGE_CELL_NS;
        for (int at = 0; at < aim->width * aim->height; ++at) {
            if (aim->nodes[at].previous < 0) continue;
            fdps_saved_cell center = {(uint8_t)(at % aim->width), (uint8_t)(at / aim->width)};
            if (axial) {
                if (!cell_distance(actor->cell, center)) continue;
                /* sub_13670 @0x13670 在相应方向逐格查询单位，越界格不查。 */
                const int dx = (int)center.x - actor->cell.x, dy = (int)center.y - actor->cell.y;
                const int edge = dx > 0 ? aim->width - actor->cell.x - 1 : dx < 0 ? actor->cell.x :
                                 dy > 0 ? aim->height - actor->cell.y - 1 : actor->cell.y;
                *work_ns += clear + SDL_min(edge, item.range - FDPS_ATTACK_AXIAL_RANGE) * scan_units;
                continue;
            }
            fdps_scene_route *area;
            if (!build_target_reach(scene, center, item.area, &area)) {
                free_route(aim);
                return false;
            }
            *work_ns += clear + scan_units + (area ? area->spread_ns :
                        (aim->width + aim->height) * (uint64_t)ROUTE_MIN_RANGE_CELL_NS);
            if (!can_choose) {
                free_route(area);
                continue;
            }
            unsigned score = 0, count = 0;
            uint8_t target = 0;
            for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
                const fdps_saved_unit *unit = &snapshot->actors[i];
                if ((unit->flags & FDPS_SAVED_UNIT_ABSENT) || !table_side_matches(side, unit->side) ||
                    !reachable_cell(area, unit->cell)) continue;
                target = (uint8_t)i;
                ++count;
                score += scores[i];
            }
            free_route(area);
            if (score >= 6 && score > choice->score)
                *choice = (field_ai_item){item, center, score, (unsigned)slot, count, side, target};
        }
        free_route(aim);
    }
    return true;
}

/* sub_12230 @0x12230 先按可击倒、有效伤害分级，再按预估交换分数比较。 */
static bool select_field_ai_attack(const fdps_session *session, const fdps_saved_unit *actor,
                                   fdps_scene_route *route, unsigned *grade_out) {
    fdps_weapon_range weapon;
    fdps_weapon_range_status status = fdps_resume_weapon_range(session->disc, actor, &weapon);
    if (status != FDPS_WEAPON_RANGE_OK) return status == FDPS_WEAPON_RANGE_NONE;
    route->planning_ns += route->spread_ns + (uint64_t)route->width * route->height *
                                             (ROUTE_CLEAR_CELL_NS + ROUTE_LIST_CELL_NS);
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    const fdps_combat_stats stats = fdps_save_unit_combat_stats(actor);
    int best_score = 0;
    unsigned best_grade = 0;
    uint8_t chosen = 0;
    fdps_saved_cell landing = actor->cell;
    for (int at = 0; at < route->width * route->height; ++at) {
        if (route->nodes[at].previous < 0 || (route->nodes[at].flags & ROUTE_OCCUPIED)) continue;
        fdps_saved_cell cell = {(uint8_t)(at % route->width), (uint8_t)(at / route->width)};
        uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
        const int count = collect_targets_in_range(&session->active, actor, cell, weapon, targets, NULL, route);
        if (count < 0) return false;
        for (int j = 0; j < count; ++j) {
            const fdps_saved_unit *target = &snapshot->actors[targets[j]];
            const fdps_combat_stats defense = fdps_save_unit_combat_stats(target);
            int score = (int)stats.attack - defense.defense;
            const unsigned grade = score > fdps_save_unit_hp(target) ? 18u :
                                   session->rule_options.ai_attack_high_defense || score > 2 ? 8u : 0u;
            if (!grade || grade < best_grade) continue;
            if (grade == 18) score *= 2;
            /* sub_125C0 @0x125c0 只在相邻、可行动且最小射程不超过一格时计入反击。 */
            if (!target->action_lock && cell_distance(cell, target->cell) == 1) {
                fdps_weapon_range reply;
                status = fdps_resume_weapon_range(session->disc, target, &reply);
                if (status == FDPS_WEAPON_RANGE_ERROR) return false;
                if (status == FDPS_WEAPON_RANGE_OK && reply.minimum <= 1)
                    score += (int)stats.defense - defense.attack;
            }
            if (!target->character_id) score = 3 * score / 2;
            if (grade == best_grade && score <= best_score) continue;
            best_grade = grade;
            best_score = score;
            chosen = targets[j];
            landing = cell;
        }
    }
    if (!best_grade) return true;
    if (!approach_field_cell(&session->active, actor, route, landing)) return false;
    set_targets(route, &chosen, 1);
    *grade_out = best_grade;
    return true;
}

/* sub_27180 @0x27180 从当前位置使用道具，复用 sub_262A0 的回复与消耗顺序。 */
static bool prepare_field_ai_item(const fdps_resume_state *scene, const fdps_saved_unit *actor,
                                  fdps_scene_route *route, const field_ai_item *choice) {
    const fdps_saved_item source = actor->items[choice->slot];
    if (choice->item.effect != FDPS_FIELD_CURE_HP || choice->item.power < 0 || choice->item.area || choice->count != 1)
        return SDL_SetError("Original AI item action is unresolved for item %u", (unsigned)source.id);
    if (!build_target_reach(scene, choice->cell, choice->item.area, &route->attack_reach)) return false;
    trace_route(route, actor->cell, false);
    set_targets(route, &choice->target, 1);
    route->item_slot = (uint8_t)choice->slot;
    route->item_flags = source.flags;
    route->field_cure_id = source.id;
    route->field_cure_kind = FDPS_FIELD_CURE_HP;
    route->field_cure_side = choice->side;
    route->field_cure_power = (uint16_t)choice->item.power;
    return true;
}

/* sub_12C10 @0x12c10：三者同分时结束行动。两个同分时依攻击标志或预估伤害判定。 */
static bool field_attack_beats_spell(const fdps_resume_state *scene, const fdps_saved_unit *actor,
                                     const fdps_scene_route *route, const fdps_field_spell_choice *spell) {
    if (spell->id >= 18) return (actor->bytes_27_36[13] & 0x40u) != 0;
    const fdps_saved_unit *target = &scene->snapshot.actors[route->targets[0]];
    const int damage = fdps_save_unit_combat_stats(actor).attack - fdps_save_unit_combat_stats(target).defense;
    return damage > spell->parameters.power;
}

/* sub_1A4C0 @0x1a4c0 的普通伤害分支使用 B、L、E 三段 SAF。 */
static bool prepare_field_ai_spell(const fdps_saved_unit *actor,
                                   fdps_scene_route *route, const fdps_field_spell_choice *spell) {
    if (!field_spell_supported(spell->id, spell->parameters.area))
        return SDL_SetError("Original AI spell %u uses a different battle presentation", spell->id);
    route->field_spell = SDL_calloc(1, sizeof(*route->field_spell));
    if (!route->field_spell) return SDL_OutOfMemory();
    route->field_spell->choice = *spell;
    route->target_count = 0;
    trace_route(route, actor->cell, false);
    return true;
}

/* sub_10010 @0x10010 的追击、跟随、定点移动和无行动分支。 */
bool fdps_session_begin_field_ai(fdps_session *session, unsigned index, bool priority, uint64_t *work_ns) {
    const fdps_resume_state *scene = &session->active;
    if (session->pending || session->route || session->field_attack_actor ||
        index >= scene->snapshot.header.actor_count || !scene->has_movement_costs)
        return SDL_SetError("Cannot prepare the original AI route");
    const fdps_saved_unit *actor = &scene->snapshot.actors[index];
    if (actor->side == FDPS_PLAYER_SIDE || !fdps_session_field_actor_ready(session, index, actor->side) ||
        !can_act_in_place(session, actor))
        return SDL_SetError("Original AI unit %u cannot act", index);
    unsigned mode = actor->bytes_27_36[13] & 15u;
    uint64_t item_work = 0;
    field_ai_item item = {0};
    fdps_field_spell_choice spell = {0};
    if (priority) {
        if (!fdps_session_score_field_spell(session, index, &spell) ||
            !select_field_ai_item(session, actor, &item, &item_work)) return false;
    }
    if (mode == 8 || (priority && spell.score < 6 && !item.score)) {
        if (work_ns) *work_ns = item_work;
        return true;
    }
    if (mode > 4 && mode != 7 && mode != 9) return SDL_SetError("Unresolved original AI mode %u for unit %u", mode, index);
    fdps_scene_route *route = build_route(scene, actor, true);
    if (!route) return false;
    route->command_side = actor->side;
    const fdps_saved_unit *leader = NULL;
    if (mode == 3 || mode == 9) {
        for (unsigned i = 0; i < scene->snapshot.header.actor_count; ++i) {
            const fdps_saved_unit *unit = &scene->snapshot.actors[i];
            if (!(unit->flags & FDPS_SAVED_UNIT_ABSENT) && unit->character_id == actor->bytes_27_36[14]) {
                leader = unit;
                break;
            }
        }
    }
    bool ok = true;
    if (mode == 4 || mode == 7) {
        fdps_saved_cell goal = {actor->bytes_27_36[14], actor->bytes_27_36[15]};
        ok = approach_field_cell(scene, actor, route, goal);
    } else {
        if (mode == 9 && leader) ok = approach_field_cell(scene, actor, route, leader->cell);
        if (ok && route->length == 1) {
            unsigned grade = 0;
            /* sub_12960 @0x12960 的优先评分通过后，sub_12C10 @0x12c10 在行动评分时再扫描道具。 */
            if (priority) route->planning_ns += item_work;
            ok = (priority || (fdps_session_score_field_spell(session, index, &spell) &&
                               select_field_ai_item(session, actor, &item, &item_work))) &&
                 select_field_ai_attack(session, actor, route, &grade);
            if (ok && grade >= 6 && grade == spell.score && grade == item.score) {
                trace_route(route, actor->cell, false);
                route->target_count = 0;
                route->field_ai_wait_without_rest = true;
            } else if (ok && spell.score >= 6 && spell.score >= item.score &&
                       (spell.score > grade || (spell.score == grade && !field_attack_beats_spell(scene, actor, route, &spell)))) {
                ok = prepare_field_ai_spell(actor, route, &spell);
            } else if (ok && item.score && (item.score > grade || (item.score == grade && !(actor->bytes_27_36[13] & 0x40u)))) {
                ok = prepare_field_ai_item(scene, actor, route, &item);
            }
            if (ok && !route->target_count && !route->field_ai_wait_without_rest && !route->field_spell) {
                if (mode == 3 && leader) ok = approach_field_cell(scene, actor, route, leader->cell);
                else if (mode != 2) ok = pursue_field_opponent(scene, actor, route, mode != 1);
            }
        }
    }
    if (!ok) {
        free_route(route);
        return false;
    }
    session->route = route;
    if (work_ns) *work_ns = route->planning_ns - route->pursuit_route_ns + item_work;
    return true;
}

uint64_t fdps_session_take_field_pursuit_work(fdps_session *session) {
    if (!session->route) return 0;
    const uint64_t work = session->route->pursuit_route_ns;
    session->route->pursuit_route_ns = 0;
    return work;
}

bool fdps_session_field_ai_shows_cursor(const fdps_session *session) {
    return session->route && session->route->field_ai_cursor;
}

/* sub_10010 @0x10010 的模式 7 到达指定格后把标记写为 1，尾部再加上行动位。 */
bool fdps_session_field_ai_exits(const fdps_session *session) {
    const fdps_scene_route *route = session->route;
    if (!route || route->command_side == FDPS_PLAYER_SIDE) return false;
    const uint8_t *strategy = session->active.snapshot.actors[route->actor_index].bytes_27_36 + 0x34 - 0x27;
    return (strategy[0] & 15u) == 7 && route->target.x == strategy[1] && route->target.y == strategy[2];
}

void fdps_session_finish_field_ai_exit(fdps_session *session, unsigned index) {
    session->active.snapshot.actors[index].flags = FDPS_SAVED_UNIT_ABSENT | FDPS_SAVED_UNIT_ACTED;
}

static bool choose_enemy_target(const fdps_resume_state *scene, const fdps_saved_unit *actor,
                                fdps_weapon_range weapon, fdps_enemy_action *action) {
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
    const int count = collect_targets_in_range(scene, actor, action->landing, weapon, targets, NULL, NULL);
    if (count < 0) return false;
    for (int i = 0; i < count; ++i) {
        if (!fdps_save_unit_hp(&scene->snapshot.actors[targets[i]])) continue;
        action->target = targets[i];
        break;
    }
    return true;
}

static unsigned pursuit_distance(fdps_saved_cell cell, const fdps_saved_cell *opponents, unsigned count,
                                 unsigned minimum) {
    unsigned nearest = UINT_MAX;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned distance = cell_distance(cell, opponents[i]);
        if (distance >= minimum && distance < nearest) nearest = distance;
    }
    return nearest;
}

/* 自定义追击按距离、耗费和行列顺序选格，沿用战场路线的停留限制。 */
static bool choose_pursuit_landing(const fdps_resume_state *scene, const fdps_saved_unit *actor,
                                   fdps_weapon_range weapon, fdps_saved_cell *landing) {
    if (!scene->has_movement_costs) return true;
    const fdps_active_snapshot *snapshot = &scene->snapshot;
    fdps_saved_cell opponents[FDPS_SAVE_ACTOR_CAPACITY];
    unsigned count = 0;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        if (hostile_sides(actor->side, unit->side) && actor_on_grid(unit, &scene->detail) &&
            cell_in_base_map(scene, unit->cell) && fdps_save_unit_hp(unit))
            opponents[count++] = unit->cell;
    }
    if (!count) return true;

    fdps_scene_route *route = build_route(scene, actor, false);
    if (!route) return false;
    const unsigned minimum = weapon.maximum < FDPS_ATTACK_AXIAL_RANGE ? weapon.minimum : 0;
    unsigned nearest = pursuit_distance(actor->cell, opponents, count, minimum), cheapest = 0;
    for (int at = 0; at < route->width * route->height; ++at) {
        const route_node *node = &route->nodes[at];
        if (node->previous < 0 || (node->flags & ROUTE_OCCUPIED)) continue;
        const fdps_saved_cell cell = {(uint8_t)(at % route->width), (uint8_t)(at / route->width)};
        const unsigned distance = pursuit_distance(cell, opponents, count, minimum);
        if (distance > nearest || (distance == nearest && node->cost >= cheapest)) continue;
        nearest = distance;
        cheapest = node->cost;
        *landing = cell;
    }
    free_route(route);
    return true;
}

bool fdps_session_prepare_enemy_action(const fdps_session *session, fdps_enemy_mode mode, fdps_enemy_action *action) {
    if (mode < FDPS_ENEMY_WAIT || mode > FDPS_ENEMY_PURSUE) return SDL_SetError("Invalid configured enemy mode");
    if (!action || !fdps_session_configured_round_ready(session, true))
        return SDL_SetError("The enemy phase is not ready");
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *actor = &snapshot->actors[i];
        if (actor->side != ENEMY_SIDE || (actor->flags & FDPS_SAVED_UNIT_ACTED) ||
            !can_act_in_place(session, actor)) continue;
        fdps_enemy_action next = {
            .stage = snapshot->header.stage, .turn = snapshot->header.turn, .actor = i,
            .landing = actor->cell, .target = FDPS_ACTION_WAIT
        };
        if (mode != FDPS_ENEMY_WAIT) {
            fdps_weapon_range weapon;
            const fdps_weapon_range_status status = fdps_resume_weapon_range(session->disc, actor, &weapon);
            if (status == FDPS_WEAPON_RANGE_ERROR) return false;
            if (status == FDPS_WEAPON_RANGE_OK) {
                if (!choose_enemy_target(&session->active, actor, weapon, &next)) return false;
                if (mode == FDPS_ENEMY_PURSUE && next.target == FDPS_ACTION_WAIT) {
                    if (!choose_pursuit_landing(&session->active, actor, weapon, &next.landing)) return false;
                    if ((next.landing.x != actor->cell.x || next.landing.y != actor->cell.y) &&
                        !choose_enemy_target(&session->active, actor, weapon, &next)) return false;
                }
            }
        }
        *action = next;
        return true;
    }
    return SDL_SetError("No eligible enemy action remains");
}

bool fdps_session_validate_victory(const fdps_resume_state *scene, const fdps_victory_condition *victory) {
    return victory->kind != FDPS_VICTORY_REACH || cell_in_base_map(scene, victory->cell) ||
           SDL_SetError("Victory cell (%u,%u) is outside the playable map",
                        (unsigned)victory->cell.x, (unsigned)victory->cell.y);
}

bool fdps_session_victory_reached(const fdps_session *session, const fdps_victory_condition *victory) {
    const fdps_resume_state *scene = &session->active;
    const fdps_active_snapshot *snapshot = &scene->snapshot;
    if (session->pending || session->route || !scene->detail.cells ||
        snapshot->header.actor_count > FDPS_SAVE_ACTOR_CAPACITY) return false;
    if (victory->kind == FDPS_VICTORY_TURN && snapshot->header.turn < victory->turn) return false;

    bool player_present = false;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *actor = &snapshot->actors[i];
        if (actor->flags & FDPS_SAVED_UNIT_ABSENT) continue;
        if (victory->kind == FDPS_VICTORY_CLEAR) {
            if (actor->side == ENEMY_SIDE) return false;
            player_present |= actor->side == FDPS_PLAYER_SIDE;
            continue;
        }
        if (actor->side != FDPS_PLAYER_SIDE || !cell_in_base_map(scene, actor->cell) || !fdps_save_unit_hp(actor)) continue;
        if (victory->kind == FDPS_VICTORY_TURN) return true;
        if (victory->kind == FDPS_VICTORY_REACH && (actor->flags & FDPS_SAVED_UNIT_ACTED) &&
            actor->cell.x == victory->cell.x && actor->cell.y == victory->cell.y) return true;
    }
    return player_present;
}

bool fdps_session_finish_round(fdps_session *session, unsigned stage, unsigned turn) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (!round_available(session) || snapshot->header.stage != stage || snapshot->header.turn != turn)
        return SDL_SetError("The current round cannot be advanced");
    if (!fdps_save_validate_active(snapshot)) return false;
    ++snapshot->header.turn;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        fdps_saved_unit *actor = &snapshot->actors[i];
        actor->flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
        if (!session->weapon_effects || (actor->flags & FDPS_SAVED_UNIT_ABSENT)) continue;
        const uint16_t hp = fdps_save_unit_hp(actor);
        if (!hp) continue;
        /* sub_1FA30 @0x1fa30 用 HP 上限除以 10 计算中毒伤害，再递减状态。
         * 自定义关卡在回合交接时为所有在场单位各结算一次。 */
        if (actor->poison_turns) {
            write_damage(actor, hp, fdps_save_unit_max_hp(actor) / 10);
            --actor->poison_turns;
        }
        if (actor->action_lock) --actor->action_lock;
    }
    return true;
}

uint32_t fdps_session_village_funds(const fdps_active_snapshot *party) {
    uint32_t encoded;
    SDL_memcpy(&encoded, party->header.funds_le, sizeof(encoded));
    return SDL_Swap32LE(encoded);
}

/* sub_39E70 @0x39e70：胜利脚本返回后按职业表 0x39da0 和等级扣费，余额最低为零。 */
bool fdps_session_village_revive(fdps_active_snapshot *party, uint16_t costs[FDPS_SAVE_ROSTER_CAPACITY]) {
    if (party->header.roster_count > FDPS_SAVE_ROSTER_CAPACITY) return SDL_SetError("Invalid revival roster");
    uint16_t prices[FDPS_SAVE_ROSTER_CAPACITY] = {0};
    uint32_t total = 0;
    for (unsigned i = 0; i < party->header.roster_count; ++i) {
        const fdps_saved_unit *unit = &party->roster[i];
        if (fdps_save_unit_hp(unit)) continue;
        if (unit->class_id >= SDL_arraysize(k_fdps_revival_prices) || !unit->level || !fdps_save_unit_max_hp(unit))
            return SDL_SetError("Invalid original revival record %u", i);
        prices[i] = (uint16_t)(unit->level * k_fdps_revival_prices[unit->class_id]);
        total += prices[i];
    }
    for (unsigned i = 0; i < party->header.roster_count; ++i) {
        if (!prices[i]) continue;
        fdps_saved_unit *unit = &party->roster[i];
        fdps_save_set_unit_hp(unit, fdps_save_unit_max_hp(unit));
        unit->flags = 0;
    }
    if (total) {
        const int64_t remaining = (int64_t)fdps_session_village_funds(party) - (int64_t)total;
        const uint32_t encoded = SDL_Swap32LE((uint32_t)SDL_max(0, remaining));
        SDL_memcpy(party->header.funds_le, &encoded, sizeof(encoded));
    }
    SDL_memcpy(costs, prices, sizeof(prices));
    return true;
}

/* sub_34C10 @0x34c10 从 0x3107f 的职业表选择转职 SAF。 */
const char *fdps_session_church_glow(uint8_t class_id) {
    if (class_id >= SDL_arraysize(k_fdps_church_glow_by_class)) return NULL;
    return k_fdps_church_glow_by_class[class_id] ? "MAGIC0BB.SAF" : "MAGIC0GG.SAF";
}

uint32_t fdps_session_funds(const fdps_session *session) {
    return fdps_session_village_funds(&session->active.snapshot);
}

static bool adjust_funds(fdps_session *session, int32_t delta, bool commit) {
    const int64_t result = (int64_t)fdps_session_funds(session) + delta;
    if (result < 0 || result > UINT32_MAX) return SDL_SetError("Funds change is out of range");
    if (commit) {
        const uint32_t encoded = SDL_Swap32LE((uint32_t)result);
        SDL_memcpy(session->active.snapshot.header.funds_le, &encoded, sizeof(encoded));
    }
    return true;
}

bool fdps_session_adjust_funds(fdps_session *session, int32_t delta) {
    if (!delta || session->pending || session->route || !session->active.detail.cells)
        return SDL_SetError("Cannot adjust funds without a committed scene and a nonzero amount");
    return adjust_funds(session, delta, true);
}

const fdps_saved_unit *fdps_session_preparation_actor(const fdps_session *session, unsigned index) {
    const fdps_resume_state *scene = &session->active;
    if (!scene->detail.cells || index >= scene->snapshot.header.actor_count) return NULL;
    const fdps_saved_unit *unit = &scene->snapshot.actors[index];
    return unit->side == FDPS_PLAYER_SIDE && actor_on_grid(unit, &scene->detail) && fdps_save_unit_hp(unit) ? unit : NULL;
}

bool fdps_session_shop_trade(fdps_session *session, unsigned index, unsigned id, int32_t delta, bool commit) {
    if (id >= FDPS_ITEM_COUNT || !delta || delta < -(int32_t)UINT16_MAX || delta > UINT16_MAX)
        return SDL_SetError("Invalid shop item or price");
    if (session->route || !fdps_session_can_save(session, 0) || !fdps_session_preparation_actor(session, index))
        return SDL_SetError("Select an available player unit before battle");
    if (!session->active.has_item_table) return SDL_SetError("Missing or invalid ITEM.DAT in MISC.VFS");

    fdps_saved_unit *unit = &session->active.snapshot.actors[index];
    unsigned slot;
    if (delta < 0) {
        slot = first_empty_item_slot(unit);
        if (slot >= FDPS_SAVED_ITEM_SLOTS) return SDL_SetError("The unit has no empty item slot");
    } else {
        slot = first_unequipped_item_slot(unit, id);
        if (slot >= FDPS_SAVED_ITEM_SLOTS) return SDL_SetError("The unit has no unequipped copy of this item");
    }
    if (!adjust_funds(session, delta, commit)) return false;
    if (commit) {
        if (delta < 0) unit->items[slot] = (fdps_saved_item){.id = (uint8_t)id};
        else remove_item_slot(unit, slot);
    }
    return true;
}

/* sub_33B80 @0x33b80 按 ITEM.DAT 买入并折价替换装备，sub_34000 @0x34000 卖出指定槽。 */
fdps_village_trade_result fdps_session_village_trade(const fdps_disc *disc, fdps_active_snapshot *party,
                                                     unsigned member, unsigned selection, bool sell,
                                                     bool trade_in, bool commit, int *price) {
    if (!price || member >= party->header.roster_count || member >= FDPS_SAVE_ROSTER_CAPACITY ||
        selection >= (sell ? FDPS_SAVED_ITEM_SLOTS : FDPS_ITEM_COUNT) || (sell && trade_in)) {
        SDL_SetError("Invalid village trade selection");
        return FDPS_VILLAGE_TRADE_ERROR;
    }
    fdps_saved_unit *unit = &party->roster[member];
    const unsigned space = first_empty_item_slot(unit);
    if (sell && selection >= space) {
        SDL_SetError("Cannot sell an empty item slot");
        return FDPS_VILLAGE_TRADE_ERROR;
    }
    fdps_saved_unit held = *unit;
    if (!sell) {
        for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i) held.items[i].flags = FDPS_SAVED_ITEM_EMPTY;
        held.items[0] = (fdps_saved_item){.id = (uint8_t)selection};
    }
    fdps_item_parameters items[FDPS_SAVED_ITEM_SLOTS];
    if (!fdps_resume_read_items(disc, &held, items)) return FDPS_VILLAGE_TRADE_ERROR;
    const fdps_item_parameters item = items[sell ? selection : 0];
    fdps_village_equipment equipment = {.replace_slot = FDPS_SAVED_ITEM_SLOTS};
    if (!sell && !fdps_resume_village_equipment(disc, unit, &item, &equipment))
        return FDPS_VILLAGE_TRADE_ERROR;
    if (trade_in && equipment.replace_slot == FDPS_SAVED_ITEM_SLOTS) {
        SDL_SetError("No current equipment to trade in");
        return FDPS_VILLAGE_TRADE_ERROR;
    }
    *price = sell ? item.price * 3 / 4 : (int)item.price - (trade_in ? equipment.old_price * 3 / 4 : 0);
    const uint32_t funds = fdps_session_village_funds(party);
    if (!sell && !trade_in && space == FDPS_SAVED_ITEM_SLOTS) return FDPS_VILLAGE_TRADE_FULL;
    if (!sell && *price > 0 && ((uint32_t)*price > funds || funds > INT32_MAX)) return FDPS_VILLAGE_TRADE_FUNDS;
    if (!commit) return FDPS_VILLAGE_TRADE_READY;

    fdps_saved_unit next = *unit;
    if (sell) {
        remove_item_slot(&next, selection);
    } else {
        /* sub_26070 @0x26070 清除同类装备的标志，再设置新物品的装备位。 */
        for (unsigned i = 0; i < space; ++i)
            if (equipment.replace_mask & (1u << i)) next.items[i].flags = 0;
        if (trade_in) remove_item_slot(&next, equipment.replace_slot);
        next.items[first_empty_item_slot(&next)] =
            (fdps_saved_item){.flags = equipment.eligible ? FDPS_SAVED_ITEM_EQUIPPED : 0, .id = (uint8_t)selection};
    }
    const int64_t updated_funds = (int64_t)funds + (sell ? (int64_t)*price : -(int64_t)*price);
    if (updated_funds < 0 || updated_funds > UINT32_MAX) {
        SDL_SetError("Village trade funds are out of range");
        return FDPS_VILLAGE_TRADE_ERROR;
    }
    if (!fdps_resume_refresh_combat_stats(disc, &next)) return FDPS_VILLAGE_TRADE_ERROR;
    const uint32_t balance = SDL_Swap32LE((uint32_t)updated_funds);
    SDL_memcpy(party->header.funds_le, &balance, sizeof(balance));
    *unit = next;
    return FDPS_VILLAGE_TRADE_READY;
}

/* sub_34210 @0x34210 先检查目标空间，再从来源移除并转入目标的首个空槽。 */
fdps_village_trade_result fdps_session_village_transfer(const fdps_disc *disc, fdps_active_snapshot *party,
                                                        unsigned sender, unsigned slot, unsigned recipient) {
    const unsigned count = party->header.roster_count;
    if (count > FDPS_SAVE_ROSTER_CAPACITY || sender >= count || recipient >= count ||
        slot >= first_empty_item_slot(&party->roster[sender])) {
        SDL_SetError("Invalid village transfer selection");
        return FDPS_VILLAGE_TRADE_ERROR;
    }
    fdps_saved_unit *source = &party->roster[sender], *target = &party->roster[recipient];
    const unsigned space = first_empty_item_slot(target);
    if (space == FDPS_SAVED_ITEM_SLOTS) return FDPS_VILLAGE_TRADE_FULL;
    fdps_saved_unit next = *source;
    const fdps_saved_item item = {.id = source->items[slot].id};
    remove_item_slot(&next, slot);
    if (!fdps_resume_refresh_combat_stats(disc, &next)) return FDPS_VILLAGE_TRADE_ERROR;
    if (source == target) next.items[space - 1] = item;
    else target->items[space] = item;
    *source = next;
    return FDPS_VILLAGE_TRADE_READY;
}

bool fdps_session_preparation_recover(fdps_session *session, unsigned index, fdps_recovery_service service,
                                      fdps_recovery *quote, bool commit) {
    if (!service.price || (!service.limit.hp && !service.limit.mp) || !quote)
        return SDL_SetError("Invalid recovery service");
    if (session->route || !fdps_session_can_save(session, 0) || !fdps_session_preparation_actor(session, index))
        return SDL_SetError("Select an available player unit before battle");

    fdps_saved_unit *unit = &session->active.snapshot.actors[index];
    const fdps_recovery gain = unit_recovery(unit, service.limit.hp, service.limit.mp);
    if (!gain.hp && !gain.mp) return SDL_SetError("The unit cannot recover HP or MP");
    if (commit && (gain.hp != quote->hp || gain.mp != quote->mp)) return SDL_SetError("The recovery amount changed");
    if (!adjust_funds(session, -(int32_t)service.price, commit)) return false;
    if (commit) apply_recovery(unit, gain);
    else *quote = gain;
    return true;
}

bool fdps_session_preparation_promote(fdps_session *session, unsigned index, fdps_promotion_service service,
                                      fdps_promotion_quote *quote, bool commit) {
    if (!service.min_level || service.slot >= FDPS_PROMOTION_SLOT_COUNT || !quote ||
        (service.requires_item && service.required_item >= FDPS_ITEM_COUNT))
        return SDL_SetError("Invalid promotion service");
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (snapshot->header.actor_count > FDPS_SAVE_ACTOR_CAPACITY ||
        snapshot->header.roster_count > FDPS_SAVE_ROSTER_CAPACITY || session->route ||
        !fdps_session_can_save(session, 0))
        return SDL_SetError("Select an available player unit before battle");
    const fdps_saved_unit *unit = fdps_session_preparation_actor(session, index);
    if (!unit) return SDL_SetError("Select an available player unit before battle");
    if (unit->icon_id != unit->character_id) return SDL_SetError("The unit is not in its base class");
    if (unit->level < service.min_level) return SDL_SetError("Promotion requires level %u", (unsigned)service.min_level);

    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *other = &snapshot->actors[i];
        if (i != index && other->side == FDPS_PLAYER_SIDE && other->character_id == unit->character_id)
            return SDL_SetError("Multiple battle units have the same character ID");
    }
    unsigned roster = snapshot->header.roster_count;
    for (unsigned i = 0; i < snapshot->header.roster_count; ++i) {
        const fdps_saved_unit *member = &snapshot->roster[i];
        if (member->side != FDPS_PLAYER_SIDE || member->character_id != unit->character_id) continue;
        if (roster != snapshot->header.roster_count)
            return SDL_SetError("Multiple roster entries have the same character ID");
        roster = i;
    }
    if (roster == snapshot->header.roster_count) return SDL_SetError("The unit has no matching roster entry");
    const fdps_saved_unit *member = &snapshot->roster[roster];
    if (member->class_id != unit->class_id || member->icon_id != unit->icon_id)
        return SDL_SetError("The unit and roster entry have different classes or icons");

    const unsigned item_slot = service.requires_item ? first_unequipped_item_slot(unit, service.required_item)
                                                    : FDPS_SAVED_ITEM_SLOTS;
    if (service.requires_item && item_slot == FDPS_SAVED_ITEM_SLOTS)
        return SDL_SetError("Promotion requires unequipped item %u", (unsigned)service.required_item);
    fdps_promotion_quote checked = {.actor = index, .roster = roster, .before = {*unit, *member}};
    if (!fdps_resume_project_promotion(session->disc, service.slot, checked.before, checked.after)) return false;
    if (service.requires_item) {
        remove_item_slot(&checked.after[0], item_slot);
        /* 用转职前的名册库存找副本，以免扣除本次刚卸下的装备。 */
        const unsigned member_slot = first_unequipped_item_slot(member, service.required_item);
        if (member_slot < FDPS_SAVED_ITEM_SLOTS) remove_item_slot(&checked.after[1], member_slot);
    }
    if (!commit) {
        *quote = checked;
        return true;
    }
    if (quote->actor != index || quote->roster != roster ||
        SDL_memcmp(quote->before, checked.before, sizeof(checked.before)) ||
        SDL_memcmp(quote->after, checked.after, sizeof(checked.after)))
        return SDL_SetError("The promotion quote changed");
    if (!fdps_resume_replace_actor(&session->active, session->disc, index, &checked.after[0])) return false;
    snapshot->roster[roster] = checked.after[1];
    return true;
}

bool fdps_session_unit_alive(const fdps_session *session, unsigned index, bool *alive) {
    const fdps_resume_state *scene = &session->active;
    if (session->pending || session->route || !scene->detail.cells || !scene->layers[0].tiles)
        return SDL_SetError("Unit events require a committed scene");
    if (scene->snapshot.header.actor_count > FDPS_SAVE_ACTOR_CAPACITY || index >= scene->snapshot.header.actor_count)
        return SDL_SetError("Unit index %u is outside the active snapshot", index);
    const fdps_saved_unit *unit = &scene->snapshot.actors[index];
    *alive = !(unit->flags & FDPS_SAVED_UNIT_ABSENT) && cell_in_base_map(scene, unit->cell) && fdps_save_unit_hp(unit);
    return true;
}

bool fdps_session_damage_unit(fdps_session *session, unsigned index, uint16_t damage) {
    bool alive;
    if (!damage) return SDL_SetError("Unit event damage must be positive");
    if (!fdps_session_unit_alive(session, index, &alive)) return false;
    if (!alive) return SDL_SetError("Unit %u is not alive on the battlefield", index);
    fdps_saved_unit *unit = &session->active.snapshot.actors[index];
    write_damage(unit, fdps_save_unit_hp(unit), damage);
    return true;
}

bool fdps_session_award_item(fdps_session *session, unsigned index, unsigned item, bool commit, bool *awarded) {
    bool alive;
    if (!fdps_session_unit_alive(session, index, &alive)) return false;
    fdps_saved_unit *unit = &session->active.snapshot.actors[index];
    if (unit->side != FDPS_PLAYER_SIDE)
        return SDL_SetError("Unit %u is not a player unit for an item award", index);
    if (item >= FDPS_ITEM_COUNT || !session->active.has_item_table)
        return SDL_SetError("Item award requires a valid ITEM.DAT entry (item %u)", item);
    const unsigned slot = first_empty_item_slot(unit);
    *awarded = alive && slot < FDPS_SAVED_ITEM_SLOTS;
    if (*awarded && commit) unit->items[slot] = (fdps_saved_item){.id = (uint8_t)item};
    return true;
}

/* sub_25CC0 @0x25cc0 前移余下物品，再由 sub_25D20 @0x25d20 填入末槽。 */
bool fdps_session_replace_field_loot(fdps_session *session, unsigned actor, unsigned slot, unsigned item) {
    if (!session->field_attack_actor || session->pending || session->route ||
        actor >= session->active.snapshot.header.actor_count || slot >= FDPS_SAVED_ITEM_SLOTS ||
        item >= FDPS_ITEM_COUNT || !session->active.has_item_table)
        return SDL_SetError("Invalid field item replacement");
    fdps_saved_unit *unit = &session->active.snapshot.actors[actor];
    if (unit->side != FDPS_PLAYER_SIDE || (unit->flags & FDPS_SAVED_UNIT_ABSENT) ||
        first_empty_item_slot(unit) != FDPS_SAVED_ITEM_SLOTS)
        return SDL_SetError("Field loot replacement needs a present player with a full inventory");
    const unsigned last = FDPS_SAVED_ITEM_SLOTS - 1;
    fdps_saved_unit next = *unit;
    const bool dropped_equipped = (next.items[slot].flags & FDPS_SAVED_ITEM_EQUIPPED) != 0;
    SDL_memmove(next.items + slot, next.items + slot + 1, (last - slot) * sizeof(*next.items));
    next.items[last] = (fdps_saved_item){.id = (uint8_t)item};
    if (dropped_equipped && !fdps_resume_refresh_combat_stats(session->disc, &next)) return false;
    *unit = next;
    return true;
}

fdps_grid_view fdps_session_grid_view_at(const fdps_session *session, fdps_saved_cell cursor,
                                       unsigned columns, unsigned rows) {
    const fdps_resume_detail *grid = &session->active.detail;
    if (!grid->cells || !columns || !rows) return (fdps_grid_view){0};
    unsigned width = SDL_min(columns, grid->width), height = SDL_min(rows, grid->height);
    unsigned x = cursor.x > width / 2 ? cursor.x - width / 2 : 0;
    unsigned y = cursor.y > height / 2 ? cursor.y - height / 2 : 0;
    return (fdps_grid_view){SDL_min(x, grid->width - width), SDL_min(y, grid->height - height), width, height};
}

fdps_grid_view fdps_session_grid_view(const fdps_session *session, unsigned columns, unsigned rows) {
    return fdps_session_grid_view_at(session, fdps_session_cursor(session), columns, rows);
}

bool fdps_session_has_acted_unit(const fdps_session *session) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        unsigned flags = snapshot->actors[i].flags;
        if ((flags & (FDPS_SAVED_UNIT_ABSENT | FDPS_SAVED_UNIT_ACTED)) == FDPS_SAVED_UNIT_ACTED) return true;
    }
    return false;
}

bool fdps_session_can_save(const fdps_session *session, unsigned entry) {
    if (session->pending || session->field_attack_actor || (session->route && session->route->field_recovery_target) ||
        entry > FDPS_SAVE_MANUAL_SLOTS) return false;
    return entry ? session->loaded_slot != 0 : session->active.detail.cells && !fdps_session_has_acted_unit(session);
}

fd2_replace_result fdps_session_save(const fdps_session *session, const char *path, unsigned entry) {
    if (!fdps_session_can_save(session, entry)) {
        if (!entry && !session->pending && fdps_session_has_acted_unit(session))
            SDL_SetError("A present unit has already acted");
        else SDL_SetError("No committed snapshot is available for this save entry");
        return FD2_REPLACE_FAILED;
    }
    const fdps_disc *disc = session->disc;
    const char *read_only[] = {disc->roots[1], disc->roots[2],
                              fdps_disc_directory(disc, 1), fdps_disc_directory(disc, 2)};
    const fd2_output_policy policy = fd_game_output_policy(&fdps_game_profile, disc->roots[0],
                                                           read_only, SDL_arraysize(read_only));
    return entry ? fdps_save_update_manual(path, entry, &session->manual, &policy)
                 : fdps_save_update_active(path, &session->active.snapshot, &policy);
}
