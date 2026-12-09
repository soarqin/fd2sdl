#ifndef FDPS_TEXT_H
#define FDPS_TEXT_H

#include "common/fs/asset_io.h"
#include "vfs.h"
#include <stdbool.h>

typedef struct {
    size_t fragments, glyphs, controls, arguments;
} fdps_text_info;

enum { FDPS_TEXT_PAGE = 0xfffd, FDPS_TEXT_LINE = 0xfffe, FDPS_TEXT_END = 0xffff };
enum { FDPS_TEXT_SPEAKER_ID = 0xffef, FDPS_TEXT_SPEAKER_INDEX = 0xffee };
enum { FDPS_TEXT_COMMON_COUNT = 2, FDPS_TEXT_RUN_COUNT = 1 + FDPS_TEXT_COMMON_COUNT + 1 };
enum { FDPS_TEXT_NO_SPEAKER = UINT16_MAX };

typedef struct {
    uint16_t id, actor;
} fdps_text_speaker_binding;

typedef struct {
    uint16_t word, speaker;
} fdps_text_token;

typedef struct {
    struct {
        size_t fragment;
        bool present;
    } common[FDPS_TEXT_COMMON_COUNT];
    /* 0 至 9 与负号的字模编号。NULL 表示未绑定数值。 */
    const uint16_t (*decimal_glyphs)[11];
    int32_t number;
    /* 标识映射到活动快照中的单位索引。索引从 0 起算。 */
    const fdps_text_speaker_binding *speakers;
    size_t speaker_count;
    uint16_t actor_count;
} fdps_text_values;

typedef struct {
    uint16_t *words;
    size_t count;
} fdps_text_run;

typedef struct {
    fdps_text_run runs[FDPS_TEXT_RUN_COUNT];
} fdps_text_dialogue;

typedef struct {
    struct {
        size_t next;
        unsigned run;
    } frames[FDPS_TEXT_RUN_COUNT];
    unsigned depth;
    uint16_t speaker;
    bool has_speaker;
} fdps_text_cursor;

/* 由归档内 FDETXT.FON 的长度计算字模槽数，缺失或截断时返回 0。 */
size_t fdps_text_font_slots(const fdps_vfs *archive);

/* 只读取指定文本条目。失败保留 out，并通过 SDL_GetError 报告位置。 */
bool fdps_text_inspect(fdps_text_info *out, SDL_IOStream *file, const fdps_vfs_entry *entry, size_t glyph_slots);
/* 读取未绑定的单个片段，保留每条说话人指令。调用方用 SDL_free 释放 words。 */
bool fdps_text_load_fragment(fdps_text_run *out, SDL_IOStream *file, const fdps_vfs *archive,
                             const char *name, size_t fragment);

/* 预检所选片段及其插入项，成功时交接所有权，失败保留 out。values 仅在加载期间借用。 */
bool fdps_text_load_dialogue(fdps_text_dialogue *out, SDL_IOStream *file, const fdps_vfs *archive,
                            const char *name, size_t fragment, const fdps_text_values *values);
void fdps_text_close_dialogue(fdps_text_dialogue *dialogue);

/* 以零值光标开读，返回字模编号、换行、分页或结束，以及当前说话单位。 */
fdps_text_token fdps_text_dialogue_next(const fdps_text_dialogue *dialogue, fdps_text_cursor *cursor);

#endif
