#!/usr/bin/env python3
"""Run weaver_lock_perf_bench against several build dirs and compare medians.

usage: compare.py [-n trials] [-b buffers] [-m mode,mode,...] BUILD_DIR [BUILD_DIR ...]

The first BUILD_DIR is the baseline. Each build dir must contain
weaver/bin/initdb, weaver/bin/weaver_lock_perf_bench and weaver/lib.
Trials are interleaved (order alternates) to reduce drift.
"""
import argparse, os, shutil, statistics, subprocess, tempfile
from collections import defaultdict

TIMEOUTS = {"core": 90, "concurrent": 30, "careful": 40, "cluster": 40, "ddl": 40, "scale": 60}


def run_one(build, buffers, mode):
    env = os.environ.copy()
    lib = os.path.join(build, "weaver/lib")
    env["LD_LIBRARY_PATH"] = lib + (":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else "")
    data = tempfile.mkdtemp(prefix="lockbench_")
    rows, status = {}, "OK"
    try:
        subprocess.run([os.path.join(build, "weaver/bin/initdb"), "-D", data], env=env,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        out = ""
        try:
            r = subprocess.run([os.path.join(build, "weaver/bin/weaver_lock_perf_bench"), "-D", data,
                                "-b", str(buffers), "-m", mode], env=env, capture_output=True,
                               text=True, timeout=TIMEOUTS.get(mode, 60))
            out = r.stdout
            if r.returncode:
                status = f"CRASH({r.returncode})"
        except subprocess.TimeoutExpired as e:
            out = e.stdout.decode() if isinstance(e.stdout, bytes) else (e.stdout or "")
            status = "TIMEOUT"
        for line in out.splitlines():
            if line.startswith("BENCH,"):
                p = line.split(",")
                rows[p[1]] = float(p[5])
    finally:
        shutil.rmtree(data, ignore_errors=True)
    return rows, status


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-n", type=int, default=3)
    ap.add_argument("-b", type=int, default=2048)
    ap.add_argument("-m", default="core,careful,cluster,ddl")
    ap.add_argument("builds", nargs="+")
    a = ap.parse_args()
    names = [os.path.basename(os.path.normpath(b)) for b in a.builds]
    data = defaultdict(list)  # (case, idx) -> [ms]
    cases, bad = [], []
    for t in range(a.n):
        idxs = list(range(len(a.builds)))
        if t % 2:
            idxs.reverse()
        for i in idxs:
            for mode in a.m.split(","):
                rows, st = run_one(a.builds[i], a.b, mode)
                if st != "OK":
                    bad.append(f"{names[i]}/{mode}: {st}")
                for c, ms in rows.items():
                    if c not in cases:
                        cases.append(c)
                    data[(c, i)].append(ms)
    print(f"median elapsed ms, buffers={a.b}, trials={a.n} (lower is faster)")
    print(f"{'case':<28}" + "".join(f"{n:>14}" for n in names) + "   delta vs first")
    for c in cases:
        med = [statistics.median(data[(c, i)]) if data[(c, i)] else None for i in range(len(names))]
        cells = "".join(f"{m:14.1f}" if m is not None else f"{'N/A':>14}" for m in med)
        d = "".join(f" {(m - med[0]) / med[0] * 100:+.0f}%" if m is not None and med[0] else " N/A" for m in med[1:])
        print(f"{c:<28}{cells}  {d}")
    for b in sorted(set(bad)):
        print("WARNING:", b)


if __name__ == "__main__":
    main()
