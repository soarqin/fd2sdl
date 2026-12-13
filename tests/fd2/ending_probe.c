/* 片尾 sub_31529 @0x31529 的 20 对演出及 sub_31C49 @0x31c49 人物卡。
 * 借用交接测试的无窗口呈现与合成时钟。单独输出测试选项，不并入实窗 FD2FLOW。 */
#include <stdio.h>
#include "scene.h"
#include "field_game.h"
#include "static_data.h"
#undef fd2_static_flow_edge

static unsigned key_budget, key_polls;
static const fd2_field_game *observed_game;
static int ending_key(fd2_vga *vga) {
    if (key_polls++ < key_budget) {
        if (vga->input.queued_count) {
            fprintf(stderr, "credit key was not consumed at %u\n", key_polls);
            return 0;
        }
        vga->input.queued_count = 1;
        vga->input.queued_keys[0].key = FD2_INPUT_KEY_Z;
    }
    return fd2_input_check(vga);
}

static int ending_edge(const fd2_static_flow *flow, const fd2_static_flow_node *node, unsigned port) {
    int next = fd2_static_flow_edge(flow, node, port);
    const fd2_static_flow_node *target = fd2_static_flow_at(flow, next);
    if (target && !strncmp(node->op, "branch_cin_", 11))
        printf("edge %s %s %u %s\n", flow->id, node->id, port, target->id);
    if (target && !strcmp(node->op, "cin_credits_actor")) {
        unsigned outer = (unsigned)node->args[0];
        unsigned raw = outer < 2 ? 1-outer : outer;
        if (!observed_game || raw >= observed_game->units.count) return -1;
        const fd2_field_unit *unit = &observed_game->units.items[raw];
        printf("actor %u %u %u %u\n", outer, unit->unit_id, unit->text_id, unit->movement_profile);
    }
    if (target && !strcmp(node->op, "cin_credits_card"))
        printf("card %d\n", (int)node->args[0]);
    if (target && !strcmp(node->op, "cin_montage_frame"))
        printf("frame %d\n", (int)node->args[0]);
    return next;
}

#define fd2_static_flow_edge ending_edge
#define fd2_input_check ending_key
#define main scene_handoff_main
#include "scene_handoff_test.c"
#undef main
#undef fd2_input_check
#undef fd2_static_flow_edge

typedef struct { unsigned value, calls; } ending_random;
static uint32_t ending_draw(void *userdata) {
    ending_random *draws = userdata;
    draws->calls++;
    return draws->value;
}

/* 在父图打开与关闭演出之间只略去调色和淡出。两侧分派、追加轮次和完整轮次图走生产节点。 */
static int montage_cases(scene_flow_context *c, const fd2_static_flow *flow, ending_random *draws) {
    fd2_field_game *game = c->mutable_game;
    unsigned pairs = 0;
    for (unsigned i = 0; i < flow->count; i++) {
        const fd2_static_flow_node *open = &flow->nodes[i];
        if (strcmp(open->op, "cin_montage_open")) continue;
        pairs++;
        for (unsigned value = 2; value <= 3; value++) {
            printf("pair %d %d %d %u\n", (int)open->args[0], (int)open->args[1], (int)open->args[2], value);
            game->units.count = 2;
            for (int side = 0; side < 2; side++) {
                fd2_field_unit *actor = &game->units.items[side];
                actor->unit_id = (uint8_t)open->args[side];
                actor->side = actor->unit_id < 76 ? 2 : 0;
            }
            scene_source_load(c);
            draws->value = value;
            draws->calls = 0;
            int pc = (int)i, closed = 0;
            for (int step = 0; step < 64; step++) {
                const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
                CHECK(node);
                unsigned port = FD2_FLOW_NEXT;
                if (strcmp(node->op, "palette_subtract") && strcmp(node->op, "call_fade_out"))
                    CHECK(scene_cinematic_node(c, node, &port) == 1);
                if (!strcmp(node->op, "cin_montage_close")) { closed = 1; break; }
                pc = ending_edge(flow, node, port);
                CHECK(pc >= 0);
            }
            CHECK(closed && draws->calls == 2);
            printf("draws %u\n", draws->calls);
        }
    }
    CHECK(pairs == 20);
    return 0;
}

/* 参数边界是单节点检查。零人名册只在此检查，不送入正式 credits_setup。 */
static int isolated_choices(scene_flow_context *c, const fd2_static_flow *flow) {
    fd2_field_game *game = c->mutable_game;
    for (unsigned i = 0; i < flow->count; i++) {
        const fd2_static_flow_node *n = &flow->nodes[i];
        for (int bit = 0; bit < 2; bit++) {
            int value;
            if (!strcmp(n->op, "branch_cin_stage")) {
                value = bit ? 26 : 30;
                game->stage = (size_t)value;
            } else if (!strcmp(n->op, "branch_cin_roster_count")) {
                value = n->args[0]+bit;
                game->roster_count = (size_t)value;
            } else if (!strcmp(n->op, "branch_cin_credits_skip")) {
                value = bit;
                CHECK(fd2_scene_cinematic_credits_skip_set(c->cinematic, value) == 0);
            } else continue;
            unsigned port = FD2_FLOW_ERROR;
            printf("isolated %d\n", value);
            CHECK(scene_cinematic_node(c, n, &port) == 1);
            CHECK(ending_edge(flow, n, port) >= 0);
        }
    }
    return 0;
}

static int ending_cases(const fd2_archive *archive) {
    static fd2_vga vga;
    static fd2_field_game game;
    static fd2_scene_field_state state;
    static scene_flow_context c;
    ending_random draws = {0};
    reset_controls(&vga);
    CHECK(fd2_field_game_open(&game, &vga, archive, 0) == 0);
    game.attack_rng = ending_draw;
    game.attack_rng_userdata = &draws;
    c.game = c.mutable_game = &game;
    observed_game = &game;
    c.fdother = archive;
    c.state = &state;
    c.source_flow = c.fast = 1;
    c.vga = &vga;
    const fd2_static_flow *ending = fd2_static_flow_lookup("stage", "stage.cinematic.ending");
    const fd2_static_flow *credits = fd2_static_flow_lookup("stage", "stage.cinematic.credits");
    CHECK(ending && credits);
    unsigned stage, count, budget;
    while (scanf("%u %u %u", &stage, &count, &budget) == 3) {
        CHECK((stage == 26 || stage == 30) && count >= 2 && count <= FD2_SAVE_BATTLE_MAX_ROSTER);
        CHECK(budget == 0 || budget == 660);
        game.stage = stage;
        game.roster_count = count;
        memset(game.roster, 0, sizeof(game.roster));
        for (size_t i = 0; i < count*sizeof(*game.roster); i++) {
            unsigned byte;
            CHECK(scanf("%2x", &byte) == 1);
            ((uint8_t *)game.roster)[i] = (uint8_t)byte;
        }
        printf("credits %u %u %u\n", stage, count, budget);
        key_budget = budget;
        key_polls = draws.calls = 0;
        presents = 0;
        scene_source_load(&c);
        CHECK(scene_flow_run(&c, credits) == 0);
        CHECK(!fd2_input_check(&vga) && !scene_host_quit_requested && game.roster_count == count);
        printf("polls %u\n", key_polls);
        fd2_scene_cinematic_close(&c.cinematic);
    }
    CHECK(feof(stdin) && !ferror(stdin));
    CHECK(game.stage == 26 || game.stage == 30);
    CHECK(montage_cases(&c, ending, &draws) == 0);
    CHECK(isolated_choices(&c, ending) == 0);
    CHECK(isolated_choices(&c, credits) == 0);
    fd2_scene_cinematic_close(&c.cinematic);
    fd2_field_game_close(&game);
    fd2_field_page_destroy(test_page);
    puts("done");
    return 0;
}

/* 只查实际名册没有覆盖的出场长度。槽位和文字为合成前置条件，
 * 不由此断言这些人物能够入队，或角色介绍可在正常游戏中出现。 */
static int extra_parts(const fd2_archive *archive) {
    static fd2_vga vga;
    static fd2_field_game game;
    static fd2_scene_field_state state;
    static scene_flow_context c;
    reset_controls(&vga);
    CHECK(fd2_field_game_open(&game, &vga, archive, 0) == 0);
    game.stage = 26;
    game.roster_count = 2;
    game.units.items[0].text_id = 0;
    game.units.items[0].movement_profile = 1;
    c.game = c.mutable_game = &game;
    c.fdother = archive;
    c.state = &state;
    c.source_flow = c.fast = 1;
    c.vga = &vga;
    const fd2_static_flow *flow = fd2_static_flow_lookup("stage", "stage.cinematic.card_first");
    CHECK(flow && fd2_scene_cinematic_open(&c.cinematic, &vga, &game, archive) == 0);
    CHECK(fd2_scene_cinematic_credits_assets_open(c.cinematic) == 0);
    unsigned unit, index, checked = 0;
    while (scanf("%u %u", &unit, &index) == 2) {
        CHECK(unit < 128 && index < 255);
        game.units.items[0].unit_id = (uint8_t)unit;
        scene_source_load(&c);
        CHECK(fd2_scene_cinematic_credits_actor(c.cinematic, 1) == 0);
        unsigned found = 0;
        for (unsigned i = 0; i < flow->count; i++) {
            const fd2_static_flow_node *n = &flow->nodes[i];
            if (strcmp(n->op, "branch_cin_credits_part") || n->args[0] != (int32_t)index) continue;
            printf("intro %u %u\n", unit, index);
            unsigned port = FD2_FLOW_ERROR;
            CHECK(scene_cinematic_node(&c, n, &port) == 1 && ending_edge(flow, n, port) >= 0);
            found++;
        }
        CHECK(found == 1 && fd2_scene_cinematic_credits_actor_close(c.cinematic) == 0);
        checked++;
    }
    CHECK(checked && feof(stdin) && !ferror(stdin));
    CHECK(fd2_scene_cinematic_credits_assets_close(c.cinematic) == 0);
    fd2_scene_cinematic_close(&c.cinematic);
    fd2_field_game_close(&game);
    fd2_field_page_destroy(test_page);
    puts("done");
    return 0;
}

/* 存档名册可放 32 人。用同一有效角色填满尾部，单独核对资源 30 的出场上限，
 * 排除姓名、肖像或介绍动画无效导致的假拒绝。 */
static int credits_capacity(const fd2_archive *archive) {
    static fd2_vga vga;
    static fd2_field_game game;
    fd2_scene_cinematic *scope = NULL;
    reset_controls(&vga);
    CHECK(fd2_field_game_open(&game, &vga, archive, 0) == 0);
    CHECK(game.roster_count > 0 && game.roster_count <= 31);
    for (size_t i = game.roster_count; i < 32; i++) game.roster[i] = game.roster[0];
    fd2_field_unit saved[FD2_SAVE_BATTLE_MAX_ROSTER];
    memcpy(saved, game.roster, sizeof(saved));
    const unsigned stages[] = {26, 30};
    for (size_t i = 0; i < 2; i++) {
        game.stage = stages[i];
        for (size_t count = 31; count <= 32; count++) {
            game.roster_count = count;
            CHECK(fd2_field_game_source_credits_setup(&game) == 0);
            CHECK(game.units.count == 31 && game.units.items[30].unit_id == saved[30].unit_id);
            CHECK(fd2_scene_cinematic_open(&scope, &vga, &game, archive) == 0);
            CHECK(fd2_scene_cinematic_credits_assets_open(scope) == 0);
            int result = fd2_scene_cinematic_credits_actor(scope, count - 1);
            CHECK(result == (count == 32 ? -1 : 0));
            if (count == 32) CHECK(fd2_scene_cinematic_credits_actor(scope, 30) == 0);
            CHECK(fd2_scene_cinematic_credits_actor_close(scope) == 0);
            CHECK(fd2_scene_cinematic_credits_assets_close(scope) == 0);
            fd2_scene_cinematic_close(&scope);
            CHECK(game.stage == stages[i] && game.roster_count == count &&
                  !memcmp(game.roster, saved, sizeof(saved)));
            printf("credits stage=%u roster=%zu units=%zu index=%zu result=%d roster_unchanged=1\n",
                   stages[i], count, game.units.count, count - 1, result);
        }
    }
    fd2_field_game_close(&game);
    fd2_field_page_destroy(test_page);
    return 0;
}

int main(int argc, char **argv) {
    int extra = argc == 2 && !strcmp(argv[1], "--intro-only");
    int capacity = argc == 2 && !strcmp(argv[1], "--credits-capacity");
    CHECK(argc == 1 || extra || capacity);
    fd2_archive archive = {0};
    CHECK(fd2_archive_open(&archive, "original_game/FDOTHER.DAT") == 0);
    int status = capacity ? credits_capacity(&archive) :
                 extra ? extra_parts(&archive) : ending_cases(&archive);
    fd2_archive_close(&archive);
    return status || fflush(stdout) || ferror(stdout);
}
