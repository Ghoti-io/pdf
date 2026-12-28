#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Ask qpdf to check the linearization of each file `make linear` wrote.

usage: qpdf.py DIRECTORY EXPECTED

Run where qpdf is. Every file with a complaint is named with qpdf's first
line; the run fails on one that EXPECTED does not list, and on a listed one
that no longer complains.
"""
import concurrent.futures
import os
import subprocess
import sys


def ask(path):
    try:
        r = subprocess.run(["qpdf", "--check-linearization", "--password=", path],
                           capture_output=True, text=True, errors="replace", timeout=120)
    except subprocess.TimeoutExpired:
        return "timed out"
    lines = [line for line in (r.stdout + r.stderr).splitlines()
             if line.strip() and "no linearization errors" not in line]
    if r.returncode == 0 and not lines:
        return None
    return " / ".join(lines[:4]).replace(path, "FILE") or "exit %d" % r.returncode


def main():
    directory, expected = sys.argv[1], sys.argv[2]
    with open(os.path.join(directory, "list"), encoding="utf-8") as f:
        sources = f.read().splitlines()
    names = sorted((n for n in os.listdir(directory) if n.endswith(".pdf")), key=lambda n: int(n[:-4]))
    if not names:
        sys.exit("linear-check: no file to ask about; run `make linear`")
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        said = list(ex.map(lambda n: ask(os.path.join(directory, n)), names))
    allowed = {}
    with open(expected, encoding="utf-8") as f:
        for line in f:
            if line.strip() and not line.startswith("#"):
                allowed[line.split("\t")[0]] = True
    unexpected, seen = 0, set()
    for name, what in zip(names, said):
        source = sources[int(name[:-4]) - 1]
        short = source.split("corpus/", 1)[-1]
        if what is None:
            continue
        seen.add(short)
        if short not in allowed:
            unexpected += 1
            print("UNEXPECTED\t%s\t%s\t%s" % (short, name, what))
    stale = sorted(set(allowed) - seen)
    for short in stale:
        print("NO LONGER\t%s" % short)
    print("linear-check: %d files, %d clean, %d unexpected, %d expected, %d stale"
          % (len(names), len(names) - len(seen), unexpected, len(seen) - unexpected, len(stale)))
    return 1 if unexpected or stale else 0


if __name__ == "__main__":
    sys.exit(main())
