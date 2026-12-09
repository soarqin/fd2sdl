#include "common/fs/asset_io.h"
#include "fdps/text.h"
#include "common/fs/host_files.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

static bool inspect(SDL_IOStream *file, const fdps_vfs *archive) {
    size_t slots = fdps_text_font_slots(archive);
    if (!slots) return false;
    printf("FDETXT.FON glyphs=%zu\n", slots);

    unsigned found = 0;
    for (unsigned chapter = 0; chapter <= UINT8_MAX; ++chapter) {
        char name[14];
        SDL_snprintf(name, sizeof(name), "FDETXT%02u.TXT", chapter);
        const fdps_vfs_entry *entry = fdps_vfs_find(archive, name);
        if (!entry) continue;
        fdps_text_info info;
        if (!fdps_text_inspect(&info, file, entry, slots)) return false;
        printf("%s fragments=%zu glyphs=%zu controls=%zu arguments=%zu\n",
               name, info.fragments, info.glyphs, info.controls, info.arguments);
        ++found;
    }
    return found != 0 || SDL_SetError("No FDETXT entries in archive");
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fputs("usage: fdps_text_inspect FIELD.VFS\n", stderr);
        return 2;
    }
    SDL_IOStream *file = fd_open_asset(argv[1]);
    fdps_vfs archive = {0};
    bool ok = file && fdps_vfs_open(&archive, file) == 0
              ? inspect(file, &archive) : SDL_SetError("Cannot read VFS directory");
    if (!ok) fprintf(stderr, "%s\n", SDL_GetError());
    fdps_vfs_close(&archive);
    if (file && !SDL_CloseIO(file)) ok = false;
    return ok ? 0 : 1;
}
