# Removes TaskbarClear: disables autostart, stops it and restores the normal taskbar.
$dest = Join-Path $env:LOCALAPPDATA 'Programs\TaskbarClear'
$exe  = Join-Path $dest 'TaskbarClear.exe'
if (Test-Path $exe) { & $exe --uninstall; Start-Sleep -Seconds 2 }
Remove-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name TaskbarClear -ErrorAction SilentlyContinue
Remove-Item $exe, (Join-Path $dest 'uninstall.ps1') -Force -ErrorAction SilentlyContinue
Get-ChildItem $dest -Filter 'TaskbarClearHook*.dll' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
if (Get-ChildItem $dest -Filter 'TaskbarClearHook*.dll' -ErrorAction SilentlyContinue) {
    Write-Host "Stopped. TaskbarClearHook.dll stays locked by explorer until the next restart; delete $dest afterwards."
} else {
    Remove-Item $dest -Force -Recurse -ErrorAction SilentlyContinue
    Write-Host 'TaskbarClear removed.'
}
