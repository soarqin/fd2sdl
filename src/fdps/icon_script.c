/* 指令边界依据 FDPS.EXE sub_21650（LE VA 0x21650）。
 * 变长项依次由 sub_21F60、sub_22100、sub_221E0、sub_224F0 推进。 */
#include "icon_script.h"

#include <SDL3/SDL.h>

typedef struct {
    uint8_t header, element;
} command_span;

static const command_span spans[] = {
    [FDPS_ICON_WALK] = {4, 2}, [FDPS_ICON_FACE] = {3, 2}, [FDPS_ICON_DIALOGUE] = {2, 0},
    [FDPS_ICON_SPAWN] = {3, 0}, [FDPS_ICON_PAN] = {3, 0}, [FDPS_ICON_ANIMATION] = {2, 0},
    [FDPS_ICON_MUSIC] = {2, 0}, [FDPS_ICON_SOUND] = {2, 0}, [FDPS_ICON_BLINK] = {2, 1},
    [FDPS_ICON_PLACE] = {5, 0}, [FDPS_ICON_HIDE] = {2, 0}, [FDPS_ICON_SHOW] = {2, 0},
    [FDPS_ICON_CAMERA] = {3, 0}, [FDPS_ICON_FADE_OUT] = {2, 0}, [FDPS_ICON_FADE_IN] = {2, 0},
    [FDPS_ICON_SHAKE] = {3, 2}, [FDPS_ICON_MAP] = {2, 0}, [FDPS_ICON_UNIT_STATUS] = {4, 0}, [FDPS_ICON_TERRAIN_STATE] = {3, 0},
    [FDPS_ICON_TILE] = {5, 0}, [FDPS_ICON_RGB] = {4, 0}, [FDPS_ICON_BONUS_EXPERIENCE] = {1, 0},
    [FDPS_ICON_AI_ACTION] = {3, 0}, [FDPS_ICON_ROOM_CHOICE] = {1, 0},
};

bool fdps_icon_decode(const uint8_t *data, size_t size, size_t offset, const char *name,
                      fdps_icon_command *command) {
    if (offset >= size) return SDL_SetError("%s is missing its script terminator", name);
    const uint8_t *bytes = data + offset;
    unsigned opcode = bytes[0];
    if (opcode == FDPS_ICON_END) {
        *command = (fdps_icon_command){.bytes = bytes, .size = 1, .opcode = FDPS_ICON_END};
        return true;
    }
    if (opcode >= SDL_arraysize(spans) || !spans[opcode].header)
        return SDL_SetError("%s offset 0x%zx has unknown command 0x%02x", name, offset, opcode);
    command_span span = spans[opcode];
    size_t remaining = size - offset, length = span.header;
    if (length <= remaining && span.element) length += (size_t)span.element * bytes[length - 1];
    if (length > remaining) return SDL_SetError("%s offset 0x%zx has truncated command 0x%02x", name, offset, opcode);
    *command = (fdps_icon_command){.bytes = bytes, .size = length, .opcode = (fdps_icon_opcode)opcode};
    return true;
}
