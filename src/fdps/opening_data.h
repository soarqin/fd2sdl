/* sub_20E90 @0x20e90 的首战状态与 sub_21650 @0x21650 的关卡奖励。 */
#ifndef FDPS_OPENING_DATA_H
#define FDPS_OPENING_DATA_H

#include <stdint.h>

typedef struct { uint8_t stage; const char *script; } fdps_victory_script;
typedef struct { uint8_t stage, actor, poison_turns; uint16_t hp; } fdps_opening_condition;
#include "fdps_opening.inc"

enum { BONUS_ACTOR, BONUS_REPETITIONS, BONUS_EXPERIENCE };

#endif
