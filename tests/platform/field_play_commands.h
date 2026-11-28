static int tap_many(InputTarget *display, KeySym symbol, size_t count,
                    unsigned long delay_us) {
    for (size_t i = 0; i < count; i++) {
        if (tap(display, symbol, delay_us) != 0) return -1;
    }
    return 0;
}

static int finish_wait(InputTarget *display, int nonzero_down) {
    if (tap(display, XK_Return, 350000) != 0) return -1;
    if (nonzero_down && tap(display, XK_Down, 180000) != 0) return -1;
    if (tap(display, XK_Return, nonzero_down ? 850000 : 500000) != 0 ||
        tap(display, XK_Down, 250000) != 0 ||
        tap(display, XK_Return, 650000) != 0)
        return -1;
    return 0;
}

static int drive_wait_round(InputTarget *display, int already_focused) {
    /* Z 先按 actor 表聚焦 unit 0；(7,20) → (7,21) 非零移动后 wait。 */
    if ((!already_focused && tap(display, XK_z, 250000) != 0) ||
        finish_wait(display, 1) != 0 ||
        tap(display, XK_Return, 700000) != 0 ||
        tap(display, XK_Return, 700000) != 0)
        return -1;

    /* focus-cycle 会跳过 acted 单位，依次聚焦其余三名玩家。 */
    if (tap(display, XK_z, 250000) != 0 ||
        finish_wait(display, 0) != 0 ||
        tap(display, XK_z, 250000) != 0 ||
        finish_wait(display, 0) != 0 ||
        tap(display, XK_z, 250000) != 0 ||
        finish_wait(display, 0) != 0)
        return -1;
    return 0;
}

static int drive_attack(InputTarget *display, int already_focused) {
    /* Z 连按三次聚焦 unit 2；从 (8,22) 移到 (5,22)，攻击 (3,22)。 */
    if ((!already_focused && tap_many(display, XK_z, 3, 180000) != 0) ||
        tap(display, XK_Return, 250000) != 0 ||
        tap_many(display, XK_Left, 3, 160000) != 0 ||
        tap(display, XK_Return, 1000000) != 0 ||
        tap(display, XK_Up, 250000) != 0 ||
        tap(display, XK_Return, 350000) != 0 ||
        tap_many(display, XK_Left, 2, 180000) != 0 ||
        tap(display, XK_Return, 1200000) != 0)
        return -1;

    /* 攻击后回到攻击者格再次确认，只能触发 acted gate／详情。 */
    if (tap_many(display, XK_Right, 2, 180000) != 0 ||
        tap(display, XK_Return, 900000) != 0)
        return -1;
    return 0;
}
