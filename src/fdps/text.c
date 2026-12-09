/* FDPS.EXE 的 sub_1FF60（LE VA 0x1ff60）读取片段和控制字。
 * 字模槽宽度来自 sub_29660（0x29660），字模索引见 sub_1FD80（0x1fd80）。 */
#include "common/fs/asset_io.h"
#include "text.h"
#include "common/font/glyph16.h"

#include <SDL3/SDL.h>
#include <inttypes.h>
#include <limits.h>

enum {
    TEXT_INSERT_NUMBER = 0xfffa, TEXT_INSERT_FIRST = 0xfffc,
    TEXT_NUMBER_RUN = FDPS_TEXT_RUN_COUNT - 1
};

size_t fdps_text_font_slots(const fdps_vfs *archive) {
    const fdps_vfs_entry *font = fdps_vfs_find(archive, "FDETXT.FON");
    if (!font || !font->size || font->size % FD_GLYPH16_SIZE) {
        SDL_SetError("Missing or invalid FDETXT.FON");
        return 0;
    }
    return font->size / FD_GLYPH16_SIZE;
}

static bool read_word(SDL_IOStream *file, unsigned *word) {
    uint8_t bytes[2];
    if (SDL_ReadIO(file, bytes, sizeof(bytes)) != sizeof(bytes)) return false;
    *word = (unsigned)bytes[0] | ((unsigned)bytes[1] << 8);
    return true;
}

static bool speaker_control(unsigned word) {
    return word == FDPS_TEXT_SPEAKER_ID || word == FDPS_TEXT_SPEAKER_INDEX;
}

static bool read_fragment(fdps_text_info *info, fdps_text_run *run, SDL_IOStream *file, const char *name,
                          size_t fragment, size_t remaining, size_t glyph_slots) {
    size_t capacity = 0;
    while (remaining) {
        unsigned word;
        if (!read_word(file, &word)) return SDL_SetError("%s fragment %zu is unreadable", name, fragment);
        if (word == FDPS_TEXT_END) return true;
        const size_t token_size = speaker_control(word) ? 2u : 1u;
        unsigned argument = 0;
        if (word <= INT16_MAX) {
            if (word >= glyph_slots) return SDL_SetError("%s fragment %zu glyph %u is out of range", name, fragment, word);
            ++info->glyphs;
        } else {
            if (token_size == 2) {
                if (remaining < token_size || !read_word(file, &argument))
                    return SDL_SetError("%s fragment %zu is missing a speaker argument", name, fragment);
                ++info->arguments;
            } else if (word < TEXT_INSERT_NUMBER || word > FDPS_TEXT_LINE) {
                return SDL_SetError("%s fragment %zu has unknown control 0x%04x", name, fragment, word);
            }
            ++info->controls;
        }
        if (run) {
            if (capacity - run->count < token_size) {
                capacity += SDL_min(remaining, capacity ? capacity : 32u);
                uint16_t *words = SDL_realloc(run->words, capacity * sizeof(*words));
                if (!words) return SDL_OutOfMemory();
                run->words = words;
            }
            run->words[run->count++] = (uint16_t)word;
            if (token_size == 2) run->words[run->count++] = (uint16_t)argument;
        }
        remaining -= token_size;
    }
    return SDL_SetError("%s fragment %zu is unterminated", name, fragment);
}

static bool read_text(fdps_text_info *out, fdps_text_run *run, SDL_IOStream *file, const fdps_vfs_entry *entry,
                      size_t glyph_slots, size_t selected) {
    if (!file || !entry || !glyph_slots) return SDL_SetError("Invalid text inspection input");
    const char *name = entry->name;
    unsigned first;
    if (entry->size < 4 || entry->size % 2u || (uint64_t)entry->offset + entry->size > LONG_MAX ||
        SDL_SeekIO(file, (long)entry->offset, SDL_IO_SEEK_SET) < 0 || !read_word(file, &first) ||
        first < 2 || first > INT16_MAX || first % 2u || first >= entry->size)
        return SDL_SetError("Invalid %s offset table", name);

    fdps_text_info info = {.fragments = first / 2u};
    if (run && selected >= info.fragments)
        return SDL_SetError("%s fragment %zu is out of range", name, selected);
    const long at = (long)entry->offset;
    size_t start = first;
    for (size_t fragment = 0; fragment < info.fragments; ++fragment) {
        size_t end = entry->size;
        if (fragment + 1u < info.fragments) {
            unsigned next;
            if (SDL_SeekIO(file, at + (long)(2u * (fragment + 1u)), SDL_IO_SEEK_SET) < 0 ||
                !read_word(file, &next) || next > INT16_MAX || next % 2u || next >= entry->size)
                return SDL_SetError("Invalid %s offset for fragment %zu", name, fragment + 1u);
            end = next;
        }
        if (end <= start) return SDL_SetError("Invalid %s extent for fragment %zu", name, fragment);
        if (!run || fragment == selected) {
            if (SDL_SeekIO(file, at + (long)start, SDL_IO_SEEK_SET) < 0)
                return SDL_SetError("Cannot seek to %s fragment %zu", name, fragment);
            if (!read_fragment(&info, run, file, name, fragment, (end - start) / 2u, glyph_slots)) return false;
            if (run) return true;
        }
        start = end;
    }
    if (out) *out = info;
    return true;
}

bool fdps_text_inspect(fdps_text_info *out, SDL_IOStream *file, const fdps_vfs_entry *entry, size_t glyph_slots) {
    return read_text(out, NULL, file, entry, glyph_slots, 0);
}

typedef struct {
    fdps_text_dialogue dialogue;
    SDL_IOStream *file;
    const fdps_vfs *archive;
    const fdps_text_values *values;
    size_t glyph_slots;
    unsigned loaded;
} dialogue_reader;

static unsigned insertion_run(unsigned word) {
    return word >= TEXT_INSERT_NUMBER && word <= TEXT_INSERT_FIRST ? TEXT_INSERT_FIRST - word + 1u : 0u;
}

static bool read_number(dialogue_reader *reader, const char *name, size_t fragment) {
    char digits[12];
    const int count = SDL_snprintf(digits, sizeof(digits), "%" PRId32, reader->values->number);
    uint16_t glyphs[11];
    if (count <= 0 || (size_t)count > SDL_arraysize(glyphs))
        return SDL_SetError("%s fragment %zu cannot format its number", name, fragment);
    for (int i = 0; i < count; ++i) {
        const int digit = digits[i] == '-' ? 10 : digits[i] - '0';
        glyphs[i] = (*reader->values->decimal_glyphs)[digit];
        if (glyphs[i] > INT16_MAX || glyphs[i] >= reader->glyph_slots)
            return SDL_SetError("%s fragment %zu number glyph %u is out of range", name, fragment, (unsigned)glyphs[i]);
    }
    uint16_t *words = SDL_malloc((size_t)count * sizeof(*words));
    if (!words) return SDL_OutOfMemory();
    SDL_memcpy(words, glyphs, (size_t)count * sizeof(*words));
    reader->dialogue.runs[TEXT_NUMBER_RUN] = (fdps_text_run){words, (size_t)count};
    reader->loaded |= 1u << TEXT_NUMBER_RUN;
    return true;
}

static bool bind_speaker(const fdps_text_values *values, unsigned word, uint16_t *argument,
                         const char *name, size_t fragment) {
    uint16_t actor = *argument;
    if (word == FDPS_TEXT_SPEAKER_ID) {
        const size_t count = values && values->speakers ? values->speaker_count : 0;
        const fdps_text_speaker_binding *match = NULL;
        for (size_t i = 0; i < count; ++i) {
            const fdps_text_speaker_binding *binding = &values->speakers[i];
            if (binding->id != *argument) continue;
            if (match) return SDL_SetError("%s fragment %zu speaker ID %u has multiple bindings",
                                           name, fragment, (unsigned)*argument);
            match = binding;
        }
        if (!match) return SDL_SetError("%s fragment %zu has no binding for speaker ID %u",
                                        name, fragment, (unsigned)*argument);
        actor = match->actor;
    }
    if (!values || actor >= values->actor_count)
        return SDL_SetError("%s fragment %zu speaker index %u is out of range", name, fragment, (unsigned)actor);
    *argument = actor;
    return true;
}

static bool read_dialogue_run(dialogue_reader *reader, unsigned index, const fdps_vfs_entry *entry,
                              size_t fragment, unsigned active) {
    fdps_text_run *run = &reader->dialogue.runs[index];
    if (!read_text(NULL, run, reader->file, entry, reader->glyph_slots, fragment)) return false;
    active |= 1u << index;
    for (size_t i = 0; i < run->count; ++i) {
        const unsigned word = run->words[i];
        if (speaker_control(word)) {
            ++i;
            if (!bind_speaker(reader->values, word, &run->words[i], entry->name, fragment)) return false;
            continue;
        }
        const unsigned next = insertion_run(word);
        if (!next || (reader->loaded & (1u << next))) continue;
        if (active & (1u << next))
            return SDL_SetError("%s fragment %zu has a circular text insertion", entry->name, fragment);
        const fdps_text_values *values = reader->values;
        if (next == TEXT_NUMBER_RUN) {
            if (!values || !values->decimal_glyphs)
                return SDL_SetError("%s fragment %zu needs a number binding", entry->name, fragment);
            if (!read_number(reader, entry->name, fragment)) return false;
        } else {
            if (!values || !values->common[next - 1u].present)
                return SDL_SetError("%s fragment %zu needs a binding for control 0x%04x",
                                    entry->name, fragment, word);
            const fdps_vfs_entry *common = fdps_vfs_find(reader->archive, "FDETXT00.TXT");
            if (!common) return SDL_SetError("%s fragment %zu needs FDETXT00.TXT", entry->name, fragment);
            if (!read_dialogue_run(reader, next, common, values->common[next - 1u].fragment, active)) return false;
        }
    }
    reader->loaded |= 1u << index;
    return true;
}

void fdps_text_close_dialogue(fdps_text_dialogue *dialogue) {
    if (!dialogue) return;
    for (unsigned i = 0; i < FDPS_TEXT_RUN_COUNT; ++i) SDL_free(dialogue->runs[i].words);
    *dialogue = (fdps_text_dialogue){0};
}

bool fdps_text_load_dialogue(fdps_text_dialogue *out, SDL_IOStream *file, const fdps_vfs *archive,
                            const char *name, size_t fragment, const fdps_text_values *values) {
    if (!out || !file || !archive || !name) return SDL_SetError("Invalid dialogue input");
    const fdps_vfs_entry *entry = fdps_vfs_find(archive, name);
    if (!entry) return SDL_SetError("Missing %s in FIELD.VFS", name);
    const size_t slots = fdps_text_font_slots(archive);
    if (!slots) return false;
    dialogue_reader reader = {.file = file, .archive = archive, .values = values, .glyph_slots = slots};
    if (!read_dialogue_run(&reader, 0, entry, fragment, 0)) {
        fdps_text_close_dialogue(&reader.dialogue);
        return false;
    }
    *out = reader.dialogue;
    return true;
}

bool fdps_text_load_fragment(fdps_text_run *out, SDL_IOStream *file, const fdps_vfs *archive,
                             const char *name, size_t fragment) {
    const fdps_vfs_entry *entry = fdps_vfs_find(archive, name);
    if (!entry) return SDL_SetError("Missing %s in FIELD.VFS", name);
    fdps_text_run next = {0};
    if (!read_text(NULL, &next, file, entry, fdps_text_font_slots(archive), fragment)) {
        SDL_free(next.words);
        return false;
    }
    *out = next;
    return true;
}

fdps_text_token fdps_text_dialogue_next(const fdps_text_dialogue *dialogue, fdps_text_cursor *cursor) {
    /* 同一插入项只加载一次。各页的光标保存当前项及其返回位置。 */
    while (true) {
        const fdps_text_run *run = &dialogue->runs[cursor->frames[cursor->depth].run];
        size_t *next_word = &cursor->frames[cursor->depth].next;
        if (*next_word == run->count) {
            if (!cursor->depth) return (fdps_text_token){FDPS_TEXT_END, FDPS_TEXT_NO_SPEAKER};
            --cursor->depth;
            continue;
        }
        const uint16_t word = run->words[(*next_word)++];
        if (speaker_control(word)) {
            cursor->speaker = run->words[(*next_word)++];
            cursor->has_speaker = true;
            continue;
        }
        const unsigned next_run = insertion_run(word);
        if (!next_run) return (fdps_text_token){word, cursor->has_speaker ? cursor->speaker : FDPS_TEXT_NO_SPEAKER};
        ++cursor->depth;
        cursor->frames[cursor->depth].run = next_run;
        cursor->frames[cursor->depth].next = 0;
    }
}
