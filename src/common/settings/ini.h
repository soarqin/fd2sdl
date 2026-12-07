#ifndef FD_INI_H
#define FD_INI_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    const char *source;
    const char *next;
    char *scratch;
    char section[64];
} fd_ini_reader;

typedef struct {
    const char *raw;
    size_t size;
    const char *key;
    char *value;
    bool header;
} fd_ini_line;

/* scratch 是 source 的可写副本。返回被跳过的 UTF-8 BOM 长度。 */
size_t fd_ini_begin(fd_ini_reader *reader, const char *source, char *scratch);
bool fd_ini_next(fd_ini_reader *reader, fd_ini_line *line);

#endif
