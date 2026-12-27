/* FDPS.EXE 在 0x21c26 读取换图编号，sub_22750（0x22750）将编号传给地图加载入口。 */
#include "common/fs/asset_io.h"
#include "fdps/icon_script.h"
#include "fdps/vfs.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>

typedef struct {
    size_t scripts, transfers, unresolved, trailing_bytes;
    size_t opcodes[256];
} script_counts;

static bool inspect_script(const fdps_vfs_entry *entry, const uint8_t *data, const fdps_vfs *field,
                           script_counts *counts) {
    size_t offset = 0;
    fdps_icon_command command;
    while (fdps_icon_decode(data, entry->size, offset, entry->name, &command)) {
        /* sub_21650 @0x21650 只在指令首字节分派，终止字后的填充和变长参数均不计。 */
        ++counts->opcodes[command.opcode];
        if (command.opcode == FDPS_ICON_END) {
            counts->trailing_bytes += entry->size - offset - command.size;
            return true;
        }
        if (command.opcode == FDPS_ICON_MAP) {
            unsigned stage = command.bytes[1];
            char name[14];
            SDL_snprintf(name, sizeof(name), "MAP%02u.DAT", stage);
            bool map = fdps_vfs_find(field, name) != NULL;
            SDL_snprintf(name, sizeof(name), "MAP%02u.COD", stage);
            bool cod = fdps_vfs_find(field, name) != NULL;
            printf("%s offset=0x%zx stage=%u map=%s cod=%s\n", entry->name, offset, stage,
                   map ? "present" : "missing", cod ? "present" : "missing");
            ++counts->transfers;
            if (!map || !cod) ++counts->unresolved;
        }
        offset += command.size;
    }
    return false;
}

static bool inspect_events(SDL_IOStream *file, const fdps_vfs *scripts, const fdps_vfs *field, bool opcodes) {
    script_counts counts = {0};
    for (size_t i = 0; i < scripts->count; ++i) {
        const fdps_vfs_entry *entry = &scripts->entries[i];
        const char *extension = SDL_strrchr(entry->name, '.');
        if (!extension || SDL_strcasecmp(extension, ".DAT") != 0) continue;
        if (!entry->size) return SDL_SetError("%s is empty", entry->name);
        uint8_t *data = SDL_malloc(entry->size);
        if (!data) return SDL_SetError("Cannot allocate script %s", entry->name);
        bool ok;
        if (SDL_SeekIO(file, (Sint64)entry->offset, SDL_IO_SEEK_SET) < 0 ||
            SDL_ReadIO(file, data, entry->size) != entry->size)
            ok = SDL_SetError("Cannot read script %s", entry->name);
        else ok = inspect_script(entry, data, field, &counts);
        SDL_free(data);
        if (!ok) return false;
        ++counts.scripts;
    }
    if (!counts.scripts) return SDL_SetError("No script DAT entries in ICONANI.VFS");
    printf("scripts=%zu transfers=%zu unresolved=%zu trailing_bytes=%zu\n",
           counts.scripts, counts.transfers, counts.unresolved, counts.trailing_bytes);
    if (opcodes) {
        for (unsigned op = 0; op <= FDPS_ICON_ROOM_CHOICE; ++op) {
            if (op > FDPS_ICON_RGB && op < FDPS_ICON_BONUS_EXPERIENCE) continue;
            printf("opcode=0x%02x count=%zu\n", op, counts.opcodes[op]);
        }
    }
    return true;
}

int main(int argc, char **argv) {
    const bool opcodes = argc > 1 && !SDL_strcmp(argv[1], "--opcodes");
    if (opcodes) {
        ++argv;
        --argc;
    }
    if (argc != 2 && argc != 3) {
        fputs("usage: fdps_events_inspect [--opcodes] ICONANI.VFS FIELD.VFS\n"
              "       fdps_events_inspect [--opcodes] PACK.VFS\n", stderr);
        return 2;
    }
    SDL_IOStream *file = fd_open_asset(argv[1]);
    SDL_IOStream *field_file = argc == 3 ? fd_open_asset(argv[2]) : file;
    fdps_vfs archive = {0}, nested = {0}, field = {0};
    bool ok = false;
    if (!file || fdps_vfs_open(&archive, file) != 0) {
        SDL_SetError("Cannot read script archive directory");
    } else if (argc == 2 && fdps_vfs_open_nested(&nested, file, fdps_vfs_find(&archive, "ICONANI.VFS")) != 0) {
        SDL_SetError("Cannot read nested ICONANI.VFS directory");
    } else {
        int opened = argc == 3 ? fdps_vfs_open(&field, field_file)
                               : fdps_vfs_open_nested(&field, file, fdps_vfs_find(&archive, "FIELD.VFS"));
        ok = opened == 0 ? inspect_events(file, argc == 3 ? &archive : &nested, &field, opcodes)
                         : SDL_SetError("Cannot read FIELD.VFS directory");
    }
    fdps_vfs_close(&field);
    fdps_vfs_close(&nested);
    fdps_vfs_close(&archive);
    if (!ok) fprintf(stderr, "%s\n", SDL_GetError());
    if (argc == 3 && field_file && !SDL_CloseIO(field_file)) ok = false;
    if (file && !SDL_CloseIO(file)) ok = false;
    return ok ? 0 : 1;
}
