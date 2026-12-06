
#!/usr/bin/env python3
"""Summarise a hook log: what network ran, how often it actually ran, and what it cost.

    python tools/log_stats.py hook/nrtray.log

Rates come from the hook's own frame counter and clock (frames=..., t_ms=...), not from the
number of log lines: at 15 fps a line already covers four seconds.
"""
import re
import sys

OPEN = re.compile(r"NR open .*?model=(\w+) blocks=(\d+).*?blend=([0-9.]+) scale=([0-9.]+).*?ui_mask=(\d+)")
FRAME = re.compile(r"frames=(\d+) (\d+)x(\d+) nr_ms=([0-9.]+) runs=(\d+) skipped=(\d+) t_ms=(\d+)")


def median(values):
    ordered = sorted(values)
    return ordered[len(ordered) // 2] if ordered else 0.0


def rate(a, b):
    """frames per second between two log lines"""
    seconds = (b["t"] - a["t"]) / 1000.0
    return (b["frames"] - a["frames"]) / seconds if seconds > 0 else 0.0


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    sessions = []
    current = None
    for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
        m = OPEN.search(line)
        if m:
            current = {"model": m.group(1), "blocks": int(m.group(2)), "blend": float(m.group(3)),
                       "scale": float(m.group(4)), "ui_mask": int(m.group(5)), "rows": []}
            sessions.append(current)
            continue
        m = FRAME.search(line)
        if m and current is not None:
            current["rows"].append({"frames": int(m.group(1)), "w": int(m.group(2)), "h": int(m.group(3)),
                                    "ms": float(m.group(4)), "runs": int(m.group(5)),
                                    "skipped": int(m.group(6)), "t": int(m.group(7))})
    if not sessions:
        print("no NR open line -- the hook never ran NR in this log")
        return 1
    for index, session in enumerate(sessions):
        rows = session["rows"]
        head = ("model=%s blocks=%d blend=%.6f scale=%.2f ui_mask=%d"
                % (session["model"], session["blocks"], session["blend"], session["scale"], session["ui_mask"]))
        if not rows:
            print("session %d: %s  (no frame lines)" % (index + 1, head))
            continue
        runs = sum(row["runs"] for row in rows)
        skipped = sum(row["skipped"] for row in rows)
        total = runs + skipped
        span = (rows[-1]["t"] - rows[0]["t"]) / 1000.0
        print("session %d: %s  %d frames over %.1f s (%.1f fps)"
              % (index + 1, head, rows[-1]["frames"], span, rate(rows[0], rows[-1])))
        print("    network ran on %d frames (%.1f%%), the other %d handed back the last output"
              % (runs, 100.0 * runs / total if total else 0, skipped))
        busy_pairs = [(a, b) for a, b in zip(rows, rows[1:]) if a["runs"] >= 10 and b["runs"] >= 10]
        if busy_pairs:
            print("    moving: nr_ms median %.1f (max %.1f), %.1f fps"
                  % (median([a["ms"] for a, _ in busy_pairs]),
                     max(a["ms"] for a, _ in busy_pairs),
                     median([rate(a, b) for a, b in busy_pairs])))
        still = [row for row in rows if row["runs"] == 0]
        if still:
            print("    static: %d of %d lines (%.0f%%)" % (len(still), len(rows), 100.0 * len(still) / len(rows)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
