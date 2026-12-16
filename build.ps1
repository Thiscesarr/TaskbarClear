# Builds TaskbarClear with Zig's C compiler (no C runtime, no Visual Studio needed).
#   .\build.ps1 -Zig C:\path\to\zig.exe [-Out .\dist] [-Version 1.0.0] [-Log 0|1|2] [-Extra '-DTBC_TEST']
# Output: TaskbarClear.exe, TaskbarClearHook.dll and TaskbarClearSetup.exe (installer embedding both).
param(
    [string]$Zig = 'zig',
    [int]$Log = 0,
    [string]$Out = "$PSScriptRoot\build",
    [string]$Version = '1.0.0',
    [string]$HookName = 'TaskbarClearHook.dll',
    [string]$Extra = ''
)
$ErrorActionPreference = 'Continue'
$Zig = (Get-Command $Zig).Source
$inc = Join-Path (Split-Path $Zig) 'lib\libc\include\any-windows-any'
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$src = Join-Path $PSScriptRoot 'src'
$gen = Join-Path $Out 'obj'
New-Item -ItemType Directory -Force $gen | Out-Null

$common = @('-target', 'x86_64-windows-gnu', '-Os', '-nostdlib', '-ffreestanding', '-fno-stack-protector',
            '-mno-stack-arg-probe', '-fno-asynchronous-unwind-tables', '-fno-unwind-tables', '-s',
            '-Wall', '-Wno-unknown-pragmas', '-Wno-dll-attribute-on-redeclaration',
            '-isystem', "`"$inc`"", '-D_WIN32_WINNT=0x0A00', '-DWINVER=0x0A00') -join ' '

function Fwd([string]$p) {   # path relative to the generated .rc (zig's rc compiler fails on long absolute paths)
    $base = New-Object System.Uri ($gen.TrimEnd('\') + '\')
    [System.Uri]::UnescapeDataString($base.MakeRelativeUri((New-Object System.Uri $p)).ToString())
}
$v = if ($Version -match '^\d+(\.\d+){0,3}$') { @($Version.Split('.')) + @('0', '0', '0') } else { @('0', '0', '0', '0') }  # dev builds: 0.0.0.0
$vnum = ($v[0..3] | ForEach-Object { [Math]::Min([int]$_, 65535) }) -join ','

function VersionInfo([string]$desc, [string]$file) {
@"
1 VERSIONINFO
FILEVERSION $vnum
PRODUCTVERSION $vnum
FILEOS 0x40004
FILETYPE 0x1
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904B0"
    BEGIN
      VALUE "CompanyName", "Thiscesarr"
      VALUE "FileDescription", "$desc"
      VALUE "FileVersion", "$Version"
      VALUE "ProductName", "TaskbarClear"
      VALUE "ProductVersion", "$Version"
      VALUE "LegalCopyright", "MIT License"
      VALUE "OriginalFilename", "$file"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
"@
}

function Zcc([string]$what, [string]$cmdline) {
    cmd /c "`"$Zig`" cc $common $cmdline 2>&1"
    if ($LASTEXITCODE) { throw "$what build failed" }
}

$ico = Fwd "$PSScriptRoot\assets\TaskbarClear.ico"
"#define TBC_VERSION `"$Version`"" | Set-Content "$gen\tbc_version.h" -Encoding ascii

# 1. hook DLL (loaded into explorer.exe)
@"
1 ICON "$ico"
$(VersionInfo 'TaskbarClear taskbar hook' $HookName)
"@ | Set-Content "$gen\hook.rc" -Encoding ascii
Zcc 'hook' "-DTBC_LOG=$Log $Extra -shared -Wl,--entry=DllMain `"$src\hook.c`" `"$gen\hook.rc`" -lkernel32 -luser32 -lgdi32 -ldwmapi -lshell32 -ladvapi32 -o `"$Out\$HookName`""

# 2. resident app
@"
1 ICON "$ico"
1 24 "$(Fwd "$src\app.manifest")"
$(VersionInfo 'TaskbarClear' 'TaskbarClear.exe')
"@ | Set-Content "$gen\app.rc" -Encoding ascii
Zcc 'app' "-Wl,--entry=start -Wl,--subsystem,windows `"$src\main.c`" `"$gen\app.rc`" -lkernel32 -o `"$Out\TaskbarClear.exe`""

# 3. installer embedding both
@"
1 ICON "$ico"
1 24 "$(Fwd "$src\setup.manifest")"
101 RCDATA "$(Fwd "$Out\TaskbarClear.exe")"
102 RCDATA "$(Fwd "$Out\$HookName")"
$(VersionInfo 'TaskbarClear Setup' 'TaskbarClearSetup.exe')
"@ | Set-Content "$gen\setup.rc" -Encoding ascii
Zcc 'setup' "-include `"$gen\tbc_version.h`" -Wl,--entry=start -Wl,--subsystem,windows `"$src\setup.c`" `"$gen\setup.rc`" -lkernel32 -luser32 -ladvapi32 -lcomctl32 -o `"$Out\TaskbarClearSetup.exe`""

Remove-Item "$Out\*.pdb", "$Out\*.lib" -ErrorAction SilentlyContinue
Remove-Item $gen -Recurse -Force -ErrorAction SilentlyContinue
Get-ChildItem $Out -File | Select-Object Name, Length
