#include "pacing.h"
#include "animation.h"
#include "common/clock/bios_clock.h"
#include "common/video/afm.h"

static void animation_set_palette(void *owner, const uint8_t palette[FD_AFM_PALETTE_BYTES]) {
    fd2_vga_set_palette(owner, palette);
}

int fd2_animation_play_hooked(fd2_vga *vga, const fd2_archive *ani,
                              int anim_idx, uint32_t frame_delay_ms,
                              int check_input,
                              fd2_animation_frame_hook hook,
                              void *hook_userdata) {
    if((fd2_bios_clock_error()<0 || fd2_vga_output_error(vga)<0))return -1;
    const uint8_t *entry;
    size_t entry_len;
    if (anim_idx < 0 || fd2_archive_get(ani, (size_t)anim_idx, &entry, &entry_len) != 0) {
        return -1;
    }
    fd_afm_reader reader;
    if (fd_afm_open(&reader, entry, entry_len, VGA_W, VGA_H) != 0) return -1;

    /* animation_play @0x20421入口4e381；合法资源预检后清同一input owner，
     * 不重置仍按住的物理键/repeat deadline。 */
    fd2_input_clear_keys(&vga->input);
    if (fd2_input_take_quit(&vga->input)) return -2;

    for (uint16_t frame = 0; reader.frames_left; frame++) {
        if (fd_afm_next(&reader, vga->video.framebuffer, sizeof(vga->video.framebuffer),
                        animation_set_palette, vga) != 0) {
            return -1;
        }
        if (hook) hook(hook_userdata, frame);
        if((fd2_bios_clock_error()<0 || fd2_vga_output_error(vga)<0))return -1;

        /* animation_play @0x20421（原登记FUN_0001db69）：每帧字节码和可选音效处理完成后
         * 固定等待调用方给出的毫秒数。不能使用跨帧 absolute deadline
         * 把下一帧解码时间抵扣掉，否则大型 cutaway ANI 会明显偏快。 */
        /* 原20421没有承接其它宿主动画的deadline；此处仅提交当前帧。
         * 事件泵仍在下面的原毫秒等待，不额外推进FIFO采样相位。 */
        fd2_vga_upload_current_frame(vga);
        if(fd2_animation_wait_ms(vga,frame_delay_ms)<0)return -1;
        if (fd2_input_take_quit(&vga->input)) return -2;
        /* 原20421先10620 peek，skip直接返回且不消费；只有继续下一帧时
         * 才4e381。是否丢弃skip键由实际caller的后续原clear点决定。 */
        if (check_input && fd2_input_has_any_key(&vga->input)) return 1;
        fd2_input_clear_keys(&vga->input);
        if (fd2_input_take_quit(&vga->input)) return -2;
    }
    return 0;
}

int fd2_animation_play(fd2_vga *vga, const fd2_archive *ani,
                       int anim_idx, uint32_t frame_delay_ms,
                       int check_input) {
    return fd2_animation_play_hooked(vga, ani, anim_idx, frame_delay_ms,
                                     check_input, NULL, NULL);
}
