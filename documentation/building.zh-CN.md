# 从源码构建

[English](building.md) · [文档](README.zh-CN.md)

## 环境要求

- Visual Studio 2022 或更高版本，安装「使用 C++ 的桌面开发」工作负载；构建 ARM64 版本还需安装「MSVC ARM64 生成工具」
- CMake 3.25 或更高版本
- Node.js 20 或更高版本（含 npm），用于打包设置程序的界面

## 构建

```powershell
git clone https://github.com/helloyork/AnimeLogon.git
cd AnimeLogon
cmake --preset x64
cmake --build --preset x64-release
```

| 配置预设 | 构建预设 |
|---|---|
| `x64` | `x64-debug`、`x64-release` |
| `arm64` | `arm64-debug`、`arm64-release` |

输出目录为 `build\<预设>\bin\<配置>\`，其中 `install.exe` 为安装程序。

## 构建选项

| 选项 | 默认值 | 说明 |
|---|---|---|
| `-DANIMELOGON_BUILD=<n>` | `0` | 版本资源中的构建号。 |
| `-DANIMELOGON_VERSION_SUFFIX=<后缀>` | 空 | 版本号的预发布后缀，例如 `-beta1`。 |
| `-DANIMELOGON_ARM64_PAYLOAD_DIR=<路径>` | 空 | 仅用于 x64 构建。指定 ARM64 Release 构建的 `bin\Release` 目录，`install.exe` 将包含该版本。 |
| `-DANIMELOGON_WEB_RUNTIME=ON` | `OFF` | 下载网页壁纸所需的 Chromium Embedded Framework 运行库（每种架构约 165 MB），并使用 [CefRuntime.cmake](../cmake/CefRuntime.cmake) 中的 SHA-256 校验。运行库放置在 `web.exe` 旁，并包含在 `install.exe` 中。未启用时，网页壁纸无法显示。与 `ANIMELOGON_ARM64_PAYLOAD_DIR` 同时使用时，ARM64 构建也必须启用。 |
| `-DANIMELOGON_CEF_DOWNLOADS=<路径>` | 构建目录中的 `cef-downloads` | 上述下载内容的保存目录，或已有下载的目录。 |
| `-DBUILD_TESTING=OFF` | `ON` | 不构建测试和开发工具。 |
| `-DCMAKE_GENERATOR_INSTANCE=<路径>` | | 安装了多个 Visual Studio 时，指定使用的实例。 |

## 测试

```powershell
ctest --preset x64-release --output-on-failure
```

## 双架构安装程序

发布版使用同时支持 x64 和 ARM64 的安装程序。先构建 ARM64，再将其输出目录传递给 x64 构建：

```powershell
cmake --preset arm64 -DANIMELOGON_WEB_RUNTIME=ON
cmake --build --preset arm64-release
cmake --preset x64 -DANIMELOGON_WEB_RUNTIME=ON -DANIMELOGON_ARM64_PAYLOAD_DIR="$PWD\build\arm64\bin\Release"
cmake --build --preset x64-release
```

## 持续集成

CI 为每个拉取请求构建 x64 和 ARM64 版本。`master` 仅通过来自 `develop` 的拉取请求更新。
