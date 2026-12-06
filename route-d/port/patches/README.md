# port/patches —— 移植的两个补丁（相对上游基线 a0bc79a）

分支 port/small-graph（在 upstream/ 里）：

| 补丁 | 内容 |
|---|---|
| 0001-nr_frame-the-graph-s-depth-and-shape-from-the-weight.patch | 阶段 1–2：weights_block_count() + derive_structure()，ENCODER[4]/DECODER[4]、split/global 区间、window_origin 块号表全部删除；NR_TRACE_BLOCKS 与 NR_MLX_RULES 两个调试开关 |
| 0002-nr_frame-the-temporal-blend-cap-from-the-weights-not.patch | 复核第 3 项：nr_frame_blend_scale()，每个网络自己的时序 blend cap（HT 0.73974609375 / SMALL 0.76708984375） |

应用（基线之上按序）：

    git clone https://github.com/andyvand/dlss-nr-on-vulkan upstream
    cd upstream && git checkout a0bc79a
    git am ../port/patches/00*.patch

upstream/ 里保留的是同一串提交（分支 port/small-graph），补丁只是给"不想带整个 clone"的场景。
两个补丁都验证过：在 a0bc79a 上 git apply --check 逐个通过（先 0001 再 0002）。
