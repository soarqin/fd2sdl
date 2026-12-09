/* 以合成文字表核对过关对白的读入、插入和光标。 */
#include "common/fs/asset_io.h"
#include "common/fs/host_files.h"
#include "fdps/text.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

static bool expect_token(const fdps_text_dialogue *dialogue, fdps_text_cursor *cursor, uint16_t word, uint16_t speaker) {
    const fdps_text_token token = fdps_text_dialogue_next(dialogue, cursor);
    return (token.word == word && token.speaker == speaker) ||
           SDL_SetError("Dialogue expected word %u from %u, got word %u from %u",
                        (unsigned)word, (unsigned)speaker, (unsigned)token.word, (unsigned)token.speaker);
}

static bool expect_words(const fdps_text_dialogue *dialogue, const uint16_t *expected, size_t count) {
    fdps_text_cursor cursor = {0};
    for (size_t i = 0; i < count; ++i)
        if (!expect_token(dialogue, &cursor, expected[i], FDPS_TEXT_NO_SPEAKER)) return false;
    return expect_token(dialogue, &cursor, FDPS_TEXT_END, FDPS_TEXT_NO_SPEAKER);
}

static bool rejects(fdps_text_dialogue *dialogue, SDL_IOStream *file, const fdps_vfs *archive,
                    const char *name, const fdps_text_values *values, const char *message) {
    const fdps_text_run before = dialogue->runs[0];
    if (fdps_text_load_dialogue(dialogue, file, archive, name, 0, values))
        return SDL_SetError("Unexpectedly loaded %s", name);
    if (dialogue->runs[0].words != before.words || dialogue->runs[0].count != before.count)
        return SDL_SetError("Failed load changed the previous dialogue");
    return SDL_strstr(SDL_GetError(), message) != NULL;
}

static bool check_speakers(SDL_IOStream *file, const fdps_vfs *archive) {
    static const fdps_text_speaker_binding speakers[] = {{0xfffc, 1}, {9, 0}};
    static const fdps_text_speaker_binding ambiguous[] = {{0xfffc, 1}, {0xfffc, 2}};
    static const fdps_text_token expected[] = {
        {2, 1}, {FDPS_TEXT_LINE, 1}, {3, 1}, {4, 3}, {FDPS_TEXT_PAGE, 3},
        {5, 3}, {FDPS_TEXT_END, FDPS_TEXT_NO_SPEAKER}
    };
    fdps_text_values values = {
        .common = {{.fragment = 4, .present = true}},
        .speakers = speakers, .speaker_count = SDL_arraysize(speakers), .actor_count = 4
    };
    fdps_text_dialogue dialogue = {0};
    bool ok = fdps_text_load_dialogue(&dialogue, file, archive, "SPEAKER.TXT", 0, &values) &&
              rejects(&dialogue, file, archive, "SPEAKER.TXT", NULL, "has no binding for speaker ID 65532") &&
              rejects(&dialogue, file, archive, "SPKRANGE.TXT", &values, "speaker index 4 is out of range") &&
              rejects(&dialogue, file, archive, "SPKSHORT.TXT", &values, "is missing a speaker argument");
    values.actor_count = 1;
    ok = ok && rejects(&dialogue, file, archive, "SPEAKER.TXT", &values, "speaker index 1 is out of range");
    values.actor_count = 4;
    values.speakers = ambiguous;
    values.speaker_count = SDL_arraysize(ambiguous);
    ok = ok && rejects(&dialogue, file, archive, "SPEAKER.TXT", &values, "speaker ID 65532 has multiple bindings");
    fdps_text_cursor cursor = {0};
    /* 第一个控制字和参数跨过初次分配的 32 字容量。 */
    for (unsigned i = 0; ok && i < 31; ++i)
        ok = expect_token(&dialogue, &cursor, 1, FDPS_TEXT_NO_SPEAKER);
    for (size_t i = 0; ok && i < SDL_arraysize(expected); ++i)
        ok = expect_token(&dialogue, &cursor, expected[i].word, expected[i].speaker);
    fdps_text_close_dialogue(&dialogue);
    return ok;
}

static bool check(SDL_IOStream *file, const fdps_vfs *archive) {
    static const uint16_t digits[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    static const uint16_t invalid_digits[] = {16, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    static const uint16_t expected[] = {
        1, 10, 2, 1, 4, 7, 4, 8, 3, 6, 4, 8, FDPS_TEXT_LINE, FDPS_TEXT_PAGE, 2,
        10, 2, 1, 4, 7, 4, 8, 3, 6, 4, 8, FDPS_TEXT_LINE, 0
    };
    fdps_text_values values = {
        .common = {{.fragment = 1, .present = true}, {.fragment = 2, .present = true}},
        .decimal_glyphs = &digits, .number = INT32_MIN
    };
    fdps_text_dialogue dialogue = {0};
    bool ok = fdps_text_load_dialogue(&dialogue, file, archive, "DIALOGUE.TXT", 0, &values) &&
              expect_words(&dialogue, expected, SDL_arraysize(expected)) &&
              rejects(&dialogue, file, archive, "DIALOGUE.TXT", NULL, "needs a binding for control 0xfffc") &&
              rejects(&dialogue, file, archive, "NUMBER.TXT", NULL, "needs a number binding");
    values.common[0].fragment = 3;
    ok = ok && rejects(&dialogue, file, archive, "DIALOGUE.TXT", &values, "has a circular text insertion");
    values.common[0].fragment = 5;
    ok = ok && rejects(&dialogue, file, archive, "DIALOGUE.TXT", &values, "FDETXT00.TXT fragment 5 is out of range");
    values.number = 0;
    values.decimal_glyphs = &invalid_digits;
    ok = ok && rejects(&dialogue, file, archive, "NUMBER.TXT", &values, "number glyph 16 is out of range") &&
         expect_words(&dialogue, expected, SDL_arraysize(expected));
    fdps_text_close_dialogue(&dialogue);

    values.common[0].fragment = 0;
    ok = ok && fdps_text_load_dialogue(&dialogue, file, archive, "EMPTY.TXT", 0, &values) &&
         expect_words(&dialogue, NULL, 0);
    fdps_text_close_dialogue(&dialogue);
    return ok && check_speakers(file, archive);
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    SDL_IOStream *file = fd_open_asset(argv[1]);
    fdps_vfs archive = {0};
    bool ok = file && fdps_vfs_open(&archive, file) == 0
              ? check(file, &archive) : SDL_SetError("Cannot open dialogue fixture");
    if (!ok) fprintf(stderr, "%s\n", SDL_GetError());
    fdps_vfs_close(&archive);
    if (file && !SDL_CloseIO(file)) ok = false;
    if (ok) puts("fdps_text: nested inserts, INT32_MIN, speaker bindings and boundary checks preserve state");
    return ok ? 0 : 1;
}
