#include "common/fs/asset_io.h"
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

static int check_manual_write(void) {
    const char *roots[] = {"cd1", "cd2"};
    const fd2_output_policy policy = {.game_dir = "install", .read_only_roots = roots, .read_only_count = 2};
    fdps_manual_slot saved;
    CHECK(fdps_save_load_manual("manual.sav", 2, &saved));
    fdps_manual_slot slots[FDPS_SAVE_MANUAL_SLOTS];
    CHECK(fdps_save_read_slots("manual.sav", false, slots));
    CHECK(!memcmp(&slots[1], &saved, sizeof(saved)));
    CHECK(!fdps_save_read_slots("damaged.sav", true, slots));
    CHECK(!fdps_save_read_slots("missing.sav", false, slots));
    CHECK(!memcmp(&slots[1], &saved, sizeof(saved)));
    CHECK(fdps_save_read_slots("missing.sav", true, slots));
    for (unsigned i = 0; i < FDPS_SAVE_MANUAL_SLOTS; ++i) CHECK(slots[i].header.stage == UINT8_MAX);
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
    CHECK(!fdps_session_actor_at(&session, 0, 0));
    CHECK(fdps_session_begin_load(&session, "stage17.sav", 0));
    CHECK(session.target_disc == 1 && !session.active.detail.cells && disc.active == 0);
    CHECK(fdps_session_commit(&session, release_disc, &release) == FDPS_DISC_OK);
    CHECK(!session.pending && !session.target_disc && session.active.snapshot.header.stage == 17);
    CHECK(fdps_session_can_save(&session, 0) && !fdps_session_can_save(&session, 1));
    CHECK(session.active.snapshot.header.cursor.x == 41 && session.active.snapshot.header.cursor.y == 19);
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
    CHECK(fdps_session_actor_at(&session, 0, 1) == old_actor);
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
    CHECK(!fdps_session_move_cursor(&session, -1, 0));
    CHECK(fdps_session_actor_at(&session, 1, 0) == &session.active.snapshot.actors[1]);
    CHECK(fdps_session_actor_at(&session, 2, 3) == &session.active.snapshot.actors[0]);
    CHECK(!fdps_session_actor_at(&session, 0, 1) && !fdps_session_actor_at(&session, 0, 4));
    /* 此单位在 DTL 内，底层 MPL 以外仍不能规划路线。 */
    CHECK(fdps_session_move_cursor(&session, 2, 3));
    CHECK(!fdps_session_can_begin_route(&session) && !fdps_session_begin_route(&session));
    CHECK(fdps_session_move_cursor(&session, -1, -3));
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
    CHECK(!fdps_session_actor_at(&session, 1, 0));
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
    snapshot->actors[1].items[0].flags = 0;
    CHECK(fdps_resume_weapon_range(&disc, target, &weapon) == FDPS_WEAPON_RANGE_NONE);
    snapshot->actors[1].items[0] = before.actors[1].items[0];
    CHECK(fdps_session_focus_target(&session, true) && fdps_session_target_pair(&session, NULL, &target));
    CHECK(target == &snapshot->actors[2]);
    snapshot->actors[2].items[0].id = UINT8_MAX;
    CHECK(fdps_resume_weapon_range(&disc, target, &weapon) == FDPS_WEAPON_RANGE_ERROR);
    snapshot->actors[2].items[0] = before.actors[2].items[0];
    CHECK(fdps_session_select_target(&session, 2, 1));
    CHECK(!fdps_session_move_cursor(&session, 1, 0) && !fdps_session_can_commit_wait(&session));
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

/* 21 号法术可把队友送回施法者刚离开的格子。行动者不能由重叠时的槽序决定。 */
static int check_moving_teleport(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "targets.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    snapshot->header.actor_count = 2;
    const fdps_saved_cell origin = {0, 0}, landing = {1, 0}, ally = {2, 0};
    const fdps_spell_parameters teleport = {.range = 1, .hit_chance = 100, .mp_cost = 50, .side_mode = 1};
    for (unsigned i = 0; i < 2; ++i) {
        fdps_saved_unit *caster = &snapshot->actors[i], *target = &snapshot->actors[1 - i];
        snapshot->header.cursor = origin;
        *caster = (fdps_saved_unit){.cell = origin, .side = FDPS_PLAYER_SIDE, .character_id = 3, .movement_points = 3};
        *target = (fdps_saved_unit){.cell = ally, .side = FDPS_PLAYER_SIDE};
        caster->learned_spells[21 / 8] = 1u << (21 % 8);
        fdps_save_set_unit_mp(caster, 60);
        fdps_save_set_unit_hp(caster, 20);
        fdps_save_set_unit_hp(target, 20);
        CHECK(fdps_session_begin_field_route(&session) && fdps_session_move_field_cursor(&session, 1, 0));
        CHECK(fdps_session_begin_field_spell(&session, 21, teleport));
        CHECK(fdps_session_select_field_spell(&session, ally));
        CHECK(!fdps_session_select_field_spell(&session, landing));
        CHECK(fdps_session_select_field_spell(&session, origin));
        uint16_t mp;
        CHECK(fdps_session_charge_field_spell(&session, &mp) && mp == 10);
        fdps_map_spell_result results[FDPS_SAVE_ACTOR_CAPACITY];
        CHECK(fdps_session_resolve_map_spell(&session, results) && results[0].kind == FDPS_MAP_SPELL_MOVE);
        CHECK(fdps_session_route_actor(&session) == caster);
        CHECK(!fdps_session_can_save(&session, 0));
        fdps_session_cancel_targets(&session);
        fdps_session_cancel_route(&session);
        CHECK(fdps_session_resolve_map_spell(&session, results) && results[0].kind == FDPS_MAP_SPELL_REPEAT);
        CHECK(fdps_session_resolve_map_spell(&session, results) && !fdps_session_map_spell_pending(&session));
        CHECK(fdps_session_commit_field_spell(&session));
        fdps_session_finish_field_attack(&session);
        CHECK(fdps_session_actor_at(&session, 0, 0) == target && fdps_session_actor_at(&session, 1, 0) == caster);
        CHECK(fdps_save_unit_mp(caster) == 10 && caster->flags == FDPS_SAVED_UNIT_ACTED && !target->flags);
    }
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    return 0;
}

static int check_sparse_inventory(void) {
    fdps_disc disc = {0};
    CHECK(fdps_disc_init(&disc, "target-install", "cd1", "cd2") == 0);
    fdps_active_snapshot party = {.header = {.roster_count = 2}};
    fdps_saved_unit *sender = &party.roster[0], *recipient = &party.roster[1];
    for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i)
        sender->items[i] = recipient->items[i] = (fdps_saved_item){FDPS_SAVED_ITEM_EMPTY, 255};
    sender->items[2] = (fdps_saved_item){FDPS_SAVED_ITEM_EQUIPPED, 1};
    sender->items[4] = (fdps_saved_item){0, 7};
    sender->items[7] = (fdps_saved_item){0, 4};
    fdps_item_parameters items[FDPS_SAVED_ITEM_SLOTS];
    CHECK(fdps_resume_read_items(&disc, sender, items));
    CHECK(!items[0].type && items[2].attack == 22 && items[4].attack == -153);
    const fdps_active_snapshot before = party;
    bool equipped;
    CHECK(!fdps_resume_equip_item(&disc, sender, 7, &equipped) && !equipped);
    int price;
    CHECK(fdps_session_village_trade(&disc, &party, 0, 1, true, false, true, &price) == FDPS_VILLAGE_TRADE_ERROR);
    CHECK(fdps_session_village_transfer(&disc, &party, 0, 0, 1) == FDPS_VILLAGE_TRADE_ERROR);
    CHECK(!memcmp(&before, &party, sizeof(party)));
    CHECK(fdps_session_village_trade(&disc, &party, 0, 7, false, false, true, &price) == FDPS_VILLAGE_TRADE_READY);
    CHECK(sender->items[0].id == 7 && sender->items[0].flags == FDPS_SAVED_ITEM_EQUIPPED && !sender->items[2].flags);
    party = before;
    CHECK(fdps_session_village_trade(&disc, &party, 0, 7, true, false, true, &price) == FDPS_VILLAGE_TRADE_READY);
    CHECK(sender->items[7].flags == FDPS_SAVED_ITEM_EMPTY && sender->items[7].id == 4);
    CHECK(fdps_session_village_transfer(&disc, &party, 0, 2, 1) == FDPS_VILLAGE_TRADE_READY);
    CHECK(recipient->items[0].id == 1 && !recipient->items[0].flags && sender->items[3].id == 7);
    CHECK(fdps_session_village_transfer(&disc, &party, 0, 3, 0) == FDPS_VILLAGE_TRADE_READY);
    CHECK(fdps_save_unit_item_count(sender) == 1 && sender->items[0].id == 7 && !sender->items[0].flags);
    fdps_disc_close(&disc);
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

static int check_field_mp_recovery(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "weighted-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "stage18-zero.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_active_snapshot *snapshot = &session.active.snapshot;
    fdps_saved_unit *actors = snapshot->actors;
    snapshot->header.actor_count = 12;
    for (unsigned i = 0; i <= snapshot->header.actor_count; ++i) {
        actors[i] = (fdps_saved_unit){.side = FDPS_PLAYER_SIDE};
        for (unsigned item = 0; item < FDPS_SAVED_ITEM_SLOTS; ++item)
            actors[i].items[item].flags = FDPS_SAVED_ITEM_EMPTY;
        fdps_save_set_unit_mp(&actors[i], 118);
        fdps_save_set_unit_max_mp(&actors[i], 206);
    }
    actors[4].items[0] = (fdps_saved_item){.id = 167, .flags = FDPS_SAVED_ITEM_EQUIPPED};
    actors[8].items[0] = (fdps_saved_item){.id = 177, .flags = FDPS_SAVED_ITEM_EQUIPPED};
    const fdps_saved_item recovery_item = {.id = 179};
    actors[4].items[1] = recovery_item;
    actors[1].items[0] = recovery_item;
    actors[2].items[0] = recovery_item;
    actors[3].items[0] = recovery_item;
    actors[10].items[0] = recovery_item;
    actors[12].items[0] = recovery_item;
    actors[2].flags = 4;
    actors[10].action_lock = 2;
    fdps_save_set_unit_mp(&actors[1], 205);
    fdps_save_set_unit_mp(&actors[3], 206);

    /* sub_1E3F0 @0x1e644 先查两项装备，再扫描全部物品 179，已回复过的单位可再次回复。 */
    static const struct {
        unsigned slot, amount;
        uint16_t mp;
        uint32_t rng;
    } sequence[] = {{4, 14, 132, 0x4ff8f20e}, {8, 13, 131, 0xab93842f},
                    {1, 13, 206, 0x2b6fca3c}, {4, 14, 146, 0x349f93c5},
                    {10, 13, 131, 0x5656211a}};
    fdps_saved_unit expected[13];
    memcpy(expected, actors, sizeof(expected));
    session.field_random_state = 9;
    unsigned next = 0, slot = UINT_MAX, amount = UINT_MAX;
    for (size_t i = 0; i < SDL_arraysize(sequence); ++i) {
        CHECK(fdps_session_next_field_mp_recovery(&session, &next, &slot, &amount));
        CHECK(slot == sequence[i].slot && amount == sequence[i].amount);
        CHECK(session.field_random_state == sequence[i].rng);
        fdps_save_set_unit_mp(&expected[slot], sequence[i].mp);
        CHECK(memcmp(actors, expected, sizeof(expected)) == 0);
    }
    slot = amount = UINT_MAX;
    CHECK(!fdps_session_next_field_mp_recovery(&session, &next, &slot, &amount));
    CHECK(slot == UINT_MAX && amount == UINT_MAX && session.field_random_state == 0x5656211a);
    CHECK(memcmp(actors, expected, sizeof(expected)) == 0);

    /* 找到了未装备的 166 时不再回退到已装备的 167。 */
    snapshot->header.actor_count = 5;
    actors[4].items[1].id = 166;
    next = 0;
    CHECK(!fdps_session_next_field_mp_recovery(&session, &next, &slot, &amount));
    CHECK(slot == UINT_MAX && amount == UINT_MAX && session.field_random_state == 0x5656211a);
    CHECK(fdps_save_unit_mp(&actors[4]) == 146);

    /* sub_34520 @0x34520 按 sub_25240 的非空槽总数扫描前 count 个槽位编号。 */
    actors[0].items[0] = (fdps_saved_item){.flags = FDPS_SAVED_ITEM_EMPTY, .id = 179};
    actors[0].items[1] = (fdps_saved_item){.flags = 0, .id = 1};
    fdps_save_set_unit_mp(&actors[0], 100);
    next = 0;
    CHECK(fdps_session_next_field_mp_recovery(&session, &next, &slot, &amount) && slot == 0 && amount > 0);

    /* sub_1C2E0 @0x1c2e0 朝向计算：平手时优先纵向。 */
    CHECK(fdps_saved_cell_facing((fdps_saved_cell){5, 5}, (fdps_saved_cell){5, 8}) == 0);
    CHECK(fdps_saved_cell_facing((fdps_saved_cell){5, 5}, (fdps_saved_cell){2, 5}) == 1);
    CHECK(fdps_saved_cell_facing((fdps_saved_cell){5, 5}, (fdps_saved_cell){5, 2}) == 2);
    CHECK(fdps_saved_cell_facing((fdps_saved_cell){5, 5}, (fdps_saved_cell){8, 5}) == 3);
    CHECK(fdps_saved_cell_facing((fdps_saved_cell){5, 5}, (fdps_saved_cell){7, 7}) == 0);
    CHECK(fdps_saved_cell_facing((fdps_saved_cell){5, 5}, (fdps_saved_cell){3, 3}) == 2);

    fdps_session_close(&session);
    fdps_disc_close(&disc);
    return 0;
}

/* sub_12960 @0x12a22、@0x12ad9 在敌军两轮行动中都分派移动时遇到的事件。 */
static int check_enemy_arrival(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "weighted-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "stage18-zero.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_resume_state *scene = &session.active;
    fdps_active_snapshot *snapshot = &scene->snapshot;
    snapshot->header.stage = 4;
    snapshot->header.actor_count = 35;
    snapshot->terrain_state[16] = 0;
    for (unsigned i = 0; i < 35; ++i) {
        snapshot->actors[i].flags = FDPS_SAVED_UNIT_ABSENT;
        snapshot->actors[i].bytes_27_36[13] = 0xa2;
    }
    /* (2,2) 是模式 0 落点。首槽以外的离场记录也参与原版的策略更新。 */
    scene->layers[0].attributes[1].flags = 0;
    scene->detail.cells[2 * scene->detail.width + 2] = 1;
    snapshot->stage_metadata[51] = 7;
    snapshot->stage_metadata[52] = 0;
    fdps_saved_unit *enemy = &snapshot->actors[34];
    *enemy = (fdps_saved_unit){.cell = {1, 2}, .side = 0, .movement_points = 3};
    enemy->bytes_27_36[13] = 4;
    enemy->bytes_27_36[14] = enemy->bytes_27_36[15] = 2;
    fdps_save_set_unit_hp(enemy, 56);
    fdps_save_set_unit_max_hp(enemy, 56);
    fdps_active_snapshot expected = *snapshot;
    CHECK(fdps_session_begin_field_ai(&session, 34, false, NULL));
    fdps_field_event_action arrival;
    CHECK(fdps_session_field_walk_event(&session, &arrival) && arrival.code == 7);
    fdps_session_cancel_route(&session);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_begin_field_ai(&session, 34, false, NULL));
    CHECK(fdps_session_commit_field_ai_wait(&session, &arrival) && arrival.code == 7);
    expected.actors[34].cell.x = 2;
    expected.actors[34].flags = FDPS_SAVED_UNIT_ACTED;
    expected.terrain_state[16] = 1;
    for (unsigned i = 6; i < 35; ++i) expected.actors[i].bytes_27_36[13] &= 0xf0;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    enemy->cell.x = 1;
    enemy->flags = 0;
    enemy->bytes_27_36[13] = 4;
    snapshot->actors[6].bytes_27_36[13] = 0xa9;
    CHECK(fdps_session_begin_field_ai(&session, 34, false, NULL));
    CHECK(fdps_session_commit_field_ai_wait(&session, &arrival) && arrival.code == 7);
    CHECK(snapshot->actors[6].bytes_27_36[13] == 0xa9 && enemy->bytes_27_36[13] == 4);
    /* 原地待机时恢复量与上限作有符号比较，取消不应提前改写 HP。 */
    enemy->flags = 0;
    fdps_save_set_unit_hp(enemy, 608);
    fdps_save_set_unit_max_hp(enemy, UINT16_MAX);
    expected = *snapshot;
    CHECK(fdps_session_begin_field_ai(&session, 34, false, NULL));
    CHECK(fdps_session_field_wait_recovers(&session));
    fdps_session_cancel_route(&session);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_begin_field_ai(&session, 34, false, NULL));
    CHECK(fdps_session_commit_field_ai_wait(&session, &arrival));
    CHECK(fdps_save_unit_hp(enemy) == UINT16_MAX && fdps_save_unit_max_hp(enemy) == UINT16_MAX);
    fdps_session_close(&session);
    fdps_disc_close(&disc);
    return 0;
}

static int check_player_chest(void) {
    fdps_disc disc = {0};
    fdps_session session = {.disc = &disc};
    CHECK(fdps_disc_init(&disc, "weighted-install", "cd1", "cd2") == 0);
    CHECK(fdps_session_begin_load(&session, "stage18-zero.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    fdps_resume_state *scene = &session.active;
    fdps_active_snapshot *snapshot = &scene->snapshot;
    fdps_saved_unit *unit = &snapshot->actors[0];
    enum { CHEST_INDEX = 31, DETAIL_OFFSET = 12, CHEST_ITEM = 198 };
    uint8_t *const reward = snapshot->stage_metadata + 83 + 3 * CHEST_INDEX;
    scene->has_item_table = true;
    snapshot->header.actor_count = 1;
    snapshot->header.cursor = (fdps_saved_cell){1, 2};
    *unit = (fdps_saved_unit){.cell = snapshot->header.cursor, .side = FDPS_PLAYER_SIDE, .movement_points = 3};
    fdps_save_set_unit_hp(unit, 56);
    fdps_save_set_unit_max_hp(unit, 56);
    for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i)
        unit->items[i] = (fdps_saved_item){.id = (uint8_t)(10 + i)};
    memcpy(reward, (uint8_t[]){0, CHEST_ITEM, 0}, 3);

    fdps_field_chest chest;
    CHECK(!fdps_session_field_chest(&session, 0, &chest));
    CHECK(fdps_session_begin_field_route(&session));
    CHECK(fdps_session_move_cursor(&session, 1, 0));
    bool rested;
    unsigned chest_actor;
    CHECK(fdps_session_commit_player_field_wait(&session, &rested, &chest_actor) && !rested && chest_actor == 1);
    CHECK(!(unit->flags & FDPS_SAVED_UNIT_ACTED) && unit->cell.x == 2 && unit->cell.y == 2);

    fdps_active_snapshot expected = *snapshot;
    CHECK(fdps_session_field_chest(&session, 0, &chest));
    CHECK(chest.index == CHEST_INDEX && chest.value == CHEST_ITEM && !chest.funds && chest.full);
    CHECK(!fdps_session_field_chest(&session, 1, &chest));
    CHECK(!fdps_session_commit_field_chest(&session, 0, -1));
    CHECK(!fdps_session_commit_field_chest(&session, 0, FDPS_SAVED_ITEM_SLOTS));
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(matches_layer(&scene->layers[0], 3, 3, 1) && scene->detail.cells[DETAIL_OFFSET] == CHEST_INDEX);

    /* 拒绝时只结束行动，箱内道具和地形保持原值。 */
    fdps_session_finish_field_chest(&session, 0);
    expected.actors[0].flags |= FDPS_SAVED_UNIT_ACTED;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_field_chest(&session, 0, &chest) && chest.value == CHEST_ITEM);
    CHECK(!fdps_session_can_save(&session, 0));
    fdps_save_clear_actions(snapshot);
    expected.actors[0].flags &= ~FDPS_SAVED_UNIT_ACTED;
    CHECK(fdps_session_save(&session, "chest-refused.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "chest-refused.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(SDL_RemovePath("chest-refused.sav"));
    scene->has_item_table = true;
    CHECK(fdps_session_field_chest(&session, 0, &chest) && chest.index == CHEST_INDEX && chest.value == CHEST_ITEM);
    CHECK(fdps_session_begin_field_route(&session));
    CHECK(fdps_session_commit_player_field_wait(&session, &rested, &chest_actor) && !rested && chest_actor == 1);
    expected = *snapshot;
    unit->items[2].flags = FDPS_SAVED_ITEM_EQUIPPED;

    CHECK(fdps_session_commit_field_chest(&session, 0, 2));
    expected.stage_metadata[83 + 3 * CHEST_INDEX + 1] = 12;
    memmove(expected.actors[0].items + 2, expected.actors[0].items + 3,
            (FDPS_SAVED_ITEM_SLOTS - 3) * sizeof(fdps_saved_item));
    expected.actors[0].items[FDPS_SAVED_ITEM_SLOTS - 1] = (fdps_saved_item){.id = CHEST_ITEM};
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(matches_layer(&scene->layers[0], 3, 3, 1) && scene->detail.cells[DETAIL_OFFSET] == CHEST_INDEX);
    CHECK(fdps_session_field_chest(&session, 0, &chest) && chest.value == 12 && chest.full);

    /* 询问只读取宝箱。恢复原道具并清出空槽，再确认领取。 */
    reward[1] = CHEST_ITEM;
    unit->items[4].flags = FDPS_SAVED_ITEM_EMPTY;
    expected = *snapshot;
    CHECK(fdps_session_field_chest(&session, 0, &chest) && chest.value == CHEST_ITEM && !chest.full);
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(fdps_session_commit_field_chest(&session, 0, -1));
    expected.terrain_state[CHEST_INDEX] = 1;
    expected.actors[0].items[4] = (fdps_saved_item){.id = CHEST_ITEM};
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(matches_layer(&scene->layers[0], 3, 3, 2) && scene->detail.cells[DETAIL_OFFSET] == 0);
    CHECK(!fdps_session_field_chest(&session, 0, &chest));
    CHECK(!fdps_session_commit_field_chest(&session, 0, -1));
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_finish_field_chest(&session, 0);
    fdps_save_clear_actions(snapshot);
    CHECK(fdps_session_save(&session, "chest-opened.sav", 0) == FD2_REPLACE_OK);
    CHECK(fdps_session_begin_load(&session, "chest-opened.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    CHECK(SDL_RemovePath("chest-opened.sav"));
    CHECK(snapshot->terrain_state[CHEST_INDEX] == 1 && unit->items[4].id == CHEST_ITEM && !unit->items[4].flags);
    CHECK(matches_layer(&scene->layers[0], 3, 3, 2) && scene->detail.cells[DETAIL_OFFSET] == 0);
    CHECK(fdps_session_begin_field_route(&session));
    CHECK(fdps_session_commit_player_field_wait(&session, &rested, &chest_actor) && !chest_actor);

    CHECK(fdps_session_begin_load(&session, "stage18-zero.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    snapshot->header.actor_count = 1;
    *unit = expected.actors[0];
    unit->side = 0;
    memcpy(reward, (uint8_t[]){1, 0x83, 0xff}, 3);
    memset(snapshot->header.funds_le, 0, sizeof(snapshot->header.funds_le));
    CHECK(!fdps_session_field_chest(&session, 0, &chest));
    CHECK(!fdps_session_commit_field_chest(&session, 0, -1));
    unit->side = FDPS_PLAYER_SIDE;
    CHECK(fdps_session_adjust_funds(&session, 200));
    expected = *snapshot;
    CHECK(fdps_session_field_chest(&session, 0, &chest) && chest.funds && chest.value == -125);
    CHECK(fdps_session_commit_field_chest(&session, 0, -1) && fdps_session_funds(&session) == 75);
    expected.header.funds_le[0] = 75;
    expected.terrain_state[CHEST_INDEX] = 1;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(matches_layer(&scene->layers[0], 3, 3, 2) && scene->detail.cells[DETAIL_OFFSET] == 0);

    /* 0x40 地格只置状态位，保留 MPL 与 DTL，下一次待机不再询问。 */
    CHECK(fdps_session_begin_load(&session, "stage18-zero.sav", 0));
    CHECK(fdps_session_commit(&session, NULL, NULL) == FDPS_DISC_OK);
    snapshot->header.actor_count = 1;
    *unit = expected.actors[0];
    scene->layers[0].attributes[1].flags = 0x40;
    memcpy(reward, (uint8_t[]){1, 0, 0}, 3);
    expected = *snapshot;
    CHECK(fdps_session_field_chest(&session, 0, &chest) && chest.hidden && chest.funds && !chest.value);
    CHECK(fdps_session_commit_field_chest(&session, 0, -1));
    expected.terrain_state[CHEST_INDEX] = 1;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(matches_layer(&scene->layers[0], 3, 3, 1) && scene->detail.cells[DETAIL_OFFSET] == CHEST_INDEX);
    CHECK(!fdps_session_field_chest(&session, 0, &chest));

    /* sub_184F0 @0x188d8 确认后调用 sub_370E0。错关、短单位表、未知事件和
     * 拒绝开箱都不得提前改写策略。保留满包、策略高位、宝箱状态及原始奖励。 */
    snapshot->terrain_state[CHEST_INDEX] = 0;
    snapshot->terrain_state[16] = 0;
    memcpy(reward, (uint8_t[]){2, 7, 0}, 3);
    snapshot->header.actor_count = 35;
    CHECK(!fdps_session_field_chest(&session, 0, &chest));
    snapshot->header.stage = 4;
    snapshot->header.actor_count = 34;
    CHECK(!fdps_session_commit_field_chest(&session, 0, -1));
    snapshot->header.actor_count = 35;
    reward[1] = 50;
    CHECK(!fdps_session_field_chest(&session, 0, &chest));
    reward[1] = 7;
    for (unsigned i = 5; i <= 35; ++i) snapshot->actors[i].bytes_27_36[13] = 0xa2;
    unit->flags = 0;
    expected = *snapshot;
    CHECK(fdps_session_field_chest(&session, 0, &chest) && chest.strategy && !chest.funds && !chest.full);
    CHECK(!fdps_session_commit_field_chest(&session, 0, 0));
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    fdps_session_finish_field_chest(&session, 0);
    expected.actors[0].flags = FDPS_SAVED_UNIT_ACTED;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    unit->flags = expected.actors[0].flags = 0;
    CHECK(fdps_session_commit_field_chest(&session, 0, -1));
    expected.terrain_state[16] = 1;
    for (unsigned i = 6; i < 35; ++i) expected.actors[i].bytes_27_36[13] = 0xa0;
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    snapshot->actors[6].bytes_27_36[13] = expected.actors[6].bytes_27_36[13] = 0xa3;
    CHECK(fdps_session_commit_field_chest(&session, 0, -1));
    CHECK(!memcmp(snapshot, &expected, sizeof(expected)));
    CHECK(matches_layer(&scene->layers[0], 3, 3, 1) && scene->detail.cells[DETAIL_OFFSET] == CHEST_INDEX);

    fdps_session_close(&session);
    fdps_disc_close(&disc);
    puts("fdps player chest: wait, read-only choice, full inventory exchange, signed funds, strategy and map state passed");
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
    if (argc == 3 && !strcmp(argv[1], "--hold-lock")) {
        intptr_t lock = fd2_try_lock_file(argv[2]);
        CHECK(lock != -1);
        puts("ready");
        fflush(stdout);
        (void)getchar();
        fd2_unlock_file(lock);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "--fingerprint-slot")) return fingerprint_slot(argv[3], (unsigned)SDL_atoi(argv[2]));
    if (argc == 8 && !strcmp(argv[1], "--copy-active"))
        return copy_active(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7]);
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
    if (check_route_occupancy() != 0 || check_scene_targets() != 0 || check_moving_teleport() != 0 ||
        check_sparse_inventory() != 0 || check_funds_effect() != 0) return 1;
    if (check_active_write() != 0) return 1;
    if (check_manual_write() != 0) return 1;
    if (check_field_mp_recovery() != 0) return 1;
    if (check_player_chest() != 0) return 1;
    if (check_enemy_arrival() != 0) return 1;
    return check_terrain();
}
