async page => {
    const errors = [];
    page.on("pageerror", error => errors.push(error.message));
    async function reachTitle() {
        await page.waitForFunction(() => !document.querySelector("#canvas").hidden &&
            /FDPS|風之紋章|风之纹章/i.test(document.title));
        for (let i = 0; i < 16 && (await page.title()) !== "FDPS-SDL"; i++) {
            await page.keyboard.press("Escape");
            await page.waitForTimeout(350);
        }
        await page.waitForFunction(() => document.title === "FDPS-SDL" && !document.querySelector("#canvas").hidden);
    }
    await page.waitForFunction(() => !document.querySelector("#choose-zip").disabled);
    await page.locator("#game-zip").setInputFiles(GAME_ZIP_PATH);
    await page.waitForFunction(() => document.querySelector("#status").textContent.includes("已保存游戏数据"),
        null, {timeout: 120000});
    await page.locator("#start").click();
    await reachTitle();
    await page.reload();
    await page.waitForFunction(() => document.querySelector("#status").textContent.includes("已读取游戏数据"),
        null, {timeout: 90000});
    await page.locator("#settings").click();
    await page.waitForFunction(() => /启动设置|啟動設定/.test(document.title) && !document.querySelector("#canvas").hidden);
    await page.keyboard.press("Tab");
    await page.keyboard.press("Tab");
    await page.keyboard.press("Enter");
    await reachTitle();
    await page.waitForTimeout(800); // 标题淡入完成后采集。
    const state = await page.evaluate(() => {
        const canvas = document.querySelector("#canvas");
        return {
            title: document.title, status: document.querySelector("#status").textContent,
            visible: !canvas.hidden,
            size: [canvas.width, canvas.height]
        };
    });
    if (errors.length || !state.visible || state.status.includes("失败") || state.size[0] <= 1)
        throw Error(JSON.stringify({errors, state}));
    await page.locator("#canvas").evaluate(canvas => canvas.blur());
    await page.locator("#canvas").screenshot({path: SCREENSHOT_PATH});
    return state;
}
