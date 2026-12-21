# FFmpeg

What decodes HDR video wallpapers (`video.exe`): FFmpeg **9.1**, its libraries libavcodec,
libavformat and libavutil, under the **GNU Lesser General Public License 2.1 or later**
([`COPYING.LGPLv2.1`](COPYING.LGPLv2.1)). No GPL or non-free part is built in.

Built by [`build.ps1`](build.ps1) from the unmodified release source,
`https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz`, SHA-256
`1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433` (signed by FFmpeg's release key,
`FCF9 86EA 15E6 E293 A564 4F10 B432 2F04 D676 58D8`), with Visual Studio 2026's C++ compiler
(19.50) through MSYS2's shell.

| Here | What |
|---|---|
| `include/` | The three libraries' headers (the same for both architectures) |
| `x64/bin/`, `arm64/bin/` | `avcodec-63.dll`, `avformat-63.dll`, `avutil-61.dll` |
| `x64/lib/`, `arm64/lib/` | Their import libraries |
| `COPYING.LGPLv2.1` | The licence, as FFmpeg's source has it |

They are kept here so that building AnimeLogon needs nothing from outside the repository; nobody
needs MSYS2 to build AnimeLogon, only to rebuild these.

## What is in them

Everything is off, then only this is on: the AV1 and VP9 decoders with Direct3D 11 video decoding
(`av1_d3d11va`, `av1_d3d11va2`, `vp9_d3d11va`, `vp9_d3d11va2`), their parsers, and the MP4 and
Matroska/WebM demuxers. No HEVC or any other codec, no protocol (video.exe reads the file through a
handle it is given), no network, no external library, no assembly (the graphics card decodes; the
processor only reads headers), no program. The configure line for x64 (ARM64: `--arch=aarch64
--enable-cross-compile`):

```
--prefix=/ffmpeg --arch=x86_64 --target-os=win32 --toolchain=msvc
--disable-gpl --disable-nonfree --disable-version3 --enable-shared --disable-static
--disable-programs --disable-doc --disable-debug
--disable-avdevice --disable-avfilter --disable-swscale --disable-swresample
--disable-network --disable-asm --disable-autodetect --disable-everything
--enable-d3d11va --enable-decoder=av1,vp9
--enable-hwaccel=av1_d3d11va,av1_d3d11va2,vp9_d3d11va,vp9_d3d11va2
--enable-parser=av1,vp9 --enable-demuxer=mov,matroska
--extra-cflags='-MT -guard:cf -Brepro' --extra-ldflags='-guard:cf -Brepro'
```

The static C runtime (`-MT`), as AnimeLogon's programs have it; Control Flow Guard; `-Brepro` keeps
the build time out of the files. Where Visual Studio's messages are not in English, build.ps1 also
passes `--cc=cl --cxx=cl` and two small wrappers by which configure recognises the compiler.

They are DLLs that video.exe loads from its own folder, so anyone may replace them with a build of
their own from FFmpeg's source.

## SHA-256

```
fb05fbe44f119218d91a3350381428f82591cfd698e1218423d08bc831ce6f5a  x64/bin/avcodec-63.dll
e2e8d3cd9e4e4188f25c21065229273e0e4f0a8021298e7373220749f80b4081  x64/bin/avformat-63.dll
72da8581b31d0791d50a14c8765751e781cef941a483ef60ab58aa7136668858  x64/bin/avutil-61.dll
ec800ece67d73e5d1a58118b67963309a4323345befdd7b04f01f1b9b63a1b1c  arm64/bin/avcodec-63.dll
139cf460513a1421e4cf33eb2cc1f7fb00dc5d75044c7471c8dec476c3f7e4a1  arm64/bin/avformat-63.dll
e7985f8116c234c04ac2c24315f35f2666bdab20156c3a3f60ebc0cca82a9bb1  arm64/bin/avutil-61.dll
```

## Updating

FFmpeg's security fixes come out as point releases of each branch; they are looked at in the weekly
security review, and one that touches the AV1 or VP9 decoders, their parsers, the MP4 or Matroska
demuxers or libavutil is taken in the next release.

1. Install MSYS2 (https://www.msys2.org/) and in it `pacman -S --needed make diffutils`.
2. Change `$Version` and `$Sha256` in `build.ps1` to the new release's (check its `.asc` signature).
3. `powershell -ExecutionPolicy Bypass -File vendor\ffmpeg\build.ps1 -Msys <msys64 folder>`: both
   architectures, written here. On a new major version the DLLs' names change (`avcodec-64.dll`):
   update the names here, in `tests/beside_tests.cpp`, and wherever the installer lists them.
4. Update the version, hashes and SHA-256 list above and in `documentation/licenses*.md`.
5. Build and run the tests with `ANIMELOGON_HDR_CLIPS` naming a folder of the two short clips
   `tests/video_tests.cpp` describes (it decodes them on the graphics card), then `tools/video_probe`
   on a 4K HDR clip.
