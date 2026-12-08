#ifndef FDPS_LE_IO_H
#define FDPS_LE_IO_H

#include <stdint.h>

static inline uint16_t fdps_read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t fdps_read_le32(const uint8_t *p) {
    return (uint32_t)fdps_read_le16(p) | ((uint32_t)fdps_read_le16(p + 2) << 16);
}

static inline int16_t fdps_read_le_i16(const uint8_t *p) {
    const int32_t raw = fdps_read_le16(p);
    return (int16_t)(raw <= INT16_MAX ? raw : raw - 0x10000);
}

static inline void fdps_write_le16(uint8_t out[2], uint16_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

#endif
