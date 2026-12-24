#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""What PDFium says of each file of a list, in the shape dump.c writes.

usage: pdfium.py OUTPUT-DIRECTORY LIST          (from the library's directory)
       pdfium.py --one FILE RESULT

Each file is read in a process of its own, so that one crash costs one file.
"""
import concurrent.futures, json, os, subprocess, sys

PAGES, ENTRIES = 500, 3000


def text(s):
    return s.encode('utf-8', 'replace').hex()


def one(path, result):
    import pypdfium2 as pdfium
    import pypdfium2.raw as raw
    import ctypes
    out = {}
    doc = pdfium.PdfDocument(path)
    count = len(doc)
    out['count'] = count
    pages, labels = [], []
    for i in range(min(count, PAGES)):
        try:
            page = doc[i]
            pages.append([list(page.get_bbox()), page.get_rotation() % 360, None])
            page.close()
        except Exception:
            pages.append(None)
        labels.append(text(doc.get_page_label(i)))
    out['page'], out['labels'] = pages, labels
    doc.init_forms()
    outline = []
    for item in doc.get_toc(max_depth=200):
        if len(outline) >= ENTRIES:
            break
        dest = item.get_dest()
        index = dest.get_index() if dest else None
        outline.append([item.level, text(item.get_title()), index])
    out['outline'] = outline
    named = []
    for i in range(min(raw.FPDF_CountNamedDests(doc), ENTRIES)):
        size = ctypes.c_long(0)
        raw.FPDF_GetNamedDest(doc, i, None, ctypes.byref(size))
        if size.value <= 0:
            continue
        buffer = ctypes.create_string_buffer(size.value)
        dest = raw.FPDF_GetNamedDest(doc, i, buffer, ctypes.byref(size))
        if not dest:
            continue
        index = raw.FPDFDest_GetDestPageIndex(doc, dest)
        name = buffer.raw[:size.value - 2].decode('utf-16-le', 'replace')
        named.append([text(name), index if index >= 0 else None])
    out['named'] = named
    with open(result, 'w') as f:
        json.dump(out, f)


def main():
    if sys.argv[1] == '--one':
        one(sys.argv[2], sys.argv[3])
        return
    directory, listing = sys.argv[1:3]
    paths = open(listing).read().splitlines()

    def run(job):
        number, path = job
        result = os.path.join(directory, '%d.pdfium.json' % number)
        try:
            done = subprocess.run(
                [sys.executable, '-I', __file__, '--one', path, result],
                capture_output=True, timeout=30)
            failed = done.returncode != 0
        except subprocess.TimeoutExpired:
            failed = True
        if failed:
            with open(result, 'w') as f:
                json.dump({'refused': True}, f)

    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        list(pool.map(run, enumerate(paths)))


main()
