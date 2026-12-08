#ifndef FD_OPTIONS_H
#define FD_OPTIONS_H

typedef enum { FD_GROWTH_RANDOM, FD_GROWTH_MAX, FD_GROWTH_MAX_MINUS_ONE, FD_GROWTH_MIN } fd_growth_mode;
enum { FD_FILTER_NEAREST, FD_FILTER_LINEAR, FD_FILTER_AUTO };

/* 两个游戏的通用设置共用键名、范围和界面文案。窗口和缩放的默认值由游戏指定。 */
#define FD_LAUNCHER_OPTIONS \
    INT("launcher", show_on_start, "off", 0, 1, "off|on", 'H', "每次启动时显示设置", "每次啟動時顯示設定")
#define FD_VIDEO_OPTIONS(scale, mode) \
    INT("video", window_scale, scale, 1, 8, NULL, 'H', "窗口倍数", "視窗倍數"), \
    INT("video", fullscreen, "off", 0, 1, "off|desktop", 'H', "桌面全屏", "桌面全螢幕"), \
    INT("video", scale_mode, mode, 0, 2, "integer|letterbox|stretch", 'H', "缩放模式", "縮放模式"), \
    INT("video", filter, "auto", FD_FILTER_NEAREST, FD_FILTER_AUTO, "nearest|linear|auto", 'H', \
        "像素滤镜", "像素濾鏡"), \
    INT("video", aspect_4_3, "off", 0, 1, "off|on", 'H', "校正到 4:3", "校正為 4:3"), \
    STR("video", shader, "", "GLSL 滤镜", "GLSL 濾鏡"), \
    STR("video", renderer, "", "渲染驱动", "繪圖驅動")
#define FD_AUDIO_INPUT_OPTIONS \
    INT("audio", volume, "100", 0, 100, NULL, 'H', "主音量", "主音量"), \
    INT("audio", mute, "off", 0, 1, "off|on", 'H', "静音", "靜音"), \
    STR("audio", device, "", "输出设备", "輸出裝置"), \
    INT("input", gamepad_deadzone, "50", 0, 99, NULL, 'H', "左摇杆死区 (%)", "左搖桿死區 (%)")
#define FD_GROWTH_OPTION \
    INT("rules", level_up_growth, "random", FD_GROWTH_RANDOM, FD_GROWTH_MIN, \
        "random|max|max_minus_one|min", 'R', "升级属性成长", "升級屬性成長")
#define FD_BATTLE_RULE_OPTIONS \
    INT("rules", ai_attack_high_defense, "off", 0, 1, "off|on", 'R', "AI 攻击高防御目标", "AI 攻擊高防禦目標"), \
    INT("rules", disable_rest_healing, "off", 0, 1, "off|on", 'R', "休息不回血", "休息不回血")
#define FD_PACING_OPTIONS \
    INT("pacing", key_repeat_delay_ms, "500", 1, 5000, NULL, 'P', "首次连发等待 (ms)", "首次連發等待 (ms)"), \
    INT("pacing", key_repeat_rate_ms, "33", 1, 1000, NULL, 'P', "连发间隔 (ms)", "連發間隔 (ms)"), \
    INT("pacing", text_speed, "normal", 0, 2, "normal|fast|instant", 'P', "逐字速度", "逐字速度"), \
    INT("pacing", animation_speed, "100", 25, 400, NULL, 'P', "动画速度 (%)", "動畫速度 (%)"), \
    INT("pacing", new_game_battle_effect, "full", 0, 1, "full|short", 'P', "新游戏战斗演出", "新遊戲戰鬥演出"), \
    INT("pacing", new_game_info_board, "on", 0, 1, "off|on", 'P', "新游戏信息板", "新遊戲資訊板")

#endif
