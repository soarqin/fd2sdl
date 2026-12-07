#ifndef FD2_AUDIO_PCM_CAPTURE_H
#define FD2_AUDIO_PCM_CAPTURE_H

#include "common/audio/audio_pcm_capture.h"

fd2_audio_pcm_capture *fd2_audio_pcm_capture_open(const char *directory, int rate, unsigned max_ms,
                                                  int suppress_device_output);

#endif
