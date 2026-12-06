#!/usr/bin/env python3
"""Upstream's own checks, run against this tree: a second evidence surface.

They are not ours to maintain, but they are independent of our port:

  * `src/ref/test_topology.py` (tag v0.0.1.3) -- both presets' block layout, the window
    phases against the explicit table this project used before 2026-10-17, and the depths
    read back from a set of weight names. No weights, no device: a second opinion on
    `derive_structure()`.
  * `src/tools/unpack_preset.py --check` -- decodes preset A and B out of the 310.9.16 DLL
    with its own unpacker and asserts the result equals our logical files, tensor for
    tensor. That is the strongest statement available that our weights are the DLL's.

    python tools/upstream_checks.py                # topology only (fast)
    python tools/upstream_checks.py --weights      # and the two weight decodes (~1 min)

The tag tree comes from `tools/upstream_check.py`'s cache; run that first if it is
missing. The DLL is NVIDIA's, supplied by the owner: pass --dll to point elsewhere.
"""
import argparse
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TAG = os.path.join(ROOT, "tmp-upstream", "v0.0.1.3")
DLL = os.environ.get("NR_NVNGX_DLL", "")
WEIGHTS = {
    "A": os.environ.get("NR_WEIGHTS", ""),
    "B": os.environ.get("NR_WEIGHTS_SMALL", os.path.join(ROOT, "small", "small-logical.safetensors")),
}
if not DLL or not WEIGHTS["A"]:
    print("set NR_NVNGX_DLL (the nvngx_dlssnr.dll to decode) and NR_WEIGHTS (the HT safetensors) first")
    raise SystemExit(2)
MLX = os.path.join(ROOT, "mlx-dlss", "python")


def run(label, args, env=None):
    r = subprocess.run([sys.executable] + args, capture_output=True, text=True,
                       env=env, cwd=ROOT)
    tail = [line for line in (r.stdout or "").strip().splitlines() if line.strip()]
    print("[%s] %s" % ("ok  " if r.returncode == 0 else "FAIL", label))
    for line in tail[-3:]:
        print("       " + line)
    if r.returncode != 0:
        for line in (r.stderr or "").strip().splitlines()[-6:]:
            print("       ! " + line)
    return r.returncode == 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tag", default=TAG, help="the cached tag tree to run from")
    ap.add_argument("--dll", default=DLL)
    ap.add_argument("--weights", action="store_true", help="also decode A and B again")
    args = ap.parse_args()
    if not os.path.isdir(args.tag):
        print("no tag tree at %s -- run tools/upstream_check.py first" % args.tag)
        return 2

    ok = True
    ok &= run("test_topology (both presets)", [os.path.join(args.tag, "src", "ref", "test_topology.py")])

    if args.weights:
        if not os.path.exists(args.dll):
            print("[skip] the DLL is not at %s (pass --dll)" % args.dll)
        else:
            env = dict(os.environ)
            env["PYTHONPATH"] = MLX + os.pathsep + env.get("PYTHONPATH", "")
            tool = os.path.join(args.tag, "src", "tools", "unpack_preset.py")
            for preset, logical in WEIGHTS.items():
                if not os.path.exists(logical):
                    print("[skip] preset %s: no %s" % (preset, logical))
                    continue
                out = os.path.join(ROOT, "tmp-upstream", "check-%s.safetensors" % preset)
                if os.path.exists(out):
                    os.remove(out)
                ok &= run("unpack_preset --preset %s --check" % preset,
                          [tool, args.dll, out, "--preset", preset,
                           "--mlx-dlss", os.path.join(ROOT, "mlx-dlss"),
                           "--check", logical], env=env)
                if os.path.exists(out):
                    os.remove(out)
    print()
    print("VERDICT: " + ("both surfaces agree" if ok else "a check FAILED, see above"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
