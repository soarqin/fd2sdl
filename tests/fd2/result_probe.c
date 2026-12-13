/* 原版 0x51b19 结果表，玩家回调后 0x1197b 的结果与剧情提交顺序。
 * 由 verify_fd2_results.py 输入受控记录。仅用 ACK 替代剧情呈现。
 * 保留槽 95 为可行动玩家，避免结果返回后启动新的整轮。 */
#include <stdio.h>
#include <string.h>

#include "field_game.h"
#include "static_data.h"

static fd2_field_game game;
static fd2_field_units before_units;
static fd2_field_unit before_roster[FD2_SAVE_BATTLE_MAX_ROSTER];
static unsigned char before_events[FD2_SAVE_BATTLE_CELL_STATE_SIZE];

static int original_result(fd2_field_battle_result result) {
    switch (result) {
        case FD2_FIELD_BATTLE_ONGOING: return 0;
        case FD2_FIELD_BATTLE_DEFEAT: return 1;
        case FD2_FIELD_BATTLE_VICTORY: return 2;
        default: return -1;
    }
}

static int unchanged(void) {
    return game.units.count == 96 && game.roster_count == 32 &&
        !memcmp(&game.units, &before_units, sizeof(before_units)) &&
        !memcmp(game.roster, before_roster, sizeof(before_roster)) &&
        !memcmp(game.cell_action_completed, before_events, sizeof(before_events));
}

static int run(const char *line, int trace_cases) {
    const fd2_field_battle_result outcomes[] = {
        FD2_FIELD_BATTLE_ONGOING, FD2_FIELD_BATTLE_DEFEAT, FD2_FIELD_BATTLE_VICTORY
    };
    unsigned id, stage, turn, initial, events, member, enemy, hp;
    char flags[97];
    if (sscanf(line, "%u %u %u %u %u %u %u %u %96s", &id, &stage, &turn, &initial,
               &events, &member, &enemy, &hp, flags) != 9 || stage >= 30 || initial > 2 ||
        events > 7 || member > 32 || enemy > 1 || hp > 65535 || strlen(flags) != 96 ||
        flags[95] != '0' || strspn(flags, "01") != 96) return -1;
    memset(&game, 0, sizeof(game));
    game.ready = 1;
    game.stage = stage;
    game.turn_number = turn;
    game.active_side = 2;
    game.selected_unit = -1;
    game.interaction = FD2_FIELD_INTERACTION_BROWSE;
    game.battle_result = outcomes[initial];
    game.units.count = 96;
    for (unsigned i = 0; i < game.units.count; ++i) {
        fd2_field_unit *u = &game.units.items[i];
        u->flags = (uint8_t)((i == 95 ? 0 : 0x84) | (flags[i] - '0'));
        u->side = (i == 0 || i == 95) ? 2 : (i == 94 && enemy ? 0 : 1);
        u->hp = (uint16_t)hp;
        u->text_id = 18;
    }
    game.roster_count = 32;
    for (unsigned i = 0; i < game.roster_count; ++i) {
        game.roster[i].text_id = i == member ? 18 : 17;
        game.roster[i].flags = 1;
    }
    for (unsigned i = 0; i < 3; ++i)
        game.cell_action_completed[18+i] = (events & (1u << i)) ? 0xff : 0;
    before_units = game.units;
    memcpy(before_roster, game.roster, sizeof(before_roster));
    memcpy(before_events, game.cell_action_completed, sizeof(before_events));
    /* 与分支日志写入同一流。每个首次出现的出口可追溯到这次输入。 */
    if (trace_cases && fprintf(stderr, "FD2CASE\t%u\t%u\n", id, stage) < 0) return -1;
    if (fd2_field_game_complete_player_controller(&game, 95) != 0) return -1;
    unsigned waits = 0;
    while (game.event_resume.active) {
        fd2_static_flow_node node;
        size_t actor;
        if (++waits > 2 || !unchanged() ||
            fd2_field_game_common_event_peek(&game, &node, &actor) != 1 ||
            actor != 95 || strcmp(node.op, "story")) return -1;
        printf("story %u %d %d\n", id, (int)node.args[0], original_result(game.battle_result));
        if (fd2_field_game_common_event_reply(&game, FD2_FLOW_ACK) != 0) return -1;
    }
    if (!unchanged() || game.failure != FD2_FIELD_FAILURE_NONE || game.turn_number != turn ||
        game.active_side != 2 || game.player_post_waiting_phase) return -1;
    printf("result %u %d\n", id, original_result(game.battle_result));
    return 0;
}

int main(int argc, char **argv) {
    char line[256];
    int trace_cases = argc == 2 && !strcmp(argv[1], "--trace-cases");
    if (argc != 1 && !trace_cases) return 2;
    while (fgets(line, sizeof(line), stdin)) {
        if (run(line, trace_cases) != 0) {
            fprintf(stderr, "result probe failed on %s", line);
            return 1;
        }
    }
    return ferror(stdin) || fflush(stdout) || ferror(stdout) ||
           (trace_cases && (fflush(stderr) || ferror(stderr)));
}
