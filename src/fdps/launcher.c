/* 桌面启动、设置、活动存档和媒体播放。音源随所在窗口释放。
 * 活动读档在 0x241c0 调用 sub_1EB00 @0x1eb00，从 MISC.VFS 读取 PLYPHASE.SAF。
 * sub_1ECF0 @0x1ecf0 逐帧重铺背景，显示以 (24,24) 为起点的 320×200 区域。
 * sub_18D60 @0x18d60 用活动单位 +7 的图标号查询 FIGACT.VFS 的动作 SAF。 */
#include "common/fs/asset_io.h"
#include "common/fs/game_zip.h"
#include "cel.h"
#include "calendar.h"
#include "cd_audio.h"
#include "field_rng.h"
#include "fmvideo.h"
#include "icon_script.h"
#include "launcher.h"
#include "map.h"
#include "media.h"
#include "opening_scene.h"
#include "resume.h"
#include "saf_playback.h"
#include "save.h"
#include "session.h"
#include "text.h"
#include "vfs.h"
#include "wav.h"
#include "common/audio/cdda_vorbis.h"
#include "common/audio/output.h"
#include "common/clock/bios_clock.h"
#include "common/input/events.h"
#include "launcher/folder.h"
#include "launcher/setup_font.h"
#include "fdps/setup.h"
#include "fdps/input.h"
#include "platform/host.h"
#include <SDL3/SDL.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#include "static_ids.h"
#include "opening_data.h"
#include "common/static_flow.h"
#include "deployment_flows.inc"
#include "field_command_flows.inc"
#include "village_service_flows.inc"
#include "fdps_interface.inc"
#include "fdps_numbers.inc"

enum { WIDTH = 840, HEIGHT = 532, FIRST_ROW = 89, ROW_STEP = 102, ROW_HEIGHT = 94,
       CHOOSE_X = 658, BUTTON_WIDTH = 126, FOOT = 476,
       MENU_Y = 110, MENU_WIDTH = 278, MENU_STEP = 44 };
enum { MENU_INTRO, MENU_PATHS, MENU_EXIT, MENU_COUNT };
enum { TITLE_NEW_GAME, TITLE_LOAD, TITLE_CONTINUE, TITLE_EXIT, TITLE_ROWS };
enum { TITLE_X = 119, TITLE_Y = 72, TITLE_STEP = 17, GAME_TICK_MS = 40, TITLE_FADE_FRAMES = 10,
       TITLE_IDLE_MS = 1750 * GAME_TICK_MS };
enum { DESKTOP_SAF_FPS = 20 };
enum cd_control { CD_PREV, CD_NEXT, CD_PLAY, CD_PAUSE, CD_STOP, CD_EXIT, CD_CONTROL_COUNT };
enum { CD_WAV_Y = 310 };
typedef enum {
    DESKTOP_MENU, DESKTOP_TITLE, DESKTOP_CD_PREVIEW, DESKTOP_DISC_PROMPT, DESKTOP_SCENE, DESKTOP_ENDING,
    DESKTOP_OPENING, DESKTOP_VILLAGE
} desktop_page;
typedef enum {
    DESKTOP_CLOSED, DESKTOP_ERROR, DESKTOP_OPEN_PATHS, DESKTOP_PLAY_INTRO, DESKTOP_ATTRACT, DESKTOP_DEFEAT
} desktop_result;
typedef enum {
    DESKTOP_FIRST_ENTRY, DESKTOP_RETURN, DESKTOP_REQUEST_INTRO, DESKTOP_REPLAY_INTRO, DESKTOP_ATTRACT_INTRO
} desktop_entry;
typedef enum { FMV_WINDOW_CLOSED, FMV_WINDOW_ERROR, FMV_WINDOW_ADVANCE } fmv_window_result;
typedef enum { FDPS_PHASE_PLAYER, FDPS_PHASE_ENEMY } fdps_battle_phase;
/* sub_304E0 @0x304e0 将 PIT 分频设为 47,728。定时中断在亚毫秒处也能改变绘制取样。 */
enum { FIELD_TICK_NS = 40000603 };
typedef struct {
    Uint64 last_tick_ns, ticks, retrace_origin_ns, cd_observed_tick;
    unsigned cd_observed_count;
    bool paused;
} fdps_game_clock;
typedef struct {
    Uint64 tick;
    bool pending;
} fdps_frame_wait;
typedef struct {
    Uint64 tick;
    unsigned phase;
} fdps_menu_clock;

typedef struct {
    unsigned selected;
    bool fd2_intro;
    uint32_t random_state;
    fdps_game_clock clock;
    fdps_terrain_clock terrain_palette;
    fdps_menu_clock menu_palette;
} title_loop;

typedef struct {
    fd_vga_core view;
    fdps_cel board, choices;
    uint8_t *board_bytes, *choices_bytes;
    title_loop *loop;
    Uint64 deadline, fade_started;
    unsigned fade_step;
    bool saved, sized, fading, timed_out;
} original_title;

typedef enum {
    OPEN_BATTLE, CHAPTER_VICTORY, FINAL_VICTORY, BAD_ENDING, ENDING_PAUSE, EPILOGUE, FIELD_EVENT, FIELD_VICTORY_DIALOGUE,
    FIELD_FALL_EVENT, FIELD_VICTORY_STORY, FIELD_ITEM_DIALOGUE, FIELD_CHEST_DIALOGUE
} opening_flow;
enum { CAST_STAND, CAST_ACTION, CAST_BACK, CAST_CLIPS };
typedef struct {
    fdps_saf clips[CAST_CLIPS];
    uint8_t *bytes[CAST_CLIPS];
    fdps_saf_palette palette;
    unsigned slot, tick, frames[2], elapsed[2];
    enum { CAST_ENTER, CAST_IDLE, CAST_ACT, CAST_CAPTION, CAST_EXIT, CAST_NEXT } phase;
} original_cast;

/* sub_56837 @0x56837、sub_567BE @0x567be 依次写入和读取十槽按键环。 */
typedef struct {
    SDL_Scancode keys[10];
    unsigned read, write;
} field_key_queue;

typedef struct {
    fd_vga_core view;
    fdps_opening *script;
    fdps_opening_scene *scene;
    original_cast *cast;
    opening_flow flow;
    fdps_opening_step step;
    fdps_opening_page_entry dialogue;
    enum { OPENING_NEXT_PAGE, OPENING_FOCUS, OPENING_SLIDE_IN, OPENING_WAIT_PAGE,
           OPENING_FIRST_CHOICE, OPENING_WAIT_CHOICE, OPENING_CHEST_HOLD, OPENING_SLIDE_OUT } dialogue_step;
    enum { OPENING_OUTPUT_IDLE, OPENING_OUTPUT_WORLD, OPENING_OUTPUT_SCRIPT, OPENING_OUTPUT_TEXT } output;
    fdps_saf saf;
    fdps_saf_frame frame;
    uint8_t *clip;
    uint8_t chapter_palette[VGA_PALETTE_SIZE];
    uint8_t dialogue_background[VGA_W * VGA_H];
    unsigned frame_index, frame_tick, panel_frame, dialogue_frames_left;
    unsigned award_frame;
    fdps_opening_motion field_focus;
    bool award_level, award_ack;
    Uint64 award_audio_until;
    fdps_field_event_action field_event;
    Uint64 next_tick_ns, chapter_deadline_ms, copy_ns;
    fdps_frame_wait script_wait;
    field_key_queue choice_input;
    bool page_advance, dialogue_panel, terrain_hud, choice_refused;
} original_opening;

typedef enum {
    VILLAGE_REVIVAL, VILLAGE_MANUAL_SAVE, VILLAGE_MANUAL_LOAD, VILLAGE_ZOOM_IN, VILLAGE_READY, VILLAGE_PANEL_OPEN, VILLAGE_PANEL_CLOSE, VILLAGE_ZOOM_OUT,
    VILLAGE_INVENTORY_OPEN, VILLAGE_INVENTORY_CLOSE, VILLAGE_INSPECT_PAGE
} village_phase;

typedef enum { SLOT_READY, SLOT_REVEAL, SLOT_RETURN_TITLE, SLOT_START_CHAPTER, SLOT_LOAD_PARTY,
               SLOT_SERVICE_CANCEL, SLOT_SERVICE_LOADED } slot_transition;

typedef struct {
    unsigned frame, tick;
} duel_cursor;

/* sub_36460 @0x36460 保留揭幕后的像素，停转后在同一幅画面上展开提示框。 */
typedef struct {
    fdps_saf clip;
    uint8_t *bytes;
    fdps_saf_palette palette;
    uint8_t pixels[VGA_W * VGA_H];
    duel_cursor cursor;
    int weight, hold;
    unsigned repeats, ticks_left;
} tavern_wheel;

enum { CHURCH_STAND_BEFORE, CHURCH_STAND_AFTER, CHURCH_GLOW_CLIP, CHURCH_CLIP_COUNT };
enum { CHURCH_IDLE_BEFORE, CHURCH_GLOW_BEFORE, CHURCH_GLOW_AFTER, CHURCH_IDLE_AFTER };
typedef struct {
    fdps_saf clips[CHURCH_CLIP_COUNT];
    uint8_t *bytes[CHURCH_CLIP_COUNT];
    duel_cursor cursor[CHURCH_CLIP_COUNT];
    fdps_saf_audio audio;
    fdps_saf_palette palette;
    uint8_t dac[VGA_PALETTE_SIZE];
    unsigned part, tick;
} church_film;

typedef enum {
    SHOP_COMMAND, SHOP_BUY_LIST, SHOP_BUY_PARTY, SHOP_EQUIPMENT_PARTY, SHOP_PICK_MEMBER, SHOP_PICK_ITEM,
    SHOP_TRANSFER_TO, SHOP_TRADE_IN, SHOP_QUOTE, SHOP_NOTICE, SHOP_PAID,
    SHOP_CHURCH_RANKS, SHOP_CHURCH_QUOTE, SHOP_CHURCH_FILM, SHOP_CHURCH_GROWTH,
    SHOP_TALK, SHOP_QUESTION, SHOP_REPLY, SHOP_WHEEL, SHOP_SERVICE_MEMBER, SHOP_INSPECT_STATUS, SHOP_MEMBER_MESSAGE,
    SHOP_EQUIP_ITEM
} village_shop_phase;

typedef struct {
    fd_vga_core view;
    fdps_opening_scene *scene;
    fdps_active_snapshot party;
    fdps_village_frame frame;
    fdps_manual_slot saves[FDPS_SAVE_MANUAL_SLOTS];
    uint8_t *slot_background;
    uint8_t slot_tiles[256];
    Uint64 slot_started;
    unsigned slot_drawn;
    slot_transition slot_effect;
    uint16_t revival_costs[FDPS_SAVE_ROSTER_CAPACITY];
    unsigned save_selection;
    fdps_saved_unit ranks[FDPS_SAVE_ROSTER_CAPACITY], before_rank;
    uint8_t rank_members[FDPS_SAVE_ROSTER_CAPACITY];
    unsigned rank_count, rank_selected, rank_first, rank_page;
    church_film *promotion;
    tavern_wheel *wheel;
    uint8_t palette[VGA_PALETTE_SIZE];
    Uint64 next_frame;
    village_phase phase;
    unsigned member, shop_option, panel;
    fdps_village_stock stock;
    fdps_village_equipment equipment[FDPS_SAVE_ROSTER_CAPACITY];
    village_shop_phase trade, after_inventory;
    const fd2_static_flow *service;
    const fd2_static_flow_node *service_node;
    unsigned secret_keys, offer, first_offer, recipient, first_recipient, item_slot, sender;
    unsigned equipment_recipient, first_equipment_recipient, inventory_step;
    fdps_inspect_portrait portrait;
    uint8_t inspect_previous[FDPS_INSPECT_PANE_WIDTH * FDPS_INSPECT_PANE_HEIGHT];
    uint8_t spell_ids[FDPS_SAVE_SPELL_COUNT];
    unsigned spell_count, spell_first;
    unsigned notice, quoted_item, old_item, exchange_fragment, choice_clock;
    int price;
    fdps_village_trade_result quote_result;
    Uint64 message_until;
    bool refused, drawn_refusal, trade_in, returning;
    bool shop, departing;
} original_village;

typedef enum {
    FIELD_MARCH_ACTIONS, FIELD_ROUND_REFRESH, FIELD_ALLY_STATUS, FIELD_ALLY_ACTIONS, FIELD_ENEMY_BANNER, FIELD_ENEMY_STATUS,
    FIELD_ENEMY_PRIORITY, FIELD_ENEMY_ACTIONS, FIELD_PLAYER_BANNER, FIELD_PLAYER_STATUS, FIELD_PLAYER_MP_RECOVERY, FIELD_PLAYER_FOCUS,
    FIELD_RESUME_BANNER, FIELD_PLAYER_ARRIVAL
} field_round_step;

enum { FIELD_POISON_SAF, FIELD_ENEMY_SAF, FIELD_PLAYER_SAF, FIELD_RECOVERY_SAF, FIELD_TURN_SAF, FIELD_ROUND_CLIPS };
enum { FIELD_BANNER_FADE = 5, FIELD_NUMBER_IN = 13, FIELD_NUMBER_OUT = 11, FIELD_ROUND_NUMBER_TICKS = 22,
       FIELD_BANNER_LOOP_US = 10, FIELD_BANNER_PREPARE_US = 42200, FIELD_ROUND_NO_REST_US = 39445 };

enum { SHORT_BAR_DELAY_MS = 8 };
typedef struct {
    fdps_saf clip;
    uint8_t *bytes;
    uint8_t bars[3][FDPS_SHORT_BAR_WIDTH * FDPS_SHORT_BAR_HEIGHT];
    uint8_t base_dac[VGA_PALETTE_SIZE];
    fdps_saved_cell cells[2];
    int x[2], y[2];
    unsigned hp[2], maximum[2], colors[2], frame, width, final_width;
    fdps_field_attack_step step;
    fdps_frame_wait wait;
    enum { SHORT_ATTACK_REFRESH, SHORT_ATTACK_INTRO, SHORT_ATTACK_SAF, SHORT_ATTACK_STATUS,
           SHORT_ATTACK_CRITICAL, SHORT_ATTACK_HP } phase;
    bool counter, published;
} field_short_attack;

typedef struct {
    field_round_step step;
    fdps_saf clips[FIELD_ROUND_CLIPS];
    uint8_t *bytes[FIELD_ROUND_CLIPS];
    uint8_t background[VGA_W * VGA_H];
    unsigned actor, outcome_checked, amount, cue_tick, next_event, event_focus_tick, mp_recovery_next;
    fdps_opening_motion event_focus;
    fdps_field_story item_ray_intro;
    fdps_opening_ray item_ray;
    unsigned item_ray_frame;
    bool item_ray_flash;
    fdps_field_event_action event;
    fdps_saved_cell march_goal;
    bool from_march;
    Uint64 banner_draw_ns, world_draw_ns, attack_ready_ns, item_ray_next_ns;
    fdps_frame_wait banner_wait, mp_recovery_wait, revival_wait;
    field_short_attack short_attack;
    int focus_x, focus_y, focus_dx, focus_dy, focus_step, focus_steps;
    enum { FIELD_AI_IDLE, FIELD_AI_PLANNING, FIELD_AI_ARRIVAL, FIELD_AI_ATTACK_FOCUS, FIELD_AI_ATTACK_READY, FIELD_AI_ITEM_FOCUS, FIELD_AI_ITEM_RAY,
           FIELD_AI_WITHDRAW, FIELD_AI_REVIVAL, FIELD_AI_SPELL_FOCUS, FIELD_AI_SPELL_READY, FIELD_AI_SPELL_PLAY } action;
    enum { FIELD_WORLD_IDLE, FIELD_WORLD_PUBLISH, FIELD_WORLD_AI_ACTION } world_publish;
    bool cue, banner_published, measured_banner, focusing_poison, focusing_mp_recovery, failed;
    fdps_demo demo;
} field_round;

enum { FIELD_FALL_SPIN_TICKS = 13, FIELD_GAMEOVER_FRAMES = 32, FIELD_GAMEOVER_FADE_TICKS = 16,
       FIELD_MESSAGE_SLIDE_FRAMES = FDPS_MESSAGE_SLIDE_STEPS, FIELD_RETRACE_MS = 14, FIELD_MESSAGE_WAIT_TICKS = 100,
       /* 第 22 关的 WGC 序列中，六级收图连同最后的地图刷新约需 160 至 190 毫秒。 */
       FIELD_OVERVIEW_STEP_MS = 22,
       FIELD_DIALOGUE_COMPOSE_US = 22100, FIELD_DIALOGUE_BLANK_COMPOSE_US = 4660,
       FIELD_DIALOGUE_CLOSE_PREPARE_US = 6280 };
typedef struct {
    fdps_saf clip;
    uint8_t *bytes;
    unsigned slots[FDPS_SAVE_ACTOR_CAPACITY];
    size_t count;
    unsigned tick;
    fdps_frame_wait wait;
    Uint64 draw_ns;
    fdps_field_mode resume_mode;
    bool published;
} field_fall;

typedef struct {
    fdps_saf clip;
    uint8_t *bytes;
    uint8_t background[VGA_W * VGA_H];
    enum { FIELD_LOSS_OPEN, FIELD_LOSS_TEXT, FIELD_LOSS_DIALOGUE, FIELD_LOSS_PAGE_BREAK, FIELD_LOSS_CLOSE, FIELD_LOSS_RESTORE,
           FIELD_LOSS_ANIMATE, FIELD_LOSS_FADE, FIELD_LOSS_WAIT } step;
    unsigned frame;
    fdps_frame_wait dialogue_wait;
    Uint64 dialogue_draw_ns;
    bool page_advance, published, portrait_drawn;
} field_defeat;

enum { FIELD_INVENTORY_STEPS = 9, FIELD_INVENTORY_CLOSE = 5, FIELD_CURE_FLASH = 8,
       FIELD_CURE_RESULT = 22, FIELD_HEAL_MP_DIGIT = 13, FIELD_HEAL_HP_DIGIT = 39 };
typedef struct {
    fdps_field_cure action;
    fdps_saf clip;
    uint8_t *bytes;
    char source[32];
    unsigned tick, amounts[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_field_effect_step quake;
    fdps_frame_wait wait;
    bool holding, published;
} field_cure;

typedef struct {
    fdps_saf clip;
    uint8_t *bytes;
    fdps_saf_frame current;
    char source[32];
    unsigned frame, elapsed;
    uint8_t background[];
} field_spell_film;

typedef struct {
    fdps_field_spell_choice choice;
    fdps_map_spell_result result[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_saf clip;
    uint8_t *bytes;
    enum { MAP_SPELL_FLASH, MAP_SPELL_INTRO, MAP_SPELL_FILM, MAP_SPELL_OVERLAY, MAP_SPELL_FADE,
           MAP_SPELL_SAF, MAP_SPELL_STATUS, MAP_SPELL_POPUP, MAP_SPELL_HOLD } step;
    fdps_field_effect_step intro;
    field_spell_film *film;
    unsigned tick;
    Uint64 draw_ns;
    char source[32];
    fdps_frame_wait wait;
    bool published;
} field_map_spell;

enum { FIELD_EXPERIENCE_TICKS = 15, FIELD_LEVEL_TICKS = 250,
       FIELD_ITEM_REWARD_TICKS = 30, FIELD_FUNDS_REWARD_TICKS = 50 };
typedef struct {
    enum { FIELD_REWARD_QUEUED, FIELD_REWARD_LOOT_OPEN, FIELD_REWARD_LOOT_TEXT,
           FIELD_REWARD_LOOT_WAIT, FIELD_REWARD_LOOT_CLOSE,
           FIELD_REWARD_LOOT_DELAY, FIELD_REWARD_LOOT_SELECT, FIELD_REWARD_EXPERIENCE, FIELD_REWARD_LEVEL,
           FIELD_REWARD_AI_VICTORY, FIELD_REWARD_VICTORY, FIELD_REWARD_VICTORY_PRESENTED } phase;
    enum { FIELD_LOOT_RECEIPT, FIELD_LOOT_REPLACE, FIELD_LOOT_DISCARDED } loot_message;
    fdps_field_loot loot[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_field_story fallen_story;
    bool fallen_refused, result_dialogue_shown;
    size_t loot_next, loot_count;
    uint8_t background[VGA_W * VGA_H];
    unsigned actor, loot_actor, tick, clock;
    uint8_t amount, balance, damage_item;
    bool acknowledged, loot_full, loot_refused, published, experience_first;
    fdps_frame_wait wait;
    Uint64 draw_ns, audio_until;
} field_reward;

/* sub_14AB0 @0x14c1a / @0x14d94 调用 Watcom __delay @0x43cb0。
 * 原版两次测得答复写完后至收框开始的间隔约为 295.8 ms。 */
enum { FIELD_MARCH_REPLY_US = 295805 };
static void push_field_key(field_key_queue *queue, SDL_Scancode key) {
    queue->keys[queue->write] = key;
    queue->write = (queue->write + 1u) % SDL_arraysize(queue->keys);
}

static SDL_Scancode take_field_key(field_key_queue *queue) {
    if (queue->read == queue->write) return SDL_SCANCODE_UNKNOWN;
    const SDL_Scancode key = queue->keys[queue->read];
    queue->read = (queue->read + 1u) % SDL_arraysize(queue->keys);
    return key;
}

typedef struct {
    enum { FIELD_CONFIRM_OPEN, FIELD_CONFIRM_QUESTION, FIELD_CONFIRM_WAIT,
           FIELD_CONFIRM_REPLY, FIELD_CONFIRM_CLOSE } step;
    const fd2_static_flow *flow;
    const fd2_static_flow_node *node;
    unsigned frame;
    fdps_frame_wait wait;
    Uint64 next_draw_ns;
    field_key_queue input;
    bool refused, published, message;
    uint8_t background[VGA_W * VGA_H];
} field_confirmation;

typedef struct {
    const fd2_static_flow *flow;
    const fd2_static_flow_node *node;
    fdps_inspect_portrait portrait;
    uint8_t previous[FDPS_INSPECT_PANE_WIDTH * FDPS_INSPECT_PANE_HEIGHT];
} field_inspection;

typedef struct {
    const fd2_static_flow *flow;
    const fd2_static_flow_node *node;
    fdps_field_chest reward;
    unsigned actor, discarded;
    bool moved;
} field_chest;

typedef struct {
    fd_vga_core view;
    fdps_opening_scene *scene;
    field_round *round;
    field_fall *fall;
    field_defeat *defeat;
    field_cure *cure;
    field_map_spell *map_spell;
    field_confirmation *confirmation;
    field_inspection *inspection;
    field_reward reward;
    field_chest chest;
    fdps_field_view frame;
    fdps_opening_motion target_focus;
    Uint64 next_frame, cursor_draw_ns, next_motion, menu_copy_ns, rest_draw_ns;
    Uint64 menu_entry_ns;
    fdps_frame_wait world_wait;
    fdps_frame_wait information_wait;
    bool information_published, information_ready, information_dismissed;
    fdps_game_clock clock;
    int animation_speed;
    SDL_Scancode cursor_key, overview_key, walk_key;
    bool cursor_key_sampled;
    unsigned overview_zoom, overview_pulse;
    enum { OVERVIEW_OPENING, OVERVIEW_WAITING, OVERVIEW_CLOSING } overview_phase;
    field_key_queue menu_input;
    size_t path_index;
    unsigned next_actor, menu_step, landing_actor;
    fdps_field_event walk_event;
    const fdps_saved_unit *panel_actor;
    fdps_item_parameters inventory[FDPS_SAVED_ITEM_SLOTS];
    unsigned item_slot;
    fdps_spell_parameters spells[FDPS_SAVE_SPELL_COUNT];
    uint8_t spell_ids[FDPS_SAVE_SPELL_COUNT];
    unsigned spell_slot, spell_first, spell_count;
    enum { FIELD_REST_NONE, FIELD_REST_DRAW, FIELD_REST_HOLD } rest;
    enum { FIELD_TARGET_SELECT, FIELD_TARGET_CONFIRM_DRAW, FIELD_TARGET_CONFIRM_WAIT } target_confirm;
    enum { FIELD_MENU_OPENING, FIELD_MENU_WAITING, FIELD_MENU_ACCEPT, FIELD_MENU_CLOSING, FIELD_MENU_RESTORE,
           FIELD_MENU_RESTORED, FIELD_MENU_INSPECT_PAGE } menu_motion;
    bool walk_queued, menu_confirmed, menu_frame_pending, check_round_after_unit;
} original_field;

typedef struct {
    enum { DISC_PROMPT_BACKGROUND, DISC_PROMPT_BANNER, DISC_PROMPT_RESTORE, DISC_PROMPT_OPEN,
           DISC_PROMPT_WAIT, DISC_PROMPT_ACK, DISC_PROMPT_DELAY, DISC_PROMPT_CLOSE } step;
    fdps_resume_overlay close_overlay;
    bool quitting, resuming;
    unsigned quit_track;
    char *directory;
    Uint64 slide_draw_ns;
    unsigned frame;
    uint8_t background[VGA_W * VGA_H];
} field_disc_prompt;

/* sub_30CC0 @0x30cc0 检盘、sub_205B0 @0x205b0 备空框、@0x30dd1 至 @0x2084f 的原版实测。 */
enum { DISC_CHECK_US = 4190, DISC_RETRY_US = 3920, DISC_OPEN_SETUP_US = 4490, DISC_ACK_DELAY_US = 19719600 };

enum { DUEL_ENTRY_TICKS = 9, DUEL_SETTLE_TICKS = 12, DUEL_BAR_WIDTH = 145, DUEL_BAR_HEIGHT = 9,
       DUEL_CRITICAL_FLASH_MS = 50, DUEL_FIELD_RETURN_US = 8080 };
enum { SPELL_MAGIC, SPELL_BEGIN, SPELL_HIT, SPELL_END, SPELL_BACKDROP, SPELL_CLIP_COUNT, SPELL_TARGET_SLIDE_TICKS = 16 };
typedef struct {
    fdps_saved_unit actor;
    fdps_saf stand;
    uint8_t *bytes;
    duel_cursor idle;
    unsigned slot;
} duel_spell_target;

typedef struct {
    enum { SPELL_DUEL_ENTRY, SPELL_DUEL_MAGIC, SPELL_DUEL_BEGIN, SPELL_DUEL_HIT, SPELL_DUEL_SWITCH,
           SPELL_DUEL_TAIL, SPELL_DUEL_END } step;
    fdps_saf_audio audio[SPELL_CLIP_COUNT];
    duel_cursor caster, magic, effect, backdrop;
    unsigned id, count, current, slide, magic_entry, hit_restart, impacts, covered_impacts;
    unsigned starting_hp, target_hp, motion, tint_phase;
    uint8_t tint_base;
    bool rolled, tinted;
    duel_spell_target targets[];
} original_spell_duel;

typedef struct {
    uint8_t *stand_bytes[2], *back_bytes[2];
    fdps_saf stands[2], back[2];
    fdps_saf_audio audio[2];
    original_spell_duel *spell;
    fdps_attack_hit hit;
    fdps_saved_unit actors[2];
    uint8_t bars[8][DUEL_BAR_WIDTH * DUEL_BAR_HEIGHT];
    Uint64 next_tick;
    unsigned entry, side, strike, frame, ticks, settle, motion;
    unsigned stand_tick[2], impacts[2], covered_impacts, starting_hp, first_background;
    enum { DUEL_FLASH_IDLE, DUEL_FLASH_PENDING, DUEL_FLASH_VISIBLE, DUEL_FLASH_RESTORED } flash;
    bool started, finished, viewport_cleared, await_retrace;
    Uint64 copy_ns, draw_ns;
    fdps_frame_wait entry_wait, strike_wait;
} original_duel;

typedef struct {
    uint8_t *bytes[SPELL_CLIP_COUNT];
    fdps_saf clips[SPELL_CLIP_COUNT];
    size_t clip_count;
    original_duel *duel;
    fdps_saf_palette palette;
    SDL_Texture *texture;
    uint8_t background[VGA_W * VGA_H], pixels[VGA_W * VGA_H];
    uint8_t colors[256][4];
} scene_phase;

typedef struct {
    fd_vga_core view;
    fdps_fmv playback;
    SDL_Texture *texture;
    uint8_t *video, *wave;
} scene_ending;

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *font;
    fd2_glsl *shader;
    fdps_input input;
    const fdps_settings *settings;
    fdps_paths paths;
    fdps_disc disc;
    fdps_media_status media;
    fdps_media_program original_program;
    fdps_terrain_clock terrain_palette;
    fdps_menu_clock menu_palette;
    bool original_program_known;
    fd2_folder_request *picker;
    fdps_cd_audio cd;
    fdps_session session;
    /* sub_36460 @0x36460 使用的村落事件标记，手工槽在名册末尾另存此 DWORD。 */
    uint8_t village_event_flag_le[4];
    original_title *title;
    original_opening *opening;
    original_village *village;
    original_field field;
    field_disc_prompt *disc_prompt;
    scene_phase *phase;
    scene_ending *ending;
    unsigned track, scene_track;
    int selected, menu_disc;
    desktop_page page;
    desktop_result result;
    fdps_battle_phase music_phase;
    SDL_Scancode finish_key;
    bool traditional, done, custom_gameplay;
    const char *message[2];
} setup;

static bool commit_original_duel(setup *ui, fdps_attack_animation *result);
static bool finish_duel_presentation(setup *ui, const fdps_attack_animation *result, Uint64 now, Uint64 started);
static bool original_field_key(setup *ui, SDL_Scancode key);
static void advance_game_clock(setup *ui, Uint64 now_ns);
static void field_round_error(setup *ui);
static bool begin_field_fall(setup *ui, Uint64 started);
static bool check_field_outcome(setup *ui);
static bool start_field_event(setup *ui, fdps_opening_view view, fdps_field_event_action action, opening_flow flow);
static bool begin_field_reward(setup *ui, Uint64 now, Uint64 started);
static void play_field_sfx(setup *ui, const char *cue, const char *action);
static bool start_field_cure(setup *ui);
static bool advance_field_quake(setup *ui);
static bool start_field_damage_popup(setup *ui, Uint64 now);
static bool finish_player_field_item(setup *ui, const fdps_saved_unit *mover);
static bool start_original_spell(setup *ui, const fdps_field_spell_choice *spell);
static bool play_field_saf_sample(setup *ui, const fdps_saf *saf, unsigned frame, const char *name);
static bool start_field_inventory(setup *ui, const fdps_saved_unit *actor, unsigned slot);
static bool advance_field_inventory(setup *ui, Uint64 now);
static bool advance_field_walk(setup *ui, Uint64 now);
static bool start_field_victory(setup *ui);
static bool start_script(setup *ui, fdps_opening *script, opening_flow flow);
static void sync_field_camera(setup *ui);
static void place_field_camera(setup *ui, fdps_saved_cell cell);
static const fdps_saved_unit *route_mover(const fdps_session *session);
static void queue_field_arrival(setup *ui, const fdps_saved_unit *mover);

static const SDL_Color canvas = {24, 31, 37, 255}, panel = {35, 44, 51, 255},
    highlight = {49, 66, 70, 255}, ink = {236, 231, 211, 255}, muted = {174, 187, 180, 255},
    gold = {238, 195, 118, 255}, mint = {128, 199, 169, 255}, alert = {246, 169, 128, 255},
    rule = {74, 88, 92, 255}, footer = {30, 38, 44, 255};
static const int foot_x[] = {28, 554, 686};
static const char preview_wav[] = "BEEP.WAV";

static const char *tr(const setup *ui, const char *simplified, const char *traditional) {
    return ui->traditional ? traditional : simplified;
}

static void message(setup *ui, const char *simplified, const char *traditional) {
    ui->message[0] = simplified;
    ui->message[1] = traditional;
}

static void update_title(setup *ui) {
    const char *title;
    if (ui->page == DESKTOP_SCENE) title = tr(ui, "FDPS-SDL 战场", "FDPS-SDL 戰場");
    else if (ui->page == DESKTOP_ENDING) title = tr(ui, "FDPS-SDL 播放过场", "FDPS-SDL 播放過場");
    else if (ui->page == DESKTOP_CD_PREVIEW) title = tr(ui, "FDPS-SDL CD 音轨", "FDPS-SDL CD 音軌");
    else title = "FDPS-SDL";
    if (ui->custom_gameplay) {
        char full[160];
        SDL_snprintf(full, sizeof(full), "%s %s", title,
                     tr(ui, "[自定义节奏与规则]", "[自訂節奏與規則]"));
        SDL_SetWindowTitle(ui->window, full);
    } else SDL_SetWindowTitle(ui->window, title);
}

static void fill(setup *ui, int x, int y, int w, int h, SDL_Color color) {
    SDL_FRect rect = {(float)x, (float)y, (float)w, (float)h};
    SDL_SetRenderDrawColor(ui->renderer, color.r, color.g, color.b, color.a);
    SDL_RenderFillRect(ui->renderer, &rect);
}

static void text(setup *ui, int x, int y, int width, SDL_Color color, const char *value) {
    fd_setup_text(ui->renderer, ui->font, x, y, width, 1, color, value);
}

static void path_text(setup *ui, int x, int y, int width, const char *path) {
    const char *start = path + SDL_strlen(path);
    int used = 0;
    while (start > path && used <= width) {
        Uint32 code = SDL_StepBackUTF8(path, &start);
        used += fd_setup_glyph_width(code);
    }
    if (used > width) {
        const int ellipsis = 24;
        while (*start && used > width - ellipsis)
            used -= fd_setup_glyph_width(SDL_StepUTF8(&start, NULL));
        text(ui, x, y, ellipsis, muted, "...");
        x += ellipsis;
        width -= ellipsis;
    }
    text(ui, x, y, width, muted, start);
}

static void button(setup *ui, int x, int y, int width, const char *label, SDL_Color background, SDL_Color foreground) {
    fill(ui, x, y, width, 28, background);
    text(ui, x + 9, y + 6, width - 18, foreground, label);
}


static const char *pack_label(const setup *ui, fdps_disc_result status) {
    switch (status) {
    case FDPS_DISC_OK: return tr(ui, "PACK.VFS 已验证", "PACK.VFS 已驗證");
    case FDPS_DISC_WRONG_DISC: return tr(ui, "PACK.VFS 盘号不符", "PACK.VFS 光碟編號不符");
    case FDPS_DISC_BAD_PACK: return tr(ui, "PACK.VFS 无效", "PACK.VFS 無效");
    default: return tr(ui, "PACK.VFS 无法读取", "PACK.VFS 無法讀取");
    }
}

static void draw_cd(setup *ui, int disc, int y) {
    const fdps_disc_status *status = &ui->media.cd[disc - 1];
    text(ui, 172, y + 12, 470, status->pack == FDPS_DISC_OK ? mint : alert, pack_label(ui, status->pack));
    char count[120];
    unsigned audio_total = fdps_disc_last_track(disc) - 1;
    SDL_snprintf(count, sizeof(count), "%s %u/%u", tr(ui, "音轨", "音軌"), status->audio_tracks, audio_total);
    text(ui, 42, y + 58, 128, status->audio_tracks == audio_total ? mint : alert, count);
    if (status->pack == FDPS_DISC_OK) {
        SDL_snprintf(count, sizeof(count), "%s %u/%u", tr(ui, "过场", "過場"), status->cutscene_files,
                     (unsigned)FDPS_CUTSCENE_FILE_COUNT);
        text(ui, 178, y + 58, 128, muted, count);
    }
    if (status->audio_tracks < audio_total)
        text(ui, 300, y + 58, 330, muted, tr(ui, "缺失的音轨将静音播放", "缺少的音軌將靜音播放"));
}

static bool intro_available(const setup *ui) {
    return ui->media.hdd_files == FDPS_HDD_ASSET_COUNT && ui->media.cd[ui->menu_disc - 1].opening_pair_present;
}

static SDL_RendererLogicalPresentation scale_mode(const fdps_settings *settings) {
    return fd_display_scale_mode(settings->scale_mode);
}

static int logical_height(const fdps_settings *settings) {
    return fd_display_logical_height(settings->aspect_4_3);
}

static SDL_ScaleMode pixel_filter(const fdps_settings *settings) {
    return fd_display_pixel_filter(settings->filter);
}

static bool init_game_view(setup *ui, fd_vga_core *view) {
    return fd_vga_core_init(view, ui->renderer, ui->shader, pixel_filter(ui->settings)) == 0;
}

static bool menu_enabled(const setup *ui, int action) {
    return action != MENU_INTRO || intro_available(ui);
}

static int menu_row(int action) {
    return MENU_Y + action * MENU_STEP;
}

static void enter_original_title(setup *ui) {
    fdps_save_info save;
    SDL_zero(ui->village_event_flag_le);
    /* sub_2A2B0 @0x2a2b0 同时启用两项读取，条件为校验通过且活动关卡不是空标记。 */
    ui->title->saved = fdps_save_inspect(fdps_save_path(&ui->paths), &save) == FDPS_SAVE_OK &&
                       save.active.state != FDPS_SAVE_EMPTY;
    ui->title->deadline = SDL_GetTicks() + TITLE_IDLE_MS;
    ui->title->fading = false;
    ui->title->timed_out = false;
    ui->title->fade_step = 0;
    ui->page = DESKTOP_TITLE;
    SDL_SetWindowTitle(ui->window, "FDPS-SDL");
}

static bool draw_original_title(original_title *title) {
    fd_vga_core *view = &title->view;
    fd_vga_core_clear(view, 0);
    const bool blank = title->fade_step == TITLE_FADE_FRAMES;
    if (!blank) {
        if (fdps_cel_decode(&title->board, 0, view->framebuffer, VGA_STRIDE, sizeof(view->framebuffer)) != 0)
            return SDL_SetError("Cannot decode STBOARD.CEL");
        /* sub_2A2B0 @0x2a2b0 从每组选取普通、选中或禁用的 CEL 帧。 */
        for (unsigned row = 0; row < TITLE_ROWS; ++row) {
            unsigned variant = row == title->loop->selected ? 1 :
                               (!title->saved && (row == TITLE_LOAD || row == TITLE_CONTINUE) ? 2 : 0);
            size_t offset = (TITLE_Y + row * TITLE_STEP) * VGA_STRIDE + TITLE_X;
            if (fdps_cel_decode(&title->choices, row * 3 + variant, view->framebuffer + offset,
                               VGA_STRIDE, sizeof(view->framebuffer) - offset) != 0)
                return SDL_SetError("Cannot decode STSEL.CEL");
        }
    }
    const int32_t shade = blank ? 63 : (int32_t)(6 * title->fade_step);
    if (fd_vga_core_palette_subtract(view, 0, 255, shade) != 0) return false;
    fd_vga_core_upload(view);
    return fd_vga_core_output_error(view) == 0;
}

static bool draw_menu(setup *ui) {
    fill(ui, 0, 0, WIDTH, HEIGHT, canvas);
    fd_setup_text(ui->renderer, ui->font, 28, 29, 280, 2, ink, "FDPS-SDL");
    fill(ui, 28, 82, WIDTH - 56, 1, rule);
    const char *const actions[] = {tr(ui, "播放过场", "播放過場"),
        tr(ui, "路径设置", "路徑設定"),
        tr(ui, "退出", "離開")};
    for (int i = 0; i < MENU_COUNT; ++i) {
        bool selected = i == ui->selected;
        bool enabled = menu_enabled(ui, i);
        int y = menu_row(i);
        button(ui, 28, y, MENU_WIDTH, actions[i], selected ? highlight : panel, enabled ? ink : muted);
        if (selected) fill(ui, 28, y, 3, 28, gold);
    }
    fill(ui, 334, MENU_Y, WIDTH - 362, 164, panel);
    text(ui, 350, 126, 110, ink, tr(ui, "安装目录", "安裝目錄"));
    char count[64];
    SDL_snprintf(count, sizeof(count), "%u/%u %s", ui->media.hdd_files, (unsigned)FDPS_HDD_ASSET_COUNT,
                 tr(ui, "必需文件", "必要檔案"));
    text(ui, 478, 126, 316, ui->media.hdd_files == FDPS_HDD_ASSET_COUNT ? mint : alert, count);
    path_text(ui, 350, 153, 446, ui->disc.roots[0]);
    fill(ui, 350, 181, 446, 1, rule);
    const fdps_disc_status *disc = &ui->media.cd[ui->menu_disc - 1];
    fdps_disc_result pack = disc->pack;
    text(ui, 350, 198, 110, ink, ui->menu_disc == 1 ? "CD1" : "CD2");
    text(ui, 478, 198, 316, pack == FDPS_DISC_OK ? mint : alert, pack_label(ui, pack));
    const char *notice = ui->message[ui->traditional];
    if (notice) text(ui, 350, 230, 446, alert, notice);
    else if (ui->cd.audio && !fd2_audio_has_device(ui->cd.audio))
        text(ui, 350, 230, 446, alert, tr(ui, "音频设备不可用", "音訊裝置無法使用"));
    else if (fd2_audio_music_status(ui->cd.audio) == FD2_AUDIO_MUSIC_PLAYING) {
        SDL_snprintf(count, sizeof(count), "CD%d 02 播放中", ui->menu_disc);
        text(ui, 350, 230, 446, mint, count);
    }
    if (pack == FDPS_DISC_OK && !disc->opening_pair_present)
        text(ui, 350, 252, 446, alert, tr(ui, "缺少 FD1.VID 或 FD1.AUD", "缺少 FD1.VID 或 FD1.AUD"));
    return SDL_RenderPresent(ui->renderer);
}

static SDL_Texture *create_scene_texture(const setup *ui, SDL_TextureAccess access, int width, int height) {
    SDL_Texture *texture = SDL_CreateTexture(ui->renderer, SDL_PIXELFORMAT_RGBA32, access, width, height);
    if (!texture) return NULL;
    if (!SDL_SetTextureScaleMode(texture, pixel_filter(ui->settings)) ||
        !SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND)) {
        SDL_DestroyTexture(texture);
        return NULL;
    }
    return texture;
}

static bool upload_indexed_texture(SDL_Texture *texture, const uint8_t *indices, uint8_t colors[][4],
                                   int width, int height) {
    void *pixels;
    int pitch;
    if (!SDL_LockTexture(texture, NULL, &pixels, &pitch)) return false;
    if (!pixels || pitch < 4 * width) {
        SDL_UnlockTexture(texture);
        return SDL_SetError("Indexed texture has an invalid pitch");
    }
    for (int y = 0; y < height; ++y) {
        uint8_t *destination = (uint8_t *)pixels + (size_t)y * pitch;
        for (int x = 0; x < width; ++x)
            SDL_memcpy(destination + 4 * x, colors[indices[y * width + x]], 4);
    }
    SDL_UnlockTexture(texture);
    return true;
}

static bool draw_cd_preview(setup *ui) {
    fill(ui, 0, 0, WIDTH, HEIGHT, canvas);
    fd_setup_text(ui->renderer, ui->font, 27, 20, 194, 2, ink, tr(ui, "CD 音轨", "CD 音軌"));
    text(ui, 193, 28, 212, muted, "FDPS-SDL");
    button(ui, 686, 22, BUTTON_WIDTH, tr(ui, "繁體中文", "简体中文"), panel, ink);
    fill(ui, 28, 78, WIDTH - 56, 1, rule);
    for (int disc = 1; disc <= 2; ++disc) {
        int y = FIRST_ROW + (disc - 1) * ROW_STEP;
        bool current = disc == ui->disc.active;
        fill(ui, 28, y, WIDTH - 56, ROW_HEIGHT, current ? highlight : panel);
        text(ui, 42, y + 12, 114, ink, disc == 1 ? "CD1" : "CD2");
        path_text(ui, 42, y + 35, CHOOSE_X - 54, ui->disc.roots[disc]);
        draw_cd(ui, disc, y);
        if (current) text(ui, CHOOSE_X + 9, y + 15, BUTTON_WIDTH - 18, mint, tr(ui, "当前光盘", "目前光碟"));
        else button(ui, CHOOSE_X, y + 9, BUTTON_WIDTH, tr(ui, "挂载光盘", "掛載光碟"), canvas, ink);
    }
    fd2_audio_music_state state = fd2_audio_music_status(ui->cd.audio);
    char track[96];
    SDL_snprintf(track, sizeof(track), "%s  %02u", tr(ui, "所选音轨", "所選音軌"), ui->track);
    const char *state_label = state == FD2_AUDIO_MUSIC_PLAYING ? tr(ui, "播放中", "播放中") :
        state == FD2_AUDIO_MUSIC_PAUSED ? tr(ui, "已暂停", "已暫停") : tr(ui, "已停止", "已停止");
    fill(ui, 28, 302, WIDTH - 56, ROW_HEIGHT, panel);
    text(ui, 42, 319, 270, ink, track);
    text(ui, 172, 319, 250, mint, state_label);
    text(ui, 440, 319, 100, muted, preview_wav);
    button(ui, foot_x[1], CD_WAV_Y, BUTTON_WIDTH, tr(ui, "F3 安装音效", "F3 安裝音效"), canvas, ink);
    button(ui, foot_x[2], CD_WAV_Y, BUTTON_WIDTH, tr(ui, "F4 光盘音效", "F4 光碟音效"), canvas, ink);
    const char *notice = ui->message[ui->traditional];
    if (!notice && !fd2_audio_has_device(ui->cd.audio)) notice = tr(ui, "音频设备不可用", "音訊裝置無法使用");
    if (notice) text(ui, 42, 352, 736, alert, notice);
    fill(ui, 0, 425, WIDTH, HEIGHT - 425, footer);
    text(ui, 28, 436, 784, muted, tr(ui, "PgUp/PgDn 换盘   左右选择   Enter 播放   Space 暂停或继续",
                                       "PgUp/PgDn 換碟   左右選擇   Enter 播放   Space 暫停或繼續"));
    fill(ui, 28, 461, WIDTH - 56, 1, rule);
    const char *const actions[] = {tr(ui, "上一轨", "上一軌"), tr(ui, "下一轨", "下一軌"),
        tr(ui, "播放", "播放"), state == FD2_AUDIO_MUSIC_PAUSED ? tr(ui, "继续", "繼續") : tr(ui, "暂停", "暫停"),
        tr(ui, "停止", "停止"), tr(ui, "退出", "離開")};
    for (int i = 0; i < CD_CONTROL_COUNT; ++i)
        button(ui, 28 + i * 132, FOOT, BUTTON_WIDTH, actions[i], i == CD_PLAY ? mint : panel,
               i == CD_PLAY ? canvas : ink);
    return SDL_RenderPresent(ui->renderer);
}

static bool draw_ending(setup *ui) {
    scene_ending *ending = ui->ending;
    const fd_vga_core *view = &ending->view;
#ifdef FD2_DESKTOP_GLSL
    if (ui->shader)
        return fd_vga_glsl_upload(ui->shader, view->framebuffer, view->dac, 3);
#endif
    if (!ending->texture) {
        ending->texture = create_scene_texture(ui, SDL_TEXTUREACCESS_STREAMING, VGA_W, VGA_H);
        if (!ending->texture) return false;
    }
    uint8_t colors[256][4];
    for (size_t i = 0; i < SDL_arraysize(colors); ++i) {
        SDL_memcpy(colors[i], view->dac + 3 * i, 3);
        colors[i][3] = 255;
    }
    if (!upload_indexed_texture(ending->texture, view->framebuffer, colors, VGA_W, VGA_H)) return false;
    return SDL_RenderTexture(ui->renderer, ending->texture, NULL, NULL) && SDL_RenderPresent(ui->renderer);
}

static bool original_field_stage(const setup *ui, unsigned stage) {
    return fdps_has_id(direct_stages, sizeof(direct_stages), stage) ||
           (ui->original_program_known && fdps_has_id(program_stages, sizeof(program_stages), stage));
}

static bool original_field_active(const setup *ui) {
    return ui->field.scene && ui->page == DESKTOP_SCENE &&
           original_field_stage(ui, ui->session.active.snapshot.header.stage) &&
           (!ui->session.route || ui->field.frame.mode != FDPS_FIELD_FREE) &&
           !ui->phase;
}

static bool original_command_menu(fdps_field_mode mode) {
    return mode == FDPS_FIELD_UNIT_MENU || mode == FDPS_FIELD_SYSTEM_MENU || mode == FDPS_FIELD_SAVE_MENU ||
           mode == FDPS_FIELD_SETTINGS_MENU;
}

static const char *field_menu_name(fdps_field_mode mode) {
    switch (mode) {
    case FDPS_FIELD_UNIT_MENU: return "unit";
    case FDPS_FIELD_ITEM_MENU: return "item";
    case FDPS_FIELD_SAVE_MENU: return "save";
    case FDPS_FIELD_SETTINGS_MENU: return "settings";
    default: return "system";
    }
}

static bool original_field_menu(const original_field *field) {
    return original_command_menu(field->frame.mode) || field->frame.mode == FDPS_FIELD_ITEM_MENU;
}

static bool original_field_panel(fdps_field_mode mode) {
    return mode == FDPS_FIELD_ITEM_LIST || mode == FDPS_FIELD_SPELL_LIST || mode == FDPS_FIELD_UNIT_INSPECT;
}

static bool field_shortcut(SDL_Scancode key) {
    return key == SDL_SCANCODE_F1 || key == SDL_SCANCODE_F2 || key == SDL_SCANCODE_HOME;
}

static bool field_action_presenting(const original_field *field) {
    return field->defeat || field->fall || field->cure || field->map_spell || field->reward.phase != FIELD_REWARD_QUEUED;
}

static bool original_field_moving(const original_field *field) {
    return field_action_presenting(field) || field->landing_actor || field->confirmation || field->rest ||
           field->frame.mode == FDPS_FIELD_INFORMATION || field->frame.mode == FDPS_FIELD_OVERVIEW ||
           (field->round && !field->round->failed) ||
           field->walk_queued || field->frame.mode == FDPS_FIELD_WALK ||
           ((original_field_menu(field) || original_field_panel(field->frame.mode)) &&
            field->menu_motion != FIELD_MENU_WAITING);
}

static bool original_field_cursor_loop(const original_field *field) {
    const fdps_field_mode mode = field->frame.mode;
    return (mode == FDPS_FIELD_FREE || mode == FDPS_FIELD_SELECT_LANDING ||
            mode == FDPS_FIELD_TARGET || mode == FDPS_FIELD_ITEM_TARGET || mode == FDPS_FIELD_SPELL_TARGET) &&
           !original_field_moving(field);
}

static bool field_banner(const field_round *round) {
    return round && round->cue && (round->step == FIELD_ENEMY_BANNER || round->step == FIELD_PLAYER_BANNER ||
                                   round->step == FIELD_RESUME_BANNER);
}

static bool timed_resume_background(const field_round *round) {
    return round && round->step == FIELD_RESUME_BANNER && !round->cue && round->measured_banner;
}

static bool next_field_banner_frame(original_field *field) {
    field_round *round = field->round;
    round->banner_published = false;
    const bool show_turn = round->step != FIELD_ENEMY_BANNER;
    const unsigned number_ticks = show_turn ? FIELD_NUMBER_IN + FIELD_NUMBER_OUT : 0;
    const fdps_saf *clip = &round->clips[show_turn ? FIELD_PLAYER_SAF : FIELD_ENEMY_SAF];
    if (++round->cue_tick >= 2 * FIELD_BANNER_FADE + number_ticks + clip->info.entries[FDPS_SAF_FRAMES]) return false;
    if (!round->measured_banner && show_turn && round->cue_tick == FIELD_BANNER_FADE + FIELD_NUMBER_IN - 1)
        field->next_motion += 500;
    return true;
}

static void set_dac_colors(fd_vga_core *view, const uint8_t palette[VGA_PALETTE_SIZE], unsigned first, unsigned count) {
    for (unsigned i = 3u * first; i < 3u * (first + count); ++i)
        view->dac[i] = fd2_pal_expand6(palette[i]);
}

/* sub_30790 @0x30790 递增战场和战斗演出读取的时钟，并在同一次中断推进随机流。 */
static Uint64 elapsed_game_ticks(const fdps_game_clock *clock, Uint64 now_ns) {
    return !clock->paused && now_ns > clock->last_tick_ns ? (now_ns - clock->last_tick_ns) / FIELD_TICK_NS : 0;
}

/* 已安排的绘制可能早于宿主本轮推进的游戏时钟，按该绘制时刻读取计数。 */
static Uint64 raster_tick(const original_field *field, Uint64 instant) {
    const fdps_game_clock *clock = &field->clock;
    if (clock->paused || instant >= clock->last_tick_ns) return clock->ticks + elapsed_game_ticks(clock, instant);
    const Uint64 preceding = 1 + (clock->last_tick_ns - instant - 1) / FIELD_TICK_NS;
    return clock->ticks - SDL_min(clock->ticks, preceding);
}

static Uint64 field_tick(const original_field *field, Uint64 now) {
    return raster_tick(field, SDL_MS_TO_NS(now));
}

/* sub_15BE0 @0x15be0 在同一游戏时钟只更新一次。战场命令、商店和手工槽共用相位；
 * 原版下次写入的初值是 15，0x15cd2 在写完八格 DAC 后才递减。 */
static bool advance_menu_palette(fdps_menu_clock *menu, Uint64 tick) {
    if (menu->tick == tick) return false;
    menu->tick = tick;
    menu->phase = (menu->phase + 15u) & 15u;
    return true;
}

static Uint64 next_game_tick_ns(const fdps_game_clock *clock, Uint64 now_ns) {
    if (now_ns < clock->last_tick_ns)
        return clock->last_tick_ns - ((clock->last_tick_ns - now_ns - 1u) / FIELD_TICK_NS) * FIELD_TICK_NS;
    return clock->last_tick_ns + (elapsed_game_ticks(clock, now_ns) + 1u) * FIELD_TICK_NS;
}

static Uint64 animation_duration(const original_field *field, Uint64 duration) {
    const int speed = field->animation_speed;
    return speed && speed != 100 ? (duration * 100 + (unsigned)speed / 2) / (unsigned)speed : duration;
}

static unsigned glyph_time(const setup *ui) {
    return glyph_delay_us[ui->settings->text_speed];
}

static Uint64 next_field_tick_ms(const original_field *field, Uint64 now) {
    const Uint64 ns = SDL_MS_TO_NS(now);
    const Uint64 tick = field->animation_speed == 100 ? next_game_tick_ns(&field->clock, ns) :
                        ns + animation_duration(field, FIELD_TICK_NS);
    return SDL_NS_TO_MS(tick + SDL_NS_PER_MS - 1u);
}

/* sub_2BEB0 @0x2bf35 比较上次等待值，退出等待时才读取并保存当前时钟。 */
static Uint64 field_present_ready(const original_field *field, fdps_frame_wait *wait, Uint64 presented_ns) {
    const Uint64 clock = raster_tick(field, presented_ns);
    if (field->animation_speed != 100) {
        *wait = (fdps_frame_wait){.tick = clock, .pending = true};
        return presented_ns + animation_duration(field, FIELD_TICK_NS);
    }
    wait->pending = clock == wait->tick;
    if (wait->pending) return next_game_tick_ns(&field->clock, presented_ns);
    wait->tick = clock;
    return presented_ns;
}

static Uint64 field_wait_ms(Uint64 ready_ns, bool pending) {
    return SDL_NS_TO_MS(ready_ns + (pending ? SDL_NS_PER_MS - 1 : 0));
}

static void resume_frame_wait(fdps_frame_wait *wait, Uint64 clock) {
    if (wait->pending && clock != wait->tick) *wait = (fdps_frame_wait){.tick = clock};
}

static void resume_field_frame_waits(original_field *field, Uint64 now_ns) {
    const Uint64 clock = raster_tick(field, now_ns);
    resume_frame_wait(&field->world_wait, clock);
    if (field->frame.mode == FDPS_FIELD_INFORMATION) resume_frame_wait(&field->information_wait, clock);
    if (field->fall) resume_frame_wait(&field->fall->wait, clock);
    if (field->confirmation) resume_frame_wait(&field->confirmation->wait, clock);
    if (field->defeat) resume_frame_wait(&field->defeat->dialogue_wait, clock);
    if (field->round && field->round->step == FIELD_PLAYER_MP_RECOVERY && field->round->cue)
        resume_frame_wait(&field->round->mp_recovery_wait, clock);
    if (field->round && field->round->action == FIELD_AI_REVIVAL && field->round->cue)
        resume_frame_wait(&field->round->revival_wait, clock);
}

static void wait_field_until(Uint64 end) {
    const Uint64 now = SDL_GetTicksNS();
    if (now < end) SDL_DelayPrecise(end - now);
}

static Uint64 world_raster_start(Uint64 due) {
    const Uint64 now = SDL_GetTicksNS();
    return due && now < due + SDL_MS_TO_NS(FIELD_RETRACE_MS) ? due : now;
}

/* VGA 320×200 模式每帧 449 扫描线，回扫占两条扫描线。 */
static const Uint64 field_retrace_duration_ns = 800u * 2u * SDL_NS_PER_SECOND / 25175000u;

static Uint64 field_retrace_end_at(const original_field *field, Uint64 ready) {
    const Uint64 period = 800u * 449u * SDL_NS_PER_SECOND / 25175000u;
    const Uint64 origin = field->clock.retrace_origin_ns % period;
    const Uint64 phase = (ready % period + period - origin) % period;
    const Uint64 wait = phase < field_retrace_duration_ns ? 0 : period - phase;
    return ready + wait + field_retrace_duration_ns - (wait ? 0 : phase);
}

static Uint64 begin_field_retrace_at(const original_field *field, Uint64 ready) {
    const Uint64 end = field_retrace_end_at(field, ready);
    wait_field_until(end - SDL_min(end - ready, field_retrace_duration_ns));
    return end;
}

static Uint64 begin_field_retrace(const original_field *field) {
    return begin_field_retrace_at(field, SDL_GetTicksNS());
}

static void wait_field_retrace(const original_field *field) {
    (void)begin_field_retrace(field);
}

static void wait_field_copy(const original_field *field) {
    wait_field_until(begin_field_retrace(field));
}

/* sub_2F2F0 @0x2f2f0 复制 312×192 像素到显存，实测约 1.33 ms。 */
static Uint64 finish_world_copy(Uint64 ready) {
    const Uint64 copied = ready + SDL_US_TO_NS(1330);
    wait_field_until(copied);
    return copied;
}

/* sub_205B0 @0x205b0 / sub_20820 @0x20820 全页复制约 1 ms，每行混色约 0.67 ms。
 * sub_205B0 在 @0x2074c 至 @0x2077a 合成未混色的完整空框约需 3.97 ms。 */
static Uint64 wait_message_copy(const original_field *field, Uint64 started, unsigned step, bool opening) {
    const unsigned rows = fdps_opening_scene_message_slide_rows(step);
    const unsigned compose_us = opening && step == FDPS_MESSAGE_SLIDE_STEPS ? 3970u : 1000u + 670u * rows;
    const Uint64 ready = started + SDL_US_TO_NS(compose_us);
    const Uint64 copied = begin_field_retrace_at(field, ready) + SDL_MS_TO_NS(1);
    wait_field_until(copied);
    return copied;
}

/* sub_1EB00 @0x1eb00 冻结底图，显示阵营 SAF 前后以同一张图渐暗和复原。 */
static bool draw_field_banner(original_field *field, unsigned turn, bool presenting) {
    field_round *round = field->round;
    if (presenting && round->banner_published) return true;
    const bool show_turn = round->step != FIELD_ENEMY_BANNER;
    const fdps_saf *clip = &round->clips[show_turn ? FIELD_PLAYER_SAF : FIELD_ENEMY_SAF];
    const unsigned number_ticks = show_turn ? FIELD_NUMBER_IN + FIELD_NUMBER_OUT : 0;
    const unsigned fade_out = FIELD_BANNER_FADE + number_ticks + clip->info.entries[FDPS_SAF_FRAMES];
    uint8_t *pixels = field->view.framebuffer;
    unsigned tick = round->cue_tick;
    if (tick < FIELD_BANNER_FADE || tick >= fade_out) {
        /* 同一轮渐变连着上一帧的回扫画下一帧，保留约 10 µs 的循环开销。 */
        const Uint64 started = presenting ? world_raster_start(round->banner_draw_ns) : 0;
        const unsigned darkness = tick < FIELD_BANNER_FADE ? tick + 1 : FIELD_BANNER_FADE - (tick - fade_out);
        fdps_opening_scene_dim_field(field->scene, round->background, darkness, pixels);
        if (presenting) {
            /* sub_30010 @0x30010 全屏混色后经过回扫，连续渐变帧的间隔实测约 114 ms。 */
            const Uint64 copied = begin_field_retrace_at(field, started + SDL_US_TO_NS(112000));
            wait_field_until(copied);
            round->banner_draw_ns = copied + SDL_US_TO_NS(FIELD_BANNER_LOOP_US);
            field->next_motion = round->measured_banner ? SDL_NS_TO_MS(round->banner_draw_ns + SDL_NS_PER_MS - 1) :
                                 SDL_max(field->next_motion, SDL_NS_TO_MS(copied));
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field banner fade frame=%u darkness=%u start_ns=%" PRIu64 " copy_ns=%" PRIu64,
                         tick, darkness, started, copied);
        }
    } else {
        tick -= FIELD_BANNER_FADE;
        fdps_opening_scene_dim_field(field->scene, round->background, FIELD_BANNER_FADE, pixels);
        if (tick < number_ticks) {
            const bool timed = presenting && round->measured_banner;
            const Uint64 started = timed ? world_raster_start(round->banner_draw_ns) : 0;
            if (presenting && !timed) round->banner_draw_ns = 0;
            const unsigned slide = tick < FIELD_NUMBER_IN ? tick : number_ticks - 1 - tick;
            if (!fdps_opening_scene_turn_number(field->scene, &round->clips[FIELD_TURN_SAF], turn, slide, pixels))
                return false;
            if (timed) {
                /* sub_1E840 @0x1e840 两次复制后才读时钟。开头和离场各可在一拍内复制两帧。
                 * @0x1e983 在入场第 13 帧的等待结束后延时 500 ms，原版实测 492.97 ms。 */
                if (!tick) round->banner_wait = (fdps_frame_wait){0};
                else resume_frame_wait(&round->banner_wait, raster_tick(field, started));
                const unsigned draw_us = !tick ? 4415u : tick < FIELD_NUMBER_IN ? 3980u : 4010u;
                const Uint64 copied = started + SDL_US_TO_NS(draw_us);
                wait_field_until(copied);
                const Uint64 ready = field_present_ready(field, &round->banner_wait, copied);
                const bool hold_number = tick == FIELD_NUMBER_IN - 1;
                if (hold_number) {
                    /* @0x1e971 在 @0x1e983 停留之前保存时钟，滑出首帧沿用这个值。 */
                    resume_frame_wait(&round->banner_wait, raster_tick(field, ready));
                }
                const unsigned delay_us = hold_number ? 492970u : FIELD_BANNER_LOOP_US;
                round->banner_draw_ns = ready + SDL_US_TO_NS(delay_us);
                field->next_motion = SDL_NS_TO_MS(round->banner_draw_ns + SDL_NS_PER_MS - 1);
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field banner number frame=%u copy_ns=%" PRIu64 " ready_ns=%" PRIu64
                             " next_ns=%" PRIu64 " clock=%" PRIu64,
                             tick, copied, ready, round->banner_draw_ns, raster_tick(field, copied));
            }
        } else {
            const unsigned index = tick - number_ticks;
            const Uint64 started = presenting ? world_raster_start(round->banner_draw_ns) : 0;
            size_t tiles = 0;
            if (!fdps_opening_scene_field_saf(field->scene, clip, index, 0, 0, false, pixels, presenting ? &tiles : NULL))
                return false;
            if (presenting) {
                /* sub_1ECF0 @0x1edd0 读到 sub_1E840 @0x1ea5c 留在同一栈址的最后等待值。
                 * 玩家回合数字退场后，首张阵营画面提交仍沿用该值。 */
                if (!index && !(show_turn && round->measured_banner)) round->banner_wait = (fdps_frame_wait){0};
                else resume_frame_wait(&round->banner_wait, raster_tick(field, started));
                const Uint64 copied = started + SDL_US_TO_NS(2800u + 75u * (Uint64)tiles);
                wait_field_until(copied);
                const Uint64 ready = field_present_ready(field, &round->banner_wait, copied);
                round->banner_draw_ns = ready + SDL_US_TO_NS(FIELD_BANNER_LOOP_US);
                field->next_motion = SDL_NS_TO_MS(round->banner_draw_ns + SDL_NS_PER_MS - 1);
                if (!index || index + 1 == clip->info.entries[FDPS_SAF_FRAMES])
                    SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                                 "FDPS field banner SAF frame=%u start_ns=%" PRIu64 " copy_ns=%" PRIu64
                                 " ready_ns=%" PRIu64 " clock=%" PRIu64 " wait=%u",
                                 index, started, copied, ready, raster_tick(field, copied), (unsigned)round->banner_wait.pending);
            }
        }
    }
    if (presenting) round->banner_published = true;
    return true;
}

static Uint64 visible_retrace_ms(SDL_Window *window) {
    const SDL_DisplayID display = SDL_GetDisplayForWindow(window);
    const SDL_DisplayMode *mode = display ? SDL_GetCurrentDisplayMode(display) : NULL;
    const Uint64 retrace = mode && mode->refresh_rate > 0.0f ?
        (Uint64)SDL_ceil(1000.0 / mode->refresh_rate) : FIELD_RETRACE_MS;
    return SDL_max((Uint64)FIELD_RETRACE_MS, retrace);
}

/* sub_2EAB0 @0x2ec84 先读时钟，约 5 µs 后进入 sub_2F240 的 DAC 回扫检查。
 * 首关与 MAP23 原版实测的普通分支一致，WALK 的第二次换色也沿用同一入口。 */
enum { FIELD_PALETTE_READ_US = 18, FIELD_PALETTE_DAC_US = 23, FIELD_PALETTE_UNCHANGED_US = 20 };

/* sub_30C50 @0x30c50：共用计数达到 75 个不同的采样刻才查询播放状态。
 * SDL 循环播放曲目。保留原版正在播放的查询分支实测增加的约 43 µs。 */
static unsigned scene_cd_poll_delay(setup *ui, Uint64 instant) {
    fdps_game_clock *clock = &ui->field.clock;
    const Uint64 tick = raster_tick(&ui->field, instant);
    /* 按预定时间重画较早的帧时，已经过的采样刻不重复计数。 */
    if (tick <= clock->cd_observed_tick) return 0;
    clock->cd_observed_tick = tick;
    if (++clock->cd_observed_count < 75u) return 0;
    clock->cd_observed_count = 0;
    if (!ui->scene_track) return 0;
    const unsigned elapsed = 43;
    /* @0x30cb1 在查询返回之后锁存游戏时钟，查询期间也可能跨过一拍。 */
    clock->cd_observed_tick = raster_tick(&ui->field, instant + SDL_US_TO_NS(elapsed));
    return elapsed;
}

/* sub_23E20 @0x241d0 播放曲目后进入 sub_2BAE0。首轮 @0x2bb3d 先查 CD，
 * 约 18 µs 后才起笔。首张地图跨刻时，@0x2bef5 的换色还会再采样一次。 */
static void schedule_resume_cursor(setup *ui, Uint64 fade_end) {
    const Uint64 poll = fade_end + SDL_US_TO_NS(4549u);
    ui->field.cursor_draw_ns = poll + SDL_US_TO_NS(18u + scene_cd_poll_delay(ui, poll));
}

/* sub_2EAB0 @0x2eab0 决定换色后，由 sub_2F240 等回扫写 DAC，再记录时钟。 */
static bool cycle_terrain_palette(setup *ui, fd_vga_core *view, unsigned stage, bool wait_retrace,
                                  Uint64 *raster_start) {
    const bool measured = raster_start && wait_retrace;
    const Uint64 started = raster_start ? *raster_start : SDL_GetTicksNS();
    const unsigned cd_us = wait_retrace ? scene_cd_poll_delay(ui, started) : 0;
    const Uint64 read_ns = started + SDL_US_TO_NS((measured ? FIELD_PALETTE_READ_US : 0) + cd_us);
    const Uint64 clock = raster_start || cd_us ? raster_tick(&ui->field, read_ns) : field_tick(&ui->field, SDL_GetTicks());
    uint8_t palette[VGA_PALETTE_SIZE];
    const fdps_terrain_colors *colors = fdps_media_cycle_terrain(&ui->original_program, stage, clock,
                                                               &ui->terrain_palette, palette);
    if (!colors) {
        if (measured) *raster_start += SDL_US_TO_NS(FIELD_PALETTE_UNCHANGED_US + cd_us);
        return false;
    }
    if (wait_retrace) {
        if (raster_start) {
            const Uint64 dac_call = started + SDL_US_TO_NS((measured ? FIELD_PALETTE_DAC_US : 0) + cd_us);
            const Uint64 end = begin_field_retrace_at(&ui->field, dac_call);
            const Uint64 entered = SDL_max(dac_call, end - field_retrace_duration_ns);
            *raster_start = entered + SDL_US_TO_NS(1u + 6u * colors->count);
            wait_field_until(*raster_start);
        } else if (cd_us) begin_field_retrace_at(&ui->field, read_ns);
        else wait_field_retrace(&ui->field);
    }
    set_dac_colors(view, palette, colors->first, colors->count);
    ui->terrain_palette.clock = raster_start ? raster_tick(&ui->field, *raster_start) :
                                             field_tick(&ui->field, SDL_GetTicks());
    return true;
}

/* sub_2BEB0 @0x2bef5 开始换色，sub_2F240 @0x2f240 再次检查回扫后才写 DAC。 */
static Uint64 prepare_world_copy(setup *ui, fd_vga_core *view, unsigned stage, bool presenting, Uint64 ready) {
    if (!presenting) {
        cycle_terrain_palette(ui, view, stage, false, NULL);
        return 0;
    }
    if (!ready) ready = SDL_GetTicksNS();
    const Uint64 end = field_retrace_end_at(&ui->field, ready);
    const Uint64 entered = SDL_max(ready, end - field_retrace_duration_ns);
    const unsigned cd_us = scene_cd_poll_delay(ui, entered);
    const Uint64 read_ns = entered + SDL_US_TO_NS(FIELD_PALETTE_READ_US + cd_us);
    const Uint64 dac_call = entered + SDL_US_TO_NS(FIELD_PALETTE_DAC_US + cd_us);
    uint8_t palette[VGA_PALETTE_SIZE];
    const fdps_terrain_colors *colors = fdps_media_cycle_terrain(&ui->original_program, stage,
                                                               raster_tick(&ui->field, read_ns),
                                                               &ui->terrain_palette, palette);
    /* sub_2BEB0 @0x2bf32 提交后读键，记录此帧将采用的换色相位供后台按键对照。 */
    if (view == &ui->field.view && ui->field.frame.mode == FDPS_FIELD_FREE)
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field free copy scheduled palette=%u camera=(%d,%d)",
                     ui->terrain_palette.phase, ui->field.frame.camera_x, ui->field.frame.camera_y);
    if (!colors) return finish_world_copy(SDL_max(end, entered + SDL_US_TO_NS(FIELD_PALETTE_UNCHANGED_US + cd_us)));

    const Uint64 dac_end = field_retrace_end_at(&ui->field, dac_call);
    const Uint64 written = SDL_max(dac_call, dac_end - field_retrace_duration_ns) +
                           SDL_US_TO_NS(1u + 6u * colors->count);
    wait_field_until(written);
    set_dac_colors(view, palette, colors->first, colors->count);
    ui->terrain_palette.clock = raster_tick(&ui->field, written);
    if (dac_end != end)
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field palette waited for next retrace stage=%u clock=%" PRIu64
                     " cd_us=%u", stage, ui->terrain_palette.clock, cd_us);
    return finish_world_copy(SDL_max(dac_end, written));
}

static unsigned sample_field_clock(void *userdata, unsigned raster_us) {
    (void)raster_us;
    return (unsigned)raster_tick(userdata, SDL_GetTicksNS());
}

typedef struct {
    original_field *field;
    Uint64 started;
    unsigned raster_us;
} world_raster;

/* 图块、单位和信息栏在各自的绘制位置读取 25 Hz 时钟，后续回扫使用同一绘制起点。 */
static unsigned sample_world_raster(void *userdata, unsigned raster_us) {
    world_raster *raster = userdata;
    raster->raster_us = raster_us;
    const Uint64 now = SDL_GetTicksNS();
    const Uint64 sample = SDL_max(now, raster->started + SDL_US_TO_NS(raster_us));
    return (unsigned)raster_tick(raster->field, sample);
}

static unsigned sample_scheduled_raster(void *userdata, unsigned raster_us) {
    world_raster *raster = userdata;
    raster->raster_us = raster_us;
    const Uint64 sample = raster->started + SDL_US_TO_NS(raster_us);
    return (unsigned)raster_tick(raster->field, sample);
}

static bool final_arrival_focus(const field_round *round) {
    return round && round->event_focus_tick && round->event.code == FDPS_FIELD_EVENT_FINAL_ARRIVAL;
}

/* sub_384E0 @0x385c5 / @0x385e4 的移镜与停镜都调用 sub_2BEB0，沿用上次复制后的等待。 */
static bool timed_event_focus(const field_round *round) {
    return round && round->event_focus_tick && (round->event.landing || round->event.turn_step) && !round->failed;
}

/* sub_39770 @0x39770 的两次移镜调用 sub_2D7C0，停镜期间则直接重画战场。 */
static Uint64 next_world_draw_delay(const field_round *round) {
    if (!final_arrival_focus(round)) return SDL_US_TO_NS(20);
    if (round->event_focus_tick == 1)
        return round->event_focus.step < round->event_focus.steps ? SDL_US_TO_NS(12) : 9450;
    if (round->event_focus_tick == round->event.focus_frames + 1 && round->event.next_focus_frames)
        return 40450;
    return 8850;
}

/* sub_1F510、sub_1F690、sub_1F7D0、sub_1FC00 都在登记浮字前按格筛选。
 * 纵向允许视口外各一行，横向只允许视口内的 13 列。 */
static bool field_popup_visible(const original_field *field, fdps_saved_cell cell) {
    const int left = field->frame.camera_x / FDPS_TILE_PREVIEW_SIDE, top = field->frame.camera_y / FDPS_TILE_PREVIEW_SIDE;
    return cell.x >= left && cell.x < left + 13 && cell.y >= top - 1 && cell.y <= top + 8;
}

/* sub_26E00 @0x26e00 为每个目标合成同一 SAF 帧。 */
static bool draw_field_map_spell(setup *ui, unsigned clock, uint8_t *pixels) {
    original_field *field = &ui->field;
    const field_map_spell *spell = field->map_spell;
    if (spell->step == MAP_SPELL_FLASH || spell->step == MAP_SPELL_FADE) return true;
    const fdps_saved_unit *units = ui->session.active.snapshot.actors;
    unsigned glyph_phase = 0;
    for (unsigned i = 0; i < spell->choice.count; ++i) {
        const fdps_saved_unit *unit = &units[spell->choice.targets[i]];
        const fdps_saved_cell cell = field->frame.walking == unit ? field->frame.walking_cell : unit->cell;
        const int x = cell.x * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_x;
        const int y = cell.y * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_y;
        if (spell->step == MAP_SPELL_SAF) {
            if (!fdps_opening_scene_field_saf(field->scene, &spell->clip, spell->tick / 2,
                                              x - 48, y - 54, true, pixels, NULL)) return false;
        } else if (spell->step == MAP_SPELL_STATUS) {
            /* sub_288F0 @0x28ca9 两次调用 sub_1F910，闪动的色号为 43。 */
            const int color = (spell->tick & 2u) ? 43 : -1;
            if (!fdps_opening_scene_field_flash(field->scene, &field->frame, unit, color, clock, pixels)) return false;
        } else if (spell->step == MAP_SPELL_POPUP) {
            if (!field_popup_visible(field, cell)) continue;
            const fdps_map_spell_result result = spell->result[i];
            if (result.kind == FDPS_MAP_SPELL_MISS) {
                if (!fdps_opening_scene_spell_miss(field->scene, x, y, spell->tick, pixels)) return false;
            } else if (result.kind == FDPS_MAP_SPELL_CURE) {
                if (!fdps_opening_scene_cure_status(field->scene, x, y, spell->tick, pixels)) return false;
            } else if (result.kind == FDPS_MAP_SPELL_BOOST) {
                if (!fdps_opening_scene_spell_boost(field->scene, x, y, result.value, spell->tick, glyph_phase, pixels)) return false;
                glyph_phase += 3;
            } else if (result.kind != FDPS_MAP_SPELL_NONE &&
                       !fdps_opening_scene_field_number(field->scene, x, y, result.value,
                           result.kind == FDPS_MAP_SPELL_HEAL ? FIELD_HEAL_HP_DIGIT : 0, spell->tick, pixels)) return false;
        }
    }
    return true;
}

/* sub_26E00 @0x26e00 和 sub_1F340 @0x1f340 按目标顺序叠画。 */
static bool draw_field_cure(setup *ui, unsigned clock, uint8_t *pixels) {
    original_field *field = &ui->field;
    const field_cure *cure = field->cure;
    const unsigned effect_ticks = 2u * cure->clip.info.entries[FDPS_SAF_FRAMES];
    const fdps_field_cure_kind kind = cure->action.kind;
    const bool boost = fdps_field_item_boost(kind);
    const unsigned flash_end = effect_ticks + (boost || fdps_field_damage_item(kind) ? 0 : FIELD_CURE_FLASH);
    for (unsigned i = 0; i < cure->action.count; ++i) {
        const fdps_saved_unit *unit = &ui->session.active.snapshot.actors[cure->action.targets[i]];
        const fdps_saved_cell cell = unit == field->frame.walking ? field->frame.walking_cell : unit->cell;
        const int x = cell.x * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_x;
        const int y = cell.y * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_y;
        if (cure->tick < effect_ticks) {
            if (!fdps_opening_scene_field_saf(field->scene, &cure->clip, cure->tick / 2, x - 48, y - 54,
                                              true, pixels, NULL)) return false;
        } else if (cure->tick < flash_end) {
            const bool white = ((cure->tick - effect_ticks) & 2u) != 0;
            if (!fdps_opening_scene_field_flash(field->scene, &field->frame, unit, white ? 255 : -1, clock, pixels)) return false;
        } else {
            const unsigned step = cure->tick - flash_end;
            if (!field_popup_visible(field, cell)) continue;
            if (cure->action.missed) {
                if (!fdps_opening_scene_spell_miss(field->scene, x, y, step, pixels)) return false;
            } else if (fdps_field_damage_item(kind) || boost || kind == FDPS_FIELD_CURE_HP || kind == FDPS_FIELD_CURE_MP || kind == FDPS_FIELD_REUSABLE_HP) {
                const unsigned digit = fdps_field_damage_item(kind) ? 0 : kind == FDPS_FIELD_CURE_HP || kind == FDPS_FIELD_REUSABLE_HP ?
                                       FIELD_HEAL_HP_DIGIT : FIELD_HEAL_MP_DIGIT;
                if (!fdps_opening_scene_field_number(field->scene, x, y, cure->amounts[i], digit, step, pixels)) return false;
            } else if (!fdps_opening_scene_cure_status(field->scene, x, y, step, pixels)) return false;
        }
    }
    return true;
}

static unsigned short_bar_width(const field_short_attack *attack, unsigned unit) {
    return fdps_gauge_width(attack->hp[unit], attack->maximum[unit], FDPS_SHORT_BAR_FILL);
}

static void draw_short_bar(const original_field *field, const field_short_attack *attack,
                           unsigned unit, unsigned width, uint8_t *pixels) {
    const unsigned step = attack->phase == SHORT_ATTACK_INTRO ? attack->frame : FDPS_SHORT_BAR_INTRO;
    fdps_opening_scene_field_short_bar(field->scene, attack->x[unit], attack->y[unit], width,
                                       attack->bars[attack->colors[unit]], attack->bars[0], step, pixels);
}

/* sub_1EF40 @0x1ef40 在视口重绘目标、血条和 EASYANI 当前帧。 */
static bool draw_short_strike(setup *ui, const field_short_attack *attack, bool presenting, uint8_t *pixels) {
    if (attack->phase == SHORT_ATTACK_REFRESH) return true;
    const original_field *field = &ui->field;
    const unsigned side = (unsigned)attack->step, target = 1u - side;
    if (attack->counter) draw_short_bar(field, attack, side, short_bar_width(attack, side), pixels);
    draw_short_bar(field, attack, target, short_bar_width(attack, target), pixels);
    if (attack->phase == SHORT_ATTACK_INTRO) return true;
    const fdps_saved_cell cell = attack->cells[target];
    /* SAF 坐标未补原版工作缓冲区四周各 24 像素的边缘。 */
    const int x = cell.x * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_x - FDPS_TILE_PREVIEW_SIDE;
    const int y = cell.y * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_y - FDPS_TILE_PREVIEW_SIDE - 6;
    return fdps_opening_scene_field_saf(field->scene, &attack->clip, attack->frame, x, y, true, pixels, NULL) &&
           (!presenting || play_field_saf_sample(ui, &attack->clip, attack->frame, "MISC.VFS/BASEANI.VFS/EASYANI.SAF"));
}

static bool compose_original_field(setup *ui, Uint64 now, bool presenting, Uint64 *world_copy,
                                   const unsigned *rest_slots, size_t rest_count) {
    original_field *field = &ui->field;
    if (field->frame.mode == FDPS_FIELD_OVERVIEW) {
        int marker = -1;
        if (field->overview_phase == OVERVIEW_WAITING) {
            const int pulse = (int)field->overview_pulse;
            marker = pulse < 8 ? 7 - pulse : pulse - 8;
        }
        return fdps_opening_scene_overview(&ui->session.active, &field->frame, field->overview_zoom,
                                           marker, field->view.framebuffer);
    }
    field_round *round = field->round;
    const field_short_attack *short_attack = round && round->short_attack.bytes ? &round->short_attack : NULL;
    const field_map_spell *spell = field->map_spell;
    if (spell && spell->step == MAP_SPELL_FILM) {
        /* sub_28610 @0x28610 在冻结的地图或黑底上混色，片中不推进地形和小像。 */
        const unsigned remaining = spell->tick < spell->intro.steps ? spell->intro.steps - spell->tick : 0;
        if (remaining) SDL_memcpy(field->view.framebuffer, spell->film->background, VGA_W * VGA_H);
        else SDL_memset(field->view.framebuffer, 0, VGA_W * VGA_H);
        if (!fdps_opening_scene_mix_full_saf(field->scene, &spell->film->clip, spell->film->frame,
                                             16u - remaining / 2, field->view.framebuffer)) return false;
        if (presenting) {
            const Uint64 copied = finish_world_copy(begin_field_retrace(field));
            if (world_copy) *world_copy = copied;
        }
        return true;
    }
    if (spell && spell->step == MAP_SPELL_OVERLAY) {
        /* sub_222C0 @0x222c0 逐拍重绘地图，在视口叠画特效，播放帧内音效后才复制到显存。 */
        const field_spell_film *film = spell->film;
        const fdps_field_view *frame = &field->frame;
        const fdps_opening_view view = {&ui->session.active, frame->camera_x, frame->camera_y,
                                        frame->cursor_x, frame->cursor_y, NULL};
        world_raster raster = {field, world_raster_start(spell->draw_ns)};
        uint64_t ready_us;
        if (!fdps_opening_scene_draw_saf_timed(field->scene, view, frame, (unsigned)raster_tick(field, raster.started),
                                               &film->clip, &film->current, sample_scheduled_raster, &raster,
                                               field->view.framebuffer, &ready_us)) return false;
        if (presenting) {
            const Uint64 ready = raster.started + SDL_US_TO_NS(ready_us);
            wait_field_until(ready);
            if (!play_field_saf_sample(ui, &film->clip, film->frame, film->source)) return false;
            const Uint64 copied = finish_world_copy(begin_field_retrace_at(field, ready));
            if (world_copy) *world_copy = copied;
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS map spell overlay frame=%u beat=%u start_ns=%" PRIu64 " copy_ns=%" PRIu64,
                         film->frame, film->elapsed, raster.started, copied);
        }
        return true;
    }
    const fdps_field_revival *revival = round && round->action == FIELD_AI_REVIVAL ?
                                        fdps_session_field_revival(&ui->session) : NULL;
    if ((revival && revival->phase == FDPS_REVIVAL_FLASH) || (round && !round->failed && round->item_ray_flash)) {
        /* sub_10760 @0x10942、sub_27180 @0x2733e 在已有显存上只写 DAC。 */
        uint8_t palette[VGA_PALETTE_SIZE];
        for (size_t i = 0; i < sizeof(palette); ++i)
            palette[i] = (uint8_t)SDL_min(63u, ui->session.active.palette[i] + round->cue_tick);
        fd_vga_core_set_palette(&field->view, palette);
        return true;
    }
    const bool revival_saf = revival && revival->phase == FDPS_REVIVAL_SAF;
    const field_defeat *defeat = field->defeat;
    const field_fall *fall = field->fall;
    const field_cure *cure = field->cure;
    const field_confirmation *confirmation = field->confirmation;
    const field_reward *reward = &field->reward;
    const Uint64 clock = field_tick(field, now);
    const bool banner = field_banner(round);
    const bool slide = defeat && (defeat->step == FIELD_LOSS_OPEN || defeat->step == FIELD_LOSS_CLOSE);
    const bool loot_slide = reward->phase == FIELD_REWARD_LOOT_OPEN || reward->phase == FIELD_REWARD_LOOT_CLOSE;
    const bool loss_text = defeat && defeat->step == FIELD_LOSS_TEXT;
    if (reward->phase == FIELD_REWARD_LOOT_TEXT || loss_text) {
        /* sub_1FF60 @0x1ff60 在开框后的显存上写字，sub_203D0 下一帧才重画地图。 */
        const Uint64 started = loss_text ? world_raster_start(defeat->dialogue_draw_ns) : reward->draw_ns;
        unsigned glyphs;
        if (!fdps_opening_scene_publish_page(field->scene, field->view.framebuffer, &glyphs)) return false;
        if (presenting) {
            const unsigned portrait_us = loss_text && defeat->portrait_drawn ? 0u : 4770u;
            const Uint64 copied = started + SDL_US_TO_NS(portrait_us + glyph_time(ui) * glyphs);
            wait_field_until(copied);
            if (world_copy) *world_copy = copied;
        }
        return true;
    }
    const bool frozen = defeat && defeat->step >= FIELD_LOSS_ANIMATE;
    const bool command_menu = original_command_menu(field->frame.mode);
    const char *menu_name = field_menu_name(field->frame.mode);
    const bool menu_restore = command_menu && field->menu_motion == FIELD_MENU_RESTORE;
    const bool menu = original_field_menu(field) && !menu_restore;
    const bool timed_menu = menu && command_menu && presenting;
    const bool inventory = original_field_panel(field->frame.mode);
    const bool information = field->frame.mode == FDPS_FIELD_INFORMATION;
    const bool menu_waiting = (menu || inventory) &&
                              (field->menu_motion == FIELD_MENU_WAITING || field->menu_motion == FIELD_MENU_ACCEPT);
    const bool confirmation_waiting = confirmation && confirmation->step == FIELD_CONFIRM_WAIT;
    const bool hold = (cure && cure->holding) || (field->map_spell && field->map_spell->step == MAP_SPELL_HOLD) ||
                      (confirmation && (confirmation->step == FIELD_CONFIRM_QUESTION || confirmation->step == FIELD_CONFIRM_REPLY)) ||
                      (reward->phase == FIELD_REWARD_LEVEL && reward->acknowledged) || reward->phase == FIELD_REWARD_LOOT_DELAY;
    const bool round_refresh = round && round->step == FIELD_ROUND_REFRESH;
    const bool rest = field->rest == FIELD_REST_DRAW;
    const bool effect_draw = (cure || field->map_spell || short_attack) && !hold;
    /* sub_2BEB0 @0x2beb0 推进地形色。中毒演出、对白等待和爆炸直接合成当前地形色。 */
    const fdps_field_effect_step *quake = NULL;
    if (cure && cure->quake.phase == FDPS_QUAKE_DRAW) quake = &cure->quake;
    if (field->map_spell && field->map_spell->step == MAP_SPELL_INTRO) quake = &field->map_spell->intro;
    const bool update_terrain = (!short_attack || short_attack->phase == SHORT_ATTACK_REFRESH) &&
        (!cure || quake) && !rest && (!confirmation || confirmation_waiting) &&
        (!spell || spell->step == MAP_SPELL_FLASH || spell->step == MAP_SPELL_FADE || quake) &&
        (!round || (!round->cue && !round_refresh)) &&
        (!defeat || defeat->step == FIELD_LOSS_RESTORE) &&
        (reward->phase == FIELD_REWARD_QUEUED ||
        reward->phase == FIELD_REWARD_AI_VICTORY ||
        reward->phase == FIELD_REWARD_VICTORY ||
        (reward->phase == FIELD_REWARD_LOOT_WAIT && reward->loot_message == FIELD_LOOT_REPLACE)) &&
        (!fall || fall->tick < FIELD_FALL_SPIN_TICKS);
    /* sub_170C0 @0x170c0 的物品清单只更新高亮色，不轮换底图水色。 */
    const unsigned stage = ui->session.active.snapshot.header.stage;
    const bool terrain_palette = update_terrain && !hold && !inventory && !information && (!menu || menu_waiting);
    /* sub_2BEB0 @0x2beb0 在所有地图先绘制视口和信息栏，再等回扫。 */
    const bool victory_field = reward->phase == FIELD_REWARD_AI_VICTORY || reward->phase == FIELD_REWARD_VICTORY;
    const bool mp_recovery = round && round->step == FIELD_PLAYER_MP_RECOVERY && !round->failed;
    const bool mp_popup = mp_recovery && round->cue;
    const bool player_focus = round && !round->failed &&
        (round->step == FIELD_PLAYER_FOCUS || (mp_recovery && !mp_popup));
    const bool event_focus = timed_event_focus(round);
    const bool resume_map = presenting && timed_resume_background(round);
    const bool march_walk = round && round->step == FIELD_MARCH_ACTIONS && !round->failed;
    const bool loss_restore = defeat && defeat->step == FIELD_LOSS_RESTORE;
    const bool explosion = fall && fall->tick >= FIELD_FALL_SPIN_TICKS;
    const bool experience = reward->phase == FIELD_REWARD_EXPERIENCE;
    /* sub_1E3F0 @0x1e3f0 的未换色地图和停顿后的 sub_2BEB0 都按绘制进度读取时钟。 */
    const bool round_status_refresh = round && round->step == FIELD_ALLY_STATUS && round->world_publish;
    const bool ai_action_frame = round && round->world_publish == FIELD_WORLD_AI_ACTION;
    const bool cursor_loop = original_field_cursor_loop(field);
    /* sub_264ff 的地震按战场时钟逐帧绘制。实测两次镜头取数之间经过一次中断。 */
    const bool raster_world = presenting && (rest || information || round_refresh || fall || experience || mp_popup || revival_saf || (effect_draw && !quake) || (terrain_palette &&
                              (cursor_loop || menu_restore || victory_field || player_focus || march_walk || resume_map ||
                               event_focus || round_status_refresh || ai_action_frame || loss_restore)));
    const bool timed_round_map = raster_world &&
        (round_refresh || round_status_refresh || ai_action_frame || player_focus || mp_popup || revival_saf || march_walk || event_focus);
    const bool timed_cursor = raster_world && cursor_loop;
    const bool timed_popup = raster_world && spell && spell->step == MAP_SPELL_POPUP;
    const bool timed_fade = raster_world && spell && spell->step == MAP_SPELL_FADE;
    const bool measured_player_field = stage == 0 && timed_cursor &&
        (field->frame.mode == FDPS_FIELD_FREE || field->frame.mode == FDPS_FIELD_SELECT_LANDING ||
         field->frame.mode == FDPS_FIELD_TARGET);
    const bool timed_menu_restore = raster_world && menu_restore;
    Uint64 raster_started = 0, raster_ready = 0;
    const bool command_menu_waiting = menu_waiting && command_menu;
    const Uint64 prev_menu_copy = field->menu_copy_ns;
    /* sub_15D00 @0x15ead 经 sub_161B0 播放收框音效，sub_14AB0 @0x14b3c 直接收框。 */
    const bool closing_sound = field->frame.mode == FDPS_FIELD_UNIT_MENU &&
                               field->menu_motion == FIELD_MENU_CLOSING && field->menu_step == 1;
    unsigned menu_gap_us = closing_sound ? 417u : 10u;
    /* sub_16130 @0x16177 / sub_161B0 @0x161f7：首关相邻的开收框帧约隔 27 µs。 */
    if (stage == 0 && field->frame.mode == FDPS_FIELD_UNIT_MENU && !menu_waiting) {
        menu_gap_us = menu_restore ? 15u : 27u;
        if (closing_sound) menu_gap_us = 433;
    }
    /* sub_15D00 @0x15eb5 在 sub_161B0 完成最后一次复制后立即恢复战场。 */
    Uint64 menu_draw = timed_menu || timed_menu_restore ?
        world_raster_start(prev_menu_copy ? prev_menu_copy + SDL_US_TO_NS(menu_gap_us) : field->menu_entry_ns) : 0;
    /* sub_16200 @0x16200 先更新地形色，再由 sub_15BE0 @0x15c19 单独等回扫。
     * MAP29 的 15 色写入超过两条扫描线，命令选中色实测在下一次回扫更新。 */
    bool terrain_written = false;
    Uint64 highlight_read = 0;
    if (command_menu_waiting && presenting) {
        terrain_written = terrain_palette &&
            cycle_terrain_palette(ui, &field->view, stage, true, &menu_draw);
        const Uint64 check = menu_draw + SDL_US_TO_NS(stage == 0 ? 4u : 0u);
        const Uint64 retrace = begin_field_retrace_at(field, check);
        highlight_read = SDL_max(check, retrace - field_retrace_duration_ns);
    }
    const Uint64 menu_clock = highlight_read ? raster_tick(field, highlight_read) : clock;
    const bool highlight_written = menu_waiting && advance_menu_palette(&ui->menu_palette, menu_clock);
    if (highlight_written) {
        uint8_t palette[VGA_PALETTE_SIZE];
        fdps_opening_scene_menu_palette(palette, ui->menu_palette.phase);
        set_dac_colors(&field->view, palette, 8, 8);
    }
    if (highlight_read) {
        if (terrain_written && field->frame.mode == FDPS_FIELD_SYSTEM_MENU)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field system menu DAC palette=%u terrain_us=%" PRIu64 " highlight_us=%" PRIu64,
                         ui->terrain_palette.phase, SDL_NS_TO_US(menu_draw), SDL_NS_TO_US(highlight_read));
        /* @0x15c2a 到 @0x162e0 写入 8 色并返回地图绘制。 */
        menu_draw = highlight_read + SDL_US_TO_NS(highlight_written ? 46u : 1u);
        wait_field_until(menu_draw);
        if (field->menu_motion == FIELD_MENU_WAITING)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field %s menu waiting choice=%u palette=%u draw_ns=%" PRIu64 " highlight=%u",
                         menu_name, field->frame.selected, ui->terrain_palette.phase, menu_draw,
                         ui->menu_palette.phase);
    }
    /* 系统菜单在 sub_15860 @0x15860 入口准备视口和图标坐标，实测约 39 µs 后于 @0x15973 开始画地图。 */
    if (timed_menu && field->frame.mode == FDPS_FIELD_SYSTEM_MENU) menu_draw += SDL_US_TO_NS(39);
    if (confirmation && (confirmation->step == FIELD_CONFIRM_OPEN || confirmation->step == FIELD_CONFIRM_CLOSE)) {
        const unsigned frame = confirmation->frame;
        const unsigned step = confirmation->step == FIELD_CONFIRM_OPEN || frame == FDPS_MESSAGE_SLIDE_STEPS ?
                              frame : FDPS_MESSAGE_SLIDE_STEPS - 1 - frame;
        const Uint64 started = world_raster_start(confirmation->next_draw_ns);
        uint8_t *pixels = field->view.framebuffer;
        if (confirmation->step == FIELD_CONFIRM_CLOSE && frame == FDPS_MESSAGE_SLIDE_STEPS)
            SDL_memcpy(pixels, confirmation->background, sizeof(confirmation->background));
        else if (!fdps_opening_scene_slide_message(field->scene, confirmation->background, step, pixels))
            return false;
        /* sub_205B0 @0x205b0 和 sub_20820 @0x20820 在每张开框或收框画面完成之后等回扫。 */
        if (presenting) {
            const Uint64 copied = wait_message_copy(field, started, step, confirmation->step == FIELD_CONFIRM_OPEN);
            if (world_copy) *world_copy = copied;
            if (confirmation->step == FIELD_CONFIRM_CLOSE && !frame)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS march first close blend start_us=%" PRIu64,
                             SDL_NS_TO_US(started));
        }
    } else if (frozen) {
        uint8_t *pixels = field->view.framebuffer;
        if (defeat->step == FIELD_LOSS_ANIMATE) {
            SDL_memcpy(pixels, defeat->background, sizeof(defeat->background));
            if (!fdps_opening_scene_field_saf(field->scene, &defeat->clip, defeat->frame, 0, 0, false, pixels, NULL))
                return false;
        } else if (defeat->step == FIELD_LOSS_FADE &&
                   !fdps_opening_scene_defeat_fade(field->scene, &defeat->clip, defeat->background, defeat->frame, pixels))
            return false;
    } else if (slide || loot_slide) {
        const unsigned frame = slide ? defeat->frame : reward->tick;
        const bool opening = slide ? defeat->step == FIELD_LOSS_OPEN : reward->phase == FIELD_REWARD_LOOT_OPEN;
        const unsigned step = opening || frame == FIELD_MESSAGE_SLIDE_FRAMES ? frame :
                                                                                FIELD_MESSAGE_SLIDE_FRAMES - 1 - frame;
        const Uint64 started = slide ? world_raster_start(defeat->dialogue_draw_ns) : reward->draw_ns;
        const uint8_t *background = slide ? defeat->background : reward->background;
        if (!opening && frame == FIELD_MESSAGE_SLIDE_FRAMES) {
            /* sub_20820 @0x20820 收框后先提交一帧原底图，再恢复战场调色。 */
            SDL_memcpy(field->view.framebuffer, background, VGA_W * VGA_H);
        } else if (!fdps_opening_scene_slide_message(field->scene, background, step, field->view.framebuffer))
            return false;
        if (presenting) {
            const Uint64 copied = wait_message_copy(field, started, step, opening);
            if (world_copy) *world_copy = copied;
        }
    } else if (banner) {
        if (!draw_field_banner(field, ui->session.active.snapshot.header.turn, presenting)) return false;
    } else if (!hold) {
        const bool loot_wait = reward->phase == FIELD_REWARD_LOOT_WAIT;
        const bool timed_loot_wait = loot_wait && reward->loot_message != FIELD_LOOT_REPLACE;
        const bool loss_blank = defeat && defeat->step == FIELD_LOSS_PAGE_BREAK;
        const bool loss_dialogue = defeat && (defeat->step == FIELD_LOSS_DIALOGUE || loss_blank);
        const bool timed_dialogue = timed_loot_wait || loss_dialogue;
        const bool field_dialogue = loot_wait || loss_dialogue;
        uint8_t *pixels = field->view.framebuffer;
        fdps_opening_frame_time time = {0};
        if (field_dialogue && !timed_dialogue) time = fdps_opening_scene_tick(field->scene, (unsigned)clock);
        else if (!field_dialogue && !confirmation_waiting && (!inventory || menu_waiting)) {
            fdps_field_view frame = field->frame;
            /* sub_288F0 @0x28c86 在浮字前清除三种异常。会话仍在法术结束时提交。 */
            if (spell && spell->step == MAP_SPELL_POPUP && spell->choice.id == 24)
                frame.cure_spell = &spell->choice;
            /* sub_12E50 @0x12ee8 恢复最初目标格的光标，两次出手期间都留在原格。 */
            if (short_attack && short_attack->phase != SHORT_ATTACK_REFRESH) {
                frame.mode = FDPS_FIELD_PHASE_CURSOR;
                frame.cursor_x = short_attack->cells[1].x * FDPS_TILE_PREVIEW_SIDE;
                frame.cursor_y = short_attack->cells[1].y * FDPS_TILE_PREVIEW_SIDE;
            }
            /* sub_15860 @0x15973 和 sub_2BEB0 @0x2bed0 都按当前视口绘制地形和单位。 */
            if (quake) {
                frame.camera_x += quake->dx;
                frame.camera_y += quake->dy;
            }
            const bool measured_round_refresh = stage == 0 && timed_round_map && (round_refresh || round_status_refresh);
            frame.measured_raster = player_focus || mp_popup || revival_saf || resume_map || experience || ai_action_frame || measured_player_field ||
                                    measured_round_refresh || (stage == 0 && (timed_menu || timed_menu_restore));
            /* sub_2C330 @0x2c330 的选区和 sub_1F340 @0x1f340 的浮字都重绘当前视口。 */
            if (stage == 27) {
                const bool boost_target = frame.mode == FDPS_FIELD_SPELL_TARGET && field->spell_ids[field->spell_slot] == 20;
                frame.measured_raster = mp_recovery || boost_target || (spell && (spell->choice.id == 20 || spell->choice.id == 21));
            }
            if (menu_restore) frame.mode = frame.mode == FDPS_FIELD_UNIT_MENU ? FDPS_FIELD_HUD : FDPS_FIELD_PHASE;
            time.clock = (unsigned)clock;
            Uint64 started = 0;
            if (timed_menu || timed_menu_restore) started = menu_draw;
            else if (presenting && fall) started = world_raster_start(fall->draw_ns);
            else if (timed_round_map || resume_map) started = world_raster_start(round->world_draw_ns);
            else if (timed_cursor) started = world_raster_start(field->cursor_draw_ns);
            else if (timed_popup) started = world_raster_start(spell->draw_ns);
            else if (timed_fade) started = spell->draw_ns;
            else if (presenting && experience) started = reward->draw_ns;
            else if (raster_world && rest) started = world_raster_start(field->rest_draw_ns);
            else if (raster_world) started = world_raster_start(loss_restore ? defeat->dialogue_draw_ns : 0);
            world_raster raster = {field, started};
            unsigned ready_us;
            const bool scheduled = timed_menu || timed_menu_restore || timed_round_map || timed_cursor || timed_popup ||
                                   timed_fade || information ||
                                   (raster_world && (fall || loss_restore || rest || resume_map || experience));
            if (timed_cursor && (frame.mode == FDPS_FIELD_TARGET || frame.mode == FDPS_FIELD_FREE ||
                                 frame.mode == FDPS_FIELD_SELECT_LANDING))
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field %s painting clock=%" PRIu64
                             " palette_before=%u start_ns=%" PRIu64,
                             frame.mode == FDPS_FIELD_TARGET ? "target" :
                             frame.mode == FDPS_FIELD_SELECT_LANDING ? "landing" : "free",
                             raster_tick(field, started), ui->terrain_palette.phase, started);
            if (!fdps_opening_scene_draw_field_timed(field->scene, &ui->session, &frame, &time,
                                                      scheduled ? sample_scheduled_raster :
                                                      raster_world ? sample_world_raster : sample_field_clock,
                                                      timed_menu || raster_world ? (void *)&raster : field,
                                                      &ready_us, pixels)) return false;
            if (timed_menu) {
                /* sub_15860 @0x15860 完成地图和命令图案后延时 2 ms，随后直接复制视口。 */
                field->menu_copy_ns = finish_world_copy(raster.started + SDL_US_TO_NS(ready_us + 2000u));
                if (world_copy) *world_copy = field->menu_copy_ns;
                if (field->menu_motion != FIELD_MENU_WAITING)
                    SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                                 "FDPS field %s menu copy phase=%s radius=%u start_us=%" PRIu64
                                 " copied_us=%" PRIu64,
                                 menu_name,
                                 field->menu_motion == FIELD_MENU_ACCEPT ? "confirm" :
                                 field->menu_motion == FIELD_MENU_CLOSING ? "close" : "open",
                                 frame.radius, SDL_NS_TO_US(raster.started), SDL_NS_TO_US(field->menu_copy_ns));
            }
            /* sub_2DCF0 @0x2dcf0 选敌信息栏读完小像时钟后继续绘制约 0.26 ms。
             * 首关的自动行动和收镜头及 sub_39770 的增援移镜不绘制地形栏。 */
            if (raster_world) {
                raster_started = raster.started;
                const bool measured_without_hud = revival_saf || (stage == 0 && (player_focus || ai_action_frame)) ||
                                                   final_arrival_focus(round);
                const bool measured_restore = stage == 0 && timed_menu_restore && frame.mode == FDPS_FIELD_HUD;
                const unsigned tail_us = explosion || mp_popup || measured_without_hud || measured_player_field ||
                                         measured_restore || measured_round_refresh || experience ? 0u : 260u;
                raster_ready = raster_started + SDL_US_TO_NS(SDL_max(ready_us, raster.raster_us) + tail_us);
                if (timed_fade)
                    SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                                 "FDPS map spell fade drawing frame=%u start_ns=%" PRIu64 " compose_us=%" PRIu64,
                                 spell->tick, raster_started, SDL_NS_TO_US(raster_ready - raster_started));
                /* sub_1E3F0 @0x1e427 先扫描回复资格再检查回扫。首关扫描 23 槽约用 0.48 ms。 */
                if (measured_round_refresh && round_refresh)
                    raster_ready += SDL_US_TO_NS(21u * ui->session.active.snapshot.header.actor_count);
            }
        }
        if (confirmation_waiting) {
            const fdps_field_view *frame = &field->frame;
            const fdps_opening_view view = {&ui->session.active, frame->camera_x, frame->camera_y,
                                            frame->cursor_x, frame->cursor_y, NULL};
            /* sub_17990 @0x17990 先换色，重绘地图和确认框后再等回扫写显存。 */
            world_raster raster = {field, world_raster_start(confirmation->next_draw_ns)};
            cycle_terrain_palette(ui, &field->view, stage, presenting, &raster.started);
            if (presenting)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS march confirmation raster palette=%u",
                             ui->terrain_palette.phase);
            unsigned ready_us;
            if (confirmation->message) {
                if (!fdps_opening_scene_draw_dialogue_timed(field->scene, view, (unsigned)raster_tick(field, raster.started),
                        (unsigned)confirmation->wait.tick, FDPS_OPENING_DIALOGUE_TEXT, sample_scheduled_raster,
                        &raster, &ready_us, pixels)) return false;
            } else if (!fdps_opening_scene_draw_confirmation(field->scene, view, (unsigned)confirmation->wait.tick,
                       confirmation->refused, sample_scheduled_raster, &raster, pixels, &ready_us)) return false;
            if (presenting) {
                const Uint64 ready = raster.started + SDL_US_TO_NS(ready_us);
                const Uint64 retrace = begin_field_retrace_at(field, ready);
                const Uint64 copied = finish_world_copy(retrace);
                if (world_copy) *world_copy = copied;
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS march confirmation copy palette=%u start_us=%" PRIu64 " copy_us=%" PRIu64
                             " choice_clock=%" PRIu64,
                             ui->terrain_palette.phase, SDL_NS_TO_US(raster.started), SDL_NS_TO_US(copied),
                             confirmation->wait.tick);
            }
        } else if (field_dialogue) {
            const fdps_field_view *frame = &field->frame;
            const fdps_opening_view view = {&ui->session.active, frame->camera_x, frame->camera_y,
                                            frame->cursor_x, frame->cursor_y, NULL};
            if (timed_dialogue) {
                /* sub_203D0 @0x203d0 按图层顺序取时，翻页箭头取上次提交后等到的时钟。 */
                const fdps_frame_wait *wait = loss_dialogue ? &defeat->dialogue_wait : &reward->wait;
                world_raster raster = {field, loss_dialogue ? world_raster_start(defeat->dialogue_draw_ns) :
                                                              reward->draw_ns};
                const unsigned draw_clock = (unsigned)raster_tick(field, raster.started);
                const fdps_opening_dialogue_frame page = loss_blank ? FDPS_OPENING_DIALOGUE_BLANK :
                                                                      FDPS_OPENING_DIALOGUE_TEXT;
                unsigned map_ready_us;
                if (!fdps_opening_scene_draw_dialogue_timed(field->scene, view, draw_clock,
                                                            (unsigned)wait->tick, page,
                                                            sample_scheduled_raster, &raster, &map_ready_us, pixels)) return false;
                if (presenting) {
                    /* sub_1FF60 @0x20100 等空框复制完成，再直接写入同一说话人的下一页。 */
                    const unsigned compose_us = loss_blank ? FIELD_DIALOGUE_BLANK_COMPOSE_US : FIELD_DIALOGUE_COMPOSE_US;
                    const Uint64 ready = raster.started + SDL_US_TO_NS(map_ready_us + compose_us);
                    const Uint64 copied = finish_world_copy(begin_field_retrace_at(field, ready));
                    if (world_copy) *world_copy = copied;
                }
            } else {
                time.clock = reward->clock;
                if (!fdps_opening_scene_draw_common_dialogue(field->scene, view, time, (int)reward->loot_refused, pixels))
                    return false;
            }
        }
        if (inventory) {
            field_inspection *inspect = field->inspection;
            if (inspect && field->menu_motion == FIELD_MENU_INSPECT_PAGE) {
                /* sub_16AA0 @0x16aa0 的翻页动画只覆写右侧资料区。 */
                fdps_opening_scene_inspect_transition(field->scene, inspect->previous, field->menu_step,
                                                      field->spell_first != 0, pixels);
            } else {
                fdps_inspect_portrait *portrait = inspect && !SDL_strcmp(inspect->node->op, "inspect_items") ?
                                                 &inspect->portrait : NULL;
                if (!fdps_opening_scene_draw_inventory(field->scene, field->panel_actor->icon_id, time.clock,
                                                       field->menu_step, menu_waiting, portrait, pixels)) return false;
                if (presenting && menu_waiting && portrait) {
                    if (portrait->step && ++portrait->step > FDPS_INSPECT_JUMP_STEPS) portrait->step = 0;
                    portrait->last_clock = time.clock;
                }
            }
        }
        if (presenting && field->frame.mode == FDPS_FIELD_SPELL_LIST && menu_waiting)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS spell list draw palette=%u actor_steps=%u",
                         ui->terrain_palette.phase, time.actor_steps);
        if (rest && !fdps_opening_scene_field_flash(field->scene, &field->frame, fdps_session_route_actor(&ui->session),
                                                    255, time.actor_steps, pixels)) return false;
        if (rest_count && !fdps_opening_scene_field_round_rest(field->scene, &field->frame,
                    ui->session.active.snapshot.actors, rest_slots, rest_count, time.actor_steps, pixels)) return false;
        if (cure && !quake && !draw_field_cure(ui, time.actor_steps, pixels)) return false;
        if (field->map_spell && !quake && !draw_field_map_spell(ui, time.actor_steps, pixels)) return false;
        if (short_attack && !draw_short_strike(ui, short_attack, presenting, pixels)) return false;
        if (timed_popup)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS spell popup step=%u actor_steps=%u start_ns=%" PRIu64,
                         spell->tick, time.actor_steps, raster_started);
        if (explosion) {
            const fdps_saved_unit *actors = ui->session.active.snapshot.actors;
            for (size_t i = 0; i < fall->count; ++i) {
                const fdps_saved_cell cell = actors[fall->slots[i]].cell;
                const int x = cell.x * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_x - 24;
                const int y = cell.y * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_y - 30;
                size_t tiles;
                if (!fdps_opening_scene_field_saf(field->scene, &fall->clip, fall->tick - FIELD_FALL_SPIN_TICKS,
                                                  x, y, true, pixels, &tiles)) return false;
                /* sub_1D6C0 @0x1d905 在回扫前逐个合成 EXPLO.SAF，常见四图块帧约 350 µs。 */
                if (presenting) raster_ready += SDL_US_TO_NS(10u + 85u * (Uint64)tiles);
            }
        }
        if (round && round->cue) {
            const fdps_saved_cell cell = revival ? revival->cell : ui->session.active.snapshot.actors[round->actor].cell;
            const int x = cell.x * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_x;
            const int y = cell.y * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_y;
            const fdps_saf *clip = &round->clips[revival || round->action == FIELD_AI_WITHDRAW ? FIELD_RECOVERY_SAF : FIELD_POISON_SAF];
            const unsigned ticks = 2u * clip->info.entries[FDPS_SAF_FRAMES];
            if (mp_popup) {
                if (!fdps_opening_scene_field_number(field->scene, x, y, round->amount, FIELD_HEAL_MP_DIGIT,
                                                     round->cue_tick, pixels))
                    return false;
            } else if (round->cue_tick < ticks) {
                if (!fdps_opening_scene_field_saf(field->scene, clip, round->cue_tick / 2, x - 48, y - 54,
                                                  true, pixels, NULL)) return false;
                /* sub_26E00 @0x26f34 先绘制视口，只在每个 SAF 帧的第一拍播放采样。 */
                if (presenting && revival_saf && !(round->cue_tick & 1u) &&
                    !play_field_saf_sample(ui, clip, round->cue_tick / 2, "MISC.VFS/POSION.SAF")) return false;
            } else if (!fdps_opening_scene_field_number(field->scene, x, y, round->amount, 0,
                                                          round->cue_tick - ticks, pixels))
                return false;
        }
        if (experience) {
            const fdps_saved_cell cell = ui->session.active.snapshot.actors[reward->actor].cell;
            const int x = cell.x * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_x;
            const int y = cell.y * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_y;
            if (!fdps_opening_scene_experience(field->scene, x, y, reward->amount, reward->tick, pixels)) return false;
            /* @0x1ded4 至 @0x1df3d：绘制 40×8 浮字后才检查回扫，实测约 0.49 ms。 */
            raster_ready += SDL_US_TO_NS(490);
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field experience draw step=%u clock=%u actors=%u tiles=%d",
                         reward->tick, time.clock, time.actor_steps & 15u, (int)time.alternate_tiles);
        } else if (reward->phase == FIELD_REWARD_LEVEL) {
            const uint8_t icon = ui->session.active.snapshot.actors[reward->actor].icon_id;
            if (!fdps_opening_scene_draw_level(field->scene, icon, reward->clock, pixels)) return false;
        }
        if (terrain_palette && !confirmation_waiting && !command_menu_waiting) {
            /* 用合成结束时点检查回扫，避免宿主等待唤醒晚于原版的短回扫窗口。 */
            if (presenting && field->frame.mode == FDPS_FIELD_SPELL_TARGET)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS spell target composed clock=%u palette_before=%u actor_steps=%u",
                             time.clock, ui->terrain_palette.phase, time.actor_steps);
            const Uint64 copied = prepare_world_copy(ui, &field->view, stage, presenting, raster_ready);
            if (world_copy) *world_copy = copied;
            if (resume_map)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field resume raster start_ns=%" PRIu64 " ready_ns=%" PRIu64
                             " copy_ns=%" PRIu64 " clock=%" PRIu64 " palette=%u actors=%u",
                             raster_started, raster_ready, copied, raster_tick(field, copied),
                             ui->terrain_palette.phase, time.actor_steps & 15u);
            else if (timed_round_map)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field round raster camera=(%d,%d) start_us=%" PRIu64
                             " ready_us=%" PRIu64 " copy_us=%" PRIu64
                             " actors=%u palette=%u palette_clock=%" PRIu64 " tiles=%d",
                             field->frame.camera_x, field->frame.camera_y, SDL_NS_TO_US(raster_started),
                             SDL_NS_TO_US(raster_ready), SDL_NS_TO_US(copied), time.actor_steps & 15u,
                             ui->terrain_palette.phase, ui->terrain_palette.clock, (int)time.alternate_tiles);
            else if (menu_restore)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field %s menu restore raster start_ns=%" PRIu64
                             " previous_copy_ns=%" PRIu64 " copied_ns=%" PRIu64 " ready_ns=%" PRIu64,
                             menu_name, raster_started, prev_menu_copy, copied, raster_ready);
        } else if ((rest || information || round_refresh || fall || experience || mp_popup || revival_saf || effect_draw) && presenting) {
            const Uint64 copied = finish_world_copy(begin_field_retrace_at(field, raster_ready));
            if (world_copy) *world_copy = copied;
            if (experience)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field experience raster frame=%u start_ns=%" PRIu64 " ready_ns=%" PRIu64
                             " copy_ns=%" PRIu64,
                             reward->tick, raster_started, raster_ready, copied);
            else if (round_refresh || rest)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field %s raster start_ns=%" PRIu64 " copy_ns=%" PRIu64,
                             rest ? "rest" : "round refresh", raster_started, copied);
        }
        if (fall && presenting && world_copy)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field collapse raster frame=%u start_us=%" PRIu64
                         " ready_us=%" PRIu64 " copy_us=%" PRIu64, fall->tick, SDL_NS_TO_US(raster_started),
                         SDL_NS_TO_US(raster_ready), SDL_NS_TO_US(*world_copy));
        if (field->frame.mode == FDPS_FIELD_FREE)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field draw clock=%u palette=%u actors=%u tiles=%d palette_clock=%" PRIu64
                         " start_ns=%" PRIu64 " ready_ns=%" PRIu64,
                         time.clock, ui->terrain_palette.phase, time.actor_steps & 15u, (int)time.alternate_tiles,
                         ui->terrain_palette.clock, raster_started, raster_ready);
        else if (field->frame.mode == FDPS_FIELD_TARGET || field->frame.mode == FDPS_FIELD_SELECT_LANDING ||
                 field->frame.mode == FDPS_FIELD_SPELL_TARGET)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field %s draw clock=%u palette=%u palette_clock=%" PRIu64
                         " actors=%u tiles=%d start_ns=%" PRIu64 " ready_ns=%" PRIu64 " actor_steps=%u",
                         field->frame.mode == FDPS_FIELD_TARGET ? "target" :
                         field->frame.mode == FDPS_FIELD_SPELL_TARGET ? "spell target" : "landing",
                         time.clock, ui->terrain_palette.phase, ui->terrain_palette.clock,
                         time.actor_steps & 15u, (int)time.alternate_tiles, raster_started, raster_ready, time.actor_steps);
        if (round && round->event_focus_tick)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field focus frame=%u clock=%u palette=%u actors=%u tiles=%d camera=(%d,%d)",
                         round->event_focus_tick, time.clock, ui->terrain_palette.phase, time.actor_steps & 15u,
                         (int)time.alternate_tiles, field->frame.camera_x, field->frame.camera_y);
        else if (player_focus)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field focus draw clock=%u palette=%u actors=%u tiles=%d",
                         time.clock, ui->terrain_palette.phase, time.actor_steps & 15u, (int)time.alternate_tiles);
    }
    return true;
}

static bool draw_original_field(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    field_fall *fall = field->fall;
    field_defeat *defeat = field->defeat;
    field_round *round = field->round;
    field_short_attack *short_attack = round && round->short_attack.bytes ? &round->short_attack : NULL;
    const fdps_field_mode mode = field->frame.mode;
    /* sub_2BAE0 @0x2bae0 和 sub_2B4F0 @0x2b4f0 的选格循环共用 sub_2BEB0 的等待时钟。 */
    const bool cursor_loop = original_field_cursor_loop(field);
    if (!cursor_loop) field->cursor_draw_ns = 0;
    const bool command_menu = original_command_menu(mode);
    const char *menu_name = field_menu_name(mode);
    const bool menu_restored = command_menu && field->menu_motion == FIELD_MENU_RESTORED;
    const bool ai_victory_frame = field->reward.phase == FIELD_REWARD_AI_VICTORY;
    const bool victory_presented = field->reward.phase == FIELD_REWARD_VICTORY_PRESENTED;
    const bool resume_background = round && round->step == FIELD_RESUME_BANNER && !round->cue;
    /* 行军和玩家回合收尾只在镜头移动或行走时提交，宿主重绘复用现有画面。 */
    const bool marching = round && round->step == FIELD_MARCH_ACTIONS && !round->failed;
    const bool event_focus = timed_event_focus(round);
    const bool mp_recovery = round && round->step == FIELD_PLAYER_MP_RECOVERY && !round->failed;
    const bool mp_popup = mp_recovery && round->cue;
    const bool player_focus = round && !round->failed &&
        (round->step == FIELD_PLAYER_FOCUS || (mp_recovery && !mp_popup));
    const fdps_field_revival *revival = round && !round->failed && round->action == FIELD_AI_REVIVAL ?
                                        fdps_session_field_revival(&ui->session) : NULL;
    const bool revival_saf = revival && revival->phase == FDPS_REVIVAL_SAF;
    const bool timed_revival = revival && revival->phase != FDPS_REVIVAL_FLASH;
    const bool timed_item_ray = round && !round->failed && round->action == FIELD_AI_ITEM_RAY && !round->item_ray_flash;
    const bool round_refresh = round && round->step == FIELD_ROUND_REFRESH;
    const bool ai_walking = round && mode == FDPS_FIELD_WALK && !round->failed;
    const bool ai_holds_field = round && (round->action == FIELD_AI_PLANNING || round->action == FIELD_AI_ATTACK_READY);
    field_reward *reward = &field->reward;
    const bool loot_wait = reward->phase == FIELD_REWARD_LOOT_WAIT && reward->loot_message != FIELD_LOOT_REPLACE;
    const bool loot_frame = loot_wait || reward->phase == FIELD_REWARD_LOOT_OPEN ||
                            reward->phase == FIELD_REWARD_LOOT_CLOSE || reward->phase == FIELD_REWARD_LOOT_TEXT;
    const bool experience = reward->phase == FIELD_REWARD_EXPERIENCE;
    field_confirmation *confirmation = field->confirmation;
    /* sub_15470 @0x15839 在行动返回后直接派发落点事件。
     * sub_16130、sub_16200 和 sub_161B0 只在命令推进时绘制，窗口重绘复用已提交的帧。 */
    const bool arrival_ready = field->landing_actor && !field_action_presenting(field);
    const bool frame_due = fall ? !fall->published : !arrival_ready && field->rest != FIELD_REST_HOLD &&
                           !menu_restored && !victory_presented && !ai_holds_field &&
                           (!field->cure || !field->cure->published) &&
                           (!field->map_spell || !field->map_spell->published) &&
                           (!short_attack || !short_attack->published) &&
                           (!(loot_frame || experience) || !reward->published) &&
                           (!defeat || !defeat->published) &&
                           (!ai_victory_frame || (round && round->world_publish)) &&
                           (!(marching || event_focus || player_focus || mp_popup || timed_revival || timed_item_ray || ai_walking || round_refresh) ||
                            round->world_publish) &&
                           (!confirmation || !confirmation->published) &&
                           (!field->inspection || field->menu_motion != FIELD_MENU_WAITING || now >= field->next_frame) &&
                           (mode != FDPS_FIELD_INFORMATION || !field->information_published) &&
                           (!resume_background || (!field->next_frame && SDL_MS_TO_NS(now) >= round->world_draw_ns)) &&
                           (!command_menu || field->menu_frame_pending) &&
                           (!cursor_loop || now >= field->next_frame);
    if (frame_due && mode == FDPS_FIELD_FREE) {
        /* sub_2BAE0 @0x2bae0 每轮按光标位置调整镜头留边，即使没有收到新按键。 */
        const fdps_resume_state *state = &ui->session.active;
        fdps_field_follow_cursor(&state->layers[0], state->snapshot.header.cursor,
                                 &field->frame.camera_x, &field->frame.camera_y);
        sync_field_camera(ui);
    }
    fdps_opening_motion *focus = &field->target_focus;
    const bool target_focus = frame_due && focus->view.scene && fdps_opening_motion_next(focus, mode != FDPS_FIELD_PHASE);
    if (target_focus) {
        field->frame.cursor_x = focus->view.cursor_x;
        field->frame.cursor_y = focus->view.cursor_y;
        field->frame.camera_x = focus->view.camera_x;
        field->frame.camera_y = focus->view.camera_y;
        sync_field_camera(ui);
    }
    unsigned rest_slots[FDPS_SAVE_ACTOR_CAPACITY];
    const size_t rest_count = frame_due && round_refresh ? fdps_session_field_round_rest_slots(&ui->session, rest_slots) : 0;
    Uint64 world_copy = 0;
    if (frame_due && field->map_spell && field->map_spell->step == MAP_SPELL_FLASH) {
        /* sub_29100 @0x29100 先改 DAC。原来留在显存的小像立即换色，随后 sub_2BEB0 才复制下一张地图。 */
        const field_map_spell *spell = field->map_spell;
        for (unsigned i = 0; i < 3; ++i)
            field->view.dac[i] = (spell->tick & 1u) ? 0 : fd2_pal_expand6(spell_flash_dac[i][spell->choice.id]);
        fd_vga_core_upload(&field->view);
        if (fd_vga_core_output_error(&field->view) != 0) return false;
    }
    if (frame_due && field->map_spell && field->map_spell->step == MAP_SPELL_FADE) {
        field_map_spell *spell = field->map_spell;
        const unsigned light = (spell->intro.steps - spell->tick) * spell->intro.shade_step;
        /* sub_28610 @0x288ce 写完 DAC 约需 1.73 ms，首拍含闪白和清显存共 4.88 ms。
         * @0x288d6 启动地图重绘，显存复制前仍用新色值扫描旧视口。 */
        spell->draw_ns = world_raster_start(spell->draw_ns) + SDL_US_TO_NS(spell->tick ? 1730u : 4877u);
        if (fd_vga_core_palette_add(&field->view, 0, 255, (int32_t)light) != 0) return false;
        wait_field_until(spell->draw_ns);
        fd_vga_core_upload(&field->view);
        if (fd_vga_core_output_error(&field->view) != 0) return false;
    }
    if (frame_due && short_attack &&
        (short_attack->phase == SHORT_ATTACK_STATUS || short_attack->phase == SHORT_ATTACK_CRITICAL)) {
        const bool white = short_attack->phase == SHORT_ATTACK_CRITICAL;
        if (short_attack->frame & 1u) SDL_memcpy(field->view.dac, short_attack->base_dac, VGA_PALETTE_SIZE);
        else {
            for (unsigned i = 0; i < VGA_PALETTE_SIZE; ++i)
                field->view.dac[i] = white || i % 3 == 1 ? 255 : 0;
        }
    } else if (frame_due && short_attack && short_attack->phase == SHORT_ATTACK_HP) {
        draw_short_bar(field, short_attack, 1u - (unsigned)short_attack->step,
                       short_attack->width, field->view.framebuffer);
    } else if (frame_due && !compose_original_field(ui, now, true, &world_copy, rest_slots, rest_count)) return false;
    if (frame_due && command_menu) field->menu_frame_pending = false;
    if (rest_count) fdps_session_apply_field_round_rest(&ui->session, rest_slots, rest_count);
    /* sub_2BEB0 @0x2bf35 在原版显存复制完成后取时，不等待宿主窗口合成。 */
    const Uint64 copied_ns = world_copy ? world_copy : SDL_GetTicksNS();
    if (frame_due && field->map_spell && field->map_spell->step == MAP_SPELL_FADE) {
        const field_map_spell *spell = field->map_spell;
        const uint8_t *lava = field->view.dac + 240u * 3u;
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS map spell fade frame=%u copied=%d clock=%" PRIu64 " last=%" PRIu64
                     " palette=%u copy_ns=%" PRIu64 " terrain240=(%u,%u,%u)",
                     spell->tick, world_copy != 0, raster_tick(field, copied_ns), ui->terrain_palette.clock,
                     ui->terrain_palette.phase, copied_ns, lava[0], lava[1], lava[2]);
    }
    const Uint64 copied = SDL_NS_TO_MS(copied_ns);
    const bool first_battle = ui->session.active.snapshot.header.stage == 0;
    const bool input_raster = first_battle && (cursor_loop || mode == FDPS_FIELD_UNIT_MENU || round_refresh ||
                             (round && round->step == FIELD_ALLY_STATUS && round->world_publish));
    const unsigned stage = ui->session.active.snapshot.header.stage;
    const bool terrain_raster = mode == FDPS_FIELD_FREE && (stage == 22 || stage == 25 || stage == 29);
    const bool loss_animation_start = defeat && ui->session.field_event_defeat &&
        defeat->step == FIELD_LOSS_ANIMATE && defeat->frame == 1;
    if (frame_due && SDL_GetLogPriority(SDL_LOG_CATEGORY_APPLICATION) <= SDL_LOG_PRIORITY_TRACE &&
        ((confirmation && confirmation->step == FIELD_CONFIRM_WAIT) || (round && round->event_focus_tick) || player_focus ||
         rest_count || input_raster || terrain_raster || loss_animation_start)) {
        const char *kind = rest_count ? "round-rest" : confirmation ? "confirmation" : player_focus ? "player-focus" :
                           loss_animation_start ? "loss-first" : input_raster ? "first-battle" :
                           terrain_raster ? "free-field" : "event-focus";
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS field scanout %s palette=%u camera=(%d,%d) indices=%08" PRIx32 " colors=%08" PRIx32
                     " copy_ns=%" PRIu64 " time_ns=%" PRIu64 " counter=%" PRIu64,
                     kind, ui->terrain_palette.phase, field->frame.camera_x, field->frame.camera_y,
                     SDL_crc32(0, field->view.framebuffer, sizeof(field->view.framebuffer)),
                     SDL_crc32(0, field->view.dac, sizeof(field->view.dac)), copied_ns,
                     SDL_GetTicksNS(), SDL_GetPerformanceCounter());
    }
    const Uint64 first_field_counter = frame_due && mode == FDPS_FIELD_FREE && !field->next_frame &&
        SDL_GetLogPriority(SDL_LOG_CATEGORY_APPLICATION) <= SDL_LOG_PRIORITY_TRACE ? SDL_GetPerformanceCounter() : 0;
    fd_vga_core_upload(&field->view);
    if (fd_vga_core_output_error(&field->view) != 0) return false;
    if (frame_due && short_attack) {
        short_attack->published = true;
        if (short_attack->phase == SHORT_ATTACK_HP) {
            const Uint64 ready = copied_ns + animation_duration(field, SDL_MS_TO_NS(SHORT_BAR_DELAY_MS));
            field->next_motion = field_wait_ms(ready, true);
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS short attack HP side=%u width=%u",
                         (unsigned)short_attack->step, short_attack->width);
        } else if (short_attack->phase == SHORT_ATTACK_STATUS || short_attack->phase == SHORT_ATTACK_CRITICAL) {
            const Uint64 delay = SDL_MS_TO_NS(short_attack->frame & 1u ? 40 : 20);
            field->next_motion = field_wait_ms(copied_ns + animation_duration(field, delay), true);
        } else {
            const bool wait = short_attack->phase != SHORT_ATTACK_INTRO || short_attack->frame < FDPS_SHORT_BAR_INTRO;
            const Uint64 ready = wait ? field_present_ready(field, &short_attack->wait, copied_ns) : copied_ns;
            field->next_motion = field_wait_ms(ready, short_attack->wait.pending);
            if (short_attack->phase == SHORT_ATTACK_SAF)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS short attack SAF side=%u frame=%u",
                             (unsigned)short_attack->step, short_attack->frame);
            else if (short_attack->phase == SHORT_ATTACK_INTRO)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS short attack intro frame=%u", short_attack->frame);
        }
    }
    if (frame_due && mode == FDPS_FIELD_INFORMATION) {
        field->information_published = true;
        const Uint64 ready = field_present_ready(field, &field->information_wait, copied_ns);
        field->next_motion = field_wait_ms(ready, field->information_wait.pending);
    }
    if (frame_due && field->cure) {
        /* sub_26E00 @0x26f90 每次复制后才等时钟，当前帧复制两次才推进 SAF。 */
        field_cure *cure = field->cure;
        cure->published = true;
        if (!cure->holding) {
            /* 地震的 sub_2BEB0 @0x2bf35 沿用整个战场的时钟，普通 SAF 使用演出的独立时钟。 */
            fdps_frame_wait *wait = cure->quake.phase == FDPS_QUAKE_DRAW ? &field->world_wait : &cure->wait;
            const Uint64 ready = field_present_ready(field, wait, copied_ns);
            field->next_motion = field_wait_ms(ready, wait->pending);
        }
    }
    if (frame_due && field->map_spell) {
        /* sub_26E00 @0x26f8a 复制视口后检查游戏时钟，每个 SAF 帧提交两次。 */
        field_map_spell *spell = field->map_spell;
        spell->published = true;
        if (spell->step != MAP_SPELL_HOLD) {
            /* sub_29100 的八次闪光与随后的震屏都调用 sub_2BEB0，沿用上一次地图刷新的时钟。 */
            fdps_frame_wait *wait = spell->step == MAP_SPELL_FLASH || spell->step == MAP_SPELL_INTRO || spell->step == MAP_SPELL_FADE ?
                                    &field->world_wait : &spell->wait;
            const Uint64 ready = field_present_ready(field, wait, copied_ns);
            field->next_motion = field_wait_ms(ready, wait->pending);
            /* sub_222C0 @0x223ea、sub_28610 @0x288d6、sub_1F340 @0x1f4e1 从完成等待继续下一帧。 */
            spell->draw_ns = ready;
        }
        if (spell->step == MAP_SPELL_SAF)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS map spell SAF id=%u frame=%u pass=%u clock=%" PRIu64 " palette=%u",
                         spell->choice.id, spell->tick / 2, spell->tick % 2, raster_tick(field, copied_ns), ui->terrain_palette.phase);
    }
    /* 等待中的宿主重绘复用已提交的帧。 */
    if (!frame_due) return true;
    if (revival_saf) {
        /* sub_26E00 @0x26f8a 在复制视口后比较本段上一拍的时钟，不推进地形色。 */
        const Uint64 ready = field_present_ready(field, &round->revival_wait, copied_ns);
        round->world_draw_ns = ready;
        field->next_motion = field_wait_ms(ready, round->revival_wait.pending);
        round->world_publish = FIELD_WORLD_IDLE;
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS field revival SAF unit=%u frame=%u pass=%u clock=%" PRIu64 " palette=%u",
                     revival->target, round->cue_tick / 2, round->cue_tick & 1u,
                     raster_tick(field, copied_ns), ui->terrain_palette.phase);
    }
    if (mp_popup) {
        /* sub_1F340 @0x1f4c6：浮字用独立时钟，最后一帧等拍后停留 500 ms。 */
        const Uint64 ready = field_present_ready(field, &round->mp_recovery_wait, copied_ns);
        const bool last = round->cue_tick + 1 == FIELD_ROUND_NUMBER_TICKS;
        round->world_draw_ns = ready + (last ? SDL_MS_TO_NS(500) : 0);
        field->next_motion = field_wait_ms(round->world_draw_ns, round->mp_recovery_wait.pending);
        round->world_publish = FIELD_WORLD_IDLE;
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS field round MP popup unit=%u frame=%u palette=%u camera=(%d,%d) clock=%" PRIu64,
                     round->actor, round->cue_tick, ui->terrain_palette.phase, field->frame.camera_x, field->frame.camera_y,
                     raster_tick(field, copied_ns));
    }
    if (field->rest == FIELD_REST_DRAW) {
        /* sub_120D0 @0x120d0 复制闪白画面，播放 REST.WAV 并等待 40 ms 后才写 HP。 */
        field->rest = FIELD_REST_HOLD;
        play_field_sfx(ui, "REST.WAV", "rest");
        field->rest_draw_ns = copied_ns + SDL_MS_TO_NS(GAME_TICK_MS);
        field->next_motion = field_wait_ms(field->rest_draw_ns, true);
        const fdps_saved_unit *actor = fdps_session_route_actor(&ui->session);
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field rest displayed HP=%u copied=%" PRIu64
                     " due=%" PRIu64 " resume_ns=%" PRIu64,
                     (unsigned)fdps_save_unit_hp(actor), copied, field->next_motion, field->rest_draw_ns);
    }
    if (command_menu && field->menu_motion == FIELD_MENU_ACCEPT) {
        /* sub_16200 @0x16200 在返回按键结果前仍会提交最后一帧完整菜单。 */
        field->menu_motion = FIELD_MENU_CLOSING;
        field->menu_step = 0;
        field->next_motion = copied;
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field %s menu accepted", menu_name);
    }
    if (loot_frame) {
        reward->published = true;
        const Uint64 ready_ns = loot_wait ? field_present_ready(field, &reward->wait, copied_ns) : copied_ns;
        field->next_motion = field_wait_ms(ready_ns, loot_wait && reward->wait.pending);
        /* 与战败对白共用 sub_203D0 的提交节拍，窗口上传耗时不累加到下一幅。 */
        const unsigned extra_us = reward->phase == FIELD_REWARD_LOOT_TEXT ? 510u : 15u;
        reward->draw_ns = ready_ns + SDL_US_TO_NS(extra_us);
        const char *step = loot_wait ? "wait" : reward->phase == FIELD_REWARD_LOOT_OPEN ? "open" :
                           reward->phase == FIELD_REWARD_LOOT_CLOSE ? "close" : "text";
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field loot frame %s=%u copied=%" PRIu64 " due=%" PRIu64,
                     step, reward->tick, copied, field->next_motion);
    }
    if (experience) {
        /* sub_1DD30 @0x1df8c 在复制浮字视口后才比较本段上一拍的计数。 */
        reward->published = true;
        const Uint64 ready_ns = field_present_ready(field, &reward->wait, copied_ns);
        field->next_motion = field_wait_ms(ready_ns, reward->wait.pending);
        /* @0x1df94 至下一次 @0x1decf：释放本帧并分配下帧视口约需 15 µs。 */
        reward->draw_ns = ready_ns + SDL_US_TO_NS(15);
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS field experience frame=%u game_tick=%" PRIu64 " ready_ns=%" PRIu64 " wait=%u",
                     reward->tick, raster_tick(field, copied_ns), ready_ns, (unsigned)reward->wait.pending);
    }
    if (defeat) defeat->published = true;
    if (defeat && defeat->step < FIELD_LOSS_RESTORE) {
        if (defeat->step == FIELD_LOSS_PAGE_BREAK)
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field defeat clears dialogue page");
        const Uint64 ready_ns = defeat->step == FIELD_LOSS_DIALOGUE ?
                                field_present_ready(field, &defeat->dialogue_wait, copied_ns) : copied_ns;
        field->next_motion = field_wait_ms(ready_ns, defeat->step == FIELD_LOSS_DIALOGUE && defeat->dialogue_wait.pending);
        unsigned extra_us = defeat->step == FIELD_LOSS_TEXT ? 510u : 15u;
        if (defeat->step == FIELD_LOSS_CLOSE && defeat->frame == FIELD_MESSAGE_SLIDE_FRAMES) {
            /* @0x20a37 到 @0x2be8c：释放收框缓冲区，返回战场循环后重新绘图。 */
            extra_us = 158u;
        }
        defeat->dialogue_draw_ns = ready_ns + SDL_US_TO_NS(extra_us);
    }
    const bool round_frame = round && round->world_publish && !round_refresh;
    /* sub_2BAE0 @0x2be8c 在返回战败结果前完成最后一帧的等待。 */
    const bool loss_frame = field->defeat && field->defeat->step == FIELD_LOSS_RESTORE;
    const bool victory_frame = field->reward.phase == FIELD_REWARD_VICTORY;
    const bool menu_restore = command_menu && field->menu_motion == FIELD_MENU_RESTORE;
    Uint64 next_frame = next_field_tick_ms(field, now);
    /* sub_16200 @0x16200 在开放的命令菜单中，上一帧复制完成便开始读键和下一帧换色。 */
    if (command_menu && field->menu_motion == FIELD_MENU_WAITING) next_frame = copied;
    if (confirmation) {
        confirmation->published = true;
        if (confirmation->step == FIELD_CONFIRM_WAIT) {
            /* sub_17990 @0x17990 用自己的时钟等答复。 */
            const Uint64 ready_ns = field_present_ready(field, &confirmation->wait, copied_ns);
            field->next_motion = field_wait_ms(ready_ns, confirmation->wait.pending);
            /* 原版 @0x17a1d 从上次复制完成约 10 µs 后开始新的换色。 */
            confirmation->next_draw_ns = SDL_max(copied_ns + SDL_US_TO_NS(10), ready_ns);
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS march confirmation drawn game_tick=%" PRIu64 " palette=%u palette_tick=%" PRIu64,
                         raster_tick(field, copied_ns), ui->terrain_palette.phase, ui->terrain_palette.clock);
        } else if (confirmation->step == FIELD_CONFIRM_OPEN || confirmation->step == FIELD_CONFIRM_CLOSE) {
            confirmation->next_draw_ns = world_copy;
            field->next_motion = copied;
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS march panel %s frame=%u copied_us=%" PRIu64,
                         confirmation->step == FIELD_CONFIRM_OPEN ? "open" : "close", confirmation->frame, SDL_NS_TO_US(world_copy));
        }
    }
    /* sub_1E3F0 @0x1e559 在提交后调用 Watcom __delay(40)。首关无回复时到下次起笔实测约 39.44 ms。 */
    if (round_refresh) {
        /* sub_1E3F0 @0x1e551 在同一帧完成后为所有回复单位播放一次 REST.WAV。 */
        if (rest_count) {
            play_field_sfx(ui, "REST.WAV", "round rest");
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field round rest units=%zu", rest_count);
        }
        round->world_publish = FIELD_WORLD_IDLE;
        const Uint64 hold_us = first_battle && !rest_count ? FIELD_ROUND_NO_REST_US : 1000u * GAME_TICK_MS;
        round->world_draw_ns = copied_ns + SDL_US_TO_NS(hold_us);
        field->next_motion = field_wait_ms(round->world_draw_ns, true);
    }
    if (cursor_loop || round_frame || resume_background || loss_frame || victory_frame || menu_restore || fall) {
        const Uint64 presented = SDL_GetTicks();
        /* sub_1D6C0 @0x1d6c0 转身沿用 sub_2BEB0 的等待时钟，爆炸使用本段时钟。 */
        fdps_frame_wait *wait = fall && fall->tick >= FIELD_FALL_SPIN_TICKS ? &fall->wait : &field->world_wait;
        const Uint64 ready_ns = field_present_ready(field, wait, copied_ns);
        const Uint64 ready = field_wait_ms(ready_ns, wait->pending);
        if (fall) {
            fall->published = true;
            field->next_motion = ready;
            /* sub_1D6C0 @0x1d7ba 在转向之间约需 17 µs，首帧爆炸前读取归档，下一帧直接开始。 */
            unsigned next_draw_us = 1;
            if (fall->tick < FIELD_FALL_SPIN_TICKS)
                next_draw_us = fall->tick + 1 == FIELD_FALL_SPIN_TICKS ? 43u : 17u;
            fall->draw_ns = ready_ns + SDL_US_TO_NS(next_draw_us);
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field collapse frame=%u clock=%" PRIu64 " palette=%u",
                         fall->tick, raster_tick(field, copied_ns), ui->terrain_palette.phase);
        } else if (round_frame) {
            const Uint64 clock = raster_tick(field, copied_ns);
            const unsigned waited = wait->pending;
            const bool ai_action_frame = round->world_publish == FIELD_WORLD_AI_ACTION;
            round->world_publish = FIELD_WORLD_IDLE;
            /* sub_2BEB0 @0x2bf35 回合刷新及移动镜头时只等游戏时钟变化。 */
            field->next_motion = marching || event_focus || player_focus || ai_victory_frame || ai_action_frame ||
                                 round->step == FIELD_ALLY_STATUS ? ready : SDL_max(ready, presented + FIELD_RETRACE_MS);
            /* sub_2D360 @0x2d360 行军与 sub_2D7C0 @0x2d7c0 移镜头沿用复制结束的时刻，
             * sub_38B60 @0x38c12、@0x38c76 的落点停镜也连续使用同一绘制时钟。 */
            if (ai_action_frame || player_focus || marching || event_focus || round->step == FIELD_ALLY_STATUS)
                round->world_draw_ns = ready_ns + next_world_draw_delay(round);
            if (marching)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS march frame actor=%u substep=%u game_tick=%" PRIu64
                             " waited=%u next_tick=%" PRIu64 " palette=%u palette_tick=%" PRIu64,
                             round->actor, field->frame.substep, clock, waited, raster_tick(field, ready_ns),
                             ui->terrain_palette.phase, ui->terrain_palette.clock);
            else if (ai_victory_frame)
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field AI final frame palette=%u clock=%" PRIu64 " wait=%u",
                             ui->terrain_palette.phase, clock, waited);
            else if (player_focus)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field round focus camera=(%d,%d) cursor=(%d,%d) clock=%" PRIu64 " wait=%u",
                             field->frame.camera_x, field->frame.camera_y, field->frame.cursor_x, field->frame.cursor_y,
                             clock, waited);
            else if (round->step == FIELD_ALLY_STATUS)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field round refreshed clock=%" PRIu64 " palette=%u wait=%u",
                             clock, ui->terrain_palette.phase, waited);
            else if (ai_action_frame)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field AI map copy mode=%d substep=%u clock=%" PRIu64 " wait=%u next_tick=%" PRIu64,
                             (int)mode, field->frame.substep, clock, waited, raster_tick(field, ready_ns));
            else
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field return frame game_tick=%" PRIu64 " waited=%u next_tick=%" PRIu64,
                             clock, waited, field_tick(field, field->next_motion));
        } else if (menu_restore) {
            field->menu_motion = FIELD_MENU_RESTORED;
            field->menu_copy_ns = ready_ns;
            field->next_motion = ready;
            next_frame = ready;
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field %s menu restored clock=%" PRIu64
                         " palette=%u copied_ns=%" PRIu64 " ready_ms=%" PRIu64,
                         menu_name, raster_tick(field, copied_ns), ui->terrain_palette.phase, world_copy, ready);
        } else if (victory_frame) {
            /* sub_2BAE0 @0x2be8c 的最后一帧保留至 sub_22410 的首次换色。窗口须呈现该帧再淡出。 */
            field->reward.phase = FIELD_REWARD_VICTORY_PRESENTED;
            field->reward.draw_ns = ready_ns;
            field->next_motion = SDL_max(ready, presented + visible_retrace_ms(ui->window));
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field victory frame presented clock=%" PRIu64 " palette=%u wait=%u copy_ns=%" PRIu64
                         " ready_ns=%" PRIu64,
                         raster_tick(field, copied_ns), ui->terrain_palette.phase, (unsigned)wait->pending,
                         copied_ns, ready_ns);
        } else if (resume_background) {
            /* sub_23E20 @0x241b5 先复制战场，再调用 sub_1EB00。
             * 首关从复制结束到 @0x1ebb6 实测约 42.2 ms，包含读 SAF 与复制底图。 */
            if (timed_resume_background(round)) {
                round->banner_draw_ns = ready_ns + SDL_US_TO_NS(FIELD_BANNER_PREPARE_US);
                field->next_motion = SDL_NS_TO_MS(round->banner_draw_ns + SDL_NS_PER_MS - 1);
            } else {
                field->next_motion = SDL_max(ready, presented + visible_retrace_ms(ui->window));
            }
        } else if (loss_frame) {
            /* sub_2A960 @0x2a998 从显存保留这次提交的底图，供整段战败演出使用。 */
            SDL_memcpy(defeat->background, field->view.framebuffer, sizeof(defeat->background));
            field->next_motion = ready;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field defeat background clock=%" PRIu64
                         " palette=%u wait=%u", raster_tick(field, copied_ns), ui->terrain_palette.phase,
                         (unsigned)wait->pending);
        } else {
            next_frame = ready;
            /* sub_2BAE0 @0x2be91 和 sub_2B4F0 @0x2b5d5 返回战场循环后先检查按键。
             * 首关未等时钟时，从复制完成到再次起笔约 18 µs。等待计时中断后还要完成中断返回。 */
            unsigned poll_us = 0;
            if (first_battle && mode == FDPS_FIELD_FREE) poll_us = wait->pending ? 28u : 18u;
            else if (mode == FDPS_FIELD_TARGET || (first_battle && mode == FDPS_FIELD_SELECT_LANDING)) poll_us = 19;
            if (cursor_loop && !target_focus) poll_us += scene_cd_poll_delay(ui, ready_ns);
            field->cursor_draw_ns = ready_ns + SDL_US_TO_NS(poll_us);
            if (target_focus)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field target focus step=%d/%d cursor=(%d,%d) copy_ns=%" PRIu64 " ready_ns=%" PRIu64,
                             focus->step, focus->steps, field->frame.cursor_x, field->frame.cursor_y, copied_ns, ready_ns);
            if ((mode == FDPS_FIELD_TARGET || mode == FDPS_FIELD_SPELL_TARGET || mode == FDPS_FIELD_ITEM_TARGET) &&
                field->target_confirm == FIELD_TARGET_CONFIRM_DRAW) {
                field->target_confirm = FIELD_TARGET_CONFIRM_WAIT;
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field target confirmation frame copy_ns=%" PRIu64
                             " ready_ns=%" PRIu64 " palette=%u", copied_ns, ready_ns, ui->terrain_palette.phase);
            }
        }
    }
    if (!field->next_frame && (!field->round || field->round->step != FIELD_RESUME_BANNER)) {
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS first field ready clock=%" PRIu64, field_tick(field, now));
        if (first_field_counter)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS first field copy palette=%u camera=(%d,%d) indices=%08" PRIx32 " copy_ns=%" PRIu64
                         " counter=%" PRIu64,
                         ui->terrain_palette.phase, field->frame.camera_x, field->frame.camera_y,
                         SDL_crc32(0, field->view.framebuffer, sizeof(field->view.framebuffer)), copied_ns,
                         first_field_counter);
    }
    field->next_frame = next_frame;
    return true;
}

static bool draw(setup *ui, Uint64 now) {
    const bool title_page = ui->page == DESKTOP_TITLE;
    const bool field_page = original_field_active(ui);
    const bool duel_page = ui->phase && ui->phase->duel;
    const bool native_size = title_page || ui->page == DESKTOP_OPENING || ui->village ||
                             ui->ending ||
                             field_page || duel_page || ui->disc_prompt;
#ifdef FD2_MOBILE
    /* 原版画面使用虚拟按键，宿主菜单使用 SDL 点按坐标。 */
    if (ui->input.touch_keys != native_size) ui->input.touching = false;
    ui->input.touch_keys = native_size;
#endif
    if (ui->title && ui->title->sized != native_size) {
        int width = native_size ? VGA_W : WIDTH;
        int height = native_size ? logical_height(ui->settings) : HEIGHT;
        int scale = native_size ? ui->settings->window_scale : 1;
        SDL_RendererLogicalPresentation mode = native_size ? scale_mode(ui->settings) : SDL_LOGICAL_PRESENTATION_LETTERBOX;
        if (!SDL_SetRenderLogicalPresentation(ui->renderer, width, height, mode) ||
            (!(SDL_GetWindowFlags(ui->window) & SDL_WINDOW_FULLSCREEN) &&
             !SDL_SetWindowSize(ui->window, scale * width, scale * height))) return false;
        ui->title->sized = native_size;
    }
    if (title_page) return draw_original_title(ui->title);
    if (ui->page == DESKTOP_OPENING) {
        original_opening *opening = ui->opening;
        const Uint64 copied_ns = SDL_GetTicksNS();
        fd_vga_core_upload(&opening->view);
        if (fd_vga_core_output_error(&opening->view) != 0) return false;
        if (opening->output == OPENING_OUTPUT_WORLD) {
            opening->next_tick_ns = field_present_ready(&ui->field, &ui->field.world_wait, opening->copy_ns);
        } else if (opening->output == OPENING_OUTPUT_SCRIPT) {
            /* sub_203D0 @0x203d0、sub_222C0 @0x222c0 和 sub_1BA40 @0x1ba40 先提交显存，再等游戏时钟。 */
            const bool dialogue = opening->step.kind == FDPS_OPENING_DIALOGUE;
            if (dialogue && opening->dialogue_step == OPENING_WAIT_PAGE) --opening->dialogue_frames_left;
            const Uint64 script_copy = dialogue || opening->step.kind == FDPS_OPENING_ANIMATION ||
                                       opening->step.kind == FDPS_OPENING_DAMAGE_NUMBER || opening->step.kind == FDPS_OPENING_EXPLOSION ?
                                       opening->copy_ns : copied_ns;
            opening->next_tick_ns = field_present_ready(&ui->field, &opening->script_wait, script_copy);
            if (dialogue && opening->dialogue_step == OPENING_FIRST_CHOICE) {
                /* sub_17990 @0x17c11 在首帧复制和等待后才读取选项输入。 */
                opening->dialogue_step = OPENING_WAIT_CHOICE;
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS opening choice first frame copied tick=%" PRIu64,
                             raster_tick(&ui->field, script_copy));
            }
        } else if (opening->output == OPENING_OUTPUT_TEXT) {
            /* sub_203D0 @0x203d0 捕获已写好的对白后开始地图绘制。 */
            opening->next_tick_ns = opening->copy_ns;
        }
        opening->output = OPENING_OUTPUT_IDLE;
        return true;
    }
    if (ui->village) {
        fd_vga_core_upload(&ui->village->view);
        return fd_vga_core_output_error(&ui->village->view) == 0;
    }
    if (ui->disc_prompt) {
        fd_vga_core_upload(&ui->field.view);
        if (fd_vga_core_output_error(&ui->field.view) != 0) return false;
        if (ui->disc_prompt->step == DISC_PROMPT_BACKGROUND) {
            ui->disc_prompt->step = DISC_PROMPT_BANNER;
            const Uint64 ready = field_present_ready(&ui->field, &ui->field.world_wait, SDL_GetTicksNS());
            ui->field.next_motion = field_wait_ms(ready, ui->field.world_wait.pending);
        } else if (ui->disc_prompt->step == DISC_PROMPT_RESTORE) {
            /* sub_1EB00 @0x1eb00 复原底图，随后由 sub_30CC0 开始绘制提示框。 */
            ui->disc_prompt->step = DISC_PROMPT_OPEN;
            ui->field.next_motion = field_wait_ms(ui->disc_prompt->slide_draw_ns, true);
        } else if (ui->disc_prompt->step == DISC_PROMPT_ACK) {
            /* sub_30CC0 @0x30cc0 先写确认文字。__delay(20000) 经原版校准后约 19.720 秒到地图起笔。 */
            const Uint64 presented = SDL_GetTicksNS();
            ui->disc_prompt->step = DISC_PROMPT_DELAY;
            ui->disc_prompt->slide_draw_ns = presented + SDL_US_TO_NS(DISC_ACK_DELAY_US);
            ui->field.next_motion = field_wait_ms(ui->disc_prompt->slide_draw_ns, true);
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS disc prompt acknowledged clock=%" PRIu64 " time_ns=%" PRIu64 " draw_ns=%" PRIu64,
                         raster_tick(&ui->field, presented), presented, ui->disc_prompt->slide_draw_ns);
        }
        return true;
    }
    if (field_page) return draw_original_field(ui, now);
    if (duel_page) {
#ifdef FD2_DESKTOP_GLSL
        if (ui->shader) {
            if (!fd_vga_glsl_upload(ui->shader, ui->phase->pixels, &ui->phase->colors[0][0], 4)) return false;
        } else
#endif
        if (!SDL_RenderTexture(ui->renderer, ui->phase->texture, NULL, NULL) || !SDL_RenderPresent(ui->renderer))
            return false;
        original_duel *duel = ui->phase->duel;
        if (duel->await_retrace) {
            const Uint64 presented = SDL_GetTicks();
            const char *name = duel->viewport_cleared ? "clear" :
                               duel->flash == DUEL_FLASH_VISIBLE ? "flash" :
                               duel->flash == DUEL_FLASH_RESTORED ? "flash-restored" :
                               duel->started ? "strike" : duel->entry ? "entry" : "palette";
            const Uint64 scheduled = duel->next_tick;
            duel->await_retrace = false;
            if (!duel->spell && !duel->viewport_cleared && duel->flash != DUEL_FLASH_VISIBLE) {
                /* sub_194E0 @0x194e0、sub_196D0 @0x196d0 在显存复制后比较上次等待值。 */
                if (duel->flash == DUEL_FLASH_RESTORED) {
                    duel->draw_ns = duel->copy_ns = SDL_GetTicksNS();
                } else if (duel->entry) {
                    fdps_frame_wait *wait = duel->started ? &duel->strike_wait : &duel->entry_wait;
                    duel->draw_ns = field_present_ready(&ui->field, wait, duel->copy_ns);
                    duel->next_tick = field_wait_ms(duel->draw_ns, wait->pending);
                }
            } else if (duel->spell || duel->flash == DUEL_FLASH_VISIBLE) {
                const Uint64 visible_ms = duel->flash == DUEL_FLASH_VISIBLE ? DUEL_CRITICAL_FLASH_MS :
                                          visible_retrace_ms(ui->window);
                duel->next_tick = SDL_max(scheduled, presented + visible_ms);
            }
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS duel %s presented tick=%" PRIu64 " until=%" PRIu64
                         " game_tick=%" PRIu64 " scheduled=%" PRIu64,
                         name, presented, duel->next_tick, field_tick(&ui->field, presented), scheduled);
        }
        return true;
    }
    if (ui->page == DESKTOP_MENU) return draw_menu(ui);
    if (ui->page == DESKTOP_CD_PREVIEW) return draw_cd_preview(ui);
    if (ui->page == DESKTOP_ENDING) return draw_ending(ui);
    if (ui->page == DESKTOP_SCENE)
        return SDL_SetError("Stage %u: original battlefield cannot be drawn", ui->session.active.snapshot.header.stage);
    return SDL_SetError("Unknown desktop page");
}

static bool inspect(setup *ui, const fdps_paths *paths, fdps_disc *candidate) {
    if (!candidate->roots[0] && fdps_disc_init(candidate, paths->game_dir, paths->cd1_dir, paths->cd2_dir) != 0)
        return false;
    fdps_media_probe(candidate, &ui->media);
    fdps_disc_close(&ui->disc);
    ui->disc = *candidate;
    *candidate = (fdps_disc){0};
    ui->paths = *paths;
    message(ui, NULL, NULL);
    return true;
}

static void toggle_language(setup *ui) {
    ui->traditional = !ui->traditional;
    update_title(ui);
}

static void mount_for_preview(setup *ui, int number) {
    int old = ui->disc.active;
    fdps_disc_result result = fdps_cd_audio_mount(&ui->cd, number);
    if (result == FDPS_DISC_OK) {
        if (old != number) ui->track = 2;
        message(ui, NULL, NULL);
    } else if (result == FDPS_DISC_WRONG_DISC) message(ui, "换盘失败，盘号不符", "換碟失敗，光碟編號不符");
    else if (result == FDPS_DISC_BUSY) message(ui, "无法停止当前播放", "無法停止目前播放");
    else message(ui, "无法挂载光盘", "無法掛載光碟");
}

static void play_preview_wav(setup *ui, bool optical) {
    if (optical && !ui->disc.active) {
        message(ui, "请选择可用的光盘", "請選擇可用的光碟");
        return;
    }
    int result = fdps_wav_play_misc_sfx(ui->cd.audio, &ui->disc, optical ? ui->disc.active : 0,
                                        true, preview_wav, 1.0f, NULL);
    if (result < 0) message(ui, "无法播放音效", "無法播放音效");
    else if (result > 0) message(ui, "已到音效上限", "已到音效上限");
    else if (!fd2_audio_has_device(ui->cd.audio)) message(ui, NULL, NULL);
    else if (optical) message(ui, "已播放光盘音效", "已播放光碟音效");
    else message(ui, "已播放安装音效", "已播放安裝音效");
}

static void cd_control(setup *ui, enum cd_control action) {
    fd2_audio *audio = ui->cd.audio;
    if (action == CD_EXIT) { ui->done = true; return; }
    if (action != CD_STOP && !ui->disc.active) {
        message(ui, "请选择可用的光盘", "請選擇可用的光碟");
        return;
    }
    message(ui, NULL, NULL);
    switch (action) {
    case CD_PREV:
        if (ui->track > 2) --ui->track;
        break;
    case CD_NEXT:
        if (ui->track < fdps_disc_last_track(ui->disc.active)) ++ui->track;
        break;
    case CD_PLAY: {
        fdps_cd_result result = fdps_cd_audio_play(&ui->cd, ui->track, 0);
        if (result == FDPS_CD_SILENT) message(ui, "音轨缺失或无效", "音軌缺少或無效");
        else if (result != FDPS_CD_PLAYED) message(ui, "无法播放音轨", "無法播放音軌");
        break;
    }
    case CD_PAUSE:
        if (fd2_audio_pause_music(audio, fd2_audio_music_status(audio) == FD2_AUDIO_MUSIC_PLAYING) < 0)
            message(ui, "无法调整播放状态", "無法調整播放狀態");
        break;
    case CD_STOP:
        if (fd2_audio_stop_music(audio) < 0 || fd2_audio_stop_bus(audio, FD2_AUDIO_BUS_SFX) < 0)
            message(ui, "无法停止当前播放", "無法停止目前播放");
        else message(ui, "已停止试听", "已停止試聽");
        break;
    default: break;
    }
}

static bool cd_event(setup *ui, const SDL_Event *event) {
    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT) {
        float x = event->button.x, y = event->button.y;
        if (x >= 686 && x < 812 && y >= 22 && y < 50) toggle_language(ui);
        if (x >= CHOOSE_X && x < CHOOSE_X + BUTTON_WIDTH) {
            for (int disc = 1; disc <= 2; ++disc) {
                int top = FIRST_ROW + (disc - 1) * ROW_STEP + 9;
                if (disc != ui->disc.active && y >= top && y < top + 28) mount_for_preview(ui, disc);
            }
        }
        if (y >= CD_WAV_Y && y < CD_WAV_Y + 28) {
            if (x >= foot_x[1] && x < foot_x[1] + BUTTON_WIDTH) play_preview_wav(ui, false);
            else if (x >= foot_x[2] && x < foot_x[2] + BUTTON_WIDTH) play_preview_wav(ui, true);
        }
        if (x >= 28 && x < 28 + 132 * CD_CONTROL_COUNT && y >= FOOT && y < FOOT + 28) {
            int position = (int)x - 28;
            if (position % 132 < BUTTON_WIDTH) cd_control(ui, (enum cd_control)(position / 132));
        }
        return true;
    }
    if (!fd_input_key_pressed(event)) return false;
    switch (event->key.scancode) {
    case SDL_SCANCODE_PAGEUP: mount_for_preview(ui, 1); break;
    case SDL_SCANCODE_PAGEDOWN: mount_for_preview(ui, 2); break;
    case SDL_SCANCODE_LEFT: cd_control(ui, CD_PREV); break;
    case SDL_SCANCODE_RIGHT: cd_control(ui, CD_NEXT); break;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER: cd_control(ui, CD_PLAY); break;
    case SDL_SCANCODE_SPACE: cd_control(ui, CD_PAUSE); break;
    case SDL_SCANCODE_DELETE: cd_control(ui, CD_STOP); break;
    case SDL_SCANCODE_ESCAPE: cd_control(ui, CD_EXIT); break;
    case SDL_SCANCODE_F2: toggle_language(ui); break;
    case SDL_SCANCODE_F3: play_preview_wav(ui, false); break;
    case SDL_SCANCODE_F4: play_preview_wav(ui, true); break;
    default: return false;
    }
    return true;
}

static void play_menu_music(setup *ui);
static bool ensure_desktop_audio(setup *ui);

static bool stop_scene_phase(setup *ui) {
    scene_phase *phase = ui->phase;
    if (!phase) return true;
    bool stopped = true;
    if (phase->duel) {
        original_spell_duel *spell = phase->duel->spell;
        if (spell) {
            for (unsigned i = 0; i < SDL_arraysize(spell->audio); ++i)
                stopped = fdps_saf_audio_close(&spell->audio[i]) == 0 && stopped;
            for (unsigned i = 0; i < spell->count; ++i) SDL_free(spell->targets[i].bytes);
            SDL_free(spell);
        }
        for (unsigned i = 0; i < 2; ++i) {
            stopped = fdps_saf_audio_close(&phase->duel->audio[i]) == 0 && stopped;
            SDL_free(phase->duel->stand_bytes[i]);
            SDL_free(phase->duel->back_bytes[i]);
        }
        SDL_free(phase->duel);
    }
    if (!stopped) {
        fd2_audio_destroy(ui->cd.audio);
        ui->cd.audio = NULL;
    }
    SDL_DestroyTexture(phase->texture);
    for (size_t i = 0; i < phase->clip_count; ++i) SDL_free(phase->bytes[i]);
    SDL_free(phase);
    ui->phase = NULL;
    return stopped;
}

static uint8_t *read_archive_entry(SDL_IOStream *file, const fdps_vfs_entry *entry) {
    if (!entry || !entry->size || (uint64_t)entry->offset + entry->size > LONG_MAX ||
        SDL_SeekIO(file, (long)entry->offset, SDL_IO_SEEK_SET) < 0) return NULL;
    uint8_t *bytes = SDL_malloc(entry->size);
    if (bytes && SDL_ReadIO(file, bytes, entry->size) == entry->size) return bytes;
    SDL_free(bytes);
    return NULL;
}

typedef struct {
    SDL_IOStream *file;
    fdps_vfs entries;
    char *root;
} install_archive;

static bool close_install_archive(install_archive *archive) {
    fdps_vfs_close(&archive->entries);
    bool ok = !archive->file || SDL_CloseIO(archive->file);
    SDL_free(archive->root);
    *archive = (install_archive){0};
    return ok;
}

/* 保护资源所在的真实目录或 ZIP，同时保留可打开的成员路径。 */
static char *resolve_asset(const char *path, char **root) {
    if (!path) return NULL;
#ifndef SDL_PLATFORM_EMSCRIPTEN
    const char *container = fd_zip_container(path);
    if (container) {
        *root = SDL_strdup(container);
        return SDL_strdup(path);
    }
#endif
    bool missing;
    char *resolved = fd2_resolved_path(path, &missing);
    if (!resolved) return NULL;
    *root = fd2_parent_directory(resolved);
    char *file = SDL_strdup(resolved);
    free(resolved);
    return file;
}

static bool open_install_archive(install_archive *archive, const fdps_disc *disc, const char *name) {
    if (archive->file) return true;
    char *path = fdps_disc_hdd_path(disc, name);
    char *file = resolve_asset(path, &archive->root);
    SDL_free(path);
    if (file) archive->file = fd_open_asset(file);
    SDL_free(file);
    if (!archive->root || !archive->file || fdps_vfs_open(&archive->entries, archive->file) != 0) {
        (void)close_install_archive(archive);
        return SDL_SetError("Cannot open installation archive %s", name);
    }
    return true;
}

static void close_original_title(original_title *title) {
    if (!title) return;
    fd_vga_core_close(&title->view);
    SDL_free(title->board_bytes);
    SDL_free(title->choices_bytes);
    SDL_free(title);
}

static original_title *load_original_title(setup *ui, title_loop *loop) {
    install_archive archive = {0};
    original_title *title = NULL;
    uint8_t *palette = NULL;
    if (!open_install_archive(&archive, &ui->disc, "MISC.VFS")) goto done;
    const fdps_vfs_entry *board = fdps_vfs_find(&archive.entries, "STBOARD.CEL");
    const fdps_vfs_entry *choices = fdps_vfs_find(&archive.entries, "STSEL.CEL");
    const fdps_vfs_entry *colors = fdps_vfs_find(&archive.entries, "STBOARD.PAL");
    if (!board || !choices || !colors || colors->size != VGA_PALETTE_SIZE) goto done;
    title = SDL_calloc(1, sizeof(*title));
    if (!title) goto done;
    title->board_bytes = read_archive_entry(archive.file, board);
    title->choices_bytes = read_archive_entry(archive.file, choices);
    palette = read_archive_entry(archive.file, colors);
    if (!palette || fdps_cel_open(&title->board, title->board_bytes, board->size) != 0 ||
        fdps_cel_open(&title->choices, title->choices_bytes, choices->size) != 0 ||
        title->board.info.width != VGA_W || title->board.info.height != VGA_H ||
        title->choices.info.width > VGA_W - TITLE_X ||
        title->choices.info.height > VGA_H - TITLE_Y - (TITLE_ROWS - 1) * TITLE_STEP ||
        title->choices.info.frames < TITLE_ROWS * 3 ||
        !init_game_view(ui, &title->view)) goto fail;
    for (size_t i = 0; i < VGA_PALETTE_SIZE; ++i)
        if (palette[i] > 63) goto fail;
    if (fdps_cel_decode(&title->board, 0, title->view.framebuffer, VGA_STRIDE,
                       sizeof(title->view.framebuffer)) != 0) goto fail;
    for (unsigned frame = 0; frame < TITLE_ROWS * 3; ++frame)
        if (fdps_cel_decode(&title->choices, frame, title->view.framebuffer, VGA_STRIDE,
                           sizeof(title->view.framebuffer)) != 0) goto fail;
    fd_vga_core_set_palette(&title->view, palette);
    title->loop = loop;
    goto done;
fail:
    close_original_title(title);
    title = NULL;
done:
    SDL_free(palette);
    (void)close_install_archive(&archive);
    return title;
}

static uint8_t *read_misc_palette(install_archive *archive, const fdps_disc *disc, const char *name) {
    if (!open_install_archive(archive, disc, "MISC.VFS")) return NULL;
    const fdps_vfs_entry *entry = fdps_vfs_find(&archive->entries, name);
    uint8_t *rgb = entry && entry->size >= FD2_PALETTE_SIZE ? read_archive_entry(archive->file, entry) : NULL;
    if (!rgb) SDL_SetError("Missing or short %s in MISC.VFS", name);
    return rgb;
}

static bool read_scene_saf(const install_archive *archive, const char *bank, const char *name,
                           fdps_saf *clip, uint8_t **bytes) {
    const fdps_vfs_entry *entry = fdps_vfs_find(&archive->entries, name);
    if (entry && (*bytes = read_archive_entry(archive->file, entry)) &&
        fdps_saf_open(clip, *bytes, entry->size) == 0 && clip->info.entries[FDPS_SAF_FRAMES]) return true;
    SDL_free(*bytes);
    *bytes = NULL;
    return SDL_SetError("Cannot load %s from %s", name, bank);
}

static bool read_install_saf(const fdps_disc *disc, const char *bank, const char *name,
                             fdps_saf *clip, uint8_t **bytes) {
    install_archive archive = {0};
    const bool loaded = open_install_archive(&archive, disc, bank) &&
                        read_scene_saf(&archive, bank, name, clip, bytes);
    (void)close_install_archive(&archive);
    return loaded;
}

_Static_assert(SDL_arraysize(round_clips) == FIELD_TURN_SAF, "fixed field round clips");

static bool read_duel_stand(const install_archive *archive, const fdps_saved_unit *actor,
                            fdps_saf *clip, uint8_t **bytes) {
    char name[16];
    SDL_snprintf(name, sizeof(name), "STAND%03u.SAF", (unsigned)actor->icon_id);
    return read_scene_saf(archive, "FIGHT.VFS", name, clip, bytes);
}

static bool read_duel_background(const fdps_resume_layer *layer, fdps_saved_cell cell,
                                 const install_archive *archive, fdps_saf *clip, uint8_t **bytes) {
    const fdps_tile_attribute *attr = fdps_resume_attribute_at(layer, cell.x, cell.y);
    if (!attr) return SDL_SetError("Missing battle background attribute at (%u,%u)", (unsigned)cell.x, (unsigned)cell.y);
    char name[16];
    SDL_snprintf(name, sizeof(name), "BACK%02u.SAF", attr->bytes_1_3[2] ? attr->bytes_1_3[2] - 1u : 0u);
    return read_scene_saf(archive, "BACKGRND.VFS", name, clip, bytes);
}

/* sub_19310 @0x19310 从 FIGBAR.CEL 绘制双方 HP、MP 槽。 */
static bool load_duel_palette_and_bars(setup *ui, install_archive *misc) {
    scene_phase *phase = ui->phase;
    original_duel *duel = phase->duel;
    uint8_t *palette = read_misc_palette(misc, &ui->disc, "FIGHT.PAL");
    bool ok = palette && fdps_saf_palette_init(&phase->palette, palette, FD2_PALETTE_SIZE) == 0;
    if (ok) {
        const fdps_vfs_entry *entry = fdps_vfs_find(&misc->entries, "FIGBAR.CEL");
        uint8_t *bytes = read_archive_entry(misc->file, entry);
        fdps_cel cel;
        ok = bytes && fdps_cel_open(&cel, bytes, entry->size) == 0 && cel.info.width == DUEL_BAR_WIDTH &&
             cel.info.height == DUEL_BAR_HEIGHT && cel.info.frames == SDL_arraysize(duel->bars);
        for (unsigned i = 0; ok && i < SDL_arraysize(duel->bars); ++i)
            ok = fdps_cel_decode(&cel, i, duel->bars[i], DUEL_BAR_WIDTH, sizeof(duel->bars[i])) == 0;
        SDL_free(bytes);
        if (!ok) SDL_SetError("Invalid MISC.VFS/FIGBAR.CEL");
    }
    if (ok) {
        for (unsigned i = 0; i < SDL_arraysize(phase->colors); ++i) {
            for (unsigned c = 0; c < 3; ++c) phase->colors[i][c] = fd2_pal_expand6(palette[3 * i + c]);
            phase->colors[i][3] = 255;
        }
        phase->texture = create_scene_texture(ui, SDL_TEXTUREACCESS_STREAMING, VGA_W, VGA_H);
        ok = phase->texture && ensure_desktop_audio(ui);
    }
    SDL_free(palette);
    return ok;
}

/* sub_18D60 @0x18d60 和 sub_1A4C0 @0x1a4c0 在入场前先切换当前战场的调色板。 */
static bool show_original_duel_palette(setup *ui) {
    scene_phase *phase = ui->phase;
    phase->duel->await_retrace = true;
    SDL_memcpy(phase->pixels, ui->field.view.framebuffer, sizeof(phase->pixels));
#ifdef FD2_DESKTOP_GLSL
    if (ui->shader) return true;
#endif
    return upload_indexed_texture(phase->texture, phase->pixels, phase->colors, VGA_W, VGA_H);
}

/* sub_2A140 @0x2a140 每次重读 VFS 目录和条目。以 DOSBox-X 20000 周期下的逐次读取估算耗时。 */
static Uint64 duel_archive_read_ns(const install_archive *archive, size_t bytes) {
    return SDL_US_TO_NS(4100) + (26u * (Uint64)archive->entries.count + bytes) * 156u;
}

/* sub_18D60 @0x18d60 读双方待机、动作及地形背景，sub_19310 @0x19310 从 FIGBAR.CEL 绘制血条。 */
static bool prepare_original_duel(setup *ui, const fdps_saved_unit *attacker, const fdps_saved_unit *defender,
                                  Uint64 started) {
    const fdps_saved_unit *actors[] = {attacker, defender};
    const fdps_saved_cell *path;
    if (!fdps_session_route_cells(&ui->session, &path)) return false;
    bool counter;
    if (!fdps_session_field_counter_available(&ui->session, &counter)) return false;
    scene_phase *phase = SDL_calloc(1, sizeof(*phase));
    if (!phase) return SDL_OutOfMemory();
    ui->phase = phase;
    phase->clip_count = SDL_arraysize(actors);
    original_duel *duel = phase->duel = SDL_calloc(1, sizeof(*duel));
    if (!duel) {
        stop_scene_phase(ui);
        return SDL_OutOfMemory();
    }
    for (unsigned i = 0; i < SDL_arraysize(actors); ++i) duel->actors[i] = *actors[i];
    duel->actors[0].cell = path[0];

    install_archive action = {0}, stand = {0}, back = {0}, misc = {0};
    bool ok = load_duel_palette_and_bars(ui, &misc) &&
              open_install_archive(&stand, &ui->disc, "FIGHT.VFS") &&
              open_install_archive(&action, &ui->disc, "FIGACT.VFS") &&
              open_install_archive(&back, &ui->disc, "BACKGRND.VFS") &&
              read_duel_stand(&stand, defender, &duel->stands[1], &duel->stand_bytes[1]) &&
              read_duel_stand(&stand, attacker, &duel->stands[0], &duel->stand_bytes[0]);
    for (unsigned i = 0; ok && i < (counter ? 2u : 1u); ++i) {
        char name[16];
        const unsigned icon = actors[i]->icon_id;
        SDL_snprintf(name, sizeof(name), "ACT%03u.SAF", icon);
        ok = read_scene_saf(&action, "FIGACT.VFS", name, &phase->clips[i], &phase->bytes[i]);
        for (unsigned j = 0; ok && j < phase->clips[i].info.entries[FDPS_SAF_FRAMES]; ++j) {
            fdps_saf_frame frame;
            ok = fdps_saf_read_frame(&phase->clips[i], j, &frame) == 0;
            if (ok) {
                duel->impacts[i] += frame.impact != 0;
                if (!i && !j) duel->first_background = frame.arena_entry_frames ? 0u : 1u;
            }
        }
    }
    const fdps_resume_layer *layer = &ui->session.active.layers[0];
    ok = ok && read_duel_background(layer, defender->cell, &back, &duel->back[1], &duel->back_bytes[1]);
    if (ok && !duel->first_background)
        ok = read_duel_background(layer, duel->actors[0].cell, &back, &duel->back[0], &duel->back_bytes[0]);
    Uint64 before_retrace = 0, after_retrace = 0;
    if (ok) {
        /* sub_18D60 先读入场缓存、血条和姿态，回扫开始后才查地形并换调色板。 */
        const fdps_vfs_entry *bar = fdps_vfs_find(&misc.entries, "FIGBAR.CEL");
        before_retrace = SDL_US_TO_NS(4850) + duel_archive_read_ns(&misc, bar->size) +
            duel_archive_read_ns(&stand, duel->stands[0].size) + duel_archive_read_ns(&stand, duel->stands[1].size) +
            duel_archive_read_ns(&action, phase->clips[0].size);
        if (counter) before_retrace += duel_archive_read_ns(&action, phase->clips[1].size);
        /* @0x18fbc 至 @0x194e0：地形查询后由 sub_2A140 读取背景，再由 sub_22F40 写调色板。
         * 目录查找与读取已经计入归档耗时，同一次背景读取只计一次。 */
        after_retrace = SDL_US_TO_NS(1720) + duel_archive_read_ns(&back, duel->back[1].size);
        if (!duel->first_background)
            after_retrace += duel_archive_read_ns(&back, duel->back[0].size);
    }
    close_install_archive(&misc);
    close_install_archive(&back);
    close_install_archive(&stand);
    close_install_archive(&action);
    if (!ok) {
        stop_scene_phase(ui);
        return false;
    }
    const Uint64 loaded = SDL_max(started + before_retrace, SDL_GetTicksNS());
    const Uint64 retrace = begin_field_retrace_at(&ui->field, loaded);
    const Uint64 ready = SDL_max(loaded, retrace - field_retrace_duration_ns) + after_retrace;
    wait_field_until(ready);
    /* sub_18D60 @0x19095 写完调色板后直接合成入场帧。 */
    duel->draw_ns = duel->copy_ns = ready;
    duel->next_tick = SDL_NS_TO_MS(ready);
    SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS duel preparation icons=%u/%u counter=%u start_us=%" PRIu64
                 " retrace_us=%" PRIu64 " ready_us=%" PRIu64,
                 (unsigned)attacker->icon_id, (unsigned)defender->icon_id, (unsigned)counter,
                 SDL_NS_TO_US(started), SDL_NS_TO_US(retrace), SDL_NS_TO_US(ready));
    if (!show_original_duel_palette(ui)) {
        stop_scene_phase(ui);
        return false;
    }
    return true;
}

/* sub_1A4C0 @0x1a4c0 读取施法姿态、对手待机及本阵营的 B/L/E 动画，部分法术另有 S 段背景。 */
static bool prepare_original_spell_duel(setup *ui, const fdps_field_spell_choice *choice) {
    const fdps_saved_unit *caster = fdps_session_route_actor(&ui->session);
    const fdps_active_snapshot *snapshot = &ui->session.active.snapshot;
    if (!caster || !ui->original_program_known || !choice->count || choice->count > snapshot->header.actor_count ||
        choice->id >= FDPS_SAVE_SPELL_COUNT)
        return SDL_SetError("Invalid original spell duel");
    scene_phase *phase = SDL_calloc(1, sizeof(*phase));
    if (!phase) return SDL_OutOfMemory();
    ui->phase = phase;
    phase->clip_count = fdps_spell_has_backdrop(choice->id) ? SPELL_CLIP_COUNT : SPELL_BACKDROP;
    original_duel *duel = phase->duel = SDL_calloc(1, sizeof(*duel));
    if (!duel) {
        stop_scene_phase(ui);
        return SDL_OutOfMemory();
    }
    original_spell_duel *spell = duel->spell = SDL_calloc(1, sizeof(*spell) + choice->count * sizeof(*spell->targets));
    if (!spell) {
        stop_scene_phase(ui);
        return SDL_OutOfMemory();
    }
    duel->actors[0] = *caster;
    if (caster->side == FDPS_PLAYER_SIDE) duel->actors[0].cell = ui->field.frame.walking_cell;
    spell->id = choice->id;
    spell->count = choice->count;
    spell->tint_base = ui->original_program.spell_tints[spell->id];
    char name[16];
    install_archive stand = {0}, back = {0}, misc = {0};
    bool ok = open_install_archive(&stand, &ui->disc, "FIGHT.VFS") &&
              open_install_archive(&back, &ui->disc, "BACKGRND.VFS") &&
              read_duel_stand(&stand, caster, &duel->stands[0], &duel->stand_bytes[0]) &&
              read_duel_background(&ui->session.active.layers[0], duel->actors[0].cell, &back, &duel->back[0],
                                   &duel->back_bytes[0]);
    for (unsigned i = 0; ok && i < spell->count; ++i) {
        duel_spell_target *target = &spell->targets[i];
        target->slot = choice->targets[i];
        if (target->slot >= snapshot->header.actor_count) {
            ok = SDL_SetError("Invalid original spell target %u", target->slot);
            break;
        }
        target->actor = snapshot->actors[target->slot];
        ok = read_duel_stand(&stand, &target->actor, &target->stand, &target->bytes);
    }
    SDL_snprintf(name, sizeof(name), "MAGIC%03u.SAF", (unsigned)caster->icon_id);
    ok = ok && read_scene_saf(&stand, "FIGHT.VFS", name, &phase->clips[SPELL_MAGIC], &phase->bytes[SPELL_MAGIC]) &&
         load_duel_palette_and_bars(ui, &misc);
    static const char effects[] = "BLES";
    for (unsigned i = SPELL_BEGIN; ok && i < phase->clip_count; ++i) {
        SDL_snprintf(name, sizeof(name), "%c%c%02u.SAF", caster->side ? 'M' : 'E', effects[i - SPELL_BEGIN], spell->id);
        ok = read_scene_saf(&misc, "MISC.VFS", name, &phase->clips[i], &phase->bytes[i]);
    }
    if (ok) {
        fdps_saf_frame magic, hit;
        ok = fdps_saf_read_frame(&phase->clips[SPELL_MAGIC], 0, &magic) == 0 &&
             fdps_saf_read_frame(&phase->clips[SPELL_HIT], 0, &hit) == 0;
        if (ok) {
            spell->magic_entry = magic.arena_entry_frames;
            spell->hit_restart = hit.arena_entry_frames;
        }
        const unsigned length = phase->clips[SPELL_HIT].info.entries[FDPS_SAF_FRAMES];
        unsigned repeat_impacts = 0;
        for (unsigned i = 0; ok && i < length; ++i) {
            ok = fdps_saf_read_frame(&phase->clips[SPELL_HIT], i, &hit) == 0;
            if (ok && hit.impact) {
                ++spell->impacts;
                repeat_impacts += i >= spell->hit_restart;
            }
        }
        if (!ok || !repeat_impacts || spell->magic_entry >= phase->clips[SPELL_MAGIC].info.entries[FDPS_SAF_FRAMES])
            ok = SDL_SetError("Invalid original spell %u timing", spell->id);
    }
    close_install_archive(&misc);
    close_install_archive(&back);
    close_install_archive(&stand);
    if (!ok || !show_original_duel_palette(ui)) {
        stop_scene_phase(ui);
        return false;
    }
    return true;
}

static bool draw_duel_saf(scene_phase *phase, const fdps_saf *clip, unsigned index, int x, int y,
                          size_t *tiles, size_t *blended) {
    fdps_saf_frame frame;
    size_t count;
    if (fdps_saf_read_frame(clip, index, &frame) != 0 ||
        fdps_saf_blit_frame_counted(clip, &frame, phase->pixels, VGA_W, VGA_H, VGA_W, sizeof(phase->pixels),
                                    x, y, &phase->palette, &count, blended) != FDPS_SAF_BLIT_OK)
        return SDL_SetError("Cannot draw original battle SAF frame %u", index);
    if (tiles) *tiles += count;
    return true;
}

static void draw_duel_bars(scene_phase *phase, const fdps_saved_unit *actor) {
    original_duel *duel = phase->duel;
    const bool enemy = actor->side == 0;
    const unsigned x = enemy ? 6 : 171, y = enemy ? 175 : 8;
    const unsigned hp[] = {fdps_save_unit_hp(actor), fdps_save_unit_mp(actor)};
    const unsigned maximum[] = {fdps_save_unit_max_hp(actor), fdps_save_unit_max_mp(actor)};
    for (unsigned bar = 0; bar < SDL_arraysize(hp); ++bar) {
        const unsigned index = (enemy ? 2u : 0u) + bar;
        uint8_t *pixels = phase->pixels + (y + 10 * bar) * VGA_W + x;
        for (unsigned row = 0; row < DUEL_BAR_HEIGHT; ++row) {
            const uint8_t *src = &duel->bars[index][row * DUEL_BAR_WIDTH];
            for (unsigned col = 0; col < DUEL_BAR_WIDTH; ++col)
                if (src[col]) pixels[row * VGA_W + col] = src[col];
        }
        const unsigned width = fdps_gauge_width(hp[bar], maximum[bar], 125);
        const unsigned start = enemy ? 0 : 125 - width;
        for (unsigned row = 0; row < 5; ++row) {
            const uint8_t *src = &duel->bars[index + 4][row * DUEL_BAR_WIDTH + start];
            uint8_t *dst = pixels + (row + 2) * VGA_W + (enemy ? 19 : 1) + start;
            for (unsigned col = 0; col < width; ++col)
                if (src[col]) dst[col] = src[col];
        }
    }
}


/* sub_14550 @0x14550 的 0/2 模式分别循环及保持末帧。 */
static bool advance_duel_cursor(const fdps_saf *clip, duel_cursor *cursor, const fdps_saf_frame *frame,
                                unsigned restart) {
    if (++cursor->tick < (unsigned)SDL_max(1, frame->duration_ticks)) return false;
    cursor->tick = 0;
    if (++cursor->frame < clip->info.entries[FDPS_SAF_FRAMES]) return false;
    cursor->frame = restart;
    return true;
}

static bool draw_spell_clip(setup *ui, unsigned part, duel_cursor *cursor, unsigned restart, bool *ended) {
    scene_phase *phase = ui->phase;
    const fdps_saf *clip = &phase->clips[part];
    original_spell_duel *spell = phase->duel->spell;
    fdps_saf_frame frame;
    if (fdps_saf_read_frame(clip, cursor->frame, &frame) != 0 ||
        !draw_duel_saf(phase, clip, cursor->frame, 0, 0, NULL, NULL)) return SDL_SetError("Cannot draw original spell clip %u", part);
    if (ui->session.active.snapshot.header.wave_effects && frame.sample_index >= 0) {
        const int played = fdps_saf_audio_tick(&spell->audio[part], ui->cd.audio, clip, cursor->frame, 1.0f);
        if (played < 0) return SDL_SetError("Cannot play original spell sample %d", frame.sample_index);
        if (played == 0 && !cursor->tick) {
            if (part == SPELL_MAGIC)
                SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS field spell source FIGHT.VFS/MAGIC%03u.SAF sample %d",
                             (unsigned)phase->duel->actors[0].icon_id, frame.sample_index);
            else
                SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS field spell source MISC.VFS/%c%c%02u.SAF sample %d",
                             phase->duel->actors[0].side ? 'M' : 'E', "BLE"[part - SPELL_BEGIN],
                             spell->id, frame.sample_index);
        }
    }
    const bool finished = advance_duel_cursor(clip, cursor, &frame, restart);
    if (ended) *ended = finished;
    return true;
}

static bool draw_spell_stand(scene_phase *phase, const fdps_saf *clip, duel_cursor *cursor,
                             int x, int y, bool advance_first) {
    fdps_saf_frame frame;
    if (fdps_saf_read_frame(clip, cursor->frame, &frame) != 0) return SDL_SetError("Invalid spell stand frame");
    const unsigned index = cursor->frame;
    advance_duel_cursor(clip, cursor, &frame, 0);
    return draw_duel_saf(phase, clip, advance_first ? cursor->frame : index, x, y, NULL, NULL);
}

/* sub_1A4C0 @0x1af88、@0x1b2f9、@0x1b57c 在地形与单位之间叠画 S 段，跨目标循环且静音。 */
static bool draw_spell_backdrop(scene_phase *phase) {
    original_spell_duel *spell = phase->duel->spell;
    return phase->clip_count <= SPELL_BACKDROP || spell->step < SPELL_DUEL_HIT || spell->step == SPELL_DUEL_END ||
           draw_spell_stand(phase, &phase->clips[SPELL_BACKDROP], &spell->backdrop, 0, 0, false);
}

static bool draw_spell_target(scene_phase *phase, duel_spell_target *target) {
    original_spell_duel *spell = phase->duel->spell;
    if (spell->step != SPELL_DUEL_HIT || !spell->tinted)
        return draw_spell_stand(phase, &target->stand, &target->idle, 0, 0, spell->step == SPELL_DUEL_ENTRY);
    const int direction = phase->duel->actors[0].side ? -1 : 1;
    fdps_saf_frame frame;
    if (fdps_saf_read_frame(&target->stand, target->idle.frame, &frame) != 0 ||
        fdps_saf_blit_frame_tinted(&target->stand, &frame, phase->pixels, VGA_W, VGA_H, VGA_W,
                                  sizeof(phase->pixels), direction * duel_recoil_x[spell->motion],
                                  direction * duel_recoil_y[spell->motion],
                                  spell->tint_base, spell->tint_phase, 3, NULL) != FDPS_SAF_BLIT_OK)
        return SDL_SetError("Cannot draw original spell impact");
    advance_duel_cursor(&target->stand, &target->idle, &frame, 0);
    return true;
}

/* sub_1A4C0 @0x1a4c0 在施法中依次切入每个目标，切换时保持旧待机帧并逐渐混入背景。 */
static bool draw_spell_switch(scene_phase *phase, duel_spell_target *target) {
    original_spell_duel *spell = phase->duel->spell;
    fdps_saf_frame outgoing;
    if (!draw_duel_saf(phase, &phase->duel->back[0], 0, 0, 0, NULL, NULL) || !draw_spell_backdrop(phase) ||
        fdps_saf_read_frame(&target->stand, target->idle.frame, &outgoing) != 0 ||
        fdps_saf_blit_frame_mixed(&target->stand, &outgoing, phase->pixels, VGA_W, VGA_H, VGA_W,
                                 sizeof(phase->pixels), 0, 0, &phase->palette, spell->slide) != FDPS_SAF_BLIT_OK)
        return SDL_SetError("Cannot draw original spell target handoff");
    duel_spell_target *next = target + 1;
    const int direction = phase->duel->actors[0].side ? -1 : 1;
    return draw_spell_stand(phase, &next->stand, &next->idle, direction * 14 * (int)spell->slide, 0, false);
}

static bool stage_spell_impact(setup *ui, duel_spell_target *target) {
    scene_phase *phase = ui->phase;
    original_spell_duel *spell = phase->duel->spell;
    if (!spell->rolled) {
        const uint32_t seed = ui->session.field_random_state;
        uint16_t hp;
        if (!fdps_session_roll_field_spell_hit(&ui->session, target->slot, &hp, &spell->tinted)) return false;
        spell->rolled = true;
        spell->target_hp = hp;
        spell->starting_hp = fdps_save_unit_hp(&target->actor);
        spell->covered_impacts = spell->motion = 0;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field spell impact target=%u HP=%u->%u RNG=%08" PRIx32
                     "->%08" PRIx32 " tick=%" PRIu64, target->slot, spell->starting_hp, spell->target_hp,
                     seed, ui->session.field_random_state, SDL_NS_TO_MS(ui->field.clock.last_tick_ns));
    }
    spell->tint_phase = (spell->tint_phase + 1) & 7u;
    fdps_saf_frame frame;
    if (fdps_saf_read_frame(&phase->clips[SPELL_HIT], spell->effect.frame, &frame) != 0)
        return SDL_SetError("Invalid original spell impact frame");
    if (!spell->effect.tick && frame.impact) {
        ++spell->covered_impacts;
        if (spell->tinted) {
            spell->motion = 5;
            const unsigned damage = (spell->starting_hp - spell->target_hp) * spell->covered_impacts / spell->impacts;
            fdps_save_set_unit_hp(&target->actor, (uint16_t)(spell->starting_hp - damage));
        }
    }
    return true;
}

static bool advance_original_spell_duel(setup *ui) {
    scene_phase *phase = ui->phase;
    original_duel *duel = phase->duel;
    original_spell_duel *spell = duel->spell;
    duel_spell_target *target = &spell->targets[spell->current];
    const bool entering = spell->step == SPELL_DUEL_ENTRY;
    const int slide = entering ? DUEL_ENTRY_TICKS - 1 - (int)duel->entry : 0;
    const int entry_x = duel->actors[0].side ? 15 : -15;
    bool ended = false;
    if (spell->step == SPELL_DUEL_HIT && !spell->current && !spell->rolled) {
        /* sub_1A4C0 @0x1a4c0 等待起手末帧后调用 sub_285C0，再开始判定首个目标。 */
        uint16_t mp;
        if (!fdps_session_charge_field_spell(&ui->session, &mp)) return false;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field spell MP=%u->%u",
                     (unsigned)fdps_save_unit_mp(&duel->actors[0]), (unsigned)mp);
        fdps_save_set_unit_mp(&duel->actors[0], mp);
    }
    SDL_memset(phase->pixels, 0, sizeof(phase->pixels));
    if (spell->step == SPELL_DUEL_SWITCH) {
        if (!draw_spell_switch(phase, target)) return false;
    } else {
        if ((spell->step == SPELL_DUEL_HIT && !stage_spell_impact(ui, target)) ||
            !draw_duel_saf(phase, &duel->back[0], 0, 0, 20 * slide, NULL, NULL) ||
            !draw_spell_backdrop(phase) || !draw_spell_target(phase, target))
            return false;
    }
    if (entering) {
        draw_duel_bars(phase, &target->actor);
        if (!draw_spell_stand(phase, &duel->stands[0], &spell->caster, entry_x * slide, 0, true)) return false;
    } else {
        const unsigned magic_last = phase->clips[SPELL_MAGIC].info.entries[FDPS_SAF_FRAMES] - 1;
        if (spell->step == SPELL_DUEL_SWITCH &&
            !draw_spell_clip(ui, SPELL_HIT, &spell->effect, spell->hit_restart, NULL)) return false;
        if (!draw_spell_clip(ui, SPELL_MAGIC, &spell->magic, magic_last, NULL)) return false;
        if (spell->step != SPELL_DUEL_MAGIC && spell->step != SPELL_DUEL_SWITCH) {
            const unsigned part = spell->step == SPELL_DUEL_BEGIN ? SPELL_BEGIN :
                                  spell->step == SPELL_DUEL_END ? SPELL_END : SPELL_HIT;
            if (!draw_spell_clip(ui, part, &spell->effect, spell->step == SPELL_DUEL_HIT ? spell->hit_restart : 0, &ended))
                return false;
        }
    }
    draw_duel_bars(phase, &duel->actors[0]);
    if (!entering) draw_duel_bars(phase, &target->actor);
    if (!upload_indexed_texture(phase->texture, phase->pixels, phase->colors, VGA_W, VGA_H)) return false;
    switch (spell->step) {
    case SPELL_DUEL_ENTRY:
        if (++duel->entry == DUEL_ENTRY_TICKS) spell->step = spell->magic_entry ? SPELL_DUEL_MAGIC : SPELL_DUEL_BEGIN;
        break;
    case SPELL_DUEL_MAGIC:
        if (spell->magic.frame == spell->magic_entry) spell->step = SPELL_DUEL_BEGIN;
        break;
    case SPELL_DUEL_BEGIN:
        if (ended) spell->step = SPELL_DUEL_HIT;
        break;
    case SPELL_DUEL_HIT:
        if (spell->motion) --spell->motion;
        if (spell->covered_impacts == spell->impacts) {
            spell->slide = SPELL_TARGET_SLIDE_TICKS - 1;
            spell->step = spell->current + 1 < spell->count ? SPELL_DUEL_SWITCH : SPELL_DUEL_TAIL;
        }
        break;
    case SPELL_DUEL_SWITCH:
        if (spell->slide) --spell->slide;
        else {
            ++spell->current;
            spell->rolled = false;
            spell->step = SPELL_DUEL_HIT;
        }
        break;
    case SPELL_DUEL_TAIL:
        if (ended) spell->step = SPELL_DUEL_END;
        break;
    case SPELL_DUEL_END:
        duel->finished = ended;
        break;
    }
    return true;
}

static unsigned next_duel_stand(original_duel *duel, unsigned side) {
    const fdps_saf *clip = &duel->stands[side];
    unsigned tick = ++duel->stand_tick[side], index = 0;
    for (;;) {
        fdps_saf_frame frame;
        if (fdps_saf_read_frame(clip, index, &frame) != 0) return index;
        unsigned duration = (unsigned)SDL_max(1, frame.duration_ticks);
        if (tick < duration) return index;
        tick -= duration;
        if (++index == clip->info.entries[FDPS_SAF_FRAMES]) {
            index = 0;
            duel->stand_tick[side] = 0;
        }
    }
}

/* sub_194E0 @0x194e0 将背景和先手从下方和侧边带入；sub_196D0 @0x196d0 以原始持续时间逐帧播放。 */
static bool draw_original_duel_frame(const original_field *field, scene_phase *phase, bool impact, Uint64 started) {
    original_duel *duel = phase->duel;
    const bool entering = duel->entry < DUEL_ENTRY_TICKS;
    const bool swinging = !entering && !duel->settle;
    const unsigned side = duel->side, other = 1u - side;
    const int sign = duel->actors[side].side ? 1 : -1;
    const int slide = entering ? DUEL_ENTRY_TICKS - 1 - (int)duel->entry : 0;
    SDL_memset(phase->pixels, 0, sizeof(phase->pixels));
    const unsigned background = entering ? duel->first_background : 1u;
    size_t background_tiles = 0, pose_tiles = 0, action_tiles = 0, blended_tiles = 0;
    if (!draw_duel_saf(phase, &duel->back[background], 0, 0, 20 * slide, &background_tiles, NULL)) return false;
    if (!entering || duel->first_background) {
        const fdps_saf *defender = &duel->stands[other];
        const unsigned pose = next_duel_stand(duel, other);
        /* sub_196D0 @0x196d0 让受击单位向攻击者的反方向后仰，命中帧用参数 0x00028000 换色。 */
        const int recoil_x = -sign * duel_recoil_x[duel->motion], recoil_y = -sign * duel_recoil_y[duel->motion];
        if (impact) {
            fdps_saf_frame frame;
            if (fdps_saf_read_frame(defender, pose, &frame) != 0 ||
                fdps_saf_blit_frame_tinted(defender, &frame, phase->pixels, VGA_W, VGA_H, VGA_W,
                                          sizeof(phase->pixels), recoil_x, recoil_y, 128, 0, 2, &pose_tiles) !=
                FDPS_SAF_BLIT_OK)
                return SDL_SetError("Cannot draw original physical impact");
        } else if (!draw_duel_saf(phase, defender, pose, recoil_x, recoil_y, &pose_tiles, NULL)) return false;
    }
    if (swinging) {
        if (!draw_duel_saf(phase, &phase->clips[side], duel->frame, 0, 0, &action_tiles, &blended_tiles)) return false;
    } else if (!draw_duel_saf(phase, &duel->stands[side], next_duel_stand(duel, side), 15 * sign * slide, 0,
                               &pose_tiles, NULL)) {
        return false;
    }
    if (!entering || duel->first_background) draw_duel_bars(phase, &duel->actors[other]);
    draw_duel_bars(phase, &duel->actors[side]);
    if (!upload_indexed_texture(phase->texture, phase->pixels, phase->colors, VGA_W, VGA_H)) return false;
    /* sub_196D0 @0x196d0 的普通动作图层计入图块解码和透写。首关实测普通帧约 21.43 ms，
     * 同一动作的混色帧约 33.65 ms。被击换色的小像仍有姿态图块的绘制开销。 */
    const Uint64 work_us = 5950u + (Uint64)background_tiles * 136u + (Uint64)pose_tiles * 40u +
                           (Uint64)action_tiles * 56u + (Uint64)blended_tiles * 170u;
    const Uint64 retrace = begin_field_retrace_at(field, started + SDL_US_TO_NS(work_us));
    duel->copy_ns = retrace + SDL_US_TO_NS(1400);
    wait_field_until(duel->copy_ns);
    SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS duel %s copy frame=%u work_us=%" PRIu64 " retrace_us=%" PRIu64
                 " copied_us=%" PRIu64 " copied_ns=%" PRIu64,
                 entering ? "entry" : swinging ? "strike" : "settle", entering ? duel->entry : duel->frame,
                 work_us, SDL_NS_TO_US(retrace), SDL_NS_TO_US(duel->copy_ns), duel->copy_ns);
    return true;
}

static bool advance_original_duel(setup *ui) {
    scene_phase *phase = ui->phase;
    original_duel *duel = phase->duel;
    const Uint64 started = duel->draw_ns;
    wait_field_until(started);
    advance_game_clock(ui, started);
    if (duel->entry < DUEL_ENTRY_TICKS) {
        if (!draw_original_duel_frame(&ui->field, phase, false, started)) return false;
        ++duel->entry;
        return true;
    }
    if (!duel->started) {
        if (!fdps_session_begin_field_attack(&ui->session)) return false;
        duel->started = true;
    }
    if (duel->settle) {
        if (!draw_original_duel_frame(&ui->field, phase, false, started)) return false;
        if (--duel->settle == 0) {
            if (duel->side == 0 && fdps_session_field_attack_next(&ui->session) == FDPS_FIELD_COUNTER) {
                duel->side = 1;
                duel->strike = 0;
            } else duel->finished = true;
        }
        return true;
    }
    const unsigned side = duel->side;
    const fdps_field_attack_step step = side ? FDPS_FIELD_COUNTER : FDPS_FIELD_STRIKE;
    const fdps_saf *clip = &phase->clips[side];
    fdps_saf_frame frame;
    if (fdps_saf_read_frame(clip, duel->frame, &frame) != 0) return SDL_SetError("Invalid duel action frame");
    if (!duel->frame && !duel->ticks) {
        /* sub_18D60 @0x19118 为反击重新调用 sub_196D0。首幅不沿用先手最后一次等待的计数。 */
        if (!duel->strike) duel->strike_wait = (fdps_frame_wait){.tick = UINT64_MAX};
        /* sub_196D0 @0x1987c 在首帧合成前取随机值，沿用上次显存复制退出等待的时点。 */
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS field attack %s RNG=0x%08" PRIx32 " tick=%" PRIu64 " game_tick=%" PRIu64 " draw_ns=%" PRIu64,
                     duel->strike ? "repeat" : side ? "counter" : "entry", ui->session.field_random_state,
                     SDL_GetTicks(), raster_tick(&ui->field, started), started);
        if (!fdps_session_roll_field_attack(&ui->session, step, &duel->hit)) return false;
    }
    const fdps_attack_hit *hit = &duel->hit;
    const bool impact = frame.impact && !hit->missed;
    if (!duel->ticks) {
        fdps_saved_unit *target = &duel->actors[1u - side];
        const bool sound = ui->session.active.snapshot.header.wave_effects != 0;
        if (duel->frame == 0) {
            duel->starting_hp = fdps_save_unit_hp(target);
            duel->covered_impacts = 0;
        }
        if (frame.impact) {
            /* sub_196D0 @0x196d0 按标记帧数分摊伤害，最后一次扣至实际结果。 */
            const unsigned damage = hit->damage * ++duel->covered_impacts / duel->impacts[side];
            fdps_save_set_unit_hp(target, (uint16_t)(duel->starting_hp - SDL_min(duel->starting_hp, damage)));
            if (!hit->missed) duel->motion = 5;
            else if (sound && fdps_wav_play_misc_sfx(ui->cd.audio, &ui->disc, 0, true, "MISS.WAV", 1.0f, NULL) == 0)
                SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS field attack source MISC.VFS/BASEWAV.VFS/MISS.WAV");
        }
        if (sound && !(frame.impact && hit->missed)) {
            const int played = fdps_saf_audio_enter(&duel->audio[side], ui->cd.audio, clip, duel->frame, 1.0f);
            if (played < 0) return false;
            if (played == 0)
                SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS field attack source FIGACT.VFS/ACT%03u.SAF sample %d",
                             (unsigned)duel->actors[side].icon_id, (int)frame.sample_index);
        }
        if (impact && hit->critical) duel->flash = DUEL_FLASH_PENDING;
    }
    if (!draw_original_duel_frame(&ui->field, phase, impact, started)) return false;
    if (duel->motion) --duel->motion;
    if (++duel->ticks >= (unsigned)SDL_max(1, frame.duration_ticks)) {
        duel->ticks = 0;
        if (++duel->frame == clip->info.entries[FDPS_SAF_FRAMES]) {
            duel->frame = 0;
            ++duel->strike;
            if (fdps_session_field_attack_next(&ui->session) != step) {
                duel->settle = DUEL_SETTLE_TICKS;
                duel->motion = 0;
            }
        }
    }
    return true;
}

static void close_short_attack(original_field *field) {
    field_short_attack *attack = &field->round->short_attack;
    SDL_free(attack->bytes);
    *attack = (field_short_attack){0};
    field->frame.turned_actor = NULL;
}

static void close_field_round(original_field *field) {
    field_round *round = field->round;
    if (!round) return;
    field->frame.ray = NULL;
    close_short_attack(field);
    for (size_t i = 0; i < SDL_arraysize(round->bytes); ++i) SDL_free(round->bytes[i]);
    SDL_free(round);
    field->round = NULL;
}

static void close_field_fall(original_field *field) {
    if (!field->fall) return;
    SDL_free(field->fall->bytes);
    SDL_free(field->fall);
    field->fall = NULL;
}

static void close_field_defeat(original_field *field) {
    if (!field->defeat) return;
    SDL_free(field->defeat->bytes);
    SDL_free(field->defeat);
    field->defeat = NULL;
}

static void close_field_cure(original_field *field) {
    if (!field->cure) return;
    SDL_free(field->cure->bytes);
    SDL_free(field->cure);
    field->cure = NULL;
    field->frame.cure_target = NULL;
}

static void close_map_spell(original_field *field) {
    if (field->map_spell) {
        if (field->map_spell->film) {
            SDL_free(field->map_spell->film->bytes);
            SDL_free(field->map_spell->film);
        }
        SDL_free(field->map_spell->bytes);
        SDL_free(field->map_spell);
        field->map_spell = NULL;
    }
}

static void close_field_overlays(original_field *field) {
    close_field_fall(field);
    close_field_defeat(field);
    close_field_cure(field);
    close_map_spell(field);
    close_field_round(field);
    SDL_free(field->confirmation);
    field->confirmation = NULL;
    SDL_free(field->inspection);
    field->inspection = NULL;
    field->chest = (field_chest){0};
    field->reward = (field_reward){0};
}

static void phase_error(setup *ui) {
    if (ui->session.field_attack_actor || (ui->phase && ui->phase->duel && ui->phase->duel->started)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "FDPS encounter: %s", SDL_GetError());
        ui->result = DESKTOP_ERROR;
        ui->done = true;
    } else if (ui->field.round) field_round_error(ui);
    else {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "FDPS encounter: %s", SDL_GetError());
        SDL_SetWindowTitle(ui->window, SDL_GetError());
    }
    (void)stop_scene_phase(ui);
}

static bool poll_scene_phase(setup *ui) {
    original_duel *duel = ui->phase->duel;
    if (fd2_audio_sync(ui->cd.audio) != 0) {
        phase_error(ui);
        return true;
    }
    const Uint64 now = SDL_GetTicks();
    if (duel->await_retrace || now < duel->next_tick) return false;
    const bool spell = duel->spell != NULL;
    const bool entering = duel->entry < DUEL_ENTRY_TICKS;
    if (!spell) {
        fdps_frame_wait *wait = duel->started ? &duel->strike_wait : &duel->entry_wait;
        resume_frame_wait(wait, raster_tick(&ui->field, duel->draw_ns));
    }
    if (spell || duel->flash == DUEL_FLASH_PENDING || duel->flash == DUEL_FLASH_VISIBLE)
        advance_game_clock(ui, SDL_MS_TO_NS(now));
    else if (duel->finished)
        advance_game_clock(ui, duel->draw_ns);
    if (duel->flash == DUEL_FLASH_PENDING || duel->flash == DUEL_FLASH_VISIBLE) {
        /* sub_196D0 @0x196d0 的暴击先改写 0 号 DAC，50 ms 后恢复原帧，再等回扫提交下一帧。 */
        scene_phase *phase = ui->phase;
        const bool white = duel->flash == DUEL_FLASH_PENDING;
        SDL_memset(phase->colors[0], white ? 255 : 0, 3);
        if (!upload_indexed_texture(phase->texture, phase->pixels, phase->colors, VGA_W, VGA_H)) {
            phase_error(ui);
            return true;
        }
        duel->flash = white ? DUEL_FLASH_VISIBLE : DUEL_FLASH_RESTORED;
        duel->next_tick = now;
        duel->await_retrace = true;
        return true;
    }
    if (duel->flash == DUEL_FLASH_RESTORED) duel->flash = DUEL_FLASH_IDLE;
    if (duel->finished && !duel->viewport_cleared) {
        /* sub_18D60 @0x18d60 在清屏前停止全部采样通道，包括独立播放的未命中音效。 */
        if (!spell && fd2_audio_stop_bus(ui->cd.audio, FD2_AUDIO_BUS_SFX) != 0) {
            phase_error(ui);
            return true;
        }
        if (!spell) SDL_LogTrace(SDL_LOG_CATEGORY_AUDIO, "FDPS duel physical samples stopped");
        /* sub_18D60 @0x18d60 和 sub_1A4C0 @0x1a4c0 清除视口并切回战场调色板。 */
        scene_phase *phase = ui->phase;
        const uint8_t *palette = ui->session.active.palette;
        if (!spell && !fdps_opening_scene_retain_duel(ui->field.scene, phase->pixels)) {
            phase_error(ui);
            return true;
        }
        for (unsigned i = 0; i < 3; ++i) phase->colors[0][i] = fd2_pal_expand6(palette[i]);
        SDL_memset(phase->pixels, 0, sizeof(phase->pixels));
        if (!upload_indexed_texture(phase->texture, phase->pixels, phase->colors, VGA_W, VGA_H)) {
            phase_error(ui);
            return true;
        }
        if (!spell) {
            /* @0x19f52 至 @0x12fe9：最后一次等待后清屏并恢复调色板和混色表，实测约 8.08 ms。 */
            const Uint64 cleared = duel->draw_ns;
            duel->draw_ns += SDL_US_TO_NS(DUEL_FIELD_RETURN_US);
            duel->next_tick = field_wait_ms(duel->draw_ns, true);
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS duel physical return start_ns=%" PRIu64 " field_ns=%" PRIu64
                         " clock=%" PRIu64, cleared, duel->draw_ns, raster_tick(&ui->field, duel->draw_ns));
        }
        duel->viewport_cleared = true;
        duel->await_retrace = true;
        return true;
    }
    if (duel->finished) {
        const Uint64 started = spell ? 0 : duel->draw_ns;
        fdps_attack_animation result = {0};
        if (spell) {
            const bool player = !ui->field.round;
            const fdps_saved_unit *mover = player ? route_mover(&ui->session) : NULL;
            if (player) {
                const fdps_saved_unit *actor = fdps_session_route_actor(&ui->session);
                if (!actor) {
                    phase_error(ui);
                    return true;
                }
                result.experience_actor = result.loot_actor = (uint8_t)(actor - ui->session.active.snapshot.actors);
                result.experience = fdps_session_field_spell_experience(&ui->session);
            }
            if (!fdps_session_commit_field_spell(&ui->session)) {
                phase_error(ui);
                return true;
            }
            if (player) {
                ui->field.frame.walking = NULL;
                ui->field.frame.mode = FDPS_FIELD_FREE;
                place_field_camera(ui, fdps_session_cursor(&ui->session));
                queue_field_arrival(ui, mover);
            } else {
                if (!ui->session.field_ai_after_spell) ++ui->field.round->actor;
                ui->field.frame.mode = FDPS_FIELD_PHASE;
            }
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field spell committed");
        } else if (!commit_original_duel(ui, &result)) {
            phase_error(ui);
            return true;
        }
        if (!stop_scene_phase(ui)) phase_error(ui);
        else finish_duel_presentation(ui, &result, now, started);
    } else if (!(spell ? advance_original_spell_duel(ui) : advance_original_duel(ui))) phase_error(ui);
    else {
        /* sub_30790 @0x30790 用同一个 25 Hz 时钟推进战斗演出和随机流。 */
        if (spell) duel->next_tick = entering && duel->entry == 1 ? now : next_field_tick_ms(&ui->field, now);
        duel->await_retrace = !spell || entering;
    }
    return true;
}

static void stop_desktop_music(setup *ui) {
    if (ui->cd.audio && fdps_cd_audio_release_music(ui->cd.audio) != 0) {
        fd2_audio_destroy(ui->cd.audio);
        ui->cd.audio = NULL;
    }
    ui->scene_track = 0;
}

static void play_scene_track(setup *ui, unsigned track) {
    if (!track) {
        stop_desktop_music(ui);
        return;
    }
    if (!ensure_desktop_audio(ui)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Cannot open battle audio");
        return;
    }
    const fdps_cd_result status = fdps_cd_audio_play(&ui->cd, track, 1);
    ui->scene_track = status == FDPS_CD_PLAYED ? track : 0;
    if (status != FDPS_CD_PLAYED && status != FDPS_CD_SILENT) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Cannot play CD%d battle track %02u", ui->disc.active, track);
        stop_desktop_music(ui);
    }
}

static void play_scene_music(setup *ui, fdps_battle_phase phase) {
    /* 敌方行动暂停后重试，仍处于同一阶段。 */
    if (phase == FDPS_PHASE_ENEMY && ui->music_phase == phase) return;
    ui->music_phase = phase;
    const fdps_active_snapshot *snapshot = &ui->session.active.snapshot;
    /* sub_1E3F0 @0x1e3f0 在两方阶段分别调用 sub_30CC0。曲目相同时也从头播放。 */
    if (!snapshot->header.cd_music) {
        stop_desktop_music(ui);
        return;
    }
    if (ui->original_program_known && snapshot->header.stage < FDPS_CAMPAIGN_STAGE_COUNT) {
        unsigned original_track = ui->original_program.battle_tracks[snapshot->header.stage][phase];
        if (original_track) play_scene_track(ui, original_track);
    }
}

static bool read_field_base_saf(const install_archive *misc, const char *name, fdps_saf *clip, uint8_t **bytes) {
    fdps_vfs nested = {0};
    bool loaded = fdps_vfs_open_nested(&nested, misc->file, fdps_vfs_find(&misc->entries, "BASEANI.VFS")) == 0;
    if (loaded) {
        const install_archive base = {.file = misc->file, .entries = nested};
        loaded = read_scene_saf(&base, "MISC.VFS/BASEANI.VFS", name, clip, bytes);
    } else SDL_SetError("Cannot load MISC.VFS/BASEANI.VFS");
    fdps_vfs_close(&nested);
    return loaded;
}

static bool read_field_turn_saf(const install_archive *misc, field_round *round) {
    return read_field_base_saf(misc, "TURN.SAF", &round->clips[FIELD_TURN_SAF], &round->bytes[FIELD_TURN_SAF]);
}

/* sub_23E20 @0x23e20 先绘制保存的镜头和地形栏，再显示当前回合并播放阵营动画。 */
static bool start_field_resume_banner(setup *ui, bool title_dispatch) {
    original_field *field = &ui->field;
    field_round *round = SDL_calloc(1, sizeof(*round));
    if (!round) return SDL_OutOfMemory();
    field->round = round;
    install_archive misc = {0};
    const bool loaded = open_install_archive(&misc, &ui->disc, "MISC.VFS") &&
        read_scene_saf(&misc, "MISC.VFS", round_clips[FIELD_PLAYER_SAF], &round->clips[FIELD_PLAYER_SAF], &round->bytes[FIELD_PLAYER_SAF]) &&
        read_field_turn_saf(&misc, round);
    (void)close_install_archive(&misc);
    if (!loaded) {
        close_field_round(field);
        return false;
    }
    round->step = FIELD_RESUME_BANNER;
    round->measured_banner = !ui->disc_prompt && ui->original_program_known && ui->session.active.snapshot.header.stage == 0;
    field->frame.mode = FDPS_FIELD_HUD;
    field->next_motion = SDL_GetTicks();
    if (round->measured_banner && title_dispatch && ui->title && ui->title->fading) {
        /* sub_23E20 @0x23e20 从标题派发后读取存档、地形和小像，再在 @0x241b5 绘制。
         * 首关实测从派发到起笔约 154.82 ms，其间游戏时钟仍在推进。 */
        const Uint64 dispatch = SDL_MS_TO_NS(ui->title->deadline);
        round->world_draw_ns = dispatch + SDL_US_TO_NS(154820);
        field->next_motion = SDL_NS_TO_MS(round->world_draw_ns + SDL_NS_PER_MS - 1);
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS field resume load dispatch_ns=%" PRIu64 " draw_ns=%" PRIu64,
                     dispatch, round->world_draw_ns);
    }
    return true;
}

static bool initialize_original_field(setup *ui, const fdps_resume_state *state, bool title_resume) {
    original_field *field = &ui->field;
    if (!field->scene) {
        field->scene = fdps_opening_scene_create(&ui->disc);
        if (!field->scene || (title_resume && !fdps_opening_scene_seed_title_resume(field->scene, state)) ||
            !init_game_view(ui, &field->view)) return false;
    }
    fd_vga_core_set_palette(&field->view, state->palette);
    const fdps_saved_cell camera = state->snapshot.header.camera;
    field->frame = (fdps_field_view){.camera_x = camera.x * FDPS_TILE_PREVIEW_SIDE,
                                    .camera_y = camera.y * FDPS_TILE_PREVIEW_SIDE};
    field->next_actor = 0;
    field->landing_actor = 0;
    field->walk_event = FDPS_FIELD_EVENT_DONE;
    field->chest = (field_chest){0};
    field->check_round_after_unit = false;
    field->cursor_key = SDL_SCANCODE_UNKNOWN;
    field->target_focus = (fdps_opening_motion){0};
    field->target_confirm = FIELD_TARGET_SELECT;
    field->walk_queued = false;
    field->rest = FIELD_REST_NONE;
    field->rest_draw_ns = 0;
    field->next_frame = 0;
    field->cursor_draw_ns = 0;
    field->reward = (field_reward){0};
    return true;
}

static void return_to_title(setup *ui) {
    if (ui->disc.selected_roots[0] || ui->disc.selected_roots[1]) {
        /* 主菜单和随后的片头沿用启动设置中的目录。 */
        if (ui->cd.audio && fdps_cd_audio_release_music(ui->cd.audio) != 0) {
            SDL_SetWindowTitle(ui->window, SDL_GetError());
            return;
        }
        if (!inspect(ui, &ui->paths, &(fdps_disc){0})) {
            SDL_SetWindowTitle(ui->window, SDL_GetError());
            return;
        }
    }
    close_field_overlays(&ui->field);
    fdps_session_close(&ui->session);
    enter_original_title(ui);
    if (ui->scene_track) stop_desktop_music(ui);
    /* 返回标题时恢复启动盘的菜单曲目。 */
    if (ui->cd.audio && (ui->disc.active != ui->menu_disc || fd2_audio_music_status(ui->cd.audio) != FD2_AUDIO_MUSIC_PLAYING))
        play_menu_music(ui);
}

static void close_disc_prompt(setup *ui) {
    if (!ui->disc_prompt) return;
    SDL_free(ui->disc_prompt->directory);
    SDL_free(ui->disc_prompt);
    ui->disc_prompt = NULL;
}

/* sub_23E20 @0x23e20 先绘制地形及回合演出，再调 sub_30CC0 @0x30cc0 检查盘号。 */
static bool start_disc_prompt(setup *ui, const fdps_resume_state *pending) {
    original_field *field = &ui->field;
    ui->disc_prompt = SDL_calloc(1, sizeof(*ui->disc_prompt));
    if (!ui->disc_prompt) return SDL_OutOfMemory();
    ui->disc_prompt->resuming = true;
    if (!initialize_original_field(ui, pending, ui->page == DESKTOP_TITLE) ||
        !start_field_resume_banner(ui, false)) {
        close_field_round(field);
        close_disc_prompt(ui);
        return false;
    }
    const unsigned stage = pending->snapshot.header.stage;
    world_raster raster = {field, SDL_GetTicksNS()};
    if (!fdps_opening_scene_draw_resume(field->scene, pending, (unsigned)raster_tick(field, raster.started),
                                       sample_scheduled_raster, &raster, FDPS_RESUME_TERRAIN, NULL, field->view.framebuffer)) {
        close_field_round(field);
        close_disc_prompt(ui);
        return false;
    }
    prepare_world_copy(ui, &field->view, stage, true, raster.started + SDL_US_TO_NS(raster.raster_us + 260u));
    SDL_memcpy(field->round->background, field->view.framebuffer, sizeof(field->round->background));
    return true;
}

/* sub_23E20 @0x23e20：标题继续和战场读档使用同一活动记录。先验证，确认换盘后才替换会话。 */
static bool prepare_original_resume(setup *ui) {
    fdps_active_snapshot snapshot;
    if (!fdps_save_load_active(fdps_save_path(&ui->paths), &snapshot)) return false;
    if (!original_field_stage(ui, snapshot.header.stage))
        return SDL_SetError("Stage %u: original battlefield is unavailable", snapshot.header.stage);
    return fdps_session_begin_active(&ui->session, &snapshot);
}

/* sub_23E20 @0x240e2 把 sub_23050 分配的图标槽写回活动单位 +2，
 * sub_14EA0 @0x150c7 再次保存时会写出这些槽号。预检和换盘取消仍保留原档。 */
static void restore_actor_slots(fdps_resume_state *scene) {
    for (unsigned i = 0; i < scene->snapshot.header.actor_count; ++i)
        scene->snapshot.actors[i].cache_slot = scene->icons.actor_slots[i];
}

static bool commit_original_field(setup *ui, bool show_resume_banner) {
    fdps_session *session = &ui->session;
    if (ui->disc_prompt && ui->disc_prompt->directory &&
        !fdps_resume_select_directory(session->pending, ui->disc_prompt->directory)) return false;
    if (fdps_session_commit(session, ui->cd.audio ? fdps_cd_audio_release_music : NULL, ui->cd.audio) != FDPS_DISC_OK)
        return false;
    if (show_resume_banner || (ui->disc_prompt && ui->disc_prompt->resuming))
        restore_actor_slots(&session->active);
    session->active.snapshot.header.cursor = fdps_resume_field_cursor(&session->active);
    const bool from_title = ui->page == DESKTOP_TITLE;
    ui->page = DESKTOP_SCENE;
    update_title(ui);
    if (!show_resume_banner) {
        ui->field.frame.mode = FDPS_FIELD_FREE;
        play_scene_music(ui, FDPS_PHASE_PLAYER);
        return true;
    }
    return initialize_original_field(ui, &session->active, from_title) && start_field_resume_banner(ui, from_title);
}

/* sub_205B0 @0x205b0 从当前显存留存底图，活动读档和章序结束共用同一换盘框。 */
static void open_disc_notice(setup *ui, Uint64 after_check_ns) {
    field_disc_prompt *prompt = ui->disc_prompt;
    stop_desktop_music(ui);
    SDL_memcpy(prompt->background, ui->field.view.framebuffer, sizeof(prompt->background));
    prompt->slide_draw_ns = after_check_ns + SDL_US_TO_NS(DISC_OPEN_SETUP_US);
    prompt->step = DISC_PROMPT_RESTORE;
}

/* sub_205B0 @0x205b0 和 sub_20820 @0x20820 在完成当帧混色后等待回扫，再复制显存。 */
static bool draw_disc_prompt_slide(original_field *field, field_disc_prompt *prompt, unsigned step, bool restore) {
    const Uint64 started = world_raster_start(prompt->slide_draw_ns);
    uint8_t *pixels = field->view.framebuffer;
    if (restore) SDL_memcpy(pixels, prompt->background, sizeof(prompt->background));
    else if (!fdps_opening_scene_slide_message(field->scene, prompt->background, step, pixels)) return false;
    const bool opening = prompt->step == DISC_PROMPT_OPEN;
    const Uint64 copied = wait_message_copy(field, started, step, opening);
    field->next_motion = SDL_NS_TO_MS(copied);
    prompt->slide_draw_ns = copied + SDL_US_TO_NS(15);
    SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS disc prompt %s slide=%u start_us=%" PRIu64
                 " copy_us=%" PRIu64,
                 opening ? "open" : "close", step, SDL_NS_TO_US(started), SDL_NS_TO_US(copied));
    return true;
}

/* sub_31210 @0x31522 在退出标志置位后仍检盘并播放本关玩家曲目，随后回到主程序。 */
static bool finish_village_quit(setup *ui) {
    field_disc_prompt *prompt = ui->disc_prompt;
    if (fdps_disc_mount_from(&ui->disc, ui->session.target_disc, prompt->directory,
                             ui->cd.audio ? fdps_cd_audio_release_music : NULL, ui->cd.audio) != FDPS_DISC_OK)
        return false;
    play_scene_track(ui, prompt->quit_track);
    ui->done = true;
    ui->result = DESKTOP_CLOSED;
    return true;
}

static bool advance_disc_prompt(setup *ui, Uint64 now) {
    field_disc_prompt *prompt = ui->disc_prompt;
    original_field *field = &ui->field;
    const fdps_resume_state *pending = fdps_resume_pending_scene(ui->session.pending);
    uint8_t *pixels = field->view.framebuffer;
    field->next_motion = now + FIELD_RETRACE_MS;
    switch (prompt->step) {
    case DISC_PROMPT_BACKGROUND:
    case DISC_PROMPT_RESTORE:
        return true;
    case DISC_PROMPT_BANNER:
        /* sub_1EB00 @0x1eb00 等待游戏时钟变化，避免每帧累积宿主唤醒延迟。 */
        field->next_motion = next_field_tick_ms(field, now);
        if (!field->round->cue)
            fdps_opening_scene_store_phase(field->scene, &field->round->clips[FIELD_PLAYER_SAF]);
        if (!field->round->cue || next_field_banner_frame(field)) {
            field->round->cue = true;
            return draw_field_banner(field, pending->snapshot.header.turn, true);
        }
        /* @0x241d0 至 @0x205b0 先复原底图再检盘。首帧还需复制底图并解码空框。 */
        open_disc_notice(ui, field->round->banner_draw_ns - SDL_US_TO_NS(FIELD_BANNER_LOOP_US) +
                             SDL_US_TO_NS(DISC_CHECK_US));
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field resume banner finished");
        close_field_round(field);
        return true;
    case DISC_PROMPT_OPEN:
        if (prompt->frame <= FIELD_MESSAGE_SLIDE_FRAMES)
            return draw_disc_prompt_slide(field, prompt, prompt->frame++, false);
        if (!fdps_opening_scene_disc_notice(field->scene, ui->session.target_disc, false, pixels)) return false;
        prompt->step = DISC_PROMPT_WAIT;
        const Uint64 time_ns = SDL_GetTicksNS();
        const Uint64 counter = SDL_GetPerformanceCounter();
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS disc prompt waits for CD%d game_tick=%" PRIu64 " next_tick_ns=%" PRIu64
                     " time_ns=%" PRIu64 " counter=%" PRIu64 "/%" PRIu64,
                     ui->session.target_disc, field_tick(field, time_ns / SDL_NS_PER_MS),
                     next_game_tick_ns(&field->clock, time_ns), time_ns, counter,
                     SDL_GetPerformanceFrequency());
        return true;
    case DISC_PROMPT_WAIT:
    case DISC_PROMPT_ACK:
        return true;
    case DISC_PROMPT_DELAY: {
        world_raster raster = {field, world_raster_start(prompt->slide_draw_ns)};
        unsigned ready_us = 0;
        /* 标题手工读档可直接进入村庄，此时没有战场地图，收框时沿用黑底。 */
        if (prompt->quitting && ui->session.active.detail.cells) pending = &ui->session.active;
        if (pending && !fdps_opening_scene_draw_resume(field->scene, pending, (unsigned)raster_tick(field, raster.started),
                                                     sample_scheduled_raster, &raster, prompt->close_overlay, &ready_us, prompt->background))
            return false;
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS disc prompt close map start_us=%" PRIu64 " raster_us=%u",
                     SDL_NS_TO_US(raster.started), ready_us);
        /* sub_20820 @0x20820 从地图绘制返回后清空底图、复制视口、分配并解码空框。
         * @0x20854 至 @0x20908 实测约 6.25 ms，之后才开始逐帧混色。 */
        prompt->slide_draw_ns = raster.started + SDL_US_TO_NS(ready_us + 6252u);
        prompt->step = DISC_PROMPT_CLOSE;
        prompt->frame = 1;
        return draw_disc_prompt_slide(field, prompt, FIELD_MESSAGE_SLIDE_FRAMES - 1, false);
    }
    case DISC_PROMPT_CLOSE:
        if (prompt->frame < FIELD_MESSAGE_SLIDE_FRAMES)
            return draw_disc_prompt_slide(field, prompt, FIELD_MESSAGE_SLIDE_FRAMES - 1 - prompt->frame++, false);
        if (prompt->frame++ == FIELD_MESSAGE_SLIDE_FRAMES)
            return draw_disc_prompt_slide(field, prompt, FIELD_MESSAGE_SLIDE_FRAMES, true);
        if (prompt->quitting ? finish_village_quit(ui) : commit_original_field(ui, false)) {
            close_disc_prompt(ui);
        } else {
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS disc prompt rejected CD%d: %s",
                         ui->session.target_disc, SDL_GetError());
            prompt->step = DISC_PROMPT_OPEN;
            prompt->frame = 0;
            prompt->slide_draw_ns += SDL_US_TO_NS(DISC_RETRY_US + DISC_OPEN_SETUP_US - 15u);
            field->next_motion = field_wait_ms(prompt->slide_draw_ns, true);
        }
        return true;
    }
    return false;
}

static bool disc_ready_to_switch(const setup *ui) {
#ifdef SDL_PLATFORM_EMSCRIPTEN
    return true; /* 浏览器导入器已准备两盘。 */
#else
    return ui->disc.zip || ui->session.target_disc == ui->disc.active;
#endif
}

static bool resume_original_field(setup *ui) {
    if (disc_ready_to_switch(ui)) return commit_original_field(ui, true);
    if (!start_disc_prompt(ui, fdps_resume_pending_scene(ui->session.pending))) return false;
    ui->page = DESKTOP_DISC_PROMPT;
    return true;
}

static void close_ending_media(scene_ending *ending) {
    fdps_fmv_close(&ending->playback);
    if (ending->texture) SDL_DestroyTexture(ending->texture);
    SDL_free(ending->video);
    SDL_free(ending->wave);
}

static void close_scene_ending(setup *ui) {
    if (!ui->ending) return;
    close_ending_media(ui->ending);
    SDL_free(ui->ending);
    ui->ending = NULL;
}

static bool open_ending_media(scene_ending *ending, const fdps_disc *disc, const fdps_cutscene *cut) {
    if (fdps_disc_probe(disc, disc->active) != FDPS_DISC_OK)
        return SDL_SetError("A verified disc is required for the ending");
    char *video_path = fdps_disc_path(disc, cut->video);
    char *wave_path = fdps_disc_path(disc, cut->wave);
    size_t video_size, wave_size;
    ending->video = fd2_read_asset_file(video_path, UINT32_MAX, &video_size);
    ending->wave = fd2_read_asset_file(wave_path, UINT32_MAX, &wave_size);
    SDL_free(video_path);
    SDL_free(wave_path);
    if (!ending->video || !ending->wave)
        return SDL_SetError("Cannot read CD%d %s / %s", disc->active, cut->video, cut->wave);
    return fdps_fmv_open(&ending->playback, &ending->view, ending->video, video_size, ending->wave, wave_size);
}

static bool start_scene_ending(setup *ui, const fdps_cutscene *cut) {
    if (!cut) return SDL_SetError("A verified disc is required for the ending");
    scene_ending *ending = SDL_calloc(1, sizeof(*ending));
    if (!ending) return SDL_OutOfMemory();
    ui->ending = ending;
    /* sub_30F40 @0x30f40 调用 sub_3C4A7 停止计时，再启动 FD.EXE。 */
    advance_game_clock(ui, SDL_GetTicksNS());
    ui->field.clock.paused = true;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS ending clock suspended tick=%" PRIu64 " RNG=0x%08" PRIx32,
                 ui->field.clock.ticks, ui->session.field_random_state);
    if (!open_ending_media(ending, &ui->disc, cut)) return false;
    ending->texture = create_scene_texture(ui, SDL_TEXTUREACCESS_STREAMING, VGA_W, VGA_H);
    if (!ending->texture || !ensure_desktop_audio(ui) || !fdps_fmv_start(&ending->playback, ui->cd.audio))
        return false;
    SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS FMV audio source %s/%s",
                 fdps_disc_directory(&ui->disc, ui->disc.active), cut->wave);
    ui->page = DESKTOP_ENDING;
    update_title(ui);
    return true;
}

static void ending_error(setup *ui) {
    ui->result = DESKTOP_ERROR;
    ui->done = true;
}

static void finish_ending(setup *ui) {
    close_scene_ending(ui);
    /* sub_30F40 @0x30f40 清屏恢复地图 DAC，sub_3BA80 @0x3ba80 等待 30 秒。 */
    original_opening *opening = ui->opening;
    if (opening->flow == BAD_ENDING) {
        /* sub_3B8F0 @0x3b981 在演员及 END 影片返回后直接结束。 */
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS bad ending WIN26.DAT completed");
        ui->result = DESKTOP_CLOSED;
        ui->done = true;
        return;
    }
    const fdps_opening_view view = fdps_opening_current(opening->script);
    fd_vga_core_clear(&opening->view, 0);
    fd_vga_core_set_palette(&opening->view, view.scene->palette);
    /* sub_304E0 @0x304e0 恢复 25 Hz 中断，保留计数和随机状态。 */
    ui->field.clock.last_tick_ns = SDL_GetTicksNS();
    ui->field.clock.paused = false;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS ending clock resumed tick=%" PRIu64 " RNG=0x%08" PRIx32,
                 ui->field.clock.ticks, ui->session.field_random_state);
    opening->flow = ENDING_PAUSE;
    opening->next_tick_ns = ui->field.clock.last_tick_ns + 30 * SDL_NS_PER_SECOND;
    ui->page = DESKTOP_OPENING;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS ending movie finished, epilogue delay=30000 ms");
}

static bool poll_ending(setup *ui) {
    switch (fdps_fmv_poll(&ui->ending->playback)) {
    case FDPS_FMV_WAIT: return false;
    case FDPS_FMV_FRAME: return true;
    case FDPS_FMV_FINISHED: finish_ending(ui); return true;
    case FDPS_FMV_ERROR: ending_error(ui); return true;
    }
    return false;
}

static bool choose_disc_directory(setup *ui) {
    fdps_session *session = &ui->session;
    if (!ui->disc_prompt) return false;
    const char *directory = ui->disc_prompt->directory;
    if (!directory) directory = fdps_resume_selected_directory(session->pending);
    ui->picker = fd2_folder_open(ui->window, FD2_PICK_DIRECTORY,
        directory ? directory : fdps_disc_directory(&ui->disc, session->target_disc));
    if (!ui->picker) SDL_SetWindowTitle(ui->window, SDL_GetError());
    return true;
}

static bool poll_picker(setup *ui) {
    fd2_folder_request *request = ui->picker;
    if (!request || !SDL_GetAtomicInt(&request->done)) return false;
    ui->picker = NULL;
    if (*request->error) SDL_SetWindowTitle(ui->window, request->error);
    else if (*request->path && ui->disc_prompt) {
        char *selected = SDL_strdup(request->path);
        if (selected) {
            SDL_free(ui->disc_prompt->directory);
            ui->disc_prompt->directory = selected;
        } else SDL_SetWindowTitle(ui->window, SDL_GetError());
    }
    fd2_folder_release(request);
    return true;
}

static void sync_field_camera(setup *ui) {
    fdps_saved_cell *camera = &ui->session.active.snapshot.header.camera;
    camera->x = (uint8_t)(ui->field.frame.camera_x / FDPS_TILE_PREVIEW_SIDE);
    camera->y = (uint8_t)(ui->field.frame.camera_y / FDPS_TILE_PREVIEW_SIDE);
}

static void play_field_sfx(setup *ui, const char *cue, const char *action) {
    const bool enabled = ui->village ? ui->village->party.header.wave_effects : ui->session.active.snapshot.header.wave_effects;
    if (ui->cd.audio && enabled &&
        fdps_wav_play_misc_sfx(ui->cd.audio, &ui->disc, 0, true, cue, 1.0f, NULL) == 0)
        SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS field %s source MISC.VFS/BASEWAV.VFS/%s", action, cue);
}

static bool move_field_cursor(setup *ui, int dx, int dy) {
    if (!fdps_session_move_field_cursor(&ui->session, dx, dy)) return false;
    if (original_field_active(ui) && (dx || dy)) {
        const fdps_saved_cell cursor = fdps_session_cursor(&ui->session);
        const fdps_saved_active_header *header = &ui->session.active.snapshot.header;
        /* sub_2BAE0 @0x2bbf2 播放光标音效并检查镜头，约 0.47 ms 后开始首关重绘。 */
        if (header->stage == 0 && header->wave_effects && ui->field.cursor_draw_ns)
            ui->field.cursor_draw_ns += SDL_US_TO_NS(475);
        fdps_field_view *field = &ui->field.frame;
        fdps_field_follow_cursor(&ui->session.active.layers[0], cursor, &field->camera_x, &field->camera_y);
        sync_field_camera(ui);
        const fdps_saved_cell camera = ui->session.active.snapshot.header.camera;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field cursor (%u,%u) camera (%u,%u)",
                     (unsigned)cursor.x, (unsigned)cursor.y, (unsigned)camera.x, (unsigned)camera.y);
        play_field_sfx(ui, preview_wav, "cursor");
    }
    return true;
}

static bool move_field_with_key(setup *ui, SDL_Scancode key) {
    switch (key) {
    case SDL_SCANCODE_LEFT: return move_field_cursor(ui, -1, 0);
    case SDL_SCANCODE_RIGHT: return move_field_cursor(ui, 1, 0);
    case SDL_SCANCODE_UP: return move_field_cursor(ui, 0, -1);
    case SDL_SCANCODE_DOWN: return move_field_cursor(ui, 0, 1);
    default: return false;
    }
}

/* sub_15470 @0x15839 在指令完成后分派移动事件编号。 */
static void queue_field_arrival(setup *ui, const fdps_saved_unit *mover) {
    original_field *field = &ui->field;
    if (!mover || !field->scene || field->round) return;
    if (field->walk_event == FDPS_FIELD_EVENT_DONE) {
        if ((mover->flags & FDPS_SAVED_UNIT_ABSENT) || !fdps_save_unit_hp(mover)) return;
        fdps_field_event_action arrival;
        if (!fdps_session_field_arrival(&ui->session, mover->cell, 1, &arrival)) {
            ui->done = true;
            ui->result = DESKTOP_ERROR;
            return;
        }
        if (!arrival.landing) return;
    }
    field->landing_actor = (unsigned)(mover - ui->session.active.snapshot.actors) + 1u;
}

static const fdps_saved_unit *route_mover(const fdps_session *session) {
    return fdps_session_route_cells(session, NULL) > 1 ? fdps_session_route_actor(session) : NULL;
}

static bool confirm_field_attack(setup *ui) {
    const fdps_saved_unit *attacker, *defender;
    /* sub_15D00 @0x15fa7 在目标确认后开始玩家普攻的完整演出。 */
    if (!fdps_session_target_pair(&ui->session, &attacker, &defender) ||
        !prepare_original_duel(ui, attacker, defender, SDL_GetTicksNS()))
        phase_error(ui);
    return true;
}

enum { FIELD_UP, FIELD_LEFT, FIELD_RIGHT, FIELD_DOWN };
enum { FIELD_MENU_STEP_MS = 2, FIELD_WALK_SUBSTEPS = 6 };

static void place_field_camera(setup *ui, fdps_saved_cell cell) {
    fdps_field_view *view = &ui->field.frame;
    fdps_field_focus_camera(&ui->session.active.layers[0], cell, &view->camera_x, &view->camera_y);
    sync_field_camera(ui);
}

/* sub_1D6C0 @0x1d6c0 先保留零生命的单位做倒地转向。 */
static bool read_fall_clip(setup *ui, fdps_saf *clip, uint8_t **bytes) {
    install_archive misc = {0};
    const bool loaded = open_install_archive(&misc, &ui->disc, "MISC.VFS") &&
                        read_field_base_saf(&misc, "EXPLO.SAF", clip, bytes);
    (void)close_install_archive(&misc);
    return loaded;
}

static bool begin_field_fall(setup *ui, Uint64 started) {
    unsigned slots[FDPS_SAVE_ACTOR_CAPACITY];
    const size_t count = fdps_session_field_fallen(&ui->session, slots);
    if (!count) return true;
    field_fall *fall = SDL_calloc(1, sizeof(*fall));
    if (!fall) return SDL_OutOfMemory();
    fall->draw_ns = world_raster_start(started) + SDL_US_TO_NS(70);
    original_field *field = &ui->field;
    field->fall = fall;
    if (!read_fall_clip(ui, &fall->clip, &fall->bytes)) {
        close_field_fall(field);
        return false;
    }
    fall->count = count;
    SDL_memcpy(fall->slots, slots, count * sizeof(*slots));
    fall->resume_mode = field->frame.mode;
    if (fall->resume_mode == FDPS_FIELD_FREE) {
        const fdps_saved_cell cursor = fdps_session_cursor(&ui->session);
        field->frame.cursor_x = cursor.x * FDPS_TILE_PREVIEW_SIDE;
        field->frame.cursor_y = cursor.y * FDPS_TILE_PREVIEW_SIDE;
    }
    field->frame.mode = FDPS_FIELD_PHASE_CURSOR;
    for (size_t i = 0; i < count; ++i)
        ui->session.active.snapshot.actors[slots[i]].bytes_03_04[0] = 0;
    field->next_motion = next_field_tick_ms(field, SDL_GetTicks());
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field collapse: %zu units", count);
    return true;
}

static bool next_field_loss_page(setup *ui) {
    original_field *field = &ui->field;
    fdps_field_view *frame = &field->frame;
    field_defeat *defeat = field->defeat;
    fdps_saved_cell focus = {(uint8_t)(frame->cursor_x / FDPS_TILE_PREVIEW_SIDE),
                             (uint8_t)(frame->cursor_y / FDPS_TILE_PREVIEW_SIDE)};
    const fdps_opening_page_result page =
        fdps_opening_scene_next_dialogue(field->scene, &ui->session.active.snapshot, &focus);
    if (page == FDPS_OPENING_PAGE_ERROR) return false;
    if (page == FDPS_OPENING_PAGE_DONE) {
        /* sub_20820 @0x20820 按地形和单位的绘制顺序取时钟，只绘制一次收框底图。 */
        world_raster raster = {field, world_raster_start(defeat->dialogue_draw_ns)};
        fdps_opening_frame_time time = {.clock = (unsigned)raster_tick(field, raster.started)};
        unsigned ready_us;
        defeat->step = FIELD_LOSS_CLOSE;
        defeat->frame = 0;
        if (!fdps_opening_scene_draw_field_timed(field->scene, &ui->session, frame, &time, sample_scheduled_raster,
                                                   &raster, &ready_us, defeat->background)) return false;
        /* @0x20854 到 @0x2092f：清页，复制视口并解码对白框后才混色。 */
        defeat->dialogue_draw_ns = raster.started + SDL_US_TO_NS(ready_us + FIELD_DIALOGUE_CLOSE_PREPARE_US);
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field defeat close prepared map_end_ns=%" PRIu64
                     " blend_ns=%" PRIu64, raster.started + SDL_US_TO_NS(ready_us), defeat->dialogue_draw_ns);
        wait_field_until(defeat->dialogue_draw_ns);
        return true;
    }
    if (frame->cursor_x != focus.x * FDPS_TILE_PREVIEW_SIDE || frame->cursor_y != focus.y * FDPS_TILE_PREVIEW_SIDE) {
        place_field_camera(ui, focus);
        frame->cursor_x = focus.x * FDPS_TILE_PREVIEW_SIDE;
        frame->cursor_y = focus.y * FDPS_TILE_PREVIEW_SIDE;
    }
    defeat->portrait_drawn = defeat->step == FIELD_LOSS_PAGE_BREAK;
    defeat->step = FIELD_LOSS_TEXT;
    defeat->frame = 0;
    defeat->dialogue_wait = (fdps_frame_wait){0};
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field defeat dialogue FDETXT01.TXT fragment=15");
    return true;
}

static bool finish_field_outcome_round(setup *ui) {
    original_field *field = &ui->field;
    if (field->round) {
        const field_round_step step = field->round->step;
        const int side = step == FIELD_ALLY_STATUS ? 1 : step == FIELD_ENEMY_STATUS ? 0 :
                         step == FIELD_PLAYER_STATUS ? FDPS_PLAYER_SIDE : -1;
        if (side >= 0 && !fdps_session_finish_field_status(&ui->session, (uint8_t)side)) return false;
        close_field_round(field);
    }
    return true;
}

static bool restore_field_after_defeat(setup *ui) {
    const bool from_march = ui->field.round && ui->field.round->from_march;
    if (!finish_field_outcome_round(ui)) return false;
    original_field *field = &ui->field;
    fdps_session *session = &ui->session;
    if (session->field_event_defeat) {
        /* sub_2BAE0 @0x2bae0 在玩家攻击直接触发战败时跳过 sub_2EA10。
         * sub_14AB0 @0x14ab0 仅在行军返回处 0x14d58 额外调用 sub_2DB50 清行动位。
         * 直接结束回合的 0x14e3d 返回后也不清。 */
        const int tile = FDPS_TILE_PREVIEW_SIDE;
        const fdps_saved_cell cursor = {(uint8_t)(field->frame.cursor_x / tile),
                                       (uint8_t)(field->frame.cursor_y / tile)};
        session->active.snapshot.header.cursor = cursor;
        if (from_march) fdps_save_clear_actions(&session->active.snapshot);
        field->frame.mode = FDPS_FIELD_FREE;
        fdps_field_follow_cursor(&session->active.layers[0], cursor, &field->frame.camera_x, &field->frame.camera_y);
        sync_field_camera(ui);
    }
    field->defeat->step = FIELD_LOSS_RESTORE;
    return true;
}

/* sub_3AE80 @0x3ae80、sub_3B3D0 @0x3b3d0 的对白调用 sub_2D7C0 时仍从当前光标开始移镜。
 * 自由操作的光标由会话持有，演出中的逐像素位置才保存在战场帧中。 */
static fdps_opening_view field_story_view(setup *ui) {
    const fdps_field_view *frame = &ui->field.frame;
    fdps_opening_view view = {&ui->session.active, frame->camera_x, frame->camera_y, frame->cursor_x, frame->cursor_y, NULL};
    if (frame->mode == FDPS_FIELD_FREE) {
        const fdps_saved_cell cursor = fdps_session_cursor(&ui->session);
        view.cursor_x = cursor.x * FDPS_TILE_PREVIEW_SIDE;
        view.cursor_y = cursor.y * FDPS_TILE_PREVIEW_SIDE;
    }
    return view;
}

static bool show_field_story_step(setup *ui, const fdps_field_story_step *step, opening_flow flow, bool show_cursor) {
    const fdps_opening_view view = field_story_view(ui);
    const fdps_field_event_action action = {.fragment = step->fragment, .portrait = step->portrait,
                                            .focus_cell = step->focus_cell, .focus_frames = step->focus_frames,
                                            .choice_step = step->kind == FDPS_STORY_QUESTION, .show_cursor = show_cursor};
    return start_field_event(ui, view, action, flow);
}

static bool continue_victory_story(setup *ui, bool refused) {
    fdps_field_story_step step;
    if (!fdps_session_step_victory_story(&ui->session, refused, &step)) return false;
    if (step.kind == FDPS_STORY_DONE)
        return !ui->session.field_victory || check_field_outcome(ui);
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field victory story fragment=%u actors=%u",
                 (unsigned)step.fragment, (unsigned)ui->session.active.snapshot.header.actor_count);
    /* sub_3B800 @0x3b800 的胜后赠礼对白沿用战场光标，收框后继续发放物品。 */
    if (fdps_session_field_outcome(&ui->session) == FDPS_FIELD_VICTORY_DIALOGUE)
        return show_field_story_step(ui, &step, FIELD_VICTORY_DIALOGUE, true);
    return show_field_story_step(ui, &step, FIELD_VICTORY_STORY, step.kind == FDPS_STORY_QUESTION);
}

/* sub_3A3B0 @0x3a3b0 先完成同盟离场对白，再把控制权交给主循环的战败演出。 */
static bool check_field_outcome(setup *ui) {
    /* 标题演示直接循环调用 sub_10010，不进入战役的胜负与交接分派。 */
    if (ui->field.round && ui->field.round->demo.passes) return true;
    uint8_t fragment;
    fdps_field_outcome result;
    if (!fdps_session_check_field_outcome(&ui->session, &result, &fragment)) return false;
    if (result == FDPS_FIELD_UNRESOLVED) return true;
    if (result == FDPS_FIELD_VICTORY_STORY) return continue_victory_story(ui, false);
    if (result == FDPS_FIELD_VICTORY_DIALOGUE) {
        const fdps_opening_view view = field_story_view(ui);
        const fdps_field_event_action action = {.fragment = fragment};
        if (!start_field_event(ui, view, action, FIELD_VICTORY_DIALOGUE)) return false;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field victory dialogue fragment=%u", fragment);
        return true;
    }
    if (result == FDPS_FIELD_WON) {
        if (!finish_field_outcome_round(ui)) return false;
        if (fdps_session_begin_victory_retreat(&ui->session)) {
            if (!begin_field_fall(ui, 0)) return false;
            if (ui->field.fall) return true;
        }
        ui->field.reward.phase = FIELD_REWARD_VICTORY;
        return true;
    }
    original_field *field = &ui->field;
    field_defeat *defeat = SDL_calloc(1, sizeof(*defeat));
    if (!defeat) return SDL_OutOfMemory();
    field->defeat = defeat;
    if (!read_install_saf(&ui->disc, "MISC.VFS", "GAMEOVER.SAF", &defeat->clip, &defeat->bytes)) return false;
    if (defeat->clip.info.entries[FDPS_SAF_FRAMES] != FIELD_GAMEOVER_FRAMES)
        return SDL_SetError("Unexpected GAMEOVER.SAF frame count");
    field->frame.mode = FDPS_FIELD_PHASE_CURSOR;
    if (result == FDPS_FIELD_ALLY_FALLEN) {
        if (!fdps_opening_scene_dialogue(field->scene, ui->session.active.snapshot.header.stage, fragment)) return false;
        SDL_memcpy(defeat->background, field->view.framebuffer, sizeof(defeat->background));
        defeat->step = FIELD_LOSS_OPEN;
        field->next_motion = SDL_GetTicks() + FIELD_RETRACE_MS;
        return true;
    }
    field->next_motion = next_field_tick_ms(field, SDL_GetTicks());
    return restore_field_after_defeat(ui);
}

static bool play_scene_saf_sample(setup *ui, bool enabled, const fdps_saf *saf, unsigned frame, const char *name) {
    if (!ui->cd.audio || !enabled) return true;
    const int played = fdps_saf_play_frame_sfx(ui->cd.audio, saf, frame, 1.0f, NULL);
    if (played < 0) return SDL_SetError("Cannot play %s sample at frame %u", name, frame);
    if (played != FDPS_SAF_SFX_NO_SAMPLE)
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field SFX %s frame=%u", name, frame);
    return true;
}

static bool play_field_saf_sample(setup *ui, const fdps_saf *saf, unsigned frame, const char *name) {
    return play_scene_saf_sample(ui, ui->session.active.snapshot.header.wave_effects, saf, frame, name);
}

static bool play_field_level_sample(setup *ui, Uint64 now, Uint64 *until) {
    *until = now;
    if (!ui->cd.audio || !ui->session.active.snapshot.header.wave_effects) return true;
    install_archive misc = {0};
    if (!open_install_archive(&misc, &ui->disc, "MISC.VFS")) {
        (void)close_install_archive(&misc);
        return false;
    }
    const fdps_vfs_entry *entry = fdps_vfs_find(&misc.entries, "LEVUP.WAV");
    uint8_t *bytes = read_archive_entry(misc.file, entry);
    fdps_wav wave;
    int played = -1;
    if (bytes && fdps_wav_open_mem(&wave, bytes, entry->size) == FDPS_WAV_OK)
        played = fdps_wav_play_sfx(ui->cd.audio, bytes, entry->size, 1.0f, NULL);
    SDL_free(bytes);
    (void)close_install_archive(&misc);
    if (played < 0) return SDL_SetError("Cannot play MISC.VFS/LEVUP.WAV");
    if (played == 0) {
        *until = now + ((Uint64)wave.sample_count * 1000u + wave.sample_rate - 1u) / wave.sample_rate;
        SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS field level source MISC.VFS/LEVUP.WAV");
    }
    return true;
}

static bool finish_field_encounter(setup *ui, Uint64 now, Uint64 started) {
    original_field *field = &ui->field;
    if (ui->session.field_ai_after_spell || ui->session.field_ai_after_item) {
        const bool item = ui->session.field_ai_after_item;
        Uint64 work;
        if (!field->round || !fdps_session_continue_field_ai(&ui->session, &work)) return false;
        field->frame.walking = NULL;
        field->frame.mode = FDPS_FIELD_PHASE;
        field->round->world_draw_ns = world_raster_start(started) + work;
        field->next_motion = SDL_NS_TO_MS(field->round->world_draw_ns + SDL_NS_PER_MS - 1);
        field->round->action = FIELD_AI_PLANNING;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field AI continues after %s actor=%u",
                     item ? "item" : "spell", field->round->actor);
        return true;
    }
    if (ui->session.field_attack_actor) {
        const unsigned actor = ui->session.field_attack_actor - 1;
        fdps_session_finish_field_attack(&ui->session);
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field attack committed");
        if (field->round) {
            /* sub_12C10 @0x12c10 隐藏光标，sub_10010 @0x10010 在行动位提交后调用 sub_2BEB0。 */
            field->frame.mode = FDPS_FIELD_PHASE;
            field->next_motion = next_field_tick_ms(field, now);
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field AI attack returns unit=%u cursor=(%d,%d) camera=(%d,%d) flags=0x%02x tick=%" PRIu64,
                         actor, field->frame.cursor_x, field->frame.cursor_y,
                         field->frame.camera_x, field->frame.camera_y,
                         (unsigned)ui->session.active.snapshot.actors[actor].flags, now);
            const fdps_field_outcome outcome = fdps_session_field_outcome(&ui->session);
            if (outcome == FDPS_FIELD_WON) {
                /* sub_10010 @0x10010 在 0x10749 回场并完成共享等待，再由 sub_2BAE0 @0x2be8c 提交最终画面。 */
                field->round->world_publish = FIELD_WORLD_PUBLISH;
                field->reward.phase = FIELD_REWARD_AI_VICTORY;
                return true;
            }
            if (outcome == FDPS_FIELD_UNRESOLVED) {
                /* sub_10010 @0x10749 在倒地和奖励结束后也先合成战场并完成回扫等待，再交给下一单位。 */
                field->round->world_draw_ns = world_raster_start(started);
                field->round->world_publish = FIELD_WORLD_AI_ACTION;
            }
        }
    }
    return ui->field.landing_actor || check_field_outcome(ui);
}

/* sub_1D990 @0x1d990 先执行倒地单位的掉落，再交给 sub_1DD30。 */
static bool start_field_loot(setup *ui, const fdps_field_loot *loot, Uint64 now, Uint64 started) {
    original_field *field = &ui->field;
    field_reward *reward = &field->reward;
    const fdps_saved_unit *recipient = &ui->session.active.snapshot.actors[reward->loot_actor];
    const bool item = loot->kind == FDPS_FIELD_LOOT_ITEM;
    if (loot->value < 0 || (item && loot->value >= FDPS_ITEM_COUNT))
        return SDL_SetError("Unsupported field loot value %d for type %u", (int)loot->value, (unsigned)loot->kind);
    const fdps_text_values values = {
        .common = {{.fragment = 201u + (unsigned)loot->value, .present = item}},
        .decimal_glyphs = &decimal_glyphs, .number = loot->value
    };
    const unsigned fragment = reward->loot_message == FIELD_LOOT_REPLACE ? 487u :
                              reward->loot_message == FIELD_LOOT_DISCARDED ? 488u : item ? 486u : 489u;
    /* sub_1DD30 @0x1e353 在经验结算后恢复光标，sub_1D990 @0x1d990 的连续掉落对白沿用战场状态。 */
    const bool cursor = field->frame.mode == FDPS_FIELD_FREE || field->frame.mode == FDPS_FIELD_PHASE_CURSOR ||
                        field->frame.mode == FDPS_FIELD_PHASE_ITEM_CURSOR || field->frame.mode == FDPS_FIELD_PHASE_SPELL_CURSOR;
    if (!fdps_opening_scene_common_dialogue(field->scene, fragment, recipient->icon_id, cursor, &values)) return false;
    SDL_memcpy(reward->background, field->view.framebuffer, sizeof(reward->background));
    reward->phase = FIELD_REWARD_LOOT_OPEN;
    reward->tick = 0;
    reward->acknowledged = false;
    reward->loot_refused = false;
    reward->published = false;
    /* sub_1D990 @0x1d990 紧接前一幅战场画面。各帧沿用复制完成时刻，宿主调度延迟不累加。 */
    reward->draw_ns = started ? started : SDL_GetTicksNS();
    field->frame.mode = cursor ? FDPS_FIELD_PHASE_CURSOR : FDPS_FIELD_PHASE;
    field->next_motion = now;
    return true;
}

/* sub_1DD30 @0x1dd30 在经验浮字前隐藏光标、移动镜头到经验获得者。 */
static bool begin_field_reward(setup *ui, Uint64 now, Uint64 started) {
    original_field *field = &ui->field;
    field_reward *reward = &field->reward;
    fdps_active_snapshot *snapshot = &ui->session.active.snapshot;
    for (; !(reward->experience_first && reward->amount) && reward->loot_next < reward->loot_count; ++reward->loot_next) {
        const fdps_field_loot *loot = &reward->loot[reward->loot_next];
        /* 首关的同盟倒地对白及战败由 sub_3A3B0 对应的关卡交接处理。 */
        if (!snapshot->header.stage && loot->source == 2 && loot->kind == 5 && loot->value == 15) continue;
        if (loot->kind == FDPS_FIELD_LOOT_EVENT) {
            fdps_field_story_step step;
            do {
                if (!fdps_session_step_fallen_event(&ui->session, loot, reward->loot_actor, &reward->fallen_story,
                                                    reward->fallen_refused, &step))
                    return false;
                reward->fallen_refused = false;
                if (step.kind == FDPS_STORY_COLLAPSE) {
                    if (!begin_field_fall(ui, started)) return false;
                    if (field->fall) return true;
                }
            } while (step.kind == FDPS_STORY_COLLAPSE);
            if (step.kind != FDPS_STORY_DONE) {
                if (!show_field_story_step(ui, &step, FIELD_FALL_EVENT, false)) return false;
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS fallen event %d dialogue fragment=%u actors=%u",
                             (int)loot->value, (unsigned)step.fragment, (unsigned)snapshot->header.actor_count);
                return true;
            }
            reward->fallen_story = (fdps_field_story){0};
            continue;
        }
        const bool result = loot->kind == FDPS_FIELD_LOOT_VICTORY || loot->kind == FDPS_FIELD_LOOT_DEFEAT;
        const bool has_dialogue = loot->value != -1 && loot->value != UINT8_MAX;
        /* sub_1D990 @0x1dced 播放类型 3、4、5 的对白。胜负在 sub_1FF60 返回后写入。 */
        if (has_dialogue && (loot->kind == FDPS_FIELD_LOOT_DIALOGUE || (result && !reward->result_dialogue_shown))) {
            if (loot->value < 0 || loot->value > UINT8_MAX || loot->source >= snapshot->header.actor_count ||
                !(snapshot->actors[loot->source].flags & FDPS_SAVED_UNIT_ABSENT) || fdps_save_unit_hp(&snapshot->actors[loot->source]))
                return SDL_SetError("Invalid fallen dialogue %d for unit %u", (int)loot->value, loot->source);
            const fdps_field_story_step step = {.kind = FDPS_STORY_DIALOGUE, .fragment = (uint8_t)loot->value};
            /* sub_1D990 @0x1dced 在当前战场直接显示台词，保留攻击者的光标。 */
            if (!show_field_story_step(ui, &step, FIELD_FALL_EVENT, true)) return false;
            if (result) reward->result_dialogue_shown = true;
            else ++reward->loot_next;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS fallen unit=%u dialogue fragment=%d", loot->source, (int)loot->value);
            return true;
        }
        if (loot->kind == FDPS_FIELD_LOOT_DIALOGUE) continue;
        if (result) {
            if (!fdps_session_commit_fallen_result(&ui->session, loot)) return false;
            reward->result_dialogue_shown = false;
            continue;
        }
        if (loot->kind != FDPS_FIELD_LOOT_ITEM && loot->kind != FDPS_FIELD_LOOT_FUNDS)
            return SDL_SetError("Unsupported field defeat event %u (unit %u, value %d)",
                                (unsigned)loot->kind, loot->source, (int)loot->value);
        const fdps_saved_unit *recipient = &snapshot->actors[reward->loot_actor];
        if (recipient->side != FDPS_PLAYER_SIDE || (recipient->flags & FDPS_SAVED_UNIT_ABSENT)) break;
        reward->loot_message = FIELD_LOOT_RECEIPT;
        reward->loot_full = false;
        return start_field_loot(ui, loot, now, started);
    }
    if (!reward->amount) {
        if (reward->damage_item) {
            const fdps_saved_unit *mover = route_mover(&ui->session);
            if (!fdps_session_commit_field_cure(&ui->session)) return false;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field item committed id=%u", reward->damage_item);
            *reward = (field_reward){0};
            if (field->round) {
                if (ui->session.field_ai_after_item) return finish_field_encounter(ui, now, started);
                field->frame.walking = NULL;
                ++field->round->actor;
                field->frame.mode = FDPS_FIELD_PHASE;
                return check_field_outcome(ui);
            }
            return finish_player_field_item(ui, mover);
        }
        if (reward->phase != FIELD_REWARD_QUEUED) {
            field->frame.mode = field->round ? FDPS_FIELD_PHASE_CURSOR : FDPS_FIELD_FREE;
        }
        *reward = (field_reward){0};
        return finish_field_encounter(ui, now, started);
    }
    const fdps_saved_unit *actor = &snapshot->actors[reward->actor];
    snapshot->header.cursor = actor->cell;
    field->frame.cursor_x = actor->cell.x * FDPS_TILE_PREVIEW_SIDE;
    field->frame.cursor_y = actor->cell.y * FDPS_TILE_PREVIEW_SIDE;
    if (field->round) {
        field->round->focus_x = field->frame.cursor_x;
        field->round->focus_y = field->frame.cursor_y;
    }
    place_field_camera(ui, actor->cell);
    field->frame.mode = FDPS_FIELD_PHASE;
    reward->phase = FIELD_REWARD_EXPERIENCE;
    reward->tick = 0;
    reward->acknowledged = false;
    reward->published = false;
    reward->wait = (fdps_frame_wait){.tick = UINT64_MAX};
    /* @0x1dd30 至 @0x1decf：准备标签和数字的首帧开销实测约 0.19 ms。 */
    reward->draw_ns = (started ? started : SDL_GetTicksNS()) + SDL_US_TO_NS(190);
    field->next_motion = now;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field experience actor=%u amount=%u tick=%" PRIu64 " game_tick=%" PRIu64,
                 reward->actor, (unsigned)reward->amount, now, field_tick(field, now));
    return true;
}

static bool finish_field_loot(setup *ui, Uint64 now) {
    field_reward *reward = &ui->field.reward;
    const fdps_field_loot *loot = &reward->loot[reward->loot_next];
    if (loot->kind == FDPS_FIELD_LOOT_FUNDS && loot->value &&
        !fdps_session_adjust_funds(&ui->session, loot->value)) return false;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field loot finished actor=%u kind=%u value=%d funds=%" PRIu32,
                 reward->loot_actor, (unsigned)loot->kind, (int)loot->value, fdps_session_funds(&ui->session));
    ++reward->loot_next;
    return begin_field_reward(ui, now, reward->phase == FIELD_REWARD_LOOT_CLOSE ? reward->draw_ns : 0);
}

static bool advance_field_loot(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    field_reward *reward = &field->reward;
    const fdps_field_loot *loot = &reward->loot[reward->loot_next];
    const bool item = loot->kind == FDPS_FIELD_LOOT_ITEM;
    if (reward->phase == FIELD_REWARD_LOOT_DELAY) return start_field_loot(ui, loot, now, 0);
    if (reward->phase == FIELD_REWARD_LOOT_SELECT)
        return field->menu_motion == FIELD_MENU_WAITING || advance_field_inventory(ui, now);
    reward->published = false;
    if (reward->phase == FIELD_REWARD_LOOT_WAIT) {
        const unsigned limit = item && reward->loot_message == FIELD_LOOT_RECEIPT ?
                               FIELD_ITEM_REWARD_TICKS : FIELD_FUNDS_REWARD_TICKS;
        const bool choosing = reward->loot_message == FIELD_LOOT_REPLACE;
        reward->clock = (unsigned)(choosing ? field_tick(field, now) : raster_tick(field, reward->draw_ns));
        resume_frame_wait(&reward->wait, reward->clock);
        if (!reward->acknowledged && (reward->loot_message == FIELD_LOOT_REPLACE || ++reward->tick < limit)) return true;
        const fdps_field_view *frame = &field->frame;
        const fdps_opening_view view = {&ui->session.active, frame->camera_x, frame->camera_y,
                                        frame->cursor_x, frame->cursor_y, NULL};
        /* sub_20820 @0x20820 用同一张重新取时的战场底图收框。 */
        world_raster raster = {field, choosing ? SDL_GetTicksNS() : reward->draw_ns};
        const unsigned clock = (unsigned)raster_tick(field, raster.started);
        unsigned ready_us;
        if (!fdps_opening_scene_draw_dialogue_timed(field->scene, view, clock, 0,
                                                   FDPS_OPENING_DIALOGUE_CLOSED, sample_scheduled_raster,
                                                   &raster, &ready_us, reward->background))
            return false;
        reward->draw_ns = raster.started + SDL_US_TO_NS(ready_us);
        wait_field_until(reward->draw_ns);
        reward->phase = FIELD_REWARD_LOOT_CLOSE;
        reward->tick = 0;
        return true;
    }
    if (reward->phase != FIELD_REWARD_LOOT_TEXT && ++reward->tick <= FIELD_MESSAGE_SLIDE_FRAMES) return true;
    if (reward->phase == FIELD_REWARD_LOOT_OPEN && reward->loot_message != FIELD_LOOT_REPLACE) {
        reward->phase = FIELD_REWARD_LOOT_TEXT;
        reward->tick = 0;
        return true;
    }
    if (reward->phase != FIELD_REWARD_LOOT_CLOSE) {
        if (item && reward->loot_message == FIELD_LOOT_RECEIPT) {
            bool awarded;
            if (!fdps_session_award_item(&ui->session, reward->loot_actor, (unsigned)loot->value, true, &awarded))
                return false;
            reward->loot_full = !awarded;
        }
        reward->phase = FIELD_REWARD_LOOT_WAIT;
        reward->tick = reward->clock = 0;
        reward->wait = (fdps_frame_wait){0};
        if (reward->loot_message == FIELD_LOOT_RECEIPT)
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field loot ready actor=%u kind=%u value=%d funds=%" PRIu32,
                         reward->loot_actor, (unsigned)loot->kind, (int)loot->value, fdps_session_funds(&ui->session));
        else SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field loot %s",
                          reward->loot_message == FIELD_LOOT_REPLACE ? "replacement prompt" : "discarded");
        return true;
    }
    if (reward->loot_full && reward->loot_message == FIELD_LOOT_RECEIPT) {
        reward->loot_message = FIELD_LOOT_REPLACE;
        reward->phase = FIELD_REWARD_LOOT_DELAY;
        field->next_motion = now + 100;
        return true;
    }
    if (reward->loot_message == FIELD_LOOT_REPLACE) {
        if (reward->loot_refused) {
            reward->loot_message = FIELD_LOOT_DISCARDED;
            return start_field_loot(ui, loot, now, 0);
        }
        const fdps_saved_unit *actor = &ui->session.active.snapshot.actors[reward->loot_actor];
        if (!reward->damage_item) {
            field->frame.walking = actor;
            field->frame.walking_cell = actor->cell;
            field->frame.facing = actor->bytes_03_04[0];
            field->frame.substep = actor->bytes_03_04[1];
        }
        reward->phase = FIELD_REWARD_LOOT_SELECT;
        return start_field_inventory(ui, actor, 0);
    }
    return finish_field_loot(ui, now);
}

static bool advance_field_reward(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    field_reward *reward = &field->reward;
    if (reward->phase == FIELD_REWARD_VICTORY_PRESENTED) {
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field victory wait completed clock=%" PRIu64,
                     field->world_wait.tick);
        return start_field_victory(ui);
    }
    if (reward->phase == FIELD_REWARD_AI_VICTORY) {
        reward->phase = FIELD_REWARD_QUEUED;
        return check_field_outcome(ui);
    }
    if (reward->phase == FIELD_REWARD_LOOT_OPEN || reward->phase == FIELD_REWARD_LOOT_TEXT ||
        reward->phase == FIELD_REWARD_LOOT_WAIT ||
        reward->phase == FIELD_REWARD_LOOT_CLOSE || reward->phase == FIELD_REWARD_LOOT_DELAY ||
        reward->phase == FIELD_REWARD_LOOT_SELECT) return advance_field_loot(ui, now);
    fdps_saved_unit *actor = &ui->session.active.snapshot.actors[reward->actor];
    if (reward->phase == FIELD_REWARD_EXPERIENCE) {
        resume_frame_wait(&reward->wait, raster_tick(field, reward->draw_ns));
        reward->published = false;
        if (++reward->tick < FIELD_EXPERIENCE_TICKS) return true;
        const fdps_saved_unit before = *actor;
        const bool level = before.experience + reward->amount >= FDPS_EXPERIENCE_PER_LEVEL;
        if (level && !play_field_level_sample(ui, now, &reward->audio_until)) return false;
        const uint32_t random = ui->session.field_random_state;
        if (!fdps_session_apply_field_growth(&ui->session, reward->actor, reward->amount, &reward->balance)) return false;
        if (actor->level != before.level) {
            if (!fdps_opening_scene_prepare_level(field->scene, &before, actor)) return false;
            reward->phase = FIELD_REWARD_LEVEL;
            reward->tick = 0;
            /* sub_1DD30 @0x1dd30 的小像采用上一轮等待取得的时钟，升级计算和重绘不推进它。 */
            reward->clock = (unsigned)reward->wait.tick;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field level ready actor=%u level=%u RNG=0x%08" PRIx32 " tick=%" PRIu64
                         " game_tick=%" PRIu64,
                         reward->actor, (unsigned)actor->level, random, now, field_tick(field, now));
            return true;
        }
    } else {
        if (!reward->acknowledged && ++reward->tick < FIELD_LEVEL_TICKS) {
            reward->clock = (unsigned)field_tick(field, now);
            return true;
        }
        reward->acknowledged = true;
        if (now < reward->audio_until) return true;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field level dismissed actor=%u tick=%" PRIu64,
                     reward->actor, now);
    }
    const Uint64 started = reward->phase == FIELD_REWARD_EXPERIENCE ? reward->draw_ns : 0;
    actor->experience = reward->balance;
    reward->amount = 0;
    reward->phase = FIELD_REWARD_QUEUED;
    field->frame.mode = field->round ? FDPS_FIELD_PHASE_CURSOR : FDPS_FIELD_FREE;
    return begin_field_reward(ui, now, started);
}

static bool advance_field_fall(setup *ui) {
    original_field *field = &ui->field;
    field_fall *fall = field->fall;
    fall->published = false;
    if (++fall->tick < FIELD_FALL_SPIN_TICKS) {
        for (size_t i = 0; i < fall->count; ++i)
            ui->session.active.snapshot.actors[fall->slots[i]].bytes_03_04[0] = (uint8_t)(fall->tick % 4);
        return true;
    }
    const unsigned frame = fall->tick - FIELD_FALL_SPIN_TICKS;
    if (frame == 0) {
        fdps_session_remove_field_fallen(&ui->session, fall->slots, fall->count);
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field units removed: %zu palette=%u",
                     fall->count, ui->terrain_palette.phase);
    }
    if (frame < fall->clip.info.entries[FDPS_SAF_FRAMES])
        return play_field_saf_sample(ui, &fall->clip, frame, "MISC.VFS/BASEANI.VFS/EXPLO.SAF");
    const Uint64 started = fall->draw_ns;
    field->frame.mode = fall->resume_mode;
    close_field_fall(field);
    return begin_field_reward(ui, SDL_GetTicks(), started);
}

/* sub_2A960 @0x2a960 从第 1 帧开始，在最后一帧混色后才接收按键。 */
static bool advance_field_defeat(setup *ui) {
    original_field *field = &ui->field;
    field_defeat *defeat = field->defeat;
    defeat->published = false;
    switch (defeat->step) {
    case FIELD_LOSS_OPEN:
        /* sub_205B0 @0x205b0 在最后一次混色之后再画一次空对白框。 */
        if (++defeat->frame > FIELD_MESSAGE_SLIDE_FRAMES) return next_field_loss_page(ui);
        return true;
    case FIELD_LOSS_TEXT:
        defeat->step = FIELD_LOSS_DIALOGUE;
        return true;
    case FIELD_LOSS_DIALOGUE:
        /* sub_203D0 @0x203d0 从箭头第 0 帧开始，每次等待结束后才读取按键。 */
        if (!defeat->page_advance && ++defeat->frame < FIELD_MESSAGE_WAIT_TICKS) return true;
        defeat->page_advance = false;
        if (fdps_opening_scene_dialogue_has_page_break(field->scene)) {
            defeat->step = FIELD_LOSS_PAGE_BREAK;
            return true;
        }
        return next_field_loss_page(ui);
    case FIELD_LOSS_PAGE_BREAK:
        return next_field_loss_page(ui);
    case FIELD_LOSS_CLOSE:
        if (++defeat->frame > FIELD_MESSAGE_SLIDE_FRAMES) return restore_field_after_defeat(ui);
        return true;
    case FIELD_LOSS_RESTORE:
        defeat->frame = 1;
        defeat->step = FIELD_LOSS_ANIMATE;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field defeat MISC.VFS/GAMEOVER.SAF begins");
        break;
    case FIELD_LOSS_ANIMATE:
        if (++defeat->frame == FIELD_GAMEOVER_FRAMES) {
            defeat->frame = 0;
            defeat->step = FIELD_LOSS_FADE;
            return true;
        }
        break;
    case FIELD_LOSS_FADE:
        if (++defeat->frame == FIELD_GAMEOVER_FADE_TICKS) {
            defeat->step = FIELD_LOSS_WAIT;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field defeat waits for key");
        }
        return true;
    case FIELD_LOSS_WAIT:
        return true;
    }
    fdps_saf_frame frame;
    if (fdps_saf_read_frame(&defeat->clip, defeat->frame, &frame) != 0)
        return SDL_SetError("Cannot time original defeat SAF frame %u", defeat->frame);
    field->next_motion += (Uint64)(SDL_max(1, frame.duration_ticks) - 1) * GAME_TICK_MS;
    return play_field_saf_sample(ui, &defeat->clip, defeat->frame, "MISC.VFS/GAMEOVER.SAF");
}

/* sub_30790 @0x30790 在推进 25 Hz 游戏时钟时也推进 Watcom 随机流。 */
static void advance_game_clock(setup *ui, Uint64 now_ns) {
    fdps_game_clock *clock = &ui->field.clock;
    const Uint64 ticks = elapsed_game_ticks(clock, now_ns);
    fdps_field_random_advance(&ui->session.field_random_state, ticks);
    clock->last_tick_ns += ticks * FIELD_TICK_NS;
    clock->ticks += ticks;
}

static bool commit_original_duel(setup *ui, fdps_attack_animation *result) {
    fdps_session *session = &ui->session;
    const fdps_saved_unit *mover = route_mover(session);
    if (!fdps_session_commit_field_encounter(session, result)) return false;
    ui->field.frame.walking = NULL;
    if (ui->field.round) {
        ui->field.frame.mode = FDPS_FIELD_PHASE;
        ++ui->field.round->actor;
    } else {
        ui->field.frame.mode = FDPS_FIELD_FREE;
        place_field_camera(ui, fdps_session_cursor(session));
        queue_field_arrival(ui, mover);
    }
    return true;
}

static bool finish_duel_presentation(setup *ui, const fdps_attack_animation *result, Uint64 now, Uint64 started) {
    field_reward *reward = &ui->field.reward;
    /* 玩家 sub_15D00 @0x15fdf 先结算经验再分派掉落。电脑 sub_12E50 @0x12ffc 顺序相反。 */
    reward->experience_first = ui->field.round == NULL;
    reward->actor = result->experience_actor;
    reward->amount = result->experience;
    reward->loot_actor = result->loot_actor;
    reward->loot_count = fdps_session_field_loot(&ui->session, reward->loot);
    /* sub_18D60 @0x18d60 从战斗画面返回时重新写入战场基色。 */
    fd_vga_core_set_palette(&ui->field.view, ui->session.active.palette);
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field encounter finished tick=%" PRIu64, now);
    if (begin_field_fall(ui, started) && (ui->field.fall || begin_field_reward(ui, now, started))) return true;
    ui->result = DESKTOP_ERROR;
    ui->done = true;
    return false;
}

static bool read_short_attack(setup *ui, field_short_attack *attack) {
    install_archive misc = {0};
    bool ok = open_install_archive(&misc, &ui->disc, "MISC.VFS");
    if (ok) {
        const fdps_vfs_entry *entry = fdps_vfs_find(&misc.entries, "EASYBAR.CEL");
        uint8_t *bytes = read_archive_entry(misc.file, entry);
        fdps_cel cel;
        ok = bytes && fdps_cel_open(&cel, bytes, entry->size) == 0 &&
             cel.info.width == FDPS_SHORT_BAR_WIDTH && cel.info.height == FDPS_SHORT_BAR_HEIGHT &&
             cel.info.frames == SDL_arraysize(attack->bars);
        for (unsigned i = 0; ok && i < SDL_arraysize(attack->bars); ++i)
            ok = fdps_cel_decode(&cel, i, attack->bars[i], FDPS_SHORT_BAR_WIDTH, sizeof(attack->bars[i])) == 0;
        SDL_free(bytes);
        if (!ok) SDL_SetError("Invalid MISC.VFS/EASYBAR.CEL");
    }
    if (ok) ok = read_field_base_saf(&misc, "EASYANI.SAF", &attack->clip, &attack->bytes);
    (void)close_install_archive(&misc);
    return ok;
}

/* sub_1D5D0 @0x1d5d0 选血条的左右、上下位置，地图在 (4,4) 投影到显存。 */
static void place_short_bar(field_short_attack *attack, unsigned unit, const fdps_field_view *field, unsigned facing) {
    const fdps_saved_cell cell = attack->cells[unit];
    int x = cell.x * FDPS_TILE_PREVIEW_SIDE - field->camera_x + 4;
    int y = cell.y * FDPS_TILE_PREVIEW_SIDE - field->camera_y;
    if (facing < 2) {
        x += x + 69 >= 315 ? -45 : 24;
        y += y - 16 <= 4 ? 5 : -16;
    } else {
        x += x - 44 <= 4 ? 28 : -44;
        y += y + 22 >= 195 ? 5 : 22;
    }
    attack->x[unit] = x + 4;
    attack->y[unit] = y + 4;
}

static bool begin_short_strike(setup *ui, Uint64 started) {
    original_field *field = &ui->field;
    field_short_attack *attack = &field->round->short_attack;
    attack->step = fdps_session_field_attack_next(&ui->session);
    attack->frame = 0;
    attack->phase = SHORT_ATTACK_SAF;
    attack->published = false;
    attack->wait = (fdps_frame_wait){.tick = raster_tick(field, started)};
    advance_game_clock(ui, started);
    return fdps_session_prepare_short_strike(&ui->session, attack->step);
}

static bool begin_short_impact(setup *ui, field_short_attack *attack, bool critical_shown) {
    if (!critical_shown) {
        bool critical;
        if (!fdps_session_short_aim(&ui->session, attack->step, &critical)) return false;
        if (critical) {
            attack->phase = SHORT_ATTACK_CRITICAL;
            attack->frame = 0;
            return true;
        }
    }
    fdps_attack_hit hit;
    if (!fdps_session_roll_field_attack(&ui->session, attack->step, &hit)) return false;
    const unsigned target = 1u - (unsigned)attack->step;
    attack->width = short_bar_width(attack, target);
    attack->hp[target] = hit.remaining_hp;
    attack->final_width = short_bar_width(attack, target);
    attack->phase = SHORT_ATTACK_HP;
    return true;
}

static bool advance_short_attack(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    field_short_attack *attack = &field->round->short_attack;
    if (!attack->published) return true;
    const Uint64 started = world_raster_start(0);
    attack->published = false;
    if (attack->phase == SHORT_ATTACK_HP) {
        if (attack->width > attack->final_width) {
            --attack->width;
            return true;
        }
        if (fdps_session_field_attack_next(&ui->session) != FDPS_FIELD_ATTACK_DONE)
            return begin_short_strike(ui, started);
        fdps_attack_animation result;
        advance_game_clock(ui, started);
        close_short_attack(field);
        return commit_original_duel(ui, &result) && finish_duel_presentation(ui, &result, now, 0);
    }
    if (attack->phase == SHORT_ATTACK_STATUS || attack->phase == SHORT_ATTACK_CRITICAL) {
        const bool critical = attack->phase == SHORT_ATTACK_CRITICAL;
        if (++attack->frame < (critical ? 3u : 4u)) return true;
        SDL_memcpy(field->view.dac, attack->base_dac, VGA_PALETTE_SIZE);
        advance_game_clock(ui, started);
        return begin_short_impact(ui, attack, critical);
    }
    resume_frame_wait(&attack->wait, raster_tick(field, started));
    if (attack->phase == SHORT_ATTACK_REFRESH) {
        if (attack->counter) {
            const fdps_saved_unit *attacker, *defender;
            if (!fdps_session_target_pair(&ui->session, &attacker, &defender)) return false;
            field->frame.turned_actor = defender;
            field->frame.turned_facing = (field->frame.facing + 2) & 3u;
        }
        attack->phase = SHORT_ATTACK_INTRO;
        return true;
    }
    if (attack->phase == SHORT_ATTACK_INTRO) {
        if (++attack->frame > FDPS_SHORT_BAR_INTRO) return begin_short_strike(ui, started);
        return true;
    }
    if (++attack->frame < attack->clip.info.entries[FDPS_SAF_FRAMES]) return true;
    /* sub_1C520 @0x1c520 等地图出手结束才投状态、命中和伤害，闪光期间保留原画面。 */
    advance_game_clock(ui, started);
    SDL_memcpy(attack->base_dac, field->view.dac, VGA_PALETTE_SIZE);
    bool inflicted;
    if (!fdps_session_short_weapon_status(&ui->session, attack->step, &inflicted)) return false;
    if (!inflicted) return begin_short_impact(ui, attack, false);
    attack->phase = SHORT_ATTACK_STATUS;
    attack->frame = 0;
    return true;
}

/* sub_12E50 @0x12e50 在 0x12ecc 检查存档开关，非零时在 0x12fd2 调用 sub_18D60。 */
static bool start_ai_physical_encounter(setup *ui, const fdps_saved_unit *attacker, const fdps_saved_unit *defender,
                                        Uint64 started) {
    if (ui->session.active.snapshot.header.battle_animations != 0)
        return prepare_original_duel(ui, attacker, defender, started);
    original_field *field = &ui->field;
    field_short_attack *attack = &field->round->short_attack;
    if (!read_short_attack(ui, attack) ||
        !fdps_session_field_counter_available(&ui->session, &attack->counter) ||
        !fdps_session_begin_field_attack(&ui->session)) return false;
    attack->cells[0] = field->frame.walking_cell;
    attack->cells[1] = defender->cell;
    const fdps_saved_unit *units[2] = {attacker, defender};
    for (unsigned i = 0; i < SDL_arraysize(units); ++i) {
        attack->hp[i] = fdps_save_unit_hp(units[i]);
        attack->maximum[i] = fdps_save_unit_max_hp(units[i]);
        attack->colors[i] = units[i]->side ? 1 : 2;
    }
    /* 0x12f13 只转动可反击的目标，动作提交前不改实际单位记录。 */
    place_short_bar(attack, 0, &field->frame, field->frame.facing);
    place_short_bar(attack, 1, &field->frame,
                    attack->counter ? (field->frame.facing + 2) & 3u : defender->bytes_03_04[0]);
    field->frame.mode = FDPS_FIELD_PHASE;
    attack->wait.tick = raster_tick(field, started);
    return true;
}

static void field_round_error(setup *ui) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "FDPS field round: %s", SDL_GetError());
    if (ui->field.round->demo.passes) {
        ui->result = DESKTOP_ERROR;
        ui->done = true;
    }
    SDL_SetWindowTitle(ui->window, SDL_GetError());
    ui->field.round->failed = true;
    ui->field.round->cue = false;
    close_short_attack(&ui->field);
    ui->field.frame.mode = FDPS_FIELD_PHASE;
    ui->field.frame.walking = NULL;
    fdps_session_cancel_route(&ui->session);
}

/* sub_1E3F0 @0x1e3f0 依次处理同盟、敌方和玩家阵营，玩家回合开始前递增回合号。 */
static bool begin_field_round(setup *ui, Uint64 now, Uint64 started) {
    original_field *field = &ui->field;
    field_round *round = SDL_calloc(1, sizeof(*round));
    if (!round) return SDL_OutOfMemory();
    round->step = FIELD_ROUND_REFRESH;
    round->measured_banner = ui->original_program_known && ui->session.active.snapshot.header.stage == 0;
    round->world_publish = FIELD_WORLD_PUBLISH;
    round->world_draw_ns = started;
    const fdps_saved_cell cursor = fdps_session_cursor(&ui->session);
    round->focus_x = cursor.x * FDPS_TILE_PREVIEW_SIDE;
    round->focus_y = cursor.y * FDPS_TILE_PREVIEW_SIDE;
    field->frame.cursor_x = round->focus_x;
    field->frame.cursor_y = round->focus_y;
    field->round = round;
    /* sub_15470 @0x15806 恢复普通光标，sub_1E3F0 @0x1e407 刷新回合时只隐藏地形栏。 */
    field->frame.mode = field->frame.mode == FDPS_FIELD_FREE ? FDPS_FIELD_PHASE_CURSOR : FDPS_FIELD_PHASE;
    install_archive misc = {0};
    bool loaded = open_install_archive(&misc, &ui->disc, "MISC.VFS");
    for (size_t i = 0; loaded && i < SDL_arraysize(round_clips); ++i)
        loaded = read_scene_saf(&misc, "MISC.VFS", round_clips[i], &round->clips[i], &round->bytes[i]);
    if (loaded) loaded = read_field_turn_saf(&misc, round);
    (void)close_install_archive(&misc);
    if (!loaded) field_round_error(ui);
    else {
        field->next_motion = now + GAME_TICK_MS;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field round begins turn=%u",
                     (unsigned)ui->session.active.snapshot.header.turn);
    }
    return true;
}

static bool begin_ready_field_round(setup *ui, Uint64 now, Uint64 started) {
    /* sub_2BAE0 @0x2bdb3 只在玩家单位的 sub_15470 返回后检查自动交接。 */
    if (!ui->field.check_round_after_unit || ui->field.round || ui->field.landing_actor || ui->field.fall || ui->field.defeat ||
        ui->field.reward.phase != FIELD_REWARD_QUEUED || ui->field.frame.mode != FDPS_FIELD_FREE ||
        ui->session.route || ui->session.field_attack_actor) return false;
    ui->field.check_round_after_unit = false;
    if (!fdps_session_field_round_ready(&ui->session)) return false;
    if (!begin_field_round(ui, now, started)) {
        ui->done = true;
        ui->result = DESKTOP_ERROR;
    }
    return true;
}

/* sub_2D7C0 @0x2d7c0 按主轴插值，越过镜头留边时即使被边界夹住也重绘。 */
static bool scroll_field_round(setup *ui, fdps_saved_cell target) {
    original_field *field = &ui->field;
    field_round *round = field->round;
    const int tile = FDPS_TILE_PREVIEW_SIDE;
    if (round->focus_step == round->focus_steps) {
        round->focus_dx = target.x * tile - round->focus_x;
        round->focus_dy = target.y * tile - round->focus_y;
        round->focus_step = 0;
        round->focus_steps = SDL_max(SDL_abs(round->focus_dx), SDL_abs(round->focus_dy)) / tile;
    }
    const fdps_resume_layer *layer = &ui->session.active.layers[0];
    fdps_field_view *view = &field->frame;
    const bool draws_step = view->ray || view->mode == FDPS_FIELD_PHASE_CURSOR ||
                            view->mode == FDPS_FIELD_PHASE_ITEM_CURSOR || view->mode == FDPS_FIELD_PHASE_SPELL_CURSOR;
    while (round->focus_step < round->focus_steps) {
        const int step = ++round->focus_step, steps = round->focus_steps;
        const int x = round->focus_x + step * round->focus_dx / steps;
        const int y = round->focus_y + step * round->focus_dy / steps;
        const bool moved = fdps_field_focus_pixels(layer, x, y, &view->camera_x, &view->camera_y);
        if (step == steps) {
            round->focus_x = x;
            round->focus_y = y;
        }
        /* sub_2D7C0 @0x2d7c0 每步都更新光标坐标，隐藏且留在镜头留边内时才省略重绘。 */
        view->cursor_x = x;
        view->cursor_y = y;
        if (!draws_step && !moved) continue;
        sync_field_camera(ui);
        return true;
    }
    return false;
}

/* sub_36BB0 @0x36bb0 与 sub_38CC0 @0x38cc0 提交增援和对白，sub_372D0 @0x372d0 还调用 ICON 脚本。 */
static bool start_field_event(setup *ui, fdps_opening_view view, fdps_field_event_action action, opening_flow flow) {
    fdps_opening *script = action.script ?
        fdps_opening_begin_field_script(&ui->disc, &ui->session.active, view, action.script) :
        fdps_opening_begin_field_dialogue(view, action.fragment);
    if (!start_script(ui, script, flow)) return false;
    const original_field *field = &ui->field;
    original_opening *opening = ui->opening;
    opening->field_event = action;
    if (flow == FIELD_FALL_EVENT && action.focus_frames)
        fdps_opening_focus(script, action.focus_cell, &opening->field_focus);
    SDL_memcpy(opening->view.framebuffer, field->view.framebuffer, sizeof(field->view.framebuffer));
    SDL_memcpy(opening->view.dac, field->view.dac, sizeof(field->view.dac));
    if (action.code == FDPS_FIELD_EVENT_FINAL_ARRIVAL) {
        /* @0x39828 随最后一次停镜的等待返回进入对白，sub_205B0 在约 4.51 ms 后开始混色。
         * 继承战场提交的时刻，最后 15 µs 由 opening_raster_start 加入。 */
        opening->copy_ns = field->round->world_draw_ns;
        opening->next_tick_ns = opening->copy_ns + SDL_US_TO_NS(4495);
    }
    return true;
}

static void move_field_event_focus(setup *ui) {
    original_field *field = &ui->field;
    field_round *round = field->round;
    fdps_opening_motion *focus = &round->event_focus;
    if (!fdps_opening_motion_next(focus, false)) ++round->event_focus_tick;
    field->frame.camera_x = focus->view.camera_x;
    field->frame.camera_y = focus->view.camera_y;
    field->frame.cursor_x = round->focus_x = focus->view.cursor_x;
    field->frame.cursor_y = round->focus_y = focus->view.cursor_y;
    sync_field_camera(ui);
    /* 行军及有序事件的镜头移动和停留逐帧提交。 */
    if (round->step == FIELD_MARCH_ACTIONS || timed_event_focus(round)) round->world_publish = FIELD_WORLD_PUBLISH;
}

static bool present_field_event(setup *ui, fdps_opening_view view, fdps_field_event_action action) {
    original_field *field = &ui->field;
    field_round *round = field->round;
    if (action.focus_frames) {
        round->event_focus = action.hold_camera ? (fdps_opening_motion){.view = view} :
                            fdps_opening_focus_path(view, action.focus_cell);
        round->event = action;
        round->event_focus_tick = 1;
        field->frame.mode = action.hold_camera ? FDPS_FIELD_PHASE_CURSOR : FDPS_FIELD_PHASE;
        move_field_event_focus(ui);
        return true;
    }
    if (!action.fragment && !action.script) {
        if (action.turn_step)
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field turn event=%d completed actors=%u",
                         (int)action.code, (unsigned)ui->session.active.snapshot.header.actor_count);
        return false;
    }
    if (action.landing)
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field landing event=%d fragment=%u actors=%u",
                     (int)action.code, (unsigned)action.fragment, (unsigned)ui->session.active.snapshot.header.actor_count);
    if (!start_field_event(ui, view, action, FIELD_EVENT)) field_round_error(ui);
    return true;
}

static bool finish_player_field_landing(setup *ui) {
    original_field *field = &ui->field;
    const int tile = FDPS_TILE_PREVIEW_SIDE;
    ui->session.active.snapshot.header.cursor = (fdps_saved_cell){
        (uint8_t)(field->frame.cursor_x / tile), (uint8_t)(field->frame.cursor_y / tile)};
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field player arrival ready cursor=(%u,%u) camera=(%d,%d)",
                 (unsigned)ui->session.active.snapshot.header.cursor.x, (unsigned)ui->session.active.snapshot.header.cursor.y,
                 field->frame.camera_x, field->frame.camera_y);
    close_field_round(field);
    field->frame.mode = FDPS_FIELD_FREE;
    return check_field_outcome(ui);
}

static bool begin_player_field_landing(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    const unsigned actor = field->landing_actor - 1u;
    field->landing_actor = 0;
    const fdps_field_event walk_event = field->walk_event;
    field->walk_event = FDPS_FIELD_EVENT_DONE;
    /* sub_37B70 @0x37b70 使攻击者离场时，回到对白最后停留的格子继续玩家回合。 */
    const fdps_saved_unit *mover = &ui->session.active.snapshot.actors[actor];
    if ((mover->flags & FDPS_SAVED_UNIT_ABSENT) && walk_event == FDPS_FIELD_EVENT_DONE)
        return finish_player_field_landing(ui);
    const fdps_saved_cell target = mover->cell;
    field_round *round = SDL_calloc(1, sizeof(*round));
    if (!round) return SDL_OutOfMemory();
    field->round = round;
    round->step = FIELD_PLAYER_ARRIVAL;
    fdps_field_event_action action;
    if (!fdps_session_begin_field_landing(&ui->session, actor, walk_event, &action)) {
        field_round_error(ui);
        return true;
    }
    /* sub_36C70 @0x36c70 等移动事件直接沿用动作结束时的镜头。 */
    const bool from_walk = walk_event != FDPS_FIELD_EVENT_DONE && action.code == walk_event;
    if (from_walk && !action.fragment && !action.script && !action.focus_frames) {
        close_field_round(field);
        return check_field_outcome(ui);
    }
    const fdps_opening_view view = {&ui->session.active, field->frame.camera_x, field->frame.camera_y,
                                   from_walk ? field->frame.cursor_x : target.x * FDPS_TILE_PREVIEW_SIDE,
                                   from_walk ? field->frame.cursor_y : target.y * FDPS_TILE_PREVIEW_SIDE, NULL};
    field->frame.cursor_x = round->focus_x = view.cursor_x;
    field->frame.cursor_y = round->focus_y = view.cursor_y;
    field->next_motion = next_field_tick_ms(field, now);
    if (present_field_event(ui, view, action)) return true;
    return finish_player_field_landing(ui);
}

/* sub_36F70 @0x36f70、sub_37A50 @0x37a50、sub_39550 @0x39550 和 sub_39770 @0x39770 调入增援后按顺序移动镜头。
 * sub_1E3F0 @0x1e3f0 已清除回合演出的地形栏标记。 */
static bool advance_field_event_focus(setup *ui) {
    original_field *field = &ui->field;
    field_round *round = field->round;
    if (!round->event_focus_tick) return false;
    fdps_field_event_action *event = &round->event;
    if (round->event_focus_tick > event->focus_frames && event->next_focus_frames) {
        round->event_focus = fdps_opening_focus_path(round->event_focus.view, event->next_focus_cell);
        round->event_focus_tick = 1;
        event->focus_frames = event->next_focus_frames;
        event->next_focus_frames = 0;
    } else if (round->event_focus_tick > event->focus_frames) {
        round->event_focus_tick = 0;
        field->frame.mode = FDPS_FIELD_PHASE_CURSOR;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field turn event=%d finished camera=(%d,%d) cursor=(%d,%d)",
                     (int)event->code, field->frame.camera_x, field->frame.camera_y, round->focus_x, round->focus_y);
        event->focus_frames = 0;
        if ((event->turn_step || event->landing) && !fdps_session_continue_field_event(&ui->session, event)) {
            field_round_error(ui);
            return true;
        }
        if (present_field_event(ui, round->event_focus.view, *event)) return true;
        if (round->step == FIELD_PLAYER_ARRIVAL) return finish_player_field_landing(ui);
        return false;
    }
    move_field_event_focus(ui);
    return true;
}

static bool start_field_rest(setup *ui) {
    original_field *field = &ui->field;
    if (field->rest || !fdps_session_field_wait_recovers(&ui->session)) return false;
    field->rest = FIELD_REST_DRAW;
    /* sub_15D00 @0x15eba：菜单恢复战场后约 9 µs 进入 sub_120D0。 */
    field->rest_draw_ns = field->round || !field->menu_copy_ns ? 0 : field->menu_copy_ns + SDL_US_TO_NS(9u);
    field->frame.mode = FDPS_FIELD_PHASE;
    field->frame.walking = NULL;
    return true;
}

/* sub_27180 @0x27180 与部署脚本共用射线开场，命中后转回战场道具结算。 */
static bool advance_ai_item_ray(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    field_round *round = field->round;
    fdps_field_story *story = &round->item_ray_intro;
    fdps_field_cure item;
    if (!fdps_session_field_cure(&ui->session, &item)) return SDL_SetError("Original AI item ray changed");
    const fdps_saved_unit *actors = ui->session.active.snapshot.actors;
    const fdps_saved_cell source = actors[round->actor].cell;
    const fdps_saved_cell target = actors[item.target].cell;
    const int tile = FDPS_TILE_PREVIEW_SIDE;
    const fd2_static_flow_node *node;
    while ((node = fd2_static_flow_at(story->flow, story->node)) != NULL) {
        const char *op = node->op;
        if (!strcmp(op, "focus_unit") || !strcmp(op, "sweep_ray")) {
            const bool sweep = !strcmp(op, "sweep_ray");
            field->frame.mode = FDPS_FIELD_PHASE;
            const fdps_saved_cell cell = sweep ? item.ray_end : node->args[0] ? target : source;
            if (sweep) {
                if (!field->frame.ray) fdps_opening_scene_begin_range(field->scene);
                /* sub_2BF60 @0x2c0f2 在地形画完后才标记新格，镜头比光带领先一幅。 */
                const fdps_saved_cell tip = {(uint8_t)(field->frame.cursor_x / tile), (uint8_t)(field->frame.cursor_y / tile)};
                round->item_ray = (fdps_opening_ray){source, tip};
                field->frame.ray = &round->item_ray;
            } else field->frame.ray = NULL;
            if (scroll_field_round(ui, cell)) {
                round->world_publish = FIELD_WORLD_AI_ACTION;
                return true;
            }
        } else if (!strcmp(op, "delay")) {
            story->node = fd2_static_flow_edge(story->flow, node, FD2_FLOW_NEXT);
            field->next_motion = now + (Uint64)node->args[0];
            return true;
        } else if (!strcmp(op, "face_target")) {
            if (!fdps_session_face_field_item_ray(&ui->session)) return false;
        } else if (!strcmp(op, "flash_white")) {
            if (round->item_ray_frame <= (unsigned)node->args[0]) {
                /* sub_27180 @0x2733e 逐项写 256 色 DAC，再延时。原版连续亮度带相隔约 5.02 ms。 */
                const Uint64 step_ns = SDL_MS_TO_NS((Uint64)node->args[1]) + SDL_US_TO_NS(1020u);
                if (!round->item_ray_frame) round->item_ray_next_ns = SDL_GetTicksNS();
                round->item_ray_flash = true;
                round->cue_tick = (unsigned)node->args[0] - round->item_ray_frame++;
                round->item_ray_next_ns += step_ns;
                field->next_motion = field_wait_ms(round->item_ray_next_ns, true);
                if (round->item_ray_frame == 1)
                    SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field AI item ray flash end_ns=%" PRIu64,
                                 round->item_ray_next_ns + (Uint64)node->args[0] * step_ns);
                return true;
            }
            round->item_ray_flash = false;
            round->world_draw_ns = round->item_ray_next_ns;
        } else if (!strcmp(op, "world_frames")) {
            field->frame.mode = FDPS_FIELD_PHASE;
            if (round->item_ray_frame++ < (unsigned)node->args[0]) {
                round->world_publish = FIELD_WORLD_AI_ACTION;
                return true;
            }
        } else if (!strcmp(op, "item_damage")) {
            *story = (fdps_field_story){0};
            round->action = FIELD_AI_IDLE;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field AI item unit=%u slot=%u id=%u target=%u",
                         round->actor, item.slot, (unsigned)item.id, item.target);
            return start_field_cure(ui);
        } else break;
        story->node = fd2_static_flow_edge(story->flow, node, FD2_FLOW_NEXT);
        round->item_ray_frame = 0;
    }
    return SDL_SetError("Unexpected original AI item ray step");
}

static bool finish_field_ai(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    field_round *round = field->round;
    fdps_session *session = &ui->session;
    fdps_field_view *view = &field->frame;
    const fdps_saved_cell *path;
    const size_t length = fdps_session_route_cells(session, &path);
    const fdps_saved_cell landing = path[0];
    const bool cursor = fdps_session_field_ai_shows_cursor(session);
    const fdps_field_spell_choice *spell = fdps_session_field_spell(session);
    if (spell) {
        view->walking = NULL;
        view->mode = FDPS_FIELD_PHASE;
        view->spell_area = spell->parameters.area;
        view->cursor_x = round->focus_x = landing.x * FDPS_TILE_PREVIEW_SIDE;
        view->cursor_y = round->focus_y = landing.y * FDPS_TILE_PREVIEW_SIDE;
        round->action = FIELD_AI_SPELL_FOCUS;
        return false;
    }
    fdps_field_cure item;
    if (fdps_session_field_cure(session, &item)) {
        if (item.kind == FDPS_FIELD_RAY_DAMAGE) {
            const fd2_static_flow *flow = fd2_static_flow_find(k_deployment_flows, FD2_DEPLOYMENT_FLOW_COUNT, "ray.14");
            const fd2_static_flow_node *select = flow ? fd2_static_flow_at(flow, flow->entry) : NULL;
            if (!select || strcmp(select->op, "choose_item")) {
                SDL_SetError("Missing original AI item ray flow");
                field_round_error(ui);
                return true;
            }
            round->item_ray_intro = (fdps_field_story){flow, fd2_static_flow_edge(flow, select, FD2_FLOW_NEXT)};
            round->item_ray_frame = 0;
            round->action = FIELD_AI_ITEM_RAY;
            return false;
        }
        /* sub_27180 @0x27180 在用道具的单位处停留 200 ms，再移向作用格。 */
        view->mode = FDPS_FIELD_PHASE;
        view->walking = NULL;
        round->action = FIELD_AI_ITEM_FOCUS;
        field->next_motion = now + 200;
        return true;
    }
    if (fdps_session_target_count(session)) {
        view->mode = FDPS_FIELD_PHASE_CURSOR;
        view->walking = fdps_session_route_actor(session);
        view->walking_cell = landing;
        view->facing = view->walking->bytes_03_04[0];
        view->substep = 0;
        /* sub_12E50 @0x12e50 在移动结束后显示落点光标，再把光标移向目标。 */
        view->cursor_x = round->focus_x = landing.x * FDPS_TILE_PREVIEW_SIDE;
        view->cursor_y = round->focus_y = landing.y * FDPS_TILE_PREVIEW_SIDE;
        round->action = FIELD_AI_ATTACK_FOCUS;
        return false;
    }
    const bool marching = round->step == FIELD_MARCH_ACTIONS;
    if (!marching && start_field_rest(ui)) return true;
    const bool leaving = !marching && fdps_session_field_ai_exits(session);
    const Uint64 arrival_start = marching ? world_raster_start(round->world_draw_ns) : 0;
    const unsigned actors_before = session->active.snapshot.header.actor_count;
    fdps_field_event_action arrival = {0};
    if (!(marching ? fdps_session_commit_field_march(session, &arrival) :
                     fdps_session_commit_field_ai_wait(session, &arrival))) {
        field_round_error(ui);
        return true;
    }
    view->walking = NULL;
    view->mode = cursor ? FDPS_FIELD_PHASE_CURSOR : FDPS_FIELD_PHASE;
    round->focus_x = landing.x * FDPS_TILE_PREVIEW_SIDE;
    round->focus_y = landing.y * FDPS_TILE_PREVIEW_SIDE;
    view->cursor_x = round->focus_x;
    view->cursor_y = round->focus_y;
    const fdps_saved_unit *actor = &session->active.snapshot.actors[round->actor];
    if (arrival.opened_chest) {
        play_field_sfx(ui, "CHESS.WAV", "AI chest");
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field AI opened chest=%u actor=%u at (%u,%u)",
                     actor->byte_3d, round->actor, landing.x, landing.y);
    }
    if (leaving && actor->icon_id >= 36 && actor->icon_id <= 39) {
        /* sub_10010 @0x10010 以 sub_26E00 @0x26e00 演出村民撤离，播完才设置离场位。 */
        round->action = FIELD_AI_WITHDRAW;
        round->cue = true;
        round->cue_tick = 0;
        if (!play_field_saf_sample(ui, &round->clips[FIELD_RECOVERY_SAF], 0, "MISC.VFS/POSION.SAF"))
            field_round_error(ui);
        return true;
    }
    if (leaving) fdps_session_finish_field_ai_exit(session, round->actor);
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field AI unit=%u side=%u landing=(%u,%u) steps=%zu facing=%u flags=0x%02x hp=%u tick=%" PRIu64,
                 round->actor, (unsigned)actor->side, (unsigned)landing.x, (unsigned)landing.y, length - 1,
                 (unsigned)actor->bytes_03_04[0], (unsigned)actor->flags, (unsigned)fdps_save_unit_hp(actor), now);
    ++round->actor;
    if (arrival.fragment || arrival.script || arrival.focus_frames || arrival.arrival_strategy ||
        actors_before != session->active.snapshot.header.actor_count)
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field arrival event=%d cell=(%u,%u) actors=%u",
                     (int)arrival.code, (unsigned)landing.x, (unsigned)landing.y,
                     (unsigned)session->active.snapshot.header.actor_count);
    if (arrival.fragment || arrival.script || arrival.focus_frames) {
        if (!marching) {
            /* sub_10010 @0x10749 先提交落点地图，sub_12B20 @0x12bd6 再开始落点事件。 */
            round->event = arrival;
            round->action = FIELD_AI_ARRIVAL;
            round->world_publish = FIELD_WORLD_AI_ACTION;
            return true;
        }
        /* sub_38380 @0x38380、sub_38400 @0x38400 和 sub_39770 @0x39770
         * 等 sub_23830 返回后才绘制对白镜头或增援镜头。 */
        if (arrival.spawn_us) round->world_draw_ns = arrival_start + SDL_US_TO_NS(arrival.spawn_us);
        const fdps_opening_view event_view = {&session->active, view->camera_x, view->camera_y,
                                              view->cursor_x, view->cursor_y, NULL};
        const bool presented = present_field_event(ui, event_view, arrival);
        if (arrival.spawn_us && ui->opening) ui->opening->next_tick_ns = round->world_draw_ns;
        return presented;
    }
    /* sub_10010 @0x10010 设置行动位后调用 sub_2BEB0，先显示落点，再轮到下一单位。 */
    if (marching) return false;
    round->world_publish = FIELD_WORLD_AI_ACTION;
    return true;
}

static void queue_field_walk(original_field *field, const fdps_saved_cell *path, size_t length, Uint64 now) {
    field->frame.walking_cell = path[length - 1];
    field->frame.substep = 0;
    field->walk_queued = true;
    field->path_index = length - 1;
    field->next_motion = next_field_tick_ms(field, now);
}

/* sub_10760 @0x10923、sub_26E00 @0x26e00：每名复活单位各有一次聚焦、整屏闪白与 SAF。 */
static bool advance_enemy_revival(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    field_round *round = field->round;
    const fdps_field_revival *step = fdps_session_field_revival(&ui->session);
focus:
    if (step->phase == FDPS_REVIVAL_FOCUS) {
        if (scroll_field_round(ui, step->cell)) {
            round->world_publish = FIELD_WORLD_AI_ACTION;
            return true;
        }
    } else if (step->phase == FDPS_REVIVAL_FLASH && round->cue_tick) {
        --round->cue_tick;
        field->next_motion = now + step->delay_ms;
        return true;
    } else if (step->phase == FDPS_REVIVAL_SAF) {
        const fdps_saf *clip = &round->clips[FIELD_RECOVERY_SAF];
        if (++round->cue_tick < 2u * clip->info.entries[FDPS_SAF_FRAMES]) {
            round->world_publish = FIELD_WORLD_PUBLISH;
            return true;
        }
    }
    const bool restored = step->phase == FDPS_REVIVAL_SAF;
    const unsigned slot = step->target;
    round->cue = false;
    if (!fdps_session_advance_field_revival(&ui->session)) return false;
    if (restored)
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field AI revived actor=%u", slot);
    step = fdps_session_field_revival(&ui->session);
    if (!step) round->action = FIELD_AI_IDLE;
    else if (step->phase == FDPS_REVIVAL_FOCUS) {
        /* sub_10760 @0x1095f 恢复单位后直接扫描并聚焦下一个单位，中间不复制旧镜头。 */
        goto focus;
    } else if (step->phase == FDPS_REVIVAL_FLASH) {
        round->cue_tick = step->brightness;
        field->next_motion = now + step->delay_ms;
    } else if (step->phase == FDPS_REVIVAL_SAF) {
        round->cue_tick = 0;
        round->cue = true;
        round->revival_wait = (fdps_frame_wait){0};
        round->world_publish = FIELD_WORLD_PUBLISH;
    }
    return true;
}

/* sub_2AC10 @0x2adc5 在第 13 槽之后清行动位，按键只在当前单位动作结束后生效。 */
static bool finish_demo_actor(field_round *round, fdps_active_snapshot *snapshot) {
    if (round->actor == round->demo.clear_after + 1) fdps_save_clear_actions(snapshot);
    if (!round->demo.skip && round->actor < snapshot->header.actor_count) return false;
    fdps_save_clear_actions(snapshot);
    if (round->demo.skip || --round->demo.passes == 0) return true;
    round->actor = round->outcome_checked = 0;
    return false;
}

static bool advance_field_round(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    field_round *round = field->round;
    fdps_session *session = &ui->session;
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (round->short_attack.bytes) {
        if (!advance_short_attack(ui, now)) field_round_error(ui);
        return true;
    }
    if (round->action == FIELD_AI_PLANNING) {
        round->action = FIELD_AI_IDLE;
        if (!session->route) ++round->actor;
    }
    field->next_motion = next_field_tick_ms(field, now);
next_action:
    if (round->action == FIELD_AI_ITEM_RAY) {
        if (!advance_ai_item_ray(ui, now)) field_round_error(ui);
        return true;
    }
    if (round->action == FIELD_AI_REVIVAL) {
        if (!advance_enemy_revival(ui, now)) field_round_error(ui);
        return true;
    }
    if (round->step != FIELD_MARCH_ACTIONS && round->event.landing && round->event_focus_tick &&
        advance_field_event_focus(ui)) return true;
    if (round->action == FIELD_AI_ARRIVAL) {
        round->action = FIELD_AI_IDLE;
        const fdps_opening_view view = {&session->active, field->frame.camera_x, field->frame.camera_y,
                                        round->focus_x, round->focus_y, NULL};
        return present_field_event(ui, view, round->event);
    }
    if (round->action >= FIELD_AI_SPELL_FOCUS) {
        const fdps_field_spell_choice *spell = fdps_session_field_spell(session);
        if (!spell) {
            SDL_SetError("Original AI spell target is no longer available");
            field_round_error(ui);
        } else if (round->action == FIELD_AI_SPELL_FOCUS) {
            /* sub_13C90 @0x13c90 将镜头移到法术作用格，保留范围光标 200 ms。 */
            field->frame.mode = FDPS_FIELD_PHASE_SPELL_CURSOR;
            if (scroll_field_round(ui, spell->cell) && round->focus_step < round->focus_steps) return true;
            field->next_motion = now + 200;
            round->action = FIELD_AI_SPELL_READY;
        } else if (round->action == FIELD_AI_SPELL_READY) {
            /* sub_13C90 @0x13c90 隐去范围光标，先提交一次战场帧再切入战斗。 */
            field->frame.mode = FDPS_FIELD_PHASE;
            round->action = FIELD_AI_SPELL_PLAY;
        } else {
            round->action = FIELD_AI_IDLE;
            if (!start_original_spell(ui, spell)) phase_error(ui);
        }
        return true;
    }
    if (round->action == FIELD_AI_ITEM_FOCUS) {
        fdps_field_cure item;
        if (!fdps_session_field_cure(session, &item)) {
            SDL_SetError("Original AI item target is no longer available");
            field_round_error(ui);
            return true;
        }
        /* sub_27180 @0x27180 在移向单格道具目标前启用范围光标。 */
        field->frame.mode = FDPS_FIELD_PHASE_ITEM_CURSOR;
        if (scroll_field_round(ui, item.cell)) return true;
        round->action = FIELD_AI_IDLE;
        field->frame.cursor_x = item.cell.x * FDPS_TILE_PREVIEW_SIDE;
        field->frame.cursor_y = item.cell.y * FDPS_TILE_PREVIEW_SIDE;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field AI item unit=%u slot=%u id=%u target=%u",
                     round->actor, item.slot, (unsigned)item.id, item.target);
        if (!start_field_cure(ui)) field_round_error(ui);
        return true;
    }
    if (round->action == FIELD_AI_ATTACK_FOCUS || round->action == FIELD_AI_ATTACK_READY) {
        const fdps_saved_unit *attacker, *defender;
        if (!fdps_session_target_pair(session, &attacker, &defender)) {
            SDL_SetError("Original AI attack target is no longer available");
            field_round_error(ui);
        } else if (round->action == FIELD_AI_ATTACK_FOCUS) {
            if (scroll_field_round(ui, defender->cell)) {
                round->world_publish = FIELD_WORLD_AI_ACTION;
                return true;
            }
            /* sub_12E50 @0x12eb8 在聚焦目标后请求等待 100 ms，再进入 sub_18D60。 */
            const fdps_saved_cell from = field->frame.walking_cell;
            field->frame.facing = fdps_saved_cell_facing(from, defender->cell);
            const Uint64 focus_done = world_raster_start(round->world_draw_ns);
            round->attack_ready_ns = focus_done + animation_duration(field, SDL_MS_TO_NS(100));
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field AI attack unit=%u landing=(%u,%u) target=%u tick=%" PRIu64
                         " focus_done_ns=%" PRIu64 " ready_ns=%" PRIu64,
                         round->actor, (unsigned)from.x, (unsigned)from.y, (unsigned)(defender - snapshot->actors), now,
                         focus_done, round->attack_ready_ns);
            field->next_motion = field_wait_ms(round->attack_ready_ns, true);
            round->action = FIELD_AI_ATTACK_READY;
            return false;
        } else {
            round->action = FIELD_AI_IDLE;
            if (!start_ai_physical_encounter(ui, attacker, defender, world_raster_start(round->attack_ready_ns)))
                phase_error(ui);
        }
        return true;
    }
    if (field_banner(round)) {
        const bool show_turn = round->step != FIELD_ENEMY_BANNER;
        if (next_field_banner_frame(field)) return true;
        const Uint64 fade_end = round->banner_draw_ns ? round->banner_draw_ns - SDL_US_TO_NS(FIELD_BANNER_LOOP_US) : 0;
        const bool cd_handoff = fade_end && ui->title && snapshot->header.cd_music;
        if (round->step == FIELD_RESUME_BANNER) {
            close_field_round(field);
            field->frame.mode = FDPS_FIELD_FREE;
            field->next_frame = 0;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field resume banner finished");
            play_scene_music(ui, FDPS_PHASE_PLAYER);
            /* MAP00 与 MAP20 从回扫结束到首张地图起笔约 4.57 ms。 */
            if (cd_handoff && (snapshot->header.stage == 0 || snapshot->header.stage == 20))
                schedule_resume_cursor(ui, fade_end);
            return true;
        }
        round->banner_draw_ns = 0;
        round->cue = false;
        /* sub_1E3F0 @0x1e3f0 在两方的阶段提示后均调用 sub_2DB50 清除行动位。 */
        fdps_save_clear_actions(&session->active.snapshot);
        if (show_turn) {
            play_scene_music(ui, FDPS_PHASE_PLAYER);
            /* sub_1E3F0 @0x1e609 至 @0x1e821：首关最后一帧回扫后，原版播放 CD 曲目、检查状态，
             * 再进入 sub_2D7C0。无演出打断的交接实测约 5.24 ms。 */
            if (cd_handoff && snapshot->header.stage == 0) round->world_draw_ns = fade_end + SDL_US_TO_NS(5240u);
        } else if (cd_handoff && round->measured_banner) {
            /* @0x1ecbc 至 @0x1e5eb：首关敌方横幅结束后检查状态并播放 CD，再进入敌方行动。 */
            round->world_draw_ns = fade_end + SDL_US_TO_NS(4800u);
        }
        ++round->step;
    }
    if (round->cue && round->step != FIELD_PLAYER_MP_RECOVERY) {
        const fdps_saf *clip = &round->clips[round->action == FIELD_AI_WITHDRAW ? FIELD_RECOVERY_SAF : FIELD_POISON_SAF];
        const unsigned safticks = 2u * clip->info.entries[FDPS_SAF_FRAMES];
        if (round->action == FIELD_AI_WITHDRAW) {
            if (++round->cue_tick < safticks) {
                if (!(round->cue_tick & 1u) &&
                    !play_field_saf_sample(ui, clip, round->cue_tick / 2,
                                           "MISC.VFS/POSION.SAF")) field_round_error(ui);
                return true;
            }
            fdps_session_finish_field_ai_exit(session, round->actor);
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field AI unit=%u left battlefield", round->actor);
            round->action = FIELD_AI_IDLE;
            round->cue = false;
            ++round->actor;
            return true;
        }
        if (++round->cue_tick < safticks + FIELD_ROUND_NUMBER_TICKS) {
            if (round->cue_tick == safticks + FIELD_ROUND_NUMBER_TICKS - 1) field->next_motion += 500;
            return true;
        }
        round->cue = false;
        field->frame.mode = FDPS_FIELD_PHASE_CURSOR;
        ++round->actor;
    }

    const uint8_t side = round->step <= FIELD_ALLY_ACTIONS ? 1 :
                         round->step <= FIELD_ENEMY_ACTIONS ? 0 : FDPS_PLAYER_SIDE;
    switch (round->step) {
    case FIELD_PLAYER_ARRIVAL:
        return finish_player_field_landing(ui);
    case FIELD_MARCH_ACTIONS:
        if (advance_field_event_focus(ui)) return true;
        for (; round->actor < snapshot->header.actor_count; ++round->actor) {
            const fdps_saved_unit *actor = &snapshot->actors[round->actor];
            if (!fdps_session_field_actor_ready(session, round->actor, FDPS_PLAYER_SIDE) || (actor->flags & 4u))
                continue;
            if (!session->route) {
                if (scroll_field_round(ui, actor->cell)) {
                    round->world_publish = FIELD_WORLD_PUBLISH;
                    return true;
                }
                const Uint64 started = world_raster_start(round->world_draw_ns);
                Uint64 work;
                if (!fdps_session_begin_field_march(session, round->actor, round->march_goal, &work)) {
                    field_round_error(ui);
                    return true;
                }
                /* sub_14AB0 @0x14d03 在上一帧提交后调用 sub_119E0 计算行军落点。 */
                round->world_draw_ns = started + work;
                field->next_motion = SDL_NS_TO_MS(round->world_draw_ns + SDL_NS_PER_MS - 1);
                round->action = FIELD_AI_PLANNING;
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field march planned unit=%u work_us=%" PRIu64,
                             round->actor, SDL_NS_TO_US(work));
                return false;
            }
            const fdps_saved_cell *path;
            const size_t length = fdps_session_route_cells(session, &path);
            if (length > 1) {
                queue_field_walk(field, path, length, now);
                return advance_field_walk(ui, now);
            }
            if (finish_field_ai(ui, now)) return true;
            goto next_action;
        }
        round->actor = 0;
        round->step = FIELD_ROUND_REFRESH;
        round->world_publish = FIELD_WORLD_PUBLISH;
        return true;
    case FIELD_ROUND_REFRESH:
        /* sub_1E3F0 @0x1e3f0 先显示战场并停留 40 ms，再调用 sub_2BEB0 刷新地形色。 */
        round->step = FIELD_ALLY_STATUS;
        round->world_publish = FIELD_WORLD_PUBLISH;
        return true;
    case FIELD_ALLY_STATUS:
    case FIELD_ENEMY_STATUS:
    case FIELD_PLAYER_STATUS:
        if (!round->actor) {
            for (;;) {
                if (advance_field_event_focus(ui)) return true;
                fdps_field_event_action event;
                if (!fdps_session_next_field_event(session, side, &round->next_event, &event)) {
                    field_round_error(ui);
                    return true;
                }
                if (event.code == FDPS_FIELD_EVENT_DONE) break;
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field turn event=%d stage=%u turn=%u side=%u actors=%u palette=%u",
                             (int)event.code, (unsigned)snapshot->header.stage, (unsigned)snapshot->header.turn,
                             (unsigned)side, (unsigned)snapshot->header.actor_count, ui->terrain_palette.phase);
                const fdps_opening_view view = {&session->active, field->frame.camera_x, field->frame.camera_y,
                                                round->focus_x, round->focus_y, NULL};
                if (present_field_event(ui, view, event)) return true;
            }
        }
        for (; round->actor < snapshot->header.actor_count; ++round->actor) {
            if (!round->focusing_poison) {
                unsigned damage;
                if (!fdps_session_field_poison(session, round->actor, side, &damage)) continue;
                round->amount = damage;
                fdps_session_apply_field_poison(session, round->actor, damage);
                /* sub_1FA30 @0x1fa30 隐藏中毒镜头与浮字的光标，播完后再恢复。 */
                field->frame.mode = FDPS_FIELD_PHASE;
                round->focusing_poison = true;
            }
            if (scroll_field_round(ui, snapshot->actors[round->actor].cell)) return true;
            field->frame.cursor_x = snapshot->actors[round->actor].cell.x * FDPS_TILE_PREVIEW_SIDE;
            field->frame.cursor_y = snapshot->actors[round->actor].cell.y * FDPS_TILE_PREVIEW_SIDE;
            round->focusing_poison = false;
            round->cue = true;
            round->cue_tick = 0;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field poison side=%u unit=%u amount=%u hp=%u",
                         (unsigned)side, round->actor, round->amount,
                         (unsigned)fdps_save_unit_hp(&snapshot->actors[round->actor]));
            return true;
        }
        if (!begin_field_fall(ui, 0)) break;
        if (field->fall) return true;
        if (!check_field_outcome(ui)) {
            ui->result = DESKTOP_ERROR;
            ui->done = true;
            return false;
        }
        if (!field->round || field->defeat || ui->opening) return true;
        if (!fdps_session_finish_field_status(session, side)) break;
        if (side == 0) play_scene_music(ui, FDPS_PHASE_ENEMY);
        round->actor = 0;
        round->next_event = 0;
        ++round->step;
        goto next_action;
    case FIELD_ALLY_ACTIONS:
    case FIELD_ENEMY_PRIORITY:
    case FIELD_ENEMY_ACTIONS: {
        const bool priority = round->step == FIELD_ENEMY_PRIORITY;
        for (;; ++round->actor) {
            /* sub_12B20 @0x12beb 和 sub_12960 在每槽的落点事件返回后查胜负，再轮到下一槽。 */
            if (round->outcome_checked < round->actor) {
                round->outcome_checked = round->actor;
                if (round->demo.passes) {
                    if (finish_demo_actor(round, snapshot)) {
                        ui->result = DESKTOP_ATTRACT;
                        ui->done = true;
                        return false;
                    }
                } else if (!check_field_outcome(ui)) {
                    ui->result = DESKTOP_ERROR;
                    ui->done = true;
                    return false;
                }
                if (!field->round || field->defeat || ui->opening) return true;
            }
            if (round->actor >= snapshot->header.actor_count) break;
            const fdps_saved_unit *actor = &snapshot->actors[round->actor];
            /* sub_12960 @0x12960 和 sub_12B20 @0x12b20 每槽调用 sub_2DF90。
             * 先取随机数，再重分配、复制及清空单位表；原版 23 个单位耗时约 115 µs。 */
            if (!round->demo.passes && (priority || side == 1) && !session->route) {
                const Uint64 started = world_raster_start(round->world_draw_ns);
                wait_field_until(started);
                advance_game_clock(ui, started);
                (void)fdps_field_random(&session->field_random_state);
                const unsigned records = 2u * snapshot->header.actor_count + 1u;
                round->world_draw_ns = started + 2500u + (Uint64)records * 80u * 30u;
            }
            if (round->demo.passes) {
                if (actor->flags & FDPS_SAVED_UNIT_ABSENT) continue;
            } else if (!fdps_session_field_actor_ready(session, round->actor, side)) continue;
            if (!session->route) {
                const Uint64 started = world_raster_start(round->world_draw_ns);
                Uint64 work;
                if (!fdps_session_begin_field_ai(session, round->actor, priority, &work)) {
                    field_round_error(ui);
                    return true;
                }
                /* sub_10010 @0x10010 的评分与寻路期间保留上次提交的视口，游戏中断仍会推进。 */
                if (work) {
                    round->world_draw_ns = started + work;
                    const Uint64 deadline = SDL_NS_TO_MS(round->world_draw_ns + SDL_NS_PER_MS - 1);
                    round->action = FIELD_AI_PLANNING;
                    field->next_motion = deadline;
                    SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                                 "FDPS field AI %s unit=%u side=%u work_us=%" PRIu64 " due=%" PRIu64,
                                 priority ? "scored priority" : "planned", round->actor, (unsigned)side,
                                 SDL_NS_TO_US(work), deadline);
                    return false;
                }
            }
            const fdps_saved_cell *path;
            if (fdps_session_field_revival(session)) {
                field->frame.mode = FDPS_FIELD_PHASE;
                round->action = FIELD_AI_REVIVAL;
                goto next_action;
            }
            const size_t length = fdps_session_route_cells(session, &path);
            if (!length) continue;
            fdps_field_event_action arrival;
            if (!fdps_session_field_arrival(session, path[0], 1, &arrival)) {
                field_round_error(ui);
                return true;
            }
            if (arrival.fragment) {
                SDL_SetError("Original cell event %u needs AI action continuation", (unsigned)arrival.code);
                field_round_error(ui);
                return true;
            }
            field->frame.mode = FDPS_FIELD_PHASE;
            if (scroll_field_round(ui, actor->cell)) {
                round->world_publish = FIELD_WORLD_AI_ACTION;
                return true;
            }
            /* sub_126B0 / sub_127C0 在镜头的最后一帧等待结束后才计算追击路线。 */
            const Uint64 pursuit_work = fdps_session_take_field_pursuit_work(session);
            if (pursuit_work) {
                round->world_draw_ns = world_raster_start(round->world_draw_ns) + pursuit_work;
                field->next_motion = SDL_NS_TO_MS(round->world_draw_ns + SDL_NS_PER_MS - 1);
                round->action = FIELD_AI_PLANNING;
                return false;
            }
            if (length > 1) {
                queue_field_walk(field, path, length, now);
                return advance_field_walk(ui, now);
            }
            if (finish_field_ai(ui, now)) return true;
            goto next_action;
        }
        if (priority || side == 1) wait_field_until(round->world_draw_ns);
        round->actor = 0;
        round->outcome_checked = 0;
        ++round->step;
        goto next_action;
    }
    case FIELD_ENEMY_BANNER:
    case FIELD_PLAYER_BANNER:
        if (round->step == FIELD_PLAYER_BANNER) ++snapshot->header.turn;
        if (round->measured_banner) {
            /* sub_1EB00 @0x1eb16 读取阵营 SAF，并复制两份显存底图后才在 @0x1ebb6 起笔。 */
            const Uint64 started = world_raster_start(round->world_draw_ns);
            round->banner_draw_ns = started + SDL_US_TO_NS(FIELD_BANNER_PREPARE_US);
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field banner prepare start_ns=%" PRIu64 " draw_ns=%" PRIu64,
                         started, round->banner_draw_ns);
        }
        SDL_memcpy(round->background, field->view.framebuffer, sizeof(round->background));
        fdps_opening_scene_store_phase(field->scene, &round->clips[round->step == FIELD_PLAYER_BANNER ?
                                                                    FIELD_PLAYER_SAF : FIELD_ENEMY_SAF]);
        round->cue = true;
        round->cue_tick = 0;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field banner turn=%u MISC.VFS/%s",
                     (unsigned)snapshot->header.turn, round_clips[round->step == FIELD_PLAYER_BANNER ? FIELD_PLAYER_SAF : FIELD_ENEMY_SAF]);
        return true;
    case FIELD_RESUME_BANNER:
        if (!field->next_frame) return true;
        SDL_memcpy(round->background, field->view.framebuffer, sizeof(round->background));
        fdps_opening_scene_store_phase(field->scene, &round->clips[FIELD_PLAYER_SAF]);
        round->cue = true;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field resume banner MISC.VFS/%s", round_clips[FIELD_PLAYER_SAF]);
        return true;
    case FIELD_PLAYER_MP_RECOVERY:
        if (round->cue && ++round->cue_tick < FIELD_ROUND_NUMBER_TICKS) {
            round->world_publish = FIELD_WORLD_PUBLISH;
            return true;
        }
        round->cue = false;
        if (!round->focusing_mp_recovery) {
            if (!fdps_session_next_field_mp_recovery(session, &round->mp_recovery_next, &round->actor, &round->amount)) {
                round->step = FIELD_PLAYER_FOCUS;
                goto next_action;
            }
            round->focusing_mp_recovery = true;
            field->frame.mode = FDPS_FIELD_PHASE;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field round MP restored unit=%u amount=%u mp=%u",
                         round->actor, round->amount, (unsigned)fdps_save_unit_mp(&snapshot->actors[round->actor]));
        }
        /* sub_1E3F0 @0x1e6c9 回复后先聚焦受益单位，再播放浮字。 */
        if (scroll_field_round(ui, snapshot->actors[round->actor].cell)) {
            round->world_publish = FIELD_WORLD_PUBLISH;
            return true;
        }
        round->focusing_mp_recovery = false;
        round->cue = true;
        round->cue_tick = 0;
        round->mp_recovery_wait = (fdps_frame_wait){0};
        round->world_publish = FIELD_WORLD_PUBLISH;
        return true;
    case FIELD_PLAYER_FOCUS: {
        const fdps_saved_unit *leader = &snapshot->actors[0];
        field->frame.mode = FDPS_FIELD_PHASE_CURSOR;
        /* sub_1E3F0 @0x1e82e 完成 sub_2D7C0 的最后一次镜头提交后才恢复地形栏。 */
        if (!(leader->flags & FDPS_SAVED_UNIT_ABSENT)) {
            if (scroll_field_round(ui, leader->cell)) {
                round->world_publish = FIELD_WORLD_PUBLISH;
                return true;
            }
            snapshot->header.cursor = leader->cell;
        } else {
            /* 领队离场时原版保留最后一次镜头移动的落点。 */
            snapshot->header.cursor = (fdps_saved_cell){(uint8_t)(field->frame.cursor_x / FDPS_TILE_PREVIEW_SIDE),
                                                       (uint8_t)(field->frame.cursor_y / FDPS_TILE_PREVIEW_SIDE)};
        }
        /* sub_1E3F0 @0x1e82e 恢复地形栏后沿用最后一次镜头等待的取时点。 */
        field->cursor_draw_ns = round->world_draw_ns;
        close_field_round(field);
        field->frame.mode = FDPS_FIELD_FREE;
        field->next_frame = now;
        field->next_actor = 0;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS field round ready turn=%u cursor=(%u,%u) camera=(%d,%d) actors_crc=%08" PRIx32,
                     (unsigned)snapshot->header.turn, (unsigned)snapshot->header.cursor.x, (unsigned)snapshot->header.cursor.y,
                     field->frame.camera_x, field->frame.camera_y,
                     SDL_crc32(0, snapshot->actors, snapshot->header.actor_count * sizeof(snapshot->actors[0])));
        return true;
    }
    }
    field_round_error(ui);
    return true;
}

/* sub_15D00 @0x15d00 和 sub_14AB0 @0x14ab0 使用相同的四向菜单。 */
static void start_field_menu(setup *ui, fdps_field_mode mode) {
    original_field *field = &ui->field;
    fdps_field_view *view = &field->frame;
    const bool system_from_field = mode == FDPS_FIELD_SYSTEM_MENU && view->mode == FDPS_FIELD_FREE;
    /* sub_14AB0 @0x14af8 在战场等待返回后进入菜单。sub_16130 @0x16142
     * 播放开菜单音效并准备第一帧，到 sub_15860 入口实测约 0.53 ms。 */
    field->menu_entry_ns = system_from_field && field->cursor_draw_ns ?
                           field->cursor_draw_ns + SDL_US_TO_NS(530) : 0;
    /* sub_15470 @0x155c6 原地确认后再传播路线，@0x15793 检查攻击、技能和物品，再开首帧菜单。 */
    if (mode == FDPS_FIELD_UNIT_MENU && view->mode == FDPS_FIELD_SELECT_LANDING && field->cursor_draw_ns &&
        ui->session.active.snapshot.header.stage == 0)
        field->menu_entry_ns = field->cursor_draw_ns + fdps_session_field_route_spread_ns(&ui->session) + SDL_US_TO_NS(3520);
    /* sub_15D00 @0x15f37 开启普通光标。取消攻击或经法术列表退回时保留光标。 */
    view->menu_cursor = mode == FDPS_FIELD_UNIT_MENU &&
        (view->mode == FDPS_FIELD_TARGET || (view->mode == FDPS_FIELD_SPELL_LIST && view->menu_cursor));
    view->mode = mode;
    view->selected = view->disabled = 0;
    if (mode == FDPS_FIELD_UNIT_MENU) {
        const fdps_saved_unit *actor = view->walking;
        bool spells = false;
        for (size_t i = 0; i < sizeof(actor->learned_spells); ++i) spells |= actor->learned_spells[i] != 0;
        if (!fdps_session_has_attack_target(&ui->session)) view->disabled |= 1u << FIELD_UP;
        /* sub_15470 @0x15470 只允许编号 3、7 在移动后施法。 */
        const bool moved = fdps_session_route_cells(&ui->session, NULL) > 1;
        if (!spells || actor->bytes_27_36[0] || (moved && actor->character_id != 3 && actor->character_id != 7))
            view->disabled |= 1u << FIELD_LEFT;
        if (!fdps_save_unit_item_count(actor)) view->disabled |= 1u << FIELD_RIGHT;
        while (view->disabled & (1u << view->selected)) ++view->selected;
    } else if (mode == FDPS_FIELD_ITEM_MENU && !fdps_session_field_can_give(&ui->session)) {
        view->disabled |= 1u << FIELD_LEFT;
    } else if (mode == FDPS_FIELD_SAVE_MENU) {
        /* sub_14EA0 @0x14ea0 先检查 FDE.SAV 是否存在，再扫描场上单位的行动位。 */
        if (!SDL_GetPathInfo(fdps_save_path(&ui->paths), NULL)) view->disabled |= 1u << FIELD_RIGHT;
        if (!fdps_session_can_save(&ui->session, 0)) view->disabled |= 1u << FIELD_LEFT;
    }
    field->menu_motion = FIELD_MENU_OPENING;
    field->menu_step = 0;
    field->menu_copy_ns = 0;
    field->menu_input = (field_key_queue){0};
    field->menu_frame_pending = original_command_menu(mode);
    view->radius = 1;
    field->next_motion = SDL_GetTicks() + FIELD_MENU_STEP_MS;
    if (mode == FDPS_FIELD_SYSTEM_MENU)
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field system menu opening palette=%u", ui->terrain_palette.phase);
    play_field_sfx(ui, "OPWIN.WAV", "command");
}

static bool prepare_field_inventory_background(setup *ui) {
    original_field *field = &ui->field;
    fdps_field_view view = field->frame;
    view.mode = FDPS_FIELD_PHASE;
    const fdps_opening_frame_time time = fdps_opening_scene_tick(field->scene, (unsigned)field_tick(field, SDL_GetTicks()));
    if (!fdps_opening_scene_draw_field(field->scene, &ui->session, time, &view, field->view.framebuffer)) return false;
    fdps_opening_scene_inventory_background(field->scene, field->view.framebuffer);
    return true;
}

/* 清单按原槽号绘制。打开时从当前槽起找，方向键只在有物品的槽之间循环。 */
static unsigned inventory_slot(const fdps_saved_unit *unit, unsigned slot, SDL_Scancode key) {
    const unsigned step = key == SDL_SCANCODE_UP ? FDPS_SAVED_ITEM_SLOTS - 1 : 1;
    if (key == SDL_SCANCODE_UNKNOWN && fdps_save_item_occupied(unit, slot)) return slot;
    for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i) {
        slot = (slot + step) % FDPS_SAVED_ITEM_SLOTS;
        if (fdps_save_item_occupied(unit, slot)) return slot;
    }
    return FDPS_SAVED_ITEM_SLOTS;
}

/* sub_259C0 @0x259c0 打开道具清单，选中槽号随目标取消返回。 */
static bool start_field_inventory(setup *ui, const fdps_saved_unit *actor, unsigned slot) {
    original_field *field = &ui->field;
    const unsigned first = inventory_slot(actor, 0, SDL_SCANCODE_UNKNOWN);
    if (!slot) slot = first;
    if (!fdps_save_item_occupied(actor, slot) || !fdps_resume_read_items(&ui->disc, actor, field->inventory) ||
        !fdps_opening_scene_inventory(field->scene, actor, field->inventory, (int)first) ||
        !prepare_field_inventory_background(ui)) return false;
    field->frame.mode = FDPS_FIELD_ITEM_LIST;
    field->panel_actor = actor;
    field->item_slot = slot;
    field->menu_motion = FIELD_MENU_OPENING;
    field->menu_step = 0;
    field->next_motion = SDL_GetTicks() + 2 * FIELD_RETRACE_MS;
    play_field_sfx(ui, "OPWIN1.WAV", "inventory");
    return true;
}

/* sub_27C20 @0x27c20 保留同次选择中的清单游标和首行。 */
static bool draw_field_spells(original_field *field) {
    return fdps_opening_scene_spells(field->scene, field->frame.walking, field->spells, field->spell_ids,
                                     field->spell_count, field->spell_first, field->spell_slot);
}

/* sub_27840 @0x27840 按编号展开角色实际习得的法术。 */
static unsigned learned_spell_ids(const fdps_saved_unit *unit, uint8_t *ids) {
    unsigned count = 0;
    for (unsigned id = 0; id < FDPS_SAVE_SPELL_COUNT; ++id)
        if (unit->learned_spells[id / 8] & (1u << (id % 8))) ids[count++] = (uint8_t)id;
    return count;
}

/* sub_16AA0 @0x16aa0 和 sub_170C0 @0x170c0 是村庄与战场共用的只读单位资料。 */
static bool unit_has_inspection(const fdps_saved_unit *unit) {
    return unit->icon_id < 36 || unit->icon_id > 39;
}

static void roll_inspect_portrait(setup *ui, fdps_inspect_portrait *portrait, unsigned divisor) {
    advance_game_clock(ui, SDL_GetTicksNS());
    const uint32_t before = ui->session.field_random_state;
    const unsigned roll = fdps_field_random(&ui->session.field_random_state);
    portrait->step = roll % divisor == 0 ? 1 : 0;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS inspect roll=%u tick=%" PRIu64 " rng=%08" PRIx32 "->%08" PRIx32,
                 roll, ui->field.clock.ticks, before, ui->session.field_random_state);
}

static bool prepare_inspect_spells(setup *ui, fdps_opening_scene *scene, const fdps_saved_unit *unit,
                                   const uint8_t *ids, unsigned count, unsigned first,
                                   const uint8_t *screen, uint8_t *previous) {
    fdps_spell_parameters spells[FDPS_SAVE_SPELL_COUNT];
    /* 首次取不含活动小像的底板；第二次翻页保留屏上箭头。 */
    fdps_opening_scene_copy_inspect_pane(scene, first ? screen : NULL, previous);
    return fdps_resume_read_spell_parameters(&ui->disc, spells) &&
           fdps_opening_scene_spells(scene, unit, spells, ids, count, first, -1);
}

static void log_field_inspection(const setup *ui, const char *event, const fdps_saved_unit *unit) {
    const fdps_active_snapshot *snapshot = &ui->session.active.snapshot;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field inspect %s actor=%u flags=%u turn=%u cursor=(%u,%u) camera=(%u,%u) actors_crc=%08" PRIx32,
                 event, (unsigned)(unit - snapshot->actors), unit->flags, snapshot->header.turn,
                 snapshot->header.cursor.x, snapshot->header.cursor.y, snapshot->header.camera.x, snapshot->header.camera.y,
                 SDL_crc32(0, snapshot->actors, snapshot->header.actor_count * sizeof(*unit)));
}

static bool start_field_inspection(setup *ui, const fdps_saved_unit *unit) {
    original_field *field = &ui->field;
    const fd2_static_flow *flow = fd2_static_flow_find(k_village_service_flows, FD2_VILLAGE_SERVICE_FLOW_COUNT, "inspect.0");
    const fd2_static_flow_node *entry = fd2_static_flow_at(flow, fd2_static_flow_label(flow, "inventory"));
    if (!entry || SDL_strcmp(entry->op, "inspect_items")) return SDL_SetError("Missing unit inspection entry");
    if (!fdps_resume_read_items(&ui->disc, unit, field->inventory) ||
        !fdps_opening_scene_inventory(field->scene, unit, field->inventory, -1)) return false;
    field_inspection *inspect = SDL_calloc(1, sizeof(*inspect));
    if (!inspect) return SDL_OutOfMemory();
    /* @0x16b13 隐去地形栏，以当时的单位姿势及地形颜色绘制底图。 */
    cycle_terrain_palette(ui, &field->view, ui->session.active.snapshot.header.stage, true, NULL);
    if (!prepare_field_inventory_background(ui)) {
        SDL_free(inspect);
        return false;
    }
    inspect->flow = flow;
    inspect->node = entry;
    field->inspection = inspect;
    field->panel_actor = unit;
    field->spell_count = learned_spell_ids(unit, field->spell_ids);
    field->spell_first = 0;
    field->frame.mode = FDPS_FIELD_UNIT_INSPECT;
    field->menu_motion = FIELD_MENU_OPENING;
    field->menu_step = 0;
    field->next_motion = SDL_GetTicks() + 2 * FIELD_RETRACE_MS;
    play_field_sfx(ui, "OPWIN1.WAV", "unit inspect");
    log_field_inspection(ui, "entered", unit);
    return true;
}

static bool acknowledge_field_inspection(setup *ui) {
    original_field *field = &ui->field;
    field_inspection *inspect = field->inspection;
    const fd2_static_flow_node *node = fd2_static_flow_at(inspect->flow, inspect->node->edges[FD2_FLOW_ACK]);
    if (node && !SDL_strcmp(node->op, "has_spell_page")) {
        const unsigned edge = field->spell_count > (unsigned)node->args[0] ? FD2_FLOW_YES : FD2_FLOW_NO;
        node = fd2_static_flow_at(inspect->flow, node->edges[edge]);
    }
    if (node && !SDL_strcmp(node->op, "inspect_spells")) {
        const unsigned first = (unsigned)node->args[0];
        if (!prepare_inspect_spells(ui, field->scene, field->panel_actor, field->spell_ids, field->spell_count,
                                    first, field->view.framebuffer, inspect->previous)) return false;
        field->spell_first = first;
        field->menu_motion = FIELD_MENU_INSPECT_PAGE;
        field->menu_step = 0;
    } else if (node && !SDL_strcmp(node->op, "status_close")) {
        /* sub_168E0 @0x168e0 用关闭时刻的地图作六步收框的底图。 */
        if (!prepare_field_inventory_background(ui)) return false;
        field->menu_motion = FIELD_MENU_CLOSING;
        field->menu_step = FIELD_INVENTORY_CLOSE;
        play_field_sfx(ui, "OPWIN1.WAV", "unit inspect");
    } else return SDL_SetError("Invalid unit inspection continuation");
    inspect->node = node;
    inspect->portrait.step = 0;
    field->next_motion = SDL_GetTicks() + FIELD_RETRACE_MS;
    return true;
}

static void advance_field_inspection(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    field_inspection *inspect = field->inspection;
    const unsigned actor = (unsigned)(field->panel_actor - ui->session.active.snapshot.actors);
    if (field->menu_motion == FIELD_MENU_CLOSING) {
        if (field->menu_step) --field->menu_step;
        else {
            log_field_inspection(ui, "returned", field->panel_actor);
            SDL_free(inspect);
            field->inspection = NULL;
            field->panel_actor = NULL;
            field->frame.mode = FDPS_FIELD_FREE;
            field->next_frame = now;
        }
    } else if (field->menu_motion == FIELD_MENU_INSPECT_PAGE) {
        if (++field->menu_step == (field->spell_first ? 8u : 11u)) {
            field->menu_motion = FIELD_MENU_WAITING;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field inspect spells actor=%u first=%u", actor, field->spell_first);
        }
    } else if (++field->menu_step == FIELD_INVENTORY_STEPS) {
        field->menu_motion = FIELD_MENU_WAITING;
        roll_inspect_portrait(ui, &inspect->portrait, (unsigned)inspect->node->args[0]);
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field inspect items actor=%u spells=%u", actor, field->spell_count);
    }
    field->next_motion = now + (field->menu_motion == FIELD_MENU_INSPECT_PAGE ? 1 : 2) * FIELD_RETRACE_MS;
}

static bool start_field_spell_list(setup *ui, bool reset) {
    original_field *field = &ui->field;
    if (reset) {
        const fdps_saved_unit *actor = field->frame.walking;
        field->spell_slot = field->spell_first = 0;
        if (!fdps_resume_read_spell_parameters(&ui->disc, field->spells)) return false;
        field->spell_count = learned_spell_ids(actor, field->spell_ids);
    }
    if (!field->spell_count || !draw_field_spells(field) || !prepare_field_inventory_background(ui)) return false;
    /* sub_27C20 @0x280fa 在取消选格后恢复普通光标，再从 0x2811e 回到法术列表。
     * 从单位菜单第一次进入列表尚未执行这一步，沿用菜单原有状态。 */
    if (!reset) field->frame.menu_cursor = true;
    field->frame.mode = FDPS_FIELD_SPELL_LIST;
    field->panel_actor = field->frame.walking;
    field->menu_motion = FIELD_MENU_OPENING;
    field->menu_step = 0;
    field->next_motion = SDL_GetTicks() + 2 * FIELD_RETRACE_MS;
    return true;
}

/* sub_14AB0 @0x14ab0 先提交菜单关闭后的地图，sub_205B0 @0x205b0 再在这张底图上开框。 */
static bool open_field_command_panel(setup *ui, const fd2_static_flow *flow,
                                     const fd2_static_flow_node *node, Uint64 copied) {
    original_field *field = &ui->field;
    field_confirmation *confirmation = SDL_calloc(1, sizeof(*confirmation));
    if (!confirmation) return SDL_OutOfMemory();
    confirmation->flow = flow;
    confirmation->node = node;
    confirmation->message = !SDL_strcmp(node->op, "message");
    if (!fdps_opening_scene_common_dialogue(field->scene, confirmation->node->args[0], 0, false, NULL)) {
        SDL_free(confirmation);
        return false;
    }
    if (fdps_opening_scene_dialogue_has_page_break(field->scene) != confirmation->message) {
        SDL_free(confirmation);
        return SDL_SetError("Unexpected field command page control in fragment %d", node->args[0]);
    }
    SDL_memcpy(confirmation->background, field->view.framebuffer, sizeof(confirmation->background));
    /* @0x14baf 到 @0x2066c 读取空框并准备两张混色页。 */
    confirmation->next_draw_ns = copied + SDL_US_TO_NS(4500);
    field->frame.mode = FDPS_FIELD_PHASE;
    field->confirmation = confirmation;
    return true;
}

static bool start_field_confirmation(setup *ui, const char *id) {
    const fd2_static_flow *flow = fd2_static_flow_find(k_field_command_flows, FD2_FIELD_COMMAND_FLOW_COUNT, id);
    if (!flow) return SDL_SetError("Missing field command %s", id);
    return open_field_command_panel(ui, flow, &flow->nodes[flow->entry], ui->field.menu_copy_ns);
}

/* sub_14EA0 @0x150c7 在肯定答复后写档，@0x15413 在收框后恢复读档。
 * 校验候选时保留当前战场，读写失败沿错误出口返回。 */
static bool answer_field_confirmation(setup *ui, field_confirmation *confirmation) {
    const fd2_static_flow *flow = confirmation->flow;
    const unsigned answer = confirmation->refused ? FD2_FLOW_NO : FD2_FLOW_YES;
    const fd2_static_flow_node *next = fd2_static_flow_at(flow, confirmation->node->edges[answer]);
    if (!next) return SDL_SetError("Missing answer in %s", flow->id);
    if (!SDL_strcmp(next->op, "write_active")) {
        const char *path = fdps_save_path(&ui->paths);
        const fd2_replace_result saved = fdps_session_save(&ui->session, path, 0);
        if (saved == FD2_REPLACE_FAILED) SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "FDPS field save: %s", SDL_GetError());
        else if (saved == FD2_REPLACE_UNSYNCED) SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "FDPS field save sync: %s", SDL_GetError());
        else SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field active save written");
        next = fd2_static_flow_at(flow, next->edges[saved == FD2_REPLACE_FAILED ? FD2_FLOW_ERROR : FD2_FLOW_NEXT]);
    }
    if (!next || SDL_strcmp(next->op, "reply")) return SDL_SetError("Missing reply in %s", flow->id);
    confirmation->node = next;
    return fdps_opening_scene_common_dialogue(ui->field.scene, next->args[0], 0, false, NULL);
}

static bool finish_field_confirmation(setup *ui, Uint64 now, bool *redraw) {
    original_field *field = &ui->field;
    field_confirmation *confirmation = field->confirmation;
    const Uint64 copied = confirmation->next_draw_ns;
    const fd2_static_flow *flow = confirmation->flow;
    const fd2_static_flow_node *next = fd2_static_flow_at(flow, confirmation->node->edges[FD2_FLOW_NEXT]);
    SDL_free(confirmation);
    field->confirmation = NULL;
    if (next && !SDL_strcmp(next->op, "read_active")) {
        const bool ready = prepare_original_resume(ui);
        if (!ready) {
            char error[256];
            SDL_strlcpy(error, SDL_GetError(), sizeof(error));
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "FDPS field load: %s", error);
            SDL_SetWindowTitle(ui->window, error);
        }
        next = fd2_static_flow_at(flow, next->edges[ready ? FD2_FLOW_NEXT : FD2_FLOW_ERROR]);
    }
    if (!next) return SDL_SetError("Missing field command handoff");
    if (!SDL_strcmp(next->op, "message")) {
        return open_field_command_panel(ui, flow, next, copied);
    } else if (!SDL_strcmp(next->op, "march") || !SDL_strcmp(next->op, "end_turn")) {
        /* @0x14ce3 先选取行军单位，@0x14e3d 的结束回合直接进入 sub_1E3F0。 */
        if (!begin_field_round(ui, now, copied + SDL_US_TO_NS(35))) return false;
        if (!SDL_strcmp(next->op, "march")) {
            field->round->step = FIELD_MARCH_ACTIONS;
            field->round->from_march = true;
            field->round->march_goal = fdps_session_cursor(&ui->session);
            *redraw = field->round->failed || advance_field_round(ui, now);
        }
    } else if (!SDL_strcmp(next->op, "resume")) {
        return resume_original_field(ui);
    } else if (!SDL_strcmp(next->op, "field_menu")) {
        start_field_menu(ui, FDPS_FIELD_SYSTEM_MENU);
        field->frame.selected = (unsigned)next->args[0];
    } else if (!SDL_strcmp(next->op, "save_menu")) {
        start_field_menu(ui, FDPS_FIELD_SAVE_MENU);
    } else if (!SDL_strcmp(next->op, "quit")) {
        ui->done = true;
        ui->result = DESKTOP_CLOSED;
    } else if (!SDL_strcmp(next->op, "field")) {
        field->frame.mode = FDPS_FIELD_FREE;
        field->next_frame = 0;
    } else return SDL_SetError("Unknown field command handoff %s", next->op);
    return true;
}

static bool advance_field_confirmation(setup *ui, Uint64 now, bool *redraw) {
    original_field *field = &ui->field;
    field_confirmation *confirmation = field->confirmation;
    *redraw = true;
    field->next_motion = now;
    confirmation->published = false;
    switch (confirmation->step) {
    case FIELD_CONFIRM_OPEN: {
        if (confirmation->frame < FIELD_MESSAGE_SLIDE_FRAMES) {
            ++confirmation->frame;
            break;
        }
        /* sub_14AB0 @0x14bd5 在完整空框复制后写入问题，@0x14bdd 才进入 sub_17990。 */
        const Uint64 started = world_raster_start(confirmation->next_draw_ns);
        if (confirmation->message) {
            unsigned glyphs;
            if (!fdps_opening_scene_publish_page(field->scene, field->view.framebuffer, &glyphs)) return false;
        } else if (!fdps_opening_scene_open_confirmation(field->scene, confirmation->background, field->view.framebuffer))
            return false;
        const Uint64 written = started + SDL_US_TO_NS(6600);
        wait_field_until(written);
        confirmation->step = FIELD_CONFIRM_QUESTION;
        confirmation->next_draw_ns = written + SDL_US_TO_NS(520);
        field->next_motion = SDL_NS_TO_MS(confirmation->next_draw_ns);
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS march question written_us=%" PRIu64,
                     SDL_NS_TO_US(written));
        break;
    }
    case FIELD_CONFIRM_QUESTION:
        /* sub_17990 @0x179b8 清空写入问题期间的按键，再绘制可操作的确认框。 */
        confirmation->input.write = confirmation->input.read;
        confirmation->step = FIELD_CONFIRM_WAIT;
        if (!SDL_strncmp(confirmation->flow->id, "field.", 6))
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field end turn asks game_tick=%" PRIu64,
                         raster_tick(field, confirmation->next_draw_ns));
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field %s fragment=%d",
                     confirmation->message ? "message" : "question", confirmation->node->args[0]);
        break;
    case FIELD_CONFIRM_WAIT: {
        /* sub_17990 @0x17c11 在提交确认框并完成时钟等待后只读取一个按键。 */
        const SDL_Scancode key = take_field_key(&confirmation->input);
        if (confirmation->message) {
            /* sub_1FF60 @0x1ff60 的 0xfffd 进入 sub_203D0 等键。 */
            if (key != SDL_SCANCODE_UNKNOWN) confirmation->step = FIELD_CONFIRM_REPLY;
        } else if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT) {
            confirmation->refused = key == SDL_SCANCODE_RIGHT;
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS march choice refused=%u palette=%u",
                         (unsigned)confirmation->refused, ui->terrain_palette.phase);
        } else if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_ESCAPE) {
            confirmation->refused |= key == SDL_SCANCODE_ESCAPE;
            if (!answer_field_confirmation(ui, confirmation)) return false;
            /* sub_14AB0 @0x14c1a 写完答复才停留，sub_1FD80 @0x1fd80 每字约 410 µs。 */
            const Uint64 started = world_raster_start(confirmation->next_draw_ns);
            const unsigned glyphs = fdps_opening_scene_draw_reply(field->scene, confirmation->node->args[1],
                                                                  field->view.framebuffer);
            const Uint64 written = started + SDL_US_TO_NS(glyph_time(ui) * glyphs);
            wait_field_until(written);
            confirmation->step = FIELD_CONFIRM_REPLY;
            confirmation->next_draw_ns = written + SDL_US_TO_NS(FIELD_MARCH_REPLY_US) * confirmation->node->args[2] / 300u;
            field->next_motion = SDL_NS_TO_MS(confirmation->next_draw_ns);
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS march reply written_us=%" PRIu64,
                         SDL_NS_TO_US(written));
            if (!SDL_strncmp(confirmation->flow->id, "field.", 6))
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field end turn answered refused=%u tick=%" PRIu64 " game_tick=%" PRIu64 " palette=%u",
                             (unsigned)confirmation->refused, now, field_tick(field, now), ui->terrain_palette.phase);
        }
        break;
    }
    case FIELD_CONFIRM_REPLY: {
        /* sub_20820 @0x20820 只重绘一次收框底图，按图层和单位顺序读取时钟。 */
        world_raster raster = {field, world_raster_start(confirmation->next_draw_ns)};
        fdps_opening_frame_time time = {.clock = (unsigned)raster_tick(field, raster.started)};
        unsigned ready_us;
        if (!fdps_opening_scene_draw_field_timed(field->scene, &ui->session, &field->frame, &time,
                                                 sample_scheduled_raster, &raster, &ready_us,
                                                 confirmation->background)) return false;
        /* 事件 47 的 sub_20820 @0x20854 至 @0x2092f 同样先清页、复制视口并准备混色位图。 */
        const Uint64 map_ready = raster.started + SDL_US_TO_NS(ready_us);
        confirmation->next_draw_ns = map_ready + SDL_US_TO_NS(FIELD_DIALOGUE_CLOSE_PREPARE_US);
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS march close base clock=%u actors=%u tiles=%d start_us=%" PRIu64
                     " map_end_us=%" PRIu64 " ready_us=%" PRIu64,
                     time.clock, time.actor_steps & 15u, (int)time.alternate_tiles, SDL_NS_TO_US(raster.started),
                     SDL_NS_TO_US(map_ready), SDL_NS_TO_US(confirmation->next_draw_ns));
        confirmation->step = FIELD_CONFIRM_CLOSE;
        confirmation->frame = 0;
        break;
    }
    case FIELD_CONFIRM_CLOSE:
        if (confirmation->frame < FIELD_MESSAGE_SLIDE_FRAMES) ++confirmation->frame;
        else return finish_field_confirmation(ui, now, redraw);
        break;
    }
    return true;
}

static const fd2_static_flow_node *field_chest_next(const field_chest *chest, unsigned port) {
    return fd2_static_flow_at(chest->flow, fd2_static_flow_edge(chest->flow, chest->node, port));
}

/* sub_184F0 @0x184f0 由 sub_15D00 @0x160b1 在待机结束前调用。 */
static bool step_player_chest(setup *ui, unsigned port) {
    original_field *field = &ui->field;
    field_chest *chest = &field->chest;
    const unsigned slot = chest->actor - 1;
    const fdps_saved_unit *actor = &ui->session.active.snapshot.actors[slot];
    chest->node = chest->node ? field_chest_next(chest, port) : fd2_static_flow_at(chest->flow, chest->flow->entry);
    for (unsigned i = 0; chest->node && i < chest->flow->count; ++i) {
        const fd2_static_flow_node *node = chest->node;
        port = FD2_FLOW_NEXT;
        if (!strcmp(node->op, "chest_hidden")) port = chest->reward.hidden ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "chest_event")) port = chest->reward.strategy ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "chest_funds")) port = chest->reward.funds ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "chest_nonzero")) port = chest->reward.value ? FD2_FLOW_YES : FD2_FLOW_NO;
        else if (!strcmp(node->op, "chest_space")) port = chest->reward.full ? FD2_FLOW_NO : FD2_FLOW_YES;
        else if (!strcmp(node->op, "chest_award")) {
            if (!fdps_session_commit_field_chest(&ui->session, slot, -1)) return false;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field chest awarded index=%u value=%d funds=%u",
                         chest->reward.index, chest->reward.value, (unsigned)chest->reward.funds);
        } else if (!strcmp(node->op, "chest_exchange")) return start_field_inventory(ui, actor, 0);
        else if (!strcmp(node->op, "field")) {
            fdps_session_finish_field_chest(&ui->session, slot);
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field chest finished actor=%u flags=0x%02x",
                         slot, (unsigned)actor->flags);
            field->frame.mode = FDPS_FIELD_FREE;
            field->next_frame = 0;
            if (chest->moved) queue_field_arrival(ui, actor);
            *chest = (field_chest){0};
            return field->landing_actor || check_field_outcome(ui);
        } else if (!strcmp(node->op, "question") || !strcmp(node->op, "message") || !strcmp(node->op, "chest_message")) {
            const fdps_field_view *frame = &field->frame;
            const fdps_opening_view view = {&ui->session.active, frame->camera_x, frame->camera_y,
                                            frame->cursor_x, frame->cursor_y, NULL};
            if (!start_script(ui, fdps_opening_begin_field_dialogue(view, (unsigned)node->args[0]), FIELD_CHEST_DIALOGUE))
                return false;
            original_opening *opening = ui->opening;
            opening->field_event.portrait = actor->icon_id;
            opening->field_event.choice_step = !strcmp(node->op, "question");
            SDL_memcpy(opening->view.framebuffer, field->view.framebuffer, sizeof(field->view.framebuffer));
            SDL_memcpy(opening->view.dac, field->view.dac, sizeof(field->view.dac));
            return true;
        } else break;
        chest->node = field_chest_next(chest, port);
    }
    return SDL_SetError("Unexpected FDPSSDL chest flow step");
}

static bool finish_player_field_wait(setup *ui) {
    original_field *field = &ui->field;
    fdps_session *session = &ui->session;
    const fdps_saved_unit *actor = fdps_session_route_actor(session);
    const fdps_saved_unit *mover = route_mover(session);
    bool rested;
    unsigned chest_actor;
    if (!fdps_session_commit_player_field_wait(session, &rested, &chest_actor)) return false;
    field->frame.mode = FDPS_FIELD_FREE;
    field->frame.walking = NULL;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field wait committed at (%u,%u) turn=%u facing=%u flags=0x%02x hp=%u camera=(%d,%d) tick=%" PRIu64,
                 (unsigned)actor->cell.x, (unsigned)actor->cell.y, (unsigned)session->active.snapshot.header.turn,
                 (unsigned)actor->bytes_03_04[0], (unsigned)actor->flags, (unsigned)fdps_save_unit_hp(actor),
                 field->frame.camera_x, field->frame.camera_y, SDL_GetTicks());
    if (chest_actor) {
        field->chest = (field_chest){.actor = chest_actor, .moved = mover != NULL,
            .flow = fd2_static_flow_find(k_field_command_flows, FD2_FIELD_COMMAND_FLOW_COUNT, "chest.0")};
        if (!field->chest.flow || !fdps_session_field_chest(session, chest_actor - 1, &field->chest.reward) ||
            !step_player_chest(ui, FD2_FLOW_NEXT)) {
            phase_error(ui);
            ui->result = DESKTOP_ERROR;
            ui->done = true;
        }
        return true;
    }
    queue_field_arrival(ui, mover);
    /* sub_2BAE0 @0x2bae0 在命令返回后检查结果。带落点事件的格子先完成对白。 */
    return field->landing_actor || check_field_outcome(ui);
}

/* sub_2B4F0 @0x2b5c8 在选敌聚焦的最后一次等待返回后清空按键槽。 */
static void finish_target_focus(setup *ui) {
    original_field *field = &ui->field;
    const bool returning_to_bag = field->frame.mode == FDPS_FIELD_PHASE;
    const bool returning_to_spells = field->frame.mode == FDPS_FIELD_PHASE_CURSOR;
    if (returning_to_bag || returning_to_spells) {
        field->frame.cursor_x = field->target_focus.view.cursor_x;
        field->frame.cursor_y = field->target_focus.view.cursor_y;
    }
    field->target_focus = (fdps_opening_motion){0};
    field->cursor_key = SDL_SCANCODE_UNKNOWN;
    if (returning_to_spells) {
        if (!start_field_spell_list(ui, false)) start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
        return;
    }
    if (returning_to_bag) {
        if (!start_field_inventory(ui, field->frame.walking, field->item_slot)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
        }
        return;
    }
    const Uint64 tick_ns = SDL_GetTicksNS();
    const Uint64 counter = SDL_GetPerformanceCounter();
    advance_game_clock(ui, tick_ns);
    const char *action = field->frame.mode == FDPS_FIELD_SPELL_TARGET ? "spell " :
                         field->frame.mode == FDPS_FIELD_ITEM_TARGET ? "item " : "";
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field %starget ready at (%u,%u) RNG=0x%08" PRIx32 " tick=%" PRIu64
                 " time_ns=%" PRIu64 " counter=%" PRIu64 "/%" PRIu64 " clock_ns=%" PRIu64,
                 action, (unsigned)(field->frame.cursor_x / FDPS_TILE_PREVIEW_SIDE),
                 (unsigned)(field->frame.cursor_y / FDPS_TILE_PREVIEW_SIDE), ui->session.field_random_state,
                 SDL_NS_TO_MS(field->clock.last_tick_ns), tick_ns, counter, SDL_GetPerformanceFrequency(),
                 field->clock.last_tick_ns);
}

static void finish_field_menu(setup *ui) {
    original_field *field = &ui->field;
    fdps_session *session = &ui->session;
    fdps_field_view *view = &field->frame;
    const fdps_field_mode mode = view->mode;
    const unsigned command = view->selected;
    view->mode = FDPS_FIELD_FREE;
    if (mode == FDPS_FIELD_SETTINGS_MENU) {
        if (field->menu_confirmed) {
            uint8_t value;
            if (!fdps_session_toggle_field_setting(session, command, &value)) {
                start_field_menu(ui, FDPS_FIELD_SYSTEM_MENU);
                view->selected = FIELD_RIGHT;
                return;
            }
            /* sub_183D0 @0x184ad 切换 CD 后立即令 sub_30CC0 重新处理本关曲目。 */
            if (command == FIELD_UP) play_scene_music(ui, FDPS_PHASE_PLAYER);
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field setting choice=%u value=%u", command, value);
            start_field_menu(ui, mode);
            view->selected = command;
        } else {
            start_field_menu(ui, FDPS_FIELD_SYSTEM_MENU);
            view->selected = FIELD_RIGHT;
        }
        return;
    }
    if (mode == FDPS_FIELD_ITEM_MENU) {
        if (!field->menu_confirmed) start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
        else if (!start_field_inventory(ui, view->walking, 0)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
        }
        return;
    }
    if (mode == FDPS_FIELD_SYSTEM_MENU || mode == FDPS_FIELD_SAVE_MENU) {
        if (!field->menu_confirmed) {
            if (mode == FDPS_FIELD_SAVE_MENU) start_field_menu(ui, FDPS_FIELD_SYSTEM_MENU);
            return;
        }
        if (mode == FDPS_FIELD_SYSTEM_MENU && command == FIELD_UP) {
            start_field_menu(ui, FDPS_FIELD_SAVE_MENU);
            return;
        }
        if (mode == FDPS_FIELD_SYSTEM_MENU && command == FIELD_RIGHT) {
            start_field_menu(ui, FDPS_FIELD_SETTINGS_MENU);
            return;
        }
        if (mode == FDPS_FIELD_SAVE_MENU && command == FIELD_UP) {
            if (!fdps_opening_scene_prepare_information(field->scene, &session->active.snapshot)) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
                start_field_menu(ui, mode);
                return;
            }
            view->mode = FDPS_FIELD_INFORMATION;
            view->information_step = 0;
            field->information_wait = (fdps_frame_wait){0};
            field->information_published = field->information_ready = field->information_dismissed = false;
            field->next_motion = SDL_GetTicks();
            return;
        }
        char id[16];
        SDL_snprintf(id, sizeof(id), "%s.%u", mode == FDPS_FIELD_SAVE_MENU ? "system" : "field", command);
        if (!start_field_confirmation(ui, id)) {
            ui->result = DESKTOP_ERROR;
            ui->done = true;
        }
        return;
    }
    const fdps_saved_unit *actor = view->walking;
    if (!field->menu_confirmed) {
        if (fdps_session_field_gave_item(session)) {
            const fdps_saved_unit *mover = route_mover(session);
            if (!fdps_session_finish_field_give(session)) {
                ui->result = DESKTOP_ERROR;
                ui->done = true;
                return;
            }
            view->walking = NULL;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field transfer action committed at (%u,%u)", actor->cell.x, actor->cell.y);
            queue_field_arrival(ui, mover);
            if (field->landing_actor || check_field_outcome(ui))
                (void)begin_ready_field_round(ui, SDL_GetTicks(), field->menu_copy_ns);
            return;
        }
        const fdps_saved_cell cursor = fdps_session_cursor(session);
        (void)fdps_session_move_cursor(session, (int)actor->cell.x - cursor.x, (int)actor->cell.y - cursor.y);
        if (cursor.x != actor->cell.x || cursor.y != actor->cell.y) place_field_camera(ui, actor->cell);
        view->walking = NULL;
        field->walk_event = FDPS_FIELD_EVENT_DONE;
        view->mode = FDPS_FIELD_SELECT_LANDING;
        (void)fdps_field_random(&session->field_random_state);
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field movement withdrawn to (%u,%u)",
                     (unsigned)actor->cell.x, (unsigned)actor->cell.y);
        return;
    }
    if (command == FIELD_DOWN) {
        if (start_field_rest(ui)) return;
        if (finish_player_field_wait(ui)) {
            /* sub_15D00 @0x15eba 回场完成后直接交接，至 sub_1E3F0 @0x1e422 起笔实测约 109 µs。 */
            if (original_field_active(ui))
                (void)begin_ready_field_round(ui, SDL_GetTicks(), field->menu_copy_ns + SDL_US_TO_NS(109));
            return;
        }
    } else if (command == FIELD_UP && fdps_session_begin_targets(session)) {
        const fdps_saved_cell target = fdps_session_cursor(session);
        view->mode = FDPS_FIELD_TARGET;
        view->cursor_x = view->walking_cell.x * FDPS_TILE_PREVIEW_SIDE;
        view->cursor_y = view->walking_cell.y * FDPS_TILE_PREVIEW_SIDE;
        const fdps_saved_unit *defender = fdps_resume_actor_at(&session->active, target.x, target.y);
        const fdps_opening_view origin = {&session->active, view->camera_x, view->camera_y, view->cursor_x, view->cursor_y, NULL};
        /* sub_2B4F0 @0x2b578 对 121 号小像保留落点光标，其他目标由 @0x2b5b5 逐格聚焦。 */
        field->target_focus = fdps_opening_focus_path(origin, defender && defender->icon_id == 121 ? view->walking_cell : target);
        /* sub_15D00 @0x15eba 收框返回后准备攻击目标。首关耗时 1.47 ms，末关最后一击耗时 0.88 ms。 */
        const fdps_saved_active_header *header = &session->active.snapshot.header;
        const unsigned search_us = header->stage == 29 && header->actor_count == 19 ? 879u : 1470u;
        field->cursor_draw_ns = field->menu_copy_ns + SDL_US_TO_NS(search_us);
        if (!field->target_focus.steps) finish_target_focus(ui);
        return;
    } else if (command == FIELD_LEFT) {
        if (start_field_spell_list(ui, true)) return;
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
    } else if (command == FIELD_RIGHT) {
        start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
        return;
    }
    start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
}

/* sub_2D360 / 2D480 / 2D590 / 2D6A0 每次移动 4 像素，镜头判断也逐步执行。 */
static void advance_walk_substep(setup *ui, const fdps_saved_cell *path) {
    original_field *field = &ui->field;
    fdps_field_view *view = &field->frame;
    const fdps_saved_cell from = path[field->path_index], to = path[field->path_index - 1];
    const fdps_resume_layer *layer = &ui->session.active.layers[0];
    const int tile = FDPS_TILE_PREVIEW_SIDE;
    int x = from.x * tile - view->camera_x, y = from.y * tile - view->camera_y;
    if (to.x != from.x) {
        view->facing = to.x > from.x ? 3 : 1;
        if (view->facing == 3 && x > 240 && view->camera_x < (int)layer->width * tile - 312) view->camera_x += 4;
        if (view->facing == 1 && x < 48 && view->camera_x >= 4) view->camera_x -= 4;
    } else {
        view->facing = to.y > from.y ? 0 : 2;
        if (view->facing == 0 && y > 120 && view->camera_y < (int)layer->height * tile - 192) view->camera_y += 4;
        if (view->facing == 2 && y < 48 && view->camera_y >= 4) view->camera_y -= 4;
    }
    ++view->substep;
    sync_field_camera(ui);
    if (view->substep == 1)
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field walk (%u,%u) -> (%u,%u)",
                     (unsigned)from.x, (unsigned)from.y, (unsigned)to.x, (unsigned)to.y);
}

/* sub_2D2D0 @0x2d2d0 按回溯路线行走。扫描码 2 在格末画一次，3 连格末也跳过，
 * 两者均保留朝向、移镜和最后一格的事件检查。 */
static bool advance_field_walk(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    fdps_field_view *view = &field->frame;
    if (field->walk_queued) {
        field->walk_queued = false;
        view->walking = fdps_session_route_actor(&ui->session);
        view->mode = FDPS_FIELD_WALK;
        if (!field->round) place_field_camera(ui, view->walking_cell);
    }
    const fdps_saved_cell *path;
    fdps_session_route_cells(&ui->session, &path);
    do {
        if (view->substep == FIELD_WALK_SUBSTEPS) {
            view->walking_cell = path[--field->path_index];
            view->substep = 0;
            if (!field->path_index) {
                fdps_session_face_route_actor(&ui->session, (uint8_t)view->facing);
                if (field->round) {
                    field->next_motion = next_field_tick_ms(field, now);
                    /* 行军或进入另一段演出时，可以直接从移动末帧继续。 */
                    return finish_field_ai(ui, now) || advance_field_round(ui, now);
                }
                fdps_field_event_action event;
                if (!fdps_session_field_walk_event(&ui->session, &event)) {
                    phase_error(ui);
                    ui->result = DESKTOP_ERROR;
                    ui->done = true;
                    return true;
                }
                field->walk_event = event.code;
                start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
                return true;
            }
        }
        advance_walk_substep(ui, path);
    } while (field->walk_key == SDL_SCANCODE_2 ||
             (field->walk_key == SDL_SCANCODE_1 && view->substep < FIELD_WALK_SUBSTEPS));
    if (field->round)
        field->round->world_publish = field->round->step == FIELD_MARCH_ACTIONS ? FIELD_WORLD_PUBLISH :
                                     FIELD_WORLD_AI_ACTION;
    else field->next_motion = next_field_tick_ms(field, now);
    return true;
}

/* sub_262A0 @0x262a0 播放道具效果，sub_119B0 @0x119b0 在演出返回后结束单位行动。 */
static bool start_field_cure(setup *ui) {
    original_field *field = &ui->field;
    fdps_field_cure action;
    if (!fdps_session_field_cure(&ui->session, &action)) return false;
    if (fdps_field_story_item(action.kind)) {
        unsigned fragment;
        uint8_t portrait;
        if (!fdps_session_begin_story_item(&ui->session, &fragment, &portrait)) return false;
        const fdps_field_view *frame = &field->frame;
        const fdps_opening_view view = {&ui->session.active, frame->camera_x, frame->camera_y,
                                        frame->cursor_x, frame->cursor_y, NULL};
        if (!start_script(ui, fdps_opening_begin_field_dialogue(view, fragment), FIELD_ITEM_DIALOGUE)) {
            fdps_session_abort_item_presentation(&ui->session);
            return false;
        }
        ui->opening->field_event.portrait = portrait;
        SDL_memcpy(ui->opening->view.framebuffer, field->view.framebuffer, sizeof(field->view.framebuffer));
        SDL_memcpy(ui->opening->view.dac, field->view.dac, sizeof(field->view.dac));
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field item dialogue id=%u fragment=%u portrait=%u",
                     action.id, fragment, portrait);
        return true;
    }
    field_cure *cure = SDL_calloc(1, sizeof(*cure));
    if (!cure) {
        if (action.kind == FDPS_FIELD_REUSABLE_QUAKE || fdps_field_damage_item(action.kind))
            fdps_session_abort_item_presentation(&ui->session);
        return false;
    }
    if (action.kind == FDPS_FIELD_REUSABLE_QUAKE || action.kind == FDPS_FIELD_DAMAGE_QUAKE || action.kind == FDPS_FIELD_RAY_DAMAGE) {
        cure->action = action;
        field->cure = cure;
        /* sub_27180 @0x2746f 在敌方射线的浮字前隐藏光标。 */
        field->frame.mode = field->round && action.kind == FDPS_FIELD_RAY_DAMAGE ? FDPS_FIELD_PHASE : FDPS_FIELD_PHASE_CURSOR;
        if (action.kind != FDPS_FIELD_REUSABLE_QUAKE)
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field item %s id=%u target=%u",
                         action.kind == FDPS_FIELD_RAY_DAMAGE ? "direct" : "earthquake", action.id, action.target);
        if (!(action.kind == FDPS_FIELD_RAY_DAMAGE ? start_field_damage_popup(ui, SDL_GetTicks()) : advance_field_quake(ui))) {
            fdps_session_abort_item_presentation(&ui->session);
            close_field_cure(field);
            return false;
        }
        return true;
    }
    if (fdps_field_damage_item(action.kind)) {
        unsigned saf;
        if (!fdps_session_begin_damage_item(&ui->session, &saf)) {
            SDL_free(cure);
            return false;
        }
        SDL_snprintf(cure->source, sizeof(cure->source), "MISC.VFS/EMG%02u.SAF", saf);
    } else {
        const char *name = action.kind == FDPS_FIELD_CURE_HP || action.kind == FDPS_FIELD_REUSABLE_HP ?
                           "POSION.SAF" : action.kind == FDPS_FIELD_CURE_MP ? "CUREMP.SAF" : "CURE.SAF";
        SDL_snprintf(cure->source, sizeof(cure->source), "MISC.VFS/%s", name);
    }
    const char *asset = cure->source + sizeof("MISC.VFS/") - 1;
    if (!read_install_saf(&ui->disc, "MISC.VFS", asset, &cure->clip, &cure->bytes) ||
        !play_field_saf_sample(ui, &cure->clip, 0, cure->source)) {
        if (fdps_field_damage_item(action.kind)) fdps_session_abort_item_presentation(&ui->session);
        SDL_free(cure->bytes);
        SDL_free(cure);
        return false;
    }
    cure->action = action;
    field->cure = cure;
    field->frame.mode = field->round ? FDPS_FIELD_PHASE_ITEM_CURSOR : FDPS_FIELD_PHASE_CURSOR;
    field->frame.cure_target = &ui->session.active.snapshot.actors[action.target];
    field->frame.cure_kind = action.kind;
    field->next_motion = next_field_tick_ms(field, SDL_GetTicks());
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field item effect %s id=%u target=%u",
                 cure->source, (unsigned)action.id, action.target);
    return true;
}

static bool start_original_spell(setup *ui, const fdps_field_spell_choice *spell) {
    if (!fdps_session_spell_on_map(&ui->session)) return prepare_original_spell_duel(ui, spell);
    field_map_spell *effect = SDL_calloc(1, sizeof(*effect));
    if (!effect) return SDL_OutOfMemory();
    effect->choice = *spell;
    char asset[16];
    const unsigned hit = spell->id == spell_hit_saf_alias[0] ? spell_hit_saf_alias[1] : spell->id;
    SDL_snprintf(asset, sizeof(asset), "EMG%02u.SAF", hit);
    if (!read_install_saf(&ui->disc, "MISC.VFS", asset, &effect->clip, &effect->bytes)) {
        SDL_free(effect);
        return false;
    }
    SDL_snprintf(effect->source, sizeof(effect->source), "MISC.VFS/%s", asset);
    ui->field.map_spell = effect;
    ui->field.frame.mode = FDPS_FIELD_PHASE;
    ui->field.next_motion = next_field_tick_ms(&ui->field, SDL_GetTicks());
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS original map spell id=%u source=%s targets=%u", spell->id,
                 effect->source, spell->count);
    return true;
}

static bool finish_map_spell(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    fdps_session *session = &ui->session;
    const fdps_saved_unit *actor = fdps_session_route_actor(session);
    if (!actor) return SDL_SetError("Original map spell lost its caster");
    const fdps_saved_unit *mover = route_mover(session);
    const unsigned caster = (unsigned)(actor - session->active.snapshot.actors);
    const unsigned experience = fdps_session_field_spell_experience(session);
    if (!fdps_session_commit_field_spell(session)) return false;
    const field_map_spell *effect = field->map_spell;
    for (unsigned i = 0; i < effect->choice.count; ++i) {
        const unsigned slot = effect->choice.targets[i];
        const fdps_saved_unit *unit = &session->active.snapshot.actors[slot];
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS map spell result id=%u target=%u hp=%u mp=%u status=%u,%u,%u exp=%u",
                     effect->choice.id, slot, fdps_save_unit_hp(unit), fdps_save_unit_mp(actor),
                     unit->poison_turns, unit->action_lock, unit->bytes_27_36[0], experience);
    }
    close_map_spell(field);
    field->frame.walking = NULL;
    if (field->round) {
        if (!session->field_ai_after_spell) ++field->round->actor;
    } else {
        field->frame.mode = FDPS_FIELD_FREE;
        place_field_camera(ui, fdps_session_cursor(session));
        queue_field_arrival(ui, mover);
    }
    field_reward *reward = &field->reward;
    reward->actor = reward->loot_actor = (uint8_t)caster;
    reward->amount = (uint8_t)experience;
    reward->loot_count = fdps_session_field_loot(session, reward->loot);
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field spell committed");
    return begin_field_fall(ui, 0) && (field->fall || begin_field_reward(ui, now, 0));
}

static bool cast_selected_spell(setup *ui) {
    const fdps_field_spell_choice *spell = fdps_session_field_spell(&ui->session);
    const fdps_saved_cell caster = ui->field.frame.walking_cell;
    if (spell && spell->id == 21) place_field_camera(ui, caster);
    /* sub_27C20 @0x27ec3 在直线选格返回后播放基础音效，再进入对决。 */
    if (spell && spell->parameters.range >= FDPS_ATTACK_AXIAL_RANGE) play_field_sfx(ui, "CHESS.WAV", "spell ray");
    if (!spell || !start_original_spell(ui, spell)) {
        phase_error(ui);
        fdps_session_cancel_targets(&ui->session);
        place_field_camera(ui, caster);
        if (!start_field_spell_list(ui, false)) start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
    }
    return true;
}

/* sub_288F0 @0x289fd 和 sub_262A0 @0x26473 从 MISC.VFS 取同一音效，画完当前偏移才取下一对随机数。 */
static bool next_field_effect_frame(setup *ui, fdps_field_effect_step *step, unsigned *tick) {
    for (;;) {
        const uint32_t seed = ui->session.field_random_state;
        if (!fdps_session_next_field_effect(&ui->session, step)) return false;
        if (step->phase != FDPS_QUAKE_SOUND) {
            if (step->phase == FDPS_QUAKE_DRAW) {
                ++*tick;
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field earthquake frame=%u dx=%d dy=%d seed=%" PRIu32,
                             *tick, step->dx, step->dy, seed);
            }
            return true;
        }
        if (ui->cd.audio && ui->session.active.snapshot.header.wave_effects) {
            if (fdps_wav_play_misc_sfx(ui->cd.audio, &ui->disc, 0, false, "EARQU.WAV", 1.0f, NULL) < 0)
                return SDL_SetError("Cannot play MISC.VFS/EARQU.WAV");
            SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS field earthquake source MISC.VFS/EARQU.WAV");
        }
    }
}

/* sub_28610 @0x28610 从冻结地图起步。sub_222C0 @0x222c0 在每一拍的活动地图上叠画。 */
static bool start_spell_film(setup *ui, field_map_spell *spell) {
    const bool overlay = spell->intro.phase == FDPS_SPELL_MAP_OVERLAY;
    field_spell_film *film = SDL_calloc(1, sizeof(*film) + (overlay ? 0 : VGA_W * VGA_H));
    if (!film) return SDL_OutOfMemory();
    spell->film = film;
    char asset[16];
    SDL_snprintf(asset, sizeof(asset), overlay ? "EMG%02u-1.SAF" : "MAG%02u.SAF", spell->intro.resource);
    if (!read_install_saf(&ui->disc, "MISC.VFS", asset, &film->clip, &film->bytes)) return false;
    if (!film->clip.info.entries[FDPS_SAF_FRAMES]) return SDL_SetError("Empty original spell animation %s", asset);
    if (overlay) {
        SDL_snprintf(film->source, sizeof(film->source), "MISC.VFS/%s", asset);
        spell->step = MAP_SPELL_OVERLAY;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS map spell overlay %s frames=%u",
                     film->source, film->clip.info.entries[FDPS_SAF_FRAMES]);
        return true;
    }
    SDL_memcpy(film->background, ui->field.view.framebuffer, VGA_W * VGA_H);
    spell->step = MAP_SPELL_FILM;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field earthquake film MISC.VFS/%s frames=%u blend=%u",
                 asset, film->clip.info.entries[FDPS_SAF_FRAMES], spell->intro.steps);
    return true;
}

/* sub_288F0 @0x288f0 按闪屏、扣 MP、震动、目标特效及结果队列的顺序推进。 */
static bool advance_map_spell(setup *ui, Uint64 now) {
    field_map_spell *effect = ui->field.map_spell;
    resume_frame_wait(&effect->wait, field_tick(&ui->field, now));
    effect->published = false;
    if (effect->step != MAP_SPELL_INTRO) ++effect->tick;
    if (effect->step == MAP_SPELL_FLASH) {
        if (effect->tick < 8) return true;
        uint16_t mp;
        if (!fdps_session_charge_field_spell(&ui->session, &mp)) return false;
        effect->step = fdps_session_field_spell_intro(&ui->session) ? MAP_SPELL_INTRO : MAP_SPELL_SAF;
        effect->tick = 0;
        if (effect->step == MAP_SPELL_SAF) return play_field_saf_sample(ui, &effect->clip, 0, effect->source);
    }
    if (effect->step == MAP_SPELL_FILM) {
        field_spell_film *film = effect->film;
        fdps_saf_frame frame;
        if (fdps_saf_read_frame(&film->clip, film->frame, &frame) != 0) return SDL_SetError("Invalid earthquake film frame");
        if (++film->elapsed < (unsigned)SDL_max(1, frame.duration_ticks)) return true;
        film->elapsed = 0;
        if (++film->frame < film->clip.info.entries[FDPS_SAF_FRAMES]) return true;
        film->frame = 0;
        if (effect->tick <= effect->intro.steps) return true;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field earthquake film finished draws=%u", effect->tick);
        effect->step = MAP_SPELL_INTRO;
        effect->tick = 0;
    }
    if (effect->step == MAP_SPELL_FADE) {
        if (effect->tick <= effect->intro.steps) return true;
        effect->step = MAP_SPELL_INTRO;
        effect->tick = 0;
    }
    if (effect->step == MAP_SPELL_INTRO) {
        if (!next_field_effect_frame(ui, &effect->intro, &effect->tick)) return false;
        if (effect->intro.phase == FDPS_QUAKE_FILM) return start_spell_film(ui, effect);
        if (effect->intro.phase == FDPS_SPELL_MAP_OVERLAY && !start_spell_film(ui, effect)) return false;
        if (effect->intro.phase == FDPS_QUAKE_FADE_IN) {
            if (fd_vga_core_palette_add(&ui->field.view, 0, 255, 63) != 0) return false;
            SDL_memset(ui->field.view.framebuffer, 0, VGA_W * VGA_H);
            fd_vga_core_upload(&ui->field.view);
            effect->step = MAP_SPELL_FADE;
            return fd_vga_core_output_error(&ui->field.view) == 0;
        }
        if (effect->intro.phase == FDPS_QUAKE_DRAW) return true;
        if (effect->intro.phase == FDPS_QUAKE_RESTORE) {
            effect->step = MAP_SPELL_SAF;
            effect->tick = 0;
            return play_field_saf_sample(ui, &effect->clip, 0, effect->source);
        }
        if (effect->step != MAP_SPELL_OVERLAY) return SDL_SetError("Unexpected original spell introduction");
    }
    if (effect->step == MAP_SPELL_OVERLAY) {
        field_spell_film *film = effect->film;
        while (film->frame < film->clip.info.entries[FDPS_SAF_FRAMES]) {
            if (fdps_saf_read_frame(&film->clip, film->frame, &film->current) != 0)
                return SDL_SetError("Invalid original map overlay frame %u", film->frame);
            if (film->current.duration_ticks > 0 && film->elapsed < (unsigned)film->current.duration_ticks) {
                ++film->elapsed;
                return true;
            }
            ++film->frame;
            film->elapsed = 0;
        }
        if (!fdps_session_next_field_effect(&ui->session, &effect->intro) || effect->intro.phase != FDPS_FIELD_EFFECT_END)
            return SDL_SetError("Missing original map overlay ending");
        effect->wait = (fdps_frame_wait){0};
        effect->step = MAP_SPELL_SAF;
        effect->tick = 0;
        return play_field_saf_sample(ui, &effect->clip, 0, effect->source);
    }
    if (effect->step == MAP_SPELL_SAF) {
        if (effect->tick < 2u * effect->clip.info.entries[FDPS_SAF_FRAMES])
            return (effect->tick & 1u) || play_field_saf_sample(ui, &effect->clip, effect->tick / 2, effect->source);
        if (effect->choice.id == 17) {
            effect->step = MAP_SPELL_STATUS;
            effect->tick = 0;
            return true;
        }
    }
    if (effect->step == MAP_SPELL_STATUS && effect->tick < 16) return true;
    if (effect->step == MAP_SPELL_POPUP) {
        if (effect->tick < FIELD_CURE_RESULT) return true;
        effect->step = MAP_SPELL_HOLD;
        ui->field.next_motion = now + 500;
        return true;
    }
    while (effect->step <= MAP_SPELL_STATUS || fdps_session_map_spell_pending(&ui->session)) {
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS map spell resolve id=%u RNG=0x%08" PRIx32,
                     effect->choice.id, ui->session.field_random_state);
        if (!fdps_session_resolve_map_spell(&ui->session, effect->result)) return false;
        for (unsigned i = 0; i < effect->choice.count; ++i) {
            const unsigned kind = effect->result[i].kind;
            if (kind == FDPS_MAP_SPELL_NONE) continue;
            const fdps_saved_cell cell = ui->session.active.snapshot.actors[effect->choice.targets[i]].cell;
            if (kind == FDPS_MAP_SPELL_MOVE) {
                place_field_camera(ui, cell);
                continue;
            }
            if (kind == FDPS_MAP_SPELL_REPEAT) {
                effect->step = MAP_SPELL_SAF;
                effect->tick = 0;
                return play_field_saf_sample(ui, &effect->clip, 0, effect->source);
            }
            /* sub_1F340 @0x1f35c 队列为空时跳过 22 帧。效果已经结算。 */
            if (!field_popup_visible(&ui->field, cell)) continue;
            effect->step = MAP_SPELL_POPUP;
            effect->wait = (fdps_frame_wait){0};
            effect->draw_ns = 0;
            effect->tick = 0;
            return true;
        }
        effect->step = MAP_SPELL_HOLD;
    }
    return finish_map_spell(ui, now);
}

static bool finish_player_field_item(setup *ui, const fdps_saved_unit *mover) {
    original_field *field = &ui->field;
    field->frame.walking = NULL;
    field->frame.mode = FDPS_FIELD_FREE;
    /* sub_252B0 成功返回后，sub_2BAE0 @0x2bae0 从当前选目标的镜头继续滚动。 */
    fdps_field_follow_cursor(&ui->session.active.layers[0], fdps_session_cursor(&ui->session),
                             &field->frame.camera_x, &field->frame.camera_y);
    sync_field_camera(ui);
    queue_field_arrival(ui, mover);
    return field->landing_actor || check_field_outcome(ui);
}

static bool finish_field_damage_item(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    fdps_session *session = &ui->session;
    const fdps_saved_unit *caster = fdps_session_route_actor(session);
    if (!caster || !fdps_session_settle_damage_item(session)) return false;
    field_reward *reward = &field->reward;
    reward->damage_item = field->cure->action.id;
    reward->loot_actor = (unsigned)(caster - session->active.snapshot.actors);
    reward->loot_count = fdps_session_field_loot(session, reward->loot);
    close_field_cure(field);
    return begin_field_fall(ui, 0) && (field->fall || begin_field_reward(ui, now, 0));
}

static bool start_field_damage_popup(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    field_cure *cure = field->cure;
    const uint32_t random = ui->session.field_random_state;
    if (!fdps_session_apply_damage_item(&ui->session, cure->amounts)) return false;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field item damage id=%u RNG=0x%08" PRIx32, cure->action.id, random);
    bool visible = false;
    for (unsigned i = 0; i < cure->action.count; ++i) {
        const unsigned slot = cure->action.targets[i];
        visible |= field_popup_visible(field, ui->session.active.snapshot.actors[slot].cell);
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field item damage target=%u amount=%u", slot, cure->amounts[i]);
    }
    if (!visible) return finish_field_damage_item(ui, now);
    cure->tick = 2u * cure->clip.info.entries[FDPS_SAF_FRAMES];
    cure->published = false;
    field->next_motion = now;
    return true;
}

static bool advance_field_quake(setup *ui) {
    original_field *field = &ui->field;
    field_cure *cure = field->cure;
    const fdps_saved_unit *mover = route_mover(&ui->session);
    for (;;) {
        if (!next_field_effect_frame(ui, &cure->quake, &cure->tick)) return false;
        switch (cure->quake.phase) {
        case FDPS_QUAKE_SOUND:
            break;
        case FDPS_QUAKE_DRAW:
            cure->published = false;
            field->next_motion = SDL_GetTicks();
            return true;
        case FDPS_QUAKE_RESTORE:
            if (cure->action.kind == FDPS_FIELD_DAMAGE_QUAKE) return start_field_damage_popup(ui, SDL_GetTicks());
            break;
        case FDPS_FIELD_EFFECT_END:
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field item retained id=%u center=(%u,%u)",
                         (unsigned)cure->action.id, cure->action.cell.x, cure->action.cell.y);
            close_field_cure(field);
            return finish_player_field_item(ui, mover);
        default:
            return SDL_SetError("Invalid earthquake item presentation");
        }
    }
}

static bool advance_field_cure(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    fdps_session *session = &ui->session;
    field_cure *cure = field->cure;
    if (cure->quake.phase == FDPS_QUAKE_DRAW) return advance_field_quake(ui);
    const unsigned effect_ticks = 2u * cure->clip.info.entries[FDPS_SAF_FRAMES];
    const bool boost = fdps_field_item_boost(cure->action.kind);
    const unsigned flash_end = effect_ticks + (boost || fdps_field_damage_item(cure->action.kind) ? 0 : FIELD_CURE_FLASH);
    const bool reusable = cure->action.kind == FDPS_FIELD_REUSABLE_HP;
    const bool damage = fdps_field_damage_item(cure->action.kind);
    const bool heal = cure->action.kind == FDPS_FIELD_CURE_HP || cure->action.kind == FDPS_FIELD_CURE_MP || reusable;
    const bool result = damage || heal || boost || cure->action.had_status;
    const unsigned total = flash_end + (result ? FIELD_CURE_RESULT : 0);
    resume_frame_wait(&cure->wait, field_tick(field, now));
    if (damage && cure->tick + 1 == effect_ticks) return start_field_damage_popup(ui, now);
    if (!cure->holding && cure->tick + 1 < total) {
        cure->published = false;
        ++cure->tick;
        if ((heal || boost) && cure->tick == flash_end) {
            const uint32_t random = session->field_random_state;
            if (reusable) {
                if (!fdps_session_apply_reusable_hp(session, cure->amounts)) return false;
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field reusable HP id=%u RNG=0x%08" PRIx32, cure->action.id, random);
                for (unsigned i = 0; i < cure->action.count; ++i)
                    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field reusable HP target=%u amount=%u",
                                 (unsigned)cure->action.targets[i], cure->amounts[i]);
            } else {
                if (!fdps_session_apply_field_item_result(session, cure->action.kind, cure->amounts)) return false;
                if (boost) SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field stat increased id=%u amount=%u", cure->action.id, cure->amounts[0]);
                else SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field %s recovery amount=%u RNG=0x%08" PRIx32 " missed=%u",
                                  cure->action.kind == FDPS_FIELD_CURE_MP ? "MP" : "HP", cure->amounts[0], random, (unsigned)cure->action.missed);
            }
        }
        return cure->tick >= effect_ticks || (cure->tick & 1u) ||
               play_field_saf_sample(ui, &cure->clip, cure->tick / 2, cure->source);
    }
    if (!cure->holding && result) {
        cure->holding = true;
        field->next_motion = now + 500;
        return true;
    }
    const fdps_saved_unit *mover = route_mover(session);
    if (damage) return finish_field_damage_item(ui, now);
    if (!fdps_session_commit_field_cure(session)) return false;
    const fdps_saved_unit *target = &session->active.snapshot.actors[cure->action.target];
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field item committed id=%u slot=%u target=%u hp=%u poison=%u lock=%u mp=%u",
                 (unsigned)cure->action.id, cure->action.slot, cure->action.target,
                 (unsigned)fdps_save_unit_hp(target), (unsigned)target->poison_turns, (unsigned)target->action_lock,
                 (unsigned)fdps_save_unit_mp(target));
    close_field_cure(field);
    if (field->round) {
        if (session->field_ai_after_item) return finish_field_encounter(ui, now, 0);
        field->frame.walking = NULL;
        ++field->round->actor;
        field->frame.mode = FDPS_FIELD_PHASE;
    } else return finish_player_field_item(ui, mover);
    return true;
}

static bool advance_field_inventory(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    fdps_field_view *view = &field->frame;
    const bool spell = view->mode == FDPS_FIELD_SPELL_LIST;
    field->next_motion = now + 2 * FIELD_RETRACE_MS;
    if (field->menu_motion == FIELD_MENU_OPENING) {
        if (++field->menu_step == FIELD_INVENTORY_STEPS) {
            if (!spell && field->item_slot &&
                !fdps_opening_scene_inventory(field->scene, field->panel_actor, field->inventory, field->item_slot)) return false;
            field->menu_motion = FIELD_MENU_WAITING;
            if (spell) SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field spells ready count=%u selected=%u",
                                    field->spell_count, (unsigned)field->spell_ids[field->spell_slot]);
            else SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field inventory ready slot=%u", field->item_slot);
        }
        return true;
    }
    if (field->menu_step > 0) {
        --field->menu_step;
        return true;
    }
    if (spell) {
        if (!field->menu_confirmed) {
            start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
        } else {
            view->mode = FDPS_FIELD_SPELL_TARGET;
            const fdps_spell_parameters spell_row = field->spells[field->spell_ids[field->spell_slot]];
            view->self_centered_spell = !spell_row.range;
            view->spell_area = spell_row.range ? spell_row.area : 0;
            const fdps_saved_cell target = fdps_session_cursor(&ui->session);
            const fdps_saved_unit *unit = fdps_session_actor_at(&ui->session, target.x, target.y);
            const int tile = FDPS_TILE_PREVIEW_SIDE;
            view->cursor_x = view->walking_cell.x * tile;
            view->cursor_y = view->walking_cell.y * tile;
            const fdps_opening_view origin = {&ui->session.active, view->camera_x, view->camera_y,
                                              view->cursor_x, view->cursor_y, NULL};
            field->target_focus = fdps_opening_focus_path(origin, unit && unit->icon_id == 121 ?
                                                         view->walking_cell : target);
            fdps_opening_scene_begin_range(field->scene);
            if (!field->target_focus.steps) finish_target_focus(ui);
        }
        return true;
    }
    if (field->chest.actor) {
        view->mode = FDPS_FIELD_PHASE;
        if (field->menu_confirmed) {
            field->chest.discarded = field->panel_actor->items[field->item_slot].id;
            if (!fdps_session_commit_field_chest(&ui->session, field->chest.actor - 1, (int)field->item_slot))
                return false;
        }
        return step_player_chest(ui, field->menu_confirmed ? FD2_FLOW_YES : FD2_FLOW_NO);
    }
    if (field->reward.phase == FIELD_REWARD_LOOT_SELECT) {
        field_reward *reward = &field->reward;
        const fdps_field_loot *loot = &reward->loot[reward->loot_next];
        if (!reward->damage_item) view->walking = NULL;
        view->mode = FDPS_FIELD_PHASE;
        if (field->menu_confirmed) {
            if (!fdps_session_replace_field_loot(&ui->session, reward->loot_actor, field->item_slot,
                                                 (unsigned)loot->value)) return false;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field loot replaced slot=%u", field->item_slot);
            return finish_field_loot(ui, now);
        }
        reward->loot_message = FIELD_LOOT_DISCARDED;
        reward->phase = FIELD_REWARD_LOOT_DELAY;
        field->next_motion = now + 100;
        return true;
    }
    if (view->selected == FIELD_LEFT && field->panel_actor != view->walking) {
        if (field->menu_confirmed) {
            if (!fdps_session_commit_field_give(&ui->session, (int)field->item_slot)) return false;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field transfer exchanged slot=%u", field->item_slot);
        } else fdps_session_cancel_targets(&ui->session);
        start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
        return true;
    }
    if (view->selected == FIELD_DOWN) {
        int slot = field->menu_confirmed ? (int)field->item_slot : -1;
        if (!fdps_session_discard_field_item(&ui->session, slot)) return false;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field discard slot=%d", slot);
        start_field_menu(ui, fdps_save_unit_item_count(view->walking) ? FDPS_FIELD_ITEM_MENU : FDPS_FIELD_UNIT_MENU);
        return true;
    }
    if (!field->menu_confirmed) {
        start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
        return true;
    }
    fdps_saved_cell target = fdps_session_cursor(&ui->session);
    const fdps_saved_unit *first = fdps_resume_actor_at(&ui->session.active, target.x, target.y);
    if (first && first->icon_id == 121) target = view->walking_cell;
    view->mode = FDPS_FIELD_ITEM_TARGET;
    view->spell_area = view->selected == FIELD_UP ? field->inventory[field->item_slot].area : 0;
    view->cursor_x = view->walking_cell.x * FDPS_TILE_PREVIEW_SIDE;
    view->cursor_y = view->walking_cell.y * FDPS_TILE_PREVIEW_SIDE;
    /* sub_2B4F0 @0x2b5b5 经 sub_2D7C0 逐格聚焦首个目标，沿途移动过的镜头保留到选格。 */
    const fdps_opening_view origin = {&ui->session.active, view->camera_x, view->camera_y,
                                      view->cursor_x, view->cursor_y, NULL};
    field->target_focus = fdps_opening_focus_path(origin, target);
    fdps_opening_scene_begin_range(field->scene);
    if (!field->target_focus.steps) finish_target_focus(ui);
    return true;
}

/* sub_16130 @0x16130 开框期间保留输入，sub_16200 @0x1621d 每次绘制前读取一键。 */
static void poll_field_menu_key(setup *ui) {
    if (!original_command_menu(ui->field.frame.mode)) return;
    const SDL_Scancode key = take_field_key(&ui->field.menu_input);
    if (key != SDL_SCANCODE_UNKNOWN) (void)original_field_key(ui, key);
}

static bool advance_original_field(setup *ui, Uint64 now) {
    if (!original_field_active(ui)) return false;
    advance_game_clock(ui, SDL_MS_TO_NS(now));
    original_field *field = &ui->field;
    fdps_field_view *view = &field->frame;
    if (view->mode == FDPS_FIELD_OVERVIEW) {
        if (now < field->next_motion) return false;
        if (field->overview_phase == OVERVIEW_CLOSING) {
            if (--field->overview_zoom == 0) {
                view->mode = FDPS_FIELD_FREE;
                field->next_frame = now;
                /* sub_2BAE0 在收图返回后仍可读到尚未松开的扫描码。 */
                field->cursor_key = field->overview_key;
                field->cursor_key_sampled = false;
                field->overview_key = SDL_SCANCODE_UNKNOWN;
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field overview returned");
            }
        } else if (field->overview_zoom < FDPS_OVERVIEW_ZOOM_STEPS) ++field->overview_zoom;
        else if (field->overview_phase == OVERVIEW_OPENING) {
            field->overview_phase = OVERVIEW_WAITING;
            field->overview_pulse = 0;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field overview ready");
        } else field->overview_pulse = (field->overview_pulse + 1u) & 15u;
        /* sub_2E160 @0x2e393 每过两个游戏时钟更新一次标记，两个端点各停两拍。 */
        field->next_motion = field->overview_phase == OVERVIEW_WAITING ?
                             next_field_tick_ms(field, now) + GAME_TICK_MS : now + FIELD_OVERVIEW_STEP_MS;
        return true;
    }
    if (view->mode == FDPS_FIELD_INFORMATION) {
        if (!field->information_published || now < field->next_motion) return !field->information_published;
        field->information_published = false;
        if (view->information_step == FDPS_INFORMATION_OPEN_STEPS - 1 && !field->information_dismissed) {
            if (!field->information_ready) SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field information ready");
            field->information_ready = true;
        } else if (++view->information_step == FDPS_INFORMATION_OPEN_STEPS + FDPS_INFORMATION_CLOSE_STEPS) {
            view->mode = FDPS_FIELD_FREE;
            field->next_frame = 0;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field information closed");
        }
        return true;
    }
    if (field->target_confirm == FIELD_TARGET_CONFIRM_WAIT) {
        if (now < field->next_frame) return false;
        field->target_confirm = FIELD_TARGET_SELECT;
        if (view->mode == FDPS_FIELD_ITEM_TARGET) {
            if (!start_field_cure(ui)) {
                phase_error(ui);
                fdps_session_cancel_targets(&ui->session);
                if (!start_field_inventory(ui, view->walking, field->item_slot)) start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
            }
            return true;
        }
        /* sub_15D00 @0x15f4b 仅在 sub_2B4F0 的确认帧和等待返回后进入攻防。 */
        if (view->mode == FDPS_FIELD_SPELL_TARGET) {
            if (fdps_session_spell_needs_destination(&ui->session)) {
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field teleport destination selection");
                return true;
            }
            return cast_selected_spell(ui);
        }
        const bool handled = confirm_field_attack(ui);
        if (!ui->session.route && view->mode == FDPS_FIELD_TARGET) {
            view->walking = NULL;
            view->mode = FDPS_FIELD_FREE;
            place_field_camera(ui, fdps_session_cursor(&ui->session));
        }
        return handled;
    }
    if (field->rest == FIELD_REST_DRAW) return true;
    const bool recovering = field->rest == FIELD_REST_HOLD;
    if (recovering) {
        if (now < field->next_motion) return false;
        if (field->round) {
            field->next_motion = next_field_tick_ms(field, now);
            finish_field_ai(ui, now);
            field->rest = FIELD_REST_NONE;
            return true;
        }
        field->rest = FIELD_REST_NONE;
        /* sub_15D00 @0x160aa 回血和行动位写入后直接交接最后一名玩家单位的回合。 */
        if (!finish_player_field_wait(ui)) {
            start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
            return true;
        }
        if (!original_field_active(ui)) return true;
    }
    if (field->confirmation) {
        if (!field->confirmation->published) return true;
        if (now < field->next_motion) return false;
        bool redraw;
        if (advance_field_confirmation(ui, now, &redraw)) return redraw;
        ui->done = true;
        ui->result = DESKTOP_ERROR;
        return false;
    }
    if (field->reward.phase == FIELD_REWARD_VICTORY) return true;
    if (field_action_presenting(field)) {
        if ((field->fall && !field->fall->published) || (field->defeat && !field->defeat->published) ||
            (field->cure && !field->cure->published) ||
            (field->map_spell && !field->map_spell->published) ||
            (field->reward.phase == FIELD_REWARD_EXPERIENCE && !field->reward.published)) return true;
        if (now < field->next_motion) return false;
        field->next_motion = next_field_tick_ms(field, now);
        if (field->defeat && field->defeat->step == FIELD_LOSS_WAIT) return false;
        if (field->defeat ? advance_field_defeat(ui) : field->fall ? advance_field_fall(ui) :
            field->cure ? advance_field_cure(ui, now) : field->map_spell ? advance_map_spell(ui, now) :
            advance_field_reward(ui, now)) return true;
        ui->result = DESKTOP_ERROR;
        ui->done = true;
        return false;
    }
    if (field->landing_actor) {
        if (begin_player_field_landing(ui, now)) return true;
        ui->done = true;
        ui->result = DESKTOP_ERROR;
        return false;
    }
    /* sub_38B60 @0x38c76 等待首张停镜帧提交后才继续。对白返回与战场推进可以发生在同一轮。 */
    if (timed_event_focus(field->round) && field->round->world_publish) return true;
    if (begin_ready_field_round(ui, now, recovering ? field->rest_draw_ns : 0)) return true;
    if (field->target_focus.view.scene && field->target_focus.step == field->target_focus.steps && now >= field->next_frame)
        finish_target_focus(ui);
    const bool command_menu = original_command_menu(view->mode);
    if (command_menu && field->menu_frame_pending) return true;
    if (!original_field_moving(field)) {
        const bool frame_due = now >= field->next_frame;
        if (frame_due && command_menu) {
            poll_field_menu_key(ui);
            field->menu_frame_pending = true;
        }
        return recovering || frame_due;
    }
    if (now < field->next_motion) return false;
    if (field->walk_queued || view->mode == FDPS_FIELD_WALK) return advance_field_walk(ui, now);
    if (field->round) return advance_field_round(ui, now);
    if (field->inspection) {
        advance_field_inspection(ui, now);
    } else if (original_field_panel(view->mode)) {
        if (!advance_field_inventory(ui, now)) {
            if (field->chest.actor) {
                phase_error(ui);
                ui->result = DESKTOP_ERROR;
                ui->done = true;
            } else {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
                start_field_menu(ui, view->mode == FDPS_FIELD_SPELL_LIST ? FDPS_FIELD_UNIT_MENU : FDPS_FIELD_ITEM_MENU);
            }
        }
    }
    else if (field->menu_motion == FIELD_MENU_OPENING) {
        if (++field->menu_step == SDL_arraysize(menu_open_radii)) {
            field->menu_motion = FIELD_MENU_WAITING;
            view->radius = 24;
            if (view->mode == FDPS_FIELD_UNIT_MENU) {
                const Uint64 time_ns = SDL_GetTicksNS(), counter = SDL_GetPerformanceCounter();
                const Uint64 ms = SDL_NS_TO_MS(time_ns);
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field unit menu clock=%" PRIu64 " next_ms=%" PRIu64
                             " time_ns=%" PRIu64 " counter=%" PRIu64 " frequency=%" PRIu64 " next_ns=%" PRIu64,
                             field_tick(field, ms), next_field_tick_ms(field, ms), time_ns, counter,
                             SDL_GetPerformanceFrequency(), next_game_tick_ns(&field->clock, SDL_MS_TO_NS(ms)));
            }
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field %s menu ready choice=%u disabled=%u",
                         field_menu_name(view->mode),
                         view->selected, view->disabled);
            poll_field_menu_key(ui);
        } else view->radius = menu_open_radii[field->menu_step];
        field->next_motion = now + FIELD_MENU_STEP_MS;
    } else if (field->menu_motion == FIELD_MENU_RESTORED) {
        finish_field_menu(ui);
        return true;
    } else if (command_menu && field->menu_step < 6u) {
            if (!field->menu_step && view->mode != FDPS_FIELD_SYSTEM_MENU) play_field_sfx(ui, "OPWIN.WAV", "command");
        view->radius = 23u - 4u * field->menu_step++;
        field->next_motion = now + FIELD_MENU_STEP_MS;
    } else if (command_menu) {
        /* sub_15D00 @0x15eb5 与 sub_14AB0 @0x14b46 收菜单后均先调用 sub_2BEB0。 */
        field->menu_motion = FIELD_MENU_RESTORE;
    } else if (view->radius > 4) {
        view->radius -= 4;
        field->next_motion = now + FIELD_MENU_STEP_MS;
    } else finish_field_menu(ui);
    if (command_menu) field->menu_frame_pending = true;
    return true;
}

/* sub_2B4F0 @0x2b4f0 允许光标离开目标；确认仍检查武器射程和敌我。 */
static bool field_target_key(setup *ui, SDL_Scancode key, bool confirm, bool cancel) {
    fdps_field_view *view = &ui->field.frame;
    fdps_session *session = &ui->session;
    const int tile = FDPS_TILE_PREVIEW_SIDE;
    const bool item = view->mode == FDPS_FIELD_ITEM_TARGET;
    const bool spell = view->mode == FDPS_FIELD_SPELL_TARGET;
    const bool destination = spell && fdps_session_spell_needs_destination(session);
    if (confirm && spell && !destination && ui->field.spell_ids[ui->field.spell_slot] == 21 &&
        view->cursor_x == view->walking_cell.x * tile && view->cursor_y == view->walking_cell.y * tile) cancel = true;
    if (cancel) {
        if (spell && ui->field.spells[ui->field.spell_ids[ui->field.spell_slot]].range >= FDPS_ATTACK_AXIAL_RANGE)
            play_field_sfx(ui, "CHESS.WAV", "spell ray");
        fdps_session_cancel_targets(session);
        if ((spell || (item && view->selected == FIELD_UP)) &&
            (view->cursor_x != view->walking_cell.x * tile || view->cursor_y != view->walking_cell.y * tile)) {
            /* sub_27C20 @0x28108 和 sub_252B0 @0x256ca 都沿原镜头回到使用者。法术取消时显示普通游标。 */
            const fdps_opening_view origin = {&session->active, view->camera_x, view->camera_y,
                                              view->cursor_x, view->cursor_y, NULL};
            ui->field.target_focus = fdps_opening_focus_path(origin, view->walking_cell);
            view->mode = spell ? FDPS_FIELD_PHASE_CURSOR : FDPS_FIELD_PHASE;
            return true;
        }
        if (!item || view->cursor_x != view->walking_cell.x * tile || view->cursor_y != view->walking_cell.y * tile)
            place_field_camera(ui, view->walking_cell);
        if (spell) {
            if (!start_field_spell_list(ui, false)) start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
        } else if (!item) start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
        else if (view->selected == FIELD_LEFT) start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
        else if (!start_field_inventory(ui, view->walking, ui->field.item_slot)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
        }
        return true;
    }
    if (confirm) {
        const fdps_saved_cell center = {(uint8_t)(view->cursor_x / tile), (uint8_t)(view->cursor_y / tile)};
        if (item && view->selected == FIELD_UP && fdps_field_item_without_effect(ui->field.inventory[ui->field.item_slot].effect)) {
            const fdps_saved_unit *mover = route_mover(session);
            if (!fdps_session_use_field_item_without_effect(session, center)) return false;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field item retained id=%u center=(%u,%u)",
                         (unsigned)view->walking->items[ui->field.item_slot].id, center.x, center.y);
            return finish_player_field_item(ui, mover);
        }
        if (spell ? !fdps_session_select_field_spell(session, center) :
            item && view->selected == FIELD_UP ? !fdps_session_select_field_item(session, center) :
            !fdps_session_select_target(session, center.x, center.y))
            return false;
        /* sub_2B4F0 的模式 6 遇到合法空格立即返回，不再绘制普通目标确认帧。 */
        if (destination) return cast_selected_spell(ui);
        if (item) {
            if (view->selected == FIELD_LEFT) {
                bool full;
                const fdps_saved_unit *recipient = fdps_session_field_give_recipient(session, &full);
                if (!recipient) return false;
                place_field_camera(ui, view->walking_cell);
                view->cursor_x = view->walking_cell.x * tile;
                view->cursor_y = view->walking_cell.y * tile;
                if (full) return start_field_inventory(ui, recipient, 0);
                if (!fdps_session_commit_field_give(session, -1)) return false;
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field transfer given to (%u,%u)", recipient->cell.x, recipient->cell.y);
                start_field_menu(ui, fdps_save_unit_item_count(view->walking) ? FDPS_FIELD_ITEM_MENU : FDPS_FIELD_UNIT_MENU);
                return true;
            }
            if (!fdps_field_damage_item(ui->field.inventory[ui->field.item_slot].effect)) {
                if (start_field_cure(ui)) return true;
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
                return false;
            }
        }
        const Uint64 now = SDL_GetTicks();
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS field target confirmed clock=%" PRIu64 " palette=%u tick=%" PRIu64 " ready=%" PRIu64,
                     field_tick(&ui->field, now), ui->terrain_palette.phase, now, ui->field.next_frame);
        /* sub_2B4F0 @0x2b802 标记确认后仍执行 @0x2b9db 的战场绘制。 */
        ui->field.target_confirm = FIELD_TARGET_CONFIRM_DRAW;
        return true;
    }
    if (key == SDL_SCANCODE_Z || key == SDL_SCANCODE_KP_5) {
        if (destination) return false;
        (void)fdps_session_focus_target(session, false);
        const fdps_saved_cell target = fdps_session_cursor(session);
        if (!item || view->cursor_x != target.x * tile || view->cursor_y != target.y * tile) place_field_camera(ui, target);
        view->cursor_x = target.x * tile;
        view->cursor_y = target.y * tile;
        return true;
    }
    int x = view->cursor_x / tile, y = view->cursor_y / tile;
    switch (key) {
    case SDL_SCANCODE_LEFT: --x; break;
    case SDL_SCANCODE_RIGHT: ++x; break;
    case SDL_SCANCODE_UP: --y; break;
    case SDL_SCANCODE_DOWN: ++y; break;
    default: return false;
    }
    const fdps_resume_layer *layer = &session->active.layers[0];
    if (x < 0 || y < 0 || x >= (int)layer->width || y >= (int)layer->height) return false;
    const fdps_saved_cell target = {(uint8_t)x, (uint8_t)y};
    view->cursor_x = x * tile;
    view->cursor_y = y * tile;
    fdps_field_follow_cursor(layer, target, &view->camera_x, &view->camera_y);
    sync_field_camera(ui);
    play_field_sfx(ui, preview_wav, "cursor");
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field target cursor (%d,%d)", x, y);
    return true;
}

/* sub_25B20 @0x25b20 循环选择已有槽位，普通装备没有使用效果。 */
static bool begin_field_panel_close(setup *ui, bool confirm, bool play_sfx) {
    original_field *field = &ui->field;
    if (!prepare_field_inventory_background(ui)) {
        fdps_session_cancel_targets(&ui->session);
        return false;
    }
    field->menu_confirmed = confirm;
    field->menu_motion = FIELD_MENU_CLOSING;
    field->menu_step = FIELD_INVENTORY_CLOSE;
    field->next_motion = SDL_GetTicks() + 2 * FIELD_RETRACE_MS;
    if (play_sfx) play_field_sfx(ui, "OPWIN1.WAV", "inventory");
    return true;
}

static bool field_inventory_key(setup *ui, SDL_Scancode key, bool confirm, bool cancel) {
    original_field *field = &ui->field;
    if (field->menu_motion != FIELD_MENU_WAITING) return false;
    if (confirm || cancel) {
        const bool replacement = field->chest.actor || field->reward.phase == FIELD_REWARD_LOOT_SELECT;
        if (confirm && !replacement && field->frame.selected == FIELD_RIGHT) {
            bool equipped;
            if (!fdps_session_equip_field_item(&ui->session, field->item_slot, &equipped)) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
                return false;
            }
            if (equipped) {
                play_field_sfx(ui, "EQUIP.WAV", "equipment");
                if (!fdps_opening_scene_inventory(field->scene, field->frame.walking, field->inventory, field->item_slot)) {
                    ui->result = DESKTOP_ERROR;
                    ui->done = true;
                    return false;
                }
            }
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field equipment slot=%u id=%u equipped=%u", field->item_slot,
                         (unsigned)field->frame.walking->items[field->item_slot].id, (unsigned)equipped);
            return true;
        }
        const bool use_item = !replacement && field->frame.selected == FIELD_UP;
        if (confirm && !replacement && field->frame.selected == FIELD_LEFT && field->panel_actor == field->frame.walking &&
            !fdps_session_begin_field_give(&ui->session, field->item_slot)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            return false;
        }
        if (confirm && use_item && !field->inventory[field->item_slot].effect) return false;
        if (confirm && use_item && !fdps_session_begin_field_cure(&ui->session, field->item_slot)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            return false;
        }
        return begin_field_panel_close(ui, confirm, true);
    }
    if (key != SDL_SCANCODE_UP && key != SDL_SCANCODE_DOWN) return false;
    const unsigned slot = inventory_slot(field->panel_actor, field->item_slot, key);
    if (slot == FDPS_SAVED_ITEM_SLOTS) return SDL_SetError("Empty field inventory selection");
    if (!fdps_opening_scene_inventory(field->scene, field->panel_actor, field->inventory, slot)) return false;
    field->item_slot = slot;
    play_field_sfx(ui, preview_wav, "inventory cursor");
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field inventory selected slot=%u id=%u", slot,
                 (unsigned)field->panel_actor->items[slot].id);
    return true;
}

/* sub_28130 @0x28130 检查 MP，取消不提交落点或行动位。 */
static bool field_spell_key(setup *ui, SDL_Scancode key, bool confirm, bool cancel) {
    original_field *field = &ui->field;
    if (field->menu_motion != FIELD_MENU_WAITING) return false;
    if (confirm || cancel) {
        const unsigned id = field->spell_ids[field->spell_slot];
        if (confirm && !fdps_session_begin_field_spell(&ui->session, id, field->spells[id])) {
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field spell %u not selected: %s", id, SDL_GetError());
            return false;
        }
        return begin_field_panel_close(ui, confirm, false);
    }
    if (key == SDL_SCANCODE_UP && field->spell_slot) --field->spell_slot;
    else if (key == SDL_SCANCODE_DOWN && field->spell_slot + 1 < field->spell_count) ++field->spell_slot;
    else return false;
    field->spell_first = SDL_clamp(field->spell_first, (unsigned)SDL_max(0, (int)field->spell_slot - 7), field->spell_slot);
    if (!draw_field_spells(field)) return false;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field spell selected id=%u",
                 (unsigned)field->spell_ids[field->spell_slot]);
    return true;
}

static bool original_field_key(setup *ui, SDL_Scancode key) {
    original_field *field = &ui->field;
    fdps_field_view *view = &field->frame;
    fdps_session *session = &ui->session;
    const bool confirm = key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER || key == SDL_SCANCODE_SPACE;
    const bool cancel = key == SDL_SCANCODE_ESCAPE || key == SDL_SCANCODE_DELETE;
    const Uint64 now_ns = SDL_GetTicksNS();
    const Uint64 now = SDL_NS_TO_MS(now_ns);
    advance_game_clock(ui, now_ns);
    if (view->mode == FDPS_FIELD_OVERVIEW) {
        if (field->overview_phase != OVERVIEW_WAITING || key == SDL_SCANCODE_UNKNOWN) return false;
        field->overview_phase = OVERVIEW_CLOSING;
        field->overview_key = key;
        --field->overview_zoom;
        field->next_motion = now + FIELD_OVERVIEW_STEP_MS;
        return true;
    }
    if (field->inspection) {
        if (field->menu_motion != FIELD_MENU_WAITING || key == SDL_SCANCODE_UNKNOWN) return false;
        if (acknowledge_field_inspection(ui)) return true;
        ui->done = true;
        ui->result = DESKTOP_ERROR;
        return false;
    }
    if (view->mode == FDPS_FIELD_INFORMATION) {
        if (field->information_ready && key != SDL_SCANCODE_UNKNOWN) field->information_dismissed = true;
        return false;
    }
    if (field->confirmation) {
        field_confirmation *confirmation = field->confirmation;
        if (key == SDL_SCANCODE_UNKNOWN ||
            (confirmation->step != FIELD_CONFIRM_QUESTION && confirmation->step != FIELD_CONFIRM_WAIT)) return false;
        push_field_key(&confirmation->input, confirm ? SDL_SCANCODE_RETURN : cancel ? SDL_SCANCODE_ESCAPE : key);
        return false;
    }
    if (field->defeat) {
        if (key == SDL_SCANCODE_UNKNOWN) return false;
        if (field->defeat->step == FIELD_LOSS_DIALOGUE) {
            field->defeat->page_advance = true;
        } else if (field->defeat->step == FIELD_LOSS_WAIT) {
            ui->result = DESKTOP_DEFEAT;
            ui->done = true;
        }
        return false;
    }
    if (field->fall || field->cure || field->map_spell || field->rest) return false;
    if (field->reward.phase != FIELD_REWARD_QUEUED) {
        if (field->reward.phase == FIELD_REWARD_LOOT_SELECT) return field_inventory_key(ui, key, confirm, cancel);
        if (field->reward.phase == FIELD_REWARD_LOOT_WAIT && field->reward.loot_message == FIELD_LOOT_REPLACE) {
            if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT) {
                field->reward.loot_refused = key == SDL_SCANCODE_RIGHT;
                return true;
            }
            if (!confirm && !cancel) return false;
            if (cancel) field->reward.loot_refused = true;
        }
        if (key != SDL_SCANCODE_UNKNOWN && (field->reward.phase == FIELD_REWARD_LEVEL ||
                                            field->reward.phase == FIELD_REWARD_LOOT_WAIT)) {
            field->reward.acknowledged = true;
            if (field->reward.phase == FIELD_REWARD_LOOT_WAIT && field->reward.loot_message == FIELD_LOOT_REPLACE)
                field->next_motion = now;
        }
        return false;
    }
    if (field->round) {
        if (!field->round->failed || !cancel) return false;
        return_to_title(ui);
        return true;
    }
    if (field->landing_actor || field->walk_queued || view->mode == FDPS_FIELD_WALK) return false;
    if (view->mode == FDPS_FIELD_TARGET || view->mode == FDPS_FIELD_ITEM_TARGET || view->mode == FDPS_FIELD_SPELL_TARGET)
        return field_target_key(ui, key, confirm, cancel);
    if (view->mode == FDPS_FIELD_ITEM_LIST) return field_inventory_key(ui, key, confirm, cancel);
    if (view->mode == FDPS_FIELD_SPELL_LIST) return field_spell_key(ui, key, confirm, cancel);
    if (original_field_menu(field)) {
        if (field->menu_motion != FIELD_MENU_WAITING) return false;
        if (confirm || cancel) {
            field->menu_confirmed = confirm;
            if (original_command_menu(view->mode)) {
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field %s menu input choice=%u confirm=%u game_tick=%" PRIu64 " rng=0x%08" PRIx32
                             " read_ns=%" PRIu64 " palette=%u",
                             field_menu_name(view->mode),
                             view->selected, (unsigned)confirm, raster_tick(field, now_ns), session->field_random_state,
                             now_ns, ui->terrain_palette.phase);
                field->menu_motion = FIELD_MENU_ACCEPT;
                field->next_motion = now;
                return true;
            }
            field->menu_motion = FIELD_MENU_CLOSING;
            view->radius = 23;
            field->next_motion = SDL_GetTicks() + FIELD_MENU_STEP_MS;
            play_field_sfx(ui, "OPWIN.WAV", "command");
            return true;
        }
        const SDL_Scancode arrows[] = {SDL_SCANCODE_UP, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_DOWN};
        for (unsigned i = 0; i < SDL_arraysize(arrows); ++i) {
            if (key != arrows[i] || (view->disabled & (1u << i))) continue;
            view->selected = i;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field menu choice=%u palette=%u", i, ui->terrain_palette.phase);
            return true;
        }
        return false;
    }
    const fdps_saved_cell cursor = fdps_session_cursor(session);
    if (view->mode == FDPS_FIELD_SELECT_LANDING) {
        if (cancel) {
            fdps_session_cancel_route(session);
            const fdps_saved_cell origin = fdps_session_cursor(session);
            if (cursor.x != origin.x || cursor.y != origin.y) place_field_camera(ui, origin);
            view->mode = FDPS_FIELD_FREE;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field movement cancelled at (%u,%u)",
                         (unsigned)origin.x, (unsigned)origin.y);
            return true;
        }
        if (!confirm) return move_field_with_key(ui, key);
        if (!fdps_session_can_commit_wait(session)) return false;
        const fdps_saved_cell *path;
        size_t length = fdps_session_route_cells(session, &path);
        field->walk_event = FDPS_FIELD_EVENT_DONE;
        if (length == 1) {
            view->walking_cell = path[0];
            view->substep = 0;
            view->walking = fdps_session_route_actor(session);
            view->facing = view->walking->bytes_03_04[0];
            start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
        } else {
            /* sub_2B4F0 @0x2b4f0 在上一帧等完游戏时钟后才读取落点确认。 */
            queue_field_walk(field, path, length, SDL_GetTicks());
            return false;
        }
        return true;
    }
    if (view->mode != FDPS_FIELD_FREE) return false;
    if (key == SDL_SCANCODE_F1) {
        view->mode = FDPS_FIELD_OVERVIEW;
        field->overview_phase = OVERVIEW_OPENING;
        field->overview_zoom = 1;
        field->overview_key = SDL_SCANCODE_UNKNOWN;
        field->next_motion = now + FIELD_OVERVIEW_STEP_MS;
        return true;
    }
    if (confirm || key == SDL_SCANCODE_F2 || key == SDL_SCANCODE_HOME) {
        const fdps_saved_unit *actor = fdps_session_actor_at(session, cursor.x, cursor.y);
        if (!confirm || (actor && (actor->side != FDPS_PLAYER_SIDE || (actor->flags & FDPS_SAVED_UNIT_ACTED) ||
                                   actor->action_lock))) {
            if (!actor || !unit_has_inspection(actor)) return false;
            if (start_field_inspection(ui, actor)) return true;
            ui->done = true;
            ui->result = DESKTOP_ERROR;
            return false;
        }
        if (!actor) start_field_menu(ui, FDPS_FIELD_SYSTEM_MENU);
        else {
            if (!fdps_session_begin_field_route(session)) return false;
            field->check_round_after_unit = true;
            /* sub_15470 @0x15558 先建行动范围。首关准备和枚举开销合计约 0.36 ms。 */
            if (session->active.snapshot.header.stage == 0 && field->cursor_draw_ns)
                field->cursor_draw_ns += fdps_session_field_route_spread_ns(session) + SDL_US_TO_NS(360);
            view->mode = FDPS_FIELD_SELECT_LANDING;
            fdps_opening_scene_begin_range(field->scene);
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field movement ready at (%u,%u)",
                         (unsigned)cursor.x, (unsigned)cursor.y);
        }
        return true;
    }
    if (cancel || key == SDL_SCANCODE_Z || key == SDL_SCANCODE_KP_5) {
        const fdps_active_snapshot *snapshot = &session->active.snapshot;
        const unsigned count = snapshot->header.actor_count;
        for (unsigned step = 0; step < count; ++step) {
            const unsigned at = (field->next_actor + step) % count;
            const fdps_saved_unit *actor = &snapshot->actors[at];
            if (actor->side != FDPS_PLAYER_SIDE || (actor->flags & (FDPS_SAVED_UNIT_ACTED | 0x05u))) continue;
            if (!fdps_session_move_cursor(session, (int)actor->cell.x - cursor.x, (int)actor->cell.y - cursor.y))
                return false;
            if (cursor.x != actor->cell.x || cursor.y != actor->cell.y) place_field_camera(ui, actor->cell);
            field->next_actor = (at + 1) % count;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field next unit cursor (%u,%u)", actor->cell.x, actor->cell.y);
            return true;
        }
        return false;
    }
    return move_field_with_key(ui, key);
}

static bool scene_event(setup *ui, const SDL_Event *event) {
    if (!original_field_active(ui)) return false;
    const SDL_Scancode queued = ui->field.cursor_key;
    if ((event->type == SDL_EVENT_KEY_UP && event->key.scancode == ui->field.overview_key) ||
        event->type == SDL_EVENT_WINDOW_FOCUS_LOST) ui->field.overview_key = SDL_SCANCODE_UNKNOWN;
    if (field_shortcut(queued) &&
        ((event->type == SDL_EVENT_KEY_UP && event->key.scancode == queued) ||
         event->type == SDL_EVENT_WINDOW_FOCUS_LOST)) ui->field.cursor_key = SDL_SCANCODE_UNKNOWN;
    if (!fd_input_key_pressed(event)) return false;
    const SDL_Scancode key = event->key.scancode;
    if (original_command_menu(ui->field.frame.mode) &&
        (ui->field.menu_motion == FIELD_MENU_OPENING || ui->field.menu_motion == FIELD_MENU_WAITING)) {
        push_field_key(&ui->field.menu_input, key);
        return false;
    }
    if (!original_field_cursor_loop(&ui->field)) return original_field_key(ui, key);
    /* sub_2B4F0 @0x2b4f0 和 sub_2BAE0 @0x2bae0 在上一帧返回后才读取最新按键。 */
    if (!ui->field.target_focus.view.scene && ui->field.target_confirm == FIELD_TARGET_SELECT &&
        key != SDL_SCANCODE_UNKNOWN) {
        ui->field.cursor_key = key;
        ui->field.cursor_key_sampled = false;
    }
    return false;
}

enum { CHAPTER_FADE_IN_MS = 17 * 80, CHAPTER_HOLD_MS = 1000, CHAPTER_MS = CHAPTER_FADE_IN_MS + CHAPTER_HOLD_MS + 16 * 80 };

static void free_cast_clips(original_cast *cast) {
    for (unsigned i = 0; i < CAST_CLIPS; ++i) {
        SDL_free(cast->bytes[i]);
        cast->bytes[i] = NULL;
    }
}

static void close_cast(original_opening *opening) {
    if (!opening->cast) return;
    free_cast_clips(opening->cast);
    SDL_free(opening->cast);
    opening->cast = NULL;
}

static void close_opening(original_opening *opening) {
    if (!opening) return;
    close_cast(opening);
    fd_vga_core_close(&opening->view);
    fdps_opening_scene_close(opening->scene);
    fdps_opening_close(opening->script);
    SDL_free(opening->clip);
    SDL_free(opening);
}

static bool start_script(setup *ui, fdps_opening *script, opening_flow flow) {
    if (!script) return false;
    original_opening *opening = SDL_calloc(1, sizeof(*opening));
    if (!opening) {
        fdps_opening_close(script);
        return SDL_OutOfMemory();
    }
    opening->script = script;
    opening->flow = flow;
    /* sub_31210 @0x31210 在进下一关序章前暂时关闭地形栏，sub_1E3F0 对回合事件做同样处理。 */
    opening->terrain_hud = !ui->village && flow != FIELD_EVENT;
    if (!init_game_view(ui, &opening->view)) {
        close_opening(opening);
        return false;
    }
    if (flow == CHAPTER_VICTORY || flow == FINAL_VICTORY || flow == BAD_ENDING || flow == FIELD_EVENT ||
        flow == FIELD_VICTORY_DIALOGUE || flow == FIELD_FALL_EVENT || flow == FIELD_VICTORY_STORY ||
        flow == FIELD_ITEM_DIALOGUE || flow == FIELD_CHEST_DIALOGUE) {
        /* sub_21650 @0x21650 沿用战场绘图时钟和地形栏位置。 */
        opening->scene = ui->field.scene;
        ui->field.scene = NULL;
    } else if (ui->village) {
        /* sub_31210 @0x31210 离开村落时释放村落资源，战场绘图的计数和地形栏位置继续沿用。 */
        opening->scene = ui->village->scene;
        ui->village->scene = NULL;
        fdps_opening_scene_unload_village(opening->scene);
    } else opening->scene = fdps_opening_scene_create(&ui->disc);
    if (!opening->scene) {
        close_opening(opening);
        return false;
    }
    fd_vga_core_set_palette(&opening->view, fdps_opening_current(opening->script).scene->palette);
    ui->opening = opening;
    ui->page = DESKTOP_OPENING;
    return true;
}

static bool start_opening(setup *ui) {
    return start_script(ui, fdps_opening_begin(&ui->disc, !ui->settings->new_game_battle_effect,
                                                ui->settings->new_game_info_board), OPEN_BATTLE);
}

static bool start_field_victory(setup *ui) {
    const unsigned stage = ui->session.active.snapshot.header.stage;
    bool alternate;
    fdps_active_snapshot snapshot;
    if (!fdps_session_prepare_victory(&ui->session, &snapshot, &alternate)) return false;
    const original_field *field = &ui->field;
    fdps_opening *script = fdps_opening_begin_victory(&ui->disc, &snapshot, field->frame.camera_x,
                                                     field->frame.camera_y, alternate);
    if (!script) return false;
    const fdps_victory_script *route = fdps_opening_victory_info(script);
    const opening_flow flow = route->next_stage >= 0 ? CHAPTER_VICTORY : stage == 29 ? FINAL_VICTORY : BAD_ENDING;
    if (!start_script(ui, script, flow)) return false;
    SDL_memcpy(ui->opening->view.framebuffer, field->view.framebuffer, sizeof(field->view.framebuffer));
    SDL_memcpy(ui->opening->view.dac, field->view.dac, sizeof(field->view.dac));
    if (ui->opening->flow == FINAL_VICTORY) {
        /* WIN29：sub_29220、sub_3BA80 和 sub_21650 从战场帧等待结束到 @0x22410 约需 5.31 ms。 */
        ui->opening->next_tick_ns = field->reward.draw_ns + SDL_US_TO_NS(5310);
    }
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field victory ICONANI.VFS/%s roster=%u spell=%u experience=%u palette=%u actors_crc=%08" PRIx32,
                 route->script, (unsigned)snapshot.header.roster_count,
                 snapshot.roster[0].learned_spells[0] & 1u,
                 (unsigned)snapshot.roster[0].experience, ui->terrain_palette.phase,
                 SDL_crc32(0, ui->session.active.snapshot.actors,
                           snapshot.header.actor_count * sizeof(snapshot.actors[0])));
    return true;
}

static bool open_cue_clip(setup *ui, bool chapter, unsigned value) {
    original_opening *opening = ui->opening;
    SDL_free(opening->clip);
    opening->clip = NULL;
    opening->frame_index = opening->frame_tick = 0;
    install_archive archive = {0};
    const char *name = chapter ? "MISC.VFS" : "ICONANI.VFS";
    char entry[14];
    if (chapter) SDL_strlcpy(entry, "CHAPTER.SAF", sizeof(entry));
    else SDL_snprintf(entry, sizeof(entry), "ICON%04u.SAF", value);
    bool ok = open_install_archive(&archive, &ui->disc, name) &&
              read_scene_saf(&archive, name, entry, &opening->saf, &opening->clip);
    if (ok && chapter) {
        const fdps_vfs_entry *palette = fdps_vfs_find(&archive.entries, "CHAPTER.PAL");
        uint8_t *rgb = read_archive_entry(archive.file, palette);
        ok = rgb && palette->size >= sizeof(opening->chapter_palette);
        if (ok) SDL_memcpy(opening->chapter_palette, rgb, sizeof(opening->chapter_palette));
        else SDL_SetError("Cannot load CHAPTER.PAL");
        SDL_free(rgb);
    }
    (void)close_install_archive(&archive);
    return ok;
}

static bool advance_opening_clip(setup *ui, bool *playing) {
    original_opening *opening = ui->opening;
    *playing = false;
    /* sub_222C0 @0x222c0 重绘每个有效时钟周期，音源来自当前 SAF 帧。 */
    while (opening->frame_index < opening->saf.info.entries[FDPS_SAF_FRAMES]) {
        if (fdps_saf_read_frame(&opening->saf, opening->frame_index, &opening->frame) != 0)
            return SDL_SetError("Cannot read opening SAF frame");
        int ticks = opening->frame.duration_ticks;
        if (ticks > 0 && opening->frame_tick < (unsigned)ticks) {
            const fdps_opening_view view = fdps_opening_current(opening->script);
            /* sub_222C0 @0x223da 等上一帧的游戏时钟，再立即画下一帧。 */
            const Uint64 next_draw = opening->copy_ns ? opening->next_tick_ns : 0;
            world_raster raster = {&ui->field, world_raster_start(next_draw)};
            const unsigned clock = (unsigned)raster_tick(&ui->field, raster.started);
            uint64_t ready_us;
            if (!fdps_opening_scene_draw_saf_timed(opening->scene, view, NULL, clock, &opening->saf, &opening->frame,
                                                   sample_scheduled_raster, &raster, opening->view.framebuffer, &ready_us))
                return false;
            const Uint64 ready = raster.started + SDL_US_TO_NS(ready_us);
            wait_field_until(ready);
            if (ui->cd.audio && view.scene->snapshot.header.wave_effects) {
                const int played = fdps_saf_play_frame_sfx(ui->cd.audio, &opening->saf, opening->frame_index, 1.0f, NULL);
                if (played < 0) return SDL_SetError("Cannot play opening SAF sample at frame %u", opening->frame_index);
                if (played == 0 && !opening->frame_tick)
                    SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS ICONANI.VFS/ICON%04u.SAF sample %d frame %u",
                                 opening->step.value, opening->frame.sample_index, opening->frame_index);
            }
            /* sub_222C0 @0x2238e 在合成后等待回扫，@0x223d2 完成复制后才取游戏时钟。 */
            opening->copy_ns = finish_world_copy(begin_field_retrace_at(&ui->field, ready));
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS opening SAF copy icon=%u frame=%u repeat=%u start_ns=%" PRIu64
                         " composed_ns=%" PRIu64 " copy_ns=%" PRIu64,
                         opening->step.value, opening->frame_index, opening->frame_tick,
                         raster.started, ready, opening->copy_ns);
            opening->output = OPENING_OUTPUT_SCRIPT;
            ++opening->frame_tick;
            *playing = true;
            return true;
        }
        ++opening->frame_index;
        opening->frame_tick = 0;
    }
    return true;
}

static void close_church_film(church_film *film) {
    if (!film) return;
    (void)fdps_saf_audio_close(&film->audio);
    for (unsigned i = 0; i < SDL_arraysize(film->bytes); ++i) SDL_free(film->bytes[i]);
    SDL_free(film);
}

static void close_tavern_wheel(original_village *village) {
    if (!village->wheel) return;
    SDL_free(village->wheel->bytes);
    SDL_free(village->wheel);
    village->wheel = NULL;
}

static void close_village(original_village *village) {
    if (!village) return;
    fd_vga_core_close(&village->view);
    fdps_opening_scene_close(village->scene);
    close_church_film(village->promotion);
    close_tavern_wheel(village);
    SDL_free(village->slot_background);
    SDL_free(village);
}

/* sub_2FB80 @0x2fb80 将 16×16 个交错块组各交换一次，每组复制后等待 1 ms。 */
static void start_slot_transition(setup *ui, original_village *village, slot_transition effect) {
    advance_game_clock(ui, SDL_GetTicksNS());
    for (unsigned i = 0; i < SDL_arraysize(village->slot_tiles); ++i) village->slot_tiles[i] = (uint8_t)i;
    for (unsigned i = 0; i < SDL_arraysize(village->slot_tiles); ++i) {
        const unsigned row = fdps_field_random(&ui->session.field_random_state) % 16u;
        const unsigned other = row * 16u + fdps_field_random(&ui->session.field_random_state) % 16u;
        const uint8_t saved = village->slot_tiles[i];
        village->slot_tiles[i] = village->slot_tiles[other];
        village->slot_tiles[other] = saved;
    }
    village->slot_effect = effect;
    village->slot_drawn = 0;
    village->slot_started = SDL_GetTicks();
    village->next_frame = village->slot_started;
}

static bool advance_village_service(setup *ui, unsigned port);

static bool open_manual_slots(setup *ui, original_village *village, bool loading) {
    if (!fdps_save_read_slots(fdps_save_path(&ui->paths), !loading, village->saves)) {
        if (!village->service) return false;
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Cannot open tavern slots: %s", SDL_GetError());
        return advance_village_service(ui, FD2_FLOW_CANCEL);
    }
    if (!village->slot_background) village->slot_background = SDL_malloc(VGA_W * VGA_H);
    if (!village->slot_background) return SDL_OutOfMemory();
    if (!fdps_opening_scene_draw_slots(village->scene, loading, village->saves, village->slot_background)) {
        SDL_free(village->slot_background);
        village->slot_background = NULL;
        return false;
    }
    village->phase = loading ? VILLAGE_MANUAL_LOAD : VILLAGE_MANUAL_SAVE;
    village->save_selection = 0;
    start_slot_transition(ui, village, SLOT_REVEAL);
    return true;
}

static bool start_village_quit(setup *ui) {
    original_village *v = ui->village;
    const unsigned stage = v->party.header.stage;
    ui->disc_prompt = SDL_calloc(1, sizeof(*ui->disc_prompt));
    if (!ui->disc_prompt) return SDL_OutOfMemory();
    ui->disc_prompt->quitting = true;
    if (v->party.header.cd_music && ui->original_program_known && stage < FDPS_CAMPAIGN_STAGE_COUNT)
        ui->disc_prompt->quit_track = ui->original_program.battle_tracks[stage][FDPS_PHASE_PLAYER];
    ui->session.target_disc = fdps_stage_disc(stage);
    stop_desktop_music(ui);
    if (disc_ready_to_switch(ui) && finish_village_quit(ui)) return true;
    if (!ui->field.scene) {
        ui->field.scene = v->scene;
        v->scene = NULL;
        fdps_opening_scene_unload_village(ui->field.scene);
    }
    if (!ui->field.view.texture && !init_game_view(ui, &ui->field.view)) return false;
    fd_vga_core_set_palette(&ui->field.view, v->view.palette);
    fd_vga_core_clear(&ui->field.view, 0);
    close_village(v);
    ui->village = NULL;
    ui->page = DESKTOP_DISC_PROMPT;
    open_disc_notice(ui, SDL_GetTicksNS() + SDL_US_TO_NS(DISC_CHECK_US));
    return true;
}

static bool start_village_chapter(setup *ui) {
    original_village *village = ui->village;
    const unsigned stage = village->party.header.stage;
    if (!start_script(ui, fdps_opening_begin_chapter(&ui->disc, &village->party, stage), OPEN_BATTLE)) return false;
    stop_desktop_music(ui);
    close_village(village);
    ui->village = NULL;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS chapter entry ICONANI.VFS/ICON%02u.DAT", stage);
    return true;
}

/* sub_31210 @0x31210：常规关进村，部分章节在胜利后显示存档、从手工槽恢复时直接开始。 */
static bool advance_interlude(setup *ui, original_village *village, bool from_manual_slot) {
    const unsigned stage = village->party.header.stage;
    switch (fdps_session_chapter_entry(stage, from_manual_slot)) {
    case FDPS_CHAPTER_SAVE:
        stop_desktop_music(ui);
        return open_manual_slots(ui, village, false);
    case FDPS_CHAPTER_SCRIPT:
        return start_village_chapter(ui);
    case FDPS_CHAPTER_VILLAGE:
        if (!fdps_opening_scene_load_village(village->scene)) return false;
        village->phase = VILLAGE_ZOOM_IN;
        village->next_frame = 0;
        if (village->party.header.cd_music) play_scene_track(ui, 3);
        else stop_desktop_music(ui);
        return true;
    default:
        return SDL_SetError("Stage %u: original chapter entry is unavailable", stage);
    }
}

/* sub_2A2B0 @0x2a8a4 清空显存，恢复 FDE.PAL，再以 LOAD.CEL 打开手工槽。 */
static bool open_title_slots(setup *ui) {
    original_village *village = SDL_calloc(1, sizeof(*village));
    if (!village) return SDL_OutOfMemory();
    install_archive misc = {0};
    uint8_t *palette = read_misc_palette(&misc, &ui->disc, "FDE.PAL");
    close_install_archive(&misc);
    if (!palette) { close_village(village); return false; }
    SDL_memcpy(village->palette, palette, sizeof(village->palette));
    SDL_free(palette);
    village->scene = fdps_opening_scene_create(&ui->disc);
    if (!village->scene || !fdps_opening_scene_set_palette(village->scene, village->palette) ||
        !init_game_view(ui, &village->view) || !open_manual_slots(ui, village, true)) {
        close_village(village);
        return false;
    }
    village->party.header.wave_effects = 1;
    village->frame.travel = 6;
    ui->village = village;
    ui->page = DESKTOP_VILLAGE;
    return true;
}

/* sub_39E70 @0x39e70 在分派下一关前处理倒地名册。 */
static bool enter_original_village(setup *ui, unsigned stage) {
    original_opening *opening = ui->opening;
    const fdps_resume_state *state = fdps_opening_current(opening->script).scene;
    if (!state->snapshot.header.roster_count) return SDL_SetError("Village requires a party");
    original_village *village = SDL_calloc(1, sizeof(*village));
    if (!village) return SDL_OutOfMemory();
    village->scene = opening->scene;
    village->party = state->snapshot;
    village->party.header.stage = (uint8_t)stage;
    village->phase = VILLAGE_ZOOM_IN;
    if (!fdps_session_village_revive(&village->party, village->revival_costs)) {
        SDL_free(village);
        return false;
    }
    for (unsigned i = 0; i < village->party.header.roster_count; ++i) {
        if (!village->revival_costs[i]) continue;
        village->phase = VILLAGE_REVIVAL;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS revival member=%u hp=%u price=%u funds=%u", i,
                     fdps_save_unit_hp(&village->party.roster[i]), village->revival_costs[i],
                     (unsigned)fdps_session_village_funds(&village->party));
    }
    if (village->phase != VILLAGE_REVIVAL && !advance_interlude(ui, village, false)) {
        SDL_free(village);
        return false;
    }
    village->view = opening->view;
    village->frame.travel = 6;
    SDL_memcpy(village->palette, state->palette, sizeof(village->palette));
    opening->view = (fd_vga_core){0};
    opening->scene = NULL;
    close_opening(opening);
    ui->opening = NULL;
    ui->village = village;
    ui->page = DESKTOP_VILLAGE;
    return true;
}

static unsigned village_shop_group(const original_village *village) {
    return village->frame.option == 1 ? FDPS_VILLAGE_TAVERN :
           village->frame.option == 2 ? FDPS_VILLAGE_CHURCH : village->frame.option == 4 ? FDPS_SHOP_WEAPON :
           village->frame.option == 5 ? FDPS_SHOP_HIDDEN : FDPS_SHOP_ITEM;
}

static bool village_selling(const original_village *village) {
    return fdps_opening_scene_shop_command(village_shop_group(village), village->shop_option) == 21;
}

static bool shop_equipment_offer(const original_village *village) {
    const unsigned type = village->stock.items[village->offer].type;
    return type > 0 && type <= 39;
}

static unsigned shop_trade_member(const original_village *village) {
    return village->shop_option == 1 && shop_equipment_offer(village) ?
           village->equipment_recipient : village->recipient;
}

static bool draw_village_shop(original_village *village, bool zooming, bool ready) {
    const fdps_village_frame *frame = &village->frame;
    const fdps_active_snapshot *party = &village->party;
    const village_shop_phase trade = village->trade;
    uint8_t *pixels = village->view.framebuffer;
    const unsigned group = village_shop_group(village);
    const int option = ready && trade == SHOP_COMMAND ? (int)village->shop_option : -1;
    const bool status = trade == SHOP_PICK_ITEM || trade == SHOP_INSPECT_STATUS || trade == SHOP_EQUIP_ITEM;
    const bool funds = ready && ((trade == SHOP_COMMAND && !village->service) ||
                       trade == SHOP_BUY_LIST || trade == SHOP_BUY_PARTY || trade == SHOP_EQUIPMENT_PARTY ||
                       trade == SHOP_TRADE_IN || trade == SHOP_QUOTE || trade == SHOP_PAID ||
                       (trade == SHOP_NOTICE && group <= FDPS_SHOP_HIDDEN && village->shop_option == 1));
    if (village->phase == VILLAGE_INSPECT_PAGE) {
        fdps_opening_scene_inspect_transition(village->scene, village->inspect_previous, village->inventory_step,
                                             village->spell_first != 0, pixels);
        return true;
    }
    if (village->wheel) {
        SDL_memcpy(pixels, village->wheel->pixels, VGA_W * VGA_H);
        if (trade != SHOP_WHEEL && !fdps_opening_scene_shop_panel(village->scene, village->panel, pixels)) return false;
    } else if (!fdps_opening_scene_draw_shop(village->scene, fdps_session_village_funds(party), option, frame->zoom,
                                      zooming || status ? -1 : (int)village->panel,
                                      group, funds, village->returning, pixels)) return false;
    if (status) {
        fdps_opening_scene_inventory_background(village->scene, pixels);
        const bool items = trade != SHOP_INSPECT_STATUS || !SDL_strcmp(village->service_node->op, "inspect_items");
        return fdps_opening_scene_draw_inventory(village->scene, party->roster[village->sender].icon_id,
                                                 frame->clock, village->inventory_step, ready, items ? &village->portrait : NULL, pixels);
    }
    if (!ready) return true;
    switch (trade) {
    case SHOP_TALK:
        return fdps_opening_scene_draw_shop_page(village->scene, frame->clock, pixels);
    case SHOP_QUESTION:
    case SHOP_REPLY:
        return fdps_opening_scene_shop_message(village->scene, village->notice, NULL, 131,
                                               trade == SHOP_QUESTION ? village->refused : FDPS_SHOP_TEXT_ONLY,
                                               frame->clock, pixels);
    case SHOP_CHURCH_RANKS:
        return fdps_opening_scene_church_ranks(village->scene, party, village->rank_members, village->ranks,
                                               village->rank_count, village->rank_selected, frame->clock, pixels);
    case SHOP_CHURCH_QUOTE: {
        const unsigned rank = village->rank_selected;
        const fdps_text_values values = {.common = {{party->roster[village->rank_members[rank]].icon_id + 1u, true},
                                                   {village->ranks[rank].class_id + 161u, true}}};
        return fdps_opening_scene_shop_message(village->scene, 533, &values, 131, village->refused, frame->clock, pixels);
    }
    case SHOP_CHURCH_GROWTH:
        return fdps_opening_scene_church_growth(village->scene, &village->before_rank,
                                                &village->ranks[village->rank_selected], village->rank_page, frame->clock, pixels);
    case SHOP_BUY_LIST:
        return fdps_opening_scene_shop_stock(village->scene, &village->stock, village->first_offer, village->offer,
                                             frame->clock, pixels);
    case SHOP_BUY_PARTY:
    case SHOP_PICK_MEMBER:
    case SHOP_SERVICE_MEMBER:
    case SHOP_TRANSFER_TO:
        return fdps_opening_scene_shop_members(village->scene, party, village->first_recipient, village->recipient,
                                               frame->clock, pixels);
    case SHOP_EQUIPMENT_PARTY:
        return fdps_opening_scene_shop_equipment(village->scene, party, village->equipment,
                                                 village->first_equipment_recipient, village->equipment_recipient,
                                                 frame->clock, pixels);
    case SHOP_MEMBER_MESSAGE: {
        const fdps_text_values values = {
            .common = {{party->roster[village->sender].character_id + 1u, true}, {village->quoted_item + 201u, true}}
        };
        return fdps_opening_scene_shop_message(village->scene, village->notice, &values, 131, FDPS_SHOP_WAIT,
                                               frame->clock, pixels);
    }
    case SHOP_TRADE_IN:
    case SHOP_QUOTE:
    case SHOP_NOTICE:
    case SHOP_PAID: {
        const unsigned member = shop_trade_member(village);
        const fdps_text_values values = {
            .common = {{village_selling(village) && village->notice == 508 ?
                        village->quoted_item + 201u : party->roster[member].character_id + 1u,
                        true}, {village->old_item + 201u, true}},
            .decimal_glyphs = &decimal_glyphs, .number = SDL_abs(village->price)
        };
        /* sub_17990 @0x17990 退出时保留最后画出的按钮。随后文字等键或结账延时只更新自己的区域。 */
        if (trade == SHOP_TRADE_IN || trade == SHOP_QUOTE) {
            village->choice_clock = frame->clock;
            village->drawn_refusal = village->refused;
        }
        unsigned y = 131;
        if (village->old_item != FDPS_ITEM_COUNT) {
            const int choice = trade == SHOP_TRADE_IN || trade == SHOP_NOTICE ? village->drawn_refusal : FDPS_SHOP_TEXT_ONLY;
            if (!fdps_opening_scene_shop_message(village->scene, village->exchange_fragment, &values, y,
                                                 choice, village->choice_clock, pixels))
                return false;
            if (trade == SHOP_TRADE_IN) return true;
            y += 38;
        }
        return fdps_opening_scene_shop_message(village->scene, village->notice, &values,
                                               y, trade == SHOP_NOTICE ? FDPS_SHOP_WAIT : village->drawn_refusal,
                                               trade == SHOP_NOTICE ? frame->clock : village->choice_clock, pixels);
    }
    default: return true;
    }
}

static void finish_village_trade(original_village *village, bool stock) {
    village->old_item = FDPS_ITEM_COUNT;
    village->trade_in = false;
    village->trade = stock ? SHOP_BUY_LIST : SHOP_PICK_MEMBER;
}

static void village_inventory_ready(original_village *village) {
    if (village->trade == SHOP_INSPECT_STATUS) {
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop inspect inventory member=%u", village->sender);
        return;
    }
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop %s inventory member=%u slot=%u",
                 village->trade == SHOP_EQUIP_ITEM ? "equip" : village_selling(village) ? "sale" : "transfer",
                 village->sender, village->item_slot);
}

static bool start_church_film(setup *ui);
static bool collect_church_ranks(setup *ui);

/* sub_34C10 @0x34c10 在驻足 SAF 两侧各播放 25 个时钟周期。 */
static bool advance_church_film(setup *ui, Uint64 now) {
    original_village *village = ui->village;
    church_film *film = village->promotion;
    const unsigned mode = film->part;
    const unsigned actor = mode <= CHURCH_GLOW_BEFORE ? CHURCH_STAND_BEFORE : CHURCH_STAND_AFTER;
    const bool glow = mode == CHURCH_GLOW_BEFORE || mode == CHURCH_GLOW_AFTER;
    const unsigned glow_frame = film->cursor[CHURCH_GLOW_CLIP].frame;
    bool effect_done = false;
    uint8_t *pixels = village->view.framebuffer;
    fd_vga_core_clear(&village->view, 0);
    for (unsigned i = 0; i < (glow ? 2u : 1u); ++i) {
        const unsigned id = i ? CHURCH_GLOW_CLIP : actor;
        const fdps_saf *clip = &film->clips[id];
        duel_cursor *cursor = &film->cursor[id];
        fdps_saf_frame frame;
        if (fdps_saf_read_frame(clip, cursor->frame, &frame) != 0 ||
            fdps_saf_blit_frame(clip, &frame, pixels, VGA_W, VGA_H, VGA_STRIDE, VGA_W * VGA_H,
                                0, 0, &film->palette) != FDPS_SAF_BLIT_OK)
            return SDL_SetError("Cannot draw original church SAF");
        if (i && ui->cd.audio && village->party.header.wave_effects) {
            const int played = fdps_saf_audio_tick(&film->audio, ui->cd.audio, clip, cursor->frame, 1.0f);
            if (played < 0) return false;
            if (played == 0)
                SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS church source MISC.VFS/%s frame=%u sample=%d",
                             fdps_session_church_glow(village->ranks[village->rank_selected].class_id),
                             cursor->frame, frame.sample_index);
        }
        if (advance_duel_cursor(clip, cursor, &frame, 0) && i) effect_done = true;
    }
    fd_vga_core_set_palette(&village->view, film->dac);
    ++film->tick;
    if ((mode == CHURCH_IDLE_BEFORE && film->tick == 25) ||
        (mode == CHURCH_GLOW_BEFORE && glow_frame == 30) ||
        (mode == CHURCH_GLOW_AFTER && effect_done)) {
        ++film->part;
        film->tick = 0;
    } else if (mode == CHURCH_IDLE_AFTER && film->tick == 25) {
        const unsigned rank = village->rank_selected;
        const unsigned member = village->rank_members[rank];
        fdps_saved_unit *unit = &village->party.roster[member];
        const fdps_saved_unit *result = &village->ranks[rank];
        SDL_memcpy(unit->items, result->items, sizeof(unit->items));
        close_church_film(film);
        village->promotion = NULL;
        if (!advance_village_service(ui, FD2_FLOW_NEXT)) return false;
    }
    wait_field_copy(&ui->field);
    village->next_frame = next_field_tick_ms(&ui->field, now);
    return true;
}


/* sub_36460 @0x3652a 从 MISC.VFS 取转盘，sub_14550 @0x14550 从第零帧开始。 */
static bool open_tavern_wheel(setup *ui, int weight) {
    original_village *v = ui->village;
    tavern_wheel *wheel = SDL_calloc(1, sizeof(*wheel));
    if (!wheel) return SDL_OutOfMemory();
    bool ok = read_install_saf(&ui->disc, "MISC.VFS", "BONUS-1.SAF", &wheel->clip, &wheel->bytes) &&
              wheel->clip.info.entries[FDPS_SAF_FRAMES] == SDL_arraysize(bonus_message_offsets) &&
              fdps_saf_palette_init(&wheel->palette, v->palette, sizeof(v->palette)) == 0;
    v->wheel = wheel;
    if (!ok) {
        close_tavern_wheel(v);
        return SDL_SetError("Invalid original tavern wheel");
    }
    wheel->weight = weight;
    return true;
}

/* sub_36460 @0x36686、@0x36828 每组只掷一次，每一格按该组的游戏刻数停留。 */
static bool advance_tavern_wheel(setup *ui, Uint64 now) {
    original_village *v = ui->village;
    tavern_wheel *wheel = v->wheel;
    const fd2_static_flow_node *node = v->service_node;
    fdps_saf_frame frame;
    if (!SDL_strcmp(node->op, "wheel_fade")) {
        if (wheel->weight < 0) return advance_village_service(ui, FD2_FLOW_NEXT);
        if (!fdps_opening_scene_draw_shop(v->scene, 0, -1, 8, -1, FDPS_VILLAGE_TAVERN, false, false, wheel->pixels) ||
            fdps_saf_read_frame(&wheel->clip, 0, &frame) != 0 ||
            fdps_saf_blit_frame_mixed(&wheel->clip, &frame, wheel->pixels, VGA_W, VGA_H, VGA_W,
                                      sizeof(wheel->pixels), 0, 0, &wheel->palette, 16 - wheel->weight) != FDPS_SAF_BLIT_OK)
            return SDL_SetError("Cannot draw original tavern wheel fade");
        wheel->weight -= node->args[1];
    } else if (wheel->ticks_left) {
        --wheel->ticks_left;
    } else {
        if (!SDL_strcmp(node->op, "wheel_steps")) {
            if (!wheel->repeats) {
                if (wheel->hold == node->args[1]) return advance_village_service(ui, FD2_FLOW_NEXT);
                wheel->hold += node->args[0] < node->args[1] ? 1 : -1;
                wheel->repeats = 1 + fdps_field_random(&ui->session.field_random_state) % (unsigned)node->args[2];
            }
            --wheel->repeats;
            wheel->ticks_left = (unsigned)wheel->hold - 1;
        }
        if (fdps_saf_read_frame(&wheel->clip, wheel->cursor.frame, &frame) != 0) return false;
        advance_duel_cursor(&wheel->clip, &wheel->cursor, &frame, 0);
        if (fdps_saf_read_frame(&wheel->clip, wheel->cursor.frame, &frame) != 0 ||
            fdps_saf_blit_frame(&wheel->clip, &frame, wheel->pixels, VGA_W, VGA_H, VGA_W, sizeof(wheel->pixels),
                                0, 0, &wheel->palette) != FDPS_SAF_BLIT_OK ||
            !play_scene_saf_sample(ui, v->party.header.wave_effects != 0, &wheel->clip, wheel->cursor.frame, "BONUS-1.SAF"))
            return SDL_SetError("Cannot play original tavern wheel");
    }
    SDL_memcpy(v->view.framebuffer, wheel->pixels, sizeof(wheel->pixels));
    v->next_frame = next_field_tick_ms(&ui->field, now);
    return true;
}

/* sub_203D0 @0x203d0 每页等待按键或倒数到期，两者共用同一处翻页。 */
static bool advance_shop_talk(setup *ui) {
    original_village *v = ui->village;
    const fdps_opening_page_result page = fdps_opening_scene_next_shop_page(v->scene);
    if (page == FDPS_OPENING_PAGE_ERROR) return false;
    if (page == FDPS_OPENING_PAGE_DONE) return advance_village_service(ui, FD2_FLOW_ACK);
    v->trade = SHOP_TALK;
    v->message_until = next_field_tick_ms(&ui->field, SDL_GetTicks()) +
                       (Uint64)(v->service_node->args[0] - 1) * GAME_TICK_MS;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS village talk page");
    return true;
}

/* sub_35860 @0x35860 至 sub_36210 @0x36210 的服务共用面板，按原分支交还选择。 */
static bool prepare_shop_item(setup *ui, int selected);

static bool run_village_service(setup *ui, int pc) {
    original_village *v = ui->village;
    const fd2_static_flow_node *node = fd2_static_flow_at(v->service, pc);
    if (!node) return SDL_SetError("Missing original village service step");
    v->service_node = node;
    v->trade = SHOP_COMMAND;
    v->phase = VILLAGE_READY;
    if (!SDL_strcmp(node->op, "panel")) {
        v->panel = node->args[0] ? 0 : 8;
        v->phase = node->args[0] ? VILLAGE_PANEL_OPEN : VILLAGE_PANEL_CLOSE;
    } else if (!SDL_strcmp(node->op, "rank_candidates")) {
        if (!collect_church_ranks(ui)) return false;
        return advance_village_service(ui, v->rank_count ? FD2_FLOW_YES : FD2_FLOW_NO);
    } else if (!SDL_strcmp(node->op, "choose_rank")) {
        v->trade = SHOP_CHURCH_RANKS;
    } else if (!SDL_strcmp(node->op, "rank_quote")) {
        v->refused = false;
        v->trade = SHOP_CHURCH_QUOTE;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS church promotion quote member=%u", v->rank_members[v->rank_selected]);
    } else if (!SDL_strcmp(node->op, "rank_film")) {
        return start_church_film(ui);
    } else if (!SDL_strcmp(node->op, "rank_page")) {
        fdps_saved_unit *unit = &v->party.roster[v->rank_members[v->rank_selected]];
        const fdps_saved_unit *result = &v->ranks[v->rank_selected];
        v->rank_page = (unsigned)node->args[0];
        /* sub_345A0 @0x349dc、0x34aec 在显示各段增量前写入战斗基础值和 HP、MP。 */
        if (v->rank_page == 1) fdps_save_set_unit_base_stats(unit, fdps_save_unit_base_stats(result));
        if (v->rank_page == 2) {
            fdps_save_set_unit_hp(unit, fdps_save_unit_hp(result));
            fdps_save_set_unit_max_hp(unit, fdps_save_unit_max_hp(result));
            fdps_save_set_unit_mp(unit, fdps_save_unit_mp(result));
            fdps_save_set_unit_max_mp(unit, fdps_save_unit_max_mp(result));
        }
        v->trade = SHOP_CHURCH_GROWTH;
        v->message_until = next_field_tick_ms(&ui->field, SDL_GetTicks()) + (Uint64)(node->args[1] - 1) * GAME_TICK_MS;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS church growth page=%u", v->rank_page + 1);
    } else if (!SDL_strcmp(node->op, "rank_movement")) {
        v->party.roster[v->rank_members[v->rank_selected]].movement_points = v->ranks[v->rank_selected].movement_points;
        return advance_village_service(ui, FD2_FLOW_NEXT);
    } else if (!SDL_strcmp(node->op, "rank_finish")) {
        const unsigned member = v->rank_members[v->rank_selected];
        const fdps_saved_unit *result = &v->ranks[v->rank_selected];
        v->party.roster[member] = *result;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS church promoted member=%u icon=%u level=%u class=%u", member,
                     result->icon_id, result->level, result->class_id);
        return advance_village_service(ui, FD2_FLOW_NEXT);
    } else if (!SDL_strcmp(node->op, "choose_member")) {
        v->trade = SHOP_SERVICE_MEMBER;
        if (!SDL_strcmp(v->service->id, "inspect.0")) {
            const Uint64 now = SDL_GetTicksNS();
            advance_game_clock(ui, now);
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS inspect roster tick=%" PRIu64 " rng=%08" PRIx32 " boundary_ns=%" PRIu64
                         " now_ns=%" PRIu64 " counter=%" PRIu64 " frequency=%" PRIu64,
                         ui->field.clock.ticks, ui->session.field_random_state, ui->field.clock.last_tick_ns,
                         now, SDL_GetPerformanceCounter(), SDL_GetPerformanceFrequency());
        }
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop %s roster",
                     !SDL_strcmp(v->service->id, "equip.0") ? "equip" : "inspect");
    } else if (!SDL_strcmp(node->op, "has_items")) {
        return advance_village_service(ui, fdps_save_unit_item_count(&v->party.roster[v->sender]) ? FD2_FLOW_YES : FD2_FLOW_NO);
    } else if (!SDL_strcmp(node->op, "inspect_items") || !SDL_strcmp(node->op, "equip_open")) {
        const fdps_saved_unit *unit = &v->party.roster[v->sender];
        const bool equip = !SDL_strcmp(node->op, "equip_open");
        if (!equip && !unit_has_inspection(unit)) return advance_village_service(ui, FD2_FLOW_NO);
        if (equip) v->item_slot = inventory_slot(unit, 0, SDL_SCANCODE_UNKNOWN);
        else v->spell_count = learned_spell_ids(unit, v->spell_ids);
        if (!prepare_shop_item(ui, equip ? (int)v->item_slot : -1)) return false;
        v->trade = equip ? SHOP_EQUIP_ITEM : SHOP_INSPECT_STATUS;
        v->phase = VILLAGE_INVENTORY_OPEN;
        v->inventory_step = 0;
        play_field_sfx(ui, "OPWIN1.WAV", "shop inventory");
    } else if (!SDL_strcmp(node->op, "choose_equipment")) {
        v->trade = SHOP_EQUIP_ITEM;
        village_inventory_ready(v);
    } else if (!SDL_strcmp(node->op, "wear_item")) {
        /* sub_34420 @0x34503 使用 sub_25DA0 @0x25da0，与战场共用职业筛选和属性重算。 */
        fdps_saved_unit *unit = &v->party.roster[v->sender];
        bool equipped;
        if (!fdps_resume_equip_item(&ui->disc, unit, v->item_slot, &equipped)) return false;
        if (equipped) {
            play_field_sfx(ui, "EQUIP.WAV", "equipment");
            if (!prepare_shop_item(ui, (int)v->item_slot)) return false;
        }
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop equipment member=%u slot=%u id=%u equipped=%u",
                     v->sender, v->item_slot, (unsigned)unit->items[v->item_slot].id, (unsigned)equipped);
        return advance_village_service(ui, FD2_FLOW_NEXT);
    } else if (!SDL_strcmp(node->op, "has_spell_page")) {
        return advance_village_service(ui, v->spell_count > (unsigned)node->args[0] ? FD2_FLOW_YES : FD2_FLOW_NO);
    } else if (!SDL_strcmp(node->op, "inspect_spells")) {
        v->spell_first = (unsigned)node->args[0];
        if (!prepare_inspect_spells(ui, v->scene, &v->party.roster[v->sender], v->spell_ids, v->spell_count,
                                    v->spell_first, v->view.framebuffer, v->inspect_previous)) return false;
        v->portrait.step = 0;
        v->trade = SHOP_INSPECT_STATUS;
        v->phase = VILLAGE_INSPECT_PAGE;
        v->inventory_step = 0;
    } else if (!SDL_strcmp(node->op, "status_close")) {
        v->portrait.step = 0;
        v->trade = SHOP_INSPECT_STATUS;
        v->phase = VILLAGE_INVENTORY_CLOSE;
        v->inventory_step = 5;
        play_field_sfx(ui, "OPWIN1.WAV", "shop inventory");
    } else if (!SDL_strcmp(node->op, "has_equipment_offer")) {
        return advance_village_service(ui, v->old_item != FDPS_ITEM_COUNT ? FD2_FLOW_YES : FD2_FLOW_NO);
    } else if (!SDL_strcmp(node->op, "trade_in_question")) {
        v->exchange_fragment = (unsigned)node->args[0];
        v->refused = false;
        v->trade = SHOP_TRADE_IN;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop trade-in member=%u item=%u", shop_trade_member(v), v->old_item);
    } else if (!SDL_strcmp(node->op, "quote_item")) {
        const bool sell = village_selling(v);
        v->trade_in = node->args[0] != 0;
        v->quote_result = fdps_session_village_trade(&ui->disc, &v->party, shop_trade_member(v),
                                                     sell ? v->item_slot : v->quoted_item, sell, v->trade_in, false, &v->price);
        return v->quote_result != FDPS_VILLAGE_TRADE_ERROR && advance_village_service(ui, FD2_FLOW_NEXT);
    } else if (!SDL_strcmp(node->op, "trade_space")) {
        return advance_village_service(ui, v->quote_result == FDPS_VILLAGE_TRADE_FULL ? FD2_FLOW_NO : FD2_FLOW_YES);
    } else if (!SDL_strcmp(node->op, "trade_refund")) {
        return advance_village_service(ui, v->price <= 0 ? FD2_FLOW_YES : FD2_FLOW_NO);
    } else if (!SDL_strcmp(node->op, "trade_funds")) {
        return advance_village_service(ui, v->quote_result == FDPS_VILLAGE_TRADE_FUNDS ? FD2_FLOW_NO : FD2_FLOW_YES);
    } else if (!SDL_strcmp(node->op, "trade_question")) {
        v->notice = (unsigned)node->args[0];
        v->trade = SHOP_QUOTE;
        v->refused = false;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop quote member=%u price=%d", shop_trade_member(v), v->price);
    } else if (!SDL_strcmp(node->op, "trade_payment")) {
        const bool sell = village_selling(v);
        const unsigned member = shop_trade_member(v);
        if (fdps_session_village_trade(&ui->disc, &v->party, member, sell ? v->item_slot : v->quoted_item,
                                       sell, v->trade_in, true, &v->price) != FDPS_VILLAGE_TRADE_READY) return false;
        play_field_sfx(ui, "INCOM.WAV", "shop trade");
        v->trade = SHOP_PAID;
        v->message_until = SDL_GetTicks() + (unsigned)node->args[0];
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop %s item=%u member=%u price=%d funds=%" PRIu32,
                     sell ? "sold" : "bought", v->quoted_item, member, v->price, fdps_session_village_funds(&v->party));
    } else if (!SDL_strcmp(node->op, "trade_list")) {
        v->service = NULL;
        v->service_node = NULL;
        finish_village_trade(v, node->args[0] != 0);
        if (v->trade == SHOP_BUY_LIST)
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop purchase finished group=%u", village_shop_group(v));
        else SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop %s roster", village_selling(v) ? "sale" : "transfer");
    } else if (!SDL_strcmp(node->op, "member_message") || !SDL_strcmp(node->op, "trade_notice")) {
        v->notice = (unsigned)node->args[0];
        v->message_until = next_field_tick_ms(&ui->field, SDL_GetTicks()) + (Uint64)(node->args[1] - 1) * GAME_TICK_MS;
        v->trade = !SDL_strcmp(node->op, "trade_notice") ? SHOP_NOTICE : SHOP_MEMBER_MESSAGE;
        if (v->trade == SHOP_NOTICE) SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop notice fragment=%u", v->notice);
        else if (v->notice == 507) SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop empty inventory member=%u", v->sender);
        else SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop transfer question");
    } else if (!SDL_strcmp(node->op, "transfer_to")) {
        v->service = NULL;
        v->service_node = NULL;
        v->trade = SHOP_TRANSFER_TO;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop transfer recipient=%u", v->recipient);
    } else if (!SDL_strcmp(node->op, "bonus_date")) {
        SDL_DateTime local;
        const bool pending = !SDL_memcmp(ui->village_event_flag_le, (uint8_t[4]){0}, 4);
        if (pending && !fdps_local_time(&local)) return false;
        const bool eligible = pending && local.year == node->args[0] && local.month == node->args[1] && local.day == node->args[2];
        return advance_village_service(ui, eligible ? FD2_FLOW_YES : FD2_FLOW_NO);
    } else if (!SDL_strcmp(node->op, "bonus_page")) {
        unsigned fragment = (unsigned)node->args[1];
        if (node->args[2]) {
            if (!v->wheel) return SDL_SetError("Missing original wheel result");
            fragment += bonus_message_offsets[v->wheel->cursor.frame];
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS tavern wheel stopped frame=%u", v->wheel->cursor.frame);
        }
        if (!fdps_opening_scene_shop_common(v->scene, fragment)) return false;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS tavern bonus fragment %u", fragment);
        return advance_shop_talk(ui);
    } else if (!SDL_strcmp(node->op, "wheel_fade")) {
        if (!open_tavern_wheel(ui, node->args[0])) return false;
        v->trade = SHOP_WHEEL;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS tavern wheel fade BONUS-1.SAF");
    } else if (!SDL_strcmp(node->op, "wheel_steps") || !SDL_strcmp(node->op, "wheel_wait")) {
        if (!v->wheel) return SDL_SetError("Missing original tavern wheel");
        v->trade = SHOP_WHEEL;
        v->wheel->ticks_left = v->wheel->repeats = 0;
        if (!SDL_strcmp(node->op, "wheel_steps"))
            v->wheel->hold = node->args[0] + (node->args[0] < node->args[1] ? -1 : 1);
        else SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS tavern wheel waits for key");
    } else if (!SDL_strcmp(node->op, "party_gift")) {
        if (!fdps_session_village_gift(&v->party, node->args[0], node->args[1], node->args[2])) return false;
        return advance_village_service(ui, FD2_FLOW_NEXT);
    } else if (!SDL_strcmp(node->op, "mark_bonus")) {
        SDL_zero(ui->village_event_flag_le);
        ui->village_event_flag_le[0] = 1;
        close_tavern_wheel(v);
        return advance_village_service(ui, FD2_FLOW_NEXT);
    } else if (!SDL_strcmp(node->op, "greeting")) {
        v->service = NULL;
        v->service_node = NULL;
        v->returning = false;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS tavern BARSHOP.CEL selection=0");
    } else if (!SDL_strcmp(node->op, "chapter_talk")) {
        if (!fdps_opening_scene_shop_talk(v->scene, v->party.header.stage, village_shop_group(v))) return false;
        return advance_shop_talk(ui);
    } else if (!SDL_strcmp(node->op, "save_slots") || !SDL_strcmp(node->op, "load_slots")) {
        return open_manual_slots(ui, v, !SDL_strcmp(node->op, "load_slots"));
    } else if (!SDL_strcmp(node->op, "question")) {
        v->trade = SHOP_QUESTION;
        v->notice = (unsigned)node->args[0];
        v->refused = false;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS tavern question %u", v->notice);
    } else if (!SDL_strcmp(node->op, "reply")) {
        v->trade = SHOP_REPLY;
        v->notice = (unsigned)node->args[0];
        v->message_until = SDL_GetTicks() + (unsigned)node->args[1];
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS tavern reply %u", v->notice);
    } else if (!SDL_strcmp(node->op, "commands")) {
        v->service = NULL;
        v->service_node = NULL;
        v->returning = true;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop commands restored selection=%u", v->shop_option);
    } else if (!SDL_strcmp(node->op, "village") || !SDL_strcmp(node->op, "quit")) {
        /* sub_31210 @0x31432 根据读回的关号决定回酒馆招牌或接续无村庄的章序。 */
        if (!SDL_strcmp(node->op, "village"))
            v->departing = fdps_session_chapter_entry(v->party.header.stage, true) == FDPS_CHAPTER_SCRIPT;
        v->phase = VILLAGE_ZOOM_OUT;
    } else return SDL_SetError("Unsupported village service operation %s", node->op);
    return true;
}

static bool advance_village_service(setup *ui, unsigned port) {
    original_village *v = ui->village;
    return run_village_service(ui, fd2_static_flow_edge(v->service, v->service_node, port));
}

static bool start_village_service(setup *ui, const char *id) {
    original_village *v = ui->village;
    v->service = fd2_static_flow_find(k_village_service_flows, FD2_VILLAGE_SERVICE_FLOW_COUNT, id);
    return v->service ? run_village_service(ui, v->service->entry) : SDL_SetError("Unknown village service %s", id);
}

static bool advance_slot_transition(setup *ui, Uint64 now) {
    original_village *village = ui->village;
    const slot_transition effect = village->slot_effect;
    uint8_t *pixels = village->view.framebuffer;
    if (!village->slot_drawn && effect == SLOT_REVEAL) {
        if (!village->service) SDL_memset(pixels, 0, VGA_W * VGA_H);
        fd_vga_core_set_palette(&village->view, village->palette);
    }
    const unsigned count = (unsigned)SDL_min(now - village->slot_started + 1u, SDL_arraysize(village->slot_tiles));
    while (village->slot_drawn < count) {
        const unsigned tile = village->slot_tiles[village->slot_drawn++];
        for (unsigned y = 3u * (tile / 16u); y < VGA_H; y += 48u) {
            for (unsigned x = 4u * (tile % 16u); x < VGA_W; x += 64u) {
                for (unsigned line = y; line < y + 3u && line < VGA_H; ++line) {
                    const unsigned pos = line * VGA_STRIDE + x;
                    if (effect == SLOT_REVEAL || effect == SLOT_SERVICE_CANCEL || effect == SLOT_SERVICE_LOADED)
                        SDL_memcpy(pixels + pos, village->slot_background + pos, 4);
                    else SDL_memset(pixels + pos, 0, 4);
                }
            }
        }
    }
    village->next_frame = now + 1u;
    if (now - village->slot_started < SDL_arraysize(village->slot_tiles)) return true;
    village->slot_effect = SLOT_READY;
    switch (effect) {
    case SLOT_SERVICE_CANCEL: return advance_village_service(ui, FD2_FLOW_CANCEL);
    case SLOT_SERVICE_LOADED: return advance_village_service(ui, FD2_FLOW_NEXT);
    case SLOT_RETURN_TITLE:
        close_village(village);
        ui->village = NULL;
        enter_original_title(ui);
        return true;
    case SLOT_START_CHAPTER: return start_village_chapter(ui);
    case SLOT_LOAD_PARTY:
        if (advance_interlude(ui, village, true)) return true;
        SDL_SetWindowTitle(ui->window, SDL_GetError());
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
        return true;
    case SLOT_REVEAL:
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS interlude %s stage=%u selection=%u",
                     village->phase == VILLAGE_MANUAL_LOAD ? "LOAD.CEL" : "SAVE.CEL",
                     village->party.header.stage, village->save_selection);
        return true;
    default: return false;
    }
}

static bool advance_village(setup *ui, Uint64 now) {
    original_village *village = ui->village;
    if (village->slot_effect != SLOT_READY) return advance_slot_transition(ui, now);
    if (village->promotion) return advance_church_film(ui, now);
    if (village->trade == SHOP_WHEEL) return advance_tavern_wheel(ui, now);
    fdps_village_frame *frame = &village->frame;
    const bool zooming = village->phase == VILLAGE_ZOOM_IN || village->phase == VILLAGE_ZOOM_OUT;
    const bool panel_moving = village->phase == VILLAGE_PANEL_OPEN || village->phase == VILLAGE_PANEL_CLOSE;
    const bool inventory_moving = village->phase == VILLAGE_INVENTORY_OPEN || village->phase == VILLAGE_INVENTORY_CLOSE;
    /* sub_31BC0、sub_323E0、sub_32710、sub_32C40 和 sub_336D0 在村庄及商店选项等待输入时查询 CD。 */
    if (village->phase == VILLAGE_READY && (!village->shop || village->trade <= SHOP_PICK_ITEM ||
        village->trade == SHOP_TRANSFER_TO || village->trade == SHOP_SERVICE_MEMBER || village->trade == SHOP_EQUIP_ITEM))
        scene_cd_poll_delay(ui, SDL_GetTicksNS());
    frame->clock = (unsigned)field_tick(&ui->field, now);
    frame->transition = zooming;
    uint8_t palette[VGA_PALETTE_SIZE];
    SDL_memcpy(palette, village->palette, sizeof(palette));
    if (village->phase == VILLAGE_REVIVAL || village->phase == VILLAGE_MANUAL_SAVE || village->phase == VILLAGE_MANUAL_LOAD) {
        if (village->phase != VILLAGE_REVIVAL) {
            /* sub_24650 @0x24650 绘制选择框时调用 sub_15BE0 @0x15be0 更新色号 8 至 15。 */
            advance_menu_palette(&ui->menu_palette, field_tick(&ui->field, now));
            fdps_opening_scene_menu_palette(palette, ui->menu_palette.phase);
        }
        fd_vga_core_set_palette(&village->view, palette);
        village->next_frame = next_field_tick_ms(&ui->field, now);
        if (village->phase == VILLAGE_REVIVAL)
            return fdps_opening_scene_draw_revival(village->scene, &village->party, village->revival_costs,
                                                   frame->clock, village->view.framebuffer);
        SDL_memcpy(village->view.framebuffer, village->slot_background, VGA_W * VGA_H);
        return fdps_opening_scene_draw_slot_selection(village->scene, village->save_selection, frame->clock, village->view.framebuffer);
    }
    if (village->shop) {
        if (village->trade == SHOP_TALK && now >= village->message_until)
            return advance_shop_talk(ui);
        if (village->trade == SHOP_REPLY && now >= village->message_until)
            return advance_village_service(ui, FD2_FLOW_NEXT);
        if ((village->trade == SHOP_MEMBER_MESSAGE || village->trade == SHOP_NOTICE || village->trade == SHOP_CHURCH_GROWTH)
            && now >= village->message_until)
            return advance_village_service(ui, FD2_FLOW_ACK);
        if (village->trade == SHOP_PAID && now >= village->message_until)
            return advance_village_service(ui, FD2_FLOW_NEXT);
        if (village->portrait.step && village->portrait.last_clock == frame->clock) {
            village->next_frame = next_field_tick_ms(&ui->field, now);
            return true;
        }
        if (!draw_village_shop(village, zooming, village->phase == VILLAGE_READY)) return false;
        if (village->phase == VILLAGE_READY) {
            if (village->portrait.step) {
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS inspect jump step=%u pose_clock=%u tick=%u",
                             village->portrait.step, village->portrait.last_clock, frame->clock);
                if (++village->portrait.step > FDPS_INSPECT_JUMP_STEPS) village->portrait.step = 0;
            }
            if ((village->trade == SHOP_INSPECT_STATUS && !SDL_strcmp(village->service_node->op, "inspect_items")) ||
                village->trade == SHOP_PICK_ITEM || village->trade == SHOP_EQUIP_ITEM)
                village->portrait.last_clock = frame->clock;
            /* sub_203D0、sub_17990 的等待和片段 497 的停顿都保留进入时的菜单色带。 */
            if (village->trade != SHOP_TALK && village->trade != SHOP_QUESTION && village->trade != SHOP_REPLY &&
                village->trade != SHOP_MEMBER_MESSAGE && village->trade != SHOP_NOTICE && village->trade != SHOP_CHURCH_GROWTH &&
                village->trade != SHOP_TRADE_IN && village->trade != SHOP_QUOTE && village->trade != SHOP_PAID)
                advance_menu_palette(&ui->menu_palette, field_tick(&ui->field, now));
            fdps_opening_scene_menu_palette(palette, ui->menu_palette.phase);
        }
    } else {
        const uint8_t icon = village->party.roster[village->member].icon_id;
        if (!fdps_opening_scene_draw_village(village->scene, icon, *frame, village->view.framebuffer)) return false;
        if (!zooming) fdps_opening_scene_village_palette(palette, frame->clock);
    }
    fd_vga_core_set_palette(&village->view, palette);
    if (zooming && fd_vga_core_palette_subtract(&village->view, 0, 255, 3 * (8 - (int)frame->zoom)) != 0)
        return false;
    village->next_frame = village->phase == VILLAGE_INSPECT_PAGE ? now + FIELD_RETRACE_MS :
                          inventory_moving ? now + 15 + FIELD_RETRACE_MS :
                          panel_moving ? now + FIELD_RETRACE_MS : next_field_tick_ms(&ui->field, now);

    switch (village->phase) {
    case VILLAGE_REVIVAL:
    case VILLAGE_MANUAL_SAVE:
    case VILLAGE_MANUAL_LOAD:
        break;
    case VILLAGE_ZOOM_IN:
        if (frame->zoom < 8) {
            ++frame->zoom;
        } else if (village->shop) {
            if (village_shop_group(village) == FDPS_VILLAGE_TAVERN) return start_village_service(ui, "bonus.0");
            village->phase = VILLAGE_PANEL_OPEN;
        } else {
            village->phase = VILLAGE_READY;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS village VILLAGE.CEL selection=%u", frame->option);
        }
        break;
    case VILLAGE_PANEL_OPEN:
        if (village->panel < 8) {
            ++village->panel;
        } else if (village->service) {
            return advance_village_service(ui, FD2_FLOW_NEXT);
        } else {
            village->phase = VILLAGE_READY;
            static const char *const names[] = {"item shop ITEM.CEL", "weapon shop WEAPON.CEL", "hidden shop SECRET.CEL",
                                                "church CHURCH.CEL", "tavern BARSHOP.CEL"};
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS %s selection=%u",
                         names[village_shop_group(village)], village->shop_option);
        }
        break;
    case VILLAGE_PANEL_CLOSE:
        if (village->panel) --village->panel;
        else if (village->service) return advance_village_service(ui, FD2_FLOW_NEXT);
        else village->phase = VILLAGE_ZOOM_OUT;
        break;
    case VILLAGE_ZOOM_OUT:
        if (frame->zoom) {
            --frame->zoom;
        } else if (village->service_node && !SDL_strcmp(village->service_node->op, "quit")) {
            return start_village_quit(ui);
        } else if (village->departing) {
            return start_village_chapter(ui);
        } else {
            village->shop = !village->shop;
            village->service = NULL;
            village->service_node = NULL;
            village->shop_option = 0;
            village->trade = SHOP_COMMAND;
            village->old_item = FDPS_ITEM_COUNT;
            village->returning = false;
            village->phase = VILLAGE_ZOOM_IN;
        }
        break;
    case VILLAGE_READY:
        if (!village->shop && frame->travel < 6 && ++frame->travel == 6)
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS village selection=%u", frame->option);
        break;
    case VILLAGE_INVENTORY_OPEN:
        if (village->inventory_step < 8) ++village->inventory_step;
        else if (village->trade == SHOP_EQUIP_ITEM) return advance_village_service(ui, FD2_FLOW_NEXT);
        else {
            village->phase = VILLAGE_READY;
            if (village->trade == SHOP_INSPECT_STATUS) {
                /* sub_16AA0 @0x16bf7 只在物品页展开后给 sub_170C0 的第三个参数传 1。 */
                roll_inspect_portrait(ui, &village->portrait, (unsigned)village->service_node->args[0]);
                village->next_frame = now;
            }
            village_inventory_ready(village);
        }
        break;
    case VILLAGE_INVENTORY_CLOSE:
        if (village->inventory_step) --village->inventory_step;
        else if (village->service) return advance_village_service(ui, FD2_FLOW_NEXT);
        else {
            village->phase = VILLAGE_READY;
            village->trade = village->after_inventory;
            if (village->trade == SHOP_MEMBER_MESSAGE) return start_village_service(ui, "transfer.0");
            else if (village->trade == SHOP_QUOTE) return start_village_service(ui, "sale.0");
            else if (village->trade == SHOP_PICK_MEMBER)
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop %s roster", village_selling(village) ? "sale" : "transfer");
        }
        break;
    case VILLAGE_INSPECT_PAGE:
        if (++village->inventory_step == (village->spell_first ? 8u : 11u)) {
            village->phase = VILLAGE_READY;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop inspect spells member=%u first=%u",
                         village->sender, village->spell_first);
        }
        break;
    }
    return true;
}

static bool village_confirm_key(SDL_Scancode key) {
    return key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER || key == SDL_SCANCODE_SPACE;
}

static bool village_cancel_key(SDL_Scancode key) {
    return key == SDL_SCANCODE_ESCAPE || key == SDL_SCANCODE_DELETE;
}

/* sub_241E0 @0x241e0 仅覆盖所选槽的有效字节。 */
static bool write_interlude_save(setup *ui) {
    original_village *village = ui->village;
    const fdps_saved_active_header *head = &village->party.header;
    fdps_manual_slot manual = {.header = {head->stage, head->roster_count}};
    SDL_memcpy(manual.roster, village->party.roster, sizeof(manual.roster));
    SDL_DateTime local;
    if (!fdps_local_time(&local)) return false;
    const uint32_t time[] = {SDL_Swap32LE((uint32_t)local.minute), SDL_Swap32LE((uint32_t)local.hour),
                             SDL_Swap32LE((uint32_t)local.day), SDL_Swap32LE((uint32_t)local.month)};
    uint8_t *stamp_end = (uint8_t *)manual.roster + sizeof(manual.roster);
    SDL_memcpy(stamp_end - sizeof(time) - sizeof(ui->village_event_flag_le), ui->village_event_flag_le, sizeof(ui->village_event_flag_le));
    SDL_memcpy(stamp_end - sizeof(time), time, sizeof(time));
    SDL_memcpy(manual.header.bytes_02_09, head->funds_le, 4);
    manual.header.bytes_02_09[4] = head->show_terrain_info;
    manual.header.bytes_02_09[5] = head->battle_animations;
    manual.header.bytes_02_09[6] = head->cd_music;
    manual.header.bytes_02_09[7] = head->wave_effects;
    const char *path = fdps_save_path(&ui->paths);
    const char *read_only[] = {ui->disc.roots[1], ui->disc.roots[2], fdps_disc_directory(&ui->disc, 1),
                              fdps_disc_directory(&ui->disc, 2)};
    const fd2_output_policy policy = fd_game_output_policy(&fdps_game_profile, ui->disc.roots[0],
                                                           read_only, SDL_arraysize(read_only));
    if (fdps_save_update_manual(path, village->save_selection + 1, &manual, &policy) == FD2_REPLACE_FAILED) return false;
    village->saves[village->save_selection] = manual;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS interlude saved stage=%u slot=%u",
                 head->stage, village->save_selection + 1);
    return fdps_opening_scene_draw_slots(village->scene, false, village->saves, village->slot_background);
}

/* sub_24490 @0x24490 在确认时重读文件，载入 0xa00 字节名册和槽头。 */
static bool read_interlude_party(setup *ui) {
    original_village *village = ui->village;
    fdps_manual_slot slot;
    if (!fdps_save_load_manual(fdps_save_path(&ui->paths), village->save_selection + 1u, &slot)) return false;
    const unsigned stage = slot.header.stage;
    if (!original_field_stage(ui, stage)) return SDL_SetError("Stage %u: original battlefield is unavailable", stage);
    if (!slot.header.roster_count) return SDL_SetError("Stage %u: manual slot has no party members", stage);
    fdps_active_snapshot *party = &village->party;
    SDL_memcpy(party->roster, slot.roster, sizeof(party->roster));
    /* sub_24490 @0x24490 仅在村庄外恢复手工槽中的特殊日期事件标志。 */
    if (!village->shop)
        SDL_memcpy(ui->village_event_flag_le, (const uint8_t *)slot.roster + sizeof(slot.roster) - 5u * sizeof(uint32_t),
                   sizeof(ui->village_event_flag_le));
    party->header.stage = slot.header.stage;
    party->header.roster_count = slot.header.roster_count;
    if (village->member >= party->header.roster_count) village->member = 0;
    village->recipient = village->first_recipient = village->equipment_recipient = village->first_equipment_recipient =
        village->sender = village->offer = village->first_offer = 0;
    SDL_memcpy(party->header.funds_le, slot.header.bytes_02_09, sizeof(party->header.funds_le));
    party->header.show_terrain_info = slot.header.bytes_02_09[4];
    party->header.battle_animations = slot.header.bytes_02_09[5];
    party->header.cd_music = slot.header.bytes_02_09[6];
    party->header.wave_effects = slot.header.bytes_02_09[7];
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS manual load slot=%u stage=%u roster=%u funds=%u",
                 village->save_selection + 1u, stage, (unsigned)party->header.roster_count,
                 (unsigned)fdps_session_village_funds(party));
    return true;
}

static bool leave_service_slots(setup *ui, slot_transition result) {
    original_village *v = ui->village;
    if (!fdps_opening_scene_draw_shop(v->scene, 0, -1, 8, -1, village_shop_group(v), false, false,
                                      v->slot_background)) return false;
    start_slot_transition(ui, v, result);
    return true;
}

static bool interlude_key(setup *ui, SDL_Scancode key) {
    original_village *village = ui->village;
    if (!village->next_frame || village->slot_effect != SLOT_READY) return true;
    if (village->phase == VILLAGE_REVIVAL) return advance_interlude(ui, village, false);
    const bool loading = village->phase == VILLAGE_MANUAL_LOAD;
    if (key == SDL_SCANCODE_ESCAPE) {
        if (village->service) return leave_service_slots(ui, SLOT_SERVICE_CANCEL);
        start_slot_transition(ui, village, loading ? SLOT_RETURN_TITLE : SLOT_START_CHAPTER);
    } else if (village_confirm_key(key)) {
        if (loading) {
            if (village->saves[village->save_selection].header.stage == UINT8_MAX) return true;
            play_field_sfx(ui, "SURE.WAV", "interlude load");
            if (!read_interlude_party(ui)) return false;
            if (village->service) return leave_service_slots(ui, SLOT_SERVICE_LOADED);
            start_slot_transition(ui, village, SLOT_LOAD_PARTY);
            return true;
        }
        play_field_sfx(ui, "SURE.WAV", "interlude save");
        if (!write_interlude_save(ui)) return false;
    } else if (key == SDL_SCANCODE_UP || key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_DOWN || key == SDL_SCANCODE_RIGHT) {
        const unsigned step = key == SDL_SCANCODE_UP || key == SDL_SCANCODE_LEFT ? FDPS_SAVE_MANUAL_SLOTS - 1 : 1;
        village->save_selection = (village->save_selection + step) % FDPS_SAVE_MANUAL_SLOTS;
        play_field_sfx(ui, preview_wav, "interlude slot");
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS manual slot selection=%u", village->save_selection);
    }
    return true;
}

/* sub_32710 @0x32710、sub_32C40 @0x32c40 和 sub_336D0 @0x336d0 的列表页宽。 */
static bool move_shop_selection(SDL_Scancode key, unsigned count, unsigned columns, unsigned page,
                                unsigned *selected, unsigned *first) {
    const int offset = key == SDL_SCANCODE_LEFT ? -1 : key == SDL_SCANCODE_RIGHT ? 1 :
                       key == SDL_SCANCODE_UP ? -(int)columns : key == SDL_SCANCODE_DOWN ? (int)columns : 0;
    const int next = (int)*selected + offset;
    if (!offset || next < 0 || (unsigned)next >= count) return false;
    *selected = (unsigned)next;
    if (*selected < *first) *first -= columns;
    if (*selected >= *first + page) *first += columns;
    return true;
}

static bool prepare_shop_item(setup *ui, int selected) {
    original_village *village = ui->village;
    const fdps_saved_unit *unit = &village->party.roster[village->sender];
    fdps_item_parameters items[FDPS_SAVED_ITEM_SLOTS];
    return fdps_resume_read_items(&ui->disc, unit, items) &&
           fdps_opening_scene_inventory(village->scene, unit, items, selected);
}

static bool start_church_film(setup *ui) {
    original_village *village = ui->village;
    const unsigned rank = village->rank_selected;
    const fdps_saved_unit before = village->party.roster[village->rank_members[rank]];
    const fdps_saved_unit *after = &village->ranks[rank];
    const char *glow = fdps_session_church_glow(after->class_id);
    if (!glow) return SDL_SetError("Unknown church SAF class %u", after->class_id);
    church_film *film = SDL_calloc(1, sizeof(*film));
    if (!film) return SDL_OutOfMemory();
    install_archive misc = {0}, fight = {0};
    uint8_t *palette = read_misc_palette(&misc, &ui->disc, "FIGHT.PAL");
    bool ok = palette && fdps_saf_palette_init(&film->palette, palette, VGA_PALETTE_SIZE) == 0;
    if (ok) SDL_memcpy(film->dac, palette, sizeof(film->dac));
    SDL_free(palette);
    char old_stand[16], new_stand[16];
    SDL_snprintf(old_stand, sizeof(old_stand), "STAND%03u.SAF", before.character_id);
    SDL_snprintf(new_stand, sizeof(new_stand), "STAND%03u.SAF", after->icon_id);
    ok = ok && open_install_archive(&fight, &ui->disc, "FIGHT.VFS") &&
         read_scene_saf(&fight, "FIGHT.VFS", old_stand, &film->clips[0], &film->bytes[0]) &&
         read_scene_saf(&fight, "FIGHT.VFS", new_stand, &film->clips[1], &film->bytes[1]) &&
         read_scene_saf(&misc, "MISC.VFS", glow, &film->clips[2], &film->bytes[2]);
    if (ok && film->clips[CHURCH_GLOW_CLIP].info.entries[FDPS_SAF_FRAMES] <= 30)
        ok = SDL_SetError("Church effect SAF %s has no frame 30", glow);
    (void)close_install_archive(&fight);
    (void)close_install_archive(&misc);
    if (!ok) {
        close_church_film(film);
        return false;
    }
    village->before_rank = before;
    /* sub_34C10 @0x34d14、0x34d1d 在影片开场前写图标和职业，影片结束才消耗道具。 */
    fdps_saved_unit *unit = &village->party.roster[village->rank_members[rank]];
    unit->icon_id = after->icon_id;
    unit->class_id = after->class_id;
    village->promotion = film;
    village->trade = SHOP_CHURCH_FILM;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS church promotion SAF %s %s %s", old_stand, new_stand, glow);
    return true;
}

static bool collect_church_ranks(setup *ui) {
    original_village *village = ui->village;
    village->rank_count = village->rank_selected = village->rank_first = 0;
    for (unsigned i = 0; i < village->party.header.roster_count; ++i) {
        const fdps_saved_unit *unit = &village->party.roster[i];
        if (unit->level < 20 || unit->icon_id >= 9) continue;
        const unsigned rank = village->rank_count;
        if (!fdps_resume_project_church_rank(&ui->disc, unit, &village->ranks[rank])) return false;
        village->rank_members[village->rank_count++] = (uint8_t)i;
    }
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS church promotion candidates=%u", village->rank_count);
    return true;
}

/* sub_33B80 @0x33b80、sub_34000 @0x34000 和 sub_34210 @0x34210 的确认与返回。 */
static bool village_trade_key(setup *ui, SDL_Scancode key) {
    original_village *village = ui->village;
    const bool confirm = village_confirm_key(key), cancel = village_cancel_key(key);
    const bool sell = village_selling(village);
    const unsigned member = shop_trade_member(village), count = village->party.header.roster_count;
    SDL_ClearError();
    switch (village->trade) {
    case SHOP_INSPECT_STATUS:
    case SHOP_MEMBER_MESSAGE:
    case SHOP_NOTICE:
    case SHOP_CHURCH_GROWTH:
        return advance_village_service(ui, FD2_FLOW_ACK);
    case SHOP_CHURCH_RANKS:
        if (cancel || confirm) return advance_village_service(ui, cancel ? FD2_FLOW_CANCEL : FD2_FLOW_YES);
        if (move_shop_selection(key, village->rank_count, 3, 3, &village->rank_selected, &village->rank_first))
            play_field_sfx(ui, preview_wav, "church promotion");
        return true;
    case SHOP_CHURCH_QUOTE:
        if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT) {
            village->refused = key == SDL_SCANCODE_RIGHT;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS church promotion answer=%s", village->refused ? "no" : "yes");
        }
        return !(cancel || confirm) || advance_village_service(ui, cancel || village->refused ? FD2_FLOW_NO : FD2_FLOW_YES);
    case SHOP_CHURCH_FILM:
        return true;
    case SHOP_BUY_LIST:
        if (cancel) {
            village->trade = SHOP_COMMAND;
            village->returning = true;
        }
        else if (confirm && village->stock.count) {
            village->quoted_item = village->stock.ids[village->offer];
            if (shop_equipment_offer(village)) {
                for (unsigned i = 0; i < count; ++i)
                    if (!fdps_resume_village_equipment(&ui->disc, &village->party.roster[i],
                                                       &village->stock.items[village->offer],
                                                       &village->equipment[i])) return false;
                village->trade = SHOP_EQUIPMENT_PARTY;
            } else {
                village->trade = SHOP_BUY_PARTY;
            }
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop offer item=%u", village->stock.ids[village->offer]);
        } else if (move_shop_selection(key, village->stock.count, 2, 6, &village->offer, &village->first_offer))
            play_field_sfx(ui, preview_wav, "shop offer");
        return true;
    case SHOP_EQUIPMENT_PARTY:
        if (cancel) village->trade = SHOP_BUY_LIST;
        else if (confirm) {
            if (village->party.header.stage >= 23 && member == 3) return true;
            const unsigned slot = village->equipment[member].replace_slot;
            village->old_item = slot == FDPS_SAVED_ITEM_SLOTS ? FDPS_ITEM_COUNT : village->party.roster[member].items[slot].id;
            return start_village_service(ui, "purchase.0");
        } else if (move_shop_selection(key, count, 3, 3, &village->equipment_recipient,
                                       &village->first_equipment_recipient)) {
            play_field_sfx(ui, preview_wav, "shop member");
        }
        return true;
    case SHOP_BUY_PARTY:
    case SHOP_PICK_MEMBER:
    case SHOP_SERVICE_MEMBER:
    case SHOP_TRANSFER_TO:
        if (cancel) {
            if (village->trade == SHOP_SERVICE_MEMBER) return advance_village_service(ui, FD2_FLOW_CANCEL);
            if (village->trade == SHOP_PICK_MEMBER) {
                village->trade = SHOP_COMMAND;
                village->returning = true;
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop returned selection=%u", village->shop_option);
            } else {
                finish_village_trade(village, village->trade == SHOP_BUY_PARTY);
            }
        } else if (confirm) {
            /* sub_336D0 @0x336d0 从第 23 关起禁止确认名单的第四格。 */
            if (village->party.header.stage >= 23 && member == 3) return true;
            if (village->trade == SHOP_SERVICE_MEMBER) {
                village->sender = member;
                return advance_village_service(ui, FD2_FLOW_YES);
            }
            if (village->trade == SHOP_BUY_PARTY) return start_village_service(ui, "purchase.0");
            if (village->trade == SHOP_TRANSFER_TO) {
                const fdps_village_trade_result result = fdps_session_village_transfer(
                    &ui->disc, &village->party, village->sender, village->item_slot, member);
                if (result == FDPS_VILLAGE_TRADE_ERROR) return false;
                if (result == FDPS_VILLAGE_TRADE_FULL) return start_village_service(ui, "inventory.1");
                finish_village_trade(village, false);
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop transferred item=%u from=%u to=%u",
                             village->quoted_item, village->sender, member);
                return true;
            }
            village->item_slot = inventory_slot(&village->party.roster[member], 0, SDL_SCANCODE_UNKNOWN);
            if (village->item_slot == FDPS_SAVED_ITEM_SLOTS) return start_village_service(ui, "inventory.0");
            village->sender = member;
            village->inventory_step = 0;
            if (!prepare_shop_item(ui, (int)village->item_slot)) return false;
            village->trade = SHOP_PICK_ITEM;
            village->phase = VILLAGE_INVENTORY_OPEN;
            village->next_frame = SDL_GetTicks();
            play_field_sfx(ui, "OPWIN1.WAV", "shop inventory");
        } else if (move_shop_selection(key, count, 3, 6, &village->recipient, &village->first_recipient)) {
            play_field_sfx(ui, preview_wav, "shop member");
            if (village->trade == SHOP_TRANSFER_TO)
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop transfer recipient=%u", village->recipient);
            else SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop member selection=%u", village->recipient);
        }
        return true;
    case SHOP_EQUIP_ITEM:
    case SHOP_PICK_ITEM: {
        const fdps_saved_unit *sender = &village->party.roster[village->sender];
        if (confirm || cancel) {
            if (village->trade == SHOP_EQUIP_ITEM)
                return advance_village_service(ui, confirm ? FD2_FLOW_YES : FD2_FLOW_CANCEL);
            village->after_inventory = SHOP_PICK_MEMBER;
            village->phase = VILLAGE_INVENTORY_CLOSE;
            village->inventory_step = 5;
            village->next_frame = SDL_GetTicks();
            play_field_sfx(ui, "OPWIN1.WAV", "shop inventory");
            if (confirm) {
                village->quoted_item = sender->items[village->item_slot].id;
                village->after_inventory = sell ? SHOP_QUOTE : SHOP_MEMBER_MESSAGE;
            }
        } else if (key == SDL_SCANCODE_UP || key == SDL_SCANCODE_DOWN) {
            village->item_slot = inventory_slot(sender, village->item_slot, key);
            if (village->item_slot == FDPS_SAVED_ITEM_SLOTS) return SDL_SetError("Empty shop inventory selection");
            if (!prepare_shop_item(ui, (int)village->item_slot)) return false;
            play_field_sfx(ui, preview_wav, "shop inventory cursor");
            village_inventory_ready(village);
        }
        return true;
    }
    case SHOP_TRADE_IN:
    case SHOP_QUOTE:
        if (key == SDL_SCANCODE_LEFT) village->refused = false;
        if (key == SDL_SCANCODE_RIGHT) village->refused = true;
        if (cancel || (confirm && village->refused)) {
            if (village->trade == SHOP_QUOTE) SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop trade canceled");
            return advance_village_service(ui, FD2_FLOW_NO);
        } else if (confirm) {
            return advance_village_service(ui, FD2_FLOW_YES);
        }
        return true;
    default: return true;
    }

}

/* sub_323E0 @0x323e0 的商店命令导航。 */
static bool item_shop_key(setup *ui, SDL_Scancode key) {
    original_village *village = ui->village;
    if (village->trade == SHOP_WHEEL) {
        if (!SDL_strcmp(village->service_node->op, "wheel_wait")) return advance_village_service(ui, FD2_FLOW_ACK);
        return true;
    }
    if (village->trade == SHOP_TALK) return advance_shop_talk(ui);
    if (village->trade == SHOP_QUESTION) {
        if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT) village->refused = key == SDL_SCANCODE_RIGHT;
        if (village_cancel_key(key)) return advance_village_service(ui, FD2_FLOW_NO);
        if (village_confirm_key(key)) return advance_village_service(ui, village->refused ? FD2_FLOW_NO : FD2_FLOW_YES);
        return true;
    }
    if (village->trade == SHOP_REPLY) return true;
    if (village->trade != SHOP_COMMAND) return village_trade_key(ui, key);
    const unsigned group = village_shop_group(village);
    const unsigned commands = fdps_opening_scene_shop_commands(group);
    switch (key) {
    case SDL_SCANCODE_ESCAPE:
    case SDL_SCANCODE_DELETE:
        village->phase = VILLAGE_PANEL_CLOSE;
        return true;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
    case SDL_SCANCODE_SPACE:
        if (!village->shop_option) return start_village_service(ui, "shop.0");
        if (group == FDPS_VILLAGE_TAVERN) {
            char id[24];
            SDL_snprintf(id, sizeof(id), "tavern.%u", village->shop_option);
            return start_village_service(ui, id);
        }
        if (group == FDPS_VILLAGE_CHURCH && village->shop_option == 1) return start_village_service(ui, "promotion.0");
        if (village->shop_option == 1) {
            if (!fdps_resume_read_village_stock(&ui->disc, village->party.header.stage, group,
                                                &village->stock)) return false;
            if (village->offer >= village->stock.count) village->offer = village->first_offer = 0;
            village->trade = SHOP_BUY_LIST;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop stock group=%u offers=%u", group,
                         village->stock.count);
        } else if (fdps_opening_scene_shop_command(group, village->shop_option) == 16) {
            return start_village_service(ui, "inspect.0");
        } else if (fdps_opening_scene_shop_command(group, village->shop_option) == 6) {
            return start_village_service(ui, "equip.0");
        } else if (village_selling(village) || fdps_opening_scene_shop_command(group, village->shop_option) == 4) {
            village->trade = SHOP_PICK_MEMBER;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop %s roster",
                         village_selling(village) ? "sale" : "transfer");
        } else SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Original item shop command %u requires a handler",
                           village->shop_option);
        return true;
    case SDL_SCANCODE_LEFT:
    case SDL_SCANCODE_DOWN:
        village->shop_option = (village->shop_option + commands - 1) % commands;
        break;
    case SDL_SCANCODE_RIGHT:
    case SDL_SCANCODE_UP:
        village->shop_option = (village->shop_option + 1) % commands;
        break;
    default:
        return true;
    }
    play_field_sfx(ui, preview_wav, "item shop");
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop command selection=%u", village->shop_option);
    return true;
}

static bool village_event(setup *ui, const SDL_Event *event) {
    if (!fd_input_key_pressed(event)) return false;
    original_village *village = ui->village;
    fdps_village_frame *frame = &village->frame;
    if (village->phase == VILLAGE_REVIVAL || village->phase == VILLAGE_MANUAL_SAVE || village->phase == VILLAGE_MANUAL_LOAD) {
        if (!interlude_key(ui, event->key.scancode)) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            SDL_SetWindowTitle(ui->window, SDL_GetError());
        }
        return false;
    }
    if (village->phase != VILLAGE_READY || frame->travel < 6) return false;
    if (village->shop) {
        if (!item_shop_key(ui, event->key.scancode))
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop: %s", SDL_GetError());
        return false;
    }
    /* sub_357A0 @0x357a0 按关号减一取 0x310c0 的八字节行。失配键也可作为首键。 */
    const unsigned stage = village->party.header.stage;
    if (stage && stage <= SDL_arraysize(secret_keys) && event->key.scancode != SDL_SCANCODE_UNKNOWN) {
        const SDL_Scancode *keys = secret_keys[stage-1];
        const unsigned limit = SDL_arraysize(secret_keys[0]);
        unsigned matched = village->secret_keys;
        if (matched < limit && event->key.scancode == keys[matched]) {
            ++matched;
        } else {
            matched = event->key.scancode == keys[0];
        }
        village->secret_keys = matched;
        if (matched && (matched == limit || !keys[matched])) {
            village->secret_keys = 0;
            frame->previous = frame->option;
            frame->option = 5;
            frame->travel = 0;
            return false;
        }
    }
    switch (event->key.scancode) {
    case SDL_SCANCODE_LEFT:
    case SDL_SCANCODE_UP:
        frame->previous = frame->option;
        frame->option = (frame->option + 4) % 5;
        break;
    case SDL_SCANCODE_RIGHT:
    case SDL_SCANCODE_DOWN:
        frame->previous = frame->option;
        frame->option = (frame->option + 1) % 5;
        break;
    case SDL_SCANCODE_TAB:
        village->member = (village->member + 1) % village->party.header.roster_count;
        return false;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
    case SDL_SCANCODE_SPACE:
        village->departing = !frame->option;
        village->phase = VILLAGE_ZOOM_OUT;
        return false;
    default:
        return false;
    }
    frame->travel = 0;
    play_field_sfx(ui, preview_wav, "village");
    return false;
}

static bool load_cast_member(setup *ui) {
    original_opening *opening = ui->opening;
    original_cast *cast = opening->cast;
    const fdps_active_snapshot *snapshot = &fdps_opening_current(opening->script).scene->snapshot;
    const unsigned icon = cast->slot == snapshot->header.roster_count ? 12u : snapshot->roster[cast->slot].icon_id;
    const char *const names[] = {"FIGHT.VFS", "FIGACT.VFS", "BACKGRND.VFS"};
    const char *const formats[] = {"STAND%03u.SAF", "ACT%03u.SAF", "BACK%02u.SAF"};
    const unsigned numbers[] = {icon, icon, 3 * cast->slot};
    free_cast_clips(cast);
    for (unsigned i = 0; i < CAST_CLIPS; ++i) {
        char entry[16];
        SDL_snprintf(entry, sizeof(entry), formats[i], numbers[i]);
        if (!read_install_saf(&ui->disc, names[i], entry, &cast->clips[i], &cast->bytes[i])) return false;
    }
    const bool bad = opening->flow == BAD_ENDING;
    if (!fdps_opening_scene_dialogue(opening->scene, bad ? 26u : 29u,
                                     (bad ? 25u : 32u) + cast->slot)) return false;
    cast->phase = CAST_ENTER;
    cast->tick = 0;
    SDL_zeroa(cast->frames);
    SDL_zeroa(cast->elapsed);
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS cast slot=%u icon=%u", cast->slot, icon);
    return true;
}

static bool start_final_cast(setup *ui) {
    original_opening *opening = ui->opening;
    opening->cast = SDL_calloc(1, sizeof(*opening->cast));
    if (!opening->cast) return SDL_OutOfMemory();
    install_archive misc = {0};
    uint8_t *palette = read_misc_palette(&misc, &ui->disc, "FIGHT.PAL");
    (void)close_install_archive(&misc);
    if (!palette) return false;
    const int loaded = fdps_saf_palette_init(&opening->cast->palette, palette, VGA_PALETTE_SIZE);
    if (loaded == 0) fd_vga_core_set_palette(&opening->view, palette);
    SDL_free(palette);
    if (loaded != 0) return SDL_SetError("Invalid MISC.VFS/FIGHT.PAL for the ending cast");
    if (!load_cast_member(ui)) return false;
    if (fdps_opening_current(opening->script).scene->snapshot.header.cd_music) play_scene_track(ui, 2);
    fd_vga_core_clear(&opening->view, 0);
    opening->script_wait = (fdps_frame_wait){0};
    opening->next_tick_ns = 0;
    return true;
}

/* sub_1BA40 @0x1ba40 用 sub_14550 @0x14550 推进演员。入场用推进后的帧，其他步骤用推进前的帧。 */
static bool draw_cast_actor(original_opening *opening, int x, unsigned actor, int weight, bool *finished) {
    original_cast *cast = opening->cast;
    const fdps_saf *clip = &cast->clips[actor];
    fdps_saf_frame frame;
    if (fdps_saf_read_frame(clip, cast->frames[actor], &frame) != 0)
        return SDL_SetError("Cannot read ending cast actor frame");
    *finished = false;
    if (++cast->elapsed[actor] >= (unsigned)SDL_max(1, frame.duration_ticks)) {
        cast->elapsed[actor] = 0;
        if (++cast->frames[actor] == clip->info.entries[FDPS_SAF_FRAMES]) {
            cast->frames[actor] = 0;
            *finished = true;
        }
        if (cast->phase == CAST_ENTER && fdps_saf_read_frame(clip, cast->frames[actor], &frame) != 0)
            return SDL_SetError("Cannot advance ending cast actor frame");
    }
    uint8_t *pixels = opening->view.framebuffer;
    const fdps_saf_blit_result result = weight < 0
        ? fdps_saf_blit_frame(clip, &frame, pixels, VGA_W, VGA_H, VGA_STRIDE, VGA_W * VGA_H, x, 0, &cast->palette)
        : fdps_saf_blit_frame_mixed(clip, &frame, pixels, VGA_W, VGA_H, VGA_STRIDE, VGA_W * VGA_H,
                                   x, 0, &cast->palette, (unsigned)weight);
    return result == FDPS_SAF_BLIT_OK || SDL_SetError("Cannot draw ending cast actor");
}

static bool advance_final_cast(setup *ui) {
    original_opening *opening = ui->opening;
    original_cast *cast = opening->cast;
    if (cast->phase == CAST_NEXT) {
        ++cast->slot;
        /* sub_1BA40 @0x1bb4a 在 WIN26 片尾跳过名册槽 3。 */
        if (opening->flow == BAD_ENDING && cast->slot == 3) ++cast->slot;
        if (cast->slot > fdps_opening_current(opening->script).scene->snapshot.header.roster_count) {
            close_cast(opening);
            return start_scene_ending(ui, fdps_media_cutscene("END"));
        }
        if (!load_cast_member(ui)) return false;
    }
    const unsigned tick = cast->tick;
    const int slide = cast->phase == CAST_ENTER ? 8 - (int)tick : 0;
    uint8_t *pixels = opening->view.framebuffer;
    fd_vga_core_clear(&opening->view, 0);
    if (cast->phase != CAST_EXIT && (cast->phase != CAST_CAPTION || tick < 8)) {
        const fdps_saf *back = &cast->clips[CAST_BACK];
        fdps_saf_frame frame;
        if (fdps_saf_read_frame(back, 0, &frame) != 0) return SDL_SetError("Cannot read ending cast background");
        const fdps_saf_blit_result result = cast->phase == CAST_CAPTION
            ? fdps_saf_blit_frame_mixed(back, &frame, pixels, VGA_W, VGA_H, VGA_STRIDE, VGA_W * VGA_H,
                                       0, 0, &cast->palette, 16 - 2 * tick)
            : fdps_saf_blit_frame(back, &frame, pixels, VGA_W, VGA_H, VGA_STRIDE, VGA_W * VGA_H,
                                  0, 20 * slide, &cast->palette);
        if (result != FDPS_SAF_BLIT_OK) return SDL_SetError("Cannot draw ending cast background");
    }
    bool action_finished;
    if (!draw_cast_actor(opening, 15 * slide, cast->phase == CAST_ACT ? CAST_ACTION : CAST_STAND,
                         cast->phase == CAST_EXIT ? 16 - 2 * (int)tick : -1, &action_finished)) return false;
    if (cast->phase == CAST_CAPTION) {
        if (!fdps_opening_scene_draw_cast_caption(opening->scene, pixels)) return false;
        if (!tick) SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS cast caption slot=%u", cast->slot);
    }
    ++cast->tick;
    if ((cast->phase == CAST_ENTER && cast->tick == 9) || (cast->phase == CAST_IDLE && cast->tick == 50) ||
        (cast->phase == CAST_ACT && action_finished) || (cast->phase == CAST_CAPTION && cast->tick == 251) ||
        (cast->phase == CAST_EXIT && cast->tick == 9)) {
        ++cast->phase;
        cast->tick = 0;
    }
    /* sub_1BA40 @0x1ba40 在回扫结束后提交画面，再比较上次记录的时钟。 */
    wait_field_copy(&ui->field);
    opening->output = OPENING_OUTPUT_SCRIPT;
    return true;
}

static bool finish_opening(setup *ui) {
    if (ui->opening->flow == FIELD_EVENT || ui->opening->flow == FIELD_VICTORY_DIALOGUE ||
        ui->opening->flow == FIELD_FALL_EVENT || ui->opening->flow == FIELD_VICTORY_STORY ||
        ui->opening->flow == FIELD_ITEM_DIALOGUE || ui->opening->flow == FIELD_CHEST_DIALOGUE) {
        original_field *field = &ui->field;
        original_opening *opening = ui->opening;
        const bool victory_dialogue = opening->flow == FIELD_VICTORY_DIALOGUE;
        const bool fallen_event = opening->flow == FIELD_FALL_EVENT;
        const bool victory_story = opening->flow == FIELD_VICTORY_STORY;
        const bool story_item = opening->flow == FIELD_ITEM_DIALOGUE;
        const bool chest = opening->flow == FIELD_CHEST_DIALOGUE;
        const bool refused = opening->choice_refused;
        const Uint64 last_copy = opening->copy_ns;
        fdps_field_event_action action = opening->field_event;
        const unsigned group = action.group;
        const unsigned script = action.script;
        if (action.landing || action.turn_step) field->round->world_draw_ns = opening->copy_ns;
        const fdps_opening_view view = fdps_opening_current(opening->script);
        field->frame.camera_x = view.camera_x;
        field->frame.camera_y = view.camera_y;
        field->frame.cursor_x = view.cursor_x;
        field->frame.cursor_y = view.cursor_y;
        if (fallen_event || victory_story) {
            /* sub_1FF60 @0x1ff60 的最后一名说话者也是恢复战场、显示地形栏时的光标格。 */
            ui->session.active.snapshot.header.cursor = (fdps_saved_cell){
                (uint8_t)(view.cursor_x / FDPS_TILE_PREVIEW_SIDE), (uint8_t)(view.cursor_y / FDPS_TILE_PREVIEW_SIDE)};
        }
        if (opening->flow == FIELD_EVENT) {
            field->round->focus_x = view.cursor_x;
            field->round->focus_y = view.cursor_y;
            field->frame.mode = field->round->step == FIELD_MARCH_ACTIONS ? FDPS_FIELD_PHASE : FDPS_FIELD_PHASE_CURSOR;
        }
        sync_field_camera(ui);
        fd_vga_core_close(&field->view);
        field->view = opening->view;
        field->scene = opening->scene;
        opening->view = (fd_vga_core){0};
        opening->scene = NULL;
        close_opening(opening);
        ui->opening = NULL;
        ui->page = DESKTOP_SCENE;
        /* sub_1FF60 @0x1ff60 收框提交后返回调用者，增援、行军和回合交接没有额外等待。 */
        field->next_motion = 0;
        if (chest) {
            const bool question = !strcmp(field->chest.node->op, "question");
            return step_player_chest(ui, question ? (refused ? FD2_FLOW_NO : FD2_FLOW_YES) : FD2_FLOW_NEXT);
        }
        if (story_item) {
            const fdps_saved_unit *mover = route_mover(&ui->session);
            if (!fdps_session_commit_field_cure(&ui->session)) return false;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field story item committed");
            return finish_player_field_item(ui, mover);
        }
        if (victory_dialogue)
            return fdps_session_finish_victory_dialogue(&ui->session, action.fragment) && check_field_outcome(ui);
        if (victory_story) return continue_victory_story(ui, refused);
        if (fallen_event) return begin_field_reward(ui, SDL_GetTicks(), last_copy);
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field event dialogue finished");
        if (!fdps_session_continue_field_event(&ui->session, &action)) {
            field_round_error(ui);
            return true;
        }
        if (group)
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field event reinforcement group=%u actors=%u",
                         group, (unsigned)ui->session.active.snapshot.header.actor_count);
        if (script)
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field event script=%u finished actors=%u",
                         script, (unsigned)ui->session.active.snapshot.header.actor_count);
        if (!present_field_event(ui, view, action) && field->round->step == FIELD_PLAYER_ARRIVAL)
            return finish_player_field_landing(ui);
        return true;
    }
    if (ui->opening->flow == CHAPTER_VICTORY)
        return enter_original_village(ui, (unsigned)fdps_opening_victory_info(ui->opening->script)->next_stage);
    if (ui->opening->flow == FINAL_VICTORY || ui->opening->flow == BAD_ENDING) return start_final_cast(ui);
    if (ui->opening->flow == EPILOGUE) {
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS epilogue ICONANI.VFS/GOODEND.DAT completed");
        ui->result = DESKTOP_CLOSED;
        ui->done = true;
        return true;
    }
    const fdps_active_snapshot *snapshot = &fdps_opening_current(ui->opening->script).scene->snapshot;
    if (!original_field_stage(ui, snapshot->header.stage))
        return SDL_SetError("Stage %u: original battlefield is unavailable", snapshot->header.stage);
    fdps_session *session = &ui->session;
    if (!fdps_session_begin_active(session, snapshot)) return false;
    const fdps_resume_state *pending = fdps_resume_pending_scene(session->pending);
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS opening battle stage=%u turn=%u actors=%u cursor=(%u,%u) actors_crc=%08" PRIx32,
                 (unsigned)snapshot->header.stage, (unsigned)snapshot->header.turn, (unsigned)snapshot->header.actor_count,
                 (unsigned)snapshot->header.cursor.x, (unsigned)snapshot->header.cursor.y,
                 SDL_crc32(0, snapshot->actors, snapshot->header.actor_count * sizeof(snapshot->actors[0])));
    fd_vga_core_close(&ui->field.view);
    fdps_opening_scene_close(ui->field.scene);
    ui->field.view = ui->opening->view;
    ui->field.scene = ui->opening->scene;
    ui->opening->view = (fd_vga_core){0};
    ui->opening->scene = NULL;
    close_opening(ui->opening);
    ui->opening = NULL;
    /* sub_29220 @0x29366 在章序结束后直接进入 sub_2BAE0 的战场输入循环。
     * sub_1EB00 的玩家阶段横幅只在活动读档和回合交替时播放。 */
    if (!initialize_original_field(ui, pending, false)) return false;
    if (disc_ready_to_switch(ui)) return commit_original_field(ui, false);
    /* sub_31210 @0x31522 在章序结束后用 (stage, 0) 检盘，盘号正确才开始战场音乐和输入。 */
    ui->disc_prompt = SDL_calloc(1, sizeof(*ui->disc_prompt));
    if (!ui->disc_prompt) return SDL_OutOfMemory();
    /* 章入口先以 sub_2DA50 @0x2da50 聚焦领队，sub_20820 收框重画时保留该格光标。 */
    ui->disc_prompt->close_overlay = FDPS_RESUME_CURSOR;
    open_disc_notice(ui, SDL_GetTicksNS() + SDL_US_TO_NS(DISC_CHECK_US));
    ui->page = DESKTOP_DISC_PROMPT;
    return true;
}

/* sub_20A70 @0x20a70 和 sub_203D0 @0x203d0 在回扫等待后约 15 µs 继续绘制。
 * 进入 sub_203D0 的第一次重绘前，还需约 510 µs 保存已写入的对白位图和分配地图缓冲区。 */
static Uint64 opening_raster_start(const original_opening *opening) {
    if (!opening->copy_ns) return SDL_GetTicksNS();
    const bool first_page_draw = opening->dialogue_step == OPENING_WAIT_PAGE &&
                                 opening->dialogue_frames_left == FIELD_MESSAGE_WAIT_TICKS;
    const Uint64 ready = SDL_max(opening->copy_ns, opening->next_tick_ns);
    return world_raster_start(ready + SDL_US_TO_NS(first_page_draw ? 510u : 15u));
}

static bool draw_opening_focus(setup *ui, fdps_opening_view view, bool terrain_hud, int panel_step) {
    original_opening *opening = ui->opening;
    /* sub_2BF60 @0x2bf60 在单层和双层场景都先绘制地形，再逐槽绘制影子和单位。 */
    world_raster raster = {&ui->field, opening_raster_start(opening)};
    const unsigned clock = (unsigned)raster_tick(raster.field, raster.started);
    unsigned ready_us;
    if (opening->step.kind == FDPS_OPENING_CHAPTER) {
        if (!fdps_opening_scene_draw_map_view(opening->scene, view, clock, sample_scheduled_raster, &raster,
                                              FDPS_RESUME_CURSOR, &ready_us, opening->view.framebuffer)) return false;
    } else if (!fdps_opening_scene_draw_focus_timed(opening->scene, view, clock, terrain_hud, panel_step,
                                                    sample_scheduled_raster, &raster, opening->view.framebuffer, &ready_us))
        return false;
    if (panel_step < 0) {
        /* sub_2D7C0 @0x2da3e 连续调用 sub_2BEB0，按地图与信息栏绘制结束的时点等回扫。 */
        const unsigned compose_us = SDL_max(ready_us, raster.raster_us) + 260u;
        const Uint64 ready = raster.started + SDL_US_TO_NS(compose_us);
        opening->copy_ns = prepare_world_copy(ui, &opening->view, view.scene->snapshot.header.stage, true, ready);
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS opening world camera=(%d,%d) clock=%u palette=%u copy_us=%" PRIu64
                     " start_ns=%" PRIu64 " compose_us=%u palette_clock=%" PRIu64,
                     view.camera_x, view.camera_y, clock, ui->terrain_palette.phase,
                     SDL_NS_TO_US(opening->copy_ns - raster.started), raster.started, compose_us, ui->terrain_palette.clock);
    } else {
        /* sub_20A70 @0x20a70 保留地形色，等缩放和视口复制完成后再读取等待时钟。 */
        const Uint64 ready = raster.started + SDL_US_TO_NS(ready_us);
        opening->copy_ns = finish_world_copy(begin_field_retrace_at(&ui->field, ready));
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS dialogue panel step=%d draw=%u copy=%" PRIu64 " us",
                     panel_step, ready_us, SDL_NS_TO_US(opening->copy_ns - raster.started));
    }
    return true;
}

/* sub_203D0 @0x203d0、sub_1FF60 @0x1ff60、sub_20820 @0x20820 经同一地图绘制入口取时。 */
static bool compose_opening_dialogue(setup *ui, fdps_opening_dialogue_frame frame, uint8_t *pixels) {
    original_opening *opening = ui->opening;
    const fdps_opening_view view = fdps_opening_current(opening->script);
    world_raster raster = {&ui->field, opening_raster_start(opening)};
    const unsigned clock = (unsigned)raster_tick(&ui->field, raster.started);
    unsigned map_ready_us;
    if (!fdps_opening_scene_draw_dialogue_timed(opening->scene, view, clock, (unsigned)opening->script_wait.tick,
                                               frame, sample_scheduled_raster, &raster, &map_ready_us, pixels))
        return false;
    const Uint64 map_ready = raster.started + SDL_US_TO_NS(map_ready_us);
    if (frame == FDPS_OPENING_DIALOGUE_CLOSED) {
        /* sub_20820 @0x20854 到 @0x2092f：在首帧混色前清页、复制视口并准备对白框位图。 */
        opening->next_tick_ns = map_ready + SDL_US_TO_NS(FIELD_DIALOGUE_CLOSE_PREPARE_US);
        wait_field_until(opening->next_tick_ns);
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS dialogue close map_end_ns=%" PRIu64 " blend_ns=%" PRIu64,
                     map_ready, opening->next_tick_ns);
        return true;
    }
    /* sub_203D0 @0x2049d 合成带字对白，sub_1FF60 @0x20013 则先画空框和头像。
     * 两条路径都在合成完毕后等待回扫，再由 sub_2F2F0 复制视口。 */
    const bool blank = frame == FDPS_OPENING_DIALOGUE_BLANK;
    const unsigned stage = view.scene->snapshot.header.stage;
    /* sub_203D0 @0x2049d 至 @0x20523 的叠画计时随对白位图和 CEL 帧变化。 */
    unsigned overlay_us = blank ? FIELD_DIALOGUE_BLANK_COMPOSE_US :
                          opening->flow == FIELD_EVENT && stage == 23 ? 22760u : FIELD_DIALOGUE_COMPOSE_US;
    const bool measured_overlay = opening->flow == FINAL_VICTORY ||
        (opening->flow == EPILOGUE && stage == 64) ||
        (opening->flow == FIELD_EVENT &&
         (opening->field_event.landing || opening->field_event.code == FDPS_FIELD_EVENT_FINAL_ARRIVAL));
    if (!blank && measured_overlay &&
        !fdps_opening_scene_dialogue_overlay_us(opening->scene, (unsigned)opening->script_wait.tick, &overlay_us))
        return false;
    const Uint64 composed = map_ready + SDL_US_TO_NS(overlay_us);
    opening->copy_ns = finish_world_copy(begin_field_retrace_at(&ui->field, composed));
    if (SDL_GetLogPriority(SDL_LOG_CATEGORY_APPLICATION) <= SDL_LOG_PRIORITY_TRACE)
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS dialogue %s script=0x%zx start=%" PRIu64 " composed=%" PRIu64 " copy=%" PRIu64
                     " tick=%u used=%" PRIu64 " camera=(%d,%d) indices=%08" PRIx32,
                     blank ? "blank" : "raster", opening->step.script_offset,
                     raster.started, composed, opening->copy_ns, clock, opening->script_wait.tick,
                     view.camera_x, view.camera_y,
                     !blank && opening->flow == FIELD_EVENT ? SDL_crc32(0, pixels, VGA_W * VGA_H) : 0u);
    if (measured_overlay && stage == 22 && !blank && opening->dialogue_frames_left == FIELD_MESSAGE_WAIT_TICKS &&
        SDL_GetLogPriority(SDL_LOG_CATEGORY_APPLICATION) <= SDL_LOG_PRIORITY_TRACE)
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS opening first page indices=%08" PRIx32 " arrow=%u",
                     SDL_crc32(0, pixels, sizeof(opening->view.framebuffer)), (unsigned)(opening->script_wait.tick / 3u) & 3u);
    return true;
}

static bool draw_opening_page(setup *ui, bool *redraw) {
    original_opening *opening = ui->opening;
    *redraw = true;
    /* sub_203D0 @0x203d0 用上次提交后记录的时钟选箭头，回扫结束后提交新帧。 */
    if (!compose_opening_dialogue(ui, FDPS_OPENING_DIALOGUE_TEXT, opening->view.framebuffer)) return false;
    opening->output = OPENING_OUTPUT_SCRIPT;
    return true;
}

/* sub_17990 @0x17990 使用对白位图和两个选项，每帧提交后等待游戏时钟。 */
static bool draw_opening_choice(setup *ui, bool *redraw) {
    original_opening *opening = ui->opening;
    const fdps_opening_view view = fdps_opening_current(opening->script);
    world_raster raster = {&ui->field, opening_raster_start(opening)};
    cycle_terrain_palette(ui, &opening->view, view.scene->snapshot.header.stage, true, &raster.started);
    unsigned ready_us;
    if (!fdps_opening_scene_draw_confirmation(opening->scene, view, (unsigned)opening->script_wait.tick,
                                             opening->choice_refused, sample_scheduled_raster, &raster,
                                             opening->view.framebuffer, &ready_us)) return false;
    opening->copy_ns = finish_world_copy(begin_field_retrace_at(&ui->field, raster.started + SDL_US_TO_NS(ready_us)));
    opening->output = OPENING_OUTPUT_SCRIPT;
    *redraw = true;
    return true;
}

static bool wait_opening_page(setup *ui, bool *redraw) {
    original_opening *opening = ui->opening;
    /* sub_1FF60 @0x1ff60 直接写页中文字，随后 sub_203D0 才重绘地图与翻页箭头。 */
    const Uint64 started = opening_raster_start(opening);
    unsigned glyphs;
    if (!fdps_opening_scene_publish_page(opening->scene, opening->view.framebuffer, &glyphs)) return false;
    /* 场外说话人先在 sub_205B0 @0x20808 绘制头像，sub_20A70 @0x20c4b 返回前再画一次。
     * 事件 47 两次合计约 9.98 ms。场内镜头收尾只画一次，sub_1FD80 @0x1fd80 每字约 410 µs。 */
    unsigned portrait_us = 0;
    if (opening->dialogue.opens_panel)
        portrait_us = opening->dialogue.focus.view.scene ? 4770u : 9980u;
    opening->copy_ns = started + SDL_US_TO_NS(portrait_us + glyph_time(ui) * glyphs);
    wait_field_until(opening->copy_ns);
    opening->dialogue_step = OPENING_WAIT_PAGE;
    /* sub_203D0 @0x203d0 最多提交 100 帧，最后一帧也要等到游戏时钟完成等待。 */
    opening->dialogue_frames_left = FIELD_MESSAGE_WAIT_TICKS;
    opening->script_wait = (fdps_frame_wait){0};
    opening->output = OPENING_OUTPUT_TEXT;
    *redraw = true;
    if (opening->flow == FIELD_ITEM_DIALOGUE && !fdps_opening_scene_dialogue_has_page_break(opening->scene))
        opening->dialogue_step = OPENING_NEXT_PAGE;
    if ((opening->field_event.choice_step || opening->step.choice_portrait) &&
        !fdps_opening_scene_dialogue_has_page_break(opening->scene)) {
        opening->dialogue_step = OPENING_FIRST_CHOICE;
        opening->choice_input = (field_key_queue){0};
        opening->choice_refused = false;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS opening choice fragment=%u", (unsigned)opening->step.value);
    } else if (opening->flow == FIELD_CHEST_DIALOGUE)
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field chest dialogue fragment=%u", opening->step.value);
    else
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS opening dialogue 0x%zx palette=%u",
                     opening->step.script_offset, ui->terrain_palette.phase);
    return true;
}

static bool close_opening_dialogue_panel(setup *ui) {
    original_opening *opening = ui->opening;
    if (!compose_opening_dialogue(ui, FDPS_OPENING_DIALOGUE_CLOSED, opening->dialogue_background)) return false;
    opening->dialogue_panel = false;
    opening->dialogue_step = OPENING_SLIDE_OUT;
    opening->panel_frame = 0;
    return true;
}

/* sub_1FF60 @0x1ff60 同一说话人换页时重绘空框，切换说话人或结束片段时先收框。 */
static bool advance_opening_dialogue(setup *ui, bool *redraw, bool *finished) {
    original_opening *opening = ui->opening;
    fdps_opening_scene *scene = opening->scene;
    uint8_t *pixels = opening->view.framebuffer;
    *finished = false;
    for (;;) {
        switch (opening->dialogue_step) {
        case OPENING_NEXT_PAGE: {
            const fdps_opening_page_result page =
                fdps_opening_scene_next_page(scene, opening->script, &opening->dialogue);
            if (page == FDPS_OPENING_PAGE_ERROR) return false;
            if (page == FDPS_OPENING_PAGE_DONE) {
                if (opening->dialogue_panel) {
                    if (opening->flow == FIELD_ITEM_DIALOGUE && !fdps_session_apply_story_item(&ui->session)) return false;
                    if (!close_opening_dialogue_panel(ui)) return false;
                    break;
                }
                *finished = true;
                return true;
            }
            if (!opening->dialogue_panel && (opening->flow == FIELD_ITEM_DIALOGUE || opening->flow == FIELD_CHEST_DIALOGUE ||
                                               opening->field_event.portrait || opening->step.choice_portrait))
                opening->dialogue.opens_panel = true;
            if (!opening->dialogue.opens_panel) return wait_opening_page(ui, redraw);
            opening->dialogue_panel = true;
            opening->panel_frame = 0;
            if (opening->dialogue.focus.view.scene) {
                opening->dialogue_step = OPENING_FOCUS;
            } else {
                SDL_memcpy(opening->dialogue_background, pixels, sizeof(opening->dialogue_background));
                opening->dialogue_step = OPENING_SLIDE_IN;
            }
            break;
        }
        case OPENING_FOCUS: {
            fdps_opening_motion *focus = &opening->dialogue.focus;
            const bool moving = fdps_opening_motion_next(focus, false);
            if (!moving && opening->panel_frame == FDPS_OPENING_PANEL_STEPS)
                return wait_opening_page(ui, redraw);
            const fdps_opening_view view = moving ? focus->view : fdps_opening_current(opening->script);
            if (!moving && !opening->panel_frame) {
                opening->script_wait = (fdps_frame_wait){0};
                opening->copy_ns = 0;
            }
            *redraw = true;
            if (!draw_opening_focus(ui, view, opening->terrain_hud,
                                    moving ? -1 : (int)opening->panel_frame++)) return false;
            opening->output = moving ? OPENING_OUTPUT_WORLD : OPENING_OUTPUT_SCRIPT;
            return true;
        }
        case OPENING_SLIDE_IN: {
            if (opening->panel_frame > FDPS_MESSAGE_SLIDE_STEPS) return wait_opening_page(ui, redraw);
            const Uint64 started = opening_raster_start(opening);
            const unsigned step = opening->panel_frame++;
            if (!fdps_opening_scene_slide_message(scene, opening->dialogue_background, step, pixels))
                return false;
            if (step == FDPS_MESSAGE_SLIDE_STEPS)
                fdps_opening_scene_retain_fixed_dialogue_pages(scene, pixels, opening->dialogue_background);
            opening->copy_ns = wait_message_copy(&ui->field, started, step, true);
            opening->next_tick_ns = opening->copy_ns;
            *redraw = true;
            return true;
        }
        case OPENING_WAIT_PAGE: {
            if (opening->dialogue_frames_left && !opening->page_advance) return draw_opening_page(ui, redraw);
            opening->page_advance = false;
            const bool page_break = fdps_opening_scene_dialogue_has_page_break(scene);
            opening->dialogue_step = OPENING_NEXT_PAGE;
            if (opening->flow == FIELD_CHEST_DIALOGUE && ui->field.chest.reward.full) {
                field_chest *chest = &ui->field.chest;
                const fd2_static_flow_node *next = field_chest_next(chest, FD2_FLOW_NEXT);
                if (next && !strcmp(next->op, "chest_space")) {
                    chest->node = next;
                    chest->node = field_chest_next(chest, FD2_FLOW_NO);
                    if (!chest->node || strcmp(chest->node->op, "question"))
                        return SDL_SetError("Missing FDPSSDL chest exchange question");
                    opening->step.value = (unsigned)chest->node->args[0];
                    opening->field_event.choice_step = true;
                    if (!fdps_opening_scene_chest_dialogue(scene, opening->step.value, opening->field_event.portrait,
                                                          NULL, true)) return false;
                    break;
                }
            }
            if (page_break) {
                /* sub_1FF60 @0x1ff60 复制空框画面，再开始写入下一页。 */
                if (!compose_opening_dialogue(ui, FDPS_OPENING_DIALOGUE_BLANK, pixels)) return false;
                opening->next_tick_ns = 0;
                *redraw = true;
                return true;
            }
            if (opening->dialogue_panel && !close_opening_dialogue_panel(ui)) return false;
            break;
        }
        case OPENING_FIRST_CHOICE:
            return draw_opening_choice(ui, redraw);
        case OPENING_WAIT_CHOICE: {
            const SDL_Scancode key = take_field_key(&opening->choice_input);
            /* sub_17990 @0x17c24 接受 Enter、Space，Esc、Delete 返回取消。 */
            const bool cancel = key == SDL_SCANCODE_ESCAPE || key == SDL_SCANCODE_DELETE;
            if (cancel || key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER || key == SDL_SCANCODE_SPACE) {
                const bool refused = opening->choice_refused || cancel;
                if (opening->flow == FIELD_FALL_EVENT) ui->field.reward.fallen_refused = refused;
                else if (opening->flow == FIELD_CHEST_DIALOGUE) {
                    field_chest *chest = &ui->field.chest;
                    opening->choice_refused = refused;
                    const fd2_static_flow_node *next = field_chest_next(chest, refused ? FD2_FLOW_NO : FD2_FLOW_YES);
                    /* sub_184F0 @0x185ea 在确认后先播放开箱音，随后 @0x18634 才收框。 */
                    if (next && !strcmp(next->op, "chest_sound")) {
                        play_field_sfx(ui, "CHESS.WAV", "chest");
                        chest->node = next;
                        /* sub_184F0 @0x188b8 先等 200 ms，sub_20820 收框后才执行事件。 */
                        if (chest->reward.strategy) {
                            const fd2_static_flow_node *event = field_chest_next(chest, FD2_FLOW_NEXT);
                            if (!event || strcmp(event->op, "chest_event"))
                                return SDL_SetError("Missing FDPSSDL chest event delay");
                            opening->dialogue_step = OPENING_CHEST_HOLD;
                            opening->next_tick_ns = SDL_GetTicksNS() + SDL_MS_TO_NS((unsigned)event->args[0]);
                            return true;
                        }
                    }
                } else if (opening->flow == FIELD_VICTORY_STORY) opening->choice_refused = refused;
                else if (opening->step.choice_portrait) {
                    if (!fdps_opening_answer_room(opening->script, refused)) return false;
                } else if (!fdps_session_answer_field_landing(&opening->field_event, refused)) return false;
                if (!close_opening_dialogue_panel(ui)) return false;
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS opening choice refused=%u", (unsigned)refused);
                break;
            }
            if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT)
                opening->choice_refused = key == SDL_SCANCODE_RIGHT;
            return draw_opening_choice(ui, redraw);
        }
        case OPENING_CHEST_HOLD:
            if (!close_opening_dialogue_panel(ui)) return false;
            break;
        case OPENING_SLIDE_OUT: {
            const unsigned frame = opening->panel_frame++;
            const Uint64 started = frame ? opening_raster_start(opening) : world_raster_start(opening->next_tick_ns);
            const unsigned step = frame < FDPS_MESSAGE_SLIDE_STEPS ? FDPS_MESSAGE_SLIDE_STEPS - 1 - frame : frame;
            if (frame < FDPS_MESSAGE_SLIDE_STEPS) {
                if (!fdps_opening_scene_slide_message(scene, opening->dialogue_background, step, pixels)) return false;
            } else {
                SDL_memcpy(pixels, opening->dialogue_background, sizeof(opening->dialogue_background));
                opening->dialogue_step = OPENING_NEXT_PAGE;
            }
            /* sub_20820 @0x20820 等混色和回扫完成后才提交整页，包括最后的战场底图。 */
            opening->copy_ns = wait_message_copy(&ui->field, started, step, false);
            if (!frame)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS dialogue close first start_ns=%" PRIu64 " copy_ns=%" PRIu64,
                             started, opening->copy_ns);
            opening->next_tick_ns = opening->copy_ns;
            *redraw = true;
            return true;
        }
        }
    }
}

/* sub_1DD30 @0x1dd30 先播放经验浮字，再显示升级和习得法术。 */
static bool draw_opening_award(setup *ui, Uint64 now, bool *finished) {
    original_opening *opening = ui->opening;
    const unsigned actor = opening->step.value;
    const fdps_opening_view view = fdps_opening_current(opening->script);
    const fdps_saved_unit *unit = &view.scene->snapshot.actors[actor];
    *finished = false;
    if (fdps_opening_motion_next(&opening->field_focus, false)) {
        if (!draw_opening_focus(ui, opening->field_focus.view, false, -1)) return false;
        opening->output = OPENING_OUTPUT_WORLD;
        return true;
    }
    if (opening->award_frame == FIELD_EXPERIENCE_TICKS && !opening->award_level) {
        fdps_saved_unit before;
        const uint32_t random = ui->session.field_random_state;
        if (!fdps_opening_stage26_award(opening->script, &ui->session.field_random_state,
                                        ui->session.rule_options.level_up_growth, &before)) return false;
        if (before.level != unit->level) {
            if (!play_field_level_sample(ui, now, &opening->award_audio_until) ||
                !fdps_opening_scene_prepare_level(opening->scene, &before, unit)) return false;
            opening->award_level = true;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS stage26 level actor=%u level=%u RNG=0x%08" PRIx32,
                         actor, unit->level, random);
        } else *finished = true;
    }
    if (opening->award_level && (opening->award_ack || opening->award_frame >= FIELD_EXPERIENCE_TICKS + FIELD_LEVEL_TICKS)) {
        *finished = now >= opening->award_audio_until;
        if (!*finished) opening->next_tick_ns = SDL_MS_TO_NS(opening->award_audio_until);
        return true;
    }
    if (*finished) return true;
    if (!draw_opening_focus(ui, view, false, -1)) return false;
    uint8_t *pixels = opening->view.framebuffer;
    if (opening->award_level) {
        if (!fdps_opening_scene_draw_level(opening->scene, unit->icon_id, (unsigned)field_tick(&ui->field, now), pixels))
            return false;
    } else {
        const int x = unit->cell.x * FDPS_TILE_PREVIEW_SIDE - view.camera_x;
        const int y = unit->cell.y * FDPS_TILE_PREVIEW_SIDE - view.camera_y;
        if (!fdps_opening_scene_experience(opening->scene, x, y, stage26_bonus[BONUS_EXPERIENCE],
                                           opening->award_frame, pixels)) return false;
    }
    ++opening->award_frame;
    opening->output = OPENING_OUTPUT_WORLD;
    return true;
}

/* sub_1F340 @0x1f340 和 sub_1D6C0 @0x1d6c0 在无信息栏的地图上合成，再等下一次游戏时钟。 */
static bool draw_opening_item_effect(setup *ui, fdps_opening_view view, unsigned frame) {
    original_opening *opening = ui->opening;
    uint8_t *pixels = opening->view.framebuffer;
    const fdps_opening_step step = opening->step;
    const int x = step.cell.x * FDPS_TILE_PREVIEW_SIDE - view.camera_x;
    const int y = step.cell.y * FDPS_TILE_PREVIEW_SIDE - view.camera_y;
    world_raster raster = {&ui->field, opening_raster_start(opening)};
    unsigned ready_us;
    if (!fdps_opening_scene_draw_focus_timed(opening->scene, view, (unsigned)raster_tick(&ui->field, raster.started),
                                             false, -1, sample_scheduled_raster, &raster, pixels, &ready_us)) return false;
    if (step.kind == FDPS_OPENING_DAMAGE_NUMBER) {
        if (!fdps_opening_scene_field_number(opening->scene, x, y, step.value, 0, frame, pixels)) return false;
    } else if (!fdps_opening_scene_field_saf(opening->scene, &opening->saf, frame, x - 24, y - 30, true, pixels, NULL) ||
               !play_scene_saf_sample(ui, view.scene->snapshot.header.wave_effects, &opening->saf, frame,
                                      "MISC.VFS/BASEANI.VFS/EXPLO.SAF")) return false;
    opening->copy_ns = finish_world_copy(begin_field_retrace_at(&ui->field, raster.started + SDL_US_TO_NS(ready_us)));
    opening->output = OPENING_OUTPUT_SCRIPT;
    return true;
}

static bool advance_opening(setup *ui, Uint64 now_ns, bool *redraw) {
    original_opening *opening = ui->opening;
    *redraw = false;
    if (opening->output != OPENING_OUTPUT_IDLE || now_ns < opening->next_tick_ns) return true;
    const Uint64 wait_tick = raster_tick(&ui->field, now_ns);
    const Uint64 now = SDL_NS_TO_MS(now_ns);
    resume_frame_wait(&ui->field.world_wait, wait_tick);
    resume_frame_wait(&opening->script_wait, wait_tick);
    /* sub_37170 @0x37170 在增援后调用 sub_2DA50 聚焦单位 30，停留 12 次绘制才播放对白。 */
    if (opening->flow == FIELD_FALL_EVENT &&
        fdps_opening_focus_frame(&opening->field_focus, &opening->field_event.focus_frames)) {
        if (!draw_opening_focus(ui, opening->field_focus.view, opening->terrain_hud, -1)) return false;
        opening->output = OPENING_OUTPUT_WORLD;
        *redraw = true;
        return true;
    }
    if (opening->cast) {
        *redraw = true;
        return advance_final_cast(ui);
    }
    if (opening->flow == ENDING_PAUSE) {
        fdps_opening *script = fdps_opening_begin_epilogue(&ui->disc, fdps_opening_current(opening->script));
        if (!script) return false;
        fdps_opening_close(opening->script);
        opening->script = script;
        opening->flow = EPILOGUE;
        opening->step = (fdps_opening_step){0};
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS epilogue ICONANI.VFS/GOODEND.DAT");
    }
    for (;;) {
        switch (opening->step.kind) {
        case FDPS_OPENING_FRAME:
            /* sub_21F60 @0x220bd 在 sub_2BEB0 返回后再取色带时钟，写完 DAC 才进入下一步。 */
            if (opening->step.value == FDPS_ICON_WALK) {
                const fdps_opening_view view = fdps_opening_current(opening->script);
                if (cycle_terrain_palette(ui, &opening->view, view.scene->snapshot.header.stage, true, &opening->next_tick_ns)) {
                    opening->step = (fdps_opening_step){0};
                    *redraw = true;
                    return true;
                }
            }
            break;
        case FDPS_OPENING_DIALOGUE: {
            bool finished;
            if (!advance_opening_dialogue(ui, redraw, &finished)) return false;
            if (!finished) return true;
            break;
        }
        case FDPS_OPENING_ANIMATION: {
            bool playing;
            if (!advance_opening_clip(ui, &playing)) return false;
            if (playing) {
                *redraw = true;
                return true;
            }
            break;
        }
        case FDPS_OPENING_EXPLOSION:
            if (opening->frame_index < opening->saf.info.entries[FDPS_SAF_FRAMES]) {
                *redraw = true;
                return draw_opening_item_effect(ui, fdps_opening_current(opening->script), opening->frame_index++);
            }
            break;
        case FDPS_OPENING_AWARD: {
            bool finished;
            if (!draw_opening_award(ui, now, &finished)) return false;
            if (finished) break;
            *redraw = opening->output != OPENING_OUTPUT_IDLE;
            return true;
        }
        case FDPS_OPENING_CHAPTER:
            if (now < opening->chapter_deadline_ms) {
                Uint64 elapsed = CHAPTER_MS - (opening->chapter_deadline_ms - now);
                unsigned darkness = elapsed < CHAPTER_FADE_IN_MS ? 64 - (unsigned)(elapsed / 80) * 4 :
                    elapsed < CHAPTER_FADE_IN_MS + CHAPTER_HOLD_MS ? 0 :
                    4 * (1 + (unsigned)((elapsed - CHAPTER_FADE_IN_MS - CHAPTER_HOLD_MS) / 80));
                opening->next_tick_ns = SDL_MS_TO_NS(SDL_min(now + GAME_TICK_MS, opening->chapter_deadline_ms));
                *redraw = true;
                return fd_vga_core_palette_subtract(&opening->view, 0, 255, (int32_t)darkness) == 0;
            }
            if (opening->chapter_deadline_ms) {
                /* sub_20C60 @0x20e3f 清空章卡显存并恢复调色板，再由 sub_2DA50 @0x2da50 聚焦领队。 */
                const fdps_opening_view view = fdps_opening_current(opening->script);
                SDL_zero(opening->view.framebuffer);
                fd_vga_core_set_palette(&opening->view, view.scene->palette);
                fdps_saved_cell focus;
                if (!fdps_opening_chapter_focus(&view.scene->snapshot, &focus)) return false;
                opening->field_focus = fdps_opening_focus_path(view, focus);
                opening->chapter_deadline_ms = 0;
            }
            /* sub_21650 恢复光标显示。sub_2D7C0 @0x2da3e 逐步提交，仅当光标已经在领队格时保留黑底。 */
            if (fdps_opening_motion_next(&opening->field_focus, true)) {
                if (!draw_opening_focus(ui, opening->field_focus.view, false, -1)) return false;
                opening->output = OPENING_OUTPUT_WORLD;
                *redraw = true;
                return true;
            }
            break;
        default:
            break;
        }
        const bool final_victory_fade = opening->flow == FINAL_VICTORY &&
                                        opening->step.kind == FDPS_OPENING_PALETTE && opening->step.script_offset == 0;
        if (!fdps_opening_next(opening->script, &opening->step)) return false;
        /* WIN29 首次淡出结束后换曲并调整单位，实测约 352 µs 后起笔。地图取时已计入 15 µs。 */
        if (final_victory_fade && opening->step.kind != FDPS_OPENING_PALETTE)
            opening->next_tick_ns += SDL_US_TO_NS(337);
        fdps_opening_view view = fdps_opening_current(opening->script);
        switch (opening->step.kind) {
        case FDPS_OPENING_FRAME: {
            /* sub_21650 @0x21650 隐藏光标。sub_21E30 的平移保留地形栏，其余地图指令关闭它。 */
            const bool terrain_hud = opening->step.value == FDPS_ICON_PAN && opening->terrain_hud;
            if (opening->step.value == FDPS_ICON_AI_ACTION && !opening->step.frame)
                fdps_opening_scene_begin_range(opening->scene);
            if (!draw_opening_focus(ui, view, terrain_hud, -1)) return false;
            opening->output = OPENING_OUTPUT_WORLD;
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS opening map 0x%zx clock=%" PRIu64 " palette=%u",
                         opening->step.script_offset, wait_tick, ui->terrain_palette.phase);
            *redraw = true;
            return true;
        }
        case FDPS_OPENING_PALETTE: {
            const bool timed = opening->flow == FINAL_VICTORY && opening->step.script_offset == 0;
            if (timed) {
                /* WIN29 的 sub_22410 先等回扫，sub_22F40 写完 DAC 后再执行原版校准的 __delay。 */
                const Uint64 started = opening->next_tick_ns;
                const Uint64 end = begin_field_retrace_at(&ui->field, started);
                const Uint64 dac = SDL_max(started, end - field_retrace_duration_ns);
                opening->copy_ns = dac + SDL_US_TO_NS(1745);
                wait_field_until(opening->copy_ns);
                opening->next_tick_ns = opening->copy_ns + (Uint64)opening->step.wait_ms * 985400u;
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS opening fade 0x%zx level=%u dac_ns=%" PRIu64 " ready_ns=%" PRIu64,
                             opening->step.script_offset, opening->step.value, dac, opening->next_tick_ns);
            } else {
                wait_field_retrace(&ui->field);
            }
            if (fd_vga_core_palette_subtract(&opening->view, 0, 255, (int32_t)opening->step.value) != 0) return false;
            if (!timed) opening->next_tick_ns = SDL_GetTicksNS() + SDL_MS_TO_NS(opening->step.wait_ms);
            *redraw = true;
            return true;
        }
        case FDPS_OPENING_BRIGHTEN:
            if (fd_vga_core_palette_add(&opening->view, 0, 255, (int32_t)opening->step.value) != 0) return false;
            *redraw = true;
            if (opening->step.wait_ms) {
                opening->next_tick_ns = SDL_GetTicksNS() + SDL_MS_TO_NS(opening->step.wait_ms);
                return true;
            }
            break;
        case FDPS_OPENING_DELAY:
            opening->next_tick_ns = SDL_GetTicksNS() + SDL_MS_TO_NS(opening->step.wait_ms);
            return true;
        case FDPS_OPENING_ITEM:
            if (!fdps_opening_resolve_item(opening->script, &ui->session)) return false;
            break;
        case FDPS_OPENING_DAMAGE_NUMBER:
            if (!opening->step.frame) opening->script_wait = (fdps_frame_wait){0};
            *redraw = true;
            return draw_opening_item_effect(ui, view, opening->step.frame);
        case FDPS_OPENING_EXPLOSION:
            SDL_free(opening->clip);
            opening->clip = NULL;
            if (!read_fall_clip(ui, &opening->saf, &opening->clip)) return false;
            opening->frame_index = 0;
            opening->script_wait = (fdps_frame_wait){0};
            break;
        case FDPS_OPENING_DIALOGUE:
            if (opening->flow == FIELD_CHEST_DIALOGUE) {
                const field_chest *chest = &ui->field.chest;
                const fdps_text_values values = {
                    .common = {{.fragment = chest->reward.funds ? 0 : 201u + (unsigned)chest->reward.value,
                                .present = !chest->reward.funds},
                               {.fragment = 201u + chest->discarded, .present = chest->node->args[1] == 2}},
                    .decimal_glyphs = &decimal_glyphs, .number = chest->reward.value
                };
                if (!fdps_opening_scene_chest_dialogue(opening->scene, opening->step.value, opening->field_event.portrait,
                                                      &values, false)) return false;
                opening->dialogue_step = OPENING_NEXT_PAGE;
                opening->dialogue_panel = false;
                break;
            }
            if (opening->flow == FIELD_ITEM_DIALOGUE) {
                if (!fdps_opening_scene_item_dialogue(opening->scene, opening->step.value, opening->field_event.portrait))
                    return false;
                opening->dialogue_step = OPENING_NEXT_PAGE;
                opening->dialogue_panel = false;
                break;
            }
            if (!fdps_opening_scene_dialogue(opening->scene, view.scene->snapshot.header.stage, opening->step.value))
                return false;
            if (opening->step.choice_portrait)
                fdps_opening_scene_dialogue_context(opening->scene, (uint8_t)opening->step.choice_portrait, false);
            else if (opening->field_event.landing || opening->flow == FIELD_FALL_EVENT || opening->flow == FIELD_VICTORY_STORY)
                fdps_opening_scene_dialogue_context(opening->scene, opening->field_event.portrait,
                                                    opening->field_event.show_cursor);
            else if (opening->flow == FIELD_VICTORY_DIALOGUE)
                fdps_opening_scene_dialogue_context(opening->scene, 0, true);
            opening->dialogue_step = OPENING_NEXT_PAGE;
            opening->dialogue_panel = false;
            break;
        case FDPS_OPENING_MUSIC:
            if (opening->step.value == UINT8_MAX) stop_desktop_music(ui);
            else if (view.scene->snapshot.header.cd_music)
                play_scene_track(ui, opening->step.value + 1);
            break;
        case FDPS_OPENING_ANIMATION:
            if (!open_cue_clip(ui, false, opening->step.value)) return false;
            opening->copy_ns = 0;
            opening->script_wait = (fdps_frame_wait){0};
            break;
        case FDPS_OPENING_AWARD:
            opening->award_frame = 0;
            opening->award_level = opening->award_ack = false;
            fdps_opening_focus(opening->script, view.scene->snapshot.actors[opening->step.value].cell,
                               &opening->field_focus);
            break;
        case FDPS_OPENING_CHAPTER:
            if (!open_cue_clip(ui, true, opening->step.value) ||
                !fdps_opening_scene_chapter(opening->scene, &opening->saf, opening->step.value, opening->view.framebuffer))
                return false;
            fd_vga_core_set_palette(&opening->view, opening->chapter_palette);
            opening->chapter_deadline_ms = now + CHAPTER_MS;
            break;
        case FDPS_OPENING_FINISHED:
            *redraw = true;
            return finish_opening(ui);
        }
    }
}

static void choose_menu_action(setup *ui) {
    if (!menu_enabled(ui, ui->selected)) return;
    const desktop_result actions[MENU_COUNT] = {
        [MENU_INTRO] = DESKTOP_PLAY_INTRO, [MENU_PATHS] = DESKTOP_OPEN_PATHS, [MENU_EXIT] = DESKTOP_CLOSED};
    ui->result = actions[ui->selected];
    ui->done = true;
}

static bool original_title_event(setup *ui, const SDL_Event *event) {
    original_title *title = ui->title;
    if (title->fading || !fd_input_key_pressed(event)) return false;
    unsigned row = title->loop->selected;
    switch (event->key.scancode) {
    case SDL_SCANCODE_UP: title->loop->selected = (row + TITLE_ROWS - 1) % TITLE_ROWS; return true;
    case SDL_SCANCODE_DOWN: title->loop->selected = (row + 1) % TITLE_ROWS; return true;
    case SDL_SCANCODE_F5:
        ui->result = DESKTOP_OPEN_PATHS;
        ui->finish_key = SDL_SCANCODE_F5;
        return false;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
    case SDL_SCANCODE_SPACE:
        if (!title->saved && (row == TITLE_LOAD || row == TITLE_CONTINUE)) return false;
        title->fade_started = SDL_GetTicks();
        title->fading = true;
        return true;
    default: return false;
    }
}

/* sub_2A2B0 @0x2a929 在待机 1750 拍后先演示战斗，返回后才轮换片头。 */
static bool start_title_demo(setup *ui, Uint64 now) {
    fdps_demo demo;
    if (!fdps_opening_prepare_demo(&ui->disc, &ui->session.active, &demo) ||
        !original_field_stage(ui, ui->session.active.snapshot.header.stage) ||
        !initialize_original_field(ui, &ui->session.active, false) ||
        !begin_field_round(ui, now, SDL_MS_TO_NS(now)) || ui->field.round->failed) return false;
    ui->field.round->demo = demo;
    ui->field.round->step = FIELD_ALLY_ACTIONS;
    ui->field.frame.mode = FDPS_FIELD_PHASE;
    ui->page = DESKTOP_SCENE;
    return true;
}

static bool poll_original_title(setup *ui) {
    if (ui->page != DESKTOP_TITLE || ui->finish_key != SDL_SCANCODE_UNKNOWN) return false;
    original_title *title = ui->title;
    Uint64 now = SDL_GetTicks();
    if (!title->fading) {
        if (now < title->deadline) return false;
        title->fade_started = now;
        title->fading = true;
        title->timed_out = true;
    }
    unsigned step = (unsigned)((now - title->fade_started) / GAME_TICK_MS);
    if (step < TITLE_FADE_FRAMES) {
        if (step == title->fade_step) return false;
        title->fade_step = step;
        return true;
    }
    /* sub_2A2B0 @0x2a2b0 在分派标题菜单项前清空显存。 */
    if (title->fade_step != TITLE_FADE_FRAMES) {
        title->fade_step = TITLE_FADE_FRAMES;
        title->deadline = now + GAME_TICK_MS;
        return true;
    }
    if (now < title->deadline) return false;
    if (title->timed_out) {
        if (!start_title_demo(ui, now)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "FDPS title demonstration: %s", SDL_GetError());
            ui->result = DESKTOP_ATTRACT;
            ui->done = true;
        }
    } else {
        switch (title->loop->selected) {
        case TITLE_NEW_GAME:
            if (!start_opening(ui)) {
                ui->result = DESKTOP_ERROR;
                ui->done = true;
            }
            break;
        case TITLE_LOAD:
        case TITLE_CONTINUE: {
            const bool resume = title->loop->selected == TITLE_CONTINUE;
            if (!(resume ? prepare_original_resume(ui) : open_title_slots(ui))) {
                char error[256];
                SDL_strlcpy(error, SDL_GetError(), sizeof(error));
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", error);
                enter_original_title(ui);
                SDL_SetWindowTitle(ui->window, error);
            } else if (resume && !resume_original_field(ui)) {
                ui->result = DESKTOP_ERROR;
                ui->done = true;
            }
            break;
        }
        case TITLE_EXIT:
            ui->result = DESKTOP_CLOSED;
            ui->done = true;
            break;
        }
    }
    return true;
}

static void move_menu_selection(setup *ui, int direction, bool wrap) {
    int item = ui->selected;
    do {
        item += direction;
        if (wrap) item = (item + MENU_COUNT) % MENU_COUNT;
        else if (item < 0 || item >= MENU_COUNT) return;
    } while (!menu_enabled(ui, item));
    ui->selected = item;
}

static bool menu_event(setup *ui, const SDL_Event *event) {
    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT) {
        float x = event->button.x, y = event->button.y;
        if (x < 28 || x >= 28 + MENU_WIDTH) return false;
        for (int i = 0; i < MENU_COUNT; ++i) {
            if (!menu_enabled(ui, i)) continue;
            int top = menu_row(i);
            if (y < top || y >= top + 28) continue;
            ui->selected = i;
            choose_menu_action(ui);
            return true;
        }
    }
    if (!fd_input_key_pressed(event)) return false;
    switch (event->key.scancode) {
    case SDL_SCANCODE_ESCAPE: ui->done = true; break;
    case SDL_SCANCODE_UP:
    case SDL_SCANCODE_LEFT: move_menu_selection(ui, -1, false); break;
    case SDL_SCANCODE_DOWN:
    case SDL_SCANCODE_RIGHT: move_menu_selection(ui, 1, false); break;
    case SDL_SCANCODE_TAB: move_menu_selection(ui, event->key.mod & SDL_KMOD_SHIFT ? -1 : 1, true); break;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER: choose_menu_action(ui); break;
    default: return false;
    }
    return true;
}

static bool reset_scene_textures(setup *ui) {
    SDL_DestroyTexture(ui->font);
    ui->font = fd_setup_font(ui->renderer);
    if (!ui->font) return false;
    if (ui->ending) {
        SDL_DestroyTexture(ui->ending->texture);
        ui->ending->texture = NULL;
    }
    fd_vga_core *views[] = {ui->title ? &ui->title->view : NULL, ui->opening ? &ui->opening->view : NULL,
                            ui->village ? &ui->village->view : NULL, ui->field.scene ? &ui->field.view : NULL,
                            ui->ending ? &ui->ending->view : NULL};
    for (size_t i = 0; i < SDL_arraysize(views); ++i)
        if (views[i] && views[i]->renderer && !fd_vga_core_reset_texture(views[i], pixel_filter(ui->settings)))
            return false;
    scene_phase *phase = ui->phase;
    if (phase && phase->texture) {
        SDL_DestroyTexture(phase->texture);
        phase->texture = create_scene_texture(ui, SDL_TEXTUREACCESS_STREAMING, VGA_W, VGA_H);
        if (!phase->texture || !upload_indexed_texture(phase->texture, phase->pixels, phase->colors, VGA_W, VGA_H))
            return false;
    }
    return true;
}

static bool handle_event(setup *ui, SDL_Event *event) {
    if (!fd_input_event_for_window(event, SDL_GetWindowID(ui->window))) return false;
    if (fd_input_window_close(event)) {
        ui->result = DESKTOP_CLOSED;
        ui->done = true;
        return false;
    }
    if (ui->finish_key != SDL_SCANCODE_UNKNOWN) {
        if ((event->type == SDL_EVENT_KEY_UP && event->key.scancode == ui->finish_key) ||
            event->type == SDL_EVENT_WINDOW_FOCUS_LOST ||
            event->type == SDL_EVENT_GAMEPAD_REMOVED) ui->done = true;
        return false;
    }
    if (event->type == SDL_EVENT_RENDER_DEVICE_RESET) {
        if (!reset_scene_textures(ui)) {
            ui->result = DESKTOP_ERROR;
            ui->done = true;
        }
        return true;
    }
    if (fd_input_window_redraw(event)) return true;
    if (ui->picker) return false;
    if (ui->field.round && ui->field.round->demo.passes) {
        if (fd_input_key_pressed(event)) ui->field.round->demo.skip = true;
        return false;
    }
    if (ui->disc_prompt) {
        if (ui->disc_prompt->step != DISC_PROMPT_WAIT || !fd_input_key_pressed(event)) return false;
        if (event->key.scancode == SDL_SCANCODE_F5) return choose_disc_directory(ui);
        if (!fdps_opening_scene_disc_notice(ui->field.scene, ui->session.target_disc, true, ui->field.view.framebuffer)) {
            ui->result = DESKTOP_ERROR;
            ui->done = true;
            return false;
        }
        ui->disc_prompt->step = DISC_PROMPT_ACK;
        return true;
    }
    if (ui->page == DESKTOP_TITLE) return original_title_event(ui, event);
    if (ui->village) return village_event(ui, event);
    if (ui->page == DESKTOP_OPENING) {
        original_opening *opening = ui->opening;
        if (opening->step.kind == FDPS_OPENING_AWARD && opening->award_level && fd_input_key_pressed(event))
            opening->award_ack = true;
        if (opening->step.kind == FDPS_OPENING_DIALOGUE && fd_input_key_pressed(event)) {
            if (opening->dialogue_step == OPENING_WAIT_PAGE) opening->page_advance = true;
            else if (opening->dialogue_step == OPENING_FIRST_CHOICE || opening->dialogue_step == OPENING_WAIT_CHOICE)
                push_field_key(&opening->choice_input, event->key.scancode);
        }
        return false;
    }
    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
        !SDL_ConvertEventToRenderCoordinates(ui->renderer, event)) return false;
    if (ui->page == DESKTOP_ENDING) {
        if (!fd_input_key_pressed(event)) return false;
        finish_ending(ui);
        return true;
    }
    if (ui->page == DESKTOP_MENU) return menu_event(ui, event);
    if (ui->page == DESKTOP_SCENE) return scene_event(ui, event);
    return ui->page == DESKTOP_CD_PREVIEW && cd_event(ui, event);
}

static bool dispatch_event(setup *ui, SDL_Event *event, bool opens_another_window) {
    /* sub_56837 @0x56851 记录最新扫描码，sub_56799 @0x56799 供行走时读取。
     * 只跟踪映射后的实际输入，不能让旧方向键的定时重复覆盖快进键。 */
    if (event->type == SDL_EVENT_KEY_DOWN && ui->page == DESKTOP_SCENE) {
        const SDL_Scancode key = event->key.scancode;
        ui->field.walk_key = key == SDL_SCANCODE_1 || key == SDL_SCANCODE_2 ? key : SDL_SCANCODE_UNKNOWN;
    } else if (event->type == SDL_EVENT_KEY_UP || event->type == SDL_EVENT_WINDOW_FOCUS_LOST ||
               event->type == SDL_EVENT_WILL_ENTER_BACKGROUND || event->type == SDL_EVENT_GAMEPAD_REMOVED)
        ui->field.walk_key = SDL_SCANCODE_UNKNOWN;
    bool redraw = handle_event(ui, event);
    if (opens_another_window && ui->done && ui->result != DESKTOP_CLOSED && event->type == SDL_EVENT_KEY_DOWN) {
        /* 让旧窗口收到松键，再把输入交给下一页。 */
        ui->finish_key = event->key.scancode;
        ui->done = false;
    }
    return redraw;
}

static bool dispatch_input(setup *ui, const SDL_Event *event, bool menu) {
    SDL_Event mapped[2];
    const int count = fdps_input_translate(&ui->input, event, mapped);
    if (ui->page == DESKTOP_TITLE && count == 2 && event->type == SDL_EVENT_FINGER_UP) {
        if (mapped[0].key.scancode == SDL_SCANCODE_RETURN) {
            SDL_Event tap = *event;
            if (ui->title->fading || !SDL_ConvertEventToRenderCoordinates(ui->renderer, &tap)) return false;
            const float y = tap.tfinger.y * VGA_H / logical_height(ui->settings);
            if (tap.tfinger.x < TITLE_X || tap.tfinger.x >= TITLE_X + ui->title->choices.info.width ||
                y < TITLE_Y || y >= TITLE_Y + TITLE_ROWS * TITLE_STEP) return false;
            unsigned row = (unsigned)(y - TITLE_Y) / TITLE_STEP;
            if (!ui->title->saved && (row == TITLE_LOAD || row == TITLE_CONTINUE)) return false;
            ui->title->loop->selected = row;
        } else if (mapped[0].key.scancode == SDL_SCANCODE_ESCAPE) {
            mapped[0].key.scancode = mapped[1].key.scancode = SDL_SCANCODE_F5;
        }
    }
    bool redraw = false;
    for (int i = 0; i < count && !ui->done; ++i) redraw |= dispatch_event(ui, &mapped[i], menu);
    return redraw;
}

static fd2_audio *open_preview_audio(const fd2_output_policy *policy, const fdps_settings *settings) {
    if (!SDL_WasInit(SDL_INIT_AUDIO)) (void)SDL_InitSubSystem(SDL_INIT_AUDIO);
    const fd_audio_config playback = {.open_device = 1, .allow_null = 1};
    const fd_audio_output output = {
        .environment_prefix = fdps_game_profile.environment_prefix, .volume = settings->volume,
        .mute = settings->mute, .device = settings->device, .capture_policy = policy
    };
    return fd_audio_create_with_output(&playback, &output);
}

static bool ensure_desktop_audio(setup *ui) {
    ui->cd.disc = &ui->disc;
    if (ui->cd.audio) return true;
    if (fd2_bios_clock_init() != 0) return SDL_SetError("Cannot initialize the audio clock");
    const char *read_only[] = {ui->disc.roots[1], ui->disc.roots[2],
                              fdps_disc_directory(&ui->disc, 1), fdps_disc_directory(&ui->disc, 2)};
    const fd2_output_policy policy = fd_game_output_policy(&fdps_game_profile, ui->disc.roots[0],
                                                           read_only, SDL_arraysize(read_only));
    ui->cd.audio = open_preview_audio(&policy, ui->settings);
    return ui->cd.audio != NULL;
}

static bool ensure_video(void) {
    return SDL_WasInit(SDL_INIT_VIDEO) || SDL_Init(SDL_INIT_VIDEO);
}

/* 游戏画面用 GLSL 输出，状态页在同一窗口使用 SDL renderer。 */
static bool open_display(const fdps_settings *settings, const char *title, bool native,
                         SDL_Window **window, SDL_Renderer **renderer, fd2_glsl **shader) {
    if (!ensure_video()) return false;
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN |
                            (settings->fullscreen ? SDL_WINDOW_FULLSCREEN : 0);
#ifdef SDL_PLATFORM_ANDROID
    /* 横屏 Surface 的尺寸由系统管理，切换到原版分辨率只调整逻辑画面。 */
    flags |= SDL_WINDOW_FULLSCREEN;
#endif
    int height = logical_height(settings);
    SDL_RendererLogicalPresentation mode = scale_mode(settings);
#ifdef FD2_DESKTOP_GLSL
    if (*settings->shader) {
        bool linear = fd_display_shader_linear(settings->filter, settings->shader);
        *shader = fd2_glsl_open(window, title, settings->shader, settings->window_scale, height, linear, flags, mode);
        if (!*shader)
            SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "GLSL shader '%s': %s; using SDL renderer",
                        settings->shader, SDL_GetError());
        else if (native) return true;
        else {
            *renderer = SDL_CreateRenderer(*window, "opengl");
            if (!*renderer) {
                SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "Cannot open SDL menu renderer: %s; using SDL renderer",
                            SDL_GetError());
                fd2_glsl_close(*shader);
                SDL_DestroyWindow(*window);
                *shader = NULL;
                *window = NULL;
            }
        }
    }
#endif
    const int w = native ? VGA_W : WIDTH, h = native ? height : HEIGHT;
    const int scale = native ? settings->window_scale : 1;
    if (!*window) *window = SDL_CreateWindow(title, w * scale, h * scale, flags);
    if (!*window) return false;
    if (*shader && !settings->fullscreen && !SDL_SetWindowSize(*window, w, h)) return false;
    if (!*renderer && *settings->renderer) {
        *renderer = SDL_CreateRenderer(*window, settings->renderer);
        if (!*renderer)
            SDL_LogWarn(SDL_LOG_CATEGORY_RENDER, "Renderer '%s': %s; trying default",
                        settings->renderer, SDL_GetError());
    }
    if (!*renderer) *renderer = SDL_CreateRenderer(*window, NULL);
    return *renderer && SDL_SetRenderLogicalPresentation(*renderer, w, h,
            native ? mode : SDL_LOGICAL_PRESENTATION_LETTERBOX);
}

static void close_display(SDL_Window *window, SDL_Renderer *renderer, fd2_glsl *shader) {
    SDL_DestroyRenderer(renderer);
#ifdef FD2_DESKTOP_GLSL
    fd2_glsl_close(shader);
#else
    (void)shader;
#endif
    SDL_DestroyWindow(window);
}

static bool read_media_paths(fdps_paths *paths, const fd_config_file *config, const char *game_dir) {
    return fdps_paths_read(paths, config->source) &&
        (!game_dir || fdps_paths_set_directory(paths, FDPS_HDD_PATH, game_dir));
}

static bool draw_battle_saf(fd_vga_core *view, const fdps_saf *saf,
                            const fdps_saf_frame *frame, const fdps_saf_palette *palette) {
    fd_vga_core_clear(view, 0);
    if (fdps_saf_blit_frame(saf, frame, view->framebuffer, VGA_W, VGA_H, VGA_STRIDE,
                            sizeof(view->framebuffer), 0, 0, palette) != FDPS_SAF_BLIT_OK)
        return SDL_SetError("Cannot compose battle SAF frame");
    fd_vga_core_upload(view);
    return fd_vga_core_output_error(view) == 0;
}

static bool play_battle_saf(const fdps_saf *clips, size_t count, const uint8_t *rgb, const fdps_saf_palette *palette,
                            const fd2_output_policy *policy, const fdps_settings *settings) {
    const char ready_title[] = "FDPS-SDL SAF - Enter to play, Esc to close";
    SDL_Window *window = NULL;
    SDL_Renderer *renderer = NULL;
    fd_vga_core view = {0};
    fd2_glsl *shader = NULL;
    fdps_input input = {0};
    fdps_saf_playback playback = {0};
    fd2_audio *audio = NULL;
    bool ok = false, finished = false;
    fdps_saf_frame frame;
    const fdps_saf *visible = clips;
    if (fdps_saf_read_frame(clips, 0, &frame) != 0 ||
        !open_display(settings, ready_title, true, &window, &renderer, &shader) ||
        fd_vga_core_init(&view, renderer, shader, pixel_filter(settings)) != 0) goto done;
    if (fd2_bios_clock_init() != 0 || !(audio = open_preview_audio(policy, settings))) goto done;
    fd_vga_core_set_palette(&view, rgb);
    if (!SDL_ShowWindow(window) || !draw_battle_saf(&view, visible, &frame, palette)) goto done;
    fdps_input_open(&input, window, settings);

    for (;;) {
        bool redraw = false;
        SDL_Event raw;
        if (SDL_WaitEventTimeout(&raw, 8)) do {
            SDL_Event mapped[2];
            int event_count = fdps_input_translate(&input, &raw, mapped);
            for (int i = 0; i < event_count; ++i) {
                SDL_Event event = mapped[i];
                if (fd_input_window_close(&event)) goto closed;
                redraw |= fd_input_window_redraw(&event);
                if (event.type == SDL_EVENT_RENDER_DEVICE_RESET) {
                    if (!fd_vga_core_reset_texture(&view, pixel_filter(settings))) goto done;
                    redraw = true;
                }
                if (!fd_input_key_pressed(&event)) continue;
                if (event.key.scancode == SDL_SCANCODE_ESCAPE) goto closed;
                if (!playback.sfx.audio && !finished && (event.key.scancode == SDL_SCANCODE_RETURN ||
                                                        event.key.scancode == SDL_SCANCODE_KP_ENTER)) {
                    if (!fdps_saf_playback_start(&playback, audio, clips, count, DESKTOP_SAF_FPS, 1.0f, &frame) ||
                        !SDL_SetWindowTitle(window, "FDPS-SDL SAF - Esc to skip")) goto done;
                    redraw = true;
                }
            }
        } while (SDL_PollEvent(&raw));
        if (playback.sfx.audio) {
            fdps_saf_playback_result step = fdps_saf_playback_poll(&playback, &frame);
            if (step == FDPS_SAF_PLAYBACK_ERROR) goto done;
            if (step == FDPS_SAF_PLAYBACK_FRAME) {
                visible = playback.sfx.saf;
                redraw = true;
            }
            if (step == FDPS_SAF_PLAYBACK_FINISHED) {
                finished = true;
                if (!SDL_SetWindowTitle(window, "FDPS-SDL SAF - Finished, Esc to close")) goto done;
            }
        } else if (fd2_audio_sync(audio) != 0) {
            SDL_SetError("Cannot advance the SAF playback clock");
            goto done;
        }
        if (redraw && !draw_battle_saf(&view, visible, &frame, palette)) goto done;
    }

closed:
    ok = true;
done:
    if (!fdps_saf_playback_close(&playback)) ok = false;
    fd2_audio_destroy(audio);
    fd_vga_core_close(&view);
    fdps_input_close(&input);
    close_display(window, renderer, shader);
    return ok;
}

static bool preview_battle_saf(const fdps_settings *settings, char **names, size_t count) {
    const fdps_paths *paths = &settings->paths;
    enum { ACTIONS, EFFECTS, MISC, BANKS };
    const char *const archive_names[BANKS] = {"FIGACT.VFS", "FIGHT.VFS", "MISC.VFS"};
    install_archive archives[BANKS] = {0};
    fdps_disc disc = {0};
    fdps_saf *clips = SDL_calloc(count, sizeof(*clips));
    uint8_t **bytes = SDL_calloc(count, sizeof(*bytes));
    uint8_t *rgb = NULL;
    bool ok = false;
    if (!clips || !bytes) goto done;
    if (fdps_disc_init(&disc, paths->game_dir, paths->cd1_dir, paths->cd2_dir) != 0) {
        SDL_SetError("Cannot initialize SAF installation paths");
        goto done;
    }
    for (size_t i = 0; i < count; ++i) {
        const char *entry_name = SDL_strchr(names[i], '/');
        if (!entry_name || entry_name == names[i]) {
            SDL_SetError("Expected FIGACT.VFS/ENTRY or FIGHT.VFS/ENTRY: %s", names[i]);
            goto done;
        }
        size_t prefix = (size_t)(entry_name - names[i]);
        unsigned bank = ACTIONS;
        for (; bank < MISC; ++bank)
            if (prefix == SDL_strlen(archive_names[bank]) && !SDL_strncasecmp(names[i], archive_names[bank], prefix))
                break;
        if (bank == MISC) {
            SDL_SetError("Unknown battle SAF archive: %s", names[i]);
            goto done;
        }
        install_archive *archive = &archives[bank];
        if (!open_install_archive(archive, &disc, archive_names[bank])) goto done;
        const fdps_vfs_entry *entry = fdps_vfs_find(&archive->entries, entry_name + 1);
        bytes[i] = read_archive_entry(archive->file, entry);
        if (!bytes[i] || fdps_saf_open(&clips[i], bytes[i], entry->size) != 0 ||
            !clips[i].info.entries[FDPS_SAF_FRAMES]) {
            SDL_SetError("Missing or invalid battle SAF: %s", names[i]);
            goto done;
        }
    }
    rgb = read_misc_palette(&archives[MISC], &disc, "FIGHT.PAL");
    if (!rgb) goto done;
    fdps_saf_palette palette;
    if (fdps_saf_palette_init(&palette, rgb, FD2_PALETTE_SIZE) != 0) {
        SDL_SetError("Missing or invalid FIGHT.PAL in MISC.VFS");
        goto done;
    }
    const char *read_only[2 + BANKS] = {disc.roots[1], disc.roots[2]};
    size_t root_count = 2;
    for (unsigned bank = 0; bank < BANKS; ++bank)
        if (archives[bank].file) read_only[root_count++] = archives[bank].root;
    const fd2_output_policy policy = fd_game_output_policy(&fdps_game_profile, disc.roots[0],
                                                           read_only, root_count);
    ok = play_battle_saf(clips, count, rgb, &palette, &policy, settings);

done:
    if (bytes)
        for (size_t i = 0; i < count; ++i) SDL_free(bytes[i]);
    SDL_free(bytes);
    SDL_free(clips);
    SDL_free(rgb);
    for (unsigned bank = 0; bank < BANKS; ++bank) close_install_archive(&archives[bank]);
    fdps_disc_close(&disc);
    return ok;
}

static void play_menu_music(setup *ui) {
    /* FDPS.EXE 在首段影片后调用 sub_30BF0(1)（LE VA 0x30bf0），
     * sub_3C0C8（LE VA 0x3c0c8）查询物理轨 02。 */
    if (fdps_cd_audio_mount(&ui->cd, ui->menu_disc) != FDPS_DISC_OK) {
        message(ui, "无法挂载光盘", "無法掛載光碟");
        return;
    }
    fdps_cd_result status = fdps_cd_audio_play(&ui->cd, 2, 1);
    if (status == FDPS_CD_SILENT) message(ui, "音轨缺失或无效", "音軌缺少或無效");
    else if (status != FDPS_CD_PLAYED) message(ui, "无法播放音轨", "無法播放音軌");
}

static fmv_window_result run_opening(const fdps_paths *paths, setup *game, bool boot_logo, bool second);

static bool mount_starting_disc(fdps_disc *disc, int number) {
    fdps_disc_result status = fdps_disc_mount(disc, number, NULL, NULL);
    if (status == FDPS_DISC_OK) return true;
    const char *reason = status == FDPS_DISC_WRONG_DISC ? "disc number does not match" :
        status == FDPS_DISC_BAD_PACK ? "invalid archive directory or PASS.DAT" : "cannot read archive";
    return SDL_SetError("CD%d PACK.VFS in %s: %s", number, fdps_disc_directory(disc, number), reason);
}

static desktop_result run_desktop(fd_config_file *config, fdps_settings *settings, desktop_page page,
                                  desktop_entry entry, title_loop *title_cycle, int starting_disc, fdps_disc *checked) {
    setup ui = {.settings = settings, .traditional = !fd_setup_prefers_simplified_chinese(),
                .page = page, .track = 2, .menu_disc = starting_disc ? starting_disc : 1};
    ui.custom_gameplay = !fdps_settings_gameplay_is_default(settings);
    ui.session.disc = &ui.disc;
    ui.session.rule_options = settings->rules;
    ui.session.field_random_state = title_cycle ? title_cycle->random_state : 1;
    ui.field.animation_speed = settings->animation_speed;
    ui.field.clock = title_cycle ? title_cycle->clock : (fdps_game_clock){.last_tick_ns = SDL_GetTicksNS()};
    if (title_cycle) {
        ui.terrain_palette = title_cycle->terrain_palette;
        ui.menu_palette = title_cycle->menu_palette;
    }
    desktop_result result = DESKTOP_ERROR;
    bool cd_preview = page == DESKTOP_CD_PREVIEW;
    bool menu = page == DESKTOP_MENU;
    if (cd_preview && config->unreadable) {
        SDL_SetError("Cannot read configuration %s", config->path);
        goto done;
    }
    if (!inspect(&ui, &settings->paths, checked)) goto done;
    if (starting_disc && !mount_starting_disc(&ui.disc, starting_disc)) goto done;
    bool intro_failed = false;
    bool automatic_intro = menu && (entry == DESKTOP_FIRST_ENTRY || entry == DESKTOP_ATTRACT_INTRO) &&
                           !config->unreadable && intro_available(&ui);
    if (automatic_intro || entry == DESKTOP_REQUEST_INTRO || entry == DESKTOP_REPLAY_INTRO) {
        fmv_window_result opening = run_opening(&settings->paths, &ui, automatic_intro,
                                               automatic_intro && title_cycle->fd2_intro);
        if (opening == FMV_WINDOW_CLOSED) {
            result = DESKTOP_CLOSED;
            goto done;
        }
        intro_failed = opening == FMV_WINDOW_ERROR;
        if (intro_failed && entry == DESKTOP_REQUEST_INTRO) goto done;
    }
    if (!open_display(settings, "FDPS-SDL", false, &ui.window, &ui.renderer, &ui.shader) ||
        !(ui.font = fd_setup_font(ui.renderer)) || !SDL_ShowWindow(ui.window)) goto done;
    fdps_input_open(&ui.input, ui.window, settings);
    update_title(&ui);
    SDL_SetWindowMinimumSize(ui.window, VGA_W, VGA_H);
    if (menu) ui.selected = intro_available(&ui) ? MENU_INTRO : MENU_PATHS;
    if (cd_preview || (menu && ui.media.cd[ui.menu_disc - 1].pack == FDPS_DISC_OK)) {
        (void)ensure_desktop_audio(&ui);
        if (cd_preview && !ui.cd.audio) goto done;
        if (!ui.cd.audio) message(&ui, "音频设备不可用", "音訊裝置無法使用");
        else if (cd_preview) mount_for_preview(&ui, 1);
        else play_menu_music(&ui);
    }
    if (intro_failed) message(&ui, "无法播放过场", "無法播放過場");
    if (menu) {
        ui.original_program_known = fdps_media_load_program(&ui.disc, &ui.original_program);
        if (!intro_failed && !config->unreadable && intro_available(&ui)) {
            ui.title = load_original_title(&ui, title_cycle);
            if (ui.title) enter_original_title(&ui);
            else message(&ui, "无法读取游戏资源", "無法讀取遊戲資源");
        }
    }
    if (!draw(&ui, SDL_GetTicks())) goto done;
    fd2_audio_music_state last_state = FD2_AUDIO_MUSIC_STOPPED;
    while (!ui.done) {
        bool redraw = poll_picker(&ui);
        SDL_Event event;
        const bool field_active = original_field_active(&ui);
        int wait_ms = ui.page == DESKTOP_TITLE || ui.opening || ui.village || field_active ? 8 : 80;
        if (ui.opening) {
            const Uint64 deadline = ui.opening->next_tick_ns;
            const Uint64 now = SDL_GetTicksNS();
            wait_ms = deadline > now ? (int)SDL_min((Uint64)wait_ms,
                       SDL_NS_TO_MS(deadline - now + SDL_NS_PER_MS - 1)) : 0;
        }
        if (ui.disc_prompt && ui.disc_prompt->step != DISC_PROMPT_WAIT) {
            const Uint64 now = SDL_GetTicks();
            const Uint64 deadline = ui.field.next_motion;
            wait_ms = deadline > now ? (int)SDL_min((Uint64)wait_ms, deadline - now) : 0;
        }
        if (field_active) {
            const Uint64 deadline = original_field_moving(&ui.field) ? ui.field.next_motion : ui.field.next_frame;
            const Uint64 now = SDL_GetTicks();
            wait_ms = deadline > now ? (int)SDL_min(8u, deadline - now) : 0;
        }
        if (ui.cd.audio && ui.phase && ui.phase->duel && !ui.phase->duel->await_retrace) {
            const Uint64 deadline = ui.phase->duel->next_tick, now = SDL_GetTicks();
            wait_ms = deadline > now ? (int)SDL_min((Uint64)wait_ms, deadline - now) : 0;
        }
        if (ui.cd.audio) wait_ms = SDL_min(8, wait_ms);
        const bool event_ready = SDL_WaitEventTimeout(&event, fdps_input_wait_ms(&ui.input, wait_ms));
        resume_field_frame_waits(&ui.field, SDL_GetTicksNS());
        if (event_ready) {
            redraw |= dispatch_input(&ui, &event, menu);
            while (!ui.done && SDL_PollEvent(&event)) redraw |= dispatch_input(&ui, &event, menu);
        }
        if (!ui.done && ui.finish_key == SDL_SCANCODE_UNKNOWN && fdps_input_repeat(&ui.input, &event))
            redraw |= handle_event(&ui, &event);
        bool encounter_returned = false;
        if (ui.cd.audio && !ui.done) {
            if (ui.ending) redraw |= poll_ending(&ui);
            else if (ui.phase) {
                const bool encounter = ui.phase->duel != NULL;
                redraw |= poll_scene_phase(&ui);
                encounter_returned = encounter && !ui.phase;
            }
            else if (fd2_audio_sync(ui.cd.audio) < 0) {
                if (cd_preview) { SDL_SetError("Cannot advance audio clock"); goto done; }
                fd2_audio_destroy(ui.cd.audio);
                ui.cd.audio = NULL;
                message(&ui, "无法播放音轨", "無法播放音軌");
                redraw = true;
            }
            fd2_audio_music_state state = fd2_audio_music_status(ui.cd.audio);
            if (state != last_state) redraw = true;
            last_state = state;
        }
        if (!ui.done) {
            redraw |= poll_original_title(&ui);
            if (ui.page == DESKTOP_OPENING && ui.opening) {
                bool opening_redraw;
                if (!advance_opening(&ui, SDL_GetTicksNS(), &opening_redraw)) goto done;
                redraw |= opening_redraw;
            }
            if (ui.village && SDL_GetTicks() >= ui.village->next_frame) {
                if (!advance_village(&ui, SDL_GetTicks())) goto done;
                redraw = true;
            }
            Uint64 now = SDL_GetTicks();
            resume_field_frame_waits(&ui.field, SDL_GetTicksNS());
            if (ui.disc_prompt && ui.disc_prompt->step != DISC_PROMPT_WAIT && now >= ui.field.next_motion) {
                if (!advance_disc_prompt(&ui, now)) goto done;
                redraw = true;
                now = SDL_GetTicks();
            }
            if (ui.field.cursor_key != SDL_SCANCODE_UNKNOWN) {
                if (!original_field_active(&ui) || !original_field_cursor_loop(&ui.field))
                    ui.field.cursor_key = SDL_SCANCODE_UNKNOWN;
                else if (now >= ui.field.next_frame) {
                    /* sub_2BAE0 @0x2be8c：同一等待边界先读按键，再决定是否绘制下一帧。 */
                    const SDL_Scancode key = ui.field.cursor_key;
                    /* sub_2BAE0 @0x2bb42 在连续两次选格轮询读到快捷键时打开全图或单位资料。 */
                    if (ui.field.frame.mode == FDPS_FIELD_FREE && field_shortcut(key) &&
                        !ui.field.cursor_key_sampled) ui.field.cursor_key_sampled = true;
                    else {
                        ui.field.cursor_key = SDL_SCANCODE_UNKNOWN;
                        redraw |= original_field_key(&ui, key);
                    }
                }
            }
            if (!encounter_returned && !ui.done) redraw |= advance_original_field(&ui, now);
            if (redraw && !ui.done && !draw(&ui, now)) goto done;
        }
    }
    result = ui.result;
done:
    if (result == DESKTOP_ERROR) SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
    if (title_cycle) {
        title_cycle->random_state = ui.session.field_random_state;
        title_cycle->clock = ui.field.clock;
        title_cycle->terrain_palette = ui.terrain_palette;
        title_cycle->menu_palette = ui.menu_palette;
    }
    (void)stop_scene_phase(&ui);
    close_scene_ending(&ui);
    close_village(ui.village);
    close_opening(ui.opening);
    close_disc_prompt(&ui);
    close_field_overlays(&ui.field);
    fdps_opening_scene_close(ui.field.scene);
    fd_vga_core_close(&ui.field.view);
    fdps_session_close(&ui.session);
    fd2_audio_destroy(ui.cd.audio);
    fd2_folder_release(ui.picker);
    close_original_title(ui.title);
    SDL_DestroyTexture(ui.font);
    fdps_input_close(&ui.input);
    close_display(ui.window, ui.renderer, ui.shader);
    fdps_disc_close(&ui.disc);
    return result;
}

static bool start_fmv_audio(fdps_fmv *fmv, fd2_audio *audio, const char *wave_file) {
    if (!fdps_fmv_start(fmv, audio)) return false;
    SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS FMV audio source %s", wave_file);
    return true;
}

static fmv_window_result play_fmv(const fdps_disc *disc, const char *video_path, const char *wave_path,
                                  const char *automatic_title, setup *game, bool boot_logo,
                                  const fdps_settings *settings) {
    enum { LOGO_FRAME_MS = 1000 / 25 };
    SDL_Window *window = NULL;
    SDL_Renderer *renderer = NULL;
    fd_vga_core view = {0};
    fd2_glsl *shader = NULL;
    fdps_input input = {0};
    fdps_fmv fmv = {0};
    fd2_audio *audio = NULL;
    install_archive logo_archive = {0};
    fdps_saf logo = {0};
    fdps_saf_audio logo_audio = {0};
    fdps_saf_palette logo_palette;
    uint8_t *logo_bytes = NULL, *logo_rgb = NULL;
    size_t logo_frame = 0;
    Uint64 logo_due = 0;
    char *video_root = NULL, *wave_root = NULL;
    uint8_t *video = NULL, *wave = NULL;
    size_t video_size, wave_size;
    bool finished = false;
    const bool starts_game = game && boot_logo;
    bool clock_paused = game && !boot_logo;
    SDL_Scancode skip_key = SDL_SCANCODE_UNKNOWN;
    fmv_window_result result = FMV_WINDOW_ERROR;

    /* sub_30F40 @0x30f40 在启动 FD.EXE 前关闭游戏计时器，返回后重新注册。 */
    if (clock_paused) {
        advance_game_clock(game, SDL_GetTicksNS());
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS FMV suspended game RNG=0x%08" PRIx32,
                     game->session.field_random_state);
    }

    /* 用实际文件的父目录保护取证路径，涵盖输入文件自身为链接的情况。 */
    char *video_file = resolve_asset(video_path, &video_root);
    char *wave_file = resolve_asset(wave_path, &wave_root);
    if (video_file) video = fd2_read_asset_file(video_file, UINT32_MAX, &video_size);
    if (wave_file) wave = fd2_read_asset_file(wave_file, UINT32_MAX, &wave_size);
    if (!video || !wave || !video_root || !wave_root) {
        SDL_SetError("cannot read AFM/WAV pair: %s / %s", video_path, wave_path);
        goto done;
    }
    if (boot_logo) {
        /* sub_2A2B0 @0x2a2b0 先播放 MISC.VFS 中的 Logo.saf，再启动 FD.EXE。 */
        if (!open_install_archive(&logo_archive, disc, "MISC.VFS") ||
            !read_scene_saf(&logo_archive, "MISC.VFS", "LOGO.SAF", &logo, &logo_bytes)) goto done;
        const fdps_vfs_entry *palette = fdps_vfs_find(&logo_archive.entries, "DYNASTY.PAL");
        logo_rgb = read_archive_entry(logo_archive.file, palette);
        if (!logo_rgb || fdps_saf_palette_init(&logo_palette, logo_rgb, palette->size) != 0) {
            SDL_SetError("Cannot read DYNASTY.PAL in MISC.VFS");
            goto done;
        }
    }
    const char *title = automatic_title ? automatic_title : "AFM / WAV - Enter to play, Esc to close";
    if (!open_display(settings, title, true, &window, &renderer, &shader) ||
        fd_vga_core_init(&view, renderer, shader, pixel_filter(settings)) != 0) goto done;
    if (!boot_logo && !fdps_fmv_open(&fmv, &view, video, video_size, wave, wave_size)) goto done;
    if (fd2_bios_clock_init() != 0) goto done;
    const char *read_only[] = {disc->roots[1], disc->roots[2],
                              fdps_disc_directory(disc, 1), fdps_disc_directory(disc, 2),
                              video_root, wave_root, logo_archive.root};
    const size_t read_only_count = SDL_arraysize(read_only) - (boot_logo ? 0u : 1u);
    const fd2_output_policy policy = fd_game_output_policy(&fdps_game_profile, disc->roots[0],
                                                           read_only, read_only_count);
    audio = open_preview_audio(&policy, settings);
    if (!audio || !SDL_ShowWindow(window)) goto done;
    if (boot_logo) {
        fd_vga_core_clear(&view, 0);
        fd_vga_core_set_palette(&view, logo_rgb);
    } else {
        fd_vga_core_upload(&view);
        if (automatic_title && !start_fmv_audio(&fmv, audio, wave_file)) goto done;
    }
    fdps_input_open(&input, window, settings);

    for (;;) {
        if (fd_vga_core_output_error(&view) < 0) goto done;
        bool redraw = false;
        SDL_Event raw;
        if (SDL_WaitEventTimeout(&raw, 8)) do {
            SDL_Event mapped[2];
            int count = fdps_input_translate(&input, &raw, mapped);
            for (int i = 0; i < count; ++i) {
                SDL_Event event = mapped[i];
                if (fd_input_window_close(&event)) goto closed;
                redraw |= fd_input_window_redraw(&event);
                if (event.type == SDL_EVENT_RENDER_DEVICE_RESET) {
                    if (!fd_vga_core_reset_texture(&view, pixel_filter(settings))) goto done;
                    redraw = true;
                }
                /* FD.EXE sub_12247（LE VA 0x12247）检查 DOS 键盘输入。松键后再交接。 */
                if (skip_key != SDL_SCANCODE_UNKNOWN &&
                    ((event.type == SDL_EVENT_KEY_UP && event.key.scancode == skip_key) ||
                     event.type == SDL_EVENT_WINDOW_FOCUS_LOST || event.type == SDL_EVENT_GAMEPAD_REMOVED)) {
                    if (boot_logo) {
                        logo_frame = logo.info.entries[FDPS_SAF_FRAMES];
                        logo_due = 0;
                        skip_key = SDL_SCANCODE_UNKNOWN;
                        continue;
                    }
                    result = FMV_WINDOW_ADVANCE;
                    goto done;
                }
                if (!fd_input_key_pressed(&event)) continue;
                if (automatic_title) {
                    SDL_Scancode key = event.key.scancode;
                    if (skip_key == SDL_SCANCODE_UNKNOWN &&
                        (key < SDL_SCANCODE_LCTRL || key > SDL_SCANCODE_RGUI)) skip_key = key;
                    continue;
                }
                if (event.key.scancode == SDL_SCANCODE_ESCAPE) goto closed;
                if (!fmv.audio && !finished && (event.key.scancode == SDL_SCANCODE_RETURN ||
                                                 event.key.scancode == SDL_SCANCODE_KP_ENTER)) {
                    if (!start_fmv_audio(&fmv, audio, wave_file) ||
                        !SDL_SetWindowTitle(window, "AFM / WAV - Esc to skip")) goto done;
                }
            }
        } while (SDL_PollEvent(&raw));
        if (boot_logo) {
            if (fd2_audio_sync(audio) != 0) goto done;
            Uint64 now = SDL_GetTicks();
            if (now >= logo_due && logo_frame < logo.info.entries[FDPS_SAF_FRAMES]) {
                fdps_saf_frame frame;
                /* 原版保留画布。SAF 透明位置沿用上一帧像素。 */
                if (fdps_saf_read_frame(&logo, logo_frame, &frame) != 0 ||
                    fdps_saf_blit_frame(&logo, &frame, view.framebuffer, VGA_W, VGA_H, VGA_W,
                                       sizeof(view.framebuffer), 0, 0, &logo_palette) != FDPS_SAF_BLIT_OK) {
                    SDL_SetError("Cannot compose LOGO.SAF frame %zu", logo_frame);
                    goto done;
                }
                int cue = fdps_saf_audio_enter(&logo_audio, audio, &logo, logo_frame, 1.0f);
                if (cue < 0) {
                    SDL_SetError("Cannot play LOGO.SAF frame %zu", logo_frame);
                    goto done;
                }
                if (!cue)
                    SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS LOGO.SAF sample %d frame %zu",
                                 frame.sample_index, logo_frame);
                ++logo_frame;
                /* sub_304E0 @0x304e0 注册每秒 25 次的时钟，逐帧推进。 */
                logo_due = logo_due ? SDL_max(now, logo_due + LOGO_FRAME_MS) : now + LOGO_FRAME_MS;
                redraw = true;
            } else if (now >= logo_due && skip_key == SDL_SCANCODE_UNKNOWN) {
                if (game) {
                    advance_game_clock(game, SDL_MS_TO_NS(now));
                    clock_paused = true;
                    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS FMV suspended game RNG=0x%08" PRIx32,
                                 game->session.field_random_state);
                }
                if (fdps_saf_audio_close(&logo_audio) != 0 ||
                    !fdps_fmv_open(&fmv, &view, video, video_size, wave, wave_size) ||
                    !start_fmv_audio(&fmv, audio, wave_file)) goto done;
                boot_logo = false;
                redraw = true;
            }
        } else if (fmv.audio) {
            fdps_fmv_result step = fdps_fmv_poll(&fmv);
            if (step == FDPS_FMV_ERROR) goto done;
            if (step == FDPS_FMV_FRAME) redraw = true;
            if (step == FDPS_FMV_FINISHED) {
                if (automatic_title && skip_key == SDL_SCANCODE_UNKNOWN) {
                    result = FMV_WINDOW_ADVANCE;
                    goto done;
                }
                fdps_fmv_close(&fmv);
                finished = true;
                if (!automatic_title &&
                    !SDL_SetWindowTitle(window, "AFM / WAV - Finished, Esc to close")) goto done;
            }
        } else if (fd2_audio_sync(audio) != 0) {
            SDL_SetError("cannot advance the FMV clock");
            goto done;
        }
        if (redraw) fd_vga_core_upload(&view);
    }
closed:
    result = FMV_WINDOW_CLOSED;
done:
    if (result == FMV_WINDOW_ERROR) fprintf(stderr, "FMV: %s\n", SDL_GetError());
    (void)fdps_saf_audio_close(&logo_audio);
    fdps_fmv_close(&fmv);
    /* 标题接手同一音频设备和时钟。影片音轨在释放缓冲区前已解除绑定。 */
    if (game && result == FMV_WINDOW_ADVANCE) game->cd.audio = audio;
    else fd2_audio_destroy(audio);
    fd_vga_core_close(&view);
    fdps_input_close(&input);
    close_display(window, renderer, shader);
    (void)close_install_archive(&logo_archive);
    SDL_free(logo_bytes);
    SDL_free(logo_rgb);
    SDL_free(video);
    SDL_free(wave);
    SDL_free(video_root);
    SDL_free(wave_root);
    SDL_free(video_file);
    SDL_free(wave_file);
    if (clock_paused) {
        fdps_game_clock *clock = &game->field.clock;
        clock->last_tick_ns = SDL_GetTicksNS();
        /* sub_30F40 @0x31028 恢复计时器。以 sub_30790 @0x3079b 反推第 0 拍，
         * 由 sub_2BEB0 @0x2bf32 扣除视口复制时长，原版回扫起点在基准后的约 2.65 ms。 */
        if (starts_game && result == FMV_WINDOW_ADVANCE) {
            const Uint64 zero_ns = clock->last_tick_ns - clock->ticks * FIELD_TICK_NS;
            clock->retrace_origin_ns = zero_ns + SDL_US_TO_NS(2650);
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS title timer tick=%" PRIu64 " time_ns=%" PRIu64 " counter=%" PRIu64 "/%" PRIu64,
                         clock->ticks, clock->last_tick_ns, SDL_GetPerformanceCounter(), SDL_GetPerformanceFrequency());
        }
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS FMV resumed game RNG=0x%08" PRIx32,
                     game->session.field_random_state);
    }
    return result;
}

static bool check_intro_installation(const fdps_disc *disc) {
    bool present[FDPS_HDD_ASSET_COUNT];
    if (fdps_media_probe_hdd(disc, present) == FDPS_HDD_ASSET_COUNT) return true;
    fprintf(stderr, "Missing required installation files in %s:\n", disc->roots[FDPS_HDD_PATH]);
    for (size_t i = 0; i < FDPS_HDD_ASSET_COUNT; ++i)
        if (!present[i]) fprintf(stderr, "  %s\n", fdps_hdd_assets[i]);
    return false;
}

static fmv_window_result run_fmv_mode(const fdps_paths *paths, const char *video, const char *wave,
                                      int disc_number, setup *game, bool boot_logo, const fdps_settings *settings) {
    fdps_disc disc = {0};
    if (fdps_disc_init(&disc, paths->game_dir, paths->cd1_dir, paths->cd2_dir) != 0) {
        fputs("Cannot initialize media paths for FMV playback\n", stderr);
        return FMV_WINDOW_ERROR;
    }
    char *disc_video = NULL, *disc_wave = NULL;
    char title[80];
    const char *automatic_title = NULL;
    fmv_window_result result = FMV_WINDOW_ERROR;
    if (disc_number) {
        if (game && !check_intro_installation(&disc)) goto done;
        if (!mount_starting_disc(&disc, disc_number)) {
            fprintf(stderr, "%s\n", SDL_GetError());
            goto done;
        }
        disc_video = fdps_disc_path(&disc, video);
        disc_wave = fdps_disc_path(&disc, wave);
        if (!disc_video || !disc_wave) {
            fprintf(stderr, "Cannot allocate CD%d media paths\n", disc_number);
            goto done;
        }
        SDL_snprintf(title, sizeof(title), "FDPS-SDL CD%d %s - Press a key to skip", disc_number, video);
        automatic_title = game ? "FDPS-SDL Opening - Press a key to skip" : title;
        video = disc_video;
        wave = disc_wave;
    }
    result = play_fmv(&disc, video, wave, automatic_title, game, boot_logo, settings);
done:
    SDL_free(disc_video);
    SDL_free(disc_wave);
    fdps_disc_close(&disc);
    return result;
}

static fmv_window_result run_opening(const fdps_paths *paths, setup *game, bool boot_logo, bool second) {
    /* FDPS.EXE sub_2A2B0（LE VA 0x2a2b0）首次选择 FD1，标题超时后在 FD1 与 FD2 间交替。
     * sub_30F40（LE VA 0x30f40）从当前光盘根目录组成影片和音轨路径。 */
    const fdps_cutscene *cutscene = fdps_media_cutscene(second ? "FD2" : "FD1");
    return run_fmv_mode(paths, cutscene->video, cutscene->wave, game->menu_disc, game, boot_logo, game->settings);
}

static int run_desktop_app(fd_config_file *config, const char *game_dir, desktop_page page, bool intro, int starting_disc) {
    fdps_settings settings;
    if ((intro && config->unreadable) || !fdps_settings_read(&settings, config->source) ||
        (game_dir && !fdps_paths_set_directory(&settings.paths, FDPS_HDD_PATH, game_dir))) {
        fputs("Cannot read FDPS settings or media paths\n", stderr);
        return 1;
    }
    fdps_disc checked = {0};
    if (page != DESKTOP_MENU)
        return run_desktop(config, &settings, page, DESKTOP_RETURN, NULL, 0, &checked) == DESKTOP_ERROR;

    bool show_setup = config->setup;
#ifndef SDL_PLATFORM_EMSCRIPTEN
    show_setup |= !intro && !starting_disc && config->path && (!config->found || settings.show_on_start);
#endif
    if (show_setup) {
        int setup_result = fdps_setup_run(config, &settings, &checked);
        if (setup_result <= 0) return setup_result < 0;
    }
    title_loop loop = {.random_state = 1, .clock = {.last_tick_ns = SDL_GetTicksNS()}};
    desktop_entry entry = intro ? DESKTOP_REQUEST_INTRO : DESKTOP_FIRST_ENTRY;
    for (;;) {
        desktop_result action = run_desktop(config, &settings, DESKTOP_MENU, entry, &loop, starting_disc, &checked);
        entry = DESKTOP_RETURN;
        if (action == DESKTOP_OPEN_PATHS) {
            if (fdps_setup_run(config, &settings, &checked) < 0) return 1;
        } else if (action == DESKTOP_PLAY_INTRO) {
            entry = DESKTOP_REPLAY_INTRO;
        } else if (action == DESKTOP_ATTRACT) {
            loop.fd2_intro = !loop.fd2_intro;
            entry = DESKTOP_ATTRACT_INTRO;
        } else if (action == DESKTOP_DEFEAT) {
            loop.selected = 0;
            loop.fd2_intro = false;
            entry = DESKTOP_FIRST_ENTRY;
        } else return action == DESKTOP_ERROR;
    }
}

static int check_save(const fd_config_file *config, const char *file) {
    fdps_paths paths;
    if (!file) {
        if (config->unreadable || !fdps_paths_read(&paths, config->source)) {
            fputs("Cannot read save path settings\n", stderr);
            return 1;
        }
        file = fdps_save_path(&paths);
    }
    fdps_save_info info;
    fdps_save_result result = fdps_save_inspect(file, &info);
    if (result != FDPS_SAVE_OK) {
        fprintf(stderr, "FDE.SAV %s (%s)\n", fdps_save_error_text(result), file);
        return 1;
    }
    static const char *const states[] = {
        [FDPS_SAVE_EMPTY] = "empty", [FDPS_SAVE_VALID] = "valid",
        [FDPS_SAVE_INVALID_COUNT] = "invalid count"
    };
    printf("checksum=0x%08" PRIx32 "\nactive %s", info.checksum, states[info.active.state]);
    if (info.active.state != FDPS_SAVE_EMPTY)
        printf(" stage=%u turn=%u units=%u roster=%u", info.active.stage, info.turn, info.actor_count,
               info.active.roster_count);
    putchar('\n');
    bool valid = info.active.state != FDPS_SAVE_INVALID_COUNT;
    for (unsigned i = 0; i < FDPS_SAVE_MANUAL_SLOTS; ++i) {
        const fdps_save_slot_info *slot = &info.manual[i];
        printf("slot %u %s", i + 1u, states[slot->state]);
        if (slot->state != FDPS_SAVE_EMPTY) printf(" stage=%u roster=%u", slot->stage, slot->roster_count);
        putchar('\n');
        if (slot->state == FDPS_SAVE_INVALID_COUNT) valid = false;
    }
    return valid ? 0 : 1;
}

static unsigned manual_slot_number(const char *text) {
    if (text[0] < '1' || text[0] > '0' + FDPS_SAVE_MANUAL_SLOTS || text[1]) return 0;
    return (unsigned)(text[0] - '0');
}

static int check_resume(const fd_config_file *config, const char *file, unsigned slot) {
    fdps_paths paths;
    fdps_disc disc = {0};
    if (config->unreadable || !read_media_paths(&paths, config, NULL) ||
        fdps_disc_init(&disc, paths.game_dir, paths.cd1_dir, paths.cd2_dir) != 0) {
        fputs("Cannot read resume path settings\n", stderr);
        return 1;
    }
    const char *path = file ? file : fdps_save_path(&paths);
    bool ok;
    if (slot) {
        fdps_manual_slot saved;
        ok = fdps_resume_prepare_manual(&disc, path, slot, &saved, NULL, NULL);
        if (ok) printf("slot=%u stage=%u roster=%u disc=CD%d\n", slot, (unsigned)saved.header.stage,
                       (unsigned)saved.header.roster_count, disc.active);
    } else {
        fdps_resume_state resume = {0};
        ok = fdps_resume_load(&disc, path, &resume, NULL, NULL);
        const fdps_saved_active_header *header = &resume.snapshot.header;
        if (ok) printf("stage=%u turn=%u units=%u roster=%u disc=CD%d\n",
                       (unsigned)header->stage, (unsigned)header->turn,
                       (unsigned)header->actor_count, (unsigned)header->roster_count, disc.active);
        fdps_resume_close(&resume);
    }
    if (!ok) fprintf(stderr, "%s\n", SDL_GetError());
    fdps_disc_close(&disc);
    return ok ? 0 : 1;
}

static fd2_replace_result update_save_from_file(const char *source, unsigned entry, const char *output,
                                                const fd2_output_policy *policy) {
    if (entry) {
        fdps_manual_slot slot;
        if (!fdps_save_load_manual(source, entry, &slot)) return FD2_REPLACE_FAILED;
        return fdps_save_update_manual(output, entry, &slot, policy);
    }
    fdps_active_snapshot snapshot;
    if (!fdps_save_load_active(source, &snapshot)) return FD2_REPLACE_FAILED;
    return fdps_save_update_active(output, &snapshot, policy);
}

static int save_command(const fd_config_file *config, const char *base, const char *source,
                        const char *part, const char *output) {
    unsigned entry = manual_slot_number(part);
    if (entry == 0 && SDL_strcmp(part, "active") != 0) {
        fputs("Select active or manual slot 1, 2, or 3\n", stderr);
        return 2;
    }

    fdps_paths paths;
    fdps_disc disc = {0};
    if (config->unreadable || !read_media_paths(&paths, config, NULL) ||
        fdps_disc_init(&disc, paths.game_dir, paths.cd1_dir, paths.cd2_dir) != 0) {
        fputs("Cannot read save output path settings\n", stderr);
        return 1;
    }
    const char *read_only[] = {disc.roots[1], disc.roots[2]};
    const fd2_output_policy policy = fd_game_output_policy(&fdps_game_profile, disc.roots[0],
                                                           read_only, SDL_arraysize(read_only));
    if (!output) output = fdps_save_path(&paths);
    fd2_replace_result result = base ?
        (fdps_save_merge(base, source, entry, output, &policy) ? FD2_REPLACE_OK : FD2_REPLACE_FAILED) :
        update_save_from_file(source, entry, output, &policy);
    fdps_disc_close(&disc);
    if (result == FD2_REPLACE_FAILED) {
        fprintf(stderr, "%s\n", SDL_GetError());
        return 1;
    }
    printf("%s save %s\n", base ? "Created" : "Updated", output);
    if (result == FD2_REPLACE_UNSYNCED) fputs("Save written, but directory sync failed\n", stderr);
    return 0;
}

int fdps_run(int argc, char **argv) {
    fd_config_file config;
    int result = 2;
    static const char usage[] = "Usage: fdpssdl [--config FILE | --no-config] [--setup | --cd-audio | --intro] [GAME_DIR_OR_ZIP]\n"
                                "       fdpssdl --version\n"
                                "       fdpssdl [--config FILE | --no-config] --insert-disc {1|2} [GAME_DIR_OR_ZIP]\n"
                                "       fdpssdl [--config FILE | --no-config] --fmv VIDEO AUDIO\n"
                                "       fdpssdl [--config FILE | --no-config] --cd-fmv {1|2} {FD1|FD2|END}\n"
                                "       fdpssdl [--config FILE | --no-config] --battle-saf BANK/ENTRY [BANK/ENTRY ...]\n"
                                "       fdpssdl [--config FILE | --no-config] --check-save [FILE]\n"
                                "       fdpssdl [--config FILE | --no-config] --check-resume [FILE]\n"
                                "       fdpssdl [--config FILE | --no-config] --check-slot SLOT [FILE]\n"
                                "       fdpssdl [--config FILE | --no-config] --merge-save BASE SOURCE ENTRY OUTPUT\n"
                                "       fdpssdl [--config FILE | --no-config] --update-save SOURCE ENTRY [FILE]";
    SDL_SetAppMetadata("FDPS-SDL", FDPSSDL_VERSION, "org.fdpssdl.game");
    if (!fd_config_file_open(&config, &fdps_game_profile, &argc, argv))
        fprintf(stderr, "%s\n", SDL_GetError());
    else if (argc == 2 && !SDL_strcmp(argv[1], "--version")) {
        puts("fdpssdl " FDPSSDL_VERSION);
        result = 0;
    } else if (argc == 2 && !SDL_strcmp(argv[1], "--help")) {
        puts(usage);
        result = 0;
    } else if (argc >= 2 && (!SDL_strcmp(argv[1], "--check-save") || !SDL_strcmp(argv[1], "--check-resume"))) {
        if (config.setup || argc > 3 || (argc == 3 && (!*argv[2] || argv[2][0] == '-')))
            fprintf(stderr, "%s\n", usage);
        else {
            const char *file = argc == 3 ? argv[2] : NULL;
            result = !SDL_strcmp(argv[1], "--check-resume") ? check_resume(&config, file, 0) : check_save(&config, file);
        }
    } else if (argc >= 2 && !SDL_strcmp(argv[1], "--check-slot")) {
        unsigned slot = argc >= 3 ? manual_slot_number(argv[2]) : 0;
        if (config.setup || !slot || argc > 4 || (argc == 4 && (!*argv[3] || argv[3][0] == '-')))
            fprintf(stderr, "%s\n", usage);
        else result = check_resume(&config, argc == 4 ? argv[3] : NULL, slot);
    } else if (argc >= 2 && !SDL_strcmp(argv[1], "--merge-save")) {
        if (config.setup || argc != 6 || !*argv[2] || !*argv[3] || !*argv[5]) fprintf(stderr, "%s\n", usage);
        else result = save_command(&config, argv[2], argv[3], argv[4], argv[5]);
    } else if (argc >= 2 && !SDL_strcmp(argv[1], "--update-save")) {
        if (config.setup || argc < 4 || argc > 5 || !*argv[2] || argv[2][0] == '-' ||
            (argc == 5 && (!*argv[4] || argv[4][0] == '-'))) fprintf(stderr, "%s\n", usage);
        else result = save_command(&config, NULL, argv[2], argv[3], argc == 5 ? argv[4] : NULL);
    } else if (argc >= 2 && (!SDL_strcmp(argv[1], "--fmv") || !SDL_strcmp(argv[1], "--cd-fmv"))) {
        bool optical = !SDL_strcmp(argv[1], "--cd-fmv");
        int number = 0;
        if (optical && argc == 4) {
            if (!SDL_strcmp(argv[2], "1")) number = 1;
            if (!SDL_strcmp(argv[2], "2")) number = 2;
        }
        const fdps_cutscene *cutscene = number ? fdps_media_cutscene(argv[3]) : NULL;
        if (!config.setup && argc == 4 && (!optical || cutscene)) {
            fdps_settings settings;
            if (config.unreadable || !fdps_settings_read(&settings, config.source)) {
                fputs("Cannot read media paths for FMV playback\n", stderr);
                result = 1;
            } else {
                const char *video = cutscene ? cutscene->video : argv[2];
                const char *wave = cutscene ? cutscene->wave : argv[3];
                result = run_fmv_mode(&settings.paths, video, wave, number, NULL, false, &settings) == FMV_WINDOW_ERROR;
            }
        } else fprintf(stderr, "%s\n", usage);
    } else if (argc >= 3 && !SDL_strcmp(argv[1], "--battle-saf")) {
        if (config.setup) fprintf(stderr, "%s\n", usage);
        else {
            fdps_settings settings;
            if (config.unreadable || !fdps_settings_read(&settings, config.source)) {
                fputs("Cannot read installation path for SAF playback\n", stderr);
                result = 1;
            } else {
                result = !preview_battle_saf(&settings, argv + 2, (size_t)(argc - 2));
                if (result) fprintf(stderr, "SAF: %s\n", SDL_GetError());
            }
        }
    } else if (argc >= 2 && !SDL_strcmp(argv[1], "--intro")) {
        if (config.setup || argc > 3 || (argc == 3 && argv[2][0] == '-')) fprintf(stderr, "%s\n", usage);
        else result = run_desktop_app(&config, argc == 3 ? argv[2] : NULL, DESKTOP_MENU, true, 0);
    } else if (argc >= 2 && !SDL_strcmp(argv[1], "--insert-disc")) {
        const int disc = argc >= 3 && (argv[2][0] == '1' || argv[2][0] == '2') && !argv[2][1] ? argv[2][0] - '0' : 0;
        if (config.setup || !disc || argc > 4 || (argc == 4 && argv[3][0] == '-')) fprintf(stderr, "%s\n", usage);
        else result = run_desktop_app(&config, argc == 4 ? argv[3] : NULL, DESKTOP_MENU, false, disc);
    } else {
        bool cd_preview = argc >= 2 && !SDL_strcmp(argv[1], "--cd-audio");
        int position = cd_preview ? 2 : 1;
        if ((cd_preview && config.setup) || argc > position + 1 || (argc > position && argv[position][0] == '-'))
            fprintf(stderr, "%s\n", usage);
        else result = run_desktop_app(&config, argc > position ? argv[position] : NULL,
                                      cd_preview ? DESKTOP_CD_PREVIEW : DESKTOP_MENU,
                                      false, 0);
    }
    fd_config_file_close(&config);
    /* 播放时钟跨窗口推进，在进程退出时封口。 */
    (void)fd2_bios_clock_close();
    SDL_Quit();
    return result;
}
