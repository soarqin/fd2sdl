/* 存档字节原语。依据 FD2.EXE 的 save_xor_crypt @0x4df28 与
 * save_checksum_sum @0x4df09（原登记同名）。容器决定校验和的覆盖范围。 */

#include "save_crypto.h"

void fd_save_xor_crypt(uint8_t *data, size_t size) {
    if (!data) return;
    uint16_t state = 0x00a5;
    for (size_t i = 0; i < size; i++) {
        state = (uint16_t)(state + 0x9014u);
        state = (uint16_t)((state << 3) | (state >> 13));
        data[i] ^= (uint8_t)state;
    }
}

uint32_t fd_save_checksum_sum(const uint8_t *payload, size_t payload_size) {
    if (!payload) return 0;
    uint32_t sum = 0;
    for (size_t i = 0; i < payload_size; i++)
        sum += payload[i];
    return sum;
}
