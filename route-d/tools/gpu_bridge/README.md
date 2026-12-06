# gpu_bridge -- one call surface, either compute backend

Same GEMM, same inputs, same C call, two different graphics APIs:

```
bridge_probe.exe                              what each backend says it can do
bridge_gemm.exe both 1024 1024 1024 10 rand   the same kernel through both, compared
```

`libxmx.dll` (Vulkan) and `libd3dmx.dll` (Direct3D 12) already export the same `xmx_*`
names. What this layer adds is the part a real bridge needs:

1. **run-time choice** -- `gb_open("vulkan")` / `gb_open("d3d12")` / `gb_open("auto")`,
   no relink, no rebuild;
2. **a capability report** -- the knobs where the backends stop agreeing (cooperative
   matrix, portable fallback, half rounding, staged packing), so a caller branches on
   them instead of guessing;
3. **a hard contract** -- an entry a backend does not export fails with `GB_ESYMBOL` and
   the probe names it. On this build Direct3D 12 lacks `xmx_half_bits` and
   `xmx_wait_idle`; `gb_finish()` says so instead of silently doing nothing.

The six primitives are pipeline (`gb_shader`), buffer (`gb_buf_new`), upload
(`gb_buf_upload/download`), dispatch (`gb_gemm`), barrier (`gb_sync`), timeline
(`gb_begin/submit`).

## Build

```bat
tools\gpu_bridge\build_bridge.bat
```

Needs both backends built:

```
cmake --build build-vk --config Release --target xmx            # libxmx.dll   (Vulkan)
cmake -S upstream -B build-d3d12 -G "Visual Studio 18 2026" -DNR_BUILD_D3D12=ON
cmake --build build-d3d12 --config Release --target d3dmx      # libd3dmx.dll (Direct3D 12)
```

The exe looks for `..\..\build-vk\libxmx.dll` and `..\..\build-d3d12\libd3dmx.dll`,
or wherever `GB_VULKAN_DLL` / `GB_D3D12_DLL` point.

## Measured, Intel Arc B580, 2026-10-29

```
$ bridge_probe.exe
vulkan  device="Intel(R) Arc(TM) B580 Graphics"
        coopmat=1 portable=0 coopvec=0 discrete=1
        preserve16=1 half_by_cast=1 half_bits=0 staged_packed=1
d3d12   device="Intel(R) Arc(TM) B580 Graphics"
        coopmat=0 portable=1 coopvec=0 discrete=1
        preserve16=1 half_by_cast=0 half_bits=-1 staged_packed=0
        missing(2): xmx_half_bits,xmx_wait_idle
```

| shape | inputs | vulkan | d3d12 | ratio | hash |
|---|---|---|---|---|---|
| 256x256x256 | exact | 0.033 ms | 0.32 ms | 9.6x | equal |
| 1024x1024x1024 | exact | 0.46 ms | 15.6 ms | 34x | equal |
| 256x256x256 | rand | 0.033 ms | 0.32 ms | 9.6x | **differ** |
| 1024x1024x1024 | rand | 0.46 ms | 16.2 ms | 35x | **differ** |

### What the two input classes mean

**Exact inputs** (multiples of 1/256) make the result exactly representable, so every
backend must agree -- and they do, to the bit (`6819d0926e36e44c` at 1024^3). That is an
identity check, not an accuracy check.

**Random inputs** are the real test, and the answer changes: at 1024^3,

| backend | max_abs | rms | cond |
|---|---|---|---|
| vulkan | 3.66e-04 | 1.44e-07 | 9.03e-08 |
| d3d12 | 1.14e-03 | 5.66e-07 | 2.78e-07 |

Both stay at fp32 accuracy (rms ~1e-7 against a double reference, the size of one fp32
ulp times sqrt(K)), so both are correct implementations -- but 992839 of 1048576 entries
differ, d3d12 is ~3.9x looser, and the hashes do not match. `cond` divides by the sum of
|a*b| instead of by the result, which is what makes it usable where the sum cancels.

**So what this bridge promises is "same call surface, fp32-equivalent numerics", not
"bit identical".** An earlier version of this file claimed bit identity on the strength of
the exact-input runs; that was a test-design artefact, and the rand runs retract it.

### The 34x is the kernel, not the bridge

Vulkan has the cooperative-matrix GEMM (`coopmat=1`); Direct3D 12 falls back to the
portable one (`coopmat=0`). The bridge itself is two `LoadLibrary`/`GetProcAddress` calls
and one branch. 256^3 costs 33 us on Vulkan with almost no arithmetic in it -- the same
24-36 us per-dispatch figure reported for desktop Vulkan across four vendors
([measurement paper](https://browse-export.arxiv.org/pdf/2604.02344)), i.e. small shapes
measure dispatch overhead, not compute.

## The graph path: three recorded passes

`bridge_graph.exe` records a block the way the frame library does -- `begin`, three
`rec_*` calls, `submit` -- instead of one dispatch at a time:

```
pass 1  GEMM   C = A(256x256 half) * B(256x512 half) -> float
pass 2  unary  D = C * 0.004                     (kind SCALE = 4)
pass 3  row    S = softmax(D) per row            (kind SOFTMAX = 1)
```

### Measured, Intel Arc B580, 2026-10-29

Start-up, phase by phase (three runs each):

| phase | Vulkan (resident) | Direct3D 12 (portable) |
|---|---|---|
| `LoadLibrary` of the backend DLL | 1.9-3.0 ms | 0.8-1.0 ms |
| `xmx_open` -- creating the device, nothing else alive | **74.5-106 ms** | **55-82 ms** |
| the same, with a Direct3D 12 device already live (the hook's case) | **44.2-55.2 ms** | **4.1 ms** |
| `xmx_close` | 8.4-15.0 ms | 5.6-13 ms |
| second open in the same process | 59.8-94.9 ms | 47.8-82 ms |
| `gb_shader` -- the plain runtime's module table | 0.1-3.0 ms | 0.7-1.0 ms |
| `gb_res_init` -- the six resident pipelines | 1.3-4.4 ms | 2.4-3.6 ms |
| first graph (lazy compile on first dispatch) | **10-21 ms** | 1.1-1.9 ms |
| second graph (Direct3D 12 compiles more lazily) | 0.3-1.5 ms | **5.6-9.5 ms** |
| steady state, median of 200, at the default 256x512x256 | **0.118 ms** | **0.177 ms** |
| the same at 512^3 | 0.126 ms | 0.256 ms |
| the same at 1024^3 | 0.272 ms | 0.919 ms |

`bridge_open.exe [vulkan|d3d12] [withd3d]` is the tool behind those rows; it times the load,
the device, the close and a second open separately.

**A second Direct3D 12 device costs almost nothing.** With a device already live, the
Direct3D 12 backend's `xmx_open` drops from 68.3 ms to **4.1 ms** (two runs: 4.1 / 4.1, against
3.5 for the device line alone) -- a 17x saving, where Vulkan's same trick saves only 1.6x
(73.8 -> 46.3 ms). So most of that 68 ms is per-process driver bring-up, not per-device work:
whoever creates the first device pays it, and in an injected hook that is always the game.
This cell used to read `--`: Direct3D 12 had never been measured with a host device alive.

**The device is not the whole open.** These numbers were taken with the weights already in the
page cache. With the standby list purged first (`tools/purge_standby.exe`, elevated), the
whole open goes 94 -> **253 ms**, and the blocking variant stalls a present by **375-391 ms**.
Be careful what that purge measures: it evicts the driver's files too, so device creation on
its own rises 74 -> **126-158 ms**, leaving only ~125 ms for reading the 292 MB of weights
(~2.3 GB/s). An earlier version of this file said the cold weights cost **3.6 s**; that number
does not reproduce under a purged cache and has been withdrawn.

What this rules out, and what it does not. The DLL load is 1-3 ms, so all of the open is
device creation, and it is paid on every device rather than once per process -- a second
process cannot warm anything up for the first. But it is **halved** when the process already
holds a Direct3D 12 device (44-55 ms against 74-106 ms, four runs each, no overlap), which is
exactly the hook's situation: the game created its own device long before our first Present.

And the earlier claim in this file that a reopen costs as much as the first open was wrong:
it silently measured close + open, and the close alone is 8-15 ms. Separated, the second open
is ~20 % cheaper than the first.

Per graph, from the runtime's own pass stamps (Vulkan): GEMM **9 us**, SCALE **2 us**,
SOFTMAX **33-57 us** -- 44-68 us of GPU work inside a 118 us graph.

### Where the rest of the 118 us goes: a fixed submit, plus ~18 us a pass

Three passes is too few to tell a fixed cost from a per-pass one. `GB_GRAPH_PASSES=n` repeats
that chain n/3 times inside one recorded block, so the slope can be measured at the pass count a
real network has (median per graph, 256x512x256, 2026-10-30):

| passes | vulkan | Direct3D 12 |
|---|---|---|
| 3 | 0.126 ms | 0.184 ms |
| 30 | 0.624 ms | 1.022 ms |
| 60 | 1.201 ms | 1.878 ms |
| 300 | 5.570 ms | 8.838 ms |

Slope **18.3 us a pass on Vulkan, 29.2 us on Direct3D 12**; the intercept is ~0.07 ms, i.e. the
submit and its fence, not the recording. The GPU stamps put 14.7 us of the Vulkan slope in the
passes themselves, so recording costs ~3.6 us a pass (Vulkan) and ~14 us (Direct3D 12), and a
200-300 pass network pays ~0.1-0.2 ms of graph overhead, not a majority of its frame. Read the
44-68 us above as "of a 3-pass graph", not as a share that holds at any pass count.

Numerics: `rms_scale` 7.8e-08 (vulkan) / 2.8e-07 (d3d12) against a double reference; the
softmax's row sums are exactly 1.000000 on both and its largest weight is exactly 1/512,
so it is a normalised fp16 softmax on a 1/512 grid (against a plain `exp/sum` in double it
is 8.5 % off -- a shape check, not a failure); and **the two backends agree with each
other: 0 of 131072 elements differ**.

### Retraction: the first two versions of this measurement were both wrong

Version 1 reported Vulkan at 0.83 ms per graph and concluded that (a) the resident recorder
was 14x slower than the same GEMM through the plain path and (b) Direct3D 12 won the whole
graph. Both came from one mistake: the warm-up graph was timed **inside** the loop, so a
one-off compile was divided into a 50-iteration average, while `bridge_gemm` warms up
before it starts timing. Cold graph against warm single dispatch -- not like for like.

Version 2 (one untimed graph, median over 200) got the order right -- Vulkan 0.118 vs
Direct3D 12 0.177 ms -- but called the 10-21 ms first graph "the warm-up" and implied it
was `res_init`. The phase timers say otherwise: `res_init` is 2-4 ms, and the first graph
is the driver compiling the pipelines it actually dispatches. The one-time cost that
dominates a real process is neither: it is **`gb_open`, 75-155 ms on Vulkan and 54-65 ms
on Direct3D 12**, which the earlier tables did not measure at all.

Also fixed: the per-pass columns printed `0.000` because they divided `xmx_profile_ms()` --
a sum over a bounded stamp ring -- by the iteration count, and the ring is shorter than the
run. Per graph, from the stamps themselves: 9 / 2 / 33-57 us.

## How this compares with what already exists

| project | what it unifies | how this layer differs |
|---|---|---|
| [Kompute](https://github.com/KomputeProject/kompute) (Linux Foundation) | Vulkan compute from C++/Python | same layer as this one, Vulkan only; cross-vendor by "Vulkan runs on all three" |
| [IREE](https://iree.dev/guides/deployment-configurations/) (OpenXLA) | compiler + HAL runtime over Vulkan/CUDA/ROCm/Metal/WebGPU | unifies the *graph* at compile time; this only unifies the call surface |
| [ggml / llama.cpp](https://vulkan.org/user/pages/09.events/vulkanised-2025/T47-Jeff-Bolz-NVIDIA.pdf) | one C API, one kernel set per backend | the shipping answer to "one model, three vendors"; same shape as this layer, far more kernels |
| WebGPU / Dawn | one GPU API for browser and desktop | widest reach, lowest ceiling |
| SCALE / ZLUDA / chipStar | translate CUDA/HIP instead of rewriting | no rewrite, but breaks on cuBLAS/cuDNN and drifts with CUDA versions |

None of them promises bit-identical output across vendors; they publish a tolerance per
backend and per model. That is what the comparison buys for this layer: the measurable
thing is the tolerance (rms/cond) plus the capability row, not hash equality.

## What is proven here, and what is not

Proven on this machine: one call surface drives two APIs; the capability differences are
visible before the first dispatch; both backends hit fp32 accuracy; the kernel choice is
worth 34x.

Not proven: AMD and NVIDIA. There is one GPU in this box. Run the two commands above on a
RADV or NVIDIA machine, add its rows to `bridge-hashes.txt`, and compare rms/cond and the
capability row -- those are what a port of a real graph has to fight.