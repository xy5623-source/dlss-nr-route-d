# 把“合成/上传”挪到 GPU：评估（2026-10-24）

问题：钩子每帧还剩约 1.5–2.5 ms 的 CPU 工作（合成/编码/拷贝）。挪到 GPU 值不值？

## 先把它拆开（1280×720，d3dtest，每帧都跑，SMALL）

| scale | 帧时间 | NR | 读回 | 合成+拷贝 | 编码+入队 |
|---|---:|---:|---:|---:|---:|
| 0.6 | 23.1 ms | 19.7 | 0.68 | 0.37 → **0.00** | 0.08 |
| 0.4 | 15.7 ms | 13.2 | 0.68 | 0.38 → **0.00** | 0.08 |

（“合成+拷贝”是 `memcpy(g_pixels…)` + `memcpy(g_prev…)`；把编码直接读 `g_output`、`g_prev` 只在 UI 掩码开着时拷贝后，
两项都省掉了，实测 rest 21.56 → 21.12 ms（0.6）、15.02 → 14.76 ms（0.4），输出与改前**逐像素相同**。）

剩下的空隙（0.6 时约 1.4 ms）= `memcpy(g_output, g_input)`（0.35）+ 编码循环（BGRA 拷贝 / R10 打包，约 0.8）+ 入队/barrier（0.08）。

## 挪到 GPU 的账

- 我们的 NR 输出是**CPU 内存里的像素**（libxmx 的接口是 host 缓冲：`xmx_buf_upload/download`）。
  要“在 GPU 上合成/编码”，先得把这份 CPU 数据传上 GPU（3.7 MB），再做一次 compute 转换——
  **省不到 1 ms，还多一次传输和一个 PSO**。
- 真正有量级的做法是让 NR 的输入/输出**始终留在显存**（P2 零拷贝）。那时“合成/编码”才值得一并搬到 GPU；
  单独搬这一小步没有收益。

结论：**不搬**。已经做掉的 0.44 ms（去掉冗余拷贝）就是这个方向能拿的全部；再往后要动 P2 的边界。

## 相似项目怎么处理同一段

| 项目 | 边界在哪儿 | 合成在哪儿 | 对我们的启示 |
|---|---|---|---|
| [DLSS5-Feeder](https://github.com/jlrouzies-fr/DLSS5-Feeder) | 全程 D3D12（NGX 运行时是 D3D12） | **GPU**：共享资源 + fenced workset 池，`D3D12 evaluate via cross-API interop` | 它能全程 GPU，是因为运行时本身在 D3D12；我们没有这个条件 |
| [OptiScaler-DLSSNR](https://github.com/wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass) | DX12 + 原生 Vulkan 双后端 | GPU（各自后端内） | 支持 “peripheral spatial compression” 降低边缘 NR 工作量——这是比搬合成更值的算力优化方向 |
| [vkd3d-proton](https://github.com/HansKristian-Work/vkd3d-proton) | D3D12→Vulkan 翻译层 | GPU（翻译层内部） | 只有当整条管线都是翻译层管的时候，边界才在 GPU 侧 |

共同点：**运行时在哪儿，边界就在哪儿**。我们的运行时（libxmx）只在 host 缓冲上说话，所以 CPU 合成是必然结果；
要消除它就得上 P2（给 libxmx 加外部缓冲导入），而不是搬这一小段。

## 如果还想再快，按性价比排序

1. ~~编码循环 SIMD 化~~ **已完成并复核**（LOG 28）：`hook/encode.h` 的 SSE2 版本，编码 **2.4×**、解码 **1.7×**；
   真机 A/B 复现 **0.47 ms/帧**（rb 1.11→0.85、enc 0.57→0.36）。`tools/enc_test.exe` 覆盖 7 种情形
   （随机、n±1/n±3 的标量尾、未对齐缓冲、0/255 边界），pack/unpack 逐字节相同、往返精确。
2. **自适应降 scale**：0.6→0.4 直接省 6.5 ms（已由 `NR_ADAPT` 覆盖）。
3. **P2 零拷贝**：1.5–2 天，约 1 ms。
4. **合成搬 GPU**：不单独做（见上）。
