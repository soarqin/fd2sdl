/* 原版场景绘制依据 sub_2BF60 @0x2bf60、sub_2C330 @0x2c330 和 sub_2CDA0 @0x2cda0。
 * 对白按 sub_1FF60 @0x1ff60 的等待边界，使用 sub_20A70 / sub_203D0 的画面坐标。 */
#include "common/fs/asset_io.h"
#include "opening_scene.h"
#include "cel.h"
#include "text.h"
#include "common/font/glyph16.h"

#include <inttypes.h>
#include <limits.h>
#include "static_ids.h"

typedef struct { int8_t x, y; } fdps_cursor_offset;
typedef struct { uint8_t ticks, y; int8_t dy; uint8_t pose, inverted; } fdps_inspect_motion;
#include "fdps_scene.inc"
#include "fdps_village_scene.inc"
#include "fdps_motion.inc"
#include "fdps_numbers.inc"

enum { TILE = FDPS_TILE_PREVIEW_SIDE, WORK_WIDTH = 360, WORK_HEIGHT = 240, VIEW_X = 4, VIEW_Y = 4,
       VIEW_WIDTH = 312, VIEW_HEIGHT = 192, FONT_X = 138, FONT_Y = 131, FONT_LINE = 18 };
enum { WORLD_BYTES = WORK_WIDTH * WORK_HEIGHT, VGA_PAGE_BYTES = VGA_W * VGA_H, VGA_PAGE_SPAN = VGA_PAGE_BYTES + 4,
       MESSAGE_WIDTH = 302, MESSAGE_HEIGHT = 73, MESSAGE_X = 9, MESSAGE_Y = 120,
       MESSAGE_BITMAP_BYTES = MESSAGE_WIDTH * MESSAGE_HEIGHT,
       MESSAGE_BUFFER_SPAN = (MESSAGE_BITMAP_BYTES + 3) / 4 * 4 + 4 };
typedef enum { WORLD_SCENE, WORLD_DIALOGUE, WORLD_FIELD, WORLD_CONFIRMATION } world_surface;
enum { LEVEL_WIDTH = 164, LEVEL_HEIGHT = 66 };
enum { INFORMATION_WIDTH = 209, INFORMATION_HEIGHT = 133, INFORMATION_BYTES = INFORMATION_WIDTH * INFORMATION_HEIGHT };
enum { MAP_COLUMNS = 14, MAP_ROWS = 9, MAP_TILES = MAP_COLUMNS * MAP_ROWS };
/* sub_2C330 @0x2c330 在图层入口及动态图块处取时。MAP22 行军确认与 M360 对白的普通格耗时不同，
 * M360 的 (4,4) 在图层开始后约 8.48 ms 取值。连续标志 2 图块约 115 µs 一格。 */
enum { MAP_RASTER_START_US = 800, MAP_TILE_US = 162, MAP36_TILE_US = 128, MAP_CLOCK_TILE_US = 115,
       BACKGROUND_PASS_US = 14600, LAYERED_TILE_US = 94,
       MAP_CURSOR_US = 100, MAP_RANGE_TILE_US = 260, ACTOR_SLOT_US = 5, ACTOR_CEL_US = 120, HUD_ICON_US = 880 };
/* MAP07 的 sub_2BF60 @0x2bf60 读数，底层至影子约 19.40 ms，最后的前景层约 3.63 ms。 */
enum { FOREGROUND_BASE_US = 19400, FOREGROUND_LAYER_US = 3630 };
/* sub_2BF60 @0x2bf60 的固定开销包含 sub_2C330 的循环和调用。
 * 首关读档和收镜头、MAP18 换盘、MAP22/24 落点、末关及尾声按 CEL 记录累计 RLE 及染色耗时。
 * MAP63 经两层绘制后在 sub_2CDA0 @0x2cdcc 首次读取影子时钟，连续同相位实测约 27.49 ms。 */
enum { MEASURED_BACKGROUND_OVERHEAD_US = 1540, MEASURED_GROUND_OVERHEAD_US = 1460, DRAW_CYCLES_PER_US = 20,
       MAP00_GROUND_OVERHEAD_US = 1625, MAP18_GROUND_OVERHEAD_US = 1687, MAP63_GROUND_OVERHEAD_US = 1299,
       MAP64_GROUND_OVERHEAD_US = 1712,
       MEASURED_ACTOR_SLOT_US = 4,
       MAP29_ACTED_CEL_US = 345, MAP29_TRANSLUCENT_CEL_US = 410 };
enum { ICON, FACE, SHADOW, CURSOR, STATUS, MESSAGE, COMMAND, FIELD_HUD, NUMBER, MAP, MAP_BACKGROUND,
       VILLAGE, VILLAGE_SIGN, VILLAGE_ITEM_SHOP, VILLAGE_WEAPON_SHOP, VILLAGE_HIDDEN_SHOP,
       VILLAGE_CHURCH, VILLAGE_TAVERN, VILLAGE_SHOP_WINDOW, VILLAGE_SELECTION, REVIVAL, MANUAL_SAVE, MANUAL_LOAD, MANUAL_SELECT,
       INVENTORY, INVENTORY_BAR, INVENTORY_GAUGE, LEVEL, INFORMATION, IMAGE_COUNT };

typedef struct {
    SDL_IOStream *file;
    fdps_vfs index;
} scene_archive;

typedef struct {
    uint8_t *bytes;
    fdps_cel cel;
    size_t size;
    fdps_cel_raster_work *tile_work;
} scene_image;

struct fdps_opening_scene {
    const fdps_disc *disc;
    scene_archive field, terrain, descriptors;
    scene_image images[IMAGE_COUNT];
    int stage, hud_x;
    int second_layer_scale_x, second_layer_scale_y;
    bool second_layer_in_front;
    fdps_saf_palette mix;
    uint8_t field_pages[WORLD_BYTES + MESSAGE_BUFFER_SPAN];
    uint8_t temporary[WORLD_BYTES];
    uint8_t *duel_viewport;
    uint8_t dialogue_bitmap[MESSAGE_BITMAP_BYTES];
    uint8_t *work;
    uint8_t level_panel[LEVEL_WIDTH * LEVEL_HEIGHT];
    uint8_t *inventory, *inventory_background;
    uint8_t *information;
    bool spell_scroll_up, spell_scroll_down;
    uint8_t *font;
    size_t font_size;
    fdps_text_run dialogue;
    fdps_text_run shop_greetings[FDPS_VILLAGE_TAVERN + 1][2];
    size_t next_word, page_begin, page_end;
    int portrait;
    bool cursor, dialogue_pending, page_visible, dialogue_world_ready, dialogue_bitmap_ready, fixed_portrait;
    unsigned actor_clock, tile_clock, range_phase, raster_us;
    fdps_opening_frame_time time;
    fdps_opening_clock_reader read_clock;
    void *clock_context;
};

static bool open_archive(scene_archive *archive, const fdps_disc *disc, const char *name) {
    char *path = fdps_disc_hdd_path(disc, name);
    archive->file = path ? fd_open_asset(path) : NULL;
    SDL_free(path);
    return (archive->file && fdps_vfs_open(&archive->index, archive->file) == 0) ||
           SDL_SetError("Cannot open opening archive %s", name);
}

static void close_archive(scene_archive *archive) {
    fdps_vfs_close(&archive->index);
    if (archive->file) SDL_CloseIO(archive->file);
}

static bool seek_entry(const scene_archive *archive, const fdps_vfs_entry *entry) {
    return entry && entry->size && (uint64_t)entry->offset + entry->size <= LONG_MAX &&
           SDL_SeekIO(archive->file, (long)entry->offset, SDL_IO_SEEK_SET) >= 0;
}

static uint8_t *read_asset(const fdps_disc *disc, const scene_archive *archive, const char *name, size_t *size) {
    uint8_t *bytes = NULL;
    if (archive) {
        const fdps_vfs_entry *entry = fdps_vfs_find(&archive->index, name);
        if (seek_entry(archive, entry)) {
            bytes = SDL_malloc(entry->size);
            if (bytes && SDL_ReadIO(archive->file, bytes, entry->size) == entry->size) {
                *size = entry->size;
                return bytes;
            }
        }
        SDL_free(bytes);
    } else {
        char *path = fdps_disc_hdd_path(disc, name);
        bytes = path ? fd2_read_asset_file(path, UINT32_MAX, size) : NULL;
        SDL_free(path);
        if (bytes) return bytes;
    }
    SDL_SetError("Cannot read opening resource %s", name);
    return NULL;
}

static void close_image(scene_image *image) {
    SDL_free(image->bytes);
    SDL_free(image->tile_work);
    *image = (scene_image){0};
}

static bool load_image(scene_image *image, const fdps_disc *disc, const scene_archive *archive, const char *name) {
    size_t size;
    uint8_t *bytes = read_asset(disc, archive, name, &size);
    if (!bytes) return false;
    fdps_cel cel;
    if (fdps_cel_open(&cel, bytes, size) != 0) {
        SDL_free(bytes);
        return SDL_SetError("Invalid opening CEL %s", name);
    }
    close_image(image);
    *image = (scene_image){.bytes = bytes, .cel = cel, .size = size};
    return true;
}

fdps_opening_scene *fdps_opening_scene_create(const fdps_disc *disc) {
    _Static_assert(SDL_arraysize(opening_images) == NUMBER + 1, "opening image slots");
    fdps_opening_scene *scene = SDL_calloc(1, sizeof(*scene));
    if (!scene) return NULL;
    scene_archive misc = {0};
    scene->disc = disc;
    scene->work = scene->temporary;
    scene->stage = scene->portrait = -1;
    scene->hud_x = 25;
    if (!open_archive(&scene->field, disc, "FIELD.VFS") ||
        !open_archive(&scene->terrain, disc, "FIELD1.VFS") ||
        !open_archive(&scene->descriptors, disc, "FIELD2.VFS") ||
        !open_archive(&misc, disc, "MISC.VFS")) goto fail;
    for (unsigned i = 0; i < SDL_arraysize(opening_images); ++i)
        if (!load_image(&scene->images[i], disc, i < SHADOW ? NULL : &misc, opening_images[i])) goto fail;
    scene->font = read_asset(disc, &scene->field, "FDETXT.FON", &scene->font_size);
    if (!scene->font) goto fail;
    close_archive(&misc);
    return scene;
fail:
    close_archive(&misc);
    fdps_opening_scene_close(scene);
    return NULL;
}

/* sub_336D0 @0x339ba 的不可选成员和村庄行走残影都使用 FDE.PAL 混色。
 * 标题读手工槽时还没有载入地图，不能依赖地图入口先建表。 */
bool fdps_opening_scene_set_palette(fdps_opening_scene *scene, const uint8_t palette[VGA_PALETTE_SIZE]) {
    return (scene && fdps_saf_palette_init(&scene->mix, palette, VGA_PALETTE_SIZE) == 0) ||
           SDL_SetError("Invalid original scene palette");
}

void fdps_opening_scene_close(fdps_opening_scene *scene) {
    if (!scene) return;
    fdps_opening_scene_unload_village(scene);
    for (unsigned i = 0; i < IMAGE_COUNT; ++i) close_image(&scene->images[i]);
    close_archive(&scene->field);
    close_archive(&scene->terrain);
    close_archive(&scene->descriptors);
    SDL_free(scene->font);
    SDL_free(scene->dialogue.words);
    SDL_free(scene->inventory);
    SDL_free(scene->inventory_background);
    SDL_free(scene->information);
    SDL_free(scene->duel_viewport);
    SDL_free(scene);
}

/* sub_18D60 @0x18d60 离开物理战斗后释放工作页。WIN14 和村落沿用场景，ICON15 会重用此页。 */
bool fdps_opening_scene_retain_duel(fdps_opening_scene *scene, const uint8_t pixels[VGA_W * VGA_H]) {
    if (!scene || scene->stage != 14) return true;
    if (!scene->duel_viewport) scene->duel_viewport = SDL_malloc(VGA_PAGE_BYTES);
    if (!scene->duel_viewport) return SDL_OutOfMemory();
    SDL_memcpy(scene->duel_viewport, pixels, VGA_PAGE_BYTES);
    return true;
}

static bool measured_landing_raster(unsigned stage) {
    return stage == 22 || stage == 24;
}

static bool load_map(fdps_opening_scene *scene, const fdps_resume_state *state) {
    /* sub_227E0 @0x227e0 读取每层的起点、镜头比例、速度、顺序及绘制模式。 */
    enum { LAYER_WORDS = 8, SCENE_LAYERS = 2 };
    static const uint32_t field[LAYER_WORDS] = {0, 0, 8, 8, 0, 0, 9, 1};
    char name[14];
    const unsigned stage = state->snapshot.header.stage;
    const unsigned layers = state->layer_count;
    const size_t words = 1u + layers * LAYER_WORDS;
    SDL_snprintf(name, sizeof(name), "DSC%02u.DAT", stage);
    const fdps_vfs_entry *entry = fdps_vfs_find(&scene->descriptors.index, name);
    uint32_t descriptor[1 + SCENE_LAYERS * LAYER_WORDS];
    if (layers < 1 || layers > SCENE_LAYERS || !seek_entry(&scene->descriptors, entry) ||
        entry->size != words * sizeof(*descriptor) ||
        SDL_ReadIO(scene->descriptors.file, descriptor, sizeof(*descriptor) * words) != sizeof(*descriptor) * words)
        return SDL_SetError("Unsupported opening layer layout %s", name);
    for (size_t i = 0; i < words; ++i) descriptor[i] = SDL_Swap32LE(descriptor[i]);
    if (descriptor[0] != layers || SDL_memcmp(descriptor + 1, field, sizeof(field)) != 0)
        return SDL_SetError("Unsupported opening layer layout %s", name);
    int scale_x = 0, scale_y = 0;
    bool in_front = false;
    if (layers == 2) {
        const uint32_t *second = descriptor + 1 + LAYER_WORDS;
        in_front = second[6] > 10 && second[6] <= UINT8_MAX && second[7] == 2;
        const bool behind = second[6] < field[6] && second[7] == 0;
        if (second[0] || second[1] || second[2] > 8 || second[3] > 8 ||
            second[4] || second[5] || !(in_front || behind))
            return SDL_SetError("Unsupported opening second layer layout %s", name);
        scale_x = (int)second[2];
        scale_y = (int)second[3];
    }
    scene_image images[SCENE_LAYERS] = {0};
    /* ICON23 平移、ICON28 转向与战场同走 sub_2C330 @0x2c330，地块 CEL 的耗时随视口内容变化。 */
    const bool measure_tiles = ((stage == 29 || stage == 63) && layers == 2 && !in_front) ||
                               ((stage == 0 || stage == 18 || stage == 23 || stage == 27 || stage == 28 || stage == 64 ||
                                 measured_landing_raster(stage)) && layers == 1);
    for (unsigned i = 0; i < layers; ++i) {
        SDL_snprintf(name, sizeof(name), "M%02u%u.CEL", stage, i);
        if (!load_image(&images[i], scene->disc, &scene->terrain, name)) goto fail;
        if (images[i].cel.info.width != TILE || images[i].cel.info.height != TILE) {
            SDL_SetError("Invalid opening tile dimensions in %s", name);
            goto fail;
        }
        if (measure_tiles && images[i].cel.info.format_field == 2) {
            const size_t count = images[i].cel.info.frames;
            images[i].tile_work = SDL_malloc(count * sizeof(*images[i].tile_work));
            if (!images[i].tile_work) goto fail;
            for (size_t frame = 0; frame < count; ++frame) {
                if (fdps_cel_frame_work(&images[i].cel, frame, &images[i].tile_work[frame]) != 0) {
                    SDL_SetError("Invalid opening tile frame %zu in %s", frame, name);
                    goto fail;
                }
            }
        }
    }
    if (!fdps_opening_scene_set_palette(scene, state->palette)) goto fail;
    for (unsigned i = 0; i < SCENE_LAYERS; ++i) {
        scene_image *slot = &scene->images[i == 0 ? MAP : MAP_BACKGROUND];
        close_image(slot);
        *slot = images[i];
    }
    scene->second_layer_scale_x = scale_x;
    scene->second_layer_scale_y = scale_y;
    scene->second_layer_in_front = in_front;
    if (stage == 15 && scene->duel_viewport) {
        /* 原版 WIN14 最后一屏及 ICON15 首次分配的同一堆块：战斗视口起于 (8,5)，行距 368。 */
        enum { DUEL_STRIDE = 368, DUEL_X = 8, DUEL_Y = 5 };
        for (unsigned y = 0; y < VGA_H; ++y)
            SDL_memcpy(scene->field_pages + (y + DUEL_Y) * DUEL_STRIDE + DUEL_X,
                       scene->duel_viewport + y * VGA_W, VGA_W);
        SDL_free(scene->duel_viewport);
        scene->duel_viewport = NULL;
    }
    scene->stage = (int)stage;
    return true;
fail:
    for (unsigned i = 0; i < SCENE_LAYERS; ++i) close_image(&images[i]);
    return false;
}

static bool load_field_dialogue(fdps_opening_scene *scene, const char *name, unsigned fragment) {
    fdps_text_run next = {0};
    if (!fdps_text_load_fragment(&next, scene->field.file, &scene->field.index, name, fragment)) return false;
    SDL_free(scene->dialogue.words);
    scene->dialogue = next;
    scene->next_word = 0;
    scene->dialogue_pending = true;
    scene->page_visible = false;
    scene->dialogue_world_ready = false;
    scene->dialogue_bitmap_ready = false;
    scene->portrait = -1;
    scene->cursor = false;
    scene->fixed_portrait = false;
    return true;
}

bool fdps_opening_scene_dialogue(fdps_opening_scene *scene, unsigned stage, unsigned fragment) {
    char name[14];
    SDL_snprintf(name, sizeof(name), "FDETXT%02u.TXT", stage + 1);
    return load_field_dialogue(scene, name, fragment);
}

/* sub_262A0 @0x26b09 在调用 sub_1FF60 前指定头像，全部分页都沿用同一个对话框。 */
bool fdps_opening_scene_item_dialogue(fdps_opening_scene *scene, unsigned fragment, uint8_t portrait) {
    if (!load_field_dialogue(scene, "FDETXT00.TXT", fragment)) return false;
    scene->portrait = portrait;
    scene->fixed_portrait = true;
    scene->cursor = true;
    return true;
}

void fdps_opening_scene_dialogue_context(fdps_opening_scene *scene, uint8_t portrait, bool cursor) {
    scene->portrait = portrait ? portrait : -1;
    scene->cursor = cursor;
    scene->fixed_portrait = portrait != 0;
}

/* sub_1D990 @0x1d990 的物品与资金，以及 sub_14AB0 @0x14ab0 的行军共用 FDETXT00.TXT。 */
static bool load_common_dialogue(fdps_opening_scene *scene, unsigned fragment, uint8_t portrait,
                                 bool show_cursor, const fdps_text_values *values, bool append) {
    fdps_text_dialogue text = {0};
    if (!fdps_text_load_dialogue(&text, scene->field.file, &scene->field.index, "FDETXT00.TXT", fragment, values))
        return false;
    size_t capacity = 0;
    for (unsigned i = 0; i < FDPS_TEXT_RUN_COUNT; ++i) capacity += text.runs[i].count;
    const size_t prefix = append ? scene->page_end : 0;
    capacity += prefix;
    uint16_t *words = SDL_malloc(capacity * sizeof(*words));
    if (!words) {
        fdps_text_close_dialogue(&text);
        return SDL_OutOfMemory();
    }
    fdps_text_cursor cursor = {0};
    if (prefix) SDL_memcpy(words, scene->dialogue.words, prefix * sizeof(*words));
    size_t count = prefix;
    bool ok = true;
    for (fdps_text_token token = fdps_text_dialogue_next(&text, &cursor); token.word != FDPS_TEXT_END;
         token = fdps_text_dialogue_next(&text, &cursor)) {
        /* sub_1FF60 @0x1ff60：单页末尾的分页控制字要求等键，本身不占字格。 */
        if (count == capacity || (count && words[count - 1] == FDPS_TEXT_PAGE) ||
            token.speaker != FDPS_TEXT_NO_SPEAKER ||
            (token.word > INT16_MAX && token.word != FDPS_TEXT_LINE && token.word != FDPS_TEXT_PAGE)) {
            ok = SDL_SetError("Unexpected common dialogue control in fragment %u", fragment);
            break;
        }
        words[count++] = token.word;
    }
    fdps_text_close_dialogue(&text);
    if (!ok) {
        SDL_free(words);
        return false;
    }
    SDL_free(scene->dialogue.words);
    scene->dialogue = (fdps_text_run){words, count};
    scene->next_word = scene->page_begin = 0;
    scene->page_end = count && words[count - 1] == FDPS_TEXT_PAGE ? count - 1 : count;
    scene->dialogue_pending = false;
    scene->page_visible = true;
    if (!append) scene->dialogue_world_ready = false;
    scene->dialogue_bitmap_ready = false;
    scene->portrait = portrait;
    scene->cursor = show_cursor;
    scene->fixed_portrait = false;
    return true;
}

bool fdps_opening_scene_common_dialogue(fdps_opening_scene *scene, unsigned fragment, uint8_t portrait,
                                       bool show_cursor, const fdps_text_values *values) {
    return load_common_dialogue(scene, fragment, portrait, show_cursor, values, false);
}

/* sub_184F0 @0x186b4 将满包提问追加到拾取页，沿用原头像和说话框。 */
bool fdps_opening_scene_chest_dialogue(fdps_opening_scene *scene, unsigned fragment, uint8_t portrait,
                                      const fdps_text_values *values, bool append) {
    if (!load_common_dialogue(scene, fragment, portrait, false, values, append)) return false;
    scene->dialogue_pending = true;
    scene->page_visible = false;
    scene->fixed_portrait = true;
    return true;
}

static bool is_speaker(unsigned word) {
    return word == FDPS_TEXT_SPEAKER_ID || word == FDPS_TEXT_SPEAKER_INDEX;
}

static bool start_speaker(fdps_opening_scene *scene, const fdps_active_snapshot *snapshot,
                           unsigned control, unsigned argument, fdps_saved_cell *focus) {
    scene->portrait = (int)argument;
    scene->cursor = false;
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *unit = &snapshot->actors[i];
        if (control == FDPS_TEXT_SPEAKER_INDEX ? i != argument : unit->character_id != argument) continue;
        scene->portrait = unit->icon_id;
        if (control == FDPS_TEXT_SPEAKER_ID && (unit->flags & FDPS_SAVED_UNIT_ABSENT)) continue;
        *focus = unit->cell;
        scene->cursor = true;
        return true;
    }
    return control == FDPS_TEXT_SPEAKER_ID || SDL_SetError("Opening speaker slot %u is outside the scene", argument);
}

fdps_opening_page_result fdps_opening_scene_next_dialogue(fdps_opening_scene *scene,
                                                          const fdps_active_snapshot *snapshot,
                                                          fdps_saved_cell *focus) {
    const fdps_text_run *script = &scene->dialogue;
    scene->page_visible = false;
    if (!scene->fixed_portrait) scene->dialogue_world_ready = false;
    scene->dialogue_bitmap_ready = false;
    if (!scene->dialogue_pending) {
        if (!scene->fixed_portrait) scene->cursor = false;
        return FDPS_OPENING_PAGE_DONE;
    }
    size_t at = scene->next_word;
    if (at < script->count && is_speaker(script->words[at])) {
        scene->fixed_portrait = false;
        scene->dialogue_world_ready = false;
        if (!start_speaker(scene, snapshot, script->words[at], script->words[at + 1], focus))
            return FDPS_OPENING_PAGE_ERROR;
        at += 2;
    }
    scene->page_begin = at;
    for (; at < script->count; ++at) {
        unsigned word = script->words[at];
        if (word == FDPS_TEXT_PAGE || is_speaker(word)) break;
        if (word > INT16_MAX && word != FDPS_TEXT_LINE) {
            SDL_SetError("Unbound opening dialogue control 0x%04x", word);
            return FDPS_OPENING_PAGE_ERROR;
        }
    }
    scene->page_end = at;
    scene->next_word = at + (at < script->count && script->words[at] == FDPS_TEXT_PAGE);
    /* sub_1FF60 @0x203a7 只为片段内打开的说话框追加等待；预先开框的末尾 -3 已等待过。 */
    scene->dialogue_pending = at < script->count && (!scene->fixed_portrait || scene->next_word < script->count);
    scene->page_visible = true;
    return FDPS_OPENING_PAGE_READY;
}

fdps_opening_page_result fdps_opening_scene_next_page(fdps_opening_scene *scene, fdps_opening *opening,
                                                      fdps_opening_page_entry *entry) {
    const fdps_opening_view view = fdps_opening_current(opening);
    fdps_saved_cell focus = {(uint8_t)(view.cursor_x / TILE), (uint8_t)(view.cursor_y / TILE)};
    const bool next_speaker = scene->dialogue_pending && scene->next_word < scene->dialogue.count &&
                              is_speaker(scene->dialogue.words[scene->next_word]);
    const bool previous_cursor = scene->cursor;
    fdps_opening_page_result result = fdps_opening_scene_next_dialogue(scene, &view.scene->snapshot, &focus);
    if (entry) *entry = (fdps_opening_page_entry){0};
    if (result == FDPS_OPENING_PAGE_READY && next_speaker) {
        if (entry) entry->opens_panel = true;
        if (scene->cursor) fdps_opening_focus(opening, focus, entry ? &entry->focus : NULL);
        /* sub_20A70 @0x20a70 的场外说话人沿用当前战场光标。 */
        else scene->cursor = previous_cursor;
    }
    return result;
}

bool fdps_opening_scene_dialogue_has_page_break(const fdps_opening_scene *scene) {
    return scene->page_visible && scene->page_end < scene->dialogue.count &&
           scene->dialogue.words[scene->page_end] == FDPS_TEXT_PAGE;
}

typedef struct {
    const fdps_saf_palette *palette;
    unsigned weight;
    int constant;
} scene_blend;

static uint8_t mix_pixel(const void *context, uint8_t source, uint8_t destination) {
    const scene_blend *blend = context;
    if (blend->constant >= 0) destination = (uint8_t)blend->constant;
    if (!blend->weight) return destination;
    return fdps_saf_palette_mix(blend->palette, source, destination, blend->weight);
}

static bool draw_cel(fdps_opening_scene *scene, unsigned image, unsigned frame, int x, int y, unsigned weight,
                     int constant) {
    const fdps_cel *cel = &scene->images[image].cel;
    if (x < 0 || y < 0 || x + cel->info.width > WORK_WIDTH || y + cel->info.height > WORK_HEIGHT)
        return SDL_SetError("Opening CEL %u outside composition buffer", image);
    size_t offset = (size_t)y * WORK_WIDTH + (unsigned)x;
    scene_blend blend = {&scene->mix, weight, constant};
    return fdps_cel_decode_mixed(cel, frame, scene->work + offset, WORK_WIDTH, WORLD_BYTES - offset,
                                 weight < 16 ? mix_pixel : NULL, &blend) == 0 ||
           SDL_SetError("Invalid opening frame %u of CEL %u", frame, image);
}

static int wrap(int value, int period) {
    int remainder = value % period;
    return remainder < 0 ? remainder + period : remainder;
}

static bool step_tile_time(fdps_opening_scene *scene, unsigned clock) {
    /* sub_2C330 @0x2c330 从首次非零绘制时钟起计，每满四拍切换双帧图块。 */
    if (!scene->tile_clock) scene->tile_clock = clock;
    if (clock - scene->tile_clock >= 4) {
        scene->time.alternate_tiles = !scene->time.alternate_tiles;
        scene->tile_clock = clock;
    }
    return scene->time.alternate_tiles;
}

/* sub_2CDA0 @0x2cda0 对每个影子和单位重新读时钟，每次观测到新值只推进一次步态。 */
static unsigned step_actor_time(fdps_opening_scene *scene, unsigned clock) {
    if (scene->actor_clock != clock) {
        ++scene->time.actor_steps;
        scene->actor_clock = clock;
    }
    return scene->time.actor_steps;
}

fdps_opening_frame_time fdps_opening_scene_tick(fdps_opening_scene *scene, unsigned clock) {
    scene->time.clock = clock;
    step_tile_time(scene, clock);
    step_actor_time(scene, clock);
    return scene->time;
}

void fdps_opening_scene_restore_time(fdps_opening_scene *scene, fdps_opening_frame_time time,
                                     unsigned tile_clock, unsigned actor_clock) {
    scene->time = time;
    scene->tile_clock = tile_clock;
    scene->actor_clock = actor_clock;
    scene->dialogue_world_ready = false;
}

static unsigned read_draw_clock(const fdps_opening_scene *scene, unsigned clock, unsigned raster_us) {
    return scene->read_clock ? scene->read_clock(scene->clock_context, raster_us) : clock;
}

void fdps_opening_scene_begin_range(fdps_opening_scene *scene) {
    scene->range_phase = 20;
}

static unsigned range_tile_weight(const fdps_opening_scene *scene) {
    return 16u - range_strength[scene->range_phase / 4u];
}

/* sub_2C330 @0x2c330 的绘制模式 10 也给透明图块留下的背景上色。 */
static void tint_movement_tile(fdps_opening_scene *scene, int left, int top, unsigned weight) {
    for (int y = top; y < top + TILE; ++y) {
        uint8_t *row = scene->work + y * WORK_WIDTH + left;
        for (int x = 0; x < TILE; ++x) row[x] = fdps_saf_palette_mix(&scene->mix, row[x], 255, weight);
    }
}

/* sub_2C330 @0x2c330 的图层模式 1 和 2 读取地形属性，模式 2 的选区只混合 CEL 写入像素。 */
static bool draw_tile_layer(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time,
                            const fdps_session *range, bool attack_range, bool measured_raster, unsigned index,
                            unsigned layer_us, unsigned *end_us) {
    const fdps_resume_layer *layer = &view.scene->layers[index];
    const fdps_resume_layer *base = &view.scene->layers[0];
    const unsigned image = index ? MAP_BACKGROUND : MAP;
    const bool timed_tiles = (scene->stage != 0 && scene->stage != 27) || measured_raster;
    const fdps_cel_raster_work *tile_work = timed_tiles ? scene->images[image].tile_work : NULL;
    const bool animated = !index || scene->second_layer_in_front;
    const bool single_layer = view.scene->layer_count == 1;
    /* 事件 36 的 sub_2C542 首次取时在地图调用后约 13 µs，地图总耗时按同一轮绘制计算。 */
    const unsigned first_tile_us = single_layer && scene->stage == 23 ? 13u : MAP_RASTER_START_US;
    unsigned tile_us = single_layer ? MAP_TILE_US : LAYERED_TILE_US;
    unsigned layer_tail_us = MAP_RASTER_START_US - first_tile_us;
    if (single_layer && scene->stage == 36) tile_us = MAP36_TILE_US;
    unsigned pass_us = 0;
    if (scene->second_layer_in_front) {
        pass_us = index ? FOREGROUND_LAYER_US : FOREGROUND_BASE_US;
    } else if (index) {
        pass_us = BACKGROUND_PASS_US;
    }
    if (pass_us) {
        const unsigned cells_us = pass_us - MAP_RASTER_START_US;
        tile_us = cells_us / MAP_TILES;
        layer_tail_us = cells_us % MAP_TILES;
    }
    const bool alternate = scene->read_clock ?
        step_tile_time(scene, read_draw_clock(scene, time.clock, layer_us)) : time.alternate_tiles;
    int offset_x = wrap(view.camera_x, TILE), offset_y = wrap(view.camera_y, TILE);
    int origin_x = (view.camera_x - offset_x) / TILE, origin_y = (view.camera_y - offset_y) / TILE;
    unsigned raster_us = layer_us + first_tile_us;
    /* sub_2BF60 @0x2bf60 扣除 CEL 工作量和定时中断后，尾声地图的固定开销约 1.71 ms。 */
    const unsigned ground_overhead_us = scene->stage == 0 ? MAP00_GROUND_OVERHEAD_US :
                                        scene->stage == 18 ? MAP18_GROUND_OVERHEAD_US :
                                        scene->stage == 63 ? MAP63_GROUND_OVERHEAD_US :
                                        scene->stage == 64 ? MAP64_GROUND_OVERHEAD_US : MEASURED_GROUND_OVERHEAD_US;
    const unsigned measured_start = layer_us + (index ? MEASURED_BACKGROUND_OVERHEAD_US : ground_overhead_us);
    unsigned cycles = 0;
    scene->range_phase = (scene->range_phase + 1) % 56;
    for (int row = 0; row < MAP_ROWS; ++row) {
        unsigned y = (unsigned)wrap(origin_y + row, (int)layer->height);
        for (int column = 0; column < MAP_COLUMNS; ++column) {
            unsigned x = (unsigned)wrap(origin_x + column, (int)layer->width);
            const size_t cell = (size_t)y * layer->width + x;
            unsigned tile = layer->tiles[cell];
            const unsigned flags = animated ? layer->attributes[tile].flags : 0;
            const unsigned animation = flags & 7u;
            switch (animation) {
            case 1: tile += alternate; break;
            case 2:
                tile += 96u * ((read_draw_clock(scene, time.clock, raster_us) / 4u) & 3u);
                break;
            default: break;
            }
            if (tile >= layer->attribute_count) return SDL_SetError("Animated opening tile %u is unavailable", tile);
            unsigned weight = flags & 0x80u ? 16u - layer->attributes[tile].bytes_1_3[0] : 16u;
            bool shaded = false;
            if ((range || view.ray) && !(flags & 0x80u) && cell < (size_t)base->width * base->height) {
                /* 原版按当前 MPL 的线性下标读取底层选区表。 */
                unsigned rx = (unsigned)(cell % base->width), ry = (unsigned)(cell / base->width);
                if (view.ray) {
                    /* sub_2C6A0 @0x2c6a0 在画完底层后才标记光标格，射线从发起方的下一格延伸。 */
                    fdps_saved_cell from = view.ray->origin, to = view.ray->tip;
                    shaded = (rx != from.x || ry != from.y) &&
                             rx >= SDL_min(from.x, to.x) && rx <= SDL_max(from.x, to.x) &&
                             ry >= SDL_min(from.y, to.y) && ry <= SDL_max(from.y, to.y);
                } else shaded = attack_range ? fdps_session_attack_reachable(range, rx, ry) :
                                                fdps_session_route_reachable(range, rx, ry);
            }
            if (shaded && index) weight = range_tile_weight(scene);
            if (weight > 16) return SDL_SetError("Invalid opening tile blend %u", tile);
            int left = TILE * (column + 1) - offset_x, top = TILE * (row + 1) - offset_y;
            if (!draw_cel(scene, image, tile, left, top, weight, -1)) return false;
            const bool tinted = shaded && !index;
            if (tinted)
                tint_movement_tile(scene, left, top, range_tile_weight(scene));
            if (tile_work) {
                cycles += tinted ? tile_work[tile].tinted : tile_work[tile].plain;
                raster_us = measured_start + (cycles + DRAW_CYCLES_PER_US / 2) / DRAW_CYCLES_PER_US;
            } else {
                /* sub_2C330 在 @0x2c61d 完成整格混色。首关四个模式 10 格合计多用约 1.04 ms。 */
                if (tinted) raster_us += MAP_RANGE_TILE_US;
                raster_us += single_layer && animation == 2 ? MAP_CLOCK_TILE_US : tile_us;
            }
        }
    }
    if (end_us) *end_us = raster_us + (tile_work ? 0u : layer_tail_us);
    return true;
}

static fdps_opening_view second_layer_view(const fdps_opening_scene *scene, fdps_opening_view view) {
    int x = view.camera_x * scene->second_layer_scale_x, y = view.camera_y * scene->second_layer_scale_y;
    view.camera_x = (x - wrap(x, 8)) / 8;
    view.camera_y = (y - wrap(y, 8)) / 8;
    return view;
}

static unsigned idle_phase(unsigned tick) {
    const unsigned phase = (tick / 4u) & 3u;
    return phase == 3 ? 1 : phase;
}

/* sub_288F0 @0x28c73 先登记解咒提示，再于 0x28c86 清除目标状态。 */
static bool cure_spell_target(const fdps_field_view *field, const fdps_resume_state *state,
                              const fdps_saved_unit *actor) {
    const fdps_field_spell_choice *spell = field ? field->cure_spell : NULL;
    if (!spell) return false;
    for (unsigned i = 0; i < spell->count; ++i)
        if (actor == &state->snapshot.actors[spell->targets[i]]) return true;
    return false;
}

static bool draw_actor(fdps_opening_scene *scene, fdps_opening_view view, unsigned tick, bool shadow,
                       const fdps_saved_unit *actor, const fdps_field_view *field) {
    /* sub_2CDA0 @0x2cda0 在每个槽重新取时。末关测得空槽约 4 µs，裁剪分支继续算坐标。 */
    /* ICON28 两段转向从 sub_22100 @0x22100 的重绘调用至 @0x2bee4 约 25.1–25.4 ms，随小像变化。 */
    const bool measured = scene->read_clock && (scene->stage == 18 || scene->stage == 28 || scene->stage == 29 ||
                                                scene->stage == 63 || scene->stage == 64 ||
                                                measured_landing_raster((unsigned)scene->stage) ||
                                                ((scene->stage == 0 || scene->stage == 27) && field && field->measured_raster));
    if (scene->read_clock) tick = step_actor_time(scene, read_draw_clock(scene, tick, scene->raster_us));
    const unsigned slot_us = measured ? MEASURED_ACTOR_SLOT_US : ACTOR_SLOT_US;
    scene->raster_us += slot_us;
    const unsigned id = actor->icon_id;
    if ((actor->flags & FDPS_SAVED_UNIT_ABSENT) || id == 128) return true;
    unsigned facing = field && field->turned_actor == actor ? field->turned_facing : actor->bytes_03_04[0];
    unsigned step = actor->bytes_03_04[1];
    fdps_saved_cell cell = actor->cell;
    if (field && field->walking == actor) {
        cell = field->walking_cell;
        facing = field->facing;
        step = field->substep;
    }
    if (facing >= SDL_arraysize(walk_dx)) return SDL_SetError("Invalid opening actor facing %u", facing);
    const bool translucent = fdps_has_id(translucent_icons, sizeof(translucent_icons), id);
    const bool acted = (actor->flags & FDPS_SAVED_UNIT_ACTED) != 0;
    unsigned phase = idle_phase(tick);
    int x = TILE * cell.x - view.camera_x + walk_dx[facing] * 4 * (int)step;
    int y = TILE * cell.y - view.camera_y + walk_dy[facing] * 4 * (int)step - 6;
    const bool cured = cure_spell_target(field, view.scene, actor);
    const bool locked = !cured && actor->action_lock &&
                        (!field || field->cure_target != actor || field->cure_kind != FDPS_FIELD_CURE_LOCK);
    if (locked) {
        phase = 0;
        x += (int)(tick & 1u);
    }
    if (x <= -24 || x >= VIEW_WIDTH) {
        if (measured) scene->raster_us += 2;
        return true;
    }
    fdps_cel_raster_work work;
    if (shadow) {
        if (y <= -26 || y >= VIEW_HEIGHT - 2 || translucent || id == 142 || (id >= 60 && id <= 62)) {
            if (measured) scene->raster_us += 3;
            return true;
        }
        const unsigned image = acted ? 1u : phase;
        /* sub_5761B @0x5761b 混合影子像素，事件 47 的停镜头实测可见槽固定约 20 µs。 */
        unsigned shadow_us = ACTOR_CEL_US;
        if (measured && fdps_cel_frame_work(&scene->images[SHADOW].cel, image, &work) == 0)
            shadow_us = 20u + (unsigned)locked - slot_us + (work.mixed + DRAW_CYCLES_PER_US / 2) / DRAW_CYCLES_PER_US;
        scene->raster_us += shadow_us;
        return draw_cel(scene, SHADOW, image, x + TILE, y + TILE + 2, 6, -1);
    }
    if (y <= -24 || y >= VIEW_HEIGHT) {
        if (measured) scene->raster_us += 3;
        return true;
    }
    const unsigned sprite = 12u * id + 3u * facing + (acted ? 1u : phase);
    unsigned sprite_us = scene->stage != 29 ? ACTOR_CEL_US :
                         acted ? MAP29_ACTED_CEL_US : translucent ? MAP29_TRANSLUCENT_CEL_US : ACTOR_CEL_US;
    if (measured && fdps_cel_frame_work(&scene->images[ICON].cel, sprite, &work) == 0) {
        /* sub_56A0D 绘制普通小像，sub_5761B 混色，sub_57916 对已行动小像重映射色号。 */
        const unsigned overhead_us = acted ? 50u : translucent ? 53u : 21u;
        const unsigned cycles = acted ? work.recolored : translucent ? work.mixed : work.plain;
        sprite_us = overhead_us - slot_us + (cycles + DRAW_CYCLES_PER_US / 2) / DRAW_CYCLES_PER_US;
    }
    scene->raster_us += sprite_us;
    if (!draw_cel(scene, ICON, sprite, x + TILE, y + TILE,
                  acted ? 8u : translucent ? 9u : 16u, acted ? 0 : -1)) return false;
    uint8_t poison = actor->poison_turns;
    if (field && field->cure_target == actor && field->cure_kind == FDPS_FIELD_CURE_POISON) poison = 0;
    const uint8_t statuses[] = {actor->defense_boost, actor->attack_boost, actor->accuracy_boost,
                                cured ? 0 : poison, cured ? 0 : actor->bytes_27_36[0]};
    unsigned count = 0;
    for (unsigned status = 0; status < SDL_arraysize(statuses); ++status) count += statuses[status] != 0;
    if (count) {
        unsigned selected = (tick / 25) % count;
        for (unsigned status = 0; status < SDL_arraysize(statuses); ++status) {
            if (!statuses[status] || selected-- != 0) continue;
            /* sub_2CCD0 @0x2ccd0 选出状态标记后，再由普通绘制入口写入 24×11 像素。 */
            if (measured && fdps_cel_frame_work(&scene->images[STATUS].cel, status, &work) == 0)
                scene->raster_us += 3u + (work.plain + DRAW_CYCLES_PER_US / 2) / DRAW_CYCLES_PER_US;
            return draw_cel(scene, STATUS, status, x + TILE, y + TILE + 13, 16, -1);
        }
    }
    return true;
}

static void draw_glyph_to(uint8_t *pixels, size_t size, size_t pitch, size_t pos, const uint8_t *glyph, uint8_t color) {
    for (unsigned y = 0; y < 16; ++y) {
        unsigned bits = ((unsigned)glyph[2 * y] << 8) | glyph[2 * y + 1];
        for (unsigned x = 0; x < 16 && pos + x < size; ++x)
            if (bits & (0x8000u >> x)) pixels[pos + x] = color;
        pos += pitch;
    }
}

static void draw_glyph(uint8_t *pixels, size_t pos, const uint8_t *glyph, uint8_t color) {
    draw_glyph_to(pixels, VGA_W * VGA_H, VGA_STRIDE, pos, glyph, color);
}

/* sub_1BA40 @0x1ba40 调用 sub_1FF60 @0x1ff60，把演员文字直接绘制到画面左上方。 */
bool fdps_opening_scene_draw_cast_caption(const fdps_opening_scene *scene, uint8_t *pixels) {
    unsigned x = 0, y = 2;
    for (size_t i = 0; i < scene->dialogue.count; ++i) {
        const unsigned word = scene->dialogue.words[i];
        if (word == FDPS_TEXT_LINE) {
            x = 0;
            y += FONT_LINE;
            continue;
        }
        if (word > INT16_MAX || x + 16 >= VGA_W || y + 16 >= VGA_H)
            return SDL_SetError("Invalid ending cast caption");
        const uint8_t *glyph = scene->font + word * FD_GLYPH16_SIZE;
        const size_t pos = y * VGA_STRIDE + x;
        draw_glyph(pixels, pos + VGA_STRIDE + 1, glyph, 109);
        draw_glyph(pixels, pos, glyph, 208);
        x += 16;
    }
    return true;
}

static bool draw_cursor_cell(fdps_opening_scene *scene, unsigned frame, int x, int y, unsigned *cycles) {
    if (x < 0 || x >= VIEW_WIDTH || y < 0 || y >= VIEW_HEIGHT) return true;
    if (cycles) {
        fdps_cel_raster_work work;
        if (fdps_cel_frame_work(&scene->images[CURSOR].cel, frame, &work) != 0)
            return SDL_SetError("Invalid range cursor frame %u", frame);
        /* sub_2CC20 @0x2cc20 的坐标检查和调用约 3 µs，CEL 本身按编码段计时。 */
        *cycles += 3u * DRAW_CYCLES_PER_US + work.plain;
    }
    return draw_cel(scene, CURSOR, frame, x + TILE, y + TILE, 16, -1);
}

/* sub_2C6A0 @0x2c6a0 从 CUSOR.CEL 拼出法术范围。 */
static bool draw_spell_cursor(fdps_opening_scene *scene, int x, int y, unsigned area, unsigned *cycles) {
    /* 面积加二超过模式 6 时，原版的 switch 直接返回。 */
    if (area > 4) return true;
    if (area > 3) return SDL_SetError("Invalid spell cursor area %u", area);
    if (!draw_cursor_cell(scene, area == 1 ? 14 : 1, x, y, cycles)) return false;
    if (!area) return true;
    for (unsigned i = 0; i < SDL_arraysize(cursor_axis); ++i)
        if (!draw_cursor_cell(scene, i + 2, x + (int)area * TILE * cursor_axis[i].x, y + (int)area * TILE * cursor_axis[i].y, cycles))
            return false;
    if (area == 1) return true;
    for (unsigned i = 0; i < SDL_arraysize(cursor_corner); ++i) {
        const int dx = TILE * cursor_corner[i].x, dy = TILE * cursor_corner[i].y;
        if (!draw_cursor_cell(scene, i + 6, x + dx, y + (int)(area - 1) * dy, cycles) ||
            (area == 3 && !draw_cursor_cell(scene, i + 6, x + 2 * dx, y + dy, cycles))) return false;
    }
    for (unsigned i = 0; i < SDL_arraysize(cursor_axis); ++i)
        if (!draw_cursor_cell(scene, i + 10, x + (int)(area - 1) * TILE * cursor_axis[i].x,
                              y + (int)(area - 1) * TILE * cursor_axis[i].y, cycles)) return false;
    if (area == 3) {
        for (unsigned i = 0; i < SDL_arraysize(cursor_corner); ++i)
            if (!draw_cursor_cell(scene, cursor_inner[i], x + TILE * cursor_corner[i].x, y + TILE * cursor_corner[i].y, cycles)) return false;
    }
    return true;
}

static bool paint_world(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time, bool cursor,
                        const fdps_session *range, const fdps_field_view *field) {
    const bool item_target = field && field->mode == FDPS_FIELD_ITEM_TARGET;
    const bool spell_target = field && field->mode == FDPS_FIELD_SPELL_TARGET;
    const bool attack_range = item_target || spell_target || (field && field->mode == FDPS_FIELD_TARGET);
    const bool has_background = view.scene->layer_count == 2 && !scene->second_layer_in_front;
    const bool measured_raster = field && field->measured_raster;
    /* sub_2BF60 @0x2bf60 在光标与单位前画优先级小于 10 的层，随后画大于 10 的层。 */
    unsigned map_start_us = 0;
    if (has_background && !draw_tile_layer(scene, second_layer_view(scene, view), time, NULL, false,
                                          measured_raster, 1, 0, &map_start_us))
        return false;
    unsigned map_ready_us;
    if (!draw_tile_layer(scene, view, time, range, attack_range, measured_raster, 0, map_start_us, &map_ready_us))
        return false;
    int cx = view.cursor_x - view.camera_x, cy = view.cursor_y - view.camera_y;
    const bool item_cursor = item_target || (field && field->mode == FDPS_FIELD_PHASE_ITEM_CURSOR);
    unsigned cursor_us = cursor ? MAP_CURSOR_US : 0;
    if (cursor) {
        if (spell_target && field->self_centered_spell) {
            if (!draw_cursor_cell(scene, 0, cx, cy, NULL)) return false;
        } else if (spell_target || item_target || (field && field->mode == FDPS_FIELD_PHASE_SPELL_CURSOR)) {
            unsigned cycles = 0;
            const bool timed = measured_raster && scene->read_clock;
            if (!draw_spell_cursor(scene, cx, cy, field->spell_area, timed ? &cycles : NULL)) return false;
            if (timed) cursor_us = (cycles + DRAW_CYCLES_PER_US / 2) / DRAW_CYCLES_PER_US;
        } else if (!draw_cursor_cell(scene, item_cursor ? 1 : 0, cx, cy, NULL)) return false;
    }
    const fdps_active_snapshot *snapshot = &view.scene->snapshot;
    scene->raster_us = map_ready_us + cursor_us;
    for (unsigned pass = 0; pass < 2; ++pass)
        for (unsigned i = 0; i < snapshot->header.actor_count; ++i)
            if (!draw_actor(scene, view, time.actor_steps, pass == 0, &snapshot->actors[i], field)) return false;
    if (scene->second_layer_in_front) {
        if (!draw_tile_layer(scene, second_layer_view(scene, view), time, range, attack_range,
                             measured_raster, 1, scene->raster_us, NULL))
            return false;
        scene->raster_us += FOREGROUND_LAYER_US;
        (void)read_draw_clock(scene, time.clock, scene->raster_us);
    }
    return true;
}

static bool draw_world(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time, bool cursor,
                       world_surface surface, const fdps_session *range, const fdps_field_view *field) {
    if (surface == WORLD_CONFIRMATION && scene->fixed_portrait) surface = WORLD_DIALOGUE;
    const bool same_map = scene->stage == view.scene->snapshot.header.stage;
    const bool reuse = surface == WORLD_DIALOGUE && scene->dialogue_world_ready && same_map;
    scene->dialogue_world_ready = false;
    if (scene->stage != view.scene->snapshot.header.stage && !load_map(scene, view.scene)) return false;
    /* sub_2BEB0 @0x2beb0 的跳过像素保留地图工作区，sub_17990 @0x17990 在消息位图之后分配地图。 */
    if (surface == WORLD_FIELD || surface == WORLD_CONFIRMATION) {
        scene->work = scene->field_pages + (surface == WORLD_CONFIRMATION ? MESSAGE_BUFFER_SPAN : 0);
        return paint_world(scene, view, time, cursor, range, field);
    }
    scene->work = scene->temporary;
    /* ICON15 的 sub_203D0 @0x203d0 在消息位图占用通常的地图区时，于 0x20459 重用收框时的 VGA 页。 */
    if (scene->stage == 15 && !scene->fixed_portrait) {
        if (surface == WORLD_DIALOGUE) scene->work = scene->field_pages;
        return paint_world(scene, view, time, cursor, range, field);
    }
    if (reuse)
        return paint_world(scene, view, time, cursor, range, field);
    SDL_memset(scene->work, 0, WORLD_BYTES);
    if (surface == WORLD_DIALOGUE) {
        /* sub_203D0 @0x203d0 首帧的地图工作区接在消息位图之后，透明图块保留底色。 */
        /* 重建保留像素沿用已有相位，实际地图绘制才读取游戏时钟。 */
        fdps_opening_clock_reader read_clock = scene->read_clock;
        const unsigned range_phase = scene->range_phase;
        scene->read_clock = NULL;
        const bool seeded = paint_world(scene, view, time, cursor, range, field);
        scene->read_clock = read_clock;
        scene->range_phase = range_phase;
        if (!seeded) return false;
        const size_t retained = WORLD_BYTES - MESSAGE_BUFFER_SPAN;
        SDL_memmove(scene->work, scene->work + MESSAGE_BUFFER_SPAN, retained);
        SDL_memset(scene->work + retained, 0, MESSAGE_BUFFER_SPAN);
    }
    return paint_world(scene, view, time, cursor, range, field);
}

static void copy_view(const fdps_opening_scene *scene, uint8_t pixels[VGA_W * VGA_H]) {
    SDL_memset(pixels, 0, VGA_W * VGA_H);
    for (unsigned y = 0; y < VIEW_HEIGHT; ++y)
        SDL_memcpy(pixels + (y + VIEW_Y) * VGA_STRIDE + VIEW_X, scene->work + (y + TILE) * WORK_WIDTH + TILE,
                   VIEW_WIDTH);
}

static unsigned number_glyph(char digit) {
    return digit == '+' ? 10u : digit == '-' ? 11u : digit == '?' ? 12u : (unsigned)(digit - '0');
}

static unsigned hud_cel_work(const fdps_opening_scene *scene, unsigned image, unsigned frame) {
    fdps_cel_raster_work work;
    return fdps_cel_frame_work(&scene->images[image].cel, frame, &work) == 0 ? work.plain : 0;
}

/* sub_17530 @0x17530 使用 NUMBER.CEL 的 13 帧一组色号。 */
static bool draw_field_number(fdps_opening_scene *scene, const char *digits, int x, int y, unsigned color,
                              unsigned *cycles) {
    for (; *digits; ++digits, x += 6) {
        const unsigned frame = 13u * color + number_glyph(*digits);
        if (!draw_cel(scene, NUMBER, frame, x, y, 16, -1)) return false;
        if (cycles) *cycles += hud_cel_work(scene, NUMBER, frame);
    }
    return true;
}

/* sub_2DCF0 @0x2dcf0 用地形 CEL 和在场单位显示光标处的信息，小像读取原始时钟。 */
static bool draw_field_hud(fdps_opening_scene *scene, fdps_opening_view view, unsigned tick, const fdps_field_view *field) {
    const fdps_saved_cell cell = {(uint8_t)(view.cursor_x / TILE), (uint8_t)(view.cursor_y / TILE)};
    const int col = (view.cursor_x - view.camera_x) / TILE, row = (view.cursor_y - view.camera_y) / TILE;
    if (row > 4 && col < 2) scene->hud_x = 292;
    if (row > 4 && col > 10) scene->hud_x = 25;
    const int x = scene->hud_x;
    int32_t attack, defense;
    if (!fdps_resume_terrain_modifiers(view.scene, cell, &attack, &defense)) return false;
    const fdps_resume_layer *layer = &view.scene->layers[0];
    const unsigned tile = layer->tiles[(size_t)cell.y * layer->width + cell.x];
    const bool timed = scene->stage == 0 && field && field->measured_raster &&
        (field->mode == FDPS_FIELD_FREE || field->mode == FDPS_FIELD_SELECT_LANDING ||
         field->mode == FDPS_FIELD_TARGET || field->mode == FDPS_FIELD_HUD);
    unsigned cycles = timed ? hud_cel_work(scene, FIELD_HUD, 0) + hud_cel_work(scene, MAP, tile) : 0;
    char ap[12], dp[12];
    SDL_snprintf(ap, sizeof(ap), "%+d", (int)attack);
    SDL_snprintf(dp, sizeof(dp), "%+d", (int)defense);
    if (!draw_cel(scene, FIELD_HUD, 0, x, 160, 16, -1) || !draw_cel(scene, MAP, tile, x + 9, 175, 16, -1) ||
        !draw_field_number(scene, ap, x + 19, 164, 0, timed ? &cycles : NULL) ||
        !draw_field_number(scene, dp, x + 19, 203, 0, timed ? &cycles : NULL)) return false;
    const fdps_saved_unit *actor = fdps_resume_actor_at(view.scene, cell.x, cell.y);
    const fdps_active_snapshot *snapshot = &view.scene->snapshot;
    const unsigned skipped = actor ? (unsigned)(actor - snapshot->actors) : snapshot->header.actor_count;
    if (field && field->walking) {
        const fdps_saved_cell landing = field->walking_cell;
        if (landing.x == cell.x && landing.y == cell.y) actor = field->walking;
        else if (actor == field->walking) actor = NULL;
    }
    /* sub_2DAA0 @0x2daa0 按顺序查找光标下的单位。首关地形栏的固定耗时与 CEL 工作量分开计算。 */
    const unsigned hud_setup = timed ? 127u + 3u * skipped + (cycles + DRAW_CYCLES_PER_US / 2) / DRAW_CYCLES_PER_US :
                                      HUD_ICON_US;
    if (!actor) {
        /* sub_2DCF0 @0x2dcf0 读档时即使光标下无单位，也会完成地形图块和攻防数字。 */
        if (timed) scene->raster_us += hud_setup;
        else if (scene->stage == 0 && field && field->measured_raster) scene->raster_us += 650u;
        return true;
    }
    const unsigned hp = fdps_save_unit_hp(actor);
    char value[5];
    if (hp < 10000) SDL_snprintf(value, sizeof(value), "%04u", hp);
    else SDL_strlcpy(value, "????", sizeof(value));
    /* sub_2DCF0 @0x2deaf 在绘制地形栏、两组数字并查找光标下单位后读取时钟。 */
    const unsigned hud_us = scene->raster_us + hud_setup;
    const unsigned clock = read_draw_clock(scene, tick, hud_us), phase = idle_phase(clock);
    if (scene->read_clock && field && (timed || field->mode == FDPS_FIELD_FREE || field->mode == FDPS_FIELD_TARGET))
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field HUD (%u,%u) clock=%u phase=%u setup_us=%u",
                     (unsigned)cell.x, (unsigned)cell.y, clock, phase, hud_setup);
    const unsigned icon = 12u * actor->icon_id + phase;
    cycles = timed ? hud_cel_work(scene, ICON, icon) : 0;
    if (!draw_cel(scene, ICON, icon, x + 9, 175, 16, -1) ||
        !draw_field_number(scene, value, x + 9, 190, hp == fdps_save_unit_max_hp(actor) ? 0 : 3,
                           timed ? &cycles : NULL)) return false;
    /* @0x2df20 与 @0x2df6c 写完小像和 HP 后才回到 sub_2BEB0 检查回扫。 */
    if (timed) scene->raster_us = hud_us + 65u + (cycles + DRAW_CYCLES_PER_US / 2) / DRAW_CYCLES_PER_US;
    return true;
}

/* sub_15BE0 @0x15be0 循环命令图标的八格 DAC，地图混色仍用原始基色。 */
void fdps_opening_scene_menu_palette(uint8_t palette[VGA_PALETTE_SIZE], unsigned phase) {
    for (unsigned i = 0; i < 8; ++i) {
        unsigned at = (i + phase) & 15u;
        SDL_memcpy(palette + 3 * (8 + i), menu_palette[at], 3);
    }
}

/* sub_15860 @0x15860 按原点绘制 COMMAND.CEL 的底板和命令图案，再重绘中央单位。 */
static bool draw_field_menu(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time,
                            const fdps_field_view *field) {
    const uint8_t *labels = field->mode == FDPS_FIELD_UNIT_MENU ? unit_menu_frames :
                            field->mode == FDPS_FIELD_ITEM_MENU ? item_menu_frames :
                            field->mode == FDPS_FIELD_SETTINGS_MENU ? settings_menu_frames :
                            field->mode == FDPS_FIELD_SAVE_MENU ? save_menu_frames : system_menu_frames;
    const fdps_saved_active_header *header = &view.scene->snapshot.header;
    const uint8_t options[] = {header->cd_music, header->wave_effects, header->battle_animations, header->show_terrain_info};
    const double angle = field->radius * (double)0.06544979f;
    const int horizontal = (int)(field->radius * SDL_cos(angle)), vertical = (int)(field->radius * SDL_sin(angle));
    const int dx[] = {-horizontal, -vertical, vertical, horizontal};
    const int dy[] = {-vertical, horizontal, -horizontal, vertical};
    for (unsigned i = 0; i < SDL_arraysize(dx); ++i) {
        int x = TILE + view.cursor_x - view.camera_x + dx[i], y = TILE + view.cursor_y - view.camera_y + dy[i];
        if (x < 0 || x >= TILE + VIEW_WIDTH || y < 0 || y >= TILE + VIEW_HEIGHT) continue;
        unsigned disabled = (field->disabled >> i) & 1u;
        if (!draw_cel(scene, COMMAND, (i == field->selected ? 26 : 27) + disabled, x, y, 16, -1) ||
            !draw_cel(scene, COMMAND, labels[i] + 36 * (field->mode == FDPS_FIELD_SETTINGS_MENU ? !options[i] : disabled),
                      x, y, 16, -1)) return false;
        scene->raster_us += 2 * ACTOR_CEL_US;
    }
    return !field->walking || draw_actor(scene, view, time.actor_steps, false, field->walking, field);
}

/* sub_17CA0 @0x17ca0 依次覆盖资金、人数、条件、标题四块，仅复制落在地图视口内的行。 */
static bool draw_information(const fdps_opening_scene *scene, unsigned step, uint8_t *pixels) {
    _Static_assert(SDL_arraysize(information_open_y[0]) == FDPS_INFORMATION_OPEN_STEPS, "information opening");
    _Static_assert(SDL_arraysize(information_close_y[0]) == FDPS_INFORMATION_CLOSE_STEPS, "information closing");
    if (!scene->information || step >= FDPS_INFORMATION_OPEN_STEPS + FDPS_INFORMATION_CLOSE_STEPS)
        return SDL_SetError("Invalid information panel frame");
    for (unsigned i = 0; i < SDL_arraysize(information_pieces); ++i) {
        const uint8_t *piece = information_pieces[i];
        const int y = step < FDPS_INFORMATION_OPEN_STEPS ? information_open_y[i][step] :
                      information_close_y[i][step - FDPS_INFORMATION_OPEN_STEPS];
        const int bottom = SDL_min(VIEW_Y + VIEW_HEIGHT, y + piece[3]);
        for (int row = SDL_max(VIEW_Y, y); row < bottom; ++row) {
            const size_t src = (piece[1] + row - y) * INFORMATION_WIDTH + piece[0];
            SDL_memcpy(pixels + row * VGA_STRIDE + 56 + piece[0], scene->information + src, piece[2]);
        }
    }
    return true;
}

/* sub_2BEB0 @0x2beb0 输出地图，sub_2C6A0 @0x2c6a0 在等待时绘制普通光标。 */
bool fdps_opening_scene_draw_field(fdps_opening_scene *scene, const fdps_session *session, fdps_opening_frame_time time,
                                   const fdps_field_view *field, uint8_t pixels[VGA_W * VGA_H]) {
    const fdps_resume_state *state = &session->active;
    const fdps_saved_active_header *header = &state->snapshot.header;
    const fdps_saved_cell cursor = fdps_session_cursor(session);
    fdps_opening_view view = {state, field ? field->camera_x : header->camera.x * TILE,
                                   field ? field->camera_y : header->camera.y * TILE, cursor.x * TILE, cursor.y * TILE,
                                   field ? field->ray : NULL};
    fdps_field_mode mode = field ? field->mode : FDPS_FIELD_FREE;
    const bool targeting = mode == FDPS_FIELD_TARGET || mode == FDPS_FIELD_ITEM_TARGET || mode == FDPS_FIELD_SPELL_TARGET;
    const bool player_cursor = mode == FDPS_FIELD_FREE || mode == FDPS_FIELD_SELECT_LANDING || targeting;
    const bool phase_cursor = mode == FDPS_FIELD_PHASE_CURSOR || mode == FDPS_FIELD_PHASE_ITEM_CURSOR ||
                              mode == FDPS_FIELD_PHASE_SPELL_CURSOR;
    if (phase_cursor || targeting) {
        view.cursor_x = field->cursor_x;
        view.cursor_y = field->cursor_y;
    }
    const fdps_session *range = mode == FDPS_FIELD_SELECT_LANDING || targeting ? session : NULL;
    /* sub_15860 @0x15973 重画菜单底图，sub_2C6A0 @0x2c6ac 在影子和单位下方画普通光标。 */
    const bool menu_cursor = mode == FDPS_FIELD_UNIT_MENU && field->menu_cursor;
    if (!draw_world(scene, view, time, player_cursor || phase_cursor || menu_cursor, WORLD_FIELD, range, field)) return false;
    if (mode == FDPS_FIELD_UNIT_MENU || mode == FDPS_FIELD_SYSTEM_MENU || mode == FDPS_FIELD_ITEM_MENU ||
        mode == FDPS_FIELD_SAVE_MENU || mode == FDPS_FIELD_SETTINGS_MENU) {
        if (!draw_field_menu(scene, view, time, field)) return false;
    } else if ((player_cursor || mode == FDPS_FIELD_HUD) && mode != FDPS_FIELD_ITEM_TARGET &&
               mode != FDPS_FIELD_SPELL_TARGET && header->show_terrain_info &&
               !draw_field_hud(scene, view, time.clock, field)) return false;
    copy_view(scene, pixels);
    return mode != FDPS_FIELD_INFORMATION || draw_information(scene, field->information_step, pixels);
}

/* sub_2E160 @0x2e160 在战场镜头和全图中心间插值。sub_2E710 @0x2e710 以 1/128 像素采样基础图层。 */
bool fdps_opening_scene_overview(const fdps_resume_state *state, const fdps_field_view *field,
                                 unsigned step, int marker, uint8_t pixels[VGA_W * VGA_H]) {
    if (!step || step > FDPS_OVERVIEW_ZOOM_STEPS || marker < -1 || marker > 7)
        return SDL_SetError("Invalid field overview step");
    const fdps_resume_layer *layer = &state->layers[0];
    const int width = (int)layer->width, height = (int)layer->height;
    const int spacing = height > 40 ? 3 : 4, scale = 128 + (int)step * (height > 40 ? 896 : 640) / 7;
    const int tile = TILE * 128;
    const int origin_x = (2 * (field->camera_x / TILE) + 13) * (tile / 2);
    const int origin_y = (2 * (field->camera_y / TILE) + 8) * (tile / 2);
    const int center_x = origin_x + (int)(step + 1) * (width * (tile / 2) - origin_x) / 8;
    const int center_y = origin_y + (int)(step + 1) * (height * (tile / 2) - origin_y) / 8;
    SDL_memset(pixels, 0, VGA_W * VGA_H);
    for (int y = 0; y < VIEW_HEIGHT; ++y) {
        const int sy = center_y + (y - VIEW_HEIGHT / 2) * scale;
        if (sy < 0 || sy >= height * tile) continue;
        const unsigned row = (unsigned)(sy / 128 % TILE) * TILE;
        uint8_t *dst = pixels + (VIEW_Y + y) * VGA_STRIDE + VIEW_X;
        for (int x = 0; x < VIEW_WIDTH; ++x) {
            const int sx = center_x + (x - VIEW_WIDTH / 2) * scale;
            if (sx < 0 || sx >= width * tile) continue;
            const fdps_tile_preview *image = fdps_resume_tile_at(state, (unsigned)(sx / tile), (unsigned)(sy / tile));
            if (!image) return SDL_SetError("Missing field overview tile");
            dst[x] = image->indices[row + (unsigned)(sx / 128 % TILE)];
        }
    }
    if (marker < 0) return true;
    /* sub_2E5E0 @0x2e5e0 在阵营标记后覆盖光标格，每格右边和下边各留一个像素。 */
    const fdps_active_snapshot *snapshot = &state->snapshot;
    for (unsigned i = 0; i <= snapshot->header.actor_count; ++i) {
        fdps_saved_cell cell = snapshot->header.cursor;
        unsigned color = 130;
        if (i < snapshot->header.actor_count) {
            const fdps_saved_unit *unit = &snapshot->actors[i];
            if (unit->flags & FDPS_SAVED_UNIT_ABSENT) continue;
            if (unit->side >= SDL_arraysize(overview_side_colors)) return SDL_SetError("Unknown field overview side");
            cell = unit->cell;
            color = overview_side_colors[unit->side];
        }
        const int x = VGA_W / 2 - width * spacing / 2 + cell.x * spacing;
        const int y = VGA_H / 2 - height * spacing / 2 + cell.y * spacing;
        const SDL_Rect dot = {x, y, spacing - 1, spacing - 1}, screen = {0, 0, VGA_W, VGA_H};
        SDL_Rect visible;
        if (SDL_GetRectIntersection(&dot, &screen, &visible))
            for (int dy = 0; dy < visible.h; ++dy)
                SDL_memset(pixels + (visible.y + dy) * VGA_STRIDE + visible.x, (int)color + marker, visible.w);
    }
    return true;
}

/* sub_2BF60 @0x2bf60 依绘制顺序读地形和单位时钟，sub_2DCF0 @0x2dcf0 稍后读取小像时钟。 */
bool fdps_opening_scene_draw_field_timed(fdps_opening_scene *scene, const fdps_session *session,
                                         const fdps_field_view *field, fdps_opening_frame_time *time,
                                         fdps_opening_clock_reader read_clock, void *clock_context,
                                         unsigned *ready_us, uint8_t pixels[VGA_W * VGA_H]) {
    /* sub_2C330 @0x2c61d 对首关选敌格逐格混色。按 CEL 工作量取时，保留小像和地形栏的读取边界。 */
    fdps_field_view timed_field = *field;
    if (field->mode == FDPS_FIELD_TARGET && session->active.snapshot.header.stage != 27)
        timed_field.measured_raster = true;
    scene->time.clock = time->clock;
    scene->read_clock = read_clock;
    scene->clock_context = clock_context;
    const bool ok = fdps_opening_scene_draw_field(scene, session, scene->time, &timed_field, pixels);
    scene->read_clock = NULL;
    scene->clock_context = NULL;
    *time = scene->time;
    if (ok && ready_us) *ready_us = scene->raster_us;
    return ok;
}

/* sub_2A2B0 @0x2a2b0 和 sub_23E20 @0x23e20 在关卡编号 15 的首次读档中复用同一工作区。
 * 该关地形 CEL 从厂标 SAF 的起点覆盖，紧随其后的地图工作区先被 sub_23050 @0x23050 读入小像索引。 */
bool fdps_opening_scene_seed_title_resume(fdps_opening_scene *scene, const fdps_resume_state *state) {
    if (state->snapshot.header.stage != 15 || state->layer_count != 1) return true;
    enum { INDEX_OFFSET = 15, INDEX_BYTES = 10608 };
    const scene_image *icon = &scene->images[ICON];
    const fdps_vfs_entry *tiles = fdps_vfs_find(&scene->terrain.index, "M150.CEL");
    if (!tiles || icon->size < INDEX_OFFSET + INDEX_BYTES)
        return SDL_SetError("Cannot restore title battlefield workspace");
    scene_archive misc = {0};
    bool ok = open_archive(&misc, scene->disc, "MISC.VFS");
    if (ok) {
        const fdps_vfs_entry *logo = fdps_vfs_find(&misc.index, "LOGO.SAF");
        const uint64_t offset = ((uint64_t)tiles->size + 3u) / 4u * 4u + 4u + INDEX_BYTES;
        const size_t remaining = WORLD_BYTES - INDEX_BYTES;
        ok = seek_entry(&misc, logo) && offset + remaining <= logo->size &&
             SDL_SeekIO(misc.file, (long)(logo->offset + offset), SDL_IO_SEEK_SET) >= 0 &&
             SDL_ReadIO(misc.file, scene->field_pages + INDEX_BYTES, remaining) == remaining;
        if (!ok) SDL_SetError("Cannot read title battlefield workspace from LOGO.SAF");
    }
    close_archive(&misc);
    if (ok) SDL_memcpy(scene->field_pages, icon->bytes + INDEX_OFFSET, INDEX_BYTES);
    return ok;
}

/* sub_1EB00 @0x1eb00 读阵营 SAF 后释放资源，下一次战场绘制复用同一地址。 */
void fdps_opening_scene_store_phase(fdps_opening_scene *scene, const fdps_saf *clip) {
    SDL_memcpy(scene->field_pages, clip->data, SDL_min(clip->size, sizeof(scene->field_pages)));
}

/* sub_1EB00 @0x1eb00 在同一张战场底图上混入 1 至 5 份黑色。 */
void fdps_opening_scene_dim_field(const fdps_opening_scene *scene, const uint8_t *background,
                                 unsigned darkness, uint8_t *pixels) {
    for (size_t i = 0; i < VGA_W * VGA_H; ++i)
        pixels[i] = fdps_saf_palette_mix(&scene->mix, 0, background[i], darkness);
}

/* sub_1ECF0 @0x1ecf0 合成整帧，sub_26E00 @0x26e00 和 sub_1E840 @0x1e840 只更新战场视口。 */
bool fdps_opening_scene_field_saf(const fdps_opening_scene *scene, const fdps_saf *saf, unsigned index,
                                  int x, int y, bool within_viewport, uint8_t *pixels, size_t *drawn_tiles) {
    const size_t inset = within_viewport ? VIEW_Y * VGA_STRIDE + VIEW_X : 0;
    fdps_saf_frame frame;
    return (fdps_saf_read_frame(saf, index, &frame) == 0 &&
            fdps_saf_blit_frame_counted(saf, &frame, pixels + inset, within_viewport ? VIEW_WIDTH : VGA_W,
                                        within_viewport ? VIEW_HEIGHT : VGA_H, VGA_STRIDE, VGA_W * VGA_H - inset,
                                        x, y, &scene->mix, drawn_tiles, NULL) == FDPS_SAF_BLIT_OK) ||
           SDL_SetError("Cannot draw original field SAF frame %u", index);
}

/* sub_1CB00 @0x1cb00 拼接 EASYBAR.CEL，sub_1CDC0 @0x1cdc0 先对地图、再对色号 26 混色。 */
void fdps_opening_scene_field_short_bar(const fdps_opening_scene *scene, int x, int y, unsigned width,
                                         const uint8_t *filled, const uint8_t *empty, unsigned step, uint8_t *pixels) {
    const int left = SDL_max(x, VIEW_X), right = SDL_min(x + FDPS_SHORT_BAR_WIDTH, VIEW_X + VIEW_WIDTH);
    if (left >= right) return;
    if (width > FDPS_SHORT_BAR_FILL) width = FDPS_SHORT_BAR_FILL;
    for (int dy = SDL_max(0, VIEW_Y - y); dy < SDL_min(FDPS_SHORT_BAR_HEIGHT, VIEW_Y + VIEW_HEIGHT - y); ++dy) {
        const unsigned row = (unsigned)dy * FDPS_SHORT_BAR_WIDTH;
        uint8_t bar[FDPS_SHORT_BAR_WIDTH];
        SDL_memcpy(bar, filled + row, 2 + width);
        if (width < FDPS_SHORT_BAR_FILL)
            SDL_memcpy(bar + 2 + width, empty + row + 2 + width, FDPS_SHORT_BAR_FILL - width);
        SDL_memcpy(bar + FDPS_SHORT_BAR_FILL, filled + row + FDPS_SHORT_BAR_FILL, 2);
        uint8_t *dst = pixels + (y + dy) * VGA_STRIDE + left;
        const uint8_t *src = bar + (left - x);
        const int count = right - left;
        if (step >= FDPS_SHORT_BAR_INTRO) {
            /* sub_2F390 @0x2f390 跳过血条图案的透明色 0。 */
            for (int dx = 0; dx < count; ++dx)
                if (src[dx]) dst[dx] = src[dx];
        } else {
            const unsigned weight = 16 - (step % 3u) * 6u;
            for (int dx = 0; dx < count; ++dx)
                if (src[dx]) dst[dx] = fdps_saf_palette_mix(&scene->mix, src[dx], step < 3 ? dst[dx] : 26, weight);
        }
    }
}

/* sub_28610 @0x28610 和 sub_2A960 @0x2a960 强制所有层使用同一档调色板混色。 */
bool fdps_opening_scene_mix_full_saf(const fdps_opening_scene *scene, const fdps_saf *saf, unsigned index,
                                    unsigned source_weight, uint8_t *pixels) {
    fdps_saf_frame frame;
    return (fdps_saf_read_frame(saf, index, &frame) == 0 &&
            fdps_saf_blit_frame_mixed(saf, &frame, pixels, VGA_W, VGA_H, VGA_STRIDE, VGA_W * VGA_H,
                                      0, 0, &scene->mix, source_weight) == FDPS_SAF_BLIT_OK) ||
           SDL_SetError("Cannot mix original full-screen SAF frame %u", index);
}

/* sub_2A960 @0x2a960 用色号 111 混合冻结的战场，然后混入第 0 帧并覆盖最后一帧。 */
bool fdps_opening_scene_defeat_fade(const fdps_opening_scene *scene, const fdps_saf *saf,
                                    const uint8_t *background, unsigned step, uint8_t *pixels) {
    if (step >= 16) return SDL_SetError("Invalid defeat fade step");
    for (size_t i = 0; i < VGA_W * VGA_H; ++i)
        pixels[i] = fdps_saf_palette_mix(&scene->mix, 111, background[i], step);
    return fdps_opening_scene_mix_full_saf(scene, saf, 0, step, pixels) &&
           fdps_opening_scene_field_saf(scene, saf, 31, 0, 0, false, pixels, NULL);
}

/* sub_205B0 @0x205b0 和 sub_20820 @0x20820 共用六个混色高度。 */
_Static_assert(SDL_arraysize(message_slide_top) == FDPS_MESSAGE_SLIDE_STEPS, "Message slide extent");

unsigned fdps_opening_scene_message_slide_rows(unsigned step) {
    return step < FDPS_MESSAGE_SLIDE_STEPS ? SDL_min(MESSAGE_HEIGHT, VGA_H - message_slide_top[step]) : 0;
}

/* sub_205B0 @0x205b0 与 sub_20820 @0x20820 在六次垂直回扫中升降原版对白框。 */
bool fdps_opening_scene_slide_message(fdps_opening_scene *scene, const uint8_t *background,
                                      unsigned step, uint8_t *pixels) {
    if (step > FDPS_MESSAGE_SLIDE_STEPS) return SDL_SetError("Invalid original message slide step");
    SDL_memcpy(pixels, background, VGA_W * VGA_H);
    if (step == FDPS_MESSAGE_SLIDE_STEPS) {
        /* sub_205B0 @0x205b0 在六次混色后提交一次不混色的对白框。 */
        const size_t offset = MESSAGE_Y * VGA_STRIDE + MESSAGE_X;
        return fdps_cel_decode(&scene->images[MESSAGE].cel, 0, pixels + offset,
                               VGA_STRIDE, VGA_W * VGA_H - offset) == 0 || SDL_SetError("Cannot open field message");
    }
    uint8_t *bitmap = scene->temporary;
    SDL_memset(bitmap, 0, MESSAGE_BITMAP_BYTES);
    if (fdps_cel_decode(&scene->images[MESSAGE].cel, 0, bitmap, MESSAGE_WIDTH, MESSAGE_BITMAP_BYTES) != 0)
        return SDL_SetError("Cannot draw field message slide");
    const unsigned rows = fdps_opening_scene_message_slide_rows(step);
    for (unsigned y = 0; y < rows; ++y) {
        size_t dst = (message_slide_top[step] + y) * VGA_STRIDE + MESSAGE_X;
        for (unsigned x = 0; x < MESSAGE_WIDTH; ++x)
            pixels[dst + x] = fdps_saf_palette_mix(&scene->mix, bitmap[y * MESSAGE_WIDTH + x],
                                                   background[dst + x], 2 * step + 5);
    }
    return true;
}

/* sub_2BEB0 @0x2beb0 按当前镜头与光标绘图，sub_2BF60 逐单位取时钟。 */
bool fdps_opening_scene_draw_map_view(fdps_opening_scene *scene, fdps_opening_view view, unsigned clock,
                                      fdps_opening_clock_reader read_clock, void *clock_context,
                                      fdps_resume_overlay overlay, unsigned *ready_us, uint8_t *pixels) {
    const fdps_saved_active_header *header = &view.scene->snapshot.header;
    const unsigned previous_steps = scene->time.actor_steps;
    scene->time.clock = clock;
    scene->read_clock = read_clock;
    scene->clock_context = clock_context;
    const bool drawn = draw_world(scene, view, scene->time, overlay == FDPS_RESUME_CURSOR, WORLD_FIELD, NULL, NULL) &&
        (overlay != FDPS_RESUME_TERRAIN || !header->show_terrain_info || draw_field_hud(scene, view, clock, NULL));
    scene->read_clock = NULL;
    scene->clock_context = NULL;
    if (drawn) {
        copy_view(scene, pixels);
        if (ready_us) *ready_us = scene->raster_us;
        if (read_clock)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS resume drawing HUD=%u clock=%u actors=%u->%u actor_clock=%u tiles=%u tile_clock=%u",
                         (unsigned)(overlay == FDPS_RESUME_TERRAIN), clock, previous_steps, scene->time.actor_steps,
                         scene->actor_clock, (unsigned)scene->time.alternate_tiles, scene->tile_clock);
    }
    return drawn;
}

/* sub_23E20 @0x23e20 读档时先画地形栏，sub_20820 @0x20820 收框时沿用存档镜头。 */
bool fdps_opening_scene_draw_resume(fdps_opening_scene *scene, const fdps_resume_state *state,
                                    unsigned clock, fdps_opening_clock_reader read_clock, void *clock_context,
                                    fdps_resume_overlay overlay, unsigned *ready_us, uint8_t *pixels) {
    const fdps_saved_active_header *header = &state->snapshot.header;
    const fdps_saved_cell cursor = fdps_resume_field_cursor(state);
    const fdps_opening_view view = {state, header->camera.x * TILE, header->camera.y * TILE,
                                          cursor.x * TILE, cursor.y * TILE, NULL};
    return fdps_opening_scene_draw_map_view(scene, view, clock, read_clock, clock_context, overlay, ready_us, pixels);
}

/* sub_30CC0 @0x30cc0 使用公共片段 546、547 和 554，头像号 40 不绘制头像。 */
bool fdps_opening_scene_disc_notice(fdps_opening_scene *scene, int disc, bool acknowledged, uint8_t *pixels) {
    const unsigned fragment = acknowledged ? 554u : disc == 1 ? 546u : 547u;
    const size_t row = acknowledged ? 150u : FONT_Y;
    fdps_text_run line = {0};
    if (!fdps_text_load_fragment(&line, scene->field.file, &scene->field.index, "FDETXT00.TXT", fragment)) return false;
    bool ok = line.count <= (VGA_W - FONT_X - 1) / 16;
    for (size_t i = 0; ok && i < line.count; ++i) ok = line.words[i] < scene->font_size / FD_GLYPH16_SIZE;
    if (ok) {
        for (size_t i = 0; i < line.count; ++i) {
            const size_t pos = row * VGA_STRIDE + FONT_X + 16u * i;
            const uint8_t *glyph = scene->font + line.words[i] * FD_GLYPH16_SIZE;
            draw_glyph(pixels, pos + VGA_STRIDE + 1, glyph, 109);
            draw_glyph(pixels, pos, glyph, 208);
        }
    }
    SDL_free(line.words);
    return ok || SDL_SetError("Invalid original disc message fragment %u", fragment);
}

bool fdps_opening_scene_load_village(fdps_opening_scene *scene) {
    fdps_opening_scene_unload_village(scene);
    scene_archive misc = {0};
    _Static_assert(SDL_arraysize(village_images) == VILLAGE_SELECTION - VILLAGE + 1, "village image slots");
    bool ok = open_archive(&misc, scene->disc, "MISC.VFS");
    for (unsigned i = 0; ok && i < SDL_arraysize(village_images); ++i)
        ok = load_image(&scene->images[VILLAGE + i], scene->disc, &misc, village_images[i]);
    close_archive(&misc);
    if (!ok) return false;
    const fdps_cel_info *map = &scene->images[VILLAGE].cel.info, *sign = &scene->images[VILLAGE_SIGN].cel.info;
    for (unsigned i = VILLAGE_ITEM_SHOP; i <= VILLAGE_TAVERN; ++i) {
        const fdps_cel_info *base = &scene->images[i].cel.info;
        if (base->width != VGA_W || base->height != VGA_H)
            return SDL_SetError("Invalid original shop background");
    }
    const fdps_cel_info *window = &scene->images[VILLAGE_SHOP_WINDOW].cel.info;
    if (map->width != VGA_W || map->height != VGA_H || sign->width != 72 || sign->height != 24 ||
        sign->frames != 7 ||
        window->width != 312 || window->height != 76)
        return SDL_SetError("Invalid original village image dimensions");
    for (unsigned i = 0; i < SDL_arraysize(shop_greetings); ++i)
        for (unsigned j = 0; j < 2; ++j)
            if (!fdps_text_load_fragment(&scene->shop_greetings[i][j], scene->field.file, &scene->field.index,
                                         "FDETXT00.TXT", shop_greetings[i][j])) return false;
    return true;
}

void fdps_opening_scene_unload_village(fdps_opening_scene *scene) {
    for (unsigned i = VILLAGE; i <= MANUAL_SELECT; ++i) {
        close_image(&scene->images[i]);
    }
    for (unsigned i = 0; i < SDL_arraysize(scene->shop_greetings); ++i)
        for (unsigned j = 0; j < 2; ++j) {
            SDL_free(scene->shop_greetings[i][j].words);
            scene->shop_greetings[i][j] = (fdps_text_run){0};
        }
}


/* sub_31780 @0x31780 / sub_31920 @0x31920，村落使用零旋转投影。 */
static void zoom_village(uint8_t *pixels, const uint8_t *base, int center_x, int center_y, unsigned step) {
    const int depth = 2000 - zoom_depth[step];
    const int x = center_x - (int)step * (center_x - 159) / 8;
    const int y = center_y - (int)step * (center_y - 99) / 8;
    const int first = -5088 - 5088 * zoom_depth[step] / depth;
    const int stride = 32 + 32 * zoom_depth[step] / depth;
    for (int row = -99; row < 99; ++row) {
        const int dy = 32 * (2000 * row / depth);
        for (int col = 0, dx = first; col < 318; ++col, dx += stride) {
            uint8_t color = 0;
            if (dx >= -128 * x && dx <= 128 * (318 - x) && dy >= -128 * y && dy <= 128 * (198 - y))
                color = base[(y + dy / 128) * VGA_STRIDE + x + dx / 128];
            pixels[(row + 99) * VGA_STRIDE + col] = color;
        }
    }
}

static bool overlay_cel(const fdps_cel *cel, unsigned frame, unsigned x, unsigned y, uint8_t *pixels,
                        const scene_blend *blend) {
    const size_t offset = y * VGA_STRIDE + x;
    if (offset >= VGA_W * VGA_H || x + cel->info.width > VGA_W || y + cel->info.height > VGA_H)
        return SDL_SetError("Scene overlay lies outside the screen");
    return fdps_cel_decode_mixed(cel, frame, pixels + offset, VGA_STRIDE, VGA_W * VGA_H - offset,
                                 blend ? mix_pixel : NULL, blend) == 0 ||
           SDL_SetError("Cannot draw scene overlay");
}

static bool load_inventory(fdps_opening_scene *scene) {
    if (scene->inventory && scene->inventory_background) return true;
    scene_archive misc = {0};
    const bool ok = open_archive(&misc, scene->disc, "MISC.VFS") &&
                    load_image(&scene->images[INVENTORY], scene->disc, &misc, "STATUS.CEL") &&
                    load_image(&scene->images[INVENTORY_BAR], scene->disc, &misc, "SELBAR.CEL") &&
                    load_image(&scene->images[INVENTORY_GAUGE], scene->disc, &misc, "BAR.CEL");
    close_archive(&misc);
    if (!ok) return false;
    if (!scene->inventory) scene->inventory = SDL_malloc(VGA_W * VGA_H);
    if (!scene->inventory_background) scene->inventory_background = SDL_malloc(VGA_W * VGA_H);
    return scene->inventory && scene->inventory_background;
}

static bool inventory_text(const fdps_opening_scene *scene, unsigned fragment, unsigned x, unsigned y) {
    fdps_text_run text = {0};
    if (!fdps_text_load_fragment(&text, scene->field.file, &scene->field.index, "FDETXT00.TXT", fragment)) return false;
    bool ok = true;
    for (size_t i = 0; i < text.count; ++i, x += 16) {
        const unsigned glyph = text.words[i];
        if (x + 16 >= VGA_W || y + 16 >= VGA_H || glyph >= scene->font_size / FD_GLYPH16_SIZE) {
            ok = SDL_SetError("Invalid original inventory text %u", fragment);
            break;
        }
        const size_t pos = y * VGA_STRIDE + x;
        draw_glyph(scene->inventory, pos + VGA_STRIDE + 1, scene->font + glyph * FD_GLYPH16_SIZE, 109);
        draw_glyph(scene->inventory, pos, scene->font + glyph * FD_GLYPH16_SIZE, 208);
    }
    SDL_free(text.words);
    return ok;
}

/* sub_17530 @0x17530 在固定位数内补零，超出上限时逐位显示问号。 */
static bool panel_number(const fdps_opening_scene *scene, uint8_t *pixels, size_t size, size_t pitch,
                         unsigned pos, int value, unsigned digits, unsigned color) {
    char text[16];
    SDL_snprintf(text, sizeof(text), "%.*d", (int)digits, value);
    if (value >= 0 && SDL_strlen(text) > digits) {
        SDL_memset(text, '?', digits);
        text[digits] = '\0';
    }
    for (const char *digit = text; *digit; ++digit, pos += 6) {
        if (pos >= size || fdps_cel_decode(&scene->images[NUMBER].cel, 13 * color + number_glyph(*digit),
                                           pixels + pos, pitch, size - pos) != 0)
            return SDL_SetError("Invalid original panel number");
    }
    return true;
}

static bool inventory_number(const fdps_opening_scene *scene, unsigned pos, int value, unsigned digits, unsigned color) {
    return panel_number(scene, scene->inventory, VGA_PAGE_BYTES, VGA_STRIDE, pos, value, digits, color);
}

/* sub_17740 @0x17740 将 BAR.CEL 的填充段和空白段合并。 */
/* sub_16300 @0x16300、sub_19310 @0x19310 和 sub_1CDC0 @0x1cdc0 都读有符号
 * 16 位数。上限非正时不填充，正值向上取整。显示时限宽，保留存档原字节。 */
unsigned fdps_gauge_width(unsigned value, unsigned maximum, unsigned width) {
    if (!maximum || maximum > INT16_MAX || value > INT16_MAX) return 0;
    return (width * SDL_min(value, maximum) + maximum - 1) / maximum;
}

static bool inventory_gauge(const fdps_opening_scene *scene, unsigned pos, unsigned frame, unsigned value, unsigned max) {
    enum { WIDTH = 117, HEIGHT = 8 };
    const fdps_cel *cel = &scene->images[INVENTORY_GAUGE].cel;
    uint8_t bar[WIDTH * HEIGHT] = {0}, empty[WIDTH * HEIGHT] = {0};
    if (cel->info.width != WIDTH || cel->info.height != HEIGHT ||
        fdps_cel_decode(cel, 0, empty, WIDTH, sizeof(empty)) != 0 ||
        fdps_cel_decode(cel, frame, bar, WIDTH, sizeof(bar)) != 0) return SDL_SetError("Invalid BAR.CEL");
    const unsigned filled = fdps_gauge_width(value, max, WIDTH);
    for (unsigned y = 0; y < HEIGHT; ++y) {
        for (unsigned x = 0; x < WIDTH; ++x) {
            const uint8_t pixel = (x < filled ? bar : empty)[y * WIDTH + x];
            if (pixel) scene->inventory[pos + y * VGA_STRIDE + x] = pixel;
        }
    }
    return true;
}

/* sub_15B90 @0x15b90 的命令图块可跨越最后一行，例如第八槽的标签和翻页箭头。 */
static bool command_at_edge(const fdps_opening_scene *scene, unsigned frame, unsigned x, unsigned y, uint8_t *pixels) {
    const fdps_cel *cmd = &scene->images[COMMAND].cel;
    if (x >= VGA_W || cmd->info.width > VGA_W - x || y >= VGA_H)
        return SDL_SetError("Invalid original command icon position");
    if (cmd->info.height <= VGA_H - y) return overlay_cel(cmd, frame, x, y, pixels, NULL);
    uint8_t icon[25 * 22] = {0};
    const unsigned width = cmd->info.width;
    if ((size_t)width * cmd->info.height > sizeof(icon)) return SDL_SetError("Invalid COMMAND.CEL dimensions");
    uint8_t *dest = pixels + y * VGA_STRIDE + x;
    for (unsigned row = 0; row < VGA_H - y; ++row)
        SDL_memcpy(icon + row * width, dest + row * VGA_STRIDE, width);
    if (fdps_cel_decode(cmd, frame, icon, width, sizeof(icon)) != 0)
        return SDL_SetError("Cannot draw original command icon");
    for (unsigned row = 0; row < VGA_H - y; ++row)
        SDL_memcpy(dest + row * VGA_STRIDE, icon + row * width, width);
    return true;
}

/* sub_16300 @0x16300 绘制道具与法术共用的角色信息。 */
static bool inventory_status(fdps_opening_scene *scene, const fdps_saved_unit *actor) {
    if (!load_inventory(scene)) return false;
    uint8_t *pixels = scene->inventory;
    SDL_memset(pixels, 0, VGA_W * VGA_H);
    scene->spell_scroll_up = scene->spell_scroll_down = false;
    const unsigned hp = fdps_save_unit_hp(actor), max_hp = fdps_save_unit_max_hp(actor);
    const unsigned mp = fdps_save_unit_mp(actor), max_mp = fdps_save_unit_max_mp(actor);
    const fdps_base_stats base = fdps_save_unit_base_stats(actor);
    const fdps_combat_stats stats = fdps_save_unit_combat_stats(actor);
    if (!overlay_cel(&scene->images[INVENTORY].cel, 0, 0, 0, pixels, NULL) ||
        !overlay_cel(&scene->images[FACE].cel, actor->icon_id, 19, 4, pixels, NULL) ||
        !overlay_cel(&scene->images[ICON].cel, 12u * actor->icon_id, 161, 10, pixels, NULL) ||
        !inventory_text(scene, actor->character_id + 1u, 201, 5) ||
        !inventory_text(scene, actor->class_id + 161u, 192, 23) ||
        !inventory_text(scene, actor->byte_1f + 151u, 263, 23) ||
        !inventory_gauge(scene, 37782, 1, hp, max_hp) || !inventory_gauge(scene, 43862, 2, mp, max_mp) ||
        /* sub_16300 @0x1633a..0x16358 对四个 WORD 都作符号扩展，再交给 sub_17530。 */
        !inventory_number(scene, 39128, (int16_t)hp, 4, hp != max_hp ? 3 : 0) ||
        !inventory_number(scene, 39157, (int16_t)max_hp, 4, 0) ||
        !inventory_number(scene, 45208, (int16_t)mp, 4, mp != max_mp ? 3 : 0) ||
        !inventory_number(scene, 45237, (int16_t)max_mp, 4, 0) ||
        !inventory_number(scene, 49662, actor->level, 2, 0) ||
        !inventory_number(scene, 52536, actor->experience == 255 ? 1000 : actor->experience, 3, 0) ||
        !inventory_number(scene, 49718, actor->movement_points, 2, 0) ||
        !inventory_number(scene, 58296, stats.accuracy, 3, actor->accuracy_boost != 0) ||
        !inventory_number(scene, 55416, stats.evasion, 3, actor->accuracy_boost != 0) ||
        !inventory_number(scene, 52592, base.accuracy, 3, actor->accuracy_boost != 0) ||
        !inventory_number(scene, 55472, stats.attack, 3, actor->attack_boost != 0) ||
        !inventory_number(scene, 58352, stats.defense, 3, actor->defense_boost != 0)) return false;
    return true;
}

/* sub_24EA0 @0x24ea0 依原物品槽绘制字模和数值。 */
bool fdps_opening_scene_inventory(fdps_opening_scene *scene, const fdps_saved_unit *actor,
                                  const fdps_item_parameters *items, int selected) {
    if (selected < -1 || selected >= FDPS_SAVED_ITEM_SLOTS) return SDL_SetError("Invalid inventory slot %d", selected);
    if (!inventory_status(scene, actor)) return false;
    uint8_t *pixels = scene->inventory;
    const fdps_cel *command = &scene->images[COMMAND].cel;
    if (selected >= 0 && !overlay_cel(&scene->images[INVENTORY_BAR].cel, 0, 152, 55 + 17 * selected, pixels, NULL))
        return false;
    for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i) {
        const fdps_saved_item slot = actor->items[i];
        if (slot.flags & FDPS_SAVED_ITEM_EMPTY) continue;
        const fdps_item_parameters row = items[i];
        const unsigned y = 55 + 17 * i;
        const unsigned category = row.type >= 1 && row.type <= 21 ? 29 : row.type >= 22 && row.type <= 39 ? 30 : 31;
        const unsigned icon = category + (slot.flags & FDPS_SAVED_ITEM_EQUIPPED ? 4 : 0);
        const unsigned label = category == 29 ? 64 : row.type <= 39 ? 65 :
                               row.effect == 11 ? 62 : row.effect == 12 ? 63 : 67;
        const int value = label == 64 ? row.attack : label == 65 ? row.defense : row.power;
        if (!overlay_cel(command, icon, 155, y + 1, pixels, NULL) ||
            !inventory_text(scene, slot.id + 201u, 171, y) ||
            !command_at_edge(scene, label, 254, y + 5, pixels) ||
            (label != 67 && !inventory_number(scene, (y + 5) * VGA_STRIDE + 276, value, 4, 0))) return false;
    }
    return true;
}

/* sub_276F0 @0x276f0 顺序绘制已习得法术、标签与 MP 消耗。 */
bool fdps_opening_scene_spells(fdps_opening_scene *scene, const fdps_saved_unit *actor,
                              const fdps_spell_parameters *spells, const uint8_t *ids,
                              unsigned count, unsigned first, int selected) {
    if (first >= count || selected < -1 ||
        (selected >= 0 && ((unsigned)selected < first || (unsigned)selected >= SDL_min(count, first + 8))) ||
        !inventory_status(scene, actor))
        return false;
    scene->spell_scroll_up = first != 0;
    scene->spell_scroll_down = first + 8 < count;
    uint8_t *pixels = scene->inventory;
    const fdps_cel *command = &scene->images[COMMAND].cel;
    for (unsigned i = first; i < SDL_min(count, first + 8); ++i) {
        const unsigned id = ids[i], y = 55 + 17 * (i - first);
        if (((int)i == selected && !overlay_cel(&scene->images[INVENTORY_BAR].cel, 0, 152, y, pixels, NULL)) ||
            !overlay_cel(command, 32, 155, y + 1, pixels, NULL) ||
            !inventory_text(scene, id + 446u, 171, y) ||
            !command_at_edge(scene, 66, 254, y + 5, pixels) ||
            !inventory_number(scene, (y + 5) * VGA_STRIDE + 276, spells[id].mp_cost, 4, 0)) return false;
    }
    return true;
}

void fdps_opening_scene_inventory_background(fdps_opening_scene *scene, const uint8_t *pixels) {
    if (!scene || !pixels || !scene->inventory_background) return;
    SDL_memcpy(scene->inventory_background, pixels, VGA_W * VGA_H);
}

/* sub_16AA0 @0x16aa0 在物品与法术之间逐块翻页，两页法术之间用 sub_30230 混色。 */
void fdps_opening_scene_copy_inspect_pane(const fdps_opening_scene *scene, const uint8_t *screen, uint8_t *out) {
    const uint8_t *page = screen ? screen : scene->inventory;
    for (unsigned y = 0; y < FDPS_INSPECT_PANE_HEIGHT; ++y)
        SDL_memcpy(out + y * FDPS_INSPECT_PANE_WIDTH, page + 15192 + y * VGA_STRIDE, FDPS_INSPECT_PANE_WIDTH);
}

void fdps_opening_scene_inspect_transition(const fdps_opening_scene *scene, const uint8_t *previous,
                                          unsigned step, bool second_page, uint8_t *pixels) {
    const unsigned width = FDPS_INSPECT_PANE_WIDTH, height = FDPS_INSPECT_PANE_HEIGHT;
    const uint8_t *next = scene->inventory + 15192;
    uint8_t *dst = pixels + 15192;
    if (second_page) {
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x)
                dst[y * VGA_STRIDE + x] = fdps_saf_palette_mix(&scene->mix, next[y * VGA_STRIDE + x],
                                                               previous[y * width + x], 1 + 2 * step);
    } else {
        const unsigned block = step < 5 ? 2 + 2 * step : 11 - 2 * (step - 5);
        const uint8_t *source = step < 5 ? previous : next;
        const unsigned stride = step < 5 ? width : VGA_STRIDE;
        for (unsigned y = 0; y < height; y += block) {
            const unsigned sample_y = y + block / 2 < height ? y + block / 2 : y;
            for (unsigned x = 0; x < width; x += block) {
                const unsigned sample_x = x + block / 2 < width ? x + block / 2 : x;
                const uint8_t color = source[sample_y * stride + sample_x];
                for (unsigned row = y; row < SDL_min(y + block, height); ++row)
                    SDL_memset(dst + row * VGA_STRIDE + x, color, SDL_min(block, width - x));
            }
        }
    }
}

static void inventory_blit(uint8_t *pixels, const uint8_t *panel, unsigned from_x, unsigned from_y,
                            unsigned to_x, unsigned to_y, unsigned width, unsigned height) {
    for (unsigned y = 0; y < height; ++y)
        SDL_memcpy(pixels + (to_y + y) * VGA_STRIDE + to_x,
                   panel + (from_y + y) * VGA_STRIDE + from_x, width);
}

/* sub_170C0 @0x170c0 在面板副本上画小像。sub_575ED @0x575ed 从目标末行起倒序写入。 */
static bool draw_inspect_jump(const fdps_cel *icons, unsigned frame, unsigned tick, uint8_t *pixels) {
    const unsigned elapsed = tick;
    for (size_t i = 0; i < SDL_arraysize(inspect_motion); ++i) {
        const fdps_inspect_motion motion = inspect_motion[i];
        if (tick >= motion.ticks) {
            tick -= motion.ticks;
            continue;
        }
        const unsigned y = elapsed < SDL_arraysize(inspect_drop_y) ? inspect_drop_y[elapsed] :
                           (unsigned)(motion.y + (int)tick * motion.dy);
        if (!motion.inverted) return overlay_cel(icons, frame + motion.pose, 161, y, pixels, NULL);
        uint8_t sprite[TILE * TILE];
        uint8_t *last = pixels + (y + TILE - 1) * VGA_STRIDE + 161;
        for (unsigned row = 0; row < TILE; ++row)
            SDL_memcpy(sprite + row * TILE, last - row * VGA_STRIDE, TILE);
        if (fdps_cel_decode(icons, frame + motion.pose, sprite, TILE, sizeof(sprite)) != 0)
            return SDL_SetError("Cannot draw inverted inventory portrait");
        for (unsigned row = 0; row < TILE; ++row)
            SDL_memcpy(last - row * VGA_STRIDE, sprite + row * TILE, TILE);
        return true;
    }
    /* 回到顶端的第一拍只留影子，下一拍才恢复原位小像。 */
    return tick == 0 || SDL_SetError("Invalid inventory portrait step");
}

/* sub_16E80 @0x16e80 滑入四块面板，sub_170C0 @0x170c0 随战场时钟更新边缘和小像。 */
bool fdps_opening_scene_draw_inventory(const fdps_opening_scene *scene, uint8_t icon, unsigned clock,
                                       unsigned step, bool waiting, const fdps_inspect_portrait *portrait, uint8_t *pixels) {
    if (!scene || !pixels || !scene->inventory || !scene->inventory_background)
        return SDL_SetError("Original inventory buffers are not initialized");
    uint8_t *panel = scene->inventory;
    if (waiting) {
        uint8_t sprite[TILE * TILE] = {0};
        const fdps_cel *shadow = &scene->images[SHADOW].cel, *icons = &scene->images[ICON].cel;
        const unsigned jump_step = portrait ? portrait->step : 0;
        const unsigned icon_frame = 12u * icon + idle_phase(portrait ? portrait->last_clock : clock - 1u);
        if (fdps_cel_decode(shadow, 3, sprite, TILE, sizeof(sprite)) != 0 ||
            (!jump_step && fdps_cel_decode(icons, icon_frame, sprite, TILE, sizeof(sprite)) != 0))
            return SDL_SetError("Cannot draw original inventory portrait icon");
        /* sub_170C0 @0x172b3 把影子或站立小像写回面板，关窗沿用最后一拍。活动小像只画在副本上。 */
        for (unsigned y = 0; y < TILE; ++y)
            SDL_memcpy(panel + (10 + y) * VGA_STRIDE + 161, sprite + y * TILE, TILE);
        inventory_blit(pixels, panel, 15, 0, 15, 0, 291, VGA_H);
        if (jump_step && !draw_inspect_jump(icons, icon_frame, jump_step - 1, pixels)) return false;
        /* sub_278E0 @0x278e0 的翻页箭头每八拍换帧。 */
        const unsigned phase = (clock / 8u) & 1u;
        if (scene->spell_scroll_up && !overlay_cel(&scene->images[COMMAND].cel, 68 + phase, 220, 49, pixels, NULL))
            return false;
        if (scene->spell_scroll_down && !command_at_edge(scene, 70 + phase, 220, 191, pixels))
            return false;
        return true;
    }
    if (step >= SDL_arraysize(inventory_top)) return SDL_SetError("Invalid inventory transition %u", step);
    SDL_memcpy(pixels, scene->inventory_background, VGA_W * VGA_H);
    const unsigned left_width = (unsigned)(133 + SDL_min(0, inventory_left[step]));
    inventory_blit(pixels, panel, 148 - left_width, 0, (unsigned)SDL_max(0, inventory_left[step]), 0, left_width, 108);
    inventory_blit(pixels, panel, 15, 108, 15, inventory_bottom[step], 133, VGA_H - inventory_bottom[step]);
    inventory_blit(pixels, panel, 148, 44, inventory_right[step], 44, SDL_min(158u, VGA_W - inventory_right[step]), 156);
    inventory_blit(pixels, panel, 148, 44 - inventory_top[step], 148, 0, 158, inventory_top[step]);
    return true;
}

/* sub_1EE10 @0x1ee10 的模式 3 将单位图层的有色像素写成调用方指定的色号。 */
bool fdps_opening_scene_field_flash(fdps_opening_scene *scene, const fdps_field_view *field,
                                   const fdps_saved_unit *actor, int color, unsigned clock, uint8_t *pixels) {
    if (!actor) return false;
    const bool walking = actor == field->walking;
    const fdps_saved_cell cell = walking ? field->walking_cell : actor->cell;
    const unsigned facing = walking ? field->facing : actor->bytes_03_04[0];
    const int x = TILE * cell.x - field->camera_x + TILE, y = TILE * cell.y - field->camera_y + TILE - 6;
    if (x <= 0 || x >= WORK_WIDTH - TILE || y <= 0 || y >= WORK_HEIGHT - TILE) return true;
    if (!draw_cel(scene, ICON, 12u * actor->icon_id + 3u * facing + idle_phase(clock), x, y,
                  color < 0 ? 16 : 0, color)) return false;
    if (pixels) copy_view(scene, pixels);
    return true;
}

/* sub_1E3F0 @0x1e4e8 在同一张地图缓冲上按槽位合成闪白，最后才复制视口。 */
bool fdps_opening_scene_field_round_rest(fdps_opening_scene *scene, const fdps_field_view *field,
                                        const fdps_saved_unit *actors, const unsigned *slots, size_t count,
                                        unsigned clock, uint8_t *pixels) {
    for (size_t i = 0; i < count; ++i)
        if (!fdps_opening_scene_field_flash(scene, field, &actors[slots[i]], 255, clock, NULL)) return false;
    copy_view(scene, pixels);
    return true;
}

/* sub_1F7D0 @0x1f7d0 登记四个字形，sub_1F340 @0x1f340 从 0x1c2b4 读取浮字高度。 */
static bool field_status_label(fdps_opening_scene *scene, int x, int y, unsigned tick,
                               const unsigned glyphs[4], unsigned phase, uint8_t *pixels) {
    if (tick >= 22) return SDL_SetError("Invalid cure status frame %u", tick);
    for (unsigned i = 0; i < SDL_arraysize(status_label_x); ++i) {
        if (!glyphs[i]) continue;
        const int left = x + TILE + status_label_x[i], top = y + 21 + field_number_height[tick + (phase + i) % 4];
        if (left < 0 || left >= WORK_WIDTH - 6 || top < 0 || top >= WORK_HEIGHT - 8) continue;
        if (!draw_cel(scene, NUMBER, glyphs[i], left, top, 16, -1)) return false;
    }
    copy_view(scene, pixels);
    return true;
}

bool fdps_opening_scene_cure_status(fdps_opening_scene *scene, int x, int y, unsigned tick, uint8_t *pixels) {
    return field_status_label(scene, x, y, tick, cure_glyphs, 0, pixels);
}

/* sub_1FC00 @0x1fc00 将每个可见目标的三个字形连续加入同一浮字队列。 */
bool fdps_opening_scene_spell_boost(fdps_opening_scene *scene, int x, int y, unsigned stat,
                                   unsigned tick, unsigned phase, uint8_t *pixels) {
    return stat < SDL_arraysize(boost_glyphs) && field_status_label(scene, x, y, tick, boost_glyphs[stat], phase, pixels);
}

/* sub_1F690 @0x1f690 在浮字队列登记四个未命中字形。 */
bool fdps_opening_scene_spell_miss(fdps_opening_scene *scene, int x, int y, unsigned tick, uint8_t *pixels) {
    return field_status_label(scene, x, y, tick, miss_glyphs, 0, pixels);
}

/* sub_56C5E @0x56c5e 模式 4 取每个输出列覆盖的最后一个源像素，纵向从当前源行开始采样。 */
static bool scale_scene_cel(const fdps_cel *cel, unsigned frame, int x, int y, int width, int height,
                            uint8_t *pixels, int pitch, int rows) {
    if (width <= 0 || height <= 0) return SDL_SetError("Invalid scene image dimensions");
    if (cel->info.width == width && cel->info.height == height &&
        x >= 0 && y >= 0 && x + width <= pitch && y + height <= rows) {
        const size_t offset = (size_t)y * pitch + x;
        return fdps_cel_decode(cel, frame, pixels + offset, pitch, (size_t)pitch * rows - offset) == 0 ||
               SDL_SetError("Cannot draw scene image");
    }
    uint8_t source[312 * 76] = {0};
    if (fdps_cel_decode(cel, frame, source, cel->info.width, sizeof(source)) != 0)
        return SDL_SetError("Cannot scale scene image");
    for (int row = SDL_max(0, y); row < SDL_min(rows, y + height); ++row) {
        const size_t src = (row - y) * cel->info.height / height * cel->info.width;
        const size_t dst = (size_t)row * pitch;
        for (int col = SDL_max(0, x); col < SDL_min(pitch, x + width); ++col) {
            const size_t sample = ((col - x + 1) * cel->info.width - 1) / width;
            const uint8_t color = source[src + sample];
            if (color) pixels[dst + col] = color;
        }
    }
    return true;
}

/* sub_31BC0 @0x31bc0 每五个时钟切换角色帧；sub_31F60 @0x31f60 在选项之间移动角色。 */
bool fdps_opening_scene_draw_village(const fdps_opening_scene *scene, uint8_t icon,
                                     fdps_village_frame frame, uint8_t *pixels) {
    if (frame.option >= SDL_arraysize(village_x) || frame.previous >= SDL_arraysize(village_x) || frame.zoom > 8)
        return SDL_SetError("Invalid original village frame");
    const fdps_cel *map = &scene->images[VILLAGE].cel, *sign = &scene->images[VILLAGE_SIGN].cel;
    const fdps_cel *actor = &scene->images[ICON].cel;
    uint8_t base[VGA_W * VGA_H] = {0};
    if (fdps_cel_decode(map, 0, base, VGA_STRIDE, sizeof(base)) != 0)
        return SDL_SetError("Cannot draw VILLAGE.CEL");
    if (frame.zoom < 8) {
        zoom_village(pixels, base, village_x[frame.option], village_y[frame.option], frame.zoom);
        return true;
    }
    SDL_memcpy(pixels, base, sizeof(base));
    if (frame.transition) return true;
    unsigned pose = idle_phase(4 * (frame.clock / 5));
    if (frame.travel >= 6)
        return overlay_cel(actor, 12u * icon + pose, (unsigned)village_x[frame.option],
                           (unsigned)village_y[frame.option], pixels, NULL) &&
               overlay_cel(sign, 6, 3, 174, pixels, NULL) &&
               overlay_cel(sign, frame.option, 3, 174, pixels, NULL);
    const int x = village_x[frame.previous], y = village_y[frame.previous];
    const int dx = village_x[frame.option] - x, dy = village_y[frame.option] - y, step = (int)frame.travel;
    pose = (unsigned)(SDL_abs(dx) > SDL_abs(dy) ? dx > 0 ? 3 : 1 : dy > 0 ? 0 : 2);
    if (!overlay_cel(actor, 12u * icon + 3 * pose, (unsigned)(x + step * dx / 5),
                     (unsigned)(y + step * dy / 5), pixels, NULL) ||
        !overlay_cel(sign, 6, 3, 174, pixels, NULL)) return false;
    const unsigned label = step < 3 ? frame.previous : frame.option;
    const unsigned scale = (unsigned)(step < 3 ? 6 - step : step + 1);
    if (!scale_scene_cel(sign, label, (72 - 12 * scale) / 2 + 3, (24 - 4 * scale) / 2 + 174,
                         12 * scale, 4 * scale, pixels, VGA_STRIDE, VGA_H)) return false;
    for (int trail = 1; trail <= 2 && trail <= step && (trail == 1 || step < 5); ++trail) {
        const scene_blend blend = {&scene->mix, 16u - 4u * (unsigned)(trail + 1), -1};
        if (!overlay_cel(actor, 12u * icon + 3 * pose, (unsigned)(x + (step - trail) * dx / 5),
                         (unsigned)(y + (step - trail) * dy / 5), pixels, &blend)) return false;
    }
    return true;
}

/* sub_35860 @0x35860、sub_36210 @0x36210 的命令表分别位于 0x31180、0x311c8。 */
unsigned fdps_opening_scene_shop_commands(unsigned group) {
    return group < SDL_arraysize(shop_command_count) ? shop_command_count[group] : 5u;
}

int fdps_opening_scene_shop_command(unsigned group, unsigned option) {
    return group < SDL_arraysize(shop_frames) && option < shop_command_count[group] ? shop_frames[group][option] : -1;
}

static bool village_number(const fdps_opening_scene *scene, int value, unsigned width,
                            unsigned x, unsigned y, unsigned color, uint8_t *pixels) {
    char digits[16];
    SDL_snprintf(digits, sizeof(digits), "%.*d", (int)width, value);
    if (width < sizeof(digits) && (value < 0 || SDL_strlen(digits) > width)) {
        SDL_memset(digits, '?', width);
        digits[width] = '\0';
    }
    for (const char *digit = digits; *digit; ++digit, x += 6)
        if (!overlay_cel(&scene->images[NUMBER].cel, color * 13 + number_glyph(*digit), x, y, pixels, NULL))
            return false;
    return true;
}

/* sub_29660 @0x296a9 将 sub_1FF60 使用的行距设为 0x12。 */
enum { VILLAGE_LINE_HEIGHT = 18 };

static bool village_glyph(const fdps_opening_scene *scene, uint16_t glyph, unsigned x, unsigned y,
                          uint8_t color, uint8_t *pixels) {
    if (x + 16 >= VGA_W || y + 16 >= VGA_H || glyph >= scene->font_size / FD_GLYPH16_SIZE)
        return SDL_SetError("Invalid original shop text glyph or position");
    const size_t pos = y * VGA_STRIDE + x;
    const uint8_t *shape = scene->font + glyph * FD_GLYPH16_SIZE;
    draw_glyph(pixels, pos + VGA_STRIDE + 1, shape, 109);
    draw_glyph(pixels, pos, shape, color);
    return true;
}

static bool village_text_from(const fdps_opening_scene *scene, const char *name, unsigned fragment,
                              const fdps_text_values *values, unsigned x, unsigned y, uint8_t color, uint8_t *pixels) {
    fdps_text_dialogue text = {0};
    if (!fdps_text_load_dialogue(&text, scene->field.file, &scene->field.index, name, fragment, values))
        return false;
    fdps_text_cursor cursor = {0};
    unsigned column = x;
    bool ok = true;
    for (fdps_text_token token = fdps_text_dialogue_next(&text, &cursor);
         ok && token.word != FDPS_TEXT_END; token = fdps_text_dialogue_next(&text, &cursor)) {
        if (token.word == FDPS_TEXT_PAGE) break;
        if (token.word == FDPS_TEXT_LINE) {
            column = x;
            y += VILLAGE_LINE_HEIGHT;
        } else {
            ok = village_glyph(scene, token.word, column, y, color, pixels);
            column += 16;
        }
    }
    fdps_text_close_dialogue(&text);
    return ok;
}

static bool village_text(const fdps_opening_scene *scene, unsigned fragment, const fdps_text_values *values,
                         unsigned x, unsigned y, uint8_t color, uint8_t *pixels) {
    return village_text_from(scene, "FDETXT00.TXT", fragment, values, x, y, color, pixels);
}

static bool interlude_images(fdps_opening_scene *scene, unsigned first, unsigned count, const char *const *names) {
    if (scene->images[first].bytes) return true;
    scene_archive misc = {0};
    bool ok = open_archive(&misc, scene->disc, "MISC.VFS");
    for (unsigned i = 0; i < count && ok; ++i) ok = load_image(&scene->images[first + i], scene->disc, &misc, names[i]);
    close_archive(&misc);
    if (!ok) for (unsigned i = 0; i < count; ++i) close_image(&scene->images[first + i]);
    return ok;
}

static bool information_condition(fdps_opening_scene *scene, const char *name, unsigned fragment, unsigned top) {
    fdps_text_run text = {0};
    if (!fdps_text_load_fragment(&text, scene->field.file, &scene->field.index, name, fragment)) return false;
    unsigned x = 35, y = top;
    bool ok = true;
    for (size_t i = 0; i < text.count; ++i) {
        const uint16_t word = text.words[i];
        if (word == FDPS_TEXT_LINE) {
            x = 35;
            y += FONT_LINE;
            continue;
        }
        if (word >= scene->font_size / FD_GLYPH16_SIZE || x + 16 >= INFORMATION_WIDTH || y + 16 >= INFORMATION_HEIGHT) {
            ok = SDL_SetError("Invalid original condition %s fragment %u", name, fragment);
            break;
        }
        const uint8_t *glyph = scene->font + (size_t)word * FD_GLYPH16_SIZE;
        const unsigned pos = y * INFORMATION_WIDTH + x;
        draw_glyph_to(scene->information, INFORMATION_BYTES, INFORMATION_WIDTH, pos + INFORMATION_WIDTH + 1, glyph, 109);
        draw_glyph_to(scene->information, INFORMATION_BYTES, INFORMATION_WIDTH, pos, glyph, 208);
        x += 16;
    }
    SDL_free(text.words);
    return ok;
}

/* sub_17CA0 @0x17ca0 读取本关胜败条件；sub_18350 @0x18350 按阵营和缺席位计数。 */
bool fdps_opening_scene_prepare_information(fdps_opening_scene *scene, const fdps_active_snapshot *snapshot) {
    if (!scene || !snapshot || snapshot->header.actor_count > FDPS_SAVE_ACTOR_CAPACITY)
        return SDL_SetError("Invalid field information snapshot");
    if (!interlude_images(scene, INFORMATION, SDL_arraysize(information_images), information_images)) return false;
    if (!scene->information) scene->information = SDL_malloc(INFORMATION_BYTES);
    if (!scene->information) return SDL_OutOfMemory();
    uint8_t *panel = scene->information;
    SDL_memset(panel, 0, INFORMATION_BYTES);
    const fdps_cel *cel = &scene->images[INFORMATION].cel;
    if (cel->info.width != INFORMATION_WIDTH || cel->info.height != INFORMATION_HEIGHT ||
        fdps_cel_decode(cel, 0, panel, INFORMATION_WIDTH, INFORMATION_BYTES) != 0)
        return SDL_SetError("Invalid WINFAIL.CEL");
    int counts[3] = {0};
    for (unsigned i = 0; i < snapshot->header.actor_count; ++i) {
        const fdps_saved_unit *actor = &snapshot->actors[i];
        if (actor->side < SDL_arraysize(counts) && !(actor->flags & FDPS_SAVED_UNIT_ABSENT)) ++counts[actor->side];
    }
    const int stage = snapshot->header.stage + 1;
    char name[16];
    SDL_snprintf(name, sizeof(name), "FDETXT%02d.TXT", stage);
    return panel_number(scene, panel, INFORMATION_BYTES, INFORMATION_WIDTH, 921, stage, 2, 0) &&
           panel_number(scene, panel, INFORMATION_BYTES, INFORMATION_WIDTH, 967, snapshot->header.turn, 3, 0) &&
           panel_number(scene, panel, INFORMATION_BYTES, INFORMATION_WIDTH, 25376,
                        (int32_t)fdps_session_village_funds(snapshot), 8, 0) &&
           panel_number(scene, panel, INFORMATION_BYTES, INFORMATION_WIDTH, 21783, counts[0], 2, 0) &&
           panel_number(scene, panel, INFORMATION_BYTES, INFORMATION_WIDTH, 21855, counts[2], 2, 0) &&
           panel_number(scene, panel, INFORMATION_BYTES, INFORMATION_WIDTH, 21910, counts[1], 2, 0) &&
           information_condition(scene, name, 2, 22) && information_condition(scene, name, 3, 59);
}

/* sub_39E70 @0x39e70 按名册顺序绘制复活费用及驻足小像。 */
bool fdps_opening_scene_draw_revival(fdps_opening_scene *scene, const fdps_active_snapshot *party,
                                     const uint16_t costs[FDPS_SAVE_ROSTER_CAPACITY], unsigned clock, uint8_t *pixels) {
    _Static_assert(SDL_arraysize(revival_images) == 1, "revival image slot");
    SDL_memset(pixels, 0, VGA_PAGE_BYTES);
    if (!interlude_images(scene, REVIVAL, SDL_arraysize(revival_images), revival_images) ||
        !overlay_cel(&scene->images[REVIVAL].cel, 0, 0, 0, pixels, NULL)) return false;
    unsigned count = 0;
    for (unsigned i = 0; i < party->header.roster_count; ++i) count += costs[i] != 0;
    if (count >= 7) return true;
    const fdps_cel *command = &scene->images[COMMAND].cel, *icons = &scene->images[ICON].cel;
    unsigned y = 23;
    for (unsigned i = 0; i < party->header.roster_count; ++i) {
        if (!costs[i]) continue;
        const fdps_saved_unit *unit = &party->roster[i];
        if (!overlay_cel(command, 42, 62, y + 3, pixels, NULL) ||
            !overlay_cel(command, 43, 87, y + 3, pixels, NULL) ||
            !village_text(scene, unit->character_id + 1u, NULL, 93, y, 208, pixels) ||
            !overlay_cel(command, 58, 180, y + 4, pixels, NULL) ||
            !village_number(scene, unit->level, 2, 199, y + 4, 0, pixels) ||
            !overlay_cel(command, 41, 214, y + 3, pixels, NULL) ||
            !village_number(scene, costs[i], 6, 227, y + 4, 0, pixels) ||
            !overlay_cel(icons, 12u * unit->icon_id + idle_phase(clock), 64, y - 13, pixels, NULL)) return false;
        y += 16;
    }
    return true;
}

/* sub_24830 @0x24830 和 sub_24A40 @0x24a40 先合成三槽，再由 sub_24650 绘制选择框。 */
bool fdps_opening_scene_draw_slots(fdps_opening_scene *scene, bool loading, const fdps_manual_slot *slots, uint8_t *pixels) {
    _Static_assert(SDL_arraysize(save_images) == MANUAL_SELECT - MANUAL_SAVE + 1, "save image slots");
    const unsigned background = loading ? MANUAL_LOAD : MANUAL_SAVE;
    if (!interlude_images(scene, background, 1, &save_images[background - MANUAL_SAVE]) ||
        !interlude_images(scene, MANUAL_SELECT, 1, &save_images[MANUAL_SELECT - MANUAL_SAVE])) return false;
    SDL_memset(pixels, 0, VGA_PAGE_BYTES);
    if (!overlay_cel(&scene->images[background].cel, 0, 0, 0, pixels, NULL)) return false;
    const fdps_cel *command = &scene->images[COMMAND].cel, *icons = &scene->images[ICON].cel;
    for (unsigned i = 0; i < FDPS_SAVE_MANUAL_SLOTS; ++i) {
        const fdps_manual_slot *slot = &slots[i];
        const unsigned y = 26 + 52 * i;
        if (slot->header.stage == UINT8_MAX) {
            if (!village_text(scene, 521, NULL, 13 + 100, y + 21, 208, pixels)) return false;
            continue;
        }
        const fdps_saved_unit *hero = &slot->roster[0];
        const unsigned stage = slot->header.stage + 1u;
        const uint8_t *date = (const uint8_t *)slot->roster + sizeof(slot->roster) - 16;
        uint32_t time[4];
        SDL_memcpy(time, date, sizeof(time));
        char name[16];
        SDL_snprintf(name, sizeof(name), "FDETXT%02u.TXT", stage);
        /* sub_24A40 用 sub_1FF60 绘制关名。0x1ffae 将 FDETXT16.TXT 末尾的 0xfffe 按换行处理。 */
        if (!village_text_from(scene, name, 1, NULL, 130, y + 21, 208, pixels) ||
            !overlay_cel(command, 42, 19, y + 26, pixels, NULL) ||
            !overlay_cel(command, 43, 44, y + 26, pixels, NULL) ||
            !overlay_cel(command, 55, 52, y + 19, pixels, NULL) || !overlay_cel(command, 56, 73, y + 19, pixels, NULL) ||
            !overlay_cel(command, 57, 106, y + 20, pixels, NULL) ||
            !overlay_cel(icons, 12u * hero->icon_id + 1, 21, y + 10, pixels, NULL) ||
            !village_number(scene, hero->level, 2, 80, y + 19, 0, pixels) ||
            !village_number(scene, (int)stage, 2, 80, y + 29, 3, pixels) ||
            !village_number(scene, (int)SDL_Swap32LE(time[3]), 2, 113, y + 19, 1, pixels) ||
            !village_number(scene, (int)SDL_Swap32LE(time[2]), 2, 94, y + 19, 1, pixels) ||
            !village_number(scene, (int)SDL_Swap32LE(time[0]), 2, 113, y + 29, 2, pixels) ||
            !village_number(scene, (int)SDL_Swap32LE(time[1]), 2, 94, y + 29, 2, pixels)) return false;
    }
    return true;
}

bool fdps_opening_scene_draw_slot_selection(const fdps_opening_scene *scene, unsigned selected, unsigned clock, uint8_t *pixels) {
    return overlay_cel(&scene->images[MANUAL_SELECT].cel, idle_phase(clock), 10, 25 + 52 * selected, pixels, NULL);
}

/* sub_1FF60 @0x1ff60 在村庄的既有面板写字，仅遇到 0xfffd 才显示等待箭头。 */
bool fdps_opening_scene_shop_talk(fdps_opening_scene *scene, unsigned stage, unsigned group) {
    return group < SDL_arraysize(shop_talk) && fdps_opening_scene_dialogue(scene, stage, shop_talk[group]);
}

bool fdps_opening_scene_shop_common(fdps_opening_scene *scene, unsigned fragment) {
    return load_field_dialogue(scene, "FDETXT00.TXT", fragment);
}

fdps_opening_page_result fdps_opening_scene_next_shop_page(fdps_opening_scene *scene) {
    const fdps_text_run *text = &scene->dialogue;
    scene->page_begin = scene->next_word;
    for (; scene->next_word < text->count; ++scene->next_word) {
        const uint16_t word = text->words[scene->next_word];
        if (word == FDPS_TEXT_PAGE) {
            scene->page_end = scene->next_word++;
            return FDPS_OPENING_PAGE_READY;
        }
        if (word >= 0x8000 && word != FDPS_TEXT_LINE) {
            SDL_SetError("Unsupported village talk control 0x%04x", word);
            return FDPS_OPENING_PAGE_ERROR;
        }
    }
    scene->page_end = text->count;
    return FDPS_OPENING_PAGE_DONE;
}

bool fdps_opening_scene_draw_shop_page(const fdps_opening_scene *scene, unsigned clock, uint8_t *pixels) {
    unsigned x = 20, y = 131;
    for (size_t i = scene->page_begin; i < scene->page_end; ++i) {
        const uint16_t word = scene->dialogue.words[i];
        if (word == FDPS_TEXT_LINE) {
            x = 20;
            y += VILLAGE_LINE_HEIGHT;
        } else {
            if (!village_glyph(scene, word, x, y, 208, pixels)) return false;
            x += 16;
        }
    }
    return overlay_cel(&scene->images[COMMAND].cel, 72 + (clock / 3u & 3u), 280, 166, pixels, NULL);
}

/* sub_35860 @0x35860、sub_35CC0 @0x35cc0 等村庄服务共用商店面板。 */
bool fdps_opening_scene_shop_panel(const fdps_opening_scene *scene, unsigned step, uint8_t *pixels) {
    if (step > 8) return SDL_SetError("Invalid original shop panel step");
    return scale_scene_cel(&scene->images[VILLAGE_SHOP_WINDOW].cel, 0, 140 - 136 * (int)step / 8,
                           80 + 41 * step / 8, step ? 312 * step / 8 : 4, step ? 76 * step / 8 : 2,
                           pixels, VGA_STRIDE, VGA_H);
}

bool fdps_opening_scene_draw_shop(const fdps_opening_scene *scene, uint32_t funds, int option,
                                  unsigned zoom, int window, unsigned group, bool show_funds,
                                  bool returning, uint8_t *pixels) {
    const unsigned commands = fdps_opening_scene_shop_commands(group);
    if (group >= SDL_arraysize(shop_frames) || option >= (int)commands || option < -1 || zoom > 8 || window > 8 || window < -1)
        return SDL_SetError("Invalid original shop frame");
    const fdps_cel *base = &scene->images[VILLAGE_ITEM_SHOP + group].cel;
    const fdps_cel *command = &scene->images[COMMAND].cel;
    uint8_t background[VGA_W * VGA_H] = {0};
    if (fdps_cel_decode(base, 0, background, VGA_STRIDE, sizeof(background)) != 0)
        return SDL_SetError("Cannot draw original shop background");
    if (zoom < 8) {
        zoom_village(pixels, background, 159, 99, zoom);
        return true;
    }
    SDL_memcpy(pixels, background, sizeof(background));
    if (window >= 0 && !fdps_opening_scene_shop_panel(scene, (unsigned)window, pixels)) return false;
    if (show_funds) {
        for (unsigned i = 0; i < 3; ++i)
            if (!overlay_cel(command, 52 + i, 8 + 25 * i, 104, pixels, NULL)) return false;
        if (!village_number(scene, (int32_t)funds, 8, 27, 108, 0, pixels)) return false;
    }
    if (option < 0) return true;
    for (unsigned i = 0; i < commands; ++i) {
        const unsigned x = 299 - 26 * commands + 26 * i;
        if (!overlay_cel(command, i == (unsigned)option ? 26 : 27, x, 106, pixels, NULL) ||
            !overlay_cel(command, shop_frames[group][i], x, 106, pixels, NULL)) return false;
    }
    const fdps_text_run *greeting = &scene->shop_greetings[group][returning];
    unsigned x = 20, y = 131;
    for (size_t i = 0; i < greeting->count; ++i) {
        if (greeting->words[i] == FDPS_TEXT_LINE) {
            x = 20;
            y += VILLAGE_LINE_HEIGHT;
        } else if (greeting->words[i] == FDPS_TEXT_PAGE) {
            break;
        } else {
            if (!village_glyph(scene, greeting->words[i], x, y, 208, pixels)) return false;
            x += 16;
        }
    }
    return true;
}

static bool village_shop_arrows(const fdps_opening_scene *scene, unsigned first, unsigned limit, unsigned count,
                                unsigned clock, uint8_t *pixels) {
    const fdps_cel *command = &scene->images[COMMAND].cel;
    const unsigned phase = (clock / 5) & 1u;
    return (!first || overlay_cel(command, 68 + phase, 153, 127, pixels, NULL)) &&
           (first + limit >= count || command_at_edge(scene, 70 + phase, 153, 186, pixels));
}

/* sub_32710 @0x32710、sub_336D0 @0x336d0 将面板从 (5,3) 裁切 304×67 后复制到 (8,125)。 */
static bool village_shop_inner_panel(const fdps_opening_scene *scene, uint8_t *pixels) {
    enum { PANEL_WIDTH = 312, PANEL_HEIGHT = 76, INNER_WIDTH = 304, INNER_HEIGHT = 67 };
    uint8_t raw[PANEL_WIDTH * PANEL_HEIGHT] = {0};
    if (fdps_cel_decode(&scene->images[VILLAGE_SHOP_WINDOW].cel, 0, raw, PANEL_WIDTH, sizeof(raw)) != 0)
        return SDL_SetError("Cannot draw the original shop list panel");
    for (unsigned row = 0; row < INNER_HEIGHT; ++row)
        SDL_memcpy(pixels + (125 + row) * VGA_STRIDE + 8, raw + (3 + row) * PANEL_WIDTH + 5, INNER_WIDTH);
    return true;
}

/* sub_336D0 @0x336d0：SELBAR.CEL 第 2 帧只写入左侧 101 列，余下 50 列透明。 */
static bool village_member_selection(const fdps_opening_scene *scene, unsigned x, unsigned y, uint8_t *pixels) {
    enum { BAR_WIDTH = 151, BAR_HEIGHT = 17, MEMBER_WIDTH = 101 };
    const fdps_cel *bar = &scene->images[VILLAGE_SELECTION].cel;
    uint8_t tile[BAR_WIDTH * BAR_HEIGHT] = {0};
    if (bar->info.width != BAR_WIDTH || bar->info.height != BAR_HEIGHT ||
        x > VGA_W - MEMBER_WIDTH || y > VGA_H - BAR_HEIGHT)
        return SDL_SetError("Invalid village member selection bar");
    uint8_t *dest = pixels + y * VGA_STRIDE + x;
    for (unsigned row = 0; row < BAR_HEIGHT; ++row)
        SDL_memcpy(tile + row * BAR_WIDTH, dest + row * VGA_STRIDE, MEMBER_WIDTH);
    if (fdps_cel_decode(bar, 2, tile, BAR_WIDTH, sizeof(tile)) != 0)
        return SDL_SetError("Cannot draw village member selection bar");
    for (unsigned row = 0; row < BAR_HEIGHT; ++row)
        SDL_memcpy(dest + row * VGA_STRIDE, tile + row * BAR_WIDTH, MEMBER_WIDTH);
    return true;
}

/* sub_32A70 @0x32a70 在货品名称右边标出价格与类别。 */
bool fdps_opening_scene_shop_stock(const fdps_opening_scene *scene, const fdps_village_stock *stock,
                                   unsigned first, unsigned selection, unsigned clock, uint8_t *pixels) {
    if (!village_shop_inner_panel(scene, pixels)) return false;
    const fdps_cel *command = &scene->images[COMMAND].cel, *bar = &scene->images[VILLAGE_SELECTION].cel;
    for (unsigned i = 0; i < 6 && first + i < stock->count; ++i) {
        const unsigned x = 19 + 145 * (i & 1u), y = 133 + 19 * (i / 2);
        const fdps_item_parameters item = stock->items[first + i];
        const unsigned label = item.type > 0 && item.type <= 21 ? 64 : item.type <= 39 ? 65 :
                               item.effect == 11 ? 62 : item.effect == 12 ? 63 : 67;
        const int value = label == 64 ? item.attack : label == 65 ? item.defense : item.power;
        if ((first + i == selection && !overlay_cel(bar, 1, x - 5, y - 1, pixels, NULL)) ||
            !village_text(scene, stock->ids[first + i] + 201u, NULL, x, y, 208, pixels) ||
            !overlay_cel(command, 41, x + 84, y - 1, pixels, NULL) ||
            !village_number(scene, item.price, 5, x + 100, y, 0, pixels) ||
            !command_at_edge(scene, label, x + 84, y + 8, pixels) ||
            (label != 67 && !village_number(scene, value, 4, x + 106, y + 8, 0, pixels))) return false;
    }
    return village_shop_arrows(scene, first, 6, stock->count, clock, pixels);
}

/* sub_33230 @0x332df 和 sub_336D0 @0x339d3 给模式 9 的是底色权重 10。
 * sub_5761B @0x57647 交换乘法表后，0x57691 读小像的 6 份，0x576a0 读底色的 10 份。 */
static bool village_shop_icon(const fdps_opening_scene *scene, const fdps_saved_unit *unit,
                              unsigned stage, unsigned clock, unsigned x, unsigned y, bool preview, uint8_t *pixels) {
    const fdps_cel *command = &scene->images[COMMAND].cel;
    const scene_blend dim = {&scene->mix, 6, -1};
    const bool unavailable = stage >= 23 && unit->character_id == 1;
    /* sub_32C40 先清零预览页，在上面画底座和小像。sub_330E0 再将非零像素
     * 盖到选中条上。只有混色小像会读取底色，保留这一格的背景就足够。 */
    uint8_t background[TILE][TILE];
    uint8_t *origin = pixels + y * VGA_STRIDE + x;
    if (preview && unavailable) {
        for (unsigned i = 0; i < TILE; ++i) {
            SDL_memcpy(background[i], origin + i * VGA_STRIDE, TILE);
            SDL_memset(origin + i * VGA_STRIDE, 0, TILE);
        }
    }
    const unsigned pose = idle_phase(4 * (clock / 6));
    const unsigned base = y + (preview ? 17 : 16);
    if (!overlay_cel(command, 42, x - 2, base, pixels, NULL) ||
        !overlay_cel(command, 43, x + 23, base, pixels, NULL) ||
        !overlay_cel(&scene->images[ICON].cel, 12u * unit->icon_id + pose, x, y, pixels, unavailable ? &dim : NULL))
        return false;
    if (preview && unavailable) {
        for (unsigned i = 0; i < TILE; ++i)
            for (unsigned j = 0; j < TILE; ++j)
                if (!origin[i * VGA_STRIDE + j]) origin[i * VGA_STRIDE + j] = background[i][j];
    }
    return true;
}

/* sub_336D0 @0x336d0 的角色网格在面板内按三列排列。 */
bool fdps_opening_scene_shop_members(const fdps_opening_scene *scene, const fdps_active_snapshot *party,
                                     unsigned first, unsigned selection, unsigned clock, uint8_t *pixels) {
    if (!village_shop_inner_panel(scene, pixels)) return false;
    for (unsigned i = 0; i < 6 && first + i < party->header.roster_count; ++i) {
        const fdps_saved_unit *unit = &party->roster[first + i];
        const unsigned x = 14 + 101 * (i % 3), y = 131 + 27 * (i / 3);
        if ((first + i == selection && !village_member_selection(scene, x - 6, y + 5, pixels)) ||
            !village_shop_icon(scene, unit, party->header.stage, clock, x, y, false, pixels) ||
            !village_text(scene, unit->character_id + 1u, NULL, x + 28, y + 6, 208, pixels)) return false;
    }
    return village_shop_arrows(scene, first, 6, party->header.roster_count, clock, pixels);
}

/* sub_352C0 @0x352c0 每页最多三名，第二行标出目标职业。 */
bool fdps_opening_scene_church_ranks(const fdps_opening_scene *scene, const fdps_active_snapshot *party,
                                     const uint8_t *members, const fdps_saved_unit *ranks, unsigned count,
                                     unsigned selection, unsigned clock, uint8_t *pixels) {
    if (!village_shop_inner_panel(scene, pixels)) return false;
    const unsigned first = selection - selection % 3;
    const fdps_cel *command = &scene->images[COMMAND].cel;
    const fdps_cel *icons = &scene->images[ICON].cel;
    for (unsigned i = 0; i < 3 && first + i < count; ++i) {
        const fdps_saved_unit *unit = &party->roster[members[first + i]];
        const unsigned x = 14 + 101 * i, y = 131;
        const unsigned pose = idle_phase(4 * (clock / 6));
        if ((first + i == selection && !village_member_selection(scene, x - 6, y + 5, pixels)) ||
            !overlay_cel(command, 42, x - 2, y + 16, pixels, NULL) ||
            !overlay_cel(command, 43, x + 23, y + 16, pixels, NULL) ||
            !overlay_cel(icons, 12u * unit->icon_id + pose, x, y, pixels, NULL) ||
            !village_text(scene, unit->character_id + 1u, NULL, x + 28, y + 6, 208, pixels) ||
            !village_text(scene, ranks[first + i].class_id + 161u, NULL, x + 36, y + 30, 208, pixels) ||
            !overlay_cel(command, 58, x - 2, y + 34, pixels, NULL) ||
            !village_number(scene, unit->level, 2, x + 20, y + 34, 0, pixels)) return false;
    }
    return village_shop_arrows(scene, first, 3, count, clock, pixels);
}

/* sub_345A0 @0x345a0 依次显示移动力、攻防命中、HP 和 MP 的成长。 */
bool fdps_opening_scene_church_growth(const fdps_opening_scene *scene, const fdps_saved_unit *before,
                                      const fdps_saved_unit *after, unsigned page, unsigned clock, uint8_t *pixels) {
    const fdps_base_stats old = fdps_save_unit_base_stats(before), next = fdps_save_unit_base_stats(after);
    const int gains[][3] = {{0, after->movement_points - before->movement_points},
                            {next.attack - old.attack, next.defense - old.defense, next.accuracy - old.accuracy},
                            {fdps_save_unit_max_hp(after) - fdps_save_unit_max_hp(before),
                             fdps_save_unit_max_mp(after) - fdps_save_unit_max_mp(before)}};
    if (page >= SDL_arraysize(gains)) return SDL_SetError("Invalid original church growth page");
    const unsigned lines = page == 1 ? 3 : 2;
    for (unsigned i = 0; i < lines; ++i) {
        /* sub_345A0 @0x3495d 将旧头像名和新职业直接写在打开的对话框上。末行的 -3 显示等键图标。 */
        const fdps_text_values values = {.common = {{before->icon_id + 1u, true}, {after->class_id + 161u, true}},
                                         .decimal_glyphs = &decimal_glyphs, .number = gains[page][i]};
        if (!fdps_opening_scene_shop_message(scene, growth_fragments[page] + i, &values, 131 + 19 * i,
                                             i + 1 == lines ? FDPS_SHOP_WAIT : FDPS_SHOP_TEXT_ONLY, clock, pixels))
            return false;
    }
    return true;
}

static bool village_stat(const fdps_opening_scene *scene, int32_t before, int32_t after,
                         unsigned x, unsigned y, uint8_t *pixels) {
    const unsigned color = after > before ? 3u : after < before ? 2u : 0u;
    return village_number(scene, after, 3, x, y, color, pixels);
}

/* sub_330E0 @0x330e0 绘制三列预览，sub_33230 @0x33230 使用当前属性判定数字颜色。 */
bool fdps_opening_scene_shop_equipment(const fdps_opening_scene *scene, const fdps_active_snapshot *party,
                                       const fdps_village_equipment *equipment, unsigned first,
                                       unsigned selection, unsigned clock, uint8_t *pixels) {
    if (!village_shop_inner_panel(scene, pixels)) return false;
    const fdps_cel *command = &scene->images[COMMAND].cel;
    for (unsigned i = 0; i < 3 && first + i < party->header.roster_count; ++i) {
        const fdps_saved_unit *unit = &party->roster[first + i];
        const fdps_village_equipment *preview = &equipment[first + i];
        const unsigned x = 12 + 101 * i, y = 134;
        if ((first + i == selection && !village_member_selection(scene, x - 4, y + 8, pixels)) ||
            !village_shop_icon(scene, unit, party->header.stage, clock, x, y, true, pixels) ||
            !village_text(scene, unit->character_id + 1u, NULL, x + 30, y + 9, 208, pixels)) return false;
        if (!preview->eligible) {
            if (!village_text(scene, 503, NULL, x + 14, y + 35, 43, pixels)) return false;
            continue;
        }
        const fdps_combat_stats before = fdps_save_unit_combat_stats(unit), after = preview->stats;
        if (!overlay_cel(command, 44, x + 4, y + 34, pixels, NULL) ||
            !overlay_cel(command, 47, x + 51, y + 34, pixels, NULL) ||
            !village_stat(scene, before.evasion, after.evasion, x + 26, y + 34, pixels) ||
            !village_stat(scene, before.accuracy, after.accuracy, x + 26, y + 43, pixels) ||
            !village_stat(scene, before.attack, after.attack, x + 73, y + 34, pixels) ||
            !village_stat(scene, before.defense, after.defense, x + 73, y + 43, pixels)) return false;
    }
    return village_shop_arrows(scene, first, 3, party->header.roster_count, clock, pixels);
}

/* sub_17990 @0x17990 在商店背景上用同一组回答图块。 */
bool fdps_opening_scene_shop_message(const fdps_opening_scene *scene, unsigned fragment,
                                     const fdps_text_values *values, unsigned y,
                                     int choice, unsigned clock, uint8_t *pixels) {
    if (!village_text(scene, fragment, values, 20, y, 208, pixels)) return false;
    if (choice == FDPS_SHOP_TEXT_ONLY) return true;
    const fdps_cel *buttons = &scene->images[SHADOW].cel;
    const unsigned pose = (clock / 3u) & 3u;
    if (choice == FDPS_SHOP_WAIT)
        return overlay_cel(&scene->images[COMMAND].cel, 72 + pose, 280, 166, pixels, NULL);
    return overlay_cel(buttons, choice ? 8 : 4 + pose, 229, 103, pixels, NULL) &&
           overlay_cel(buttons, choice ? 9 + pose : 13, 255, 103, pixels, NULL);
}

/* sub_31BC0 @0x31bc0 循环水池色号 240 至 244。 */
void fdps_opening_scene_village_palette(uint8_t palette[VGA_PALETTE_SIZE], unsigned clock) {
    const unsigned phase = clock / 3 % 5;
    for (unsigned i = 0; i < 5; ++i) SDL_memcpy(palette + (240 + i) * 3, water_palette[(phase + i) % 5], 3);
}

/* sub_1E840 的 13 个位置从 0x1c280 读取，sub_1EA80 @0x1ea80 每个数字前进 28 像素。 */
bool fdps_opening_scene_turn_number(const fdps_opening_scene *scene, const fdps_saf *saf,
                                   unsigned turn, unsigned slide, uint8_t *pixels) {
    if (slide >= SDL_arraysize(turn_number_x)) return SDL_SetError("Invalid turn number slide %u", slide);
    const int x = turn_number_x[slide];
    if (!fdps_opening_scene_field_saf(scene, saf, 0, x - 4, 68, true, pixels, NULL)) return false;
    char text[12];
    SDL_snprintf(text, sizeof(text), "%u", turn);
    for (const char *digit = text; *digit; ++digit) {
        int digit_x = 276 - x + 28 * (int)(digit - text);
        if (!fdps_opening_scene_field_saf(scene, saf, (unsigned)(*digit - '0' + 1), digit_x, 68, true, pixels, NULL))
            return false;
    }
    return true;
}

/* sub_1F510 @0x1f510 将数字按四格右对齐，回复和伤害采用不同字形组。 */
bool fdps_opening_scene_field_number(fdps_opening_scene *scene, int x, int y, unsigned value,
                                    unsigned first_digit, unsigned step, uint8_t *pixels) {
    if (step >= SDL_arraysize(field_number_height) - 3) return SDL_SetError("Invalid field number frame %u", step);
    char digits[5];
    SDL_snprintf(digits, sizeof(digits), "%u", value);
    unsigned column = 4u - (unsigned)SDL_strlen(digits);
    const fdps_cel_info *number = &scene->images[NUMBER].cel.info;
    for (const char *digit = digits; *digit; ++digit, ++column) {
        const int left = x + TILE + 2 + 6 * (int)column;
        const int top = y + 21 + field_number_height[step + column];
        if (left < 0 || left + number->width > WORK_WIDTH || top < 0 || top + number->height > WORK_HEIGHT) continue;
        if (!draw_cel(scene, NUMBER, first_digit + (unsigned)(*digit - '0'), left, top, 16, -1)) return false;
    }
    copy_view(scene, pixels);
    return true;
}

/* sub_17530 @0x17530 将不补零的数字写入独立的浮字或升级底板。 */
static bool draw_reward_number(const fdps_opening_scene *scene, uint8_t *pixels, size_t size,
                               size_t pitch, size_t offset, unsigned value) {
    char digits[6];
    SDL_snprintf(digits, sizeof(digits), "%u", value);
    for (const char *digit = digits; *digit; ++digit, offset += 6) {
        if (offset >= size || fdps_cel_decode(&scene->images[NUMBER].cel, number_glyph(*digit),
                                             pixels + offset, pitch, size - offset) != 0)
            return SDL_SetError("Cannot draw the original reward number");
    }
    return true;
}

/* sub_1DD30 @0x1dd30 叠加 COMMAND.CEL 帧 35，只混色其非零像素。 */
bool fdps_opening_scene_experience(fdps_opening_scene *scene, int x, int y, unsigned amount,
                                   unsigned step, uint8_t *pixels) {
    enum { WIDTH = 40, HEIGHT = 8, COMMAND_HEIGHT = 22 };
    uint8_t label[WIDTH * COMMAND_HEIGHT] = {0};
    const fdps_cel *command = &scene->images[COMMAND].cel;
    if (fdps_cel_decode(command, 35, label, WIDTH, sizeof(label)) != 0 ||
        !draw_reward_number(scene, label, sizeof(label), WIDTH, 18, amount))
        return SDL_SetError("Cannot draw the original experience label");
    const unsigned rise = SDL_min(6u + 2u * step, 24u), weight = 8u + rise / 3u;
    x += TILE;
    y += 32 - (int)rise;
    for (int row = SDL_max(0, -y); row < SDL_min(HEIGHT, WORK_HEIGHT - y); ++row) {
        for (int col = SDL_max(0, -x); col < SDL_min(WIDTH, WORK_WIDTH - x); ++col) {
            const uint8_t src = label[row * WIDTH + col];
            uint8_t *dst = scene->work + (y + row) * WORK_WIDTH + x + col;
            if (src) *dst = fdps_saf_palette_mix(&scene->mix, src, *dst, weight);
        }
    }
    copy_view(scene, pixels);
    return true;
}

static bool draw_learned_spell(fdps_opening_scene *scene, unsigned id) {
    fdps_text_run text = {0};
    if (!fdps_text_load_fragment(&text, scene->field.file, &scene->field.index, "FDETXT00.TXT", id + 446u))
        return false;
    fd_glyph16_target target = {scene->level_panel, sizeof(scene->level_panel), LEVEL_WIDTH,
                               72, 45, LEVEL_WIDTH, LEVEL_HEIGHT, 0};
    bool ok = true;
    for (size_t i = 0; i < text.count && target.x < LEVEL_WIDTH; ++i, target.x += 16) {
        const size_t at = (size_t)text.words[i] * FD_GLYPH16_SIZE;
        if (at >= scene->font_size || fd_glyph16_draw(&target, scene->font + at, scene->font_size - at,
                                                    208, 109) != 0) {
            ok = SDL_SetError("Invalid level-up spell text %u", id);
            break;
        }
    }
    SDL_free(text.words);
    return ok;
}

/* sub_1DD30 @0x1dd30 和 sub_1E370 @0x1e370 在 LEVUP.CEL 中填入等级及五项增量。 */
bool fdps_opening_scene_prepare_level(fdps_opening_scene *scene, const fdps_saved_unit *before,
                                      const fdps_saved_unit *unit) {
    scene_image *image = &scene->images[LEVEL];
    if (!image->bytes) {
        scene_archive misc = {0};
        const bool loaded = open_archive(&misc, scene->disc, "MISC.VFS") &&
                            load_image(image, scene->disc, &misc, "LEVUP.CEL");
        close_archive(&misc);
        if (!loaded) return false;
    }
    uint8_t *panel = scene->level_panel;
    const size_t size = sizeof(scene->level_panel);
    SDL_memset(panel, 0, size);
    if (image->cel.info.width != LEVEL_WIDTH || image->cel.info.height != LEVEL_HEIGHT ||
        fdps_cel_decode(&image->cel, 0, panel, LEVEL_WIDTH, size) != 0)
        return SDL_SetError("Cannot decode the original level-up panel");
    for (unsigned id = 0; id < FDPS_SAVE_SPELL_COUNT; ++id) {
        const unsigned mask = 1u << (id % 8u);
        if ((unit->learned_spells[id / 8u] & mask) && !(before->learned_spells[id / 8u] & mask) &&
            !draw_learned_spell(scene, id)) return false;
    }
    const fdps_base_stats old_base = fdps_save_unit_base_stats(before), base = fdps_save_unit_base_stats(unit);
    const unsigned gains[] = {unit->level, (unsigned)(base.attack - old_base.attack),
                              (unsigned)(base.defense - old_base.defense), (unsigned)(base.accuracy - old_base.accuracy),
                              fdps_save_unit_max_hp(unit) - fdps_save_unit_max_hp(before),
                              fdps_save_unit_max_mp(unit) - fdps_save_unit_max_mp(before)};
    for (size_t i = 0; i < SDL_arraysize(level_number_offsets); ++i) {
        if (!draw_reward_number(scene, panel, size, LEVEL_WIDTH, level_number_offsets[i], gains[i])) return false;
    }
    return true;
}

bool fdps_opening_scene_draw_level(fdps_opening_scene *scene, uint8_t icon, unsigned clock, uint8_t *pixels) {
    for (size_t row = 0; row < LEVEL_HEIGHT; ++row)
        SDL_memcpy(scene->work + (88u + row) * WORK_WIDTH + 98u,
                   scene->level_panel + row * LEVEL_WIDTH, LEVEL_WIDTH);
    if (!draw_cel(scene, ICON, 12u * icon + idle_phase(clock), 168, 101, 16, -1)) return false;
    copy_view(scene, pixels);
    return true;
}

static bool draw_dialogue_panel(fdps_opening_scene *scene) {
    return draw_cel(scene, MESSAGE, 0, 29, 140, 16, -1) &&
           (scene->portrait < 0 || draw_cel(scene, FACE, (unsigned)scene->portrait, 32, 110, 16, -1));
}

/* sub_20A70 @0x20a70 隐藏光标平移镜头，再把对白框从说话人的格子拉伸到屏幕下方。 */
bool fdps_opening_scene_draw_focus(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time,
                                   bool terrain_hud, int panel_step, uint8_t *pixels) {
    if (!draw_world(scene, view, time, panel_step >= 0, WORLD_SCENE, NULL, NULL)) return false;
    if (panel_step < 0 && terrain_hud && view.scene->snapshot.header.show_terrain_info &&
        !draw_field_hud(scene, view, time.clock, NULL)) return false;
    if (panel_step >= 0) {
        const int last = FDPS_OPENING_PANEL_STEPS - 1;
        if (panel_step > last) return SDL_SetError("Invalid opening dialogue panel step");
        const int x = view.cursor_x - view.camera_x, y = view.cursor_y - view.camera_y;
        const int w = panel_step ? MESSAGE_WIDTH * panel_step / last : 4;
        const int h = panel_step ? MESSAGE_HEIGHT * panel_step / last : 2;
        if (!scale_scene_cel(&scene->images[MESSAGE].cel, 0, 20 + x + panel_step * (9 - x) / last,
                              20 + y + panel_step * (120 - y) / last, w, h, scene->work, WORK_WIDTH, WORK_HEIGHT))
            return false;
        /* sub_20A70 @0x20b0d / sub_2DBA0 @0x2dba0：计入地图收尾、缩放初始化及输出行和像素。 */
        scene->raster_us += 1620u + 162u * h + 36u * w * h / 100u;
    }
    copy_view(scene, pixels);
    return true;
}

/* sub_20A70 @0x20a70 通过 sub_2BF60 依次读取地形、影子和单位的时钟。 */
bool fdps_opening_scene_draw_focus_timed(fdps_opening_scene *scene, fdps_opening_view view, unsigned clock,
                                         bool terrain_hud, int panel_step, fdps_opening_clock_reader read_clock,
                                         void *clock_context, uint8_t *pixels, unsigned *ready_us) {
    scene->time.clock = clock;
    scene->read_clock = read_clock;
    scene->clock_context = clock_context;
    const bool drawn = fdps_opening_scene_draw_focus(scene, view, scene->time, terrain_hud, panel_step, pixels);
    scene->read_clock = NULL;
    scene->clock_context = NULL;
    if (drawn) *ready_us = scene->raster_us;
    return drawn;
}

static void retain_vga_pages(uint8_t *work, const uint8_t *front, const uint8_t *back) {
    SDL_memcpy(work, front, VGA_PAGE_BYTES);
    SDL_memset(work + VGA_PAGE_BYTES, 0, VGA_PAGE_SPAN - VGA_PAGE_BYTES);
    SDL_memcpy(work + VGA_PAGE_SPAN, back, WORLD_BYTES - VGA_PAGE_SPAN);
}

static bool draw_dialogue_backdrop(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time,
                                   bool panel, uint8_t *pixels) {
    const bool retain = panel && scene->fixed_portrait;
    if (!draw_world(scene, view, time, scene->cursor, retain ? WORLD_DIALOGUE : WORLD_SCENE, NULL, NULL) ||
        (panel && !draw_dialogue_panel(scene)))
        return false;
    scene->dialogue_world_ready = retain;
    copy_view(scene, pixels);
    /* sub_20820 @0x20820 将无框战场复制到两张相邻 320×200 页。第二张页的前段在收框时保持原图。 */
    if (scene->stage == 15 && !panel && !scene->fixed_portrait)
        retain_vga_pages(scene->field_pages, pixels, pixels);
    return true;
}

static unsigned draw_page_text(const fdps_opening_scene *scene, unsigned y, uint8_t *pixels) {
    size_t row = y * VGA_STRIDE + FONT_X, pos = row;
    unsigned glyphs = 0;
    for (size_t at = scene->page_begin; at < scene->page_end; ++at) {
        unsigned word = scene->dialogue.words[at];
        if (word == FDPS_TEXT_LINE) {
            row += FONT_LINE * VGA_STRIDE;
            pos = row;
        } else {
            const uint8_t *glyph = scene->font + word * FD_GLYPH16_SIZE;
            draw_glyph(pixels, pos + VGA_STRIDE + 1, glyph, 109);
            draw_glyph(pixels, pos, glyph, 208);
            pos += 16;
            ++glyphs;
        }
    }
    return glyphs;
}

/* sub_205B0 @0x205b0 开框后画头像，sub_1FF60 和 sub_14AB0 直接在画面上写文字。 */
bool fdps_opening_scene_draw_question(const fdps_opening_scene *scene, uint8_t pixels[VGA_W * VGA_H]) {
    if (scene->portrait >= 0 &&
        !overlay_cel(&scene->images[FACE].cel, (unsigned)scene->portrait, 12, 90, pixels, NULL)) return false;
    draw_page_text(scene, FONT_Y, pixels);
    return true;
}

/* sub_203D0 @0x203d0 / sub_17990 @0x17990 把已提交的对白矩形保存到紧凑位图，四角保持透明。 */
static void capture_dialogue_bitmap(uint8_t *bitmap, const uint8_t *pixels) {
    for (unsigned row = 0; row < MESSAGE_HEIGHT; ++row)
        SDL_memcpy(bitmap + row * MESSAGE_WIDTH,
                   pixels + (MESSAGE_Y + row) * VGA_STRIDE + MESSAGE_X, MESSAGE_WIDTH);
    bitmap[0] = bitmap[MESSAGE_WIDTH - 1] = 0;
    bitmap[MESSAGE_BITMAP_BYTES - MESSAGE_WIDTH] = bitmap[MESSAGE_BITMAP_BYTES - 1] = 0;
}

/* MAP15 事件 22 的 sub_205B0 @0x207b1 释放紧邻的两张 VGA 页，sub_203D0 @0x20459 重用同一段地图工作区。 */
void fdps_opening_scene_retain_fixed_dialogue_pages(fdps_opening_scene *scene, const uint8_t *front,
                                                     const uint8_t *back) {
    if (!scene->fixed_portrait) return;
    retain_vga_pages(scene->temporary, front, back);
    scene->dialogue_world_ready = true;
}

bool fdps_opening_scene_publish_page(fdps_opening_scene *scene, uint8_t pixels[VGA_W * VGA_H], unsigned *glyphs) {
    if (!fdps_opening_scene_draw_question(scene, pixels)) return false;
    *glyphs = 0;
    for (size_t at = scene->page_begin; at < scene->page_end; ++at)
        *glyphs += scene->dialogue.words[at] != FDPS_TEXT_LINE;
    capture_dialogue_bitmap(scene->dialogue_bitmap, pixels);
    scene->dialogue_bitmap_ready = true;
    return true;
}

/* sub_205B0 @0x205b0 释放两张紧凑 VGA 页，sub_17990 @0x17990 先保存带文字的消息位图。 */
bool fdps_opening_scene_open_confirmation(fdps_opening_scene *scene, const uint8_t *background,
                                         uint8_t pixels[VGA_W * VGA_H]) {
    SDL_memcpy(scene->field_pages, pixels, VGA_PAGE_BYTES);
    SDL_memcpy(scene->field_pages + VGA_PAGE_SPAN, background, sizeof(scene->field_pages) - VGA_PAGE_SPAN);
    if (!fdps_opening_scene_draw_question(scene, pixels)) return false;
    capture_dialogue_bitmap(scene->field_pages, pixels);
    return true;
}

/* sub_14AB0 @0x14ab0、sub_14EA0 @0x14ea0 在指定行写入答复，保留上一帧的地图和选项。 */
unsigned fdps_opening_scene_draw_reply(const fdps_opening_scene *scene, unsigned y, uint8_t pixels[VGA_W * VGA_H]) {
    return draw_page_text(scene, y, pixels);
}

static bool draw_opening(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time,
                         const fdps_saf *saf, const fdps_saf_frame *frame, int choice, unsigned wait_clock,
                         world_surface surface, const fdps_field_view *field, uint8_t pixels[VGA_W * VGA_H], size_t *drawn_tiles) {
    if (!draw_world(scene, view, time, !field && scene->cursor, surface, NULL, field)) return false;
    if (saf && fdps_saf_blit_frame_counted(saf, frame, scene->work, WORK_WIDTH, WORK_HEIGHT, WORK_WIDTH,
                                          WORLD_BYTES, TILE, TILE, &scene->mix, drawn_tiles, NULL) != FDPS_SAF_BLIT_OK)
        return SDL_SetError("Cannot compose opening SAF on map %d", scene->stage);
    const uint8_t *page_bitmap = NULL;
    if ((surface == WORLD_DIALOGUE || surface == WORLD_CONFIRMATION) && scene->dialogue_bitmap_ready)
        page_bitmap = scene->dialogue_bitmap;
    else if (surface == WORLD_CONFIRMATION) page_bitmap = scene->field_pages;
    const bool show_page = !field && scene->page_visible;
    if (show_page && !page_bitmap && !draw_dialogue_panel(scene)) return false;
    copy_view(scene, pixels);
    if (show_page) {
        /* sub_203D0 @0x203d0 和 sub_17990 @0x17a91 都叠加首次发布的非零像素。 */
        if (page_bitmap) {
            for (unsigned y = 0; y < MESSAGE_HEIGHT; ++y) {
                const uint8_t *src = page_bitmap + y * MESSAGE_WIDTH;
                uint8_t *dst = pixels + (MESSAGE_Y + y) * VGA_STRIDE + MESSAGE_X;
                for (unsigned x = 0; x < MESSAGE_WIDTH; ++x)
                    if (src[x]) dst[x] = src[x];
            }
        } else draw_page_text(scene, FONT_Y, pixels);
        /* sub_17990 @0x17990 从 SHADOW.CEL 取两项回答，当前选项每三个时钟换帧。 */
        if (choice >= 0) {
            if (page_bitmap && scene->portrait >= 0 &&
                !overlay_cel(&scene->images[FACE].cel, (unsigned)scene->portrait, 12, 90, pixels, NULL)) return false;
            const fdps_cel *buttons = &scene->images[SHADOW].cel;
            const unsigned pose = (wait_clock / 3u) & 3u;
            return overlay_cel(buttons, choice ? 8 : 4 + pose, 229, 103, pixels, NULL) &&
                   overlay_cel(buttons, choice ? 9 + pose : 13, 255, 103, pixels, NULL);
        }
        /* sub_203D0 @0x203d0 复制含文字的对白框后才绘制翻页箭头。 */
        if (!overlay_cel(&scene->images[COMMAND].cel, 72 + ((wait_clock / 3u) & 3u), 280, 166, pixels, NULL))
            return false;
        if (page_bitmap && scene->portrait >= 0 &&
            !overlay_cel(&scene->images[FACE].cel, (unsigned)scene->portrait, 12, 90, pixels, NULL)) return false;
        if (surface == WORLD_DIALOGUE) {
            /* sub_203D0 @0x203d0 在 0x20586 释放地图工作区，下次重用时保留跳过的像素。 */
            for (unsigned y = 0; y < VIEW_HEIGHT; ++y)
                SDL_memcpy(scene->work + (y + TILE) * WORK_WIDTH + TILE,
                           pixels + (y + VIEW_Y) * VGA_STRIDE + VIEW_X, VIEW_WIDTH);
            scene->dialogue_world_ready = true;
        }
    }
    return true;
}

bool fdps_opening_scene_draw(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time,
                             const fdps_saf *saf, const fdps_saf_frame *frame, uint8_t pixels[VGA_W * VGA_H]) {
    return draw_opening(scene, view, time, saf, frame, -1, time.clock,
                        scene->page_visible ? WORLD_DIALOGUE : WORLD_SCENE, NULL, pixels, NULL);
}

/* sub_222C0 @0x222c0 经 sub_2BF60 重绘地图和单位，再叠加 SAF 当拍画面。 */
bool fdps_opening_scene_draw_saf_timed(fdps_opening_scene *scene, fdps_opening_view view, const fdps_field_view *field, unsigned clock,
                                      const fdps_saf *saf, const fdps_saf_frame *frame,
                                      fdps_opening_clock_reader read_clock, void *clock_context,
                                      uint8_t pixels[VGA_W * VGA_H], uint64_t *ready_us) {
    scene->time.clock = clock;
    scene->read_clock = read_clock;
    scene->clock_context = clock_context;
    size_t drawn_tiles = 0;
    const bool drawn = draw_opening(scene, view, scene->time, saf, frame, -1, clock,
                                    !field && scene->page_visible ? WORLD_DIALOGUE : WORLD_SCENE, field, pixels, &drawn_tiles);
    scene->read_clock = NULL;
    scene->clock_context = NULL;
    /* sub_14140 @0x14140 在地图完成后叠画 SAF。原版 ICON0039 全幅 126 格连续六次约 17.14 ms。 */
    if (drawn) {
        const unsigned map_tail_us = view.scene->layer_count == 2 ? 260u : 0u;
        *ready_us = scene->raster_us + map_tail_us + (uint64_t)drawn_tiles * 136u;
    }
    return drawn;
}

bool fdps_opening_scene_draw_dialogue(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time,
                                     unsigned wait_clock, uint8_t pixels[VGA_W * VGA_H]) {
    return draw_opening(scene, view, time, NULL, NULL, -1, wait_clock,
                        scene->page_visible ? WORLD_DIALOGUE : WORLD_SCENE, NULL, pixels, NULL);
}

/* sub_203D0 @0x2049d 至 @0x20523 叠画位图、箭头和头像。sub_2F390 每个非零字节多执行四条指令。 */
bool fdps_opening_scene_dialogue_overlay_us(const fdps_opening_scene *scene, unsigned wait_clock, unsigned *duration) {
    fdps_cel_raster_work arrow, face = {0};
    if (!scene->dialogue_bitmap_ready ||
        fdps_cel_frame_work(&scene->images[COMMAND].cel, 72 + ((wait_clock / 3u) & 3u), &arrow) != 0 ||
        (scene->portrait >= 0 && fdps_cel_frame_work(&scene->images[FACE].cel, (unsigned)scene->portrait, &face) != 0))
        return SDL_SetError("Cannot time original dialogue overlay");
    unsigned cycles = 14u * MESSAGE_BITMAP_BYTES + arrow.plain + face.plain;
    for (size_t i = 0; i < MESSAGE_BITMAP_BYTES; ++i)
        cycles += 4u * (scene->dialogue_bitmap[i] != 0);
    /* 原版取点包含行迭代、调用和 CEL 初始化。GOODEND 地图 64 的叠画实测固定开销约 310 µs。 */
    const unsigned overhead_us = scene->stage == 64 ? 310u : 380u;
    *duration = overhead_us + (cycles + DRAW_CYCLES_PER_US / 2) / DRAW_CYCLES_PER_US;
    return true;
}

/* sub_203D0 @0x203d0、sub_1FF60 @0x1ff60 和 sub_20820 @0x20820 通过 sub_2BF60 更新地形和单位相位。 */
bool fdps_opening_scene_draw_dialogue_timed(fdps_opening_scene *scene, fdps_opening_view view, unsigned clock,
                                            unsigned wait_clock, fdps_opening_dialogue_frame frame,
                                            fdps_opening_clock_reader read_clock, void *clock_context,
                                            unsigned *map_ready_us, uint8_t pixels[VGA_W * VGA_H]) {
    const unsigned actor_before = scene->time.actor_steps;
    const unsigned clock_before = scene->actor_clock;
    scene->time.clock = clock;
    scene->read_clock = read_clock;
    scene->clock_context = clock_context;
    const bool drawn = frame == FDPS_OPENING_DIALOGUE_TEXT ?
        fdps_opening_scene_draw_dialogue(scene, view, scene->time, wait_clock, pixels) :
        draw_dialogue_backdrop(scene, view, scene->time, frame == FDPS_OPENING_DIALOGUE_BLANK, pixels);
    scene->read_clock = NULL;
    scene->clock_context = NULL;
    if (drawn && map_ready_us) *map_ready_us = scene->raster_us;
    if (drawn && scene->stage == 63)
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS dialogue map frame=%d clock=%u actors=%u->%u actor_clock=%u->%u ready_us=%u",
                     (int)frame, clock, actor_before & 15u, scene->time.actor_steps & 15u,
                     clock_before, scene->actor_clock, scene->raster_us);
    return drawn;
}

bool fdps_opening_scene_draw_common_dialogue(fdps_opening_scene *scene, fdps_opening_view view,
                                            fdps_opening_frame_time time, int choice, uint8_t pixels[VGA_W * VGA_H]) {
    return draw_opening(scene, view, time, NULL, NULL, choice, time.clock,
                        scene->page_visible && choice < 0 ? WORLD_DIALOGUE : WORLD_SCENE, NULL, pixels, NULL);
}

/* sub_17990 @0x17990 用上次回扫等待读到的时钟画选项，sub_2BF60 独立读取地图时钟。 */
bool fdps_opening_scene_draw_confirmation(fdps_opening_scene *scene, fdps_opening_view view,
                                          unsigned choice_clock, bool refused, fdps_opening_clock_reader read_clock,
                                          void *clock_context, uint8_t pixels[VGA_W * VGA_H], unsigned *ready_us) {
    scene->read_clock = read_clock;
    scene->clock_context = clock_context;
    const bool ok = draw_opening(scene, view, scene->time, NULL, NULL, (int)refused, choice_clock,
                                 WORLD_CONFIRMATION, NULL, pixels, NULL);
    scene->read_clock = NULL;
    scene->clock_context = NULL;
    if (ok) {
        /* sub_17990 @0x17990 把地图、文字和选项画在同一页，再提交视口。 */
        for (unsigned y = 0; y < VIEW_HEIGHT; ++y)
            SDL_memcpy(scene->work + (y + TILE) * WORK_WIDTH + TILE,
                       pixels + (y + VIEW_Y) * VGA_STRIDE + VIEW_X, VIEW_WIDTH);
        scene->dialogue_world_ready = scene->fixed_portrait;
        /* 原版 @0x17a91 至 @0x17bab 叠加消息位图和两个选项约需 21.9 ms。 */
        *ready_us = scene->raster_us + 21900u;
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS confirmation map actors=%u actor_clock=%u ready_us=%u",
                     scene->time.actor_steps & 15u, scene->actor_clock, scene->raster_us);
    }
    return ok;
}

/* sub_20C60 @0x20c60 以关卡编号选帧，在空画面以 (24,24) 为工作区原点。 */
bool fdps_opening_scene_chapter(fdps_opening_scene *scene, const fdps_saf *saf, unsigned stage,
                                uint8_t pixels[VGA_W * VGA_H]) {
    fdps_saf_frame frame;
    SDL_memset(pixels, 0, VGA_W * VGA_H);
    return (fdps_saf_read_frame(saf, stage, &frame) == 0 &&
            fdps_saf_blit_frame(saf, &frame, pixels, VGA_W, VGA_H, VGA_STRIDE, VGA_W * VGA_H,
                                 0, 0, &scene->mix) == FDPS_SAF_BLIT_OK) ||
           SDL_SetError("Cannot draw chapter card %u", stage);
}
