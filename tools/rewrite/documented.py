#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Write two files with article threads, output intents and additional
actions, so that merging and splitting them is compared whatever the sample
files hold.

usage: documented.py DIRECTORY
"""

import sys


def file(name, additional):
    catalog = ("<</Type /Catalog /Pages 2 0 R /Threads [7 0 R 11 0 R]"
               " /OutputIntents [14 0 R]%s>>" % (
                   " /AA <</WC <</S /JavaScript /JS (%s)>>>>" % name
                   if additional else ""))
    page = "<</Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /B [%s]>>"
    objects = [
        catalog,
        "<</Type /Pages /Kids [3 0 R 4 0 R 5 0 R 6 0 R] /Count 4>>",
        page % "8 0 R", page % "9 0 R 12 0 R", page % "10 0 R",
        page % "13 0 R",
        "<</F 8 0 R /I <</Title (%s, one)>>>>" % name,
        "<</T 7 0 R /N 9 0 R /V 10 0 R /P 3 0 R /R [0 0 1 1]>>",
        "<</T 7 0 R /N 10 0 R /V 8 0 R /P 4 0 R /R [0 0 2 2]>>",
        "<</T 7 0 R /N 8 0 R /V 9 0 R /P 5 0 R /R [0 0 3 3]>>",
        "<</F 12 0 R /I <</Title (%s, two)>>>>" % name,
        "<</T 11 0 R /N 13 0 R /V 13 0 R /P 4 0 R /R [0 0 4 4]>>",
        "<</T 11 0 R /N 12 0 R /V 12 0 R /P 6 0 R /R [0 0 5 5]>>",
        "<</Type /OutputIntent /S /GTS_PDFA1"
        " /OutputConditionIdentifier (%s)>>" % name,
    ]
    out, offsets = "%PDF-1.7\n", []
    for number, body in enumerate(objects, 1):
        offsets.append(len(out))
        out += "%d 0 obj\n%s\nendobj\n" % (number, body)
    at, size = len(out), len(objects) + 1
    out += "xref\n0 %d\n0000000000 65535 f \n" % size
    out += "".join("%010d 00000 n \n" % o for o in offsets)
    return (out + "trailer\n<</Size %d /Root 1 0 R>>\nstartxref\n%d\n%%%%EOF\n"
            % (size, at))


for name, additional in (("made1", False), ("made2", True)):
    with open("%s/%s.pdf" % (sys.argv[1], name), "w") as f:
        f.write(file(name, additional))
