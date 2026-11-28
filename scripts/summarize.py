#!/usr/bin/env python3

import csv
import os
import statistics
import sys

COLUMNS = {
    "E1": [("overloaded", "overloaded departures"),
           ("max_load", "max load (passengers)"),
           ("closed_door", "boardings with doors closed"),
           ("order_violations", "out-of-order departures"),
           ("stranded", "lost (stranded)"), ("rode_twice", "rode twice"),
           ("violations", "violations")],
    "E2": [("avg_wait_ms", "avg wait (ms)"), ("max_wait_ms", "max wait (ms)"),
           ("avg_load_factor", "avg load factor"),
           ("departures", "departures"),
           ("throughput_ops_s", "passengers/s")],
    "E3": [("avg_wait_ms", "avg wait (ms)"), ("max_wait_ms", "max wait (ms)"),
           ("avg_load_factor", "avg load factor"),
           ("departures", "departures"), ("elapsed_s", "elapsed (s)")],
    "E4": [("throughput_ops_s", "passengers/s"),
           ("avg_wait_ms", "avg wait (ms)"), ("max_wait_ms", "max wait (ms)"),
           ("avg_load_factor", "avg load factor"),
           ("departures", "departures")],
    "E5": [("throughput_ops_s", "passengers/s"),
           ("avg_wait_ms", "avg wait (ms)"), ("max_wait_ms", "max wait (ms)"),
           ("sem_ops_per_op", "sem ops / passenger"),
           ("elapsed_s", "elapsed (s)")],
}

def fmt(values):
    med = statistics.median(values)
    lo, hi = min(values), max(values)

    def f(x):
        return f"{x:.0f}" if abs(x) >= 100 else f"{x:.3g}" if x else "0"
    return f"{f(med)} [{f(lo)}–{f(hi)}]"

def table(path, exp):
    if not os.path.getsize(path):
        return
    with open(path, newline="") as fh:
        rows = list(csv.DictReader(fh))
    if not rows:
        return
    groups = {}
    for r in rows:
        groups.setdefault((r["mode"], r["param_name"], r["param_value"]),
                          []).append(r)
    cols = COLUMNS.get(exp, COLUMNS["E5"])
    print(f"\n### {exp} ({len(rows)} runs, cells = median [min–max])\n")
    print("| mode | parameter | runs | " +
          " | ".join(h for _, h in cols) + " | checks failed |")
    print("|" + "---|" * (4 + len(cols)))
    for (mode, pname, pval), rs in groups.items():
        cells = [fmt([float(r[c]) for r in rs]) for c, _ in cols]
        failed = sum(int(r["checks_failed"]) > 0 for r in rs)
        print(f"| {mode} | {pname}={pval} | {len(rs)} | " +
              " | ".join(cells) + f" | {failed} of {len(rs)} runs |")

def main():
    d = sys.argv[1] if len(sys.argv) > 1 else "results"
    print("# CSE325 G7 metro rail - experiment results (scripts/summarize.py)")
    m = os.path.join(d, "machine.txt")
    if os.path.exists(m):
        print("\n```\n" + open(m).read().strip() + "\n```")
    for exp in ["E1", "E2", "E3", "E4", "E5"]:
        p = os.path.join(d, exp + ".csv")
        if os.path.exists(p):
            table(p, exp)
    loc = os.path.join(d, "E5_loc.txt")
    if os.path.exists(loc):
        print("\n### E5 lines of code\n\n```\n" + open(loc).read().strip() +
              "\n```")

if __name__ == "__main__":
    main()
