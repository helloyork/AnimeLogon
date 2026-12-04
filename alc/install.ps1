# Installs alc, the AnimeLogon component developer's command line, for the person running it, without
# administrator approval:
#
#   irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 | iex
#
# Where GitHub is out of reach, from a mirror: an https:// address under which the files of the
# release alc-latest are found by the same names (install.ps1, alc-x64.exe, alc-arm64.exe,
# SHA256SUMS.txt):
#
#   $env:ALC_MIRROR = 'https://mirror.example/alc-latest'; irm "$env:ALC_MIRROR/install.ps1" | iex
#
# or, with this file saved, .\install.ps1 -Mirror https://mirror.example/alc-latest. Given a mirror,
# only the mirror is used, and it is kept as the person's ALC_MIRROR environment variable, which
# alc update downloads from too.
#
# It downloads the newest alc for this computer's processor, checks it against the source's
# SHA256SUMS.txt, puts it in %LOCALAPPDATA%\Programs\alc and adds that folder to the person's PATH.
# alc update keeps it current. Run with -Uninstall (save this file, then .\install.ps1 -Uninstall) to
# take alc, the PATH entry and ALC_MIRROR away. alc needs AnimeLogon 1.1 or later on the computer.
param([switch]$Uninstall, [string]$Mirror)

& {
    $ErrorActionPreference = 'Stop'
    $dir = Join-Path $env:LOCALAPPDATA 'Programs\alc'
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    $parts = @("$userPath" -split ';' | Where-Object { $_ })
    $listed = $parts | Where-Object { $_.TrimEnd('\') -ieq $dir }

    if ($Uninstall) {
        Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue
        if ($listed) { [Environment]::SetEnvironmentVariable('Path', (($parts | Where-Object { $_.TrimEnd('\') -ine $dir }) -join ';'), 'User') }
        if ([Environment]::GetEnvironmentVariable('ALC_MIRROR', 'User')) { [Environment]::SetEnvironmentVariable('ALC_MIRROR', $null, 'User') }
        Write-Host 'alc is uninstalled.'
        return
    }

    $source = if ($Mirror) { $Mirror } elseif ($env:ALC_MIRROR) { $env:ALC_MIRROR } else { '' }
    $source = $source.Trim()
    if ($source) {
        # The files are checked against the source's own list: an address anyone between could change
        # would let them change both.
        if ($source -notmatch '^https://') { throw "The mirror $source is not an https:// address; nothing was installed." }
        $base = $source.TrimEnd('/')
    } else {
        $base = 'https://github.com/helloyork/AnimeLogon/releases/download/alc-latest'
    }

    # This computer's own processor, even from an x64 PowerShell emulated on ARM64.
    $arch = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment').PROCESSOR_ARCHITECTURE
    $asset = if ($arch -eq 'ARM64') { 'alc-arm64.exe' } else { 'alc-x64.exe' }

    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $temp = Join-Path ([IO.Path]::GetTempPath()) ('alc-install-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $temp | Out-Null
    try {
        Write-Host "Downloading $asset from $base ..."
        try {
            Invoke-WebRequest -UseBasicParsing -Uri "$base/$asset" -OutFile (Join-Path $temp $asset)
            Invoke-WebRequest -UseBasicParsing -Uri "$base/SHA256SUMS.txt" -OutFile (Join-Path $temp 'SHA256SUMS.txt')
        } catch {
            if (-not $source) { Write-Host 'Where GitHub is out of reach, set ALC_MIRROR to a mirror of the release alc-latest and run this again.' }
            throw
        }
        $want = Get-Content (Join-Path $temp 'SHA256SUMS.txt') | ForEach-Object {
            $fields = $_ -split '\s+', 2
            if ($fields.Count -eq 2 -and $fields[1].TrimStart('*') -eq $asset) { $fields[0].ToLowerInvariant() }
        } | Select-Object -First 1
        $got = (Get-FileHash (Join-Path $temp $asset) -Algorithm SHA256).Hash.ToLowerInvariant()
        if (-not $want -or $want -ne $got) { throw "$asset is not the file SHA256SUMS.txt lists; nothing was installed." }

        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        Copy-Item (Join-Path $temp $asset) (Join-Path $dir 'alc.exe') -Force
    } finally {
        Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue
    }

    if (-not $listed) {
        # Setting it this way tells running programs that the environment changed.
        [Environment]::SetEnvironmentVariable('Path', (($parts + $dir) -join ';'), 'User')
    }
    if (-not (($env:Path -split ';') | Where-Object { $_.TrimEnd('\') -ieq $dir })) { $env:Path = "$env:Path;$dir" }
    if ($source -and [Environment]::GetEnvironmentVariable('ALC_MIRROR', 'User') -ne $source) {
        [Environment]::SetEnvironmentVariable('ALC_MIRROR', $source, 'User')
        $env:ALC_MIRROR = $source
        Write-Host "alc update downloads from $source too (the ALC_MIRROR environment variable; remove it to go back to GitHub)."
    }

    Write-Host "alc is installed in $dir."
    Write-Host 'Next: alc help, then alc doctor to see the AnimeLogon it works with. alc update keeps alc current.'
}
