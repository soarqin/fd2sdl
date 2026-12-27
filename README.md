# 炎龙骑士团 SDL 移植版

## 项目背景

本项目将汉堂国际的《炎龙骑士团 2：黄金城传说》和《炎龙骑士团外传：风之纹章》移植到 SDL3。`fd2sdl` 和 `fdpssdl` 是两个独立程序，直接读取玩家自备的原版数据。发行包不含原版游戏文件。

《黄金城传说》已提供桌面、Android 和浏览器版本。《风之纹章》的发行包覆盖 Windows、Linux、macOS 和 Android，iOS 与浏览器版可从源码构建。移动端在模拟器上验收。[首次发布计划](docs/plans/fdpssdl-0.1.0.md) · [FD2SDL 更新日志](CHANGELOG.md) · [FDPSSDL 更新日志](CHANGELOG-fdps.md)

## 使用方法

两款游戏都可以从源码运行。[构建指南](docs/build.md)

### 黄金城传说（fd2sdl）

Windows 解压后运行 `play.cmd`，Linux 解包后运行 `./fd2sdl`，macOS 打开 `fd2sdl.app`，Android 安装 APK。也可以直接打开浏览器版。[下载最新版 FD2SDL](https://github.com/soarqin/fd2sdl/releases/latest) · [打开浏览器版](https://soarqin.github.io/fd2sdl/)

首次启动时，选择原版数据目录或 ZIP，再选择「启动游戏」。方向键移动，Enter 确认，Esc 返回。手柄可用十字键、A 和 B。桌面版可用 `--setup` 重开设置，默认存档为 `FD2.SAV`。

默认节奏与规则沿用原版流程，并修正第 23 章罗德曼招募、30 级经验归零和凯拉斯转职。音量和键位可在启动设置中调整。[资源清单、键位与存档](docs/user-guide.md)

### 风之纹章（fdpssdl）

在 [FDPSSDL 0.1.1 发行页](https://github.com/soarqin/fd2sdl/releases/tag/fdpssdl-v0.1.1)选择对应平台的文件。Windows 解压后运行 `play.cmd`，Linux 解包后运行 `./fdpssdl`，macOS 打开 `fdpssdl.app`，Android 安装 APK。[发行包和 SHA-256 校验](docs/tools/portable-release.md)

有双盘镜像时，另下[双盘打包工具](https://github.com/soarqin/fd2sdl/releases/download/fdpssdl-v0.1.1/fdpssdl-v0.1.1-tools.zip)。按包内 `README.md` 运行 PowerShell 或 Shell 脚本，首次联网时会自动准备缺少的运行环境和编码器。工具也包含在源码包中。

用自备的两张 CUE/BIN 生成游戏目录或 ZIP。准备工具会复制安装文件、整理两张盘的过场，并把 36 首 CD 音轨转成 Ogg。桌面、Android 或 iOS 在「路径」页选择「选择游戏数据 ZIP」，Web 版在启动页选择 ZIP。压缩包上限为 512 MiB。[从双盘镜像准备资源](docs/fdps/cd-and-audio.md#从双盘镜像准备资源)

桌面和 Android 也可选择安装目录。两张光盘可放在目录下的 `cd1/`、`cd2/`，或分别指定路径。Android 可通过 `adb push game-data/. /sdcard/Android/data/org.fdpssdl.game/files/` 传入整理好的目录。

在标题画面用方向键选择，按 Enter 确认。「新游戏」从序章开始，无需起始存档。「继续」读取 `FDE.SAV` 中的活动快照，「读档」选择手工槽。按 F5 或使用 `--setup` 可重开设置。要保留原有进度，可在设置中指定可写的存档副本。

战场上，单位沿路线行走时按住主键盘数字 1，每格只显示一次移动画面。按住数字 2 可跳过剩余行走画面。松开按键恢复正常速度。

## CREDITS

- 原版游戏由汉堂国际开发，原版资源归各自权利人所有。
- 两款移植版均使用 SDL3 处理窗口、图形、输入和音频。[SDL](https://www.libsdl.org/)
- 《黄金城传说》使用 OPL AIL model 和 Nuked OPL3 播放音乐，保留 Nuked 的原生音色与响度。《风之纹章》使用 stb_vorbis 播放转储的 CD 音轨。[FD2SDL 第三方声明](THIRD_PARTY_NOTICES.md) · [FDPSSDL 第三方声明](THIRD_PARTY_NOTICES-fdps.md)
- 项目自有代码采用 [MIT 许可证](LICENSE)。
