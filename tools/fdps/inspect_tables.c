/* FDPS.EXE 的 sub_18930（LE VA 0x18930）载入九张表。
 * 记录宽度来自各表的索引函数，条数在安装版和两盘的归档中核对。
 * sub_31540（0x31540）读取 SHOP，sub_31700（0x31700）逐槽跳过 0xff，
 * sub_32A70（0x32a70）以保留的编号调用 ITEM 索引函数 sub_18B40（0x18b40）。
 * sub_1DD30（0x1dd30）读取成长表的习得表索引和习得记录中的法术号。
 * sub_23BC0（0x23bc0）写入初始职业和物品，sub_25FE0（0x25fe0）按职业查装备类别。
 * sub_34C10（0x34c10）读转职槽的目标角色和职业，sub_345A0（0x345a0）查询目标成长表。
 * sub_232B0（0x232b0）复制敌方职业号，sub_119E0（0x119e0）按职业号加一查地形表。
 * sub_232B0 读取 MAP 模板的基础角色、物品和法术位图，sub_27840（0x27840）枚举法术号。 */
#include "common/fs/asset_io.h"
#include "fdps/map.h"
#include "fdps/vfs.h"
#include "common/fs/host_files.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <inttypes.h>
#include <limits.h>

typedef struct {
    const char *name;
    unsigned records, stride;
} table_layout;

typedef enum {
    ENEMY_TABLE, FRIEND_TABLE, GROWTH_TABLE, LEARNING_TABLE, ITEM_TABLE, MAGIC_TABLE,
    EQUIPMENT_TABLE, TERRAIN_TABLE, PROMOTION_TABLE
} table_id;

typedef enum { TABLE_LAYOUTS, SHOP_REFERENCES, TABLE_REFERENCES, TEMPLATE_REFERENCES } inspect_mode;

enum { SHOP_GROUPS = 3, SHOP_SLOTS = 12, SPELL_BYTES = 5 };

static const table_layout layouts[] = {
    [ENEMY_TABLE] = {"ENEMYDAT.DAT", 91, 10},
    [FRIEND_TABLE] = {"FRIAPRDA.DAT", 60, 24},
    [GROWTH_TABLE] = {"FRILEVUP.DAT", 60, 11},
    [LEARNING_TABLE] = {"GETMGTAB.DAT", 60, 12},
    [ITEM_TABLE] = {"ITEM.DAT", 251, 23},
    [MAGIC_TABLE] = {"MAGICDAT.DAT", 8 * SPELL_BYTES, 7},
    [EQUIPMENT_TABLE] = {"PROEQU.DAT", 36, 6},
    [TERRAIN_TABLE] = {"PROMAP.DAT", 41, 10},
    [PROMOTION_TABLE] = {"RANKUP.DAT", 9, 12},
};

static const fdps_vfs_entry *require_table(const fdps_vfs *archive, const table_layout *layout) {
    const fdps_vfs_entry *entry = fdps_vfs_find(archive, layout->name);
    if (!entry) {
        SDL_SetError("Missing external table %s", layout->name);
        return NULL;
    }
    if (entry->size % layout->stride) {
        SDL_SetError("%s has a partial %u-byte record", layout->name, layout->stride);
        return NULL;
    }
    uint32_t records = entry->size / layout->stride;
    if (records != layout->records) {
        SDL_SetError("%s has %" PRIu32 " records, expected %u", layout->name, records, layout->records);
        return NULL;
    }
    return entry;
}

static bool checksum(SDL_IOStream *file, const fdps_vfs_entry *entry, uint32_t *out) {
    if (entry->offset > (uint32_t)LONG_MAX || SDL_SeekIO(file, (long)entry->offset, SDL_IO_SEEK_SET) < 0)
        return SDL_SetError("Cannot seek to %s", entry->name);
    uint8_t buffer[1024];
    uint32_t crc = 0;
    for (size_t remaining = entry->size; remaining;) {
        size_t bytes = SDL_min(remaining, sizeof(buffer));
        if (SDL_ReadIO(file, buffer, bytes) != bytes) return SDL_SetError("Cannot read %s", entry->name);
        crc = SDL_crc32(crc, buffer, bytes);
        remaining -= bytes;
    }
    *out = crc;
    return true;
}

static bool inspect_tables(SDL_IOStream *file, const fdps_vfs *archive) {
    uint32_t digests[SDL_arraysize(layouts)];
    for (size_t i = 0; i < SDL_arraysize(layouts); ++i) {
        const fdps_vfs_entry *entry = require_table(archive, &layouts[i]);
        if (!entry || !checksum(file, entry, &digests[i])) return false;
    }
    for (size_t i = 0; i < SDL_arraysize(layouts); ++i) {
        const table_layout *layout = &layouts[i];
        printf("%s records=%u stride=%u crc32=%08" PRIx32 "\n",
               layout->name, layout->records, layout->stride, digests[i]);
    }
    return true;
}

static bool read_table(SDL_IOStream *file, const fdps_vfs *archive, table_id id, void *data, size_t size) {
    const fdps_vfs_entry *entry = require_table(archive, &layouts[id]);
    if (!entry) return false;
    if (size != entry->size || entry->offset > (uint32_t)LONG_MAX ||
        SDL_SeekIO(file, (long)entry->offset, SDL_IO_SEEK_SET) < 0 || SDL_ReadIO(file, data, size) != size)
        return SDL_SetError("Cannot read %s", entry->name);
    return true;
}

static bool inspect_table_references(SDL_IOStream *file, const fdps_vfs *tables) {
    uint8_t enemies[91][10], friends[60][24], growth[60][11], learning[60][12], promotions[9][4][3];
    size_t enemy_rows = fdps_vfs_find(tables, layouts[ENEMY_TABLE].name) ? SDL_arraysize(enemies) : 0;
    size_t promotion_rows = fdps_vfs_find(tables, layouts[PROMOTION_TABLE].name) ? SDL_arraysize(promotions) : 0;
    if (!read_table(file, tables, FRIEND_TABLE, friends, sizeof(friends)) ||
        !read_table(file, tables, GROWTH_TABLE, growth, sizeof(growth)) ||
        !read_table(file, tables, LEARNING_TABLE, learning, sizeof(learning)) ||
        !require_table(tables, &layouts[EQUIPMENT_TABLE]) || !require_table(tables, &layouts[ITEM_TABLE]) ||
        !require_table(tables, &layouts[MAGIC_TABLE])) return false;
    if (enemy_rows && (!read_table(file, tables, ENEMY_TABLE, enemies, sizeof(enemies)) ||
                      !require_table(tables, &layouts[TERRAIN_TABLE]))) return false;
    if (promotion_rows && !read_table(file, tables, PROMOTION_TABLE, promotions, sizeof(promotions))) return false;

    for (unsigned row = 0; row < enemy_rows; ++row) {
        unsigned job = enemies[row][1];
        unsigned terrain_row = job + 1;
        if (terrain_row >= layouts[TERRAIN_TABLE].records)
            return SDL_SetError("ENEMYDAT.DAT record %u class %u needs PROMAP.DAT record %u outside range", row, job, terrain_row);
    }

    unsigned item_refs = 0, learning_refs = 0, magic_refs = 0;
    for (unsigned row = 0; row < SDL_arraysize(friends); ++row) {
        unsigned job = friends[row][1];
        if (job >= layouts[EQUIPMENT_TABLE].records)
            return SDL_SetError("FRIAPRDA.DAT record %u class %u is outside PROEQU.DAT", row, job);
        for (unsigned offset = 0x0c; offset <= 0x11; ++offset) {
            unsigned item = friends[row][offset];
            /* 前两个槽直接装备，只有后四个随身槽检查空值。 */
            if (offset >= 0x0e && item == UINT8_MAX) continue;
            if (item >= layouts[ITEM_TABLE].records)
                return SDL_SetError("FRIAPRDA.DAT record %u byte 0x%02x item %u is outside ITEM.DAT", row, offset, item);
            ++item_refs;
        }
    }
    for (unsigned row = 0; row < SDL_arraysize(growth); ++row) {
        unsigned index = growth[row][0x0a];
        if (index == UINT8_MAX) continue;
        if (index >= SDL_arraysize(learning))
            return SDL_SetError("FRILEVUP.DAT record %u learning index %u is outside GETMGTAB.DAT", row, index);
        ++learning_refs;
    }
    for (unsigned row = 0; row < SDL_arraysize(learning); ++row) {
        for (unsigned slot = 0; slot < 6; ++slot) {
            /* 参照空槽的等级为 0xff，正常升级时不会匹配。 */
            if (learning[row][2 * slot] == UINT8_MAX) continue;
            unsigned magic = learning[row][2 * slot + 1];
            if (magic >= layouts[MAGIC_TABLE].records)
                return SDL_SetError("GETMGTAB.DAT record %u slot %u spell %u is outside MAGICDAT.DAT", row, slot, magic);
            ++magic_refs;
        }
    }
    for (unsigned row = 0; row < promotion_rows; ++row) {
        for (unsigned slot = 0; slot < SDL_arraysize(promotions[row]); ++slot) {
            unsigned character = promotions[row][slot][0];
            unsigned job = promotions[row][slot][1];
            if (character >= SDL_arraysize(growth))
                return SDL_SetError("RANKUP.DAT record %u slot %u character %u is outside FRILEVUP.DAT", row, slot, character);
            if (job >= layouts[EQUIPMENT_TABLE].records)
                return SDL_SetError("RANKUP.DAT record %u slot %u class %u is outside PROEQU.DAT", row, slot, job);
        }
    }
    if (enemy_rows) printf("ENEMYDAT.DAT terrain_refs=%zu\n", enemy_rows);
    printf("FRIAPRDA.DAT class_refs=%zu item_refs=%u\n", SDL_arraysize(friends), item_refs);
    printf("FRILEVUP.DAT learning_refs=%u\n", learning_refs);
    printf("GETMGTAB.DAT spell_refs=%u\n", magic_refs);
    if (promotion_rows) printf("RANKUP.DAT slots=%zu\n", promotion_rows * SDL_arraysize(promotions[0]));
    return true;
}

static bool inspect_shops(SDL_IOStream *file, const fdps_vfs *field, unsigned item_count) {
    unsigned counts[FDPS_CAMPAIGN_STAGE_COUNT][SHOP_GROUPS] = {0};
    uint32_t digests[FDPS_CAMPAIGN_STAGE_COUNT];
    for (unsigned stage = 0; stage < FDPS_CAMPAIGN_STAGE_COUNT; ++stage) {
        char name[14];
        SDL_snprintf(name, sizeof(name), "SHOP%02u.DAT", stage);
        const fdps_vfs_entry *entry = fdps_vfs_find(field, name);
        uint8_t slots[SHOP_GROUPS * SHOP_SLOTS];
        if (!entry || entry->size != sizeof(slots))
            return SDL_SetError("Missing or invalid %s (expected %zu bytes)", name, sizeof(slots));
        if (entry->offset > (uint32_t)LONG_MAX || SDL_SeekIO(file, (long)entry->offset, SDL_IO_SEEK_SET) < 0 ||
            SDL_ReadIO(file, slots, sizeof(slots)) != sizeof(slots))
            return SDL_SetError("Cannot read %s", name);
        for (unsigned i = 0; i < SDL_arraysize(slots); ++i) {
            unsigned item = slots[i];
            if (item == UINT8_MAX) continue;
            unsigned group = i / SHOP_SLOTS;
            if (item >= item_count)
                return SDL_SetError("%s group %u slot %u item %u is outside ITEM.DAT", name, group, i % SHOP_SLOTS, item);
            ++counts[stage][group];
        }
        digests[stage] = SDL_crc32(0, slots, sizeof(slots));
    }
    for (unsigned stage = 0; stage < FDPS_CAMPAIGN_STAGE_COUNT; ++stage)
        printf("SHOP%02u.DAT groups=%u,%u,%u crc32=%08" PRIx32 "\n",
               stage, counts[stage][0], counts[stage][1], counts[stage][2], digests[stage]);
    return true;
}

static bool inspect_templates(SDL_IOStream *file, const fdps_vfs *field) {
    struct template_counts { unsigned friends, enemies, items, spells; } counts[FDPS_CAMPAIGN_STAGE_COUNT] = {0};
    const unsigned friend_count = layouts[FRIEND_TABLE].records;
    const unsigned enemy_count = layouts[ENEMY_TABLE].records;
    for (unsigned stage = 0; stage < FDPS_CAMPAIGN_STAGE_COUNT; ++stage) {
        char name[14];
        SDL_snprintf(name, sizeof(name), "MAP%02u.DAT", stage);
        const fdps_vfs_entry *entry = fdps_vfs_find(field, name);
        fdps_map_info info;
        if (!entry || (uint64_t)entry->offset + FDPS_MAP_PREFIX_BYTES > (uint64_t)LONG_MAX ||
            SDL_SeekIO(file, (long)entry->offset, SDL_IO_SEEK_SET) < 0 ||
            fdps_map_inspect_file(&info, file, entry->size) != 0 ||
            SDL_SeekIO(file, (long)entry->offset + FDPS_MAP_PREFIX_BYTES, SDL_IO_SEEK_SET) < 0)
            return SDL_SetError("Missing or invalid %s template extent", name);

        struct template_counts *count = &counts[stage];
        for (unsigned row = 0; row < info.templates; ++row) {
            uint8_t record[FDPS_MAP_TEMPLATE_BYTES];
            if (SDL_ReadIO(file, record, sizeof(record)) != sizeof(record))
                return SDL_SetError("Cannot read %s template %u", name, row);
            unsigned unit = record[1];
            if (unit < friend_count) {
                ++count->friends;
            } else {
                unsigned enemy = unit - friend_count;
                if (enemy >= enemy_count)
                    return SDL_SetError("%s template %u unit %u needs ENEMYDAT.DAT record %u outside range",
                                        name, row, unit, enemy);
                ++count->enemies;
            }

            /* 0x05 为 0xff 时，0x06 是唯一装备。随身物品也允许空槽。 */
            unsigned first_item = record[5] == UINT8_MAX ? 6 : 5;
            for (unsigned offset = first_item; offset <= 12; ++offset) {
                unsigned item = record[offset];
                if (offset >= 7 && item == UINT8_MAX) continue;
                if (item >= layouts[ITEM_TABLE].records)
                    return SDL_SetError("%s template %u byte 0x%02x item %u is outside ITEM.DAT", name, row, offset, item);
                ++count->items;
            }
            const uint8_t spell_bits[SPELL_BYTES] = {record[13], record[14], record[15], record[16], record[25]};
            for (unsigned spell = 0; spell < 8 * SDL_arraysize(spell_bits); ++spell)
                count->spells += (spell_bits[spell / 8] >> (spell % 8)) & 1u;
        }
    }
    for (unsigned stage = 0; stage < FDPS_CAMPAIGN_STAGE_COUNT; ++stage) {
        struct template_counts count = counts[stage];
        printf("MAP%02u.DAT friend_refs=%u enemy_refs=%u item_refs=%u spell_refs=%u\n",
               stage, count.friends, count.enemies, count.items, count.spells);
    }
    return true;
}

static bool inspect_field_references(SDL_IOStream *file, const fdps_vfs *archive, const fdps_vfs *tables,
                                     const char *field_path, inspect_mode mode) {
    if (!require_table(tables, &layouts[ITEM_TABLE])) return false;
    if (mode == TEMPLATE_REFERENCES &&
        (!require_table(tables, &layouts[FRIEND_TABLE]) || !require_table(tables, &layouts[GROWTH_TABLE]) ||
         !require_table(tables, &layouts[ENEMY_TABLE]) || !require_table(tables, &layouts[MAGIC_TABLE]))) return false;

    fdps_vfs field = {0};
    SDL_IOStream *field_file = field_path ? fd_open_asset(field_path) : file;
    const fdps_vfs_entry *container = field_path ? NULL : fdps_vfs_find(archive, "FIELD.VFS");
    int opened = field_path ? fdps_vfs_open(&field, field_file) : fdps_vfs_open_nested(&field, field_file, container);
    bool ok;
    if (opened != 0) ok = SDL_SetError("Cannot read %s FIELD.VFS directory", mode == SHOP_REFERENCES ? "shop" : "map");
    else if (mode == SHOP_REFERENCES) ok = inspect_shops(field_file, &field, layouts[ITEM_TABLE].records);
    else ok = inspect_templates(field_file, &field);
    fdps_vfs_close(&field);
    if (field_path && field_file && !SDL_CloseIO(field_file)) ok = false;
    return ok;
}

static bool inspect(SDL_IOStream *file, const fdps_vfs *archive, inspect_mode mode, const char *field_path) {
    const fdps_vfs_entry *container = fdps_vfs_find(archive, "DATA.VFS");
    fdps_vfs nested = {0};
    if (container && fdps_vfs_open_nested(&nested, file, container) != 0)
        return SDL_SetError("Invalid nested DATA.VFS directory");
    const fdps_vfs *tables = container ? &nested : archive;
    bool ok;
    if (mode == SHOP_REFERENCES || mode == TEMPLATE_REFERENCES)
        ok = inspect_field_references(file, archive, tables, field_path, mode);
    else if (mode == TABLE_REFERENCES) ok = inspect_table_references(file, tables);
    else ok = inspect_tables(file, tables);
    fdps_vfs_close(&nested);
    return ok;
}

int main(int argc, char **argv) {
    inspect_mode mode = TABLE_LAYOUTS;
    if (argc >= 2) {
        if (SDL_strcmp(argv[1], "--shops") == 0) mode = SHOP_REFERENCES;
        else if (SDL_strcmp(argv[1], "--references") == 0) mode = TABLE_REFERENCES;
        else if (SDL_strcmp(argv[1], "--templates") == 0) mode = TEMPLATE_REFERENCES;
    }
    int first_path = mode == TABLE_LAYOUTS ? 1 : 2;
    int files = argc - first_path;
    if (files < 1 || files > (mode == SHOP_REFERENCES || mode == TEMPLATE_REFERENCES ? 2 : 1)) {
        fputs("usage: fdps_tables_inspect ARCHIVE.VFS\n"
              "       fdps_tables_inspect --shops TABLES.VFS [FIELD.VFS]\n"
              "       fdps_tables_inspect --references ARCHIVE.VFS\n"
              "       fdps_tables_inspect --templates TABLES.VFS [FIELD.VFS]\n", stderr);
        return 2;
    }
    const char *field_path = files == 2 ? argv[first_path + 1] : NULL;
    SDL_IOStream *file = fd_open_asset(argv[first_path]);
    fdps_vfs archive = {0};
    bool ok = file && fdps_vfs_open(&archive, file) == 0
              ? inspect(file, &archive, mode, field_path) : SDL_SetError("Cannot read VFS directory");
    if (!ok) fprintf(stderr, "%s\n", SDL_GetError());
    fdps_vfs_close(&archive);
    if (file && !SDL_CloseIO(file)) ok = false;
    return ok ? 0 : 1;
}
