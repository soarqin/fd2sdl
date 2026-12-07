#include "media.h"

/* FDPS.EXE sub_30CC0 @0x30cc0 复制 LE VA 0x304a0 的 30 对选值，
 * 在 0x30ed4 将选值加 1 后交给 sub_3C85B。
 * sub_2EAB0 @0x2eab0 读取 LE VA 0x2b2a0 至 0x2b4e9 的地形色表，文件偏移为 LE VA 减 0xe00。
 * sub_1A4C0 @0x1a4c0 从 0x18cc0 读取各法术命中时的色带起始索引。 */
bool fdps_media_load_program(const fdps_disc *disc, fdps_media_program *program) {
    enum { EXE_BYTES = 373301, TRACK_TABLE_OFFSET = 0x2f6a0 };
    static const struct {
        unsigned stage;
        uint8_t first, count;
        size_t components[3];
    } terrain_tables[] = {
        { 0, 240,  5, {0x2a4a0, 0x2a4a9, 0x2a4b2}},
        { 2, 240, 15, {0x2a4bb, 0x2a4d8, 0x2a4f5}},
        { 8, 246,  9, {0x2a512, 0x2a523, 0x2a534}},
        {20, 240, 15, {0x2a545, 0x2a562, 0x2a580}},
        {21, 248,  7, {0x2a59d, 0x2a5aa, 0x2a5b7}},
        {22, 240, 15, {0x2a5c4, 0x2a5e1, 0x2a5fe}},
        {23, 240, 11, {0x2a61b, 0x2a630, 0x2a645}},
        {27, 245, 10, {0x2a65a, 0x2a66d, 0x2a680}},
        {29, 240, 15, {0x2a693, 0x2a6b0, 0x2a6cd}}
    };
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
            fdps_terrain_colors *terrain = &program->terrain[terrain_tables[table].stage];
            terrain->first = terrain_tables[table].first;
            terrain->count = terrain_tables[table].count;
            for (size_t i = 0; i < terrain->count; ++i)
                for (size_t c = 0; c < SDL_arraysize(terrain->colors[0]); ++c)
                    terrain->colors[i][c] = bytes[terrain_tables[table].components[c] + i];
        }
        program->terrain[26] = program->terrain[0];
        program->terrain[28] = program->terrain[27];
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

static const fdps_cutscene cutscenes[] = {
    {"FD1", "FD1.VID", "FD1.AUD"}, {"FD2", "FD2.VID", "FD2.AUD"}, {"END", "END.VID", "END.AUD"}
};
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
