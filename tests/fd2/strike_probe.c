/* field_physical_attack_resolve @0x1ecc7（旧 FUN_0001c40f）的单次结算。
 * 输入为两个实测活动记录及所在格的地形类别。比较端重放原指令，不执行演出。 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "field_ai.h"
#include "field_attack.h"
#include "field_magic.h"
#include "field_rng.h"
#include "field_unit_base.h"

typedef struct {
    fd2_field_rng rng;
    unsigned calls;
} strike_stream;

static uint32_t draw(void *userdata) {
    strike_stream *stream = userdata;
    ++stream->calls;
    return fd2_field_rng_next(&stream->rng);
}

static int terrain(const fd2_field_unit *unit, uint8_t tile, int attacking, uint32_t *adjusted) {
    uint32_t stat = attacking ? unit->attack : unit->defense;
    int32_t ap, dp;
    if (fd2_field_attack_unit_ignores_terrain_modifier(unit)) {
        *adjusted = stat;
        return 0;
    }
    if (fd2_field_attack_terrain_modifiers(tile, &ap, &dp)) return -1;
    return fd2_field_attack_apply_terrain_modifier(stat, attacking ? ap : dp, adjusted);
}

/* field_hp_heal_apply @0x1c916（原 sub_1C916）：物品恢复也用相同的现场随机数流。
 * 在物品提交清贡献前记录目标、实际恢复、贡献和下一随机状态。 */
static int item_heal(void) {
    fd2_field_unit before;
    uint16_t power;
    if (sizeof(before) != 80 || fread(&before, sizeof(before), 1, stdin) != 1 ||
        fread(&power, sizeof(power), 1, stdin) != 1 || fgetc(stdin) != EOF || ferror(stdin)) return 1;
    for (uint32_t seed = 0; seed < 65536u; ++seed) {
        fd2_field_unit unit = before;
        fd2_field_magic_basic_result effect;
        strike_stream stream = {0};
        fd2_field_rng_seed(&stream.rng, (uint16_t)seed);
        uint32_t reward = 0;
        if (fd2_field_magic_apply_heal_result(&unit, power, 0, draw, &stream, &reward, &effect) != 1 ||
            unit.hp != effect.hp_after || before.hp != effect.hp_before || stream.calls != 1) return 1;
        const uint32_t row[] = {seed, stream.calls, stream.rng.state, unit.hp, reward};
        if (fwrite(row, sizeof(row), 1, stdout) != 1) return 1;
    }
    return fflush(stdout) || ferror(stdout);
}

/* field_ai_magic_targets_score @0x15b77、field_ai_item_targets_score @0x15880。
 * 逐组输入原始 80 字节目标，核对纯查询没有改动单位。 */
static int ai_scores(void) {
    uint8_t header[3], indices[FD2_FIELD_MAX_UNITS];
    size_t rows = 0;
    for (size_t i = 0; i < FD2_FIELD_MAX_UNITS; i++) indices[i] = (uint8_t)i;
    for (;;) {
        size_t n = fread(header, 1, sizeof(header), stdin);
        if (!n) break;
        if (n != sizeof(header) || header[0] > 1 || header[2] > FD2_FIELD_MAX_UNITS) return 1;
        fd2_field_units units = {0};
        units.count = header[2];
        if (sizeof(units.items[0]) != 80 || fread(units.items, 80, units.count, stdin) != units.count)
            return 1;
        fd2_field_units before = units;
        fd2_field_ai_score_targets targets = {&units, indices, units.count};
        int32_t score = -1;
        int result = header[0] ? fd2_field_ai_item_targets_score(header[1], &targets, &score) :
                                 fd2_field_ai_magic_targets_score(header[1], &targets, &score);
        if (result || score < 0 || memcmp(&before, &units, sizeof(units)) ||
            fwrite(&score, sizeof(score), 1, stdout) != 1) return 1;
        rows++;
    }
    return !rows || ferror(stdin) || fflush(stdout) || ferror(stdout);
}

/* field_counterattack_is_available @0x1f0dc（旧 FUN_000442f0）。
 * 每组按原版参数顺序传入两条活动记录，返回反击资格，不推进战斗。 */
static int counter_gates(void) {
    fd2_field_unit units[2];
    size_t count = 0;
    if (sizeof(units[0]) != 80) return 1;
    for (;;) {
        size_t size = fread(units, 1, sizeof(units), stdin);
        if (!size) return !count || ferror(stdin) || !feof(stdin) || fflush(stdout) || ferror(stdout);
        if (size != sizeof(units)) return 1;
        int available = fd2_field_attack_counterattack_is_available(&units[1], &units[0]);
        if ((available != 0 && available != 1) || putchar(available) == EOF) return 1;
        ++count;
    }
}

int main(int argc, char **argv) {
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) < 0 || _setmode(_fileno(stdout), _O_BINARY) < 0) return 1;
#endif
    if (argc == 2 && !strcmp(argv[1], "--item-heal")) return item_heal();
    if (argc == 2 && !strcmp(argv[1], "--ai-scores")) return ai_scores();
    if (argc == 2 && !strcmp(argv[1], "--counter-gates")) return counter_gates();
    int summary = argc == 2 && !strcmp(argv[1], "--battle-summary");
    if (argc != 1 && !summary) return 1;
    fd2_field_unit a, b;
    uint8_t tiles[2], base, bonus;
    if (sizeof(a) != 80 || fread(&a, sizeof(a), 1, stdin) != 1 ||
        fread(&b, sizeof(b), 1, stdin) != 1 || fread(tiles, 1, 2, stdin) != 2 ||
        fgetc(stdin) != EOF || ferror(stdin)) return 1;
    fd2_field_attack_params params = {0};
    if (terrain(&a, tiles[0], 1, &params.attack) || terrain(&b, tiles[1], 0, &params.defense) ||
        fd2_field_attack_base_critical_chance(&a, &base) ||
        fd2_field_attack_weapon_critical_bonus(&a, &bonus)) return 1;
    params.accuracy = a.accuracy;
    params.evasion = b.evasion;
    params.critical_chance = (uint32_t)base + bonus;
    params.defender_hp = b.hp;
    /* 摘要单击 sub_2F7B6 @0x2f7b6 与 physical_reward_value 的转职等级门。
     * 旧的 0x1ecc7 探针仍拒绝转职输入。两路都不支持前置状态效果。 */
    uint8_t level = a.level;
    if ((a.movement_profile > 8 && a.movement_profile < 25) || a.text_id == 28) {
        if (!summary || level > UINT8_MAX - 30u) return 1;
        level = (uint8_t)(level + 30u);
    }
    for (uint32_t seed = 0; seed < 65536u; ++seed) {
        strike_stream stream = {0};
        fd2_field_rng_seed(&stream.rng, (uint16_t)seed);
        fd2_field_attack_result hit;
        int applied = 0;
        if (fd2_field_attack_apply_pre_hit_effect(&a, &b, draw, &stream, &applied) ||
            applied || stream.calls ||
            fd2_field_combat_resolve_attack(&params, draw, &stream, &hit)) return 1;
        uint32_t reward = 777;
        if (a.side == 2 && b.unit_id >= 68) {
            uint8_t coefficient;
            if (fd2_field_unit_enemy_experience_coefficient(b.unit_id, &coefficient) ||
                fd2_field_combat_reward_value(level, b.level, coefficient, b.hp_max,
                    hit.rolled_damage, hit.defeated, &reward)) return 1;
        }
        const uint32_t row[] = {seed, stream.calls, stream.rng.state, hit.hit, hit.critical,
            hit.rolled_damage, hit.hp_after, reward, hit.damage, hit.defeated};
        if (fwrite(row, sizeof(row), 1, stdout) != 1) return 1;
    }
    return fflush(stdout) || ferror(stdout);
}
