# nr_frame.c 代码地图（为 31 块移植准备）

生成时间：2026-10-24。目标：把"没读过的 3810 行"变成"知道 HT 假设藏在哪几处"。

## 规模与分区

| 区段 | 行范围（约） | 内容 |
|---|---|---|
| 工具/加载 | 138–1100 | 文件映射、safetensors JSON 解析、张量、权重结构 |
| 权重派生 | 1053–1280 | `--prepare`：fused expansion、bias unswizzle |
| 帧结构体 | 1285–1300 | `struct nr_frame`：`edges[71]`、`blocks[71]`、`levels[7][3]` |
| 设备缓冲/scratch | 1300–2500 | 角色分配、arena、scratch、GEMM/attention 封装 |
| 阶段表 | 2517–2520 | `ENCODER[4]`、`DECODER[4]`（first/last/transition/heads） |
| 图录制 | 2520–2820 | 编码器 → split → 8×global → 解码器 |
| live/公共 API | 2820–3810 | `nr_frame_open/update/live_run`、feature/head 合成 |

## 关键函数索引

| 函数 | 行 | 作用 |
|---|---:|---|
| `window_origin` | 817 | **HT 相位表（硬编码）** |
| `load_window_block` | 890 | 窗块权重（bias/scale/expand） |
| `load_split_block` | 958 | split 块 |
| `load_global_block` | 990 | 1024 通道全局块 |
| `load_edge` | 1017 | 上下采样边 |
| `record_block` | ~2460 | 单块录制（attention+FFN） |
| `record_downsample` / `record_upsample_merge` | — | 分辨率切换 |
| `record_global_block` | — | 全局块（可 chain 融合） |
| `nr_frame_update` / `nr_frame_live_run` | 2820+ | 对外 API |

## HT 假设清单（移植要动的全部位置）

| 位置 | 行 | 现状 | 改成 |
|---|---:|---|---|
| `blocks[71]` / `edges[71]` | 1290–1291 | ✅ 容量 `NR_MAX_BLOCKS`，长度 `f->count` | 阶段 2 换表时按 count 建表 |
| prepare 循环 | 1116 | ✅ `index < blocks`（文件声明） | — |
| close 循环 | 3518 | ✅ `i < f->count` | — |
| `window_origin` | 817–829 | ✅ 已删，改 `window_phase_origin()` + `f->phase[]` | — |
| `ENCODER[4]` | 2517 | ✅ 已删，改 `derive_structure()` 填 `f->enc[4]` | — |
| `DECODER[4]` | 2519 | ✅ 已删，改 `f->dec[4]` | — |
| split 段循环 | 2621 | ✅ `split_enc_first..split_trans` | — |
| global 段循环 | 2652 | ✅ `global_first..global_last` | — |
| 解码 split 循环 | 2672 | ✅ `split_dec_first..split_dec_last` | — |
| `ENCODER[e].transition == 22` | 2611 | ✅ `e == 3`（最后一个编码器 transition 接 split） | — |
| prepare 的 head/merge 派生 | 1162–1191 | ✅ `blocks-1` 拼名 | — |
| open 的权重取出 | 3442–3449, 3465, 3489 | ✅ post 四项按 `count-1`；**bottleneck `block30.layer4` 与 decoder `block39.*` 仍是 HT 块号**（SMALL 是 10 / 19） | 阶段 2 用 `topo` 的图结构块号 |
| build 的 post 块录制 | 2707–2735 | `BLOCK(block70, 70, 1, WINDOW)`、`scratch70`、fused head / merge | post 块号取自 `topo` |

> 2026-10-24 漂移检查实测：`nrprepare.exe` 读 `small-logical.safetensors` 的第一处失败就是
> 1162–1165 的 `block70`（SMALL 的 post 块是 `block30`，张量名一致，13 对 13）。所以阶段 1 从这三处开始。
>
> **阶段 1–2 已完成**（阶段 1–2，见 `PORT-PLAN.md`）：上表所有"改成"列现在都由 `derive_structure()`
> 从权重块名推出（下采样/上采样边、split transition、bridge、post），HT 与 SMALL 走同一套代码。
> `ENCODER[4]`/`DECODER[4]` 与 `window_origin` 已删除。

**改动面估算：约 10 处、200–400 行**（不是重写 3810 行）。

## 仍未读/待确认

1. `record_block` 内部对 `branched`（1-head vs 4-head 分支）的处理是否依赖 HT 块号——需读 ~2400–2520。
2. split 块在 SMALL 里层数 4–5 的差异，加载器 `load_split_block` 是否按层数遍历——需读 958–1017。
3. `levels[7][3]` 的层级数（7 层）是否与 SMALL 相同（depths 变浅，层数不变，应为 7）。
4. 权重名里的 `layer0..layer4` 在 SMALL split 块里的语义（用 MLX-DLSS `model.py` 逐层对照）。

## 用法

阶段 2 开工前：先按本表把 10 处改动逐一替换，每改一处跑一次 `make test`（HT 570 项），
保持 HT 全绿；HT 绿了再接 SMALL。
