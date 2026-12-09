#include "media.h"

typedef struct {
    uint8_t stage, first, count;
    uint32_t red_offset, green_offset, blue_offset;
} fdps_terrain_source;
#include "fdps_media.inc"

/* FDPS.EXE sub_30CC0 @0x30cc0 复制 LE VA 0x304a0 的 30 对选值，
 * 在 0x30ed4 将选值加 1 后交给 sub_3C85B。
 * sub_2EAB0 @0x2eab0 读取 LE VA 0x2b2a0 至 0x2b4e9 的地形色表，文件偏移为 LE VA 减 0xe00。
 * sub_1A4C0 @0x1a4c0 从 0x18cc0 读取各法术命中时的色带起始索引。 */
bool fdps_media_load_program(const fdps_disc *disc, fdps_media_program *program) {
    enum { EXE_BYTES = 373301, TRACK_TABLE_OFFSET = 0x2f6a0 };
    _Static_assert(sizeof(program->battle_tracks) == 60, "Original stage track table size");
    char *path = fdps_disc_hdd_path(disc, "FDPS.EXE");
    SDL_IOStream *file = path ? SDL_IOFromFile(path, "rb") : NULL;
    SDL_free(path);
    if (!file) return false;

    uint8_t *bytes = SDL_GetIOSize(file) == EXE_BYTES ? SDL_malloc(EXE_BYTES) : NULL;
    bool verified = bytes && SDL_ReadIO(file, bytes, EXE_BYTES) == EXE_BYTES &&
                    SDL_crc32(0, bytes, EXE_BYTES) == 0x37be2240u;
    SDL_CloseIO(file);
    if (verified) {
        for (size_t stage = 0; stage < FDPS_CAMPAIGN_STAGE_COUNT; ++stage) {
            program->battle_tracks[stage][0] = (uint8_t)(bytes[TRACK_TABLE_OFFSET + 2 * stage] + 1u);
            program->battle_tracks[stage][1] = (uint8_t)(bytes[TRACK_TABLE_OFFSET + 2 * stage + 1] + 1u);
        }
        SDL_zeroa(program->terrain);
        for (size_t table = 0; table < SDL_arraysize(terrain_tables); ++table) {
            const fdps_terrain_source *source = &terrain_tables[table];
            fdps_terrain_colors *terrain = &program->terrain[source->stage];
            terrain->first = source->first;
            terrain->count = source->count;
            for (size_t i = 0; i < terrain->count; ++i) {
                terrain->colors[i][0] = bytes[source->red_offset + i];
                terrain->colors[i][1] = bytes[source->green_offset + i];
                terrain->colors[i][2] = bytes[source->blue_offset + i];
            }
        }
        for (size_t i = 0; i < SDL_arraysize(terrain_aliases); ++i)
            program->terrain[terrain_aliases[i][0]] = program->terrain[terrain_aliases[i][1]];
        for (size_t i = 0; i < FDPS_SAVE_SPELL_COUNT; ++i)
            program->spell_tints[i] = bytes[0x17ec0 + 4 * i];
    }
    SDL_free(bytes);
    return verified;
}

void fdps_media_terrain_palette(const fdps_media_program *program, unsigned stage, unsigned phase,
                               uint8_t palette[FD2_PALETTE_SIZE]) {
    if (stage >= FDPS_CAMPAIGN_STAGE_COUNT) return;
    const fdps_terrain_colors *terrain = &program->terrain[stage];
    for (unsigned i = 0; i < terrain->count; ++i) {
        const unsigned color = (i + phase / 4u) % terrain->count;
        SDL_memcpy(palette + 3u * (terrain->first + i), terrain->colors[color], 3);
    }
}

/* sub_2EAB0 @0x2eab0 共用最近一次重绘的时钟和在各关继续累积的色带相位。 */
const fdps_terrain_colors *fdps_media_cycle_terrain(const fdps_media_program *program, unsigned stage, Uint64 clock,
                                                   fdps_terrain_clock *terrain, uint8_t palette[FD2_PALETTE_SIZE]) {
    if (clock == terrain->clock) return NULL;
    terrain->clock = clock;
    if (stage >= FDPS_CAMPAIGN_STAGE_COUNT || !program->terrain[stage].count) return NULL;
    const fdps_terrain_colors *colors = &program->terrain[stage];
    terrain->phase = (terrain->phase + 1u) % (4u * colors->count);
    fdps_media_terrain_palette(program, stage, terrain->phase, palette);
    return colors;
}

_Static_assert(FDPS_CUTSCENE_FILE_COUNT == 2 * SDL_arraysize(cutscenes), "Cutscene file count");

const fdps_cutscene *fdps_media_cutscene(const char *name) {
    for (size_t i = 0; i < SDL_arraysize(cutscenes); ++i)
        if (!SDL_strcasecmp(name, cutscenes[i].name)) return &cutscenes[i];
    return NULL;
}

static bool nonempty_file(char *path) {
    SDL_PathInfo info;
    bool present = path && SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE && info.size;
    SDL_free(path);
    return present;
}

unsigned fdps_media_probe_hdd(const fdps_disc *disc, bool present[FDPS_HDD_ASSET_COUNT]) {
    return (unsigned)fd_game_probe_assets(&fdps_game_profile, disc ? disc->roots[0] : NULL, present, NULL);
}

bool fdps_media_probe(const fdps_disc *disc, fdps_media_status *status) {
    *status = (fdps_media_status){0};
    status->hdd_files = fdps_media_probe_hdd(disc, status->hdd_file_present);
    for (int number = 1; number <= 2; ++number) {
        fdps_disc_status *cd = &status->cd[number - 1];
        cd->pack = fdps_disc_probe(disc, number);
        if (cd->pack == FDPS_DISC_OK) {
            for (size_t i = 0; i < SDL_arraysize(cutscenes); ++i) {
                bool video = nonempty_file(fdps_disc_file_path_for(disc, number, cutscenes[i].video));
                bool wave = nonempty_file(fdps_disc_file_path_for(disc, number, cutscenes[i].wave));
                cd->cutscene_files += (unsigned)video + (unsigned)wave;
                if (i == 0) cd->opening_pair_present = video && wave;
            }
        }
        unsigned last = fdps_disc_last_track(number);
        for (unsigned track = 2; track <= last; ++track)
            if (nonempty_file(fdps_disc_track_path_for(disc, number, track))) ++cd->audio_tracks;
    }
    return status->hdd_files == FDPS_HDD_ASSET_COUNT &&
           status->cd[0].pack == FDPS_DISC_OK && status->cd[1].pack == FDPS_DISC_OK;
}
