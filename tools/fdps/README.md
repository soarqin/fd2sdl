# 《风之纹章》双盘打包工具

解压工具 ZIP，在脚本所在目录打开终端。将每张原版光盘的 CUE 和对应 BIN 放在一起，按盘序替换示例中的两个 CUE 路径。请将输出放在镜像目录以外，不要覆盖已有文件。

**Windows x64（PowerShell）**

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\dump_cd_audio.ps1 --cd1-cue "D:\CD\FDPS1.cue" --cd2-cue "D:\CD\FDPS2.cue" --game-dir ".\game-data" --zip ".\fdps-game.zip"
```

**Linux 或 macOS（x86-64、ARM64）**

```sh
sh ./dump_cd_audio.sh --cd1-cue "$HOME/CD/FDPS1.cue" --cd2-cue "$HOME/CD/FDPS2.cue" --game-dir ./game-data --zip ./fdps-game.zip
```

首次运行需要联网。脚本优先使用现有 uv，缺少时下载并校验后放在用户缓存中。uv 自动准备 Python 3.12。脚本优先使用支持 Vorbis 的 FFmpeg，其次使用已安装的 oggenc，两者都不可用时才下载带 FFmpeg 的 Python 依赖。无需管理员权限。Linux 和 macOS 首次下载 uv 需要 curl、unzip 和 sha256sum 或 shasum。

完成后在游戏中选择 `fdps-game.zip`。桌面版也可以直接选择 `game-data` 目录。只需要目录时省略 `--zip` 和后面的文件名。查看单独转储音轨、生成清单等选项时，将脚本名后面的参数换成 `--help`。

工具包不含游戏数据、uv、Python 或编码器。生成的目录和 ZIP 含有你的原版游戏数据，请保留在本地。
