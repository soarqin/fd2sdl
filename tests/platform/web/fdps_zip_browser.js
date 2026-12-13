async page => {
    const errors = [];
    page.on("pageerror", error => errors.push(error.message));
    const status = page.locator("#status");
    const start = page.locator("#start");
    const canvas = page.locator("#canvas");
    async function openSettings() {
        await page.locator("#settings").click();
        await page.waitForFunction(() => /启动设置|啟動設定/.test(document.title) &&
            !document.querySelector("#canvas").hidden);
        await page.waitForFunction(() => document.querySelector("#save-warning").hidden);
    }
    async function clickSettings(x, y) {
        const box = await canvas.boundingBox();
        await page.mouse.click(box.x + box.width * x / 800, box.y + box.height * y / 540);
    }
    async function persistedFile(filename, seedURL = null) {
        return page.evaluate(async ({filename, seedURL}) => {
            const name = "/fdpssdl-save";
            const databases = await indexedDB.databases();
            if (!databases.some(database => database.name === name) ||
                databases.some(database => database.name === "/fd2sdl-save")) {
                throw Error("Unexpected game save database");
            }
            let seed;
            if (seedURL) {
                const response = await fetch(seedURL);
                if (!response.ok) throw Error("Could not read the isolated save fixture");
                seed = new Uint8Array(await response.arrayBuffer());
            }
            const {contents, keys} = await new Promise((resolve, reject) => {
                const open = indexedDB.open(name);
                open.onerror = () => reject(open.error);
                open.onsuccess = () => {
                    const db = open.result;
                    const tx = db.transaction("FILE_DATA", seed ? "readwrite" : "readonly");
                    const store = tx.objectStore("FILE_DATA");
                    const path = `${name}/${filename}`;
                    if (seed) store.add({contents: seed, mode: 0o100644, timestamp: new Date()}, path);
                    const file = store.get(path);
                    const keys = store.getAllKeys();
                    tx.oncomplete = () => {
                        db.close();
                        resolve({contents: file.result?.contents, keys: keys.result});
                    };
                    tx.onabort = () => {
                        db.close();
                        reject(tx.error);
                    };
                };
            });
            if (filename.endsWith(".cfg")) return {text: new TextDecoder().decode(contents), keys};
            if (!contents) return null;
            const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", contents));
            return Array.from(digest, byte => byte.toString(16).padStart(2, "0")).join("");
        }, {filename, seedURL});
    }
    async function lowerAndSaveVolume(expected) {
        await openSettings();
        await clickSettings(70, 188);
        await clickSettings(724, 145);
        await clickSettings(292, 507);
        await page.locator("#reload").waitFor({state: "visible"});
        const saved = await persistedFile("fdpssdl.cfg");
        if (!new RegExp(`^volume\\s*=\\s*${expected}\\s*$`, "m").test(saved.text) ||
            saved.keys.some(key => /\.sav$/i.test(key))) {
            throw Error(`Unexpected saved audio volume or save files: ${JSON.stringify(saved)}`);
        }
    }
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
    const restoredStatus = (await status.textContent()).replace("已保存游戏数据", "已读取游戏数据");
    await page.locator("#game-zip").setInputFiles({
        name: "broken.zip",
        mimeType: "application/zip",
        buffer: Buffer.from("Invalid ZIP"),
    });
    await page.waitForFunction(() => document.querySelector("#status").textContent.includes("仍可使用上次导入的游戏数据"));
    if (!(await start.isEnabled())) throw Error("Rejected replacement disabled the previous ZIP");
    await start.click();
    await reachTitle();
    await page.waitForFunction(() => document.querySelector("#save-warning").hidden);
    const reopened = await page.context().newPage();
    try {
        await reopened.goto(page.url());
        await reopened.waitForFunction(expected => document.querySelector("#status").textContent === expected,
            restoredStatus, {timeout: 90000});
        await reopened.locator("#start").click();
        await reopened.waitForFunction(() => document.querySelector("#status").textContent.includes("另一页面正在使用存档"));
        if (!(await reopened.locator("#canvas").isHidden())) throw Error("Conflicting tab entered the game");
    } finally {
        await reopened.close();
    }
    await page.reload();
    await page.waitForFunction(expected => document.querySelector("#status").textContent === expected,
        restoredStatus, {timeout: 90000});
    for (const volume of [99, 98]) {
        await lowerAndSaveVolume(volume);
        await page.locator("#reload").click();
        await page.waitForFunction(expected => document.querySelector("#status").textContent === expected,
            restoredStatus, {timeout: 90000});
    }
    await openSettings();
    await page.keyboard.press("Tab");
    await page.keyboard.press("Tab");
    await page.keyboard.press("Enter");
    await reachTitle();
    await page.waitForFunction(() => document.querySelector("#save-warning").hidden);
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
    const prologue = PROLOGUE_DIRECTORY;
    if (prologue) {
        await canvas.focus();
        await page.keyboard.press("Enter");
        await canvas.evaluate(element => element.blur());
        for (let frame = 0; frame < 48; frame++) {
            await canvas.screenshot({path: `${prologue}/frame-${String(frame).padStart(2, "0")}.png`});
            await page.waitForTimeout(150);
        }
        if (errors.length) throw Error(errors.join("\n"));
    }
    const activeSave = ACTIVE_SAVE_CHECK;
    let activeSaveSHA256 = null;
    if (activeSave) {
        async function restoreLauncher() {
            await page.reload();
            await page.waitForFunction(expected => document.querySelector("#status").textContent === expected,
                restoredStatus, {timeout: 90000});
        }
        async function press(key) {
            await page.keyboard.press(key, {delay: 30});
            await page.waitForTimeout(450);
        }
        await restoreLauncher();
        const fixtureURL = "/fdps-test-fixture.sav";
        await page.route(`**${fixtureURL}`, route => route.fulfill({path: activeSave.fixture}));
        const fixtureHash = await persistedFile("FDE.SAV", fixtureURL);
        await page.unroute(`**${fixtureURL}`);
        if (fixtureHash !== activeSave.fixtureSHA256) throw Error("Save fixture SHA-256 mismatch");

        activeSaveSHA256 = [];
        let prior = fixtureHash;
        for (const expected of activeSave.savedSHA256) {
            await start.click();
            await reachTitle();
            await page.waitForTimeout(800);
            await canvas.focus();
            for (const key of ["ArrowDown", "ArrowDown", "Enter"]) await press(key);
            await page.waitForFunction(() => /FDPS-SDL (战场|戰場)/.test(document.title));
            await page.waitForFunction(() => document.querySelector("#save-warning").hidden);
            await page.waitForTimeout(6500); // 战场标题先于回合演出和输入恢复。
            const attempt = activeSaveSHA256.length + 1;
            await canvas.evaluate(element => element.blur());
            await canvas.screenshot({path: `${activeSave.output}/active-field-${attempt}.png`});
            await canvas.focus();
            for (const key of [activeSave.cursorKey, "Enter", "Enter", "ArrowLeft", "Enter"]) await press(key);
            await canvas.screenshot({path: `${activeSave.output}/active-save-confirm-${attempt}.png`});
            if (await persistedFile("FDE.SAV") !== prior) throw Error(`Battle save ${attempt} changed before confirmation`);
            await press("Enter");
            let actual;
            const deadline = Date.now() + 8000;
            do {
                actual = await persistedFile("FDE.SAV");
                if (actual === expected) break;
                await page.waitForTimeout(100);
            } while (Date.now() < deadline);
            if (actual !== expected) {
                await canvas.screenshot({path: `${activeSave.output}/active-save-failed-${attempt}.png`});
                throw Error(`Battle save ${attempt} SHA-256 ${actual}, expected ${expected}`);
            }
            activeSaveSHA256.push(actual);
            prior = actual;
            if (activeSaveSHA256.length < activeSave.savedSHA256.length) await restoreLauncher();
        }
        if (errors.length) throw Error(errors.join("\n"));
    }
    return {...state, rejectedReplacement: true, restoredInNewTab: true,
        saveLockEnforced: true, saveLockReacquired: true, persistedVolume: 98, activeSaveSHA256};
}
