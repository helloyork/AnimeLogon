<img src="res/readme/banner.png" alt="AnimeLogon">

# AnimeLogon

[![Build](https://github.com/helloyork/AnimeLogon/actions/workflows/build.yml/badge.svg?branch=develop)](https://github.com/helloyork/AnimeLogon/actions/workflows/build.yml)
[![License: MPL 2.0](https://img.shields.io/badge/License-MPL_2.0-brightgreen.svg)](LICENSE)

AnimeLogon 使用自己绘制的叠层替换了 Windows 10/11 的锁屏界面，这使得你可以在上面放置视频和组件等内容。

[English](README.md)

## 规划功能

- [x] 在锁屏和开机登录界面全屏播放视频
- [x] 自定义时钟样式
- [x] 小组件
- [x] 主题轮播
- [x] 网页壁纸（含 Wallpaper Engine 的网页壁纸）
- [ ] 场景壁纸（HLSL 和 Lottie）

## 系统要求

- x64 电脑：Windows 10 或 Windows 11
- ARM64 电脑：Windows 11
- 安装需要管理员权限
- AnimeLogon 窗口需要 Microsoft Edge WebView2 运行时。Windows 11 已自带；Windows 10 上如果没有，安装程序会自动安装，这需要联网。

不支持 Windows N 和 KN 版本。

## 安装

> 程序没有代码签名。

1. 从 [Releases](https://github.com/helloyork/AnimeLogon/releases) 下载安装程序 `AnimeLogon-<版本>-setup.exe`。x64 和 ARM64 电脑使用同一个安装程序，它会安装与电脑处理器对应的版本。访问 GitHub 慢的话，也可以从 [GitCode 镜像](https://gitcode.com/nominaawa/AnimeLogon/releases)下载同一个文件。
2. 运行安装程序，按向导完成安装。向导第一页可以选择语言。如果 Windows 提示「Windows 已保护你的电脑」，选择 **更多信息 > 仍要运行**。
3. 从开始菜单打开 AnimeLogon，选择「导入… › 主题」导入视频或图片。

静默安装与卸载的参数见[命令行](#命令行)。

每个版本的变化见[更新日志](CHANGELOG.zh-CN.md)。

## 使用

锁定电脑（<kbd>Win</kbd>+<kbd>L</kbd>）或重新启动后，锁屏显示当前使用的主题。按任意键或点击鼠标，即显示 Windows 登录界面。

如需更换，在「主题库」中单击一个主题即可套用。视频、图片、网页、Wallpaper Engine 的视频与网页壁纸以及主题包（.altheme）用「导入… › 主题」添加，导入的主题会直接设为当前主题。双击 .altheme 文件也会以同样方式导入。组件用「导入… › 组件」或在组件库中添加，双击 .alcomp 文件也会以同样方式导入。选择主题的「自定义」，可以调整它的壁纸和组件。复制、重命名主题，以及导出为 .altheme 文件分享给他人，在主题的菜单中进行。如需创作自己的主题，在主题库中选择「创作壁纸」，会打开单独的 Editor 窗口，可以在其中编辑工程并生成主题。

在主题库底部的「轮播」中加入两个或更多主题后，锁屏按设定的间隔（最短 5 分钟）、在每次锁屏后或按时段更换主题，登录界面背景随之更换。切换只在已登录且未锁定时进行。

界面语言可在「设置 > 常规 > 显示语言」中选择：简体中文、繁體中文、English、日本語或「跟随 Windows」。选择之前，使用安装程序所用的语言。

每次打开 AnimeLogon 窗口时，它会向 GitHub 和 GitCode 镜像查询最新版本，只发送程序名称和版本号。有新版本时，窗口中会显示提示，并给出两者中此电脑能连上的那个的安装程序下载链接。可以在「设置 > 关于 > 检查更新」中关闭。打开「发现」页时，会从这两处读取一行消息，同样只发送程序名称和版本号。

AnimeLogon 在系统托盘中显示一个图标。单击图标打开设置；右键单击可以切换最近使用的主题。在设置的「系统托盘」中可以隐藏图标，或更改菜单列出的主题个数。

## 对系统的更改

- **关闭 Windows 锁屏。** 这是显示视频的必要条件。安装期间，Windows 聚焦和锁屏小组件不可用。
- **登录界面背景由 AnimeLogon 设置。** 已登录账户的锁屏图片会被设为当前主题的画面，该账户的 Windows 聚焦随之关闭；在 Windows 设置中更改的锁屏图片会被替换。关闭「启用 AnimeLogon」或卸载时，所有账户的锁屏图片和 Windows 聚焦都会恢复原状：已登录的账户立即恢复，其他账户在下次登录时恢复。
- **删除隐藏登录界面背景的策略。** 如果开启了 Windows 策略 `DisableLogonBackgroundImage`（登录界面显示纯色而不显示背景），AnimeLogon 会记录它的值并将其删除。关闭「启用 AnimeLogon」或卸载时恢复。
- **导入的视频、图片和主题保存在安装时选择的磁盘上：** Windows 所在磁盘为 `%ProgramData%\AnimeLogon`，其他磁盘为 `<盘符>:\AnimeLogon\Library`。程序始终位于 `C:\Program Files\AnimeLogon`，这样 Windows 启动后锁屏能立即就绪。要换到其他磁盘，请先卸载 AnimeLogon，再重新安装并选择该磁盘。卸载时保留的主题会留在原来的磁盘上。选择其他磁盘时，导入中的网页壁纸和主题包也在该磁盘上准备，位于 `<盘符>:\AnimeLogon\Import\` 中各账户自己的文件夹里。
- **网页壁纸在锁屏和登录界面上运行网页。** 网页壁纸的网页可能来自互联网（Wallpaper Engine 的网页壁纸就是这样），它在 `web.exe` 中运行，处在锁屏为它启动的沙盒里：一个不能联网、除自己的文件外不能读写文件的应用容器，有自己的桌面，最多使用 3 GB 内存和一半的处理器。安装程序把绘制网页的 `web.exe` 和 Chromium Embedded Framework 运行库（约 355 MB）放在安装文件夹的 `web\` 中（安装时选择了其他磁盘的，放在 `<盘符>:\AnimeLogon\web\` 中），并允许应用容器读取；卸载时删除。
- **重启后先显示登录界面。** 「设置 › 常规 › 重启后显示登录界面」默认开启：因 Windows 更新等原因重启后，Windows 不再自动登录并锁定。这项设置写入 Windows 策略 `DisableAutomaticRestartSignOn`，关闭该设置时恢复原来的值。
- **可能会安装 Microsoft Edge WebView2 运行时。** 如果 Windows 中没有该运行时，安装程序会从 `go.microsoft.com` 下载 Microsoft 的安装程序，确认它由 Microsoft 签名后运行。其他应用也会使用该运行时，因此卸载 AnimeLogon 时不会删除它。
- **登录时运行系统托盘图标。** 安装程序添加一个对所有账户生效的启动项，卸载时删除。也可以在任务管理器的「启动应用」中禁用。
- **用 AnimeLogon 打开 .altheme、.alcomp 和 .alplugin 文件。** 安装程序为所有账户注册这些文件类型，卸载时删除。
- **安装名为 AnimeLogon 的 Windows 服务。** 该服务以本地系统账户运行，随 Windows 启动，负责显示锁屏。关闭「启用 AnimeLogon」后服务停止并改为手动启动，卸载时删除。

首次安装时，安装程序会先说明前两项更改，确认后才开始安装；Windows 锁屏已经关闭时（例如更新 AnimeLogon 时）不再说明。在设置中关闭「启用 AnimeLogon」或卸载 AnimeLogon 后，以上设置将恢复。

## 卸载

打开 **设置 > 应用 > 已安装的应用**，找到 AnimeLogon，选择 **卸载**；也可以在 AnimeLogon 的「设置」中选择「卸载」。卸载时可以选择是否同时删除主题、壁纸和设置。

## 公开接口

以下文件格式、命令行和文件位置可供主题作者、脚本和其他程序使用。

### 文件格式

| 格式 | 说明 |
|---|---|
| 组件（格式 2：文件夹中的 `component.alc`，打包为 `.alcomp`） | 主题中绘制在壁纸之上的内容，如时钟、日期、电量、正在播放和待办事项。用 HTML 元素和 CSS 写成，可以带脚本、联网和交互。见[格式 2](skills/animelogon-components/reference/format-2.md)和[CSS](skills/animelogon-components/reference/css.md)（英文）。 |
| 组件（格式 1：`.xml`，根元素 `<component>`） | AnimeLogon 1.0 的组件格式，仍可导入和使用。见[组件格式](skills/animelogon-components/reference/component-format.md)和[组件属性](skills/animelogon-components/reference/attributes.md)（英文）。 |
| 主题（`theme.xml`）与主题包（`.altheme`） | 主题由一个壁纸和最多 64 个组件组成。主题包是不压缩的 zip 文件，包含主题及其壁纸、组件、音乐和字体文件。见[主题与主题包](skills/animelogon-components/reference/theme-package.md)（英文）。 |
| 网页壁纸（含网页的文件夹；主题包中为 `wallpaper.alweb`） | 作为壁纸实时显示的网页，与 Wallpaper Engine 的网页壁纸相同，从它的文件夹导入。网页按 Wallpaper Engine 的方式接收设置（`settings.xml`，由 Wallpaper Engine 的 `project.json` 生成），在不能联网的沙盒中运行。见[网页壁纸](skills/animelogon-components/reference/theme-package.md#web-wallpapers-wallpaperalweb)（英文）。 |
| 场景壁纸（`.alscene`） | 当前版本不导入。 |
| 插件（`.alplugin`） | 由插件自己的程序绘制的场景。该程序在登录界面上以 SYSTEM 身份运行，可以控制整台电脑。在「设置 › 插件」中经过警告和管理员批准后安装；AnimeLogon 不验证插件由谁制作。见[插件格式](skills/animelogon-plugins/reference/plugin-format.md)和[插件程序](skills/animelogon-plugins/reference/engine.md)（英文）。契约版本 `1`。 |

格式 2 的组件，以及带背景音乐、焦点、非默认交叉淡化或超过 8 个组件的主题，写作 `format="2"`。AnimeLogon 1.0 无法读取的主题也写作 `format="2"`：使用网页壁纸、格式 2 的组件、1.0 的五个内置组件（`clock`、`battery`、`media`、`countdown`、`spectrum`）以外的内置组件（`parser builtin` 列出全部内置组件），或格式 2 组件的设置键的主题。其余文件写作 `format="1"`。AnimeLogon 拒绝无法识别的元素和属性，因此使用了较新版本所增加内容的文件，无法在较早的版本中导入。

### 编写组件

[`skills/animelogon-components`](skills/animelogon-components) 是供 Claude Code 等 AI 编程助手使用的技能（Agent Skill）。将该文件夹复制到助手的技能目录（Claude Code 为 `%USERPROFILE%\.claude\skills\`）后，助手即可按格式编写、检查和打包组件。该文件夹同时也是手工编写组件的参考。

[`alc`](alc) 是开发组件和主题包的命令行。它本身不懂任何格式，所有工作都交给本机已安装的 AnimeLogon 里的解析器（`parser.exe`，AnimeLogon 1.1 起随安装程序安装），因此它接受的就是该 AnimeLogon 接受的：

```powershell
irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 | iex   # 之后用 alc update 更新
alc new my-clock --template clock
cd my-clock
alc dev      # 在桌面上按锁屏的方式绘制组件，脚本在锁屏使用的沙盒中运行
alc check    # 按导入的规则检查
alc pack     # 生成 .alc\build\my-clock.alcomp
```

`alc dev` 在保存文件后自动重新加载，并提供 store、“数据”页模块、命名空间的操作与事件、调用与请求记录和脚本输出的面板；它所在的终端可以直接输入会话命令（`feed`、`secret`、`call`、`listen`、`reload`、`shot`、`quit`，`help` 列出全部），另一个终端用 `alc dev feed`、`alc dev call` 等形式给它同样的命令。`alc shot` 不显示窗口，保存组件显示的画面；`alc app` 在设置程序的沙盒中打开打好的包。从源码构建时可以使用自己构建的解析器：把 `ALC_PARSER` 设为 `build\x64\bin\Release\parser.exe`。构建结果中还有 `skin_preview`，它将组件绘制在一张图片上以便查看效果。

连不上 GitHub 时，把 `ALC_MIRROR` 设为 `alc-latest` 这个 release 的镜像地址（见 [alc/README.md](alc/README.md#installing-and-updating)）。

每个正式的 alc 版本都附带一个 VS Code 扩展 [`editors/vscode`](editors/vscode)（一个 `.vsix`，使用上面安装的 alc，没有时提示安装）：为 `component.alc` 提供语法高亮和代码片段，每次保存时显示 `alc check` 报告的问题，并提供“预览”“截图”“打包”“在 AnimeLogon 中打开”等命令。

如需在不影响已安装内容的情况下试用组件，可使用 `animelogon.exe --sandbox <文件夹>`（见下文），在其中导入不需要管理员批准。

### 编写插件

[`skills/animelogon-plugins`](skills/animelogon-plugins) 说明插件契约：`.alplugin` 归档、`plugin.xml`，以及插件程序的命令行、共享内存、画面交接和各阶段。它同时也是一个技能（Agent Skill）。`alc check`、`alc files`、`alc pack` 使用 AnimeLogon 自身的读取器检查插件，为 `plugin.xml` 列出插件文件夹中的文件，并打包 `.alplugin`（AnimeLogon 1.1.0 的解析器还不能读插件）。

### 命令行

**安装程序**（`AnimeLogon-<版本>-setup.exe`，从源码构建时为 `install.exe`）：

| 参数 | 说明 |
|---|---|
| `--quiet` | 不显示向导，结果输出到命令行。脚本中请用 `start /wait` 等待它结束。 |
| `--lang <语言>` | 界面语言：`zh-Hans`、`zh-Hant`、`en` 或 `ja`。 |
| `--dir <路径>` | `C:\Program Files` 中用来安装程序的文件夹，或其他本地磁盘上用来存放主题的 `<盘符>:\AnimeLogon`（此时程序安装到 `C:\Program Files\AnimeLogon`）。未指定时，新安装位于 `C:\Program Files\AnimeLogon`，更新安装不改变两者的位置。 |
| `--drive <盘符>` | 存放主题、壁纸、组件和网页壁纸运行库的磁盘：不是 Windows 所在磁盘时，位于 `<盘符>:\AnimeLogon`。程序都安装到 `C:\Program Files\AnimeLogon`。可移动磁盘、网络驱动器、FAT32 和 exFAT 磁盘，以及开机时 BitLocker 不会自动解锁的磁盘不能使用。更新安装时，主题留在原来的磁盘上。 |
| `--setup-in-app` | 与 `--quiet` 一起使用：只安装，不启用。首次打开 AnimeLogon 时由向导启用。 |

退出代码：`0` 安装成功，`1` 失败，`1223` 已取消。

**卸载程序**（安装目录中的 `uninstall.exe`）：

| 参数 | 说明 |
|---|---|
| `--quiet` | 不显示向导，卸载 AnimeLogon，保留主题、壁纸和设置。 |
| `--quiet --purge` | 同时删除主题、壁纸和设置。 |

退出代码：`0` 已卸载，`1` 有更改未能恢复，`1223` 已取消。

**AnimeLogon**（安装目录中的 `animelogon.exe`）：

| 参数 | 说明 |
|---|---|
| `--tray` | 显示系统托盘图标而不打开窗口。登录时由启动项以此参数运行。 |
| `--show switch`、`--show lock`、`--show feed` | 打开或切换到窗口，并定位到「启用 AnimeLogon」开关、当前主题的锁屏预览，或「组件数据」页。 |
| `--sandbox <文件夹>` | 打开一个使用 `<文件夹>` 中独立数据（主题、组件、设置）的窗口，用于测试。其中的导入不需要管理员批准，锁屏也不会使用这些数据。 |
| `<文件>.altheme` | 导入该主题包，与「导入…」相同；已有打开的窗口时，由该窗口导入。双击 .altheme 文件即以此方式运行 AnimeLogon。可与 `--sandbox` 同时使用。 |
| `<文件>.alcomp` | 将该组件包导入组件库，与「导入… › 组件」相同；已有打开的窗口时，由该窗口导入。双击 .alcomp 文件即以此方式运行 AnimeLogon。可与 `--sandbox` 同时使用。 |
| `<文件>.alplugin` | 在显示警告后安装该插件，与「设置 › 插件 › 安装插件」相同。双击 .alplugin 文件即以此方式运行 AnimeLogon。可与 `--sandbox` 同时使用。 |
| `--switch-on`、`--switch-off` | 启用或停用 AnimeLogon，与设置中的开关相同。需要管理员权限。退出代码：`0` 完成，`1` 失败，`4` 未以管理员身份运行。 |
| `--lock-feed`、`--unlock-feed` | 锁定「组件数据」页（锁定后窗口需以管理员权限才能打开此页），或解除锁定。需要管理员权限，退出代码同上。 |
| `call <命名空间> <操作> <文字>`、`call <命名空间> <操作> -` | 把文字（`-` 表示从标准输入读取）交给组件在 `<namespace>` 中声明的操作的处理函数，并打印它的回答。已登录用户会话中的任何程序都可以运行此命令；只有该组件的后台脚本正在运行时才有效，即组件显示在锁屏上的时候。退出代码：`0` 已回答，`1` 无法连接 AnimeLogon 服务，`2` 参数无法识别，`3` 无法读取文字或文字超过 64 KB，`4` 没有已安装的组件使用该命名空间或该操作，`5` 处理函数失败，`6` 该组件的后台脚本目前没有运行，`7` 调用过于频繁，请稍后重试，`8` 没有及时回答。参见[命令行](skills/animelogon-components/reference/format-2.md#namespace-cli)。 |
| `listen <命名空间> <事件> [--once]` | 逐行输出组件在其 `<namespace>` 的事件上发出的内容（每行一个 JSON），包括无人监听期间发出的。指定 `--once` 时输出第一个事件后退出。退出代码：`0` 已输出事件（`--once`），`1` 无法连接服务，`2` 参数无法识别。 |

**解析器**（安装目录中的 `parser.exe`，1.1 起），由 alc 调用。它以启动者的身份运行，从不写入 AnimeLogon 的数据。每条命令都接受 `--json`，以及 `--protocol <n>`：alc 通过 `parser hello` 与它协商的协议版本（[alcprotocol.h](common/include/animelogon/alcprotocol.h)）。

| 命令 | 说明 |
|---|---|
| `hello` | 它支持的协议版本、所属的 AnimeLogon 版本、能读取的格式（`formats.plugin` 是插件契约，只有能读插件的解析器才有：1.1.0 的没有），有语言服务器的解析器还会给出 `"lsp": true`。 |
| `check <路径>...` | 按导入的规则检查组件（`.xml`；文件夹、`component.alc` 或 `.alcomp`）、主题包（文件夹、`theme.xml` 或 `.altheme`）或插件（文件夹、`plugin.xml` 或 `.alplugin`）。文件夹中以点开头的内容不参与检查。每条诊断带有级别、文件和行号；`component.alc` 读不通时还带列号。 |
| `pack <文件夹> <输出>` | 检查组件、主题包或插件的文件夹并打包为 `.alcomp`、`.altheme` 或 `.alplugin`；同一个文件夹每次打出的包逐字节相同。 |
| `files <文件夹>` | 插件 `plugin.xml` 的 `<files>` 元素：文件夹中除 `plugin.xml` 外的每个文件，带大小和 SHA-256。 |
| `dev <文件夹> [--scratch <目录>] ...` | 开发会话：按锁屏的方式绘制组件的窗口和面板，脚本在锁屏使用的沙盒中运行，工作文件保存在 `<文件夹>\.alc\dev`。每个文件夹同时只有一个会话；其他程序通过管道 `\\.\pipe\AnimeLogon.Dev.<文件夹完整路径小写后 SHA-256 的前 16 位十六进制>` 操作它，只有启动会话的用户能打开；消息为 JSON-RPC 2.0，按语言服务器协议（LSP）的方式分帧。 |
| `shot <文件夹> <out.png> [--seconds <n>] [--wait <n>] ...` | 同样的会话，不显示窗口，运行几秒后保存画面；组件有 `<fetch>` 时最多再等 `--wait` 秒（默认 15），等每个 `<fetch>` 的第一次请求结束。 |
| `lsp` | stdin 和 stdout 上的语言服务器（语言服务器协议，LSP）：输入时就给出组件中的全部问题，部分问题可一键修复；补全元素、属性及其取值、数据，以及两种脚本各自可用的 Lua；悬停说明；输入参数时提示函数的调用方式；跳转到定义，跨组件各文件查找和重命名设置、Feed 模块与 Store 键；格式化；大纲。`alc lsp` 为编辑器启动它。 |
| `builtin [<id> [--lang <语言>] \| --check]`、`templates`、`template <名称> <文件夹>`、`schema`、`reference [--css] [--check] <文件>` | 内置组件的源码（加 `--lang` 时文字只保留一种语言）、新项目可用的模板、以 JSON 表示的各格式所接受的内容，以及组件技能中生成的参考表。 |

退出代码：`0` 完成，`1` 被拒绝（原因已输出），`2` 参数无法识别，`4` 不支持所请求的协议版本。

**alc**：`alc help` 列出全部命令。退出代码：`0` 完成，`1` 被拒绝，`2` 参数无法识别，`3` 没有可用的解析器（未安装 AnimeLogon、版本低于 1.1，或协议版本不兼容）。它依次在 `--parser`、`ALC_PARSER` 和已安装的 AnimeLogon 中查找解析器；`alc app` 依次在 `--app` 和 `ALC_APP` 中查找设置程序。

参数无法识别时，`animelogon.exe` 显示提示并以代码 `2` 退出。它是 Windows 程序：在 PowerShell 中需将其输出通过管道传出（`& animelogon.exe listen you.today ticked --once | Out-Host`），PowerShell 才会等待它结束并设置 `$LASTEXITCODE`。提权运行时的 `--commit-*` 与 `--remove-*` 参数用于安装或删除窗口已准备好的导入内容，格式见 [config/src/commit.h](config/src/commit.h)。Steam 版（规划中）的辅助程序 `animelogon-steam.exe` 使用的协议见 [steam/PROTOCOL.md](steam/PROTOCOL.md)。

### 文件位置

| 位置 | 内容 |
|---|---|
| `C:\Program Files\AnimeLogon\` | 程序、`uninstall.exe` 和第三方许可证（`licenses\`）。1.2.1 及更早的版本在选择其他磁盘时把程序放在 `<盘符>:\AnimeLogon\`，更新时会移过来。 |
| `<盘符>:\AnimeLogon\`（选择其他磁盘时） | 主题（`Library\`）、网页壁纸运行库（`web\`）和准备中的导入内容（`Import\`）。这个文件夹由安装程序建在磁盘根目录下，只有管理员可以修改。 |
| `C:\Program Files\AnimeLogon\web\`（选择其他磁盘时为 `<盘符>:\AnimeLogon\web\`） | 绘制网页壁纸的 `web.exe` 及其旁边的 Chromium Embedded Framework 运行库，约 355 MB。`web.exe` 在应用容器中运行，所以所有应用容器都可以读取这个文件夹。 |
| `<盘符>:\AnimeLogon\Import\`（选择其他磁盘时） | 导入网页壁纸和主题包时准备内容的地方，每个账户一个自己的文件夹，其他账户不能打开或列出。每次安装都会清空。选择 Windows 所在磁盘时，这个位置是 `%LOCALAPPDATA%\AnimeLogon\import\`。 |
| `%ProgramData%\AnimeLogon\web-runs\`（选择其他磁盘时为 `<盘符>:\AnimeLogon\Library\web-runs\`） | 网页壁纸的 `web.exe` 在锁屏上运行时写入的内容，每次运行一个文件夹，运行结束时删除。 |
| `%ProgramData%\AnimeLogon\settings.ini` | 全机设置：当前主题、多显示器、时钟、声音，以及对各主题的修改。每行一个 `键 = 值`，只含 id、枚举和带类型的值，不含路径或自由文本。键的说明见 [settings.h](common/include/animelogon/settings.h)。 |
| `%ProgramData%\AnimeLogon\themes\`、`components\`、`wallpapers\`（选择其他磁盘时为 `<盘符>:\AnimeLogon\Library\…`） | 已导入的主题、组件和壁纸，以及安装程序写入的默认主题壁纸。只有管理员可以写入，内容由 AnimeLogon 规范化后写入。 |
| `%ProgramData%\AnimeLogon\files\`（选择其他磁盘时为 `<盘符>:\AnimeLogon\Library\files\`） | 在设置程序中为背景音乐、问候语、文字和网页壁纸的文件设置选择的声音、字体、图片和视频文件，每个文件按其内容的 SHA-256 只保存一份（`<sha256>.wav`；字体按原文件为 `.ttf`、`.otf` 或 `.ttc`；图片和视频按原文件为 `.png`、`.jpg`、`.gif`、`.webp`、`.bmp`、`.mp4` 或 `.webm`），旁边的 `<sha256>.ini` 描述它。字体设置和网页壁纸的文件设置用这个 SHA-256 指定文件；其中的图片和视频只有网页壁纸的网页会打开。不再有主题使用的声音、图片和视频文件会被删除；字体文件会一直保留供所有主题使用，直到在「设置 › 字体」中删除，用过它的主题改用默认字体。只有管理员可以写入。 |
| `%ProgramData%\AnimeLogon\stills\`（选择其他磁盘时为 `<盘符>:\AnimeLogon\Library\stills\`） | 改过场景或网页壁纸设置的主题，以及场景里有按屏幕定位内容的主题，各有按这些设置渲染的静止画面（后者每种显示器比例一张），`<主题 id>-<哈希>.bmp`，锁屏和登录背景在场景或网页开始播放前显示它。由锁屏程序自己渲染，只有管理员可以写入。 |
| `%ProgramData%\AnimeLogon\plugins\`、`%ProgramData%\AnimeLogon\plugin-runs.ini` | 各已安装插件的程序在两次锁屏之间保存的内容，每个对应主题一个文件夹（`plugins\<插件 id>\<主题 id>\`），以及各插件的程序上次在锁屏界面上如何结束。只由锁屏程序写入。 |
| `%ProgramData%\AnimeLogon\scene-health.ini` | 各场景和网页壁纸在锁屏上的情况，`<壁纸 id>=<连续失败的锁屏次数>,<自上次有人在桌面以来失败过为 1，否则为 0>,<最后一次失败的时间>,<原因>`。失败过的壁纸在有人回到桌面之前只显示静止画面；连续 3 次后，直到别的壁纸显示过一次、或在主题页选择「重试」之前都只显示静止画面。由锁屏写入；「重试」删去该壁纸的一行。 |
| `%ProgramData%\AnimeLogon\gpu-preference` | 最后一个登录的人在 Windows 显示卡设置里给 AnimeLogon 选的显卡（`none`、`power_saving` 或 `high_performance`）。设置程序「性能」里的「显卡」（`render_gpu`）为「自动（跟随 Windows）」时，开机登录界面用这块显卡，锁屏用被锁账户自己选的那块；没有选（`none`）时用主显示器连接的显卡。由锁屏写入。 |
| `%ProgramData%\AnimeLogon\backend-health.ini` | 各组件后台连续崩溃或超时的次数，`<组件 id>=<次数>,<哈希>`；达到 3 次后不再启动，直到组件更新。由服务写入。 |
| `%ProgramData%\AnimeLogon\frontend-health.ini` | 各组件前端脚本的同类计数。由锁屏写入。 |
| `components\<组件 id>\keep.data`（在上面的组件文件夹里） | 组件前端脚本为下一次锁屏保存的内容（`keep`），每个放置一份。只有 SYSTEM 能读；由锁屏写入，随组件一起删除。 |
| `%ProgramData%\AnimeLogon\logs\` | 日志；`plugin-<插件 id>.log` 是插件程序写入的日志，`backends\<组件 id>.log` 是组件后台在开机登录界面上输出的内容，`frontends\<组件 id>.log` 是组件前端脚本输出的内容。组件的崩溃和超时各占一行（`backend failure …`、`frontend failure …`）。 |
| `%LOCALAPPDATA%\AnimeLogon\backends\` | 组件后台在你的锁屏上输出的内容，`<组件 id>.log`，以及其每次网络请求的记录。设置程序的组件库在组件详细信息的“疑难解答”中显示这些日志和最近一次崩溃。 |
| `components\<组件 id>\secret.data`（在上面的组件文件夹里） | 在“数据”页中为组件填写的令牌，已加密。只有 SYSTEM 能读；不会导出，随组件一起删除。 |
| 组件或主题包文件夹中的 `.alc\` | alc 的工作文件夹：`dev\` 与 `shot\`（会话的 store、崩溃计数、为开发填写的令牌，按你的帐户加密）、`app\`（`alc app` 使用的设置程序沙盒）和 `build\`（打好的包）。可以整个删除；`alc new` 会把它写进 `.gitignore`。 |
| `%LOCALAPPDATA%\AnimeLogon\dev\WebView2\` | `alc dev` 旁边面板的浏览器数据。 |
| `components\<组件 id>\pictures\`（在上面的组件文件夹里） | 组件从网络获取的图片，已转为普通位图，`<16 位十六进制>.bmp`。只有 SYSTEM 能读；由服务写入，组件数据不再引用时删除，不会导出，随组件一起删除。 |
| `components\<内置组件 id>\`（在上面的组件文件夹里） | 内置组件保存的数据（`store.data`、`private.data`、`keep.data`、`pictures\`），与已导入组件保存的数据相同；不含 `component.alc`，内置组件属于程序本身。首次写入数据时创建，不会导出，卸载 AnimeLogon 时删除。 |

## 从源码构建

环境要求：

- Visual Studio 2022 或更高版本，安装「使用 C++ 的桌面开发」工作负载（构建 ARM64 还需安装「MSVC ARM64 生成工具」）
- CMake 3.25 或更高版本
- Node.js 20 或更高版本（含 npm），用于打包设置程序的界面

```powershell
git clone https://github.com/helloyork/AnimeLogon.git
cd AnimeLogon
cmake --preset x64
cmake --build --preset x64-release
```

输出目录为 `build\<预设>\bin\<配置>\`。安装程序为其中的 `install.exe`。

| 配置预设 | 构建预设 |
|---|---|
| `x64` | `x64-debug`、`x64-release` |
| `arm64` | `arm64-debug`、`arm64-release` |

可选参数：

| 参数 | 说明 |
|---|---|
| `-DANIMELOGON_BUILD=<n>` | 写入版本信息的构建号，默认为 `0`。 |
| `-DANIMELOGON_VERSION_SUFFIX=<后缀>` | 写入版本号的预发布后缀，例如 `-beta1`，默认为空。 |
| `-DANIMELOGON_ARM64_PAYLOAD_DIR=<路径>` | 仅用于 x64 构建：ARM64 Release 构建的 `bin\Release` 目录。指定后，`install.exe` 同时包含 ARM64 版本，可在两种电脑上安装。 |
| `-DANIMELOGON_WEB_RUNTIME=ON` | 获取网页壁纸运行所需的 Chromium Embedded Framework 运行库：按构建的架构下载约 165 MB，并与 [cmake/CefRuntime.cmake](cmake/CefRuntime.cmake) 中的 SHA-256 核对。构建时把它放在 `web.exe` 旁边，`install.exe` 以压缩形式带上它。默认为 `OFF`：网页壁纸无法绘制。与 `ANIMELOGON_ARM64_PAYLOAD_DIR` 同用时，ARM64 构建也必须带上它。 |
| `-DANIMELOGON_CEF_DOWNLOADS=<路径>` | 下载内容的保存位置（或已有下载的位置），默认为构建目录中的 `cef-downloads`。 |
| `-DBUILD_TESTING=OFF` | 不构建测试和开发工具，默认为 `ON`。 |
| `-DCMAKE_GENERATOR_INSTANCE=<路径>` | 安装了多个 Visual Studio 时，指定使用哪一个。 |

运行测试（x64）：

```powershell
ctest --preset x64-release --output-on-failure
```

生成与发布版相同、同时包含两种架构的安装程序：先构建 ARM64，再在 x64 构建中指定 ARM64 的输出目录。

```powershell
cmake --preset arm64 -DANIMELOGON_WEB_RUNTIME=ON
cmake --build --preset arm64-release
cmake --preset x64 -DANIMELOGON_WEB_RUNTIME=ON -DANIMELOGON_ARM64_PAYLOAD_DIR="$PWD\build\arm64\bin\Release"
cmake --build --preset x64-release
```

## 路线图

规划中：

- Steam 版：通过 Steam 创意工坊浏览、下载和分享主题

## 参与贡献

- 拉取请求请提交到 `develop` 分支。`master` 只通过来自 `develop` 的拉取请求更新。
- CI 会为每个拉取请求构建 x64 和 ARM64 版本。
- 请勿提交视频或图片文件，也不要引入许可证与 MPL 2.0 不兼容的代码。
- 提交的贡献与其余代码一样，以 MPL 2.0 授权。
- 安全漏洞请按 [SECURITY.md](SECURITY.md) 的说明私下报告，不要提交到议题中。

## 许可证

Mozilla Public License 2.0 © 2026 Nomen (helloyork)。详见 [LICENSE](LICENSE)。0.1.0-alpha 及更早的版本以 MIT 许可证发布。

仓库中除 `vendor/`、`skills/animelogon-components/`、`skills/animelogon-scenes/` 以及地点列表 `res/places/places.bin` 以外的每个文件都适用以下声明：

> This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a
> copy of the MPL was not distributed with this file, You can obtain one at
> https://mozilla.org/MPL/2.0/.

组件 skill（`skills/animelogon-components/`，包括其中的示例）以 MIT 许可证授权，见其 [LICENSE](skills/animelogon-components/LICENSE)。内置组件的源码（`common/components/*.alc`）也可以按该许可证使用。由它们改出的组件不必采用 MPL。场景 skill（`skills/animelogon-scenes/`）同样以 MIT 许可证授权，见其 [LICENSE](skills/animelogon-scenes/LICENSE)。

`res/places/places.bin` 是组件的地点设置搜索所用的地点列表，由 [GeoNames](https://www.geonames.org/) 的数据生成，以知识共享署名 4.0（CC BY 4.0）许可证授权。它随 AnimeLogon 一起安装，声明安装为 `licenses\GeoNames.txt`。见 [NOTICE.txt](res/places/NOTICE.txt)。

`vendor/webview2` 中包含 Microsoft Edge WebView2 SDK 的头文件和加载器（BSD 3-Clause），加载器 `WebView2Loader.dll` 随 AnimeLogon 一起安装。

`vendor/thorvg` 包含 ThorVG 1.1.2（MIT）和其内嵌 RapidJSON 的许可证。场景沙箱 `scene.exe` 链接 ThorVG，`parser.exe` 也链接它，用来像导入时一样绘制组件中的 Lottie 图片。来源与构建范围见 [SOURCE.md](vendor/thorvg/SOURCE.md)。

`vendor/directxtex` 包含 DirectXTex（MIT）中把图片压缩成 BC7、BC4 的部分，导入场景时用它把场景里的图片转成显卡纹理。来源与构建范围见 [SOURCE.md](vendor/directxtex/SOURCE.md)。

`vendor/lua` 包含 Lua 5.4.9（MIT），在沙箱进程 `backend.exe` 中运行组件的后台脚本、在沙箱进程 `frontend.exe` 中运行组件的前端脚本，设置程序也用它检查组件的脚本能否编译。来源与构建范围见 [SOURCE.md](vendor/lua/SOURCE.md)。

`vendor/yoga` 包含 Yoga 3.2.2（MIT），锁屏、设置程序和 `parser.exe` 用它排列格式 2 组件中的方框。来源见 [SOURCE.md](vendor/yoga/SOURCE.md)。

`vendor/cef` 包含 Chromium Embedded Framework（CEF）的头文件和 C++ 包装层（BSD 3-Clause），在沙箱中绘制网页壁纸的 `web.exe` 由它构建。`web.exe` 加载的运行库（`libcef.dll` 及其旁边的文件）是 CEF 自己构建的 Chromium：它不在仓库中，构建时获取（`ANIMELOGON_WEB_RUNTIME`），安装在 `web\` 中；CEF 的许可证安装为 `licenses\CEF.txt`，Chromium 的第三方声明安装为 `licenses\CREDITS.html`。见 [README.md](vendor/cef/README.md)。

`vendor/psl` 包含公共后缀列表（Public Suffix List，MPL 2.0）。设置程序、`parser` 和联网进程 `fetcher.exe` 用它拒绝通配符覆盖整个公共后缀（例如 `*.com`）的组件网络条目。来源见 [SOURCE.md](vendor/psl/SOURCE.md)。

设置程序的界面打包了 React、Fluent UI 等 npm 包（MIT）。构建时会生成这些包的名称、版本和许可证文本。

以上第三方许可证和声明（包括 DirectXTex 和 Yoga 的）随程序安装在安装目录的 `licenses` 文件夹中，也可以在 AnimeLogon 的「设置」中打开「第三方声明」查看。
