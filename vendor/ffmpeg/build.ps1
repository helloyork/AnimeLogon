# Builds the FFmpeg libraries video.exe decodes HDR wallpapers with, from FFmpeg's own source, and
# puts them where the repository keeps them (vendor/ffmpeg/README.md says what is kept and why).
#
#   powershell -ExecutionPolicy Bypass -File vendor\ffmpeg\build.ps1 [-Arch x64|arm64|all]
#              [-Msys C:\msys64] [-Work <scratch folder>] [-Into <folder>]
#
# Only the AV1 and VP9 decoders (through Direct3D 11 video decoding), the MP4 and Matroska/WebM
# demuxers and what they need are built, under the LGPL 2.1: no GPL or non-free part, no external
# library, no program. The libraries are DLLs that video.exe loads, so that anyone may build and put
# in their own (LGPL 2.1, section 6).
#
# What it takes, besides this script:
#  - Visual Studio 2026 or its Build Tools with the C++ x64 and ARM64 tools (vswhere picks the
#    instance that has the ARM64 ones). FFmpeg is compiled with the same cl.exe as AnimeLogon.
#  - MSYS2 (https://www.msys2.org/; GitHub's Windows runners have it in C:\msys64) with `make` and
#    `diffutils`: `pacman -S --needed make diffutils`. FFmpeg's configure script and makefiles need a
#    POSIX shell; nothing of MSYS2 ends up in what is built. The compiler's own link.exe is found by
#    FFmpeg's compat/windows/mslink, not MSYS2's /usr/bin/link.
#  - No assembler: the assembly is left out (--disable-asm), since the graphics card decodes and the
#    processor only reads the stream's headers.
#
# The source is the release tarball named below, checked against its SHA-256 (it is also signed by
# FFmpeg's release key, FCF9 86EA 15E6 E293 A564 4F10 B432 2F04 D676 58D8, beside it as .asc).
[CmdletBinding()]
param(
    [ValidateSet('x64', 'arm64', 'all')] [string] $Arch = 'all',
    [string] $Msys = '',
    [string] $Work = (Join-Path ([IO.Path]::GetTempPath()) 'animelogon-ffmpeg'),
    [string] $Into = $PSScriptRoot
)
$ErrorActionPreference = 'Stop'

$Version = '9.1'
$Url = "https://ffmpeg.org/releases/ffmpeg-$Version.tar.xz"
$Sha256 = '1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433'

# The one configuration. Every component is off (--disable-everything, --disable-autodetect), then only
# these are on. The decoders' own dependencies (the AV1 and VP9 bitstream readers, the VP9 superframe
# splitter) come with them.
$Configure = @(
    '--disable-gpl', '--disable-nonfree', '--disable-version3',
    '--enable-shared', '--disable-static',
    '--disable-programs', '--disable-doc', '--disable-debug',
    '--disable-avdevice', '--disable-avfilter', '--disable-swscale', '--disable-swresample',
    '--disable-network', '--disable-asm',
    '--disable-autodetect', '--disable-everything',
    '--enable-d3d11va',
    '--enable-decoder=av1,vp9',
    '--enable-hwaccel=av1_d3d11va,av1_d3d11va2,vp9_d3d11va,vp9_d3d11va2',
    '--enable-parser=av1,vp9',
    '--enable-demuxer=mov,matroska',
    # The static C runtime, as AnimeLogon's programs have it: nothing to install beside them. Control
    # Flow Guard as theirs; /Brepro leaves the time of the build out of the files, so that the same
    # source and compiler make the same bytes.
    '--extra-cflags=-MT -guard:cf -Brepro',
    '--extra-ldflags=-guard:cf -Brepro'
)
$Libraries = 'avcodec', 'avformat', 'avutil'

function Find-Msys {
    foreach ($candidate in @($Msys, 'C:\msys64', 'D:\Program\msys64')) {
        if ($candidate -and (Test-Path (Join-Path $candidate 'usr\bin\bash.exe'))) { return (Resolve-Path $candidate).Path }
    }
    throw 'MSYS2 was not found: install it (https://www.msys2.org/) and pass its folder with -Msys.'
}

# The environment vcvarsall.bat makes for `target`, read back into this process.
function Use-Compiler([string] $target) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.ARM64 -property installationPath
    if (-not $vs) { throw 'No Visual Studio with the C++ ARM64 tools was found.' }
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvarsall.bat'
    $lines = cmd /c "`"$vcvars`" $target >nul && set"
    if ($LASTEXITCODE) { throw "vcvarsall.bat $target failed" }
    foreach ($line in $lines) {
        if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process') }
    }
}

function To-Msys([string] $path) {
    $full = [IO.Path]::GetFullPath($path)
    '/' + $full.Substring(0, 1).ToLower() + ($full.Substring(2) -replace '\\', '/')
}

# FFmpeg's configure knows cl.exe and link.exe by the English first line they print (VSLANG=1033), and
# takes them for other compilers when Visual Studio has only another language's messages installed.
# Then `cl` and `link` in the folder returned here answer that question in English and hand every
# other call to the real program. Nothing when the tools speak English already (GitHub's runners).
function English-Tools([string] $dir) {
    $env:VSLANG = '1033'
    $banner = (cmd /c 'cl 2>&1' | Select-Object -First 1)
    $linker = (cmd /c 'link 2>&1' | Select-Object -First 1)
    if ($banner -match '^Microsoft' -and $linker -match '^Microsoft.*Linker') { return $null }
    $cl = (Get-Command cl.exe).Source
    $link = Join-Path (Split-Path $cl) 'link.exe'
    $version = [regex]::Match($banner, '\d+\.\d+\.\d+').Value
    $linkVersion = [regex]::Match($linker, '\d+\.\d+\.\d+(\.\d+)?').Value
    New-Item -ItemType Directory -Force $dir | Out-Null
    $wrap = {
        param($name, $real, $line)
        $text = "#!/bin/sh`n" +
            "if [ `$# -eq 0 ] || [ `"`$*`" = '-nologo-' ]; then echo '$line' >&2; exit 0; fi`n" +
            "exec '$(To-Msys $real)' `"`$@`"`n"
        [IO.File]::WriteAllText((Join-Path $dir $name), $text)
    }
    & $wrap 'cl' $cl "Microsoft (R) C/C++ Optimizing Compiler Version $version"
    & $wrap 'link' $link "Microsoft (R) Incremental Linker Version $linkVersion"
    return $dir
}

$msys = Find-Msys
$bash = Join-Path $msys 'usr\bin\bash.exe'
foreach ($tool in 'make', 'cmp') {
    if (-not (Test-Path (Join-Path $msys "usr\bin\$tool.exe"))) { throw "MSYS2 has no $tool`: pacman -S --needed make diffutils" }
}

New-Item -ItemType Directory -Force $Work | Out-Null
$tarball = Join-Path $Work "ffmpeg-$Version.tar.xz"
if (-not (Test-Path $tarball) -or (Get-FileHash $tarball -Algorithm SHA256).Hash -ne $Sha256) {
    Write-Host "Downloading $Url"
    Invoke-WebRequest -Uri $Url -OutFile $tarball -UseBasicParsing
}
$found = (Get-FileHash $tarball -Algorithm SHA256).Hash
if ($found -ne $Sha256) { throw "$tarball is not the pinned FFmpeg $Version (SHA-256 $found)" }
$source = Join-Path $Work "ffmpeg-$Version"
Remove-Item -Recurse -Force $source -ErrorAction SilentlyContinue
tar -xf $tarball -C $Work
if ($LASTEXITCODE) { throw 'The FFmpeg source could not be unpacked' }

$targets = if ($Arch -eq 'all') { @('x64', 'arm64') } else { @($Arch) }
$saved = [Environment]::GetEnvironmentVariables('Process')
foreach ($target in $targets) {
    $build = Join-Path $Work "build-$target"
    $stage = Join-Path $Work "stage-$target"
    $installed = Join-Path $stage 'ffmpeg'
    Remove-Item -Recurse -Force $build, $stage -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $build | Out-Null

    # Each architecture from a clean environment: vcvarsall.bat only adds.
    foreach ($k in [Environment]::GetEnvironmentVariables('Process').Keys) { [Environment]::SetEnvironmentVariable($k, $null, 'Process') }
    foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k], 'Process') }
    if ($target -eq 'x64') {
        Use-Compiler 'x64'
        $platform = @('--arch=x86_64', '--target-os=win32', '--toolchain=msvc')
    } else {
        # Built on x64 for ARM64; configure's checks only compile, they run nothing.
        Use-Compiler 'x64_arm64'
        $platform = @('--arch=aarch64', '--target-os=win32', '--toolchain=msvc', '--enable-cross-compile')
    }
    # A prefix of no folder of this machine: configure's line is kept in the libraries (avutil_configuration).
    $all = @('--prefix=/ffmpeg') + $platform + $Configure
    # The line as configure is given it, each argument quoted for bash.
    $line = ($all | ForEach-Object { "'" + ($_ -replace "'", "'\''") + "'" }) -join ' '
    $english = English-Tools (Join-Path $Work "english-$target")
    $path = if ($english) { "export PATH='$(To-Msys $english)':`"`$PATH`"; " } else { '' }
    if ($english) { $line += " --cc=cl --cxx=cl" }
    $script = "set -e; $path cd '$(To-Msys $build)'; '$(To-Msys $source)/configure' $line; make -j$([Math]::Min(8, [Math]::Max(1, [int]([Environment]::ProcessorCount / 2)))); make install DESTDIR='$(To-Msys $stage)'"
    # MSYS2's shell with the compiler's PATH, INCLUDE and LIB after its own.
    $env:MSYSTEM = 'MSYS'
    $env:MSYS2_PATH_TYPE = 'inherit'
    $env:CHERE_INVOKING = '1'
    Write-Host "Building FFmpeg $Version for $target"
    & $bash -lc $script
    if ($LASTEXITCODE) { throw "FFmpeg did not build for $target (see $build\ffbuild\config.log)" }

    # What is kept: the DLLs and their import libraries for each architecture, the headers once (they
    # are the same for both: checked here).
    $bin = Join-Path $Into "$target\bin"
    $lib = Join-Path $Into "$target\lib"
    Remove-Item -Recurse -Force $bin, $lib -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $bin, $lib | Out-Null
    foreach ($name in $Libraries) {
        Copy-Item (Get-ChildItem (Join-Path $installed 'bin') -Filter "$name-*.dll").FullName $bin
        Copy-Item (Join-Path $installed "bin\$name.lib") $lib
    }
    $include = Join-Path $Into 'include'
    if ($target -eq $targets[0]) {
        Remove-Item -Recurse -Force $include -ErrorAction SilentlyContinue
        New-Item -ItemType Directory -Force $include | Out-Null
        foreach ($name in $Libraries) { Copy-Item -Recurse (Join-Path $installed "include\lib$name") $include }
    } else {
        foreach ($file in Get-ChildItem -Recurse -File (Join-Path $installed 'include')) {
            $kept = Join-Path $include $file.FullName.Substring((Join-Path $installed 'include').Length + 1)
            if (-not (Test-Path $kept) -or (Get-FileHash $kept).Hash -ne (Get-FileHash $file.FullName).Hash) {
                throw "The $target headers differ from the $($targets[0]) ones at $kept"
            }
        }
    }
}
Copy-Item (Join-Path $source 'COPYING.LGPLv2.1') (Join-Path $Into 'COPYING.LGPLv2.1')

Write-Host ''
Write-Host "FFmpeg $Version, source SHA-256 $Sha256"
Get-ChildItem -Recurse -File $Into -Include *.dll, *.lib | ForEach-Object {
    '{0}  {1}' -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLower(), $_.FullName.Substring($Into.Length + 1)
}
