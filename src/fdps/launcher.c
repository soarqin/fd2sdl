/* 桌面启动、设置、活动存档和媒体播放。音源随所在窗口释放。
 * 活动读档在 0x241c0 调用 sub_1EB00 @0x1eb00，从 MISC.VFS 读取 PLYPHASE.SAF。
 * sub_1ECF0 @0x1ecf0 逐帧重铺背景，显示以 (24,24) 为起点的 320×200 区域。
 * sub_18D60 @0x18d60 用活动单位 +7 的图标号查询 FIGACT.VFS 的动作 SAF。 */
#include "common/fs/asset_io.h"
#include "common/fs/game_zip.h"
#include "battle_config.h"
#include "cel.h"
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
#include "text.h"
#include "vfs.h"
#include "wav.h"
#include "common/audio/cdda_vorbis.h"
#include "common/audio/output.h"
#include "common/clock/bios_clock.h"
#include "common/font/glyph16.h"
#include "common/input/events.h"
#include "launcher/folder.h"
#include "launcher/setup_font.h"
#include "fdps/setup.h"
#include "fdps/input.h"
#include "platform/host.h"
#include <SDL3/SDL.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include "static_ids.h"
#include "opening_data.h"
#include "fdps_interface.inc"
#include "fdps_numbers.inc"

enum { WIDTH = 840, HEIGHT = 532, FIRST_ROW = 89, ROW_STEP = 102, ROW_HEIGHT = 94,
       CHOOSE_X = 658, BUTTON_WIDTH = 126, FOOT = 476,
       MENU_Y = 110, MENU_WIDTH = 278, MENU_STEP = 44 };
enum { MENU_INTRO, MENU_PATHS, MENU_SNAPSHOT, MENU_NEW_GAME, MENU_CONTINUE, MENU_EXIT, MENU_COUNT };
enum { TITLE_NEW_GAME, TITLE_LOAD, TITLE_CONTINUE, TITLE_EXIT, TITLE_ROWS };
enum { TITLE_X = 119, TITLE_Y = 72, TITLE_STEP = 17, GAME_TICK_MS = 40, TITLE_FADE_FRAMES = 10,
       TITLE_IDLE_MS = 1750 * GAME_TICK_MS };
enum { SNAPSHOT_LOAD, SNAPSHOT_SAVE, SNAPSHOT_BACK, SNAPSHOT_COUNT };
enum { SNAPSHOT_ENTRY_Y = 420, SNAPSHOT_SCENE_X = 430 };
enum { SCENE_GRID_X = 44, SCENE_GRID_Y = 224, SCENE_CELL = 22, SCENE_COLUMNS = 34, SCENE_ROWS = 10,
       SCENE_ROUTE_X = 296, SCENE_TARGET_X = 430, SCENE_SPELL_X = 564, SCENE_ITEM_X = 698,
       SCENE_DISCARD_X = 430, SCENE_EQUIP_X = 564, SCENE_ITEM_ROW_Y = FOOT + 28,
       SCENE_TILE_X = 458, SCENE_TILE_Y = 140 };
enum { SCENE_ART_INSET = 2, SCENE_ART_SIZE = SCENE_CELL - 1 - 2 * SCENE_ART_INSET };
enum { SCENE_SPELL_LIST_WIDTH = 464, SCENE_SPELL_LIST_X = (WIDTH - SCENE_SPELL_LIST_WIDTH) / 2,
       SCENE_SPELL_LIST_Y = SCENE_GRID_Y + 30, SCENE_SPELL_LIST_ROW = 28, SCENE_SPELL_LIST_ROWS = 6 };
enum { SCENE_MOVE_STEP_MS = 200, SCENE_MOVE_MAX_MS = 2000 };
enum { SCENE_PHASE_X = (WIDTH - VGA_W) / 2, SCENE_PHASE_Y = SCENE_GRID_Y, DESKTOP_SAF_FPS = 20,
       SCENE_SAF_CLIPS = 2 * FDPS_ATTACK_MAX_STRIKES };
enum { DIALOGUE_X = 44, DIALOGUE_Y = 340, DIALOGUE_COLUMNS = 46, DIALOGUE_ROWS = 4,
       DIALOGUE_LINE_HEIGHT = 20, DIALOGUE_W = DIALOGUE_COLUMNS * 16, DIALOGUE_H = DIALOGUE_ROWS * DIALOGUE_LINE_HEIGHT,
       TAVERN_DIALOGUE_Y = 216 };
enum cd_control { CD_PREV, CD_NEXT, CD_PLAY, CD_PAUSE, CD_STOP, CD_EXIT, CD_CONTROL_COUNT };
enum { CD_WAV_Y = 310 };
enum { SHOP_PREV_X = 552, SHOP_NEXT_X = 686, SHOP_OFFER_Y = 148, PREPARATION_ACTOR_Y = 244,
       SHOP_BUY_X = 28, SHOP_SELL_X = 162, RECOVERY_X = 296, PREPARATION_STEP = SHOP_SELL_X - SHOP_BUY_X };
typedef enum {
    DESKTOP_MENU, DESKTOP_TITLE, DESKTOP_CD_PREVIEW, DESKTOP_SNAPSHOT, DESKTOP_NEW_GAME, DESKTOP_CONTINUE,
    DESKTOP_PREPARATION, DESKTOP_SCENE, DESKTOP_SCENE_SAVE, DESKTOP_NEXT_STAGE, DESKTOP_ENDING, DESKTOP_OPENING,
    DESKTOP_VILLAGE
} desktop_page;
typedef enum {
    DESKTOP_CLOSED, DESKTOP_ERROR, DESKTOP_OPEN_PATHS, DESKTOP_PLAY_INTRO, DESKTOP_ATTRACT, DESKTOP_DEFEAT
} desktop_result;
typedef enum {
    DESKTOP_FIRST_ENTRY, DESKTOP_RETURN, DESKTOP_REQUEST_INTRO, DESKTOP_REPLAY_INTRO, DESKTOP_ATTRACT_INTRO
} desktop_entry;
typedef enum { FMV_WINDOW_CLOSED, FMV_WINDOW_ERROR, FMV_WINDOW_ADVANCE } fmv_window_result;
typedef enum { SCENE_STAGE_IDLE, SCENE_STAGE_CHECK, SCENE_STAGE_OUTRO, SCENE_STAGE_RETRY } scene_stage_state;
/* sub_304E0 @0x304e0 将 PIT 分频设为 47,728。定时中断在亚毫秒处也能改变绘制取样。 */
enum { FIELD_TICK_NS = 40000603 };
typedef struct {
    Uint64 last_tick_ns, ticks, retrace_origin_ns;
    bool paused;
} fdps_game_clock;
typedef struct {
    Uint64 tick;
    bool pending;
} fdps_frame_wait;
typedef struct {
    unsigned selected;
    bool fd2_intro;
    uint32_t random_state;
    fdps_game_clock clock;
    fdps_terrain_clock terrain_palette;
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
    OPEN_BATTLE, FIRST_VICTORY, FINAL_VICTORY, BAD_ENDING, STAGE26_CONTINUE, ENDING_PAUSE, EPILOGUE, FIELD_EVENT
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
           OPENING_FIRST_CHOICE, OPENING_WAIT_CHOICE, OPENING_SLIDE_OUT } dialogue_step;
    enum { OPENING_OUTPUT_IDLE, OPENING_OUTPUT_WORLD, OPENING_OUTPUT_SCRIPT, OPENING_OUTPUT_TEXT } output;
    fdps_saf saf;
    fdps_saf_frame frame;
    uint8_t *clip;
    uint8_t chapter_palette[VGA_PALETTE_SIZE];
    uint8_t dialogue_background[VGA_W * VGA_H];
    unsigned frame_index, frame_tick, panel_frame, dialogue_frames_left;
    unsigned award_frame;
    fdps_opening_motion award_focus;
    bool award_level, award_ack;
    Uint64 award_audio_until;
    fdps_field_event_action field_event;
    Uint64 next_tick_ns, chapter_deadline_ms, copy_ns;
    fdps_frame_wait script_wait;
    field_key_queue choice_input;
    bool page_advance, dialogue_panel, terrain_hud, choice_refused;
} original_opening;

typedef enum {
    VILLAGE_REVIVAL, VILLAGE_MANUAL_SAVE, VILLAGE_ZOOM_IN, VILLAGE_READY, VILLAGE_PANEL_OPEN, VILLAGE_PANEL_CLOSE, VILLAGE_ZOOM_OUT,
    VILLAGE_INVENTORY_OPEN, VILLAGE_INVENTORY_CLOSE
} village_phase;

typedef struct {
    unsigned frame, tick;
} duel_cursor;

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
    SHOP_CHURCH_RANKS, SHOP_CHURCH_QUOTE, SHOP_CHURCH_FILM, SHOP_CHURCH_GROWTH
} village_shop_phase;

typedef struct {
    fd_vga_core view;
    fdps_opening_scene *scene;
    fdps_active_snapshot party;
    fdps_village_frame frame;
    fdps_manual_slot saves[FDPS_SAVE_MANUAL_SLOTS];
    uint16_t revival_costs[FDPS_SAVE_ROSTER_CAPACITY];
    unsigned save_selection;
    fdps_saved_unit ranks[FDPS_SAVE_ROSTER_CAPACITY], before_rank;
    uint8_t rank_members[FDPS_SAVE_ROSTER_CAPACITY];
    unsigned rank_count, rank_selected, rank_first, rank_page;
    church_film *promotion;
    uint8_t palette[VGA_PALETTE_SIZE];
    Uint64 next_frame;
    village_phase phase;
    unsigned member, shop_option, panel, menu_palette_phase;
    fdps_village_stock stock;
    fdps_village_equipment equipment[FDPS_SAVE_ROSTER_CAPACITY];
    village_shop_phase trade, after_inventory;
    unsigned secret_keys, offer, first_offer, recipient, first_recipient, item_slot, sender;
    unsigned equipment_recipient, first_equipment_recipient, inventory_step;
    unsigned notice, quoted_item, old_item;
    int price;
    Uint64 paid_until;
    bool refused, trade_in, returning;
    bool shop, departing;
} original_village;

typedef enum {
    FIELD_MARCH_ACTIONS, FIELD_ROUND_REFRESH, FIELD_ALLY_STATUS, FIELD_ALLY_ACTIONS, FIELD_ENEMY_BANNER, FIELD_ENEMY_STATUS,
    FIELD_ENEMY_PRIORITY, FIELD_ENEMY_ACTIONS, FIELD_PLAYER_BANNER, FIELD_PLAYER_STATUS, FIELD_PLAYER_FOCUS,
    FIELD_RESUME_BANNER, FIELD_PLAYER_ARRIVAL
} field_round_step;

enum { FIELD_POISON_SAF, FIELD_ENEMY_SAF, FIELD_PLAYER_SAF, FIELD_TURN_SAF, FIELD_ROUND_CLIPS };
enum { FIELD_BANNER_FADE = 5, FIELD_NUMBER_IN = 13, FIELD_NUMBER_OUT = 11, FIELD_POISON_NUMBER_TICKS = 22,
       FIELD_BANNER_LOOP_US = 10, FIELD_BANNER_PREPARE_US = 42200, FIELD_ROUND_NO_REST_US = 39445 };

typedef struct {
    field_round_step step;
    fdps_saf clips[FIELD_ROUND_CLIPS];
    uint8_t *bytes[FIELD_ROUND_CLIPS];
    uint8_t background[VGA_W * VGA_H];
    unsigned actor, damage, cue_tick, next_event, event_focus_tick;
    fdps_opening_motion event_focus;
    fdps_field_event_action event;
    fdps_saved_cell march_goal;
    Uint64 banner_draw_ns, world_draw_ns, attack_ready_ns;
    fdps_frame_wait banner_wait;
    int focus_x, focus_y, focus_dx, focus_dy, focus_step, focus_steps;
    enum { FIELD_AI_IDLE, FIELD_AI_PLANNING, FIELD_AI_ARRIVAL, FIELD_AI_ATTACK_FOCUS, FIELD_AI_ATTACK_READY, FIELD_AI_ITEM_FOCUS,
           FIELD_AI_WITHDRAW, FIELD_AI_SPELL_FOCUS, FIELD_AI_SPELL_READY, FIELD_AI_SPELL_PLAY } action;
    enum { FIELD_WORLD_IDLE, FIELD_WORLD_PUBLISH, FIELD_WORLD_AI_ACTION } world_publish;
    bool cue, banner_published, measured_banner, focusing_poison, failed;
} field_round;

enum { FIELD_FALL_SPIN_TICKS = 13, FIELD_GAMEOVER_FRAMES = 32, FIELD_GAMEOVER_FADE_TICKS = 16,
       FIELD_MESSAGE_SLIDE_FRAMES = FDPS_MESSAGE_SLIDE_STEPS, FIELD_RETRACE_MS = 14, FIELD_MESSAGE_WAIT_TICKS = 100,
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
       FIELD_CURE_RESULT = 22, FIELD_HEAL_HP_DIGIT = 39 };
typedef struct {
    fdps_field_cure action;
    fdps_saf clip;
    uint8_t *bytes;
    const char *source;
    unsigned tick, amount;
    bool holding;
} field_cure;

typedef struct {
    fdps_field_spell_choice choice;
    fdps_map_spell_result result[FDPS_SAVE_ACTOR_CAPACITY];
    fdps_saf clip;
    uint8_t *bytes;
    enum { MAP_SPELL_FLASH, MAP_SPELL_SAF, MAP_SPELL_STATUS, MAP_SPELL_POPUP, MAP_SPELL_HOLD } step;
    unsigned tick;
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
    size_t loot_next, loot_count;
    uint8_t background[VGA_W * VGA_H];
    unsigned actor, loot_actor, tick, clock;
    uint8_t amount, balance;
    bool acknowledged, loot_full, loot_refused, published;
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
    enum { FIELD_MARCH_OPEN, FIELD_MARCH_QUESTION, FIELD_MARCH_WAIT,
           FIELD_MARCH_REPLY, FIELD_MARCH_CLOSE } step;
    unsigned frame;
    fdps_frame_wait wait;
    Uint64 next_draw_ns;
    field_key_queue input;
    bool refused, published;
    uint8_t background[VGA_W * VGA_H];
} field_march;

typedef struct {
    fd_vga_core view;
    fdps_opening_scene *scene;
    field_round *round;
    field_fall *fall;
    field_defeat *defeat;
    field_cure *cure;
    field_map_spell *map_spell;
    field_march *march;
    field_reward reward;
    fdps_field_view frame;
    fdps_opening_motion target_focus;
    Uint64 next_frame, cursor_draw_ns, next_motion, menu_palette_clock, menu_copy_ns, rest_draw_ns;
    Uint64 menu_entry_ns;
    fdps_frame_wait world_wait;
    fdps_game_clock clock;
    int animation_speed;
    SDL_Scancode cursor_key;
    field_key_queue menu_input;
    size_t path_index;
    unsigned menu_palette_phase, next_actor, menu_step, landing_actor;
    fdps_item_parameters inventory[FDPS_SAVED_ITEM_SLOTS];
    unsigned item_slot, item_count;
    fdps_spell_parameters spells[FDPS_SAVE_SPELL_COUNT];
    uint8_t spell_ids[FDPS_SAVE_SPELL_COUNT];
    unsigned spell_slot, spell_first, spell_count;
    enum { FIELD_REST_NONE, FIELD_REST_DRAW, FIELD_REST_HOLD } rest;
    enum { FIELD_TARGET_SELECT, FIELD_TARGET_CONFIRM_DRAW, FIELD_TARGET_CONFIRM_WAIT } target_confirm;
    enum { FIELD_MENU_OPENING, FIELD_MENU_WAITING, FIELD_MENU_ACCEPT, FIELD_MENU_CLOSING, FIELD_MENU_RESTORE,
           FIELD_MENU_RESTORED } menu_motion;
    bool walk_queued, menu_confirmed, menu_frame_pending;
} original_field;

typedef struct {
    enum { DISC_PROMPT_BACKGROUND, DISC_PROMPT_BANNER, DISC_PROMPT_RESTORE, DISC_PROMPT_OPEN,
           DISC_PROMPT_WAIT, DISC_PROMPT_ACK, DISC_PROMPT_DELAY, DISC_PROMPT_CLOSE } step;
    Uint64 slide_draw_ns;
    unsigned frame;
    uint8_t background[VGA_W * VGA_H];
} field_disc_prompt;

/* sub_30CC0 @0x30cc0 检盘、sub_205B0 @0x205b0 备空框、@0x30dd1 至 @0x2084f 的原版实测。 */
enum { DISC_CHECK_US = 4190, DISC_RETRY_US = 3920, DISC_OPEN_SETUP_US = 4490, DISC_ACK_DELAY_US = 19719600 };

typedef struct {
    fdps_saved_cell *cells;
    const fdps_saved_unit *actor;
    size_t length;
    Uint64 start, duration;
} scene_move;

typedef struct {
    fdps_saved_cell cursor;
    const fdps_saved_unit *actor;
    int x, y;
} scene_position;

typedef enum {
    SCENE_PHASE_ROUND, SCENE_PHASE_PREVIEW, SCENE_PHASE_ATTACK, SCENE_PHASE_SPELL, SCENE_PHASE_OUTRO, SCENE_PHASE_EVENT
} scene_phase_kind;

typedef enum { SCENE_DIALOGUE_ENTRY, SCENE_DIALOGUE_OUTRO, SCENE_DIALOGUE_EVENT, SCENE_DIALOGUE_TAVERN } scene_dialogue_kind;
typedef enum { BATTLE_EVENT_NONE, BATTLE_EVENT_ROUND, BATTLE_EVENT_CELL, BATTLE_EVENT_VICTORY } battle_event_trigger;
typedef enum { EVENT_NEXT, EVENT_SKIP, EVENT_OTHERWISE } battle_event_branch;

enum { DUEL_ENTRY_TICKS = 9, DUEL_SETTLE_TICKS = 12, DUEL_BAR_WIDTH = 145, DUEL_BAR_HEIGHT = 9,
       DUEL_CRITICAL_FLASH_MS = 50, DUEL_FIELD_RETURN_US = 8080 };
enum { SPELL_MAGIC, SPELL_BEGIN, SPELL_HIT, SPELL_END, SPELL_CLIP_COUNT, SPELL_TARGET_SLIDE_TICKS = 16 };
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
    duel_cursor caster, magic, effect;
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
    uint8_t *bytes[SCENE_SAF_CLIPS];
    fdps_saf clips[SCENE_SAF_CLIPS];
    size_t clip_count, attack_clips;
    scene_phase_kind kind;
    fdps_saf_playback playback;
    original_duel *duel;
    fdps_saf_palette palette;
    SDL_Texture *texture;
    int origin;
    uint8_t background[VGA_W * VGA_H], pixels[VGA_W * VGA_H];
    uint8_t colors[256][4];
} scene_phase;

typedef struct {
    uint8_t *font;
    fdps_text_dialogue text;
    fdps_text_cursor cursor, page_cursor;
    fdps_text_token next, page_first;
    uint16_t speaker;
    SDL_Texture *texture;
    scene_dialogue_kind kind;
} scene_dialogue;

typedef struct {
    fd_vga_core view;
    fdps_fmv playback;
    SDL_Texture *texture;
    uint8_t *video, *wave;
    bool original;
} scene_ending;

typedef struct {
    int32_t delta;
    fdps_recovery gain;
    bool promote;
    fdps_promotion_quote promotion;
} preparation_quote;

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *font;
    fd2_glsl *shader;
    fdps_input input;
    SDL_Texture *tile_preview;
    SDL_Texture *scene_grid;
    fd_config_file *config;
    const fdps_settings *settings;
    fdps_paths paths;
    fdps_disc disc;
    fdps_media_status media;
    fdps_media_program original_program;
    fdps_terrain_clock terrain_palette;
    bool original_program_known;
    fd2_folder_request *picker;
    fdps_cd_audio cd;
    fdps_session session;
    const fdps_battle_rules *rules;
    fdps_battle_config battle;
    fdps_campaign_config campaign;
    original_title *title;
    original_opening *opening;
    original_village *village;
    original_field field;
    field_disc_prompt *disc_prompt;
    scene_move movement;
    scene_phase *phase;
    scene_dialogue dialogue;
    scene_ending *ending;
    fdps_event_flow event_flow;
    battle_event_trigger event_trigger;
    fdps_saved_cell event_cell;
    uint8_t event_step;
    unsigned save_entry;
    unsigned shop_item, preparation_actor;
    unsigned spell_slot;
    preparation_quote preparation_pending;
    const char *snapshot_notice;
    char snapshot_error[256];
    unsigned track, scene_track;
    int selected, menu_disc;
    desktop_page page;
    desktop_result result;
    scene_stage_state stage_state;
    fdps_battle_phase music_phase;
    SDL_Scancode finish_key;
    bool traditional, done, phase_pending, enemy_phase, stage_victory, stage_outro_done, spell_menu;
    bool campaign_ready, custom_gameplay;
    const char *message[2];
} setup;

static bool commit_original_duel(setup *ui, fdps_attack_animation *result, bool short_battle);
static bool finish_duel_presentation(setup *ui, const fdps_attack_animation *result, Uint64 now, Uint64 started);
static bool original_field_key(setup *ui, SDL_Scancode key);
static void advance_game_clock(setup *ui, Uint64 now_ns);
static void field_round_error(setup *ui);
static bool begin_field_fall(setup *ui, Uint64 started);
static bool check_field_outcome(setup *ui);
static bool begin_field_reward(setup *ui, Uint64 now, Uint64 started);
static void play_field_sfx(setup *ui, const char *cue, const char *action);
static bool start_field_cure(setup *ui);
static bool start_original_spell(setup *ui, const fdps_field_spell_choice *spell);
static bool start_field_inventory(setup *ui, unsigned slot);
static bool advance_field_inventory(setup *ui, Uint64 now);
static bool advance_field_walk(setup *ui, Uint64 now);
static bool start_field_victory(setup *ui);
static bool start_script(setup *ui, fdps_opening *script, opening_flow flow);
static void sync_field_camera(setup *ui);
static void place_field_camera(setup *ui, fdps_saved_cell cell);
static const fdps_saved_unit *route_mover(const fdps_session *session);
static void queue_cell_event(setup *ui, const fdps_saved_unit *mover);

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
    if (ui->page == DESKTOP_MENU) title = "FDPS-SDL";
    else if (ui->page == DESKTOP_SCENE)
        title = tr(ui, "FDPS-SDL 战场状态", "FDPS-SDL 戰場狀態");
    else if (ui->page == DESKTOP_NEW_GAME)
        title = tr(ui, "FDPS-SDL 新游戏", "FDPS-SDL 新遊戲");
    else if (ui->page == DESKTOP_PREPARATION)
        title = (ui->battle.heal_service.price || ui->battle.tavern_dialogue[0] ||
                                        ui->battle.promotion.min_level) ?
                          tr(ui, "FDPS-SDL 战前准备", "FDPS-SDL 戰前準備") : "FDPS-SDL 商店";
    else if (ui->page == DESKTOP_CONTINUE)
        title = tr(ui, "FDPS-SDL 继续", "FDPS-SDL 繼續");
    else if (ui->page == DESKTOP_NEXT_STAGE)
        title = tr(ui, "FDPS-SDL 过关", "FDPS-SDL 過關");
    else if (ui->page == DESKTOP_ENDING)
        title = tr(ui, "FDPS-SDL 播放过场", "FDPS-SDL 播放過場");
    else if (ui->page == DESKTOP_SNAPSHOT || ui->page == DESKTOP_SCENE_SAVE)
        title = tr(ui, "FDPS-SDL 存档", "FDPS-SDL 存檔");
    else title = ui->page == DESKTOP_CD_PREVIEW ?
        tr(ui, "FDPS-SDL CD 音轨", "FDPS-SDL CD 音軌") : tr(ui, "FDPS-SDL 路径设置", "FDPS-SDL 路徑設定");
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

static void draw_base_stats(setup *ui, int x, int y, const fdps_saved_unit *unit, const fdps_saved_unit *before) {
    const fdps_base_stats stats = fdps_save_unit_base_stats(unit);
    char line[96];
    if (before) {
        const fdps_base_stats old = fdps_save_unit_base_stats(before);
        SDL_snprintf(line, sizeof(line), tr(ui, "基础   攻击 %+d   防御 %+d   命中 %+d",
                                            "基礎   攻擊 %+d   防禦 %+d   命中 %+d"),
                     stats.attack - old.attack, stats.defense - old.defense, stats.accuracy - old.accuracy);
    } else {
        SDL_snprintf(line, sizeof(line), tr(ui, "基础   攻击 %d   防御 %d   命中 %d",
                                            "基礎   攻擊 %d   防禦 %d   命中 %d"),
                     (int)stats.attack, (int)stats.defense, (int)stats.accuracy);
    }
    text(ui, x, y, WIDTH - 44 - x, before ? gold : ink, line);
}

static void draw_combat_stats(setup *ui, int x, int y, const fdps_saved_unit *unit, SDL_Color color) {
    const fdps_combat_stats stats = fdps_save_unit_combat_stats(unit);
    char line[96];
    SDL_snprintf(line, sizeof(line), tr(ui, "实战 攻击%d 防御%d 命中%d 回避%d", "實戰 攻擊%d 防禦%d 命中%d 回避%d"),
                 (int)stats.attack, (int)stats.defense, (int)stats.accuracy, (int)stats.evasion);
    text(ui, x, y, 400, color, line);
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

static bool shop_is_available(const setup *ui) {
    return ui->battle.shop_count && ui->session.active.has_item_table;
}

static int preparation_service_x(bool shop, bool recovery) {
    return (shop ? RECOVERY_X : SHOP_BUY_X) + (recovery ? PREPARATION_STEP : 0);
}

static bool draw_scene_dialogue(setup *ui, int y, const char *label);

static bool draw_preparation(setup *ui) {
    const fdps_session *session = &ui->session;
    const fdps_saved_unit *unit = fdps_session_preparation_actor(session, ui->preparation_actor);
    const bool shop = shop_is_available(ui);
    const unsigned price = ui->battle.heal_service.price;
    const bool tavern = ui->battle.tavern_dialogue[0] != '\0';
    const bool promotion = ui->battle.promotion.min_level != 0;
    const fdps_shop_offer offer = ui->battle.shop[ui->shop_item];
    const preparation_quote *quote = &ui->preparation_pending;
    const bool pending = quote->delta || quote->promote;
    const uint32_t funds = fdps_session_funds(session);
    char line[128];
    fill(ui, 0, 0, WIDTH, HEIGHT, canvas);
    fill(ui, 0, FOOT - 16, WIDTH, HEIGHT - FOOT + 16, footer);
    fd_setup_text(ui->renderer, ui->font, 28, 29, 280, 2, ink,
                  price || tavern || promotion ? tr(ui, "战前准备", "戰前準備") : tr(ui, "战前商店", "戰前商店"));
    fill(ui, 28, 82, WIDTH - 56, 1, rule);
    fill(ui, 28, 96, WIDTH - 56, 40, panel);
    SDL_snprintf(line, sizeof(line), "%s %u", tr(ui, "关卡", "關卡"), (unsigned)session->active.snapshot.header.stage);
    text(ui, 44, 106, 160, ink, line);
    SDL_snprintf(line, sizeof(line), "CD%d", ui->disc.active);
    text(ui, 240, 106, 120, mint, line);
    SDL_snprintf(line, sizeof(line), "%s %" PRIu32, tr(ui, "资金", "資金"), funds);
    text(ui, 552, 106, 244, gold, line);
    if (ui->dialogue.texture) return draw_scene_dialogue(ui, TAVERN_DIALOGUE_Y, tr(ui, "酒馆对白", "酒館對白"));

    if (shop || price) fill(ui, 28, 142, WIDTH - 56, 78, panel);
    if (shop) {
        SDL_snprintf(line, sizeof(line), "物品 %u", ui->shop_item);
        text(ui, 44, 154, 250, ink, line);
        if (offer.buy) SDL_snprintf(line, sizeof(line), "%s %u", tr(ui, "买入", "買入"), (unsigned)offer.buy);
        else SDL_snprintf(line, sizeof(line), "%s --", tr(ui, "买入", "買入"));
        text(ui, 44, 192, 180, offer.buy ? ink : muted, line);
        if (offer.sell) SDL_snprintf(line, sizeof(line), "%s %u", tr(ui, "卖出", "賣出"), (unsigned)offer.sell);
        else SDL_snprintf(line, sizeof(line), "%s --", tr(ui, "卖出", "賣出"));
        text(ui, 290, 192, 180, offer.sell ? ink : muted, line);
        button(ui, SHOP_PREV_X, SHOP_OFFER_Y, BUTTON_WIDTH, "< 物品", pending ? panel : highlight, ink);
        button(ui, SHOP_NEXT_X, SHOP_OFFER_Y, BUTTON_WIDTH, "物品 >", pending ? panel : highlight, ink);
    } else if (price) text(ui, 44, 154, 250, ink, tr(ui, "回复服务", "回復服務"));
    if (price) {
        SDL_snprintf(line, sizeof(line), "%s %u", tr(ui, "回复费用", "回復費用"), price);
        text(ui, shop ? 552 : 44, 192, 244, ink, line);
    }

    if (shop || price || promotion) {
        const int actor_height = (shop ? 124 : 48) + (promotion ? 20 : 0);
        fill(ui, 28, 238, WIDTH - 56, actor_height, panel);
    }
    if (unit && (shop || price || promotion)) {
        if (price || promotion)
            SDL_snprintf(line, sizeof(line), "%s %u   HP %u / %u   MP %u / %u",
                         tr(ui, "单位", "單位"), ui->preparation_actor + 1,
                         (unsigned)fdps_save_unit_hp(unit), (unsigned)fdps_save_unit_max_hp(unit),
                         (unsigned)fdps_save_unit_mp(unit), (unsigned)fdps_save_unit_max_mp(unit));
        else SDL_snprintf(line, sizeof(line), "%s %u   HP %u", tr(ui, "单位", "單位"), ui->preparation_actor + 1,
                          (unsigned)fdps_save_unit_hp(unit));
        text(ui, 44, 252, 620, ink, line);
        button(ui, SHOP_NEXT_X, PREPARATION_ACTOR_Y, BUTTON_WIDTH, tr(ui, "Tab 换人", "Tab 換人"),
               pending ? panel : highlight, ink);
        for (unsigned i = 0; shop && i < FDPS_SAVED_ITEM_SLOTS; ++i) {
            const fdps_saved_item slot = unit->items[i];
            const bool empty = (slot.flags & FDPS_SAVED_ITEM_EMPTY) != 0;
            if (empty) SDL_snprintf(line, sizeof(line), "%u  --", i + 1);
            else SDL_snprintf(line, sizeof(line), "%u  物品 %u%s", i + 1, (unsigned)slot.id,
                 slot.flags & FDPS_SAVED_ITEM_EQUIPPED ? tr(ui, "  已装备", "  已裝配") : "");
            text(ui, 44 + (int)(i % 4) * 192, 289 + (int)(i / 4) * 32, 188, empty ? muted : ink, line);
        }
        if (promotion) {
            SDL_snprintf(line, sizeof(line), tr(ui, "等级 %u   职业 %u   MOV %u", "等級 %u   職業 %u   MOV %u"),
                         (unsigned)unit->level, (unsigned)unit->class_id, (unsigned)unit->movement_points);
            text(ui, 44, shop ? 354 : 284, 620, ink, line);
            draw_base_stats(ui, 384, shop ? 354 : 284, unit, NULL);
            const fdps_saved_unit *stats_unit = quote->promote ? &quote->promotion.after[0] : unit;
            draw_combat_stats(ui, 384, 444, stats_unit, quote->promote ? gold : ink);
            if (ui->battle.promotion.requires_item) {
                const char *label = quote->promote ? "消耗 1 件物品 %u" : tr(ui, "转职道具  物品 %u", "轉職道具  物品 %u");
                SDL_snprintf(line, sizeof(line), label, (unsigned)ui->battle.promotion.required_item);
                text(ui, 44, 444, 320, quote->promote ? gold : muted, line);
            }
        }
    }
    if (pending) {
        const uint32_t remaining = (uint32_t)((int64_t)funds + quote->delta);
        if (quote->promote) {
            const fdps_saved_unit *before = &quote->promotion.before[0], *after = &quote->promotion.after[0];
            SDL_snprintf(line, sizeof(line), tr(ui, "确认转职   职业 %u   MOV %u   HP +%u   MP +%u",
                                                    "確認轉職   職業 %u   MOV %u   HP +%u   MP +%u"),
                         (unsigned)after->class_id, (unsigned)after->movement_points,
                         (unsigned)(fdps_save_unit_hp(after) - fdps_save_unit_hp(before)),
                         (unsigned)(fdps_save_unit_mp(after) - fdps_save_unit_mp(before)));
            draw_base_stats(ui, 384, 420, after, before);
            unsigned equipped_before = 0, equipped_after = 0;
            for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i) {
                equipped_before += (before->items[i].flags & FDPS_SAVED_ITEM_EQUIPPED) != 0;
                equipped_after += (after->items[i].flags & FDPS_SAVED_ITEM_EQUIPPED) != 0;
            }
            if (equipped_before > equipped_after) {
                char items[64];
                SDL_snprintf(items, sizeof(items), tr(ui, "卸下装备 %u 件", "卸下裝備 %u 件"), equipped_before - equipped_after);
                text(ui, 44, 420, WIDTH - 88, muted, items);
            }
        } else if (quote->gain.hp || quote->gain.mp)
            SDL_snprintf(line, sizeof(line), "%s   HP +%u   MP +%u   %s %" PRIu32,
                         tr(ui, "确认回复", "確認回復"), (unsigned)quote->gain.hp, (unsigned)quote->gain.mp,
                         tr(ui, "交易后资金", "交易後資金"), remaining);
        else SDL_snprintf(line, sizeof(line), "%s %u   %s %" PRIu32,
                          quote->delta < 0 ? tr(ui, "确认买入", "確認買入") : tr(ui, "确认卖出", "確認賣出"),
                          ui->shop_item, tr(ui, "交易后资金", "交易後資金"), remaining);
        text(ui, 44, 392, WIDTH - 88, gold, line);
        button(ui, 28, FOOT, 182, tr(ui, "Enter 确认", "Enter 確認"), highlight, ink);
        button(ui, SHOP_NEXT_X, FOOT, BUTTON_WIDTH, tr(ui, "Esc 取消", "Esc 取消"), panel, ink);
    } else {
        if (ui->snapshot_notice) text(ui, 44, 392, WIDTH - 88, ui->snapshot_error[0] ? alert : mint, ui->snapshot_notice);
        if (ui->snapshot_error[0]) text(ui, 44, 420, WIDTH - 88, alert, ui->snapshot_error);
        if (shop) {
            button(ui, SHOP_BUY_X, FOOT, BUTTON_WIDTH, tr(ui, "B 买入", "B 買入"), offer.buy ? highlight : panel,
                   offer.buy ? ink : muted);
            button(ui, SHOP_SELL_X, FOOT, BUTTON_WIDTH, tr(ui, "S 卖出", "S 賣出"), offer.sell ? highlight : panel,
                   offer.sell ? ink : muted);
        }
        if (price) button(ui, shop ? RECOVERY_X : 28, FOOT, BUTTON_WIDTH, tr(ui, "H 回复", "H 回復"), highlight, ink);
        const int service_x = preparation_service_x(shop, price != 0);
        if (tavern) button(ui, service_x, FOOT, BUTTON_WIDTH, tr(ui, "T 酒馆", "T 酒館"), highlight, ink);
        if (promotion) button(ui, service_x + (tavern ? PREPARATION_STEP : 0), FOOT, BUTTON_WIDTH,
                              tr(ui, "P 转职", "P 轉職"), highlight, ink);
        button(ui, SHOP_NEXT_X, FOOT, BUTTON_WIDTH, tr(ui, "Esc 开战", "Esc 開戰"), highlight, ink);
    }
    return SDL_RenderPresent(ui->renderer);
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

static void append_fmt(char *buf, size_t cap, size_t *len, const char *fmt, ...) {
    if (!buf || !cap || *len >= cap) return;
    va_list args;
    va_start(args, fmt);
    int n = SDL_vsnprintf(buf + *len, cap - *len, fmt, args);
    va_end(args);
    if (n > 0) *len = SDL_min(cap - 1, *len + (size_t)n);
}

static bool init_game_view(setup *ui, fd_vga_core *view) {
    return fd_vga_core_init(view, ui->renderer, ui->shader, pixel_filter(ui->settings)) == 0;
}

static bool menu_enabled(const setup *ui, int action) {
    if (action == MENU_INTRO) return intro_available(ui);
    if (action == MENU_NEW_GAME) return ui->campaign.start_save[0] != '\0';
    if (action == MENU_CONTINUE) return ui->campaign_ready;
    return true;
}

static int menu_row(const setup *ui, int action) {
    return MENU_Y + (action - (action > MENU_NEW_GAME && !ui->campaign.start_save[0])) * MENU_STEP;
}

static void enter_original_title(setup *ui) {
    fdps_save_info save;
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
        tr(ui, "路径设置", "路徑設定"), tr(ui, "存档", "存檔"), tr(ui, "新游戏", "新遊戲"), tr(ui, "继续", "繼續"),
        tr(ui, "退出", "離開")};
    for (int i = 0; i < MENU_COUNT; ++i) {
        if (i == MENU_NEW_GAME && !ui->campaign.start_save[0]) continue;
        bool selected = i == ui->selected;
        bool enabled = menu_enabled(ui, i);
        int y = menu_row(ui, i);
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

static bool can_open_scene(const setup *ui) {
    return ui->campaign_ready && ui->page == DESKTOP_SNAPSHOT && !ui->save_entry && !ui->session.pending &&
           ui->session.active.detail.cells;
}

static bool uses_configured_enemy(const setup *ui) {
    return ui->battle.enemy != FDPS_ENEMY_DEFAULT && !(ui->rules && ui->rules->choose_enemy_action);
}

static bool scene_round_ready(const setup *ui, bool player_only) {
    if (uses_configured_enemy(ui)) return fdps_session_configured_round_ready(&ui->session, player_only);
    return player_only ? fdps_session_player_phase_ready(&ui->session) : fdps_session_round_ready(&ui->session);
}

static bool can_start_enemy_phase(const setup *ui) {
    return (uses_configured_enemy(ui) || (ui->rules && ui->rules->choose_enemy_action)) && scene_round_ready(ui, true);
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

static bool draw_tile_preview(setup *ui, const fdps_tile_preview *tile, int x, int y, int scale) {
    if (!tile) return true;
    const int side = FDPS_TILE_PREVIEW_SIDE;
    if (!ui->tile_preview) {
        ui->tile_preview = create_scene_texture(ui, SDL_TEXTUREACCESS_STATIC, side, side);
        if (!ui->tile_preview) return false;
    }
    const int size = scale * side;
    const SDL_FRect frame = {(float)x, (float)y, (float)size, (float)size};
    fill(ui, x - 1, y - 1, size + 2, size + 2, rule);
    fill(ui, x, y, size, size, panel);
    return SDL_UpdateTexture(ui->tile_preview, NULL, tile->rgba, 4 * side) &&
           SDL_RenderTexture(ui->renderer, ui->tile_preview, NULL, &frame);
}

static bool draw_scene_dialogue(setup *ui, int y, const char *label) {
    const scene_dialogue *dialogue = &ui->dialogue;
    if (dialogue->speaker != FDPS_TEXT_NO_SPEAKER) {
        const int speaker_y = y - FDPS_TILE_PREVIEW_SIDE - 8;
        const unsigned speaker = dialogue->speaker;
        const fdps_tile_preview *icon = fdps_resume_icon_at(&ui->session.active, speaker);
        char line[64];
        fill(ui, DIALOGUE_X - 8, speaker_y - 4, DIALOGUE_W + 16, FDPS_TILE_PREVIEW_SIDE + 4, panel);
        if (!draw_tile_preview(ui, icon, DIALOGUE_X, speaker_y, 1)) return false;
        SDL_snprintf(line, sizeof(line), tr(ui, "说话单位 %u", "說話單位 %u"), speaker);
        text(ui, DIALOGUE_X + FDPS_TILE_PREVIEW_SIDE + 8, speaker_y + 4, DIALOGUE_W - 32, gold, line);
    }
    fill(ui, DIALOGUE_X - 8, y - 8, DIALOGUE_W + 16, DIALOGUE_H + 16, panel);
    const SDL_FRect target = {DIALOGUE_X, (float)y, DIALOGUE_W, DIALOGUE_H};
    if (!SDL_RenderTexture(ui->renderer, dialogue->texture, NULL, &target)) return false;
    const char *next = tr(ui, "继续", "繼續");
    if (dialogue->next.word != FDPS_TEXT_END) next = tr(ui, "下一页", "下一頁");
    else if (dialogue->kind == SCENE_DIALOGUE_OUTRO) next = tr(ui, "继续过关", "繼續過關");
    else if (dialogue->kind == SCENE_DIALOGUE_TAVERN) next = tr(ui, "返回", "返回");
    button(ui, 28, FOOT, BUTTON_WIDTH, next, highlight, ink);
    button(ui, 162, FOOT, BUTTON_WIDTH, tr(ui, "跳过", "跳過"), panel, ink);
    text(ui, SCENE_ROUTE_X + 9, FOOT + 6, 160, gold, label);
    return SDL_RenderPresent(ui->renderer);
}

static void blit_scene_art(uint8_t *destination, size_t pitch, const fdps_tile_preview *image) {
    if (!image) return;
    const int side = FDPS_TILE_PREVIEW_SIDE;
    for (int y = 0; y < SCENE_ART_SIZE; ++y) {
        size_t row = (size_t)(y * side / SCENE_ART_SIZE) * side;
        for (int x = 0; x < SCENE_ART_SIZE; ++x) {
            const uint8_t *pixel = &image->rgba[4u * (row + x * side / SCENE_ART_SIZE)];
            if (pixel[3]) SDL_memcpy(destination + (size_t)y * pitch + x * 4, pixel, 4);
        }
    }
}

static void blit_phase_art(uint8_t *destination, const fdps_tile_preview *image) {
    if (!image) return;
    const int side = FDPS_TILE_PREVIEW_SIDE;
    for (int y = 0; y < SCENE_ART_SIZE; ++y) {
        size_t row = (size_t)(y * side / SCENE_ART_SIZE) * side;
        for (int x = 0; x < SCENE_ART_SIZE; ++x) {
            size_t pixel = row + x * side / SCENE_ART_SIZE;
            if (image->rgba[4 * pixel + 3]) destination[y * VGA_W + x] = image->indices[pixel];
        }
    }
}

static void build_phase_background(const fdps_session *session, scene_phase *phase) {
    const fdps_resume_state *scene = &session->active;
    const fdps_grid_view view = fdps_session_grid_view(session, VGA_W / SCENE_CELL, VGA_H / SCENE_CELL);
    unsigned left = (VGA_W - view.width * SCENE_CELL) / 2 + SCENE_ART_INSET;
    unsigned top = (VGA_H - view.height * SCENE_CELL) / 2 + SCENE_ART_INSET;
    for (unsigned row = 0; row < view.height; ++row) {
        for (unsigned col = 0; col < view.width; ++col) {
            unsigned x = view.x + col, y = view.y + row;
            uint8_t *art = phase->background + (top + row * SCENE_CELL) * VGA_W + left + col * SCENE_CELL;
            blit_phase_art(art, fdps_resume_tile_at(scene, x, y));
            const fdps_saved_unit *actor = fdps_session_actor_at(session, x, y);
            if (actor) blit_phase_art(art, fdps_resume_icon_at(scene, (unsigned)(actor - scene->snapshot.actors)));
        }
    }
}

static bool upload_phase_frame(scene_phase *phase, const fdps_saf *clip, const fdps_saf_frame *frame) {
    SDL_memcpy(phase->pixels, phase->background, sizeof(phase->pixels));
    if (fdps_saf_blit_frame(clip, frame, phase->pixels, VGA_W, VGA_H, VGA_W, sizeof(phase->pixels),
                            phase->origin, phase->origin, &phase->palette) != FDPS_SAF_BLIT_OK)
        return SDL_SetError("Cannot compose SAF phase frame");
    return upload_indexed_texture(phase->texture, phase->pixels, phase->colors, VGA_W, VGA_H);
}

static scene_position scene_position_now(const setup *ui) {
    const scene_move *movement = &ui->movement;
    if (!movement->cells) return (scene_position){.cursor = fdps_session_cursor(&ui->session)};

    /* 路线从目标向起点存放。演出只读取已提交行动的路线副本。 */
    const Uint64 elapsed = SDL_GetTicks() - movement->start;
    const Uint64 progress = SDL_min(elapsed, movement->duration) * (movement->length - 1);
    const size_t step = SDL_min((size_t)(progress / movement->duration), movement->length - 2);
    const fdps_saved_cell from = movement->cells[movement->length - 1 - step];
    const fdps_saved_cell to = movement->cells[movement->length - 2 - step];
    const int offset = (int)((progress - step * movement->duration) * SCENE_CELL / movement->duration);
    return (scene_position){.cursor = offset < SCENE_CELL / 2 ? from : to, .actor = movement->actor,
                            .x = from.x * SCENE_CELL + (to.x - from.x) * offset,
                            .y = from.y * SCENE_CELL + (to.y - from.y) * offset};
}

static void draw_actor_marker(setup *ui, const fdps_saved_unit *actor, int x, int y) {
    /* 阵营色块在图标下方，避开上方的路线标记。 */
    fill(ui, x + 2, y + 15, 5, 5, canvas);
    fill(ui, x + 3, y + 16, 3, 3, actor->side ? mint : alert);
}

static bool draw_scene_cells(setup *ui, fdps_grid_view view, scene_position position) {
    if (!ui->scene_grid) {
        ui->scene_grid = create_scene_texture(ui, SDL_TEXTUREACCESS_STREAMING,
                                              SCENE_COLUMNS * SCENE_CELL, SCENE_ROWS * SCENE_CELL);
        if (!ui->scene_grid) return false;
    }
    const SDL_Rect region = {0, 0, (int)view.width * SCENE_CELL, (int)view.height * SCENE_CELL};
    void *pixels;
    int pitch;
    if (!SDL_LockTexture(ui->scene_grid, &region, &pixels, &pitch)) return false;
    if (!pixels || pitch < region.w * 4) {
        SDL_UnlockTexture(ui->scene_grid);
        return SDL_SetError("Scene grid texture has an invalid pitch");
    }
    for (int y = 0; y < region.h; ++y)
        SDL_memset((uint8_t *)pixels + (size_t)y * pitch, 0, (size_t)region.w * 4);

    const fdps_resume_state *scene = &ui->session.active;
    const fdps_saved_unit *visible[FDPS_SAVE_ACTOR_CAPACITY];
    unsigned visible_count = 0;
    for (unsigned row = 0; row < view.height; ++row) {
        for (unsigned col = 0; col < view.width; ++col) {
            unsigned map_x = view.x + col, map_y = view.y + row;
            int x = (int)col * SCENE_CELL, y = (int)row * SCENE_CELL;
            bool selected = map_x == position.cursor.x && map_y == position.cursor.y;
            fill(ui, SCENE_GRID_X + x, SCENE_GRID_Y + y, SCENE_CELL - 1, SCENE_CELL - 1,
                 selected ? gold : highlight);
            fdps_route_cell_kind kind = fdps_session_route_cell(&ui->session, map_x, map_y);
            if (kind == FDPS_ROUTE_TRANSIT)
                fill(ui, SCENE_GRID_X + x + 5, SCENE_GRID_Y + y + SCENE_CELL - 2, SCENE_CELL - 11, 1, muted);
            else if (kind != FDPS_ROUTE_NONE)
                fill(ui, SCENE_GRID_X + x, SCENE_GRID_Y + y + SCENE_CELL - 2, SCENE_CELL - 1, 1,
                     kind == FDPS_ROUTE_CONTROL_STOP ? alert : mint);
            uint8_t *art = (uint8_t *)pixels + (size_t)(y + SCENE_ART_INSET) * pitch + 4 * (x + SCENE_ART_INSET);
            blit_scene_art(art, (size_t)pitch, fdps_resume_tile_at(scene, map_x, map_y));
            const fdps_saved_unit *actor = fdps_session_actor_at(&ui->session, map_x, map_y);
            if (actor && actor != position.actor) {
                unsigned index = (unsigned)(actor - scene->snapshot.actors);
                blit_scene_art(art, (size_t)pitch, fdps_resume_icon_at(scene, index));
                visible[visible_count++] = actor;
            }
        }
    }
    const int move_x = position.x - (int)view.x * SCENE_CELL;
    const int move_y = position.y - (int)view.y * SCENE_CELL;
    const bool show_movement = position.actor && move_x >= 0 && move_y >= 0 &&
        move_x <= region.w - SCENE_CELL && move_y <= region.h - SCENE_CELL;
    if (show_movement) {
        unsigned index = (unsigned)(position.actor - scene->snapshot.actors);
        uint8_t *art = (uint8_t *)pixels + (size_t)(move_y + SCENE_ART_INSET) * pitch +
                       4 * (move_x + SCENE_ART_INSET);
        blit_scene_art(art, (size_t)pitch, fdps_resume_icon_at(scene, index));
    }
    SDL_UnlockTexture(ui->scene_grid);
    const SDL_FRect source = {0, 0, (float)region.w, (float)region.h};
    const SDL_FRect target = {SCENE_GRID_X, SCENE_GRID_Y, source.w, source.h};
    if (!SDL_RenderTexture(ui->renderer, ui->scene_grid, &source, &target)) return false;

    for (unsigned i = 0; i < visible_count; ++i) {
        const fdps_saved_unit *actor = visible[i];
        int x = SCENE_GRID_X + (int)(actor->cell.x - view.x) * SCENE_CELL;
        int y = SCENE_GRID_Y + (int)(actor->cell.y - view.y) * SCENE_CELL;
        draw_actor_marker(ui, actor, x, y);
    }
    if (show_movement) draw_actor_marker(ui, position.actor, SCENE_GRID_X + move_x, SCENE_GRID_Y + move_y);
    return true;
}

typedef struct {
    uint8_t slots[FDPS_BATTLE_SPELL_SLOTS];
    unsigned count, selected;
} scene_spell_choices;

static scene_spell_choices available_scene_spells(const setup *ui) {
    scene_spell_choices choices = {0};
    const fdps_saved_unit *caster = fdps_session_route_actor(&ui->session);
    for (unsigned i = 0; i < FDPS_BATTLE_SPELL_SLOTS; ++i) {
        if (!fdps_spell_available(&ui->battle.spells[i].spell, caster)) continue;
        if (i == ui->spell_slot) choices.selected = choices.count;
        choices.slots[choices.count++] = (uint8_t)i;
    }
    return choices;
}

static const fdps_spell *scene_spell(const setup *ui) {
    return ui->battle.spell_count ? &ui->battle.spells[ui->spell_slot].spell : &ui->battle.spell;
}

static bool has_boost_spells(const fdps_battle_config *battle) {
    if (battle->spell.boosts) return true;
    for (unsigned i = 0; i < FDPS_BATTLE_SPELL_SLOTS; ++i) {
        if (battle->spells[i].spell.boosts) return true;
    }
    return false;
}

static void draw_scene_spell_menu(setup *ui) {
    const scene_spell_choices choices = available_scene_spells(ui);
    const unsigned first = choices.selected / SCENE_SPELL_LIST_ROWS * SCENE_SPELL_LIST_ROWS;
    const unsigned end = SDL_min(choices.count, first + SCENE_SPELL_LIST_ROWS);
    const int x = SCENE_SPELL_LIST_X + 8, width = SCENE_SPELL_LIST_WIDTH - 16;
    char line[128];
    fill(ui, SCENE_SPELL_LIST_X, SCENE_GRID_Y, SCENE_SPELL_LIST_WIDTH,
         SCENE_SPELL_LIST_Y - SCENE_GRID_Y + (int)(end - first) * SCENE_SPELL_LIST_ROW + 8, footer);
    if (choices.count) {
        SDL_snprintf(line, sizeof(line), tr(ui, "法术列表 %u/%u   Tab 切换", "法術列表 %u/%u   Tab 切換"),
                     choices.selected + 1, choices.count);
    } else SDL_strlcpy(line, tr(ui, "没有可用法术", "沒有可用法術"), sizeof(line));
    text(ui, x + 9, SCENE_GRID_Y + 6, width - 18, gold, line);
    for (unsigned i = first; i < end; ++i) {
        const unsigned slot = choices.slots[i];
        const fdps_spell *spell = &ui->battle.spells[slot].spell;
        const char *kind = tr(ui, "伤害", "傷害");
        if (spell->kind == FDPS_SPELL_RECOVER) kind = tr(ui, "回复", "回復");
        else if (spell->kind == FDPS_SPELL_HINDER) kind = "限制";
        else if (spell->kind == FDPS_SPELL_DRAIN) kind = "吸收";
        else if (spell->kind == FDPS_SPELL_BOOST) kind = tr(ui, "强化", "強化");
        else if (spell->kind == FDPS_SPELL_DISPEL) kind = "解除";
        else if (spell->kind == FDPS_SPELL_REVIVE) kind = tr(ui, "复活", "復活");
        const unsigned length = fdps_spell_line_length(spell);
        const unsigned range = spell->landing_budget ? spell->landing_budget : spell->range;
        const char *label = length ? tr(ui, "法术 %u   %s   MP %u   单向 %u 格", "法術 %u   %s   MP %u   單向 %u 格") :
                                     tr(ui, "法术 %u   %s   MP %u   射程 %u", "法術 %u   %s   MP %u   射程 %u");
        if (spell->landing_budget)
            label = tr(ui, "法术 %u   %s   MP %u   本格射程 %u", "法術 %u   %s   MP %u   本格射程 %u");
        if (spell->radius_from_table) {
            SDL_snprintf(line, sizeof(line), tr(ui, "法术 %u   %s   MP %u   射程 %u   区域 %u",
                                                  "法術 %u   %s   MP %u   射程 %u   區域 %u"),
                         slot + 1, kind, (unsigned)spell->mp_cost, range, (unsigned)spell->radius);
        } else SDL_snprintf(line, sizeof(line), label, slot + 1, kind, (unsigned)spell->mp_cost, length ? length : range);
        button(ui, x, SCENE_SPELL_LIST_Y + (int)(i - first) * SCENE_SPELL_LIST_ROW, width, line,
               i == choices.selected ? highlight : panel, i == choices.selected ? ink : muted);
    }
    button(ui, 162, FOOT, BUTTON_WIDTH, "取消", panel, ink);
    if (choices.count) {
        const fdps_spell *selected = &ui->battle.spells[choices.slots[choices.selected]].spell;
        const char *label = selected->landing_budget ? tr(ui, "F9 预览", "F9 預覽") : tr(ui, "F9 选目标", "F9 選目標");
        button(ui, SCENE_SPELL_X, FOOT, BUTTON_WIDTH, label, panel, ink);
    }
}

static bool draw_scene_grid(setup *ui, scene_position position) {
    const fdps_session *session = &ui->session;
    const fdps_resume_state *scene = &session->active;
    const fdps_resume_detail *detail = &scene->detail;
    const fdps_saved_cell cursor = position.cursor;
    const fdps_grid_view view = fdps_session_grid_view_at(session, cursor, SCENE_COLUMNS, SCENE_ROWS);
    if (!view.width || !view.height) return true;

    char line[112];
    SDL_snprintf(line, sizeof(line), "DTL %u x %u  (%u, %u)", detail->width, detail->height, view.x, view.y);
    text(ui, 324, 190, 350, muted, line);
    if (cursor.x < detail->width && cursor.y < detail->height) {
        uint8_t cell = detail->cells[(size_t)cursor.y * detail->width + cursor.x];
        SDL_snprintf(line, sizeof(line), "0x%02X", (unsigned)cell);
        text(ui, 694, 190, 90, muted, line);
    }
    const fdps_tile_attribute *attr = fdps_resume_attribute_at(&scene->layers[0], cursor.x, cursor.y);
    if (attr) {
        SDL_snprintf(line, sizeof(line), "ATR 0x%02X", (unsigned)attr->flags);
        text(ui, 694, 169, 90, muted, line);
    }
    if (!draw_scene_cells(ui, view, position)) return false;
    uint8_t item_id;
    fdps_recovery gain;
    const fdps_item_kind item_kind = ui->snapshot_notice ? FDPS_ITEM_NONE : fdps_session_item_preview(session, &item_id, &gain);
    const unsigned targets = fdps_session_target_count(session);
    const bool casting = fdps_session_has_spell_targets(session);
    const fdps_spell *spell = scene_spell(ui);
    const bool landing_spell = casting && spell->landing_budget;
    if (targets || casting) {
        if (targets) {
            for (unsigned y = view.y; y < view.y + view.height; ++y)
                for (unsigned x = view.x; x < view.x + view.width; ++x)
                    if (fdps_session_target_cell(session, x, y))
                        fill(ui, SCENE_GRID_X + (int)(x - view.x) * SCENE_CELL + 2,
                             SCENE_GRID_Y + (int)(y - view.y) * SCENE_CELL + 2, SCENE_CELL - 5, 3, gold);
        }
        const bool area_spell = casting &&
                                (landing_spell || spell->radius || spell->radius_from_table || fdps_spell_line_length(spell));
        fdps_spell_effect effects[FDPS_SAVE_ACTOR_CAPACITY];
        const unsigned affected = casting ? fdps_session_spell_effects(session, effects) : 0;
        unsigned immune = 0;
        for (unsigned i = 0; i < affected; ++i) {
            if (effects[i].immune) {
                ++immune;
                continue;
            }
            const fdps_saved_cell cell = effects[i].cell;
            if (area_spell && cell.x >= view.x && cell.y >= view.y && cell.x < view.x + view.width && cell.y < view.y + view.height)
                fill(ui, SCENE_GRID_X + (int)(cell.x - view.x) * SCENE_CELL + 2,
                     SCENE_GRID_Y + (int)(cell.y - view.y) * SCENE_CELL + SCENE_CELL - 3, SCENE_CELL - 5, 3, mint);
        }
        if (!ui->snapshot_notice && !item_kind) {
            const char *label = casting ? tr(ui, "法术目标 %u", "法術目標 %u") :
                                          tr(ui, "攻击目标 %u", "攻擊目標 %u");
            size_t length = 0;
            line[0] = '\0';
            if (landing_spell) length = SDL_strlcpy(line, "本格施法", sizeof(line));
            else append_fmt(line, sizeof(line), &length, label, targets);
            if (area_spell)
                append_fmt(line, sizeof(line), &length, tr(ui, "   影响 %u", "   影響 %u"), affected - immune);
            if (affected && spell->kind == FDPS_SPELL_REVIVE)
                length = SDL_min(sizeof(line) - 1, SDL_strlcat(line, tr(ui, "   复活", "   復活"), sizeof(line)));
            const fdps_spell_effect center = affected ? effects[0] : (fdps_spell_effect){0};
            const bool drain = spell->kind == FDPS_SPELL_DRAIN;
            const bool damage = drain || (spell->kind == FDPS_SPELL_DAMAGE && (landing_spell || spell->damage_from_table));
            unsigned hp = damage ? center.damage : center.recovery.hp;
            unsigned hp_min = damage ? center.damage_min : center.recovery_hp_min;
            unsigned mp = drain ? center.mp_loss : center.recovery.mp;
            unsigned boosts = center.boosts;
            if (landing_spell) {
                for (unsigned i = 1; i < affected; ++i) {
                    hp += effects[i].damage;
                    hp_min += effects[i].damage_min;
                    mp += effects[i].mp_loss;
                    boosts |= effects[i].boosts;
                }
                if (hp || mp || (affected && spell->damage_from_table))
                    length = SDL_min(sizeof(line) - 1, SDL_strlcat(line, tr(ui, "   合计", "   合計"), sizeof(line)));
            }
            const char sign = damage ? '-' : '+';
            if ((damage || hp_min) && hp_min < hp)
                append_fmt(line, sizeof(line), &length, "   HP %c%u~%u", sign, hp_min, hp);
            else if (hp || (affected && spell->damage_from_table))
                append_fmt(line, sizeof(line), &length, "   HP %c%u", sign, hp);
            if (mp) append_fmt(line, sizeof(line), &length, "   MP %c%u", sign, mp);
            if (affected > immune && spell->kind == FDPS_SPELL_HINDER)
                SDL_strlcat(line, tr(ui, "   本回合无法行动", "   本回合無法行動"), sizeof(line));
            if (immune) {
                size_t used = SDL_strlen(line);
                append_fmt(line, sizeof(line), &used, "   免疫 %u", immune);
            }
            if (boosts) {
                const char *label = spell->kind == FDPS_SPELL_BOOST ? tr(ui, "   强化", "   強化") : "   解除";
                SDL_strlcat(line, label, sizeof(line));
                if (boosts & FDPS_BOOST_ATTACK)
                    SDL_strlcat(line, tr(ui, " 攻击", " 攻擊"), sizeof(line));
                if (boosts & FDPS_BOOST_DEFENSE)
                    SDL_strlcat(line, tr(ui, " 防御", " 防禦"), sizeof(line));
                if (boosts & FDPS_BOOST_ACCURACY)
                    SDL_strlcat(line, " 命中/回避", sizeof(line));
            }
            if (casting && affected && spell->has_hit_chance) {
                size_t used = SDL_strlen(line);
                append_fmt(line, sizeof(line), &used, "   命中 %u%%", (unsigned)spell->hit_chance);
            }
            fdps_attack_forecast attack;
            if (!casting && !(ui->rules && ui->rules->resolve_attack) && fdps_session_attack_forecast(session, &attack)) {
                size_t used = SDL_strlen(line);
                append_fmt(line, sizeof(line), &used,
                           tr(ui, "   命中 %u%%   暴击 %u%%   HP -%u", "   命中 %u%%   暴擊 %u%%   HP -%u"),
                           (unsigned)attack.hit_chance, (unsigned)attack.critical_chance,
                           (unsigned)attack.damage_min);
                if (attack.damage_min < attack.damage_max)
                    append_fmt(line, sizeof(line), &used, "~%u", (unsigned)attack.damage_max);
                if (attack.strikes > 1) SDL_strlcat(line, tr(ui, "   连击 2 次", "   連擊 2 次"), sizeof(line));
            }
            SDL_strlcat(line, "   Esc 取消", sizeof(line));
            text(ui, SCENE_GRID_X, 102, WIDTH - 88, gold, line);
        }
    } else if (session->route && !ui->snapshot_notice) {
        fdps_route_cell_kind kind = fdps_session_route_cell(session, cursor.x, cursor.y);
        const fdps_saved_cell *cells;
        size_t length = fdps_session_route_cells(session, &cells);
        for (size_t i = 0; i < length; ++i) {
            unsigned x = cells[i].x, y = cells[i].y;
            if (x < view.x || y < view.y || x >= view.x + view.width || y >= view.y + view.height) continue;
            fill(ui, SCENE_GRID_X + (int)(x - view.x) * SCENE_CELL + 2,
                 SCENE_GRID_Y + (int)(y - view.y) * SCENE_CELL + 2, SCENE_CELL - 5, 3, mint);
        }
        if (!item_kind) {
            if (length) {
                unsigned cost, budget, steps = (unsigned)(length - 1);
                const char *end = kind == FDPS_ROUTE_CONTROL_STOP ? tr(ui, "   须停留", "   須停留") : "";
                if (fdps_session_route_movement(session, &cost, &budget))
                    SDL_snprintf(line, sizeof(line), tr(ui, "距离 %u 格   MOV %u/%u%s   Esc 取消",
                                                          "距離 %u 格   MOV %u/%u%s   Esc 取消"), steps, cost, budget, end);
                else SDL_snprintf(line, sizeof(line), tr(ui, "距离 %u 格%s   Esc 取消", "距離 %u 格%s   Esc 取消"), steps, end);
                text(ui, SCENE_GRID_X, 102, WIDTH - 88, kind == FDPS_ROUTE_CONTROL_STOP ? alert : mint, line);
            } else if (kind == FDPS_ROUTE_TRANSIT) {
                text(ui, SCENE_GRID_X, 102, WIDTH - 88, muted, tr(ui, "仅可经过   Esc 取消", "僅可經過   Esc 取消"));
            } else text(ui, SCENE_GRID_X, 102, WIDTH - 88, alert, attr
                        ? tr(ui, "无可用路线   Esc 取消", "無可用路線   Esc 取消")
                        : tr(ui, "请选择战场内目标   Esc 取消", "請選擇戰場內目標   Esc 取消"));
        }
    } else if (!session->route && !ui->snapshot_notice) {
        text(ui, SCENE_GRID_X, 102, WIDTH - 88, muted, tr(ui,
            "方向键或点击定位   PgUp/PgDn 切换单位   Space 路线预览",
            "方向鍵或點擊定位   PgUp/PgDn 切換單位   Space 路線預覽"));
    }
    if (item_kind) {
        if (item_kind == FDPS_ITEM_GIVE)
            SDL_snprintf(line, sizeof(line), "物品 %u   交接   Esc 取消", (unsigned)item_id);
        else if (item_kind == FDPS_ITEM_EQUIP)
            SDL_snprintf(line, sizeof(line), tr(ui, "物品 %u   换装   Esc 取消", "物品 %u   換裝   Esc 取消"),
                         (unsigned)item_id);
        else if (item_kind == FDPS_ITEM_DISCARD) {
            const char *equipped = fdps_session_item_preview_equipped(session) ? tr(ui, "   已装备", "   已裝配") : "";
            SDL_snprintf(line, sizeof(line), tr(ui, "物品 %u   弃置%s   Esc 取消", "物品 %u   棄置%s   Esc 取消"),
                         (unsigned)item_id, equipped);
        } else if (gain.hp && gain.mp)
            SDL_snprintf(line, sizeof(line), "物品 %u   HP +%u   MP +%u   Esc 取消",
                         (unsigned)item_id, (unsigned)gain.hp, (unsigned)gain.mp);
        else
            SDL_snprintf(line, sizeof(line), "物品 %u   %s +%u   Esc 取消", (unsigned)item_id,
                         gain.mp ? "MP" : "HP", (unsigned)(gain.mp ? gain.mp : gain.hp));
        text(ui, SCENE_GRID_X, 102, WIDTH - 88, gold, line);
    }

    size_t length = SDL_strlcpy(line, "MPL", sizeof(line));
    for (unsigned i = 0; i < scene->layer_count; ++i) {
        const fdps_resume_layer *layer = &scene->layers[i];
        if (cursor.x >= layer->width || cursor.y >= layer->height) continue;
        unsigned tile = layer->tiles[(size_t)cursor.y * layer->width + cursor.x];
        append_fmt(line, sizeof(line), &length, " %u=%u", i, tile);
    }
    if (length > 3) text(ui, SCENE_GRID_X, 448, 470, muted, line);
    const fdps_saved_unit *actor = position.actor;
    if (ui->spell_menu || landing_spell) actor = fdps_session_route_actor(session);
    if (!actor && !fdps_session_target_pair(session, NULL, &actor))
        actor = fdps_session_actor_at(session, cursor.x, cursor.y);
    if (actor) {
        unsigned index = (unsigned)(actor - scene->snapshot.actors);
        SDL_snprintf(line, sizeof(line), "%s %u  SIDE %u  ICON %u",
                     tr(ui, "单位", "單位"), index, (unsigned)actor->side, (unsigned)actor->icon_id);
        text(ui, 520, 448, 276, ink, line);
        SDL_snprintf(line, sizeof(line), "HP %u", (unsigned)fdps_save_unit_hp(actor));
        text(ui, 610, 169, 80, ink, line);
        if (ui->battle.spell.mp_cost || ui->battle.spell_count || ui->battle.heal_item.restore_mp) {
            SDL_snprintf(line, sizeof(line), "MP %u", (unsigned)fdps_save_unit_mp(actor));
            text(ui, 610, 190, 80, ink, line);
        }
        if (session->experience_per_action && actor->side == FDPS_PLAYER_SIDE && actor->level &&
            actor->icon_id < FDPS_GROWTH_RECORD_COUNT) {
            SDL_snprintf(line, sizeof(line), tr(ui, "等级 %u   EXP %u", "等級 %u   EXP %u"),
                         (unsigned)actor->level, (unsigned)actor->experience);
            text(ui, 520, 207, 276, ink, line);
        }
        if (actor->side == FDPS_PLAYER_SIDE && (session->experience_per_action || ui->battle.promotion.min_level))
            draw_base_stats(ui, 44, 207, actor, NULL);
        if (has_boost_spells(&ui->battle) ||
            (actor->side == FDPS_PLAYER_SIDE && (session->experience_per_action || ui->battle.promotion.min_level ||
             ui->battle.equip_item.kind || ui->battle.discard_item.kind)))
            draw_combat_stats(ui, 44, 169, actor, ink);
        if (!position.actor && (actor->flags & FDPS_SAVED_UNIT_ACTED))
            text(ui, 520, 169, 166, gold, tr(ui, "已行动", "已行動"));
        if (session->weapon_effects && actor->action_lock) {
            SDL_snprintf(line, sizeof(line), "限制 %u", (unsigned)actor->action_lock);
            text(ui, 520, 190, 90, gold, line);
        }
        if (session->weapon_effects && actor->poison_turns) {
            SDL_snprintf(line, sizeof(line), "中毒 %u", (unsigned)actor->poison_turns);
            text(ui, 690, 207, 106, gold, line);
        }
    }
    return draw_tile_preview(ui, fdps_resume_tile_at(scene, cursor.x, cursor.y), SCENE_TILE_X, SCENE_TILE_Y, 2);
}

static bool snapshot_starts_scene(const setup *ui) {
    return ui->page == DESKTOP_CONTINUE || ui->page == DESKTOP_NEW_GAME;
}

static int snapshot_control_count(const setup *ui) {
    return ui->session.pending || snapshot_starts_scene(ui) ? SNAPSHOT_BACK : SNAPSHOT_COUNT;
}

static bool draw_snapshot(setup *ui) {
    const fdps_session *session = &ui->session;
    bool scene = ui->page == DESKTOP_SCENE;
    bool pending = !scene && session->pending;
    bool starting = snapshot_starts_scene(ui);
    bool advancing = ui->page == DESKTOP_NEXT_STAGE;
    const scene_position position = scene ? scene_position_now(ui) : (scene_position){0};
    fill(ui, 0, 0, WIDTH, HEIGHT, canvas);
    const char *title = tr(ui, "存档", "存檔");
    if (scene) title = tr(ui, "战场状态", "戰場狀態");
    if (ui->page == DESKTOP_CONTINUE) title = tr(ui, "继续", "繼續");
    if (ui->page == DESKTOP_NEW_GAME) title = tr(ui, "新游戏", "新遊戲");
    if (advancing) title = tr(ui, "过关", "過關");
    fd_setup_text(ui->renderer, ui->font, 28, 29, 280, 2, ink, title);
    fill(ui, 28, 82, WIDTH - 56, 1, rule);
    if (!scene && !advancing)
        path_text(ui, 28, 98, WIDTH - 56,
                  ui->page == DESKTOP_NEW_GAME ? ui->campaign.start_save : fdps_save_path(&ui->paths));
    fill(ui, 28, 132, WIDTH - 56, scene ? 336 : 140, panel);

    char line[120];
    if (ui->disc.active) {
        SDL_snprintf(line, sizeof(line), "CD%d", ui->disc.active);
        text(ui, 694, 148, 90, mint, line);
    } else text(ui, 694, 148, 90, muted, tr(ui, "未挂载", "未掛載"));
    if (session->active.detail.cells) {
        const fdps_saved_active_header *head = &session->active.snapshot.header;
        const fdps_saved_cell cursor = scene ? position.cursor : head->cursor;
        SDL_snprintf(line, sizeof(line), "%s %u", tr(ui, "关卡", "關卡"), (unsigned)head->stage);
        text(ui, 44, 148, 120, ink, line);
        SDL_snprintf(line, sizeof(line), "%s %u", tr(ui, "回合", "回合"), (unsigned)head->turn);
        text(ui, 184, 148, 120, ink, line);
        SDL_snprintf(line, sizeof(line), "%s %u", tr(ui, "单位", "單位"), (unsigned)head->actor_count);
        text(ui, 324, 148, 120, ink, line);
        SDL_snprintf(line, sizeof(line), "%s (%u, %u)", tr(ui, "光标", "游標"),
                     (unsigned)cursor.x, (unsigned)cursor.y);
        text(ui, 44, 190, 240, ink, line);
        if (!scene && !pending && !ui->save_entry) {
            if (fdps_session_has_acted_unit(session))
                text(ui, 44, 231, 360, alert, tr(ui, "单位已行动，暂无法保存", "單位已行動，暫無法儲存"));
            else if (ui->page != DESKTOP_SCENE_SAVE)
                text(ui, 44, 231, 360, muted, tr(ui, "方向键调整光标", "方向鍵調整游標"));
        }
    } else if (session->loaded_slot) {
        const fdps_saved_manual_header *head = &session->manual.header;
        SDL_snprintf(line, sizeof(line), "%s %u", tr(ui, "关卡", "關卡"), (unsigned)head->stage);
        text(ui, 44, 148, 120, ink, line);
        SDL_snprintf(line, sizeof(line), "%s %u", tr(ui, "角色", "角色"), (unsigned)head->roster_count);
        text(ui, 184, 148, 120, ink, line);
        SDL_snprintf(line, sizeof(line), "%s %u", tr(ui, "来源手工槽", "來源手工槽"), session->loaded_slot);
        text(ui, 44, 190, 240, ink, line);
    } else text(ui, 44, 148, 440, muted, tr(ui, "尚未读取存档", "尚未讀取存檔"));

    if (pending) {
        const fdps_saved_active_header *target = fdps_resume_pending_active_header(session->pending);
        if (target) {
            SDL_snprintf(line, sizeof(line), tr(ui, "目标关卡 %u  回合 %u", "目標關卡 %u  回合 %u"),
                         (unsigned)target->stage, (unsigned)target->turn);
            text(ui, 44, 282, WIDTH - 88, gold, line);
        }
        SDL_snprintf(line, sizeof(line), "%s CD%d", tr(ui, "需要", "需要"), session->target_disc);
        text(ui, 44, 314, 128, gold, line);
        const char *directory = fdps_resume_selected_directory(session->pending);
        path_text(ui, 180, 314, WIDTH - 224,
                  directory ? directory : fdps_disc_directory(&ui->disc, session->target_disc));
    }
    if (ui->snapshot_notice)
        text(ui, 44, scene ? 94 : 350, WIDTH - 88, ui->snapshot_error[0] ? alert : mint, ui->snapshot_notice);
    if (ui->snapshot_error[0]) text(ui, 44, scene ? 114 : 380, WIDTH - 88, alert, ui->snapshot_error);

    if (scene) {
        if (!draw_scene_grid(ui, position)) return false;
        if (ui->phase) {
            const SDL_FRect target = {SCENE_PHASE_X, SCENE_PHASE_Y, VGA_W, VGA_H};
            if (!SDL_RenderTexture(ui->renderer, ui->phase->texture, NULL, &target)) return false;
            if (ui->phase->kind == SCENE_PHASE_OUTRO ||
                (ui->phase->kind == SCENE_PHASE_EVENT && ui->event_trigger == BATTLE_EVENT_VICTORY)) {
                text(ui, SCENE_ROUTE_X + 9, FOOT + 6, 160, gold, tr(ui, "过关演出", "過關演出"));
            } else if (ui->phase->kind == SCENE_PHASE_SPELL) {
                text(ui, SCENE_ROUTE_X + 9, FOOT + 6, 160, gold, tr(ui, "法术演出", "法術演出"));
            } else if (ui->phase->kind == SCENE_PHASE_EVENT) {
                const char *label = ui->event_trigger == BATTLE_EVENT_CELL ? tr(ui, "行动演出", "行動演出") : "回合演出";
                text(ui, SCENE_ROUTE_X + 9, FOOT + 6, 160, gold, label);
            } else if (ui->phase->playback.sfx.saf &&
                       (ui->phase->clip_count == 2 || ui->phase->kind == SCENE_PHASE_ATTACK)) {
                const size_t clip = (size_t)(ui->phase->playback.sfx.saf - ui->phase->clips);
                const bool counter = clip >= ui->phase->attack_clips;
                const char *label;
                if (ui->phase->kind == SCENE_PHASE_PREVIEW)
                    label = counter ? tr(ui, "反击预览", "反擊預覽") : tr(ui, "攻击预览", "攻擊預覽");
                else label = counter ? tr(ui, "反击", "反擊") : tr(ui, "攻击", "攻擊");
                const size_t first = counter ? ui->phase->attack_clips : 0;
                const size_t count = counter ? ui->phase->clip_count - first : ui->phase->attack_clips;
                if (count > 1) {
                    SDL_snprintf(line, sizeof(line), "%s %zu/%zu", label, clip - first + 1, count);
                    label = line;
                }
                text(ui, SCENE_ROUTE_X + 9, FOOT + 6, 160, gold, label);
            }
        } else if (ui->dialogue.texture) {
            const char *label = ui->event_trigger == BATTLE_EVENT_CELL ? tr(ui, "行动对白", "行動對白") : tr(ui, "回合对白", "回合對白");
            if (ui->dialogue.kind == SCENE_DIALOGUE_ENTRY) label = tr(ui, "入场对白", "入場對白");
            if (ui->dialogue.kind == SCENE_DIALOGUE_OUTRO || ui->event_trigger == BATTLE_EVENT_VICTORY)
                label = tr(ui, "过关对白", "過關對白");
            return draw_scene_dialogue(ui, DIALOGUE_Y, label);
        }
        if (position.actor || ui->phase || ui->enemy_phase) {
            button(ui, 28, FOOT, BUTTON_WIDTH, tr(ui, "存档", "存檔"), panel, muted);
            if (position.actor || ui->phase) button(ui, 162, FOOT, BUTTON_WIDTH, "Esc 完成", panel, ink);
            else text(ui, 171, FOOT + 6, BUTTON_WIDTH, gold, tr(ui, "敌方行动", "敵方行動"));
            return SDL_RenderPresent(ui->renderer);
        }
        if (ui->spell_menu) {
            draw_scene_spell_menu(ui);
            return SDL_RenderPresent(ui->renderer);
        }
        const fdps_item_kind item_kind = fdps_session_item_preview(session, NULL, NULL);
        const bool item_pending = item_kind != FDPS_ITEM_NONE;
        const bool save_enabled = !item_pending && !ui->stage_victory;
        button(ui, 28, FOOT, BUTTON_WIDTH, tr(ui, "存档", "存檔"), save_enabled ? highlight : panel,
               save_enabled ? ink : muted);
        if (save_enabled) fill(ui, 28, FOOT + 25, BUTTON_WIDTH, 3, gold);
        const char *back = session->route ? tr(ui, "取消预览", "取消預覽") : "返回";
        if (item_kind == FDPS_ITEM_EQUIP) back = tr(ui, "取消换装", "取消換裝");
        else if (item_kind == FDPS_ITEM_DISCARD) back = tr(ui, "取消弃置", "取消棄置");
        else if (item_pending) back = "取消使用";
        button(ui, 162, FOOT, BUTTON_WIDTH, back, panel, ink);
        if (ui->stage_state == SCENE_STAGE_RETRY) {
            button(ui, SCENE_TARGET_X, FOOT, BUTTON_WIDTH, tr(ui, "F8 继续过关", "F8 繼續過關"), panel, ink);
        } else if (session->route) {
            bool enabled = fdps_session_can_commit_wait(session);
            bool targets = fdps_session_target_count(session) > 0;
            bool casting = fdps_session_has_spell_targets(session);
            const char *label = fdps_session_route_cells(session, NULL) == 1
                ? tr(ui, "F6 待机", "F6 待機") : tr(ui, "F6 到目标待机", "F6 到目標待機");
            if (!targets && !item_pending && !casting)
                button(ui, SCENE_ROUTE_X, FOOT, BUTTON_WIDTH, label, panel, enabled ? ink : muted);
            if (!item_pending && !casting && (enabled || targets)) {
                if (!targets) label = tr(ui, "F7 选目标", "F7 選目標");
                else {
                    const bool can_attack = ui->battle.strike || ui->session.stat_attacks ||
                                            (ui->rules && ui->rules->resolve_attack);
                    label = can_attack ? tr(ui, "F7 攻击", "F7 攻擊") : "F7 播放演出";
                }
                button(ui, SCENE_TARGET_X, FOOT, BUTTON_WIDTH, label, panel, ink);
            }
            if ((ui->battle.spell.mp_cost || ui->battle.spell_count) && (enabled || casting)) {
                label = casting ? "F9 施法" : tr(ui, "F9 选法术", "F9 選法術");
                button(ui, SCENE_SPELL_X, FOOT, BUTTON_WIDTH, label, panel, ink);
            }
            if (ui->battle.heal_item.kind && (enabled || item_kind == FDPS_ITEM_HEAL)) {
                label = item_pending ? tr(ui, "F10 确认使用", "F10 確認使用") : "F10 物品";
                button(ui, SCENE_ITEM_X, FOOT, BUTTON_WIDTH, label, panel, ink);
            }
            if (ui->battle.give_item.kind && (enabled || item_kind == FDPS_ITEM_GIVE)) {
                label = item_pending ? tr(ui, "F11 确认交接", "F11 確認交接") : "F11 交接";
                button(ui, SCENE_ITEM_X, SCENE_ITEM_ROW_Y, BUTTON_WIDTH, label, panel, ink);
            }
            if (ui->battle.equip_item.kind && (enabled || item_kind == FDPS_ITEM_EQUIP)) {
                label = item_pending ? tr(ui, "F3 确认换装", "F3 確認換裝") : tr(ui, "F3 换装", "F3 換裝");
                button(ui, SCENE_EQUIP_X, SCENE_ITEM_ROW_Y, BUTTON_WIDTH, label, panel, ink);
            }
            if (ui->battle.discard_item.kind && (enabled || item_kind == FDPS_ITEM_DISCARD)) {
                label = item_pending ? tr(ui, "F4 确认弃置", "F4 確認棄置") : tr(ui, "F4 弃置", "F4 棄置");
                button(ui, SCENE_DISCARD_X, SCENE_ITEM_ROW_Y, BUTTON_WIDTH, label, panel, ink);
            }
        } else {
            bool enabled = fdps_session_can_begin_route(session);
            button(ui, SCENE_ROUTE_X, FOOT, BUTTON_WIDTH, tr(ui, "路线预览", "路線預覽"), panel, enabled ? ink : muted);
            if (scene_round_ready(ui, false) || can_start_enemy_phase(ui))
                button(ui, SCENE_TARGET_X, FOOT, BUTTON_WIDTH, "F8 下一回合", panel, ink);
        }
        return SDL_RenderPresent(ui->renderer);
    }

    if (ui->page == DESKTOP_SNAPSHOT) {
        for (unsigned entry = 0; entry <= FDPS_SAVE_MANUAL_SLOTS; ++entry) {
            int x = 28 + (int)entry * (BUTTON_WIDTH + 8);
            bool selected = ui->save_entry == entry;
            SDL_snprintf(line, sizeof(line), "%u %s", entry,
                         entry ? tr(ui, "手工槽", "手工槽") : tr(ui, "活动快照", "活動快照"));
            button(ui, x, SNAPSHOT_ENTRY_Y, BUTTON_WIDTH, line, selected ? highlight : panel, pending ? muted : ink);
            if (selected) fill(ui, x, SNAPSHOT_ENTRY_Y + 25, BUTTON_WIDTH, 3, gold);
        }
    }

    const char *back = tr(ui, "返回", "返回");
    const char *second = starting ? back : tr(ui, "保存", "儲存");
    if (pending) second = tr(ui, "取消", "取消");
    const char *first = pending ? tr(ui, "确认读取", "確認讀取") : tr(ui, "读取", "讀取");
    if (advancing) first = tr(ui, "进入下一关", "進入下一關");
    const char *const actions[] = {first, second, back};
    int count = snapshot_control_count(ui);
    for (int i = 0; i < count; ++i) {
        bool selected = ui->selected == i;
        bool enabled = i != SNAPSHOT_SAVE || pending || starting || fdps_session_can_save(session, ui->save_entry);
        int x = 28 + i * (BUTTON_WIDTH + 8);
        button(ui, x, FOOT, BUTTON_WIDTH, actions[i], selected ? highlight : panel, enabled ? ink : muted);
        if (selected) fill(ui, x, FOOT + 25, BUTTON_WIDTH, 3, gold);
    }
    if (pending)
        button(ui, SNAPSHOT_SCENE_X, FOOT, BUTTON_WIDTH, tr(ui, "F5 选盘目录", "F5 選盤目錄"), panel, ink);
    else if (can_open_scene(ui))
        button(ui, SNAPSHOT_SCENE_X, FOOT, BUTTON_WIDTH, tr(ui, "F4 战场状态", "F4 戰場狀態"), panel, ink);
    return SDL_RenderPresent(ui->renderer);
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
    if (ending->original && ui->shader)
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
    if (ending->original)
        return SDL_RenderTexture(ui->renderer, ending->texture, NULL, NULL) && SDL_RenderPresent(ui->renderer);
    const SDL_FRect frame = {(WIDTH - VGA_W * 2) / 2, 64, VGA_W * 2, VGA_H * 2};
    fill(ui, 0, 0, WIDTH, HEIGHT, canvas);
    fd_setup_text(ui->renderer, ui->font, 28, 29, 280, 2, ink, tr(ui, "播放过场", "播放過場"));
    button(ui, 28, FOOT, BUTTON_WIDTH, tr(ui, "Esc 跳过", "Esc 跳過"), panel, ink);
    return SDL_RenderTexture(ui->renderer, ending->texture, NULL, &frame) && SDL_RenderPresent(ui->renderer);
}

static bool original_field_stage(const setup *ui, unsigned stage) {
    return fdps_has_id(direct_stages, sizeof(direct_stages), stage) ||
           (ui->original_program_known && fdps_has_id(program_stages, sizeof(program_stages), stage));
}

static bool original_field_active(const setup *ui) {
    return ui->field.scene && ui->page == DESKTOP_SCENE &&
           original_field_stage(ui, ui->session.active.snapshot.header.stage) &&
           (!ui->session.route || ui->field.frame.mode != FDPS_FIELD_FREE) &&
           !ui->phase && !ui->dialogue.texture && !ui->movement.cells && !ui->spell_menu &&
           ui->stage_state == SCENE_STAGE_IDLE;
}

static bool original_command_menu(fdps_field_mode mode) {
    return mode == FDPS_FIELD_UNIT_MENU || mode == FDPS_FIELD_SYSTEM_MENU;
}

static bool original_field_menu(const original_field *field) {
    return original_command_menu(field->frame.mode) || field->frame.mode == FDPS_FIELD_ITEM_MENU;
}

static bool original_field_panel(fdps_field_mode mode) {
    return mode == FDPS_FIELD_ITEM_LIST || mode == FDPS_FIELD_SPELL_LIST;
}

static bool original_field_moving(const original_field *field) {
    return field->defeat || field->fall || field->cure || field->map_spell || field->march || field->rest ||
           field->reward.phase != FIELD_REWARD_QUEUED ||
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
    if (field->fall) resume_frame_wait(&field->fall->wait, clock);
    if (field->march) resume_frame_wait(&field->march->wait, clock);
    if (field->defeat) resume_frame_wait(&field->defeat->dialogue_wait, clock);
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

/* 首关 sub_2EAB0 在 @0x2ec84 读时钟，约 5 µs 后进入 sub_2F240 的 DAC 回扫检查。 */
enum { FIELD_PALETTE_READ_US = 18, FIELD_PALETTE_DAC_US = 23, FIELD_PALETTE_UNCHANGED_US = 20 };

/* sub_2EAB0 @0x2eab0 决定换色后，由 sub_2F240 等回扫写 DAC，再记录时钟。 */
static bool cycle_terrain_palette(setup *ui, fd_vga_core *view, unsigned stage, bool wait_retrace,
                                  Uint64 *raster_start) {
    const bool measured = stage == 0 && raster_start && wait_retrace;
    const Uint64 read_ns = raster_start ? *raster_start + SDL_US_TO_NS(measured ? FIELD_PALETTE_READ_US : 0) : 0;
    const Uint64 clock = raster_start ? raster_tick(&ui->field, read_ns) : field_tick(&ui->field, SDL_GetTicks());
    uint8_t palette[VGA_PALETTE_SIZE];
    const fdps_terrain_colors *colors = fdps_media_cycle_terrain(&ui->original_program, stage, clock,
                                                               &ui->terrain_palette, palette);
    if (!colors) {
        if (measured) *raster_start += SDL_US_TO_NS(FIELD_PALETTE_UNCHANGED_US);
        return false;
    }
    if (wait_retrace) {
        if (raster_start) {
            const Uint64 dac_call = *raster_start + SDL_US_TO_NS(measured ? FIELD_PALETTE_DAC_US : 0);
            const Uint64 end = begin_field_retrace_at(&ui->field, dac_call);
            const Uint64 entered = SDL_max(dac_call, end - field_retrace_duration_ns);
            *raster_start = entered + SDL_US_TO_NS(1u + 6u * colors->count);
            wait_field_until(*raster_start);
        } else wait_field_retrace(&ui->field);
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
    const Uint64 read_ns = entered + SDL_US_TO_NS(stage == 0 ? FIELD_PALETTE_READ_US : 21);
    const Uint64 dac_call = entered + SDL_US_TO_NS(stage == 0 ? FIELD_PALETTE_DAC_US : 21);
    uint8_t palette[VGA_PALETTE_SIZE];
    const fdps_terrain_colors *colors = fdps_media_cycle_terrain(&ui->original_program, stage,
                                                               raster_tick(&ui->field, read_ns),
                                                               &ui->terrain_palette, palette);
    /* sub_2BEB0 @0x2bf32 提交后读键，记录此帧将采用的换色相位供后台按键对照。 */
    if (view == &ui->field.view && ui->field.frame.mode == FDPS_FIELD_FREE)
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field free copy scheduled palette=%u camera=(%d,%d)",
                     ui->terrain_palette.phase, ui->field.frame.camera_x, ui->field.frame.camera_y);
    if (!colors) {
        if (stage == 0) return finish_world_copy(SDL_max(end, entered + SDL_US_TO_NS(FIELD_PALETTE_UNCHANGED_US)));
        return finish_world_copy(end);
    }

    const Uint64 dac_end = field_retrace_end_at(&ui->field, dac_call);
    const Uint64 written = SDL_max(dac_call, dac_end - field_retrace_duration_ns) +
                           SDL_US_TO_NS(1u + 6u * colors->count);
    wait_field_until(written);
    set_dac_colors(view, palette, colors->first, colors->count);
    ui->terrain_palette.clock = raster_tick(&ui->field, written);
    if (dac_end != end)
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS field palette waited for next retrace stage=%u clock=%" PRIu64,
                     stage, ui->terrain_palette.clock);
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

/* sub_29100 @0x29100 改写色号 0，sub_26E00 @0x26e00 为每个目标合成同一 SAF 帧。 */
static bool draw_field_map_spell(setup *ui, unsigned clock, uint8_t *pixels) {
    original_field *field = &ui->field;
    const field_map_spell *spell = field->map_spell;
    const unsigned id = spell->choice.id;
    if (spell->step == MAP_SPELL_FLASH) {
        const bool lit = !(spell->tick & 1u);
        const uint8_t color[] = {id == 24 ? 0 : 63, id <= 2 || id == 12 ? 0 : id == 32 ? 9 : 63,
                                 id <= 2 || id == 12 || id == 24 || id == 32 ? 0 : 63};
        for (unsigned i = 0; i < 3; ++i) field->view.dac[i] = lit ? color[i] : 0;
        return true;
    }
    const fdps_saved_unit *units = ui->session.active.snapshot.actors;
    for (unsigned i = 0; i < spell->choice.count; ++i) {
        const fdps_saved_unit *unit = &units[spell->choice.targets[i]];
        const fdps_saved_cell cell = field->frame.walking == unit ? field->frame.walking_cell : unit->cell;
        const int x = cell.x * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_x;
        const int y = cell.y * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_y;
        if (spell->step == MAP_SPELL_SAF) {
            if (!fdps_opening_scene_field_saf(field->scene, &spell->clip, spell->tick / 2,
                                              x - 48, y - 54, true, pixels, NULL)) return false;
        } else if (spell->step == MAP_SPELL_STATUS) {
            if (!fdps_opening_scene_field_flash(field->scene, &field->frame, unit,
                                                (spell->tick & 2u) != 0, clock, pixels)) return false;
        } else if (spell->step == MAP_SPELL_POPUP) {
            const fdps_map_spell_result result = spell->result[i];
            if (result.kind == FDPS_MAP_SPELL_MISS) {
                if (!fdps_opening_scene_spell_miss(field->scene, x, y, spell->tick, pixels)) return false;
            } else if (result.kind == FDPS_MAP_SPELL_CURE) {
                if (!fdps_opening_scene_cure_status(field->scene, x, y, spell->tick, pixels)) return false;
            } else if (result.kind != FDPS_MAP_SPELL_NONE &&
                       !fdps_opening_scene_field_number(field->scene, x, y, result.value,
                           result.kind == FDPS_MAP_SPELL_HEAL ? FIELD_HEAL_HP_DIGIT : 0, spell->tick, pixels)) return false;
        }
    }
    return true;
}

static bool compose_original_field(setup *ui, Uint64 now, bool presenting, Uint64 *world_copy,
                                   const unsigned *rest_slots, size_t rest_count) {
    original_field *field = &ui->field;
    field_round *round = field->round;
    const field_defeat *defeat = field->defeat;
    const field_fall *fall = field->fall;
    const field_cure *cure = field->cure;
    const field_march *march = field->march;
    const field_reward *reward = &field->reward;
    const Uint64 clock = field_tick(field, now);
    const bool banner = field_banner(round);
    const bool slide = defeat && (defeat->step == FIELD_LOSS_OPEN || defeat->step == FIELD_LOSS_CLOSE);
    const bool loot_slide = reward->phase == FIELD_REWARD_LOOT_OPEN || reward->phase == FIELD_REWARD_LOOT_CLOSE;
    const bool loss_text = defeat && defeat->step == FIELD_LOSS_TEXT;
    if (reward->phase == FIELD_REWARD_LOOT_TEXT || loss_text) {
        /* sub_1FF60 @0x1ff60 在开框后的显存上写字，sub_203D0 下一帧才重画地图。 */
        const Uint64 started = world_raster_start(loss_text ? defeat->dialogue_draw_ns : reward->draw_ns);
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
    const char *menu_name = field->frame.mode == FDPS_FIELD_UNIT_MENU ? "unit" : "system";
    const bool menu_restore = command_menu && field->menu_motion == FIELD_MENU_RESTORE;
    const bool menu = original_field_menu(field) && !menu_restore;
    const bool timed_menu = menu && command_menu && presenting;
    const bool inventory = original_field_panel(field->frame.mode);
    const bool menu_waiting = (menu || inventory) &&
                              (field->menu_motion == FIELD_MENU_WAITING || field->menu_motion == FIELD_MENU_ACCEPT);
    const bool march_choice = march && march->step == FIELD_MARCH_WAIT;
    const bool hold = (cure && cure->holding) || (field->map_spell && field->map_spell->step == MAP_SPELL_HOLD) ||
                      (march && (march->step == FIELD_MARCH_QUESTION || march->step == FIELD_MARCH_REPLY)) ||
                      (reward->phase == FIELD_REWARD_LEVEL && reward->acknowledged) || reward->phase == FIELD_REWARD_LOOT_DELAY;
    const bool round_refresh = round && round->step == FIELD_ROUND_REFRESH;
    const bool rest = field->rest == FIELD_REST_DRAW;
    const bool spell_draw = field->map_spell && !hold;
    /* sub_2BEB0 @0x2beb0 推进地形色。中毒演出、对白等待和爆炸直接合成当前地形色。 */
    const bool update_terrain = !cure && !rest && (!march || march_choice) &&
        (!field->map_spell || field->map_spell->step == MAP_SPELL_FLASH) &&
        (!round || (!round->cue && !round_refresh)) &&
        (!defeat || defeat->step == FIELD_LOSS_RESTORE) &&
        (reward->phase == FIELD_REWARD_QUEUED ||
        reward->phase == FIELD_REWARD_AI_VICTORY ||
        reward->phase == FIELD_REWARD_VICTORY ||
        (reward->phase == FIELD_REWARD_LOOT_WAIT && reward->loot_message == FIELD_LOOT_REPLACE)) &&
        (!fall || fall->tick < FIELD_FALL_SPIN_TICKS);
    /* sub_170C0 @0x170c0 的物品清单只更新高亮色，不轮换底图水色。 */
    const unsigned stage = ui->session.active.snapshot.header.stage;
    const bool terrain_palette = update_terrain && !hold && !inventory && (!menu || menu_waiting);
    /* sub_2BEB0 @0x2beb0 在所有地图先绘制视口和信息栏，再等回扫。 */
    const bool victory_field = reward->phase == FIELD_REWARD_AI_VICTORY || reward->phase == FIELD_REWARD_VICTORY;
    const bool player_focus = round && round->step == FIELD_PLAYER_FOCUS && !round->failed;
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
    const bool raster_world = presenting && (rest || round_refresh || fall || experience || spell_draw || (terrain_palette &&
                              (cursor_loop || menu_restore || victory_field || player_focus || march_walk || resume_map ||
                               event_focus || round_status_refresh || ai_action_frame || loss_restore)));
    const bool timed_round_map = raster_world &&
        (round_refresh || round_status_refresh || ai_action_frame || player_focus || march_walk || event_focus);
    const bool timed_cursor = raster_world && cursor_loop;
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
    const bool highlight_written = menu_waiting && menu_clock != field->menu_palette_clock;
    if (highlight_written) {
        uint8_t palette[VGA_PALETTE_SIZE];
        fdps_opening_scene_menu_palette(palette, field->menu_palette_phase);
        field->menu_palette_phase = (field->menu_palette_phase + 15u) & 15u;
        field->menu_palette_clock = menu_clock;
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
                         (field->menu_palette_phase + 1u) & 15u);
    }
    /* 系统菜单在 sub_15860 @0x15860 入口准备视口和图标坐标，实测约 39 µs 后于 @0x15973 开始画地图。 */
    if (timed_menu && field->frame.mode == FDPS_FIELD_SYSTEM_MENU) menu_draw += SDL_US_TO_NS(39);
    if (march && (march->step == FIELD_MARCH_OPEN || march->step == FIELD_MARCH_CLOSE)) {
        const unsigned frame = march->frame;
        const unsigned step = march->step == FIELD_MARCH_OPEN || frame == FDPS_MESSAGE_SLIDE_STEPS ?
                              frame : FDPS_MESSAGE_SLIDE_STEPS - 1 - frame;
        const Uint64 started = world_raster_start(march->next_draw_ns);
        uint8_t *pixels = field->view.framebuffer;
        if (march->step == FIELD_MARCH_CLOSE && frame == FDPS_MESSAGE_SLIDE_STEPS)
            SDL_memcpy(pixels, march->background, sizeof(march->background));
        else if (!fdps_opening_scene_slide_message(field->scene, march->background, step, pixels))
            return false;
        /* sub_205B0 @0x205b0 和 sub_20820 @0x20820 在每张开框或收框画面完成之后等回扫。 */
        if (presenting) {
            const Uint64 copied = wait_message_copy(field, started, step, march->step == FIELD_MARCH_OPEN);
            if (world_copy) *world_copy = copied;
            if (march->step == FIELD_MARCH_CLOSE && !frame)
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
        const Uint64 started = world_raster_start(slide ? defeat->dialogue_draw_ns : reward->draw_ns);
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
        else if (!field_dialogue && !march_choice && (!inventory || menu_waiting)) {
            fdps_field_view frame = field->frame;
            /* sub_15860 @0x15973 和 sub_2BEB0 @0x2bed0 都按当前视口绘制地形和单位。 */
            const bool measured_round_refresh = stage == 0 && timed_round_map && (round_refresh || round_status_refresh);
            frame.measured_raster = player_focus || resume_map || experience || ai_action_frame || measured_player_field ||
                                    measured_round_refresh || (stage == 0 && (timed_menu || timed_menu_restore));
            if (menu_restore) frame.mode = frame.mode == FDPS_FIELD_UNIT_MENU ? FDPS_FIELD_HUD : FDPS_FIELD_PHASE;
            time.clock = (unsigned)clock;
            Uint64 started = 0;
            if (timed_menu || timed_menu_restore) started = menu_draw;
            else if (presenting && fall) started = world_raster_start(fall->draw_ns);
            else if (timed_round_map || resume_map) started = world_raster_start(round->world_draw_ns);
            else if (timed_cursor) started = world_raster_start(field->cursor_draw_ns);
            else if (presenting && experience) started = world_raster_start(reward->draw_ns);
            else if (raster_world && rest) started = world_raster_start(field->rest_draw_ns);
            else if (raster_world) started = world_raster_start(loss_restore ? defeat->dialogue_draw_ns : 0);
            world_raster raster = {field, started};
            unsigned ready_us;
            const bool scheduled = timed_menu || timed_menu_restore || timed_round_map || timed_cursor ||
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
                const bool measured_without_hud = (stage == 0 && (player_focus || ai_action_frame)) ||
                                                   final_arrival_focus(round);
                const bool measured_restore = stage == 0 && timed_menu_restore && frame.mode == FDPS_FIELD_HUD;
                const unsigned tail_us = explosion || measured_without_hud || measured_player_field ||
                                         measured_restore || measured_round_refresh || experience ? 0u : 260u;
                raster_ready = raster_started + SDL_US_TO_NS(SDL_max(ready_us, raster.raster_us) + tail_us);
                /* sub_1E3F0 @0x1e427 先扫描回复资格再检查回扫。首关扫描 23 槽约用 0.48 ms。 */
                if (measured_round_refresh && round_refresh)
                    raster_ready += SDL_US_TO_NS(21u * ui->session.active.snapshot.header.actor_count);
            }
        }
        if (march_choice) {
            const fdps_field_view *frame = &field->frame;
            const fdps_opening_view view = {&ui->session.active, frame->camera_x, frame->camera_y,
                                            frame->cursor_x, frame->cursor_y};
            /* sub_17990 @0x17990 先换色，重绘地图和确认框后再等回扫写显存。 */
            world_raster raster = {field, world_raster_start(march->next_draw_ns)};
            cycle_terrain_palette(ui, &field->view, stage, presenting, &raster.started);
            if (presenting)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS march confirmation raster palette=%u",
                             ui->terrain_palette.phase);
            unsigned ready_us;
            if (!fdps_opening_scene_draw_confirmation(field->scene, view, (unsigned)march->wait.tick, march->refused,
                                                     sample_scheduled_raster, &raster, pixels, &ready_us)) return false;
            if (presenting) {
                const Uint64 ready = raster.started + SDL_US_TO_NS(ready_us);
                const Uint64 retrace = begin_field_retrace_at(field, ready);
                const Uint64 copied = finish_world_copy(retrace);
                if (world_copy) *world_copy = copied;
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS march confirmation copy palette=%u start_us=%" PRIu64 " copy_us=%" PRIu64
                             " choice_clock=%" PRIu64,
                             ui->terrain_palette.phase, SDL_NS_TO_US(raster.started), SDL_NS_TO_US(copied),
                             march->wait.tick);
            }
        } else if (field_dialogue) {
            const fdps_field_view *frame = &field->frame;
            const fdps_opening_view view = {&ui->session.active, frame->camera_x, frame->camera_y,
                                            frame->cursor_x, frame->cursor_y};
            if (timed_dialogue) {
                /* sub_203D0 @0x203d0 按图层顺序取时，翻页箭头取上次提交后等到的时钟。 */
                const fdps_frame_wait *wait = loss_dialogue ? &defeat->dialogue_wait : &reward->wait;
                world_raster raster = {field, world_raster_start(loss_dialogue ? defeat->dialogue_draw_ns :
                                                                                reward->draw_ns)};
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
        if (inventory && !fdps_opening_scene_draw_inventory(field->scene, field->frame.walking->icon_id, time.clock,
                                                             field->menu_step, menu_waiting, pixels)) return false;
        if (rest && !fdps_opening_scene_field_flash(field->scene, &field->frame, fdps_session_route_actor(&ui->session),
                                                    true, time.actor_steps, pixels)) return false;
        if (rest_count && !fdps_opening_scene_field_round_rest(field->scene, &field->frame,
                    ui->session.active.snapshot.actors, rest_slots, rest_count, time.actor_steps, pixels)) return false;
        if (cure) {
            const int x = cure->action.cell.x * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_x;
            const int y = cure->action.cell.y * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_y;
            const unsigned effect_ticks = 2u * cure->clip.info.entries[FDPS_SAF_FRAMES];
            if (cure->tick < effect_ticks) {
                /* sub_26E00 @0x26e00 在带 24 像素边距的工作区定位动画。 */
                if (!fdps_opening_scene_field_saf(field->scene, &cure->clip, cure->tick / 2, x - 48, y - 54,
                                                  true, pixels, NULL)) return false;
            } else if (cure->tick < effect_ticks + FIELD_CURE_FLASH) {
                /* sub_1F910 @0x1f910 每两个画面切换一次目标投影。 */
                const bool white = ((cure->tick - effect_ticks) & 2u) != 0;
                if (!fdps_opening_scene_field_flash(field->scene, &field->frame, field->frame.cure_target,
                                                    white, time.actor_steps, pixels)) return false;
            } else {
                const unsigned step = cure->tick - effect_ticks - FIELD_CURE_FLASH;
                if (cure->action.kind == FDPS_FIELD_CURE_HP) {
                    if (!fdps_opening_scene_field_number(field->scene, x, y, cure->amount,
                                                          FIELD_HEAL_HP_DIGIT, step, pixels)) return false;
                } else if (!fdps_opening_scene_cure_status(field->scene, x, y, step, pixels)) return false;
            }
        }
        if (field->map_spell && !draw_field_map_spell(ui, time.actor_steps, pixels)) return false;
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
            const fdps_saved_cell cell = ui->session.active.snapshot.actors[round->actor].cell;
            const int x = cell.x * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_x;
            const int y = cell.y * FDPS_TILE_PREVIEW_SIDE - field->frame.camera_y;
            const fdps_saf *clip = &round->clips[FIELD_POISON_SAF];
            const unsigned ticks = 2u * clip->info.entries[FDPS_SAF_FRAMES];
            if (round->cue_tick < ticks) {
                if (!fdps_opening_scene_field_saf(field->scene, clip, round->cue_tick / 2, x - 48, y - 54,
                                                  true, pixels, NULL)) return false;
            } else if (!fdps_opening_scene_field_number(field->scene, x, y, round->damage, 0,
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
        if (terrain_palette && !march_choice && !command_menu_waiting) {
            /* 用合成结束时点检查回扫，避免宿主等待唤醒晚于原版的短回扫窗口。 */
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
        } else if ((rest || round_refresh || fall || experience || spell_draw) && presenting) {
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
        else if (field->frame.mode == FDPS_FIELD_TARGET || field->frame.mode == FDPS_FIELD_SELECT_LANDING)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field %s draw clock=%u palette=%u palette_clock=%" PRIu64
                         " actors=%u tiles=%d start_ns=%" PRIu64 " ready_ns=%" PRIu64,
                         field->frame.mode == FDPS_FIELD_TARGET ? "target" : "landing",
                         time.clock, ui->terrain_palette.phase, ui->terrain_palette.clock,
                         time.actor_steps & 15u, (int)time.alternate_tiles, raster_started, raster_ready);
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
    const fdps_field_mode mode = field->frame.mode;
    /* sub_2BAE0 @0x2bae0 和 sub_2B4F0 @0x2b4f0 的选格循环共用 sub_2BEB0 的等待时钟。 */
    const bool cursor_loop = original_field_cursor_loop(field);
    if (!cursor_loop) field->cursor_draw_ns = 0;
    const bool command_menu = original_command_menu(mode);
    const char *menu_name = mode == FDPS_FIELD_UNIT_MENU ? "unit" : "system";
    const bool menu_restored = command_menu && field->menu_motion == FIELD_MENU_RESTORED;
    const bool ai_victory_frame = field->reward.phase == FIELD_REWARD_AI_VICTORY;
    const bool victory_presented = field->reward.phase == FIELD_REWARD_VICTORY_PRESENTED;
    const bool resume_background = round && round->step == FIELD_RESUME_BANNER && !round->cue;
    /* 行军和玩家回合收尾只在镜头移动或行走时提交，宿主重绘复用现有画面。 */
    const bool marching = round && round->step == FIELD_MARCH_ACTIONS && !round->failed;
    const bool event_focus = timed_event_focus(round);
    const bool player_focus = round && round->step == FIELD_PLAYER_FOCUS && !round->failed;
    const bool round_refresh = round && round->step == FIELD_ROUND_REFRESH;
    const bool ai_walking = round && mode == FDPS_FIELD_WALK && !round->failed;
    const bool ai_holds_field = round && (round->action == FIELD_AI_PLANNING || round->action == FIELD_AI_ATTACK_READY);
    field_reward *reward = &field->reward;
    const bool loot_wait = reward->phase == FIELD_REWARD_LOOT_WAIT && reward->loot_message != FIELD_LOOT_REPLACE;
    const bool loot_frame = loot_wait || reward->phase == FIELD_REWARD_LOOT_OPEN ||
                            reward->phase == FIELD_REWARD_LOOT_CLOSE || reward->phase == FIELD_REWARD_LOOT_TEXT;
    const bool experience = reward->phase == FIELD_REWARD_EXPERIENCE;
    field_march *march = field->march;
    /* sub_15470 @0x15839 在行动返回后直接派发落点事件。
     * sub_16130、sub_16200 和 sub_161B0 只在命令推进时绘制，窗口重绘复用已提交的帧。 */
    const bool frame_due = fall ? !fall->published : !field->landing_actor && field->rest != FIELD_REST_HOLD &&
                           !menu_restored && !victory_presented && !ai_holds_field &&
                           (!field->map_spell || !field->map_spell->published) &&
                           (!(loot_frame || experience) || !reward->published) &&
                           (!defeat || !defeat->published) &&
                           (!ai_victory_frame || (round && round->world_publish)) &&
                           (!(marching || event_focus || player_focus || ai_walking || round_refresh) ||
                            round->world_publish) &&
                           (!march || !march->published) &&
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
    const bool target_focus = frame_due && focus->view.scene && fdps_opening_motion_next(focus, true);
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
    if (frame_due && !compose_original_field(ui, now, true, &world_copy, rest_slots, rest_count)) return false;
    if (frame_due && command_menu) field->menu_frame_pending = false;
    if (rest_count) fdps_session_apply_field_round_rest(&ui->session, rest_slots, rest_count);
    /* sub_2BEB0 @0x2bf35 在原版显存复制完成后取时，不等待宿主窗口合成。 */
    const Uint64 copied_ns = world_copy ? world_copy : SDL_GetTicksNS();
    const Uint64 copied = SDL_NS_TO_MS(copied_ns);
    const bool first_battle = ui->session.active.snapshot.header.stage == 0;
    const bool input_raster = first_battle && (cursor_loop || mode == FDPS_FIELD_UNIT_MENU || round_refresh ||
                             (round && round->step == FIELD_ALLY_STATUS && round->world_publish));
    const unsigned stage = ui->session.active.snapshot.header.stage;
    const bool terrain_raster = mode == FDPS_FIELD_FREE && (stage == 22 || stage == 25 || stage == 29);
    const bool loss_animation_start = defeat && ui->session.field_event_defeat &&
        defeat->step == FIELD_LOSS_ANIMATE && defeat->frame == 1;
    if (frame_due && SDL_GetLogPriority(SDL_LOG_CATEGORY_APPLICATION) <= SDL_LOG_PRIORITY_TRACE &&
        ((march && march->step == FIELD_MARCH_WAIT) || (round && round->event_focus_tick) || player_focus ||
         rest_count || input_raster || terrain_raster || loss_animation_start)) {
        const char *kind = rest_count ? "round-rest" : march ? "confirmation" : player_focus ? "player-focus" :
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
    if (frame_due && field->map_spell) {
        /* sub_26E00 @0x26f8a 复制视口后检查游戏时钟，每个 SAF 帧提交两次。 */
        field_map_spell *spell = field->map_spell;
        spell->published = true;
        if (spell->step != MAP_SPELL_HOLD) {
            const Uint64 ready = field_present_ready(field, &spell->wait, copied_ns);
            field->next_motion = field_wait_ms(ready, spell->wait.pending);
        }
        if (spell->step == MAP_SPELL_SAF)
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS map spell SAF id=%u frame=%u pass=%u clock=%" PRIu64,
                         spell->choice.id, spell->tick / 2, spell->tick % 2, raster_tick(field, copied_ns));
    }
    /* 等待中的宿主重绘复用已提交的帧。 */
    if (!frame_due) return true;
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
    if (march) {
        march->published = true;
        if (march->step == FIELD_MARCH_WAIT) {
            /* sub_17990 @0x17990 用自己的时钟等答复。 */
            const Uint64 ready_ns = field_present_ready(field, &march->wait, copied_ns);
            field->next_motion = field_wait_ms(ready_ns, march->wait.pending);
            /* 原版 @0x17a1d 从上次复制完成约 10 µs 后开始新的换色。 */
            march->next_draw_ns = SDL_max(copied_ns + SDL_US_TO_NS(10), ready_ns);
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS march confirmation drawn game_tick=%" PRIu64 " palette=%u palette_tick=%" PRIu64,
                         raster_tick(field, copied_ns), ui->terrain_palette.phase, ui->terrain_palette.clock);
        } else if (march->step == FIELD_MARCH_OPEN || march->step == FIELD_MARCH_CLOSE) {
            march->next_draw_ns = world_copy;
            field->next_motion = copied;
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS march panel %s frame=%u copied_us=%" PRIu64,
                         march->step == FIELD_MARCH_OPEN ? "open" : "close", march->frame, SDL_NS_TO_US(world_copy));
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
            field->cursor_draw_ns = ready_ns + SDL_US_TO_NS(poll_us);
            if (target_focus)
                SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                             "FDPS field target focus step=%d/%d cursor=(%d,%d) copy_ns=%" PRIu64 " ready_ns=%" PRIu64,
                             focus->step, focus->steps, field->frame.cursor_x, field->frame.cursor_y, copied_ns, ready_ns);
            if ((mode == FDPS_FIELD_TARGET || mode == FDPS_FIELD_SPELL_TARGET) &&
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
                             (ui->ending && ui->ending->original) ||
                             field_page || duel_page || ui->disc_prompt;
#ifdef SDL_PLATFORM_IOS
    /* 原版画面使用虚拟按键，带按钮的状态页沿用 SDL 的点按坐标。 */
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
            const Uint64 script_copy = dialogue || opening->step.kind == FDPS_OPENING_ANIMATION ?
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
    if (ui->page == DESKTOP_PREPARATION) return draw_preparation(ui);
    if (ui->page == DESKTOP_SNAPSHOT || snapshot_starts_scene(ui) || ui->page == DESKTOP_SCENE ||
        ui->page == DESKTOP_SCENE_SAVE || ui->page == DESKTOP_NEXT_STAGE)
        return draw_snapshot(ui);
    return SDL_SetError("Unknown desktop page");
}

static bool inspect(setup *ui, const fdps_paths *paths) {
    fdps_disc candidate = {0};
    if (fdps_disc_init(&candidate, paths->game_dir, paths->cd1_dir, paths->cd2_dir) != 0) return false;
    fdps_media_probe(&candidate, &ui->media);
    fdps_disc_close(&ui->disc);
    ui->disc = candidate;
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

static void snapshot_status(setup *ui, const char *notice, bool failed) {
    ui->snapshot_notice = notice;
    SDL_strlcpy(ui->snapshot_error, failed ? SDL_GetError() : "", sizeof(ui->snapshot_error));
}

static bool stop_scene_phase(setup *ui) {
    scene_phase *phase = ui->phase;
    if (!phase) return true;
    bool stopped = fdps_saf_playback_close(&phase->playback);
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

static uint8_t *read_fight_palette(install_archive *archive, const fdps_disc *disc) {
    if (!open_install_archive(archive, disc, "MISC.VFS")) return NULL;
    const fdps_vfs_entry *entry = fdps_vfs_find(&archive->entries, "FIGHT.PAL");
    uint8_t *rgb = entry && entry->size >= FD2_PALETTE_SIZE ? read_archive_entry(archive->file, entry) : NULL;
    if (!rgb) SDL_SetError("Missing or short FIGHT.PAL in MISC.VFS");
    return rgb;
}

static bool read_scene_saf(const install_archive *archive, const char *bank, const char *name,
                           fdps_saf *clip, uint8_t **bytes) {
    const fdps_vfs_entry *entry = fdps_vfs_find(&archive->entries, name);
    if (entry && (*bytes = read_archive_entry(archive->file, entry)) &&
        fdps_saf_open(clip, *bytes, entry->size) == 0 && clip->info.entries[FDPS_SAF_FRAMES]) return true;
    return SDL_SetError("Cannot load %s from %s", name, bank);
}

static bool load_scene_safs(setup *ui, const char *bank, const char *const *names, size_t count, scene_phase_kind kind) {
    if (!count || count > SCENE_SAF_CLIPS) return SDL_SetError("Invalid scene SAF count %zu", count);
    install_archive archive = {0};
    bool ok = open_install_archive(&archive, &ui->disc, bank);
    if (ok && (kind != SCENE_PHASE_ROUND || fdps_vfs_find(&archive.entries, names[0]))) {
        scene_phase *phase = SDL_calloc(1, sizeof(*phase));
        ui->phase = phase;
        if (!phase) ok = SDL_OutOfMemory();
        else {
            phase->clip_count = count;
            phase->kind = kind;
            for (size_t i = 0; i < count; ++i) {
                size_t prior = 0;
                while (prior < i && SDL_strcasecmp(names[prior], names[i])) ++prior;
                if (prior < i) {
                    phase->clips[i] = phase->clips[prior];
                    continue;
                }
                if (!read_scene_saf(&archive, bank, names[i], &phase->clips[i], &phase->bytes[i])) {
                    ok = false;
                    break;
                }
            }
        }
    }
    if (!close_install_archive(&archive) && ok) ok = SDL_SetError("Cannot close %s", bank);
    if (!ok) stop_scene_phase(ui);
    return ok;
}

static bool start_scene_saf(setup *ui, const uint8_t *palette, bool over_grid) {
    scene_phase *phase = ui->phase;
    if (!phase) return true;
    if (fdps_saf_palette_init(&phase->palette, palette, FD2_PALETTE_SIZE) != 0)
        return SDL_SetError("Cannot initialize scene SAF palette");
    for (unsigned i = 0; i < SDL_arraysize(phase->colors); ++i) {
        for (unsigned c = 0; c < 3; ++c) phase->colors[i][c] = fd2_pal_expand6(palette[3 * i + c]);
        phase->colors[i][3] = 255;
    }
    if (over_grid) {
        phase->origin = -FDPS_TILE_PREVIEW_SIDE;
        build_phase_background(&ui->session, phase);
    }
    phase->texture = create_scene_texture(ui, SDL_TEXTUREACCESS_STREAMING, VGA_W, VGA_H);
    if (!phase->texture) return false;
    fdps_saf_frame frame;
    if (fdps_saf_read_frame(&phase->clips[0], 0, &frame) != 0) return SDL_SetError("Cannot read the initial SAF frame");
    return upload_phase_frame(phase, &phase->clips[0], &frame) && ensure_desktop_audio(ui) &&
        fdps_saf_playback_start(&phase->playback, ui->cd.audio, phase->clips, phase->clip_count,
                                (uint32_t)SDL_max(1, DESKTOP_SAF_FPS * ui->settings->animation_speed / 100),
                                1.0f, &frame);
}

static bool start_grid_saf(setup *ui, const char *name, scene_phase_kind kind) {
    return load_scene_safs(ui, "MISC.VFS", &name, 1, kind) &&
           start_scene_saf(ui, ui->session.active.palette, true);
}

_Static_assert(SDL_arraysize(round_clips) == FIELD_TURN_SAF, "fixed field round clips");

static bool start_scene_phase(setup *ui) {
    return start_grid_saf(ui, round_clips[FIELD_PLAYER_SAF], SCENE_PHASE_ROUND);
}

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
    uint8_t *palette = read_fight_palette(misc, &ui->disc);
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
    phase->kind = SCENE_PHASE_ATTACK;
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
    return show_original_duel_palette(ui);
}

/* sub_1A4C0 @0x1a4c0 读取施法姿态、对手待机和按阵营选择的 B/L/E 三段效果。 */
static bool prepare_original_spell_duel(setup *ui, const fdps_field_spell_choice *choice) {
    const fdps_saved_unit *caster = fdps_session_route_actor(&ui->session);
    const fdps_active_snapshot *snapshot = &ui->session.active.snapshot;
    if (!caster || !ui->original_program_known || !choice->count || choice->count > snapshot->header.actor_count ||
        choice->id >= FDPS_SAVE_SPELL_COUNT)
        return SDL_SetError("Invalid original spell duel");
    scene_phase *phase = SDL_calloc(1, sizeof(*phase));
    if (!phase) return SDL_OutOfMemory();
    ui->phase = phase;
    phase->kind = SCENE_PHASE_ATTACK;
    phase->clip_count = SPELL_CLIP_COUNT;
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
    static const char effects[] = "BLE";
    for (unsigned i = SPELL_BEGIN; ok && i < SPELL_CLIP_COUNT; ++i) {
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
        const unsigned width = maximum[bar] ? (125 * SDL_min(hp[bar], maximum[bar]) + maximum[bar] - 1) / maximum[bar] : 0;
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
    draw_duel_bars(phase, &phase->duel->actors[0]);
    draw_duel_bars(phase, &spell->targets[0].actor);
    if (!draw_duel_saf(phase, &phase->duel->back[0], 0, 0, 0, NULL, NULL) ||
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
            !draw_duel_saf(phase, &duel->back[0], 0, 0, 20 * slide, NULL, NULL) || !draw_spell_target(phase, target))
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

static void close_field_round(original_field *field) {
    field_round *round = field->round;
    if (!round) return;
    for (size_t i = 0; i < SDL_arraysize(round->bytes); ++i) SDL_free(round->bytes[i]);
    SDL_free(round);
    field->round = NULL;
}

static void close_field_fall(original_field *field) {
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
        SDL_free(field->map_spell->bytes);
        SDL_free(field->map_spell);
        field->map_spell = NULL;
    }
}

static bool start_attack_animation(setup *ui, const fdps_attack_animation *animation, scene_phase_kind kind) {
    char attack[13], counter[13];
    const char *names[SCENE_SAF_CLIPS];
    const size_t attacks = animation->strikes ? animation->strikes : 1;
    const size_t counters = animation->counterstrikes ? animation->counterstrikes : animation->counter;
    if (attacks > FDPS_ATTACK_MAX_STRIKES || counters > FDPS_ATTACK_MAX_STRIKES)
        return SDL_SetError("Invalid battle animation strike count");
    SDL_snprintf(attack, sizeof(attack), "ACT%03u.SAF", (unsigned)animation->attacker_icon);
    SDL_snprintf(counter, sizeof(counter), "ACT%03u.SAF", (unsigned)animation->defender_icon);
    for (size_t i = 0; i < attacks + counters; ++i) names[i] = i < attacks ? attack : counter;
    if (!load_scene_safs(ui, "FIGACT.VFS", names, attacks + counters, kind)) return false;
    ui->phase->attack_clips = attacks;
    install_archive archive = {0};
    uint8_t *palette = read_fight_palette(&archive, &ui->disc);
    bool ok = palette && start_scene_saf(ui, palette, false);
    SDL_free(palette);
    close_install_archive(&archive);
    return ok;
}

static void close_scene_dialogue(scene_dialogue *dialogue) {
    if (dialogue->texture) SDL_DestroyTexture(dialogue->texture);
    fdps_text_close_dialogue(&dialogue->text);
    SDL_free(dialogue->font);
    *dialogue = (scene_dialogue){0};
}

static bool upload_dialogue_page(scene_dialogue *dialogue) {
    uint8_t pixels[DIALOGUE_W * DIALOGUE_H] = {0};
    fd_glyph16_target target = {.pixels = pixels, .size = sizeof(pixels), .stride = DIALOGUE_W,
                                .width = DIALOGUE_W, .height = DIALOGUE_H};
    int column = 0, row = 0;
    fdps_text_cursor cursor = dialogue->cursor;
    fdps_text_token token = dialogue->next;
    uint16_t speaker = FDPS_TEXT_NO_SPEAKER;
    bool has_text = false;
    while (token.word != FDPS_TEXT_END) {
        const uint16_t word = token.word;
        if (word == FDPS_TEXT_PAGE) {
            token = fdps_text_dialogue_next(&dialogue->text, &cursor);
            break;
        }
        if (row == DIALOGUE_ROWS || (has_text && token.speaker != speaker)) break;
        speaker = token.speaker;
        if (word == FDPS_TEXT_LINE) {
            column = 0;
            ++row;
            token = fdps_text_dialogue_next(&dialogue->text, &cursor);
            continue;
        }
        if (column == DIALOGUE_COLUMNS) {
            if (++row == DIALOGUE_ROWS) break;
            column = 0;
        }
        target.x = column * 16;
        target.y = row * DIALOGUE_LINE_HEIGHT;
        if (fd_glyph16_draw(&target, dialogue->font + (size_t)word * FD_GLYPH16_SIZE, FD_GLYPH16_SIZE, 1, 2) != 0)
            return SDL_SetError("Cannot draw dialogue glyph %u", (unsigned)word);
        has_text = true;
        ++column;
        token = fdps_text_dialogue_next(&dialogue->text, &cursor);
    }
    uint8_t colors[][4] = {{panel.r, panel.g, panel.b, 255}, {ink.r, ink.g, ink.b, 255}, {canvas.r, canvas.g, canvas.b, 255}};
    if (!upload_indexed_texture(dialogue->texture, pixels, colors, DIALOGUE_W, DIALOGUE_H)) return false;
    dialogue->page_cursor = dialogue->cursor;
    dialogue->page_first = dialogue->next;
    dialogue->cursor = cursor;
    dialogue->next = token;
    dialogue->speaker = speaker;
    return true;
}

static bool read_install_dialogue(fdps_text_dialogue *dialogue, install_archive *archive, const fdps_session *session,
                                  const fdps_dialogue_ref *ref) {
    if (!open_install_archive(archive, session->disc, "FIELD.VFS")) return false;
    fdps_text_values values = ref->values;
    values.actor_count = session->active.snapshot.header.actor_count;
    return fdps_text_load_dialogue(dialogue, archive->file, &archive->entries, ref->entry, ref->fragment, &values);
}

static bool load_scene_dialogue(setup *ui, const fdps_dialogue_ref *ref, scene_dialogue_kind kind) {
    install_archive archive = {0};
    scene_dialogue dialogue = {.kind = kind};
    bool ok = read_install_dialogue(&dialogue.text, &archive, &ui->session, ref);
    if (ok) dialogue.next = fdps_text_dialogue_next(&dialogue.text, &dialogue.cursor);
    if (ok && dialogue.next.word != FDPS_TEXT_END) {
        dialogue.font = read_archive_entry(archive.file, fdps_vfs_find(&archive.entries, "FDETXT.FON"));
        if (!dialogue.font) ok = SDL_SetError("Cannot read FDETXT.FON");
    }
    if (!close_install_archive(&archive) && ok) ok = SDL_SetError("Cannot close FIELD.VFS");
    if (ok && dialogue.next.word != FDPS_TEXT_END) {
        dialogue.texture = create_scene_texture(ui, SDL_TEXTUREACCESS_STREAMING, DIALOGUE_W, DIALOGUE_H);
        ok = dialogue.texture && upload_dialogue_page(&dialogue);
    }
    if (ok && dialogue.texture) ui->dialogue = dialogue;
    else close_scene_dialogue(&dialogue);
    return ok;
}

static void stage_presentation_error(setup *ui, const char *notice) {
    snapshot_status(ui, notice, true);
    close_scene_dialogue(&ui->dialogue);
    (void)stop_scene_phase(ui);
    fdps_session_cancel(&ui->session);
    ui->stage_state = SCENE_STAGE_RETRY;
}

static void clear_battle_event(setup *ui) {
    ui->event_trigger = BATTLE_EVENT_NONE;
    ui->event_step = 0;
}

static void battle_event_error(setup *ui, bool configuration) {
    const bool cell = ui->event_trigger == BATTLE_EVENT_CELL;
    const bool victory = ui->event_trigger == BATTLE_EVENT_VICTORY;
    const char *notice = cell ? tr(ui, "无法播放行动演出", "無法播放行動演出") : tr(ui, "无法播放回合演出", "無法播放回合演出");
    if (configuration) notice = cell ? tr(ui, "无法读取行动配置", "無法讀取行動設定") : tr(ui, "无法读取回合配置", "無法讀取回合設定");
    if (victory) notice = tr(ui, "过关演出暂停", "過關演出暫停");
    snapshot_status(ui, notice, true);
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", ui->snapshot_error);
    close_scene_dialogue(&ui->dialogue);
    (void)stop_scene_phase(ui);
    if (victory) ui->stage_state = SCENE_STAGE_RETRY;
    else clear_battle_event(ui);
}

static void advance_battle_event(setup *ui, battle_event_branch branch) {
    const fdps_event_links links = ui->event_flow.steps[ui->event_step];
    switch (branch) {
    case EVENT_NEXT: ui->event_step = links.next; break;
    case EVENT_SKIP: ui->event_step = links.skip; break;
    case EVENT_OTHERWISE: ui->event_step = links.otherwise; break;
    }
    if (!ui->event_step) clear_battle_event(ui);
}

static bool poll_battle_event(setup *ui) {
    if (ui->event_trigger == BATTLE_EVENT_NONE || ui->movement.cells || ui->phase || ui->dialogue.texture ||
        ui->session.field_attack_actor) return false;
    if (ui->event_trigger == BATTLE_EVENT_VICTORY && ui->stage_state == SCENE_STAGE_RETRY) return false;
    const char *source = ui->campaign.source;
    if (!ui->event_step) {
        const fdps_saved_active_header *header = &ui->session.active.snapshot.header;
        const bool ok = ui->event_trigger == BATTLE_EVENT_CELL
            ? fdps_cell_flow_read(&ui->event_flow, source, header->stage, ui->event_cell)
            : fdps_round_flow_read(&ui->event_flow, source, header->stage, header->turn);
        if (!ok) {
            battle_event_error(ui, true);
            return true;
        }
        if (!ui->event_flow.configured) {
            clear_battle_event(ui);
            return false;
        }
        ui->event_step = 1;
    }
    fdps_battle_config cue;
    battle_event_branch branch = EVENT_NEXT;
    bool ok = fdps_event_cue_read(&cue, &ui->campaign, &ui->event_flow, ui->event_step);
    if (ok && cue.animation[0]) ok = start_grid_saf(ui, cue.animation, SCENE_PHASE_EVENT);
    else if (ok && cue.dialogue[0]) {
        const fdps_dialogue_ref ref = {.entry = cue.dialogue, .fragment = cue.fragment, .values = cue.values};
        ok = load_scene_dialogue(ui, &ref, SCENE_DIALOGUE_EVENT);
    } else if (ok && cue.unit_damage) {
        ok = fdps_session_damage_unit(&ui->session, cue.unit_index, cue.unit_damage);
    } else if (ok && cue.check_unit_alive) {
        bool alive;
        ok = fdps_session_unit_alive(&ui->session, cue.unit_index, &alive);
        if (ok && !alive) branch = EVENT_OTHERWISE;
    } else if (ok && cue.award_item) {
        bool awarded;
        ok = fdps_session_award_item(&ui->session, cue.unit_index, cue.awarded_item, true, &awarded);
        if (ok && !awarded) branch = EVENT_OTHERWISE;
    } else if (ok && (cue.destination.next_save[0] || cue.destination.ending)) {
        /* 过关后固定本次去向，修复资源或取消换盘时从该去向继续。 */
        ui->battle.destination = cue.destination;
    } else if (ok) ok = fdps_session_adjust_funds(&ui->session, cue.funds_delta);
    fdps_battle_config_close(&cue);
    if (!ok) battle_event_error(ui, false);
    else if (!ui->phase && !ui->dialogue.texture) advance_battle_event(ui, branch);
    return true;
}

static void phase_error(setup *ui, scene_phase_kind kind) {
    const char *notice = tr(ui, "无法播放过场", "無法播放過場");
    if (kind == SCENE_PHASE_PREVIEW) notice = tr(ui, "无法播放攻击预览", "無法播放攻擊預覽");
    if (kind == SCENE_PHASE_ATTACK) {
        if (ui->session.field_attack_actor || (ui->phase && ui->phase->duel && ui->phase->duel->started)) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "FDPS encounter: %s", SDL_GetError());
            ui->result = DESKTOP_ERROR;
            ui->done = true;
            (void)stop_scene_phase(ui);
            return;
        }
        if (ui->field.round) {
            field_round_error(ui);
            (void)stop_scene_phase(ui);
            return;
        }
        notice = tr(ui, "无法播放攻击演出", "無法播放攻擊演出");
        ui->enemy_phase = false;
    } else if (kind == SCENE_PHASE_SPELL) {
        notice = tr(ui, "无法播放法术演出", "無法播放法術演出");
    } else if (kind == SCENE_PHASE_OUTRO) {
        stage_presentation_error(ui, tr(ui, "无法播放过关演出", "無法播放過關演出"));
        return;
    } else if (kind == SCENE_PHASE_EVENT) {
        battle_event_error(ui, false);
        return;
    }
    snapshot_status(ui, notice, true);
    (void)stop_scene_phase(ui);
}

static bool poll_scene_phase(setup *ui) {
    const scene_phase_kind kind = ui->phase->kind;
    original_duel *duel = ui->phase->duel;
    if (duel) {
        if (fd2_audio_sync(ui->cd.audio) != 0) {
            phase_error(ui, kind);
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
                phase_error(ui, kind);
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
                phase_error(ui, kind);
                return true;
            }
            if (!spell) SDL_LogTrace(SDL_LOG_CATEGORY_AUDIO, "FDPS duel physical samples stopped");
            /* sub_18D60 @0x18d60 和 sub_1A4C0 @0x1a4c0 清除视口并切回战场调色板。 */
            scene_phase *phase = ui->phase;
            const uint8_t *palette = ui->session.active.palette;
            for (unsigned i = 0; i < 3; ++i) phase->colors[0][i] = fd2_pal_expand6(palette[i]);
            SDL_memset(phase->pixels, 0, sizeof(phase->pixels));
            if (!upload_indexed_texture(phase->texture, phase->pixels, phase->colors, VGA_W, VGA_H)) {
                phase_error(ui, kind);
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
                        phase_error(ui, kind);
                        return true;
                    }
                    result.experience_actor = result.loot_actor = (uint8_t)(actor - ui->session.active.snapshot.actors);
                    result.experience = fdps_session_field_spell_experience(&ui->session);
                }
                if (!fdps_session_commit_field_spell(&ui->session)) {
                    phase_error(ui, kind);
                    return true;
                }
                if (player) {
                    ui->field.frame.walking = NULL;
                    ui->field.frame.mode = FDPS_FIELD_FREE;
                    place_field_camera(ui, fdps_session_cursor(&ui->session));
                    queue_cell_event(ui, mover);
                } else {
                    ++ui->field.round->actor;
                    ui->field.frame.mode = FDPS_FIELD_PHASE;
                }
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field spell committed");
            } else if (!commit_original_duel(ui, &result, false)) {
                phase_error(ui, kind);
                return true;
            }
            if (!stop_scene_phase(ui)) phase_error(ui, kind);
            else finish_duel_presentation(ui, &result, now, started);
        } else if (!(spell ? advance_original_spell_duel(ui) : advance_original_duel(ui))) phase_error(ui, kind);
        else {
            /* sub_30790 @0x30790 用同一个 25 Hz 时钟推进战斗演出和随机流。 */
            if (spell) duel->next_tick = entering && duel->entry == 1 ? now : next_field_tick_ms(&ui->field, now);
            duel->await_retrace = !spell || entering;
        }
        return true;
    }
    fdps_saf_frame frame;
    switch (fdps_saf_playback_poll(&ui->phase->playback, &frame)) {
    case FDPS_SAF_PLAYBACK_WAIT: return false;
    case FDPS_SAF_PLAYBACK_FRAME:
        if (!upload_phase_frame(ui->phase, ui->phase->playback.sfx.saf, &frame)) phase_error(ui, kind);
        break;
    case FDPS_SAF_PLAYBACK_FINISHED:
        if (!stop_scene_phase(ui)) phase_error(ui, kind);
        else if (kind == SCENE_PHASE_EVENT) advance_battle_event(ui, EVENT_NEXT);
        break;
    case FDPS_SAF_PLAYBACK_ERROR:
        phase_error(ui, kind);
        break;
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

static void play_scene_track(setup *ui, unsigned track, bool entering) {
    if (!track) {
        stop_desktop_music(ui);
        return;
    }
    if (!entering && track == ui->scene_track && fd2_audio_music_status(ui->cd.audio) == FD2_AUDIO_MUSIC_PLAYING)
        return;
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

static void play_scene_music(setup *ui, fdps_battle_phase phase, bool entering) {
    /* 敌方行动暂停后重试，仍处于同一阶段。 */
    if (phase == FDPS_PHASE_ENEMY && ui->music_phase == phase) return;
    ui->music_phase = phase;
    const fdps_battle_rules *rules = ui->rules;
    const fdps_active_snapshot *snapshot = &ui->session.active.snapshot;
    /* sub_30CC0 @0x30cc0 按活动快照的 CD 开关开始播放。 */
    if (ui->title && !snapshot->header.cd_music) {
        stop_desktop_music(ui);
        return;
    }
    const int track = phase == FDPS_PHASE_ENEMY ? ui->battle.enemy_track : ui->battle.track;
    if (track >= 0 && (entering || phase == FDPS_PHASE_ENEMY || !rules || !rules->phase_track))
        play_scene_track(ui, (unsigned)track, entering);
    else if (rules && rules->phase_track)
        play_scene_track(ui, rules->phase_track(snapshot, phase, rules->userdata), entering);
    else if (entering && rules && rules->stage_track)
        play_scene_track(ui, rules->stage_track(snapshot, rules->userdata), entering);
    else if (snapshot->header.stage < FDPS_CAMPAIGN_STAGE_COUNT) {
        unsigned original_track = ui->original_program.battle_tracks[snapshot->header.stage][phase];
        if (original_track) play_scene_track(ui, original_track, entering);
    }
}

static void entry_dialogue_error(setup *ui) {
    snapshot_status(ui, tr(ui, "无法显示入场对白", "無法顯示入場對白"), true);
    close_scene_dialogue(&ui->dialogue);
}

static void tavern_dialogue_error(setup *ui) {
    snapshot_status(ui, tr(ui, "无法显示酒馆对白", "無法顯示酒館對白"), true);
    close_scene_dialogue(&ui->dialogue);
}

static bool dialogue_event(setup *ui, const SDL_Event *event) {
    SDL_Scancode key = SDL_SCANCODE_UNKNOWN;
    if (fd_input_key_pressed(event)) key = event->key.scancode;
    else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT &&
             event->button.y >= FOOT && event->button.y < FOOT + 28) {
        const float x = event->button.x;
        if (x >= 28 && x < 28 + BUTTON_WIDTH) key = SDL_SCANCODE_RETURN;
        if (x >= 162 && x < 162 + BUTTON_WIDTH) key = SDL_SCANCODE_ESCAPE;
    }
    const bool advance = key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER;
    const scene_dialogue_kind kind = ui->dialogue.kind;
    if (key == SDL_SCANCODE_ESCAPE || (advance && ui->dialogue.next.word == FDPS_TEXT_END)) {
        close_scene_dialogue(&ui->dialogue);
        if (kind == SCENE_DIALOGUE_EVENT) advance_battle_event(ui, key == SDL_SCANCODE_ESCAPE ? EVENT_SKIP : EVENT_NEXT);
    } else if (!advance) return false;
    else if (!upload_dialogue_page(&ui->dialogue)) {
        if (kind == SCENE_DIALOGUE_ENTRY) entry_dialogue_error(ui);
        else if (kind == SCENE_DIALOGUE_TAVERN) tavern_dialogue_error(ui);
        else if (kind == SCENE_DIALOGUE_EVENT) battle_event_error(ui, false);
        else stage_presentation_error(ui, tr(ui, "无法显示过关对白", "無法顯示過關對白"));
    }
    return true;
}

static void select_shop_offer(setup *ui, bool backward) {
    const unsigned step = backward ? FDPS_ITEM_COUNT - 1 : 1;
    do {
        ui->shop_item = (ui->shop_item + step) % FDPS_ITEM_COUNT;
    } while (!ui->battle.shop[ui->shop_item].buy && !ui->battle.shop[ui->shop_item].sell);
}

static bool open_preparation(setup *ui) {
    const fdps_session *session = &ui->session;
    const bool shop = shop_is_available(ui);
    const bool other_services = ui->battle.heal_service.price || ui->battle.tavern_dialogue[0] ||
                                ui->battle.promotion.min_level;
    if ((shop || other_services) && fdps_session_can_save(session, 0)) {
        for (unsigned i = 0; i < session->active.snapshot.header.actor_count; ++i) {
            if (!fdps_session_preparation_actor(session, i)) continue;
            ui->preparation_actor = i;
            ui->shop_item = shop ? FDPS_ITEM_COUNT - 1 : 0;
            if (shop) select_shop_offer(ui, false);
            ui->preparation_pending = (preparation_quote){0};
            if (!shop && ui->battle.shop_count) {
                SDL_SetError("Missing or invalid ITEM.DAT in MISC.VFS");
                snapshot_status(ui, tr(ui, "无法打开商店", "無法開啟商店"), true);
            } else snapshot_status(ui, NULL, false);
            ui->page = DESKTOP_PREPARATION;
            update_title(ui);
            return true;
        }
    }
    SDL_SetError("%s", shop || other_services ? "No available player unit for preparation" :
                                              "Missing or invalid ITEM.DAT in MISC.VFS");
    snapshot_status(ui, other_services ? tr(ui, "无法打开准备页", "無法開啟準備頁") :
                                        tr(ui, "无法打开商店", "無法開啟商店"), true);
    return false;
}

static bool read_field_turn_saf(const install_archive *misc, field_round *round) {
    fdps_vfs nested = {0};
    bool loaded = fdps_vfs_open_nested(&nested, misc->file, fdps_vfs_find(&misc->entries, "BASEANI.VFS")) == 0;
    if (loaded) {
        const install_archive base = {.file = misc->file, .entries = nested};
        loaded = read_scene_saf(&base, "MISC.VFS/BASEANI.VFS", "TURN.SAF",
                                &round->clips[FIELD_TURN_SAF], &round->bytes[FIELD_TURN_SAF]);
    } else SDL_SetError("Cannot load MISC.VFS/BASEANI.VFS");
    fdps_vfs_close(&nested);
    return loaded;
}

/* sub_23E20 @0x23e20 先绘制保存的镜头和地形栏，再显示当前回合并播放阵营动画。 */
static bool start_field_resume_banner(setup *ui) {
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
    if (round->measured_banner && ui->title && ui->title->fading) {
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
    field->menu_palette_phase = 15;
    field->menu_palette_clock = 0;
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

static void start_scene_entry(setup *ui) {
    const bool original_resume = ui->page == DESKTOP_CONTINUE && !ui->campaign.start_save[0] && !ui->battle.dialogue[0];
    ui->page = DESKTOP_SCENE;
    update_title(ui);
    if (ui->title && original_field_stage(ui, ui->session.active.snapshot.header.stage) && !ui->disc_prompt) {
        if (!initialize_original_field(ui, &ui->session.active, original_resume) ||
            (original_resume && !start_field_resume_banner(ui))) {
            ui->result = DESKTOP_ERROR;
            ui->done = true;
            return;
        }
        if (original_resume) return;
    }
    /* FDPS.EXE 在盘号检查通过后调用 sub_3C85B（0x30ed4）。 */
    play_scene_music(ui, FDPS_PHASE_PLAYER, true);
    if (original_resume && ui->disc_prompt) {
        ui->field.frame.mode = FDPS_FIELD_FREE;
        return;
    }
    if (!start_scene_phase(ui)) phase_error(ui, SCENE_PHASE_ROUND);
    const fdps_battle_config *battle = &ui->battle;
    if (battle->dialogue[0]) {
        const fdps_dialogue_ref ref = {.entry = battle->dialogue, .fragment = battle->fragment, .values = battle->values};
        if (!load_scene_dialogue(ui, &ref, SCENE_DIALOGUE_ENTRY)) entry_dialogue_error(ui);
    }
}

static bool read_scene_battle(fdps_battle_config *battle, const fdps_campaign_config *campaign,
                              const fdps_resume_state *scene, const fdps_disc *disc, int number) {
    const unsigned stage = scene->snapshot.header.stage;
    if (!fdps_campaign_battle_read(battle, campaign, stage, fdps_disc_last_track(number), false) ||
        !fdps_session_validate_victory(scene, &battle->victory)) return false;
    if (campaign->start_save[0] && battle->shop_count && !scene->has_item_table)
        return SDL_SetError("Shop requires a valid ITEM.DAT in MISC.VFS");
    return fdps_battle_config_bind_spell_parameters(battle, disc);
}

static void enter_scene(setup *ui, fdps_battle_config *prepared) {
    if (!ui->phase_pending) {
        ui->page = DESKTOP_SCENE;
        update_title(ui);
        return;
    }
    fdps_battle_config_close(&ui->battle);
    if (prepared) {
        ui->battle = *prepared;
        if (ui->battle.values.decimal_glyphs)
            ui->battle.values.decimal_glyphs = (const uint16_t (*)[11])&ui->battle.digits;
        prepared->speakers = NULL;
    } else if (!read_scene_battle(&ui->battle, &ui->campaign, &ui->session.active, &ui->disc, ui->disc.active)) {
        snapshot_status(ui, tr(ui, "无法读取战场配置", "無法讀取戰場設定"), true);
        fdps_battle_config_close(&ui->battle);
        if (ui->campaign.start_save[0]) return;
    }
    ui->phase_pending = false;
    ui->spell_menu = false;
    ui->spell_slot = 0;
    ui->session.experience_per_action = ui->battle.experience;
    ui->session.learn_spells_on_level_up = ui->battle.learned_spell_source;
    ui->session.stat_attacks = ui->battle.stat_attacks;
    ui->session.weapon_effects = ui->battle.weapon_effects;
    ui->session.weapon_immunity = ui->battle.weapon_immunity;
    const bool fresh = ui->page == DESKTOP_NEW_GAME || ui->page == DESKTOP_NEXT_STAGE;
    if (fresh && (ui->battle.shop_count || ui->battle.heal_service.price || ui->battle.tavern_dialogue[0] ||
                  ui->battle.promotion.min_level) &&
        open_preparation(ui)) return;
    start_scene_entry(ui);
}

static void select_preparation_actor(setup *ui, bool backward) {
    const fdps_session *session = &ui->session;
    const unsigned count = session->active.snapshot.header.actor_count;
    const unsigned step = backward ? count - 1 : 1;
    for (unsigned i = 1; i < count; ++i) {
        const unsigned index = (ui->preparation_actor + step * i) % count;
        if (!fdps_session_preparation_actor(session, index)) continue;
        ui->preparation_actor = index;
        break;
    }
}

static bool preparation_event(setup *ui, const SDL_Event *event) {
    if (ui->dialogue.texture) return dialogue_event(ui, event);

    preparation_quote *quote = &ui->preparation_pending;
    const bool pending = quote->delta || quote->promote;
    const bool shop = shop_is_available(ui);
    const fdps_recovery_service recovery = ui->battle.heal_service;
    const bool tavern = ui->battle.tavern_dialogue[0] != '\0';
    const fdps_promotion_service promotion = ui->battle.promotion;
    SDL_Scancode key = SDL_SCANCODE_UNKNOWN;
    bool backward = false;
    if (fd_input_key_pressed(event)) {
        key = event->key.scancode;
        backward = (event->key.mod & SDL_KMOD_SHIFT) != 0;
    } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT) {
        const float x = event->button.x, y = event->button.y;
        const bool last = x >= SHOP_NEXT_X && x < SHOP_NEXT_X + BUTTON_WIDTH;
        if (y >= FOOT && y < FOOT + 28) {
            if (last) key = SDL_SCANCODE_ESCAPE;
            if (pending && x >= 28 && x < 210) key = SDL_SCANCODE_RETURN;
            if (!pending) {
                const int recovery_x = shop ? RECOVERY_X : 28;
                const int service_x = preparation_service_x(shop, recovery.price != 0);
                const int promotion_x = service_x + (tavern ? PREPARATION_STEP : 0);
                if (recovery.price && x >= recovery_x && x < recovery_x + BUTTON_WIDTH) key = SDL_SCANCODE_H;
                if (tavern && x >= service_x && x < service_x + BUTTON_WIDTH) key = SDL_SCANCODE_T;
                if (promotion.min_level && x >= promotion_x && x < promotion_x + BUTTON_WIDTH) key = SDL_SCANCODE_P;
                if (shop && x >= SHOP_BUY_X && x < SHOP_BUY_X + BUTTON_WIDTH) key = SDL_SCANCODE_B;
                if (shop && x >= SHOP_SELL_X && x < SHOP_SELL_X + BUTTON_WIDTH) key = SDL_SCANCODE_S;
            }
        } else if (shop && y >= SHOP_OFFER_Y && y < SHOP_OFFER_Y + 28) {
            if (last) key = SDL_SCANCODE_RIGHT;
            if (x >= SHOP_PREV_X && x < SHOP_PREV_X + BUTTON_WIDTH) key = SDL_SCANCODE_LEFT;
        } else if (last && y >= PREPARATION_ACTOR_Y && y < PREPARATION_ACTOR_Y + 28) key = SDL_SCANCODE_TAB;
    }
    if (key == SDL_SCANCODE_ESCAPE) {
        if (!pending) {
            snapshot_status(ui, NULL, false);
            start_scene_entry(ui);
        }
        *quote = (preparation_quote){0};
        return true;
    }
    if (pending) {
        if (key != SDL_SCANCODE_RETURN && key != SDL_SCANCODE_KP_ENTER) return false;
        const bool restore = quote->gain.hp || quote->gain.mp;
        if (quote->promote) {
            const bool ok = fdps_session_preparation_promote(&ui->session, ui->preparation_actor, promotion,
                                                             &quote->promotion, true);
            snapshot_status(ui, ok ? tr(ui, "已转职", "已轉職") : tr(ui, "无法转职", "無法轉職"), !ok);
        } else if (restore) {
            const bool ok = fdps_session_preparation_recover(&ui->session, ui->preparation_actor, recovery,
                                                             &quote->gain, true);
            snapshot_status(ui, ok ? tr(ui, "已回复", "已回復") : tr(ui, "无法回复", "無法回復"), !ok);
        } else {
            const int32_t delta = quote->delta;
            const bool ok = fdps_session_shop_trade(&ui->session, ui->preparation_actor, ui->shop_item, delta, true);
            snapshot_status(ui, ok ? (delta < 0 ? tr(ui, "已买入", "已買入") : tr(ui, "已卖出", "已賣出")) :
                                     tr(ui, "无法交易", "無法交易"), !ok);
        }
        *quote = (preparation_quote){0};
        return true;
    }
    if (shop && (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT))
        select_shop_offer(ui, key == SDL_SCANCODE_LEFT);
    else if (key == SDL_SCANCODE_TAB && (shop || recovery.price || promotion.min_level))
        select_preparation_actor(ui, backward);
    else if (key == SDL_SCANCODE_T && tavern) {
        const fdps_dialogue_ref ref = {.entry = ui->battle.tavern_dialogue, .fragment = ui->battle.tavern_fragment,
                                       .values = ui->battle.values};
        if (!load_scene_dialogue(ui, &ref, SCENE_DIALOGUE_TAVERN)) tavern_dialogue_error(ui);
        else snapshot_status(ui, NULL, false);
        return true;
    } else if (key == SDL_SCANCODE_P && promotion.min_level) {
        const bool ok = fdps_session_preparation_promote(&ui->session, ui->preparation_actor, promotion,
                                                         &quote->promotion, false);
        quote->promote = ok;
        snapshot_status(ui, ok ? NULL : tr(ui, "无法转职", "無法轉職"), !ok);
        return true;
    } else if (key == SDL_SCANCODE_H && recovery.price) {
        const bool ok = fdps_session_preparation_recover(&ui->session, ui->preparation_actor, recovery,
                                                         &quote->gain, false);
        if (ok) quote->delta = -(int32_t)recovery.price;
        snapshot_status(ui, ok ? NULL : tr(ui, "无法回复", "無法回復"), !ok);
        return true;
    } else if (shop && (key == SDL_SCANCODE_B || key == SDL_SCANCODE_S)) {
        const fdps_shop_offer offer = ui->battle.shop[ui->shop_item];
        const int32_t delta = key == SDL_SCANCODE_B ? -(int32_t)offer.buy : (int32_t)offer.sell;
        if (!delta) return false;
        const bool ok = fdps_session_shop_trade(&ui->session, ui->preparation_actor, ui->shop_item, delta, false);
        if (ok) quote->delta = delta;
        snapshot_status(ui, ok ? NULL : tr(ui, "无法交易", "無法交易"), !ok);
        return true;
    } else return false;
    snapshot_status(ui, NULL, false);
    return true;
}

static void close_snapshot(setup *ui) {
    if (ui->page == DESKTOP_SCENE_SAVE) {
        /* 返回时恢复场景内的光标和预览。 */
        ui->page = DESKTOP_SCENE;
        snapshot_status(ui, NULL, false);
        update_title(ui);
        return;
    }
    if (ui->disc.selected_roots[0] || ui->disc.selected_roots[1]) {
        /* 主菜单和随后的片头沿用启动设置中的目录。 */
        if (ui->cd.audio && fdps_cd_audio_release_music(ui->cd.audio) != 0) {
            snapshot_status(ui, tr(ui, "无法挂载光盘", "無法掛載光碟"), true);
            return;
        }
        if (!inspect(ui, &ui->paths)) {
            snapshot_status(ui, tr(ui, "无法检查当前路径", "無法檢查目前路徑"), true);
            return;
        }
    }
    close_field_round(&ui->field);
    close_field_cure(&ui->field);
    close_map_spell(&ui->field);
    ui->field.reward = (field_reward){0};
    fdps_session_close(&ui->session);
    fdps_battle_config_close(&ui->battle);
    ui->phase_pending = false;
    ui->stage_state = SCENE_STAGE_IDLE;
    ui->stage_victory = false;
    ui->stage_outro_done = false;
    clear_battle_event(ui);
    ui->save_entry = 0;
    snapshot_status(ui, NULL, false);
    if (ui->page == DESKTOP_NEW_GAME) ui->selected = MENU_NEW_GAME;
    else ui->selected = ui->page == DESKTOP_CONTINUE ? MENU_CONTINUE : MENU_SNAPSHOT;
    if (ui->title) enter_original_title(ui);
    else {
        ui->page = DESKTOP_MENU;
        update_title(ui);
    }
    if (ui->scene_track) stop_desktop_music(ui);
    /* 返回标题时恢复启动盘的菜单曲目。 */
    if (ui->cd.audio && (ui->disc.active != ui->menu_disc || fd2_audio_music_status(ui->cd.audio) != FD2_AUDIO_MUSIC_PLAYING))
        play_menu_music(ui);
}

static void cancel_snapshot_load(setup *ui) {
    if (snapshot_starts_scene(ui)) {
        close_snapshot(ui);
        return;
    }
    fdps_session_cancel(&ui->session);
    ui->selected = SNAPSHOT_LOAD;
    if (ui->page == DESKTOP_NEXT_STAGE) {
        enter_scene(ui, NULL);
        snapshot_status(ui, tr(ui, "已取消交接", "已取消交接"), false);
    } else snapshot_status(ui, tr(ui, "已取消读取", "已取消讀取"), false);
}

static const char *snapshot_load_error(const setup *ui) {
    return ui->page == DESKTOP_NEXT_STAGE ? tr(ui, "无法进入下一关", "無法進入下一關") :
                                           tr(ui, "无法读取存档", "無法讀取存檔");
}

static void commit_snapshot(setup *ui) {
    fdps_session *session = &ui->session;
    const bool advancing = ui->page == DESKTOP_NEXT_STAGE;
    const bool enters_scene = advancing || snapshot_starts_scene(ui) || ui->page == DESKTOP_SCENE_SAVE;
    const fdps_resume_state *pending = enters_scene && ui->campaign.start_save[0]
        ? fdps_resume_pending_scene(session->pending) : NULL;
    const bool binds_rules = pending != NULL;
    fdps_battle_config prepared = {0};
    int (*release)(void *) = ui->cd.audio ? fdps_cd_audio_release_music : NULL;
    /* 先绑定目标场景的规则，失败时保留候选、活动场景和当前盘。 */
    if ((binds_rules && !read_scene_battle(&prepared, &ui->campaign, pending, &ui->disc, session->target_disc)) ||
        fdps_session_commit(session, release, ui->cd.audio) != FDPS_DISC_OK) {
        snapshot_status(ui, snapshot_load_error(ui), true);
        fdps_battle_config_close(&prepared);
        return;
    }
    const char *notice = session->loaded_slot ? tr(ui, "已读取手工槽", "已讀取手工槽") :
                                               tr(ui, "已读取活动快照", "已讀取活動快照");
    if (advancing) notice = tr(ui, "已进入下一关", "已進入下一關");
    snapshot_status(ui, notice, false);
    ui->stage_state = SCENE_STAGE_IDLE;
    ui->stage_victory = false;
    ui->stage_outro_done = false;
    clear_battle_event(ui);
    ui->phase_pending = !session->loaded_slot;
    if (enters_scene) enter_scene(ui, binds_rules ? &prepared : NULL);
    fdps_battle_config_close(&prepared);
}

/* sub_23E20 @0x23e20 先绘制地形及回合演出，再调 sub_30CC0 @0x30cc0 检查盘号。 */
static bool start_disc_prompt(setup *ui, const fdps_resume_state *pending) {
    original_field *field = &ui->field;
    ui->disc_prompt = SDL_calloc(1, sizeof(*ui->disc_prompt));
    if (!ui->disc_prompt || !initialize_original_field(ui, pending, true) || !start_field_resume_banner(ui)) return false;
    const unsigned stage = pending->snapshot.header.stage;
    world_raster raster = {field, SDL_GetTicksNS()};
    if (!fdps_opening_scene_draw_resume(field->scene, pending, (unsigned)raster_tick(field, raster.started),
                                       sample_scheduled_raster, &raster, true, NULL, field->view.framebuffer))
        return false;
    prepare_world_copy(ui, &field->view, stage, true, raster.started + SDL_US_TO_NS(raster.raster_us + 260u));
    SDL_memcpy(field->round->background, field->view.framebuffer, sizeof(field->round->background));
    return true;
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
        prompt->slide_draw_ns = field->round->banner_draw_ns -
                                SDL_US_TO_NS(FIELD_BANNER_LOOP_US) + SDL_US_TO_NS(DISC_CHECK_US + DISC_OPEN_SETUP_US);
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field resume banner finished");
        close_field_round(field);
        stop_desktop_music(ui);
        SDL_memcpy(prompt->background, pixels, sizeof(prompt->background));
        prompt->step = DISC_PROMPT_RESTORE;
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
        unsigned ready_us;
        if (!fdps_opening_scene_draw_resume(field->scene, pending, (unsigned)raster_tick(field, raster.started),
                                           sample_scheduled_raster, &raster, false, &ready_us, prompt->background))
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
        commit_snapshot(ui);
        if (!ui->session.pending) {
            SDL_free(ui->disc_prompt);
            ui->disc_prompt = NULL;
        } else {
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS disc prompt rejected CD%d: %s",
                         ui->session.target_disc, ui->snapshot_error);
            prompt->step = DISC_PROMPT_OPEN;
            prompt->frame = 0;
            prompt->slide_draw_ns += SDL_US_TO_NS(DISC_RETRY_US + DISC_OPEN_SETUP_US - 15u);
            field->next_motion = field_wait_ms(prompt->slide_draw_ns, true);
        }
        return true;
    }
    return false;
}

static void check_stage_after_action(setup *ui) {
    if (ui->battle.destination.next_save[0] || ui->battle.destination.ending || ui->battle.victory_routes ||
        (ui->rules && ui->rules->next_stage))
        ui->stage_state = SCENE_STAGE_CHECK;
}

static bool disc_ready_to_switch(const setup *ui) {
#ifdef SDL_PLATFORM_EMSCRIPTEN
    return true; /* 浏览器导入器已准备两盘。 */
#else
    return ui->disc.zip || ui->session.target_disc == ui->disc.active;
#endif
}

static void open_stage_confirmation(setup *ui) {
    ui->stage_state = SCENE_STAGE_RETRY;
    ui->page = DESKTOP_NEXT_STAGE;
    ui->selected = SNAPSHOT_LOAD;
    snapshot_status(ui, NULL, false);
    update_title(ui);
    if (disc_ready_to_switch(ui)) commit_snapshot(ui);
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

static bool start_scene_ending(setup *ui, const fdps_cutscene *cut, bool original) {
    if (!cut) return SDL_SetError("A verified disc is required for the ending");
    scene_ending *ending = SDL_calloc(1, sizeof(*ending));
    if (!ending) return SDL_OutOfMemory();
    ui->ending = ending;
    ending->original = original;
    if (original) {
        /* sub_30F40 @0x30f40 调用 sub_3C4A7 停止计时，再启动 FD.EXE。 */
        advance_game_clock(ui, SDL_GetTicksNS());
        ui->field.clock.paused = true;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS ending clock suspended tick=%" PRIu64 " RNG=0x%08" PRIx32,
                     ui->field.clock.ticks, ui->session.field_random_state);
    }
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
    if (ui->ending && ui->ending->original) {
        ui->result = DESKTOP_ERROR;
        ui->done = true;
        return;
    }
    const bool playing = ui->ending && ui->ending->playback.audio;
    snapshot_status(ui, tr(ui, "无法播放过场", "無法播放過場"), true);
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", ui->snapshot_error);
    close_scene_ending(ui);
    ui->page = DESKTOP_SCENE;
    ui->stage_state = SCENE_STAGE_RETRY;
    update_title(ui);
    if (playing && ui->scene_track) play_scene_track(ui, ui->scene_track, true);
}

static void finish_ending(setup *ui) {
    const bool original = ui->ending->original;
    close_scene_ending(ui);
    if (original) {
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
        return;
    }
    ui->page = DESKTOP_SCENE;
    ui->stage_state = SCENE_STAGE_RETRY;
    update_title(ui);
    close_snapshot(ui);
    if (ui->page == DESKTOP_MENU) ui->selected = ui->campaign.start_save[0] ? MENU_NEW_GAME : MENU_CONTINUE;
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

static void finish_stage_presentation(setup *ui) {
    ui->stage_outro_done = true;
    if (ui->session.pending) open_stage_confirmation(ui);
    else if (!start_scene_ending(ui, ui->battle.destination.ending, false)) ending_error(ui);
}

static void prepare_stage_presentation(setup *ui, const fdps_active_snapshot *snapshot) {
    if (ui->stage_outro_done) {
        finish_stage_presentation(ui);
        return;
    }
    const fdps_battle_rules *rules = ui->rules;
    fdps_battle_config cue;
    if (!fdps_campaign_battle_read(&cue, &ui->campaign, snapshot->header.stage, 0, true)) {
        stage_presentation_error(ui, tr(ui, "无法读取战场配置", "無法讀取戰場設定"));
        return;
    }
    fdps_dialogue_ref ref = {0};
    if (cue.dialogue[0]) ref = (fdps_dialogue_ref){.entry = cue.dialogue, .fragment = cue.fragment, .values = cue.values};
    else if (rules && rules->stage_dialogue) ref = rules->stage_dialogue(snapshot, rules->userdata);
    if (ref.entry && !load_scene_dialogue(ui, &ref, SCENE_DIALOGUE_OUTRO)) {
        fdps_battle_config_close(&cue);
        stage_presentation_error(ui, tr(ui, "无法显示过关对白", "無法顯示過關對白"));
        return;
    }
    const char *outro = cue.animation[0] ? cue.animation : NULL;
    if (!outro && rules && rules->stage_outro) outro = rules->stage_outro(snapshot, rules->userdata);
    const bool animation_ok = !outro || start_grid_saf(ui, outro, SCENE_PHASE_OUTRO);
    fdps_battle_config_close(&cue);
    if (!animation_ok) {
        phase_error(ui, SCENE_PHASE_OUTRO);
        return;
    }
    if (ui->phase || ui->dialogue.texture) {
        ui->stage_state = SCENE_STAGE_OUTRO;
        snapshot_status(ui, NULL, false);
    } else finish_stage_presentation(ui);
}

static bool poll_stage_change(setup *ui) {
    if (ui->ending || ui->movement.cells || ui->phase || ui->dialogue.texture || ui->event_trigger != BATTLE_EVENT_NONE)
        return false;
    if (ui->stage_state == SCENE_STAGE_OUTRO) {
        finish_stage_presentation(ui);
        return true;
    }
    if (ui->stage_state != SCENE_STAGE_CHECK) return false;
    ui->stage_state = SCENE_STAGE_IDLE;

    fdps_session *session = &ui->session;
    const fdps_active_snapshot *current = &session->active.snapshot;
    const fdps_stage_destination *destination = &ui->battle.destination;
    fdps_active_snapshot next = {0};
    SDL_ClearError();
    fdps_stage_result result = FDPS_STAGE_UNCHANGED;
    if (ui->rules && ui->rules->next_stage) result = ui->rules->next_stage(current, &next, ui->rules->userdata);
    else if ((destination->next_save[0] || destination->ending || ui->battle.victory_routes) &&
             (ui->stage_victory || fdps_session_victory_reached(session, &ui->battle.victory))) {
        if (!ui->stage_victory) {
            if (!fdps_victory_flow_read(&ui->event_flow, ui->campaign.source, current->header.stage,
                                        ui->battle.victory_routes)) {
                ui->enemy_phase = false;
                stage_presentation_error(ui, tr(ui, "无法读取过关配置", "無法讀取過關設定"));
                return true;
            }
            if (ui->event_flow.configured) {
                /* 固定已确认的胜利，等待剧情结束后再准备下一关。 */
                ui->stage_victory = true;
                ui->enemy_phase = false;
                ui->event_trigger = BATTLE_EVENT_VICTORY;
                ui->event_step = 1;
                ui->stage_state = SCENE_STAGE_CHECK;
                return true;
            }
        }
        if (destination->ending) {
            ui->enemy_phase = false;
            ui->stage_state = SCENE_STAGE_RETRY;
            prepare_stage_presentation(ui, current);
            return true;
        }
        result = fdps_session_load_next(session, destination->next_save, ui->battle.carry_party, &next) ?
                 FDPS_STAGE_READY : FDPS_STAGE_ERROR;
    }
    if (result == FDPS_STAGE_UNCHANGED) return false;
    ui->enemy_phase = false;
    ui->stage_state = SCENE_STAGE_RETRY;
    if (result != FDPS_STAGE_READY) {
        if (!*SDL_GetError()) SDL_SetError("Cannot prepare the next stage");
    } else if (next.header.stage == current->header.stage) {
        SDL_SetError("The next stage must differ from the current stage");
    } else if (fdps_session_begin_active(session, &next)) {
        prepare_stage_presentation(ui, current);
        return true;
    }
    snapshot_status(ui, tr(ui, "无法进入下一关", "無法進入下一關"), true);
    return true;
}

static bool choose_snapshot_disc(setup *ui) {
    fdps_session *session = &ui->session;
    if (!session->pending) return false;
    const char *directory = fdps_resume_selected_directory(session->pending);
    ui->picker = fd2_folder_open(ui->window, FD2_PICK_DIRECTORY,
        directory ? directory : fdps_disc_directory(&ui->disc, session->target_disc));
    if (!ui->picker) snapshot_status(ui, tr(ui, "无法打开目录选择器", "無法開啟目錄選擇器"), true);
    return true;
}

static bool poll_picker(setup *ui) {
    fd2_folder_request *request = ui->picker;
    if (!request || !SDL_GetAtomicInt(&request->done)) return false;
    ui->picker = NULL;
    if (ui->session.pending) {
        if (*request->error) {
            SDL_SetError("%s", request->error);
            snapshot_status(ui, tr(ui, "目录选择失败", "選擇目錄失敗"), true);
        } else if (*request->path) {
            ui->selected = SNAPSHOT_LOAD;
            if (!fdps_resume_select_directory(ui->session.pending, request->path))
                snapshot_status(ui, snapshot_load_error(ui), true);
            else if (!ui->disc_prompt) commit_snapshot(ui);
        }
    }
    fd2_folder_release(request);
    return true;
}

static void activate_snapshot(setup *ui) {
    fdps_session *session = &ui->session;
    if (session->pending) {
        if (ui->selected == SNAPSHOT_SAVE) cancel_snapshot_load(ui);
        else commit_snapshot(ui);
        return;
    }
    const char *path = fdps_save_path(&ui->paths);
    switch (ui->selected) {
    case SNAPSHOT_LOAD: {
        const char *source = ui->page == DESKTOP_NEW_GAME ? ui->campaign.start_save : path;
        bool ready = false;
        if (ui->config->unreadable) SDL_SetError("Cannot read configuration %s", ui->config->path);
        else ready = fdps_session_begin_load(session, source, ui->save_entry);
        snapshot_status(ui, ready ? NULL : tr(ui, "无法读取存档", "無法讀取存檔"), !ready);
        if (ready && snapshot_starts_scene(ui) && disc_ready_to_switch(ui)) {
            commit_snapshot(ui);
        } else if (ready && ui->page == DESKTOP_CONTINUE && ui->title) {
            const fdps_resume_state *pending = fdps_resume_pending_scene(session->pending);
            if (pending && original_field_stage(ui, pending->snapshot.header.stage) && !start_disc_prompt(ui, pending)) {
                ui->result = DESKTOP_ERROR;
                ui->done = true;
            }
        }
        break;
    }
    case SNAPSHOT_SAVE: {
        if (snapshot_starts_scene(ui)) {
            close_snapshot(ui);
            break;
        }
        if (!fdps_session_can_save(session, ui->save_entry)) break;
        if (!ui->campaign_ready) SDL_SetError("Cannot validate the campaign save path");
        fd2_replace_result result = ui->campaign_ready && fdps_campaign_can_save(&ui->campaign, path) ?
            fdps_session_save(session, path, ui->save_entry) : FD2_REPLACE_FAILED;
        if (result == FD2_REPLACE_OK)
            snapshot_status(ui, ui->save_entry ? tr(ui, "已保存手工槽", "已儲存手工槽") :
                                               tr(ui, "已保存活动快照", "已儲存活動快照"), false);
        else if (result == FD2_REPLACE_UNSYNCED)
            snapshot_status(ui, tr(ui, "存档已保存，目录同步失败", "存檔已儲存，目錄同步失敗"), false);
        else snapshot_status(ui, tr(ui, "无法保存存档", "無法儲存存檔"), true);
        break;
    }
    case SNAPSHOT_BACK: close_snapshot(ui); break;
    }
}

static void sync_field_camera(setup *ui) {
    fdps_saved_cell *camera = &ui->session.active.snapshot.header.camera;
    camera->x = (uint8_t)(ui->field.frame.camera_x / FDPS_TILE_PREVIEW_SIDE);
    camera->y = (uint8_t)(ui->field.frame.camera_y / FDPS_TILE_PREVIEW_SIDE);
}

static void play_field_sfx(setup *ui, const char *cue, const char *action) {
    if (ui->cd.audio && ui->session.active.snapshot.header.wave_effects &&
        fdps_wav_play_misc_sfx(ui->cd.audio, &ui->disc, 0, true, cue, 1.0f, NULL) == 0)
        SDL_LogDebug(SDL_LOG_CATEGORY_AUDIO, "FDPS field %s source MISC.VFS/BASEWAV.VFS/%s", action, cue);
}

static bool move_snapshot_cursor(setup *ui, int dx, int dy) {
    if (ui->save_entry || !fdps_session_move_cursor(&ui->session, dx, dy)) return false;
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
    snapshot_status(ui, NULL, false);
    return true;
}

static bool select_snapshot_entry(setup *ui, unsigned entry) {
    if (ui->page != DESKTOP_SNAPSHOT || ui->session.pending) return false;
    ui->save_entry = entry;
    ui->selected = SNAPSHOT_LOAD;
    snapshot_status(ui, NULL, false);
    return true;
}

static bool move_snapshot_with_key(setup *ui, SDL_Scancode key) {
    switch (key) {
    case SDL_SCANCODE_LEFT: return move_snapshot_cursor(ui, -1, 0);
    case SDL_SCANCODE_RIGHT: return move_snapshot_cursor(ui, 1, 0);
    case SDL_SCANCODE_UP: return move_snapshot_cursor(ui, 0, -1);
    case SDL_SCANCODE_DOWN: return move_snapshot_cursor(ui, 0, 1);
    default: return false;
    }
}

static bool open_scene(setup *ui) {
    if (!can_open_scene(ui)) return false;
    snapshot_status(ui, NULL, false);
    enter_scene(ui, NULL);
    return true;
}

static bool choose_scene_cell(setup *ui, float x, float y) {
    if (original_field_active(ui)) {
        const fdps_field_view *field = &ui->field.frame;
        if (ui->field.walk_queued || (field->mode != FDPS_FIELD_FREE && field->mode != FDPS_FIELD_SELECT_LANDING))
            return false;
        if (!(x >= 4 && x < VGA_W - 4 && y >= 4 && y < VGA_H - 4)) return false;
        const fdps_saved_cell cursor = fdps_session_cursor(&ui->session);
        const int col = (field->camera_x + (int)x - 4) / FDPS_TILE_PREVIEW_SIDE;
        const int row = (field->camera_y + (int)y - 4) / FDPS_TILE_PREVIEW_SIDE;
        return move_snapshot_cursor(ui, col - cursor.x, row - cursor.y);
    }
    const fdps_grid_view view = fdps_session_grid_view(&ui->session, SCENE_COLUMNS, SCENE_ROWS);
    x -= SCENE_GRID_X;
    y -= SCENE_GRID_Y;
    if (!(x >= 0 && y >= 0 && x < (float)(view.width * SCENE_CELL) && y < (float)(view.height * SCENE_CELL)))
        return false;
    unsigned px = (unsigned)x, py = (unsigned)y;
    if (px % SCENE_CELL == SCENE_CELL - 1 || py % SCENE_CELL == SCENE_CELL - 1) return false;
    unsigned col = view.x + px / SCENE_CELL, row = view.y + py / SCENE_CELL;
    if (fdps_session_target_count(&ui->session) || fdps_session_has_spell_targets(&ui->session)) {
        if (!fdps_session_select_target(&ui->session, col, row)) return false;
        snapshot_status(ui, NULL, false);
        return true;
    }
    const fdps_saved_cell cursor = fdps_session_cursor(&ui->session);
    return move_snapshot_cursor(ui, (int)col - cursor.x, (int)row - cursor.y);
}

/* 移动提交后借用的记录仍在原快照中。战败离场的单位不触发落点事件。 */
static void queue_cell_event(setup *ui, const fdps_saved_unit *mover) {
    if (!mover || (mover->flags & FDPS_SAVED_UNIT_ABSENT) || !fdps_save_unit_hp(mover)) return;
    if (ui->field.scene && !ui->field.round) {
        fdps_field_event_action arrival;
        if (!fdps_session_field_arrival(&ui->session, mover->cell, 1, &arrival)) {
            ui->done = true;
            ui->result = DESKTOP_ERROR;
            return;
        }
        if (arrival.landing)
            ui->field.landing_actor = (unsigned)(mover - ui->session.active.snapshot.actors) + 1u;
    }
    ui->event_cell = mover->cell;
    ui->event_trigger = BATTLE_EVENT_CELL;
}

static const fdps_saved_unit *route_mover(const fdps_session *session) {
    const fdps_saved_cell *cells;
    const size_t length = fdps_session_route_cells(session, &cells);
    return length > 1 ? fdps_session_actor_at(session, cells[length - 1].x, cells[length - 1].y) : NULL;
}

static bool confirm_scene_target(setup *ui) {
    fdps_session *session = &ui->session;
    if (fdps_session_has_spell_targets(session)) return false;
    if (!fdps_session_target_count(session)) {
        if (!fdps_session_can_commit_wait(session)) return false;
        if (!fdps_session_begin_targets(session))
            snapshot_status(ui, tr(ui, "无法选定目标", "無法選定目標"), true);
        else snapshot_status(ui, NULL, false);
        return true;
    }
    fdps_attack_animation animation;
    scene_phase_kind kind = SCENE_PHASE_PREVIEW;
    snapshot_status(ui, NULL, false);
    fdps_attack_resolver resolve = ui->rules ? ui->rules->resolve_attack : NULL;
    void *userdata = resolve ? ui->rules->userdata : &ui->battle;
    if (!resolve && ui->battle.strike) resolve = fdps_battle_config_attack;
    const bool field_attack = ui->field.frame.mode == FDPS_FIELD_TARGET;
    if (field_attack && !resolve && !session->stat_attacks) {
        const fdps_saved_unit *attacker, *defender;
        /* sub_15D00 @0x15d00 在 0x15fa7 直接播放玩家普攻的完整演出。 */
        if (!fdps_session_target_pair(session, &attacker, &defender) ||
            !prepare_original_duel(ui, attacker, defender, SDL_GetTicksNS()))
            phase_error(ui, SCENE_PHASE_ATTACK);
        return true;
    }
    if (resolve || session->stat_attacks) {
        const fdps_saved_unit *mover = route_mover(session);
        if (!fdps_session_commit_attack(session, resolve, userdata, &animation)) {
            snapshot_status(ui, tr(ui, "无法确认攻击", "無法確認攻擊"), true);
            return true;
        }
        kind = SCENE_PHASE_ATTACK;
        if (!resolve) {
            const char *notice = animation.missed ? tr(ui, "攻击未命中", "攻擊未命中") :
                                 animation.critical ? tr(ui, "已暴击", "已暴擊") : tr(ui, "已攻击", "已攻擊");
            snapshot_status(ui, notice, false);
        }
        queue_cell_event(ui, mover);
        check_stage_after_action(ui);
    } else if (!fdps_session_prepare_attack_preview(session, &animation)) {
        phase_error(ui, kind);
        return true;
    }
    if (!start_attack_animation(ui, &animation, kind)) phase_error(ui, kind);
    return true;
}

static bool preview_scene_spell(setup *ui) {
    const bool ok = fdps_session_begin_spell_targets(&ui->session, *scene_spell(ui));
    if (ok) ui->spell_menu = false;
    snapshot_status(ui, ok ? NULL : tr(ui, "无法选择法术目标", "無法選擇法術目標"), !ok);
    return true;
}

static bool confirm_scene_spell(setup *ui) {
    fdps_session *session = &ui->session;
    const unsigned numbered = ui->battle.spell_count;
    if (!ui->battle.spell.mp_cost && !numbered) return false;
    if (!fdps_session_has_spell_targets(session)) {
        if (!fdps_session_can_commit_wait(session)) return false;
        if (!numbered) return preview_scene_spell(ui);
        const scene_spell_choices choices = available_scene_spells(ui);
        if (choices.count) {
            ui->spell_menu = true;
            ui->spell_slot = choices.slots[0];
        }
        snapshot_status(ui, choices.count ? NULL : tr(ui, "没有可用法术", "沒有可用法術"), false);
        return true;
    }
    const fdps_saved_unit *mover = route_mover(session);
    const fdps_cast_result result = fdps_session_commit_spell(session);
    if (result == FDPS_CAST_REJECTED) {
        snapshot_status(ui, tr(ui, "无法施法", "無法施法"), true);
        return true;
    }
    const char *notice = "已施法";
    if (result == FDPS_CAST_MISSED) notice = tr(ui, "法术未命中", "法術未命中");
    else if (result == FDPS_CAST_PARTIAL) notice = tr(ui, "有目标未命中", "有目標未命中");
    else if (result == FDPS_CAST_IMMUNITY) notice = tr(ui, "有目标免疫", "有目標免疫");
    snapshot_status(ui, notice, false);
    queue_cell_event(ui, mover);
    check_stage_after_action(ui);
    const char *animation = numbered ? ui->battle.spells[ui->spell_slot].animation : ui->battle.animation;
    if (animation[0] && !start_grid_saf(ui, animation, SCENE_PHASE_SPELL))
        phase_error(ui, SCENE_PHASE_SPELL);
    return true;
}

static bool scene_spell_menu_event(setup *ui, const SDL_Event *event) {
    const scene_spell_choices choices = available_scene_spells(ui);
    SDL_Scancode key = SDL_SCANCODE_UNKNOWN;
    if (fd_input_key_pressed(event)) key = event->key.scancode;
    else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT) {
        const float x = event->button.x, y = event->button.y;
        if (y >= FOOT && y < FOOT + 28) {
            if (x >= 162 && x < 162 + BUTTON_WIDTH) key = SDL_SCANCODE_ESCAPE;
            else if (x >= SCENE_SPELL_X && x < SCENE_SPELL_X + BUTTON_WIDTH) key = SDL_SCANCODE_F9;
        } else if (x >= SCENE_SPELL_LIST_X + 8 && x < SCENE_SPELL_LIST_X + SCENE_SPELL_LIST_WIDTH - 8 &&
                   y >= SCENE_SPELL_LIST_Y && y < SCENE_SPELL_LIST_Y + SCENE_SPELL_LIST_ROWS * SCENE_SPELL_LIST_ROW) {
            const unsigned first = choices.selected / SCENE_SPELL_LIST_ROWS * SCENE_SPELL_LIST_ROWS;
            const unsigned chosen = first + (unsigned)(y - SCENE_SPELL_LIST_Y) / SCENE_SPELL_LIST_ROW;
            if (chosen >= choices.count) return false;
            ui->spell_slot = choices.slots[chosen];
            snapshot_status(ui, NULL, false);
            return true;
        }
    }
    if (key == SDL_SCANCODE_ESCAPE) {
        ui->spell_menu = false;
    } else if (!choices.count) return false;
    else if (key == SDL_SCANCODE_F9 || key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER) {
        ui->spell_slot = choices.slots[choices.selected];
        return preview_scene_spell(ui);
    } else if (key == SDL_SCANCODE_UP || key == SDL_SCANCODE_DOWN || key == SDL_SCANCODE_TAB) {
        const unsigned step = key == SDL_SCANCODE_UP ? choices.count - 1 : 1;
        ui->spell_slot = choices.slots[(choices.selected + step) % choices.count];
    } else return false;
    snapshot_status(ui, NULL, false);
    return true;
}

static bool confirm_scene_item(setup *ui, fdps_item_action item) {
    fdps_session *session = &ui->session;
    const char *select_error, *commit_error, *committed;
    switch (item.kind) {
    case FDPS_ITEM_HEAL:
        select_error = tr(ui, "无法选择物品", "無法選擇物品");
        commit_error = tr(ui, "无法使用物品", "無法使用物品");
        committed = "已使用物品";
        break;
    case FDPS_ITEM_GIVE:
        select_error = tr(ui, "无法选择交接目标", "無法選擇交接目標");
        commit_error = tr(ui, "无法交接物品", "無法交接物品");
        committed = "已交接物品";
        break;
    case FDPS_ITEM_EQUIP:
        select_error = commit_error = tr(ui, "无法换装", "無法換裝");
        committed = tr(ui, "已换装", "已換裝");
        break;
    case FDPS_ITEM_DISCARD:
        select_error = commit_error = tr(ui, "无法弃置物品", "無法棄置物品");
        committed = tr(ui, "已弃置物品", "已棄置物品");
        break;
    default: return false;
    }
    if (!fdps_session_item_preview(session, NULL, NULL)) {
        if (!fdps_session_can_commit_wait(session)) return false;
        if (!fdps_session_begin_item(session, item)) snapshot_status(ui, select_error, true);
        else snapshot_status(ui, NULL, false);
        return true;
    }
    const fdps_saved_unit *mover = route_mover(session);
    if (!fdps_session_commit_item(session)) {
        snapshot_status(ui, commit_error, true);
        return true;
    }
    snapshot_status(ui, committed, false);
    queue_cell_event(ui, mover);
    check_stage_after_action(ui);
    return true;
}

static bool toggle_scene_route(setup *ui) {
    if (ui->session.route) fdps_session_cancel_route(&ui->session);
    else if (!fdps_session_can_begin_route(&ui->session)) return false;
    else if (!fdps_session_begin_route(&ui->session)) {
        snapshot_status(ui, tr(ui, "路线不可用", "路線無法使用"), true);
        return true;
    }
    snapshot_status(ui, NULL, false);
    return true;
}

static bool commit_scene_wait(setup *ui) {
    if (!fdps_session_can_commit_wait(&ui->session)) return false;
    const fdps_saved_cell *cells;
    const size_t length = fdps_session_route_cells(&ui->session, &cells);
    scene_move movement = {0};
    if (length > 1) {
        movement.cells = SDL_malloc(length * sizeof(*cells));
        if (!movement.cells) {
            SDL_OutOfMemory();
            snapshot_status(ui, tr(ui, "无法确认行动", "無法確認行動"), true);
            return true;
        }
        SDL_memcpy(movement.cells, cells, length * sizeof(*cells));
        movement.actor = fdps_session_actor_at(&ui->session, cells[length - 1].x, cells[length - 1].y);
        movement.length = length;
        movement.duration = animation_duration(&ui->field, SDL_min((length - 1) * SCENE_MOVE_STEP_MS,
                                                                  (size_t)SCENE_MOVE_MAX_MS));
    }
    if (fdps_session_commit_wait(&ui->session)) {
        movement.start = SDL_GetTicks();
        ui->movement = movement;
        snapshot_status(ui, movement.cells ? tr(ui, "行动中", "行動中") : tr(ui, "已待机", "已待機"), false);
        queue_cell_event(ui, movement.actor);
        check_stage_after_action(ui);
    } else {
        SDL_free(movement.cells);
        snapshot_status(ui, tr(ui, "无法确认行动", "無法確認行動"), true);
    }
    return true;
}

static void finish_scene_move(setup *ui) {
    SDL_free(ui->movement.cells);
    ui->movement = (scene_move){0};
    snapshot_status(ui, tr(ui, "已待机", "已待機"), false);
}

static bool finish_scene_round(setup *ui) {
    fdps_session *session = &ui->session;
    if (!scene_round_ready(ui, false)) {
        if (!can_start_enemy_phase(ui)) return false;
        ui->enemy_phase = true;
        play_scene_music(ui, FDPS_PHASE_ENEMY, false);
        snapshot_status(ui, NULL, false);
        return true;
    }
    ui->enemy_phase = false;
    const fdps_saved_active_header *header = &session->active.snapshot.header;
    if (!fdps_session_finish_round(session, header->stage, header->turn)) {
        snapshot_status(ui, tr(ui, "无法进入下一回合", "無法進入下一回合"), true);
        return true;
    }
    play_scene_music(ui, FDPS_PHASE_PLAYER, false);
    snapshot_status(ui, NULL, false);
    ui->event_trigger = BATTLE_EVENT_ROUND;
    if (!start_scene_phase(ui)) phase_error(ui, SCENE_PHASE_ROUND);
    check_stage_after_action(ui);
    return true;
}

static bool poll_enemy_phase(setup *ui) {
    if (!ui->enemy_phase || ui->phase) return false;
    fdps_session *session = &ui->session;
    if (scene_round_ready(ui, false)) return finish_scene_round(ui);

    fdps_enemy_action action = {0};
    fdps_attack_animation animation;
    SDL_ClearError();
    const fdps_battle_rules *rules = ui->rules;
    const bool configured = uses_configured_enemy(ui);
    bool chosen = false;
    if (!scene_round_ready(ui, true)) SDL_SetError("No player unit can enter the next round");
    else if (configured) chosen = fdps_session_prepare_enemy_action(session, ui->battle.enemy, &action);
    else if (rules && rules->choose_enemy_action) chosen = rules->choose_enemy_action(&session->active.snapshot, &action, rules->userdata);
    if (chosen) {
        fdps_attack_resolver resolve = configured ? (ui->battle.strike ? fdps_battle_config_attack : NULL) :
                                                   rules->resolve_attack;
        void *userdata = configured ? (void *)&ui->battle : rules->userdata;
        if (fdps_session_commit_enemy_action(session, &action, resolve, userdata, &animation)) {
            check_stage_after_action(ui);
            if (action.target != FDPS_ACTION_WAIT && !start_attack_animation(ui, &animation, SCENE_PHASE_ATTACK))
                phase_error(ui, SCENE_PHASE_ATTACK);
            return true;
        }
    }

    ui->enemy_phase = false;
    snapshot_status(ui, tr(ui, "无法继续敌方行动", "無法繼續敵方行動"), true);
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
static bool begin_field_fall(setup *ui, Uint64 started) {
    unsigned slots[FDPS_SAVE_ACTOR_CAPACITY];
    const size_t count = fdps_session_field_fallen(&ui->session, slots);
    if (!count) return true;
    field_fall *fall = SDL_calloc(1, sizeof(*fall));
    if (!fall) return SDL_OutOfMemory();
    fall->draw_ns = world_raster_start(started) + SDL_US_TO_NS(70);
    original_field *field = &ui->field;
    field->fall = fall;
    install_archive misc = {0};
    fdps_vfs index = {0};
    bool loaded = open_install_archive(&misc, &ui->disc, "MISC.VFS");
    if (loaded) {
        loaded = fdps_vfs_open_nested(&index, misc.file, fdps_vfs_find(&misc.entries, "BASEANI.VFS")) == 0;
        if (!loaded) SDL_SetError("Cannot load MISC.VFS/BASEANI.VFS");
    }
    if (loaded) {
        const install_archive base = {.file = misc.file, .entries = index};
        loaded = read_scene_saf(&base, "MISC.VFS/BASEANI.VFS", "EXPLO.SAF", &fall->clip, &fall->bytes);
    }
    fdps_vfs_close(&index);
    (void)close_install_archive(&misc);
    if (!loaded) {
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
    if (!finish_field_outcome_round(ui)) return false;
    original_field *field = &ui->field;
    fdps_session *session = &ui->session;
    if (session->field_event_defeat) {
        /* sub_14AB0 @0x14ab0 恢复地形栏、光标和行动位，sub_2BAE0 @0x2bae0 于 0x2be8c 提交战败底图。 */
        const int tile = FDPS_TILE_PREVIEW_SIDE;
        const fdps_saved_cell cursor = {(uint8_t)(field->frame.cursor_x / tile),
                                       (uint8_t)(field->frame.cursor_y / tile)};
        session->active.snapshot.header.cursor = cursor;
        fdps_session_clear_field_actions(session);
        field->frame.mode = FDPS_FIELD_FREE;
        fdps_field_follow_cursor(&session->active.layers[0], cursor, &field->frame.camera_x, &field->frame.camera_y);
        sync_field_camera(ui);
    }
    field->defeat->step = FIELD_LOSS_RESTORE;
    return true;
}

/* sub_3A3B0 @0x3a3b0 先完成同盟离场对白，再把控制权交给主循环的战败演出。 */
static bool check_field_outcome(setup *ui) {
    const fdps_field_outcome result = fdps_session_field_outcome(&ui->session);
    if (result == FDPS_FIELD_UNRESOLVED) return true;
    if (result == FDPS_FIELD_WON) {
        if (!finish_field_outcome_round(ui)) return false;
        const unsigned stage = ui->session.active.snapshot.header.stage;
        if (stage == 26 || stage == 29) {
            fdps_session_finish_final_enemies(&ui->session);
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
    install_archive misc = {0};
    const bool loaded = open_install_archive(&misc, &ui->disc, "MISC.VFS") &&
        read_scene_saf(&misc, "MISC.VFS", "GAMEOVER.SAF", &defeat->clip, &defeat->bytes);
    (void)close_install_archive(&misc);
    if (!loaded) return false;
    if (defeat->clip.info.entries[FDPS_SAF_FRAMES] != FIELD_GAMEOVER_FRAMES)
        return SDL_SetError("Unexpected GAMEOVER.SAF frame count");
    field->frame.mode = FDPS_FIELD_PHASE_CURSOR;
    if (result == FDPS_FIELD_ALLY_FALLEN) {
        if (!fdps_opening_scene_dialogue(field->scene, 0, 15)) return false;
        SDL_memcpy(defeat->background, field->view.framebuffer, sizeof(defeat->background));
        defeat->step = FIELD_LOSS_OPEN;
        field->next_motion = SDL_GetTicks() + FIELD_RETRACE_MS;
        return true;
    }
    field->next_motion = next_field_tick_ms(field, SDL_GetTicks());
    return restore_field_after_defeat(ui);
}

static bool play_field_saf_sample(setup *ui, const fdps_saf *saf, unsigned frame, const char *name) {
    if (!ui->cd.audio || !ui->session.active.snapshot.header.wave_effects) return true;
    const int played = fdps_saf_play_frame_sfx(ui->cd.audio, saf, frame, 1.0f, NULL);
    if (played < 0) return SDL_SetError("Cannot play %s sample at frame %u", name, frame);
    if (played != FDPS_SAF_SFX_NO_SAMPLE)
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field SFX %s frame=%u", name, frame);
    return true;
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
    if (ui->session.field_attack_actor) {
        const unsigned actor = ui->session.field_attack_actor - 1;
        fdps_session_finish_field_attack(&ui->session);
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field attack committed");
        check_stage_after_action(ui);
        original_field *field = &ui->field;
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
static bool start_field_loot(setup *ui, const fdps_field_loot *loot, Uint64 now) {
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
    if (!fdps_opening_scene_common_dialogue(field->scene, fragment, recipient->icon_id, &values)) return false;
    SDL_memcpy(reward->background, field->view.framebuffer, sizeof(reward->background));
    reward->phase = FIELD_REWARD_LOOT_OPEN;
    reward->tick = 0;
    reward->acknowledged = false;
    reward->loot_refused = false;
    reward->published = false;
    reward->draw_ns = 0;
    field->frame.mode = FDPS_FIELD_PHASE;
    field->next_motion = now;
    return true;
}

/* sub_1DD30 @0x1dd30 在经验浮字前隐藏光标、移动镜头到经验获得者。 */
static bool begin_field_reward(setup *ui, Uint64 now, Uint64 started) {
    original_field *field = &ui->field;
    field_reward *reward = &field->reward;
    fdps_active_snapshot *snapshot = &ui->session.active.snapshot;
    for (; reward->loot_next < reward->loot_count; ++reward->loot_next) {
        const fdps_field_loot *loot = &reward->loot[reward->loot_next];
        /* 首关的同盟倒地对白及战败由 sub_3A3B0 对应的关卡交接处理。 */
        if (!snapshot->header.stage && loot->source == 2 && loot->kind == 5 && loot->value == 15) continue;
        if (loot->kind == FDPS_FIELD_LOOT_VICTORY) {
            if (!fdps_session_commit_final_victory(&ui->session, loot)) return false;
            continue;
        }
        if (loot->kind != FDPS_FIELD_LOOT_ITEM && loot->kind != FDPS_FIELD_LOOT_FUNDS)
            return SDL_SetError("Unsupported field defeat event %u (unit %u, value %d)",
                                (unsigned)loot->kind, loot->source, (int)loot->value);
        const fdps_saved_unit *recipient = &snapshot->actors[reward->loot_actor];
        if (recipient->side != FDPS_PLAYER_SIDE || (recipient->flags & FDPS_SAVED_UNIT_ABSENT)) break;
        reward->loot_message = FIELD_LOOT_RECEIPT;
        reward->loot_full = false;
        return start_field_loot(ui, loot, now);
    }
    reward->loot_next = reward->loot_count = 0;
    if (!reward->amount) {
        if (reward->phase != FIELD_REWARD_QUEUED) {
            reward->phase = FIELD_REWARD_QUEUED;
            field->frame.mode = field->round ? FDPS_FIELD_PHASE_CURSOR : FDPS_FIELD_FREE;
        }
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
    reward->draw_ns = world_raster_start(started) + SDL_US_TO_NS(190);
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
    if (reward->phase == FIELD_REWARD_LOOT_DELAY) return start_field_loot(ui, loot, now);
    if (reward->phase == FIELD_REWARD_LOOT_SELECT)
        return field->menu_motion == FIELD_MENU_WAITING || advance_field_inventory(ui, now);
    reward->published = false;
    if (reward->phase == FIELD_REWARD_LOOT_WAIT) {
        const unsigned limit = item && reward->loot_message == FIELD_LOOT_RECEIPT ?
                               FIELD_ITEM_REWARD_TICKS : FIELD_FUNDS_REWARD_TICKS;
        reward->clock = (unsigned)field_tick(field, now);
        resume_frame_wait(&reward->wait, reward->clock);
        if (!reward->acknowledged && (reward->loot_message == FIELD_LOOT_REPLACE || ++reward->tick < limit)) return true;
        const fdps_field_view *frame = &field->frame;
        const fdps_opening_view view = {&ui->session.active, frame->camera_x, frame->camera_y,
                                        frame->cursor_x, frame->cursor_y};
        /* sub_20820 @0x20820 用同一张重新取时的战场底图收框。 */
        world_raster raster = {field, world_raster_start(reward->draw_ns)};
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
            return start_field_loot(ui, loot, now);
        }
        const fdps_saved_unit *actor = &ui->session.active.snapshot.actors[reward->loot_actor];
        field->frame.walking = actor;
        field->frame.walking_cell = actor->cell;
        field->frame.facing = actor->bytes_03_04[0];
        field->frame.substep = actor->bytes_03_04[1];
        reward->phase = FIELD_REWARD_LOOT_SELECT;
        return start_field_inventory(ui, 0);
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
    *reward = (field_reward){0};
    field->frame.mode = field->round ? FDPS_FIELD_PHASE_CURSOR : FDPS_FIELD_FREE;
    return finish_field_encounter(ui, now, started);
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

static bool commit_original_duel(setup *ui, fdps_attack_animation *result, bool short_battle) {
    fdps_session *session = &ui->session;
    const fdps_saved_unit *mover = route_mover(session);
    if (short_battle) {
        uint64_t elapsed;
        if (!fdps_session_commit_field_attack(session, NULL, result, &elapsed)) return false;
    } else if (!fdps_session_commit_field_encounter(session, result)) return false;
    ui->field.frame.walking = NULL;
    if (ui->field.round) {
        ui->field.frame.mode = FDPS_FIELD_PHASE;
        ++ui->field.round->actor;
    } else {
        ui->field.frame.mode = FDPS_FIELD_FREE;
        place_field_camera(ui, fdps_session_cursor(session));
        queue_cell_event(ui, mover);
    }
    return true;
}

static bool finish_duel_presentation(setup *ui, const fdps_attack_animation *result, Uint64 now, Uint64 started) {
    field_reward *reward = &ui->field.reward;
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

/* sub_12E50 @0x12e50 在 0x12ecc 检查存档开关，非零时在 0x12fd2 调用 sub_18D60。 */
static bool start_ai_physical_encounter(setup *ui, const fdps_saved_unit *attacker, const fdps_saved_unit *defender,
                                        Uint64 started) {
    if (ui->session.active.snapshot.header.battle_animations != 0)
        return prepare_original_duel(ui, attacker, defender, started);
    /* 简短演出仍按同一命中、反击、经验和掉落顺序提交。 */
    advance_game_clock(ui, started);
    fdps_attack_animation result;
    if (!commit_original_duel(ui, &result, true)) return false;
    return finish_duel_presentation(ui, &result, SDL_GetTicks(), 0);
}

static void field_round_error(setup *ui) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "FDPS field round: %s", SDL_GetError());
    snapshot_status(ui, tr(ui, "回合交接暂停", "回合交接暫停"), true);
    SDL_SetWindowTitle(ui->window, ui->snapshot_error);
    ui->field.round->failed = true;
    ui->field.round->cue = false;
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
    if (ui->field.round || ui->field.landing_actor || ui->field.frame.mode != FDPS_FIELD_FREE ||
        ui->event_trigger != BATTLE_EVENT_NONE ||
        !fdps_session_field_round_ready(&ui->session)) return false;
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
    const bool draws_cursor = view->mode == FDPS_FIELD_PHASE_CURSOR || view->mode == FDPS_FIELD_PHASE_ITEM_CURSOR ||
                              view->mode == FDPS_FIELD_PHASE_SPELL_CURSOR;
    const int max_x = SDL_max(0, tile * (int)layer->width - 312);
    const int max_y = SDL_max(0, tile * (int)layer->height - 192);
    while (round->focus_step < round->focus_steps) {
        const int step = ++round->focus_step, steps = round->focus_steps;
        const int x = round->focus_x + step * round->focus_dx / steps;
        const int y = round->focus_y + step * round->focus_dy / steps;
        const int relative_x = x - view->camera_x, relative_y = y - view->camera_y;
        const int camera_x = SDL_clamp(SDL_clamp(view->camera_x, x - 216, x - tile), 0, max_x);
        const int camera_y = SDL_clamp(SDL_clamp(view->camera_y, y - 144, y - tile), 0, max_y);
        if (step == steps) {
            round->focus_x = x;
            round->focus_y = y;
        }
        /* sub_2D7C0 @0x2d7c0 每步都更新光标坐标，隐藏且留在镜头留边内时才省略重绘。 */
        view->cursor_x = x;
        view->cursor_y = y;
        if (!draws_cursor && relative_x >= tile && relative_x <= 216 && relative_y >= tile && relative_y <= 144)
            continue;
        view->camera_x = camera_x;
        view->camera_y = camera_y;
        sync_field_camera(ui);
        return true;
    }
    return false;
}

/* sub_36BB0 @0x36bb0 与 sub_38CC0 @0x38cc0 提交增援和对白，sub_372D0 @0x372d0 还调用 ICON 脚本。 */
static bool start_field_event(setup *ui, fdps_opening_view view, fdps_field_event_action action) {
    fdps_opening *script = action.script ?
        fdps_opening_begin_field_script(&ui->disc, &ui->session.active, view, action.script) :
        fdps_opening_begin_field_dialogue(view, action.fragment);
    if (!start_script(ui, script, FIELD_EVENT)) return false;
    const original_field *field = &ui->field;
    original_opening *opening = ui->opening;
    opening->field_event = action;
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
    if (!start_field_event(ui, view, action)) field_round_error(ui);
    return true;
}

static bool finish_player_field_landing(setup *ui) {
    original_field *field = &ui->field;
    const int tile = FDPS_TILE_PREVIEW_SIDE;
    ui->session.active.snapshot.header.cursor = (fdps_saved_cell){
        (uint8_t)(field->frame.cursor_x / tile), (uint8_t)(field->frame.cursor_y / tile)};
    close_field_round(field);
    field->frame.mode = FDPS_FIELD_FREE;
    return check_field_outcome(ui);
}

static bool begin_player_field_landing(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    const unsigned actor = field->landing_actor - 1u;
    field->landing_actor = 0;
    field_round *round = SDL_calloc(1, sizeof(*round));
    if (!round) return SDL_OutOfMemory();
    field->round = round;
    round->step = FIELD_PLAYER_ARRIVAL;
    const fdps_saved_unit *mover = &ui->session.active.snapshot.actors[actor];
    const fdps_opening_view view = {&ui->session.active, field->frame.camera_x, field->frame.camera_y,
                                   mover->cell.x * FDPS_TILE_PREVIEW_SIDE, mover->cell.y * FDPS_TILE_PREVIEW_SIDE};
    field->frame.cursor_x = round->focus_x = view.cursor_x;
    field->frame.cursor_y = round->focus_y = view.cursor_y;
    field->next_motion = next_field_tick_ms(field, now);
    fdps_field_event_action action;
    if (!fdps_session_begin_field_landing(&ui->session, actor, &action)) {
        field_round_error(ui);
        return true;
    }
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
    if (leaving && actor->icon_id >= 36 && actor->icon_id <= 39) {
        /* sub_10010 @0x10010 以 sub_26E00 @0x26e00 演出村民撤离，播完才设置离场位。 */
        round->action = FIELD_AI_WITHDRAW;
        round->cue = true;
        round->cue_tick = 0;
        if (!play_field_saf_sample(ui, &round->clips[FIELD_POISON_SAF], 0, "MISC.VFS/POSION.SAF"))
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
                                              view->cursor_x, view->cursor_y};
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

static bool advance_field_round(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    field_round *round = field->round;
    fdps_session *session = &ui->session;
    fdps_active_snapshot *snapshot = &session->active.snapshot;
    if (round->action == FIELD_AI_PLANNING) {
        round->action = FIELD_AI_IDLE;
        if (!session->route) ++round->actor;
    }
    field->next_motion = next_field_tick_ms(field, now);
next_action:
    if (round->step != FIELD_MARCH_ACTIONS && round->event.landing && round->event_focus_tick &&
        advance_field_event_focus(ui)) return true;
    if (round->action == FIELD_AI_ARRIVAL) {
        round->action = FIELD_AI_IDLE;
        const fdps_opening_view view = {&session->active, field->frame.camera_x, field->frame.camera_y,
                                        round->focus_x, round->focus_y};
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
            if (!start_original_spell(ui, spell)) phase_error(ui, SCENE_PHASE_ATTACK);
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
            const int dx = (int)defender->cell.x - from.x, dy = (int)defender->cell.y - from.y;
            field->frame.facing = SDL_abs(dx) > SDL_abs(dy) ? (dx > 0 ? 3 : 1) : (dy < 0 ? 2 : 0);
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
                phase_error(ui, SCENE_PHASE_ATTACK);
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
            play_scene_music(ui, FDPS_PHASE_PLAYER, true);
            /* sub_23E20 @0x241d0 播放 CD 曲目并返回主循环，MAP00 与 MAP20 从回扫结束到地图起笔约 4.56 ms。 */
            if (cd_handoff && (snapshot->header.stage == 0 || snapshot->header.stage == 20))
                field->cursor_draw_ns = fade_end + SDL_US_TO_NS(4567u);
            return true;
        }
        round->banner_draw_ns = 0;
        round->cue = false;
        /* sub_1E3F0 @0x1e3f0 在两方的阶段提示后均调用 sub_2DB50 清除行动位。 */
        fdps_session_clear_field_actions(session);
        if (show_turn) {
            play_scene_music(ui, FDPS_PHASE_PLAYER, false);
            /* sub_1E3F0 @0x1e609 至 @0x1e821：首关最后一帧回扫后，原版播放 CD 曲目、检查状态，
             * 再进入 sub_2D7C0。无演出打断的交接实测约 5.24 ms。 */
            if (cd_handoff && snapshot->header.stage == 0) round->world_draw_ns = fade_end + SDL_US_TO_NS(5240u);
        } else if (cd_handoff && round->measured_banner) {
            /* @0x1ecbc 至 @0x1e5eb：首关敌方横幅结束后检查状态并播放 CD，再进入敌方行动。 */
            round->world_draw_ns = fade_end + SDL_US_TO_NS(4800u);
        }
        ++round->step;
    }
    if (round->cue) {
        const unsigned safticks = 2u * round->clips[FIELD_POISON_SAF].info.entries[FDPS_SAF_FRAMES];
        if (round->action == FIELD_AI_WITHDRAW) {
            if (++round->cue_tick < safticks) {
                if (!(round->cue_tick & 1u) &&
                    !play_field_saf_sample(ui, &round->clips[FIELD_POISON_SAF], round->cue_tick / 2,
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
        if (++round->cue_tick < safticks + FIELD_POISON_NUMBER_TICKS) {
            if (round->cue_tick == safticks + FIELD_POISON_NUMBER_TICKS - 1) field->next_motion += 500;
            return true;
        }
        round->cue = false;
        field->frame.mode = FDPS_FIELD_PHASE_CURSOR;
        ++round->actor;
    }

    if (round->step == FIELD_PLAYER_ARRIVAL) return finish_player_field_landing(ui);
    const uint8_t side = round->step <= FIELD_ALLY_ACTIONS ? 1 :
                         round->step <= FIELD_ENEMY_ACTIONS ? 0 : FDPS_PLAYER_SIDE;
    switch (round->step) {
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
                                                round->focus_x, round->focus_y};
                if (present_field_event(ui, view, event)) return true;
            }
        }
        for (; round->actor < snapshot->header.actor_count; ++round->actor) {
            if (!round->focusing_poison) {
                unsigned damage;
                if (!fdps_session_field_poison(session, round->actor, side, &damage)) continue;
                round->damage = damage;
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
                         (unsigned)side, round->actor, round->damage,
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
        if (field->defeat || ui->opening) return true;
        if (!fdps_session_finish_field_status(session, side)) break;
        if (side == 0) play_scene_music(ui, FDPS_PHASE_ENEMY, false);
        round->actor = 0;
        round->next_event = 0;
        ++round->step;
        goto next_action;
    case FIELD_ALLY_ACTIONS:
    case FIELD_ENEMY_PRIORITY:
    case FIELD_ENEMY_ACTIONS: {
        const bool priority = round->step == FIELD_ENEMY_PRIORITY;
        for (; round->actor < snapshot->header.actor_count; ++round->actor) {
            const fdps_saved_unit *actor = &snapshot->actors[round->actor];
            /* sub_12960 @0x12960 和 sub_12B20 @0x12b20 每槽调用 sub_2DF90。
             * 先取随机数，再重分配、复制及清空单位表；原版 23 个单位耗时约 115 µs。 */
            if ((priority || side == 1) && !session->route) {
                const Uint64 started = world_raster_start(round->world_draw_ns);
                wait_field_until(started);
                advance_game_clock(ui, started);
                (void)fdps_field_random(&session->field_random_state);
                const unsigned records = 2u * snapshot->header.actor_count + 1u;
                round->world_draw_ns = started + 2500u + (Uint64)records * 80u * 30u;
            }
            if (!fdps_session_field_actor_ready(session, round->actor, side)) continue;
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
    case FIELD_PLAYER_FOCUS: {
        const fdps_saved_unit *leader = &snapshot->actors[0];
        field->frame.mode = FDPS_FIELD_PHASE_CURSOR;
        /* sub_1E3F0 @0x1e82e 完成 sub_2D7C0 的最后一次镜头提交后才恢复地形栏。 */
        if (scroll_field_round(ui, leader->cell)) {
            round->world_publish = FIELD_WORLD_PUBLISH;
            return true;
        }
        snapshot->header.cursor = leader->cell;
        /* sub_1E3F0 @0x1e82e 恢复地形栏后沿用最后一次镜头等待的取时点。 */
        field->cursor_draw_ns = round->world_draw_ns;
        close_field_round(field);
        field->frame.mode = FDPS_FIELD_FREE;
        field->next_frame = now;
        field->next_actor = 0;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS field round ready turn=%u cursor=(%u,%u) camera=(%d,%d) actors_crc=%08" PRIx32,
                     (unsigned)snapshot->header.turn, (unsigned)leader->cell.x, (unsigned)leader->cell.y,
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
    view->mode = mode;
    view->selected = view->disabled = 0;
    if (mode == FDPS_FIELD_UNIT_MENU) {
        const fdps_saved_unit *actor = view->walking;
        bool items = false, spells = false;
        for (unsigned i = 0; i < FDPS_SAVED_ITEM_SLOTS; ++i) items |= !(actor->items[i].flags & FDPS_SAVED_ITEM_EMPTY);
        for (size_t i = 0; i < sizeof(actor->learned_spells); ++i) spells |= actor->learned_spells[i] != 0;
        if (!fdps_session_has_attack_target(&ui->session)) view->disabled |= 1u << FIELD_UP;
        /* sub_15470 @0x15470 只允许编号 3、7 在移动后施法。 */
        const bool moved = fdps_session_route_cells(&ui->session, NULL) > 1;
        if (!spells || actor->bytes_27_36[0] || (moved && actor->character_id != 3 && actor->character_id != 7))
            view->disabled |= 1u << FIELD_LEFT;
        if (!items) view->disabled |= 1u << FIELD_RIGHT;
        while (view->disabled & (1u << view->selected)) ++view->selected;
    } else if (mode == FDPS_FIELD_ITEM_MENU && !fdps_session_field_can_give(&ui->session)) {
        view->disabled |= 1u << FIELD_LEFT;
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

/* sub_259C0 @0x259c0 打开道具清单，选中槽号随目标取消返回。 */
static bool start_field_inventory(setup *ui, unsigned slot) {
    original_field *field = &ui->field;
    const fdps_saved_unit *actor = field->frame.walking;
    unsigned count = 0;
    while (count < FDPS_SAVED_ITEM_SLOTS && !(actor->items[count].flags & FDPS_SAVED_ITEM_EMPTY)) ++count;
    if (slot >= count || !fdps_resume_read_items(&ui->disc, actor, field->inventory) ||
        !fdps_opening_scene_inventory(field->scene, actor, field->inventory, 0) ||
        !prepare_field_inventory_background(ui)) return false;
    field->frame.mode = FDPS_FIELD_ITEM_LIST;
    field->item_slot = slot;
    field->item_count = count;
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

static bool start_field_spell_list(setup *ui, bool reset) {
    original_field *field = &ui->field;
    if (reset) {
        const fdps_saved_unit *actor = field->frame.walking;
        field->spell_slot = field->spell_first = field->spell_count = 0;
        if (!fdps_resume_read_spell_parameters(&ui->disc, field->spells)) return false;
        for (unsigned id = 0; id < FDPS_SAVE_SPELL_COUNT; ++id)
            if (actor->learned_spells[id / 8] & (1u << (id % 8))) field->spell_ids[field->spell_count++] = (uint8_t)id;
    }
    if (!field->spell_count || !draw_field_spells(field) || !prepare_field_inventory_background(ui)) return false;
    field->frame.mode = FDPS_FIELD_SPELL_LIST;
    field->menu_motion = FIELD_MENU_OPENING;
    field->menu_step = 0;
    field->next_motion = SDL_GetTicks() + 2 * FIELD_RETRACE_MS;
    return true;
}

/* sub_14AB0 @0x14ab0 先提交菜单关闭后的地图，sub_205B0 @0x205b0 再在这张底图上开框。 */
static bool start_field_march(setup *ui) {
    original_field *field = &ui->field;
    field_march *march = SDL_calloc(1, sizeof(*march));
    if (!march) return SDL_OutOfMemory();
    if (!fdps_opening_scene_common_dialogue(field->scene, 490, 0, NULL)) {
        SDL_free(march);
        return false;
    }
    SDL_memcpy(march->background, field->view.framebuffer, sizeof(march->background));
    /* @0x14baf 到 @0x2066c 读取空框并准备两张混色页。 */
    march->next_draw_ns = field->menu_copy_ns + SDL_US_TO_NS(4500);
    field->frame.mode = FDPS_FIELD_PHASE;
    field->march = march;
    return true;
}

static bool advance_field_march(setup *ui, Uint64 now, bool *redraw) {
    original_field *field = &ui->field;
    field_march *march = field->march;
    *redraw = true;
    field->next_motion = now;
    march->published = false;
    switch (march->step) {
    case FIELD_MARCH_OPEN: {
        if (march->frame < FIELD_MESSAGE_SLIDE_FRAMES) {
            ++march->frame;
            break;
        }
        /* sub_14AB0 @0x14bd5 在完整空框复制后写入问题，@0x14bdd 才进入 sub_17990。 */
        const Uint64 started = world_raster_start(march->next_draw_ns);
        if (!fdps_opening_scene_open_confirmation(field->scene, march->background, field->view.framebuffer))
            return false;
        const Uint64 written = started + SDL_US_TO_NS(6600);
        wait_field_until(written);
        march->step = FIELD_MARCH_QUESTION;
        march->next_draw_ns = written + SDL_US_TO_NS(520);
        field->next_motion = SDL_NS_TO_MS(march->next_draw_ns);
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS march question written_us=%" PRIu64,
                     SDL_NS_TO_US(written));
        break;
    }
    case FIELD_MARCH_QUESTION:
        /* sub_17990 @0x179b8 清空写入问题期间的按键，再绘制可操作的确认框。 */
        march->input.write = march->input.read;
        march->step = FIELD_MARCH_WAIT;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field end turn asks game_tick=%" PRIu64,
                     raster_tick(field, march->next_draw_ns));
        break;
    case FIELD_MARCH_WAIT: {
        /* sub_17990 @0x17c11 在提交确认框并完成时钟等待后只读取一个按键。 */
        const SDL_Scancode key = take_field_key(&march->input);
        if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT) {
            march->refused = key == SDL_SCANCODE_RIGHT;
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS march choice refused=%u palette=%u",
                         (unsigned)march->refused, ui->terrain_palette.phase);
        } else if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_ESCAPE) {
            march->refused |= key == SDL_SCANCODE_ESCAPE;
            if (!fdps_opening_scene_common_dialogue(field->scene, march->refused ? 492u : 491u, 0, NULL))
                return false;
            /* sub_14AB0 @0x14c1a 写完答复才停留，sub_1FD80 @0x1fd80 每字约 410 µs。 */
            const Uint64 started = world_raster_start(march->next_draw_ns);
            const unsigned glyphs = fdps_opening_scene_draw_reply(field->scene, field->view.framebuffer);
            const Uint64 written = started + SDL_US_TO_NS(glyph_time(ui) * glyphs);
            wait_field_until(written);
            march->step = FIELD_MARCH_REPLY;
            march->next_draw_ns = written + SDL_US_TO_NS(FIELD_MARCH_REPLY_US);
            field->next_motion = SDL_NS_TO_MS(march->next_draw_ns);
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS march reply written_us=%" PRIu64,
                         SDL_NS_TO_US(written));
            SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                         "FDPS field end turn answered refused=%u tick=%" PRIu64 " game_tick=%" PRIu64 " palette=%u",
                         (unsigned)march->refused, now, field_tick(field, now), ui->terrain_palette.phase);
        }
        break;
    }
    case FIELD_MARCH_REPLY: {
        /* sub_20820 @0x20820 只重绘一次收框底图，按图层和单位顺序读取时钟。 */
        world_raster raster = {field, world_raster_start(march->next_draw_ns)};
        fdps_opening_frame_time time = {.clock = (unsigned)raster_tick(field, raster.started)};
        unsigned ready_us;
        if (!fdps_opening_scene_draw_field_timed(field->scene, &ui->session, &field->frame, &time,
                                                 sample_scheduled_raster, &raster, &ready_us,
                                                 march->background)) return false;
        /* 事件 47 的 sub_20820 @0x20854 至 @0x2092f 同样先清页、复制视口并准备混色位图。 */
        const Uint64 map_ready = raster.started + SDL_US_TO_NS(ready_us);
        march->next_draw_ns = map_ready + SDL_US_TO_NS(FIELD_DIALOGUE_CLOSE_PREPARE_US);
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION,
                     "FDPS march close base clock=%u actors=%u tiles=%d start_us=%" PRIu64
                     " map_end_us=%" PRIu64 " ready_us=%" PRIu64,
                     time.clock, time.actor_steps & 15u, (int)time.alternate_tiles, SDL_NS_TO_US(raster.started),
                     SDL_NS_TO_US(map_ready), SDL_NS_TO_US(march->next_draw_ns));
        march->step = FIELD_MARCH_CLOSE;
        march->frame = 0;
        break;
    }
    case FIELD_MARCH_CLOSE:
        if (march->frame < FIELD_MESSAGE_SLIDE_FRAMES) ++march->frame;
        else {
            const bool refused = march->refused;
            const Uint64 copied = march->next_draw_ns;
            SDL_free(march);
            field->march = NULL;
            if (refused) {
                start_field_menu(ui, FDPS_FIELD_SYSTEM_MENU);
                field->frame.selected = FIELD_LEFT;
            } else {
                /* @0x20a37 到 @0x14ce3 释放收框缓冲并选取行军单位，再开始移镜头。 */
                if (!begin_field_round(ui, now, copied + SDL_US_TO_NS(35))) return false;
                field->round->step = FIELD_MARCH_ACTIONS;
                field->round->march_goal = fdps_session_cursor(&ui->session);
                *redraw = field->round->failed || advance_field_round(ui, now);
            }
        }
        break;
    }
    return true;
}

static bool finish_player_field_wait(setup *ui) {
    original_field *field = &ui->field;
    fdps_session *session = &ui->session;
    const fdps_saved_unit *actor = fdps_session_route_actor(session);
    const fdps_saved_unit *mover = route_mover(session);
    bool rested;
    if (!fdps_session_commit_field_wait(session, &rested)) return false;
    field->frame.mode = FDPS_FIELD_FREE;
    field->frame.walking = NULL;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field wait committed at (%u,%u) turn=%u facing=%u flags=0x%02x hp=%u camera=(%d,%d) tick=%" PRIu64,
                 (unsigned)actor->cell.x, (unsigned)actor->cell.y, (unsigned)session->active.snapshot.header.turn,
                 (unsigned)actor->bytes_03_04[0], (unsigned)actor->flags, (unsigned)fdps_save_unit_hp(actor),
                 field->frame.camera_x, field->frame.camera_y, SDL_GetTicks());
    queue_cell_event(ui, mover);
    check_stage_after_action(ui);
    return true;
}

/* sub_2B4F0 @0x2b5c8 在选敌聚焦的最后一次等待返回后清空按键槽。 */
static void finish_target_focus(setup *ui) {
    original_field *field = &ui->field;
    field->target_focus = (fdps_opening_motion){0};
    field->cursor_key = SDL_SCANCODE_UNKNOWN;
    const Uint64 tick_ns = SDL_GetTicksNS();
    const Uint64 counter = SDL_GetPerformanceCounter();
    advance_game_clock(ui, tick_ns);
    if (field->frame.mode == FDPS_FIELD_SPELL_TARGET) {
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field spell target ready at (%d,%d)",
                     field->frame.cursor_x / FDPS_TILE_PREVIEW_SIDE, field->frame.cursor_y / FDPS_TILE_PREVIEW_SIDE);
        return;
    }
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field target ready at (%u,%u) RNG=0x%08" PRIx32 " tick=%" PRIu64
                 " time_ns=%" PRIu64 " counter=%" PRIu64 "/%" PRIu64 " clock_ns=%" PRIu64,
                 (unsigned)(field->frame.cursor_x / FDPS_TILE_PREVIEW_SIDE),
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
    if (mode == FDPS_FIELD_ITEM_MENU) {
        if (!field->menu_confirmed) start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
        else if (command != FIELD_UP || !start_field_inventory(ui, 0)) {
            if (command != FIELD_UP) SDL_SetError("Original field item command %u is unresolved", command);
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
        }
        return;
    }
    if (mode == FDPS_FIELD_SYSTEM_MENU) {
        if (!field->menu_confirmed) return;
        switch (command) {
        case FIELD_UP:
            ui->page = DESKTOP_SCENE_SAVE;
            ui->selected = SNAPSHOT_LOAD;
            snapshot_status(ui, NULL, false);
            update_title(ui);
            return;
        case FIELD_LEFT:
            if (start_field_march(ui)) return;
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "FDPS field end turn: %s", SDL_GetError());
            break;
        default: break;
        }
        start_field_menu(ui, FDPS_FIELD_SYSTEM_MENU);
        return;
    }
    const fdps_saved_unit *actor = view->walking;
    if (!field->menu_confirmed) {
        const fdps_saved_cell cursor = fdps_session_cursor(session);
        (void)fdps_session_move_cursor(session, (int)actor->cell.x - cursor.x, (int)actor->cell.y - cursor.y);
        if (cursor.x != actor->cell.x || cursor.y != actor->cell.y) place_field_camera(ui, actor->cell);
        view->walking = NULL;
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
        const fdps_opening_view origin = {&session->active, view->camera_x, view->camera_y, view->cursor_x, view->cursor_y};
        /* sub_2B4F0 @0x2b578 对 121 号小像保留落点光标，其他目标由 @0x2b5b5 逐格聚焦。 */
        field->target_focus = fdps_opening_focus_path(origin, defender && defender->icon_id == 121 ? view->walking_cell : target);
        /* sub_15D00 @0x15eba 收框返回后准备攻击目标。首关耗时 1.47 ms，末关最后一击耗时 0.88 ms。 */
        const fdps_saved_active_header *header = &session->active.snapshot.header;
        const unsigned search_us = header->stage == 29 && header->actor_count == 19 ? 879u : 1470u;
        field->cursor_draw_ns = field->menu_copy_ns + SDL_US_TO_NS(search_us);
        if (!field->target_focus.steps) finish_target_focus(ui);
        return;
    } else if (command == FIELD_LEFT) {
        if (!ui->battle.spell.mp_cost && !ui->battle.spell_count) {
            if (start_field_spell_list(ui, true)) return;
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
        } else if (confirm_scene_spell(ui)) {
            view->walking = NULL;
            return;
        }
    } else if (command == FIELD_RIGHT) {
        if (!ui->battle.heal_item.kind) {
            start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
            return;
        }
        if (confirm_scene_item(ui, ui->battle.heal_item)) {
            view->walking = NULL;
            return;
        }
    }
    start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
}

/* sub_2D2D0 @0x2d2d0 沿回溯路线逐格移动，四向步进函数每次移动 4 像素。 */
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
            start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
            return true;
        }
    }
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
    /* sub_2D360 @0x2d360 的自动行走在每个子步提交画面后检查 sub_2BEB0 的等待条件。 */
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
    field_cure *cure = SDL_calloc(1, sizeof(*cure));
    if (!cure) return false;
    cure->source = action.kind == FDPS_FIELD_CURE_HP ? "MISC.VFS/POSION.SAF" : "MISC.VFS/CURE.SAF";
    const char *asset = cure->source + sizeof("MISC.VFS/") - 1;
    install_archive misc = {0};
    const bool loaded = open_install_archive(&misc, &ui->disc, "MISC.VFS") &&
                        read_scene_saf(&misc, "MISC.VFS", asset, &cure->clip, &cure->bytes);
    close_install_archive(&misc);
    if (!loaded || !play_field_saf_sample(ui, &cure->clip, 0, cure->source)) {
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
    SDL_snprintf(asset, sizeof(asset), "EMG%02u.SAF", spell->id);
    install_archive misc = {0};
    const bool loaded = open_install_archive(&misc, &ui->disc, "MISC.VFS") &&
                        read_scene_saf(&misc, "MISC.VFS", asset, &effect->clip, &effect->bytes);
    (void)close_install_archive(&misc);
    if (!loaded) {
        SDL_free(effect->bytes);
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
    const fdps_saved_unit *mover = field->round ? NULL : route_mover(session);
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
        ++field->round->actor;
    } else {
        field->frame.mode = FDPS_FIELD_FREE;
        place_field_camera(ui, fdps_session_cursor(session));
        queue_cell_event(ui, mover);
    }
    field_reward *reward = &field->reward;
    reward->actor = reward->loot_actor = (uint8_t)caster;
    reward->amount = (uint8_t)experience;
    reward->loot_count = fdps_session_field_loot(session, reward->loot);
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field spell committed");
    return begin_field_fall(ui, 0) && (field->fall || begin_field_reward(ui, now, 0));
}

/* sub_288F0 @0x288f0 按闪屏、扣 MP、逐帧效果、状态及结果队列的顺序推进。 */
static bool advance_map_spell(setup *ui, Uint64 now) {
    field_map_spell *effect = ui->field.map_spell;
    resume_frame_wait(&effect->wait, field_tick(&ui->field, now));
    effect->published = false;
    ++effect->tick;
    if (effect->step == MAP_SPELL_FLASH) {
        if (effect->tick < 8) return true;
        uint16_t mp;
        if (!fdps_session_charge_field_spell(&ui->session, &mp)) return false;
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
    if (effect->step <= MAP_SPELL_STATUS) {
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS map spell resolve id=%u RNG=0x%08" PRIx32,
                     effect->choice.id, ui->session.field_random_state);
        if (!fdps_session_resolve_map_spell(&ui->session, effect->result)) return false;
        for (unsigned i = 0; i < effect->choice.count; ++i) {
            if (effect->result[i].kind == FDPS_MAP_SPELL_NONE) continue;
            effect->step = MAP_SPELL_POPUP;
            effect->tick = 0;
            return true;
        }
    } else if (effect->step == MAP_SPELL_POPUP) {
        if (effect->tick < FIELD_CURE_RESULT) return true;
        effect->step = MAP_SPELL_HOLD;
        ui->field.next_motion = now + 500;
        return true;
    }
    return finish_map_spell(ui, now);
}

static bool advance_field_cure(setup *ui, Uint64 now) {
    original_field *field = &ui->field;
    fdps_session *session = &ui->session;
    field_cure *cure = field->cure;
    const unsigned effect_ticks = 2u * cure->clip.info.entries[FDPS_SAF_FRAMES];
    const unsigned flash_end = effect_ticks + FIELD_CURE_FLASH;
    const bool heal = cure->action.kind == FDPS_FIELD_CURE_HP;
    const bool result = heal || cure->action.had_status;
    const unsigned total = flash_end + (result ? FIELD_CURE_RESULT : 0);
    if (!cure->holding && cure->tick + 1 < total) {
        ++cure->tick;
        if (heal && cure->tick == flash_end) {
            const uint32_t random = session->field_random_state;
            if (!fdps_session_apply_field_hp_recovery(session, &cure->amount)) return false;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field HP recovery amount=%u RNG=0x%08" PRIx32,
                         cure->amount, random);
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
    if (!fdps_session_commit_field_cure(session)) return false;
    const fdps_saved_unit *target = &session->active.snapshot.actors[cure->action.target];
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field item committed id=%u slot=%u target=%u hp=%u poison=%u lock=%u",
                 (unsigned)cure->action.id, cure->action.slot, cure->action.target,
                 (unsigned)fdps_save_unit_hp(target), (unsigned)target->poison_turns, (unsigned)target->action_lock);
    close_field_cure(field);
    field->frame.walking = NULL;
    if (field->round) {
        ++field->round->actor;
        field->frame.mode = FDPS_FIELD_PHASE;
    } else {
        field->frame.mode = FDPS_FIELD_FREE;
        place_field_camera(ui, fdps_session_cursor(session));
        queue_cell_event(ui, mover);
    }
    check_stage_after_action(ui);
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
                !fdps_opening_scene_inventory(field->scene, view->walking, field->inventory, field->item_slot)) return false;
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
            view->spell_area = field->spells[field->spell_ids[field->spell_slot]].area;
            const fdps_saved_cell target = fdps_session_cursor(&ui->session);
            const fdps_saved_unit *unit = fdps_session_actor_at(&ui->session, target.x, target.y);
            const int tile = FDPS_TILE_PREVIEW_SIDE;
            view->cursor_x = view->walking_cell.x * tile;
            view->cursor_y = view->walking_cell.y * tile;
            const fdps_opening_view origin = {&ui->session.active, view->camera_x, view->camera_y,
                                              view->cursor_x, view->cursor_y};
            field->target_focus = fdps_opening_focus_path(origin, unit && unit->icon_id == 121 ?
                                                         view->walking_cell : target);
            fdps_opening_scene_begin_range(field->scene);
            if (!field->target_focus.steps) finish_target_focus(ui);
        }
        return true;
    }
    if (field->reward.phase == FIELD_REWARD_LOOT_SELECT) {
        field_reward *reward = &field->reward;
        const fdps_field_loot *loot = &reward->loot[reward->loot_next];
        view->walking = NULL;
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
    if (!field->menu_confirmed) {
        start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
        return true;
    }
    const fdps_saved_cell target = fdps_session_cursor(&ui->session);
    view->mode = FDPS_FIELD_ITEM_TARGET;
    view->cursor_x = target.x * FDPS_TILE_PREVIEW_SIDE;
    view->cursor_y = target.y * FDPS_TILE_PREVIEW_SIDE;
    place_field_camera(ui, target);
    fdps_opening_scene_begin_range(field->scene);
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field item target ready at (%u,%u)",
                 (unsigned)target.x, (unsigned)target.y);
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
    if (field->target_confirm == FIELD_TARGET_CONFIRM_WAIT) {
        if (now < field->next_frame) return false;
        field->target_confirm = FIELD_TARGET_SELECT;
        /* sub_15D00 @0x15f4b 仅在 sub_2B4F0 的确认帧和等待返回后进入攻防。 */
        if (view->mode == FDPS_FIELD_SPELL_TARGET) {
            const fdps_field_spell_choice *spell = fdps_session_field_spell(&ui->session);
            if (!spell || !start_original_spell(ui, spell)) {
                phase_error(ui, SCENE_PHASE_ATTACK);
                fdps_session_cancel_targets(&ui->session);
                place_field_camera(ui, view->walking_cell);
                if (!start_field_spell_list(ui, false)) start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
            }
            return true;
        }
        const bool handled = confirm_scene_target(ui);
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
    }
    if (field->march) {
        if (!field->march->published) return true;
        if (now < field->next_motion) return false;
        bool redraw;
        if (advance_field_march(ui, now, &redraw)) return redraw;
        ui->done = true;
        ui->result = DESKTOP_ERROR;
        return false;
    }
    if (field->reward.phase == FIELD_REWARD_VICTORY) return true;
    if (field->defeat || field->fall || field->cure || field->map_spell || field->reward.phase != FIELD_REWARD_QUEUED) {
        if ((field->fall && !field->fall->published) || (field->defeat && !field->defeat->published) ||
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
    if (original_field_panel(view->mode)) {
        if (!advance_field_inventory(ui, now)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            start_field_menu(ui, view->mode == FDPS_FIELD_SPELL_LIST ? FDPS_FIELD_UNIT_MENU : FDPS_FIELD_ITEM_MENU);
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
                         view->mode == FDPS_FIELD_UNIT_MENU ? "unit" : view->mode == FDPS_FIELD_ITEM_MENU ? "item" : "system",
                         view->selected, view->disabled);
            poll_field_menu_key(ui);
        } else view->radius = menu_open_radii[field->menu_step];
        field->next_motion = now + FIELD_MENU_STEP_MS;
    } else if (field->menu_motion == FIELD_MENU_RESTORED) {
        finish_field_menu(ui);
        return true;
    } else if (command_menu && field->menu_step < 6u) {
        if (!field->menu_step && view->mode == FDPS_FIELD_UNIT_MENU) play_field_sfx(ui, "OPWIN.WAV", "command");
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
    if (cancel) {
        fdps_session_cancel_targets(session);
        place_field_camera(ui, view->walking_cell);
        if (spell) {
            if (!start_field_spell_list(ui, false)) start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
        } else if (!item) start_field_menu(ui, FDPS_FIELD_UNIT_MENU);
        else if (!start_field_inventory(ui, ui->field.item_slot)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            start_field_menu(ui, FDPS_FIELD_ITEM_MENU);
        }
        return true;
    }
    if (confirm) {
        const fdps_saved_cell center = {(uint8_t)(view->cursor_x / tile), (uint8_t)(view->cursor_y / tile)};
        if (spell ? !fdps_session_select_field_spell(session, center) :
                    !fdps_session_select_target(session, center.x, center.y))
            return false;
        if (item) {
            if (start_field_cure(ui)) return true;
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            return false;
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
        (void)fdps_session_focus_target(session, false);
        const fdps_saved_cell target = fdps_session_cursor(session);
        view->cursor_x = target.x * tile;
        view->cursor_y = target.y * tile;
        place_field_camera(ui, target);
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
static bool field_inventory_key(setup *ui, SDL_Scancode key, bool confirm, bool cancel) {
    original_field *field = &ui->field;
    if (field->menu_motion != FIELD_MENU_WAITING) return false;
    if (confirm || cancel) {
        const bool replacement = field->reward.phase == FIELD_REWARD_LOOT_SELECT;
        if (confirm && !replacement && !field->inventory[field->item_slot].effect) return false;
        if (confirm && !replacement && !fdps_session_begin_field_cure(&ui->session, field->item_slot)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            return false;
        }
        if (!prepare_field_inventory_background(ui)) {
            fdps_session_cancel_targets(&ui->session);
            return false;
        }
        field->menu_confirmed = confirm;
        field->menu_motion = FIELD_MENU_CLOSING;
        field->menu_step = FIELD_INVENTORY_CLOSE;
        field->next_motion = SDL_GetTicks() + 2 * FIELD_RETRACE_MS;
        play_field_sfx(ui, "OPWIN1.WAV", "inventory");
        return true;
    }
    if (key != SDL_SCANCODE_UP && key != SDL_SCANCODE_DOWN) return false;
    const unsigned delta = key == SDL_SCANCODE_DOWN ? 1 : field->item_count - 1;
    const unsigned slot = (field->item_slot + delta) % field->item_count;
    if (!fdps_opening_scene_inventory(field->scene, field->frame.walking, field->inventory, slot)) return false;
    field->item_slot = slot;
    play_field_sfx(ui, preview_wav, "inventory cursor");
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS field inventory selected slot=%u id=%u", slot,
                 (unsigned)field->frame.walking->items[slot].id);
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
        if (!prepare_field_inventory_background(ui)) {
            fdps_session_cancel_targets(&ui->session);
            return false;
        }
        field->menu_confirmed = confirm;
        field->menu_motion = FIELD_MENU_CLOSING;
        field->menu_step = FIELD_INVENTORY_CLOSE;
        field->next_motion = SDL_GetTicks() + 2 * FIELD_RETRACE_MS;
        return true;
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
    if (field->march) {
        field_march *march = field->march;
        if (key == SDL_SCANCODE_UNKNOWN ||
            (march->step != FIELD_MARCH_QUESTION && march->step != FIELD_MARCH_WAIT)) return false;
        push_field_key(&march->input, confirm ? SDL_SCANCODE_RETURN : cancel ? SDL_SCANCODE_ESCAPE : key);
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
        close_snapshot(ui);
        return true;
    }
    if (field->walk_queued || view->mode == FDPS_FIELD_WALK) return false;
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
                             view->mode == FDPS_FIELD_UNIT_MENU ? "unit" : "system",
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
        if (!confirm) return move_snapshot_with_key(ui, key);
        if (!fdps_session_can_commit_wait(session)) return false;
        const fdps_saved_cell *path;
        size_t length = fdps_session_route_cells(session, &path);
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
    if (confirm) {
        const fdps_saved_unit *actor = fdps_session_actor_at(session, cursor.x, cursor.y);
        if (!actor) start_field_menu(ui, FDPS_FIELD_SYSTEM_MENU);
        else {
            if (actor->side != FDPS_PLAYER_SIDE || (actor->flags & FDPS_SAVED_UNIT_ACTED) || actor->action_lock ||
                !fdps_session_begin_field_route(session)) return false;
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
            return true;
        }
        return false;
    }
    return move_snapshot_with_key(ui, key);
}

static bool scene_event(setup *ui, const SDL_Event *event) {
    const bool animating = ui->movement.cells || ui->phase;
    const bool waiting_event = ui->event_trigger != BATTLE_EVENT_NONE && ui->stage_state != SCENE_STAGE_RETRY &&
                               !ui->session.field_attack_actor;
    if (!animating && ui->dialogue.texture) return dialogue_event(ui, event);
    if (!animating && (waiting_event || ui->enemy_phase || ui->stage_state == SCENE_STAGE_CHECK ||
                       ui->stage_state == SCENE_STAGE_OUTRO))
        return false;
    if (ui->spell_menu) return !animating && scene_spell_menu_event(ui, event);
    SDL_Scancode key = SDL_SCANCODE_UNKNOWN;
    if (fd_input_key_pressed(event)) key = event->key.scancode;
    else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT) {
        const float x = event->button.x, y = event->button.y;
        const bool item_button = x >= SCENE_ITEM_X && x < SCENE_ITEM_X + BUTTON_WIDTH;
        if (y >= SCENE_ITEM_ROW_Y && y < SCENE_ITEM_ROW_Y + 28) {
            if (item_button) key = SDL_SCANCODE_F11;
            if (x >= SCENE_EQUIP_X && x < SCENE_EQUIP_X + BUTTON_WIDTH) key = SDL_SCANCODE_F3;
            if (x >= SCENE_DISCARD_X && x < SCENE_DISCARD_X + BUTTON_WIDTH) key = SDL_SCANCODE_F4;
        } else {
            if (y < FOOT || y >= FOOT + 28) return !animating && !ui->stage_victory && choose_scene_cell(ui, x, y);
            if (x >= 28 && x < 28 + BUTTON_WIDTH) key = SDL_SCANCODE_RETURN;
            if (x >= 162 && x < 162 + BUTTON_WIDTH) key = SDL_SCANCODE_ESCAPE;
            if (x >= SCENE_ROUTE_X && x < SCENE_ROUTE_X + BUTTON_WIDTH)
                key = ui->session.route ? SDL_SCANCODE_F6 : SDL_SCANCODE_SPACE;
            if (x >= SCENE_TARGET_X && x < SCENE_TARGET_X + BUTTON_WIDTH)
                key = ui->session.route ? SDL_SCANCODE_F7 : SDL_SCANCODE_F8;
            if (x >= SCENE_SPELL_X && x < SCENE_SPELL_X + BUTTON_WIDTH) key = SDL_SCANCODE_F9;
            if (item_button) key = SDL_SCANCODE_F10;
        }
    }
    if (animating) {
        if (key != SDL_SCANCODE_ESCAPE || (ui->phase && ui->phase->duel)) return false;
        if (ui->phase) {
            const scene_phase_kind kind = ui->phase->kind;
            if (!stop_scene_phase(ui)) phase_error(ui, kind);
            else if (kind == SCENE_PHASE_EVENT) advance_battle_event(ui, EVENT_SKIP);
        } else finish_scene_move(ui);
        return true;
    }
    if (original_field_active(ui)) {
        if (original_command_menu(ui->field.frame.mode) &&
            (ui->field.menu_motion == FIELD_MENU_OPENING || ui->field.menu_motion == FIELD_MENU_WAITING)) {
            if (key != SDL_SCANCODE_UNKNOWN) push_field_key(&ui->field.menu_input, key);
            return false;
        }
        if (!original_field_cursor_loop(&ui->field)) return original_field_key(ui, key);
        /* sub_2B4F0 @0x2b4f0 和 sub_2BAE0 @0x2bae0 在上一帧返回后才读取最新按键。 */
        if (!ui->field.target_focus.view.scene && ui->field.target_confirm == FIELD_TARGET_SELECT &&
            key != SDL_SCANCODE_UNKNOWN) ui->field.cursor_key = key;
        return false;
    }
    if (ui->stage_state == SCENE_STAGE_RETRY) {
        if (key == SDL_SCANCODE_F8) {
            ui->stage_state = SCENE_STAGE_CHECK;
            if (ui->stage_victory) snapshot_status(ui, NULL, false);
            return true;
        }
        if (ui->stage_victory) {
            if (key != SDL_SCANCODE_ESCAPE) return false;
            close_snapshot(ui);
            return true;
        }
        if (key == SDL_SCANCODE_SPACE || key == SDL_SCANCODE_F3 || key == SDL_SCANCODE_F4 ||
            key == SDL_SCANCODE_F6 || key == SDL_SCANCODE_F7 ||
            key == SDL_SCANCODE_F9 || key == SDL_SCANCODE_F10 || key == SDL_SCANCODE_F11) return false;
    }
    const fdps_item_kind item_kind = fdps_session_item_preview(&ui->session, NULL, NULL);
    if (item_kind && key == SDL_SCANCODE_ESCAPE) {
        fdps_session_cancel_item(&ui->session);
        snapshot_status(ui, NULL, false);
        return true;
    }
    if (fdps_session_target_count(&ui->session) || fdps_session_has_spell_targets(&ui->session)) {
        switch (key) {
        case SDL_SCANCODE_ESCAPE:
            ui->spell_menu = ui->battle.spell_count && fdps_session_has_spell_targets(&ui->session);
            fdps_session_cancel_targets(&ui->session);
            snapshot_status(ui, NULL, false);
            return true;
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_UP:
        case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_DOWN: case SDL_SCANCODE_TAB:
            if (!fdps_session_focus_target(&ui->session, key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_UP))
                return false;
            snapshot_status(ui, NULL, false);
            return true;
        case SDL_SCANCODE_SPACE: return false;
        default: break;
        }
    }
    static const SDL_Scancode item_keys[] = {
        [FDPS_ITEM_HEAL] = SDL_SCANCODE_F10, [FDPS_ITEM_GIVE] = SDL_SCANCODE_F11,
        [FDPS_ITEM_EQUIP] = SDL_SCANCODE_F3, [FDPS_ITEM_DISCARD] = SDL_SCANCODE_F4,
    };
    if (item_kind && key != item_keys[item_kind]) return false;
    switch (key) {
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
        ui->page = DESKTOP_SCENE_SAVE;
        break;
    case SDL_SCANCODE_ESCAPE:
        if (ui->session.route) return toggle_scene_route(ui);
        ui->page = DESKTOP_SNAPSHOT;
        break;
    case SDL_SCANCODE_SPACE: return toggle_scene_route(ui);
    case SDL_SCANCODE_F3: return confirm_scene_item(ui, ui->battle.equip_item);
    case SDL_SCANCODE_F4: return confirm_scene_item(ui, ui->battle.discard_item);
    case SDL_SCANCODE_F6: return commit_scene_wait(ui);
    case SDL_SCANCODE_F7: return confirm_scene_target(ui);
    case SDL_SCANCODE_F8: return finish_scene_round(ui);
    case SDL_SCANCODE_F9: return confirm_scene_spell(ui);
    case SDL_SCANCODE_F10: return confirm_scene_item(ui, ui->battle.heal_item);
    case SDL_SCANCODE_F11: return confirm_scene_item(ui, ui->battle.give_item);
    case SDL_SCANCODE_PAGEUP:
    case SDL_SCANCODE_PAGEDOWN:
        if (!fdps_session_focus_actor(&ui->session, key == SDL_SCANCODE_PAGEUP)) return false;
        snapshot_status(ui, NULL, false);
        return true;
    default: return move_snapshot_with_key(ui, key);
    }
    ui->selected = SNAPSHOT_LOAD;
    snapshot_status(ui, NULL, false);
    update_title(ui);
    return true;
}

static bool snapshot_event(setup *ui, const SDL_Event *event) {
    int count = snapshot_control_count(ui);
    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT) {
        if (ui->page == DESKTOP_SNAPSHOT &&
            event->button.y >= SNAPSHOT_ENTRY_Y && event->button.y < SNAPSHOT_ENTRY_Y + 28) {
            for (unsigned entry = 0; entry <= FDPS_SAVE_MANUAL_SLOTS; ++entry) {
                int x = 28 + (int)entry * (BUTTON_WIDTH + 8);
                if (event->button.x >= x && event->button.x < x + BUTTON_WIDTH)
                    return select_snapshot_entry(ui, entry);
            }
            return false;
        }
        if (event->button.y < FOOT || event->button.y >= FOOT + 28) return false;
        if (event->button.x >= SNAPSHOT_SCENE_X && event->button.x < SNAPSHOT_SCENE_X + BUTTON_WIDTH)
            return ui->session.pending ? choose_snapshot_disc(ui) : open_scene(ui);
        for (int i = 0; i < count; ++i) {
            int x = 28 + i * (BUTTON_WIDTH + 8);
            if (event->button.x < x || event->button.x >= x + BUTTON_WIDTH) continue;
            ui->selected = i;
            activate_snapshot(ui);
            return true;
        }
        return false;
    }
    if (!fd_input_key_pressed(event)) return false;
    SDL_Scancode key = event->key.scancode;
    if (key == SDL_SCANCODE_0 || key == SDL_SCANCODE_KP_0) return select_snapshot_entry(ui, 0);
    if (key >= SDL_SCANCODE_1 && key <= SDL_SCANCODE_3)
        return select_snapshot_entry(ui, (unsigned)(key - SDL_SCANCODE_1) + 1);
    if (key >= SDL_SCANCODE_KP_1 && key <= SDL_SCANCODE_KP_3)
        return select_snapshot_entry(ui, (unsigned)(key - SDL_SCANCODE_KP_1) + 1);
    switch (key) {
    case SDL_SCANCODE_ESCAPE:
        if (ui->session.pending) cancel_snapshot_load(ui);
        else close_snapshot(ui);
        break;
    case SDL_SCANCODE_TAB: {
        int step = event->key.mod & SDL_KMOD_SHIFT ? count - 1 : 1;
        ui->selected = (ui->selected + step) % count;
        break;
    }
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER: activate_snapshot(ui); break;
    case SDL_SCANCODE_F4: return open_scene(ui);
    case SDL_SCANCODE_F5: return choose_snapshot_disc(ui);
    default:
        return !ui->session.pending && ui->page == DESKTOP_SNAPSHOT && move_snapshot_with_key(ui, key);
    }
    return true;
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
    if (flow == FIRST_VICTORY || flow == FINAL_VICTORY || flow == BAD_ENDING || flow == STAGE26_CONTINUE ||
        flow == FIELD_EVENT) {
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
    const bool bad = stage == 26 && fdps_session_stage26_bad_ending(&ui->session.active.snapshot);
    fdps_active_snapshot snapshot;
    if (!fdps_session_prepare_victory(&ui->session, &snapshot)) return false;
    const original_field *field = &ui->field;
    fdps_opening *script = stage == 26 ? fdps_opening_begin_stage26_result(&ui->disc, &snapshot, field->frame.camera_x,
                                                                         field->frame.camera_y, bad) :
                           fdps_opening_begin_victory(&ui->disc, &snapshot, field->frame.camera_x, field->frame.camera_y);
    const opening_flow flow = stage == 26 ? (bad ? BAD_ENDING : STAGE26_CONTINUE) :
                              stage == 29 ? FINAL_VICTORY : FIRST_VICTORY;
    if (!start_script(ui, script, flow)) return false;
    SDL_memcpy(ui->opening->view.framebuffer, field->view.framebuffer, sizeof(field->view.framebuffer));
    SDL_memcpy(ui->opening->view.dac, field->view.dac, sizeof(field->view.dac));
    if (ui->opening->flow == FINAL_VICTORY) {
        /* WIN29：sub_29220、sub_3BA80 和 sub_21650 从战场帧等待结束到 @0x22410 约需 5.31 ms。 */
        ui->opening->next_tick_ns = field->reward.draw_ns + SDL_US_TO_NS(5310);
    }
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "FDPS field victory ICONANI.VFS/WIN%s%02u.DAT roster=%u spell=%u experience=%u palette=%u actors_crc=%08" PRIx32,
                 flow == STAGE26_CONTINUE ? "GA" : "", stage, (unsigned)snapshot.header.roster_count,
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
            if (!fdps_opening_scene_draw_saf_timed(opening->scene, view, clock, &opening->saf, &opening->frame,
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

static void close_village(original_village *village) {
    if (!village) return;
    fd_vga_core_close(&village->view);
    fdps_opening_scene_close(village->scene);
    close_church_film(village->promotion);
    SDL_free(village);
}

/* sub_31210 @0x31210：章节 27 直接进入手工存档界面，章节 1 进入村落。 */
static bool advance_interlude(setup *ui, original_village *village) {
    if (village->party.header.stage == 27) {
        const char *path = fdps_save_path(&ui->paths);
        fdps_save_info info;
        const fdps_save_result result = fdps_save_inspect(path, &info);
        if (result != FDPS_SAVE_OK && result != FDPS_SAVE_MISSING)
            return SDL_SetError("FDE.SAV %s (%s)", fdps_save_error_text(result), path);
        for (unsigned i = 0; i < FDPS_SAVE_MANUAL_SLOTS; ++i) {
            if (result == FDPS_SAVE_OK && info.manual[i].state != FDPS_SAVE_EMPTY) {
                if (!fdps_save_load_manual(path, i + 1, &village->saves[i])) return false;
            } else village->saves[i].header.stage = UINT8_MAX;
        }
        village->phase = VILLAGE_MANUAL_SAVE;
        stop_desktop_music(ui);
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS interlude SAVE.CEL stage=27 selection=%u", village->save_selection);
        return true;
    }
    if (!fdps_opening_scene_load_village(village->scene)) return false;
    village->phase = VILLAGE_ZOOM_IN;
    if (village->party.header.cd_music) play_scene_track(ui, 3, true);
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
    if (village->phase != VILLAGE_REVIVAL && !advance_interlude(ui, village)) {
        SDL_free(village);
        return false;
    }
    village->view = opening->view;
    village->frame.travel = 6;
    village->menu_palette_phase = ui->field.menu_palette_phase;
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
    return village->frame.option == 2 ? FDPS_VILLAGE_CHURCH : village->frame.option == 4 ? FDPS_SHOP_WEAPON :
           village->frame.option == 5 ? FDPS_SHOP_HIDDEN : FDPS_SHOP_ITEM;
}

static bool village_selling(const original_village *village) {
    return village->shop_option == 2 && village_shop_group(village) != FDPS_VILLAGE_CHURCH;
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
    const bool funds = ready && trade != SHOP_PICK_MEMBER && trade != SHOP_TRANSFER_TO &&
                       trade != SHOP_PICK_ITEM && (group != FDPS_VILLAGE_CHURCH || trade == SHOP_COMMAND) &&
                       !(trade == SHOP_NOTICE && (village->notice == 507 || village->shop_option == 3));
    if (!fdps_opening_scene_draw_shop(village->scene, fdps_session_village_funds(party), option, frame->zoom,
                                      zooming || trade == SHOP_PICK_ITEM ? -1 : (int)village->panel,
                                      group, funds, village->returning, pixels)) return false;
    if (trade == SHOP_PICK_ITEM) {
        fdps_opening_scene_inventory_background(village->scene, pixels);
        return fdps_opening_scene_draw_inventory(village->scene, party->roster[village->sender].icon_id,
                                                 frame->clock, village->inventory_step, ready, pixels);
    }
    if (!ready) return true;
    switch (trade) {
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
                                                &village->ranks[village->rank_selected], village->rank_page, pixels);
    case SHOP_BUY_LIST:
        return fdps_opening_scene_shop_stock(village->scene, &village->stock, village->first_offer, village->offer,
                                             frame->clock, pixels);
    case SHOP_BUY_PARTY:
    case SHOP_PICK_MEMBER:
        return fdps_opening_scene_shop_members(village->scene, party, village->first_recipient, village->recipient,
                                               frame->clock, pixels);
    case SHOP_EQUIPMENT_PARTY:
        return fdps_opening_scene_shop_equipment(village->scene, party, village->equipment,
                                                 village->first_equipment_recipient, village->equipment_recipient,
                                                 frame->clock, pixels);
    case SHOP_TRANSFER_TO: {
        const fdps_text_values values = {
            .common = {{party->roster[village->sender].character_id + 1u, true}, {village->quoted_item + 201u, true}}
        };
        return fdps_opening_scene_shop_message(village->scene, 509, &values, 131, FDPS_SHOP_TEXT_ONLY,
                                                frame->clock, pixels) &&
               fdps_opening_scene_shop_members(village->scene, party, village->first_recipient, village->recipient,
                                                frame->clock, pixels);
    }
    case SHOP_TRADE_IN:
    case SHOP_QUOTE:
    case SHOP_NOTICE:
    case SHOP_PAID: {
        const unsigned member = shop_trade_member(village);
        const fdps_text_values values = {
            .common = {{village->shop_option == 2 && village->notice == 508 ?
                        village->quoted_item + 201u : party->roster[member].character_id + 1u,
                        true}, {village->old_item + 201u, true}},
            .decimal_glyphs = &decimal_glyphs, .number = SDL_abs(village->price)
        };
        unsigned y = 131;
        if (village->old_item != FDPS_ITEM_COUNT) {
            const int choice = trade == SHOP_TRADE_IN ? village->refused : FDPS_SHOP_TEXT_ONLY;
            if (!fdps_opening_scene_shop_message(village->scene, 502, &values, y, choice, frame->clock, pixels))
                return false;
            if (trade == SHOP_TRADE_IN) return true;
            y += 38;
        }
        return fdps_opening_scene_shop_message(village->scene, village->notice, &values,
                                               y, trade == SHOP_NOTICE ? FDPS_SHOP_WAIT : village->refused,
                                               frame->clock, pixels);
    }
    default: return true;
    }
}

static void finish_village_trade(original_village *village) {
    village->old_item = FDPS_ITEM_COUNT;
    village->trade_in = false;
    village->trade = village->shop_option == 1 ? SHOP_BUY_LIST : SHOP_PICK_MEMBER;
}

static void village_inventory_ready(original_village *village) {
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop %s inventory member=%u slot=%u",
                 village->shop_option == 2 ? "sale" : "transfer", village->sender, village->item_slot);
}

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
        if (i && ui->cd.audio && village->party.header.wave_effects &&
            fdps_saf_audio_tick(&film->audio, ui->cd.audio, clip, cursor->frame, 1.0f) < 0) return false;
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
        village->party.roster[member] = village->ranks[rank];
        close_church_film(film);
        village->promotion = NULL;
        village->trade = SHOP_CHURCH_GROWTH;
        village->rank_page = 0;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS church promoted member=%u icon=%u level=%u class=%u", member,
                     village->ranks[rank].icon_id, village->ranks[rank].level, village->ranks[rank].class_id);
    }
    wait_field_copy(&ui->field);
    village->next_frame = next_field_tick_ms(&ui->field, now);
    return true;
}

static bool advance_village(setup *ui, Uint64 now) {
    original_village *village = ui->village;
    if (village->promotion) return advance_church_film(ui, now);
    fdps_village_frame *frame = &village->frame;
    const bool zooming = village->phase == VILLAGE_ZOOM_IN || village->phase == VILLAGE_ZOOM_OUT;
    const bool panel_moving = village->phase == VILLAGE_PANEL_OPEN || village->phase == VILLAGE_PANEL_CLOSE;
    const bool inventory_moving = village->phase == VILLAGE_INVENTORY_OPEN || village->phase == VILLAGE_INVENTORY_CLOSE;
    frame->clock = (unsigned)field_tick(&ui->field, now);
    frame->transition = zooming;
    uint8_t palette[VGA_PALETTE_SIZE];
    SDL_memcpy(palette, village->palette, sizeof(palette));
    if (village->phase == VILLAGE_REVIVAL || village->phase == VILLAGE_MANUAL_SAVE) {
        if (village->phase == VILLAGE_MANUAL_SAVE) {
            /* sub_24650 @0x24650 绘制选择框时调用 sub_15BE0 @0x15be0 更新色号 8 至 15。 */
            fdps_opening_scene_menu_palette(palette, village->menu_palette_phase);
            village->menu_palette_phase = (village->menu_palette_phase + 15u) & 15u;
        }
        fd_vga_core_set_palette(&village->view, palette);
        village->next_frame = next_field_tick_ms(&ui->field, now);
        return village->phase == VILLAGE_REVIVAL ?
               fdps_opening_scene_draw_revival(village->scene, &village->party, village->revival_costs,
                                               frame->clock, village->view.framebuffer) :
               fdps_opening_scene_draw_manual_save(village->scene, village->saves, village->save_selection,
                                                   frame->clock, village->view.framebuffer);
    }
    if (village->shop) {
        if (village->trade == SHOP_PAID && now >= village->paid_until) {
            finish_village_trade(village);
            if (village->trade == SHOP_BUY_LIST)
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop purchase finished group=%u",
                             village_shop_group(village));
            else SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop sale roster");
        }
        if (!draw_village_shop(village, zooming, village->phase == VILLAGE_READY)) return false;
        if (village->phase == VILLAGE_READY) {
            fdps_opening_scene_menu_palette(palette, village->menu_palette_phase);
            village->menu_palette_phase = (village->menu_palette_phase + 15u) & 15u;
        }
    } else {
        const uint8_t icon = village->party.roster[village->member].icon_id;
        if (!fdps_opening_scene_draw_village(village->scene, icon, *frame, village->view.framebuffer)) return false;
        if (!zooming) fdps_opening_scene_village_palette(palette, frame->clock);
    }
    fd_vga_core_set_palette(&village->view, palette);
    if (zooming && fd_vga_core_palette_subtract(&village->view, 0, 255, 3 * (8 - (int)frame->zoom)) != 0)
        return false;
    village->next_frame = inventory_moving ? now + 15 + FIELD_RETRACE_MS :
                          panel_moving ? now + FIELD_RETRACE_MS : next_field_tick_ms(&ui->field, now);

    switch (village->phase) {
    case VILLAGE_REVIVAL:
    case VILLAGE_MANUAL_SAVE:
        break;
    case VILLAGE_ZOOM_IN:
        if (frame->zoom < 8) {
            ++frame->zoom;
        } else if (village->shop) {
            village->phase = VILLAGE_PANEL_OPEN;
        } else {
            village->phase = VILLAGE_READY;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS village VILLAGE.CEL selection=%u", frame->option);
        }
        break;
    case VILLAGE_PANEL_OPEN:
        if (village->panel < 8) {
            ++village->panel;
        } else {
            village->phase = VILLAGE_READY;
            static const char *const names[] = {"item shop ITEM.CEL", "weapon shop WEAPON.CEL", "hidden shop SECRET.CEL",
                                                "church CHURCH.CEL"};
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS %s selection=%u",
                         names[village_shop_group(village)], village->shop_option);
        }
        break;
    case VILLAGE_PANEL_CLOSE:
        if (village->panel) --village->panel;
        else village->phase = VILLAGE_ZOOM_OUT;
        break;
    case VILLAGE_ZOOM_OUT:
        if (frame->zoom) {
            --frame->zoom;
        } else if (village->departing) {
            fdps_opening *script = fdps_opening_begin_second(&ui->disc, &village->party);
            if (!start_script(ui, script, OPEN_BATTLE)) return false;
            stop_desktop_music(ui);
            close_village(village);
            ui->village = NULL;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS chapter entry ICONANI.VFS/ICON01.DAT");
        } else {
            village->shop = !village->shop;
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
        else {
            village->phase = VILLAGE_READY;
            village_inventory_ready(village);
        }
        break;
    case VILLAGE_INVENTORY_CLOSE:
        if (village->inventory_step) --village->inventory_step;
        else {
            village->phase = VILLAGE_READY;
            village->trade = village->after_inventory;
            if (village->trade == SHOP_TRANSFER_TO)
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop transfer recipient=%u", village->recipient);
            else if (village->trade == SHOP_QUOTE)
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop quote member=%u price=%d",
                             village->sender, village->price);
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
    SDL_Time stamp;
    SDL_DateTime local;
    if (!SDL_GetCurrentTime(&stamp) || !SDL_TimeToDateTime(stamp, &local, true)) return false;
    const uint32_t time[] = {0, SDL_Swap32LE((uint32_t)local.minute), SDL_Swap32LE((uint32_t)local.hour),
                             SDL_Swap32LE((uint32_t)local.day), SDL_Swap32LE((uint32_t)local.month)};
    SDL_memcpy((uint8_t *)manual.roster + sizeof(manual.roster) - sizeof(time), time, sizeof(time));
    SDL_memcpy(manual.header.bytes_02_09, head->funds_le, 4);
    manual.header.bytes_02_09[4] = head->show_terrain_info;
    manual.header.bytes_02_09[5] = head->battle_animations;
    manual.header.bytes_02_09[6] = head->cd_music;
    manual.header.bytes_02_09[7] = head->wave_effects;
    const char *path = fdps_save_path(&ui->paths);
    if (!fdps_campaign_can_save(&ui->campaign, path)) return SDL_SetError("Cannot write the game save path");
    const char *read_only[] = {ui->disc.roots[1], ui->disc.roots[2], fdps_disc_directory(&ui->disc, 1),
                              fdps_disc_directory(&ui->disc, 2)};
    const fd2_output_policy policy = fd_game_output_policy(&fdps_game_profile, ui->disc.roots[0],
                                                           read_only, SDL_arraysize(read_only));
    if (fdps_save_update_manual(path, village->save_selection + 1, &manual, &policy) == FD2_REPLACE_FAILED) return false;
    village->saves[village->save_selection] = manual;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS interlude saved stage=%u slot=%u",
                 head->stage, village->save_selection + 1);
    return true;
}

static bool interlude_key(setup *ui, SDL_Scancode key) {
    original_village *village = ui->village;
    if (!village->next_frame) return true;
    if (village->phase == VILLAGE_REVIVAL) return advance_interlude(ui, village);
    if (key == SDL_SCANCODE_ESCAPE) {
        const unsigned stage = village->party.header.stage;
        if (!start_script(ui, fdps_opening_begin_chapter(&ui->disc, &village->party, stage), OPEN_BATTLE)) return false;
        close_village(village);
        ui->village = NULL;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS chapter entry ICONANI.VFS/ICON%02u.DAT", stage);
    } else if (village_confirm_key(key)) {
        if (!write_interlude_save(ui)) return false;
        play_field_sfx(ui, "MORSURE.WAV", "interlude save");
    } else if (key == SDL_SCANCODE_UP || key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_DOWN || key == SDL_SCANCODE_RIGHT) {
        const unsigned step = key == SDL_SCANCODE_UP || key == SDL_SCANCODE_LEFT ? FDPS_SAVE_MANUAL_SLOTS - 1 : 1;
        village->save_selection = (village->save_selection + step) % FDPS_SAVE_MANUAL_SLOTS;
        play_field_sfx(ui, preview_wav, "interlude slot");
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

static bool prepare_shop_item(setup *ui) {
    original_village *village = ui->village;
    const fdps_saved_unit *unit = &village->party.roster[village->sender];
    fdps_item_parameters items[FDPS_SAVED_ITEM_SLOTS];
    return fdps_resume_read_items(&ui->disc, unit, items) &&
           fdps_opening_scene_inventory(village->scene, unit, items, village->item_slot);
}

static bool prepare_shop_quote(setup *ui) {
    original_village *village = ui->village;
    const bool sell = village_selling(village);
    const unsigned member = shop_trade_member(village);
    const unsigned item = sell ? village->item_slot : village->stock.ids[village->offer];
    const fdps_village_trade_result quote = fdps_session_village_trade(&ui->disc, &village->party, member,
                                                                       item, sell, village->trade_in, false,
                                                                       &village->price);
    if (quote == FDPS_VILLAGE_TRADE_ERROR) return false;
    village->refused = false;
    if (quote == FDPS_VILLAGE_TRADE_READY) {
        village->notice = sell ? 508u : village->price > 0 ? 504u : 505u;
        village->trade = SHOP_QUOTE;
        if (village->phase == VILLAGE_READY)
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop quote member=%u price=%d", member, village->price);
    } else {
        village->notice = quote == FDPS_VILLAGE_TRADE_FULL ? 506u : 531u;
        village->trade = SHOP_NOTICE;
    }
    return true;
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
    uint8_t *palette = read_fight_palette(&misc, &ui->disc);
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
    village->promotion = film;
    village->trade = SHOP_CHURCH_FILM;
    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS church promotion SAF %s %s %s", old_stand, new_stand, glow);
    return true;
}

static bool start_church_ranks(setup *ui) {
    original_village *village = ui->village;
    village->rank_count = village->rank_selected = village->rank_first = 0;
    for (unsigned i = 0; i < village->party.header.roster_count; ++i) {
        const fdps_saved_unit *unit = &village->party.roster[i];
        if (unit->level < 20 || unit->icon_id >= 9) continue;
        const unsigned rank = village->rank_count;
        if (!fdps_resume_project_church_rank(&ui->disc, unit, &village->ranks[rank])) return false;
        village->rank_members[village->rank_count++] = (uint8_t)i;
    }
    village->trade = village->rank_count ? SHOP_CHURCH_RANKS : SHOP_NOTICE;
    village->notice = 532;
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
    case SHOP_CHURCH_RANKS:
        if (cancel) {
            village->trade = SHOP_COMMAND;
            village->returning = true;
        } else if (confirm) {
            village->trade = SHOP_CHURCH_QUOTE;
            village->refused = false;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS church promotion quote member=%u",
                         village->rank_members[village->rank_selected]);
        } else if (move_shop_selection(key, village->rank_count, 3, 3, &village->rank_selected, &village->rank_first))
            play_field_sfx(ui, preview_wav, "church promotion");
        return true;
    case SHOP_CHURCH_QUOTE:
        if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT) village->refused = key == SDL_SCANCODE_RIGHT;
        if (cancel || (confirm && village->refused)) return start_church_ranks(ui);
        return !confirm || start_church_film(ui);
    case SHOP_CHURCH_GROWTH:
        if ((confirm || cancel) && ++village->rank_page == 3) return start_church_ranks(ui);
        return true;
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
            const unsigned slot = village->equipment[member].replace_slot;
            if (slot == FDPS_SAVED_ITEM_SLOTS) return prepare_shop_quote(ui);
            village->old_item = village->party.roster[member].items[slot].id;
            village->refused = false;
            village->trade = SHOP_TRADE_IN;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop trade-in member=%u item=%u", member, village->old_item);
        } else if (move_shop_selection(key, count, 3, 3, &village->equipment_recipient,
                                       &village->first_equipment_recipient)) {
            play_field_sfx(ui, preview_wav, "shop member");
        }
        return true;
    case SHOP_TRADE_IN:
        if (key == SDL_SCANCODE_LEFT) village->refused = false;
        if (key == SDL_SCANCODE_RIGHT) village->refused = true;
        if (confirm || cancel) {
            village->trade_in = confirm && !village->refused;
            return prepare_shop_quote(ui);
        }
        return true;
    case SHOP_BUY_PARTY:
    case SHOP_PICK_MEMBER:
    case SHOP_TRANSFER_TO:
        if (cancel) {
            if (village->trade == SHOP_PICK_MEMBER) {
                village->trade = SHOP_COMMAND;
                village->returning = true;
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop returned selection=%u", village->shop_option);
            } else {
                finish_village_trade(village);
            }
        } else if (confirm) {
            if (village->trade == SHOP_BUY_PARTY) return prepare_shop_quote(ui);
            if (village->trade == SHOP_TRANSFER_TO) {
                const fdps_village_trade_result result = fdps_session_village_transfer(
                    &ui->disc, &village->party, village->sender, village->item_slot, member);
                if (result == FDPS_VILLAGE_TRADE_ERROR) return false;
                if (result == FDPS_VILLAGE_TRADE_FULL) {
                    village->notice = 506;
                    village->trade = SHOP_NOTICE;
                } else {
                    finish_village_trade(village);
                    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop transferred item=%u from=%u to=%u",
                                 village->quoted_item, village->sender, member);
                }
                return true;
            }
            if (village->party.roster[member].items[0].flags & FDPS_SAVED_ITEM_EMPTY) {
                village->notice = 507;
                village->trade = SHOP_NOTICE;
            } else {
                village->sender = member;
                village->item_slot = village->inventory_step = 0;
                if (!prepare_shop_item(ui)) return false;
                village->trade = SHOP_PICK_ITEM;
                village->phase = VILLAGE_INVENTORY_OPEN;
                village->next_frame = SDL_GetTicks();
                play_field_sfx(ui, "OPWIN1.WAV", "shop inventory");
            }
        } else if (move_shop_selection(key, count, 3, 6, &village->recipient, &village->first_recipient)) {
            play_field_sfx(ui, preview_wav, "shop member");
            if (village->trade == SHOP_TRANSFER_TO)
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop transfer recipient=%u", village->recipient);
        }
        return true;
    case SHOP_PICK_ITEM: {
        const fdps_saved_unit *sender = &village->party.roster[village->sender];
        if (confirm || cancel) {
            village->after_inventory = SHOP_PICK_MEMBER;
            village->phase = VILLAGE_INVENTORY_CLOSE;
            village->inventory_step = 5;
            village->next_frame = SDL_GetTicks();
            play_field_sfx(ui, "OPWIN1.WAV", "shop inventory");
            if (confirm) {
                village->quoted_item = sender->items[village->item_slot].id;
                if (sell) {
                    if (!prepare_shop_quote(ui)) return false;
                    village->after_inventory = village->trade;
                    village->trade = SHOP_PICK_ITEM;
                } else {
                    village->after_inventory = SHOP_TRANSFER_TO;
                }
            }
        } else if (key == SDL_SCANCODE_UP || key == SDL_SCANCODE_DOWN) {
            unsigned occupied = 0;
            while (occupied < FDPS_SAVED_ITEM_SLOTS && !(sender->items[occupied].flags & FDPS_SAVED_ITEM_EMPTY))
                ++occupied;
            const unsigned step = key == SDL_SCANCODE_UP ? occupied - 1 : 1;
            village->item_slot = (village->item_slot + step) % occupied;
            if (!prepare_shop_item(ui)) return false;
            play_field_sfx(ui, preview_wav, "shop inventory cursor");
            village_inventory_ready(village);
        }
        return true;
    }
    case SHOP_NOTICE:
        if (confirm || cancel) {
            if (village->notice == 532) {
                village->trade = SHOP_COMMAND;
                village->returning = true;
            } else finish_village_trade(village);
        }
        return true;
    case SHOP_QUOTE:
        if (key == SDL_SCANCODE_LEFT) village->refused = false;
        if (key == SDL_SCANCODE_RIGHT) village->refused = true;
        if (cancel || (confirm && village->refused)) {
            finish_village_trade(village);
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop trade canceled");
        } else if (confirm) {
            const unsigned selection = sell ? village->item_slot : village->quoted_item;
            int price;
            if (fdps_session_village_trade(&ui->disc, &village->party, member, selection, sell, village->trade_in,
                                           true, &price) != FDPS_VILLAGE_TRADE_READY) return false;
            play_field_sfx(ui, "INCOM.WAV", "shop trade");
            village->trade = SHOP_PAID;
            village->paid_until = SDL_GetTicks() + 200;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop %s item=%u member=%u price=%d funds=%" PRIu32,
                         sell ? "sold" : "bought", village->quoted_item, member, price,
                         fdps_session_village_funds(&village->party));
        }
        return true;
    default: return true;
    }

}

/* sub_323E0 @0x323e0 的商店命令导航。 */
static bool item_shop_key(setup *ui, SDL_Scancode key) {
    original_village *village = ui->village;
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
        if (group == FDPS_VILLAGE_CHURCH && village->shop_option == 1) return start_church_ranks(ui);
        if (village->shop_option == 1) {
            if (!fdps_resume_read_village_stock(&ui->disc, village->party.header.stage, group,
                                                &village->stock)) return false;
            if (village->offer >= village->stock.count) village->offer = village->first_offer = 0;
            village->trade = SHOP_BUY_LIST;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop stock group=%u offers=%u", group,
                         village->stock.count);
        } else if (village->shop_option == 2 || village->shop_option == 3) {
            village->trade = SHOP_PICK_MEMBER;
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop %s roster",
                         village->shop_option == 2 ? "sale" : "transfer");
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
    if (village->phase == VILLAGE_REVIVAL || village->phase == VILLAGE_MANUAL_SAVE) {
        if (!interlude_key(ui, event->key.scancode)) SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
        return false;
    }
    if (village->phase != VILLAGE_READY || frame->travel < 6) return false;
    if (village->shop) {
        if (!item_shop_key(ui, event->key.scancode))
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "FDPS shop: %s", SDL_GetError());
        return false;
    }
    /* sub_357A0 @0x357a0 的首个村落按 0x310c0 的扫描码序列打开隐藏入口。 */
    if (village->secret_keys == SDL_arraysize(secret_keys)) village->secret_keys = 0;
    if (event->key.scancode == secret_keys[village->secret_keys]) {
        if (++village->secret_keys == SDL_arraysize(secret_keys)) {
            frame->previous = frame->option;
            frame->option = 5;
            frame->travel = 0;
            return false;
        }
    } else village->secret_keys = event->key.scancode == secret_keys[0];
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
        if (frame->option != 1) {
            village->departing = !frame->option;
            village->phase = VILLAGE_ZOOM_OUT;
        }
        else SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Original village service %u requires a handler", frame->option);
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
        install_archive archive = {0};
        char entry[16];
        SDL_snprintf(entry, sizeof(entry), formats[i], numbers[i]);
        const bool loaded = open_install_archive(&archive, &ui->disc, names[i]) &&
                            read_scene_saf(&archive, names[i], entry, &cast->clips[i], &cast->bytes[i]);
        (void)close_install_archive(&archive);
        if (!loaded) return false;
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
    uint8_t *palette = read_fight_palette(&misc, &ui->disc);
    (void)close_install_archive(&misc);
    if (!palette) return false;
    const int loaded = fdps_saf_palette_init(&opening->cast->palette, palette, VGA_PALETTE_SIZE);
    if (loaded == 0) fd_vga_core_set_palette(&opening->view, palette);
    SDL_free(palette);
    if (loaded != 0) return SDL_SetError("Invalid MISC.VFS/FIGHT.PAL for the ending cast");
    if (!load_cast_member(ui)) return false;
    if (fdps_opening_current(opening->script).scene->snapshot.header.cd_music) play_scene_track(ui, 2, true);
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
            return start_scene_ending(ui, fdps_media_cutscene("END"), true);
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
    if (ui->opening->flow == FIELD_EVENT) {
        original_field *field = &ui->field;
        original_opening *opening = ui->opening;
        fdps_field_event_action action = opening->field_event;
        const unsigned group = action.group;
        const unsigned script = action.script;
        if (action.landing || action.turn_step) field->round->world_draw_ns = opening->copy_ns;
        const fdps_opening_view view = fdps_opening_current(opening->script);
        field->frame.camera_x = view.camera_x;
        field->frame.camera_y = view.camera_y;
        field->frame.cursor_x = field->round->focus_x = view.cursor_x;
        field->frame.cursor_y = field->round->focus_y = view.cursor_y;
        field->frame.mode = field->round->step == FIELD_MARCH_ACTIONS ? FDPS_FIELD_PHASE : FDPS_FIELD_PHASE_CURSOR;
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
    if (ui->opening->flow == FIRST_VICTORY) return enter_original_village(ui, 1);
    if (ui->opening->flow == FINAL_VICTORY || ui->opening->flow == BAD_ENDING) return start_final_cast(ui);
    if (ui->opening->flow == STAGE26_CONTINUE) return enter_original_village(ui, 27);
    if (ui->opening->flow == EPILOGUE) {
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS epilogue ICONANI.VFS/GOODEND.DAT completed");
        ui->result = DESKTOP_CLOSED;
        ui->done = true;
        return true;
    }
    const fdps_active_snapshot *snapshot = &fdps_opening_current(ui->opening->script).scene->snapshot;
    fdps_session *session = &ui->session;
    if (!fdps_session_begin_active(session, snapshot) ||
        fdps_session_commit(session, ui->cd.audio ? fdps_cd_audio_release_music : NULL, ui->cd.audio) != FDPS_DISC_OK)
        return false;
    snapshot = &session->active.snapshot;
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
    ui->phase_pending = true;
    enter_scene(ui, NULL);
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
    if (!fdps_opening_scene_draw_focus_timed(opening->scene, view, clock, terrain_hud, panel_step,
                                             sample_scheduled_raster,
                                             &raster, opening->view.framebuffer, &ready_us))
        return false;
    if (panel_step < 0) {
        /* sub_2D7C0 @0x2da3e 连续调用 sub_2BEB0，按地图与信息栏绘制结束的时点等回扫。 */
        const Uint64 ready = raster.started + SDL_US_TO_NS(SDL_max(ready_us, raster.raster_us) + 260u);
        opening->copy_ns = prepare_world_copy(ui, &opening->view, view.scene->snapshot.header.stage, true, ready);
        SDL_LogTrace(SDL_LOG_CATEGORY_APPLICATION, "FDPS opening world camera=(%d,%d) clock=%u palette=%u copy_us=%" PRIu64
                     " start_ns=%" PRIu64,
                     view.camera_x, view.camera_y, clock, ui->terrain_palette.phase,
                     SDL_NS_TO_US(opening->copy_ns - raster.started), raster.started);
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
    if (opening->field_event.choice_step && !fdps_opening_scene_dialogue_has_page_break(opening->scene)) {
        opening->dialogue_step = OPENING_FIRST_CHOICE;
        opening->choice_input = (field_key_queue){0};
        opening->choice_refused = false;
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS opening choice fragment=%u", (unsigned)opening->step.value);
    } else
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
                    if (!close_opening_dialogue_panel(ui)) return false;
                    break;
                }
                *finished = true;
                return true;
            }
            if (!opening->dialogue_panel && opening->field_event.portrait)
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
                if (!fdps_session_answer_field_landing(&opening->field_event, refused) ||
                    !close_opening_dialogue_panel(ui)) return false;
                SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION, "FDPS opening choice refused=%u", (unsigned)refused);
                break;
            }
            if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT)
                opening->choice_refused = key == SDL_SCANCODE_RIGHT;
            return draw_opening_choice(ui, redraw);
        }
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
    if (fdps_opening_motion_next(&opening->award_focus, false)) {
        if (!draw_opening_focus(ui, opening->award_focus.view, false, -1)) return false;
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

static bool advance_opening(setup *ui, Uint64 now_ns, bool *redraw) {
    original_opening *opening = ui->opening;
    *redraw = false;
    if (opening->output != OPENING_OUTPUT_IDLE || now_ns < opening->next_tick_ns) return true;
    const Uint64 wait_tick = raster_tick(&ui->field, now_ns);
    const Uint64 now = SDL_NS_TO_MS(now_ns);
    resume_frame_wait(&ui->field.world_wait, wait_tick);
    resume_frame_wait(&opening->script_wait, wait_tick);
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
            /* sub_21F60 @0x21f60 在 sub_2BEB0 完成帧等待之后再取一次地形色时钟。 */
            if (opening->step.value == FDPS_ICON_WALK) {
                const fdps_opening_view view = fdps_opening_current(opening->script);
                if (cycle_terrain_palette(ui, &opening->view, view.scene->snapshot.header.stage, true, NULL)) {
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
            break;
        case FDPS_OPENING_DIALOGUE:
            if (!fdps_opening_scene_dialogue(opening->scene, view.scene->snapshot.header.stage, opening->step.value))
                return false;
            if (opening->field_event.landing)
                fdps_opening_scene_dialogue_context(opening->scene, opening->field_event.portrait,
                                                    opening->field_event.landing_cursor);
            opening->dialogue_step = OPENING_NEXT_PAGE;
            opening->dialogue_panel = false;
            break;
        case FDPS_OPENING_MUSIC:
            if (opening->step.value == UINT8_MAX) stop_desktop_music(ui);
            else if (view.scene->snapshot.header.cd_music)
                play_scene_track(ui, opening->step.value + 1, true);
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
                               &opening->award_focus);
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
    if (ui->page != DESKTOP_TITLE && !menu_enabled(ui, ui->selected)) return;
    if (ui->selected == MENU_SNAPSHOT) {
        if (ui->page == DESKTOP_TITLE) ui->save_entry = 1;
        ui->page = DESKTOP_SNAPSHOT;
        ui->selected = SNAPSHOT_LOAD;
        update_title(ui);
        return;
    }
    if (ui->selected == MENU_CONTINUE || ui->selected == MENU_NEW_GAME) {
        if (ui->page == DESKTOP_TITLE && ui->selected == MENU_NEW_GAME && !ui->campaign.start_save[0]) {
            if (!start_opening(ui)) {
                ui->result = DESKTOP_ERROR;
                ui->done = true;
            }
            return;
        }
        ui->page = ui->selected == MENU_NEW_GAME ? DESKTOP_NEW_GAME : DESKTOP_CONTINUE;
        ui->save_entry = 0;
        ui->selected = SNAPSHOT_LOAD;
        activate_snapshot(ui);
        update_title(ui);
        return;
    }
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
        ui->result = DESKTOP_ATTRACT;
        ui->done = true;
    } else {
        static const int actions[TITLE_ROWS] = {MENU_NEW_GAME, MENU_SNAPSHOT, MENU_CONTINUE, MENU_EXIT};
        ui->selected = actions[title->loop->selected];
        choose_menu_action(ui);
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
            int top = menu_row(ui, i);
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
    SDL_DestroyTexture(ui->tile_preview);
    ui->tile_preview = NULL;
    SDL_DestroyTexture(ui->scene_grid);
    ui->scene_grid = NULL;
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
    scene_dialogue *dialogue = &ui->dialogue;
    if (dialogue->texture) {
        SDL_DestroyTexture(dialogue->texture);
        dialogue->texture = create_scene_texture(ui, SDL_TEXTUREACCESS_STREAMING, DIALOGUE_W, DIALOGUE_H);
        dialogue->cursor = dialogue->page_cursor;
        dialogue->next = dialogue->page_first;
        if (!dialogue->texture || !upload_dialogue_page(dialogue)) return false;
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
    if (ui->disc_prompt) {
        if (ui->disc_prompt->step != DISC_PROMPT_WAIT || !fd_input_key_pressed(event)) return false;
        if (event->key.scancode == SDL_SCANCODE_F5) return choose_snapshot_disc(ui);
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
        if (ui->ending->original) {
            if (!fd_input_key_pressed(event)) return false;
            finish_ending(ui);
            return true;
        }
        const bool skip_key = fd_input_key_pressed(event) && event->key.scancode == SDL_SCANCODE_ESCAPE;
        const bool skip_click = event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT &&
            event->button.x >= 28 && event->button.x < 28 + BUTTON_WIDTH &&
            event->button.y >= FOOT && event->button.y < FOOT + 28;
        if (skip_key || skip_click) finish_ending(ui);
        return skip_key || skip_click;
    }
    if (ui->page == DESKTOP_MENU) return menu_event(ui, event);
    if (ui->page == DESKTOP_PREPARATION) return preparation_event(ui, event);
    if (ui->page == DESKTOP_SCENE) return scene_event(ui, event);
    if (ui->page == DESKTOP_SNAPSHOT || snapshot_starts_scene(ui) || ui->page == DESKTOP_SCENE_SAVE ||
        ui->page == DESKTOP_NEXT_STAGE)
        return snapshot_event(ui, event);
    return cd_event(ui, event);
}

static bool dispatch_event(setup *ui, SDL_Event *event, bool opens_another_window) {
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
    rgb = read_fight_palette(&archives[MISC], &disc);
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
                                  desktop_entry entry, const fdps_battle_rules *rules,
                                  title_loop *title_cycle, int starting_disc, fd_game_zip **preloaded_zip) {
    setup ui = {.config = config, .settings = settings, .traditional = !fd_setup_prefers_simplified_chinese(),
                .rules = rules, .page = page, .track = 2, .menu_disc = starting_disc ? starting_disc : 1};
    ui.custom_gameplay = !fdps_settings_gameplay_is_default(settings);
    ui.session.disc = &ui.disc;
    ui.session.rule_options = settings->rules;
    ui.session.field_random_state = title_cycle ? title_cycle->random_state : 1;
    ui.field.animation_speed = settings->animation_speed;
    ui.field.clock = title_cycle ? title_cycle->clock : (fdps_game_clock){.last_tick_ns = SDL_GetTicksNS()};
    if (title_cycle) ui.terrain_palette = title_cycle->terrain_palette;
    desktop_result result = DESKTOP_ERROR;
    bool cd_preview = page == DESKTOP_CD_PREVIEW;
    bool menu = page == DESKTOP_MENU;
    if (cd_preview && config->unreadable) {
        SDL_SetError("Cannot read configuration %s", config->path);
        goto done;
    }
    bool inspected = inspect(&ui, &settings->paths);
    if (preloaded_zip && *preloaded_zip) {
        fd_zip_release(*preloaded_zip);
        *preloaded_zip = NULL;
    }
    if (!inspected) goto done;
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
        ui.campaign_ready = fdps_campaign_open(&ui.campaign, config->source, config->path);
        if (!ui.campaign_ready) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", SDL_GetError());
            message(&ui, "无法读取战场配置", "無法讀取戰場設定");
        } else if (!rules && !ui.campaign.start_save[0]) {
            ui.original_program_known = fdps_media_load_program(&ui.disc, &ui.original_program);
            if (!intro_failed && !config->unreadable && intro_available(&ui)) {
                ui.title = load_original_title(&ui, title_cycle);
                if (ui.title) enter_original_title(&ui);
                else if (ui.original_program_known) message(&ui, "无法读取游戏资源", "無法讀取遊戲資源");
            }
        }
    }
    if (!draw(&ui, SDL_GetTicks())) goto done;
    fd2_audio_music_state last_state = FD2_AUDIO_MUSIC_STOPPED;
    while (!ui.done) {
        bool redraw = poll_picker(&ui);
        SDL_Event event;
        const bool field_active = original_field_active(&ui);
        int wait_ms = ui.page == DESKTOP_TITLE || ui.opening || ui.village || field_active ? 8 :
                      ui.movement.cells ? 16 : 80;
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
        if (ui.movement.cells && !ui.done) {
            if (SDL_GetTicks() - ui.movement.start >= ui.movement.duration) finish_scene_move(&ui);
            redraw = true;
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
            redraw |= poll_battle_event(&ui);
            redraw |= poll_stage_change(&ui);
            redraw |= poll_enemy_phase(&ui);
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
                    ui.field.cursor_key = SDL_SCANCODE_UNKNOWN;
                    redraw |= original_field_key(&ui, key);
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
    }
    SDL_free(ui.movement.cells);
    (void)stop_scene_phase(&ui);
    close_scene_dialogue(&ui.dialogue);
    close_scene_ending(&ui);
    close_village(ui.village);
    close_opening(ui.opening);
    SDL_free(ui.disc_prompt);
    if (ui.field.fall) close_field_fall(&ui.field);
    close_field_defeat(&ui.field);
    close_field_cure(&ui.field);
    close_map_spell(&ui.field);
    close_field_round(&ui.field);
    SDL_free(ui.field.march);
    fdps_opening_scene_close(ui.field.scene);
    fd_vga_core_close(&ui.field.view);
    fdps_session_close(&ui.session);
    fdps_battle_config_close(&ui.battle);
    fdps_campaign_close(&ui.campaign);
    fd2_audio_destroy(ui.cd.audio);
    fd2_folder_release(ui.picker);
    close_original_title(ui.title);
    SDL_DestroyTexture(ui.scene_grid);
    SDL_DestroyTexture(ui.tile_preview);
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

static int run_desktop_app(fd_config_file *config, const char *game_dir, desktop_page page, bool intro, int starting_disc,
                           const fdps_battle_rules *rules) {
    fdps_settings settings;
    if ((intro && config->unreadable) || !fdps_settings_read(&settings, config->source) ||
        (game_dir && !fdps_paths_set_directory(&settings.paths, FDPS_HDD_PATH, game_dir))) {
        fputs("Cannot read FDPS settings or media paths\n", stderr);
        return 1;
    }
    if (page != DESKTOP_MENU)
        return run_desktop(config, &settings, page, DESKTOP_RETURN, NULL, NULL, 0, NULL) == DESKTOP_ERROR;

    bool show_setup = config->setup;
#ifndef SDL_PLATFORM_EMSCRIPTEN
    show_setup |= !intro && !starting_disc && config->path && (!config->found || settings.show_on_start);
#endif
    fd_game_zip *preloaded = NULL;
    if (show_setup) {
        int setup_result = fdps_setup_run(config, &settings, &preloaded);
        if (setup_result <= 0) {
            fd_zip_release(preloaded);
            return setup_result < 0;
        }
    }
    title_loop loop = {.random_state = 1, .clock = {.last_tick_ns = SDL_GetTicksNS()}};
    desktop_entry entry = intro ? DESKTOP_REQUEST_INTRO : DESKTOP_FIRST_ENTRY;
    for (;;) {
        desktop_result action = run_desktop(config, &settings, DESKTOP_MENU, entry, rules, &loop, starting_disc, &preloaded);
        entry = DESKTOP_RETURN;
        if (action == DESKTOP_OPEN_PATHS) {
            if (fdps_setup_run(config, &settings, &preloaded) < 0) {
                fd_zip_release(preloaded);
                return 1;
            }
        } else if (action == DESKTOP_PLAY_INTRO) {
            entry = DESKTOP_REPLAY_INTRO;
        } else if (action == DESKTOP_ATTRACT) {
            loop.fd2_intro = !loop.fd2_intro;
            entry = DESKTOP_ATTRACT_INTRO;
        } else if (action == DESKTOP_DEFEAT) {
            loop.selected = 0;
            loop.fd2_intro = false;
            entry = DESKTOP_FIRST_ENTRY;
        } else {
            fd_zip_release(preloaded);
            return action == DESKTOP_ERROR;
        }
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

typedef struct {
    const fdps_paths *paths;
    const fdps_campaign_config *campaign;
    char *stage_paths[FDPS_CAMPAIGN_STAGE_COUNT];
    bool visiting[FDPS_CAMPAIGN_STAGE_COUNT];
    unsigned stages;
    char failed_path[FDPS_PATH_SIZE];
} campaign_check;

typedef struct {
    campaign_check *check;
    fdps_session *session;
    bool carry_party;
    install_archive misc, field;
} campaign_stage_check;

static bool check_campaign_stage(campaign_check *check, const fdps_session *parent, const char *path, bool carry);

static bool check_campaign_ending(const fdps_disc *disc, const fdps_cutscene *cut) {
    scene_ending ending = {0};
    bool ok = open_ending_media(&ending, disc, cut);
    if (ok && !fdps_fmv_check_frames(&ending.playback)) {
        char error[128];
        SDL_strlcpy(error, SDL_GetError(), sizeof(error));
        ok = SDL_SetError("CD%d %s: %s", disc->active, cut->video, error);
    }
    close_ending_media(&ending);
    return ok;
}

static bool check_campaign_saf(campaign_stage_check *scene, const char *name) {
    if (!*name) return true;
    uint8_t *bytes = NULL;
    fdps_saf clip;
    const bool ok = read_scene_saf(&scene->misc, "MISC.VFS", name, &clip, &bytes);
    SDL_free(bytes);
    return ok;
}

static bool check_campaign_dialogue(campaign_stage_check *scene, const char *entry, size_t fragment,
                                    const fdps_text_values *values) {
    if (!*entry) return true;
    const fdps_dialogue_ref ref = {.entry = entry, .fragment = fragment, .values = *values};
    fdps_text_dialogue dialogue = {0};
    const bool ok = read_install_dialogue(&dialogue, &scene->field, scene->session, &ref);
    fdps_text_close_dialogue(&dialogue);
    return ok;
}

static bool check_campaign_presentation(campaign_stage_check *scene, const fdps_battle_config *cue) {
    return check_campaign_saf(scene, cue->animation) &&
           check_campaign_dialogue(scene, cue->dialogue, cue->fragment, &cue->values);
}

static bool check_campaign_flow(const fdps_event_flow *flow, const fdps_saved_cell *cell, void *userdata) {
    campaign_stage_check *scene = userdata;
    fdps_session *session = scene->session;
    if (cell && !fdps_session_contains_cell(session, *cell))
        return SDL_SetError("Event cell (%u,%u) is outside the playable map", (unsigned)cell->x, (unsigned)cell->y);
    bool reachable[SDL_arraysize(flow->steps)] = {[1] = true};
    bool ok = true;
    /* 步骤只向编号更大的节点转移，一次顺序扫描可覆盖全部分支。 */
    for (unsigned step = 1; ok && step < SDL_arraysize(flow->steps); ++step) {
        if (!reachable[step]) continue;
        fdps_battle_config cue;
        ok = fdps_event_cue_read(&cue, scene->check->campaign, flow, (uint8_t)step) &&
             check_campaign_presentation(scene, &cue);
        if (ok && cue.award_item) {
            bool awarded;
            ok = fdps_session_award_item(session, cue.unit_index, cue.awarded_item, false, &awarded);
        } else if (ok && (cue.unit_damage || cue.check_unit_alive)) {
            bool alive;
            ok = fdps_session_unit_alive(session, cue.unit_index, &alive);
        } else if (ok && cue.destination.ending) {
            ok = check_campaign_ending(session->disc, cue.destination.ending);
            if (ok) printf("stage=%u disc=CD%d step=%u ending=%s\n", (unsigned)session->active.snapshot.header.stage,
                           session->disc->active, step, cue.destination.ending->name);
        } else if (ok && cue.destination.next_save[0]) {
            ok = check_campaign_stage(scene->check, session, cue.destination.next_save, scene->carry_party);
        }
        fdps_battle_config_close(&cue);
        const fdps_event_links links = flow->steps[step];
        reachable[links.next] = true;
        reachable[links.skip] = true;
        reachable[links.otherwise] = true;
    }
    return ok;
}

static bool check_campaign_track(const fdps_disc *disc, int track) {
    if (track < 2) return true;
    char *path = fdps_disc_track_path(disc, (unsigned)track);
    const bool ok = fd_cdda_vorbis_probe(path);
    SDL_free(path);
    return ok || SDL_SetError("CD%d track%02d.ogg missing or invalid", disc->active, track);
}

static bool check_campaign_stage_cues(campaign_stage_check *scene, const fdps_battle_config *battle) {
    const fdps_campaign_config *campaign = scene->check->campaign;
    const fdps_session *session = scene->session;
    const unsigned stage = session->active.snapshot.header.stage;
    if (!open_install_archive(&scene->misc, session->disc, "MISC.VFS") ||
        (fdps_vfs_find(&scene->misc.entries, round_clips[FIELD_PLAYER_SAF]) &&
         !check_campaign_saf(scene, round_clips[FIELD_PLAYER_SAF])))
        return false;
    if (!check_campaign_track(session->disc, battle->track) || !check_campaign_track(session->disc, battle->enemy_track) ||
        !check_campaign_presentation(scene, battle) ||
        !check_campaign_dialogue(scene, battle->tavern_dialogue, battle->tavern_fragment, &battle->values))
        return false;
    for (unsigned i = 0; i < FDPS_BATTLE_SPELL_SLOTS; ++i)
        if (!check_campaign_saf(scene, battle->spells[i].animation)) return false;
    fdps_battle_config outro;
    const bool ok = fdps_campaign_battle_read(&outro, campaign, stage, 0, true) &&
                    check_campaign_presentation(scene, &outro);
    fdps_battle_config_close(&outro);
    return ok && fdps_campaign_field_flows(campaign->source, stage, check_campaign_flow, scene);
}

static bool prepare_campaign_stage(fdps_session *session, const fdps_session *parent, const char *path, bool carry) {
    if (parent) {
        fdps_active_snapshot next;
        if (!fdps_session_load_next(parent, path, carry, &next) || !fdps_session_begin_active(session, &next))
            return false;
    } else if (!fdps_session_begin_load(session, path, 0)) return false;
    return fdps_session_commit(session, NULL, NULL) == FDPS_DISC_OK;
}

static bool check_campaign_save_path(campaign_check *check, const fdps_disc *disc) {
    const char *output = fdps_save_path(check->paths);
    const char *read_only[] = {disc->roots[1], disc->roots[2]};
    const fd2_output_policy policy = fd_game_output_policy(&fdps_game_profile, disc->roots[0],
                                                           read_only, SDL_arraysize(read_only));
    if (fdps_campaign_can_save(check->campaign, output) && fd2_can_replace_file_with_policy(output, &policy))
        return true;
    SDL_strlcpy(check->failed_path, output, sizeof(check->failed_path));
    return false;
}

static bool check_campaign_stage(campaign_check *check, const fdps_session *parent, const char *path, bool carry) {
    /* 每个待查关卡保留自己的盘号及快照，供其余出边继续读取。 */
    struct { fdps_disc disc; fdps_session session; fdps_battle_config battle; } *scene = SDL_calloc(1, sizeof(*scene));
    if (!scene) return SDL_OutOfMemory();
    fdps_disc *disc = &scene->disc;
    fdps_session *session = &scene->session;
    fdps_battle_config *battle = &scene->battle;
    session->disc = disc;
    const fdps_paths *paths = check->paths;
    bool ok = fdps_disc_init(disc, paths->game_dir, paths->cd1_dir, paths->cd2_dir) == 0;
    if (!ok) SDL_SetError("Cannot read campaign paths");
    if (ok && !parent) ok = check_campaign_save_path(check, disc);
    if (ok) ok = prepare_campaign_stage(session, parent, path, carry);
    if (ok) {
        const unsigned stage = session->active.snapshot.header.stage;
        if (stage >= FDPS_CAMPAIGN_STAGE_COUNT) {
            ok = SDL_SetError("Campaign stage %u is out of range", stage);
        } else {
            bool missing;
            char *resolved = fd2_resolved_path(path, &missing);
            const char *known = check->stage_paths[stage];
            if (!resolved) ok = SDL_SetError("Cannot resolve campaign snapshot %s", path);
            else if (check->visiting[stage]) ok = SDL_SetError("Campaign stage %u repeats (cycle)", stage);
            else if (known) {
                if (!fd2_path_within(resolved, known) || !fd2_path_within(known, resolved))
                    ok = SDL_SetError("Campaign stage %u uses different snapshot paths", stage);
            } else {
                check->stage_paths[stage] = resolved;
                resolved = NULL;
                check->visiting[stage] = true;
                ++check->stages;
                ok = read_scene_battle(battle, check->campaign, &session->active, disc, disc->active);
                campaign_stage_check cues = {.check = check, .session = session, .carry_party = battle->carry_party};
                if (ok) ok = check_campaign_stage_cues(&cues, battle);
                const fdps_stage_destination *destination = &battle->destination;
                if (ok && (battle->victory_routes || destination->next_save[0]))
                    printf("stage=%u disc=CD%d\n", stage, disc->active);
                fdps_event_flow victory;
                if (ok)
                    ok = fdps_victory_flow_read(&victory, check->campaign->source, stage, battle->victory_routes) &&
                         (!victory.configured || check_campaign_flow(&victory, NULL, &cues));
                if (!close_install_archive(&cues.misc) && ok) ok = SDL_SetError("Cannot close MISC.VFS");
                if (!close_install_archive(&cues.field) && ok) ok = SDL_SetError("Cannot close FIELD.VFS");
                if (ok && !battle->victory_routes) {
                    if (destination->ending) {
                        ok = check_campaign_ending(disc, destination->ending);
                        if (ok) printf("stage=%u disc=CD%d ending=%s\n", stage, disc->active, destination->ending->name);
                    } else if (destination->next_save[0])
                        ok = check_campaign_stage(check, session, destination->next_save, battle->carry_party);
                    else ok = SDL_SetError("Campaign stage %u requires next_save, ending or route = victory", stage);
                }
                check->visiting[stage] = false;
            }
            free(resolved);
        }
    }
    if (!ok && !check->failed_path[0]) SDL_strlcpy(check->failed_path, path, sizeof(check->failed_path));
    fdps_battle_config_close(battle);
    fdps_session_close(session);
    fdps_disc_close(disc);
    SDL_free(scene);
    return ok;
}

static int check_campaign(const fd_config_file *config, const char *game_dir) {
    fdps_paths paths;
    if (config->unreadable || !read_media_paths(&paths, config, game_dir)) {
        fputs("Cannot read campaign paths\n", stderr);
        return 1;
    }
    fdps_campaign_config campaign;
    campaign_check check = {.paths = &paths, .campaign = &campaign};
    bool ok = fdps_campaign_open(&campaign, config->source, config->path);
    if (ok && !campaign.start_save[0]) ok = SDL_SetError("Campaign has no start_save");
    if (ok) ok = check_campaign_stage(&check, NULL, campaign.start_save, false);
    if (ok) printf("campaign stages=%u\n", check.stages);
    else if (check.failed_path[0]) fprintf(stderr, "%s: %s\n", check.failed_path, SDL_GetError());
    else fprintf(stderr, "%s\n", SDL_GetError());
    for (unsigned stage = 0; stage < FDPS_CAMPAIGN_STAGE_COUNT; ++stage) free(check.stage_paths[stage]);
    fdps_campaign_close(&campaign);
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
    fdps_campaign_config campaign;
    fd2_replace_result result = FD2_REPLACE_FAILED;
    if (fdps_campaign_open(&campaign, config->source, config->path) && fdps_campaign_can_save(&campaign, output))
        result = base ? (fdps_save_merge(base, source, entry, output, &policy) ? FD2_REPLACE_OK : FD2_REPLACE_FAILED)
                      : update_save_from_file(source, entry, output, &policy);
    fdps_campaign_close(&campaign);
    fdps_disc_close(&disc);
    if (result == FD2_REPLACE_FAILED) {
        fprintf(stderr, "%s\n", SDL_GetError());
        return 1;
    }
    printf("%s save %s\n", base ? "Created" : "Updated", output);
    if (result == FD2_REPLACE_UNSYNCED) fputs("Save written, but directory sync failed\n", stderr);
    return 0;
}

int fdps_run(int argc, char **argv, const fdps_battle_rules *rules) {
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
                                "       fdpssdl [--config FILE] --check-campaign [GAME_DIR_OR_ZIP]\n"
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
    } else if (argc >= 2 && !SDL_strcmp(argv[1], "--check-campaign")) {
        if (config.setup || argc > 3 || (argc == 3 && (!*argv[2] || argv[2][0] == '-')))
            fprintf(stderr, "%s\n", usage);
        else result = check_campaign(&config, argc == 3 ? argv[2] : NULL);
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
        else result = run_desktop_app(&config, argc == 3 ? argv[2] : NULL, DESKTOP_MENU, true, 0, rules);
    } else if (argc >= 2 && !SDL_strcmp(argv[1], "--insert-disc")) {
        const int disc = argc >= 3 && (argv[2][0] == '1' || argv[2][0] == '2') && !argv[2][1] ? argv[2][0] - '0' : 0;
        if (config.setup || !disc || argc > 4 || (argc == 4 && argv[3][0] == '-')) fprintf(stderr, "%s\n", usage);
        else result = run_desktop_app(&config, argc == 4 ? argv[3] : NULL, DESKTOP_MENU, false, disc, rules);
    } else {
        bool cd_preview = argc >= 2 && !SDL_strcmp(argv[1], "--cd-audio");
        int position = cd_preview ? 2 : 1;
        if ((cd_preview && config.setup) || argc > position + 1 || (argc > position && argv[position][0] == '-'))
            fprintf(stderr, "%s\n", usage);
        else result = run_desktop_app(&config, argc > position ? argv[position] : NULL,
                                      cd_preview ? DESKTOP_CD_PREVIEW : DESKTOP_MENU,
                                      false, 0, rules);
    }
    fd_config_file_close(&config);
    /* 播放时钟跨窗口推进，在进程退出时封口。 */
    (void)fd2_bios_clock_close();
    SDL_Quit();
    return result;
}
