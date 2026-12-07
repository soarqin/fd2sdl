#ifndef FD_SAVE_CRYPTO_H
#define FD_SAVE_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

void fd_save_xor_crypt(uint8_t *data, size_t size);
uint32_t fd_save_checksum_sum(const uint8_t *payload, size_t payload_size);

#endif
