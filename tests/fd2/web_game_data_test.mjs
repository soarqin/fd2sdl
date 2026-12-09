import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { join, resolve } from "node:path";
import { pathToFileURL } from "node:url";

const web = resolve(process.argv[2]);
const html = await readFile(join(web, "index.html"), "utf8");
const game = /<html\b[^>]*\bdata-game="(fd2sdl|fdpssdl)"/.exec(html)?.[1];
assert.ok(game);
if (process.argv[3]) assert.equal(game, process.argv[3]);
globalThis.document = { documentElement: { dataset: { game } } };
const limit = game === "fdpssdl" ? 512 : 128;
const zipModule = await import(pathToFileURL(join(web, "zip-core.min.js")));
const zip = zipModule.default ?? globalThis.zip;
const { readGameData, readGameDirectory } = await import(pathToFileURL(join(web, "game-data.mjs")));
const required = ["ANI.DAT", "FDFIELD.DAT"];

async function makeZip(entries, options = { level: 0 }) {
    const writer = new zip.ZipWriter(new zip.Uint8ArrayWriter(), { useWebWorkers: false });
    for (const [name, text] of entries) {
        await writer.add(name, new zip.TextReader(text), options);
    }
    return writer.close();
}

function read(bytes) {
    return readGameData(new Blob([bytes]), required, zip);
}

const files = await read(await makeZip([
    ["partial/ANI.DAT", "incomplete directory"],
    ["partial/ani.dat", "redundant backup"],
    ["./原版/深层/ani.dat", "animations"], ["原版/深层/FDFIELD.DAT", "map data"],
    ["原版/深层/anı.dat", "ignore non-ASCII lookalikes"],
    ["原版/深层/FD2.SAV", "ignore saves"], ["原版/深层/FD2.EXE", "ignore executables"]
]));
assert.deepEqual([...files.keys()], required);
assert.equal(new TextDecoder().decode(files.get("FDFIELD.DAT")), "map data");

const compressed = await makeZip([["ANI.DAT", "a".repeat(2048)], ["FDFIELD.DAT", "b".repeat(2048)]], {});
assert.equal((await read(compressed)).get("ANI.DAT").length, 2048);
await assert.rejects(readGameData({ size: limit * 1024 * 1024 + 1 }, required, zip),
    { message: `ZIP 超过 ${limit} MiB。` });
await assert.rejects(read(await makeZip([["ANI.DAT", "a"], ["FDFIELD.DAT", "b"]],
    { password: "fixture", zipCrypto: true })), /已加密/);
await assert.rejects(read(await makeZip([["ANI.DAT", "a"]])), /缺少必需文件 FDFIELD\.DAT/);
await assert.rejects(read(await makeZip([["ANI.DAT", ""], ["FDFIELD.DAT", "b"]])), /必需文件为空 ANI\.DAT/);
await assert.rejects(read(await makeZip([["one/ANI.DAT", "a"], ["two/FDFIELD.DAT", "b"]])), /缺少必需文件/);
await assert.rejects(read(await makeZip([["ANI.DAT", "a"], ["ani.dat", "b"]])), /重复的资源文件 ANI\.DAT/);
await assert.rejects(read(await makeZip([
    ["ANI.DAT", "a"], ["FDFIELD.DAT", "b"], ["copy/ANI.DAT", "a"], ["copy/FDFIELD.DAT", "b"]
])), /多套完整资源/);
await assert.rejects(read(new Uint8Array([1, 2, 3])), /无法读取 ZIP/);

const corrupt = await makeZip([["ANI.DAT", "corrupt me"], ["FDFIELD.DAT", "b"]]);
const offset = Buffer.from(corrupt).indexOf("corrupt me");
assert.ok(offset >= 0);
corrupt[offset] ^= 1;
await assert.rejects(read(corrupt), /无法解压或校验 ANI\.DAT/);

function directoryFile(path, text) {
    const file = new File([text], path.split("/").at(-1));
    return Object.assign(file, { webkitRelativePath: path });
}

const ani = directoryFile("原版/ani.dat", "animations");
const map = directoryFile("原版/FDFIELD.DAT", "map data");
const folder = await readGameDirectory([ani, map, directoryFile("原版/FD2.SAV", "ignored"),
    directoryFile("原版/backup/ANI.DAT", "ignored"), directoryFile("原版/anı.dat", "ignored")], required);
assert.equal(folder.name, "原版");
assert.deepEqual([...folder.files.keys()], required);
assert.equal(new TextDecoder().decode(folder.files.get("ANI.DAT")), "animations");
await assert.rejects(readGameDirectory([ani, directoryFile("原版/nested/FDFIELD.DAT", "map")], required),
    /缺少必需文件 FDFIELD\.DAT/);
await assert.rejects(readGameDirectory([ani, directoryFile("原版/FDFIELD.DAT", "")], required),
    /必需文件为空 FDFIELD\.DAT/);
await assert.rejects(readGameDirectory([ani, map, directoryFile("原版/ANI.DAT", "duplicate")], required),
    /重复的资源文件 ANI\.DAT/);
await assert.rejects(readGameDirectory([ani, {
    name: "FDFIELD.DAT", webkitRelativePath: "原版/FDFIELD.DAT", size: limit * 1024 * 1024
}], required), { message: `必需文件的总大小超过 ${limit} MiB。` });

// 双盘同名文件须来自同一安装根，未选中的条目即使损坏也不读取。
const discNames = ["FDPS.EXE", "cd1/PACK.VFS", "cd2/PACK.VFS", "cd1/audio/track02.ogg"];
const discFiles = discNames.map(name => ["备份/Game/" + name.toLowerCase(), name]);
discFiles.push(["备份/Game/cd2/PACK1.VFS", "ignored PACK1 payload"]);
const discZip = await makeZip(discFiles);
discZip[Buffer.from(discZip).indexOf("ignored PACK1 payload")] ^= 1;
const selected = await readGameData(new Blob([discZip]), discNames, zip);
assert.deepEqual([...selected.keys()], discNames);
await assert.rejects(readGameData(new Blob([await makeZip([["disk.cue", "cue"], ["disk.bin", "bin"]])]),
    discNames, zip), /缺少必需文件/);
