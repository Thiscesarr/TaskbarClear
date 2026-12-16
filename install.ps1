# Installs or updates TaskbarClear for the current user (no admin rights needed):
# copies it to %LOCALAPPDATA%\Programs\TaskbarClear, enables autostart and starts it.
# Works from the release zip (files next to this script) or from a source checkout (.\dist).
$ErrorActionPreference = 'Stop'
$src = if (Test-Path (Join-Path $PSScriptRoot 'TaskbarClear.exe')) { $PSScriptRoot } else { Join-Path $PSScriptRoot 'dist' }
$srcHook = Get-ChildItem $src -Filter 'TaskbarClearHook*.dll' | Sort-Object LastWriteTime | Select-Object -Last 1
if (-not (Test-Path (Join-Path $src 'TaskbarClear.exe')) -or -not $srcHook) {
    throw "TaskbarClear.exe / TaskbarClearHook.dll not found in $src (build first with .\build.ps1 -Out .\dist)"
}
$dest = Join-Path $env:LOCALAPPDATA 'Programs\TaskbarClear'
$exe  = Join-Path $dest 'TaskbarClear.exe'

if (Test-Path $exe) { & $exe --stop; Start-Sleep -Seconds 2 }
New-Item -ItemType Directory -Force $dest | Out-Null

# explorer keeps the previous hook loaded until it restarts, so each version gets its own
# file name; TaskbarClear.exe always loads the newest TaskbarClearHook*.dll
Get-ChildItem $dest -Filter 'TaskbarClearHook*.dll' | ForEach-Object {
    try { Remove-Item $_.FullName -Force } catch { }   # locked ones are removed on a later update
}
$hook = 'TaskbarClearHook-{0}.dll' -f (Get-Date -Format 'yyyyMMddHHmmss')
Copy-Item $srcHook.FullName (Join-Path $dest $hook) -Force
Copy-Item (Join-Path $src 'TaskbarClear.exe') $dest -Force
Copy-Item (Join-Path $PSScriptRoot 'uninstall.ps1') $dest -Force
Get-ChildItem $dest -File | Unblock-File     # drop the "downloaded from the internet" mark

# start through explorer so the app is fully detached from this console
Start-Process explorer.exe -ArgumentList "`"$exe`""
Start-Sleep -Seconds 2
& $exe --install            # writes HKCU\...\Run\TaskbarClear (the extra start is a no-op)
Start-Sleep -Milliseconds 500

$run = (Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run').TaskbarClear
$proc = Get-Process TaskbarClear -ErrorAction SilentlyContinue
Write-Host "Installed to: $dest ($hook)"
Write-Host "Autostart:    $run"
Write-Host ("Running:      " + $(if ($proc) { "yes (pid $($proc.Id -join ', '))" } else { 'no' }))
