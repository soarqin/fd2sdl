const maxEntries = 4096;
const currentUpload = "current";

function defaultGameId() {
    return globalThis.document?.documentElement?.dataset.game ?? "fd2sdl";
}

function defaultLimit(gameId = defaultGameId()) {
    return gameId === "fdpssdl" ? 512 : 128;
}

async function accessGameData(mode, operation, gameId) {
    const db = await new Promise((resolve, reject) => {
        const request = indexedDB.open(`${gameId}-game-data`, 1);
        request.onupgradeneeded = () => request.result.createObjectStore("uploads");
        request.onsuccess = () => resolve(request.result);
        request.onerror = () => reject(request.error);
    });
    try {
        return await new Promise((resolve, reject) => {
            const transaction = db.transaction("uploads", mode);
            const request = operation(transaction.objectStore("uploads"));
            transaction.oncomplete = () => resolve(request.result);
            transaction.onabort = () => reject(transaction.error);
        });
    } finally {
        db.close();
    }
}

export async function restoreGameData(requiredNames, limitMiB, gameId = defaultGameId()) {
    const limit = limitMiB ?? defaultLimit(gameId);
    const saved = await accessGameData("readonly", store => store.get(currentUpload), gameId);
    if (!saved) return undefined;
    const { name, files } = saved;
    if (typeof name !== "string" || !(files instanceof Map) || files.size !== requiredNames.length) {
        throw new Error("已保存的游戏数据不完整。");
    }
    let total = 0;
    for (const required of requiredNames) {
        const file = files.get(required);
        const size = file instanceof Blob ? file.size : file instanceof Uint8Array ? file.byteLength : 0;
        if (!size) throw new Error("已保存的游戏数据不完整。");
        total += size;
    }
    if (total > limit * 1024 * 1024) throw new Error(`已保存的游戏数据超过 ${limit} MiB。`);
    // 旧版记录已是 Uint8Array，新版按文件读取 Blob。
    for (const [key, file] of files) {
        if (file instanceof Blob) files.set(key, new Uint8Array(await file.arrayBuffer()));
    }
    return saved;
}

export function rememberGameData(name, files, gameId = defaultGameId()) {
    // Blob 内容由浏览器单独存储，双盘数据不会挤进一条序列化记录。整套资源仍一次提交。
    const blobs = new Map();
    for (const [key, bytes] of files) blobs.set(key, new Blob([bytes]));
    return accessGameData("readwrite", store => store.put({ name, files: blobs }, currentUpload), gameId);
}

function assetName(name) {
    // DOS 资源名只折叠 ASCII 大小写。
    return name.replace(/[a-z]/g, letter => letter.toUpperCase());
}

export async function readGameDirectory(selection, requiredNames, limitMiB = defaultLimit()) {
    const name = selection[0]?.webkitRelativePath.split("/")[0];
    if (!name) throw new Error("请选择包含原版文件的目录。");
    const required = new Map(requiredNames.map(name => [assetName(name), name]));
    const entries = new Map();
    for (const file of selection) {
        if (!file.webkitRelativePath.startsWith(`${name}/`)) continue;
        const key = required.get(assetName(file.webkitRelativePath.slice(name.length + 1)));
        if (!key) continue;
        if (entries.has(key)) throw new Error(`同一目录内有重复的资源文件 ${key}。`);
        entries.set(key, file);
    }

    const missing = requiredNames.filter(key => !entries.has(key));
    if (missing.length) throw new Error(`缺少必需文件 ${missing.join("、")}。`);
    let total = 0;
    for (const [key, file] of entries) {
        if (!file.size) throw new Error(`必需文件为空 ${key}。`);
        total += file.size;
    }
    if (total > limitMiB * 1024 * 1024) throw new Error(`必需文件的总大小超过 ${limitMiB} MiB。`);

    const files = new Map();
    for (const [key, file] of entries) files.set(key, new Uint8Array(await file.arrayBuffer()));
    return { name, files };
}

export async function readGameData(blob, requiredNames, zip, limitMiB = defaultLimit()) {
    if (!zip?.ZipReader) throw new Error("ZIP 读取器加载失败。请刷新页面后重试。");
    if (blob.size > limitMiB * 1024 * 1024) throw new Error(`ZIP 超过 ${limitMiB} MiB。`);
    const reader = new zip.ZipReader(new zip.BlobReader(blob), { useWebWorkers: false });
    try {
        const required = new Map(requiredNames.map(name => [assetName(name), name]));
        const maxDepth = Math.max(...requiredNames.map(name => name.split("/").length));
        const directories = new Map();
        let entryCount = 0;
        try {
            for await (const entry of reader.getEntriesGenerator()) {
                if (++entryCount > maxEntries) throw new Error("ZIP 文件项过多。");
                if (entry.directory || entry.symlink) continue;

                const path = entry.filename.replaceAll("\\", "/").replace(/^(\.\/)+/, "");
                const parts = path.split("/");
                if (/^[a-z]:/i.test(path) || path.includes("\0") ||
                    parts.some(part => !part || part === "." || part === "..")) continue;
                // 先匹配清单中的完整相对路径，再以剩余的前缀识别安装根。
                let name;
                let prefix = parts.length - 1;
                for (; prefix >= Math.max(0, parts.length - maxDepth); prefix--) {
                    name = required.get(assetName(parts.slice(prefix).join("/")));
                    if (name) break;
                }
                if (!name) continue;
                const directory = parts.slice(0, prefix).join("/");
                if (!directories.has(directory)) directories.set(directory, new Map());
                const entries = directories.get(directory);
                // 重名只影响这个目录；其他目录仍可提供完整的一套。
                entries.set(name, entries.has(name) ? null : entry);
            }
        } catch (error) {
            throw new Error(`无法读取 ZIP。${error.message}`, { cause: error });
        }

        const complete = [...directories.values()].filter(entries =>
            requiredNames.every(name => entries.get(name)?.uncompressedSize > 0));
        if (complete.length > 1) throw new Error("ZIP 含多套完整资源。请保留其中一套。");
        if (complete.length === 0) {
            let closest = new Map();
            for (const entries of directories.values()) {
                if (entries.size > closest.size) closest = entries;
            }
            for (const [name, entry] of closest) {
                if (entry === null) throw new Error(`同一目录内有重复的资源文件 ${name}。`);
            }
            const missing = requiredNames.filter(name => !closest.has(name));
            const empty = requiredNames.filter(name => closest.has(name) &&
                !(closest.get(name).uncompressedSize > 0));
            const problems = [];
            if (missing.length) problems.push(`缺少必需文件 ${missing.join("、")}。`);
            if (empty.length) problems.push(`必需文件为空 ${empty.join("、")}。`);
            throw new Error(problems.join("\n"));
        }

        const entries = complete[0];
        let totalBytes = 0;
        for (const [name, entry] of entries) {
            if (entry.encrypted) throw new Error(`必需文件 ${name} 已加密。请使用无密码 ZIP。`);
            if (entry.compressionMethod !== 0 && entry.compressionMethod !== 8) {
                throw new Error(`必需文件 ${name} 的压缩方式不受支持。请使用存储或 Deflate。`);
            }
            totalBytes += entry.uncompressedSize;
        }
        if (!Number.isSafeInteger(totalBytes) || totalBytes > limitMiB * 1024 * 1024) {
            throw new Error(`必需文件解压后的总大小超过 ${limitMiB} MiB。`);
        }

        const files = new Map();
        for (const [name, entry] of entries) {
            try {
                files.set(name, await entry.getData(new zip.Uint8ArrayWriter(), { checkSignature: true }));
            } catch (error) {
                throw new Error(`无法解压或校验 ${name}。请重新压缩原版文件。`, { cause: error });
            }
        }
        return files;
    } finally {
        await reader.close();
    }
}
