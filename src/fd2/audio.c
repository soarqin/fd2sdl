/* SPDX-License-Identifier: MIT
 * music_track_play @0x25977 / sfx_play @0x25a96 的固定 48 kHz 混音接线。
 * 固定host Mixer::MixData/FillUp/EndFrame + SB driver401/402/306。
 * 保留共同混音、持续采样相位、短尾和两 handle 尾音。
 */
#include "audio.h"
#include "audio_pcm_capture.h"
#include "audio_sb.h"
#include "common/audio/audio_internal.h"
#include "common/audio/mixdown_dc.h"
#include "profile.h"
#include "settings.h"
#include <math.h>
#include <string.h>

typedef struct {
    fd2_audio audio;
    /* 固定 1 ms 相位和 DC 状态沿同一个音频起点初始化。 */
    int bound, quiescing;
    uint64_t ticks;
    size_t rendered;
    fd2_audio_sb sb;
    fd2_sb_point point;
    fd2_mixdown_dc dc;
    int32_t sb_work[48][2];
} fd2_mixer_audio;

static int original_mix_until(fd2_audio *audio, size_t whole);
static void original_deliver_after_call(fd2_audio *audio) {
    fd2_mixer_audio *mixer = (fd2_mixer_audio *)audio;
    /* 一次Mix/END完成后推进缓冲交接；只服务已生成的音频。
     * provider控制的嵌套FillUp不重入它，pending保留到下一完成边界。 */
    if (mixer->bound && !audio->quiesced &&
        !mixer->sb.in_control && !mixer->quiescing && mixer->sb.dma.block_ready &&
        fd2_audio_sb_complete_block(&mixer->sb) < 0)
        fd_audio_record_error(audio, FD2_AUDIO_ERROR_SOURCE);
}
static int original_global_fill(void *user) {
    fd2_audio *audio = user;
    fd2_mixer_audio *mixer = user;
    /* 官方先把PIC_TickIndex窄成float，再乘48000frac/ms并截断。 */
    float index = (float)mixer->point.tick_index;
    if (index < 0) index = 0;
    if (index > 1) index = 1;
    uint32_t fracs = (uint32_t)((double)index * 48000.0);
    size_t whole = fracs / 1000u;
    int result = original_mix_until(audio, whole);
    original_deliver_after_call(audio);
    return result;
}
static int original_mix_until(fd2_audio *audio, size_t whole) {
    fd2_mixer_audio *mixer = (fd2_mixer_audio *)audio;
    if (whole <= mixer->rendered) return 0;
    if (whole > 48 || audio->mixer_busy) {
        fd_audio_record_error(audio, FD2_AUDIO_ERROR_SOURCE); return -1;
    }
    audio->mixer_busy = true;
    const size_t begin = mixer->rendered, count = whole - begin;
    int32_t fm[48][2] = {{0}};
    int result = 0;
    if (fd2_audio_sb_mix_until(&mixer->sb, mixer->sb_work, 48, whole) < 0)
        result = -1;
    for (size_t i=0;i<FD2_AUDIO_MAX_VOICES;i++) {
        fd2_audio_voice *voice=&audio->voices[i];
        if (!voice->active) continue;
        memset(audio->source_buffer,0,count*2u*sizeof(float));
        audio->in_callback++;
        size_t n=voice->source.render(voice->source.userdata,audio->source_buffer,count);
        audio->in_callback--;
        if(n>count)n=count;
        for(size_t sample=0;sample<n;sample++)for(size_t side=0;side<2;side++) {
            /* Nuked S16/32768是精确F32；乘2^28恢复S16*Q13，无EQ或额外gain。 */
            double value=(double)audio->source_buffer[sample*2u+side]*268435456.0;
            if(!isfinite(value)||value<INT32_MIN||value>INT32_MAX) {result=-1;continue;}
            if(value!=(double)(int32_t)value || (int32_t)value%8192) {result=-1;continue;}
            int64_t sum=(int64_t)fm[sample][side]+(int32_t)value;
            if(sum<INT32_MIN||sum>INT32_MAX)result=-1;
            else fm[sample][side]=(int32_t)sum;
        }
        if(n<count)fd_audio_retire_voice(audio,voice,FD2_AUDIO_RETIRE_FINISHED);
    }
    /* 原MixData全channel先EndFrame，再做共同DC/record。whole48一次即end，
     * 后继真正tick的全局rendered48门不会再EndFrame。 */
    if(whole==48 && fd2_audio_sb_end_frame(&mixer->sb)<0) result=-1;
    size_t valid=0;
    const int32_t record[2]={(int32_t)(audio->master_gain*8192.0f),
                             (int32_t)(audio->master_gain*8192.0f)};
    if(!result)for(size_t sample=0;sample<count;sample++) {
        fd2_mixdown_frame frame;
        if(fd2_mixdown_dc_step(&mixer->dc,fm[sample],
            mixer->sb_work[begin+sample],record,1,&frame)<0) {result=-1;break;}
        audio->mix_buffer[sample*2u]=(float)frame.pcm[0]/32768.0f;
        audio->mix_buffer[sample*2u+1u]=(float)frame.pcm[1]/32768.0f;
        valid++;
    }
    mixer->rendered=whole;
    audio->closed_frames+=count;
    if(valid)fd_audio_submit_chunk(audio,valid);
    if(result)fd_audio_record_error(audio,FD2_AUDIO_ERROR_SOURCE);
    audio->mixer_busy = false;
    return result;
}
static int original_event_time(fd2_audio *audio,uint64_t *tick,double *index) {
    fd2_mixer_audio *mixer = (fd2_mixer_audio *)audio;
    const fd2_sb_end_event *event=&mixer->sb.dma.end;
    if(!mixer->bound || !event->pending)return 0;
    double integral;
    if(!isfinite(event->index)||event->index<0)goto invalid;
    *index=modf(event->index,&integral);
    if(integral>=(double)UINT64_MAX || (uint64_t)integral>UINT64_MAX-event->tick)goto invalid;
    *tick=event->tick+(uint64_t)integral;
    if(*tick<mixer->ticks)goto invalid;
    return 1;
invalid:
    fd_audio_record_error(audio,FD2_AUDIO_ERROR_SOURCE);
    mixer->sb.dma.end.pending=0; /* H异常记录，禁止坏event无界重放。 */
    return 0;
}
static void original_prefix(fd2_audio *audio,uint64_t whole,uint32_t fraction) {
    fd2_mixer_audio *mixer = (fd2_mixer_audio *)audio;
    if(audio->quiesced)return;
    uint64_t elapsed=whole-audio->origin_ns;
    uint64_t limit_tick=elapsed/UINT64_C(1000000);
    double limit_index=((double)(elapsed%UINT64_C(1000000))+
        (double)fraction/FD2_BIOS_PIT_RATE)/1000000.0;
    for(;;) {
        uint64_t event_tick=0;double event_index=0;
        int event=original_event_time(audio,&event_tick,&event_index);
        int due=event && (event_tick<limit_tick ||
            (event_tick==limit_tick && event_index<=limit_index));
        /* 同刻先关闭1ms音频窗，再处理短尾；不重放已提交样本。 */
        if(due && event_tick<mixer->ticks+1u) {
            mixer->point=(fd2_sb_point){event_tick,event_index};
            if(fd2_audio_sb_dispatch_end(&mixer->sb,mixer->sb.dma.end.serial)<0) {
                fd_audio_record_error(audio,FD2_AUDIO_ERROR_SOURCE);
                mixer->sb.dma.end.pending=0;
            }
            original_deliver_after_call(audio);
        } else if(mixer->ticks<limit_tick) {
            mixer->point=(fd2_sb_point){mixer->ticks,1.0};
            (void)original_mix_until(audio,48);
            mixer->ticks++;
            mixer->rendered=0;
            memset(mixer->sb_work,0,sizeof(mixer->sb_work));
            mixer->point=(fd2_sb_point){mixer->ticks,0};
            original_deliver_after_call(audio);
        } else if(due) {
            mixer->point=(fd2_sb_point){event_tick,event_index};
            if(fd2_audio_sb_dispatch_end(&mixer->sb,mixer->sb.dma.end.serial)<0) {
                fd_audio_record_error(audio,FD2_AUDIO_ERROR_SOURCE);
                mixer->sb.dma.end.pending=0;
            }
            original_deliver_after_call(audio);
        } else break;
    }
    mixer->point=(fd2_sb_point){mixer->ticks,limit_index};
}

static int original_prepare(fd2_audio *audio) {
    fd2_mixer_audio *mixer = (fd2_mixer_audio *)audio;
    /* 未绑定音效时也保留持续混音窗口。 */
    return fd2_audio_sb_construct(&mixer->sb, &mixer->point, 8192, 8192, original_global_fill, audio);
}

static bool original_can_render_offline(const fd2_audio *audio, size_t frames) {
    const fd2_mixer_audio *mixer = (const fd2_mixer_audio *)audio;
    return frames % 48u == 0 && mixer->rendered == 0 &&
           (audio->now_ns - audio->origin_ns) % UINT64_C(1000000) == 0;
}

static void original_close(fd2_audio *audio) {
    fd2_mixer_audio *mixer = (fd2_mixer_audio *)audio;
    (void)fd2_audio_sb_close(&mixer->sb);
}

static const fd_audio_mixer fd2_original_mixer = {
    .owner_size = sizeof(fd2_mixer_audio),
    .sample_rate = 48000,
    .prepare = original_prepare,
    .prefix = original_prefix,
    .fill_up = fd2_audio_original_fill_up,
    .can_render_offline = original_can_render_offline,
    .quiesce = fd2_audio_quiesce_dig,
    .close = original_close
};

int fd2_audio_is_original_mixer(const fd2_audio *audio) {
    return audio && audio->mixer == &fd2_original_mixer;
}
int fd2_audio_original_fill_up(fd2_audio *audio) {
    if (!fd2_audio_is_original_mixer(audio)) return 0;
    if (!fd_audio_is_owner(audio, true)) return -1;
    if (audio->quiesced) return 0;
    return original_global_fill(audio); /* 不sync、不采wall、不重入BIOS。 */
}
int fd2_audio_bind_dig(fd2_audio *audio,struct fd2_audio_dig *dig,
                       fd2_dig_external_sb16 *external) {
    if (!fd_audio_is_owner(audio, false) || !fd2_audio_is_original_mixer(audio) ||
        audio->quiesced || !dig || !external) return -1;
    fd2_mixer_audio *mixer = (fd2_mixer_audio *)audio;
    if (mixer->bound || fd2_audio_sb_bind_dig(&mixer->sb, dig) < 0) return -1;
    mixer->bound = 1;
    /* 已在同Audio窗口消费过的SB继续保留；bind不再造新零点/重放FM。 */
    return fd2_audio_sb_external(&mixer->sb, external);
}
int fd2_audio_quiesce_dig(fd2_audio *audio) {
    if (!fd2_audio_is_original_mixer(audio)) return -1;
    if (audio->quiesced) return 0;
    if (!fd_audio_is_owner(audio, false)) return -1;
    fd2_mixer_audio *mixer = (fd2_mixer_audio *)audio;
    int result=fd2_audio_sync(audio);
    mixer->quiescing=1;
    fd2_sb_dma_provider *sb=&mixer->sb.dma;
    /* 关闭旧声音前缀后停缓冲和短尾；不回写P位置或取消另一handle。 */
    sb->block_ready=0;
    if(sb->mode!=FD2_SB_NONE && original_global_fill(audio)<0)result=-1;
    sb->mode=FD2_SB_NONE;sb->left=sb->total=0;sb->end.pending=0;sb->block_ready=0;
    /* 停止后继混音借用，随后可关闭clock并释放资源。 */
    audio->quiesced = true;
    mixer->quiescing = 0;
    return result;
}

fd2_audio *fd2_audio_create_with_output(const fd2_audio_config *config, const fd_audio_output *output) {
    fd_audio_config playback;
    const fd_audio_config *device_config = NULL;
    const fd_audio_mixer *mixer = NULL;
    if (config) {
        if (config->original_mixer != 0 && config->original_mixer != 1) {
            SDL_SetError("audio requires one owner and a rate <= 1e9 Hz");
            return NULL;
        }
        playback = (fd_audio_config){config->sample_rate, config->open_device, config->allow_null};
        device_config = &playback;
        if (config->original_mixer) mixer = &fd2_original_mixer;
    }
    if (output) return fd_audio_create_with_mixer(device_config, output, mixer);
    const fd2_settings *settings = fd2_get_settings();
    const fd2_output_policy policy = fd_game_output_policy(&fd2_game_profile, settings->game_dir, NULL, 0);
    const fd_audio_output defaults = {fd2_game_profile.environment_prefix, settings->device,
                                      settings->volume, settings->mute, &policy};
    return fd_audio_create_with_mixer(device_config, &defaults, mixer);
}

fd2_audio *fd2_audio_create(const fd2_audio_config *config) {
    return fd2_audio_create_with_output(config, NULL);
}

fd2_audio_pcm_capture *fd2_audio_pcm_capture_open(const char *directory, int rate, unsigned max_ms,
                                                  int suppress_device_output) {
    const fd2_output_policy policy = fd_game_output_policy(&fd2_game_profile, fd2_get_settings()->game_dir, NULL, 0);
    return fd2_audio_pcm_capture_open_with_policy(directory, rate, max_ms, suppress_device_output, &policy);
}
