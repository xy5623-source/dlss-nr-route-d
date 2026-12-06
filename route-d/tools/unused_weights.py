"""Which logical tensors does the C library never name?

A per-model constant the loader ignores is silently replaced by whatever the host passes:
blend_scale was one (HT 0.73974609375, SMALL 0.76708984375), and nothing in the frame tests
could see it. This diffs the weights' tensor-name suffixes against the literals in
nr_frame.c, so the next such miss shows up in a second.

    python tools/unused_weights.py [HT.safetensors SMALL.safetensors ...]
"""
import json
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, "upstream", "src", "ref", "nr_frame.c")
DEFAULT_WEIGHTS = [
    os.path.join(os.path.expanduser("~"), "dlssnr-logical.safetensors"),
    os.path.join(ROOT, "small", "small-logical.safetensors"),
]


def names_in_source(path):
    source = open(path, encoding="utf-8", errors="replace").read()
    literals = set(re.findall(r"block\d+\.layer\d+\.[A-Za-z0-9_]+", source))
    formatted = set(re.findall(r"block%d\.layer\d+\.[A-Za-z0-9_]+", source))
    normalized = set(re.sub(r"block\d+", "block", name) for name in literals)
    normalized |= set(re.sub(r"block%d", "block", name) for name in formatted)
    return normalized


def tensor_names(path):
    with open(path, "rb") as f:
        header_length = struct.unpack("<Q", f.read(8))[0]
        header = json.loads(f.read(header_length))
    return [name for name in header if name != "__metadata__"]


def main(argv):
    referenced = names_in_source(SOURCE)
    paths = argv[1:] or [p for p in DEFAULT_WEIGHTS if os.path.exists(p)]
    if not paths:
        print("no weights found; pass one or more .safetensors paths")
        return 2
    for path in paths:
        names = tensor_names(path)
        normalized = set(re.sub(r"block\d+", "block", name) for name in names)
        missing = sorted(normalized - referenced)
        print("%s: %d tensors, %d distinct suffixes, %d never named by nr_frame.c"
              % (os.path.basename(path), len(names), len(normalized), len(missing)))
        for suffix in missing:
            examples = [name for name in names
                        if re.sub(r"block\d+", "block", name) == suffix][:2]
            print("    %-38s e.g. %s" % (suffix, ", ".join(examples)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
