<#
.SYNOPSIS
    Keeps the "Pushed tasks" component in step with a Markdown task list, such as an Obsidian note.

.DESCRIPTION
    Reads the tasks of a Markdown file -- lines such as "- [ ] Buy milk" and "- [x] Call Sam" -- and
    pushes them on the channel todo with animelogon.exe push. With -Listen it then stays running:
    each task pressed on the lock screen arrives as an event on the channel todo.done, the task is
    ticked or unticked in the file, and the list is pushed again. Events emitted while it is not
    running wait in AnimeLogon and arrive when it next listens.

    Run it in the session of the person whose tasks they are, for example at sign-in from Task
    Scheduler: powershell -NoProfile -File sync-todo.ps1 -File "$HOME\Notes\todo.md" -Listen

.PARAMETER File
    The Markdown file with the tasks.

.PARAMETER Listen
    Stay running and tick tasks pressed on the lock screen.

.PARAMETER AnimeLogon
    Where animelogon.exe is, when AnimeLogon is installed on another drive.
#>
param(
    [Parameter(Mandatory = $true)][string]$File,
    [switch]$Listen,
    [string]$AnimeLogon = (Join-Path $env:ProgramFiles 'AnimeLogon\animelogon.exe')
)

$ErrorActionPreference = 'Stop'
$utf8 = New-Object System.Text.UTF8Encoding($false)
$taskLine = '^(\s*[-*]\s+\[)([ xX])(\]\s+)(.+?)\s*$'

# The tasks in the file, in order: { title, done }.
function Read-Tasks {
    $tasks = @()
    foreach ($line in [System.IO.File]::ReadAllLines($File, $utf8)) {
        if ($line -match $taskLine) {
            $tasks += [ordered]@{ title = $Matches[4]; done = ($Matches[2] -ne ' ') }
        }
    }
    return $tasks
}

# Pushes the tasks through a file of their own: animelogon.exe reads JSON as UTF-8.
function Push-Tasks {
    # What animelogon.exe writes to standard error is read as words, not thrown.
    $ErrorActionPreference = 'Continue'
    $json = ConvertTo-Json -InputObject @(Read-Tasks) -Compress -Depth 3
    $temp = [System.IO.Path]::GetTempFileName()
    try {
        [System.IO.File]::WriteAllText($temp, $json, $utf8)
        # Piping the output makes PowerShell wait for animelogon.exe and set $LASTEXITCODE.
        $said = & $AnimeLogon push todo $temp 2>&1 | ForEach-Object { "$_" }
        switch ($LASTEXITCODE) {
            0 { Write-Host "Pushed $((@(Read-Tasks)).Count) task(s)." }
            4 { Write-Warning 'No installed component listens on todo. Install the Pushed tasks component.' }
            7 { Start-Sleep -Seconds 2; Push-Tasks }
            default { Write-Warning "animelogon.exe push ended with code ${LASTEXITCODE}: $said" }
        }
    } finally {
        Remove-Item -LiteralPath $temp -ErrorAction SilentlyContinue
    }
}

# Ticks or unticks the first task with this title in the file.
function Set-Task([string]$title, [bool]$done) {
    $lines = [System.IO.File]::ReadAllLines($File, $utf8)
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match $taskLine -and $Matches[4] -eq $title) {
            $mark = if ($done) { 'x' } else { ' ' }
            $lines[$i] = $Matches[1] + $mark + $Matches[3] + $Matches[4]
            [System.IO.File]::WriteAllLines($File, $lines, $utf8)
            return $true
        }
    }
    return $false
}

Push-Tasks
if (-not $Listen) { return }

# One line of JSON for each task pressed on the lock screen: {"done":true,"title":"Buy milk"}.
& $AnimeLogon listen todo.done | ForEach-Object {
    $pressed = $_ | ConvertFrom-Json
    if (Set-Task $pressed.title ([bool]$pressed.done)) { Push-Tasks }
}
Write-Warning "animelogon.exe listen ended with code $LASTEXITCODE."
