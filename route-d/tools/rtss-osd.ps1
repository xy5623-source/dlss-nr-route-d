# rtss-osd.ps1 -- turn RTSS's hooking + per-game OSD on, or put the profiles back exactly.
#   powershell -ExecutionPolicy Bypass -File tools\rtss-osd.ps1 -Exe SN-Win64-Shipping.exe
#   powershell -ExecutionPolicy Bypass -File tools\rtss-osd.ps1 -Restore
#   ... -DryRun     print the plan, change nothing (works without elevation)
# The profiles live under 'C:\Program Files (x86)\...', so -On and -Restore need an elevated shell.
param(
    [string]$Exe = 'SN-Win64-Shipping.exe',
    [switch]$Restore,
    [switch]$DryRun,
    [switch]$NoRestart
)
$ErrorActionPreference = 'Stop'
$rtss = 'C:\Program Files (x86)\RivaTuner Statistics Server'
$globalCfg = Join-Path $rtss 'Profiles\Global'
$profCfg = Join-Path $rtss ('Profiles\' + $Exe + '.cfg')
$backupDir = 'F:\DS_WorkS\dlss-nr\logs\rtss-backup'

function Show([string]$p) {
    if (-not (Test-Path $p)) { Write-Host ('  missing: ' + $p); return }
    Write-Host ('  ' + $p)
    Select-String -Path $p -Pattern '^(EnableHooking|HookDXGI|HookDirect3D12|EnableOSD)=' |
        ForEach-Object { Write-Host ('    ' + $_.Line) }
}

Write-Host 'RTSS profiles as they are now:'
Show $globalCfg
Show $profCfg

if ($Restore) {
    $g = Join-Path $backupDir 'Global'
    $p = Join-Path $backupDir ($Exe + '.cfg')
    if (-not (Test-Path $g)) { throw 'no backup in ' + $backupDir + ' -- nothing to restore' }
    if ($DryRun) { Write-Host ('dry run: would copy ' + $g + ' -> ' + $globalCfg); Write-Host ('dry run: would copy ' + $p + ' -> ' + $profCfg); exit 0 }
    Copy-Item $g $globalCfg -Force
    if (Test-Path $p) { Copy-Item $p $profCfg -Force }
    Write-Host 'profiles restored from backup'
} elseif ($DryRun) {
    Write-Host 'dry run: would set, in Global: EnableHooking=1 HookDXGI=1 HookDirect3D12=1 (EnableOSD left 0 so no other app gets an OSD)'
    Write-Host ('dry run: would set, in ' + $Exe + '.cfg: EnableHooking=1 HookDXGI=1 HookDirect3D12=1 EnableOSD=1')
    Write-Host ('dry run: would back both up to ' + $backupDir)
    exit 0
} else {
    if (-not (Test-Path $globalCfg)) { throw ('not found: ' + $globalCfg) }
    if (-not (Test-Path $backupDir)) { New-Item -ItemType Directory -Path $backupDir | Out-Null }
    $gb = Join-Path $backupDir 'Global'
    $pb = Join-Path $backupDir ($Exe + '.cfg')
    if (-not (Test-Path $gb)) { Copy-Item $globalCfg $gb -Force }
    if ((Test-Path $profCfg) -and -not (Test-Path $pb)) { Copy-Item $profCfg $pb -Force }
    $t = [IO.File]::ReadAllText($globalCfg)
    $t = [regex]::Replace($t, '(?m)^EnableHooking=\d+', 'EnableHooking=1')
    $t = [regex]::Replace($t, '(?m)^HookDXGI=\d+', 'HookDXGI=1')
    $t = [regex]::Replace($t, '(?m)^HookDirect3D12=\d+', 'HookDirect3D12=1')
    [IO.File]::WriteAllText($globalCfg, $t)
    if (-not (Test-Path $profCfg)) {
        $tpl = Join-Path $rtss 'Profiles\Global'
        $src = [IO.File]::ReadAllText($tpl)
        [IO.File]::WriteAllText($profCfg, $src)
        Write-Host ('created ' + $profCfg + ' from Global (the per-app default)')
    }
    # the per-app profile carries the hooking keys too and they override Global's, so the same
    # three have to be set here or RTSS still injects nothing into this game
    $t = [IO.File]::ReadAllText($profCfg)
    $t = [regex]::Replace($t, '(?m)^EnableHooking=\d+', 'EnableHooking=1')
    $t = [regex]::Replace($t, '(?m)^HookDXGI=\d+', 'HookDXGI=1')
    $t = [regex]::Replace($t, '(?m)^HookDirect3D12=\d+', 'HookDirect3D12=1')
    $t = [regex]::Replace($t, '(?m)^EnableOSD=\d+', 'EnableOSD=1')
    [IO.File]::WriteAllText($profCfg, $t)
    Write-Host 'profiles written (hooking + OSD in the per-app profile; Global keeps EnableOSD=0)'
}

if (-not $NoRestart -and -not $DryRun) {
    # the hooking flags are read when RTSS starts, so a restart is what makes them take
    $p = Get-Process RTSS -ErrorAction SilentlyContinue
    if ($p) { $p | Stop-Process -Force; Start-Sleep -Milliseconds 800 }
    Start-Process (Join-Path $rtss 'RTSS.exe')
    Start-Sleep -Seconds 3
    Write-Host ('RTSS restarted: ' + ((Get-Process RTSS -ErrorAction SilentlyContinue) | Select-Object -First 1 -ExpandProperty Id))
}

Write-Host 'now:'
Show $globalCfg
Show $profCfg
