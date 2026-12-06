
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.environ.get("MLXDLSS_PY", os.path.join(HERE, "..", "mlx-dlss", "python")))
from mlxdlss.topology import HT, SMALL
out = []
for name, t in (("ht", HT), ("small", SMALL)):
    out.append(f"{name} {t.block_count}")
    for b in t.blocks:
        ph = -1 if b.phase is None else b.phase
        out.append(f"{b.index},{b.family},{b.channels},{b.heads},{b.hidden},{ph}")
open(os.path.join(HERE, 'ref_py.txt'), 'w', newline='\n').write("\n".join(out)+"\n")
print("wrote", len(out), "lines")
