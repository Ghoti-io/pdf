#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""What PDFium says of the annotations added to each file of a list.

usage: pdfium.py OUTPUT-DIRECTORY LIST          (from the library's directory)
       pdfium.py --one FILE RESULT

Each file is read in a process of its own, so that one crash costs one file.
"""
import concurrent.futures, ctypes, json, os, subprocess, sys


def one(path, result):
    import pypdfium2 as pdfium
    import pypdfium2.raw as raw

    def string(annot, key):
        size = raw.FPDFAnnot_GetStringValue(annot, key, None, 0)
        buffer = ctypes.create_string_buffer(size + 2)
        raw.FPDFAnnot_GetStringValue(
            annot, key, ctypes.cast(buffer, ctypes.POINTER(raw.FPDF_WCHAR)),
            size)
        return buffer.raw[:max(size - 2, 0)].decode('utf-16-le', 'replace')

    doc = pdfium.PdfDocument(path)
    page = doc[0]
    found = []
    for i in range(raw.FPDFPage_GetAnnotCount(page)):
        annot = raw.FPDFPage_GetAnnot(page, i)
        if not annot:
            found.append(None)
            continue
        box = raw.FS_RECTF()
        raw.FPDFAnnot_GetRect(annot, box)
        found.append({
            'subtype': raw.FPDFAnnot_GetSubtype(annot),
            'rect': [box.left, box.bottom, box.right, box.top],
            'contents': string(annot, b'Contents').encode().hex(),
            'title': string(annot, b'T').encode().hex(),
        })
        raw.FPDFPage_CloseAnnot(annot)
    with open(result, 'w') as f:
        json.dump(found, f)


def main():
    if sys.argv[1] == '--one':
        one(sys.argv[2], sys.argv[3])
        return
    directory, listing = sys.argv[1:3]
    count = len(open(listing).read().splitlines())

    def run(number):
        path = os.path.join(directory, '%d.made.pdf' % number)
        result = os.path.join(directory, '%d.pdfium.json' % number)
        if not os.path.exists(path):
            return
        try:
            done = subprocess.run(
                [sys.executable, '-I', __file__, '--one', path, result],
                capture_output=True, timeout=30)
            failed = done.returncode != 0
        except subprocess.TimeoutExpired:
            failed = True
        if failed:
            with open(result, 'w') as f:
                json.dump(None, f)

    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        list(pool.map(run, range(count)))


main()
