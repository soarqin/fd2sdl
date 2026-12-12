/* FDPS.EXE 的活动快照 sub_23E20（LE VA 0x23e20）调用
 * sub_227E0（0x227e0）准备安装资源，sub_30CC0（0x30cc0）核对盘号。
 * sub_2BA00（0x2ba00）使用 MPL 及 DTL 各自的行宽，
 * sub_2E910（0x2e910）根据已保存的地图状态更新图块及 DTL，
 * 0x23f34 读取 FDE.PAL，图块预览沿用 sub_56A0D（0x56a0d）的 CEL 行编码，
 * sub_23050（0x23050）按单位记录的图标号读取一组 12 帧。
 * sub_18B70（0x18b70）的 PROMAP.DAT 定长记录为路线预览提供地形耗费。
 * sub_34C10（0x34c10）和 sub_345A0（0x345a0）提供转职槽、图标、等级和回复上限字段的依据。
 * sub_1DD30（0x1dd30）和 sub_1E370（0x1e370）提供按图标查询的五项成长字段。
 * sub_24D70（0x24d70）从基础值、状态和装备字段计算四项派生属性。
 * sub_18BD0（0x18bd0）索引 MAGICDAT.DAT 的 7 字节记录。
 * sub_28570（0x28570）从记录开头读取有符号回复基值，再交给 sub_27070（0x27070）。
 * sub_28320（0x28320）和 sub_28F70（0x28f70）读取偏移 0x02 的成功率阈值。
 * sub_27C20（0x27c20）读取偏移 0x03 的射程码，sub_285C0（0x285c0）按 0x05 扣除 MP。
 * 手工槽经 sub_24490（0x24490）进入 sub_31210（0x31210），
 * 在关卡入口之后经 0x31522 核对盘号。 */
#include "common/fs/asset_io.h"
#include "resume.h"
#include "cel.h"
#include "field_rng.h"
#include "map.h"
#include "text.h"
#include "vfs.h"
#include "common/video/palette.h"

#include <SDL3/SDL.h>
#include <limits.h>
#include <string.h>

typedef struct { int32_t attack_percent, defense_percent; } fdps_terrain_modifier;
#include "attack_terrain.inc"
#include "fdps_growth.inc"

enum { FIELD_VFS, FIELD1_VFS, FIELD2_VFS, MISC_VFS, ARCHIVE_COUNT };
enum { CD2_FIRST_STAGE = 18, DSC_GROUP_BYTES = 32 };
enum { ATTR_HEADER_BYTES = 17, ATTR_RECORD_BYTES = 4, GRID_CHUNK_CELLS = 512 };
enum { ICON_FRAMES_PER_GROUP = 12 };
_Static_assert(sizeof(fdps_tile_attribute) == ATTR_RECORD_BYTES, "ATR record layout");
static const char *const archive_names[ARCHIVE_COUNT] = {"FIELD.VFS", "FIELD1.VFS", "FIELD2.VFS", "MISC.VFS"};

struct fdps_resume_pending {
    fdps_disc *disc;
    char *directory;
    bool manual;
    union {
        fdps_resume_state scene;
        fdps_manual_slot slot;
    } data;
};

typedef struct {
    unsigned width, height;
    uint64_t data_offset;
    const char *name;
} scene_grid;

static const fdps_vfs_entry *require_entry(const fdps_vfs *indexes, unsigned archive,
                                          const char *name, uint32_t minimum) {
    const fdps_vfs_entry *entry = fdps_vfs_find(&indexes[archive], name);
    if (entry && entry->size >= minimum) return entry;
    SDL_SetError("Missing or short scene resource %s in %s", name, archive_names[archive]);
    return NULL;
}

#include "le_io.h"
#define read_le16 fdps_read_le16
#define read_le_i16 fdps_read_le_i16

static bool read_at(SDL_IOStream *file, uint64_t offset, void *data, size_t bytes) {
    return offset <= LONG_MAX && SDL_SeekIO(file, (long)offset, SDL_IO_SEEK_SET) >= 0 && SDL_ReadIO(file, data, bytes) == bytes;
}

static bool read_palette(const fdps_vfs *indexes, SDL_IOStream *misc, uint8_t components[FD2_PALETTE_SIZE]) {
    const fdps_vfs_entry *entry = require_entry(indexes, MISC_VFS, "FDE.PAL", FD2_PALETTE_SIZE);
    if (!entry) return false;
    if (!read_at(misc, entry->offset, components, FD2_PALETTE_SIZE))
        return SDL_SetError("Cannot read installation FDE.PAL");
    for (size_t i = 0; i < FD2_PALETTE_SIZE; ++i)
        if (components[i] > 63u) return SDL_SetError("FDE.PAL component %zu is outside VGA range", i);
    return true;
}

static bool read_movement_costs(const fdps_vfs *misc, SDL_IOStream *file, fdps_resume_state *out) {
    const fdps_vfs_entry *entry = fdps_vfs_find(misc, "PROMAP.DAT");
    if (!entry) return true;
    uint8_t records[FDPS_MOVEMENT_CLASS_COUNT + 1][10];
    if (entry->size != sizeof(records) || !read_at(file, entry->offset, records, sizeof(records)))
        return SDL_SetError("Invalid scene movement table PROMAP.DAT in MISC.VFS");
    /* sub_11E50 @0x11e50 使用第零行，移动按职业加一索引。 */
    SDL_memcpy(out->attack_costs, records[0], sizeof(out->attack_costs));
    for (unsigned row = 0; row < FDPS_MOVEMENT_CLASS_COUNT; ++row) {
        SDL_memcpy(out->movement_costs[row], records[row + 1], sizeof(out->movement_costs[row]));
        /* sub_19F80 @0x19f80 从攻击方职业行偏移 0x08 读取基础暴击率。 */
        out->critical_chance[row] = records[row + 1][8];
        /* sub_28320 @0x28320 读取目标职业行偏移 0x09 的字节。 */
        out->spell_damage_percent[row] = records[row + 1][9];
    }
    out->has_movement_costs = true;
    return true;
}

enum { ITEM_BYTES = 23, WEAPON_TYPE_MIN = 1, WEAPON_TYPE_MAX = 21 };
enum { EQUIPMENT_CLASSES = 36, EQUIPMENT_CATEGORIES = 6 };
enum { GROWTH_BYTES = 11, GROWTH_LOWER = 0, GROWTH_UPPER = 1 };

static SDL_IOStream *open_misc(const fdps_disc *disc, fdps_vfs *index) {
    char *path = fdps_disc_hdd_path(disc, "MISC.VFS");
    SDL_IOStream *file = path ? fd_open_asset(path) : NULL;
    SDL_free(path);
    if (file && fdps_vfs_open(index, file) == 0) return file;
    if (file) SDL_CloseIO(file);
    SDL_SetError("Cannot open installation MISC.VFS");
    return NULL;
}

/* sub_18B10 @0x18b10 索引 ENEMYDAT.DAT，sub_19F80 @0x19f80 读取该行末尾的经验。 */
bool fdps_resume_enemy_reward(const fdps_disc *disc, unsigned stage, unsigned icon, unsigned *reward) {
    enum { ENEMY_FIRST_ICON = 60, ENEMY_ROWS = 91, ENEMY_BYTES = 10 };
    const char *name = "ENEMYDAT.DAT";
    unsigned size = ENEMY_ROWS * ENEMY_BYTES, offset;
    if (icon >= ENEMY_FIRST_ICON && icon - ENEMY_FIRST_ICON < ENEMY_ROWS)
        offset = (icon - ENEMY_FIRST_ICON) * ENEMY_BYTES + 9;
    else if ((stage == 14 || stage == 18 || stage == 23) && icon == 35) {
        /* sub_19F80 @0x1a2f1 对决斗对手仍减 60。三关实机整表比对均定位到 FRIAPRDA 的同一字节。 */
        name = "FRIAPRDA.DAT";
        size = 1440;
        offset = 1203;
    } else return SDL_SetError("Unknown experience source for stage %u enemy icon %u", stage, icon);
    fdps_vfs index = {0};
    SDL_IOStream *file = open_misc(disc, &index);
    if (!file) return false;
    const fdps_vfs_entry *entry = fdps_vfs_find(&index, name);
    uint8_t value;
    bool ok = entry && entry->size == size && read_at(file, (uint64_t)entry->offset + offset, &value, sizeof(value));
    fdps_vfs_close(&index);
    SDL_CloseIO(file);
    if (!ok) return SDL_SetError("Missing or invalid %s in MISC.VFS", name);
    *reward = value;
    return true;
}

bool fdps_resume_read_spell_parameters(const fdps_disc *disc, fdps_spell_parameters parameters[FDPS_SAVE_SPELL_COUNT]) {
    fdps_vfs index = {0};
    SDL_IOStream *file = open_misc(disc, &index);
    if (!file) return false;
    uint8_t records[FDPS_SAVE_SPELL_COUNT][7];
    const fdps_vfs_entry *entry = fdps_vfs_find(&index, "MAGICDAT.DAT");
    const bool ok = entry && entry->size == sizeof(records) && read_at(file, entry->offset, records, sizeof(records));
    fdps_vfs_close(&index);
    SDL_CloseIO(file);
    if (!ok) return SDL_SetError("Missing or invalid MAGICDAT.DAT in MISC.VFS");
    for (unsigned i = 0; i < FDPS_SAVE_SPELL_COUNT; ++i)
        parameters[i] = (fdps_spell_parameters){.power = (int16_t)read_le_i16(records[i]), .hit_chance = records[i][2],
                                               .range = records[i][3], .area = records[i][4],
                                               .mp_cost = records[i][5], .side_mode = records[i][6]};
    return true;
}

static const fdps_vfs_entry *item_table(const fdps_vfs *index, bool required) {
    const fdps_vfs_entry *entry = fdps_vfs_find(index, "ITEM.DAT");
    if (entry && entry->size == FDPS_ITEM_COUNT * ITEM_BYTES) return entry;
    if (required) SDL_SetError("Missing or invalid ITEM.DAT in MISC.VFS");
    return NULL;
}

static bool read_item(SDL_IOStream *file, const fdps_vfs_entry *table, unsigned id, uint8_t row[ITEM_BYTES]) {
    return id < FDPS_ITEM_COUNT && read_at(file, (uint64_t)table->offset + id * ITEM_BYTES, row, ITEM_BYTES);
}

static fdps_item_parameters item_parameters(const uint8_t row[ITEM_BYTES]) {
    return (fdps_item_parameters){.type = row[0], .attack = (int16_t)read_le_i16(row + 1),
                                  .defense = (int16_t)read_le_i16(row + 5),
                                  .accuracy = (int16_t)read_le_i16(row + 3),
                                  .evasion = (int16_t)read_le_i16(row + 7), .effect = row[13],
                                  .power = (int16_t)read_le_i16(row + 14), .range = row[16],
                                  .ai_side_mode = row[17], .area = row[18], .price = (uint16_t)read_le_i16(row + 19),
                                  .side_mode = row[21]};
}

bool fdps_resume_read_items(const fdps_disc *disc, const fdps_saved_unit *unit,
                            fdps_item_parameters parameters[FDPS_SAVED_ITEM_SLOTS]) {
    fdps_vfs index = {0};
    SDL_IOStream *file = open_misc(disc, &index);
    if (!file) return false;
    const fdps_vfs_entry *table = item_table(&index, true);
    fdps_item_parameters next[FDPS_SAVED_ITEM_SLOTS] = {0};
    bool ok = table != NULL;
    for (size_t i = 0; ok && i < SDL_arraysize(unit->items); ++i) {
        const fdps_saved_item *item = &unit->items[i];
        if (item->flags & FDPS_SAVED_ITEM_EMPTY) break;
        uint8_t row[ITEM_BYTES];
        ok = read_item(file, table, item->id, row);
        if (ok) next[i] = item_parameters(row);
        else SDL_SetError("Cannot read item %u in slot %zu", (unsigned)item->id, i + 1);
    }
    fdps_vfs_close(&index);
    SDL_CloseIO(file);
    if (ok) SDL_memcpy(parameters, next, sizeof(next));
    return ok;
}

/* sub_31540 @0x31540 读取本关 SHOP 表，sub_31700 @0x31700 按组扫描并跳过空槽。 */
bool fdps_resume_read_village_stock(const fdps_disc *disc, unsigned stage, unsigned group,
                                    fdps_village_stock *stock) {
    if (!stock || stage >= 30 || group >= FDPS_SHOP_COUNT) return SDL_SetError("Invalid original shop table request");
    char name[14];
    SDL_snprintf(name, sizeof(name), "SHOP%02u.DAT", stage);
    char *path = fdps_disc_hdd_path(disc, "FIELD.VFS");
    SDL_IOStream *field = path ? fd_open_asset(path) : NULL;
    SDL_free(path);
    if (!field) return SDL_SetError("Cannot open installation FIELD.VFS");
    fdps_vfs index = {0};
    uint8_t data[FDPS_SHOP_COUNT][FDPS_SHOP_OFFER_CAPACITY];
    bool ok = fdps_vfs_open(&index, field) == 0;
    const fdps_vfs_entry *entry = ok ? fdps_vfs_find(&index, name) : NULL;
    ok = entry && entry->size == sizeof(data) && read_at(field, entry->offset, data, sizeof(data));
    fdps_vfs_close(&index);
    SDL_CloseIO(field);
    if (!ok) return SDL_SetError("Missing or invalid FIELD.VFS/%s", name);

    SDL_IOStream *misc = open_misc(disc, &index);
    if (!misc) return false;
    const fdps_vfs_entry *table = item_table(&index, true);
    fdps_village_stock selected = {0};
    ok = table != NULL;
    for (unsigned i = 0; ok && i < FDPS_SHOP_OFFER_CAPACITY; ++i) {
        unsigned id = data[group][i];
        if (id == UINT8_MAX) continue;
        uint8_t row[ITEM_BYTES];
        ok = read_item(misc, table, id, row);
        if (ok) {
            selected.ids[selected.count] = (uint8_t)id;
            selected.items[selected.count++] = item_parameters(row);
        } else SDL_SetError("Invalid item %u in %s group %u", id, name, group);
    }
    fdps_vfs_close(&index);
    SDL_CloseIO(misc);
    if (ok) *stock = selected;
    return ok;
}

static int32_t scaled_combat_stat(int32_t value) {
    /* 0x24e41 与 0x24e5b 使用 binary64 倍率，随后由 __CHP 向零截断。 */
    volatile double product = (double)value * 1.15;
    return (int32_t)product;
}

static bool refresh_combat_stats(SDL_IOStream *file, const fdps_vfs_entry *table, fdps_saved_unit *unit) {
    const fdps_base_stats base = fdps_save_unit_base_stats(unit);
    const int32_t accuracy = (int32_t)base.accuracy + (unit->accuracy_boost ? 15 : 0);
    fdps_combat_stats stats = {base.attack, base.defense, accuracy, accuracy};
    for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i) {
        const fdps_saved_item item = unit->items[i];
        if (!(item.flags & FDPS_SAVED_ITEM_EQUIPPED)) continue;
        uint8_t row[ITEM_BYTES];
        if (!table) return SDL_SetError("Missing or invalid ITEM.DAT in MISC.VFS");
        if ((item.flags & FDPS_SAVED_ITEM_EMPTY) || !read_item(file, table, item.id, row))
            return SDL_SetError("Invalid equipped item %u in slot %u", (unsigned)item.id, i + 1);
        stats.attack += read_le_i16(row + 1);
        stats.defense += read_le_i16(row + 5);
        stats.accuracy += read_le_i16(row + 3);
        stats.evasion += read_le_i16(row + 7);
    }
    if (unit->attack_boost) stats.attack = scaled_combat_stat(stats.attack);
    if (unit->defense_boost) stats.defense = scaled_combat_stat(stats.defense);
    fdps_save_set_unit_combat_stats(unit, stats);
    return true;
}

bool fdps_resume_refresh_combat_stats_batch(const fdps_disc *disc, fdps_saved_unit *units, unsigned count) {
    fdps_vfs index = {0};
    SDL_IOStream *file = open_misc(disc, &index);
    if (!file) return false;
    const fdps_vfs_entry *table = item_table(&index, false);
    bool refreshed = true;
    for (unsigned i = 0; i < count; ++i) {
        if (!refresh_combat_stats(file, table, &units[i])) {
            refreshed = false;
            break;
        }
    }
    fdps_vfs_close(&index);
    SDL_CloseIO(file);
    return refreshed;
}

bool fdps_resume_refresh_combat_stats(const fdps_disc *disc, fdps_saved_unit *unit) {
    return fdps_resume_refresh_combat_stats_batch(disc, unit, 1);
}

static bool weapon_category(uint8_t category) {
    return category >= WEAPON_TYPE_MIN && category <= WEAPON_TYPE_MAX;
}

static bool valid_weapon_range(const uint8_t row[ITEM_BYTES]) {
    return row[12] >= FDPS_ATTACK_AXIAL_RANGE || row[11] <= row[12];
}

static bool read_class_categories(SDL_IOStream *file, const fdps_vfs *index, unsigned class_id,
                                  uint8_t categories[EQUIPMENT_CATEGORIES]) {
    if (class_id >= EQUIPMENT_CLASSES) return SDL_SetError("Class is outside PROEQU.DAT");
    const fdps_vfs_entry *entry = fdps_vfs_find(index, "PROEQU.DAT");
    if (!entry || entry->size != EQUIPMENT_CLASSES * EQUIPMENT_CATEGORIES ||
        !read_at(file, (uint64_t)entry->offset + class_id * EQUIPMENT_CATEGORIES, categories, EQUIPMENT_CATEGORIES))
        return SDL_SetError("Missing or invalid PROEQU.DAT in MISC.VFS");
    return true;
}

/* sub_25FE0 @0x25fe0 检查职业，sub_26070 @0x26070 与商店预览按类别区分武器和防具。 */
static bool inspect_equipment(SDL_IOStream *file, const fdps_vfs *index, const fdps_vfs_entry *table,
                              const fdps_saved_unit *unit, const fdps_item_parameters *item,
                              fdps_village_equipment *preview) {
    *preview = (fdps_village_equipment){.replace_slot = FDPS_SAVED_ITEM_SLOTS};
    uint8_t categories[EQUIPMENT_CATEGORIES];
    bool ok = table && read_class_categories(file, index, unit->class_id, categories);
    if (ok && memchr(categories, item->type, sizeof(categories))) {
        const fdps_base_stats base = fdps_save_unit_base_stats(unit);
        preview->eligible = true;
        preview->stats = (fdps_combat_stats){base.attack + item->attack, base.defense + item->defense,
                                             base.accuracy + item->accuracy, base.accuracy + item->evasion};
        const bool weapon = item->type <= WEAPON_TYPE_MAX;
        for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i) {
            const fdps_saved_item held = unit->items[i];
            if (!(held.flags & FDPS_SAVED_ITEM_EQUIPPED)) continue;
            uint8_t row[ITEM_BYTES];
            if ((held.flags & FDPS_SAVED_ITEM_EMPTY) || !read_item(file, table, held.id, row)) {
                ok = SDL_SetError("Invalid equipped item %u in slot %u", (unsigned)held.id, i + 1);
                break;
            }
            const fdps_item_parameters equipped = item_parameters(row);
            if ((equipped.type <= 21) != weapon) {
                preview->stats.attack += equipped.attack;
                preview->stats.defense += equipped.defense;
                preview->stats.accuracy += equipped.accuracy;
                preview->stats.evasion += equipped.evasion;
            } else if (equipped.type) {
                preview->replace_mask |= (uint8_t)(1u << i);
                if (preview->replace_slot == FDPS_SAVED_ITEM_SLOTS && equipped.type <= 39) {
                    preview->replace_slot = i;
                    preview->old_price = equipped.price;
                }
            }
        }
    }
    return ok;
}

/* sub_33570 @0x33570 只为类别 1–39 的商品计算试装属性与折价槽。 */
bool fdps_resume_village_equipment(const fdps_disc *disc, const fdps_saved_unit *unit,
                                   const fdps_item_parameters *item, fdps_village_equipment *preview) {
    *preview = (fdps_village_equipment){.replace_slot = FDPS_SAVED_ITEM_SLOTS};
    if (!item->type || item->type > 39) return true;
    fdps_vfs index = {0};
    SDL_IOStream *file = open_misc(disc, &index);
    if (!file) return false;
    const bool ok = inspect_equipment(file, &index, item_table(&index, true), unit, item, preview);
    fdps_vfs_close(&index);
    SDL_CloseIO(file);
    return ok;
}

/* sub_25DA0 @0x25da0 在清单内换装。同类旧槽的整字节置零，所选槽写 0x40。 */
bool fdps_resume_equip_item(const fdps_disc *disc, fdps_saved_unit *unit, unsigned slot, bool *equipped) {
    *equipped = false;
    if (slot >= FDPS_SAVED_ITEM_SLOTS || (unit->items[slot].flags & FDPS_SAVED_ITEM_EMPTY))
        return SDL_SetError("Equipment needs an occupied inventory slot");
    fdps_vfs index = {0};
    SDL_IOStream *file = open_misc(disc, &index);
    if (!file) return false;
    const fdps_vfs_entry *table = item_table(&index, true);
    uint8_t row[ITEM_BYTES];
    bool ok = table && read_item(file, table, unit->items[slot].id, row);
    if (ok) {
        fdps_village_equipment preview;
        const fdps_item_parameters item = item_parameters(row);
        ok = inspect_equipment(file, &index, table, unit, &item, &preview);
        if (ok && preview.eligible) {
            fdps_saved_unit next = *unit;
            for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i)
                if (preview.replace_mask & (1u << i)) next.items[i].flags = 0;
            next.items[slot].flags = FDPS_SAVED_ITEM_EQUIPPED;
            ok = refresh_combat_stats(file, table, &next);
            if (ok) {
                *unit = next;
                *equipped = true;
            }
        }
    } else if (table) SDL_SetError("Invalid inventory item %u in slot %u", (unsigned)unit->items[slot].id, slot + 1);
    fdps_vfs_close(&index);
    SDL_CloseIO(file);
    return ok;
}

/* sub_25140 @0x25140 查装备类别，sub_18B40 @0x18b40 按 23 字节索引 ITEM.DAT。
 * sub_15D00 @0x15d00 内读取记录 +0x0b 与 +0x0c。 */
fdps_weapon_range_status fdps_resume_weapon_range(const fdps_disc *disc, const fdps_saved_unit *unit,
                                                 fdps_weapon_range *range) {
    fdps_vfs index = {0};
    SDL_IOStream *file = open_misc(disc, &index);
    if (!file) return FDPS_WEAPON_RANGE_ERROR;
    fdps_weapon_range_status result = FDPS_WEAPON_RANGE_ERROR;
    fdps_weapon_range found;
    const fdps_vfs_entry *entry = item_table(&index, true);
    if (!entry) goto done;
    for (size_t i = 0; i < SDL_arraysize(unit->items); ++i) {
        const fdps_saved_item *item = &unit->items[i];
        if (!(item->flags & FDPS_SAVED_ITEM_EQUIPPED)) continue;
        uint8_t row[ITEM_BYTES];
        if ((item->flags & FDPS_SAVED_ITEM_EMPTY) || !read_item(file, entry, item->id, row)) {
            SDL_SetError("Invalid equipped item %u in slot %zu", (unsigned)item->id, i + 1);
            goto done;
        }
        if (!weapon_category(row[0])) continue;
        if (!valid_weapon_range(row)) {
            SDL_SetError("Invalid range on equipped weapon %u", (unsigned)item->id);
            goto done;
        }
        /* sub_19F80 @0x19f80 读取武器偏移 0x09 的效果类型和 0x0a 的阈值。 */
        found = (fdps_weapon_range){.minimum = row[11], .maximum = row[12],
                                    .effect = row[9], .effect_value = row[10]};
        result = FDPS_WEAPON_RANGE_OK;
        goto done;
    }
    result = FDPS_WEAPON_RANGE_NONE;
done:
    fdps_vfs_close(&index);
    SDL_CloseIO(file);
    if (result == FDPS_WEAPON_RANGE_OK) *range = found;
    return result;
}

static bool apply_growth(fdps_saved_unit *unit, const uint8_t row[GROWTH_BYTES], unsigned bound) {
    const fdps_base_stats base = fdps_save_unit_base_stats(unit);
    const int32_t attack = (int32_t)base.attack + row[bound];
    const int32_t defense = (int32_t)base.defense + row[2 + bound];
    const int32_t accuracy = (int32_t)base.accuracy + row[4 + bound];
    const unsigned hp_gain = row[6 + bound], mp_gain = row[8 + bound];
    const unsigned hp = fdps_save_unit_hp(unit), max_hp = fdps_save_unit_max_hp(unit);
    const unsigned mp = fdps_save_unit_mp(unit), max_mp = fdps_save_unit_max_mp(unit);
    if (attack > INT16_MAX || defense > INT16_MAX || accuracy > INT16_MAX ||
        hp > max_hp || mp > max_mp || max_hp + hp_gain > UINT16_MAX || max_mp + mp_gain > UINT16_MAX)
        return false;
    fdps_save_set_unit_base_stats(unit, (fdps_base_stats){(int16_t)attack, (int16_t)defense, (int16_t)accuracy});
    fdps_save_set_unit_hp(unit, (uint16_t)(hp + hp_gain));
    fdps_save_set_unit_max_hp(unit, (uint16_t)(max_hp + hp_gain));
    fdps_save_set_unit_mp(unit, (uint16_t)(mp + mp_gain));
    fdps_save_set_unit_max_mp(unit, (uint16_t)(max_mp + mp_gain));
    return true;
}

static bool read_growth_row(SDL_IOStream *file, const fdps_vfs *index, unsigned icon, uint8_t row[GROWTH_BYTES]) {
    const fdps_vfs_entry *entry = fdps_vfs_find(index, "FRILEVUP.DAT");
    if (!entry || entry->size != FDPS_GROWTH_RECORD_COUNT * GROWTH_BYTES || icon >= FDPS_GROWTH_RECORD_COUNT ||
        !read_at(file, (uint64_t)entry->offset + icon * GROWTH_BYTES, row, GROWTH_BYTES))
        return SDL_SetError("Missing or invalid FRILEVUP.DAT in MISC.VFS");
    return true;
}

/* sub_1DD30 @0x1dd30 在新等级匹配时调用 sub_282B0 @0x282b0 设置对应位。 */
static bool learn_level_spells(SDL_IOStream *file, const fdps_vfs *index, unsigned row, fdps_saved_unit *unit) {
    enum { LEARNING_ROWS = 60, LEARNING_BYTES = 12 };
    if (row == UINT8_MAX) return true;
    uint8_t data[LEARNING_BYTES];
    const fdps_vfs_entry *entry = fdps_vfs_find(index, "GETMGTAB.DAT");
    if (!entry || entry->size != LEARNING_ROWS * sizeof(data) || row >= LEARNING_ROWS ||
        !read_at(file, (uint64_t)entry->offset + row * sizeof(data), data, sizeof(data)))
        return SDL_SetError("Missing or invalid GETMGTAB.DAT in MISC.VFS");

    for (size_t offset = 0; offset < sizeof(data); offset += 2) {
        const unsigned level = data[offset], id = data[offset + 1];
        if (level == UINT8_MAX) continue;
        if (id >= FDPS_SAVE_SPELL_COUNT)
            return SDL_SetError("Invalid spell %u in GETMGTAB.DAT row %u", id, row);
        if (level == unit->level + 1u)
            unit->learned_spells[id / 8] |= (uint8_t)(1u << (id % 8));
    }
    return true;
}

static bool grow_level(const fdps_disc *disc, fdps_saved_unit *unit, uint32_t *random,
                       fd_growth_mode mode) {
    fdps_vfs index = {0};
    SDL_IOStream *file = open_misc(disc, &index);
    if (!file) return false;
    uint8_t row[GROWTH_BYTES];
    fdps_saved_unit projected = *unit;
    bool grown = false;
    if (!read_growth_row(file, &index, unit->icon_id, row)) goto done;
    uint32_t next = random ? *random : 0;
    if (random || mode != FD_GROWTH_RANDOM) {
        /* sub_1E370 @0x1e370 按五项顺序抽取，不含上限。固定档不消费成长随机数。 */
        for (size_t i = 0; i < GROWTH_BYTES - 1; i += 2) {
            int span = row[i + 1] - row[i];
            if (span < 0) {
                SDL_SetError("Invalid field growth bounds for icon %u", (unsigned)unit->icon_id);
                goto done;
            }
            if (mode == FD_GROWTH_MAX) row[i] = row[i + 1];
            else if (mode == FD_GROWTH_MAX_MINUS_ONE && span) row[i] = (uint8_t)(row[i + 1] - 1);
            else if (mode == FD_GROWTH_RANDOM && span)
                row[i] += (uint8_t)(fdps_field_random(&next) % (unsigned)span);
        }
    }
    if (!apply_growth(&projected, row, GROWTH_LOWER)) {
        SDL_SetError("Level growth stats are out of range");
        goto done;
    }
    if (!refresh_combat_stats(file, item_table(&index, false), &projected)) goto done;
    if (!learn_level_spells(file, &index, row[10], &projected)) goto done;
    if (random) {
        /* sub_1DD30 @0x1dd30 将成长只写到 +0x42 和 +0x46 的上限。 */
        fdps_save_set_unit_hp(&projected, fdps_save_unit_hp(unit));
        fdps_save_set_unit_mp(&projected, fdps_save_unit_mp(unit));
        *random = next;
    }
    *unit = projected;
    grown = true;
done:
    fdps_vfs_close(&index);
    SDL_CloseIO(file);
    return grown;
}

/* sub_1DD30 @0x1dd30 在增加等级后提交成长，经验余额在演出结束才写回。 */
unsigned fdps_resume_level_limit(unsigned icon) {
    return icon == level_limits[1] ? level_limits[2] : level_limits[0];
}

bool fdps_resume_field_experience(const fdps_disc *disc, fdps_saved_unit *unit, unsigned amount, uint32_t *random,
                                  fd_growth_mode mode, uint8_t *balance) {
    fdps_saved_unit next = *unit;
    const unsigned limit = fdps_resume_level_limit(next.icon_id);
    unsigned experience = next.experience;
    if (next.level < limit) {
        experience += amount;
        if (experience >= 100) {
            if (!grow_level(disc, &next, random, mode)) return false;
            ++next.level;
            experience = next.level == limit || next.level == level_limits[0] ? 0 : experience - 100;
        }
    }
    *balance = (uint8_t)SDL_min(experience, 99u);
    *unit = next;
    return true;
}

/* sub_23980 @0x23980 以活动角色更新名册，再清状态和恢复上限。 */
bool fdps_resume_sync_victory(const fdps_disc *disc, fdps_active_snapshot *snapshot) {
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *actor = &snapshot->actors[i];
        if (!actor->character_id && (actor->flags & FDPS_SAVED_UNIT_ABSENT)) continue;
        for (unsigned j = 0; j < snapshot->header.roster_count; ++j) {
            fdps_saved_unit *member = &snapshot->roster[j];
            if (actor->character_id != member->character_id) continue;
            *member = *actor;
            member->flags &= FDPS_SAVED_UNIT_ABSENT;
            member->attack_boost = member->defense_boost = member->accuracy_boost = 0;
            member->poison_turns = member->action_lock = member->bytes_27_36[0] = 0;
            if (!(member->flags & FDPS_SAVED_UNIT_ABSENT)) fdps_save_set_unit_hp(member, fdps_save_unit_max_hp(member));
            fdps_save_set_unit_mp(member, fdps_save_unit_max_mp(member));
            if (member->experience > 99) member->experience = 0;
        }
    }
    return fdps_resume_refresh_combat_stats_batch(disc, snapshot->roster, snapshot->header.roster_count);
}

static bool project_promotion_unit(fdps_saved_unit *unit, const uint8_t rank[3], const uint8_t growth[GROWTH_BYTES],
                                   SDL_IOStream *file, const fdps_vfs_entry *items, const uint8_t categories[EQUIPMENT_CATEGORIES]) {
    const unsigned movement = unit->movement_points + rank[2];
    if (movement > UINT8_MAX || !apply_growth(unit, growth, GROWTH_UPPER))
        return SDL_SetError("Promotion stats are out of range");

    for (unsigned i = 0; categories && i < FDPS_SAVED_ITEM_SLOTS; ++i) {
        fdps_saved_item *item = &unit->items[i];
        if (!(item->flags & FDPS_SAVED_ITEM_EQUIPPED)) continue;
        uint8_t row[ITEM_BYTES];
        if (!items) return SDL_SetError("Missing or invalid ITEM.DAT in MISC.VFS");
        if ((item->flags & FDPS_SAVED_ITEM_EMPTY) || !read_item(file, items, item->id, row))
            return SDL_SetError("Invalid equipped item %u in slot %u", (unsigned)item->id, i + 1);
        if (!memchr(categories, row[0], EQUIPMENT_CATEGORIES)) item->flags &= (uint8_t)~FDPS_SAVED_ITEM_EQUIPPED;
    }
    unit->icon_id = rank[0];
    unit->class_id = rank[1];
    unit->level = 1;
    unit->movement_points = (uint8_t)movement;
    return refresh_combat_stats(file, items, unit);
}

bool fdps_resume_project_promotion(const fdps_disc *disc, unsigned slot,
                                   const fdps_saved_unit before[2], fdps_saved_unit after[2]) {
    enum { RANK_ROWS = 9 };
    const unsigned character = before[0].character_id;
    if (slot >= FDPS_PROMOTION_SLOT_COUNT || character >= RANK_ROWS || before[1].character_id != character)
        return SDL_SetError("The unit has no such promotion slot");
    fdps_vfs index = {0};
    SDL_IOStream *file = open_misc(disc, &index);
    if (!file) return false;
    bool ok = false;
    uint8_t rank[3], growth[GROWTH_BYTES], categories[EQUIPMENT_CATEGORIES];
    const fdps_vfs_entry *ranks = fdps_vfs_find(&index, "RANKUP.DAT");
    if (!ranks || ranks->size != RANK_ROWS * FDPS_PROMOTION_SLOT_COUNT * sizeof(rank) ||
        !read_at(file, (uint64_t)ranks->offset + (character * FDPS_PROMOTION_SLOT_COUNT + slot) * sizeof(rank),
                 rank, sizeof(rank))) {
        SDL_SetError("Missing or invalid RANKUP.DAT in MISC.VFS");
        goto done;
    }
    if ((!rank[0] && !rank[1] && !rank[2]) || rank[0] == character || rank[0] >= FDPS_GROWTH_RECORD_COUNT ||
        rank[1] >= EQUIPMENT_CLASSES) {
        SDL_SetError("The unit has no valid promotion in slot %u", slot);
        goto done;
    }
    if (!read_growth_row(file, &index, rank[0], growth)) goto done;
    if (!read_class_categories(file, &index, rank[1], categories)) goto done;
    const fdps_vfs_entry *items = item_table(&index, false);
    fdps_saved_unit projected[2] = {before[0], before[1]};
    if (!project_promotion_unit(&projected[0], rank, growth, file, items, categories) ||
        !project_promotion_unit(&projected[1], rank, growth, file, items, categories)) goto done;
    SDL_memcpy(after, projected, sizeof(projected));
    ok = true;
done:
    fdps_vfs_close(&index);
    SDL_CloseIO(file);
    return ok;
}

/* sub_345A0 @0x345a0、sub_34C10 @0x34c10：道具按顺序择职，保留装备和已获经验。 */
bool fdps_resume_project_church_rank(const fdps_disc *disc, const fdps_saved_unit *before, fdps_saved_unit *after) {
    enum { RANK_ROWS = 9 };
    const unsigned character = before->character_id;
    if (character >= RANK_ROWS || before->icon_id >= RANK_ROWS || before->level < 20)
        return SDL_SetError("The unit cannot promote in the original church");
    unsigned slot = 0, item_slot = FDPS_SAVED_ITEM_SLOTS;
    /* sub_34520 @0x34520 按实际件数读取前几个编号，sub_25200 不再判断这个槽的标志。 */
    const unsigned count = fdps_save_unit_item_count(before);
    for (unsigned i = 0; i < count; ++i) {
        const unsigned item = before->items[i].id;
        const unsigned rank = item == promotion_items[3] && before->icon_id == 0 ? 3 :
                              item == promotion_items[1] ? 1 : item == promotion_items[2] ? 2 : 0;
        if (rank && (!slot || rank == 3 || (rank == 1 && slot == 2)) && rank != slot) {
            item_slot = i;
            slot = rank;
        }
    }
    fdps_vfs index = {0};
    SDL_IOStream *file = open_misc(disc, &index);
    if (!file) return false;
    uint8_t ranks[FDPS_PROMOTION_SLOT_COUNT][3], growth[GROWTH_BYTES];
    const fdps_vfs_entry *entry = fdps_vfs_find(&index, "RANKUP.DAT");
    fdps_saved_unit next = *before;
    bool ok = entry && entry->size == RANK_ROWS * sizeof(ranks) &&
              read_at(file, (uint64_t)entry->offset + character * sizeof(ranks), ranks, sizeof(ranks));
    if (!ok) SDL_SetError("Missing or invalid RANKUP.DAT in MISC.VFS");
    if (ok) {
        if (slot && ranks[0][0] != ranks[slot][0]) {
            memmove(&next.items[item_slot], &next.items[item_slot + 1],
                    (FDPS_SAVED_ITEM_SLOTS - item_slot - 1) * sizeof(next.items[0]));
            next.items[FDPS_SAVED_ITEM_SLOTS - 1].flags = FDPS_SAVED_ITEM_EMPTY;
        }
        ok = read_growth_row(file, &index, ranks[slot][0], growth) &&
             project_promotion_unit(&next, ranks[slot], growth, file, item_table(&index, false), NULL);
    }
    fdps_vfs_close(&index);
    SDL_CloseIO(file);
    if (ok) *after = next;
    return ok;
}

static uint8_t *read_preview_cel(SDL_IOStream *file, uint64_t offset, size_t size, const char *name, fdps_cel *image) {
    uint8_t *bytes = SDL_malloc(size);
    if (!bytes) {
        SDL_OutOfMemory();
        return NULL;
    }
    if (!read_at(file, offset, bytes, size) || fdps_cel_open(image, bytes, size) != 0 ||
        image->info.width > FDPS_TILE_PREVIEW_SIDE || image->info.height > FDPS_TILE_PREVIEW_SIDE) {
        SDL_SetError("Cannot read previews in %s", name);
        SDL_free(bytes);
        return NULL;
    }
    return bytes;
}

static bool decode_preview(const fdps_cel *image, unsigned frame, const char *name,
                           const uint8_t *palette, fdps_tile_preview *preview) {
    enum { SIDE = FDPS_TILE_PREVIEW_SIDE, PIXELS = SIDE * SIDE };
    unsigned width = image->info.width, height = image->info.height;
    /* RLE 跳过的像素保留初值。用两种初值区分透明像素和不透明色号 0、255。 */
    uint8_t low[PIXELS] = {0}, high[PIXELS];
    SDL_memset(high, 255, sizeof(high));
    if (fdps_cel_decode(image, frame, low, width, sizeof(low)) != 0 ||
        fdps_cel_decode(image, frame, high, width, sizeof(high)) != 0)
        return SDL_SetError("Invalid preview frame %u in %s", frame, name);
    for (unsigned y = 0; y < SIDE; ++y) {
        for (unsigned x = 0; x < SIDE; ++x) {
            unsigned source = (y * height / SIDE) * width + x * width / SIDE;
            if (low[source] != high[source]) continue;
            unsigned pixel_index = y * SIDE + x;
            preview->indices[pixel_index] = low[source];
            const uint8_t *rgb = palette + 3u * low[source];
            uint8_t *pixel = &preview->rgba[4u * pixel_index];
            pixel[0] = fd2_pal_expand6(rgb[0]);
            pixel[1] = fd2_pal_expand6(rgb[1]);
            pixel[2] = fd2_pal_expand6(rgb[2]);
            pixel[3] = 255;
        }
    }
    return true;
}

static bool prepare_icon_previews(SDL_IOStream *file, size_t size, const uint8_t *palette, fdps_resume_icons *index) {
    fdps_cel image;
    uint8_t *encoded = read_preview_cel(file, 0, size, "ICON.CEL", &image);
    if (!encoded) return false;
    bool ok = false;
    index->previews = SDL_calloc(index->count, sizeof(*index->previews));
    if (!index->previews) {
        SDL_OutOfMemory();
        goto done;
    }
    for (unsigned slot = 0; slot < index->count; ++slot) {
        unsigned frame = index->ids[slot] * ICON_FRAMES_PER_GROUP;
        if (!decode_preview(&image, frame, "ICON.CEL", palette, &index->previews[slot])) goto done;
    }
    ok = true;
done:
    SDL_free(encoded);
    return ok;
}

static bool prepare_unit_icons(const fdps_disc *disc, const fdps_saved_unit *units, unsigned count,
                               const char *kind, const uint8_t *palette, fdps_resume_icons *index) {
    char *path = fdps_disc_hdd_path(disc, "ICON.CEL");
    SDL_IOStream *file = path ? fd_open_asset(path) : NULL;
    SDL_free(path);
    if (!file) return SDL_SetError("Cannot read installation ICON.CEL");

    fdps_cel_info cel;
    Sint64 size = SDL_GetIOSize(file);
    bool ok = false;
    if (size < 0 || SDL_SeekIO(file, 0, SDL_IO_SEEK_SET) < 0 || fdps_cel_inspect_file(&cel, file, (size_t)size) != 0) {
        SDL_SetError("Invalid installation ICON.CEL index");
        goto done;
    }
    /* 原入口从 0x0f 读取帧表，安装图标的尺寸是 24×24。 */
    if (cel.index_offset != 0x0f || cel.width != FDPS_TILE_PREVIEW_SIDE || cel.height != FDPS_TILE_PREVIEW_SIDE) {
        SDL_SetError("Invalid installation ICON.CEL dimensions or index position");
        goto done;
    }

    unsigned groups = cel.frames / ICON_FRAMES_PER_GROUP;
    uint8_t slot_by_id[UINT8_MAX + 1];
    SDL_memset(slot_by_id, UINT8_MAX, sizeof(slot_by_id));
    for (unsigned i = 0; i < count; ++i) {
        unsigned icon = units[i].icon_id;
        if (icon >= groups) {
            SDL_SetError("%s %u icon %u is outside ICON.CEL frame range", kind, i, icon);
            goto done;
        }
        if (!index) continue;
        /* sub_23050 按首次使用顺序分配槽，共用同一图标的单位复用槽。 */
        if (slot_by_id[icon] == UINT8_MAX) {
            slot_by_id[icon] = (uint8_t)index->count;
            index->ids[index->count++] = (uint8_t)icon;
        }
        index->actor_slots[i] = slot_by_id[icon];
    }
    ok = !index || !index->count || prepare_icon_previews(file, (size_t)size, palette, index);
done:
    SDL_CloseIO(file);
    return ok;
}

static bool refresh_actor_icons(fdps_resume_state *state, const fdps_disc *disc, const fdps_saved_unit *units) {
    fdps_resume_icons icons = {0};
    if (!prepare_unit_icons(disc, units, state->snapshot.header.actor_count, "Actor", state->palette, &icons)) {
        SDL_free(icons.previews);
        return false;
    }
    SDL_free(state->icons.previews);
    state->icons = icons;
    return true;
}

bool fdps_resume_refresh_actor_icons(fdps_resume_state *state, const fdps_disc *disc) {
    if (state->snapshot.header.actor_count > FDPS_SAVE_ACTOR_CAPACITY) return SDL_SetError("Invalid icon actor count");
    return refresh_actor_icons(state, disc, state->snapshot.actors);
}

bool fdps_resume_replace_actor(fdps_resume_state *state, const fdps_disc *disc, unsigned index, const fdps_saved_unit *actor) {
    const unsigned count = state->snapshot.header.actor_count;
    if (index >= count || count > FDPS_SAVE_ACTOR_CAPACITY) return SDL_SetError("Invalid actor for icon replacement");
    fdps_saved_unit units[FDPS_SAVE_ACTOR_CAPACITY];
    SDL_memcpy(units, state->snapshot.actors, count * sizeof(*units));
    units[index] = *actor;
    if (!refresh_actor_icons(state, disc, units)) return false;
    state->snapshot.actors[index] = *actor;
    return true;
}

static bool read_grid(const fdps_vfs *indexes, SDL_IOStream *field1, const char *name,
                      bool detail, scene_grid *grid) {
    const char *magic = detail ? "DTL\0\1\x0e\0" : "MPL\0\1\x0b\0";
    unsigned data_start = detail ? 16u : 11u;
    unsigned cell_bytes = detail ? 1u : 2u;
    const fdps_vfs_entry *entry = require_entry(indexes, FIELD1_VFS, name, data_start);
    if (!entry) return false;
    uint8_t header[11];
    if (!read_at(field1, entry->offset, header, sizeof(header)) || SDL_memcmp(header, magic, 7) != 0)
        return SDL_SetError("Invalid scene grid header in %s", name);

    unsigned width = read_le16(header + 7), height = read_le16(header + 9);
    if (!width || !height || width > INT16_MAX || height > INT16_MAX ||
        (uint32_t)width * height > (entry->size - data_start) / cell_bytes)
        return SDL_SetError("Invalid scene grid dimensions or length in %s", name);
    *grid = (scene_grid){width, height, (uint64_t)entry->offset + data_start, entry->name};
    return true;
}

/* sub_2E910 @0x2e910 使用 DTL 中的状态索引，替换图块后清除该格的 DTL 字节。 */
static bool resolve_layer_tile(const fdps_tile_attribute *attrs, unsigned tile_limit, const uint8_t *state,
                               const scene_grid *layer, const scene_grid *detail, unsigned x, unsigned y,
                               unsigned *tile, uint8_t *code) {
    if (*tile >= tile_limit)
        return SDL_SetError("Tile %u at (%u,%u) in %s is outside CEL/ATTR range", *tile, x, y, layer->name);
    unsigned flag = attrs[*tile].flags & 0x60u;
    if (detail && (flag == 0x20u || flag == 0x60u)) {
        unsigned index = *code;
        if (index >= FDPS_SAVE_TERRAIN_STATE_BYTES)
            return SDL_SetError("Terrain state index %u at (%u,%u) in %s is out of range", index, x, y, detail->name);
        if (state && state[index]) {
            ++*tile;
            if (*tile >= tile_limit)
                return SDL_SetError("Saved terrain tile %u at (%u,%u) in %s is outside CEL/ATTR range",
                                    *tile, x, y, layer->name);
            *code = 0;
        }
    }
    return true;
}

static bool read_layer_tiles(SDL_IOStream *field1, const scene_grid *layer, const scene_grid *detail,
                             const fdps_tile_attribute *attrs, unsigned tile_limit, const uint8_t *state,
                             uint16_t *resolved, uint8_t *resolved_details) {
    uint8_t tiles[2 * GRID_CHUNK_CELLS], details[GRID_CHUNK_CELLS];
    for (unsigned y = 0; y < layer->height; ++y) {
        for (unsigned x = 0; x < layer->width;) {
            unsigned count = SDL_min(layer->width - x, GRID_CHUNK_CELLS);
            uint64_t first = layer->data_offset + 2u * (y * layer->width + x);
            if (!read_at(field1, first, tiles, 2u * count))
                return SDL_SetError("Cannot read scene grid %s", layer->name);
            uint8_t *codes = details;
            if (detail) {
                size_t offset = (size_t)y * detail->width + x;
                if (resolved_details) {
                    codes = resolved_details + offset;
                } else if (!read_at(field1, detail->data_offset + offset, codes, count)) {
                    return SDL_SetError("Cannot read scene grid %s", detail->name);
                }
            }

            for (unsigned i = 0; i < count; ++i) {
                unsigned tile = read_le16(tiles + 2u * i);
                if (!resolve_layer_tile(attrs, tile_limit, state, layer, detail, x + i, y, &tile, &codes[i]))
                    return false;
                if (resolved) resolved[(size_t)y * layer->width + x + i] = (uint16_t)tile;
            }
            x += count;
        }
    }
    return true;
}

static bool prepare_tile_previews(SDL_IOStream *file, const fdps_vfs_entry *entry, const uint8_t *palette,
                                  unsigned limit, const fdps_resume_layer *layer, fdps_resume_state *out) {
    fdps_cel image;
    uint8_t *encoded = read_preview_cel(file, entry->offset, entry->size, entry->name, &image);
    if (!encoded) return false;
    uint8_t *decoded = SDL_calloc(limit, 1);
    fdps_tile_preview *previews = SDL_calloc(limit, sizeof(*previews));
    bool ok = false;
    if (!decoded || !previews) {
        SDL_OutOfMemory();
        goto done;
    }
    for (size_t i = 0; i < (size_t)layer->width * layer->height; ++i) {
        unsigned tile = layer->tiles[i];
        if (decoded[tile]) continue;
        if (!decode_preview(&image, tile, entry->name, palette, &previews[tile])) goto done;
        decoded[tile] = 1;
    }
    out->base_tiles = previews;
    out->base_tile_count = limit;
    ok = true;
done:
    if (!ok) SDL_free(previews);
    SDL_free(decoded);
    SDL_free(encoded);
    return ok;
}

/* sub_21650 @0x21650 的 0x13 先写状态字节，再对当前 MPL / DTL 执行 sub_2E910。 */
bool fdps_resume_set_terrain_state(fdps_resume_state *scene, const fdps_disc *disc, unsigned index, uint8_t value) {
    const fdps_resume_layer *base = &scene->layers[0];
    const fdps_resume_detail *detail = &scene->detail;
    if (index >= FDPS_SAVE_TERRAIN_STATE_BYTES || !base->tiles || !detail->cells ||
        base->width > detail->width || base->height > detail->height)
        return SDL_SetError("Invalid terrain state index %u or active grids", index);
    const unsigned stage = scene->snapshot.header.stage;
    char name[14], mpl_name[14], dtl_name[14];
    SDL_snprintf(name, sizeof(name), "M%02u0.CEL", stage);
    SDL_snprintf(mpl_name, sizeof(mpl_name), "M%02u0.MPL", stage);
    SDL_snprintf(dtl_name, sizeof(dtl_name), "M%02u.DTL", stage);
    char *path = fdps_disc_hdd_path(disc, archive_names[FIELD1_VFS]);
    SDL_IOStream *file = path ? fd_open_asset(path) : NULL;
    SDL_free(path);
    if (!file) return SDL_SetError("Cannot open installation archive %s", archive_names[FIELD1_VFS]);

    fdps_vfs archive = {0};
    fdps_resume_state next = *scene;
    size_t tile_bytes = (size_t)base->width * base->height * sizeof(*base->tiles);
    size_t detail_bytes = (size_t)detail->width * detail->height;
    next.layers[0].tiles = SDL_malloc(tile_bytes);
    next.detail.cells = SDL_malloc(detail_bytes);
    next.base_tiles = NULL;
    next.base_tile_count = 0;
    bool ok = false;
    if (!next.layers[0].tiles || !next.detail.cells) {
        SDL_OutOfMemory();
        goto done;
    }
    if (fdps_vfs_open(&archive, file) != 0) {
        SDL_SetError("Invalid installation archive %s", archive_names[FIELD1_VFS]);
        goto done;
    }
    const fdps_vfs_entry *frames = fdps_vfs_find(&archive, name);
    fdps_cel_info cel;
    if (!frames || SDL_SeekIO(file, (long)frames->offset, SDL_IO_SEEK_SET) < 0 ||
        fdps_cel_inspect_file(&cel, file, frames->size) != 0) {
        SDL_SetError("Invalid scene CEL index in %s", name);
        goto done;
    }
    unsigned limit = SDL_min(SDL_min((unsigned)cel.frames, base->attribute_count), (unsigned)INT16_MAX + 1u);
    const scene_grid layer_grid = {base->width, base->height, 0, mpl_name};
    const scene_grid detail_grid = {detail->width, detail->height, 0, dtl_name};
    SDL_memcpy(next.detail.cells, detail->cells, detail_bytes);
    next.snapshot.terrain_state[index] = value;
    for (unsigned y = 0; y < base->height; ++y) {
        for (unsigned x = 0; x < base->width; ++x) {
            size_t tile_offset = (size_t)y * base->width + x;
            unsigned tile = base->tiles[tile_offset];
            uint8_t *code = &next.detail.cells[(size_t)y * detail->width + x];
            if (!resolve_layer_tile(base->attributes, limit, next.snapshot.terrain_state,
                                    &layer_grid, &detail_grid, x, y, &tile, code)) goto done;
            next.layers[0].tiles[tile_offset] = (uint16_t)tile;
        }
    }
    ok = !scene->base_tiles ||
         prepare_tile_previews(file, frames, scene->palette, limit, &next.layers[0], &next);
done:
    fdps_vfs_close(&archive);
    SDL_CloseIO(file);
    if (!ok) {
        SDL_free(next.layers[0].tiles);
        SDL_free(next.detail.cells);
        return false;
    }
    SDL_free(scene->layers[0].tiles);
    SDL_free(scene->detail.cells);
    SDL_free(scene->base_tiles);
    *scene = next;
    return true;
}

static bool prepare_layer(const fdps_vfs *indexes, SDL_IOStream *const *files, unsigned stage, unsigned group,
                          const scene_grid *detail, const uint8_t *state, const uint8_t *palette,
                          fdps_resume_state *out) {
    SDL_IOStream *field1 = files[FIELD1_VFS], *field2 = files[FIELD2_VFS];
    char name[14];
    scene_grid layer;
    SDL_snprintf(name, sizeof(name), "M%02u%u.MPL", stage, group);
    if (!read_grid(indexes, field1, name, false, &layer)) return false;
    if (detail && (layer.width > detail->width || layer.height > detail->height))
        return SDL_SetError("Scene detail grid does not cover %s", name);

    SDL_snprintf(name, sizeof(name), "M%02u%u.CEL", stage, group);
    const fdps_vfs_entry *frames = require_entry(indexes, FIELD1_VFS, name, 1);
    if (!frames) return false;
    fdps_cel_info cel;
    if (SDL_SeekIO(field1, (long)frames->offset, SDL_IO_SEEK_SET) < 0 || fdps_cel_inspect_file(&cel, field1, frames->size) != 0)
        return SDL_SetError("Invalid scene CEL index in %s", name);

    SDL_snprintf(name, sizeof(name), "ATTR%02u%u.DAT", stage, group);
    const fdps_vfs_entry *table = require_entry(indexes, FIELD2_VFS, name, ATTR_HEADER_BYTES);
    if (!table) return false;
    uint8_t header[ATTR_HEADER_BYTES];
    if (!read_at(field2, table->offset, header, sizeof(header)) || SDL_memcmp(header, "ATR\0\1\x0d\0", 7) != 0)
        return SDL_SetError("Invalid scene ATTR header in %s", name);
    unsigned records = read_le16(header + 7);
    if (!records || records > (table->size - ATTR_HEADER_BYTES) / ATTR_RECORD_BYTES)
        return SDL_SetError("Invalid scene ATTR length in %s", name);

    size_t bytes = (size_t)records * ATTR_RECORD_BYTES;
    fdps_tile_attribute *attrs = SDL_malloc(bytes);
    if (!attrs) return SDL_SetError("Cannot allocate scene attributes for %s", name);
    unsigned limit = SDL_min((unsigned)cel.frames, records);
    /* 第 0 组在属性查找前对原图块编号做符号扩展。 */
    if (detail) limit = SDL_min(limit, (unsigned)INT16_MAX + 1u);
    bool ok = false;
    uint16_t *tiles = NULL;
    if (!read_at(field2, (uint64_t)table->offset + ATTR_HEADER_BYTES, attrs, bytes)) {
        SDL_SetError("Cannot read scene attributes in %s", name);
        goto done;
    }
    if (out) {
        tiles = SDL_malloc((size_t)layer.width * layer.height * sizeof(*tiles));
        if (!tiles) {
            SDL_SetError("Cannot allocate scene grid %s", layer.name);
            goto done;
        }
    }
    uint8_t *resolved_details = out && detail ? out->detail.cells : NULL;
    ok = read_layer_tiles(field1, &layer, detail, attrs, limit, state, tiles, resolved_details);
    if (ok && out) {
        fdps_resume_layer prepared = {.width = layer.width, .height = layer.height,
            .tiles = tiles, .attribute_count = records, .attributes = attrs};
        if (group == 0 && cel.width <= FDPS_TILE_PREVIEW_SIDE && cel.height <= FDPS_TILE_PREVIEW_SIDE &&
            !prepare_tile_previews(field1, frames, palette, limit, &prepared, out)) {
            ok = false;
            goto done;
        }
        out->layers[group] = prepared;
        ++out->layer_count;
        return true;
    }
done:
    SDL_free(tiles);
    SDL_free(attrs);
    return ok;
}

static bool prepare_scene(const fdps_disc *disc, unsigned stage, const uint8_t *terrain_state,
                          uint8_t palette[FD2_PALETTE_SIZE], fdps_resume_state *out) {
    fdps_vfs indexes[ARCHIVE_COUNT] = {0};
    SDL_IOStream *files[ARCHIVE_COUNT] = {0};
    bool ok = false;
    for (unsigned i = 0; i < ARCHIVE_COUNT; ++i) {
        char *path = fdps_disc_hdd_path(disc, archive_names[i]);
        files[i] = path ? fd_open_asset(path) : NULL;
        SDL_free(path);
        if (!files[i] || fdps_vfs_open(&indexes[i], files[i]) != 0) {
            SDL_SetError("Cannot open installation archive %s", archive_names[i]);
            goto done;
        }
    }

    char name[14];
    SDL_IOStream *field = files[FIELD_VFS];
    SDL_snprintf(name, sizeof(name), "MAP%02u.DAT", stage);
    const fdps_vfs_entry *map = require_entry(indexes, FIELD_VFS, name, 3);
    if (!map) goto done;
    fdps_map_info metadata;
    if (SDL_SeekIO(field, (long)map->offset, SDL_IO_SEEK_SET) < 0 || fdps_map_inspect_file(&metadata, field, map->size) != 0) {
        SDL_SetError("Invalid scene MAP template extent in %s", name);
        goto done;
    }
    /* 手工槽随关卡入口从安装 COD 取得坐标，活动快照自带单位坐标。 */
    if (!terrain_state) {
        SDL_snprintf(name, sizeof(name), "MAP%02u.COD", stage);
        const fdps_vfs_entry *entry = require_entry(indexes, FIELD_VFS, name, 9);
        if (!entry) goto done;
        fdps_cod cod;
        if (SDL_SeekIO(field, (long)entry->offset, SDL_IO_SEEK_SET) < 0 || fdps_cod_open(&cod, field, entry->size) != 0) {
            SDL_SetError("Invalid scene COD records in %s", name);
            goto done;
        }
        unsigned required = metadata.templates + metadata.deployment_slots;
        if (cod.count < required) {
            SDL_SetError("%s has %u positions, needs %u", name, cod.count, required);
            goto done;
        }
    }
    size_t glyph_slots = fdps_text_font_slots(&indexes[FIELD_VFS]);
    if (!glyph_slots) goto done;
    SDL_snprintf(name, sizeof(name), "FDETXT%02u.TXT", stage + 1u);
    const char *const text_names[] = {"FDETXT00.TXT", name};
    for (size_t i = 0; i < SDL_arraysize(text_names); ++i) {
        const fdps_vfs_entry *text = require_entry(indexes, FIELD_VFS, text_names[i], 4);
        if (!text || !fdps_text_inspect(NULL, field, text, glyph_slots)) goto done;
    }
    scene_grid detail;
    SDL_snprintf(name, sizeof(name), "M%02u.DTL", stage);
    if (!read_grid(indexes, files[FIELD1_VFS], name, true, &detail)) goto done;
    if (!read_palette(indexes, files[MISC_VFS], palette)) goto done;
    if (out && !read_movement_costs(&indexes[MISC_VFS], files[MISC_VFS], out)) goto done;
    if (out) out->has_item_table = item_table(&indexes[MISC_VFS], false) != NULL;

    SDL_snprintf(name, sizeof(name), "DSC%02u.DAT", stage);
    uint8_t header[4];
    const fdps_vfs_entry *descriptor = require_entry(indexes, FIELD2_VFS, name, sizeof(header));
    if (!descriptor) goto done;
    if (!read_at(files[FIELD2_VFS], descriptor->offset, header, sizeof(header))) {
        SDL_SetError("Cannot read scene descriptor %s", name);
        goto done;
    }
    uint32_t groups = (uint32_t)header[0] | ((uint32_t)header[1] << 8) |
                      ((uint32_t)header[2] << 16) | ((uint32_t)header[3] << 24);
    /* 分组数组各占 24 字节，DSC 每组读八个 32 位值。 */
    if (!groups || groups > FDPS_RESUME_LAYER_CAPACITY || groups > (descriptor->size - sizeof(header)) / DSC_GROUP_BYTES) {
        SDL_SetError("Invalid group count or length in scene descriptor %s", name);
        goto done;
    }
    if (out) {
        size_t size = (size_t)detail.width * detail.height;
        out->detail = (fdps_resume_detail){detail.width, detail.height, SDL_malloc(size)};
        if (!out->detail.cells) {
            SDL_SetError("Cannot allocate scene grid %s", detail.name);
            goto done;
        }
        if (!read_at(files[FIELD1_VFS], detail.data_offset, out->detail.cells, size)) {
            SDL_SetError("Cannot read scene grid %s", detail.name);
            goto done;
        }
    }
    for (unsigned i = 0; i < groups; ++i)
        if (!prepare_layer(indexes, files, stage, i, i == 0 ? &detail : NULL, terrain_state, palette, out)) goto done;
    ok = true;
done:
    for (unsigned i = 0; i < ARCHIVE_COUNT; ++i) {
        fdps_vfs_close(&indexes[i]);
        if (files[i]) SDL_CloseIO(files[i]);
    }
    return ok;
}

bool fdps_resume_load_icon_map(const fdps_disc *disc, unsigned stage, const uint8_t *terrain_state,
                              fdps_resume_state *state) {
    if (!disc || !state || stage > 99) return SDL_SetError("Invalid ICONANI map number %u", stage);
    fdps_resume_state next = {0};
    if (!prepare_scene(disc, stage, terrain_state, next.palette, &next)) {
        fdps_resume_close(&next);
        return false;
    }
    next.snapshot.header.stage = (uint8_t)stage;
    fdps_resume_close(state);
    *state = next;
    return true;
}

int fdps_stage_disc(unsigned stage) {
    return stage < CD2_FIRST_STAGE ? 1 : 2;
}

static fdps_disc_result mount_stage_disc(fdps_disc *disc, unsigned stage, const char *directory,
                                         int (*release)(void *), void *userdata) {
    int number = fdps_stage_disc(stage);
    fdps_disc_result result = fdps_disc_mount_from(disc, number, directory, release, userdata);
    switch (result) {
    case FDPS_DISC_OK: break;
    case FDPS_DISC_WRONG_DISC: SDL_SetError("CD%d PACK.VFS disc number does not match", number); break;
    case FDPS_DISC_BAD_PACK: SDL_SetError("CD%d PACK.VFS archive or PASS.DAT is invalid", number); break;
    case FDPS_DISC_UNAVAILABLE: SDL_SetError("Cannot open CD%d PACK.VFS", number); break;
    case FDPS_DISC_BUSY: SDL_SetError("Cannot release current disc for CD%d", number); break;
    default: SDL_SetError("Invalid CD%d configuration", number); break;
    }
    return result;
}

static bool prepare_active(const fdps_disc *disc, const fdps_active_snapshot *snapshot, fdps_resume_state *scene) {
    unsigned stage = snapshot->header.stage;
    if (stage >= FDPS_CAMPAIGN_STAGE_COUNT) return SDL_SetError("Unsupported active snapshot stage %u", stage);
    if (fdps_map_inspect(NULL, snapshot->stage_metadata, sizeof(snapshot->stage_metadata)) != 0)
        return SDL_SetError("Invalid saved MAP template extent");
    uint8_t scratch[FD2_PALETTE_SIZE];
    uint8_t *palette = scene ? scene->palette : scratch;
    return prepare_scene(disc, stage, snapshot->terrain_state, palette, scene) &&
           prepare_unit_icons(disc, snapshot->actors, snapshot->header.actor_count, "Actor", palette,
                              scene ? &scene->icons : NULL);
}

bool fdps_resume_prepare(fdps_disc *disc, const char *path, fdps_active_snapshot *prepared,
                         int (*release)(void *), void *userdata) {
    if (!disc || !path || !prepared) return SDL_SetError("Invalid resume input");
    fdps_active_snapshot candidate;
    if (!fdps_save_load_active(path, &candidate) || !prepare_active(disc, &candidate, NULL) ||
        mount_stage_disc(disc, candidate.header.stage, NULL, release, userdata) != FDPS_DISC_OK) return false;
    *prepared = candidate;
    return true;
}

const fdps_tile_attribute *fdps_resume_attribute_at(const fdps_resume_layer *layer, unsigned x, unsigned y) {
    if (x >= layer->width || y >= layer->height) return NULL;
    unsigned tile = layer->tiles[(size_t)y * layer->width + x];
    return tile < layer->attribute_count ? &layer->attributes[tile] : NULL;
}

/* 早期移植版可能将光标存入 DTL 余区。进入战场时将光标移回底图。 */
fdps_saved_cell fdps_resume_field_cursor(const fdps_resume_state *state) {
    const fdps_resume_layer *base = &state->layers[0];
    const fdps_saved_cell saved = state->snapshot.header.cursor;
    return (fdps_saved_cell){(uint8_t)SDL_min(saved.x, base->width - 1u),
                             (uint8_t)SDL_min(saved.y, base->height - 1u)};
}

/* sub_2DCF0 @0x2dcf0 和 sub_19F80 @0x19f80 共用两张地形修正表。
 * 最终关确实读取类别 6，原 EXE 此时分别读取 0x60058 和 0x60070。 */
bool fdps_resume_terrain_modifiers(const fdps_resume_state *state, fdps_saved_cell cell,
                                   int32_t *attack, int32_t *defense) {
    const fdps_tile_attribute *attr = fdps_resume_attribute_at(&state->layers[0], cell.x, cell.y);
    if (!attr) return SDL_SetError("Invalid terrain cell for attack calculation");
    const unsigned terrain = attr->bytes_1_3[1];
    if (terrain >= SDL_arraysize(k_fdps_terrain_modifiers))
        return SDL_SetError("Invalid terrain class %u for attack calculation", terrain);
    *attack = k_fdps_terrain_modifiers[terrain].attack_percent;
    *defense = k_fdps_terrain_modifiers[terrain].defense_percent;
    return true;
}

const fdps_tile_preview *fdps_resume_tile_at(const fdps_resume_state *state, unsigned x, unsigned y) {
    const fdps_resume_layer *base = &state->layers[0];
    if (!state->base_tiles || x >= base->width || y >= base->height) return NULL;
    unsigned tile = base->tiles[(size_t)y * base->width + x];
    return tile < state->base_tile_count ? &state->base_tiles[tile] : NULL;
}

const fdps_tile_preview *fdps_resume_icon_at(const fdps_resume_state *state, unsigned actor) {
    if (!state->icons.previews || actor >= state->snapshot.header.actor_count) return NULL;
    return &state->icons.previews[state->icons.actor_slots[actor]];
}

/* sub_14EA0 @0x14ea0 查找指定格的在场单位。 */
const fdps_saved_unit *fdps_resume_actor_at(const fdps_resume_state *state, unsigned x, unsigned y) {
    if (!state->detail.cells || x >= state->detail.width || y >= state->detail.height) return NULL;
    for (unsigned i = 0; i < state->snapshot.header.actor_count; ++i) {
        const fdps_saved_unit *actor = &state->snapshot.actors[i];
        if (actor->cell.x == x && actor->cell.y == y && !(actor->flags & FDPS_SAVED_UNIT_ABSENT))
            return actor;
    }
    return NULL;
}

/* sub_13670 @0x13670 每格取第一条在场记录。阵营参数非零取敌军，为零取友军和玩家。 */
unsigned fdps_resume_ray_targets(const fdps_resume_state *state, fdps_saved_cell origin, fdps_saved_cell adjacent,
                                 unsigned distance, bool enemies, uint8_t targets[FDPS_SAVE_ACTOR_CAPACITY]) {
    int x = origin.x, y = origin.y;
    const int dx = adjacent.x - x, dy = adjacent.y - y;
    if (SDL_abs(dx) + SDL_abs(dy) != 1) return 0;
    unsigned count = 0;
    for (unsigned i = 0; i < distance; ++i) {
        x += dx;
        y += dy;
        if (x < 0 || y < 0 || x >= state->detail.width || y >= state->detail.height) break;
        const fdps_saved_unit *unit = fdps_resume_actor_at(state, (unsigned)x, (unsigned)y);
        if (unit && (unit->side == 0) == enemies) targets[count++] = (uint8_t)(unit - state->snapshot.actors);
    }
    return count;
}

void fdps_resume_close(fdps_resume_state *state) {
    if (!state) return;
    for (unsigned i = 0; i < state->layer_count; ++i) {
        SDL_free(state->layers[i].tiles);
        SDL_free(state->layers[i].attributes);
    }
    SDL_free(state->detail.cells);
    SDL_free(state->base_tiles);
    SDL_free(state->icons.previews);
    *state = (fdps_resume_state){0};
}

fdps_resume_pending *fdps_resume_begin(fdps_disc *disc, const char *path, int *target_disc) {
    if (!disc || !path) {
        SDL_SetError("Invalid resume input");
        return NULL;
    }
    fdps_active_snapshot snapshot;
    if (!fdps_save_load_active(path, &snapshot)) return NULL;
    return fdps_resume_begin_active(disc, &snapshot, target_disc);
}

fdps_resume_pending *fdps_resume_begin_active(fdps_disc *disc, const fdps_active_snapshot *snapshot, int *target_disc) {
    if (!disc || !snapshot) {
        SDL_SetError("Invalid resume input");
        return NULL;
    }
    if (!fdps_save_validate_active(snapshot)) return NULL;
    fdps_resume_pending *candidate = SDL_calloc(1, sizeof(*candidate));
    if (!candidate) {
        SDL_OutOfMemory();
        return NULL;
    }
    fdps_resume_state *scene = &candidate->data.scene;
    scene->snapshot = *snapshot;
    if (!prepare_active(disc, &scene->snapshot, scene)) {
        fdps_resume_cancel(&candidate);
        return NULL;
    }
    candidate->disc = disc;
    if (target_disc) *target_disc = fdps_stage_disc(scene->snapshot.header.stage);
    return candidate;
}

bool fdps_resume_select_directory(fdps_resume_pending *pending, const char *directory) {
    if (!pending || !directory || !*directory) return SDL_SetError("Invalid disc directory");
    char *selected = SDL_strdup(directory);
    if (!selected) return SDL_OutOfMemory();
    SDL_free(pending->directory);
    pending->directory = selected;
    return true;
}

const char *fdps_resume_selected_directory(const fdps_resume_pending *pending) {
    return pending ? pending->directory : NULL;
}

const fdps_resume_state *fdps_resume_pending_scene(const fdps_resume_pending *pending) {
    return pending && !pending->manual ? &pending->data.scene : NULL;
}

const fdps_saved_active_header *fdps_resume_pending_active_header(const fdps_resume_pending *pending) {
    const fdps_resume_state *scene = fdps_resume_pending_scene(pending);
    return scene ? &scene->snapshot.header : NULL;
}

fdps_disc_result fdps_resume_commit(fdps_resume_pending **pending, fdps_resume_state *state,
                                   int (*release)(void *), void *userdata) {
    if (!pending || !*pending || (*pending)->manual || !state) {
        SDL_SetError("Invalid resume input");
        return FDPS_DISC_INVALID;
    }
    fdps_resume_pending *candidate = *pending;
    fdps_disc_result result = mount_stage_disc(candidate->disc, candidate->data.scene.snapshot.header.stage,
                                                candidate->directory, release, userdata);
    if (result != FDPS_DISC_OK) return result;
    fdps_resume_close(state);
    *state = candidate->data.scene;
    SDL_free(candidate->directory);
    SDL_free(candidate);
    *pending = NULL;
    return FDPS_DISC_OK;
}

void fdps_resume_cancel(fdps_resume_pending **pending) {
    if (!pending || !*pending) return;
    if (!(*pending)->manual) fdps_resume_close(&(*pending)->data.scene);
    SDL_free((*pending)->directory);
    SDL_free(*pending);
    *pending = NULL;
}

bool fdps_resume_load(fdps_disc *disc, const char *path, fdps_resume_state *state,
                      int (*release)(void *), void *userdata) {
    if (!state) return SDL_SetError("Invalid resume input");
    fdps_resume_pending *pending = fdps_resume_begin(disc, path, NULL);
    if (!pending) return false;
    bool ok = fdps_resume_commit(&pending, state, release, userdata) == FDPS_DISC_OK;
    fdps_resume_cancel(&pending);
    return ok;
}

fdps_resume_pending *fdps_resume_begin_manual(fdps_disc *disc, const char *path, unsigned slot, int *target_disc) {
    if (!disc || !path) {
        SDL_SetError("Invalid manual slot preparation input");
        return NULL;
    }
    fdps_manual_slot saved;
    if (!fdps_save_load_manual(path, slot, &saved)) return NULL;
    unsigned stage = saved.header.stage;
    if (stage >= FDPS_CAMPAIGN_STAGE_COUNT) {
        SDL_SetError("Unsupported manual slot stage %u", stage);
        return NULL;
    }
    uint8_t palette[FD2_PALETTE_SIZE];
    if (!prepare_scene(disc, stage, NULL, palette, NULL) ||
        !prepare_unit_icons(disc, saved.roster, saved.header.roster_count, "Roster member", palette, NULL)) return NULL;

    fdps_resume_pending *candidate = SDL_malloc(sizeof(*candidate));
    if (!candidate) {
        SDL_OutOfMemory();
        return NULL;
    }
    candidate->disc = disc;
    candidate->directory = NULL;
    candidate->manual = true;
    candidate->data.slot = saved;
    if (target_disc) *target_disc = fdps_stage_disc(stage);
    return candidate;
}

fdps_disc_result fdps_resume_commit_manual(fdps_resume_pending **pending, fdps_manual_slot *prepared,
                                          int (*release)(void *), void *userdata) {
    if (!pending || !*pending || !(*pending)->manual || !prepared) {
        SDL_SetError("Invalid manual slot preparation input");
        return FDPS_DISC_INVALID;
    }
    fdps_resume_pending *candidate = *pending;
    fdps_disc_result result = mount_stage_disc(candidate->disc, candidate->data.slot.header.stage,
                                                candidate->directory, release, userdata);
    if (result != FDPS_DISC_OK) return result;
    *prepared = candidate->data.slot;
    fdps_resume_cancel(pending);
    return FDPS_DISC_OK;
}

bool fdps_resume_prepare_manual(fdps_disc *disc, const char *path, unsigned slot, fdps_manual_slot *prepared,
                                int (*release)(void *), void *userdata) {
    if (!prepared) return SDL_SetError("Invalid manual slot preparation input");
    fdps_resume_pending *pending = fdps_resume_begin_manual(disc, path, slot, NULL);
    if (!pending) return false;
    bool ok = fdps_resume_commit_manual(&pending, prepared, release, userdata) == FDPS_DISC_OK;
    fdps_resume_cancel(&pending);
    return ok;
}
