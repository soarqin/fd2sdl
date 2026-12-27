/* sub_1DD30 @0x1dd30 的升级取数与战斗共用同一时钟。只为回放目标编译此入口。 */
#include "fdps/field_rng.h"

unsigned fdps_replay_random(uint32_t *state);
#define fdps_field_random(state) fdps_replay_random(state)
#include "fdps/resume.c"
