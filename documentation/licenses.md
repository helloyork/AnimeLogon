# Licenses

[中文](licenses.zh-CN.md) · [Documentation](README.md)

## AnimeLogon

AnimeLogon is licensed under the [Mozilla Public License 2.0 with the Commons Clause](../LICENSE),
except for the parts listed below.

- Use, modification and free redistribution are permitted, including within companies.
- Selling AnimeLogon, or a product or service whose value derives entirely or substantially from it, is
  not permitted.
- Modified files of AnimeLogon that are distributed must be available as source code under the same
  license.

This is a summary; the [license](../LICENSE) prevails.

| Releases | License |
|---|---|
| 1.4.0 and later | MPL 2.0 with the Commons Clause |
| 1.0.0 to 1.3.x | MPL 2.0 |
| Up to 0.1.0-alpha | MIT |

The following parts have licenses of their own, which do not include the Commons Clause:

| Part | License |
|---|---|
| `skills/animelogon-components/`, including its examples | [MIT](../skills/animelogon-components/LICENSE) |
| `skills/animelogon-scenes/` | [MIT](../skills/animelogon-scenes/LICENSE) |
| Sources of the built-in components, `common/components/*.alc` | The license of AnimeLogon, or the MIT License of the component skill |
| `res/places/places.bin`, the place list searched by place settings | [CC BY 4.0](../res/places/NOTICE.txt); based on data from [GeoNames](https://www.geonames.org/) |
| `res/examples/`, the examples of the Editor | [CC0 1.0](../res/examples/NOTICE.txt); photographs by Brigitta Schneiter, CangemiY and Gabriel Santiago |

Components derived from the skill or from the built-in components are not
required to use the license of AnimeLogon, and may be sold.

## Name and logo

The AnimeLogon name, its Chinese name 锁屏引擎 and the logo are not licensed under the licenses above.
All rights are reserved in `res/animelogon.ico`, `res/animelogon.svg` and `res/readme/banner.png`. The
terms below apply to both names.

- The name and logo may be used to refer to AnimeLogon, for example in articles, videos and tutorials.
- They may be distributed with unmodified copies of AnimeLogon.
- Modified versions that are distributed must use another name and logo, and must not be presented as
  official versions.

## Third-party software

| Folder | Software | License | Use |
|---|---|---|---|
| [`vendor/webview2`](../vendor/webview2) | Microsoft Edge WebView2 SDK: headers and loader | BSD 3-Clause | Window of the settings app. `WebView2Loader.dll` is installed with AnimeLogon. |
| [`vendor/thorvg`](../vendor/thorvg/SOURCE.md) | ThorVG 1.1.4, with RapidJSON | MIT | Lottie animations in `scene.exe` and `parser.exe` |
| [`vendor/directxtex`](../vendor/directxtex/SOURCE.md) | DirectXTex: BC7 and BC4 compression | MIT | Texture compression when a scene is imported |
| [`vendor/lua`](../vendor/lua/SOURCE.md) | Lua 5.4.9 | MIT | Component scripts in `backend.exe` and `frontend.exe`; script validation in the settings app |
| [`vendor/yoga`](../vendor/yoga/SOURCE.md) | Yoga 3.2.2 | MIT | Layout of format 2 components |
| [`vendor/cef`](../vendor/cef/README.md) | Chromium Embedded Framework: headers and C++ wrapper | BSD 3-Clause | Web wallpapers in `web.exe` |
| [`vendor/ffmpeg`](../vendor/ffmpeg/README.md) | FFmpeg 9.1: libavcodec, libavformat and libavutil, with the AV1 and VP9 decoders only | [LGPL 2.1 or later](../vendor/ffmpeg/COPYING.LGPLv2.1) | Decoding of HDR video wallpapers in `video.exe` |
| [`vendor/psl`](../vendor/psl/SOURCE.md) | Public Suffix List | MPL 2.0 | Validation of wildcards in the network entries of components |
| [`render/shaders/lens.hlsl`](../render/shaders/lens.hlsl) | Formulas after [liquid-glass](https://github.com/bilalgursen/liquid-glass) | [MIT](../render/shaders/liquid-glass.LICENSE.txt) | Refraction of the liquid glass material |
| npm packages | React, Fluent UI and others | MIT and others | Page of the settings app. The build generates the list with license texts. |

The Chromium Embedded Framework runtime is not part of this repository. It is downloaded during the build
(`ANIMELOGON_WEB_RUNTIME`) and installed in `web\`.

The FFmpeg libraries are built from the unmodified FFmpeg 9.1 source
(<https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz>) by `vendor/ffmpeg/build.ps1`, which holds the configuration;
[`vendor/ffmpeg/README.md`](../vendor/ffmpeg/README.md) lists it. They are dynamically linked DLLs beside
`video.exe` in `video\`, and can be replaced by a build of your own; the text of the LGPL 2.1 is installed as
`licenses\FFmpeg.txt`.

## Installed notices

The licenses and notices of third-party software are installed in the `licenses` folder of AnimeLogon.
**Third-party notices** in AnimeLogon's settings opens the folder. Notices include `GeoNames.txt`,
`Examples.txt`, `FFmpeg.txt`, `CEF.txt` and, for Chromium, `CREDITS.html`.
