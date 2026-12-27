#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Ask other readers about the rewrites `check` left.

usage: compare.py qpdf DIRECTORY
       compare.py pages DIRECTORY EXPECTED
       compare.py assembled DIRECTORY EXPECTED

`qpdf`: `qpdf --check` must be clean on every rewrite of a file it is clean on.
`pages`: what PDFium and pdf.js read of each original (written by
tools/pages/pdfium.py and pdfjs.mjs into `before` and `after`) must be what
they read of its rewrite, but for the differences listed in EXPECTED.
`assembled`: of the files `assemble` made, qpdf must find no fault in one made
of files it finds none in, and PDFium and pdf.js must read of it what they
read of the parts it is made of, but for the differences listed in EXPECTED.
"""

import concurrent.futures
import json
import os
import re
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


def plain(name):
    """A field's name without what a merge adds to its first part."""
    s = bytes.fromhex(name).decode('utf-8', 'replace')
    head, dot, tail = s.partition('.')
    return re.sub(r'(_\d+)+$', '', head) + dot + tail


def part_of(found, first, count):
    """What a reader should say of these pages of a file it read."""
    def moved(target):
        if target is None or not first <= target < first + count:
            return None
        return target - first

    out = {}
    out['page'] = found['page'][first:first + count]
    out['widgets'] = [w and [plain(n) for n in w]
                      for w in found['widgets'][first:first + count]]
    out['links'] = [l and [moved(t) for t in l]
                    for l in found['links'][first:first + count]]
    out['tags'] = found['tags'][first:first + count]
    labels = found.get('labels') or []
    out['labels'] = [labels[i] if i < len(labels) else ''
                     for i in range(first, first + count)]
    return out


def document(parts, after):
    """The keys of what belongs to a document as a whole that differ.

    The first part's stands, and the second's fills what the first has not.
    """
    keys = []
    found = [f for f, _, _, _ in parts]
    for key in ('title', 'xmp'):
        first = next((f[key] for f in found if f.get(key)), None)
        # A first part may have information that says nothing here.
        allowed = {first} if found[0].get(key) else {
            first, None, ''}
        if key in after and after[key] not in allowed:
            keys.append(key)
    if 'viewer' in after:
        wanted = {}
        for f in reversed(found):
            wanted.update(f.get('viewer', {}))
        wanted.pop('PrintPageRange', None)
        got = dict(after['viewer'])
        got.pop('PrintPageRange', None)
        if got != wanted:
            keys.append('viewer')
    offset = 0
    for f, first, count, pages in parts:
        at = f.get('open')
        if at is not None and first <= at < first + count:
            if after.get('open') != at - first + offset:
                keys.append('open')
            break
        offset += count
    whole = all(count == pages for _, _, count, pages in parts)
    if whole and 'scripts' in after:
        if len(after['scripts']) != sum(len(f.get('scripts', []))
                                        for f in found):
            keys.append('scripts')
    return keys


def differences(parts, after):
    """The keys in which a reader differs from what the parts make."""
    keys = []
    expected = {k: [] for k in ('page', 'widgets', 'links', 'tags', 'labels')}
    outline, numbers, whole, offset = [], [], True, 0
    for found, first, count, pages in parts:
        part = part_of(found, first, count)
        part['links'] = [l and [None if t is None else t + offset for t in l]
                         for l in part['links']]
        for k in expected:
            expected[k] += part[k]
        numbers += [str(i + 1).encode().hex()
                    for i in range(first, first + count)]
        whole = whole and count == pages
        outline += [[level, title, None if at is None else at + offset]
                    for level, title, at in found['outline']]
        offset += count
    if after['count'] != offset:
        keys.append('count')
    got = dict(after)
    got['widgets'] = [w and [plain(n) for n in w] for w in got['widgets']]
    labels = got.get('labels') or [''] * len(expected['page'])
    # A page its file did not label may get its number there.
    if any(a != b and not (a == '' and b == number)
           for a, b, number in zip(expected['labels'], labels, numbers)):
        keys.append('labels')
    for k in ('page', 'widgets', 'links', 'tags'):
        if got[k] != expected[k][:len(got[k])]:
            keys.append(k)
    if whole and got['outline'] != outline:
        keys.append('outline')
    named = sum(len(f['named']) for f, _, count, pages in parts)
    if whole and len(got['named']) != named:
        keys.append('named')
    return keys + document(parts, after)


def assembled(directory, expected_file):
    originals = open(os.path.join(directory, 'originals')).read().splitlines()
    plan = [l.split('\t') for l in
            open(os.path.join(directory, 'plan')).read().splitlines()]
    with open(expected_file) as f:
        expected = set(l for l in f.read().splitlines()
                       if l and not l.startswith('#'))
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        clean = [code == 0 for code, _ in pool.map(check, originals)]
        made = list(pool.map(check, [row[0] for row in plan]))

    def slices(row):
        return [tuple(int(v) for v in s.split(':')) for s in row[1:]]

    def label(row):
        names = [originals[s[0]].split('corpus/', 1)[-1] for s in slices(row)]
        return ('merge %s + %s' % tuple(names) if len(names) == 2
                else 'split %s' % names[0])

    bad = 0
    total = 0
    for row, (code, first) in zip(plan, made):
        if all(clean[s[0]] for s in slices(row)):
            total += 1
            if code != 0:
                bad += 1
                print('DIRTIED %s: %s' % (label(row), first))
    print('results of qpdf-clean files %d, clean %d' % (total, total - bad))
    found = set()
    for reader in ('pdfium', 'pdfjs'):
        same = skipped = differ = 0
        for number, row in enumerate(plan):
            parts = [(read(os.path.join(directory, 'before'), s[0], reader),
                      s[1], s[2], s[3]) for s in slices(row)]
            if any(p[0].get('refused') or p[0].get('count') != p[3]
                   for p in parts):
                skipped += 1
                continue
            after = read(os.path.join(directory, 'after'), number, reader)
            keys = (['refused'] if after.get('refused')
                    else differences(parts, after))
            if keys:
                differ += 1
                found.add('%s %s: %s' % (reader, label(row), ' '.join(keys)))
            else:
                same += 1
        print('%s: %d as their parts, %d differ, %d with a part it would not'
              ' open' % (reader, same, differ, skipped))
    for line in sorted(found - expected):
        print('NEW ' + line)
    for line in sorted(expected - found):
        print('GONE ' + line)
    return 0 if not bad and found == expected else 1


if __name__ == '__main__':
    if sys.argv[1] == 'qpdf':
        sys.exit(qpdf(sys.argv[2]))
    if sys.argv[1] == 'assembled':
        sys.exit(assembled(sys.argv[2], sys.argv[3]))
    sys.exit(pages(sys.argv[2], sys.argv[3]))
