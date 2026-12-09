#include "common/fs/asset_io.h"
#include "fdps/opening_scene.h"
#include "fdps/field_rng.h"
#include "fdps/media.h"
#include "fdps/session.h"
#include "fdps/vfs.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>

static bool match_units(const char *directory, const char *name, const fdps_saved_unit *units,
                        unsigned count, bool roster) {
    if (!directory) return true;
    char *path = NULL;
    if (SDL_asprintf(&path, "%s/%s.BIN", directory, name) < 0) return false;
    FILE *file = fd2_open_read(path);
    SDL_free(path);
    if (!file) return SDL_SetError("Missing original %s dump", name);
    bool ok = true;
    for (unsigned i = 0; ok && i < count; ++i) {
        uint8_t reference[sizeof(fdps_saved_unit)];
        if (fread(reference, 1, sizeof(reference), file) != sizeof(reference)) {
            ok = SDL_SetError("Short original %s dump", name);
            break;
        }
        const uint8_t *actual = (const uint8_t *)&units[i];
        for (unsigned at = 0; at < sizeof(reference); ++at) {
            /* 依据 sub_23BC0 / sub_232B0 的写入范围，排除未初始化的堆字节。 */
            bool unused = (at >= 0x28 && at <= 0x30) || (at == 0x0d && (reference[0x0c] & 0x80));
            if (roster) unused |= at < 5;
            if (roster || (i == 0 && !reference[8]))
                unused |= at == 0x17 || at == 0x19 || (at >= 0x32 && at <= 0x36) || at == 0x3d;
            if (!unused && reference[at] != actual[at]) {
                ok = SDL_SetError("%s actor %u byte 0x%02x differs: actual %u, original %u",
                                  name, i, at, actual[at], reference[at]);
                break;
            }
        }
    }
    if (ok && fgetc(file) != EOF) ok = SDL_SetError("Extra original %s actor records", name);
    fclose(file);
    return ok;
}

static bool read_frame(const char *directory, const char *name, uint8_t *pixels) {
    char *path = NULL;
    if (SDL_asprintf(&path, "%s/%s-VRAM.BIN", directory, name) < 0) return false;
    FILE *file = fd2_open_read(path);
    SDL_free(path);
    if (!file) return SDL_SetError("Missing original %s frame", name);
    const bool complete = fread(pixels, 1, VGA_W * VGA_H, file) == VGA_W * VGA_H && fgetc(file) == EOF;
    fclose(file);
    return complete || SDL_SetError("Invalid original %s frame length", name);
}

static unsigned different_indices(const uint8_t *reference, const uint8_t *pixels) {
    unsigned differences = 0;
    for (size_t i = 0; i < VGA_W * VGA_H; ++i) differences += reference[i] != pixels[i];
    return differences;
}

static bool match_first_image(const char *directory, const uint8_t *pixels) {
    if (!directory) return true;
    uint8_t reference[VGA_W * VGA_H];
    if (!read_frame(directory, "FIRST-DIALOGUE-0", reference)) return false;
    unsigned differences = different_indices(reference, pixels);
    if (differences) return SDL_SetError("First dialogue: %u of %zu palette indices differ", differences, sizeof(reference));
    printf("First dialogue: 0 of %zu palette indices differ from DOSBox-X VGA dump\n", sizeof(reference));
    return true;
}

static bool match_dialogue_50(fdps_opening_scene *scene, fdps_opening_view view, const char *directory) {
    uint8_t pixels[VGA_W * VGA_H], reference[sizeof(pixels)];
    if (!read_frame(directory, "PROLOGUE-PAGE-50-0", reference)) return false;
    unsigned best = sizeof(pixels);
    /* 等待图标和地形采用不同周期，检查共同循环内的实际相位。 */
    for (unsigned tick = 0; tick < 48; ++tick) {
        fdps_opening_frame_time time = {tick, tick, ((tick / 4u) & 1u) != 0};
        if (!fdps_opening_scene_draw(scene, view, time, NULL, NULL, pixels)) return false;
        unsigned differences = different_indices(reference, pixels);
        if (differences < best) best = differences;
        if (!differences) {
            printf("Dialogue 50: 0 of %zu palette indices differ at tick %u\n", sizeof(reference), tick);
            return true;
        }
    }
    return SDL_SetError("Dialogue 50: %u of %zu palette indices differ at the closest phase", best, sizeof(reference));
}

static bool match_field(fdps_opening_scene *scene, const fdps_session *session, const char *directory, const char *name) {
    uint8_t pixels[VGA_W * VGA_H];
    if (!directory) return fdps_opening_scene_draw_field(scene, session, (fdps_opening_frame_time){0}, NULL, pixels);
    uint8_t reference[sizeof(pixels)];
    if (!read_frame(directory, name, reference)) return false;
    unsigned best = sizeof(pixels);
    /* 小像使用原始时钟，地图单位与双帧图块各有计数。比较完整画面。 */
    for (unsigned alternate = 0; alternate < 2; ++alternate) {
        for (unsigned clock = 0; clock < 16; clock += 4) {
            for (unsigned actor = 0; actor < 16; actor += 4) {
                fdps_opening_frame_time time = {clock, actor, alternate != 0};
                if (!fdps_opening_scene_draw_field(scene, session, time, NULL, pixels)) return false;
                const unsigned differences = different_indices(reference, pixels);
                if (!differences) {
                    printf("%s: 0 of %zu palette indices differ (clock %u, actor %u, tile %u)\n",
                           name, sizeof(reference), clock, actor, alternate);
                    return true;
                }
                if (differences < best) best = differences;
            }
        }
    }
    return SDL_SetError("%s: %u of %zu palette indices differ at the closest phase", name, best, sizeof(reference));
}

static bool check_clock(fdps_opening_scene *scene) {
    const fdps_opening_frame_time expected[] = {{0, 0, false}, {1, 1, false}, {4, 2, false}, {5, 3, true},
                                                {5, 3, true}, {17, 4, false}, {18, 5, false}};
    for (unsigned i = 0; i < SDL_arraysize(expected); ++i) {
        const fdps_opening_frame_time time = fdps_opening_scene_tick(scene, expected[i].clock);
        if (time.clock != expected[i].clock || time.actor_steps != expected[i].actor_steps ||
            time.alternate_tiles != expected[i].alternate_tiles)
            return SDL_SetError("Scene animation counters differ at tick %u", expected[i].clock);
    }
    return true;
}

static bool check_field_palette(const fdps_disc *disc) {
    /* 逐组从安装程序的三个分量表取前 count 项并交错后的校验值。 */
    static const struct { unsigned stage, first, count; uint32_t crc; } tables[] = {
        { 0, 240,  5, 0x4d14c7d4u}, { 2, 240, 15, 0x97926214u}, { 8, 246,  9, 0xb1d7bc7eu},
        {20, 240, 15, 0x9840dfa4u}, {21, 248,  7, 0x92bafbddu}, {22, 240, 15, 0x43811ddeu},
        {23, 240, 11, 0xae29bc21u}, {26, 240,  5, 0x4d14c7d4u}, {27, 245, 10, 0x7162e2eeu},
        {28, 245, 10, 0x7162e2eeu}, {29, 240, 15, 0x3e3ff2c0u}
    };
    fdps_media_program program = {0};
    if (!fdps_media_load_program(disc, &program)) return SDL_SetError("Cannot read original terrain DAC tables");
    /* 原版首战在 DAC 计数 8 时读到的 F0–F4 色值。 */
    static const uint8_t reference[] = {49, 51, 58, 51, 54, 59, 55, 57, 60, 59, 60, 62, 55, 57, 60};
    uint8_t palette[VGA_PALETTE_SIZE], previous[sizeof(palette)];
    SDL_memset(previous, 0xff, sizeof(previous));
    for (size_t i = 0; i < SDL_arraysize(tables); ++i) {
        const unsigned stage = tables[i].stage;
        const size_t start = 3u * tables[i].first, length = 3u * tables[i].count, end = start + length;
        SDL_memcpy(palette, previous, sizeof(palette));
        fdps_media_terrain_palette(&program, stage, 0, palette);
        if (SDL_crc32(0, palette + start, length) != tables[i].crc ||
            SDL_memcmp(palette, previous, start) || SDL_memcmp(palette + end, previous + end, sizeof(palette) - end))
            return SDL_SetError("Stage %u terrain DAC differs from the installed table", stage);
    }
    fdps_terrain_clock terrain = {.clock = 10, .phase = 7};
    if (!fdps_media_cycle_terrain(&program, 0, 11, &terrain, palette) || terrain.phase != 8 ||
        SDL_memcmp(palette + 240 * 3, reference, sizeof(reference)))
        return SDL_SetError("First field DAC differs from original phase 8");
    SDL_memcpy(previous, palette, sizeof(previous));
    if (fdps_media_cycle_terrain(&program, 0, 11, &terrain, palette) ||
        fdps_media_cycle_terrain(&program, 18, 120, &terrain, palette) || terrain.clock != 120 ||
        fdps_media_cycle_terrain(&program, 27, 120, &terrain, palette) || terrain.phase != 8 ||
        SDL_memcmp(palette, previous, sizeof(palette)))
        return SDL_SetError("Terrain DAC advanced twice or changed on an inactive stage");
    if (!fdps_media_cycle_terrain(&program, 27, 121, &terrain, palette) || terrain.phase != 9 ||
        !fdps_media_cycle_terrain(&program, 28, 200, &terrain, palette) || terrain.phase != 10 ||
        !fdps_media_cycle_terrain(&program, 29, 201, &terrain, palette) || terrain.phase != 11)
        return SDL_SetError("Terrain DAC phase did not carry across stages");
    terrain.phase = 59;
    if (!fdps_media_cycle_terrain(&program, 29, 202, &terrain, palette) || terrain.phase != 0)
        return SDL_SetError("Final field DAC did not wrap");
    printf("Terrain DAC: %zu original stage palettes, exact ranges, shared clock and phase\n", SDL_arraysize(tables));
    return true;
}

static bool check_resume_backdrop(fdps_opening_scene *scene, const fdps_session *session) {
    const fdps_saved_active_header *header = &session->active.snapshot.header;
    fdps_field_view view = {.mode = FDPS_FIELD_HUD, .camera_x = header->camera.x * FDPS_TILE_PREVIEW_SIDE,
                            .camera_y = header->camera.y * FDPS_TILE_PREVIEW_SIDE};
    const fdps_opening_frame_time time = {0};
    uint8_t frozen[VGA_W * VGA_H], pixels[VGA_W * VGA_H];
    if (!fdps_opening_scene_draw_field(scene, session, time, &view, frozen)) return false;
    view.mode = FDPS_FIELD_PHASE;
    if (!fdps_opening_scene_draw_field(scene, session, time, &view, pixels)) return false;
    if (!SDL_memcmp(frozen, pixels, sizeof(frozen))) return SDL_SetError("Resume banner lost the saved terrain panel");

    view.mode = FDPS_FIELD_FREE;
    if (!fdps_opening_scene_draw_field(scene, session, time, &view, pixels)) return false;
    const int left = 4 + header->cursor.x * FDPS_TILE_PREVIEW_SIDE - view.camera_x;
    const int top = 4 + header->cursor.y * FDPS_TILE_PREVIEW_SIDE - view.camera_y;
    unsigned differences = 0;
    for (int y = 0; y < VGA_H; ++y) {
        for (int x = 0; x < VGA_W; ++x) {
            if (frozen[y * VGA_W + x] == pixels[y * VGA_W + x]) continue;
            if (x < left || x >= left + FDPS_TILE_PREVIEW_SIDE || y < top || y >= top + FDPS_TILE_PREVIEW_SIDE)
                return SDL_SetError("Resume banner changed the restored field outside the cursor");
            ++differences;
        }
    }
    if (!differences) return SDL_SetError("Resume banner retained the field cursor");
    puts("Resume banner: terrain panel and restored field retained while the cursor is hidden");
    return true;
}

static void follow_field_cursor(fdps_session *session) {
    fdps_saved_active_header *header = &session->active.snapshot.header;
    int x = header->camera.x * FDPS_TILE_PREVIEW_SIDE, y = header->camera.y * FDPS_TILE_PREVIEW_SIDE;
    fdps_field_follow_cursor(&session->active.layers[0], header->cursor, &x, &y);
    header->camera = (fdps_saved_cell){(uint8_t)(x / FDPS_TILE_PREVIEW_SIDE), (uint8_t)(y / FDPS_TILE_PREVIEW_SIDE)};
}

static bool field_cursor_path(fdps_opening_scene *scene, fdps_session *session, const char *directory,
                              const char *scroll) {
    const fdps_saved_active_header *header = &session->active.snapshot.header;
    if (directory && !match_field(scene, session, directory, "FIELD-ENTRY-0")) return false;
    if (!fdps_session_move_cursor(session, 1, 0)) return SDL_SetError("First field cannot move right");
    follow_field_cursor(session);
    if (header->cursor.x != 17 || header->cursor.y != 16 || header->camera.x != 8 || header->camera.y != 10)
        return SDL_SetError("First field state differs after Right");
    if (!match_field(scene, session, directory, "FIELD-RIGHT-0")) return false;
    if (!fdps_session_move_cursor(session, 0, 1)) return SDL_SetError("First field cannot move down");
    follow_field_cursor(session);
    if (header->cursor.x != 17 || header->cursor.y != 17 || header->camera.x != 8 || header->camera.y != 11)
        return SDL_SetError("First field state differs after Down");
    if (!match_field(scene, session, directory, "FIELD-DOWN-0")) return false;
    if (scroll) {
        char *path = NULL;
        if (SDL_asprintf(&path, "%s/dos/FDE.SAV", scroll) < 0) return false;
        const bool loaded = fdps_session_begin_load(session, path, 0) &&
                            fdps_session_commit(session, NULL, NULL) == FDPS_DISC_OK;
        SDL_free(path);
        if (!loaded) return false;
        if (header->show_terrain_info || header->cursor.x != 17 || header->cursor.y != 17 ||
            header->camera.x != 8 || header->camera.y != 11)
            return SDL_SetError("First field scroll reference did not restore the hidden terrain panel");
        if (!match_field(scene, session, scroll, "SCROLL-START-0")) return false;
    }
    /* 列差达到 12 才卷屏，来自 sub_2BAE0 @0x2bae0 的像素阈值 264。 */
    for (unsigned x = 18; x <= 20; ++x) {
        if (!fdps_session_move_cursor(session, 1, 0)) return SDL_SetError("First field cannot move right to %u", x);
        follow_field_cursor(session);
        if (header->cursor.x != x || header->camera.x != (x == 20 ? 9 : 8) || header->camera.y != 11)
            return SDL_SetError("First field horizontal scroll differs at column %u", x);
        if (scroll) {
            char name[16];
            SDL_snprintf(name, sizeof(name), "RIGHT-%u-0", x);
            if (!match_field(scene, session, scroll, name)) return false;
        }
    }
    return true;
}

static bool check_first_wait(fdps_session *session) {
    fdps_saved_unit *actor = &session->active.snapshot.actors[0];
    if (!fdps_session_begin_field_route(session)) return false;
    unsigned reachable = 0;
    const fdps_resume_layer *map = &session->active.layers[0];
    for (unsigned y = 0; y < map->height; ++y)
        for (unsigned x = 0; x < map->width; ++x) reachable += fdps_session_route_reachable(session, x, y);
    const fdps_saved_cell *route;
    static const fdps_saved_cell northwest[] = {{15, 15}, {16, 15}, {16, 16}};
    if (reachable != 39 || !fdps_session_move_cursor(session, -1, -1) ||
        fdps_session_route_cells(session, &route) != SDL_arraysize(northwest) ||
        SDL_memcmp(northwest, route, sizeof(northwest)))
        return SDL_SetError("First northwest route must walk north before west");
    if (!fdps_session_move_cursor(session, 5, 1) || fdps_session_can_commit_wait(session) ||
        !fdps_session_move_cursor(session, -3, 0) ||
        !fdps_session_can_commit_wait(session)) return SDL_SetError("Cannot select the first eastward route");
    fdps_session_face_route_actor(session, 3);
    fdps_session_cancel_route(session);
    fdps_saved_cell cursor = fdps_session_cursor(session);
    if (actor->cell.x != 16 || actor->cell.y != 16 || actor->bytes_03_04[0] != 3 ||
        cursor.x != 16 || cursor.y != 16 || (actor->flags & FDPS_SAVED_UNIT_ACTED))
        return SDL_SetError("Withdrawing the first move changed its origin or consumed its action");

    bool rested;
    const uint16_t maximum = fdps_save_unit_max_hp(actor);
    fdps_save_set_unit_hp(actor, (uint16_t)(maximum / 2));
    if (!fdps_session_begin_field_route(session) || !fdps_session_move_cursor(session, 1, 0) ||
        fdps_session_field_wait_recovers(session) ||
        !fdps_session_commit_field_wait(session, &rested) || rested || fdps_save_unit_hp(actor) != maximum / 2 ||
        actor->cell.x != 17 || actor->cell.y != 16 || !(actor->flags & FDPS_SAVED_UNIT_ACTED))
        return SDL_SetError("Waiting after a move did not commit the landing without HP recovery");
    actor->flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    if (!fdps_session_begin_field_route(session)) return false;
    const fdps_saved_unit before_rest = *actor;
    actor->poison_turns = 1;
    if (fdps_session_field_wait_recovers(session))
        return SDL_SetError("Waiting while poisoned scheduled a recovery frame");
    actor->poison_turns = before_rest.poison_turns;
    if (!fdps_session_field_wait_recovers(session) || SDL_memcmp(&before_rest, actor, sizeof(*actor)) ||
        !fdps_session_commit_field_wait(session, &rested) ||
        !rested || fdps_save_unit_hp(actor) != maximum / 2 + maximum / 5 || !(actor->flags & FDPS_SAVED_UNIT_ACTED))
        return SDL_SetError("Stationary wait did not recover one fifth of maximum HP");
    session->rule_options.disable_rest_healing = 1;
    *actor = before_rest;
    if (!fdps_session_begin_field_route(session) || fdps_session_field_wait_recovers(session) ||
        !fdps_session_commit_field_wait(session, &rested) || rested || fdps_save_unit_hp(actor) != maximum / 2 ||
        !(actor->flags & FDPS_SAVED_UNIT_ACTED))
        return SDL_SetError("Disabling wait recovery must still commit the action");
    *actor = before_rest;
    unsigned slots[FDPS_SAVE_ACTOR_CAPACITY];
    const size_t count = fdps_session_field_round_rest_slots(session, slots);
    const unsigned actor_slot = (unsigned)(actor - session->active.snapshot.actors);
    for (size_t i = 0; i < count; ++i)
        if (slots[i] == actor_slot) fdps_session_apply_field_round_rest(session, &slots[i], 1);
    if (fdps_save_unit_hp(actor) != maximum / 2 + maximum / 5)
        return SDL_SetError("Wait recovery option must preserve round recovery");
    actor->flags |= FDPS_SAVED_UNIT_ACTED;
    session->rule_options.disable_rest_healing = 0;
    puts("First action: 39 reachable cells, northwest is north then west, rollback and stationary recovery matched");
    return true;
}

static bool commit_first_round_moves(fdps_session *session, unsigned side) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        if (!fdps_session_field_actor_ready(session, i, (uint8_t)side)) continue;
        if (!fdps_session_begin_field_ai(session, i, false, NULL)) return false;
        const fdps_saved_cell *path;
        const size_t length = fdps_session_route_cells(session, &path);
        if (!length) return SDL_SetError("Original first-round unit %u unexpectedly stayed inactive", i);
        if (i == 2) {
            static const fdps_saved_cell expected[] = {{17, 15}, {17, 14}, {16, 14}, {15, 14}, {14, 14}};
            if (length != SDL_arraysize(expected) || SDL_memcmp(path, expected, sizeof(expected)))
                return SDL_SetError("The ally should move east, east, east, then south");
        }
        if (length > 1) {
            const uint8_t facing = path[0].x > path[1].x ? 3 : path[0].x < path[1].x ? 1 :
                                   path[0].y > path[1].y ? 0 : 2;
            fdps_session_face_route_actor(session, facing);
        }
        bool rested;
        if (!fdps_session_commit_field_wait(session, &rested) || rested) return false;
    }
    return true;
}

static bool check_first_cure(fdps_session *session, fdps_opening_scene *scene) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    fdps_saved_unit *hero = &snapshot->actors[0], *ally = &snapshot->actors[2];
    const fdps_saved_unit before_hero = *hero, before_ally = *ally;
    fdps_item_parameters inventory[FDPS_SAVED_ITEM_SLOTS];
    uint8_t pixels[VGA_W * VGA_H] = {0};
    if (!fdps_resume_read_items(session->disc, hero, inventory) ||
        !fdps_opening_scene_inventory(scene, hero, inventory, 2)) return false;
    fdps_opening_scene_inventory_background(scene, pixels);
    if (!fdps_opening_scene_draw_inventory(scene, hero->icon_id, 4, 0, false, pixels) ||
        !fdps_opening_scene_draw_inventory(scene, hero->icon_id, 4, 0, true, pixels)) return false;

    /* 原版首轮沿 (16,16)→(15,14) 使用第三槽，能选中不同阵营的同盟。 */
    fdps_field_cure selection;
    if (!fdps_session_begin_field_route(session) || !fdps_session_move_cursor(session, -1, 0) ||
        !fdps_session_move_cursor(session, 0, -1) || !fdps_session_move_cursor(session, 0, -1) ||
        fdps_session_field_can_give(session) || fdps_session_begin_field_cure(session, 0) ||
        !fdps_session_begin_field_cure(session, 2) || fdps_session_target_count(session) != 2 ||
        fdps_session_select_target(session, 16, 16) || !fdps_session_select_target(session, 14, 14) ||
        !fdps_session_field_cure(session, &selection) || selection.slot != 2 || selection.id != 222 ||
        selection.target != 2 || selection.kind != FDPS_FIELD_CURE_POISON || !selection.had_status)
        return SDL_SetError("First antidote source, range or ally differs from the original");
    fdps_session_cancel_targets(session);
    if (fdps_session_commit_field_cure(session) || SDL_memcmp(hero, &before_hero, sizeof(*hero)) ||
        SDL_memcmp(ally, &before_ally, sizeof(*ally)) ||
        !fdps_session_begin_field_cure(session, 2) || !fdps_session_select_target(session, 14, 14))
        return SDL_SetError("Cancelling the cure altered the inventory, target or selected move");
    ally->flags |= FDPS_SAVED_UNIT_ABSENT;
    if (fdps_session_commit_field_cure(session) || SDL_memcmp(hero, &before_hero, sizeof(*hero)))
        return SDL_SetError("A vanished cure target consumed the inventory or committed the route");
    *ally = before_ally;
    if (!fdps_session_commit_field_cure(session)) return false;
    const fdps_saved_cell cursor = fdps_session_cursor(session);
    unsigned poison_damage;
    if (hero->cell.x != 15 || hero->cell.y != 14 || cursor.x != 15 || cursor.y != 14 ||
        hero->flags != FDPS_SAVED_UNIT_ACTED || fdps_save_unit_hp(ally) != 100 || ally->poison_turns ||
        SDL_memcmp(hero->items, before_hero.items, 2 * sizeof(hero->items[0])) ||
        SDL_memcmp(hero->items + 2, before_hero.items + 3, 5 * sizeof(hero->items[0])) ||
        hero->items[7].flags != FDPS_SAVED_ITEM_EMPTY || hero->items[7].id != before_hero.items[7].id ||
        !fdps_session_field_round_ready(session) || fdps_session_field_poison(session, 2, 1, &poison_damage))
        return SDL_SetError("Antidote did not preserve HP, compact the source slot or finish the action");
    puts("First field item: original inventory, ally targeting, cancellation and slot compaction, poison 11 -> 0, HP 100");
    return true;
}

static bool check_first_hp_recovery(fdps_session *session) {
    fdps_saved_unit *hero = &session->active.snapshot.actors[0];
    const unsigned max_hp = fdps_save_unit_max_hp(hero);
    const uint32_t seed = UINT32_C(3810069260), next = UINT32_C(3931081813);
    fdps_save_set_unit_hp(hero, (uint16_t)(max_hp - 1));
    hero->items[2] = (fdps_saved_item){.id = 180};
    const fdps_saved_unit before = *hero;
    const fdps_saved_cell cell = hero->cell;
    fdps_field_cure selection;
    unsigned amount;
    if (!fdps_session_begin_field_route(session) || !fdps_session_begin_field_cure(session, 2) ||
        !fdps_session_select_target(session, cell.x, cell.y) || !fdps_session_field_cure(session, &selection) ||
        selection.kind != FDPS_FIELD_CURE_HP || selection.target || selection.slot != 2 || selection.id != 180)
        return SDL_SetError("Cannot select the field herb and target the hero");
    session->field_random_state = seed;
    fdps_session_cancel_targets(session);
    if (fdps_session_apply_field_hp_recovery(session, &amount) || session->field_random_state != seed ||
        SDL_memcmp(hero, &before, sizeof(*hero))) return SDL_SetError("Cancelling the herb changed the field state");
    if (!fdps_session_begin_field_cure(session, 2) || !fdps_session_select_target(session, cell.x, cell.y) ||
        fdps_session_commit_field_cure(session) || !fdps_session_apply_field_hp_recovery(session, &amount) ||
        amount != 45 || fdps_save_unit_hp(hero) != max_hp || hero->items[2].id != 180 ||
        hero->flags != before.flags || fdps_session_can_save(session, 0) ||
        fdps_session_apply_field_hp_recovery(session, &amount) || session->field_random_state != next)
        return SDL_SetError("The field herb did not apply one capped recovery before consumption");
    fdps_session_cancel_targets(session);
    if (!fdps_session_commit_field_cure(session) || !(hero->flags & FDPS_SAVED_UNIT_ACTED) ||
        SDL_memcmp(hero->items, before.items, 2 * sizeof(hero->items[0])) ||
        SDL_memcmp(hero->items + 2, before.items + 3, 5 * sizeof(hero->items[0])) ||
        hero->items[7].flags != FDPS_SAVED_ITEM_EMPTY || hero->items[7].id != before.items[7].id ||
        hero->experience != before.experience || session->field_random_state != next)
        return SDL_SetError("The field herb did not finish the action and consume only its selected slot");
    puts("First field herb: cancelled unchanged, one roll of 45, capped HP, deferred consumption, no experience award");
    return true;
}

static bool check_first_ai_herb(fdps_session *session) {
    const unsigned index = 14;
    fdps_saved_unit *actor = &session->active.snapshot.actors[index];
    const uint16_t maximum = fdps_save_unit_max_hp(actor);
    fdps_save_set_unit_hp(actor, maximum);
    const fdps_saved_unit healthy = *actor;
    const uint32_t random = session->field_random_state;
    uint64_t work;
    if (!fdps_session_begin_field_ai(session, index, true, &work) || !work ||
        fdps_session_route_cells(session, NULL) || SDL_memcmp(actor, &healthy, sizeof(healthy)) ||
        session->field_random_state != random)
        return SDL_SetError("A healthy first-battle opponent must score its herb without changing state or preparing an action");
    fdps_save_set_unit_hp(actor, 2);
    const fdps_saved_unit before = *actor;
    fdps_field_cure cure;
    if (!fdps_session_begin_field_ai(session, index, true, NULL) || !fdps_session_field_cure(session, &cure) ||
        cure.kind != FDPS_FIELD_CURE_HP || cure.id != 180 || cure.slot != 2 || cure.target != index ||
        fdps_session_route_cells(session, NULL) != 1)
        return SDL_SetError("The wounded first-battle opponent did not prepare a stationary herb action");
    unsigned amount;
    session->field_random_state = UINT32_C(1608860600);
    if (!fdps_session_apply_field_hp_recovery(session, &amount) || amount != 46 ||
        fdps_save_unit_hp(actor) != maximum || !fdps_session_commit_field_cure(session) ||
        actor->flags != (before.flags | FDPS_SAVED_UNIT_ACTED) ||
        SDL_memcmp(&actor->cell, &before.cell, sizeof(actor->cell)) || actor->items[2].id == 180 ||
        actor->experience != before.experience || fdps_session_field_actor_ready(session, index, actor->side))
        return SDL_SetError("The priority herb did not consume the item and finish the opponent's action");
    puts("First enemy herb: healthy skips priority, wounded uses slot 3 in place, consumes it and finishes action");
    return true;
}

static bool check_adjacent_pursuit(fdps_session *session) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    /* 原版首关第 5 回合：近战无有效伤害，经同阵营单位所在格抵达同距的北侧。 */
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i)
        if (i != 0 && i != 2 && i != 4 && i != 8) snapshot->actors[i].flags |= FDPS_SAVED_UNIT_ABSENT;
    snapshot->actors[0].cell = (fdps_saved_cell){15, 18};
    snapshot->actors[2].cell = (fdps_saved_cell){16, 11};
    snapshot->actors[4].cell = (fdps_saved_cell){15, 11};
    snapshot->actors[8].cell = (fdps_saved_cell){15, 10};
    static const fdps_saved_cell expected[] = {{16, 10}, {15, 10}, {15, 11}};
    const fdps_saved_cell *path;
    uint64_t scoring_ns;
    if (!fdps_session_begin_field_ai(session, 4, false, &scoring_ns) || fdps_session_target_count(session) ||
        fdps_session_route_cells(session, &path) != SDL_arraysize(expected) || SDL_memcmp(path, expected, sizeof(expected)))
        return SDL_SetError("The original pursuit should keep the occupied goal and choose its north neighbor");
    if (!scoring_ns || !fdps_session_take_field_pursuit_work(session) || fdps_session_take_field_pursuit_work(session))
        return SDL_SetError("Pursuit route work must be separate from scoring and scheduled once");
    puts("Adjacent original AI pursuit: movement through ally, north-side landing, separate scoring and route work");
    return true;
}

static bool check_first_round(fdps_session *session) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    bool rested;
    if (fdps_session_field_round_ready(session) || !fdps_session_begin_field_route(session) ||
        !fdps_session_move_cursor(session, 1, 0) || !fdps_session_commit_field_wait(session, &rested) ||
        !fdps_session_field_round_ready(session))
        return SDL_SetError("First handoff should start after the hero waits");
    unsigned damage = UINT_MAX;
    if (fdps_session_field_poison(session, 2, 0, &damage) || damage != UINT_MAX ||
        !fdps_session_field_poison(session, 2, 1, &damage) || damage != 96)
        return SDL_SetError("The ally's poison belongs to the first faction phase");
    fdps_session_apply_field_poison(session, 2, damage);
    if (fdps_save_unit_hp(&snapshot->actors[2]) != 4 || snapshot->actors[2].poison_turns != 11 ||
        !fdps_session_finish_field_status(session, 1) || snapshot->actors[2].poison_turns != 10 ||
        !commit_first_round_moves(session, 1))
        return SDL_SetError("The ally should lose 96 HP before moving with poison duration 10");
    if (!(snapshot->actors[2].flags & FDPS_SAVED_UNIT_ACTED) || !(snapshot->actors[0].flags & FDPS_SAVED_UNIT_ACTED))
        return SDL_SetError("The enemy banner should begin before clearing the action flags");
    fdps_session_clear_field_actions(session);
    if (!fdps_session_finish_field_status(session, 0) || !commit_first_round_moves(session, 0)) return false;
    ++snapshot->header.turn;
    fdps_session_clear_field_actions(session);
    if (!fdps_session_finish_field_status(session, FDPS_PLAYER_SIDE)) return false;
    /* 原版首关向东一格后待机，从第 1 回合自然进入第 2 回合时读出的格坐标。 */
    static const fdps_saved_cell expected[] = {
        {17,16}, {16,4}, {17,15}, {20,12}, {10,10}, {22,12}, {15,9}, {14,8}, {11,10}, {16,7},
        {13,3}, {21,11}, {13,8}, {15,8}, {15,10}, {16,10}, {14,9}, {10,0}, {12,2}, {18,1},
        {19,3}, {18,4}, {17,2}
    };
    for (unsigned i = 0; i < SDL_arraysize(expected); ++i) {
        const fdps_saved_unit *actor = &snapshot->actors[i];
        if (actor->cell.x != expected[i].x || actor->cell.y != expected[i].y || actor->flags & FDPS_SAVED_UNIT_ACTED)
            return SDL_SetError("Round 2 actor %u differs from the original cell or flags", i);
    }
    const fdps_saved_cell cursor = fdps_session_cursor(session);
    if (cursor.x != 17 || cursor.y != 16 || snapshot->header.turn != 2 || fdps_session_field_round_ready(session))
        return SDL_SetError("Round 2 should return control to the player");
    puts("First round: natural handoff, ally poison 96 HP, 23 original final cells, action flags and player cursor matched");

    fdps_saved_unit *ally = &snapshot->actors[2];
    unsigned fallen[FDPS_SAVE_ACTOR_CAPACITY];
    if (fdps_session_field_outcome(session) != FDPS_FIELD_UNRESOLVED ||
        !fdps_session_field_poison(session, 2, 1, &damage) || damage != 96)
        return SDL_SetError("Round 2 ally should still be alive at the start of the poison check");
    fdps_session_apply_field_poison(session, 2, damage);
    if (fdps_save_unit_hp(ally) || ally->flags != 0 || ally->poison_turns != 10 ||
        fdps_session_field_fallen(session, fallen) != 1 || fallen[0] != 2 ||
        fdps_session_field_outcome(session) != FDPS_FIELD_UNRESOLVED)
        return SDL_SetError("Poison must leave the ally on the map for the collapse sequence");
    fdps_session_remove_field_fallen(session, fallen, 1);
    if (ally->flags != FDPS_SAVED_UNIT_ABSENT || ally->bytes_03_04[0] || ally->poison_turns != 10 ||
        snapshot->header.turn != 2 || fdps_session_field_outcome(session) != FDPS_FIELD_ALLY_FALLEN)
        return SDL_SetError("The ally's removal must trigger defeat before status decay or turn advance");
    ally->flags = 0;
    snapshot->actors[0].flags = FDPS_SAVED_UNIT_ABSENT;
    if (fdps_session_field_outcome(session) != FDPS_FIELD_LEADER_FALLEN)
        return SDL_SetError("The leader's removal must trigger the loss without the ally's dialogue");
    puts("First field defeat: lethal poison, deferred removal and original loss gates");
    return true;
}

static const fdps_field_attack_timing first_attack_timing = {{25, 24}, 12}; /* ACT000 和 ACT079 的持续时钟。 */

static bool finish_field_encounter(fdps_session *session, const fdps_attack_animation *exchange) {
    if (exchange->experience) {
        uint8_t balance;
        if (!fdps_session_apply_field_growth(session, exchange->experience_actor, exchange->experience, &balance)) return false;
        session->active.snapshot.actors[exchange->experience_actor].experience = balance;
    }
    fdps_session_finish_field_attack(session);
    return true;
}

static bool check_first_attack(fdps_session *session, fdps_opening_scene *scene) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    fdps_saved_unit *attacker = &snapshot->actors[0], *defender = &snapshot->actors[3];
    const fdps_saved_cell target = {16, 15};
    if (fdps_session_actor_at(session, target.x, target.y) || fdps_save_unit_hp(attacker) != 56 ||
        fdps_save_unit_hp(defender) != 44 || defender->icon_id != 79)
        return SDL_SetError("First attack fixture differs from the observed unit records");
    defender->cell = target;
    const fdps_saved_unit before_attacker = *attacker, before_defender = *defender;
    if (!fdps_session_begin_field_route(session) || !fdps_session_begin_targets(session) ||
        fdps_session_target_count(session) != 1 || !fdps_session_attack_reachable(session, target.x, target.y) ||
        fdps_session_attack_reachable(session, attacker->cell.x, attacker->cell.y) ||
        fdps_session_select_target(session, attacker->cell.x, attacker->cell.y))
        return SDL_SetError("First attack targeting or displayed range differs");
    const uint32_t after_select = session->field_random_state;
    fdps_session_cancel_targets(session);
    if (session->field_random_state != after_select || SDL_memcmp(attacker, &before_attacker, sizeof(*attacker)) ||
        SDL_memcmp(defender, &before_defender, sizeof(*defender)) || !fdps_session_begin_targets(session))
        return SDL_SetError("Cancelling first attack changed state or lost the landing cell");

    /* 原版首战从 sub_196D0 @0x196d0 的首个 rand 调用前读取的状态。 */
    session->field_random_state = UINT32_C(4107687715);
    fdps_attack_animation exchange;
    uint64_t elapsed;
    if (!fdps_session_commit_field_attack(session, &first_attack_timing, &exchange, &elapsed)) return false;
    if (exchange.strikes != 1 || exchange.counterstrikes != 1 || exchange.experience != 54 ||
        exchange.experience_actor != 0 || exchange.loot_actor != 0 || elapsed != 36 ||
        attacker->experience != before_attacker.experience ||
        fdps_save_unit_hp(attacker) != 42 || fdps_save_unit_hp(defender) != 12 ||
        attacker->flags != before_attacker.flags || defender->flags != 0 ||
        fdps_session_can_save(session, 0) || fdps_session_begin_field_route(session))
        return SDL_SetError("First attack or counterattack differs from the observed exchange");
    if (!finish_field_encounter(session, &exchange) || attacker->experience != 54 ||
        attacker->flags != FDPS_SAVED_UNIT_ACTED)
        return SDL_SetError("The first attack must credit experience and mark its actor after the field reward");

    *attacker = before_attacker;
    *defender = before_defender;
    fdps_save_set_unit_hp(defender, 1);
    if (!fdps_session_begin_field_route(session) || !fdps_session_begin_targets(session)) return false;
    session->field_random_state = UINT32_C(4107687715);
    if (!fdps_session_commit_field_attack(session, &first_attack_timing, &exchange, &elapsed)) return false;
    if (exchange.strikes != 1 || exchange.counter || exchange.experience != 75 || elapsed ||
        fdps_save_unit_hp(attacker) != 56 || fdps_save_unit_hp(defender) || attacker->experience != before_attacker.experience ||
        attacker->flags != before_attacker.flags || defender->flags != 0)
        return SDL_SetError("First lethal attack differs from the observed exchange");
    unsigned fallen[FDPS_SAVE_ACTOR_CAPACITY];
    if (fdps_session_field_fallen(session, fallen) != 1 || fallen[0] != 3)
        return SDL_SetError("The defeated enemy must remain on the map until its collapse");
    fdps_saved_unit *item_enemy = &snapshot->actors[6];
    const fdps_saved_unit before_item_enemy = *item_enemy;
    fdps_save_set_unit_hp(item_enemy, 0);
    SDL_memcpy(defender->bytes_27_36 + 10, snapshot->actors[14].bytes_27_36 + 10, 3);
    fdps_field_loot loot[FDPS_SAVE_ACTOR_CAPACITY];
    if (fdps_session_field_loot(session, loot) != 2 ||
        loot[0].source != 3 || loot[0].kind != FDPS_FIELD_LOOT_FUNDS || loot[0].value != 500 ||
        loot[1].source != 6 || loot[1].kind != FDPS_FIELD_LOOT_ITEM || loot[1].value != 180)
        return SDL_SetError("Field loot must retain the fallen slots' original kinds, values, and order");
    const int16_t award_funds = loot[0].value;
    const unsigned award_item = (unsigned)loot[1].value;
    *item_enemy = before_item_enemy;
    fdps_session_remove_field_fallen(session, fallen, 1);
    if (defender->flags != FDPS_SAVED_UNIT_ABSENT || fdps_session_field_fallen(session, fallen) ||
        fdps_session_field_loot(session, loot))
        return SDL_SetError("The collapsed enemy must be removed once");
    const uint32_t funds = fdps_session_funds(session);
    if (fdps_session_can_save(session, 0) || !fdps_session_adjust_funds(session, award_funds) ||
        fdps_session_funds(session) != funds + 500)
        return SDL_SetError("Gold loot must update the active balance before the encounter can be saved");
    bool awarded;
    if (!fdps_session_award_item(session, exchange.loot_actor, award_item, true, &awarded) || !awarded)
        return SDL_SetError("Item loot must fill the first available slot");
    fdps_saved_item full[FDPS_SAVED_ITEM_SLOTS];
    for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i) {
        if (attacker->items[i].flags & FDPS_SAVED_ITEM_EMPTY)
            attacker->items[i] = (fdps_saved_item){.id = (uint8_t)award_item};
        full[i] = attacker->items[i];
    }
    fdps_item_parameters items[FDPS_SAVED_ITEM_SLOTS];
    if (!fdps_resume_read_items(session->disc, attacker, items) ||
        !fdps_opening_scene_inventory(scene, attacker, items, FDPS_SAVED_ITEM_SLOTS - 1)) return false;
    if (!fdps_session_award_item(session, exchange.loot_actor, award_item, true, &awarded) ||
        awarded || fdps_session_replace_field_loot(session, exchange.loot_actor, FDPS_SAVED_ITEM_SLOTS, award_item) ||
        SDL_memcmp(full, attacker->items, sizeof(full)) ||
        !fdps_session_replace_field_loot(session, exchange.loot_actor, 0, award_item) ||
        SDL_memcmp(full + 1, attacker->items, sizeof(full) - sizeof(*full)) ||
        attacker->items[FDPS_SAVED_ITEM_SLOTS - 1].flags ||
        attacker->items[FDPS_SAVED_ITEM_SLOTS - 1].id != award_item)
        return SDL_SetError("Full field inventory must preserve its slots until a valid replacement is confirmed");
    if (!finish_field_encounter(session, &exchange) || attacker->experience != 75 ||
        attacker->flags != FDPS_SAVED_UNIT_ACTED) return SDL_SetError("The lethal reward must be credited after collapse");
    puts("First field attack: range and cancellation, 32 damage / 14 counter / 54 XP, lethal 75 XP");
    puts("First field loot: slot order, single gold and item grant, full inventory and replacement");
    return true;
}

static bool check_first_computer_attack(fdps_session *session) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    fdps_saved_unit *ally = &snapshot->actors[2], *opponent = &snapshot->actors[3];
    fdps_saved_unit *player = &snapshot->actors[0], *enemy = &snapshot->actors[5];
    /* 原版受控首轮只移动敌人 3 和 5，装备、生命与阵营均来自正常开局。 */
    opponent->cell = (fdps_saved_cell){16, 15};
    enemy->cell = (fdps_saved_cell){16, 18};
    bool rested;
    unsigned poison;
    if (!fdps_session_begin_field_route(session) || !fdps_session_commit_field_wait(session, &rested) ||
        !fdps_session_field_poison(session, 2, 1, &poison)) return false;
    fdps_session_apply_field_poison(session, 2, poison);
    if (!fdps_session_finish_field_status(session, 1) || !fdps_session_begin_field_ai(session, 2, false, NULL)) return false;

    const fdps_saved_cell *path;
    const size_t length = fdps_session_route_cells(session, &path);
    const fdps_saved_unit *attacker, *defender;
    if (length != 3 || path[0].x != 16 || path[0].y != 14 ||
        !fdps_session_target_pair(session, &attacker, &defender) || attacker != ally || defender != opponent)
        return SDL_SetError("Original ally should attack unit 3 from (16,14)");

    const fdps_field_attack_timing timing = {{56, 24}, 12}; /* ACT012 和 ACT079。 */
    const uint32_t seed = UINT32_C(754839821);
    fdps_attack_animation exchange;
    uint64_t elapsed;
    session->field_random_state = seed;
    const fdps_saved_unit before_ally = *ally, before_opponent = *opponent;
    opponent->flags |= FDPS_SAVED_UNIT_ABSENT;
    if (fdps_session_commit_field_attack(session, &timing, &exchange, &elapsed) ||
        session->field_random_state != seed || SDL_memcmp(ally, &before_ally, sizeof(*ally)))
        return SDL_SetError("A vanished computer target consumed the route or random state");
    *opponent = before_opponent;
    if (!fdps_session_commit_field_attack(session, NULL, &exchange, &elapsed)) return false;
    if (ally->flags != before_ally.flags || ally->cell.x != 16 || ally->cell.y != 14 ||
        ally->bytes_03_04[0] != 0 || fdps_save_unit_hp(ally) != 4 || exchange.experience ||
        opponent->flags != 0 || fdps_save_unit_hp(opponent) ||
        exchange.strikes != 1 || exchange.hits[0][0].damage != 723 || exchange.counter || elapsed)
        return SDL_SetError("Computer ally attack differs from the original first-round result");
    unsigned fallen[FDPS_SAVE_ACTOR_CAPACITY];
    if (fdps_session_field_fallen(session, fallen) != 1 || fallen[0] != 3)
        return SDL_SetError("The ally attack must leave its target on the map for the collapse");
    fdps_session_remove_field_fallen(session, fallen, 1);
    if (!finish_field_encounter(session, &exchange) || ally->flags != FDPS_SAVED_UNIT_ACTED)
        return SDL_SetError("The ally is marked after the collapse even when there is no experience");
    fdps_session_clear_field_actions(session);
    fdps_combat_stats weak = fdps_save_unit_combat_stats(enemy);
    const fdps_combat_stats original = weak;
    weak.attack = 1;
    fdps_save_set_unit_combat_stats(enemy, weak);
    if (!fdps_session_begin_field_ai(session, 5, false, NULL) ||
        fdps_session_target_pair(session, &attacker, &defender))
        return SDL_SetError("Default AI must reject the low attack score");
    fdps_session_cancel_route(session);
    session->rule_options.ai_attack_high_defense = 1;
    if (!fdps_session_begin_field_ai(session, 5, false, NULL) ||
        !fdps_session_target_pair(session, &attacker, &defender) || attacker != enemy)
        return SDL_SetError("High-defense AI option did not admit the low-score target");
    fdps_session_cancel_route(session);
    session->rule_options.ai_attack_high_defense = 0;
    fdps_save_set_unit_combat_stats(enemy, original);
    if (!fdps_session_begin_field_ai(session, 5, false, NULL)) return false;
    if (fdps_session_route_cells(session, &path) != 2 || path[0].x != 16 || path[0].y != 17 ||
        !fdps_session_target_pair(session, &attacker, &defender) || attacker != enemy || defender != player)
        return SDL_SetError("Original enemy should attack unit 0 from (16,17)");
    const uint32_t first_roll = UINT32_C(2709240374);
    const fdps_saved_unit before_player = *player, before_enemy = *enemy;
    fdps_attack_hit hit;
    session->field_random_state = first_roll;
    bool counter_available;
    player->action_lock = 1;
    if (!fdps_session_field_counter_available(session, &counter_available) || counter_available)
        return SDL_SetError("An action-locked defender should not load a counterattack");
    player->action_lock = before_player.action_lock;
    if (!fdps_session_field_counter_available(session, &counter_available) || !counter_available ||
        session->field_random_state != first_roll)
        return SDL_SetError("Preparing an available counterattack must preserve the RNG");
    if (!fdps_session_begin_field_attack(session) || fdps_session_field_attack_next(session) != FDPS_FIELD_STRIKE)
        return SDL_SetError("Enemy must strike before the player counter");
    if (fdps_session_roll_field_attack(session, FDPS_FIELD_COUNTER, &hit) || session->field_random_state != first_roll)
        return SDL_SetError("An out-of-order counter consumed the attack RNG");
    if (!fdps_session_roll_field_attack(session, FDPS_FIELD_STRIKE, &hit) || hit.damage != 19 ||
        fdps_session_field_attack_next(session) != FDPS_FIELD_COUNTER)
        return SDL_SetError("Enemy first strike differs from the original");
    const uint32_t after_first_roll = session->field_random_state;
    if (fdps_session_commit_field_encounter(session, &exchange) || session->field_random_state != after_first_roll ||
        SDL_memcmp(player, &before_player, sizeof(*player)) || SDL_memcmp(enemy, &before_enemy, sizeof(*enemy)))
        return SDL_SetError("An unresolved counter committed battle state");
    /* 首战实录有 24 个动作时钟和 12 个收势时钟，首帧重合一个时钟。 */
    fdps_field_random_advance(&session->field_random_state, 24 + 12 - 1);
    if (!fdps_session_roll_field_attack(session, FDPS_FIELD_COUNTER, &hit) || hit.damage != 31 ||
        fdps_session_field_attack_next(session) != FDPS_FIELD_ATTACK_DONE ||
        !fdps_session_commit_field_encounter(session, &exchange))
        return SDL_SetError("Counter must sample the clock when it is presented");
    if (fdps_save_unit_hp(player) != 37 || player->experience || player->flags || exchange.experience_actor != 0 ||
        fdps_save_unit_hp(enemy) != 35 || enemy->experience != UINT8_MAX ||
        enemy->flags || enemy->bytes_03_04[0] != 2 || exchange.experience != 52 ||
        exchange.strikes != 1 || exchange.counterstrikes != 1 ||
        exchange.hits[0][0].damage != 19 || exchange.hits[1][0].damage != 31)
        return SDL_SetError("Enemy initiative or player counterexperience differs from the first-round original");
    const uint32_t after_attack = session->field_random_state;
    if (!finish_field_encounter(session, &exchange) || player->experience != 52 ||
        enemy->flags != FDPS_SAVED_UNIT_ACTED || session->field_random_state != after_attack)
        return SDL_SetError("A reward below the level threshold must not consume the growth RNG");
    puts("First computer attacks: ally 2 defeated unit 3, unit 5 attacked from (16,17), player counter gained 52 XP");
    return true;
}

static bool check_first_level(fdps_session *session, fdps_opening_scene *scene) {
    fdps_saved_unit *hero = &session->active.snapshot.actors[0];
    hero->experience = 70;
    fdps_save_set_unit_hp(hero, 6);
    const fdps_saved_unit before = *hero;
    /* 首关第 2 回合的原盘读档对照。sub_1E370 首次取数前读取的 Watcom 状态。 */
    const uint32_t seed = UINT32_C(1314232313);
    session->field_random_state = seed;
    uint8_t balance = UINT8_MAX;
    if (fdps_session_apply_field_growth(session, 0, 100, &balance) || session->field_random_state != seed ||
        SDL_memcmp(hero, &before, sizeof(before)) || balance != UINT8_MAX)
        return SDL_SetError("Invalid reward must preserve the unit and random state");
    if (!fdps_session_apply_field_growth(session, 0, 67, &balance)) return false;
    const fdps_base_stats base = fdps_save_unit_base_stats(hero);
    const fdps_combat_stats combat = fdps_save_unit_combat_stats(hero);
    if (hero->level != 2 || hero->experience != 70 || balance != 37 || fdps_save_unit_hp(hero) != 6 || fdps_save_unit_mp(hero) ||
        fdps_save_unit_max_hp(hero) != 65 || fdps_save_unit_max_mp(hero) != 3 ||
        base.attack != 23 || base.defense != 11 || base.accuracy != 7 ||
        combat.attack != 53 || combat.defense != 21 || combat.accuracy != 107 || combat.evasion != 7 ||
        session->field_random_state != UINT32_C(4050048330))
        return SDL_SetError("First level-up differs from original growth, resources, or remainder experience");
    uint8_t pixels[VGA_W * VGA_H];
    if (!fdps_opening_scene_draw_field(scene, session, (fdps_opening_frame_time){0}, NULL, pixels) ||
        !fdps_opening_scene_experience(scene, 144, 80, 67, 0, pixels) ||
        !fdps_opening_scene_prepare_level(scene, &before, hero) ||
        !fdps_opening_scene_draw_level(scene, hero->icon_id, 0, pixels)) return false;
    const fdps_saved_unit original_growth = *hero;
    const uint32_t original_rng = session->field_random_state;
    const fdps_base_stats initial = fdps_save_unit_base_stats(&before);
    /* 参照安装版 MISC.VFS/FRILEVUP.DAT 的首行。 */
    static const unsigned gains[][5] = {{6, 5, 3, 11, 4}, {5, 4, 2, 10, 3}, {4, 3, 2, 9, 3}};
    for (int mode = FD_GROWTH_MAX; mode <= FD_GROWTH_MIN; ++mode) {
        *hero = before;
        session->field_random_state = seed;
        session->rule_options.level_up_growth = mode;
        const unsigned *gain = gains[mode - FD_GROWTH_MAX];
        if (!fdps_session_apply_field_growth(session, 0, 67, &balance)) return false;
        const fdps_base_stats grown = fdps_save_unit_base_stats(hero);
        if (grown.attack != initial.attack + (int)gain[0] || grown.defense != initial.defense + (int)gain[1] ||
            grown.accuracy != initial.accuracy + (int)gain[2] ||
            fdps_save_unit_max_hp(hero) != fdps_save_unit_max_hp(&before) + gain[3] ||
            fdps_save_unit_max_mp(hero) != fdps_save_unit_max_mp(&before) + gain[4] ||
            fdps_save_unit_hp(hero) != 6 || fdps_save_unit_mp(hero) || hero->level != 2 ||
            session->field_random_state != seed || hero->experience != before.experience || balance != 37)
            return SDL_SetError("Fixed growth mode %d did not keep the field growth and RNG boundaries", mode);
    }
    *hero = original_growth;
    session->field_random_state = original_rng;
    session->rule_options.level_up_growth = FD_GROWTH_RANDOM;
    puts("First level-up: five original RNG draws, same base and derived stats, HP/MP unchanged");
    return true;
}

static unsigned read_fixed_sample_clock(void *userdata, unsigned raster_us) {
    (void)raster_us;
    return *(const unsigned *)userdata;
}

static unsigned read_victory_tile_clock(void *userdata, unsigned raster_us) {
    return 719u + (raster_us >= *(const unsigned *)userdata);
}

static bool check_victory_dialogue_tile(fdps_opening_scene *scene, fdps_opening_view view,
                                        fdps_opening_frame_time previous, uint8_t *pixels) {
    /* 原版 WIN00 第 11 页，M360.MPL (4,4) 的动画地形跨过时钟 720。 */
    static const uint8_t expected[][3][10] = {
        {{0x34, 0x23, 0x35, 0x31, 0x30, 0x30, 0x31, 0x33, 0x23, 0x35},
         {0x33, 0x33, 0x23, 0x37, 0x31, 0x31, 0x37, 0x23, 0x33, 0x33},
         {0x35, 0x2f, 0x2f, 0x35, 0x32, 0x34, 0x35, 0x2f, 0x2f, 0x35}},
        {{0x34, 0x23, 0x34, 0x31, 0x30, 0x30, 0x31, 0x33, 0x23, 0x35},
         {0x36, 0x23, 0x23, 0x23, 0x31, 0x31, 0x23, 0x23, 0x23, 0x36},
         {0x35, 0x25, 0x2f, 0x35, 0x32, 0x34, 0x35, 0x2f, 0x25, 0x35}},
    };
    fdps_opening_frame_time time = {.clock = 719, .actor_steps = 4};
    fdps_opening_scene_restore_time(scene, time, time.clock, time.clock);
    /* 同一地图上的 (4,4) 约在绘制开始后 8.48 ms 取值，分别在其前后推进时钟。 */
    unsigned boundaries_us[] = {8800, 8200};
    for (unsigned i = 0; i < SDL_arraysize(expected); ++i) {
        if (!fdps_opening_scene_draw_dialogue_timed(scene, view, time.clock, 0, FDPS_OPENING_DIALOGUE_TEXT,
                                                   read_victory_tile_clock, &boundaries_us[i], NULL, pixels)) return false;
        for (unsigned y = 0; y < SDL_arraysize(expected[i]); ++y)
            if (SDL_memcmp(pixels + (109 + y) * VGA_STRIDE + 104, expected[i][y], sizeof(expected[i][y])))
                return SDL_SetError("WIN00 page 11 terrain indices differ with tick at %u us", boundaries_us[i]);
    }
    fdps_opening_scene_restore_time(scene, previous, previous.clock, previous.clock);
    puts("WIN00 page 11: original terrain indices match with the timer transition before and after tile (4,4)");
    return true;
}

static bool check_victory_story(fdps_session *session, fdps_opening_scene *scene) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i)
        if (snapshot->actors[i].side == 0) fdps_save_set_unit_hp(&snapshot->actors[i], 0);
    fdps_active_snapshot victory;
    if (fdps_session_field_outcome(session) != FDPS_FIELD_UNRESOLVED || fdps_session_prepare_victory(session, &victory))
        return SDL_SetError("Victory must wait for the enemies to finish collapsing");
    unsigned fallen[FDPS_SAVE_ACTOR_CAPACITY];
    const size_t count = fdps_session_field_fallen(session, fallen);
    fdps_session_remove_field_fallen(session, fallen, count);
    fdps_saved_unit *hero = &snapshot->actors[0];
    fdps_save_set_unit_hp(hero, 1);
    fdps_save_set_unit_mp(hero, 0);
    hero->attack_boost = 5;
    hero->experience = 75;
    hero->flags |= FDPS_SAVED_UNIT_ACTED;
    if (fdps_session_field_outcome(session) != FDPS_FIELD_WON || !fdps_session_prepare_victory(session, &victory))
        return SDL_SetError("Last enemy removal must begin first victory");
    const fdps_saved_unit *member = &victory.roster[0];
    if (!(member->learned_spells[0] & 1) || member->attack_boost || member->flags || member->experience != 75 ||
        fdps_save_unit_hp(member) != fdps_save_unit_max_hp(member) ||
        fdps_save_unit_mp(member) != fdps_save_unit_max_mp(member) || fdps_save_unit_hp(hero) != 1 ||
        hero->attack_boost != 5 || hero->learned_spells[0] == member->learned_spells[0])
        return SDL_SetError("Victory roster must learn the spell and recover without modifying the battle");

    fdps_opening *story = fdps_opening_begin_victory(session->disc, &victory, 192, 240);
    if (!story) return false;
    static const unsigned maps[] = {0, 36, 41, 42, 43};
    unsigned seen = 1, pages = 0, clips = 0, music = 0;
    uint8_t pixels[VGA_W * VGA_H];
    fdps_opening_step step;
    bool ok = true;
    for (unsigned tick = 1; ok; ++tick) {
        if (!(ok = fdps_opening_next(story, &step))) break;
        fdps_opening_view view = fdps_opening_current(story);
        const unsigned stage = view.scene->snapshot.header.stage;
        if (stage != maps[seen - 1] && (seen >= SDL_arraysize(maps) || stage != maps[seen++])) {
            ok = SDL_SetError("Unexpected WIN00 map %u", stage);
            break;
        }
        unsigned clock = tick;
        if (step.kind == FDPS_OPENING_DIALOGUE) {
            ok = fdps_opening_scene_dialogue(scene, stage, step.value);
            while (ok) {
                fdps_opening_page_result page = fdps_opening_scene_next_page(scene, story, NULL);
                if (page == FDPS_OPENING_PAGE_DONE) break;
                if (page == FDPS_OPENING_PAGE_ERROR) { ok = false; break; }
                ++pages;
                fdps_opening_frame_time time = fdps_opening_scene_tick(scene, clock++);
                if (pages == 1) time.clock = 0;
                ok = fdps_opening_scene_draw(scene, fdps_opening_current(story), time, NULL, NULL, pixels);
                if (ok && pages == 1 && (pixels[181 * VGA_STRIDE + 289] != 27 ||
                                         pixels[182 * VGA_STRIDE + 287] != 111 ||
                                         pixels[182 * VGA_STRIDE + 288] != 111))
                    ok = SDL_SetError("WIN00 first dialogue arrow must overlay the glyph shadow");
                if (ok && pages == 11)
                    ok = check_victory_dialogue_tile(scene, fdps_opening_current(story), time, pixels);
            }
        } else if (step.kind == FDPS_OPENING_ANIMATION) ++clips;
        else if (step.kind == FDPS_OPENING_MUSIC) ++music;
        else if (step.kind == FDPS_OPENING_FINISHED) break;
        else if (step.kind == FDPS_OPENING_CHAPTER) ok = SDL_SetError("WIN00 must end at the village");
        else ok = fdps_opening_scene_draw(scene, view, fdps_opening_scene_tick(scene, clock), NULL, NULL, pixels);
    }
    if (ok && (seen != SDL_arraysize(maps) || pages != 61 || clips != 4 || music != 3))
        ok = SDL_SetError("WIN00 has %u maps, %u pages, %u clips and %u CD cues", seen, pages, clips, music);
    const fdps_active_snapshot *party = &fdps_opening_current(story).scene->snapshot;
    fdps_opening *second = ok ? fdps_opening_begin_second(session->disc, party) : NULL;
    if (ok) {
        const fdps_resume_state *state = second ? fdps_opening_current(second).scene : NULL;
        if (!state || state->snapshot.header.stage != 1 ||
            SDL_memcmp(&state->snapshot.roster[0], member, sizeof(*member)))
            ok = SDL_SetError("The second chapter must keep the restored roster and learned spell");
        else if (!fdps_opening_scene_load_village(scene) ||
                 !fdps_opening_scene_draw_village(scene, member->icon_id, (fdps_village_frame){.travel = 6, .zoom = 8},
                                                  pixels) ||
                 !fdps_opening_scene_draw_shop(scene, fdps_session_funds(session), 0, 8, 8, FDPS_SHOP_ITEM,
                                               true, false, pixels))
            ok = false;
        else {
            const fdps_opening_frame_time before = fdps_opening_scene_tick(scene, 1000);
            fdps_opening_scene_unload_village(scene);
            const fdps_opening_frame_time after = fdps_opening_scene_tick(scene, before.clock);
            if (before.actor_steps != after.actor_steps || before.alternate_tiles != after.alternate_tiles)
                ok = SDL_SetError("Leaving the village must preserve battlefield animation timing");
        }
    }
    fdps_opening_close(second);
    fdps_opening_close(story);
    if (ok) puts("First victory: original result gate, roster recovery, 61 dialogue pages, village and item shop");
    return ok;
}

static bool run(fdps_disc *disc, const char *initial, const char *battle, const char *fields, const char *scroll) {
    fdps_opening *custom = fdps_opening_begin(disc, false, false);
    if (!custom) return false;
    const fdps_saved_active_header options = fdps_opening_current(custom).scene->snapshot.header;
    fdps_opening_close(custom);
    if (options.battle_animations || options.show_terrain_info || !options.cd_music || !options.wave_effects)
        return SDL_SetError("New-game presentation options must leave the audio flags enabled");
    fdps_opening *opening = fdps_opening_begin(disc, true, true);
    if (!opening) return false;
    fdps_opening_scene *scene = fdps_opening_scene_create(disc);
    bool ok = false;
    if (!scene) goto done;
    const fdps_active_snapshot *snapshot = &fdps_opening_current(opening).scene->snapshot;
    if (snapshot->header.stage || snapshot->header.turn != 1 || snapshot->header.actor_count != 1 ||
        snapshot->header.roster_count != 1) {
        SDL_SetError("Invalid default opening state");
        goto done;
    }
    if (!match_units(initial, "INITIAL-ROSTER", snapshot->roster, 1, true) ||
        !match_units(initial, "BEFORE-SCRIPT-ACTORS", snapshot->actors, 1, false))
        goto done;
    unsigned dialogues = 0, pages = 0, animations = 0, music = 0, chapters = 0;
    unsigned maps = 0, last_stage = 0;
    const unsigned route[] = {32, 34, 35, 0};
    bool finished = false;
    for (unsigned frames = 0; frames < 100000; ++frames) {
        fdps_opening_step step;
        if (!fdps_opening_next(opening, &step)) goto done;
        fdps_opening_view view = fdps_opening_current(opening);
        snapshot = &view.scene->snapshot;
        const unsigned stage = snapshot->header.stage;
        if (stage != last_stage) {
            if (maps >= SDL_arraysize(route) || stage != route[maps++]) {
                SDL_SetError("Unexpected opening map %u in sequence", stage);
                goto done;
            }
            last_stage = stage;
        }
        if (!dialogues && step.kind == FDPS_OPENING_DIALOGUE) {
            if (stage != 32 || step.value != 9 || view.camera_x != 24 || view.camera_y != 72 ||
                snapshot->header.actor_count != 9) {
                SDL_SetError("First dialogue did not reach the reference scene");
                goto done;
            }
            if (!match_units(initial, "FIRST-DIALOGUE-ACTORS", snapshot->actors, 9, false)) goto done;
        }
        if (step.kind == FDPS_OPENING_DIALOGUE) {
            if (!fdps_opening_scene_dialogue(scene, stage, step.value)) goto done;
            fdps_opening_page_result page;
            while ((page = fdps_opening_scene_next_page(scene, opening, NULL)) == FDPS_OPENING_PAGE_READY) {
                uint8_t pixels[VGA_W * VGA_H];
                const unsigned tick = pages ? frames : 0;
                const fdps_opening_frame_time time = {tick, tick, ((tick / 4u) & 1u) != 0};
                if (!fdps_opening_scene_draw(scene, fdps_opening_current(opening), time, NULL, NULL, pixels) ||
                    (!pages && !match_first_image(initial, pixels)))
                    goto done;
                if (battle && pages == 49 && !match_dialogue_50(scene, fdps_opening_current(opening), battle)) goto done;
                ++pages;
            }
            if (page == FDPS_OPENING_PAGE_ERROR) goto done;
        }
        dialogues += step.kind == FDPS_OPENING_DIALOGUE;
        animations += step.kind == FDPS_OPENING_ANIMATION;
        music += step.kind == FDPS_OPENING_MUSIC;
        chapters += step.kind == FDPS_OPENING_CHAPTER;
        if (step.kind == FDPS_OPENING_FINISHED) {
            finished = true;
            break;
        }
    }
    if (!finished || maps != SDL_arraysize(route) || dialogues != 36 || pages != 113 ||
        animations != 16 || music != 8 || chapters != 1 ||
        snapshot->header.stage || snapshot->header.turn != 1 || snapshot->header.roster_count != 1 ||
        snapshot->header.actor_count != 23 || snapshot->header.cursor.x != 16 || snapshot->header.cursor.y != 16 ||
        snapshot->header.battle_animations != 1 || snapshot->header.show_terrain_info != 1 ||
        snapshot->header.cd_music != 1 || snapshot->header.wave_effects != 1 ||
        snapshot->actors[2].poison_turns != 11 || fdps_save_unit_hp(&snapshot->actors[2]) != 100) {
        SDL_SetError("First battle state or opening cue counts differ (%u dialogue calls, %u pages)", dialogues, pages);
        goto done;
    }
    if (!match_units(battle, "FIRST-CONTROLLABLE-FIELD-ACTORS", snapshot->actors, 23, false)) goto done;
    fdps_session session = {.disc = disc};
    ok = fdps_session_begin_active(&session, snapshot) && session.target_disc == 1 &&
         fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
         match_field(scene, &session, battle, "FIRST-CONTROLLABLE-FIELD-0") &&
         check_resume_backdrop(scene, &session) &&
         field_cursor_path(scene, &session, fields, scroll) && check_clock(scene) && check_field_palette(disc) &&
         fdps_session_begin_active(&session, snapshot) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
         check_first_wait(&session) &&
         fdps_session_begin_active(&session, snapshot) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
         check_first_cure(&session, scene) &&
         fdps_session_begin_active(&session, snapshot) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
         check_first_hp_recovery(&session) &&
         fdps_session_begin_active(&session, snapshot) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
         check_first_ai_herb(&session) &&
         fdps_session_begin_active(&session, snapshot) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
         check_adjacent_pursuit(&session) &&
         fdps_session_begin_active(&session, snapshot) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
         check_first_round(&session) &&
         fdps_session_begin_active(&session, snapshot) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
         check_first_attack(&session, scene) &&
         fdps_session_begin_active(&session, snapshot) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
         check_first_computer_attack(&session) &&
         fdps_session_begin_active(&session, snapshot) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
         check_first_level(&session, scene) && check_victory_story(&session, scene);
    fdps_session_close(&session);
    if (ok) {
        fdps_opening_view field = fdps_opening_current(opening);
        printf("Opening: 4 map transfers, 113 dialogue pages, 16 SAF cues, 8 CD cues, "
               "23 first-battle actors, cursor (16,16), camera pixels (%d,%d)%s\n",
               field.camera_x, field.camera_y, initial ? ", original records matched" : "");
    }
done:
    fdps_opening_scene_close(scene);
    fdps_opening_close(opening);
    return ok;
}

static bool match_attack_records(fdps_disc *disc, const char *save, const char *expected_path, uint32_t seed) {
    fdps_session session = {.disc = disc};
    bool ok = fdps_session_begin_load(&session, save, 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
              fdps_session_begin_field_route(&session) && fdps_session_begin_targets(&session);
    if (ok) {
        fdps_attack_animation animation;
        uint64_t elapsed;
        session.field_random_state = seed;
        ok = fdps_session_commit_field_attack(&session, &first_attack_timing, &animation, &elapsed);
        if (ok) {
            unsigned fallen[FDPS_SAVE_ACTOR_CAPACITY];
            const size_t count = fdps_session_field_fallen(&session, fallen);
            fdps_session_remove_field_fallen(&session, fallen, count);
            ok = finish_field_encounter(&session, &animation);
        }
    }
    if (ok && fdps_session_can_save(&session, 0)) ok = SDL_SetError("The active save must stay locked after acting");
    if (ok) {
        const fdps_active_snapshot *snapshot = &session.active.snapshot;
        const size_t length = snapshot->header.actor_count * sizeof(snapshot->actors[0]);
        const uint8_t *actual = (const uint8_t *)snapshot->actors;
        FILE *file = fd2_open_read(expected_path);
        if (!file) ok = SDL_SetError("Cannot read original battle records");
        else {
            for (size_t i = 0; ok && i < length; ++i) {
                const int expected = fgetc(file);
                if (expected != actual[i]) ok = SDL_SetError("Original battle record differs at byte %zu", i);
            }
            if (ok && fgetc(file) != EOF) ok = SDL_SetError("Extra original battle records");
            fclose(file);
        }
        if (ok) printf("First field attack: all %zu original actor bytes equal, active save locked after action\n", length);
    }
    fdps_session_close(&session);
    return ok;
}

static bool match_defeat_presentation(fdps_disc *disc, const char *save, const char *directory) {
    static const unsigned samples[] = {1, 2, 8, 15, 24, 31};
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_vfs index = {0};
    fdps_saf clip;
    uint8_t *bytes = NULL;
    SDL_IOStream *misc = NULL, *frames = NULL;
    uint8_t background[VGA_W * VGA_H], expected[sizeof(background)], pixels[sizeof(background)];
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !(scene = fdps_opening_scene_create(disc)) ||
        !fdps_opening_scene_draw_field(scene, &session, (fdps_opening_frame_time){0}, NULL, pixels) ||
        !read_frame(directory, "BEFORE-GAME-OVER", background))
        goto done;
    char *path = fdps_disc_hdd_path(disc, "MISC.VFS");
    if (path) misc = fd_open_asset(path);
    SDL_free(path);
    const fdps_vfs_entry *entry = misc && fdps_vfs_open(&index, misc) == 0 ? fdps_vfs_find(&index, "GAMEOVER.SAF") : NULL;
    if (!entry || (uint64_t)entry->offset + entry->size > LONG_MAX || !(bytes = SDL_malloc(entry->size)) ||
        SDL_SeekIO(misc, (long)entry->offset, SDL_IO_SEEK_SET) < 0 || SDL_ReadIO(misc, bytes, entry->size) != entry->size ||
        fdps_saf_open(&clip, bytes, entry->size) != 0) {
        SDL_SetError("Cannot read original GAMEOVER.SAF");
        goto done;
    }
    path = NULL;
    if (SDL_asprintf(&path, "%s/defeat-indexed.bin", directory) >= 0) frames = fd_open_asset(path);
    SDL_free(path);
    if (!frames) {
        SDL_SetError("Cannot read original defeat frame samples");
        goto done;
    }
    if (clip.info.entries[FDPS_SAF_FRAMES] != 32 || SDL_SeekIO(frames, 0, SDL_IO_SEEK_END) < 0) {
        SDL_SetError("Cannot determine original defeat frame coverage");
        goto done;
    }
    const Sint64 length = SDL_TellIO(frames);
    const bool continuous = length == 47 * (long)sizeof(pixels);
    const size_t saf_samples = continuous ? clip.info.entries[FDPS_SAF_FRAMES] - 1u : SDL_arraysize(samples);
    const size_t count = saf_samples + 16;
    if (length != (long)(count * sizeof(pixels)) || SDL_SeekIO(frames, 0, SDL_IO_SEEK_SET) < 0) {
        SDL_SetError("Invalid original defeat frame sample length");
        goto done;
    }
    for (size_t i = 0; i < count; ++i) {
        const bool fade = i >= saf_samples;
        const unsigned step = fade ? (unsigned)(i - saf_samples) : continuous ? (unsigned)i + 1u : samples[i];
        SDL_memcpy(pixels, background, sizeof(pixels));
        if (SDL_ReadIO(frames, expected, sizeof(expected)) != sizeof(expected)) {
            SDL_SetError("Missing original defeat %s %u", fade ? "fade" : "frame", step);
            goto done;
        }
        if (!(fade ? fdps_opening_scene_defeat_fade(scene, &clip, background, step, pixels) :
                     fdps_opening_scene_field_saf(scene, &clip, step, 0, 0, false, pixels, NULL))) goto done;
        const unsigned count_different = different_indices(expected, pixels);
        if (count_different) {
            SDL_SetError("Defeat %s %u: %u of %zu VGA indices differ", fade ? "fade" : "frame",
                         step, count_different, sizeof(pixels));
            goto done;
        }
    }
    ok = fd_asset_get_byte(frames) == EOF;
    if (ok) printf("Defeat composite: %zu DOSBox-X frames, %zu VGA indices matched\n", count, count * sizeof(pixels));
    else SDL_SetError("Extra original defeat frame samples");
done:
    if (frames) SDL_CloseIO(frames);
    if (misc) SDL_CloseIO(misc);
    fdps_vfs_close(&index);
    SDL_free(bytes);
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool read_reward_sample(const char *directory, const char *name, const char *suffix, void *out, size_t size) {
    char *path = NULL;
    if (SDL_asprintf(&path, "%s/%s%s.BIN", directory, name, suffix) < 0) return false;
    FILE *file = fd2_open_read(path);
    SDL_free(path);
    if (!file) return SDL_SetError("Missing original %s%s", name, suffix);
    const bool ok = fread(out, 1, size, file) == size && fgetc(file) == EOF;
    fclose(file);
    return ok || SDL_SetError("Invalid original %s%s length", name, suffix);
}

typedef struct {
    unsigned terrain_reads, reads, terrain_clock, actor_clock, last_raster_us;
} dialogue_clock_recording;

static unsigned read_dialogue_recording(void *context, unsigned raster_us) {
    dialogue_clock_recording *sample = context;
    sample->last_raster_us = raster_us;
    return sample->reads++ < sample->terrain_reads ? sample->terrain_clock : sample->actor_clock;
}

static bool match_first_victory_page_clocks(fdps_opening_scene *scene, fdps_opening_view view,
                                           const char *directory, unsigned page) {
    /* sub_2BF60 @0x2bf60 先读地图时钟，sub_2CDA0 另取单位步态。 */
    enum { ACTORS = 0, CURSOR_Y = 1, CURSOR_X = 3, CAMERA_Y = 6, CAMERA_X = 7, WORLD_CLOCK = 19,
           ACTOR_CLOCK = 20, RAW_CLOCK = 39 };
    if (view.scene->layer_count != 1 || view.camera_x || view.camera_y)
        return SDL_SetError("Unexpected WIN00 map for clock replay");
    const fdps_resume_layer *layer = &view.scene->layers[0];
    /* sub_2C330 @0x2c330 在图层开头和每个模式 2 图块上取时。 */
    unsigned terrain_reads = 1;
    for (unsigned y = 0; y < 9; ++y)
        for (unsigned x = 0; x < 14; ++x) {
            const unsigned tile = layer->tiles[(y % layer->height) * layer->width + x % layer->width];
            terrain_reads += (layer->attributes[tile].flags & 7u) == 2;
        }
    const unsigned total_reads = terrain_reads + 2u * view.scene->snapshot.header.actor_count;
    unsigned previous_draw = 0;
    for (unsigned frame = 0; frame < 5; ++frame) {
        char sample[32];
        uint32_t before[40], after[40];
        uint8_t expected[VGA_W * VGA_H], pixels[sizeof(expected)];
        SDL_snprintf(sample, sizeof(sample), "PAGE-%02u-FRAME-%u", page, frame);
        if (!read_reward_sample(directory, sample, "-BEFORE-CLOCKS", before, sizeof(before)) ||
            !read_reward_sample(directory, sample, "-AFTER-CLOCKS", after, sizeof(after)) ||
            !read_reward_sample(directory, sample, "-VRAM", expected, sizeof(expected))) return false;
        for (size_t i = 0; i < SDL_arraysize(before); ++i) {
            before[i] = SDL_Swap32LE(before[i]);
            after[i] = SDL_Swap32LE(after[i]);
        }
        if ((int)before[CAMERA_X] != view.camera_x || (int)before[CAMERA_Y] != view.camera_y ||
            (int)before[CURSOR_X] != view.cursor_x || (int)before[CURSOR_Y] != view.cursor_y)
            return SDL_SetError("%s: original camera or cursor differs", sample);
        /* sub_203D0 @0x203d0 在上帧写显存后取箭头时钟，本帧进 sub_2BF60 前已完成等待。 */
        const unsigned limit = frame ? before[RAW_CLOCK] : 0;
        const unsigned world_clock = after[WORLD_CLOCK], draw_end = after[RAW_CLOCK], actor_clock = after[ACTOR_CLOCK];
        if (limit < previous_draw || limit - previous_draw > 2u || actor_clock < world_clock ||
            actor_clock - world_clock > 2u || draw_end < actor_clock ||
            (before[ACTORS] + (before[ACTOR_CLOCK] != actor_clock)) % 16u != after[ACTORS])
            return SDL_SetError("%s: unexpected gap between the original dialogue frames", sample);
        unsigned difference = sizeof(expected);
        /* sub_2C330 @0x2c330 在地图绘制期间读动态图块时钟，可能跨过一次定时中断。 */
        for (unsigned terrain_clock = world_clock; terrain_clock <= actor_clock; ++terrain_clock) {
            for (unsigned arrow_clock = previous_draw; arrow_clock <= limit; ++arrow_clock) {
                const fdps_opening_frame_time before_draw = {world_clock, before[ACTORS], false};
                dialogue_clock_recording recording = {.terrain_reads = terrain_reads,
                                                      .terrain_clock = terrain_clock, .actor_clock = actor_clock};
                unsigned map_ready_us;
                fdps_opening_scene_restore_time(scene, before_draw, world_clock, before[ACTOR_CLOCK]);
                if (!fdps_opening_scene_draw_dialogue_timed(scene, view, world_clock, arrow_clock,
                                                           FDPS_OPENING_DIALOGUE_TEXT, read_dialogue_recording,
                                                           &recording, &map_ready_us, pixels)) return false;
                if (recording.reads != total_reads)
                    return SDL_SetError("%s: expected %u original scene clock reads, got %u", sample, total_reads, recording.reads);
                if (map_ready_us <= recording.last_raster_us)
                    return SDL_SetError("%s: map completed before the last actor draw", sample);
                const unsigned count = different_indices(expected, pixels);
                difference = SDL_min(difference, count);
            }
        }
        if (difference) return SDL_SetError("%s: %u of %zu original VGA indices differ", sample, difference, sizeof(expected));
        previous_draw = draw_end;
    }
    printf("WIN00 page %u: 5/5 complete original VGA frames matched within recorded clock bounds\n", page);
    return true;
}

/* sub_2B4F0 @0x2b4f0 调用 sub_2BEB0，sub_2DCF0 @0x2dcf0 独立取地形栏小像的时钟。 */
typedef struct {
    uint32_t ticks[2 + 2 * FDPS_SAVE_ACTOR_CAPACITY + 1];
    unsigned raster_us[2 + 2 * FDPS_SAVE_ACTOR_CAPACITY + 1];
    size_t count, used;
} field_clock_recording;

static unsigned read_recorded_field_clock(void *userdata, unsigned raster_us) {
    field_clock_recording *recording = userdata;
    const size_t index = recording->used++;
    if (index < recording->count) recording->raster_us[index] = raster_us;
    return SDL_Swap32LE(recording->ticks[SDL_min(index, recording->count - 1)]);
}

static bool match_first_target_draw_time(fdps_session *session) {
    enum { TILE = FDPS_TILE_PREVIEW_SIDE };
    const fdps_saved_active_header *header = &session->active.snapshot.header;
    /* 选敌走 CEL 逐图块取时，空闲对照也须用同一计时路径。 */
    fdps_field_view field = {.mode = FDPS_FIELD_FREE, .measured_raster = true,
                             .camera_x = header->camera.x * TILE, .camera_y = header->camera.y * TILE};
    fdps_field_follow_cursor(&session->active.layers[0], header->cursor, &field.camera_x, &field.camera_y);
    fdps_opening_scene *scene = fdps_opening_scene_create(session->disc);
    if (!scene) return false;
    uint8_t pixels[VGA_W * VGA_H];
    field_clock_recording idle = {.count = SDL_arraysize(idle.ticks)};
    field_clock_recording target_draw = {.count = SDL_arraysize(target_draw.ticks)};
    fdps_opening_frame_time time = {0};
    bool ok = fdps_opening_scene_draw_field_timed(scene, session, &field, &time, read_recorded_field_clock,
                                                 &idle, NULL, pixels) &&
              fdps_session_begin_field_route(session) && fdps_session_begin_targets(session);
    if (ok) {
        const fdps_saved_cell target = fdps_session_cursor(session);
        field.mode = FDPS_FIELD_TARGET;
        field.cursor_x = target.x * TILE;
        field.cursor_y = target.y * TILE;
        field.walking = fdps_session_route_actor(session);
        field.walking_cell = header->cursor;
        field.facing = field.walking->bytes_03_04[0];
        ok = fdps_opening_scene_draw_field_timed(scene, session, &field, &time, read_recorded_field_clock,
                                                 &target_draw, NULL, pixels);
    }
    fdps_session_cancel_route(session);
    fdps_opening_scene_close(scene);
    if (!ok) return false;
    /* 原版在同一镜头中为四格执行模式 10，进入单位绘制前多用 1021 至 1049 µs。 */
    if (idle.used < 2 || target_draw.used < 2) return SDL_SetError("Missing first target shadow clock");
    const unsigned idle_us = idle.raster_us[1], target_us = target_draw.raster_us[1];
    if (target_us < idle_us + 1000 || target_us > idle_us + 1100)
        return SDL_SetError("First target range: expected about 1040 us of extra drawing, got %d us",
                            (int)target_us - (int)idle_us);
    printf("First target range: four tiles add %u us of drawing time\n", target_us - idle_us);
    return true;
}

static bool match_first_victory_dialogue(fdps_disc *disc, const char *victory_directory, const char *clock_directory) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot victory;
    char *save = NULL;
    if (SDL_asprintf(&save, "%s/fixture.sav", victory_directory) < 0) return false;
    bool ok = fdps_session_begin_load(&session, save, 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK;
    SDL_free(save);
    if (ok) {
        fdps_active_snapshot *active = &session.active.snapshot;
        ok = active->header.stage == 0 && match_first_target_draw_time(&session) &&
             read_reward_sample(victory_directory, "LAST-STRIKE-RESULT", "-ACTORS", active->actors,
                                active->header.actor_count * sizeof(*active->actors)) &&
             fdps_session_prepare_victory(&session, &victory);
    }
    const fdps_saved_cell camera = session.active.snapshot.header.camera;
    fdps_opening *script = ok ? fdps_opening_begin_victory(disc, &victory, camera.x * FDPS_TILE_PREVIEW_SIDE,
                                                          camera.y * FDPS_TILE_PREVIEW_SIDE) : NULL;
    fdps_opening_scene *scene = script ? fdps_opening_scene_create(disc) : NULL;
    ok = scene != NULL;
    unsigned pages = 0;
    while (ok && pages < 12) {
        fdps_opening_step step;
        if (!(ok = fdps_opening_next(script, &step)) || step.kind == FDPS_OPENING_FINISHED) break;
        if (step.kind != FDPS_OPENING_DIALOGUE) continue;
        const fdps_opening_view view = fdps_opening_current(script);
        ok = fdps_opening_scene_dialogue(scene, view.scene->snapshot.header.stage, step.value);
        while (ok && pages < 12) {
            const fdps_opening_page_result page = fdps_opening_scene_next_page(scene, script, NULL);
            if (page == FDPS_OPENING_PAGE_DONE) break;
            if (!(ok = page == FDPS_OPENING_PAGE_READY)) break;
            if (++pages >= 10)
                ok = match_first_victory_page_clocks(scene, fdps_opening_current(script), clock_directory, pages);
        }
    }
    fdps_opening_scene_close(scene);
    fdps_opening_close(script);
    fdps_session_close(&session);
    return ok && (pages == 12 || SDL_SetError("WIN00 did not reach the recorded dialogue pages"));
}

static bool read_vga_sample(const char *directory, const char *name, uint8_t *dac, uint8_t *pixels) {
    char *path = NULL;
    if (SDL_asprintf(&path, "%s/%s.vga", directory, name) < 0) return false;
    FILE *sample = fd2_open_read(path);
    SDL_free(path);
    if (!sample) return SDL_SetError("Missing original %s VGA sample", name);
    const bool complete = fread(dac, 1, VGA_PALETTE_SIZE, sample) == VGA_PALETTE_SIZE &&
        fread(pixels, 1, VGA_W * VGA_H, sample) == VGA_W * VGA_H && fgetc(sample) == EOF;
    fclose(sample);
    return complete || SDL_SetError("Invalid original %s VGA and palette sample", name);
}

static bool match_field_round_rest(fdps_disc *disc, const char *save, const char *directory) {
    enum { CAMERA_Y = 6, CAMERA_X = 7, CURSOR_MODE = 2, ACTOR_CLOCK = 20, STATUS_STEP = 21,
           COLOR_PHASE = 23, GAME_CLOCK = 39, TILE_PHASE = 0, TILE_CLOCK = 1, STATUS_CYCLE = 2, ACTORS = 19 };
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_media_program program;
    fdps_saved_unit before_actors[ACTORS], after_actors[ACTORS];
    uint32_t before[40], after[40], terrain[3];
    uint8_t pixels[VGA_W * VGA_H] = {0}, expected[VGA_W * VGA_H], palette[VGA_PALETTE_SIZE], expected_palette[sizeof(palette)];
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !(scene = fdps_opening_scene_create(disc)) || !fdps_media_load_program(disc, &program) ||
        !read_reward_sample(directory, "ROUND-REST-BEFORE", "-ACTORS", before_actors, sizeof(before_actors)) ||
        !read_reward_sample(directory, "ROUND-REST-AFTER", "-ACTORS", after_actors, sizeof(after_actors)) ||
        !read_reward_sample(directory, "ROUND-REST-ENTRY", "-WORLD", before, sizeof(before)) ||
        !read_reward_sample(directory, "ROUND-REST-MAP", "-WORLD", after, sizeof(after)) ||
        !read_reward_sample(directory, "ROUND-REST-ENTRY", "-TERRAIN", terrain, sizeof(terrain)) ||
        !read_vga_sample(directory, "round-rest-flash", expected_palette, expected)) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    unsigned clock = SDL_Swap32LE(before[GAME_CLOCK]);
    if (snapshot->header.stage != 29 || snapshot->header.turn != 10 || snapshot->header.actor_count != ACTORS ||
        SDL_memcmp(snapshot->actors, before_actors, sizeof(before_actors)) ||
        clock != SDL_Swap32LE(after[GAME_CLOCK]) || SDL_Swap32LE(before[CURSOR_MODE])) {
        SDL_SetError("Round rest: fixture or original raster clock differs");
        goto done;
    }
    unsigned slots[FDPS_SAVE_ACTOR_CAPACITY];
    const size_t count = fdps_session_field_round_rest_slots(&session, slots);
    if (count != 3 || slots[0] != 1 || slots[1] != 2 || slots[2] != 3 ||
        SDL_memcmp(snapshot->actors, before_actors, sizeof(before_actors))) {
        SDL_SetError("Round rest: collecting slots must select 1, 2 and 3 without changing HP");
        goto done;
    }
    const unsigned steps = SDL_Swap32LE(terrain[STATUS_CYCLE]) * 25u + SDL_Swap32LE(before[STATUS_STEP]);
    fdps_opening_frame_time time = {clock, steps, SDL_Swap32LE(terrain[TILE_PHASE]) != 0};
    const fdps_field_view field = {.mode = FDPS_FIELD_PHASE, .camera_x = (int)SDL_Swap32LE(before[CAMERA_X]),
                                   .camera_y = (int)SDL_Swap32LE(before[CAMERA_Y])};
    fdps_opening_scene_restore_time(scene, time, SDL_Swap32LE(terrain[TILE_CLOCK]), SDL_Swap32LE(before[ACTOR_CLOCK]));
    if (!fdps_opening_scene_draw_field_timed(scene, &session, &field, &time, read_fixed_sample_clock, &clock, NULL, pixels) ||
        !fdps_opening_scene_field_round_rest(scene, &field, snapshot->actors, slots, count, time.actor_steps, pixels))
        goto done;
    SDL_memcpy(palette, session.active.palette, sizeof(palette));
    /* 本次原版收菜单后保留 sub_15BE0 @0x15be0 最后写入的第 12 相位。 */
    fdps_opening_scene_menu_palette(palette, 12);
    fdps_media_terrain_palette(&program, snapshot->header.stage, SDL_Swap32LE(before[COLOR_PHASE]), palette);
    const unsigned differences = different_indices(expected, pixels);
    fdps_session_apply_field_round_rest(&session, slots, count);
    if (differences || SDL_memcmp(palette, expected_palette, sizeof(palette)) ||
        SDL_memcmp(snapshot->actors, after_actors, sizeof(after_actors))) {
        SDL_SetError("Round rest: %u differing VGA indices, palette exact=%d, actor data exact=%d", differences,
                     !SDL_memcmp(palette, expected_palette, sizeof(palette)),
                     !SDL_memcmp(snapshot->actors, after_actors, sizeof(after_actors)));
        goto done;
    }
    printf("Round rest: 3 units, %zu actor bytes, %zu VGA indices and DAC palette match DOSBox-X\n",
           sizeof(after_actors), sizeof(pixels));
    ok = true;
done:
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

enum { FIRST_HUD_X = 14, FIRST_HUD_Y = 155, FIRST_HUD_SIDE = FDPS_TILE_PREVIEW_SIDE, FIRST_HUD_PHASES = 4 };

typedef struct {
    uint32_t clock;
    uint8_t cell[FIRST_HUD_SIDE][FIRST_HUD_SIDE];
} first_round_hud_phase;

/* sub_2DCF0 @0x2deaf：地形栏在地图和单位之后独立取时。用原版的小像像素核对跨时钟边界的绘制。 */
static bool match_first_round_hud_clock(fdps_opening_scene *scene, const fdps_session *session,
                                       const fdps_field_view *field, fdps_opening_frame_time start,
                                       unsigned tile_clock, unsigned actor_clock,
                                       const first_round_hud_phase phases[FIRST_HUD_PHASES],
                                       uint8_t expected[VGA_W * VGA_H], uint8_t pixels[VGA_W * VGA_H]) {
    const size_t reads = 1u + 2u * session->active.snapshot.header.actor_count + 1u;
    for (unsigned phase = 0; phase < FIRST_HUD_PHASES; ++phase) {
        field_clock_recording recording = {.count = reads};
        for (size_t i = 0; i < reads - 1; ++i) recording.ticks[i] = SDL_Swap32LE(start.clock);
        recording.ticks[reads - 1] = SDL_Swap32LE(phases[phase].clock + 4u * FIRST_HUD_PHASES);
        fdps_opening_frame_time time = start;
        fdps_opening_scene_restore_time(scene, time, tile_clock, actor_clock);
        if (!fdps_opening_scene_draw_field_timed(scene, session, field, &time, read_recorded_field_clock,
                                                 &recording, NULL, pixels)) return false;
        for (unsigned y = 0; y < FIRST_HUD_SIDE; ++y)
            SDL_memcpy(expected + (FIRST_HUD_Y + y) * VGA_W + FIRST_HUD_X, phases[phase].cell[y], FIRST_HUD_SIDE);
        const unsigned differences = different_indices(expected, pixels);
        if (differences || recording.used != reads || recording.raster_us[reads - 1] <= recording.raster_us[reads - 2])
            return SDL_SetError("First round HUD phase %u: %u VGA indices differ, %zu/%zu clock reads",
                                phase, differences, recording.used, reads);
    }
    printf("Original first-round HUD: all 4 clock phases use the independent HUD read; 0 different VGA indices.\n");
    return true;
}

/* sub_2BEB0 @0x2bed0 → sub_2DCF0 @0x2deaf：恢复地形栏后连续绘制，沿用上次镜头的取时状态。 */
static bool match_first_round_hud(fdps_disc *disc, const char *save, const char *directory) {
    enum { ACTOR_STEP = 0, CURSOR_Y = 1, CURSOR_STYLE = 2, CURSOR_X = 3, CAMERA_Y = 6, CAMERA_X = 7,
           ACTOR_CLOCK = 20, STATUS_STEP = 21, PALETTE_CLOCK = 22, COLOR_PHASE = 23, GAME_CLOCK = 39,
           TILE_PHASE = 0, TILE_CLOCK = 1, STATUS_CYCLE = 2, ACTORS = 23, FRAMES = 12 };
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_media_program program;
    uint8_t pixels[VGA_W * VGA_H], expected[sizeof(pixels)], dac[VGA_PALETTE_SIZE], original_dac[sizeof(dac)];
    uint32_t initial[40], tile[3];
    first_round_hud_phase phases[FIRST_HUD_PHASES] = {0};
    bool ok = false;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !(scene = fdps_opening_scene_create(disc)) || !fdps_media_load_program(disc, &program) ||
        !read_reward_sample(directory, "END-ROUND", "-ACTORS", snapshot->actors, ACTORS * sizeof(snapshot->actors[0])) ||
        !read_reward_sample(directory, "00-START", "-WORLD", initial, sizeof(initial)) ||
        !read_reward_sample(directory, "00-START", "-TERRAIN", tile, sizeof(tile)) ||
        !read_vga_sample(directory, "last-focus", dac, pixels)) goto done;
    for (size_t i = 0; i < SDL_arraysize(initial); ++i) initial[i] = SDL_Swap32LE(initial[i]);
    if (disc->active != 1 || snapshot->header.stage != 0 || snapshot->header.turn != 4 ||
        snapshot->header.actor_count != ACTORS || !snapshot->header.show_terrain_info || initial[CURSOR_STYLE] != 1 ||
        initial[CURSOR_X] != 360 || initial[CURSOR_Y] != 432 || initial[CAMERA_X] != 264 || initial[CAMERA_Y] != 288) {
        SDL_SetError("First round HUD: incompatible fixture or original cursor and camera");
        goto done;
    }
    const fdps_saved_cell leader = snapshot->actors[0].cell;
    const fdps_field_view field = {.mode = FDPS_FIELD_FREE, .camera_x = 264, .camera_y = 288};
    if (leader.x * FDPS_TILE_PREVIEW_SIDE != initial[CURSOR_X] ||
        leader.y * FDPS_TILE_PREVIEW_SIDE != initial[CURSOR_Y]) {
        SDL_SetError("First round HUD: the original cursor is not on the leader's cell");
        goto done;
    }
    snapshot->header.cursor = leader;
    snapshot->header.turn = 5;
    if (!fdps_save_validate_active(snapshot)) goto done;
    fdps_opening_frame_time time = {initial[GAME_CLOCK], 25u * SDL_Swap32LE(tile[STATUS_CYCLE]) + initial[STATUS_STEP],
                                   SDL_Swap32LE(tile[TILE_PHASE]) != 0};
    fdps_terrain_clock terrain = {.clock = initial[PALETTE_CLOCK], .phase = initial[COLOR_PHASE]};
    fdps_opening_scene_restore_time(scene, time, SDL_Swap32LE(tile[TILE_CLOCK]), initial[ACTOR_CLOCK]);
    fdps_opening_frame_time last_start = time;
    unsigned last_tile_clock = SDL_Swap32LE(tile[TILE_CLOCK]), last_actor_clock = initial[ACTOR_CLOCK];
    for (unsigned i = 0; i < FRAMES; ++i) {
        char sample[24], frame[24];
        uint32_t begin[40], hud[40], raster[40], palette[40], copied[40];
        last_tile_clock = SDL_Swap32LE(tile[TILE_CLOCK]);
        SDL_snprintf(sample, sizeof(sample), "%02u-START", i);
        if (!read_reward_sample(directory, sample, "-WORLD", begin, sizeof(begin))) goto done;
        SDL_snprintf(sample, sizeof(sample), "%02u-HUD-CLOCK", i);
        if (!read_reward_sample(directory, sample, "-WORLD", hud, sizeof(hud))) goto done;
        SDL_snprintf(sample, sizeof(sample), "%02u-RETRACE", i);
        if (!read_reward_sample(directory, sample, "-WORLD", raster, sizeof(raster))) goto done;
        SDL_snprintf(sample, sizeof(sample), "%02u-PALETTE", i);
        if (!read_reward_sample(directory, sample, "-WORLD", palette, sizeof(palette))) goto done;
        SDL_snprintf(sample, sizeof(sample), "%02u-COPIED", i);
        SDL_snprintf(frame, sizeof(frame), "round-draw-%02u", i);
        if (!read_reward_sample(directory, sample, "-WORLD", copied, sizeof(copied)) ||
            !read_reward_sample(directory, sample, "-TERRAIN", tile, sizeof(tile)) ||
            !read_vga_sample(directory, frame, original_dac, expected)) goto done;
        unsigned clock = SDL_Swap32LE(begin[GAME_CLOCK]);
        const unsigned hud_clock = SDL_Swap32LE(hud[GAME_CLOCK]);
        if (clock != initial[GAME_CLOCK] + i || clock != SDL_Swap32LE(raster[GAME_CLOCK]) || clock != hud_clock) {
            SDL_SetError("%s: expected consecutive original draws within one game tick each", frame);
            goto done;
        }
        time.clock = clock;
        last_start = time;
        last_actor_clock = SDL_Swap32LE(begin[ACTOR_CLOCK]);
        if (!fdps_opening_scene_draw_field_timed(scene, &session, &field, &time, read_fixed_sample_clock, &clock, NULL,
                                                 pixels)) goto done;
        fdps_media_cycle_terrain(&program, snapshot->header.stage, SDL_Swap32LE(palette[GAME_CLOCK]), &terrain, dac);
        const unsigned differ = different_indices(expected, pixels);
        const bool dac_matches = !SDL_memcmp(dac, original_dac, sizeof(dac));
        const unsigned steps = 25u * SDL_Swap32LE(tile[STATUS_CYCLE]) + SDL_Swap32LE(copied[STATUS_STEP]);
        if (differ || !dac_matches || time.actor_steps != steps || (steps & 15u) != SDL_Swap32LE(copied[ACTOR_STEP]) ||
            time.alternate_tiles != (SDL_Swap32LE(tile[TILE_PHASE]) != 0) ||
            terrain.phase != SDL_Swap32LE(copied[COLOR_PHASE]) || terrain.clock != SDL_Swap32LE(copied[PALETTE_CLOCK])) {
            SDL_SetError("%s: %u different VGA indices, DAC exact=%d, actor step=%u/%u, palette phase=%u/%u", frame,
                         differ, dac_matches, time.actor_steps, steps,
                         terrain.phase, SDL_Swap32LE(copied[COLOR_PHASE]));
            goto done;
        }
        first_round_hud_phase *phase = &phases[(hud_clock >> 2) & 3u];
        phase->clock = hud_clock;
        for (unsigned y = 0; y < FIRST_HUD_SIDE; ++y)
            SDL_memcpy(phase->cell[y], expected + (FIRST_HUD_Y + y) * VGA_W + FIRST_HUD_X, FIRST_HUD_SIDE);
    }
    printf("Original first-round HUD: %u consecutive draws, %u VGA indices per draw and full DAC palette match\n",
           FRAMES, VGA_W * VGA_H);
    for (unsigned phase = 0; phase < FIRST_HUD_PHASES; ++phase) {
        if (phases[phase].clock == 0) {
            SDL_SetError("First round HUD: original clock phase %u is missing", phase);
            goto done;
        }
    }
    ok = match_first_round_hud_clock(scene, &session, &field, last_start, last_tile_clock, last_actor_clock,
                                     phases, expected, pixels);
done:
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_final_target_work(fdps_opening_scene *scene, const fdps_session *session, fdps_field_view field) {
    /* ending-complete/target-ground-rows：四格高亮分布在最初三行，这三行额外用时 727 µs。 */
    const fdps_resume_layer *ground = &session->active.layers[0];
    unsigned highlighted = 0;
    for (unsigned y = 0; y < ground->height; ++y)
        for (unsigned x = 0; x < ground->width; ++x)
            highlighted += fdps_session_attack_reachable(session, x, y);
    if (highlighted != 4 || !fdps_session_attack_reachable(session, 9, 2) ||
        !fdps_session_attack_reachable(session, 8, 3) || !fdps_session_attack_reachable(session, 10, 3) ||
        !fdps_session_attack_reachable(session, 9, 4))
        return SDL_SetError("Final target: original four-cell highlight differs");
    const fdps_field_mode modes[] = {FDPS_FIELD_FREE, FDPS_FIELD_TARGET};
    unsigned shadow_us[SDL_arraysize(modes)];
    uint8_t pixels[VGA_W * VGA_H];
    for (size_t i = 0; i < SDL_arraysize(modes); ++i) {
        field.mode = modes[i];
        const fdps_saved_active_header *header = &session->active.snapshot.header;
        field_clock_recording clock = {.count = 2u + 2u * header->actor_count + (header->show_terrain_info != 0)};
        fdps_opening_frame_time time = {0};
        if (!fdps_opening_scene_draw_field_timed(scene, session, &field, &time, read_recorded_field_clock,
                                                 &clock, NULL, pixels)) return false;
        if (clock.used != clock.count) return SDL_SetError("Final target: unexpected number of raster reads");
        shadow_us[i] = clock.raster_us[2];
    }
    const int extra = (int)shadow_us[1] - (int)shadow_us[0];
    if (SDL_abs(extra - 727) > 60)
        return SDL_SetError("Final target: highlighting adds %d us of drawing, original 727 us", extra);
    printf("Original final target: four highlighted tiles add %d us, original highlighted rows add 727 us\n", extra);
    return true;
}

static bool begin_reference_target(fdps_session *session, const char *save, unsigned stage, fdps_field_view *field) {
    if (!fdps_session_begin_load(session, save, 0) || fdps_session_commit(session, NULL, NULL) != FDPS_DISC_OK)
        return false;
    const fdps_resume_state *state = &session->active;
    const fdps_saved_active_header *header = &state->snapshot.header;
    const fdps_saved_cell origin = header->cursor;
    if (session->disc->active != (stage == 29 ? 2 : 1) || header->stage != stage)
        return SDL_SetError("Expected original battlefield %u", stage);
    if (!fdps_session_begin_field_route(session) || !fdps_session_begin_targets(session)) return false;
    const fdps_saved_unit *attacker = fdps_session_route_actor(session);
    if (!attacker || fdps_session_target_count(session) != 1) return SDL_SetError("Expected one last-strike target");
    const fdps_saved_cell target = fdps_session_cursor(session);
    enum { TILE = FDPS_TILE_PREVIEW_SIDE };
    *field = (fdps_field_view){.mode = FDPS_FIELD_TARGET,
                              .camera_x = header->camera.x * TILE, .camera_y = header->camera.y * TILE,
                              .cursor_x = target.x * TILE, .cursor_y = target.y * TILE,
                              .walking = attacker, .walking_cell = origin, .facing = attacker->bytes_03_04[0]};
    fdps_field_follow_cursor(&state->layers[0], origin, &field->camera_x, &field->camera_y);
    fdps_field_focus_camera(&state->layers[0], target, &field->camera_x, &field->camera_y);
    return true;
}

static bool match_first_target_raster(fdps_disc *disc, const char *save) {
    /* field-raster-hud 记录 sub_2CDA0、sub_2DCF0 和 @0x2bee4 首次检查回扫。 */
    enum { CLOCK = 161, SHADOW_US = 22018, HUD_US = 23803, READY_US = 24038, TIMING_TOLERANCE_US = 100 };
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_field_view field;
    uint8_t pixels[VGA_W * VGA_H];
    bool ok = false;
    if (!begin_reference_target(&session, save, 0, &field) || !(scene = fdps_opening_scene_create(disc))) goto done;
    if (field.camera_x != 192 || field.camera_y != 240 || field.cursor_x != 384 || field.cursor_y != 360) {
        SDL_SetError("First target fixture camera or cursor differs");
        goto done;
    }
    field_clock_recording clock = {.count = SDL_arraysize(clock.ticks)};
    for (size_t i = 0; i < clock.count; ++i) clock.ticks[i] = SDL_Swap32LE(CLOCK);
    fdps_opening_frame_time time = {.clock = CLOCK, .actor_steps = 5};
    unsigned ready_us;
    fdps_opening_scene_restore_time(scene, time, CLOCK, CLOCK - 1);
    if (!fdps_opening_scene_draw_field_timed(scene, &session, &field, &time, read_recorded_field_clock,
                                             &clock, &ready_us, pixels)) goto done;
    const size_t actor_and_hud = 2u * session.active.snapshot.header.actor_count + 1u;
    if (clock.used != 1 + actor_and_hud || time.actor_steps != 6) {
        SDL_SetError("Unexpected first target clock reads: %zu, actor phase %u", clock.used, time.actor_steps);
        goto done;
    }
    const unsigned shadow = clock.raster_us[1], hud = clock.raster_us[clock.used - 1];
    if (SDL_abs((int)shadow - SHADOW_US) > TIMING_TOLERANCE_US ||
        SDL_abs((int)hud - HUD_US) > TIMING_TOLERANCE_US ||
        SDL_abs((int)ready_us - READY_US) > TIMING_TOLERANCE_US) {
        SDL_SetError("First target: shadow %u/%u us, HUD %u/%u us, retrace check %u/%u us (SDL/original)",
                     shadow, SHADOW_US, hud, HUD_US, ready_us, READY_US);
        goto done;
    }
    printf("Original first target: shadow %u/%u us, HUD %u/%u us, retrace check %u/%u us (SDL/original), %zu reads.\n",
           shadow, SHADOW_US, hud, HUD_US, ready_us, READY_US, clock.used);
    ok = true;
done:
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_final_target_clock(fdps_disc *disc, const char *save, const char *directory) {
    /* TARGET-CLOCK.BIN 记录从 0x69cc8 开始的战场字段。 */
    enum { ACTOR_STEPS = 0, CURSOR_Y = 1, CURSOR_X = 3,
           CAMERA_Y = 6, CAMERA_X = 7, STAGE = 11, ACTOR_CLOCK = 20,
           PALETTE_PHASE = 23, GAME_CLOCK = 39 };
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_media_program program;
    uint32_t clock[40];
    uint8_t expected[VGA_W * VGA_H], pixels[sizeof(expected)];
    uint8_t original_dac[VGA_PALETTE_SIZE], dac[sizeof(original_dac)];
    const char *sample = "last-strike-target-0";
    fdps_field_view field;
    bool ok = begin_reference_target(&session, save, 29, &field) &&
              (scene = fdps_opening_scene_create(disc)) && fdps_media_load_program(disc, &program) &&
              read_reward_sample(directory, "TARGET", "-CLOCK", clock, sizeof(clock)) &&
              read_vga_sample(directory, sample, original_dac, expected);
    if (!ok) goto done;
    for (size_t i = 0; i < SDL_arraysize(clock); ++i) clock[i] = SDL_Swap32LE(clock[i]);
    const fdps_resume_state *state = &session.active;
    if (clock[STAGE] != state->snapshot.header.stage || field.cursor_x != (int)clock[CURSOR_X] ||
        field.cursor_y != (int)clock[CURSOR_Y] || field.camera_x != (int)clock[CAMERA_X] ||
        field.camera_y != (int)clock[CAMERA_Y]) {
        ok = SDL_SetError("Original final target or camera differs");
        goto done;
    }
    SDL_memcpy(dac, state->palette, sizeof(dac));
    fdps_media_terrain_palette(&program, state->snapshot.header.stage, clock[PALETTE_PHASE], dac);
    unsigned best = sizeof(expected), early = sizeof(expected);
    /* 原版记录保留单位相位和地形色计数。用两种双帧图块状态核对已留存的整帧。 */
    for (unsigned tile = 0; tile < 2; ++tile) {
        unsigned tick = clock[GAME_CLOCK];
        fdps_opening_frame_time time = {tick, clock[ACTOR_STEPS], tile != 0};
        fdps_opening_scene_restore_time(scene, time, tick, clock[ACTOR_CLOCK]);
        if (!fdps_opening_scene_draw_field_timed(scene, &session, &field, &time, read_fixed_sample_clock,
                                                 &tick, NULL, pixels)) {
            ok = false;
            goto done;
        }
        unsigned diff = 0;
        for (size_t at = 0; at < sizeof(expected); ++at)
            diff += SDL_memcmp(dac + 3u * pixels[at], original_dac + 3u * expected[at], 3) != 0;
        best = SDL_min(best, diff);
        if (!diff) {
            --time.clock;
            if (!fdps_opening_scene_draw_field(scene, &session, time, &field, pixels)) {
                ok = false;
                goto done;
            }
            early = different_indices(expected, pixels);
            break;
        }
    }
    ok = best == 0 && early == 40;
    if (ok) {
        printf("Original last target: all %zu RGB pixels match at clock %u; one tick earlier differs at %u indices.\n",
               sizeof(expected), clock[GAME_CLOCK], early);
        ok = match_final_target_work(scene, &session, field);
    } else {
        SDL_SetError("Original last target: %u RGB pixels differ at clock %u; %u earlier indices differ",
                     best, clock[GAME_CLOCK], early);
    }
done:
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

enum { TARGET_SEQUENCE_FRAMES = 16, TARGET_RANGE_PERIOD = 56, TARGET_RANGE_START = 20,
       NATIVE_FIELD_TICK_NS = 40000603 };

typedef struct {
    uint64_t start_ns;
    unsigned start, actor_before, actor_clock, actor_after, palette, range, tiles, tile_clock;
    uint8_t pixels[VGA_W * VGA_H], original_dac[VGA_PALETTE_SIZE], dac[VGA_PALETTE_SIZE];
} target_reference_frame;

typedef struct { uint64_t start_ns, origin_ns, next_origin_ns; } target_reference_clock;

/* sub_30790 @0x30790 使用 47,728 个 PIT 周期。整段序列共用同一个时钟起点。 */
static unsigned read_target_reference_clock(void *userdata, unsigned raster_us) {
    target_reference_clock *clock = userdata;
    const uint64_t sample_ns = clock->start_ns + 1000ull * raster_us;
    const uint64_t tick = (sample_ns - clock->origin_ns) / NATIVE_FIELD_TICK_NS;
    /* 起点在此边界之前移动，不会改变这次读取。 */
    clock->next_origin_ns = SDL_min(clock->next_origin_ns, sample_ns - tick * NATIVE_FIELD_TICK_NS + 1);
    return (unsigned)tick;
}

static bool match_final_target_sequence(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_field_view field;
    fdps_opening_scene *scene = NULL;
    fdps_media_program program;
    target_reference_frame *frames = SDL_calloc(TARGET_SEQUENCE_FRAMES, sizeof(*frames));
    uint64_t early, late;
    bool ok = false;
    if (!frames || !begin_reference_target(&session, save, 29, &field) ||
        !(scene = fdps_opening_scene_create(disc)) || !fdps_media_load_program(disc, &program)) goto done;
    /* 光标显示时，每格都应提交，即使镜头本身没有移动。 */
    const fdps_opening_view start = {&session.active, field.camera_x, field.camera_y, 216, 72};
    fdps_opening_motion focus = fdps_opening_focus_path(start, (fdps_saved_cell){12, 3});
    for (int x = 240; x <= 288; x += FDPS_TILE_PREVIEW_SIDE) {
        if (!fdps_opening_motion_next(&focus, true) || focus.view.cursor_x != x || focus.view.cursor_y != 72 ||
            focus.view.camera_x != start.camera_x || focus.view.camera_y != start.camera_y) {
            SDL_SetError("Final field target focus differs at (%d,72)", x);
            goto done;
        }
    }
    if (fdps_opening_motion_next(&focus, true)) {
        SDL_SetError("Final field target focus did not stop at the destination");
        goto done;
    }
    if (scanf("%" SCNu64 " %" SCNu64, &early, &late) != 2 || early > late || late == UINT64_MAX ||
        late - early > 10000000u) {
        SDL_SetError("Invalid native target timer bounds");
        goto done;
    }
    for (unsigned i = 0; i < TARGET_SEQUENCE_FRAMES; ++i) {
        target_reference_frame *row = &frames[i];
        char name[32];
        SDL_snprintf(name, sizeof(name), "target-draw-%02u", i);
        if (scanf("%" SCNu64 " %u %u %u %u %u %u %u %u", &row->start_ns, &row->start, &row->actor_before,
                  &row->actor_clock, &row->actor_after, &row->palette, &row->range, &row->tiles, &row->tile_clock) != 9 ||
            row->start_ns <= late || row->tiles > 1 || row->range >= TARGET_RANGE_PERIOD || row->range % 2 ||
            row->range != (frames[0].range + 2 * i) % TARGET_RANGE_PERIOD) {
            SDL_SetError("Invalid native target clock for %s", name);
            goto done;
        }
        if (!read_vga_sample(directory, name, row->original_dac, row->pixels)) goto done;
        SDL_memcpy(row->dac, session.active.palette, sizeof(row->dac));
        fdps_media_terrain_palette(&program, session.active.snapshot.header.stage, row->palette, row->dac);
    }

    /* 从第一帧实测图块和单位状态开始。只在原版读数允许范围内选择同一个 PIT 起点。 */
    const target_reference_frame *first = &frames[0];
    if (first->tile_clock >= first->start || first->start - first->tile_clock > 3) {
        SDL_SetError("Native tile phase at the first draw is unknown");
        goto done;
    }
    const unsigned warmup = (first->range + TARGET_RANGE_PERIOD - TARGET_RANGE_START) % TARGET_RANGE_PERIOD / 2;
    fdps_field_view background = field;
    background.mode = FDPS_FIELD_HUD;
    uint8_t pixels[VGA_W * VGA_H];
    unsigned best = 0;
    for (uint64_t origin = early; origin <= late;) {
        fdps_opening_frame_time time = {first->start, first->actor_before, first->tiles != 0};
        fdps_opening_scene_begin_range(scene);
        for (unsigned i = 0; i < warmup; ++i)
            if (!fdps_opening_scene_draw_field(scene, &session, time, &background, pixels)) goto done;
        fdps_opening_scene_restore_time(scene, time, first->tile_clock, first->actor_clock);
        target_reference_clock clock = {.origin_ns = origin, .next_origin_ns = late + 1};
        unsigned matched = 0;
        for (; matched < TARGET_SEQUENCE_FRAMES; ++matched) {
            const target_reference_frame *row = &frames[matched];
            if ((time.actor_steps & 15u) != row->actor_before) break;
            time.clock = row->start;
            clock.start_ns = row->start_ns;
            if (!fdps_opening_scene_draw_field_timed(scene, &session, &field, &time, read_target_reference_clock,
                                                    &clock, NULL, pixels)) goto done;
            if ((time.actor_steps & 15u) != row->actor_after || time.alternate_tiles != (row->tiles != 0)) break;
            size_t at = 0;
            while (at < sizeof(pixels) && !SDL_memcmp(row->dac + 3u * pixels[at],
                   row->original_dac + 3u * row->pixels[at], 3)) ++at;
            if (at != sizeof(pixels)) break;
        }
        if (matched == TARGET_SEQUENCE_FRAMES) {
            printf("Original final target: %u consecutive frames match all %zu RGB pixels, actor and tile phases\n",
                   matched, sizeof(pixels));
            ok = true;
            goto done;
        }
        best = SDL_max(best, matched);
        origin = clock.next_origin_ns;
    }
    SDL_SetError("Original final target: only %u/%u consecutive frames match at a shared timer origin",
                 best, TARGET_SEQUENCE_FRAMES);
done:
    SDL_free(frames);
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_march_reply(fdps_disc *disc, const char *save, const char *directory) {
    static const struct { const char *before, *after; unsigned fragment; } replies[] = {
        {"accept-before", "accept-reply", 491}, {"cancel-before", "cancel-reply", 492}
    };
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    bool ok = fdps_session_begin_load(&session, save, 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
              (scene = fdps_opening_scene_create(disc)) != NULL;
    for (unsigned i = 0; ok && i < SDL_arraysize(replies); ++i) {
        uint8_t pixels[VGA_W * VGA_H], expected[sizeof(pixels)], dac[VGA_PALETTE_SIZE], expected_dac[sizeof(dac)];
        ok = read_vga_sample(directory, replies[i].before, dac, pixels) &&
             read_vga_sample(directory, replies[i].after, expected_dac, expected) &&
             fdps_opening_scene_common_dialogue(scene, replies[i].fragment, 0, NULL);
        if (!ok) break;
        fdps_opening_scene_draw_reply(scene, pixels);
        const unsigned diff = different_indices(expected, pixels);
        if (diff || SDL_memcmp(dac, expected_dac, sizeof(dac)))
            ok = SDL_SetError("%s: %u VGA indices differ or the reply changed the palette", replies[i].after, diff);
    }
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    if (ok) puts("March accept and cancel: both complete reply frames and palettes match the original");
    return ok;
}

static bool match_march_open(fdps_disc *disc, const char *save, const char *directory) {
    enum { TILE = FDPS_TILE_PREVIEW_SIDE };
    const char *sample = "MARCH-CONFIRMATION";
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_media_program program;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !(scene = fdps_opening_scene_create(disc)) || !fdps_media_load_program(disc, &program)) goto done;
    const fdps_resume_state *state = &session.active;
    const fdps_saved_active_header *header = &state->snapshot.header;
    if (disc->active != 2 || header->stage != 27 || header->turn != 2 || state->layer_count != 1) {
        SDL_SetError("Expected the original event 44 March fixture on CD2");
        goto done;
    }
    uint32_t before[40], after[40], terrain[3];
    uint8_t background[VGA_W * VGA_H], pixels[sizeof(background)], expected[sizeof(background)];
    uint8_t dac[VGA_PALETTE_SIZE], original_dac[sizeof(dac)];
    field_clock_recording recording = {.count = state->layer_count + 2u * header->actor_count};
    if (!read_reward_sample(directory, sample, "-BEGIN-WORLD", before, sizeof(before)) ||
        !read_reward_sample(directory, sample, "-CLOCK-DATA", after, sizeof(after)) ||
        !read_reward_sample(directory, sample, "-BEGIN-TERRAIN", terrain, sizeof(terrain)) ||
        !read_reward_sample(directory, sample, "-CLOCK-READS", recording.ticks,
                            recording.count * sizeof(recording.ticks[0])) ||
        !fdps_opening_scene_common_dialogue(scene, 490, 0, NULL) ||
        !read_vga_sample(directory, "march-background", dac, background)) goto done;
    const fdps_opening_view view = {state, (int)SDL_Swap32LE(before[7]), (int)SDL_Swap32LE(before[6]),
                                   header->cursor.x * TILE, header->cursor.y * TILE};
    const unsigned actor_steps = 25u * SDL_Swap32LE(terrain[2]) + SDL_Swap32LE(before[21]);
    const fdps_opening_frame_time time = {SDL_Swap32LE(before[39]), actor_steps, SDL_Swap32LE(terrain[0]) != 0};
    if (!fdps_opening_scene_draw_resume(scene, state, time.clock, NULL, NULL, false, NULL, pixels)) goto done;
    for (unsigned i = 0; i <= FDPS_MESSAGE_SLIDE_STEPS; ++i) {
        char name[24] = "march-question";
        if (i < FDPS_MESSAGE_SLIDE_STEPS) SDL_snprintf(name, sizeof(name), "march-open-%u", i);
        if (!read_vga_sample(directory, name, original_dac, expected) ||
            !fdps_opening_scene_slide_message(scene, background, i, pixels) ||
            (i == FDPS_MESSAGE_SLIDE_STEPS &&
             !fdps_opening_scene_open_confirmation(scene, background, pixels))) goto done;
        const unsigned diff = different_indices(expected, pixels);
        if (diff || SDL_memcmp(dac, original_dac, sizeof(dac))) {
            SDL_SetError("%s: %u VGA indices differ or the opening changed the palette", name, diff);
            goto done;
        }
    }
    fdps_opening_scene_restore_time(scene, time, SDL_Swap32LE(terrain[1]), SDL_Swap32LE(before[20]));
    unsigned ready_us;
    if (!read_vga_sample(directory, "march-confirmation", original_dac, expected) ||
        !fdps_opening_scene_draw_confirmation(scene, view, 0, false, read_recorded_field_clock, &recording,
                                               pixels, &ready_us)) goto done;
    const unsigned diff = different_indices(expected, pixels);
    fdps_media_terrain_palette(&program, header->stage, SDL_Swap32LE(after[23]), dac);
    if (diff || recording.used != recording.count || SDL_memcmp(dac, original_dac, sizeof(dac))) {
        SDL_SetError("March confirmation: %u VGA indices differ, %zu/%zu map clock reads",
                     diff, recording.used, recording.count);
        goto done;
    }
    printf("Original March opening: 8 full frames and palettes match, %zu map clock reads.\n", recording.used);
    ok = true;
done:
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_disc_close_clock(fdps_opening_scene *scene, const fdps_resume_state *state, const char *directory) {
    const char *sample = "DISC-CLOSE-PREVIEW";
    uint32_t before[40], after[40], terrain[3], final_terrain[3];
    uint8_t pixels[VGA_W * VGA_H], expected[sizeof(pixels)];
    field_clock_recording recording = {.count = state->layer_count + 2u * state->snapshot.header.actor_count};
    if (!read_reward_sample(directory, sample, "-BEGIN-WORLD", before, sizeof(before)) ||
        !read_reward_sample(directory, sample, "-CLOCK-DATA", after, sizeof(after)) ||
        !read_reward_sample(directory, sample, "-BEGIN-TERRAIN", terrain, sizeof(terrain)) ||
        !read_reward_sample(directory, sample, "-FINAL-TERRAIN", final_terrain, sizeof(final_terrain)) ||
        !read_reward_sample(directory, sample, "-CLOCK-READS", recording.ticks,
                            recording.count * sizeof(recording.ticks[0])) ||
        !read_reward_sample(directory, sample, "-PIXELS", expected, sizeof(expected))) return false;
    const unsigned step = SDL_Swap32LE(before[0]), final_step = SDL_Swap32LE(after[0]);
    const unsigned advances = (final_step - step) & 15u;
    if (recording.ticks[0] == recording.ticks[recording.count - 1])
        return SDL_SetError("The original disc closing recording needs a mid-frame clock change");
    const fdps_opening_frame_time time = {SDL_Swap32LE(before[39]), step, SDL_Swap32LE(terrain[0]) != 0};
    fdps_opening_scene_restore_time(scene, time, SDL_Swap32LE(terrain[1]), SDL_Swap32LE(before[20]));
    if (!fdps_opening_scene_draw_resume(scene, state, time.clock, read_recorded_field_clock, &recording,
                                       false, NULL, pixels)) return false;
    const fdps_opening_frame_time completed = fdps_opening_scene_tick(scene, SDL_Swap32LE(after[20]));
    const unsigned differences = different_indices(expected, pixels);
    if (differences || recording.used != recording.count || completed.actor_steps != step + advances ||
        completed.alternate_tiles != (SDL_Swap32LE(final_terrain[0]) != 0)) {
        return SDL_SetError("Original disc closing: %u differing indices, %zu/%zu clock reads, actor steps %u/%u",
                            differences, recording.used, recording.count, completed.actor_steps, step + advances);
    }
    printf("Original disc closing: 0 differing VGA indices, %zu clock reads and %u actor advances.\n",
           recording.used, advances);
    return true;
}

static bool match_field_clock(fdps_disc *disc, const char *save, const char *directory, bool resumed_round,
                              bool disc_close) {
    enum { TILE = FDPS_TILE_PREVIEW_SIDE };
    const unsigned stage = resumed_round ? 27 : 29, samples = resumed_round ? 16 : 12;
    const char *prefix = resumed_round ? "round-ready" : "stage29-field";
    const char *sample_prefix = resumed_round ? "ROUND-READY" : "STAGE29-FIELD";
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_media_program program;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !(scene = fdps_opening_scene_create(disc)) || !fdps_media_load_program(disc, &program)) goto done;
    const fdps_resume_state *state = &session.active;
    const fdps_saved_active_header *header = &state->snapshot.header;
    if (disc->active != 2 || header->stage != stage || header->actor_count != (resumed_round ? 52 : 19) ||
        state->layer_count != (resumed_round ? 1 : 2) || (resumed_round && header->turn != 3)) {
        SDL_SetError("Expected the original chapter %u drawing fixture on CD2", stage);
        goto done;
    }
    if (disc_close && !match_disc_close_clock(scene, state, directory)) goto done;
    fdps_field_view field = {.mode = FDPS_FIELD_FREE, .camera_x = header->camera.x * TILE, .camera_y = header->camera.y * TILE};
    fdps_field_follow_cursor(&state->layers[0], header->cursor, &field.camera_x, &field.camera_y);
    if (resumed_round) {
        /* 原版读回活动存档后，用两次右键将光标移到主角格。 */
        if (!fdps_session_move_cursor(&session, 1, 0) || !fdps_session_move_cursor(&session, 1, 0)) goto done;
        fdps_field_follow_cursor(&state->layers[0], header->cursor, &field.camera_x, &field.camera_y);
    }
    unsigned split_frames = 0, fixed_differences = 0, hud_phases = 0;
    for (unsigned i = 0; i < samples; ++i) {
        char name[32], sample[32];
        SDL_snprintf(name, sizeof(name), "%s-%02u", prefix, i);
        SDL_snprintf(sample, sizeof(sample), "%s-%02u", sample_prefix, i);
        uint32_t before[40], after[40], terrain[3], final_terrain[3];
        uint8_t pixels[VGA_W * VGA_H], expected[sizeof(pixels)], dac[VGA_PALETTE_SIZE], original_dac[sizeof(dac)];
        field_clock_recording recording = {.count = state->layer_count + 2u * header->actor_count + 1u};
        if (!read_reward_sample(directory, sample, "-BEGIN-WORLD", before, sizeof(before)) ||
            !read_reward_sample(directory, sample, "-CLOCK-DATA", after, sizeof(after)) ||
            !read_reward_sample(directory, sample, "-BEGIN-TERRAIN", terrain, sizeof(terrain)) ||
            !read_reward_sample(directory, sample, "-FINAL-TERRAIN", final_terrain, sizeof(final_terrain)) ||
            !read_reward_sample(directory, sample, "-CLOCK-READS", recording.ticks,
                                recording.count * sizeof(recording.ticks[0])) ||
            !read_vga_sample(directory, name, original_dac, expected)) goto done;
        for (size_t j = 0; j < SDL_arraysize(before); ++j) {
            before[j] = SDL_Swap32LE(before[j]);
            after[j] = SDL_Swap32LE(after[j]);
        }
        if (after[2] != 1 || header->cursor.x * TILE != after[3] || header->cursor.y * TILE != after[1] ||
            field.camera_x != (int)after[7] || field.camera_y != (int)after[6]) {
            SDL_SetError("%s: original cursor or camera differs", name);
            goto done;
        }
        /* sub_2CDA0 @0x2cda0 同步推进 16 步步态和 25 步状态计数。 */
        const unsigned actor_steps = 25u * SDL_Swap32LE(terrain[2]) + before[21];
        if ((actor_steps & 15u) != before[0]) {
            SDL_SetError("%s: inconsistent original actor counters", name);
            goto done;
        }
        fdps_opening_frame_time time = {before[39], actor_steps, SDL_Swap32LE(terrain[0]) != 0};
        fdps_opening_scene_restore_time(scene, time, SDL_Swap32LE(terrain[1]), before[20]);
        if (!fdps_opening_scene_draw_field_timed(scene, &session, &field, &time, read_recorded_field_clock,
                                                 &recording, NULL, pixels)) goto done;
        const unsigned differences = different_indices(expected, pixels);
        SDL_memcpy(dac, state->palette, sizeof(dac));
        fdps_terrain_clock palette_clock = {.clock = before[22], .phase = before[23]};
        fdps_media_terrain_palette(&program, stage, palette_clock.phase, dac);
        fdps_media_cycle_terrain(&program, stage, after[22], &palette_clock, dac);
        const bool dac_matches = palette_clock.phase == after[23] && !SDL_memcmp(dac, original_dac, sizeof(dac));
        if (differences || !dac_matches || recording.used != recording.count ||
            (time.actor_steps & 15u) != after[0] || time.alternate_tiles != (SDL_Swap32LE(final_terrain[0]) != 0)) {
            SDL_SetError("%s: %u VGA indices differ, palette matches=%d, clock reads=%zu, actor steps=%u/%u", name,
                         differences, dac_matches, recording.used, time.actor_steps & 15u, after[0]);
            goto done;
        }
        if (!resumed_round) {
            /* 末关原版从地图开始到首个影子约 27.6 ms，到首个单位约 28.8 ms，到信息栏小像约 30.8 ms。 */
            const unsigned shadow_us = recording.raster_us[state->layer_count];
            const unsigned sprite_us = recording.raster_us[state->layer_count + header->actor_count];
            const unsigned hud_us = recording.raster_us[recording.count - 1];
            if (shadow_us < 26500u || shadow_us > 28500u || sprite_us < shadow_us + 1000u ||
                hud_us < sprite_us + 1200u || hud_us < 29500u || hud_us > 32500u) {
                SDL_SetError("%s: unexpected map draw timing %u/%u/%u us", name, shadow_us, sprite_us, hud_us);
                goto done;
            }
        }
        split_frames += time.actor_steps - actor_steps > 1;
        const unsigned hud_phase = (SDL_Swap32LE(recording.ticks[recording.count - 1]) >> 2) & 3u;
        hud_phases |= 1u << (hud_phase == 3 ? 1 : hud_phase);
        const fdps_opening_frame_time fixed = {after[20], after[0], time.alternate_tiles};
        if (!fdps_opening_scene_draw_field(scene, &session, fixed, &field, pixels)) goto done;
        fixed_differences += different_indices(expected, pixels);
    }
    const bool phases_covered = resumed_round ? hud_phases == 7u : split_frames && fixed_differences;
    if (!phases_covered) {
        SDL_SetError("The original chapter %u drawing recording does not cover the required animation phases", stage);
        goto done;
    }
    printf("Original chapter %u battlefield: %u/%u exact VGA frames and palettes, %u frames with split actor timing. "
           "A single frame clock differs at %u indices.\n", stage, samples, samples, split_frames, fixed_differences);
    ok = true;
done:
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_final_field(fdps_disc *disc, const char *save, const char *directory) {
    static const char *const scenes[] = {"stage29-loaded", "stage29-scrolled", "stage29-returned"};
    enum { SAMPLES = 60, TILE = FDPS_TILE_PREVIEW_SIDE };
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    uint8_t pixels[VGA_W * VGA_H], expected[sizeof(pixels)];
    fdps_media_program program;
    unsigned differences = 0, palette_differences = 0;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !(scene = fdps_opening_scene_create(disc))) goto done;
    const fdps_resume_state *state = &session.active;
    if (disc->active != 2 || state->snapshot.header.stage != 29 || state->layer_count != 2) {
        SDL_SetError("Expected final chapter with two layers on CD2");
        goto done;
    }
    if (!fdps_media_load_program(disc, &program) || program.battle_tracks[29][0] != 14) {
        SDL_SetError("Expected original final chapter track and terrain palette");
        goto done;
    }
    fdps_field_view field = {
        .mode = FDPS_FIELD_FREE,
        .camera_x = state->snapshot.header.camera.x * TILE,
        .camera_y = state->snapshot.header.camera.y * TILE,
    };
    fdps_field_follow_cursor(&state->layers[0], fdps_session_cursor(&session), &field.camera_x, &field.camera_y);
    for (unsigned phase = 0; phase < SDL_arraysize(scenes); ++phase) {
        if (phase) {
            for (unsigned i = 0; i < 7; ++i) {
                if (!fdps_session_move_cursor(&session, 0, phase == 1 ? 1 : -1)) goto done;
                fdps_field_follow_cursor(&state->layers[0], fdps_session_cursor(&session),
                                         &field.camera_x, &field.camera_y);
            }
        }
        const fdps_saved_cell cursor = fdps_session_cursor(&session);
        unsigned matched = 0, palettes_matched = 0;
        for (unsigned i = 0; i < SAMPLES; ++i) {
            char name[48];
            SDL_snprintf(name, sizeof(name), "%s-%02u", scenes[phase], i);
            uint32_t clocks[40], terrain[3];
            uint8_t dac[VGA_PALETTE_SIZE], original_dac[VGA_PALETTE_SIZE];
            if (!read_reward_sample(directory, name, "-CLOCK-DATA", clocks, sizeof(clocks)) ||
                !read_reward_sample(directory, name, "-TERRAIN", terrain, sizeof(terrain)) ||
                !read_vga_sample(directory, name, original_dac, expected)) goto done;
            for (unsigned j = 0; j < SDL_arraysize(clocks); ++j) clocks[j] = SDL_Swap32LE(clocks[j]);
            if (clocks[2] != 1 || cursor.x * TILE != clocks[3] || cursor.y * TILE != clocks[1] ||
                field.camera_x != (int)clocks[7] || field.camera_y != (int)clocks[6]) {
                SDL_SetError("%s: cursor, cursor mode or camera differs", name);
                goto done;
            }
            /* sub_2CDA0 @0x2cda0 的画面时钟、单位计数和 sub_2C330 的地形相位独立。 */
            const fdps_opening_frame_time time = {clocks[20], clocks[0], SDL_Swap32LE(terrain[0]) != 0};
            if (!fdps_opening_scene_draw_field(scene, &session, time, &field, pixels)) goto done;
            const unsigned different = different_indices(expected, pixels);
            if (different)
                printf("%s: %u VGA indices differ (layer clock %u, actor clock %u, DAC clock %u)\n",
                       name, different, clocks[19], clocks[20], clocks[22]);
            differences += different;
            matched += different == 0;
            SDL_memcpy(dac, state->palette, sizeof(dac));
            fdps_media_terrain_palette(&program, 29, clocks[23], dac);
            const bool dac_matches = SDL_memcmp(dac, original_dac, sizeof(dac)) == 0;
            palettes_matched += dac_matches;
            palette_differences += !dac_matches;
        }
        printf("%s: %u/%u complete original VGA frames and %u/%u full palettes matched\n",
               scenes[phase], matched, SAMPLES, palettes_matched, SAMPLES);
    }
    ok = (!differences && !palette_differences) ||
         SDL_SetError("Final chapter: %u original VGA indices and %u full palettes differ",
                      differences, palette_differences);
done:
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_final_victory_gate(fdps_disc *disc, fdps_active_snapshot *snapshot, const char *directory) {
    fdps_session session = {.disc = disc};
    session.active.snapshot = *snapshot;
    fdps_saved_unit *target = &session.active.snapshot.actors[18];
    if (fdps_save_unit_hp(target) != 1 || fdps_session_field_outcome(&session) != FDPS_FIELD_UNRESOLVED)
        return SDL_SetError("Prepared final target must be alive before the strike");
    fdps_save_set_unit_hp(target, 0);
    fdps_field_loot events[FDPS_SAVE_ACTOR_CAPACITY];
    if (fdps_session_field_loot(&session, events) != 1 || events[0].source != 18 ||
        events[0].kind != FDPS_FIELD_LOOT_VICTORY || events[0].value != -1 ||
        fdps_session_commit_final_victory(&session, &events[0]))
        return SDL_SetError("Final victory event must wait for removal of the target");
    SDL_ClearError();
    const unsigned slot = events[0].source;
    fdps_session_remove_field_fallen(&session, &slot, 1);
    if (fdps_session_field_outcome(&session) != FDPS_FIELD_UNRESOLVED ||
        !fdps_session_commit_final_victory(&session, &events[0]) ||
        fdps_session_field_outcome(&session) != FDPS_FIELD_WON)
        return SDL_SetError("Original final victory gate differs");
    if (!read_reward_sample(directory, "LAST-STRIKE-RESULT", "-ACTORS", session.active.snapshot.actors,
                            snapshot->header.actor_count * sizeof(*snapshot->actors))) return false;
    if (fdps_save_unit_hp(target) || !(target->flags & FDPS_SAVED_UNIT_ABSENT))
        return SDL_SetError("Original final target survived the strike");
    fdps_session_finish_final_enemies(&session);
    if (!fdps_session_prepare_victory(&session, snapshot)) return false;
    const fdps_saved_unit *leader = &session.active.snapshot.actors[0];
    if (SDL_memcmp(snapshot->actors[0].learned_spells, leader->learned_spells, sizeof(leader->learned_spells)) ||
        fdps_save_unit_hp(&snapshot->roster[0]) != fdps_save_unit_max_hp(&snapshot->roster[0]))
        return SDL_SetError("Final victory changed the leader's known spells or failed to heal the roster");
    return true;
}

static bool match_final_epilogue(fdps_disc *disc, fdps_opening_view last, fdps_opening_scene *scene) {
    static const unsigned cuts[] = {44, 45, 42, 46, 43, 47};
    fdps_opening *script = fdps_opening_begin_epilogue(disc, last);
    if (!script) return false;
    const unsigned count = last.scene->snapshot.header.roster_count;
    uint8_t pixels[VGA_W * VGA_H] = {0};
    unsigned cut = 0, pages = 0;
    bool ok = true, finished = false;
    for (unsigned i = 0; ok && i <= count; ++i)
        ok = fdps_opening_scene_dialogue(scene, 29, 32 + i) && fdps_opening_scene_draw_cast_caption(scene, pixels);
    for (unsigned clock = 0; ok && clock < 10000; ++clock) {
        fdps_opening_step step;
        ok = fdps_opening_next(script, &step);
        if (!ok) break;
        fdps_opening_view view = fdps_opening_current(script);
        const unsigned stage = view.scene->snapshot.header.stage;
        if (step.kind == FDPS_OPENING_FINISHED) {
            finished = stage == 64;
            break;
        }
        if (step.kind == FDPS_OPENING_ANIMATION) {
            ok = (cut < SDL_arraysize(cuts) && step.value == cuts[cut++]) ||
                 SDL_SetError("Unexpected GOODEND SAF %u", step.value);
        } else if (step.kind == FDPS_OPENING_DIALOGUE) {
            ok = stage == 64 && fdps_opening_scene_dialogue(scene, stage, step.value);
            fdps_opening_page_result page;
            while (ok && (page = fdps_opening_scene_next_page(scene, script, NULL)) == FDPS_OPENING_PAGE_READY) {
                ++pages;
                const fdps_opening_view page_view = fdps_opening_current(script);
                if (pages == 15) {
                    /* frame-order 的第 1、3 号样本在地图合成中没有跨拍。 */
                    static const unsigned phases[] = {6, 8};
                    static const unsigned original_us[] = {22039, 22185};
                    ok = (page_view.camera_x == 144 && page_view.camera_y == 120) ||
                         SDL_SetError("Unexpected GOODEND page 15 camera (%d,%d)", page_view.camera_x, page_view.camera_y);
                    for (size_t i = 0; ok && i < SDL_arraysize(phases); ++i) {
                        const fdps_opening_frame_time time = {clock, phases[i], false};
                        unsigned map_ready_us;
                        fdps_opening_scene_restore_time(scene, time, clock, clock);
                        ok = fdps_opening_scene_draw_dialogue_timed(scene, page_view, clock, 0,
                                FDPS_OPENING_DIALOGUE_TEXT, read_fixed_sample_clock, &clock, &map_ready_us, pixels);
                        if (!ok) break;
                        ok = SDL_abs((int)map_ready_us - (int)original_us[i]) <= 10 ||
                             SDL_SetError("GOODEND page 15 actor phase %u map raster %u us, expected %u us",
                                          phases[i], map_ready_us, original_us[i]);
                        printf("GOODEND page 15 actor phase %u map raster %u/%u us (SDL/original)\n",
                               phases[i], map_ready_us, original_us[i]);
                    }
                } else if (pages != 10) {
                    ok = fdps_opening_scene_draw(scene, page_view, fdps_opening_scene_tick(scene, clock), NULL, NULL, pixels);
                }
                if (ok && (pages == 10 || pages == 15)) {
                    /* page10-raster 和 frame-order 中各箭头帧的最短叠画取样。 */
                    static const unsigned page10_overlay_us[] = {21717, 21709, 21720, 0};
                    static const unsigned page15_overlay_us[] = {21547, 0, 21550, 21545};
                    const unsigned *original_overlay_us = pages == 10 ? page10_overlay_us : page15_overlay_us;
                    const int tolerance_us = pages == 10 ? 8 : 3;
                    unsigned glyphs;
                    ok = fdps_opening_scene_draw_dialogue_timed(scene, page_view, clock, 0,
                            FDPS_OPENING_DIALOGUE_BLANK, NULL, NULL, NULL, pixels) &&
                        fdps_opening_scene_publish_page(scene, pixels, &glyphs);
                    for (unsigned arrow = 0; ok && arrow < SDL_arraysize(page10_overlay_us); ++arrow) {
                        if (!original_overlay_us[arrow]) continue;
                        unsigned overlay_us;
                        ok = fdps_opening_scene_dialogue_overlay_us(scene, 3 * arrow, &overlay_us);
                        if (!ok) break;
                        ok = SDL_abs((int)overlay_us - (int)original_overlay_us[arrow]) <= tolerance_us ||
                             SDL_SetError("GOODEND page %u arrow %u overlay %u us, original %u us",
                                          pages, arrow, overlay_us, original_overlay_us[arrow]);
                        printf("GOODEND page %u arrow %u overlay %u/%u us (SDL/original)\n",
                               pages, arrow, overlay_us, original_overlay_us[arrow]);
                    }
                }
            }
            if (ok) ok = page == FDPS_OPENING_PAGE_DONE;
        } else if (step.kind == FDPS_OPENING_FRAME) {
            ok = fdps_opening_scene_draw(scene, view, fdps_opening_scene_tick(scene, clock), NULL, NULL, pixels);
        }
    }
    fdps_opening_close(script);
    if (!ok) return false;
    if (!finished || cut != SDL_arraysize(cuts) || pages != 17)
        return SDL_SetError("GOODEND has %u pages, %u cuts, map 64 completed=%d", pages, cut, finished);
    printf("GOODEND: %u original cast captions, map 64, %u pages and %u SAF cues\n", count + 1, pages, cut);
    return true;
}

static bool read_final_dialogue_frame(const char *directory, const char *name, fdps_opening_view view,
                                      fdps_opening_frame_time *time, fdps_terrain_clock *terrain,
                                      uint8_t *dac, uint8_t *pixels) {
    enum { PALETTE_CLOCK = 22, PALETTE_PHASE = 23 };
    uint32_t clocks[40], tiles[3];
    uint8_t ignored_dac[VGA_PALETTE_SIZE];
    if (!read_reward_sample(directory, name, "-CLOCK-DATA", clocks, sizeof(clocks)) ||
        !read_reward_sample(directory, name, "-TERRAIN", tiles, sizeof(tiles)) ||
        !read_vga_sample(directory, name, dac ? dac : ignored_dac, pixels)) return false;
    for (unsigned i = 0; i < SDL_arraysize(clocks); ++i) clocks[i] = SDL_Swap32LE(clocks[i]);
    if ((int)clocks[7] != view.camera_x || (int)clocks[6] != view.camera_y ||
        (int)clocks[3] != view.cursor_x || (int)clocks[1] != view.cursor_y)
        return SDL_SetError("%s: original cursor or camera differs", name);
    /* sub_2CDA0 @0x2cda0 采动画时钟与单位计数，sub_2C330 @0x2c330 另存地形相位。 */
    *time = (fdps_opening_frame_time){clocks[20], clocks[0], SDL_Swap32LE(tiles[0]) != 0};
    if (terrain) *terrain = (fdps_terrain_clock){.clock = clocks[PALETTE_CLOCK], .phase = clocks[PALETTE_PHASE]};
    return true;
}

static bool match_final_focus_frame(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time,
                                    const char *directory, int step, unsigned motion_frame, uint8_t *pixels,
                                    const fdps_media_program *program, fdps_terrain_clock *terrain) {
    if (!directory) return fdps_opening_scene_draw_focus(scene, view, time, true, step, pixels);
    char name[32];
    uint8_t expected[VGA_W * VGA_H];
    uint8_t original_dac[VGA_PALETTE_SIZE], dac[sizeof(original_dac)];
    fdps_terrain_clock recorded;
    SDL_snprintf(name, sizeof(name), step < 0 ? "WIN29-focus-%u" : "WIN29-panel-%u",
                 step < 0 ? motion_frame : (unsigned)step);
    if (!read_final_dialogue_frame(directory, name, view, &time, &recorded, original_dac, expected) ||
        !fdps_opening_scene_draw_focus(scene, view, time, true, step, pixels)) return false;
    const unsigned stage = view.scene->snapshot.header.stage;
    SDL_memcpy(dac, view.scene->palette, sizeof(dac));
    fdps_media_terrain_palette(program, stage, terrain->phase, dac);
    if (step < 0) fdps_media_cycle_terrain(program, stage, recorded.clock, terrain, dac);
    if (terrain->clock != recorded.clock || terrain->phase != recorded.phase || SDL_memcmp(dac, original_dac, sizeof(dac)))
        return SDL_SetError("%s: original palette clock, phase or colors differ", name);
    const unsigned difference = different_indices(expected, pixels);
    return !difference || SDL_SetError("%s: %u original VGA indices differ", name, difference);
}

static bool match_final_victory_focus(fdps_disc *disc, fdps_opening_scene *scene, fdps_opening_motion *focus,
                                     fdps_opening_view page, fdps_opening_frame_time time, const char *directory,
                                     uint8_t *pixels) {
    /* sub_2BEB0 取证中的首段对白镜头位置。 */
    static const int camera_y[] = {68, 63, 58, 53, 48};
    fdps_media_program program;
    fdps_terrain_clock terrain = {0};
    if (directory) {
        /* 原版快照从 0x69bf0 开始，包含首段对白进入前最后一次换色的时钟与相位。 */
        enum { PALETTE_CLOCK = (0x69d20 - 0x69bf0) / 4, PALETTE_PHASE = (0x69d24 - 0x69bf0) / 4 };
        uint32_t before[96];
        if (!fdps_media_load_program(disc, &program) ||
            !read_reward_sample(directory, "WIN29-COLORS-BEFORE-DIALOGUE", "", before, sizeof(before))) return false;
        terrain = (fdps_terrain_clock){.clock = SDL_Swap32LE(before[PALETTE_CLOCK]),
                                      .phase = SDL_Swap32LE(before[PALETTE_PHASE])};
    }
    for (unsigned i = 0; i < SDL_arraysize(camera_y); ++i) {
        if (!fdps_opening_motion_next(focus, false) || focus->view.camera_x != 96 || focus->view.camera_y != camera_y[i])
            return SDL_SetError("WIN29 first speaker camera differs on frame %u", i);
        if (!match_final_focus_frame(scene, focus->view, time, directory, -1, i, pixels, &program, &terrain)) return false;
    }
    if (fdps_opening_motion_next(focus, false) || page.camera_x != 96 || page.camera_y != 48)
        return SDL_SetError("WIN29 first speaker camera did not stop at (96,48)");
    for (int i = 0; i < FDPS_OPENING_PANEL_STEPS; ++i)
        if (!match_final_focus_frame(scene, page, time, directory, i, 0, pixels, &program, &terrain)) return false;
    if (directory) puts("WIN29 first dialogue: 5/5 camera frames and 7/7 panel frames matched with full VGA palettes");
    return true;
}

static bool match_final_dialogue_transition(fdps_opening_scene *scene, fdps_opening_view view,
                                            const char *directory, unsigned page) {
    uint8_t pixels[VGA_W * VGA_H], expected[sizeof(pixels)], background[sizeof(pixels)];
    const bool blank_page = page < 3;
    const unsigned count = blank_page ? 1 : FDPS_MESSAGE_SLIDE_STEPS + 1;
    if (fdps_opening_scene_dialogue_has_page_break(scene) != blank_page)
        return SDL_SetError("Unexpected WIN29 dialogue control after page %u", page);
    for (unsigned i = 0; i < count; ++i) {
        char name[32];
        SDL_snprintf(name, sizeof(name), blank_page ? "WIN29-page-clear-%u" : "WIN29-close-%u",
                     blank_page ? page - 1 : i);
        fdps_opening_frame_time time;
        if (!read_final_dialogue_frame(directory, name, view, &time, NULL, NULL, expected)) return false;
        if (blank_page || !i) {
            fdps_opening_scene_restore_time(scene, time, time.clock, time.clock);
            const fdps_opening_dialogue_frame frame = blank_page ? FDPS_OPENING_DIALOGUE_BLANK : FDPS_OPENING_DIALOGUE_CLOSED;
            if (!fdps_opening_scene_draw_dialogue_timed(scene, view, time.clock, 0, frame,
                                                       read_fixed_sample_clock, &time.clock, NULL, background)) return false;
        }
        if (i < FDPS_MESSAGE_SLIDE_STEPS && !blank_page) {
            if (!fdps_opening_scene_slide_message(scene, background, FDPS_MESSAGE_SLIDE_STEPS - 1 - i, pixels))
                return false;
        } else SDL_memcpy(pixels, background, sizeof(pixels));
        const unsigned difference = different_indices(expected, pixels);
        if (difference) {
            unsigned left = VGA_W, top = VGA_H, right = 0, bottom = 0;
            for (unsigned y = 0; y < VGA_H; ++y)
                for (unsigned x = 0; x < VGA_W; ++x) {
                    if (pixels[y * VGA_STRIDE + x] == expected[y * VGA_STRIDE + x]) continue;
                    left = SDL_min(left, x);
                    top = SDL_min(top, y);
                    right = SDL_max(right, x);
                    bottom = SDL_max(bottom, y);
                }
            return SDL_SetError("%s: %u original VGA indices differ within (%u,%u)-(%u,%u)",
                                name, difference, left, top, right, bottom);
        }
    }
    printf("WIN29 page %u transition: %u/%u full original VGA frames matched\n", page, count, count);
    return true;
}

static bool match_final_victory_raster(fdps_opening_scene *scene, fdps_opening_view view, const char *directory) {
    enum { ACTORS = 13, LAYERS = 2, CLOCK = 1024, PHASE = 11, FIRST_ACTORS = 2 };
    uint8_t pixels[VGA_W * VGA_H], expected[sizeof(pixels)], dac[VGA_PALETTE_SIZE];
    if (!read_vga_sample(directory, "WIN29-page-24-0", dac, expected)) return false;
    if (view.scene->snapshot.header.stage != 63 || view.scene->snapshot.header.actor_count != ACTORS ||
        view.scene->layer_count != LAYERS ||
        view.camera_x != 216 || view.camera_y != 0)
        return SDL_SetError("Unexpected WIN29 page 24 map, actors, layer count or camera");

    /* sub_2CDA0 @0x2cda0 逐个绘制影子和小像。原版第 24 页的影子和前两个小像仍为旧相位。 */
    const unsigned crossing = LAYERS + ACTORS + FIRST_ACTORS;
    field_clock_recording trace = {.count = LAYERS + 2 * ACTORS};
    for (size_t i = 0; i < trace.count; ++i)
        trace.ticks[i] = SDL_Swap32LE(CLOCK + (i >= crossing));
    const fdps_opening_frame_time time = {.clock = CLOCK, .actor_steps = PHASE};
    fdps_opening_scene_restore_time(scene, time, CLOCK, CLOCK);
    if (!fdps_opening_scene_draw_dialogue_timed(scene, view, CLOCK, 0, FDPS_OPENING_DIALOGUE_TEXT,
            read_recorded_field_clock, &trace, NULL, pixels)) return false;
    const unsigned difference = different_indices(expected, pixels);
    if (difference || trace.used != trace.count)
        return SDL_SetError("WIN29 page 24: %u original VGA indices differ, %zu/%zu clock reads",
                            difference, trace.used, trace.count);
    /* render-clock/victory-page-24-render 记录第三个小像开始的十段间隔，这些槽都画第 1 个步态。 */
    static const unsigned original_sprite_us[] = {111, 110, 118, 100, 112, 113, 114, 163, 124, 134};
    for (size_t i = 0; i < SDL_arraysize(original_sprite_us); ++i) {
        const unsigned elapsed = trace.raster_us[crossing + i + 1] - trace.raster_us[crossing + i];
        if (SDL_abs((int)elapsed - (int)original_sprite_us[i]) > 2)
            return SDL_SetError("WIN29 page 24 actor %zu: %u us between reads, original approximately %u us",
                                i + FIRST_ACTORS + 1, elapsed, original_sprite_us[i]);
    }
    /* page24-cel-work 中同相位连续两帧的首个影子取时为 27491.9 和 27492.7 µs。 */
    const unsigned shadow_us = trace.raster_us[LAYERS];
    if (SDL_abs((int)shadow_us - 27492) > 10)
        return SDL_SetError("WIN29 page 24: first shadow reads after %u us, original approximately 27492 us", shadow_us);
    /* page24-actor-phase/page24-draw-04 使用目标帧的影子步态。
     * 各影子槽间隔约 137～138 µs，第二、第三个小像在 29410、29506 µs 取时。 */
    for (unsigned i = LAYERS; i < LAYERS + ACTORS; ++i) {
        const unsigned elapsed = trace.raster_us[i + 1] - trace.raster_us[i];
        if (elapsed < 136 || elapsed > 140)
            return SDL_SetError("WIN29 page 24 shadow %u: %u us between reads, original approximately 138 us",
                                i - LAYERS + 1, elapsed);
    }
    const unsigned before = trace.raster_us[crossing - 1], after = trace.raster_us[crossing];
    if (SDL_abs((int)before - 29410) > 64 || SDL_abs((int)after - 29506) > 64)
        return SDL_SetError("WIN29 page 24: actor clock window (%u, %u] us differs from original (29410, 29506] us",
                            before, after);
    /* page24-draw-04 在 29410.10 至 29506.35 µs 之间分开第二、第三个小像。
     * 用同一 PIT 起点计算地图和单位的所有读数，检查两个跨拍位置及更早、较晚的整幅画面。 */
    static const unsigned pit_edges_us[] = {29000, 29440, 29480, 29800};
    for (size_t i = 0; i < SDL_arraysize(pit_edges_us); ++i) {
        target_reference_clock pit = {.start_ns = (uint64_t)(CLOCK + 1) * NATIVE_FIELD_TICK_NS,
                                      .origin_ns = 1000ull * pit_edges_us[i], .next_origin_ns = UINT64_MAX};
        fdps_opening_scene_restore_time(scene, time, CLOCK, CLOCK);
        if (!fdps_opening_scene_draw_dialogue_timed(scene, view, CLOCK, 0, FDPS_OPENING_DIALOGUE_TEXT,
                read_target_reference_clock, &pit, NULL, pixels)) return false;
        const unsigned changed = different_indices(expected, pixels);
        const bool between_actors = i == 1 || i == 2;
        if (between_actors != (changed == 0))
            return SDL_SetError("WIN29 page 24: PIT edge after %u us gives %u differing indices",
                                pit_edges_us[i], changed);
        printf("WIN29 page 24: PIT edge after %u us, %u differing indices\n", pit_edges_us[i], changed);
    }
    printf("WIN29 page 24: all %zu VGA indices match when the clock advances between actors 2 and 3\n",
           sizeof(expected));
    printf("WIN29 page 24: selected clock crosses at (%u, %u] us after map draw starts\n", before, after);
    printf("WIN29 page 24: %u shadow and %zu sprite read intervals match native timings; first shadow at %u us\n",
           (unsigned)ACTORS, SDL_arraysize(original_sprite_us), shadow_us);
    return true;
}

static bool match_final_victory_script(fdps_disc *disc, const char *save, const char *directory,
                                       const char *dialogue, bool raster) {
    static const unsigned maps[] = {29, 63, 29};
    static const unsigned cuts[] = {39, 40}, music[] = {13, UINT8_MAX, 14};
    fdps_active_snapshot snapshot;
    if (!fdps_save_load_active(save, &snapshot)) return false;
    if (snapshot.header.stage != maps[0] || snapshot.header.actor_count != 19)
        return SDL_SetError("Expected the original final-chapter save");
    fdps_resume_state battle_map = {0};
    if (!fdps_resume_load_icon_map(disc, maps[0], snapshot.terrain_state, &battle_map)) return false;
    const fdps_saved_cell target = snapshot.actors[18].cell;
    const fdps_tile_attribute *attr = fdps_resume_attribute_at(&battle_map.layers[0], target.x, target.y);
    int32_t attack, defense;
    const bool terrain_ok = attr && attr->bytes_1_3[1] == 6 &&
        fdps_resume_terrain_modifiers(&battle_map, target, &attack, &defense) && !attack && !defense;
    fdps_resume_close(&battle_map);
    if (!terrain_ok) return SDL_SetError("Final target terrain class 6 must have both original percentages");
    uint32_t win;
    if (!read_reward_sample(directory, "ORIGINAL-WIN-RESULT", "", &win, sizeof(win)) || SDL_Swap32LE(win) != 2 ||
        !match_final_victory_gate(disc, &snapshot, directory)) return false;
    fdps_opening *script = fdps_opening_begin_victory(disc, &snapshot, 144, 48);
    if (!script) return false;
    fdps_opening_scene *scene = fdps_opening_scene_create(disc);
    unsigned map = 0, cut = 0, track = 0, flashes = 0, pages = 0;
    uint8_t pixels[VGA_W * VGA_H];
    bool ok = false;
    for (unsigned clock = 0; scene && clock < 10000; ++clock) {
        fdps_opening_step step;
        if (!fdps_opening_next(script, &step)) break;
        fdps_opening_view view = fdps_opening_current(script);
        const unsigned stage = view.scene->snapshot.header.stage;
        if (stage != maps[map]) {
            if (map + 1 >= SDL_arraysize(maps) || stage != maps[map + 1]) {
                SDL_SetError("Unexpected WIN29 map %u", stage);
                break;
            }
            ++map;
        }
        if (step.kind == FDPS_OPENING_FINISHED) {
            ok = (map + 1 == SDL_arraysize(maps) && cut == SDL_arraysize(cuts) && track == SDL_arraysize(music) &&
                  flashes == 6 && pages == 90) ||
                 SDL_SetError("WIN29 has %u maps, %u cuts, %u CD cues, %u flashes and %u pages",
                              map + 1, cut, track, flashes, pages);
            break;
        }
        if (step.kind == FDPS_OPENING_ANIMATION) {
            if (cut >= SDL_arraysize(cuts) || step.value != cuts[cut++]) {
                SDL_SetError("Unexpected WIN29 SAF %u", step.value);
                break;
            }
        } else if (step.kind == FDPS_OPENING_MUSIC) {
            if (track >= SDL_arraysize(music) || step.value != music[track++]) {
                SDL_SetError("Unexpected WIN29 CD cue %u", step.value);
                break;
            }
        } else if (step.kind == FDPS_OPENING_BRIGHTEN) {
            if (step.value != (flashes & 1u ? 0u : 64u)) {
                SDL_SetError("Unexpected WIN29 brightness %u", step.value);
                break;
            }
            ++flashes;
        } else if (step.kind == FDPS_OPENING_DIALOGUE) {
            if (!fdps_opening_scene_dialogue(scene, stage, step.value)) break;
            fdps_opening_page_result page;
            fdps_opening_page_entry entry;
            while ((page = fdps_opening_scene_next_page(scene, script, &entry)) == FDPS_OPENING_PAGE_READY) {
                ++pages;
                const fdps_opening_view page_view = fdps_opening_current(script);
                const fdps_opening_frame_time time = fdps_opening_scene_tick(scene, clock);
                if (pages == 1 && (!entry.opens_panel ||
                    !match_final_victory_focus(disc, scene, &entry.focus, page_view, time, dialogue, pixels))) break;
                if (dialogue && pages <= 3 &&
                    !match_final_dialogue_transition(scene, page_view, dialogue, pages)) break;
                if (!fdps_opening_scene_draw(scene, page_view, time, NULL, NULL, pixels)) break;
                if (raster && pages == 24 && !match_final_victory_raster(scene, page_view, directory)) break;
                if (raster && (pages == 1 || pages == 24)) {
                    /* render-clock 同时记录地图完成与开始等回扫的原版时点。 */
                    const unsigned native_us = pages == 1 ? 22420u : 21920u;
                    unsigned glyphs, overlay_us;
                    if (!fdps_opening_scene_draw_dialogue_timed(scene, page_view, clock, 0,
                            FDPS_OPENING_DIALOGUE_BLANK, NULL, NULL, NULL, pixels) ||
                        !fdps_opening_scene_publish_page(scene, pixels, &glyphs) ||
                        !fdps_opening_scene_dialogue_overlay_us(scene, 0, &overlay_us)) break;
                    if (SDL_abs((int)overlay_us - (int)native_us) > 25) {
                        SDL_SetError("WIN29 page %u overlay: %u us, original approximately %u us", pages, overlay_us,
                                     native_us);
                        break;
                    }
                    printf("WIN29 page %u overlay: %u us, original approximately %u us\n", pages, overlay_us, native_us);
                }
            }
            if (page != FDPS_OPENING_PAGE_DONE) break;
        } else if (!fdps_opening_scene_draw(scene, view, fdps_opening_scene_tick(scene, clock), NULL, NULL, pixels)) {
            break;
        }
    }
    if (ok) puts("WIN29: original terrain class 6, map transfers 29 -> 63 -> 29, 90 pages, 3 flashes, 2 SAF and 3 CD cues");
    if (ok) ok = match_final_epilogue(disc, fdps_opening_current(script), scene);
    fdps_opening_scene_close(scene);
    fdps_opening_close(script);
    return ok;
}

static uint8_t *read_reference_saf(SDL_IOStream *file, const fdps_vfs *archive, const char *name, fdps_saf *saf) {
    const fdps_vfs_entry *entry = fdps_vfs_find(archive, name);
    uint8_t *bytes = NULL;
    if (entry && (uint64_t)entry->offset + entry->size <= LONG_MAX && (bytes = SDL_malloc(entry->size)) &&
        SDL_SeekIO(file, (long)entry->offset, SDL_IO_SEEK_SET) >= 0 && SDL_ReadIO(file, bytes, entry->size) == entry->size &&
        fdps_saf_open(saf, bytes, entry->size) == 0) return bytes;
    SDL_free(bytes);
    SDL_SetError("Cannot read original %s", name);
    return NULL;
}

/* sub_1DD30 @0x1dd30 绘制浮字和升级面板期间保留战场基色。 */
static bool match_field_ai_reward_frame(fdps_opening_scene *scene, const fdps_session *session,
                                        const char *directory, const char *name, const uint32_t terrain[3],
                                        const fdps_attack_animation *exchange, unsigned step, bool level) {
    enum { TILE = FDPS_TILE_PREVIEW_SIDE };
    uint32_t world[40];
    uint8_t expected[VGA_W * VGA_H], pixels[sizeof(expected)], dac[VGA_PALETTE_SIZE];
    if (!read_reward_sample(directory, name, "-WORLD", world, sizeof(world)) ||
        !read_vga_sample(directory, name, dac, expected)) return false;
    const unsigned clock = SDL_Swap32LE(world[20]);
    const fdps_field_view field = {.mode = FDPS_FIELD_PHASE, .camera_x = (int)SDL_Swap32LE(world[7]),
                                                           .camera_y = (int)SDL_Swap32LE(world[6])};
    fdps_opening_scene_restore_time(scene, (fdps_opening_frame_time){clock, SDL_Swap32LE(world[0]),
                                    SDL_Swap32LE(terrain[0]) != 0}, SDL_Swap32LE(terrain[1]), clock);
    const fdps_opening_frame_time time = fdps_opening_scene_tick(scene, clock);
    const fdps_saved_unit *unit = &session->active.snapshot.actors[exchange->experience_actor];
    if (!fdps_opening_scene_draw_field(scene, session, time, &field, pixels)) return false;
    if (!(level ? fdps_opening_scene_draw_level(scene, unit->icon_id, clock, pixels) :
          fdps_opening_scene_experience(scene, unit->cell.x * TILE - field.camera_x,
                                      unit->cell.y * TILE - field.camera_y, exchange->experience, step, pixels)))
        return false;
    const unsigned differences = different_indices(expected, pixels);
    const bool same_palette = SDL_memcmp(dac, session->active.palette, sizeof(dac)) == 0;
    return (!differences && same_palette) || SDL_SetError("%s: %u VGA indices differ, palette matches=%d",
                                                          name, differences, same_palette);
}

/* sub_12E50 @0x12e50 结算反击成长后返回，sub_1DD30 @0x1dd30 写入剩余经验。 */
static bool match_field_ai_reward(fdps_session *session, fdps_opening_scene *scene, const char *directory,
                                  const fdps_attack_animation *exchange, uint32_t counter_tick) {
    const unsigned amount_index = (0x69cec - 0x69cc8) / sizeof(uint32_t);
    const unsigned tick_index = (0x69d64 - 0x69cc8) / sizeof(uint32_t);
    fdps_saved_unit expected[FDPS_SAVE_ACTOR_CAPACITY];
    uint32_t world[40], recipient, seed, final_seed;
    const size_t bytes = session->active.snapshot.header.actor_count * sizeof(*expected);
    if (!read_reward_sample(directory, "EXPERIENCE-RECIPIENT", "", &recipient, sizeof(recipient)) ||
        !read_reward_sample(directory, "EXPERIENCE-ENTERED", "-WORLD", world, sizeof(world)) ||
        !read_reward_sample(directory, "EXPERIENCE-ENTERED", "-RNG", &seed, sizeof(seed))) return false;
    const unsigned actor = SDL_Swap32LE(recipient), amount = SDL_Swap32LE(world[amount_index]);
    const uint32_t entered = SDL_Swap32LE(world[tick_index]);
    if (actor != exchange->experience_actor || amount != exchange->experience || !amount)
        return SDL_SetError("Enemy counterattack granted %u EXP to actor %u, original grants %u to actor %u",
                            (unsigned)exchange->experience, (unsigned)exchange->experience_actor, amount, actor);
    fdps_field_random_advance(&session->field_random_state, entered - counter_tick);
    if (session->field_random_state != SDL_Swap32LE(seed))
        return SDL_SetError("Enemy counterattack reaches the reward with a different RNG state");
    if (!read_reward_sample(directory, "EXPERIENCE-00", "-WORLD", world, sizeof(world))) return false;
    const uint32_t first = SDL_Swap32LE(world[tick_index]);
    if (!read_reward_sample(directory, "LEVEL-GROWTH", "-WORLD", world, sizeof(world)) ||
        !read_reward_sample(directory, "LEVEL-GROWTH", "-RNG", &seed, sizeof(seed)) ||
        !read_reward_sample(directory, "LEVEL-FIRST", "-RNG", &final_seed, sizeof(final_seed)) ||
        !read_reward_sample(directory, "EXPERIENCE-RESULT", "-ACTORS", expected, bytes)) return false;
    const uint32_t growth = SDL_Swap32LE(world[tick_index]);
    if (growth - first != 14u) return SDL_SetError("Unexpected original experience animation duration");
    uint32_t terrain[3];
    for (unsigned step = 0; step < 15; ++step) {
        char name[20];
        SDL_snprintf(name, sizeof(name), "experience-%02u", step);
        if (!read_reward_sample(directory, name, "-TERRAIN", terrain, sizeof(terrain)) ||
            !match_field_ai_reward_frame(scene, session, directory, name, terrain, exchange, step, false)) return false;
    }
    fdps_saved_unit *unit = &session->active.snapshot.actors[actor];
    const fdps_saved_unit before = *unit;
    fdps_field_random_advance(&session->field_random_state, growth - entered);
    if (session->field_random_state != SDL_Swap32LE(seed))
        return SDL_SetError("The experience presentation reaches growth with a different RNG state");
    uint8_t remaining;
    if (!fdps_session_apply_field_growth(session, actor, exchange->experience, &remaining)) return false;
    if (unit->experience != before.experience)
        return SDL_SetError("Enemy experience was written before the original level presentation ended");
    /* 从最后一帧浮字的地形时钟继续绘制首个升级画面。 */
    if (!fdps_opening_scene_prepare_level(scene, &before, unit) ||
        !match_field_ai_reward_frame(scene, session, directory, "level-first", terrain, exchange, 0, true)) return false;
    unit->experience = remaining;
    const uint8_t *actual = (const uint8_t *)session->active.snapshot.actors;
    const uint8_t *original = (const uint8_t *)expected;
    bool matches = session->field_random_state == SDL_Swap32LE(final_seed);
    if (!matches) printf("Growth RNG is 0x%08" PRIx32 ", original 0x%08" PRIx32 "\n",
                         session->field_random_state, SDL_Swap32LE(final_seed));
    for (size_t i = 0; i < bytes; ++i) {
        if (actual[i] == original[i]) continue;
        printf("Growth actor %zu byte 0x%zx is %u, original %u\n",
               i / sizeof(*expected), i % sizeof(*expected), (unsigned)actual[i], (unsigned)original[i]);
        matches = false;
    }
    if (!matches || unit->level != before.level + 1u)
        return SDL_SetError("Original enemy counterattack growth differs");
    printf("Event 44 growth: actor %u, %u EXP, level %u -> %u, %u EXP remaining, %zu actor bytes and RNG match\n",
           actor, amount, (unsigned)before.level, (unsigned)unit->level, (unsigned)remaining, bytes);
    puts("Event 44 growth: 15 original floating text frames and the first level frame match in every VGA index and palette byte");
    return true;
}

/* 事件 44 后的原版 sub_12E50 @0x12e50 与 sub_18D60 @0x18d60。
 * 用同一交战前记录和随机状态重放攻防，完整比较结算后的单位表。 */
static bool match_field_ai_attack(fdps_disc *disc, const char *save, const char *directory,
                                  const char *label, bool counter, bool reward) {
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_vfs action = {0};
    uint32_t args[3], turn, count, seed, clocks[2][40];
    fdps_saved_unit after[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_field_attack_timing timing = {.settle = 12};
    const fdps_saved_unit *duel[2];
    SDL_IOStream *file = NULL;
    bool ok = false;
    char action_name[32], start_name[32], counter_name[32], after_name[32];
    SDL_snprintf(action_name, sizeof(action_name), "%s-ACTION", label);
    SDL_snprintf(start_name, sizeof(start_name), "%s-START", label);
    SDL_snprintf(counter_name, sizeof(counter_name), "%s-COUNTER", label);
    SDL_snprintf(after_name, sizeof(after_name), "%s-AFTER", label);
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !read_reward_sample(directory, label, "-ARGS", args, sizeof(args)) ||
        !read_reward_sample(directory, action_name, "-TURN", &turn, sizeof(turn)) ||
        !read_reward_sample(directory, action_name, "-COUNT", &count, sizeof(count)) ||
        !read_reward_sample(directory, start_name, "-RNG", &seed, sizeof(seed)) ||
        (counter && (!read_reward_sample(directory, start_name, "-WORLD", clocks[0], sizeof(clocks[0])) ||
                     !read_reward_sample(directory, counter_name, "-WORLD", clocks[1], sizeof(clocks[1]))))) goto done;
    count = SDL_Swap32LE(count);
    turn = SDL_Swap32LE(turn);
    const unsigned actor = SDL_Swap32LE(args[1]), target = SDL_Swap32LE(args[2]);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    if (snapshot->header.stage != 27 || count > SDL_arraysize(snapshot->actors) ||
        turn != 2 || actor >= count || target >= count) {
        SDL_SetError("Invalid event 44 enemy encounter");
        goto done;
    }
    snapshot->header.turn = (uint8_t)turn;
    snapshot->header.actor_count = (uint8_t)count;
    const size_t bytes = count * sizeof(*after);
    if (!read_reward_sample(directory, action_name, "-ACTORS", snapshot->actors, bytes) ||
        !read_reward_sample(directory, after_name, "-ACTORS", after, bytes) ||
        !fdps_save_validate_active(snapshot) || !fdps_session_begin_field_ai(&session, actor, false, NULL) ||
        !fdps_session_target_pair(&session, &duel[0], &duel[1])) goto done;
    if (duel[0] != &snapshot->actors[actor] || duel[1] != &snapshot->actors[target]) {
        SDL_SetError("Enemy attack %s targets the wrong actor after event 44", label);
        goto done;
    }
    char *path = fdps_disc_hdd_path(disc, "FIGACT.VFS");
    if (path) file = fd_open_asset(path);
    SDL_free(path);
    if (!file || fdps_vfs_open(&action, file) != 0) {
        SDL_SetError("Cannot read original FIGACT.VFS");
        goto done;
    }
    for (unsigned i = 0; i < SDL_arraysize(duel); ++i) {
        char name[16];
        SDL_snprintf(name, sizeof(name), "ACT%03u.SAF", (unsigned)duel[i]->icon_id);
        fdps_saf clip;
        uint8_t *data = read_reference_saf(file, &action, name, &clip);
        if (!data) goto done;
        bool complete = true;
        for (unsigned j = 0; complete && j < clip.info.entries[FDPS_SAF_FRAMES]; ++j) {
            fdps_saf_frame frame;
            complete = fdps_saf_read_frame(&clip, j, &frame) == 0;
            if (complete) timing.action[i] += (unsigned)SDL_max(1, frame.duration_ticks);
        }
        SDL_free(data);
        if (!complete) {
            SDL_SetError("Cannot read timing from %s", name);
            goto done;
        }
    }
    /* WORLD 从 0x69cc8 读取，0x69d64 是 25 Hz 游戏计数。 */
    const unsigned attack_clock = (0x69d64 - 0x69cc8) / sizeof(uint32_t);
    fdps_attack_hit hit;
    session.field_random_state = SDL_Swap32LE(seed);
    if (!fdps_session_begin_field_attack(&session) ||
        !fdps_session_roll_field_attack(&session, FDPS_FIELD_STRIKE, &hit)) goto done;
    if (counter) {
        const uint32_t elapsed = SDL_Swap32LE(clocks[1][attack_clock]) - SDL_Swap32LE(clocks[0][attack_clock]);
        uint32_t counter_seed;
        if (elapsed != timing.action[0] + timing.settle - 1u) {
            SDL_SetError("Enemy attack %s has %" PRIu32 " original ticks before the counter", label, elapsed);
            goto done;
        }
        if (!read_reward_sample(directory, counter_name, "-RNG", &counter_seed, sizeof(counter_seed))) goto done;
        fdps_field_random_advance(&session.field_random_state, elapsed);
        if (session.field_random_state != SDL_Swap32LE(counter_seed)) {
            SDL_SetError("Enemy attack %s reaches the counter with a different RNG state", label);
            goto done;
        }
        if (!fdps_session_roll_field_attack(&session, FDPS_FIELD_COUNTER, &hit)) goto done;
    }
    fdps_attack_animation exchange;
    if (!fdps_session_commit_field_encounter(&session, &exchange)) goto done;
    if (exchange.strikes != 1 || exchange.counterstrikes != (counter ? 1u : 0u)) {
        SDL_SetError("Enemy attack %s has a different strike count", label);
        goto done;
    }
    for (size_t i = 0; i < bytes; ++i) {
        if (((const uint8_t *)snapshot->actors)[i] == ((const uint8_t *)after)[i]) continue;
        SDL_SetError("Enemy encounter actor %zu byte 0x%zx differs: actual %u, original %u",
                     i / sizeof(*after), i % sizeof(*after), (unsigned)((const uint8_t *)snapshot->actors)[i],
                     (unsigned)((const uint8_t *)after)[i]);
        goto done;
    }
    printf("Event 44 %s: actor %u attacks %u, %u strike(s), %u counterstrike(s), %zu actor bytes match\n",
           label, actor, target, (unsigned)exchange.strikes, (unsigned)exchange.counterstrikes, bytes);
    ok = !reward || ((scene = fdps_opening_scene_create(disc)) &&
                     match_field_ai_reward(&session, scene, directory, &exchange, SDL_Swap32LE(clocks[1][attack_clock])));
done:
    fdps_vfs_close(&action);
    if (file) SDL_CloseIO(file);
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

/* sub_10010 @0x10010 提交行动位后，sub_2BEB0 @0x2beb0 输出实际战场。 */
static bool match_field_ai_returns(fdps_disc *disc, const char *save, const char *directory) {
    static const struct { const char *name; const char *sample; unsigned actor; } returns[] = {
        {"first-return", "FIRST-RETURN", 14}, {"second-return", "SECOND-RETURN", 18},
    };
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_media_program program;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !fdps_media_load_program(disc, &program) || !(scene = fdps_opening_scene_create(disc))) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    if (disc->active != 2 || snapshot->header.stage != 27 || snapshot->header.turn != 2) {
        SDL_SetError("Expected the original event 44 save on CD2");
        goto done;
    }
    for (size_t i = 0; i < SDL_arraysize(returns); ++i) {
        const char *name = returns[i].name;
        const char *sample = returns[i].sample;
        const unsigned actor = returns[i].actor;
        uint8_t pixels[VGA_W * VGA_H], expected[sizeof(pixels)];
        uint8_t dac[VGA_PALETTE_SIZE], original_dac[sizeof(dac)];
        uint32_t count, clocks[40], terrain[3];
        if (!read_reward_sample(directory, sample, "-COUNT", &count, sizeof(count)) ||
            !read_reward_sample(directory, sample, "-WORLD", clocks, sizeof(clocks)) ||
            !read_reward_sample(directory, sample, "-TERRAIN", terrain, sizeof(terrain)) ||
            !read_vga_sample(directory, name, original_dac, expected)) goto done;
        count = SDL_Swap32LE(count);
        if (count != 52 || count > SDL_arraysize(snapshot->actors)) {
            SDL_SetError("%s: invalid original actor count %" PRIu32, name, count);
            goto done;
        }
        snapshot->header.actor_count = (uint8_t)count;
        if (!read_reward_sample(directory, sample, "-ACTORS", snapshot->actors, count * sizeof(*snapshot->actors)) ||
            !fdps_save_validate_active(snapshot)) goto done;
        for (size_t j = 0; j < SDL_arraysize(clocks); ++j) clocks[j] = SDL_Swap32LE(clocks[j]);
        if (clocks[2] || !(snapshot->actors[actor].flags & FDPS_SAVED_UNIT_ACTED)) {
            SDL_SetError("%s: original return did not hide the cursor and commit the action", name);
            goto done;
        }
        const fdps_opening_frame_time time = {clocks[20], clocks[0], SDL_Swap32LE(terrain[0]) != 0};
        const fdps_field_view field = {.mode = FDPS_FIELD_PHASE, .camera_x = (int)clocks[7], .camera_y = (int)clocks[6]};
        if (!fdps_opening_scene_draw_field(scene, &session, time, &field, pixels)) goto done;
        SDL_memcpy(dac, session.active.palette, sizeof(dac));
        fdps_media_terrain_palette(&program, snapshot->header.stage, clocks[23], dac);
        const unsigned differences = different_indices(expected, pixels);
        if (differences || SDL_memcmp(dac, original_dac, sizeof(dac))) {
            SDL_SetError("%s: %u VGA indices differ, palette matches=%d", name, differences,
                         SDL_memcmp(dac, original_dac, sizeof(dac)) == 0);
            goto done;
        }
        printf("%s: cursor hidden, actor %u committed, 64000 VGA indices and full palette match\n", name, actor);
    }
    ok = true;
done:
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

/* 使用原版提交画面时的地图、单位和箭头计数，对照完整显存。 */
static bool match_defeat_prelude(fdps_disc *disc, const char *save, const char *directory) {
    static const struct { const char *name; unsigned count; } phases[] = {
        {"poison-saf", 20}, {"poison-number", 22}, {"fall-spin", 13}, {"fall-explosion", 12},
        {"dialogue-open", 6}, {"dialogue-open-empty", 1}, {"dialogue-page-1", 16},
        {"dialogue-page-break", 1}, {"dialogue-page-2", 16},
        {"dialogue-close", 6}, {"dialogue-close-clear", 1}, {"battle-before-gameover", 1},
    };
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_vfs misc = {0}, base = {0};
    fdps_saf poison, explosion;
    uint8_t *poison_bytes = NULL, *explosion_bytes = NULL;
    SDL_IOStream *file = NULL;
    uint8_t pixels[VGA_W * VGA_H], background[sizeof(pixels)], expected[sizeof(pixels)];
    unsigned total = 0, differences = 0;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !(scene = fdps_opening_scene_create(disc)) || !fdps_opening_scene_dialogue(scene, 0, 15)) goto done;
    char *path = fdps_disc_hdd_path(disc, "MISC.VFS");
    if (path) file = fd_open_asset(path);
    SDL_free(path);
    if (!file || fdps_vfs_open(&misc, file) != 0 ||
        fdps_vfs_open_nested(&base, file, fdps_vfs_find(&misc, "BASEANI.VFS")) != 0) {
        SDL_SetError("Cannot open original defeat resources");
        goto done;
    }
    poison_bytes = read_reference_saf(file, &misc, "POSEFF.SAF", &poison);
    explosion_bytes = read_reference_saf(file, &base, "EXPLO.SAF", &explosion);
    if (!poison_bytes || !explosion_bytes) goto done;

    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const size_t actor_bytes = snapshot->header.actor_count * sizeof(*snapshot->actors);
    enum { POISON, NUMBER, SPIN, EXPLOSION, OPEN, EMPTY, PAGE_ONE, PAGE_BREAK, PAGE_TWO, CLOSE, CLEAR };
    for (unsigned phase = 0; phase < SDL_arraysize(phases); ++phase) {
        unsigned matched = 0;
        for (unsigned index = 0; index < phases[phase].count; ++index) {
            char name[48];
            SDL_snprintf(name, sizeof(name), "%s-%02u", phases[phase].name, index);
            uint32_t clocks[40], terrain[3];
            if (!read_reward_sample(directory, name, "-CLOCK-DATA", clocks, sizeof(clocks)) ||
                !read_reward_sample(directory, name, "-TERRAIN", terrain, sizeof(terrain)) ||
                !read_reward_sample(directory, name, "-ACTORS", snapshot->actors, actor_bytes) ||
                !read_reward_sample(directory, name, "-PIXELS", expected, sizeof(expected))) goto done;
            for (unsigned i = 0; i < SDL_arraysize(clocks); ++i) clocks[i] = SDL_Swap32LE(clocks[i]);
            /* 0x69cc8 至 0x69d67 保存原版在这一帧使用的单位计数、镜头和光标。 */
            const fdps_opening_frame_time time = {clocks[20], clocks[0], SDL_Swap32LE(terrain[0]) != 0};
            const fdps_field_view field = {.mode = clocks[2] ? FDPS_FIELD_PHASE_CURSOR : FDPS_FIELD_PHASE,
                .camera_x = (int)clocks[7], .camera_y = (int)clocks[6],
                .cursor_x = (int)clocks[3], .cursor_y = (int)clocks[1]};
            const fdps_opening_view view = {&session.active, field.camera_x, field.camera_y, field.cursor_x, field.cursor_y};
            const fdps_saved_unit *actor = &snapshot->actors[2];
            const int x = FDPS_TILE_PREVIEW_SIDE * actor->cell.x - field.camera_x;
            const int y = FDPS_TILE_PREVIEW_SIDE * actor->cell.y - field.camera_y;
            if (phase == OPEN || phase == EMPTY) {
                if (!fdps_opening_scene_slide_message(scene, background, phase == EMPTY ? 6u : index, pixels)) goto done;
            } else if (phase == PAGE_BREAK) {
                unsigned clock = time.clock;
                fdps_opening_scene_restore_time(scene, time, clock, clock);
                if (!fdps_opening_scene_dialogue_has_page_break(scene) ||
                    !fdps_opening_scene_draw_dialogue_timed(scene, view, clock, 0, FDPS_OPENING_DIALOGUE_BLANK,
                                                           read_fixed_sample_clock, &clock, NULL, pixels)) goto done;
            } else if (phase == PAGE_ONE || phase == PAGE_TWO) {
                uint32_t wait_clock;
                if (!read_reward_sample(directory, name, "-WAIT-CLOCK", &wait_clock, sizeof(wait_clock))) goto done;
                fdps_saved_cell focus = {(uint8_t)(field.cursor_x / FDPS_TILE_PREVIEW_SIDE),
                                         (uint8_t)(field.cursor_y / FDPS_TILE_PREVIEW_SIDE)};
                if ((!index && fdps_opening_scene_next_dialogue(scene, snapshot, &focus) != FDPS_OPENING_PAGE_READY) ||
                    !fdps_opening_scene_draw_dialogue(scene, view, time, SDL_Swap32LE(wait_clock), pixels)) goto done;
            } else if (phase == CLOSE || phase == CLEAR) {
                if (phase == CLOSE && !index && fdps_opening_scene_dialogue_has_page_break(scene)) {
                    SDL_SetError("Unexpected extra defeat dialogue page");
                    goto done;
                }
                if (phase == CLOSE && !index &&
                    !fdps_opening_scene_draw_field(scene, &session, time, &field, background)) goto done;
                if (phase == CLOSE) {
                    if (!fdps_opening_scene_slide_message(scene, background, 5u - index, pixels)) goto done;
                } else SDL_memcpy(pixels, background, sizeof(pixels));
            } else {
                if (!fdps_opening_scene_draw_field(scene, &session, time, &field, pixels)) goto done;
                if (phase == POISON && !fdps_opening_scene_field_saf(scene, &poison, index / 2u,
                                                                     x - 48, y - 54, true, pixels, NULL)) goto done;
                if (phase == NUMBER && !fdps_opening_scene_field_number(scene, x, y,
                    fdps_save_unit_max_hp(actor) / 10u, 0, index, pixels)) goto done;
                if (phase == EXPLOSION && !fdps_opening_scene_field_saf(scene, &explosion, index,
                                                                        x - 24, y - 30, true, pixels, NULL)) goto done;
                if (phase == EXPLOSION && index + 1 == phases[phase].count)
                    SDL_memcpy(background, pixels, sizeof(pixels));
            }
            const unsigned different = different_indices(expected, pixels);
            if (different) printf("%s: %u VGA indices differ\n", name, different);
            differences += different;
            matched += different == 0;
            ++total;
        }
        printf("%s: %u/%u complete original VGA frames matched\n", phases[phase].name, matched, phases[phase].count);
    }
    if (differences) SDL_SetError("Defeat prelude: %u of %zu VGA indices differ", differences, total * sizeof(pixels));
    else printf("Defeat prelude: %u DOSBox-X frames, %zu VGA indices matched\n", total, total * sizeof(pixels));
    ok = differences == 0;
done:
    SDL_free(poison_bytes);
    SDL_free(explosion_bytes);
    fdps_vfs_close(&base);
    fdps_vfs_close(&misc);
    if (file) SDL_CloseIO(file);
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_reward_frame(fdps_opening_scene *scene, const fdps_session *session, const char *directory,
                               const char *name, unsigned amount, unsigned step) {
    uint8_t pixels[VGA_W * VGA_H], reference[sizeof(pixels)];
    uint32_t camera_x, camera_y;
    if (!read_reward_sample(directory, name, "-CAMERA-X", &camera_x, sizeof(camera_x)) ||
        !read_reward_sample(directory, name, "-CAMERA-Y", &camera_y, sizeof(camera_y)) ||
        !read_frame(directory, name, reference)) return false;
    /* 二维图块、地图单位和面板小像分别取相位，逐一比较完整 VGA 缓冲。 */
    const fdps_field_view field = {.mode = FDPS_FIELD_PHASE, .camera_x = (int)SDL_Swap32LE(camera_x),
                                                           .camera_y = (int)SDL_Swap32LE(camera_y)};
    const fdps_saved_unit *actor = &session->active.snapshot.actors[0];
    const int x = FDPS_TILE_PREVIEW_SIDE * actor->cell.x - field.camera_x;
    const int y = FDPS_TILE_PREVIEW_SIDE * actor->cell.y - field.camera_y;
    unsigned best = sizeof(reference);
    for (unsigned tile = 0; tile < 2; ++tile) {
        for (unsigned step_clock = 0; step_clock < 12; step_clock += 4) {
            for (unsigned clock = 0; clock < 12; clock += 4) {
                const fdps_opening_frame_time time = {clock, step_clock, tile != 0};
                if (!fdps_opening_scene_draw_field(scene, session, time, &field, pixels) ||
                    !(amount ? fdps_opening_scene_experience(scene, x, y, amount, step, pixels) :
                               fdps_opening_scene_draw_level(scene, actor->icon_id, time.clock, pixels))) return false;
                const unsigned different = different_indices(reference, pixels);
                if (!different) {
                    printf("%s: all %zu VGA indices matched\n", name, sizeof(reference));
                    return true;
                }
                best = SDL_min(best, different);
            }
        }
    }
    return SDL_SetError("%s: %u of %zu VGA indices differ", name, best, sizeof(reference));
}

static bool match_reward_presentation(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    uint32_t amounts[2], seed;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !(scene = fdps_opening_scene_create(disc)) ||
        !read_reward_sample(directory, "REWARD-EXP-AMOUNT", "", &amounts[0], sizeof(amounts[0])) ||
        !read_reward_sample(directory, "REWARD-EXP-NEXT-AMOUNT", "", &amounts[1], sizeof(amounts[1])) ||
        !read_reward_sample(directory, "REWARD-LEVEL-SEED", "", &seed, sizeof(seed))) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const size_t bytes = snapshot->header.actor_count * sizeof(snapshot->actors[0]);
    for (unsigned i = 0; i < SDL_arraysize(amounts); ++i) {
        static const unsigned steps[] = {0, 4, 9, 14};
        for (size_t j = 0; j < SDL_arraysize(steps); ++j) {
            char name[32];
            SDL_snprintf(name, sizeof(name), "REWARD-EXP-%u-%u", i, steps[j]);
            if (!read_reward_sample(directory, name, "-ACTORS", snapshot->actors, bytes)) goto done;
            if (!fdps_save_validate_active(snapshot)) {
                SDL_SetError("Invalid original actors for %s", name);
                goto done;
            }
            if (!match_reward_frame(scene, &session, directory, name, SDL_Swap32LE(amounts[i]), steps[j])) goto done;
        }
    }
    if (!read_reward_sample(directory, "REWARD-LEVEL-BEFORE", "-ACTORS", snapshot->actors, bytes)) goto done;
    fdps_saved_unit *hero = &snapshot->actors[0];
    /* 原版的取数断点已越过等级加一，回到公开成长入口的前置状态。 */
    --hero->level;
    const fdps_saved_unit before = *hero;
    session.field_random_state = SDL_Swap32LE(seed);
    uint8_t remainder;
    fdps_saved_unit expected[FDPS_SAVE_ACTOR_CAPACITY];
    if (!fdps_session_apply_field_growth(&session, 0, (uint8_t)SDL_Swap32LE(amounts[1]), &remainder) ||
        !read_reward_sample(directory, "REWARD-LEVEL", "-ACTORS", expected, bytes)) goto done;
    if (SDL_memcmp(snapshot->actors, expected, bytes)) {
        SDL_SetError("The level-up changed different actor bytes from the original");
        goto done;
    }
    if (!read_reward_sample(directory, "TURN-3", "-ACTORS", expected, bytes)) goto done;
    if (remainder != expected[0].experience) {
        SDL_SetError("The experience carried into turn 3 differs from the original");
        goto done;
    }
    printf("Level-up: all %zu actor bytes and %u remaining EXP matched\n", bytes, (unsigned)remainder);
    ok = fdps_opening_scene_prepare_level(scene, &before, hero) &&
         match_reward_frame(scene, &session, directory, "REWARD-LEVEL", 0, 0);
done:
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_loot_presentation(fdps_disc *disc, const char *save, const char *directory) {
    static const uint16_t digits[11] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    uint8_t drop[3], reference[VGA_W * VGA_H], pixels[sizeof(reference)];
    uint32_t camera_x, camera_y;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !(scene = fdps_opening_scene_create(disc)) ||
        !read_reward_sample(directory, "REWARD", "", drop, sizeof(drop)) ||
        !read_reward_sample(directory, "REWARD-MESSAGE", "-CAMERA-X", &camera_x, sizeof(camera_x)) ||
        !read_reward_sample(directory, "REWARD-MESSAGE", "-CAMERA-Y", &camera_y, sizeof(camera_y)) ||
        !read_frame(directory, "REWARD-MESSAGE", reference)) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const size_t bytes = snapshot->header.actor_count * sizeof(*snapshot->actors);
    if (!read_reward_sample(directory, "REWARD-MESSAGE", "-ACTORS", snapshot->actors, bytes) ||
        !fdps_save_validate_active(snapshot)) goto done;
    const bool item = drop[0] == FDPS_FIELD_LOOT_ITEM;
    const unsigned value = (unsigned)drop[1] | (unsigned)drop[2] << 8;
    const fdps_text_values values = {.common = {{.fragment = 201u + value, .present = item}},
                                     .decimal_glyphs = &digits, .number = (int32_t)value};
    if (!fdps_opening_scene_common_dialogue(scene, item ? 486 : 489, snapshot->actors[0].icon_id, &values)) goto done;
    const fdps_opening_view view = {&session.active, (int)SDL_Swap32LE(camera_x), (int)SDL_Swap32LE(camera_y), 0, 0};
    unsigned best = sizeof(pixels);
    /* 原版第一帧的箭头计时器为零，图块和单位沿用进入掉落演出前的相位。 */
    for (unsigned tile = 0; tile < 2 && !ok; ++tile) {
        for (unsigned step = 0; step < 12 && !ok; step += 4) {
            const fdps_opening_frame_time time = {0, step, tile != 0};
            if (!fdps_opening_scene_draw_common_dialogue(scene, view, time, -1, pixels)) goto done;
            best = SDL_min(best, different_indices(reference, pixels));
            ok = best == 0;
        }
    }
    if (ok) printf("Original field loot kind=%u value=%u: all %zu VGA indices matched\n",
                   (unsigned)drop[0], value, sizeof(pixels));
    else SDL_SetError("Field loot: %u of %zu VGA indices differ", best, sizeof(pixels));

done:
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_herb_presentation(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    uint32_t seed, number[3];
    fdps_saved_unit expected[FDPS_SAVE_ACTOR_CAPACITY];
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !read_reward_sample(directory, "HEAL-RANDOM-STATE", "", &seed, sizeof(seed)) ||
        !read_reward_sample(directory, "HEAL-NUMBER", "", number, sizeof(number))) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const fdps_saved_cell hero = snapshot->actors[0].cell, cursor = fdps_session_cursor(&session);
    const size_t bytes = snapshot->header.actor_count * sizeof(*expected);
    const unsigned before = fdps_save_unit_hp(&snapshot->actors[0]);
    unsigned amount;
    if (!fdps_session_move_cursor(&session, hero.x - cursor.x, hero.y - cursor.y) ||
        !fdps_session_begin_field_route(&session) || !fdps_session_begin_field_cure(&session, 2) ||
        !fdps_session_select_target(&session, hero.x, hero.y)) goto done;
    session.field_random_state = SDL_Swap32LE(seed);
    if (!fdps_session_apply_field_hp_recovery(&session, &amount) ||
        !read_reward_sample(directory, "HEAL-APPLIED", "-ACTORS", expected, bytes)) goto done;
    if (amount != SDL_Swap32LE(number[0]) || SDL_Swap32LE(number[1]) != 39 || SDL_Swap32LE(number[2]) != 0 ||
        SDL_memcmp(snapshot->actors, expected, bytes)) {
        SDL_SetError("The original herb amount or pending actor records differ");
        goto done;
    }
    if (!fdps_session_commit_field_cure(&session) ||
        !read_reward_sample(directory, "HEAL-ACTED", "-ACTORS", expected, bytes)) goto done;
    if (SDL_memcmp(snapshot->actors, expected, bytes)) {
        SDL_SetError("Original actor records after the herb action differ");
        goto done;
    }
    printf("Original field herb: roll %u, HP %u -> %u, %zu actor bytes matched at both checkpoints\n",
           amount, before, (unsigned)fdps_save_unit_hp(&snapshot->actors[0]), bytes);
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

static bool match_ai_herb(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_saved_unit expected[FDPS_SAVE_ACTOR_CAPACITY];
    uint32_t action[4], number[3], seed;
    uint8_t target;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !read_reward_sample(directory, "AI-ITEM-0-CALL", "", action, sizeof(action)) ||
        !read_reward_sample(directory, "AI-ITEM-0-TARGETS", "", &target, sizeof(target)) ||
        !read_reward_sample(directory, "AI-ITEM-0-NUMBER", "", number, sizeof(number)) ||
        !read_reward_sample(directory, "AI-ITEM-0-RANDOM-STATE", "", &seed, sizeof(seed))) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const size_t bytes = snapshot->header.actor_count * sizeof(*expected);
    if (target >= snapshot->header.actor_count || SDL_Swap32LE(action[2]) != 1 ||
        !read_reward_sample(directory, "AI-ITEM-0-BEFORE", "-ACTORS", snapshot->actors, bytes) ||
        !fdps_save_validate_active(snapshot)) goto done;
    fdps_field_cure cure;
    const unsigned index = SDL_Swap32LE(action[0]), before = fdps_save_unit_hp(&snapshot->actors[target]);
    if (!fdps_session_begin_field_ai(&session, index, true, NULL) || !fdps_session_field_cure(&session, &cure) ||
        cure.target != target || cure.slot != SDL_Swap32LE(action[1]) || cure.id != 180 ||
        cure.kind != FDPS_FIELD_CURE_HP) {
        SDL_SetError("The original enemy's priority action or target differs");
        goto done;
    }
    unsigned amount;
    session.field_random_state = SDL_Swap32LE(seed);
    if (!fdps_session_apply_field_hp_recovery(&session, &amount) || !fdps_session_commit_field_cure(&session) ||
        !read_reward_sample(directory, "AI-ITEM-0-AFTER", "-ACTORS", expected, bytes)) goto done;
    if (amount != SDL_Swap32LE(number[0]) || SDL_Swap32LE(number[1]) != 39 || SDL_Swap32LE(number[2]) != target ||
        SDL_memcmp(snapshot->actors, expected, bytes)) {
        SDL_SetError("The original enemy herb result or actor records differ");
        goto done;
    }
    printf("Original enemy herb: unit %u, slot %u, target %u, roll %u, HP %u -> %u, %zu actor bytes matched\n",
           index, cure.slot, (unsigned)target, amount, before, (unsigned)fdps_save_unit_hp(&snapshot->actors[target]), bytes);
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

static bool match_turn_event_actors(const char *directory, const char *sample, const fdps_active_snapshot *snapshot,
                                   unsigned before, unsigned count, size_t *compared) {
    fdps_saved_unit expected[FDPS_SAVE_ACTOR_CAPACITY];
    if (snapshot->header.actor_count != count)
        return SDL_SetError("%s has %u actors, original %u", sample, (unsigned)snapshot->header.actor_count, count);
    if (!read_reward_sample(directory, sample, "-ACTORS", expected, count * sizeof(*expected))) return false;
    for (unsigned j = 0; j < count; ++j) {
        const uint8_t *actual = (const uint8_t *)&snapshot->actors[j];
        const uint8_t *reference = (const uint8_t *)&expected[j];
        for (size_t at = 0; at < sizeof(*expected); ++at) {
            /* sub_232B0 写到 0x27 后跳过分配器留下的 0x28–0x30。 */
            if (j >= before && at >= 0x28 && at < 0x31) continue;
            if (actual[at] != reference[at])
                return SDL_SetError("%s actor %u byte 0x%zx is %u, original %u", sample, j, at,
                                    (unsigned)actual[at], (unsigned)reference[at]);
            ++*compared;
        }
    }
    return true;
}

static bool match_map22_withdrawal(fdps_session *session, const char *directory) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    fdps_saved_unit native[FDPS_SAVE_ACTOR_CAPACITY];
    if (snapshot->header.actor_count <= 12 ||
        !read_reward_sample(directory, "EVENT-BEFORE", "-ACTORS", native,
                            snapshot->header.actor_count * sizeof(*native))) return false;
    for (unsigned slot = 11; slot <= 12; ++slot) {
        fdps_saved_unit *unit = &snapshot->actors[slot];
        const bool left = (native[slot].flags & FDPS_SAVED_UNIT_ABSENT) != 0;
        if (!fdps_session_begin_field_ai(session, slot, false, NULL)) return false;
        const fdps_saved_cell *path;
        const size_t cells = fdps_session_route_cells(session, &path);
        if (cells != 2 || path[0].x != native[slot].cell.x || path[0].y != native[slot].cell.y ||
            fdps_session_field_ai_exits(session) != left)
            return SDL_SetError("MAP22 unit %u has a different withdrawal route", slot);
        bool rested;
        if (!fdps_session_commit_field_wait(session, &rested)) return false;
        if (rested || unit->flags != (left ? 0 : FDPS_SAVED_UNIT_ACTED))
            return SDL_SetError("MAP22 unit %u changed status before the withdrawal cue", slot);
        if (left) fdps_session_finish_field_ai_exit(session, slot);
        if (unit->flags != (native[slot].flags | FDPS_SAVED_UNIT_ACTED) ||
            fdps_save_unit_hp(unit) != fdps_save_unit_hp(&native[slot]))
            return SDL_SetError("MAP22 unit %u withdrawal result differs from original", slot);
    }
    puts("Original MAP22 withdrawal: two routes, departure timing and actor flags match");
    return true;
}

/* 用 DOSBox 调用点记录核对每次暂停呈现时已经提交的单位和所有对白页。 */
static bool match_ordered_turn_event(fdps_disc *disc, const char *save, const char *directory, unsigned code) {
    uint8_t header[7], phases[7][8];
    if (!read_reward_sample(directory, "EVENT-ORDER", "-HEADER", header, sizeof(header))) return false;
    const unsigned stage = header[0], turn = header[1], side = header[2], before = header[4], after = header[5];
    const unsigned count = header[6];
    if (header[3] != code || side > 2 || !before || before > FDPS_SAVE_ACTOR_CAPACITY ||
        after < before || after > FDPS_SAVE_ACTOR_CAPACITY || count > SDL_arraysize(phases))
        return SDL_SetError("Invalid original ordered turn event %u evidence", code);
    if (count && !read_reward_sample(directory, "EVENT-ORDER", "-STEPS", phases, count * sizeof(*phases)))
        return false;

    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_opening *dialogue = NULL;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK)
        goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    if (snapshot->header.stage != stage || snapshot->header.turn + (side == 2) != turn ||
        snapshot->header.actor_count != before) {
        SDL_SetError("Unexpected saved prerequisites for turn event %u", code);
        goto done;
    }
    snapshot->header.turn = (uint8_t)turn;
    if (code == 34 && turn == 3 && !match_map22_withdrawal(&session, directory)) goto done;
    if (!read_reward_sample(directory, "EVENT-BEFORE", "-ACTORS", snapshot->actors,
                            before * sizeof(*snapshot->actors)) ||
        !fdps_save_validate_active(snapshot) || !fdps_resume_refresh_actor_icons(&session.active, disc))
        goto done;
    unsigned next = 0;
    fdps_field_event_action event;
    if ((code == 31 && turn == 9) || (code == 34 && turn == 15)) {
        snapshot->header.actor_count = code == 31 ? 65 : 32;
        const fdps_active_snapshot unchanged = *snapshot;
        if (fdps_session_next_field_event(&session, (uint8_t)side, &next, &event) ||
            next || SDL_memcmp(&unchanged, snapshot, sizeof(unchanged))) {
            SDL_SetError("Incomplete actor table partially applied turn event %u", code);
            goto done;
        }
        SDL_ClearError();
        snapshot->header.actor_count = (uint8_t)before;
    }
    if (!fdps_session_next_field_event(&session, (uint8_t)side, &next, &event)) goto done;
    if ((unsigned)event.code != code) {
        SDL_SetError("Original turn event %u dispatched %d", code, (int)event.code);
        goto done;
    }
    size_t compared = 0;
    unsigned pages_total = 0;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *entry = phases[i];
        char sample[32];
        SDL_snprintf(sample, sizeof(sample), "EVENT-STEP-%u", (unsigned)entry[0]);
        if (event.fragment != entry[2] || event.focus_frames != entry[6] ||
            (event.focus_frames && (event.focus_cell.x != entry[4] || event.focus_cell.y != entry[5] || entry[7]))) {
            SDL_SetError("Turn event %u step %u has a different original dialogue or camera", code, i);
            goto done;
        }
        if (!match_turn_event_actors(directory, sample, snapshot, before, entry[1], &compared)) goto done;
        if (event.fragment) {
            if (!scene) scene = fdps_opening_scene_create(disc);
            fdps_opening_view view = {.scene = &session.active};
            dialogue = fdps_opening_begin_field_dialogue(view, event.fragment);
            if (!dialogue || !scene || !fdps_opening_scene_dialogue(scene, stage, event.fragment)) goto done;
            fdps_opening_page_result page;
            unsigned pages = 0;
            while ((page = fdps_opening_scene_next_page(scene, dialogue, NULL)) == FDPS_OPENING_PAGE_READY) ++pages;
            if (page != FDPS_OPENING_PAGE_DONE || pages != entry[3]) {
                SDL_SetError("Turn event %u fragment %u has %u pages, original %u", code, event.fragment, pages, entry[3]);
                goto done;
            }
            pages_total += pages;
            fdps_opening_close(dialogue);
            dialogue = NULL;
        }
        if (!fdps_session_continue_field_event(&session, &event)) goto done;
    }
    if (event.fragment || event.focus_frames || event.turn_step != event.turn_end) {
        SDL_SetError("Turn event %u produced extra presentation steps", code);
        goto done;
    }
    if (!match_turn_event_actors(directory, "EVENT-AFTER", snapshot, before, after, &compared) ||
        !fdps_session_next_field_event(&session, (uint8_t)side, &next, &event)) goto done;
    if (event.code != FDPS_FIELD_EVENT_DONE) {
        SDL_SetError("Original turn event %u unexpectedly repeated", code);
        goto done;
    }
    printf("Original event %u: MAP%02u turn %u side %u, actors %u -> %u, %u presentation steps, %u pages, %zu actor bytes exact\n",
           code, stage, turn, side, before, after, count, pages_total, compared);
    ok = true;
done:
    fdps_opening_close(dialogue);
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_map02_march_arrival(fdps_session *session, const char *directory) {
    char *recording = NULL;
    if (SDL_asprintf(&recording, "%s/arrival", directory) < 0) return false;
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    const fdps_saved_cell goal = snapshot->header.cursor;
    const fdps_saved_cell *cells;
    fdps_field_event_action event;
    bool ok = false;
    if (!fdps_session_begin_field_march(session, 0, goal, NULL)) goto done;
    if (fdps_session_route_cells(session, &cells) != 2 || cells[0].x != cells[1].x + 1 ||
        cells[0].y != cells[1].y) {
        SDL_SetError("Expected original march one cell east to the event");
        goto done;
    }
    fdps_session_face_route_actor(session, 3);
    if (!fdps_session_commit_field_march(session, &event)) goto done;
    size_t compared = 0;
    if (!match_turn_event_actors(recording, "CELL-BEFORE", snapshot, 5, 5, &compared)) goto done;
    if (event.code != FDPS_FIELD_EVENT_ARRIVAL_REINFORCEMENT || event.fragment != 18 || event.group != 1 ||
        !snapshot->terrain_state[16]) {
        SDL_SetError("Original march did not suspend at the one-shot arrival event");
        goto done;
    }
    if (!fdps_session_continue_field_event(session, &event) ||
        !fdps_session_field_arrival(session, goal, 0, &event)) goto done;
    if (event.code != FDPS_FIELD_EVENT_ARRIVAL_REINFORCEMENT || event.fragment ||
        snapshot->header.actor_count != 10 || !(snapshot->actors[0].flags & FDPS_SAVED_UNIT_ACTED)) {
        SDL_SetError("Original arrival did not reinforce once before finishing the march");
        goto done;
    }
    printf("Original march arrival: %zu pre-dialogue actor bytes exact, actors 5 -> 10, no repeat\n", compared);
    ok = true;
done:
    SDL_free(recording);
    return ok;
}

static bool match_arrival_layer_work(fdps_opening_scene *scene, const fdps_session *session) {
    /* 原版事件 47 actor-raster-timing 的两层地图时间，从各层入口读至第一个影子。 */
    static const struct { int x, y; unsigned background_us, map_us; } samples[] = {
        {114, 72, 11457, 27562},
        {96, 96, 12006, 28567},
        {72, 192, 13477, 29111},
        {192, 192, 12879, 25860},
    };
    uint8_t pixels[VGA_W * VGA_H];
    for (size_t i = 0; i < SDL_arraysize(samples); ++i) {
        const fdps_field_view field = {.mode = FDPS_FIELD_PHASE, .camera_x = samples[i].x, .camera_y = samples[i].y};
        fdps_opening_frame_time time = {0};
        field_clock_recording clock = {.count = 2u + 2u * session->active.snapshot.header.actor_count};
        if (!fdps_opening_scene_draw_field_timed(scene, session, &field, &time, read_recorded_field_clock,
                                                 &clock, NULL, pixels)) return false;
        const unsigned background = clock.raster_us[1], map = clock.raster_us[2];
        if (clock.used != clock.count || SDL_abs((int)background - (int)samples[i].background_us) > 100 ||
            SDL_abs((int)map - (int)samples[i].map_us) > 150)
            return SDL_SetError("Arrival camera (%d,%d): background/map %u/%u us, original %u/%u us",
                                samples[i].x, samples[i].y, background, map, samples[i].background_us, samples[i].map_us);
    }
    /* 原版事件 47 第一次停镜头，颜色阶段 36。按 sub_2CDA0 的 46 次取时记录核对混色开销。 */
    const fdps_field_view hold = {.mode = FDPS_FIELD_PHASE, .camera_x = 72, .camera_y = 192};
    enum { FIRST_SHADOW = 2, FIRST_ICON = FIRST_SHADOW + 23, READS = FIRST_ICON + 23 };
    if (session->active.snapshot.header.actor_count != 23)
        return SDL_SetError("Arrival hold must contain the 23 original slots");
    field_clock_recording clock = {.count = READS};
    for (size_t i = 0; i < clock.count; ++i) clock.ticks[i] = SDL_Swap32LE(218);
    fdps_opening_frame_time time = {.clock = 218, .actor_steps = 6};
    fdps_opening_scene_restore_time(scene, time, 218, 218);
    if (!fdps_opening_scene_draw_field_timed(scene, session, &hold, &time, read_recorded_field_clock,
                                             &clock, NULL, pixels)) return false;
    if (clock.used != clock.count) return SDL_SetError("Arrival hold did not sample all 46 actor slots");
    static const struct { unsigned begin, end, span; } timings[] = {
        {FIRST_SHADOW, FIRST_ICON, 1341},
        {FIRST_ICON, FIRST_ICON + 1, 309},
        {FIRST_ICON + 1, FIRST_ICON + 2, 346},
        {FIRST_ICON + 2, FIRST_ICON + 3, 343},
        {FIRST_ICON + 5, FIRST_ICON + 6, 345},
        {FIRST_ICON + 9, FIRST_ICON + 10, 364},
        {FIRST_ICON + 10, FIRST_ICON + 11, 357},
        {FIRST_ICON + 19, FIRST_ICON + 20, 105},
        {FIRST_ICON + 21, FIRST_ICON + 22, 448},
    };
    for (size_t i = 0; i < SDL_arraysize(timings); ++i) {
        const unsigned span = clock.raster_us[timings[i].end] - clock.raster_us[timings[i].begin];
        if (SDL_abs((int)span - (int)timings[i].span) > 10)
            return SDL_SetError("Arrival hold clock reads %u–%u: %u us, original %u us",
                                timings[i].begin, timings[i].end, span, timings[i].span);
    }
    puts("Original MAP29 event 47: held camera shadow and sprite intervals match within 10 us");
    puts("Original MAP29 event 47: both map layer timings match at four camera positions within 150 us");
    return true;
}

static bool match_arrival_hold(fdps_opening_scene *scene, const fdps_session *session, const char *directory,
                               bool first_frames, bool later_hold) {
    enum { LAYERS = 2, ACTORS = 23, MENU_PALETTE = 12, READS = LAYERS + 2 * ACTORS };
    static const struct {
        const char *sample;
        unsigned clock, tile_clock, actor_clock, actor_steps, first_read_after_tick, palette;
        bool alternate_tiles;
    } holds[] = {
        /* confirmation-and-hold-clock：第一幅停镜的单位取时均为 209，复制后才读到 210。 */
        {"confirmation-and-hold-clock/answer-12-focus", 209, 205, 208, 9, READS, 27, true},
        /* first-hold-actor-timing：第 11 个影子后收到一次 PIT 中断。 */
        {"first-hold-actor-timing/event47-hold-first-09", 217, 217, 217, 5, LAYERS + 11, 36, false},
    };
    const fdps_field_view field = {.mode = FDPS_FIELD_PHASE, .camera_x = 72, .camera_y = 192};
    const fdps_resume_state *state = &session->active;
    if (state->snapshot.header.actor_count != ACTORS || state->layer_count != LAYERS)
        return SDL_SetError("Unexpected original arrival hold actors or layers");
    uint8_t pixels[VGA_W * VGA_H], expected[sizeof(pixels)], dac[VGA_PALETTE_SIZE], original_dac[sizeof(dac)];
    fdps_media_program program;
    if (!fdps_media_load_program(session->disc, &program)) return false;
    for (unsigned i = first_frames ? 0 : 1; i < (later_hold ? SDL_arraysize(holds) : 1); ++i) {
        if (!read_vga_sample(directory, holds[i].sample, original_dac, expected)) return false;
        field_clock_recording trace = {.count = READS};
        for (size_t j = 0; j < trace.count; ++j)
            trace.ticks[j] = SDL_Swap32LE(holds[i].clock + (j >= holds[i].first_read_after_tick));
        fdps_opening_frame_time time = {
            .clock = holds[i].clock, .actor_steps = holds[i].actor_steps, .alternate_tiles = holds[i].alternate_tiles,
        };
        fdps_opening_scene_restore_time(scene, time, holds[i].tile_clock, holds[i].actor_clock);
        if (!fdps_opening_scene_draw_field_timed(scene, session, &field, &time,
                                                 read_recorded_field_clock, &trace, NULL, pixels)) return false;
        SDL_memcpy(dac, state->palette, sizeof(dac));
        /* 系统菜单退出后，DAC 8–15 仍保留最后一次高亮写入。 */
        fdps_opening_scene_menu_palette(dac, MENU_PALETTE);
        fdps_media_terrain_palette(&program, state->snapshot.header.stage, holds[i].palette, dac);
        const unsigned diff = different_indices(expected, pixels);
        const bool dac_matches = !SDL_memcmp(dac, original_dac, sizeof(dac));
        if (diff || !dac_matches || trace.used != trace.count || time.actor_steps != holds[i].actor_steps + 1)
            return SDL_SetError("%s: %u differing VGA indices, palette %s, %zu/%zu clock reads, actor step %u",
                                holds[i].sample, diff, dac_matches ? "matches" : "differs",
                                trace.used, trace.count, time.actor_steps);
        printf("Original event 47 %s: all 64000 indices and 256 colors match\n", holds[i].sample);
    }
    return true;
}

static bool match_arrival_first_page(fdps_opening_scene *scene, const fdps_session *session,
                                     fdps_opening *dialogue, const char *directory) {
    uint8_t background[VGA_W * VGA_H], pixels[sizeof(background)], expected[sizeof(background)];
    uint8_t dac[VGA_PALETTE_SIZE], original_dac[sizeof(dac)];
    const fdps_opening_view view = fdps_opening_current(dialogue);
    const fdps_field_view hold = {.mode = FDPS_FIELD_PHASE, .camera_x = view.camera_x, .camera_y = view.camera_y};
    /* paint-timing 的第二次停镜头结束于步态 8，场外说话人保留镜头。第一帧等待用步态 9 和箭头 0。 */
    const fdps_opening_frame_time held = {.clock = 240, .actor_steps = 8};
    const fdps_opening_frame_time page_time = {.clock = 248, .actor_steps = 9};
    fdps_opening_page_entry page;
    fdps_media_program program;
    unsigned glyphs, overlay_us;
    if (!read_vga_sample(directory, "event47-page-1-0", original_dac, expected) ||
        !fdps_media_load_program(session->disc, &program) ||
        !fdps_opening_scene_draw_field(scene, session, held, &hold, background) ||
        fdps_opening_scene_next_page(scene, dialogue, &page) != FDPS_OPENING_PAGE_READY ||
        !page.opens_panel || page.focus.view.scene ||
        !fdps_opening_scene_slide_message(scene, background, FDPS_MESSAGE_SLIDE_STEPS, pixels) ||
        !fdps_opening_scene_publish_page(scene, pixels, &glyphs) ||
        !fdps_opening_scene_dialogue_overlay_us(scene, 0, &overlay_us) ||
        !fdps_opening_scene_draw_dialogue(scene, view, page_time, 0, pixels))
        return false;
    /* dialogue-render-clock：原版首帧由 @0x2049d 至 @0x20523 实测 21895 µs。 */
    if (SDL_abs((int)overlay_us - 21895) > 30)
        return SDL_SetError("Original event 47 first dialogue overlay: %u us, original 21895 us", overlay_us);
    SDL_memcpy(dac, view.scene->palette, sizeof(dac));
    fdps_opening_scene_menu_palette(dac, 12);
    fdps_media_terrain_palette(&program, view.scene->snapshot.header.stage, 55, dac);
    const unsigned differences = different_indices(expected, pixels);
    if (differences || SDL_memcmp(dac, original_dac, sizeof(dac)))
        return SDL_SetError("Original event 47 first dialogue: %u differing VGA indices, palette %s",
                            differences, SDL_memcmp(dac, original_dac, sizeof(dac)) ? "differs" : "matches");
    printf("Original event 47 first dialogue: all 64000 indices, 256 colors and overlay timing match (%u us)\n", overlay_us);
    return true;
}

static bool match_arrival_confirmation(fdps_opening_scene *scene, const fdps_session *session, const char *directory) {
    /* confirmation-and-hold-clock/samples.json：两次原版确认帧的地图与槽位取时。 */
    enum { LAYERS = 2, ACTORS = 19, MENU_PALETTE = 12 };
    static const struct {
        const char *sample;
        unsigned clock, tile_clock, actor_clock, actor_steps, first_read_after_tick, palette;
    } cases[] = {
        {"confirmation-and-hold-clock/answer-12-confirmation", 171, 162, 163, 5, LAYERS + ACTORS + 4, 9},
        {"confirmation-and-hold-clock/answer-13-confirmation", 172, 162, 164, 6, LAYERS, 10},
    };
    const fdps_resume_state *state = &session->active;
    if (state->snapshot.header.actor_count != ACTORS || state->layer_count != LAYERS)
        return SDL_SetError("Unexpected original arrival confirmation actors or layers");
    const fdps_opening_view view = {state, 120, 72, 144, 144};
    fdps_media_program program;
    if (!fdps_media_load_program(session->disc, &program) ||
        !fdps_opening_scene_common_dialogue(scene, 490, 0, NULL)) return false;
    for (size_t i = 0; i < SDL_arraysize(cases); ++i) {
        uint8_t background[VGA_W * VGA_H], pixels[sizeof(background)], expected[sizeof(background)];
        uint8_t dac[VGA_PALETTE_SIZE], original_dac[sizeof(dac)];
        const fdps_opening_frame_time frame = {.clock = cases[i].clock, .actor_steps = cases[i].actor_steps};
        if (!fdps_opening_scene_draw_resume(scene, state, frame.clock, NULL, NULL, false, NULL, background) ||
            !fdps_opening_scene_slide_message(scene, background, FDPS_MESSAGE_SLIDE_STEPS, pixels) ||
            !fdps_opening_scene_open_confirmation(scene, background, pixels) ||
            !read_vga_sample(directory, cases[i].sample, original_dac, expected)) return false;
        field_clock_recording clock = {.count = LAYERS + 2u * ACTORS};
        for (size_t j = 0; j < clock.count; ++j)
            clock.ticks[j] = SDL_Swap32LE(frame.clock + (j >= cases[i].first_read_after_tick));
        fdps_opening_scene_restore_time(scene, frame, cases[i].tile_clock, cases[i].actor_clock);
        unsigned ready_us;
        if (!fdps_opening_scene_draw_confirmation(scene, view, 0, false, read_recorded_field_clock, &clock,
                                                   pixels, &ready_us)) return false;
        SDL_memcpy(dac, state->palette, sizeof(dac));
        fdps_opening_scene_menu_palette(dac, MENU_PALETTE);
        fdps_media_terrain_palette(&program, state->snapshot.header.stage, cases[i].palette, dac);
        const unsigned diff = different_indices(expected, pixels);
        const bool dac_matches = !SDL_memcmp(dac, original_dac, sizeof(dac));
        if (diff || !dac_matches || clock.used != clock.count)
            return SDL_SetError("%s: %u differing VGA indices, palette %s, %zu/%zu clock reads",
                                cases[i].sample, diff, dac_matches ? "matches" : "differs", clock.used, clock.count);
    }
    puts("Original event 47 march: both first confirmation frames match all 64000 indices and 256 colors");
    return true;
}

static bool match_final_march_arrival(fdps_disc *disc, const char *save, const char *directory,
                                      bool hold_frame, bool first_frames) {
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_opening *dialogue = NULL;
    bool ok = false;
    const unsigned mover = 4;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK)
        goto done;
    if (first_frames) {
        scene = fdps_opening_scene_create(disc);
        if (!scene || !match_arrival_confirmation(scene, &session, directory)) goto done;
        fdps_opening_scene_close(scene);
        scene = NULL;
    }
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const fdps_saved_cell goal = snapshot->header.cursor;
    const fdps_saved_cell *cells;
    uint64_t work_ns;
    if (!fdps_session_begin_field_march(&session, mover, goal, &work_ns)) goto done;
    if (!work_ns) {
        SDL_SetError("The original arrival must include route planning work before the first frame");
        goto done;
    }
    if (fdps_session_route_cells(&session, &cells) != 2 || cells[0].x != goal.x || cells[0].y != goal.y ||
        cells[1].x != goal.x || cells[1].y != goal.y + 1u) {
        SDL_SetError("Original MAP29 march did not move north by one cell");
        goto done;
    }
    fdps_session_face_route_actor(&session, 2);
    fdps_field_event_action event;
    if (!fdps_session_commit_field_march(&session, &event)) goto done;
    uint32_t first[2], second[2], fragment;
    uint8_t before, after;
    if (!read_reward_sample(directory, "EVENT47-FOCUS", "-0", first, sizeof(first)) ||
        !read_reward_sample(directory, "EVENT47-FOCUS", "-1", second, sizeof(second)) ||
        !read_reward_sample(directory, "EVENT47", "-FRAGMENT", &fragment, sizeof(fragment)) ||
        !read_reward_sample(directory, "EVENT47-BEFORE", "-STATE", &before, sizeof(before)) ||
        !read_reward_sample(directory, "EVENT47-AFTER", "-STATE", &after, sizeof(after)))
        goto done;
    if (event.code != FDPS_FIELD_EVENT_FINAL_ARRIVAL || event.fragment != fragment ||
        event.focus_frames != 12 || event.next_focus_frames != 12 ||
        event.focus_cell.x * 24u != first[0] || event.focus_cell.y * 24u != first[1] ||
        event.next_focus_cell.x * 24u != second[0] || event.next_focus_cell.y * 24u != second[1] ||
        snapshot->terrain_state[16] != before || (snapshot->actors[mover].flags & FDPS_SAVED_UNIT_ACTED)) {
        SDL_SetError("Original MAP29 arrival timed its cameras, dialogue or action flags differently");
        goto done;
    }
    size_t compared = 0;
    if (!match_turn_event_actors(directory, "EVENT47-AFTER", snapshot, 19, 23, &compared)) goto done;
    scene = fdps_opening_scene_create(disc);
    const fdps_opening_view view = {.scene = &session.active, .camera_x = 192, .camera_y = 192, .cursor_x = (int)second[0],
                                   .cursor_y = (int)second[1]};
    dialogue = fdps_opening_begin_field_dialogue(view, event.fragment);
    if (!scene || !dialogue || !match_arrival_layer_work(scene, &session) ||
        ((first_frames || hold_frame) && !match_arrival_hold(scene, &session, directory, first_frames, hold_frame)) ||
        !fdps_opening_scene_dialogue(scene, snapshot->header.stage, event.fragment) ||
        !match_arrival_first_page(scene, &session, dialogue, directory)) goto done;
    unsigned pages = 1;
    fdps_opening_page_result page;
    while ((page = fdps_opening_scene_next_page(scene, dialogue, NULL)) == FDPS_OPENING_PAGE_READY) ++pages;
    if (page != FDPS_OPENING_PAGE_DONE || pages != 2) {
        SDL_SetError("Original MAP29 arrival has two dialogue pages, got %u", pages);
        goto done;
    }
    if (!fdps_session_continue_field_event(&session, &event) ||
        !match_turn_event_actors(directory, "EVENT47-ACTED", snapshot, 19, 23, &compared) ||
        !fdps_session_field_arrival(&session, goal, 0, &event)) goto done;
    if (snapshot->terrain_state[16] != after || event.code != FDPS_FIELD_EVENT_FINAL_ARRIVAL ||
        event.fragment || event.focus_frames || event.group_before || event.group) {
        SDL_SetError("Original MAP29 arrival did not latch once after its dialogue");
        goto done;
    }
    printf("Original MAP29 event 47: actors 19 -> 23, two camera holds, two pages, %zu actor bytes exact, no repeat\n",
           compared);
    ok = true;
done:
    fdps_opening_close(dialogue);
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_reinforcement_march_arrival(fdps_disc *disc, const char *save, const char *directory, int code) {
    const bool map20 = code == 29 || code == 30;
    const bool dialogue = code != 16, spawn_after = code == 4;
    const unsigned latch = spawn_after || code == 30 ? 17 : 16;
    const unsigned fragment = map20 ? (code == 29 ? 20 : 21) : (dialogue ? 22 : 0);
    uint8_t old_state[FDPS_SAVE_TERRAIN_STATE_BYTES], new_state[sizeof(old_state)];
    uint32_t raw_count, spawn[3];
    if (!read_reward_sample(directory, "EVENT-AFTER", "-COUNT", &raw_count, sizeof(raw_count)) ||
        !read_reward_sample(directory, "EVENT-SPAWN", "", spawn, sizeof(spawn)) ||
        !read_reward_sample(directory, "EVENT-BEFORE", "-STATE", old_state, sizeof(old_state)) ||
        !read_reward_sample(directory, "EVENT-AFTER", "-STATE", new_state, sizeof(new_state))) return false;
    if (old_state[latch] != 0 || new_state[latch] != 1)
        return SDL_SetError("Event %d fixture must set the original one-shot map flag", code);
    const unsigned count_after = SDL_Swap32LE(raw_count);
    const unsigned group = SDL_Swap32LE(spawn[1]);
    if (count_after > FDPS_SAVE_ACTOR_CAPACITY || SDL_Swap32LE(spawn[0]) != (map20 ? 20u : spawn_after ? 2u : 9u) ||
        group != (map20 ? (code == 29 ? 1u : 2u) : spawn_after ? 14u : 10u) || spawn[2])
        return SDL_SetError("Unexpected original reinforcement for event %d", code);

    fdps_session session = {.disc = disc};
    size_t compared = 0;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK)
        goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const unsigned count_before = snapshot->header.actor_count;
    const fdps_saved_unit mover = snapshot->actors[0];
    const fdps_saved_cell goal = snapshot->header.cursor;
    fdps_saved_unit original[FDPS_SAVE_ACTOR_CAPACITY];
    if (count_before >= count_after || SDL_memcmp(old_state, snapshot->terrain_state, sizeof(old_state)) ||
        !read_reward_sample(directory, "EVENT-BEFORE", "-ACTORS", original, count_before * sizeof(*original)) ||
        !fdps_session_begin_field_march(&session, 0, goal, NULL)) goto done;
    const fdps_saved_cell *cells;
    if (fdps_session_route_cells(&session, &cells) != 2 || cells[0].x != goal.x || cells[0].y != goal.y) {
        SDL_SetError("Event %d must march one cell to the original trigger", code);
        goto done;
    }
    fdps_session_face_route_actor(&session, original[0].bytes_03_04[0]);
    fdps_field_event_action arrival;
    if (!fdps_session_commit_field_march(&session, &arrival)) goto done;
    if ((int)arrival.code != code || arrival.group_before || arrival.fragment != fragment ||
        arrival.group != (spawn_after ? group : 0u) || arrival.actor_after != (dialogue ? 1u : 0u) ||
        SDL_memcmp(snapshot->terrain_state, map20 ? old_state : new_state, sizeof(new_state))) {
        SDL_SetError("Event %d committed the wrong dialogue, reinforcement or map flag", code);
        goto done;
    }
    if (dialogue && (!match_turn_event_actors(directory, map20 ? "EVENT-DIALOGUE" : "EVENT-BEFORE",
                                             snapshot, count_before, map20 ? count_after : count_before, &compared) ||
                     !fdps_session_continue_field_event(&session, &arrival))) goto done;
    if (SDL_memcmp(snapshot->terrain_state, new_state, sizeof(new_state))) {
        SDL_SetError("Event %d did not set the original map flag after dialogue", code);
        goto done;
    }
    if (!match_turn_event_actors(directory, "EVENT-ACTED", snapshot, count_before, count_after, &compared)) goto done;

    /* 使用相同落点再次提交行军，已置位的事件不得再生成单位或进入对白。 */
    snapshot->actors[0] = mover;
    if (!fdps_session_begin_field_march(&session, 0, goal, NULL) ||
        !fdps_session_commit_field_march(&session, &arrival)) goto done;
    if ((int)arrival.code != code || arrival.fragment || arrival.group || arrival.group_before ||
        snapshot->header.actor_count != count_after || !(snapshot->actors[0].flags & FDPS_SAVED_UNIT_ACTED) ||
        SDL_memcmp(snapshot->terrain_state, new_state, sizeof(new_state))) {
        SDL_SetError("Event %d repeated after its original map flag was set", code);
        goto done;
    }
    printf("Original MAP%02u event %d: group %u, %u -> %u actors, %zu actor bytes match, no repeat\n",
           (unsigned)snapshot->header.stage, code, group, count_before, count_after, compared);
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

static bool match_strategy_march_arrival(fdps_disc *disc, const char *save, const char *directory, int code) {
    fdps_session session = {.disc = disc};
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK)
        goto done;
    const fdps_active_snapshot *snapshot = &session.active.snapshot;
    const unsigned count = snapshot->header.actor_count;
    fdps_saved_unit before[FDPS_SAVE_ACTOR_CAPACITY], after[FDPS_SAVE_ACTOR_CAPACITY];
    uint8_t state_before[FDPS_SAVE_TERRAIN_STATE_BYTES], state_after[FDPS_SAVE_TERRAIN_STATE_BYTES];
    uint32_t entry[2];
    const size_t size = count * sizeof(before[0]);
    if (!read_reward_sample(directory, "EVENT", "-ENTRY", entry, sizeof(entry)) ||
        !read_reward_sample(directory, "EVENT-BEFORE", "-ACTORS", before, size) ||
        !read_reward_sample(directory, "EVENT-ACTED", "-ACTORS", after, size) ||
        !read_reward_sample(directory, "EVENT-BEFORE", "-STATE", state_before, sizeof(state_before)) ||
        !read_reward_sample(directory, "EVENT-AFTER", "-STATE", state_after, sizeof(state_after)))
        goto done;
    const unsigned mover = SDL_Swap32LE(entry[1]);
    const fdps_saved_cell goal = snapshot->header.cursor;
    fdps_field_event_action event;
    if (mover >= count || SDL_memcmp(state_before, snapshot->terrain_state, sizeof(state_before)) ||
        !fdps_session_field_arrival(&session, goal, 1, &event) || event.code != FDPS_FIELD_EVENT_DONE ||
        !fdps_session_field_arrival(&session, goal, 0, &event) || (int)event.code != code) {
        SDL_SetError("Invalid original march fixture or incorrect arrival mode for event %d", code);
        goto done;
    }
    if (!fdps_session_begin_field_march(&session, mover, goal, NULL)) goto done;
    const fdps_saved_cell *cells;
    if (fdps_session_route_cells(&session, &cells) != 2 || cells[0].x != before[mover].cell.x ||
        cells[0].y != before[mover].cell.y) {
        SDL_SetError("Original event %d did not match the one-cell march", code);
        goto done;
    }
    fdps_session_face_route_actor(&session, before[mover].bytes_03_04[0]);
    if (!fdps_session_commit_field_march(&session, &event)) goto done;
    if ((int)event.code != code || event.fragment || event.actor_after || snapshot->header.actor_count != count ||
        SDL_memcmp(state_after, snapshot->terrain_state, sizeof(state_after))) {
        SDL_SetError("Event %d did not update the original state block or commit the march immediately", code);
        goto done;
    }
    unsigned changed = 0;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *unit = (const uint8_t *)&snapshot->actors[i];
        const uint8_t *expected = (const uint8_t *)&after[i];
        for (size_t j = 0; j < sizeof(after[i]); ++j) {
            if (unit[j] == expected[j]) continue;
            SDL_SetError("Event %d actor %u offset %#x, actual %u, original %u",
                         code, i, (unsigned)j, unit[j], expected[j]);
            goto done;
        }
        changed += before[i].bytes_27_36[0x34 - 0x27] != after[i].bytes_27_36[0x34 - 0x27];
    }
    printf("Original MAP%02u event %d: %u strategy bytes changed, %zu actor bytes and 32 state bytes exact\n",
           snapshot->header.stage, code, changed, size);
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

/* sub_37CD0 和 sub_39060 的拒绝分支保留背包和资金，仍保留这次到访标记。 */
static bool match_landing_refusal(fdps_session *session, unsigned mover, unsigned refused_fragment,
                                  unsigned latch, const char *directory) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    const unsigned count = snapshot->header.actor_count;
    if (!read_reward_sample(directory, "EVENT-BEFORE", "-ACTORS", snapshot->actors,
                            count * sizeof(snapshot->actors[0])) ||
        !read_reward_sample(directory, "EVENT-STATE", "-BEFORE", snapshot->terrain_state,
                            sizeof(snapshot->terrain_state)) ||
        !read_reward_sample(directory, "EVENT-FUNDS", "-BEFORE", snapshot->header.funds_le,
                            sizeof(snapshot->header.funds_le))) return false;
    const uint32_t funds = fdps_session_funds(session);
    fdps_field_event_action action;
    if (!fdps_session_begin_field_landing(session, mover, &action)) return false;
    unsigned choices = 0, last_fragment = 0;
    while (action.landing) {
        if (action.fragment) last_fragment = action.fragment;
        if (action.choice_step) {
            ++choices;
            if (!fdps_session_answer_field_landing(&action, true)) return false;
        }
        if (!fdps_session_continue_field_event(session, &action)) return false;
    }
    if (choices != 1 || last_fragment != refused_fragment || fdps_session_funds(session) != funds ||
        snapshot->terrain_state[latch] != 1 ||
        !fdps_session_begin_field_landing(session, mover, &action) || action.landing)
        return SDL_SetError("Incorrect landing refusal or repeated event");
    size_t compared = 0;
    return match_turn_event_actors(directory, "EVENT-BEFORE", snapshot, count, count, &compared);
}

static bool match_landing_event(fdps_disc *disc, const char *save, const char *directory, unsigned code) {
    fdps_session session = {.disc = disc};
    bool ok = false;
    size_t compared = 0;
    const bool manual = code == 22 || code == 35 || code == 38 || code == 39;
    uint32_t entry[2], raw_count, funds_before, funds_after;
    uint8_t state_before[FDPS_SAVE_TERRAIN_STATE_BYTES], state_after[sizeof(state_before)];
    if (!read_reward_sample(directory, "EVENT", "-ENTRY", entry, sizeof(entry)) ||
        !read_reward_sample(directory, "EVENT-AFTER", "-COUNT", &raw_count, sizeof(raw_count)) ||
        !read_reward_sample(directory, "EVENT-STATE", "-BEFORE", state_before, sizeof(state_before)) ||
        !read_reward_sample(directory, "EVENT-STATE", "-AFTER", state_after, sizeof(state_after)) ||
        !read_reward_sample(directory, "EVENT-FUNDS", "-BEFORE", &funds_before, sizeof(funds_before)) ||
        !read_reward_sample(directory, "EVENT-FUNDS", "-AFTER", &funds_after, sizeof(funds_after)) ||
        !fdps_session_begin_load(&session, save, 0) ||
        fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK) goto done;

    const fdps_active_snapshot *snapshot = &session.active.snapshot;
    const unsigned mover = SDL_Swap32LE(entry[1]), before_count = snapshot->header.actor_count;
    const unsigned after_count = SDL_Swap32LE(raw_count);
    fdps_saved_unit before[FDPS_SAVE_ACTOR_CAPACITY];
    if (mover >= before_count || after_count < before_count || after_count > FDPS_SAVE_ACTOR_CAPACITY ||
        SDL_memcmp(state_before, snapshot->terrain_state, sizeof(state_before)) ||
        SDL_Swap32LE(funds_before) != fdps_session_funds(&session)) {
        SDL_SetError("Invalid original landing fixture for event %u", code);
        goto done;
    }
    if (!read_reward_sample(directory, "EVENT-BEFORE", "-ACTORS", before, before_count * sizeof(*before))) goto done;
    const fdps_saved_cell goal = before[mover].cell, cursor = fdps_session_cursor(&session);
    if (manual) {
        if (!fdps_session_begin_field_route(&session) ||
            !fdps_session_move_cursor(&session, (int)goal.x - cursor.x, (int)goal.y - cursor.y)) goto done;
    } else if (!fdps_session_begin_field_march(&session, mover, goal, NULL)) goto done;
    const fdps_saved_cell *cells;
    if (fdps_session_route_cells(&session, &cells) != 2 || cells[0].x != goal.x || cells[0].y != goal.y) {
        SDL_SetError("Event %u must reach the original trigger in one move", code);
        goto done;
    }
    fdps_session_face_route_actor(&session, before[mover].bytes_03_04[0]);
    fdps_field_event_action action;
    bool rested;
    if (manual) {
        if (!fdps_session_commit_field_wait(&session, &rested) ||
            !match_turn_event_actors(directory, "EVENT-BEFORE", snapshot, before_count, before_count, &compared) ||
            !fdps_session_begin_field_landing(&session, mover, &action)) goto done;
    } else if (!fdps_session_commit_field_march(&session, &action)) goto done;
    if ((unsigned)action.code != code || !action.landing ||
        !(action.fragment || action.focus_frames) || !!action.actor_after == manual) {
        SDL_SetError("Event %u did not pause at its original action boundary", code);
        goto done;
    }
    while (action.landing) {
        if (!!(snapshot->actors[mover].flags & FDPS_SAVED_UNIT_ACTED) != manual) {
            SDL_SetError("Event %u marked the mover acted at the wrong time", code);
            goto done;
        }
        if (action.choice_step && !fdps_session_answer_field_landing(&action, false)) goto done;
        if (!fdps_session_continue_field_event(&session, &action)) goto done;
    }
    if (action.fragment || action.focus_frames || action.actor_after ||
        SDL_memcmp(state_after, snapshot->terrain_state, sizeof(state_after)) ||
        SDL_Swap32LE(funds_after) != fdps_session_funds(&session)) {
        SDL_SetError("Event %u final presentation, map flags or funds differ", code);
        goto done;
    }
    if (!match_turn_event_actors(directory, manual ? "EVENT-AFTER" : "EVENT-ACTED",
                                 snapshot, before_count, after_count, &compared)) goto done;
    if ((code == 22 || code == 39) &&
        !match_landing_refusal(&session, mover, code == 22 ? 16u : 24u, code == 22 ? 16u : 17u, directory))
        goto done;
    printf("Original MAP%02u event %u: actors %u -> %u, %zu actor bytes, map state and funds exact\n",
           snapshot->header.stage, code, before_count, after_count, compared);
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

static bool match_map07_arrival(fdps_disc *disc, const char *save, const char *directory, unsigned code) {
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = NULL;
    fdps_opening *script = NULL;
    bool ok = false;
    const bool march = code == 12;
    const unsigned mover = march ? 0 : 15;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK)
        goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const fdps_active_snapshot initial = *snapshot;
    const unsigned count = snapshot->header.actor_count, after = march ? 26u : 20u;
    fdps_saved_unit native_before[20];
    uint8_t state_before[FDPS_SAVE_TERRAIN_STATE_BYTES], state_after[FDPS_SAVE_TERRAIN_STATE_BYTES];
    if (snapshot->header.stage != 7 || count != SDL_arraysize(native_before) ||
        !read_reward_sample(directory, "EVENT-BEFORE", "-ACTORS", native_before, sizeof(native_before)) ||
        !read_reward_sample(directory, "MAP-STATE", "-BEFORE", state_before, sizeof(state_before)) ||
        !read_reward_sample(directory, "MAP-STATE", "-AFTER", state_after, sizeof(state_after))) goto done;
    const fdps_saved_cell goal = native_before[mover].cell;
    if (!march) {
        uint32_t cursor[3];
        if (!read_reward_sample(directory, "MAP07-ARRIVAL-EMPTY-CELL", "-TO-CURSOR", cursor, sizeof(cursor))) goto done;
        const fdps_saved_cell destination = {(uint8_t)(SDL_Swap32LE(cursor[2]) / FDPS_TILE_PREVIEW_SIDE),
                                             (uint8_t)(SDL_Swap32LE(cursor[0]) / FDPS_TILE_PREVIEW_SIDE)};
        for (unsigned i = 0; i < count; ++i) {
            if (!fdps_session_field_actor_ready(&session, i, FDPS_PLAYER_SIDE) || snapshot->actors[i].flags & 4u)
                continue;
            if (!fdps_session_begin_field_march(&session, i, destination, NULL)) goto done;
            const fdps_saved_cell *path;
            if (fdps_session_route_cells(&session, &path) > 1) {
                const uint8_t facing = path[0].x != path[1].x ? (path[0].x > path[1].x ? 3 : 1) :
                                                               (path[0].y > path[1].y ? 0 : 2);
                fdps_session_face_route_actor(&session, facing);
            }
            fdps_field_event_action moved;
            if (!fdps_session_commit_field_march(&session, &moved) || moved.code != FDPS_FIELD_EVENT_DONE) goto done;
        }
    }
    if (!(march ? fdps_session_begin_field_march(&session, mover, goal, NULL) :
                  fdps_session_begin_field_ai(&session, mover, false, NULL))) goto done;
    const fdps_saved_cell *cells;
    if (fdps_session_route_cells(&session, &cells) != 2 || cells[0].x != goal.x || cells[0].y != goal.y) {
        SDL_SetError("Original MAP07 event %u did not walk one cell to the trigger", code);
        goto done;
    }
    fdps_session_face_route_actor(&session, native_before[mover].bytes_03_04[0]);
    fdps_field_event_action action;
    if (!(march ? fdps_session_commit_field_march(&session, &action) :
                  fdps_session_commit_field_ai_wait(&session, &action))) goto done;
    size_t compared = 0;
    uint8_t before_presentation[sizeof(state_before)];
    SDL_memcpy(before_presentation, state_before, sizeof(state_before));
    ++before_presentation[march ? 16 : 17];
    if ((unsigned)action.code != code || action.script != (march ? 3 : 0) || action.fragment != (march ? 0 : 28) ||
        SDL_memcmp(before_presentation, snapshot->terrain_state, sizeof(before_presentation))) {
        SDL_SetError("MAP07 event %u changed the original trigger or latch before presentation", code);
        goto done;
    }
    if (!match_turn_event_actors(directory, "EVENT-BEFORE", snapshot, count, count, &compared)) goto done;
    const int tile = FDPS_TILE_PREVIEW_SIDE;
    const fdps_opening_view view = {&session.active, tile * snapshot->header.camera.x,
                                   tile * snapshot->header.camera.y, tile * goal.x, tile * goal.y};
    scene = fdps_opening_scene_create(disc);
    script = march ? fdps_opening_begin_field_script(disc, &session.active, view, action.script) :
                     fdps_opening_begin_field_dialogue(view, action.fragment);
    if (!scene || !script) goto done;
    unsigned pages = 0, dialogues = 0;
    for (;;) {
        fdps_opening_step step;
        if (!fdps_opening_next(script, &step)) goto done;
        if (step.kind == FDPS_OPENING_FINISHED) break;
        if (step.kind == FDPS_OPENING_FRAME || step.kind == FDPS_OPENING_PALETTE) continue;
        if (step.kind != FDPS_OPENING_DIALOGUE || step.value != (march ? 16 + dialogues : 28) ||
            !fdps_opening_scene_dialogue(scene, 7, step.value)) goto done;
        ++dialogues;
        fdps_opening_page_result page;
        while ((page = fdps_opening_scene_next_page(scene, script, NULL)) == FDPS_OPENING_PAGE_READY) ++pages;
        if (page != FDPS_OPENING_PAGE_DONE) goto done;
    }
    if (!fdps_session_continue_field_event(&session, &action)) goto done;
    if (pages != (march ? 13 : 1) || dialogues != (march ? 5 : 1) || action.script || action.fragment ||
        SDL_memcmp(state_after, snapshot->terrain_state, sizeof(state_after)) ||
        (march && !(snapshot->actors[mover].flags & FDPS_SAVED_UNIT_ACTED))) {
        SDL_SetError("MAP07 event %u did not complete the original dialogue and actor updates", code);
        goto done;
    }
    /* 原版在事件 12 返回的下一条指令才提交行军者的行动位。 */
    fdps_active_snapshot returned = *snapshot;
    if (march) returned.actors[mover].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    if (!match_turn_event_actors(directory, "EVENT-AFTER", &returned, count, after, &compared)) goto done;
    if (march) {
        if (!fdps_session_field_arrival(&session, goal, 0, &action) || action.script || action.arrival_script) {
            SDL_SetError("MAP07 event 12 can repeat after the original latch was set");
            goto done;
        }
    } else {
        const uint8_t rewards[] = {200, 218, 221};
        for (unsigned i = 0; i < SDL_arraysize(rewards); ++i) {
            *snapshot = initial;
            for (unsigned actor = 16; actor < 19; ++actor) snapshot->actors[actor].flags = FDPS_SAVED_UNIT_ABSENT;
            snapshot->terrain_state[17] = (uint8_t)(i + 1);
            fdps_saved_item *slot = &snapshot->actors[19].items[0];
            *slot = (fdps_saved_item){.flags = FDPS_SAVED_ITEM_EMPTY};
            if (!fdps_session_begin_field_ai(&session, mover, false, NULL) ||
                !fdps_session_commit_field_ai_wait(&session, &action) || action.fragment != 28 ||
                !fdps_session_continue_field_event(&session, &action) || action.fragment != 32 ||
                !(slot->flags & FDPS_SAVED_ITEM_EMPTY) || snapshot->actors[mover].flags != FDPS_SAVED_UNIT_ACTED ||
                !fdps_session_continue_field_event(&session, &action) || action.fragment ||
                slot->flags || slot->id != rewards[i] || snapshot->actors[mover].flags != FDPS_SAVED_UNIT_ABSENT) {
                SDL_SetError("MAP07 event 13 diverged from sub_37600 at departure count %u", i + 2);
                goto done;
            }
        }
    }
    printf("Original MAP07 event %u: %u pages, %zu actor bytes and 32 terrain bytes match\n", code, pages, compared);
    ok = true;
done:
    fdps_opening_close(script);
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

/* sub_2BAE0 @0x2be8c 提交最后的战场，sub_2A960 @0x2a960 冻结底图并绘制 GAMEOVER.SAF。 */
static bool match_event_loss_frame(fdps_session *session, fdps_opening_scene *scene, const char *directory) {
    enum { ACTOR_STEPS = 0, CURSOR_Y = 1, CURSOR_ENABLED = 2, CURSOR_X = 3, CAMERA_Y = 6, CAMERA_X = 7,
           ACTOR_CLOCK = 20, PALETTE_CLOCK = 22, PALETTE_PHASE = 23, GAME_CLOCK = 39 };
    const char *draw = "LOSS-DRAW-START", *copied = "LOSS-DRAW-COPIED";
    uint32_t before[40], after[40], terrain[2], final_terrain[2];
    uint8_t pixels[VGA_W * VGA_H], expected[sizeof(pixels)], dac[VGA_PALETTE_SIZE], original_dac[sizeof(dac)];
    fdps_media_program program;
    if (!read_reward_sample(directory, draw, "-DRAWING-CLOCK", before, sizeof(before)) ||
        !read_reward_sample(directory, draw, "-TILE-CLOCK", terrain, sizeof(terrain)) ||
        !read_reward_sample(directory, copied, "-DRAWING-CLOCK", after, sizeof(after)) ||
        !read_reward_sample(directory, copied, "-TILE-CLOCK", final_terrain, sizeof(final_terrain)) ||
        !read_vga_sample(directory, "loss-backdrop", original_dac, expected) ||
        !fdps_media_load_program(session->disc, &program)) return false;
    for (size_t i = 0; i < SDL_arraysize(before); ++i) {
        before[i] = SDL_Swap32LE(before[i]);
        after[i] = SDL_Swap32LE(after[i]);
    }
    if (!before[CURSOR_ENABLED] || before[GAME_CLOCK] != after[GAME_CLOCK])
        return SDL_SetError("Original loss frame must include the restored cursor and a single drawing tick");
    const unsigned tile = FDPS_TILE_PREVIEW_SIDE;
    session->active.snapshot.header.cursor = (fdps_saved_cell){before[CURSOR_X] / tile, before[CURSOR_Y] / tile};
    fdps_session_clear_field_actions(session);
    const fdps_field_view field = {.mode = FDPS_FIELD_FREE, .camera_x = (int)before[CAMERA_X],
                                  .camera_y = (int)before[CAMERA_Y]};
    fdps_opening_frame_time time = {before[GAME_CLOCK], before[ACTOR_STEPS], (SDL_Swap32LE(terrain[0]) & 255u) != 0};
    fdps_opening_scene_restore_time(scene, time, SDL_Swap32LE(terrain[1]), before[ACTOR_CLOCK]);
    unsigned recorded_clock = before[GAME_CLOCK];
    if (!fdps_opening_scene_draw_field_timed(scene, session, &field, &time, read_fixed_sample_clock, &recorded_clock,
                                            NULL, pixels)) return false;
    const unsigned stage = session->active.snapshot.header.stage;
    fdps_terrain_clock palette_clock = {.clock = before[PALETTE_CLOCK], .phase = before[PALETTE_PHASE]};
    SDL_memcpy(dac, session->active.palette, sizeof(dac));
    fdps_media_terrain_palette(&program, stage, palette_clock.phase, dac);
    fdps_media_cycle_terrain(&program, stage, after[PALETTE_CLOCK], &palette_clock, dac);
    const unsigned diff = different_indices(expected, pixels);
    const bool palette_matches = palette_clock.phase == after[PALETTE_PHASE] && !SDL_memcmp(dac, original_dac, sizeof(dac));
    if (diff || !palette_matches || time.actor_steps != after[ACTOR_STEPS] ||
        time.alternate_tiles != ((SDL_Swap32LE(final_terrain[0]) & 255u) != 0))
        return SDL_SetError("Original event loss backdrop: %u differing indices, palette matches=%d, actor step %u/%u",
                            diff, palette_matches, time.actor_steps, after[ACTOR_STEPS]);
    fdps_vfs misc = {0};
    fdps_saf clip;
    char *path = fdps_disc_hdd_path(session->disc, "MISC.VFS");
    SDL_IOStream *file = path ? fd_open_asset(path) : NULL;
    SDL_free(path);
    if (!file) return SDL_SetError("Cannot open original loss archive");
    uint8_t *bytes = fdps_vfs_open(&misc, file) == 0 ? read_reference_saf(file, &misc, "GAMEOVER.SAF", &clip) : NULL;
    fdps_vfs_close(&misc);
    SDL_CloseIO(file);
    if (!bytes) return SDL_SetError("Cannot read original loss animation");
    const bool drawn = fdps_opening_scene_field_saf(scene, &clip, 1, 0, 0, false, pixels, NULL);
    SDL_free(bytes);
    if (!drawn || !read_vga_sample(directory, "game-over-first", original_dac, expected)) return false;
    const unsigned animation_diff = different_indices(expected, pixels);
    if (animation_diff || SDL_memcmp(dac, original_dac, sizeof(dac)))
        return SDL_SetError("Original event loss animation: %u differing indices or palette differs", animation_diff);
    puts("Original event loss: restored battlefield and first GAMEOVER.SAF frame match all VGA indices and DAC bytes.");
    return true;
}

typedef struct {
    unsigned tick, interrupt_us, next_us;
} event_dialogue_latch;

static unsigned read_event_dialogue_latch(void *userdata, unsigned raster_us) {
    event_dialogue_latch *latch = userdata;
    if (raster_us < latch->interrupt_us) return latch->tick;
    latch->next_us = SDL_min(latch->next_us, raster_us + 1u);
    return latch->tick + 1u;
}

/* sub_2BF60 @0x2bf60 在两个绘制批次之间可能读到新的计时中断。 */
static bool match_event10_first_page(fdps_opening_scene *scene, fdps_opening *dialogue,
                                     const char *directory, const char *latches) {
    enum { ACTORS = 0, CURSOR_Y = 1, CURSOR_X = 3, CAMERA_Y = 6, CAMERA_X = 7, ACTOR_CLOCK = 20, TICK = 39 };
    uint32_t start[40], shadows[40], actors[40], interval[2];
    uint8_t expected[VGA_W * VGA_H], pixels[sizeof(expected)] = {0}, dac[VGA_PALETTE_SIZE];
    if (!read_reward_sample(latches, "DRAW-00", "-START", start, sizeof(start)) ||
        !read_reward_sample(latches, "DRAW-00", "-SHADOWS", shadows, sizeof(shadows)) ||
        !read_reward_sample(latches, "DRAW-00", "-ACTORS", actors, sizeof(actors)) ||
        !read_reward_sample(latches, "DRAW-00", "-INTERRUPT-WINDOW", interval, sizeof(interval)) ||
        !read_vga_sample(directory, "turn-12-first-page-0", dac, expected)) return false;

    const fdps_opening_view view = fdps_opening_current(dialogue);
    const unsigned tick = SDL_Swap32LE(start[TICK]), last = SDL_Swap32LE(start[ACTOR_CLOCK]);
    const unsigned lower = SDL_Swap32LE(interval[0]), upper = SDL_Swap32LE(interval[1]);
    if (SDL_Swap32LE(shadows[TICK]) != tick || SDL_Swap32LE(actors[TICK]) != tick + 1 ||
        SDL_Swap32LE(actors[ACTORS]) != (SDL_Swap32LE(start[ACTORS]) + 2u) % 16u || last + 1u != tick ||
        lower > upper || upper >= 40000u ||
        view.camera_x != (int)SDL_Swap32LE(start[CAMERA_X]) || view.camera_y != (int)SDL_Swap32LE(start[CAMERA_Y]) ||
        view.cursor_x != (int)SDL_Swap32LE(start[CURSOR_X]) || view.cursor_y != (int)SDL_Swap32LE(start[CURSOR_Y]))
        return SDL_SetError("Invalid original MAP07 dialogue clock or viewport");

    unsigned glyphs;
    const fdps_opening_frame_time time = {tick, SDL_Swap32LE(start[ACTORS]), false};
    if (!fdps_opening_scene_draw_focus(scene, view, time, false, FDPS_OPENING_PANEL_STEPS - 1, pixels) ||
        !fdps_opening_scene_publish_page(scene, pixels, &glyphs) || glyphs != 26)
        return SDL_SetError("Cannot prepare the original event 10 first dialogue page");
    for (unsigned interrupt = lower; interrupt <= upper;) {
        event_dialogue_latch latch = {tick, interrupt, upper + 1u};
        fdps_opening_scene_restore_time(scene, time, tick, last);
        if (!fdps_opening_scene_draw_dialogue_timed(scene, view, tick, 0, FDPS_OPENING_DIALOGUE_TEXT,
                                                   read_event_dialogue_latch, &latch, NULL, pixels)) return false;
        if (!different_indices(expected, pixels)) {
            printf("Original event 10 first page: all 64000 indices match with a game tick at %u us (native bounds %u..%u)\n",
                   interrupt, lower, upper);
            return true;
        }
        interrupt = latch.next_us;
    }
    return SDL_SetError("Event 10 original first dialogue page differs throughout the recorded interrupt window");
}

static bool match_turn_event(fdps_disc *disc, const char *save, const char *directory, const char *code,
                             const char *frame_recording) {
    static const struct {
        const char *code;
        fdps_field_event event;
        unsigned stage, turn, side, before, during, after, fragment, pages, trailing_group;
    } cases[] = {
        {"0", FDPS_FIELD_EVENT_REINFORCE_CHAIN, 2, 3, 0, 10, 10, 14, 19, 2, 2},
        {"3", FDPS_FIELD_EVENT_RELEASE_AI, 1, 10, 0, 29, 29, 29, 0, 0, 0},
        {"5", FDPS_FIELD_EVENT_REINFORCE_DEFEAT, 2, 22, 0, 10, 10, 54, 23, 1, 15},
        {"6", FDPS_FIELD_EVENT_STAGE_3_REINFORCEMENT, 3, 3, 0, 26, 26, 26, 23, 3, 0},
        {"6", FDPS_FIELD_EVENT_STAGE_3_REINFORCEMENT, 3, 5, 0, 26, 33, 33, 24, 1, 0},
        {"9", FDPS_FIELD_EVENT_RELEASE_AI_GROUP, 6, 2, 0, 9, 9, 9, 0, 0, 0},
        {"10", FDPS_FIELD_EVENT_STAGE_7, 7, 1, 0, 19, 19, 19, 12, 1, 0},
        {"10", FDPS_FIELD_EVENT_STAGE_7, 7, 3, 0, 19, 19, 20, 13, 2, 0},
        {"10", FDPS_FIELD_EVENT_STAGE_7, 7, 4, 0, 20, 20, 20, 14, 2, 0},
        {"10", FDPS_FIELD_EVENT_STAGE_7, 7, 10, 0, 19, 23, 23, 21, 3, 0},
        {"10", FDPS_FIELD_EVENT_STAGE_7, 7, 12, 0, 19, 28, 28, 34, 3, 0},
        {"14", FDPS_FIELD_EVENT_STAGE_8_REINFORCEMENT, 8, 15, 0, 32, 38, 38, 23, 1, 0},
        {"17", FDPS_FIELD_EVENT_STAGE_10_REINFORCEMENT, 10, 4, 0, 26, 42, 42, 15, 1, 0},
        {"17", FDPS_FIELD_EVENT_STAGE_10_REINFORCEMENT, 10, 7, 0, 42, 58, 58, 15, 1, 0},
        {"19", FDPS_FIELD_EVENT_STAGE_13_REINFORCEMENT, 13, 6, 2, 29, 46, 46, 17, 1, 0},
        {"23", FDPS_FIELD_EVENT_RELEASE_AI_BY_TURN, 15, 5, 0, 35, 35, 35, 0, 0, 0},
        {"23", FDPS_FIELD_EVENT_RELEASE_AI_BY_TURN, 15, 15, 0, 35, 35, 35, 0, 0, 0},
        {"24", FDPS_FIELD_EVENT_REINFORCE_SUCCESSIVE, 16, 8, 0, 33, 39, 39, 0, 0, 0},
        {"24", FDPS_FIELD_EVENT_REINFORCE_SUCCESSIVE, 16, 9, 0, 33, 34, 34, 0, 0, 0},
        {"25", FDPS_FIELD_EVENT_REINFORCE_TURN, 17, 4, 0, 28, 32, 32, 0, 0, 0},
        {"25", FDPS_FIELD_EVENT_REINFORCE_TURN, 17, 13, 0, 60, 75, 75, 0, 0, 0},
        {"26", FDPS_FIELD_EVENT_REINFORCE_DIALOGUE, 18, 6, 2, 54, 55, 55, 10, 4, 0},
        {"36", FDPS_FIELD_EVENT_STAGE_23_DIALOGUE, 23, 5, 0, 21, 21, 30, 16, 5, 2},
        {"36", FDPS_FIELD_EVENT_STAGE_23_DIALOGUE, 23, 7, 2, 21, 22, 22, 14, 13, 0},
        {"36", FDPS_FIELD_EVENT_STAGE_23_DIALOGUE, 23, 8, 0, 21, 21, 21, 17, 2, 0},
        {"36", FDPS_FIELD_EVENT_STAGE_23_DIALOGUE, 23, 10, 0, 21, 48, 48, 18, 7, 0},
        {"36", FDPS_FIELD_EVENT_STAGE_23_DIALOGUE, 23, 13, 0, 21, 21, 30, 19, 7, 3},
        {"36", FDPS_FIELD_EVENT_STAGE_23_DIALOGUE, 23, 15, 0, 21, 21, 36, 20, 6, 5},
        {"40", FDPS_FIELD_EVENT_STAGE_25_RELEASE_AI, 25, 4, 0, 80, 80, 80, 22, 1, 0},
        {"44", FDPS_FIELD_EVENT_REINFORCE_FOCUS, 27, 2, 0, 49, 52, 52, 0, 0, 0}
    };
    fdps_session session = {.disc = disc};
    fdps_opening *dialogue = NULL;
    fdps_opening_scene *scene = NULL;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK)
        goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    unsigned i = 0;
    while (i < SDL_arraysize(cases) &&
           (SDL_strcmp(cases[i].code, code) || snapshot->header.stage != cases[i].stage ||
            snapshot->header.turn + (cases[i].side == 2) != cases[i].turn)) ++i;
    if (i == SDL_arraysize(cases)) {
        SDL_SetError("Unexpected saved prerequisites for turn event %s", code);
        goto done;
    }
    const bool map02 = cases[i].stage == 2;
    const bool map07 = cases[i].event == FDPS_FIELD_EVENT_STAGE_7;
    const unsigned script = map07 && (cases[i].turn == 3 || cases[i].turn == 4) ? cases[i].turn - 2 : 0;
    uint8_t terrain[FDPS_SAVE_TERRAIN_STATE_BYTES];
    const unsigned before = cases[i].before, after = cases[i].after;
    if (snapshot->header.actor_count != (map02 ? 5u : before)) {
        SDL_SetError("Unexpected saved actor count for turn event %s", code);
        goto done;
    }
    if (cases[i].event == FDPS_FIELD_EVENT_REINFORCE_CHAIN && !match_map02_march_arrival(&session, directory))
        goto done;
    /* 在原版调用点取数，保留此前本回合的实际行动结果。 */
    snapshot->header.turn = (uint8_t)cases[i].turn;
    snapshot->header.actor_count = (uint8_t)before;
    if (!read_reward_sample(directory, "EVENT-BEFORE", "-ACTORS", snapshot->actors, before * sizeof(snapshot->actors[0])) ||
        !fdps_save_validate_active(snapshot) || !fdps_resume_refresh_actor_icons(&session.active, disc)) goto done;
    if (map07 && (!read_reward_sample(directory, "MAP-STATE", "-BEFORE", terrain, sizeof(terrain)) ||
                  SDL_memcmp(terrain, snapshot->terrain_state, sizeof(terrain)))) {
        SDL_SetError("Event 10 save does not match the original terrain state before the event");
        goto done;
    }
    unsigned next = 0;
    fdps_field_event_action event;
    if (cases[i].event == FDPS_FIELD_EVENT_STAGE_3_REINFORCEMENT && cases[i].turn == 5) {
        /* 可加入七名单位，但缺少镜头所需的槽位 31 时整个增援不得提交。 */
        snapshot->header.actor_count = 24;
        const fdps_active_snapshot unchanged = *snapshot;
        const void *icons = session.active.icons.previews;
        if (fdps_session_next_field_event(&session, (uint8_t)cases[i].side, &next, &event) ||
            next || SDL_memcmp(&unchanged, snapshot, sizeof(unchanged)) || session.active.icons.previews != icons ||
            !SDL_strstr(SDL_GetError(), "requires actor slot 31")) {
            SDL_SetError("Incomplete event 6 fixture did not reject the missing focus actor atomically");
            goto done;
        }
        SDL_ClearError();
        snapshot->header.actor_count = (uint8_t)before;
    }
    if (cases[i].event == FDPS_FIELD_EVENT_STAGE_13_REINFORCEMENT) {
        /* 保留第一处镜头所需的槽位 36，缺少第二处槽位 42 时拒绝提交整组增援。 */
        snapshot->header.actor_count = 25;
        const fdps_active_snapshot unchanged = *snapshot;
        const void *icons = session.active.icons.previews;
        if (fdps_session_next_field_event(&session, (uint8_t)cases[i].side, &next, &event) ||
            next || SDL_memcmp(&unchanged, snapshot, sizeof(unchanged)) || session.active.icons.previews != icons ||
            !SDL_strstr(SDL_GetError(), "requires actor slot 42")) {
            SDL_SetError("Incomplete event 19 fixture did not reject the second focus actor atomically");
            goto done;
        }
        SDL_ClearError();
        snapshot->header.actor_count = (uint8_t)before;
    }
    if (cases[i].event == FDPS_FIELD_EVENT_RELEASE_AI_GROUP) {
        /* 缺少槽位 8 时，已经载入的单位和触发位置都要保留。 */
        fdps_saved_unit unchanged[9];
        SDL_memcpy(unchanged, snapshot->actors, sizeof(unchanged));
        snapshot->header.actor_count = 8;
        if (fdps_session_next_field_event(&session, (uint8_t)cases[i].side, &next, &event) ||
            next || SDL_memcmp(unchanged, snapshot->actors, sizeof(unchanged))) {
            SDL_SetError("Incomplete event 9 fixture changed the original actor records");
            goto done;
        }
        SDL_ClearError();
        snapshot->header.actor_count = (uint8_t)before;
    }
    if (!fdps_session_next_field_event(&session, (uint8_t)cases[i].side, &next, &event)) goto done;
    if (event.code != cases[i].event || snapshot->header.actor_count != cases[i].during ||
        event.script != script || event.fragment != (script ? 0 : cases[i].fragment) ||
        event.group != cases[i].trailing_group) {
        SDL_SetError("Original turn event %s entered a different dialogue or actor state", code);
        goto done;
    }
    size_t compared = 0;
    if (event.code == FDPS_FIELD_EVENT_STAGE_3_REINFORCEMENT || event.code == FDPS_FIELD_EVENT_STAGE_25_RELEASE_AI) {
        uint32_t fragment;
        if (!read_reward_sample(directory, "EVENT-DIALOGUE", "-FRAGMENT", &fragment, sizeof(fragment)) ||
            !match_turn_event_actors(directory, "EVENT-JOINED", snapshot, before, cases[i].during, &compared))
            goto done;
        const bool focused = event.code == FDPS_FIELD_EVENT_STAGE_3_REINFORCEMENT && cases[i].turn == 5;
        if (SDL_Swap32LE(fragment) != event.fragment || event.focus_frames != (focused ? 12u : 0u) ||
            (focused && (event.focus_cell.x != snapshot->actors[31].cell.x ||
                         event.focus_cell.y != snapshot->actors[31].cell.y))) {
            SDL_SetError("Turn event %s used a different original dialogue or focus target", code);
            goto done;
        }
    }
    if (event.code == FDPS_FIELD_EVENT_STAGE_23_DIALOGUE) {
        uint32_t fragment;
        if (!read_reward_sample(directory, "EVENT", "-FRAGMENT", &fragment, sizeof(fragment)) ||
            !match_turn_event_actors(directory, "EVENT-DIALOGUE", snapshot, before, cases[i].during, &compared))
            goto done;
        if (SDL_Swap32LE(fragment) != event.fragment) {
            SDL_SetError("Turn event %s used dialogue fragment %u, original %u", code, (unsigned)event.fragment,
                         (unsigned)SDL_Swap32LE(fragment));
            goto done;
        }
    }
    if (map07) {
        uint32_t fragment;
        if (!read_reward_sample(directory, "EVENT", "-FRAGMENT", &fragment, sizeof(fragment))) goto done;
        if (SDL_Swap32LE(fragment) != cases[i].fragment) {
            SDL_SetError("Event 10 fixture has a different dialogue fragment");
            goto done;
        }
    }
    if (event.code == FDPS_FIELD_EVENT_STAGE_10_REINFORCEMENT || event.code == FDPS_FIELD_EVENT_STAGE_13_REINFORCEMENT) {
        const bool map10 = event.code == FDPS_FIELD_EVENT_STAGE_10_REINFORCEMENT;
        const unsigned frames = map10 && cases[i].turn == 4 ? 0u : 12u;
        const unsigned slots[] = {map10 ? 52u : 36u, map10 ? 44u : 42u};
        uint32_t fragment;
        if (!read_reward_sample(directory, "EVENT-DIALOGUE", "-FRAGMENT", &fragment, sizeof(fragment)) ||
            !match_turn_event_actors(directory, "EVENT-JOINED", snapshot, before, cases[i].during, &compared))
            goto done;
        if (SDL_Swap32LE(fragment) != event.fragment || event.focus_frames != frames || event.next_focus_frames != frames) {
            SDL_SetError("Turn event %s changed the original dialogue or the focus duration", code);
            goto done;
        }
        const fdps_saved_cell cells[] = {event.focus_cell, event.next_focus_cell};
        for (size_t focus = 0; frames && focus < SDL_arraysize(cells); ++focus) {
            uint32_t cursor[7];
            const char *sample = focus ? "FOCUS-1-00" : "FOCUS-0-00";
            if (!read_reward_sample(directory, sample, "-STATE", cursor, sizeof(cursor))) goto done;
            if (SDL_memcmp(&cells[focus], &snapshot->actors[slots[focus]].cell, sizeof(cells[focus])) ||
                SDL_Swap32LE(cursor[0]) != FDPS_TILE_PREVIEW_SIDE * cells[focus].y ||
                SDL_Swap32LE(cursor[2]) != FDPS_TILE_PREVIEW_SIDE * cells[focus].x) {
                SDL_SetError("Original event %s focus %zu latches a different cursor", code, focus + 1);
                goto done;
            }
        }
    }
    if (map02 && (fdps_session_field_outcome(&session) != FDPS_FIELD_UNRESOLVED ||
                  !match_turn_event_actors(directory, "EVENT-BEFORE", snapshot, before, before, &compared)))
        goto done;
    const bool two_dialogues = cases[i].event == FDPS_FIELD_EVENT_REINFORCE_CHAIN;
    const unsigned fragments[] = {cases[i].fragment, two_dialogues ? 20u : 0u};
    const unsigned page_counts[] = {cases[i].pages, two_dialogues ? 4u : 0u};
    for (unsigned part = 0; part < SDL_arraysize(fragments) && fragments[part]; ++part) {
        enum { TILE = FDPS_TILE_PREVIEW_SIDE };
        const fdps_saved_active_header header = snapshot->header;
        const unsigned fragment = fragments[part], page_count = page_counts[part];
        if ((!event.script && event.fragment != fragment) || (part && header.actor_count != after)) {
            SDL_SetError("Turn event %s advanced its dialogue or reinforcement out of order", code);
            goto done;
        }
        const fdps_opening_view view = {&session.active, header.camera.x * TILE, header.camera.y * TILE,
                                        header.cursor.x * TILE, header.cursor.y * TILE};
        dialogue = event.script ? fdps_opening_begin_field_script(disc, &session.active, view, event.script) :
                                  fdps_opening_begin_field_dialogue(view, fragment);
        if (!scene) scene = fdps_opening_scene_create(disc);
        fdps_opening_step step;
        if (!dialogue || !scene) goto done;
        unsigned pages = 0;
        unsigned dialogs = 0;
        for (;;) {
            if (!fdps_opening_next(dialogue, &step)) goto done;
            if (step.kind == FDPS_OPENING_FINISHED) break;
            if (step.kind == FDPS_OPENING_FRAME) continue;
            if (step.kind != FDPS_OPENING_DIALOGUE || step.value != fragment || ++dialogs != 1) {
                SDL_SetError("Turn event %s emitted an unexpected script step at 0x%zx", code, step.script_offset);
                goto done;
            }
            if (!fdps_opening_scene_dialogue(scene, header.stage, step.value)) goto done;
            fdps_opening_page_result page;
            while ((page = fdps_opening_scene_next_page(scene, dialogue, NULL)) == FDPS_OPENING_PAGE_READY) {
                if (++pages == 1 && frame_recording && map07 &&
                    !match_event10_first_page(scene, dialogue, directory, frame_recording)) goto done;
            }
            if (page != FDPS_OPENING_PAGE_DONE) goto done;
        }
        if (pages != page_count) {
            SDL_SetError("Turn event %s expected %u original dialogue pages, got %u", code, page_count, pages);
            goto done;
        }
        printf("Original turn event %s: dialogue fragment %u and %u pages match\n", code, fragment, pages);
        fdps_opening_close(dialogue);
        dialogue = NULL;
        if (event.code == FDPS_FIELD_EVENT_STAGE_25_RELEASE_AI) {
            snapshot->header.actor_count = 45;
            fdps_saved_unit unchanged[45];
            SDL_memcpy(unchanged, snapshot->actors, sizeof(unchanged));
            if (fdps_session_continue_field_event(&session, &event) || event.fragment != fragment ||
                SDL_memcmp(unchanged, snapshot->actors, sizeof(unchanged))) {
                SDL_SetError("Incomplete event 40 fixture changed actor strategy before validating all slots");
                goto done;
            }
            SDL_ClearError();
            snapshot->header.actor_count = (uint8_t)before;
        }
        if (!fdps_session_continue_field_event(&session, &event)) goto done;
    }
    if (event.fragment || event.script || event.group || event.followup ||
        (event.code == FDPS_FIELD_EVENT_STAGE_13_REINFORCEMENT && (event.focus_frames || event.next_focus_frames))) {
        SDL_SetError("Turn event %s left an unexpected dialogue or reinforcement", code);
        goto done;
    }
    if (map02) {
        uint32_t result;
        if (!read_reward_sample(directory, "EVENT", "-RESULT", &result, sizeof(result))) goto done;
        const fdps_field_outcome outcome = fdps_session_field_outcome(&session);
        if (SDL_Swap32LE(result) != (unsigned)(outcome == FDPS_FIELD_DEFEATED_BY_EVENT)) {
            SDL_SetError("Turn event %s has a different original battle result", code);
            goto done;
        }
        printf("Original turn event %s: battle result %u matches\n", code, (unsigned)SDL_Swap32LE(result));
    }
    if (!match_turn_event_actors(directory, "EVENT-AFTER", snapshot, before, after, &compared) ||
        !fdps_session_next_field_event(&session, (uint8_t)cases[i].side, &next, &event)) goto done;
    if (map07 && (!read_reward_sample(directory, "MAP-STATE", "-AFTER", terrain, sizeof(terrain)) ||
                  SDL_memcmp(terrain, snapshot->terrain_state, sizeof(terrain)))) {
        SDL_SetError("Turn event 10 applied a different terrain state");
        goto done;
    }
    if (event.code != FDPS_FIELD_EVENT_DONE || snapshot->header.actor_count != after) {
        SDL_SetError("Turn event %s unexpectedly repeated", code);
        goto done;
    }
    if (frame_recording && cases[i].event == FDPS_FIELD_EVENT_REINFORCE_DEFEAT &&
        !match_event_loss_frame(&session, scene, frame_recording)) goto done;
    printf("Original turn event %s: stage %u, turn %u, side %u, actors %u -> %u -> %u, %zu defined actor bytes exact\n",
           code, cases[i].stage, cases[i].turn, cases[i].side, before, cases[i].during, after, compared);
    ok = true;
done:
    fdps_opening_scene_close(scene);
    fdps_opening_close(dialogue);
    fdps_session_close(&session);
    return ok;
}

static bool match_ai_spell(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    uint32_t args[3], result[7], count;
    fdps_saved_unit actors[FDPS_SAVE_ACTOR_CAPACITY];
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !read_reward_sample(directory, "SPELL-CHECK-00", "-ARGS", args, sizeof(args)) ||
        !read_reward_sample(directory, "SPELL-CHECK-00", "-CHOICE", result, sizeof(result)) ||
        !read_reward_sample(directory, "SPELL-CHECK-00", "-COUNT", &count, sizeof(count))) goto done;
    const unsigned index = SDL_Swap32LE(args[1]);
    const unsigned side = SDL_Swap32LE(args[2]);
    const unsigned actor_count = SDL_Swap32LE(count);
    const unsigned score = SDL_Swap32LE(result[0]);
    if (!actor_count || actor_count > FDPS_SAVE_ACTOR_CAPACITY || index >= actor_count || side > 1) {
        SDL_SetError("Invalid native AI spell recording");
        goto done;
    }
    const size_t bytes = actor_count * sizeof(*actors);
    if (!read_reward_sample(directory, "SPELL-CHECK-00", "-ACTORS", actors, bytes)) goto done;
    /* 使用原版实际算分时的单位记录，保留此前行军及增援的结果。 */
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    snapshot->header.actor_count = (uint8_t)actor_count;
    SDL_memcpy(snapshot->actors, actors, bytes);
    if (snapshot->actors[index].side != side || !fdps_save_validate_active(snapshot)) goto done;
    const uint32_t seed = session.field_random_state;
    fdps_field_spell_choice choice;
    if (!fdps_session_score_field_spell(&session, index, &choice)) goto done;
    if (SDL_memcmp(snapshot->actors, actors, bytes) || session.field_random_state != seed || fdps_session_route_cells(&session, NULL) ||
        choice.score != score || (score >= 6 && (choice.id != SDL_Swap32LE(result[2]) ||
          choice.cell.x != SDL_Swap32LE(result[5]) || choice.cell.y != SDL_Swap32LE(result[6])))) {
        SDL_SetError("Unit %u spell scoring differs: expected score %u, got %u for spell %u at (%u,%u)",
                     index, score, choice.score, choice.id, (unsigned)choice.cell.x, (unsigned)choice.cell.y);
        goto done;
    }
    if (!score) {
        if (!fdps_session_begin_field_ai(&session, index, true, NULL) || fdps_session_route_cells(&session, NULL)) {
            SDL_SetError("Unit %u incorrectly acted in the priority pass", index);
            goto done;
        }
        printf("Original spell choice: unit %u scored 0 and took no priority action\n", index);
    } else {
        uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
        if (!read_reward_sample(directory, "SPELL-TARGETS", "", targets, choice.count)) goto done;
        if (SDL_memcmp(choice.targets, targets, choice.count)) {
            SDL_SetError("Unit %u selected the wrong spell targets", index);
            goto done;
        }
        printf("Original spell choice: unit %u, spell %u, score %u, center (%u,%u), %u targets in original order\n",
               index, choice.id, score, (unsigned)choice.cell.x, (unsigned)choice.cell.y, choice.count);
    }
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

/* sub_1A4C0 @0x1a4c0：用事件 10 的友军单目标和事件 26 的敌方多目标实录检查同一提交路径。 */
static bool match_field_spell_damage(fdps_disc *disc, const char *save, const char *directory, bool ally) {
    fdps_session session = {.disc = disc};
    fdps_saved_unit before[FDPS_SAVE_ACTOR_CAPACITY], after[FDPS_SAVE_ACTOR_CAPACITY];
    uint32_t count, seed, args[3];
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !read_reward_sample(directory, "SPELL-BEFORE", "-COUNT", &count, sizeof(count)) ||
        !read_reward_sample(directory, "SPELL", "-SEED", &seed, sizeof(seed)) ||
        !read_reward_sample(directory, "SPELL-IMPACT-0", "-ARGS", args, sizeof(args))) goto done;
    count = SDL_Swap32LE(count);
    seed = SDL_Swap32LE(seed);
    const unsigned caster = SDL_Swap32LE(args[0]), id = SDL_Swap32LE(args[2]);
    if (count > SDL_arraysize(before) || caster >= count) {
        SDL_SetError("Invalid original spell actor count or slot");
        goto done;
    }
    const size_t bytes = count * sizeof(*before);
    if (!read_reward_sample(directory, "SPELL-BEFORE", "-ACTORS", before, bytes) ||
        !read_reward_sample(directory, "SPELL-AFTER", "-ACTORS", after, bytes)) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    snapshot->header.actor_count = (uint8_t)count;
    SDL_memcpy(snapshot->actors, before, bytes);
    session.field_random_state = seed;
    if (!fdps_save_validate_active(snapshot) || !fdps_session_begin_field_ai(&session, caster, !ally, NULL)) goto done;
    const fdps_field_spell_choice *choice = fdps_session_field_spell(&session);
    /* 事件 26 每个后续受击演出之间实测推进 27 次计时中断。 */
    static const unsigned elapsed[] = {0, 27, 27};
    const unsigned impacts = ally ? 1u : SDL_arraysize(elapsed);
    uint16_t mp, hp;
    bool hit;
    if (before[caster].side != (ally ? 1u : 0u) || !choice || choice->id != id || choice->count != impacts ||
        fdps_session_can_commit_wait(&session) || fdps_session_commit_field_spell(&session) ||
        fdps_session_roll_field_spell_hit(&session, choice->targets[0], &hp, &hit) ||
        !fdps_session_charge_field_spell(&session, &mp) || mp != fdps_save_unit_mp(&after[caster]) ||
        fdps_session_charge_field_spell(&session, &mp) ||
        fdps_session_roll_field_spell_hit(&session, ally ? caster : choice->targets[1], &hp, &hit) ||
        session.field_random_state != seed) {
        SDL_SetError("Original spell selection, staged MP, or hit order differs");
        goto done;
    }
    fdps_session_cancel_route(&session);
    if (fdps_session_field_spell(&session) || SDL_memcmp(snapshot->actors, before, bytes) ||
        !fdps_session_begin_field_ai(&session, caster, !ally, NULL) || !fdps_session_charge_field_spell(&session, &mp)) goto done;
    for (unsigned i = 0; i < impacts; ++i) {
        char checkpoint[24];
        uint32_t expected_seed;
        SDL_snprintf(checkpoint, sizeof(checkpoint), "SPELL-IMPACT-%u", i);
        if (!read_reward_sample(directory, checkpoint, "-ARGS", args, sizeof(args)) ||
            !read_reward_sample(directory, checkpoint, "-SEED", &expected_seed, sizeof(expected_seed))) goto done;
        const unsigned target = SDL_Swap32LE(args[1]);
        fdps_field_random_advance(&session.field_random_state, elapsed[i]);
        if (caster != SDL_Swap32LE(args[0]) || id != SDL_Swap32LE(args[2]) || target >= count ||
            !fdps_session_roll_field_spell_hit(&session, target, &hp, &hit) || !hit ||
            hp != fdps_save_unit_hp(&after[target]) || session.field_random_state != SDL_Swap32LE(expected_seed) ||
            SDL_memcmp(snapshot->actors, before, bytes)) {
            SDL_SetError("Original spell %u damage or RNG differs at target %u", id, target);
            goto done;
        }
        printf("Original spell %u target %u: HP %u -> %u, RNG 0x%08" PRIx32 "\n", id, target,
               (unsigned)fdps_save_unit_hp(&before[target]), (unsigned)hp, session.field_random_state);
    }
    if (!fdps_session_commit_field_spell(&session) || session.field_attack_actor != caster + 1 ||
        fdps_session_field_spell(&session) || SDL_memcmp(snapshot->actors, after, bytes)) {
        SDL_SetError("Original spell %u commit differs", id);
        goto done;
    }
    fdps_session_finish_field_attack(&session);
    after[caster].flags |= FDPS_SAVED_UNIT_ACTED;
    if (session.field_attack_actor || SDL_memcmp(snapshot->actors, after, bytes)) {
        SDL_SetError("Original spell %u final action flag differs", id);
        goto done;
    }
    printf("Original spell %u: MP %u -> %u, %zu actor bytes exact, cancellation unchanged\n",
           id, (unsigned)fdps_save_unit_mp(&before[caster]), (unsigned)mp, bytes);
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

static bool match_village_trades(const fdps_disc *disc, const char *directory) {
    static const struct { const char *name; unsigned group, id, price; } cases[] = {
        {"ITEM", 0, 180, 30}, {"HIDDEN", 2, 181, 60},
    };
    for (unsigned i = 0; i < SDL_arraysize(cases); ++i) {
        const char *name = cases[i].name;
        char before[40], after[40];
        SDL_snprintf(before, sizeof(before), "%s-ITEMS-BEFORE", name);
        SDL_snprintf(after, sizeof(after), "%s-ITEMS-AFTER", name);
        fdps_active_snapshot party = {0};
        party.header.roster_count = 1;
        fdps_saved_unit member_after;
        uint32_t funds_after;
        char funds_name[40];
        SDL_snprintf(funds_name, sizeof(funds_name), "%s-FUNDS", name);
        fdps_village_stock stock;
        if (!fdps_resume_read_village_stock(disc, 1, cases[i].group, &stock) ||
            !read_reward_sample(directory, before, "-FIRST-MEMBER", &party.roster[0], sizeof(party.roster[0])) ||
            !read_reward_sample(directory, after, "-FIRST-MEMBER", &member_after, sizeof(member_after)) ||
            !read_reward_sample(directory, funds_name, "-BEFORE", party.header.funds_le, sizeof(funds_after)) ||
            !read_reward_sample(directory, funds_name, "-AFTER", &funds_after, sizeof(funds_after))) return false;
        if (stock.count != 2 || stock.ids[0] != cases[i].id || stock.items[0].price != cases[i].price)
            return SDL_SetError("Original %s stock order or price differs", name);
        const fdps_active_snapshot saved = party;
        int quote;
        if (fdps_session_village_trade(disc, &party, 0, stock.ids[0], false, false, false, &quote) != FDPS_VILLAGE_TRADE_READY ||
            quote != (int)cases[i].price || SDL_memcmp(&party, &saved, sizeof(party)))
            return SDL_SetError("Original %s quote changes inventory or funds", name);
        if (fdps_session_village_trade(disc, &party, 0, stock.ids[0], false, false, true, &quote) != FDPS_VILLAGE_TRADE_READY ||
            SDL_memcmp(party.roster[0].items, member_after.items, sizeof(member_after.items)) ||
            fdps_session_village_funds(&party) != SDL_Swap32LE(funds_after))
            return SDL_SetError("Original %s purchase differs from DOSBox records", name);

        unsigned bought = 0;
        while (bought < FDPS_SAVED_ITEM_SLOTS && !(saved.roster[0].items[bought].flags & FDPS_SAVED_ITEM_EMPTY)) ++bought;
        if (!bought || bought >= FDPS_SAVED_ITEM_SLOTS) return SDL_SetError("Unexpected original inventory in %s", name);
        /* 隐藏商店样本卖出上一格的道具，核对新购道具左移。 */
        const unsigned sold = i ? bought - 1u : bought;
        if (member_after.items[sold].id != cases[0].id ||
            fdps_session_village_trade(disc, &party, 0, sold, true, false, true, &quote) != FDPS_VILLAGE_TRADE_READY ||
            quote != (int)(cases[0].price * 3u / 4u) ||
            fdps_session_village_funds(&party) != SDL_Swap32LE(funds_after) + (uint32_t)quote)
            return SDL_SetError("Original %s sale price differs from sub_34000", name);
        fdps_saved_item remaining[FDPS_SAVED_ITEM_SLOTS];
        /* sub_25CC0 @0x25cc0 左移余下的槽，并保留最后一槽的 ID 字节。 */
        for (unsigned slot = 0; slot < FDPS_SAVED_ITEM_SLOTS - 1; ++slot)
            remaining[slot] = member_after.items[slot + (slot >= sold)];
        remaining[FDPS_SAVED_ITEM_SLOTS - 1] = member_after.items[FDPS_SAVED_ITEM_SLOTS - 1];
        remaining[FDPS_SAVED_ITEM_SLOTS - 1].flags = FDPS_SAVED_ITEM_EMPTY;
        if (SDL_memcmp(party.roster[0].items, remaining, sizeof(remaining)))
            return SDL_SetError("Original %s sale does not compact slots like sub_25CC0", name);
        party = saved;
        SDL_zeroa(party.header.funds_le);
        const fdps_active_snapshot broke = party;
        if (fdps_session_village_trade(disc, &party, 0, stock.ids[0], false, false, true, &quote) != FDPS_VILLAGE_TRADE_FUNDS ||
            SDL_memcmp(&party, &broke, sizeof(party))) return SDL_SetError("Village accepted an unaffordable purchase");
        printf("Original %s shop: group %u, purchased item %u at %u, inventory and balance exact\n",
               name, cases[i].group, cases[i].id, cases[i].price);
    }
    return true;
}

static bool match_village_services(const fdps_disc *disc, const char *directory) {
    static const char *const names[] = {"SALE", "TRANSFER", "WEAPON"};
    static const int prices[] = {22, 0, 75};
    fdps_active_snapshot party = {0};
    fdps_saved_unit before[2], after[2];
    party.header.roster_count = SDL_arraysize(before);
    for (unsigned i = 0; i < SDL_arraysize(names); ++i) {
        char start[24], end[24];
        SDL_snprintf(start, sizeof(start), "%s-BEFORE", names[i]);
        SDL_snprintf(end, sizeof(end), "%s-AFTER", names[i]);
        uint8_t funds_before[4], funds_after[4];
        if (!read_reward_sample(directory, start, "-MEMBERS", before, sizeof(before)) ||
            !read_reward_sample(directory, start, "-FUNDS", funds_before, sizeof(funds_before)) ||
            !read_reward_sample(directory, end, "-MEMBERS", after, sizeof(after)) ||
            !read_reward_sample(directory, end, "-FUNDS", funds_after, sizeof(funds_after))) return false;
        if (!i) {
            SDL_memcpy(party.roster, before, sizeof(before));
            SDL_memcpy(party.header.funds_le, funds_before, sizeof(funds_before));
        }
        if (SDL_memcmp(party.roster, before, sizeof(before)) ||
            SDL_memcmp(party.header.funds_le, funds_before, sizeof(funds_before)))
            return SDL_SetError("Village %s changed state between original checkpoints", names[i]);
        int price = 0;
        if (i == 1) {
            fdps_active_snapshot full = party;
            for (unsigned slot = 0; slot < FDPS_SAVED_ITEM_SLOTS; ++slot)
                full.roster[1].items[slot].flags &= (uint8_t)~FDPS_SAVED_ITEM_EMPTY;
            const fdps_active_snapshot saved = full;
            if (fdps_session_village_transfer(disc, &full, 0, 3, 1) != FDPS_VILLAGE_TRADE_FULL ||
                SDL_memcmp(&full, &saved, sizeof(full)))
                return SDL_SetError("A full village transfer destination changed the roster");
            if (fdps_session_village_transfer(disc, &party, 0, 3, 1) != FDPS_VILLAGE_TRADE_READY)
                return false;
        } else {
            const bool sale = i == 0;
            const unsigned selection = sale ? 4 : 2;
            const fdps_active_snapshot saved = party;
            if (fdps_session_village_trade(disc, &party, 0, selection, sale, !sale, false, &price) != FDPS_VILLAGE_TRADE_READY ||
                price != prices[i] || SDL_memcmp(&party, &saved, sizeof(party)))
                return SDL_SetError("Village %s quote differs or changes state", names[i]);
            if (fdps_session_village_trade(disc, &party, 0, selection, sale, !sale, true, &price) != FDPS_VILLAGE_TRADE_READY)
                return false;
        }
        if (SDL_memcmp(party.roster, after, sizeof(after)) ||
            SDL_memcmp(party.header.funds_le, funds_after, sizeof(funds_after)))
            return SDL_SetError("Original village %s roster or balance differs from DOSBox", names[i]);
        printf("Original village %s: %zu roster bytes and balance %u exact\n",
               names[i], sizeof(after), (unsigned)fdps_session_village_funds(&party));
    }
    return true;
}

static bool match_player_spell(fdps_disc *disc, const char *file, const char *directory, bool field_capture) {
    fdps_session session = {.disc = disc};
    fdps_spell_parameters spells[FDPS_SAVE_SPELL_COUNT];
    fdps_saved_unit expected[FDPS_SAVE_ACTOR_CAPACITY];
    uint32_t args[4], seed, result_seed = 0, exp;
    uint8_t slot = 0;
    bool ok = fdps_session_begin_load(&session, file, 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
        fdps_resume_read_spell_parameters(disc, spells) &&
        (field_capture ? read_reward_sample(directory, "SPELL", "-ARGS", args, sizeof(args)) &&
                         read_reward_sample(directory, "SPELL-TARGET", "-SLOT", &slot, sizeof(slot)) :
                         read_reward_sample(directory, "SPELL-IMPACT-0", "-ARGS", args, 3 * sizeof(args[0]))) &&
        read_reward_sample(directory, "SPELL", "-SEED", &seed, sizeof(seed)) &&
        (field_capture || read_reward_sample(directory, "SPELL-IMPACT-0", "-SEED", &result_seed, sizeof(result_seed)));
    if (!ok) goto done;
    ok = false;
    const unsigned caster = SDL_Swap32LE(args[0]), target = field_capture ? slot : SDL_Swap32LE(args[1]);
    const unsigned id = SDL_Swap32LE(args[field_capture ? 1 : 2]);
    fdps_active_snapshot *battle = &session.active.snapshot;
    const unsigned count = battle->header.actor_count;
    if (caster >= count || target >= count || id >= SDL_arraysize(spells) || count > SDL_arraysize(expected)) {
        SDL_SetError("Invalid original player spell recording");
        goto done;
    }
    const fdps_saved_cell center = battle->actors[target].cell;
    if (!read_reward_sample(directory, "SPELL-ACTION", "-ACTORS", expected, count * sizeof(expected[0]))) goto done;
    unsigned amount;
    if (field_capture && id == 0) {
        /* 关闭演出的样本在命中前取种子，并在返回后记录完整行动者。 */
        const fdps_saved_unit *start = &battle->actors[caster], *end = &expected[caster];
        if (start->level != end->level || start->experience > end->experience) {
            SDL_SetError("Original animation-off sample requires a cast without a level-up");
            goto done;
        }
        amount = end->experience - start->experience;
    } else {
        if (!read_reward_sample(directory, "SPELL", "-EXPERIENCE", &exp, sizeof(exp))) goto done;
        amount = SDL_min(99u, SDL_Swap32LE(exp));
    }
    const fdps_active_snapshot saved = *battle;
    if (!fdps_session_begin_field_route(&session) || !fdps_session_begin_field_spell(&session, id, spells[id]))
        goto done;
    const uint32_t before_cancel = session.field_random_state;
    fdps_session_cancel_targets(&session);
    if (!fdps_session_can_commit_wait(&session) || session.field_random_state != before_cancel ||
        SDL_memcmp(&saved, battle, sizeof(saved))) {
        SDL_SetError("Canceling player spell targeting changed the battle state");
        goto done;
    }
    const fdps_saved_cell out_of_range = {UINT8_MAX, UINT8_MAX};
    if (id >= 14 && id <= 16) {
        /* 在实录目标之后加入一条损坏的记录，检查群体回复能在修正后整组重试。 */
        if (count >= FDPS_SAVE_ACTOR_CAPACITY) goto done;
        fdps_saved_unit *extra = &battle->actors[count];
        battle->header.actor_count++;
        *extra = battle->actors[target];
        uint16_t staged_mp;
        fdps_map_spell_result group[FDPS_SAVE_ACTOR_CAPACITY] = {{0}};
        if (!fdps_session_begin_field_spell(&session, id, spells[id]) ||
            !fdps_session_select_field_spell(&session, center) ||
            fdps_session_field_spell(&session)->count != 2 ||
            !fdps_session_charge_field_spell(&session, &staged_mp) || fdps_session_resolve_map_spell(&session, NULL))
            goto done;
        fdps_save_set_unit_hp(extra, 2);
        for (unsigned maximum = 0; maximum <= 1; ++maximum) {
            fdps_save_set_unit_max_hp(extra, (uint16_t)maximum);
            if (fdps_session_resolve_map_spell(&session, group) || group[0].kind != FDPS_MAP_SPELL_NONE ||
                session.field_random_state != before_cancel || fdps_session_field_spell_experience(&session) ||
                fdps_session_commit_field_spell(&session)) goto done;
        }
        *extra = battle->actors[target];
        if (!fdps_session_resolve_map_spell(&session, group) ||
            group[0].kind != FDPS_MAP_SPELL_HEAL || group[1].kind != FDPS_MAP_SPELL_HEAL) goto done;
        fdps_session_cancel_targets(&session);
        *battle = saved;
        session.field_random_state = before_cancel;
    }
    if (!fdps_session_begin_field_spell(&session, id, spells[id]) ||
        fdps_session_select_field_spell(&session, out_of_range) ||
        !fdps_session_select_field_spell(&session, center)) goto done;
    const fdps_field_spell_choice *choice = fdps_session_field_spell(&session);
    uint16_t mp, hp;
    bool hit;
    if (!choice || choice->count != 1 || choice->targets[0] != target) {
        SDL_SetError("Original player spell target count or order differs");
        goto done;
    }
    /* 原版样本在入场之后、命中抽签之前记录随机状态。 */
    session.field_random_state = SDL_Swap32LE(seed);
    const bool on_map = fdps_session_spell_on_map(&session);
    if (on_map != (field_capture && id != 0)) {
        SDL_SetError("Original player spell presentation differs");
        goto done;
    }
    fdps_map_spell_result results[FDPS_SAVE_ACTOR_CAPACITY];
    if (!fdps_session_charge_field_spell(&session, &mp) ||
        (on_map ? !fdps_session_resolve_map_spell(&session, results) :
                  !fdps_session_roll_field_spell_hit(&session, target, &hp, &hit))) goto done;
    if (mp != fdps_save_unit_mp(&expected[caster]) || (!on_map && hp != fdps_save_unit_hp(&expected[target])) ||
        (!field_capture && session.field_random_state != SDL_Swap32LE(result_seed)) ||
        fdps_session_field_spell_experience(&session) != amount) {
        SDL_SetError("Original player spell results differ (MP %u/%u, HP %u/%u, RNG %08" PRIx32 "/%08" PRIx32 ", XP %u/%u)",
                     (unsigned)mp, (unsigned)fdps_save_unit_mp(&expected[caster]), on_map ? 0u : (unsigned)hp,
                     (unsigned)fdps_save_unit_hp(&expected[target]), session.field_random_state, SDL_Swap32LE(result_seed),
                     (unsigned)fdps_session_field_spell_experience(&session), (unsigned)amount);
        goto done;
    }
    if (!fdps_session_commit_field_spell(&session)) goto done;
    uint8_t balance;
    if (amount) {
        if (!fdps_session_apply_field_growth(&session, caster, amount, &balance)) goto done;
        battle->actors[caster].experience = balance;
    }
    fdps_session_finish_field_attack(&session);
    if (SDL_memcmp(battle->actors, expected, count * sizeof(expected[0]))) {
        SDL_SetError("Original player spell actor records differ");
        goto done;
    }
    printf("Original player spell %u: MP=%u, target HP=%u, XP=%u and %zu actor bytes exact\n",
           id, (unsigned)mp, (unsigned)fdps_save_unit_hp(&battle->actors[target]), (unsigned)amount, count * sizeof(expected[0]));
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

static bool match_church(fdps_disc *disc, const char *directory) {
    fdps_active_snapshot party = {.header.roster_count = 2};
    fdps_saved_unit revived[2], promoted[2];
    if (!read_reward_sample(directory, "REVIVE-BEFORE", "-MEMBERS", party.roster, sizeof(revived)) ||
        !read_reward_sample(directory, "REVIVE-FUNDS", "-BEFORE", party.header.funds_le, sizeof(party.header.funds_le)) ||
        !read_reward_sample(directory, "REVIVE-AFTER", "-MEMBERS", revived, sizeof(revived)) ||
        !read_reward_sample(directory, "PROMOTION-DONE", "-MEMBERS", promoted, sizeof(promoted))) return false;
    const unsigned funds_before = fdps_session_village_funds(&party);
    uint32_t raw_funds_after;
    if (!read_reward_sample(directory, "REVIVE-FUNDS", "-AFTER", &raw_funds_after, sizeof(raw_funds_after))) return false;
    const unsigned cost = funds_before - SDL_Swap32LE(raw_funds_after);
    uint16_t costs[FDPS_SAVE_ROSTER_CAPACITY];
    if (!fdps_session_village_revive(&party, costs) || costs[0] || costs[1] != cost ||
        SDL_memcmp(party.roster, revived, sizeof(revived)) ||
        fdps_session_village_funds(&party) != (cost > funds_before ? 0 : funds_before - cost))
        return SDL_SetError("Original revival records or balance differ");
    fdps_saved_unit next;
    if (!fdps_resume_project_church_rank(disc, &party.roster[0], &next) ||
        SDL_memcmp(&next, &promoted[0], sizeof(next)) || SDL_memcmp(&party.roster[1], &promoted[1], sizeof(next)))
        return SDL_SetError("Original church promotion records differ");
    printf("Original revival and church: cost %u, class %u, icon %u, level %u, %zu roster bytes exact\n",
           cost, (unsigned)next.class_id, (unsigned)next.icon_id, (unsigned)next.level, sizeof(promoted));
    return true;
}

static bool match_stage26_result(fdps_disc *disc, const char *file) {
    fdps_session session = {.disc = disc};
    bool ok = false;
    fdps_active_snapshot *battle = &session.active.snapshot;
    if (!fdps_save_load_active(file, battle)) goto done;
    if (battle->header.stage != 26 || battle->header.actor_count <= 12 ||
        fdps_session_field_outcome(&session) != FDPS_FIELD_UNRESOLVED || !fdps_session_stage26_bad_ending(battle)) {
        SDL_SetError("Unexpected original stage-26 setup");
        goto done;
    }
    battle->actors[12].flags |= FDPS_SAVED_UNIT_ABSENT;
    if (fdps_session_field_outcome(&session) != FDPS_FIELD_WON) {
        SDL_SetError("Stage 26 must end when its guard falls");
        goto done;
    }
    battle->actors[0].flags |= FDPS_SAVED_UNIT_ABSENT;
    if (fdps_session_field_outcome(&session) != FDPS_FIELD_LEADER_FALLEN) {
        SDL_SetError("Stage 26 must prefer leader defeat");
        goto done;
    }
    battle->actors[0].flags &= (uint8_t)~FDPS_SAVED_UNIT_ABSENT;
    fdps_active_snapshot after;
    if (!fdps_session_prepare_victory(&session, &after) || SDL_memcmp(&after, battle, sizeof(after))) {
        SDL_SetError("WIN26 must not spend quest items before the bad ending");
        goto done;
    }
    battle->actors[0].items[0] = (fdps_saved_item){.id = 179};
    battle->actors[3].items[0] = (fdps_saved_item){.id = 220};
    const fdps_saved_unit before[2] = {battle->actors[0], battle->actors[3]};
    if (fdps_session_stage26_bad_ending(battle) || !fdps_session_prepare_victory(&session, &after) ||
        SDL_memcmp(after.actors[0].items, before[0].items + 1, sizeof(before[0].items) - sizeof(fdps_saved_item)) ||
        SDL_memcmp(after.actors[3].items, before[1].items + 1, sizeof(before[1].items) - sizeof(fdps_saved_item)) ||
        !(after.actors[0].items[7].flags & FDPS_SAVED_ITEM_EMPTY) ||
        !(after.actors[3].items[7].flags & FDPS_SAVED_ITEM_EMPTY)) {
        SDL_SetError("WINGA26 must remove the two quest items exactly once");
        goto done;
    }
    puts("Original stage 26: guard, leader priority, WIN26 without keys, WINGA26 consumes both keys");
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

int main(int argc, char **argv) {
    if (argc != 3 && (argc < 5 || argc > 8)) return 2;
    const bool turn_event = argc >= 7 && !SDL_strcmp(argv[3], "--turn-event");
    const bool ordered_turn_event = argc == 7 && !SDL_strcmp(argv[3], "--ordered-turn-event");
    const bool first_frames = argc >= 7 && !SDL_strcmp(argv[argc - 1], "--with-first-frames");
    const int arrival_args = argc - (int)first_frames;
    const bool arrival_hold = arrival_args == 7 && !SDL_strcmp(argv[6], "--with-hold");
    const bool final_arrival = (arrival_args == 6 || arrival_hold) && !SDL_strcmp(argv[3], "--final-arrival");
    if (first_frames && !final_arrival) return 2;
    if (argc == 8 && !final_arrival && (!turn_event || (SDL_strcmp(argv[6], "5") && SDL_strcmp(argv[6], "10")))) return 2;
    fdps_disc disc = {0};
    const bool final_field = argc == 6 && !SDL_strcmp(argv[3], "--final-field");
    const bool final_field_clock = argc == 6 && !SDL_strcmp(argv[3], "--final-field-clock");
    const bool final_target_clock = argc == 6 && !SDL_strcmp(argv[3], "--final-target-clock");
    const bool final_target_sequence = argc == 6 && !SDL_strcmp(argv[3], "--final-target-sequence");
    const bool resumed_field_clock = (argc == 6 || (argc == 7 && !SDL_strcmp(argv[6], "--with-disc-close"))) &&
                                     !SDL_strcmp(argv[3], "--round-ready-clock");
    const bool final_victory = argc == 6 && !SDL_strcmp(argv[3], "--final-victory-script");
    const bool final_dialogue = argc == 6 && !SDL_strcmp(argv[3], "--final-dialogue-transition");
    const bool final_raster = argc == 6 && !SDL_strcmp(argv[3], "--final-victory-raster");
    const bool ai_spell = argc == 7 && !SDL_strcmp(argv[3], "--ai-spell");
    const bool ai_attack = argc == 6 && !SDL_strcmp(argv[3], "--field-ai-attack");
    const bool ai_reward = argc == 6 && !SDL_strcmp(argv[3], "--field-ai-reward");
    const bool ai_round = argc == 6 && !SDL_strcmp(argv[3], "--field-ai-round");
    const bool ai_returns = argc == 6 && !SDL_strcmp(argv[3], "--field-ai-returns");
    const bool round_rest = argc == 6 && !SDL_strcmp(argv[3], "--field-round-rest");
    const bool spell_damage = argc == 6 && !SDL_strcmp(argv[3], "--field-spell-damage");
    const bool ally_spell_damage = argc == 6 && !SDL_strcmp(argv[3], "--field-ally-spell-damage");
    const bool march_open = argc == 6 && !SDL_strcmp(argv[3], "--march-open");
    const bool march_reply = argc == 6 && !SDL_strcmp(argv[3], "--march-reply");
    const bool reinforcement_arrival = argc == 7 && !SDL_strcmp(argv[3], "--reinforcement-arrival");
    const bool strategy_arrival = argc == 7 && !SDL_strcmp(argv[3], "--strategy-arrival");
    const bool map07_arrival = argc == 7 && !SDL_strcmp(argv[3], "--map07-arrival");
    const bool landing_event = argc == 7 && !SDL_strcmp(argv[3], "--landing-event");
    const bool stage26_result = argc == 5 && !SDL_strcmp(argv[3], "--stage26-result");
    const bool player_spell = argc == 6 && !SDL_strcmp(argv[3], "--player-spell");
    const bool expanded_spell = argc == 6 && !SDL_strcmp(argv[3], "--expanded-spell");
    const bool cd2 = final_field || final_field_clock || final_target_clock || final_target_sequence || resumed_field_clock ||
                     final_victory || final_dialogue || final_raster ||
                     spell_damage || ai_attack || ai_reward || ai_round || ai_returns || round_rest ||
                     march_open || march_reply || final_arrival || stage26_result || player_spell || expanded_spell ||
                     ((turn_event || ordered_turn_event || ai_spell || strategy_arrival || reinforcement_arrival || landing_event) &&
                      SDL_atoi(argv[6]) > 25);
    bool ok = fdps_disc_init(&disc, argv[1], cd2 ? NULL : argv[2], cd2 ? argv[2] : NULL) == 0;
    if (ok && stage26_result) ok = match_stage26_result(&disc, argv[4]);
    else if (ok && (player_spell || expanded_spell)) ok = match_player_spell(&disc, argv[4], argv[5], expanded_spell);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--church")) ok = match_church(&disc, argv[4]);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--village-trades")) ok = match_village_trades(&disc, argv[4]);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--village-services")) ok = match_village_services(&disc, argv[4]);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--first-victory-dialogue"))
        ok = match_first_victory_dialogue(&disc, argv[4], argv[5]);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--first-target-raster"))
        ok = match_first_target_raster(&disc, argv[4]);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--first-round-hud"))
        ok = match_first_round_hud(&disc, argv[4], argv[5]);
    else if (ok && final_field) ok = match_final_field(&disc, argv[4], argv[5]);
    else if (ok && final_target_clock) ok = match_final_target_clock(&disc, argv[4], argv[5]);
    else if (ok && final_target_sequence) ok = match_final_target_sequence(&disc, argv[4], argv[5]);
    else if (ok && (final_field_clock || resumed_field_clock))
        ok = match_field_clock(&disc, argv[4], argv[5], resumed_field_clock, argc == 7);
    else if (ok && (final_victory || final_dialogue || final_raster))
        ok = match_final_victory_script(&disc, argv[4], argv[5], final_dialogue ? argv[5] : NULL, final_raster);
    else if (ok && turn_event) ok = match_turn_event(&disc, argv[4], argv[5], argv[6], argc == 8 ? argv[7] : NULL);
    else if (ok && ordered_turn_event) ok = match_ordered_turn_event(&disc, argv[4], argv[5], (unsigned)SDL_atoi(argv[6]));
    else if (ok && ai_spell) ok = match_ai_spell(&disc, argv[4], argv[5]);
    else if (ok && march_open) ok = match_march_open(&disc, argv[4], argv[5]);
    else if (ok && march_reply) ok = match_march_reply(&disc, argv[4], argv[5]);
    else if (ok && final_arrival)
        ok = match_final_march_arrival(&disc, argv[4], argv[5], arrival_hold, first_frames);
    else if (ok && reinforcement_arrival) ok = match_reinforcement_march_arrival(&disc, argv[4], argv[5], SDL_atoi(argv[6]));
    else if (ok && strategy_arrival) ok = match_strategy_march_arrival(&disc, argv[4], argv[5], SDL_atoi(argv[6]));
    else if (ok && map07_arrival) ok = match_map07_arrival(&disc, argv[4], argv[5], (unsigned)SDL_atoi(argv[6]));
    else if (ok && landing_event) ok = match_landing_event(&disc, argv[4], argv[5], (unsigned)SDL_atoi(argv[6]));
    else if (ok && (ai_attack || ai_reward)) ok = match_field_ai_attack(&disc, argv[4], argv[5], "FIRST-DUEL", true, ai_reward);
    else if (ok && ai_returns) ok = match_field_ai_returns(&disc, argv[4], argv[5]);
    else if (ok && round_rest) ok = match_field_round_rest(&disc, argv[4], argv[5]);
    else if (ok && ai_round) {
        /* 本次关卡 27 实录有七场敌方攻防，第一场发生反击。 */
        for (unsigned i = 0; ok && i < 7; ++i) {
            char label[16];
            SDL_snprintf(label, sizeof(label), "ATTACK-%02u", i);
            ok = match_field_ai_attack(&disc, argv[4], argv[5], label, i == 0, false);
        }
    }
    else if (ok && (spell_damage || ally_spell_damage))
        ok = match_field_spell_damage(&disc, argv[4], argv[5], ally_spell_damage);
    else if (ok && argc == 7 && !SDL_strcmp(argv[3], "--first-attack")) {
        char *end;
        const unsigned long long state = SDL_strtoull(argv[6], &end, 10);
        ok = end != argv[6] && !*end && state <= UINT32_MAX && match_attack_records(&disc, argv[4], argv[5], (uint32_t)state);
    } else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--defeat-presentation"))
        ok = match_defeat_presentation(&disc, argv[4], argv[5]);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--defeat-prelude"))
        ok = match_defeat_prelude(&disc, argv[4], argv[5]);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--reward-presentation"))
        ok = match_reward_presentation(&disc, argv[4], argv[5]);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--loot-presentation"))
        ok = match_loot_presentation(&disc, argv[4], argv[5]);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--herb-presentation"))
        ok = match_herb_presentation(&disc, argv[4], argv[5]);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--ai-herb-presentation"))
        ok = match_ai_herb(&disc, argv[4], argv[5]);
    else if (ok) ok = run(&disc, argc >= 5 ? argv[3] : NULL, argc >= 5 ? argv[4] : NULL,
                          argc >= 6 ? argv[5] : NULL, argc == 7 ? argv[6] : NULL);
    if (!ok) fprintf(stderr, "%s\n", SDL_GetError());
    fdps_disc_close(&disc);
    return ok ? 0 : 1;
}
