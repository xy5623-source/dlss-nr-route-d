#!/usr/bin/env python3
"""Upstream drift check: tags too, and every new file opened rather than counted.

The 2026-10-24 session compared branches, saw one new filename in the diff
(`notes/phase72-preset-b.md`) and did not open it -- the tag v0.0.1.3 had carried the
whole preset-B (31-block) investigation for two days. This is that rule written down:
fetch the newest upstream tags, diff `src/` and `notes/` against this tree ignoring CRLF,
and search every new or changed note for the words that would have mattered.

    python tools/upstream_check.py                 # the three newest tags
    python tools/upstream_check.py --tags 1        # just the newest
    python tools/upstream_check.py --full          # every differing path
"""
import argparse
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OURS = os.path.join(ROOT, "upstream")
CACHE = os.path.join(ROOT, "tmp-upstream")
PATHS = ("src", "notes", "docs")
# words that have meant "the plan changed" in this project before
# only the words that have meant "the plan changed"; blend_scale and small are everywhere
WATCH = ("preset", "small-fp8", "31 block", "depths", "CC_SMALL", "310.9", "second network",
         "attention_scalar")
NOTE_ROOTS = ("notes/", "docs/", "src/ref/")


def run(args, cwd=None, check=True):
    r = subprocess.run(args, cwd=cwd, capture_output=True, text=True)
    if check and r.returncode != 0:
        raise SystemExit("failed: %s\n%s%s" % (" ".join(args), r.stdout, r.stderr))
    return r


def tags_of(repo):
    out = run(["git", "ls-remote", "--tags", "https://github.com/%s" % repo]).stdout
    tags = []
    for line in out.splitlines():
        sha, _, ref = line.partition("\t")
        if ref.endswith("^{}"):
            continue
        tags.append((ref.rsplit("/", 1)[-1], sha))
    tags.sort(key=lambda item: [int(part) if part.isdigit() else part
                                for part in re.split(r"(\d+)", item[0])])
    return tags


def fetch_tag(repo, tag):
    dest = os.path.join(CACHE, tag.replace("/", "_"))
    if os.path.isdir(os.path.join(dest, ".git")):
        return dest
    os.makedirs(CACHE, exist_ok=True)
    run(["git", "clone", "--depth", "1", "--filter=blob:none", "--sparse",
         "--branch", tag, "https://github.com/%s" % repo, dest])
    run(["git", "sparse-checkout", "set", *PATHS], cwd=dest)
    return dest


def normalize(path):
    with open(path, "rb") as f:
        return f.read().replace(b"\r\n", b"\n")


def walk(base):
    seen = {}
    for top in PATHS:
        for dirpath, _, files in os.walk(os.path.join(base, top)):
            for name in files:
                full = os.path.join(dirpath, name)
                seen[os.path.relpath(full, base).replace(os.sep, "/")] = full
    return seen


def diff_trees(ours, theirs):
    a, b = walk(ours), walk(theirs)
    only_theirs = sorted(set(b) - set(a))
    changed = [path for path in sorted(set(a) & set(b))
               if normalize(a[path]) != normalize(b[path])]
    return only_theirs, changed


def watch_hits(theirs, files, limit_total=20):
    hits = []
    pattern = re.compile("|".join(re.escape(word) for word in WATCH), re.IGNORECASE)
    for path in files:
        if not path.endswith((".md", ".txt", ".py")):
            continue
        try:
            lines = normalize(os.path.join(theirs, path)).decode("utf-8", "replace").splitlines()
        except OSError:
            continue
        for number, line in enumerate(lines, 1):
            if pattern.search(line):
                hits.append((path, number, line.strip()[:140]))
                break                      # one hit a file is enough to know to read it
        if len(hits) >= limit_total:
            break
    return hits


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", default="uzbekunknown/dlss-nr-on-intel")
    ap.add_argument("--tags", type=int, default=3, help="how many of the newest tags")
    ap.add_argument("--full", action="store_true", help="list every differing path")
    args = ap.parse_args()

    tags = tags_of(args.repo)
    if not tags:
        print("no tags on %s" % args.repo)
        return 1
    newest = list(reversed(tags[-args.tags:]))          # newest first
    print("%s: %d tags; the newest %d against %s"
          % (args.repo, len(tags), args.tags, os.path.relpath(OURS, ROOT)))
    everything_new = []
    for tag, _sha in newest:
        theirs = fetch_tag(args.repo, tag)
        head = run(["git", "log", "-1", "--format=%ci %s"], cwd=theirs).stdout.strip()
        only_theirs, changed = diff_trees(OURS, theirs)
        notes_changed = [p for p in changed if p.startswith(NOTE_ROOTS)]
        code_changed = [p for p in changed if not p.startswith(NOTE_ROOTS)]
        print()
        print("== %s  %s" % (tag, head))
        print("   new files: %d   notes/docs/ref changed: %d   other code changed: %d"
              % (len(only_theirs), len(notes_changed), len(code_changed)))
        if only_theirs:
            notes = [p for p in only_theirs if p.startswith(("notes/", "docs/"))]
            rest = [p for p in only_theirs if p not in notes]
            print("   NEW notes (open every one):")
            for path in notes:
                print("     + %s" % path)
            if rest:
                print("   NEW code/data: " + ", ".join(rest[:6])
                      + (" ... %d more" % (len(rest) - 6) if len(rest) > 6 else ""))
            everything_new.extend("%s:%s" % (tag, path) for path in notes)
        hits = watch_hits(theirs, only_theirs + notes_changed)
        if hits:
            print("   watchlist hits:")
            for path, number, line in hits:
                print("     %s:%d  %s" % (path, number, line))
        if notes_changed:
            print("   notes/docs/ref changed: " + ", ".join((notes_changed if args.full else notes_changed[:6])))
            if len(notes_changed) > 6 and not args.full:
                print("     ... %d more (--full)" % (len(notes_changed) - 6))
    print()
    if everything_new:
        print("VERDICT: %d new note(s) in the newest tags -- read them before concluding:"
              % len(everything_new))
        for item in everything_new[:12]:
            print("   " + item)
        if len(everything_new) > 12:
            print("   ... %d more" % (len(everything_new) - 12))
    else:
        print("VERDICT: no new files in the newest tags; nothing unseen to read there.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
