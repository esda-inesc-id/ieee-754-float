#!/usr/bin/env python3
"""Merges the Verilator coverage of one unit and reports it per source file.

usage: coverage.py <unit> <coverage directory> [<waiver file>]

Merges every run in the directory, whatever its test and format, writes
<dir>/merged.dat, annotated sources in <dir>/annotated and the report
<dir>/coverage.rpt, prints the summary and exits with 1 if a point is neither
covered nor waived, or if a waiver matches a covered point. A point covers all the
instances of its source line and every format: it is hit if any instance in any run hits
it. Testbench files are left out.

The metrics follow Xcelium's: block (Verilator's line coverage: every statement block),
expression (every input combination of a condition's terms that decides it), toggle and
FSM (state and transition) coverage.

A waiver excludes only logic that is needed in some configuration but proven unreachable
in the one tested, and carries the proof. Each line of the waiver file:

  <units> <file> <signal> <bits> <proof>

<units> is a comma-separated list or *; <file> a source file name or *. <signal> is a
regex matching a signal's full name (toggle), or "line", "expr" or "fsm" to waive the
block, expression or FSM points of source lines; "expr:<regex>" waives only the
expression points whose text the regex matches (as printed in the report). <bits> is all,
msb, top<N> (the N top bits), low<N> (the N low bits) or a comma-separated list of bit
indices (of line numbers for line, expr and fsm). A signal's width is its widest in any
format. <proof> is required: why the points can never be hit, or the commit that proves
it. A waived point that is hit fails the report: its proof is wrong.
"""

import collections
import glob
import os
import re
import subprocess
import sys

FIELD = re.compile("\x01([^\x02]+)\x02([^\x01]*)")
# the point kinds of source lines (not toggles), with their report names
LINE_KINDS = (("line", "Block"), ("expr", "Expression"), ("fsm", "FSM"))


def points(dat):
    """Yields (fields, count) for every coverage point of a Verilator .dat file."""
    with open(dat) as f:
        for line in f:
            if not line.startswith("C '"):
                continue
            key, count = line[3:].rsplit("' ", 1)
            yield dict(FIELD.findall(key)), int(count)


def kind_of(page):
    """The point kind of a Verilator coverage page: toggle, expr, fsm or line."""
    for prefix, kind in (("v_toggle", "toggle"), ("v_expr", "expr"), ("v_fsm", "fsm")):
        if page.startswith(prefix):
            return kind
    return "line"


def load_waivers(path):
    """Reads the waiver file: (units, file, signal regex, bits, proof) per line."""
    waivers = []
    if not path:
        return waivers
    with open(path) as f:
        for n, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            w = line.split(None, 4)
            if len(w) < 5 or not w[4].strip():
                sys.exit(f"coverage.py: {path}:{n}: a waiver needs units, file, signal, bits and its proof")
            waivers.append((w[0].split(","), w[1], re.compile(w[2]), w[3], w[4].strip()))
    return waivers


def bit_matches(bits, bit, width):
    if bits == "all":
        return True
    if bits == "msb":
        return bit == width - 1
    if bits.startswith("top"):
        return bit >= width - int(bits[3:])
    if bits.startswith("low"):
        return bit < int(bits[3:])
    return bit in {int(b) for b in bits.split(",")}


def waiver_of(waivers, unit, base, sig, bit, width, text=""):
    """The first waiver of this point (sig line, expr or fsm, bit the line number and text
    the point's text for those), or None."""
    for w in waivers:
        units, file, sig_re, bits, _ = w
        if "*" not in units and unit not in units:
            continue
        if file not in ("*", base):
            continue
        pat = sig_re.pattern
        if sig == "expr" and pat.startswith("expr:"):
            if not re.fullmatch(pat[5:], text):
                continue
        elif not sig_re.fullmatch(sig):
            continue
        if bit_matches(bits, bit, width):
            return w
    return None


def pct(hit, total):
    return f"{hit:>5}/{total:<5}{100 * hit / max(total, 1):6.1f}%"


def main():
    unit = sys.argv[1]
    waivers = load_waivers(os.path.abspath(sys.argv[3]) if len(sys.argv) > 3 else None)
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
        kind = kind_of(fields.get("page", ""))
        hits[(path, kind, int(fields.get("l", 0)), fields.get("o", ""))] += count

    def split(name):
        """Returns (signal, bit) of a toggle point name."""
        bit = re.search(r"\[(\d+)\]:[01]->[01]$", name)
        return re.sub(r"(\[\d+\])?:[01]->[01]$", "", name), int(bit.group(1)) if bit else 0

    # (file, signal) -> width, from the highest bit index of its toggle points
    width = collections.defaultdict(int)
    for (path, kind, _, name) in hits:
        if kind == "toggle":
            sig, bit = split(name)
            width[(path, sig)] = max(width[(path, sig)], bit + 1)

    files = sorted({k[0] for k in hits})
    head = f"{'File':<16}" + "".join(f" {name:>18}" for _, name in LINE_KINDS) + \
        f" {'Toggle':>18} {'Waived':>7}"
    lines = [f"Coverage of {unit} ({len(dats)} runs)", "", head]
    totals = collections.defaultdict(lambda: [0, 0])
    detail, waived_detail, wrong = [], [], []
    uncovered = 0
    for path in files:
        base = os.path.basename(path)
        row, file_detail = f"{base:<16}", []
        n_waived = 0
        waived = collections.defaultdict(lambda: collections.defaultdict(set))  # proof -> what -> items
        for kind, name in LINE_KINDS:
            pts = {k: v for k, v in hits.items() if k[0] == path and k[1] == kind}
            missed = collections.defaultdict(list)  # line -> missed point names
            n = n_hit = 0
            for k, v in pts.items():
                w = waiver_of(waivers, unit, base, kind, k[2], 0, k[3])
                if w:
                    n_waived += 1
                    if v:
                        wrong.append(f"  {path}: {name.lower()} point at line {k[2]} is hit but waived ({w[4]})")
                    else:
                        waived[w[4]][f"{name.lower()} lines"].add(k[2])
                    continue
                n += 1
                n_hit += v > 0
                if not v:
                    missed[k[2]].append(k[3])
            totals[kind][0] += n_hit
            totals[kind][1] += n
            row += " " + pct(n_hit, n)
            uncovered += sum(len(m) for m in missed.values())
            if missed and kind == "line":
                file_detail.append("  blocks never executed at lines: " + ", ".join(map(str, sorted(missed))))
            elif missed:
                for ln in sorted(missed):
                    for term in sorted(missed[ln]):
                        file_detail.append(f"  {name.lower()} at line {ln} never seen: {term}")
        # signal -> bits that miss a toggle direction, not waived
        missed = collections.defaultdict(set)
        n_tog = n_tog_hit = 0
        for k, v in hits.items():
            if k[0] != path or k[1] != "toggle":
                continue
            sig, bit = split(k[3])
            w = waiver_of(waivers, unit, base, sig, bit, width[(path, sig)])
            if w:
                n_waived += 1
                if v:
                    wrong.append(f"  {path}: {sig}[{bit}] toggles but is waived ({w[4]})")
                else:
                    waived[w[4]][sig].add(bit)
                continue
            n_tog += 1
            if v:
                n_tog_hit += 1
            else:
                missed[sig].add(bit)
        totals["toggle"][0] += n_tog_hit
        totals["toggle"][1] += n_tog
        lines.append(row + " " + pct(n_tog_hit, n_tog) + f" {n_waived:>7}")
        uncovered += sum(len(b) for b in missed.values())
        for sig in sorted(missed):
            bits = sorted(missed[sig])
            file_detail.append(f"  {sig}: {len(bits)} bit(s) not toggled both ways: {bits}")
        if file_detail:
            detail += [f"\n{path}"] + file_detail
        for proof in sorted(waived):
            waived_detail.append(f"\n{path}: {proof}")
            for what in sorted(waived[proof]):
                waived_detail.append(f"  {what}: {sorted(waived[proof][what])}")

    wrong = sorted(set(wrong))  # a toggle point per direction
    lines.append(f"{'Total':<16}" + "".join(" " + pct(*totals[k]) for k, _ in LINE_KINDS) +
                 " " + pct(*totals["toggle"]))
    lines.append("")
    lines.append(f"{uncovered} point(s) not covered")
    if not totals["fsm"][1]:
        lines.append("no FSM found (Verilator extracts FSMs from case statements on a state register)")
    if wrong:
        lines.append(f"{len(wrong)} waived point(s) hit: their proofs are wrong")
    out = lines + ["", "Not covered:"] + (detail or ["  none"])
    if wrong:
        out += ["", "Waived but hit:"] + wrong
    out += ["", "Waived (with their proofs):"] + (waived_detail or ["  none"])
    with open(os.path.join(cov_dir, "coverage.rpt"), "w") as f:
        f.write("\n".join(out) + "\n")
    shown = lines + (["", "Not covered:"] + detail if detail else []) + \
        (["", "Waived but hit:"] + wrong if wrong else [])
    print("\n".join(shown))
    print(f"details: {os.path.join(os.getcwd(), cov_dir, 'coverage.rpt')}")
    return 1 if uncovered or wrong else 0


if __name__ == "__main__":
    sys.exit(main())
