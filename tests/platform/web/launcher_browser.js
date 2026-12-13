async page => {
    const errors = [];
    page.on("pageerror", error => errors.push(error.message));
    async function expectStatus(tab, message) {
        await tab.waitForFunction(text => document.querySelector("#status").textContent.includes(text), message);
    }
    async function expectSavedBytes(prefix) {
        const stored = await page.evaluate(async names => {
            const {restoreGameData} = await import("./game-data.mjs");
            const {files} = await restoreGameData(names);
            return new TextDecoder().decode(files.get("ANI.DAT").subarray(0, 6));
        }, REQUIRED_NAMES);
        if (stored !== prefix) throw Error("Wrong animation data in IndexedDB");
    }
    async function choose(tab, kind, file) {
        await tab.locator(`#choose-${kind}`).waitFor({state: "visible"});
        // CLI 会在系统选择器打开时中断脚本。验证按钮连接后向对应控件提供选择结果。
        const opened = await tab.evaluate(kind => {
            let selected = false;
            const input = document.querySelector(`#game-${kind}`);
            if (kind === "directory" && !input.webkitdirectory) return false;
            input.addEventListener("click", event => {
                selected = true;
                event.preventDefault();
            }, {once: true});
            document.querySelector(`#choose-${kind}`).click();
            return selected;
        }, kind);
        if (!opened) throw Error(`${kind} button did not open the matching picker`);
        if (file !== undefined) await tab.locator(`#game-${kind}`).setInputFiles(file);
    }
    async function openSettings() {
        await page.locator("#settings").click();
        await page.waitForFunction(() => !canvas.hidden && canvas.width === 800 && canvas.height === 540);
    }
    async function clickCanvas(x, y) {
        const box = await page.locator("#canvas").boundingBox();
        await page.mouse.click(box.x + box.width * x / 800, box.y + box.height * y / 540);
    }
    await expectStatus(page, "请选择游戏数据");
    await page.evaluate(names => new Promise((resolve, reject) => {
        const request = indexedDB.open("fd2sdl-game-data", 1);
        request.onerror = () => reject(request.error);
        request.onsuccess = () => {
            const db = request.result;
            const tx = db.transaction("uploads", "readwrite");
            const bytes = new TextEncoder().encode("legacy");
            tx.objectStore("uploads").put({name: "旧版目录", files: new Map(names.map(key => [key, bytes]))}, "current");
            tx.oncomplete = () => { db.close(); resolve(); };
            tx.onabort = () => { db.close(); reject(tx.error); };
        };
    }), REQUIRED_NAMES);
    await page.reload();
    await expectStatus(page, "已读取游戏数据：旧版目录");
    await expectSavedBytes("legacy");
    await choose(page, "zip", PROBE_ZIP_PATH);
    await expectStatus(page, "已保存游戏数据");
    const first = await page.locator("#status").textContent();
    await page.reload();
    await expectStatus(page, first.replace("已保存", "已读取"));
    await expectSavedBytes("sample");
    await choose(page, "zip", {name: "broken.zip", mimeType: "application/zip", buffer: Buffer.from("bad")});
    await expectStatus(page, "仍可使用上次导入");
    if (await page.locator("#start").isDisabled()) throw Error("Replacement disabled the current game data");
    await page.reload();
    await expectStatus(page, first.replace("已保存", "已读取"));
    await choose(page, "zip", GAME_ZIP_PATH);
    await expectStatus(page, "已保存游戏数据");
    const archive = await page.locator("#status").textContent();
    if (archive === first) throw Error("Replacement did not change the saved upload");
    await page.route("**/zip-core.min.js", route => route.abort());
    await page.reload();
    await expectStatus(page, archive.replace("已保存", "已读取"));
    await expectSavedBytes("LLLLLL");
    await choose(page, "zip", PROBE_ZIP_PATH);
    await expectStatus(page, "ZIP 读取器加载失败");
    await choose(page, "directory", GAME_DIRECTORY_PATH);
    await expectStatus(page, "已保存游戏数据：原版资料");
    const replacement = "已读取游戏数据：原版资料";
    await page.reload();
    await expectStatus(page, replacement);
    await choose(page, "directory");
    await expectStatus(page, replacement);
    await choose(page, "directory", INCOMPLETE_DIRECTORY_PATH);
    await expectStatus(page, "缺少必需文件");
    if (await page.locator("#start").isDisabled()) throw Error("Incomplete directory disabled the saved game data");
    await expectSavedBytes("LLLLLL");

    await openSettings();
    await page.locator("#canvas").screenshot({path: SCREENSHOT_PATH});
    await clickCanvas(70, 188);
    await clickCanvas(724, 145);
    const other = await page.context().newPage();
    try {
        await other.goto(page.url());
        await expectStatus(other, replacement);
        await other.locator("#start").click();
        await other.waitForFunction(() => document.querySelector("#status").textContent.includes("另一页面"));
    } finally {
        await other.close();
    }
    await clickCanvas(292, 507);
    await page.locator("#reload").waitFor({state: "visible"});
    const contents = await page.evaluate(() => new Promise((resolve, reject) => {
        const request = indexedDB.open("/fd2sdl-save");
        request.onerror = () => reject(request.error);
        request.onsuccess = () => {
            const db = request.result;
            const tx = db.transaction("FILE_DATA");
            const file = tx.objectStore("FILE_DATA").get("/fd2sdl-save/fd2sdl.cfg");
            file.onsuccess = () => resolve(new TextDecoder().decode(file.result?.contents));
            file.onerror = () => reject(file.error);
            tx.oncomplete = () => db.close();
        };
    }));
    if (!/^volume\s*=\s*99\s*$/m.test(contents)) throw Error("Saved settings missing from IndexedDB");
    await page.locator("#reload").click();
    await expectStatus(page, replacement);
    await openSettings();
    const ready = page.waitForEvent("console", message => message.text().startsWith("ANI.DAT:"));
    await clickCanvas(105, 507);
    await ready;
    await page.waitForFunction(() => !canvas.hidden && canvas.width === 960 && canvas.height === 600);
    await page.keyboard.press("Pause");
    await page.waitForFunction(() => document.querySelector("#status").textContent.includes("游戏已结束"));
    const temporary = await page.context().newPage();
    try {
        await temporary.addInitScript(() => {
            Object.defineProperty(navigator, "locks", {value: undefined});
            const put = IDBObjectStore.prototype.put;
            IDBObjectStore.prototype.put = function (...args) {
                const request = put.apply(this, args);
                if (this.name === "uploads") {
                    // 单个 put 已写入；整个事务随后回滚。
                    request.addEventListener("success", () => this.transaction.abort());
                }
                return request;
            };
        });
        await temporary.goto(page.url());
        await expectStatus(temporary, replacement);
        await choose(temporary, "zip", PROBE_ZIP_PATH);
        await expectStatus(temporary, "浏览器未能保存");
        await temporary.locator("#settings").click();
        await temporary.locator("#save-warning").waitFor({state: "visible"});
        await temporary.waitForFunction(() => !canvas.hidden && canvas.width === 800);
        await temporary.keyboard.press("Escape");
        await temporary.locator("#reload").waitFor({state: "visible"});
    } finally {
        await temporary.close();
    }
    await page.reload();
    await expectStatus(page, replacement);
    await expectSavedBytes("LLLLLL");
    const active = ACTIVE_SAVE_CHECK;
    if (active) {
        const canvas = page.locator("#canvas");
        const capture = name => canvas.screenshot({path: `${active.output}/${name}.png`});
        async function savedHash(url = null) {
            return page.evaluate(async url => {
                const root = "/fd2sdl-save";
                const seed = url ? new Uint8Array(await (await fetch(url)).arrayBuffer()) : null;
                const contents = await new Promise((resolve, reject) => {
                    const request = indexedDB.open(root);
                    request.onerror = () => reject(request.error);
                    request.onsuccess = () => {
                        const db = request.result;
                        const tx = db.transaction("FILE_DATA", seed ? "readwrite" : "readonly");
                        db.close();
                        const store = tx.objectStore("FILE_DATA");
                        const key = root + "/FD2.SAV";
                        // 只在启动前新增初档。刷新后只能读游戏自己写出的档。
                        if (seed) store.add({contents: seed, mode: 0o100644, timestamp: new Date()}, key);
                        const file = store.get(key);
                        tx.oncomplete = () => resolve(file.result?.contents);
                        tx.onabort = () => reject(tx.error);
                    };
                });
                if (!contents) throw Error("Missing active save in IndexedDB");
                const bytes = await crypto.subtle.digest("SHA-256", contents);
                return Array.from(new Uint8Array(bytes), b => b.toString(16).padStart(2, "0")).join("");
            }, url);
        }
        async function reachTitle(attempt) {
            await page.waitForFunction(() => !canvas.hidden && canvas.width === 960 && canvas.height === 600);
            await page.locator("#save-warning").waitFor({state: "hidden"});
            await canvas.focus();
            const deadline = Date.now() + 40000;
            let nextSkip = Date.now() + 1000;
            while (Date.now() < deadline) {
                // 读 Playwright 实际截图，按 6 位调色板核对带继续选项的三项标题画面。
                const png = await capture(`active-title-${attempt}`);
                const digest = await page.evaluate(async data => {
                    const png = Uint8Array.from(atob(data), c => c.charCodeAt(0));
                    const image = await createImageBitmap(new Blob([png], {type: "image/png"}));
                    if (image.width !== 960 || image.height !== 600) throw Error("Unexpected FD2 canvas size");
                    const context = new OffscreenCanvas(960, 600).getContext("2d");
                    context.drawImage(image, 0, 0);
                    image.close();
                    const rgba = context.getImageData(0, 0, 960, 600).data;
                    const rgb = new Uint8Array(320 * 200 * 3);
                    // Chromium 的键盘焦点框覆盖四角。角落只取各自 3×3 格最内侧的点，
                    // 其他格仍取中心，全部 64,000 个逻辑像素都参加相同的摘要检查。
                    for (let y = 0, j = 0; y < 200; ++y) {
                        for (let x = 0; x < 320; ++x) {
                            const corner = (x === 0 || x === 319) && (y === 0 || y === 199);
                            const sx = x * 3 + (corner ? (x === 0 ? 2 : 0) : 1);
                            const sy = y * 3 + (corner ? (y === 0 ? 2 : 0) : 1);
                            const i = (sy * 960 + sx) * 4;
                            for (let c = 0; c < 3; ++c) rgb[j++] = rgba[i + c] & 252;
                        }
                    }
                    const bytes = await crypto.subtle.digest("SHA-256", rgb);
                    return Array.from(new Uint8Array(bytes), b => b.toString(16).padStart(2, "0")).join("");
                }, png.toString("base64"));
                if (digest === active.titleSHA256) return;
                if (Date.now() >= nextSkip) {
                    await page.keyboard.press("Escape", {delay: 40});
                    nextSkip = Date.now() + 2000;
                }
                await page.waitForTimeout(200);
            }
            throw Error("Did not reach the FD2 title with a continue option");
        }
        const fixtureURL = "/fd2-test-fixture.sav";
        await page.route(`**${fixtureURL}`, route => route.fulfill({path: active.fixture}));
        let prior = await savedHash(fixtureURL);
        await page.unroute(`**${fixtureURL}`);
        if (prior !== active.fixtureSHA256) throw Error("Wrong FD2 fixture");
        const activeSaveSHA256 = [];
        const logs = [];
        page.on("console", message => logs.push(message.text()));
        const press = async key => {
            await page.keyboard.press(key, {delay: 40});
            await page.waitForTimeout(350);
        };
        for (const [index, expected] of active.savedSHA256.entries()) {
            const attempt = index + 1;
            if (index) {
                await page.reload();
                await expectStatus(page, replacement);
                if (await savedHash() !== prior) throw Error("Save lost on reload");
            }
            logs.length = 0;
            await page.locator("#start").click();
            await reachTitle(attempt);
            await press("ArrowUp");
            await Promise.all([
                page.waitForEvent("console", {predicate: message =>
                    message.text().startsWith("field input ready: stage=0 turn=1 phase=2"), timeout: 45000}),
                press("Enter")
            ]);
            const restored = logs.find(text => text.startsWith("field play:"));
            if (!restored?.includes(`camera=(0,13), cursor=(${6-index},14), turn=1, phase=2`))
                throw Error(`Wrong field on load: ${restored}`);
            await capture(`active-field-${attempt}`);
            if (!index) {
                const competing = await page.context().newPage();
                try {
                    await competing.goto(page.url());
                    await expectStatus(competing, replacement);
                    await competing.locator("#start").click();
                    await expectStatus(competing, "另一页面");
                } finally {
                    await competing.close();
                }
                await canvas.focus();
            }
            for (const key of ["ArrowLeft", "Enter", "ArrowUp", "Enter", "ArrowLeft", "Enter"]) await press(key);
            await capture(`active-confirm-${attempt}`);
            if (await savedHash() !== prior) throw Error("Save changed before confirmation");
            await press("Enter");
            let actual;
            const deadline = Date.now() + 8000;
            do {
                actual = await savedHash();
                if (actual !== prior) break;
                await page.waitForTimeout(100);
            } while (Date.now() < deadline);
            await capture(`active-saved-${attempt}`);
            if (actual !== expected) throw Error(`Save ${attempt} SHA-256 ${actual}, expected ${expected}`);
            activeSaveSHA256.push(actual);
            prior = actual;
        }
        if (errors.length) throw Error(errors.join("\n"));
        return {activeSaveSHA256, contended: true, reloaded: true, persistedVolume: 99};
    }
    if (errors.length) throw Error(errors.join("\n"));
    return "Directory and ZIP pickers, replacement, persistence, storage failure, settings, tab locking and game input passed.";
}
