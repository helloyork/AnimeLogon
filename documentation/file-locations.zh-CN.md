# 文件位置

[English](file-locations.md) · [文档](README.zh-CN.md)

`<主题库>` 表示存放导入内容的文件夹，位于安装时选择的磁盘上：

- Windows 所在磁盘：`%ProgramData%\AnimeLogon\`
- 其他磁盘：`<盘符>:\AnimeLogon\Library\`

除另有说明外，`%ProgramData%\AnimeLogon\` 和 `<盘符>:\AnimeLogon\` 中的文件夹仅管理员和系统可以写入。

## 程序

| 位置 | 内容 |
|---|---|
| `C:\Program Files\AnimeLogon\` | 程序、`uninstall.exe`、第三方许可证（`licenses\`）和 Editor 的示例（`examples\`）。在 1.2.1 及更早版本中选择其他磁盘时为 `<盘符>:\AnimeLogon\`，更新时移至此处。 |
| `C:\Program Files\AnimeLogon\web\` 或 `<盘符>:\AnimeLogon\web\` | 网页壁纸运行库：`web.exe` 和 Chromium Embedded Framework，约 355 MB。`web.exe` 在应用容器中运行，因此所有应用容器均可读取。 |
| `C:\Program Files\AnimeLogon\video\` | HDR 视频解码程序：`video.exe` 及其加载的 FFmpeg 库，约 3 MB。`video.exe` 在应用容器中运行，因此所有应用容器均可读取。 |

## 设置

| 位置 | 内容 |
|---|---|
| `%ProgramData%\AnimeLogon\settings.ini` | 全机设置：当前主题、多显示器、时钟、声音，以及对各主题的修改。每行一个 `键 = 值`，仅包含 id、选项和带类型的值。各键的说明见 [settings.h](../common/include/animelogon/settings.h)。 |

## 主题库

| 位置 | 内容 |
|---|---|
| `<主题库>\themes\`、`components\`、`wallpapers\` | 已导入的主题、组件和壁纸（规范化后），以及默认主题的壁纸。 |
| `<主题库>\files\` | 为背景音乐、问候、文字和网页壁纸设置选择的声音、字体、图片和视频文件，以及主题图层的形状。每个文件仅保存一份，文件名为 `<sha256>.<扩展名>`，由 `<sha256>.ini` 描述。不再使用的声音、图片和视频文件自动删除。字体文件保留至在「设置 › 字体」中删除，删除后相关主题使用默认字体。 |
| `<主题库>\stills\` | 场景或网页壁纸启动前显示的静态图像，`<主题 id>-<哈希>.bmp`。为修改过场景或网页壁纸设置的主题，以及按屏幕定位内容的场景生成；后者为每种显示器比例生成一张。场景随一天中的时刻、日期或电量变化的主题，另为每种显示器比例生成一张，并随场景变化重新绘制。 |
| `<主题库>\web-runs\` | `web.exe` 在锁屏上写入的文件，每次运行使用一个文件夹，运行结束时删除。 |

### 组件数据

位于 `<主题库>\components\<组件 id>\`。内置组件以相同方式保存数据，但不包含 `component.alc`。组件数据仅 SYSTEM 可读，不会导出，随组件一起删除；内置组件的数据在卸载 AnimeLogon 时删除。

| 文件 | 内容 |
|---|---|
| `keep.data` | 前端脚本在两次锁屏之间保留的数据（`keep`），每个放置位置单独保存。 |
| `secret.data` | 在「数据」页中填写的令牌，已加密。组件在所有账户的锁屏上使用这些令牌，因此使用此电脑的其他人可能获取它们。 |
| `pictures\` | 从网络获取的图片，保存为 `<16 位十六进制>.bmp`，不再引用时删除。 |
| `store.data`、`private.data` | 组件存储的数据。 |

## Editor

| 位置 | 内容 |
|---|---|
| `文档\AnimeLogon\Projects\` | 工程，每个工程一个文件夹；可以选择其他位置。卸载 AnimeLogon 时保留。 |
| `%LOCALAPPDATA%\AnimeLogon\presets\` | 用户保存的预设。卸载时如果选择删除主题和设置，则在该用户下次登录时一并删除。 |
| `%LOCALAPPDATA%\AnimeLogon\projects.txt` | 最近打开的工程。 |
| `%LOCALAPPDATA%\AnimeLogon\built.ini` | 主题库中由各工程生成的主题、由各工程发布的 Steam 创意工坊条目，以及当时工程所在的文件夹。再次生成时只替换这些主题。 |

## 状态

位于 `%ProgramData%\AnimeLogon\`。

| 文件 | 内容 |
|---|---|
| `scene-health.ini` | 场景和网页壁纸的失败记录：`<壁纸 id>=<连续失败的锁屏次数>,<上次进入桌面后失败过为 1，否则为 0>,<最后一次失败的时间>,<原因>`。失败后显示静态图像，直到下次进入桌面；连续失败三次后，直到显示过其他壁纸或在主题页中选择「重试」。 |
| `backend-health.ini` | 组件后台脚本连续崩溃或超时的次数：`<组件 id>=<次数>,<哈希>`。达到三次后停止启动，直到组件发生更改。 |
| `frontend-health.ini` | 前端脚本的同类记录。 |
| `plugins\<插件 id>\<主题 id>\` | 插件程序保留的数据。 |
| `plugin-runs.ini` | 各插件程序上次在锁屏上运行的结果。 |
| `gpu-preference` | 最后登录的用户在 Windows 中为 AnimeLogon 设置的显卡首选项：`none`、`power_saving` 或 `high_performance`。「设置 › 性能 › 显卡」（`render_gpu`）为「自动（跟随 Windows）」时，用于开机登录界面；锁屏使用被锁定会话的用户的首选项。值为 `none` 时，使用连接主显示器的显卡。 |

## 日志

| 位置 | 内容 |
|---|---|
| `%ProgramData%\AnimeLogon\logs\` | AnimeLogon 的日志。 |
| `logs\plugin-<插件 id>.log` | 插件程序的输出。 |
| `logs\backends\<组件 id>.log` | 后台脚本在开机登录界面上的输出。 |
| `logs\frontends\<组件 id>.log` | 前端脚本的输出。 |
| `%LOCALAPPDATA%\AnimeLogon\app.log`、`editor.log` | 设置程序和 Editor 的日志。 |
| `%LOCALAPPDATA%\AnimeLogon\backends\<组件 id>.log` | 后台脚本在当前用户锁屏上的输出和网络请求。 |

脚本的崩溃和超时记录为 `backend failure …` 和 `frontend failure …`。组件库在组件详细信息的「疑难解答」中显示这些日志和最近一次崩溃。

## 临时文件

| 位置 | 内容 |
|---|---|
| `%LOCALAPPDATA%\AnimeLogon\import\` 或 `<盘符>:\AnimeLogon\Import\` | 准备中的导入内容。后者用于网页壁纸和主题包，每个账户使用单独的文件夹，其他账户无法打开或列出。每次安装时清空；导入意外中断后残留的文件超过一天后，在打开设置窗口时删除。 |
| `%LOCALAPPDATA%\AnimeLogon\restore-lock-screen.ps1` | 卸载 AnimeLogon 时，为仍需恢复锁屏图片的账户写入；如果选择删除主题和设置，也为仍留有 AnimeLogon 数据的账户写入。在该账户下次登录时以该账户身份运行一次，并首先删除自身。账户的 `AppData`、`AppData\Local` 或 `AnimeLogon` 文件夹是链接时不写入。 |

## 开发

| 位置 | 内容 |
|---|---|
| 项目文件夹中的 `.alc\` | alc 的工作文件夹：`dev\` 和 `shot\`（会话数据，包括已加密的开发令牌）、`app\`（`alc app` 的沙盒）和 `build\`（打包结果）。可以删除。`alc new` 会将其添加到 `.gitignore`。 |
| `%LOCALAPPDATA%\AnimeLogon\dev\WebView2\` | `alc dev` 面板的浏览器数据。 |
