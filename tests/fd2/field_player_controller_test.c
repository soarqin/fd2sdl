/* B1.4c1b：field_player_unit_action @0x18890、field_controller_input
 * @0x117e7、sub_13565 @0x13565 的共享pending与异步phase续行。
 * 合成session只验证已确认的状态顺序，不代替原版WGC运行对照。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "field_game.h"
#include "settings.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "CHECK failed at %s:%d: %s\n", __FILE__, __LINE__, #expr); \
    return 1; } } while (0)

typedef struct {
    fd2_field_game game;
    uint32_t cells[64];
    fd2_terrain_attr attr;
    size_t rng_calls;
} fixture;

/* 显式core ACK保留本测试后置/错误顺序，不等同提示时钟或按键验收。 */
static int automatic_and_ack(fd2_field_game *game) {
    int result=fd2_field_game_process_automatic_action(game);
    if(result<0)return result;
    for(unsigned i=0;i<1024;i++) {
        fd2_field_progress_notice notice;
        int pending=fd2_field_game_progress_peek(game,&notice);
        if(pending<0)return -1;
        if(!pending) {
            for(size_t j=0;j<game->event_log_count;j++)game->event_log[j].presentation_deferred=0;
            pending=fd2_field_game_progress_resume(game);
            if(pending<0)return -1;
            if(!pending)return result;
        }
        if(fd2_field_game_progress_ack(game)!=0)return -1;
    }
    return -1;
}
static uint32_t rng(void *data) { (*(size_t *)data)++; return 0; }

static void unit(fd2_field_unit *u, uint8_t side, uint8_t x, uint8_t y) {
    memset(u, 0, sizeof(*u));
    u->side = side;
    u->x = x; u->y = y;
    u->hp = u->hp_max = 50;
    u->movement_profile = 1;
    u->movement_points = 3;
    u->ai_behavior_raw = 8; /* 原版确认的无common-tail返回。 */
    ((uint8_t *)u)[0x0a] = 0x40;
    ((uint8_t *)u)[0x0b] = 0;
}

static void init(fixture *f) {
    memset(f, 0, sizeof(*f));
    fd2_field_game *g = &f->game;
    memset(g->metadata.turn_events, 0xff, sizeof(g->metadata.turn_events));
    memset(g->metadata.cell_lookup, 0xff, sizeof(g->metadata.cell_lookup));
    g->ready = 1;
    g->turn_number = 1;
    g->active_side = 2;
    g->selected_unit = -1;
    g->command_selected = -1;
    g->detail_unit = -1;
    g->attack_target = -1;
    g->interaction = FD2_FIELD_INTERACTION_BROWSE;
    g->map.width = g->map.height = 8;
    g->map.cells = f->cells;
    /* 正式1088d/10010已4df4c；合成地图也以FF raw3进入18890。 */
    for (size_t i=0;i<64u;i++) f->cells[i]=UINT32_C(0xff000000);
    g->terrain.attrs = &f->attr;
    g->terrain.attr_count = 1;
    f->attr.movement_cost_class = 0; /* profile1 class0成本1；class1成本20。 */
    g->units.count = 3;
    unit(&g->units.items[0], 2, 1, 1);
    unit(&g->units.items[1], 0, 6, 6);
    unit(&g->units.items[2], 2, 7, 7);
    g->cursor_cell_x = g->cursor_cell_y = 1;
    g->attack_rng = rng;
    g->attack_rng_userdata = &f->rng_calls;
}

static void close_fixture(fixture *f) {
    fd2_field_path_close(&f->game.move_range);
    free(f->game.move_path);
}

static int command_at(fixture *f, int x, int y) {
    fd2_field_game *g = &f->game;
    CHECK(fd2_field_game_confirm_cursor(g) == 0);
    g->cursor_cell_x = x; g->cursor_cell_y = y;
    CHECK(fd2_field_game_confirm_cursor(g) == 0);
    CHECK(fd2_field_game_execute_move(g, NULL, 0) == 0);
    CHECK(g->interaction == FD2_FIELD_INTERACTION_COMMAND);
    return 0;
}

/* field_player_command_execute @0x18d8c：空物品栏、没有法术或状态封锁都在展开后检查。 */
static int test_command_opening(void) {
    static const uint8_t ids[] = { 17, 18, 19, 20, 33, 34, 35 };
    for (size_t i = 0; i < sizeof(ids); ++i) {
        for (int moved = 0; moved <= 1; ++moved) {
            fixture f; init(&f);
            fd2_field_game *g = &f.game;
            fd2_field_unit *actor = &g->units.items[0];
            actor->unit_id = ids[i];
            actor->detail_status[2] = 1;
            for (size_t j = 10; j < 26; j += 2) ((uint8_t *)actor)[j] = 0x80;
            CHECK(command_at(&f, 1 + moved, 1) == 0);
            int blocked = moved && ids[i] != 18 && ids[i] != 19 && ids[i] != 34;
            CHECK(g->command_open_disabled[FD2_FIELD_COMMAND_ATTACK] == 1);
            CHECK(g->command_open_disabled[FD2_FIELD_COMMAND_MAGIC] == blocked);
            CHECK(!g->command_open_disabled[FD2_FIELD_COMMAND_ITEM]);
            CHECK(!g->command_open_disabled[FD2_FIELD_COMMAND_WAIT]);
            CHECK(g->command_disabled[FD2_FIELD_COMMAND_MAGIC] &&
                  g->command_disabled[FD2_FIELD_COMMAND_ITEM] &&
                  g->command_selected == FD2_FIELD_COMMAND_WAIT);
            CHECK(fd2_field_game_select_command_direction(g, FD2_FIELD_COMMAND_DIRECTION_LEFT) == 0);
            CHECK(fd2_field_game_select_command_direction(g, FD2_FIELD_COMMAND_DIRECTION_RIGHT) == 0);
            CHECK(!f.rng_calls && g->command_selected == FD2_FIELD_COMMAND_WAIT);
            close_fixture(&f);
        }
    }
    return 0;
}

static int test_zero_movement_command_and_cancel(void) {
    fixture f; init(&f);
    fd2_field_game *g = &f.game;
    g->units.items[0].movement_points = 0;
    fd2_field_units before = g->units;
    CHECK(fd2_field_game_confirm_cursor(g) == 0);
    CHECK(g->interaction == FD2_FIELD_INTERACTION_UNIT_SELECTED);
    size_t reachable = 0;
    for (int y = 0; y < g->map.height; y++)
        for (int x = 0; x < g->map.width; x++)
            reachable += fd2_field_path_is_destination(&g->move_range, x, y) != 0;
    CHECK(reachable == 1 && fd2_field_path_is_destination(&g->move_range, 1, 1));
    CHECK(fd2_field_game_move_cursor(g, 1, 0) == 1);
    CHECK(fd2_field_game_confirm_cursor(g) == -1 && !g->move_preview_valid);
    CHECK(g->units.items[0].x == 1 && g->units.items[0].y == 1);
    CHECK(fd2_field_game_move_cursor(g, -1, 0) == 1);
    CHECK(fd2_field_game_confirm_cursor(g) == 0);
    CHECK(fd2_field_game_execute_move(g, NULL, 0) == 0);
    CHECK(g->interaction == FD2_FIELD_INTERACTION_COMMAND && g->move_path_length == 0);
    CHECK(fd2_field_game_cancel_selection(g) == 1);
    CHECK(g->interaction == FD2_FIELD_INTERACTION_UNIT_SELECTED);
    CHECK(fd2_field_game_cancel_selection(g) == 1);
    CHECK(g->interaction == FD2_FIELD_INTERACTION_BROWSE && g->selected_unit == -1);
    /* execute_move将walk_frames呈现缓存归静止帧1；80B记录/其余旁路均不变。 */
    before.walk_frames[0] = 1;
    CHECK(memcmp(&before, &g->units, sizeof(before)) == 0 && f.rng_calls == 0);
    CHECK(g->turn_number == 1 && g->active_side == 2 && !g->pending_cell_event.valid);
    fd2_field_path_result range = FD2_FIELD_PATH_RESULT_INITIALIZER;
    g->units.items[0].movement_profile = UINT8_MAX;
    CHECK(fd2_field_game_compute_move_range(g, 0, &range) == -1 && !range.nodes);
    close_fixture(&f);
    return 0;
}

static int frozen(fixture *f) {
    fd2_field_game *g = &f->game;
    fd2_field_game before = *g;
    size_t calls = f->rng_calls;
    CHECK(fd2_field_game_finish_unit_action(g) == -1);
    CHECK(fd2_field_game_confirm_cursor(g) == -1);
    CHECK(fd2_field_game_cancel_selection(g) == 0);
    CHECK(automatic_and_ack(g) == -1);
    CHECK(fd2_field_game_resume_player_controller(g) == -1);
    CHECK(!memcmp(g, &before, sizeof(before)) && calls == f->rng_calls);
    return 0;
}

static int test_cancel_refocus_after_scroll(void) {
    for (int command = 0; command <= 1; ++command) {
        fixture f; init(&f);
        fd2_field_game *g = &f.game;
        uint32_t cells[24 * 24];
        for (size_t i = 0; i < 24 * 24; ++i) cells[i] = UINT32_C(0xff000000);
        g->map.cells = cells;
        g->map.width = g->map.height = 24;
        g->cursor_cell_x = g->units.items[0].x = 7;
        g->cursor_cell_y = g->units.items[0].y = 14;
        g->camera_cell_y = 13;
        CHECK(fd2_field_game_confirm_cursor(g) == 0);
        CHECK(fd2_field_game_move_cursor(g, 0, -1) == 1);
        CHECK(fd2_field_game_move_cursor(g, 0, -1) == 1);
        CHECK(g->camera_cell_y == 11 && g->cursor_cell_y == 12);
        if (command) {
            CHECK(fd2_field_game_confirm_cursor(g) == 0);
            CHECK(fd2_field_game_execute_move(g, NULL, 0) == 0);
            CHECK(g->interaction == FD2_FIELD_INTERACTION_COMMAND);
            CHECK(g->units.items[0].y == 12 && g->camera_cell_y == 11);
        }
        CHECK(fd2_field_game_cancel_selection(g) == 1);
        CHECK(g->interaction == (command ? FD2_FIELD_INTERACTION_UNIT_SELECTED : FD2_FIELD_INTERACTION_BROWSE));
        CHECK(g->cursor_cell_x == 7 && g->cursor_cell_y == 14);
        CHECK(g->units.items[0].x == 7 && g->units.items[0].y == 14);
        CHECK(g->camera_cell_x == 0 && g->camera_cell_y == 11);
        CHECK(!fd2_field_unit_has_acted(&g->units.items[0]) && f.rng_calls == 0);
        CHECK(!g->pending_cell_event.valid && !g->player_post_waiting_phase);
        close_fixture(&f);
    }
    return 0;
}

static int test_full_path_last_match_and_cancel(void) {
    fixture f; init(&f);
    fd2_field_game *g = &f.game;
    g->pending_cell_event = (fd2_field_pending_cell_event){1, 99, 9};
    f.cells[1 * 8 + 2] = UINT32_C(0xff010000);
    f.cells[1 * 8 + 3] = UINT32_C(0xff020000);
    g->metadata.cell_lookup[0] = (fd2_field_cell_lookup){7, 0};
    g->metadata.cell_lookup[1] = (fd2_field_cell_lookup){9, 0};
    CHECK(command_at(&f, 4, 1) == 0);
    CHECK(g->units.items[0].x == 4 && g->pending_cell_event.valid);
    CHECK(g->pending_cell_event.action == 9 && g->pending_cell_event.source_slot == 1);
    CHECK(g->event_log_count == 0 && !fd2_field_unit_has_acted(&g->units.items[0]));
    CHECK(g->units.items[0].direction == 0 && f.rng_calls == 0);
    /* 无效/禁用确认与下级攻击目标取消都保留移动及共享slot。 */
    g->command_selected = FD2_FIELD_COMMAND_MAGIC;
    fd2_field_game before = *g;
    CHECK(fd2_field_game_confirm_command(g) == -1);
    CHECK(!memcmp(g, &before, sizeof(before)));
    g->units.items[1].x = 5; g->units.items[1].y = 1;
    CHECK(fd2_field_game_begin_attack(g) == 0);
    CHECK(fd2_field_game_cancel_attack(g) == 1);
    CHECK(g->interaction == FD2_FIELD_INTERACTION_COMMAND);
    CHECK(g->units.items[0].x == 4 && g->pending_cell_event.action == 9);
    CHECK(fd2_field_game_cancel_selection(g) == 1);
    CHECK(g->interaction == FD2_FIELD_INTERACTION_UNIT_SELECTED);
    CHECK(g->units.items[0].x == 1 && g->cursor_cell_x == 1);
    CHECK(!g->pending_cell_event.valid && !g->player_post_waiting_phase);
    CHECK(fd2_field_game_cancel_selection(g) == 1);
    CHECK(g->interaction == FD2_FIELD_INTERACTION_BROWSE && g->active_side == 2);
    CHECK(!fd2_field_unit_has_acted(&g->units.items[0]) && f.rng_calls == 0);
    close_fixture(&f);
    return 0;
}

static int test_final_lookup_after_acted_and_no_retry(void) {
    for (int final_match = 0; final_match < 2; final_match++) {
        fixture f; init(&f);
        fd2_field_game *g = &f.game;
        f.cells[1 * 8 + 2] = UINT32_C(0xff010000);
        f.cells[1 * 8 + 3] = UINT32_C(0xff020000);
        g->metadata.cell_lookup[0] = (fd2_field_cell_lookup){7, 0};
        g->metadata.cell_lookup[1] = (fd2_field_cell_lookup){9, (uint8_t)(final_match ? 1 : 2)};
        CHECK(command_at(&f, 3, 1) == 0);
        CHECK(g->pending_cell_event.action == 7);
        CHECK(fd2_field_game_finish_unit_action(g) == -1);
        CHECK(g->failure == FD2_FIELD_FAILURE_EVENT_UNSUPPORTED);
        CHECK(fd2_field_unit_has_acted(&g->units.items[0]));
        CHECK(g->units.items[0].x == 3 && g->selected_unit == -1);
        CHECK(g->failure_notice.action == (final_match ? 9 : 7));
        CHECK(g->failure_notice.slot == (final_match ? 1u : 0u));
        CHECK(g->failure_notice.x == 3 && g->failure_notice.unit_index == 0);
        CHECK(g->event_log_count == 1 && f.rng_calls == 0);
        CHECK(frozen(&f) == 0);
        close_fixture(&f);
    }
    return 0;
}

static int test_wait_recovery_and_special_cell_gate(void) {
    for (int which = 0; which < 6; which++) {
        fixture f; init(&f);
        fd2_field_game *g = &f.game;
        g->units.items[0].hp = which == 1 ? 49 : 25;
        if (which == 2) g->units.items[0].detail_status[0] = 1;
        CHECK(command_at(&f, which == 3 ? 2 : 1, 1) == 0);
        if (which == 4) g->units.items[0].detail_status[1] = 1;
        if (which == 5) {
            f.attr.flags = 0x20;g->metadata.cell_actions[0].mode = 9;
            /* 非0/1 mode按WORD调用原90槽表；mode9本身不是拒绝理由。
             * 90是表外负例，保原“提交前失败、原owner无写入”性质。 */
            g->metadata.cell_actions[0].param = 90;
        }
        uint16_t before = g->units.items[0].hp;
        if (which == 5) {
            g->pending_cell_event = (fd2_field_pending_cell_event){1, 7, 3};
            CHECK(fd2_field_game_finish_unit_action(g) == -1);
            CHECK(g->failure == FD2_FIELD_FAILURE_ACTION);
            CHECK(g->failure_notice.action == UINT8_MAX);
            CHECK(!fd2_field_unit_has_acted(&g->units.items[0]));
            CHECK(g->units.items[0].hp == before && g->pending_cell_event.action == 7);
            CHECK(frozen(&f) == 0);
        } else {
            CHECK(fd2_field_game_finish_unit_action(g) == 0);
            CHECK(g->units.items[0].hp == (which == 0 ? 35 : which == 1 ? 50 : before));
            CHECK(fd2_field_unit_has_acted(&g->units.items[0]));
            CHECK(!g->pending_cell_event.valid && !g->player_post_waiting_phase);
        }
        CHECK(f.rng_calls == 0);
        close_fixture(&f);
    }
    return 0;
}

static int test_13565_gate_and_selection_cancel(void) {
    for (int which = 0; which < 5; which++) {
        fixture f; init(&f);
        fd2_field_game *g = &f.game;
        fd2_field_unit *other = &g->units.items[2];
        g->units.items[0].detail_status[1] = 1; /* Enter详情来源原actor，不满足13565。 */
        if (which == 0) other->hp = 0; /* HP0且未hidden仍阻止phase。 */
        if (which == 1) other->flags = 4; /* bit04也阻止phase。 */
        if (which == 2) other->detail_status[1] = 1;
        if (which == 3) other->flags = 0x80;
        if (which == 4) other->flags = 1;
        CHECK(fd2_field_game_complete_player_controller(g, 0) == 0);
        CHECK(g->active_side == (which < 2 ? 2 : 1));
        CHECK(g->player_post_waiting_phase == (which >= 2));
        CHECK(!fd2_field_unit_has_acted(&g->units.items[0]));
        CHECK(f.rng_calls == 0);
        close_fixture(&f);
    }
    fixture f; init(&f);
    fd2_field_game *g = &f.game;
    CHECK(fd2_field_game_confirm_cursor(g) == 0);
    /* 选择后状态阻断：Esc返回仍做13565，且不acted、不lookup1。 */
    g->units.items[0].detail_status[1] = 1;
    g->units.items[2].detail_status[1] = 1;
    g->metadata.turn_events[0] = (fd2_field_turn_event){1, 99, 1};
    CHECK(fd2_field_game_cancel_selection(g) == 0);
    CHECK(g->failure == FD2_FIELD_FAILURE_EVENT_UNSUPPORTED);
    CHECK(g->failure_notice.kind == FD2_FIELD_EVENT_TURN && g->failure_notice.action == 99);
    CHECK(!fd2_field_unit_has_acted(&g->units.items[0]));
    CHECK(g->player_post_waiting_phase && g->player_post_actor == 0);
    CHECK(frozen(&f) == 0);
    close_fixture(&f);
    return 0;
}

static int test_phase_uses_shared_slot_and_clears_continuation(void) {
    fixture f; init(&f);
    fd2_field_game *g = &f.game;
    g->units.items[2].flags = 0x80;
    CHECK(command_at(&f, 1, 1) == 0);
    g->pending_cell_event = (fd2_field_pending_cell_event){1, 99, 7};
    CHECK(fd2_field_game_finish_unit_action(g) == 0);
    CHECK(g->active_side == 1 && g->player_post_waiting_phase);
    CHECK(g->ordinary_display_mode == 0); /* 13565等待AI整轮，不提前恢复cursor。 */
    CHECK(g->pending_cell_event.valid && g->pending_cell_event.action == 99);
    CHECK(fd2_field_game_resume_player_controller(g) == 1);
    fd2_field_game before = *g;
    fd2_save_battle_snapshot snapshot, original;
    memset(&snapshot, 0xa5, sizeof(snapshot)); original = snapshot;
    CHECK(fd2_field_game_export_battle_snapshot(g, &snapshot) == -1);
    CHECK(!memcmp(&snapshot, &original, sizeof(snapshot)));
    CHECK(fd2_field_game_confirm_cursor(g) == -1);
    CHECK(fd2_field_game_end_player_turn(g) == -1);
    CHECK(!memcmp(g, &before, sizeof(before)));
    /* side1无行动actor，扫描raw表清掉玩家pending；不保护为私有队列。 */
    CHECK(automatic_and_ack(g) == 1);
    CHECK(g->active_side == 0 && !g->pending_cell_event.valid);
    for (int guard = 0; g->active_side != 2 && guard < 8; guard++)
        CHECK(automatic_and_ack(g) == 1);
    CHECK(g->active_side == 2 && g->turn_number == 2);
    CHECK(g->ordinary_display_mode == 1); /* 135ca最终恢复，与显式END分开。 */
    CHECK(!g->player_post_waiting_phase && !g->pending_cell_event.valid);
    CHECK(g->player_post_actor == 0 && g->event_log_count == 0 && f.rng_calls == 0);
    before = *g;
    CHECK(fd2_field_game_resume_player_controller(g) == 0);
    CHECK(!memcmp(g, &before, sizeof(before)));
    close_fixture(&f);
    return 0;
}

static int test_resume_reads_current_slot_original_actor_and_terminal(void) {
    for (int terminal = 0; terminal < 2; terminal++) {
        fixture f; init(&f);
        fd2_field_game *g = &f.game;
        g->player_post_waiting_phase = 1;
        g->player_post_actor = 2;
        g->active_side = terminal ? 1 : 2;
        if (terminal) g->units.items[1].flags = 1;
        /* 模拟已有phase写入当前slot；没有可用的成功cell handler，故未知时冻结。 */
        g->pending_cell_event = (fd2_field_pending_cell_event){1, 23, 4};
        CHECK(fd2_field_game_resume_player_controller(g) == -1);
        CHECK(g->ordinary_display_mode == 1); /* terminal也先恢复，再分派当前slot。 */
        CHECK(g->failure_notice.unit_index == 2 && g->failure_notice.action == 23);
        CHECK(g->failure_notice.slot == 4 && g->failure_notice.x == 7);
        CHECK(g->player_post_waiting_phase && g->pending_cell_event.valid);
        CHECK(g->event_log_count == 1 && f.rng_calls == 0);
        CHECK(frozen(&f) == 0);
        close_fixture(&f);
    }
    return 0;
}

static int test_phase_overwrites_player_slot_before_unknown_handler(void) {
    fixture f; init(&f);
    fd2_field_game *g = &f.game;
    g->units.items[2].flags = 0x80;
    g->units.count = 4;
    unit(&g->units.items[3], 0, 6, 7);
    g->units.items[3].flags = 4;
    g->units.items[1].side = 1;
    g->units.items[1].ai_behavior_raw = 2;
    g->units.items[1].movement_points = 0;
    f.cells[6 * 8 + 6] = UINT32_C(0xff010000);
    g->metadata.cell_lookup[0] = (fd2_field_cell_lookup){23, 1};
    CHECK(command_at(&f, 1, 1) == 0);
    g->pending_cell_event = (fd2_field_pending_cell_event){1, 99, 7};
    CHECK(fd2_field_game_finish_unit_action(g) == 0);
    CHECK(g->player_post_waiting_phase && g->pending_cell_event.action == 99);
    CHECK(automatic_and_ack(g) == -1);
    CHECK(g->failure_notice.kind == FD2_FIELD_EVENT_CELL);
    CHECK(g->failure_notice.unit_index == 1 && g->failure_notice.action == 23);
    CHECK(g->pending_cell_event.action == 23 && g->pending_cell_event.source_slot == 0);
    CHECK(g->player_post_waiting_phase && g->player_post_actor == 0);
    CHECK(fd2_field_unit_has_acted(&g->units.items[0]));
    CHECK(fd2_field_unit_has_acted(&g->units.items[1]));
    CHECK(g->event_log_count == 1 && f.rng_calls == 0);
    CHECK(frozen(&f) == 0);
    close_fixture(&f);
    return 0;
}

static int test_phase0_clear_precedes_event_and_status_failure(void) {
    for (int status_failure = 0; status_failure < 2; status_failure++) {
        fixture f; init(&f);
        fd2_field_game *g = &f.game;
        g->active_side = 1;
        g->phase_unit_cursor = g->units.count; /* side1实际actor已返回，只余raw尾。 */
        for (size_t i = 0; i < g->units.count; i++) g->units.items[i].flags = 0x80;
        g->pending_cell_event = (fd2_field_pending_cell_event){1, 77, 4};
        if (!status_failure) {
            g->metadata.turn_events[0] = (fd2_field_turn_event){1, 99, 0};
            g->units.items[1].detail_status[0] = 2;
        } else {
            g->units.items[1].attack_status = 1;
            ((uint8_t *)&g->units.items[1])[0x0b] = 255; /* 派生重算必须拒绝。 */
        }
        CHECK(automatic_and_ack(g) == -1);
        CHECK(g->active_side == 0);
        for (size_t i = 0; i < g->units.count; i++)
            CHECK(!fd2_field_unit_has_acted(&g->units.items[i]));
        if (!status_failure) {
            CHECK(g->failure == FD2_FIELD_FAILURE_EVENT_UNSUPPORTED);
            CHECK(g->failure_notice.kind == FD2_FIELD_EVENT_TURN);
            CHECK(g->units.items[1].detail_status[0] == 2);
        } else {
            CHECK(g->failure == FD2_FIELD_FAILURE_ACTION);
            CHECK(g->failure_notice.unit_index == 1);
            CHECK(g->units.items[1].attack_status == 0);
        }
        /* clear acted不清pending；phase0首raw actor尚未开始就已失败。 */
        CHECK(g->pending_cell_event.valid && g->pending_cell_event.action == 77);
        CHECK(frozen(&f) == 0);
        close_fixture(&f);
    }
    return 0;
}

static int test_explicit_end_reaches_source_player_ready_display(void) {
    for(uint8_t mode=0;mode<=1;mode++) {
        fixture f;init(&f);fd2_field_game *g=&f.game;
        g->ordinary_display_mode=mode;
        g->focus_cycle_unit=2;
        CHECK(fd2_field_game_end_player_turn(g)==0 && !g->player_post_waiting_phase);
        for(int guard=0;g->active_side!=2 && guard<8;guard++)CHECK(automatic_and_ack(g)==1);
        /* END入口不强写51A83；完整1a30b的player_ready尾固定回1，
         * 不依赖13565/controller resume来补这项共享显示写点。 */
        CHECK(g->active_side==2 && g->turn_number==2 && g->ordinary_display_mode==1);
        CHECK(g->focus_cycle_unit==0); /* 1a781：新玩家回合清53ae9。 */
        CHECK(f.rng_calls==0);close_fixture(&f);
    }
    return 0;
}

static int test_browse_cycle_original_eligibility_only(void) {
    /* field_controller_input @0x117e7（原登记同名）1180d..1185e：
     * 只查flags&0x85和side2；HP0、raw26或其它flag不额外剔除。
     * 同格focus避免把独立相机运动副作用混入资格门写集。 */
    for(unsigned side=0;side<3u;side++)for(unsigned flags=0;flags<256u;flags++) {
        fixture f;init(&f);fd2_field_game *g=&f.game;
        g->units.count=1;g->units.items[0].side=(uint8_t)side;
        g->units.items[0].flags=(uint8_t)flags;g->units.items[0].hp=0;
        g->units.items[0].detail_status[1]=0x42;g->detail_acknowledged_unit=2;
        fd2_field_game before=*g;
        int eligible=side==2u && !(flags&0x85u);
        CHECK(fd2_field_game_cycle_focus(g)==(eligible?0:-1));
        if(eligible)before.detail_acknowledged_unit=-1;
        CHECK(!memcmp(g,&before,sizeof(before)) && f.rng_calls==0);
        close_fixture(&f);
    }
    return 0;
}

/* 18890 profile28特例+18993/18a0c真实owner写集，合成合法小地图。
 * 完整6格期望是source4e390/RLDU成本1结果，不由C动态生成。 */
static int test_source_profile28_and_map_mark_lifecycle(void) {
    fixture f;init(&f);fd2_field_game *g=&f.game;
    g->units.items[1].flags=g->units.items[2].flags=FD2_FIELD_UNIT_FLAG_HIDDEN;
    g->map.width=3;g->map.height=2;
    g->units.items[0].unit_id=28;g->units.items[0].text_id=7;
    g->units.items[0].race=5;g->units.items[0].movement_profile=28;
    g->units.items[0].movement_points=2;
    for(size_t i=0;i<6u;i++)f.cells[i]=UINT32_C(0xff003c00);
    static const uint8_t remaining[]={0,1,0,1,2,1};
    CHECK(fd2_field_game_confirm_cursor(g)==0);
    for(size_t i=0;i<6u;i++) {
        CHECK(f.cells[i]==((uint32_t)remaining[i]<<24 | UINT32_C(0x00003c00)));
        CHECK(g->move_range.nodes[i].distance==2u-remaining[i] && g->move_range.nodes[i].previous==-1);
    }
    g->cursor_cell_x=0;g->cursor_cell_y=0;
    CHECK(fd2_field_game_update_move_preview(g)==0 && g->move_preview_valid);
    CHECK(g->move_path_length==2 && g->move_path[0]==1 && g->move_path[1]==2);
    CHECK(fd2_field_game_cancel_selection(g)==1);
    for(size_t i=0;i<6u;i++)CHECK(f.cells[i]==UINT32_C(0xff000000));
    CHECK(!g->move_range.nodes && !f.rng_calls && g->units.items[0].x==1 && g->units.items[0].y==1);
    CHECK(fd2_field_game_confirm_cursor(g)==0);
    g->cursor_cell_x=0;g->cursor_cell_y=0;
    CHECK(fd2_field_game_confirm_cursor(g)==0 && g->interaction==FD2_FIELD_INTERACTION_MOVING);
    for(size_t i=0;i<6u;i++)CHECK(f.cells[i]==UINT32_C(0xff000000));
    CHECK(!g->move_range.nodes && g->move_path_length==2 && g->move_path[0]==1 && g->move_path[1]==2);
    CHECK(fd2_field_game_execute_move(g,NULL,0)==0 && g->units.items[0].x==0 && g->units.items[0].y==0);
    CHECK(fd2_field_game_cancel_selection(g)==1 && g->interaction==FD2_FIELD_INTERACTION_UNIT_SELECTED);
    for(size_t i=0;i<6u;i++)CHECK((f.cells[i]>>24)==remaining[i]);
    CHECK(fd2_field_game_cancel_selection(g)==1 && !f.rng_calls);
    close_fixture(&f);return 0;
}

static int test_source_player_path_failure_keeps_reset_prefix(void) {
    fixture f;init(&f);fd2_field_game *g=&f.game;
    g->units.count=1;CHECK(fd2_field_game_confirm_cursor(g)==0);
    /* selector未有效返回：无效destination不清marks。 */
    uint32_t before[64];memcpy(before,f.cells,sizeof(before));
    g->cursor_cell_x=7;g->cursor_cell_y=7;
    CHECK(fd2_field_game_confirm_cursor(g)==-1 && !memcmp(before,f.cells,sizeof(before)));
    g->cursor_cell_x=2;g->cursor_cell_y=1;
    f.attr.movement_cost_class=20; /* 模拟source资源门错误，保18993已清前缀。 */
    CHECK(fd2_field_game_confirm_cursor(g)==-1 && g->interaction==FD2_FIELD_INTERACTION_UNIT_SELECTED);
    for(size_t i=0;i<64u;i++)CHECK(f.cells[i]==UINT32_C(0xff000000));
    CHECK(!g->move_preview_valid && g->units.items[0].x==1 && g->units.items[0].y==1 && !f.rng_calls);
    close_fixture(&f);return 0;
}

static int test_source_player_path_other_byte_moves_right(void) {
    fixture f; init(&f);
    fd2_field_game *g = &f.game;
    f.cells[1 * 8 + 2] = UINT32_C(0xff010000);
    g->metadata.cell_lookup[0] = (fd2_field_cell_lookup){26, 0};
    CHECK(fd2_field_game_confirm_cursor(g) == 0);
    CHECK(fd2_field_game_move_cursor(g, 1, 0) == 1);
    CHECK(fd2_field_game_confirm_cursor(g) == 0 && g->move_path_length == 1);
    /* 第 7 章回归给播放器传入查询缓冲区中观察到的原始字节。 */
    g->move_path[0] = 0x10u;
    CHECK(fd2_field_game_execute_move(g, NULL, 0) == 0);
    CHECK(g->interaction == FD2_FIELD_INTERACTION_COMMAND && g->move_path[0] == 0x10u);
    CHECK(g->units.items[0].x == 2 && g->units.items[0].y == 1);
    CHECK(g->pending_cell_event.valid && g->pending_cell_event.action == 26);
    CHECK(g->event_log_count == 0 && !fd2_field_unit_has_acted(&g->units.items[0]) && f.rng_calls == 0);
    close_fixture(&f);
    return 0;
}

static uint32_t growth_rng(void *data) {
    size_t *calls = data;
    /* 首次取余得 2，第二项差值为 1，第三次取余得 1。 */
    static const uint32_t rolls[] = {2, 7, 10};
    return rolls[(*calls)++ % 3];
}

static const fd2_setting *find_rule(const char *key) {
    size_t count;
    const fd2_setting *settings = fd2_settings_table(&count);
    for (size_t i = 0; i < count; ++i)
        if (!strcmp(settings[i].key, key)) return &settings[i];
    return NULL;
}

/* 13b05/13b3f → 13c06 → 13fd4。用正式 AI 调度验证共同尾部。 */
static int test_ai_stationary_recovery(void) {
    static const uint8_t behaviors[] = {0, 1, 3, 5, 9};
    const fd2_setting *rule = find_rule("disable_rest_healing");
    CHECK(rule && !fd2_get_settings()->disable_rest_healing);
    for (int disabled = 0; disabled <= 1; disabled++) {
        CHECK(fd2_setting_set(rule, disabled ? "on" : "off"));
        for (size_t i = 0; i < sizeof(behaviors); i++) {
            fixture f;
            init(&f);
            fd2_field_game *g = &f.game;
            fd2_field_unit *actor = &g->units.items[1];
            g->active_side = 0;
            g->phase_ai_pass = 1;
            actor->ai_behavior_raw = behaviors[i];
            actor->ai_param_35 = UINT8_MAX;
            actor->movement_points = 0;
            actor->hp = 25;
            g->cell_action_completed[0] = 1;
            CHECK(fd2_field_game_process_automatic_action(g) == 1);
            CHECK(actor->x == 6 && actor->y == 6 && actor->hp == (disabled ? 25 : 35));
            CHECK(fd2_field_unit_has_acted(actor) && f.rng_calls == 0);
            close_fixture(&f);
        }
    }
    CHECK(fd2_setting_set(rule, "off"));
    return 0;
}

/* 14153..1417b 与 14bb6..14bdb 使用同一地形表。 */
static int test_ai_witness_movement_profile(void) {
    for (int override = 0; override <= 1; override++) {
        fixture f;
        init(&f);
        fd2_field_game *g = &f.game;
        fd2_field_unit *actor = &g->units.items[1];
        g->active_side = 0;
        g->phase_ai_pass = 1;
        f.attr.movement_cost_class = 1; /* profile 19 成本 1，profile 1 成本 20。 */
        actor->race = 4;
        actor->text_id = override ? 28 : 1;
        actor->ai_behavior_raw = 1;
        actor->movement_points = 1;
        actor->hp = 25;
        ((uint8_t *)actor)[0x0a] = 0x80; /* 隐藏唯一装备的武器，让 AI 使用移动分支。 */
        CHECK(fd2_field_game_process_automatic_action(g) == 1);
        CHECK(abs(actor->x - 6) + abs(actor->y - 6) == (override ? 0 : 1));
        CHECK(actor->hp == (override ? 35 : 25));
        CHECK(fd2_field_unit_has_acted(actor) && f.rng_calls == 0);
        close_fixture(&f);
    }
    return 0;
}

static int test_level_30_experience_rule(void) {
    static const struct {
        const char *setting;
        uint8_t unit_id, level, next_level, experience, learned;
    } cases[] = {
        {"on", 4, 29, 30, 20, 0}, {"off", 4, 29, 30, 0, 0},
        {"on", 4, 39, 40, 0, 0}, {"off", 4, 39, 40, 20, 0},
        {"on", 4, 40, 40, 80, 0},
        {"on", 30, 39, 40, 0, 0},
        {"on", 30, 98, 99, 0, 0}, {"off", 31, 98, 99, 0, 0},
        /* field_magic_learning_record_get @0x4e7f2（原 sub_4E7F2）。原表仅
         * 1、2、10 三行在 30 级学法。0 表示本组不应出现学法提示。 */
        {"on", 10, 29, 30, 20, 23}, {"off", 10, 29, 30, 0, 23},
        {"on", 11, 29, 30, 20, 25}, {"off", 11, 29, 30, 0, 25},
        {"on", 50, 29, 30, 20, 23}, {"off", 50, 29, 30, 0, 23},
    };
    const fd2_setting *rule = find_rule("fix_level_30_experience");
    CHECK(rule && fd2_get_settings()->fix_level_30_experience);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        CHECK(fd2_setting_set(rule, cases[i].setting));
        fixture f; init(&f);
        fd2_field_game *game = &f.game;
        fd2_field_unit *actor = &game->units.items[0];
        actor->unit_id = cases[i].unit_id;
        actor->level = cases[i].level;
        actor->experience = 80;
        uint8_t expected_magic[5] = {1, 0, 0, 0, 8};
        uint8_t *magic = (uint8_t *)actor + 0x1a;
        memcpy(magic, expected_magic, sizeof(expected_magic));
        game->experience_value = 40;
        CHECK(fd2_field_game_complete_player_controller(game, 0) == 0);
        fd2_field_progress_notice notice;
        unsigned level_notices = 0, learn_notices = 0;
        int pending;
        while ((pending = fd2_field_game_progress_peek(game, &notice)) == 1) {
            if (notice.kind == FD2_FIELD_PROGRESS_LEVEL) {
                CHECK(notice.value == cases[i].next_level && !level_notices);
                level_notices++;
            } else if (notice.kind == FD2_FIELD_PROGRESS_LEARN) {
                CHECK(level_notices == 1 && !learn_notices && cases[i].learned);
                CHECK(notice.magic_id == cases[i].learned && notice.fragment == 587);
                expected_magic[notice.magic_id / 8] |= (uint8_t)(1u << (notice.magic_id % 8));
                learn_notices++;
            }
            CHECK(fd2_field_game_progress_ack(game) == 0);
        }
        CHECK(pending == 0 && level_notices == (unsigned)(cases[i].level != cases[i].next_level));
        CHECK(learn_notices == (unsigned)(cases[i].learned != 0));
        CHECK(!memcmp(magic, expected_magic, sizeof(expected_magic)));
        CHECK(actor->level == cases[i].next_level && actor->experience == cases[i].experience);
        close_fixture(&f);
    }
    fd2_settings_defaults();
    return 0;
}

static int test_level_up_growth_rules(void) {
    static const struct { const char *setting; unsigned gains[4]; size_t rolls; } cases[] = {
        {"random", {8, 4, 2, 9}, 3}, {"max", {9, 5, 2, 11}, 0},
        {"max_minus_one", {8, 4, 2, 10}, 0}, {"min", {6, 4, 2, 8}, 0}
    };
    const fd2_setting *growth = find_rule("level_up_growth");
    CHECK(growth != NULL);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        CHECK(fd2_setting_set(growth, cases[i].setting));
        fixture f; init(&f);
        fd2_field_game *g = &f.game;
        g->attack_rng = growth_rng;
        fd2_field_unit *actor = &g->units.items[0];
        actor->unit_id = 4; /* 固定 DX+2、MP+0，其余三项有上下限。 */
        actor->level = 1;
        actor->experience = 99;
        g->experience_value = 2;
        fd2_field_unit before = *actor;
        CHECK(fd2_field_game_complete_player_controller(g, 0) == 0);
        CHECK(!memcmp(actor, &before, sizeof(before)) && !f.rng_calls);
        fd2_field_progress_notice notice;
        size_t gains = 0;
        int pending;
        while ((pending = fd2_field_game_progress_peek(g, &notice)) == 1) {
            if (notice.kind == FD2_FIELD_PROGRESS_GROWTH) {
                CHECK(gains < 4 && notice.fragment == 490u + gains);
                static const size_t calls_at_notice[] = {1, 2, 2, 3};
                CHECK(f.rng_calls == (cases[i].rolls ? calls_at_notice[gains] : 0));
                CHECK(notice.value == cases[i].gains[gains++]);
            } else if (notice.kind == FD2_FIELD_PROGRESS_LEVEL) CHECK(!f.rng_calls);
            CHECK(fd2_field_game_progress_ack(g) == 0);
        }
        CHECK(pending == 0 && gains == 4 && f.rng_calls == cases[i].rolls);
        CHECK(actor->level == 2 && actor->experience == 1);
        CHECK(actor->base_attack_le[0] == cases[i].gains[0] &&
              actor->base_defense_le[0] == cases[i].gains[1] &&
              actor->dexterity_le[0] == cases[i].gains[2]);
        CHECK(actor->hp_max == 50 + cases[i].gains[3] && actor->hp == 50);
        CHECK(actor->mp_max == 0 && actor->mp == 0);
        close_fixture(&f);
    }
    fd2_settings_defaults();
    return 0;
}

int main(int argc, char **argv) {
    if (test_command_opening()) return 1;
    if (argc == 2 && !strcmp(argv[1], "--command-opening")) {
        puts("command opening: 14 movement and disabled input cases passed");
        return 0;
    }
    if (test_level_30_experience_rule() ||
        test_level_up_growth_rules() ||
        test_source_profile28_and_map_mark_lifecycle() ||
        test_source_player_path_failure_keeps_reset_prefix() ||
        test_source_player_path_other_byte_moves_right() ||
        test_zero_movement_command_and_cancel() ||
        test_cancel_refocus_after_scroll() ||
        test_full_path_last_match_and_cancel() ||
        test_final_lookup_after_acted_and_no_retry() ||
        test_wait_recovery_and_special_cell_gate() ||
        test_ai_stationary_recovery() ||
        test_ai_witness_movement_profile() ||
        test_13565_gate_and_selection_cancel() ||
        test_phase_uses_shared_slot_and_clears_continuation() ||
        test_phase_overwrites_player_slot_before_unknown_handler() ||
        test_phase0_clear_precedes_event_and_status_failure() ||
        test_resume_reads_current_slot_original_actor_and_terminal() ||
        test_browse_cycle_original_eligibility_only() ||
        test_explicit_end_reaches_source_player_ready_display()) return 1;
    puts("field_player_controller_test: ok");
    return 0;
}
