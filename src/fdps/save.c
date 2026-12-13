/* FDPS.EXE 的 FDE.SAV 校验和 sub_56898（LE VA 0x56898）与 XOR sub_568B7（0x568b7）。
 * 活动快照由 sub_23E20（0x23e20）读取，手工槽由 sub_24830（0x24830）枚举，
 * 由 sub_24490（0x24490）读取。sub_14EA0（0x14ea0）及 sub_241E0（0x241e0）
 * 分别确认快照与手工槽的写入范围。单位坐标见 sub_2DAA0（0x2daa0），
 * 地图状态恢复见 sub_2E910（0x2e910）。MP 上限见 sub_232B0 的 0x23808 写入。 */
#include "save.h"
#include "common/save/save_crypto.h"
#include "platform/host.h"

#include <SDL3/SDL.h>
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    SAVE_BYTES = 0x59cb, CHECKSUM_OFFSET = SAVE_BYTES - 4,
    ROSTER_BASE = 0x08a3, ACTOR_BASE = 0x12a3,
    ACTIVE_STATE = 0x30a3, ACTIVE_META = 0x30c3,
    MANUAL_BASE = 0x312b, MANUAL_STRIDE = 0xa28, MANUAL_META = 0xa00, MANUAL_META_WRITTEN = 0x0a,
    FIRST_ACTIVE_MARKER = 0x59a3, EMPTY_STAGE = 0xff
};

_Static_assert(MANUAL_BASE + FDPS_SAVE_MANUAL_SLOTS * MANUAL_STRIDE <= CHECKSUM_OFFSET,
               "manual slots must fit in the save payload");
_Static_assert(sizeof(fdps_saved_unit) == 0x50 && sizeof(fdps_saved_active_header) == 0x12,
               "record structs must match the file sizes");
_Static_assert(offsetof(fdps_saved_active_header, battle_animations) == 0x0e &&
               offsetof(fdps_saved_active_header, show_terrain_info) == 0x0f &&
               offsetof(fdps_saved_active_header, cd_music) == 0x10 &&
               offsetof(fdps_saved_active_header, wave_effects) == 0x11, "active option offsets");
_Static_assert(offsetof(fdps_saved_unit, character_id) == 0x08 &&
               offsetof(fdps_saved_unit, items) == 0x0a && sizeof(fdps_saved_item) == 2 &&
               offsetof(fdps_saved_unit, learned_spells) == 0x1a && offsetof(fdps_saved_unit, byte_1f) == 0x1f &&
               offsetof(fdps_saved_unit, class_id) == 0x20 && offsetof(fdps_saved_unit, level) == 0x21 &&
               offsetof(fdps_saved_unit, attack_boost) == 0x22 && offsetof(fdps_saved_unit, defense_boost) == 0x23 &&
               offsetof(fdps_saved_unit, accuracy_boost) == 0x24 && offsetof(fdps_saved_unit, poison_turns) == 0x25 &&
               offsetof(fdps_saved_unit, action_lock) == 0x26 &&
               offsetof(fdps_saved_unit, base_attack_le) == 0x37 && offsetof(fdps_saved_unit, base_defense_le) == 0x39 &&
               offsetof(fdps_saved_unit, movement_points) == 0x3b && offsetof(fdps_saved_unit, experience) == 0x3c &&
               offsetof(fdps_saved_unit, base_accuracy_le) == 0x3e &&
               offsetof(fdps_saved_unit, hp_le) == 0x40 &&
               offsetof(fdps_saved_unit, max_hp_le) == 0x42 && offsetof(fdps_saved_unit, mp_le) == 0x44 &&
               offsetof(fdps_saved_unit, max_mp_le) == 0x46 &&
               offsetof(fdps_saved_unit, attack_le) == 0x48 && offsetof(fdps_saved_unit, defense_le) == 0x4a &&
               offsetof(fdps_saved_unit, accuracy_le) == 0x4c && offsetof(fdps_saved_unit, evasion_le) == 0x4e,
               "active unit field offsets");
_Static_assert((size_t)ROSTER_BASE == FDPS_SAVE_STAGE_META_BYTES &&
               ACTOR_BASE == ROSTER_BASE + FDPS_SAVE_ROSTER_CAPACITY * sizeof(fdps_saved_unit) &&
               ACTIVE_STATE == ACTOR_BASE + FDPS_SAVE_ACTOR_CAPACITY * sizeof(fdps_saved_unit) &&
               ACTIVE_META == ACTIVE_STATE + FDPS_SAVE_TERRAIN_STATE_BYTES, "active payload bounds");
_Static_assert(ACTIVE_META + sizeof(fdps_saved_active_header) <= MANUAL_BASE &&
               MANUAL_META + MANUAL_META_WRITTEN <= MANUAL_STRIDE, "save regions must be separate");
_Static_assert(sizeof(fdps_saved_manual_header) == MANUAL_META_WRITTEN &&
               sizeof(((fdps_manual_slot *)0)->roster) == MANUAL_META, "manual save region sizes");

#include "le_io.h"

static size_t manual_slot_offset(unsigned slot) {
    return MANUAL_BASE + (slot - 1u) * MANUAL_STRIDE;
}

#define read_le16 fdps_read_le16
#define read_le_i16 fdps_read_le_i16
#define write_le16 fdps_write_le16

void fdps_save_remove_item(fdps_saved_unit *unit, unsigned slot) {
    /* sub_25CC0 @0x25cc0 后续原始槽位前移，末槽只写空槽标志。 */
    if (slot >= FDPS_SAVED_ITEM_SLOTS) return;
    if (slot + 1u < FDPS_SAVED_ITEM_SLOTS)
        SDL_memmove(&unit->items[slot], &unit->items[slot + 1],
                    (FDPS_SAVED_ITEM_SLOTS - 1u - slot) * sizeof(unit->items[0]));
    unit->items[FDPS_SAVED_ITEM_SLOTS - 1].flags = FDPS_SAVED_ITEM_EMPTY;
}

/* sub_25240 @0x25240 按八个槽各自的空位标志计数，允许中间有空格。 */
unsigned fdps_save_unit_item_count(const fdps_saved_unit *unit) {
    unsigned count = 0;
    for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i)
        if (fdps_save_item_occupied(unit, i)) ++count;
    return count;
}

fdps_base_stats fdps_save_unit_base_stats(const fdps_saved_unit *unit) {
    return (fdps_base_stats){
        read_le_i16(unit->base_attack_le),
        read_le_i16(unit->base_defense_le),
        read_le_i16(unit->base_accuracy_le)
    };
}

void fdps_save_set_unit_base_stats(fdps_saved_unit *unit, fdps_base_stats stats) {
    write_le16(unit->base_attack_le, (uint16_t)stats.attack);
    write_le16(unit->base_defense_le, (uint16_t)stats.defense);
    write_le16(unit->base_accuracy_le, (uint16_t)stats.accuracy);
}

fdps_combat_stats fdps_save_unit_combat_stats(const fdps_saved_unit *unit) {
    return (fdps_combat_stats){
        read_le_i16(unit->attack_le), read_le_i16(unit->defense_le),
        read_le_i16(unit->accuracy_le), read_le_i16(unit->evasion_le)
    };
}

void fdps_save_set_unit_combat_stats(fdps_saved_unit *unit, fdps_combat_stats stats) {
    /* sub_24D70 @0x24d70 各保留低 16 位。 */
    write_le16(unit->attack_le, (uint16_t)stats.attack);
    write_le16(unit->defense_le, (uint16_t)stats.defense);
    write_le16(unit->accuracy_le, (uint16_t)stats.accuracy);
    write_le16(unit->evasion_le, (uint16_t)stats.evasion);
}

/* sub_2DB50 @0x2db50 清除所有活动记录的行动位，包括已离场的单位。 */
void fdps_save_clear_actions(fdps_active_snapshot *snapshot) {
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i)
        snapshot->actors[i].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
}

uint16_t fdps_save_unit_hp(const fdps_saved_unit *unit) {
    return read_le16(unit->hp_le);
}

uint16_t fdps_save_unit_max_hp(const fdps_saved_unit *unit) {
    return read_le16(unit->max_hp_le);
}

void fdps_save_set_unit_hp(fdps_saved_unit *unit, uint16_t hp) {
    write_le16(unit->hp_le, hp);
}

void fdps_save_set_unit_max_hp(fdps_saved_unit *unit, uint16_t hp) {
    write_le16(unit->max_hp_le, hp);
}

uint16_t fdps_save_unit_mp(const fdps_saved_unit *unit) {
    return read_le16(unit->mp_le);
}

uint16_t fdps_save_unit_max_mp(const fdps_saved_unit *unit) {
    return read_le16(unit->max_mp_le);
}

void fdps_save_set_unit_mp(fdps_saved_unit *unit, uint16_t mp) {
    write_le16(unit->mp_le, mp);
}

void fdps_save_set_unit_max_mp(fdps_saved_unit *unit, uint16_t mp) {
    write_le16(unit->max_mp_le, mp);
}

static fdps_save_slot_info slot_info(unsigned stage, unsigned roster_count) {
    if (stage == EMPTY_STAGE) return (fdps_save_slot_info){.state = FDPS_SAVE_EMPTY};
    return (fdps_save_slot_info){
        .state = roster_count > FDPS_SAVE_ROSTER_CAPACITY ? FDPS_SAVE_INVALID_COUNT : FDPS_SAVE_VALID,
        .stage = stage, .roster_count = roster_count
    };
}

static uint32_t save_checksum(const uint8_t *plain) {
    const uint8_t *footer = plain + CHECKSUM_OFFSET;
    return (uint32_t)footer[0] | ((uint32_t)footer[1] << 8) |
           ((uint32_t)footer[2] << 16) | ((uint32_t)footer[3] << 24);
}

static fdps_save_result read_save(const char *path, uint8_t data[SAVE_BYTES]) {
    if (!path) return FDPS_SAVE_IO;
    FILE *file = fd2_open_read(path);
    if (!file) return errno == ENOENT ? FDPS_SAVE_MISSING : FDPS_SAVE_IO;
    size_t count = fread(data, 1, SAVE_BYTES, file);
    int extra = fgetc(file);
    int read_error = ferror(file);
    int close_error = fclose(file);
    if (read_error || close_error) return FDPS_SAVE_IO;
    if (count != SAVE_BYTES || extra != EOF) return FDPS_SAVE_SIZE;

    fd_save_xor_crypt(data, SAVE_BYTES);
    return save_checksum(data) == fd_save_checksum_sum(data, CHECKSUM_OFFSET) ? FDPS_SAVE_OK : FDPS_SAVE_CHECKSUM;
}

const char *fdps_save_error_text(fdps_save_result result) {
    switch (result) {
    case FDPS_SAVE_MISSING: return "file not found";
    case FDPS_SAVE_IO: return "cannot read file";
    case FDPS_SAVE_SIZE: return "expected 22987 bytes";
    case FDPS_SAVE_CHECKSUM: return "checksum mismatch";
    default: return "unknown save error";
    }
}

static fdps_saved_active_header active_header(const uint8_t *data) {
    fdps_saved_active_header header;
    memcpy(&header, data + ACTIVE_META, sizeof(header));
    return header;
}

static fdps_save_slot_info active_info(const fdps_saved_active_header *header) {
    fdps_save_slot_info info = slot_info(header->stage, header->roster_count);
    if (info.state != FDPS_SAVE_EMPTY && header->actor_count > FDPS_SAVE_ACTOR_CAPACITY)
        info.state = FDPS_SAVE_INVALID_COUNT;
    return info;
}

static bool validate_active_header(const fdps_saved_active_header *header) {
    fdps_save_slot_info info = active_info(header);
    if (info.state == FDPS_SAVE_EMPTY) return SDL_SetError("Active snapshot is empty");
    if (info.state == FDPS_SAVE_INVALID_COUNT) return SDL_SetError("Active snapshot has an invalid count");
    return true;
}

fdps_save_result fdps_save_inspect(const char *path, fdps_save_info *info) {
    if (!info) return FDPS_SAVE_IO;
    uint8_t data[SAVE_BYTES];
    fdps_save_result result = read_save(path, data);
    if (result != FDPS_SAVE_OK) return result;

    fdps_save_info candidate = {.checksum = save_checksum(data)};
    const fdps_saved_active_header active = active_header(data);
    candidate.active = active_info(&active);
    if (candidate.active.state != FDPS_SAVE_EMPTY) {
        candidate.turn = active.turn;
        candidate.actor_count = active.actor_count;
    }
    for (unsigned i = 1; i <= FDPS_SAVE_MANUAL_SLOTS; ++i) {
        const uint8_t *slot = data + manual_slot_offset(i) + MANUAL_META;
        candidate.manual[i - 1u] = slot_info(slot[0], slot[1]);
    }
    *info = candidate;
    return FDPS_SAVE_OK;
}

static void read_active_payload(fdps_active_snapshot *snapshot, const uint8_t *data,
                                fdps_saved_active_header header) {
    *snapshot = (fdps_active_snapshot){.header = header};
    memcpy(snapshot->stage_metadata, data, sizeof(snapshot->stage_metadata));
    memcpy(snapshot->roster, data + ROSTER_BASE, sizeof(snapshot->roster));
    memcpy(snapshot->actors, data + ACTOR_BASE, header.actor_count * sizeof(snapshot->actors[0]));
    memcpy(snapshot->terrain_state, data + ACTIVE_STATE, sizeof(snapshot->terrain_state));
}

bool fdps_save_load_active(const char *path, fdps_active_snapshot *snapshot) {
    if (!path || !snapshot) return SDL_SetError("Invalid active snapshot input");
    uint8_t data[SAVE_BYTES];
    fdps_save_result result = read_save(path, data);
    if (result != FDPS_SAVE_OK) return SDL_SetError("FDE.SAV %s (%s)", fdps_save_error_text(result), path);

    fdps_saved_active_header header = active_header(data);
    if (!validate_active_header(&header)) return false;
    read_active_payload(snapshot, data, header);
    return true;
}

static bool read_manual_payload(const uint8_t *data, unsigned slot, bool allow_empty, fdps_manual_slot *saved) {
    const uint8_t *source = data + manual_slot_offset(slot);
    fdps_saved_manual_header header;
    memcpy(&header, source + MANUAL_META, sizeof(header));
    fdps_save_slot_info info = slot_info(header.stage, header.roster_count);
    if (info.state == FDPS_SAVE_EMPTY && !allow_empty) return SDL_SetError("Manual slot %u is empty", slot);
    if (info.state == FDPS_SAVE_INVALID_COUNT) return SDL_SetError("Manual slot %u has an invalid count", slot);

    saved->header = header;
    memcpy(saved->roster, source, sizeof(saved->roster));
    return true;
}

bool fdps_save_load_manual(const char *path, unsigned slot, fdps_manual_slot *saved) {
    if (!path || !saved || slot < 1 || slot > FDPS_SAVE_MANUAL_SLOTS)
        return SDL_SetError("Invalid manual slot input");
    uint8_t data[SAVE_BYTES];
    const fdps_save_result result = read_save(path, data);
    if (result != FDPS_SAVE_OK) return SDL_SetError("FDE.SAV %s (%s)", fdps_save_error_text(result), path);
    return read_manual_payload(data, slot, false, saved);
}

bool fdps_save_read_slots(const char *path, bool allow_missing, fdps_manual_slot slots[FDPS_SAVE_MANUAL_SLOTS]) {
    if (!path || !slots) return SDL_SetError("Invalid manual slot input");
    uint8_t data[SAVE_BYTES];
    const fdps_save_result result = read_save(path, data);
    if (result == FDPS_SAVE_MISSING && allow_missing) memset(data, 0xff, sizeof(data));
    else if (result != FDPS_SAVE_OK) return SDL_SetError("FDE.SAV %s (%s)", fdps_save_error_text(result), path);
    fdps_manual_slot candidate[FDPS_SAVE_MANUAL_SLOTS];
    for (unsigned i = 0; i < FDPS_SAVE_MANUAL_SLOTS; ++i)
        if (!read_manual_payload(data, i + 1u, true, &candidate[i])) return false;
    memcpy(slots, candidate, sizeof(candidate));
    return true;
}

static bool publish_save(const char *path, const uint8_t data[SAVE_BYTES]) {
    char *temporary = NULL;
    if (SDL_asprintf(&temporary, "%s.tmp.%u.%" SDL_PRIu64, path, fd2_process_id(), SDL_GetPerformanceCounter()) < 0)
        return SDL_SetError("Cannot allocate save output path");
    FILE *file = fd2_create_exclusive(temporary);
    if (!file) {
        SDL_free(temporary);
        return SDL_SetError("Cannot stage output save (%s)", path);
    }
    bool written = fwrite(data, 1, SAVE_BYTES, file) == SAVE_BYTES;
    if (fd2_flush_close(file) != 0) written = false;
    bool published = written && fd2_publish_exclusive(temporary, path);
    if (!published) SDL_RemovePath(temporary);
    SDL_free(temporary);
    if (!written) return SDL_SetError("Cannot write output save (%s)", path);
    return published || SDL_SetError("Cannot publish new output save (%s)", path);
}

static void write_active_payload(uint8_t *data, const fdps_active_snapshot *snapshot) {
    memcpy(data, snapshot->stage_metadata, sizeof(snapshot->stage_metadata));
    memcpy(data + ROSTER_BASE, snapshot->roster, sizeof(snapshot->roster));
    /* sub_14EA0 只写实际使用的活动单位记录及快照头的已知范围。 */
    memcpy(data + ACTOR_BASE, snapshot->actors, snapshot->header.actor_count * sizeof(snapshot->actors[0]));
    memcpy(data + ACTIVE_STATE, snapshot->terrain_state, sizeof(snapshot->terrain_state));
    memcpy(data + ACTIVE_META, &snapshot->header, sizeof(snapshot->header));
}

static void write_manual_payload(uint8_t *destination, const void *roster, const void *header) {
    /* sub_241E0 写完整角色区及槽头前十字节，时间等字段随角色区末尾交接。 */
    memcpy(destination, roster, MANUAL_META);
    memcpy(destination + MANUAL_META, header, MANUAL_META_WRITTEN);
}

static bool read_base_save(const char *path, uint8_t data[SAVE_BYTES]) {
    fdps_save_result result = read_save(path, data);
    return result == FDPS_SAVE_OK || SDL_SetError("Base save %s (%s)", fdps_save_error_text(result), path);
}

static void initialize_active_save(uint8_t data[SAVE_BYTES]) {
    /* sub_14EA0 在 0x1512a 至 0x15151 设置四处标记，其他未写区用零初始化。 */
    memset(data, 0, SAVE_BYTES);
    for (unsigned slot = 1; slot <= FDPS_SAVE_MANUAL_SLOTS; ++slot)
        data[manual_slot_offset(slot) + MANUAL_META] = EMPTY_STAGE;
    data[FIRST_ACTIVE_MARKER] = EMPTY_STAGE;
}

static void encode_save(uint8_t data[SAVE_BYTES]) {
    uint32_t checksum = fd_save_checksum_sum(data, CHECKSUM_OFFSET);
    for (unsigned i = 0; i < 4; ++i) data[CHECKSUM_OFFSET + i] = (uint8_t)(checksum >> (8u * i));
    fd_save_xor_crypt(data, SAVE_BYTES);
}

static bool encode_and_publish(const char *output, uint8_t data[SAVE_BYTES]) {
    encode_save(data);
    return publish_save(output, data);
}

bool fdps_save_validate_active(const fdps_active_snapshot *snapshot) {
    if (!snapshot) return SDL_SetError("Invalid active snapshot output");
    return validate_active_header(&snapshot->header);
}

static bool valid_manual_snapshot(unsigned slot, const fdps_manual_slot *saved) {
    if (!saved || slot < 1 || slot > FDPS_SAVE_MANUAL_SLOTS) return SDL_SetError("Invalid manual slot output");
    fdps_save_slot_info info = slot_info(saved->header.stage, saved->header.roster_count);
    if (info.state == FDPS_SAVE_EMPTY) return SDL_SetError("Manual slot %u is empty", slot);
    if (info.state == FDPS_SAVE_INVALID_COUNT) return SDL_SetError("Manual slot %u has an invalid count", slot);
    return true;
}

bool fdps_save_write_active(const char *base_path, const fdps_active_snapshot *snapshot,
                            const char *output, const fd2_output_policy *policy) {
    if (!output || !policy || !policy->game_dir)
        return SDL_SetError("Invalid active snapshot output");
    if (!fdps_save_validate_active(snapshot)) return false;

    uint8_t base[SAVE_BYTES];
    if (!fd2_can_replace_file_with_policy(output, policy)) return false;
    if (base_path) {
        if (!read_base_save(base_path, base)) return false;
    } else {
        initialize_active_save(base);
    }
    write_active_payload(base, snapshot);
    return encode_and_publish(output, base);
}

bool fdps_save_write_manual(const char *base_path, unsigned slot, const fdps_manual_slot *saved,
                            const char *output, const fd2_output_policy *policy) {
    if (!output || !policy || !policy->game_dir)
        return SDL_SetError("Invalid manual slot output");
    if (!valid_manual_snapshot(slot, saved)) return false;

    uint8_t base[SAVE_BYTES];
    if (!fd2_can_replace_file_with_policy(output, policy)) return false;
    if (base_path) {
        if (!read_base_save(base_path, base)) return false;
    } else {
        /* sub_241E0 在 0x242dc 以 0xff 填满新容器。 */
        memset(base, EMPTY_STAGE, sizeof(base));
    }
    write_manual_payload(base + manual_slot_offset(slot), saved->roster, &saved->header);
    return encode_and_publish(output, base);
}

static char *resolve_save_target(const char *path) {
    bool missing;
    char *existing = fd2_resolved_path(path, &missing);
    if (existing) {
        SDL_PathInfo info;
        char *target = SDL_GetPathInfo(existing, &info) && info.type == SDL_PATHTYPE_FILE ? SDL_strdup(existing) : NULL;
        free(existing);
        return target;
    }
    if (!missing) return NULL;

    const char *name = fd2_filename(path);
    size_t length = strlen(name);
    char separator = fd2_path_separators[0];
    if (!length || (separator == '\\' && (name[length - 1] == '.' || name[length - 1] == ' '))) return NULL;
    char *parent = fd2_parent_directory(path);
    if (!parent) return NULL;
    char *directory = fd2_resolved_path(parent, &missing);
    SDL_free(parent);
    char *target = NULL;
    if (directory) {
        const char join[] = {separator, '\0'};
        size_t end = strlen(directory);
        SDL_asprintf(&target, "%s%s%s", directory, end && strchr(fd2_path_separators, directory[end - 1]) ? "" : join,
                     name);
    }
    free(directory);
    return target;
}

static fd2_replace_result update_save(const char *path, const fdps_active_snapshot *snapshot,
                                      unsigned slot, const fdps_manual_slot *saved, const fd2_output_policy *policy) {
    if (!path || !*path || !policy || !policy->game_dir) {
        SDL_SetError("Invalid save update path");
        return FD2_REPLACE_FAILED;
    }
    if (!fd2_can_replace_file_with_policy(path, policy)) return FD2_REPLACE_FAILED;
    char *target = resolve_save_target(path);
    char *lock_path = NULL;
    if (!target || SDL_asprintf(&lock_path, "%s.lock", target) < 0) {
        SDL_free(lock_path);
        SDL_free(target);
        SDL_SetError("Cannot resolve save update path (%s)", path);
        return FD2_REPLACE_FAILED;
    }
    intptr_t lock = fd2_can_replace_file_with_policy(target, policy) && fd2_can_replace_file_with_policy(lock_path, policy)
        ? fd2_try_lock_file(lock_path) : -1;
    SDL_free(lock_path);
    fd2_replace_result result = FD2_REPLACE_FAILED;
    if (lock != -1) {
        uint8_t data[SAVE_BYTES];
        fdps_save_result read = read_save(target, data);
        if (read == FDPS_SAVE_MISSING) {
            if (snapshot) initialize_active_save(data);
            else memset(data, EMPTY_STAGE, sizeof(data));
        }
        if (read == FDPS_SAVE_OK || read == FDPS_SAVE_MISSING) {
            if (snapshot) write_active_payload(data, snapshot);
            else write_manual_payload(data + manual_slot_offset(slot), saved->roster, &saved->header);
            encode_save(data);
            if (read == FDPS_SAVE_MISSING) {
                if (fd2_can_replace_file_with_policy(target, policy) && publish_save(target, data))
                    result = FD2_REPLACE_OK;
            } else {
                result = fd2_replace_file_with_policy(target, data, sizeof(data), policy);
                if (result == FD2_REPLACE_FAILED) SDL_SetError("Cannot replace save (%s)", path);
            }
        } else {
            SDL_SetError("FDE.SAV %s (%s)", fdps_save_error_text(read), path);
        }
        fd2_unlock_file(lock);
    }
    SDL_free(target);
    return result;
}

fd2_replace_result fdps_save_update_active(const char *path, const fdps_active_snapshot *snapshot,
                                          const fd2_output_policy *policy) {
    if (!fdps_save_validate_active(snapshot)) return FD2_REPLACE_FAILED;
    return update_save(path, snapshot, 0, NULL, policy);
}

fd2_replace_result fdps_save_update_manual(const char *path, unsigned slot, const fdps_manual_slot *saved,
                                          const fd2_output_policy *policy) {
    if (!valid_manual_snapshot(slot, saved)) return FD2_REPLACE_FAILED;
    return update_save(path, NULL, slot, saved, policy);
}

bool fdps_save_merge(const char *base_path, const char *source_path, unsigned entry,
                     const char *output, const fd2_output_policy *policy) {
    if (entry > FDPS_SAVE_MANUAL_SLOTS) return SDL_SetError("Invalid save entry");
    if (!fd2_can_replace_file_with_policy(output, policy)) return false;
    uint8_t base[SAVE_BYTES], source[SAVE_BYTES];
    if (!read_base_save(base_path, base)) return false;
    fdps_save_result result = read_save(source_path, source);
    if (result != FDPS_SAVE_OK) return SDL_SetError("Source save %s (%s)", fdps_save_error_text(result), source_path);

    size_t slot = entry ? manual_slot_offset(entry) : 0;
    const uint8_t *manual = source + slot + MANUAL_META;
    const fdps_saved_active_header active = active_header(source);
    fdps_save_slot_info info = entry ? slot_info(manual[0], manual[1]) : active_info(&active);
    if (info.state == FDPS_SAVE_EMPTY) return SDL_SetError("Source save entry is empty");
    if (info.state == FDPS_SAVE_INVALID_COUNT) return SDL_SetError("Source save entry has an invalid count");
    if (entry) {
        write_manual_payload(base + slot, source + slot, manual);
    } else {
        fdps_active_snapshot snapshot;
        read_active_payload(&snapshot, source, active);
        write_active_payload(base, &snapshot);
    }
    return encode_and_publish(output, base);
}
