#ifndef FDPS_FIELD_RNG_H
#define FDPS_FIELD_RNG_H

#include <stdint.h>

/* FDPS.EXE 的 Watcom rand @0x42cf8，初值由 initrandnext @0x42cf2 指向的字提供。 */
static inline unsigned fdps_field_random(uint32_t *state) {
    *state = *state * UINT32_C(1103515245) + UINT32_C(12345);
    return (*state >> 16) & 0x7fffu;
}

/* 对同一线性同余递推求幂，按游戏时钟补齐经过的调用。 */
static inline void fdps_field_random_advance(uint32_t *state, uint64_t ticks) {
    uint32_t factor = UINT32_C(1103515245), increment = UINT32_C(12345);
    while (ticks) {
        if (ticks & 1u) *state = *state * factor + increment;
        increment *= factor + 1u;
        factor *= factor;
        ticks >>= 1;
    }
}

#endif
