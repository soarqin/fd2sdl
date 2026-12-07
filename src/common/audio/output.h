#ifndef FD_AUDIO_OUTPUT_H
#define FD_AUDIO_OUTPUT_H

#include <SDL3/SDL.h>
#include "common/fs/host_files.h"

typedef struct fd_audio_output {
    const char *environment_prefix;
    const char *device;
    int volume, mute;
    const fd2_output_policy *capture_policy;
} fd_audio_output;

SDL_AudioDeviceID fd2_output_device(const char *name);

#endif
