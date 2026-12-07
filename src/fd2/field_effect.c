/* 炎龙骑士团 2 SDL3 重写 - 战场全屏效果帧调度
 *
 * 逆向依据：field_actor_group_flash @0x1c2da、
 * field_earthquake_effect @0x21527、field_stage_transition_effect @0x24618。
 * 这里只复现已确认的 buffer 顺序与 SFX 时序；缩放／palette 视觉参数仍由
 * 对应 renderer 生成 snapshot，避免按效果名称猜测像素。
 */

#include "pacing.h"
#include "field_effect.h"
#include "common/clock/bios_clock.h"

#include <stdlib.h>
#include <string.h>

size_t fd2_field_effect_frame_count(fd2_field_effect effect) {
    switch (effect) {
        case FD2_FIELD_EFFECT_ACTOR_GROUP_FLASH: return 11;
        case FD2_FIELD_EFFECT_EARTHQUAKE: return 60;
        case FD2_FIELD_EFFECT_STAGE_TRANSITION: return 9;
    }
    return 0;
}

int fd2_field_effect_source_index(fd2_field_effect effect, size_t frame) {
    if (frame >= fd2_field_effect_frame_count(effect)) return -1;
    switch (effect) {
        case FD2_FIELD_EFFECT_ACTOR_GROUP_FLASH:
            /* 5 轮「原始→修改」，最后恢复原始帧。 */
            return (frame & 1u) ? 1 : 0;
        case FD2_FIELD_EFFECT_EARTHQUAKE: {
            static const int cycle[4] = {0, 1, 2, 1};
            return cycle[frame % 4u];
        }
        case FD2_FIELD_EFFECT_STAGE_TRANSITION:
            return (int)frame;
    }
    return -1;
}

int fd2_field_effect_sfx(fd2_field_effect effect, size_t frame,
                         fd2_field_sfx *cue) {
    if (!cue || frame >= fd2_field_effect_frame_count(effect)) return -1;
    switch (effect) {
        case FD2_FIELD_EFFECT_ACTOR_GROUP_FLASH:
            if (frame == 0) {
                *cue = FD2_FIELD_SFX_ACTOR_GROUP_FLASH;
                return 0;
            }
            break;
        case FD2_FIELD_EFFECT_EARTHQUAKE:
            if (frame < 43 && frame % 6u == 0) {
                *cue = FD2_FIELD_SFX_EARTHQUAKE;
                return 0;
            }
            break;
        case FD2_FIELD_EFFECT_STAGE_TRANSITION:
            if (frame == 0) {
                *cue = FD2_FIELD_SFX_STAGE_TRANSITION;
                return 0;
            }
            break;
    }
    return -1;
}

int fd2_field_effect_copy_frame(uint8_t *dst,
                                const uint8_t *const *snapshots,
                                size_t snapshot_count,
                                size_t bytes,
                                fd2_field_effect effect,
                                size_t frame) {
    if (!dst || !snapshots || bytes == 0) return -1;
    int index = fd2_field_effect_source_index(effect, frame);
    if (index < 0 || (size_t)index >= snapshot_count || !snapshots[index])
        return -1;
    memcpy(dst, snapshots[index], bytes);
    return 0;
}

static size_t required_snapshots(fd2_field_effect effect) {
    switch (effect) {
        case FD2_FIELD_EFFECT_ACTOR_GROUP_FLASH: return 2;
        case FD2_FIELD_EFFECT_EARTHQUAKE: return 3;
        case FD2_FIELD_EFFECT_STAGE_TRANSITION: return 9;
    }
    return 0;
}

int fd2_field_effect_frames_open(fd2_field_effect_frames *frames,
                                 fd2_field_effect effect,
                                 size_t snapshot_count) {
    size_t required = required_snapshots(effect);
    if (!frames || frames->storage || required == 0 ||
        snapshot_count != required ||
        snapshot_count > FD2_FIELD_EFFECT_MAX_SNAPSHOTS ||
        snapshot_count > SIZE_MAX / (VGA_W * VGA_H))
        return -1;
    uint8_t *storage = calloc(snapshot_count, VGA_W * VGA_H);
    if (!storage) return -1;
    memset(frames, 0, sizeof(*frames));
    frames->storage = storage;
    frames->effect = effect;
    frames->snapshot_count = snapshot_count;
    frames->bytes_per_snapshot = VGA_W * VGA_H;
    for (size_t i = 0; i < snapshot_count; i++)
        frames->snapshots[i] = frames->storage + i * frames->bytes_per_snapshot;
    return 0;
}

uint8_t *fd2_field_effect_snapshot(fd2_field_effect_frames *frames,
                                   size_t index) {
    if (!frames || !frames->storage || index >= frames->snapshot_count)
        return NULL;
    return frames->storage + index * frames->bytes_per_snapshot;
}

void fd2_field_effect_frames_close(fd2_field_effect_frames *frames) {
    if (!frames) return;
    for(size_t i=0;i<FD2_FIELD_EFFECT_MAX_SNAPSHOTS;i++)
        fd2_field_page_destroy(frames->page_snapshots[i]);
    free(frames->storage);
    memset(frames, 0, sizeof(*frames));
}

int fd2_field_effect_frames_take_page(fd2_field_effect_frames *frames,
    size_t index,fd2_field_page *page) {
    if(!frames || !frames->storage || !page || index>=frames->snapshot_count ||
        frames->snapshot_count>FD2_FIELD_EFFECT_MAX_SNAPSHOTS ||
        frames->page_snapshots[index])return -1;
    for(size_t i=0;i<frames->snapshot_count;i++)
        if(frames->page_snapshots[i]==page)return -1;
    frames->page_snapshots[index]=page;return 0;
}

int fd2_field_effect_apply_page_frame(const fd2_field_effect_frames *frames,
    fd2_vga *vga,size_t frame) {
    if(!frames || !frames->storage || !vga ||
        frames->snapshot_count!=required_snapshots(frames->effect) ||
        frames->snapshot_count>FD2_FIELD_EFFECT_MAX_SNAPSHOTS ||
        fd2_field_effect_source_index(frames->effect,frame)<0)return -1;
    int has_pages=0;
    for(size_t i=0;i<frames->snapshot_count;i++)has_pages|=frames->page_snapshots[i]!=NULL;
    if(!has_pages)return 0; /* 旧独立VGA fixture不冒充App页路径。 */
    size_t index;
    if(frames->effect==FD2_FIELD_EFFECT_ACTOR_GROUP_FLASH) {
        if(frame)return 0;
        index=1;
    } else if(frames->effect==FD2_FIELD_EFFECT_EARTHQUAKE) {
        if(frame)return 0;
        index=0;
    } else index=frame;
    if(index>=frames->snapshot_count || !frames->page_snapshots[index] || !vga->field_page)
        return -1;
    return fd2_field_page_copy_pixels(vga->field_page,frames->page_snapshots[index]);
}

int fd2_field_effect_play_hooked(const fd2_field_effect_frames *frames,
                          fd2_vga *vga,
                          fd2_field_audio *audio,
                          int timed,fd2_field_effect_frame_fn apply,void *userdata) {
    if((fd2_bios_clock_error()<0 || fd2_vga_output_error(vga)<0))return -1;
    size_t required = frames ? required_snapshots(frames->effect) : 0;
    if (!frames || !frames->storage || !vga || required == 0 ||
        frames->snapshot_count != required ||
        frames->bytes_per_snapshot != VGA_W * VGA_H)
        return -1;
    size_t frame_count = fd2_field_effect_frame_count(frames->effect);
    for (size_t frame = 0; frame < frame_count; frame++) {
        if(fd2_input_take_quit(&vga->input))return 1;
        fd2_field_sfx cue;
        if (audio && fd2_field_effect_sfx(frames->effect, frame, &cue) == 0)
            (void)fd2_field_audio_play(audio, cue);
        if((fd2_bios_clock_error()<0 || fd2_vga_output_error(vga)<0))return -1;
        if (fd2_field_effect_copy_frame(vga->video.framebuffer, frames->snapshots,
                frames->snapshot_count, frames->bytes_per_snapshot,
                frames->effect, frame) != 0)
            return -1;
        if(fd2_field_effect_apply_page_frame(frames,vga,frame)!=0)return -1;
        if(apply) {
            int result=apply(frames->effect,frame,
                (size_t)fd2_field_effect_source_index(frames->effect,frame),vga,userdata);
            if(fd2_bios_clock_error()<0 || fd2_vga_output_error(vga)<0)return -1;
            if(result)return result>0?1:-1;
        }
        if(fd2_input_take_quit(&vga->input))return 1;
        if (!timed) continue;
        /* 原1c43f/1c475、21779、246f3均先copy到VGA再等待。
         * upload不借上一动画的累计deadline；普通present也会等该deadline。
         * apply hook只补当前帧像素，不代本调度的原tick/ms等待。 */
        fd2_vga_upload_current_frame(vga);
        if(fd2_bios_clock_error()<0 || fd2_vga_output_error(vga)<0)return -1;
        if(fd2_input_take_quit(&vga->input))return 1;
        if (frames->effect == FD2_FIELD_EFFECT_ACTOR_GROUP_FLASH) {
            /* 1c449/1c47f：十次绝对BIOS tick门，末尾原页不再等待。 */
            if(frame<10 && fd2_animation_wait_ticks(vga,1)<0)return -1;
        } else if(fd2_animation_wait_ms(vga,frames->effect == FD2_FIELD_EFFECT_EARTHQUAKE ? 10u:5u)<0)return -1;
        if(fd2_input_take_quit(&vga->input))return 1;
    }
    return fd2_input_take_quit(&vga->input)?1:0;
}

int fd2_field_effect_play(const fd2_field_effect_frames *frames,fd2_vga *vga,
    fd2_field_audio *audio,int timed) {
    return fd2_field_effect_play_hooked(frames,vga,audio,timed,NULL,NULL);
}
