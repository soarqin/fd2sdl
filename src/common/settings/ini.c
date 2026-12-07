#include "ini.h"

#include <SDL3/SDL.h>
#include <string.h>

static char *trim(char *text) {
    text += strspn(text, " \t\r\n");
    size_t end = strlen(text);
    while (end && strchr(" \t\r\n", text[end - 1])) --end;
    text[end] = 0;
    return text;
}

size_t fd_ini_begin(fd_ini_reader *reader, const char *source, char *scratch) {
    size_t bom = strncmp(source, "\xef\xbb\xbf", 3) == 0 ? 3u : 0u;
    *reader = (fd_ini_reader){.source = source, .next = source + bom, .scratch = scratch};
    return bom;
}

bool fd_ini_next(fd_ini_reader *reader, fd_ini_line *line) {
    const char *raw = reader->next;
    if (!*raw) return false;
    size_t length = strcspn(raw, "\n");
    *line = (fd_ini_line){.raw = raw, .size = length + (raw[length] == '\n')};
    reader->next += line->size;
    char *copy = reader->scratch + (raw - reader->source);
    copy[length] = 0;
    char *key = trim(copy);
    if (*key == '[') {
        line->header = true;
        size_t end = strlen(key);
        reader->section[0] = 0;
        if (end > 2 && key[end - 1] == ']') {
            key[end - 1] = 0;
            SDL_strlcpy(reader->section, trim(key + 1), sizeof(reader->section));
        }
    } else if (*key && *key != '#') {
        char *equal = strchr(key, '=');
        if (equal) {
            *equal = 0;
            line->key = trim(key);
            line->value = trim(equal + 1);
        }
    }
    return true;
}
