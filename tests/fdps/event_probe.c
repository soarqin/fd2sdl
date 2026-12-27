/* sub_2E030 @0x2e030 的选格查询和 0x6028c 分派的胜负检查。
 * 与 verify_fdps_callbacks.py 使用相同的未开箱地图、站位和活动档。 */
#include "fdps/session.h"
#include "fdps/opening.h"
#include <inttypes.h>
#include <stdio.h>

static fdps_session session;

static int cells(void) {
    fdps_resume_state *field = &session.active;
    uint8_t detail;
    uint16_t tile = 0;
    fdps_tile_attribute attribute = {0};
    field->detail = (fdps_resume_detail){1, 1, &detail};
    field->layers[0] = (fdps_resume_layer){1, 1, &tile, 1, &attribute};
    /* 传入同一格的细节号、地形属性和实际 MAP 记录。两个查询模式互不继承结果。 */
    unsigned stage, index, flags, event, mode;
    while (scanf("%u%u%u%u%u", &stage, &index, &flags, &event, &mode) == 5) {
        if (stage >= 30 || index > 255 || flags > 255 || event > 255 || mode > 255) return 1;
        field->snapshot.header.stage = (uint8_t)stage;
        detail = (uint8_t)index;
        attribute.flags = (uint8_t)flags;
        field->snapshot.stage_metadata[49 + 2 * index] = (uint8_t)event;
        field->snapshot.stage_metadata[50 + 2 * index] = (uint8_t)mode;
        for (unsigned query = 0; query < 2; ++query) {
            fdps_field_event_action action;
            if (!fdps_session_field_arrival(&session, (fdps_saved_cell){0, 0}, query, &action)) return 1;
            printf("%d%c", (int)action.code, query ? '\n' : ' ');
        }
    }
    return !feof(stdin);
}

static int outcome(const char *path) {
    fdps_active_snapshot initial;
    if (!fdps_save_load_active(path, &initial)) return 1;
    unsigned stage = initial.header.stage;
    if (stage != 0 && stage != 26 && stage != 29) return 1;
    unsigned target = stage == 0 ? 3 : stage == 26 ? 12 : 18;
    if (target >= initial.header.actor_count) return 1;
    for (unsigned leader = 0; leader <= 1; leader++)
        for (unsigned boss = 0; boss <= 1; boss++)
            for (unsigned ally = 0; ally < (stage == 0 ? 2u : 1u); ally++) {
                session.active.snapshot = initial;
                fdps_saved_unit *units = session.active.snapshot.actors;
                units[0].flags |= (uint8_t)leader;
                units[target].flags |= (uint8_t)boss;
                units[2].flags |= (uint8_t)ally;
                session.field_victory = stage == 29 && boss;
                uint8_t fragment;
                fdps_field_outcome result = fdps_session_query_field_outcome(&session, &fragment);
                if (result != FDPS_FIELD_WON && result != FDPS_FIELD_LEADER_FALLEN &&
                    result != FDPS_FIELD_ALLY_FALLEN && result != FDPS_FIELD_UNRESOLVED) return 1;
                printf("%u %u %u %u %u\n", leader, boss, ally,
                       result == FDPS_FIELD_WON ? 2u : result == FDPS_FIELD_UNRESOLVED ? 0u : 1u,
                       (unsigned)fragment);
            }
    return 0;
}

static void record(unsigned event, const fdps_field_story_step *step) {
    const fdps_active_snapshot *s = &session.active.snapshot;
    const fdps_resume_layer *base = session.active.layers;
    const fdps_resume_detail *detail = &session.active.detail;
    if (step->focus_frames) {
        fdps_opening_view view = {&session.active, 24*s->header.camera.x, 24*s->header.camera.y,
                                  24*s->header.cursor.x, 24*s->header.cursor.y, NULL};
        fdps_opening_motion motion = fdps_opening_focus_path(view, step->focus_cell);
        uint8_t hold = step->focus_frames;
        while (fdps_opening_focus_frame(&motion, &hold))
            printf("focus %d %d %d %d\n", motion.view.camera_x, motion.view.camera_y,
                   motion.view.cursor_x, motion.view.cursor_y);
    }
    printf("%u %u %u %u %u %u %u %u ", event, (unsigned)step->fragment,
           (unsigned)step->focus_frames, (unsigned)step->focus_cell.x, (unsigned)step->focus_cell.y,
           SDL_crc32(0, base->tiles, (size_t)base->width * base->height * sizeof(*base->tiles)),
           SDL_crc32(0, detail->cells, (size_t)detail->width * detail->height), (unsigned)s->header.actor_count);
    for (size_t i = 0; i < sizeof(s->terrain_state); ++i) printf("%02x", (unsigned)s->terrain_state[i]);
    putchar(' ');
    const uint8_t *bytes = (const uint8_t *)s->actors;
    for (size_t i = 0; i < s->header.actor_count * sizeof(*s->actors); ++i) printf("%02x", (unsigned)bytes[i]);
    putchar('\n');
}

/* sub_26180 @0x26180 先登记掉落，倒地后按 sub_1D990 @0x1d990 的顺序继续。 */
static bool fallen(const char *save, int count, char **sources, bool loaded) {
    fdps_active_snapshot initial;
    if (!fdps_save_load_active(save, &initial) ||
        !fdps_resume_load_icon_map(session.disc, initial.header.stage, initial.terrain_state, &session.active)) return false;
    session.active.snapshot = initial;
    fdps_active_snapshot *s = &session.active.snapshot;
    if (!fdps_resume_refresh_actor_icons(&session.active, session.disc)) return false;
    /* sub_23050 @0x23050 重新编号。新构造的输入不带旧缓存，只在探针的内存副本中投影实际图标索引。 */
    if (loaded) {
        for (unsigned i = 0; i < s->header.actor_count; ++i)
            s->actors[i].cache_slot = session.active.icons.actor_slots[i];
    }
    /* 第 25 关开场档有 80 个单位。原版实战的末击档已包含第 2 组，不能再次追加。 */
    if (s->header.stage == 25 && s->header.actor_count != 87 &&
        (s->header.actor_count != 80 || !fdps_opening_spawn_field_group(session.disc, &session.active, 2, 87)))
        return false;
    record(0, &(fdps_field_story_step){0});
    for (int i = 0; i < count; ++i) {
        unsigned index;
        char extra;
        if (sscanf(sources[i], "%u%c", &index, &extra) != 1 || index >= s->header.actor_count ||
            (s->actors[index].flags & FDPS_SAVED_UNIT_ABSENT)) return false;
        fdps_field_loot items[FDPS_SAVE_ACTOR_CAPACITY];
        fdps_save_set_unit_hp(&s->actors[index], 0);
        if (fdps_session_field_loot(&session, items) != 1 || items[0].kind != FDPS_FIELD_LOOT_EVENT ||
            items[0].source != index) return false;
        fdps_session_remove_field_fallen(&session, &index, 1);
        fdps_field_story story = {0};
        fdps_field_story_step step;
        do {
            if (!fdps_session_step_fallen_event(&session, items, 0, &story, false, &step) ||
                (step.kind != FDPS_STORY_DIALOGUE && step.kind != FDPS_STORY_DONE)) return false;
            record((unsigned)items[0].value, &step);
        } while (step.kind != FDPS_STORY_DONE);
        if (i == count - 1 && (items[0].value == 42 || items[0].value == 43)) {
            story = (fdps_field_story){0};
            if (!fdps_session_step_fallen_event(&session, items, 0, &story, false, &step) ||
                step.kind != FDPS_STORY_DONE) return false;
            record((unsigned)items[0].value, &step);
        }
    }
    return true;
}

/* 使用同一份战场存档和升级前的种子，核对 sub_1E370 @0x1e370 的五次取值和最终种子。 */
static bool growth(const char *save) {
    unsigned slot, amount;
    uint32_t seed;
    if (!fdps_save_load_active(save, &session.active.snapshot) ||
        scanf("%u%u%" SCNu32, &slot, &amount, &seed) != 3 || amount > 99) return false;
    session.field_random_state = seed;
    session.rule_options.level_up_growth = FD_GROWTH_RANDOM;
    uint8_t balance;
    if (!fdps_session_apply_field_growth(&session, slot, (uint8_t)amount, &balance)) return false;
    const fdps_saved_unit *unit = &session.active.snapshot.actors[slot];
    printf("%" PRIu32 " %u %u ", session.field_random_state, (unsigned)unit->level, (unsigned)balance);
    for (size_t i = 0; i < sizeof(*unit); ++i) printf("%02x", (unsigned)((const uint8_t *)unit)[i]);
    putchar('\n');
    return true;
}

int main(int argc, char **argv) {
    bool level = argc == 4 && !SDL_strcmp(argv[1], "--growth");
    bool loaded = argc >= 5 && !SDL_strcmp(argv[1], "--loaded-fallen");
    if (level || loaded || (argc >= 5 && !SDL_strcmp(argv[1], "--fallen"))) {
        fdps_disc disc = {0};
        session.disc = &disc;
        bool ok = fdps_disc_init(&disc, argv[2], NULL, NULL) == 0 &&
                  (level ? growth(argv[3]) : fallen(argv[3], argc-4, argv+4, loaded));
        if (!ok) fprintf(stderr, "Field event failed: %s\n", SDL_GetError());
        fdps_session_close(&session);
        fdps_disc_close(&disc);
        return !ok || fflush(stdout) || ferror(stdout);
    }
    if (argc != 2) return 1;
    int status = !SDL_strcmp(argv[1], "--cells") ? cells() : outcome(argv[1]);
    if (status) fprintf(stderr, "FDPS event probe failed: %s\n", SDL_GetError());
    return status || fflush(stdout) || ferror(stdout);
}
