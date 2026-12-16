# Builds the release files into .\out:
#   TaskbarClearSetup.exe                 installer (recommended download)
#   TaskbarClear-<version>-x64.zip        plain files + PowerShell install scripts
#   SHA256SUMS.txt
#   .\package.ps1 -Version 1.0.0 [-Zig C:\path\to\zig.exe]
param(
    [Parameter(Mandatory)] [string]$Version,
    [string]$Zig = 'zig'
)
$ErrorActionPreference = 'Stop'
$outDir = Join-Path $PSScriptRoot 'out'
$stage = Join-Path $outDir "TaskbarClear-$Version-x64"
Remove-Item $outDir -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage | Out-Null
& (Join-Path $PSScriptRoot 'build.ps1') -Zig $Zig -Out $stage -Version $Version | Out-Null
foreach ($f in 'TaskbarClear.exe', 'TaskbarClearHook.dll', 'TaskbarClearSetup.exe') {
    if (-not (Test-Path "$stage\$f")) { throw "build failed: $f missing" }
}
Move-Item "$stage\TaskbarClearSetup.exe" $outDir
Copy-Item "$PSScriptRoot\install.ps1", "$PSScriptRoot\uninstall.ps1", "$PSScriptRoot\LICENSE" $stage
$zip = "$stage.zip"
Compress-Archive -Path "$stage\*" -DestinationPath $zip
Remove-Item $stage -Recurse -Force
Get-ChildItem $outDir -File | Get-FileHash -Algorithm SHA256 |
    ForEach-Object { "{0}  {1}" -f $_.Hash.ToLower(), (Split-Path $_.Path -Leaf) } |
    ForEach-Object -Begin { $lines = @() } -Process { $lines += $_ } -End { [IO.File]::WriteAllText("$outDir\SHA256SUMS.txt", ($lines -join "`n") + "`n") }   # LF: works with sha256sum -c
Get-ChildItem $outDir | Select-Object Name, Length
