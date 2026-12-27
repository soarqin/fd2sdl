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

static bool check_first_discard(fdps_session *session) {
    fdps_saved_unit *hero = &session->active.snapshot.actors[0];
    fdps_saved_unit expected = *hero;
    fdps_item_parameters rows[FDPS_SAVED_ITEM_SLOTS];
    if (fdps_session_discard_field_item(session, 0) || !fdps_session_begin_field_route(session) ||
        !fdps_session_discard_field_item(session, -1) || fdps_session_discard_field_item(session, FDPS_SAVED_ITEM_SLOTS) ||
        SDL_memcmp(hero, &expected, sizeof(expected)) || !fdps_resume_read_items(session->disc, hero, rows) ||
        !(hero->items[0].flags & FDPS_SAVED_ITEM_EQUIPPED) || !rows[0].attack)
        return SDL_SetError("Initial discard selection, cancellation or equipped weapon differs");
    fdps_combat_stats stats = fdps_save_unit_combat_stats(hero);
    stats.attack -= rows[0].attack;
    stats.defense -= rows[0].defense;
    stats.accuracy -= rows[0].accuracy;
    stats.evasion -= rows[0].evasion;
    fdps_save_set_unit_combat_stats(&expected, stats);
    SDL_memmove(expected.items, expected.items + 1, sizeof(expected.items) - sizeof(expected.items[0]));
    expected.items[FDPS_SAVED_ITEM_SLOTS - 1].flags = FDPS_SAVED_ITEM_EMPTY;
    if (!fdps_session_discard_field_item(session, 0) || SDL_memcmp(hero, &expected, sizeof(expected)) ||
        !fdps_session_can_commit_wait(session))
        return SDL_SetError("Discard did not compact the bag, remove weapon bonuses and retain the action");
    fdps_session_cancel_route(session);
    if (SDL_memcmp(hero, &expected, sizeof(expected))) return SDL_SetError("Movement cancellation restored the discarded item");
    if (!fdps_session_begin_field_route(session)) return false;
    for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS && !(hero->items[0].flags & FDPS_SAVED_ITEM_EMPTY); ++i)
        if (!fdps_session_discard_field_item(session, 0)) return false;
    if (!(hero->items[0].flags & FDPS_SAVED_ITEM_EMPTY) || fdps_session_discard_field_item(session, 0) ||
        !fdps_session_can_commit_wait(session)) return SDL_SetError("An empty bag still accepts discards or ended the action");
    puts("Field discard: cancellation retains the weapon, discarding it refreshes stats and preserves the action");
    return true;
}

/* sub_170C0 @0x172c2：小像离开后面板只留影子，翻页和关窗取这份面板。 */
static bool check_inspect_jump_page(fdps_opening_scene *scene, uint8_t icon, uint8_t *pixels) {
    uint8_t items[FDPS_INSPECT_PANE_WIDTH * FDPS_INSPECT_PANE_HEIGHT], pane[sizeof(items)];
    uint8_t shadow[24 * 24];
    fdps_opening_scene_copy_inspect_pane(scene, NULL, items);
    const fdps_inspect_portrait portrait = {.step = 16, .last_clock = 4};
    if (!fdps_opening_scene_draw_inventory(scene, icon, 5, 8, true, &portrait, pixels)) return false;
    fdps_opening_scene_copy_inspect_pane(scene, pixels, pane);
    if (!SDL_memcmp(items, pane, sizeof(items))) return SDL_SetError("Inspection portrait never reached the item list");
    fdps_opening_scene_copy_inspect_pane(scene, NULL, pane);
    if (SDL_memcmp(items, pane, sizeof(items))) return SDL_SetError("Inspection portrait leaked into page turn");
    for (unsigned y = 0; y < 24; ++y)
        SDL_memcpy(shadow + y * 24, pixels + (10+y) * VGA_STRIDE + 161, 24);
    if (!fdps_opening_scene_draw_inventory(scene, icon, 5, 8, false, NULL, pixels)) return false;
    for (unsigned y = 0; y < 24; ++y)
        if (SDL_memcmp(shadow + y * 24, pixels + (10+y) * VGA_STRIDE + 161, 24))
            return SDL_SetError("Closing inventory lost the retained shadow");
    return true;
}

/* sub_288F0 @0x28c86 先清除异常再绘制浮字。预览应与结算后的画面一致，
 * 并保留未选中单位的状态、目标的加成，以及当前会话的原始记录。 */
static bool check_cure_popup(fdps_session *session, fdps_opening_scene *scene) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    const fdps_field_spell_choice spell = {.id = 24, .count = 2, .targets = {0, 2}};
    fdps_field_view view = {.mode = FDPS_FIELD_PHASE, .camera_x = snapshot->header.camera.x * FDPS_TILE_PREVIEW_SIDE,
                            .camera_y = snapshot->header.camera.y * FDPS_TILE_PREVIEW_SIDE};
    const fdps_opening_frame_time time = {.actor_steps = 5};
    const fdps_saved_unit saved[3] = {snapshot->actors[0], snapshot->actors[1], snapshot->actors[2]};
    fdps_saved_unit *actors = snapshot->actors;
    actors[0].action_lock = 2;
    actors[0].attack_boost = 3;
    actors[1].poison_turns = 3;
    actors[2].bytes_27_36[0] = 3;
    const fdps_saved_unit before[3] = {actors[0], actors[1], actors[2]};
    static uint8_t original[VGA_W * VGA_H], preview[VGA_W * VGA_H], applied[VGA_W * VGA_H];
    bool ok = fdps_opening_scene_draw_field(scene, session, time, &view, original);
    view.cure_spell = &spell;
    ok = ok && fdps_opening_scene_draw_field(scene, session, time, &view, preview) &&
         !SDL_memcmp(before, actors, sizeof(before)) && SDL_memcmp(preview, original, sizeof(preview));
    view.cure_spell = NULL;
    actors[0].action_lock = actors[2].poison_turns = actors[2].bytes_27_36[0] = 0;
    ok = ok && fdps_opening_scene_draw_field(scene, session, time, &view, applied) &&
         !SDL_memcmp(preview, applied, sizeof(preview));
    SDL_memcpy(actors, saved, sizeof(saved));
    return ok || SDL_SetError("Status icons or actor state differ during group cure");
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
    if (!fdps_opening_scene_draw_inventory(scene, hero->icon_id, 4, 0, false, NULL, pixels) ||
        !fdps_opening_scene_draw_inventory(scene, hero->icon_id, 4, 0, true, NULL, pixels) ||
        !check_inspect_jump_page(scene, hero->icon_id, pixels)) return false;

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
    if (hero->cell.x != 15 || hero->cell.y != 14 || cursor.x != ally->cell.x || cursor.y != ally->cell.y ||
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
    if (fdps_session_apply_field_item_result(session, FDPS_FIELD_CURE_HP, &amount) || session->field_random_state != seed ||
        SDL_memcmp(hero, &before, sizeof(*hero))) return SDL_SetError("Cancelling the herb changed the field state");
    if (!fdps_session_begin_field_cure(session, 2) || !fdps_session_select_target(session, cell.x, cell.y) ||
        fdps_session_commit_field_cure(session) || !fdps_session_apply_field_item_result(session, FDPS_FIELD_CURE_HP, &amount) ||
        amount != 45 || fdps_save_unit_hp(hero) != max_hp || hero->items[2].id != 180 ||
        hero->flags != before.flags || fdps_session_can_save(session, 0) ||
        fdps_session_apply_field_item_result(session, FDPS_FIELD_CURE_HP, &amount) || session->field_random_state != next)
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
    if (!fdps_session_apply_field_item_result(session, FDPS_FIELD_CURE_HP, &amount) || amount != 46 ||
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
    fdps_save_clear_actions(&session->active.snapshot);
    if (!fdps_session_finish_field_status(session, 0) || !commit_first_round_moves(session, 0)) return false;
    ++snapshot->header.turn;
    fdps_save_clear_actions(&session->active.snapshot);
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
    const uint8_t battle_animations = snapshot->header.battle_animations;
    snapshot->header.battle_animations = 0;
    opponent->bytes_03_04[0] = 1;
    const fdps_saved_unit before_ally = *ally, before_opponent = *opponent;
    opponent->flags |= FDPS_SAVED_UNIT_ABSENT;
    if (fdps_session_commit_field_attack(session, &timing, &exchange, &elapsed) ||
        session->field_random_state != seed || SDL_memcmp(ally, &before_ally, sizeof(*ally)))
        return SDL_SetError("A vanished computer target consumed the route or random state");
    *opponent = before_opponent;
    bool counter_available;
    if (!fdps_session_field_counter_available(session, &counter_available) || !counter_available ||
        !fdps_session_commit_field_attack(session, NULL, &exchange, &elapsed))
        return SDL_SetError("The adjacent opponent should be eligible to counter before the lethal strike");
    snapshot->header.battle_animations = battle_animations;
    if (ally->flags != before_ally.flags || ally->cell.x != 16 || ally->cell.y != 14 ||
        ally->bytes_03_04[0] != 0 || fdps_save_unit_hp(ally) != 4 || exchange.experience ||
        opponent->flags != 0 || opponent->bytes_03_04[0] != 2 || fdps_save_unit_hp(opponent) ||
        exchange.strikes != 1 || exchange.hits[0][0].damage != 723 || exchange.counter || elapsed)
        return SDL_SetError("Computer ally attack differs from the original first-round result");
    unsigned fallen[FDPS_SAVE_ACTOR_CAPACITY];
    if (fdps_session_field_fallen(session, fallen) != 1 || fallen[0] != 3)
        return SDL_SetError("The ally attack must leave its target on the map for the collapse");
    fdps_session_remove_field_fallen(session, fallen, 1);
    if (!finish_field_encounter(session, &exchange) || ally->flags != FDPS_SAVED_UNIT_ACTED)
        return SDL_SetError("The ally is marked after the collapse even when there is no experience");
    fdps_save_clear_actions(&session->active.snapshot);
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
    player->action_lock = 1;
    if (!fdps_session_field_counter_available(session, &counter_available) || counter_available)
        return SDL_SetError("An action-locked defender should not load a counterattack");
    player->action_lock = before_player.action_lock;
    if (!fdps_session_field_counter_available(session, &counter_available) || !counter_available ||
        session->field_random_state != first_roll)
        return SDL_SetError("Preparing an available counterattack must preserve the RNG");
    /* sub_1C520 @0x1c520 的简短战斗用有符号属性，并在演出间隔按阶段取随机数。 */
    fdps_combat_stats short_offense = fdps_save_unit_combat_stats(enemy), short_defense = fdps_save_unit_combat_stats(player);
    short_offense.attack = 80;
    short_offense.accuracy = 200;
    short_defense.defense = -1;
    fdps_save_set_unit_combat_stats(enemy, short_offense);
    fdps_save_set_unit_combat_stats(player, short_defense);
    bool inflicted, critical;
    if (!fdps_session_begin_field_attack(session) || !fdps_session_prepare_short_strike(session, FDPS_FIELD_STRIKE) ||
        fdps_session_roll_field_attack(session, FDPS_FIELD_STRIKE, &hit) ||
        session->field_random_state != UINT32_C(808381751) ||
        !fdps_session_short_weapon_status(session, FDPS_FIELD_STRIKE, &inflicted) ||
        !fdps_session_short_aim(session, FDPS_FIELD_STRIKE, &critical) ||
        !fdps_session_roll_field_attack(session, FDPS_FIELD_STRIKE, &hit) || hit.missed || hit.damage < 50 ||
        fdps_save_unit_hp(player) != fdps_save_unit_hp(&before_player) ||
        fdps_save_unit_hp(enemy) != fdps_save_unit_hp(&before_enemy))
        return SDL_SetError("Short attack must resolve signed damage in presentation order and defer HP changes");
    fdps_session_cancel_route(session);
    *player = before_player;
    *enemy = before_enemy;
    session->field_random_state = first_roll;
    if (!fdps_session_begin_field_ai(session, 5, false, NULL)) return false;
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

/* 0x210be、0x210c8 在第 8 关部署前连续招募；0x214a3 在第 23 关部署后招募。 */
static bool check_chapter_deployment_order(const fdps_disc *disc, const fdps_active_snapshot *party) {
    if (party->header.roster_count != 1) return SDL_SetError("Expected the first victory party");
    fdps_opening *chapter = fdps_opening_begin_chapter(disc, party, 8);
    if (!chapter) return false;
    const fdps_active_snapshot *battle = &fdps_opening_current(chapter).scene->snapshot;
    bool ok = battle->header.roster_count == 3 && battle->roster[1].character_id == 8 &&
              battle->roster[2].character_id == 9 && battle->actors[1].character_id == 8 &&
              battle->actors[2].character_id == 9 && !(battle->actors[2].flags & FDPS_SAVED_UNIT_ABSENT);
    fdps_opening_close(chapter);
    if (!ok) return SDL_SetError("Chapter 8 must deploy both recruits");
    chapter = fdps_opening_begin_chapter(disc, party, 23);
    if (!chapter) return false;
    battle = &fdps_opening_current(chapter).scene->snapshot;
    ok = battle->header.roster_count == 2 && battle->roster[1].character_id == 10 &&
         (battle->actors[1].flags & FDPS_SAVED_UNIT_ABSENT);
    fdps_opening_close(chapter);
    if (!ok) return SDL_SetError("Chapter 23 must add character 10 after map deployment");
    fdps_active_snapshot full = *party;
    full.header.roster_count = FDPS_SAVE_ROSTER_CAPACITY;
    chapter = fdps_opening_begin_chapter(disc, &full, 1);
    if (chapter) {
        fdps_opening_close(chapter);
        return SDL_SetError("Chapter recruitment overflowed a full roster");
    }
    return SDL_strstr(SDL_GetError(), "Cannot recruit character 6") != NULL;
}

static bool check_victory_story(fdps_session *session, fdps_opening_scene *scene) {
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i)
        if (snapshot->actors[i].side == 0) fdps_save_set_unit_hp(&snapshot->actors[i], 0);
    fdps_active_snapshot victory;
    if (fdps_session_field_outcome(session) != FDPS_FIELD_UNRESOLVED || fdps_session_prepare_victory(session, &victory, NULL))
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
    if (fdps_session_field_outcome(session) != FDPS_FIELD_WON || !fdps_session_prepare_victory(session, &victory, NULL))
        return SDL_SetError("Last enemy removal must begin first victory");
    const fdps_saved_unit *member = &victory.roster[0];
    if (!(member->learned_spells[0] & 1) || member->attack_boost || member->flags || member->experience != 75 ||
        fdps_save_unit_hp(member) != fdps_save_unit_max_hp(member) ||
        fdps_save_unit_mp(member) != fdps_save_unit_max_mp(member) || fdps_save_unit_hp(hero) != 1 ||
        hero->attack_boost != 5 || hero->learned_spells[0] == member->learned_spells[0])
        return SDL_SetError("Victory roster must learn the spell and recover without modifying the battle");

    fdps_opening *story = fdps_opening_begin_victory(session->disc, &victory, 192, 240, false);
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
    fdps_opening *second = ok ? fdps_opening_begin_chapter(session->disc, party, 1) : NULL;
    if (ok) {
        const fdps_resume_state *state = second ? fdps_opening_current(second).scene : NULL;
        if (!state || state->snapshot.header.stage != 1 ||
            state->snapshot.header.roster_count != party->header.roster_count + 1 ||
            state->snapshot.roster[party->header.roster_count].character_id != 6 ||
            state->snapshot.actors[1].character_id != 6 || state->snapshot.actors[1].cell.x != 14 ||
            state->snapshot.actors[1].cell.y != 10 || (state->snapshot.actors[1].flags & FDPS_SAVED_UNIT_ABSENT) ||
            SDL_memcmp(&state->snapshot.roster[0], member, sizeof(*member)))
            ok = SDL_SetError("The second chapter must keep the restored leader and deploy recruit 6 at (14,10)");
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
    if (ok) ok = check_chapter_deployment_order(session->disc, party);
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
         check_first_discard(&session) &&
         fdps_session_begin_active(&session, snapshot) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
         check_cure_popup(&session, scene) && check_first_cure(&session, scene) &&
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

static bool match_field_item_result(fdps_disc *disc, const char *save, const char *directory, bool boosts) {
    typedef struct { const char *name; unsigned caster, slot, target, id, amount; fdps_field_cure_kind kind; } item_case;
    static const item_case mp_items[] = {
        {"MP183", 1, 3, 0, 183, 36, FDPS_FIELD_CURE_MP}, {"MP184", 3, 2, 3, 184, 91, FDPS_FIELD_CURE_MP},
        {"MP185", 5, 0, 10, 185, 0, FDPS_FIELD_CURE_MP}
    }, stat_items[] = {
        {"ITEM214", 0, 2, 0, 214, 15, FDPS_FIELD_BOOST_MAX_HP}, {"ITEM215", 1, 0, 0, 215, 15, FDPS_FIELD_BOOST_MAX_MP},
        {"ITEM216", 2, 1, 0, 216, 7, FDPS_FIELD_BOOST_ATTACK}, {"ITEM217", 3, 0, 0, 217, 7, FDPS_FIELD_BOOST_DEFENSE},
        {"ITEM218", 5, 0, 0, 218, 7, FDPS_FIELD_BOOST_ACCURACY}, {"ITEM221", 10, 0, 10, 221, 1, FDPS_FIELD_BOOST_MOVEMENT}
    };
    const item_case *cases = boosts ? stat_items : mp_items;
    const unsigned count = boosts ? SDL_arraysize(stat_items) : SDL_arraysize(mp_items);
    const uint32_t seed = UINT32_C(3810069260), next = UINT32_C(3931081813);
    fdps_session session = {.disc = disc};
    fdps_saved_unit expected[52], before[52];
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    if (snapshot->header.stage != 27 || snapshot->header.actor_count != 52 || snapshot->header.turn != 3) goto done;
    for (unsigned i = 0; i < count; ++i) {
        const fdps_saved_cell cursor = fdps_session_cursor(&session);
        const fdps_saved_cell caster = snapshot->actors[cases[i].caster].cell, aim = snapshot->actors[cases[i].target].cell;
        fdps_field_cure cure;
        unsigned amount = ~0u;
        SDL_memcpy(before, snapshot->actors, sizeof(before));
        if (!fdps_session_move_cursor(&session, caster.x - cursor.x, caster.y - cursor.y) ||
            !fdps_session_begin_field_route(&session) || !fdps_session_begin_field_cure(&session, cases[i].slot) ||
            !fdps_session_select_target(&session, aim.x, aim.y)) goto done;
        session.field_random_state = seed;
        fdps_session_cancel_targets(&session);
        if (fdps_session_apply_field_item_result(&session, cases[i].kind, &amount) || session.field_random_state != seed ||
            SDL_memcmp(before, snapshot->actors, sizeof(before)) || !fdps_session_begin_field_cure(&session, cases[i].slot) ||
            !fdps_session_select_target(&session, aim.x, aim.y) || !fdps_session_field_cure(&session, &cure) ||
            cure.id != cases[i].id || cure.target != cases[i].target || cure.kind != cases[i].kind ||
            cure.missed != (cases[i].amount == 0) || fdps_session_commit_field_cure(&session) ||
            fdps_session_apply_field_item_result(&session, FDPS_FIELD_CURE_HP, &amount) ||
            !fdps_session_apply_field_item_result(&session, cure.kind, &amount) || amount != cases[i].amount ||
            session.field_random_state != (boosts || cure.missed ? seed : next) ||
            fdps_session_apply_field_item_result(&session, cure.kind, &amount) || fdps_session_can_save(&session, 0)) {
            SDL_SetError("Field item %u: cancellation, result or random draw differs from the original", cases[i].id);
            goto done;
        }
        if (!read_reward_sample(directory, cases[i].name, "-ACTORS", expected, sizeof(expected))) goto done;
        expected[cases[i].caster].flags = before[cases[i].caster].flags;
        fdps_session_cancel_targets(&session);
        fdps_session_cancel_route(&session);
        if (SDL_memcmp(expected, snapshot->actors, sizeof(expected)) ||
            fdps_session_select_target(&session, aim.x, aim.y) || !fdps_session_commit_field_cure(&session)) {
            SDL_SetError("Field item %u: the floating result must consume one item before marking the action", cases[i].id);
            goto done;
        }
        expected[cases[i].caster].flags |= FDPS_SAVED_UNIT_ACTED;
        if (snapshot->header.cursor.x != aim.x || snapshot->header.cursor.y != aim.y ||
            SDL_memcmp(expected, snapshot->actors, sizeof(expected))) {
            SDL_SetError("Field item %u: action and inventory differ from DOSBox-X", cases[i].id);
            goto done;
        }
    }
    printf("%u %s items match %u DOSBox-X actor tables of %zu bytes; cancellation preserves inventory and RNG\n",
           count, boosts ? "permanent stat" : "MP", count, sizeof(expected));
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

static bool match_field_item_targeting(fdps_disc *disc, const char *save, const char *directory) {
    static const struct { const char *name; unsigned actor, slot, id; fdps_saved_cell center; bool acted; } cases[] = {
        {"ITEM67", 0, 2, 67, {12, 18}, false}, {"ITEM204", 0, 1, 204, {11, 17}, true},
        {"ITEM208", 1, 0, 208, {12, 16}, true}, {"ITEM213", 2, 2, 213, {10, 17}, true},
        {"ITEM14", 6, 0, 14, {10, 17}, true}
    };
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit expected[52], before[52];
    const char *phase = "load";
    unsigned id = 0;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        snapshot->header.stage != 27 || snapshot->header.turn != 3 || snapshot->header.actor_count != 52) goto done;
    for (unsigned i = 0; i < SDL_arraysize(cases); ++i) {
        const fdps_saved_cell cursor = fdps_session_cursor(&session);
        const fdps_saved_unit *unit = &snapshot->actors[cases[i].actor];
        const fdps_saved_cell caster = unit->cell;
        id = cases[i].id;
        phase = "select";
        SDL_memcpy(before, snapshot->actors, sizeof(before));
        if (unit->items[cases[i].slot].id != cases[i].id ||
            !fdps_session_move_cursor(&session, caster.x - cursor.x, caster.y - cursor.y) ||
            !fdps_session_begin_field_route(&session) || !fdps_session_begin_field_cure(&session, cases[i].slot)) goto done;
        const uint32_t rng = session.field_random_state;
        phase = "reject";
        if (!fdps_session_attack_reachable(&session, caster.x, caster.y) || fdps_session_can_commit_wait(&session) ||
            fdps_session_commit_field_cure(&session) ||
            fdps_session_use_field_item_without_effect(&session, (fdps_saved_cell){0, 0}) ||
            fdps_session_use_field_item_without_effect(&session, caster) ||
            SDL_memcmp(snapshot->actors, before, sizeof(before))) goto done;
        fdps_session_cancel_targets(&session);
        phase = "confirm";
        if (!fdps_session_begin_field_cure(&session, cases[i].slot) ||
            fdps_session_use_field_item_without_effect(&session, cases[i].center) != cases[i].acted) goto done;
        if (!cases[i].acted) {
            fdps_session_cancel_targets(&session);
            fdps_session_cancel_route(&session);
        }
        phase = "result";
        if (session.route || session.field_random_state != rng ||
            fdps_session_use_field_item_without_effect(&session, cases[i].center) ||
            snapshot->header.cursor.x != cases[i].center.x || snapshot->header.cursor.y != cases[i].center.y ||
            !read_reward_sample(directory, cases[i].name, "-ACTORS", expected, sizeof(expected)) ||
            SDL_memcmp(expected, snapshot->actors, sizeof(expected))) goto done;
    }
    puts("5 item selections match 5 original 4160-byte actor tables; invalid targets and cancellation preserve the action");
    ok = true;
done:
    if (!ok) fprintf(stderr, "Field item %u failed during %s: %s\n", id, phase, SDL_GetError());
    fdps_session_close(&session);
    return ok;
}

static bool match_special_item_aim(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit expected[52], before[52];
    fdps_field_cure action;
    fdps_field_effect_step step;
    const fdps_saved_cell empty = {12,16};
    const char *phase = "load";
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        snapshot->header.stage != 27 || snapshot->header.turn != 3 || snapshot->header.actor_count != 52) goto done;
    const fdps_saved_cell start = fdps_session_cursor(&session), priest = snapshot->actors[1].cell;
    phase = "inspect item 34";
    if (snapshot->actors[1].items[0].id != 34 ||
        !fdps_session_move_cursor(&session, priest.x - start.x, priest.y - start.y) ||
        !fdps_session_begin_field_route(&session) || !fdps_session_begin_field_cure(&session, 0)) goto done;
    phase = "reject confirmation on item 34";
    uint32_t rng = session.field_random_state;
    if (fdps_session_target_count(&session) || !fdps_session_attack_reachable(&session, priest.x, priest.y) ||
        !fdps_session_attack_reachable(&session, 14, 17) ||
        fdps_session_select_field_item(&session, priest) ||
        fdps_session_select_field_item(&session, (fdps_saved_cell){14,17}) ||
        fdps_session_can_commit_wait(&session) || fdps_session_next_field_effect(&session, &step)) goto done;
    fdps_session_cancel_targets(&session);
    fdps_session_cancel_route(&session);
    phase = "compare item 34 actors";
    if (session.route || session.field_random_state != rng ||
        !read_reward_sample(directory, "ITEM34", "-ACTORS", expected, sizeof(expected)) ||
        SDL_memcmp(expected, snapshot->actors, sizeof(expected))) goto done;
    const fdps_saved_cell caster = snapshot->actors[0].cell;
    phase = "aim item 12";
    SDL_memcpy(before, snapshot->actors, sizeof(before));
    if (snapshot->actors[0].items[2].id != 12 ||
        !fdps_session_move_cursor(&session, caster.x - priest.x, caster.y - priest.y) ||
        !fdps_session_begin_field_route(&session) || !fdps_session_begin_field_cure(&session, 2) ||
        fdps_session_target_count(&session) || fdps_session_select_field_item(&session, (fdps_saved_cell){0,0}) ||
        fdps_session_next_field_effect(&session, &step)) goto done;
    fdps_session_cancel_targets(&session);
    if (!fdps_session_begin_field_cure(&session, 2) || !fdps_session_select_field_item(&session, empty)) goto done;
    rng = session.field_random_state;
    fdps_session_abort_item_presentation(&session);
    if (fdps_session_next_field_effect(&session, &step) || !fdps_session_select_field_item(&session, empty) ||
        !fdps_session_field_cure(&session, &action) || action.id != 12 || action.count ||
        action.cell.x != empty.x || action.cell.y != empty.y || fdps_session_commit_field_cure(&session) ||
        !fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_QUAKE_SOUND ||
        session.field_random_state != rng) goto done;
    phase = "shake and restore";
    for (unsigned i = 0; i < 25; ++i) {
        const int dx = (int)(fdps_field_random(&rng) % 4) - 2, dy = (int)(fdps_field_random(&rng) % 4) - 2;
        if (!fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_QUAKE_DRAW ||
            step.dx != dx || step.dy != dy || session.field_random_state != rng) goto done;
        fdps_session_abort_item_presentation(&session);
        fdps_session_cancel_targets(&session);
        fdps_session_cancel_route(&session);
        if (fdps_session_select_field_item(&session, caster) || fdps_session_can_commit_wait(&session) ||
            SDL_memcmp(snapshot->actors, before, sizeof(before))) goto done;
    }
    if (!fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_QUAKE_RESTORE ||
        !session.route || SDL_memcmp(snapshot->actors, before, sizeof(before)) ||
        !fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_FIELD_EFFECT_END ||
        fdps_session_next_field_effect(&session, &step) || session.route || session.field_random_state != rng ||
        snapshot->header.cursor.x != empty.x || snapshot->header.cursor.y != empty.y ||
        !read_reward_sample(directory, "ITEM12", "-ACTORS", expected, sizeof(expected)) ||
        SDL_memcmp(expected, snapshot->actors, sizeof(expected))) goto done;
    puts("Items 34/12 match 2 original 4160-byte actor tables; 25 camera draws, restoration and retained slots verified");
    ok = true;
done:
    if (!ok) fprintf(stderr, "Special field item failed during %s: %s\n", phase, SDL_GetError());
    fdps_session_close(&session);
    return ok;
}

static bool match_story_items(fdps_disc *disc, const char *save, const char *directory, char group) {
    static const struct { char group; unsigned item, caster, slot, fragment, portrait; } cases[] = {
        {'a',164,0,2,541,15}, {'a',173,1,0,541,21}, {'a',187,2,2,541,4},
        {'a',164,7,2,542,9}, {'a',187,6,4,545,8},
        {'b',173,7,2,543,9}, {'b',187,6,4,544,8}, {'c',187,6,4,545,8}
    };
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit before[52], expected[52];
    bool ok = false;
    unsigned count = 0, item = 0;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        snapshot->header.stage != 27 || snapshot->header.turn != 3 || snapshot->header.actor_count != 52) goto done;
    for (unsigned i = 0; i < SDL_arraysize(cases); ++i) {
        if (cases[i].group != group) continue;
        const unsigned caster = cases[i].caster;
        const fdps_saved_cell cell = snapshot->actors[caster].cell, cursor = fdps_session_cursor(&session);
        item = cases[i].item;
        char name[32];
        SDL_snprintf(name, sizeof(name), "item%u-%u", item, cases[i].fragment);
        if (!read_reward_sample(directory, name, "-ACTORS", expected, sizeof(expected)) ||
            !fdps_session_move_cursor(&session, cell.x - cursor.x, cell.y - cursor.y) ||
            !fdps_session_begin_field_route(&session)) goto done;
        SDL_memcpy(before, snapshot->actors, sizeof(before));
        const uint32_t rng = session.field_random_state;
        if (!fdps_session_begin_field_cure(&session, cases[i].slot) ||
            fdps_session_select_field_item(&session, (fdps_saved_cell){0, 0})) goto done;
        fdps_session_cancel_targets(&session);
        unsigned fragment;
        uint8_t portrait;
        if (fdps_session_begin_story_item(&session, &fragment, &portrait) ||
            !fdps_session_begin_field_cure(&session, cases[i].slot) || !fdps_session_select_field_item(&session, cell) ||
            !fdps_session_begin_story_item(&session, &fragment, &portrait)) goto done;
        fdps_session_abort_item_presentation(&session);
        if (!fdps_session_select_field_item(&session, cell) ||
            !fdps_session_begin_story_item(&session, &fragment, &portrait) ||
            fragment != cases[i].fragment || portrait != cases[i].portrait ||
            fdps_session_begin_story_item(&session, &fragment, &portrait) || fdps_session_commit_field_cure(&session) ||
            SDL_memcmp(before, snapshot->actors, sizeof(before))) goto done;
        expected[caster].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
        if (!fdps_session_apply_story_item(&session) || fdps_session_apply_story_item(&session) ||
            SDL_memcmp(expected, snapshot->actors, sizeof(expected)) || !fdps_session_commit_field_cure(&session)) goto done;
        expected[caster].flags |= FDPS_SAVED_UNIT_ACTED;
        if (SDL_memcmp(expected, snapshot->actors, sizeof(expected)) || session.route || session.field_random_state != rng ||
            snapshot->header.cursor.x != cell.x || snapshot->header.cursor.y != cell.y) goto done;
        ++count;
    }
    ok = count > 0;
    if (ok) printf("%u conditional item branches match the original dialogue and all 4160 actor bytes\n", count);
done:
    if (!ok) SDL_SetError("Original conditional item %u differs in group %c", item, group);
    fdps_session_close(&session);
    return ok;
}

static bool match_reusable_hp(fdps_disc *disc, const char *save, const char *directory) {
    static const struct {
        unsigned id, caster, slot, power;
        fdps_saved_cell center;
        uint8_t count, targets[12];
    } cases[] = {
        {28, 1, 2, 400, {13,17}, 1, {8}},
        {36, 2, 0, 200, {11,17}, 6, {0,1,2,4,6,8}},
        {40, 10, 7, 200, {14,17}, 4, {1,5,8,10}},
        {51, 0, 1, 80, {13,18}, 1, {5}},
        {52, 3, 0, 120, {12,19}, 5, {0,3,4,7,9}},
        {74, 9, 1, 200, {11,19}, 8, {0,2,3,4,6,7,9,11}},
        {168, 4, 1, 120, {12,18}, 11, {0,1,2,3,4,5,6,7,8,9,10}}
    };
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit before[52], expected[52];
    unsigned id = 0, rolls = 0, amounts[FDPS_SAVE_ACTOR_CAPACITY];
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        snapshot->header.stage != 27 || snapshot->header.turn != 3 || snapshot->header.actor_count != 52) goto done;
    for (unsigned i = 0; i < SDL_arraysize(cases); ++i) {
        const fdps_saved_cell cursor = fdps_session_cursor(&session), center = cases[i].center;
        const unsigned caster = cases[i].caster;
        const fdps_saved_cell start = snapshot->actors[caster].cell;
        id = cases[i].id;
        char name[16];
        SDL_snprintf(name, sizeof(name), "ITEM%u", id);
        if (!read_reward_sample(directory, name, "-ACTORS", expected, sizeof(expected)) ||
            !fdps_session_move_cursor(&session, start.x-cursor.x, start.y-cursor.y) ||
            !fdps_session_begin_field_route(&session)) goto done;
        SDL_memcpy(before, snapshot->actors, sizeof(before));
        uint32_t rng = session.field_random_state;
        fdps_field_cure choice;
        if (!fdps_session_begin_field_cure(&session, cases[i].slot) ||
            fdps_session_select_field_item(&session, (fdps_saved_cell){0,0}) ||
            !fdps_session_select_field_item(&session, center) || fdps_session_commit_field_cure(&session)) goto done;
        fdps_session_cancel_targets(&session);
        if (SDL_memcmp(snapshot->actors, before, sizeof(before)) || session.field_random_state != rng ||
            !fdps_session_begin_field_cure(&session, cases[i].slot) || !fdps_session_select_field_item(&session, center) ||
            !fdps_session_field_cure(&session, &choice) || choice.id != id || choice.count != cases[i].count ||
            SDL_memcmp(choice.targets, cases[i].targets, choice.count) || !fdps_session_apply_reusable_hp(&session, amounts) ||
            fdps_session_apply_reusable_hp(&session, amounts)) goto done;
        for (unsigned j = 0; j < choice.count; ++j) {
            const unsigned roll = fdps_field_random(&rng) % 100, power = cases[i].power;
            if (amounts[j] != 9*power/10 + power*roll/1000) goto done;
            ++rolls;
        }
        expected[caster].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
        if (SDL_memcmp(expected, snapshot->actors, sizeof(expected)) || rng != session.field_random_state) goto done;
        fdps_session_cancel_targets(&session);
        if (!fdps_session_commit_field_cure(&session) || fdps_session_commit_field_cure(&session)) goto done;
        expected[caster].flags |= FDPS_SAVED_UNIT_ACTED;
        if (SDL_memcmp(expected, snapshot->actors, sizeof(expected)) ||
            snapshot->header.cursor.x != center.x || snapshot->header.cursor.y != center.y) goto done;
    }
    printf("7 reusable items match all 7 DOSBox-X actor tables and %u ordered HP rolls\n", rolls);
    ok = true;
done:
    if (!ok) fprintf(stderr, "Reusable HP item %u: %s\n", id, SDL_GetError());
    fdps_session_close(&session);
    return ok;
}

static bool match_field_damage(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit before[52], expected[52];
    unsigned cases, id = 0, rolls = 0, kills = 0;
    bool ok = false;
    if (scanf("%u", &cases) != 1 || !cases || cases > 6 || !fdps_session_begin_load(&session, save, 0) ||
        fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK || snapshot->header.stage != 27 ||
        snapshot->header.turn != 3 || snapshot->header.actor_count != 52) goto done;
    for (unsigned i = 0; i < cases; ++i) {
        unsigned caster, slot, x, y, kind, count;
        int saf;
        uint32_t seed;
        if (scanf("%u%u%u%u%u%u%d%" SCNu32 "%u", &id, &caster, &slot, &x, &y, &kind, &saf, &seed, &count) != 9 ||
            caster >= 52 || slot >= 8 || x > 255 || y > 255 || !count || count > 52) goto done;
        fdps_saved_cell center = {(uint8_t)x, (uint8_t)y}, cursor = fdps_session_cursor(&session);
        const fdps_saved_cell start = snapshot->actors[caster].cell;
        char name[16];
        SDL_snprintf(name, sizeof(name), "ITEM%u", id);
        if (!read_reward_sample(directory, name, "-ACTORS", expected, sizeof(expected)) ||
            !fdps_session_move_cursor(&session, start.x-cursor.x, start.y-cursor.y) ||
            !fdps_session_begin_field_route(&session)) goto done;
        SDL_memcpy(before, snapshot->actors, sizeof(before));
        fdps_field_cure action;
        unsigned resource, amounts[FDPS_SAVE_ACTOR_CAPACITY], fallen[FDPS_SAVE_ACTOR_CAPACITY];
        fdps_field_effect_step step;
        if (!fdps_session_begin_field_cure(&session, slot) || fdps_session_select_field_item(&session, (fdps_saved_cell){0,0})) goto done;
        if (kind == FDPS_FIELD_RAY_DAMAGE || id == 190) {
            fdps_saved_cell empty = start;
            for (unsigned k = 1; k <= 6; ++k) {
                empty.x = start.x + k;
                if (fdps_session_attack_reachable(&session, empty.x, empty.y) && !fdps_session_target_cell(&session, empty.x, empty.y)) break;
            }
            if (!fdps_session_attack_reachable(&session, empty.x, empty.y) || fdps_session_select_field_item(&session, empty) ||
                fdps_session_attack_reachable(&session, start.x + 1, start.y + 1)) goto done;
        }
        if (!fdps_session_select_field_item(&session, center) ||
            (saf >= 0 && (!fdps_session_begin_damage_item(&session, &resource) || resource != (unsigned)saf)) ||
            (kind == FDPS_FIELD_DAMAGE_QUAKE && (!fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_QUAKE_SOUND)) ||
            fdps_session_commit_field_cure(&session) || fdps_session_settle_damage_item(&session)) goto done;
        fdps_session_abort_item_presentation(&session);
        fdps_session_cancel_targets(&session);
        if (SDL_memcmp(before, snapshot->actors, sizeof(before)) || !fdps_session_begin_field_cure(&session, slot) ||
            !fdps_session_select_field_item(&session, center) || !fdps_session_field_cure(&session, &action) ||
            action.id != id || action.kind != kind || action.count != count ||
            (saf >= 0 && (!fdps_session_begin_damage_item(&session, &resource) || resource != (unsigned)saf)) ||
            fdps_session_begin_damage_item(&session, &resource)) goto done;
        if (kind == FDPS_FIELD_DAMAGE_QUAKE) {
            if (!fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_QUAKE_SOUND) goto done;
            uint32_t quake_seed = session.field_random_state;
            for (unsigned frame = 0; frame < 25; ++frame) {
                const int dx = (int)(fdps_field_random(&quake_seed) % 4) - 2;
                const int dy = (int)(fdps_field_random(&quake_seed) % 4) - 2;
                if (fdps_session_apply_damage_item(&session, amounts) || !fdps_session_next_field_effect(&session, &step) ||
                    step.phase != FDPS_QUAKE_DRAW || step.dx != dx || step.dy != dy) goto done;
                fdps_session_abort_item_presentation(&session);
            }
            if (fdps_session_apply_damage_item(&session, amounts) || !fdps_session_next_field_effect(&session, &step) ||
                step.phase != FDPS_QUAKE_RESTORE || session.field_random_state != quake_seed ||
                SDL_memcmp(before, snapshot->actors, sizeof(before))) goto done;
        }
        session.field_random_state = seed;
        if (!fdps_session_apply_damage_item(&session, amounts) || fdps_session_apply_damage_item(&session, amounts)) goto done;
        for (unsigned j = 0; j < count; ++j) {
            unsigned target, amount;
            if (scanf("%u%u", &target, &amount) != 2 || target >= 52 || action.targets[j] != target || amounts[j] != amount ||
                fdps_save_unit_hp(&snapshot->actors[target]) != fdps_save_unit_hp(&expected[target])) goto done;
            (void)fdps_field_random(&seed);
            ++rolls;
        }
        if (session.field_random_state != seed || SDL_memcmp(before[caster].items, snapshot->actors[caster].items,
                                                            sizeof(before[caster].items)) ||
            fdps_session_commit_field_cure(&session) || !fdps_session_settle_damage_item(&session) ||
            fdps_session_settle_damage_item(&session) || before[caster].flags != snapshot->actors[caster].flags) goto done;
        const size_t dead = fdps_session_field_fallen(&session, fallen);
        fdps_session_remove_field_fallen(&session, fallen, dead);
        kills += (unsigned)dead;
        if (!fdps_session_commit_field_cure(&session) || fdps_session_commit_field_cure(&session) ||
            SDL_memcmp(expected, snapshot->actors, sizeof(expected)) ||
            snapshot->header.cursor.x != x || snapshot->header.cursor.y != y) goto done;
    }
    printf("Items: %u, damage rolls: %u, defeats: %u. All 4160 DOSBox-X actor bytes match after every action.\n",
           cases, rolls, kills);
    ok = true;
done:
    if (!ok) fprintf(stderr, "Field damage item %u: %s\n", id, SDL_GetError());
    fdps_session_close(&session);
    return ok;
}

static bool match_ai_chest(fdps_disc *disc, const char *save, const char *reference) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot expected;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !fdps_save_load_active(reference, &expected)) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const fdps_active_snapshot before = *snapshot;
    const unsigned slot = 11;
    if (snapshot->header.stage != 19 || snapshot->header.actor_count != 65 ||
        !fdps_session_begin_field_ai(&session, slot, false, NULL)) goto done;
    fdps_session_cancel_route(&session);
    if (SDL_memcmp(snapshot, &before, sizeof(before)) || !fdps_session_begin_field_ai(&session, slot, false, NULL)) goto done;
    const fdps_saved_cell *path;
    const fdps_saved_cell north[] = {{21, 2}, {21, 3}};
    if (fdps_session_route_cells(&session, &path) != 2 || SDL_memcmp(path, north, sizeof(north))) goto done;
    fdps_session_face_route_actor(&session, 2);
    fdps_field_event_action result;
    if (!fdps_session_commit_field_ai_wait(&session, &result) || !result.opened_chest ||
        !(snapshot->actors[slot].flags & FDPS_SAVED_UNIT_ACTED)) goto done;
    fdps_save_clear_actions(snapshot);
    if (SDL_memcmp(&snapshot->actors[slot], &expected.actors[slot], sizeof(fdps_saved_unit)) ||
        SDL_memcmp(snapshot->terrain_state, expected.terrain_state, sizeof(snapshot->terrain_state))) goto done;
    puts("Stage 19 AI chest: cancelled route unchanged, northward move, all 80 unit bytes and 32 map flags match DOSBox-X.");
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

static bool match_spell_quake(fdps_session *session, bool fallen, fdps_map_spell_result *results) {
    fdps_field_effect_step step;
    uint32_t seed = fallen ? 0 : 17;
    session->field_random_state = seed;
    if (!fdps_session_field_spell_intro(session) || fdps_session_resolve_map_spell(session, results) ||
        !fdps_session_next_field_effect(session, &step) || step.phase != FDPS_QUAKE_SOUND) return false;
    for (unsigned i = 0; i < 25; ++i) {
        const int dx = (int)(fdps_field_random(&seed) % 4) - 2;
        const int dy = (int)(fdps_field_random(&seed) % 4) - 2;
        if (!fdps_session_next_field_effect(session, &step) || step.phase != FDPS_QUAKE_DRAW ||
            step.dx != dx || step.dy != dy || session->field_random_state != seed) return false;
    }
    if (fdps_session_resolve_map_spell(session, results) || !fdps_session_next_field_effect(session, &step) ||
        step.phase != FDPS_QUAKE_RESTORE || fdps_session_field_spell_intro(session) ||
        fdps_session_next_field_effect(session, &step) || !fdps_session_resolve_map_spell(session, results)) return false;
    const unsigned hit = fdps_field_random(&seed) % 100;
    unsigned damage = 0;
    if (hit < 85) {
        const unsigned base = 150 * session->active.spell_damage_percent[session->active.snapshot.actors[1].class_id] / 100;
        damage = 9 * base / 10 + base * (fdps_field_random(&seed) % 100) / 1000;
    }
    (void)fdps_field_random(&seed); /* 飞行目标只投命中，不投伤害。 */
    return session->field_random_state == seed && (damage > 1) == fallen && results[0].value == damage &&
           results[0].kind == (fallen ? FDPS_MAP_SPELL_DAMAGE : FDPS_MAP_SPELL_MISS) &&
           results[1].kind == FDPS_MAP_SPELL_MISS && results[1].value == 0;
}

static bool match_ai_mode11(fdps_disc *disc, const char *save, const char *reference, bool quake) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot expected;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !fdps_save_load_active(reference, &expected)) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const fdps_active_snapshot before = *snapshot;
    const unsigned caster = 9;
    const uint32_t rng = session.field_random_state;
    if (snapshot->header.stage != 11 || snapshot->header.actor_count != 10 ||
        fdps_session_continue_field_ai(&session, NULL) || !fdps_session_begin_field_ai(&session, caster, true, NULL)) goto done;
    fdps_session_cancel_route(&session);
    if (SDL_memcmp(snapshot, &before, sizeof(before)) || session.field_random_state != rng ||
        !fdps_session_begin_field_ai(&session, caster, true, NULL)) goto done;
    const fdps_field_spell_choice *spell = fdps_session_field_spell(&session);
    fdps_map_spell_result results[FDPS_SAVE_ACTOR_CAPACITY];
    uint16_t mp;
    const bool lost = (expected.actors[1].flags & FDPS_SAVED_UNIT_ABSENT) != 0;
    if (!spell || spell->id != (quake ? 10u : 1u) || spell->count != (quake ? 2u : 1u) || spell->targets[0] != 1 ||
        (quake && (spell->targets[1] != 6 || spell->cell.x != 7 || spell->cell.y != 6)) ||
        !fdps_session_spell_on_map(&session) || !fdps_session_charge_field_spell(&session, &mp) ||
        mp != (quake ? 1355 : 1185)) goto done;
    session.field_random_state = 0;
    if (quake) {
        if (!match_spell_quake(&session, lost, results)) goto done;
    } else if (!fdps_session_resolve_map_spell(&session, results) || results[0].kind != FDPS_MAP_SPELL_DAMAGE) goto done;
    if (!fdps_session_commit_field_spell(&session) || !session.field_ai_after_spell) goto done;
    fdps_session_finish_field_attack(&session);
    unsigned fallen[FDPS_SAVE_ACTOR_CAPACITY];
    if (snapshot->actors[caster].flags & FDPS_SAVED_UNIT_ACTED || fdps_session_field_fallen(&session, fallen) != (unsigned)lost)
        goto done;
    if (lost) {
        if (fallen[0] != 1 || fdps_save_unit_hp(&snapshot->actors[1])) goto done;
        /* 倒地转向的末帧为第 12 刻，面向 0，随后才从占用格中移除。 */
        snapshot->actors[1].bytes_03_04[0] = 0;
        fdps_session_remove_field_fallen(&session, fallen, 1);
    }
    if (!fdps_session_continue_field_ai(&session, NULL) || fdps_session_field_spell(&session) ||
        fdps_session_continue_field_ai(&session, NULL)) goto done;
    const fdps_saved_cell *path;
    const fdps_saved_cell south[] = {{7,10}, {7,9}, {7,8}, {7,7}, {7,6}};
    const fdps_saved_cell west[] = {{6,6}, {7,6}};
    const unsigned count = !lost ? 2 : quake ? 5 : 4;
    if (fdps_session_route_cells(&session, &path) != count ||
        SDL_memcmp(path, !lost ? west : quake ? south : south + 1, count * sizeof(*path))) goto done;
    fdps_session_face_route_actor(&session, lost ? 0 : 1);
    fdps_field_event_action result;
    if (!fdps_session_commit_field_ai_wait(&session, &result) || !(snapshot->actors[caster].flags & FDPS_SAVED_UNIT_ACTED) ||
        fdps_session_continue_field_ai(&session, NULL)) goto done;
    fdps_save_clear_actions(snapshot);
    if (SDL_memcmp(snapshot->actors, expected.actors, 10 * sizeof(fdps_saved_unit))) goto done;
    printf("Stage 11: spell %u, %s, pursuit and all 800 DOSBox-X actor bytes match.\n", quake ? 10u : 1u,
           lost ? "defeat" : "miss");
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

static bool match_player_quake(fdps_disc *disc, const char *save, const char *directory, unsigned id) {
    fdps_session session = {.disc = disc};
    fdps_saved_unit expected[52];
    fdps_spell_parameters rows[FDPS_SAVE_SPELL_COUNT];
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !read_reward_sample(directory, "AFTER", "-ACTORS", expected, sizeof(expected)) ||
        !fdps_resume_read_spell_parameters(disc, rows) || !fdps_session_move_cursor(&session, 3, 0) ||
        !fdps_session_begin_field_route(&session)) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *caster = &snapshot->actors[5];
    const fdps_active_snapshot before = *snapshot;
    const uint32_t rng = session.field_random_state;
    const fdps_saved_cell aim = {9,18};
    const fdps_spell_parameters row = rows[id];
    const uint8_t targets[] = {16,17,18,44};
    const unsigned first = id == 11 ? 0 : 2;
    if (snapshot->header.actor_count != 52 || fdps_save_unit_mp(caster) != row.mp_cost || row.range ||
        row.area != (id == 11 ? 8 : 6) || row.mp_cost != (id == 11 ? 95 : 45)) goto done;
    fdps_save_set_unit_mp(caster, row.mp_cost - 1);
    if (fdps_session_begin_field_spell(&session, id, row)) goto done;
    fdps_save_set_unit_mp(caster, row.mp_cost);
    const fdps_saved_cell outside = {(uint8_t)(12 - row.area),18};
    if (!fdps_session_begin_field_spell(&session, id, row) || fdps_session_target_count(&session) ||
        fdps_session_cursor(&session).x != 13 || fdps_session_select_field_spell(&session, outside)) goto done;
    fdps_session_cancel_targets(&session);
    if (SDL_memcmp(snapshot, &before, sizeof(before)) || session.field_random_state != rng) goto done;
    /* 保留范围外敌人。无目标时原版模式 5 仍允许游标移动，但确认无效。 */
    for (unsigned i = first; i < SDL_arraysize(targets); ++i) snapshot->actors[targets[i]].flags |= FDPS_SAVED_UNIT_ABSENT;
    uint16_t mp;
    if (!fdps_session_begin_field_spell(&session, id, row) || !fdps_session_attack_reachable(&session, aim.x, aim.y) ||
        fdps_session_select_field_spell(&session, aim) || fdps_session_charge_field_spell(&session, &mp)) goto done;
    fdps_session_cancel_targets(&session);
    *snapshot = before;
    if (!fdps_session_begin_field_spell(&session, id, row) || !fdps_session_select_field_spell(&session, aim)) goto done;
    const fdps_field_spell_choice *spell = fdps_session_field_spell(&session);
    if (!spell || spell->cell.x != 13 || spell->cell.y != 18 || spell->count != SDL_arraysize(targets) - first ||
        SDL_memcmp(spell->targets, targets + first, spell->count) || !fdps_session_charge_field_spell(&session, &mp) ||
        mp || fdps_save_unit_mp(caster) != row.mp_cost) goto done;
    fdps_field_effect_step step;
    if (id == 11 && (!fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_QUAKE_FILM ||
        step.resource != 11 || step.steps != 31 || !fdps_session_next_field_effect(&session, &step) ||
        step.phase != FDPS_QUAKE_FADE_IN || step.steps != 5 || step.shade_step != 10)) goto done;
    if (!fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_QUAKE_SOUND) goto done;
    for (unsigned i = 0; i < 25; ++i)
        if (!fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_QUAKE_DRAW) goto done;
    if (!fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_QUAKE_RESTORE ||
        fdps_session_field_spell_intro(&session)) goto done;
    fdps_map_spell_result results[FDPS_SAVE_ACTOR_CAPACITY];
    if (!fdps_session_resolve_map_spell(&session, results)) goto done;
    for (unsigned i = 0; i < spell->count; ++i) if (results[i].kind != FDPS_MAP_SPELL_MISS) goto done;
    if (fdps_session_field_spell_experience(&session) || !fdps_session_commit_field_spell(&session)) goto done;
    fdps_session_finish_field_attack(&session);
    if (SDL_memcmp(snapshot->actors, expected, sizeof(expected))) goto done;
    printf("Player spell %u: fixed center, cancel, %u MP, %u immune targets and 4160 DOSBox-X actor bytes match.\n",
           id, row.mp_cost, (unsigned)SDL_arraysize(targets) - first);
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

/* sub_1A4C0 / sub_288F0 在伤害后调用 sub_28EE0，整轮选自第 26 关首领的原版存档。 */
static bool match_status_spell13(fdps_disc *disc, const char *save) {
    fdps_session session = {.disc = disc};
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK)
        goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const fdps_active_snapshot original = *snapshot;
    if (original.header.stage != 26 || original.header.actor_count != 67) goto done;
    const bool map = !original.header.battle_animations;
    for (unsigned trial = 0; trial < 72; ++trial) {
        uint32_t seed, final;
        unsigned immune, prior, hp, amounts[2], statuses[2][3];
        if (scanf("%" SCNu32 "%u%u%u%u%u%" SCNu32, &seed, &immune, &prior, &hp, &amounts[0], &amounts[1], &final) != 7)
            goto done;
        for (unsigned i = 0; i < 2; ++i)
            if (scanf("%u%u%u", &statuses[i][0], &statuses[i][1], &statuses[i][2]) != 3) goto done;
        *snapshot = original;
        session.field_attack_actor = 0;
        session.field_ai_after_spell = false;
        fdps_saved_unit *first = &snapshot->actors[0];
        if (immune) first->class_id = 38;
        first->poison_turns = first->action_lock = first->bytes_27_36[0] = (uint8_t)prior;
        fdps_save_set_unit_hp(first, (uint16_t)hp);
        fdps_active_snapshot expected = *snapshot;
        if (!fdps_session_begin_field_ai(&session, 12, true, NULL)) goto done;
        const fdps_field_spell_choice *spell = fdps_session_field_spell(&session);
        uint16_t mp;
        if (!spell || spell->id != 13 || spell->count != 2 || spell->targets[0] != 0 || spell->targets[1] != 1 ||
            fdps_session_spell_on_map(&session) != map || !fdps_session_charge_field_spell(&session, &mp) || mp) goto done;
        session.field_random_state = seed;
        fdps_map_spell_result results[FDPS_SAVE_ACTOR_CAPACITY];
        if (map && !fdps_session_resolve_map_spell(&session, results)) goto done;
        for (unsigned i = 0; i < 2; ++i) {
            fdps_saved_unit *unit = &expected.actors[i];
            const unsigned old = fdps_save_unit_hp(unit);
            const uint16_t remaining = (uint16_t)(old - SDL_min(old, amounts[i]));
            if (map) {
                if (results[i].value != amounts[i] ||
                    results[i].kind != (amounts[i] ? FDPS_MAP_SPELL_DAMAGE : FDPS_MAP_SPELL_MISS)) goto done;
            } else {
                uint16_t actual;
                bool hit;
                if (!fdps_session_roll_field_spell_hit(&session, i, &actual, &hit) || actual != remaining || hit != (amounts[i] > 0))
                    goto done;
            }
            fdps_save_set_unit_hp(unit, remaining);
            unit->poison_turns = (uint8_t)statuses[i][0];
            unit->action_lock = (uint8_t)statuses[i][1];
            unit->bytes_27_36[0] = (uint8_t)statuses[i][2];
        }
        fdps_save_set_unit_mp(&expected.actors[12], 0);
        if (session.field_random_state != final || fdps_session_field_spell_experience(&session) ||
            !fdps_session_commit_field_spell(&session) || !session.field_ai_after_spell ||
            SDL_memcmp(snapshot, &expected, sizeof(expected))) goto done;
    }
    printf("Spell 13 %s: 72 two-target casts, damage, status, RNG, MP and all 5360 actor bytes match.\n", map ? "map" : "duel");
    ok = true;
done:
    if (!ok) fprintf(stderr, "Spell 13 regression: %s\n", SDL_GetError());
    fdps_session_close(&session);
    return ok;
}

static bool match_support_spell(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit expected[52];
    fdps_spell_parameters rows[FDPS_SAVE_SPELL_COUNT];
    unsigned id;
    bool ok = false;
    if (scanf("%u", &id) != 1 || (id != 20 && id != 21) || !fdps_session_begin_load(&session, save, 0) ||
        fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK || snapshot->header.actor_count != 52 ||
        !read_reward_sample(directory, "AFTER", "-ACTORS", expected, sizeof(expected)) ||
        !fdps_resume_read_spell_parameters(disc, rows) || !fdps_session_move_cursor(&session, 1, 0) ||
        !fdps_session_begin_field_route(&session)) goto done;
    const fdps_active_snapshot before = *snapshot;
    const uint32_t initial = session.field_random_state;
    const fdps_saved_cell center = id == 21 ? (fdps_saved_cell){12,18} : (fdps_saved_cell){9,17};
    const fdps_saved_cell dest = {9,18};
    uint16_t mp;
    fdps_save_set_unit_mp(&snapshot->actors[2], 49);
    if (fdps_session_begin_field_spell(&session, id, rows[id])) goto done;
    snapshot->actors[2] = before.actors[2];
    if (!fdps_session_begin_field_spell(&session, id, rows[id]) ||
        (id == 21 && fdps_session_select_field_spell(&session, before.actors[2].cell)) ||
        !fdps_session_select_field_spell(&session, center)) goto done;
    if (id == 21 && (!fdps_session_spell_needs_destination(&session) ||
        fdps_session_charge_field_spell(&session, &mp) || fdps_session_select_field_spell(&session, center) ||
        fdps_session_select_field_spell(&session, (fdps_saved_cell){10,18}))) goto done;
    fdps_session_cancel_targets(&session);
    if (SDL_memcmp(&before, snapshot, sizeof(before)) || session.field_random_state != initial ||
        !fdps_session_begin_field_spell(&session, id, rows[id]) || !fdps_session_select_field_spell(&session, center) ||
        (id == 21 && !fdps_session_select_field_spell(&session, dest))) goto done;
    if (id == 21) {
        snapshot->actors[1].cell = dest;
        if (fdps_session_charge_field_spell(&session, &mp)) goto done;
        snapshot->actors[1] = before.actors[1];
    }
    const fdps_field_spell_choice *spell = fdps_session_field_spell(&session);
    const uint8_t slots[] = {1, 2, 6};
    if (!spell || (id == 20 && (spell->count != 3 || SDL_memcmp(spell->targets, slots, 3))) ||
        (id == 21 && (spell->count != 1 || spell->targets[0])) || !fdps_session_spell_on_map(&session) ||
        !fdps_session_charge_field_spell(&session, &mp) || mp != 141 || fdps_session_charge_field_spell(&session, &mp)) goto done;
    fdps_map_spell_result results[FDPS_SAVE_ACTOR_CAPACITY];
    if (id == 20) {
        for (unsigned stat = 0; stat < 3; ++stat) {
            uint32_t seed;
            if (scanf("%" SCNu32, &seed) != 1) goto done;
            session.field_random_state = seed;
            if (fdps_session_commit_field_spell(&session) || !fdps_session_resolve_map_spell(&session, results)) goto done;
            for (unsigned i = 0; i < 3; ++i) {
                const bool retained = stat == 1 && slots[i] == 6;
                if (results[i].kind != (retained ? FDPS_MAP_SPELL_NONE : FDPS_MAP_SPELL_BOOST) ||
                    (!retained && results[i].value != stat)) goto done;
                fdps_field_random_advance(&seed, retained ? 1 : 2);
            }
            if (seed != session.field_random_state) goto done;
        }
    } else {
        if (!fdps_session_resolve_map_spell(&session, results) || results[0].kind != FDPS_MAP_SPELL_MOVE ||
            SDL_memcmp(&snapshot->actors[0].cell, &dest, sizeof(dest)) ||
            !fdps_session_resolve_map_spell(&session, results) || results[0].kind != FDPS_MAP_SPELL_REPEAT ||
            session.field_random_state != initial) goto done;
    }
    fdps_session_cancel_targets(&session);
    fdps_session_cancel_route(&session);
    if (fdps_session_field_spell(&session) != spell ||
        !fdps_session_resolve_map_spell(&session, results) || fdps_session_map_spell_pending(&session) ||
        fdps_session_resolve_map_spell(&session, results)) goto done;
    const unsigned exp = fdps_session_field_spell_experience(&session);
    if (exp != (id == 20 ? 30u : 0u) || !fdps_session_commit_field_spell(&session)) goto done;
    if (exp) {
        uint8_t balance;
        if (!fdps_session_apply_field_growth(&session, 2, (uint8_t)exp, &balance)) goto done;
        snapshot->actors[2].experience = balance;
    }
    fdps_session_finish_field_attack(&session);
    if (SDL_memcmp(snapshot->actors, expected, sizeof(expected))) goto done;
    printf("Spell %u: cancelled and rejected selections, 50 MP, %u EXP and all 4160 DOSBox-X actor bytes match.\n", id, exp);
    ok = true;
done:
    if (!ok) fprintf(stderr, "Map support spell failed: %s\n", SDL_GetError());
    fdps_session_close(&session);
    return ok;
}

static bool match_group_heal(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit expected[52];
    fdps_spell_parameters rows[FDPS_SAVE_SPELL_COUNT];
    bool ok = false;
    uint32_t seed;
    if (scanf("%" SCNu32, &seed) != 1 || !fdps_session_begin_load(&session, save, 0) ||
        fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK || snapshot->header.actor_count != 52 ||
        !read_reward_sample(directory, "AFTER", "-ACTORS", expected, sizeof(expected)) ||
        !fdps_resume_read_spell_parameters(disc, rows) || !fdps_session_move_cursor(&session, 2, -1) ||
        !fdps_session_begin_field_route(&session)) goto done;
    const fdps_saved_cell center = {12,18};
    const fdps_spell_parameters row = rows[33];
    fdps_saved_unit *caster = &snapshot->actors[1];
    const fdps_active_snapshot before = *snapshot;
    const uint32_t initial_rng = session.field_random_state;
    if (row.power != 800 || row.mp_cost != 55 || row.area != 2 || row.range != 3 || fdps_save_unit_mp(caster) != 313) goto done;
    fdps_save_set_unit_mp(caster, 54);
    if (fdps_session_begin_field_spell(&session, 33, row)) goto done;
    fdps_save_set_unit_mp(caster, 313);
    const fdps_saved_cell empty = {12,14};
    if (!fdps_session_begin_field_spell(&session, 33, row) || fdps_session_cursor(&session).x != center.x ||
        fdps_session_cursor(&session).y != center.y || fdps_session_select_field_spell(&session, (fdps_saved_cell){8,17}) ||
        !fdps_session_attack_reachable(&session, empty.x, empty.y) || fdps_session_select_field_spell(&session, empty)) goto done;
    fdps_session_cancel_targets(&session);
    if (SDL_memcmp(snapshot, &before, sizeof(before)) || session.field_random_state != initial_rng ||
        !fdps_session_begin_field_spell(&session, 33, row) || !fdps_session_select_field_spell(&session, center)) goto done;
    const fdps_field_spell_choice *choice = fdps_session_field_spell(&session);
    fdps_map_spell_result results[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_field_effect_step step;
    uint16_t mp;
    if (!choice || choice->count != 11 || !fdps_session_spell_on_map(&session) ||
        !fdps_session_charge_field_spell(&session, &mp) || mp != 258 || fdps_session_charge_field_spell(&session, &mp) ||
        !fdps_session_field_spell_intro(&session) || fdps_session_resolve_map_spell(&session, results) ||
        !fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_SPELL_MAP_OVERLAY || step.resource != 33 ||
        fdps_session_resolve_map_spell(&session, results) || fdps_session_commit_field_spell(&session) ||
        !fdps_session_next_field_effect(&session, &step) || step.phase != FDPS_FIELD_EFFECT_END ||
        fdps_session_field_spell_intro(&session) || session.field_random_state != initial_rng) goto done;
    session.field_random_state = seed;
    if (!fdps_session_resolve_map_spell(&session, results) || fdps_session_resolve_map_spell(&session, results)) goto done;
    for (unsigned i = 0; i < choice->count; ++i) {
        unsigned glyph;
        if (scanf("%u", &glyph) != 1 || choice->targets[i] != i || results[i].kind != FDPS_MAP_SPELL_HEAL ||
            results[i].value != glyph) goto done;
    }
    fdps_field_random_advance(&seed, 11);
    const uint8_t reward = fdps_session_field_spell_experience(&session);
    uint8_t balance;
    if (reward != 30 || session.field_random_state != seed || SDL_memcmp(snapshot, &before, sizeof(before)) ||
        !fdps_session_commit_field_spell(&session) || !fdps_session_apply_field_growth(&session, 1, reward, &balance)) goto done;
    caster->experience = balance;
    fdps_session_finish_field_attack(&session);
    if (session.field_random_state != seed || SDL_memcmp(snapshot->actors, expected, sizeof(expected))) goto done;
    puts("Spell 33: 11 ordered DOSBox-X healing numbers, 55 MP, 30 EXP and all 4160 actor bytes match.");
    ok = true;
done:
    if (!ok) fprintf(stderr, "Spell 33: %s\n", SDL_GetError());
    fdps_session_close(&session);
    return ok;
}

static bool match_backdrop_spell(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit expected[52];
    fdps_spell_parameters rows[FDPS_SAVE_SPELL_COUNT];
    unsigned spell = 0, actor, x, y, ticks, count, targets[2];
    uint32_t seed;
    bool ok = false;
    if (scanf("%u%u%u%u%" SCNu32 "%u%u", &spell, &actor, &x, &y, &seed, &ticks, &count) != 7 ||
        spell >= FDPS_SAVE_SPELL_COUNT || actor >= 12 || x > UINT8_MAX || y > UINT8_MAX ||
        !count || count > SDL_arraysize(targets) || (count == 1 ? ticks != 0 : ticks < 16 || ticks > 255)) goto done;
    for (unsigned i = 0; i < count; ++i)
        if (scanf("%u", &targets[i]) != 1 || targets[i] >= 52) goto done;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        snapshot->header.actor_count != 52 || !read_reward_sample(directory, "AFTER", "-ACTORS", expected, sizeof(expected)) ||
        !fdps_resume_read_spell_parameters(disc, rows)) goto done;
    fdps_saved_unit *caster = &snapshot->actors[actor];
    if (!fdps_session_move_cursor(&session, caster->cell.x - snapshot->header.cursor.x, caster->cell.y - snapshot->header.cursor.y) ||
        !fdps_session_begin_field_route(&session)) goto done;
    const fdps_active_snapshot before = *snapshot;
    const fdps_spell_parameters row = rows[spell];
    const unsigned initial_mp = fdps_save_unit_mp(caster);
    if (!row.mp_cost || initial_mp < row.mp_cost || !fdps_spell_has_backdrop(spell)) goto done;
    fdps_save_set_unit_mp(caster, row.mp_cost - 1);
    if (fdps_session_begin_field_spell(&session, spell, row)) goto done;
    fdps_save_set_unit_mp(caster, initial_mp);
    if (!fdps_session_begin_field_spell(&session, spell, row) ||
        (row.range > FDPS_ATTACK_AXIAL_RANGE && fdps_session_attack_reachable(&session, caster->cell.x+1, caster->cell.y+1)) ||
        fdps_session_select_field_spell(&session, (fdps_saved_cell){0,0})) goto done;
    if (spell == 31 && count == 2 &&
        (!fdps_session_attack_reachable(&session, 15, 17) ||
         fdps_session_select_field_spell(&session, (fdps_saved_cell){15,17}))) goto done;
    fdps_session_cancel_targets(&session);
    if (SDL_memcmp(snapshot, &before, sizeof(before)) || !fdps_session_begin_field_spell(&session, spell, row) ||
        !fdps_session_select_field_spell(&session, (fdps_saved_cell){(uint8_t)x,(uint8_t)y})) goto done;
    const fdps_field_spell_choice *choice = fdps_session_field_spell(&session);
    uint16_t mp;
    if (!choice || choice->count != count || fdps_session_spell_on_map(&session)) goto done;
    if (row.range >= FDPS_ATTACK_AXIAL_RANGE && count == 2) {
        /* 远端目标在扣费前离场时须拒绝整条射线，再次确认仍能从原状态施法。 */
        fdps_saved_unit *far = &snapshot->actors[targets[1]];
        const uint8_t flags = far->flags;
        far->flags |= FDPS_SAVED_UNIT_ABSENT;
        if (fdps_session_charge_field_spell(&session, &mp)) goto done;
        far->flags = flags;
    }
    if (!fdps_session_charge_field_spell(&session, &mp) || mp != initial_mp - row.mp_cost) goto done;
    session.field_random_state = seed;
    for (unsigned i = 0; i < choice->count; ++i) {
        unsigned slot = choice->targets[i];
        bool hit;
        uint16_t hp;
        if (i) fdps_field_random_advance(&session.field_random_state, ticks);
        if (slot != targets[i] || !fdps_session_roll_field_spell_hit(&session, slot, &hp, &hit) ||
            hit != (fdps_save_unit_hp(&before.actors[slot]) != fdps_save_unit_hp(&expected[slot])) ||
            hp != fdps_save_unit_hp(&expected[slot])) goto done;
    }
    const uint8_t experience = fdps_session_field_spell_experience(&session);
    uint8_t balance;
    if (SDL_memcmp(snapshot, &before, sizeof(before)) || !fdps_session_commit_field_spell(&session)) goto done;
    if (experience) {
        if (!fdps_session_apply_field_growth(&session, actor, experience, &balance)) goto done;
        caster->experience = balance;
    }
    fdps_session_finish_field_attack(&session);
    if (SDL_memcmp(snapshot->actors, expected, sizeof(expected))) goto done;
    printf("Spell %u: %u DOSBox-X impact(s), %u MP, %u EXP and all 4160 actor bytes match.\n",
           spell, count, (unsigned)row.mp_cost, (unsigned)experience);
    ok = true;
done:
    if (!ok) fprintf(stderr, "Spell %u: %s\n", spell, SDL_GetError());
    fdps_session_close(&session);
    return ok;
}

static bool match_ai_revival(fdps_disc *disc, const char *save, const char *reference) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot expected;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !fdps_save_load_active(reference, &expected)) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const fdps_active_snapshot before = *snapshot;
    const fdps_saved_cell landings[] = {{5,12}, {5,13}, {15,13}, {15,14}};
    if (snapshot->header.stage != 29 || snapshot->header.actor_count != 19 ||
        !fdps_session_begin_field_ai(&session, 18, true, NULL) || session.route ||
        !fdps_session_begin_field_ai(&session, 18, false, NULL)) goto done;
    fdps_session_cancel_route(&session);
    if (SDL_memcmp(snapshot, &before, sizeof(before)) || !fdps_session_begin_field_ai(&session, 18, false, NULL)) goto done;
    for (unsigned i = 0; i < SDL_arraysize(landings); ++i) {
        unsigned slot = 13 + i;
        const fdps_field_revival *step = fdps_session_field_revival(&session);
        if (!step || step->phase != FDPS_REVIVAL_FOCUS || step->target != slot ||
            SDL_memcmp(&step->cell, &landings[i], sizeof(step->cell)) || fdps_session_can_commit_wait(&session) ||
            !fdps_session_advance_field_revival(&session) || step->phase != FDPS_REVIVAL_FLASH ||
            step->brightness != 64 || step->delay_ms != 4 || !fdps_session_advance_field_revival(&session) ||
            step->phase != FDPS_REVIVAL_SAF || SDL_memcmp(&before.actors[slot], &snapshot->actors[slot], sizeof(fdps_saved_unit)) ||
            !fdps_session_advance_field_revival(&session) ||
            SDL_memcmp(&snapshot->actors[slot], &expected.actors[slot], sizeof(fdps_saved_unit))) goto done;
    }
    const fdps_saved_cell *path;
    if (fdps_session_field_revival(&session) || fdps_session_advance_field_revival(&session) ||
        fdps_session_route_cells(&session, &path) != 1 || fdps_session_field_spell(&session)) goto done;
    fdps_field_event_action arrival;
    if (!fdps_session_commit_field_ai_wait(&session, &arrival)) goto done;
    fdps_save_clear_actions(snapshot);
    if (SDL_memcmp(snapshot->actors + 1, expected.actors + 1, 18 * sizeof(fdps_saved_unit))) goto done;
    puts("Stage 29: four original revival landings, HP, flags and 18 complete actor records match DOSBox-X.");
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
}

static bool match_field_overview(fdps_disc *disc, const char *save) {
    /* 原版 sub_2E160 @0x2e160 的显存序列。第 22 关使用活动档，过场地图 32 单独覆盖 56 格高的缩放。 */
    static const uint32_t expected[] = {0x72ce1f72, 0xc395c940};
    fdps_session session = {.disc = disc};
    fdps_resume_state tall = {0};
    uint8_t pixels[VGA_W * VGA_H];
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        session.active.snapshot.header.stage != 22 || !fdps_resume_load_icon_map(disc, 32, NULL, &tall)) goto done;
    for (unsigned map = 0; map < SDL_arraysize(expected); ++map) {
        const fdps_resume_state *state = map ? &tall : &session.active;
        fdps_saved_cell camera = state->snapshot.header.camera;
        fdps_field_view view = {.mode = FDPS_FIELD_OVERVIEW, .camera_x = camera.x * FDPS_TILE_PREVIEW_SIDE,
                                .camera_y = camera.y * FDPS_TILE_PREVIEW_SIDE};
        uint32_t crc = 0;
        for (unsigned step = 1; step <= FDPS_OVERVIEW_ZOOM_STEPS; ++step) {
            if (!fdps_opening_scene_overview(state, &view, step, -1, pixels)) goto done;
            crc = SDL_crc32(crc, pixels, sizeof(pixels));
        }
        for (int i = 0; i < 16; ++i) {
            if (!fdps_opening_scene_overview(state, &view, FDPS_OVERVIEW_ZOOM_STEPS, i < 8 ? 7-i : i-8, pixels))
                goto done;
            crc = SDL_crc32(crc, pixels, sizeof(pixels));
        }
        for (unsigned step = FDPS_OVERVIEW_ZOOM_STEPS - 1; step; --step) {
            if (!fdps_opening_scene_overview(state, &view, step, -1, pixels)) goto done;
            crc = SDL_crc32(crc, pixels, sizeof(pixels));
        }
        if (crc != expected[map]) {
            SDL_SetError("Map %u overview CRC %08" PRIx32 ", expected %08" PRIx32,
                         state->snapshot.header.stage, crc, expected[map]);
            goto done;
        }
    }
    puts("Maps 22 and 32: 58 complete index frames match the FDPS.EXE sequence CRCs.");
    ok = true;
done:
    fdps_resume_close(&tall);
    fdps_session_close(&session);
    return ok;
}

static bool match_field_information(fdps_disc *disc, const char *save) {
    /* 第 27 关原版实窗四块完整面板的 RGB，每个 VGA 像素只取一次。 */
    static const struct { int x, y, width, height; uint32_t crc; } panels[] = {
        {111, 39, 99, 16, 0xd794ebab}, {56, 56, 209, 82, 0x6c43c1d6},
        {56, 139, 209, 16, 0x5e8d3419}, {125, 156, 71, 16, 0xd535c2f1}
    };
    fdps_session session = {.disc = disc};
    fdps_opening_scene *scene = fdps_opening_scene_create(disc);
    bool ok = false;
    if (!scene || !fdps_session_begin_load(&session, save, 0) ||
        fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK) goto done;
    const fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_active_snapshot sample = *snapshot;
    if (snapshot->header.stage != 27 || snapshot->header.turn != 3) goto done;
    for (unsigned stage = 0; stage < FDPS_CAMPAIGN_STAGE_COUNT; ++stage) {
        sample.header.stage = (uint8_t)stage;
        if (!fdps_opening_scene_prepare_information(scene, &sample)) goto done;
    }
    uint8_t pixels[VGA_W * VGA_H] = {0};
    const fdps_field_view field = {.mode = FDPS_FIELD_INFORMATION, .information_step = FDPS_INFORMATION_OPEN_STEPS - 1,
        .camera_x = snapshot->header.camera.x * FDPS_TILE_PREVIEW_SIDE,
        .camera_y = snapshot->header.camera.y * FDPS_TILE_PREVIEW_SIDE};
    if (!fdps_opening_scene_prepare_information(scene, snapshot) ||
        !fdps_opening_scene_draw_field(scene, &session, (fdps_opening_frame_time){0}, &field, pixels)) goto done;
    for (unsigned i = 0; i < SDL_arraysize(panels); ++i) {
        uint32_t crc = 0;
        for (int y = 0; y < panels[i].height; ++y) {
            uint8_t rgb[209 * 3];
            for (int x = 0; x < panels[i].width; ++x) {
                unsigned index = pixels[(y + panels[i].y) * VGA_STRIDE + panels[i].x + x];
                for (unsigned channel = 0; channel < 3; ++channel) {
                    const unsigned v = session.active.palette[index * 3 + channel];
                    rgb[3*x + channel] = (uint8_t)((v << 2) | (v >> 4));
                }
            }
            crc = SDL_crc32(crc, rgb, 3 * panels[i].width);
        }
        if (crc != panels[i].crc) {
            SDL_SetError("Information panel %u RGB CRC %08" PRIx32 ", expected %08" PRIx32, i, crc, panels[i].crc);
            goto done;
        }
    }
    ok = true;
    puts("All 30 original condition pairs load. Four complete stage 27 panels match DOSBox-X.");
done:
    fdps_opening_scene_close(scene);
    fdps_session_close(&session);
    return ok;
}

static bool match_field_settings(fdps_disc *disc, const char *save, const char *reference) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot expected;
    uint8_t value = 255;
    const unsigned choices[] = {0, 1, 2, 3, 0};
    bool ok = !fdps_session_toggle_field_setting(&session, 0, &value) &&
              fdps_session_begin_load(&session, save, 0) && !fdps_session_toggle_field_setting(&session, 1, &value) &&
              fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK && fdps_save_load_active(reference, &expected) &&
              !fdps_session_toggle_field_setting(&session, 4, &value) && value == 255;
    for (size_t i = 0; ok && i < SDL_arraysize(choices); ++i)
        ok = fdps_session_toggle_field_setting(&session, choices[i], &value) && value == (i == 4);
    ok = ok && !SDL_memcmp(&session.active.snapshot, &expected, sizeof(expected)) && fdps_session_can_save(&session, 0);
    if (ok) puts("Five setting changes match the complete DOSBox-X active snapshot.");
    fdps_session_close(&session);
    return ok;
}

static bool match_field_equipment(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_saved_unit expected[52];
    bool equipped = false, ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !read_reward_sample(directory, "AFTER", "-ACTORS", expected, sizeof(expected))) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const fdps_saved_unit before = snapshot->actors[0];
    if (snapshot->header.stage != 27 || snapshot->header.actor_count != 52 || snapshot->header.turn != 3 ||
        fdps_session_equip_field_item(&session, 1, &equipped) || equipped ||
        !fdps_session_move_cursor(&session, 1, 0) || !fdps_session_move_cursor(&session, 1, 0) ||
        !fdps_session_begin_field_route(&session) || fdps_session_equip_field_item(&session, 6, &equipped) ||
        fdps_session_equip_field_item(&session, FDPS_SAVED_ITEM_SLOTS, &equipped) ||
        !fdps_session_equip_field_item(&session, 2, &equipped) || equipped ||
        SDL_memcmp(snapshot->actors, &before, sizeof(before))) {
        SDL_SetError("Field equipment: selection or rejection changed the original inventory");
        goto done;
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (!fdps_session_equip_field_item(&session, 1, &equipped) || !equipped ||
            SDL_memcmp(snapshot->actors, expected, sizeof(expected)) || !fdps_session_can_commit_wait(&session)) {
            SDL_SetError("Field equipment: confirmation %u differs from DOSBox-X", i + 1);
            goto done;
        }
    }
    if (!fdps_session_equip_field_item(&session, 2, &equipped) || equipped) goto done;
    fdps_session_cancel_route(&session);
    ok = !SDL_memcmp(snapshot->actors, expected, sizeof(expected)) ||
         SDL_SetError("Field equipment: rejection or movement cancellation changed the original actor table");
    if (ok) printf("Field equipment: weapon change, second confirmation and rejection match %zu DOSBox-X actor bytes\n", sizeof(expected));
done:
    fdps_session_close(&session);
    return ok;
}

static bool match_field_give(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_saved_unit expected[52], before[52];
    bool full, ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !fdps_session_move_cursor(&session, 1, 0) || !fdps_session_move_cursor(&session, 1, 0) ||
        !fdps_session_begin_field_route(&session)) goto done;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    SDL_memcpy(before, snapshot->actors, sizeof(before));
    if (snapshot->header.stage != 27 || snapshot->header.actor_count != 52 || !fdps_session_field_can_give(&session) ||
        fdps_session_begin_field_give(&session, 6) || !fdps_session_begin_field_give(&session, 0) ||
        fdps_session_target_count(&session) != 4 || fdps_session_select_target(&session, 12, 18) ||
        fdps_session_field_give_recipient(&session, &full) != &snapshot->actors[1] || !full ||
        fdps_session_commit_field_give(&session, -1) || fdps_session_commit_field_give(&session, 8)) {
        SDL_SetError("Field transfer: sender, first recipient or full bag differs from DOSBox-X");
        goto done;
    }
    fdps_session_cancel_targets(&session);
    if (fdps_session_field_gave_item(&session) || fdps_session_finish_field_give(&session) ||
        SDL_memcmp(before, snapshot->actors, sizeof(before)) || !fdps_session_can_commit_wait(&session) ||
        !fdps_session_begin_field_give(&session, 0) || !fdps_session_commit_field_give(&session, 1) ||
        !read_reward_sample(directory, "EXCHANGE", "-ACTORS", expected, sizeof(expected)) ||
        SDL_memcmp(expected, snapshot->actors, sizeof(expected)) || !fdps_session_field_gave_item(&session)) {
        SDL_SetError("Field transfer: cancelled or completed exchange differs from DOSBox-X");
        goto done;
    }
    fdps_session_cancel_route(&session);
    if (!fdps_session_field_gave_item(&session) || fdps_session_move_field_cursor(&session, 1, 0) ||
        fdps_session_can_save(&session, 0) || SDL_memcmp(expected, snapshot->actors, sizeof(expected))) {
        SDL_SetError("Field transfer: committed exchange must keep its landing until the action ends");
        goto done;
    }
    if (!fdps_session_begin_field_give(&session, 0) || !fdps_session_select_target(&session, 11, 18) ||
        fdps_session_field_give_recipient(&session, &full) != &snapshot->actors[2] || full ||
        fdps_session_commit_field_give(&session, 0) || !fdps_session_commit_field_give(&session, -1) ||
        !read_reward_sample(directory, "GIVEN", "-ACTORS", expected, sizeof(expected)) ||
        SDL_memcmp(expected, snapshot->actors, sizeof(expected)) || !fdps_session_can_commit_wait(&session) ||
        !fdps_session_finish_field_give(&session) || session.route ||
        !read_reward_sample(directory, "AFTER", "-ACTORS", expected, sizeof(expected)) ||
        SDL_memcmp(expected, snapshot->actors, sizeof(expected))) {
        SDL_SetError("Field transfer: free-slot item, equipment stats or final action differs from DOSBox-X");
        goto done;
    }
    printf("Field transfer: cancellation, exchange, free slot and action match three DOSBox-X tables of %zu bytes\n", sizeof(expected));
    ok = true;
done:
    fdps_session_close(&session);
    return ok;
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
             fdps_session_prepare_victory(&session, &victory, NULL);
    }
    const fdps_saved_cell camera = session.active.snapshot.header.camera;
    fdps_opening *script = ok ? fdps_opening_begin_victory(disc, &victory, camera.x * FDPS_TILE_PREVIEW_SIDE,
                                                          camera.y * FDPS_TILE_PREVIEW_SIDE, false) : NULL;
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

/* 槽 21 交回时为第 758 拍。以这一拍为起点，绘制过程中每 40 ms 读取下一拍。 */
static unsigned last_enemy_walk_clock(void *userdata, unsigned raster_us) {
    const unsigned start = *(const unsigned *)userdata;
    return 758 + (start + raster_us) / 40000;
}

/* sub_126B0 / sub_127C0：首战第 4 回合，前四个敌军已移动，后五个均原地追击两次。 */
static bool match_first_round_pursuit(fdps_session *session, fdps_opening_scene *scene,
                                      const char *directory, uint8_t *pixels) {
    /* DOSBox-X 20000 cycles，enemy-action-timing 中首次 plan-route 到 wait，含按格距回退。 */
    static const unsigned original_us[] = {27972, 34025, 31359, 34679, 34449};
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    fdps_saved_unit committed[23];
    if (snapshot->header.stage != 0 || snapshot->header.turn != 4 ||
        snapshot->header.actor_count != SDL_arraysize(committed) ||
        !read_reward_sample(directory, "END-ROUND", "-ACTORS", committed, sizeof(committed))) return false;
    SDL_memcpy(snapshot->actors, committed, 9 * sizeof(*committed));
    for (unsigned i = 9; i < 9 + SDL_arraysize(original_us); ++i) {
        const fdps_saved_cell *path;
        uint64_t score;
        if (!fdps_session_begin_field_ai(session, i, false, &score) ||
            fdps_session_route_cells(session, &path) != 1 || fdps_session_target_count(session) ||
            SDL_memcmp(path, &committed[i].cell, sizeof(*path)))
            return SDL_SetError("First-round pursuit %u moved or selected an attack", i);
        const uint64_t pursuit = fdps_session_take_field_pursuit_work(session) / 1000;
        const unsigned expected = original_us[i - 9];
        /* 邻格耗时为估算值。两次追击总误差须小于一次清图（720 格约 470 微秒）。 */
        if (!score || fdps_session_take_field_pursuit_work(session) ||
            pursuit + 470 <= expected || pursuit >= expected + 470)
            return SDL_SetError("First-round pursuit %u: expected %u us, got %" PRIu64 " us", i, expected, pursuit);
        fdps_session_cancel_route(session);
        snapshot->actors[i].flags |= FDPS_SAVED_UNIT_ACTED;
    }
    /* 用交接记录复原已走完的槽位，最后一个敌人仍在读档时的起点。 */
    SDL_memcpy(snapshot->actors, committed, 22 * sizeof(*committed));
    for (unsigned i = 1; i < 22; ++i) snapshot->actors[i].flags |= FDPS_SAVED_UNIT_ACTED;
    const fdps_saved_cell *path;
    uint64_t work;
    if (!fdps_session_begin_field_ai(session, 22, false, &work) ||
        fdps_session_route_cells(session, &path) != 2 || SDL_memcmp(path, &committed[22].cell, sizeof(*path)))
        return SDL_SetError("Last first-round pursuit missed its single southward step");
    unsigned start = (unsigned)((work + fdps_session_take_field_pursuit_work(session)) / 1000);
    fdps_field_view walk = {.mode = FDPS_FIELD_WALK, .camera_x = 264, .camera_y = 48,
                            .walking = &snapshot->actors[22], .walking_cell = path[1], .substep = 1, .measured_raster = true};
    fdps_opening_frame_time time = {759, 7, true};
    fdps_opening_scene_restore_time(scene, time, 755, 757);
    unsigned duration;
    if (!fdps_opening_scene_draw_field_timed(scene, session, &walk, &time, last_enemy_walk_clock, &start,
                                             &duration, pixels)) return false;
    /* first-round-late-pursuit：前一单位交回到首次移动重绘约 61.39 ms，绘制约 23.39 ms。
     * 从绘制第一个影子到最后一个小像，均已进入下一拍，步态只前进一次。 */
    if (time.actor_steps != 8 || start < 61000 || start > 61800 || duration < 23000 || duration > 23800)
        return SDL_SetError("Last enemy walk: start %u us, raster %u us, actor step %u", start, duration, time.actor_steps);
    fdps_session_cancel_route(session);
    SDL_memcpy(snapshot->actors, committed, sizeof(committed));
    printf("First-round pursuit: 5 stationary units, last enemy starts at %u us with one pose change\n", start);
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
        !match_first_round_pursuit(&session, scene, directory, pixels) ||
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
    const fdps_opening_view start = {&session.active, field.camera_x, field.camera_y, 216, 72, NULL};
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
             fdps_opening_scene_common_dialogue(scene, replies[i].fragment, 0, false, NULL);
        if (!ok) break;
        fdps_opening_scene_draw_reply(scene, 150, pixels);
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
        !fdps_opening_scene_common_dialogue(scene, 490, 0, false, NULL) ||
        !read_vga_sample(directory, "march-background", dac, background)) goto done;
    const fdps_opening_view view = {state, (int)SDL_Swap32LE(before[7]), (int)SDL_Swap32LE(before[6]),
                                   header->cursor.x * TILE, header->cursor.y * TILE, NULL};
    const unsigned actor_steps = 25u * SDL_Swap32LE(terrain[2]) + SDL_Swap32LE(before[21]);
    const fdps_opening_frame_time time = {SDL_Swap32LE(before[39]), actor_steps, SDL_Swap32LE(terrain[0]) != 0};
    if (!fdps_opening_scene_draw_resume(scene, state, time.clock, NULL, NULL, FDPS_RESUME_MAP, NULL, pixels)) goto done;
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
                                       FDPS_RESUME_MAP, NULL, pixels)) return false;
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
        fdps_session_commit_fallen_result(&session, &events[0]))
        return SDL_SetError("Final victory event must wait for removal of the target");
    SDL_ClearError();
    const unsigned slot = events[0].source;
    fdps_session_remove_field_fallen(&session, &slot, 1);
    if (fdps_session_field_outcome(&session) != FDPS_FIELD_UNRESOLVED ||
        !fdps_session_commit_fallen_result(&session, &events[0]) ||
        fdps_session_field_outcome(&session) != FDPS_FIELD_WON)
        return SDL_SetError("Original final victory gate differs");
    if (!read_reward_sample(directory, "LAST-STRIKE-RESULT", "-ACTORS", session.active.snapshot.actors,
                            snapshot->header.actor_count * sizeof(*snapshot->actors))) return false;
    if (fdps_save_unit_hp(target) || !(target->flags & FDPS_SAVED_UNIT_ABSENT))
        return SDL_SetError("Original final target survived the strike");
    fdps_session_clear_enemy_hp(&session.active.snapshot);
    if (!fdps_session_prepare_victory(&session, snapshot, NULL)) return false;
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
    for (unsigned pose = 0; pose < 3; ++pose) {
        static const unsigned last_actor_us[] = {30753, 30557, 30745};
        field_clock_recording held = {.count = LAYERS + 2 * ACTORS};
        for (size_t i = 0; i < held.count; ++i) held.ticks[i] = SDL_Swap32LE(CLOCK);
        const fdps_opening_frame_time fixed = {.clock = CLOCK, .actor_steps = 4 * pose};
        fdps_opening_scene_restore_time(scene, fixed, CLOCK, CLOCK);
        if (!fdps_opening_scene_draw_dialogue_timed(scene, view, CLOCK, 0, FDPS_OPENING_DIALOGUE_TEXT,
                read_recorded_field_clock, &held, NULL, pixels) || held.used != held.count) return false;
        if (held.raster_us[LAYERS] != 27493 || held.raster_us[held.count - 1] != last_actor_us[pose])
            return SDL_SetError("WIN29 page 24 pose %u: first shadow %u us, last actor %u us",
                                pose, held.raster_us[LAYERS], held.raster_us[held.count - 1]);
    }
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
    fdps_opening *script = fdps_opening_begin_victory(disc, &snapshot, 144, 48, false);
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
            const fdps_opening_view view = {&session.active, field.camera_x, field.camera_y, field.cursor_x, field.cursor_y, NULL};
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
    if (!fdps_opening_scene_common_dialogue(scene, item ? 486 : 489, snapshot->actors[0].icon_id, false, &values)) goto done;
    const fdps_opening_view view = {&session.active, (int)SDL_Swap32LE(camera_x), (int)SDL_Swap32LE(camera_y), 0, 0, NULL};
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
    if (!fdps_session_apply_field_item_result(&session, FDPS_FIELD_CURE_HP, &amount) ||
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
    if (!fdps_session_apply_field_item_result(&session, FDPS_FIELD_CURE_HP, &amount) || !fdps_session_commit_field_cure(&session) ||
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

static bool match_map02_player_arrival(fdps_disc *disc, const char *save) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_field_event_action event;
    bool restored_hp, ok = false;
    unsigned chest_actor;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK)
        goto done;

    /* sub_2D2D0 @0x2d2d0 只检查进入的格。领队的起点也是伏兵格，原地待机不会分派。 */
    if (!fdps_session_move_cursor(&session, -1, 0) || !fdps_session_begin_field_route(&session) ||
        fdps_session_route_cells(&session, NULL) != 1 || !fdps_session_field_walk_event(&session, &event) ||
        event.code != FDPS_FIELD_EVENT_DONE || !fdps_session_commit_player_field_wait(&session, &restored_hp, &chest_actor) ||
        chest_actor || !fdps_session_begin_field_landing(&session, 0, event.code, &event) ||
        event.code != FDPS_FIELD_EVENT_DONE || snapshot->terrain_state[16] || snapshot->header.actor_count != 5) {
        SDL_SetError("MAP02 waiting in place triggered the original movement event");
        goto done;
    }

    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK ||
        !fdps_session_move_cursor(&session, -1, 0) || !fdps_session_begin_field_route(&session) ||
        !fdps_session_move_cursor(&session, -2, 0) || !fdps_session_field_walk_event(&session, &event)) goto done;
    const fdps_saved_cell *cells;
    if (fdps_session_route_cells(&session, &cells) != 3 || cells[0].x != 23 || cells[1].x != 24 ||
        cells[2].x != 25 || cells[0].y != 16 || cells[1].y != 16 || cells[2].y != 16 ||
        event.code != FDPS_FIELD_EVENT_ARRIVAL_REINFORCEMENT || snapshot->terrain_state[16] ||
        snapshot->header.actor_count != 5) {
        SDL_SetError("MAP02 did not queue the event in the middle of the uncommitted route");
        goto done;
    }
    fdps_session_cancel_route(&session);
    if (!fdps_session_field_walk_event(&session, &event) || event.code != FDPS_FIELD_EVENT_DONE ||
        snapshot->actors[0].cell.x != 25 || snapshot->actors[0].cell.y != 16 ||
        (snapshot->actors[0].flags & FDPS_SAVED_UNIT_ACTED) || snapshot->terrain_state[16] || snapshot->header.actor_count != 5) {
        SDL_SetError("Canceled MAP02 route changed the player or the reinforcement state");
        goto done;
    }

    if (!fdps_session_begin_field_route(&session) || !fdps_session_move_cursor(&session, -2, 0) ||
        !fdps_session_field_walk_event(&session, &event) ||
        !fdps_session_commit_player_field_wait(&session, &restored_hp, &chest_actor) || chest_actor ||
        snapshot->actors[0].cell.x != 23 || snapshot->actors[0].cell.y != 16 || snapshot->terrain_state[16] ||
        !(snapshot->actors[0].flags & FDPS_SAVED_UNIT_ACTED) ||
        !fdps_session_begin_field_landing(&session, 0, event.code, &event) ||
        event.code != FDPS_FIELD_EVENT_ARRIVAL_REINFORCEMENT || event.fragment != 18 || event.group != 1 ||
        !snapshot->terrain_state[16] || snapshot->header.actor_count != 5 ||
        !fdps_session_continue_field_event(&session, &event) || snapshot->header.actor_count != 10) {
        SDL_SetError("MAP02 player wait must start the ambush before reinforcing at the last dialogue acknowledgement");
        goto done;
    }

    if (!fdps_session_move_cursor(&session, 1, 2) || !fdps_session_begin_field_route(&session) ||
        !fdps_session_move_cursor(&session, 1, 0) || !fdps_session_field_walk_event(&session, &event) ||
        event.code != FDPS_FIELD_EVENT_ARRIVAL_REINFORCEMENT ||
        !fdps_session_commit_player_field_wait(&session, &restored_hp, &chest_actor) || chest_actor ||
        !fdps_session_begin_field_landing(&session, 1, event.code, &event) || event.fragment || event.group ||
        snapshot->terrain_state[16] != 1 || snapshot->header.actor_count != 10 ||
        snapshot->header.turn != 3) {
        SDL_SetError("A second committed player move repeated the MAP02 ambush");
        goto done;
    }
    puts("Original MAP02 player arrival: intermediate cell, canceled route, stationary wait and one-shot reinforcements checked");
    ok = true;
done:
    fdps_session_close(&session);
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
    const fdps_opening_view view = {state, 120, 72, 144, 144, NULL};
    fdps_media_program program;
    if (!fdps_media_load_program(session->disc, &program) ||
        !fdps_opening_scene_common_dialogue(scene, 490, 0, false, NULL)) return false;
    for (size_t i = 0; i < SDL_arraysize(cases); ++i) {
        uint8_t background[VGA_W * VGA_H], pixels[sizeof(background)], expected[sizeof(background)];
        uint8_t dac[VGA_PALETTE_SIZE], original_dac[sizeof(dac)];
        const fdps_opening_frame_time frame = {.clock = cases[i].clock, .actor_steps = cases[i].actor_steps};
        if (!fdps_opening_scene_draw_resume(scene, state, frame.clock, NULL, NULL, FDPS_RESUME_MAP, NULL, background) ||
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

static bool match_stage28_mode10(fdps_session *session) {
    fdps_saved_unit *actors = session->active.snapshot.actors;
    fdps_field_event_action arrival;
    fdps_field_cure item;
    const fdps_saved_cell *path;
    for (unsigned slot = 90; slot <= 91; ++slot) {
        const unsigned x = actors[slot].cell.x;
        const fdps_saved_unit original = actors[slot];
        /* sub_13040 后无直线目标，sub_126B0 选队长 (5,19)，两格向南。 */
        if (!fdps_session_begin_field_ai(session, slot, false, NULL) ||
            fdps_session_route_cells(session, &path) != 3 ||
            path[0].x != x || path[0].y != 5 || path[1].x != x || path[1].y != 4 ||
            fdps_session_field_cure(session, &item) || fdps_session_target_count(session) ||
            !fdps_session_commit_field_ai_wait(session, &arrival) ||
            actors[slot].cell.x != x || actors[slot].cell.y != 5 || !(actors[slot].flags & FDPS_SAVED_UNIT_ACTED))
            return SDL_SetError("MAP28 mode 10 did not pursue from slot %u", slot);
        actors[slot] = original;
    }

    /* 同一张原版图与队伍，把前两名队员放入 199 号道具的射线内。 */
    actors[0].cell = (fdps_saved_cell){10, 4};
    actors[1].cell = (fdps_saved_cell){10, 5};
    session->field_random_state = UINT32_C(0x12345678);
    unsigned amounts[FDPS_SAVE_ACTOR_CAPACITY];
    const fdps_saved_item retained = actors[90].items[0];
    if (!fdps_session_begin_field_ai(session, 90, false, NULL) || !fdps_session_field_cure(session, &item) ||
        item.id != 199 || item.kind != FDPS_FIELD_RAY_DAMAGE || item.count != 2 || item.targets[0] != 0 || item.targets[1] != 1 ||
        item.ray_end.x != 10 || item.ray_end.y != 17 ||
        !fdps_session_apply_damage_item(session, amounts) || !fdps_session_settle_damage_item(session) ||
        !fdps_session_commit_field_cure(session) || !session->field_ai_after_item ||
        (actors[90].flags & FDPS_SAVED_UNIT_ACTED) || actors[90].items[0].id != retained.id ||
        actors[90].items[0].flags != retained.flags)
        return SDL_SetError("MAP28 mode 10 did not commit the reusable ray before its next action");
    const fdps_saved_unit *attacker, *defender;
    /* sub_28460 两次取数后，sub_12230 从原地选刚受伤的队员 1。 */
    if (session->field_random_state != UINT32_C(0x6f47bdb6) || amounts[0] != 278 || amounts[1] != 296 ||
        fdps_save_unit_hp(&actors[0]) != 593 || fdps_save_unit_hp(&actors[1]) != 287 ||
        !fdps_session_continue_field_ai(session, NULL) || session->field_ai_after_item ||
        fdps_session_field_cure(session, &item) || !fdps_session_target_pair(session, &attacker, &defender) ||
        attacker != &actors[90] || defender != &actors[1] ||
        fdps_session_route_cells(session, &path) != 1 || path[0].x != 10 || path[0].y != 3)
        return SDL_SetError("MAP28 mode 10 did not select its physical follow-up from the post-ray state");
    fdps_session_cancel_route(session);
    puts("Original MAP28 mode 10: two real pursuit routes, reusable multi-target ray, and same-unit physical follow-up.");
    return true;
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
    if (code == 46 && !match_stage28_mode10(&session)) goto done;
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
    if (!fdps_session_begin_field_landing(session, mover, FDPS_FIELD_EVENT_DONE, &action)) return false;
    /* sub_37CD0 @0x37cd0 拒绝第一次交换后直接返回。用不同于基础重算值的攻击力检查没有额外写回。 */
    uint8_t attack = snapshot->actors[mover].attack_le[0];
    snapshot->actors[mover].attack_le[0] ^= 1;
    unsigned choices = 0, last_fragment = 0;
    while (action.landing) {
        if (action.fragment) last_fragment = action.fragment;
        if (action.choice_step) {
            ++choices;
            if (!fdps_session_answer_field_landing(&action, true)) return false;
        }
        if (!fdps_session_continue_field_event(session, &action)) return false;
    }
    if (snapshot->actors[mover].attack_le[0] != (attack ^ 1))
        return SDL_SetError("Landing refusal recalculated attack");
    snapshot->actors[mover].attack_le[0] = attack;
    if (choices != 1 || last_fragment != refused_fragment || fdps_session_funds(session) != funds ||
        snapshot->terrain_state[latch] != 1 ||
        !fdps_session_begin_field_landing(session, mover, FDPS_FIELD_EVENT_DONE, &action) || action.landing)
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
            !fdps_session_begin_field_landing(&session, mover, FDPS_FIELD_EVENT_DONE, &action)) goto done;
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

static bool march_party_to_cell(fdps_session *session, fdps_saved_cell destination) {
    const fdps_active_snapshot *snapshot = &session->active.snapshot;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        if (!fdps_session_field_actor_ready(session, i, FDPS_PLAYER_SIDE) || snapshot->actors[i].flags & 4u)
            continue;
        if (!fdps_session_begin_field_march(session, i, destination, NULL)) return false;
        const fdps_saved_cell *path;
        if (fdps_session_route_cells(session, &path) > 1) {
            const uint8_t facing = path[0].x != path[1].x ? (path[0].x > path[1].x ? 3 : 1) :
                                                           (path[0].y > path[1].y ? 0 : 2);
            fdps_session_face_route_actor(session, facing);
        }
        fdps_field_event_action moved;
        if (!fdps_session_commit_field_march(session, &moved) || moved.code != FDPS_FIELD_EVENT_DONE) return false;
    }
    return true;
}

/* sub_3A710 @0x3a710 在对白 27 前写败北，在对白 35 关闭后才写胜利。 */
static bool match_stage7_results(const char *file) {
    fdps_session session = {0};
    fdps_active_snapshot *battle = &session.active.snapshot;
    if (!fdps_save_load_active(file, battle) || battle->header.stage != 7 ||
        battle->header.turn != 4 || battle->header.actor_count != 20) return SDL_SetError("Expected MAP07 turn 4");
    const fdps_active_snapshot initial = *battle;
    const uint8_t rescued_counts[] = {0, 1, 255};
    for (unsigned turn = 3; turn <= 4; ++turn)
        for (unsigned gone = 0; gone < 64; ++gone)
            for (unsigned n = 0; n < SDL_arraysize(rescued_counts); ++n)
                for (unsigned prior = 0; prior < 3; ++prior) {
                    *battle = initial;
                    battle->header.turn = (uint8_t)turn;
                    battle->terrain_state[17] = rescued_counts[n];
                    const unsigned slots[] = {15, 16, 17, 18, 0, 19};
                    for (unsigned i = 0; i < SDL_arraysize(slots); ++i) {
                        fdps_saved_unit *unit = &battle->actors[slots[i]];
                        unit->flags = (uint8_t)((unit->flags & ~FDPS_SAVED_UNIT_ABSENT) | ((gone >> i) & 1u));
                    }
                    const fdps_active_snapshot before = *battle;
                    session.field_event_defeat = prior == 1;
                    session.field_victory = prior == 2;
                    session.victory_dialogue = (fdps_field_story){0};
                    bool failed = prior == 1 || (gone & 16) || (turn >= 4 && (gone & 32));
                    const bool last = (gone & 15) == 15;
                    const bool farewell = last && rescued_counts[n];
                    if (last && !farewell) failed = true;
                    const bool won = prior == 2 && !failed;
                    const fdps_field_outcome expected = last ? (farewell ? FDPS_FIELD_VICTORY_DIALOGUE : FDPS_FIELD_ALLY_FALLEN) :
                        failed ? FDPS_FIELD_DEFEATED_BY_EVENT : won ? FDPS_FIELD_WON : FDPS_FIELD_UNRESOLVED;
                    uint8_t fragment;
                    fdps_field_outcome result;
                    if (fdps_session_query_field_outcome(&session, &fragment) != expected ||
                        session.field_event_defeat != (prior == 1) || session.field_victory != (prior == 2) ||
                        !fdps_session_check_field_outcome(&session, &result, &fragment) || result != expected ||
                        fragment != (last ? (farewell ? 35 : 27) : 0) ||
                        session.field_event_defeat != failed || session.field_victory != won ||
                        (farewell && (!fdps_session_finish_victory_dialogue(&session, 35) || session.field_event_defeat ||
                                      !session.field_victory || fdps_session_field_outcome(&session) != FDPS_FIELD_WON)) ||
                        SDL_memcmp(battle, &before, sizeof(before)))
                        return SDL_SetError("Stage 7 result: turn %u, absent mask %u, rescued %u, prior %u",
                                            turn, gone, rescued_counts[n], prior);
                }
    puts("Stage 7: 1152 rescue outcomes, dialogue latches and unchanged snapshots match");
    return true;
}

/* sub_37600 @0x37600 先计数再对话，在赠礼对白返回之后写入物品并让最后一名友军撤离。 */
static bool match_rescue_departure(fdps_disc *disc, const char *save, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    bool ok = false;
    if (!fdps_session_begin_load(&session, save, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK)
        goto done;
    if (snapshot->header.stage != 7 || snapshot->header.turn != 3 || snapshot->header.actor_count != 20 ||
        snapshot->terrain_state[17] != 3 || snapshot->actors[19].character_id != 2) {
        SDL_SetError("Expected original MAP07 last rescue fixture");
        goto done;
    }
    uint8_t expected_state[sizeof(snapshot->terrain_state)];
    SDL_memcpy(expected_state, snapshot->terrain_state, sizeof(expected_state));
    expected_state[17] = 4;
    if (!march_party_to_cell(&session, (fdps_saved_cell){6, 4}) ||
        !fdps_session_begin_field_ai(&session, 15, false, NULL)) goto done;
    const fdps_saved_cell *path;
    if (fdps_session_route_cells(&session, &path) != 2 || path[0].x != 23 || path[0].y != 5 ||
        path[1].x != 23 || path[1].y != 6) {
        SDL_SetError("Fourth MAP07 ally did not march to the exit");
        goto done;
    }
    fdps_session_face_route_actor(&session, 2);
    fdps_field_event_action action;
    const fdps_saved_item *gift = &snapshot->actors[19].items[2];
    if (!fdps_session_commit_field_ai_wait(&session, &action) || (unsigned)action.code != 13 ||
        action.fragment != 28 || SDL_memcmp(expected_state, snapshot->terrain_state, sizeof(expected_state)) ||
        !fdps_session_continue_field_event(&session, &action) || action.fragment != 32 ||
        snapshot->actors[15].flags != FDPS_SAVED_UNIT_ACTED || gift->flags != FDPS_SAVED_ITEM_EMPTY ||
        !fdps_session_continue_field_event(&session, &action) || action.fragment ||
        snapshot->actors[15].flags != FDPS_SAVED_UNIT_ABSENT || gift->flags || gift->id != 221) {
        SDL_SetError("MAP07 last rescuer or gift diverged before the objective dialogue");
        goto done;
    }
    size_t compared = 0;
    uint8_t fragment;
    fdps_field_outcome outcome;
    if (!match_turn_event_actors(directory, "RESCUE", snapshot, 20, 20, &compared) ||
        !fdps_session_check_field_outcome(&session, &outcome, &fragment) ||
        outcome != FDPS_FIELD_VICTORY_DIALOGUE || fragment != 35 || session.field_victory || session.field_event_defeat ||
        fdps_session_finish_victory_dialogue(&session, 32) || session.field_victory ||
        !fdps_session_finish_victory_dialogue(&session, 35) || fdps_session_field_outcome(&session) != FDPS_FIELD_WON)
        goto done;
    printf("Original MAP07 last rescue: fragments 28, 32 and 35, item 221, %zu actor bytes match\n", compared);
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
        if (!march_party_to_cell(&session, destination)) goto done;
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
                                   tile * snapshot->header.camera.y, tile * goal.x, tile * goal.y, NULL};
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
    fdps_save_clear_actions(&session->active.snapshot);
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
    if (cases[i].event == FDPS_FIELD_EVENT_REINFORCE_CHAIN &&
        (!match_map02_march_arrival(&session, directory) || !match_map02_player_arrival(disc, save)))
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
                                        header.cursor.x * TILE, header.cursor.y * TILE, NULL};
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

/* 按营业清单的实际读取入口导出顺序、类别与售价，由独立归档解码器逐项对照。 */
static bool print_village_stock(const fdps_disc *disc) {
    for (unsigned stage = 0; stage < 30; ++stage) {
        for (unsigned group = 0; group < FDPS_SHOP_COUNT; ++group) {
            fdps_village_stock stock;
            if (!fdps_resume_read_village_stock(disc, stage, group, &stock)) return false;
            printf("%u %u", stage, group);
            for (unsigned i = 0; i < stock.count; ++i)
                printf(" %u/%u/%u", (unsigned)stock.ids[i], (unsigned)stock.items[i].type, (unsigned)stock.items[i].price);
            putchar('\n');
        }
    }
    return true;
}

/* sub_31210 @0x31210 进入村庄，sub_1FF60 @0x1ff60 按各店片段中的 0xfffd 等待翻页。 */
static bool match_village_talk(const fdps_disc *disc) {
    fdps_opening_scene *scene = fdps_opening_scene_create(disc);
    uint8_t pixels[VGA_W * VGA_H];
    unsigned fragments = 0, pages = 0;
    bool ok = scene && fdps_opening_scene_load_village(scene);
    for (unsigned stage = 0; ok && stage < FDPS_CAMPAIGN_STAGE_COUNT; ++stage) {
        if (fdps_session_chapter_entry(stage, true) != FDPS_CHAPTER_VILLAGE) continue;
        for (unsigned group = 0; ok && group <= FDPS_VILLAGE_TAVERN; ++group) {
            ok = fdps_opening_scene_shop_talk(scene, stage, group);
            if (!ok) break;
            ++fragments;
            fdps_opening_page_result page = FDPS_OPENING_PAGE_ERROR;
            while (ok && (page = fdps_opening_scene_next_shop_page(scene)) == FDPS_OPENING_PAGE_READY) {
                SDL_zeroa(pixels);
                ok = fdps_opening_scene_draw_shop_page(scene, pages, pixels);
                ++pages;
            }
            ok = ok && page == FDPS_OPENING_PAGE_DONE;
        }
    }
    fdps_opening_scene_close(scene);
    if (!ok) return false;
    if (fragments != 110 || pages != 169)
        return SDL_SetError("Original village talk: expected 110 fragments and 169 pages, got %u and %u", fragments, pages);
    printf("Original village talk: %u fragments and %u pages render across all 22 village chapters\n", fragments, pages);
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
    /* sub_33B80 @0x33dd9 对零差价走退款分支；原价 750 的防具可与原价 1000 的防具等价换购。 */
    fdps_active_snapshot even = party;
    for (unsigned slot = 0; slot < FDPS_SAVED_ITEM_SLOTS; ++slot)
        even.roster[0].items[slot] = (fdps_saved_item){.id = 180};
    even.roster[0].items[1] = (fdps_saved_item){.flags = FDPS_SAVED_ITEM_EQUIPPED, .id = 120};
    SDL_zeroa(even.header.funds_le);
    int even_price;
    const fdps_active_snapshot before_exchange = even;
    if (fdps_session_village_trade(disc, &even, 0, 118, false, true, false, &even_price) != FDPS_VILLAGE_TRADE_READY ||
        even_price || SDL_memcmp(&even, &before_exchange, sizeof(even)) ||
        fdps_session_village_trade(disc, &even, 0, 118, false, false, true, &even_price) != FDPS_VILLAGE_TRADE_FULL ||
        SDL_memcmp(&even, &before_exchange, sizeof(even)) ||
        fdps_session_village_trade(disc, &even, 0, 118, false, true, true, &even_price) != FDPS_VILLAGE_TRADE_READY ||
        even_price || fdps_session_village_funds(&even) || even.roster[0].items[7].id != 118 ||
        even.roster[0].items[7].flags != FDPS_SAVED_ITEM_EQUIPPED)
        return SDL_SetError("Full-bag even exchange at zero funds differs from sub_33B80");
    for (unsigned slot = 0; slot < 7; ++slot)
        if (even.roster[0].items[slot].id != 180 || even.roster[0].items[slot].flags)
            return SDL_SetError("Even exchange changed the remaining inventory");
    even.roster[0].items[7].flags = FDPS_SAVED_ITEM_EMPTY;
    even.header.funds_le[0] = 30;
    if (fdps_session_village_trade(disc, &even, 0, 180, false, false, true, &even_price) != FDPS_VILLAGE_TRADE_READY ||
        even_price != 30 || fdps_session_village_funds(&even) || even.roster[0].items[7].id != 180 ||
        even.roster[0].items[7].flags)
        return SDL_SetError("Spending the exact balance did not complete the purchase");
    /* sub_36AF0 对满栏者继续扫描，也在第 23 关起跳过名册下标 3。 */
    for (unsigned stage = 22; stage <= 23; ++stage) {
        fdps_active_snapshot gift = {.header = {.stage = (uint8_t)stage, .roster_count = 5}};
        for (unsigned member = 1; member < 5; ++member)
            gift.roster[member].items[2] = (fdps_saved_item){.flags = FDPS_SAVED_ITEM_EMPTY, .id = 17};
        fdps_active_snapshot expected = gift;
        for (unsigned member = 1; member < 5; ++member)
            if (member != 3 || stage == 22) expected.roster[member].items[2] = (fdps_saved_item){.id = 180};
        if (!fdps_session_village_gift(&gift, 180, 23, 3) || SDL_memcmp(&gift, &expected, sizeof(gift)))
            return SDL_SetError("Original village gift changed an ineligible slot at stage %u", stage);
    }
    return match_village_talk(disc);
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

/* sub_345A0 @0x345a0 完成后的原版酒馆槽包含转职等级、六项成长和实际消耗的道具。 */
static bool match_church_rank_slots(fdps_disc *disc, const char *input_path, const char *saved_path) {
    fdps_manual_slot input, saved;
    if (!fdps_save_load_manual(input_path, 3, &input) || !fdps_save_load_manual(saved_path, 1, &saved)) return false;
    if (input.header.roster_count != 1 || SDL_memcmp(&input.header, &saved.header, sizeof(saved.header)) != 0)
        return SDL_SetError("Original church slot headers differ");
    fdps_saved_unit promoted;
    if (!fdps_resume_project_church_rank(disc, &input.roster[0], &promoted)) return false;
    if (SDL_memcmp(&promoted, &saved.roster[0], sizeof(promoted)) != 0)
        return SDL_SetError("Church promotion differs from original slot 1 in %s", saved_path);
    printf("Original church slot 1: level %u, class %u, icon %u, %zu unit bytes exact\n",
           (unsigned)promoted.level, (unsigned)promoted.class_id, (unsigned)promoted.icon_id, sizeof(promoted));
    return true;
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

typedef struct {
    unsigned map, fragment, pages;
} expected_dialogue;

static bool check_script_pages_with_actions(fdps_opening *script, fdps_opening_scene *scene, const expected_dialogue *expected,
                                            size_t count, unsigned room, fdps_session *owner) {
    const bool check_turns = owner && owner->active.snapshot.header.stage == 27;
    unsigned turn_frames = 0;
    size_t dialogues = 0;
    for (unsigned i = 0; i < 20000; ++i) {
        fdps_opening_step step;
        if (!fdps_opening_next(script, &step)) return false;
        if (step.kind == FDPS_OPENING_FINISHED) {
            if (check_turns && turn_frames != 50)
                return SDL_SetError("ICON28 script composed %u of 50 turning frames", turn_frames);
            return dialogues == count || SDL_SetError("Script ended after %zu of %zu dialogue fragments", dialogues, count);
        }
        if (step.kind == FDPS_OPENING_ITEM) {
            fdps_opening_step pending;
            if (!owner || !fdps_opening_next(script, &pending) || pending.kind != FDPS_OPENING_ITEM ||
                !fdps_opening_resolve_item(script, owner) || fdps_opening_resolve_item(script, owner)) return false;
        }
        if (check_turns && step.kind == FDPS_OPENING_FRAME &&
            (step.script_offset == 0x99 || step.script_offset == 0xae)) {
            /* ICON28 从 @0x221a8 到 @0x2bee4 实测 25.14–25.42 ms，扣除回扫前约 260 µs。 */
            const fdps_opening_view view = fdps_opening_current(script);
            unsigned clock = i, ready_us;
            uint8_t pixels[VGA_W * VGA_H];
            if (!fdps_opening_scene_draw_focus_timed(scene, view, clock, false, -1, read_fixed_sample_clock,
                                                      &clock, pixels, &ready_us)) return false;
            if (ready_us < 24800 || ready_us > 25250)
                return SDL_SetError("ICON28 turning scene at %#zx composed in %u us", step.script_offset, ready_us);
            ++turn_frames;
        }
        if (step.kind != FDPS_OPENING_DIALOGUE) continue;
        const fdps_active_snapshot *active = &fdps_opening_current(script).scene->snapshot;
        if (dialogues >= count || active->header.stage != expected[dialogues].map || step.value != expected[dialogues].fragment)
            return SDL_SetError("Unexpected dialogue on map %u, fragment %u", active->header.stage, step.value);
        unsigned map = active->header.stage;
        if (map == 14 && (step.value == 17 || step.value == 10)) {
            const bool after = step.value == 10;
            if (active->header.actor_count != 52 ||
                !!(active->actors[35].flags & FDPS_SAVED_UNIT_ACTED) != after ||
                !!(active->actors[9].flags & FDPS_SAVED_UNIT_ABSENT) != after ||
                fdps_save_unit_hp(&active->actors[9]) != (after ? 0 : 255))
                return SDL_SetError("ICON14 actor flags or HP differ at fragment %u", step.value);
        }
        if (!fdps_opening_scene_dialogue(scene, map, step.value)) return false;
        unsigned pages = 0;
        fdps_opening_page_result page;
        while ((page = fdps_opening_scene_next_page(scene, script, NULL)) == FDPS_OPENING_PAGE_READY) ++pages;
        if (page != FDPS_OPENING_PAGE_DONE) return false;
        if (pages != expected[dialogues].pages) return SDL_SetError("Map %u fragment %u produced %u pages", map, step.value, pages);
        if (room && map == 40 && (step.value == 16 || step.value == 19)) {
            fdps_opening_step pending;
            const bool refused = step.value == 16 ? room != 1 : room == 3;
            if (step.choice_portrait != 122 || !fdps_opening_next(script, &pending) ||
                pending.value != step.value || pending.choice_portrait != step.choice_portrait ||
                !fdps_opening_answer_room(script, refused) || fdps_opening_answer_room(script, refused))
                return SDL_SetError("Map 40 room %u did not wait for one answer at fragment %u", room, step.value);
        } else if (step.choice_portrait)
            return SDL_SetError("Unexpected choice in map %u fragment %u", map, step.value);
        ++dialogues;
    }
    return SDL_SetError("Dialogue script did not finish");
}

static bool check_script_pages(fdps_opening *script, fdps_opening_scene *scene, const expected_dialogue *expected, size_t count) {
    return check_script_pages_with_actions(script, scene, expected, count, 0, NULL);
}

static bool match_story_actors(const fdps_disc *disc, const char *file, const char *recording, unsigned map) {
    fdps_active_snapshot battle;
    const bool chapter = map != 46;
    const unsigned stage = map == 46 ? 5 : map == 52 ? 10 : 7;
    const unsigned count = map == 46 ? 10 : map == 52 ? 19 : 2;
    const unsigned fragment = chapter ? 9 : 10;
    if (!fdps_save_load_active(file, &battle) || battle.header.stage != stage) return false;
    fdps_opening *story = chapter ? fdps_opening_begin_chapter(disc, &battle, stage + 1) :
                                   fdps_opening_begin_victory(disc, &battle, 0, 0, false);
    if (!story) return false;
    bool ok = false;
    fdps_opening_step step;
    while (fdps_opening_next(story, &step) && step.kind != FDPS_OPENING_FINISHED) {
        if (step.kind != FDPS_OPENING_DIALOGUE || step.value != fragment) continue;
        const fdps_active_snapshot *scene = &fdps_opening_current(story).scene->snapshot;
        if (scene->header.stage != map) continue;
        char name[32];
        SDL_snprintf(name, sizeof(name), "MAP%02u-ACTORS", map);
        ok = ((scene->header.actor_count == count) ||
              SDL_SetError("Unexpected story map/actor count at fragment %u", fragment)) &&
             match_units(recording, name, scene->actors, count, false);
        break;
    }
    fdps_opening_close(story);
    if (ok) printf("Map %u, fragment %u: all %u original scene actors matched\n", map, fragment, count);
    return ok;
}

static bool check_stage17_handoff(const fdps_disc *disc, const fdps_active_snapshot *victory, bool alternate) {
    const char *name = alternate ? "WIN17-1.DAT" : "WIN17.DAT";
    fdps_opening *story = fdps_opening_begin_victory(disc, victory, victory->header.camera.x * FDPS_TILE_PREVIEW_SIDE,
                                                    victory->header.camera.y * FDPS_TILE_PREVIEW_SIDE, alternate);
    if (!story) return false;
    fdps_opening_scene *scene = fdps_opening_scene_create(disc);
    const fdps_victory_script *route = fdps_opening_victory_info(story);
    bool ok = scene && ((!SDL_strcmp(route->script, name) && route->next_stage == 18) ||
                        SDL_SetError("Unexpected route from stage 17"));
    const expected_dialogue win = {45, alternate ? 10u : 9u, alternate ? 26u : 19u};
    if (ok) ok = check_script_pages(story, scene, &win, 1);
    fdps_opening *chapter = NULL;
    if (ok) {
        fdps_active_snapshot party = fdps_opening_current(story).scene->snapshot;
        uint16_t costs[FDPS_SAVE_ROSTER_CAPACITY];
        party.header.stage = (uint8_t)route->next_stage;
        ok = fdps_session_village_revive(&party, costs);
        if (ok) chapter = fdps_opening_begin_chapter(disc, &party, party.header.stage);
        const expected_dialogue entry = {18, 9, 6};
        ok = chapter && check_script_pages(chapter, scene, &entry, 1);
    }
    if (ok) {
        const fdps_active_snapshot *battle = &fdps_opening_current(chapter).scene->snapshot;
        ok = (battle->header.stage == 18 && battle->header.turn == 1 && battle->header.actor_count == 54 &&
              battle->header.roster_count == 13 && battle->roster[12].character_id == 11 &&
              battle->header.cursor.x == 11 && battle->header.cursor.y == 6 &&
              !SDL_memcmp(battle->actors[0].items, victory->actors[0].items, sizeof(battle->actors[0].items))) ||
             SDL_SetError("Stage 18 deployment or leader inventory differs after %s", name);
    }
    fdps_opening_close(chapter);
    fdps_opening_scene_close(scene);
    fdps_opening_close(story);
    return ok;
}

/* sub_3A560 @0x3a560 等检查单位 3，sub_3A840 @0x3a840 检查单位 6、7，sub_3A9A0 @0x3a9a0 检查单位 8。
 * sub_3AD10 @0x3ad10 两次检查单位 3，单位 0 的离场位不参与第 16 关的判负。 */
static bool check_protected_units(fdps_session *session, unsigned foe) {
    fdps_saved_unit *units = session->active.snapshot.actors;
    const unsigned stage = session->active.snapshot.header.stage;
    const bool two_allies = stage == 8;
    const unsigned slots[] = {0, foe, two_allies ? 6u : stage == 10 ? 8u : 3u, 7};
    const unsigned count = two_allies ? 4u : 3u;
    uint8_t initial[SDL_arraysize(slots)];
    for (unsigned i = 0; i < count; ++i) initial[i] = units[slots[i]].flags;
    for (unsigned previous = 0; previous < 3; ++previous) {
        session->field_event_defeat = previous == 1;
        session->field_victory = previous == 2;
        for (unsigned mask = 0; mask < (1u << count); ++mask) {
            for (unsigned i = 0; i < count; ++i)
                units[slots[i]].flags = (uint8_t)((initial[i] & ~FDPS_SAVED_UNIT_ABSENT) | ((mask >> i) & 1u));
            fdps_field_outcome expected = mask & 2u ? FDPS_FIELD_WON : FDPS_FIELD_UNRESOLVED;
            if (stage != 16 && (mask & 1u)) expected = FDPS_FIELD_LEADER_FALLEN;
            if (previous == 2) expected = FDPS_FIELD_WON;
            if (mask >> 2) expected = FDPS_FIELD_LEADER_FALLEN;
            if (previous == 1) expected = FDPS_FIELD_DEFEATED_BY_EVENT;
            if (fdps_session_field_outcome(session) != expected)
                return SDL_SetError("Stage %u protected unit priority, flags=%u previous=%u",
                                    session->active.snapshot.header.stage, mask, previous);
        }
    }
    session->field_victory = session->field_event_defeat = false;
    for (unsigned i = 0; i < count; ++i) units[slots[i]].flags = initial[i];
    return true;
}

/* sub_3A8C0 @0x3a8c0 允许已离场的队员留在出口以外，主角离场仍优先判负。 */
static bool check_stage9_exit(fdps_session *session) {
    fdps_active_snapshot *battle = &session->active.snapshot;
    fdps_saved_unit *units = battle->actors;
    fdps_saved_unit party[8];
    SDL_memcpy(party, units, sizeof(party));
    if (units[0].cell.x != 3 || units[0].cell.y != 22 || fdps_session_actor_at(session, 3, 23))
        return SDL_SetError("Expected the leader one step from the stage 9 exit");
    for (unsigned i = 0; i < 8; ++i) {
        if (units[i].side != FDPS_PLAYER_SIDE || units[i].flags & FDPS_SAVED_UNIT_ABSENT ||
            (i && units[i].cell.y != 23) || units[i + 8].side || !fdps_save_unit_hp(&units[i + 8]) ||
            (units[i + 8].flags & FDPS_SAVED_UNIT_ABSENT))
            return SDL_SetError("Unexpected stage 9 exit party or enemy in slot %u", i);
        units[i].cell.y = 23;
    }
    const fdps_field_outcome prior[] = {FDPS_FIELD_UNRESOLVED, FDPS_FIELD_DEFEATED_BY_EVENT, FDPS_FIELD_WON};
    for (unsigned i = 0; i < 8; ++i) {
        for (unsigned p = 0; p < SDL_arraysize(prior); ++p) {
            session->field_event_defeat = prior[p] == FDPS_FIELD_DEFEATED_BY_EVENT;
            session->field_victory = prior[p] == FDPS_FIELD_WON;
            for (unsigned y = 22; y <= 24; ++y) {
                units[i].cell.y = (uint8_t)y;
                for (unsigned gone = 0; gone <= 1; ++gone) {
                    units[i].flags = party[i].flags | (gone ? FDPS_SAVED_UNIT_ABSENT : 0);
                    fdps_field_outcome expected = y == 23 || gone ? FDPS_FIELD_WON : prior[p];
                    if (i == 0 && gone) expected = FDPS_FIELD_LEADER_FALLEN;
                    if (fdps_session_field_outcome(session) != expected)
                        return SDL_SetError("Stage 9 exit slot %u row %u absent %u prior %u", i, y, gone, p);
                }
            }
            units[i].flags = party[i].flags;
            units[i].cell.y = 23;
        }
    }
    SDL_memcpy(units, party, sizeof(party));
    session->field_victory = session->field_event_defeat = false;
    if (!fdps_session_begin_field_route(session) || !fdps_session_move_cursor(session, 0, 1)) return false;
    fdps_session_cancel_route(session);
    if (fdps_session_cursor(session).y != 22 || fdps_session_field_outcome(session) != FDPS_FIELD_UNRESOLVED ||
        SDL_memcmp(units, party, sizeof(party))) return SDL_SetError("Cancelled exit move changed the field");
    bool rested;
    unsigned cost, budget;
    if (!fdps_session_begin_field_route(session) || !fdps_session_move_cursor(session, 0, 1) ||
        !fdps_session_route_movement(session, &cost, &budget) || !fdps_session_commit_field_wait(session, &rested)) return false;
    party[0].cell.y = 23;
    party[0].flags |= FDPS_SAVED_UNIT_ACTED;
    return (!rested && cost == 1 && budget == 7 && !SDL_memcmp(units, party, sizeof(party)) &&
            fdps_session_field_outcome(session) == FDPS_FIELD_WON) || SDL_SetError("Stage 9 did not end on the final step");
}

/* sub_3B150 @0x3b150 在共用胜负判定前更新策略，先前已有结果也照常更新。 */
static bool check_stage19_strategies(fdps_session *session, unsigned foe) {
    fdps_active_snapshot *battle = &session->active.snapshot;
    const fdps_active_snapshot initial = *battle;
    fdps_saved_unit expected[FDPS_SAVE_ACTOR_CAPACITY];
    const fdps_field_outcome previous[] = {FDPS_FIELD_UNRESOLVED, FDPS_FIELD_DEFEATED_BY_EVENT, FDPS_FIELD_WON};
    for (unsigned turn = 1; turn <= 18; ++turn) {
        for (unsigned flags = 0; flags < 4; ++flags) {
            for (unsigned p = 0; p < SDL_arraysize(previous); ++p) {
                *battle = initial;
                battle->header.turn = (uint8_t)turn;
                for (unsigned i = 0; i < SDL_arraysize(expected); ++i) {
                    fdps_saved_unit *unit = &battle->actors[i];
                    if (i < battle->header.actor_count && !unit->side && (i != foe || (flags & 1)))
                        unit->flags |= FDPS_SAVED_UNIT_ABSENT;
                    unit->bytes_27_36[0x34 - 0x27] = (uint8_t)((i % 16) * 16 + i % 15 + 1);
                }
                if (flags & 2) battle->actors[0].flags |= FDPS_SAVED_UNIT_ABSENT;
                session->field_event_defeat = p == 1;
                session->field_victory = p == 2;
                fdps_field_outcome wanted = previous[p];
                if (!p && flags) wanted = flags & 2 ? FDPS_FIELD_LEADER_FALLEN : FDPS_FIELD_WON;
                SDL_memcpy(expected, battle->actors, sizeof(expected));
                if (fdps_session_field_outcome(session) != wanted || SDL_memcmp(expected, battle->actors, sizeof(expected)))
                    return SDL_SetError("Stage 19 outcome preview changed state or result");
                if (turn <= 17) {
                    const unsigned offsets[] = {12, 29, 46};
                    for (unsigned i = 0; i < SDL_arraysize(offsets); ++i)
                        expected[turn + offsets[i]].bytes_27_36[0x34 - 0x27] &= 0xf0;
                }
                fdps_field_outcome result;
                if (!fdps_session_check_field_outcome(session, &result, NULL) || result != wanted ||
                    SDL_memcmp(expected, battle->actors, sizeof(expected)))
                    return SDL_SetError("Stage 19 turn %u, flags %u, previous %u", turn, flags, p);
            }
        }
    }
    *battle = initial;
    session->field_event_defeat = session->field_victory = false;
    SDL_Log("Stage 19: 216 strategy and outcome checks across all 96 actor records");
    return true;
}

/* sub_388B0 @0x388b0 由击倒者取得物品，先恢复单位 11 的标志，等对白收框才写入物品和结果。 */
static bool check_stage21_reward(fdps_session *session) {
    fdps_active_snapshot *battle = &session->active.snapshot;
    const fdps_active_snapshot initial = *battle;
    const fdps_field_outcome prior[] = {FDPS_FIELD_UNRESOLVED, FDPS_FIELD_DEFEATED_BY_EVENT, FDPS_FIELD_WON};
    for (unsigned flags = 0; flags < 4; ++flags) {
        *battle = initial;
        if (flags & 1) battle->actors[3].flags |= FDPS_SAVED_UNIT_ABSENT;
        if (flags & 2) battle->actors[11].flags |= FDPS_SAVED_UNIT_ABSENT;
        for (unsigned p = 0; p < SDL_arraysize(prior); ++p) {
            session->field_event_defeat = prior[p] == FDPS_FIELD_DEFEATED_BY_EVENT;
            session->field_victory = prior[p] == FDPS_FIELD_WON;
            if (fdps_session_field_outcome(session) != (flags & 1 ? FDPS_FIELD_LEADER_FALLEN : prior[p]))
                return SDL_SetError("Stage 21 gate flags %u, previous %u", flags, p);
        }
    }
    *battle = initial;
    fdps_save_set_unit_hp(&battle->actors[11], 0);
    fdps_field_loot loot[FDPS_SAVE_ACTOR_CAPACITY];
    const unsigned fallen = 11;
    if (fdps_session_field_loot(session, loot) != 1 || loot[0].source != fallen ||
        loot[0].kind != FDPS_FIELD_LOOT_EVENT || loot[0].value != 32)
        return SDL_SetError("Stage 21 fallen event missing from the original unit");
    fdps_session_remove_field_fallen(session, &fallen, 1);
    const fdps_active_snapshot collapsed = *battle;
    for (unsigned actor = 2; actor <= 3; ++actor) {
        for (unsigned empty = 0; empty <= FDPS_SAVED_ITEM_SLOTS; ++empty) {
            for (unsigned gone = 0; gone <= 1; ++gone) {
                for (unsigned p = 0; p < SDL_arraysize(prior); ++p) {
                    *battle = collapsed;
                    if (gone) battle->actors[3].flags |= FDPS_SAVED_UNIT_ABSENT;
                    for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i)
                        battle->actors[actor].items[i] = i == empty ? (fdps_saved_item){FDPS_SAVED_ITEM_EMPTY, UINT8_MAX}
                                                                    : (fdps_saved_item){0, 194};
                    fdps_saved_unit expected[FDPS_SAVE_ACTOR_CAPACITY];
                    SDL_memcpy(expected, battle->actors, sizeof(expected));
                    session->field_event_defeat = prior[p] == FDPS_FIELD_DEFEATED_BY_EVENT;
                    session->field_victory = prior[p] == FDPS_FIELD_WON;
                    fdps_field_story story = {0};
                    fdps_field_story_step step;
                    if (!fdps_session_step_fallen_event(session, loot, actor, &story, false, &step)) return false;
                    if (actor == 3 && empty < FDPS_SAVED_ITEM_SLOTS) {
                        expected[11].flags = 0;
                        if (step.kind != FDPS_STORY_DIALOGUE || step.fragment != 18 ||
                            session->field_victory != (prior[p] == FDPS_FIELD_WON) ||
                            session->field_event_defeat != (prior[p] == FDPS_FIELD_DEFEATED_BY_EVENT) ||
                            SDL_memcmp(expected, battle->actors, sizeof(expected)))
                            return SDL_SetError("Stage 21 gift was committed before dialogue 18");
                        expected[actor].items[empty] = (fdps_saved_item){0, 186};
                        if (!fdps_session_step_fallen_event(session, loot, actor, &story, false, &step)) return false;
                    }
                    if (step.kind != FDPS_STORY_DONE || !session->field_victory || session->field_event_defeat ||
                        fdps_session_field_outcome(session) != (gone ? FDPS_FIELD_LEADER_FALLEN : FDPS_FIELD_WON) ||
                        SDL_memcmp(expected, battle->actors, sizeof(expected)))
                        return SDL_SetError("Stage 21 reward actor %u, slot %u, leader %u, previous %u", actor, empty, gone, p);
                }
            }
        }
    }
    *battle = collapsed;
    session->field_event_defeat = session->field_victory = false;
    fdps_field_story story = {0};
    fdps_field_story_step step;
    if (!fdps_session_step_fallen_event(session, loot, 2, &story, false, &step) || step.kind != FDPS_STORY_DONE)
        return false;
    SDL_Log("Stage 21: 12 outcome and 108 reward checks across all 96 actor records");
    return true;
}

/* sub_3B2E0 @0x3b2e0 和 sub_38950 @0x38950 分别检查保护目标和击倒者的背包。 */
static bool check_stage22_trade(fdps_session *session) {
    fdps_active_snapshot *battle = &session->active.snapshot;
    const fdps_active_snapshot initial = *battle;
    const fdps_field_outcome prior[] = {FDPS_FIELD_UNRESOLVED, FDPS_FIELD_DEFEATED_BY_EVENT, FDPS_FIELD_WON};
    for (unsigned flags = 0; flags < 4; ++flags) {
        *battle = initial;
        if (flags & 1) battle->actors[3].flags |= FDPS_SAVED_UNIT_ABSENT;
        if (flags & 2) battle->actors[31].flags |= FDPS_SAVED_UNIT_ABSENT;
        for (unsigned p = 0; p < SDL_arraysize(prior); ++p) {
            session->field_event_defeat = prior[p] == FDPS_FIELD_DEFEATED_BY_EVENT;
            session->field_victory = prior[p] == FDPS_FIELD_WON;
            uint8_t fragment = 0;
            fdps_field_outcome result;
            if (!fdps_session_check_field_outcome(session, &result, &fragment) ||
                result != (flags & 1 ? FDPS_FIELD_LEADER_FALLEN : flags == 2 ? FDPS_FIELD_ALLY_FALLEN : prior[p]) ||
                fragment != (flags == 2 ? 20 : 0))
                return SDL_SetError("Stage 22 protection flags %u, previous %u", flags, p);
        }
    }
    *battle = initial;
    const unsigned boss = 32;
    fdps_save_set_unit_hp(&battle->actors[boss], 0);
    fdps_field_loot loot[FDPS_SAVE_ACTOR_CAPACITY];
    if (fdps_session_field_loot(session, loot) != 1 || loot[0].source != boss ||
        loot[0].kind != FDPS_FIELD_LOOT_EVENT || loot[0].value != 33)
        return SDL_SetError("Stage 22 boss did not dispatch event 33");
    fdps_session_remove_field_fallen(session, &boss, 1);
    const fdps_active_snapshot collapsed = *battle;
    for (unsigned killer = 2; killer <= 3; ++killer) {
        for (unsigned gift = 0; gift <= FDPS_SAVED_ITEM_SLOTS; ++gift) {
            for (unsigned p = 0; p < SDL_arraysize(prior); ++p) {
                *battle = collapsed;
                fdps_saved_unit *actor = &battle->actors[killer];
                for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i)
                    actor->items[i] = (fdps_saved_item){(uint8_t)i, (uint8_t)(i == gift ? 186 : 194)};
                fdps_saved_unit expected[FDPS_SAVE_ACTOR_CAPACITY];
                SDL_memcpy(expected, battle->actors, sizeof(expected));
                expected[boss].flags = 0;
                session->field_victory = prior[p] == FDPS_FIELD_WON;
                session->field_event_defeat = prior[p] == FDPS_FIELD_DEFEATED_BY_EVENT;
                fdps_field_story story = {0};
                fdps_field_story_step step;
                const bool trade = actor->character_id == 1 && gift < FDPS_SAVED_ITEM_SLOTS;
                for (unsigned page = 26; page <= (trade ? 27u : 26u); ++page) {
                    if (!fdps_session_step_fallen_event(session, loot, killer, &story, false, &step)) return false;
                    if (step.kind != FDPS_STORY_DIALOGUE || step.fragment != page ||
                        session->field_victory != (prior[p] == FDPS_FIELD_WON) ||
                        session->field_event_defeat != (prior[p] == FDPS_FIELD_DEFEATED_BY_EVENT) ||
                        SDL_memcmp(battle->actors, expected, sizeof(expected)))
                        return SDL_SetError("Stage 22 premature trade before fragment %u", page);
                }
                if (trade) {
                    for (unsigned i = gift; i + 1 < FDPS_SAVED_ITEM_SLOTS; ++i)
                        expected[killer].items[i] = expected[killer].items[i + 1];
                    expected[killer].items[FDPS_SAVED_ITEM_SLOTS - 1] = (fdps_saved_item){0, 220};
                }
                if (!fdps_session_step_fallen_event(session, loot, killer, &story, false, &step)) return false;
                if (step.kind != FDPS_STORY_DONE || session->field_event_defeat ||
                    fdps_session_field_outcome(session) != FDPS_FIELD_WON || SDL_memcmp(battle->actors, expected, sizeof(expected)))
                    return SDL_SetError("Stage 22 trade actor %u, slot %u, previous %u", killer, gift, p);
            }
        }
    }
    *battle = collapsed;
    session->field_victory = session->field_event_defeat = false;
    fdps_field_story story = {0};
    fdps_field_story_step step;
    do {
        if (!fdps_session_step_fallen_event(session, loot, 3, &story, false, &step)) return false;
    } while (step.kind == FDPS_STORY_DIALOGUE);
    SDL_Log("Stage 22: 12 protection and 54 fallen-event checks across all 96 actor records");
    return step.kind == FDPS_STORY_DONE;
}

/* sub_3A470 @0x3a470 直接同步名册，后续各关的过关入口先调用 sub_39E10 清敌军 HP。 */
/* sub_3B6B0 @0x3b6b0 只检查三个首领，主角离场可以覆盖刚写入的胜利。 */
static bool check_stage24_bosses(fdps_session *session) {
    fdps_active_snapshot *battle = &session->active.snapshot;
    const fdps_active_snapshot initial = *battle;
    const unsigned slots[] = {12, 13, 14, 0};
    const fdps_field_outcome prior[] = {FDPS_FIELD_UNRESOLVED, FDPS_FIELD_DEFEATED_BY_EVENT, FDPS_FIELD_WON};
    for (unsigned mask = 0; mask < 16; ++mask) {
        *battle = initial;
        for (unsigned i = 0; i < SDL_arraysize(slots); ++i)
            battle->actors[slots[i]].flags |= (uint8_t)((mask >> i) & 1u);
        const fdps_active_snapshot before = *battle;
        for (unsigned n = 0; n < SDL_arraysize(prior); ++n) {
            session->field_event_defeat = n == 1;
            session->field_victory = n == 2;
            fdps_field_outcome expected = prior[n];
            if ((mask & 7) == 7) expected = FDPS_FIELD_WON;
            if (mask & 8) expected = FDPS_FIELD_LEADER_FALLEN;
            if (fdps_session_field_outcome(session) != expected || SDL_memcmp(&before, battle, sizeof(before)))
                return SDL_SetError("Stage 24 boss set %u with prior result %u", mask, n);
        }
    }
    *battle = initial;
    for (unsigned i = 12; i < 15; ++i) battle->actors[i].flags |= FDPS_SAVED_UNIT_ABSENT;
    session->field_event_defeat = session->field_victory = false;
    return true;
}

/* sub_3B760 @0x3b760 在四首领离场后仍检查败北，sub_3B800 @0x3b800 在对白收框后写赠礼。 */
static bool check_stage25_bosses(fdps_session *session) {
    fdps_active_snapshot *battle = &session->active.snapshot;
    const fdps_active_snapshot initial = *battle;
    const unsigned slots[] = {12, 13, 14, 15, 0, 91};
    const uint8_t flags[] = {0, 1, 2, 255};
    const fdps_field_outcome prior[] = {FDPS_FIELD_UNRESOLVED, FDPS_FIELD_DEFEATED_BY_EVENT, FDPS_FIELD_WON};
    battle->actors[0].items[0] = (fdps_saved_item){.id = 162};
    for (unsigned mask = 0; mask < 64; ++mask) {
        for (unsigned i = 0; i < SDL_arraysize(slots); ++i) {
            fdps_saved_unit *unit = &battle->actors[slots[i]];
            unit->flags = (uint8_t)((unit->flags & ~FDPS_SAVED_UNIT_ABSENT) | ((mask >> i) & 1));
        }
        for (unsigned f = 0; f < SDL_arraysize(flags); ++f) {
            battle->terrain_state[16] = flags[f];
            const fdps_active_snapshot before = *battle;
            for (unsigned n = 0; n < SDL_arraysize(prior); ++n) {
                session->field_event_defeat = n == 1;
                session->field_victory = n == 2;
                fdps_field_outcome expected = (mask & 15) == 15 ? FDPS_FIELD_WON : prior[n];
                if ((mask & 16) || (flags[f] == 1 && (mask & 32))) expected = FDPS_FIELD_LEADER_FALLEN;
                if (fdps_session_field_outcome(session) != expected || SDL_memcmp(&before, battle, sizeof(before)))
                    return SDL_SetError("Stage 25 boss set %u, flag %u, prior %u", mask, flags[f], n);
            }
        }
    }
    *battle = initial;
    for (unsigned i = 12; i <= 15; ++i) battle->actors[i].flags |= FDPS_SAVED_UNIT_ABSENT;
    session->field_event_defeat = session->field_victory = false;
    battle->header.actor_count = 12;
    if (fdps_session_field_outcome(session) != FDPS_FIELD_VICTORY_STORY)
        return SDL_SetError("Stage 25 skipped stored boss slots outside the active count");
    battle->header.actor_count = initial.header.actor_count;
    for (unsigned used = 0; used <= FDPS_SAVED_ITEM_SLOTS; ++used) {
        for (unsigned pos = 0; pos <= FDPS_SAVED_ITEM_SLOTS; ++pos) {
            session->field_event_defeat = session->field_victory = false;
            session->victory_dialogue = (fdps_field_story){0};
            for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i)
                battle->actors[0].items[i] = (fdps_saved_item){i < used ? 0 : FDPS_SAVED_ITEM_EMPTY, i == pos ? 162 : 194};
            fdps_active_snapshot expected = *battle;
            fdps_field_story_step step;
            if (used < FDPS_SAVED_ITEM_SLOTS && pos >= used) {
                if (fdps_session_field_outcome(session) != FDPS_FIELD_VICTORY_STORY ||
                    !fdps_session_step_victory_story(session, false, &step) || step.kind != FDPS_STORY_DIALOGUE ||
                    step.fragment != 24 || !session->field_victory || SDL_memcmp(&expected, battle, sizeof(expected)))
                    return SDL_SetError("Stage 25 gift before dialogue close, used %u, position %u", used, pos);
                if (fdps_session_field_outcome(session) != FDPS_FIELD_VICTORY_DIALOGUE ||
                    fdps_session_finish_victory_dialogue(session, 23) || SDL_memcmp(&expected, battle, sizeof(expected)) ||
                    !fdps_session_finish_victory_dialogue(session, 24))
                    return SDL_SetError("Stage 25 gift did not finish after dialogue");
                expected.actors[0].items[used] = (fdps_saved_item){.id = 98};
            }
            if (fdps_session_field_outcome(session) != FDPS_FIELD_WON ||
                fdps_session_step_victory_story(session, false, &step) || SDL_memcmp(&expected, battle, sizeof(expected)))
                return SDL_SetError("Stage 25 gift repeated or changed another slot, used %u, position %u", used, pos);
            SDL_ClearError();
        }
    }
    SDL_memcpy(battle->actors[0].items, initial.actors[0].items, sizeof(initial.actors[0].items));
    session->field_victory = false;
    session->victory_dialogue = (fdps_field_story){0};
    fdps_field_story_step step;
    return fdps_session_step_victory_story(session, false, &step) && step.kind == FDPS_STORY_DIALOGUE &&
           fdps_session_finish_victory_dialogue(session, 24) &&
           fdps_session_field_outcome(session) == FDPS_FIELD_WON;
}

static bool check_duel_outcomes(fdps_session *session, unsigned opponent, unsigned win_fragment, uint8_t reward);

/* sub_3B3D0 @0x3b3d0 按当前人数隐藏单位，然后仍按固定的 82 槽检查决斗是否结束。 */
static bool check_stage23_duel(fdps_session *session) {
    fdps_active_snapshot *battle = &session->active.snapshot;
    unsigned experience;
    if (!fdps_resume_enemy_reward(session->disc, 23, 35, &experience) || experience != 56)
        return SDL_SetError("Stage 23 duel opponent experience source");
    for (unsigned slot = 11; slot < battle->header.actor_count; ++slot)
        battle->actors[slot].flags |= FDPS_SAVED_UNIT_ABSENT;
    const fdps_active_snapshot ordinary = *battle;
    for (unsigned flags = 0; flags < 32; ++flags) {
        battle->header.turn = flags & 1 ? 26 : 25;
        battle->actors[11].flags = (flags >> 1) & 1;
        battle->actors[0].flags = (flags >> 2) & 1;
        battle->actors[4].flags = (flags >> 3) & 1;
        battle->actors[4].items[7] = flags & 16 ? (fdps_saved_item){.id = 166} : ordinary.actors[4].items[7];
        for (unsigned prior = 0; prior < 3; ++prior) {
            session->field_event_defeat = prior == 1;
            session->field_victory = prior == 2;
            fdps_field_outcome expected = FDPS_FIELD_UNRESOLVED;
            if (prior == 1) expected = FDPS_FIELD_DEFEATED_BY_EVENT;
            else if (!prior && (flags & 4)) expected = FDPS_FIELD_LEADER_FALLEN;
            else if (prior == 2 || (flags & 2))
                expected = (flags & 25) == 16 ? FDPS_FIELD_VICTORY_STORY : FDPS_FIELD_WON;
            if (fdps_session_field_outcome(session) != expected)
                return SDL_SetError("Stage 23 invitation flags %u, previous %u", flags, prior);
        }
    }
    for (unsigned refused = 0; refused <= 1; ++refused) {
        *battle = ordinary;
        session->field_event_defeat = session->field_victory = session->victory_retreat_started = false;
        session->victory_dialogue = (fdps_field_story){0};
        battle->actors[4].items[7] = (fdps_saved_item){.id = 166};
        fdps_field_story_step step;
        if (!fdps_session_step_victory_story(session, false, &step)) return false;
        if (step.kind != FDPS_STORY_DIALOGUE ||
            step.fragment != 21 || !session->field_victory || battle->header.actor_count != 22 ||
            battle->actors[21].character_id != 35)
            return SDL_SetError("Stage 23 invitation fragment %u, actors %u, opponent %u", step.fragment,
                                battle->header.actor_count, battle->actors[21].character_id);
        const fdps_active_snapshot question = *battle;
        if (!fdps_session_step_victory_story(session, false, &step) || step.kind != FDPS_STORY_QUESTION ||
            step.fragment != 22 || step.portrait != 35 || !fdps_session_step_victory_story(session, refused != 0, &step) ||
            step.kind != FDPS_STORY_DIALOGUE || step.fragment != (refused ? 24 : 23) ||
            SDL_memcmp(&question, battle, sizeof(question)) || !fdps_session_step_victory_story(session, false, &step) ||
            step.kind != FDPS_STORY_DONE || battle->terrain_state[17] != 1 || session->field_victory != (refused != 0))
            return SDL_SetError("Stage 23 invitation committed outside the reply");
        for (unsigned i = 0; i < FDPS_SAVE_ACTOR_CAPACITY; ++i) {
            const uint8_t expected = !refused && i < 21 && i != 4 ? FDPS_SAVED_UNIT_ABSENT : question.actors[i].flags;
            if (battle->actors[i].flags != expected) return SDL_SetError("Stage 23 invitation changed slot %u", i);
        }
        if (!refused) {
            battle->actors[82].flags &= (uint8_t)~FDPS_SAVED_UNIT_ABSENT;
            if (!check_duel_outcomes(session, 82, 25, 167)) return false;
            battle->actors[82].flags |= FDPS_SAVED_UNIT_ABSENT;
            if (!fdps_session_finish_victory_dialogue(session, 25)) return false;
        }
        battle->actors[2].flags |= FDPS_SAVED_UNIT_ABSENT;
        fdps_save_set_unit_hp(&battle->actors[2], 0);
        fdps_save_set_unit_mp(&battle->actors[2], 0);
        fdps_active_snapshot expected = *battle;
        for (unsigned i = 0; i < expected.header.actor_count; ++i) {
            fdps_saved_unit *unit = &expected.actors[i];
            if (unit->character_id <= 11) {
                unit->flags = 0;
                fdps_save_set_unit_hp(unit, fdps_save_unit_max_hp(unit));
                fdps_save_set_unit_mp(unit, fdps_save_unit_max_mp(unit));
            }
            if (!unit->side) fdps_save_set_unit_hp(unit, 0);
        }
        fdps_active_snapshot result, replay;
        if (!fdps_session_prepare_victory(session, &result, NULL) ||
            SDL_memcmp(expected.actors, result.actors, sizeof(expected.actors)) ||
            !fdps_session_begin_victory_retreat(session) || SDL_memcmp(expected.actors, battle->actors, sizeof(expected.actors)) ||
            !fdps_session_begin_victory_retreat(session) || !fdps_session_prepare_victory(session, &replay, NULL) ||
            SDL_memcmp(&result, &replay, sizeof(result))) return SDL_SetError("Stage 23 recovery or retreat order differs");
    }
    *battle = ordinary;
    session->field_event_defeat = session->field_victory = session->victory_retreat_started = false;
    session->victory_dialogue = (fdps_field_story){0};
    return fdps_session_field_outcome(session) == FDPS_FIELD_WON;
}

static bool check_common_result(fdps_session *session, unsigned stage, unsigned room) {
    static const struct {
        unsigned stage, foe, units, roster, next_units;
        int recruit;
        unsigned victory_count, chapter_count;
        expected_dialogue victory[9], chapter[8];
    } cases[] = {
        {1, 2, 29, 2, 5, 4, 1, 4, {{1,14,21}}, {{2,9,2}, {2,10,9}, {2,11,7}, {2,12,2}}},
        {3, 18, 26, 4, 35, -1, 3, 7, {{3,14,8}, {39,9,2}, {39,10,3}},
         {{4,9,15}, {4,10,1}, {4,11,2}, {4,12,2}, {4,13,1}, {4,14,4}, {4,15,15}}},
        {4, 16, 35, 4, 29, -1, 1, 2, {{4,16,4}}, {{5,9,2}, {5,10,3}}},
        {5, 10, 29, 4, 9, 3, 2, 5, {{46,9,4}, {46,10,8}},
         {{47,9,1}, {47,10,1}, {47,11,4}, {47,12,9}, {6,11,9}}},
        {6, 4, 9, 13, 19, 2, 2, 4, {{6,12,5}, {6,13,12}}, {{48,9,1}, {48,10,2}, {48,11,22}, {7,11,7}}},
        {8, 8, 32, 15, 16, -1, 3, 8, {{57,9,5}, {57,10,1}, {57,11,1}},
         {{37,9,5}, {37,10,4}, {37,11,2}, {38,9,15}, {38,10,8}, {38,11,17}, {38,12,5}, {38,13,21}}},
        {9, 8, 16, 15, 26, 7, 1, 4, {{37,12,14}}, {{10,9,1}, {10,10,2}, {10,11,14}, {10,12,3}}},
        {10, 12, 26, 16, 10, -1, 2, 7, {{10,13,10}, {10,14,2}},
         {{52,9,4}, {40,10,2}, {40,11,4}, {40,12,1}, {40,13,1}, {40,14,1}, {40,15,3}}},
        {11, 9, 10, 16, 46, -1, 2, 2, {{53,9,2}, {53,10,4}}, {{12,9,1}, {12,10,13}}},
        {12, 13, 46, 16, 29, -1, 9, 7,
         {{12,11,5}, {12,12,8}, {12,13,7}, {12,14,1}, {12,15,4}, {12,16,1}, {12,17,1}, {12,18,1}, {12,19,5}},
         {{13,9,7}, {13,10,9}, {13,11,5}, {13,12,15}, {13,13,5}, {13,14,4}, {13,15,4}}},
        {13, 9, 29, 16, 53, 5, 1, 6, {{13,16,6}},
         {{14,9,1}, {14,15,1}, {14,16,1}, {14,17,1}, {14,10,5}, {14,11,5}}},
        {14, 10, 53, 17, 35, -1, 3, 2, {{14,12,6}, {14,13,1}, {14,14,10}}, {{15,9,10}, {15,10,3}}},
        {15, 10, 35, 17, 33, -1, 1, 1, {{15,11,1}}, {{16,9,1}}},
        {16, 10, 33, 17, 28, -1, 6, 8, {{16,10,1}, {16,11,2}, {60,9,1}, {60,10,1}, {60,11,1}, {60,12,1}},
         {{17,9,1}, {17,10,2}, {17,11,7}, {17,12,6}, {17,13,2}, {17,14,9}, {17,16,4}, {17,17,2}}},
        {18, 10, 54, 13, 65, -1, 1, 7, {{44,9,9}},
         {{58,9,14}, {58,10,2}, {58,11,1}, {58,12,19}, {58,13,2}, {19,14,13}, {19,18,10}}},
        {19, 11, 65, 13, 49, -1, 3, 1, {{19,15,1}, {19,16,8}, {19,17,2}}, {{20,10,1}}},
        {20, 11, 49, 13, 12, -1, 9, 1, {{51,11,2}, {51,19,2}, {51,12,1}, {51,13,1}, {51,14,8},
         {51,15,16}, {51,16,4}, {51,17,10}, {51,18,1}}, {{21,9,14}}},
        {21, 11, 12, 13, 43, -1, 1, 4, {{21,10,7}}, {{22,9,4}, {22,10,1}, {22,11,5}, {22,12,10}}},
        {22, 32, 43, 13, 21, 10, 7, 4, {{22,13,1}, {50,9,3}, {50,10,1}, {50,11,1}, {50,12,1}, {50,13,1}, {50,14,3}},
         {{23,9,1}, {23,10,2}, {23,11,8}, {23,12,2}}},
        {23, 11, 21, 14, 53, -1, 3, 2, {{23,27,8}, {23,28,2}, {23,29,8}}, {{56,9,23}, {24,10,4}}},
        {24, 12, 53, 12, 80, -1, 8, 1, {{59,9,6}, {59,10,1}, {59,11,30}, {59,12,1}, {59,13,1},
         {59,14,1}, {59,15,1}, {59,16,1}}, {{25,9,5}}},
        {25, 12, 80, 12, 37, -1, 5, 1, {{25,21,1}, {25,17,2}, {25,18,1}, {25,19,1}, {25,20,6}}, {{26,9,11}}},
        {27, 12, 52, 12, 92, -1, 1, 1, {{27,10,3}}, {{28,9,5}}},
        {28, 12, 92, 12, 13, -1, 2, 4, {{28,10,1}, {28,11,1}}, {{29,9,1}, {29,10,19}, {29,11,1}, {29,12,3}}}
    };
    size_t row = 0;
    while (row < SDL_arraysize(cases) && cases[row].stage != stage) ++row;
    if (row == SDL_arraysize(cases)) return SDL_SetError("Unknown result fixture for stage %u", stage);
    const unsigned foe = cases[row].foe;
    fdps_disc *disc = session->disc;
    fdps_active_snapshot *battle = &session->active.snapshot;
    const bool roster_matches = battle->header.roster_count == cases[row].roster ||
                                (stage == 20 && battle->header.roster_count == 12);
    if (battle->header.stage != stage || battle->header.actor_count != cases[row].units ||
        !roster_matches || fdps_session_field_outcome(session) != FDPS_FIELD_UNRESOLVED)
        return SDL_SetError("Unexpected stage %u fixture", stage);
    if (stage == 19 && !check_stage19_strategies(session, foe)) return false;
    if (stage == 1 || stage == 6 || (stage >= 11 && stage <= 15) || (stage >= 18 && stage <= 20) || stage == 27 || stage == 28) {
        /* sub_3A2E0 @0x3a2e0 已有结果时直接返回，此时主角离场不应覆盖胜利。 */
        uint8_t flags = battle->actors[0].flags;
        battle->actors[0].flags |= FDPS_SAVED_UNIT_ABSENT;
        session->field_victory = true;
        fdps_field_outcome prior = fdps_session_field_outcome(session);
        battle->actors[0].flags = flags;
        session->field_victory = false;
        if (prior != FDPS_FIELD_WON) return SDL_SetError("Stage %u lost its latched victory", stage);
    }
    if (stage == 9) {
        if (!check_stage9_exit(session)) return false;
    } else if (stage == 21) {
        if (!check_stage21_reward(session)) return false;
    } else if (stage == 22) {
        if (!check_stage22_trade(session)) return false;
    } else if (stage == 23) {
        if (!check_stage23_duel(session)) return false;
    } else if (stage == 24) {
        if (!check_stage24_bosses(session)) return false;
    } else if (stage == 25) {
        if (!check_stage25_bosses(session)) return false;
    } else {
        for (unsigned i = 0; i < battle->header.actor_count; ++i)
            if (!battle->actors[i].side) battle->actors[i].flags |= FDPS_SAVED_UNIT_ABSENT;
        if (((stage >= 3 && stage <= 5) || stage == 8 || stage == 10 || stage == 16) &&
            !check_protected_units(session, foe)) return false;
        if (stage == 10 && battle->actors[8].character_id != 7)
            return SDL_SetError("Expected the stage 10 recruit in slot 8");
        if (stage == 8 && (battle->actors[6].character_id != 8 || battle->actors[7].character_id != 9))
            return SDL_SetError("Expected the two stage 8 recruits in slots 6 and 7");
        if (stage == 4 && (battle->actors[3].character_id != 1 || battle->actors[5].action_lock != UINT8_MAX))
            return SDL_SetError("Stage 4 protected member or ally lock differs from the original fixture");
        if (!fdps_save_unit_hp(&battle->actors[foe])) return SDL_SetError("Enemy HP needed to distinguish victory preparation");
        fdps_saved_unit *leader = &battle->actors[stage == 16 ? 3 : 0];
        leader->flags |= FDPS_SAVED_UNIT_ABSENT;
        if (fdps_session_field_outcome(session) != FDPS_FIELD_LEADER_FALLEN) return SDL_SetError("Stage %u defeat priority", stage);
        leader->flags &= (uint8_t)~FDPS_SAVED_UNIT_ABSENT;
        if (fdps_session_field_outcome(session) != FDPS_FIELD_WON) return SDL_SetError("Stage %u did not end on the last enemy", stage);
    }
    fdps_active_snapshot result;
    bool alternate = true;
    if (!fdps_session_prepare_victory(session, &result, &alternate)) return false;
    fdps_saved_unit expected[SDL_arraysize(result.actors)];
    SDL_memcpy(expected, battle->actors, sizeof(expected));
    if (stage != 1 && stage != 14 && stage != 18) {
        for (unsigned i = 0; i < battle->header.actor_count; ++i)
            if (!expected[i].side) fdps_save_set_unit_hp(&expected[i], 0);
    }
    if (stage == 22) {
        for (unsigned i = 11; i < battle->header.actor_count; ++i)
            if (expected[i].side == 1) expected[i].flags = FDPS_SAVED_UNIT_ABSENT;
    }
    if (alternate || SDL_memcmp(result.actors, expected, sizeof(expected)) ||
        SDL_memcmp(result.roster[0].items, battle->actors[0].items, sizeof(result.roster[0].items)))
        return SDL_SetError("Stage %u victory field records or leader inventory differ", stage);
    fdps_opening *story = fdps_opening_begin_victory(disc, &result, battle->header.camera.x * FDPS_TILE_PREVIEW_SIDE,
                                                     battle->header.camera.y * FDPS_TILE_PREVIEW_SIDE, false);
    if (!story) return false;
    fdps_opening_scene *scene = fdps_opening_scene_create(disc);
    const fdps_victory_script *route = fdps_opening_victory_info(story);
    char name[16];
    SDL_snprintf(name, sizeof(name), "WIN%02u.DAT", stage);
    bool ok = scene && ((!SDL_strcmp(route->script, name) && route->next_stage == (int)stage + 1) ||
                        SDL_SetError("Unexpected route from stage %u", stage)) &&
              check_script_pages(story, scene, cases[row].victory, cases[row].victory_count);
    fdps_opening *chapter = NULL;
    if (ok) {
        result = fdps_opening_current(story).scene->snapshot;
        if (stage == 4 && result.actors[5].action_lock)
            ok = SDL_SetError("WIN04 did not release unit 5");
        uint16_t costs[FDPS_SAVE_ROSTER_CAPACITY];
        result.header.stage = (uint8_t)route->next_stage;
        if (ok && fdps_session_village_revive(&result, costs)) chapter = fdps_opening_begin_chapter(disc, &result, result.header.stage);
        if (room && chapter) {
            const unsigned choices[][4] = {{16,17,18,0}, {16,19,20,18}, {16,19,21,18}};
            expected_dialogue pages[12];
            unsigned count = cases[row].chapter_count;
            SDL_memcpy(pages, cases[row].chapter, count * sizeof(*pages));
            for (unsigned i = 0; i < 4 && choices[room - 1][i]; ++i)
                pages[count++] = (expected_dialogue){40, choices[room - 1][i], 1};
            ok = check_script_pages_with_actions(chapter, scene, pages, count, room, session);
        } else ok = chapter && check_script_pages_with_actions(chapter, scene, cases[row].chapter, cases[row].chapter_count, 0, session);
    }
    if (ok) {
        const fdps_active_snapshot *next = &fdps_opening_current(chapter).scene->snapshot;
        const int recruit = cases[row].recruit;
        ok = (next->header.stage == stage + 1 && next->header.turn == 1 && next->header.actor_count == cases[row].next_units &&
              next->header.roster_count == battle->header.roster_count + (recruit >= 0) &&
              (recruit < 0 || next->roster[battle->header.roster_count].character_id == recruit)) ||
             SDL_SetError("Unexpected stage %u deployment, actors=%u roster=%u", stage + 1, next->header.actor_count, next->header.roster_count);
        if (ok && stage == 3)
            ok = (next->actors[5].character_id == 12 && next->actors[5].action_lock == UINT8_MAX &&
                  next->header.cursor.x == 6 && next->header.cursor.y == 19) ||
                 SDL_SetError("ICON04 ally lock or first-turn cursor differs from the original");
        if (ok && stage == 4)
            ok = (next->header.cursor.x == 4 && next->header.cursor.y == 9) ||
                 SDL_SetError("ICON05 first-turn cursor differs from the original");
        if (ok && stage == 5)
            ok = (next->header.cursor.x == 11 && next->header.cursor.y == 17) ||
                 SDL_SetError("ICON06 first-turn cursor differs from the original");
        if (ok && stage == 8)
            ok = (next->header.cursor.x == 3 && next->header.cursor.y == 3) ||
                 SDL_SetError("ICON09 first-turn cursor differs from the original");
        if (ok && stage == 9)
            ok = (next->header.cursor.x == 10 && next->header.cursor.y == 13 &&
                  next->actors[0].cell.x == 10 && next->actors[0].cell.y == 13) ||
                 SDL_SetError("ICON10 first-turn leader or cursor differs from the original");
        if (ok && stage == 11)
            ok = (next->header.cursor.x == 4 && next->header.cursor.y == 19 &&
                  next->actors[0].cell.x == 4 && next->actors[0].cell.y == 19) ||
                 SDL_SetError("ICON12 first-turn leader or cursor differs from the script");
        if (ok && stage == 12)
            ok = (next->header.cursor.x == 7 && next->header.cursor.y == 9 &&
                  next->actors[0].cell.x == 7 && next->actors[0].cell.y == 9) ||
                 SDL_SetError("ICON13 first-turn leader or cursor differs from the original");
        if (ok && stage == 13)
            ok = (next->header.cursor.x == 3 && next->header.cursor.y == 21 &&
                  next->actors[9].flags == FDPS_SAVED_UNIT_ABSENT && !fdps_save_unit_hp(&next->actors[9]) &&
                  next->actors[35].bytes_03_04[0] == 1 && !(next->actors[35].flags & FDPS_SAVED_UNIT_ACTED)) ||
                 SDL_SetError("ICON14 first-turn cursor or scripted actors differ from the original");
        if (ok && stage == 14)
            ok = (next->header.cursor.x == 21 && next->header.cursor.y == 33 &&
                  next->actors[0].cell.x == 21 && next->actors[0].cell.y == 33) ||
                 SDL_SetError("ICON15 first-turn leader or cursor differs from the original");
        if (ok && stage == 15)
            ok = (next->header.cursor.x == 2 && next->header.cursor.y == 7 &&
                  next->actors[3].cell.x == 2 && next->actors[3].cell.y == 7) ||
                 SDL_SetError("ICON16 first-turn leader or cursor differs from the original");
        if (ok && stage == 16)
            ok = (next->header.cursor.x == 17 && next->header.cursor.y == 19 &&
                  next->actors[0].cell.x == 17 && next->actors[0].cell.y == 19) ||
                 SDL_SetError("ICON17 first-turn leader or cursor differs from the original chapter");
        if (ok && stage == 22)
            ok = (next->header.cursor.x == 29 && next->header.cursor.y == 14 &&
                  next->actors[0].cell.x == 29 && next->actors[0].cell.y == 14) ||
                 SDL_SetError("ICON23 first-turn leader or cursor differs from the original");
        if (ok && room) {
            const uint16_t hp[] = {2400, 2000, 2600}, mp[] = {1200, 1400, 1000};
            const fdps_saved_unit *opponent = &next->actors[9];
            ok = (opponent->character_id == 112 + room && !opponent->side && opponent->level == 20 &&
                  opponent->cell.x == 7 && opponent->cell.y == 6 && fdps_save_unit_hp(opponent) == hp[room - 1] &&
                  fdps_save_unit_mp(opponent) == mp[room - 1] &&
                  next->header.cursor.x == 7 && next->header.cursor.y == 9) ||
                 SDL_SetError("ICON11 room %u returned the wrong opponent or starting cursor", room);
        }
    }
    fdps_opening_close(chapter);
    fdps_opening_scene_close(scene);
    fdps_opening_close(story);
    if (ok) {
        unsigned victory_pages = 0, chapter_pages = 0;
        for (unsigned i = 0; i < cases[row].victory_count; ++i) victory_pages += cases[row].victory[i].pages;
        for (unsigned i = 0; i < cases[row].chapter_count; ++i) chapter_pages += cases[row].chapter[i].pages;
        if (room) chapter_pages += room == 1 ? 3 : 4;
        printf("Stage %u: %u victory pages, %u stage-%u opening pages, %u actors, %u roster\n",
               stage, victory_pages, chapter_pages, stage + 1, cases[row].next_units,
               (unsigned)battle->header.roster_count + (cases[row].recruit >= 0));
    }
    return ok;
}

static bool match_stage14_rays(fdps_disc *disc, const char *directory) {
    static const struct {
        fdps_saved_cell direction;
        unsigned count;
        uint8_t enemies[4];
    } rays[] = {{{16,9}, 2, {21,20}}, {{15,10}, 0, {0}}, {{17,10}, 4, {45,41,38,39}}, {{16,11}, 1, {51}}};
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    bool ok = fdps_resume_load_icon_map(disc, 14, NULL, &session.active);
    snapshot->header.actor_count = 52;
    snapshot->header.turn = 1;
    for (unsigned after = 0; ok && after < 2; ++after) {
        ok = read_reward_sample(directory, "MAP14-ACTORS", after ? "-AFTER" : "-BEFORE",
                                snapshot->actors, snapshot->header.actor_count * sizeof(*snapshot->actors));
        if (ok && !after) {
            fdps_item_shot shot = {.item = 173};
            const fdps_active_snapshot before = *snapshot;
            const uint32_t seed = session.field_random_state;
            ok = (!fdps_session_plan_script_item(&session, &session.active, 35, 1, &shot) && shot.item == 173 &&
                  fdps_session_plan_script_item(&session, &session.active, 35, 0, &shot) && shot.actor == 35 &&
                  shot.target == 9 && shot.item == 99 && shot.power == 9999 && shot.end.x == 2 && shot.end.y == 10 &&
                  session.field_random_state == seed && !session.route && !SDL_memcmp(snapshot, &before, sizeof(before))) ||
                 SDL_SetError("ICON14 item selection changed combat state or missed the westward ray");
        }
        for (unsigned i = 0; ok && i < SDL_arraysize(rays); ++i) {
            for (unsigned range = 12; ok && range <= 14; range += 2) {
                const fdps_saved_cell origin = snapshot->actors[35].cell;
                uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY];
                unsigned count = fdps_resume_ray_targets(&session.active, origin, rays[i].direction, range, true, targets);
                ok = (count == rays[i].count && !SDL_memcmp(targets, rays[i].enemies, count)) ||
                     SDL_SetError("ICON14 enemy ray %u range %u differs", i, range);
                if (!ok) break;
                count = fdps_resume_ray_targets(&session.active, origin, rays[i].direction, range, false, targets);
                unsigned allies = !after && i == 1 && range == 14;
                ok = (count == allies && (!count || targets[0] == 9)) ||
                     SDL_SetError("ICON14 allied ray %u range %u differs", i, range);
            }
        }
    }
    if (ok) {
        /* 目标离场后即使物品可造成伤害，也不得因射线外的其他单位而中断 AI 待机。 */
        snapshot->actors[35].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
        fdps_item_shot shot = {.item = 173};
        bool healed;
        ok = !fdps_session_plan_script_item(&session, &session.active, 35, 0, &shot) && shot.item == 173 &&
             fdps_session_begin_field_ai(&session, 35, false, NULL) &&
             fdps_session_commit_field_wait(&session, &healed) && !healed &&
             (snapshot->actors[35].flags & FDPS_SAVED_UNIT_ACTED);
    }
    fdps_session_close(&session);
    return ok;
}

static bool check_duel_result(fdps_session *session, const fdps_active_snapshot *base,
                              bool ally_gone, bool enemy_gone, bool full, fdps_field_outcome previous) {
    fdps_active_snapshot *battle = &session->active.snapshot;
    *battle = *base;
    session->victory_dialogue = (fdps_field_story){0};
    session->field_event_defeat = previous == FDPS_FIELD_DEFEATED_BY_EVENT;
    session->field_victory = previous == FDPS_FIELD_WON;
    if (ally_gone) battle->actors[4].flags |= FDPS_SAVED_UNIT_ABSENT;
    if (enemy_gone) battle->actors[53].flags |= FDPS_SAVED_UNIT_ABSENT;
    fdps_saved_item *last = &battle->actors[4].items[7];
    if (!(last->flags & FDPS_SAVED_ITEM_EMPTY)) return SDL_SetError("Expected the original eighth slot to be free");
    if (full) last->flags &= (uint8_t)~FDPS_SAVED_ITEM_EMPTY;
    const fdps_active_snapshot before = *battle;
    uint8_t fragment;
    const fdps_field_outcome gate = fdps_session_query_field_outcome(session, &fragment);
    if (!ally_gone && !enemy_gone) return gate == previous || SDL_SetError("Duel discarded its prior result");
    if (gate != FDPS_FIELD_VICTORY_DIALOGUE || fragment != (ally_gone ? 22 : 23) ||
        fdps_session_finish_victory_dialogue(session, 24) || SDL_memcmp(battle, &before, sizeof(before)))
        return SDL_SetError("Wrong first duel result page or premature reward");
    SDL_ClearError();
    if (!fdps_session_finish_victory_dialogue(session, fragment)) return false;
    fdps_active_snapshot expected = before;
    if (!ally_gone && !full) {
        if (fdps_session_query_field_outcome(session, &fragment) != FDPS_FIELD_VICTORY_DIALOGUE || fragment != 24 ||
            SDL_memcmp(battle, &before, sizeof(before)) || !fdps_session_finish_victory_dialogue(session, 24))
            return SDL_SetError("Duel reward failed to wait for fragment 24");
        expected.actors[4].items[7] = (fdps_saved_item){.id = 165};
    }
    if (fdps_session_field_outcome(session) != FDPS_FIELD_WON || !session->field_victory ||
        session->field_event_defeat || fdps_session_finish_victory_dialogue(session, fragment) ||
        SDL_memcmp(battle, &expected, sizeof(expected))) return SDL_SetError("Duel reward committed incorrectly");
    SDL_ClearError();
    fdps_active_snapshot prepared;
    bool alternate = true;
    battle->actors[52].bytes_27_36[0x34 - 0x27] = 0x23;
    if (!fdps_session_prepare_victory(session, &prepared, &alternate) || alternate ||
        prepared.actors[52].bytes_27_36[0x34 - 0x27] || battle->actors[52].bytes_27_36[0x34 - 0x27] != 0x23)
        return SDL_SetError("Duel did not clear the strategy before roster sync");
    for (unsigned slot = 0; slot < 9; ++slot) {
        if (prepared.actors[slot].flags) return SDL_SetError("Duel did not restore unit %u", slot);
    }
    return !SDL_memcmp(prepared.roster[4].items, expected.actors[4].items, sizeof(expected.actors[4].items)) ||
           SDL_SetError("Duel reward was lost at roster sync");
}

static bool match_stage14_duel(fdps_disc *disc, const char *file, const char *directory) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *battle = &session.active.snapshot;
    unsigned reward = 0;
    if (!fdps_resume_enemy_reward(disc, 14, 35, &reward) || reward != 56 ||
        fdps_resume_enemy_reward(disc, 13, 35, &reward) || fdps_resume_enemy_reward(disc, 14, 34, &reward))
        return SDL_SetError("Stage 14 duel experience source differs from the original table byte");
    SDL_ClearError();
    bool ok = true;
    for (unsigned branch = 0; ok && branch < 4; ++branch) {
        if (!fdps_session_begin_load(&session, file, 0) || fdps_session_commit(&session, NULL, NULL) != FDPS_DISC_OK) {
            ok = false;
            break;
        }
        fdps_saved_unit *target = &battle->actors[35];
        fdps_field_story story = {0};
        fdps_field_story_step step;
        fdps_field_loot loot[FDPS_SAVE_ACTOR_CAPACITY];
        unsigned slots[FDPS_SAVE_ACTOR_CAPACITY];
        if (branch == 2) battle->header.turn = 26;
        if (branch == 3) battle->actors[4].flags |= FDPS_SAVED_UNIT_ABSENT;
        if (branch == 1) battle->header.turn = 25;
        ok = battle->header.stage == 14 && battle->header.actor_count == 53 && fdps_save_unit_hp(target) == 1;
        if (!ok) { SDL_SetError("Unexpected stage 14 invitation fixture"); break; }
        fdps_save_set_unit_hp(target, 0);
        if (fdps_session_field_loot(&session, loot) != 1 || loot[0].source != 35 ||
            loot[0].kind != FDPS_FIELD_LOOT_EVENT || loot[0].value != 21 ||
            fdps_session_step_fallen_event(&session, loot, 0, &story, false, &step) || story.flow) {
            ok = SDL_SetError("Duel invitation started before unit 35 was removed");
            break;
        }
        SDL_ClearError();
        fdps_session_remove_field_fallen(&session, &loot[0].source, 1);
        /* 主动攻击先经 sub_1DD30，原版询问时经验已由 15 加至 57。 */
        uint8_t balance;
        if (!fdps_session_apply_field_growth(&session, 0, 42, &balance) ||
            !fdps_session_step_fallen_event(&session, loot, 0, &story, false, &step)) { ok = false; break; }
        battle->actors[0].experience = balance;
        size_t count = fdps_session_field_fallen(&session, slots);
        if (step.kind != FDPS_STORY_COLLAPSE || count != 41 || battle->header.actor_count != 53) {
            ok = SDL_SetError("Duel invitation skipped the original 41 enemy collapses");
            break;
        }
        fdps_session_remove_field_fallen(&session, slots, count);
        if (!fdps_session_step_fallen_event(&session, loot, 0, &story, false, &step)) { ok = false; break; }
        if (branch >= 2) {
            ok = (step.kind == FDPS_STORY_DONE && session.field_victory && battle->header.actor_count == 53 &&
                  !battle->terrain_state[16]) || SDL_SetError("Out-of-time or absent ally still received a duel invitation");
            continue;
        }
        if (step.kind != FDPS_STORY_DIALOGUE || step.fragment != 18 || battle->header.actor_count != 54 ||
            !fdps_session_step_fallen_event(&session, loot, 0, &story, false, &step) ||
            step.kind != FDPS_STORY_QUESTION || step.fragment != 19 || step.portrait != 3 ||
            battle->terrain_state[16] || !match_units(directory, "QUESTION-ACTORS", battle->actors, 54, false)) {
            ok = false; break;
        }
        const fdps_active_snapshot question = *battle;
        if (!fdps_session_step_fallen_event(&session, loot, 0, &story, branch == 1, &step) ||
            step.kind != FDPS_STORY_DIALOGUE || step.fragment != (branch ? 21 : 20) ||
            SDL_memcmp(battle, &question, sizeof(question)) ||
            !fdps_session_step_fallen_event(&session, loot, 0, &story, false, &step) || step.kind != FDPS_STORY_DONE) {
            ok = SDL_SetError("Duel answer committed before its reply finished"); break;
        }
        if (branch) {
            ok = (session.field_victory && !battle->terrain_state[16] && !SDL_memcmp(battle, &question, sizeof(question))) ||
                 SDL_SetError("Declining the duel changed the party");
        } else {
            session.field_attack_actor = 1;
            fdps_session_finish_field_attack(&session);
            ok = battle->terrain_state[16] == 1 && !session.field_victory &&
                 fdps_session_field_outcome(&session) == FDPS_FIELD_UNRESOLVED &&
                 match_units(directory, "DUEL-ACTORS", battle->actors, 54, false);
            const fdps_active_snapshot active = *battle;
            const fdps_field_outcome prior[] = {FDPS_FIELD_UNRESOLVED, FDPS_FIELD_DEFEATED_BY_EVENT, FDPS_FIELD_WON};
            for (unsigned i = 0; ok && i < 8; ++i)
                for (unsigned j = 0; ok && j < SDL_arraysize(prior); ++j)
                    ok = check_duel_result(&session, &active, i & 1, i & 2, i & 4, prior[j]);
        }
    }
    if (ok) {
        ok = fdps_session_begin_load(&session, file, 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK;
        for (unsigned slot = 28; slot <= 38; ++slot) battle->actors[slot].bytes_27_36[0x34 - 0x27] = 0xa7;
        unsigned slot = 16;
        fdps_field_story story = {0};
        fdps_field_story_step step;
        fdps_field_loot loot[FDPS_SAVE_ACTOR_CAPACITY];
        fdps_save_set_unit_hp(&battle->actors[slot], 0);
        ok = ok && fdps_session_field_loot(&session, loot) == 1 && loot[0].value == 20;
        fdps_session_remove_field_fallen(&session, &slot, 1);
        ok = ok && fdps_session_step_fallen_event(&session, loot, 0, &story, false, &step) && step.kind == FDPS_STORY_DONE;
        for (unsigned i = 28; ok && i <= 38; ++i)
            ok = battle->actors[i].bytes_27_36[0x34 - 0x27] == (i == 28 || i == 38 ? 0xa7 : 0xa0);
        slot = 52;
        fdps_save_set_unit_hp(&battle->actors[slot], 0);
        ok = ok && fdps_session_field_loot(&session, loot) == 1 && loot[0].kind == FDPS_FIELD_LOOT_DEFEAT && loot[0].value == 255;
        fdps_session_remove_field_fallen(&session, &slot, 1);
        ok = (ok && fdps_session_commit_fallen_result(&session, loot) &&
              fdps_session_field_outcome(&session) == FDPS_FIELD_DEFEATED_BY_EVENT) ||
             SDL_SetError("Stage 14 unit 16 strategy release or unit 52 defeat differs");
    }
    fdps_session_close(&session);
    if (ok) SDL_Log("Stage 14: 54 original actors at invitation and duel, 4 invitation paths, 24 duel outcomes, item 165 and roster sync");
    return ok;
}

/* store-late 的 step0029 和 shop-preview 的 step0013，分别核对普通底色和选中底色上的 24×24 小像。 */
static bool check_late_shop_icon(fdps_opening_scene *scene, const uint8_t *palette, bool preview) {
    fdps_active_snapshot party = {0};
    const fdps_village_equipment equipment[4] = {0};
    party.header.roster_count = 4;
    party.roster[3].character_id = 1;
    party.roster[3].icon_id = preview ? 1 : 16;
    const unsigned x = preview ? 12 : 14, y = preview ? 134 : 158;
    uint8_t pixels[VGA_W * VGA_H] = {0};
    bool found = false;
    if (!fdps_opening_scene_set_palette(scene, palette)) return false;
    /* step0013 的选中条色号 8 是 RGB(32,134,65)。先按 FDE.PAL 混色，显示时再轮转色带。 */
    uint8_t display[VGA_PALETTE_SIZE];
    SDL_memcpy(display, palette, sizeof(display));
    if (preview) fdps_opening_scene_menu_palette(display, 2);
    for (unsigned stage = 22; stage <= 23; ++stage) {
        party.header.stage = (uint8_t)stage;
        for (unsigned pose = 0; pose < 3; ++pose) {
            if (preview) {
                if (!fdps_opening_scene_shop_equipment(scene, &party, equipment, 3, 3, pose * 6, pixels)) return false;
            } else if (!fdps_opening_scene_shop_members(scene, &party, 0, 0, pose * 6, pixels)) return false;
            uint8_t rgb[24 * 24 * 3];
            for (unsigned i = 0; i < 24 * 24; ++i) {
                unsigned index = pixels[(y + i / 24) * VGA_W + x + i % 24];
                for (unsigned c = 0; c < 3; ++c) {
                    uint8_t value = display[index * 3 + c];
                    rgb[i * 3 + c] = (uint8_t)((value << 2) | (value >> 4));
                }
            }
            if (SDL_crc32(0, rgb, sizeof(rgb)) == (preview ? 0x4d2fe9c5u : 0x143be76eu)) {
                if (stage < 23) return SDL_SetError("Early shop icon dimmed");
                found = true;
            }
        }
    }
    return found || SDL_SetError("Stage 23 shop icon does not match original palette blending");
}

/* depart-15 的 step0001。FDETXT16.TXT 第 1 段在六字标题之后还有一个换行。 */
static bool check_manual_title_line(fdps_opening_scene *scene, const uint8_t *palette) {
    fdps_manual_slot slots[FDPS_SAVE_MANUAL_SLOTS] = {0};
    uint8_t pixels[VGA_W * VGA_H], rgb[97 * 17 * 3];
    slots[0].header.stage = slots[1].header.stage = UINT8_MAX;
    slots[2].header.stage = 15;
    slots[2].header.roster_count = 1;
    slots[2].roster[0].level = 27;
    for (unsigned load = 0; load <= 1; ++load) {
        if (!fdps_opening_scene_draw_slots(scene, load != 0, slots, pixels)) return false;
        for (unsigned i = 0; i < 97 * 17; ++i) {
            const unsigned index = pixels[(151 + i / 97) * VGA_W + 130 + i % 97];
            for (unsigned c = 0; c < 3; ++c) {
                const uint8_t v = palette[3 * index + c];
                rgb[3 * i + c] = (uint8_t)((v << 2) | (v >> 4));
            }
        }
        if (SDL_crc32(0, rgb, sizeof(rgb)) != 0xab804091u) return SDL_SetError("Bad title on slot page %u", load);
    }
    return true;
}

static bool check_stage_three_village_display(const fdps_disc *disc, const fdps_resume_state *state) {
    const fdps_active_snapshot *party = &state->snapshot;
    fdps_opening_scene *scene = fdps_opening_scene_create(disc);
    uint8_t pixels[VGA_W * VGA_H] = {0};
    const fdps_village_equipment equipment[3] = {0};
    const uint8_t members[] = {0, 1, 2};
    fdps_village_stock stock;
    /* 原版 SELBAR.CEL 第 2 帧右沿为色号 8，止于屏幕第 310 列。 */
    const bool ok = scene && fdps_opening_scene_load_village(scene) &&
        fdps_opening_scene_shop_members(scene, party, 0, 2, 0, pixels) && pixels[136 * VGA_W + 310] == 8 &&
        fdps_opening_scene_shop_equipment(scene, party, equipment, 0, 2, 0, pixels) && pixels[142 * VGA_W + 310] == 8 &&
        fdps_opening_scene_church_ranks(scene, party, members, party->roster, 3, 2, 0, pixels) && pixels[136 * VGA_W + 310] == 8 &&
        fdps_resume_read_village_stock(disc, 3, FDPS_SHOP_WEAPON, &stock) && stock.count == 10 &&
        fdps_opening_scene_shop_stock(scene, &stock, 0, 0, 0, pixels) &&
        fdps_opening_scene_shop_stock(scene, &stock, 4, 9, 0, pixels) &&
        check_late_shop_icon(scene, state->palette, false) && check_late_shop_icon(scene, state->palette, true) &&
        check_manual_title_line(scene, state->palette);
    fdps_opening_scene_close(scene);
    return ok;
}

static bool check_stage_three_cursor_bounds(fdps_session *session) {
    const fdps_saved_cell start = fdps_session_cursor(session);
    if (!fdps_session_move_field_cursor(session, 23 - start.x, 23 - start.y) ||
        fdps_session_move_field_cursor(session, 1, 0) || fdps_session_move_field_cursor(session, 0, 1))
        return SDL_SetError("Stage 3 cursor can cross the original base-map boundary");
    const fdps_saved_cell edge = fdps_session_cursor(session);
    if (edge.x != 23 || edge.y != 23 || !fdps_session_move_field_cursor(session, start.x - edge.x, start.y - edge.y))
        return SDL_SetError("Stage 3 rejected edge input changed the cursor");
    fdps_active_snapshot previous = session->active.snapshot;
    previous.header.cursor = (fdps_saved_cell){24, 25};
    fdps_resume_pending *pending = fdps_resume_begin_active(session->disc, &previous, NULL);
    const fdps_resume_state *candidate = fdps_resume_pending_scene(pending);
    const fdps_saved_cell restored = candidate ? fdps_resume_field_cursor(candidate) : (fdps_saved_cell){0};
    const bool ok = candidate && candidate->snapshot.header.cursor.x == 24 && candidate->snapshot.header.cursor.y == 25 &&
                    restored.x == 23 && restored.y == 23;
    fdps_resume_cancel(&pending);
    return ok || SDL_SetError("Stage 3 old port save should display the cursor at the original map boundary");
}

static bool match_common_result(fdps_disc *disc, const char *file, unsigned stage) {
    fdps_session session = {.disc = disc};
    bool ok = true;
    for (unsigned room = stage == 10 ? 1 : 0; ok && room <= (stage == 10 ? 3u : 0u); ++room) {
        if (stage == 9 || stage == 23)
            ok = fdps_session_begin_load(&session, file, 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK;
        else ok = fdps_save_load_active(file, &session.active.snapshot);
        if (ok) ok = check_common_result(&session, stage, room);
    }
    if (ok && stage == 3) {
        const unsigned slot = 4;
        fdps_field_loot loot[FDPS_SAVE_ACTOR_CAPACITY];
        ok = fdps_session_begin_load(&session, file, 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK &&
             check_stage_three_cursor_bounds(&session) &&
             check_stage_three_village_display(disc, &session.active);
        if (ok) {
            fdps_save_set_unit_hp(&session.active.snapshot.actors[slot], 0);
            ok = fdps_session_field_loot(&session, loot) == 1 && loot[0].source == slot &&
                loot[0].kind == FDPS_FIELD_LOOT_DEFEAT && loot[0].value == 25;
            fdps_session_remove_field_fallen(&session, &slot, 1);
            ok = (ok && fdps_session_field_outcome(&session) == FDPS_FIELD_UNRESOLVED &&
                fdps_session_commit_fallen_result(&session, loot) &&
                fdps_session_field_outcome(&session) == FDPS_FIELD_DEFEATED_BY_EVENT) ||
                SDL_SetError("Stage 3 role 1 fall must allow dialogue 25 before committing defeat");
        }
    }
    fdps_session_close(&session);
    return ok;
}

/* sub_3AE80 @0x3ae80 判断固定槽 77，sub_3B0B0 @0x3b0b0 只在支线结束后恢复角色编号 0 至 11。 */
/* sub_3AE80 @0x3ae80、sub_3B3D0 @0x3b3d0 均优先处理对手退场，收框后才交换物品。 */
static bool check_duel_outcomes(fdps_session *session, unsigned opponent, unsigned win_fragment, uint8_t reward) {
    const fdps_active_snapshot initial = session->active.snapshot;
    fdps_active_snapshot *battle = &session->active.snapshot;
    const fdps_field_outcome previous[] = {FDPS_FIELD_UNRESOLVED, FDPS_FIELD_DEFEATED_BY_EVENT, FDPS_FIELD_WON};
    for (unsigned fallen = 0; fallen < 4; ++fallen) {
        for (unsigned bag = 0; bag < 3; ++bag) {
            for (unsigned prior = 0; prior < SDL_arraysize(previous); ++prior) {
                *battle = initial;
                session->victory_dialogue = (fdps_field_story){0};
                session->field_event_defeat = prior == 1;
                session->field_victory = prior == 2;
                battle->actors[4].flags |= fallen & 1;
                battle->actors[opponent].flags |= (fallen >> 1) & 1;
                fdps_saved_item *last = &battle->actors[4].items[7];
                if (bag) *last = (fdps_saved_item){.id = 194, .flags = bag == 1 ? FDPS_SAVED_ITEM_EMPTY : 0};
                const fdps_saved_item before = *last;
                uint8_t fragment;
                fdps_field_outcome result = fdps_session_query_field_outcome(session, &fragment);
                if (!fallen) {
                    if (result != previous[prior]) return SDL_SetError("Duel overwrote a pending battle result");
                    continue;
                }
                const unsigned dialogue = fallen & 2 ? win_fragment : win_fragment + 1;
                if (result != FDPS_FIELD_VICTORY_DIALOGUE || fragment != dialogue || SDL_memcmp(last, &before, sizeof(before)) ||
                    fdps_session_finish_victory_dialogue(session, dialogue + 2) ||
                    !fdps_session_finish_victory_dialogue(session, dialogue) || fdps_session_field_outcome(session) != FDPS_FIELD_WON)
                    return SDL_SetError("Stage %u duel outcome %u, inventory %u, previous %u", battle->header.stage, fallen, bag, prior);
                fdps_saved_item expected = before;
                if ((fallen & 2) && bag != 2) expected = (fdps_saved_item){.id = reward};
                if (SDL_memcmp(last, &expected, sizeof(expected))) return SDL_SetError("Duel changed the wrong item");
            }
        }
    }
    *battle = initial;
    session->field_event_defeat = session->field_victory = false;
    session->victory_dialogue = (fdps_field_story){0};
    return true;
}

static bool stage18_duel_branch(fdps_session *session, const char *file, bool refuse) {
    if (!fdps_session_begin_load(session, file, 0) || fdps_session_commit(session, NULL, NULL) != FDPS_DISC_OK)
        return false;
    fdps_active_snapshot *battle = &session->active.snapshot;
    const unsigned count = battle->header.actor_count;
    if (battle->header.stage != 18 || (count != 54 && count != 77) || fdps_save_unit_hp(&battle->actors[10]) != 1)
        return SDL_SetError("Unexpected stage 18 duel fixture");
    const fdps_saved_item original_item = battle->actors[4].items[7];
    if (original_item.id != 165 || original_item.flags || battle->terrain_state[17])
        return SDL_SetError("Expected the stage 14 reward before the duel");
    fdps_save_set_unit_hp(&battle->actors[10], 0);
    for (unsigned flags = 0; flags < 32; ++flags) {
        battle->header.turn = (flags & 1) ? 21 : 20;
        battle->actors[10].flags = (flags >> 1) & 1;
        battle->actors[0].flags = (flags >> 2) & 1;
        battle->actors[4].flags = (flags >> 3) & 1;
        battle->actors[4].items[7].id = (flags & 16) ? 165 : 0;
        for (unsigned prior = 0; prior < 3; ++prior) {
            session->field_victory = prior == 2;
            session->field_event_defeat = prior == 1;
            fdps_field_outcome expected = FDPS_FIELD_UNRESOLVED;
            if (prior == 1) expected = FDPS_FIELD_DEFEATED_BY_EVENT;
            else if (prior == 0 && (flags & 4)) expected = FDPS_FIELD_LEADER_FALLEN;
            else if (prior == 2 || (flags & 2))
                expected = ((flags & 25) == 16) ? FDPS_FIELD_VICTORY_STORY : FDPS_FIELD_WON;
            if (fdps_session_field_outcome(session) != expected)
                return SDL_SetError("Stage 18 decision differs for flags %u, previous %u", flags, prior);
        }
    }
    session->field_victory = session->field_event_defeat = false;
    battle->actors[0].flags = battle->actors[4].flags = 0;
    battle->actors[10].flags = FDPS_SAVED_UNIT_ABSENT;
    battle->actors[4].items[7] = original_item;
    battle->header.turn = count == 77 ? 6 : 1;
    fdps_field_story_step step;
    fdps_active_snapshot result;
    if (fdps_session_field_outcome(session) != FDPS_FIELD_VICTORY_STORY || battle->header.actor_count != count ||
        !fdps_session_step_victory_story(session, false, &step) || step.kind != FDPS_STORY_DIALOGUE || step.fragment != 13 ||
        !session->field_victory || battle->header.actor_count != count + 1 || battle->actors[count].character_id != 35 ||
        fdps_session_prepare_victory(session, &result, NULL))
        return SDL_SetError("Stage 18 group 2 or invitation order differs");
    const fdps_active_snapshot question = *battle;
    if (!fdps_session_step_victory_story(session, false, &step) || step.kind != FDPS_STORY_QUESTION ||
        step.fragment != 14 || step.portrait != 35 ||
        !fdps_session_step_victory_story(session, refuse, &step) || step.kind != FDPS_STORY_DIALOGUE ||
        step.fragment != (refuse ? 15 : 16) || SDL_memcmp(battle, &question, sizeof(question)) ||
        !fdps_session_step_victory_story(session, false, &step) || step.kind != FDPS_STORY_DONE ||
        battle->terrain_state[17] != 1 || session->field_victory != refuse)
        return SDL_SetError("Stage 18 invitation committed outside its reply");
    for (unsigned i = 0; i < FDPS_SAVE_ACTOR_CAPACITY; ++i) {
        uint8_t expected = !refuse && i < 77 && i != 4 ? 1 : question.actors[i].flags;
        if (battle->actors[i].flags != expected) return SDL_SetError("Stage 18 duel changed slot %u incorrectly", i);
    }
    if (!refuse) {
        uint8_t fragment = 0;
        if (count == 77) {
            if (!check_duel_outcomes(session, 77, 17, 166)) return false;
            battle->actors[4].flags = FDPS_SAVED_UNIT_ABSENT;
            if (fdps_session_query_field_outcome(session, &fragment) != FDPS_FIELD_VICTORY_DIALOGUE || fragment != 18)
                return SDL_SetError("Missing stage 18 duel loss dialogue");
        }
        battle->actors[77].flags |= FDPS_SAVED_UNIT_ABSENT;
        if (fdps_session_query_field_outcome(session, &fragment) != FDPS_FIELD_VICTORY_DIALOGUE || fragment != 17 ||
            battle->actors[4].items[7].id != 165 || !fdps_session_finish_victory_dialogue(session, 17) ||
            battle->actors[4].items[7].id != 166 || battle->actors[4].items[7].flags)
            return SDL_SetError("Stage 18 did not exchange the duel reward after fragment 17");
    }
    if (!fdps_session_prepare_victory(session, &result, NULL)) return false;
    for (unsigned i = 0; i < result.header.actor_count; ++i) {
        fdps_saved_unit expected = battle->actors[i];
        if (expected.character_id <= 11) {
            expected.flags = 0;
            fdps_save_set_unit_hp(&expected, fdps_save_unit_max_hp(&expected));
            fdps_save_set_unit_mp(&expected, fdps_save_unit_max_mp(&expected));
        }
        if (SDL_memcmp(&result.actors[i], &expected, sizeof(expected)))
            return SDL_SetError("Stage 18 victory changed unit %u incorrectly", i);
    }
    return true;
}

static bool match_stage18_duel(fdps_disc *disc, const char *file) {
    unsigned reward;
    if (!fdps_resume_enemy_reward(disc, 18, 35, &reward) || reward != 56)
        return SDL_SetError("Stage 18 duel experience differs from the original resource");
    fdps_session session = {.disc = disc};
    bool ok = stage18_duel_branch(&session, file, false) && stage18_duel_branch(&session, file, true);
    fdps_session_close(&session);
    return ok;
}

static bool match_duel_roster(fdps_disc *disc, const char *file, const char *directory, unsigned stage) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *battle = &session.active.snapshot;
    fdps_active_snapshot victory;
    fdps_saved_unit original[14];
    const unsigned opponent = stage == 18 ? 77u : 82u;
    const unsigned members = stage == 18 ? 13u : 14u;
    const unsigned reward_fragment = stage == 18 ? 17u : 25u;
    const size_t bytes = members * sizeof(*original);
    if (!fdps_save_load_active(file, battle) || battle->header.stage != stage || battle->header.actor_count != opponent + 1 ||
        battle->header.roster_count != members || !battle->terrain_state[17])
        return SDL_SetError("Expected the stage %u duel", stage);
    if (!read_reward_sample(directory, "OUTCOME", "-ACTORS", battle->actors, (opponent + 1) * sizeof(battle->actors[0])) ||
        !read_reward_sample(directory, stage == 18 ? "WIN18" : "WIN23", "-ROSTER", original, bytes)) return false;
    uint8_t fragment;
    if (fdps_session_query_field_outcome(&session, &fragment) != FDPS_FIELD_VICTORY_DIALOGUE ||
        fragment != reward_fragment + !(battle->actors[opponent].flags & FDPS_SAVED_UNIT_ABSENT) ||
        !fdps_session_finish_victory_dialogue(&session, fragment) ||
        !fdps_session_prepare_victory(&session, &victory, NULL)) return false;
    for (size_t i = 0; i < bytes; ++i) {
        if (((const uint8_t *)victory.roster)[i] != ((const uint8_t *)original)[i])
            return SDL_SetError("Stage %u fragment %u roster differs at member %zu byte %zu",
                                stage, fragment, i / sizeof(*original), i % sizeof(*original));
    }
    printf("Stage %u fragment %u: all %zu original roster bytes match\n", stage, fragment, bytes);
    return true;
}

/* sub_3A4B0 @0x3a4b0 先判主角失败，再等片段 13 返回。sub_3A520 @0x3a520 接管战后流程。 */
static bool match_stage2_result(fdps_disc *disc, const char *file) {
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *battle = &session.active.snapshot;
    if (!fdps_save_load_active(file, battle)) return false;
    if (battle->header.stage != 2 || battle->header.actor_count != 5 || battle->header.roster_count != 3)
        return SDL_SetError("Unexpected stage 2 fixture");
    const fdps_field_outcome outcomes[] = {FDPS_FIELD_UNRESOLVED, FDPS_FIELD_LEADER_FALLEN,
                                           FDPS_FIELD_VICTORY_DIALOGUE, FDPS_FIELD_LEADER_FALLEN};
    uint8_t fragment;
    for (unsigned flags = 0; flags < SDL_arraysize(outcomes); ++flags) {
        battle->actors[0].flags = (uint8_t)(flags & 1u);
        battle->actors[4].flags = (uint8_t)(flags >> 1);
        if (fdps_session_query_field_outcome(&session, &fragment) != outcomes[flags] ||
            fragment != (flags == 2 ? 13u : 0u)) return SDL_SetError("Stage 2 outcome, flags %u", flags);
    }
    battle->actors[0].flags = 0;
    fdps_active_snapshot result;
    if (fdps_session_prepare_victory(&session, &result, NULL) || fdps_session_finish_victory_dialogue(&session, 14))
        return SDL_SetError("Stage 2 victory committed before the objective dialogue");
    const fdps_opening_view field = {.scene = &session.active};
    fdps_opening *objective = fdps_opening_begin_field_dialogue(field, 13);
    fdps_opening_scene *scene = fdps_opening_scene_create(disc);
    const expected_dialogue before = {2, 13, 2}, win = {2, 14, 8};
    bool alternate = true;
    bool ok = objective && scene && check_script_pages(objective, scene, &before, 1) &&
              fdps_session_finish_victory_dialogue(&session, 13) &&
              fdps_session_field_outcome(&session) == FDPS_FIELD_WON &&
              !fdps_session_finish_victory_dialogue(&session, 13) &&
              fdps_session_prepare_victory(&session, &result, &alternate);
    fdps_opening_close(objective);
    if (ok && (alternate || fdps_save_unit_hp(&result.actors[4]) || !fdps_save_unit_hp(&battle->actors[4]) ||
               SDL_memcmp(result.roster[0].items, battle->actors[0].items, sizeof(result.roster[0].items))))
        ok = SDL_SetError("Stage 2 victory changed the source battle or failed to prepare the roster");
    fdps_opening *story = ok ? fdps_opening_begin_victory(disc, &result, 0, 0, alternate) : NULL;
    fdps_opening *chapter = NULL;
    ok = story && !SDL_strcmp(fdps_opening_victory_info(story)->script, "WIN02.DAT") &&
         fdps_opening_victory_info(story)->next_stage == 3 && check_script_pages(story, scene, &win, 1);
    if (ok) {
        const fdps_opening_view view = fdps_opening_current(story);
        ok = (view.camera_x == 19 * FDPS_TILE_PREVIEW_SIDE && view.camera_y == 10 * FDPS_TILE_PREVIEW_SIDE) ||
             SDL_SetError("WIN02 dialogue moved the script camera to (%d,%d)", view.camera_x, view.camera_y);
    }
    if (ok) {
        result = fdps_opening_current(story).scene->snapshot;
        result.header.stage = 3;
        uint16_t costs[FDPS_SAVE_ROSTER_CAPACITY];
        if (fdps_session_village_revive(&result, costs)) chapter = fdps_opening_begin_chapter(disc, &result, 3);
        const expected_dialogue pages[] = {{3,9,5}, {3,10,1}, {3,11,1}, {3,12,8}, {3,15,1}, {3,16,1},
                                           {3,17,1}, {3,18,1}, {3,13,1}, {3,19,2}, {3,20,3}, {3,21,4}, {3,22,3}};
        ok = chapter && check_script_pages(chapter, scene, pages, SDL_arraysize(pages));
    }
    if (ok) {
        const fdps_active_snapshot *next = &fdps_opening_current(chapter).scene->snapshot;
        ok = (next->header.stage == 3 && next->header.turn == 1 && next->header.actor_count == 26 &&
              next->header.roster_count == 4 && next->roster[3].character_id == 1 &&
              next->header.cursor.x == 5 && next->header.cursor.y == 14) || SDL_SetError("Stage 3 deployment or recruitment differs");
        if (ok) printf("Stage 2: 2 objective pages, 8 victory pages, 32 chapter pages, stage 3 turn 1, "
                       "%u actors, 4 roster, cursor (%u,%u)\n", next->header.actor_count, next->header.cursor.x, next->header.cursor.y);
    }
    fdps_opening_close(chapter);
    fdps_opening_scene_close(scene);
    fdps_opening_close(story);
    return ok;
}

static bool match_stage17_result(fdps_disc *disc, const char *file) {
    fdps_active_snapshot original;
    if (!fdps_save_load_active(file, &original)) return false;
    if (original.header.stage != 17 || original.header.turn != 13 || original.header.actor_count != 60 ||
        original.header.roster_count != 12 || fdps_save_unit_hp(&original.actors[57]) != 338)
        return SDL_SetError("Expected the original stage 17 turn-13 save");
    fdps_session session = {.disc = disc};
    fdps_active_snapshot *battle = &session.active.snapshot;
    fdps_active_snapshot after = original;
    for (unsigned flags = 0; flags < 4; ++flags) {
        *battle = original;
        if (flags & 1) battle->actors[57].flags |= FDPS_SAVED_UNIT_ABSENT;
        if (flags & 2) battle->actors[0].flags |= FDPS_SAVED_UNIT_ABSENT;
        fdps_field_outcome expected = flags & 2 ? FDPS_FIELD_LEADER_FALLEN :
                                      flags & 1 ? FDPS_FIELD_WON : FDPS_FIELD_UNRESOLVED;
        if (fdps_session_field_outcome(&session) != expected) return SDL_SetError("Stage 17 outcome, flags %u", flags);
        bool untouched = true;
        if (expected != FDPS_FIELD_WON && (fdps_session_prepare_victory(&session, &after, &untouched) ||
            !untouched || SDL_memcmp(&after, &original, sizeof(after)))) return SDL_SetError("Unwon battle changed output");
    }
    static const struct { bool item; unsigned matching; } cases[] = {{false, 0}, {true, 0}, {false, 9}, {true, 8}, {true, 9}};
    for (unsigned i = 0; i < SDL_arraysize(cases); ++i) {
        *battle = original;
        battle->actors[57].flags |= FDPS_SAVED_UNIT_ABSENT;
        for (unsigned slot = 0; slot < cases[i].matching; ++slot)
            battle->actors[slot].icon_id = battle->actors[slot].character_id;
        if (cases[i].matching == 8) battle->actors[8].flags |= FDPS_SAVED_UNIT_ABSENT;
        if (cases[i].item) battle->actors[0].items[1] = (fdps_saved_item){.id = 169};
        const fdps_active_snapshot before = *battle;
        const bool trade = cases[i].item && cases[i].matching == 9;
        bool alternate = !trade;
        if (!fdps_session_prepare_victory(&session, &after, &alternate)) return false;
        if (alternate != trade || SDL_memcmp(battle, &before, sizeof(before))) return SDL_SetError("Stage 17 branch %u", i);
        fdps_saved_unit expected[FDPS_SAVE_ACTOR_CAPACITY];
        SDL_memcpy(expected, before.actors, sizeof(expected));
        for (unsigned slot = 0; slot < before.header.actor_count; ++slot)
            if (!expected[slot].side) fdps_save_set_unit_hp(&expected[slot], 0);
        if (trade) {
            fdps_saved_item *items = expected[0].items;
            SDL_memmove(items + 1, items + 2, 6 * sizeof(*items));
            items[6] = (fdps_saved_item){.id = 219};
            items[7].flags = FDPS_SAVED_ITEM_EMPTY;
        }
        if (SDL_memcmp(after.actors, expected, sizeof(expected)) ||
            SDL_memcmp(after.roster[0].items, expected[0].items, sizeof(expected[0].items)))
            return SDL_SetError("Stage 17 actor records or roster item transfer, branch %u", i);
        if ((!i || trade) && !check_stage17_handoff(disc, &after, alternate)) return false;
    }
    puts("Stage 17: 4 field outcomes, 5 branches, 19/26 victory pages, both chapter 18 openings (6 pages, 54 actors, 13 roster)");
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
    bool alternate = true;
    if (!fdps_session_prepare_victory(&session, &after, &alternate) || alternate || SDL_memcmp(&after, battle, sizeof(after))) {
        SDL_SetError("WIN26 must not spend quest items before the bad ending");
        goto done;
    }
    battle->actors[0].items[0] = (fdps_saved_item){.id = 179};
    battle->actors[3].items[0] = (fdps_saved_item){.id = 220};
    const fdps_saved_unit before[2] = {battle->actors[0], battle->actors[3]};
    if (fdps_session_stage26_bad_ending(battle) || !fdps_session_prepare_victory(&session, &after, &alternate) || !alternate ||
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
    const bool village_stock = argc == 4 && !SDL_strcmp(argv[3], "--village-stock");
    const bool church_rank = argc == 6 && !SDL_strcmp(argv[3], "--church-rank");
    if (!village_stock && argc != 3 && (argc < 5 || argc > 8)) return 2;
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
    const bool equipment = argc == 6 && !SDL_strcmp(argv[3], "--field-equipment");
    const bool field_mp = argc == 6 && !SDL_strcmp(argv[3], "--field-mp");
    const bool field_stats = argc == 6 && !SDL_strcmp(argv[3], "--field-stat-items");
    const bool field_targeting = argc == 6 && !SDL_strcmp(argv[3], "--field-targeting");
    const bool special_aim = argc == 6 && !SDL_strcmp(argv[3], "--field-special-aim");
    const bool field_reusable = argc == 6 && !SDL_strcmp(argv[3], "--field-reusable");
    const bool field_damage = argc == 6 && !SDL_strcmp(argv[3], "--field-damage");
    const bool field_settings = argc == 6 && !SDL_strcmp(argv[3], "--field-settings");
    const bool field_information = argc == 5 && !SDL_strcmp(argv[3], "--field-information");
    const bool field_overview = argc == 5 && !SDL_strcmp(argv[3], "--field-overview");
    const bool ai_chest = argc == 6 && !SDL_strcmp(argv[3], "--ai-chest");
    const bool ai_mode11 = argc == 6 && !SDL_strcmp(argv[3], "--ai-mode11");
    const bool ai_quake = argc == 6 && !SDL_strcmp(argv[3], "--ai-quake");
    const bool group_heal = argc == 6 && !SDL_strcmp(argv[3], "--group-heal");
    const bool support_spell = argc == 6 && !SDL_strcmp(argv[3], "--support-spell");
    const bool status_spell13 = argc == 5 && !SDL_strcmp(argv[3], "--status-spell13");
    const bool backdrop_spell = argc == 6 && !SDL_strcmp(argv[3], "--backdrop-spell");
    const bool player_quake = argc == 6 && (!SDL_strcmp(argv[3], "--player-quake") || !SDL_strcmp(argv[3], "--player-quake11"));
    const bool ai_revival = argc == 6 && !SDL_strcmp(argv[3], "--ai-revival");
    const bool field_story = argc == 6 && (!SDL_strcmp(argv[3], "--field-story-a") ||
                             !SDL_strcmp(argv[3], "--field-story-b") || !SDL_strcmp(argv[3], "--field-story-c"));
    const bool give = argc == 6 && !SDL_strcmp(argv[3], "--field-give");
    const bool spell_damage = argc == 6 && !SDL_strcmp(argv[3], "--field-spell-damage");
    const bool ally_spell_damage = argc == 6 && !SDL_strcmp(argv[3], "--field-ally-spell-damage");
    const bool march_open = argc == 6 && !SDL_strcmp(argv[3], "--march-open");
    const bool march_reply = argc == 6 && !SDL_strcmp(argv[3], "--march-reply");
    const bool reinforcement_arrival = argc == 7 && !SDL_strcmp(argv[3], "--reinforcement-arrival");
    const bool strategy_arrival = argc == 7 && !SDL_strcmp(argv[3], "--strategy-arrival");
    const bool map07_arrival = argc == 7 && !SDL_strcmp(argv[3], "--map07-arrival");
    const bool landing_event = argc == 7 && !SDL_strcmp(argv[3], "--landing-event");
    const bool stage26_result = argc == 5 && !SDL_strcmp(argv[3], "--stage26-result");
    const bool stage18 = (argc == 5 && (!SDL_strcmp(argv[3], "--stage18-result") || !SDL_strcmp(argv[3], "--stage18-duel"))) ||
                         (argc == 6 && !SDL_strcmp(argv[3], "--stage18-duel-roster"));
    const bool stage19 = argc == 5 && !SDL_strcmp(argv[3], "--stage19-result");
    const bool stage20 = argc == 5 && !SDL_strcmp(argv[3], "--stage20-result");
    const bool stage21 = argc == 5 && !SDL_strcmp(argv[3], "--stage21-result");
    const bool stage22 = argc == 5 && !SDL_strcmp(argv[3], "--stage22-result");
    const bool stage23_roster = argc == 6 && !SDL_strcmp(argv[3], "--stage23-duel-roster");
    const bool stage23 = stage23_roster || (argc == 5 && !SDL_strcmp(argv[3], "--stage23-result"));
    const bool stage24 = argc == 5 && !SDL_strcmp(argv[3], "--stage24-result");
    const bool stage25 = argc == 5 && !SDL_strcmp(argv[3], "--stage25-result");
    const bool stage27 = argc == 5 && !SDL_strcmp(argv[3], "--stage27-result");
    const bool stage28 = argc == 5 && !SDL_strcmp(argv[3], "--stage28-result");
    const bool player_spell = argc == 6 && !SDL_strcmp(argv[3], "--player-spell");
    const bool expanded_spell = argc == 6 && !SDL_strcmp(argv[3], "--expanded-spell");
    const bool cd2 = church_rank || final_field || final_field_clock || final_target_clock || final_target_sequence || resumed_field_clock ||
                     final_victory || final_dialogue || final_raster || player_quake || group_heal || support_spell || status_spell13 || backdrop_spell ||
                     spell_damage || ai_attack || ai_reward || ai_round || ai_returns || ai_chest || ai_revival || round_rest || equipment || give || field_mp || field_stats || field_targeting || special_aim || field_reusable || field_damage || field_settings || field_information || field_overview || field_story ||
                     march_open || march_reply || final_arrival || stage18 || stage19 || stage20 || stage21 || stage22 ||
                     stage23 || stage24 || stage25 || stage27 || stage28 ||
                     stage26_result || player_spell || expanded_spell ||
                     ((turn_event || ordered_turn_event || ai_spell || strategy_arrival || reinforcement_arrival || landing_event) &&
                      SDL_atoi(argv[6]) > 25);
    bool ok = fdps_disc_init(&disc, argv[1], cd2 ? NULL : argv[2], cd2 ? argv[2] : NULL) == 0;
    if (ok && village_stock) ok = print_village_stock(&disc);
    else if (ok && equipment) ok = match_field_equipment(&disc, argv[4], argv[5]);
    else if (ok && (field_mp || field_stats)) ok = match_field_item_result(&disc, argv[4], argv[5], field_stats);
    else if (ok && field_targeting) ok = match_field_item_targeting(&disc, argv[4], argv[5]);
    else if (ok && special_aim) ok = match_special_item_aim(&disc, argv[4], argv[5]);
    else if (ok && field_reusable) ok = match_reusable_hp(&disc, argv[4], argv[5]);
    else if (ok && field_damage) ok = match_field_damage(&disc, argv[4], argv[5]);
    else if (ok && field_settings) ok = match_field_settings(&disc, argv[4], argv[5]);
    else if (ok && field_information) ok = match_field_information(&disc, argv[4]);
    else if (ok && field_overview) ok = match_field_overview(&disc, argv[4]);
    else if (ok && ai_chest) ok = match_ai_chest(&disc, argv[4], argv[5]);
    else if (ok && group_heal) ok = match_group_heal(&disc, argv[4], argv[5]);
    else if (ok && support_spell) ok = match_support_spell(&disc, argv[4], argv[5]);
    else if (ok && status_spell13) ok = match_status_spell13(&disc, argv[4]);
    else if (ok && backdrop_spell) ok = match_backdrop_spell(&disc, argv[4], argv[5]);
    else if (ok && (ai_mode11 || ai_quake)) ok = match_ai_mode11(&disc, argv[4], argv[5], ai_quake);
    else if (ok && player_quake) ok = match_player_quake(&disc, argv[4], argv[5], !SDL_strcmp(argv[3], "--player-quake11") ? 11 : 10);
    else if (ok && ai_revival) ok = match_ai_revival(&disc, argv[4], argv[5]);
    else if (ok && field_story) ok = match_story_items(&disc, argv[4], argv[5], argv[3][SDL_strlen(argv[3])-1]);
    else if (ok && give) ok = match_field_give(&disc, argv[4], argv[5]);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage1-result")) ok = match_common_result(&disc, argv[4], 1);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage2-result")) ok = match_stage2_result(&disc, argv[4]);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage3-result")) ok = match_common_result(&disc, argv[4], 3);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage4-result")) ok = match_common_result(&disc, argv[4], 4);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage5-result")) ok = match_common_result(&disc, argv[4], 5);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--map46-actors")) ok = match_story_actors(&disc, argv[4], argv[5], 46);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--map52-actors")) ok = match_story_actors(&disc, argv[4], argv[5], 52);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--map55-actors")) ok = match_story_actors(&disc, argv[4], argv[5], 55);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage6-result")) ok = match_common_result(&disc, argv[4], 6);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage8-result")) ok = match_common_result(&disc, argv[4], 8);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage9-result")) ok = match_common_result(&disc, argv[4], 9);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage10-result")) ok = match_common_result(&disc, argv[4], 10);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage11-result")) ok = match_common_result(&disc, argv[4], 11);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage12-result")) ok = match_common_result(&disc, argv[4], 12);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage13-result")) ok = match_common_result(&disc, argv[4], 13);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage14-result")) ok = match_common_result(&disc, argv[4], 14);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage15-result")) ok = match_common_result(&disc, argv[4], 15);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage16-result")) ok = match_common_result(&disc, argv[4], 16);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage18-result")) ok = match_common_result(&disc, argv[4], 18);
    else if (ok && stage19) ok = match_common_result(&disc, argv[4], 19);
    else if (ok && stage20) ok = match_common_result(&disc, argv[4], 20);
    else if (ok && stage21) ok = match_common_result(&disc, argv[4], 21);
    else if (ok && stage22) ok = match_common_result(&disc, argv[4], 22);
    else if (ok && stage23_roster) ok = match_duel_roster(&disc, argv[4], argv[5], 23);
    else if (ok && stage23) ok = match_common_result(&disc, argv[4], 23);
    else if (ok && stage24) ok = match_common_result(&disc, argv[4], 24);
    else if (ok && stage25) ok = match_common_result(&disc, argv[4], 25);
    else if (ok && stage27) ok = match_common_result(&disc, argv[4], 27);
    else if (ok && stage28) ok = match_common_result(&disc, argv[4], 28);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage18-duel")) ok = match_stage18_duel(&disc, argv[4]);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--stage18-duel-roster"))
        ok = match_duel_roster(&disc, argv[4], argv[5], 18);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--stage14-duel")) ok = match_stage14_duel(&disc, argv[4], argv[5]);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage14-rays")) ok = match_stage14_rays(&disc, argv[4]);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage17-result")) ok = match_stage17_result(&disc, argv[4]);
    else if (ok && stage26_result) ok = match_stage26_result(&disc, argv[4]);
    else if (ok && (player_spell || expanded_spell)) ok = match_player_spell(&disc, argv[4], argv[5], expanded_spell);
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--church")) ok = match_church(&disc, argv[4]);
    else if (ok && church_rank) ok = match_church_rank_slots(&disc, argv[4], argv[5]);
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
    else if (ok && argc == 5 && !SDL_strcmp(argv[3], "--stage7-result")) ok = match_stage7_results(argv[4]);
    else if (ok && argc == 6 && !SDL_strcmp(argv[3], "--map07-rescue")) ok = match_rescue_departure(&disc, argv[4], argv[5]);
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
