#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Exchange field values with pdftk, a second implementation of FDF and XFDF.

Usage: pdftk.py give DIR
       pdftk.py take DIR EXPECTED

`give` has pdftk fill each original with the FDF and the XFDF this library
exported, compares what it then says with what it says of the file this library
filled, and writes pdftk's own FDF of that file as N.theirs.fdf.  `take`
compares what this library held after importing those (N.theirs.tsv) with what
it had set.  Every difference must be listed in EXPECTED: "pdftk", the step,
file name, and why.
"""
import concurrent.futures
import os
import subprocess
import sys

TIMEOUT = 120


def pdftk(*args):
    return subprocess.run(["pdftk", *args], capture_output=True, timeout=TIMEOUT,
                          check=False)


def values(path):
    """What pdftk says each field holds, or None where it cannot."""
    run = pdftk(path, "dump_data_fields_utf8")
    if run.returncode:
        return None
    out, name = {}, None
    for line in run.stdout.decode("utf-8", "replace").split("\n"):
        key, _, value = line.partition(": ")
        if key == "FieldName":
            name = value
        elif key == "FieldValue" and name is not None:
            out.setdefault(name, []).append(value)
    return out


def files(directory):
    with open(os.path.join(directory, "files"), encoding="utf-8") as f:
        return [line.rstrip("\n").split("\t", 1) for line in f]


def give_one(directory, number, source):
    stem = os.path.join(directory, number)
    told = []
    try:
        ours = values(stem + ".pdf")
        if ours is None:
            return [("open", "")]
        for kind in ("fdf", "xfdf"):
            data = "%s.%s" % (stem, kind)
            if not os.path.exists(data):
                continue
            made = "%s.%s.pdf" % (stem, kind)
            run = pdftk(source, "fill_form", data, "output", made)
            theirs = None if run.returncode else values(made)
            if theirs is None:
                told.append((kind, "not filled"))
            else:
                differ = sorted(n for n in ours if theirs.get(n) != ours[n])
                if differ:
                    told.append((kind, "%r: %r, ours %r" % (
                        differ[0], theirs.get(differ[0]), ours[differ[0]])))
        run = pdftk(stem + ".pdf", "generate_fdf", "output",
                    stem + ".theirs.fdf")
        if run.returncode:
            told.append(("generate", "no FDF"))
    except subprocess.TimeoutExpired:
        told.append(("open", "timed out"))
    return told


def fields(path):
    """Field name to values, of a .tsv file."""
    out = {}
    with open(path, encoding="ascii") as f:
        for line in f:
            text = [bytes.fromhex(p).decode("utf-8", "replace")
                    for p in line.rstrip("\n").split("\t")[1:]
                    if not p.startswith("=")]
            out[text[0]] = text[1:]
    return out


def take_one(directory, number, _source):
    stem = os.path.join(directory, number)
    if not os.path.exists(stem + ".theirs.fdf"):
        return []
    if not os.path.exists(stem + ".theirs.tsv"):
        return [("take", "not imported")]
    set_here = fields(stem + ".tsv")
    held = fields(stem + ".theirs.tsv")
    differ = sorted(n for n in set_here if held.get(n) != set_here[n])
    if differ:
        return [("take", "%r: %r, set %r" % (
            differ[0], held.get(differ[0]), set_here[differ[0]]))]
    return []


def main():
    step, directory = sys.argv[1], sys.argv[2]
    one = give_one if step == "give" else take_one
    listed = files(directory)
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as ex:
        told = list(ex.map(lambda f: one(directory, *f), listed))
    if step == "give":
        with open(os.path.join(directory, "pdftk"), "w",
                  encoding="utf-8") as out:
            for (_, source), found in zip(listed, told):
                for kind, what in found:
                    out.write("%s\t%s\t%s\n" % (
                        kind, os.path.basename(source), what))
        print("pdftk: %d forms given" % len(listed))
        return 0
    found = []
    with open(os.path.join(directory, "pdftk"), encoding="utf-8") as f:
        found = [line.rstrip("\n").split("\t") for line in f]
    for (_, source), mine in zip(listed, told):
        found += [[k, os.path.basename(source), w] for k, w in mine]
    expected = {}
    with open(sys.argv[3], encoding="utf-8") as f:
        for line in f:
            if line.startswith("pdftk\t"):
                expected[tuple(line.rstrip("\n").split("\t")[1:3])] = False
    new = 0
    for kind, name, what in found:
        if (kind, name) in expected:
            expected[(kind, name)] = True
        else:
            new += 1
            print("NEW\tpdftk\t%s\t%s\t%s" % (kind, name, what))
    stale = [k for k, seen in expected.items() if not seen]
    for key in stale:
        print("GONE\tpdftk\t%s\t%s" % key)
    print("pdftk: %d forms, %d differences listed, %d unexpected, %d stale" % (
        len(listed), len(found) - new, new, len(stale)))
    return 1 if new or stale or not listed else 0


if __name__ == "__main__":
    sys.exit(main())
