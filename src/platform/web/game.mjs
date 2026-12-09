import { readGameData, readGameDirectory, rememberGameData, restoreGameData } from "./game-data.mjs";
import { withGameSave } from "./game-save.mjs";

const gameId = document.documentElement.dataset.game ?? "fd2sdl";
const fdps = gameId === "fdpssdl";
const chooseDirectory = document.querySelector("#choose-directory");
const chooseZip = document.querySelector("#choose-zip");
const settings = document.querySelector("#settings");
const start = document.querySelector("#start");
const canvas = document.querySelector("#canvas");
const status = document.querySelector("#status");
const reload = document.querySelector("#reload");

async function setupGame() {
    const { default: createGame } = await import(`./${gameId}.mjs`);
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
        const name = game.ccall(fdps ? "fdps_web_asset_name" : "fd2_web_asset_name", "string", ["number"], [index]);
        if (!name) break;
        requiredNames.push(name);
    }

    let files;
    function setBusy(busy) {
        chooseDirectory.disabled = chooseZip.disabled = busy;
        settings.disabled = start.disabled = busy || !files;
    }
    function bindPicker(button, input, checking, read) {
        button.addEventListener("click", () => input.click());
        input.addEventListener("change", async () => {
            const selection = Array.from(input.files);
            input.value = "";
            if (button.disabled || !selection.length) return;
            setBusy(true);
            status.textContent = checking;
            try {
                const data = await read(selection);
                files = data.files;
                try {
                    await rememberGameData(data.name, files);
                    status.textContent = `已保存游戏数据：${data.name}`;
                } catch (error) {
                    console.warn(error);
                    status.textContent = `${data.name} 已通过检查，但浏览器未能保存。本次导入仅在当前页面可用。`;
                }
            } catch (error) {
                console.warn(error);
                status.textContent = files ? `${error.message}\n仍可使用上次导入的游戏数据。` : error.message;
            } finally {
                setBusy(false);
            }
        });
    }
    const directory = document.querySelector("#game-directory");
    if ("webkitdirectory" in directory) {
        bindPicker(chooseDirectory, directory, "正在检查游戏数据目录……",
            selection => readGameDirectory(selection, requiredNames));
        chooseDirectory.hidden = false;
    }
    bindPicker(chooseZip, document.querySelector("#game-zip"), "正在检查并解压 ZIP……", async ([file]) => {
        return { name: file.name, files: await readGameData(file, requiredNames, globalThis.zip) };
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
            if (fdps) {
                for (const disc of ["cd1", "cd2"]) {
                    game.FS.mkdir(`/original_game/${disc}`);
                    game.FS.mkdir(`/original_game/${disc}/audio`);
                }
            }
            for (const [name, bytes] of files) {
                game.FS.writeFile(`/original_game/${name}`, bytes, { canOwn: true });
            }
            files = undefined;
            const result = await game.ccall(fdps ? "fdps_web_run" : "fd2_web_run", "number",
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
            await withGameSave(game, (path, persistent) => play(path, persistent, showSettings), gameId);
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
        status.textContent = saved ? `已读取游戏数据：${saved.name}` : "请选择游戏数据。";
    } catch (error) {
        console.warn(error);
        status.textContent = "无法读取已保存的游戏数据。请重新选择游戏数据。";
    } finally {
        setBusy(false);
    }
}

setupGame().catch(error => {
    console.error(error);
    status.textContent = "无法加载游戏程序。请通过 HTTP 或 HTTPS 打开页面，并检查构建产物是否齐全。";
});
