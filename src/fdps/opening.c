/* 空档开局依据 FDPS.EXE sub_20E90（LE VA 0x20e90）。
 * sub_23BC0 创建名册，sub_22750 / sub_22BE0 加载地图和部署槽。
 * sub_23830 / sub_232B0 按分组加入模板，sub_21650 从 ICONANI.VFS 执行序章。 */
#include "common/fs/asset_io.h"
#include "opening.h"
#include "opening_data.h"
#include "cel.h"
#include "icon_script.h"
#include "field_rng.h"
#include "map.h"
#include "fdps_motion.inc"
#include "vfs.h"
#include "common/static_flow.h"
#include "deployment_flows.inc"

#include <SDL3/SDL.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>

enum { FRIEND_BYTES = 24, GROWTH_BYTES = 11, ENEMY_BYTES = 10, ENEMY_COUNT = 91 };
enum { TILE = 24, FRAME_WALK_STEPS = 6, PALETTE_STEPS = 16 };
enum { WALK_DOWN, WALK_LEFT, WALK_UP, WALK_RIGHT, WALK_DIRECTIONS };

typedef struct {
    SDL_IOStream *file;
    fdps_vfs entries;
} opening_archive;

struct fdps_opening {
    const fdps_disc *disc;
    const fdps_victory_script *victory;
    opening_archive field, animation;
    uint8_t friends[FDPS_GROWTH_RECORD_COUNT][FRIEND_BYTES];
    uint8_t growth[FDPS_GROWTH_RECORD_COUNT][GROWTH_BYTES];
    uint8_t enemies[ENEMY_COUNT][ENEMY_BYTES];
    fdps_resume_state scene;
    const fdps_resume_state *dialogue_field;
    fdps_resume_state *script_field;
    fdps_cod positions;
    fdps_map_info map;
    unsigned icon_groups;
    char script_name[14];
    unsigned battle_stage, dialogue_fragment;
    bool clear_actions_after_chapter;
    uint8_t *script;
    size_t script_size, offset, command_offset;
    fdps_icon_command command;
    const fd2_static_flow *rooms;
    const fd2_static_flow_node *room_node;
    unsigned room_group;
    bool room_waiting;
    const fd2_static_flow *item_flow;
    const fd2_static_flow_node *item_node;
    fdps_item_shot shot;
    fdps_opening_motion item_motion;
    fdps_opening_ray ray;
    unsigned item_frame, damage;
    bool ray_visible;
    unsigned frame, frames;
    unsigned stage26_awards;
    bool stage26_sync;
    int camera_x, camera_y, cursor_x, cursor_y;
    int initial_x, initial_y, target_x, target_y, step_x, step_y;
    bool standalone, chapter, finished, failed;
};

#include "le_io.h"
#define word fdps_read_le16

static int16_t signed_word(int value) {
    uint16_t raw = (uint16_t)value;
    return (int16_t)(raw <= INT16_MAX ? raw : (int)raw - 0x10000);
}

static int signed_byte(uint8_t raw) {
    return raw <= INT8_MAX ? raw : (int)raw - 0x100;
}

static SDL_IOStream *install_file(const fdps_disc *disc, const char *name) {
    char *path = fdps_disc_hdd_path(disc, name);
    SDL_IOStream *file = path ? fd_open_asset(path) : NULL;
    SDL_free(path);
    if (!file) SDL_SetError("Cannot open installation %s", name);
    return file;
}

static bool open_archive(opening_archive *archive, const fdps_disc *disc, const char *name) {
    archive->file = install_file(disc, name);
    return archive->file && (fdps_vfs_open(&archive->entries, archive->file) == 0 ||
                             SDL_SetError("Invalid installation archive %s", name));
}

static void close_archive(opening_archive *archive) {
    fdps_vfs_close(&archive->entries);
    if (archive->file) SDL_CloseIO(archive->file);
}

static bool seek_entry(const opening_archive *archive, const fdps_vfs_entry *entry) {
    return entry->offset <= LONG_MAX && SDL_SeekIO(archive->file, (long)entry->offset, SDL_IO_SEEK_SET) >= 0;
}

static bool read_table(const opening_archive *archive, const char *name, void *bytes, size_t size) {
    const fdps_vfs_entry *entry = fdps_vfs_find(&archive->entries, name);
    if (entry && entry->size == size && seek_entry(archive, entry) &&
        SDL_ReadIO(archive->file, bytes, size) == size) return true;
    return SDL_SetError("Missing or invalid opening table %s", name);
}

static bool read_unit_tables(fdps_opening *opening) {
    opening_archive misc = {0};
    const bool ok = open_archive(&misc, opening->disc, "MISC.VFS") &&
                    read_table(&misc, "FRIAPRDA.DAT", opening->friends, sizeof(opening->friends)) &&
                    read_table(&misc, "FRILEVUP.DAT", opening->growth, sizeof(opening->growth)) &&
                    read_table(&misc, "ENEMYDAT.DAT", opening->enemies, sizeof(opening->enemies));
    close_archive(&misc);
    return ok;
}

static bool read_icon_groups(fdps_opening *opening) {
    SDL_IOStream *file = install_file(opening->disc, "ICON.CEL");
    if (!file) return false;
    Sint64 size = SDL_GetIOSize(file);
    fdps_cel_info icons;
    const bool ok = size > 0 && SDL_SeekIO(file, 0, SDL_IO_SEEK_SET) >= 0 &&
                    fdps_cel_inspect_file(&icons, file, (size_t)size) == 0 &&
                    icons.width == TILE && icons.height == TILE && icons.frames / 12 > 0;
    SDL_CloseIO(file);
    if (!ok) return SDL_SetError("Invalid opening ICON.CEL");
    opening->icon_groups = icons.frames / 12;
    return true;
}

static void unit_attributes(fdps_saved_unit *unit, fdps_base_stats stats, int hp, int mp) {
    fdps_save_set_unit_base_stats(unit, stats);
    fdps_save_set_unit_hp(unit, (uint16_t)hp);
    fdps_save_set_unit_max_hp(unit, (uint16_t)hp);
    fdps_save_set_unit_mp(unit, (uint16_t)mp);
    fdps_save_set_unit_max_mp(unit, (uint16_t)mp);
}

/* sub_23BC0 和 sub_232B0 共用角色基础值，模板可指定另一等级。 */
static void friend_attributes(const fdps_opening *opening, fdps_saved_unit *unit, unsigned id, int level) {
    const uint8_t *base = opening->friends[id], *growth = opening->growth[id];
    unit->byte_1f = base[0];
    unit->class_id = base[1];
    unit->movement_points = base[7];
    unit_attributes(unit, (fdps_base_stats){
        signed_word(level * growth[0] + word(base + 18)),
        signed_word(level * growth[2] + word(base + 20)),
        signed_word(level * growth[4] + word(base + 22)),
    }, (level - 1) * growth[6] + word(base + 3), (level - 1) * growth[8] + word(base + 5));
}

static fdps_saved_item carried_item(uint8_t id) {
    return (fdps_saved_item){id == UINT8_MAX ? FDPS_SAVED_ITEM_EMPTY : 0, id};
}

/* sub_23BC0 @0x23bc0 在名册末尾写入新成员，只覆盖原程序初始化的字段。 */
static bool recruit_member(fdps_opening *opening, unsigned id) {
    fdps_active_snapshot *party = &opening->scene.snapshot;
    if (id >= FDPS_GROWTH_RECORD_COUNT || party->header.roster_count >= FDPS_SAVE_ROSTER_CAPACITY)
        return SDL_SetError("Cannot recruit character %u into roster of %u", id, (unsigned)party->header.roster_count);
    const uint8_t *base = opening->friends[id];
    fdps_saved_unit *unit = &party->roster[party->header.roster_count];
    unit->flags = unit->byte_09 = unit->experience = 0;
    unit->icon_id = unit->character_id = (uint8_t)id;
    unit->attack_boost = unit->defense_boost = unit->accuracy_boost = 0;
    unit->poison_turns = unit->action_lock = unit->bytes_27_36[0] = 0;
    unit->side = 2;
    unit->level = base[2];
    unit->bytes_27_36[0x31 - 0x27] = UINT8_MAX;
    unit->items[0] = (fdps_saved_item){FDPS_SAVED_ITEM_EQUIPPED, base[12]};
    unit->items[1] = (fdps_saved_item){FDPS_SAVED_ITEM_EQUIPPED, base[13]};
    for (unsigned i = 0; i < 4; ++i) unit->items[i + 2] = carried_item(base[14 + i]);
    unit->items[6].flags = unit->items[7].flags = FDPS_SAVED_ITEM_EMPTY;
    SDL_memcpy(unit->learned_spells, base + 8, 4);
    unit->learned_spells[4] = 0;
    friend_attributes(opening, unit, id, unit->level);
    if (!fdps_resume_refresh_combat_stats(opening->disc, unit)) return false;
    ++party->header.roster_count;
    return true;
}

static bool set_icon(const fdps_opening *opening, fdps_resume_icons *icons, fdps_saved_unit *unit, unsigned actor) {
    if (unit->icon_id >= opening->icon_groups) return SDL_SetError("Invalid opening icon %u", (unsigned)unit->icon_id);
    unsigned slot = 0;
    while (slot < icons->count && icons->ids[slot] != unit->icon_id) ++slot;
    if (slot == icons->count) {
        if (slot >= FDPS_SAVE_ACTOR_CAPACITY) return SDL_SetError("Opening icon slots are exhausted");
        icons->ids[icons->count++] = unit->icon_id;
    }
    unit->cache_slot = icons->actor_slots[actor] = (uint8_t)slot;
    return true;
}

static bool occupied(const fdps_active_snapshot *snapshot, unsigned x, unsigned y) {
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        if (!(unit->flags & FDPS_SAVED_UNIT_ABSENT) && unit->cell.x == x && unit->cell.y == y) return true;
    }
    return false;
}

static bool placement(const fdps_resume_state *scene, const fdps_cod *positions, unsigned row,
                      bool fixed, fdps_saved_cell *cell) {
    fdps_cod_position position;
    if (fdps_cod_position_at(positions, row, &position) != 0) return SDL_SetError("Cannot read opening COD row %u", row);
    if (fixed) {
        if (position.x < 0 || position.x > UINT8_MAX || position.y < 0 || position.y > UINT8_MAX)
            return SDL_SetError("Opening COD position %u is outside coordinate range", row);
        *cell = (fdps_saved_cell){(uint8_t)position.x, (uint8_t)position.y};
        return true;
    }
    /* sub_232B0 @0x232b0 按行扫描。距离相同时取后读到的空位。 */
    const fdps_resume_layer *layer = &scene->layers[0];
    int nearest = UINT8_MAX;
    bool found = false;
    for (unsigned y = 0; y < layer->height && y <= UINT8_MAX; ++y) {
        for (unsigned x = 0; x < layer->width && x <= UINT8_MAX; ++x) {
            const fdps_tile_attribute *attr = fdps_resume_attribute_at(layer, x, y);
            if (!attr || attr->bytes_1_3[1] >= 5 || occupied(&scene->snapshot, x, y)) continue;
            int distance = abs((int)x - position.x) + abs((int)y - position.y);
            if (distance > nearest) continue;
            nearest = distance;
            *cell = (fdps_saved_cell){(uint8_t)x, (uint8_t)y};
            found = true;
        }
    }
    return found || SDL_SetError("No opening placement for COD row %u", row);
}

/* sub_232B0 @0x232b0。过场专用角色的属性取自原剧情同一模板的活动单位记录。 */
static bool scene_actor_attributes(unsigned map, unsigned index, fdps_saved_unit *unit) {
    for (size_t i = 0; i < SDL_arraysize(scene_actor_stats); ++i) {
        const fdps_scene_actor_stats *row = &scene_actor_stats[i];
        if (row->map != map || row->template_index != index || row->character != unit->character_id ||
            row->level != unit->level) continue;
        unit->byte_1f = row->byte_1f;
        unit->class_id = row->class_id;
        unit->movement_points = row->movement;
        unit_attributes(unit, (fdps_base_stats){row->attack, row->defense, row->accuracy}, row->hp, row->mp);
        return true;
    }
    return SDL_SetError("Unsupported template %u on map %u: character %u, level %u", index, map,
                        (unsigned)unit->character_id, (unsigned)unit->level);
}

static bool template_unit(const fdps_opening *opening, unsigned map, unsigned index, const uint8_t *entry,
                          fdps_saved_unit *unit) {
    const unsigned id = entry[1];
    const int level = entry[4];
    if (!level)
        return SDL_SetError("Unsupported opening template character %u, level %u", id, (unsigned)level);
    unit->icon_id = unit->character_id = (uint8_t)id;
    unit->side = entry[0];
    unit->level = (uint8_t)level;
    if (id < FDPS_GROWTH_RECORD_COUNT) {
        friend_attributes(opening, unit, id, level);
    } else if (id < FDPS_GROWTH_RECORD_COUNT + ENEMY_COUNT) {
        const uint8_t *row = opening->enemies[id - FDPS_GROWTH_RECORD_COUNT];
        unit->byte_1f = row[0];
        unit->class_id = row[1];
        unit->movement_points = row[8];
        unit_attributes(unit, (fdps_base_stats){
            signed_word(level * row[5]), signed_word(level * row[6]), signed_word(level * row[7])
        }, level * word(row + 2), level * row[4]);
    } else if (!scene_actor_attributes(map, index, unit)) return false;
    unit->items[0] = (fdps_saved_item){FDPS_SAVED_ITEM_EQUIPPED, entry[5] == UINT8_MAX ? entry[6] : entry[5]};
    unit->items[1] = entry[5] == UINT8_MAX ? (fdps_saved_item){FDPS_SAVED_ITEM_EMPTY, 0} :
                                          (fdps_saved_item){FDPS_SAVED_ITEM_EQUIPPED, entry[6]};
    for (unsigned i = 0; i < 6; ++i) unit->items[i + 2] = carried_item(entry[7 + i]);
    SDL_memcpy(unit->learned_spells, entry + 13, 4);
    unit->learned_spells[4] = entry[25];
    SDL_memcpy(unit->bytes_27_36 + 0x31 - 0x27, entry + 22, 3);
    SDL_memcpy(unit->bytes_27_36 + 0x34 - 0x27, entry + 17, 3);
    unit->experience = unit->side == 2 ? 0 : UINT8_MAX;
    unit->byte_3d = entry[20];
    return true;
}

static bool append_group(const fdps_opening *opening, fdps_resume_state *scene, const fdps_map_info *map,
                         const fdps_cod *positions, unsigned group, bool fixed) {
    fdps_active_snapshot *snapshot = &scene->snapshot;
    unsigned first = snapshot->header.actor_count;
    for (unsigned i = 0; i < map->templates; ++i) {
        const uint8_t *entry = snapshot->stage_metadata + FDPS_MAP_PREFIX_BYTES + i * FDPS_MAP_TEMPLATE_BYTES;
        if (entry[21] != group) continue;
        unsigned actor = snapshot->header.actor_count;
        if (actor >= FDPS_SAVE_ACTOR_CAPACITY) return SDL_SetError("Too many opening actors");
        fdps_saved_unit unit = {0};
        if (!placement(scene, positions, i, fixed, &unit.cell) ||
            !template_unit(opening, snapshot->header.stage, i, entry, &unit) ||
            !set_icon(opening, &scene->icons, &unit, actor)) return false;
        snapshot->actors[actor] = unit;
        ++snapshot->header.actor_count;
    }
    const unsigned count = snapshot->header.actor_count - first;
    return !count || fdps_resume_refresh_combat_stats_batch(opening->disc, &snapshot->actors[first], count);
}

static bool read_cod(const opening_archive *field, unsigned stage, const fdps_map_info *map, fdps_cod *positions) {
    char name[14];
    SDL_snprintf(name, sizeof(name), "MAP%02u.COD", stage);
    const fdps_vfs_entry *entry = fdps_vfs_find(&field->entries, name);
    if (!entry || !seek_entry(field, entry) || fdps_cod_open(positions, field->file, entry->size) != 0 ||
        positions->count < map->templates + map->deployment_slots || map->deployment_slots > FDPS_SAVE_ACTOR_CAPACITY)
        return SDL_SetError("Missing or invalid opening %s", name);
    return true;
}

static bool read_map(const opening_archive *field, unsigned stage, fdps_active_snapshot *snapshot,
                     fdps_map_info *map, fdps_cod *positions) {
    char name[14];
    SDL_snprintf(name, sizeof(name), "MAP%02u.DAT", stage);
    const fdps_vfs_entry *entry = fdps_vfs_find(&field->entries, name);
    if (!entry || entry->size > sizeof(snapshot->stage_metadata) || !seek_entry(field, entry) ||
        SDL_ReadIO(field->file, snapshot->stage_metadata, entry->size) != entry->size ||
        fdps_map_inspect(map, snapshot->stage_metadata, entry->size) != 0)
        return SDL_SetError("Missing or invalid opening %s", name);
    return read_cod(field, stage, map, positions);
}

/* sub_23830 @0x23830 使用战场内存的 MAP 和安装归档的 COD。
 * sub_232B0 @0x232b0 按第三个参数选择最近空格或固定坐标。 */
static bool spawn_field_group(const fdps_disc *disc, fdps_resume_state *active, unsigned group,
                              unsigned minimum_actors, bool fixed) {
    fdps_map_info map;
    const fdps_active_snapshot *snapshot = &active->snapshot;
    if (fdps_map_inspect(&map, snapshot->stage_metadata, sizeof(snapshot->stage_metadata)) != 0)
        return SDL_SetError("Invalid active map templates for reinforcements");
    fdps_opening *assets = SDL_calloc(1, sizeof(*assets));
    if (!assets) return SDL_OutOfMemory();
    assets->disc = disc;
    fdps_resume_state next = *active;
    next.icons.previews = NULL;
    fdps_cod positions;
    const bool ok = open_archive(&assets->field, disc, "FIELD.VFS") && read_unit_tables(assets) &&
                    read_icon_groups(assets) && read_cod(&assets->field, snapshot->header.stage, &map, &positions) &&
                    append_group(assets, &next, &map, &positions, group, fixed) &&
                    (next.snapshot.header.actor_count >= minimum_actors ||
                     SDL_SetError("Reinforcement requires actor slot %u", minimum_actors - 1)) &&
                    fdps_resume_refresh_actor_icons(&next, disc);
    fdps_opening_close(assets);
    if (!ok) return false;
    SDL_free(active->icons.previews);
    *active = next;
    return true;
}

bool fdps_opening_spawn_field_group(const fdps_disc *disc, fdps_resume_state *active, unsigned group,
                                    unsigned minimum_actors) {
    return spawn_field_group(disc, active, group, minimum_actors, false);
}

bool fdps_opening_spawn_fixed_group(const fdps_disc *disc, fdps_resume_state *active, unsigned group) {
    return spawn_field_group(disc, active, group, 0, true);
}

static bool enter_map(fdps_opening *opening, unsigned stage) {
    fdps_resume_state next = {0};
    fdps_map_info map;
    fdps_cod positions;
    if (!fdps_resume_load_icon_map(opening->disc, stage, NULL, &next) ||
        !read_map(&opening->field, stage, &next.snapshot, &map, &positions)) goto fail;
    const fdps_active_snapshot *previous = &opening->scene.snapshot;
    fdps_active_snapshot *snapshot = &next.snapshot;
    snapshot->header.actor_count = (uint8_t)map.deployment_slots;
    snapshot->header.turn = 1;
    snapshot->header.roster_count = previous->header.roster_count;
    snapshot->header.battle_animations = previous->header.battle_animations;
    snapshot->header.show_terrain_info = previous->header.show_terrain_info;
    snapshot->header.cd_music = previous->header.cd_music;
    snapshot->header.wave_effects = previous->header.wave_effects;
    SDL_memcpy(snapshot->header.funds_le, previous->header.funds_le, sizeof(snapshot->header.funds_le));
    SDL_memcpy(snapshot->roster, previous->roster, sizeof(snapshot->roster));
    for (unsigned i = 0; i < map.deployment_slots; ++i) {
        fdps_saved_unit *unit = &snapshot->actors[i];
        if (i < snapshot->header.roster_count) {
            *unit = snapshot->roster[i];
            unit->flags = unit->bytes_03_04[0] = unit->bytes_03_04[1] = 0;
            unit->side = 2;
            unit->bytes_27_36[0x31 - 0x27] = UINT8_MAX;
            /* sub_22BE0 @0x22be0 部署时恢复生命与法力、清除临时状态并重算属性。 */
            fdps_save_set_unit_hp(unit, fdps_save_unit_max_hp(unit));
            fdps_save_set_unit_mp(unit, fdps_save_unit_max_mp(unit));
            unit->attack_boost = unit->defense_boost = unit->accuracy_boost = 0;
            unit->poison_turns = unit->action_lock = unit->bytes_27_36[0] = 0;
            if (!placement(&next, &positions, map.templates + i, true, &unit->cell) ||
                !set_icon(opening, &next.icons, unit, i) || !fdps_resume_refresh_combat_stats(opening->disc, unit)) goto fail;
        } else {
            unit->flags = FDPS_SAVED_UNIT_ABSENT;
        }
    }
    if (!append_group(opening, &next, &map, &positions, 0, true)) goto fail;
    fdps_resume_close(&opening->scene);
    opening->scene = next;
    opening->map = map;
    opening->positions = positions;
    opening->camera_x = opening->camera_y = opening->cursor_x = opening->cursor_y = 0;
    return true;
fail:
    fdps_resume_close(&next);
    return false;
}

/* 0x60074 的章入口先按各自次序调用 sub_23BC0、sub_22750，再进入 sub_21650 的 ICON 脚本。 */
static bool deploy_chapter(fdps_opening *opening, unsigned stage) {
    char id[16];
    SDL_snprintf(id, sizeof(id), "stage.%u", stage);
    const fd2_static_flow *flow = fd2_static_flow_find(k_deployment_flows, FD2_DEPLOYMENT_FLOW_COUNT, id);
    if (flow) {
        const fd2_static_flow_node *node = fd2_static_flow_at(flow, flow->entry);
        for (unsigned step = 0; node && step < flow->count; ++step) {
            if (!SDL_strcmp(node->op, "script")) {
                const fd2_static_flow_node *after = fd2_static_flow_at(flow, node->edges[FD2_FLOW_NEXT]);
                if (after && SDL_strcmp(after->op, "clear_actions")) break;
                opening->clear_actions_after_chapter = after != NULL;
                return true;
            }
            if (!SDL_strcmp(node->op, "recruit")) {
                if (!recruit_member(opening, (unsigned)node->args[0])) return false;
            } else if (!SDL_strcmp(node->op, "deploy")) {
                if (!enter_map(opening, stage)) return false;
            } else break;
            node = fd2_static_flow_at(flow, node->edges[FD2_FLOW_NEXT]);
        }
    }
    return SDL_SetError("Invalid original chapter deployment for stage %u", stage);
}

static bool read_script(fdps_opening *opening) {
    const opening_archive *archive = &opening->animation;
    const fdps_vfs_entry *entry = fdps_vfs_find(&archive->entries, opening->script_name);
    if (!entry || !entry->size) return SDL_SetError("Missing scene script %s", opening->script_name);
    opening->script = SDL_malloc(entry->size);
    if (!opening->script || !seek_entry(archive, entry) ||
        SDL_ReadIO(archive->file, opening->script, entry->size) != entry->size)
        return SDL_SetError("Cannot read scene script %s", opening->script_name);
    opening->script_size = entry->size;
    return true;
}

/* sub_2AC10 @0x2ac10：先按 sub_23BC0 的次序编队，再用 sub_22750 部署第 25 关。
 * 演示专用数值只改场上副本。所有资源准备成功后才把地图交给战场。 */
bool fdps_opening_prepare_demo(const fdps_disc *disc, fdps_resume_state *field, fdps_demo *demo) {
    if (!disc || !field || !demo) return SDL_SetError("Invalid title demonstration");
    const fd2_static_flow *flow = fd2_static_flow_find(k_deployment_flows, FD2_DEPLOYMENT_FLOW_COUNT, "demo.25");
    if (!flow) return SDL_SetError("Missing title demonstration");
    fdps_opening *opening = SDL_calloc(1, sizeof(*opening));
    if (!opening) return SDL_OutOfMemory();
    bool ok = false;
    opening->disc = disc;
    fdps_active_snapshot *map = &opening->scene.snapshot;
    map->header.battle_animations = map->header.wave_effects = 1;
    if (!open_archive(&opening->field, disc, "FIELD.VFS") ||
        !read_unit_tables(opening) || !read_icon_groups(opening)) goto done;
    const fd2_static_flow_node *node = fd2_static_flow_at(flow, flow->entry);
    for (unsigned step = 0; node && step < flow->count; ++step) {
        unsigned index = (unsigned)node->args[0];
        if (!SDL_strcmp(node->op, "recruit")) {
            if (map->header.actor_count || !recruit_member(opening, index)) goto done;
        } else if (!SDL_strcmp(node->op, "deploy")) {
            if (map->header.roster_count != 12 || map->header.actor_count ||
                !enter_map(opening, 25) || opening->map.deployment_slots != 12) goto done;
        } else if (!SDL_strcmp(node->op, "demo_position")) {
            if (index >= map->header.roster_count || node->args[1] >= opening->scene.layers[0].width) goto done;
            map->actors[index].cell.x = (uint8_t)node->args[1];
        } else if (!SDL_strcmp(node->op, "learn_spell")) {
            const unsigned spell = (unsigned)node->args[1];
            if (index >= map->header.roster_count || spell >= 8 * FDPS_SAVE_SPELL_BYTES) goto done;
            map->actors[index].learned_spells[spell / 8] |= (uint8_t)(1u << (spell % 8));
        } else if (!SDL_strcmp(node->op, "demo_start")) {
            if (map->header.actor_count <= node->args[5] || map->header.actor_count < 12) goto done;
            for (unsigned i = 0; i < 12; ++i) {
                fdps_saved_unit *unit = &map->actors[i];
                unit->side = 1;
                unit->bytes_27_36[13] &= 0xf0;
                fdps_save_set_unit_hp(unit, (uint16_t)node->args[0]);
                fdps_save_set_unit_max_hp(unit, (uint16_t)node->args[0]);
                fdps_save_set_unit_mp(unit, (uint16_t)node->args[1]);
                fdps_save_set_unit_max_mp(unit, (uint16_t)node->args[1]);
                fdps_combat_stats stats = fdps_save_unit_combat_stats(unit);
                stats.attack = node->args[2];
                stats.accuracy = node->args[3];
                fdps_save_set_unit_combat_stats(unit, stats);
            }
            *demo = (fdps_demo){(unsigned)node->args[4], (unsigned)node->args[5], false};
            fdps_resume_close(field);
            *field = opening->scene;
            opening->scene = (fdps_resume_state){0};
            ok = true;
            goto done;
        } else break;
        node = fd2_static_flow_at(flow, node->edges[FD2_FLOW_NEXT]);
    }
    SDL_SetError("Invalid title demonstration deployment");
done:
    fdps_opening_close(opening);
    return ok;
}

static fdps_opening *open_script(const fdps_disc *disc, const char *name) {
    if (!disc) {
        SDL_SetError("Missing installation for %s", name);
        return NULL;
    }
    fdps_opening *opening = SDL_calloc(1, sizeof(*opening));
    if (!opening) return NULL;
    opening->disc = disc;
    SDL_strlcpy(opening->script_name, name, sizeof(opening->script_name));
    if (open_archive(&opening->field, disc, "FIELD.VFS") &&
        open_archive(&opening->animation, disc, "ICONANI.VFS") &&
        read_unit_tables(opening) && read_icon_groups(opening) && read_script(opening)) return opening;
    fdps_opening_close(opening);
    return NULL;
}

fdps_opening *fdps_opening_begin(const fdps_disc *disc, bool animations, bool terrain_info) {
    fdps_opening *opening = open_script(disc, scene_scripts[0]);
    if (!opening) return NULL;
    /* sub_2A2B0 @0x2a2b0 打开地形栏与 CD。sub_304E0 @0x304e0 初始化取样音效。 */
    fdps_saved_active_header *header = &opening->scene.snapshot.header;
    header->battle_animations = animations;
    header->show_terrain_info = terrain_info;
    header->cd_music = header->wave_effects = 1;
    if (deploy_chapter(opening, 0)) return opening;
    fdps_opening_close(opening);
    return NULL;
}

static fdps_opening *open_on_battle(const fdps_disc *disc, const char *script, const fdps_active_snapshot *battle,
                                    int camera_x, int camera_y) {
    const unsigned stage = battle->header.stage;
    fdps_opening *opening = open_script(disc, script);
    if (!opening) return NULL;
    if (!fdps_resume_load_icon_map(disc, stage, battle->terrain_state, &opening->scene) ||
        !read_map(&opening->field, stage, &opening->scene.snapshot, &opening->map, &opening->positions)) {
        fdps_opening_close(opening);
        return NULL;
    }
    opening->standalone = true;
    opening->scene.snapshot = *battle;
    opening->camera_x = camera_x;
    opening->camera_y = camera_y;
    opening->cursor_x = battle->header.cursor.x * TILE;
    opening->cursor_y = battle->header.cursor.y * TILE;
    fdps_save_clear_actions(&opening->scene.snapshot);
    return opening;
}

/* sub_3ADA0 @0x3ada0 和 sub_3B8F0 @0x3b8f0 在结算时根据战场状态选择过关剧本。 */
fdps_opening *fdps_opening_begin_victory(const fdps_disc *disc, const fdps_active_snapshot *battle,
                                        int camera_x, int camera_y, bool alternate) {
    const unsigned stage = battle->header.stage;
    for (size_t i = 0; i < SDL_arraysize(victory_scripts); ++i) {
        const fdps_victory_script *route = &victory_scripts[i];
        if (route->stage == stage && route->alternate == alternate) {
            fdps_opening *opening = open_on_battle(disc, route->script, battle, camera_x, camera_y);
            if (opening) opening->victory = route;
            return opening;
        }
    }
    SDL_SetError("No original victory script for stage %u, branch %u", stage, (unsigned)alternate);
    return NULL;
}

const fdps_victory_script *fdps_opening_victory_info(const fdps_opening *opening) {
    return opening->victory;
}

/* sub_3BA80 @0x3ba80 以 WIN29 的最终状态开始 GOODEND，脚本自行切到地图 64。 */
fdps_opening *fdps_opening_begin_epilogue(const fdps_disc *disc, fdps_opening_view last) {
    if (!last.scene || last.scene->snapshot.header.stage != 29) {
        SDL_SetError("%s requires the final battlefield", scene_scripts[1]);
        return NULL;
    }
    return open_on_battle(disc, scene_scripts[1], &last.scene->snapshot, last.camera_x, last.camera_y);
}

fdps_opening *fdps_opening_begin_chapter(const fdps_disc *disc, const fdps_active_snapshot *party, unsigned stage) {
    if (stage >= 30) {
        SDL_SetError("Invalid original chapter %u", stage);
        return NULL;
    }
    char name[14];
    SDL_snprintf(name, sizeof(name), "ICON%02u.DAT", stage);
    fdps_opening *opening = open_script(disc, name);
    if (!opening) return NULL;
    opening->battle_stage = stage;
    opening->scene.snapshot = *party;
    if (deploy_chapter(opening, stage)) return opening;
    fdps_opening_close(opening);
    return NULL;
}

fdps_opening *fdps_opening_begin_field_dialogue(fdps_opening_view field, unsigned fragment) {
    fdps_opening *opening = SDL_calloc(1, sizeof(*opening));
    if (!opening) return NULL;
    opening->dialogue_field = field.scene;
    opening->dialogue_fragment = fragment;
    opening->camera_x = field.camera_x;
    opening->camera_y = field.camera_y;
    opening->cursor_x = field.cursor_x;
    opening->cursor_y = field.cursor_y;
    return opening;
}

/* sub_372D0 @0x372d0 在原战场上调用 sub_21650，脚本直接使用当前 MAP 和单位槽。 */
fdps_opening *fdps_opening_begin_field_script(const fdps_disc *disc, fdps_resume_state *active,
                                             fdps_opening_view view, unsigned script) {
    const unsigned stage = active->snapshot.header.stage;
    if (view.scene != active || stage >= 30 || !script || script > 99) {
        SDL_SetError("Invalid active battlefield script %u for stage %u", script, stage);
        return NULL;
    }
    char name[14];
    SDL_snprintf(name, sizeof(name), "ICON%u-%u.DAT", stage, script);
    fdps_opening *opening = open_script(disc, name);
    if (!opening) return NULL;
    if (fdps_map_inspect(&opening->map, active->snapshot.stage_metadata, sizeof(active->snapshot.stage_metadata)) != 0 ||
        !read_cod(&opening->field, stage, &opening->map, &opening->positions)) {
        fdps_opening_close(opening);
        return NULL;
    }
    opening->script_field = active;
    opening->standalone = true;
    /* sub_21650 @0x2166e 调用 sub_2DB50，清除当前战场全部单位的行动位。 */
    fdps_save_clear_actions(&active->snapshot);
    opening->camera_x = view.camera_x;
    opening->camera_y = view.camera_y;
    opening->cursor_x = view.cursor_x;
    opening->cursor_y = view.cursor_y;
    return opening;
}

void fdps_opening_close(fdps_opening *opening) {
    if (!opening) return;
    fdps_resume_close(&opening->scene);
    close_archive(&opening->field);
    close_archive(&opening->animation);
    SDL_free(opening->script);
    SDL_free(opening);
}

fdps_opening_view fdps_opening_current(const fdps_opening *opening) {
    const fdps_resume_state *scene = &opening->scene;
    if (opening->dialogue_field) scene = opening->dialogue_field;
    if (opening->script_field) scene = opening->script_field;
    return (fdps_opening_view){scene, opening->camera_x, opening->camera_y,
                               opening->cursor_x, opening->cursor_y, opening->ray_visible ? &opening->ray : NULL};
}

/* sub_2D7C0 @0x2d7c0 只在对应边越界时移动该轴。剧本指定的镜头可超出可滚动范围。 */
static bool focus_axis(int cursor, int map, int viewport, int far_margin, int *camera) {
    bool moved = false;
    if (cursor - *camera > far_margin) {
        *camera = SDL_min(cursor - far_margin, map - viewport);
        moved = true;
    }
    if (cursor - *camera < TILE) {
        *camera = SDL_max(cursor - TILE, 0);
        moved = true;
    }
    return moved;
}

bool fdps_field_focus_pixels(const fdps_resume_layer *layer, int x, int y, int *camera_x, int *camera_y) {
    const bool moved_y = focus_axis(y, TILE * (int)layer->height, 192, 144, camera_y);
    const bool moved_x = focus_axis(x, TILE * (int)layer->width, 312, 216, camera_x);
    return moved_y || moved_x;
}

void fdps_field_focus_camera(const fdps_resume_layer *layer, fdps_saved_cell cell, int *camera_x, int *camera_y) {
    (void)fdps_field_focus_pixels(layer, TILE * cell.x, TILE * cell.y, camera_x, camera_y);
}

bool fdps_opening_motion_next(fdps_opening_motion *motion, bool draw_cursor) {
    fdps_opening_view *view = &motion->view;
    while (motion->step < motion->steps) {
        const int step = ++motion->step;
        view->cursor_x = motion->start_x + step * motion->dx / motion->steps;
        view->cursor_y = motion->start_y + step * motion->dy / motion->steps;
        const bool moved = fdps_field_focus_pixels(&view->scene->layers[0], view->cursor_x, view->cursor_y,
                                                   &view->camera_x, &view->camera_y);
        if (moved || draw_cursor) return true;
    }
    return false;
}

/* sub_37170 @0x37170 在 sub_2D7C0 @0x2d7c0 的最后一帧之后才开始计停留次数。 */
bool fdps_opening_focus_frame(fdps_opening_motion *motion, uint8_t *hold) {
    if (!*hold) return false;
    if (!fdps_opening_motion_next(motion, false)) --*hold;
    return true;
}

fdps_opening_motion fdps_opening_focus_path(fdps_opening_view view, fdps_saved_cell cell) {
    const int x = TILE * cell.x, y = TILE * cell.y;
    const int dx = x - view.cursor_x, dy = y - view.cursor_y;
    return (fdps_opening_motion){view, view.cursor_x, view.cursor_y,
                                 dx, dy, 0, SDL_max(SDL_abs(dx), SDL_abs(dy)) / TILE};
}

void fdps_opening_focus(fdps_opening *opening, fdps_saved_cell cell, fdps_opening_motion *motion) {
    fdps_opening_motion path = fdps_opening_focus_path(fdps_opening_current(opening), cell);
    if (motion) *motion = path;
    while (fdps_opening_motion_next(&path, false)) {}
    opening->camera_x = path.view.camera_x;
    opening->camera_y = path.view.camera_y;
    opening->cursor_x = TILE * cell.x;
    opening->cursor_y = TILE * cell.y;
}

static int scroll_field_axis(int camera, int cursor, int map, int view, int threshold) {
    if (camera >= TILE && cursor - camera < TILE) return camera - TILE;
    if (cursor - camera > threshold && camera + view < map) return camera + TILE;
    return camera;
}

/* sub_2BAE0 @0x2bae0 比较光标到镜头边缘的距离，每次绘制前最多平移一格。 */
void fdps_field_follow_cursor(const fdps_resume_layer *layer, fdps_saved_cell cell, int *camera_x, int *camera_y) {
    *camera_x = scroll_field_axis(*camera_x, cell.x * TILE, (int)layer->width * TILE, 312, 264);
    *camera_y = scroll_field_axis(*camera_y, cell.y * TILE, (int)layer->height * TILE, 192, 144);
}

static void aim_camera(fdps_opening *opening, int x, int y) {
    opening->camera_x = x;
    opening->camera_y = y;
    opening->cursor_x = x + TILE;
    opening->cursor_y = y + TILE;
}

static bool check_actors(const fdps_opening *opening, const uint8_t *pairs, unsigned count) {
    /* sub_21F60 / sub_22100 直接写入槽。脚本可先改朝向，随后加入模板并初始化该槽。 */
    for (unsigned i = 0; i < count; ++i)
        if (pairs[2 * i] >= FDPS_SAVE_ACTOR_CAPACITY || pairs[2 * i + 1] >= WALK_DIRECTIONS)
            return SDL_SetError("%s offset 0x%zx has invalid actor or direction",
                                opening->script_name, opening->command_offset);
    return true;
}

static void walk_frame(fdps_opening *opening, fdps_active_snapshot *snapshot, const uint8_t *bytes) {
    unsigned substep = opening->frame / bytes[1] % FRAME_WALK_STEPS + 1;
    bool move = substep == FRAME_WALK_STEPS && opening->frame % bytes[1] == 0;
    for (unsigned i = 0; i < bytes[3]; ++i) {
        fdps_saved_unit *unit = &snapshot->actors[bytes[4 + 2 * i]];
        unsigned facing = bytes[5 + 2 * i];
        unit->bytes_03_04[0] = (uint8_t)facing;
        unit->bytes_03_04[1] = substep == FRAME_WALK_STEPS ? 0 : (uint8_t)substep;
        if (move) {
            unit->cell.x = (uint8_t)(unit->cell.x + walk_dx[facing]);
            unit->cell.y = (uint8_t)(unit->cell.y + walk_dy[facing]);
        }
    }
}

/* sub_21F60、sub_22100、sub_21E30 和 sub_224F0 分别推进逐帧移动及镜头。 */
static fdps_opening_step frame_step(fdps_opening *opening) {
    const uint8_t *bytes = opening->command.bytes;
    fdps_resume_state *scene = opening->script_field ? opening->script_field : &opening->scene;
    fdps_opening_step step = {.kind = FDPS_OPENING_FRAME, .value = opening->command.opcode, .script_offset = opening->command_offset};
    switch (opening->command.opcode) {
    case FDPS_ICON_WALK:
        walk_frame(opening, &scene->snapshot, bytes);
        break;
    case FDPS_ICON_PAN:
        opening->camera_x += opening->step_x;
        opening->camera_y += opening->step_y;
        break;
    case FDPS_ICON_SHAKE: {
        const uint8_t *offset = bytes + 3 + 2 * (opening->frame / bytes[1]);
        opening->camera_x = opening->initial_x + signed_byte(offset[0]);
        opening->camera_y = opening->initial_y + signed_byte(offset[1]);
        break;
    }
    case FDPS_ICON_BLINK:
        /* sub_221E0 @0x221e0 以三个时钟为单位切换七次，最后一组隐藏。 */
        if (opening->frame % 3 == 0)
            for (unsigned i = 0; i < bytes[1]; ++i)
                scene->snapshot.actors[bytes[2 + i]].flags = (uint8_t)((opening->frame / 3 + 1) & 1u);
        break;
    case FDPS_ICON_FADE_OUT:
    case FDPS_ICON_FADE_IN:
        step.kind = FDPS_OPENING_PALETTE;
        step.value = 4 * (opening->command.opcode == FDPS_ICON_FADE_IN ?
                          PALETTE_STEPS - opening->frame : opening->frame);
        step.wait_ms = bytes[1];
        break;
    default:
        break;
    }
    ++opening->frame;
    return step;
}

static bool animation_present(const fdps_opening *opening, unsigned animation) {
    char name[14];
    SDL_snprintf(name, sizeof(name), "ICON%04u.SAF", animation);
    return fdps_vfs_find(&opening->animation.entries, name) != NULL ||
           SDL_SetError("Missing opening animation %s in ICONANI.VFS", name);
}

/* sub_20E90 至 sub_21610 在章卡后传槽号给 sub_2DA50 @0x2da50。ICON16、21、22 使用单位 3。 */
bool fdps_opening_chapter_focus(const fdps_active_snapshot *snapshot, fdps_saved_cell *cell) {
    if (snapshot->header.stage >= SDL_arraysize(chapter_focus_slots)) return SDL_SetError("Invalid chapter for field focus");
    const unsigned slot = chapter_focus_slots[snapshot->header.stage];
    if (slot >= snapshot->header.actor_count || (snapshot->actors[slot].flags & FDPS_SAVED_UNIT_ABSENT))
        return SDL_SetError("Opening battle has no leading actor in slot %u", slot);
    *cell = snapshot->actors[slot].cell;
    return true;
}

static bool finish_opening(fdps_opening *opening) {
    fdps_active_snapshot *snapshot = &opening->scene.snapshot;
    if (snapshot->header.stage != opening->battle_stage || snapshot->header.actor_count <= 2)
        return SDL_SetError("%s did not reach battle %u", opening->script_name, opening->battle_stage);
    fdps_saved_cell focus;
    if (!fdps_opening_chapter_focus(snapshot, &focus)) return false;
    for (size_t i = 0; i < SDL_arraysize(opening_conditions); ++i) {
        const fdps_opening_condition *condition = &opening_conditions[i];
        if (condition->stage != opening->battle_stage) continue;
        if (condition->actor >= snapshot->header.actor_count)
            return SDL_SetError("Opening condition requires actor slot %u", (unsigned)condition->actor);
        fdps_saved_unit *actor = &snapshot->actors[condition->actor];
        actor->poison_turns = condition->poison_turns;
        fdps_save_set_unit_hp(actor, condition->hp);
    }
    /* sub_21240 @0x2126e 在章卡结束后、聚焦领队前才清除剧情行动位。 */
    if (opening->clear_actions_after_chapter) fdps_save_clear_actions(snapshot);
    snapshot->header.cursor = focus;
    fdps_opening_focus(opening, focus, NULL);
    snapshot->header.camera = (fdps_saved_cell){(uint8_t)(opening->camera_x / TILE),
                                               (uint8_t)(opening->camera_y / TILE)};
    opening->finished = true;
    return true;
}

static bool prepare_command(fdps_opening *opening, fdps_opening_step *step, bool *emitted) {
    const fdps_icon_command command = opening->command;
    const uint8_t *bytes = command.bytes;
    fdps_resume_state *scene = opening->script_field ? opening->script_field : &opening->scene;
    fdps_active_snapshot *snapshot = &scene->snapshot;
    unsigned actor = command.size > 1 ? bytes[1] : 0;
    *emitted = false;
    switch (command.opcode) {
    case FDPS_ICON_WALK:
        if (!check_actors(opening, bytes + 4, bytes[3])) return false;
        opening->frames = bytes[1] * bytes[2] * FRAME_WALK_STEPS;
        break;
    case FDPS_ICON_FACE:
        if (!check_actors(opening, bytes + 3, bytes[2])) return false;
        for (unsigned i = 0; i < bytes[2]; ++i)
            snapshot->actors[bytes[3 + 2 * i]].bytes_03_04[0] = bytes[4 + 2 * i];
        opening->frames = bytes[1];
        break;
    case FDPS_ICON_DIALOGUE:
        *step = (fdps_opening_step){.kind = FDPS_OPENING_DIALOGUE, .value = bytes[1], .script_offset = opening->command_offset};
        *emitted = true;
        break;
    case FDPS_ICON_SPAWN: {
        fdps_resume_state next = *scene;
        unsigned group = bytes[1];
        if (group == UINT8_MAX) {
            if (!opening->room_group) return SDL_SetError("Opening script requests a group before room selection");
            group = opening->room_group;
        }
        if (!append_group(opening, &next, &opening->map, &opening->positions, group, bytes[2] != 0)) return false;
        if (opening->script_field) {
            next.icons.previews = NULL;
            if (!fdps_resume_refresh_actor_icons(&next, opening->disc)) return false;
            SDL_free(scene->icons.previews);
        }
        *scene = next;
        break;
    }
    case FDPS_ICON_PAN: {
        opening->target_x = TILE * bytes[1];
        opening->target_y = TILE * bytes[2];
        int dx = opening->target_x - opening->camera_x, dy = opening->target_y - opening->camera_y;
        opening->frames = (unsigned)SDL_max(abs(dx), abs(dy)) / TILE;
        if (opening->frames) {
            opening->step_x = dx / (int)opening->frames;
            opening->step_y = dy / (int)opening->frames;
        } else aim_camera(opening, opening->target_x, opening->target_y);
        break;
    }
    case FDPS_ICON_ANIMATION:
        if (!animation_present(opening, bytes[1])) return false;
        *step = (fdps_opening_step){.kind = FDPS_OPENING_ANIMATION, .value = bytes[1], .script_offset = opening->command_offset};
        *emitted = true;
        break;
    case FDPS_ICON_MUSIC:
        *step = (fdps_opening_step){.kind = FDPS_OPENING_MUSIC, .value = bytes[1], .script_offset = opening->command_offset};
        *emitted = true;
        break;
    case FDPS_ICON_BLINK:
        for (unsigned i = 0; i < bytes[1]; ++i)
            if (bytes[2 + i] >= snapshot->header.actor_count)
                return SDL_SetError("%s offset 0x%zx has invalid blink actor",
                                    opening->script_name, opening->command_offset);
        opening->frames = 7 * 3;
        break;
    case FDPS_ICON_PLACE:
        if (actor < snapshot->header.actor_count) {
            snapshot->actors[actor].cell = (fdps_saved_cell){bytes[2], bytes[3]};
            snapshot->actors[actor].bytes_03_04[0] = bytes[4];
        }
        break;
    case FDPS_ICON_HIDE:
        if (actor < snapshot->header.actor_count) snapshot->actors[actor].flags |= FDPS_SAVED_UNIT_ABSENT;
        break;
    case FDPS_ICON_SHOW:
        if (actor < snapshot->header.actor_count) {
            fdps_saved_unit *unit = &snapshot->actors[actor];
            unit->flags &= (uint8_t)~FDPS_SAVED_UNIT_ABSENT;
            unit->attack_boost = unit->defense_boost = unit->accuracy_boost = unit->poison_turns = unit->action_lock = 0;
            unit->bytes_27_36[0] = 0;
        }
        break;
    case FDPS_ICON_CAMERA:
        aim_camera(opening, TILE * bytes[1], TILE * bytes[2]);
        break;
    case FDPS_ICON_FADE_OUT:
    case FDPS_ICON_FADE_IN:
        opening->frames = PALETTE_STEPS + (command.opcode == FDPS_ICON_FADE_IN);
        break;
    case FDPS_ICON_SHAKE:
        opening->initial_x = opening->camera_x;
        opening->initial_y = opening->camera_y;
        opening->frames = bytes[1] * bytes[2];
        break;
    case FDPS_ICON_MAP:
        if (opening->script_field) return SDL_SetError("%s changes the active battlefield", opening->script_name);
        return enter_map(opening, bytes[1]);
    case FDPS_ICON_UNIT_STATUS:
        /* sub_21650 @0x21c6f 写单位 +0x25+索引。ICON04 和 WIN04 以索引 1 锁定、解锁友军 5。 */
        if (actor >= snapshot->header.actor_count || bytes[2] != 1)
            return SDL_SetError("%s offset 0x%zx has invalid unit status %u for actor %u",
                                opening->script_name, opening->command_offset, bytes[2], actor);
        snapshot->actors[actor].action_lock = bytes[3];
        break;
    case FDPS_ICON_TERRAIN_STATE:
        return fdps_resume_set_terrain_state(scene, opening->disc, bytes[1], bytes[2]);
    case FDPS_ICON_TILE: {
        /* sub_21650 @0x21650 的 0x14 直接写底层 MPL 格，离开地图时随层释放。 */
        if (opening->script_field) return SDL_SetError("%s writes a raw battlefield tile", opening->script_name);
        fdps_resume_layer *layer = &scene->layers[0];
        const unsigned x = bytes[1], y = bytes[2], tile = word(bytes + 3);
        const unsigned tile_limit = scene->base_tile_count ? SDL_min(layer->attribute_count, scene->base_tile_count)
                                                           : layer->attribute_count;
        if (x >= layer->width || y >= layer->height || tile >= tile_limit)
            return SDL_SetError("%s offset 0x%zx has invalid tile %u at (%u,%u)",
                                opening->script_name, opening->command_offset, tile, x, y);
        layer->tiles[(size_t)y * layer->width + x] = (uint16_t)tile;
        break;
    }
    case FDPS_ICON_RGB:
        /* sub_22F40 @0x22f40 按基色增加 DAC 值。WIN29 只使用三区相同的闪白与复原。 */
        if (bytes[1] != bytes[2] || bytes[1] != bytes[3])
            return SDL_SetError("%s offset 0x%zx has unsupported RGB offsets",
                                opening->script_name, opening->command_offset);
        *step = (fdps_opening_step){.kind = FDPS_OPENING_BRIGHTEN, .value = bytes[1], .script_offset = opening->command_offset};
        *emitted = true;
        break;
    case FDPS_ICON_AI_ACTION: {
        if (actor >= snapshot->header.actor_count) return SDL_SetError("Invalid scripted AI actor %u", actor);
        if (snapshot->actors[actor].flags & FDPS_SAVED_UNIT_ABSENT) break;
        char id[16];
        SDL_snprintf(id, sizeof(id), "ray.%u", snapshot->header.stage);
        opening->item_flow = fd2_static_flow_find(k_deployment_flows, FD2_DEPLOYMENT_FLOW_COUNT, id);
        if (!opening->item_flow) return SDL_SetError("Unresolved scripted AI action in %s", opening->script_name);
        opening->item_node = fd2_static_flow_at(opening->item_flow, opening->item_flow->entry);
        opening->item_frame = 0;
        opening->shot = (fdps_item_shot){.actor = actor};
        break;
    }
    case FDPS_ICON_BONUS_EXPERIENCE:
        if (!opening->victory || opening->victory->stage != 26 || !opening->victory->alternate ||
            snapshot->header.actor_count <= stage26_bonus[BONUS_ACTOR])
            return SDL_SetError("Unresolved ICON experience command in %s", opening->script_name);
        /* sub_21650 @0x21650 对槽 3 重复执行十次 99 经验，再同步名册。 */
        opening->stage26_awards = stage26_bonus[BONUS_REPETITIONS];
        opening->stage26_sync = true;
        break;
    case FDPS_ICON_ROOM_CHOICE: {
        /* sub_21650 @0x21dad 调用 sub_22600，返回值供随后的动态模板组使用。 */
        char id[16];
        SDL_snprintf(id, sizeof(id), "rooms.%u", opening->battle_stage);
        opening->rooms = fd2_static_flow_find(k_deployment_flows, FD2_DEPLOYMENT_FLOW_COUNT, id);
        if (!opening->rooms) return SDL_SetError("Unknown room selection in %s", opening->script_name);
        opening->room_node = fd2_static_flow_at(opening->rooms, opening->rooms->entry);
        opening->room_group = 0;
        break;
    }
    case FDPS_ICON_END:
        if (opening->standalone) {
            opening->finished = true;
            *step = (fdps_opening_step){.kind = FDPS_OPENING_FINISHED, .script_offset = opening->command_offset};
        } else {
            opening->chapter = true;
            *step = (fdps_opening_step){.kind = FDPS_OPENING_CHAPTER, .value = snapshot->header.stage, .script_offset = opening->command_offset};
        }
        *emitted = true;
        break;
    default:
        return SDL_SetError("%s offset 0x%zx has unsupported opening command 0x%02x",
                            opening->script_name, opening->command_offset, (unsigned)command.opcode);
    }
    return true;
}

bool fdps_opening_answer_room(fdps_opening *opening, bool refused) {
    const fd2_static_flow_node *node = opening ? opening->room_node : NULL;
    if (!node || !opening->room_waiting) return SDL_SetError("No room question is pending");
    opening->room_waiting = false;
    opening->room_node = fd2_static_flow_at(opening->rooms, node->edges[refused ? FD2_FLOW_NO : FD2_FLOW_YES]);
    return opening->room_node != NULL || SDL_SetError("Invalid room answer");
}

static void next_item_node(fdps_opening *opening, unsigned edge) {
    opening->item_node = fd2_static_flow_at(opening->item_flow, opening->item_node->edges[edge]);
    opening->item_frame = 0;
}

bool fdps_opening_resolve_item(fdps_opening *opening, fdps_session *owner) {
    if (!opening || !owner || !opening->item_node) return SDL_SetError("No scripted item is pending");
    fdps_resume_state *scene = opening->script_field ? opening->script_field : &opening->scene;
    if (!SDL_strcmp(opening->item_node->op, "choose_item")) {
        if (!fdps_session_plan_script_item(owner, scene, opening->shot.actor, opening->command.bytes[2], &opening->shot))
            return false;
    } else if (!SDL_strcmp(opening->item_node->op, "item_damage")) {
        /* sub_28460 @0x28460 返回截底前的伤害。物品 99 属于可重复使用的效果 30。 */
        fdps_saved_unit *target = &scene->snapshot.actors[opening->shot.target];
        const unsigned hp = fdps_save_unit_hp(target), power = opening->shot.power;
        const uint32_t seed = owner->field_random_state;
        opening->damage = 9 * power / 10 + power * (fdps_field_random(&owner->field_random_state) % 100) / 1000;
        const unsigned after = hp - SDL_min(hp, opening->damage);
        fdps_save_set_unit_hp(target, (uint16_t)after);
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS scripted item %u actor=%u target=%u damage=%u HP=%u->%u RNG=0x%08" PRIx32,
                     opening->shot.item, opening->shot.actor, opening->shot.target, opening->damage, hp, after, seed);
    } else return SDL_SetError("Scripted item cannot commit at %s", opening->item_node->op);
    next_item_node(opening, FD2_FLOW_NEXT);
    return true;
}

/* sub_27180 @0x27180、sub_262A0 @0x262a0。事件图保留停顿、命中和离场的提交顺序。 */
static bool advance_item_flow(fdps_opening *opening, fdps_opening_step *step, bool *emitted) {
    fdps_active_snapshot *snapshot = &(opening->script_field ? opening->script_field : &opening->scene)->snapshot;
    fdps_saved_unit *source = &snapshot->actors[opening->shot.actor];
    fdps_saved_unit *target = &snapshot->actors[opening->shot.target];
    *emitted = true;
    *step = (fdps_opening_step){.kind = FDPS_OPENING_FRAME, .script_offset = opening->command_offset};
    while (opening->item_node) {
        const fd2_static_flow_node *node = opening->item_node;
        const char *op = node->op;
        unsigned frame = opening->item_frame;
        if (!SDL_strcmp(op, "choose_item") || !SDL_strcmp(op, "item_damage")) {
            step->kind = FDPS_OPENING_ITEM;
            return true;
        }
        const bool sweep = !SDL_strcmp(op, "sweep_ray");
        if (sweep || !SDL_strcmp(op, "focus_unit")) {
            const fdps_saved_cell cell = sweep ? opening->shot.end : node->args[0] ? target->cell : source->cell;
            if (!frame) {
                opening->ray_visible = sweep;
                if (sweep) opening->ray = (fdps_opening_ray){source->cell, source->cell};
                opening->item_motion = fdps_opening_focus_path(fdps_opening_current(opening), cell);
            }
            if (sweep) opening->ray.tip = (fdps_saved_cell){(uint8_t)(opening->cursor_x / TILE), (uint8_t)(opening->cursor_y / TILE)};
            bool drawn = fdps_opening_motion_next(&opening->item_motion, sweep);
            fdps_opening_view view = opening->item_motion.view;
            opening->camera_x = view.camera_x;
            opening->camera_y = view.camera_y;
            opening->cursor_x = drawn ? view.cursor_x : cell.x * TILE;
            opening->cursor_y = drawn ? view.cursor_y : cell.y * TILE;
            if (drawn) {
                if (sweep) step->value = FDPS_ICON_AI_ACTION;
                step->frame = opening->item_frame++;
                return true;
            }
        } else if (!SDL_strcmp(op, "delay")) {
            step->kind = FDPS_OPENING_DELAY;
            step->wait_ms = (unsigned)node->args[0];
            next_item_node(opening, FD2_FLOW_NEXT);
            return true;
        } else if (!SDL_strcmp(op, "face_target")) {
            source->bytes_03_04[0] = fdps_saved_cell_facing(source->cell, target->cell);
        } else if (!SDL_strcmp(op, "flash_white")) {
            if (frame <= (unsigned)node->args[0]) {
                step->kind = FDPS_OPENING_BRIGHTEN;
                step->value = (unsigned)node->args[0] - opening->item_frame++;
                step->wait_ms = (unsigned)node->args[1];
                return true;
            }
        } else if (!SDL_strcmp(op, "world_frames") || !SDL_strcmp(op, "show_damage") || !SDL_strcmp(op, "spin")) {
            if (frame < (unsigned)node->args[0]) {
                step->frame = opening->item_frame++;
                if (!SDL_strcmp(op, "show_damage")) {
                    step->kind = FDPS_OPENING_DAMAGE_NUMBER;
                    step->value = opening->damage;
                    step->cell = target->cell;
                } else if (!SDL_strcmp(op, "spin")) target->bytes_03_04[0] = (uint8_t)(frame % 4);
                return true;
            }
        } else if (!SDL_strcmp(op, "fallen")) {
            next_item_node(opening, fdps_save_unit_hp(target) ? FD2_FLOW_NO : FD2_FLOW_YES);
            continue;
        } else if (!SDL_strcmp(op, "remove_target")) target->flags = FDPS_SAVED_UNIT_ABSENT;
        else if (!SDL_strcmp(op, "explosion")) {
            step->kind = FDPS_OPENING_EXPLOSION;
            step->cell = target->cell;
            next_item_node(opening, FD2_FLOW_NEXT);
            return true;
        } else if (!SDL_strcmp(op, "mark_acted")) source->flags |= FDPS_SAVED_UNIT_ACTED;
        else if (!SDL_strcmp(op, "script")) {
            opening->item_flow = NULL;
            opening->item_node = NULL;
            *emitted = false;
            return true;
        } else return SDL_SetError("Unknown scripted item operation %s", op);
        next_item_node(opening, FD2_FLOW_NEXT);
    }
    return SDL_SetError("Invalid scripted item flow");
}

bool fdps_opening_next(fdps_opening *opening, fdps_opening_step *step) {
    if (!opening || !step || opening->failed) return SDL_SetError("Opening script cannot advance");
    if (opening->dialogue_field) {
        *step = opening->finished ? (fdps_opening_step){.kind = FDPS_OPENING_FINISHED} :
                                    (fdps_opening_step){.kind = FDPS_OPENING_DIALOGUE, .value = opening->dialogue_fragment};
        opening->finished = true;
        return true;
    }
    if (opening->chapter || opening->finished) {
        if (!opening->finished && !finish_opening(opening)) {
            opening->failed = true;
            return false;
        }
        *step = (fdps_opening_step){.kind = FDPS_OPENING_FINISHED, .script_offset = opening->command_offset};
        return true;
    }
    for (;;) {
        if (opening->item_flow) {
            bool emitted;
            if (!advance_item_flow(opening, step, &emitted)) {
                opening->failed = true;
                return false;
            }
            if (emitted) return true;
            continue;
        }
        if (opening->rooms) {
            const fd2_static_flow_node *node = opening->room_node;
            if (!node) {
                opening->failed = true;
                return SDL_SetError("Invalid room selection in %s", opening->script_name);
            }
            if (!SDL_strcmp(node->op, "question")) {
                opening->room_waiting = true;
                *step = (fdps_opening_step){.kind = FDPS_OPENING_DIALOGUE, .value = (unsigned)node->args[0],
                                            .script_offset = opening->command_offset, .choice_portrait = (unsigned)node->args[1]};
                return true;
            }
            opening->room_node = fd2_static_flow_at(opening->rooms, node->edges[FD2_FLOW_NEXT]);
            if (!SDL_strcmp(node->op, "dialogue")) {
                *step = (fdps_opening_step){.kind = FDPS_OPENING_DIALOGUE, .value = (unsigned)node->args[0], .script_offset = opening->command_offset};
                return true;
            }
            if (!SDL_strcmp(node->op, "select_group")) opening->room_group = (unsigned)node->args[0];
            else if (!SDL_strcmp(node->op, "script")) opening->rooms = NULL;
            else {
                opening->failed = true;
                return SDL_SetError("Invalid room operation %s", node->op);
            }
            continue;
        }
        if (opening->stage26_awards) {
            const unsigned actor = stage26_bonus[BONUS_ACTOR];
            const fdps_saved_unit *unit = &opening->scene.snapshot.actors[actor];
            if (!(unit->flags & FDPS_SAVED_UNIT_ABSENT) && unit->level < fdps_resume_level_limit(unit->icon_id)) {
                --opening->stage26_awards;
                *step = (fdps_opening_step){.kind = FDPS_OPENING_AWARD, .value = actor, .script_offset = opening->command_offset};
                return true;
            }
            opening->stage26_awards = 0;
        }
        if (opening->stage26_sync) {
            if (!fdps_resume_sync_victory(opening->disc, &opening->scene.snapshot)) {
                opening->failed = true;
                return false;
            }
            opening->stage26_sync = false;
        }
        if (opening->frame < opening->frames) {
            *step = frame_step(opening);
            return true;
        }
        if (opening->frames && opening->command.opcode == FDPS_ICON_PAN)
            aim_camera(opening, opening->target_x, opening->target_y);
        if (opening->frames && opening->command.opcode == FDPS_ICON_SHAKE) {
            opening->camera_x = opening->initial_x;
            opening->camera_y = opening->initial_y;
        }
        opening->command_offset = opening->offset;
        opening->frame = opening->frames = 0;
        bool emitted;
        if (!fdps_icon_decode(opening->script, opening->script_size, opening->offset, opening->script_name,
                             &opening->command) ||
            !prepare_command(opening, step, &emitted)) {
            opening->failed = true;
            return false;
        }
        opening->offset += opening->command.size;
        if (emitted) return true;
    }
}

bool fdps_opening_stage26_award(fdps_opening *opening, uint32_t *random, fd_growth_mode mode,
                                fdps_saved_unit *before) {
    if (opening->command.opcode != FDPS_ICON_BONUS_EXPERIENCE || !opening->stage26_sync)
        return SDL_SetError("No stage 26 experience award is pending");
    fdps_saved_unit *unit = &opening->scene.snapshot.actors[stage26_bonus[BONUS_ACTOR]];
    *before = *unit;
    uint8_t balance;
    if (!fdps_resume_field_experience(opening->disc, unit, stage26_bonus[BONUS_EXPERIENCE], random, mode, &balance)) return false;
    unit->experience = balance;
    return true;
}
