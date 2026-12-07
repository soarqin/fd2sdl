#ifndef FDPS_BATTLE_CONFIG_H
#define FDPS_BATTLE_CONFIG_H

#include "media.h"
#include "session.h"
#include "text.h"

typedef struct { uint16_t buy, sell; } fdps_shop_offer;
enum { FDPS_BATTLE_SPELL_SLOTS = FDPS_SAVE_SPELL_COUNT };

typedef struct {
    fdps_spell spell;
    char animation[sizeof(((fdps_vfs_entry *)0)->name)];
    bool mp_from_table, hp_from_table, hit_from_table;
} fdps_battle_spell;

typedef struct {
    const fdps_cutscene *ending;
    char next_save[FDPS_PATH_SIZE];
} fdps_stage_destination;

typedef struct {
    int track, enemy_track; /* -1 沿用默认选曲，0 停止背景音乐。 */
    uint16_t strike; /* 0 沿用默认攻击入口。 */
    bool stat_attacks, weapon_effects;
    fdps_status_immunity weapon_immunity;
    uint8_t experience;
    fdps_spell spell;
    fdps_battle_spell spells[FDPS_BATTLE_SPELL_SLOTS];
    unsigned spell_count;
    bool learned_spell_source;
    fdps_item_action heal_item, give_item, equip_item, discard_item;
    fdps_shop_offer shop[FDPS_ITEM_COUNT];
    unsigned shop_count;
    fdps_recovery_service heal_service;
    fdps_promotion_service promotion;
    char tavern_dialogue[sizeof(((fdps_vfs_entry *)0)->name)];
    size_t tavern_fragment;
    fdps_enemy_mode enemy;
    fdps_victory_condition victory;
    fdps_stage_destination destination;
    int32_t funds_delta;
    uint16_t unit_damage;
    uint8_t unit_index, awarded_item;
    bool check_unit_alive, award_item, carry_party, victory_routes;
    char animation[sizeof(((fdps_vfs_entry *)0)->name)]; /* 施法、过关或剧情演出。 */
    char dialogue[sizeof(((fdps_vfs_entry *)0)->name)];
    size_t fragment;
    fdps_text_values values;
    uint16_t digits[11];
    fdps_text_speaker_binding *speakers;
} fdps_battle_config;

typedef struct { uint8_t next, skip, otherwise; } fdps_event_links;

typedef struct {
    fdps_event_links steps[UINT8_MAX + 1];
    char prefix[32];
    bool configured;
} fdps_event_flow;

/* 读取当前关卡的 battle 或 outro 小节。对白值借用 config 中的字模和说话单位映射。 */
bool fdps_battle_config_read(fdps_battle_config *config, const char *source, unsigned stage,
                             unsigned last_track, bool outro);
/* 按编号装载表内法术参数。所有引用核验成功后才更新配置。 */
bool fdps_battle_config_bind_spell_parameters(fdps_battle_config *config, const fdps_disc *disc);
void fdps_battle_config_close(fdps_battle_config *config);

typedef struct {
    const char *source;
    char *preset_path, *preset_source;
    char start_save[FDPS_PATH_SIZE];
} fdps_campaign_config;

/* source 在使用期间保持有效。指定 preset 时，战役规则来自独立文件。 */
bool fdps_campaign_open(fdps_campaign_config *campaign, const char *source, const char *config_path);
void fdps_campaign_close(fdps_campaign_config *campaign);
bool fdps_campaign_battle_read(fdps_battle_config *battle, const fdps_campaign_config *campaign, unsigned stage,
                              unsigned last_track, bool outro);
bool fdps_campaign_can_save(const fdps_campaign_config *campaign, const char *output);

/* 先核对触发点的步骤和分支。具体参数在进入对应步骤时读取。 */
bool fdps_round_flow_read(fdps_event_flow *flow, const char *source, unsigned stage, unsigned turn);
bool fdps_cell_flow_read(fdps_event_flow *flow, const char *source, unsigned stage, fdps_saved_cell cell);
bool fdps_victory_flow_read(fdps_event_flow *flow, const char *source, unsigned stage, bool routes);
bool fdps_event_cue_read(fdps_battle_config *cue, const fdps_campaign_config *campaign,
                         const fdps_event_flow *flow, uint8_t step);
/* 每个回合及到达格触发点只访问一次。回合事件的 cell 为 NULL。 */
typedef bool (*fdps_field_flow_check)(const fdps_event_flow *flow, const fdps_saved_cell *cell, void *userdata);
bool fdps_campaign_field_flows(const char *source, unsigned stage, fdps_field_flow_check check, void *userdata);

bool fdps_battle_config_attack(const fdps_saved_unit *attacker, fdps_saved_cell landing,
                               const fdps_saved_unit *defender, fdps_attack_damage *damage, void *userdata);

#endif
