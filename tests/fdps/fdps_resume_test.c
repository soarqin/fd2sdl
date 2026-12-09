#include "common/fs/asset_io.h"
#include "fdps/battle_config.h"
#include "fdps/resume.h"
#include "fdps/profile.h"
#include "fdps/session.h"
#include "common/audio/audio.h"
#include "platform/host.h"

#include <SDL3/SDL.h>
#include <inttypes.h>
#include <limits.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d: %s (%s)\n", __FILE__, __LINE__, #condition, SDL_GetError()); \
    return 1; \
} } while (0)

typedef struct {
    fdps_disc *disc;
    int expected_disc;
    int calls;
    bool busy;
    fd2_audio *audio;
} release_state;

static int release_disc(void *userdata) {
    release_state *state = userdata;
    ++state->calls;
    if (state->busy || state->disc->active != state->expected_disc) return -1;
    return state->audio ? fd2_audio_stop_music(state->audio) : 0;
}

static bool rejects_without_change(fdps_disc *disc, const char *file, fdps_active_snapshot *snapshot,
                                   release_state *state, const char *message) {
    unsigned char before[sizeof(*snapshot)];
    memcpy(before, snapshot, sizeof(before));
    SDL_IOStream *pack = disc->pack;
    int number = disc->active;
    Sint64 position = SDL_TellIO(pack);
    return !fdps_resume_prepare(disc, file, snapshot, release_disc, state) && strstr(SDL_GetError(), message) &&
           disc->active == number && disc->pack == pack && SDL_TellIO(pack) == position &&
           memcmp(before, snapshot, sizeof(before)) == 0;
}

static int read_disc_marker(fdps_disc *disc) {
    char *path = fdps_disc_path(disc, "MARKER.DAT");
    FILE *file = path ? fd2_open_read(path) : NULL;
    SDL_free(path);
    if (!file) return EOF;
    int marker = fgetc(file);
    fclose(file);
    return marker;
}

static bool matches_bytes(const void *block, size_t offset, size_t length, unsigned stage) {
    const uint8_t *bytes = block;
    for (size_t i = 0; i < length; ++i)
        if (bytes[i] != (uint8_t)(13 * (offset + i) + stage)) return false;
    return true;
}

static bool matches_snapshot(const fdps_active_snapshot *snapshot, unsigned stage, unsigned actors, unsigned roster) {
    const fdps_saved_active_header *header = &snapshot->header;
    const fdps_saved_unit unused = {0};
    if (header->stage != stage || header->turn != 5 || header->actor_count != actors ||
        header->roster_count != roster || header->camera.x != 6 || header->camera.y != 7 ||
        header->cursor.x != 41 || header->cursor.y != 19 || memcmp(header->reserved, "\x41\x52", 2) ||
        memcmp(header->funds_le, "\x10\x32\x54\x76", 4) || header->battle_animations != 0x98 ||
        header->show_terrain_info != 0xba || header->cd_music != 0xdc || header->wave_effects != 0xfe)
        return false;
    if (!matches_bytes(snapshot->stage_metadata, 0, sizeof(snapshot->stage_metadata), stage) ||
        !matches_bytes(snapshot->roster, 0x08a3, sizeof(snapshot->roster), stage) ||
        !matches_bytes(snapshot->actors, 0x12a3, actors * 0x50, stage) ||
        !matches_bytes(snapshot->terrain_state, 0x30a3, sizeof(snapshot->terrain_state), stage))
        return false;
    for (size_t i = actors; i < FDPS_SAVE_ACTOR_CAPACITY; ++i)
        if (memcmp(&snapshot->actors[i], &unused, sizeof(unused))) return false;
    return true;
}

static int fingerprint_snapshot(const char *file) {
    fdps_active_snapshot snapshot;
    CHECK(fdps_save_load_active(file, &snapshot));
    printf("%08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 "\n",
           SDL_crc32(0, &snapshot.header, sizeof(snapshot.header)),
           SDL_crc32(0, snapshot.stage_metadata, sizeof(snapshot.stage_metadata)),
           SDL_crc32(0, snapshot.roster, sizeof(snapshot.roster)),
           SDL_crc32(0, snapshot.actors, sizeof(snapshot.actors)),
           SDL_crc32(0, snapshot.terrain_state, sizeof(snapshot.terrain_state)));
    return 0;
}

static int fingerprint_slot(const char *file, unsigned slot) {
    fdps_manual_slot saved;
    CHECK(fdps_save_load_manual(file, slot, &saved));
    printf("%08" PRIx32 " %08" PRIx32 "\n", SDL_crc32(0, &saved.header, sizeof(saved.header)),
           SDL_crc32(0, saved.roster, sizeof(saved.roster)));
    return 0;
}

static uint32_t fingerprint_layer(const fdps_resume_layer *layer) {
    uint32_t crc = 0;
    size_t cells = (size_t)layer->width * layer->height;
    for (size_t i = 0; i < cells; ++i) {
        uint16_t tile = layer->tiles[i];
        uint8_t bytes[] = {(uint8_t)tile, (uint8_t)(tile >> 8)};
        crc = SDL_crc32(crc, bytes, sizeof(bytes));
    }
    return crc;
}

static int fingerprint_terrain(const char *install, const char *cd1, const char *cd2, const char *file) {
    fdps_disc disc = {0};
    fdps_resume_state resume = {0};
    CHECK(fdps_disc_init(&disc, install, cd1, cd2) == 0);
    bool ok = fdps_resume_load(&disc, file, &resume, NULL, NULL);
    if (ok) {
        for (unsigned i = 0; i < resume.layer_count; ++i) {
            const fdps_resume_layer *layer = &resume.layers[i];
            printf("%ux%u=%08" PRIx32 "\n", layer->width, layer->height, fingerprint_layer(layer));
        }
        const fdps_resume_detail *detail = &resume.detail;
        printf("DTL %ux%u=%08" PRIx32 "\n", detail->width, detail->height,
               SDL_crc32(0, detail->cells, (size_t)detail->width * detail->height));
    }
    fdps_resume_close(&resume);
    fdps_disc_close(&disc);
    CHECK(ok);
    return 0;
}

static int fingerprint_actors(const char *install, const char *cd1, const char *cd2, const char *file) {
    fdps_disc disc = {0};
    fdps_resume_state resume = {0};
    CHECK(fdps_disc_init(&disc, install, cd1, cd2) == 0);
    bool ok = fdps_resume_load(&disc, file, &resume, NULL, NULL);
    if (ok) {
        unsigned count = resume.snapshot.header.actor_count;
        printf("actors=%u icons=%u raw=%08" PRIx32 " slots=", count, resume.icons.count,
               SDL_crc32(0, resume.snapshot.actors, count * sizeof(resume.snapshot.actors[0])));
        for (unsigned i = 0; i < count; ++i) printf("%02x", (unsigned)resume.icons.actor_slots[i]);
        printf(" ids=");
        for (unsigned i = 0; i < resume.icons.count; ++i) printf("%02x", (unsigned)resume.icons.ids[i]);
        putchar('\n');
    }
    fdps_resume_close(&resume);
    fdps_disc_close(&disc);
    CHECK(ok);
    return 0;
}

static int check_cross_disc(const char *install, const char *cd1, const char *cd2,
                            const char *first, const char *second) {
    fdps_disc disc = {0};
    fdps_resume_state resume = {0};
    release_state state = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, install, cd1, cd2) == 0);
    const char *saves[] = {first, second, first};
    const int discs[] = {1, 2, 1};
    for (int i = 0; i < 3; ++i) {
        state.expected_disc = disc.active;
        SDL_IOStream *pack = disc.pack;
        if (pack) CHECK(SDL_SeekIO(pack, 7, SDL_IO_SEEK_SET) >= 0);
        int target = 0;
        fdps_resume_pending *pending = fdps_resume_begin(&disc, saves[i], &target);
        CHECK(pending && target == discs[i] && disc.active == state.expected_disc && disc.pack == pack);
        if (pack) CHECK(SDL_TellIO(pack) == 7);
        CHECK(fdps_resume_commit(&pending, &resume, release_disc, &state) == FDPS_DISC_OK && !pending);
        CHECK(disc.active == target && state.calls == i && SDL_TellIO(disc.pack) == 0);
        const fdps_saved_active_header *header = &resume.snapshot.header;
        printf("stage=%u turn=%u units=%u roster=%u disc=CD%d releases=%d actors=%08" PRIx32 "\n",
               (unsigned)header->stage, (unsigned)header->turn, (unsigned)header->actor_count,
               (unsigned)header->roster_count, disc.active, state.calls,
               SDL_crc32(0, resume.snapshot.actors, header->actor_count * sizeof(resume.snapshot.actors[0])));
    }
    fdps_resume_close(&resume);
    fdps_disc_close(&disc);
    return 0;
}

static int copy_active(const char *install, const char *cd1, const char *cd2,
                       const char *base, const char *source, const char *output) {
    const char *roots[] = {cd1, cd2};
    const fd2_output_policy policy = {install, fdps_hdd_assets, FDPS_HDD_ASSET_COUNT, roots, 2};
    fdps_active_snapshot snapshot;
    CHECK(fdps_save_load_active(source, &snapshot));
    CHECK(fdps_save_write_active(base, &snapshot, output, &policy));
    return 0;
}

static int check_active_write(void) {
    const char *roots[] = {"cd1", "cd2"};
    const fd2_output_policy policy = {.game_dir = "install", .read_only_roots = roots, .read_only_count = 2};
    fdps_active_snapshot snapshot;
    CHECK(fdps_save_load_active("stage18.sav", &snapshot));
    snapshot.header.actor_count = 1;
    snapshot.header.turn = 9;
    snapshot.header.cursor.x = 12;
    snapshot.actors[0].cell.x = 3;
    snapshot.terrain_state[0] = 0x40;
    CHECK(!fdps_save_write_active("stage17.sav", &snapshot, "invalid-policy.sav", NULL));
    CHECK(strstr(SDL_GetError(), "Invalid active snapshot output"));
    CHECK(!fdps_save_write_active("damaged.sav", &snapshot, "invalid-base.sav", &policy));
    CHECK(strstr(SDL_GetError(), "checksum mismatch"));
    CHECK(!fdps_save_write_active("stage17.sav", &snapshot, "cd2/blocked-active.sav", &policy));
    CHECK(!fdps_save_write_active("stage17.sav", &snapshot, "stage17.sav", &policy));
    CHECK(fdps_save_write_active("stage17.sav", &snapshot, "active-written.sav", &policy));
    CHECK(!fdps_save_write_active("missing.sav", &snapshot, "missing-active-base.sav", &policy));
    CHECK(strstr(SDL_GetError(), "file not found"));
    CHECK(!fdps_save_write_active(NULL, &snapshot, "cd2/blocked-first-active.sav", &policy));
    CHECK(fdps_save_write_active(NULL, &snapshot, "first-active.sav", &policy));
    fdps_save_info info;
    CHECK(fdps_save_inspect("first-active.sav", &info) == FDPS_SAVE_OK && info.active.state == FDPS_SAVE_VALID);
    for (unsigned i = 0; i < FDPS_SAVE_MANUAL_SLOTS; ++i) CHECK(info.manual[i].state == FDPS_SAVE_EMPTY);
    snapshot.header.actor_count = 0;
    CHECK(fdps_save_write_active("stage17.sav", &snapshot, "active-no-actors.sav", &policy));
    snapshot.header.actor_count = FDPS_SAVE_ACTOR_CAPACITY + 1;
    CHECK(!fdps_save_write_active("stage17.sav", &snapshot, "invalid-count.sav", &policy));
    CHECK(strstr(SDL_GetError(), "invalid count"));
    snapshot.header.actor_count = 0;
    snapshot.header.stage = 0xff;
    CHECK(!fdps_save_write_active("stage17.sav", &snapshot, "empty-active.sav", &policy));
    CHECK(strstr(SDL_GetError(), "is empty"));
    return 0;
}

static int copy_manual(const char *install, const char *cd1, const char *cd2, const char *base,
                       const char *source, unsigned slot, const char *output) {
    const char *roots[] = {cd1, cd2};
    const fd2_output_policy policy = {install, fdps_hdd_assets, FDPS_HDD_ASSET_COUNT, roots, 2};
    fdps_manual_slot saved;
    CHECK(fdps_save_load_manual(source, slot, &saved));
    CHECK(fdps_save_write_manual(base, slot, &saved, output, &policy));
    return 0;
}

static int check_manual_write(void) {
    const char *roots[] = {"cd1", "cd2"};
    const fd2_output_policy policy = {.game_dir = "install", .read_only_roots = roots, .read_only_count = 2};
    fdps_manual_slot saved;
    CHECK(fdps_save_load_manual("manual.sav", 2, &saved));
    saved.header.roster_count = 0;
    saved.header.bytes_02_09[2] = 0xa7;
    saved.roster[0].cell.x = 91;
    saved.roster[31].experience = 0x62;
    CHECK(!fdps_save_write_manual("manual.sav", 0, &saved, "invalid-slot.sav", &policy));
    CHECK(!fdps_save_write_manual("manual.sav", 4, &saved, "invalid-slot.sav", &policy));
    CHECK(!fdps_save_write_manual("damaged.sav", 1, &saved, "invalid-manual-base.sav", &policy));
    CHECK(strstr(SDL_GetError(), "checksum mismatch"));
    CHECK(!fdps_save_write_manual("manual.sav", 1, &saved, "cd2/blocked-slot.sav", &policy));
    CHECK(fdps_save_write_manual("manual.sav", 1, &saved, "manual-written.sav", &policy));
    CHECK(!fdps_save_write_manual("manual.sav", 1, &saved, "manual-written.sav", &policy));
    fdps_manual_slot readback;
    CHECK(fdps_save_load_manual("manual-written.sav", 1, &readback));
    CHECK(memcmp(&saved, &readback, sizeof(saved)) == 0);
    CHECK(!fdps_save_write_manual("missing.sav", 2, &saved, "missing-manual-base.sav", &policy));
    CHECK(strstr(SDL_GetError(), "file not found"));
    CHECK(!fdps_save_write_manual(NULL, 2, &saved, "cd2/blocked-first-manual.sav", &policy));
    CHECK(fdps_save_write_manual(NULL, 2, &saved, "first-manual.sav", &policy));
    fdps_save_info info;
    CHECK(fdps_save_inspect("first-manual.sav", &info) == FDPS_SAVE_OK && info.active.state == FDPS_SAVE_EMPTY);
    CHECK(info.manual[0].state == FDPS_SAVE_EMPTY && info.manual[1].state == FDPS_SAVE_VALID &&
          info.manual[2].state == FDPS_SAVE_EMPTY);
    saved.header.roster_count = FDPS_SAVE_ROSTER_CAPACITY + 1;
    CHECK(!fdps_save_write_manual("manual.sav", 1, &saved, "invalid-manual-count.sav", &policy));
    CHECK(strstr(SDL_GetError(), "invalid count"));
    saved.header.stage = 0xff;
    CHECK(!fdps_save_write_manual("manual.sav", 1, &saved, "empty-manual.sav", &policy));
    CHECK(strstr(SDL_GetError(), "is empty"));
    return 0;
}

static bool rejects_without_terrain_change(fdps_disc *disc, const char *file, fdps_resume_state *resume,
                                          release_state *state, const char *message) {
    unsigned char before[sizeof(*resume)];
    memcpy(before, resume, sizeof(before));
    uint32_t tiles[FDPS_RESUME_LAYER_CAPACITY];
    uint32_t attrs[FDPS_RESUME_LAYER_CAPACITY];
    for (unsigned i = 0; i < resume->layer_count; ++i) {
        const fdps_resume_layer *layer = &resume->layers[i];
        tiles[i] = fingerprint_layer(layer);
        attrs[i] = SDL_crc32(0, layer->attributes, layer->attribute_count * sizeof(*layer->attributes));
    }
    const fdps_resume_detail *detail = &resume->detail;
    size_t detail_size = (size_t)detail->width * detail->height;
    uint32_t detail_crc = SDL_crc32(0, detail->cells, detail_size);
    SDL_IOStream *pack = disc->pack;
    int number = disc->active;
    Sint64 position = SDL_TellIO(pack);
    if (fdps_resume_load(disc, file, resume, release_disc, state) || !strstr(SDL_GetError(), message) ||
        disc->active != number || disc->pack != pack || SDL_TellIO(pack) != position ||
        memcmp(before, resume, sizeof(before)) != 0) return false;
    for (unsigned i = 0; i < resume->layer_count; ++i) {
        const fdps_resume_layer *layer = &resume->layers[i];
        if (tiles[i] != fingerprint_layer(layer) ||
            attrs[i] != SDL_crc32(0, layer->attributes, layer->attribute_count * sizeof(*layer->attributes))) return false;
    }
    return detail_crc == SDL_crc32(0, detail->cells, detail_size);
}

static bool matches_layer(const fdps_resume_layer *layer, unsigned width, unsigned height, unsigned last_tile) {
    if (!layer->tiles || layer->width != width || layer->height != height) return false;
    size_t last = (size_t)width * height - 1;
    for (size_t i = 0; i < last; ++i)
        if (layer->tiles[i] != 0) return false;
    return layer->tiles[last] == last_tile;
}

static bool insert_test_disc(const char *file) {
    size_t size;
    void *bytes = SDL_LoadFile(file, &size);
    bool ok = bytes && SDL_SaveFile("exchange/PACK.VFS", bytes, size);
    SDL_free(bytes);
    return ok;
}

static size_t read_test_music(void *userdata, float *pcm, size_t frames) {
    size_t *cursor = userdata;
    for (size_t i = 0; i < frames; ++i) {
        float value = (float)(++*cursor) / 8.0f;
        pcm[i * 2] = value;
        pcm[i * 2 + 1] = value;
    }
    return frames;
}

static int check_pending(void) {
    fdps_disc disc = {0};
    fdps_resume_state resume = {0};
    fd2_audio *audio = fd_audio_create_with_output(&(fd_audio_config){.sample_rate = 48000}, NULL);
    CHECK(audio);
    release_state state = {.disc = &disc, .expected_disc = 1, .audio = audio};
    CHECK(fdps_disc_init(&disc, "install", "cd1", "exchange") == 0);
    CHECK(fdps_resume_load(&disc, "stage17.sav", &resume, release_disc, &state));
    fdps_active_snapshot draft = resume.snapshot;
    SDL_IOStream *old_pack = disc.pack;
    CHECK(disc.active == 1 && state.calls == 0 && SDL_SeekIO(old_pack, 7, SDL_IO_SEEK_SET) >= 0);
    unsigned char before[sizeof(resume)];
    memcpy(before, &resume, sizeof(before));
    size_t cursor = 0;
    float pcm[2];
    CHECK(fd2_audio_play_music_source(audio, (fd2_audio_source){read_test_music, NULL, &cursor}, 1.0f) == 0);

    int target = 0;
    CHECK(fdps_resume_begin(&disc, "bad-icon.sav", &target) == NULL && target == 0);
    fdps_resume_pending *pending = fdps_resume_begin(&disc, "stage18.sav", &target);
    CHECK(pending && target == 2 && disc.pack == old_pack && SDL_TellIO(old_pack) == 7);
    const fdps_saved_active_header *target_header = fdps_resume_pending_active_header(pending);
    CHECK(target_header && target_header->stage == 18 && target_header->turn == 5);
    fdps_resume_cancel(&pending);
    CHECK(!fdps_resume_pending_active_header(pending));
    CHECK(!pending && fdps_resume_commit(&pending, &resume, release_disc, &state) == FDPS_DISC_INVALID);
    CHECK(state.calls == 0 && disc.active == 1 && disc.pack == old_pack && SDL_TellIO(old_pack) == 7);
    CHECK(memcmp(&resume, before, sizeof(before)) == 0);
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == 0.125f && pcm[1] == pcm[0]);

    pending = fdps_resume_begin(&disc, "retry.sav", &target);
    CHECK(pending && target == 2 && SDL_RemovePath("retry.sav"));
    const fdps_resume_pending *staged = pending;
    const struct {
        const char *pack;
        fdps_disc_result result;
    } attempts[] = {
        {NULL, FDPS_DISC_UNAVAILABLE},
        {"damaged-disc/PACK.VFS", FDPS_DISC_BAD_PACK},
        {"wrong/PACK.VFS", FDPS_DISC_WRONG_DISC},
        {"cd2/PACK.VFS", FDPS_DISC_BUSY},
    };
    state.busy = true;
    for (size_t i = 0; i < SDL_arraysize(attempts); ++i) {
        if (attempts[i].pack) CHECK(insert_test_disc(attempts[i].pack));
        CHECK(fdps_resume_commit(&pending, &resume, release_disc, &state) == attempts[i].result);
        CHECK(pending == staged && state.calls == (attempts[i].result == FDPS_DISC_BUSY));
        CHECK(disc.active == 1 && disc.pack == old_pack && SDL_TellIO(old_pack) == 7);
        CHECK(memcmp(&resume, before, sizeof(before)) == 0);
        CHECK(fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_PLAYING);
        CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == (float)(i + 2) / 8.0f && pcm[1] == pcm[0]);
    }

    state.busy = false;
    CHECK(fdps_resume_commit(&pending, &resume, release_disc, &state) == FDPS_DISC_OK && !pending);
    CHECK(state.calls == 2 && disc.active == 2 && SDL_TellIO(disc.pack) == 0 && read_disc_marker(&disc) == '2');
    CHECK(matches_snapshot(&resume.snapshot, 18, 67, 1) && resume.icons.count == 16);
    CHECK(matches_layer(&resume.layers[0], 3, 3, 2) && resume.detail.cells[12] == 0);
    char *track = fdps_disc_track_path(&disc, 7);
    CHECK(track && strcmp(track, "exchange/audio/track07.ogg") == 0);
    SDL_free(track);
    CHECK(fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_STOPPED);
    CHECK(fd2_audio_render_offline(audio, pcm, 1) == 1 && pcm[0] == 0 && pcm[1] == 0);

    old_pack = disc.pack;
    CHECK(SDL_SeekIO(old_pack, 11, SDL_IO_SEEK_SET) >= 0);
    memcpy(before, &resume, sizeof(before));
    draft.header.turn = 9;
    draft.header.cursor = (fdps_saved_cell){3, 2};
    const fdps_active_snapshot expected = draft;
    draft.header.actor_count = FDPS_SAVE_ACTOR_CAPACITY + 1;
    CHECK(!fdps_resume_begin_active(&disc, &draft, &target) && target == 2);
    CHECK(strstr(SDL_GetError(), "invalid count"));
    draft = expected;
    draft.header.roster_count = FDPS_SAVE_ROSTER_CAPACITY + 1;
    CHECK(!fdps_resume_begin_active(&disc, &draft, &target) && target == 2);
    CHECK(strstr(SDL_GetError(), "invalid count"));
    pending = fdps_resume_begin_active(&disc, &expected, &target);
    CHECK(pending && target == 1);
    fdps_resume_cancel(&pending);
    CHECK(!pending && disc.pack == old_pack && SDL_TellIO(old_pack) == 11 && state.calls == 2);
    CHECK(memcmp(&resume, before, sizeof(before)) == 0);

    draft = expected;
    pending = fdps_resume_begin_active(&disc, &draft, &target);
    CHECK(pending && target == 1);
    memset(&draft, 0xff, sizeof(draft));
    target_header = fdps_resume_pending_active_header(pending);
    CHECK(target_header && memcmp(target_header, &expected.header, sizeof(expected.header)) == 0);
    staged = pending;
    state.expected_disc = 2;
    state.busy = true;
    CHECK(fdps_resume_commit(&pending, &resume, release_disc, &state) == FDPS_DISC_BUSY);
    CHECK(pending == staged && state.calls == 3 && disc.active == 2 && disc.pack == old_pack && SDL_TellIO(old_pack) == 11);
    CHECK(fdps_resume_pending_active_header(pending) == target_header);
    CHECK(memcmp(&resume, before, sizeof(before)) == 0);
    state.busy = false;
    CHECK(fdps_resume_commit(&pending, &resume, release_disc, &state) == FDPS_DISC_OK && !pending);
    CHECK(state.calls == 4 && disc.active == 1 && read_disc_marker(&disc) == '1');
    CHECK(memcmp(&resume.snapshot, &expected, sizeof(expected)) == 0 && resume.detail.cells);

    const char *read_only[] = {disc.roots[1], disc.roots[2]};
    const fd2_output_policy policy = {disc.roots[0], fdps_hdd_assets, FDPS_HDD_ASSET_COUNT, read_only, 2};
    CHECK(fdps_save_update_active("memory-handoff.sav", &resume.snapshot, &policy) == FD2_REPLACE_OK);
    CHECK(fdps_save_load_active("memory-handoff.sav", &draft));
    CHECK(memcmp(&draft, &expected, sizeof(expected)) == 0);
    fdps_resume_close(&resume);
    fdps_disc_close(&disc);
    fd2_audio_destroy(audio);
    return 0;
}

static int check_session(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    release_state release = {.disc = &disc, .expected_disc = 1};
    CHECK(fdps_disc_init(&disc, "install", "cd1", "cd2") == 0);
    CHECK(!fdps_session_has_acted_unit(&session) && !fdps_session_can_save(&session, 0));
    CHECK(!fdps_session_actor_at(&session, 0, 0) && !fdps_session_focus_actor(&session, false));
    CHECK(fdps_session_grid_view(&session, 3, 2).width == 0);
    CHECK(fdps_session_begin_load(&session, "stage17.sav", 0));
    CHECK(session.target_disc == 1 && !session.active.detail.cells && disc.active == 0);
    CHECK(fdps_session_commit(&session, release_disc, &release) == FDPS_DISC_OK);
    CHECK(!session.pending && !session.target_disc && session.active.snapshot.header.stage == 17);
    CHECK(fdps_session_can_save(&session, 0) && !fdps_session_can_save(&session, 1));
    fdps_grid_view view = fdps_session_grid_view(&session, 3, 2);
    CHECK(view.x == 2 && view.y == 2 && view.width == 3 && view.height == 2);
    view = fdps_session_grid_view_at(&session, (fdps_saved_cell){0, 1}, 3, 2);
    CHECK(view.x == 0 && view.y == 0 && view.width == 3 && view.height == 2);
    CHECK(session.active.snapshot.header.cursor.x == 41 && session.active.snapshot.header.cursor.y == 19);
    view = fdps_session_grid_view(&session, 20, 20);
    CHECK(view.x == 0 && view.y == 0 && view.width == 5 && view.height == 4);
    CHECK(fdps_session_grid_view(&session, 3, 0).width == 0);
    fdps_saved_unit *old_actor = &session.active.snapshot.actors[0];
    old_actor->cell = (fdps_saved_cell){255, 255};
    old_actor->flags = FDPS_SAVED_UNIT_ABSENT | FDPS_SAVED_UNIT_ACTED;
    CHECK(!fdps_session_has_acted_unit(&session) && fdps_session_can_save(&session, 0));
    old_actor->flags = FDPS_SAVED_UNIT_ACTED | 0x10;
    CHECK(fdps_session_has_acted_unit(&session) && !fdps_session_can_save(&session, 0));
    CHECK(fdps_session_save(&session, "session-acted.sav", 0) == FD2_REPLACE_FAILED);
    CHECK(strstr(SDL_GetError(), "present unit has already acted"));
    CHECK(!SDL_GetPathInfo("session-acted.sav", NULL) && !SDL_GetPathInfo("session-acted.sav.lock", NULL));
    CHECK(old_actor->flags == (FDPS_SAVED_UNIT_ACTED | 0x10));
    old_actor->cell = (fdps_saved_cell){0, 1};
    old_actor->side = 2;
    session.active.snapshot.actors[1].cell = (fdps_saved_cell){1, 1};
    session.active.snapshot.actors[1].flags = 0;
    session.active.snapshot.actors[1].side = 1;
    CHECK(!fdps_session_begin_route(&session));
    CHECK(fdps_session_move_cursor(&session, -41, -18));
    SDL_IOStream *old_pack = disc.pack;
    CHECK(disc.active == 1 && SDL_SeekIO(old_pack, 7, SDL_IO_SEEK_SET) >= 0);
    unsigned char before[sizeof(session.active)];
    memcpy(before, &session.active, sizeof(before));
    CHECK(fdps_session_can_begin_route(&session) && fdps_session_begin_route(&session));
    CHECK(!fdps_session_can_begin_route(&session) && !fdps_session_begin_route(&session));
    const fdps_saved_cell *route;
    CHECK(fdps_session_route_cells(&session, &route) == 1 && route[0].x == 0 && route[0].y == 1);
    CHECK(!fdps_session_route_movement(&session, NULL, NULL));
    CHECK(fdps_session_route_reachable(&session, 0, 1) && fdps_session_route_reachable(&session, 2, 2));
    CHECK(!fdps_session_route_reachable(&session, 1, 1) && !fdps_session_route_reachable(&session, 3, 1));
    CHECK(fdps_session_route_cell(&session, 1, 1) == FDPS_ROUTE_TRANSIT);
    CHECK(!fdps_session_route_reachable(&session, 0, 3) && !fdps_session_route_reachable(&session, UINT_MAX, 0));
    CHECK(fdps_session_move_cursor(&session, 1, 0) && fdps_session_route_cells(&session, NULL) == 0);
    CHECK(fdps_session_move_cursor(&session, 1, 0));
    const fdps_saved_cell passage[] = {{2, 1}, {1, 1}, {0, 1}};
    CHECK(fdps_session_route_cells(&session, &route) == SDL_arraysize(passage));
    CHECK(memcmp(passage, route, sizeof(passage)) == 0);
    CHECK(fdps_session_move_cursor(&session, 1, 0) && fdps_session_cursor(&session).x == 3);
    CHECK(fdps_session_route_cells(&session, NULL) == 0);
    CHECK(fdps_session_move_cursor(&session, -1, 2) && fdps_session_cursor(&session).y == 3);
    CHECK(fdps_session_route_cells(&session, NULL) == 0);
    CHECK(memcmp(&session.active, before, sizeof(before)) == 0);
    CHECK(!fdps_session_focus_actor(&session, false));
    fdps_session_cancel_route(&session);
    CHECK(!session.route && fdps_session_cursor(&session).x == 0 && fdps_session_cursor(&session).y == 1);
    CHECK(!fdps_session_route_reachable(&session, 2, 2));
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 2, 0));

    fdps_active_snapshot candidate;
    CHECK(fdps_save_load_active("stage18.sav", &candidate));
    candidate.header.turn = 9;
    candidate.header.cursor = (fdps_saved_cell){0, 0};
    CHECK(candidate.header.actor_count >= 5);
    for (unsigned i = 0; i < candidate.header.actor_count; ++i) {
        candidate.actors[i].cell = (fdps_saved_cell){255, 255};
        candidate.actors[i].flags |= FDPS_SAVED_UNIT_ABSENT;
    }
    candidate.actors[0].cell = (fdps_saved_cell){2, 3};
    candidate.actors[1].cell = candidate.actors[2].cell = (fdps_saved_cell){1, 0};
    candidate.actors[3].cell = (fdps_saved_cell){0, 1};
    candidate.actors[4].cell = (fdps_saved_cell){0, 4};
    for (unsigned i = 0; i < 5; ++i)
        candidate.actors[i].flags = i == 3 ? FDPS_SAVED_UNIT_ABSENT | FDPS_SAVED_UNIT_ACTED : 0;
    CHECK(fdps_session_begin_active(&session, &candidate));
    const fdps_resume_pending *pending = session.pending;
    CHECK(pending && session.target_disc == 2);
    CHECK(fdps_resume_select_directory(session.pending, "replacement CD2"));
    CHECK(!fdps_session_begin_load(&session, "manual.sav", 2) && session.pending == pending);
    CHECK(!fdps_session_move_cursor(&session, 1, 0));
    CHECK(fdps_session_route_cells(&session, NULL) == 3 && fdps_session_cursor(&session).x == 2);
    CHECK(fdps_session_actor_at(&session, 0, 1) == old_actor && !fdps_session_focus_actor(&session, false));
    CHECK(fdps_session_save(&session, "session-pending.sav", 0) == FD2_REPLACE_FAILED);
    CHECK(!SDL_GetPathInfo("session-pending.sav", NULL));
    fdps_session_cancel(&session);
    CHECK(!session.pending && !session.target_disc && release.calls == 0);
    CHECK(fdps_session_has_acted_unit(&session) && !fdps_session_can_save(&session, 0));
    CHECK(fdps_session_route_cells(&session, NULL) == 3 && fdps_session_cursor(&session).x == 2);
    CHECK(fdps_session_route_reachable(&session, 2, 2));
    CHECK(disc.pack == old_pack && SDL_TellIO(old_pack) == 7);
    CHECK(!strcmp(fdps_disc_directory(&disc, 2), "cd2"));
    CHECK(memcmp(&session.active, before, sizeof(before)) == 0);

    fdps_active_snapshot expected = candidate;
    CHECK(fdps_session_begin_active(&session, &candidate));
    pending = session.pending;
    memset(&candidate, 0, sizeof(candidate));
    CHECK(fdps_resume_select_directory(session.pending, "wrong"));
    CHECK(fdps_session_commit(&session, release_disc, &release) == FDPS_DISC_WRONG_DISC);
    CHECK(session.pending == pending && !strcmp(fdps_resume_selected_directory(pending), "wrong"));
    CHECK(fdps_session_route_cells(&session, NULL) == 3 && fdps_session_cursor(&session).x == 2);
    CHECK(disc.active == 1 && disc.pack == old_pack && SDL_TellIO(old_pack) == 7 && release.calls == 0);
    CHECK(!strcmp(fdps_disc_directory(&disc, 2), "cd2") && memcmp(&session.active, before, sizeof(before)) == 0);
    char directory[] = "replacement CD2";
    CHECK(fdps_resume_select_directory(session.pending, directory));
    directory[0] = 'x';
    release.busy = true;
    CHECK(fdps_session_commit(&session, release_disc, &release) == FDPS_DISC_BUSY);
    CHECK(session.pending == pending && session.target_disc == 2 && release.calls == 1);
    CHECK(fdps_session_route_cells(&session, NULL) == 3 && fdps_session_cursor(&session).x == 2);
    CHECK(disc.pack == old_pack && SDL_TellIO(old_pack) == 7);
    CHECK(!strcmp(fdps_disc_directory(&disc, 2), "cd2"));
    CHECK(memcmp(&session.active, before, sizeof(before)) == 0);
    release.busy = false;
    CHECK(fdps_session_commit(&session, release_disc, &release) == FDPS_DISC_OK);
    CHECK(!session.pending && !session.target_disc && disc.active == 2 && release.calls == 2);
    CHECK(!fdps_session_has_acted_unit(&session) && fdps_session_can_save(&session, 0));
    CHECK(!session.route && fdps_session_cursor(&session).x == 0 && fdps_session_cursor(&session).y == 0);
    CHECK(!fdps_session_route_reachable(&session, 2, 2));
    CHECK(!strcmp(disc.roots[2], "cd2") && !strcmp(fdps_disc_directory(&disc, 2), "replacement CD2"));
    CHECK(read_disc_marker(&disc) == 'R' && memcmp(&session.active.snapshot, &expected, sizeof(expected)) == 0);
    char *track = fdps_disc_track_path(&disc, 2);
    CHECK(track && !strcmp(track, "replacement CD2/audio/track02.ogg"));
    SDL_free(track);
    view = fdps_session_grid_view(&session, 3, 2);
    CHECK(view.x == 0 && view.y == 0 && view.width == 3 && view.height == 2);
    CHECK(!fdps_session_move_cursor(&session, -1, 0));
    CHECK(fdps_session_actor_at(&session, 1, 0) == &session.active.snapshot.actors[1]);
    CHECK(fdps_session_actor_at(&session, 2, 3) == &session.active.snapshot.actors[0]);
    CHECK(!fdps_session_actor_at(&session, 0, 1) && !fdps_session_actor_at(&session, 0, 4));
    const fdps_saved_cell *cursor = &session.active.snapshot.header.cursor;
    CHECK(fdps_session_focus_actor(&session, false) && cursor->x == 1 && cursor->y == 0);
    CHECK(fdps_session_focus_actor(&session, true) && cursor->x == 2 && cursor->y == 3);
    /* 此单位在 DTL 内，底层 MPL 以外仍可定位。 */
    CHECK(!fdps_session_can_begin_route(&session) && !fdps_session_begin_route(&session));
    CHECK(fdps_session_focus_actor(&session, false) && cursor->x == 1 && cursor->y == 0);
    expected.header.cursor.x = 1;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 1, 2));
    CHECK(fdps_session_route_cells(&session, NULL) == 4);
    CHECK(fdps_session_cursor(&session).x == 2 && fdps_session_cursor(&session).y == 2);

    size_t size;
    void *manual_bytes = SDL_LoadFile("manual.sav", &size);
    CHECK(manual_bytes);
    bool copied = SDL_SaveFile("session-output.sav", manual_bytes, size);
    SDL_free(manual_bytes);
    CHECK(copied);
    CHECK(fdps_session_save(&session, "cd2/session-protected.sav", 0) == FD2_REPLACE_FAILED);
    CHECK(!SDL_GetPathInfo("cd2/session-protected.sav", NULL));
    CHECK(fdps_session_save(&session, "replacement CD2/session-protected.sav", 0) == FD2_REPLACE_FAILED);
    CHECK(!SDL_GetPathInfo("replacement CD2/session-protected.sav", NULL));
    CHECK(fdps_session_save(&session, "session-output.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_save_load_active("session-output.sav", &candidate));
    CHECK(memcmp(&candidate, &expected, sizeof(expected)) == 0);

    fdps_manual_slot original_slot;
    CHECK(fdps_save_load_manual("manual.sav", 3, &original_slot));
    CHECK(fdps_session_begin_load(&session, "session-output.sav", 3) && session.pending_slot == 3);
    CHECK(fdps_session_commit(&session, release_disc, &release) == FDPS_DISC_OK);
    CHECK(session.loaded_slot == 3 && !session.active.detail.cells && release.calls == 2);
    CHECK(!session.route);
    CHECK(!fdps_session_actor_at(&session, 1, 0) && !fdps_session_focus_actor(&session, true));
    CHECK(memcmp(&session.manual, &original_slot, sizeof(original_slot)) == 0);
    CHECK(!fdps_session_can_save(&session, 0) && fdps_session_can_save(&session, 1));
    CHECK(fdps_session_save(&session, "session-output.sav", 1) == FD2_REPLACE_OK);
    fdps_manual_slot saved_slot;
    CHECK(fdps_save_load_manual("session-output.sav", 1, &saved_slot));
    CHECK(memcmp(&saved_slot, &original_slot, sizeof(saved_slot)) == 0);
    CHECK(fdps_save_load_active("session-output.sav", &candidate));
    CHECK(memcmp(&candidate, &expected, sizeof(expected)) == 0);
    fdps_session_close(&session);
    CHECK(session.disc == &disc && !fdps_session_can_save(&session, 1) && disc.active == 2);
    fdps_disc_close(&disc);
    return 0;
}

static int check_route_bounds(void) {
    enum { WIDTH = 257, HEIGHT = 257 };
    fdps_session session = {0};
    session.active.detail = (fdps_resume_detail){WIDTH, HEIGHT, SDL_calloc(WIDTH * HEIGHT, 1)};
    fdps_resume_layer *base = &session.active.layers[0];
    *base = (fdps_resume_layer){.width = WIDTH, .height = HEIGHT, .tiles = SDL_calloc(WIDTH * HEIGHT, sizeof(*base->tiles))};
    session.active.layer_count = 1;
    CHECK(session.active.detail.cells && base->tiles);
    session.active.snapshot.header.actor_count = 3;
    fdps_saved_unit *actors = session.active.snapshot.actors;
    actors[1].cell = (fdps_saved_cell){1, 0};
    actors[2].cell = (fdps_saved_cell){0, 1};
    actors[1].side = actors[2].side = 1;
    CHECK(fdps_session_begin_route(&session));
    CHECK(fdps_session_move_cursor(&session, 2, 2));
    CHECK(fdps_session_route_cells(&session, NULL) == 0);
    CHECK(!fdps_session_route_reachable(&session, 2, 2) && fdps_session_route_reachable(&session, 0, 0));
    fdps_session_cancel_route(&session);
    CHECK(fdps_session_cursor(&session).x == 0 && fdps_session_cursor(&session).y == 0);

    /* 底层只有一行，不能从 DTL 边缘绕过中间的占用格。 */
    base->height = 1;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 2, 0));
    CHECK(!fdps_session_route_reachable(&session, 2, 0) && fdps_session_route_cells(&session, NULL) == 0);
    fdps_session_cancel_route(&session);
    base->height = HEIGHT;

    actors[1].flags = actors[2].flags = 1;
    CHECK(fdps_session_begin_route(&session));
    CHECK(fdps_session_move_cursor(&session, 255, 255));
    const fdps_saved_cell *cells;
    CHECK(fdps_session_route_cells(&session, &cells) == 511);
    CHECK(cells[0].x == 255 && cells[0].y == 255 && cells[510].x == 0 && cells[510].y == 0);
    CHECK(fdps_session_route_reachable(&session, 255, 255));
    CHECK(!fdps_session_route_reachable(&session, 256, 255) && !fdps_session_route_reachable(&session, 255, 256));
    CHECK(!fdps_session_move_cursor(&session, 1, 0) && !fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_route_cells(&session, NULL) == 511);
    fdps_session_close(&session);
    CHECK(!session.route && !session.active.detail.cells);
    return 0;
}

static int check_weighted_route(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "weighted-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "stage17.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_resume_state *scene = &session.active;
    CHECK(scene->has_movement_costs && scene->movement_costs[0][1] == 2 && scene->movement_costs[1][1] == 5);
    fdps_resume_layer *base = &scene->layers[0];
    CHECK(base->width == 3 && base->height == 3);
    memset(base->tiles, 0, 9 * sizeof(*base->tiles));
    base->tiles[1] = 1;
    fdps_active_snapshot *snapshot = &scene->snapshot;
    snapshot->header.cursor = (fdps_saved_cell){0, 0};
    fdps_saved_unit *actor = &snapshot->actors[0];
    actor->cell = snapshot->header.cursor;
    actor->flags = 0;
    actor->class_id = 1;
    actor->movement_points = 6;
    snapshot->actors[1].flags = FDPS_SAVED_UNIT_ABSENT;
    const fdps_active_snapshot before = *snapshot;

    unsigned cost, budget;
    CHECK(fdps_session_begin_route(&session));
    CHECK(fdps_session_route_movement(&session, &cost, &budget) && cost == 0 && budget == 6);
    CHECK(fdps_session_route_reachable(&session, 1, 0));
    CHECK(fdps_session_move_cursor(&session, 2, 0));
    const fdps_saved_cell *route;
    const fdps_saved_cell detour[] = {{2, 0}, {2, 1}, {1, 1}, {0, 1}, {0, 0}};
    CHECK(fdps_session_route_cells(&session, &route) == SDL_arraysize(detour));
    CHECK(memcmp(route, detour, sizeof(detour)) == 0);
    CHECK(fdps_session_route_movement(&session, &cost, &budget) && cost == 4 && budget == 6);
    CHECK(fdps_session_move_cursor(&session, 1, 0) && fdps_session_route_cells(&session, NULL) == 0);
    CHECK(!fdps_session_route_movement(&session, &cost, &budget) && cost == 4 && budget == 6);
    fdps_session_cancel_route(&session);
    CHECK(memcmp(snapshot, &before, sizeof(before)) == 0);

    actor->movement_points = 3;
    CHECK(fdps_session_begin_route(&session));
    CHECK(!fdps_session_route_reachable(&session, 1, 0) && !fdps_session_route_reachable(&session, 2, 0));
    CHECK(fdps_session_move_cursor(&session, 2, 1));
    CHECK(fdps_session_route_movement(&session, &cost, &budget) && cost == 3 && budget == 3);
    fdps_session_cancel_route(&session);
    actor->movement_points = 255;
    base->attributes[1].bytes_1_3[1] = 2;
    CHECK(fdps_session_begin_route(&session) && !fdps_session_route_reachable(&session, 1, 0));
    fdps_session_cancel_route(&session);
    base->attributes[1].bytes_1_3[1] = FDPS_MOVEMENT_TERRAIN_COUNT;
    CHECK(fdps_session_begin_route(&session) && !fdps_session_route_reachable(&session, 1, 0));
    fdps_session_cancel_route(&session);
    actor->movement_points = 0;
    scene->movement_costs[1][0] = 0;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 2, 0));
    CHECK(fdps_session_route_cells(&session, &route) == SDL_arraysize(detour));
    CHECK(fdps_session_route_movement(&session, &cost, &budget) && cost == 0 && budget == 0);
    fdps_session_cancel_route(&session);
    actor->class_id = FDPS_MOVEMENT_CLASS_COUNT;
    CHECK(!fdps_session_can_begin_route(&session) && !fdps_session_begin_route(&session) && !session.route);
    CHECK(strstr(SDL_GetError(), "has no PROMAP movement row"));

    fdps_session_close(&session);
    fdps_disc_close(&disc);
    return 0;
}

static int check_scene_actions(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "weighted-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "stage17.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actor = &snapshot->actors[0];
    fdps_saved_unit *other = &snapshot->actors[1];
    actor->cell = snapshot->header.cursor = (fdps_saved_cell){0, 0};
    actor->flags = 0x10;
    actor->side = 2;
    actor->class_id = 0;
    actor->action_lock = 0;
    actor->movement_points = 3;
    other->cell = (fdps_saved_cell){1, 0};
    other->flags = FDPS_SAVED_UNIT_ABSENT | FDPS_SAVED_UNIT_ACTED | 0x20;
    other->side = 0;
    fdps_active_snapshot expected = *snapshot;
    CHECK(!fdps_session_round_ready(&session));

    CHECK(fdps_session_begin_route(&session));
    CHECK(fdps_session_move_cursor(&session, 2, 2));
    CHECK(!fdps_session_can_commit_wait(&session) && !fdps_session_commit_wait(&session));
    CHECK(!fdps_session_finish_round(&session, 17, 5));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_cancel_route(&session);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);

    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 1, 0));
    CHECK(fdps_session_can_commit_wait(&session));
    other->flags = expected.actors[1].flags &= (uint8_t)~FDPS_SAVED_UNIT_ABSENT;
    CHECK(!fdps_session_commit_wait(&session) && strstr(SDL_GetError(), "route changed"));
    CHECK(session.route && fdps_session_cursor(&session).x == 1);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    other->flags = expected.actors[1].flags |= FDPS_SAVED_UNIT_ABSENT;
    CHECK(fdps_session_begin_load(&session, "stage18.sav", 0));
    CHECK(!fdps_session_commit_wait(&session) && !fdps_session_finish_round(&session, 17, 5));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_cancel(&session);

    CHECK(fdps_session_commit_wait(&session) && !session.route);
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){1, 0};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_round_ready(&session));
    CHECK(!fdps_session_can_save(&session, 0));
    CHECK(fdps_session_save(&session, "committed-action.sav", 0) == FD2_REPLACE_FAILED);
    CHECK(!SDL_GetPathInfo("committed-action.sav", NULL));
    CHECK(fdps_session_begin_route(&session));
    CHECK(!fdps_session_round_ready(&session));
    CHECK(!fdps_session_can_commit_wait(&session) && !fdps_session_commit_wait(&session));
    fdps_session_cancel_route(&session);

    other->flags = 0x20;
    CHECK(!fdps_session_round_ready(&session));
    other->flags |= FDPS_SAVED_UNIT_ACTED;
    CHECK(fdps_session_round_ready(&session));
    actor->side = 1;
    CHECK(!fdps_session_round_ready(&session));
    actor->side = expected.actors[0].side;
    other->flags = expected.actors[1].flags;
    CHECK(fdps_session_begin_load(&session, "stage18.sav", 0));
    CHECK(!fdps_session_round_ready(&session));
    fdps_session_cancel(&session);
    CHECK(fdps_session_round_ready(&session));
    CHECK(!fdps_session_finish_round(&session, 18, 5) && !fdps_session_finish_round(&session, 17, 4));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_finish_round(&session, 17, 5));
    expected.header.turn = 6;
    expected.actors[0].flags = 0x10;
    expected.actors[1].flags = FDPS_SAVED_UNIT_ABSENT | 0x20;
    CHECK(!fdps_session_finish_round(&session, 17, 5));
    CHECK(!fdps_session_round_ready(&session));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_save(&session, "committed-action.sav", 0) == FD2_REPLACE_OK);
    fdps_active_snapshot readback;
    CHECK(fdps_save_load_active("committed-action.sav", &readback));
    CHECK(memcmp(&readback, &expected, sizeof(readback)) == 0);

    session.active.has_movement_costs = false;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, -1, 0));
    CHECK(!fdps_session_can_commit_wait(&session) && !fdps_session_commit_wait(&session));
    CHECK(fdps_session_move_cursor(&session, 1, 0));
    actor->action_lock = expected.actors[0].action_lock = 1;
    CHECK(!fdps_session_can_commit_wait(&session) && !fdps_session_commit_wait(&session));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    actor->action_lock = expected.actors[0].action_lock = 0;
    actor->side = expected.actors[0].side = 1;
    CHECK(!fdps_session_can_commit_wait(&session) && !fdps_session_commit_wait(&session));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    actor->side = expected.actors[0].side = 2;
    CHECK(fdps_session_commit_wait(&session));
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    snapshot->header.turn = expected.header.turn = UINT8_MAX;
    CHECK(!fdps_session_finish_round(&session, 17, UINT8_MAX));
    CHECK(!fdps_session_round_ready(&session));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);

    fdps_session_close(&session);
    fdps_disc_close(&disc);
    return 0;
}

static int check_scene_targets(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actor = &snapshot->actors[0];
    fdps_active_snapshot before = *snapshot;
    fdps_weapon_range weapon = {0};
    CHECK(fdps_resume_weapon_range(&disc, actor, &weapon) == FDPS_WEAPON_RANGE_OK);
    CHECK(weapon.minimum == 1 && weapon.maximum == 2);

    CHECK(fdps_session_begin_route(&session));
    CHECK(!fdps_session_begin_targets(&session) && strstr(SDL_GetError(), "No targets"));
    CHECK(fdps_session_move_cursor(&session, 0, 1) && fdps_session_begin_targets(&session));
    CHECK(fdps_session_target_count(&session) == 2);
    CHECK(fdps_session_target_cell(&session, 2, 1) && fdps_session_target_cell(&session, 1, 2));
    CHECK(!fdps_session_select_target(&session, 0, 2) && !fdps_session_select_target(&session, 1, 1));
    const fdps_saved_unit *attacker = NULL, *target = NULL;
    CHECK(fdps_session_target_pair(&session, &attacker, &target));
    CHECK(attacker == actor && target == &snapshot->actors[1]);
    CHECK(fdps_session_cursor(&session).x == 2 && fdps_session_cursor(&session).y == 1);
    fdps_attack_animation preview;
    CHECK(fdps_session_prepare_attack_preview(&session, &preview));
    CHECK(preview.attacker_icon == 7 && preview.defender_icon == 8 && preview.counter);
    snapshot->actors[1].items[0].flags = 0;
    CHECK(fdps_resume_weapon_range(&disc, target, &weapon) == FDPS_WEAPON_RANGE_NONE);
    CHECK(fdps_session_prepare_attack_preview(&session, &preview) && !preview.counter);
    snapshot->actors[1].items[0] = before.actors[1].items[0];
    CHECK(fdps_session_focus_target(&session, true) && fdps_session_target_pair(&session, NULL, &target));
    CHECK(target == &snapshot->actors[2]);
    CHECK(fdps_session_prepare_attack_preview(&session, &preview));
    CHECK(preview.attacker_icon == 7 && preview.defender_icon == 9 && preview.counter);
    snapshot->actors[2].items[0].id = 3;
    CHECK(fdps_session_prepare_attack_preview(&session, &preview) && !preview.counter);
    snapshot->actors[2].items[0].id = UINT8_MAX;
    CHECK(!fdps_session_prepare_attack_preview(&session, &preview) && strstr(SDL_GetError(), "Invalid equipped item"));
    CHECK(preview.attacker_icon == 7 && preview.defender_icon == 9 && !preview.counter);
    snapshot->actors[2].items[0] = before.actors[2].items[0];
    CHECK(fdps_session_select_target(&session, 2, 1));
    CHECK(!fdps_session_move_cursor(&session, 1, 0) && !fdps_session_commit_wait(&session));
    CHECK(memcmp(snapshot, &before, sizeof(before)) == 0);
    CHECK(fdps_session_save(&session, "target-readback.sav", 0) == FD2_REPLACE_OK);
    fdps_active_snapshot saved;
    CHECK(fdps_save_load_active("target-readback.sav", &saved));
    CHECK(memcmp(&saved, &before, sizeof(before)) == 0);

    CHECK(fdps_session_begin_load(&session, "stage18.sav", 0));
    CHECK(!fdps_session_target_pair(&session, &attacker, &target) && target == &snapshot->actors[2]);
    CHECK(!fdps_session_focus_target(&session, false));
    fdps_session_cancel(&session);
    CHECK(fdps_session_target_pair(&session, NULL, &target) && target == &snapshot->actors[1]);
    fdps_session_cancel_targets(&session);
    CHECK(!fdps_session_target_count(&session) && fdps_session_can_commit_wait(&session));
    CHECK(fdps_session_cursor(&session).x == 0 && fdps_session_cursor(&session).y == 1);

    session.active.attack_costs[1] = 3;
    CHECK(fdps_session_begin_targets(&session) && fdps_session_target_count(&session) == 1);
    CHECK(fdps_session_target_pair(&session, NULL, &target) && target == &snapshot->actors[2]);
    fdps_session_cancel_targets(&session);
    session.active.attack_costs[1] = 1;
    snapshot->actors[4].flags &= (uint8_t)~FDPS_SAVED_UNIT_ABSENT;
    actor->items[2].id = 2;
    CHECK(fdps_session_begin_targets(&session) && fdps_session_target_count(&session) == 2);
    CHECK(!fdps_session_target_cell(&session, 0, 2));
    fdps_session_cancel_targets(&session);
    actor->items[2].flags = 0;
    CHECK(fdps_session_begin_targets(&session) && fdps_session_target_count(&session) == 2);
    CHECK(fdps_session_target_cell(&session, 0, 2) && !fdps_session_target_cell(&session, 1, 2));
    fdps_session_cancel_targets(&session);

    actor->items[2] = (fdps_saved_item){FDPS_SAVED_ITEM_EQUIPPED, 255};
    CHECK(!fdps_session_begin_targets(&session) && strstr(SDL_GetError(), "Invalid equipped item"));
    CHECK(weapon.minimum == 1 && weapon.maximum == 2);
    actor->items[2].id = 4;
    CHECK(fdps_resume_weapon_range(&disc, actor, &weapon) == FDPS_WEAPON_RANGE_ERROR);
    CHECK(strstr(SDL_GetError(), "Invalid range"));
    CHECK(weapon.minimum == 1 && weapon.maximum == 2 && !fdps_session_target_count(&session));
    actor->items[2] = before.actors[0].items[2];
    snapshot->actors[4].flags = before.actors[4].flags;
    CHECK(memcmp(snapshot, &before, sizeof(before)) == 0);
    CHECK(fdps_session_begin_targets(&session) && fdps_session_begin_load(&session, "stage18.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!session.route && disc.active == 2 && snapshot->header.stage == 18);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    return 0;
}

typedef struct {
    fdps_attack_damage damage;
    unsigned calls;
    bool reject;
} attack_fixture;

static bool resolve_fixture_attack(const fdps_saved_unit *attacker, fdps_saved_cell landing,
                                   const fdps_saved_unit *defender, fdps_attack_damage *damage, void *userdata) {
    attack_fixture *fixture = userdata;
    ++fixture->calls;
    if (attacker->icon_id != 7 || attacker->cell.x != 0 || attacker->cell.y != 0 || landing.x != 0 || landing.y != 1 ||
        defender->icon_id != 8 || fdps_save_unit_hp(attacker) != 600 || fdps_save_unit_hp(defender) != 360)
        return SDL_SetError("Unexpected fixture attack inputs");
    if (fixture->reject) return SDL_SetError("Fixture resolver failed");
    *damage = fixture->damage;
    return true;
}

static int check_scene_attack_commit(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const fdps_active_snapshot initial = *snapshot;
    attack_fixture fixture = {0};
    fdps_attack_animation animation = {123, 45, true};
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_targets(&session));
    fdps_session_cancel_targets(&session);
    CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation) && !fixture.calls);
    CHECK(fdps_session_begin_targets(&session));
    CHECK(fdps_session_begin_load(&session, "stage18.sav", 0));
    CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation) && !fixture.calls);
    fdps_session_cancel(&session);

    snapshot->actors[3].cell = (fdps_saved_cell){0, 1};
    CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation) && !fixture.calls);
    CHECK(strstr(SDL_GetError(), "route changed"));
    snapshot->actors[3].cell = initial.actors[3].cell;
    snapshot->actors[1].cell = (fdps_saved_cell){2, 0};
    CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation) && !fixture.calls);
    CHECK(strstr(SDL_GetError(), "no longer in range"));
    snapshot->actors[1].cell = initial.actors[1].cell;
    fixture.reject = true;
    CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation) && fixture.calls == 1);
    CHECK(strstr(SDL_GetError(), "resolver failed"));
    fixture.reject = false;
    fixture.damage = (fdps_attack_damage){.strike = UINT16_MAX, .counter = 1};
    CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation) && fixture.calls == 2);
    CHECK(strstr(SDL_GetError(), "cannot counterattack"));
    fixture.damage = (fdps_attack_damage){.strike = 360, .countered = true};
    CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation) && fixture.calls == 3);
    CHECK(strstr(SDL_GetError(), "cannot counterattack"));
    CHECK(animation.attacker_icon == 123 && animation.defender_icon == 45 && animation.counter);
    CHECK(memcmp(snapshot, &initial, sizeof(initial)) == 0 && fdps_session_target_count(&session) == 2);

    const struct {
        fdps_attack_damage damage;
        uint16_t attacker_hp, defender_hp;
        uint8_t attacker_flags, defender_flags;
        bool counter;
    } cases[] = {
        {{.strike = 250, .counter = 24}, 576, 110, 0x90, 0x20, true},
        {{.strike = UINT16_MAX}, 600, 0, 0x90, 0x21, false},
        {{.strike = 30, .counter = UINT16_MAX, .countered = true}, 0, 330, 0x91, 0x20, true},
        {{.countered = true}, 600, 360, 0x90, 0x20, true},
        {{0}, 600, 360, 0x90, 0x20, false}
    };
    for (size_t i = 0; i < SDL_arraysize(cases); ++i) {
        if (i) {
            CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
            CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
            CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
            CHECK(fdps_session_begin_targets(&session));
        }
        fixture.damage = cases[i].damage;
        fixture.calls = 0;
        fdps_attack_animation preview;
        CHECK(fdps_session_prepare_attack_preview(&session, &preview) && preview.counter);
        CHECK(fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation));
        CHECK(fixture.calls == 1 && !session.route);
        CHECK(animation.attacker_icon == 7 && animation.defender_icon == 8 && animation.counter == cases[i].counter);
        fdps_active_snapshot expected = initial;
        expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
        expected.actors[0].flags = cases[i].attacker_flags;
        expected.actors[1].flags = cases[i].defender_flags;
        expected.actors[0].hp_le[0] = (uint8_t)cases[i].attacker_hp;
        expected.actors[0].hp_le[1] = (uint8_t)(cases[i].attacker_hp >> 8);
        expected.actors[1].hp_le[0] = (uint8_t)cases[i].defender_hp;
        expected.actors[1].hp_le[1] = (uint8_t)(cases[i].defender_hp >> 8);
        CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation) && fixture.calls == 1);
        CHECK(animation.attacker_icon == 7 && animation.defender_icon == 8 && animation.counter == cases[i].counter);
        CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
        CHECK((fdps_session_actor_at(&session, 0, 1) != NULL) == (cases[i].attacker_hp != 0));
        CHECK((fdps_session_actor_at(&session, 2, 1) != NULL) == (cases[i].defender_hp != 0));
        CHECK(fdps_session_can_save(&session, 0) == (cases[i].attacker_hp == 0));
        if (!i) {
            CHECK(fdps_session_save(&session, "attack-result.sav", 0) == FD2_REPLACE_FAILED);
            CHECK(fdps_session_finish_round(&session, 17, 5));
            expected.header.turn = 6;
            expected.actors[0].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
            CHECK(fdps_session_save(&session, "attack-result.sav", 0) == FD2_REPLACE_OK);
            fdps_active_snapshot saved;
            CHECK(fdps_save_load_active("attack-result.sav", &saved));
            CHECK(memcmp(&saved, &expected, sizeof(saved)) == 0);
        }
    }

    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps attack commit: 5 outcomes, zero-damage counter and rejection, attack animation and save round-trip");
    return 0;
}

static bool resolve_fixture_enemy_attack(const fdps_saved_unit *attacker, fdps_saved_cell landing,
                                         const fdps_saved_unit *defender, fdps_attack_damage *damage, void *userdata) {
    attack_fixture *fixture = userdata;
    ++fixture->calls;
    if (attacker->icon_id != 8 || attacker->cell.x != 2 || attacker->cell.y != 1 || landing.x != 2 || landing.y != 0 ||
        defender->icon_id != 7 || fdps_save_unit_hp(attacker) != 360 || fdps_save_unit_hp(defender) != 600)
        return SDL_SetError("Unexpected fixture enemy attack inputs");
    if (fixture->reject) return SDL_SetError("Fixture enemy resolver failed");
    *damage = fixture->damage;
    return true;
}

static int check_enemy_actions(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_active_snapshot expected = *snapshot;
    fdps_enemy_action order = {.stage = 17, .turn = 5, .actor = 1, .landing = {2, 0}, .target = 0};
    fdps_attack_animation animation = {42, 44, false};
    attack_fixture fixture = {.damage = {.strike = 28, .countered = true}, .reject = true};

    CHECK(fdps_session_begin_load(&session, "stage18.sav", 0));
    CHECK(!fdps_session_commit_enemy_action(&session, &order, resolve_fixture_enemy_attack, &fixture, &animation));
    CHECK(session.pending && disc.active == 1);
    fdps_session_cancel(&session);
    CHECK(fdps_session_begin_route(&session));
    const fdps_scene_route *route = session.route;
    CHECK(!fdps_session_commit_enemy_action(&session, &order, resolve_fixture_enemy_attack, &fixture, &animation));
    CHECK(session.route == route);
    fdps_session_cancel_route(&session);
    fdps_enemy_action invalid = order;
    invalid.target = 2;
    CHECK(!fdps_session_commit_enemy_action(&session, &invalid, resolve_fixture_enemy_attack, &fixture, &animation));
    invalid = order;
    invalid.landing = (fdps_saved_cell){1, 1};
    CHECK(!fdps_session_commit_enemy_action(&session, &invalid, resolve_fixture_enemy_attack, &fixture, &animation));
    invalid.landing = (fdps_saved_cell){2, 1};
    CHECK(!fdps_session_commit_enemy_action(&session, &invalid, resolve_fixture_enemy_attack, &fixture, &animation));
    CHECK(!fixture.calls && !session.route && memcmp(snapshot, &expected, sizeof(expected)) == 0);

    CHECK(!fdps_session_commit_enemy_action(&session, &order, resolve_fixture_enemy_attack, &fixture, &animation));
    CHECK(fixture.calls == 1 && !session.route && memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(animation.attacker_icon == 42 && animation.defender_icon == 44 && !animation.counter);
    fixture.reject = false;
    CHECK(fdps_session_commit_enemy_action(&session, &order, resolve_fixture_enemy_attack, &fixture, &animation));
    CHECK(fixture.calls == 2 && !session.route);
    CHECK(animation.attacker_icon == 8 && animation.defender_icon == 7 && animation.counter);
    expected.actors[1].cell = (fdps_saved_cell){2, 0};
    expected.actors[1].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_hp(&expected.actors[0], 572);
    CHECK(!fdps_session_commit_enemy_action(&session, &order, resolve_fixture_enemy_attack, &fixture, &animation));
    CHECK(fixture.calls == 2 && memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(!fdps_session_can_save(&session, 0) && !fdps_session_round_ready(&session));

    const fdps_enemy_action wait = {.stage = 17, .turn = 5, .actor = 2, .landing = {2, 2}, .target = FDPS_ACTION_WAIT};
    CHECK(fdps_session_commit_enemy_action(&session, &wait, NULL, NULL, &animation));
    CHECK(animation.attacker_icon == 8 && animation.defender_icon == 7 && animation.counter);
    expected.actors[2].cell = wait.landing;
    expected.actors[2].flags |= FDPS_SAVED_UNIT_ACTED;
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_begin_route(&session) && fdps_session_commit_wait(&session));
    snapshot->actors[3].flags |= FDPS_SAVED_UNIT_ACTED;
    CHECK(fdps_session_round_ready(&session) && fdps_session_finish_round(&session, 17, 5));
    expected.header.turn = 6;
    expected.actors[1].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    expected.actors[2].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(!fdps_session_commit_enemy_action(&session, &order, resolve_fixture_enemy_attack, &fixture, &animation));
    CHECK(fixture.calls == 2 && !session.route && memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_save(&session, "enemy-action.sav", 0) == FD2_REPLACE_OK);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps enemy actions: stale orders, occupied landing, range, attack, wait and round save");
    return 0;
}

static int check_configured_enemy_actions(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_enemy_action order = {.actor = 91};
    CHECK(!fdps_session_prepare_enemy_action(&session, FDPS_ENEMY_GUARD, &order) && order.actor == 91);
    CHECK(fdps_session_begin_route(&session));
    CHECK(fdps_session_move_cursor(&session, 0, 1) && fdps_session_commit_wait(&session));
    snapshot->actors[1].action_lock = 1;
    CHECK(fdps_session_configured_round_ready(&session, true));
    CHECK(!fdps_session_configured_round_ready(&session, false));

    fdps_active_snapshot expected = *snapshot;
    CHECK(fdps_session_prepare_enemy_action(&session, FDPS_ENEMY_GUARD, &order));
    CHECK(order.stage == 17 && order.turn == 5 && order.actor == 2 && order.target == 0);
    CHECK(order.landing.x == 1 && order.landing.y == 2);
    CHECK(!session.route && memcmp(snapshot, &expected, sizeof(expected)) == 0);

    snapshot->actors[0].cell = (fdps_saved_cell){0, 0};
    CHECK(fdps_session_prepare_enemy_action(&session, FDPS_ENEMY_GUARD, &order) && order.target == FDPS_ACTION_WAIT);
    *snapshot = expected;
    memset(snapshot->actors[2].items, 0, sizeof(snapshot->actors[2].items));
    CHECK(fdps_session_prepare_enemy_action(&session, FDPS_ENEMY_GUARD, &order) && order.target == FDPS_ACTION_WAIT);
    *snapshot = expected;
    snapshot->actors[2].items[0].id = 255;
    order.actor = 91;
    CHECK(!fdps_session_prepare_enemy_action(&session, FDPS_ENEMY_GUARD, &order) && order.actor == 91);
    *snapshot = expected;

    CHECK(fdps_session_prepare_enemy_action(&session, FDPS_ENEMY_WAIT, &order) && order.target == FDPS_ACTION_WAIT);
    CHECK(fdps_session_commit_enemy_action(&session, &order, NULL, NULL, NULL));
    expected.actors[2].flags |= FDPS_SAVED_UNIT_ACTED;
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_configured_round_ready(&session, false) && !fdps_session_round_ready(&session));
    CHECK(!fdps_session_prepare_enemy_action(&session, FDPS_ENEMY_WAIT, &order));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps configured enemies: guard range, wait, resource error, passive units and acted gate passed");
    return 0;
}

static int check_enemy_pursuit(void) {
    fdps_battle_config config = {0};
    CHECK(!fdps_battle_config_read(&config, "[battle.17]\nenemy=pursue", 17, 22, false));
    CHECK(strstr(SDL_GetError(), "enemy = pursue requires strike"));
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nenemy=PuRsUe\nstrike=28", 17, 22, false));
    CHECK(config.enemy == FDPS_ENEMY_PURSUE && config.strike == 28);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(fdps_session_begin_route(&session) && fdps_session_commit_wait(&session));
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *enemy = &snapshot->actors[1];
    enemy->cell = (fdps_saved_cell){2, 2};
    snapshot->actors[2].flags |= FDPS_SAVED_UNIT_ABSENT;
    snapshot->actors[3].flags |= FDPS_SAVED_UNIT_ABSENT;

    const struct {
        uint8_t points, terrain_cost;
        fdps_saved_cell landing;
        int target;
    } cases[] = {
        {0, 1, {2, 2}, FDPS_ACTION_WAIT},
        {1, 1, {2, 1}, FDPS_ACTION_WAIT},
        {1, 2, {1, 2}, FDPS_ACTION_WAIT},
        {3, 1, {2, 0}, 0},
        {3, UINT8_MAX, {1, 1}, 0},
    };
    fdps_enemy_action order;
    for (size_t i = 0; i < SDL_arraysize(cases); ++i) {
        enemy->movement_points = cases[i].points;
        session.active.movement_costs[enemy->class_id][1] = cases[i].terrain_cost;
        const fdps_active_snapshot before = *snapshot;
        CHECK(fdps_session_prepare_enemy_action(&session, config.enemy, &order));
        CHECK(order.stage == 17 && order.turn == 5 && order.actor == 1 && order.target == cases[i].target);
        CHECK(order.landing.x == cases[i].landing.x && order.landing.y == cases[i].landing.y);
        CHECK(!session.route && memcmp(snapshot, &before, sizeof(before)) == 0);
    }

    fdps_active_snapshot expected = *snapshot;
    CHECK(fdps_session_commit_enemy_action(&session, &order, fdps_battle_config_attack, &config, NULL));
    expected.actors[1].cell = (fdps_saved_cell){1, 1};
    expected.actors[1].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_hp(&expected.actors[0], 572);
    CHECK(!fdps_session_commit_enemy_action(&session, &order, fdps_battle_config_attack, &config, NULL));
    CHECK(!fdps_session_prepare_enemy_action(&session, config.enemy, &order));
    CHECK(!session.route && memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_configured_round_ready(&session, false));
    CHECK(fdps_session_finish_round(&session, 17, 5));
    expected.header.turn = 6;
    expected.actors[0].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    expected.actors[1].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps enemy pursuit: 5 movement cases, range, single commit and round transition passed");
    return 0;
}

static int check_configured_spell(void) {
    const char *invalid[] = {
        "[battle.17]\nspell=0,2,400", "[battle.17]\nspell=272,0,400",
        "[battle.17]\nspell=272,256,400", "[battle.17]\nspell=272,2,65536",
        "[battle.17]\nspell=272,2", "[battle.17]\nspell=272,2,400,",
        "[battle.17]\nspell=272,2,400,0", "[battle.17]\nspell=272,2,400,256",
        "[battle.17]\nspell=272,2,400,1,1",
        "[battle.17]\nspell=heal4,2,60", "[battle.17]\nspell=heal 4,2,0",
        "[battle.17]\nspell=recover4,2,0,20", "[battle.17]\nspell=recover 0,2,0,20",
        "[battle.17]\nspell=recover 4,0,0,20", "[battle.17]\nspell=recover 4,2,0,0",
        "[battle.17]\nspell=recover 4,2,60", "[battle.17]\nspell=recover 4,2,60,65536",
        "[battle.17]\nspell=recover 4,2,60,-1", "[battle.17]\nspell=recover 4,2,60,1,0",
        "[battle.17]\nspell=recover 4,2,60,1,256", "[battle.17]\nspell=recover 4,2,60,1,1,1",
        "[battle.17]\nspell=hinder4,2", "[battle.17]\nspell=hinder 4", "[battle.17]\nspell=hinder 4,0",
        "[battle.17]\nspell=hinder 0,2", "[battle.17]\nspell=hinder 4,2,0", "[battle.17]\nspell=hinder 4,2,256",
        "[battle.17]\nspell=hinder 4,2,1,1",
        "[battle.17]\nspell=drain4,2,60,5", "[battle.17]\nspell=drain 4,2,0,0",
        "[battle.17]\nspell=drain 0,2,60,5", "[battle.17]\nspell=drain 4,0,60,5",
        "[battle.17]\nspell=drain 4,2,60", "[battle.17]\nspell=drain 4,2,60,65536",
        "[battle.17]\nspell=drain 4,2,-1,5", "[battle.17]\nspell=drain 4,2,60,5,0",
        "[battle.17]\nspell=drain 4,2,60,5,256", "[battle.17]\nspell=drain 4,2,60,5,2,1",
        "[battle.17]\nspell_animation=CAST.SAF", "[battle.17]\nspell=4,3,60\nspell_animation=",
        "[battle.17]\nspell=4,3,60\nspell_animation=TOO-LONG-NAME.SAF",
    };
    fdps_battle_config config = {0};
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        CHECK(!fdps_battle_config_read(&config, invalid[i], 17, 22, false));
        CHECK(!config.spell.mp_cost && !config.animation[0] && strstr(SDL_GetError(), "spell"));
    }
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell = 272 , 2 , 400", 17, 22, false));
    CHECK(config.spell.kind == FDPS_SPELL_DAMAGE && !config.spell.radius && config.spell.mp_cost == 272 &&
          config.spell.range == 2 && config.spell.amount == 400);
    CHECK(!config.animation[0]);
    const char *cues = "[battle.17]\nspell_animation=CAST.SAF\nspell=272,2,400\n[outro.17]\nanimation=OUTRO.SAF";
    CHECK(fdps_battle_config_read(&config, cues, 17, 22, true) && !strcmp(config.animation, "OUTRO.SAF"));
    CHECK(fdps_battle_config_read(&config, cues, 17, 22, false) && !strcmp(config.animation, "CAST.SAF"));

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *caster = &snapshot->actors[0];
    fdps_save_set_unit_mp(caster, 300);
    CHECK(((const uint8_t *)caster)[0x44] == 44 && ((const uint8_t *)caster)[0x45] == 1);
    const fdps_active_snapshot initial = *snapshot;

    CHECK(!fdps_session_begin_spell_targets(&session, config.spell));
    CHECK(fdps_session_begin_route(&session));
    CHECK(!fdps_session_begin_spell_targets(&session, config.spell) && strstr(SDL_GetError(), "range"));
    CHECK(fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, config.spell));
    CHECK(fdps_session_has_spell_targets(&session) && fdps_session_target_count(&session) == 2);
    CHECK(fdps_session_target_cell(&session, 2, 1) && fdps_session_target_cell(&session, 1, 2));
    CHECK(!fdps_session_target_cell(&session, 1, 1) && !fdps_session_target_cell(&session, 0, 2));
    CHECK(fdps_session_focus_target(&session, false) && fdps_session_cursor(&session).y == 2);
    fdps_session_cancel_targets(&session);
    CHECK(!fdps_session_has_spell_targets(&session) && !fdps_session_target_count(&session));
    CHECK(fdps_session_cursor(&session).x == 0 && fdps_session_cursor(&session).y == 1);
    CHECK(memcmp(snapshot, &initial, sizeof(initial)) == 0);
    CHECK(fdps_session_begin_targets(&session) && !fdps_session_commit_spell(&session));
    fdps_session_cancel_targets(&session);
    CHECK(fdps_session_begin_spell_targets(&session, config.spell));
    attack_fixture fixture = {0};
    CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, NULL) && !fixture.calls);

    fdps_save_set_unit_mp(caster, 271);
    fdps_active_snapshot changed = *snapshot;
    CHECK(!fdps_session_commit_spell(&session) && strstr(SDL_GetError(), "MP"));
    CHECK(fdps_session_has_spell_targets(&session) && memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = initial;
    snapshot->actors[1].cell = (fdps_saved_cell){2, 2};
    changed = *snapshot;
    CHECK(!fdps_session_commit_spell(&session) && strstr(SDL_GetError(), "range"));
    CHECK(fdps_session_has_spell_targets(&session) && memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = initial;

    CHECK(fdps_session_commit_spell(&session));
    fdps_active_snapshot expected = initial;
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], 28);
    fdps_save_set_unit_hp(&expected.actors[1], 0);
    expected.actors[1].flags |= FDPS_SAVED_UNIT_ABSENT;
    CHECK(!fdps_session_commit_spell(&session) && !session.route);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps configured spell: range, cancellation, rejection, MP debit and lethal commit passed");
    return 0;
}

static int check_numbered_spells(void) {
    static const char *invalid[] = {
        "spell.0=0,1,4,2,20", "spell.41=0,1,4,2,20", "spell.x=0,1,4,2,20",
        "spell.1=-2,1,4,2,20", "spell.1=40,1,4,2,20",
        "spell.1=0,-1,4,2,20", "spell.1=0,256,4,2,20",
        "spell.1=0,1,hinder 4,0", "spell.1=0,1,",
        "spell.1=0,1,4,2,20\nSpell.01=0,1,4,2,30",
        "spell=4,2,20\nspell.1=0,1,4,2,20",
        "spell_animation.1=CAST.SAF",
        "spell.1=0,1,4,2,20\nspell_animation.1=CAST.SAF\nspell_animation.1=CAST2.SAF",
        "spell.1=0,1,4,2,20\nspell_animation=CAST.SAF",
    };
    fdps_battle_config config;
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[128];
        SDL_snprintf(source, sizeof(source), "[battle.17]\n%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false));
        CHECK(!config.spell_count && !config.spells[0].spell.mp_cost && strstr(SDL_GetError(), "[battle.17]"));
    }
    const char *source =
        "[battle.17]\nspell_animation.1=CAST.SAF\nspell.40=-1,0,hinder 2,2\n"
        "spell.1=0,2,4,2,20\nspell.3=39,0,heal 4,2,60\n"
        "[battle.18]\nspell.5=-1,1,drain 4,2,30,2";
    CHECK(fdps_battle_config_read(&config, source, 18, 16, false));
    CHECK(config.spell_count == 1 && config.spells[4].spell.kind == FDPS_SPELL_DRAIN);
    fdps_battle_config_close(&config);
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false));
    CHECK(config.spell_count == 3 && !config.spell.mp_cost && !strcmp(config.spells[0].animation, "CAST.SAF"));
    const fdps_spell trained = config.spells[0].spell, other_class = config.spells[2].spell;
    const fdps_spell universal = config.spells[39].spell;
    CHECK(trained.requires_class && trained.class_id == 0 && trained.min_level == 2);
    CHECK(other_class.class_id == 39 && !other_class.min_level && !universal.requires_class);
    fdps_battle_config_close(&config);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *caster = &snapshot->actors[0];
    fdps_save_set_unit_mp(caster, 6);
    caster->level = 1;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_route_actor(&session) == caster);
    fdps_active_snapshot expected = *snapshot;
    CHECK(!fdps_spell_available(&trained, caster) && !fdps_spell_available(&other_class, caster));
    CHECK(!fdps_session_begin_spell_targets(&session, trained) && strstr(SDL_GetError(), "learned"));
    CHECK(!fdps_session_begin_spell_targets(&session, other_class) && !fdps_session_target_count(&session));
    CHECK(fdps_spell_available(&universal, caster) && fdps_session_begin_spell_targets(&session, universal));
    fdps_session_cancel_targets(&session);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)) && fdps_session_cursor(&session).y == 1);

    caster->level = 2;
    CHECK(fdps_spell_available(&trained, caster) && fdps_session_begin_spell_targets(&session, trained));
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].damage == 20);
    caster->class_id = 1;
    expected = *snapshot;
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &expected, sizeof(expected)));
    caster->class_id = 0;
    caster->level = 1;
    expected = *snapshot;
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &expected, sizeof(expected)));
    caster->level = 2;
    expected.actors[0].level = 2;
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], 2);
    fdps_save_set_unit_hp(&expected.actors[1], 340);
    CHECK(fdps_session_commit_spell(&session) && !memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(!fdps_session_route_actor(&session));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps numbered spells: section, slot and animation bindings, class/level gates, cancellation and stale commit passed");
    return 0;
}

static int check_table_spell_parameters(void) {
    static const char *invalid[] = {
        "spell=table,2,20", "spell.1=-1,0,table", "spell.1=-1,0,table,0,20",
        "spell.1=-1,0,tablefoo,2,20", "spell.1=-1,0,0,2,20", "spell.41=-1,0,table,2,20",
        "spell.1=-1,0,table,2,20\nspell.1=-1,0,4,2,20",
        "spell.1=-1,0,4,2,20\nspell.1=-1,0,table,2,20",
        "spell=4,table,20", "spell.1=-1,0,4,table,tablefoo", "spell.1=-1,0,4,tablefoo,20",
        "spell.1=-1,0,4,table", "spell.1=-1,0,hinder 4,table,",
        "spell=3,2,20,table", "spell.1=-1,0,revive 3,2,20,table", "spell.1=-1,0,3,2,20,tablefoo",
        "spell=heal 4,2,table", "spell.1=-1,0,heal 4,2,tablefoo", "spell.1=-1,0,revive 4,2,table",
        "spell.1=-1,0,drain 4,2,20,table", "spell.1=-1,0,recover 4,2,20,table",
    };
    fdps_battle_config config;
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[128];
        SDL_snprintf(source, sizeof(source), "[battle.17]\n%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false));
        CHECK(!config.spell_count && strstr(SDL_GetError(), "[battle.17]"));
    }

    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell.1=-1,0,4,table,table", 17, 22, false));
    CHECK(config.spells[0].hp_from_table && config.spells[0].spell.range_from_table);
    fdps_battle_config_close(&config);

    const char *source = "[battle.17]\nspell.1=0,0,TaBlE , tAbLe,20\nspell.2=-1,0,20,2,30\n"
                         "spell.3=-1,0,hinder 1,table\nspell.7=-1,0,heal 4,3,tAbLe\n"
                         "spell.40=-1,0,heal table,3,55,2\nspell_animation.40=CAST.SAF";
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false));
    CHECK(config.spell_count == 5 && config.spells[0].mp_from_table && !config.spells[1].mp_from_table &&
          config.spells[39].mp_from_table && !strcmp(config.spells[39].animation, "CAST.SAF"));
    CHECK(config.spells[6].hp_from_table && !config.spells[6].spell.amount);
    CHECK(config.spells[0].spell.range_from_table && !config.spells[0].spell.range &&
          !config.spells[1].spell.range_from_table && config.spells[2].spell.range_from_table && !config.spells[2].spell.range);
    CHECK(!config.spells[0].spell.mp_cost && config.spells[1].spell.mp_cost == 20 &&
          !config.spells[39].spell.mp_cost);

    fdps_disc disc = {0};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_battle_config_bind_spell_parameters(&config, &disc));
    CHECK(config.spells[0].spell.mp_cost == 4 && config.spells[1].spell.mp_cost == 20 &&
          config.spells[39].spell.mp_cost == 255);
    CHECK(config.spells[0].spell.range == 2 && config.spells[1].spell.range == 2 &&
          config.spells[2].spell.range == 15 && config.spells[2].spell.mp_cost == 1);
    CHECK(config.spells[39].spell.kind == FDPS_SPELL_RECOVER && config.spells[39].spell.range == 3 &&
          config.spells[39].spell.amount == 55 && config.spells[39].spell.radius == 2);
    CHECK(config.spells[6].spell.amount == 300 && config.spells[6].spell.mp_cost == 4 && config.spells[6].spell.range == 3);
    fdps_disc_close(&disc);

    static const struct { const char *root, *message; } rejected[] = {
        {"install", "invalid MAGICDAT.DAT in MISC.VFS"},
        {"short-magic", "invalid MAGICDAT.DAT in MISC.VFS"},
        {"zero-magic", "MAGICDAT.DAT record 39 has zero MP cost"},
        {"global-magic", "MAGICDAT.DAT record 2 has unsupported range code 0"},
        {"empty-line-magic", "MAGICDAT.DAT record 2 has unsupported range code 16"},
    };
    for (size_t i = 0; i < SDL_arraysize(rejected); ++i) {
        CHECK(fdps_disc_init(&disc, rejected[i].root, "cd1", "cd2") == 0);
        CHECK(!fdps_battle_config_bind_spell_parameters(&config, &disc));
        CHECK(strstr(SDL_GetError(), rejected[i].message));
        CHECK(config.spells[0].spell.mp_cost == 4 && config.spells[1].spell.mp_cost == 20 && config.spells[6].spell.amount == 300 &&
              config.spells[39].spell.mp_cost == 255 && config.spells[0].spell.range == 2 && config.spells[2].spell.range == 15);
        fdps_disc_close(&disc);
    }
    fdps_battle_config_close(&config);
    static const struct { unsigned slot, range; const char *value; } unsupported[] = {
        {5, 18, "heal 3,table,20"}, {5, 18, "3,table,20,1"},
        {6, 0, "heal 3,table,20"}, {6, 0, "3,table,20,1"},
    };
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    for (size_t i = 0; i < SDL_arraysize(unsupported); ++i) {
        char input[96];
        const unsigned slot = unsupported[i].slot;
        SDL_snprintf(input, sizeof(input), "[battle.17]\nspell.1=-1,0,table,table,20\nspell.%u=-1,0,%s",
                     slot, unsupported[i].value);
        CHECK(fdps_battle_config_read(&config, input, 17, 22, false));
        CHECK(!fdps_battle_config_bind_spell_parameters(&config, &disc));
        SDL_snprintf(input, sizeof(input), "MAGICDAT.DAT record %u has unsupported range code %u",
                     slot - 1, unsupported[i].range);
        CHECK(strstr(SDL_GetError(), input));
        CHECK(!config.spells[0].spell.range && !config.spells[0].spell.mp_cost &&
              !config.spells[slot - 1].spell.range && !config.spells[slot - 1].spell.landing_budget);
        fdps_battle_config_close(&config);
    }
    static const struct { unsigned slot; const char *value, *message; } invalid_areas[] = {
        {3, "3,table,20,table", "table area (budget 91, side mode 0)"},
        {5, "3,table,20,table", "range code 18 for a table area"},
        {6, "3,2,20,table", "range code 0 for a table area"},
        {7, "3,2,20,table", "table area (budget 0, side mode 1)"},
        {9, "heal 3,table,20,table", "table area (budget 2, side mode 4)"},
    };
    for (size_t i = 0; i < SDL_arraysize(invalid_areas); ++i) {
        char input[128];
        SDL_snprintf(input, sizeof(input), "[battle.17]\nspell.1=-1,0,table,table,20,table\nspell.%u=-1,0,%s",
                     invalid_areas[i].slot, invalid_areas[i].value);
        CHECK(fdps_battle_config_read(&config, input, 17, 22, false));
        CHECK(!fdps_battle_config_bind_spell_parameters(&config, &disc) && strstr(SDL_GetError(), invalid_areas[i].message));
        CHECK(!config.spells[0].spell.mp_cost && !config.spells[0].spell.range &&
              !fdps_spell_valid_range(&config.spells[0].spell));
        fdps_battle_config_close(&config);
    }
    const char *hp_only = "[battle.17]\nspell.7=-1,0,heal 2,3,table";
    CHECK(fdps_battle_config_read(&config, hp_only, 17, 22, false));
    CHECK(fdps_battle_config_bind_spell_parameters(&config, &disc) && config.spells[6].spell.amount == 300);
    fdps_battle_config_close(&config);
    for (unsigned slot = 8; slot <= 9; ++slot) {
        char input[128];
        SDL_snprintf(input, sizeof(input), "%s\nspell.%u=-1,0,recover 2,3,table,4", hp_only, slot);
        CHECK(fdps_battle_config_read(&config, input, 17, 22, false));
        CHECK(!fdps_battle_config_bind_spell_parameters(&config, &disc) &&
              strstr(SDL_GetError(), slot == 8 ? "nonpositive HP recovery power (-275)" : "nonpositive HP recovery power (0)"));
        CHECK(!config.spells[6].spell.amount && !config.spells[slot - 1].spell.amount);
        fdps_battle_config_close(&config);
    }
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell.1=-1,0,hinder 2,table,table", 17, 22, false));
    CHECK(!config.spells[0].hp_from_table && fdps_battle_config_bind_spell_parameters(&config, &disc) &&
          config.spells[0].spell.radius == 2);
    fdps_battle_config_close(&config);
    fdps_disc_close(&disc);
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell.2=-1,0,300,2,30", 17, 22, false));
    CHECK(fdps_battle_config_bind_spell_parameters(&config, &disc) && config.spells[1].spell.mp_cost == 300);
    fdps_battle_config_close(&config);
    puts("fdps table spell parameters: signed HP power, mixed values, unsupported codes and atomic binding passed");
    return 0;
}

static int check_terrain_spell_range(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    fdps_battle_config config;
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell.1=-1,0,table,table,20", 17, 22, false));
    CHECK(fdps_battle_config_bind_spell_parameters(&config, &disc));
    const fdps_spell weighted = config.spells[0].spell;
    fdps_battle_config_close(&config);
    fdps_spell numeric = weighted;
    numeric.range_from_table = false;

    fdps_resume_state *scene = &session.active;
    fdps_active_snapshot *snapshot = &scene->snapshot;
    fdps_saved_unit *caster = &snapshot->actors[0];
    fdps_save_set_unit_mp(caster, 6);
    const fdps_tile_attribute *obstacle = fdps_resume_attribute_at(&scene->layers[0], 2, 1);
    CHECK(obstacle && obstacle->bytes_1_3[1] == 1);
    scene->attack_costs[1] = UINT8_MAX;
    fdps_active_snapshot expected = *snapshot;

    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, numeric) && fdps_session_target_cell(&session, 2, 1));
    fdps_session_cancel_targets(&session);
    fdps_spell area = weighted;
    area.radius = 2;
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_begin_spell_targets(&session, area) && fdps_session_target_count(&session) == 1);
    CHECK(fdps_session_spell_effects(&session, effects) == 2 && effects[0].actor == 2 && effects[1].actor == 1);
    fdps_session_cancel_targets(&session);
    CHECK(fdps_session_begin_spell_targets(&session, weighted) && fdps_session_target_count(&session) == 1);
    CHECK(!fdps_session_target_cell(&session, 2, 1) && fdps_session_target_cell(&session, 1, 2));
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].actor == 2 && effects[0].damage == 20);

    scene->attack_costs[0] = 2;
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_cancel_targets(&session);
    CHECK(fdps_session_move_cursor(&session, 0, -1));
    scene->attack_costs[0] = 0;
    CHECK(fdps_session_begin_spell_targets(&session, weighted) && fdps_session_target_cell(&session, 1, 2));
    scene->has_movement_costs = false;
    CHECK(!fdps_session_commit_spell(&session) && strstr(SDL_GetError(), "Terrain range needs PROMAP.DAT"));
    CHECK(fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &expected, sizeof(expected)));
    scene->has_movement_costs = true;
    scene->attack_costs[0] = 1;
    fdps_session_cancel_targets(&session);
    CHECK(!fdps_session_cursor(&session).y && !memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, weighted) && fdps_session_commit_spell(&session));
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], 2);
    fdps_save_set_unit_hp(&expected.actors[2], 490);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps terrain spell range: landing budget, impassable cells, retry and atomic commit passed");
    return 0;
}

static int check_line_spell_range(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    fdps_battle_config config;
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell.5=-1,0,3,table,20", 17, 22, false));
    CHECK(fdps_battle_config_bind_spell_parameters(&config, &disc));
    const fdps_spell line = config.spells[4].spell;
    fdps_battle_config_close(&config);
    CHECK(fdps_spell_line_length(&line) == 2);

    fdps_resume_state *scene = &session.active;
    fdps_active_snapshot *snapshot = &scene->snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    fdps_save_set_unit_mp(&actors[0], 6);
    actors[4].flags &= (uint8_t)~FDPS_SAVED_UNIT_ABSENT;
    scene->attack_costs[1] = UINT8_MAX;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_begin_spell_targets(&session, line) && fdps_session_target_count(&session) == 2);
    CHECK(fdps_session_target_cell(&session, 2, 1) && !fdps_session_target_cell(&session, 1, 2));
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].actor == 1);
    CHECK(fdps_session_focus_target(&session, false) && fdps_session_target_cell(&session, 0, 2));
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].actor == 4);
    fdps_session_cancel_targets(&session);
    CHECK(fdps_session_cursor(&session).x == 0 && fdps_session_cursor(&session).y == 1);

    actors[3].side = 0;
    fdps_active_snapshot expected = *snapshot;
    fdps_spell short_line = line;
    short_line.range = 17;
    CHECK(fdps_session_begin_spell_targets(&session, short_line) && fdps_session_target_count(&session) == 2);
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].actor == 3);
    fdps_session_cancel_targets(&session);
    CHECK(fdps_session_begin_spell_targets(&session, line) && fdps_session_select_target(&session, 1, 1));
    CHECK(fdps_session_spell_effects(&session, effects) == 2 && effects[0].actor == 3 && effects[1].actor == 1 &&
          effects[0].damage == 20 && effects[1].damage == 20);
    CHECK(!fdps_session_target_cell(&session, 2, 1));
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));

    actors[3].cell = (fdps_saved_cell){2, 2};
    CHECK(!fdps_session_spell_effects(&session, effects) && effects[0].actor == 3 && effects[1].actor == 1);
    CHECK(!fdps_session_commit_spell(&session) && fdps_session_has_spell_targets(&session));
    actors[3].cell = expected.actors[3].cell;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_commit_spell(&session));
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], 3);
    fdps_save_set_unit_hp(&expected.actors[1], 340);
    fdps_save_set_unit_hp(&expected.actors[3], 400);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps line spell range: directional selection, terrain bypass, cancellation and atomic commit passed");
    return 0;
}

static int check_landing_spell_range(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    fdps_battle_config config;
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell.6=-1,0,table,table,20", 17, 22, false));
    CHECK(!fdps_spell_valid_range(&config.spells[5].spell));
    CHECK(fdps_battle_config_bind_spell_parameters(&config, &disc));
    const fdps_spell spell = config.spells[5].spell;
    fdps_battle_config_close(&config);
    CHECK(!spell.range && spell.landing_budget == 2 && spell.mp_cost == 3 && fdps_spell_valid_range(&spell));

    fdps_resume_state *scene = &session.active;
    fdps_active_snapshot *snapshot = &scene->snapshot;
    fdps_save_set_unit_mp(&snapshot->actors[0], 6);
    fdps_active_snapshot expected = *snapshot;
    CHECK(fdps_session_begin_route(&session));
    scene->has_movement_costs = false;
    CHECK(!fdps_session_begin_spell_targets(&session, spell) && strstr(SDL_GetError(), "Terrain range needs PROMAP.DAT"));
    scene->has_movement_costs = true;
    CHECK(!fdps_session_begin_spell_targets(&session, spell) && strstr(SDL_GetError(), "No targets in the spell range"));
    CHECK(!fdps_session_has_spell_targets(&session) && fdps_session_can_commit_wait(&session));
    CHECK(fdps_session_move_cursor(&session, 0, 1));

    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    scene->attack_costs[1] = UINT8_MAX;
    CHECK(fdps_session_begin_spell_targets(&session, spell) && fdps_session_has_spell_targets(&session));
    CHECK(!fdps_session_target_count(&session) && !fdps_session_target_cell(&session, 1, 2));
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].actor == 2 && effects[0].damage == 20);
    CHECK(!fdps_session_focus_target(&session, false) && !fdps_session_move_cursor(&session, 1, 0));
    CHECK(!fdps_session_select_target(&session, 1, 2) && !fdps_session_begin_targets(&session));
    CHECK(!fdps_session_commit_wait(&session) && !fdps_session_begin_spell_targets(&session, spell));
    CHECK(!fdps_session_finish_round(&session, 17, 5) && !memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_cancel_targets(&session);
    CHECK(!fdps_session_has_spell_targets(&session) && fdps_session_can_commit_wait(&session));
    CHECK(fdps_session_cursor(&session).x == 0 && fdps_session_cursor(&session).y == 1);

    scene->attack_costs[1] = 1;
    CHECK(fdps_session_begin_spell_targets(&session, spell));
    CHECK(fdps_session_spell_effects(&session, effects) == 2 && effects[0].actor == 1 && effects[1].actor == 2);
    scene->attack_costs[0] = scene->attack_costs[1] = UINT8_MAX;
    CHECK(!fdps_session_spell_effects(&session, effects) && effects[0].actor == 1 && effects[1].actor == 2);
    CHECK(!fdps_session_commit_spell(&session) && strstr(SDL_GetError(), "no longer eligible or in range"));
    CHECK(fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &expected, sizeof(expected)));
    scene->attack_costs[0] = scene->attack_costs[1] = 1;
    CHECK(fdps_session_commit_spell(&session) && !fdps_session_has_spell_targets(&session));
    expected.header.cursor = expected.actors[0].cell = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], 3);
    fdps_save_set_unit_hp(&expected.actors[1], 340);
    fdps_save_set_unit_hp(&expected.actors[2], 490);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)) && !fdps_session_can_save(&session, 0));
    CHECK(fdps_session_finish_round(&session, 17, 5));
    expected.header.turn = 6;
    expected.actors[0].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(fdps_session_save(&session, "landing-spell.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "landing-spell.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps landing spell range: table budget, action guards, retry, commit and save round trip passed");
    return 0;
}

static int check_table_spell_area(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    fdps_battle_config config;
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    const char *setup = "[battle.17]\nspell.1=-1,0,table,table,20,table\n"
                        "spell.7=-1,0,heal 2,4,table,table\nspell.8=-1,0,heal 2,table,20,table";
    CHECK(fdps_battle_config_read(&config, setup, 17, 22, false));
    CHECK(fdps_battle_config_bind_spell_parameters(&config, &disc));
    const fdps_spell damage = config.spells[0].spell, heal = config.spells[6].spell, neutral = config.spells[7].spell;
    fdps_battle_config_close(&config);
    CHECK(damage.radius_from_table && damage.radius == 2 && damage.mp_cost == 4 && damage.range == 2);
    CHECK(heal.radius_from_table && !heal.radius && !heal.range_from_table && heal.mp_cost == 2 && heal.range == 4 &&
          heal.amount == 300);

    fdps_resume_state *scene = &session.active;
    fdps_active_snapshot *snapshot = &scene->snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    fdps_save_set_unit_mp(&actors[0], 6);
    fdps_save_set_unit_hp(&actors[0], 600);
    fdps_save_set_unit_max_hp(&actors[0], 620);
    fdps_save_set_unit_max_hp(&actors[3], 430);
    actors[2].cell = (fdps_saved_cell){1, 1};
    actors[3].cell = (fdps_saved_cell){1, 0};
    fdps_active_snapshot expected = *snapshot;
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY] = {0};
    CHECK(fdps_session_begin_route(&session));
    scene->attack_costs[0] = scene->attack_costs[1] = 0;
    CHECK(fdps_session_begin_spell_targets(&session, neutral) && fdps_session_target_count(&session) == 1);
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].actor == 3 && effects[0].recovery.hp == 10);
    fdps_session_cancel_targets(&session);

    scene->has_movement_costs = false;
    CHECK(!fdps_session_begin_spell_targets(&session, heal) && strstr(SDL_GetError(), "Terrain range needs PROMAP.DAT"));
    scene->has_movement_costs = true;
    CHECK(fdps_session_begin_spell_targets(&session, heal) && fdps_session_target_count(&session) == 2);
    CHECK(fdps_session_select_target(&session, 1, 0));
    CHECK(fdps_session_spell_effects(&session, effects) == 2 && effects[0].actor == 3 && effects[1].actor == 0 &&
          effects[0].recovery.hp == 10 && effects[1].recovery.hp == 20);
    fdps_spell_effect preview[FDPS_SAVE_ACTOR_CAPACITY];
    memcpy(preview, effects, sizeof(preview));
    scene->has_movement_costs = false;
    CHECK(!fdps_session_spell_effects(&session, effects) && !memcmp(effects, preview, sizeof(preview)));
    CHECK(!fdps_session_commit_spell(&session) && strstr(SDL_GetError(), "Terrain range needs PROMAP.DAT"));
    CHECK(fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &expected, sizeof(expected)));
    scene->has_movement_costs = true;
    fdps_session_cancel_targets(&session);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)) && fdps_session_move_cursor(&session, 0, 1));

    scene->attack_costs[0] = 1;
    scene->attack_costs[1] = 3;
    fdps_spell numeric = damage;
    numeric.radius_from_table = false;
    CHECK(fdps_session_begin_spell_targets(&session, numeric) && fdps_session_target_count(&session) == 1);
    CHECK(fdps_session_spell_effects(&session, effects) == 2 && effects[0].actor == 2 && effects[1].actor == 1);
    fdps_session_cancel_targets(&session);
    CHECK(fdps_session_begin_spell_targets(&session, damage) && fdps_session_target_count(&session) == 1);
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].actor == 2 && effects[0].damage == 20);
    scene->attack_costs[0] = 3;
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &expected, sizeof(expected)));
    scene->attack_costs[0] = 1;
    scene->attack_costs[1] = 2;
    CHECK(fdps_session_target_count(&session) == 1 && !fdps_session_target_cell(&session, 2, 1));
    CHECK(fdps_session_spell_effects(&session, effects) == 2 && effects[0].actor == 2 && effects[1].actor == 1 &&
          effects[0].damage == 20 && effects[1].damage == 20);
    CHECK(fdps_session_commit_spell(&session) && !fdps_session_has_spell_targets(&session));
    expected.header.cursor = expected.actors[0].cell = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], 2);
    fdps_save_set_unit_hp(&expected.actors[1], 340);
    fdps_save_set_unit_hp(&expected.actors[2], 490);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps table spell area: weighted radius, zero-cost paths, side filters, cancellation and atomic commit passed");
    return 0;
}

static int check_learned_spells(void) {
    static const char *invalid[] = {
        "spell_source=unknown\nspell.1=-1,0,4,2,20", "spell_source=learned",
        "spell_source=learned\nspell=4,2,20",
        "spell_source=learned\nSpell_Source=learned\nspell.1=-1,0,4,2,20",
    };
    fdps_battle_config config;
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[128];
        SDL_snprintf(source, sizeof(source), "[battle.17]\n%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false));
        CHECK(!config.learned_spell_source && !config.spell_count && strstr(SDL_GetError(), "[battle.17]"));
    }
    const char *source = "[battle.17]\nspell.1=0,0,table,table,20\nexperience=20\n"
                         "spell.4=0,0,4,2,40\nspell.9=-1,0,heal 1,2,60\n"
                         "spell.16=-1,0,hinder 1,2\nspell.40=-1,0,4,2,80\nspell_source=learned";
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false));
    CHECK(config.learned_spell_source && config.spell_count == 5 &&
          config.spells[0].spell.learned_slot == 1 && config.spells[39].spell.learned_slot == 40);
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_battle_config_bind_spell_parameters(&config, &disc) && config.spells[0].spell.mp_cost == 4);
    const fdps_spell first = config.spells[0].spell, learned = config.spells[3].spell,
                     past = config.spells[8].spell, future = config.spells[15].spell, last = config.spells[39].spell;
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    session.experience_per_action = config.experience;
    session.learn_spells_on_level_up = config.learned_spell_source;
    fdps_battle_config_close(&config);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *caster = &snapshot->actors[0];
    fdps_save_set_unit_max_hp(caster, 620);
    fdps_save_set_unit_mp(caster, 9);
    fdps_save_set_unit_max_mp(caster, 11);
    caster->level = 12;
    caster->experience = 90;
    memcpy(caster->learned_spells, "\x21\0\0\0\x01", sizeof(caster->learned_spells));
    caster->byte_1f = 0x59;
    CHECK(fdps_spell_available(&first, caster) && !fdps_spell_available(&learned, caster) &&
          !fdps_spell_available(&last, caster));
    fdps_active_snapshot expected = *snapshot;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(!fdps_session_begin_spell_targets(&session, learned) && !fdps_session_target_count(&session));
    fdps_save_set_unit_mp(caster, 3);
    CHECK(!fdps_session_begin_spell_targets(&session, first) && !fdps_session_target_count(&session));
    fdps_save_set_unit_mp(caster, 4);
    CHECK(fdps_session_begin_spell_targets(&session, first));
    fdps_session_cancel_targets(&session);
    CHECK(fdps_save_unit_mp(caster) == 4);
    *snapshot = expected;
    CHECK(fdps_session_begin_spell_targets(&session, first));
    caster->learned_spells[0] &= (uint8_t)~1u;
    fdps_active_snapshot changed = *snapshot;
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &changed, sizeof(changed)));
    *snapshot = expected;

    CHECK(SDL_RenamePath("target-install/MISC.VFS", "target-install/learning-good.vfs"));
    CHECK(SDL_RenamePath("bad-learning.vfs", "target-install/MISC.VFS"));
    const bool rejected = !fdps_session_commit_spell(&session) && strstr(SDL_GetError(), "Invalid spell 40 in GETMGTAB.DAT");
    CHECK(SDL_RenamePath("target-install/MISC.VFS", "bad-learning.vfs"));
    CHECK(SDL_RenamePath("target-install/learning-good.vfs", "target-install/MISC.VFS"));
    CHECK(rejected && fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &expected, sizeof(expected)));

    CHECK(fdps_session_commit_spell(&session));
    fdps_saved_unit *grown = &expected.actors[0];
    grown->cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    grown->flags |= FDPS_SAVED_UNIT_ACTED;
    grown->level = 13;
    grown->experience = 10;
    grown->learned_spells[0] = 0x29;
    grown->learned_spells[4] = 0x81;
    fdps_save_set_unit_base_stats(grown, (fdps_base_stats){263, 129, 3});
    fdps_save_set_unit_combat_stats(grown, (fdps_combat_stats){330, 161, 27, 16});
    fdps_save_set_unit_hp(grown, 605);
    fdps_save_set_unit_max_hp(grown, 625);
    fdps_save_set_unit_mp(grown, 7);
    fdps_save_set_unit_max_mp(grown, 13);
    fdps_save_set_unit_hp(&expected.actors[1], 340);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_spell_available(&learned, caster) && fdps_spell_available(&last, caster) &&
          !fdps_spell_available(&past, caster) && !fdps_spell_available(&future, caster));

    CHECK(fdps_session_configured_round_ready(&session, true));
    for (unsigned i = 1; i <= 2; ++i) {
        fdps_enemy_action wait;
        CHECK(fdps_session_prepare_enemy_action(&session, FDPS_ENEMY_WAIT, &wait) && wait.actor == i);
        CHECK(fdps_session_commit_enemy_action(&session, &wait, NULL, NULL, NULL));
    }
    CHECK(fdps_session_finish_round(&session, 17, 5));
    expected.header.turn = 6;
    grown->flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_save(&session, "learned-round.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "learned-round.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK && !session.learn_spells_on_level_up);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_begin_route(&session) && !fdps_session_begin_spell_targets(&session, past));
    CHECK(fdps_session_begin_spell_targets(&session, last) &&
          fdps_session_spell_effects(&session, effects) == 1 && effects[0].damage == 80);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps learned spells: exact-level grants, stale selection, rollback, bit 39 and save passed");
    return 0;
}

static int check_configured_heal_spell(void) {
    fdps_battle_config config = {0};
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell = HeAl 4, 2, 60\nspell_animation=CAST.SAF", 17, 22, false));
    CHECK(config.spell.kind == FDPS_SPELL_RECOVER && config.spell.mp_cost == 4 &&
          config.spell.range == 2 && config.spell.amount == 60);
    CHECK(!strcmp(config.animation, "CAST.SAF"));

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *caster = &snapshot->actors[0], *ally = &snapshot->actors[1];
    fdps_save_set_unit_mp(caster, 10);
    caster->max_hp_le[0] = 0x80;
    caster->max_hp_le[1] = 2;
    ally->side = caster->side;
    ally->flags |= FDPS_SAVED_UNIT_ACTED;
    ally->max_hp_le[0] = 0x7c;
    ally->max_hp_le[1] = 1;
    memset(snapshot->actors[2].max_hp_le, 0xff, 2);
    memset(snapshot->actors[3].max_hp_le, 0xff, 2);
    snapshot->actors[4].side = caster->side;
    memset(snapshot->actors[4].max_hp_le, 0xff, 2);
    const fdps_active_snapshot initial = *snapshot;

    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, config.spell));
    CHECK(fdps_session_has_spell_targets(&session) && fdps_session_target_count(&session) == 2);
    CHECK(!fdps_session_target_cell(&session, 0, 0) && fdps_session_target_cell(&session, 0, 1));
    CHECK(!fdps_session_target_cell(&session, 1, 1) && !fdps_session_target_cell(&session, 1, 2));
    CHECK(!fdps_session_target_cell(&session, 0, 2) && fdps_session_target_cell(&session, 2, 1));
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_cursor(&session).y == 1 && fdps_session_spell_effects(&session, effects) == 1);
    CHECK(effects[0].recovery.hp == 40 && !effects[0].recovery.mp);
    CHECK(fdps_session_focus_target(&session, false) && fdps_session_cursor(&session).x == 2);
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].recovery.hp == 20);
    CHECK(!fdps_session_commit_wait(&session));
    fdps_session_cancel_targets(&session);
    CHECK(fdps_session_cursor(&session).x == 0 && fdps_session_cursor(&session).y == 1);
    CHECK(!fdps_session_spell_effects(&session, effects) && memcmp(snapshot, &initial, sizeof(initial)) == 0);

    CHECK(fdps_session_begin_spell_targets(&session, config.spell) && fdps_session_select_target(&session, 2, 1));
    for (unsigned i = 0; i < 5; ++i) {
        *snapshot = initial;
        switch (i) {
        case 0: fdps_save_set_unit_hp(ally, 380); break;
        case 1: fdps_save_set_unit_hp(ally, 0); break;
        case 2: ally->flags |= FDPS_SAVED_UNIT_ABSENT; break;
        case 3: ally->side = 1; break;
        case 4: ally->cell = (fdps_saved_cell){2, 2}; break;
        }
        const fdps_active_snapshot changed = *snapshot;
        CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
        CHECK(fdps_session_has_spell_targets(&session) && memcmp(snapshot, &changed, sizeof(changed)) == 0);
    }
    *snapshot = initial;
    CHECK(fdps_session_commit_spell(&session));
    fdps_active_snapshot expected = initial;
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], 6);
    fdps_save_set_unit_hp(&expected.actors[1], 380);
    CHECK(!fdps_session_commit_spell(&session) && memcmp(snapshot, &expected, sizeof(expected)) == 0);

    *snapshot = initial;
    fdps_save_set_unit_hp(caster, 640);
    fdps_save_set_unit_hp(ally, 380);
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    const fdps_active_snapshot full = *snapshot;
    CHECK(!fdps_session_begin_spell_targets(&session, config.spell) && !fdps_session_target_count(&session));
    CHECK(fdps_session_can_commit_wait(&session) && memcmp(snapshot, &full, sizeof(full)) == 0);
    fdps_session_cancel_route(&session);

    *snapshot = initial;
    memset(caster->max_hp_le, 0xff, 2);
    fdps_save_set_unit_hp(caster, UINT16_MAX - 15);
    expected = *snapshot;
    config.spell.range = 1;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 2));
    CHECK(fdps_session_route_cells(&session, NULL) == 3 && fdps_session_begin_spell_targets(&session, config.spell));
    CHECK(fdps_session_target_count(&session) == 1 && fdps_session_cursor(&session).y == 2);
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].recovery.hp == 15);
    CHECK(fdps_session_commit_spell(&session));
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 2};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_hp(&expected.actors[0], UINT16_MAX);
    fdps_save_set_unit_mp(&expected.actors[0], 6);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);

    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps configured heal spell: allied target, projected self target, stale target rejection, HP cap and exact commit passed");
    return 0;
}

static int check_configured_heal_variance(void) {
    static const char *invalid[] = {
        "spell_hp_variance.7=75,100",
        "spell.7=-1,0,4,4,60\nspell_hp_variance.7=75,100",
        "spell.7=-1,0,recover 4,4,0,1\nspell_hp_variance.7=75,100",
        "spell.7=-1,0,heal 4,4,60\nspell_hp_variance.7=0,100",
        "spell.7=-1,0,heal 4,4,60\nspell_hp_variance.7=100,100",
        "spell.7=-1,0,heal 4,4,60\nspell_hp_variance.7=75,101",
        "spell.7=-1,0,heal 4,4,60\nspell_hp_variance.7=75,100\nspell_hp_variance.7=70,90",
    };
    fdps_battle_config config;
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[160];
        SDL_snprintf(source, sizeof(source), "[battle.17]\n%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false) &&
              strstr(SDL_GetError(), "spell_hp_variance.7"));
    }
    const char *source = "[battle.17]\nspell_hp_variance.7=75,100\nspell.7=-1,0,recover 4,4,60,1,2";
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false));
    const fdps_spell spell = config.spells[6].spell;
    fdps_battle_config_close(&config);
    CHECK(spell.hp_min_percent == 75 && spell.hp_max_percent == 100);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    fdps_save_set_unit_mp(&actors[0], 6);
    actors[0].level = 1;
    actors[0].experience = 0;
    for (unsigned i = 1; i <= 3; ++i) {
        actors[i].side = FDPS_PLAYER_SIDE;
        fdps_save_set_unit_mp(&actors[i], i == 3 ? 1 : 2);
        fdps_save_set_unit_max_mp(&actors[i], 2);
        fdps_save_set_unit_max_hp(&actors[i], i == 3 ? 420 : 700);
    }
    fdps_active_snapshot expected = *snapshot;
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_begin_route(&session));
    CHECK(fdps_session_begin_spell_targets(&session, spell) && fdps_session_select_target(&session, 1, 2));
    for (unsigned i = 0; i < 2; ++i) {
        CHECK(fdps_session_spell_effects(&session, effects) == 3);
        CHECK(effects[0].actor == 2 && effects[1].actor == 1 && effects[2].actor == 3);
        CHECK(effects[0].recovery_hp_min == 45 && effects[0].recovery.hp == 60 &&
              !effects[2].recovery_hp_min && !effects[2].recovery.hp && effects[2].recovery.mp == 1);
    }
    fdps_session_cancel_targets(&session);
    CHECK(!session.random_seeded && !session.random_state && !memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_begin_spell_targets(&session, spell) && fdps_session_select_target(&session, 1, 2));
    const Uint64 seed = 0x6daf43cda62bf9u;
    session.random_state = seed;
    session.random_seeded = true;
    session.experience_per_action = 20;
    actors[0].experience = 100;
    const fdps_active_snapshot rejected = *snapshot;
    CHECK(!fdps_session_commit_spell(&session) && strstr(SDL_GetError(), "Level experience is out of range"));
    CHECK(session.random_state == seed && !memcmp(snapshot, &rejected, sizeof(rejected)));
    CHECK(fdps_session_has_spell_targets(&session));
    actors[0].experience = 0;
    session.experience_per_action = 0;

    Uint64 next = seed;
    const unsigned selected = 60u * (75u + (unsigned)SDL_rand_r(&next, 26)) / 100u;
    const unsigned adjacent = 60u * (75u + (unsigned)SDL_rand_r(&next, 26)) / 100u;
    CHECK(selected != adjacent);
    CHECK(fdps_session_commit_spell(&session) && session.random_state == next);
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], 2);
    fdps_save_set_unit_hp(&expected.actors[2], (uint16_t)(510 + selected));
    fdps_save_set_unit_hp(&expected.actors[1], (uint16_t)(360 + adjacent));
    fdps_save_set_unit_mp(&expected.actors[3], 2);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)) && !fdps_session_has_spell_targets(&session));
    CHECK(fdps_session_finish_round(&session, 17, 5));
    expected.header.turn = 6;
    for (unsigned i = 0; i < expected.header.actor_count; ++i)
        expected.actors[i].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(fdps_session_save(&session, "varied-heal.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "varied-heal.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)) && session.random_state == next);

    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps heal variance: preview bounds, zero RNG on cancellation and rejection, target draw order and save round trip passed");
    return 0;
}

static int check_configured_mp_spell(void) {
    fdps_battle_config config = {0};
    const char *source = "[battle.17]\nspell = ReCoVeR 4, 2, 0, 65535\nspell_animation = CAST.SAF";
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false));
    CHECK(config.spell.kind == FDPS_SPELL_RECOVER && !config.spell.amount && !config.spell.radius &&
          config.spell.mp_cost == 4 && config.spell.range == 2 && config.spell.mp_amount == UINT16_MAX);
    CHECK(!strcmp(config.animation, "CAST.SAF"));

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *caster = &snapshot->actors[0], *ally = &snapshot->actors[1];
    fdps_save_set_unit_mp(caster, UINT16_MAX);
    fdps_save_set_unit_max_mp(caster, UINT16_MAX);
    ally->side = caster->side;
    fdps_save_set_unit_max_hp(ally, fdps_save_unit_hp(ally));
    fdps_save_set_unit_mp(ally, 254);
    fdps_save_set_unit_max_mp(ally, 256);
    fdps_saved_unit *dead = &snapshot->actors[4];
    dead->side = caster->side;
    dead->flags &= (uint8_t)~FDPS_SAVED_UNIT_ABSENT;
    fdps_save_set_unit_hp(dead, 0);
    fdps_save_set_unit_mp(dead, 0);
    fdps_save_set_unit_max_mp(dead, 256);
    fdps_save_set_unit_mp(&snapshot->actors[2], 0);
    fdps_save_set_unit_max_mp(&snapshot->actors[2], 256);
    const fdps_active_snapshot initial = *snapshot;

    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, config.spell));
    CHECK(fdps_session_has_spell_targets(&session) && fdps_session_target_count(&session) == 2);
    CHECK(fdps_session_target_cell(&session, 0, 1) && fdps_session_target_cell(&session, 2, 1));
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].actor == 0);
    CHECK(effects[0].cell.x == 0 && effects[0].cell.y == 1 && effects[0].recovery.mp == 4 && !effects[0].recovery.hp);
    CHECK(fdps_session_select_target(&session, 2, 1) && fdps_session_spell_effects(&session, effects) == 1);
    CHECK(effects[0].actor == 1 && effects[0].recovery.mp == 2 && !effects[0].recovery.hp && !effects[0].damage);
    fdps_session_cancel_targets(&session);
    CHECK(!fdps_session_has_spell_targets(&session) && memcmp(snapshot, &initial, sizeof(initial)) == 0);

    CHECK(fdps_session_begin_spell_targets(&session, config.spell) && fdps_session_select_target(&session, 2, 1));
    fdps_save_set_unit_mp(ally, 256);
    fdps_active_snapshot changed = *snapshot;
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(fdps_session_has_spell_targets(&session) && memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = initial;
    fdps_save_set_unit_mp(caster, 3);
    changed = *snapshot;
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(strstr(SDL_GetError(), "MP") && memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = initial;

    CHECK(fdps_session_commit_spell(&session));
    fdps_active_snapshot expected = initial;
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], UINT16_MAX - 4);
    fdps_save_set_unit_mp(&expected.actors[1], 256);
    CHECK(!fdps_session_commit_spell(&session) && memcmp(snapshot, &expected, sizeof(expected)) == 0);

    *snapshot = initial;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, config.spell) && fdps_session_commit_spell(&session));
    fdps_save_set_unit_mp(&expected.actors[0], UINT16_MAX);
    fdps_save_set_unit_mp(&expected.actors[1], 254);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps configured MP spell: full-HP ally, self cost before recovery, cancellation, stale target and MP cap passed");
    return 0;
}

static int check_configured_spell_hit_chance(void) {
    static const char *invalid[] = {
        "spell_hit_chance.1=0",
        "spell.1=-1,0,heal 4,3,20\nspell_hit_chance.1=10",
        "spell.1=-1,0,4,3,20\nspell_hit_chance.1=-1",
        "spell.1=-1,0,4,3,20\nspell_hit_chance.1=101",
        "spell_hit_chance.1=0\nspell.1=-1,0,4,3,20\nspell_hit_chance.1=table",
    };
    fdps_battle_config config = {0};
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[160];
        SDL_snprintf(source, sizeof(source), "[battle.17]\n%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false) && strstr(SDL_GetError(), "spell_hit_chance.1"));
    }
    const char *source =
        "[battle.17]\nspell_hit_chance.1=table\nspell.1=-1,0,drain table,3,20,2,2\n"
        "spell.2=-1,0,hinder 4,3,2\nspell_hit_chance.2=table\n"
        "spell.3=-1,0,4,3,30,2\nspell_hit_chance.3=0";
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false));
    fdps_disc disc = {0};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_battle_config_bind_spell_parameters(&config, &disc));
    const fdps_spell drain = config.spells[0].spell, hinder = config.spells[1].spell, damage = config.spells[2].spell;
    CHECK(drain.has_hit_chance && drain.hit_chance == 50 && drain.mp_cost == 4);
    CHECK(hinder.has_hit_chance && hinder.hit_chance == 100 && damage.has_hit_chance && !damage.hit_chance);
    fdps_disc invalid_disc = {0};
    CHECK(fdps_disc_init(&invalid_disc, "invalid-hit-magic", "cd1", "cd2") == 0);
    CHECK(!fdps_battle_config_bind_spell_parameters(&config, &invalid_disc) &&
          strstr(SDL_GetError(), "MAGICDAT.DAT record 1 has invalid hit chance 101"));
    CHECK(config.spells[0].spell.hit_chance == 50 && config.spells[0].spell.mp_cost == 4 &&
          config.spells[1].spell.hit_chance == 100);
    fdps_disc_close(&invalid_disc);
    fdps_battle_config_close(&config);

    fdps_session session = {.disc = &disc};
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    actors[0].level = 1;
    actors[0].experience = 0;
    fdps_save_set_unit_max_hp(&actors[0], 700);
    fdps_save_set_unit_mp(&actors[0], 6);
    fdps_save_set_unit_max_mp(&actors[0], 8);
    fdps_save_set_unit_mp(&actors[1], 3);
    fdps_save_set_unit_mp(&actors[2], 4);
    const fdps_active_snapshot initial = *snapshot;
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];

    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, drain) && fdps_session_select_target(&session, 1, 2));
    CHECK(fdps_session_spell_effects(&session, effects) == 2 && effects[0].actor == 2 && effects[1].actor == 1);
    fdps_session_cancel_targets(&session);
    CHECK(!session.random_seeded && !session.random_state && !memcmp(snapshot, &initial, sizeof(initial)));
    CHECK(fdps_session_begin_spell_targets(&session, drain) && fdps_session_select_target(&session, 1, 2));
    /* 50 未命中选中的单位，49 命中范围内的另一名单位。 */
    const Uint64 seed = UINT64_C(0xc0e36534f29aa01d);
    Uint64 next = seed;
    CHECK(SDL_rand_r(&next, 100) == 50 && SDL_rand_r(&next, 100) == 49);
    session.random_state = seed;
    session.random_seeded = true;
    session.experience_per_action = 20;
    actors[0].experience = 100;
    const fdps_active_snapshot rejected = *snapshot;
    CHECK(fdps_session_commit_spell(&session) == FDPS_CAST_REJECTED && strstr(SDL_GetError(), "experience"));
    CHECK(session.random_state == seed && !memcmp(snapshot, &rejected, sizeof(rejected)) &&
          fdps_session_has_spell_targets(&session));
    actors[0].experience = 0;
    CHECK(fdps_session_commit_spell(&session) == FDPS_CAST_PARTIAL && session.random_state == next && !session.route);
    fdps_active_snapshot expected = initial;
    expected.header.cursor = expected.actors[0].cell = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    expected.actors[0].experience = 20;
    fdps_save_set_unit_hp(&expected.actors[0], 620);
    fdps_save_set_unit_mp(&expected.actors[0], 4);
    fdps_save_set_unit_hp(&expected.actors[1], 340);
    fdps_save_set_unit_mp(&expected.actors[1], 1);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));

    *snapshot = initial;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, hinder) &&
          fdps_session_commit_spell(&session) == FDPS_CAST_APPLIED && session.random_state == next);
    CHECK((actors[1].flags & FDPS_SAVED_UNIT_ACTED) && (actors[2].flags & FDPS_SAVED_UNIT_ACTED));

    *snapshot = initial;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, damage) &&
          fdps_session_commit_spell(&session) == FDPS_CAST_MISSED && session.random_state == next);
    expected = initial;
    expected.header.cursor = expected.actors[0].cell = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    expected.actors[0].experience = 20;
    fdps_save_set_unit_mp(&expected.actors[0], 2);
    CHECK(fdps_session_commit_spell(&session) == FDPS_CAST_REJECTED && !memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_finish_round(&session, 17, 5));
    expected.header.turn = 6;
    expected.actors[0].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(fdps_session_save(&session, "missed-spell.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "missed-spell.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)) && session.random_state == next);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps spell hit chance: table rollback, 50/49 boundary, partial drain, 0% and 100%, cancellation and save passed");
    return 0;
}

static int check_configured_spell_immunity(void) {
    static const char *invalid[] = {
        "spell_immunity.1=class 11",
        "spell.1=-1,0,heal 4,3,20\nspell_immunity.1=icon 9",
        "spell.1=-1,0,hinder 4,4\nspell_immunity.1=class 40",
        "spell.1=-1,0,hinder 4,4\nspell_immunity.1=icon 256",
        "spell.1=-1,0,hinder 4,4\nspell_immunity.1=icon -1",
        "spell.1=-1,0,hinder 4,4\nspell_immunity.1=class 11,",
        "spell.1=-1,0,hinder 4,4\nspell_immunity.1=icon 9, icon 9",
        "spell.1=-1,0,hinder 4,4\nspell_immunity.1=icon 9\nspell_immunity.1=class 11",
    };
    fdps_battle_config config = {0};
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[160];
        SDL_snprintf(source, sizeof(source), "[battle.17]\n%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false) && strstr(SDL_GetError(), "spell_immunity.1"));
    }
    char *source = SDL_LoadFile("immunity.cfg", NULL);
    CHECK(source);
    const bool configured = fdps_battle_config_read(&config, source, 17, 22, false);
    SDL_free(source);
    CHECK(configured);
    const fdps_spell area = config.spells[0].spell;
    fdps_battle_config_close(&config);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "target-install/cd1", "target-install/cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "immunity.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    const fdps_active_snapshot initial = *snapshot;
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, area) && fdps_session_select_target(&session, 1, 1));
    CHECK(fdps_session_spell_effects(&session, effects) == 3 && effects[0].actor == 3 && !effects[0].immune &&
          effects[1].actor == 1 && effects[1].immune && effects[2].actor == 2 && effects[2].immune);
    fdps_session_cancel_targets(&session);
    CHECK(!session.random_seeded && !memcmp(snapshot, &initial, sizeof(initial)));
    CHECK(fdps_session_begin_spell_targets(&session, area));
    fdps_save_set_unit_mp(&actors[0], 3);
    const fdps_active_snapshot rejected = *snapshot;
    CHECK(fdps_session_commit_spell(&session) == FDPS_CAST_REJECTED && strstr(SDL_GetError(), "MP") &&
          !session.random_seeded && !memcmp(snapshot, &rejected, sizeof(rejected)));
    fdps_save_set_unit_mp(&actors[0], 6);
    CHECK(fdps_session_commit_spell(&session) == FDPS_CAST_IMMUNITY && !session.random_seeded && !session.route);
    fdps_active_snapshot expected = initial;
    expected.header.cursor = expected.actors[0].cell = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], 2);
    expected.actors[3].flags |= FDPS_SAVED_UNIT_ACTED;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    fdps_enemy_action enemy;
    CHECK(fdps_session_prepare_enemy_action(&session, FDPS_ENEMY_WAIT, &enemy) && enemy.actor == 1);

    fdps_spell single = area;
    single.radius = 0;
    single.has_hit_chance = true;
    single.hit_chance = 50;
    Uint64 next = UINT64_C(0xc0e36534f29aa01d);
    session.random_state = next;
    session.random_seeded = true;
    expected.actors[3].flags = initial.actors[3].flags;
    for (unsigned i = 0; i < 2; ++i) {
        *snapshot = initial;
        CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
        CHECK(fdps_session_begin_spell_targets(&session, single) && fdps_session_select_target(&session, 2, 1));
        CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].immune &&
              session.random_state == next);
        CHECK(SDL_rand_r(&next, 100) == (i == 0 ? 50 : 49));
        CHECK(fdps_session_commit_spell(&session) == (i == 0 ? FDPS_CAST_MISSED : FDPS_CAST_IMMUNITY));
        CHECK(session.random_state == next && !memcmp(snapshot, &expected, sizeof(expected)));
    }
    CHECK(fdps_session_finish_round(&session, 17, 5));
    expected.header.turn = 6;
    expected.actors[0].flags = initial.actors[0].flags;
    CHECK(fdps_session_save(&session, "immunity-committed.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "immunity-committed.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)) && session.random_state == next);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps spell immunity: class and icon, preview and rejection, hit before immunity, action and save passed");
    return 0;
}

static bool select_physical_target(fdps_session *session) {
    return fdps_session_begin_route(session) && fdps_session_move_cursor(session, 1, 0) &&
           fdps_session_move_cursor(session, 0, 1) && fdps_session_begin_targets(session) &&
           fdps_session_select_target(session, 2, 1);
}

static int check_stat_attacks(void) {
    fdps_battle_config config = {0};
    char *source = SDL_LoadFile("physical.cfg", NULL);
    CHECK(source);
    bool configured = fdps_battle_config_read(&config, source, 17, 22, false);
    SDL_free(source);
    CHECK(configured && config.stat_attacks && !config.strike && config.enemy == FDPS_ENEMY_GUARD);
    const fdps_enemy_mode enemy = config.enemy;
    fdps_battle_config_close(&config);
    CHECK(!fdps_battle_config_read(&config, "[battle.17]\nstrike=stat\nenemy=pursue", 17, 22, false));
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nstrike=23\nenemy=pursue", 17, 22, false) &&
          config.strike == 23 && !config.stat_attacks);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "target-install/cd1", "target-install/cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "physical.sav", 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    session.stat_attacks = true;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    const fdps_active_snapshot initial = *snapshot;
    const Uint64 seed = UINT64_C(0xc0e36534f29aa01d);
    session.random_state = seed;
    session.random_seeded = true;
    CHECK(select_physical_target(&session));
    fdps_attack_forecast forecast;
    CHECK(fdps_session_attack_forecast(&session, &forecast) && forecast.damage_min == 8 && forecast.damage_max == 8 &&
          forecast.hit_chance == 100 && forecast.critical_chance == 100);
    CHECK(fdps_session_select_target(&session, 1, 2) && fdps_session_attack_forecast(&session, &forecast) &&
          !forecast.hit_chance && !forecast.damage_min && !forecast.damage_max);
    fdps_session_cancel_targets(&session);
    CHECK(!fdps_session_attack_forecast(&session, &forecast) && session.random_state == seed &&
          !memcmp(snapshot, &initial, sizeof(initial)));
    CHECK(fdps_session_begin_targets(&session) && fdps_session_select_target(&session, 2, 1));

    fdps_resume_layer *layer = &session.active.layers[0];
    const unsigned tile = layer->tiles[layer->width + 2];
    CHECK(tile < layer->attribute_count);
    uint8_t *terrain = &layer->attributes[tile].bytes_1_3[1];
    const uint8_t saved_terrain = *terrain;
    *terrain = 2;
    CHECK(fdps_session_attack_forecast(&session, &forecast) && !forecast.damage_max);
    actors[1].class_id = 22;
    CHECK(fdps_session_attack_forecast(&session, &forecast) && forecast.damage_max == 8);
    actors[1] = initial.actors[1];
    /* 类别 7 仍可计算射程，但超出攻防修正表。 */
    *terrain = 7;
    fdps_attack_animation animation = {.attacker_icon = 100};
    CHECK(!fdps_session_attack_forecast(&session, &forecast) && forecast.damage_max == 8);
    CHECK(!fdps_session_commit_attack(&session, NULL, NULL, &animation) && strstr(SDL_GetError(), "terrain class") &&
          animation.attacker_icon == 100 && session.random_state == seed && !memcmp(snapshot, &initial, sizeof(initial)));
    *terrain = saved_terrain;
    actors[1].items[0].id = 251;
    const fdps_active_snapshot bad_counter = *snapshot;
    CHECK(!fdps_session_commit_attack(&session, NULL, NULL, &animation) && strstr(SDL_GetError(), "equipped item") &&
          animation.attacker_icon == 100 && session.random_state == seed && !memcmp(snapshot, &bad_counter, sizeof(bad_counter)));
    actors[1] = initial.actors[1];

    session.experience_per_action = 2;
    CHECK(!fdps_session_commit_attack(&session, NULL, NULL, &animation) && strstr(SDL_GetError(), "FRILEVUP.DAT") &&
          animation.attacker_icon == 100 && session.random_state == seed && !memcmp(snapshot, &initial, sizeof(initial)));
    session.experience_per_action = 0;
    fdps_combat_stats stats = fdps_save_unit_combat_stats(&actors[0]);
    stats.attack = 326;
    fdps_save_set_unit_combat_stats(&actors[0], stats);
    CHECK(fdps_session_attack_forecast(&session, &forecast) && forecast.damage_min == 221 && forecast.damage_max == 244);
    Uint64 next = seed;
    (void)SDL_rand_r(&next, 100);
    (void)SDL_rand_r(&next, 100);
    const unsigned damage = 221 + (unsigned)SDL_rand_r(&next, 24);
    (void)SDL_rand_r(&next, 100);
    (void)SDL_rand_r(&next, 100);
    CHECK(fdps_session_commit_attack(&session, NULL, NULL, &animation) && animation.counter && animation.critical &&
          session.random_state == next && fdps_save_unit_hp(&actors[1]) == 360 - damage && fdps_save_unit_hp(&actors[0]) == 594);

    const struct {
        uint16_t field_accuracy, counter_accuracy, target_hp, remaining_hp, attacker_hp;
        uint8_t lock, rolls;
        bool missed, counter;
    } cases[] = {
        {60, 150, 360, 360, 594, 0, 3, true, true}, /* 命中阈值 50，首个取值也为 50。 */
        {160, 150, 8, 0, 600, 0, 2, false, false},
        {160, 150, 360, 352, 600, 1, 2, false, false},
        {160, 20, 360, 352, 600, 0, 3, false, true},
    };
    for (unsigned i = 0; i < SDL_arraysize(cases); ++i) {
        *snapshot = initial;
        next = session.random_state = seed;
        stats = fdps_save_unit_combat_stats(&actors[0]);
        stats.accuracy = cases[i].field_accuracy;
        fdps_save_set_unit_combat_stats(&actors[0], stats);
        stats = fdps_save_unit_combat_stats(&actors[1]);
        stats.accuracy = cases[i].counter_accuracy;
        fdps_save_set_unit_combat_stats(&actors[1], stats);
        actors[1].action_lock = cases[i].lock;
        fdps_save_set_unit_hp(&actors[1], cases[i].target_hp);
        CHECK(select_physical_target(&session));
        for (unsigned roll = 0; roll < cases[i].rolls; ++roll) (void)SDL_rand_r(&next, 100);
        CHECK(fdps_session_commit_attack(&session, NULL, NULL, &animation) && session.random_state == next &&
              animation.missed == cases[i].missed && animation.counter == cases[i].counter);
        CHECK(fdps_save_unit_hp(&actors[0]) == cases[i].attacker_hp && fdps_save_unit_hp(&actors[1]) == cases[i].remaining_hp &&
              ((actors[1].flags & FDPS_SAVED_UNIT_ABSENT) != 0) == (cases[i].remaining_hp == 0));
    }

    *snapshot = initial;
    CHECK(select_physical_target(&session) && fdps_session_commit_attack(&session, fdps_battle_config_attack, &config, &animation));
    CHECK(!animation.counter && fdps_save_unit_hp(&actors[1]) == 337 && session.random_state == next);
    fdps_battle_config_close(&config);

    *snapshot = initial;
    CHECK(select_physical_target(&session) && fdps_session_commit_attack(&session, NULL, NULL, &animation) && animation.counter);
    fdps_enemy_action action;
    CHECK(fdps_session_prepare_enemy_action(&session, enemy, &action) && action.actor == 1 && action.target == 0);
    CHECK(fdps_session_commit_enemy_action(&session, &action, NULL, NULL, &animation) && animation.counter && !animation.missed);
    CHECK(fdps_session_prepare_enemy_action(&session, enemy, &action) && action.actor == 2 && action.target == FDPS_ACTION_WAIT);
    CHECK(fdps_session_commit_enemy_action(&session, &action, NULL, NULL, NULL));
    CHECK(fdps_session_configured_round_ready(&session, false) && fdps_session_finish_round(&session, 17, 5));
    fdps_active_snapshot expected = initial;
    expected.header.turn = 6;
    expected.header.cursor = expected.actors[0].cell = (fdps_saved_cell){1, 1};
    fdps_save_set_unit_hp(&expected.actors[0], 588);
    fdps_save_set_unit_hp(&expected.actors[1], 344);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_save(&session, "physical-committed.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "physical-committed.sav", 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!session.stat_attacks && !memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps physical attack: forecast, terrain, hit/critical/spread order, rollback, counter, enemy round and save passed");
    return 0;
}

static int check_weapon_effects(void) {
    static const char *invalid_config[] = {
        "strike=4\nweapon_effects=table", "strike=stats\nweapon_effects=other",
        "strike=stats\nweapon_effects=table\nweapon_effects=table", "strike=stats\nweapon_immunity=class 1",
        "strike=stats\nweapon_effects=table\nweapon_immunity=class 40",
    };
    fdps_battle_config config = {0};
    for (unsigned i = 0; i < SDL_arraysize(invalid_config); ++i) {
        char section[128];
        SDL_snprintf(section, sizeof(section), "[battle.17]\n%s", invalid_config[i]);
        CHECK(!fdps_battle_config_read(&config, section, 17, 22, false));
    }
    char *source = SDL_LoadFile("physical.cfg", NULL);
    CHECK(source);
    bool configured = fdps_battle_config_read(&config, source, 17, 22, false);
    SDL_free(source);
    CHECK(configured && config.stat_attacks && config.weapon_effects && config.weapon_immunity.configured);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "target-install/cd1", "target-install/cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "physical.sav", 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    session.stat_attacks = config.stat_attacks;
    session.weapon_effects = config.weapon_effects;
    session.weapon_immunity = config.weapon_immunity;
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    const fdps_active_snapshot initial = *snapshot;
    const Uint64 seed = UINT64_C(0xc0e36534f29aa01d);
    session.random_state = seed;
    session.random_seeded = true;

    fdps_attack_forecast forecast;
    CHECK(select_physical_target(&session) && fdps_session_attack_forecast(&session, &forecast));
    CHECK(forecast.strikes == 2 && forecast.damage_min == 8 && forecast.damage_max == 8);
    fdps_session_cancel_route(&session);
    CHECK(session.random_state == seed && !memcmp(snapshot, &initial, sizeof(initial)));

    fdps_attack_animation animation = {.attacker_icon = 100};
    actors[0].items[2].id = 12;
    fdps_active_snapshot rejected = *snapshot;
    CHECK(select_physical_target(&session) && !fdps_session_attack_forecast(&session, &forecast) &&
          !fdps_session_commit_attack(&session, NULL, NULL, &animation) && strstr(SDL_GetError(), "Unsupported weapon effect"));
    CHECK(animation.attacker_icon == 100 && session.random_state == seed && !memcmp(snapshot, &rejected, sizeof(rejected)));
    fdps_session_cancel_route(&session);

    *snapshot = initial;
    actors[0].items[2].id = 10;
    actors[1].items[0].id = 13;
    session.experience_per_action = 2;
    rejected = *snapshot;
    CHECK(select_physical_target(&session) && !fdps_session_commit_attack(&session, NULL, NULL, &animation) &&
          strstr(SDL_GetError(), "FRILEVUP.DAT"));
    CHECK(animation.attacker_icon == 100 && session.random_state == seed && !memcmp(snapshot, &rejected, sizeof(rejected)));
    session.experience_per_action = 0;
    CHECK(fdps_session_commit_attack(&session, NULL, NULL, &animation) && animation.strikes == 1 &&
          animation.counterstrikes == 1 && actors[1].poison_turns >= 2 && actors[1].poison_turns <= 5);
    CHECK(actors[0].poison_turns >= 2 && actors[0].poison_turns <= 5 && fdps_save_unit_hp(&actors[0]) == 594);

    const struct {
        uint8_t item, job, icon, duration_bound, counters;
    } statuses[] = {
        {9, 11, 8, 2, 0}, {9, 35, 8, 0, 2}, {9, 11, 11, 0, 2}, {11, 11, 8, 0, 2}, {10, 11, 8, 4, 2},
    };
    for (unsigned i = 0; i < SDL_arraysize(statuses); ++i) {
        *snapshot = initial;
        actors[0].items[2].id = statuses[i].item;
        actors[1].class_id = statuses[i].job;
        actors[1].icon_id = statuses[i].icon;
        fdps_combat_stats stats = fdps_save_unit_combat_stats(&actors[0]);
        stats.accuracy = 0;
        fdps_save_set_unit_combat_stats(&actors[0], stats);
        Uint64 next = session.random_state = seed;
        CHECK(SDL_rand_r(&next, 100) == 50);
        uint8_t turns = 0;
        if (statuses[i].duration_bound) turns = (uint8_t)(2 + SDL_rand_r(&next, statuses[i].duration_bound));
        (void)SDL_rand_r(&next, 100);
        for (unsigned roll = 0; roll < 2u * statuses[i].counters; ++roll) (void)SDL_rand_r(&next, 100);
        CHECK(select_physical_target(&session) && fdps_session_commit_attack(&session, NULL, NULL, &animation));
        CHECK(animation.missed && animation.counterstrikes == statuses[i].counters && session.random_state == next);
        CHECK(actors[1].action_lock == (statuses[i].item == 9 ? turns : 0) &&
              actors[1].poison_turns == (statuses[i].item == 10 ? turns : 0) && fdps_save_unit_hp(&actors[1]) == 360);
    }

    /* 首击或次击击倒目标后，不再取值或反击。经验按一次行动发放。 */
    for (unsigned strikes = 1; strikes <= 2; ++strikes) {
        *snapshot = initial;
        actors[0].experience = 70;
        fdps_save_set_unit_hp(&actors[1], strikes == 1 ? 8 : 12);
        session.experience_per_action = 2;
        Uint64 next = session.random_state = seed;
        for (unsigned roll = 0; roll < 2 * strikes; ++roll) (void)SDL_rand_r(&next, 100);
        CHECK(select_physical_target(&session) && fdps_session_commit_attack(&session, NULL, NULL, &animation));
        CHECK(animation.strikes == strikes && !animation.counter && !animation.counterstrikes && session.random_state == next);
        CHECK(actors[0].experience == 72 && !fdps_save_unit_hp(&actors[1]) && (actors[1].flags & FDPS_SAVED_UNIT_ABSENT));
    }
    session.experience_per_action = 0;

    *snapshot = initial;
    CHECK(select_physical_target(&session) && fdps_session_commit_attack(&session, NULL, NULL, &animation));
    CHECK(animation.strikes == 2 && animation.counterstrikes == 2 && fdps_save_unit_hp(&actors[0]) == 588 &&
          fdps_save_unit_hp(&actors[1]) == 344);
    fdps_enemy_action action;
    CHECK(fdps_session_prepare_enemy_action(&session, config.enemy, &action) && action.actor == 1 && action.target == 0);
    CHECK(fdps_session_commit_enemy_action(&session, &action, NULL, NULL, &animation) &&
          animation.strikes == 2 && animation.counterstrikes == 2);
    CHECK(!fdps_session_prepare_enemy_action(&session, config.enemy, &action));
    CHECK(fdps_session_configured_round_ready(&session, false) && fdps_session_finish_round(&session, 17, 5));
    fdps_active_snapshot expected = initial;
    expected.header.turn = 6;
    expected.header.cursor = expected.actors[0].cell = (fdps_saved_cell){1, 1};
    fdps_save_set_unit_hp(&expected.actors[0], 516);
    fdps_save_set_unit_hp(&expected.actors[1], 328);
    expected.actors[0].poison_turns = expected.actors[2].action_lock = 1;
    CHECK(!fdps_session_finish_round(&session, 17, 5) && !memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_save(&session, "weapons-committed.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "weapons-committed.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!session.stat_attacks && !session.weapon_effects && !session.weapon_immunity.configured &&
          !memcmp(snapshot, &expected, sizeof(expected)));

    session.weapon_effects = true;
    actors[0].action_lock = 1;
    actors[1].action_lock = actors[1].poison_turns = 1;
    actors[3].poison_turns = 2;
    fdps_save_set_unit_hp(&actors[1], 30);
    CHECK(fdps_session_begin_route(&session) && !fdps_session_can_commit_wait(&session));
    fdps_session_cancel_route(&session);
    CHECK(fdps_session_round_ready(&session));
    CHECK(fdps_session_finish_round(&session, 17, 6) && !actors[0].action_lock && !actors[0].poison_turns &&
          !actors[2].action_lock && actors[3].poison_turns == 2);
    CHECK(fdps_save_unit_hp(&actors[0]) == 456 && !fdps_save_unit_hp(&actors[1]) &&
          (actors[1].flags & FDPS_SAVED_UNIT_ABSENT) && !actors[1].poison_turns);
    CHECK(fdps_session_begin_route(&session) && fdps_session_can_commit_wait(&session));

    fdps_battle_config_close(&config);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps weapon effects: combo and counter, timing and immunity, retry and rollback, round ticks and save passed");
    return 0;
}

static int check_table_spell_damage(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "target-install/cd1", "target-install/cd2") == 0);
    fdps_battle_config config = {0};
    const char *invalid = "[battle.17]\nspell.1=-1,0,table,4,table\nspell.2=-1,0,heal 3,4,table";
    CHECK(fdps_battle_config_read(&config, invalid, 17, 22, false));
    CHECK(!fdps_battle_config_bind_spell_parameters(&config, &disc) &&
          strstr(SDL_GetError(), "nonpositive HP recovery power (-50)"));
    CHECK(!config.spells[0].spell.damage_from_table && !config.spells[0].spell.mp_cost);
    fdps_battle_config_close(&config);
    char *source = SDL_LoadFile("damage.cfg", NULL);
    CHECK(source);
    bool ok = fdps_battle_config_read(&config, source, 17, 22, false);
    SDL_free(source);
    CHECK(ok && fdps_battle_config_bind_spell_parameters(&config, &disc));
    fdps_spell area = config.spells[0].spell;
    const fdps_spell drain = config.spells[1].spell, line = config.spells[2].spell,
                     landing = config.spells[3].spell, fixed = config.spells[4].spell;
    CHECK(area.damage_from_table && area.damage_power == 200 && area.hit_chance == 100 &&
          drain.damage_from_table && drain.damage_power == -50 && drain.mp_amount == 3 &&
          line.damage_power == INT16_MIN && landing.damage_from_table && !landing.damage_power &&
          !fixed.damage_from_table && fixed.amount == 20);
    fdps_battle_config_close(&config);

    CHECK(fdps_session_begin_load(&session, "damage.sav", 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    const fdps_active_snapshot initial = *snapshot;
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_begin_route(&session));

    fdps_spell single = area;
    single.range_from_table = single.radius_from_table = false;
    single.radius = 0;
    session.active.has_movement_costs = false;
    CHECK(!fdps_session_begin_spell_targets(&session, single) && strstr(SDL_GetError(), "damage needs PROMAP.DAT"));
    CHECK(!fdps_session_has_spell_targets(&session) && !session.random_seeded && !memcmp(snapshot, &initial, sizeof(initial)));
    session.active.has_movement_costs = true;
    CHECK(fdps_session_move_cursor(&session, 0, 1));
    area.hit_chance = 50;
    CHECK(fdps_session_begin_spell_targets(&session, area) && fdps_session_select_target(&session, 2, 1));
    CHECK(fdps_session_spell_effects(&session, effects) == 2 && effects[0].actor == 1 && effects[1].actor == 2);
    CHECK(effects[0].damage_min == 153 && effects[0].damage == 169 && effects[1].damage_min == 405 && effects[1].damage == 449);
    fdps_session_cancel_targets(&session);
    CHECK(!session.random_seeded && !memcmp(snapshot, &initial, sizeof(initial)));
    CHECK(fdps_session_begin_spell_targets(&session, area) && fdps_session_select_target(&session, 2, 1));
    actors[1].class_id = FDPS_MOVEMENT_CLASS_COUNT;
    const fdps_active_snapshot invalid_class = *snapshot;
    CHECK(fdps_session_commit_spell(&session) == FDPS_CAST_REJECTED && !session.random_seeded &&
          !memcmp(snapshot, &invalid_class, sizeof(invalid_class)));
    actors[1] = initial.actors[1];

    Uint64 next = UINT64_C(0xc0e36534f29aa01d);
    session.random_state = next;
    session.random_seeded = true;
    CHECK(SDL_rand_r(&next, 100) == 50 && SDL_rand_r(&next, 100) == 49);
    const unsigned damage = 405 + 450 * (unsigned)SDL_rand_r(&next, 100) / 1000;
    CHECK(fdps_session_commit_spell(&session) == FDPS_CAST_PARTIAL && session.random_state == next && !session.route);
    fdps_active_snapshot expected = initial;
    expected.header.cursor = expected.actors[0].cell = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], 2);
    fdps_save_set_unit_hp(&expected.actors[2], (uint16_t)(510 - damage));
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));

    *snapshot = initial;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, drain) && fdps_session_select_target(&session, 1, 2));
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].damage_min == 183 && effects[0].damage == 203);
    CHECK(fdps_session_select_target(&session, 2, 1));
    fdps_combat_stats stats = fdps_save_unit_combat_stats(&actors[1]);
    stats.defense = 200;
    fdps_save_set_unit_combat_stats(&actors[1], stats);
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && !effects[0].damage && effects[0].mp_loss == 3);
    actors[1] = initial.actors[1];
    fdps_save_set_unit_hp(&actors[1], 60);
    fdps_save_set_unit_mp(&actors[1], 2);
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].damage_min == 60 && effects[0].damage == 60 &&
          effects[0].mp_loss == 2);
    (void)SDL_rand_r(&next, 100);
    CHECK(fdps_session_commit_spell(&session) == FDPS_CAST_APPLIED && session.random_state == next);
    CHECK(fdps_save_unit_hp(&actors[0]) == 650 && fdps_save_unit_mp(&actors[0]) == 5 &&
          !fdps_save_unit_hp(&actors[1]) && !fdps_save_unit_mp(&actors[1]) && (actors[1].flags & FDPS_SAVED_UNIT_ABSENT));

    *snapshot = initial;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, landing) && fdps_session_spell_effects(&session, effects) == 2 &&
          !effects[0].damage && !effects[1].damage);
    (void)SDL_rand_r(&next, 100);
    (void)SDL_rand_r(&next, 100);
    CHECK(fdps_session_commit_spell(&session) == FDPS_CAST_APPLIED && session.random_state == next);
    CHECK(fdps_save_unit_mp(&actors[0]) == 5 && fdps_save_unit_hp(&actors[1]) == 360 && fdps_save_unit_hp(&actors[2]) == 510);

    *snapshot = initial;
    CHECK(fdps_session_begin_route(&session) && fdps_session_begin_spell_targets(&session, fixed));
    CHECK(fdps_session_select_target(&session, 2, 1) && fdps_session_commit_spell(&session) == FDPS_CAST_APPLIED);
    CHECK(fdps_save_unit_hp(&actors[1]) == 340 && session.random_state == next);

    *snapshot = initial;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, line) && fdps_session_spell_effects(&session, effects) == 1 &&
          effects[0].damage_min == 360 && effects[0].damage == 360);
    (void)SDL_rand_r(&next, 100);
    CHECK(fdps_session_commit_spell(&session) == FDPS_CAST_APPLIED && session.random_state == next);
    CHECK(fdps_session_finish_round(&session, 17, 5));
    expected = initial;
    expected.header.turn = 6;
    expected.header.cursor = expected.actors[0].cell = (fdps_saved_cell){0, 1};
    fdps_save_set_unit_mp(&expected.actors[0], 5);
    fdps_save_set_unit_hp(&expected.actors[1], 0);
    expected.actors[1].flags |= FDPS_SAVED_UNIT_ABSENT;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_save(&session, "damage-committed.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "damage-committed.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)) && session.random_state == next);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps spell damage: signed power, bounds and caps, area/line/landing, per-hit RNG, drain and save passed");
    return 0;
}

static int check_configured_hinder_spell(void) {
    fdps_battle_config config = {0};
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell=HiNdEr 4,2\nspell_animation=CAST.SAF", 17, 22, false));
    const fdps_spell single = config.spell;
    CHECK(single.kind == FDPS_SPELL_HINDER && single.mp_cost == 4 && single.range == 2 &&
          !single.radius && !single.amount && !single.mp_amount && !strcmp(config.animation, "CAST.SAF"));
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell=hinder 4,2,2\nenemy=guard\nstrike=24", 17, 22, false));
    CHECK(config.spell.kind == FDPS_SPELL_HINDER && config.spell.radius == 2);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    fdps_save_set_unit_mp(&actors[0], 10);
    const fdps_active_snapshot initial = *snapshot;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, single));
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].actor == 1);
    fdps_session_cancel_targets(&session);
    CHECK(memcmp(snapshot, &initial, sizeof(initial)) == 0);

    actors[2].action_lock = 1;
    CHECK(fdps_session_begin_spell_targets(&session, config.spell));
    CHECK(fdps_session_target_count(&session) == 1 && fdps_session_spell_effects(&session, effects) == 1);
    fdps_session_cancel_targets(&session);
    *snapshot = initial;
    CHECK(fdps_session_begin_spell_targets(&session, config.spell));
    CHECK(fdps_session_target_count(&session) == 2 && fdps_session_spell_effects(&session, effects) == 2);
    CHECK(effects[0].actor == 1 && effects[1].actor == 2);
    CHECK(!fdps_session_target_cell(&session, 1, 1) && !fdps_session_target_cell(&session, 0, 1));

    actors[1].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_active_snapshot changed = *snapshot;
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(fdps_session_has_spell_targets(&session) && memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = initial;
    fdps_save_set_unit_mp(&actors[0], 3);
    changed = *snapshot;
    CHECK(!fdps_session_commit_spell(&session) && strstr(SDL_GetError(), "MP"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = initial;

    CHECK(fdps_session_commit_spell(&session));
    fdps_active_snapshot expected = initial;
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    fdps_save_set_unit_mp(&expected.actors[0], 6);
    for (unsigned i = 0; i < 3; ++i) expected.actors[i].flags |= FDPS_SAVED_UNIT_ACTED;
    CHECK(!fdps_session_commit_spell(&session) && memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_enemy_action order = {.stage = 17, .turn = 5, .actor = 1, .landing = {2, 1}, .target = 0};
    CHECK(!fdps_session_commit_enemy_action(&session, &order, fdps_battle_config_attack, &config, NULL));
    CHECK(!fdps_session_prepare_enemy_action(&session, config.enemy, &order) && order.actor == 1);
    CHECK(fdps_session_configured_round_ready(&session, false) && !fdps_session_can_save(&session, 0));
    CHECK(fdps_session_finish_round(&session, 17, 5));
    expected.header.turn = 6;
    for (unsigned i = 0; i < 3; ++i) expected.actors[i].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(!fdps_session_finish_round(&session, 17, 5) && memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_save(&session, "hinder-round.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "hinder-round.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);

    CHECK(fdps_session_begin_route(&session) && fdps_session_commit_wait(&session));
    CHECK(fdps_session_prepare_enemy_action(&session, config.enemy, &order));
    CHECK(order.turn == 6 && order.actor == 1 && order.target == 0);
    CHECK(fdps_session_commit_enemy_action(&session, &order, fdps_battle_config_attack, &config, NULL));
    CHECK(fdps_save_unit_hp(&actors[0]) == 576);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps configured hinder spell: single and area selection, stale target, blocked enemy phase, next round and save passed");
    return 0;
}

static int check_configured_drain_spell(void) {
    fdps_battle_config config = {0};
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell=DrAiN 4,2,0,12\nspell_animation=CAST.SAF", 17, 22, false));
    const fdps_spell mp_only = config.spell;
    CHECK(mp_only.kind == FDPS_SPELL_DRAIN && mp_only.mp_cost == 4 && mp_only.range == 2 &&
          !mp_only.radius && !mp_only.amount && mp_only.mp_amount == 12 && !strcmp(config.animation, "CAST.SAF"));
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell=drain 4,2,400,0", 17, 22, false));
    const fdps_spell hp_only = config.spell;
    CHECK(hp_only.kind == FDPS_SPELL_DRAIN && hp_only.amount == 400 && !hp_only.mp_amount);
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell=drain 4,2,60,5,2", 17, 22, false));
    CHECK(config.spell.kind == FDPS_SPELL_DRAIN && config.spell.radius == 2);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    fdps_save_set_unit_max_hp(&actors[0], 700);
    fdps_save_set_unit_mp(&actors[0], 10);
    fdps_save_set_unit_max_mp(&actors[0], 11);
    fdps_save_set_unit_hp(&actors[1], 24);
    fdps_save_set_unit_mp(&actors[1], 7);
    fdps_save_set_unit_mp(&actors[2], 0);
    fdps_save_set_unit_mp(&actors[3], 4);
    fdps_save_set_unit_mp(&actors[4], 9);
    const fdps_active_snapshot initial = *snapshot;

    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, hp_only));
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].actor == 1);
    CHECK(effects[0].damage == 24 && !effects[0].mp_loss);
    fdps_session_cancel_targets(&session);
    CHECK(memcmp(snapshot, &initial, sizeof(initial)) == 0);

    CHECK(fdps_session_begin_spell_targets(&session, mp_only));
    CHECK(fdps_session_target_count(&session) == 1 && fdps_session_spell_effects(&session, effects) == 1);
    CHECK(effects[0].actor == 1 && !effects[0].damage && effects[0].mp_loss == 7);
    fdps_save_set_unit_mp(&actors[1], 0);
    fdps_active_snapshot changed = *snapshot;
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(fdps_session_has_spell_targets(&session) && memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = initial;
    CHECK(fdps_session_commit_spell(&session));
    fdps_active_snapshot expected = initial;
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(&expected.actors[0], 11);
    fdps_save_set_unit_mp(&expected.actors[1], 0);
    CHECK(!fdps_session_commit_spell(&session) && memcmp(snapshot, &expected, sizeof(expected)) == 0);

    *snapshot = initial;
    fdps_save_set_unit_mp(&actors[2], 3);
    expected = *snapshot;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, config.spell));
    CHECK(fdps_session_target_count(&session) == 2 && fdps_session_spell_effects(&session, effects) == 2);
    CHECK(effects[0].actor == 1 && effects[0].damage == 24 && effects[0].mp_loss == 5);
    CHECK(effects[1].actor == 2 && effects[1].damage == 60 && effects[1].mp_loss == 3);
    session.experience_per_action = 1;
    actors[0].level = 1;
    actors[0].experience = FDPS_EXPERIENCE_PER_LEVEL;
    changed = *snapshot;
    CHECK(!fdps_session_commit_spell(&session) && strstr(SDL_GetError(), "experience"));
    CHECK(fdps_session_has_spell_targets(&session) && memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = expected;
    session.experience_per_action = 0;

    CHECK(fdps_session_commit_spell(&session));
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_hp(&expected.actors[0], 684);
    fdps_save_set_unit_mp(&expected.actors[0], 11);
    fdps_save_set_unit_hp(&expected.actors[1], 0);
    fdps_save_set_unit_mp(&expected.actors[1], 2);
    expected.actors[1].flags |= FDPS_SAVED_UNIT_ABSENT;
    fdps_save_set_unit_hp(&expected.actors[2], 450);
    fdps_save_set_unit_mp(&expected.actors[2], 0);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_enemy_action wait;
    CHECK(fdps_session_prepare_enemy_action(&session, FDPS_ENEMY_WAIT, &wait) && wait.actor == 2);
    CHECK(fdps_session_commit_enemy_action(&session, &wait, NULL, NULL, NULL));
    CHECK(fdps_session_configured_round_ready(&session, false) && fdps_session_finish_round(&session, 17, 5));
    expected.header.turn = 6;
    expected.actors[0].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_save(&session, "drain-round.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "drain-round.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);

    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps configured drain spell: HP/MP loss caps, cancellation, stale target, atomic area commit and save passed");
    return 0;
}

static int advance_status_round(fdps_session *session, unsigned turn) {
    CHECK(fdps_session_move_cursor(session, 1, 0) && fdps_session_begin_route(session));
    CHECK(fdps_session_commit_wait(session));
    for (unsigned actor = 1; actor <= 2; ++actor) {
        fdps_enemy_action wait;
        CHECK(fdps_session_prepare_enemy_action(session, FDPS_ENEMY_WAIT, &wait) && wait.actor == actor);
        CHECK(fdps_session_commit_enemy_action(session, &wait, NULL, NULL, NULL));
    }
    CHECK(fdps_session_finish_round(session, 17, turn) && fdps_session_move_cursor(session, -1, 0));
    return 0;
}

static int check_configured_status_spells(void) {
    fdps_battle_config config;
    static const char *invalid[] = {
        "boost4,2,7", "boost 0,2,7", "boost 4,0,7", "boost 4,2,0", "boost 4,2,-1", "boost 4,2,8",
        "boost 4,2,7,0", "boost 4,2,7,256", "boost 4,2,7,1,2", "dispel 4,2", "dispel 4,2,8",
    };
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[80];
        SDL_snprintf(source, sizeof(source), "[battle.17]\nspell=%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false) && !config.spell.mp_cost);
    }
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell=BOost 4,2,4", 17, 22, false));
    CHECK(config.spell.boosts == FDPS_BOOST_ACCURACY && !config.spell.radius && !config.spell.amount);
    fdps_battle_config_close(&config);
    const char *source = "[battle.17]\nspell.1 = 0,12,boost 4,2,7,2\nspell.3=-1,0,dispel 2,2,5,2";
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false));
    const fdps_spell boost = config.spells[0].spell, dispel = config.spells[2].spell;
    CHECK(boost.kind == FDPS_SPELL_BOOST && boost.radius == 2 && boost.boosts == FDPS_BOOST_ALL);
    CHECK(dispel.kind == FDPS_SPELL_DISPEL && dispel.radius == 2 &&
          dispel.boosts == (FDPS_BOOST_ATTACK | FDPS_BOOST_ACCURACY));
    fdps_battle_config_close(&config);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *caster = &snapshot->actors[0], *ally = &snapshot->actors[3];
    caster->level = 12;
    caster->experience = 90;
    caster->attack_boost = caster->accuracy_boost = 0;
    fdps_save_set_unit_combat_stats(caster, (fdps_combat_stats){284, 156, 6, -5});
    fdps_save_set_unit_max_hp(caster, 620);
    fdps_save_set_unit_mp(caster, 11);
    fdps_save_set_unit_max_mp(caster, 16);
    ally->side = FDPS_PLAYER_SIDE;
    ally->attack_boost = 9;
    ally->defense_boost = ally->accuracy_boost = 0;
    fdps_save_set_unit_base_stats(ally, (fdps_base_stats){-100, 20, -5});
    fdps_save_set_unit_combat_stats(ally, (fdps_combat_stats){-114, 20, -5, -5});
    fdps_saved_unit *enemy = &snapshot->actors[1], *second_enemy = &snapshot->actors[2];
    enemy->attack_boost = 7;
    enemy->defense_boost = 2;
    enemy->accuracy_boost = 3;
    fdps_save_set_unit_base_stats(enemy, (fdps_base_stats){116, 30, 5});
    fdps_save_set_unit_combat_stats(enemy, (fdps_combat_stats){133, 34, 20, 20});
    second_enemy->attack_boost = 0;
    second_enemy->defense_boost = 9;
    second_enemy->accuracy_boost = 2;
    fdps_save_set_unit_base_stats(second_enemy, (fdps_base_stats){30, -100, -4});
    fdps_save_set_unit_combat_stats(second_enemy, (fdps_combat_stats){30, -114, 11, 11});
    session.experience_per_action = 20;

    fdps_active_snapshot expected = *snapshot;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    fdps_spell malformed = boost;
    malformed.amount = 1;
    CHECK(!fdps_session_begin_spell_targets(&session, malformed) && !fdps_session_target_count(&session));
    CHECK(fdps_session_begin_spell_targets(&session, boost) && fdps_session_target_count(&session) == 2);
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_spell_effects(&session, effects) == 2);
    CHECK(effects[0].actor == 0 && effects[0].cell.y == 1 &&
          effects[0].boosts == (FDPS_BOOST_ATTACK | FDPS_BOOST_ACCURACY));
    CHECK(effects[1].actor == 3 && effects[1].boosts == (FDPS_BOOST_DEFENSE | FDPS_BOOST_ACCURACY));
    CHECK(!fdps_session_select_target(&session, 2, 1));
    fdps_session_cancel_targets(&session);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)) && fdps_session_cursor(&session).y == 1);

    CHECK(fdps_session_begin_spell_targets(&session, boost));
    caster->attack_boost = 7;
    caster->accuracy_boost = 1;
    fdps_active_snapshot changed = *snapshot;
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &changed, sizeof(changed)));
    *snapshot = expected;
    ally->items[7] = (fdps_saved_item){FDPS_SAVED_ITEM_EQUIPPED, UINT8_MAX};
    changed = *snapshot;
    CHECK(!fdps_session_commit_spell(&session) && strstr(SDL_GetError(), "Invalid equipped item"));
    CHECK(fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &changed, sizeof(changed)));
    *snapshot = expected;
    CHECK(fdps_session_commit_spell(&session) && !fdps_session_commit_spell(&session));
    fdps_saved_unit *grown = &expected.actors[0];
    grown->cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    grown->flags |= FDPS_SAVED_UNIT_ACTED;
    grown->level = 13;
    grown->experience = 10;
    grown->attack_boost = grown->accuracy_boost = 1;
    fdps_save_set_unit_base_stats(grown, (fdps_base_stats){263, 129, 3});
    fdps_save_set_unit_combat_stats(grown, (fdps_combat_stats){330, 161, 27, 16});
    fdps_save_set_unit_hp(grown, 605);
    fdps_save_set_unit_max_hp(grown, 625);
    fdps_save_set_unit_mp(grown, 9);
    fdps_save_set_unit_max_mp(grown, 18);
    expected.actors[3].defense_boost = expected.actors[3].accuracy_boost = 1;
    fdps_save_set_unit_combat_stats(&expected.actors[3], (fdps_combat_stats){-114, 23, 10, 10});
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));

    CHECK(advance_status_round(&session, 5) == 0);
    expected.header.turn = 6;
    grown->flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    session.experience_per_action = 0;
    CHECK(fdps_session_begin_route(&session) && !fdps_session_begin_spell_targets(&session, boost));
    CHECK(fdps_session_begin_spell_targets(&session, dispel) && fdps_session_target_count(&session) == 2);
    CHECK(fdps_session_spell_effects(&session, effects) == 2 && effects[0].actor == 1 && effects[1].actor == 2);
    CHECK(effects[0].boosts == dispel.boosts && effects[1].boosts == FDPS_BOOST_ACCURACY);
    CHECK(fdps_session_commit_spell(&session));
    grown->flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_mp(grown, 7);
    expected.actors[1].attack_boost = expected.actors[1].accuracy_boost = expected.actors[2].accuracy_boost = 0;
    fdps_save_set_unit_combat_stats(&expected.actors[1], (fdps_combat_stats){116, 34, 5, 5});
    fdps_save_set_unit_combat_stats(&expected.actors[2], (fdps_combat_stats){30, -114, -4, -4});
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(advance_status_round(&session, 6) == 0);
    expected.header.turn = 7;
    grown->flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_save(&session, "status-round.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "status-round.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(fdps_session_begin_route(&session) && !fdps_session_begin_spell_targets(&session, dispel));
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps configured status spells: selective buffs and dispels, late failure rollback, growth and save passed");
    return 0;
}

static int check_configured_revive_spell(void) {
    fdps_battle_config config;
    static const char *invalid[] = {
        "revive1,1,70", "revive 0,1,70", "revive 1,0,70", "revive 1,256,70",
        "revive 1,1", "revive 1,1,0", "revive 1,1,65536", "revive 1,1,70,2",
    };
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[80];
        SDL_snprintf(source, sizeof(source), "[battle.17]\nspell=%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false) && !config.spell.mp_cost);
    }
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell=REVIVE 4,1,70", 17, 22, false));
    const fdps_spell revive = config.spell;
    CHECK(revive.kind == FDPS_SPELL_REVIVE && revive.mp_cost == 4 && revive.range == 1 &&
          revive.amount == 70 && !revive.radius);
    fdps_battle_config_close(&config);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *caster = &snapshot->actors[0], *ally = &snapshot->actors[4];
    ally->side = FDPS_PLAYER_SIDE;
    ally->flags = FDPS_SAVED_UNIT_ABSENT | 0x40;
    fdps_save_set_unit_max_hp(ally, 42);
    fdps_save_set_unit_mp(ally, 7);
    fdps_save_set_unit_mp(caster, 9);
    session.experience_per_action = 20;
    caster->level = 12;
    caster->experience = 60;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(!fdps_session_begin_spell_targets(&session, revive));
    fdps_session_cancel_route(&session);

    ally->flags = 0x40;
    fdps_save_set_unit_hp(ally, 40);
    CHECK(fdps_session_damage_unit(&session, 4, 40));
    CHECK(ally->flags == (FDPS_SAVED_UNIT_ABSENT | 0x40) && !fdps_save_unit_hp(ally));
    bool alive = true;
    CHECK(fdps_session_unit_alive(&session, 4, &alive) && !alive);
    fdps_active_snapshot expected = *snapshot;
    CHECK(fdps_session_begin_route(&session) && !fdps_session_begin_spell_targets(&session, revive));
    CHECK(fdps_session_move_cursor(&session, 0, 2) && fdps_session_can_commit_wait(&session));
    CHECK(!fdps_session_begin_spell_targets(&session, revive));
    CHECK(fdps_session_move_cursor(&session, 0, -1));
    fdps_spell malformed = revive;
    malformed.radius = 2;
    CHECK(!fdps_session_begin_spell_targets(&session, malformed));
    CHECK(fdps_session_begin_spell_targets(&session, revive) && fdps_session_target_count(&session) == 1);
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_spell_effects(&session, effects) == 1 && effects[0].actor == 4 &&
          effects[0].cell.x == 0 && effects[0].cell.y == 2 && effects[0].recovery.hp == 42);
    CHECK(!fdps_session_actor_at(&session, 0, 2) && !memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_cancel_targets(&session);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)) && fdps_session_cursor(&session).y == 1);
    CHECK(fdps_session_begin_spell_targets(&session, revive));
    snapshot->actors[3].cell = ally->cell;
    fdps_active_snapshot changed = *snapshot;
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &changed, sizeof(changed)));
    *snapshot = expected;
    CHECK(fdps_session_commit_spell(&session) && !fdps_session_commit_spell(&session));

    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    expected.actors[0].experience = 80;
    fdps_save_set_unit_mp(&expected.actors[0], 5);
    expected.actors[4].flags = 0x40 | FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_hp(&expected.actors[4], 42);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_unit_alive(&session, 4, &alive) && alive);
    CHECK(fdps_session_actor_at(&session, 0, 2) == ally && !fdps_session_can_save(&session, 0));
    CHECK(fdps_session_move_cursor(&session, 0, 1) && fdps_session_begin_route(&session));
    CHECK(!fdps_session_can_commit_wait(&session));
    fdps_session_cancel_route(&session);
    CHECK(fdps_session_configured_round_ready(&session, true));
    for (unsigned i = 1; i <= 2; ++i) {
        fdps_enemy_action wait;
        CHECK(fdps_session_prepare_enemy_action(&session, FDPS_ENEMY_WAIT, &wait) && wait.actor == i);
        CHECK(fdps_session_commit_enemy_action(&session, &wait, NULL, NULL, NULL));
    }
    CHECK(fdps_session_finish_round(&session, 17, 5) && !fdps_session_configured_round_ready(&session, true));
    expected.header.turn = 6;
    expected.header.cursor.y = 2;
    expected.actors[0].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    expected.actors[4].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_save(&session, "revive-round.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "revive-round.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_begin_route(&session) && fdps_session_can_commit_wait(&session));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps configured revive spell: empty cell recheck, capped HP, next turn and save passed");
    return 0;
}

static int check_configured_experience(void) {
    fdps_battle_config config;
    const char *invalid[] = {"0", "-1", "101", "20,40", "20\nExperience=100"};
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[80];
        SDL_snprintf(source, sizeof(source), "[battle.17]\nexperience=%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false) && !config.experience);
        CHECK(strstr(SDL_GetError(), "Invalid [battle.17] experience") ||
              strstr(SDL_GetError(), "Invalid [battle.17] Experience"));
    }
    const char *source = "[battle.17]\nexperience=20\nspell.13=0,13,3,2,40\n"
                         "[battle.18]\nexperience=100\n[outro.17]\nexperience=99";
    CHECK(fdps_battle_config_read(&config, source, 17, 22, true) && !config.experience);
    CHECK(fdps_battle_config_read(&config, source, 18, 16, false) && config.experience == 100);
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false) && config.experience == 20);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    session.experience_per_action = config.experience;
    const fdps_spell learned = config.spells[12].spell;
    fdps_battle_config_close(&config);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *attacker = &snapshot->actors[0];
    fdps_save_set_unit_max_hp(attacker, 620);
    fdps_save_set_unit_mp(attacker, 6);
    fdps_save_set_unit_max_mp(attacker, 8);
    attacker->level = 12;
    attacker->experience = 90;
    CHECK(!fdps_spell_available(&learned, attacker));
    const fdps_base_stats base = fdps_save_unit_base_stats(attacker);
    CHECK(base.attack == 260 && base.defense == 125 && base.accuracy == -3);
    fdps_saved_unit projected = *attacker;
    fdps_save_set_unit_base_stats(&projected, (fdps_base_stats){INT16_MAX, INT16_MIN, INT16_MAX});
    projected.attack_boost = projected.defense_boost = 0;
    CHECK(fdps_resume_refresh_combat_stats(&disc, &projected));
    fdps_combat_stats stats = fdps_save_unit_combat_stats(&projected);
    CHECK(stats.attack == -32745 && stats.defense == -32757 && stats.accuracy == -32745 && stats.evasion == -32756);
    projected = *attacker;
    memset(projected.items, 0, sizeof(projected.items));
    fdps_save_set_unit_base_stats(&projected, (fdps_base_stats){100, -100, -20});
    CHECK(fdps_resume_refresh_combat_stats(&disc, &projected));
    stats = fdps_save_unit_combat_stats(&projected);
    CHECK(stats.attack == 114 && stats.defense == -114 && stats.accuracy == -5 && stats.evasion == -5);
    const fdps_active_snapshot initial = *snapshot;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_targets(&session));
    CHECK(fdps_session_begin_load(&session, "stage18.sav", 0));
    fdps_session_cancel(&session);
    CHECK(session.experience_per_action == 20 && !memcmp(snapshot, &initial, sizeof(initial)));

    attack_fixture fixture = {.damage = {.strike = 250, .counter = 24}};
    fdps_attack_animation animation = {123, 45, false};
    fdps_save_set_unit_max_hp(attacker, UINT16_MAX);
    fdps_active_snapshot overflow = *snapshot;
    CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation));
    CHECK(strstr(SDL_GetError(), "growth stats are out of range"));
    CHECK(animation.attacker_icon == 123 && animation.defender_icon == 45 && !animation.counter);
    CHECK(fdps_session_target_count(&session) == 2 && !memcmp(snapshot, &overflow, sizeof(overflow)));
    *snapshot = initial;
    fdps_save_set_unit_base_stats(attacker, (fdps_base_stats){INT16_MAX, base.defense, base.accuracy});
    overflow = *snapshot;
    CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation));
    CHECK(strstr(SDL_GetError(), "growth stats are out of range"));
    CHECK(animation.attacker_icon == 123 && animation.defender_icon == 45 && !animation.counter);
    CHECK(fdps_session_target_count(&session) == 2 && !memcmp(snapshot, &overflow, sizeof(overflow)));
    *snapshot = initial;
    attacker->items[3].flags |= FDPS_SAVED_ITEM_EMPTY;
    overflow = *snapshot;
    CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation));
    CHECK(strstr(SDL_GetError(), "Invalid equipped item"));
    CHECK(animation.attacker_icon == 123 && animation.defender_icon == 45 && !animation.counter);
    CHECK(fdps_session_target_count(&session) == 2 && !memcmp(snapshot, &overflow, sizeof(overflow)));

    const struct {
        fdps_attack_damage damage;
        uint8_t level, experience, next_level, next_experience;
        uint16_t hp;
    } cases[] = {
        {{.strike = 250, .counter = 24}, 12, 90, 13, 10, 581},
        {{.strike = 250, .counter = 24}, 12, 70, 12, 90, 576},
        {{.strike = 250, .counter = 24}, 39, 90, 40, 0, 581},
        {{.strike = 250, .counter = 24}, 40, 0, 40, 0, 576},
        {{.strike = 250, .counter = 600}, 12, 90, 12, 90, 0},
        {{.countered = true}, 12, 90, 12, 90, 600}
    };
    for (size_t i = 0; i < SDL_arraysize(cases); ++i) {
        *snapshot = initial;
        if (i) {
            CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
            CHECK(fdps_session_begin_targets(&session));
        }
        attacker->level = cases[i].level;
        attacker->experience = cases[i].experience;
        fixture.damage = cases[i].damage;
        fdps_active_snapshot expected = *snapshot;
        fdps_saved_unit *grown = &expected.actors[0];
        grown->cell = expected.header.cursor = (fdps_saved_cell){0, 1};
        grown->flags |= FDPS_SAVED_UNIT_ACTED;
        if (!cases[i].hp) grown->flags |= FDPS_SAVED_UNIT_ABSENT;
        grown->level = cases[i].next_level;
        grown->experience = cases[i].next_experience;
        fdps_save_set_unit_hp(grown, cases[i].hp);
        if (cases[i].next_level != cases[i].level) {
            fdps_save_set_unit_base_stats(grown, (fdps_base_stats){263, 129, 3});
            fdps_save_set_unit_combat_stats(grown, (fdps_combat_stats){330, 161, 27, 16});
            fdps_save_set_unit_max_hp(grown, 625);
            fdps_save_set_unit_mp(grown, 8);
            fdps_save_set_unit_max_mp(grown, 10);
        }
        fdps_save_set_unit_hp(&expected.actors[1], (uint16_t)(360 - cases[i].damage.strike));
        CHECK(fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation));
        CHECK(!fdps_session_commit_attack(&session, resolve_fixture_attack, &fixture, &animation));
        CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
        if (i == 0) CHECK(fdps_spell_available(&learned, attacker));
    }
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!session.experience_per_action);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps experience: signed growth, equipped stats, low-word storage, overflow rollback, cap and exclusions passed");
    return 0;
}

static int check_configured_area_spell(void) {
    fdps_battle_config config = {0};
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell=4,1,400,1", 17, 22, false));
    CHECK(config.spell.kind == FDPS_SPELL_DAMAGE && config.spell.radius == 1);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    session.experience_per_action = 20;
    actors[0].level = 12;
    actors[0].experience = 70;
    fdps_save_set_unit_mp(&actors[0], 10);
    fdps_save_set_unit_max_mp(&actors[0], 10);
    actors[1].cell = (fdps_saved_cell){1, 1};
    actors[2].cell = (fdps_saved_cell){2, 1};
    actors[3].cell = (fdps_saved_cell){1, 2};
    actors[4].cell = (fdps_saved_cell){1, 0};
    actors[5] = actors[2];
    actors[5].cell = (fdps_saved_cell){2, 2};
    snapshot->header.actor_count = 6;
    const fdps_active_snapshot initial = *snapshot;

    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, config.spell));
    CHECK(fdps_session_target_count(&session) == 1 && fdps_session_target_cell(&session, 1, 1));
    fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
    CHECK(fdps_session_spell_effects(&session, effects) == 2);
    CHECK(effects[0].actor == 1 && effects[0].damage == 400 && effects[0].cell.x == 1 && effects[0].cell.y == 1);
    CHECK(effects[1].actor == 2 && effects[1].damage == 400 && effects[1].cell.x == 2 && effects[1].cell.y == 1);
    fdps_session_cancel_targets(&session);
    CHECK(!fdps_session_spell_effects(&session, effects) && memcmp(snapshot, &initial, sizeof(initial)) == 0);
    CHECK(fdps_session_cursor(&session).x == 0 && fdps_session_cursor(&session).y == 1);

    CHECK(fdps_session_begin_spell_targets(&session, config.spell));
    actors[1].cell = (fdps_saved_cell){2, 0};
    const fdps_active_snapshot changed = *snapshot;
    CHECK(!fdps_session_spell_effects(&session, effects) && !fdps_session_commit_spell(&session));
    CHECK(fdps_session_has_spell_targets(&session) && memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = initial;
    CHECK(fdps_session_commit_spell(&session));
    fdps_active_snapshot expected = initial;
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    expected.actors[0].experience = 90;
    fdps_save_set_unit_mp(&expected.actors[0], 6);
    fdps_save_set_unit_hp(&expected.actors[1], 0);
    expected.actors[1].flags |= FDPS_SAVED_UNIT_ABSENT;
    fdps_save_set_unit_hp(&expected.actors[2], 110);
    CHECK(!fdps_session_commit_spell(&session) && memcmp(snapshot, &expected, sizeof(expected)) == 0);

    CHECK(fdps_battle_config_read(&config, "[battle.17]\nspell=recover 4,1,60,20,1", 17, 22, false));
    CHECK(config.spell.kind == FDPS_SPELL_RECOVER && config.spell.radius == 1 && config.spell.mp_amount == 20);
    *snapshot = initial;
    actors[0].experience = 90;
    actors[0].max_hp_le[0] = 0x80;
    actors[0].max_hp_le[1] = 2;
    actors[1].max_hp_le[0] = 0x7c;
    actors[1].max_hp_le[1] = 1;
    actors[1].side = actors[0].side;
    fdps_save_set_unit_mp(&actors[1], 125);
    fdps_save_set_unit_max_mp(&actors[1], 128);
    expected = *snapshot;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_spell_targets(&session, config.spell) && fdps_session_select_target(&session, 1, 1));
    CHECK(fdps_session_spell_effects(&session, effects) == 2);
    CHECK(effects[0].actor == 1 && effects[0].recovery.hp == 20 && effects[0].recovery.mp == 3);
    CHECK(effects[1].actor == 0 && effects[1].recovery.hp == 40 && effects[1].recovery.mp == 4);
    CHECK(effects[1].cell.x == 0 && effects[1].cell.y == 1);
    CHECK(SDL_RenamePath("target-install/MISC.VFS", "target-install/growth-delayed.vfs"));
    const bool rejected = !fdps_session_commit_spell(&session) && strstr(SDL_GetError(), "Cannot open installation MISC.VFS");
    CHECK(SDL_RenamePath("target-install/growth-delayed.vfs", "target-install/MISC.VFS"));
    CHECK(rejected && fdps_session_has_spell_targets(&session) && !memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_commit_spell(&session));
    expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    expected.actors[0].level = 13;
    expected.actors[0].experience = 10;
    fdps_save_set_unit_base_stats(&expected.actors[0], (fdps_base_stats){263, 129, 3});
    fdps_save_set_unit_combat_stats(&expected.actors[0], (fdps_combat_stats){330, 161, 27, 16});
    fdps_save_set_unit_mp(&expected.actors[0], 12);
    fdps_save_set_unit_max_mp(&expected.actors[0], 12);
    fdps_save_set_unit_hp(&expected.actors[0], 645);
    fdps_save_set_unit_max_hp(&expected.actors[0], 645);
    fdps_save_set_unit_hp(&expected.actors[1], 380);
    fdps_save_set_unit_mp(&expected.actors[1], 128);
    CHECK(!fdps_session_commit_spell(&session) && memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps configured area spell: range, cancellation, one award per cast, growth retry and capped healing passed");
    return 0;
}

static int check_configured_heal_item(void) {
    const char *invalid[] = {
        "[battle.17]\nheal_item=-1,80", "[battle.17]\nheal_item=251,80", "[battle.17]\nheal_item=0,0",
        "[battle.17]\nheal_item=0,65536", "[battle.17]\nheal_item=0", "[battle.17]\nheal_item=0,80,1,1,1",
        "[battle.17]\nheal_item=0,0,0", "[battle.17]\nheal_item=0,80,-1",
        "[battle.17]\nheal_item=0,80,65536", "[battle.17]\nheal_item=0,80,",
        "[battle.17]\nheal_item=0,80,0,-1", "[battle.17]\nheal_item=0,80,0,256",
        "[battle.17]\nheal_item=0,80,0,", "[battle.17]\nheal_item=0,0,0,1",
    };
    fdps_battle_config config = {0};
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        CHECK(!fdps_battle_config_read(&config, invalid[i], 17, 22, false));
        CHECK(!config.heal_item.restore_hp && !config.heal_item.restore_mp && !config.heal_item.range &&
              strstr(SDL_GetError(), "heal_item"));
    }
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nheal_item= 0 , 80", 17, 22, false));
    CHECK(config.heal_item.id == 0 && config.heal_item.restore_hp == 80 && !config.heal_item.restore_mp &&
          !config.heal_item.range);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *unit = &snapshot->actors[0];
    unit->max_hp_le[0] = 0x6c;
    unit->max_hp_le[1] = 0x02;
    CHECK(fdps_save_unit_hp(unit) == 600 && fdps_save_unit_max_hp(unit) == 620);
    const fdps_saved_item inventory[] = {
        {FDPS_SAVED_ITEM_EQUIPPED, 0}, {FDPS_SAVED_ITEM_EMPTY, 0}, {0x10, 0}, {0, 0},
        {0, 0}, {0, 5}, {FDPS_SAVED_ITEM_EQUIPPED, 12}, {FDPS_SAVED_ITEM_EMPTY, 231},
    };
    memcpy(unit->items, inventory, sizeof(inventory));
    fdps_active_snapshot initial = *snapshot;
    CHECK(!fdps_session_begin_item(&session, config.heal_item));
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_item(&session, config.heal_item));
    uint8_t item_id = 255;
    fdps_recovery gain = {0};
    CHECK(fdps_session_item_preview(&session, &item_id, &gain) && item_id == 0 && gain.hp == 20 && !gain.mp);
    CHECK(!fdps_session_move_cursor(&session, 1, 0) && !fdps_session_commit_wait(&session));
    CHECK(!fdps_session_begin_targets(&session));
    CHECK(!fdps_session_begin_spell_targets(&session, (fdps_spell){.mp_cost = 1, .amount = 2, .range = 3}));
    CHECK(!memcmp(snapshot, &initial, sizeof(initial)));
    unit->items[3].flags = FDPS_SAVED_ITEM_EQUIPPED;
    fdps_active_snapshot changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "slot changed"));
    CHECK(fdps_session_item_preview(&session, NULL, NULL) && !memcmp(snapshot, &changed, sizeof(changed)));
    *snapshot = initial;
    fdps_session_cancel_item(&session);
    CHECK(!fdps_session_item_preview(&session, NULL, NULL) && fdps_session_can_commit_wait(&session));
    CHECK(fdps_session_cursor(&session).y == 1 && !memcmp(snapshot, &initial, sizeof(initial)));
    fdps_save_set_unit_hp(unit, 620);
    CHECK(!fdps_session_begin_item(&session, config.heal_item) && strstr(SDL_GetError(), "recover HP"));
    fdps_save_set_unit_hp(unit, 0);
    CHECK(!fdps_session_begin_item(&session, config.heal_item) && strstr(SDL_GetError(), "zero HP"));
    fdps_session_cancel_route(&session);

    for (unsigned slot = 0; slot < FDPS_SAVED_ITEM_SLOTS; ++slot) {
        *snapshot = initial;
        unit->items[3].id = unit->items[4].id = 5;
        unit->items[slot] = (fdps_saved_item){0, 0};
        fdps_active_snapshot expected = *snapshot;
        expected.actors[0].cell = expected.header.cursor = (fdps_saved_cell){0, 1};
        expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
        fdps_save_set_unit_hp(&expected.actors[0], 620);
        for (unsigned i = slot; i + 1 < FDPS_SAVED_ITEM_SLOTS; ++i) expected.actors[0].items[i] = unit->items[i + 1];
        expected.actors[0].items[FDPS_SAVED_ITEM_SLOTS - 1].flags = FDPS_SAVED_ITEM_EMPTY;
        CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
        CHECK(fdps_session_begin_item(&session, config.heal_item) && fdps_session_commit_item(&session));
        CHECK(!fdps_session_commit_item(&session) && !session.route);
        CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    }

    CHECK(fdps_battle_config_read(&config, "[battle.17]\nheal_item=0,80,65535", 17, 22, false));
    CHECK(config.heal_item.restore_hp == 80 && config.heal_item.restore_mp == UINT16_MAX);
    *snapshot = initial;
    memset(unit->max_mp_le, 0xff, sizeof(unit->max_mp_le));
    fdps_save_set_unit_mp(unit, UINT16_MAX - 257);
    const fdps_active_snapshot before = *snapshot;
    CHECK(fdps_save_unit_max_mp(unit) == UINT16_MAX);
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_item(&session, config.heal_item));
    CHECK(fdps_session_item_preview(&session, NULL, &gain) && gain.hp == 20 && gain.mp == 257);
    fdps_session_cancel_item(&session);
    CHECK(!fdps_session_item_preview(&session, NULL, NULL) && memcmp(snapshot, &before, sizeof(before)) == 0);

    CHECK(fdps_session_begin_item(&session, config.heal_item));
    fdps_save_set_unit_hp(unit, 620);
    fdps_save_set_unit_mp(unit, UINT16_MAX);
    changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "recover HP or MP"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;
    snapshot->actors[2].cell = (fdps_saved_cell){0, 1};
    changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "route changed"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;

    fdps_active_snapshot expected = before;
    fdps_saved_unit *recovered = &expected.actors[0];
    recovered->cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    recovered->flags |= FDPS_SAVED_UNIT_ACTED;
    fdps_save_set_unit_hp(recovered, 620);
    fdps_save_set_unit_mp(recovered, UINT16_MAX);
    memmove(recovered->items + 3, recovered->items + 4, 4 * sizeof(recovered->items[0]));
    recovered->items[7].flags = FDPS_SAVED_ITEM_EMPTY;
    CHECK(fdps_session_commit_item(&session));
    CHECK(!fdps_session_commit_item(&session) && memcmp(snapshot, &expected, sizeof(expected)) == 0);

    CHECK(fdps_battle_config_read(&config, "[battle.17]\nheal_item = 0 , 0 , 5", 17, 22, false));
    CHECK(!config.heal_item.restore_hp && config.heal_item.restore_mp == 5);
    *snapshot = before;
    fdps_save_set_unit_hp(unit, 620);
    fdps_save_set_unit_mp(unit, 0);
    unit->max_mp_le[0] = 8;
    unit->max_mp_le[1] = 0;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    fdps_save_set_unit_hp(unit, 0);
    changed = *snapshot;
    CHECK(!fdps_session_begin_item(&session, config.heal_item) && memcmp(snapshot, &changed, sizeof(changed)) == 0);
    fdps_save_set_unit_hp(unit, 620);
    CHECK(fdps_session_begin_item(&session, config.heal_item));
    CHECK(fdps_session_item_preview(&session, NULL, &gain) && !gain.hp && gain.mp == 5);
    recovered->max_mp_le[0] = 8;
    recovered->max_mp_le[1] = 0;
    fdps_save_set_unit_mp(recovered, 5);
    CHECK(fdps_session_commit_item(&session) && memcmp(snapshot, &expected, sizeof(expected)) == 0);

    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps healing item: cancellation, stale slot, HP cap and exact eight-slot consumption passed");
    puts("fdps recovery item: mixed and MP-only effects, zero MP, caps, stale route and exact commit passed");
    return 0;
}

static int check_configured_item_targets(void) {
    fdps_battle_config config = {0};
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nheal_item=5,60,6,1", 17, 22, false));
    CHECK(config.heal_item.id == 5 && config.heal_item.range == 1);
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *units = snapshot->actors;
    units[0].items[0] = (fdps_saved_item){0, 5};
    units[0].max_hp_le[0] = 0x80;
    units[0].max_hp_le[1] = 2;
    units[0].max_mp_le[0] = 4;
    units[0].max_mp_le[1] = 0;
    fdps_save_set_unit_mp(&units[0], 3);
    units[1].cell = (fdps_saved_cell){1, 1};
    units[1].side = units[0].side;
    units[1].max_hp_le[0] = 0x7c;
    units[1].max_hp_le[1] = 1;
    units[1].max_mp_le[0] = 8;
    units[1].max_mp_le[1] = 0;
    fdps_save_set_unit_mp(&units[1], 4);
    units[2].cell = (fdps_saved_cell){2, 1};
    units[2].side = units[4].side = units[0].side;
    units[3].cell = (fdps_saved_cell){0, 2};
    for (unsigned i = 2; i < 5; ++i) memset(units[i].max_hp_le, 0xff, sizeof(units[i].max_hp_le));
    const fdps_active_snapshot before = *snapshot;

    CHECK(fdps_session_begin_route(&session) && fdps_session_begin_item(&session, config.heal_item));
    CHECK(fdps_session_target_count(&session) == 1 && !fdps_session_target_cell(&session, 1, 1));
    fdps_session_cancel_targets(&session);
    CHECK(!fdps_session_item_preview(&session, NULL, NULL));
    CHECK(fdps_session_move_cursor(&session, 0, 1) && fdps_session_begin_item(&session, config.heal_item));
    CHECK(fdps_session_target_count(&session) == 2 && fdps_session_target_cell(&session, 0, 1));
    CHECK(!fdps_session_target_cell(&session, 0, 0) && !fdps_session_target_cell(&session, 2, 1));
    CHECK(!fdps_session_select_target(&session, 0, 2));
    fdps_recovery gain;
    CHECK(fdps_session_item_preview(&session, NULL, &gain) && gain.hp == 40 && gain.mp == 1);
    CHECK(fdps_session_focus_target(&session, false) && fdps_session_target_cell(&session, 1, 1));
    CHECK(fdps_session_item_preview(&session, NULL, &gain) && gain.hp == 20 && gain.mp == 4);
    const fdps_saved_unit *user = NULL, *recipient = NULL;
    CHECK(fdps_session_target_pair(&session, &user, &recipient) && user == &units[0] && recipient == &units[1]);
    fdps_attack_animation animation;
    CHECK(!fdps_session_prepare_attack_preview(&session, &animation) && !fdps_session_commit_wait(&session));
    fdps_session_cancel_item(&session);
    CHECK(fdps_session_cursor(&session).x == 0 && fdps_session_cursor(&session).y == 1);
    CHECK(!fdps_session_target_count(&session) && memcmp(snapshot, &before, sizeof(before)) == 0);

    CHECK(fdps_session_begin_item(&session, config.heal_item) && fdps_session_select_target(&session, 1, 1));
    for (unsigned i = 0; i < 5; ++i) {
        *snapshot = before;
        switch (i) {
        case 0: units[1].side = 0; break;
        case 1: units[1].flags |= FDPS_SAVED_UNIT_ABSENT; break;
        case 2: units[1].cell = (fdps_saved_cell){2, 2}; break;
        case 3: fdps_save_set_unit_hp(&units[1], 0); break;
        case 4: fdps_save_set_unit_hp(&units[0], 0); break;
        }
        const fdps_active_snapshot changed = *snapshot;
        CHECK(!fdps_session_commit_item(&session) && fdps_session_item_preview(&session, NULL, NULL));
        CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    }
    *snapshot = before;
    fdps_active_snapshot expected = before;
    fdps_saved_unit *mover = &expected.actors[0];
    mover->cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    mover->flags |= FDPS_SAVED_UNIT_ACTED;
    for (unsigned i = 0; i + 1 < FDPS_SAVED_ITEM_SLOTS; ++i) mover->items[i] = units[0].items[i + 1];
    mover->items[FDPS_SAVED_ITEM_SLOTS - 1].flags = FDPS_SAVED_ITEM_EMPTY;
    fdps_save_set_unit_hp(&expected.actors[1], 380);
    fdps_save_set_unit_mp(&expected.actors[1], 8);
    CHECK(fdps_session_commit_item(&session));
    CHECK(!fdps_session_commit_item(&session) && memcmp(snapshot, &expected, sizeof(expected)) == 0);

    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps targeted item: landing range, selection, five stale cases and exact ally recovery passed");
    return 0;
}

static int check_configured_item_give(void) {
    const char *invalid[] = {
        "[battle.17]\ngive_item=-1,1", "[battle.17]\ngive_item=251,1", "[battle.17]\ngive_item=0,0",
        "[battle.17]\ngive_item=0,256", "[battle.17]\ngive_item=0,1,2", "[battle.17]\ngive_item=0",
    };
    fdps_battle_config config = {0};
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        CHECK(!fdps_battle_config_read(&config, invalid[i], 17, 22, false));
        CHECK(!config.give_item.kind && strstr(SDL_GetError(), "give_item"));
    }
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nheal_item=0,80\ngive_item=0,1", 17, 22, false));
    CHECK(config.heal_item.kind == FDPS_ITEM_HEAL && config.give_item.kind == FDPS_ITEM_GIVE &&
          config.give_item.id == 0 && config.give_item.range == 1);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *units = snapshot->actors;
    units[1].cell = (fdps_saved_cell){1, 1};
    units[1].side = units[0].side;
    units[3].cell = (fdps_saved_cell){0, 2};
    units[3].side = units[0].side;
    memset(units[1].items, 0, sizeof(units[1].items));
    memset(units[3].items, 0, sizeof(units[3].items));
    units[0].items[0] = (fdps_saved_item){FDPS_SAVED_ITEM_EQUIPPED, 0};
    units[0].items[1] = (fdps_saved_item){0, 0};
    units[0].items[2] = (fdps_saved_item){0, 0};
    units[0].items[7] = (fdps_saved_item){0x91, 241};
    units[1].items[2] = (fdps_saved_item){0x90, 231};
    units[1].items[6] = (fdps_saved_item){FDPS_SAVED_ITEM_EMPTY, 200};
    const fdps_active_snapshot before = *snapshot;

    CHECK(fdps_session_begin_route(&session));
    CHECK(!fdps_session_begin_item(&session, config.give_item) && strstr(SDL_GetError(), "free slot"));
    CHECK(fdps_session_move_cursor(&session, 0, 1) && fdps_session_begin_item(&session, config.give_item));
    CHECK(fdps_session_target_count(&session) == 1 && fdps_session_target_cell(&session, 1, 1));
    CHECK(!fdps_session_target_cell(&session, 0, 1) && !fdps_session_target_cell(&session, 0, 2));
    uint8_t id = UINT8_MAX;
    fdps_recovery gain = {99, 99};
    CHECK(fdps_session_item_preview(&session, &id, &gain) == FDPS_ITEM_GIVE && !id && !gain.hp && !gain.mp);
    CHECK(!fdps_session_begin_item(&session, config.heal_item) && !fdps_session_commit_wait(&session));
    fdps_session_cancel_item(&session);
    CHECK(!fdps_session_target_count(&session) && fdps_session_cursor(&session).y == 1);
    CHECK(memcmp(snapshot, &before, sizeof(before)) == 0);

    CHECK(fdps_session_begin_item(&session, config.give_item));
    units[0].items[1].flags = FDPS_SAVED_ITEM_EQUIPPED;
    fdps_active_snapshot changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "slot changed"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;
    units[1].items[2] = (fdps_saved_item){0, 24};
    units[1].items[6] = (fdps_saved_item){0, 25};
    changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "no free slot"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;
    units[1].flags |= FDPS_SAVED_UNIT_ABSENT;
    changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "no longer eligible"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;

    fdps_active_snapshot expected = before;
    fdps_saved_unit *sender = &expected.actors[0];
    sender->cell = expected.header.cursor = (fdps_saved_cell){0, 1};
    sender->flags |= FDPS_SAVED_UNIT_ACTED;
    for (unsigned i = 1; i + 1 < FDPS_SAVED_ITEM_SLOTS; ++i) sender->items[i] = units[0].items[i + 1];
    sender->items[FDPS_SAVED_ITEM_SLOTS - 1].flags = FDPS_SAVED_ITEM_EMPTY;
    expected.actors[1].items[2] = (fdps_saved_item){0, 0};
    CHECK(fdps_session_commit_item(&session));
    CHECK(!fdps_session_commit_item(&session) && memcmp(snapshot, &expected, sizeof(expected)) == 0);
    const char *roots[] = {"cd1", "cd2"};
    const fd2_output_policy policy = {"target-install", fdps_hdd_assets, FDPS_HDD_ASSET_COUNT, roots, SDL_arraysize(roots)};
    CHECK(fdps_save_write_active("targets.sav", snapshot, "give-written.sav", &policy));
    CHECK(fdps_session_begin_load(&session, "give-written.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(memcmp(&session.active.snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps item transfer: cancellation, stale inventory, first empty slot and exact save round-trip passed");
    return 0;
}

static int check_configured_weapon_change(void) {
    fdps_battle_config config = {0};
    const char *invalid[] = {"[battle.17]\nequip_item=-1", "[battle.17]\nequip_item=251", "[battle.17]\nequip_item=7,1"};
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        CHECK(!fdps_battle_config_read(&config, invalid[i], 17, 22, false));
        CHECK(!config.equip_item.kind && strstr(SDL_GetError(), "equip_item"));
    }
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nequip_item=0", 17, 22, false));
    CHECK(config.equip_item.kind == FDPS_ITEM_EQUIP && config.equip_item.id == 0);
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nequip_item=7\nheal_item=5,20\ngive_item=6,3", 17, 22, false));
    CHECK(config.equip_item.kind == FDPS_ITEM_EQUIP && config.equip_item.id == 7 &&
          config.heal_item.kind == FDPS_ITEM_HEAL && config.give_item.kind == FDPS_ITEM_GIVE);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "equip-input.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *unit = &snapshot->actors[0];
    const fdps_active_snapshot before = *snapshot;
    fdps_weapon_range range;
    CHECK(fdps_resume_weapon_range(&disc, unit, &range) == FDPS_WEAPON_RANGE_OK && range.maximum == 2);
    CHECK(fdps_session_begin_route(&session));
    CHECK(!fdps_session_begin_targets(&session) && strstr(SDL_GetError(), "No targets"));
    const fdps_item_action invalid_range = {.kind = FDPS_ITEM_EQUIP, .id = 4};
    CHECK(!fdps_session_begin_item(&session, invalid_range) && strstr(SDL_GetError(), "Invalid range"));
    const fdps_item_action armor = {.kind = FDPS_ITEM_EQUIP, .id = 0};
    unit->items[5].id = 0;
    CHECK(!fdps_session_begin_item(&session, armor) && strstr(SDL_GetError(), "not a valid weapon"));
    *snapshot = before;
    CHECK(fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_begin_item(&session, config.equip_item));
    uint8_t id = 0;
    fdps_recovery gain = {1, 1};
    CHECK(fdps_session_item_preview(&session, &id, &gain) == FDPS_ITEM_EQUIP && id == 7 && !gain.hp && !gain.mp);
    CHECK(!fdps_session_target_count(&session) && !fdps_session_commit_wait(&session));
    fdps_session_cancel_item(&session);
    CHECK(fdps_session_cursor(&session).y == 1 && memcmp(snapshot, &before, sizeof(before)) == 0);

    CHECK(fdps_session_begin_item(&session, config.equip_item));
    unit->items[6].flags |= FDPS_SAVED_ITEM_EMPTY;
    fdps_active_snapshot changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "slot changed"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;
    unit->class_id = 1;
    changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "cannot equip weapon"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    unit->class_id = 36;
    changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "outside PROEQU.DAT"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;
    unit->items[3].id = UINT8_MAX;
    changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "Invalid equipped item"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;
    snapshot->actors[1].cell = (fdps_saved_cell){0, 1};
    changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "route changed"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;

    fdps_active_snapshot expected = before;
    expected.header.cursor = expected.actors[0].cell = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    expected.actors[0].items[2].flags = 8;
    expected.actors[0].items[3].flags = 0;
    expected.actors[0].items[6].flags = 0x44;
    fdps_save_set_unit_combat_stats(&expected.actors[0], (fdps_combat_stats){114, 114, 24, 1});
    CHECK(fdps_session_commit_item(&session) && !fdps_session_commit_item(&session));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0 && !fdps_session_can_save(&session, 0));
    CHECK(fdps_resume_weapon_range(&disc, unit, &range) == FDPS_WEAPON_RANGE_OK && range.maximum == 3);
    for (unsigned i = 1; i < snapshot->header.actor_count; ++i) snapshot->actors[i].flags |= FDPS_SAVED_UNIT_ACTED;
    CHECK(fdps_session_finish_round(&session, 17, 5));
    ++expected.header.turn;
    expected.actors[0].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(fdps_session_save(&session, "equip-written.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "equip-written.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, -1));
    CHECK(fdps_session_begin_targets(&session) && fdps_session_target_count(&session) == 2);
    CHECK(fdps_session_target_cell(&session, 2, 1) && fdps_session_target_cell(&session, 1, 2));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps weapon change: eligibility, preserved armor, derived stats and ranged targets after save passed");
    return 0;
}

static int check_configured_item_discard(void) {
    fdps_battle_config config = {0};
    const char *invalid[] = {"[battle.17]\ndiscard_item=-1", "[battle.17]\ndiscard_item=251", "[battle.17]\ndiscard_item=7,1"};
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        CHECK(!fdps_battle_config_read(&config, invalid[i], 17, 22, false));
        CHECK(!config.discard_item.kind && strstr(SDL_GetError(), "discard_item"));
    }
    CHECK(fdps_battle_config_read(&config, "[battle.17]\ndiscard_item=0", 17, 22, false));
    CHECK(config.discard_item.kind == FDPS_ITEM_DISCARD && config.discard_item.id == 0);
    CHECK(fdps_battle_config_read(&config, "[battle.17]\ndiscard_item=7\nequip_item=7\ngive_item=6,3\nheal_item=5,20", 17, 22, false));
    CHECK(config.discard_item.kind == FDPS_ITEM_DISCARD && config.discard_item.id == 7 &&
          config.equip_item.kind == FDPS_ITEM_EQUIP && config.heal_item.kind == FDPS_ITEM_HEAL &&
          config.give_item.kind == FDPS_ITEM_GIVE);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "equip-input.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *unit = &snapshot->actors[0];
    CHECK(fdps_resume_equip_weapon(&disc, unit, 6));
    const fdps_active_snapshot before = *snapshot;
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    unit->items[6].flags |= FDPS_SAVED_ITEM_EMPTY;
    unit->items[7].flags |= FDPS_SAVED_ITEM_EMPTY;
    CHECK(!fdps_session_begin_item(&session, config.discard_item) && strstr(SDL_GetError(), "no matching item"));
    *snapshot = before;
    CHECK(fdps_session_begin_item(&session, config.discard_item));
    uint8_t id = 0;
    fdps_recovery gain = {1, 1};
    CHECK(fdps_session_item_preview(&session, &id, &gain) == FDPS_ITEM_DISCARD && id == 7 && !gain.hp && !gain.mp);
    CHECK(fdps_session_item_preview_equipped(&session) && !fdps_session_target_count(&session));
    CHECK(!fdps_session_commit_wait(&session) && !fdps_session_begin_item(&session, config.equip_item));
    fdps_session_cancel_item(&session);
    CHECK(!fdps_session_item_preview_equipped(&session));
    CHECK(fdps_session_cursor(&session).y == 1 && memcmp(snapshot, &before, sizeof(before)) == 0);

    CHECK(fdps_session_begin_item(&session, config.discard_item));
    unit->items[6].flags &= (uint8_t)~FDPS_SAVED_ITEM_EQUIPPED;
    fdps_active_snapshot changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "slot changed"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;
    unit->items[6].id = 6;
    changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "slot changed"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;
    snapshot->actors[1].cell = (fdps_saved_cell){0, 1};
    changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "route changed"));
    CHECK(memcmp(snapshot, &changed, sizeof(changed)) == 0);
    *snapshot = before;

    unit->items[1].id = UINT8_MAX;
    changed = *snapshot;
    CHECK(!fdps_session_commit_item(&session) && strstr(SDL_GetError(), "Invalid equipped item"));
    CHECK(fdps_session_item_preview_equipped(&session) && !memcmp(snapshot, &changed, sizeof(changed)));
    *snapshot = before;

    fdps_active_snapshot expected = before;
    expected.header.cursor = expected.actors[0].cell = (fdps_saved_cell){0, 1};
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    expected.actors[0].items[6] = before.actors[0].items[7];
    expected.actors[0].items[7].flags = FDPS_SAVED_ITEM_EMPTY;
    fdps_save_set_unit_combat_stats(&expected.actors[0], (fdps_combat_stats){290, 162, 17, 4});
    CHECK(fdps_session_commit_item(&session) && !fdps_session_commit_item(&session));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0 && !fdps_session_can_save(&session, 0));
    fdps_weapon_range range;
    CHECK(fdps_resume_weapon_range(&disc, unit, &range) == FDPS_WEAPON_RANGE_NONE);
    for (unsigned i = 1; i < snapshot->header.actor_count; ++i) snapshot->actors[i].flags |= FDPS_SAVED_UNIT_ACTED;
    CHECK(fdps_session_finish_round(&session, 17, 5));
    ++expected.header.turn;
    expected.actors[0].flags &= (uint8_t)~FDPS_SAVED_UNIT_ACTED;
    CHECK(fdps_session_save(&session, "discard-written.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "discard-written.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);

    unit->items[6].flags = FDPS_SAVED_ITEM_EMPTY;
    unit->items[7].flags = 4;
    expected = *snapshot;
    expected.actors[0].items[7].flags = FDPS_SAVED_ITEM_EMPTY;
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    CHECK(fdps_session_begin_route(&session) && fdps_session_begin_item(&session, config.discard_item));
    CHECK(!fdps_session_item_preview_equipped(&session));
    CHECK(fdps_session_commit_item(&session) && memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps item discard: visible slot selection, stale flags and route, duplicate and final slot preservation passed");
    return 0;
}

static int check_configured_shop(void) {
    fdps_battle_config config;
    const char *invalid[] = {
        "shop.251=1,2", "shop.7=0,0", "shop.7=65536,0", "shop.7=0,-1",
        "shop.7=50", "shop.7=1,2,3", "shop.7=40,0\nShop.07=0,25"
    };
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[100];
        SDL_snprintf(source, sizeof(source), "[battle.17]\n%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false) && !config.shop_count);
        CHECK(strstr(SDL_GetError(), "Invalid [battle.17]"));
    }
    const char *source = "[battle.16]\nshop.3=999,0\n[battle.17]\nshop.0=0,20\nshop.250=55,65535\nshop.7=0,12";
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false) && config.shop_count == 3);
    CHECK(config.shop[0].sell == 20 && config.shop[250].buy == 55 && config.shop[250].sell == UINT16_MAX);
    CHECK(!config.shop[0].buy && !config.shop[3].buy && config.shop[7].sell == 12);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "equip-input.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *unit = &snapshot->actors[0];
    SDL_memcpy(snapshot->header.funds_le, "\x50\0\0\0", 4);
    const fdps_active_snapshot before = *snapshot;
    CHECK(fdps_session_preparation_actor(&session, 0) == unit && !fdps_session_preparation_actor(&session, 1));
    CHECK(!fdps_session_preparation_actor(&session, FDPS_SAVE_ACTOR_CAPACITY));
    CHECK(!fdps_session_shop_trade(&session, 0, 251, -55, true));
    CHECK(!fdps_session_shop_trade(&session, 0, 250, 0, true));
    CHECK(!fdps_session_shop_trade(&session, 0, 250, -81, true) && strstr(SDL_GetError(), "out of range"));
    CHECK(!fdps_session_shop_trade(&session, 0, 0, config.shop[0].sell, true) && strstr(SDL_GetError(), "unequipped"));
    CHECK(!fdps_session_shop_trade(&session, 1, 250, -55, true));
    CHECK(fdps_session_begin_route(&session) && !fdps_session_shop_trade(&session, 0, 250, -55, true));
    fdps_session_cancel_route(&session);
    CHECK(fdps_session_begin_active(&session, &before) && !fdps_session_shop_trade(&session, 0, 250, -55, true));
    fdps_session_cancel(&session);
    CHECK(session.active.has_item_table);
    session.active.has_item_table = false;
    CHECK(!fdps_session_shop_trade(&session, 0, 250, -55, true) && strstr(SDL_GetError(), "ITEM.DAT"));
    session.active.has_item_table = true;
    CHECK(fdps_session_shop_trade(&session, 0, 250, -55, false));
    CHECK(memcmp(snapshot, &before, sizeof(before)) == 0 && fdps_session_funds(&session) == 80);

    fdps_active_snapshot expected = before;
    expected.header.funds_le[0] = 25;
    expected.actors[0].items[4] = (fdps_saved_item){0, 250};
    CHECK(fdps_session_shop_trade(&session, 0, 250, -config.shop[250].buy, true));
    CHECK(!fdps_session_shop_trade(&session, 0, 250, -55, true) && strstr(SDL_GetError(), "empty item slot"));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);

    SDL_memset(snapshot->header.funds_le, 0xff, 4);
    CHECK(fdps_session_funds(&session) == UINT32_MAX);
    CHECK(!fdps_session_shop_trade(&session, 0, 7, config.shop[7].sell, true) && strstr(SDL_GetError(), "out of range"));
    CHECK(fdps_session_funds(&session) == UINT32_MAX);
    SDL_memcpy(snapshot->header.funds_le, expected.header.funds_le, 4);
    CHECK(fdps_session_shop_trade(&session, 0, 7, config.shop[7].sell, false));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    expected.header.funds_le[0] = 37;
    expected.actors[0].items[6] = expected.actors[0].items[7];
    expected.actors[0].items[7].flags = FDPS_SAVED_ITEM_EMPTY;
    CHECK(fdps_session_shop_trade(&session, 0, 7, config.shop[7].sell, true));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_save(&session, "shop-written.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "shop-written.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps preparation shop: preview, balance limits, equipped and full inventory checks, save round trip passed");
    return 0;
}

static int check_configured_tavern(void) {
    fdps_battle_config config;
    const char *invalid[] = {
        "tavern_dialogue=", "tavern_dialogue=LONG_FILENAME.TXT", "tavern_dialogue=../TAVERN.TXT",
        "tavern_dialogue=CD1\\X.TXT", "tavern_dialogue=C:X.TXT",
        "tavern_dialogue=FIRST.TXT\nTAVERN_DIALOGUE=SECOND.TXT",
        "tavern_dialogue=TAVERN.TXT\ntavern_fragment=-1",
        "tavern_dialogue=TAVERN.TXT\ntavern_fragment=65536",
        "tavern_dialogue=TAVERN.TXT\ntavern_fragment=0\nTavern_Fragment=1",
        "tavern_fragment=0",
    };
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[144];
        SDL_snprintf(source, sizeof(source), "[battle.17]\n%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false));
        CHECK(!config.tavern_dialogue[0] && !config.tavern_fragment && strstr(SDL_GetError(), "[battle.17]"));
    }
    const char *source = "[battle.17]\nfragment=4\ntavern_fragment=65535\ntavern_dialogue=TAVERN.TXT\n"
                         "[battle.18]\ntavern_dialogue=NEXT.TXT\n[outro.17]\ndialogue=OUTRO.TXT\nfragment=2";
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false));
    CHECK(!SDL_strcmp(config.tavern_dialogue, "TAVERN.TXT") && config.tavern_fragment == UINT16_MAX && config.fragment == 4);
    fdps_battle_config_close(&config);
    CHECK(fdps_battle_config_read(&config, source, 18, 20, false));
    CHECK(!SDL_strcmp(config.tavern_dialogue, "NEXT.TXT") && !config.tavern_fragment);
    fdps_battle_config_close(&config);
    CHECK(fdps_battle_config_read(&config, source, 17, 22, true));
    CHECK(!config.tavern_dialogue[0] && !SDL_strcmp(config.dialogue, "OUTRO.TXT") && config.fragment == 2);
    fdps_battle_config_close(&config);
    return 0;
}

static int check_configured_promotion(void) {
    fdps_battle_config config;
    const char *invalid[] = {"4,20", "0,0", "0,256", "-1,20", "0", "0,20,-1", "0,20,251", "0,20,7,1", "0,20,",
                             "0,20,7\nPromotion=3,20"};
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[80];
        SDL_snprintf(source, sizeof(source), "[battle.17]\npromotion=%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false) && !config.promotion.min_level);
    }
    const char *source = "[battle.17]\npromotion=3,20,7\n[battle.18]\npromotion=0,255\n"
                         "[battle.19]\npromotion=2,20,0\n[battle.20]\npromotion=1,21,250";
    CHECK(fdps_battle_config_read(&config, source, 18, 20, false));
    CHECK(config.promotion.slot == 0 && config.promotion.min_level == UINT8_MAX && !config.promotion.requires_item);
    fdps_battle_config_close(&config);
    CHECK(fdps_battle_config_read(&config, source, 19, 20, false));
    CHECK(config.promotion.requires_item && config.promotion.required_item == 0);
    fdps_battle_config_close(&config);
    CHECK(fdps_battle_config_read(&config, source, 20, 20, false));
    CHECK(config.promotion.requires_item && config.promotion.required_item == 250);
    fdps_battle_config_close(&config);
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false));
    const fdps_promotion_service service = config.promotion;
    fdps_battle_config_close(&config);
    CHECK(service.slot == 3 && service.min_level == 20 && service.requires_item && service.required_item == 7);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *unit = &snapshot->actors[0], *member = &snapshot->roster[0];
    unit->character_id = 7;
    unit->level = 20;
    fdps_save_set_unit_max_hp(unit, 620);
    fdps_save_set_unit_mp(unit, 9);
    fdps_save_set_unit_max_mp(unit, 10);
    unit->items[4] = (fdps_saved_item){FDPS_SAVED_ITEM_EMPTY, 7};
    unit->items[5] = (fdps_saved_item){4, 7};
    unit->items[6] = (fdps_saved_item){0, 7};
    unit->items[7] = (fdps_saved_item){FDPS_SAVED_ITEM_EMPTY, 250};
    *member = *unit;
    member->items[5] = (fdps_saved_item){0, 222};
    member->items[6].flags = 8;
    member->level = 19;
    member->cell.x = 92;
    fdps_save_set_unit_hp(member, 590);
    fdps_save_set_unit_base_stats(member, (fdps_base_stats){260, -6, -3});
    const fdps_active_snapshot before = *snapshot;

    fdps_promotion_quote quote = {.actor = FDPS_SAVE_ACTOR_CAPACITY};
    CHECK(!fdps_session_preparation_promote(&session, 0, (fdps_promotion_service){.slot = 3, .min_level = 21}, &quote, false));
    CHECK(!fdps_session_preparation_promote(&session, 0, (fdps_promotion_service){.slot = 1, .min_level = 20}, &quote, false));
    CHECK(!fdps_session_preparation_promote(&session, 0, (fdps_promotion_service){.slot = 2, .min_level = 20}, &quote, false));
    fdps_promotion_service bad_item = service;
    bad_item.required_item = FDPS_ITEM_COUNT;
    CHECK(!fdps_session_preparation_promote(&session, 0, bad_item, &quote, false));
    CHECK(!fdps_session_preparation_promote(&session, 1, service, &quote, false));
    CHECK(fdps_session_begin_route(&session));
    CHECK(!fdps_session_preparation_promote(&session, 0, service, &quote, false));
    fdps_session_cancel_route(&session);
    CHECK(fdps_session_begin_active(&session, &before));
    CHECK(!fdps_session_preparation_promote(&session, 0, service, &quote, false));
    fdps_session_cancel(&session);
    snapshot->header.roster_count = 2;
    snapshot->roster[1] = *member;
    CHECK(!fdps_session_preparation_promote(&session, 0, service, &quote, false));
    *snapshot = before;
    unit->movement_points = UINT8_MAX;
    CHECK(!fdps_session_preparation_promote(&session, 0, service, &quote, false));
    *snapshot = before;
    fdps_save_set_unit_base_stats(member, (fdps_base_stats){260, INT16_MAX, -3});
    const fdps_active_snapshot overflow = *snapshot;
    CHECK(!fdps_session_preparation_promote(&session, 0, service, &quote, false));
    CHECK(strstr(SDL_GetError(), "Promotion stats are out of range"));
    CHECK(!memcmp(snapshot, &overflow, sizeof(overflow)));
    *snapshot = before;
    CHECK(quote.actor == FDPS_SAVE_ACTOR_CAPACITY);

    unit->items[5].flags |= FDPS_SAVED_ITEM_EQUIPPED;
    unit->items[6].flags = FDPS_SAVED_ITEM_EMPTY;
    const fdps_active_snapshot missing_item = *snapshot;
    CHECK(!fdps_session_preparation_promote(&session, 0, service, &quote, false));
    CHECK(strstr(SDL_GetError(), "Promotion requires unequipped item 7"));
    CHECK(!memcmp(snapshot, &missing_item, sizeof(missing_item)) && quote.actor == FDPS_SAVE_ACTOR_CAPACITY);
    fdps_promotion_service without_item = service;
    without_item.requires_item = false;
    CHECK(fdps_session_preparation_promote(&session, 0, without_item, &quote, false));
    CHECK(quote.after[0].items[5].id == 7 && quote.after[0].items[5].flags == unit->items[5].flags);
    CHECK(quote.after[1].items[6].flags == member->items[6].flags && !memcmp(snapshot, &missing_item, sizeof(missing_item)));
    *snapshot = before;

    member->items[6].flags = FDPS_SAVED_ITEM_EMPTY;
    CHECK(fdps_session_preparation_promote(&session, 0, service, &quote, false));
    CHECK(!memcmp(&quote.after[1].items[4], &member->items[4], 4 * sizeof(fdps_saved_item)));
    *snapshot = before;

    CHECK(fdps_session_preparation_promote(&session, 0, service, &quote, false));
    CHECK(memcmp(snapshot, &before, sizeof(before)) == 0);
    CHECK(quote.after[0].icon_id == 14 && quote.after[0].class_id == 3 && quote.after[0].level == 1 &&
          quote.after[0].movement_points == 4 && fdps_save_unit_max_hp(&quote.after[0]) == 632 &&
          fdps_save_unit_mp(&quote.after[0]) == 11 && fdps_save_unit_max_mp(&quote.after[0]) == 12);
    CHECK(quote.after[0].items[1].id == 0 && quote.after[0].items[1].flags == 0 &&
          quote.after[0].items[2].flags == unit->items[2].flags);
    CHECK(quote.after[0].items[4].flags == FDPS_SAVED_ITEM_EMPTY && quote.after[0].items[4].id == 7 &&
          quote.after[0].items[5].flags == 0 && quote.after[0].items[5].id == 7 &&
          quote.after[0].items[6].flags == FDPS_SAVED_ITEM_EMPTY && quote.after[0].items[6].id == 250 &&
          quote.after[0].items[7].flags == FDPS_SAVED_ITEM_EMPTY && quote.after[0].items[7].id == 250);
    CHECK(quote.after[1].items[5].id == 222 && quote.after[1].items[5].flags == 0 &&
          quote.after[1].items[6].flags == FDPS_SAVED_ITEM_EMPTY && quote.after[1].items[6].id == 250);
    CHECK(quote.after[1].cell.x == 92 && fdps_save_unit_hp(&quote.after[1]) == 602);
    const fdps_base_stats promoted = fdps_save_unit_base_stats(&quote.after[0]);
    const fdps_base_stats promoted_member = fdps_save_unit_base_stats(&quote.after[1]);
    CHECK(promoted.attack == 271 && promoted.defense == 134 && promoted.accuracy == 5);
    CHECK(promoted_member.attack == 271 && promoted_member.defense == 3 && promoted_member.accuracy == 5);
    const fdps_combat_stats combat = fdps_save_unit_combat_stats(&quote.after[0]);
    const fdps_combat_stats member_combat = fdps_save_unit_combat_stats(&quote.after[1]);
    CHECK(combat.attack == 347 && combat.defense == 148 && combat.accuracy == 24 && combat.evasion == 26);
    CHECK(member_combat.attack == 347 && member_combat.defense == -2 &&
          member_combat.accuracy == 24 && member_combat.evasion == 26);
    fdps_save_set_unit_base_stats(member, (fdps_base_stats){260, -7, -3});
    CHECK(!fdps_session_preparation_promote(&session, 0, service, &quote, true));
    CHECK(strstr(SDL_GetError(), "quote changed"));
    *snapshot = before;
    unit->items[5].flags |= FDPS_SAVED_ITEM_EQUIPPED;
    const fdps_active_snapshot changed_item = *snapshot;
    CHECK(!fdps_session_preparation_promote(&session, 0, service, &quote, true));
    CHECK(strstr(SDL_GetError(), "quote changed") && !memcmp(snapshot, &changed_item, sizeof(changed_item)));
    *snapshot = before;

    CHECK(SDL_RenamePath("target-install/ICON.CEL", "target-install/original-icons.cel"));
    CHECK(SDL_RenamePath("promotion-short-icons.cel", "target-install/ICON.CEL"));
    CHECK(!fdps_session_preparation_promote(&session, 0, service, &quote, true));
    CHECK(strstr(SDL_GetError(), "Actor 0 icon 14 is outside ICON.CEL frame range"));
    CHECK(memcmp(snapshot, &before, sizeof(before)) == 0 && session.active.icons.ids[session.active.icons.actor_slots[0]] == 7);
    CHECK(SDL_RenamePath("target-install/ICON.CEL", "promotion-short-icons.cel"));
    CHECK(SDL_RenamePath("target-install/original-icons.cel", "target-install/ICON.CEL"));
    CHECK(fdps_session_preparation_promote(&session, 0, service, &quote, true));
    fdps_active_snapshot expected = before;
    expected.actors[0] = quote.after[0];
    expected.roster[0] = quote.after[1];
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(session.active.icons.ids[session.active.icons.actor_slots[0]] == 14);
    CHECK(!fdps_session_preparation_promote(&session, 0, service, &quote, false));
    CHECK(!fdps_session_preparation_promote(&session, 0, service, &quote, true));
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_save(&session, "promotion-written.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "promotion-written.sav", 0) &&
          fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!memcmp(&session.active.snapshot, &expected, sizeof(expected)));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps promotion: optional item, exact consumption, stale quote, icon rollback and save passed");
    return 0;
}

static int check_configured_recovery_service(void) {
    fdps_battle_config config;
    const char *invalid[] = {"0,1,1", "1,0,0", "1,1", "1,2,3,4", "65536,1,1", "1,-1,1", "1,1,65536",
                             "1,1,0\nHeal_Service=2,0,1"};
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[100];
        SDL_snprintf(source, sizeof(source), "[battle.17]\nheal_service=%s", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false) && !config.heal_service.price);
        CHECK(strstr(SDL_GetError(), "Invalid [battle.17]"));
    }
    const char *source = "[battle.17]\nheal_service=25,65535,200\n[battle.18]\nheal_service=65535,0,1";
    CHECK(fdps_battle_config_read(&config, source, 18, 20, false));
    CHECK(config.heal_service.price == UINT16_MAX && !config.heal_service.limit.hp && config.heal_service.limit.mp == 1);
    fdps_battle_config_close(&config);
    CHECK(fdps_battle_config_read(&config, source, 17, 22, false));
    const fdps_recovery_service service = config.heal_service;
    CHECK(!config.shop_count && service.price == 25 && service.limit.hp == UINT16_MAX && service.limit.mp == 200);

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0) && fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(!session.active.has_item_table);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *unit = &snapshot->actors[0];
    fdps_save_set_unit_hp(unit, UINT16_MAX - 5);
    fdps_save_set_unit_mp(unit, 1);
    SDL_memset(unit->max_hp_le, 0xff, 2);
    SDL_memcpy(unit->max_mp_le, "\x04\0", 2);
    SDL_memcpy(snapshot->header.funds_le, "\x28\0\0\0", 4);
    const fdps_active_snapshot before = *snapshot;

    fdps_recovery quote = {9, 9};
    CHECK(!fdps_session_preparation_recover(&session, 0, (fdps_recovery_service){0}, &quote, false));
    CHECK(!fdps_session_preparation_recover(&session, 1, service, &quote, false));
    CHECK(!fdps_session_preparation_recover(&session, 4, service, &quote, false));
    CHECK(!fdps_session_preparation_recover(&session, FDPS_SAVE_ACTOR_CAPACITY, service, &quote, false));
    CHECK(fdps_session_begin_route(&session));
    CHECK(!fdps_session_preparation_recover(&session, 0, service, &quote, false));
    fdps_session_cancel_route(&session);
    CHECK(fdps_session_begin_active(&session, &before));
    CHECK(!fdps_session_preparation_recover(&session, 0, service, &quote, false));
    fdps_session_cancel(&session);
    CHECK(quote.hp == 9 && quote.mp == 9 && memcmp(snapshot, &before, sizeof(before)) == 0);

    CHECK(fdps_session_preparation_recover(&session, 0, service, &quote, false));
    CHECK(quote.hp == 5 && quote.mp == 3 && memcmp(snapshot, &before, sizeof(before)) == 0);
    for (unsigned i = 0; i < 4; ++i) {
        switch (i) {
        case 0: fdps_save_set_unit_hp(unit, UINT16_MAX - 1); break;
        case 1: snapshot->header.funds_le[0] = 24; break;
        case 2: fdps_save_set_unit_hp(unit, 0); break;
        case 3: unit->flags |= FDPS_SAVED_UNIT_ACTED; break;
        }
        const fdps_active_snapshot changed = *snapshot;
        CHECK(!fdps_session_preparation_recover(&session, 0, service, &quote, true));
        CHECK(quote.hp == 5 && quote.mp == 3 && memcmp(snapshot, &changed, sizeof(changed)) == 0);
        *snapshot = before;
    }

    fdps_active_snapshot expected = before;
    fdps_save_set_unit_hp(&expected.actors[0], UINT16_MAX);
    fdps_save_set_unit_mp(&expected.actors[0], 4);
    expected.header.funds_le[0] = 15;
    CHECK(fdps_session_preparation_recover(&session, 0, service, &quote, true));
    CHECK(!fdps_session_preparation_recover(&session, 0, service, &quote, true));
    CHECK(!fdps_session_preparation_recover(&session, 0, service, &quote, false));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_save(&session, "recovery-written.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "recovery-written.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    fdps_battle_config_close(&config);
    puts("fdps preparation recovery: quotes, stale state, capped HP/MP, atomic payment and save round trip passed");
    return 0;
}

static int check_configured_victory(void) {
    fdps_battle_config config;
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nnext_save=next.sav", 17, 22, false));
    const fdps_victory_condition clear = config.victory;
    CHECK(clear.kind == FDPS_VICTORY_CLEAR);
    fdps_battle_config_close(&config);
    CHECK(fdps_battle_config_read(&config, "[Battle.17]\nVictory=REACH\t0 , 1\nnext_save=next.sav", 17, 22, false));
    const fdps_victory_condition reach = config.victory;
    CHECK(reach.kind == FDPS_VICTORY_REACH && reach.cell.x == 0 && reach.cell.y == 1);
    fdps_battle_config_close(&config);
    CHECK(fdps_battle_config_read(&config, "[battle.17]\nvictory=turn 6\nnext_save=next.sav", 17, 22, false));
    const fdps_victory_condition turn = config.victory;
    CHECK(turn.kind == FDPS_VICTORY_TURN && turn.turn == 6);
    fdps_battle_config_close(&config);
    const char *invalid[] = {"reach0,1", "reach 0,256", "reach -1,1", "reach 0,1,2", "turn 0", "turn 256", "unknown"};
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char source[96];
        SDL_snprintf(source, sizeof(source), "[battle.17]\nvictory=%s\nnext_save=next.sav", invalid[i]);
        CHECK(!fdps_battle_config_read(&config, source, 17, 22, false));
        CHECK(strstr(SDL_GetError(), "Invalid [battle.17] victory") && !config.destination.next_save[0]);
    }
    CHECK(!fdps_battle_config_read(&config, "[battle.17]\nvictory=reach 0,1", 17, 22, false));
    CHECK(strstr(SDL_GetError(), "victory requires next_save"));

    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    const fdps_victory_condition out_of_bounds = {.kind = FDPS_VICTORY_REACH, .cell = {4, 1}};
    CHECK(fdps_session_validate_victory(&session.active, &reach) &&
          !fdps_session_validate_victory(&session.active, &out_of_bounds));
    CHECK(!fdps_session_victory_reached(&session, &clear) && !fdps_session_victory_reached(&session, &turn));
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const fdps_active_snapshot before = *snapshot;
    CHECK(fdps_session_move_cursor(&session, 0, 1) && !fdps_session_victory_reached(&session, &reach));
    CHECK(fdps_session_move_cursor(&session, 0, -1));
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(!fdps_session_victory_reached(&session, &reach));
    fdps_session_cancel_route(&session);
    CHECK(!fdps_session_victory_reached(&session, &reach) && memcmp(snapshot, &before, sizeof(before)) == 0);
    CHECK(fdps_session_begin_route(&session) && fdps_session_move_cursor(&session, 0, 1));
    CHECK(fdps_session_commit_wait(&session) && fdps_session_victory_reached(&session, &reach));
    CHECK(fdps_session_begin_active(&session, snapshot) && !fdps_session_victory_reached(&session, &reach));
    fdps_session_cancel(&session);
    CHECK(fdps_session_victory_reached(&session, &reach));

    CHECK(fdps_session_finish_round(&session, 17, 5));
    CHECK(!fdps_session_victory_reached(&session, &reach) && fdps_session_victory_reached(&session, &turn));
    snapshot->actors[1].flags |= FDPS_SAVED_UNIT_ABSENT;
    snapshot->actors[2].flags |= FDPS_SAVED_UNIT_ABSENT;
    CHECK(fdps_session_victory_reached(&session, &clear));
    fdps_save_set_unit_hp(&snapshot->actors[0], 0);
    CHECK(!fdps_session_victory_reached(&session, &turn));
    snapshot->actors[0].flags |= FDPS_SAVED_UNIT_ABSENT;
    CHECK(!fdps_session_victory_reached(&session, &clear));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps victory conditions: parser bounds, canceled preview, committed arrival, round threshold and surviving player passed");
    return 0;
}

static int check_campaign_config(void) {
    fdps_campaign_config campaign;
    CHECK(fdps_campaign_open(&campaign, NULL, NULL) && !campaign.start_save[0]);
    fdps_campaign_close(&campaign);
    CHECK(fdps_campaign_open(&campaign, "[paths]\nstart_save=ignored.sav\n", NULL) && !campaign.start_save[0]);
    fdps_campaign_close(&campaign);
    CHECK(fdps_campaign_open(&campaign, "\xef\xbb\xbf[Campaign]\nStart_Save = choices/first.sav\n", "conf/main.cfg"));
    CHECK(!strcmp(campaign.start_save, "choices/first.sav"));
    fdps_campaign_close(&campaign);
    CHECK(!fdps_campaign_open(&campaign, "[campaign]\nstart_save=\n", NULL) && !campaign.start_save[0]);
    char long_ini[FDPS_PATH_SIZE + 32] = "[campaign]\nstart_save=";
    const size_t prefix = strlen(long_ini);
    memset(long_ini + prefix, 'x', FDPS_PATH_SIZE);
    long_ini[prefix + FDPS_PATH_SIZE] = '\0';
    CHECK(!fdps_campaign_open(&campaign, long_ini, NULL) && !campaign.start_save[0]);

    fdps_battle_config config;
    CHECK(fdps_battle_config_read(&config, "[battle.18]\nvictory=turn 2\nending=end\n", 18, 16, false));
    CHECK(config.destination.ending && !strcmp(config.destination.ending->video, "END.VID") &&
          !config.destination.next_save[0]);
    fdps_battle_config_close(&config);
    CHECK(!fdps_battle_config_read(&config, "[battle.18]\nending=bad.vid\n", 18, 16, false) &&
          !config.destination.ending);
    CHECK(!fdps_battle_config_read(&config, "[battle.18]\nending=END\nnext_save=next.sav\n", 18, 16, false));
    CHECK(!config.destination.ending && !config.destination.next_save[0]);
    puts("fdps campaign config: optional start snapshot, length bounds, terminal victory and conflicting destinations passed");
    return 0;
}

static int check_campaign_handoff(const char *start, const char *input, const char *output) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "install", NULL, NULL) == 0);
    CHECK(fdps_session_begin_load(&session, start, 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(fdps_session_adjust_funds(&session, 42));
    const fdps_active_snapshot settled = session.active.snapshot;

    fdps_active_snapshot authored, next;
    CHECK(fdps_save_load_active(input, &authored));
    CHECK(fdps_session_load_next(&session, input, false, &next));
    CHECK(!memcmp(&authored, &next, sizeof(next)));

    /* 后续角色属性出错时，先前角色的投影也不得留下。 */
    fdps_saved_unit *reserve = &session.active.snapshot.roster[1];
    reserve->items[0] = (fdps_saved_item){FDPS_SAVED_ITEM_EQUIPPED, 251};
    const fdps_active_snapshot damaged = session.active.snapshot;
    CHECK(!fdps_session_load_next(&session, input, true, &next));
    CHECK(strstr(SDL_GetError(), "Invalid equipped item 251"));
    CHECK(!memcmp(&authored, &next, sizeof(next)) &&
          !memcmp(&damaged, &session.active.snapshot, sizeof(damaged)) && disc.active == 1);
    session.active.snapshot = settled;

    CHECK(fdps_session_load_next(&session, input, true, &next));
    CHECK(fdps_session_begin_active(&session, &next) && session.target_disc == 2 && disc.active == 1);
    fdps_session_cancel(&session);
    CHECK(!session.pending && !memcmp(&settled, &session.active.snapshot, sizeof(settled)) && disc.active == 1);
    CHECK(fdps_session_load_next(&session, input, true, &next));
    CHECK(fdps_session_begin_active(&session, &next));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK && disc.active == 2);
    CHECK(fdps_session_save(&session, output, 0) == FD2_REPLACE_OK);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps campaign handoff: settled source, rollback, canceled candidate, and committed save passed");
    return 0;
}

static int check_event_item_award(const char *start) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "install", NULL, NULL) == 0);
    CHECK(fdps_resume_load(&disc, start, &session.active, NULL, NULL));
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const fdps_active_snapshot before = *snapshot;
    bool awarded;
    CHECK(fdps_session_award_item(&session, 0, 0, false, &awarded) && awarded);
    CHECK(fdps_session_award_item(&session, 2, 0, true, &awarded) && !awarded);
    CHECK(!fdps_session_award_item(&session, 1, 0, true, &awarded));
    CHECK(!fdps_session_award_item(&session, 0, 251, true, &awarded));
    CHECK(!fdps_session_award_item(&session, 95, 0, true, &awarded));
    CHECK(!memcmp(snapshot, &before, sizeof(before)));

    fdps_saved_unit *unit = &snapshot->actors[0];
    CHECK(fdps_session_award_item(&session, 0, 0, true, &awarded) && awarded);
    fdps_active_snapshot expected = before;
    expected.actors[0].items[2] = (fdps_saved_item){.id = 0};
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    for (unsigned slot = 0; slot < FDPS_SAVED_ITEM_SLOTS; ++slot) unit->items[slot].flags &= ~FDPS_SAVED_ITEM_EMPTY;
    expected = *snapshot;
    CHECK(fdps_session_award_item(&session, 0, 7, true, &awarded) && !awarded);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps event item awards: preview, item 0, full slots, absent unit and validation passed");
    return 0;
}

static int check_round_flow(void) {
    const char *source = "\xef\xbb\xbf[round.17.6.3]\ndialogue=SKIP.TXT\nfragment=2\n"
                         "[Round.17.6.1]\nanimation=ROUND.SAF\nnext=2\nskip=3\n"
                         "[round.17.6.2]\ndialogue=DONE.TXT\nnext=3\n"
                         "[round.17.7.1]\nnext=1\n";
    fdps_event_flow flow;
    CHECK(fdps_round_flow_read(&flow, NULL, 17, 6) && !flow.configured);
    CHECK(fdps_round_flow_read(&flow, source, 17, 5) && !flow.configured);
    CHECK(fdps_round_flow_read(&flow, source, 17, 6) && flow.configured);
    CHECK(flow.steps[1].next == 2 && flow.steps[1].skip == 3);
    CHECK(flow.steps[2].next == 3 && flow.steps[2].skip == 3);
    CHECK(!flow.steps[3].next && !flow.steps[3].skip);
    fdps_battle_config cue;
    const fdps_campaign_config campaign = {.source = source};
    CHECK(fdps_event_cue_read(&cue, &campaign, &flow, 1) && !strcmp(cue.animation, "ROUND.SAF"));
    fdps_battle_config_close(&cue);
    CHECK(fdps_event_cue_read(&cue, &campaign, &flow, 3) && !strcmp(cue.dialogue, "SKIP.TXT") && cue.fragment == 2);
    fdps_battle_config_close(&cue);
    CHECK(fdps_round_flow_read(&flow, "[round.1.2.1]\ndialogue=LINE.TXT\nnext=255\nskip=0\n"
                                    "[round.1.2.255]\nanimation=END.SAF\n", 1, 2));
    CHECK(flow.steps[1].next == 255 && !flow.steps[1].skip);
    const char *invalid[] = {
        "[round.17.6.2]\nanimation=R.SAF\n",
        "[round.17.6.01]\nanimation=R.SAF\n",
        "[round.17.6.1]\nanimation=A.SAF\n[round.17.6.1]\nanimation=B.SAF\n",
        "[round.17.6.1]\nanimation=R.SAF\nnext=1\n",
        "[round.17.6.1]\nanimation=R.SAF\nskip=3\n",
        "[round.17.6.1]\nanimation=R.SAF\nnext=256\n",
        "[round.17.6.1]\nanimation=R.SAF\ndialogue=R.TXT\n",
        "[round.17.6.1]\nnext=0\n",
    };
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        CHECK(!fdps_round_flow_read(&flow, invalid[i], 17, 6));
        CHECK(!flow.configured && !flow.steps[1].next && !flow.steps[1].skip);
    }
    puts("fdps round events: ordered and skipped successors, optional rounds, terminal steps and invalid links passed");
    return 0;
}

static int check_cell_flow(void) {
    const char *source = "[round.17.6.1]\ndialogue=ROUND.TXT\n"
                         "[Cell.17.0.1.1]\ndialogue=REWARD.TXT\nnext=2\nskip=0\n"
                         "[cell.17.0.1.2]\nfunds_delta=-275\n"
                         "[cell.17.0.10.1]\nnext=1\n";
    const fdps_saved_cell cell = {0, 1};
    fdps_event_flow flow;
    CHECK(fdps_cell_flow_read(&flow, source, 18, cell) && !flow.configured);
    CHECK(fdps_cell_flow_read(&flow, source, 17, cell) && flow.configured);
    CHECK(!strcmp(flow.prefix, "cell.17.0.1.") && flow.steps[1].next == 2 && !flow.steps[1].skip);
    fdps_battle_config cue;
    const fdps_campaign_config campaign = {.source = source};
    CHECK(fdps_event_cue_read(&cue, &campaign, &flow, 1) && !strcmp(cue.dialogue, "REWARD.TXT"));
    fdps_battle_config_close(&cue);
    CHECK(fdps_event_cue_read(&cue, &campaign, &flow, 2) && cue.funds_delta == -275);
    fdps_battle_config_close(&cue);
    const char *invalid[] = {
        "funds_delta=0", "funds_delta=2147483648", "funds_delta=-2147483649",
        "funds_delta=1\nskip=0", "funds_delta=1\ndialogue=REWARD.TXT",
    };
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char section[96];
        SDL_snprintf(section, sizeof(section), "[cell.17.0.1.1]\n%s\n", invalid[i]);
        CHECK(!fdps_cell_flow_read(&flow, section, 17, cell) && !flow.configured);
    }
    puts("fdps cell events: stage and destination keys, skip branch and invalid funds steps passed");
    return 0;
}

static int check_funds_effect(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(!fdps_session_adjust_funds(&session, 1));
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    const uint8_t starting[] = {0xfe, 0xff, 0xff, 0x7f}, increased[] = {1, 0, 0, 0x80}, reduced[] = {1, 0, 0, 0};
    memcpy(snapshot->header.funds_le, starting, sizeof(starting));
    fdps_active_snapshot expected = *snapshot;
    CHECK(fdps_session_begin_route(&session) && !fdps_session_adjust_funds(&session, 1));
    fdps_session_cancel_route(&session);
    CHECK(fdps_session_begin_active(&session, snapshot) && !fdps_session_adjust_funds(&session, 1));
    fdps_session_cancel(&session);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);

    CHECK(fdps_session_adjust_funds(&session, 3) && !fdps_session_adjust_funds(&session, INT32_MAX));
    memcpy(expected.header.funds_le, increased, sizeof(increased));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_adjust_funds(&session, INT32_MIN) && !fdps_session_adjust_funds(&session, -2));
    memcpy(expected.header.funds_le, reduced, sizeof(reduced));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps event funds: active state, preview and load guards, carry, overflow and underflow passed");
    return 0;
}

static int check_unit_event_flow(void) {
    const char *source = "[round.17.6.1]\nunit_damage = 95, 65535\nnext = 2\n"
                         "[round.17.6.2]\nif_unit_alive = 0\nnext = 3\notherwise = 4\n"
                         "[round.17.6.3]\nif_unit_alive = 95\n"
                         "[round.17.6.4]\ndialogue = ABSENT.TXT\n";
    fdps_event_flow flow;
    CHECK(fdps_round_flow_read(&flow, source, 17, 6) && flow.configured);
    CHECK(flow.steps[1].next == 2 && flow.steps[2].next == 3 && flow.steps[2].otherwise == 4);
    CHECK(!flow.steps[3].next && !flow.steps[3].otherwise);
    fdps_battle_config cue;
    const fdps_campaign_config campaign = {.source = source};
    CHECK(fdps_event_cue_read(&cue, &campaign, &flow, 1) && cue.unit_index == 95 && cue.unit_damage == UINT16_MAX);
    fdps_battle_config_close(&cue);
    CHECK(fdps_event_cue_read(&cue, &campaign, &flow, 2) && cue.check_unit_alive && cue.unit_index == 0);
    fdps_battle_config_close(&cue);
    const char *invalid[] = {
        "unit_damage=0,0", "unit_damage=-1,1", "unit_damage=96,1", "unit_damage=1,65536", "unit_damage=1 2",
        "if_unit_alive=-1", "if_unit_alive=96", "if_unit_alive=0\notherwise=1", "if_unit_alive=0\notherwise=2",
        "if_unit_alive=0\notherwise=256", "if_unit_alive=0\nskip=0", "if_unit_alive=0\nunit_damage=1,1",
        "unit_damage=0,1\notherwise=0", "dialogue=NO.TXT\notherwise=0",
    };
    for (size_t i = 0; i < SDL_arraysize(invalid); ++i) {
        char section[96];
        SDL_snprintf(section, sizeof(section), "[round.17.6.1]\n%s\n", invalid[i]);
        CHECK(!fdps_round_flow_read(&flow, section, 17, 6) && !flow.configured);
    }
    puts("fdps unit event config: unit and damage bounds, conditional successors and invalid branches passed");
    return 0;
}

static int check_unit_events(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    bool alive = true;
    CHECK(!fdps_session_unit_alive(&session, 0, &alive) && alive);
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    snapshot->header.turn = UINT8_MAX;
    fdps_active_snapshot expected = *snapshot;
    CHECK(fdps_session_unit_alive(&session, 1, &alive) && alive);
    CHECK(!fdps_session_unit_alive(&session, snapshot->header.actor_count, &alive) && alive);
    CHECK(fdps_session_unit_alive(&session, 4, &alive) && !alive && fdps_save_unit_hp(&snapshot->actors[4]) == 160);
    CHECK(!fdps_session_damage_unit(&session, 0, 0) && !fdps_session_damage_unit(&session, 4, 1));
    CHECK(fdps_session_begin_route(&session));
    CHECK(!fdps_session_unit_alive(&session, 1, &alive) && !alive && !fdps_session_damage_unit(&session, 1, 1));
    fdps_session_cancel_route(&session);
    CHECK(fdps_session_begin_active(&session, snapshot));
    CHECK(!fdps_session_damage_unit(&session, 1, 1));
    fdps_session_cancel(&session);
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);

    snapshot->actors[3].cell = (fdps_saved_cell){UINT8_MAX, UINT8_MAX};
    CHECK(fdps_session_unit_alive(&session, 3, &alive) && !alive && !fdps_session_damage_unit(&session, 3, 1));
    snapshot->actors[3].cell = expected.actors[3].cell;
    CHECK(fdps_session_damage_unit(&session, 1, 7) && fdps_session_unit_alive(&session, 1, &alive) && alive);
    expected.actors[1].hp_le[0] = 0x61;
    expected.actors[1].hp_le[1] = 0x01;
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    CHECK(fdps_session_damage_unit(&session, 1, UINT16_MAX) && fdps_session_unit_alive(&session, 1, &alive) && !alive);
    expected.actors[1].hp_le[0] = expected.actors[1].hp_le[1] = 0;
    expected.actors[1].flags |= FDPS_SAVED_UNIT_ABSENT;
    CHECK(!fdps_session_damage_unit(&session, 1, 1) && !fdps_session_actor_at(&session, 2, 1));
    CHECK(memcmp(snapshot, &expected, sizeof(expected)) == 0);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps unit event state: live and absent records, invalid state, nonlethal and lethal writes passed");
    return 0;
}

static int check_route_occupancy(void) {
    fdps_session session = {0};
    fdps_resume_state *scene = &session.active;
    scene->detail = (fdps_resume_detail){8, 3, SDL_calloc(8 * 3, 1)};
    scene->layers[0] = (fdps_resume_layer){.width = 7, .height = 3, .tiles = SDL_calloc(7 * 3, sizeof(uint16_t))};
    scene->layer_count = 1;
    CHECK(scene->detail.cells && scene->layers[0].tiles);
    fdps_active_snapshot *snapshot = &scene->snapshot;
    const fdps_saved_unit actors[] = {
        {.cell = {0, 1}, .side = 2}, {.cell = {1, 1}, .side = 1},
        {.cell = {4, 1}, .side = 0}, {.cell = {4, 1}, .side = 1},
        {.cell = {2, 0}, .side = 0, .flags = FDPS_SAVED_UNIT_ABSENT},
        {.cell = {7, 1}, .side = 0}
    };
    snapshot->header.cursor = actors[0].cell;
    snapshot->header.actor_count = SDL_arraysize(actors);
    memcpy(snapshot->actors, actors, sizeof(actors));
    const fdps_active_snapshot before = *snapshot;
    CHECK(fdps_session_begin_route(&session));
    CHECK(fdps_session_route_cell(&session, 1, 1) == FDPS_ROUTE_TRANSIT);
    CHECK(!fdps_session_route_reachable(&session, 1, 1));
    CHECK(fdps_session_move_cursor(&session, 1, 0) && fdps_session_route_cells(&session, NULL) == 0);
    CHECK(fdps_session_route_cell(&session, 2, 1) == FDPS_ROUTE_STOP);
    CHECK(fdps_session_route_cell(&session, 2, 0) == FDPS_ROUTE_STOP);
    CHECK(fdps_session_route_cell(&session, 3, 0) == FDPS_ROUTE_STOP);
    CHECK(fdps_session_route_cell(&session, 3, 1) == FDPS_ROUTE_CONTROL_STOP);
    CHECK(fdps_session_route_cell(&session, 4, 0) == FDPS_ROUTE_CONTROL_STOP);
    CHECK(fdps_session_route_cell(&session, 4, 1) == FDPS_ROUTE_NONE);
    CHECK(fdps_session_route_cell(&session, 5, 0) == FDPS_ROUTE_NONE);
    CHECK(fdps_session_move_cursor(&session, 2, 0));
    const fdps_saved_cell *cells;
    CHECK(fdps_session_route_cells(&session, &cells) == 4 && cells[2].x == 1 && cells[2].y == 1);
    CHECK(fdps_session_route_reachable(&session, 3, 1));
    fdps_session_cancel_route(&session);
    CHECK(memcmp(snapshot, &before, sizeof(before)) == 0);
    CHECK(fdps_session_route_cell(&session, 3, 1) == FDPS_ROUTE_NONE);

    /* 进入该同阵营格会结束移动，因此在该格无法完成路线或继续。 */
    snapshot->actors[1].cell = (fdps_saved_cell){3, 1};
    CHECK(fdps_session_begin_route(&session));
    CHECK(fdps_session_route_cell(&session, 3, 1) == FDPS_ROUTE_NONE);
    fdps_session_cancel_route(&session);
    CHECK(fdps_session_move_cursor(&session, 3, 0) && fdps_session_begin_route(&session));
    CHECK(fdps_session_route_cell(&session, 3, 1) == FDPS_ROUTE_STOP);
    CHECK(fdps_session_route_cell(&session, 2, 1) == FDPS_ROUTE_STOP);
    fdps_session_cancel_route(&session);

    /* 同一现场换成 SIDE 0 为起点，重新确定对方与控制区。 */
    snapshot->actors[3].flags = FDPS_SAVED_UNIT_ABSENT;
    snapshot->actors[5].side = 1;
    CHECK(fdps_session_move_cursor(&session, 1, 0) && fdps_session_begin_route(&session));
    CHECK(fdps_session_route_cell(&session, 3, 1) == FDPS_ROUTE_NONE);
    CHECK(fdps_session_route_cell(&session, 4, 0) == FDPS_ROUTE_STOP);
    CHECK(fdps_session_route_cell(&session, 4, 1) == FDPS_ROUTE_STOP);
    CHECK(fdps_session_route_cell(&session, 6, 1) == FDPS_ROUTE_STOP);
    CHECK(fdps_session_route_cell(&session, 7, 1) == FDPS_ROUTE_NONE);
    fdps_session_close(&session);
    return 0;
}

static int check_terrain(void) {
    fdps_disc disc = {0};
    fdps_resume_state resume = {0};
    release_state state = {.disc = &disc, .expected_disc = 1};

    CHECK(fdps_disc_init(&disc, "install", "cd1", "wrong") == 0);
    CHECK(fdps_resume_load(&disc, "stage17.sav", &resume, release_disc, &state));
    CHECK(resume.layer_count == 1 && matches_layer(&resume.layers[0], 3, 3, 0));
    CHECK(SDL_SeekIO(disc.pack, 5, SDL_IO_SEEK_SET) >= 0);
    CHECK(rejects_without_terrain_change(&disc, "stage18.sav", &resume, &state, "disc number does not match"));
    CHECK(state.calls == 0);
    fdps_disc_close(&disc);

    CHECK(fdps_disc_init(&disc, "install", "cd1", "cd2") == 0);
    CHECK(fdps_resume_load(&disc, "stage17.sav", &resume, release_disc, &state));
    const fdps_tile_preview *preview = fdps_resume_tile_at(&resume, 1, 0);
    CHECK(preview && preview == fdps_resume_tile_at(&resume, 2, 2));
    CHECK(memcmp(preview->rgba, (uint8_t[]){16, 32, 48, 255}, 4) == 0);
    CHECK(memcmp(preview->rgba + 8 * 4, (uint8_t[]){0, 0, 0, 0}, 4) == 0);
    CHECK(memcmp(preview->rgba + 16 * 4, (uint8_t[]){255, 0, 0, 255}, 4) == 0);
    CHECK(!fdps_resume_tile_at(&resume, 3, 0) && !fdps_resume_tile_at(&resume, 0, 3));
    uint32_t preview_crc = SDL_crc32(0, preview->rgba, sizeof(preview->rgba));
    CHECK(SDL_CopyFile("bad-preview/FIELD1.VFS", "install/FIELD1.VFS"));
    bool rejected = rejects_without_terrain_change(&disc, "stage18.sav", &resume, &state,
                                                   "Invalid preview frame 2 in M180.CEL");
    CHECK(SDL_CopyFile("bad-preview/clean-field1.vfs", "install/FIELD1.VFS"));
    CHECK(rejected && preview_crc == SDL_crc32(0, preview->rgba, sizeof(preview->rgba)));
    const fdps_tile_preview *icon = fdps_resume_icon_at(&resume, 0);
    CHECK(icon && memcmp(icon->rgba, (uint8_t[]){0, 0, 0, 0}, 4) == 0);
    CHECK(memcmp(icon->rgba + 16 * 4, (uint8_t[]){0, 255, 255, 255}, 4) == 0);
    CHECK(!fdps_resume_icon_at(&resume, resume.snapshot.header.actor_count));
    uint32_t icon_crc = SDL_crc32(0, icon->rgba, sizeof(icon->rgba));
    CHECK(SDL_CopyFile("bad-preview/ICON.CEL", "install/ICON.CEL"));
    rejected = rejects_without_terrain_change(&disc, "stage18.sav", &resume, &state, "in ICON.CEL");
    CHECK(SDL_CopyFile("bad-preview/clean-icons.cel", "install/ICON.CEL"));
    CHECK(rejected && icon_crc == SDL_crc32(0, icon->rgba, sizeof(icon->rgba)));
    CHECK(rejects_without_terrain_change(&disc, "stage19.sav", &resume, &state, "ATTR191.DAT"));
    CHECK(rejects_without_terrain_change(&disc, "stage27.sav", &resume, &state, "Saved terrain tile 2"));
    CHECK(rejects_without_terrain_change(&disc, "bad-icon.sav", &resume, &state, "Actor 66 icon 245"));
    CHECK(state.calls == 0);
    state.busy = true;
    CHECK(rejects_without_terrain_change(&disc, "stage18.sav", &resume, &state, "Cannot release current disc"));
    CHECK(state.calls == 1);
    state.busy = false;
    CHECK(fdps_resume_load(&disc, "stage18.sav", &resume, release_disc, &state));
    CHECK(disc.active == 2 && state.calls == 2 && matches_snapshot(&resume.snapshot, 18, 67, 1));
    CHECK(resume.layer_count == 2 && matches_layer(&resume.layers[0], 3, 3, 2));
    CHECK(matches_layer(&resume.layers[1], 513, 1, 1));
    preview = fdps_resume_tile_at(&resume, 2, 2);
    CHECK(preview && memcmp(preview->rgba + 16 * 4, (uint8_t[]){0, 255, 0, 255}, 4) == 0);
    const fdps_tile_attribute *attr = fdps_resume_attribute_at(&resume.layers[0], 2, 2);
    CHECK(attr && attr->flags == 0x40 && memcmp(attr->bytes_1_3, "\x02\x5a\xa5", 3) == 0);
    CHECK(!fdps_resume_attribute_at(&resume.layers[0], 3, 2));
    CHECK(!fdps_resume_attribute_at(&resume.layers[0], 2, 3));
    attr = fdps_resume_attribute_at(&resume.layers[1], 512, 0);
    CHECK(attr && attr->flags == 0x94 && memcmp(attr->bytes_1_3, "\x01\x5a\xa5", 3) == 0);
    CHECK(resume.detail.width == 5 && resume.detail.height == 4 && resume.detail.cells);
    CHECK(resume.detail.cells[0] == 255 && resume.detail.cells[12] == 0 && resume.detail.cells[19] == 0x37);
    CHECK(SDL_SeekIO(disc.pack, 7, SDL_IO_SEEK_SET) >= 0);
    CHECK(fdps_resume_load(&disc, "stage18-zero.sav", &resume, release_disc, &state));
    CHECK(disc.active == 2 && state.calls == 2 && SDL_TellIO(disc.pack) == 7);
    CHECK(resume.snapshot.terrain_state[31] == 0);
    CHECK(resume.layer_count == 2 && matches_layer(&resume.layers[0], 3, 3, 1));
    CHECK(matches_layer(&resume.layers[1], 513, 1, 1));
    preview = fdps_resume_tile_at(&resume, 2, 2);
    CHECK(preview && memcmp(preview->rgba + 16 * 4, (uint8_t[]){255, 0, 255, 255}, 4) == 0);
    attr = fdps_resume_attribute_at(&resume.layers[0], 2, 2);
    CHECK(attr && attr->flags == 0x20 && memcmp(attr->bytes_1_3, "\x01\x5a\xa5", 3) == 0);
    CHECK(resume.detail.width == 5 && resume.detail.height == 4 && resume.detail.cells);
    CHECK(resume.detail.cells[0] == 255 && resume.detail.cells[12] == 31 && resume.detail.cells[19] == 0x37);
    state.expected_disc = 2;
    CHECK(fdps_resume_load(&disc, "stage17.sav", &resume, release_disc, &state));
    CHECK(state.calls == 3 && disc.active == 1 && resume.layer_count == 1);
    CHECK(matches_layer(&resume.layers[0], 3, 3, 0) && resume.layers[1].tiles == NULL);
    CHECK(!resume.layers[1].attributes && !fdps_resume_attribute_at(&resume.layers[1], 0, 0));
    CHECK(fdps_resume_load(&disc, "reused-icons.sav", &resume, release_disc, &state));
    CHECK(resume.icons.count == 3 && memcmp(resume.icons.ids, "\xf4\x00\x01", 3) == 0);
    CHECK(memcmp(resume.icons.actor_slots, "\x00\x01\x00\x02\x01", 5) == 0);
    icon = fdps_resume_icon_at(&resume, 0);
    CHECK(icon && icon == fdps_resume_icon_at(&resume, 2));
    CHECK(memcmp(icon->rgba + 16 * 4, (uint8_t[]){255, 255, 0, 255}, 4) == 0);
    icon = fdps_resume_icon_at(&resume, 3);
    CHECK(icon && memcmp(icon->rgba + 16 * 4, (uint8_t[]){0, 255, 255, 255}, 4) == 0);
    for (unsigned i = 0; i < 5; ++i) CHECK(resume.snapshot.actors[i].cache_slot == 255);
    CHECK(fdps_resume_load(&disc, "full-icon-index.sav", &resume, release_disc, &state));
    CHECK(resume.icons.count == FDPS_SAVE_ACTOR_CAPACITY);
    for (unsigned i = 0; i < FDPS_SAVE_ACTOR_CAPACITY; ++i)
        CHECK(resume.icons.ids[i] == i && resume.icons.actor_slots[i] == i);
    CHECK(fdps_resume_load(&disc, "zero-counts.sav", &resume, release_disc, &state));
    const fdps_resume_icons empty_icons = {0};
    CHECK(memcmp(&resume.icons, &empty_icons, sizeof(empty_icons)) == 0 && state.calls == 3);
    fdps_resume_close(&resume);
    CHECK(resume.layer_count == 0 && resume.layers[0].tiles == NULL && resume.detail.cells == NULL);
    CHECK(!fdps_resume_tile_at(&resume, 0, 0));
    CHECK(!fdps_resume_icon_at(&resume, 0));
    CHECK(!resume.layers[0].attributes && !fdps_resume_attribute_at(&resume.layers[0], 0, 0));
    fdps_resume_close(&resume);
    fdps_disc_close(&disc);
    return 0;
}

static bool rejects_manual_without_change(fdps_disc *disc, unsigned slot, fdps_manual_slot *saved,
                                          release_state *state, const char *message) {
    fdps_manual_slot before = *saved;
    SDL_IOStream *pack = disc->pack;
    int number = disc->active;
    Sint64 position = SDL_TellIO(pack);
    return !fdps_resume_prepare_manual(disc, "manual.sav", slot, saved, release_disc, state) &&
           strstr(SDL_GetError(), message) && disc->active == number && disc->pack == pack &&
           SDL_TellIO(pack) == position && memcmp(&before, saved, sizeof(before)) == 0;
}

static int check_manual(void) {
    fdps_disc disc = {0};
    fdps_manual_slot saved;
    release_state state = {.disc = &disc, .expected_disc = 1};

    CHECK(fdps_disc_init(&disc, "install", "cd1", "wrong") == 0);
    CHECK(fdps_resume_prepare_manual(&disc, "manual.sav", 1, &saved, release_disc, &state));
    CHECK(saved.header.stage == 17 && saved.header.roster_count == 0 && disc.active == 1);
    CHECK(SDL_SeekIO(disc.pack, 7, SDL_IO_SEEK_SET) >= 0);
    CHECK(rejects_manual_without_change(&disc, 2, &saved, &state, "disc number does not match"));
    CHECK(state.calls == 0 && read_disc_marker(&disc) == '1');
    fdps_disc_close(&disc);

    CHECK(fdps_disc_init(&disc, "install", "cd1", "cd2") == 0);
    CHECK(fdps_resume_prepare_manual(&disc, "manual.sav", 1, &saved, release_disc, &state));
    CHECK(SDL_SeekIO(disc.pack, 7, SDL_IO_SEEK_SET) >= 0);
    SDL_IOStream *old_pack = disc.pack;
    fdps_manual_slot before = saved;
    int target = 0;
    fdps_resume_pending *pending = fdps_resume_begin_manual(&disc, "manual.sav", 2, &target);
    CHECK(pending && target == 2 && disc.active == 1 && disc.pack == old_pack && SDL_TellIO(old_pack) == 7);
    fdps_resume_state active = {0};
    CHECK(fdps_resume_commit(&pending, &active, release_disc, &state) == FDPS_DISC_INVALID);
    CHECK(pending && state.calls == 0 && !active.detail.cells);
    fdps_resume_cancel(&pending);
    CHECK(!pending && disc.active == 1 && disc.pack == old_pack && SDL_TellIO(old_pack) == 7);

    pending = fdps_resume_begin_manual(&disc, "manual.sav", 2, &target);
    CHECK(pending);
    state.busy = true;
    CHECK(fdps_resume_commit_manual(&pending, &saved, release_disc, &state) == FDPS_DISC_BUSY);
    CHECK(pending && state.calls == 1 && disc.active == 1 && disc.pack == old_pack && SDL_TellIO(old_pack) == 7);
    CHECK(memcmp(&before, &saved, sizeof(saved)) == 0);
    state.busy = false;
    CHECK(fdps_resume_commit_manual(&pending, &saved, release_disc, &state) == FDPS_DISC_OK && !pending);
    CHECK(saved.header.stage == 18 && saved.header.roster_count == 32 && saved.roster[31].icon_id == 32);
    CHECK(state.calls == 2 && read_disc_marker(&disc) == '2');
    state.expected_disc = 2;
    CHECK(fdps_resume_prepare_manual(&disc, "manual.sav", 1, &saved, release_disc, &state));
    CHECK(state.calls == 3 && saved.header.stage == 17 && read_disc_marker(&disc) == '1');
    fdps_disc_close(&disc);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--campaign-config")) return check_campaign_config();
    if (argc == 5 && !strcmp(argv[1], "--campaign-handoff")) return check_campaign_handoff(argv[2], argv[3], argv[4]);
    if (argc == 3 && !strcmp(argv[1], "--event-item-award")) return check_event_item_award(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "--spell-immunity")) return check_configured_spell_immunity();
    if (argc == 2 && !strcmp(argv[1], "--spell-damage")) return check_table_spell_damage();
    if (argc == 2 && !strcmp(argv[1], "--physical")) return check_stat_attacks();
    if (argc == 2 && !strcmp(argv[1], "--weapon-effects")) return check_weapon_effects();
    if (argc == 3 && !strcmp(argv[1], "--hold-lock")) {
        intptr_t lock = fd2_try_lock_file(argv[2]);
        CHECK(lock != -1);
        puts("ready");
        fflush(stdout);
        (void)getchar();
        fd2_unlock_file(lock);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "--fingerprint")) return fingerprint_snapshot(argv[2]);
    if (argc == 4 && !strcmp(argv[1], "--fingerprint-slot")) return fingerprint_slot(argv[3], (unsigned)SDL_atoi(argv[2]));
    if (argc == 6 && !strcmp(argv[1], "--fingerprint-terrain"))
        return fingerprint_terrain(argv[2], argv[3], argv[4], argv[5]);
    if (argc == 6 && !strcmp(argv[1], "--fingerprint-actors"))
        return fingerprint_actors(argv[2], argv[3], argv[4], argv[5]);
    if (argc == 7 && !strcmp(argv[1], "--check-cross-disc"))
        return check_cross_disc(argv[2], argv[3], argv[4], argv[5], argv[6]);
    if (argc == 8 && !strcmp(argv[1], "--copy-active"))
        return copy_active(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7]);
    if (argc == 7 && !strcmp(argv[1], "--first-active"))
        return copy_active(argv[2], argv[3], argv[4], NULL, argv[5], argv[6]);
    if (argc == 9 && !strcmp(argv[1], "--copy-manual"))
        return copy_manual(argv[2], argv[3], argv[4], argv[5], argv[6], (unsigned)SDL_atoi(argv[7]), argv[8]);
    if (argc == 8 && !strcmp(argv[1], "--first-manual"))
        return copy_manual(argv[2], argv[3], argv[4], NULL, argv[5], (unsigned)SDL_atoi(argv[6]), argv[7]);
    CHECK(argc == 1);
    fdps_disc disc = {0};
    fdps_active_snapshot snapshot = {0};
    release_state state = {.disc = &disc, .expected_disc = 1};

    CHECK(fdps_save_load_active("capacity.sav", &snapshot));
    CHECK(matches_snapshot(&snapshot, 17, 96, 32));
    CHECK(fdps_save_load_active("zero-counts.sav", &snapshot));
    CHECK(matches_snapshot(&snapshot, 17, 0, 0));

    CHECK(fdps_disc_init(&disc, "install", "cd1", "wrong") == 0);
    CHECK(fdps_resume_prepare(&disc, "stage17.sav", &snapshot, release_disc, &state));
    CHECK(disc.active == 1 && matches_snapshot(&snapshot, 17, 2, 1) && state.calls == 0);
    CHECK(snapshot.actors[0].cell.x == (uint8_t)(13 * 0x12a3 + 17));
    CHECK(snapshot.actors[0].cell.y == (uint8_t)(13 * 0x12a4 + 17));
    CHECK(snapshot.actors[0].cache_slot == (uint8_t)(13 * 0x12a5 + 17));
    CHECK(snapshot.actors[0].flags == (uint8_t)(13 * 0x12a8 + 17));
    CHECK(snapshot.actors[0].side == (uint8_t)(13 * 0x12a9 + 17));
    CHECK(snapshot.actors[0].icon_id == (uint8_t)(13 * 0x12aa + 17));
    CHECK(SDL_SeekIO(disc.pack, 5, SDL_IO_SEEK_SET) >= 0);
    CHECK(rejects_without_change(&disc, "stage18.sav", &snapshot, &state, "disc number does not match"));
    CHECK(state.calls == 0 && read_disc_marker(&disc) == '1');
    fdps_disc_close(&disc);

    CHECK(fdps_disc_init(&disc, "install", "cd1", "cd2") == 0);
    CHECK(fdps_resume_prepare(&disc, "stage17.sav", &snapshot, release_disc, &state));
    CHECK(disc.active == 1 && SDL_SeekIO(disc.pack, 6, SDL_IO_SEEK_SET) >= 0);
    CHECK(fdps_resume_prepare(&disc, "stage17.sav", &snapshot, release_disc, &state));
    CHECK(SDL_TellIO(disc.pack) == 6 && state.calls == 0);
    CHECK(rejects_without_change(&disc, "stage16.sav", &snapshot, &state, "Invalid scene MAP template extent in MAP16.DAT"));
    CHECK(rejects_without_change(&disc, "bad-map.sav", &snapshot, &state, "Invalid saved MAP template extent"));
    CHECK(rejects_without_change(&disc, "bad-icon.sav", &snapshot, &state, "Actor 66 icon 245 is outside ICON.CEL frame range"));
    CHECK(rejects_without_change(&disc, "stage19.sav", &snapshot, &state, "ATTR191.DAT"));
    CHECK(rejects_without_change(&disc, "stage20.sav", &snapshot, &state, "Invalid group count or length"));
    CHECK(rejects_without_change(&disc, "stage21.sav", &snapshot, &state, "dimensions or length in M21.DTL"));
    CHECK(rejects_without_change(&disc, "stage22.sav", &snapshot, &state, "does not cover M220.MPL"));
    CHECK(rejects_without_change(&disc, "stage23.sav", &snapshot, &state, "dimensions or length in M231.MPL"));
    CHECK(rejects_without_change(&disc, "stage24.sav", &snapshot, &state, "Tile 1 at (2,2) in M240.MPL"));
    CHECK(rejects_without_change(&disc, "stage25.sav", &snapshot, &state, "Tile 1 at (512,0) in M251.MPL"));
    CHECK(rejects_without_change(&disc, "stage26.sav", &snapshot, &state, "Terrain state index 32 at (2,2) in M26.DTL"));
    CHECK(rejects_without_change(&disc, "stage27.sav", &snapshot, &state, "Saved terrain tile 2 at (2,2) in M270.MPL"));
    CHECK(rejects_without_change(&disc, "stage28.sav", &snapshot, &state, "Invalid scene ATTR length in ATTR280.DAT"));
    CHECK(rejects_without_change(&disc, "stage29.sav", &snapshot, &state, "Invalid scene CEL index in M290.CEL"));
    const unsigned unsupported_stages[] = {30, 46, 52, 55};
    for (size_t i = 0; i < SDL_arraysize(unsupported_stages); ++i) {
        char file[24], message[48];
        SDL_snprintf(file, sizeof(file), "unsupported%u.sav", unsupported_stages[i]);
        SDL_snprintf(message, sizeof(message), "Unsupported active snapshot stage %u", unsupported_stages[i]);
        CHECK(rejects_without_change(&disc, file, &snapshot, &state, message));
    }
    CHECK(rejects_without_change(&disc, "bad-count.sav", &snapshot, &state, "invalid count"));
    CHECK(rejects_without_change(&disc, "bad-roster.sav", &snapshot, &state, "invalid count"));
    CHECK(rejects_without_change(&disc, "empty.sav", &snapshot, &state, "snapshot is empty"));
    CHECK(rejects_without_change(&disc, "damaged.sav", &snapshot, &state, "checksum mismatch"));
    CHECK(state.calls == 0);

    state.busy = true;
    CHECK(rejects_without_change(&disc, "stage18.sav", &snapshot, &state, "Cannot release current disc"));
    CHECK(state.calls == 1 && read_disc_marker(&disc) == '1');
    state.busy = false;
    CHECK(fdps_resume_prepare(&disc, "stage18.sav", &snapshot, release_disc, &state));
    CHECK(state.calls == 2 && disc.active == 2 && matches_snapshot(&snapshot, 18, 67, 1));
    CHECK(read_disc_marker(&disc) == '2');
    state.expected_disc = 2;
    CHECK(rejects_without_change(&disc, "stage15.sav", &snapshot, &state, "FDETXT16.TXT fragment 0 glyph 2 is out of range"));
    CHECK(state.calls == 2);
    CHECK(fdps_resume_prepare(&disc, "stage17.sav", &snapshot, release_disc, &state));
    CHECK(state.calls == 3 && disc.active == 1 && matches_snapshot(&snapshot, 17, 2, 1));
    CHECK(read_disc_marker(&disc) == '1');
    fdps_disc_close(&disc);
    if (check_manual() != 0) return 1;
    if (check_pending() != 0 || check_session() != 0 || check_route_bounds() != 0 || check_weighted_route() != 0) return 1;
    if (check_route_occupancy() != 0 || check_scene_actions() != 0 || check_scene_targets() != 0) return 1;
    if (check_scene_attack_commit() != 0 || check_enemy_actions() != 0 || check_configured_enemy_actions() != 0 ||
        check_enemy_pursuit() != 0 || check_configured_spell() != 0 || check_numbered_spells() != 0 ||
        check_configured_heal_spell() != 0 || check_configured_heal_variance() != 0 ||
        check_configured_mp_spell() != 0 || check_configured_spell_hit_chance() != 0 ||
        check_configured_hinder_spell() != 0 || check_configured_drain_spell() != 0 ||
        check_configured_area_spell() != 0 || check_configured_status_spells() != 0 ||
        check_configured_revive_spell() != 0 || check_configured_experience() != 0 ||
        check_table_spell_parameters() != 0 || check_terrain_spell_range() != 0 || check_line_spell_range() != 0 ||
        check_landing_spell_range() != 0 || check_table_spell_area() != 0 || check_learned_spells() != 0 ||
        check_configured_heal_item() != 0 || check_configured_item_targets() != 0 || check_configured_item_give() != 0 ||
        check_configured_weapon_change() != 0 || check_configured_item_discard() != 0 || check_configured_shop() != 0 ||
        check_configured_recovery_service() != 0 || check_configured_tavern() != 0 || check_configured_promotion() != 0 ||
        check_configured_victory() != 0 || check_round_flow() != 0 || check_cell_flow() != 0 || check_funds_effect() != 0) return 1;
    if (check_unit_event_flow() != 0 || check_unit_events() != 0 || check_campaign_config() != 0) return 1;
    if (check_active_write() != 0) return 1;
    if (check_manual_write() != 0) return 1;
    return check_terrain();
}
