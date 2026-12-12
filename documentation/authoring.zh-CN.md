# 组件、主题与插件开发

[English](authoring.md) · [文档](README.zh-CN.md)

## 文件格式

| 格式 | 说明 | 参考（英文） |
|---|---|---|
| 组件格式 2：包含 `component.alc` 的文件夹，打包为 `.alcomp` | 绘制在壁纸之上的内容。采用类 HTML 标记和 CSS 子集，原生渲染。支持 Lua 脚本、网络访问和交互。 | [格式 2](../skills/animelogon-components/reference/format-2.md)、[CSS](../skills/animelogon-components/reference/css.md) |
| 组件格式 1：`.xml` | AnimeLogon 1.0 的组件格式，仍受支持。 | [格式 1](../skills/animelogon-components/reference/component-format.md)、[属性](../skills/animelogon-components/reference/attributes.md) |
| 主题：`theme.xml`，打包为 `.altheme` | 包含一个壁纸和最多 64 个组件。主题包为不压缩的 zip 文件，包含主题的壁纸、组件、音乐和字体文件。 | [主题与主题包](../skills/animelogon-components/reference/theme-package.md) |
| 网页壁纸：包含网页的文件夹，在主题包中为 `wallpaper.alweb` | 作为壁纸显示的网页。接收设置的方式与 Wallpaper Engine 相同（`settings.xml`，由 `project.json` 生成）。在无网络访问的沙盒中运行。 | [网页壁纸](../skills/animelogon-components/reference/theme-package.md#web-wallpapers-wallpaperalweb) |
| 场景壁纸：`.alscene` | 使用 XML 描述的动态壁纸。当前版本不支持导入。 | [场景格式](../skills/animelogon-scenes/reference/scene-format.md) |
| 插件：`.alplugin` | 由插件自身的程序绘制的锁屏画面。契约版本为 `1`。 | [插件格式](../skills/animelogon-plugins/reference/plugin-format.md)、[引擎](../skills/animelogon-plugins/reference/engine.md) |

### 组件格式 2 与网页技术

格式 2 的语法类似 HTML 和 CSS，但组件不是网页。`component.alc` 由 AnimeLogon 自行解析，并使用 Direct2D 绘制，不包含浏览器引擎、DOM 或 JavaScript，脚本使用 Lua 编写。仅支持参考文档中列出的元素和 CSS 属性，其他内容在导入时会被拒绝。

网页壁纸是网页，在 Chromium Embedded Framework 中运行。

### 主题的格式版本

`theme.xml` 声明涵盖其内容的最低版本：

| `format` | 内容 |
|---|---|
| `3` | 图层 |
| `2` | 背景音乐、问候、署名、焦点、非默认的交叉淡化、超过 8 个组件、网页壁纸、格式 2 的组件、`clock`、`battery`、`media`、`countdown`、`spectrum` 以外的内置组件，或 AnimeLogon 1.0 不支持的设置 |
| `1` | 其他内容。可由 AnimeLogon 1.0 读取。 |

AnimeLogon 拒绝无法识别的元素和属性。使用了较新版本功能的文件无法在较早的版本中导入。

## alc

[`alc`](../alc) 是用于开发组件、主题包和插件的命令行工具。需要 AnimeLogon 1.1 或更高版本（插件需要 1.2 或更高版本），并使用已安装版本的解析器（`parser.exe`），因此检查结果与导入时一致。

```powershell
irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 | iex
alc new my-clock --template clock
cd my-clock
alc dev
```

| 命令 | 说明 |
|---|---|
| `alc new` | 从模板创建项目。`alc templates` 列出可用模板。 |
| `alc dev` | 在桌面上以锁屏的方式显示组件，脚本在相同的沙盒中运行，保存文件后自动重新加载。面板显示 store、组件数据、命名空间调用、请求和脚本输出。 |
| `alc check` | 按导入规则验证项目。 |
| `alc shot` | 不打开窗口，保存组件的图像。 |
| `alc app` | 在 AnimeLogon 的沙盒窗口中打开打包结果。 |
| `alc pack` | 在 `.alc\build\` 中生成包。 |
| `alc files` | 生成 `plugin.xml` 的 `<files>` 元素。 |
| `alc update` | 更新 alc。 |

`alc dev` 所在的终端接受会话命令（`feed`、`secret`、`call`、`listen`、`reload`、`shot`、`quit`，使用 `help` 列出），也可以在其他终端中以 `alc dev <命令>` 的形式执行。

无法访问 GitHub 时，将 `ALC_MIRROR` 设为 `alc-latest` 发布版的镜像地址。详见[安装与更新](../alc/README.md#installing-and-updating)（英文）。

使用源码构建的解析器时，将 `ALC_PARSER` 设为 `build\x64\bin\Release\parser.exe`。源码构建还包含 `skin_preview`，用于将组件渲染到图片上。

## VS Code 扩展

[扩展](../editors/vscode)以 `.vsix` 文件的形式随每个 alc 正式版发布。提供 `component.alc` 的语法高亮和代码片段、保存时诊断，以及预览、截图、打包和在 AnimeLogon 中打开的命令。需要安装 alc。

## Agent Skill

[`skills`](../skills) 中的文件夹是供 Claude Code 等 AI 编程助手使用的 Agent Skill，也可作为手动开发的参考。安装时，将相应文件夹复制到助手的技能目录（Claude Code 为 `%USERPROFILE%\.claude\skills\`）。

| Skill | 内容 |
|---|---|
| [`animelogon-components`](../skills/animelogon-components) | 组件、主题和网页壁纸 |
| [`animelogon-plugins`](../skills/animelogon-plugins) | 插件契约：`.alplugin`、`plugin.xml`，以及引擎的命令行、共享内存、帧传递和各阶段 |
| [`animelogon-scenes`](../skills/animelogon-scenes) | 场景壁纸 |

## 沙盒测试

`animelogon.exe --sandbox <文件夹>` 打开使用独立主题、组件和设置的窗口。在沙盒中导入无需管理员批准，且不影响锁屏。

## 插件安全

插件程序在登录界面上以 SYSTEM 身份运行，可完全控制电脑。插件在「设置 › 插件」中安装，安装前显示警告并需要管理员批准。AnimeLogon 不验证插件的作者。
