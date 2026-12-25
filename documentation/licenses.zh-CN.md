# 许可证

[English](licenses.md) · [文档](README.zh-CN.md)

## AnimeLogon

除下文所列内容外，AnimeLogon 以 [Mozilla Public License 2.0 附加 Commons Clause](../LICENSE) 授权。

- 允许使用、修改和免费再分发，包括在公司内部使用。
- 不得出售 AnimeLogon，也不得出售价值完全或实质上来自 AnimeLogon 的产品或服务。
- 分发修改过的 AnimeLogon 文件时，必须以相同的许可证提供其源代码。

以上为摘要，以[许可证](../LICENSE)原文为准。

| 版本 | 许可证 |
|---|---|
| 1.4.0 及更高版本 | MPL 2.0，附加 Commons Clause |
| 1.0.0 至 1.3.x | MPL 2.0 |
| 0.1.0-alpha 及更早版本 | MIT |

以下内容另有许可证，不附加 Commons Clause：

| 内容 | 许可证 |
|---|---|
| `skills/animelogon-components/`，包括其中的示例 | [MIT](../skills/animelogon-components/LICENSE) |
| `skills/animelogon-scenes/` | [MIT](../skills/animelogon-scenes/LICENSE) |
| 内置组件的源码 `common/components/*.alc` | AnimeLogon 的许可证，或组件 Agent Skill 的 MIT 许可证 |
| `res/places/places.bin`，地点设置使用的地点列表 | [CC BY 4.0](../res/places/NOTICE.txt)，基于 [GeoNames](https://www.geonames.org/) 的数据 |
| `res/examples/`，Editor 的示例 | [CC0 1.0](../res/examples/NOTICE.txt)，照片作者为 Brigitta Schneiter、CangemiY 和 Gabriel Santiago |

基于该 Agent Skill 或内置组件制作的组件不要求采用 AnimeLogon 的许可证，可以出售。

## 名称和 Logo

AnimeLogon 的名称、中文名「锁屏引擎」和 Logo 不在上述许可证的授权范围内。`res/animelogon.ico`、`res/animelogon.svg` 和 `res/readme/banner.png` 保留所有权利。以下条款适用于两个名称。

- 可以使用名称和 Logo 指代 AnimeLogon，例如在文章、视频和教程中。
- 可以随未修改的 AnimeLogon 一起分发。
- 分发修改版时，必须更换名称和 Logo，且不得使人误认为是官方版本。

## 第三方软件

| 文件夹 | 软件 | 许可证 | 用途 |
|---|---|---|---|
| [`vendor/webview2`](../vendor/webview2) | Microsoft Edge WebView2 SDK：头文件和加载器 | BSD 3-Clause | 设置程序的窗口。`WebView2Loader.dll` 随 AnimeLogon 安装。 |
| [`vendor/thorvg`](../vendor/thorvg/SOURCE.md) | ThorVG 1.1.4，包含 RapidJSON | MIT | `scene.exe` 和 `parser.exe` 中的 Lottie 动画 |
| [`vendor/directxtex`](../vendor/directxtex/SOURCE.md) | DirectXTex：BC7 和 BC4 压缩 | MIT | 导入场景时的纹理压缩 |
| [`vendor/lua`](../vendor/lua/SOURCE.md) | Lua 5.4.9 | MIT | `backend.exe` 和 `frontend.exe` 中的组件脚本；设置程序中的脚本验证 |
| [`vendor/yoga`](../vendor/yoga/SOURCE.md) | Yoga 3.2.2 | MIT | 格式 2 组件的布局 |
| [`vendor/cef`](../vendor/cef/README.md) | Chromium Embedded Framework：头文件和 C++ 包装层 | BSD 3-Clause | `web.exe` 中的网页壁纸 |
| [`vendor/ffmpeg`](../vendor/ffmpeg/README.md) | FFmpeg 9.1：libavcodec、libavformat 和 libavutil，仅包含 AV1 和 VP9 解码器 | [LGPL 2.1 或更高版本](../vendor/ffmpeg/COPYING.LGPLv2.1) | `video.exe` 中 HDR 视频壁纸的解码 |
| [`vendor/psl`](../vendor/psl/SOURCE.md) | Public Suffix List | MPL 2.0 | 验证组件网络条目中的通配符 |
| [`render/shaders/lens.hlsl`](../render/shaders/lens.hlsl) | 参照 [liquid-glass](https://github.com/bilalgursen/liquid-glass) 的公式 | [MIT](../render/shaders/liquid-glass.LICENSE.txt) | 液态玻璃材质的折射 |
| npm 包 | React、Fluent UI 等 | MIT 等 | 设置程序的界面。构建时生成包含许可证文本的列表。 |

Chromium Embedded Framework 运行库不在本仓库中，在构建时下载（`ANIMELOGON_WEB_RUNTIME`），并安装在 `web\` 中。

FFmpeg 库由 `vendor/ffmpeg/build.ps1` 从未经修改的 FFmpeg 9.1 源码（<https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz>）构建，构建配置写在该脚本中，并列于 [`vendor/ffmpeg/README.md`](../vendor/ffmpeg/README.md)。这些库以动态链接的 DLL 形式与 `video.exe` 一起放在 `video\` 中，可替换为自行构建的版本；LGPL 2.1 文本安装为 `licenses\FFmpeg.txt`。

## 随程序安装的声明

第三方软件的许可证和声明安装在 AnimeLogon 的 `licenses` 文件夹中，可通过 AnimeLogon 设置中的「第三方声明」打开。其中包括 `GeoNames.txt`、`Examples.txt`、`FFmpeg.txt`、`CEF.txt`，以及 Chromium 的 `CREDITS.html`。
