# 互操作复核：D3D12 呈现 ↔ Vulkan 计算（参考 DLSS5-Feeder / Tellusim Engine / malstraem / helix-toolkit / vkd3d-proton）

2026-10-24。目的：把钩子每帧的“读回 → CPU 特征 → Vulkan 计算 → 回写”这条路径，和我们能找到的
现成零拷贝/互操作实践逐条对照，判断还能省多少、该先做哪一步。

## 参考源（实际读到的内容）

| 参考 | 关键事实 |
|---|---|
| [DLSS5-Feeder](https://github.com/jlrouzies-fr/DLSS5-Feeder) | README：v4.7 起“fenced D3D12 workset pool”；“Both readbacks analyse an older, completed copy, so they do not introduce a per-frame GPU stall”；“motion vectors and depth are consumed zero-copy straight from the effect textures”；“the game imports them raw and answers on a shared D3D12 fence”；DOOM(2016) 走“D3D12 evaluate via cross-API interop”；GL↔D3D12 互操作 **0.13 ms/frame** |
| [Tellusim Engine 教程 13](https://docs.tellusim.com/core/tutorials/13_hello_interop/) | “Zero-copy resource interoperability … essential when specific algorithms or libraries must be used”。做法：在图形 API 上建纹理并加共享/外部标志，再在计算 API 侧包装成同 GPU 的句柄 + 显式同步；成本在平台/API 特定代码量 |
| [helix-toolkit `VulkanExternalMemoryImporter`](https://github.com/helix-toolkit/helix-toolkit-nex) | 可直接照抄的 Vulkan 侧步骤：`VkExternalMemoryImageCreateInfo`（handleTypes = D3D12_*）→ `VkImportMemoryWin32HandleInfoKHR` + dedicated alloc → `vkBindImageMemory` → image view |
| [malstraem/vulkan-interop-directx](https://github.com/malstraem/vulkan-interop-directx) | “How to render into DirectX context using Vulkan”：**Vulkan 渲染进 D3D 共享纹理**（`VK_KHR_external_memory_win32`）。步骤：① 从 DXGI/WPF 拿 backbuffer；② 建**共享模式**的 D3D11 render-target 纹理；③ Vulkan 侧建 image 并绑定这块共享内存，直接渲染；④ 交给 D3D11 的 swapchain 呈现 |
| vkd3d-proton | D3D12 的 D3D12_HEAP_FLAG_SHARED 资源映射到 VkImage/VkBuffer + fence→semaphore 的完整参考实现 |

本机驱动能力已实测：B580 的 Vulkan 驱动提供 `VK_KHR_external_memory_win32`、
`VK_KHR_external_semaphore_win32`、`VK_KHR_external_memory_capabilities`（`vulkaninfo`）。
malstraem 那条正好是**我们的反向**（Vulkan 写进 D3D 共享纹理），证明“共享纹理 + 外部内存绑定”在小工程里可复用。

## 我们现在的路径（hook/hook.c + upstream/src/ref/nr_frame.c）

每帧：
1. `CopyTextureRegion` backbuffer → readback（1280×720×4 = 3.7 MB），`wait_fence()`，`Map`；
2. CPU：重采样到网络分辨率，构造特征（`features_host`，(H,W,16) fp16 = 0.6 时 10.6 MB）；
3. `xmx_buf_upload` 特征 → 图；跑网络；`xmx_buf_download` head 输出；
4. CPU 合成/编码 → staging → `CopyTextureRegion` 回 backbuffer；`wait_fence()`（已前移到下一帧开头）。

实测（1280×720，SMALL）：

| scale | nr_ms |
|---|---:|
| 0.4 | 13.1 |
| 0.6 | 19.7 |
| 0.8 | 30 |
| 1.0 | 36 |

整条钩子开销 ≈ **3.8 ms**/帧（0.6：41 fps = 24.4 ms，其中网络 20.6）。

## 复核结论（修正我之前的估计）

**`NR_INPUT_FP16` 实验**（0.6、每帧都跑、同一台机器）：

| 设置 | 特征上行 | nr_ms 中位数 |
|---|---:|---:|
| `NR_INPUT_FP16=1`（默认） | 10.6 MB | **19.74** |
| `NR_INPUT_FP16=0` | 21.2 MB | **20.60** |

多 10.6 MB 只多 0.86 ms → 这条 PCIe 链路约 11 GB/s，**特征上传本身约 1 ms**。
据此：零拷贝能省的上限是 **1–2 ms**（特征上行 1 ms + backbuffer 读回/回写约 0.7 ms + 两次 fence），
不是我上一轮说的 3–5 ms。**算力（网络本身）才是主成本**，互操作优化最多拿回 5–8%。

## 差距表

| 参考实践 | 我们 | 差距 |
|---|---|---|
| 读回分析“上一帧已完成的拷贝”（feeder） | 每帧同步读回 + 立即使用 | 应改 2 帧流水：读 N 的结果时已呈现 N−1 |
| fenced workset pool（feeder） | 单套 staging + 全同步 | 可用 2–3 个 workset + D3D12 fence 轮转 |
| 共享纹理零拷贝（helix/tellusim/vkd3d-proton） | 未做；libxmx 只有 `xmx_buf_create/upload/download` | 需给 libxmx 加 `xmx_buf_import(handle)`；先做 30 分钟可行性探针 |
| 跨 API 评估（feeder 的 D3D12 evaluate） | 我们本来就是 Vulkan 计算 + D3D12 呈现 | 无需改动 |

## 建议（按性价比）

- **P0（已实现，`NR_ASYNC=1`，默认关）**：异步双缓冲读回。`run_nr` 现在把这一帧的 backbuffer 拷进
  两个 readback 中的一个（不等待），网络用**上一帧已完成**的那份；`wait_fence` 只在首帧/同步模式出现。
  **实测**（1280×720，d3dtest，每帧都跑）：读回阶段 0.69 → **0.24 ms**，fps 0.6 时 43.3 → 43.9、
  0.4 时 60.4 → 62.2（+1.4% / +3%）；静态帧下输出与同步模式**逐像素相同**（PSNR 99，identical）。
  结论：收益只有 ~0.45 ms，却要多一帧延迟，所以**默认关闭**，只在帧率吃紧时手动开。
- **P1（已完成）**：特征 fp16 默认开启，保留 `NR_INPUT_FP16` 作为对比开关；上行已是最省。
- **合成/上传搬 GPU：评估后不做**（`port/COMPOSE-EVAL.md`）：NR 输出在 CPU，
  搬上 GPU 先要传 3.7 MB，省不到 1 ms。已经拿掉的是冗余拷贝（0.44 ms）。
- **P2（1.5–2 天，收益 ~1 ms）**：共享 workset + `xmx_buf_import`。动手前先做 30 分钟探针：
  B580 上建 `D3D12_HEAP_FLAG_SHARED` 缓冲 + `CreateSharedHandle`，Vulkan 侧 `vkGetPhysicalDeviceImageFormatProperties2`
  查 `D3D12_RESOURCE_BIT` 是否被接受。
- **P3（不做）**：把整条渲染搬到 D3D12（vkd3d-proton 路线）。与“在 Intel 上跑 NVIDIA 的网络”这个目标无关。

## 一句话

参考项目证明“共享资源 + fence 池 + 上一帧读回”是成熟做法，但我们实测出来**上行只有 1 ms**，
所以先做 P0（半天、1–2 ms），零拷贝（P2）只在要把最后 5% 榨干时再做。
