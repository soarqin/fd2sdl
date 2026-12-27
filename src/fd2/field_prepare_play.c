/* 城镇／酒店准备界面：field_town_prepare_execute @0x26152（原sub_26152）、
 * field_town_view_render @0x265ec（原sub_265EC）、field_town_selection_execute
 * @0x2670e（原sub_2670E）、field_hotel_menu_execute @0x29300（原field_manual_slot_dispatch）、
 * field_manual_slot_save @0x2968d（原sub_2968D）、field_manual_slot_load @0x2986f（原登记同名）、
 * field_manual_slot_rows_draw @0x29ab2（原sub_29AB2）与field_manual_slot_picker @0x29bcb（原登记同名）。
 * 只借App准备owner；四槽绝不恢复为active。原版资源和布局来自已发布
 * canonical伪C及独立Domain/raw读集，不声称完整原版时序/RNG等价。
 * G3服务实施依据：field_shop_menu_execute @0x279bc（原sub_279BC）、
 * field_shop_buy_execute @0x2872b（原sub_2872B）、field_shop_sell_execute @0x28cbd（原sub_28CBD）、
 * field_prepare_item_give_execute @0x28f65（原sub_28F65）、field_church_menu_execute
 * @0x29daa（原sub_29DAA）、field_church_revive_execute @0x2a43e（原sub_2A43E）、
 * field_church_promote_execute @0x2aa00（原sub_2AA00）、field_deployment_select_execute
 * @0x2af28（原sub_2AF28）及persistent_roster_selection_reorder @0x2b777（原sub_2B777）。
 * 取消/排序/物品和资金的分段写点见common-preparation-semantics.md，不能套统一无写取消。 */
#include "pacing.h"
#include "settings.h"
#include "field_prepare_play.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "field_game.h"
#include "field_magic.h"
#include "field_prepare.h"
#include "field_prepare_item.h"
#include "field_prepare_view.h"
#include "field_visual.h"
#include "common/clock/bios_clock.h"
#include "battle_animation.h"
#include "static_data.h"
#include "portrait.h"
#include "scene.h"
#ifdef FD2SDL_TEST_REPLAY
#include "replay.h"
#endif

/* 每次调用对应一个原读点；失败不改out，不送错误哨兵给纯tick投影。 */
static int prepare_clock_ns(fd2_vga *vga,uint64_t *out){return fd2_vga_observe_checked(vga,SDL_GetTicksNS(),out);}
static int prepare_clock_tick(fd2_vga *vga,int32_t *out){uint64_t actual;if(prepare_clock_ns(vga,&actual)<0)return -1;*out=fd2_bios_tick_signed_ns(actual);return 0;}
static int prepare_clock_low(fd2_vga *vga,uint16_t *out){uint64_t actual;if(prepare_clock_ns(vga,&actual)<0)return -1;*out=fd2_bios_tick_low_ns(actual);return 0;}
static int prepare_clock_bits(fd2_vga *vga,uint32_t *out){int32_t tick;if(prepare_clock_tick(vga,&tick)<0)return -1;*out=(uint32_t)tick;return 0;}

/* 原表由准备领域和页面各自只读消费，不维护第二份冷数据。 */
#include "static_data/preparation.inc"

static uint16_t read16(const uint8_t *p) {
    return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}
static uint32_t read32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static int image_size(const fd2_image *image, int w, int h) {
    return image->pixels && image->width == w && image->height == h;
}
/* 279bc/29daa消费相同+6目录；12/63是嵌套DAT，14/29是LMI1。
 * 两种容器均用真实边界，不用首offset反推LMI1的显式count。 */
static int service_frame(fd2_image *out, const fd2_archive *fdother,
        size_t resource, size_t index, int format) {
    const uint8_t *data, *part; size_t size, length;
    if (fd2_archive_get(fdother, resource, &data, &size) != 0 || size < 10u) return -1;
    if (!memcmp(data, FD2_ARCHIVE_MAGIC, FD2_ARCHIVE_MAGIC_LEN)) {
        fd2_archive nested = {0};
        if (fd2_archive_open_mem(&nested, data, size) != 0) return -1;
        int result = fd2_archive_get(&nested, index, &part, &length);
        fd2_archive_close(&nested);
        if (result != 0) return -1;
    } else {
        if (memcmp(data, "LMI1", 4)) return -1;
        size_t count = read16(data + 4);
        if (index >= count || count > (size - 6u) / 4u) return -1;
        size_t start = read32(data + 6u + index * 4u);
        size_t end = index + 1u < count ? read32(data + 10u + index * 4u) : size;
        if (start < 6u + count * 4u || end <= start || end > size) return -1;
        part = data + start; length = end - start;
    }
    if (!format) return fd2_image_decode_buf(out, part, length);
    if (format == 1) return fd2_lmi_decode_image(out, part, length);
    int width = format == 2 ? 24 : 6, height = format == 2 ? 20 : format == 4 ? 99 : 8;
    size_t pixels = (size_t)width * (size_t)height;
    if ((format != 2 && format != 3 && format != 4) || length != pixels + 4u ||
        read16(part) != width || read16(part + 2) != height) return -1;
    out->pixels = malloc(pixels);
    if (!out->pixels) return -1;
    out->width = width; out->height = height;
    memcpy(out->pixels, part + 4, pixels);
    return 0;
}

/* 酒店页FDOTHER13只接受LMI1容器；格式0/1同上，其余一律按24×20原始帧
 * （格式2）。不足10字节的LMI1目录本就容纳不下任何条目。 */
static int hotel_frame(fd2_image *out, const fd2_archive *fdother,
        size_t index, int format) {
    const uint8_t *data; size_t size;
    if (fd2_archive_get(fdother, 13, &data, &size) != 0 || size < 6 ||
        memcmp(data, "LMI1", 4) != 0) return -1;
    return service_frame(out, fdother, 13, index, format == 0 || format == 1 ? format : 2);
}

static void service_assets_close(fd2_field_prepare_service_assets *service) {
    fd2_image_free(&service->background); fd2_image_free(&service->money_panel);
    fd2_image_free(&service->roster_page);
    fd2_image_free(&service->price_icon); fd2_image_free(&service->preview_arrow);
    fd2_image_free(&service->money_strip);
    for (size_t i = 0; i < 5; i++) fd2_image_free(&service->scroll_arrows[i]);
    for (size_t i = 0; i < 9; i++) fd2_image_free(&service->animation_frames[i]);
    for (size_t i = 0; i < 4; i++) fd2_image_free(&service->preview_labels[i]);
    for (size_t i = 0; i < 8; i++) fd2_image_free(&service->icons[i]);
    for (size_t i = 0; i < 4; i++) fd2_image_free(&service->portraits[i]);
    memset(service, 0, sizeof(*service));
}

int fd2_field_prepare_assets_open_service(fd2_field_prepare_assets *a,
        const fd2_archive *fdother, int selector) {
    if (!a || !a->ready || !fdother ||
        (selector != 1 && selector != 3 && selector != 4 && selector != 5)) return -1;
    fd2_field_prepare_service_assets shadow = {0};
    size_t resource = k_prepare_town_service_entries[selector];
    if (resource == 255u ||
        service_frame(&shadow.background, fdother, resource, 0, 0) != 0 ||
        service_frame(&shadow.money_panel, fdother, resource, 1, 1) != 0 ||
        service_frame(&shadow.roster_page, fdother, resource, 16, 1) != 0 ||
        !image_size(&shadow.background, 320, 200) ||
        !image_size(&shadow.money_panel, 63, 15) ||
        !image_size(&shadow.roster_page, 310, 86)) goto fail;
    for (size_t i = 0; i < 8; i++)
        if (service_frame(&shadow.icons[i], fdother, resource, i + 3u, 2) != 0) goto fail;
    for (size_t i = 0; i < 4; i++)
        if (fd2_portrait_decode_frame(&shadow.portraits[i], &a->dato,
                k_prepare_town_portraits[selector], i) != 0 ||
                !image_size(&shadow.portraits[i], 80, 80)) goto fail;
    /* 1685c ->4ed0b：frame15是6x8 raw；18..22由2825b用LMI读取。 */
    if (service_frame(&shadow.price_icon, fdother, resource, 15, 3) != 0) goto fail;
    if (service_frame(&shadow.money_strip, fdother, resource, 2, 4) != 0) goto fail;
    for (size_t i = 0; i < 5; i++)
        if (service_frame(&shadow.scroll_arrows[i], fdother, resource,
                i < 4u ? 11u + i : 17u, 1) != 0) goto fail;
    if (selector != 4) {
        for (size_t i = 0; i < 4; i++)
            if (service_frame(&shadow.preview_labels[i], fdother, resource, 18u + i, 1) != 0) goto fail;
        if (service_frame(&shadow.preview_arrow, fdother, resource, 22, 1) != 0) goto fail;
    }
    const uint8_t *sheet; size_t sheet_size, count;
    if (fd2_archive_get(fdother, resource, &sheet, &sheet_size) != 0) goto fail;
    if (!memcmp(sheet, FD2_ARCHIVE_MAGIC, FD2_ARCHIVE_MAGIC_LEN)) {
        fd2_archive nested = {0};
        if (fd2_archive_open_mem(&nested, sheet, sheet_size) != 0) goto fail;
        count = nested.count; fd2_archive_close(&nested);
    } else count = read16(sheet + 4);
    if (count < 24u || count > 32u) goto fail;
    shadow.animation_count = count - 23u;
    for (size_t i = 0; i < shadow.animation_count; i++)
        if (service_frame(&shadow.animation_frames[i], fdother, resource, 23u + i, 0) != 0) goto fail;
    shadow.selector = selector; shadow.ready = 1;
    service_assets_close(&a->service); a->service = shadow;
    return 0;
fail:
    service_assets_close(&shadow);
    return -1;
}

int fd2_field_prepare_assets_bind_roster(fd2_field_prepare_assets *a,
        const fd2_save_manual_state *state) {
    if (!a || !a->ready || !state || state->unit_count > FD2_SAVE_MAX_UNITS) return -1;
    uint8_t ids[FD2_SAVE_MAX_UNITS]; size_t count = 0;
    for (size_t i = 0; i < state->unit_count; i++) {
        uint8_t id = state->unit_area[i * FD2_SAVE_UNIT_RECORD_SIZE + 7u];
        if ((size_t)id * 12u + 11u >= a->sprites.frame_count) return -1;
        size_t j = 0; while (j < count && ids[j] != id) j++;
        if (j == count) ids[count++] = id;
    }
    memcpy(a->sprite_cache_ids, ids, count); a->sprite_cache_count = count;
    a->sprite_cache_ready = 1;
    return 0;
}

void fd2_field_prepare_assets_close(fd2_field_prepare_assets *a) {
    if (!a) return;
    service_assets_close(&a->service);
    fd2_image_free(&a->town); fd2_image_free(&a->town_stage2); fd2_image_free(&a->town_panel);
    fd2_image_free(&a->town_type1);
    fd2_image_free(&a->hotel); fd2_image_free(&a->slots);
    for (size_t i = 0; i < 8; i++) fd2_image_free(&a->hotel_icons[i]);
    for (size_t i = 0; i < 5; i++) fd2_image_free(&a->hotel_scroll_arrows[i]);
    for (size_t i = 0; i < 4; i++) {
        fd2_image_free(&a->hotel_portraits[i]); fd2_image_free(&a->depart_portraits[i]);
    }
    fd2_field_command_assets_close(&a->commands);
    fd2_field_info_assets_close(&a->info);
    fd2_map_sprite_bank_close(&a->sprites);
    fd2_text_entry_close(&a->text);
    fd2_archive_close(&a->text_archive); fd2_archive_close(&a->dato);
    memset(a, 0, sizeof(*a));
}

int fd2_field_prepare_assets_open(fd2_field_prepare_assets *a, const fd2_archive *fdother) {
    if (!a || !fdother) return -1;
    memset(a, 0, sizeof(*a));
    const uint8_t *panel; size_t panel_size;
    if (fd2_image_decode_entry(&a->town, fdother, 11) != 0 ||
        fd2_archive_get(fdother, 10, &panel, &panel_size) != 0 ||
        fd2_lmi_decode_image(&a->town_panel, panel, panel_size) != 0 ||
        hotel_frame(&a->hotel, fdother, 0, 0) != 0 || hotel_frame(&a->slots, fdother, 16, 1) != 0 ||
        !image_size(&a->town, 320, 200) || !image_size(&a->town_panel, 62, 26) ||
        !image_size(&a->hotel, 320, 200) || !image_size(&a->slots, 310, 86) ||
        fd2_archive_open(&a->text_archive, fd2_asset_path(FD2_FDTXT)) != 0 ||
        fd2_archive_open(&a->dato, fd2_asset_path(FD2_DATO)) != 0 ||
        fd2_text_entry_open_entry(&a->text, &a->text_archive, 0) != 0 ||
        fd2_font_open_fdother(&a->font, fdother, 4) != 0 ||
        fd2_map_sprite_bank_open(&a->sprites, fd2_asset_path(FD2_FDICON)) != 0 ||
        fd2_field_info_assets_open(&a->info, fdother) != 0 ||
        fd2_field_command_assets_open(&a->commands, fdother) != 0 ||
        fd2_scene_field_message_validate(fdother) != 0) goto fail;
    for (size_t i = 0; i < 8; i++)
        if (hotel_frame(&a->hotel_icons[i], fdother, i + 3u, 2) != 0) goto fail;
    for (size_t i = 0; i < 5; i++)
        if (hotel_frame(&a->hotel_scroll_arrows[i],fdother,i<4u ? i+11u:17u,1)!=0 ||
            !image_size(&a->hotel_scroll_arrows[i],8,9)) goto fail;
    for (size_t i = 0; i < 4; i++)
        if (fd2_portrait_decode_frame(&a->hotel_portraits[i], &a->dato, 129, i) != 0 ||
            fd2_portrait_decode_frame(&a->depart_portraits[i], &a->dato, 75, i) != 0 ||
            !image_size(&a->hotel_portraits[i], 80, 80) ||
            !image_size(&a->depart_portraits[i], 80, 80)) goto fail;
    a->ready = 1;
    return 0;
fail:
    fd2_field_prepare_assets_close(a);
    return -1;
}

/* 26152/265ec：准备能力独立于战场handler；NoTown先于普通31byte行。 */
static int prepare_is_notown(size_t stage) {
    return fd2_field_prepare_stage_is_notown(stage);
}
static int prepare_stage_valid(size_t stage) {
    return fd2_field_prepare_stage_is_valid(stage);
}
static int town_type(size_t stage) {
    const uint8_t *row = fd2_field_stage_prepare_record_get(stage);
    return !prepare_is_notown(stage) && row && row[0]<=2u ? row[0] : -1;
}

static int prepare_town(fd2_field_prepare_assets *a, const fd2_archive *fdother, size_t stage) {
    if (!a || !a->ready || !fdother) return -1;
    if (prepare_is_notown(stage)) return 0;
    int type = town_type(stage);
    if (type == 0) return image_size(&a->town, 320, 200) ? 0 : -1;
    if (type != 1 && type != 2) return -1;
    fd2_image *target=type==1 ? &a->town_type1:&a->town_stage2;
    if (target->pixels) return image_size(target, 320, 200) ? 0 : -1;
    fd2_image shadow = {0};
    if (fd2_image_decode_entry(&shadow, fdother, k_prepare_town_background_entries[type]) != 0 || !image_size(&shadow, 320, 200)) {
        fd2_image_free(&shadow); return -1;
    }
    *target = shadow;
    return 0;
}

/* 15f84：片段展开复用战场纯能力；-3等待由冷流程owner处理，纯页不得吞掉。 */
static int text_draw_parameters(fd2_vga *vga, const fd2_field_prepare_assets *a,
        size_t fragment, int x, int y, uint8_t fg, int bg,
        const fd2_text_parameters *parameters) {
    int origin = x; fd2_text_expanded expanded;
    if (!a->font.glyphs || a->font.glyph_count > a->font.size / 32u ||
        fd2_text_expand(&a->text, a->font.glyph_count, parameters, fragment, &expanded) != 0) return -1;
    for (size_t i = 0; i < expanded.count; i++) {
        uint16_t token = expanded.tokens[i];
        if (token == 0xfffeu) { y += 19; x = origin; continue; }
        if (token == 0xfffdu || x < 0 || x + 16 > VGA_W || y < 0 || y + 17 > VGA_H) return -1;
        if (token == FD2_TEXT_SAFE_MINUS) {
            const fd2_image *minus = &a->info.signs[1];
            if (!minus->pixels || minus->width < 1 || minus->width > 16 ||
                minus->height < 1 || minus->height > 16) return -1;
            fd2_map_sprite_blit(vga, minus, x, y, 0);
        } else fd2_font_draw_glyph(vga, &a->font, token, x, y, fg, 76, bg);
        x += 16;
    }
    return 0;
}

static int text_draw(fd2_vga *vga, const fd2_field_prepare_assets *a, size_t fragment,
        int x, int y, uint8_t fg, int bg, uint32_t number) {
    fd2_text_parameters parameters = {number, SIZE_MAX, SIZE_MAX};
    return text_draw_parameters(vga, a, fragment, x, y, fg, bg, &parameters);
}

static fd2_vga *new_frame(const fd2_vga *source) {
    fd2_vga *frame = calloc(1, sizeof(*frame));
    if (frame && source) memcpy(frame->video.framebuffer, source->video.framebuffer, VGA_W * VGA_H);
    return frame;
}
static int finish_frame(fd2_vga *vga, fd2_vga *frame, int result) {
    if (result == 0) memcpy(vga->video.framebuffer, frame->video.framebuffer, VGA_W * VGA_H);
    free(frame); return result;
}

/* 26152 在进城时一次性装入底图。酒店跨关 Load 后，265ec 仍复制该底图，
 * 只按当前关号重新查标记坐标。下一次进入准备流程才换底图。 */
static int draw_town_on_entry_background(fd2_vga *vga, const fd2_field_prepare_assets *a,
        const fd2_save_manual_state *state, int selected, unsigned phase, size_t entry_stage) {
    if (!vga || !a || !a->ready || !state ||
        state->unit_count > FD2_SAVE_MAX_UNITS || selected < 0 || selected > 5 || phase > 3 ||
        !image_size(&a->town_panel, 62, 26)) return -1;
    int type = town_type(state->stage_id);
    int background = town_type(entry_stage);
    if (type < 0 || type > 2 || background < 0 || background > 2) return -1;
    const fd2_image *town = background == 0 ? &a->town : background == 1 ? &a->town_type1 : &a->town_stage2;
    const uint8_t *x=k_prepare_town_x[type],*y=k_prepare_town_y[type];
    if (!image_size(town, 320, 200)) return -1;
    if (state->unit_count && (size_t)state->unit_area[7] >= a->sprites.frame_count / 12u) return -1;
    fd2_vga *frame = new_frame(NULL); if (!frame) return -1;
    for (size_t row = 0; row < 192; row++)
        memcpy(frame->video.framebuffer + (row + 4u) * VGA_STRIDE + 4,
               town->pixels + row * VGA_STRIDE, 312);
    fd2_map_sprite_blit(frame, &a->town_panel, 248, 166, -1);
    int result = text_draw(frame, a, (size_t)selected + 495u, 256, 172, 205, 74, 0);
    if (state->unit_count) fd2_map_sprite_blit_frame(frame, &a->sprites,
        (size_t)state->unit_area[7] * 12u + (phase == 3 ? 1u : phase), x[selected] + 4, y[selected] + 4, 0);
    if(!result && vga->field_page) {
        /* field_town_view_render @0x265ec（原sub_265EC）：同一App页的
         * 已定义320x200底，再叠panel/text/marker；padding原来源另账。 */
        result=fd2_field_page_write(vga->field_page,72,72,320,200,
            town->pixels,320u*200u,320);
        if(!result)result=fd2_field_page_write(vga->field_page,72,72,312,192,
            frame->video.framebuffer+4u*320u+4u,64000u-(4u*320u+4u),320);
        if(!result)result=fd2_field_page_project(vga->field_page,72,72,
            vga->video.framebuffer,sizeof(vga->video.framebuffer));
        free(frame);return result;
    }
    return finish_frame(vga, frame, result);
}

int fd2_field_prepare_draw_town(fd2_vga *vga, const fd2_field_prepare_assets *a,
        const fd2_save_manual_state *state, int selected, unsigned phase) {
    if (!state) return -1;
    return draw_town_on_entry_background(vga, a, state, selected, phase, state->stage_id);
}

int fd2_field_prepare_draw_hotel(fd2_vga *vga, const fd2_field_prepare_assets *a,
        const fd2_archive *fdother, int selected, unsigned highlight, unsigned portrait, size_t fragment) {
    if (!vga || !a || !a->ready || !fdother || selected < -1 || selected > 3 ||
        highlight > 1 || portrait > 3 || !image_size(&a->hotel, 320, 200) ||
        !image_size(&a->hotel_portraits[portrait], 80, 80)) return -1;
    fd2_vga *frame = new_frame(NULL); if (!frame) return -1;
    fd2_map_sprite_blit(frame, &a->hotel, 0, 0, 0);
    /* special portrait不在bottom slide复制区；16559实际forward(107,5)。 */
    fd2_map_sprite_blit(frame, &a->hotel_portraits[portrait], 107, 5, -1);
    int result = fd2_scene_field_message_box(frame, fdother);
    if (result == 0) result = text_draw(frame, a, fragment, 12, 119, 205, 74, 0);
    if (result == 0 && selected >= 0) {
        for (int row = 169; row < 189; row++) memset(frame->video.framebuffer + row * VGA_STRIDE + 201, 74, 104);
        for (int i = 0; i < 4; i++) {
            size_t index = (size_t)i * 2u + (i == selected && highlight ? 1u : 0u);
            if (!image_size(&a->hotel_icons[index], 24, 20)) { result = -1; break; }
            fd2_map_sprite_blit(frame, &a->hotel_icons[index], 201 + i * 26, 169, 0);
        }
    }
    return finish_frame(vga, frame, result);
}

int fd2_field_prepare_draw_service(fd2_vga *vga, const fd2_field_prepare_assets *a,
        const fd2_archive *fdother, const fd2_save_manual_state *state,
        int selected, unsigned highlight, unsigned portrait, size_t fragment) {
    if (!vga || !a || !a->ready || !fdother || !state ||
        state->unit_count > FD2_SAVE_MAX_UNITS || !a->service.ready ||
        (a->service.selector != 1 && a->service.selector != 3 &&
         a->service.selector != 4 && a->service.selector != 5) ||
        selected < -1 || selected > 3 || highlight > 1u || portrait > 3u ||
        !image_size(&a->service.background, 320, 200) ||
        !image_size(&a->service.money_panel, 63, 15) ||
        !image_size(&a->service.portraits[portrait], 80, 80)) return -1;
    fd2_vga *frame = new_frame(NULL); if (!frame) return -1;
    fd2_map_sprite_blit(frame, &a->service.background, 0, 0, 0);
    fd2_map_sprite_blit(frame, &a->service.money_panel, 5, 95, -1);
    /* 279bc/29daa ->187d6：signed负值画0，至少8位，超过8位取前8。
     * 这只是末态数字；26a7a/26b91的金额滚动另由服务流程消费。 */
    char digits[11];
    unsigned value = state->gold_or_flags <= INT32_MAX ? state->gold_or_flags : 0u;
    (void)snprintf(digits, sizeof(digits), "%08u", value);
    for (size_t i = 0; i < 8; i++)
        fd2_map_sprite_blit(frame, &a->info.digits[0][digits[i] - '0'], 16 + (int)i * 6, 99, 0);
    unsigned origin = fd2_portrait_notice_origin(k_prepare_town_portraits[a->service.selector]);
    fd2_map_sprite_blit(frame, &a->service.portraits[portrait], (int)(origin % VGA_STRIDE), (int)(origin / VGA_STRIDE), -1);
    int result = fd2_scene_field_message_box(frame, fdother);
    if (!result) result = text_draw(frame, a, fragment, 12, 119, 205, 74, 0);
    if (!result && selected >= 0) {
        for (int row = 169; row < 189; row++) memset(frame->video.framebuffer + row * VGA_STRIDE + 201, 74, 104);
        for (int i = 0; i < 4; i++) {
            size_t index = (size_t)i * 2u + (i == selected && highlight ? 1u : 0u);
            if (!image_size(&a->service.icons[index], 24, 20)) { result = -1; break; }
            fd2_map_sprite_blit(frame, &a->service.icons[index], 201 + i * 26, 169, 0);
        }
    }
    return finish_frame(vga, frame, result);
}

int fd2_field_prepare_draw_slots(fd2_vga *vga, const fd2_field_prepare_assets *a,
        const fd2_save_file *save, int selected) {
    if (!vga || !a || !a->ready || !save || selected < 0 || selected >= (int)FD2_SAVE_SLOT_COUNT ||
        !image_size(&a->slots, 310, 86) || fd2_save_validate_plain(save->data, save->size) != 0) return -1;
    fd2_vga *frame = new_frame(vga); if (!frame) return -1;
    fd2_map_sprite_blit(frame, &a->slots, 5, 112, -1);
    int result = 0;
    for (size_t i = 0; result == 0 && i < FD2_SAVE_SLOT_COUNT; i++) {
        fd2_save_manual_slot slot;
        if (fd2_save_file_get_manual_slot_raw(save, i, &slot) != 0) { result = -1; break; }
        int row = 119 + (int)i * 19; uint8_t fg = (int)i == selected ? 201 : 205;
        result = text_draw(frame, a, 549, 10, row, fg, -1, (uint32_t)i + 1u);
        if (result == 0 && slot.meta[0] == 0xffu) result = text_draw(frame, a, 514, 88, row, fg, -1, 0);
        else if (result == 0) {
            result = text_draw(frame, a, 514u + slot.meta[0], 40, row, fg, -1, 0);
            if (result == 0) result = text_draw(frame, a, 550u + slot.meta[0], 130, row, fg, -1, 0);
        }
    }
    return finish_frame(vga, frame, result);
}

/* 27d33只在开页caller画FDOTHER13 frame16；2810b/27079 mode3共用
 * 当前页sprite/name叶，不能借酒店wrapper换回普通透明sprite或重贴底板。 */
int fd2_field_prepare_draw_roster(fd2_vga *vga,const fd2_field_prepare_assets *a,
        const fd2_save_manual_state *state,int selected,size_t first,unsigned phase) {
    return fd2_field_prepare_draw_members(vga,a,state,first,selected,phase);
}

typedef struct {
    /* 原prepare UI的临时选择/图游标与视觉资源，不复制真实roster/资金/RNG。 */
    int selector, selected_command, product_index, product_first;
    uint8_t stock[12], candidates[FD2_SAVE_MAX_UNITS], visible_items[8];
    uint8_t selection[FD2_SAVE_MAX_UNITS - 1u];
    size_t stock_count, candidate_count, item_count, first;
    size_t product_arrow_count; /* 0x53f5e 只影响商品页箭头，选格边界仍取 stock_count。 */
    int member, receiver, raw_slot, member_kind, item_kind, cursor;
    uint8_t product_id, captured_item, required_text;
    uint32_t price, previous_money;
    size_t quota;
    fd2_field_prepare_promotion promotion;
    unsigned growth_index, growth_line;
    uint16_t growth_delta;
    int notown_mode, done, result, host_quit, irreversible, running;
    uint64_t input_epoch;
    uint8_t *page_background, *town_background;
    int town_background_type;
    fd2_vga *page;
    fd2_image notice_portraits[4], selection_label, selection_cursor;
    const fd2_image *active_portraits; /* 借service assets，或本结构的notice图。 */
    unsigned notice_origin;
    int notice_open, page_kind, picker_mode, equipment_selected;
    fd2_image equipment_portraits[4];
    const fd2_image *equipment_previous_portraits;
    unsigned equipment_previous_origin;
    fd2_archive promotion_backgrounds, promotion_figani;
    fd2_prepare_promotion *promotion_visual;
} prepare_service;

typedef struct {
    fd2_vga *vga;
    const fd2_archive *fdother;
    fd2_field_prepare_assets *assets;
    fd2_field_play_context *context;
    fd2_field_audio *audio;
    const char *save_path;
    int menu_selected; /* -1非hotel四图标等待，不是持久owner。 */
    size_t roster_first;
    int roster_selected;
    prepare_service service;
} prepare_ui;

static int quit(prepare_ui *ui) { return fd2_input_take_quit(&ui->vga->input); }
static int prepare_clear_keys(prepare_ui *ui) {
    fd2_input_clear_keys(&ui->vga->input);
    return quit(ui) ? 1 : 0;
}
/* 音频同步可完成SOURCE并产生终端首错；只在同一UI owner边界拦住后缀。 */
static int prepare_owner_failed(const prepare_ui *ui) {
    return fd2_bios_clock_error()<0 || fd2_vga_output_error(ui ? ui->vga:NULL)<0;
}
static int sound_loop(prepare_ui *ui,size_t sample,int loop_count) {
    if(prepare_owner_failed(ui))return -1;
    if(loop_count<1 || loop_count>3)return -1;
    if (ui->context->has_preparation && !ui->context->preparation.options[3]) return 0;
    if (!ui->audio || !ui->audio->player) return 0;
    if (!ui->audio->ui_bank) return -1;
    int result=fd2_pcm_play_replace(ui->audio->player, ui->audio->ui_bank, sample, loop_count, FD2_GAME_SFX_DEFAULT_GAIN);
    return prepare_owner_failed(ui)?-1:result;
}
static int sound(prepare_ui *ui,size_t sample){return sound_loop(ui,sample,1);}
/* 2af28切换同伴用secondary7，紧接右移primary0，不能在同一voice互相替掉。 */
static int prepare_service_selection_sound(prepare_ui *ui,size_t sample,int secondary) {
    if(prepare_owner_failed(ui))return -1;
    if(!secondary)return sound(ui,sample);
    if(ui->context->has_preparation && !ui->context->preparation.options[3])return 0;
    if(!ui->audio || !ui->audio->secondary_player)return 0;
    if(!ui->audio->ui_bank)return -1;
    int result=fd2_pcm_play_replace(ui->audio->secondary_player,ui->audio->ui_bank,
        sample,1,FD2_GAME_SFX_DEFAULT_GAIN);
    return prepare_owner_failed(ui)?-1:result;
}
static int sync_context_options(prepare_ui *ui) {
    if(prepare_owner_failed(ui))return -1;
    if (ui->context->has_preparation) {
        ui->context->music_enabled = ui->context->preparation.options[2];
        ui->context->sfx_enabled = ui->context->preparation.options[3];
        ui->context->camera_option=ui->context->preparation.options[0];
        ui->context->effect_option=ui->context->preparation.options[1];
        if (ui->context->bgm && fd2_bgm_set_music_enabled(ui->context->bgm,
                ui->context->preparation.options[2] != 0, 0) != 0) return -1;
        if(prepare_owner_failed(ui))return -1;
        if (ui->audio && ui->audio->player && fd2_pcm_player_available(ui->audio->player) && fd2_pcm_player_set_enabled(ui->audio->player,
                ui->context->preparation.options[3] != 0) != 0) return -1;
        if(prepare_owner_failed(ui))return -1;
        if (ui->audio && ui->audio->secondary_player && fd2_pcm_player_available(ui->audio->secondary_player) && fd2_pcm_player_set_enabled(ui->audio->secondary_player,
                ui->context->preparation.options[3] != 0) != 0) return -1;
        if(prepare_owner_failed(ui))return -1;
    }
    return 0;
}
static int music(prepare_ui *ui, int track, const char *reason) {
    if (sync_context_options(ui) != 0) return -1;
    size_t stage = ui->context->has_preparation ? ui->context->preparation.stage_id : 1u;
    return fd2_field_play_request_music(ui->vga,ui->context, stage, track, reason);
}
/* 18409/1839b/1974c/19953等有限拷贝只提交，不增加H16ms。 */
static int present_copy(prepare_ui *ui) {
    if(prepare_owner_failed(ui))return -1;
    if (quit(ui)) return 1;
    fd2_vga_upload_current_frame(ui->vga);
    if(prepare_owner_failed(ui))return -1;
    return quit(ui) ? 1 : 0;
}
/* H16ms仅归本次空等；vga中的外来持帧字段始终归还，不按数值猜owner。 */
static void prepare_host_release(prepare_ui *ui,uint64_t *deadline) { (void)ui;*deadline=0; }
static int prepare_host_present(prepare_ui *ui,uint64_t *deadline) {
    if((fd2_bios_clock_error()<0 || fd2_vga_output_error(ui ? ui->vga:NULL)<0))return -1;
    if(quit(ui))return 1;
    uint64_t foreign_deadline=ui->vga->video.frame_deadline_ns;
    uint64_t foreign_interval=ui->vga->video.frame_interval_ns;
    ui->vga->video.frame_deadline_ns=*deadline;
    ui->vga->video.frame_interval_ns=*deadline ? UINT64_C(16000000):0;
    int status=fd2_vga_present_timed(ui->vga,16);
    *deadline=ui->vga->video.frame_deadline_ns;
    ui->vga->video.frame_deadline_ns=foreign_deadline;
    ui->vga->video.frame_interval_ns=foreign_interval;
    if(status<0)return -1;
    return quit(ui)?1:0;
}
static int prepare_host_stop(prepare_ui *ui,uint64_t *deadline,int result) {
    prepare_host_release(ui,deadline);return result;
}

/* 26eda/16c57均借App共享RNG；这里只恢复已证输入等待和blink，不把
 * SDL 16ms主机采样称作BIOS tick逐时刻一致。标题slot读取不耗等待RNG。 */
/* field_prepare_picker_tick_draw @0x27079（原sub_27079）：所有mode均推进
 * App的53F72；53F52另由城镇四tick与26eda二tick共享，不借画像倒计时。 */
static void prepare_picker_phase_advance(fd2_vga *vga) {
    if (++vga->prepare_highlight_phase==4u) vga->prepare_highlight_phase=0;
    if (vga->prepare_highlight_phase&1u) ++vga->prepare_sprite_phase;
    if (vga->prepare_sprite_phase==4u) vga->prepare_sprite_phase=0;
}
/* field_prepare_picker_tick_draw @0x27079（原sub_27079）：mode1/2/3
 * 的同一8x9 LMI箭头合同；数据仍各归酒店/服务资源owner。 */
static int prepare_draw_arrows(fd2_vga *vga,const fd2_image arrows[5],
        int above,int below,unsigned phase) {
    if(!vga || !arrows || phase>3u)return -1;
    size_t up=above ? phase/2u:4u,down=below ? 2u+phase/2u:4u;
    if(!image_size(&arrows[up],8,9))return -1;
    fd2_map_sprite_blit(vga,&arrows[up],298,120,-1);
    if(!image_size(&arrows[down],8,9))return -1;
    fd2_map_sprite_blit(vga,&arrows[down],298,181,-1);return 0;
}
static int prepare_picker_arrows(fd2_vga *vga,const fd2_image arrows[5],
        size_t count,size_t first,size_t visible,unsigned phase) {
    if(!count || first>=count || !visible)return -1;
    return prepare_draw_arrows(vga,arrows,first!=0,count-first>visible,phase);
}
/* 27816/278e7：仅(10,115)284x80搬移；6+6+6+8的最终组合等于
 * 同窗26px搬移并以73填26行，窗外/画像/箭头不动。无IO的小步复用。 */
static int prepare_picker_shift_rows(uint8_t *frame,int down,int delta) {
    if(!frame || (down!=0 && down!=1) || delta<=0 || delta>80)return -1;
    if(down) {
        for(int row=0;row<80-delta;row++)memmove(frame+(115+row)*320+10,frame+(115+row+delta)*320+10,284);
        for(int row=80-delta;row<80;row++)memset(frame+(115+row)*320+10,73,284);
    } else {
        for(int row=79-delta;row>=0;row--)memmove(frame+(115+row+delta)*320+10,frame+(115+row)*320+10,284);
        for(int row=0;row<delta;row++)memset(frame+(115+row)*320+10,73,284);
    }
    return 0;
}
static int prepare_service_scroll_rows(prepare_ui *ui,const uint8_t *before,const uint8_t *after,int down);
static int prepare_hotel_picker_draw(prepare_ui *ui,int initial) {
    if(ui->menu_selected>=0) {
        if(ui->menu_selected>=4)return -1;
        int selected=ui->menu_selected;
        fd2_map_sprite_blit(ui->vga,&ui->assets->hotel_icons[2*selected+
            ui->vga->prepare_highlight_phase/2u],201+26*selected,169,0);
        if(initial)for(int i=0;i<4;i++)
            fd2_map_sprite_blit(ui->vga,&ui->assets->hotel_icons[2*i+
                (i==selected ? ui->vga->prepare_highlight_phase/2u:0u)],201+26*i,169,0);
    }
    if(ui->roster_selected>=0) {
        if(fd2_field_prepare_draw_roster(ui->vga,ui->assets,&ui->context->preparation,
                ui->roster_selected,ui->roster_first,ui->vga->prepare_sprite_phase)!=0)return -1;
        return prepare_picker_arrows(ui->vga,ui->assets->hotel_scroll_arrows,
            ui->context->preparation.unit_count,ui->roster_first,6,ui->vga->prepare_highlight_phase);
    }
    return 0;
}
typedef struct { int32_t last; int countdown, portrait, initialized; } prepare_wait;
static int read_key_state(prepare_ui *ui, fd2_input_event *event, int wait_rng,
        int hotel_portrait, prepare_wait *state) {
    if((fd2_bios_clock_error()<0 || fd2_vga_output_error(ui ? ui->vga:NULL)<0))return -1;
    uint64_t host_deadline=0;
    if (quit(ui)) return 1;
    if (!state->initialized) {
        if(prepare_clock_tick(ui->vga,&state->last)<0)return -1;
        state->portrait = 0;
        state->countdown = !wait_rng ? 0 : wait_rng == 2 ?
            (int)(fd2_field_rng_next(&ui->context->rng) % 50u) + 8 :
            (int)(fd2_field_rng_next(&ui->context->rng) % 30u) + 2;
        if (wait_rng==2) {
            ui->vga->prepare_highlight_phase=2;
            if(prepare_hotel_picker_draw(ui,1)!=0)return -1;
        }
        state->initialized = 1;
    }
    for (;;) {
        if (quit(ui)) return prepare_host_stop(ui,&host_deadline,1);
        if (wait_rng != 2 && fd2_input_take_key(&ui->vga->input, event)) {
            return prepare_host_stop(ui,&host_deadline,0);
        }
        /* 16c57的空等轮有4e31c；26eda picker及29bcb直读分支均无此叶。 */
        if (wait_rng == 1 && fd2_field_water_tick_live(ui->vga) < 0)
            return prepare_host_stop(ui,&host_deadline,-1);
        int32_t tick=0;if(wait_rng && prepare_clock_tick(ui->vga,&tick)<0)return prepare_host_stop(ui,&host_deadline,-1);
        if (wait_rng && (tick - state->last >= 2 || (wait_rng == 2 && tick < state->last))) {
            /* 26eda先27079重画picker，再处理portrait；16c57也在
             * portrait0恢复后才抽重开眼RNG。失败不越过尚未到达的抽样。 */
            if (wait_rng==2) {
                prepare_picker_phase_advance(ui->vga);
                if(prepare_hotel_picker_draw(ui,0)!=0)return prepare_host_stop(ui,&host_deadline,-1);
            }
            if (state->portrait == 3) {
                if (hotel_portrait) fd2_map_sprite_blit(ui->vga,
                    &ui->assets->hotel_portraits[0],107,5,-1);
                state->countdown = (int)(fd2_field_rng_next(&ui->context->rng) % 30u) + 2;
                state->portrait = 0;
            } else if (state->countdown-- == 0) {
                if (hotel_portrait) fd2_map_sprite_blit(ui->vga,
                    &ui->assets->hotel_portraits[3],107,5,-1);
                state->portrait = 3;
            }
            if(prepare_clock_tick(ui->vga,&state->last)<0)return prepare_host_stop(ui,&host_deadline,-1);
        }
        /* 26eda先执行一次tick门再check键；16c57先check键，二者不能合并。 */
        if (wait_rng == 2 && fd2_input_take_key(&ui->vga->input, event)) {
            return prepare_host_stop(ui,&host_deadline,0);
        }
        int presented=prepare_host_present(ui,&host_deadline);if(presented)return prepare_host_stop(ui,&host_deadline,presented);
#ifdef FD2SDL_TEST_REPLAY
        /* 26eda 和 16c57 实际等待按键的同一轮，保留菜单选择和名册首行。 */
        if (!replay_frame(SDL_GetTicksNS(), "prepare/%d/%d/%d/%zu", wait_rng, ui->menu_selected,
                          ui->roster_selected, ui->roster_first)) return prepare_host_stop(ui,&host_deadline,-1);
        fd2_input_poll_host_events(&ui->vga->input);
#endif
    }
}
static int read_key(prepare_ui *ui, fd2_input_event *event, int wait_rng, int hotel_portrait) {
    prepare_wait state = {0};
    return read_key_state(ui, event, wait_rng, hotel_portrait, &state);
}

static int confirm_key(fd2_input_key key) {
    return key == FD2_INPUT_KEY_ENTER || key == FD2_INPUT_KEY_SPACE || key == FD2_INPUT_KEY_KEYPAD_CONFIRM;
}
static int cancel_key(fd2_input_key key) {
    return key == FD2_INPUT_KEY_ESCAPE || key == FD2_INPUT_KEY_CANCEL;
}

static int bottom_slide(prepare_ui *ui, const uint8_t *background,
        const uint8_t *page, int opening) {
    if (sound(ui, opening ? 5u : 6u) != 0) return -1;
    int first = opening ? 5 : 1, last = opening ? 0 : 5, step = opening ? -1 : 1;
    for (int phase = first;; phase += step) {
        if (quit(ui)) return 1;
        memcpy(ui->vga->video.framebuffer, background, VGA_W * VGA_H);
        int y = 112 + phase * 13;
        int rows = 200 - y; if (rows > 86) rows = 86;
        for (int row = 0; row < rows; row++)
            memcpy(ui->vga->video.framebuffer + (y + row) * VGA_STRIDE + 5,
                   page + (112 + row) * VGA_STRIDE + 5, 310);
        {int copied=present_copy(ui);if(copied)return copied;}
        if (phase == last) break;
    }
    if (!opening) {
        memcpy(ui->vga->video.framebuffer, background, VGA_W * VGA_H);
        {int copied=present_copy(ui);if(copied)return copied;}
    }
    return 0;
}

static int notice(prepare_ui *ui, size_t fragment, int wait, int second_line) {
    /* 585/586/478/479/660的hotel bottom已开；不清掉上半店员画像。 */
    if (quit(ui)) return 1;
    int result = fd2_scene_field_message_box(ui->vga, ui->fdother);
    if (result == 0) result = text_draw(ui->vga, ui->assets, fragment,
        12, second_line ? 138 : 119, 205, 74, ui->context->message_number);
    if (result != 0) return -1;
    fd2_map_sprite_blit(ui->vga, &ui->assets->hotel_portraits[0], 107, 5, -1);
    {int copied=present_copy(ui);if(copied)return copied;}
    if (wait) { fd2_input_event event; return read_key(ui, &event, 1, 1); }
    return 0;
}

static int notice_ready(prepare_ui *ui, size_t fragment) {
    fd2_vga *checked = new_frame(NULL);
    if (!checked) return 0;
    int valid = text_draw(checked, ui->assets, fragment, 12, 119, 205, 74,
        ui->context->message_number) == 0;
    free(checked);
    return valid;
}

/* 已有服务确认仍借该唯一19953消费者；这些窄呈现/输入叶的定义在下方
 * service private header，普通键始终归同一input owner，真实read推进input_epoch。 */
static int prepare_service_take_key(prepare_ui *ui,fd2_input_event *event);
static int prepare_service_host_quit(prepare_ui *ui);
static int prepare_service_present(prepare_ui *ui,unsigned ms);
static int prepare_service_portrait(prepare_ui *ui,fd2_vga *dst,unsigned frame,int opening);
static int prepare_service_picker_draw(prepare_ui *ui);
static int prepare_service_picker_tick_draw(prepare_ui *ui);

typedef struct {
    prepare_ui *ui;
    fd2_vga *page;
    uint32_t counter;
    int depart,selected,blinking,result;
    int service;
    unsigned *port;
    uint64_t host_deadline;
} prepare_choice_scope;

/* 只释放此choice空等写入的H16ms；不得抹掉进入choice前的有源动画持帧。 */
static void prepare_choice_release(prepare_choice_scope *scope) {
    prepare_host_release(scope->ui,&scope->host_deadline);
}
static int prepare_choice_present(prepare_choice_scope *scope,int steady) {
    if((fd2_bios_clock_error()<0 || fd2_vga_output_error(scope && scope->ui ? scope->ui->vga:NULL)<0))return -1;
    prepare_ui *ui=scope->ui;
    if(!steady)prepare_choice_release(scope);
    int result=steady?prepare_host_present(ui,&scope->host_deadline):present_copy(ui);
    if(result<0)return -1;
    if(result>0 && scope->service)ui->service.host_quit=1;
    return result?3:0;
}
static int prepare_choice_draw(prepare_choice_scope *scope,int displacement,unsigned phase,int steady) {
    prepare_ui *ui=scope->ui;
    memcpy(ui->vga->video.framebuffer,scope->page->video.framebuffer,VGA_W*VGA_H);
    fd2_map_sprite_blit(ui->vga,&ui->assets->commands.frames[
        48u+(scope->selected==0 && phase/2u)],248-displacement,168,0);
    fd2_map_sprite_blit(ui->vga,&ui->assets->commands.frames[
        51u+(scope->selected==1 && phase/2u)],248+displacement,168,0);
    if (fd2_field_page_choice_bottom_write(ui->vga->field_page,ui->vga->video.framebuffer,
            sizeof(ui->vga->video.framebuffer))!=0 ||
        fd2_field_page_project(ui->vga->field_page,72,72,ui->vga->video.framebuffer,
            sizeof(ui->vga->video.framebuffer))!=0) return -1;
    return prepare_choice_present(scope,steady);
}
static int prepare_choice_step(fd2_field_choice_step step,int value,void *userdata) {
    prepare_choice_scope *scope=userdata;prepare_ui *ui=scope->ui;
    if (scope->service?prepare_service_host_quit(ui):quit(ui)) return 3;
    if (step==FD2_FIELD_CHOICE_BEGIN) {
        scope->selected=0;scope->blinking=0;
        scope->counter=fd2_field_rng_next(&ui->context->rng)%30u+2u;
    } else if (step==FD2_FIELD_CHOICE_DRAW || step==FD2_FIELD_CHOICE_STEADY)
        return prepare_choice_draw(scope,value,step==FD2_FIELD_CHOICE_STEADY?ui->vga->menu_highlight_phase:0,
            step==FD2_FIELD_CHOICE_STEADY);
    else if (step==FD2_FIELD_CHOICE_WAIT_KEY) {
#ifdef FD2SDL_TEST_REPLAY
        if (!fd2_input_has_any_key(&ui->vga->input)) {
            if (!replay_menu_frame(SDL_GetTicksNS(), "confirm", scope->selected, ui->context->rng.state)) return -1;
            fd2_input_poll_host_events(&ui->vga->input);
        }
#endif
        return fd2_input_has_any_key(&ui->vga->input)?1:0;
    }
    else if (step==FD2_FIELD_CHOICE_READ_KEY) {
        fd2_input_event event;
        if (!(scope->service?prepare_service_take_key(ui,&event):fd2_input_take_key(&ui->vga->input,&event))) return -1;
        prepare_choice_release(scope);
        if (event.key==FD2_INPUT_KEY_LEFT) scope->selected=0;
        else if (event.key==FD2_INPUT_KEY_RIGHT) scope->selected=1;
        else if (cancel_key(event.key)) {
            scope->result=2;if(scope->port)*scope->port=FD2_FLOW_CANCEL;return 2;
        } else if (confirm_key(event.key)) {
            scope->result=scope->selected?2:0;
            if(scope->port)*scope->port=scope->selected?FD2_FLOW_NO:FD2_FLOW_YES;
            return 1;
        }
    } else if (step==FD2_FIELD_CHOICE_TICK) {
        if (fd2_field_water_tick_live(ui->vga)<0) return -1;
        uint32_t comparison_anchor=ui->vga->menu_highlight_tick;
        uint16_t tick;if(prepare_clock_low(ui->vga,&tick)<0)return -1;
        int due=fd2_field_system_menu_highlight_tick(&ui->vga->menu_highlight_phase,
            &comparison_anchor,tick,1);
        if (due<0) return -1;
        /* 19b1e/19b49：先写phase，再重新读BIOS锚。 */
        if (due) {
            if(prepare_clock_bits(ui->vga,&ui->vga->menu_highlight_tick)<0)return -1;
            return 1;
        }
        return prepare_choice_present(scope,1);
    } else if (step==FD2_FIELD_CHOICE_BLINK) {
        if (!scope->blinking && scope->counter--!=0u) return 0;
        unsigned portrait=scope->blinking?0u:3u;
        if (scope->service) {
            if(prepare_service_portrait(ui,scope->page,portrait,0)!=0)return -1;
        } else if (scope->depart) {
            const fd2_image *image=&ui->assets->depart_portraits[portrait];
            for (int y=0;y<80;y++) for (int x=0;x<80;x++)
                scope->page->video.framebuffer[(115+y)*VGA_STRIDE+8+x]=image->pixels[y*80+79-x];
        } else fd2_map_sprite_blit(scope->page,&ui->assets->hotel_portraits[portrait],107,5,-1);
        /* 19be0：开眼画像完成后才抽下一倒计时，最后清blink。 */
        if (scope->blinking) {
            scope->counter=fd2_field_rng_next(&ui->context->rng)%30u+10u;
            scope->blinking=0;
        } else scope->blinking=1;
    } else if (step==FD2_FIELD_CHOICE_HAS_FIELD) return 0;
    else if (step==FD2_FIELD_CHOICE_FIELD_REDRAW) return -1; /* 准备已free53A51，只有0/1。 */
    else if (step==FD2_FIELD_CHOICE_SNAPSHOT)
        return fd2_field_page_choice_snapshot_write(ui->vga->field_page,
            scope->page->video.framebuffer,sizeof(scope->page->video.framebuffer));
    else if (step==FD2_FIELD_CHOICE_FINISH) {
        prepare_choice_release(scope);
        fd2_field_system_menu_highlight_finish(&ui->vga->menu_highlight_phase);
    }
    else return -1;
    return 0;
}

static int choice(prepare_ui *ui, int depart) {
    fd2_vga *page=new_frame(ui->vga);
    if (!page) return -1;
    int result=fd2_scene_field_message_box(page,ui->fdother);
    if (depart) {
        const fd2_image *portrait=&ui->assets->depart_portraits[0];
        for (int y=0;y<80;y++) for (int x=0;x<80;x++)
            page->video.framebuffer[(115+y)*VGA_STRIDE+8+x]=portrait->pixels[y*80+79-x];
    }
    if (!result) result=text_draw(page,ui->assets,depart?513u:415u,
        depart?95:12,119,205,74,ui->context->message_number);
    prepare_choice_scope scope={.ui=ui,.page=page,.depart=depart,.result=2};
    if (!result) {
        int played=fd2_field_choice_run(prepare_choice_step,&scope);
        prepare_choice_release(&scope);
        result=played>0?1:played<0?-1:scope.result;
        if (!played) {
            memcpy(ui->vga->video.framebuffer,page->video.framebuffer,VGA_W*VGA_H);
            fd2_vga_upload_current_frame(ui->vga);
            if(prepare_owner_failed(ui))result=-1;
        }
    }
    free(page);return result;
}

enum { PREPARE_SLOT_HOTEL, PREPARE_SLOT_TITLE, PREPARE_SLOT_NOTOWN_SAVE };

/* 26152 @2632f传0给2968d：NoTown的29bcb直接BIOS读键，且297f7
 * 跳过660/16c57反馈；酒店29300传1。调用来源由cold/manual入口给出，
 * 不按当前stage重建分支。返回0退出picker，2成功Load，1宿主退出，-1错。 */
static int slots_run(prepare_ui *ui, int save_mode, int consumer) {
    if ((consumer!=PREPARE_SLOT_HOTEL && consumer!=PREPARE_SLOT_TITLE && consumer!=PREPARE_SLOT_NOTOWN_SAVE) ||
        (consumer==PREPARE_SLOT_TITLE && save_mode) || (consumer==PREPARE_SLOT_NOTOWN_SAVE && !save_mode)) return -1;
    int title_mode=consumer==PREPARE_SLOT_TITLE;
    int hotel_wait=consumer==PREPARE_SLOT_HOTEL;
    fd2_save_file save = {0};
    /* 标题和旅馆读档均在缺档时显示四个空槽，只有确认保存才写盘。 */
    if (fd2_save_file_open_for_update(&save, ui->save_path) != 0) return -1;
    uint8_t *background = malloc(VGA_W * VGA_H);
    fd2_vga *page = new_frame(ui->vga);
    if (!background || !page) { free(background); free(page); fd2_save_file_close(&save); return -1; }
    memcpy(background, ui->vga->video.framebuffer, VGA_W * VGA_H);
    int selected = 0, result = -1;
    for (;;) {
        memcpy(page->video.framebuffer, background, VGA_W * VGA_H);
        if (fd2_field_prepare_draw_slots(page, ui->assets, &save, selected) != 0) { result = -1; break; }
        /* 29ab2明确逐行写53AE1，画完值4；纯绘制API自身不写它。 */
        ui->context->message_number = 4;
        result = bottom_slide(ui, background, page->video.framebuffer, 1);
        if (result != 0) break;
        for (;;) {
            fd2_input_event event;
            result = read_key(ui, &event, hotel_wait, hotel_wait);
            if (result != 0) break;
            if (event.key == FD2_INPUT_KEY_UP && selected > 0) selected--;
            else if (event.key == FD2_INPUT_KEY_DOWN && selected < 3) selected++;
            else if (cancel_key(event.key)) { result = 0; goto done; }
            else if (confirm_key(event.key)) break;
            else continue;
            if (sound(ui, 7) != 0) { result = -1; break; }
            memcpy(ui->vga->video.framebuffer, background, VGA_W * VGA_H);
            if (fd2_field_prepare_draw_slots(ui->vga, ui->assets, &save, selected) != 0) { result = -1; break; }
            memcpy(page->video.framebuffer, ui->vga->video.framebuffer, VGA_W * VGA_H);
            {int copied=present_copy(ui);if(copied){result=copied;break;}}
        }
        if (result != 0) break;
        if (save_mode) {
            if (hotel_wait && !notice_ready(ui, 660)) { result = -1; break; }
            /* field_manual_slot_save @0x2968d（原sub_2968D）在29bcb确认后
             * 先写完整SAV，297f7之后才26996收框。收框退出/失败不撤销写入，
             * 也不再次提交；酒店660资源仍在不可逆写入前预检。 */
            if (fd2_save_manual_state_save(ui->save_path, (size_t)selected,
                    &ui->context->preparation) != 0) { result = -1; break; }
            fd2_save_file_close(&save);
            if (fd2_save_file_open(&save, ui->save_path) != 0) { result = -1; break; }
            printf("prepare save: slot=%d stage=%u roster=%u\n", selected,
                ui->context->preparation.stage_id, ui->context->preparation.unit_count); fflush(stdout);
            result = bottom_slide(ui, background, page->video.framebuffer, 0);
            if (result != 0) break;
            if (quit(ui)) { result = 1; break; }
            if (hotel_wait) {
                result = notice(ui, 660, 1, 0);
                if (result != 0) break;
            }
            memcpy(ui->vga->video.framebuffer, background, VGA_W * VGA_H);
        } else {
            result = bottom_slide(ui, background, page->video.framebuffer, 0);
            if (result != 0) break;
            if (quit(ui)) { result = 1; break; }
            if (!fd2_save_file_slot_valid(&save, (size_t)selected)) {
                memcpy(ui->vga->video.framebuffer, background, VGA_W * VGA_H);
                continue;
            }
            fd2_save_manual_state loaded;
            if (fd2_save_manual_state_load(ui->save_path, (size_t)selected, &loaded) != 0) { result = -1; break; }
            if (fd2_field_game_validate_manual_state(&loaded) != 0 ||
                (!title_mode && prepare_is_notown(loaded.stage_id))) {
                if (title_mode) { result = -1; break; }
                result = notice(ui, 479, 1, 0);
                if (result != 0) break;
                memcpy(ui->vga->video.framebuffer, background, VGA_W * VGA_H);
                continue;
            }
            if (prepare_town(ui->assets, ui->fdother, loaded.stage_id) != 0) { result = -1; break; }
            if (!title_mode && !notice_ready(ui, 478)) { result = -1; break; }
            /* owner只在整场资源/数据预检成功且宿主未退出时交接。 */
            if (quit(ui)) { result = 1; break; }
            if(fd2_field_prepare_assets_bind_roster(ui->assets,&loaded)!=0){result=-1;break;}
            ui->context->preparation = loaded;
            ui->context->has_preparation = 1;
            /* field_manual_slot_load @0x2986f（原同名登记）只恢复flag；
             * 酒店13不重开/不变音量，未来cue立即服从新flag。 */
            if (sync_context_options(ui) != 0) { result = -1; break; }
            printf("prepare load: slot=%d stage=%u roster=%u title=%d\n", selected,
                loaded.stage_id, loaded.unit_count, title_mode); fflush(stdout);
#ifdef FD2SDL_TEST_REPLAY
            printf("loaded party %u %u %u %u %u ", (unsigned)loaded.gold_or_flags,
                   (unsigned)loaded.options[0], (unsigned)loaded.options[1],
                   (unsigned)loaded.options[2], (unsigned)loaded.options[3]);
            for (size_t i = 0; i < loaded.unit_count * 80u; ++i) printf("%02x", (unsigned)loaded.unit_area[i]);
            putchar('\n');
#endif
            if (!title_mode) { result = notice(ui, 478, 1, 0); if (result != 0) break; }
            result = 2; break;
        }
    }
done:
    if (result == 0) {
        int close = bottom_slide(ui, background, page->video.framebuffer, 0);
        if (close != 0) result = close;
    }
    free(page); free(background); fd2_save_file_close(&save);
    return result;
}

static int roster_step(int key, size_t count, int *selected, size_t *first) {
    if (!count || count > FD2_SAVE_MAX_UNITS || !selected || !first ||
        *selected < 0 || (size_t)*selected >= count || *first > (size_t)*selected ||
        (*first & 1u) || (size_t)*selected - *first >= 6u) return -1;
    int next = *selected;
    if (key == FD2_INPUT_KEY_LEFT && next > 0) next--;
    else if (key == FD2_INPUT_KEY_RIGHT && (size_t)(next + 1) < count) next++;
    else if (key == FD2_INPUT_KEY_UP && next >= 2) next -= 2;
    else if (key == FD2_INPUT_KEY_DOWN && (size_t)(next + 2) < count) next += 2;
    if ((size_t)next < *first) *first -= 2u;
    else if ((size_t)next - *first >= 6u) *first += 2u;
    *selected = next;
    return 0;
}

static void detail_bottom(uint8_t *dst, const uint8_t *page,
        const uint8_t *background, int phase) {
    memcpy(dst, background, VGA_W * VGA_H);
    for (int row = 7; row < 93; row++) memcpy(dst + row * VGA_STRIDE + 5,
        page + row * VGA_STRIDE + 5, 310);
    if (phase == 7) return;
    int y = 94 + phase * 16, rows = 200 - y; if (rows > 102) rows = 102;
    for (int row = 0; row < rows; row++) memcpy(dst + (y + row) * VGA_STRIDE + 5,
        page + (94 + row) * VGA_STRIDE + 5, 310);
}

static int prepare_service_wait_key(prepare_ui *ui,fd2_input_event *event,int mode);

/* 17e0b/17eef的12帧详情底页开合：with_sfx时每帧先播该phase音效，再合成
 * 并呈现。返回0成功，音效失败-1，呈现非0时原样返回（>0为宿主退出）。 */
static int prepare_detail_transition(prepare_ui *ui, const fd2_vga *page,
        const uint8_t *background, int opening, int with_sfx) {
    for (int step = 0; step < 12; step++) {
        int phase = opening ? 11 - step : step;
        int cue = with_sfx ? fd2_field_detail_sfx_for_phase(opening, phase) : -1;
        if (cue >= 0 && sound(ui, (size_t)cue) != 0) return -1;
        fd2_field_detail_transition_frame(ui->vga->video.framebuffer, page->video.framebuffer, background, phase);
        int copied = present_copy(ui);
        if (copied) return copied;
    }
    return 0;
}

static int member_detail(prepare_ui *ui, size_t index) {
    if (index >= ui->context->preparation.unit_count) return -1;
    fd2_field_unit unit;
    memcpy(&unit, ui->context->preparation.unit_area + index * sizeof(unit), sizeof(unit));
    uint8_t *background = malloc(VGA_W * VGA_H);
    fd2_vga *page = new_frame(ui->vga);
    fd2_image portraits[4] = {{0}};
    const fd2_image *previous_portraits=ui->service.active_portraits;
    unsigned previous_origin=ui->service.notice_origin;
    if (!background || !page) { free(background); free(page); return -1; }
    memcpy(background, ui->vga->video.framebuffer, VGA_W * VGA_H);
    int result = -1;
    if (!fd2_field_detail_upper_is_ready(&ui->assets->info,&ui->assets->font,&ui->assets->text,&unit) ||
        fd2_field_item_list_draw(page, &ui->assets->info, &ui->assets->font,
            &ui->assets->text, &unit, -1) != 0) goto done;
    for(size_t frame=0;frame<4u;frame++)
        if(fd2_portrait_decode_frame(&portraits[frame],&ui->assets->dato,unit.unit_id,frame)!=0 ||
            !image_size(&portraits[frame],80,80))goto done;
    size_t magic_count = fd2_field_unit_magic_list_build(&unit, NULL, 0);
    if (magic_count && fd2_field_magic_list_draw(page, &ui->assets->info,
        &ui->assets->font, &ui->assets->text, &unit, -1) != 0) goto done;
    if (fd2_field_detail_draw(page, &ui->assets->info, &ui->assets->font,
        &ui->assets->text, &unit, &portraits[0]) != 0) goto done;
    ui->service.active_portraits=portraits;ui->service.notice_origin=3208u;
    result = prepare_detail_transition(ui, page, background, 1, 1);
    if (result) goto done;
    /* 29620→17aed→17e0b：打开12帧后17ee8才4e381；flip/close不清队。 */
    result = prepare_clear_keys(ui);
    if (result) goto done;
    fd2_input_event event;
    result = prepare_service_wait_key(ui,&event,0);
    if (result != 0) goto done;
    if (magic_count) {
        if (sound(ui, 6) != 0) { result = -1; goto done; }
        for (int phase = 0; phase <= 7; phase++) {
            detail_bottom(ui->vga->video.framebuffer, page->video.framebuffer, background, phase);
            {int copied=present_copy(ui);if(copied){result=copied;goto done;}}
        }
        if (fd2_field_magic_list_draw(page, &ui->assets->info, &ui->assets->font,
            &ui->assets->text, &unit, -1) != 0 || sound(ui, 5) != 0) { result = -1; goto done; }
        for (int phase = 6; phase >= 0; phase--) {
            detail_bottom(ui->vga->video.framebuffer, page->video.framebuffer, background, phase);
            {int copied=present_copy(ui);if(copied){result=copied;goto done;}}
        }
        result = prepare_service_wait_key(ui,&event,0);
        if (result != 0) goto done;
    }
    result = prepare_detail_transition(ui, page, background, 0, 1);
    if (result) goto done;
    memcpy(ui->vga->video.framebuffer, background, VGA_W * VGA_H);
    result = present_copy(ui);
done:
    ui->service.active_portraits=previous_portraits;ui->service.notice_origin=previous_origin;
    free(page); free(background);
    for(size_t frame=0;frame<4u;frame++)fd2_image_free(&portraits[frame]);
    return result;
}

static int roster_run(prepare_ui *ui) {
    if (ui->context->preparation.unit_count == 0) return 0;
    uint8_t *background = malloc(VGA_W * VGA_H);
    fd2_vga *page = new_frame(ui->vga);
    if (!background || !page) { free(background); free(page); return -1; }
    memcpy(background, ui->vga->video.framebuffer, VGA_W * VGA_H);
    int result = -1;
    for (;;) {
        int selected = 0; size_t first = 0;
        memcpy(page->video.framebuffer, background, VGA_W * VGA_H);
        /* 27d33唯一初底；后续2810b/27079均在当前页上保留RLE孔。 */
        fd2_map_sprite_blit(page,&ui->assets->slots,5,112,-1);
        if (fd2_field_prepare_draw_roster(page, ui->assets, &ui->context->preparation,
                selected, first, ui->vga->prepare_sprite_phase) != 0) { result = -1; break; }
        result = bottom_slide(ui, background, page->video.framebuffer, 1);
        if (result != 0) break;
        for (;;) {
            fd2_input_event event;
            ui->roster_first = first; ui->roster_selected = selected;
            result = read_key(ui, &event, 2, 1);
            ui->roster_selected = -1;
            if (result != 0) goto done;
            if (cancel_key(event.key)) { result = 0; goto close; }
            if (confirm_key(event.key)) break;
            int old = selected;size_t previous_first=first;
            if (roster_step(event.key, ui->context->preparation.unit_count, &selected, &first) != 0) { result = -1; goto done; }
            if (old != selected && sound(ui, 0) != 0) { result = -1; goto done; }
            if(first!=previous_first) {
                uint8_t *before=malloc(VGA_W*VGA_H);if(!before){result=-1;goto done;}
                memcpy(before,ui->vga->video.framebuffer,VGA_W*VGA_H);
                memcpy(page->video.framebuffer,before,VGA_W*VGA_H);
                if(prepare_picker_shift_rows(page->video.framebuffer,first>previous_first,26)!=0 ||
                    fd2_field_prepare_draw_roster(page,ui->assets,&ui->context->preparation,
                        selected,first,ui->vga->prepare_sprite_phase)!=0) {free(before);result=-1;goto done;}
                result=prepare_service_scroll_rows(ui,before,page->video.framebuffer,first>previous_first);free(before);
                if(result)goto done;
            } else {
                if(fd2_field_prepare_draw_roster(ui->vga,ui->assets,&ui->context->preparation,
                        selected,first,ui->vga->prepare_sprite_phase)!=0){result=-1;goto done;}
                memcpy(page->video.framebuffer,ui->vga->video.framebuffer,VGA_W*VGA_H);
            }
            {int copied=present_copy(ui);if(copied){result=copied;goto done;}}
        }
        result = bottom_slide(ui, background, page->video.framebuffer, 0);
        if (result != 0) break;
        result = member_detail(ui, (size_t)selected);
        if (result != 0) break;
    }
    goto done;
close:
    result = bottom_slide(ui, background, page->video.framebuffer, 0);
done:
    free(page); free(background);
    return result;
}

static int hotel_menu_animation(prepare_ui *ui, int opening) {
    uint8_t *background = malloc(VGA_W * VGA_H);
    if (!background) return -1;
    memcpy(background, ui->vga->video.framebuffer, VGA_W * VGA_H);
    for (int row = 169; row < 189; row++) memset(background + row * VGA_STRIDE + 201, 74, 104);
    static const int offsets[4] = {-39, -13, 13, 39};
    int result = 0;
    for (int j = 0; j < 4; j++) {
        memcpy(ui->vga->video.framebuffer, background, VGA_W * VGA_H);
        for (int i = 0; i < 4; i++) fd2_map_sprite_blit(ui->vga,
            &ui->assets->hotel_icons[i * 2], 240 + offsets[i] / (opening ? 4 - j : j + 1), 169, 0);
        {int copied=present_copy(ui);if(copied){result=copied;break;}}
    }
    if (!opening && !result) {
        memcpy(ui->vga->video.framebuffer, background, VGA_W * VGA_H);
        result = present_copy(ui);
    }
    free(background);
    return result;
}

static int hotel_run(prepare_ui *ui) {
    if (fd2_field_prepare_draw_hotel(ui->vga, ui->assets, ui->fdother, -1, 0, 0, 585) != 0) return -1;
    int selected = 0, result = hotel_menu_animation(ui, 1);
    if (result != 0) return result;
    size_t fragment = 585;
    for (;;) {
        if (fd2_field_prepare_draw_hotel(ui->vga, ui->assets, ui->fdother,
                selected, 1, 0, fragment) != 0) return -1;
        {int copied=present_copy(ui);if(copied)return copied;}
        ui->menu_selected = selected;
        fd2_input_event event;
        result = read_key(ui, &event, 2, 1);
        ui->menu_selected = -1;
        if (result != 0) return result;
        if (event.key == FD2_INPUT_KEY_LEFT || event.key == FD2_INPUT_KEY_RIGHT) {
            selected = (selected + (event.key == FD2_INPUT_KEY_LEFT ? 3 : 1)) % 4;
            if (sound(ui, 0) != 0) return -1;
            continue;
        }
        if (!cancel_key(event.key) && !confirm_key(event.key)) continue;
        result = hotel_menu_animation(ui, 0);
        if (result != 0) return result;
        if (cancel_key(event.key)) return 0;
        if (selected == 0) result = roster_run(ui);
        else if (selected == 1 || selected == 2) result = slots_run(ui, selected == 1, PREPARE_SLOT_HOTEL);
        else {
            result = choice(ui, 0);
            if (result == 0) {
                if (text_draw(ui->vga, ui->assets, 416, 12, 138, 205, 74, ui->context->message_number) != 0) return -1;
                {int copied=present_copy(ui);if(copied)return copied;}
                if(fd2_animation_wait_ms(ui->vga,200)<0)return -1;
                if(quit(ui))return 1;
                return FD2_FIELD_PREPARE_LEAVE_GAME;
            }
            if (result == 2) result = 0;
        }
        if (result == 1 || result < 0) return result;
        fragment = 586;
        if (fd2_field_prepare_draw_hotel(ui->vga, ui->assets, ui->fdother, -1, 0, 0, fragment) != 0) return -1;
        result = hotel_menu_animation(ui, 1);
        if (result != 0) return result;
    }
}

#include "field_prepare_service_present.h"
#include "field_prepare_service_pick.h"
#include "field_prepare_service_flow.h"

/* 279bc/29daa/2af28只消费prepare领域有限图；每次真实输入重开损坏图预算。
 * UI资源全属本次调用，roster/资金/数字/RNG始终沿现App owner。 */
static int prepare_service_execute(prepare_ui *ui,const char *flow_id,
        const char *entry,int selector) {
    if((fd2_bios_clock_error()<0 || fd2_vga_output_error(ui ? ui->vga:NULL)<0))return -1;
    const fd2_static_flow *flow=fd2_static_flow_lookup("preparation",flow_id);
    int pc=flow && entry ? fd2_static_flow_label(flow,entry):flow ? flow->entry:-1;
    if(!flow || pc<0)return -1;
    memset(&ui->service,0,sizeof(ui->service));
    prepare_service *s=&ui->service;
    s->selector=selector;s->member=-1;s->receiver=-1;s->running=1;
    unsigned steps=0;uint64_t epoch=0;int result=-1;
    while(steps++<FD2_FLOW_STEP_BUDGET) {
        const fd2_static_flow_node *node=fd2_static_flow_at(flow,pc);
        if(!node)break;
        if((fd2_bios_clock_error()<0 || fd2_vga_output_error(ui ? ui->vga:NULL)<0))break;
        if(quit(ui)){s->host_quit=1;break;}
        unsigned port=FD2_FLOW_NEXT;
        int handled=prepare_service_domain(ui,node,&port);
        if(!handled)handled=prepare_service_pick(ui,node,&port);
        if(!handled)handled=prepare_service_ui(ui,node,&port);
        if(handled<0) {
            if(!s->host_quit)fprintf(stderr,u8"准备流程失败：%s/%s op=%s port=%u committed=%d\n",
                flow_id,node->id,node->op,port,s->irreversible);
            break;
        }
        if(!handled) {
            fprintf(stderr,u8"未知准备操作：%s/%s/%s\n",flow_id,node->id,node->op);break;
        }
        if(s->done){result=s->result;break;}
        if(s->input_epoch!=epoch){epoch=s->input_epoch;steps=0;}
        pc=fd2_static_flow_edge(flow,node,port);
        if(pc<0){fprintf(stderr,u8"准备流程缺少出口：%s/%s port=%u\n",flow_id,node->id,port);break;}
    }
    if((fd2_bios_clock_error()<0 || fd2_vga_output_error(ui ? ui->vga:NULL)<0))result=-1;
    else if(s->host_quit)result=-2;
    prepare_service_cleanup(ui,result>=0);
    s->running=0;
    return result;
}

int fd2_field_prepare_stage_supported(size_t stage) { return prepare_stage_valid(stage); }

fd2_field_prepare_result fd2_field_prepare_run(fd2_vga *vga, const fd2_archive *fdother,
        fd2_field_play_context *context, const char *save_path, fd2_field_audio *audio) {
    if((fd2_bios_clock_error()<0 || fd2_vga_output_error(vga)<0))return FD2_FIELD_PREPARE_ERROR;
    if (!vga || !fdother || !context || !context->initialized || !save_path ||
        !context->has_preparation ||
        !prepare_stage_valid(context->preparation.stage_id) ||
        context->preparation.unit_count > FD2_SAVE_MAX_UNITS) return FD2_FIELD_PREPARE_ERROR;
    if (fd2_input_take_quit(&vga->input)) return FD2_FIELD_PREPARE_HOST_QUIT;
    if (fd2_field_game_validate_manual_state(&context->preparation) != 0)
        return FD2_FIELD_PREPARE_ERROR;
    fd2_field_prepare_assets *assets = calloc(1, sizeof(*assets));
    if (!assets) return FD2_FIELD_PREPARE_ERROR;
    if (fd2_field_prepare_assets_open(assets, fdother) != 0) { free(assets); return FD2_FIELD_PREPARE_ERROR; }
    const size_t entry_stage = context->preparation.stage_id;
    if (prepare_town(assets, fdother, entry_stage) != 0 ||
        fd2_field_prepare_assets_bind_roster(assets,&context->preparation)!=0) {
        fd2_field_prepare_assets_close(assets); free(assets); return FD2_FIELD_PREPARE_ERROR;
    }
    prepare_ui ui = {vga, fdother, assets, context, audio, save_path, -1, 0, -1, {0}};
    uint64_t host_deadline=0;
    fd2_field_prepare_result result = FD2_FIELD_PREPARE_ERROR;
    if(prepare_is_notown(context->preparation.stage_id)) {
        int subresult=prepare_service_execute(&ui,"deployment","notown.mode",2);
        result=subresult==1 ? FD2_FIELD_PREPARE_DEPART:subresult==-2 ?
            FD2_FIELD_PREPARE_HOST_QUIT:FD2_FIELD_PREPARE_ERROR;
        goto done;
    }
    if (music(&ui, 10, "town") != 0) goto done;
    int selected = 0,preview_track=0;
    /* 26152真正draw→1f525 fade→4e381在同一prepare冷域，不把资源合成
     * 当成已经显示。NoTown在上方独立冷入口，不经过town bootstrap。 */
    int entered=prepare_service_execute(&ui,"town.bootstrap",NULL,0);
    if(entered) { result=entered==-2 ? FD2_FIELD_PREPARE_HOST_QUIT:FD2_FIELD_PREPARE_ERROR; goto done; }
    int32_t last;if(prepare_clock_tick(vga,&last)<0)goto done;
    for (;;) {
        if (draw_town_on_entry_background(vga, assets, &context->preparation,
                selected, vga->prepare_highlight_phase, entry_stage) != 0) break;
        int presented=prepare_host_present(&ui,&host_deadline);if(presented){result=presented<0?FD2_FIELD_PREPARE_ERROR:FD2_FIELD_PREPARE_HOST_QUIT;break;}
#ifdef FD2SDL_TEST_REPLAY
        if (!replay_frame(SDL_GetTicksNS(), "town/%d", selected)) break;
        fd2_input_poll_host_events(&vga->input);
        if (quit(&ui)) { result=FD2_FIELD_PREPARE_HOST_QUIT; break; }
#endif
        fd2_input_event event;
        if (!fd2_input_take_key(&vga->input, &event)) {
            int32_t tick;if(prepare_clock_tick(vga,&tick)<0)goto done;
            if ((uint32_t)tick - (uint32_t)last >= 4u) {
                if (++vga->prepare_highlight_phase==4u) vga->prepare_highlight_phase=0;
                if(prepare_clock_tick(vga,&last)<0)goto done;
            }
            continue;
        }
        prepare_host_release(&ui,&host_deadline);
        if(prepare_clock_tick(vga,&last)<0)goto done;
        if (event.key == FD2_INPUT_KEY_RIGHT || event.key == FD2_INPUT_KEY_LEFT) {
            selected = event.key==FD2_INPUT_KEY_RIGHT ? (selected<=0 ? 4:selected-1):
                (selected>=4 ? 0:selected+1);
            if (sound(&ui, 0) != 0) break;
        } else {
            if(event.key==FD2_INPUT_KEY_G) {
                preview_track=(preview_track+1)%10;
                if(music(&ui,preview_track,"town-preview")!=0)break;
            } else {
                const uint8_t *record=fd2_field_stage_prepare_record_get(context->preparation.stage_id);
                if(record && record[1]==selected && record[2]==(uint8_t)(event.bios_code>>8))selected=5;
            }
            if(!confirm_key(event.key) && (event.bios_code&0xffu)!=0x20u)continue;
            int subresult;
            if(selected==2) {
                if (music(&ui,-1,"town-enter")!=0)break;
                subresult=prepare_service_execute(&ui,"deployment",NULL,2);
                if(subresult==1){result=FD2_FIELD_PREPARE_DEPART;break;}
            } else {
                subresult=prepare_service_execute(&ui,"services",NULL,selected);
                if(selected==0 && subresult==1){result=FD2_FIELD_PREPARE_LEAVE_GAME;break;}
            }
            if (subresult == -2) { result = FD2_FIELD_PREPARE_HOST_QUIT; break; }
            if (subresult < 0) break;
            /* services的退出冷图已请求10/0，不能在这里重启同一曲。 */
            if (selected==2 && music(&ui, 10, "town-return") != 0) break;
            if(prepare_clock_tick(vga,&last)<0)goto done;
        }
    }
done:
    prepare_host_release(&ui,&host_deadline);
    fd2_field_prepare_assets_close(assets); free(assets);
    return result;
}

fd2_field_prepare_result fd2_field_prepare_load_title(fd2_vga *vga,
        const fd2_archive *fdother, fd2_field_play_context *context,
        const char *save_path, fd2_field_audio *audio) {
    if (!vga || !fdother || !context || !context->initialized || !save_path) return FD2_FIELD_PREPARE_ERROR;
    if (fd2_input_take_quit(&vga->input)) return FD2_FIELD_PREPARE_HOST_QUIT;
    const uint8_t *palette; size_t palette_size;
    if (fd2_archive_get(fdother, 0, &palette, &palette_size) != 0 || palette_size < VGA_PALETTE_SIZE)
        return FD2_FIELD_PREPARE_ERROR;
    for (size_t i = 0; i < VGA_PALETTE_SIZE; i++) if (palette[i] > 63u) return FD2_FIELD_PREPARE_ERROR;
    fd2_field_prepare_assets *assets = calloc(1, sizeof(*assets));
    if (!assets) return FD2_FIELD_PREPARE_ERROR;
    if (fd2_field_prepare_assets_open(assets, fdother) != 0) { free(assets); return FD2_FIELD_PREPARE_ERROR; }
    prepare_ui ui = {vga, fdother, assets, context, audio, save_path, -1, 0, -1, {0}};
    /* title_action_dispatch @0x25ebb（原登记同名）：LOAD先fade-out，
     * 再换FDOTHER0、清VGA0并恢复normal DAC；不能借标题底图/标题palette。
     * 容器与完整四行页面均先在局部预检，失败不动live VGA/准备owner。 */
    fd2_save_file checked_save = {0};
    fd2_vga *checked_page = new_frame(NULL);
    int ready = checked_page && fd2_save_file_open_for_update(&checked_save, save_path) == 0 &&
        fd2_field_prepare_draw_slots(checked_page, assets, &checked_save, 0) == 0;
    free(checked_page); fd2_save_file_close(&checked_save);
    if (!ready) { fd2_field_prepare_assets_close(assets); free(assets); return FD2_FIELD_PREPARE_ERROR; }
    int faded = fd2_scene_palette_fade(vga, 0, 0);
    if (faded != FD2_SCENE_RESULT_OK) {
        fd2_field_prepare_assets_close(assets); free(assets);
        return faded == FD2_SCENE_RESULT_HOST_QUIT ? FD2_FIELD_PREPARE_HOST_QUIT : FD2_FIELD_PREPARE_ERROR;
    }
    fd2_vga_set_palette(vga, palette);
    fd2_vga_clear(vga, 0);
    fd2_vga_set_brightness(vga, 0);
    int result = slots_run(&ui, 0, PREPARE_SLOT_TITLE);
    fd2_field_prepare_assets_close(assets); free(assets);
    return result == 2 ? FD2_FIELD_PREPARE_DEPART : result == 1 ? FD2_FIELD_PREPARE_HOST_QUIT :
        result == 0 ? FD2_FIELD_PREPARE_TITLE : FD2_FIELD_PREPARE_ERROR;
}
