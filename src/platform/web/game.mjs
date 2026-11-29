import { readGameData, rememberGameData, restoreGameData } from "./game-data.mjs";
import { withGameSave } from "./game-save.mjs";

const input = document.querySelector("#game-zip");
const reupload = document.querySelector("#reupload");
const settings = document.querySelector("#settings");
const start = document.querySelector("#start");
const canvas = document.querySelector("#canvas");
const status = document.querySelector("#status");
const reload = document.querySelector("#reload");

async function setupGame() {
    const { default: createGame } = await import("./fd2sdl.mjs");
    const errors = [];
    const game = await createGame({
        canvas,
        printErr(message) {
            console.error(message);
            errors.push(message);
            if (errors.length > 16) errors.shift();
        }
    });
    const requiredNames = [];
    for (let index = 0; ; index++) {
        const name = game.ccall("fd2_web_asset_name", "string", ["number"], [index]);
        if (!name) break;
        requiredNames.push(name);
    }

    let files;
    function setBusy(busy) {
        input.disabled = reupload.disabled = busy;
        settings.disabled = start.disabled = busy || !files;
        document.querySelector("#zip-picker").hidden = Boolean(files);
        reupload.hidden = !files;
    }
    reupload.addEventListener("click", () => input.click());
    input.addEventListener("change", async () => {
        const file = input.files[0];
        if (!file) return;
        setBusy(true);
        input.value = "";
        status.textContent = "正在检查并解压 ZIP……";
        try {
            files = await readGameData(file, requiredNames, globalThis.zip);
            try {
                await rememberGameData(file.name, files);
                status.textContent = `已保存游戏数据：${file.name}`;
            } catch (error) {
                console.warn(error);
                status.textContent = `${file.name} 已通过检查，但浏览器未能保存。本次导入仅在当前页面可用。`;
            }
        } catch (error) {
            console.warn(error);
            status.textContent = files ? `${error.message}\n仍可使用上次导入的游戏数据。` : error.message;
        } finally {
            setBusy(false);
        }
    });

    async function play(savePath, persistent, showSettings) {
        document.querySelector("#setup").hidden = true;
        document.querySelector("#save-warning").hidden = persistent;
        canvas.hidden = false;
        canvas.focus();
        status.textContent = "方向键移动，Enter 确认，Esc 返回。";
        errors.length = 0;
        try {
            game.FS.mkdir("/original_game");
            for (const [name, bytes] of files) {
                game.FS.writeFile(`/original_game/${name}`, bytes, { canOwn: true });
            }
            files = undefined;
            const result = await game.ccall("fd2_web_run", "number",
                ["string", "number"], [savePath, Number(showSettings)], { async: true });
            status.textContent = result === 0 ? "游戏已结束。" :
                ["游戏运行失败。", ...errors].join("\n");
        } catch (error) {
            console.error(error);
            status.textContent = `游戏运行失败。${error.message}`;
        } finally {
            canvas.hidden = true;
            reload.hidden = false;
            reload.focus();
        }
    }

    async function launch(showSettings) {
        if (!files || start.disabled) return;
        setBusy(true);
        status.textContent = "正在读取存档……";
        try {
            await withGameSave(game, (path, persistent) => play(path, persistent, showSettings));
        } catch (error) {
            console.warn(error);
            status.textContent = error.message;
            setBusy(false);
        }
    }
    start.addEventListener("click", () => launch(false));
    settings.addEventListener("click", () => launch(true));

    reload.addEventListener("click", () => location.reload());
    status.textContent = "正在读取已保存的游戏数据……";
    try {
        const saved = await restoreGameData(requiredNames);
        if (saved) files = saved.files;
        status.textContent = saved ? `已读取游戏数据：${saved.name}` : "等待选择 ZIP。";
    } catch (error) {
        console.warn(error);
        status.textContent = "无法读取已保存的游戏数据。请选择 ZIP。";
    } finally {
        setBusy(false);
    }
}

setupGame().catch(error => {
    console.error(error);
    status.textContent = "无法加载游戏程序。请通过 HTTP 或 HTTPS 打开页面，并检查构建产物是否齐全。";
});
