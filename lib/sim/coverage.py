#!/usr/bin/env python3
"""Merges the Verilator coverage of one unit and reports it per source file.

usage: coverage.py <unit> <coverage directory>

Merges every run in the directory, whatever its test and format, writes
<dir>/merged.dat, annotated sources in <dir>/annotated and the report
<dir>/coverage.rpt, prints the summary and exits with 1 if a point is not
covered. Nothing is excluded: the report shows every gap. A point covers all the instances of its
source line and every format: it is hit if any instance in any run hits it. Testbench files are left out.
"""

import collections
import glob
import os
import re
import subprocess
import sys

FIELD = re.compile("\x01([^\x02]+)\x02([^\x01]*)")


def points(dat):
    """Yields (fields, count) for every coverage point of a Verilator .dat file."""
    with open(dat) as f:
        for line in f:
            if not line.startswith("C '"):
                continue
            key, count = line[3:].rsplit("' ", 1)
            yield dict(FIELD.findall(key)), int(count)


def main():
    unit = sys.argv[1]
    # the source paths in the data are relative to the simulation directory
    os.chdir(os.path.dirname(os.path.abspath(sys.argv[2])))
    cov_dir = os.path.basename(os.path.abspath(sys.argv[2]))
    dats = sorted(d for d in glob.glob(os.path.join(cov_dir, "*.dat"))
                  if os.path.basename(d) != "merged.dat")
    if not dats:
        sys.exit(f"coverage.py: no coverage data in {cov_dir}")
    merged = os.path.join(cov_dir, "merged.dat")
    subprocess.run(["verilator_coverage", "--write", merged] + dats, check=True,
                   stdout=subprocess.DEVNULL)
    subprocess.run(["verilator_coverage", "--annotate", os.path.join(cov_dir, "annotated"),
                    "--annotate-min", "1", merged], check=True, stdout=subprocess.DEVNULL)

    # (file, kind, line, name) -> count summed over instances
    hits = collections.defaultdict(int)
    for fields, count in points(merged):
        path = os.path.normpath(fields.get("f", ""))
        if path.endswith("_tb.v"):
            continue
        kind = "toggle" if fields.get("page", "").startswith("v_toggle") else "line"
        hits[(path, kind, int(fields.get("l", 0)), fields.get("o", ""))] += count

    def split(name):
        """Returns (signal, bit) of a toggle point name."""
        bit = re.search(r"\[(\d+)\]:[01]->[01]$", name)
        return re.sub(r"(\[\d+\])?:[01]->[01]$", "", name), int(bit.group(1)) if bit else 0

    files = sorted({k[0] for k in hits})
    lines = [f"Coverage of {unit} ({len(dats)} runs)", "",
             f"{'File':<16} {'Lines':>17} {'Toggles':>19}"]
    detail = []
    uncovered = 0
    for path in files:
        base = os.path.basename(path)
        line_pts = {k: v for k, v in hits.items() if k[0] == path and k[1] == "line"}
        missed_lines = sorted({k[2] for k, v in line_pts.items() if not v})
        # signal -> bits that miss a toggle direction
        missed = collections.defaultdict(set)
        n_tog = n_tog_hit = 0
        for k, v in hits.items():
            if k[0] != path or k[1] != "toggle":
                continue
            sig, bit = split(k[3])
            n_tog += 1
            if v:
                n_tog_hit += 1
            else:
                missed[sig].add(bit)
        lh, lt = sum(1 for v in line_pts.values() if v), len(line_pts)
        lines.append(f"{base:<16} {lh:>5}/{lt:<5}{100 * lh / max(lt, 1):6.1f}% "
                     f"{n_tog_hit:>5}/{n_tog:<5}{100 * n_tog_hit / max(n_tog, 1):6.1f}%")
        uncovered += len(missed_lines) + sum(len(b) for b in missed.values())
        if missed_lines or missed:
            detail.append(f"\n{path}")
        if missed_lines:
            detail.append("  lines never executed: " + ", ".join(map(str, missed_lines)))
        for sig in sorted(missed):
            bits = sorted(missed[sig])
            detail.append(f"  {sig}: {len(bits)} bit(s) not toggled both ways: {bits}")

    lines.append("")
    lines.append(f"{uncovered} point(s) not covered")
    report = "\n".join(lines + ["", "Not covered:"] + (detail or ["  none"])) + "\n"
    with open(os.path.join(cov_dir, "coverage.rpt"), "w") as f:
        f.write(report)
    print("\n".join(lines + (["", "Not covered:"] + detail if detail else [])))
    print(f"details: {os.path.join(os.getcwd(), cov_dir, 'coverage.rpt')}")
    return 1 if uncovered else 0


if __name__ == "__main__":
    sys.exit(main())
