# Changelog

本文件按 [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) 的格式记录重要改动。

## [Unreleased]

### Added

- 桌面启动设置可为游戏缩放选择单遍 GLSL 滤镜，默认关闭。

### Changed

- 启动设置通过选择器选取游戏数据目录或 ZIP。Windows 和浏览器版也可直接选择目录。

### Fixed

- 默认按简体最终版规则将凯拉斯排除在教会转职候选之外。可在启动设置的「节奏与规则」关闭此修正。

## [0.3.0] - 2026-11-29

### Added

- 提供 Windows x64、Linux x64、macOS 通用版、Android 和 WebAssembly 发布包，以及对应的源码和重建材料。
- 浏览器版部署到 [GitHub Pages](https://soarqin.github.io/fd2sdl/)。
- Android 正式 APK 使用项目发布证书签名，支持 ARM64 和 x86-64。
- Linux 和 macOS 的启动设置支持用系统选择器选择游戏数据目录，桌面仍可手输路径。
- 提供 Android APK 和 iOS 应用的构建入口。触屏启动设置可从系统文件选择器导入原版资源，并将配置和存档保存在应用私有目录。
- 浏览器版可在选择 ZIP 后进入启动设置，或按已保存的配置直接开始游戏。
- 原生版支持从 ZIP 读取游戏资源。必需文件可以位于 ZIP 根目录或任意同一子目录，包内存档会被忽略。
- 浏览器版在首次导入通过校验后保存游戏数据，刷新时自动恢复。可通过「重新上传 ZIP」更换数据。

### Fixed

- 修复 iOS 无法创建导入目录的问题。保存新资源目录后会清理旧副本。
- iOS 点「仅保存」后留在设置页。「放弃修改」可取消尚未通过校验的输入，并恢复最近保存的选项、按键绑定和资源目录。
- 配置超出 4 MiB 读取上限时保留原文件。文件已替换但目录同步失败时，设置页会提示重试。

### Internal

- 将平台入口、文件操作和原生测试驱动归入各平台目录，更新 Windows 离线重建包的源码清单。
- 修复 macOS 原版存档回归的纳秒时间戳读取，以及 Python 3.9 下校验清单的 LF 写入。
- 修复 Xcode 的 C++ 音乐模块链接和 iOS 资源导入代码编译，iOS 默认最低部署版本调整为 15.0。

## [0.2.1] - 2026-11-26

### Added

- Windows x64 发布包提供 `play.cmd` 启动脚本。运行时需自备原版游戏数据。
- 新增浏览器版。页面可从原版数据 ZIP 启动游戏，并在浏览器支持时保留存档。
- 启动设置提供简体中文和繁体中文，可按 F2 或点击右上角切换。
- 增加升级成长、罗德曼招募、30 级经验归零、AI 攻击高防御目标和休息回血的规则选项。

### Changed

- 桌面版优先从当前工作目录读取原版数据，仍支持原有的 `original_game/` 布局。可在启动设置的「路径」页指定其他目录。

### Fixed

- 读取菜单遇到缺失存档时会返回原菜单。
- 城镇服务提示遵循逐字速度设置。

### Internal

- GitHub Actions 自动构建、检验并发布 Windows x64 压缩包。
- 补齐数据路径、启动、战斗和原版对照的回归覆盖。

## [0.2.0] - 2026-11-23

开发里程碑。

### Added

- 新增启动设置，可调整画面、音量、数据和存档路径、键位及游戏节奏。
- 支持手柄热插拔、自定义绑定和摇杆死区。

### Changed

- 默认节奏和规则沿用原版流程，启用第 23 章罗德曼招募条件和 30 级经验归零修正。

[Unreleased]: https://github.com/soarqin/fd2sdl/compare/v0.3.0...HEAD
[0.3.0]: https://github.com/soarqin/fd2sdl/releases/tag/v0.3.0
[0.2.1]: https://github.com/soarqin/fd2sdl/releases/tag/v0.2.1
[0.2.0]: https://github.com/soarqin/fd2sdl/tree/b66843bc2005bf78666b1a45efa83bed7de1eb89
