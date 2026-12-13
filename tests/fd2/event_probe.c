/* field_turn_event_check @0x1a813、field_cell_event_lookup @0x13a44。
 * 只读载入实跑输入档，用正式事件入口验证分支和状态写入。
 * 显示叶仅回应协议，不模拟路径、镜头、等待、音效或按键。 */
#include <stdio.h>
#include <string.h>

#include "field_game.h"
#include "field_event.h"
#include "field_rng.h"
#include "field_page.h"
#include "scene_teleport.h"
#include "settings.h"
#include "static_data.h"

static fd2_field_game game;
static unsigned draws;

static uint32_t draw(void *userdata) {
    ++draws;
    return fd2_field_rng_next(userdata);
}

static void state(void) {
    printf("{\"stage\":%u,\"turn\":%u,\"roster\":%u,\"events\":[",
           (unsigned)game.stage, (unsigned)game.turn_number, (unsigned)game.roster_count);
    for (size_t i = 0; i < sizeof(game.cell_action_completed); ++i)
        printf("%s%u", i ? "," : "", (unsigned)game.cell_action_completed[i]);
    printf("],\"schedule\":[");
    for (size_t i = 0; i < FD2_FIELD_EVENT_SLOTS; ++i)
        printf("%s%u", i ? "," : "", (unsigned)game.metadata.turn_events[i].turn);
    printf("],\"units\":[");
    for (size_t i = 0; i < game.units.count; ++i) {
        const fd2_field_unit *u = &game.units.items[i];
        printf("%s[%u,%u,%u,%u,%u]", i ? "," : "", (unsigned)u->side,
               (unsigned)u->unit_id, (unsigned)u->flags, (unsigned)u->ai_behavior_raw, (unsigned)u->hp);
    }
    printf("],\"inventory\":[");
    for (size_t i = 0; i < game.units.count; ++i) {
        const unsigned char *record = (const unsigned char *)&game.units.items[i];
        printf("%s\"", i ? "," : "");
        for (size_t j = 0x0a; j < 0x1a; ++j) printf("%02x", (unsigned)record[j]);
        printf("\"");
    }
    printf("]}");
}

static int run_leaves(unsigned action, unsigned actor, int teleport_args) {
    if (game.stage >= 30 || actor >= game.units.count || action >= 90) return -1;
    char key[48];
    unsigned start = draws;
    size_t prior = game.units.count;
    snprintf(key, sizeof(key), "stage.%03u.action.%03u", (unsigned)game.stage, action);
    printf("EVENT {\"binding\":\"%s\",\"before\":", key);
    state();
    if (fd2_field_game_common_event_begin(&game, key, actor) != 0) return -1;
    printf(",\"leaves\":[");
    for (unsigned count = 0; count < FD2_FLOW_STEP_BUDGET; ++count) {
        /* 描述符子流程的写入必须经过正式 text_ready 和回复，不能跳过背包选择。 */
        if (game.event_resume.child_wait) {
            fd2_field_loot_notice n;
            if (fd2_field_game_loot_peek(&game, &n) != 1 || n.kind != FD2_FIELD_LOOT_MESSAGE)
                return -1;
            printf("%s[\"loot\",%u,%u,%u]", count ? "," : "", (unsigned)n.fragment,
                   (unsigned)n.value, (unsigned)n.actor_index);
            if (fd2_field_game_loot_text_ready(&game) != 0 ||
                fd2_field_game_loot_reply(&game, FD2_FIELD_LOOT_ACK, -1) != 0) return -1;
            continue;
        }
        fd2_static_flow_node leaf;
        size_t current;
        int pending = fd2_field_game_common_event_peek(&game, &leaf, &current);
        if (pending < 0) return -1;
        if (!pending) {
            if (game.event_resume.active || game.failure != FD2_FIELD_FAILURE_NONE) return -1;
            printf("],\"draws\":%u,\"after\":", draws - start);
            state();
            /* 同名单位可能由不同组在不同坐标追加，保留顺序及原始记录供独立核对。 */
            printf(",\"appended\":[");
            for (size_t i = prior; i < game.units.count; ++i) {
                const fd2_field_unit *unit = &game.units.items[i];
                const unsigned char *bytes = (const unsigned char *)unit;
                printf("%s\"", i == prior ? "" : ",");
                for (size_t j = 0; j < sizeof(*unit); ++j) printf("%02x", (unsigned)bytes[j]);
                printf("\"");
            }
            printf("]}\n");
            return 0;
        }
        if (current != actor) return -1;
        /* sub_362E8 @0x362e8 经 sub_33F78 @0x33f78 传递角色和两组坐标。
         * 在正式呈现入口读取所有参数，不用后续移动过的单位坐标倒推。 */
        unsigned nargs = 1;
        if (teleport_args) {
            if (!strcmp(leaf.op, "teleport_begin")) nargs = 5;
            else if (!strcmp(leaf.op, "pan") || !strcmp(leaf.op, "focus_cell")) nargs = 2;
            else if (!strcmp(leaf.op, "call_teleport")) nargs = 0;
        }
        printf("%s[\"%s\"", count ? "," : "", leaf.op);
        for (unsigned i = 0; i < nargs; ++i) printf(",%d", (int)leaf.args[i]);
        printf("]");
        unsigned reply = !strcmp(leaf.op, "story") || !strcmp(leaf.op, "wait_key")
                       ? FD2_FLOW_ACK : FD2_FLOW_NEXT;
        if (fd2_field_game_common_event_reply(&game, reply) != 0) return -1;
    }
    return -1;
}

static int run(unsigned action, unsigned actor) {
    return run_leaves(action, actor, 0);
}

/* field_event_cell_reward_complete_first_five @0x35854。
 * 只验证确认开箱后进入回调的状态，地图同时保留未命中的格子。 */
static int chest(unsigned index, int full) {
    if (game.stage != 25 || index >= 5 || game.metadata.cell_actions[index].mode != 2 ||
            game.metadata.cell_actions[index].param != 58) return -1;
    unsigned hits = 0;
    for (int y = 0; y < game.map.height; ++y)
        for (int x = 0; x < game.map.width; ++x) {
            uint32_t cell = fd2_field_map_cell(&game.map, x, y);
            unsigned tile = fd2_field_cell_terrain(cell);
            if (tile >= game.terrain.attr_count) return -1;
            if (((cell >> 16) & 31u) == index && (game.terrain.attrs[tile].flags & 0x60u) == 0x20u) {
                game.cursor_cell_x = game.units.items[0].x = (uint8_t)x;
                game.cursor_cell_y = game.units.items[0].y = (uint8_t)y;
                hits++;
            }
        }
    if (hits != 1) return -1;
    uint8_t *slots = game.units.items[0].data_09_1e + 1;
    if (full)
        for (unsigned i = 0; i < 16; i += 2)
            if (slots[i] & 0x80u) slots[i] = 0;
    if (run(58, 0) != 0) return -1;
    printf("CHEST %u %u %u\n", (unsigned)game.cursor_cell_x, (unsigned)game.cursor_cell_y,
           (unsigned)game.message_new_fragment);
    printf("TILES ");
    for (int y = 0; y < game.map.height; ++y)
        for (int x = 0; x < game.map.width; ++x)
            printf("%08x", (unsigned)fd2_field_map_cell(&game.map, x, y));
    printf("\n");
    return 0;
}

/* field_ai_unit_execute @0x13a9f。在第 10 关原版入场档的内存副本上限制移动，
 * 只比到达宝箱、尚未到达、已开和满包的结算边界。 */
typedef struct {
    unsigned raw, mode, calls;
    uint32_t cell;
    int invalid;
} ai_open;

static int observe_open(fd2_field_game *g, fd2_field_runtime_present_step step,
                        int value, void *userdata) {
    if (step != FD2_FIELD_RUNTIME_CELL_OPEN_CUE) return 0;
    ai_open *test = userdata;
    const fd2_field_unit *actor = &g->units.items[test->raw];
    ++test->calls;
    if (value != 12 || !g->cell_action_completed[actor->data_3d] ||
        actor->ai_behavior_raw != 5 ||
        fd2_field_map_cell(&g->map, actor->x, actor->y) != test->cell)
        test->invalid = 1;
    return test->mode == 4 ? 1 : test->mode == 5 ? -1 : 0;
}

static int ai_chest(const char *arg) {
    unsigned raw, x, y, mode;
    char extra;
    if (sscanf(arg, "%u,%u,%u,%u%c", &raw, &x, &y, &mode, &extra) != 4 ||
        game.stage != 10 || game.turn_number != 1 || game.units.count != 39 ||
        raw < 13 || raw > 37 || x >= (unsigned)game.map.width ||
        y >= (unsigned)game.map.height || mode > 5) return -1;
    fd2_field_unit *actor = &game.units.items[raw];
    ai_open test = {raw, mode, 0, fd2_field_map_cell(&game.map, (int)x, (int)y), 0};
    if (actor->side || actor->flags || actor->ai_behavior_raw != 5 ||
        actor->data_3d > 7 || ((test.cell >> 16) & 31u) != actor->data_3d ||
        game.cell_action_completed[actor->data_3d]) return -1;
    unsigned char *record = (unsigned char *)actor;
    if (mode != 3) {
        actor->x = (uint8_t)x;
        actor->y = (uint8_t)y;
    }
    actor->movement_points = 0;
    if (mode == 1) {
        for (size_t i = 10; i < 26; i += 2)
            if (record[i] & 128u) record[i] = record[i+1] = 0;
    } else if (mode == 2) {
        game.cell_action_completed[actor->data_3d] = 1;
        if (fd2_field_game_apply_completed_cells(&game, &game.map, game.cell_action_completed)) return -1;
    }
    game.active_side = 0;
    game.phase_ai_pass = 1;
    game.phase_unit_cursor = raw;
    game.runtime_present = observe_open;
    game.runtime_present_userdata = &test;
    int status = fd2_field_game_process_automatic_action(&game);
    game.runtime_present = NULL;
    game.runtime_present_userdata = NULL;
    if (test.invalid || status != (mode == 5 ? -1 : 1) ||
        !!game.runtime_host_quit != (mode == 4) || draws) return -1;
    printf("AI %u %u %u %u ", test.calls, (unsigned)actor->x, (unsigned)actor->y,
           (unsigned)fd2_field_unit_has_acted(actor));
    for (size_t i = 10; i < 26; ++i) printf("%02x", (unsigned)record[i]);
    for (size_t i = 49; i <= 52; ++i) printf("%02x", (unsigned)record[i]);
    printf(" ");
    for (size_t i = 0; i < sizeof(game.cell_action_completed); ++i)
        printf("%02x", (unsigned)game.cell_action_completed[i]);
    printf("\nTILES ");
    for (int row = 0; row < game.map.height; ++row)
        for (int col = 0; col < game.map.width; ++col)
            printf("%08x", (unsigned)fd2_field_map_cell(&game.map, col, row));
    printf("\n");
    return 0;
}

/* field_event_item211_story11 @0x352ca、field_event_story3_item213_story4
 * @0x35346（原 sub_35346）、sub_355F0 @0x355f0。拒绝或取消后也要回到父事件的对白。 */
static int full_reward(const char *arg, int action) {
    static const struct reward_case {
        int action;
        unsigned stage, turn, count, raw, unit;
        int first, last;
        const char *binding;
    } cases[] = {
        {39, 14, 8, 78, 74, 102, -1, 11, "stage.014.action.039"},
        {41, 16, 5, 52, 16, 123,  3,  4, "stage.016.action.041"},
        {51, 21, 8, 79, 16, 124, -1,  3, "stage.021.action.051"},
        {55, 24, 1, 62, 17, 104,  0, -1, "stage.024.action.055"}
    };
    const struct reward_case *c = NULL;
    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i)
        if (cases[i].action == action) c = &cases[i];
    if (!c || game.stage != c->stage || game.turn_number != c->turn || game.units.count != c->count ||
            strlen(arg) != 1 || arg[0] < '0' || arg[0] > '3') return -1;
    int mode = arg[0] - '0';
    fd2_field_unit *target = &game.units.items[c->raw];
    if (target->unit_id != c->unit || target->flags != 4 || target->side != (action == 55)) return -1;
    if (action == 55) {
        if (target->hp != 1 || game.cell_action_completed[0]) return -1;
        game.experience_value = 1234;
    } else {
        target->hp = 0;
        target->flags = 1;
    }
    unsigned char *hero = (unsigned char *)&game.units.items[0];
    for (size_t i = 10; i < 26; i += 2) hero[i] &= 127u;
    printf("BEFORE ");
    state();
    printf("\n");
    if (fd2_field_game_common_event_begin(&game, c->binding, 0)) return -1;
    fd2_static_flow_node node;
    size_t actor;
    if (c->first >= 0) {
        if (fd2_field_game_common_event_peek(&game, &node, &actor) != 1 || actor ||
                strcmp(node.op, "story") || node.args[0] != c->first) return -1;
        printf("TEXT %d\n", (int)node.args[0]);
        if (fd2_field_game_common_event_reply(&game, FD2_FLOW_ACK)) return -1;
    }
    if (action == 55) {
        if (fd2_field_game_common_event_peek(&game, &node, &actor) != 1 || actor ||
                strcmp(node.op, "refresh_map") || node.args[0] != 1 || target->hp ||
                !(target->flags & 1u) || game.cell_action_completed[0] != 1 || !draws) return -1;
        printf("REFRESH 1\n");
        if (fd2_field_game_common_event_reply(&game, FD2_FLOW_NEXT)) return -1;
    }
    for (unsigned i = 0; i < 12; ++i) {
        fd2_field_loot_notice notice;
        int pending = fd2_field_game_loot_peek(&game, &notice);
        if (pending < 0) return -1;
        if (!pending) break;
        fd2_field_loot_reply reply = FD2_FIELD_LOOT_ACK;
        int slot = -1;
        if (notice.kind == FD2_FIELD_LOOT_MESSAGE || notice.kind == FD2_FIELD_LOOT_CHOICE) {
            printf("TEXT %u\n", (unsigned)notice.fragment);
            if (notice.kind == FD2_FIELD_LOOT_MESSAGE) {
                if (fd2_field_game_loot_text_ready(&game)) return -1;
            } else {
                reply = mode == 0 ? FD2_FIELD_LOOT_NO :
                        mode == 1 ? FD2_FIELD_LOOT_CANCEL : FD2_FIELD_LOOT_YES;
            }
        } else if (notice.kind == FD2_FIELD_LOOT_INVENTORY) {
            if (mode < 2) return -1;
            reply = mode == 2 ? FD2_FIELD_LOOT_CANCEL : FD2_FIELD_LOOT_SLOT;
            slot = mode == 2 ? -1 : 0;
            printf("SLOT %d\n", slot);
        } else if (notice.kind != FD2_FIELD_LOOT_DELAY) return -1;
        if (fd2_field_game_loot_reply(&game, reply, slot)) return -1;
    }
    if (c->last >= 0) {
        if (fd2_field_game_common_event_peek(&game, &node, &actor) != 1 || actor ||
                strcmp(node.op, "story") || node.args[0] != c->last) return -1;
        printf("TEXT %d\n", (int)node.args[0]);
        if (fd2_field_game_common_event_reply(&game, FD2_FLOW_ACK) || draws) return -1;
    } else if (game.experience_value) return -1;
    if (game.event_resume.active || game.failure) return -1;
    printf("AFTER ");
    state();
    printf("\n");
    return 0;
}

/* sub_23A0A @0x23a0a。由原版入场档构造隐藏数、回合和最大 HP 的边界。
 * 从第一个条件起只执行正式条件和名册节点，记录所选的对白、移动与下一关。 */
static int recruit15(const char *arg) {
    unsigned hidden, turn, hp;
    char extra;
    if (sscanf(arg, "%u,%u,%u%c", &hidden, &turn, &hp, &extra) != 3 ||
        game.stage != 15 || game.turn_number != 1 || game.units.count != 76 ||
        hidden < 4 || hidden > 5 || turn < 18 || turn > 19 || hp < 319 || hp > 320) return -1;
    for (size_t i = 0; i < game.roster_count; ++i)
        if (game.roster[i].text_id == 18) return -1;
    for (unsigned i = 0; i < 8; ++i) {
        fd2_field_unit *actor = &game.units.items[66+i];
        if (actor->side != 1 || actor->unit_id != 68 || actor->flags) return -1;
        if (i < hidden) {
            actor->flags |= 1;
            actor->hp = 0;
        }
    }
    game.turn_number = turn;
    /* 当前 HP 在两侧都低于 320，区分最大 HP 与当前 HP。 */
    game.units.items[0].hp = 318;
    game.units.items[0].hp_max = (uint16_t)hp;
    size_t before = game.roster_count;
    const fd2_static_flow *flow = fd2_static_flow_lookup("stage", "stage.victory.015");
    if (!flow) return -1;
    int pc = fd2_static_flow_label(flow, "n058");
    for (int i = 0; i < 20; ++i) {
        const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
        if (!node || (i == 0 && strcmp(node->op, "branch_hidden_count"))) return -1;
        unsigned port = FD2_FLOW_NEXT;
        if (!strcmp(node->op, "end")) {
            if (draws || game.failure || game.roster_count < before || game.roster_count > before+1) return -1;
            printf("MEMBER %d\n", game.roster_count == before ? -1 : (int)game.roster[before].text_id);
            return 0;
        }
        if (!strcmp(node->op, "text") || !strcmp(node->op, "move") || !strcmp(node->op, "next_stage")) {
            printf("STEP %s %d\n", node->op, (int)node->args[0]);
        } else if (!strncmp(node->op, "branch_", 7) || !strcmp(node->op, "roster_append") ||
                   !strcmp(node->op, "roster_sync")) {
            if (fd2_field_game_stage_source_node(&game, node, &port) != 1) return -1;
            if (!strcmp(node->op, "roster_sync")) puts("STEP roster_sync 0");
            if (!strcmp(node->op, "roster_append")) printf("STEP roster_append %d\n", (int)node->args[0]);
        } else if (strcmp(node->op, "display_mode")) return -1;
        pc = fd2_static_flow_edge(flow, node, port);
    }
    return -1;
}

/* field_special_cell_execute @0x190ac（原 sub_190AC）。第 16 关从原版实测入场档
 * 到坐标 (23,17) 原地待机，记录每个提示和背包、完成位、箱内物品、地图格。 */
static int book_chest(const char *arg) {
    if (game.stage != 16 || game.turn_number != 1 || game.units.count != 52 ||
            game.cell_action_completed[11] || game.metadata.cell_actions[11].param != 92 ||
            strlen(arg) != 1 || arg[0] < '0' || arg[0] > '5') return -1;
    int mode = arg[0] - '0';
    unsigned char *hero = (unsigned char *)&game.units.items[0];
    if (mode >= 3)
        for (size_t i = 10; i < 26; i += 2) hero[i] &= 127u;
    unsigned steps = 0;
    int trace[12];
    for (int attempt = 0; attempt <= (mode == 2); attempt++) {
        fd2_field_unit_set_acted(&game.units.items[0], 0);
        game.cursor_cell_x = game.units.items[0].x = 23;
        game.cursor_cell_y = game.units.items[0].y = 17;
        game.camera_cell_x = 17;
        game.camera_cell_y = 14;
        if (fd2_field_game_confirm_cursor(&game) || fd2_field_game_confirm_cursor(&game) ||
                fd2_field_game_execute_move(&game, NULL, 0) || fd2_field_game_finish_unit_action(&game)) return -1;
        fd2_field_loot_notice notice;
        for (int i = 0; i < 12; i++) {
            int pending = fd2_field_game_loot_peek(&game, &notice);
            if (!pending) break;
            if (pending < 0 || attempt || steps >= 12u) return -1;
            fd2_field_loot_reply reply = FD2_FIELD_LOOT_ACK;
            int slot = -1;
            if (notice.kind == FD2_FIELD_LOOT_MESSAGE || notice.kind == FD2_FIELD_LOOT_CHOICE) {
                trace[steps++] = (int)notice.fragment;
                if (notice.kind == FD2_FIELD_LOOT_MESSAGE) {
                    if (fd2_field_game_loot_text_ready(&game)) return -1;
                } else if (notice.fragment == 421) {
                    reply = mode == 0 ? FD2_FIELD_LOOT_NO :
                            mode == 1 ? FD2_FIELD_LOOT_CANCEL : FD2_FIELD_LOOT_YES;
                } else if (notice.fragment == 423) {
                    reply = mode == 3 ? FD2_FIELD_LOOT_NO : FD2_FIELD_LOOT_YES;
                } else return -1;
            } else if (notice.kind == FD2_FIELD_LOOT_INVENTORY) {
                if (mode < 4) return -1;
                if (mode == 5) slot = 0;
                reply = mode == 4 ? FD2_FIELD_LOOT_CANCEL : FD2_FIELD_LOOT_SLOT;
                trace[steps++] = slot;
            } else if (notice.kind != FD2_FIELD_LOOT_DELAY) return -1;
            if (fd2_field_game_loot_reply(&game, reply, slot)) return -1;
        }
        if (fd2_field_game_loot_peek(&game, &notice) || game.failure || draws) return -1;
    }
    printf("BOOK {\"trace\":[");
    for (unsigned i = 0; i < steps; i++) printf("%s%d", i ? "," : "", trace[i]);
    printf("],\"bag\":[");
    for (size_t i = 10; i < 26; i++) printf("%s%u", i > 10 ? "," : "", (unsigned)hero[i]);
    printf("],\"flags\":[");
    for (size_t i = 0; i < sizeof(game.cell_action_completed); i++)
        printf("%s%u", i ? "," : "", (unsigned)game.cell_action_completed[i]);
    printf("],\"item\":%u,\"tile\":%u}\n", (unsigned)game.metadata.cell_actions[11].param,
           (unsigned)fd2_field_map_cell(&game.map, 23, 17));
    return 0;
}

/* sub_240FA @0x240fa 从对白 5 到 6/7 之间的物品条件、消耗与授予。
 * 仅替换前 17 个槽的背包，额外一槽用来验证搜索上界。 */
static int item_gate20(const char *bags, int common) {
    if (game.stage != 20 || game.units.count != 75 || strlen(bags) != 17*32) return -1;
    for (size_t i = 0; i < 17; ++i) {
        unsigned char *record = (unsigned char *)&game.units.items[i];
        for (size_t j = 10; j < 26; ++j, bags += 2) {
            unsigned value;
            if (sscanf(bags, "%2x", &value) != 1) return -1;
            record[j] = (uint8_t)value;
        }
    }
    if (common) {
        /* 公共图没有对白和关卡绑定。单独执行整个事件，不能把结束位置
         * 当成 0x240fa 的对白编号。除背包外连同执行游标都应保持原状。 */
        static fd2_field_game expected;
        memcpy(&expected, &game, sizeof(game));
        if (fd2_field_game_common_event_begin(&game, "common.item.collection", 0) ||
            game.event_resume.active || game.failure || draws) return -1;
        printf("COLLECTION ");
        for (size_t i = 0; i < expected.units.count; ++i) {
            uint8_t *out = (uint8_t *)&expected.units.items[i]+10;
            memcpy(out, (const uint8_t *)&game.units.items[i]+10, 16);
            for (size_t j = 0; j < 16; ++j) printf("%02x", (unsigned)out[j]);
        }
        puts("");
        return memcmp(&game, &expected, sizeof(game)) ? -1 : 0;
    }
    const fd2_static_flow *flow = fd2_static_flow_lookup("stage", "stage.victory.020");
    if (!flow) return -1;
    int pc = fd2_static_flow_label(flow, "n0697");
    fd2_field_units before = game.units;
    for (int step = 0; step < 4; ++step) {
        const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
        if (!node) return -1;
        if (!strcmp(node->op, "text")) {
            if (draws || game.failure || before.count != game.units.count) return -1;
            printf("ITEMS %d ", (int)node->args[0]);
            for (size_t i = 0; i < before.count; ++i) {
                unsigned char *record = (unsigned char *)&game.units.items[i];
                unsigned char *old = (unsigned char *)&before.items[i];
                if (memcmp(old, record, 10) || memcmp(old+26, record+26, 54)) return -1;
                for (size_t j = 10; j < 26; ++j) printf("%02x", (unsigned)record[j]);
            }
            puts("");
            return 0;
        }
        const char *expected[] = {"branch_item_occurrences", "event_item_consume", "grant_party_item"};
        unsigned port = FD2_FLOW_NEXT;
        if (step >= 3 || strcmp(node->op, expected[step]) ||
                fd2_field_game_stage_source_node(&game, node, &port) != 1) return -1;
        pc = fd2_static_flow_edge(flow, node, port);
    }
    return -1;
}

/* sub_24754 @0x24754：从物品 100 查询到持久名册同步前。保持活动表原位，
 * 在持久表内独立控制 13、18。原 24837 查询 0Dh，默认修正查 12h。 */
static int recruit22(const char *arg) {
    unsigned mode;
    char extra;
    if (game.stage != 22 || game.turn_number != 15 || game.units.count != 42 ||
            game.roster_count != 21 || game.roster[14].text_id != 18 || game.roster[20].text_id != 16 ||
            game.units.items[14].text_id != 18 || game.units.items[17].text_id != 19 ||
            sscanf(arg, "%u%c", &mode, &extra) != 1 || mode >= 48u) return -1;
    if (!fd2_settings_gameplay_is_default()) return -1;
    if (mode >= 16) {
        size_t count;
        const fd2_setting *settings = fd2_settings_table(&count), *rule = NULL;
        for (size_t i = 0; i < count; ++i)
            if (!strcmp(settings[i].key, "rodman_recruitment")) rule = &settings[i];
        if (!rule || !fd2_setting_set(rule, "always")) return -1;
    }
    unsigned char *hero = (unsigned char *)&game.units.items[0];
    if (hero[10] || hero[11] != 100) return -1;
    if (!(mode & 1)) hero[11] = 95;
    if (mode & 8) game.roster[20].text_id = 13;
    if (!(mode & 2)) {
        memmove(game.roster+14, game.roster+15, 6*sizeof(game.roster[0]));
        game.roster_count--;
    }
    game.turn_number = (mode & 4) ? 15 : 14;
    if (mode >= 32) {
        game.roster[game.roster_count++] = game.units.items[17];
    }
    const fd2_static_flow *flow = fd2_static_flow_lookup("stage", "stage.victory.022");
    if (!flow) return -1;
    int pc = fd2_static_flow_label(flow, "n0353");
    for (unsigned i = 0; i < 20; i++) {
        const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
        if (!node || (!i && strcmp(node->op, "branch_item_occurrences"))) return -1;
        unsigned port = FD2_FLOW_NEXT;
        if (!strcmp(node->op, "roster_sync")) {
            printf("HIDDEN %d\n", fd2_field_unit_is_hidden(&game.units.items[17]) ? 1 : 0);
            return game.failure || draws ? -1 : 0;
        }
        if (!strcmp(node->op, "move") || !strcmp(node->op, "text")) {
            printf("STEP %s %d\n", node->op, (int)node->args[0]);
        } else if (strcmp(node->op, "display_mode")) {
            size_t before = game.roster_count;
            if (fd2_field_game_stage_source_node(&game, node, &port) != 1) return -1;
            if (!strcmp(node->op, "roster_append")) {
                if (game.roster_count != before+1) return -1;
                printf("STEP roster_append %u\n", (unsigned)game.roster[before].text_id);
            }
        }
        pc = fd2_static_flow_edge(flow, node, port);
    }
    return -1;
}

/* sub_33AF1 @0x33af1 和 sub_250CC @0x250cc 通过 sub_24B14 @0x24b14 搜索物品 100。
 * 同一份第 26 关受控输入分别交给两个正式条件节点，记录分支后的第一段对白。 */
static int item_gate26(void) {
    if (game.stage != 26 || game.units.count != 63 || game.roster_count != 30) return -1;
    static const char *const names[] = {"stage.entry.026", "stage.victory.026"};
    static const char *const labels[] = {"n0087", "n0250"};
    static fd2_field_game before;
    memcpy(&before, &game, sizeof(game));
    for (size_t i = 0; i < 2; i++) {
        const fd2_static_flow *flow = fd2_static_flow_lookup("stage", names[i]);
        if (!flow) return -1;
        const fd2_static_flow_node *gate = fd2_static_flow_at(flow, fd2_static_flow_label(flow, labels[i]));
        unsigned port = FD2_FLOW_NEXT;
        if (!gate || strcmp(gate->op, "branch_item_occurrences") ||
            fd2_field_game_stage_source_node(&game, gate, &port) != 1 || game.failure ||
            draws || memcmp(&before, &game, sizeof(game))) return -1;
        const fd2_static_flow_node *next = fd2_static_flow_at(flow, fd2_static_flow_edge(flow, gate, port));
        if (!next || strcmp(next->op, "text")) return -1;
        printf("ITEM26 %s %d\n", names[i], (int)next->args[0]);
    }
    return 0;
}

/* field_event_turn_slot2_random_pair @0x3623c（原 sub_3623C）。
 * 从第 28 关的实测三人组出发，穷举同一回调入口的 WORD 随机状态。 */
static int random_pair79(fd2_field_rng *stream) {
    if (game.stage != 28 || game.turn_number != 5 || game.units.count != 87 ||
        game.cell_action_completed[21] != 84 || game.metadata.turn_events[2].action != 79) return -1;
    static fd2_field_game source;
    memcpy(&source, &game, sizeof(game));
    for (unsigned seed = 0; seed <= UINT16_MAX; ++seed) {
        memcpy(&game, &source, sizeof(game));
        fd2_field_rng_seed(stream, (uint16_t)seed);
        draws = 0;
        if (fd2_field_game_common_event_begin(&game, "stage.028.action.079", 0) != 0 ||
            game.failure || game.event_resume.active || draws != 1) return -1;
        const unsigned turn = game.metadata.turn_events[2].turn;
        game.metadata.turn_events[2].turn = source.metadata.turn_events[2].turn;
        printf("%u %u %u %u", seed, draws, (unsigned)stream->state, turn);
        for (size_t i = 84; i <= 86; ++i) {
            printf(" %u", (unsigned)game.units.items[i].flags);
            game.units.items[i].flags = source.units.items[i].flags;
        }
        putchar('\n');
        if (memcmp(&source.units, &game.units, sizeof(game.units)) ||
            memcmp(&source.metadata, &game.metadata, sizeof(game.metadata)) ||
            memcmp(source.cell_action_completed, game.cell_action_completed, sizeof(game.cell_action_completed)) ||
            memcmp(source.roster, game.roster, sizeof(game.roster))) return -1;
    }
    return 0;
}

/* 只允许连续的增援检查点跨过没有其他调度的回合。用正式查询核对目标动作和阶段。 */
static int next_wave(unsigned action, unsigned offset) {
    /* sub_35833 @0x35833 按当前回合追加同号组。相邻的两次动作 57 之间不能跳过其他事件。 */
    unsigned turn = game.turn_number;
    if (!((game.stage == 20 && action == 47 && game.turn_number == 4 && offset == 2) ||
          (game.stage == 23 && action == 54 && game.turn_number == 4 && offset == 3) ||
          (game.stage == 25 && action == 57 &&
           ((turn >= 4 && turn <= 10 && !(turn % 2) && offset == 2) ||
            (turn == 12 && offset == 3))))) return 0;
    fd2_field_turn_event_match due[FD2_FIELD_EVENT_SLOTS];
    for (unsigned step = 1; step <= offset; ++step) {
        for (unsigned phase = 0; phase < 3; ++phase) {
            size_t count = fd2_field_turn_events_find(&game.metadata, game.turn_number + step, phase,
                                                      due, FD2_FIELD_EVENT_SLOTS);
            if (step == offset && phase == 0) {
                if (count != 1 || due[0].action != action) return 0;
            } else if (count) return 0;
        }
    }
    return 1;
}

static int replay(int argc, char **argv) {
    if (argc < 3 || fd2_field_game_load_active(&game, argv[1]) != 0) return -1;
    if (argc == 3 && !strcmp(argv[2], "--active-cache")) {
        /* sub_10010 @0x10010：活动读档按单位编号首次出现的顺序重建图像缓存。
         * 同时核对单位偏移 +2 和绘制实际使用的缓存，含隐藏单位。 */
        printf("{\"state\":");
        state();
        printf(",\"classes\":[");
        for (size_t i = 0; i < game.units.count; ++i) {
            const fd2_field_unit *unit = &game.units.items[i];
            if (unit->sprite_cache_class != game.units.sprite_cache_classes[i]) return -1;
            printf("%s%u", i ? "," : "", (unsigned)unit->sprite_cache_class);
        }
        printf("]}\n");
        return 0;
    }
    /* 原档没有等待消耗后的随机流。固定试验起点，只报告本次调用数和可观察结果。 */
    static fd2_field_rng stream;
    fd2_field_rng_seed(&stream, 0);
    game.attack_rng = draw;
    game.attack_rng_userdata = &stream;
    if (argc == 3 && !strcmp(argv[2], "--command25")) {
        /* field_player_command_execute @0x18d8c（旧 FUN_0003dfa0）。
         * 复用实窗的原地移动，先读默认选择，再按下移键。 */
        if (game.stage != 25 || fd2_field_game_confirm_cursor(&game) ||
                fd2_field_game_confirm_cursor(&game) || fd2_field_game_execute_move(&game, NULL, 0) ||
                game.selected_unit != 0 || game.interaction != FD2_FIELD_INTERACTION_COMMAND) return -1;
        int initial = game.command_selected;
        uint8_t opening[4], disabled[4];
        memcpy(opening, game.command_open_disabled, sizeof(opening));
        memcpy(disabled, game.command_disabled, sizeof(disabled));
        if (initial != FD2_FIELD_COMMAND_ITEM || fd2_field_game_confirm_command(&game) ||
                game.interaction != FD2_FIELD_INTERACTION_ITEM_MENU ||
                fd2_field_game_end_item_menu(&game) || game.command_selected != initial ||
                memcmp(game.command_disabled, disabled, sizeof(disabled))) return -1;
        if (fd2_field_game_select_command_direction(&game, FD2_FIELD_COMMAND_DIRECTION_DOWN) < 0 ||
                draws != 0) return -1;
        printf("{\"opening\":[%u,%u,%u,%u],\"reopen\":[%u,%u,%u,%u],"
               "\"disabled\":[%u,%u,%u,%u],\"selected\":%d,\"down\":%d}\n",
               (unsigned)opening[0], (unsigned)opening[1], (unsigned)opening[2], (unsigned)opening[3],
               (unsigned)game.command_open_disabled[0], (unsigned)game.command_open_disabled[1],
               (unsigned)game.command_open_disabled[2], (unsigned)game.command_open_disabled[3],
               (unsigned)game.command_disabled[0], (unsigned)game.command_disabled[1],
               (unsigned)game.command_disabled[2], (unsigned)game.command_disabled[3],
               initial, game.command_selected);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[2], "--ai5")) return ai_chest(argv[3]);
    if (argc == 4 && !strcmp(argv[2], "--book")) return book_chest(argv[3]);
    if (argc == 4 && !strcmp(argv[2], "--items20")) return item_gate20(argv[3], 0);
    if (argc == 4 && !strcmp(argv[2], "--collection20")) return item_gate20(argv[3], 1);
    if (argc == 3 && !strcmp(argv[2], "--item26")) return item_gate26();
    if (argc == 3 && !strcmp(argv[2], "--pair79")) return random_pair79(&stream);
    if (argc == 3 && !strcmp(argv[2], "--teleport82"))
        return game.stage == 29 ? run_leaves(82, 0, 1) : -1;
    if (argc == 4 && !strcmp(argv[2], "--full-39")) return full_reward(argv[3], 39);
    if (argc == 4 && !strcmp(argv[2], "--full-41")) return full_reward(argv[3], 41);
    if (argc == 4 && !strcmp(argv[2], "--full-51")) return full_reward(argv[3], 51);
    if (argc == 4 && !strcmp(argv[2], "--full-55")) return full_reward(argv[3], 55);
    /* field_event_actor17_exchange_item11_once @0x35730。用真实交锋确认存活分支。 */
    if (argc == 4 && !strcmp(argv[2], "--exchange-55")) {
        if (game.stage != 24 || game.units.count != 62 || game.units.items[17].unit_id != 104) return -1;
        unsigned actor = 0;
        if (!strcmp(argv[3], "other")) actor = 1;
        else if (!strcmp(argv[3], "survive")) game.units.items[17].hp = game.units.items[17].hp_max;
        else if (strcmp(argv[3], "repeat")) return -1;
        game.experience_value = 1234;
        return run(55, actor) || game.experience_value ? -1 : 0;
    }
    if (argc == 4 && !strcmp(argv[2], "--recruit-15")) return recruit15(argv[3]);
    if (argc == 4 && !strcmp(argv[2], "--recruit-22")) return recruit22(argv[3]);
    if (argc == 3 && !strcmp(argv[2], "--full-8")) {
        if (game.stage != 12 || game.turn_number != 1 || game.units.count != 59) return -1;
        unsigned char *hero = (unsigned char *)&game.units.items[0];
        for (size_t i = 10; i < 26; i += 2) hero[i] &= 127u;
        return run(8, 0);
    }
    if (argc == 4 && !strcmp(argv[2], "--chest58")) {
        if (strlen(argv[3]) != 1 || argv[3][0] < '0' || argv[3][0] > '5') return -1;
        unsigned index = (unsigned)(argv[3][0] - '0');
        return chest(index % 5u, index == 5u);
    }
    /* 第 26 关 63 已在第 2 回合触发。只在内存选择 255 的回调边界，
     * 验证首个有效动作和它的重复调用，不继续分派后面的 255 空槽。 */
    if (argc == 3 && !strcmp(argv[2], "--scheduled-65")) {
        fd2_field_turn_event_match due[FD2_FIELD_EVENT_SLOTS];
        if (game.stage != 26 || game.turn_number != 3 || game.cell_action_completed[16] ||
                game.metadata.turn_events[0].turn != 2) return -1;
        game.turn_number = 255;
        size_t count = fd2_field_turn_events_find(&game.metadata, game.turn_number, 0,
                                                  due, FD2_FIELD_EVENT_SLOTS);
        if (count != 15 || due[0].slot != 1 || due[0].action != 65 || due[1].action != 255) return -1;
        if (run(due[0].action, 0) != 0) return -1;
        return run(due[0].action, 0);
    }
    for (int i = 2; i < argc; ++i) {
        unsigned actor, target, offset, action;
        char extra;
        if (sscanf(argv[i], "%u,%u,%u,%u%c", &action, &actor, &target, &offset, &extra) != 4 ||
            offset > 255u - game.turn_number ||
            (offset > 1 && (i == 2 || actor || target != 255 || !next_wave(action, offset)))) return -1;
        /* 只在有原版回合证据的调度边界推进，不执行中间随机战斗。 */
        game.turn_number += (uint8_t)offset;
        /* 按原版实窗末击目标和 field_defeated_units_finalize @0x1db65
         * 只修改入参内存副本，禁止把这一步当成击杀实跑。 */
        if (target != 255) {
            if (target >= game.units.count) return -1;
            fd2_field_unit *defeated = &game.units.items[target];
            if (defeated->hp != 1 || fd2_field_unit_is_hidden(defeated)) return -1;
            defeated->hp = 0;
            defeated->flags = FD2_FIELD_UNIT_FLAG_HIDDEN;
        }
        if (run(action, actor) != 0) return -1;
    }
    return 0;
}

/* field_cell_event_lookup @0x13a44 和 map_cell_info_at @0x12e38。
 * 走正式资源入口与两种查询参数。未命中不应改写调用方保存的值。 */
static int cells(unsigned stage) {
    printf("MAP %u %d %d\n", stage, game.map.width, game.map.height);
    for (int y = 0; y < game.map.height; ++y) {
        for (int x = 0; x < game.map.width; ++x) {
            uint32_t cell = fd2_field_map_cell(&game.map, x, y);
            unsigned terrain = fd2_field_cell_terrain(cell);
            unsigned index = (cell >> 16) & 31u;
            unsigned pending[2] = {255, 255};
            for (unsigned kind = 0; kind < 2; ++kind) {
                uint8_t code = 255;
                size_t slot = SIZE_MAX;
                int hit = fd2_field_cell_event_find(&game.map, &game.terrain,
                        &game.metadata, x, y, (uint8_t)kind, &code, &slot);
                if (hit < 0 || (hit && (!index || slot != index - 1 || code == 255)) ||
                        (!hit && (slot != SIZE_MAX || code != 255))) return -1;
                pending[kind] = code;
            }
            unsigned flags = game.terrain.attrs[terrain].flags & 0x60u;
            if (!index && !flags) continue;
            if (flags && index >= FD2_FIELD_EVENT_SLOTS) return -1;
            const fd2_field_cell_action *action = flags ? &game.metadata.cell_actions[index] : NULL;
            printf("CELL %d %d %u %u %u %u %u %u %u\n", x, y, terrain, index, flags,
                   pending[0], pending[1], action ? (unsigned)action->mode : 255u,
                   action ? (unsigned)action->param : 0u);
        }
    }
    return 0;
}

static int turns(unsigned stage) {
    fd2_field_turn_event_match due[FD2_FIELD_EVENT_SLOTS];
    printf("STAGE %u\n", stage);
    for (uint32_t turn = 0; turn <= 256; ++turn) {
        for (unsigned phase = 0; phase < 3; ++phase) {
            size_t count = fd2_field_turn_events_find(&game.metadata, turn, (uint8_t)phase,
                                                      due, FD2_FIELD_EVENT_SLOTS);
            for (size_t i = 0; i < count; ++i)
                printf("DUE %u %u %u %u\n", (unsigned)turn, (unsigned)due[i].phase,
                       (unsigned)due[i].slot, (unsigned)due[i].action);
        }
    }
    return 0;
}

/* 只走第 22、27 关入场的逐槽显隐段。初次统一隐藏到第一条判断之间的
 * 平移和过场已由实窗覆盖。实际节点按 HP 判定，字段写入和条件枚举各自独立。 */
static int entry_hp(unsigned stage, unsigned count) {
    static fd2_field_game expected;
    const fd2_static_flow *flow = fd2_static_flow_lookup("stage",
        stage == 22 ? "stage.source.entry.022" : "stage.source.entry.027");
    if (!flow) return -1;
    int first = -1, hide = -1;
    for (int i = 0; i < flow->count; i++) {
        const fd2_static_flow_node *node = &flow->nodes[i];
        if (!strcmp(node->op, "unit_field_write") && node->args[0] == 0 &&
            node->args[1] == (int32_t)count-1 && node->args[2] == FD2_UNIT_FLAGS &&
            node->args[3] == FD2_UNIT_SET && node->args[4] == 1) hide = i;
        if (!strcmp(node->op, "branch_actor") && node->args[0] == 0) first = i;
    }
    if (hide < 0 || first < 0) return -1;
    const uint16_t hp[] = {0, 1, UINT16_MAX};
    for (unsigned pass = 0; pass < 3; pass++) {
        memset(&game, 0, sizeof(game));
        game.ready = 1;
        game.stage = stage;
        game.units.count = count+1;
        for (unsigned i = 0; i <= count; i++) {
            game.units.items[i].hp = hp[(i+pass)%3];
            game.units.items[i].flags = 0x84;
            game.units.items[i].direction = 3;
        }
        memcpy(&expected, &game, sizeof(game));
        unsigned port;
        if (fd2_field_game_stage_source_node(&game, &flow->nodes[hide], &port) != 1 ||
            port != FD2_FLOW_NEXT) return -1;
        for (unsigned i = 0; i < count; i++) expected.units.items[i].flags = 1;
        if (memcmp(&game, &expected, sizeof(game))) return -1;
        int pc = first;
        for (unsigned i = 0; i < count; i++) {
            const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
            fd2_field_unit *unit = &expected.units.items[i];
            if (!node || strcmp(node->op, "branch_actor") || node->args[0] != (int32_t)i ||
                node->args[1] != FD2_EVENT_ACTOR_HP || node->args[2] != FD2_EVENT_NE || node->args[3] ||
                fd2_field_game_stage_source_node(&game, node, &port) != 1 ||
                port != (unit->hp ? FD2_FLOW_YES : FD2_FLOW_NO) ||
                memcmp(&game, &expected, sizeof(game))) return -1;
            pc = fd2_static_flow_edge(flow, node, port);
            const fd2_static_flow_node *next = fd2_static_flow_at(flow, pc);
            if (!next) return -1;
            printf("entry %u %u %u %s %u %s\n", stage, i, (unsigned)unit->hp, node->id, port, next->id);
            if (unit->hp) {
                for (int step = 0; step < (stage == 22 ? 2 : 1); step++) {
                    const fd2_static_flow_node *write = fd2_static_flow_at(flow, pc);
                    if (!write || strcmp(write->op, "unit_field_write") ||
                        fd2_field_game_stage_source_node(&game, write, &port) != 1 ||
                        port != FD2_FLOW_NEXT) return -1;
                    if (step) unit->direction = 2;
                    else unit->flags = 0;
                    if (memcmp(&game, &expected, sizeof(game))) return -1;
                    pc = fd2_static_flow_edge(flow, write, port);
                }
            }
        }
        const fd2_static_flow_node *stop = fd2_static_flow_at(flow, pc);
        if (!stop || strcmp(stop->op, "refresh")) return -1;
    }
    return 0;
}

/* sub_22253 @0x22253 顶行只擦除 18 行。用有标记的测试页核对每行
 * 24 字节的取样位置、屏幕落点和相邻行，不打开 SDL 窗口或推进真实时间。 */
static int teleport_rows(fd2_vga *vga, const fd2_archive *other, unsigned dy) {
    const fd2_static_flow *flow = fd2_static_flow_lookup("stage", "stage.source.teleport");
    const fd2_static_flow_node *branch = NULL;
    if (!flow) return -1;
    for (int i = 0; i < flow->count; i++)
        if (!strcmp(flow->nodes[i].op, "teleport_top")) branch = &flow->nodes[i];
    fd2_scene_teleport_scope *scope = NULL;
    if (!branch || fd2_scene_teleport_begin(&scope, &game, vga, other, 0, 5, 6,
            game.camera_cell_x+1, game.camera_cell_y+(int)dy) != 0) {
        fprintf(stderr, "teleport begin failed dy=%u\n", dy);
        return -1;
    }
    int status = -1;
    int top = fd2_scene_teleport_top(scope);
    unsigned port = dy ? FD2_FLOW_NO : FD2_FLOW_YES;
    int pc = fd2_static_flow_edge(flow, branch, port);
    unsigned rows = dy ? 24 : 18;
    uint8_t expected[64000];
    memset(expected, 0xa5, sizeof(expected));
    memcpy(vga->video.framebuffer, expected, sizeof(expected));
    if (top != !dy) goto done;
    for (unsigned row = 0; row < rows; row++) {
        const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
        if (!node || strcmp(node->op, "teleport_wipe") || node->args[0] != (int32_t)row) goto done;
        uint8_t *line = expected+((dy ? 22u : 4u)+row)*320u+28u;
        for (unsigned col = 0; col < 24; col++) line[col] = (uint8_t)(row*24u+col);
        if (fd2_field_page_write(vga->field_page, 96, (dy ? 90 : 72)+(int)row, 24, 1, line, 24, 24) ||
            fd2_scene_teleport_wipe(scope, row) || memcmp(vga->video.framebuffer, expected, sizeof(expected))) goto done;
        pc = fd2_static_flow_edge(flow, node, FD2_FLOW_NEXT);
        node = fd2_static_flow_at(flow, pc);
        if (!node || strcmp(node->op, "delay") || node->args[0] != 10) goto done;
        pc = fd2_static_flow_edge(flow, node, FD2_FLOW_NEXT);
    }
    if (!fd2_static_flow_at(flow, pc) || strcmp(flow->nodes[pc].op, "teleport_expand") ||
        (!dy && fd2_scene_teleport_wipe(scope, 18) != 0) || fd2_scene_teleport_wipe(scope, 24) != -1 ||
        memcmp(vga->video.framebuffer, expected, sizeof(expected))) goto done;
    printf("teleport %u %s %u %s %u\n", dy, branch->id, port, flow->nodes[branch->edges[port]].id, rows);
    status = 0;
done:
    if (status) fprintf(stderr, "teleport mismatch dy=%u top=%d pc=%d\n", dy, top, pc);
    fd2_scene_teleport_release(&scope);
    return status;
}

static int entry_branches(const fd2_archive *other) {
    if (entry_hp(22, 16) || entry_hp(27, 20)) return -1;
    static fd2_vga vga;
    memset(&game, 0, sizeof(game));
    vga.field_page = fd2_field_page_create();
    if (!vga.field_page) return -1;
    fd2_input_init(&vga.input);
    int result = fd2_field_game_open(&game, &vga, other, 0);
    if (!result) {
        result = fd2_field_game_bind_visual(&game, &vga) ||
                 teleport_rows(&vga, other, 0) || teleport_rows(&vga, other, 1);
        fd2_field_game_close(&game);
    }
    fd2_field_page_destroy(vga.field_page);
    return result;
}

int main(int argc, char **argv) {
    fd2_archive other = {0};
    if (fd2_archive_open(&other, "original_game/FDOTHER.DAT") != 0) return 1;
    if (argc == 2 && !strcmp(argv[1], "--entry-branches")) {
        int status = entry_branches(&other);
        if (status) fprintf(stderr, "Entry branch check failed\n");
        fd2_archive_close(&other);
        return status || fflush(stdout) || ferror(stdout);
    }
    int scan = argc == 2 && !strcmp(argv[1], "--cells");
    int schedule = argc == 2 && !strcmp(argv[1], "--turns");
    int result = 0;
    for (unsigned stage = 0; stage < (scan || schedule ? 30u : 1u) && !result; ++stage) {
        result = fd2_field_game_open_resources(&game, &other, stage);
        if (!result) result = scan ? cells(stage) : schedule ? turns(stage) : replay(argc, argv);
        fd2_field_game_close(&game);
    }
    fd2_archive_close(&other);
    if (result) fprintf(stderr, "Event replay failed\n");
    return result ? 1 : 0;
}
