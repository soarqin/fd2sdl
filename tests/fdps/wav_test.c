#include "common/fs/asset_io.h"
#include "fdps/wav.h"
#include "common/audio/audio.h"
#include "common/fs/host_files.h"
#include <SDL3/SDL_main.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "fdps_wav:%d: %s\n", __LINE__, #expr); return 1; \
} } while (0)

static const uint8_t sample[] = {
    'R', 'I', 'F', 'F', 50, 0, 0, 0, 'W', 'A', 'V', 'E',
    'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
    0x11, 0x2b, 0, 0, 0x11, 0x2b, 0, 0, 1, 0, 8, 0,
    'J', 'U', 'N', 'K', 1, 0, 0, 0, 0x88, 0,
    'd', 'a', 't', 'a', 4, 0, 0, 0, 0, 127, 128, 255,
};

static int test_synthetic(void) {
    uint8_t bytes[sizeof(sample)];
    memcpy(bytes, sample, sizeof(bytes));
    fdps_wav wav = {0};
    CHECK(fdps_wav_open_mem(&wav, bytes, sizeof(bytes)) == FDPS_WAV_OK);
    CHECK(wav.samples == bytes + 54 && wav.sample_count == 4 && wav.sample_rate == 11025);
    CHECK(memcmp(wav.samples, sample + 54, 4) == 0);

    memcpy(bytes + 36, sample + 46, 12);
    memcpy(bytes + 48, sample + 36, 10);
    CHECK(fdps_wav_open_mem(&wav, bytes, sizeof(bytes)) == FDPS_WAV_OK);
    CHECK(wav.samples == bytes + 44 && wav.sample_count == 4);
    memcpy(bytes, sample, sizeof(bytes));
    bytes[24] = bytes[28] = 0x22;
    bytes[25] = bytes[29] = 0x56;
    bytes[4]--;
    bytes[50]--;
    CHECK(fdps_wav_open_mem(&wav, bytes, sizeof(bytes) - 1u) == FDPS_WAV_OK);
    CHECK(wav.sample_rate == 22050 && wav.sample_count == 3);
    bytes[4]++;
    CHECK(fdps_wav_open_mem(&wav, bytes, sizeof(bytes)) == FDPS_WAV_OK);
    CHECK(wav.sample_count == 3); /* 有对齐字节的奇数长度也受支持。 */

    for (size_t length = 0; length < sizeof(sample); length++)
        CHECK(fdps_wav_open_mem(&wav, sample, length) == FDPS_WAV_MALFORMED);
    CHECK(fdps_wav_open_mem(&wav, NULL, 0) == FDPS_WAV_MALFORMED);
    memcpy(bytes + 36, "data", 4);
    CHECK(fdps_wav_open_mem(&wav, bytes, sizeof(bytes)) == FDPS_WAV_MALFORMED);
    memcpy(bytes + 36, "JUNK", 4);
    bytes[50] = 255;
    CHECK(fdps_wav_open_mem(&wav, bytes, sizeof(bytes)) == FDPS_WAV_MALFORMED);
    bytes[50] = 3;
    bytes[28]++;
    CHECK(fdps_wav_open_mem(&wav, bytes, sizeof(bytes)) == FDPS_WAV_MALFORMED);
    bytes[28]--;
    bytes[22] = 2;
    CHECK(fdps_wav_open_mem(&wav, bytes, sizeof(bytes)) == FDPS_WAV_UNSUPPORTED);
    bytes[22] = 1;
    bytes[34] = 16;
    CHECK(fdps_wav_open_mem(&wav, bytes, sizeof(bytes)) == FDPS_WAV_UNSUPPORTED);
    bytes[34] = 8;
    bytes[20] = 3;
    CHECK(fdps_wav_open_mem(&wav, bytes, sizeof(bytes)) == FDPS_WAV_UNSUPPORTED);
    bytes[20] = 1;
    bytes[24]++;
    CHECK(fdps_wav_open_mem(&wav, bytes, sizeof(bytes)) == FDPS_WAV_UNSUPPORTED);
    CHECK(wav.samples == bytes + 54 && wav.sample_count == 3 && wav.sample_rate == 22050);
    return 0;
}

static int write_pcm(fd2_audio *audio, uint64_t remaining) {
#ifdef _WIN32
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) return 0;
#endif
    float stereo[1024];
    while (remaining) {
        size_t frames = remaining < 512 ? (size_t)remaining : 512u;
        if (fd2_audio_render_offline(audio, stereo, frames) != frames ||
            fwrite(stereo, sizeof(float), 2u * frames, stdout) != 2u * frames) return 0;
        remaining -= frames;
    }
    return 1;
}

/* 可选的本机探测只通过标准输入读取样本，不创建资源文件。 */
static int probe(size_t size, int pcm) {
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) == -1) return 1;
#endif
    uint8_t *bytes = malloc(size);
    if (!bytes) return 1;
    fdps_wav wav;
    int ok = fread(bytes, 1, size, stdin) == size &&
        fdps_wav_open_mem(&wav, bytes, size) == FDPS_WAV_OK;
    if (ok && pcm) {
        const fd_audio_config config = {.sample_rate = 48000};
        fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
        uint64_t frames = ((uint64_t)wav.sample_count * config.sample_rate + wav.sample_rate - 1u) / wav.sample_rate;
        ok = audio && fdps_wav_play_sfx(audio, bytes, size, 1.0f, NULL) == 0 && write_pcm(audio, frames + 1u);
        fd2_audio_destroy(audio);
    } else if (ok) {
        printf("%lu Hz, %zu samples\n", (unsigned long)wav.sample_rate, wav.sample_count);
    }
    free(bytes);
    return !ok;
}

static int probe_saf(size_t size, size_t frame_index, unsigned long frames) {
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) == -1) return 1;
#endif
    uint8_t *bytes = malloc(size);
    fdps_saf saf = {0};
    bool opened = bytes && fread(bytes, 1, size, stdin) == size && fdps_saf_open(&saf, bytes, size) == 0;
    const fd_audio_config config = {.sample_rate = 48000};
    fd2_audio *audio = opened ? fd_audio_create_with_output(&config, NULL) : NULL;
    fdps_saf_audio sequence = {0};
    int result = fdps_saf_audio_enter(&sequence, audio, &saf, frame_index, 1.0f);
    bool ok = (result == 0 || result == FDPS_SAF_SFX_NO_SAMPLE) &&
              fdps_saf_audio_enter(&sequence, audio, &saf, frame_index, 1.0f) == FDPS_SAF_SFX_SAME_FRAME &&
              write_pcm(audio, frames);
    if (fdps_saf_audio_close(&sequence) != 0) ok = false;
    fd2_audio_destroy(audio);
    free(bytes);
    return !ok;
}

static int probe_vfs(const char *path, int component_count, char **components, unsigned long frames) {
    const fd_audio_config config = {.sample_rate = 48000};
    fdps_vfs index = {0};
    fd2_audio *audio = NULL;
    SDL_IOStream *file = fd_open_asset(path);
    int ok = 0;
    if (!file || fdps_vfs_open(&index, file) != 0) goto done;
    for (int i = 0; i < component_count - 1; ++i) {
        fdps_vfs nested = {0};
        if (fdps_vfs_open_nested(&nested, file, fdps_vfs_find(&index, components[i])) != 0) goto done;
        fdps_vfs_close(&index);
        index = nested;
    }
    audio = fd_audio_create_with_output(&config, NULL);
    Sint64 position = SDL_TellIO(file);
    const fdps_vfs_entry *entry = fdps_vfs_find(&index, components[component_count - 1]);
    if (!audio || position < 0 || fdps_wav_play_vfs_sfx(audio, file, entry, 1.0f, NULL) != 0 ||
        SDL_TellIO(file) != position) goto done;
    int close_result = SDL_CloseIO(file) ? 0 : -1;
    file = NULL;
    fdps_vfs_close(&index);
    if (close_result == 0) ok = write_pcm(audio, frames);
done:
    fdps_vfs_close(&index);
    if (file) SDL_CloseIO(file);
    fd2_audio_destroy(audio);
    if (!ok) fprintf(stderr, "Cannot mix %s from %s\n", components[component_count - 1], path);
    return !ok;
}

static int probe_media(char *const paths[], int number, bool in_base, const char *name,
                       unsigned long frames) {
    fdps_disc disc = {0};
    const fd_audio_config config = {.sample_rate = 48000};
    fd2_audio *audio = NULL;
    bool submitted = false;
    if (fdps_disc_init(&disc, paths[0], paths[1], paths[2]) == 0 &&
        (!number || fdps_disc_mount(&disc, number, NULL, NULL) == FDPS_DISC_OK)) {
        audio = fd_audio_create_with_output(&config, NULL);
        Sint64 position = disc.pack ? SDL_TellIO(disc.pack) : 0;
        submitted = audio && position >= 0 &&
                    fdps_wav_play_misc_sfx(audio, &disc, number, in_base, name, 1.0f, NULL) == 0 &&
                    (!disc.pack || SDL_TellIO(disc.pack) == position);
    }
    fdps_disc_close(&disc);
    bool ok = submitted && write_pcm(audio, frames);
    fd2_audio_destroy(audio);
    if (!ok) fprintf(stderr, "Cannot mix %s from media %d\n", name, number);
    return !ok;
}

static unsigned long pcm_frame_count(const char *count) {
    char *end;
    if (*count < '0' || *count > '9') return 0;
    unsigned long frames = strtoul(count, &end, 10);
    return !*end && frames <= 80u * 1024u * 1024u ? frames : 0;
}

static int test_playback(void) {
    const fd_audio_config config = {.sample_rate = 48000};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    CHECK(audio);
    CHECK(fd2_audio_set_bus_gain(audio, FD2_AUDIO_BUS_SFX, 0.5f) == 0);
    CHECK(fd2_audio_set_master_gain(audio, 0.5f) == 0);
    float stereo[48];
    for (unsigned rate = 11025; rate <= 22050; rate *= 2) {
        uint8_t bytes[sizeof(sample)];
        memcpy(bytes, sample, sizeof(bytes));
        bytes[24] = bytes[28] = (uint8_t)rate;
        bytes[25] = bytes[29] = (uint8_t)(rate >> 8);
        CHECK(fdps_wav_play_sfx(audio, bytes, sizeof(bytes), 0.5f, NULL) == 0);
        memset(bytes, 128, sizeof(bytes)); /* 混音器已持有原样本副本。 */
        CHECK(fdps_wav_play_sfx(audio, bytes, sizeof(bytes), 1.0f, NULL) == -1);
        CHECK(fdps_wav_play_sfx(audio, sample, sizeof(sample), -1.0f, NULL) == -1);
        CHECK(fd2_audio_render_offline(audio, stereo, 5) == 5);
        CHECK(fd2_audio_render_offline(audio, stereo + 10, 19) == 19);
        for (unsigned frame = 0; frame < 24; frame++) {
            double position = (double)frame * rate / 48000;
            size_t index = (size_t)position;
            double expected = 0;
            if (index < 4) {
                int start = sample[54 + index] - 128;
                int end = index < 3 ? sample[55 + index] - 128 : start;
                expected = (start + (end - start) * (position - index)) / 1024;
            }
            CHECK(fabs(stereo[2u * frame] - expected) < 1e-6);
            CHECK(stereo[2u * frame] == stereo[2u * frame + 1u]);
        }
    }
    CHECK(fdps_wav_play_sfx(audio, sample, sizeof(sample), 1.0f, NULL) == 0);
    CHECK(fd2_audio_render_offline(audio, stereo, 1) == 1 && stereo[0] == -0.25f);
    CHECK(fd2_audio_stop_bus(audio, FD2_AUDIO_BUS_SFX) == 0);
    CHECK(fd2_audio_render_offline(audio, stereo, 24) == 24);
    for (size_t i = 0; i < 48; i++) CHECK(stereo[i] == 0.0f);
    fd2_audio_destroy(audio);
    return 0;
}

static size_t render_music(void *userdata, float *stereo, size_t frames) {
    (void)userdata;
    for (size_t i = 0; i < 2u * frames; ++i) stereo[i] = 0.125f;
    return frames;
}

static int test_raw_pcm(void) {
    const fd_audio_config config = {.sample_rate = 48000};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    CHECK(audio);
    uint8_t samples[] = {160, 192};
    uint64_t voice_id = 0;
    CHECK(fdps_pcm8_play_sfx(audio, NULL, 2, 24000, 0.5f, &voice_id) == -1);
    CHECK(fdps_pcm8_play_sfx(audio, samples, 0, 24000, 0.5f, &voice_id) == -1);
    CHECK(fdps_pcm8_play_sfx(audio, samples, 2, 0, 0.5f, &voice_id) == -1);
    CHECK(!voice_id && fdps_pcm8_play_sfx(audio, samples, 2, 24000, 0.5f, &voice_id) == 0 && voice_id);
    memset(samples, 128, sizeof(samples));
    static const float expected[] = {0.125f, 0.1875f, 0.25f, 0.25f, 0.0f};
    float stereo[10];
    CHECK(fd2_audio_render_offline(audio, stereo, 5) == 5);
    for (size_t i = 0; i < 5; i++) {
        CHECK(stereo[2 * i] == expected[i] && stereo[2 * i + 1] == expected[i]);
    }
    CHECK(fd2_audio_stop_sfx(audio, voice_id) == 0);
    fd2_audio_destroy(audio);
    return 0;
}

enum { SAMPLE_0 = 116, SAMPLE_1 = 126 };
static const uint8_t saf_with_audio[] = {
    'S', 'A', 'F', 6, 0, 52, 0, 1, 0, 1, 0, 0,
    4, 0, 52, 0, 0, 0, 56, 0, 0, 0,
    0, 0, 108, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 108, 0, 0, 0, 0, 0, 0, 0,
    2, 0, 108, 0, 0, 0, 28, 0, 0, 0,
    68, 0, 0, 0, 78, 0, 0, 0, 88, 0, 0, 0, 98, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    SAMPLE_0, 0, 0, 0, SAMPLE_1, 0, 0, 0,
    1, 8, 0x22, 0x56, 2, 0, 0, 0, 160, 192,
    1, 8, 0x11, 0x2b, 2, 0, 0, 0, 96, 64,
};

static int test_saf_frame_audio(void) {
    uint8_t source[sizeof(saf_with_audio)];
    memcpy(source, saf_with_audio, sizeof(source));
    uint8_t stereo_source[sizeof(source)];
    memcpy(stereo_source, source, sizeof(source));
    stereo_source[SAMPLE_1] = 2;
    fdps_saf saf, alternate;
    CHECK(fdps_saf_open(&saf, source, sizeof(source)) == 0);
    CHECK(fdps_saf_open(&alternate, stereo_source, sizeof(stereo_source)) == 0);

    const fd_audio_config config = {.sample_rate = 44100};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    CHECK(audio);
    uint64_t unused = UINT64_C(0xcafe);
    CHECK(fdps_saf_play_frame_sfx(audio, &saf, 4, 1.0f, &unused) == -1);
    CHECK(fdps_saf_play_frame_sfx(audio, &alternate, 0, 1.0f, &unused) == -1);
    CHECK(fdps_saf_play_frame_sfx(audio, &saf, 0, -1.0f, &unused) == -1);
    CHECK(fdps_saf_play_frame_sfx(audio, &saf, 1, 1.0f, &unused) == FDPS_SAF_SFX_NO_SAMPLE);
    CHECK(unused == UINT64_C(0xcafe));

    uint64_t slow_voice = 0, fast_voice = 0;
    CHECK(fdps_saf_play_frame_sfx(audio, &saf, 0, 0.25f, &slow_voice) == 0 && slow_voice);
    CHECK(fdps_saf_play_frame_sfx(audio, &saf, 2, 0.5f, &fast_voice) == 0 && fast_voice);
    CHECK(slow_voice != fast_voice);
    const uint8_t silence[] = {128, 128};
    for (unsigned i = 0; i < 6; ++i)
        CHECK(fdps_pcm8_play_sfx(audio, silence, sizeof(silence), 11025, 1.0f, NULL) == 0);
    CHECK(fdps_saf_play_frame_sfx(audio, &saf, 0, 1.0f, &unused) == 1);
    CHECK(unused == UINT64_C(0xcafe));

    memset(source, 0, sizeof(source)); /* 已提交的音源拥有样本副本。 */
    float rendered[16];
    CHECK(fd2_audio_render_offline(audio, rendered, 1) == 1);
    CHECK(rendered[0] == 0.0625f && rendered[1] == rendered[0]);
    CHECK(fd2_audio_stop_sfx(audio, slow_voice) == 1);
    CHECK(fd2_audio_render_offline(audio, rendered, 8) == 8);
    const float expected[] = {0.1875f, 0.25f, 0.25f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    for (unsigned i = 0; i < 8; ++i)
        CHECK(rendered[2 * i] == expected[i] && rendered[2 * i + 1] == expected[i]);
    CHECK(fd2_audio_stop_sfx(audio, fast_voice) == 0);
    fd2_audio_destroy(audio);
    puts("fdps_wav: SAF frame-selected PCM, silent frames, shared voices and stop passed");
    return 0;
}

static bool render_sample(fd2_audio *audio, float value) {
    float output[2];
    return fd2_audio_render_offline(audio, output, 1) == 1 && output[0] == value && output[1] == value;
}

static int test_saf_audio_sequence(void) {
    fdps_saf saf;
    CHECK(fdps_saf_open(&saf, saf_with_audio, sizeof(saf_with_audio)) == 0);
    const fd_audio_config config = {.sample_rate = 44100};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    CHECK(audio);
    CHECK(fd2_audio_play_music_source(audio, (fd2_audio_source){.render = render_music}, 1.0f) == 0);
    const uint8_t constant[] = {160, 160};
    uint64_t other_voice = 0;
    CHECK(fdps_pcm8_play_sfx(audio, constant, sizeof(constant), 11025, 0.5f, &other_voice) == 0);

    fdps_saf_audio first = {0}, second = {0};
    CHECK(fdps_saf_audio_enter(&first, audio, &saf, 0, 0.5f) == 0);
    CHECK(fdps_saf_audio_enter(&first, audio, &saf, 0, 0.5f) == FDPS_SAF_SFX_SAME_FRAME);
    CHECK(fdps_saf_audio_enter(&first, audio, &saf, 3, 0.25f) == 0); /* 跳过中间两帧。 */
    CHECK(fdps_saf_audio_enter(&first, audio, &saf, 4, 0.25f) == -1);
    CHECK(fdps_saf_audio_enter(&first, audio, &saf, 3, 0.25f) == FDPS_SAF_SFX_SAME_FRAME);
    CHECK(fdps_saf_audio_enter(&second, audio, &saf, 2, 0.25f) == 0);
    CHECK(fdps_saf_audio_enter(&second, audio, &saf, 1, 0.25f) == FDPS_SAF_SFX_NO_SAMPLE);
    CHECK(fdps_saf_audio_enter(&second, audio, &saf, 1, 0.25f) == FDPS_SAF_SFX_SAME_FRAME);
    CHECK(render_sample(audio, 0.125f));
    CHECK(fdps_saf_audio_close(&first) == 0);
    CHECK(render_sample(audio, 0.34375f)); /* 保留另一段动画、普通音效和音乐。 */
    CHECK(fdps_saf_audio_close(&second) == 0);
    CHECK(fdps_saf_audio_close(&second) == 0 && render_sample(audio, 0.25f));
    CHECK(fdps_saf_audio_enter(&first, audio, &saf, 3, 0.25f) == 0);
    CHECK(render_sample(audio, 0.1875f));

    const uint8_t silence[] = {128, 128};
    for (unsigned i = 0; i < 6; ++i)
        CHECK(fdps_pcm8_play_sfx(audio, silence, sizeof(silence), 11025, 1.0f, NULL) == 0);
    CHECK(fdps_saf_audio_enter(&second, audio, &saf, 0, 0.5f) == 1);
    CHECK(fd2_audio_stop_sfx(audio, other_voice) == 1);
    CHECK(fdps_saf_audio_enter(&second, audio, &saf, 0, 0.5f) == FDPS_SAF_SFX_SAME_FRAME);
    CHECK(fdps_saf_audio_enter(&second, audio, &saf, 2, 0.5f) == 0);
    CHECK(fdps_saf_audio_close(&first) == 0);
    CHECK(render_sample(audio, 0.25f));
    CHECK(fdps_saf_audio_close(&second) == 0);
    CHECK(render_sample(audio, 0.125f));
    CHECK(fdps_saf_audio_tick(&first, audio, &saf, 2, 0.25f) == 0);
    CHECK(fdps_saf_audio_tick(&first, audio, &saf, 2, 0.25f) == 0);
    CHECK(render_sample(audio, 0.25f));
    CHECK(fdps_saf_audio_close(&first) == 0 && render_sample(audio, 0.125f));
    fd2_audio_destroy(audio);
    puts("fdps_wav: SAF frame transitions, timed repeats and isolated audio cancellation passed");
    return 0;
}

static int test_full_bus(void) {
    const fd_audio_config config = {.sample_rate = 48000};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    CHECK(audio);
    CHECK(fd2_audio_play_music_source(audio, (fd2_audio_source){.render = render_music}, 1.0f) == 0);
    uint8_t bytes[sizeof(sample)];
    uint64_t voices[8] = {0};
    for (unsigned i = 0; i < 8; ++i) {
        memcpy(bytes, sample, sizeof(bytes));
        memset(bytes + 54, i ? 132 : 144, 4);
        if (!i) {
            bytes[24] = bytes[28] = 0x22;
            bytes[25] = bytes[29] = 0x56;
        }
        CHECK(fdps_wav_play_sfx(audio, bytes, sizeof(bytes), 1.0f, &voices[i]) == 0 && voices[i]);
    }
    uint64_t replacement = 0;
    CHECK(fdps_wav_play_sfx(audio, sample, sizeof(sample), 1.0f, &replacement) == 1 && !replacement);

    float stereo[20];
    CHECK(fd2_audio_render_offline(audio, stereo, 10) == 10);
    for (unsigned frame = 0; frame < 10; ++frame) {
        float expected = (frame < 9 ? 60.0f : 44.0f) / 128.0f;
        CHECK(stereo[2u * frame] == expected && stereo[2u * frame + 1u] == expected);
    }

    memset(bytes + 54, 144, 4);
    CHECK(fdps_wav_play_sfx(audio, bytes, sizeof(bytes), 0.5f, &replacement) == 0 && replacement);
    CHECK(fdps_wav_play_sfx(audio, sample, sizeof(sample), 1.0f, NULL) == 1);
    CHECK(fd2_audio_stop_sfx(audio, voices[0]) == 0); /* 自然结束后原通道已复用。 */
    CHECK(fd2_audio_render_offline(audio, stereo, 1) == 1);
    CHECK(stereo[0] == 52.0f / 128.0f && stereo[1] == stereo[0]);
    CHECK(fd2_audio_stop_sfx(audio, 0) == -1);
    CHECK(fd2_audio_stop_sfx(audio, voices[1]) == 1 && fd2_audio_stop_sfx(audio, voices[1]) == 0);
    CHECK(fd2_audio_render_offline(audio, stereo, 1) == 1);
    CHECK(stereo[0] == 48.0f / 128.0f && stereo[1] == stereo[0]);
    CHECK(fd2_audio_stop_bus(audio, FD2_AUDIO_BUS_SFX) == 0);
    CHECK(fd2_audio_stop_sfx(audio, replacement) == 0);
    CHECK(fd2_audio_render_offline(audio, stereo, 1) == 1 && stereo[0] == 0.125f && stereo[1] == stereo[0]);
    CHECK(fdps_wav_play_sfx(audio, bytes, sizeof(bytes), 1.0f, NULL) == 0);
    fd2_audio_destroy(audio);
    return 0;
}

enum { TEST_VFS_ENTRY_OFFSET = 37 };

static int put_one_vfs_header(SDL_IOStream *file, const char *name, uint8_t size) {
    uint8_t header[TEST_VFS_ENTRY_OFFSET] = {'V', 'F', 'S', 1, 0, 11, 0, 1, 0, 0, 0};
    memcpy(header + 11, name, strlen(name));
    header[24] = header[28] = size;
    header[33] = TEST_VFS_ENTRY_OFFSET;
    return SDL_WriteIO(file, header, sizeof(header)) == sizeof(header);
}

static int test_vfs_playback(void) {
    SDL_IOStream *file = SDL_IOFromDynamicMem();
    CHECK(file);
    CHECK(put_one_vfs_header(file, "BASEWAV.VFS", TEST_VFS_ENTRY_OFFSET + sizeof(sample)));
    CHECK(put_one_vfs_header(file, "SAMPLE.WAV", sizeof(sample)));
    CHECK(SDL_WriteIO(file, sample, sizeof(sample)) == sizeof(sample));
    fdps_vfs misc = {0}, base = {0};
    CHECK(fdps_vfs_open(&misc, file) == 0);
    CHECK(fdps_vfs_open_nested(&base, file, fdps_vfs_find(&misc, "BASEWAV.VFS")) == 0);
    const fdps_vfs_entry *entry = fdps_vfs_find(&base, "sample.wav");
    CHECK(entry && entry->offset == 2 * TEST_VFS_ENTRY_OFFSET && entry->size == sizeof(sample));
    const fd_audio_config config = {.sample_rate = 48000};
    fd2_audio *audio = fd_audio_create_with_output(&config, NULL);
    CHECK(audio);
    CHECK(SDL_SeekIO(file, 4, SDL_IO_SEEK_SET) >= 0);
    for (unsigned i = 0; i < 8; ++i)
        CHECK(fdps_wav_play_vfs_sfx(audio, file, entry, 0.0625f, NULL) == 0 && SDL_TellIO(file) == 4);
    CHECK(fdps_wav_play_vfs_sfx(audio, file, entry, 1.0f, NULL) == 1 && SDL_TellIO(file) == 4);
    CHECK(fdps_wav_play_vfs_sfx(audio, file, fdps_vfs_find(&base, "MISSING.WAV"), 1.0f, NULL) == -1 && SDL_TellIO(file) == 4);
    fdps_vfs_entry truncated = *entry;
    truncated.size++;
    CHECK(fdps_wav_play_vfs_sfx(audio, file, &truncated, 1.0f, NULL) == -1 && SDL_TellIO(file) == 4);
    CHECK(SDL_SeekIO(file, (long)entry->offset, SDL_IO_SEEK_SET) >= 0 && SDL_WriteU8(file, 'X'));
    CHECK(SDL_SeekIO(file, 4, SDL_IO_SEEK_SET) >= 0);
    CHECK(fdps_wav_play_vfs_sfx(audio, file, entry, 1.0f, NULL) == -1 && SDL_TellIO(file) == 4);
    fdps_vfs_close(&base);
    fdps_vfs_close(&misc);
    CHECK(SDL_CloseIO(file));
    float stereo[2];
    CHECK(fd2_audio_render_offline(audio, stereo, 1) == 1 && stereo[0] == -0.5f && stereo[1] == stereo[0]);
    fd2_audio_destroy(audio);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 5 && !strcmp(argv[1], "--saf-pcm")) {
        char *end;
        unsigned long size = strtoul(argv[2], &end, 10);
        if (!size || *end || size > 16u * 1024u * 1024u) return 1;
        unsigned long frame = strtoul(argv[3], &end, 10);
        if (end == argv[3] || *end || frame > UINT16_MAX) return 1;
        unsigned long frames = pcm_frame_count(argv[4]);
        if (!frames) return 1;
        return probe_saf(size, frame, frames);
    }
    if (argc == 9 && !strcmp(argv[1], "--media")) {
        const char *source = argv[5];
        bool in_base = !strcmp(argv[6], "base");
        unsigned long frames = pcm_frame_count(argv[8]);
        if (*source < '0' || *source > '2' || source[1] ||
            (!in_base && strcmp(argv[6], "misc")) || !frames) return 1;
        return probe_media(argv + 2, *source - '0', in_base, argv[7], frames);
    }
    if (argc >= 5 && !strcmp(argv[1], "--vfs")) {
        unsigned long frames = pcm_frame_count(argv[argc - 1]);
        if (!frames) return 1;
        return probe_vfs(argv[2], argc - 4, argv + 3, frames);
    }
    if (argc == 2 || (argc == 3 && !strcmp(argv[2], "--pcm"))) {
        char *end;
        unsigned long size = strtoul(argv[1], &end, 10);
        if (!size || *end || size > 16u * 1024u * 1024u) return 1;
        return probe(size, argc == 3);
    }
    if (argc != 1 || test_synthetic() || test_playback() || test_raw_pcm() ||
        test_saf_frame_audio() || test_saf_audio_sequence() || test_full_bus() || test_vfs_playback()) return 1;
    puts("fdps_wav: parsing, PCM, eight voices, single-voice stop, and sample ownership passed");
    return 0;
}
