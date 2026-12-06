# route-d — DLSS 5 neural rendering on Intel Arc through a DirectX 12 Present hook

A fourth way to get NVIDIA's DLSS neural renderer into a DirectX 12 game on an
Intel Arc GPU, next to the two the upstream project uses: hook `Present`, take
the finished back buffer, run the network on it, and hand it back.

Upstream (`dlss-nr-on-intel`) reaches DirectX 12 through the game's own XeSS, or
through a FSR 3.1 proxy. Plenty of games ship neither. This route needs nothing
from the game but a swap chain.

## What it does

* a `dxgi` `Present` hook in-process, plus adoption of every DIRECT command queue
  the game creates;
* per frame: back buffer → READBACK buffer → CPU → `nr_frame_live_run()` → CPU →
  back buffer. The frame library's compute backend is Vulkan (`libxmx`), adopted
  inside the same D3D12 process;
* a static-frame path: when the picture barely changes, the network is skipped and
  only the pixels that moved are taken from the current frame (so a hover, a
  blinking prompt or a cursor still shows);
* every knob is an environment variable (`NR_SCALE`, `NR_EVERY`, `NR_UI_MASK`,
  `NR_UI_THRESH`, `NR_UI_HOLD`, `NR_DETAIL`, `NR_COLOUR`, `NR_TEMPORAL`,
  `NR_INTENSITY`, `NR_MODEL`, `NR_WEIGHTS`, `NR_WEIGHTS_SMALL`, `NR_PROFILE`, …).

## Measured on an Arc B580 (network HT, render scale 0.40)

| | 1280×720 | 1920×1080 |
| --- | ---: | ---: |
| one frame, end to end | ≈19 ms | ≈34 ms |
| GPU passes (415 a frame) | 10.3 ms | 17.2 ms |
| — of which the staged GEMM | 7.5 ms | 11.9 ms |
| compose + encode | 3.1 ms | 6.8 ms |
| decode + resample + features + noise | 2.6 ms | 4.9 ms |
| pass submission + transfer | ≈1.2 ms | ≈2.3 ms |

The CPU side is memory-bound: `nr_decode8` runs at 32.5 GB/s against 37.6 GB/s for
a plain `memcpy` of the same buffer at 1080p. That is where the next work is.

## Status

* **Works**: DeathlyStillness (UE5, launched with `-dx12`) at 1080p, menus and play.
* **Does not work**: Cyberpunk 2077 — the readback path dies with `0x80000003`
  (`STATUS_BREAKPOINT`); that one is not investigated.
* **Gate**: `tools/check.ps1` runs parity against the PyTorch reference
  (51.29 dB), two hook smoke runs, a resize smoke, a live network switch, and two
  bit-identity dumps (`3c9ae5a9b587fa97` HT, `c975febcdbfd3eb9` SMALL).

## Layout

| path | what |
| --- | --- |
| `hook/` | the hook itself (`hook.c`), the injector, `d3dtest` (a stand-in D3D12 app for the gate), launchers, and `nrtray.ini.example` (copy it to `nrtray.ini`) |
| `tools/` | harnesses: `nrlive` (a frame from a BMP), `nr_band` (host passes against `memcpy`), `gpu_bridge` (the six primitives over `libxmx`/`libd3dmx`), `geom_probe`, `overlay_sim`, `check.ps1`, and `env.bat` (the MSVC environment the build scripts share) |
| `port/` | how the graph was ported to C: plan, code map, composition notes, the two upstream patches it was built on |
| `patches/` | `0001-route-d-delta.patch` — everything this tree changes in the vendored upstream checkout (5 files, +438/−19 with line endings normalised) |

The numbered `(LOG n)` references in comments are entries in the author's development log, which is not published here. `port/` carries the port notes that are.

## Building

The hook is built against a checkout of the upstream project in `upstream/`
(the tree this was developed against was `andyvand/dlss-nr-on-vulkan` at
`bffeede`, Apache-2.0; `dlss-nr-on-intel` is the same project, further along —
expect to port the patch if you build against a newer commit):

```bat
rem once
git clone https://github.com/andyvand/dlss-nr-on-vulkan upstream
cd upstream && git checkout bffeede && git apply -p1 ../patches/0001-route-d-delta.patch && cd ..

rem build: MSVC 2022 x64 and the Vulkan SDK in VULKAN_SDK
cmake -S upstream -B build-vk -G "Visual Studio 18 2026" -A x64 ^
      -DNR_BUILD_D3D12=OFF -DNR_DLSSNR_D3D12=OFF
cmake --build build-vk --config Release --target dlssnr xmx -- /m
hook\build_hook.bat
tools\build_nrlive.bat
tools\check.ps1
```

The build scripts locate the MSVC toolchain themselves (`tools\env.bat`: `VCVARS64` if it is set, else vswhere), and the link step needs `VULKAN_SDK`. The gate takes the weights from `NR_WEIGHTS`, so nothing here hard-codes a path from the machine it was written on.

Weights are not distributed here. `NR_WEIGHTS` (network A) and
`NR_WEIGHTS_SMALL` (network B) take the safetensors you extracted from your own
`nvngx_dlssnr.dll`; see the upstream project for how that extraction works. The
safetensors this tree was developed against were extracted with MLX-DLSS's
`mlxdlss-weights` (see `NOTICE`). `tools\check.ps1` reads `NR_WEIGHTS` from the environment for the same reason.

## Licence and attribution

This subtree extends an Apache-2.0 project; it is distributed under the same
licence, and the repository root carries that project's `LICENSE` and `NOTICE`.
See `NOTICE` here for what was changed and by whom. Model weights and NVIDIA
binaries are not part of this tree and are not redistributed.

The reference-model harnesses (`tools/nr_oracle.py`, `tools/parity.py`,
`port/dump_ref.py`) call into MLX-DLSS (Apache-2.0), which is not vendored here;
`NOTICE` records the commit used and exactly what was taken from it.
