async page => {
    const errors = [];
    page.on("pageerror", error => errors.push(error.message));
    async function selectZip(tab) {
        await tab.locator("#game-zip").setInputFiles(ZIP_PATH);
        await tab.waitForFunction(() => !document.querySelector("#settings").disabled);
    }
    async function openSettings() {
        await selectZip(page);
        await page.locator("#settings").click();
        await page.waitForFunction(() => !canvas.hidden && canvas.width === 800 && canvas.height === 540);
    }
    async function clickCanvas(x, y) {
        const box = await page.locator("#canvas").boundingBox();
        await page.mouse.click(box.x + box.width * x / 800, box.y + box.height * y / 540);
    }
    await openSettings();
    await page.locator("#canvas").screenshot({path: SCREENSHOT_PATH});
    await clickCanvas(70, 188);
    await clickCanvas(724, 145);
    const other = await page.context().newPage();
    try {
        await other.goto(page.url());
        await selectZip(other);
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
    await openSettings();
    const ready = page.waitForEvent("console", message => message.text().startsWith("ANI.DAT:"));
    await clickCanvas(105, 507);
    await ready;
    await page.waitForFunction(() => !canvas.hidden && canvas.width === 960 && canvas.height === 600);
    await page.keyboard.press("Pause");
    await page.waitForFunction(() => document.querySelector("#status").textContent.includes("游戏已结束"));
    const temporary = await page.context().newPage();
    try {
        await temporary.addInitScript(() => Object.defineProperty(navigator, "locks", {value: undefined}));
        await temporary.goto(page.url());
        await selectZip(temporary);
        await temporary.locator("#settings").click();
        await temporary.locator("#save-warning").waitFor({state: "visible"});
        await temporary.waitForFunction(() => !canvas.hidden && canvas.width === 800);
        await temporary.keyboard.press("Escape");
        await temporary.locator("#reload").waitFor({state: "visible"});
    } finally {
        await temporary.close();
    }
    if (errors.length) throw Error(errors.join("\n"));
    return "Saved settings, tab locking and keyboard input after entering the game passed.";
}
