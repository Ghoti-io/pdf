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


def wide(call, *arguments):
    """What a PDFium function writes into a buffer of UTF-16."""
    import pypdfium2.raw as raw
    import ctypes
    size = call(*arguments, None, 0)
    if size <= 2:
        return ''
    buffer = ctypes.create_string_buffer(size)
    kind = raw.FPDF_WCHAR if call.argtypes[-2] != ctypes.c_void_p else None
    call(*arguments, ctypes.cast(buffer, ctypes.POINTER(kind)) if kind
         else buffer, size)
    return buffer.raw[:size - 2].decode('utf-16-le', 'replace')


def annotations(doc, page):
    """The field each widget of a page belongs to, and where each link goes."""
    import pypdfium2.raw as raw
    names, targets = [], []
    for i in range(min(raw.FPDFPage_GetAnnotCount(page), ENTRIES)):
        annot = raw.FPDFPage_GetAnnot(page, i)
        if not annot:
            continue
        subtype = raw.FPDFAnnot_GetSubtype(annot)
        if subtype == raw.FPDF_ANNOT_WIDGET and doc.formenv:
            names.append(text(wide(raw.FPDFAnnot_GetFormFieldName,
                                   doc.formenv, annot)))
        elif subtype == raw.FPDF_ANNOT_LINK:
            link = raw.FPDFAnnot_GetLink(annot)
            target = None
            if link:
                dest = raw.FPDFLink_GetDest(doc, link)
                if not dest:
                    action = raw.FPDFLink_GetAction(link)
                    if action and raw.FPDFAction_GetType(action) == 1:
                        dest = raw.FPDFAction_GetDest(doc, action)
                if dest:
                    target = raw.FPDFDest_GetDestPageIndex(doc, dest)
            targets.append(target if target is None or target >= 0 else None)
        raw.FPDFPage_CloseAnnot(annot)
    return names, targets


def structure(page):
    """The structure elements with content on a page, by their types."""
    import pypdfium2.raw as raw
    tree = raw.FPDF_StructTree_GetForPage(page)
    if not tree:
        return []
    budget = [ENTRIES]

    def walk(element, depth):
        budget[0] -= 1
        children = []
        for i in range(max(raw.FPDF_StructElement_CountChildren(element), 0)):
            child = raw.FPDF_StructElement_GetChildAtIndex(element, i)
            if child and budget[0] > 0 and depth < 100:
                children.append(walk(child, depth + 1))
        return [text(wide(raw.FPDF_StructElement_GetType, element)), children]

    found = []
    for i in range(max(raw.FPDF_StructTree_CountChildren(tree), 0)):
        child = raw.FPDF_StructTree_GetChildAtIndex(tree, i)
        if child and budget[0] > 0:
            found.append(walk(child, 0))
    raw.FPDF_StructTree_Close(tree)
    return found


def one(path, result):
    import pypdfium2 as pdfium
    import pypdfium2.raw as raw
    import ctypes
    out = {}
    doc = pdfium.PdfDocument(path)
    count = len(doc)
    out['count'] = count
    doc.init_forms()
    pages, labels = [], []
    widgets, links, tags = [], [], []
    for i in range(min(count, PAGES)):
        try:
            page = doc[i]
            pages.append([list(page.get_bbox()), page.get_rotation() % 360, None])
            names, targets = annotations(doc, page)
            widgets.append(names)
            links.append(targets)
            tags.append(structure(page))
            page.close()
        except Exception:
            pages.append(None)
            widgets.append(None)
            links.append(None)
            tags.append(None)
        labels.append(text(doc.get_page_label(i)))
    out['page'], out['labels'] = pages, labels
    out['widgets'], out['links'], out['tags'] = widgets, links, tags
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
    out['title'] = text(doc.get_metadata_value('Title'))
    scripts = []
    for i in range(min(max(raw.FPDFDoc_GetJavaScriptActionCount(doc), 0),
                       ENTRIES)):
        action = raw.FPDFDoc_GetJavaScriptAction(doc, i)
        if not action:
            continue
        size = raw.FPDFJavaScriptAction_GetName(action, None, 0)
        buffer = ctypes.create_string_buffer(size + 2)
        raw.FPDFJavaScriptAction_GetName(
            action, ctypes.cast(buffer, ctypes.POINTER(raw.FPDF_WCHAR)), size)
        name = buffer.raw[:max(size - 2, 0)].decode('utf-16-le', 'replace')
        scripts.append(text(name))
        raw.FPDFDoc_CloseJavaScriptAction(action)
    out['scripts'] = scripts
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
