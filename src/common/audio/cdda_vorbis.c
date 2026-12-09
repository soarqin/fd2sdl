#include "cdda_vorbis.h"
#include "common/fs/host_files.h"

#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <SDL3/SDL_platform_defines.h>
#ifndef SDL_PLATFORM_EMSCRIPTEN
#include "common/fs/game_zip.h"
#endif

#define STB_VORBIS_HEADER_ONLY
#include "../../third_party/stb/stb_vorbis.c"

enum { CD_RATE = 44100, CD_CHANNELS = 2, DECODE_FRAMES = 1024 };

typedef struct {
    stb_vorbis *decoder;
    void *track_bytes;
    float decoded[DECODE_FRAMES * CD_CHANNELS];
    float current[CD_CHANNELS], next[CD_CHANNELS];
    int offset, count, loop, active, have_next;
    uint64_t phase;
    unsigned rate;
} cdda_stream;

static int next_frame(cdda_stream *stream, float frame[CD_CHANNELS]) {
    if (stream->offset == stream->count) {
        stream->count = stb_vorbis_get_samples_float_interleaved(stream->decoder,
            CD_CHANNELS, stream->decoded, DECODE_FRAMES * CD_CHANNELS);
        if (!stream->count && stream->loop &&
            stb_vorbis_get_error(stream->decoder) == VORBIS__no_error &&
            stb_vorbis_seek_start(stream->decoder))
            stream->count = stb_vorbis_get_samples_float_interleaved(stream->decoder,
                CD_CHANNELS, stream->decoded, DECODE_FRAMES * CD_CHANNELS);
        stream->offset = 0;
        if (!stream->count) return 0;
    }
    frame[0] = stream->decoded[2 * stream->offset];
    frame[1] = stream->decoded[2 * stream->offset + 1];
    stream->offset++;
    return 1;
}

static size_t render(void *userdata, float *stereo, size_t frames) {
    cdda_stream *stream = userdata;
    size_t written = 0;
    while (written < frames && stream->active) {
        float fraction = (float)stream->phase / (float)stream->rate;
        for (int channel = 0; channel < CD_CHANNELS; channel++) {
            float first = stream->current[channel];
            float last = stream->have_next ? stream->next[channel] : first;
            stereo[written * CD_CHANNELS + channel] = first + (last - first) * fraction;
        }
        written++;
        stream->phase += CD_RATE;
        while (stream->phase >= stream->rate && stream->active) {
            stream->phase -= stream->rate;
            stream->active = stream->have_next;
            if (stream->active) {
                stream->current[0] = stream->next[0];
                stream->current[1] = stream->next[1];
                stream->have_next = next_frame(stream, stream->next);
            }
        }
    }
    return written;
}

static void retire(void *userdata, fd2_audio_retire_reason reason) {
    (void)reason;
    cdda_stream *stream = userdata;
    stb_vorbis_close(stream->decoder);
    free(stream->track_bytes);
    free(stream);
}

static stb_vorbis *open_stereo_track(const char *path, void **owned) {
    stb_vorbis *decoder = NULL;
#ifdef SDL_PLATFORM_EMSCRIPTEN
    (void)owned;
#else
    size_t size = 0;
    const void *bytes = path ? fd2_zip_asset(path, &size) : NULL;
    if (bytes) {
        if (size > INT_MAX) return NULL;
        /* 播放可延续到旧盘关闭后，只有当前音轨需要独立持有。 */
        if (owned) {
            *owned = malloc(size);
            if (!*owned) return NULL;
            bytes = memcpy(*owned, bytes, size);
        }
        decoder = stb_vorbis_open_memory(bytes, (int)size, NULL, NULL);
    } else
#endif
    {
        FILE *file = path ? fd2_open_read(path) : NULL;
        if (file) decoder = stb_vorbis_open_file(file, 1, NULL, NULL);
    }
    if (!decoder) return NULL;
    stb_vorbis_info info = stb_vorbis_get_info(decoder);
    if (info.sample_rate != CD_RATE || info.channels != CD_CHANNELS) {
        stb_vorbis_close(decoder);
        return NULL;
    }
    return decoder;
}

bool fd_cdda_vorbis_probe(const char *path) {
    stb_vorbis *decoder = open_stereo_track(path, NULL);
    if (!decoder) return false;
    float frame[CD_CHANNELS];
    bool ok = stb_vorbis_get_samples_float_interleaved(decoder, CD_CHANNELS, frame, CD_CHANNELS) == 1;
    stb_vorbis_close(decoder);
    return ok;
}

fd_cdda_result fd_cdda_vorbis_play(fd2_audio *audio, const char *path, int loop) {
    int rate = fd2_audio_sample_rate(audio);
    if (rate <= 0 || !path) return FD_CDDA_AUDIO_ERROR;
    cdda_stream *stream = calloc(1, sizeof(*stream));
    if (!stream) return FD_CDDA_AUDIO_ERROR;
    stream->decoder = open_stereo_track(path, &stream->track_bytes);
    if (!stream->decoder) {
        free(stream->track_bytes);
        free(stream);
        return FD_CDDA_UNAVAILABLE;
    }
    stream->rate = (unsigned)rate;
    stream->loop = loop;
    stream->active = next_frame(stream, stream->current);
    if (!stream->active) {
        retire(stream, FD2_AUDIO_RETIRE_DROPPED);
        return FD_CDDA_UNAVAILABLE;
    }
    stream->have_next = next_frame(stream, stream->next);
    fd2_audio_source source = {render, retire, stream};
    if (fd2_audio_play_music_source(audio, source, 1.0f) != 0) {
        retire(stream, FD2_AUDIO_RETIRE_DROPPED);
        return FD_CDDA_AUDIO_ERROR;
    }
    return fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_PLAYING ? FD_CDDA_OK : FD_CDDA_AUDIO_ERROR;
}
