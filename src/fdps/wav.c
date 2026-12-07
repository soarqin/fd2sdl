/* RIFF WAVE 样本域依据 docs/fdps/cd-and-audio.md 的只读样本核验。 */
#include "wav.h"

#include <string.h>

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)read_le16(p) | ((uint32_t)read_le16(p + 2) << 16);
}

fdps_wav_result fdps_wav_open_mem(fdps_wav *wav, const uint8_t *data, size_t size) {
    if (!wav || !data || size < 12 || memcmp(data, "RIFF", 4) ||
        memcmp(data + 8, "WAVE", 4) || read_le32(data + 4) != size - 8)
        return FDPS_WAV_MALFORMED;

    const uint8_t *format = NULL;
    fdps_wav candidate = {0};
    size_t offset = 12;
    while (offset < size) {
        if (size - offset < 8) return FDPS_WAV_MALFORMED;
        const uint8_t *header = data + offset;
        uint32_t length = read_le32(header + 4);
        offset += 8;
        if (length > size - offset) return FDPS_WAV_MALFORMED;
        if (!memcmp(header, "fmt ", 4)) {
            if (format || length < 16) return FDPS_WAV_MALFORMED;
            format = data + offset;
        } else if (!memcmp(header, "data", 4)) {
            if (candidate.samples || !length) return FDPS_WAV_MALFORMED;
            candidate.samples = data + offset;
            candidate.sample_count = length;
        }
        offset += length;
        /* .AUD 样本的奇数长度末尾 data 到 EOF，没有对齐字节。 */
        if (length & 1u) {
            if (offset < size) offset++;
            else if (memcmp(header, "data", 4)) return FDPS_WAV_MALFORMED;
        }
    }
    if (!format || !candidate.samples) return FDPS_WAV_MALFORMED;

    candidate.sample_rate = read_le32(format + 4);
    if (read_le16(format) != 1 || read_le16(format + 2) != 1 ||
        read_le16(format + 14) != 8 ||
        (candidate.sample_rate != 11025 && candidate.sample_rate != 22050))
        return FDPS_WAV_UNSUPPORTED;
    if (read_le16(format + 12) != 1 || read_le32(format + 8) != candidate.sample_rate)
        return FDPS_WAV_MALFORMED;
    *wav = candidate;
    return FDPS_WAV_OK;
}
