/* 原版 field_rng_next @0x4ebe3（原 FUN_00073df7）和
 * field_growth_stat_present_apply @0x1e529（原 sub_1E529）的 SDL 侧读数。
 * 只输出生产函数结果，比较端直接执行当前 FD2.EXE 中的调用块。 */
#include <stdint.h>
#include <stdio.h>

#include "field_rng.h"
#include "field_unit_base.h"
#include "settings.h"

typedef struct {
    fd2_field_rng rng;
    unsigned calls;
} probe_stream;

static uint32_t draw(void *userdata) {
    probe_stream *stream = userdata;
    ++stream->calls;
    return fd2_field_rng_next(&stream->rng);
}

int main(void) {
    const uint16_t extra[] = {0x5885, 0x6feb, 0x6fec, 0x7a18};
    for (unsigned seed = 0; seed < 65536u; ++seed) {
        fd2_field_rng rng;
        fd2_field_rng_seed(&rng, (uint16_t)seed);
        uint32_t value = fd2_field_rng_next(&rng);
        if (value != rng.state) return 1;
        printf("%u\n", (unsigned)value);
    }
    for (unsigned i = 0; i < 16u + sizeof(extra) / sizeof(extra[0]); ++i) {
        const unsigned seed = i < 16u ? i * 0x1111u : extra[i - 16u];
        for (unsigned id = 0; id < 68u; ++id) {
            const uint8_t *growth = fd2_field_unit_growth_record_get((uint8_t)id);
            if (!growth) return 1;
            probe_stream stream = {0};
            fd2_field_rng_seed(&stream.rng, (uint16_t)seed);
            printf("%u %u", seed, id);
            for (unsigned stat = 0; stat < 5u; ++stat) {
                const uint8_t *pair = growth + 2u * stat;
                uint8_t delta = fd2_field_growth_delta(pair, FD2_GROWTH_RANDOM, draw, &stream);
                printf(" %u %u %u %u %u", (unsigned)pair[0], (unsigned)pair[1], (unsigned)delta,
                       stream.calls, (unsigned)stream.rng.state);
            }
            putchar('\n');
        }
    }
    return fflush(stdout) || ferror(stdout);
}
