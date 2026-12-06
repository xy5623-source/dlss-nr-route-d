# measure_models.ps1 -- run the hook on HT and SMALL interleaved, warm up, and report what
# each costs. Alternating the presets is the point: the GPU's clock governor reacts to how
# much idle time a preset leaves (upstream measured A at 1636 MHz and B at 1157 on an Arc
# 140V), so a back-to-back A/B pair inside one session sees nearly the same clock, while a
# separate A run and B run do not. The first -Warmup seconds of every run are discarded.
#
#   powershell -ExecutionPolicy Bypass -File tools\measure_models.ps1
#   powershell -ExecutionPolicy Bypass -File tools\measure_models.ps1 -Rounds 3 -Scale 1.0
param(
    [string[]]$Models = @("ht", "small"),
    [int]$Rounds = 2,
    [int]$Warmup = 3,
    [int]$Measure = 8,
    [string]$Scale = "0.4",
    [string]$Every = "1"
)
$ErrorActionPreference = "Continue"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $root
$ht = $env:NR_WEIGHTS
if (-not $ht) { Write-Host "NR_WEIGHTS is not set: point it at the HT safetensors you extracted"; exit 2 }
$sm = $env:NR_WEIGHTS_SMALL
if (-not $sm) { $sm = Join-Path $root "small\small-logical.safetensors" }
$paths = @{
    ht    = $ht
    small = $sm
}
$log = Join-Path $root "tmp-parity\measure.log"

function Invoke-One {
    param([string]$Model)
    Remove-Item $log -ErrorAction SilentlyContinue
    $env:NR_WEIGHTS = $paths[$Model]
    $env:NR_WEIGHTS_SMALL = $paths["small"]
    $env:NR_MODEL = $Model
    $env:NR_SCALE = $Scale
    $env:NR_EVERY = $Every
    $env:NR_UI_MASK = "0"          # the static-frame reuse would skip the network entirely
    $env:NR_HOOK_LOG = $log
    Get-Process d3dtest, nrhook -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 400
    Start-Process -FilePath (Join-Path $root "hook\nrhook.exe") -ArgumentList @(
        (Join-Path $root "hook\hook.dll"), (Join-Path $root "hook\d3dtest.exe"),
        (Join-Path $root "small\test720.bmp")) -WorkingDirectory (Join-Path $root "hook") | Out-Null
    Start-Sleep -Seconds $Warmup
    $mark = @(Get-Content $log -ErrorAction SilentlyContinue).Count
    Start-Sleep -Seconds $Measure
    Get-Process d3dtest, nrhook -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 600
    $tail = @(Get-Content $log -ErrorAction SilentlyContinue) | Select-Object -Skip $mark
    $samples = @()
    $frames = @()
    $times = @()
    foreach ($line in $tail) {
        $m = [regex]::Match($line, "frames=(\d+).*nr_ms=([0-9.]+) runs=(\d+)(?: t_ms=(\d+))?")
        if ($m.Success) {
            $samples += [double]$m.Groups[2].Value
            $frames += [int]$m.Groups[1].Value
            if ($m.Groups[4].Success) { $times += [int]$m.Groups[4].Value }
        }
    }
    $steady = $samples | Sort-Object
    $median = if ($steady.Count -eq 0) { [double]::NaN }
              elseif ($steady.Count % 2 -eq 1) { $steady[[int](($steady.Count - 1) / 2)] }
              else { ($steady[$steady.Count / 2 - 1] + $steady[$steady.Count / 2]) / 2 }
    # the rate from the hook's own clock (t_ms) when the log carries it, else the window
    $fps = [double]::NaN
    if ($frames.Count -ge 2 -and $times.Count -ge 2 -and $times[-1] -gt $times[0]) {
        $fps = ($frames[-1] - $frames[0]) * 1000.0 / ($times[-1] - $times[0])
    } elseif ($frames.Count -ge 2) {
        $fps = ($frames[-1] - $frames[0]) / [double]$Measure
    }
    [pscustomobject]@{ model = $Model; median = [double]$median; samples = $samples;
                       count = $steady.Count; fps = [double]$fps }
}

Write-Host ("measuring " + ($Models -join "/") + " at scale $Scale, every ${Every}: " +
            "$Warmup s warm-up + $Measure s measured, $Rounds alternating rounds")
$results = @{}
foreach ($model in $Models) { $results[$model] = @() }
for ($round = 1; $round -le $Rounds; $round++) {
    # odd rounds A then B, even rounds B then A: clock drift lands on both presets in turn
    $order = if ($round % 2 -eq 1) { $Models } else { @($Models[($Models.Count - 1)..0]) }
    $line = "round $round"
    foreach ($model in $order) {
        $r = Invoke-One -Model $model
        $results[$model] += $r
        $shown = if ([double]::IsNaN($r.median)) { "n/a" } else { "{0:N2} ms (n={1})" -f $r.median, $r.count }
        $line += "  |  $model $shown"
    }
    Write-Host $line
}

Write-Host ""
Write-Host "model   nr_ms median (rounds)          fps (measured window)"
foreach ($model in $Models) {
    $med = ($results[$model] | ForEach-Object { $_.median }) | Where-Object { -not [double]::IsNaN($_) }
    $fps = ($results[$model] | ForEach-Object { $_.fps }) | Where-Object { -not [double]::IsNaN($_) }
    $median = if ($med) { ($med | Sort-Object)[[int](($med.Count - 1) / 2)] } else { [double]::NaN }
    $rate = if ($fps) { ($fps | Sort-Object)[[int](($fps.Count - 1) / 2)] } else { [double]::NaN }
    "{0,-7} {1,-28} {2}" -f $model, ("{0:N2} ms  [{1}]" -f $median, (($med | ForEach-Object { "{0:N1}" -f $_ }) -join ", ")),
        ("{0:N1}" -f $rate)
}
if ($Models -contains "ht" -and $Models -contains "small") {
    $a = (($results["ht"] | ForEach-Object { $_.median }) | Where-Object { -not [double]::IsNaN($_) } | Sort-Object)
    $b = (($results["small"] | ForEach-Object { $_.median }) | Where-Object { -not [double]::IsNaN($_) } | Sort-Object)
    if ($a -and $b) {
        $ma = $a[[int](($a.Count - 1) / 2)]; $mb = $b[[int](($b.Count - 1) / 2)]
        "small / ht = {0:N3}  ({1:N1}%)" -f ($mb / $ma), (($mb / $ma - 1) * 100)
    }
}
