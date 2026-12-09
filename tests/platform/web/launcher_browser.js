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
    if (errors.length) throw Error(errors.join("\n"));
    return "Directory and ZIP pickers, replacement, persistence, storage failure, settings, tab locking and game input passed.";
}
