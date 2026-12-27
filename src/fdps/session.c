/* 读档与内存快照交接共用 resume 的换盘提交，场景及存档归会话管理。
 * 路线预览读取 sub_119E0 @0x119e0 的职业和移动力字段。
 * 地形类别取 sub_2BA00 @0x2ba00 写出的 ATTR +2，见 sub_10DE0 @0x10de0。
 * sub_10B90 @0x10b90 区分阵营，sub_10C30 @0x10c30 标记对方格及控制区。
 * sub_118F0 @0x118f0 从停留目标排除同阵营占用格。
 * sub_2BAE0 @0x2bae0 检查单位命令资格，sub_119B0 @0x119b0 设置行动位。
 * sub_11E50 @0x11e50 按耗费和阵营枚举目标，sub_27C20 @0x27c20 从落点搜索并从所选格再搜索。
 * 0x1e5fd 递增回合号，sub_2DB50 @0x2db50 清除活动记录的行动位。
 * 资金字段见 sub_33B80 @0x33b80 读写活动快照头部 +0x0a。
 * 物品槽复核依据 sub_25240 @0x25240，移除槽位的数据布局依据 sub_25CC0 @0x25cc0。
 * sub_29080 @0x29080 按职业或图标判断异常免疫。
 * 生命值和离场字段见关卡 17 的 sub_1C2E0 @0x1c2e0 攻击前后单位转储。 */
#include "session.h"
#include "map.h"
#include "field_rng.h"
#include "le_io.h"
#include "opening.h"
#include "profile.h"
#include "fdps_village.inc"
#include "fdps_battle.inc"
#include "static_ids.h"
#include "common/static_flow.h"
#include "campaign_flows.inc"
#include "field_turn_flows.inc"
#include "field_item_flows.inc"
#include <SDL3/SDL.h>
#include <inttypes.h>
#include <limits.h>
#include <string.h>

enum { ROUTE_UNVISITED = -1 };
enum { ROUTE_OCCUPIED = 1, ROUTE_BLOCKED = 2, ROUTE_CONTROLLED = 4 };
enum { ENEMY_SIDE = 0 };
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
    uint8_t status[FDPS_SAVE_ACTOR_CAPACITY][3];
    unsigned resolved, experience;
    const fd2_static_flow *intro_flow;
    int intro_pc;
    const fd2_static_flow *effect_flow;
    int effect_pc;
    fdps_saved_cell destination;
    bool has_destination;
    bool effect_started;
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
    field_damage_spell *field_spell;
    field_physical_attack *field_attack;
    uint8_t item_slot, item_flags, item_id;
    uint8_t field_cure_kind, field_cure_side, field_item_area;
    const fd2_static_flow *item_flow;
    int item_pc;
    uint8_t quake_draws;
    fdps_saved_cell field_item_center, field_item_ray_end;
    bool field_item_aimed;
    uint8_t field_recovery_target; /* 已回复的目标槽加一。 */
    uint16_t field_cure_power;
    bool field_ai_wait_without_rest;
    bool field_ai_followup;
    fdps_field_story revival_flow;
    fdps_field_revival revival;
    unsigned next_revival_slot;
    uint8_t chest; /* 策略 5 的本次落点宝箱编号加一，取消路线时一起释放。 */
    bool field_giving, field_gave_item;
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

static void release_route(fdps_session *session) {
    free_route(session->route);
    session->route = NULL;
}

/* 道具和地图法术可能先改写单位，再结束行动。期间不能撤销或保存半次效果。 */
static bool effect_in_progress(const fdps_scene_route *route) {
    return route->field_recovery_target || route->item_flow || (route->field_spell && route->field_spell->effect_started);
}

/* sub_15D00 @0x16071 转交后仍能换目标，退出菜单时必须在原定落点结束行动。 */
static bool route_locked(const fdps_scene_route *route) {
    return route && (route->field_gave_item || effect_in_progress(route));
}

void fdps_session_cancel_route(fdps_session *session) {
    if (!route_locked(session->route)) release_route(session);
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

fdps_disc_result fdps_session_commit(fdps_session *session, int (*release)(void *), void *userdata) {
    const unsigned entry = session->pending_slot;
    fdps_disc_result result = entry
        ? fdps_resume_commit_manual(&session->pending, &session->manual, release, userdata)
        : fdps_resume_commit(&session->pending, &session->active, release, userdata);
    if (result != FDPS_DISC_OK) return result;
    if (entry) fdps_resume_close(&session->active);
    release_route(session);
    session->field_attack_actor = 0;
    session->field_ai_after_spell = false;
    session->field_ai_after_item = false;
    session->field_victory = false;
    session->field_event_defeat = false;
    session->victory_retreat_started = false;
    session->victory_dialogue = (fdps_field_story){0};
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
    release_route(session);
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

static bool cell_in_base_map(const fdps_resume_state *scene, fdps_saved_cell cell) {
    const fdps_resume_layer *base = &scene->layers[0];
    return base->tiles && cell.x < base->width && cell.y < base->height &&
           cell.x < scene->detail.width && cell.y < scene->detail.height;
}

bool fdps_session_move_cursor(fdps_session *session, int dx, int dy) {
    const fdps_resume_detail *grid = &session->active.detail;
    const fdps_saved_cell cursor = fdps_session_cursor(session);
    int64_t x = (int64_t)cursor.x + dx, y = (int64_t)cursor.y + dy;
    if (session->pending || fdps_session_target_count(session) || route_locked(session->route) ||
        (session->route && (session->route->field_cure_kind || session->route->field_spell)) || !grid->cells ||
        x < 0 || y < 0 || x > UINT8_MAX || y > UINT8_MAX ||
        x >= grid->width || y >= grid->height) return false;
    const fdps_saved_cell cell = {(uint8_t)x, (uint8_t)y};
    if (session->route) trace_route(session->route, cell, false);
    else session->active.snapshot.header.cursor = cell;
    return true;
}

/* sub_2BAE0 @0x2bae0 和 sub_2B4F0 @0x2b4f0 将玩家光标限制在底图范围内。 */
bool fdps_session_move_field_cursor(fdps_session *session, int dx, int dy) {
    const fdps_resume_layer *base = &session->active.layers[0];
    const fdps_saved_cell cursor = fdps_session_cursor(session);
    const int64_t x = (int64_t)cursor.x + dx, y = (int64_t)cursor.y + dy;
    if (!base->tiles || x < 0 || y < 0 || x >= base->width || y >= base->height) return false;
    return fdps_session_move_cursor(session, dx, dy);
}

/* 记录坐标见 sub_2DAA0（LE VA 0x2daa0）。sub_14EA0（0x14ea0）以标志最低位排除离场记录。 */
static bool actor_on_grid(const fdps_saved_unit *actor, const fdps_resume_detail *grid) {
    return !(actor->flags & FDPS_SAVED_UNIT_ABSENT) && actor->cell.x < grid->width && actor->cell.y < grid->height;
}

const fdps_saved_unit *fdps_session_actor_at(const fdps_session *session, unsigned x, unsigned y) {
    return fdps_resume_actor_at(&session->active, x, y);
}

static unsigned cell_distance(fdps_saved_cell from, fdps_saved_cell to) {
    return (unsigned)(SDL_abs((int)from.x - to.x) + SDL_abs((int)from.y - to.y));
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
        /* sub_10DE0 @0x10de0 按北、东、南、西入队。异耗费地形上，顺序决定同格降耗重入队的次数。 */
        for (unsigned i = 0; i < SDL_arraysize(route_dx); ++i) {
            const unsigned d = original_field ? (i + 3u) % SDL_arraysize(route_dx) : i;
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
    if (session->pending || !route || route->revival_flow.flow || !route->length || snapshot->header.actor_count > FDPS_SAVE_ACTOR_CAPACITY ||
        route->actor_index >= snapshot->header.actor_count)
        return false;
    const fdps_saved_cell start = route->cells[route->length - 1];
    const fdps_saved_unit *actor = &snapshot->actors[route->actor_index];
    const fdps_resume_layer *base = &scene->layers[0];
    /* sub_288F0 @0x28b9c 可将队友传送到施法者刚离开的格子。施法者的存档
     * 坐标要等 commit_route 才改变，按路线持有的槽位复核，不能在原格重新选人。 */
    if (!actor_on_grid(actor, &scene->detail) || actor->cell.x != start.x || actor->cell.y != start.y ||
        actor->side != route->command_side ||
        (actor->flags & FDPS_SAVED_UNIT_ACTED) || actor->action_lock ||
        !base->tiles || start.x >= base->width || start.y >= base->height) return false;
    return route->length == 1 || (route->budget != UINT_MAX && scene->has_movement_costs &&
                                  actor->class_id < FDPS_MOVEMENT_CLASS_COUNT);
}

bool fdps_session_can_commit_wait(const fdps_session *session) {
    return !fdps_session_target_count(session) && !(session->route && (session->route->field_spell || session->route->field_cure_kind)) &&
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
    release_route(session);
}

/* sub_120D0 @0x120d0 在满血、中毒或行动受限时跳过回血演出。 */
static bool field_wait_recovers(const fdps_session *session, const fdps_saved_unit *actor) {
    const fdps_scene_route *route = session->route;
    return !session->rule_options.disable_rest_healing && route->length == 1 && !route->field_ai_wait_without_rest &&
           fdps_save_unit_hp(actor) != fdps_save_unit_max_hp(actor) && !actor->poison_turns && !actor->action_lock;
}

bool fdps_session_field_wait_recovers(const fdps_session *session) {
    return fdps_session_can_commit_wait(session) &&
           field_wait_recovers(session, &session->active.snapshot.actors[session->route->actor_index]);
}

static void restore_field_wait_hp(fdps_saved_unit *actor) {
    /* sub_120D0 @0x120d0 以 MOVSX 读 HP 和上限。0x121f4 用 IDIV，0x121ff
     * 按有符号大小封顶。即使当前 HP 已超过上限也会执行。 */
    const int hp = (int16_t)fdps_save_unit_hp(actor), maximum = (int16_t)fdps_save_unit_max_hp(actor);
    fdps_save_set_unit_hp(actor, (uint16_t)SDL_min(maximum, hp + maximum / 5));
}

static bool field_chest_at(const fdps_session *session, const fdps_saved_unit *unit, fdps_saved_cell cell,
                           fdps_field_chest *chest);

/* sub_15D00 @0x15d00 和 sub_10010 @0x10010 在原地待机时调用 sub_120D0 @0x120d0 回血。 */
static bool commit_field_wait(fdps_session *session, bool *restored_hp, unsigned *chest_actor) {
    *restored_hp = false;
    if (!fdps_session_can_commit_wait(session)) return SDL_SetError("This route cannot be committed");
    fdps_saved_unit *actor = &session->active.snapshot.actors[session->route->actor_index];
    const bool rest = field_wait_recovers(session, actor);
    if (!recheck_route(session)) return false;
    fdps_field_chest chest;
    const bool opening_chest = chest_actor && field_chest_at(session, actor, session->route->target, &chest);
    if (chest_actor) *chest_actor = opening_chest ? session->route->actor_index + 1u : 0;
    commit_route(session, !opening_chest && !fdps_session_field_ai_exits(session));
    if (rest) restore_field_wait_hp(actor);
    *restored_hp = rest;
    return true;
}

bool fdps_session_commit_field_wait(fdps_session *session, bool *restored_hp) {
    return commit_field_wait(session, restored_hp, NULL);
}

bool fdps_session_commit_player_field_wait(fdps_session *session, bool *restored_hp, unsigned *chest_actor) {
    return commit_field_wait(session, restored_hp, chest_actor);
}

static unsigned first_empty_item_slot(const fdps_saved_unit *unit) {
    unsigned slot = 0;
    while (fdps_save_item_occupied(unit, slot)) ++slot;
    return slot;
}

static void set_targets(fdps_scene_route *route, const uint8_t *targets, uint8_t count) {
    SDL_memcpy(route->targets, targets, count);
    route->target_count = count;
    route->selected_target = 0;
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
    if (!route || !route->original_field || (!route->target_count && !route->field_spell && !route->field_cure_kind) ||
        x > UINT8_MAX || y > UINT8_MAX) return false;
    const fdps_saved_cell cell = {(uint8_t)x, (uint8_t)y};
    if (fdps_session_spell_needs_destination(session)) return false;
    return cell_in_base_map(&session->active, cell) &&
           in_attack_range(route->attack_weapon, route->attack_reach, route->target, cell);
}

static bool target_side_matches(uint8_t caster, uint8_t target, bool friendly) {
    return friendly ? caster == target : hostile_sides(caster, target);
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

/* sub_252B0 @0x252b0 用 sub_11E50 的模式 3，从预定落点按原单位槽序选择相邻队员。 */
static unsigned field_give_targets(const fdps_session *session, uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY],
                                   fdps_scene_route **reach) {
    const fdps_scene_route *route = session->route;
    if (!fdps_session_can_commit_wait(session) || !route->original_field ||
        !build_target_reach(&session->active, route->target, 1, reach)) return 0;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    unsigned count = 0;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        if (unit->side == FDPS_PLAYER_SIDE && !(unit->flags & FDPS_SAVED_UNIT_ABSENT) &&
            in_attack_range((fdps_weapon_range){.minimum = 1, .maximum = 1}, *reach, route->target, target_position(session, i)))
            targets[count++] = (uint8_t)i;
    }
    return count;
}

bool fdps_session_field_can_give(const fdps_session *session) {
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_scene_route *reach = NULL;
    const unsigned count = field_give_targets(session, targets, &reach);
    free_route(reach);
    return count != 0;
}

bool fdps_session_begin_field_give(fdps_session *session, unsigned slot) {
    const fdps_saved_unit *actor = fdps_session_route_actor(session);
    if (!actor || !fdps_save_item_occupied(actor, slot)) return SDL_SetError("Select an occupied item to give");
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_scene_route *reach = NULL;
    const unsigned count = field_give_targets(session, targets, &reach);
    if (!count) {
        free_route(reach);
        return SDL_SetError("No adjacent recipient for the selected item");
    }
    fdps_scene_route *route = session->route;
    set_targets(route, targets, (uint8_t)count);
    route->attack_reach = reach;
    route->attack_weapon = (fdps_weapon_range){.minimum = 1, .maximum = 1};
    route->item_slot = (uint8_t)slot;
    route->item_flags = actor->items[slot].flags;
    route->item_id = actor->items[slot].id;
    route->field_giving = true;
    return true;
}

const fdps_saved_unit *fdps_session_field_give_recipient(const fdps_session *session, bool *full) {
    const fdps_scene_route *route = session->route;
    if (!can_commit_route(session) || !route->field_giving || !route->target_count) return NULL;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    const unsigned target = route->targets[route->selected_target];
    const fdps_saved_item item = snapshot->actors[route->actor_index].items[route->item_slot];
    if (target >= snapshot->header.actor_count || item.id != route->item_id || item.flags != route->item_flags) return NULL;
    const fdps_saved_unit *recipient = &snapshot->actors[target];
    if (recipient->side != FDPS_PLAYER_SIDE || (recipient->flags & FDPS_SAVED_UNIT_ABSENT) ||
        !in_attack_range(route->attack_weapon, route->attack_reach, route->target, recipient->cell)) return NULL;
    *full = first_empty_item_slot(recipient) == FDPS_SAVED_ITEM_SLOTS;
    return recipient;
}

/* sub_252B0 先在两份背包中完成移除与追加。满栏时双方都刷新属性，收到的物品标志为零。 */
bool fdps_session_commit_field_give(fdps_session *session, int exchange_slot) {
    bool full;
    const fdps_saved_unit *recipient = fdps_session_field_give_recipient(session, &full);
    if (!recipient || (full ? exchange_slot < 0 || exchange_slot >= FDPS_SAVED_ITEM_SLOTS : exchange_slot != -1) ||
        !recheck_route(session))
        return SDL_SetError("Invalid field recipient or exchange slot");
    fdps_scene_route *route = session->route;
    fdps_saved_unit *actors = session->active.snapshot.actors;
    fdps_saved_unit next[2] = {actors[route->actor_index], *recipient};
    fdps_save_remove_item(&next[0], route->item_slot);
    if (full) {
        next[0].items[first_empty_item_slot(&next[0])] = (fdps_saved_item){.id = recipient->items[exchange_slot].id};
        fdps_save_remove_item(&next[1], (unsigned)exchange_slot);
    }
    next[1].items[first_empty_item_slot(&next[1])] = (fdps_saved_item){.id = route->item_id};
    if (!fdps_resume_refresh_combat_stats_batch(session->disc, next, full ? 2 : 1)) return false;
    actors[route->actor_index] = next[0];
    actors[route->targets[route->selected_target]] = next[1];
    fdps_session_cancel_targets(session);
    route->field_gave_item = true;
    return true;
}

bool fdps_session_field_gave_item(const fdps_session *session) {
    return session->route && session->route->field_gave_item;
}

/* sub_15D00 @0x16071 记住转交成功，退出单位菜单时由 sub_15470 @0x157ea 落实行动。 */
bool fdps_session_finish_field_give(fdps_session *session) {
    if (!fdps_session_field_gave_item(session) || !fdps_session_can_commit_wait(session) || !recheck_route(session))
        return SDL_SetError("No completed field transfer to finish");
    commit_route(session, true);
    return true;
}

/* sub_252B0 @0x25982：确认时 sub_25CC0 移除所选槽；确认和取消都经 sub_24D70 刷新属性。 */
bool fdps_session_discard_field_item(fdps_session *session, int slot) {
    if (!fdps_session_can_commit_wait(session) || !session->route->original_field)
        return SDL_SetError("Select a field unit and landing cell");
    fdps_saved_unit *actor = &session->active.snapshot.actors[session->route->actor_index];
    if (slot != -1 && !fdps_save_item_occupied(actor, (unsigned)slot))
        return SDL_SetError("Invalid field discard slot %d", slot);
    fdps_saved_unit next = *actor;
    if (slot >= 0) fdps_save_remove_item(&next, (unsigned)slot);
    if (!fdps_resume_refresh_combat_stats(session->disc, &next)) return false;
    *actor = next;
    return true;
}

/* sub_252B0 @0x2595f 打开装备清单，换装后保留本次落点与单位行动资格。 */
bool fdps_session_equip_field_item(fdps_session *session, unsigned slot, bool *equipped) {
    *equipped = false;
    if (!fdps_session_can_commit_wait(session) || !session->route->original_field)
        return SDL_SetError("Select a field unit and landing cell");
    return fdps_resume_equip_item(session->disc, &session->active.snapshot.actors[session->route->actor_index], slot, equipped);
}

/* sub_11E50 @0x11e50 从可达格中按单位槽序选出符合阵营的在场目标。 */
static uint8_t field_item_targets(const fdps_session *session, const fdps_scene_route *reach,
                                  fdps_saved_cell origin, uint8_t range, uint8_t side,
                                  uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY]) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    uint8_t count = 0;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        if (!(unit->flags & FDPS_SAVED_UNIT_ABSENT) && table_side_matches(side, unit->side) &&
            in_attack_range((fdps_weapon_range){.maximum = range}, reach, origin, target_position(session, i)))
            targets[count++] = (uint8_t)i;
    }
    return count;
}

/* sub_252B0 @0x252b0 从落点绘制道具射程。 */
bool fdps_session_begin_field_cure(fdps_session *session, unsigned slot) {
    const fdps_saved_unit *actor = fdps_session_route_actor(session);
    if (!actor || !fdps_session_can_commit_wait(session) || !session->route->original_field ||
        !fdps_save_item_occupied(actor, slot))
        return SDL_SetError("Select an occupied item slot and valid landing cell");
    fdps_item_parameters item;
    if (!fdps_resume_read_item(session->disc, actor->items[slot].id, &item)) return false;
    const bool reusable = item.effect == FDPS_FIELD_REUSABLE_HP;
    const bool recovery = item.effect == FDPS_FIELD_CURE_HP || item.effect == FDPS_FIELD_CURE_MP || reusable;
    const bool no_effect = fdps_field_item_without_effect(item.effect);
    /* sub_2B4F0 @0x2b798：模式 4 接受射程内的任意格，模式 5 不派发确认。 */
    const bool quake = item.effect == FDPS_FIELD_REUSABLE_QUAKE && item.side_mode == 4;
    const bool view_only = item.effect == 9 && item.side_mode == 5;
    const bool damage = fdps_field_damage_item(item.effect) && item.side_mode == SPELL_SIDE_ENEMY;
    const bool axial = item.range >= FDPS_ATTACK_AXIAL_RANGE;
    const bool ray = damage && !item.area && (item.effect == FDPS_FIELD_REUSABLE_DAMAGE_1 || item.effect == FDPS_FIELD_RAY_DAMAGE);
    if ((!recovery && !no_effect && !quake && !view_only && !damage && !fdps_field_story_item(item.effect) && !fdps_field_item_boost((fdps_field_cure_kind)item.effect) &&
         item.effect != FDPS_FIELD_CURE_POISON && item.effect != FDPS_FIELD_CURE_LOCK) ||
        item.area > (reusable || quake || damage ? 2u : no_effect || view_only ? 1u : 0u) ||
        (axial && !ray) || (!axial && item.effect == FDPS_FIELD_RAY_DAMAGE) || (item.side_mode > SPELL_SIDE_PLAYER && !quake && !view_only))
        return SDL_SetError("Original field effect %u is unresolved for item %u", item.effect, actor->items[slot].id);
    if ((recovery || damage) && item.power < 0)
        return SDL_SetError("Invalid power for field item %u", actor->items[slot].id);

    fdps_scene_route *route = session->route, *reach;
    if (!build_target_reach(&session->active, route->target, item.range, &reach)) return false;
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
    const uint8_t count = field_item_targets(session, reach, route->target, item.range, item.side_mode, targets);
    set_targets(route, targets, count);
    route->attack_reach = reach;
    route->attack_weapon = (fdps_weapon_range){.maximum = item.range};
    route->item_slot = (uint8_t)slot;
    route->item_flags = actor->items[slot].flags;
    route->field_cure_kind = item.effect;
    route->field_cure_side = item.side_mode;
    route->field_item_area = item.area;
    route->field_item_aimed = false;
    route->item_id = actor->items[slot].id;
    if (recovery || damage) route->field_cure_power = (uint16_t)item.power;
    return true;
}

/* sub_13670 @0x13670 从施法或用道具的落点逐格扫描，准星只决定方向。 */
static unsigned field_ray_targets(const fdps_session *session, fdps_saved_cell center,
                                  uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY]) {
    if (!fdps_session_target_cell(session, center.x, center.y)) return 0;
    const fdps_scene_route *route = session->route;
    const fdps_saved_cell origin = route->target;
    const fdps_saved_cell adjacent = {origin.x + (center.x > origin.x) - (center.x < origin.x),
                                     origin.y + (center.y > origin.y) - (center.y < origin.y)};
    return fdps_resume_ray_targets(&session->active, origin, adjacent,
                                   route->attack_weapon.maximum - FDPS_ATTACK_AXIAL_RANGE, true, targets);
}

/* sub_252B0 @0x255ce 从确认的目标格重算作用区。 */
bool fdps_session_select_field_item(fdps_session *session, fdps_saved_cell center) {
    if (!can_commit_route(session)) return false;
    fdps_scene_route *route = session->route;
    if (route->field_cure_side == 5) return false;
    if (route->field_cure_kind == FDPS_FIELD_REUSABLE_QUAKE) {
        if (route->field_item_aimed || route->target_count || !fdps_session_attack_reachable(session, center.x, center.y) ||
            !recheck_route(session)) return false;
        const fd2_static_flow *flow = fd2_static_flow_find(k_field_item_flows, FD2_FIELD_ITEM_FLOW_COUNT, "quake.10");
        if (!flow) return SDL_SetError("Missing original earthquake item flow");
        route->item_flow = flow;
        route->item_pc = flow->entry;
        route->quake_draws = 0;
        route->field_item_center = center;
        route->field_item_aimed = true;
        return true;
    }
    const bool damage = fdps_field_damage_item(route->field_cure_kind);
    if (!damage && route->field_cure_kind != FDPS_FIELD_REUSABLE_HP) return fdps_session_select_target(session, center.x, center.y);
    if (route->field_item_aimed || !fdps_session_attack_reachable(session, center.x, center.y)) return false;
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
    uint8_t count;
    if (route->attack_weapon.maximum >= FDPS_ATTACK_AXIAL_RANGE) {
        count = (uint8_t)field_ray_targets(session, center, targets);
    } else {
        fdps_scene_route *area;
        if (!build_target_reach(&session->active, center, route->field_item_area, &area)) return false;
        count = field_item_targets(session, area, center, route->field_item_area, route->field_cure_side, targets);
        free_route(area);
    }
    if (!count) return false;
    if (damage) {
        char key[16];
        SDL_snprintf(key, sizeof(key), "damage.%u", (unsigned)route->field_cure_kind);
        route->item_flow = fd2_static_flow_find(k_field_item_flows, FD2_FIELD_ITEM_FLOW_COUNT, key);
        if (!route->item_flow) return SDL_SetError("Missing original field item flow %s", key);
        route->item_pc = route->item_flow->entry;
        route->quake_draws = 0;
    }
    set_targets(route, targets, count);
    route->field_item_center = center;
    route->field_item_aimed = true;
    return true;
}

bool fdps_session_field_cure(const fdps_session *session, fdps_field_cure *cure) {
    if (!can_commit_route(session)) return false;
    const fdps_scene_route *route = session->route;
    if (route->field_cure_kind == FDPS_FIELD_REUSABLE_QUAKE) {
        if (!route->field_item_aimed || !route->item_flow) return false;
        const fdps_saved_item source = session->active.snapshot.actors[route->actor_index].items[route->item_slot];
        if (source.id != route->item_id || source.flags != route->item_flags) return false;
        *cure = (fdps_field_cure){.cell = route->field_item_center, .slot = route->item_slot, .id = source.id,
                                 .kind = FDPS_FIELD_REUSABLE_QUAKE};
        return true;
    }
    if (!route->field_cure_kind || fdps_field_item_without_effect(route->field_cure_kind) || !route->target_count) return false;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    const fdps_saved_item source = snapshot->actors[route->actor_index].items[route->item_slot];
    const unsigned target = route->targets[route->selected_target];
    if (target >= snapshot->header.actor_count) return false;
    const fdps_field_cure_kind kind = (fdps_field_cure_kind)route->field_cure_kind;
    const bool consumed = (kind == FDPS_FIELD_CURE_MP || fdps_field_item_boost(kind) || fdps_field_story_item(kind)) &&
                          route->field_recovery_target == target + 1u;
    if (!consumed && (source.flags != route->item_flags || source.id != route->item_id)) return false;
    const fdps_saved_unit *unit = &snapshot->actors[target];
    const bool area = kind == FDPS_FIELD_REUSABLE_HP || fdps_field_damage_item(kind);
    if (area && !route->field_item_aimed) return false;
    const fdps_saved_cell cell = area ? route->field_item_center : target_position(session, target);
    if ((unit->flags & FDPS_SAVED_UNIT_ABSENT) || !table_side_matches(route->field_cure_side, unit->side) ||
        !in_attack_range((fdps_weapon_range){.maximum = route->attack_weapon.maximum}, route->attack_reach, route->target, cell)) return false;
    *cure = (fdps_field_cure){.cell = cell, .ray_end = route->field_item_ray_end,
                             .target = target, .slot = route->item_slot, .id = route->item_id, .kind = kind,
                             .missed = kind == FDPS_FIELD_CURE_MP && !fdps_save_unit_max_mp(unit),
                             .had_status = (kind == FDPS_FIELD_CURE_POISON && unit->poison_turns) ||
                                           (kind == FDPS_FIELD_CURE_LOCK && unit->action_lock)};
    cure->count = area ? route->target_count : 1;
    if (area) SDL_memcpy(cure->targets, route->targets, cure->count);
    else cure->targets[0] = (uint8_t)target;
    return true;
}

/* sub_1C2E0 @0x1c2e0 在 AI 射线闪白前只写使用者的朝向字节。 */
bool fdps_session_face_field_item_ray(fdps_session *session) {
    fdps_field_cure item;
    if (!fdps_session_field_cure(session, &item) || item.kind != FDPS_FIELD_RAY_DAMAGE ||
        session->route->command_side == FDPS_PLAYER_SIDE) return SDL_SetError("No original AI item ray to face");
    fdps_saved_unit *actors = session->active.snapshot.actors;
    fdps_saved_unit *source = &actors[session->route->actor_index];
    const fdps_saved_cell target = actors[item.target].cell;
    source->bytes_03_04[0] = fdps_saved_cell_facing(source->cell, target);
    return true;
}

/* 道具 sub_262A0 @0x26488 和法术 sub_288F0 @0x28a1e 共用相同的声音、随机偏移和镜头恢复顺序。 */
bool fdps_session_next_field_effect(fdps_session *session, fdps_field_effect_step *step) {
    fdps_scene_route *route = session->route;
    if (!route || !step) return false;
    field_damage_spell *cast = route->field_spell;
    fdps_field_cure action;
    if (cast ? !cast->intro_flow : (!fdps_session_field_cure(session, &action) ||
        (action.kind != FDPS_FIELD_REUSABLE_QUAKE && action.kind != FDPS_FIELD_DAMAGE_QUAKE))) return false;
    const fd2_static_flow *flow = cast ? cast->intro_flow : route->item_flow;
    int *pc = cast ? &cast->intro_pc : &route->item_pc;
    const fd2_static_flow_node *node = fd2_static_flow_at(flow, *pc);
    if (!node) return SDL_SetError("Invalid field effect step");
    *step = (fdps_field_effect_step){0};
    if (cast && !strcmp(node->op, "map_overlay_saf")) {
        step->phase = FDPS_SPELL_MAP_OVERLAY;
        step->resource = (unsigned)node->args[0];
    } else if (cast && !strcmp(node->op, "quake_film")) {
        step->phase = FDPS_QUAKE_FILM;
        step->resource = (unsigned)node->args[0];
        step->steps = (unsigned)node->args[1];
    } else if (cast && !strcmp(node->op, "fade_in_map")) {
        step->phase = FDPS_QUAKE_FADE_IN;
        step->steps = (unsigned)node->args[0];
        step->shade_step = (unsigned)node->args[1];
    } else if (!strcmp(node->op, "earthquake_sound")) step->phase = FDPS_QUAKE_SOUND;
    else if (!strcmp(node->op, "shake_map")) {
        step->phase = FDPS_QUAKE_DRAW;
        step->dx = (int)(fdps_field_random(&session->field_random_state) % (unsigned)node->args[1]) - node->args[2];
        step->dy = (int)(fdps_field_random(&session->field_random_state) % (unsigned)node->args[1]) - node->args[2];
        if (++route->quake_draws < node->args[0]) return true;
    } else if (!strcmp(node->op, "restore_camera")) step->phase = FDPS_QUAKE_RESTORE;
    else if (cast && !strcmp(node->op, "end")) {
        cast->intro_flow = NULL;
        step->phase = FDPS_FIELD_EFFECT_END;
        return true;
    } else if (!cast && action.kind == FDPS_FIELD_REUSABLE_QUAKE && !strcmp(node->op, "end")) {
        if (!recheck_route(session)) return false;
        step->phase = FDPS_FIELD_EFFECT_END;
        commit_route(session, true);
        session->active.snapshot.header.cursor = action.cell;
        return true;
    } else return SDL_SetError("Unknown field effect operation %s", node->op);
    *pc = fd2_static_flow_edge(flow, node, FD2_FLOW_NEXT);
    if (cast && step->phase == FDPS_QUAKE_RESTORE) {
        const fd2_static_flow_node *end = fd2_static_flow_at(flow, *pc);
        if (!end || strcmp(end->op, "end")) return SDL_SetError("Invalid earthquake spell ending");
        cast->intro_flow = NULL;
    }
    return *pc >= 0;
}

/* sub_2B4F0 @0x2b4f0 检查中心格射程，sub_109F0 @0x109f0 按曼哈顿距离确认范围内的敌人。
 * sub_262A0 的默认分支保留物品，返回后 sub_119B0 @0x119b0 写行动位。 */
bool fdps_session_use_field_item_without_effect(fdps_session *session, fdps_saved_cell center) {
    if (!can_commit_route(session)) return false;
    const fdps_scene_route *route = session->route;
    if (!fdps_field_item_without_effect(route->field_cure_kind) ||
        !fdps_session_attack_reachable(session, center.x, center.y)) return false;
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    const fdps_saved_item item = snapshot->actors[route->actor_index].items[route->item_slot];
    if (item.id != route->item_id || item.flags != route->item_flags || !recheck_route(session)) return false;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        if (!(unit->flags & FDPS_SAVED_UNIT_ABSENT) && table_side_matches(route->field_cure_side, unit->side) &&
            cell_distance(target_position(session, i), center) <= route->field_item_area) {
            commit_route(session, true);
            snapshot->header.cursor = center;
            return true;
        }
    }
    return false;
}

/* sub_262A0 @0x26582…0x267f7 只增加选中的属性，扣除道具后重算攻防或命中。 */
static bool apply_field_stat_item(fdps_session *session, const fdps_field_cure *cure, unsigned *amount) {
    fdps_saved_unit *actors = session->active.snapshot.actors;
    fdps_saved_unit *caster = &actors[session->route->actor_index], *target = &actors[cure->target];
    fdps_saved_unit next = *target;
    if (caster == target) fdps_save_remove_item(&next, cure->slot);
    const fdps_field_cure_kind kind = cure->kind;
    if (kind == FDPS_FIELD_BOOST_MAX_HP || kind == FDPS_FIELD_BOOST_MAX_MP) {
        *amount = 15;
        if (kind == FDPS_FIELD_BOOST_MAX_HP) fdps_save_set_unit_max_hp(&next, (uint16_t)(fdps_save_unit_max_hp(&next) + 15));
        else fdps_save_set_unit_max_mp(&next, (uint16_t)(fdps_save_unit_max_mp(&next) + 15));
    } else if (kind == FDPS_FIELD_BOOST_MOVEMENT) {
        *amount = 1;
        ++next.movement_points;
    } else {
        fdps_base_stats stats = fdps_save_unit_base_stats(&next);
        int16_t *value = kind == FDPS_FIELD_BOOST_ATTACK ? &stats.attack :
                         kind == FDPS_FIELD_BOOST_DEFENSE ? &stats.defense : &stats.accuracy;
        *value = (int16_t)((uint16_t)*value + 7u);
        fdps_save_set_unit_base_stats(&next, stats);
        if (!fdps_resume_refresh_combat_stats(session->disc, &next)) return false;
        *amount = 7;
    }
    if (caster != target) fdps_save_remove_item(caster, cure->slot);
    *target = next;
    return true;
}

/* sub_27070 @0x27070、sub_275A0 @0x275a0 和 sub_28460 @0x28460 分别截断固定项和随机项。 */
static unsigned field_item_roll(fdps_session *session, unsigned power) {
    const unsigned roll = fdps_field_random(&session->field_random_state) % 100u;
    return power * 9u / 10u + power * roll / 1000u;
}

/* sub_262A0 @0x262a0 在 SAF 返回后调用 sub_26230，浮字结束才压紧背包。 */
static const fd2_static_flow_node *damage_item_node(const fdps_session *session, const char *op) {
    const fdps_scene_route *route = session->route;
    if (!can_commit_route(session) || !fdps_field_damage_item(route->field_cure_kind) || !route->item_flow) return NULL;
    const fd2_static_flow_node *node = fd2_static_flow_at(route->item_flow, route->item_pc);
    return node && !strcmp(node->op, op) ? node : NULL;
}

bool fdps_session_begin_damage_item(fdps_session *session, unsigned *saf) {
    const fd2_static_flow_node *effect = damage_item_node(session, "attack_saf");
    if (!saf || !effect) return false;
    fdps_scene_route *route = session->route;
    *saf = (unsigned)effect->args[0];
    route->item_pc = fd2_static_flow_edge(route->item_flow, effect, FD2_FLOW_NEXT);
    return true;
}

bool fdps_session_apply_damage_item(fdps_session *session, unsigned amounts[FDPS_SAVE_ACTOR_CAPACITY]) {
    const fd2_static_flow_node *hit = damage_item_node(session, "damage_targets");
    fdps_field_cure action;
    if (!amounts || !hit || !fdps_session_field_cure(session, &action) || !recheck_route(session)) return false;
    fdps_scene_route *route = session->route;
    for (unsigned i = 0; i < action.count; ++i) {
        fdps_saved_unit *unit = &session->active.snapshot.actors[action.targets[i]];
        const unsigned hp = fdps_save_unit_hp(unit);
        amounts[i] = field_item_roll(session, route->field_cure_power);
        fdps_save_set_unit_hp(unit, (uint16_t)(amounts[i] < hp ? hp - amounts[i] : 0));
    }
    /* sub_262A0 在领取掉落物之前清零经验。浮字保留未按剩余 HP 截断的伤害。 */
    route->field_recovery_target = (uint8_t)(action.target + 1u);
    route->item_pc = fd2_static_flow_edge(route->item_flow, hit, FD2_FLOW_NEXT);
    return true;
}

bool fdps_session_settle_damage_item(fdps_session *session) {
    fdps_field_cure action;
    if (!fdps_session_field_cure(session, &action) || !fdps_field_damage_item(action.kind)) return false;
    fdps_scene_route *route = session->route;
    const fd2_static_flow_node *node = fd2_static_flow_at(route->item_flow, route->item_pc);
    if (node && !strcmp(node->op, "effect_is")) {
        const int edge = action.kind == node->args[0] ? FD2_FLOW_YES : FD2_FLOW_NO;
        node = fd2_static_flow_at(route->item_flow, fd2_static_flow_edge(route->item_flow, node, edge));
    }
    const bool consume = node && !strcmp(node->op, "consume");
    if (consume) node = fd2_static_flow_at(route->item_flow, fd2_static_flow_edge(route->item_flow, node, FD2_FLOW_NEXT));
    if (!node || strcmp(node->op, "resolve_fallen")) return false;
    if (consume) fdps_save_remove_item(&session->active.snapshot.actors[route->actor_index], action.slot);
    route->item_pc = fd2_static_flow_edge(route->item_flow, node, FD2_FLOW_NEXT);
    return true;
}

/* sub_26FD0 @0x26fd0 按目标顺序各取一次随机数，满血目标也显示本次回复量。 */
bool fdps_session_apply_reusable_hp(fdps_session *session, unsigned amounts[FDPS_SAVE_ACTOR_CAPACITY]) {
    fdps_field_cure cure;
    if (!amounts || !fdps_session_field_cure(session, &cure) || cure.kind != FDPS_FIELD_REUSABLE_HP ||
        session->route->field_recovery_target || !recheck_route(session)) return false;
    fdps_saved_unit *actors = session->active.snapshot.actors;
    for (unsigned i = 0; i < cure.count; ++i) {
        const unsigned maximum = fdps_save_unit_max_hp(&actors[cure.targets[i]]);
        if (!maximum || maximum > INT16_MAX) return SDL_SetError("Invalid original HP recovery target");
    }
    for (unsigned i = 0; i < cure.count; ++i) {
        fdps_saved_unit *unit = &actors[cure.targets[i]];
        amounts[i] = field_item_roll(session, session->route->field_cure_power);
        fdps_save_set_unit_hp(unit, (uint16_t)SDL_min(fdps_save_unit_max_hp(unit), fdps_save_unit_hp(unit) + amounts[i]));
    }
    session->route->field_recovery_target = (uint8_t)(cure.target + 1u);
    return true;
}

/* MP 上限为零时跳过随机取数。 */
bool fdps_session_apply_field_item_result(fdps_session *session, fdps_field_cure_kind kind, unsigned *amount) {
    fdps_field_cure cure;
    const bool boost = fdps_field_item_boost(kind);
    if (!amount || (!boost && kind != FDPS_FIELD_CURE_HP && kind != FDPS_FIELD_CURE_MP) ||
        !fdps_session_field_cure(session, &cure) || cure.kind != kind ||
        session->route->field_recovery_target)
        return SDL_SetError("A pending recovery and its original target are required");
    if (!recheck_route(session)) return false;
    if (boost) {
        if (!apply_field_stat_item(session, &cure, amount)) return false;
        session->route->field_recovery_target = (uint8_t)(cure.target + 1u);
        return true;
    }
    fdps_saved_unit *unit = &session->active.snapshot.actors[cure.target];
    const bool mp = kind == FDPS_FIELD_CURE_MP;
    const unsigned maximum = mp ? fdps_save_unit_max_mp(unit) : fdps_save_unit_max_hp(unit);
    if (!mp && (!maximum || maximum > INT16_MAX)) return SDL_SetError("Invalid original HP recovery target");
    *amount = 0;
    if (!cure.missed) {
        *amount = field_item_roll(session, session->route->field_cure_power);
        const unsigned current = mp ? fdps_save_unit_mp(unit) : fdps_save_unit_hp(unit);
        const uint16_t result = (uint16_t)SDL_min(maximum, current + *amount);
        if (mp) fdps_save_set_unit_mp(unit, result);
        else fdps_save_set_unit_hp(unit, result);
    }
    /* 0x26a4c 先压紧 MP 道具槽，再进入浮字；HP 道具在浮字返回后扣除。 */
    if (mp) fdps_save_remove_item(&session->active.snapshot.actors[session->route->actor_index], cure.slot);
    session->route->field_recovery_target = (uint8_t)(cure.target + 1u);
    return true;
}

/* sub_262A0 @0x262a0 清除指定状态，sub_25CC0 @0x25cc0 在演出结束后压紧库存。 */
static void commit_field_item_route(fdps_session *session) {
    const fdps_scene_route *route = session->route;
    const bool followup = route->field_ai_followup;
    if (followup) {
        session->field_attack_actor = route->actor_index + 1;
        session->field_ai_after_item = true;
    }
    commit_route(session, !followup);
}

bool fdps_session_commit_field_cure(fdps_session *session) {
    if (session->route && fdps_field_damage_item(session->route->field_cure_kind)) {
        /* 伤害写入之前已复核落点。倒地移除单位后，原路沿途的占位可能已经变化。 */
        if (!damage_item_node(session, "end")) return false;
        const fdps_saved_cell center = session->route->field_item_center;
        const bool player = session->route->command_side == FDPS_PLAYER_SIDE;
        commit_field_item_route(session);
        if (player) session->active.snapshot.header.cursor = center;
        return true;
    }
    fdps_field_cure cure;
    if (!fdps_session_field_cure(session, &cure) || cure.kind == FDPS_FIELD_REUSABLE_QUAKE)
        return SDL_SetError("The selected cure or target changed");
    const bool boost = fdps_field_item_boost(cure.kind);
    const bool story = fdps_field_story_item(cure.kind);
    if ((cure.kind == FDPS_FIELD_CURE_HP || cure.kind == FDPS_FIELD_CURE_MP || cure.kind == FDPS_FIELD_REUSABLE_HP || boost || story) &&
        session->route->field_recovery_target != cure.target + 1u)
        return SDL_SetError("The recovery animation must resolve the original target first");
    if (!recheck_route(session)) return false;
    fdps_saved_unit *actors = session->active.snapshot.actors;
    if (cure.kind == FDPS_FIELD_CURE_POISON) actors[cure.target].poison_turns = 0;
    else if (cure.kind == FDPS_FIELD_CURE_LOCK) actors[cure.target].action_lock = 0;
    if (cure.kind != FDPS_FIELD_CURE_MP && cure.kind != FDPS_FIELD_REUSABLE_HP && !boost && !story)
        fdps_save_remove_item(&actors[session->route->actor_index], cure.slot);
    /* sub_252B0 @0x252b0 成功使用后直接返回，玩家的自由光标停在选中的目标格。 */
    const bool player = session->route->command_side == FDPS_PLAYER_SIDE;
    commit_field_item_route(session);
    if (player) session->active.snapshot.header.cursor = cure.cell;
    return true;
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

void fdps_session_cancel_targets(fdps_session *session) {
    if (!session->route || effect_in_progress(session->route)) return;
    session->route->target_count = 0;
    SDL_free(session->route->field_spell);
    session->route->field_spell = NULL;
    session->route->field_cure_kind = 0;
    session->route->field_item_aimed = false;
    session->route->field_giving = false;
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
    if (session->pending || (session->route && (session->route->field_recovery_target || session->route->field_item_aimed))) return false;
    int chosen = target_at(session, x, y);
    if (chosen < 0) return false;
    session->route->selected_target = (uint8_t)chosen;
    return true;
}

bool fdps_session_focus_target(fdps_session *session, bool backward) {
    unsigned count = fdps_session_target_count(session);
    if (session->pending || count < 2 || session->route->field_recovery_target || session->route->field_item_aimed) return false;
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
    if (!target_side_matches(side, chosen->side, false) || !actor_on_grid(chosen, &session->active.detail))
        return false;
    if (attacker) *attacker = &actors[route->actor_index];
    if (target) *target = chosen;
    return true;
}

static bool check_selected_attack(const fdps_session *session, const fdps_saved_unit **attacker,
                                  const fdps_saved_unit **defender, fdps_weapon_range *weapon) {
    if (!fdps_session_target_pair(session, attacker, defender))
        return SDL_SetError("An eligible attack must be selected");
    if (!recheck_route(session)) return false;

    const unsigned index = (unsigned)(*defender - session->active.snapshot.actors);
    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
    const int count = collect_targets(session, *attacker, session->route->target, targets, weapon, NULL);
    if (count < 0) return false;
    return memchr(targets, (int)index, (size_t)count) != NULL || SDL_SetError("The target is no longer in range");
}

typedef struct {
    unsigned normal_base, critical_base;
    uint8_t hit_chance, critical_chance;
} fdps_stat_strike;

struct field_physical_attack {
    fdps_saved_unit units[2];
    fdps_stat_strike strike[2];
    fdps_weapon_range weapon[2];
    fdps_attack_animation result;
    fdps_attack_hit short_hit;
    uint32_t short_seed;
    uint8_t planned[2];
    unsigned target;
    enum { SHORT_STRIKE_IDLE, SHORT_STRIKE_STATUS, SHORT_STRIKE_AIM, SHORT_STRIKE_DAMAGE } short_phase;
    bool can_counter;
};

/* sub_19F80 @0x19f80 从落点和目标格的 ATTR +2 取地形修正。
 * sub_12550 @0x12550 列出的职业沿用未经地形换算的数值。 */
static bool adjust_attack_stat(const fdps_resume_state *scene, fdps_saved_cell cell, unsigned job,
                               int32_t value, bool attacking, int32_t *adjusted) {
    *adjusted = value;
    if (fdps_has_id(terrain_exempt_classes, sizeof(terrain_exempt_classes), job)) return true;
    int32_t attack, defense;
    if (!fdps_resume_terrain_modifiers(scene, cell, &attack, &defense)) return false;
    *adjusted += (int32_t)value * (attacking ? attack : defense) / 100;
    return true;
}

static bool stat_strike_parameters(const fdps_session *session, const fdps_saved_unit *attacker,
                                   fdps_saved_cell from, const fdps_saved_unit *defender, fdps_saved_cell to,
                                   fdps_weapon_range weapon, bool short_attack, fdps_stat_strike *strike) {
    const fdps_resume_state *scene = &session->active;
    if (!scene->has_movement_costs) return SDL_SetError("Stat attacks need PROMAP.DAT");
    if (attacker->class_id >= FDPS_MOVEMENT_CLASS_COUNT || defender->class_id >= FDPS_MOVEMENT_CLASS_COUNT)
        return SDL_SetError("Invalid unit class for attack calculation");
    if (weapon.effect > FDPS_WEAPON_EFFECT_POISON)
        return SDL_SetError("Unsupported weapon effect %u", (unsigned)weapon.effect);
    const fdps_combat_stats offense = fdps_save_unit_combat_stats(attacker);
    const fdps_combat_stats defense = fdps_save_unit_combat_stats(defender);
    int32_t attack, guard;
    /* sub_1C520 @0x1c520 用 MOVSX 读取实战属性。完整演出用无符号字。 */
    const int32_t power = short_attack ? (int16_t)offense.attack : (uint16_t)offense.attack;
    const int32_t armor = short_attack ? (int16_t)defense.defense : (uint16_t)defense.defense;
    if (!adjust_attack_stat(scene, from, attacker->class_id, power, true, &attack) ||
        !adjust_attack_stat(scene, to, defender->class_id, armor, false, &guard))
        return false;
    const int hit = short_attack ? (int16_t)offense.accuracy - (int16_t)defense.evasion :
                                   (uint16_t)offense.accuracy - (uint16_t)defense.evasion;
    unsigned critical = scene->critical_chance[attacker->class_id];
    if (weapon.effect == FDPS_WEAPON_EFFECT_CRITICAL) critical += weapon.effect_value;
    *strike = (fdps_stat_strike){
        .normal_base = (unsigned)SDL_max(0, attack - guard) * 9 / 10,
        .critical_base = (unsigned)SDL_max(0, attack - guard / 2) * 9 / 10,
        .hit_chance = (uint8_t)SDL_clamp(hit, 0, 100),
        .critical_chance = (uint8_t)SDL_min(critical, 100u),
    };
    return true;
}

/* sub_19F80 @0x19f80 先判命中，命中后才取暴击和伤害波动。 */
static fdps_attack_hit roll_strike_outcome(uint32_t *field_random, const fdps_stat_strike *strike) {
    fdps_attack_hit hit = {0};
    hit.missed = fdps_field_random(field_random) % 100u >= strike->hit_chance;
    hit.critical = !hit.missed && fdps_field_random(field_random) % 100u < strike->critical_chance;
    return hit;
}

static void apply_strike_damage(uint32_t *field_random, fdps_saved_unit *target, const fdps_stat_strike *strike,
                                bool short_attack, fdps_attack_hit *hit) {
    hit->remaining_hp = fdps_save_unit_hp(target);
    if (hit->missed) return;
    unsigned damage = hit->critical ? strike->critical_base : strike->normal_base;
    if (damage / 9) damage += fdps_field_random(field_random) % (damage / 9);
    hit->damage = damage;
    /* sub_1C520 @0x1c576 将 HP 符号扩展，0x1c9eb 在命中后把负结果归零。
     * 完整演出的 sub_19F80 @0x1a02f 先清零高位，沿用无符号 HP。 */
    const unsigned hp = short_attack && hit->remaining_hp > INT16_MAX ? 0 : hit->remaining_hp;
    hit->remaining_hp = (uint16_t)(hp - SDL_min(damage, hp));
    fdps_save_set_unit_hp(target, hit->remaining_hp);
}

static bool status_spell_immune(const fdps_saved_unit *unit) {
    /* sub_29080 @0x29080 在命中与未受同类状态之后检查职业和图标。 */
    const unsigned class_id = unit->class_id, icon = unit->icon_id;
    return fdps_has_id(status_immune_classes, sizeof(status_immune_classes), class_id) ||
           fdps_has_id(status_immune_icons, sizeof(status_immune_icons), icon);
}

/* sub_19F80 @0x19f80 查完整战斗免疫，sub_1C520 @0x1c520 的简短战斗只查职业 25。 */
static bool roll_weapon_status(uint32_t *field_random, fdps_weapon_range weapon,
                               fdps_saved_unit *target, bool short_attack) {
    if (weapon.effect != FDPS_WEAPON_EFFECT_LOCK && weapon.effect != FDPS_WEAPON_EFFECT_POISON) return false;
    if (fdps_field_random(field_random) % 100u >= weapon.effect_value) return false;
    if (short_attack ? target->class_id == 25 : status_spell_immune(target)) return false;
    if (weapon.effect == FDPS_WEAPON_EFFECT_LOCK)
        target->action_lock = (uint8_t)(2 + fdps_field_random(field_random) % 2u);
    else target->poison_turns = (uint8_t)(2 + fdps_field_random(field_random) % 4u);
    return true;
}

/* sub_137E0 @0x137e0 检查相邻、行动限制以及防守方武器的最小射程。 */
static bool prepare_counter(const fdps_session *session, const fdps_saved_unit *attacker, fdps_saved_cell landing,
                            const fdps_saved_unit *defender, fdps_weapon_range *weapon,
                            fdps_stat_strike *strike, bool *can_counter) {
    *can_counter = false;
    if (defender->action_lock || cell_distance(landing, defender->cell) != 1) return true;
    const fdps_weapon_range_status status = fdps_resume_weapon_range(session->disc, defender, weapon);
    if (status == FDPS_WEAPON_RANGE_ERROR) return false;
    *can_counter = status == FDPS_WEAPON_RANGE_OK && weapon->minimum == 1;
    return !*can_counter || !strike ||
           stat_strike_parameters(session, defender, defender->cell, attacker, landing, *weapon, false, strike);
}

bool fdps_session_field_counter_available(const fdps_session *session, bool *counter) {
    const fdps_saved_unit *attacker, *defender;
    fdps_weapon_range weapon;
    bool available;
    if (!counter || !fdps_session_target_pair(session, &attacker, &defender))
        return SDL_SetError("An eligible attack must be selected");
    if (!prepare_counter(session, attacker, session->route->target, defender, &weapon, NULL, &available))
        return false;
    *counter = available;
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
    if (!stat_strike_parameters(session, attacker, route->target, defender, defender->cell, attack.weapon[0],
                                 false, &attack.strike[0]) ||
        !prepare_counter(session, attacker, route->target, defender, &attack.weapon[1], &attack.strike[1],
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

/* sub_1C3A0 @0x1c3a0 在简短演出的每方首击前只投一次连击。 */
bool fdps_session_prepare_short_strike(fdps_session *session, fdps_field_attack_step step) {
    if (step == FDPS_FIELD_ATTACK_DONE || step != fdps_session_field_attack_next(session))
        return SDL_SetError("Original short attack must advance in presentation order");
    field_physical_attack *attack = session->route->field_attack;
    if (attack->short_phase != SHORT_STRIKE_IDLE) return SDL_SetError("Previous short strike is still active");
    const unsigned side = (unsigned)step;
    if (!attack->planned[side]) {
        const fdps_saved_cell cells[] = {session->route->target, attack->units[1].cell};
        if (!stat_strike_parameters(session, &attack->units[side], cells[side], &attack->units[1u - side],
                                     cells[1u - side], attack->weapon[side], true, &attack->strike[side])) return false;
        const bool double_strike = fdps_field_random(&session->field_random_state) % 100u < 3u;
        attack->planned[side] = double_strike || attack->weapon[side].effect == FDPS_WEAPON_EFFECT_DOUBLE ?
                                FDPS_ATTACK_MAX_STRIKES : 1;
    }
    attack->short_phase = SHORT_STRIKE_STATUS;
    return true;
}

/* sub_1C520 @0x1c520 在中毒或行动限制闪光前写状态，闪光后才投命中和暴击。 */
bool fdps_session_short_weapon_status(fdps_session *session, fdps_field_attack_step step, bool *inflicted) {
    if (!inflicted || step == FDPS_FIELD_ATTACK_DONE || step != fdps_session_field_attack_next(session))
        return SDL_SetError("Original short attack needs an active strike");
    field_physical_attack *attack = session->route->field_attack;
    if (attack->short_phase != SHORT_STRIKE_STATUS) return SDL_SetError("Unexpected short attack status");
    const unsigned side = (unsigned)step;
    attack->short_seed = session->field_random_state;
    *inflicted = roll_weapon_status(&session->field_random_state, attack->weapon[side], &attack->units[1u - side], true);
    attack->short_phase = SHORT_STRIKE_AIM;
    return true;
}

bool fdps_session_short_aim(fdps_session *session, fdps_field_attack_step step, bool *critical) {
    if (!critical || step == FDPS_FIELD_ATTACK_DONE || step != fdps_session_field_attack_next(session))
        return SDL_SetError("Original short attack needs an active strike");
    field_physical_attack *attack = session->route->field_attack;
    if (attack->short_phase != SHORT_STRIKE_AIM) return SDL_SetError("Unexpected short attack aim");
    attack->short_hit = roll_strike_outcome(&session->field_random_state, &attack->strike[(unsigned)step]);
    *critical = attack->short_hit.critical;
    attack->short_phase = SHORT_STRIKE_DAMAGE;
    return true;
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
    if (!attack->planned[side]) {
        const bool first = fdps_field_random(random) % 100u < 3u;
        const bool second = fdps_field_random(random) % 100u < 3u;
        attack->planned[side] = first || second || weapon.effect == FDPS_WEAPON_EFFECT_DOUBLE ? FDPS_ATTACK_MAX_STRIKES : 1;
    }
    /* sub_196D0 @0x1987c 在连击判定完成后调用 sub_19F80；这里的随机状态对应原版该调用。 */
    uint32_t seed = *random;
    fdps_saved_unit *target = &attack->units[1u - side];
    const fdps_stat_strike *strike = &attack->strike[side];
    const bool short_attack = attack->short_phase != SHORT_STRIKE_IDLE;
    if (!short_attack) {
        roll_weapon_status(random, weapon, target, false);
        *hit = roll_strike_outcome(random, strike);
    } else {
        if (attack->short_phase != SHORT_STRIKE_DAMAGE) return SDL_SetError("Short attack effects are still active");
        seed = attack->short_seed;
        *hit = attack->short_hit;
        attack->short_phase = SHORT_STRIKE_IDLE;
    }
    apply_strike_damage(random, target, strike, short_attack, hit);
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
    if (!fdps_resume_enemy_reward(session->disc, session->active.snapshot.header.stage, defender->icon_id, &reward)) return false;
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
    attacker.bytes_03_04[0] = fdps_saved_cell_facing(route->target, defender.cell);
    const bool player_turn = route->command_side == FDPS_PLAYER_SIDE;
    /* sub_12E50 @0x12f13：简短演出在出手前转动可反击的相邻目标。 */
    if (!player_turn && !session->active.snapshot.header.battle_animations && attack->can_counter)
        defender.bytes_03_04[0] = (uint8_t)((attacker.bytes_03_04[0] + 2u) % 4u);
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
    if (!session->field_attack_actor || session->field_ai_after_spell || session->field_ai_after_item) return;
    session->active.snapshot.actors[session->field_attack_actor - 1].flags |= FDPS_SAVED_UNIT_ACTED;
    session->field_attack_actor = 0;
}

static bool round_available(const fdps_session *session) {
    return !session->pending && !session->route && !session->field_attack_actor && session->active.detail.cells &&
           session->active.snapshot.header.turn < UINT8_MAX;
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

/* sub_1D990 @0x1dcf5 在前置对白返回后写入类型 4 或 5 的胜负。 */
bool fdps_session_commit_fallen_result(fdps_session *session, const fdps_field_loot *event) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    if ((event->kind != FDPS_FIELD_LOOT_VICTORY && event->kind != FDPS_FIELD_LOOT_DEFEAT) ||
        event->value < -1 || event->value > UINT8_MAX || event->source >= snapshot->header.actor_count)
        return SDL_SetError("Unsupported field defeat event %u (unit %u, value %d)",
                            (unsigned)event->kind, event->source, (int)event->value);
    const fdps_saved_unit *source = &snapshot->actors[event->source];
    if (!(source->flags & FDPS_SAVED_UNIT_ABSENT) || fdps_save_unit_hp(source))
        return SDL_SetError("Field result requires a fallen unit");
    session->field_victory = event->kind == FDPS_FIELD_LOOT_VICTORY;
    session->field_event_defeat = event->kind == FDPS_FIELD_LOOT_DEFEAT;
    return true;
}

static const fd2_static_flow *numbered_flow(const fd2_static_flow *flows, size_t count,
                                           const char *kind, unsigned number) {
    char id[32];
    SDL_snprintf(id, sizeof(id), "%s.%u", kind, number);
    return fd2_static_flow_find(flows, count, id);
}

static unsigned find_item_slot(const fdps_saved_unit *unit, unsigned id);

/* sub_31210 @0x31210 按目标关卡选择村落或存档，标题手工读档会跳过后者。 */
fdps_chapter_entry fdps_session_chapter_entry(unsigned stage, bool from_manual_slot) {
    const fd2_static_flow *flow = numbered_flow(k_campaign_flows, FD2_CAMPAIGN_FLOW_COUNT, "chapter", stage);
    if (!flow) return FDPS_CHAPTER_UNKNOWN;
    const fd2_static_flow_node *node = fd2_static_flow_at(flow, flow->entry);
    if (node && !strcmp(node->op, "from_manual_slot"))
        node = fd2_static_flow_at(flow, node->edges[from_manual_slot ? FD2_FLOW_YES : FD2_FLOW_NO]);
    if (node && !strcmp(node->op, "visit_village")) return FDPS_CHAPTER_VILLAGE;
    if (node && !strcmp(node->op, "manual_save")) return FDPS_CHAPTER_SAVE;
    if (node && !strcmp(node->op, "begin_chapter")) return FDPS_CHAPTER_SCRIPT;
    return FDPS_CHAPTER_UNKNOWN;
}

/* sub_109B0 @0x109b0 直接读取存档的固定槽位，首领和护卫不按活动人数枚举。 */
static bool all_absent(const fdps_active_snapshot *snapshot, int first, int end) {
    for (int slot = first; slot < end; ++slot)
        if (!(snapshot->actors[slot].flags & FDPS_SAVED_UNIT_ABSENT)) return false;
    return first < end;
}

static int campaign_query(const fdps_active_snapshot *snapshot, fdps_field_outcome previous,
                          const char *kind, unsigned stage, int fallback, uint8_t *fragment,
                          fdps_field_story *story, bool *latch_defeat) {
    const fd2_static_flow *flow = numbered_flow(k_campaign_flows, FD2_CAMPAIGN_FLOW_COUNT, kind, stage);
    if (!flow) return fallback;
    int pc = flow->entry;
    for (unsigned i = 0; i < flow->count; ++i) {
        const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
        if (!node) break;
        const int32_t *args = node->args;
        bool yes;
        if (!strcmp(node->op, "result")) return args[0];
        if (!strcmp(node->op, "previous_result")) return previous;
        /* sub_3A710 @0x3a710 可先写败北，再由救援对白 35 的返回值覆盖结果。 */
        if (!strcmp(node->op, "latch_defeat")) {
            previous = FDPS_FIELD_DEFEATED_BY_EVENT;
            if (latch_defeat) *latch_defeat = true;
            pc = node->edges[FD2_FLOW_NEXT];
            continue;
        }
        if (!strcmp(node->op, "ally_fallen")) {
            if (fragment) *fragment = (uint8_t)args[0];
            return FDPS_FIELD_ALLY_FALLEN;
        }
        if (!strcmp(node->op, "victory_story")) {
            if (story) *story = (fdps_field_story){flow, pc};
            return FDPS_FIELD_VICTORY_STORY;
        }
        if (!strcmp(node->op, "victory_dialogue")) {
            if (fragment) *fragment = (uint8_t)args[0];
            if (story) *story = (fdps_field_story){flow, pc};
            return FDPS_FIELD_VICTORY_DIALOGUE;
        }
        if (!strcmp(node->op, "count_at_least")) yes = snapshot->header.actor_count >= args[0];
        else if (!strcmp(node->op, "map_flag")) yes = snapshot->terrain_state[args[0]] != 0;
        /* sub_3B760 @0x3b760 仅在地图字节恰好为 1 时检查受保护的单位。 */
        else if (!strcmp(node->op, "map_byte_equals")) yes = snapshot->terrain_state[args[0]] == args[1];
        else if (!strcmp(node->op, "has_result")) yes = previous != FDPS_FIELD_UNRESOLVED;
        else if (!strcmp(node->op, "turn_at_most")) yes = snapshot->header.turn <= args[0];
        else if (!strcmp(node->op, "absent")) yes = (snapshot->actors[args[0]].flags & FDPS_SAVED_UNIT_ABSENT) != 0;
        else if (!strcmp(node->op, "all_absent")) yes = all_absent(snapshot, args[0], args[1]);
        else if (!strcmp(node->op, "has_item"))
            yes = find_item_slot(&snapshot->actors[args[0]], (unsigned)args[1]) != FDPS_SAVED_ITEM_SLOTS;
        else if (!strcmp(node->op, "item_space"))
            yes = first_empty_item_slot(&snapshot->actors[args[0]]) < FDPS_SAVED_ITEM_SLOTS;
        else if (!strcmp(node->op, "victory_latched")) yes = previous == FDPS_FIELD_WON;
        else if (!strcmp(node->op, "on_row_or_absent")) {
            /* sub_3A8C0 @0x3a8c0 只计数指定的队伍槽，仍在场的单位须位于出口行。 */
            yes = snapshot->header.actor_count >= args[0];
            for (int slot = 0; yes && slot < args[0]; ++slot) {
                const fdps_saved_unit *unit = &snapshot->actors[slot];
                yes = unit->cell.y == args[1] || (unit->flags & FDPS_SAVED_UNIT_ABSENT);
            }
        }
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
static fdps_field_outcome query_field_outcome(const fdps_session *session, uint8_t *fragment,
                                              fdps_field_story *story, bool *latch_defeat) {
    if (fragment) *fragment = 0;
    if (session->victory_dialogue.flow) {
        const fdps_field_story pending = session->victory_dialogue;
        if (pending.node < 0) return FDPS_FIELD_WON;
        if (story) *story = pending;
        const fd2_static_flow_node *node = &pending.flow->nodes[pending.node];
        if (strcmp(node->op, "victory_dialogue")) return FDPS_FIELD_VICTORY_STORY;
        if (fragment) *fragment = (uint8_t)node->args[0];
        return FDPS_FIELD_VICTORY_DIALOGUE;
    }
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (session->field_event_defeat)
        return (fdps_field_outcome)campaign_query(snapshot, FDPS_FIELD_DEFEATED_BY_EVENT, "after_defeat",
                                                  snapshot->header.stage, FDPS_FIELD_DEFEATED_BY_EVENT, fragment, story, latch_defeat);
    return (fdps_field_outcome)campaign_query(snapshot, session->field_victory ? FDPS_FIELD_WON : FDPS_FIELD_UNRESOLVED,
                                              "outcome", snapshot->header.stage, FDPS_FIELD_UNRESOLVED, fragment, story, latch_defeat);
}

fdps_field_outcome fdps_session_query_field_outcome(const fdps_session *session, uint8_t *fragment) {
    return query_field_outcome(session, fragment, NULL, NULL);
}

static void set_field_strategy(fdps_active_snapshot *snapshot, unsigned first, unsigned end, uint8_t mode);

static void set_unit_flags(fdps_active_snapshot *snapshot, const int32_t *args) {
    for (int slot = args[0]; slot < args[1]; ++slot) snapshot->actors[slot].flags = (uint8_t)args[2];
}

/* sub_36AF0 @0x36af0、sub_25D20 @0x25d20：按名册顺序，每人只写第一处空格。 */
bool fdps_session_village_gift(fdps_active_snapshot *party, unsigned item, unsigned from_stage, unsigned excluded_member) {
    if (!party || party->header.roster_count > FDPS_SAVE_ROSTER_CAPACITY || item >= FDPS_ITEM_COUNT)
        return SDL_SetError("Invalid original village gift");
    for (unsigned member = 0; member < party->header.roster_count; ++member) {
        if (member == excluded_member && party->header.stage >= from_stage) continue;
        fdps_saved_unit *unit = &party->roster[member];
        unsigned slot = first_empty_item_slot(unit);
        if (slot < FDPS_SAVED_ITEM_SLOTS) unit->items[slot] = (fdps_saved_item){.id = (uint8_t)item};
    }
    return true;
}

static bool give_victory_item(fdps_saved_unit *unit, unsigned item) {
    unsigned slot = first_empty_item_slot(unit);
    if (slot == FDPS_SAVED_ITEM_SLOTS) return SDL_SetError("No space for victory item");
    unit->items[slot] = (fdps_saved_item){.id = (uint8_t)item};
    return true;
}

static bool remove_victory_item(fdps_saved_unit *unit, unsigned item) {
    unsigned slot = find_item_slot(unit, item);
    if (slot == FDPS_SAVED_ITEM_SLOTS) return SDL_SetError("Victory item missing");
    fdps_save_remove_item(unit, slot);
    return true;
}

/* sub_262A0 @0x26b09、0x26bf2、0x26ca5 先按使用者取头像，再检查身份、材料并打开共同文本。 */
bool fdps_session_begin_story_item(fdps_session *session, unsigned *fragment, uint8_t *portrait) {
    fdps_scene_route *route = session->route;
    fdps_field_cure choice;
    if (!fragment || !portrait || !fdps_session_field_cure(session, &choice) || !fdps_field_story_item(choice.kind) ||
        route->item_flow || choice.target != route->actor_index || !recheck_route(session)) return false;
    char id[16];
    SDL_snprintf(id, sizeof(id), "item.%u", (unsigned)choice.kind);
    const fd2_static_flow *flow = fd2_static_flow_find(k_field_item_flows, FD2_FIELD_ITEM_FLOW_COUNT, id);
    if (!flow) return SDL_SetError("Missing original field item flow %s", id);
    const fdps_saved_unit *actor = &session->active.snapshot.actors[choice.target];
    int pc = flow->entry;
    for (unsigned i = 0; i < flow->count; ++i) {
        const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
        if (!node) break;
        bool yes;
        if (!strcmp(node->op, "speaker_is")) {
            *portrait = node->args[0] ? actor->character_id : actor->icon_id;
            yes = *portrait == node->args[1];
        } else if (!strcmp(node->op, "has_item")) {
            yes = find_item_slot(actor, (unsigned)node->args[0]) < FDPS_SAVED_ITEM_SLOTS;
        } else if (!strcmp(node->op, "dialogue")) {
            pc = fd2_static_flow_edge(flow, node, FD2_FLOW_ACK);
            if (pc < 0) break;
            *fragment = (unsigned)node->args[0];
            route->item_flow = flow;
            route->item_pc = pc;
            route->field_item_aimed = true;
            return true;
        } else break;
        pc = fd2_static_flow_edge(flow, node, yes ? FD2_FLOW_YES : FD2_FLOW_NO);
    }
    return SDL_SetError("Invalid original field item dialogue in %s", id);
}

/* 对白或地震演出无法开始时退回选格。首次抖动或属性写入后须完成原行动。 */
void fdps_session_abort_item_presentation(fdps_session *session) {
    fdps_scene_route *route = session->route;
    if (route && route->item_flow && !route->field_recovery_target &&
        (fdps_field_story_item(route->field_cure_kind) || !route->quake_draws)) {
        route->item_flow = NULL;
        route->field_item_aimed = false;
    }
}

/* sub_262A0 在 sub_1FF60 返回后修改属性和背包，sub_20820 关闭对话框后才交还行动。 */
bool fdps_session_apply_story_item(fdps_session *session) {
    fdps_field_cure choice;
    if (!fdps_session_field_cure(session, &choice) || !fdps_field_story_item(choice.kind) || !session->route->item_flow ||
        session->route->field_recovery_target || !recheck_route(session)) return false;
    fdps_scene_route *route = session->route;
    fdps_saved_unit *actor = &session->active.snapshot.actors[choice.target], next = *actor;
    const fd2_static_flow *flow = route->item_flow;
    int pc = route->item_pc;
    for (unsigned i = 0; i < flow->count; ++i) {
        const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
        if (!node) break;
        const int32_t *args = node->args;
        if (!strcmp(node->op, "raise_stats")) {
            fdps_base_stats stats = fdps_save_unit_base_stats(&next);
            stats.attack = (int16_t)((uint16_t)stats.attack + args[0]);
            stats.defense = (int16_t)((uint16_t)stats.defense + args[1]);
            next.movement_points = (uint8_t)(next.movement_points + args[2]);
            fdps_save_set_unit_base_stats(&next, stats);
        } else if (!strcmp(node->op, "learn_spell")) {
            next.learned_spells[args[0] / 8] |= (uint8_t)(1u << (args[0] % 8));
        } else if (!strcmp(node->op, "raise_max_hp")) {
            fdps_save_set_unit_max_hp(&next, (uint16_t)(fdps_save_unit_max_hp(&next) + args[0]));
        } else if (!strcmp(node->op, "consume")) {
            fdps_save_remove_item(&next, choice.slot);
        } else if (!strcmp(node->op, "remove_item")) {
            if (!remove_victory_item(&next, (unsigned)args[0])) return false;
        } else if (!strcmp(node->op, "give_item")) {
            if (!give_victory_item(&next, (unsigned)args[0])) return false;
        } else if (!strcmp(node->op, "refresh_equipment")) {
            if (!fdps_resume_refresh_combat_stats(session->disc, &next)) return false;
        } else if (!strcmp(node->op, "end")) {
            *actor = next;
            route->field_recovery_target = (uint8_t)(choice.target + 1u);
            return true;
        } else break;
        pc = fd2_static_flow_edge(flow, node, FD2_FLOW_NEXT);
    }
    return SDL_SetError("Invalid field item outcome in %s", flow->id);
}

/* sub_37B70 @0x37b70 和 sub_3AB30 @0x3ab30 在倒地、对白和询问返回后继续原来的分支。
 * sub_393B0 @0x393b0 和 sub_39440 @0x39440 在最后一人离场后才检查并写入地图标志。 */
static bool run_field_story(fdps_session *session, fdps_field_story *story, fdps_field_story_step *step,
                            fdps_saved_unit *recipient) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    *step = (fdps_field_story_step){0};
    for (unsigned i = 0; i < story->flow->count; ++i) {
        const fd2_static_flow_node *node = fd2_static_flow_at(story->flow, story->node);
        if (!node) break;
        const int32_t *args = node->args;
        unsigned port = FD2_FLOW_NEXT;
        if (!strcmp(node->op, "end") || !strcmp(node->op, "result")) {
            if (!strcmp(node->op, "result")) {
                if (args[0] != FDPS_FIELD_WON && args[0] != FDPS_FIELD_UNRESOLVED) break;
                session->field_victory = args[0] == FDPS_FIELD_WON;
                session->field_event_defeat = false;
            }
            story->node = -1;
            return true;
        }
        if (!strcmp(node->op, "clear_enemy_hp")) {
            fdps_session_clear_enemy_hp(snapshot);
            step->kind = FDPS_STORY_COLLAPSE;
            return true;
        }
        if (!strcmp(node->op, "dialogue") || !strcmp(node->op, "victory_dialogue") || !strcmp(node->op, "question")) {
            step->kind = !strcmp(node->op, "question") ? FDPS_STORY_QUESTION : FDPS_STORY_DIALOGUE;
            step->fragment = (uint8_t)args[0];
            if (step->kind == FDPS_STORY_QUESTION) step->portrait = (uint8_t)args[1];
            return true;
        }
        if (!strcmp(node->op, "turn_at_most")) port = snapshot->header.turn <= args[0] ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "absent"))
            port = snapshot->actors[args[0]].flags & FDPS_SAVED_UNIT_ABSENT ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "map_flag"))
            port = snapshot->terrain_state[args[0]] ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "all_absent"))
            port = all_absent(snapshot, args[0], args[1]) ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "item_space"))
            port = first_empty_item_slot(&snapshot->actors[args[0]]) < FDPS_SAVED_ITEM_SLOTS ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (recipient && !strcmp(node->op, "recipient_character"))
            port = recipient->character_id == args[0] ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (recipient && !strcmp(node->op, "recipient_item_space"))
            port = first_empty_item_slot(recipient) < FDPS_SAVED_ITEM_SLOTS ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (recipient && !strcmp(node->op, "recipient_has_item"))
            port = find_item_slot(recipient, (unsigned)args[0]) < FDPS_SAVED_ITEM_SLOTS ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "has_item"))
            port = find_item_slot(&snapshot->actors[args[0]], (unsigned)args[1]) < FDPS_SAVED_ITEM_SLOTS ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "remove_item")) {
            if (!remove_victory_item(&snapshot->actors[args[0]], (unsigned)args[1])) return false;
        } else if (recipient && !strcmp(node->op, "remove_recipient_item")) {
            if (!remove_victory_item(recipient, (unsigned)args[0])) return false;
        } else if (!strcmp(node->op, "give_item")) {
            if (!give_victory_item(&snapshot->actors[args[0]], (unsigned)args[1])) return false;
        } else if (recipient && !strcmp(node->op, "give_recipient_item")) {
            if (!give_victory_item(recipient, (unsigned)args[0])) return false;
        } else if (!strcmp(node->op, "spawn_group")) {
            if (!fdps_opening_spawn_field_group(session->disc, &session->active, args[0], 0)) return false;
        } else if (!strcmp(node->op, "spawn_fixed")) {
            if (!fdps_opening_spawn_fixed_group(session->disc, &session->active, args[0])) return false;
        } else if (!strcmp(node->op, "terrain")) {
            /* sub_39840 @0x39840 在两段对白之间调用 sub_2E910 更新地格，再按固定位置增援。 */
            if (!fdps_resume_set_terrain_state(&session->active, session->disc, args[0], (uint8_t)args[1])) return false;
        } else if (!strcmp(node->op, "focus_actor")) {
            if (args[0] >= snapshot->header.actor_count) return SDL_SetError("Missing story focus actor %d", args[0]);
            step->focus_cell = snapshot->actors[args[0]].cell;
            step->focus_frames = (uint8_t)args[1];
        } else if (!strcmp(node->op, "strategy")) {
            /* sub_37440 @0x37440 直接访问槽 19，保留策略高半字节。 */
            set_field_strategy(snapshot, args[0], args[0] + 1, (uint8_t)args[1]);
        } else if (!strcmp(node->op, "release")) set_field_strategy(snapshot, args[0], args[1], 0);
        else if (!strcmp(node->op, "release_by_turn")) {
            const unsigned slot = snapshot->header.turn + (unsigned)args[0];
            if (slot >= SDL_arraysize(snapshot->actors)) break;
            set_field_strategy(snapshot, slot, slot + 1, 0);
        }
        else if (!strcmp(node->op, "unit_flags")) set_unit_flags(snapshot, args);
        else if (!strcmp(node->op, "isolate_duel")) {
            /* sub_3B3D0 @0x3b3d0 按当前人数保留末尾增援，参战队员仍使用原来的行动标志。 */
            for (int slot = 0; slot + 1 < snapshot->header.actor_count; ++slot)
                if (slot != args[0]) snapshot->actors[slot].flags = FDPS_SAVED_UNIT_ABSENT;
        }
        else if (!strcmp(node->op, "set_flag")) snapshot->terrain_state[args[0]] = (uint8_t)args[1];
        else break;
        story->node = node->edges[port];
    }
    return SDL_SetError("Invalid field story %s at node %d", story->flow->id, story->node);
}

/* sub_3B150 @0x3b150 先按回合执行 sub_36B60，再由 sub_3A2E0 查询已有胜负或场上单位。 */
bool fdps_session_check_field_outcome(fdps_session *session, fdps_field_outcome *result, uint8_t *fragment) {
    const fd2_static_flow *flow = numbered_flow(k_campaign_flows, FD2_CAMPAIGN_FLOW_COUNT, "before_outcome",
                                                session->active.snapshot.header.stage);
    if (flow) {
        fdps_field_story story = {flow, flow->entry};
        fdps_field_story_step step;
        if (!run_field_story(session, &story, &step, NULL)) return false;
    }
    bool latch_defeat = false;
    *result = query_field_outcome(session, fragment, NULL, &latch_defeat);
    if (latch_defeat) {
        session->field_event_defeat = true;
        session->field_victory = false;
    }
    return true;
}

bool fdps_session_step_victory_story(fdps_session *session, bool refused, fdps_field_story_step *step) {
    fdps_field_story story;
    if (query_field_outcome(session, NULL, &story, NULL) != FDPS_FIELD_VICTORY_STORY)
        return SDL_SetError("No pending victory story");
    const fd2_static_flow_node *node = &story.flow->nodes[story.node];
    unsigned port = FD2_FLOW_NEXT;
    if (!strcmp(node->op, "question")) port = refused ? FD2_FLOW_NO : FD2_FLOW_YES;
    else if (strcmp(node->op, "victory_story") && strcmp(node->op, "dialogue"))
        return SDL_SetError("Invalid victory story response");
    story.node = node->edges[port];
    if (!run_field_story(session, &story, step, NULL)) return false;
    /* 原版在询问期间保留胜利，答应后于返回战场前清零；拒绝则直接交给胜利剧本。 */
    if (step->kind != FDPS_STORY_DONE) session->field_victory = true;
    session->victory_dialogue = session->field_victory ? story : (fdps_field_story){0};
    return true;
}

/* sub_26180 @0x26180 的类型 2 在离场后分派。sub_1D990 @0x1dcae 把接收者传给 sub_388B0、sub_38950。 */
bool fdps_session_step_fallen_event(fdps_session *session, const fdps_field_loot *event, unsigned recipient, fdps_field_story *story,
                                    bool refused, fdps_field_story_step *step) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (event->kind != FDPS_FIELD_LOOT_EVENT || event->source >= snapshot->header.actor_count ||
        recipient >= snapshot->header.actor_count || event->value < 0 || event->value > 254)
        return SDL_SetError("Unsupported fallen event %d", (int)event->value);
    const fdps_saved_unit *unit = &snapshot->actors[event->source];
    if ((!story->flow && !(unit->flags & FDPS_SAVED_UNIT_ABSENT)) || fdps_save_unit_hp(unit))
        return SDL_SetError("Field event requires a fallen unit");
    char id[32];
    SDL_snprintf(id, sizeof(id), "fallen.%u.%u", (unsigned)snapshot->header.stage, (unsigned)event->value);
    if (!story->flow) {
        const fd2_static_flow *flow = fd2_static_flow_find(k_campaign_flows, FD2_CAMPAIGN_FLOW_COUNT, id);
        if (!flow) return SDL_SetError("Unknown fallen event %s", id);
        *story = (fdps_field_story){flow, flow->entry};
    } else {
        const fd2_static_flow_node *node = fd2_static_flow_at(story->flow, story->node);
        if (!node || strcmp(story->flow->id, id)) return SDL_SetError("No matching pending fallen event");
        if (!strcmp(node->op, "question")) story->node = node->edges[refused ? FD2_FLOW_NO : FD2_FLOW_YES];
        else if (!strcmp(node->op, "dialogue") || !strcmp(node->op, "clear_enemy_hp")) story->node = node->edges[FD2_FLOW_NEXT];
    }
    return run_field_story(session, story, step, &snapshot->actors[recipient]);
}

/* sub_3A4B0 @0x3a4b0、sub_3AB30 @0x3ab30 只在最后一页收框之后发奖、写入胜利。 */
bool fdps_session_finish_victory_dialogue(fdps_session *session, unsigned fragment) {
    uint8_t expected;
    fdps_field_story story = {0};
    if (query_field_outcome(session, &expected, &story, NULL) != FDPS_FIELD_VICTORY_DIALOGUE || expected != fragment)
        return SDL_SetError("No matching pending victory dialogue");
    story.node = story.flow->nodes[story.node].edges[FD2_FLOW_NEXT];
    if (story.node < 0) session->field_victory = true;
    else {
        fdps_field_story_step step;
        if (!run_field_story(session, &story, &step, NULL)) return false;
        session->victory_dialogue = story;
    }
    return true;
}

/* sub_34520 @0x34520 在 sub_25240 返回的已用槽位中按物品编号查找。 */
static unsigned find_item_slot(const fdps_saved_unit *unit, unsigned id) {
    const unsigned count = fdps_save_unit_item_count(unit);
    for (unsigned i = 0; i < count; ++i)
        if (unit->items[i].id == id) return i;
    return FDPS_SAVED_ITEM_SLOTS;
}

/* sub_1E3F0 @0x1e644–0x1e807：阵营状态结算后，按首选装备及持有物扫描回魔。
 * sub_275A0 @0x275a0 先写受上限限制的 MP，浮字仍显示未截断的随机回复量。 */
bool fdps_session_next_field_mp_recovery(fdps_session *session, unsigned *next, unsigned *slot, unsigned *amount) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    const unsigned count = SDL_min(snapshot->header.actor_count, FDPS_SAVE_ACTOR_CAPACITY);
    const fd2_static_flow *flow = fd2_static_flow_find(k_field_turn_flows, FD2_FIELD_TURN_FLOW_COUNT,
                                                     "player_mp_recovery.0");
    unsigned index = 0;
    for (const fd2_static_flow_node *node = fd2_static_flow_at(flow, flow ? flow->entry : -1);
         node && strcmp(node->op, "end"); node = fd2_static_flow_at(flow, node->edges[FD2_FLOW_NEXT])) {
        const bool equipped = !strcmp(node->op, "recover_mp_equipped");
        const unsigned first = equipped ? (unsigned)node->args[0] : 0;
        const unsigned last = equipped ? first + 1u : count;
        const unsigned item = (unsigned)node->args[equipped ? 1 : 0];
        const unsigned power = (unsigned)node->args[equipped ? 3 : 1];
        for (unsigned i = first; i < last; ++i) {
            if (index++ < *next || i >= count) continue;
            fdps_saved_unit *unit = &snapshot->actors[i];
            const unsigned mp = fdps_save_unit_mp(unit), maximum = fdps_save_unit_max_mp(unit);
            if (unit->flags || mp == maximum) continue;
            unsigned item_slot = find_item_slot(unit, item);
            /* 首件已持有但未装备时，不再检查备用物品。 */
            if (equipped && item_slot == FDPS_SAVED_ITEM_SLOTS && node->args[2] != UINT8_MAX)
                item_slot = find_item_slot(unit, (unsigned)node->args[2]);
            if (item_slot == FDPS_SAVED_ITEM_SLOTS ||
                (equipped && !(unit->items[item_slot].flags & FDPS_SAVED_ITEM_EQUIPPED))) continue;
            *slot = i;
            *amount = field_item_roll(session, power);
            fdps_save_set_unit_mp(unit, (uint16_t)SDL_min(maximum, mp + *amount));
            *next = index;
            return true;
        }
    }
    *next = index;
    return false;
}

/* sub_3B8F0 @0x3b8f0 查询活动槽，两个条件都满足才进入 WINGA26。 */
bool fdps_session_stage26_bad_ending(const fdps_active_snapshot *snapshot) {
    return campaign_query(snapshot, FDPS_FIELD_UNRESOLVED, "bad_ending", 26, 1, NULL, NULL, NULL) != 0;
}

/* sub_39E10 @0x39e10 将敌人生命值清零，调用 sub_1D6C0 播放剩余敌人的倒地。 */
void fdps_session_clear_enemy_hp(fdps_active_snapshot *snapshot) {
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i)
        if (snapshot->actors[i].side == ENEMY_SIDE) fdps_save_set_unit_hp(&snapshot->actors[i], 0);
}

/* sub_3B0B0 @0x3b0b0、sub_3B600 @0x3b600 按角色编号恢复队员，包含此前已离场的成员。 */
static void restore_field_members(fdps_active_snapshot *snapshot, int last_character) {
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        fdps_saved_unit *unit = &snapshot->actors[i];
        if (unit->character_id > last_character) continue;
        unit->flags = 0;
        fdps_save_set_unit_hp(unit, fdps_save_unit_max_hp(unit));
        fdps_save_set_unit_mp(unit, fdps_save_unit_max_mp(unit));
    }
}

/* sub_3A960 @0x3a960、sub_3B600 @0x3b600 在胜利剧本前调用 sub_39E10 显示仍在场敌人的倒地。 */
static bool run_victory_retreat(fdps_active_snapshot *snapshot) {
    const fd2_static_flow *flow = numbered_flow(k_campaign_flows, FD2_CAMPAIGN_FLOW_COUNT, "retreat", snapshot->header.stage);
    if (!flow) return false;
    const fd2_static_flow_node *node = fd2_static_flow_at(flow, flow->entry);
    if (node && !strcmp(node->op, "map_flag"))
        node = fd2_static_flow_at(flow, node->edges[snapshot->terrain_state[node->args[0]] ? FD2_FLOW_YES : FD2_FLOW_NO]);
    if (node && !strcmp(node->op, "restore_members")) {
        restore_field_members(snapshot, node->args[0]);
        node = fd2_static_flow_at(flow, node->edges[FD2_FLOW_NEXT]);
    }
    if (!node || strcmp(node->op, "clear_enemy_hp")) return false;
    fdps_session_clear_enemy_hp(snapshot);
    return true;
}

bool fdps_session_begin_victory_retreat(fdps_session *session) {
    if (!session->victory_retreat_started)
        session->victory_retreat_started = run_victory_retreat(&session->active.snapshot);
    return session->victory_retreat_started;
}

/* sub_3ADA0 @0x3ada0 先判断九人的图标并交换物品，再由 sub_23980 @0x23980 同步名册。 */
bool fdps_session_prepare_victory(const fdps_session *session, fdps_active_snapshot *result, bool *alternate_script) {
    if (fdps_session_field_outcome(session) != FDPS_FIELD_WON)
        return SDL_SetError("The battle has not been won");
    fdps_active_snapshot next = session->active.snapshot;
    bool alternate = false;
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
            if (alternate_script) *alternate_script = alternate;
            return true;
        }
        if (!strcmp(node->op, "bad_ending"))
            port = fdps_session_stage26_bad_ending(&next) ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "map_flag")) port = next.terrain_state[args[0]] ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "unit_flags")) set_unit_flags(&next, args);
        else if (!strcmp(node->op, "side_flags")) {
            /* sub_3B350 @0x3b350 在清敌后、同步名册前令指定阵营的在册单位退场。 */
            for (unsigned i = (unsigned)args[0]; i < next.header.actor_count; ++i)
                if (next.actors[i].side == args[1]) next.actors[i].flags = (uint8_t)args[2];
        }
        else if (!strcmp(node->op, "restore_members")) restore_field_members(&next, args[0]);
        else if (!strcmp(node->op, "finish_retreat")) {
            if (!session->victory_retreat_started && !run_victory_retreat(&next))
                return SDL_SetError("Missing victory retreat for stage %u", next.header.stage);
        }
        else if (!strcmp(node->op, "clear_strategy")) next.actors[args[0]].bytes_27_36[0x34 - 0x27] = 0;
        else if (!strcmp(node->op, "has_item")) {
            bool found = args[0] < next.header.actor_count &&
                         find_item_slot(&next.actors[args[0]], (unsigned)args[1]) != FDPS_SAVED_ITEM_SLOTS;
            port = found ? FD2_FLOW_YES : FD2_FLOW_NO;
        } else if (!strcmp(node->op, "base_icons")) {
            bool match = next.header.actor_count >= args[0];
            for (int slot = 0; match && slot < args[0]; ++slot)
                match = next.actors[slot].icon_id == next.actors[slot].character_id;
            port = match ? FD2_FLOW_YES : FD2_FLOW_NO;
        } else if (!strcmp(node->op, "alternate_script")) alternate = true;
        else if (!strcmp(node->op, "clear_enemy_hp")) fdps_session_clear_enemy_hp(&next);
        else if (!strcmp(node->op, "remove_item")) {
            if (!remove_victory_item(&next.actors[args[0]], (unsigned)args[1])) return false;
        } else if (!strcmp(node->op, "give_item")) {
            if (!give_victory_item(&next.actors[args[0]], (unsigned)args[1])) return false;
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
    action->hold_camera = action->show_cursor = false;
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
            action->show_cursor = step->c != 0;
            return true;
        case LANDING_CHOICE:
            action->fragment = (uint8_t)step->a;
            action->portrait = step->b;
            action->show_cursor = true;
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
            fdps_save_remove_item(&next, slot);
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
        set_field_strategy(snapshot, action->strategy_actor, action->strategy_actor + 1u, action->strategy_mode);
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
            set_field_strategy(snapshot, followup->release_first, followup->release_end, 0);
            set_field_strategy(snapshot, followup->release_second_first, followup->release_second_end, 0);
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

static bool decode_field_arrival(const fdps_session *session, fdps_field_event code, unsigned mode,
                                 fdps_field_event_action *action) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    *action = (fdps_field_event_action){.code = code};
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_landings); ++i) {
        const fdps_field_landing *landing = &k_fdps_field_landings[i];
        if (landing->stage != snapshot->header.stage || landing->event != code || landing->mode != mode)
            continue;
        action->landing = landing;
        return true;
    }
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_arrival_sequences); ++i) {
        const fdps_field_arrival_sequence *arrival = &k_fdps_field_arrival_sequences[i];
        if (arrival->stage != snapshot->header.stage || arrival->event != code) continue;
        if (!snapshot->terrain_state[arrival->state_byte])
            *action = (fdps_field_event_action){.code = code, .fragment = arrival->dialogue,
                .group_before = arrival->group_before, .group = arrival->group_after,
                .focus_cell = {arrival->focus_x, arrival->focus_y},
                .next_focus_cell = {arrival->next_focus_x, arrival->next_focus_y},
                .focus_frames = arrival->focus_frames, .next_focus_frames = arrival->focus_frames,
                .arrival_sequence = arrival, .spawn_us = arrival->spawn_us};
        return true;
    }
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_arrival_strategies); ++i) {
        const fdps_field_arrival_strategy *strategy = &k_fdps_field_arrival_strategies[i];
        if (strategy->stage != snapshot->header.stage || strategy->event != code) continue;
        action->arrival_strategy = strategy;
        return true;
    }
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_arrival_scripts); ++i) {
        const fdps_field_arrival_script *arrival = &k_fdps_field_arrival_scripts[i];
        if (arrival->stage != snapshot->header.stage || arrival->event != code) continue;
        if (!snapshot->terrain_state[arrival->state_byte]) {
            action->script = arrival->script;
            action->arrival_script = arrival;
        }
        return true;
    }
    for (size_t i = 0; i < SDL_arraysize(k_fdps_field_arrival_departures); ++i) {
        const fdps_field_arrival_departure *arrival = &k_fdps_field_arrival_departures[i];
        if (arrival->stage != snapshot->header.stage || arrival->event != code) continue;
        action->arrival_departure = arrival;
        return true;
    }
    return SDL_SetError("Original cell event %d needs a handler", (int)code);
}

/* sub_2E030 @0x2e030 按移动模式匹配。命中的编号覆盖调用者暂存的事件。 */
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
    if (decode_field_arrival(session, (fdps_field_event)event[0], mode, action)) return true;
    return SDL_SetError("Original cell event %u needs a handler at (%u,%u)",
                        (unsigned)event[0], (unsigned)cell.x, (unsigned)cell.y);
}

bool fdps_session_field_walk_event(const fdps_session *session, fdps_field_event_action *action) {
    *action = (fdps_field_event_action){.code = FDPS_FIELD_EVENT_DONE};
    const fdps_saved_cell *cells;
    const size_t length = fdps_session_route_cells(session, &cells);
    /* sub_2D360 @0x2d360 逐格写入模式 0 的最后一次命中。路径从目标到起点保存。 */
    for (size_t i = 0; i + 1 < length; ++i) {
        if (!fdps_session_field_arrival(session, cells[i], 0, action)) return false;
        if (action->code != FDPS_FIELD_EVENT_DONE) break;
    }
    return true;
}

static bool apply_field_arrival(fdps_session *session, unsigned index, fdps_saved_cell target,
                                fdps_field_event_action *arrival) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    fdps_saved_unit *mover = &snapshot->actors[index];
    if (arrival->landing) {
        if (!prepare_field_landing(session, index, arrival)) return false;
        if (arrival->landing) {
            const fdps_saved_cell origin = mover->cell;
            mover->cell = target;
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
        mover->cell = target;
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
        if (index >= departure->first && index < departure->end) {
            ++snapshot->terrain_state[departure->state_byte];
            arrival->fragment = (uint8_t)(departure->dialogue_first + index - departure->first);
            arrival->departure_actor = (uint8_t)index;
        } else arrival->arrival_departure = NULL;
    }
    return true;
}

/* sub_14AB0 @0x14d17 只分派行军路径的模式 0 事件，完成后才写入行动标记。 */
bool fdps_session_commit_field_march(fdps_session *session, fdps_field_event_action *arrival) {
    if (!fdps_session_can_commit_wait(session)) return SDL_SetError("This field move cannot be committed");
    const fdps_scene_route *route = session->route;
    if (!fdps_session_field_walk_event(session, arrival) || !recheck_route(session) ||
        !apply_field_arrival(session, route->actor_index, route->target, arrival)) return false;
    const bool defer = arrival->fragment || arrival->script || arrival->focus_frames;
    if (defer) arrival->actor_after = (uint8_t)(route->actor_index + 1);
    commit_route(session, !defer);
    return true;
}

/* sub_15470 @0x15839 在指令提交后分派。模式 1 命中覆盖移动中记录的模式 0 编号。 */
bool fdps_session_begin_field_landing(fdps_session *session, unsigned index, fdps_field_event walk_event,
                                      fdps_field_event_action *action) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (session->pending || session->route || index >= snapshot->header.actor_count ||
        !(snapshot->actors[index].flags & FDPS_SAVED_UNIT_ACTED))
        return SDL_SetError("Landing event requires a committed actor");
    const fdps_saved_cell target = snapshot->actors[index].cell;
    if (!fdps_session_field_arrival(session, target, 1, action)) return false;
    if (action->code == FDPS_FIELD_EVENT_DONE && walk_event != FDPS_FIELD_EVENT_DONE &&
        !decode_field_arrival(session, walk_event, 0, action)) return false;
    return apply_field_arrival(session, index, target, action);
}

/* sub_10010 @0x10337 复制宝箱掉落记录，满包仍开箱。更新图块成功后才写单位和行动位。 */
static bool commit_ai_chest(fdps_session *session) {
    const fdps_scene_route *route = session->route;
    if (!fdps_session_can_commit_wait(session) || !recheck_route(session)) return false;
    const unsigned chest = route->chest - 1u;
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    fdps_saved_unit *actor = &snapshot->actors[route->actor_index];
    const bool rest = field_wait_recovers(session, actor);
    if (actor->byte_3d != chest || snapshot->terrain_state[chest]) return SDL_SetError("AI chest target changed");
    if (!fdps_resume_set_terrain_state(&session->active, session->disc, chest, 1)) return false;
    const uint8_t *loot = snapshot->stage_metadata + 83 + 3 * chest;
    if (loot[0] < 2) {
        SDL_memcpy(actor->bytes_27_36 + (0x31 - 0x27), loot, 3);
        const unsigned slot = first_empty_item_slot(actor);
        if (!loot[0] && slot < FDPS_SAVED_ITEM_SLOTS) actor->items[slot] = (fdps_saved_item){.id = loot[1]};
    }
    actor->bytes_27_36[0x34 - 0x27] = 7;
    if (rest) restore_field_wait_hp(actor);
    commit_route(session, true);
    return true;
}

bool fdps_session_commit_field_ai_wait(fdps_session *session, fdps_field_event_action *arrival) {
    const fdps_scene_route *route = session->route;
    if (route && route->chest) {
        if (!commit_ai_chest(session)) return false;
        *arrival = (fdps_field_event_action){.code = FDPS_FIELD_EVENT_DONE, .opened_chest = true};
        return true;
    }
    *arrival = (fdps_field_event_action){.code = FDPS_FIELD_EVENT_DONE};
    bool restored_hp;
    if (!route || route->command_side == FDPS_PLAYER_SIDE || fdps_session_field_ai_exits(session))
        return fdps_session_commit_field_wait(session, &restored_hp);
    /* sub_10010 @0x1071f 用落点的模式 1 覆盖沿途模式 0，未命中时保留沿途最后一个事件。
     * @0x10745 写行动位后，敌军两轮 sub_12960 @0x12a22、@0x12ad9 和同盟 sub_12B20
     * @0x12bd6 都分派该编号。提交后路线已释放，先保存行动者与目标格。 */
    const unsigned index = route->actor_index;
    const fdps_saved_cell target = route->target;
    if (!fdps_session_field_arrival(session, target, 1, arrival) ||
        (arrival->code == FDPS_FIELD_EVENT_DONE && !fdps_session_field_walk_event(session, arrival)) ||
        !fdps_session_commit_field_wait(session, &restored_hp)) return false;
    return apply_field_arrival(session, index, target, arrival);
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
    /* sub_126B0 @0x1271f 给 sub_11460 模式 2 的第四参数固定压入 0。
     * @0x114dd 因此只看非零阵营，友军通常选中自己而不走动。
     * 后续 sub_127C0 @0x127c0 才按行动者的实际阵营筛选格距最近的目标。 */
    route->planning_ns += (uint64_t)snapshot->header.actor_count * ROUTE_TARGET_SLOT_NS;
    const fdps_saved_unit *weighted = NULL, *closest = NULL;
    unsigned cost = UINT_MAX, distance = UINT_MAX;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        if (unit->flags & FDPS_SAVED_UNIT_ABSENT) continue;
        int at = route_index(reach, unit->cell.x, unit->cell.y);
        if (at < 0) continue;
        if (unit->side != 0 && reach->nodes[at].previous >= 0 && reach->nodes[at].cost < cost) {
            cost = reach->nodes[at].cost;
            weighted = unit;
        }
        if (!hostile_sides(actor->side, unit->side)) continue;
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

/* sub_12550 @0x12550：同一职业判断用于地震评分和命中后的伤害免疫。 */
static bool earthquake_immune(unsigned id, const fdps_saved_unit *unit) {
    return (id == 10 || id == 11) && fdps_has_id(terrain_exempt_classes, sizeof(terrain_exempt_classes), unit->class_id);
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
    if (earthquake_immune(id, unit)) return 0;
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

/* sub_1A4C0 @0x1a4c0 先分流地图法术，决斗中的部分招式另读 S 段背景动画。 */
static bool spell_always_on_map(unsigned id) {
    return fdps_has_id(map_spells, sizeof(map_spells), id);
}

/* sub_1A4C0 @0x1a747 给一组战斗法术增加 S 段，持续到最后一个目标受击结束。 */
bool fdps_spell_has_backdrop(unsigned id) {
    return fdps_has_id(backdrop_spells, sizeof(backdrop_spells), id);
}

static bool field_spell_supported(unsigned id, unsigned area) {
    return (area <= 3 && (fdps_has_id(damage_spells, sizeof(damage_spells), id) || fdps_spell_has_backdrop(id))) ||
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
    /* 13 号为敌军法术，原盘仅有 E 阵营的四段动画。 */
    if (id == 13 || !field_spell_supported(id, spell.area) || (!spell.range && !spell_always_on_map(id)))
        return SDL_SetError("Original spell %u uses a different battle presentation", id);
    field_damage_spell *cast = SDL_calloc(1, sizeof(*cast));
    if (!cast) return SDL_OutOfMemory();
    /* sub_27C20 @0x27faf：零射程时以施法者为中心着色，模式 4/5 不将镜头移向第一个目标。 */
    const unsigned aim = spell.range ? spell.range : spell.area;
    if (!build_target_reach(scene, route->target, aim, &route->attack_reach)) {
        SDL_free(cast);
        return false;
    }
    cast->choice = (fdps_field_spell_choice){.cell = route->target, .id = id, .parameters = spell};
    route->field_spell = cast;
    route->attack_weapon = (fdps_weapon_range){.maximum = (uint8_t)aim};
    for (unsigned i = 0; spell.range && i < scene->snapshot.header.actor_count; ++i) {
        const fdps_saved_unit *target = &scene->snapshot.actors[i];
        const fdps_saved_cell cell = target_position(session, i);
        if (actor_on_grid(target, &scene->detail) && table_side_matches(spell.side_mode, target->side) &&
            in_attack_range(route->attack_weapon, route->attack_reach, route->target, cell))
            route->targets[route->target_count++] = (uint8_t)i;
    }
    route->selected_target = 0;
    return true;
}

bool fdps_session_spell_needs_destination(const fdps_session *session) {
    const fdps_field_spell_choice *choice = fdps_session_field_spell(session);
    return choice && choice->id == 21 && !session->route->field_spell->has_destination;
}

/* sub_2B4F0 的模式 6 在整张地图选空格，按受术者的职业查 PROMAP.DAT。 */
static bool teleport_destination(const fdps_session *session, fdps_saved_cell cell) {
    const fdps_scene_route *route = session->route;
    const fdps_resume_state *scene = &session->active;
    if (!cell_in_base_map(scene, cell) || !scene->has_movement_costs) return false;
    for (unsigned i = 0; i < scene->snapshot.header.actor_count; ++i) {
        const fdps_saved_unit *unit = &scene->snapshot.actors[i];
        const fdps_saved_cell occupied = target_position(session, i);
        if (!(unit->flags & FDPS_SAVED_UNIT_ABSENT) && occupied.x == cell.x && occupied.y == cell.y) return false;
    }
    const fdps_saved_unit *target = &scene->snapshot.actors[route->field_spell->choice.targets[0]];
    const fdps_tile_attribute *attr = fdps_resume_attribute_at(&scene->layers[0], cell.x, cell.y);
    return attr && target->class_id < FDPS_MOVEMENT_CLASS_COUNT && attr->bytes_1_3[1] < FDPS_MOVEMENT_TERRAIN_COUNT &&
           scene->movement_costs[target->class_id][attr->bytes_1_3[1]] < 20;
}

/* sub_27C20 @0x27f1a 对选中的中心格重新搜索作用范围。 */
bool fdps_session_select_field_spell(fdps_session *session, fdps_saved_cell center) {
    if (!can_commit_route(session) || !session->route->field_spell) return false;
    fdps_scene_route *route = session->route;
    field_damage_spell *cast = route->field_spell;
    if (fdps_session_spell_needs_destination(session)) {
        if (!teleport_destination(session, center)) return false;
        cast->destination = center;
        cast->has_destination = true;
        return true;
    }
    if (!fdps_session_attack_reachable(session, center.x, center.y)) return false;
    if (cast->charged || cast->choice.count) return false;
    const fdps_resume_state *scene = &session->active;
    const fdps_spell_parameters spell = cast->choice.parameters;
    if (spell.range >= FDPS_ATTACK_AXIAL_RANGE) {
        /* sub_27C20 @0x27eb2 与道具使用同一条射线，按距离排列目标。 */
        cast->choice.count = field_ray_targets(session, center, cast->choice.targets);
        cast->choice.cell = center;
        return cast->choice.count != 0;
    }
    if (!spell.range) center = route->target;
    fdps_scene_route *area;
    if (!build_target_reach(scene, center, spell.area, &area)) return false;
    for (unsigned i = 0; i < scene->snapshot.header.actor_count; ++i) {
        const fdps_saved_unit *unit = &scene->snapshot.actors[i];
        const fdps_saved_cell cell = target_position(session, i);
        if (actor_on_grid(unit, &scene->detail) && table_side_matches(spell.side_mode, unit->side) &&
            reachable_cell(area, cell))
            cast->choice.targets[cast->choice.count++] = (uint8_t)i;
    }
    free_route(area);
    cast->choice.cell = center;
    if (cast->choice.id == 21 && (cast->choice.count != 1 || cast->choice.targets[0] == route->actor_index))
        cast->choice.count = 0;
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
    if (cast->choice.id == 21 && (!cast->has_destination || !teleport_destination(session, cast->destination)))
        return SDL_SetError("The teleport spell needs a vacant destination");
    const fdps_saved_unit *caster = &session->active.snapshot.actors[session->route->actor_index];
    const unsigned current = fdps_save_unit_mp(caster), cost = cast->choice.parameters.mp_cost;
    if (current < cost || !fdps_save_unit_hp(caster) || caster->bytes_27_36[0])
        return SDL_SetError("The original caster cannot spend MP");
    const uint8_t mode = cast->choice.parameters.side_mode;
    const uint8_t target_side = caster->side == ENEMY_SIDE ? (uint8_t)!mode : mode;
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    const bool ray = caster->side == FDPS_PLAYER_SIDE && cast->choice.parameters.range >= FDPS_ATTACK_AXIAL_RANGE;
    if (ray) {
        uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
        if (field_ray_targets(session, cast->choice.cell, targets) != cast->choice.count ||
            SDL_memcmp(targets, cast->choice.targets, cast->choice.count))
            return SDL_SetError("The original spell ray changed before the cast");
    }
    for (unsigned i = 0; i < cast->choice.count; ++i) {
        const unsigned target = cast->choice.targets[i];
        if (target >= snapshot->header.actor_count || (!ray && i && target <= cast->choice.targets[i - 1]))
            return SDL_SetError("The original spell target list changed");
        const fdps_saved_unit *unit = &snapshot->actors[target];
        if (!table_side_matches(target_side, unit->side) || unit->flags & FDPS_SAVED_UNIT_ABSENT || !fdps_save_unit_hp(unit) ||
            unit->class_id >= FDPS_MOVEMENT_CLASS_COUNT)
            return SDL_SetError("Unit %u cannot receive the original spell", target);
    }
    char key[24];
    SDL_snprintf(key, sizeof(key), "spell_intro.%u", cast->choice.id);
    cast->intro_flow = fd2_static_flow_find(k_field_item_flows, FD2_FIELD_ITEM_FLOW_COUNT, key);
    if (cast->intro_flow) {
        cast->intro_pc = cast->intro_flow->entry;
        session->route->quake_draws = 0;
    }
    SDL_snprintf(key, sizeof(key), "spell_effect.%u", cast->choice.id);
    cast->effect_flow = fd2_static_flow_find(k_field_item_flows, FD2_FIELD_ITEM_FLOW_COUNT, key);
    if (cast->effect_flow) cast->effect_pc = cast->effect_flow->entry;
    cast->mp = (uint16_t)(current - cost);
    cast->charged = true;
    *mp = cast->mp;
    return true;
}

bool fdps_session_field_spell_intro(const fdps_session *session) {
    return session->route && session->route->field_spell && session->route->field_spell->intro_flow;
}

/* sub_28320 @0x28320 先投命中，再检查地震免疫。sub_28460 @0x28460 返回浮字用的完整伤害。 */
static bool roll_field_spell_damage(fdps_session *session, unsigned target, uint16_t *hp, unsigned *amount) {
    if (!hp || !amount || !fdps_session_field_spell(session)) return SDL_SetError("No original spell is pending");
    fdps_scene_route *route = session->route;
    field_damage_spell *cast = route->field_spell;
    if (!cast->charged || cast->intro_flow || cast->resolved == cast->choice.count || target != cast->choice.targets[cast->resolved])
        return SDL_SetError("Original spell targets must resolve in their selected order");
    const fdps_saved_unit *actors = session->active.snapshot.actors;
    const fdps_saved_unit *unit = &actors[target];
    const fdps_spell_parameters spell = cast->choice.parameters;
    const uint16_t before = fdps_save_unit_hp(unit);
    uint32_t random_state = session->field_random_state;
    unsigned damage = 0;
    if (fdps_field_random(&random_state) % 100u < spell.hit_chance && !earthquake_immune(cast->choice.id, unit)) {
        const uint32_t base = spell_damage_base(&session->active, spell.power, &actors[route->actor_index], unit);
        damage = base * 9 / 10 + base * (fdps_field_random(&random_state) % 100u) / 1000;
    }
    const uint16_t remaining = (uint16_t)(before - SDL_min(before, damage));
    /* sub_28460 @0x28460 先累加敌人的经验基值，幸存时按受损比例计入。 */
    if (damage && actors[route->actor_index].side == FDPS_PLAYER_SIDE && unit->side == ENEMY_SIDE) {
        unsigned reward;
        if (!fdps_resume_enemy_reward(session->disc, session->active.snapshot.header.stage, unit->icon_id, &reward)) return false;
        reward *= unit->level;
        const uint16_t max_hp = fdps_save_unit_max_hp(unit);
        if (remaining) {
            if (!max_hp) return SDL_SetError("Target unit has zero maximum HP");
            reward = reward * damage / max_hp;
        }
        cast->experience += reward;
    }
    /* sub_28EE0 @0x28ee0 在非零伤害后依次判定中毒、行动限制、禁咒，已有状态也可刷新。 */
    if (damage && cast->choice.id == 13) {
        for (unsigned i = 0; i < SDL_arraysize(cast->status[0]); ++i) {
            if (fdps_field_random(&random_state) % 100u < 20 && !status_spell_immune(unit))
                cast->status[cast->resolved][i] = (uint8_t)(2 + fdps_field_random(&random_state) % 2u);
        }
    }
    session->field_random_state = random_state;
    *hp = cast->hp[cast->resolved++] = remaining;
    *amount = damage;
    return true;
}

bool fdps_session_roll_field_spell_hit(fdps_session *session, unsigned target, uint16_t *hp, bool *hit) {
    unsigned amount;
    if (!hit || !roll_field_spell_damage(session, target, hp, &amount)) return false;
    *hit = amount != 0;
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

bool fdps_session_map_spell_pending(const fdps_session *session) {
    return session->route && session->route->field_spell && session->route->field_spell->effect_flow;
}

/* sub_28F70 @0x28f70 每轮依序投所有目标，sub_24D70 @0x24d70 仅重算获加成者。 */
static bool boost_spell_targets(fdps_session *session, field_damage_spell *cast, unsigned stat,
                                fdps_map_spell_result *results) {
    fdps_saved_unit changed[FDPS_SAVE_ACTOR_CAPACITY];
    uint8_t slots[FDPS_SAVE_ACTOR_CAPACITY];
    unsigned count = 0, experience = 0;
    uint32_t seed = session->field_random_state;
    for (unsigned i = 0; i < cast->choice.count; ++i) {
        const unsigned slot = cast->choice.targets[i];
        fdps_saved_unit unit = session->active.snapshot.actors[slot];
        uint8_t *duration = stat == 0 ? &unit.attack_boost : stat == 1 ? &unit.defense_boost : &unit.accuracy_boost;
        if (fdps_field_random(&seed) % 100u >= cast->choice.parameters.hit_chance || *duration) continue;
        *duration = (uint8_t)(2 + fdps_field_random(&seed) % 2u);
        results[i] = (fdps_map_spell_result){stat, FDPS_MAP_SPELL_BOOST};
        experience += 10u * unit.level;
        slots[count] = (uint8_t)slot;
        changed[count++] = unit;
    }
    if (count && !fdps_resume_refresh_combat_stats_batch(session->disc, changed, count)) return false;
    for (unsigned i = 0; i < count; ++i) session->active.snapshot.actors[slots[i]] = changed[i];
    session->field_random_state = seed;
    cast->experience += experience;
    return true;
}

static bool advance_map_spell_effect(fdps_session *session, field_damage_spell *cast, fdps_map_spell_result *results) {
    const fd2_static_flow_node *node = fd2_static_flow_at(cast->effect_flow, cast->effect_pc);
    if (!node) return SDL_SetError("Missing original map spell effect");
    SDL_memset(results, 0, cast->choice.count * sizeof(*results));
    fdps_saved_unit *actors = session->active.snapshot.actors;
    if (!strcmp(node->op, "boost_targets")) {
        if (!boost_spell_targets(session, cast, (unsigned)node->args[0], results)) return false;
    } else if (!strcmp(node->op, "teleport_target")) {
        if (!cast->has_destination || !teleport_destination(session, cast->destination))
            return SDL_SetError("Original teleport destination is occupied or impassable");
        actors[cast->choice.targets[0]].cell = cast->destination;
        results[0].kind = FDPS_MAP_SPELL_MOVE;
    } else if (!strcmp(node->op, "repeat_target_saf")) {
        results[0].kind = FDPS_MAP_SPELL_REPEAT;
    } else if (!strcmp(node->op, "end")) {
        for (unsigned i = 0; i < cast->choice.count; ++i)
            cast->hp[i] = fdps_save_unit_hp(&actors[cast->choice.targets[i]]);
        cast->resolved = cast->choice.count;
        cast->effect_flow = NULL;
        return true;
    } else return SDL_SetError("Unknown map spell effect %s", node->op);
    cast->effect_started = true;
    cast->effect_pc = fd2_static_flow_edge(cast->effect_flow, node, FD2_FLOW_NEXT);
    return cast->effect_pc >= 0;
}

/* sub_288F0 @0x288f0 在效果 SAF 后按目标槽位结算，再统一播放浮字。 */
bool fdps_session_resolve_map_spell(fdps_session *session, fdps_map_spell_result results[FDPS_SAVE_ACTOR_CAPACITY]) {
    if (!results || !fdps_session_spell_on_map(session)) return SDL_SetError("A field spell and result buffer are required");
    field_damage_spell *cast = session->route->field_spell;
    if (!cast->charged || cast->intro_flow || cast->resolved) return SDL_SetError("Original spell is not ready to resolve");
    if (cast->effect_flow) return advance_map_spell_effect(session, cast, results);
    const unsigned id = cast->choice.id;
    /* 群体回复先核对所有目标，再依原顺序投随机数和累计经验。 */
    const bool healing = (id >= 14 && id <= 16) || id == 33;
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
                const unsigned index = id == 17 ? 2u : id - 18;
                cast->status[i][index] = (uint8_t)(2 + fdps_field_random(&session->field_random_state) % 2u);
                cast->experience += 10u * unit->level;
            } else show.kind = FDPS_MAP_SPELL_MISS;
        } else if (id == 24) {
            if (unit->poison_turns || unit->action_lock || unit->bytes_27_36[0]) show.kind = FDPS_MAP_SPELL_CURE;
        } else if (id != 22) {
            uint16_t hp;
            unsigned damage;
            if (!roll_field_spell_damage(session, slot, &hp, &damage)) return false;
            results[i] = (fdps_map_spell_result){damage, damage ? FDPS_MAP_SPELL_DAMAGE : FDPS_MAP_SPELL_MISS};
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
        case 13: case 17: case 18: case 19:
            if (cast->status[i][0]) unit->poison_turns = cast->status[i][0];
            if (cast->status[i][1]) unit->action_lock = cast->status[i][1];
            if (cast->status[i][2]) unit->bytes_27_36[0] = cast->status[i][2];
            break;
        case 22: unit->flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED; break;
        case 24: unit->poison_turns = unit->action_lock = unit->bytes_27_36[0] = 0; break;
        default: break;
        }
    }
    /* sub_10010 @0x106b4 的模式 11 在施法和倒地结算后，再从当前地图选一次普攻。 */
    session->field_attack_actor = route->actor_index + 1;
    session->field_ai_after_spell = route->field_ai_followup;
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
                const bool eligible = axial ? (unit->side == ENEMY_SIDE) == (side != 0) : table_side_matches(side, unit->side);
                if ((unit->flags & FDPS_SAVED_UNIT_ABSENT) || !eligible) continue;
                unsigned hp = fdps_save_unit_hp(unit), maximum = fdps_save_unit_max_hp(unit);
                unsigned score = item.effect == 30 ? (item.power >= 0 && hp <= (unsigned)item.power ? 18u : 8u) :
                                 hp <= maximum / 3u ? 8u : hp <= maximum / 2u ? 3u : 0;
                if (item.effect == FDPS_FIELD_CURE_HP && (unit->bytes_27_36[13] & 0x80u)) score *= 3;
                scores[i] = (uint8_t)score;
                total += score;
            }
        }
        const bool can_choose = total >= 6 && total > choice->score;
        if (can_choose && !axial && item.area >= FDPS_ATTACK_AXIAL_RANGE)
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
                if (can_choose) {
                    uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
                    unsigned count = fdps_resume_ray_targets(scene, actor->cell, center, item.range - FDPS_ATTACK_AXIAL_RANGE,
                                                            side != 0, targets);
                    unsigned score = 0;
                    for (unsigned i = 0; i < count; ++i) score += scores[targets[i]];
                    if (score >= 6 && score > choice->score)
                        *choice = (field_ai_item){item, center, score, (unsigned)slot, count, side, targets[0]};
                }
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
    /* sub_12230 @0x12230 在传播前用 sub_10B90 标记控制区，列出落点前再用 sub_118F0 排除占用格。
     * SDL 建路时合并了这两遍单位扫描，原版在评分期间仍分别耗时。 */
    route->planning_ns += 2 * (uint64_t)snapshot->header.actor_count * ROUTE_TARGET_SLOT_NS;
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
                                  fdps_scene_route *route, const field_ai_item *choice, fdps_item_shot *shot) {
    const fdps_saved_item source = actor->items[choice->slot];
    /* sub_27180 @0x27180 同盟在 0x2720b 沿用物品的阵营字段。敌军在 0x271f9
     * 等处分支取反。select_field_ai_item 已按 sub_13040 的同一规则选过目标。 */
    if (choice->item.range > FDPS_ATTACK_AXIAL_RANGE && choice->item.effect == FDPS_FIELD_RAY_DAMAGE &&
        choice->item.power > 0 && !choice->item.area && actor->side != FDPS_PLAYER_SIDE) {
        const int range = choice->item.range - FDPS_ATTACK_AXIAL_RANGE;
        const int x = actor->cell.x + range * ((int)choice->cell.x - actor->cell.x);
        const int y = actor->cell.y + range * ((int)choice->cell.y - actor->cell.y);
        /* sub_27180 @0x27360..0x2744d 把 MPL 文件头的前两个字 0x504d、0x004c
         * 当作光标上限。光标可以越过地图，镜头和命中检测仍各自使用真实尺寸。
         * 原版射程内的横坐标可放进单字节，纵坐标上限为 75。 */
        const fdps_saved_cell end = {(uint8_t)SDL_clamp(x, 0, UINT8_MAX), (uint8_t)SDL_clamp(y, 0, 0x4c - 1)};
        trace_route(route, actor->cell, false);
        if (shot && choice->count == 1) {
            *shot = (fdps_item_shot){route->actor_index, choice->target, source.id, (unsigned)choice->item.power, end};
            set_targets(route, &choice->target, 1);
            return true;
        }
        if (shot) return SDL_SetError("Original scripted AI ray is unresolved for item %u", (unsigned)source.id);
        uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
        const unsigned count = fdps_resume_ray_targets(scene, actor->cell, choice->cell, range, choice->side != 0, targets);
        if (!count || count != choice->count || targets[0] != choice->target)
            return SDL_SetError("Original AI ray target changed for item %u", (unsigned)source.id);
        route->item_flow = fd2_static_flow_find(k_field_item_flows, FD2_FIELD_ITEM_FLOW_COUNT, "damage.30");
        if (!route->item_flow) return SDL_SetError("Missing original AI ray damage flow");
        route->item_pc = route->item_flow->entry;
        route->item_slot = (uint8_t)choice->slot;
        route->item_flags = source.flags;
        route->item_id = source.id;
        route->attack_weapon.maximum = choice->item.range;
        route->field_item_center = choice->cell;
        route->field_item_ray_end = end;
        route->field_item_aimed = true;
        route->field_cure_kind = FDPS_FIELD_RAY_DAMAGE;
        route->field_cure_side = choice->side ? SPELL_SIDE_ENEMY : SPELL_SIDE_NON_ENEMY;
        route->field_cure_power = (uint16_t)choice->item.power;
        set_targets(route, targets, (uint8_t)count);
        return true;
    }
    if (choice->item.range >= FDPS_ATTACK_AXIAL_RANGE || choice->item.effect != FDPS_FIELD_CURE_HP ||
        choice->item.power < 0 || choice->item.area || choice->count != 1)
        return SDL_SetError("Original AI item action is unresolved for item %u", (unsigned)source.id);
    if (!build_target_reach(scene, choice->cell, choice->item.area, &route->attack_reach)) return false;
    trace_route(route, actor->cell, false);
    set_targets(route, &choice->target, 1);
    route->item_slot = (uint8_t)choice->slot;
    route->item_flags = source.flags;
    route->item_id = source.id;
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

/* sub_13E10 @0x13e10 从左上逐行查找属性为 0x20、DTL 编号相同的第一个宝箱。 */
static bool find_ai_chest(const fdps_resume_state *scene, unsigned index, fdps_saved_cell *cell) {
    const fdps_resume_layer *map = &scene->layers[0];
    if (scene->snapshot.terrain_state[index]) return false;
    for (unsigned y = 0; y < map->height; ++y) {
        for (unsigned x = 0; x < map->width; ++x) {
            if (scene->detail.cells[y * scene->detail.width + x] != index) continue;
            const fdps_tile_attribute *attr = fdps_resume_attribute_at(map, x, y);
            if (attr && (attr->flags & 0x60u) == 0x20u) {
                *cell = (fdps_saved_cell){(uint8_t)x, (uint8_t)y};
                return true;
            }
        }
    }
    return false;
}

/* sub_10010 @0x10602..0x1064d、@0x106b4..0x106f4 道具或法术后选普攻、追击或休息。 */
static bool select_ai_attack_or_pursuit(const fdps_session *session, const fdps_saved_unit *actor, fdps_scene_route *route) {
    unsigned grade = 0;
    return select_field_ai_attack(session, actor, route, &grade) &&
           (grade >= 6 || pursue_field_opponent(&session->active, actor, route, false));
}

bool fdps_session_continue_field_ai(fdps_session *session, uint64_t *work_ns) {
    if ((!session->field_ai_after_spell && !session->field_ai_after_item) ||
        !session->field_attack_actor || session->route || session->pending)
        return SDL_SetError("No original AI action to continue");
    const fdps_saved_unit *actor = &session->active.snapshot.actors[session->field_attack_actor - 1];
    fdps_scene_route *route = build_route(&session->active, actor, true);
    if (!route) return false;
    route->command_side = actor->side;
    if (!select_ai_attack_or_pursuit(session, actor, route)) {
        free_route(route);
        return false;
    }
    session->route = route;
    session->field_ai_after_spell = false;
    session->field_ai_after_item = false;
    session->field_attack_actor = 0;
    if (work_ns) *work_ns = route->planning_ns - route->pursuit_route_ns;
    return true;
}

/* sub_10760 @0x10834 按行扫描，等距离取靠后的可用格，已复活者也占格。 */
static bool nearest_revival_cell(const fdps_resume_state *scene, fdps_saved_cell origin, unsigned limit,
                                 fdps_saved_cell *result) {
    const fdps_resume_layer *map = &scene->layers[0];
    unsigned best = 255;
    bool found = false;
    for (unsigned y = 0; y < map->height; ++y) {
        for (unsigned x = 0; x < map->width; ++x) {
            const fdps_saved_cell cell = {(uint8_t)x, (uint8_t)y};
            const unsigned distance = cell_distance(origin, cell);
            if (distance > best) continue;
            const fdps_tile_attribute *attr = fdps_resume_attribute_at(map, x, y);
            if (!attr || attr->bytes_1_3[1] >= limit || fdps_resume_actor_at(scene, x, y)) continue;
            *result = cell;
            best = distance;
            found = true;
        }
    }
    return found || SDL_SetError("No open cell for the original enemy revival");
}

/* sub_10760 @0x10760 的扫描游标和演出属于当前首领行动。SAF 返回后才恢复 HP 和在场标志。 */
static bool step_revival_flow(fdps_resume_state *scene, fdps_scene_route *route) {
    fdps_field_story *story = &route->revival_flow;
    fdps_field_revival *step = &route->revival;
    fdps_active_snapshot *snapshot = &scene->snapshot;
    for (unsigned i = 0; i < story->flow->count; ++i) {
        const int pc = story->node;
        const fd2_static_flow_node *node = fd2_static_flow_at(story->flow, pc);
        if (!node) break;
        story->node = node->edges[FD2_FLOW_NEXT];
        const int32_t *args = node->args;
        if (!strcmp(node->op, "caster_icons")) {
            unsigned icon = snapshot->actors[route->actor_index].icon_id;
            story->node = node->edges[icon >= (unsigned)args[0] && icon <= (unsigned)args[1] ? FD2_FLOW_YES : FD2_FLOW_NO];
        } else if (!strcmp(node->op, "next_absent")) {
            unsigned slot = route->next_revival_slot;
            for (; slot < snapshot->header.actor_count; ++slot) {
                const fdps_saved_unit *unit = &snapshot->actors[slot];
                if ((unit->flags & FDPS_SAVED_UNIT_ABSENT) && (unit->icon_id == args[0] || unit->icon_id == args[1])) break;
            }
            step->target = slot;
            route->next_revival_slot = slot + 1;
            story->node = node->edges[slot < snapshot->header.actor_count ? FD2_FLOW_YES : FD2_FLOW_NO];
        } else if (!strcmp(node->op, "target_icon")) {
            story->node = node->edges[snapshot->actors[step->target].icon_id == args[0] ? FD2_FLOW_YES : FD2_FLOW_NO];
        } else if (!strcmp(node->op, "nearest_free")) {
            const fdps_saved_cell origin = {(uint8_t)args[0], (uint8_t)args[1]};
            if (!nearest_revival_cell(scene, origin, (unsigned)args[2], &step->cell)) {
                story->node = pc;
                return false;
            }
        } else if (!strcmp(node->op, "focus_target")) {
            step->phase = FDPS_REVIVAL_FOCUS;
            return true;
        } else if (!strcmp(node->op, "fade_white")) {
            step->phase = FDPS_REVIVAL_FLASH;
            step->brightness = (unsigned)args[0];
            step->delay_ms = (unsigned)args[1];
            return true;
        } else if (!strcmp(node->op, "poison_saf")) {
            step->phase = FDPS_REVIVAL_SAF;
            return true;
        } else if (!strcmp(node->op, "restore_unit")) {
            fdps_saved_unit *unit = &snapshot->actors[step->target];
            unit->cell = step->cell;
            unit->flags = 0;
            fdps_save_set_unit_hp(unit, fdps_save_unit_max_hp(unit));
        } else if (!strcmp(node->op, "end")) {
            story->flow = NULL;
            return true;
        } else break;
    }
    return SDL_SetError("Invalid original enemy revival flow");
}

const fdps_field_revival *fdps_session_field_revival(const fdps_session *session) {
    return session->route && session->route->revival_flow.flow ? &session->route->revival : NULL;
}

/* sub_10010 @0x10010 的追击、跟随、定点移动和无行动分支。 */
static bool plan_field_ai(fdps_session *session, unsigned index, bool priority, uint64_t *work_ns, fdps_item_shot *shot) {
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
    if (mode > 5 && mode != 7 && mode != 9 && mode != 10 && mode != 11)
        return SDL_SetError("Unresolved original AI mode %u for unit %u", mode, index);
    if (mode == 5 && (actor->byte_3d >= (FDPS_MAP_PREFIX_BYTES - 83) / 3 || !scene->detail.cells ||
                      scene->detail.width < scene->layers[0].width || scene->detail.height < scene->layers[0].height))
        return SDL_SetError("Invalid original AI chest index or map");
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
    if (mode == 11) {
        const fd2_static_flow *flow = numbered_flow(k_field_turn_flows, FD2_FIELD_TURN_FLOW_COUNT, "revival", mode);
        if (!flow) ok = SDL_SetError("Missing original AI revival flow");
        else {
            route->revival_flow = (fdps_field_story){flow, flow->entry};
            ok = step_revival_flow(&session->active, route);
        }
        if (ok && !route->revival_flow.flow) {
            ok = (priority || fdps_session_score_field_spell(session, index, &spell)) &&
                 (spell.score >= 6 ? prepare_field_ai_spell(actor, route, &spell) :
                                    select_ai_attack_or_pursuit(session, actor, route));
            route->field_ai_followup = route->field_spell != NULL;
        }
    } else if (mode == 10) {
        /* sub_10010 @0x105d9：先用评分达标的道具，再重新选普攻或按模式 1 追击。 */
        if (priority) route->planning_ns += item_work;
        else ok = select_field_ai_item(session, actor, &item, &item_work);
        if (ok && item.score >= 6) {
            ok = prepare_field_ai_item(scene, actor, route, &item, shot);
            route->field_ai_followup = ok;
        } else if (ok) ok = select_ai_attack_or_pursuit(session, actor, route);
    } else if (mode == 4 || mode == 7) {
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
                ok = prepare_field_ai_item(scene, actor, route, &item, shot);
            }
            if (ok && !route->target_count && !route->field_ai_wait_without_rest && !route->field_spell) {
                fdps_saved_cell chest;
                if (mode == 5 && find_ai_chest(scene, actor->byte_3d, &chest)) {
                    ok = approach_field_cell(scene, actor, route, chest);
                    if (ok && route->target.x == chest.x && route->target.y == chest.y)
                        route->chest = actor->byte_3d + 1;
                } else if (mode == 3 && leader) ok = approach_field_cell(scene, actor, route, leader->cell);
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

bool fdps_session_begin_field_ai(fdps_session *session, unsigned index, bool priority, uint64_t *work_ns) {
    return plan_field_ai(session, index, priority, work_ns, NULL);
}

bool fdps_session_advance_field_revival(fdps_session *session) {
    if (session->pending || !fdps_session_field_revival(session)) return SDL_SetError("No original revival to advance");
    fdps_scene_route *route = session->route;
    if (!step_revival_flow(&session->active, route)) return false;
    if (route->revival_flow.flow) return true;
    const unsigned caster = route->actor_index;
    release_route(session);
    return fdps_session_begin_field_ai(session, caster, false, NULL);
}

bool fdps_session_plan_script_item(const fdps_session *owner, const fdps_resume_state *scene,
                                   unsigned actor, unsigned side, fdps_item_shot *shot) {
    if (actor >= scene->snapshot.header.actor_count || side != scene->snapshot.actors[actor].side)
        return SDL_SetError("Invalid scripted AI actor %u or side %u", actor, side);
    /* 章序持有地图。评分使用战斗的规则和只读地图层，临时路线只在本次决策中持有。 */
    fdps_session planning = {.disc = owner->disc, .rule_options = owner->rule_options, .active = *scene};
    fdps_item_shot next = {0};
    bool ok = plan_field_ai(&planning, actor, false, NULL, &next);
    release_route(&planning);
    if (!ok) return false;
    if (!next.power) return SDL_SetError("Unresolved scripted AI action for actor %u", actor);
    *shot = next;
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

/* 伤害道具倒地结算结束前仍持有到 end 节点的路线，此时允许领取掉落资金或物品。 */
static bool route_blocks_loot(const fdps_session *session) {
    return session->route && !damage_item_node(session, "end");
}

bool fdps_session_adjust_funds(fdps_session *session, int32_t delta) {
    if (!delta || session->pending || route_blocks_loot(session) || !session->active.detail.cells)
        return SDL_SetError("Cannot adjust funds without a committed scene and a nonzero amount");
    return adjust_funds(session, delta, true);
}

/* sub_184F0 @0x184f0：宝箱由底图属性与 DTL 编号定位，奖励记录在 MAP 元数据中。 */
static bool field_chest_at(const fdps_session *session, const fdps_saved_unit *unit, fdps_saved_cell cell,
                           fdps_field_chest *chest) {
    const fdps_resume_state *active = &session->active;
    const fdps_resume_detail *detail = &active->detail;
    if (unit->side != FDPS_PLAYER_SIDE || (unit->flags & FDPS_SAVED_UNIT_ABSENT) || !fdps_save_unit_hp(unit) ||
        !detail->cells || cell.x >= detail->width || cell.y >= detail->height) return false;
    const fdps_tile_attribute *attr = fdps_resume_attribute_at(&active->layers[0], cell.x, cell.y);
    const unsigned terrain = attr ? attr->flags & 0x60u : 0;
    if (terrain != 0x20u && terrain != 0x40u) return false;
    const unsigned index = detail->cells[(size_t)cell.y * detail->width + cell.x];
    if (index >= FDPS_SAVE_TERRAIN_STATE_BYTES || active->snapshot.terrain_state[index]) return false;
    const uint8_t *reward = active->snapshot.stage_metadata + 83u + 3u * index;
    const int value = fdps_read_le_i16(reward + 1);
    if (reward[0] > 2 || (!reward[0] && (value < 0 || value >= FDPS_ITEM_COUNT || !active->has_item_table)))
        return false;
    /* sub_184F0 @0x188d8 调用 0x601c4 的事件表。仅接受本关已登记、可在
     * 收框后同步执行的策略事件。此处只查绑定，取消时不能修改任何单位。 */
    const fdps_field_arrival_strategy *strategy = NULL;
    if (reward[0] == 2) {
        fdps_field_event_action action;
        if (value < 0 || value >= 50 || !decode_field_arrival(session, (fdps_field_event)value, 0, &action))
            return false;
        strategy = action.arrival_strategy;
        if (!strategy || strategy->end > active->snapshot.header.actor_count ||
            strategy->second_end > active->snapshot.header.actor_count) return false;
    }
    *chest = (fdps_field_chest){.index = index, .value = value, .funds = reward[0] == 1,
        .strategy = strategy, .hidden = terrain == 0x40u,
        .full = !reward[0] && first_empty_item_slot(unit) == FDPS_SAVED_ITEM_SLOTS};
    return true;
}

bool fdps_session_field_chest(const fdps_session *session, unsigned actor, fdps_field_chest *chest) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    return !session->pending && !session->route && actor < snapshot->header.actor_count &&
        field_chest_at(session, &snapshot->actors[actor], snapshot->actors[actor].cell, chest);
}

void fdps_session_finish_field_chest(fdps_session *session, unsigned actor) {
    session->active.snapshot.actors[actor].flags |= FDPS_SAVED_UNIT_ACTED;
}

/* sub_33B80 @0x33b80 按 ITEM.DAT 买入并折价替换装备，sub_34000 @0x34000 卖出指定槽。 */
fdps_village_trade_result fdps_session_village_trade(const fdps_disc *disc, fdps_active_snapshot *party,
                                                     unsigned member, unsigned selection, bool sell,
                                                     bool trade_in, bool commit, int *price) {
    if (!price || member >= party->header.roster_count || member >= FDPS_SAVE_ROSTER_CAPACITY ||
        selection >= FDPS_ITEM_COUNT || (sell && trade_in)) {
        SDL_SetError("Invalid village trade selection");
        return FDPS_VILLAGE_TRADE_ERROR;
    }
    fdps_saved_unit *unit = &party->roster[member];
    if (sell && !fdps_save_item_occupied(unit, selection)) {
        SDL_SetError("Cannot sell an empty item slot");
        return FDPS_VILLAGE_TRADE_ERROR;
    }
    const unsigned id = sell ? unit->items[selection].id : selection;
    fdps_item_parameters item;
    if (!fdps_resume_read_item(disc, id, &item)) return FDPS_VILLAGE_TRADE_ERROR;
    fdps_village_equipment equipment = {.replace_slot = FDPS_SAVED_ITEM_SLOTS};
    if (!sell && !fdps_resume_village_equipment(disc, unit, &item, &equipment))
        return FDPS_VILLAGE_TRADE_ERROR;
    if (trade_in && equipment.replace_slot == FDPS_SAVED_ITEM_SLOTS) {
        SDL_SetError("No current equipment to trade in");
        return FDPS_VILLAGE_TRADE_ERROR;
    }
    *price = sell ? item.price * 3 / 4 : (int)item.price - (trade_in ? equipment.old_price * 3 / 4 : 0);
    const uint32_t funds = fdps_session_village_funds(party);
    if (!sell && !trade_in && first_empty_item_slot(unit) == FDPS_SAVED_ITEM_SLOTS) return FDPS_VILLAGE_TRADE_FULL;
    if (!sell && *price > 0 && ((uint32_t)*price > funds || funds > INT32_MAX)) return FDPS_VILLAGE_TRADE_FUNDS;
    if (!commit) return FDPS_VILLAGE_TRADE_READY;

    fdps_saved_unit next = *unit;
    if (sell) {
        fdps_save_remove_item(&next, selection);
    } else {
        /* sub_26070 @0x26070 清除同类装备的标志，再设置新物品的装备位。 */
        for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i)
            if (equipment.replace_mask & (1u << i)) next.items[i].flags = 0;
        if (trade_in) fdps_save_remove_item(&next, equipment.replace_slot);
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
        !fdps_save_item_occupied(&party->roster[sender], slot)) {
        SDL_SetError("Invalid village transfer selection");
        return FDPS_VILLAGE_TRADE_ERROR;
    }
    fdps_saved_unit *source = &party->roster[sender], *target = &party->roster[recipient];
    const unsigned space = first_empty_item_slot(target);
    if (space == FDPS_SAVED_ITEM_SLOTS) return FDPS_VILLAGE_TRADE_FULL;
    fdps_saved_unit next = *source;
    const fdps_saved_item item = {.id = source->items[slot].id};
    fdps_save_remove_item(&next, slot);
    if (!fdps_resume_refresh_combat_stats(disc, &next)) return FDPS_VILLAGE_TRADE_ERROR;
    if (source == target) next.items[first_empty_item_slot(&next)] = item;
    else target->items[space] = item;
    *source = next;
    return FDPS_VILLAGE_TRADE_READY;
}

bool fdps_session_unit_alive(const fdps_session *session, unsigned index, bool *alive) {
    const fdps_resume_state *scene = &session->active;
    if (session->pending || route_blocks_loot(session) || !scene->detail.cells || !scene->layers[0].tiles)
        return SDL_SetError("Unit events require a committed scene");
    if (scene->snapshot.header.actor_count > FDPS_SAVE_ACTOR_CAPACITY || index >= scene->snapshot.header.actor_count)
        return SDL_SetError("Unit index %u is outside the active snapshot", index);
    const fdps_saved_unit *unit = &scene->snapshot.actors[index];
    *alive = !(unit->flags & FDPS_SAVED_UNIT_ABSENT) && cell_in_base_map(scene, unit->cell) && fdps_save_unit_hp(unit);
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
    if ((!session->field_attack_actor && !damage_item_node(session, "end")) || session->pending ||
        route_blocks_loot(session) ||
        actor >= session->active.snapshot.header.actor_count || slot >= FDPS_SAVED_ITEM_SLOTS ||
        item >= FDPS_ITEM_COUNT || !session->active.has_item_table)
        return SDL_SetError("Invalid field item replacement");
    fdps_saved_unit *unit = &session->active.snapshot.actors[actor];
    if (unit->side != FDPS_PLAYER_SIDE || (unit->flags & FDPS_SAVED_UNIT_ABSENT) ||
        first_empty_item_slot(unit) != FDPS_SAVED_ITEM_SLOTS)
        return SDL_SetError("Field loot replacement needs a present player with a full inventory");
    fdps_saved_unit next = *unit;
    const bool dropped_equipped = (next.items[slot].flags & FDPS_SAVED_ITEM_EQUIPPED) != 0;
    fdps_save_remove_item(&next, slot);
    next.items[FDPS_SAVED_ITEM_SLOTS - 1] = (fdps_saved_item){.id = (uint8_t)item};
    if (dropped_equipped && !fdps_resume_refresh_combat_stats(session->disc, &next)) return false;
    *unit = next;
    return true;
}

/* sub_184F0 @0x18676、@0x18746、@0x188a1：领取后置开箱位，满包交换把弃置物留在箱内。 */
bool fdps_session_commit_field_chest(fdps_session *session, unsigned actor, int exchange_slot) {
    fdps_field_chest chest;
    if (!fdps_session_field_chest(session, actor, &chest) || exchange_slot < -1 ||
        exchange_slot >= FDPS_SAVED_ITEM_SLOTS || (exchange_slot >= 0) != chest.full)
        return SDL_SetError("Invalid field chest or inventory slot");
    fdps_resume_state *active = &session->active;
    fdps_saved_unit *unit = &active->snapshot.actors[actor];
    if (chest.strategy) {
        /* sub_370E0 @0x370e0 只改事件自己的状态位和策略低四位，保留原箱与地形。 */
        fdps_field_event_action event = {.code = (fdps_field_event)chest.value, .arrival_strategy = chest.strategy};
        return apply_field_arrival(session, actor, unit->cell, &event);
    }
    if (chest.full) {
        const unsigned replaced = unit->items[exchange_slot].id;
        /* 原版只压缩背包并写入新物品，保留队员已缓存的战斗属性。 */
        fdps_save_remove_item(unit, (unsigned)exchange_slot);
        unit->items[FDPS_SAVED_ITEM_SLOTS - 1] = (fdps_saved_item){.id = (uint8_t)chest.value};
        fdps_write_le16(active->snapshot.stage_metadata + 84u + 3u * chest.index, (uint16_t)replaced);
        return true;
    }
    if (chest.funds && !adjust_funds(session, chest.value, false)) return false;
    if (!fdps_resume_set_terrain_state(active, session->disc, chest.index, 1)) return false;
    if (chest.funds) return adjust_funds(session, chest.value, true);
    unit->items[first_empty_item_slot(unit)] = (fdps_saved_item){.id = (uint8_t)chest.value};
    return true;
}

bool fdps_session_has_acted_unit(const fdps_session *session) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        unsigned flags = snapshot->actors[i].flags;
        if ((flags & (FDPS_SAVED_UNIT_ABSENT | FDPS_SAVED_UNIT_ACTED)) == FDPS_SAVED_UNIT_ACTED) return true;
    }
    return false;
}

/* sub_183D0 @0x1849e 依次切换 CD、取样音效、战斗演出和地形栏。活动槽保留原字节的其余位。 */
bool fdps_session_toggle_field_setting(fdps_session *session, unsigned choice, uint8_t *value) {
    if (session->pending || session->route || !session->active.detail.cells || !value) return false;
    fdps_saved_active_header *header = &session->active.snapshot.header;
    uint8_t *options[] = {&header->cd_music, &header->wave_effects, &header->battle_animations, &header->show_terrain_info};
    if (choice >= SDL_arraysize(options)) return false;
    *options[choice] ^= 1;
    *value = *options[choice];
    return true;
}

bool fdps_session_can_save(const fdps_session *session, unsigned entry) {
    if (session->pending || session->field_attack_actor || route_locked(session->route) ||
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
