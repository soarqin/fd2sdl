/* sub_26152 @0x26152 准备页及 0x26eda 菜单。借用原有无窗口绘制和时钟，
 * 在指定等待节点送入普通按键，记录实际出口。不替换业务判断或写入。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "field_prepare_play.h"
#include "field_unit_base.h"
#include "settings.h"
#include "battle_animation.h"
#include "common/clock/bios_clock.h"
#include "static_data.h"
#undef fd2_static_flow_edge

static fd2_vga *screen;
static const char *commands;
static unsigned expected_port, actions, steps;
static void page_key(unsigned offset);

/* field_rng_next @0x4ebe3 和 field_growth_stat_present_apply @0x1e529。
 * 读取每次实际取值前的种子，独立核对零增量、消耗次数和 5 个字段。
 * 对话本身也消耗随机数，两次成长之间不能假定种子连续。 */
static const fd2_field_play_context *current;
static unsigned gain_count;
static uint16_t gain_seed, gain_values[5];

static int check_gain(const fd2_static_flow_node *node) {
    if (gain_count >= 5 || node->args[0] != (int32_t)gain_count) return -1;
    const uint8_t *growth = fd2_field_unit_growth_record_get(current->preparation.unit_area[7]);
    if (!growth) return -1;
    unsigned low = growth[2*gain_count], high = growth[2*gain_count+1];
    uint16_t expected = gain_seed;
    unsigned value = low;
    if (high > low) {
        uint16_t tmp = (uint16_t)(gain_seed+0x9014u);
        expected = (uint16_t)((tmp<<3) | (tmp>>13));
        value += expected % (high-low);
    }
    if (current->rng.state != expected || current->message_number != value) return -1;
    printf("gain %u %u %u %u\n",gain_count,(unsigned)gain_seed,(unsigned)expected,value);
    gain_values[gain_count++] = (uint16_t)value;
    return 0;
}

static int input_node(const char *op) {
    return !strcmp(op,"menu_pick") || !strncmp(op,"pick_",5) ||
           !strcmp(op,"wait_key") || !strcmp(op,"confirm");
}

static int send_key(char key) {
    SDL_Scancode code;
    switch (key) {
        case 'Z': code = SDL_SCANCODE_RETURN; break;
        case 'X': code = SDL_SCANCODE_ESCAPE; break;
        case 'R': code = SDL_SCANCODE_RIGHT; break;
        case 'D': code = SDL_SCANCODE_DOWN; break;
        default: return -1;
    }
    fd2_input_set_test_key_state(&screen->input, code, 1);
    fd2_input_begin_test_frame(&screen->input, 2*actions);
    fd2_input_set_test_key_state(&screen->input, code, 0);
    fd2_input_begin_test_frame(&screen->input, 2*actions+1);
    ++actions;
    return 0;
}

static const fd2_static_flow_node *at_node(const fd2_static_flow *flow, int pc) {
    const fd2_static_flow_node *node = fd2_static_flow_at(flow, pc);
    if (!node || ++steps > 1000) return NULL;
    if (!strcmp(node->op,"growth_select")) gain_seed = current->rng.state;
    if (!strcmp(node->op,"detail_member")) page_key(13);
    if (!strcmp(node->op,"manual_save")) page_key(6);
    /* 成长提示 490–494 自带等键控制字，独立于后面的移动力确认。 */
    if (!strcmp(node->op,"show_message") && node->args[2] == 3 && send_key('Z')) return NULL;
    if (!input_node(node->op)) return node;
    size_t size = strlen(node->id);
    if (strncmp(commands, node->id, size) || commands[size] != ':' ||
        fd2_input_has_any_key(&screen->input)) {
        fprintf(stderr,"unexpected input node %s, pending %s\n",node->id,commands);
        return NULL;
    }
    commands += size+1;
    const char *p = commands;
    while (*commands && *commands != ' ') {
        if (send_key(*commands++)) return NULL;
    }
    if (p == commands) return NULL;
    if (commands[-1] == 'X') expected_port = FD2_FLOW_CANCEL;
    else if (!strcmp(node->op,"wait_key")) expected_port = FD2_FLOW_ACK;
    else if (!strcmp(node->op,"confirm")) expected_port = *p == 'R' ? FD2_FLOW_NO : FD2_FLOW_YES;
    else expected_port = FD2_FLOW_SLOT;
    if (*commands) ++commands;
    return node;
}

static int on_edge(const fd2_static_flow *flow, const fd2_static_flow_node *node, unsigned port) {
    int next = fd2_static_flow_edge(flow, node, port);
    const fd2_static_flow_node *dest = fd2_static_flow_at(flow, next);
    if (!dest) return -1;
    if (!strcmp(node->op,"growth_select") && check_gain(node)) return -1;
    printf("edge %s %s %u %s\n", flow->id, node->id, port, dest->id);
    if (input_node(node->op) && (port != expected_port || fd2_input_has_any_key(&screen->input))) {
        fprintf(stderr,"wrong choice at %s, expected %u\n",node->id,expected_port);
        return -1;
    }
    return next;
}

/* 准备页使用测试时钟，另编译的演出入口使用 SDL 时间。两者不能共用同一
 * 绝对时间起点。按独立离线片段核对演出返回值，不用它测连续帧间隔。 */
static int visual_step(fd2_prepare_promotion *scope, fd2_prepare_promotion_phase phase, unsigned value) {
    if (fd2_bios_clock_error() < 0) return -1;
    fd2_bios_clock_reset(0,0);
    int result = fd2_prepare_promotion_step(scope,phase,value);
    if (fd2_bios_clock_error() < 0) return -1;
    fd2_bios_clock_reset(0,0);
    return result;
}

#define fd2_prepare_promotion_step visual_step
#define fd2_static_flow_at at_node
#define fd2_static_flow_edge on_edge
#define main prepare_play_main
#include "field_prepare_play_test.c"
#undef main
#undef fd2_prepare_promotion_step
#undef fd2_static_flow_edge
#undef fd2_static_flow_at

static void page_key(unsigned offset) {
    /* 成员详情开页 12 帧后清键，存档选择器第 6 帧完成。 */
    pulse(frame_number+offset,SDL_SCANCODE_ESCAPE);
}

enum { EMPTY_BAG=1, FULL_BAG=2, DEAD=4, BROKE=8, ELIGIBLE=16, SOLO=32, UNSUITABLE=64,
       UNIT1=128, UNIT4=256, KAYLAS=512, ORIGINAL_PROMOTION=1024 };
enum { KEEP, REVIVE, PROMOTE, SELL, GIVE, EQUIP, BUY, BUY_EQUIP, ORDER };
typedef struct {
    const char *name;
    int selector;
    const char *keys;
    int fixture, effect, stage, reserve;
} scenario;

#define PICK_5 "select.pick:Z select.pick:Z select.pick:Z select.pick:Z select.pick:Z "
#define PICK_15 PICK_5 PICK_5 PICK_5
#define PICK_TEAM "town.confirm:Z " PICK_15

/* R 向右，Z 确认，X 取消。在一个来回内连查多处拒绝及重试。 */
static const scenario cases[] = {
    {"buy",1,.keys="menu.pick:Z buy.pick:Z buy.confirm:RZ buy.pick:Z buy.confirm:X "
             "buy.pick:Z buy.confirm:Z buy.member:X buy.pick:X menu.pick:X"},
    {"poor",3,.keys="menu.pick:Z buy.pick:Z buy.confirm:Z buy.none.ack:X "
              "buy.pick:Z buy.confirm:Z buy.none.ack:Z buy.pick:X menu.pick:X", .fixture=BROKE},
    {"sell",1,.keys="menu.pick:RZ sell.member:Z sell.item:Z sell.confirm:RZ "
              "sell.member:Z sell.item:Z sell.confirm:X sell.member:Z sell.item:X sell.member:X menu.pick:X"},
    {"equip",1,.keys="menu.pick:RRZ equip.member:Z equip.item:X equip.member:X menu.pick:X"},
    {"give",1,.keys="menu.pick:RRRZ give.ack:X give.member:Z give.item:X "
              "give.ack:Z give.member:Z give.item:Z give.receiver.ack:Z give.receiver:X "
              "give.ack:Z give.member:X menu.pick:X"},
    {"detail",4,.keys="menu.pick:Z church.detail.pick:X menu.pick:X"},
    {"revive",4,.keys="menu.pick:RRZ revive.none.ack:Z menu.pick:X"},
    {"promote",4,.keys="menu.pick:RRRZ promote.none.ack:X menu.pick:X"},
    {"town-no",2,.keys="town.confirm:RZ"},
    {"town-cancel",2,.keys="town.confirm:X"},
    {"pick-cancel",2,.keys="town.confirm:Z select.pick:X", .stage=3},
    {"deploy-no",2,.keys=PICK_TEAM "deploy.confirm:RZ", .effect=ORDER, .stage=3},
    {"deploy-cancel",2,.keys=PICK_TEAM "deploy.confirm:X", .effect=ORDER, .stage=3},
    {"require-18",2,.keys=PICK_TEAM "required.failure.ack:Z", .effect=ORDER, .stage=16, .reserve=18},
    {"require-9",2,.keys=PICK_TEAM "required.failure.ack:X", .effect=ORDER, .stage=17, .reserve=9},
    {"require-16",2,.keys=PICK_TEAM "required.failure.ack:Z", .effect=ORDER, .stage=18, .reserve=16},
    {"require-21",2,.keys=PICK_TEAM "required.failure.ack:X", .effect=ORDER, .stage=20, .reserve=21},
    {"require-24",2,.keys=PICK_TEAM "required.failure.ack:Z", .effect=ORDER, .stage=21, .reserve=24},
    {"require-first",2,.keys=PICK_TEAM "required.failure.ack:X", .effect=ORDER, .stage=25, .reserve=9},
    {"require-second",2,.keys=PICK_TEAM "required.failure.ack:Z", .effect=ORDER, .stage=25, .reserve=29},
    {"notown",2,.keys="notown.confirm:Z select.pick:X " PICK_15 "deploy.confirm:Z", .effect=ORDER, .stage=23},
    {"buy-incompatible",1,.keys="menu.pick:Z buy.pick:DRZ buy.none.ack:Z buy.pick:X menu.pick:X", .fixture=SOLO},
    {"detail-open",4,.keys="menu.pick:Z church.detail.pick:Z church.detail.pick:X menu.pick:X"},
    {"promote-33",4,.keys="menu.pick:RRRZ promote.ack:Z promote.member:Z promote.confirm:Z "
                    "promote.none.ack:Z menu.pick:X", .fixture=ELIGIBLE | UNIT1, .effect=PROMOTE},
    {"promote-36",4,.keys="menu.pick:RRRZ promote.ack:Z promote.member:Z promote.confirm:Z "
                    "promote.movement.ack:X promote.none.ack:Z menu.pick:X", .fixture=ELIGIBLE | UNIT4, .effect=PROMOTE},
    {"equip-incompatible",1,.keys="menu.pick:RRZ equip.member:Z equip.item:Z equip.item:X "
                            "equip.member:X menu.pick:X", .fixture=EMPTY_BAG | UNSUITABLE},
    {"sell-empty",1,.keys="menu.pick:RZ sell.member:Z sell.ack:Z sell.member:Z sell.ack:X "
                    "sell.member:X menu.pick:X", .fixture=EMPTY_BAG},
    {"equip-empty",1,.keys="menu.pick:RRZ equip.member:Z equip.item:Z equip.member:X menu.pick:X", .fixture=EMPTY_BAG},
    {"give-empty",4,.keys="menu.pick:RZ give.ack:X give.member:Z give.retry.ack:X "
                    "give.ack:Z give.member:X menu.pick:X", .fixture=EMPTY_BAG},
    {"give-full",1,.keys="menu.pick:RRRZ give.ack:Z give.member:Z give.item:Z give.receiver.ack:X "
                   "give.receiver:Z give.retry.ack:Z give.ack:Z give.member:X menu.pick:X", .fixture=FULL_BAG},
    {"buy-full",3,.keys="menu.pick:Z buy.pick:Z buy.confirm:Z buy.member:Z buy.none.ack:Z "
                  "buy.pick:X menu.pick:X", .fixture=FULL_BAG},
    {"revive-poor",4,.keys="menu.pick:RRZ revive.ack:X revive.member:Z revive.confirm:RZ "
                     "revive.ack:Z revive.member:Z revive.confirm:X "
                     "revive.ack:Z revive.member:Z revive.confirm:Z revive.poor.ack:Z "
                     "revive.ack:Z revive.member:Z revive.confirm:Z revive.poor.ack:X "
                     "revive.ack:Z revive.member:X menu.pick:X", .fixture=DEAD | BROKE},
    {"revive-pay",4,.keys="menu.pick:RRZ revive.ack:Z revive.member:Z revive.confirm:Z "
                    "revive.none.ack:X menu.pick:X", .fixture=DEAD, .effect=REVIVE},
    {"promote-skip",4,.keys="menu.pick:RRRZ promote.ack:X promote.member:Z promote.confirm:RZ "
                      "promote.ack:Z promote.member:Z promote.confirm:X "
                      "promote.ack:Z promote.member:X menu.pick:X", .fixture=ELIGIBLE},
    {"promote-apply",4,.keys="menu.pick:RRRZ promote.ack:Z promote.member:Z promote.confirm:Z "
                       "promote.movement.ack:Z promote.none.ack:Z menu.pick:X", .fixture=ELIGIBLE, .effect=PROMOTE},
    {"sell-apply",1,.keys="menu.pick:RZ sell.member:Z sell.item:Z sell.confirm:Z sell.member:X menu.pick:X",
                   .effect=SELL},
    {"equip-apply",1,.keys="menu.pick:RRZ equip.member:Z equip.item:Z equip.item:X equip.member:X menu.pick:X",
                    .effect=EQUIP},
    {"give-apply",1,.keys="menu.pick:RRRZ give.ack:X give.member:Z give.item:Z give.receiver.ack:Z "
                    "give.receiver:Z give.ack:Z give.member:X menu.pick:X", .effect=GIVE},
    {"buy-drug",3,.keys="menu.pick:Z buy.pick:Z buy.confirm:Z buy.member:Z buy.pick:X menu.pick:X",
                 .effect=BUY},
    {"buy-equip",1,.keys="menu.pick:Z buy.pick:Z buy.confirm:Z buy.member:Z buy.equip.confirm:Z "
                   "buy.pick:X menu.pick:X", .effect=BUY_EQUIP},
    {"buy-plain",1,.keys="menu.pick:Z buy.pick:Z buy.confirm:Z buy.member:Z buy.equip.confirm:RZ "
                   "buy.pick:X menu.pick:X", .effect=BUY},
    {"buy-back",1,.keys="menu.pick:Z buy.pick:Z buy.confirm:Z buy.member:Z buy.equip.confirm:X "
                  "buy.pick:X menu.pick:X", .effect=BUY},
};

static int fixture(fd2_save_manual_state *state, int flags) {
    fd2_field_unit unit;
    CHECK(!prepare_domain_read(state,0,&unit));
    if (flags & EMPTY_BAG) {
        while (fd2_field_unit_inventory_count(&unit))
            CHECK(!fd2_field_prepare_item_remove(&unit,0));
    }
    if (flags & FULL_BAG) {
        while (fd2_field_unit_inventory_count(&unit) < 8)
            CHECK(fd2_field_prepare_item_append(&unit,0) == 1);
    }
    if (flags & DEAD) { unit.flags = 0x85; unit.hp = 0; }
    if (flags & SOLO) state->unit_count = 1;
    if (flags & UNSUITABLE) CHECK(fd2_field_prepare_item_append(&unit,32) == 1);
    if (flags & BROKE) state->gold_or_flags = 0;
    if (flags & UNIT1) { unit.unit_id = 1; unit.movement_profile = 2; }
    if (flags & UNIT4) CHECK(!prepare_domain_read(state,2,&unit) && unit.unit_id == 4);
    if (flags & KAYLAS) {
        unit.unit_id = unit.text_id = 16;
        unit.movement_profile = 15;
        unit.level = 19;
        unit.experience = 78;
    }
    if (flags & ELIGIBLE) unit.level = 20;
    prepare_domain_write(state,0,&unit);
    return 0;
}

/* 各路线在实际菜单中提交。用独立的操作顺序复算预期记录，其余字节必须不变。 */
static int expected_state(fd2_save_manual_state *before, const scenario *test) {
    fd2_field_unit unit;
    uint32_t price;
    uint8_t first;
    CHECK(!prepare_domain_read(before,0,&unit));
    switch (test->effect) {
    case KEEP:
    case ORDER: return 0;
    case REVIVE:
        CHECK(unit.level == 1 && unit.movement_profile == 1);
        unit.flags = 0;
        unit.hp = unit.hp_max;
        /* 原版 0x52397 起的 WORD 表，职业 1 取 0x52399。 */
        before->gold_or_flags -= 100;
        break;
    case PROMOTE: {
        CHECK(gain_count == 5);
        switch (unit.unit_id) {
        case 0: unit.movement_profile = 9; ++unit.movement_points; break;
        case 1: case 16: unit.movement_profile = 10; break;
        case 4: unit.movement_profile = 11; ++unit.movement_points; break;
        default: return -1;
        }
        unit.unit_id += 32;
        static const unsigned offsets[] = {0x37,0x39,0x3e,0x42,0x46};
        for (unsigned i=0; i<5; ++i) {
            uint8_t *p = (uint8_t *)&unit + offsets[i];
            unsigned updated = p[0] + 256u*p[1] + gain_values[i];
            p[0] = (uint8_t)updated;
            p[1] = (uint8_t)(updated>>8);
        }
        CHECK(!fd2_field_prepare_item_recompute(&unit));
        unit.level = 1;
        unit.experience = 0;
        unit.hp = unit.hp_max;
        unit.mp = unit.mp_max;
        break;
    }
    case SELL:
    case GIVE:
        CHECK(!fd2_field_prepare_item_selected_id(&unit,0,&first));
        CHECK(!fd2_field_prepare_item_remove(&unit,0));
        if (test->effect == SELL) {
            CHECK(!fd2_field_prepare_item_sell_price(first,&price));
            before->gold_or_flags += price;
        } else CHECK(fd2_field_prepare_item_append(&unit,first) == 1);
        CHECK(!fd2_field_prepare_item_recompute(&unit));
        break;
    case EQUIP:
        CHECK(!fd2_field_prepare_item_equip(&unit,0));
        CHECK(!fd2_field_prepare_item_recompute(&unit));
        break;
    case BUY:
    case BUY_EQUIP: {
        const uint8_t *row = fd2_field_stage_prepare_record_get(before->stage_id);
        CHECK(row);
        uint8_t id = row[test->selector == 1 ? 3 : 15];
        const uint8_t *item = fd2_field_item_record_get(id);
        CHECK(item);
        before->gold_or_flags -= fd2_field_item_purchase_price(item);
        CHECK(fd2_field_prepare_item_append(&unit,id) == 1);
        if (test->effect == BUY_EQUIP) {
            CHECK(!fd2_field_prepare_item_equip(&unit,fd2_field_unit_inventory_count(&unit)-1));
            CHECK(!fd2_field_prepare_item_recompute(&unit));
        }
        break;
    }
    default: return -1;
    }
    prepare_domain_write(before,0,&unit);
    return 0;
}

/* 队长和前十五名同伴恰好占满。要求落选的成员始终放在第十七槽。
 * 选择顺序和原名册相同，即使重排已提交，拒绝后也须逐字节相同。 */
static int deploy_roster(fd2_save_manual_state *state, const scenario *test) {
    fd2_field_unit unit;
    CHECK(!prepare_domain_read(state,1,&unit));
    state->stage_id = (uint8_t)test->stage;
    state->unit_count = 17;
    for (int i = 1; i < 17; ++i) {
        unit.text_id = (uint8_t)(i == test->reserve ? 17 : i);
        if (i == 16 && test->reserve) unit.text_id = (uint8_t)test->reserve;
        prepare_domain_write(state,i,&unit);
    }
    return 0;
}

static int run_case(const scenario *test, fd2_archive *other, fd2_field_prepare_assets *assets) {
    static fd2_field_play_context context;
    memset(&context,0,sizeof(context));
    context.initialized = context.has_preparation = 1;
    CHECK(initial_state(&context.preparation) == 0);
    CHECK(fixture(&context.preparation,test->fixture) == 0);
    if (test->stage) CHECK(!deploy_roster(&context.preparation,test));
    fd2_save_manual_state before = context.preparation;
    fd2_field_rng_seed(&context.rng,0x4321);
    int town = test->selector == 2;
    int notown = prepare_is_notown(before.stage_id);
    controls(screen);
    service_exact_time = 1;
    CHECK(!prepare_town(assets,other,before.stage_id));
    CHECK(fd2_field_prepare_assets_bind_roster(assets,&before) == 0);
    if (!notown) CHECK(fd2_field_prepare_draw_town(screen,assets,&before,test->selector,0) == 0);
    const char *path = getenv("FD2SDL_SAVE_PATH");
    CHECK(!notown || (path && *path));
    prepare_ui ui = {screen,other,assets,&context,NULL,path,-1,0,-1,.service={0}};
    commands = test->keys;
    actions = steps = gain_count = 0;
    current = &context;
    printf("start %s %d %u\n",test->name,test->selector,(unsigned)before.unit_count);
    int result = prepare_service_execute(&ui,town ? "deployment":"services",
                                         notown ? "notown.mode" : NULL,test->selector);
    CHECK(result == notown && !state_save_calls && !*commands && !ui.service.host_quit &&
          !!ui.service.irreversible == (test->effect != KEEP));
    CHECK(!ui.service.page && !ui.service.page_background && !ui.service.town_background &&
          !ui.service.active_portraits && !ui.service.promotion_visual);
    CHECK(!expected_state(&before,test));
    if (memcmp(&context.preparation,&before,sizeof(before))) {
        const uint8_t *want = (const uint8_t *)&before, *got = (const uint8_t *)&context.preparation;
        for (size_t j = 0; j < sizeof(before); j++) if (want[j] != got[j])
            fprintf(stderr,"state byte %zu expected %u got %u\n",j,(unsigned)want[j],(unsigned)got[j]);
    }
    CHECK(!memcmp(&context.preparation,&before,sizeof(before)));
    if (test->fixture & KAYLAS) {
        char tmp[FD2_TEST_PATH_MAX];
        fd2_save_manual_state restored = {0};
        CHECK(fd2_test_temp_path(tmp) == 0 && remove(tmp) == 0);
        int saved = fd2_save_manual_state_save(tmp,0,&context.preparation);
        int loaded = saved ? -1 : fd2_save_manual_state_load(tmp,0,&restored);
        int removed = remove(tmp);
        CHECK(!saved && !loaded && !removed && !memcmp(&restored,&before,sizeof(before)));
    }
    printf("done %s %u %u\n",test->name,actions,steps);
    return 0;
}

/* 另用 --kaylas 跑规则对照。默认的分支记录不能混入关闭修正的结果。 */
static int kaylas_cases(fd2_archive *other, fd2_field_prepare_assets *assets) {
    static const scenario probes[] = {
        {"kaylas-default-19",4,.keys="menu.pick:RRRZ promote.none.ack:X menu.pick:X",.fixture=KAYLAS},
        {"kaylas-default-20",4,.keys="menu.pick:RRRZ promote.none.ack:X menu.pick:X",.fixture=KAYLAS|ELIGIBLE},
        {"kaylas-original-19",4,.keys="menu.pick:RRRZ promote.none.ack:X menu.pick:X",
                .fixture=KAYLAS|ORIGINAL_PROMOTION},
        {"kaylas-original-cancel",4,.keys="menu.pick:RRRZ promote.ack:Z promote.member:Z promote.confirm:RZ "
                "promote.ack:Z promote.member:Z promote.confirm:X promote.ack:Z promote.member:X menu.pick:X",
                .fixture=KAYLAS|ELIGIBLE|ORIGINAL_PROMOTION},
        {"kaylas-original-apply",4,.keys="menu.pick:RRRZ promote.ack:Z promote.member:Z promote.confirm:Z "
                "promote.none.ack:Z menu.pick:X",.fixture=KAYLAS|ELIGIBLE|ORIGINAL_PROMOTION,.effect=PROMOTE}
    };
    size_t count = 0;
    const fd2_setting *items = fd2_settings_table(&count), *rule = NULL;
    for (size_t i=0; i<count; ++i)
        if (!strcmp(items[i].key,"fix_kaylas_promotion")) rule = items+i;
    CHECK(rule && fd2_get_settings()->fix_kaylas_promotion);
    for (size_t i=0; i<sizeof(probes)/sizeof(probes[0]); ++i) {
        int fixed = !(probes[i].fixture & ORIGINAL_PROMOTION);
        CHECK(fd2_setting_set(rule,fixed ? "on" : "off") && fd2_get_settings()->fix_kaylas_promotion == fixed);
        printf("case %s\n",probes[i].name);
        CHECK(!run_case(&probes[i],other,assets));
    }
    return 0;
}

int main(int argc,char **argv) {
    if (argc > 2) return 2;
    fd2_archive other = {0};
    fd2_field_prepare_assets *assets = calloc(1,sizeof(*assets));
    screen = calloc(1,sizeof(*screen));
    CHECK(assets && screen);
    screen->field_page = fd2_field_page_create();
    CHECK(screen->field_page && !fd2_archive_open(&other,"original_game/FDOTHER.DAT"));
    CHECK(!fd2_field_prepare_assets_open(assets,&other));
    int failed = 0, count = 0;
    if (argc == 2 && !strcmp(argv[1],"--kaylas")) {
        count = 1;
        failed = kaylas_cases(&other,assets);
        fd2_settings_defaults();
    } else for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
        if (argc == 2 && strcmp(argv[1],cases[i].name)) continue;
        ++count;
        if (run_case(&cases[i],&other,assets)) {
            fprintf(stderr,"failed %s, pending %s\n",cases[i].name,commands ? commands : "");
            ++failed;
        }
    }
    fd2_field_prepare_assets_close(assets);
    fd2_archive_close(&other);
    fd2_field_page_destroy(screen->field_page);
    free(screen);
    free(assets);
    return !count || failed || fflush(stdout) || ferror(stdout);
}
