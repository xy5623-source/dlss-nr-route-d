# smoke_model.ps1 -- run the hook for N seconds on one model and report what it costs.
#   powershell -ExecutionPolicy Bypass -File tools\smoke_model.ps1 -Model small -Seconds 8
param([string]$Model = "ht", [int]$Seconds = 8, [string]$Scale = "0.4", [string]$Every = "1")
$ErrorActionPreference = "Continue"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $root
$ht = $env:NR_WEIGHTS
if (-not $ht) { Write-Host "NR_WEIGHTS is not set: point it at the HT safetensors you extracted"; exit 2 }
$small = $env:NR_WEIGHTS_SMALL
if (-not $small) { $small = Join-Path $root "small\small-logical.safetensors" }
$log = Join-Path $root "tmp-parity\smoke_$Model.log"
New-Item -ItemType Directory -Force -Path (Split-Path $log) | Out-Null
Remove-Item $log -ErrorAction SilentlyContinue
$env:NR_WEIGHTS = if ($Model -eq "small") { $small } else { $ht }
$env:NR_WEIGHTS_SMALL = $small
$env:NR_MODEL = $Model
$env:NR_SCALE = $Scale
$env:NR_EVERY = $Every
# the static-frame reuse would skip the network on a still test image, and then the model
# costs nothing: mask off, the hook runs it every frame
$env:NR_UI_MASK = "0"
$env:NR_HOOK_LOG = $log
Get-Process d3dtest,nrhook -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 400
$p = Start-Process -FilePath (Join-Path $root "hook\nrhook.exe") -ArgumentList @(
    (Join-Path $root "hook\hook.dll"), (Join-Path $root "hook\d3dtest.exe"),
    (Join-Path $root "small\test720.bmp")) -WorkingDirectory (Join-Path $root "hook") -PassThru
Start-Sleep -Seconds $Seconds
Get-Process d3dtest,nrhook -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 300
if (-not (Test-Path $log)) { Write-Host "no log at $log"; exit 1 }
$text = Get-Content $log -Raw
$open = [regex]::Match($text, "NR open[^\r\n]*")
Write-Host ("log: " + $open.Value)
$nr = [regex]::Matches($text, "nr_ms=([0-9.]+) runs=(\d+)") | ForEach-Object {
    [pscustomobject]@{ ms = [double]$_.Groups[1].Value; runs = [int]$_.Groups[2].Value } }
if ($nr.Count -eq 0) { Write-Host "no nr_ms lines: NR never ran"; exit 1 }
$steady = $nr | Select-Object -Skip ([Math]::Min(2, $nr.Count - 1))
$avg = ($steady | Measure-Object -Property ms -Average).Average
$frames = [regex]::Matches($text, "frames=(\d+)") | ForEach-Object { [int]$_.Groups[1].Value }
$lastFrames = ($frames | Measure-Object -Maximum).Maximum
Write-Host ("model={0} scale={1} every={2}: nr_ms avg={3:N2} (over {4} samples), frames={5} in {6}s ~ {7:N0} fps" -f `
    $Model, $Scale, $Every, $avg, $steady.Count, $lastFrames, $Seconds, ($lastFrames / $Seconds))
Write-Host ("  per-sample: " + (($steady | ForEach-Object { "{0:N1}" -f $_.ms }) -join ", "))
