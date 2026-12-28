/* 从同一桌面入口验证渲染重置、地形时序和菜单操作。 */
#include <SDL3/SDL.h>
#include <stdio.h>
#include "fdps/calendar.h"
#include "fdps/field_rng.h"

/* 只替换测试进程里的时钟来源。输入是原版 sub_30790 的累计中断次数，
 * 从初值 1 开始按原递推取数，调用次数、顺序和取数结果都由移植版决定。 */
static FILE *battle_ticks;
static unsigned battle_tick;
unsigned fdps_replay_random(uint32_t *state) {
    if (!battle_ticks) return fdps_field_random(state);
    unsigned tick;
    if (fscanf(battle_ticks, "%u", &tick) != 1 || tick < battle_tick) {
        puts("unexpected roll");
        return fdps_field_random(state);
    }
    fdps_field_random_advance(state, tick - battle_tick);
    battle_tick = tick;
    const unsigned value = fdps_field_random(state);
    printf("roll %u %u\n", tick, (unsigned)*state);
    return value;
}

#define fdps_field_random(state) fdps_replay_random(state)
#include "fdps/session.c"
#define fdps_field_random_advance(state, ticks) do { if (!battle_ticks) fdps_field_random_advance(state, ticks); } while (0)

/* 演示按虚拟时钟推进。其他重放仍使用真实 SDL 时钟。 */
static Uint64 demo_now;
static void wait_for_frame(Uint64 delay) {
    if (demo_now) demo_now += delay;
    else SDL_DelayPrecise(delay);
}
#define SDL_GetTicksNS() (demo_now ? demo_now : SDL_GetTicksNS())
#define SDL_GetTicks() (demo_now ? SDL_NS_TO_MS(demo_now) : SDL_GetTicks())
#define SDL_DelayPrecise(delay) wait_for_frame(delay)
/* sub_241E0 @0x241e0 把 DOS 的日历写入手工槽。仅存档对照使用采到的本地时间。 */
static SDL_DateTime save_clock;
#define fdps_local_time(out) (save_clock.month ? (*(out) = save_clock, true) : fdps_local_time(out))
#include "fdps/launcher.c"
#undef fdps_local_time
#undef fdps_field_random_advance
#undef fdps_field_random
#include "replay.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FDPS %s:%d: %s (%s)\n", __func__, __LINE__, #expr, SDL_GetError()); \
    goto done; \
} } while (0)

static int check_popup_edges(void) {
    static original_field field;
    /* sub_1F7D0 @0x1f840 与其他浮字共用 13 列和上下各多一行的可见范围。 */
    field.frame.camera_x = 6 * FDPS_TILE_PREVIEW_SIDE;
    field.frame.camera_y = 9 * FDPS_TILE_PREVIEW_SIDE;
    for (uint8_t x = 4; x <= 20; ++x) {
        for (uint8_t y = 6; y <= 19; ++y) {
            const fdps_saved_cell cell = {x, y};
            CHECK(field_popup_visible(&field, cell) == (x >= 6 && x <= 18 && y >= 8 && y <= 17));
        }
    }
    field.frame.camera_x = field.frame.camera_y = 0;
    CHECK(field_popup_visible(&field, (fdps_saved_cell){0, 0}));
    return 0;
done:
    return 1;
}

static int check_strike_hp(void) {
    uint32_t random = 17;
    fdps_saved_unit unit = {0};
    const fdps_stat_strike strike = {.normal_base = 8};
    fdps_attack_hit hit = {0};
    /* sub_1C520 和 sub_19F80 对同一个 HP 字的扩展不同。伤害不足 9 时不取随机数。 */
    for (int brief = 0; brief < 2; ++brief) {
        fdps_save_set_unit_hp(&unit, 0xff00);
        hit.missed = true;
        apply_strike_damage(&random, &unit, &strike, brief != 0, &hit);
        CHECK(hit.remaining_hp == 0xff00 && fdps_save_unit_hp(&unit) == 0xff00);
        hit.missed = false;
        apply_strike_damage(&random, &unit, &strike, brief != 0, &hit);
        CHECK(hit.damage == 8 && hit.remaining_hp == (brief ? 0 : 0xfef8));
        CHECK(fdps_save_unit_hp(&unit) == hit.remaining_hp && random == 17);
        fdps_save_set_unit_hp(&unit, 9);
        apply_strike_damage(&random, &unit, &strike, brief != 0, &hit);
        CHECK(fdps_save_unit_hp(&unit) == 1 && hit.remaining_hp == 1);
    }
    return 0;
done:
    return 1;
}

static int check_defeat_actions(void) {
    static setup ui;
    static field_defeat defeat;
    ui.field.defeat = &defeat;
    ui.session.active.layers[0].width = ui.session.active.layers[0].height = 20;
    fdps_active_snapshot *map = &ui.session.active.snapshot;
    map->header.actor_count = 2;
    ui.session.field_event_defeat = true;
    /* 玩家攻击、直接结束回合、行军三种入口。阶段已经前进，不能用当前阶段反推入口。 */
    for (int origin = 0; origin < 3; ++origin) {
        map->actors[0].flags = FDPS_SAVED_UNIT_ACTED;
        map->actors[1].flags = FDPS_SAVED_UNIT_ABSENT | FDPS_SAVED_UNIT_ACTED;
        if (origin) {
            ui.field.round = SDL_calloc(1, sizeof(*ui.field.round));
            CHECK(ui.field.round);
            ui.field.round->step = FIELD_ENEMY_ACTIONS;
            ui.field.round->from_march = origin == 2;
        }
        CHECK(restore_field_after_defeat(&ui) && !ui.field.round && defeat.step == FIELD_LOSS_RESTORE);
        const unsigned active = origin == 2 ? 0 : FDPS_SAVED_UNIT_ACTED;
        CHECK(map->actors[0].flags == active && map->actors[1].flags == (active | FDPS_SAVED_UNIT_ABSENT));
    }
    return 0;
done:
    close_field_round(&ui.field);
    return 1;
}

static bool frame_checksum(setup *ui, SDL_Surface *surface, Uint32 *checksum) {
    fd_vga_core *view = &ui->opening->view;
    fd_vga_core_upload(view);
    const SDL_FRect duel = {0, 0, VGA_W / 2, VGA_H};
    if (fd_vga_core_output_error(view) || !SDL_RenderTexture(ui->renderer, ui->phase->texture, NULL, &duel))
        return false;
    fd_setup_text(ui->renderer, ui->font, VGA_W / 2 + 8, 32, 80, 1, ink, "FDPS");
    if (!SDL_RenderPresent(ui->renderer)) return false;
    *checksum = SDL_crc32(0, surface->pixels, (size_t)surface->pitch * surface->h);
    return true;
}

static int check_render_reset(void) {
    static setup ui;
    static scene_phase phase;
    static original_opening opening;
    fdps_settings settings;
    SDL_Surface *surface = NULL;
    Uint32 first, second, actual;
    int status = 1;

    CHECK(SDL_Init(SDL_INIT_VIDEO));
    ui.window = SDL_CreateWindow("FDPS render reset", VGA_W, VGA_H, SDL_WINDOW_HIDDEN);
    CHECK(ui.window);
    SDL_Event reset = {.render = {.type = SDL_EVENT_RENDER_DEVICE_RESET, .windowID = SDL_GetWindowID(ui.window)}};
    surface = SDL_CreateSurface(VGA_W, VGA_H, SDL_PIXELFORMAT_RGBA32);
    CHECK(surface && (ui.renderer = SDL_CreateSoftwareRenderer(surface)));
    CHECK(fdps_settings_read(&settings, ""));
    ui.settings = &settings;
    CHECK((ui.font = fd_setup_font(ui.renderer)));
    ui.opening = &opening;
    ui.phase = &phase;
    CHECK(fd_vga_core_init(&opening.view, ui.renderer, NULL, pixel_filter(&settings)) == 0);
    uint8_t palette[VGA_PALETTE_SIZE] = {0};
    palette[3] = palette[8] = 63;
    fd_vga_core_set_palette(&opening.view, palette);
    fd_vga_core_clear(&opening.view, 1);
    phase.colors[1][1] = phase.colors[1][3] = 255;
    SDL_memset(phase.pixels, 1, sizeof(phase.pixels));
    phase.texture = create_scene_texture(&ui, SDL_TEXTUREACCESS_STREAMING, VGA_W, VGA_H);
    CHECK(phase.texture && upload_indexed_texture(phase.texture, phase.pixels, phase.colors, VGA_W, VGA_H));

    CHECK(frame_checksum(&ui, surface, &first));
    CHECK(SDL_SetTextureAlphaMod(ui.font, 0) && SDL_SetTextureColorMod(phase.texture, 0, 0, 0) &&
          SDL_SetTextureColorMod(opening.view.texture, 0, 0, 0));
    CHECK(frame_checksum(&ui, surface, &actual) && actual != first);
    CHECK(handle_event(&ui, &reset) && !ui.done && frame_checksum(&ui, surface, &actual) && actual == first);
    fd_vga_core_clear(&opening.view, 2);
    CHECK(frame_checksum(&ui, surface, &second) && second != first);
    CHECK(handle_event(&ui, &reset) && !ui.done && frame_checksum(&ui, surface, &actual) && actual == second);
    status = 0;
done:
    fd_vga_core_close(&opening.view);
    SDL_DestroyTexture(phase.texture);
    SDL_DestroyTexture(ui.font);
    SDL_DestroyRenderer(ui.renderer);
    SDL_DestroySurface(surface);
    SDL_DestroyWindow(ui.window);
    SDL_Quit();
    return status;
}

/* 覆盖原版 CD 状态查询错过 DAC 回扫、跨游戏时钟和后帧沿用色带。 */
static int check_terrain_timing(void) {
    static setup ui;
    for (Uint64 sample = 1; sample < 75; ++sample)
        CHECK(scene_cd_poll_delay(&ui, sample * 2 * FIELD_TICK_NS) == 0);
    CHECK(ui.field.clock.cd_observed_count == 74);
    CHECK(scene_cd_poll_delay(&ui, (Uint64)149 * FIELD_TICK_NS) == 0 && ui.field.clock.cd_observed_count == 0);

    const Uint64 retrace_period = 800u * 449u * SDL_NS_PER_SECOND / 25175000u;
    const Uint64 first = 4 * retrace_period;
    const Uint64 next = first + retrace_period;
    const Uint64 ready = next + retrace_period;
    ui.field.clock = (fdps_game_clock){.last_tick_ns = first + SDL_MS_TO_NS(8) - FIELD_TICK_NS, .ticks = 2869,
        .retrace_origin_ns = first, .cd_observed_tick = 2868, .cd_observed_count = 74};
    ui.original_program.terrain[23] = (fdps_terrain_colors){.first = 240, .count = 11};
    ui.terrain_palette.clock = 2868;

    CHECK(prepare_world_copy(&ui, &ui.field.view, 23, true, first) < next);
    CHECK(ui.terrain_palette.clock == 2869 && ui.terrain_palette.phase == 1 && ui.field.clock.cd_observed_count == 0);

    ui.scene_track = 2;
    ui.field.clock.cd_observed_tick = 2868;
    ui.field.clock.cd_observed_count = 74;
    CHECK(scene_cd_poll_delay(&ui, ui.field.clock.last_tick_ns - 1) == 0 && ui.field.clock.cd_observed_count == 74);
    ui.terrain_palette = (fdps_terrain_clock){.clock = 2868};
    const Uint64 copy = prepare_world_copy(&ui, &ui.field.view, 23, true, first);
    CHECK(copy >= next && copy < ready && ui.field.clock.cd_observed_count == 0);
    CHECK(ui.terrain_palette.clock == 2870 && ui.terrain_palette.phase == 1);
    CHECK(prepare_world_copy(&ui, &ui.field.view, 23, true, ready) > ready);
    CHECK(ui.terrain_palette.clock == 2870 && ui.terrain_palette.phase == 1 && ui.field.clock.cd_observed_count == 1);
    CHECK(scene_cd_poll_delay(&ui, ready) == 0 && ui.field.clock.cd_observed_count == 1);

    ui.field.clock.cd_observed_tick = 2868;
    ui.field.clock.cd_observed_count = 74;
    const Uint64 tick_boundary = first + SDL_MS_TO_NS(8);
    CHECK(scene_cd_poll_delay(&ui, tick_boundary - SDL_US_TO_NS(20)) != 0);
    CHECK(scene_cd_poll_delay(&ui, tick_boundary) == 0 && ui.field.clock.cd_observed_count == 0);

    /* 首战读档实测：底图在 87 刻，186 刻进入光标循环，187 刻换色。 */
    const Uint64 fade_end = (Uint64)186 * FIELD_TICK_NS;
    ui.field.clock = (fdps_game_clock){.cd_observed_tick = 87, .cd_observed_count = 1};
    schedule_resume_cursor(&ui, fade_end);
    CHECK(ui.field.cursor_draw_ns == fade_end + SDL_US_TO_NS(4567u));
    CHECK(ui.field.clock.cd_observed_tick == 186 && ui.field.clock.cd_observed_count == 2);
    CHECK(scene_cd_poll_delay(&ui, ui.field.cursor_draw_ns) == 0 && ui.field.clock.cd_observed_count == 2);
    CHECK(scene_cd_poll_delay(&ui, fade_end + FIELD_TICK_NS) == 0 && ui.field.clock.cd_observed_count == 3);
    ui.field.clock = (fdps_game_clock){.cd_observed_tick = 87, .cd_observed_count = 74};
    schedule_resume_cursor(&ui, fade_end);
    CHECK(ui.field.cursor_draw_ns == fade_end + SDL_US_TO_NS(4567u + 43u));
    CHECK(ui.field.clock.cd_observed_count == 0);
    return 0;
done:
    return 1;
}

/* 第 6 关同一图标的四名单位共用槽 4。sub_23E20 @0x240e2 只更新已载入的单位。 */
static int check_reload_icons(void) {
    static fdps_resume_state scene;
    static const uint8_t slots[] = {0, 1, 2, 3, 4, 4, 4, 4, 5};
    SDL_memset(&scene.snapshot, 0xa5, sizeof(scene.snapshot));
    scene.snapshot.header.actor_count = SDL_arraysize(slots);
    SDL_memcpy(scene.icons.actor_slots, slots, sizeof(slots));
    fdps_active_snapshot expected = scene.snapshot;
    for (unsigned i = 0; i < SDL_arraysize(slots); ++i) expected.actors[i].cache_slot = slots[i];
    restore_actor_slots(&scene);
    CHECK(!SDL_memcmp(&scene.snapshot, &expected, sizeof(expected)));
    return 0;
done:
    return 1;
}

/* 取自第 18、23 关原版的决斗邀请，按 sub_2D7C0 调用前后的镜头和光标核对。 */
static int check_story_focus(void) {
    static setup ui;
    static const struct {
        fdps_saved_cell from, opponent;
        int x, y, end_x;
    } cases[] = {{{11, 7}, {13, 24}, 144, 24, 144}, {{29, 15}, {15, 23}, 480, 216, 336}};
    ui.session.active.layers[0].width = 33;
    ui.session.active.layers[0].height = 25;
    for (unsigned i = 0; i < SDL_arraysize(cases); ++i) {
        ui.session.active.snapshot.header.cursor = cases[i].from;
        ui.field.frame = (fdps_field_view){.mode = FDPS_FIELD_FREE, .camera_x = cases[i].x, .camera_y = cases[i].y};
        fdps_opening_motion motion = fdps_opening_focus_path(field_story_view(&ui), cases[i].opponent);
        CHECK(motion.start_x == cases[i].from.x * 24 && motion.start_y == cases[i].from.y * 24);
        while (fdps_opening_motion_next(&motion, false)) {}
        CHECK(motion.view.camera_x == cases[i].end_x && motion.view.camera_y == 408);
        CHECK(motion.view.cursor_x == cases[i].opponent.x * 24 && motion.view.cursor_y == cases[i].opponent.y * 24);
        ui.field.frame.mode = FDPS_FIELD_PHASE_CURSOR;
        ui.field.frame.cursor_x = 266;
        ui.field.frame.cursor_y = 192;
        const fdps_opening_view phase = field_story_view(&ui);
        CHECK(phase.cursor_x == 266 && phase.cursor_y == 192);
    }
    return 0;
done:
    return 1;
}

/* 战场和商店都用原槽号。酒馆存档不可读时保留名册和命令选择。 */
static int check_inventory_menu(void) {
    CHECK(fdps_gauge_width(900, UINT16_MAX, 125) == 0);
    CHECK(fdps_gauge_width(1, 0, 117) == 0);
    CHECK(fdps_gauge_width(UINT16_MAX, 900, FDPS_SHORT_BAR_FILL) == 0);
    CHECK(fdps_gauge_width(1, INT16_MAX, 125) == 1);
    CHECK(fdps_gauge_width(50, 100, 117) == 59);
    CHECK(fdps_gauge_width(101, 100, FDPS_SHORT_BAR_FILL) == FDPS_SHORT_BAR_FILL);
    fdps_saved_unit unit = {0};
    for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i) unit.items[i].flags = FDPS_SAVED_ITEM_EMPTY;
    CHECK(inventory_slot(&unit, 0, SDL_SCANCODE_UNKNOWN) == FDPS_SAVED_ITEM_SLOTS);
    unit.items[2].flags = 0;
    CHECK(inventory_slot(&unit, 0, SDL_SCANCODE_UNKNOWN) == 2);
    CHECK(inventory_slot(&unit, 2, SDL_SCANCODE_DOWN) == 2);
    unit.items[7].flags = FDPS_SAVED_ITEM_EQUIPPED;
    CHECK(inventory_slot(&unit, 2, SDL_SCANCODE_UP) == 7);
    CHECK(inventory_slot(&unit, 2, SDL_SCANCODE_DOWN) == 7);
    CHECK(inventory_slot(&unit, 7, SDL_SCANCODE_DOWN) == 2);

    static setup ui;
    static original_village village;
    /* sub_27C20 @0x280fa 取消选格才恢复普通光标。直接退出列表保留进入时的状态。 */
    ui.field.frame.walking = &unit;
    for (unsigned cursor = 0; cursor < 2; ++cursor) {
        ui.field.frame.mode = FDPS_FIELD_SPELL_LIST;
        ui.field.frame.menu_cursor = cursor != 0;
        start_field_menu(&ui, FDPS_FIELD_UNIT_MENU);
        CHECK(ui.field.frame.mode == FDPS_FIELD_UNIT_MENU && ui.field.frame.menu_cursor == (cursor != 0));
    }
    ui.field.frame.mode = FDPS_FIELD_SELECT_LANDING;
    start_field_menu(&ui, FDPS_FIELD_UNIT_MENU);
    CHECK(!ui.field.frame.menu_cursor);
    ui.village = &village;
    village.shop = true;
    village.party.header.roster_count = 1;
    village.party.roster[0] = unit;
    const fdps_active_snapshot before = village.party;
    for (unsigned choice = 1; choice <= 2; ++choice) {
        village.shop_option = choice;
        village.returning = false;
        CHECK(start_village_service(&ui, choice == 1 ? "tavern.1" : "tavern.2"));
        CHECK(village.phase == VILLAGE_PANEL_CLOSE);
        CHECK(advance_village_service(&ui, FD2_FLOW_NEXT) && village.phase == VILLAGE_PANEL_OPEN);
        CHECK(advance_village_service(&ui, FD2_FLOW_NEXT) && village.phase == VILLAGE_READY);
        CHECK(!village.service && village.returning && village.shop_option == choice && !village.slot_background);
        CHECK(!SDL_memcmp(&village.party, &before, sizeof(before)));
    }
    return 0;
done:
    return 1;
}

/* sub_2A2B0 @0x2a2b0 的标题读键和绘制，跳过影片，不打开实体手柄。 */
static int replay_title(int argc, char **argv) {
    static setup ui;
    const bool leave = !SDL_strcmp(argv[2], "title-exit");
    if (leave) demo_now = SDL_NS_PER_SECOND;
    title_loop loop = {0};
    fdps_settings settings;
    int status = 1;
    ui.renderer = replay_open(argc - 3, argv + 3);
    CHECK(ui.renderer && SDL_getenv("FDPSSDL_SAVE_PATH"));
    CHECK(fdps_settings_read(&settings, ""));
    ui.settings = &settings;
    ui.input.settings = &settings;
    CHECK(fdps_disc_init(&ui.disc, argv[1], NULL, NULL) == 0);
    CHECK((ui.title = load_original_title(&ui, &loop)));
    enter_original_title(&ui);
    printf("title saved %d\n", (int)ui.title->saved);
    while (!ui.done) {
        CHECK(!ui.title->fading && draw_original_title(ui.title));
        CHECK(replay_frame(SDL_GetTicksNS(), "title/%u", loop.selected));
        SDL_Event event;
        while (SDL_PollEvent(&event)) dispatch_input(&ui, &event, true);
        if (leave && ui.title->fading) {
            CHECK(loop.selected == TITLE_EXIT && !ui.title->timed_out);
            demo_now += SDL_MS_TO_NS(GAME_TICK_MS * TITLE_FADE_FRAMES);
            CHECK(poll_original_title(&ui));
            demo_now += SDL_MS_TO_NS(GAME_TICK_MS);
            CHECK(poll_original_title(&ui) && ui.done && replay_game_exited());
        }
    }
    CHECK(ui.result == DESKTOP_CLOSED);
    status = 0;
done:
    close_original_title(ui.title);
    fdps_disc_close(&ui.disc);
    return replay_close() ? status : 1;
}

/* 用已完成关卡交接的队伍单独验证 sub_39E70。输出仅供临时目录内的比较器读取。 */
static int compare_scene(const char *install, const char *save) {
    static setup ui;
    static original_opening opening;
    static uint8_t pixels[VGA_W * VGA_H];
    fdps_opening_scene *scene = NULL;
    fdps_active_snapshot *party = &ui.session.active.snapshot;
    int status = 1;
    CHECK(fdps_disc_init(&ui.disc, install, NULL, NULL) == 0);
    CHECK((scene = fdps_opening_scene_create(&ui.disc)));
    if (save) {
        uint16_t costs[FDPS_SAVE_ROSTER_CAPACITY] = {0};
        CHECK(fdps_save_load_active(save, party));
        CHECK(fdps_session_village_revive(party, costs));
        CHECK(SDL_SaveFile("roster.bin", party->roster, party->header.roster_count * sizeof(fdps_saved_unit)));
        printf("gold %u\n", (unsigned)fdps_session_village_funds(party));
        for (unsigned i = 0; i < party->header.roster_count; ++i)
            if (costs[i]) printf("cost %u %u\n", i, (unsigned)costs[i]);
        for (unsigned i = 0; i < 3; ++i) {
            char path[16];
            SDL_snprintf(path, sizeof(path), "%u.idx", i);
            CHECK(fdps_opening_scene_draw_revival(scene, party, costs, 4 * i, pixels));
            CHECK(SDL_SaveFile(path, pixels, sizeof(pixels)));
        }
    } else {
        ui.opening = &opening;
        CHECK(open_cue_clip(&ui, true, 0));
        CHECK(fdps_opening_scene_chapter(scene, &opening.saf, 0, pixels));
        CHECK(SDL_SaveFile("0.idx", pixels, sizeof(pixels)));
        CHECK(SDL_SaveFile("chapter.pal", opening.chapter_palette, sizeof(opening.chapter_palette)));
    }
    status = 0;
done:
    SDL_free(opening.clip);
    fdps_opening_scene_close(scene);
    fdps_disc_close(&ui.disc);
    return status;
}

/* 与活动读档一样从安装包重建图层、属性和图标槽。此处只验证读档后的战场，不处理光盘切换。 */
static bool open_replay_field(setup *ui) {
    fdps_active_snapshot initial;
    fdps_resume_state *scene = &ui->session.active;
    if (!fdps_save_load_active(SDL_getenv("FDPSSDL_SAVE_PATH"), &initial) ||
        !fdps_resume_load_icon_map(&ui->disc, initial.header.stage, initial.terrain_state, scene)) return false;
    scene->snapshot = initial;
    if (!fdps_resume_refresh_actor_icons(scene, &ui->disc) ||
        !initialize_original_field(ui, scene, false)) return false;
    restore_actor_slots(scene);
    ui->page = DESKTOP_SCENE;
    return original_field_active(ui) && draw(ui, SDL_GetTicks());
}

static bool replay_tick(setup *ui, SDL_Scancode pressed) {
    bool redraw = false;
    if (pressed != SDL_SCANCODE_UNKNOWN) {
        SDL_Event event = {.key = {.type = SDL_EVENT_KEY_DOWN, .down = true, .scancode = pressed}};
        redraw = handle_event(ui, &event);
        event.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        redraw |= handle_event(ui, &event);
    }
    const Uint64 now = SDL_GetTicks();
    if (ui->disc_prompt) {
        resume_field_frame_waits(&ui->field, SDL_GetTicksNS());
        if (ui->disc_prompt->step != DISC_PROMPT_WAIT && now >= ui->field.next_motion) {
            if (!advance_disc_prompt(ui, now)) return false;
            redraw = true;
        }
    } else if (ui->phase) {
        redraw |= poll_scene_phase(ui);
    } else if (ui->village) {
        if (now >= ui->village->next_frame) {
            if (!advance_village(ui, now)) return false;
            redraw = true;
        }
    } else if (ui->opening) {
        bool updated;
        if (!advance_opening(ui, SDL_GetTicksNS(), &updated)) return false;
        redraw |= updated;
    } else {
        resume_field_frame_waits(&ui->field, SDL_GetTicksNS());
        if (ui->field.cursor_key != SDL_SCANCODE_UNKNOWN && now >= ui->field.next_frame) {
            const SDL_Scancode key = ui->field.cursor_key;
            ui->field.cursor_key = SDL_SCANCODE_UNKNOWN;
            redraw |= original_field_key(ui, key);
        }
        redraw |= advance_original_field(ui, now);
    }
    return ui->done || !redraw || draw(ui, now);
}

static const uint8_t *replay_rgb(const setup *ui) {
    const fd_vga_core *view = ui->page == DESKTOP_TITLE && ui->title ? &ui->title->view :
                              ui->village ? &ui->village->view :
                              ui->opening ? &ui->opening->view : &ui->field.view;
    static uint8_t pixels[VGA_W * VGA_H * 3];
    for (unsigned i = 0; i < VGA_W * VGA_H; ++i)
        SDL_memcpy(pixels + i * 3, view->dac + 3u * view->framebuffer[i], 3);
    return pixels;
}

/* 仅用 CRC 快速筛出可能相同的动画相位。由外部比较器核对完整 RGB 数据。 */
static bool probe_replay_choices(const setup *ui, int index, unsigned *wanted, unsigned *panel_crc,
                                 const unsigned *alternatives, size_t count) {
    const uint8_t *pixels = replay_rgb(ui);
    const size_t bytes = VGA_W * VGA_H * 3;
    char path[40];
    const unsigned actual = *wanted ? SDL_crc32(0, pixels, bytes) : 0;
    bool match = *wanted && actual == *wanted;
    for (size_t i = 0; *wanted && !match && i < count; ++i) match = actual == alternatives[i];
    if (match) {
        SDL_snprintf(path, sizeof(path), "step%d.rgb", index);
        if (!SDL_SaveFile(path, pixels, bytes)) return false;
        *wanted = 0;
    }
    /* sub_170C0 @0x170c0 更新小像和两侧地图。单独核对包括箭头的四块完整面板。 */
    if (*panel_crc && ui->field.frame.mode == FDPS_FIELD_SPELL_LIST && ui->field.menu_motion == FIELD_MENU_WAITING) {
        static uint8_t list[VGA_H][291 * 3];
        for (unsigned y = 0; y < VGA_H; ++y)
            SDL_memcpy(list[y], pixels + (y * VGA_W + 15) * 3, sizeof(list[y]));
        if (SDL_crc32(0, list, sizeof(list)) == *panel_crc) {
            SDL_snprintf(path, sizeof(path), "step%d.panel", index);
            if (!SDL_SaveFile(path, list, sizeof(list))) return false;
            *panel_crc = 0;
        }
    }
    /* 对话框下方的地图仍在活动。单独记录完整的底部 78 行，和整帧分开核验。 */
    const unsigned start = 122 * VGA_W * 3;
    if (*panel_crc && (ui->opening || ui->disc_prompt) &&
        SDL_crc32(0, pixels + start, bytes - start) == *panel_crc) {
        SDL_snprintf(path, sizeof(path), "step%d.panel", index);
        if (!SDL_SaveFile(path, pixels + start, bytes - start)) return false;
        *panel_crc = 0;
    }
    return true;
}

static bool probe_replay_frame(const setup *ui, int index, unsigned *wanted, unsigned *panel_crc) {
    return probe_replay_choices(ui, index, wanted, panel_crc, NULL, 0);
}

/* sub_2A2B0 @0x2a85e 从标题读手工槽。直接开始的关卡在读档页核对小像，其余关卡核对村庄。 */
static bool replay_departure(setup *ui, unsigned target, bool direct) {
    const unsigned ms[] = {2450, 5546, 8275, 3175};
    const SDL_Scancode keys[] = {SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UP, SDL_SCANCODE_RETURN, SDL_SCANCODE_RETURN};
    unsigned panel_crc = 0;
    if (!open_title_slots(ui)) return false;
    for (unsigned i = 0; i < SDL_arraysize(keys); ++i) {
        const Uint64 end = demo_now + SDL_MS_TO_NS(ms[i]);
        const bool slot = direct && i == 1;
        SDL_Scancode key = keys[i];
        do {
            if (!replay_tick(ui, key) || ui->done) return false;
            if (i == (direct ? 1u : 2u) && ui->village && target && !probe_replay_frame(ui, 2, &target, &panel_crc))
                return false;
            if (direct && i == 2 && ui->opening) return !target || SDL_SetError("Missing manual slot %u", target);
            key = SDL_SCANCODE_UNKNOWN;
            /* 读档页选框按游戏时钟换姿势，选中色带按重绘次数轮转。 */
            const Uint64 limit = slot && target ? end + SDL_MS_TO_NS(6000) : end;
            if (demo_now >= limit) break;
            demo_now = SDL_min(limit, demo_now + SDL_MS_TO_NS(slot ? 50 : 10));
        } while (demo_now < end || (slot && target && demo_now < end + SDL_MS_TO_NS(6000)));
    }
    return (!direct && ui->opening && !target) || SDL_SetError("Missing village or departure %u", target);
}

/* sub_20C60 @0x20c60 淡出章卡，sub_20E90 @0x20e90 交还战场。只在对白或选择等键时确认。 */
static bool replay_opening(setup *ui, int count, char **targets, bool first_save) {
    unsigned chapter, field, panel_crc = 0, pages = 0, village = 0, answers = 0;
    bool sweep = false, damage = false, choice = false;
    char extra;
    if (sscanf(targets[0], "%u,%u%c", &chapter, &field, &extra) != 2 || (chapter == 0) != first_save || !field)
        return false;
    if (count == 2 || count == 3) {
        if ((count == 3 && SDL_strcmp(targets[2], "direct")) ||
            sscanf(targets[1], "%u%c", &village, &extra) != 1 || !village ||
            !replay_departure(ui, village, count == 3)) return false;
    } else if (count != 1 || !start_opening(ui)) return false;
    const Uint64 start = demo_now;
    for (; ui->opening && !ui->done && demo_now - start < SDL_MS_TO_NS(600000); demo_now += SDL_MS_TO_NS(10)) {
        const original_opening *opening = ui->opening;
        if (opening->step.kind == FDPS_OPENING_FRAME && opening->step.value == FDPS_ICON_AI_ACTION) sweep = true;
        if (opening->step.kind == FDPS_OPENING_DAMAGE_NUMBER) damage = true;
        const bool answer = opening->step.kind == FDPS_OPENING_DIALOGUE &&
                            opening->dialogue_step == OPENING_WAIT_CHOICE && !choice;
        if (answer) {
            if (!opening->step.choice_portrait || opening->choice_refused) return false;
            choice = true;
            ++answers;
        }
        if (opening->dialogue_step != OPENING_WAIT_CHOICE) choice = false;
        const bool confirm = opening->step.kind == FDPS_OPENING_DIALOGUE &&
                             opening->dialogue_step == OPENING_WAIT_PAGE && !opening->page_advance;
        if (confirm) ++pages;
        if (!replay_tick(ui, confirm || answer ? SDL_SCANCODE_RETURN : SDL_SCANCODE_UNKNOWN)) return false;
        if (chapter && ui->opening && ui->opening->step.kind == FDPS_OPENING_CHAPTER &&
            !probe_replay_frame(ui, 0, &chapter, &panel_crc)) return false;
    }
    if (ui->opening || ui->done || !original_field_active(ui)) return SDL_SetError("No field after chapter");
    const fdps_saved_active_header *header = &ui->session.active.snapshot.header;
    printf("script %u %u %u\n", answers, (unsigned)sweep, (unsigned)damage);
    printf("opening %u %u %u %u %u %u\n", pages, (unsigned)header->stage, (unsigned)header->turn,
           (unsigned)header->actor_count, (unsigned)header->cursor.x, (unsigned)header->cursor.y);
    /* 第 28、29 关的地形、步态和信息栏独立推进。交还控制后只空等，不再投键。 */
    for (unsigned i = 0; i < 3600 && field; ++i) {
        if (!replay_tick(ui, SDL_SCANCODE_UNKNOWN) ||
            !probe_replay_frame(ui, first_save ? -1 : 1, &field, &panel_crc)) return false;
        demo_now += SDL_MS_TO_NS(i < 1000 ? 50 : i < 2300 ? 40 : 33);
    }
    return (!chapter && !field) || SDL_SetError("Missing chapter or field image %u/%u", chapter, field);
}

/* sub_3ADA0 @0x3ae53 走 WIN17。只在对白等键时翻页，检查脚本结束后的村庄。 */
static bool replay_handoff(setup *ui, int count, char **targets) {
    unsigned crc[3], panel = 0;
    if (count != 3 || !open_replay_field(ui)) return false;
    for (int i = 0; i < count; ++i) {
        char extra;
        if (sscanf(targets[i], "%u%c", &crc[i], &extra) != 1 || !crc[i]) return false;
    }
    const Uint64 start = demo_now;
    Uint64 next = start + SDL_MS_TO_NS(2200);
    unsigned presses = 0, pages = 0;
    for (; !ui->done && demo_now - start < SDL_MS_TO_NS(180000); demo_now += SDL_MS_TO_NS(10)) {
        const original_opening *opening = ui->opening;
        const bool page = opening && opening->step.kind == FDPS_OPENING_DIALOGUE &&
                          opening->dialogue_step == OPENING_WAIT_PAGE && !opening->page_advance;
        /* 第一页留到原版实测步态出现。后面的对白只能由游戏自身的等待点放行。 */
        const bool confirm = demo_now >= next && (presses < 4 || (page && !crc[0]));
        if (confirm) {
            ++presses;
            if (page) ++pages;
            next = demo_now + SDL_MS_TO_NS(1500);
        }
        if (!replay_tick(ui, confirm ? SDL_SCANCODE_RETURN : SDL_SCANCODE_UNKNOWN)) return false;
        if (ui->opening) {
            if (ui->opening->flow != CHAPTER_VICTORY) return SDL_SetError("Expected victory");
            const int i = crc[0] ? 0 : 1;
            if (crc[i] && !probe_replay_frame(ui, i, &crc[i], &panel)) return false;
        } else if (ui->village) {
            if (crc[0] || crc[1]) return SDL_SetError("Missing victory dialogue frame");
            if (!probe_replay_frame(ui, 2, &crc[2], &panel)) return false;
            if (!crc[2]) {
                const fdps_active_snapshot *party = &ui->village->party;
                printf("handoff %u %u %u %u\n", pages, (unsigned)party->header.stage,
                       (unsigned)party->header.roster_count, (unsigned)fdps_session_village_funds(party));
                return SDL_SaveFile("handoff.bin", party->roster, party->header.roster_count * sizeof(fdps_saved_unit));
            }
        }
    }
    return SDL_SetError("Missing village after victory, %u presses and %u pages", presses, pages);
}

/* sub_1BA40 @0x1ba40 从终战的 WIN29 演出进入角色展示。只记录实际绘制过的候选整帧。 */
static bool replay_ending(setup *ui, const char *mode, int count, char **targets) {
    const bool awards = !SDL_strcmp(mode, "awards");
    const bool leave = !SDL_strcmp(mode, "ending-return");
    const bool bad = leave || !SDL_strcmp(mode, "ending-short");
    unsigned crc[180] = {0};
    if (count <= 0 || count > (int)SDL_arraysize(crc) || (awards && count != 2) || !open_replay_field(ui)) return false;
    for (int i = 0; i < count; ++i) {
        char extra;
        if (sscanf(targets[i], "%u%c", &crc[i], &extra) != 1 || !crc[i]) return false;
    }
    const Uint64 start = demo_now;
    Uint64 next = start + SDL_MS_TO_NS(1500);
    unsigned presses = 0, shown = 0;
    bool synced = false;
    bool movie = false;
    for (; !ui->done && demo_now - start < SDL_MS_TO_NS(1100000); demo_now += SDL_MS_TO_NS(10)) {
        const original_opening *opening = ui->opening;
        const bool cast = opening && opening->cast;
        const bool dialogue = opening && opening->step.kind == FDPS_OPENING_DIALOGUE &&
                              opening->dialogue_step == OPENING_WAIT_PAGE && !opening->page_advance;
        const bool reward = opening && opening->step.kind == FDPS_OPENING_AWARD && opening->award_level;
        const bool confirming_award = awards && dialogue &&
            fdps_opening_current(opening->script).scene->snapshot.roster[3].level == 25;
        if (synced && !confirming_award) break;
        const bool confirm = ui->ending || (!cast && !confirming_award && demo_now >= next &&
                                             (!opening || dialogue || reward));
        if (confirm) {
            ++presses;
            next = demo_now + SDL_MS_TO_NS(1100);
            if (ui->ending) movie = true;
        }
        if (!replay_tick(ui, confirm ? SDL_SCANCODE_RETURN : SDL_SCANCODE_UNKNOWN)) return false;
        opening = ui->opening;
        if (!opening || ui->ending) continue;
        if (opening->cast && opening->cast->slot + 1 > shown) {
            shown = opening->cast->slot + 1;
            printf("cast %u\n", shown);
        }
        if (awards) {
            if (opening->flow != CHAPTER_VICTORY) return SDL_SetError("Missing WIN26 bonus route");
            if (opening->step.kind != FDPS_OPENING_DIALOGUE || opening->dialogue_step != OPENING_WAIT_PAGE) continue;
            const fdps_active_snapshot *party = &fdps_opening_current(opening->script).scene->snapshot;
            if (party->roster[3].level != 25) continue;
            if (!synced) {
                printf("award %u %u %u\n", (unsigned)party->header.roster_count, (unsigned)party->roster[3].level,
                       (unsigned)party->roster[3].experience);
                if (!SDL_SaveFile("award.bin", party->roster, party->header.roster_count * sizeof(fdps_saved_unit)))
                    return false;
                synced = true;
            }
            if (!probe_replay_frame(ui, 0, &crc[0], &crc[1])) return false;
            if (!crc[1]) break;
            continue;
        } else if (opening->flow != EPILOGUE && (!opening->cast || opening->cast->phase != CAST_CAPTION)) continue;
        if (opening->cast && opening->cast->tick < 9) continue;
        const fd_vga_core *view = &opening->view;
        static uint8_t pixels[VGA_W * VGA_H * 3];
        for (unsigned i = 0; i < VGA_W * VGA_H; ++i)
            SDL_memcpy(pixels + i * 3, view->dac + 3u * view->framebuffer[i], 3);
        const unsigned sum = SDL_crc32(0, pixels, sizeof(pixels));
        for (int i = 0; i < count; ++i) {
            if (!crc[i] || crc[i] != sum) continue;
            char path[40];
            SDL_snprintf(path, sizeof(path), "credit%d.rgb", i);
            if (!SDL_SaveFile(path, pixels, sizeof(pixels))) return false;
            printf("credit %d %u\n", i, opening->cast ? shown : 0);
            crc[i] = 0;
        }
        if (movie && opening->flow == EPILOGUE && !crc[count - 1]) break;
        if (bad && !leave && shown == 5 && opening->flow == BAD_ENDING && !crc[count - 1]) return true;
    }
    printf("ending %u %u %u\n", shown, (unsigned)movie, presses);
    if (leave) return shown == 13 && movie && ui->done && ui->result == DESKTOP_CLOSED && !ui->ending;
    return awards ? synced && !crc[1] : shown == 13 && movie && ui->opening && ui->opening->flow == EPILOGUE;
}

static bool record_replay_step(const setup *ui, int index) {
    const original_village *v = ui->village;
    const fdps_resume_state *scene = &ui->session.active;
    if (ui->disc_prompt) {
        scene = fdps_resume_pending_scene(ui->session.pending);
        if (!scene) return false;
    }
    /* 拒绝决斗后，结算结果在 WIN 剧本的副本里，活动战场仍保留结算前的状态。 */
    if (ui->opening && ui->opening->flow == CHAPTER_VICTORY) {
        scene = fdps_opening_current(ui->opening->script).scene;
        if (!scene) return false;
    }
    const fdps_active_snapshot *party = v ? &v->party : &scene->snapshot;
    char path[40];
    printf("state %d %u ", index, (unsigned)fdps_session_village_funds(party));
    if (v) {
        printf("%u %u %u %u %u\n", (unsigned)v->party.header.roster_count, (unsigned)v->trade, v->shop_option,
               v->equipment_recipient, v->first_equipment_recipient);
        printf("village %d %u %u %u %u %u %u %u\n", index, (unsigned)v->phase, v->shop, v->save_selection,
               v->rank_count, v->rank_selected, v->rank_first, v->refused);
        printf("selection %d %u %u %u %u\n", index, v->offer, v->first_offer, v->recipient, v->first_recipient);
        printf("member %d %u\n", index, (unsigned)v->member);
        if (save_clock.month)
            printf("village-music %d %u %u\n", index, (unsigned)v->party.header.cd_music, ui->scene_track);
        if (!party->header.roster_count) return true;
        SDL_snprintf(path, sizeof(path), "step%d.bin", index);
        return SDL_SaveFile(path, party->roster, party->header.roster_count * sizeof(fdps_saved_unit));
    }
    const fdps_resume_layer *layer = scene->layers;
    const fdps_resume_detail *detail = &scene->detail;
    printf("%u %u %u %u %u %u %u\n", (unsigned)party->header.actor_count,
           SDL_crc32(0, layer->tiles, (size_t)layer->width * layer->height * sizeof(*layer->tiles)),
           SDL_crc32(0, detail->cells, (size_t)detail->width * detail->height),
           (unsigned)party->header.cursor.x, (unsigned)party->header.cursor.y,
           (unsigned)ui->field.frame.mode, ui->opening ? ui->opening->step.value : 0u);
    SDL_snprintf(path, sizeof(path), "step%d.bin", index);
    return SDL_SaveFile(path, party->actors, party->header.actor_count * sizeof(fdps_saved_unit)) &&
           SDL_SaveFile("flags.bin", party->terrain_state, sizeof(party->terrain_state)) &&
           SDL_SaveFile("rewards.bin", party->stage_metadata + 83, 48);
}

/* 连击和反击全部结束后才提交单位表。sub_1A4C0 @0x1a4c0 的多段法术则从
 * 当前演出的目标读取各次命中后的 HP，切到下一人时保留前一人的显示值。 */
static void battle_changes(const setup *ui, fdps_saved_unit *previous) {
    const fdps_session *session = &ui->session;
    const fdps_active_snapshot *map = &session->active.snapshot;
    const fdps_field_view *view = &ui->field.frame;
    if (view->ray && ui->field.round && ui->field.round->action == FIELD_AI_ITEM_RAY)
        printf("ray %u %d %d\n", ui->field.round->actor, view->cursor_x, view->cursor_y);
    const field_physical_attack *attack = session->route ? session->route->field_attack : NULL;
    const original_spell_duel *spell = ui->phase && ui->phase->duel ? ui->phase->duel->spell : NULL;
    for (unsigned i = 0; i < map->header.actor_count; ++i) {
        const fdps_saved_unit *actor = map->actors + i;
        if (attack && i == session->route->actor_index) actor = &attack->units[0];
        if (attack && i == attack->target) actor = &attack->units[1];
        if (spell) {
            for (unsigned j = 0; j < spell->count; ++j)
                if (spell->targets[j].slot == i) actor = &spell->targets[j].actor;
        }
        if (!SDL_memcmp(actor, previous + i, sizeof(*actor))) continue;
        previous[i] = *actor;
        printf("unit %u %u %u %u %u %u %u %u\n", i, (unsigned)actor->flags, (unsigned)actor->poison_turns,
               (unsigned)actor->action_lock, (unsigned)actor->bytes_27_36[0], (unsigned)actor->experience,
               (unsigned)fdps_save_unit_hp(actor), (unsigned)fdps_save_unit_mp(actor));
    }
}

/* 交还操作前，按原版画面的先后顺序核对简短战斗的血条和升级面板。
 * CRC 仅用于查找候选帧，比较器会再逐字节核对完整矩形。 */
typedef struct {
    int x, y, width, height;
    unsigned crc;
} battle_panel;

static bool watch_battle_panel(const setup *ui, const battle_panel *p, unsigned *index) {
    const scene_phase *duel = ui->phase && ui->phase->duel ? ui->phase : NULL;
    if (!duel && !ui->field.round) return true;
    const fd_vga_core *view = &ui->field.view;
    static uint8_t pixels[VGA_W * VGA_H * 3];
    size_t size = 0;
    for (int y = p->y; y < p->y + p->height; ++y) {
        for (int x = p->x; x < p->x + p->width; ++x) {
            const int pos = y * VGA_W + x;
            const uint8_t *rgb = duel ? duel->colors[duel->pixels[pos]] : view->dac + 3u * view->framebuffer[pos];
            SDL_memcpy(pixels + size, rgb, 3);
            size += 3;
        }
    }
    if (SDL_crc32(0, pixels, size) != p->crc) return true;
    char path[40];
    SDL_snprintf(path, sizeof(path), "battle-%u.rgb", *index);
    if (!SDL_SaveFile(path, pixels, size)) return false;
    ++*index;
    return true;
}

static void replay_walk_key(setup *ui, SDL_Scancode key, bool down) {
    SDL_Event event = {.key = {.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP,
                               .down = down, .scancode = key}};
    dispatch_input(ui, &event, false);
}

static int check_walk_keys(void) {
    static setup ui;
    fdps_settings settings = {0};
    ui.input.settings = &settings;
    ui.page = DESKTOP_SCENE;
    SDL_Event lost = {.type = SDL_EVENT_WINDOW_FOCUS_LOST};
    replay_walk_key(&ui, SDL_SCANCODE_1, true);
    CHECK(ui.field.walk_key == SDL_SCANCODE_1);
    replay_walk_key(&ui, SDL_SCANCODE_2, true);
    CHECK(ui.field.walk_key == SDL_SCANCODE_2);
    replay_walk_key(&ui, SDL_SCANCODE_2, false);
    CHECK(!ui.field.walk_key);
    replay_walk_key(&ui, SDL_SCANCODE_1, true);
    replay_walk_key(&ui, SDL_SCANCODE_LEFT, true);
    CHECK(!ui.field.walk_key);
    replay_walk_key(&ui, SDL_SCANCODE_KP_1, true);
    CHECK(!ui.field.walk_key);
    replay_walk_key(&ui, SDL_SCANCODE_2, true);
    dispatch_input(&ui, &lost, false);
    CHECK(!ui.field.walk_key && !ui.done);
    /* 先按住方向键再开始快进。宿主生成的方向键重复不代表新的扫描码。 */
    replay_walk_key(&ui, SDL_SCANCODE_LEFT, true);
    replay_walk_key(&ui, SDL_SCANCODE_2, true);
    CHECK(ui.input.repeated.key.scancode == SDL_SCANCODE_LEFT);
    handle_event(&ui, &ui.input.repeated);
    CHECK(ui.field.walk_key == SDL_SCANCODE_2);
    SDL_Event background = {.type = SDL_EVENT_WILL_ENTER_BACKGROUND};
    dispatch_input(&ui, &background, false);
    CHECK(!ui.field.walk_key && !ui.input.repeat_at);
    return 0;
done:
    return 1;
}

/* 以原版操作顺序驱动同一战场和商店界面，每次投键后推进到下一次操作。 */
/* 首战胜利至 sub_31210 @0x31210。输入是进村时的名册和设置，保存前磁盘上没有 FDE.SAV。 */
static bool replay_first_village(setup *ui) {
    if (SDL_GetPathInfo(SDL_getenv("FDPSSDL_SAVE_PATH"), NULL)) return false;
    original_village *v = SDL_calloc(1, sizeof(*v));
    if (!v) return SDL_OutOfMemory();
    ui->village = v;
    FILE *fp = fopen("village.bin", "rb");
    if (!fp) return false;
    fdps_active_snapshot *party = &v->party;
    bool valid = fread(&party->header, sizeof(party->header), 1, fp) == 1 &&
                 fread(party->roster, sizeof(party->roster), 1, fp) == 1 &&
                 fread(ui->village_event_flag_le, sizeof(ui->village_event_flag_le), 1, fp) == 1 &&
                 fgetc(fp) == EOF && !ferror(fp);
    fclose(fp);
    if (!valid || party->header.stage != 1 || party->header.roster_count != 1) return false;
    install_archive misc = {0};
    uint8_t *palette = read_misc_palette(&misc, &ui->disc, "FDE.PAL");
    close_install_archive(&misc);
    if (!palette) return false;
    SDL_memcpy(v->palette, palette, sizeof(v->palette));
    SDL_free(palette);
    v->scene = fdps_opening_scene_create(&ui->disc);
    v->frame.travel = 6;
    ui->page = DESKTOP_VILLAGE;
    return v->scene && fdps_opening_scene_set_palette(v->scene, v->palette) &&
           init_game_view(ui, &v->view) && advance_interlude(ui, v, false);
}

static bool replay_steps(setup *ui, const char *mode, int count, char **steps) {
    battle_panel panels[8];
    unsigned panel_count = 0, panel_index = 0;
    unsigned switch_at = 0, walking_frames = 0;
    SDL_Scancode held = SDL_SCANCODE_UNKNOWN;
    if (battle_ticks && count && !SDL_strncmp(steps[0], "walk=", 5)) {
        char extra;
        if (sscanf(steps[0], "walk=%u%c", &switch_at, &extra) != 1 || !switch_at)
            return SDL_SetError("Invalid walk checkpoint");
        ++steps;
        --count;
    }
    while (battle_ticks && count && steps[0][0] == '@') {
        if (panel_count == SDL_arraysize(panels)) return SDL_SetError("Too many battle panels");
        battle_panel *p = &panels[panel_count++];
        char extra;
        if (sscanf(steps[0], "@%d,%d,%d,%d,%u%c", &p->x, &p->y, &p->width, &p->height, &p->crc, &extra) != 5 ||
            p->width <= 0 || p->height <= 0 || p->x < 0 || p->y < 0 ||
            p->x > VGA_W - p->width || p->y > VGA_H - p->height)
            return SDL_SetError("Invalid battle panel");
        ++steps;
        --count;
    }
    if (!count) return SDL_SetError("Missing replay input");
    const bool quit_tavern = !SDL_strcmp(mode, "tavern-quit");
    const bool tavern_chapter = !SDL_strcmp(mode, "tavern-chapter");
    const bool lists = !SDL_strcmp(mode, "church-rank") || !SDL_strcmp(mode, "store-late") ||
                       !SDL_strcmp(mode, "shop-preview");
    const bool first_tavern = !SDL_strcmp(mode, "first-tavern");
    const bool shop = first_tavern || !SDL_strcmp(mode, "shop") || quit_tavern || tavern_chapter || lists;
    const bool leave = !SDL_strcmp(mode, "battle-exit") || quit_tavern;
    const bool duel = !SDL_strcmp(mode, "duel");
    const bool drop = !SDL_strcmp(mode, "drop");
    const bool rollback = !SDL_strcmp(mode, "move-back");
    const bool map_spell = !SDL_strcmp(mode, "map-spell");
    const bool spell_list = !SDL_strcmp(mode, "spell-list");
    const bool empty_disc = !SDL_strcmp(mode, "disc-empty-1");
    const int requested = empty_disc || !SDL_strcmp(mode, "disc-switch-1") ? 1 : !SDL_strcmp(mode, "disc-switch-2") ? 2 : 0;
    const bool first_save = !SDL_strcmp(mode, "first-save");
    if (first_save) {
        /* sub_14EA0 @0x14ea0 首次保存前从新游戏进入，不走战场读档。 */
        if (count < 2 || !replay_opening(ui, 1, steps, true)) return false;
        --count;
        ++steps;
    } else if (requested) {
        /* sub_23E20 @0x23e20 由标题继续进入换盘。直接走挂起读档和正式收框路径。 */
        ui->page = DESKTOP_TITLE;
        if (!prepare_original_resume(ui) || !resume_original_field(ui) || !ui->disc_prompt ||
            !draw(ui, SDL_GetTicks())) return false;
    } else if (first_tavern) {
        if (!replay_first_village(ui)) return false;
    } else if (!(shop ? open_title_slots(ui) : open_replay_field(ui))) return false;
    if (!record_replay_step(ui, -1)) return false;
    fdps_saved_unit previous[FDPS_SAVE_ACTOR_CAPACITY] = {0};
    if (battle_ticks) battle_changes(ui, previous);
    for (int i = 0; i < count; ++i) {
        char name[16];
        unsigned ms, wanted, panel_crc, alternatives[32];
        int used = 0;
        size_t alternative_count = 0;
        if (sscanf(steps[i], "%15[^=]=%u,%u,%u%n", name, &ms, &wanted, &panel_crc, &used) != 4 ||
            !ms || ms > 240000) return false;
        /* 同一次按键后的菜单色带、步态和水面可以有多个候选整帧。 */
        while (steps[i][used]) {
            int extra = 0;
            if (!wanted || alternative_count == SDL_arraysize(alternatives) ||
                sscanf(steps[i] + used, ",%u%n", &alternatives[alternative_count], &extra) != 1 || !extra)
                return SDL_SetError("Invalid frame candidates");
            ++alternative_count;
            used += extra;
        }
        if ((first_save || first_tavern) && SDL_GetPathInfo(SDL_getenv("FDPSSDL_SAVE_PATH"), NULL))
            return SDL_SetError("Unexpected save before first confirmation");
        const bool idle = !SDL_strcmp(name, "none");
        SDL_Scancode key = idle ? SDL_SCANCODE_UNKNOWN : SDL_GetScancodeFromName(name);
        if (!idle && key == SDL_SCANCODE_UNKNOWN) return SDL_SetError("Unknown replay key %s", name);
        Uint64 until = demo_now + SDL_MS_TO_NS(ms);
        bool extended = false;
        do {
            const size_t path_index = ui->field.path_index;
            const unsigned substep = ui->field.frame.substep;
            if (!replay_tick(ui, key)) return false;
            if (switch_at && i == count - 1) {
                const fdps_field_view *view = &ui->field.frame;
                if (view->mode == FDPS_FIELD_WALK &&
                    (path_index != ui->field.path_index || substep != view->substep)) {
                    ++walking_frames;
                    printf("walk %u %u %u %u\n", view->walking_cell.x, view->walking_cell.y,
                           view->facing, view->substep);
                }
                /* 发生在敌军行走中的换键以实际显示的格数为准。松键也送到正式事件入口。 */
                const SDL_Scancode next = !ui->field.round ? SDL_SCANCODE_UNKNOWN :
                    walking_frames < switch_at ? SDL_SCANCODE_1 : SDL_SCANCODE_2;
                if (next != held) {
                    if (held) replay_walk_key(ui, held, false);
                    if (next) replay_walk_key(ui, next, true);
                    held = next;
                    printf("walk-key %s %u\n", held ? SDL_GetScancodeName(held) : "released", walking_frames);
                }
            }
            /* sub_3AE80、sub_3B3D0 提交决定后，拒绝路线停在过关剧本的入口。 */
            if (duel && ui->opening && ui->opening->flow == CHAPTER_VICTORY) {
                if (i != count - 1) return SDL_SetError("Unexpected victory before final answer");
                break;
            }
            if (battle_ticks) battle_changes(ui, previous);
            if (panel_index < panel_count && !watch_battle_panel(ui, &panels[panel_index], &panel_index))
                return false;
            if (ui->done) {
                if (!leave || i + 1 != count || ui->result != DESKTOP_CLOSED) return false;
                puts("game exited");
                return true;
            }
            if ((wanted || panel_crc) && (!battle_ticks || (!ui->phase && !ui->field.round)) &&
                !probe_replay_choices(ui, i, &wanted, &panel_crc, alternatives, alternative_count)) return false;
            /* sub_1D990 @0x1d990 取物和丢弃提示会超时。画面匹配后就在等键点继续。 */
            if (drop && !wanted && ui->field.reward.phase == FIELD_REWARD_LOOT_WAIT &&
                ui->field.reward.loot_message != FIELD_LOOT_REPLACE && i < count - 1) break;
            key = SDL_SCANCODE_UNKNOWN;
            /* 菜单色带和单位步态按重绘次数推进，图标按时钟推进。静止等待时以 20 FPS 取样。 */
            const original_village *v = ui->village;
            const bool list = v && ((lists && v->phase == VILLAGE_READY && (v->trade == SHOP_CHURCH_RANKS ||
                                      v->trade == SHOP_BUY_LIST || v->trade == SHOP_PICK_MEMBER ||
                                      v->trade == SHOP_SERVICE_MEMBER ||
                                      v->trade == SHOP_EQUIPMENT_PARTY)) ||
                                     (shop && v->shop && v->slot_effect == SLOT_READY &&
                                      (v->phase == VILLAGE_MANUAL_LOAD || v->phase == VILLAGE_MANUAL_SAVE)));
            const bool next_turn = battle_ticks && i == count - 1 && !ui->field.round &&
                                   ui->session.active.snapshot.header.turn > 1;
            const bool resting = (rollback || map_spell || spell_list || (requested && !ui->disc_prompt) ||
                                  !SDL_strcmp(mode, "cures") ||
                                  (idle && (panel_count || !SDL_strcmp(mode, "item-ray")))) &&
                                 !ui->phase && !ui->opening &&
                                 ui->field.frame.mode == FDPS_FIELD_FREE;
            const bool replacing = drop && ui->field.reward.phase == FIELD_REWARD_LOOT_SELECT &&
                                   ui->field.menu_motion == FIELD_MENU_WAITING;
            const bool preview = list && v->trade == SHOP_EQUIPMENT_PARTY;
            const bool spells = spell_list && ui->field.frame.mode == FDPS_FIELD_SPELL_LIST &&
                                ui->field.menu_motion == FIELD_MENU_WAITING;
            const unsigned interval = preview ? 40 : next_turn || list || resting || replacing || spells ? 50 : 10;
            /* 只在没有自动跳转的清单和存档页等待同相位整帧，不续发按键。 */
            if ((list || spells) && (wanted || panel_crc) && !extended && demo_now + SDL_MS_TO_NS(interval) >= until) {
                /* 装备页的箭头、步态、选中条分别每 10、24、16 刻循环。 */
                until += SDL_MS_TO_NS(spells ? 14000 : preview ? 12000 : 6000);
                extended = true;
            }
            /* MAP27 的右移采样跨过了影子和单位两趟绘制。只调整测试宿主的下一次空等，
             * 等满输入间隔后，选下一次距计时中断 16.3 ms 的采样点。游戏仍按自己的时钟绘制。 */
            if (requested == 2 && !SDL_strcmp(name, "right") && wanted && !ui->disc_prompt) {
                const Uint64 next = ui->field.clock.last_tick_ns + SDL_US_TO_NS(16300);
                const Uint64 minimum = demo_now + SDL_MS_TO_NS(interval);
                const Uint64 ready = next >= minimum ? next :
                    next + ((minimum - next + FIELD_TICK_NS - 1) / FIELD_TICK_NS) * FIELD_TICK_NS;
                demo_now = SDL_min(until, ready);
            } else demo_now = SDL_min(until, demo_now + SDL_MS_TO_NS(interval));
        } while (demo_now < until && (!extended || wanted || panel_crc));
        if (wanted) {
            /* 另存等待结束时的画面供定位差异，不能当作匹配结果。 */
            char file[40];
            SDL_snprintf(file, sizeof(file), "miss-%d.rgb", i);
            if (!SDL_SaveFile(file, replay_rgb(ui), VGA_W * VGA_H * 3)) return false;
        }
        if (requested) {
            if (i < 2) {
                if (!ui->disc_prompt || !ui->session.pending || ui->session.target_disc != requested ||
                    ui->disc.active != (empty_disc ? 0 : 3 - requested) ||
                    ui->disc_prompt->step != (i ? DISC_PROMPT_DELAY : DISC_PROMPT_WAIT))
                    return SDL_SetError("Unexpected pending disc at %d", i);
            } else if (ui->disc_prompt || ui->session.pending || ui->disc.active != requested ||
                       !original_field_active(ui)) return SDL_SetError("Disc change failed at %d", i);
            printf("disc %d %d %d\n", i, (int)ui->disc.active, ui->session.pending != NULL);
        }
        if (rollback) {
            const fdps_field_view *view = &ui->field.frame;
            const fdps_saved_cell cell = fdps_session_cursor(&ui->session);
            printf("camera %d %d %d\n", i, view->camera_x, view->camera_y);
            printf("focus %d %d %d %d %u %u\n", i, cell.x * FDPS_TILE_PREVIEW_SIDE, cell.y * FDPS_TILE_PREVIEW_SIDE,
                   view->walking == ui->session.active.snapshot.actors,
                   (unsigned)view->walking_cell.x, (unsigned)view->walking_cell.y);
        }
        if (spell_list && ui->field.frame.mode == FDPS_FIELD_SPELL_LIST && ui->field.menu_motion == FIELD_MENU_WAITING)
            printf("spell-list %d %u %u %u %u\n", i, ui->field.spell_count, ui->field.spell_first,
                   ui->field.spell_slot, (unsigned)ui->field.spell_ids[ui->field.spell_slot]);
        if (map_spell && ui->field.frame.mode == FDPS_FIELD_SPELL_TARGET)
            printf("spell-target %d %d %d %u\n", i, (int)ui->field.frame.cursor_x, (int)ui->field.frame.cursor_y,
                   (unsigned)fdps_session_spell_needs_destination(&ui->session));
        /* sub_31210 @0x31463 从酒馆读入没有村庄的关卡后，名册已归章序剧本。 */
        if (tavern_chapter && i == count - 1) {
            if (ui->done || ui->village || !ui->opening) return SDL_SetError("Missing chapter from tavern");
            const fdps_resume_state *scene = fdps_opening_current(ui->opening->script).scene;
            if (!scene) return false;
            const fdps_active_snapshot *party = &scene->snapshot;
            printf("state %d %u %u %u %u %u\n", i, (unsigned)fdps_session_village_funds(party),
                   (unsigned)party->header.roster_count, (unsigned)party->header.stage,
                   (unsigned)party->header.turn, (unsigned)party->header.actor_count);
            return SDL_SaveFile("chapter.bin", party->roster, party->header.roster_count * sizeof(fdps_saved_unit));
        }
        if (!record_replay_step(ui, i)) return false;
    }
    if (battle_ticks) {
        const fdps_active_snapshot *map = &ui->session.active.snapshot;
        if (panel_index != panel_count) return SDL_SetError("Unmatched battle panel %u", panel_index);
        printf("battle %u %u\n", (unsigned)map->header.stage, (unsigned)map->header.turn);
        if (ui->phase || ui->field.round || ui->field.frame.mode != FDPS_FIELD_FREE) return false;
    }
    if (duel) {
        const bool win = ui->opening && ui->opening->flow == CHAPTER_VICTORY;
        printf("decision %u %u\n", (unsigned)ui->session.field_victory, (unsigned)win);
        return !ui->done && (win || (!ui->opening && original_field_active(ui)));
    }
    if (!SDL_strcmp(mode, "defeat")) {
        if (!ui->field.defeat || ui->field.defeat->step != FIELD_LOSS_WAIT || !ui->session.field_event_defeat)
            return SDL_SetError("Missing defeat from fallen unit");
        puts("defeat waiting");
        return !ui->done;
    }
    return !leave && !ui->done && !ui->opening && (shop ? ui->village != NULL : original_field_active(ui));
}

static void replay_title_key(setup *ui, SDL_Scancode key) {
    replay_walk_key(ui, key, true);
    replay_walk_key(ui, key, false);
}

/* sub_2A2B0 @0x2a8b5 从第三槽取消读档后，标题仍指向读档。 */
static bool replay_cancel_load(setup *ui, title_loop *loop, int count, char **steps) {
    if (count != 2 || !(ui->title = load_original_title(ui, loop))) return false;
    enter_original_title(ui);
    ui->title->sized = true;
    if (!ui->title->saved || !draw_original_title(ui->title)) return false;
    replay_title_key(ui, SDL_SCANCODE_DOWN);
    if (loop->selected != TITLE_LOAD) return false;
    replay_title_key(ui, SDL_SCANCODE_RETURN);
    for (unsigned i = 0; i < TITLE_FADE_FRAMES + 2 && ui->page == DESKTOP_TITLE; ++i) {
        demo_now += SDL_MS_TO_NS(GAME_TICK_MS);
        poll_original_title(ui);
    }
    for (int i = 0; i < 2; ++i) {
        unsigned wanted, panel = 0;
        char extra;
        if (sscanf(steps[i], "%u%c", &wanted, &extra) != 1 || !wanted) return false;
        for (unsigned tick = 0; tick < 280 && wanted; ++tick) {
            demo_now += SDL_MS_TO_NS(ui->village && ui->village->slot_effect == SLOT_READY ? 50 : 10);
            if (!replay_tick(ui, i && !tick ? SDL_SCANCODE_UP : SDL_SCANCODE_UNKNOWN) ||
                ui->done || !ui->village || !probe_replay_frame(ui, i, &wanted, &panel)) return false;
        }
        if (wanted) SDL_SaveFile("miss-slot.rgb", replay_rgb(ui), VGA_W * VGA_H * 3);
        if (wanted || ui->village->save_selection != (i ? 2u : 0u)) return SDL_SetError("Missing slot frame %d", i);
    }
    for (unsigned tick = 0; tick < 600 && ui->village; ++tick) {
        demo_now += SDL_MS_TO_NS(10);
        if (!replay_tick(ui, tick ? SDL_SCANCODE_UNKNOWN : SDL_SCANCODE_ESCAPE) || ui->done) return false;
    }
    if (ui->village || ui->page != DESKTOP_TITLE || ui->opening || original_field_active(ui)) return false;
    for (unsigned i = 0; i < 3; ++i) {
        char path[32];
        if (i) replay_title_key(ui, i == 1 ? SDL_SCANCODE_DOWN : SDL_SCANCODE_UP);
        if (loop->selected != (i == 1 ? TITLE_CONTINUE : TITLE_LOAD) || !draw_original_title(ui->title)) return false;
        SDL_snprintf(path, sizeof(path), "step%u.rgb", i + 2);
        if (!SDL_SaveFile(path, replay_rgb(ui), VGA_W * VGA_H * 3)) return false;
    }
    return !ui->done;
}

/* main @0x29389 战败后回到标题，选择继续后经过 0x29393。跳过片头影片，
 * 保留战败确认、标题的两次下移、读档淡出和实际提交的战场。 */
static bool replay_after_defeat(setup *ui, title_loop *loop, int count, char **steps) {
    unsigned wanted, panel = 0;
    char extra;
    if (count != 6 || sscanf(steps[5], "%u%c", &wanted, &extra) != 1 || !wanted ||
        !replay_steps(ui, "defeat", 5, steps)) return false;
    if (!replay_tick(ui, SDL_SCANCODE_RETURN) || !ui->done || ui->result != DESKTOP_DEFEAT) return false;
    /* run_desktop 返回会释放旧战场。下一轮只沿用标题循环保存的时钟、调色板和随机状态。 */
    close_field_overlays(&ui->field);
    fdps_opening_scene_close(ui->field.scene);
    fd_vga_core_close(&ui->field.view);
    const fdps_game_clock clock = ui->field.clock;
    SDL_zero(ui->field);
    ui->field.clock = clock;
    ui->field.animation_speed = ui->settings->animation_speed;
    fdps_session_close(&ui->session);
    ui->done = false;
    ui->result = DESKTOP_CLOSED;
    ui->title = load_original_title(ui, loop);
    if (!ui->title) return false;
    enter_original_title(ui);
    ui->title->sized = true; /* 离屏渲染器已按原版分辨率创建，没有宿主窗口需要调整。 */
    for (int i = 0; i <= TITLE_CONTINUE; ++i) {
        char path[40];
        if (!draw_original_title(ui->title) || loop->selected != i || !ui->title->saved) return false;
        SDL_snprintf(path, sizeof(path), "step%d.rgb", 6 + i);
        if (!SDL_SaveFile(path, replay_rgb(ui), VGA_W * VGA_H * 3)) return false;
        replay_title_key(ui, i == TITLE_CONTINUE ? SDL_SCANCODE_RETURN : SDL_SCANCODE_DOWN);
    }
    if (!ui->title->fading) return SDL_SetError("Continue was not accepted");
    for (unsigned i = 0; i < TITLE_FADE_FRAMES + 2 && ui->page == DESKTOP_TITLE; ++i) {
        demo_now += SDL_MS_TO_NS(GAME_TICK_MS);
        poll_original_title(ui);
    }
    if (ui->done || ui->page != DESKTOP_SCENE || !original_field_active(ui)) return SDL_SetError("No resumed field");
    for (unsigned i = 0; i < 1800 && wanted; ++i) {
        demo_now += SDL_MS_TO_NS(i < 900 ? 10 : 50);
        if (!replay_tick(ui, SDL_SCANCODE_UNKNOWN) || ui->done)
            return SDL_SetError("Failed to resume after %u ticks, result %d", i, ui->result);
        if (!probe_replay_frame(ui, 9, &wanted, &panel)) return false;
    }
    if (wanted) return SDL_SetError("Missing field frame after defeat");
    return record_replay_step(ui, 9);
}

static int replay_scene(const char *install, unsigned stop, bool export_units, const char *mode, int count, char **steps) {
    static setup ui;
    title_loop loop = {0};
    fdps_settings settings;
    SDL_Surface *surface = NULL;
    int status = 1;
    demo_now = SDL_NS_PER_SECOND;
    CHECK(SDL_getenv("FDPSSDL_SAVE_PATH") && SDL_Init(SDL_INIT_EVENTS));
    surface = SDL_CreateSurface(VGA_W, VGA_H, SDL_PIXELFORMAT_RGBA32);
    CHECK(surface && (ui.renderer = SDL_CreateSoftwareRenderer(surface)));
    CHECK(fdps_settings_read(&settings, ""));
    ui.settings = &settings;
    ui.input.settings = &settings;
    ui.session.disc = &ui.disc;
    ui.session.rule_options = settings.rules;
    ui.session.field_random_state = 1;
    ui.field.clock.last_tick_ns = demo_now;
    ui.field.animation_speed = settings.animation_speed;
    const bool late_chapter = count && !SDL_strcmp(mode, "opening-2");
    const bool opening = late_chapter || (count && !SDL_strcmp(mode, "opening"));
    const bool handoff = count && !SDL_strcmp(mode, "handoff");
    const bool retry = count && !SDL_strcmp(mode, "defeat-continue");
    const bool cd1 = retry || handoff || (opening && !late_chapter) || (count && !SDL_strcmp(mode, "tavern-chapter")) ||
                     (count && (!SDL_strcmp(mode, "field-reload") || !SDL_strcmp(mode, "first-save")));
    const bool ending = count && (!SDL_strcmp(mode, "ending") || !SDL_strcmp(mode, "ending-short")
                                  || !SDL_strcmp(mode, "ending-return") || !SDL_strcmp(mode, "awards"));
    const bool cd2 = late_chapter || ending || (count && !SDL_strcmp(mode, "tavern-quit"));
    const bool swap1 = count && !SDL_strcmp(mode, "disc-switch-1");
    const bool swap2 = count && !SDL_strcmp(mode, "disc-switch-2");
    const bool swap = swap1 || swap2;
    const bool empty_disc = count && !SDL_strcmp(mode, "disc-empty-1");
    CHECK(fdps_disc_init(&ui.disc, install, cd1 || swap || empty_disc ? "disc" : NULL, cd2 || swap ? "." : NULL) == 0);
    if (cd1 || cd2 || swap) CHECK(fdps_disc_mount(&ui.disc, cd1 || swap2 ? 1 : 2, NULL, NULL) == FDPS_DISC_OK);
    ui.original_program_known = fdps_media_load_program(&ui.disc, &ui.original_program);
    if (count) {
        if (!SDL_strcmp(mode, "battle") || !SDL_strcmp(mode, "item-ray") || !SDL_strcmp(mode, "awards") ||
            !SDL_strcmp(mode, "drop")) {
            CHECK((battle_ticks = fopen("ticks.txt", "r")));
        }
        if (retry) CHECK(replay_after_defeat(&ui, &loop, count, steps));
        else if (!SDL_strcmp(mode, "title-load-cancel")) CHECK(replay_cancel_load(&ui, &loop, count, steps));
        else if (handoff) CHECK(replay_handoff(&ui, count, steps));
        else if (ending) CHECK(replay_ending(&ui, mode, count, steps));
        else if (opening) CHECK(replay_opening(&ui, count, steps, false));
        else CHECK(replay_steps(&ui, mode, count, steps));
        status = 0;
        goto done;
    }
    /* 走真实标题超时、战场 AI 和清场路径。 */
    CHECK((ui.title = load_original_title(&ui, &loop)));
    enter_original_title(&ui);
    ui.title->sized = true;
    demo_now += SDL_MS_TO_NS(TITLE_IDLE_MS - 1);
    CHECK(!poll_original_title(&ui) && !ui.title->fading);
    demo_now += SDL_NS_PER_MS;
    poll_original_title(&ui);
    CHECK(ui.title->timed_out && ui.title->fading);
    demo_now += SDL_MS_TO_NS(GAME_TICK_MS * TITLE_FADE_FRAMES);
    CHECK(poll_original_title(&ui));
    demo_now += SDL_MS_TO_NS(GAME_TICK_MS);
    poll_original_title(&ui);
    CHECK(!ui.done && original_field_active(&ui) && ui.field.round);
    field_round *round = ui.field.round;
    fdps_active_snapshot *map = &ui.session.active.snapshot;
    CHECK(map->header.stage == 25 && map->header.actor_count == 80 && map->header.roster_count == 12);
    if (export_units) CHECK(SDL_SaveFile("actors.bin", map->actors, map->header.actor_count * sizeof(fdps_saved_unit)));
    CHECK(draw(&ui, SDL_GetTicks()));
    unsigned last = 0, passes = 2, duels = 0, landed = 0;
    bool cleared = false, second_pass = false;
    for (unsigned tick = 0; !ui.done && tick < 150000; ++tick) {
        demo_now += SDL_MS_TO_NS(10);
        const bool in_duel = ui.phase != NULL;
        bool redraw = ui.phase ? poll_scene_phase(&ui) : advance_original_field(&ui, SDL_GetTicks());
        if (!in_duel && ui.phase) ++duels;
        CHECK(ui.field.round == round && !round->failed);
        if (last != round->actor || passes != round->demo.passes) {
            last = round->actor;
            passes = round->demo.passes;
            if (passes == 2 && last > 0 && last <= 12) {
                /* demo-two-passes 第 7 个观察点。第七人和第十二人的路线能区分两次寻敌。 */
                static const fdps_saved_cell destinations[] = {
                    {7,33}, {7,32}, {8,31}, {5,34}, {9,32}, {10,31},
                    {12,33}, {12,28}, {8,32}, {8,33}, {9,33}, {10,33}
                };
                const fdps_saved_unit *unit = &map->actors[last - 1];
                CHECK(last == ++landed && unit->cell.x == destinations[last - 1].x &&
                      unit->cell.y == destinations[last - 1].y);
                printf("landing %u %u %u\n", last, (unsigned)unit->cell.x, (unsigned)unit->cell.y);
            }
            if (passes == 2 && last == 13 && round->outcome_checked < last) {
                CHECK(map->actors[0].flags & FDPS_SAVED_UNIT_ACTED);
            }
        }
        if (passes == 2 && round->outcome_checked >= 13 && !cleared) {
            for (unsigned i = 0; i < 12; ++i) CHECK(!(map->actors[i].flags & FDPS_SAVED_UNIT_ACTED));
            cleared = true;
        }
        if (passes == 1) second_pass = true;
        if (stop && last + 1 == stop && round->outcome_checked == last && !round->demo.skip && !ui.done) {
            SDL_Event event = {.key = {.type = SDL_EVENT_KEY_DOWN, .down = true, .scancode = SDL_SCANCODE_ESCAPE}};
            handle_event(&ui, &event);
            CHECK(!ui.done && round->demo.skip);
        }
        if (redraw && !ui.done) CHECK(draw(&ui, SDL_GetTicks()));
    }
    CHECK(ui.done && ui.result == DESKTOP_ATTRACT);
    CHECK(!SDL_WasInit(SDL_INIT_VIDEO) && !SDL_GetRenderWindow(ui.renderer));
    puts("offscreen video=0 window=0");
    CHECK(stop ? last == stop && round->demo.skip :
                 !passes && last == 80 && landed == 12 && cleared && second_pass && duels);
    for (unsigned i = 0; i < 80; ++i) CHECK(!(map->actors[i].flags & FDPS_SAVED_UNIT_ACTED));
    printf("end %u %u %u\n", passes, last, duels);
    status = 0;
done:
    if (battle_ticks) {
        fclose(battle_ticks);
        battle_ticks = NULL;
    }
    (void)stop_scene_phase(&ui);
    close_disc_prompt(&ui);
    close_scene_ending(&ui);
    close_village(ui.village);
    close_opening(ui.opening);
    close_field_overlays(&ui.field);
    fdps_opening_scene_close(ui.field.scene);
    fd_vga_core_close(&ui.field.view);
    fdps_session_close(&ui.session);
    fd2_audio_destroy(ui.cd.audio);
    close_original_title(ui.title);
    fdps_disc_close(&ui.disc);
    SDL_DestroyRenderer(ui.renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    return status;
}

int main(int argc, char **argv) {
    if (argc >= 5 && (!SDL_strcmp(argv[2], "tavern-save") || !SDL_strcmp(argv[2], "first-tavern"))) {
        char extra;
        if (sscanf(argv[3], "%d,%d,%d,%d%c", &save_clock.month, &save_clock.day, &save_clock.hour,
                   &save_clock.minute, &extra) != 4 || save_clock.month < 1 || save_clock.month > 12 ||
            save_clock.day < 1 || save_clock.day > 31 || (unsigned)save_clock.hour >= 24 ||
            (unsigned)save_clock.minute >= 60) return 1;
        return replay_scene(argv[1], 0, false, !SDL_strcmp(argv[2], "tavern-save") ? "shop" : argv[2],
                            argc - 4, argv + 4);
    }
    if (argc == 3 && !SDL_strcmp(argv[2], "chapter")) return compare_scene(argv[1], NULL);
    if (argc == 4 && !SDL_strcmp(argv[2], "revive")) return compare_scene(argv[1], argv[3]);
    if (argc >= 4 && (!SDL_strcmp(argv[2], "shop") || !SDL_strcmp(argv[2], "chest") || !SDL_strcmp(argv[2], "battle") ||
                      !SDL_strcmp(argv[2], "tavern-chapter") ||
                      !SDL_strcmp(argv[2], "title-load-cancel") ||
                      !SDL_strcmp(argv[2], "duel") || !SDL_strcmp(argv[2], "cures") || !SDL_strcmp(argv[2], "item-ray") ||
                      !SDL_strcmp(argv[2], "drop") || !SDL_strcmp(argv[2], "move-back") || !SDL_strcmp(argv[2], "map-spell") ||
                      !SDL_strcmp(argv[2], "spell-list") || !SDL_strcmp(argv[2], "first-save") ||
                      !SDL_strcmp(argv[2], "defeat") || !SDL_strcmp(argv[2], "defeat-continue") ||
                      !SDL_strcmp(argv[2], "disc-switch-1") || !SDL_strcmp(argv[2], "disc-switch-2") ||
                      !SDL_strcmp(argv[2], "disc-empty-1") ||
                      !SDL_strcmp(argv[2], "field-reload") || !SDL_strcmp(argv[2], "opening") || !SDL_strcmp(argv[2], "opening-2") ||
                      !SDL_strcmp(argv[2], "handoff") || !SDL_strcmp(argv[2], "ending") ||
                      !SDL_strcmp(argv[2], "ending-short") || !SDL_strcmp(argv[2], "ending-return") ||
                      !SDL_strcmp(argv[2], "awards") ||
                      !SDL_strcmp(argv[2], "battle-exit") || !SDL_strcmp(argv[2], "tavern-quit") ||
                      !SDL_strcmp(argv[2], "church-rank") || !SDL_strcmp(argv[2], "store-late") ||
                      !SDL_strcmp(argv[2], "shop-preview")))
        return replay_scene(argv[1], 0, false, argv[2], argc - 3, argv + 3);
    if ((argc == 3 || argc == 4) && !SDL_strcmp(argv[2], "demo"))
        return replay_scene(argv[1], argc == 4 ? (unsigned)SDL_atoi(argv[3]) : 0, argc == 4, NULL, 0, NULL);
    if (argc >= 4 && (!SDL_strcmp(argv[2], "title") || !SDL_strcmp(argv[2], "title-exit")))
        return replay_title(argc, argv);
    if (argc != 2) return 1;
    if (!SDL_strcmp(argv[1], "render_reset")) return check_render_reset();
    if (!SDL_strcmp(argv[1], "terrain_timing")) return check_terrain_timing();
    if (!SDL_strcmp(argv[1], "story_focus")) return check_story_focus();
    if (!SDL_strcmp(argv[1], "defeat_actions")) return check_defeat_actions();
    if (!SDL_strcmp(argv[1], "strike_hp")) return check_strike_hp();
    if (!SDL_strcmp(argv[1], "popup_edges")) return check_popup_edges();
    if (!SDL_strcmp(argv[1], "walk_keys")) return check_walk_keys();
    if (!SDL_strcmp(argv[1], "reload_icons")) return check_reload_icons();
    if (!SDL_strcmp(argv[1], "inventory_menu")) return check_inventory_menu();
    return 1;
}
