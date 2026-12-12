#ifndef FDPS_ICON_SCRIPT_H
#define FDPS_ICON_SCRIPT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    FDPS_ICON_END = 0, FDPS_ICON_WALK, FDPS_ICON_FACE, FDPS_ICON_DIALOGUE, FDPS_ICON_SPAWN,
    FDPS_ICON_PAN, FDPS_ICON_ANIMATION, FDPS_ICON_MUSIC, FDPS_ICON_SOUND, FDPS_ICON_BLINK,
    FDPS_ICON_PLACE, FDPS_ICON_HIDE, FDPS_ICON_SHOW, FDPS_ICON_CAMERA, FDPS_ICON_FADE_OUT,
    FDPS_ICON_FADE_IN, FDPS_ICON_SHAKE, FDPS_ICON_MAP, FDPS_ICON_UNIT_STATUS,
    FDPS_ICON_TERRAIN_STATE = 0x13, FDPS_ICON_TILE, FDPS_ICON_RGB, FDPS_ICON_BONUS_EXPERIENCE = 0x61,
    FDPS_ICON_AI_ACTION = 0x62, FDPS_ICON_ROOM_CHOICE
} fdps_icon_opcode;

typedef struct {
    const uint8_t *bytes;
    size_t size;
    fdps_icon_opcode opcode;
} fdps_icon_command;

/* 命令借用脚本字节。包含终止字，允许终止字之后另有数据。 */
bool fdps_icon_decode(const uint8_t *data, size_t size, size_t offset, const char *name,
                      fdps_icon_command *command);

#endif
