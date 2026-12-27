#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.

"""Hold what `make meta` wrote to what pdf.js reads.

usage: compare.py OUTPUT-DIRECTORY LIST [--expected FILE] [--self-test]

For each file: the information dictionary, the attachments by name and the
document scripts as this library and pdf.js read them; the XMP as this library
reads it and as Python's XML parser reads the same packet (pdf.js takes no
property written as an attribute); and the sanitized copy, in which pdf.js must
find none of what was taken out.  A difference not named in
expected.txt fails, and so does a line there that no longer differs.
"""

import argparse
import json
import os
import re
import sys
import xml.etree.ElementTree as ET

FIELDS = ['Title', 'Author', 'Subject', 'Keywords', 'Creator', 'Producer',
          'CreationDate', 'ModDate', 'Trapped']
DATES = (6, 7)


def decoded(h):
    return None if h is None else bytes.fromhex(h).decode('utf-8', 'replace')


def plain(s):
    """A text as readers differ least on: controls and space runs are one
    space, ends trimmed, and nothing is the same as none."""
    if s is None:
        return None
    s = ' '.join(re.sub(r'[\x00-\x1f\x7f]', ' ', s).split())
    return s or None


def digits(s):
    """The digits of a date, ours ISO 8601 and theirs as written."""
    if s is None:
        return None
    s = re.sub(r'\.\d+', '', s.strip())
    # UTC, however it is spelled.
    s = re.sub(r"(Z(00'?(00)?'?)?|[+-]00(:?'?00)?'?)$", '', s)
    s = s[2:] if s.startswith('D:') else s
    return re.sub(r'\D', '', s) or None


RDF = '{http://www.w3.org/1999/02/22-rdf-syntax-ns#}'
XML_LANG = '{http://www.w3.org/XML/1998/namespace}lang'
DC = '{http://purl.org/dc/elements/1.1/}'
XAP = '{http://ns.adobe.com/xap/1.0/}'
PDF = '{http://ns.adobe.com/pdf/1.3/}'
PROPERTIES = [DC + 'title', DC + 'creator', DC + 'description',
              PDF + 'Keywords', XAP + 'CreatorTool', PDF + 'Producer',
              XAP + 'CreateDate', XAP + 'ModifyDate', PDF + 'Trapped']


def value_of(element):
    """The text of a property written as an element."""
    holder = next(iter(element), None)
    if holder is not None and holder.tag in (RDF + 'Alt', RDF + 'Seq',
                                             RDF + 'Bag'):
        items = holder.findall(RDF + 'li')
        if holder.tag == RDF + 'Alt':
            chosen = [i for i in items if i.get(XML_LANG) == 'x-default']
            items = (chosen or items)[:1]
        if not items:
            return None
        return ', '.join(''.join(i.itertext()) for i in items)
    return ''.join(element.itertext())


def xmp_of(packet):
    """The fields of an XMP packet, or None when it is not XML."""
    try:
        root = ET.fromstring(packet)
    except (ET.ParseError, ValueError, LookupError):
        return None
    out = [None] * len(FIELDS)
    for rdf in root.iter(RDF + 'RDF'):
        for description in rdf.findall(RDF + 'Description'):
            for f, name in enumerate(PROPERTIES):
                if out[f] is not None:
                    continue
                if name in description.attrib:
                    out[f] = description.attrib[name]
                elif description.find(name) is not None:
                    out[f] = value_of(description.find(name))
        break
    return [None if v is None else v.encode('utf-8').hex() for v in out]


def records(ours, theirs, name):
    """The fields of one record that the two read differently."""
    a = ours.get(name)
    b = theirs.get(name)
    if a is None:
        return []  # An encrypted file, of which nothing is read.
    if b is None:
        return [] if all(v is None for v in a) else [name]
    out = []
    for f, field in enumerate(FIELDS):
        x, y = plain(decoded(a[f])), plain(decoded(b[f]))
        if f in DATES:
            x, y = digits(x), digits(y)
        if x != y:
            out.append(f'{name}.{field}')
    return out


def differences(ours, theirs):
    """What is read differently, as words."""
    if ours.get('result') != 'No error' or 'error' in theirs:
        return []
    out = records(ours, theirs, 'info')
    if ours.get('xmp_result') == 'No error' and theirs.get('xmp'):
        out += records(ours, theirs, 'xmp')
    if 'files' in ours:
        mine = sorted((decoded(key) or '', size)
                      for source, key, _, size in ours['files'] if source == 0)
        peers = sorted((decoded(key) or '', size)
                       for key, _, size in theirs.get('files', []))
        if [k for k, _ in mine] != [k for k, _ in peers]:
            out.append('files')
        elif any(y is not None and x != y
                 for (_, x), (_, y) in zip(mine, peers)):
            out.append('file-bytes')
    if 'actions' in ours:
        # Document scripts: those of the name tree, by their text.
        mine = {plain(decoded(t)) for kind, trigger, _, t in ours['actions']
                if kind == 0 and trigger == 1}
        peers = {plain(decoded(s)) for _, s in theirs.get('scripts', [])}
        if not mine - {None} <= peers:
            out.append('scripts')
    return out


def left_over(ours, theirs):
    """What is wrong with the sanitized copy, as words."""
    if ours.get('result') != 'No error' or 'sanitize' not in ours:
        return []
    if ours['sanitize'] != 'No error' or ours.get('reload') != 'No error':
        return ['not-written']
    out = []
    if ours.get('counted') != 'No error' or ours.get('left'):
        out.append('ours-left')
    clean = theirs.get('clean', {})
    if 'error' in clean:
        return out + ([] if 'error' in theirs else ['unreadable'])
    if clean.get('info'):
        out.append('info')
    for what in ('xmp', 'files', 'scripts', 'xfa'):
        if clean.get(what):
            out.append(what)
    out += [kind.replace(' ', '-') for kind in clean.get('kinds', [])]
    if 'count' in theirs and clean.get('count') != theirs['count']:
        out.append('page-count')
    return out


def self_test():
    """Each check, shown a difference."""
    text = 'hi'.encode().hex()
    none = [None] * len(FIELDS)
    title = [text] + none[1:]
    ours = {'result': 'No error', 'info': title, 'xmp': none,
            'xmp_result': 'No error', 'files': [[0, text, text, 2]],
            'actions': [[0, 1, None, text]], 'sanitize': 'No error',
            'reload': 'No error', 'counted': 'No error', 'left': 0}
    packet = ('<x:xmpmeta xmlns:x="adobe:ns:meta/"><r:RDF xmlns:r='
              '"http://www.w3.org/1999/02/22-rdf-syntax-ns#"><r:Description '
              'xmlns:p="http://ns.adobe.com/pdf/1.3/" p:Producer="hi"/>'
              '<r:Description xmlns:d="http://purl.org/dc/elements/1.1/">'
              '<d:title><r:Alt><r:li xml:lang="de">no</r:li>'
              '<r:li xml:lang="x-default">hi</r:li></r:Alt></d:title>'
              '</r:Description></r:RDF></x:xmpmeta>')
    read = xmp_of(packet)
    assert read[0] == read[5] == text and read.count(None) == 7, read
    assert xmp_of('<x') is None
    theirs = {'info': title, 'xmp': none, 'files': [[text, text, 2]],
              'scripts': [['x', text]], 'count': 1,
              'clean': {'count': 1, 'info': [], 'kinds': []}}
    assert not differences(ours, theirs), differences(ours, theirs)
    assert not left_over(ours, theirs), left_over(ours, theirs)
    for key, value, word in (('info', none, 'info.Title'),
                             ('xmp', title, 'xmp.Title'), ('files', [], 'files'),
                             ('files', [[text, text, 3]], 'file-bytes'),
                             ('scripts', [], 'scripts')):
        got = differences(ours, dict(theirs, **{key: value}))
        assert got == [word], (key, got)
    for key, value, word in (('info', ['Title'], 'info'), ('xmp', True, 'xmp'),
                             ('files', 1, 'files'), ('scripts', 1, 'scripts'),
                             ('xfa', True, 'xfa'), ('kinds', ['url'], 'url'),
                             ('count', 2, 'page-count')):
        clean = dict(theirs['clean'], **{key: value})
        got = left_over(ours, dict(theirs, clean=clean))
        assert got == [word], (key, got)
    assert left_over(dict(ours, left=1), theirs) == ['ours-left']
    assert digits('2026-01-02T03:04:05.5Z') == digits("D:20260102030405Z00'00'")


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
    counts = dict.fromkeys(('files', 'compared', 'disagree', 'attachments',
                            'scripted', 'sanitized'), 0)
    with open(args.listing, encoding='utf-8') as listing:
        paths = listing.read().splitlines()
    for number, path in enumerate(paths):
        stem = os.path.join(args.directory, str(number))
        with open(stem + '.ours.json', encoding='utf-8') as f:
            ours = json.load(f)
        with open(stem + '.pdfjs.json', encoding='utf-8') as f:
            theirs = json.load(f)
        theirs['xmp'] = None
        if os.path.exists(stem + '.xmp'):
            with open(stem + '.xmp', 'rb') as f:
                theirs['xmp'] = xmp_of(f.read())
        counts['files'] += 1
        counts['compared'] += (ours.get('result') == 'No error'
                               and 'info' in ours and 'error' not in theirs)
        counts['disagree'] += bool(ours.get('differ'))
        counts['attachments'] += bool(ours.get('files'))
        counts['scripted'] += bool(ours.get('actions'))
        counts['sanitized'] += ours.get('reload') == 'No error'
        words = differences(ours, theirs) + [
            'clean:' + w for w in left_over(ours, theirs)]
        if words:
            found[path.split('third_party/corpus/', 1)[-1]] = words
    print(', '.join(f'{k} {v}' for k, v in counts.items()))
    failed = 0
    for name in sorted(set(found) | set(expected)):
        if found.get(name) != expected.get(name):
            failed += 1
            print(f'{name}: {" ".join(found.get(name, ["(agrees)"]))}')
    print(f'{failed} unexpected, {len(expected)} expected')
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
