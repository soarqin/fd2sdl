/* 炎龙骑士团 2 SDL3 重写 - 正式战场 session 与 FD2.SAV 活动快照
 *
 * 逆向依据：field_secondary_menu_execute @0x19df7（原登记同名）
 * 写回完整 0x8a3 metadata 窗口，再将当前单位表写入
 * plain+0x12a3、32 字节 cell state 写入 +0x30a3，并更新
 * +0x30c3 起的活动快照 meta；启动恢复入口 code0 0x10..0x44b 原样
 * 读回相同区域。meta[0..8]、资源字段 [10..13] 与配置字节 [14..17] 已有
 * SDL owner；metadata 的解析长度来自当前资源模板数，完整Load来源随
 * metadata owner保留。res_load @0x111ba（原同名）按单资源长度分配；
 * 27个普通fresh资源的原2211B读会越owner，memmove @0x3771c按地址选向。
 * SDL只写已有来源，短资源尾保目标是首U之后的H安全继续，不模拟旧堆。
 * 其余meta和unit-area尾保持目标字节，roster归session。
 */

#include "settings.h"
#include "field_game.h"

#include <stdlib.h>
#include <string.h>

#include "save.h"
#include "portrait.h"
#include "field_prepare_item.h"
#include "field_prepare.h"
#include "field_event.h"

_Static_assert(FD2_FIELD_METADATA_BACKING_SIZE == FD2_SAVE_BATTLE_METADATA_SIZE,
               "metadata source window must match the original 2211B writer");

static int stage_snapshot_supported(size_t stage, size_t count) {
    fd2_field_stage_capability capability;
    return fd2_field_stage_capability_get(stage, &capability) == 0 &&
        count >= capability.minimum_units && (!capability.exact_units || count == capability.exact_units);
}

static uint32_t rd_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr_u32_le(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static size_t metadata_prefix_size(const fd2_field_metadata *metadata) {
    const size_t max_templates =
        (FD2_SAVE_BATTLE_METADATA_SIZE - 0x83u) / FD2_FIELD_UNIT_TEMPLATE_SIZE;
    if (metadata->source_size > sizeof(metadata->source_bytes) ||
        metadata->unit_template_count > max_templates ||
        (metadata->unit_template_count != 0u && !metadata->unit_templates))
        return 0;
    return 0x83u + metadata->unit_template_count * FD2_FIELD_UNIT_TEMPLATE_SIZE;
}

static void export_metadata(const fd2_field_metadata *metadata,
                             uint8_t *bytes, size_t size) {
    /* 10010@101c3..101cf保完整来源；已知可变字段覆盖同一序列化窗口，
     * source_bytes不是第二份可变业务状态。未提供的fresh尾不假补。 */
    memcpy(bytes, metadata->source_bytes, metadata->source_size);
    bytes[0] = metadata->shape_index;
    bytes[1] = metadata->unknown_01;
    bytes[2] = metadata->unknown_02;
    for (size_t i = 0; i < FD2_FIELD_EVENT_SLOTS; i++) {
        size_t turn = 0x03u + i * 3u;
        bytes[turn] = metadata->turn_events[i].turn;
        bytes[turn + 1u] = metadata->turn_events[i].action;
        bytes[turn + 2u] = metadata->turn_events[i].phase;
        size_t lookup = 0x33u + i * 2u;
        bytes[lookup] = metadata->cell_lookup[i].event_code;
        bytes[lookup + 1u] = metadata->cell_lookup[i].match_arg;
        size_t action = 0x53u + i * 3u;
        bytes[action] = metadata->cell_actions[i].mode;
        bytes[action + 1u] = (uint8_t)metadata->cell_actions[i].param;
        bytes[action + 2u] = (uint8_t)(metadata->cell_actions[i].param >> 8);
    }
    if (size > 0x83u)
        memcpy(bytes + 0x83u, metadata->unit_templates, size - 0x83u);
}

int fd2_field_game_export_battle_snapshot(
        const fd2_field_game *game, fd2_save_battle_snapshot *snapshot) {
    if (!game || !snapshot || !game->ready ||
        game->failure != FD2_FIELD_FAILURE_NONE ||
        game->detail_visible ||
        game->runtime_host_quit ||
        game->loot.source != 0u ||
        game->event_resume.active ||
        game->progress.notice.kind != FD2_FIELD_PROGRESS_NONE ||
        game->progress.resume != FD2_FIELD_PROGRESS_RESUME_NONE ||
        game->player_post_waiting_phase || game->turn_post_caller ||
        !stage_snapshot_supported(game->stage, game->units.count) ||
        game->units.count > FD2_SAVE_BATTLE_MAX_UNITS ||
        game->units.count > FD2_FIELD_MAX_UNITS ||
        game->roster_count > FD2_SAVE_BATTLE_MAX_ROSTER ||
        game->turn_number > 0xffu || game->camera_cell_x < 0 ||
        game->camera_cell_x > 0xff || game->camera_cell_y < 0 ||
        game->camera_cell_y > 0xff || game->cursor_cell_x < 0 ||
        game->cursor_cell_x > 0xff || game->cursor_cell_y < 0 ||
        game->cursor_cell_y > 0xff)
        return -1;
    size_t metadata_size = metadata_prefix_size(&game->metadata);
    if (metadata_size == 0u) return -1;

    /* snapshot 必须来自 fd2_save_file_get_battle_snapshot；只覆盖原版
     * writer 明确写回且已有 owner 的metadata来源/解析字段、完整roster、
     * 单位前缀、cell state、meta[0..17]。Loaded metadata整2211B归session；
     * fresh短资源尾保目标为原跨owner读之后的H策略，不声称原堆一致。
     * 其中 meta[9] 是独立 roster count，meta[10..13] 是资源值。 */
    export_metadata(&game->metadata, snapshot->metadata, metadata_size);
    memcpy(snapshot->roster, game->roster, sizeof(game->roster));
    memcpy(snapshot->unit_area, game->units.items,
           game->units.count * FD2_FIELD_UNIT_RECORD_SIZE);
    memcpy(snapshot->cell_state, game->cell_action_completed,
           sizeof(game->cell_action_completed));
    snapshot->meta[FD2_SAVE_BATTLE_META_TURN] =
        (uint8_t)game->turn_number;
    snapshot->meta[FD2_SAVE_BATTLE_META_UNIT_COUNT] =
        (uint8_t)game->units.count;
    snapshot->meta[FD2_SAVE_BATTLE_META_STAGE] = (uint8_t)game->stage;
    snapshot->meta[FD2_SAVE_BATTLE_META_CAMERA_X] =
        (uint8_t)game->camera_cell_x;
    snapshot->meta[FD2_SAVE_BATTLE_META_CAMERA_Y] =
        (uint8_t)game->camera_cell_y;
    snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_X] =
        (uint8_t)game->cursor_cell_x;
    snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_Y] =
        (uint8_t)game->cursor_cell_y;
    snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_REL_X] =
        (uint8_t)(game->cursor_cell_x - game->camera_cell_x);
    snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_REL_Y] =
        (uint8_t)(game->cursor_cell_y - game->camera_cell_y);
    /* field_secondary_menu_execute @0x19df7：meta[9] 是独立持久
     * roster count；meta[10..13] 是 DS:0x3bf3 资源值。 */
    snapshot->meta[FD2_SAVE_BATTLE_META_ROSTER_COUNT] =
        (uint8_t)game->roster_count;
    wr_u32_le(snapshot->meta + FD2_SAVE_BATTLE_META_RESOURCE_VALUE,
              game->resource_value);
    /* 原版 writer @code0 0xa0bc..0xa0dd。 */
    snapshot->meta[FD2_SAVE_BATTLE_META_OPTION_EFFECT] =
        game->option_values[2]; /* DS:0x3af9 */
    snapshot->meta[FD2_SAVE_BATTLE_META_OPTION_CAMERA] =
        game->option_values[3]; /* DS:0x1aab */
    snapshot->meta[FD2_SAVE_BATTLE_META_OPTION_MUSIC] =
        game->option_values[0]; /* DS:0x1e61 */
    snapshot->meta[FD2_SAVE_BATTLE_META_OPTION_SFX] =
        game->option_values[1]; /* DS:0x1e62 */
    return 0;
}

static int max_camera_cell(int map_cells, int view_cells) {
    int max = map_cells - view_cells;
    return max > 0 ? max : 0;
}

static int validate_import(const fd2_field_game *game,
                           const fd2_save_battle_snapshot *snapshot) {
    if (!game || !snapshot || !game->ready) return -1;
    /* sub_10010 @0x10010用snapshot metadata[0]选择FDSHAP。
     * 这里只校验已准备好的对应stage资源；跨stage先打开独立owner。
     * 模板长度来自资源，不能把0x8a3未知尾解析成可用模板。 */
    if (snapshot->metadata[0] != game->metadata.shape_index ||
        metadata_prefix_size(&game->metadata) == 0u)
        return -1;
    size_t count = snapshot->meta[FD2_SAVE_BATTLE_META_UNIT_COUNT];
    size_t stage = snapshot->meta[FD2_SAVE_BATTLE_META_STAGE];
    if (stage != game->stage || !stage_snapshot_supported(stage, count) || count == 0u ||
        snapshot->meta[FD2_SAVE_BATTLE_META_ROSTER_COUNT] >
            FD2_SAVE_BATTLE_MAX_ROSTER ||
        count > FD2_SAVE_BATTLE_MAX_UNITS ||
        count > FD2_FIELD_MAX_UNITS || game->map.width <= 0 ||
        game->map.height <= 0)
        return -1;
    for (size_t i = 0; i < count; i++) {
        fd2_field_unit unit;
        memcpy(&unit,
               snapshot->unit_area + i * FD2_FIELD_UNIT_RECORD_SIZE,
               sizeof(unit));
        if (!fd2_field_unit_is_hidden(&unit) &&
            (unit.x >= game->map.width || unit.y >= game->map.height))
            return -1;
        /* 普通renderer只跳hidden，不按F1的unit121/race10过滤。
         * fdicon_cache_append_unit @0x11019每ID复制12帧；须完整容纳方向/idle。 */
        if (!fd2_field_unit_is_hidden(&unit) &&
            (size_t)unit.unit_id >= game->sprites.frame_count / 12u)
            return -1;
    }
    if (snapshot->meta[FD2_SAVE_BATTLE_META_CAMERA_X] >
            max_camera_cell(game->map.width, FD2_FIELD_VIEW_CELLS_X) ||
        snapshot->meta[FD2_SAVE_BATTLE_META_CAMERA_Y] >
            max_camera_cell(game->map.height, FD2_FIELD_VIEW_CELLS_Y) ||
        snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_X] >
            game->map.width - 1 ||
        snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_Y] >
            game->map.height - 1 ||
        snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_X] <
            snapshot->meta[FD2_SAVE_BATTLE_META_CAMERA_X] ||
        snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_Y] <
            snapshot->meta[FD2_SAVE_BATTLE_META_CAMERA_Y] ||
        snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_REL_X] !=
            snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_X] -
            snapshot->meta[FD2_SAVE_BATTLE_META_CAMERA_X] ||
        snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_REL_Y] !=
            snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_Y] -
            snapshot->meta[FD2_SAVE_BATTLE_META_CAMERA_Y])
        return -1;
    return 0;
}

static int prepare_saved_map(const fd2_field_game *game,
        const fd2_save_battle_snapshot *snapshot, fd2_field_map *map) {
    if (!game->map.cells) return 0; /* 纯记录codec调用不拥有可重建map。 */
    if (fd2_field_map_open_stage(map, &game->field_archive, game->stage) != 0 ||
        map->width != game->map.width || map->height != game->map.height ||
        fd2_field_event_map_reset_cells(map) != 0 ||
        fd2_field_game_apply_completed_cells(game, map, snapshot->cell_state) != 0) {
        fd2_field_map_close(map);
        return -1;
    }
    return 0;
}

static int import_current_stage(
        fd2_field_game *game, const fd2_save_battle_snapshot *snapshot) {
    if (validate_import(game, snapshot) != 0) return -1;

    /* 先构造完整旁路副本；验证全部完成后才一次提交到 live session。 */
    fd2_field_metadata loaded_metadata = {0};
    if (fd2_field_metadata_open_mem(&loaded_metadata, snapshot->metadata,
                                    metadata_prefix_size(&game->metadata)) != 0)
        return -1;
    /* sub_10010@101c3..101cf：解析域仍取资源长度，恢复域是完整8a3h。 */
    memcpy(loaded_metadata.source_bytes, snapshot->metadata,
           sizeof(loaded_metadata.source_bytes));
    loaded_metadata.source_size = sizeof(loaded_metadata.source_bytes);
    fd2_field_map loaded_map = {0};
    /* sub_10010 @0x10010每次从FDFIELD重读闭箱底图再调sub_12263。
     * 不能沿用当前已开箱map，否则Load旧档无法恢复闭箱。无map的纯记录
     * 调用仍只转换codec；真实资源session必须先预备完整map shadow。 */
    if (prepare_saved_map(game, snapshot, &loaded_map) != 0) {
        fd2_field_map_close(&loaded_map);
        fd2_field_metadata_close(&loaded_metadata);
        return -1;
    }
    fd2_field_units loaded = {0};
    loaded.count = snapshot->meta[FD2_SAVE_BATTLE_META_UNIT_COUNT];
    memcpy(loaded.items, snapshot->unit_area,
           loaded.count * FD2_FIELD_UNIT_RECORD_SIZE);
    for (size_t i = 0; i < loaded.count; i++) {
        loaded.walk_frames[i] = 1;
        loaded.source_template_indices[i] = FD2_FIELD_UNIT_NO_TEMPLATE;
    }
    /* sub_10010@1036a..1039c按raw顺序/当前ID调用11019，10391将返回class
     * 写回raw+2；手工2986f只建cache，不含这个写点，不改共享restore helper。
     * 必须先于live交接；失败仍保留原session及其资源owner。 */
    if (fd2_field_units_sprite_cache_restore(&loaded) != 0) {
        fd2_field_map_close(&loaded_map);
        fd2_field_metadata_close(&loaded_metadata);
        return -1;
    }
    for (size_t i = 0; i < loaded.count; i++)
        loaded.items[i].sprite_cache_class = loaded.sprite_cache_classes[i];

    fd2_field_metadata_close(&game->metadata);
    game->metadata = loaded_metadata;
    if (loaded_map.cells) {
        fd2_field_map_close(&game->map);
        game->map = loaded_map;
    }
    memcpy(game->roster, snapshot->roster, sizeof(game->roster));
    game->roster_count = snapshot->meta[FD2_SAVE_BATTLE_META_ROSTER_COUNT];
    fd2_field_path_close(&game->move_range);
    game->move_path_length = 0;
    game->move_preview_valid = 0;
    game->camera_pixel_offset_x = 0;
    game->camera_pixel_offset_y = 0;
    game->units = loaded;
    /* sub_4E809 @0x4e809按stage-1取31B准备记录，stage0没有此行。 */
    game->stage_runtime_entry_offset = game->stage ?
        0x238du + (uint32_t)(game->stage - 1u) * 31u : 0u;
    /* sub_10010恢复完整32B，metadata仍只有16个已确认action槽。
     * 未使用高16B也是快照owner，跨容器保存时不得丢失。 */
    memcpy(game->cell_action_completed, snapshot->cell_state,
           sizeof(game->cell_action_completed));
    game->turn_number = snapshot->meta[FD2_SAVE_BATTLE_META_TURN];
    /* 原版 loader 随后直接进入 field controller；其交互边界是玩家
     * side 2。meta 中没有独立 active-side 字段。 */
    game->active_side = 2;
    game->phase_unit_cursor = 0;
    game->phase_ai_pass = 0;
    game->focus_cycle_unit = 0; /* sub_10010 @0x10010尾53AE9=0；失败不交接。 */
    game->camera_cell_x = snapshot->meta[FD2_SAVE_BATTLE_META_CAMERA_X];
    game->camera_cell_y = snapshot->meta[FD2_SAVE_BATTLE_META_CAMERA_Y];
    game->cursor_cell_x = snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_X];
    game->cursor_cell_y = snapshot->meta[FD2_SAVE_BATTLE_META_FOCUS_Y];
    game->resource_value = rd_u32_le(
        snapshot->meta + FD2_SAVE_BATTLE_META_RESOURCE_VALUE);
    game->option_values[0] =
        snapshot->meta[FD2_SAVE_BATTLE_META_OPTION_MUSIC];
    game->option_values[1] =
        snapshot->meta[FD2_SAVE_BATTLE_META_OPTION_SFX];
    game->option_values[2] =
        snapshot->meta[FD2_SAVE_BATTLE_META_OPTION_EFFECT];
    game->option_values[3] =
        snapshot->meta[FD2_SAVE_BATTLE_META_OPTION_CAMERA];

    game->selected_unit = -1;
    fd2_image_free(&game->detail_portrait);
    game->detail_unit = -1;
    game->detail_visible = 0;
    game->detail_page = FD2_FIELD_DETAIL_EQUIPMENT;
    game->detail_acknowledged_unit = -1;
    game->command_selected = -1;
    memset(game->command_disabled, 0, sizeof(game->command_disabled));
    memset(game->command_open_disabled, 0, sizeof(game->command_open_disabled));
    game->command_highlight_phase = 0;
    game->command_animation_phase = 0;
    game->command_animation_opening = 0;
    game->last_command_highlight_ms = 0;
    game->magic_list_selected = 0;
    game->item_list_selected = 0; /* 临时raw槽owner仅在成功Load交接时清除。 */
    game->item_give_recipient = game->item_give_selected = 0;
    game->item_transfer_committed = 0;
    /* Load不引用原53EC8；仅丢弃奖励/状态UI续态，experience_value保持。 */
    memset(&game->progress, 0, sizeof(game->progress));
    memset(&game->loot, 0, sizeof(game->loot));
    memset(&game->event_resume, 0, sizeof(game->event_resume));
    game->runtime_host_quit = 0;
    game->turn_post_caller = FD2_FIELD_TURN_POST_NONE;
    game->magic_target_id = 0;
    memset(game->magic_target_candidates, 0, sizeof(game->magic_target_candidates));
    game->magic_target_count = 0;
    game->magic_target_cycle = 0;
    fd2_field_system_menu_init(&game->system_menu);
    fd2_field_system_menu_set_options(&game->system_menu,
                                      game->option_values);
    game->last_system_action = FD2_FIELD_SYSTEM_ACTION_NONE;
    game->manual_slot_picker.open = 0;
    game->system_result_fragment = 0;
    game->system_result_until_ms = 0;
    game->manual_slot_result_fragment = 0;
    game->manual_slot_result_until_ms = 0;
    game->attack_target = -1;
    game->last_attack_valid = 0;
    game->last_counterattack_valid = 0;
    game->last_attack_strikes = 0;
    game->last_counterattack_strikes = 0;
    game->interaction = FD2_FIELD_INTERACTION_BROWSE;
    game->event_log_count = 0;
    game->event_total_count = 0;
    game->unhandled_event_count = 0;
    game->dropped_event_count = 0;
    game->failure = FD2_FIELD_FAILURE_NONE;
    game->pending_cell_event.valid = 0;
    /* 只有成功active Load提交才丢弃controller续行；验证失败不改owner。 */
    game->player_post_waiting_phase = 0;
    game->player_post_actor = 0;
    memset(&game->failure_notice, 0, sizeof(game->failure_notice));
    game->phase_next_action_ms = 0;
    game->last_idle_ms = 0;
    game->last_terrain_visual_ms = 0;
    game->last_range_visual_ms = 0;
    /* sub_10010 @0x10010（原登记同名）不读写53ECC；Load只恢复记录，
     * 保留既有结果锁存，首次查询仍由117e7实际actor返回的1197b调用。 */
    game->ordinary_display_mode = 1; /* sub_10010返回controller的普通cursor。 */
    return 0;
}

/* 只借外部owner，绝不保存/复制其RNG状态，也不调用它们做预检。 */
static void carry_runtime_owners(fd2_field_game *dst,
                                  const fd2_field_game *src) {
    dst->battle_result = src->battle_result; /* 跨stage资源替换亦不新增结果查询。 */
    dst->attack_target_allowed = src->attack_target_allowed;
    dst->attack_target_userdata = src->attack_target_userdata;
    dst->attack_rng = src->attack_rng;
    dst->attack_rng_userdata = src->attack_rng_userdata;
    dst->physical_present = src->physical_present;
    dst->physical_present_userdata = src->physical_present_userdata;
    dst->magic_present = src->magic_present;
    dst->magic_present_userdata = src->magic_present_userdata;
    dst->runtime_present = src->runtime_present;
    dst->runtime_present_userdata = src->runtime_present_userdata;
    dst->event_preflight = src->event_preflight;
    dst->event_preflight_userdata = src->event_preflight_userdata;
    dst->visual_owner = src->visual_owner;
    dst->visual_now_ns = src->visual_now_ns;
    dst->attack_critical_base = src->attack_critical_base;
    dst->attack_critical_base_userdata = src->attack_critical_base_userdata;
    dst->progress_preflight = src->progress_preflight;
    dst->progress_preflight_userdata = src->progress_preflight_userdata;
    dst->loot_preflight = src->loot_preflight;
    dst->loot_preflight_userdata = src->loot_preflight_userdata;
    dst->music_request = src->music_request;
    dst->music_request_userdata = src->music_request_userdata;
    dst->experience_value = src->experience_value;
    dst->message_number = src->message_number;
    dst->message_new_fragment = src->message_new_fragment;
    dst->message_old_fragment = src->message_old_fragment;
    dst->save_resource_available = src->save_resource_available;
}

int fd2_field_game_import_battle_snapshot(
        fd2_field_game *game, const fd2_save_battle_snapshot *snapshot) {
    if (!game || !game->ready || !snapshot ||
        !stage_snapshot_supported(snapshot->meta[FD2_SAVE_BATTLE_META_STAGE],
            snapshot->meta[FD2_SAVE_BATTLE_META_UNIT_COUNT])) return -1;
    size_t stage = snapshot->meta[FD2_SAVE_BATTLE_META_STAGE];
    if (stage == game->stage) return import_current_stage(game, snapshot);
    /* font借FDOTHER的内存；必须沿用App活着的archive，不能关掉临时
     * archive后把悬空glyph指针交给新Game。资源准备不写VGA/phase。 */
    if (!game->fdother) return -1;
    fd2_field_game *loaded = calloc(1, sizeof(*loaded));
    if (!loaded) return -1;
    int result = fd2_field_game_open_resources(loaded, game->fdother, stage);
    if (result == 0) {
        carry_runtime_owners(loaded, game);
        result = import_current_stage(loaded, snapshot);
    }
    if (result == 0) {
        fd2_field_game old = *game;
        *game = *loaded;
        free(loaded);
        fd2_field_game_close(&old);
    } else {
        fd2_field_game_close(loaded);
        free(loaded);
    }
    return result;
}

static int snapshot_is_importable(const fd2_field_game *game,
                                  const fd2_save_battle_snapshot *snapshot) {
    if (!game || !game->ready || !snapshot ||
        !stage_snapshot_supported(snapshot->meta[FD2_SAVE_BATTLE_META_STAGE],
            snapshot->meta[FD2_SAVE_BATTLE_META_UNIT_COUNT])) return 0;
    size_t stage = snapshot->meta[FD2_SAVE_BATTLE_META_STAGE];
    fd2_field_map map = {0};
    if (stage == game->stage) {
        int available = validate_import(game, snapshot) == 0 && prepare_saved_map(game, snapshot, &map) == 0;
        fd2_field_map_close(&map);
        return available;
    }
    if (!game->fdother) return 0;
    fd2_field_game *resources = calloc(1, sizeof(*resources));
    if (!resources) return 0;
    int available = fd2_field_game_open_resources(resources, game->fdother, stage) == 0 &&
                    validate_import(resources, snapshot) == 0 &&
                    prepare_saved_map(resources, snapshot, &map) == 0;
    fd2_field_map_close(&map);
    fd2_field_game_close(resources);
    free(resources);
    return available;
}

int fd2_field_game_save_resource_available(const fd2_field_game *game,
                                           const char *path) {
    if (!game || !path || !game->ready) return 0;
    fd2_save_file save = {0};
    fd2_save_battle_snapshot snapshot;
    int available = fd2_save_file_open(&save, path) == 0 &&
                    fd2_save_file_get_battle_snapshot(&save, &snapshot) == 0 &&
                    snapshot_is_importable(game, &snapshot);
    fd2_save_file_close(&save);
    return available;
}

int fd2_field_game_save_active(fd2_field_game *game, const char *path) {
    /* 同步17aed期间不形成保存边界；正式输入不会进入SYSTEM，此门也
     * 保护直接后端调用，且须在尝试打开/新建目标容器之前拒绝。 */
    if (!game || !path || !game->ready || game->detail_visible) return -1;
    fd2_save_file save = {0};
    fd2_save_battle_snapshot snapshot;
    if (fd2_save_file_open_for_update(&save, path) != 0) return -1;
    if (fd2_save_file_get_battle_snapshot(&save, &snapshot) != 0 ||
        fd2_field_game_export_battle_snapshot(game, &snapshot) != 0 ||
        fd2_save_file_update_battle_snapshot(&save, &snapshot) != 0 ||
        fd2_save_file_write(&save, path) != 0) {
        fd2_save_file_close(&save);
        return -1;
    }
    fd2_save_file_close(&save);
    game->save_resource_available = 1;
    return 0;
}

int fd2_field_game_load_active(fd2_field_game *game, const char *path) {
    if (!game || !path || !game->ready) return -1;
    fd2_save_file save = {0};
    fd2_save_battle_snapshot snapshot;
    if (fd2_save_file_open(&save, path) != 0 ||
        fd2_save_file_get_battle_snapshot(&save, &snapshot) != 0) {
        fd2_save_file_close(&save);
        return -1;
    }
    fd2_save_file_close(&save);
    /* import 在任何 live 写入前完成全部语义验证。 */
    return fd2_field_game_import_battle_snapshot(game, &snapshot);
}

int fd2_field_game_save_manual_slot(fd2_field_game *game, const char *path,
                                    size_t slot_index) {
    if (!game || !path || !game->ready || game->failure != FD2_FIELD_FAILURE_NONE ||
        game->detail_visible ||
        game->runtime_host_quit || game->loot.source != 0u || game->event_resume.active || game->loot.child.active ||
        game->progress.notice.kind != FD2_FIELD_PROGRESS_NONE ||
        game->progress.resume != FD2_FIELD_PROGRESS_RESUME_NONE ||
        game->player_post_waiting_phase || game->turn_post_caller || slot_index >= FD2_SAVE_SLOT_COUNT ||
        game->stage > 0xfeu || game->roster_count > FD2_SAVE_MAX_UNITS)
        return -1;
    fd2_save_manual_state state = {0};
    state.stage_id = (uint8_t)game->stage;
    state.unit_count = (uint8_t)game->roster_count;
    state.gold_or_flags = game->resource_value;
    /* manual slot meta +6..+9 的原版顺序是 camera/effect/music/SFX。 */
    state.options[0] = game->option_values[3];
    state.options[1] = game->option_values[2];
    state.options[2] = game->option_values[0];
    state.options[3] = game->option_values[1];
    /* field_manual_slot_save @0x2968d（原sub_2968D）复制准备owner完整persistent表；
     * 本API只提供后端，不是战场入口。旧save误名@0x29620实际为详情选择。 */
    memcpy(state.unit_area, game->roster, sizeof(state.unit_area));
    return fd2_save_manual_state_save(path, slot_index, &state);
}

/* 准备页只借全局单位浏览资源，不用未支持战场作可关闭的假session，
 * 也不为打开26行town/NoTown而扩大stage.capability/active快照支持门。 */
typedef struct {
    fd2_archive dato_archive, fdtxt_archive;
    fd2_text_entry ui_text;
    fd2_font font;
    fd2_map_sprite_bank sprites;
    fd2_field_info_assets info_assets;
} manual_resources;

static void manual_resources_close(manual_resources *resources) {
    fd2_field_info_assets_close(&resources->info_assets);
    fd2_map_sprite_bank_close(&resources->sprites);
    fd2_text_entry_close(&resources->ui_text);
    fd2_archive_close(&resources->fdtxt_archive);
    fd2_archive_close(&resources->dato_archive);
    memset(resources, 0, sizeof(*resources));
}

static int manual_resources_open(manual_resources *resources,const fd2_archive *fdother) {
    if (fd2_archive_open(&resources->dato_archive,fd2_asset_path(FD2_DATO))!=0 ||
        fd2_archive_open(&resources->fdtxt_archive,fd2_asset_path(FD2_FDTXT))!=0 ||
        fd2_text_entry_open_entry(&resources->ui_text,&resources->fdtxt_archive,0)!=0 ||
        fd2_font_open_fdother(&resources->font,fdother,4)!=0 ||
        fd2_map_sprite_bank_open(&resources->sprites,fd2_asset_path(FD2_FDICON))!=0 ||
        fd2_field_info_assets_open(&resources->info_assets,fdother)!=0) return -1;
    const uint8_t *palette;size_t size;
    if (fd2_archive_get(fdother,0,&palette,&size)!=0 || size<768) return -1;
    return 0;
}
int fd2_field_game_validate_manual_state(const fd2_save_manual_state *state) {
    /* field_manual_slot_load @0x2986f恢复准备表，不运行1088d、不把slot
     * 当active。codec可保存32人；这里不添加出阵选择器的16人容量门。 */
    if (!state || state->unit_count>FD2_SAVE_MAX_UNITS ||
        !fd2_field_prepare_stage_is_valid(state->stage_id)) return -1;
    fd2_archive fdother = {0};
    manual_resources *resources = calloc(1, sizeof(*resources));
    if (!resources) return -1;
    int result = fd2_archive_open(&fdother, fd2_asset_path(FD2_FDOTHER));
    if (result == 0)
        result = manual_resources_open(resources,&fdother);
    fd2_vga *checked = result == 0 && state->unit_count ? calloc(1, sizeof(*checked)) : NULL;
    if (result == 0 && state->unit_count && !checked) result = -1;
    for (size_t i = 0; result == 0 && i < state->unit_count; i++) {
        fd2_field_unit unit;
        fd2_image portrait = {0};
        memcpy(&unit, state->unit_area + i * sizeof(unit), sizeof(unit));
        /* 准备页可浏览全部持久成员（不套战场hidden/F1过滤），先保证
         * 全局资源组和服务1b750派生可用；预检只在80B副本上执行。 */
        if ((size_t)unit.unit_id >= resources->sprites.frame_count / 12u ||
            fd2_field_prepare_item_recompute(&unit) != 0 ||
            !fd2_field_detail_upper_is_ready(&resources->info_assets, &resources->font,
                &resources->ui_text, &unit) ||
            fd2_portrait_decode_frame(&portrait, &resources->dato_archive, unit.unit_id, 0) != 0 ||
            portrait.width != 80 || portrait.height != 80 ||
            fd2_field_item_list_draw(checked, &resources->info_assets, &resources->font,
                &resources->ui_text, &unit, -1) != 0 ||
            (fd2_field_unit_magic_list_build(&unit, NULL, 0) &&
             fd2_field_magic_list_draw(checked, &resources->info_assets, &resources->font,
                &resources->ui_text, &unit, -1) != 0))
            result = -1;
        fd2_image_free(&portrait);
    }
    free(checked);
    manual_resources_close(resources);
    fd2_archive_close(&fdother);
    free(resources);
    return result;
}

int fd2_field_game_load_manual_slot(fd2_field_game *game, const char *path,
                                    size_t slot_index) {
    /* field_manual_slot_load @0x2986f（原登记同名）只恢复城镇准备owner，
     * 出阵后才按stage重建战场。此旧Game签名没有App准备owner，继续明确
     * 拒绝假active恢复；正式标题/酒店用manual_state_load+validate交接。 */
    (void)game;
    (void)path;
    (void)slot_index;
    return -1;
}

int fd2_field_game_execute_storage_action(
        fd2_field_game *game, fd2_field_system_action action,
        const char *path, size_t *result_fragment) {
    if (result_fragment) *result_fragment = 0;
    if (!game || !path || !game->ready ||
        (action != FD2_FIELD_SYSTEM_ACTION_SAVE &&
         action != FD2_FIELD_SYSTEM_ACTION_LOAD))
        return -1;

    size_t fragment = 0;
    if (action == FD2_FIELD_SYSTEM_ACTION_SAVE) {
        int success = fd2_field_game_save_active(game, path) == 0;
        (void)fd2_field_system_menu_get_last_result_fragment(
            &game->system_menu, success, &fragment);
        fd2_field_game_set_save_resource_available(
            game, fd2_field_game_save_resource_available(game, path));
        if (result_fragment) *result_fragment = fragment;
        return success;
    }

    /* 成功导入会重置 system_menu，因此必须先保存 0x19e 结果片段。 */
    (void)fd2_field_system_menu_get_last_result_fragment(
        &game->system_menu, 1, &fragment);
    int success = fd2_field_game_load_active(game, path) == 0;
    fd2_field_game_set_save_resource_available(game, success);
    if (result_fragment) *result_fragment = success ? fragment : 0;
    return success;
}
