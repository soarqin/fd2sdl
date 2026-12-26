/* 从同一桌面入口验证渲染重置、地形时序和菜单操作。 */
#include "fdps/launcher.c"
#include "replay.h"
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FDPS %s:%d: %s (%s)\n", __func__, __LINE__, #expr, SDL_GetError()); \
    goto done; \
} } while (0)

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

/* 战场和商店都用原槽号。酒馆存档不可读时保留名册和命令选择。 */
static int check_inventory_menu(void) {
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
    }
    CHECK(ui.result == DESKTOP_CLOSED);
    status = 0;
done:
    close_original_title(ui.title);
    fdps_disc_close(&ui.disc);
    return replay_close() ? status : 1;
}

int main(int argc, char **argv) {
    if (argc >= 4 && !SDL_strcmp(argv[2], "title")) return replay_title(argc, argv);
    if (argc != 2) return 1;
    if (!SDL_strcmp(argv[1], "render_reset")) return check_render_reset();
    if (!SDL_strcmp(argv[1], "terrain_timing")) return check_terrain_timing();
    if (!SDL_strcmp(argv[1], "inventory_menu")) return check_inventory_menu();
    return 1;
}
