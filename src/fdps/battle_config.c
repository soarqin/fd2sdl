#include "battle_config.h"
#include "common/settings/ini.h"
#include "platform/host.h"
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

static bool config_number(const char *text, int32_t min, int32_t max, int32_t *out) {
    char *end;
    long long value = strtoll(text, &end, 10);
    if (end == text || *end || value < min || value > max) return false;
    *out = (int32_t)value;
    return true;
}

static bool config_digits(uint16_t (*digits)[11], const char *text) {
    for (size_t i = 0; i < SDL_arraysize(*digits); ++i) {
        char *end;
        long value = strtol(text, &end, 10);
        if (end == text || value < 0 || value > INT16_MAX) return false;
        (*digits)[i] = (uint16_t)value;
        end += strspn(end, " \t");
        if (i + 1 == SDL_arraysize(*digits)) return !*end;
        if (*end != ',') return false;
        text = end + 1;
    }
    return false;
}

static bool config_string(char *out, size_t size, const char *value) {
    const size_t length = SDL_strlcpy(out, value, size);
    return length > 0 && length < size;
}

static bool config_victory(fdps_victory_condition *victory, const char *text) {
    int32_t value;
    if (!SDL_strcasecmp(text, "clear")) {
        *victory = (fdps_victory_condition){.kind = FDPS_VICTORY_CLEAR};
    } else if (!SDL_strncasecmp(text, "turn", 4) && SDL_isspace(text[4])) {
        if (!config_number(text + 4, 1, UINT8_MAX, &value)) return false;
        *victory = (fdps_victory_condition){.kind = FDPS_VICTORY_TURN, .turn = (uint8_t)value};
    } else if (!SDL_strncasecmp(text, "reach", 5) && SDL_isspace(text[5])) {
        char *end;
        const long x = strtol(text + 5, &end, 10);
        if (end == text + 5 || x < 0 || x > UINT8_MAX) return false;
        end += strspn(end, " \t");
        if (*end != ',' || !config_number(end + 1, 0, UINT8_MAX, &value)) return false;
        *victory = (fdps_victory_condition){.kind = FDPS_VICTORY_REACH, .cell = {(uint8_t)x, (uint8_t)value}};
    } else return false;
    return true;
}

static bool config_index_amount(const char *text, long count, uint8_t *index, uint16_t *amount) {
    char *end;
    const long value = strtol(text, &end, 10);
    if (end == text || value < 0 || value >= count) return false;
    end += strspn(end, " \t");
    int32_t quantity;
    if (*end != ',' || !config_number(end + 1, 1, UINT16_MAX, &quantity)) return false;
    *index = (uint8_t)value;
    *amount = (uint16_t)quantity;
    return true;
}

static size_t config_list(const char *text, long *values, const long *maxima, size_t capacity, unsigned table_fields) {
    for (size_t i = 0; i < capacity; ++i) {
        const char *end;
        text += strspn(text, " \t");
        if ((table_fields & (1u << i)) && !SDL_strncasecmp(text, "table", 5)) {
            values[i] = -1;
            end = text + 5;
        } else {
            char *number_end;
            values[i] = strtol(text, &number_end, 10);
            if (number_end == text || values[i] < 0 || values[i] > maxima[i]) return 0;
            end = number_end;
        }
        end += strspn(end, " \t");
        if (!*end) return i + 1;
        if (*end != ',') return 0;
        text = end + 1;
    }
    return 0;
}

static bool config_award_item(const char *text, uint8_t *unit, uint8_t *item) {
    static const long maxima[] = {FDPS_SAVE_ACTOR_CAPACITY - 1, FDPS_ITEM_COUNT - 1};
    long values[SDL_arraysize(maxima)];
    if (config_list(text, values, maxima, SDL_arraysize(maxima), 0) != SDL_arraysize(maxima)) return false;
    *unit = (uint8_t)values[0];
    *item = (uint8_t)values[1];
    return true;
}

static bool config_heal_item(fdps_item_action *item, const char *text) {
    static const long maxima[] = {FDPS_ITEM_COUNT - 1, UINT16_MAX, UINT16_MAX, UINT8_MAX};
    long values[SDL_arraysize(maxima)] = {0};
    if (config_list(text, values, maxima, SDL_arraysize(values), 0) < 2 || (!values[1] && !values[2])) return false;
    *item = (fdps_item_action){.kind = FDPS_ITEM_HEAL, .id = (uint8_t)values[0], .restore_hp = (uint16_t)values[1],
                              .restore_mp = (uint16_t)values[2], .range = (uint8_t)values[3]};
    return true;
}

static bool config_status_immunity(fdps_status_immunity *immunity, const char *text) {
    if (immunity->configured) return false;
    fdps_status_immunity parsed = {0};
    for (;;) {
        text += strspn(text, " \t");
        const bool by_class = !SDL_strncasecmp(text, "class", 5) && SDL_isspace(text[5]);
        const bool by_icon = !SDL_strncasecmp(text, "icon", 4) && SDL_isspace(text[4]);
        if (!by_class && !by_icon) return false;

        text += by_class ? 5 : 4;
        char *end;
        const long id = strtol(text, &end, 10);
        if (end == text || id < 0 || id >= (by_class ? FDPS_MOVEMENT_CLASS_COUNT : UINT8_MAX + 1)) return false;
        uint64_t *word = by_class ? &parsed.classes : &parsed.icons[id / 64];
        const uint64_t bit = UINT64_C(1) << (id % 64);
        if (*word & bit) return false;
        *word |= bit;

        end += strspn(end, " \t");
        if (!*end) break;
        if (*end != ',') return false;
        text = end + 1;
    }
    parsed.configured = true;
    *immunity = parsed;
    return true;
}

static bool config_spell(fdps_spell *spell, const char *text, fdps_battle_spell *numbered) {
    text += strspn(text, " \t");
    fdps_spell_kind kind = FDPS_SPELL_DAMAGE;
    size_t required = 3;
    if (!SDL_strncasecmp(text, "heal", 4) && SDL_isspace(text[4])) {
        kind = FDPS_SPELL_RECOVER;
        text += 4;
    } else if (!SDL_strncasecmp(text, "recover", 7) && SDL_isspace(text[7])) {
        kind = FDPS_SPELL_RECOVER;
        required = 4;
        text += 7;
    } else if (!SDL_strncasecmp(text, "hinder", 6) && SDL_isspace(text[6])) {
        kind = FDPS_SPELL_HINDER;
        required = 2;
        text += 6;
    } else if (!SDL_strncasecmp(text, "drain", 5) && SDL_isspace(text[5])) {
        kind = FDPS_SPELL_DRAIN;
        required = 4;
        text += 5;
    } else if (!SDL_strncasecmp(text, "boost", 5) && SDL_isspace(text[5])) {
        kind = FDPS_SPELL_BOOST;
        text += 5;
    } else if (!SDL_strncasecmp(text, "dispel", 6) && SDL_isspace(text[6])) {
        kind = FDPS_SPELL_DISPEL;
        text += 6;
    } else if (!SDL_strncasecmp(text, "revive", 6) && SDL_isspace(text[6])) {
        kind = FDPS_SPELL_REVIVE;
        text += 6;
    }
    const bool status_spell = kind == FDPS_SPELL_BOOST || kind == FDPS_SPELL_DISPEL;
    const bool can_bind_hp = kind == FDPS_SPELL_RECOVER || kind == FDPS_SPELL_DAMAGE || kind == FDPS_SPELL_DRAIN;
    long maxima[] = {UINT16_MAX, UINT8_MAX, UINT16_MAX, UINT16_MAX, UINT8_MAX};
    maxima[required] = UINT8_MAX;
    if (status_spell) maxima[2] = FDPS_BOOST_ALL;
    long values[SDL_arraysize(maxima)] = {0};
    const size_t capacity = required + (kind != FDPS_SPELL_REVIVE);
    const unsigned table_fields = numbered ? (3u | (1u << required) | (can_bind_hp ? 1u << 2 : 0)) : 0;
    const size_t count = config_list(text, values, maxima, capacity, table_fields);
    const bool hp_from_table = can_bind_hp && values[2] < 0;
    const uint16_t amount = required >= 3 ? (uint16_t)SDL_max(values[2], 0) : 0;
    const uint16_t mp_amount = required == 4 ? (uint16_t)values[3] : 0;
    if (count < required || !values[0] || !values[1] ||
        (kind != FDPS_SPELL_HINDER && !amount && !mp_amount && !hp_from_table) ||
        (count > required && !values[required])) return false;
    *spell = (fdps_spell){.mp_cost = (uint16_t)SDL_max(values[0], 0), .range = (uint8_t)SDL_max(values[1], 0),
                         .amount = status_spell ? 0 : amount, .mp_amount = mp_amount,
                         .boosts = status_spell ? (uint8_t)amount : 0,
                         .hp_min_percent = spell->hp_min_percent, .hp_max_percent = spell->hp_max_percent,
                         .has_hit_chance = spell->has_hit_chance, .hit_chance = spell->hit_chance,
                         .radius = (uint8_t)SDL_max(values[required], 0), .kind = kind, .range_from_table = values[1] < 0,
                         .radius_from_table = values[required] < 0, .immunity = spell->immunity};
    if (numbered) {
        numbered->mp_from_table = values[0] < 0;
        numbered->hp_from_table = hp_from_table;
    }
    return true;
}

static bool config_spell_slot(fdps_battle_spell *slot, const char *text) {
    char *end;
    const long class_id = strtol(text, &end, 10);
    if (end == text || class_id < -1 || class_id >= FDPS_MOVEMENT_CLASS_COUNT) return false;
    end += strspn(end, " \t");
    if (*end != ',') return false;
    text = end + 1;
    const long min_level = strtol(text, &end, 10);
    if (end == text || min_level < 0 || min_level > UINT8_MAX) return false;
    end += strspn(end, " \t");
    fdps_spell *spell = &slot->spell;
    if (*end != ',' || !config_spell(spell, end + 1, slot)) return false;
    spell->min_level = (uint8_t)min_level;
    spell->requires_class = class_id >= 0;
    if (spell->requires_class) spell->class_id = (uint8_t)class_id;
    return true;
}

void fdps_battle_config_close(fdps_battle_config *cue) {
    SDL_free(cue->speakers);
    *cue = (fdps_battle_config){.track = -1, .enemy_track = -1};
}

typedef enum { CONFIG_BATTLE, CONFIG_OUTRO, CONFIG_EVENT } config_kind;

static bool read_section(fdps_battle_config *cue, const char *source, const char *section,
                         unsigned last_track, config_kind kind) {
    *cue = (fdps_battle_config){.track = -1, .enemy_track = -1};
    if (!source) return true;
    char *scratch = SDL_strdup(source);
    if (!scratch) return SDL_OutOfMemory();

    fd_ini_reader reader;
    fd_ini_begin(&reader, source, scratch);
    size_t speaker_capacity = 0;
    fd_ini_line line;
    bool ok = true;
    bool tavern_fragment_seen = false;
    const char *invalid_key = NULL;
    const char *animation_key = kind == CONFIG_BATTLE ? "spell_animation" : "animation";
    while (fd_ini_next(&reader, &line)) {
        const char *key = line.key;
        if (!key || SDL_strcasecmp(reader.section, section)) continue;
        invalid_key = key;
        int32_t value;
        if (kind == CONFIG_BATTLE && (!SDL_strcasecmp(key, "track") || !SDL_strcasecmp(key, "enemy_track"))) {
            if (!config_number(line.value, 0, (int32_t)last_track, &value) || value == 1) break;
            if (!SDL_strcasecmp(key, "track")) cue->track = value;
            else cue->enemy_track = value;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "enemy")) {
            if (!SDL_strcasecmp(line.value, "wait")) cue->enemy = FDPS_ENEMY_WAIT;
            else if (!SDL_strcasecmp(line.value, "guard")) cue->enemy = FDPS_ENEMY_GUARD;
            else if (!SDL_strcasecmp(line.value, "pursue")) cue->enemy = FDPS_ENEMY_PURSUE;
            else break;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "experience")) {
            if (cue->experience || !config_number(line.value, 1, FDPS_EXPERIENCE_PER_LEVEL, &value)) break;
            cue->experience = (uint8_t)value;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "strike")) {
            cue->stat_attacks = !SDL_strcasecmp(line.value, "stats");
            if (!cue->stat_attacks && !config_number(line.value, 1, UINT16_MAX, &value)) break;
            cue->strike = cue->stat_attacks ? 0 : (uint16_t)value;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "weapon_effects")) {
            if (cue->weapon_effects || SDL_strcasecmp(line.value, "table")) break;
            cue->weapon_effects = true;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "weapon_immunity")) {
            if (!config_status_immunity(&cue->weapon_immunity, line.value)) break;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "spell_source")) {
            if (cue->learned_spell_source || SDL_strcasecmp(line.value, "learned")) break;
            cue->learned_spell_source = true;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "spell")) {
            if (!config_spell(&cue->spell, line.value, NULL)) break;
        } else if (kind == CONFIG_BATTLE && !SDL_strncasecmp(key, "spell_hp_variance.", 18)) {
            if (!config_number(key + 18, 1, FDPS_BATTLE_SPELL_SLOTS, &value)) break;
            fdps_spell *spell = &cue->spells[value - 1].spell;
            static const long maxima[] = {100, 100};
            long values[SDL_arraysize(maxima)];
            if (spell->hp_min_percent || config_list(line.value, values, maxima, SDL_arraysize(values), 0) != 2 ||
                !values[0] || values[0] >= values[1]) break;
            spell->hp_min_percent = (uint8_t)values[0];
            spell->hp_max_percent = (uint8_t)values[1];
        } else if (kind == CONFIG_BATTLE && !SDL_strncasecmp(key, "spell_hit_chance.", 17)) {
            if (!config_number(key + 17, 1, FDPS_BATTLE_SPELL_SLOTS, &value)) break;
            fdps_battle_spell *slot = &cue->spells[value - 1];
            if (slot->spell.has_hit_chance) break;
            if (!SDL_strcasecmp(line.value, "table")) slot->hit_from_table = true;
            else {
                if (!config_number(line.value, 0, 100, &value)) break;
                slot->spell.hit_chance = (uint8_t)value;
            }
            slot->spell.has_hit_chance = true;
        } else if (kind == CONFIG_BATTLE && !SDL_strncasecmp(key, "spell_immunity.", 15)) {
            if (!config_number(key + 15, 1, FDPS_BATTLE_SPELL_SLOTS, &value) ||
                !config_status_immunity(&cue->spells[value - 1].spell.immunity, line.value)) break;
        } else if (kind == CONFIG_BATTLE && (!SDL_strncasecmp(key, "spell.", 6) ||
                                              !SDL_strncasecmp(key, "spell_animation.", 16))) {
            const bool definition = key[5] == '.';
            if (!config_number(key + (definition ? 6 : 16), 1, FDPS_BATTLE_SPELL_SLOTS, &value)) break;
            fdps_battle_spell *slot = &cue->spells[value - 1];
            if (definition) {
                if (slot->spell.mp_cost || slot->mp_from_table || !config_spell_slot(slot, line.value)) break;
                ++cue->spell_count;
            } else if (slot->animation[0] || !config_string(slot->animation, sizeof(slot->animation), line.value)) break;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "heal_item")) {
            if (!config_heal_item(&cue->heal_item, line.value)) break;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "give_item")) {
            uint16_t range;
            if (!config_index_amount(line.value, FDPS_ITEM_COUNT, &cue->give_item.id, &range) || range > UINT8_MAX) break;
            cue->give_item.kind = FDPS_ITEM_GIVE;
            cue->give_item.range = (uint8_t)range;
        } else if (kind == CONFIG_BATTLE && (!SDL_strcasecmp(key, "equip_item") || !SDL_strcasecmp(key, "discard_item"))) {
            if (!config_number(line.value, 0, FDPS_ITEM_COUNT - 1, &value)) break;
            const bool equip = !SDL_strcasecmp(key, "equip_item");
            fdps_item_action *action = equip ? &cue->equip_item : &cue->discard_item;
            *action = (fdps_item_action){.kind = equip ? FDPS_ITEM_EQUIP : FDPS_ITEM_DISCARD, .id = (uint8_t)value};
        } else if (kind == CONFIG_BATTLE && !SDL_strncasecmp(key, "shop.", 5)) {
            if (!config_number(key + 5, 0, FDPS_ITEM_COUNT - 1, &value)) break;
            static const long maxima[] = {UINT16_MAX, UINT16_MAX};
            long prices[SDL_arraysize(maxima)];
            fdps_shop_offer *offer = &cue->shop[value];
            if (offer->buy || offer->sell || config_list(line.value, prices, maxima, SDL_arraysize(prices), 0) != 2 ||
                (!prices[0] && !prices[1])) break;
            *offer = (fdps_shop_offer){(uint16_t)prices[0], (uint16_t)prices[1]};
            ++cue->shop_count;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "heal_service")) {
            static const long maxima[] = {UINT16_MAX, UINT16_MAX, UINT16_MAX};
            long values[SDL_arraysize(maxima)];
            if (cue->heal_service.price || config_list(line.value, values, maxima, SDL_arraysize(values), 0) != 3 ||
                !values[0] || (!values[1] && !values[2])) break;
            cue->heal_service = (fdps_recovery_service){.price = (uint16_t)values[0],
                .limit = {(uint16_t)values[1], (uint16_t)values[2]}};
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "promotion")) {
            static const long maxima[] = {FDPS_PROMOTION_SLOT_COUNT - 1, UINT8_MAX, FDPS_ITEM_COUNT - 1};
            long values[SDL_arraysize(maxima)] = {0};
            const size_t count = config_list(line.value, values, maxima, SDL_arraysize(values), 0);
            if (cue->promotion.min_level || count < 2 || !values[1]) break;
            cue->promotion = (fdps_promotion_service){.slot = (uint8_t)values[0], .min_level = (uint8_t)values[1],
                .required_item = (uint8_t)values[2], .requires_item = count == 3};
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "tavern_dialogue")) {
            if (cue->tavern_dialogue[0] || strpbrk(line.value, "/\\:") ||
                !config_string(cue->tavern_dialogue, sizeof(cue->tavern_dialogue), line.value)) break;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "tavern_fragment")) {
            if (tavern_fragment_seen || !config_number(line.value, 0, UINT16_MAX, &value)) break;
            cue->tavern_fragment = (size_t)value;
            tavern_fragment_seen = true;
        } else if (kind != CONFIG_OUTRO && !SDL_strcasecmp(key, "next_save")) {
            if (!config_string(cue->destination.next_save, sizeof(cue->destination.next_save), line.value)) break;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "carry")) {
            if (cue->carry_party || SDL_strcasecmp(line.value, "party")) break;
            cue->carry_party = true;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "route")) {
            if (cue->victory_routes || SDL_strcasecmp(line.value, "victory")) break;
            cue->victory_routes = true;
        } else if (kind != CONFIG_OUTRO && !SDL_strcasecmp(key, "ending")) {
            cue->destination.ending = fdps_media_cutscene(line.value);
            if (!cue->destination.ending) break;
        } else if (kind == CONFIG_BATTLE && !SDL_strcasecmp(key, "victory")) {
            if (!config_victory(&cue->victory, line.value)) break;
        } else if (!SDL_strcasecmp(key, animation_key)) {
            if (!config_string(cue->animation, sizeof(cue->animation), line.value)) break;
        } else if (kind == CONFIG_EVENT && !SDL_strcasecmp(key, "funds_delta")) {
            if (!config_number(line.value, INT32_MIN, INT32_MAX, &cue->funds_delta) || !cue->funds_delta) break;
        } else if (kind == CONFIG_EVENT && !SDL_strcasecmp(key, "unit_damage")) {
            if (!config_index_amount(line.value, FDPS_SAVE_ACTOR_CAPACITY, &cue->unit_index, &cue->unit_damage)) break;
        } else if (kind == CONFIG_EVENT && !SDL_strcasecmp(key, "if_unit_alive")) {
            if (!config_number(line.value, 0, FDPS_SAVE_ACTOR_CAPACITY - 1, &value)) break;
            cue->unit_index = (uint8_t)value;
            cue->check_unit_alive = true;
        } else if (kind == CONFIG_EVENT && !SDL_strcasecmp(key, "award_item")) {
            if (!config_award_item(line.value, &cue->unit_index, &cue->awarded_item)) break;
            cue->award_item = true;
        } else if (!SDL_strcasecmp(key, "dialogue")) {
            if (!config_string(cue->dialogue, sizeof(cue->dialogue), line.value)) break;
        } else if (!SDL_strcasecmp(key, "fragment")) {
            if (!config_number(line.value, 0, UINT16_MAX, &value)) break;
            cue->fragment = (size_t)value;
        } else if (!SDL_strcasecmp(key, "common1") || !SDL_strcasecmp(key, "common2")) {
            if (!config_number(line.value, 0, UINT16_MAX, &value)) break;
            const size_t index = key[6] - '1';
            cue->values.common[index].fragment = (size_t)value;
            cue->values.common[index].present = true;
        } else if (!SDL_strcasecmp(key, "number")) {
            if (!config_number(line.value, INT32_MIN, INT32_MAX, &cue->values.number)) break;
        } else if (!SDL_strcasecmp(key, "digits")) {
            if (!config_digits(&cue->digits, line.value)) break;
            cue->values.decimal_glyphs = (const uint16_t (*)[11])&cue->digits;
        } else if (!SDL_strncasecmp(key, "speaker.", 8)) {
            int32_t id;
            const size_t count = cue->values.speaker_count;
            if (count > UINT16_MAX || !config_number(key + 8, 0, UINT16_MAX, &id) ||
                !config_number(line.value, 0, UINT16_MAX, &value)) break;
            if (count == speaker_capacity) {
                speaker_capacity = speaker_capacity ? speaker_capacity * 2 : 8;
                fdps_text_speaker_binding *speakers = SDL_realloc(cue->speakers, speaker_capacity * sizeof(*speakers));
                if (!speakers) {
                    ok = SDL_OutOfMemory();
                    break;
                }
                cue->speakers = speakers;
                cue->values.speakers = speakers;
            }
            cue->speakers[count] = (fdps_text_speaker_binding){(uint16_t)id, (uint16_t)value};
            cue->values.speaker_count = count + 1;
        }
        invalid_key = NULL;
    }
    if (ok && invalid_key) ok = SDL_SetError("Invalid [%s] %s", section, invalid_key);
    if (ok && tavern_fragment_seen && !cue->tavern_dialogue[0])
        ok = SDL_SetError("[%s] tavern_fragment requires tavern_dialogue", section);
    if (ok && kind == CONFIG_BATTLE && cue->animation[0] && !cue->spell.mp_cost)
        ok = SDL_SetError("[%s] spell_animation requires spell", section);
    if (ok && cue->spell.mp_cost && cue->spell_count)
        ok = SDL_SetError("[%s] use either spell or numbered spells", section);
    if (ok && cue->learned_spell_source && !cue->spell_count)
        ok = SDL_SetError("[%s] spell_source requires numbered spells", section);
    if (ok && kind == CONFIG_BATTLE) {
        for (unsigned i = 0; i < FDPS_BATTLE_SPELL_SLOTS; ++i) {
            fdps_battle_spell *slot = &cue->spells[i];
            const bool defined = slot->spell.mp_cost || slot->mp_from_table;
            if (slot->animation[0] && !defined) {
                ok = SDL_SetError("[%s] spell_animation.%u requires spell.%u", section, i + 1, i + 1);
                break;
            }
            if (slot->spell.hp_min_percent &&
                (!defined || slot->spell.kind != FDPS_SPELL_RECOVER || (!slot->spell.amount && !slot->hp_from_table))) {
                ok = SDL_SetError("[%s] spell_hp_variance.%u requires a numbered HP recovery spell", section, i + 1);
                break;
            }
            if (slot->spell.has_hit_chance && (!defined || !fdps_spell_supports_hit_chance(slot->spell.kind))) {
                ok = SDL_SetError("[%s] spell_hit_chance.%u requires a numbered damage, drain or hinder spell", section, i + 1);
                break;
            }
            if (slot->spell.immunity.configured && (!defined || slot->spell.kind != FDPS_SPELL_HINDER)) {
                ok = SDL_SetError("[%s] spell_immunity.%u requires a numbered hinder spell", section, i + 1);
                break;
            }
            if (cue->learned_spell_source && defined)
                slot->spell.learned_slot = (uint8_t)(i + 1);
        }
    }
    if (ok && cue->weapon_effects && !cue->stat_attacks)
        ok = SDL_SetError("[%s] weapon_effects requires strike = stats", section);
    if (ok && cue->weapon_immunity.configured && !cue->weapon_effects)
        ok = SDL_SetError("[%s] weapon_immunity requires weapon_effects = table", section);
    if (ok && cue->enemy == FDPS_ENEMY_GUARD && !cue->strike && !cue->stat_attacks)
        ok = SDL_SetError("[%s] enemy = guard requires strike", section);
    if (ok && cue->enemy == FDPS_ENEMY_PURSUE && !cue->strike && !cue->stat_attacks)
        ok = SDL_SetError("[%s] enemy = pursue requires strike", section);
    const bool has_next = cue->destination.next_save[0] != '\0';
    const bool has_ending = cue->destination.ending != NULL;
    if (ok && has_ending && has_next)
        ok = SDL_SetError("[%s] choose one of next_save or ending", section);
    if (ok && cue->victory_routes && (has_ending || has_next))
        ok = SDL_SetError("[%s] route cannot be combined with next_save or ending", section);
    if (ok && cue->carry_party && !has_next && !cue->victory_routes)
        ok = SDL_SetError("[%s] carry requires next_save or route = victory", section);
    if (ok && cue->victory.kind != FDPS_VICTORY_CLEAR && !has_next && !has_ending && !cue->victory_routes)
        ok = SDL_SetError("[%s] victory requires next_save, ending or route = victory", section);
    SDL_free(scratch);
    if (!ok) fdps_battle_config_close(cue);
    return ok;
}

bool fdps_battle_config_read(fdps_battle_config *cue, const char *source, unsigned stage,
                             unsigned last_track, bool outro) {
    char section[24];
    SDL_snprintf(section, sizeof(section), "%s.%u", outro ? "outro" : "battle", stage);
    return read_section(cue, source, section, last_track, outro ? CONFIG_OUTRO : CONFIG_BATTLE);
}

bool fdps_battle_config_bind_spell_parameters(fdps_battle_config *cue, const fdps_disc *disc) {
    unsigned first = 0;
    while (first < FDPS_BATTLE_SPELL_SLOTS && !cue->spells[first].mp_from_table && !cue->spells[first].hp_from_table &&
           !cue->spells[first].hit_from_table &&
           !cue->spells[first].spell.range_from_table && !cue->spells[first].spell.radius_from_table) ++first;
    if (first == FDPS_BATTLE_SPELL_SLOTS) return true;

    fdps_spell_parameters parameters[FDPS_SAVE_SPELL_COUNT];
    if (!fdps_resume_read_spell_parameters(disc, parameters)) return false;
    fdps_spell resolved[FDPS_BATTLE_SPELL_SLOTS];
    for (unsigned i = first; i < FDPS_BATTLE_SPELL_SLOTS; ++i) {
        const fdps_battle_spell *slot = &cue->spells[i];
        const fdps_spell_parameters record = parameters[i];
        fdps_spell candidate = slot->spell;
        if (slot->mp_from_table) {
            candidate.mp_cost = record.mp_cost;
            if (!candidate.mp_cost) return SDL_SetError("MAGICDAT.DAT record %u has zero MP cost", i);
        }
        if (slot->hp_from_table) {
            if (candidate.kind == FDPS_SPELL_RECOVER) {
                if (record.power <= 0)
                    return SDL_SetError("MAGICDAT.DAT record %u has nonpositive HP recovery power (%d)", i, (int)record.power);
                candidate.amount = (uint16_t)record.power;
            } else {
                candidate.damage_from_table = true;
                candidate.damage_power = record.power;
            }
        }
        if (slot->hit_from_table) {
            if (record.hit_chance > 100)
                return SDL_SetError("MAGICDAT.DAT record %u has invalid hit chance %u", i, (unsigned)record.hit_chance);
            candidate.hit_chance = record.hit_chance;
        }
        if (candidate.range_from_table) {
            candidate.range = record.range;
            candidate.landing_budget = candidate.range ? 0 : record.area;
        }
        if (candidate.radius_from_table) {
            if (!record.range || record.range >= FDPS_ATTACK_AXIAL_RANGE)
                return SDL_SetError("MAGICDAT.DAT record %u has unsupported range code %u for a table area",
                                    i, (unsigned)record.range);
            candidate.radius = record.area;
            candidate.side_mode = record.side_mode;
            if (!fdps_spell_valid_range(&candidate))
                return SDL_SetError("MAGICDAT.DAT record %u has unsupported table area (budget %u, side mode %u)",
                                    i, (unsigned)record.area, (unsigned)record.side_mode);
        } else if (candidate.range_from_table && !fdps_spell_valid_range(&candidate)) {
            return SDL_SetError("MAGICDAT.DAT record %u has unsupported range code %u for this spell",
                                i, (unsigned)candidate.range);
        }
        resolved[i] = candidate;
    }
    for (unsigned i = first; i < FDPS_BATTLE_SPELL_SLOTS; ++i) cue->spells[i].spell = resolved[i];
    return true;
}

/* 相对路径使用引用该文件的配置目录，兼容原有内联配置的工作目录。 */
static bool campaign_path(char out[FDPS_PATH_SIZE], const char *value, const char *origin) {
    if (!origin) return config_string(out, FDPS_PATH_SIZE, value);
    if (!*value) return false;
    bool absolute = strchr(fd2_path_separators, value[0]) != NULL;
#ifdef SDL_PLATFORM_WINDOWS
    if (value[1] == ':') {
        if (!SDL_isalpha((unsigned char)value[0]) || !value[2] || !strchr(fd2_path_separators, value[2])) return false;
        absolute = true;
    }
#endif
    const size_t prefix = absolute ? 0 : (size_t)(fd2_filename(origin) - origin);
    const size_t length = SDL_strlen(value);
    if (prefix >= FDPS_PATH_SIZE || length >= FDPS_PATH_SIZE - prefix) return false;
    if (prefix) SDL_memcpy(out, origin, prefix);
    SDL_memcpy(out + prefix, value, length + 1);
    return true;
}

static bool read_campaign_section(char start[FDPS_PATH_SIZE], char preset[FDPS_PATH_SIZE], const char *source,
                                   const char *origin) {
    if (!source) return true;
    char *scratch = SDL_strdup(source);
    if (!scratch) return SDL_OutOfMemory();
    fd_ini_reader reader;
    fd_ini_begin(&reader, source, scratch);
    fd_ini_line line;
    bool ok = true;
    while (fd_ini_next(&reader, &line)) {
        if (!line.key || SDL_strcasecmp(reader.section, "campaign")) continue;
        if (!SDL_strcasecmp(line.key, "start_save")) {
            if ((!origin || !start[0]) && campaign_path(start, line.value, origin)) continue;
        } else if (!SDL_strcasecmp(line.key, "preset")) {
            if (preset && !preset[0] && config_string(preset, FDPS_PATH_SIZE, line.value)) continue;
        } else continue;
        ok = SDL_SetError("Invalid [campaign] %s", line.key);
        break;
    }
    SDL_free(scratch);
    return ok;
}

void fdps_campaign_close(fdps_campaign_config *campaign) {
    SDL_free(campaign->preset_path);
    SDL_free(campaign->preset_source);
    *campaign = (fdps_campaign_config){0};
}

bool fdps_campaign_open(fdps_campaign_config *campaign, const char *source, const char *config_path) {
    char preset[FDPS_PATH_SIZE] = {0};
    *campaign = (fdps_campaign_config){.source = source};
    if (!read_campaign_section(campaign->start_save, preset, source, NULL)) goto fail;
    if (!preset[0]) return true;
    if (campaign->start_save[0]) {
        SDL_SetError("[campaign] choose one of start_save or preset");
        goto fail;
    }
    char path[FDPS_PATH_SIZE];
    if (!campaign_path(path, preset, config_path)) {
        SDL_SetError("Invalid [campaign] preset path");
        goto fail;
    }
    size_t size;
    char *bytes = fd2_read_asset_file(path, 4 * 1024 * 1024, &size);
    if (!bytes || memchr(bytes, '\0', size)) {
        SDL_free(bytes);
        SDL_SetError("Cannot read campaign preset %s", path);
        goto fail;
    }
    campaign->preset_source = SDL_strndup(bytes, size);
    SDL_free(bytes);
    campaign->preset_path = SDL_strdup(path);
    if (!campaign->preset_source || !campaign->preset_path) {
        SDL_OutOfMemory();
        goto fail;
    }
    if (!read_campaign_section(campaign->start_save, NULL, campaign->preset_source, path)) goto fail;
    if (!campaign->start_save[0]) {
        SDL_SetError("Campaign preset requires [campaign] start_save: %s", path);
        goto fail;
    }
    campaign->source = campaign->preset_source;
    return true;
fail:
    fdps_campaign_close(campaign);
    return false;
}

static bool read_campaign_cue(fdps_battle_config *cue, const fdps_campaign_config *campaign, const char *section,
                              unsigned last_track, config_kind kind) {
    if (!read_section(cue, campaign->source, section, last_track, kind)) return false;
    if (campaign->preset_path && cue->destination.next_save[0]) {
        char path[FDPS_PATH_SIZE];
        if (!campaign_path(path, cue->destination.next_save, campaign->preset_path)) {
            fdps_battle_config_close(cue);
            return SDL_SetError("Invalid [%s] next_save path", section);
        }
        SDL_strlcpy(cue->destination.next_save, path, sizeof(cue->destination.next_save));
    }
    return true;
}

bool fdps_campaign_battle_read(fdps_battle_config *battle, const fdps_campaign_config *campaign, unsigned stage,
                              unsigned last_track, bool outro) {
    char section[24];
    SDL_snprintf(section, sizeof(section), "%s.%u", outro ? "outro" : "battle", stage);
    return read_campaign_cue(battle, campaign, section, last_track, outro ? CONFIG_OUTRO : CONFIG_BATTLE);
}

static bool campaign_output_is(const char *output, const char *resolved, const char *input) {
    if (!*input) return false;
    if (!SDL_strcmp(output, input)) return true;
    bool missing;
    char *source;
    char *target = NULL;
    if (resolved) source = fd2_resolved_path(input, &missing);
    else {
        /* 模板缺失时也保护解析到同一目录、同一文件名的输出。 */
        const char *name = fd2_filename(input);
        const char *out_name = fd2_filename(output);
        const size_t length = SDL_strlen(name);
        if (length != SDL_strlen(out_name) || !fd2_path_component_equal(out_name, name, length)) return false;
        char *source_dir = fd2_parent_directory(input);
        char *target_dir = fd2_parent_directory(output);
        source = source_dir ? fd2_resolved_path(source_dir, &missing) : NULL;
        target = target_dir ? fd2_resolved_path(target_dir, &missing) : NULL;
        SDL_free(source_dir);
        SDL_free(target_dir);
        resolved = target;
    }
    const bool same = resolved && source && fd2_path_within(resolved, source) && fd2_path_within(source, resolved);
    free(source);
    free(target);
    return same;
}

bool fdps_campaign_can_save(const fdps_campaign_config *campaign, const char *output) {
    if (!campaign->source) return true;
    bool missing;
    char *resolved = fd2_resolved_path(output, &missing);
    if (!resolved && !missing) return SDL_SetError("Cannot resolve campaign save output %s", output);
    bool ok = true;
    if (campaign_output_is(output, resolved, campaign->start_save))
        ok = SDL_SetError("The campaign start snapshot is read-only");
    else if (campaign->preset_path && campaign_output_is(output, resolved, campaign->preset_path))
        ok = SDL_SetError("The campaign preset is read-only");
    else {
        char *scratch = SDL_strdup(campaign->source);
        if (!scratch) ok = SDL_OutOfMemory();
        else {
            fd_ini_reader reader;
            fd_ini_begin(&reader, campaign->source, scratch);
            fd_ini_line line;
            while (fd_ini_next(&reader, &line)) {
                if (!line.key || SDL_strcasecmp(line.key, "next_save")) continue;
                /* 声明起点的战役也将内联关卡快照视为只读模板。 */
                const bool stage = campaign->start_save[0] && !SDL_strncasecmp(reader.section, "battle.", 7);
                if (!stage && SDL_strncasecmp(reader.section, "victory.", 8)) continue;
                char path[FDPS_PATH_SIZE];
                if (campaign_path(path, line.value, campaign->preset_path) && campaign_output_is(output, resolved, path)) {
                    ok = SDL_SetError("The campaign stage snapshot is read-only");
                    break;
                }
            }
            SDL_free(scratch);
        }
    }
    free(resolved);
    return ok;
}

bool fdps_event_cue_read(fdps_battle_config *cue, const fdps_campaign_config *campaign,
                         const fdps_event_flow *flow, uint8_t step) {
    char section[40];
    SDL_snprintf(section, sizeof(section), "%s%u", flow->prefix, (unsigned)step);
    return read_campaign_cue(cue, campaign, section, 0, CONFIG_EVENT);
}

static bool read_event_flow(fdps_event_flow *flow, const char *source, const char *prefix, bool routes) {
    *flow = (fdps_event_flow){0};
    if (!source) return !routes || SDL_SetError("Missing [%s1]", prefix);
    char *scratch = SDL_strdup(source);
    if (!scratch) return SDL_OutOfMemory();
    const size_t length = SDL_strlen(prefix);
    bool seen[UINT8_MAX + 1] = {0};
    enum {
        ANIMATION = 1, DIALOGUE = 2, FUNDS = 4, DAMAGE = 8, IF_ALIVE = 16, AWARD = 32,
        NEXT_SAVE = 64, ENDING = 128, HAS_SKIP = 256, HAS_OTHERWISE = 512,
        ACTIONS = ANIMATION | DIALOGUE | FUNDS | DAMAGE | IF_ALIVE | AWARD | NEXT_SAVE | ENDING
    };
    uint16_t flags[UINT8_MAX + 1] = {0};
    unsigned step = 0;
    bool ok = true;
    fd_ini_reader reader;
    fd_ini_begin(&reader, source, scratch);
    fd_ini_line line;
    while (ok && fd_ini_next(&reader, &line)) {
        if (line.header) {
            step = 0;
            if (SDL_strncasecmp(reader.section, prefix, length) != 0) continue;
            const char *suffix = reader.section + length;
            int32_t id;
            if (*suffix < '1' || *suffix > '9' || !config_number(suffix, 1, UINT8_MAX, &id) || seen[id]) {
                ok = SDL_SetError("Invalid or duplicate event step [%s]", reader.section);
                continue;
            }
            step = (unsigned)id;
            seen[step] = true;
            flow->configured = true;
        } else if (step && line.key) {
            const char *key = line.key;
            int32_t value;
            if (!SDL_strcasecmp(key, "animation")) flags[step] |= ANIMATION;
            else if (!SDL_strcasecmp(key, "dialogue")) flags[step] |= DIALOGUE;
            else if (!SDL_strcasecmp(key, "funds_delta")) {
                flags[step] |= FUNDS;
                ok = config_number(line.value, INT32_MIN, INT32_MAX, &value) && value != 0;
            } else if (!SDL_strcasecmp(key, "unit_damage")) {
                flags[step] |= DAMAGE;
                uint8_t index;
                uint16_t damage;
                ok = config_index_amount(line.value, FDPS_SAVE_ACTOR_CAPACITY, &index, &damage);
            } else if (!SDL_strcasecmp(key, "if_unit_alive")) {
                flags[step] |= IF_ALIVE;
                ok = config_number(line.value, 0, FDPS_SAVE_ACTOR_CAPACITY - 1, &value);
            } else if (!SDL_strcasecmp(key, "award_item")) {
                flags[step] |= AWARD;
                uint8_t unit, item;
                ok = config_award_item(line.value, &unit, &item);
            } else if (!SDL_strcasecmp(key, "next_save")) {
                const size_t size = SDL_strlen(line.value);
                ok = routes && !(flags[step] & NEXT_SAVE) && size && size < FDPS_PATH_SIZE;
                flags[step] |= NEXT_SAVE;
            } else if (!SDL_strcasecmp(key, "ending")) {
                ok = routes && !(flags[step] & ENDING) && fdps_media_cutscene(line.value);
                flags[step] |= ENDING;
            } else {
                fdps_event_links *links = &flow->steps[step];
                uint8_t *target;
                if (!SDL_strcasecmp(key, "next")) target = &links->next;
                else if (!SDL_strcasecmp(key, "skip")) {
                    target = &links->skip;
                    flags[step] |= HAS_SKIP;
                } else if (!SDL_strcasecmp(key, "otherwise")) {
                    target = &links->otherwise;
                    flags[step] |= HAS_OTHERWISE;
                } else continue;
                ok = config_number(line.value, 0, UINT8_MAX, &value);
                if (ok) *target = (uint8_t)value;
            }
            if (!ok) SDL_SetError("Invalid [%s] %s", reader.section, key);
        }
    }
    SDL_free(scratch);
    if (ok && (flow->configured || routes) && !seen[1]) ok = SDL_SetError("Missing [%s1]", prefix);
    bool reachable[UINT8_MAX + 1] = {[1] = true};
    for (step = 1; ok && step <= UINT8_MAX; ++step) {
        if (!seen[step]) continue;
        fdps_event_links *links = &flow->steps[step];
        const unsigned action = flags[step] & ACTIONS;
        const bool terminal = action == NEXT_SAVE || action == ENDING;
        if (!(flags[step] & HAS_SKIP)) links->skip = links->next;
        if (!action || (action & (action - 1)))
            ok = SDL_SetError("[%s%u] requires exactly one event action", prefix, step);
        else if ((flags[step] & HAS_SKIP) && action != ANIMATION && action != DIALOGUE)
            ok = SDL_SetError("[%s%u] skip requires animation or dialogue", prefix, step);
        else if ((flags[step] & HAS_OTHERWISE) && action != IF_ALIVE && action != AWARD)
            ok = SDL_SetError("[%s%u] otherwise requires if_unit_alive or award_item", prefix, step);
        else if (terminal && links->next)
            ok = SDL_SetError("[%s%u] destination must end the route", prefix, step);
        else if ((links->next && (links->next <= step || !seen[links->next])) ||
                 (links->skip && (links->skip <= step || !seen[links->skip])) ||
                 (links->otherwise && (links->otherwise <= step || !seen[links->otherwise])))
            ok = SDL_SetError("[%s%u] branches must name a later step or 0", prefix, step);
        else if (routes && reachable[step] && !terminal &&
                 (!links->next || !links->skip || ((action == IF_ALIVE || action == AWARD) && !links->otherwise)))
            ok = SDL_SetError("[%s%u] every branch must lead to a destination", prefix, step);
        if (reachable[step]) {
            reachable[links->next] = true;
            reachable[links->skip] = true;
            reachable[links->otherwise] = true;
        }
    }
    if (!ok) *flow = (fdps_event_flow){0};
    else if (flow->configured) SDL_strlcpy(flow->prefix, prefix, sizeof(flow->prefix));
    return ok;
}

bool fdps_round_flow_read(fdps_event_flow *flow, const char *source, unsigned stage, unsigned turn) {
    char prefix[sizeof(flow->prefix)];
    SDL_snprintf(prefix, sizeof(prefix), "round.%u.%u.", stage, turn);
    return read_event_flow(flow, source, prefix, false);
}

bool fdps_cell_flow_read(fdps_event_flow *flow, const char *source, unsigned stage, fdps_saved_cell cell) {
    char prefix[sizeof(flow->prefix)];
    SDL_snprintf(prefix, sizeof(prefix), "cell.%u.%u.%u.", stage, (unsigned)cell.x, (unsigned)cell.y);
    return read_event_flow(flow, source, prefix, false);
}

bool fdps_victory_flow_read(fdps_event_flow *flow, const char *source, unsigned stage, bool routes) {
    char prefix[sizeof(flow->prefix)];
    SDL_snprintf(prefix, sizeof(prefix), "victory.%u.", stage);
    return read_event_flow(flow, source, prefix, routes);
}

static bool read_trigger_number(const char **cursor, uint8_t *number) {
    const char *start = *cursor;
    if (!SDL_isdigit((unsigned char)*start) || (*start == '0' && start[1] != '.')) return false;
    char *end;
    const unsigned long value = strtoul(start, &end, 10);
    if (value > UINT8_MAX || *end != '.') return false;
    *number = (uint8_t)value;
    *cursor = end + 1;
    return true;
}

bool fdps_campaign_field_flows(const char *source, unsigned stage, fdps_field_flow_check check, void *userdata) {
    if (!source) return true;
    char *scratch = SDL_strdup(source);
    if (!scratch) return SDL_OutOfMemory();
    char round_prefix[32], cell_prefix[32];
    SDL_snprintf(round_prefix, sizeof(round_prefix), "round.%u.", stage);
    SDL_snprintf(cell_prefix, sizeof(cell_prefix), "cell.%u.", stage);
    const size_t round_length = SDL_strlen(round_prefix), cell_length = SDL_strlen(cell_prefix);
    bool turns[UINT8_MAX + 1] = {0};
    bool cells[UINT8_MAX + 1][UINT8_MAX + 1] = {{0}};
    fd_ini_reader reader;
    fd_ini_begin(&reader, source, scratch);
    fd_ini_line line;
    bool ok = true;
    while (ok && fd_ini_next(&reader, &line)) {
        if (!line.header) continue;
        const bool round = !SDL_strncasecmp(reader.section, round_prefix, round_length);
        if (!round && SDL_strncasecmp(reader.section, cell_prefix, cell_length)) continue;
        const char *cursor = reader.section + (round ? round_length : cell_length);
        fdps_saved_cell cell = {0};
        uint8_t first;
        if (!read_trigger_number(&cursor, &first) ||
            (round ? first == 0 : !read_trigger_number(&cursor, &cell.y))) {
            ok = SDL_SetError("Invalid event trigger [%s]", reader.section);
            break;
        }
        cell.x = first;
        bool *seen = round ? &turns[first] : &cells[cell.y][cell.x];
        if (*seen) continue;
        *seen = true;
        fdps_event_flow flow;
        const bool parsed = round ? fdps_round_flow_read(&flow, source, stage, first) :
                                    fdps_cell_flow_read(&flow, source, stage, cell);
        ok = parsed && check(&flow, round ? NULL : &cell, userdata);
    }
    SDL_free(scratch);
    return ok;
}

bool fdps_battle_config_attack(const fdps_saved_unit *attacker, fdps_saved_cell landing,
                               const fdps_saved_unit *defender, fdps_attack_damage *damage, void *userdata) {
    (void)attacker;
    (void)landing;
    (void)defender;
    const fdps_battle_config *config = userdata;
    *damage = (fdps_attack_damage){.strike = config->strike};
    return true;
}
