# 对系统的更改

[English](system-changes.md) · [文档](README.zh-CN.md)

首次安装时，安装程序会说明下表中的前两项更改，并在确认后继续。Windows 锁屏已关闭时（例如更新 AnimeLogon 时）不再确认。

## 停用或卸载时恢复的更改

| 更改 | 说明 |
|---|---|
| 关闭 Windows 锁屏 | AnimeLogon 显示锁屏的必要条件。Windows 聚焦和锁屏小组件不可用。 |
| 替换登录界面背景 | 已登录账户的锁屏图片设为当前主题的画面，并关闭该账户的 Windows 聚焦。在 Windows 设置中选择的图片会被替换。 |
| 删除 `DisableLogonBackgroundImage` | 该 Windows 策略使登录界面显示纯色而不显示背景。如已设置，则记录其值并删除该策略。 |
| 设置 `DisableAutomaticRestartSignOn` | 因 Windows 更新等原因重启后，Windows 显示登录界面，不再自动登录并锁定。由「设置 › 常规 › 重启后显示登录界面」控制，默认开启。 |
| 设置 `PersonalizationCSP` 锁屏图片 | 仅在「设置 › 常规 › 所有账户使用同一登录背景」开启时设置，默认关闭。Windows 在所有账户的登录界面显示主题画面，优先于各账户自己的锁屏图片。更换主题或修改主题设置时图片随之更换，插件切换场景时不更换。已有的值会先记录。 |

对于锁屏图片和 Windows 聚焦，已登录的账户立即恢复，其他账户在下次登录时恢复。

## 随 AnimeLogon 安装的内容

| 内容 | 说明 | 停用时 | 卸载时 |
|---|---|---|---|
| Windows 服务 **AnimeLogon** | 显示锁屏。以本地系统账户运行，随 Windows 启动。 | 停止，改为手动启动 | 删除 |
| 启动项 | 登录时显示系统托盘图标，对所有账户生效。可在任务管理器的「启动应用」中禁用。 | 保留 | 删除 |
| 文件类型 | `.altheme`、`.alcomp` 和 `.alplugin` 使用 AnimeLogon 打开，对所有账户生效。 | 保留 | 删除 |
| 网页壁纸运行库 | `web.exe` 和 Chromium Embedded Framework，约 355 MB。应用容器对该文件夹具有读取权限。 | 保留 | 删除 |
| Microsoft Edge WebView2 运行时 | 用于显示 AnimeLogon 窗口。Windows 11 已包含；缺少时，安装程序从 `go.microsoft.com` 下载 Microsoft 的安装程序，验证 Microsoft 签名后运行。 | 保留 | 保留（其他应用共用） |

## 冲突的程序

如果已知会在登录界面上与 AnimeLogon 冲突的程序正在使用，安装程序会将其停用。该程序不会被卸载，卸载 AnimeLogon 后仍保持停用状态。

## 存储位置

程序安装在 `C:\Program Files\AnimeLogon`，以便锁屏在 Windows 启动后立即可用。导入的视频、图片和主题保存在安装时选择的磁盘上：

- Windows 所在磁盘：`%ProgramData%\AnimeLogon`
- 其他磁盘：`<盘符>:\AnimeLogon\Library`

如需更换磁盘，请卸载 AnimeLogon 后重新安装。卸载时保留的主题留在原磁盘上。详见[文件位置](file-locations.zh-CN.md)。

## 网页壁纸

网页壁纸在锁屏和登录界面上运行网页。网页可能来自互联网，例如 Wallpaper Engine 的网页壁纸。网页在 `web.exe` 中运行，并受以下沙盒限制：

- 应用容器，不能访问网络，也不能访问自身以外的文件
- 独立的桌面
- 最多使用 3 GB 内存和一半的处理器
