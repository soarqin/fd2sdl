#ifndef FDPS_OPENING_SCENE_H
#define FDPS_OPENING_SCENE_H

#include "opening.h"
#include "text.h"
#include "saf.h"
#include "session.h"
#include "common/video/vga_core.h"

typedef struct fdps_opening_scene fdps_opening_scene;

typedef struct {
    unsigned clock, actor_steps;
    bool alternate_tiles;
} fdps_opening_frame_time;

typedef unsigned (*fdps_opening_clock_reader)(void *context, unsigned raster_us);

typedef enum {
    FDPS_OPENING_PAGE_ERROR = -1, FDPS_OPENING_PAGE_DONE, FDPS_OPENING_PAGE_READY
} fdps_opening_page_result;

typedef enum {
    FDPS_OPENING_DIALOGUE_TEXT, FDPS_OPENING_DIALOGUE_BLANK, FDPS_OPENING_DIALOGUE_CLOSED
} fdps_opening_dialogue_frame;

typedef struct {
    fdps_opening_motion focus;
    bool opens_panel;
} fdps_opening_page_entry;

typedef enum {
    FDPS_FIELD_FREE, FDPS_FIELD_SELECT_LANDING, FDPS_FIELD_WALK, FDPS_FIELD_UNIT_MENU, FDPS_FIELD_SYSTEM_MENU,
    FDPS_FIELD_SAVE_MENU, FDPS_FIELD_SETTINGS_MENU,
    FDPS_FIELD_TARGET, FDPS_FIELD_ITEM_MENU, FDPS_FIELD_ITEM_LIST, FDPS_FIELD_ITEM_TARGET,
    FDPS_FIELD_PHASE, FDPS_FIELD_PHASE_CURSOR, FDPS_FIELD_PHASE_ITEM_CURSOR, FDPS_FIELD_PHASE_SPELL_CURSOR, FDPS_FIELD_HUD,
    FDPS_FIELD_SPELL_LIST, FDPS_FIELD_SPELL_TARGET, FDPS_FIELD_INFORMATION, FDPS_FIELD_UNIT_INSPECT, FDPS_FIELD_OVERVIEW
} fdps_field_mode;

typedef struct {
    fdps_field_mode mode;
    int camera_x, camera_y, cursor_x, cursor_y;
    const fdps_saved_unit *walking;
    const fdps_saved_unit *turned_actor;
    fdps_saved_cell walking_cell;
    unsigned facing, substep, turned_facing;
    unsigned disabled, selected, radius, spell_area;
    bool self_centered_spell;
    bool menu_cursor;
    unsigned information_step;
    const fdps_saved_unit *cure_target;
    fdps_field_cure_kind cure_kind;
    const fdps_field_spell_choice *cure_spell;
    bool measured_raster;
    const fdps_opening_ray *ray;
} fdps_field_view;

enum { FDPS_OVERVIEW_ZOOM_STEPS = 7 };
bool fdps_opening_scene_overview(const fdps_resume_state *state, const fdps_field_view *field,
                                 unsigned step, int marker, uint8_t pixels[VGA_W * VGA_H]);

enum { FDPS_SHORT_BAR_WIDTH = 43, FDPS_SHORT_BAR_HEIGHT = 6, FDPS_SHORT_BAR_FILL = 41,
       FDPS_SHORT_BAR_INTRO = 6 };
unsigned fdps_gauge_width(unsigned value, unsigned maximum, unsigned width);
void fdps_opening_scene_field_short_bar(const fdps_opening_scene *scene, int x, int y, unsigned width,
                                         const uint8_t *filled, const uint8_t *empty, unsigned step, uint8_t *pixels);

fdps_opening_scene *fdps_opening_scene_create(const fdps_disc *disc);
bool fdps_opening_scene_set_palette(fdps_opening_scene *scene, const uint8_t palette[VGA_PALETTE_SIZE]);
void fdps_opening_scene_close(fdps_opening_scene *scene);
enum { FDPS_INFORMATION_OPEN_STEPS = 19, FDPS_INFORMATION_CLOSE_STEPS = 13 };
bool fdps_opening_scene_prepare_information(fdps_opening_scene *scene, const fdps_active_snapshot *snapshot);
bool fdps_opening_scene_retain_duel(fdps_opening_scene *scene, const uint8_t pixels[VGA_W * VGA_H]);
bool fdps_opening_scene_dialogue(fdps_opening_scene *scene, unsigned stage, unsigned fragment);
bool fdps_opening_scene_item_dialogue(fdps_opening_scene *scene, unsigned fragment, uint8_t portrait);
void fdps_opening_scene_dialogue_context(fdps_opening_scene *scene, uint8_t portrait, bool cursor);
bool fdps_opening_scene_draw_cast_caption(const fdps_opening_scene *scene, uint8_t *pixels);
bool fdps_opening_scene_common_dialogue(fdps_opening_scene *scene, unsigned fragment, uint8_t portrait,
                                       bool show_cursor, const fdps_text_values *values);
bool fdps_opening_scene_chest_dialogue(fdps_opening_scene *scene, unsigned fragment, uint8_t portrait,
                                      const fdps_text_values *values, bool append);
/* choice 为 -1 时显示等待箭头，为 0 或 1 时突出所选回答。 */
bool fdps_opening_scene_draw_common_dialogue(fdps_opening_scene *scene, fdps_opening_view view,
                                            fdps_opening_frame_time time, int choice, uint8_t pixels[VGA_W * VGA_H]);
bool fdps_opening_scene_open_confirmation(fdps_opening_scene *scene, const uint8_t *background,
                                         uint8_t pixels[VGA_W * VGA_H]);
bool fdps_opening_scene_draw_confirmation(fdps_opening_scene *scene, fdps_opening_view view,
                                          unsigned choice_clock, bool refused, fdps_opening_clock_reader read_clock,
                                          void *clock_context, uint8_t pixels[VGA_W * VGA_H], unsigned *ready_us);
bool fdps_opening_scene_draw_question(const fdps_opening_scene *scene, uint8_t pixels[VGA_W * VGA_H]);
void fdps_opening_scene_retain_fixed_dialogue_pages(fdps_opening_scene *scene, const uint8_t *front,
                                                     const uint8_t *back);
bool fdps_opening_scene_publish_page(fdps_opening_scene *scene, uint8_t pixels[VGA_W * VGA_H], unsigned *glyphs);
unsigned fdps_opening_scene_draw_reply(const fdps_opening_scene *scene, unsigned y, uint8_t pixels[VGA_W * VGA_H]);
/* 消费下一个需等待确认的页面。遇到说话人时更新开局镜头。 */
fdps_opening_page_result fdps_opening_scene_next_page(fdps_opening_scene *scene, fdps_opening *opening,
                                                      fdps_opening_page_entry *entry);
enum { FDPS_OPENING_PANEL_STEPS = 7, FDPS_MESSAGE_SLIDE_STEPS = 6 };
bool fdps_opening_scene_draw_focus(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time,
                                   bool terrain_hud, int panel_step, uint8_t *pixels);
bool fdps_opening_scene_draw_focus_timed(fdps_opening_scene *scene, fdps_opening_view view, unsigned clock,
                                         bool terrain_hud, int panel_step, fdps_opening_clock_reader read_clock,
                                         void *clock_context, uint8_t *pixels, unsigned *ready_us);
/* 找到说话单位时写入其格坐标。续页沿用当前镜头目标。 */
fdps_opening_page_result fdps_opening_scene_next_dialogue(fdps_opening_scene *scene,
                                                          const fdps_active_snapshot *snapshot,
                                                          fdps_saved_cell *focus);
bool fdps_opening_scene_dialogue_has_page_break(const fdps_opening_scene *scene);
/* 采样原版 25 Hz 时钟，更新地图和单位各自的动画计数。 */
fdps_opening_frame_time fdps_opening_scene_tick(fdps_opening_scene *scene, unsigned clock);
void fdps_opening_scene_restore_time(fdps_opening_scene *scene, fdps_opening_frame_time time,
                                     unsigned tile_clock, unsigned actor_clock);
/* 使用原版 25 Hz 场景计时，输出 320×200 调色板索引。 */
bool fdps_opening_scene_draw(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time,
                             const fdps_saf *saf, const fdps_saf_frame *frame, uint8_t pixels[VGA_W * VGA_H]);
/* 战场施法传入当前行走姿态，地图演出以移动后的落点绘制施法者。 */
bool fdps_opening_scene_draw_saf_timed(fdps_opening_scene *scene, fdps_opening_view view, const fdps_field_view *field, unsigned clock,
                                      const fdps_saf *saf, const fdps_saf_frame *frame,
                                      fdps_opening_clock_reader read_clock, void *clock_context,
                                      uint8_t pixels[VGA_W * VGA_H], uint64_t *ready_us);
bool fdps_opening_scene_draw_dialogue(fdps_opening_scene *scene, fdps_opening_view view, fdps_opening_frame_time time,
                                     unsigned wait_clock, uint8_t pixels[VGA_W * VGA_H]);
bool fdps_opening_scene_dialogue_overlay_us(const fdps_opening_scene *scene, unsigned wait_clock, unsigned *duration);
bool fdps_opening_scene_draw_dialogue_timed(fdps_opening_scene *scene, fdps_opening_view view, unsigned clock,
                                            unsigned wait_clock, fdps_opening_dialogue_frame frame,
                                            fdps_opening_clock_reader read_clock, void *clock_context,
                                            unsigned *map_ready_us, uint8_t pixels[VGA_W * VGA_H]);
/* 战场等待输入时使用活动存档的镜头、光标和单位。 */
bool fdps_opening_scene_draw_field(fdps_opening_scene *scene, const fdps_session *session, fdps_opening_frame_time time,
                                   const fdps_field_view *field, uint8_t pixels[VGA_W * VGA_H]);
bool fdps_opening_scene_draw_field_timed(fdps_opening_scene *scene, const fdps_session *session,
                                         const fdps_field_view *field, fdps_opening_frame_time *time,
                                         fdps_opening_clock_reader read_clock, void *clock_context,
                                         unsigned *ready_us, uint8_t pixels[VGA_W * VGA_H]);
bool fdps_opening_scene_inventory(fdps_opening_scene *scene, const fdps_saved_unit *actor,
                                  const fdps_item_parameters *items, int selected);
bool fdps_opening_scene_spells(fdps_opening_scene *scene, const fdps_saved_unit *actor,
                              const fdps_spell_parameters *spells, const uint8_t *ids,
                              unsigned count, unsigned first, int selected);
enum { FDPS_INSPECT_PANE_WIDTH = 151, FDPS_INSPECT_PANE_HEIGHT = 149, FDPS_INSPECT_JUMP_STEPS = 86 };
typedef struct { unsigned step, last_clock; } fdps_inspect_portrait;
void fdps_opening_scene_copy_inspect_pane(const fdps_opening_scene *scene, const uint8_t *screen, uint8_t *out);
void fdps_opening_scene_inspect_transition(const fdps_opening_scene *scene, const uint8_t *previous,
                                          unsigned step, bool second_page, uint8_t *pixels);
void fdps_opening_scene_inventory_background(fdps_opening_scene *scene, const uint8_t *pixels);
bool fdps_opening_scene_draw_inventory(const fdps_opening_scene *scene, uint8_t icon, unsigned clock,
                                       unsigned step, bool waiting, const fdps_inspect_portrait *portrait, uint8_t *pixels);
bool fdps_opening_scene_field_flash(fdps_opening_scene *scene, const fdps_field_view *field,
                                   const fdps_saved_unit *actor, int color, unsigned clock, uint8_t *pixels);
bool fdps_opening_scene_field_round_rest(fdps_opening_scene *scene, const fdps_field_view *field,
                                        const fdps_saved_unit *actors, const unsigned *slots, size_t count,
                                        unsigned clock, uint8_t *pixels);
bool fdps_opening_scene_cure_status(fdps_opening_scene *scene, int x, int y, unsigned tick, uint8_t *pixels);
bool fdps_opening_scene_spell_boost(fdps_opening_scene *scene, int x, int y, unsigned stat,
                                   unsigned tick, unsigned phase, uint8_t *pixels);
bool fdps_opening_scene_spell_miss(fdps_opening_scene *scene, int x, int y, unsigned tick, uint8_t *pixels);
void fdps_opening_scene_begin_range(fdps_opening_scene *scene);
void fdps_opening_scene_menu_palette(uint8_t palette[VGA_PALETTE_SIZE], unsigned phase);
bool fdps_opening_scene_seed_title_resume(fdps_opening_scene *scene, const fdps_resume_state *state);
void fdps_opening_scene_store_phase(fdps_opening_scene *scene, const fdps_saf *clip);
void fdps_opening_scene_dim_field(const fdps_opening_scene *scene, const uint8_t *background,
                                 unsigned darkness, uint8_t *pixels);
bool fdps_opening_scene_field_saf(const fdps_opening_scene *scene, const fdps_saf *saf, unsigned index,
                                  int x, int y, bool within_viewport, uint8_t *pixels, size_t *drawn_tiles);
bool fdps_opening_scene_mix_full_saf(const fdps_opening_scene *scene, const fdps_saf *saf, unsigned index,
                                    unsigned source_weight, uint8_t *pixels);
bool fdps_opening_scene_defeat_fade(const fdps_opening_scene *scene, const fdps_saf *saf,
                                    const uint8_t *background, unsigned step, uint8_t *pixels);
unsigned fdps_opening_scene_message_slide_rows(unsigned step);
bool fdps_opening_scene_slide_message(fdps_opening_scene *scene, const uint8_t *background,
                                      unsigned step, uint8_t *pixels);
typedef enum { FDPS_RESUME_MAP, FDPS_RESUME_TERRAIN, FDPS_RESUME_CURSOR } fdps_resume_overlay;
bool fdps_opening_scene_draw_map_view(fdps_opening_scene *scene, fdps_opening_view view, unsigned clock,
                                      fdps_opening_clock_reader read_clock, void *clock_context,
                                      fdps_resume_overlay overlay, unsigned *ready_us, uint8_t *pixels);
bool fdps_opening_scene_draw_resume(fdps_opening_scene *scene, const fdps_resume_state *state,
                                    unsigned clock, fdps_opening_clock_reader read_clock, void *clock_context,
                                    fdps_resume_overlay overlay, unsigned *ready_us, uint8_t *pixels);
bool fdps_opening_scene_disc_notice(fdps_opening_scene *scene, int disc, bool acknowledged, uint8_t *pixels);
typedef struct {
    unsigned option, previous, travel, zoom, clock;
    bool transition;
} fdps_village_frame;
bool fdps_opening_scene_load_village(fdps_opening_scene *scene);
bool fdps_opening_scene_draw_revival(fdps_opening_scene *scene, const fdps_active_snapshot *party,
                                     const uint16_t costs[FDPS_SAVE_ROSTER_CAPACITY], unsigned clock, uint8_t *pixels);
bool fdps_opening_scene_draw_slots(fdps_opening_scene *scene, bool loading, const fdps_manual_slot *slots, uint8_t *pixels);
bool fdps_opening_scene_draw_slot_selection(const fdps_opening_scene *scene, unsigned selected, unsigned clock, uint8_t *pixels);
void fdps_opening_scene_unload_village(fdps_opening_scene *scene);
bool fdps_opening_scene_draw_village(const fdps_opening_scene *scene, uint8_t icon,
                                     fdps_village_frame frame, uint8_t *pixels);
unsigned fdps_opening_scene_shop_commands(unsigned group);
int fdps_opening_scene_shop_command(unsigned group, unsigned option);
bool fdps_opening_scene_shop_talk(fdps_opening_scene *scene, unsigned stage, unsigned group);
bool fdps_opening_scene_shop_common(fdps_opening_scene *scene, unsigned fragment);
bool fdps_opening_scene_shop_panel(const fdps_opening_scene *scene, unsigned step, uint8_t *pixels);
fdps_opening_page_result fdps_opening_scene_next_shop_page(fdps_opening_scene *scene);
bool fdps_opening_scene_draw_shop_page(const fdps_opening_scene *scene, unsigned clock, uint8_t *pixels);
bool fdps_opening_scene_draw_shop(const fdps_opening_scene *scene, uint32_t funds, int option,
                                  unsigned zoom, int window, unsigned group, bool show_funds,
                                  bool returning, uint8_t *pixels);
bool fdps_opening_scene_shop_stock(const fdps_opening_scene *scene, const fdps_village_stock *stock,
                                   unsigned first, unsigned selection, unsigned clock, uint8_t *pixels);
bool fdps_opening_scene_shop_members(const fdps_opening_scene *scene, const fdps_active_snapshot *party,
                                     unsigned first, unsigned selection, unsigned clock, uint8_t *pixels);
bool fdps_opening_scene_church_ranks(const fdps_opening_scene *scene, const fdps_active_snapshot *party,
                                     const uint8_t *members, const fdps_saved_unit *ranks, unsigned count,
                                     unsigned selection, unsigned clock, uint8_t *pixels);
bool fdps_opening_scene_church_growth(const fdps_opening_scene *scene, const fdps_saved_unit *before,
                                      const fdps_saved_unit *after, unsigned page, unsigned clock, uint8_t *pixels);
bool fdps_opening_scene_shop_equipment(const fdps_opening_scene *scene, const fdps_active_snapshot *party,
                                       const fdps_village_equipment *equipment, unsigned first,
                                       unsigned selection, unsigned clock, uint8_t *pixels);
enum { FDPS_SHOP_TEXT_ONLY = -2, FDPS_SHOP_WAIT = -1 };
bool fdps_opening_scene_shop_message(const fdps_opening_scene *scene, unsigned fragment,
                                     const fdps_text_values *values, unsigned y,
                                     int choice, unsigned clock, uint8_t *pixels);
void fdps_opening_scene_village_palette(uint8_t palette[VGA_PALETTE_SIZE], unsigned clock);
bool fdps_opening_scene_turn_number(const fdps_opening_scene *scene, const fdps_saf *saf,
                                   unsigned turn, unsigned slide, uint8_t *pixels);
/* 在最近一次战场合成上叠加中毒数字。 */
bool fdps_opening_scene_field_number(fdps_opening_scene *scene, int x, int y, unsigned value,
                                    unsigned first_digit, unsigned step, uint8_t *pixels);
bool fdps_opening_scene_experience(fdps_opening_scene *scene, int x, int y, unsigned amount,
                                   unsigned step, uint8_t *pixels);
bool fdps_opening_scene_prepare_level(fdps_opening_scene *scene, const fdps_saved_unit *before,
                                      const fdps_saved_unit *unit);
bool fdps_opening_scene_draw_level(fdps_opening_scene *scene, uint8_t icon, unsigned clock, uint8_t *pixels);
bool fdps_opening_scene_chapter(fdps_opening_scene *scene, const fdps_saf *saf, unsigned stage,
                                uint8_t pixels[VGA_W * VGA_H]);

#endif
