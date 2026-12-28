#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Hold what `make annot` wrote to what pdf.js and PDFium read.

usage: compare.py OUTPUT-DIRECTORY LIST [--expected FILE] [--self-test]

For each file: the annotations of its pages as this library and pdf.js read
them (pdf.js leaves some out, so each of its must be one of ours), and the
annotations added to the first page as this library, pdf.js and PDFium read
them back.  A difference not named in expected.txt fails, and so does a line
there that no longer differs.
"""

import argparse
import json
import os
import sys

# PDFium's numbers for the subtypes that are added.
SUBTYPES = {'Text': 1, 'Link': 2, 'FreeText': 3, 'Line': 4, 'Square': 5,
            'Circle': 6, 'Polygon': 7, 'PolyLine': 8, 'Highlight': 9,
            'Underline': 10, 'Squiggly': 11, 'StrikeOut': 12, 'Stamp': 13,
            'Caret': 14, 'Ink': 15, 'Popup': 16, 'FileAttachment': 17}


def decoded(h):
    return '' if h is None else bytes.fromhex(h).decode('utf-8', 'replace')


def plain(s):
    return ' '.join(''.join(c if c >= ' ' else ' ' for c in s).split())


def near(a, b):
    return (a is not None and b is not None and len(a) == len(b)
            and all(x is not None and abs(x - y) <= 1e-3 * max(1, abs(y))
                    for x, y in zip(a, b)))


def grown(theirs, box):
    by = box[0] - theirs[0]
    return by > -1e-3 and near(theirs, [box[0] - by, box[1] - by,
                                        box[2] + by, box[3] + by])


def rect_of(ours, theirs):
    """Whether pdf.js's rectangle is ours, or what pdf.js makes of ours where
    it draws the annotation itself: a note is an icon of 22 by 22 at the top
    left, a line's or ink's covers its points and width, a text markup's is what its quads cover
    (a squiggle's stops short of them in height)."""
    subtype = decoded(ours['subtype'])
    rect = ours['rect']
    if theirs is None:
        return rect == [0, 0, 0, 0]
    if near(theirs, rect):
        return True
    if subtype == 'Text':
        return near(theirs, [rect[0], rect[3] - 22, rect[0] + 22, rect[3]])
    points = (ours.get('line') or ours.get('vertices')
              or [x for stroke in ours.get('ink') or [] for x in stroke])
    if points:
        # A line, polygon or ink drawn by pdf.js takes the box of its points,
        # or the rectangle, grown by the same on every side.
        return any(grown(theirs, box) for box in (
            rect, [min(points[0::2]), min(points[1::2]),
                   max(points[0::2]), max(points[1::2])]))
    quads = ours.get('quads') or []
    if quads:
        box = [min(quads[0::2]), min(quads[1::2]),
               max(quads[0::2]), max(quads[1::2])]
        if subtype == 'Squiggly':
            return near(theirs[0::2], box[0::2])
        return near(theirs, box)
    return False


def held(ours, theirs, popups=True):
    """What differs between one of ours and one of another reader's."""
    words = []
    if decoded(ours['subtype']) != decoded(theirs['subtype']):
        words.append('subtype')
    if not near(theirs['rect'], ours['rect']):
        words.append('rect')
    for key in ('contents', 'title'):
        a = plain(decoded(ours[key]))
        b = plain(decoded(theirs[key]))
        if a != b:
            words.append(key)
    return words


def read(ours, theirs):
    """pdf.js against ours, page by page; matched by object number."""
    words = set()
    for mine, page in zip(ours or [], theirs or []):
        if mine is None or page is None:
            continue
        by_id = {'%dR' % a['ref']: a for a in mine if a and a['ref']}
        for note in page:
            a = by_id.get(note['id'].split('R')[0] + 'R')
            if a is None:
                continue
            if decoded(a['subtype']) != decoded(note['subtype']):
                words.add('subtype')
                continue
            if not rect_of(a, note['rect']):
                words.add('rect')
            # A popup and its parent show each other's texts.
            if decoded(a['subtype']) != 'Popup':
                for key in ('contents', 'title'):
                    if (note[key] is not None
                            and plain(decoded(a[key]))
                            != plain(decoded(note[key]))):
                        words.add(key)
    return sorted(words)


def made(ours, pdfjs, pdfium, unread=False):
    """The added ones, which are the last of the first page."""
    words = set()
    mine = [a for a in (ours or [[]])[0] if a
            and decoded(a['title']) == 'dump']
    if len(mine) != len(SUBTYPES):
        return ['ours:%d' % len(mine)]
    by_id = {'%dR' % a['ref']: a for a in mine}
    if pdfjs and pdfjs[0] is None and unread:
        pass
    elif pdfjs:
        seen = 0
        for note in pdfjs[0] or []:
            a = by_id.get(note['id'])
            if a is None:
                continue
            seen += 1
            if decoded(a['subtype']) == 'Popup':
                continue
            differ = set(held(a, note)) - {'rect'}
            if not rect_of(a, note['rect']):
                differ.add('rect')
            # pdf.js gives a link no title.
            if decoded(a['subtype']) == 'Link':
                differ -= {'title', 'contents'}
            words.update('pdfjs:' + w for w in differ)
            if decoded(a['subtype']) == 'Link' and (
                    decoded(note['url']) != decoded(a['uri'])):
                words.add('pdfjs:url')
            if decoded(a['subtype']) == 'FileAttachment' and (
                    decoded(note['file']) != decoded(a['file'])):
                words.add('pdfjs:file')
        if seen != len(mine):
            words.add('pdfjs:count:%d' % seen)
    else:
        words.add('pdfjs:refused')
    if pdfium:
        theirs = [t for t in pdfium if t and decoded(t['title']) == 'dump']
        if len(theirs) != len(mine):
            words.add('pdfium:count:%d' % len(theirs))
        for a, t in zip(mine, theirs):
            if SUBTYPES.get(decoded(a['subtype'])) != t['subtype']:
                words.add('pdfium:subtype')
            if not near(t['rect'], a['rect']):
                words.add('pdfium:rect')
            if plain(decoded(t['contents'])) != plain(decoded(a['contents'])):
                words.add('pdfium:contents')
    else:
        words.add('pdfium:refused')
    return sorted(words)


def self_test():
    a = {'ref': 4, 'subtype': '54657874', 'rect': [1, 2, 3, 4],
         'contents': '61', 'title': None, 'uri': None, 'file': None}
    b = dict(a, id='4R', url=None)
    assert read([[a]], [[b]]) == []
    assert read([[a]], [[dict(b, rect=[1, 2, 3, 5])]]) == ['rect']
    assert read([[a]], [[dict(b, contents='62')]]) == ['contents']
    assert read([[a]], [[dict(b, subtype='4c696e6b')]]) == ['subtype']
    assert made([[a]], [[b]], []) == ['ours:0']
    assert rect_of(a, [1, -18, 23, 4])
    assert not rect_of(a, [1, -17, 23, 4])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('directory')
    parser.add_argument('listing')
    parser.add_argument('--expected',
                        default=os.path.join(os.path.dirname(__file__),
                                             'expected.txt'))
    parser.add_argument('--self-test', action='store_true')
    args = parser.parse_args()
    if args.self_test:
        self_test()
    expected = {}
    if os.path.exists(args.expected):
        for line in open(args.expected, encoding='utf-8'):
            if line.strip() and not line.startswith('#'):
                name, words = line.rstrip('\n').rsplit(': ', 1)
                expected[name] = words.split()
    found = {}
    counts = dict.fromkeys(('files', 'annotated', 'annotations', 'made'), 0)
    with open(args.listing, encoding='utf-8') as listing:
        paths = listing.read().splitlines()
    for number, path in enumerate(paths):
        stem = os.path.join(args.directory, str(number))

        def load(name):
            if not os.path.exists(stem + name):
                return None
            with open(stem + name, encoding='utf-8') as f:
                return json.load(f)

        ours = load('.ours.json')
        theirs = load('.pdfjs.json')
        counts['files'] += 1
        total = sum(len(p) for p in ours.get('pages', []) if p)
        counts['annotated'] += bool(total)
        counts['annotations'] += total
        words = read(ours.get('pages'), theirs.get('pages'))
        if theirs.get('hung'):
            words.append('pdfjs:hung')
        elif 'made' in ours:
            counts['made'] += 1
            words += made(ours['made'], theirs.get('made'),
                          load('.pdfium.json'),
                          theirs.get('pages', [0])[:1] == [None])
        elif ours.get('add') not in (None, 'No error'):
            words.append('add:' + ours['add'].replace(' ', '_'))
        if words:
            found[path.split('third_party/corpus/', 1)[-1]] = words
    print(', '.join(f'{k} {v}' for k, v in counts.items()))
    failed = 0
    for name in sorted(set(found) | set(expected)):
        if found.get(name) != expected.get(name):
            failed += 1
            print('%s: %s (expected %s)' % (name,
                  ' '.join(found.get(name, ['-'])),
                  ' '.join(expected.get(name, ['-']))))
    print(f'{failed} unexpected, {len(expected)} expected')
    return 1 if failed else 0


sys.exit(main())
