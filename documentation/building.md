# Building from source

[中文](building.zh-CN.md) · [Documentation](README.md)

## Prerequisites

- Visual Studio 2022 or later with the **Desktop development with C++** workload, and the **MSVC ARM64
  build tools** for ARM64 builds
- CMake 3.25 or later
- Node.js 20 or later with npm, used to bundle the page of the settings app

## Building

```powershell
git clone https://github.com/helloyork/AnimeLogon.git
cd AnimeLogon
cmake --preset x64
cmake --build --preset x64-release
```

| Configure preset | Build presets |
|---|---|
| `x64` | `x64-debug`, `x64-release` |
| `arm64` | `arm64-debug`, `arm64-release` |

Output is written to `build\<preset>\bin\<configuration>\`. The setup program is `install.exe`.

## Options

| Option | Default | Description |
|---|---|---|
| `-DANIMELOGON_BUILD=<n>` | `0` | Build number in the version resource. |
| `-DANIMELOGON_VERSION_SUFFIX=<suffix>` | empty | Pre-release suffix of the version, for example `-beta1`. |
| `-DANIMELOGON_ARM64_PAYLOAD_DIR=<path>` | empty | x64 builds only. The `bin\Release` directory of an ARM64 Release build, which `install.exe` then includes. |
| `-DANIMELOGON_WEB_RUNTIME=ON` | `OFF` | Downloads the Chromium Embedded Framework runtime required by web wallpapers, about 165 MB for each architecture, and verifies it against the SHA-256 in [CefRuntime.cmake](../cmake/CefRuntime.cmake). The runtime is placed beside `web.exe` and included in `install.exe`. Without it, web wallpapers are not displayed. With `ANIMELOGON_ARM64_PAYLOAD_DIR`, the ARM64 build requires it as well. |
| `-DANIMELOGON_CEF_DOWNLOADS=<path>` | `cef-downloads` in the build directory | Directory for that download, or of an existing one. |
| `-DBUILD_TESTING=OFF` | `ON` | Excludes the tests and developer tools. |
| `-DCMAKE_GENERATOR_INSTANCE=<path>` | | Visual Studio installation to use when several are installed. |

## Tests

```powershell
ctest --preset x64-release --output-on-failure
```

## Setup program for both architectures

Releases contain a single setup program for x64 and ARM64. Build ARM64 first, then pass its output
directory to the x64 build:

```powershell
cmake --preset arm64 -DANIMELOGON_WEB_RUNTIME=ON
cmake --build --preset arm64-release
cmake --preset x64 -DANIMELOGON_WEB_RUNTIME=ON -DANIMELOGON_ARM64_PAYLOAD_DIR="$PWD\build\arm64\bin\Release"
cmake --build --preset x64-release
```

## Continuous integration

CI builds x64 and ARM64 for every pull request. `master` is updated only through pull requests from
`develop`.
