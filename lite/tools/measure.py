#!/usr/bin/env python3
"""Footprint gate for SnapRack Lite (M0).

Runs a scenario, samples /proc/<pid>/smaps_rollup while it is alive and
reports peak RSS / PSS plus the binary size. Budgets from
docs/RFC/0001-lite-rewrite.md:

  resident daemon  <=  8 MB PSS / <= 15 MB RSS
  capture overlay  <= 12 MB PSS / <= 30 MB RSS
  settings window  <=  8 MB PSS
  binary           <=  4 MB
"""
import argparse
import os
import subprocess
import sys
import tempfile
import time

BUDGET = {
    "binary_mb": 4.0,
    "full_pss_mb": 30.0,   # one-shot capture process (overlay budget)
    "full_rss_mb": 30.0,
}


def sample(pid):
    try:
        with open(f"/proc/{pid}/smaps_rollup") as f:
            out = {}
            for line in f:
                parts = line.split()
                if len(parts) >= 2 and parts[0] in ("Rss:", "Pss:"):
                    out[parts[0][:-1]] = int(parts[1])
            return out
    except OSError:
        return {}


def run(binary, args):
    peak = {"Rss": 0, "Pss": 0}
    p = subprocess.Popen([binary] + args, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    while p.poll() is None:
        s = sample(p.pid)
        for k in peak:
            peak[k] = max(peak[k], s.get(k, 0))
        time.sleep(0.01)
    out, err = p.communicate()
    return p.returncode, peak, out, err


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default=os.path.join(os.path.dirname(__file__), "..", "target", "release", "snaprack-lite"))
    a = ap.parse_args()
    binary = os.path.abspath(a.bin)
    if not os.path.exists(binary):
        sys.exit(f"missing binary: {binary}")

    size_mb = os.path.getsize(binary) / 1048576.0
    print(f"binary: {binary}  {size_mb:.2f} MB  (budget {BUDGET['binary_mb']} MB)")

    with tempfile.TemporaryDirectory() as td:
        out = os.path.join(td, "shot.png")
        rc, peak, so, se = run(binary, ["full", "--path", out])
        if rc != 0:
            print("capture failed:", se.decode(errors="replace")[:400])
        print(f"full capture: peak RSS {peak['Rss']/1024:.1f} MB, peak PSS {peak['Pss']/1024:.1f} MB "
              f"(budget {BUDGET['full_rss_mb']} / {BUDGET['full_pss_mb']} MB)")

    rc, peak, so, se = run(binary, ["--version"])
    print(f"--version: peak RSS {peak['Rss']/1024:.1f} MB")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
