# 炎龙骑士团 SDL 移植版

## 项目背景

本项目将汉堂国际的《炎龙骑士团 2：黄金城传说》和《炎龙骑士团外传：风之纹章》移植到 SDL3。`fd2sdl` 和 `fdpssdl` 是两个独立程序，直接读取玩家自备的原版数据。发行包不含原版游戏文件。

《黄金城传说》已提供桌面、Android 和浏览器版本。《风之纹章》目前可从源码构建桌面版和 Android 版，完整游戏流程仍待验收。[FD2SDL 更新日志](CHANGELOG.md) · [FDPSSDL 更新日志](CHANGELOG-fdps.md)

## 使用方法

两款游戏都可以从源码运行。[构建指南](docs/build.md)

### 黄金城传说（fd2sdl）

从发行页选择 FD2SDL 版本。Windows 解压后运行 `play.cmd`，Linux 解包后运行 `./fd2sdl`，macOS 打开 `fd2sdl.app`，Android 安装 APK。也可以直接打开浏览器版。[下载发行包](https://github.com/soarqin/fd2sdl/releases) · [打开浏览器版](https://soarqin.github.io/fd2sdl/)

首次启动时，选择原版数据目录或 ZIP，再选择「启动游戏」。方向键移动，Enter 确认，Esc 返回。手柄可用十字键、A 和 B。桌面版可用 `--setup` 重开设置，默认存档为 `FD2.SAV`。

默认节奏与规则沿用原版流程，并修正第 23 章罗德曼招募、30 级经验归零和凯拉斯转职。音量和键位可在启动设置中调整。[资源清单、键位与存档](docs/user-guide.md)

### 风之纹章（fdpssdl）

首次运行 `fdpssdl` 后，在「路径」页选择原版安装目录。两张光盘分别放在安装目录下的 `cd1/` 和 `cd2/`，也可以在设置中分别指定路径。每张盘的音乐放在各自的 `audio/` 目录。[从双盘镜像准备资源](docs/fdps/cd-and-audio.md#从双盘镜像准备资源)

Android 版首次启动后，将安装文件及 `cd1/`、`cd2/` 复制到设备的 `Android/data/org.fdpssdl.game/files/`。可通过电脑运行 `adb push game-data/. /sdcard/Android/data/org.fdpssdl.game/files/` 传入整理好的文件。重新打开游戏，在「路径」页核对双盘，进入标题后使用外接键盘或手柄操作。

在标题画面用方向键选择，按 Enter 确认。「新游戏」从序章开始，无需起始存档。「继续」读取 `FDE.SAV` 中的活动快照，「读档」选择手工槽。按 F5 或使用 `--setup` 可重开设置。要保留原有进度，可在设置中指定可写的存档副本。

## CREDITS

- 原版游戏由汉堂国际开发，原版资源归各自权利人所有。
- 两款移植版均使用 SDL3 处理窗口、图形、输入和音频。[SDL](https://www.libsdl.org/)
- 《黄金城传说》使用 OPL AIL model 和 Nuked OPL3 播放音乐，保留 Nuked 的原生音色与响度。《风之纹章》使用 stb_vorbis 播放转储的 CD 音轨。[FD2SDL 第三方声明](THIRD_PARTY_NOTICES.md) · [FDPSSDL 第三方声明](THIRD_PARTY_NOTICES-fdps.md)
- 项目自有代码采用 [MIT 许可证](LICENSE)。
