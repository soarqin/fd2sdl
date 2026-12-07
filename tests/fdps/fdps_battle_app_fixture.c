/* 合成战场的规则输入，用于验收桌面提交、回合和关卡交接。 */
#include "fdps/launcher.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

static bool resolve_attack(const fdps_saved_unit *attacker, fdps_saved_cell landing,
                           const fdps_saved_unit *defender, fdps_attack_damage *damage, void *userdata) {
    (void)userdata;
    if (attacker->icon_id == 7 && landing.x == 0 && landing.y == 1) {
        if (defender->icon_id == 9) {
            *damage = (fdps_attack_damage){.strike = 24, .countered = fdps_save_unit_hp(defender) > 24};
            return true;
        }
        if (defender->icon_id == 8 && fdps_save_unit_hp(defender) == 350) {
            *damage = (fdps_attack_damage){.strike = 7, .countered = true};
            return true;
        }
    }
    if (defender->icon_id == 7 && defender->cell.x == 0 && defender->cell.y == 1) {
        if (attacker->icon_id == 8 && landing.x == 2 && landing.y == 1) {
            *damage = (fdps_attack_damage){.strike = 11};
            return true;
        }
        if (attacker->icon_id == 9 && landing.x == 1 && landing.y == 2) {
            *damage = (fdps_attack_damage){.strike = 37};
            return true;
        }
    }
    return SDL_SetError("Fixture rule rejected target");
}

static bool choose_enemy_action(const fdps_active_snapshot *snapshot, fdps_enemy_action *action, void *userdata) {
    (void)userdata;
    if (snapshot->header.stage != 17 || snapshot->header.turn != 5 || snapshot->header.actor_count != 5)
        return SDL_SetError("Unexpected fixture round");
    if (!(snapshot->actors[1].flags & FDPS_SAVED_UNIT_ACTED)) {
        if (fdps_save_unit_hp(&snapshot->actors[1]) == 343)
            *action = (fdps_enemy_action){.stage = 17, .turn = 5, .actor = 1, .landing = {2, 1}, .target = 0};
        else
            *action = (fdps_enemy_action){.stage = 17, .turn = 5, .actor = 1, .landing = {2, 0}, .target = FDPS_ACTION_WAIT};
        return true;
    }
    if (!(snapshot->actors[2].flags & FDPS_SAVED_UNIT_ACTED)) {
        *action = (fdps_enemy_action){.stage = 17, .turn = 5, .actor = 2, .landing = {1, 2}, .target = 0};
        return true;
    }
    return SDL_SetError("No fixture enemy action remains");
}

static fdps_stage_result next_stage(const fdps_active_snapshot *snapshot, fdps_active_snapshot *next, void *userdata) {
    (void)userdata;
    const unsigned stage = snapshot->header.stage;
    if ((stage != 17 && stage != 18) || snapshot->header.actor_count != 5) return FDPS_STAGE_UNCHANGED;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        if (!unit->side && !(unit->flags & FDPS_SAVED_UNIT_ABSENT)) return FDPS_STAGE_UNCHANGED;
    }
    *next = *snapshot;
    next->header.stage = stage == 17 ? 18 : 27;
    next->header.turn = 1;
    next->header.actor_count = 1;
    next->header.camera = (fdps_saved_cell){0, 0};
    next->header.cursor = next->actors[0].cell = (fdps_saved_cell){2, 2};
    next->actors[0].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    SDL_zeroa(next->stage_metadata);
    SDL_zeroa(next->terrain_state);
    return FDPS_STAGE_READY;
}

static unsigned phase_track(const fdps_active_snapshot *snapshot, fdps_battle_phase phase, void *userdata) {
    (void)userdata;
    switch (snapshot->header.stage) {
    case 17:
        if (snapshot->header.turn == 5 && snapshot->header.actor_count > 1) {
            const fdps_saved_unit *actor = &snapshot->actors[1];
            const unsigned hp = fdps_save_unit_hp(actor);
            if (hp == 350 || hp == 343) {
                if (phase == FDPS_PHASE_PLAYER) return 5;
                /* 重试时再查询会选到静音，便于识别重复选曲。 */
                return (actor->flags & FDPS_SAVED_UNIT_ACTED) ? 0 : 4;
            }
        }
        return 3;
    case 18: return 3;
    case 27: return 4;
    default: return 0;
    }
}

static const char *stage_outro(const fdps_active_snapshot *snapshot, void *userdata) {
    (void)snapshot;
    (void)userdata;
    return "OUTRO.SAF";
}

static fdps_dialogue_ref stage_dialogue(const fdps_active_snapshot *snapshot, void *userdata) {
    (void)userdata;
    static const uint16_t digits[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
    static const fdps_text_speaker_binding speakers[] = {{.id = 0xfffc, .actor = 0}};
    return (fdps_dialogue_ref){
        .entry = "OUTRO.TXT", .fragment = 1,
        .values = {
            .common = {{.fragment = 1, .present = true}, {.fragment = 2, .present = true}},
            .decimal_glyphs = &digits, .number = -10 - (int32_t)snapshot->header.turn,
            .speakers = speakers, .speaker_count = SDL_arraysize(speakers)
        }
    };
}

int main(int argc, char **argv) {
    const fdps_battle_rules rules = {
        .resolve_attack = resolve_attack, .choose_enemy_action = choose_enemy_action, .next_stage = next_stage,
        .phase_track = phase_track, .stage_outro = stage_outro, .stage_dialogue = stage_dialogue
    };
    return fdps_run(argc, argv, &rules);
}
