#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Ask other readers about the rewrites `check` left.

usage: compare.py qpdf DIRECTORY
       compare.py pages DIRECTORY EXPECTED

`qpdf`: `qpdf --check` must be clean on every rewrite of a file it is clean on.
`pages`: what PDFium and pdf.js read of each original (written by
tools/pages/pdfium.py and pdfjs.mjs into `before` and `after`) must be what
they read of its rewrite, but for the differences listed in EXPECTED.
"""

import concurrent.futures
import json
import os
import subprocess
import sys


def check(path):
    try:
        done = subprocess.run(['qpdf', '--check', '--', path],
                              capture_output=True, timeout=120)
    except subprocess.TimeoutExpired:
        return None, 'timeout'
    lines = (done.stdout + done.stderr).decode('utf-8', 'replace').splitlines()
    first = next((l for l in lines if 'WARNING' in l or 'qpdf:' in l), '')
    return done.returncode, first[:200]


def qpdf(directory):
    originals = open(os.path.join(directory, 'originals')).read().splitlines()
    rewritten = open(os.path.join(directory, 'rewritten')).read().splitlines()

    def job(pair):
        original, new = pair
        before = check(original)[0]
        table = new[:-len('.pdf')] + '.table.pdf'
        both = [new, table] if os.path.exists(table) else [new]
        return original, before, [(v, *check(v)) for v in both]

    totals = {'clean': 0, 'clean-after': 0, 'other': 0, 'other-after': 0}
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        for original, before, after in pool.map(job,
                                                zip(originals, rewritten)):
            good = all(code == 0 for _, code, _ in after)
            kind = 'clean' if before == 0 else 'other'
            totals[kind] += 1
            totals[kind + '-after'] += good
            if not good:
                worst = next(a for a in after if a[1] != 0)
                print('%s %s: %s' % ('DIRTIED' if before == 0 else 'still',
                                     original, worst[2]))
    print('qpdf-clean originals %(clean)d, rewrites of them clean '
          '%(clean-after)d; other originals %(other)d, rewrites clean '
          '%(other-after)d' % totals)
    return 0 if totals['clean'] == totals['clean-after'] else 1


def read(directory, number, reader):
    with open(os.path.join(directory, '%d.%s.json' % (number, reader))) as f:
        found = json.load(f)
    # pdf.js names a layer by its object's number, which a rewrite changes.
    if reader == 'pdfjs' and 'layers' in found:
        found['layers'] = [group[1:] for group in found['layers']]
    return found


def pages(directory, expected_file):
    originals = open(os.path.join(directory, 'originals')).read().splitlines()
    with open(expected_file) as f:
        expected = set(l for l in f.read().splitlines()
                       if l and not l.startswith('#'))
    found = set()
    for reader in ('pdfium', 'pdfjs'):
        same = refused = differ = 0
        for number, path in enumerate(originals):
            a = read(os.path.join(directory, 'before'), number, reader)
            b = read(os.path.join(directory, 'after'), number, reader)
            if a.get('refused') or a.get('encrypted'):
                refused += 1
            elif a == b:
                same += 1
            else:
                differ += 1
                keys = sorted(k for k in set(a) | set(b)
                              if a.get(k) != b.get(k))
                found.add('%s %s: %s' % (reader, path.split('corpus/', 1)[-1],
                                         ' '.join(keys)))
        print('%s: %d files the same, %d differ, %d it would not open before'
              % (reader, same, differ, refused))
    for line in sorted(found - expected):
        print('NEW ' + line)
    for line in sorted(expected - found):
        print('GONE ' + line)
    return 0 if found == expected else 1


if __name__ == '__main__':
    if sys.argv[1] == 'qpdf':
        sys.exit(qpdf(sys.argv[2]))
    sys.exit(pages(sys.argv[2], sys.argv[3]))
