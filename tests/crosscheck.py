#!/usr/bin/env python3
"""Differential test: the C++ library and the independent Python reader (tools/gdtl_inspect.py) must
agree on what is inside a .gdtl file - including files that were truncated or corrupted in hundreds
of ways. Because the Python reader was written from docs/gdtl-format.md alone, any disagreement points
at either the spec or the C++ code.

    python tests/crosscheck.py            (needs g++ and python3; builds build/gen_sample)
"""
import json
import os
import random
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import gdtl_inspect as py  # noqa: E402

GEN = os.path.join(ROOT, "build", "gen_sample")


def build():
    os.makedirs(os.path.dirname(GEN), exist_ok=True)
    src = [os.path.join(ROOT, "tests", "bench", "gen_sample.cpp")]
    for d in ("src/core", "src/core/gdtl"):
        full = os.path.join(ROOT, d)
        src += [os.path.join(full, f) for f in sorted(os.listdir(full)) if f.endswith(".cpp")]
    cmd = ["g++", "-std=c++23", "-O1", "-I", os.path.join(ROOT, "src"), "-I", os.path.join(ROOT, "tests", "format")] + src + ["-o", GEN]
    subprocess.run(cmd, check=True)


def cpp_summary(path):
    out = subprocess.run([GEN, "--summarize", path], check=True, capture_output=True, text=True).stdout
    return json.loads("{" + out + "}")["file"]


def py_summary(data):
    try:
        _, summary, *_ = py.inspect(data)
        return summary
    except py.FormatError as e:
        return {"error": str(e)}


DATA_KEYS = ["trailing_bytes", "valid_end", "file_size", "chunks", "event_chunks", "keyframe_chunks", "meta_chunks",
             "events", "sessions", "recorded_ms", "events_by_type"]


def compare(label, data, tmp, mismatches):
    """Like with like:
       * C++ fast path ("used_footer": footer + index accepted without reading payloads)
             vs Python "footer_ok" (the same checks, written independently);
       * C++ full scan (forceRebuild: every chunk CRC-verified, events decoded)
             vs Python's full scan of the same bytes."""
    path = os.path.join(tmp, "case.gdtl")
    with open(path, "wb") as f:
        f.write(data)
    c, p = cpp_summary(path), py_summary(data)
    c_ok, p_ok = "error" not in c, "error" not in p
    if c_ok != p_ok:
        mismatches.append((label, "readable? C++=%s python=%s" % (c_ok, p_ok), c, p))
        return
    if not c_ok:
        return
    if c["fast"]["used_footer"] != p["footer_ok"]:
        mismatches.append((label, "fast path: C++ used_footer=%s, python footer_ok=%s" % (c["fast"]["used_footer"], p["footer_ok"]), c, p))
        return
    diff = [k for k in DATA_KEYS if c["scan"][k] != p[k]]
    if diff:
        mismatches.append((label, "scan fields differ: " + ", ".join(diff), c["scan"], p))


def main():
    build()
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([GEN, tmp], check=True, capture_output=True)
        mismatches, cases = [], 0
        for name in ("closed.gdtl", "crashed.gdtl"):
            with open(os.path.join(tmp, name), "rb") as f:
                pristine = f.read()
            compare(name, pristine, tmp, mismatches)
            cases += 1
            _, _, chunks, *_ = py.inspect(pristine)
            rng = random.Random(1234)
            # truncation at every chunk boundary (+-1) and at random offsets
            cuts = {0, 1, 15, 16, 100, len(pristine) - 1, len(pristine) - 64, len(pristine) - 65}
            for c in chunks:
                end = c["offset"] + 64 + c["stored"]
                cuts.update({end - 1, end, end + 1, c["offset"] + 30})
            cuts.update(rng.randrange(len(pristine)) for _ in range(150))
            for cut in sorted(x for x in cuts if 0 <= x <= len(pristine)):
                compare("%s truncated to %d" % (name, cut), pristine[:cut], tmp, mismatches)
                cases += 1
            # single-byte corruption anywhere in the file
            for _ in range(250):
                pos = rng.randrange(len(pristine))
                data = bytearray(pristine)
                data[pos] ^= 1 << rng.randrange(8)
                compare("%s bit flipped at %d" % (name, pos), bytes(data), tmp, mismatches)
                cases += 1
            # garbage appended
            compare(name + " + 70 junk bytes", pristine + bytes(rng.randrange(256) for _ in range(70)), tmp, mismatches)
            cases += 1
    print("%d cases compared between the C++ library and tools/gdtl_inspect.py" % cases)
    if mismatches:
        print("%d MISMATCH(ES):" % len(mismatches))
        for label, why, c, p in mismatches[:10]:
            print("  -", label, "->", why)
            print("      C++   :", {k: v for k, v in c.items() if k != "events_by_type"})
            print("      Python:", {k: v for k, v in p.items() if k != "events_by_type"})
        return 1
    print("no disagreements")
    return 0


if __name__ == "__main__":
    sys.exit(main())
