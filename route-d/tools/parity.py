#!/usr/bin/env python3
"""Parity harness: run the same image through the C frame library and the
PyTorch reference, and report the PSNR between them.

    python tools/parity.py --image small/test720.png \
        --weights work/mlxw/dlssnr-logical.safetensors \
        --model ht --tol 45

The C side reads a BMP, so the image is converted first. The PyTorch side is
MLX-DLSS's CLI (python -m mlxdlss.cli run), which needs PYTHONPATH pointing at
its package directory.
"""
import argparse
import json
import os
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image


def field_alignment(extent):
    """nr_frame.field_alignment: the graph's own reductions for one side."""
    reductions, size = 0, extent
    for level in range(6):
        half = ((size + 1) // 2 + 3) // 4 * 4
        reductions += 1 if half < size else 0
        reductions += 1 if (level == 0 and half % 8 != 0) else 0
        size = half
    return 1 << reductions


def network_extent(height, width, minimum=320):
    """nr_frame.network_geometry, transcribed: the vendor's field for an output extent."""
    floor = 320 if minimum <= 0 else max(minimum, 128)
    aw, ah = field_alignment(width), field_alignment(height)
    fw = (width + aw - 1) // aw * aw
    fh = (height + ah - 1) // ah * ah
    fw, fh = max(fw, floor), max(fh, floor)
    if fw % (4 * aw) == 0 and fh % (4 * ah) == 0:
        fw += aw
    return (fh + 63) // 64 * 64, (fw + 63) // 64 * 64


def run_python_at_c_field(args, p_out):
    """The Python reference on the C library's field: features, network, composition, write."""
    sys.path.insert(0, os.path.abspath(args.mlxdlss))
    from mlxdlss.features import NetworkGeometry, make_features
    from mlxdlss.pipeline import NeuralRenderingPipeline, PreparedFrame

    image = np.asarray(Image.open(args.image).convert("RGB")).astype(np.float32) / 255.0
    height, width = image.shape[:2]
    nh, nw = network_extent(height, width)
    geometry = NetworkGeometry(width, height, nw, nh)
    pipeline = NeuralRenderingPipeline.from_safetensors(args.weights, device="cpu", precision="reference")
    controls = pipeline._controls("standard", None, None, None)
    features = make_features(image, frame_index=0, geometry=geometry, **controls)
    prepared = PreparedFrame(image, image, features, geometry, None, 0.0)
    if args.oracle == "c":
        from nr_oracle import c_rules_head
        head = c_rules_head(pipeline, features)
    else:
        head = pipeline.run_features(features)
    result = pipeline.finish(prepared, head, detail_strength=1.0, colour_strength=1.0,
                             detail_radius=4.0, intensity=1.0)
    Image.fromarray(np.clip(result.image * 255.0 + 0.5, 0, 255).astype(np.uint8)).save(p_out)
    return 0


def load_rgb(path):
    return np.asarray(Image.open(path).convert("RGB")).astype(np.float32)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", required=True)
    ap.add_argument("--weights", required=True)
    ap.add_argument("--model", default="ht", choices=("ht", "small"))
    ap.add_argument("--ctool", default=os.path.join("tools", "nrdump.exe"))
    ap.add_argument("--pytorch-python", default=sys.executable)
    ap.add_argument("--mlxdlss", default="mlx-dlss/python")
    ap.add_argument("--tol", type=float, default=0.0,
                    help="minimum PSNR in dB; 0 = compare against the recorded baseline")
    ap.add_argument("--oracle", default="mlx", choices=("mlx", "c"),
                    help="'c' runs the Python side with the C library's skip rule (tools/nr_oracle.py): "
                         "the comparison then measures the implementation, not the one rule the two "
                         "designs differ on by intent")
    ap.add_argument("--field", default="vendor", choices=("vendor", "c"),
                    help="'c' runs the Python reference at the C library's field "
                         "(nr_frame.network_geometry: 1280x720 -> 1344x768), which is the "
                         "only field the two can be compared on: the vendor pads a field "
                         "that would pool to a bottleneck with no padding token")
    ap.add_argument("--update-baseline", action="store_true")
    ap.add_argument("--keep", action="store_true")
    args = ap.parse_args()

    # A project-local scratch dir: the system TEMP on this machine is redirected to a
    # drive the C tool cannot always create files on.
    work = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tmp-parity")
    os.makedirs(work, exist_ok=True)
    bmp = os.path.join(work, "in.bmp")
    c_out = os.path.join(work, "c.bmp")
    p_out = os.path.join(work, "py.png")

    # a kept run leaves these behind, and the PyTorch CLI refuses to overwrite its output
    for p in (bmp, c_out, p_out):
        try:
            os.remove(p)
        except OSError:
            pass
    Image.open(args.image).convert("RGB").save(bmp, format="BMP")

    if args.field == "c":
        if run_python_at_c_field(args, p_out):
            return 2
    else:
        env = dict(os.environ)
        env["PYTHONPATH"] = os.path.abspath(args.mlxdlss)
        cmd = [args.pytorch_python, "-m", "mlxdlss.cli", "run",
               "--weights", os.path.abspath(args.weights),
               "--input", os.path.abspath(args.image),
               "--output", p_out, "--device", "cpu", "--precision", "reference",
               "--profile", "standard", "--intensity", "1",
               "--detail-strength", "1", "--colour-strength", "1",
               "--processing-scale", "1.0", "--noise-frame-index", "0"]
        r = subprocess.run(cmd, env=env, capture_output=True, text=True)
        if r.returncode != 0:
            print("pytorch side failed:\n" + (r.stderr or r.stdout)[-2000:])
            return 2

    r = subprocess.run([os.path.abspath(args.ctool), os.path.abspath(args.weights),
                        bmp, c_out], capture_output=True, text=True, cwd=work)
    if r.returncode != 0:
        print("C side failed:\n" + (r.stdout or "")[-2000:] + (r.stderr or "")[-2000:])
        return 2

    a = load_rgb(p_out)
    b = load_rgb(c_out)
    if a.shape != b.shape:
        print("shape mismatch: pytorch %s vs C %s" % (a.shape, b.shape))
        return 2
    d = a - b
    mse = float((d * d).mean())
    psnr = float("inf") if mse == 0 else 20.0 * np.log10(255.0 / (mse ** 0.5))
    print("model=%s size=%dx%d mean_abs=%.3f max=%.0f psnr=%.2f dB" %
          (args.model, a.shape[1], a.shape[0], np.abs(d).mean(), np.abs(d).max(), psnr))
    key = "%s-%dx%d%s%s" % (args.model, a.shape[1], a.shape[0],
                            "" if args.field == "vendor" else "-c",
                            "" if args.oracle == "mlx" else "-o")
    bpath = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tmp-parity", "baseline.json")
    baseline = {}
    if os.path.exists(bpath):
        try:
            baseline = json.load(open(bpath))
        except Exception:
            baseline = {}
    ok = True
    if args.update_baseline:
        baseline[key] = round(psnr, 2)
        json.dump(baseline, open(bpath, "w"), indent=1)
        print("baseline[%s] = %.2f dB" % (key, psnr))
    elif args.tol > 0:
        ok = psnr >= args.tol
        print("PASS" if ok else "FAIL (need >= %.1f dB)" % args.tol)
    elif key in baseline:
        ref = float(baseline[key])
        ok = psnr >= ref - 1.0
        print("baseline %.2f dB, now %.2f dB -> %s" %
              (ref, psnr, "PASS" if ok else "FAIL (dropped > 1 dB)"))
    else:
        print("no baseline recorded for %s (run with --update-baseline)" % key)
    if not args.keep:
        for p in (bmp, c_out, p_out):
            try:
                os.remove(p)
            except OSError:
                pass
        try:
            os.rmdir(work)
        except OSError:
            pass
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
