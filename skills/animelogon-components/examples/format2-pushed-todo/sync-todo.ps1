<#
.SYNOPSIS
    Keeps the "Pushed tasks" component in step with a Markdown task list, such as an Obsidian note.

.DESCRIPTION
    Reads the tasks of a Markdown file -- lines such as "- [ ] Buy milk" and "- [x] Call Sam" -- and
    sends them to the component with animelogon.exe call, which works while the computer is locked
    with the component on the screen. With -Listen it then stays running: the component asks for the
    tasks each time the lock screen comes up, and each task pressed on the lock screen arrives as an
    event, is ticked or unticked in the file, and the list is sent again. Events sent while it is not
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

# Sends the tasks as JSON on standard input, which animelogon.exe reads as UTF-8.
function Send-Tasks {
    # What animelogon.exe writes to standard error is read as words, not thrown.
    $ErrorActionPreference = 'Continue'
    $json = ConvertTo-Json -InputObject @(Read-Tasks) -Compress -Depth 3
    $OutputEncoding = $utf8
    # Piping the output makes PowerShell wait for animelogon.exe and set $LASTEXITCODE.
    $said = $json | & $AnimeLogon call pushed-todo set-tasks - 2>&1 | ForEach-Object { "$_" }
    switch ($LASTEXITCODE) {
        0 { Write-Host "Sent $said task(s)." }
        4 { Write-Warning 'No installed component has the namespace pushed-todo. Install the Pushed tasks component.' }
        6 { Write-Host 'The component is not on a lock screen now; it asks for the tasks when it is.' }
        7 { Start-Sleep -Seconds 2; Send-Tasks }
        default { Write-Warning "animelogon.exe call ended with code ${LASTEXITCODE}: $said" }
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

Send-Tasks
if (-not $Listen) { return }

# Each event is one line, a JSON string holding what the component sent: {"want":"tasks"} as the lock
# screen comes up, or {"done":true,"title":"Buy milk"} for a task pressed on it.
& $AnimeLogon listen pushed-todo sync | ForEach-Object {
    $said = ($_ | ConvertFrom-Json) | ConvertFrom-Json
    if ($said.want -eq 'tasks') { Send-Tasks }
    elseif ($said.title -and (Set-Task $said.title ([bool]$said.done))) { Send-Tasks }
}
Write-Warning "animelogon.exe listen ended with code $LASTEXITCODE."
