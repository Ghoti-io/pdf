#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Hold what dump.c wrote against what PDFium and pdf.js say of the same files.

For each thing compared, a file counts as: agreeing with every other reader that
answered; agreeing with one of two; or agreeing with neither.  Files both others
refuse are left out.  Nothing here decides who is right: --show WHAT lists the
files where no other reader agrees, to be read against the specification.

usage: compare.py DUMP-DIRECTORY LIST [--self-test] [--show WHAT]
"""
import json, os, sys

PAGES = 500
WHAT = ('count', 'box', 'rotate', 'unit', 'labels', 'outline', 'named', 'layers')


def decoded(h):
    return bytes.fromhex(h).decode('utf-8', 'replace')


def plain(s):
    """A title as readers differ least on: without controls, ends trimmed."""
    return ''.join(c for c in s if c >= ' ').strip()


def near(a, b):
    return abs(a - b) <= 1e-3 * max(1, abs(a), abs(b))


def answer(reader, out, what):
    """What a reader says of one thing, or None when it does not say."""
    if out.get('refused'):
        return None
    if what == 'count':
        return out.get('count')
    if what in ('box', 'rotate', 'unit'):
        pages = out.get('page')
        if pages is None:
            return None
        index = {'box': 0, 'rotate': 1, 'unit': 2}[what]
        got = [p[index] if p else None for p in pages]
        return None if got and all(v is None for v in got) else got
    if what == 'labels':
        if 'count' not in out:
            return None
        labels = out.get('labels')
        n = min(out['count'], PAGES)
        numbers = [str(i + 1) for i in range(n)]
        if labels is None:
            return numbers
        got = [decoded(x) if x is not None else None for x in labels]
        # PDFium says nothing for a page no range labels.
        if reader == 'pdfium' and all(x == '' for x in got):
            return numbers
        return [plain(x) if x is not None else None for x in got]
    if what == 'outline':
        items = out.get('outline')
        if items is None:
            return None
        return [(level, plain(decoded(t)), page) for level, t, page in items]
    if what == 'named':
        named = out.get('named')
        if named is None:
            return None
        if reader == 'ours':
            return sorted({(decoded(t if t is not None else h), page)
                           for h, t, page, kind in named if kind and h},
                          key=repr)
        # PDFium gives no name for one that /Dests spells as a name.
        if reader == 'pdfium' and any(not h for h, _ in named):
            return None
        return sorted({(decoded(h), page) for h, page in named if h}, key=repr)
    layers = out.get('layers')
    if layers is None or reader == 'pdfium':
        return None
    return sorted((i, plain(decoded(n)), on) for i, n, on in layers)


def same(what, a, b):
    if what == 'box':
        return len(a) == len(b) and all(
            x is None or y is None or all(map(near, x, y)) for x, y in zip(a, b))
    if what == 'unit':
        return len(a) == len(b) and all(
            x is None or y is None or near(x, y) for x, y in zip(a, b))
    return a == b


def read(directory, number, reader):
    try:
        with open(os.path.join(directory, '%d.%s.json' % (number, reader))) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {'refused': True}


def compare(directory, paths):
    tally = {w: {'every': 0, 'one': 0, 'neither': [], 'encrypted': 0}
             for w in WHAT}
    refused = 0
    for number, path in enumerate(paths):
        ours = read(directory, number, 'ours')
        others = {r: read(directory, number, r) for r in ('pdfium', 'pdfjs')}
        if ours.get('refused'):
            refused += 1
            continue
        for what in WHAT:
            if ours.get('encrypted') and ours.get(
                    {'count': 'pages_error', 'box': 'pages_error',
                     'rotate': 'pages_error', 'unit': 'pages_error',
                     'labels': 'pages_error', 'outline': 'outline_error',
                     'named': 'named_error', 'layers': 'layers_error'}[what]
                    ) or (ours.get('encrypted') and what == 'labels'):
                tally[what]['encrypted'] += 1
                continue
            mine = answer('ours', ours, what)
            theirs = {r: answer(r, o, what) for r, o in others.items()}
            theirs = {r: v for r, v in theirs.items() if v is not None}
            if not theirs:
                continue
            if mine is None:
                tally[what]['neither'].append((path, 'we give no answer',
                                               ours, theirs))
                continue
            agree = [r for r, v in theirs.items() if same(what, mine, v)]
            if len(agree) == len(theirs):
                tally[what]['every'] += 1
            elif agree:
                tally[what]['one'] += 1
            else:
                tally[what]['neither'].append((path, mine, ours, theirs))
    return tally, refused


def brief(mine, theirs):
    if isinstance(mine, list) and isinstance(theirs, list):
        for i, (a, b) in enumerate(zip(mine, theirs)):
            if a != b:
                return 'item %d: %.70r / %.70r' % (i, a, b)
        return '%d items / %d' % (len(mine), len(theirs))
    return '%.70r / %.70r' % (mine, theirs)


def main():
    directory, listing = sys.argv[1:3]
    paths = open(listing).read().splitlines()
    tally, refused = compare(directory, paths)
    print('files %d, refused by us %d' % (len(paths), refused))
    print('%-8s %8s %8s %8s %9s' % ('', 'every', 'one', 'neither',
                                    'encrypted'))
    for what in WHAT:
        t = tally[what]
        print('%-8s %8d %8d %8d %9d' % (what, t['every'], t['one'],
                                        len(t['neither']), t['encrypted']))
    if '--show' in sys.argv:
        for what in sys.argv[sys.argv.index('--show') + 1].split(','):
            for path, mine, ours, theirs in tally[what]['neither']:
                print('%s %s %s' % (what, path.split('third_party/corpus/')[-1],
                      'repaired' if ours.get('repaired') else 'intact'))
                for reader, value in theirs.items():
                    print('    %s: %s' % (reader, brief(mine, value)))
    if '--self-test' in sys.argv:
        # One altered answer must be seen.
        for number in range(len(paths)):
            ours = read(directory, number, 'ours')
            if ours.get('outline'):
                value = answer('ours', ours, 'outline')
                altered = [(value[0][0], value[0][1] + 'x', value[0][2])]
                if same('outline', value, altered + value[1:]):
                    sys.exit('control: an altered title was not reported')
                print('control: an altered value is reported')
                return
        sys.exit('control: no outline to alter')


main()
