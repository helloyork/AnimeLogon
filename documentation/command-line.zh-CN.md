# 命令行

[English](command-line.md) · [文档](README.zh-CN.md)

- [安装程序](#安装程序)
- [卸载程序](#卸载程序)
- [AnimeLogon](#animelogon)
- [解析器](#解析器)
- [alc](#alc)

## 安装程序

`AnimeLogon-<版本>-setup.exe`，源码构建中为 `install.exe`。

| 参数 | 说明 |
|---|---|
| `--quiet` | 不显示向导，结果输出到控制台。在脚本中使用 `start /wait`。 |
| `--lang <语言>` | 语言：`zh-Hans`、`zh-Hant`、`en` 或 `ja`。 |
| `--dir <路径>` | `C:\Program Files` 中用于安装程序的文件夹，或其他本地磁盘上用于存放主题的 `<盘符>:\AnimeLogon`（程序安装在 `C:\Program Files\AnimeLogon`）。新安装的默认位置为 `C:\Program Files\AnimeLogon`，更新时保留现有位置。 |
| `--drive <盘符>` | 存放主题、壁纸、组件和网页壁纸运行库的磁盘（非 Windows 所在磁盘时为 `<盘符>:\AnimeLogon`）。程序安装在 `C:\Program Files\AnimeLogon`。不支持可移动磁盘、网络驱动器、FAT32 和 exFAT 磁盘，以及启动时 BitLocker 不自动解锁的磁盘。更新时保留现有磁盘。 |
| `--setup-in-app` | 与 `--quiet` 一起使用：仅安装，不启用。首次打开 AnimeLogon 时由向导启用。 |

| 退出代码 | 含义 |
|---|---|
| `0` | 安装成功 |
| `1` | 失败 |
| `1223` | 已取消 |

## 卸载程序

安装文件夹中的 `uninstall.exe`。

| 参数 | 说明 |
|---|---|
| `--quiet` | 不显示向导。保留主题、壁纸和设置。 |
| `--quiet --purge` | 同时删除主题、壁纸、设置，以及在 Editor 中保存的预设。「文档」中的工程保留。 |

| 退出代码 | 含义 |
|---|---|
| `0` | 卸载成功 |
| `1` | 部分更改无法恢复 |
| `1223` | 已取消 |

## AnimeLogon

安装文件夹中的 `animelogon.exe`。

| 参数 | 说明 |
|---|---|
| `--tray` | 显示系统托盘图标，不打开窗口。由启动项使用。 |
| `--show switch` | 打开窗口并定位到「启用 AnimeLogon」开关。 |
| `--show lock` | 打开当前主题的锁屏预览。 |
| `--show feed` | 打开「数据」页。 |
| `--sandbox <文件夹>` | 打开使用 `<文件夹>` 中独立主题、组件和设置的窗口。导入无需管理员批准，且不影响锁屏。 |
| `<文件>.altheme` | 导入主题包。 |
| `<文件>.alcomp` | 将组件包导入组件库。 |
| `<文件>.alplugin` | 显示警告后安装插件。 |
| `--switch-on`、`--switch-off` | 启用或停用 AnimeLogon。需要管理员权限。 |
| `--lock-feed`、`--unlock-feed` | 锁定「数据」页，或解除锁定。锁定后，设置程序须经管理员批准才能打开该页。锁定仅作用于该页：已登录用户运行的程序仍可通过 AnimeLogon 服务读取和更改组件数据。需要管理员权限。 |
| `call <命名空间> <操作> <文字>` | 调用组件的操作。见 [call](#call)。 |
| `listen <命名空间> <事件> [--once]` | 输出组件的事件。见 [listen](#listen)。 |

文件参数使用已打开的窗口（如有），并可与 `--sandbox` 同时使用。`--show` 会将已打开的窗口切换到前台。

| 退出代码 | 含义 |
|---|---|
| `0` | 完成 |
| `1` | 失败 |
| `2` | 参数无法识别 |
| `4` | `--switch-on`、`--switch-off`、`--lock-feed`、`--unlock-feed`：未以管理员身份运行 |

`--commit-*` 和 `--remove-*` 参数供内部以管理员权限安装或删除已准备的导入内容，见 [commit.h](../config/src/commit.h)。

### call

```
animelogon.exe call <命名空间> <操作> <文字>
animelogon.exe call <命名空间> <操作> -
```

将文字（`-` 表示标准输入）传递给组件在 `<namespace>` 中声明的操作的处理函数，并输出其回答。已登录用户会话中的任何程序均可调用，但仅在组件的后台脚本运行时有效，即组件显示在锁屏上时。见组件格式中的[命令行](../skills/animelogon-components/reference/format-2.md#namespace-cli)（英文）。

| 退出代码 | 含义 |
|---|---|
| `0` | 已回答 |
| `1` | 无法连接 AnimeLogon 服务 |
| `2` | 参数无法识别 |
| `3` | 无法读取文字，或文字超过 64 KB |
| `4` | 已安装的组件中没有该命名空间或操作 |
| `5` | 处理函数失败 |
| `6` | 组件的后台脚本未运行 |
| `7` | 调用过于频繁，请稍后重试 |
| `8` | 回答超时 |

### listen

将组件在其 `<namespace>` 的事件上发出的内容逐条输出，每条为一行 JSON，包括无监听者期间发出的事件。使用 `--once` 时，输出第一个事件后退出。

| 退出代码 | 含义 |
|---|---|
| `0` | 已输出事件（`--once`） |
| `1` | 无法连接 AnimeLogon 服务 |
| `2` | 参数无法识别 |

`animelogon.exe` 是 Windows 应用程序。如需 PowerShell 等待其结束并设置 `$LASTEXITCODE`，请通过管道传递其输出：

```powershell
& animelogon.exe listen you.today ticked --once | Out-Host
```

## 解析器

安装文件夹中的 `parser.exe`，包含在 AnimeLogon 1.1 及更高版本中，由 alc 调用。解析器以调用者的权限运行，不写入 AnimeLogon 的数据。

所有命令均支持 `--json` 和 `--protocol <n>`，后者为通过 `parser hello` 协商的协议版本（[alcprotocol.h](../common/include/animelogon/alcprotocol.h)）。

| 命令 | 说明 |
|---|---|
| `hello` | 输出支持的协议版本、AnimeLogon 版本和支持的格式。支持插件时（AnimeLogon 1.2 及更高版本）包含 `formats.plugin`，包含语言服务器时输出 `"lsp": true`。 |
| `check <路径>...` | 按导入规则验证组件（`.xml`、文件夹、`component.alc` 或 `.alcomp`）、主题包（文件夹、`theme.xml` 或 `.altheme`）和插件（文件夹、`plugin.xml` 或 `.alplugin`）。忽略文件夹中名称以点开头的内容。每条诊断包含级别、文件和行号，`component.alc` 的语法错误还包含列号。 |
| `pack <文件夹> <输出>` | 验证文件夹并打包为 `.alcomp`、`.altheme` 或 `.alplugin`。输出可重现：相同文件夹的打包结果逐字节一致。 |
| `files <文件夹>` | 输出 `plugin.xml` 的 `<files>` 元素：文件夹中除 `plugin.xml` 外的所有文件及其大小和 SHA-256。 |
| `dev <文件夹> [--scratch <目录>] ...` | 启动开发会话，包含组件窗口和面板。见[开发会话](#开发会话)。 |
| `shot <文件夹> <out.png> [--seconds <n>] [--wait <n>] ...` | 不显示窗口，运行会话数秒后保存图像。组件包含 `<fetch>` 时，最多再等待 `--wait` 秒（默认 15），直到每个 `<fetch>` 的首次请求结束。 |
| `lsp` | 在标准输入和输出上运行语言服务器（Language Server Protocol）：诊断、快速修复、补全、悬停说明、签名提示、定义、引用、重命名、格式化和大纲。 |
| `builtin [<id> [--lang <语言>] \| --check]` | 列出内置组件，或输出其中一个的源码；`--lang` 仅保留一种语言的文字。 |
| `templates`、`template <名称> <文件夹>` | 列出项目模板，或从模板创建项目。 |
| `schema` | 以 JSON 输出各格式接受的内容。 |
| `reference [--css] [--check] <文件>` | 生成组件 Agent Skill 的参考表。 |

| 退出代码 | 含义 |
|---|---|
| `0` | 完成 |
| `1` | 被拒绝，原因已输出 |
| `2` | 参数无法识别 |
| `4` | 不支持该协议版本 |

### 开发会话

每个文件夹同时只能运行一个会话，工作文件保存在 `<文件夹>\.alc\dev`。其他程序通过命名管道连接，仅会话所属用户可以打开：

```
\\.\pipe\AnimeLogon.Dev.<id>
```

`<id>` 为文件夹完整路径转换为小写后，其 SHA-256 的前 16 位十六进制数字。消息采用 JSON-RPC 2.0，分帧方式与 Language Server Protocol 相同。

## alc

`alc help` 列出全部命令。概述见 [alc](authoring.zh-CN.md#alc)。

| 退出代码 | 含义 |
|---|---|
| `0` | 完成 |
| `1` | 被拒绝 |
| `2` | 参数无法识别 |
| `3` | 没有兼容的解析器：未安装 AnimeLogon、版本低于 1.1，或协议版本不受支持 |

| 查找对象 | 顺序 |
|---|---|
| 解析器 | `--parser`、`ALC_PARSER`、已安装的 AnimeLogon |
| `alc app` 使用的 AnimeLogon | `--app`、`ALC_APP`、已安装的 AnimeLogon |

## Steam 版

规划中的 Steam 版的辅助程序 `animelogon-steam.exe` 使用 [PROTOCOL.md](../steam/PROTOCOL.md) 中描述的协议。
