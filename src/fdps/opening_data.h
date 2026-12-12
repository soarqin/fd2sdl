/* sub_20E90 @0x20e90 的首战状态与 sub_21650 @0x21650 的关卡奖励。 */
#ifndef FDPS_OPENING_DATA_H
#define FDPS_OPENING_DATA_H

#include "opening.h"

typedef struct { uint8_t stage, actor, poison_turns; uint16_t hp; } fdps_opening_condition;
typedef struct {
    uint8_t map, template_index, character, level, byte_1f, class_id, movement;
    int16_t attack, defense, accuracy;
    uint16_t hp, mp;
} fdps_scene_actor_stats;
#include "fdps_opening.inc"

enum { BONUS_ACTOR, BONUS_REPETITIONS, BONUS_EXPERIENCE };

#endif
