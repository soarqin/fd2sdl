/* MAP 计数见 FDPS.EXE 的 sub_227E0（LE VA 0x227e0），模板前缀见
 * sub_23830（0x23830）。COD 坐标读取见 sub_22BE0（0x22be0）和 sub_232B0（0x232b0）。 */
#include "map.h"

#include <limits.h>
#include <string.h>

enum { COD_HEADER_BYTES = 9, COD_RECORD_BYTES = 6 };

static uint16_t read_le16(const uint8_t *bytes) {
    return (uint16_t)((unsigned)bytes[0] | ((unsigned)bytes[1] << 8));
}

static int32_t read_coordinate(const uint8_t *bytes) {
    int32_t word = read_le16(bytes);
    return word <= INT16_MAX ? word : word - 0x10000;
}

int fdps_map_inspect(fdps_map_info *out, const uint8_t prefix[3], size_t size) {
    if (!prefix || size < FDPS_MAP_PREFIX_BYTES ||
        prefix[2] > (size - FDPS_MAP_PREFIX_BYTES) / FDPS_MAP_TEMPLATE_BYTES)
        return -1;
    if (out) *out = (fdps_map_info){.deployment_slots = prefix[1], .templates = prefix[2]};
    return 0;
}

int fdps_map_inspect_file(fdps_map_info *out, FILE *file, size_t size) {
    uint8_t prefix[3];
    if (!file || size < FDPS_MAP_PREFIX_BYTES || fread(prefix, 1, sizeof(prefix), file) != sizeof(prefix)) return -1;
    return fdps_map_inspect(out, prefix, size);
}

int fdps_cod_open(fdps_cod *out, FILE *file, size_t size) {
    if (!out || !file || size < COD_HEADER_BYTES) return -1;
    long start = ftell(file);
    uint8_t header[COD_HEADER_BYTES];
    if (start < 0 || size > (size_t)(LONG_MAX - start) ||
        fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, "COD\0", 4) || (header[4] != 0x01 && header[4] != 0x10) ||
        read_le16(header + 5) != COD_HEADER_BYTES)
        return -1;

    unsigned count = read_le16(header + 7);
    if (size != COD_HEADER_BYTES + (size_t)count * COD_RECORD_BYTES) return -1;
    *out = (fdps_cod){.file = file, .records_offset = start + COD_HEADER_BYTES, .revision = header[4], .count = count};
    return 0;
}

int fdps_cod_position_at(const fdps_cod *cod, unsigned index, fdps_cod_position *out) {
    if (!cod || !cod->file || !out || index >= cod->count) return -1;
    uint8_t record[COD_RECORD_BYTES];
    if (fseek(cod->file, cod->records_offset + (long)index * COD_RECORD_BYTES, SEEK_SET) != 0 ||
        fread(record, 1, sizeof(record), cod->file) != sizeof(record))
        return -1;
    *out = (fdps_cod_position){.leading_word = read_le16(record), .x = read_coordinate(record + 2),
                               .y = read_coordinate(record + 4)};
    return 0;
}
