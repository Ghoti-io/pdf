# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Show what `make crypt` wrote to qpdf and MuPDF.

    python3 -I compare.py <directory> <list of files> <expected differences>

A file we encrypted must open in both with either password and not with another,
and say what the plain rewrite of the same document says.  A file we decrypted
must hold the strings and stream data qpdf's decryption of the original holds.
"""

import collections
import concurrent.futures
import hashlib
import json
import pathlib
import subprocess
import sys


def run(*command):
    """A tool's answer; one that does not finish is an answer of its own."""
    try:
        return subprocess.run(command, capture_output=True, timeout=120)
    except subprocess.TimeoutExpired:
        return subprocess.CompletedProcess(command, -1, b"did not finish", b"")


def held(path, password=None):
    """The strings and stream data of a file as qpdf reads it, counted."""
    options = ["--password=" + password] if password is not None else []
    with_out = path + ".qd"
    done = run("qpdf", *options, "--decrypt", "--object-streams=disable",
               "--stream-data=preserve", path, with_out)
    if done.returncode not in (0, 3):
        return None
    done = run("qpdf", "--json=2", "--json-stream-data=inline",
               "--decode-level=none", with_out)
    pathlib.Path(with_out).unlink(missing_ok=True)
    if done.returncode not in (0, 3):
        return None
    objects = json.loads(done.stdout)["qpdf"][1]
    found = collections.Counter()

    def walk(value):
        if isinstance(value, str):
            if value.startswith(("u:", "b:")):
                found[value] += 1
        elif isinstance(value, list):
            for item in value:
                walk(item)
        elif isinstance(value, dict):
            for key, item in value.items():
                if key not in ("/Extensions", "/Length"):
                    walk(item)

    for key, item in objects.items():
        if key == "trailer":
            continue
        if "stream" in item:
            stream = item["stream"]
            walk(stream["dict"])
            found["data:" + hashlib.sha256(
                stream.get("data", "").encode()).hexdigest()] += 1
        else:
            walk(item.get("value"))
    return found


def text(path, password=None):
    options = ["-p", password] if password is not None else []
    done = run("mutool", "draw", "-q", "-F", "txt", *options, path)
    return (done.returncode, done.stdout)


def sealed(directory, n):
    plain = f"{directory}/{n}.plain.pdf"
    hidden = f"{directory}/{n}.sealed.pdf"
    problems = []
    wanted = held(plain)
    if wanted is None:
        return []  # qpdf cannot read the plain one either.
    for password in ("u", "o"):
        got = held(hidden, password)
        if got != wanted:
            problems.append(f"qpdf reads something else with {password}")
    if held(hidden, "zz") is not None:
        problems.append("qpdf opens it with a wrong password")
    if text(hidden, "u") != text(plain):
        problems.append("mutool reads something else")
    return problems


def opened(directory, n, original, password):
    ours = held(f"{directory}/{n}.open.pdf")
    theirs = held(original, password)
    if theirs is None:
        return ["qpdf does not open the original"]
    if ours is None:
        return ["qpdf cannot read our decrypted file"]
    problems = []
    missing = theirs - ours
    extra = ours - theirs
    if missing or extra:
        problems.append(f"{sum(missing.values())} of qpdf's strings and "
                        f"streams missing, {sum(extra.values())} of ours extra")
    return problems


def main():
    directory = sys.argv[1]
    files = pathlib.Path(sys.argv[2]).read_text().splitlines()
    expected = set()
    for line in pathlib.Path(sys.argv[3]).read_text().splitlines():
        if line and not line.startswith("#"):
            expected.add(line.split("\t")[0])
    counts = collections.Counter()
    unexpected = []
    seen = set()
    def judge(line):
        fields = line.split("\t")
        n = int(fields[0])
        original = files[n - 1]
        kind = fields[1]
        compared = None
        problems = []
        if kind == "sealed":
            if fields[2] == "No error" and fields[3] != "No error":
                problems.append("written plain and not encrypted: " + fields[3])
            elif fields[3] == "No error":
                compared = "compared sealed"
                problems = sealed(directory, n)
        elif kind == "opened":
            if fields[2] != "No error" or fields[3] != "clean":
                problems.append(f"{fields[2]}, {fields[3]}")
            else:
                compared = "compared opened"
                problems = opened(directory, n, original, fields[4])
        elif kind in ("locked", "unsupported"):
            problems.append(kind)
        return original, kind, compared, problems

    lines = pathlib.Path(f"{directory}/report").read_text().splitlines()
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for original, kind, compared, problems in pool.map(judge, lines):
            name = pathlib.Path(original).name
            counts[kind] += 1
            if compared:
                counts[compared] += 1
            for problem in problems:
                seen.add(name)
                if name not in expected:
                    unexpected.append(f"{original}: {problem}")
    for key in sorted(counts):
        print(f"{key}: {counts[key]}")
    for one in unexpected:
        print("UNEXPECTED " + one)
    for name in sorted(expected - seen):
        unexpected.append(name)
        print(f"EXPECTED AND NOT SEEN {name}")
    print(f"crypt-check: {len(seen & expected)} expected, "
          f"{len(unexpected)} unexpected")
    return 1 if unexpected or not counts["compared sealed"] else 0


sys.exit(main())
