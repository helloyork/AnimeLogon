# Installs alc, the AnimeLogon component developer's command line, for the person running it, without
# administrator approval:
#
#   irm https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/install.ps1 | iex
#
# It downloads the newest alc for this computer's processor from the release alc-latest, checks it
# against the release's SHA256SUMS.txt, puts it in %LOCALAPPDATA%\Programs\alc and adds that folder
# to the person's PATH. Run with -Uninstall (save this file, then .\install.ps1 -Uninstall) to take
# both away. alc needs AnimeLogon 1.1 or later on the computer.
param([switch]$Uninstall)

& {
    $ErrorActionPreference = 'Stop'
    $base = 'https://github.com/helloyork/AnimeLogon/releases/download/alc-latest'
    $dir = Join-Path $env:LOCALAPPDATA 'Programs\alc'
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    $parts = @("$userPath" -split ';' | Where-Object { $_ })
    $listed = $parts | Where-Object { $_.TrimEnd('\') -ieq $dir }

    if ($Uninstall) {
        Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue
        if ($listed) { [Environment]::SetEnvironmentVariable('Path', (($parts | Where-Object { $_.TrimEnd('\') -ine $dir }) -join ';'), 'User') }
        Write-Host 'alc is uninstalled.'
        return
    }

    # This computer's own processor, even from an x64 PowerShell emulated on ARM64.
    $arch = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment').PROCESSOR_ARCHITECTURE
    $asset = if ($arch -eq 'ARM64') { 'alc-arm64.exe' } else { 'alc-x64.exe' }

    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $temp = Join-Path ([IO.Path]::GetTempPath()) ('alc-install-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $temp | Out-Null
    try {
        Write-Host "Downloading $asset ..."
        Invoke-WebRequest -UseBasicParsing -Uri "$base/$asset" -OutFile (Join-Path $temp $asset)
        Invoke-WebRequest -UseBasicParsing -Uri "$base/SHA256SUMS.txt" -OutFile (Join-Path $temp 'SHA256SUMS.txt')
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

    Write-Host "alc is installed in $dir."
    Write-Host 'Next: alc help, then alc doctor to see the AnimeLogon it works with.'
}
