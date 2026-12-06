"""The reference model with the C library's connection rule: the level's skip is the
transition block's published output, where MLX-DLSS merges the block before it.

This is the oracle the C graph should be measured against: block for block the two
implementations agree to rounding, and this is the one connection where the C follows the
vendor capture instead of MLX-DLSS. `parity.py --oracle c` runs the Python side through it.

Attribution: the network and the forward this wraps are MLX-DLSS,
https://github.com/iamwavecut/MLX-DLSS (Apache License 2.0, Copyright 2026 MLX-DLSS
contributors), used at 7870371e8bf6c03967213f1a5d40db6c5a3bee38. This file is only the
wrapper that substitutes the C graph's skip rule. MLX-DLSS is not vendored here (see
.gitignore), so clone it beside the tree and point --mlxdlss at it to run this.
"""
import numpy as np
import torch

from mlxdlss import model as M
from mlxdlss import topology as T


@torch.no_grad()
def c_rules_head(pipeline, features):
    """(height, width, 16) features -> (height, width, 4) head, the C library's skip rule."""
    model = pipeline.model
    topology = model.topology
    input_value = torch.from_numpy(np.ascontiguousarray(features[None])).to(torch.float32)
    adapter = model.weight("block0.layer0.input_adapter_weight")
    value = M._per_token(lambda tokens: tokens @ adapter, input_value)
    block0_output = model._window(value, 0, head_count=1)
    full_resolution_skip = M.e4m3_round_trip(block0_output)
    value = M.e4m3_round_trip(M.average_pool2(block0_output))
    skips = [None] * 5
    for stage, channels in enumerate(T.ENCODER_CHANNELS):
        head_count = T.HEADS[channels]
        blocks = list(topology.encoder_stage(stage))
        for index in blocks[:-1]:
            value = model._window(value, index, head_count=head_count)
        transition = blocks[-1]
        transformed = model._window(value, transition, head_count=head_count, publish=False)
        if transition == topology.last_encoder_downsample:
            transformed = M.pad_spatial_end(transformed, 8)
        skips[stage + 1] = M.e4m3_round_trip(transformed)
        value = M.e4m3_round_trip(
            M.e4m3_round_trip(M.average_pool2(transformed))
            @ model.weight(f"block{transition}.layer0.weight0"))
    for index in topology.split_encoder:
        value = model._split_window(value, index)
    split_skip = value
    value = M.pad_spatial_end(value, 8)
    value = M.downsample(value, weight=model.weight(f"block{topology.split_encoder[-1]}.layer4.weight"))
    value = M.e4m3_round_trip(value)
    for index in topology.global_stage:
        value = model._global(value, index)
    bridge = f"block{topology.bridge}.layer0"
    value = M.decoder_input_merge(value @ model.weight(f"{bridge}.conv_weight"),
                                  skip=split_skip,
                                  skip_sine=model.weight(f"{bridge}.inp_upsample_sin"))
    value = M.e4m3_round_trip(value)
    for index in topology.split_decoder:
        value = model._split_window(value, index)
    for stage in reversed(range(len(T.ENCODER_CHANNELS))):
        head_count = T.HEADS[T.ENCODER_CHANNELS[stage]]
        blocks = list(topology.decoder_stage(stage))
        value = model._upsample_window(value, skips[stage + 1], blocks[0], head_count=head_count)
        for index in blocks[1:]:
            value = model._window(value, index, head_count=head_count)
    value = M.nearest_upsample2_crop(value, height=full_resolution_skip.shape[1],
                                     width=full_resolution_skip.shape[2])
    post = f"block{topology.post}.layer0"
    value = M._rows(lambda up, skip: up * model.weight(f"{post}.inp_merge_sin")
                    + skip * model.weight(f"{post}.inp_merge_cos"), value, full_resolution_skip)
    value = model._window(value, topology.post, head_count=1)
    out_gain = model.weight(f"{post}.out_gain")
    out_conv = model.weight(f"{post}.out_conv_weight")
    head = M._per_token(
        lambda tokens: tokens[..., :16] @ out_gain + tokens[..., 16:] @ out_conv, value)
    return head[0].to(torch.float32).numpy()
