# Prints how much memory TaskbarClear is using right now.
#   powershell -ExecutionPolicy Bypass -File tools\measure.ps1
$p = Get-Process TaskbarClear -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $p) { 'TaskbarClear is not running.'; exit 1 }
$perf = Get-CimInstance Win32_PerfFormattedData_PerfProc_Process -Filter "IDProcess=$($p.Id)"
$hook = (Get-Process explorer | Select-Object -First 1).Modules | Where-Object ModuleName -like 'TaskbarClearHook*' | Select-Object -Last 1

[pscustomobject]@{
    'Memory (Task Manager, private working set)' = '{0:N0} KB' -f ($perf.WorkingSetPrivate / 1KB)
    'Working set (incl. shared system DLLs)'     = '{0:N0} KB' -f ($p.WorkingSet64 / 1KB)
    'Commit / private bytes'                     = '{0:N0} KB' -f ($p.PrivateMemorySize64 / 1KB)
    'Threads'                                    = $p.Threads.Count
    'CPU time since start'                       = '{0:N3} s' -f $p.TotalProcessorTime.TotalSeconds
    'Loaded modules'                             = ($p.Modules | ForEach-Object ModuleName) -join ', '
    'Hook DLL inside explorer'                   = if ($hook) { '{0} ({1:N0} KB image)' -f $hook.ModuleName, ($hook.ModuleMemorySize / 1KB) } else { 'not loaded' }
} | Format-List
