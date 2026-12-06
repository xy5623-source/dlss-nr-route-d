# check.ps1 -- one command: rebuild, parity, and a hook smoke for both networks.
#   powershell -ExecutionPolicy Bypass -File tools\check.ps1
#   ... -SkipBuild   ... -UpdateBaseline   ... -SkipSmall
# Exit code 0 when everything passes.
param([switch]$UpdateBaseline, [switch]$SkipBuild, [switch]$SkipSmall, [switch]$UpdateHashes)
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $root
# Tools and weights come from the environment: this gate has to run on a machine that is not the
# one it was written on. PARITY_PYTHON / CMAKE_EXE override the PATH lookup; NR_WEIGHTS is the
# HT network and is required; NR_WEIGHTS_SMALL is optional and defaults to <tree>\small\...
$py = if ($env:PARITY_PYTHON) { $env:PARITY_PYTHON } else { (Get-Command python -ErrorAction SilentlyContinue).Source }
if (-not $py) { Write-Host 'python not found: put it on PATH or set PARITY_PYTHON'; exit 2 }
$cm = if ($env:CMAKE_EXE) { $env:CMAKE_EXE } else { (Get-Command cmake -ErrorAction SilentlyContinue).Source }
if (-not $cm) { Write-Host 'cmake not found: put it on PATH or set CMAKE_EXE'; exit 2 }
if (-not $env:VULKAN_SDK -and (Test-Path 'C:\VulkanSDK\1.4.363.0\Include')) { $env:VULKAN_SDK = 'C:\VulkanSDK\1.4.363.0' }
$weights = $env:NR_WEIGHTS
if (-not $weights) { Write-Host 'NR_WEIGHTS is not set: point it at the HT safetensors you extracted'; exit 2 }
$small = if ($env:NR_WEIGHTS_SMALL) { $env:NR_WEIGHTS_SMALL } else { Join-Path $root 'small\small-logical.safetensors' }
$fail = 0

# the environment this script sets is its own: put it back when it exits
$saved = @{}
foreach ($name in 'NR_WEIGHTS','NR_WEIGHTS_SMALL','NR_MODEL','NR_SCALE','NR_EVERY','NR_UI_MASK','NR_HOOK_LOG','NR_ADAPT','NR_INPUT_VIEW','NR_INPUT_FP16','NR_FEATURES_VRAM','NR_PROFILE') {
    $saved[$name] = [Environment]::GetEnvironmentVariable($name)
}

if (-not $SkipBuild) {
    Write-Host "== build (vulkan frame library) =="
    & $cm --build build-vk --config Release --target nr_frame xmx -- /m 2>&1 | Select-Object -Last 3 | ForEach-Object { $_.Trim() }
    if ($LASTEXITCODE -ne 0) { Write-Host "BUILD FAILED"; $fail = 1 }
    & cmd /c "tools\build_nrdump.bat" 2>&1 | Select-Object -Last 1 | ForEach-Object { $_.Trim() }
}

# Nothing above builds the hook DLL, but every smoke below runs it. A link that failed (LNK1104 when
# a previous run's d3dtest still held the file) leaves the old DLL in place and the whole gate
# goes green against a binary that does not match the source -- it happened on 2026-10-29.
# Pair each binary with the sources that actually go into it. d3dtest.c is not part of
# hook.dll (build_hook.bat compiles hook.c; build_test.bat compiles d3dtest.c), and treating
# every .c in the folder as hook.dll's input made an edit to the test app look like a stale DLL.
$hookDir = Join-Path $root 'hook'
function Test-Stale([string]$binary, [string[]]$sources, [string]$how) {
    $b = Join-Path $hookDir $binary
    if (-not (Test-Path $b)) { Write-Host "$binary is missing -- $how"; $script:fail = 1; return }
    $newest = $null
    foreach ($s in $sources) {
        $f = Join-Path $hookDir $s
        if ((Test-Path $f) -and (-not $newest -or (Get-Item $f).LastWriteTime -gt $newest.LastWriteTime)) {
            $newest = Get-Item $f
        }
    }
    if ($newest -and $newest.LastWriteTime -gt (Get-Item $b).LastWriteTime) {
        Write-Host ("STALE {0}: {1} is {2:HH:mm:ss}, binary is {3:HH:mm:ss} -- {4}" -f
            $binary, $newest.Name, $newest.LastWriteTime, (Get-Item $b).LastWriteTime, $how)
        $script:fail = 1
    }
}
$hookHeaders = @(Get-ChildItem $hookDir -Filter *.h -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
Test-Stale 'hook.dll' (@('hook.c') + $hookHeaders) 'rebuild it with build_hook.bat'
Test-Stale 'd3dtest.exe' @('d3dtest.c') 'rebuild it with build_test.bat'

Write-Host "== parity: C vs PyTorch (HT, 1280x720, same field and same skip rule) =="
$env:PATH = (Join-Path $root 'build-vk') + ';' + $env:PATH
# --field c: the Python reference at the C library's field (1344x768 for 1280x720); without it the
# two sides run different fields and the number is not a C-vs-Python comparison (LOG 12).
# --oracle c: the Python side with the C's skip rule (tools/nr_oracle.py), so the number measures
# the implementation rather than the one design difference (LOG 13).
$pargs = @('tools\parity.py', '--image', 'small\test720.png', '--weights', $weights, '--model', 'ht', '--field', 'c', '--oracle', 'c')
if ($UpdateBaseline) { $pargs += '--update-baseline' }
& $py @pargs 2>&1 | Select-Object -Last 2 | ForEach-Object { $_.Trim() }
if ($LASTEXITCODE -ne 0) { $fail = 1 }

# One smoke per network: the open line has to name the model and the depth the library read out
# of the file, and the frames have to keep coming. NR_UI_MASK=0 on purpose -- the static-frame
# reuse would skip the network on the still test image and the smoke would prove nothing.
function Invoke-HookSmoke {
    param([string]$Name, [string]$WeightsPath, [int]$ExpectedBlocks)
    $log = Join-Path $root ("tmp-parity\smoke-" + $Name + ".log")
    New-Item -ItemType Directory -Force -Path (Split-Path $log) | Out-Null
    Remove-Item $log -ErrorAction SilentlyContinue
    $env:NR_WEIGHTS = $WeightsPath
    $env:NR_WEIGHTS_SMALL = $small
    $env:NR_MODEL = if ($Name -eq "small") { "small" } else { "ht" }
    $env:NR_SCALE = "0.4"
    $env:NR_EVERY = "1"
    $env:NR_UI_MASK = "0"
    $env:NR_ADAPT = "0"          # deterministic: the smoke measures the network, not the controller
    $env:NR_HOOK_LOG = $log
    Get-Process d3dtest,nrhook -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 400
    Start-Process -FilePath (Join-Path $root "hook\nrhook.exe") -ArgumentList @(
        (Join-Path $root "hook\hook.dll"), (Join-Path $root "hook\d3dtest.exe"),
        (Join-Path $root "small\test720.bmp")) -WorkingDirectory (Join-Path $root "hook") | Out-Null
    Start-Sleep -Seconds 6
    Get-Process d3dtest,nrhook -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 400
    $text = if (Test-Path $log) { Get-Content $log -Raw } else { "" }
    $open = [regex]::Match($text, "NR open[^\r\n]*")
    $blocks = [regex]::Match($open.Value, "blocks=(\d+)")
    $frames = ([regex]::Matches($text, "frames=(\d+)") | ForEach-Object { [int]$_.Groups[1].Value } | Measure-Object -Maximum).Maximum
    $nr = [regex]::Matches($text, "nr_ms=([0-9.]+)") | ForEach-Object { [double]$_.Groups[1].Value }
    $nrMedian = if ($nr) { ($nr | Sort-Object)[[int](($nr.Count - 1) / 2)] } else { 0 }
    # the hook defaults NR_INPUT_VIEW on (in-place features, LOG 41); the log has to show it took
    $inPlace = $text -match "input_view env=1"
    $ok = $open.Success -and ($open.Value -match ("model=" + $Name)) -and $blocks.Success -and
          ([int]$blocks.Groups[1].Value -eq $ExpectedBlocks) -and $frames -and ($frames -ge 60) -and $inPlace
    if ($ok) {
        Write-Host ("  {0,-5} PASS  blocks={1} frames={2} nr_ms~{3:N1} in-place-input" -f $Name, $blocks.Groups[1].Value, $frames, $nrMedian)
        Write-Host ("        " + $open.Value)
    } else {
        Write-Host ("  {0,-5} FAIL  open=[{1}] frames={2} (look at {3})" -f $Name, $open.Value, $frames, $log)
    }
    return $ok
}

Write-Host "== hook smoke (d3dtest, 6 s each, both networks) =="
if (-not (Invoke-HookSmoke -Name "ht" -WeightsPath $weights -ExpectedBlocks 71)) { $fail = 1 }
if (-not $SkipSmall) {
    if (-not (Invoke-HookSmoke -Name "small" -WeightsPath $small -ExpectedBlocks 31)) { $fail = 1 }
}

# Bit identity: the dumped frame, hashed. The project rule is that every optimisation keeps the
# output bits; this is the check that notices when one does not (tools/frame-hashes.txt holds the
# last accepted numbers, -UpdateHashes rewrites them after a deliberate change).
# --- resize coverage ---------------------------------------------------------------
# ResizeBuffers is its own code path: the hook frees every buffer and closes the live session,
# and the next frame has to rebuild both. Nothing else in this script reaches it, and a bug
# there (LOG 85) left DLSS-NR off for the whole process while every other check stayed green.
# Two attempts: on a busy machine d3dtest occasionally spends the whole 8 s window before its
# first Present (seen once, 2026-10-29), and a smoke that silently skips is worse than one that
# runs twice. If neither attempt presents, this fails rather than warns.
Write-Host "== resize smoke (d3dtest, 1280x720 -> 960x540 after 60 frames) =="
$rlog = Join-Path $root "tmp-parity\smoke-resize.log"
$env:NR_WEIGHTS = $weights
$env:NR_WEIGHTS_SMALL = $small
$env:NR_MODEL = "ht"
$env:NR_SCALE = "0.4"
$env:NR_EVERY = "1"
$env:NR_UI_MASK = "0"
$env:NR_ADAPT = "0"
$env:NR_HOOK_LOG = $rlog
$rtext = ""
foreach ($attempt in 1..2) {
    Remove-Item $rlog -ErrorAction SilentlyContinue
    Get-Process d3dtest,nrhook -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 700
    Start-Process -FilePath (Join-Path $root "hook\nrhook.exe") -ArgumentList @(
        (Join-Path $root "hook\hook.dll"), (Join-Path $root "hook\d3dtest.exe"),
        (Join-Path $root "small\test720.bmp"), "960", "540") -WorkingDirectory (Join-Path $root "hook") | Out-Null
    Start-Sleep -Seconds 9
    Get-Process d3dtest,nrhook -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 700
    $rtext = if (Test-Path $rlog) { Get-Content $rlog -Raw } else { "" }
    if ($rtext -match "ResizeBuffers 960x540") { break }
    if ($attempt -lt 2) { Write-Host "  (attempt $attempt never presented; retrying once)" }
}
$resized = $rtext -match "ResizeBuffers 960x540"
$fault = $rtext -match "!! exception 0x"
$removed = $rtext -match "readback buffer failed hr=0x887a0005"
$rebuilt = $rtext -match "init: bb 960x540"
# the network has to keep running at the NEW size, not just rebuild once and stop
$afterFrames = ([regex]::Matches($rtext, "frames=[0-9]+ 960x540")).Count
if ($resized -and -not $fault -and $rebuilt -and -not $removed -and $afterFrames -ge 1) {
    Write-Host "  resize PASS  rebuilt at 960x540, $afterFrames frame reports at the new size, no fault"
} elseif ($resized -and -not $fault -and $rebuilt -and -not $removed) {
    Write-Host "  resize FAIL  rebuilt at 960x540 but the network never reported a frame there"
} elseif ($resized -and -not $fault -and $rebuilt) {
    Write-Host "  resize FAIL  the device reports removed while rebuilding:"
    Write-Host ("        " + (($rtext -split "ResizeBuffers hr=")[-1] -split "`n" | Where-Object { $_ -match "readback buffer failed" } | Select-Object -First 1))
} elseif ($resized -and $fault) {
    Write-Host "  resize FAIL  an exception was raised inside the frame path after the resize"
} else {
    Write-Host "  resize FAIL  d3dtest never presented in either attempt (log: $rlog)"
    $fail = 1
}

# --- live switch ----------------------------------------------------------------
# F8 / NR_SWITCH_FILE reopen the other network. The failure this catches is silent: with
# NR_WEIGHTS_SMALL unset the switch used to reopen the SAME file and log "ht -> ht" (LOG 89),
# which looks like a working hotkey. The trigger file is the deterministic way to drive it.
Write-Host "== live switch (d3dtest, ht -> small -> ht through NR_SWITCH_FILE) =="
$slog = Join-Path $root "tmp-parity\smoke-switch.log"
$strig = Join-Path $root "tmp-parity\switch.txt"
Remove-Item $slog,$strig -ErrorAction SilentlyContinue
$env:NR_WEIGHTS = $weights
$env:NR_WEIGHTS_SMALL = $small
$env:NR_MODEL = "ht"
$env:NR_SCALE = "0.4"
$env:NR_EVERY = "1"
$env:NR_UI_MASK = "0"
$env:NR_ADAPT = "0"
$env:NR_HOOK_LOG = $slog
$env:NR_SWITCH_FILE = $strig
Get-Process d3dtest,nrhook -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 300
Start-Process -FilePath (Join-Path $root "hook\nrhook.exe") -ArgumentList @(
    (Join-Path $root "hook\hook.dll"), (Join-Path $root "hook\d3dtest.exe"),
    (Join-Path $root "small\test720.bmp")) -WorkingDirectory (Join-Path $root "hook") | Out-Null
Start-Sleep -Seconds 5
Set-Content -Path $strig -Value "small" -NoNewline
Start-Sleep -Seconds 3
Set-Content -Path $strig -Value "ht" -NoNewline
Start-Sleep -Seconds 3
Get-Process d3dtest,nrhook -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 300
$stext = if (Test-Path $slog) { Get-Content $slog -Raw } else { "" }
$toSmall = $stext -match "ht -> small in [0-9]+ ms \(blocks 71 -> 31"
$toHt = $stext -match "small -> ht in [0-9]+ ms \(blocks 31 -> 71"
if ($toSmall -and $toHt) {
    Write-Host "  switch PASS  ht -> small -> ht, blocks 71/31/71"
} else {
    Write-Host "  switch FAIL  the log does not show both reopens:"
    (Get-Content $slog -ErrorAction SilentlyContinue | Select-String "switch:|NR open runtime=") |
        Select-Object -Last 6 | ForEach-Object { Write-Host ("        " + $_.Line) }
    $fail = 1
}
Remove-Item $strig -ErrorAction SilentlyContinue

Write-Host "== bit identity (nrdump, both networks, scale 0.4) =="
$hashFile = Join-Path $root "tools/frame-hashes.txt"
$expect = @{}
if (Test-Path $hashFile) {
    foreach ($line in (Get-Content $hashFile)) {
        $p = $line.Trim() -split "\s+"
        if ($p.Count -eq 2) { $expect[$p[0]] = $p[1] }
    }
}
$fresh = @()
$dump = Join-Path $root "tools/nrdump.exe"
$lib = Join-Path $root "build-vk/libdlssnr.lib"
# Staleness guard: the tool has to be built against the library this tree just built. It once
# linked an import library of an older build/libnr_frame.dll, so the hashes came from yesterday's
# code while the gate called them bit identity (LOG 51).
if ((Test-Path $dump) -and (Test-Path $lib) -and
    ((Get-Item $dump).LastWriteTime -lt (Get-Item $lib).LastWriteTime)) {
    Write-Host "  nrdump.exe is older than libdlssnr.lib -- rebuild it (tools/build_nrdump.bat)"
    $fail = 1
}
$testBmp = Join-Path $root "small/test720.bmp"
foreach ($pair in @(@("ht", $weights), @("small", $small))) {
    $name = $pair[0]
    if (-not (Test-Path $dump)) { Write-Host "  nrdump.exe missing (run without -SkipBuild)"; $fail = 1; break }
    $bmp = Join-Path $root ("tmp-parity/id-" + $name + ".bmp")
    Remove-Item $bmp -ErrorAction SilentlyContinue
    & $dump $pair[1] $testBmp $bmp 0.4 | Out-Null
    if (-not (Test-Path $bmp)) { Write-Host ("  {0,-5} FAIL  no dump" -f $name); $fail = 1; continue }
    $h = (Get-FileHash $bmp -Algorithm SHA256).Hash.ToLower()
    $fresh += ("{0} {1}" -f $name, $h)
    if ($UpdateHashes -or -not $expect.ContainsKey($name)) {
        Write-Host ("  {0,-5} baseline {1}" -f $name, $h)
    } elseif ($expect[$name] -eq $h) {
        Write-Host ("  {0,-5} PASS  bit-identical ({1})" -f $name, $h.Substring(0, 16))
    } else {
        Write-Host ("  {0,-5} FAIL  hash {1} != {2} (a numerical change?)" -f $name, $h.Substring(0, 16), $expect[$name].Substring(0, 16))
        $fail = 1
    }
}
if ($UpdateHashes -and $fresh.Count) { Set-Content -Path $hashFile -Value $fresh -Encoding ASCII }

foreach ($name in $saved.Keys) {
    if ($null -eq $saved[$name]) { Remove-Item ("Env:" + $name) -ErrorAction SilentlyContinue }
    else { Set-Item ("Env:" + $name) $saved[$name] }
}

Write-Host ""
if ($fail -eq 0) { Write-Host "ALL CHECKS PASSED"; exit 0 } else { Write-Host "CHECKS FAILED"; exit 1 }
