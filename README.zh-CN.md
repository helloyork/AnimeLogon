<img src="res/readme/banner.png" alt="AnimeLogon">

# AnimeLogon：锁屏引擎

[![Release](https://img.shields.io/github/v/release/helloyork/AnimeLogon)](https://github.com/helloyork/AnimeLogon/releases/latest)
[![Build](https://github.com/helloyork/AnimeLogon/actions/workflows/build.yml/badge.svg?branch=develop)](https://github.com/helloyork/AnimeLogon/actions/workflows/build.yml)
[![License: MPL 2.0 with Commons Clause](https://img.shields.io/badge/License-MPL_2.0_with_Commons_Clause-blue.svg)](LICENSE)

[English](README.md) · [下载](https://github.com/helloyork/AnimeLogon/releases/latest) · [网站](https://animelogon.com) · [文档](https://animelogon.com/docs/guide) · [更新日志](CHANGELOG.zh-CN.md)

AnimeLogon（锁屏引擎）是适用于 Windows 10 和 Windows 11 的自定义锁屏程序，用于替换系统锁屏界面。支持视频、图片、网页和动态场景壁纸，并可在壁纸上放置时钟、日历、媒体控制、音频频谱等组件。

<a href="https://www.bilibili.com/video/BV1awSYzREDr"><img src="https://i1.hdslb.com/bfs/archive/58a461c2a1021bae4766f49adb0ecb557c6e13cd.jpg@1280w_720h.jpg" alt="在哔哩哔哩观看 AnimeLogon 介绍视频" referrerpolicy="no-referrer"></a><br>
<sub>封面壁纸：<a href="https://steamcommunity.com/sharedfiles/filedetails/?id=3752019942">洛茜-Rossi 窗畔书香</a>，作者 white，来自 Wallpaper Engine 创意工坊</sub>

## 功能

- **壁纸**：视频、图片、网页和动态场景，兼容 Wallpaper Engine 的视频壁纸和网页壁纸
- **组件**：内置 40 余个；自定义组件使用 ALC（类 HTML/CSS 语法）编写
- **主题**：包含一个壁纸和最多 64 个组件，可导出为单个 `.altheme` 文件
- **主题轮播**：按时间间隔、每次锁屏或时段切换
- **Editor**：创作动态主题，提供图层、抠图、效果、骨骼和关键帧，支持导入 Photoshop 文件
- **登录界面**：背景与当前主题保持一致
- **多显示器**：所有屏幕相同、跨屏显示或每个屏幕单独设置
- **插件**：由外部程序绘制完整的锁屏画面
- **界面语言**：简体中文、繁體中文、English、日本語

## 系统要求

- x64：Windows 10 或 Windows 11；ARM64：Windows 11
- Microsoft Edge WebView2 运行时（缺少时由安装程序安装）
- 安装需要管理员权限

不支持 Windows N 和 KN 版本。

## 安装

1. 从 [Releases](https://github.com/helloyork/AnimeLogon/releases/latest) 或 [GitCode 镜像](https://gitcode.com/nominaawa/AnimeLogon/releases)下载 `AnimeLogon-<版本>-setup.exe`。x64 与 ARM64 使用同一安装程序。
2. 运行安装程序，按向导完成安装。

更新时运行新版本的安装程序，主题和设置将保留。

> 安装程序和 AnimeLogon 的程序都有代码签名。新版本刚发布、下载量还少时，Windows 仍可能提示「Windows 已保护你的电脑」，选择 **更多信息 > 仍要运行**。

## 使用

1. 从「开始」菜单打开 AnimeLogon。
2. 选择「导入… › 主题」并选择壁纸，导入的主题立即生效。
3. 按 <kbd>Win</kbd>+<kbd>L</kbd> 显示锁屏。按任意键或单击鼠标，进入 Windows 登录界面。

组件、轮播和设置的用法见[使用指南](https://animelogon.com/docs/guide)，制作动态主题见 [Editor 教程](https://animelogon.com/docs/create/editor#tutorials)。

## 对系统的更改

启用期间，AnimeLogon 对系统进行以下更改：

- 关闭 Windows 锁屏，包括 Windows 聚焦和锁屏小组件；
- 设置已登录账户的锁屏图片，该图片同时作为登录界面背景；
- 关闭 Windows 的重启后自动登录并锁定功能（ARSO）；
- 运行以本地系统账户启动的 Windows 服务。

关闭「设置 › 启用 AnimeLogon」或卸载 AnimeLogon 后，上述设置将恢复。完整说明见[对系统的更改](documentation/system-changes.zh-CN.md)。

## 卸载

在 Windows 中打开 **设置 > 应用 > 已安装的应用**，找到 AnimeLogon，选择 **卸载**。主题、壁纸和设置默认保留。

## 文档

面向用户和创作者的完整文档位于 [animelogon.com](https://animelogon.com/docs/guide)。本仓库中的文档：

| 文档 | 内容 |
|---|---|
| [使用说明](documentation/usage.zh-CN.md) | 主题、组件、轮播、系统托盘、更新 |
| [对系统的更改](documentation/system-changes.zh-CN.md) | 系统更改及其恢复方式 |
| [组件与主题开发](documentation/authoring.zh-CN.md) | 文件格式、`alc`、VS Code 扩展、Agent Skill |
| [命令行](documentation/command-line.zh-CN.md) | 参数与退出代码 |
| [文件位置](documentation/file-locations.zh-CN.md) | 程序、主题、设置、日志 |
| [从源码构建](documentation/building.zh-CN.md) | 环境要求、构建选项、测试、安装程序 |
| [许可证](documentation/licenses.zh-CN.md) | 代码、Agent Skill、数据、第三方软件 |

## 从源码构建

需要 Visual Studio 2022、CMake 3.25 和 Node.js 20，或更高版本。

```powershell
git clone https://github.com/helloyork/AnimeLogon.git
cd AnimeLogon
cmake --preset x64
cmake --build --preset x64-release
```

ARM64 版本、构建选项和测试见[从源码构建](documentation/building.zh-CN.md)。

## 路线图

- Steam 版，支持 Steam 创意工坊

## 参与贡献

- 问题反馈和功能建议提交至 [Issues](https://github.com/helloyork/AnimeLogon/issues)。安全漏洞请按 [SECURITY.md](SECURITY.md) 的说明私下报告。
- 拉取请求提交至 `develop` 分支。
- 请勿提交视频或图片文件，以及许可证与 AnimeLogon 不兼容的代码。
- 提交的贡献以 AnimeLogon 的许可证授权。提交即表示同时授予 Nomen (helloyork) 永久、全球、非独占、免版税且不可撤销的权利，可以按任何条款使用、修改、再许可和分发该贡献，包括用于付费版本。

## 许可证

> 2026 年 12 月 18 日（[0b8a1b8](https://github.com/helloyork/AnimeLogon/commit/0b8a1b858b00f94c0f6a0ea8edc541865e76f40e)），我们对许可证进行了如下更改：MPL 2.0 -> MPL 2.0 + Commons Clause。1.3.x 及更早的版本不受影响。

Mozilla Public License 2.0，附加 Commons Clause © 2026 Nomen (helloyork)。详见 [LICENSE](LICENSE)。

允许免费使用、修改和再分发 AnimeLogon，包括在公司内部使用。不得出售 AnimeLogon，也不得出售价值完全或实质上来自 AnimeLogon 的产品或服务。

以下声明适用于本仓库中除 `vendor/`、`skills/animelogon-components/`、`skills/animelogon-scenes/`、`res/examples/`、地点列表 `res/places/places.bin`，以及 Logo 文件 `res/animelogon.ico`、`res/animelogon.svg` 和 `res/readme/banner.png` 以外的所有文件：

> This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a
> copy of the MPL was not distributed with this file, You can obtain one at
> https://mozilla.org/MPL/2.0/.
>
> This Source Code Form is "Incompatible With Secondary Licenses", as defined by the Mozilla Public
> License, v. 2.0.
>
> The "Commons Clause" License Condition v1.0 in [LICENSE](LICENSE) also applies.

保留 AnimeLogon 名称、中文名「锁屏引擎」和 Logo 的权利，允许的使用方式见[名称和 Logo](documentation/licenses.zh-CN.md#名称和-logo)。

上述例外文件及第三方软件的许可条款见[许可证](documentation/licenses.zh-CN.md)。
