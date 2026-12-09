#include "common/fs/asset_io.h"
#include "fdps/map.h"
#include "fdps/vfs.h"
#include "common/fs/host_files.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <inttypes.h>
#include <limits.h>

static bool inspect_pair(SDL_IOStream *file, unsigned stage, const fdps_vfs_entry *map, const fdps_vfs_entry *cod) {
    fdps_map_info metadata;
    if (!map || map->offset > (uint32_t)LONG_MAX || SDL_SeekIO(file, (long)map->offset, SDL_IO_SEEK_SET) < 0 ||
        fdps_map_inspect_file(&metadata, file, map->size) != 0) {
        fprintf(stderr, "Missing or invalid MAP%02u.DAT\n", stage);
        return false;
    }

    fdps_cod positions;
    if (!cod || cod->offset > (uint32_t)LONG_MAX || SDL_SeekIO(file, (long)cod->offset, SDL_IO_SEEK_SET) < 0 ||
        fdps_cod_open(&positions, file, cod->size) != 0) {
        fprintf(stderr, "Missing or invalid MAP%02u.COD\n", stage);
        return false;
    }
    unsigned required = metadata.templates + metadata.deployment_slots;
    if (positions.count < required) {
        fprintf(stderr, "MAP%02u.COD has %u positions, needs %u\n", stage, positions.count, required);
        return false;
    }

    uint32_t digest = 0;
    for (unsigned i = 0; i < positions.count; ++i) {
        fdps_cod_position position;
        if (fdps_cod_position_at(&positions, i, &position) != 0) {
            fprintf(stderr, "Cannot read position %u in MAP%02u.COD\n", i, stage);
            return false;
        }
        const uint32_t words[] = {SDL_Swap32LE((uint32_t)position.leading_word),
                                  SDL_Swap32LE((uint32_t)position.x), SDL_Swap32LE((uint32_t)position.y)};
        digest = SDL_crc32(digest, words, sizeof(words));
    }

    printf("MAP%02u templates=%u deployment=%u positions=%u revision=%02x crc32=%08" PRIx32 "\n",
           stage, metadata.templates, metadata.deployment_slots, positions.count, positions.revision, digest);
    return true;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fputs("usage: fdps_map_inspect FIELD.VFS\n", stderr);
        return 2;
    }

    SDL_IOStream *file = fd_open_asset(argv[1]);
    fdps_vfs index = {0};
    int result = 1;
    if (!file || fdps_vfs_open(&index, file) != 0) {
        fputs("Cannot read VFS directory\n", stderr);
    } else {
        unsigned pairs = 0;
        result = 0;
        for (unsigned stage = 0; stage <= UINT8_MAX; ++stage) {
            char name[14];
            SDL_snprintf(name, sizeof(name), "MAP%02u.DAT", stage);
            const fdps_vfs_entry *map = fdps_vfs_find(&index, name);
            SDL_snprintf(name, sizeof(name), "MAP%02u.COD", stage);
            const fdps_vfs_entry *cod = fdps_vfs_find(&index, name);
            if (!map && !cod) continue;
            if (!inspect_pair(file, stage, map, cod)) {
                result = 1;
                break;
            }
            ++pairs;
        }
        if (result == 0 && pairs == 0) {
            fputs("No MAP/COD pairs in archive\n", stderr);
            result = 1;
        }
    }
    fdps_vfs_close(&index);
    if (file && !SDL_CloseIO(file)) result = 1;
    return result;
}
