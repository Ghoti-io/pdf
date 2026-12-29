#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Ask qpdf and PDFium what the filled forms hold.

Usage: check.py DIR EXPECTED.  Every field a reader tells differently must be
listed in EXPECTED: reader, file name, field name, and why.
"""
import ctypes
import json
import os
import subprocess
import sys

import pypdfium2
import pypdfium2.raw as raw

LIST = 6


def wanted(path):
    """Field name to (type, values)."""
    out = {}
    with open(path, encoding="ascii") as f:
        for line in f:
            parts = line.rstrip("\n").split("\t")
            # The last may be the export value of a button's state, which
            # neither of these two readers tells.
            text = [bytes.fromhex(p).decode("utf-8", "replace")
                    for p in parts[1:] if not p.startswith("=")]
            out[text[0]] = (int(parts[0]), text[1:])
    return out


def qpdf(path):
    run = subprocess.run(
        ["qpdf", "--json=2", "--json-key=acroform", path],
        capture_output=True, check=False)
    fields = json.loads(run.stdout)["acroform"]["fields"]

    def plain(value):
        if isinstance(value, list):
            return [plain(v)[0] for v in value]
        if not isinstance(value, str):
            return []
        if value.startswith("u:"):
            return [value[2:]]
        if value.startswith("/"):
            return [value[1:]]
        if value.startswith("b:"):
            return [bytes.fromhex(value[2:]).decode("latin-1")]
        return [value]

    return {f["fullname"]: plain(f["value"]) for f in fields}


def wide(call, *args):
    length = call(*args, None, 0)
    if length <= 2:
        return ""
    buffer = (ctypes.c_ushort * (length // 2))()
    call(*args, buffer, length)
    return bytes(buffer)[:length - 2].decode("utf-16-le", "replace")


def pdfium(path):
    doc = pypdfium2.PdfDocument(path)
    doc.init_forms()
    form = doc.formenv.raw
    out = {}
    for i in range(len(doc)):
        page = doc[i]
        for n in range(raw.FPDFPage_GetAnnotCount(page.raw)):
            annot = raw.FPDFPage_GetAnnot(page.raw, n)
            if raw.FPDFAnnot_GetSubtype(annot) == raw.FPDF_ANNOT_WIDGET:
                name = wide(raw.FPDFAnnot_GetFormFieldName, form, annot)
                value = wide(raw.FPDFAnnot_GetFormFieldValue, form, annot)
                checked = bool(raw.FPDFAnnot_IsChecked(form, annot))
                out.setdefault(name, []).append((value, checked))
            raw.FPDFPage_CloseAnnot(annot)
        page.close()
    doc.close()
    return out


def same(reader, kind, values, told):
    if reader == "qpdf":
        return told == values
    # PDFium tells one text for a widget; a button says whether it is on.
    if kind in (2, 3):
        return any(checked for _, checked in told)
    return all(value in values for value, _ in told)


def main():
    directory, expected_path = sys.argv[1], sys.argv[2]
    expected = {}
    with open(expected_path, encoding="utf-8") as f:
        for line in f:
            if line.startswith(("qpdf\t", "pdfium\t")):
                expected[tuple(line.rstrip("\n").split("\t")[:3])] = False
    counts = {"qpdf": [0, 0], "pdfium": [0, 0]}
    new = 0
    with open(os.path.join(directory, "files"), encoding="utf-8") as f:
        files = [line.rstrip("\n").split("\t", 1) for line in f]
    for number, source in files:
        stem = os.path.join(directory, number)
        fields = wanted(stem + ".tsv")
        for reader, read in (("qpdf", qpdf), ("pdfium", pdfium)):
            try:
                told = read(stem + ".pdf")
            except Exception as error:
                print("FAILED\t%s\t%s\t%s" % (reader, source, error))
                new += 1
                continue
            for name, (kind, values) in fields.items():
                if name not in told:
                    counts[reader][1] += 1
                    ok = False
                else:
                    ok = same(reader, kind, values, told[name])
                    counts[reader][0] += ok
                if ok:
                    continue
                key = (reader, os.path.basename(source), name)
                if key in expected:
                    expected[key] = True
                else:
                    new += 1
                    print("NEW\t%s\t%s\t%s\t%d\t%r\t%r" % (
                        key + (kind, values, told.get(name))))
    stale = [k for k, seen in expected.items() if not seen]
    for key in stale:
        print("GONE\t%s\t%s\t%s" % key)
    print("forms-check: %d forms; %s; %d unexpected, %d stale" % (
        len(files), ", ".join(
            "%s agrees on %d fields and does not list %d" % (r, a, m)
            for r, (a, m) in counts.items()), new, len(stale)))
    sys.exit(1 if new or stale or not files else 0)


if __name__ == "__main__":
    main()
