# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Make the encrypted test files of tests/data/crypt with qpdf.

Run in the peers oracle image from the repository's root:

    python3 -I tools/crypt/make_vectors.py tests/data/crypt

The files are one small document of ours, encrypted by qpdf in each revision of
the standard security handler.  Salts are random, so a second run gives other
bytes that say the same.

One file is not made here: r6-long-hash.pdf is plain.pdf under
`--encrypt "user pw" "owner pw" 256`, chosen from many such runs because one of
its password hashes ends a round later than a test one off in the rule that
ends the rounds would end it.  Salts decide that, so keep the file.
"""

import pathlib
import subprocess
import sys
import tempfile
import zlib

USER = "user pw"
OWNER = "owner pw"


def stream(dictionary, data):
    return b"<<%s /Length %d>>\nstream\n%s\nendstream" % (
        dictionary, len(data), data)


def plain():
    content = b"BT /F1 12 Tf 72 720 Td (The secret text.) Tj ET\n" * 8
    xmp = (b"<x:xmpmeta xmlns:x='adobe:ns:meta/'><rdf:RDF xmlns:rdf="
           b"'http://www.w3.org/1999/02/22-rdf-syntax-ns#'><rdf:Description "
           b"xmlns:dc='http://purl.org/dc/elements/1.1/'><dc:format>"
           b"application/pdf</dc:format></rdf:Description></rdf:RDF>"
           b"</x:xmpmeta>")
    attached = b"The attached bytes.\n" * 4
    objects = [
        b"<</Type /Catalog /Pages 2 0 R /Metadata 5 0 R"
        b" /Names <</EmbeddedFiles <</Names [(note.txt) 6 0 R]>>>>>>",
        b"<</Type /Pages /Kids [3 0 R] /Count 1>>",
        b"<</Type /Page /Parent 2 0 R /MediaBox [0 0 612 792]"
        b" /Contents 4 0 R /Resources <<>>>>",
        stream(b"/Filter /FlateDecode", zlib.compress(content, 9)),
        stream(b"/Type /Metadata /Subtype /XML", xmp),
        b"<</Type /Filespec /F (note.txt) /UF (note.txt)"
        b" /EF <</F 7 0 R>>>>",
        stream(b"/Type /EmbeddedFile", attached),
        b"<</Title (A title) /Author <FEFF00E9006D00690065> >>",
    ]
    out = b"%PDF-1.7\n"
    offsets = []
    for number, body in enumerate(objects, 1):
        offsets.append(len(out))
        out += b"%d 0 obj\n%s\nendobj\n" % (number, body)
    at = len(out)
    out += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objects) + 1)
    for offset in offsets:
        out += b"%010d 00000 n \n" % offset
    out += (b"trailer\n<</Size %d /Root 1 0 R /Info 8 0 R"
            b" /ID [<00112233445566778899AABBCCDDEEFF>"
            b"<00112233445566778899AABBCCDDEEFF>]>>\n"
            b"startxref\n%d\n%%%%EOF\n" % (len(objects) + 1, at))
    return out


# name: user password, owner password, key bits, encryption options
VECTORS = {
    "r2-40": (USER, OWNER, 40, []),
    "r3-128": (USER, OWNER, 128, ["--use-aes=n"]),
    "r4-rc4": (USER, OWNER, 128, ["--use-aes=n", "--force-V4"]),
    "r4-aes": (USER, OWNER, 128, ["--use-aes=y"]),
    "r4-clear-metadata": (USER, OWNER, 128,
                          ["--use-aes=y", "--cleartext-metadata"]),
    "r5": (USER, OWNER, 256, ["--force-R5"]),
    "r6": (USER, OWNER, 256, []),
    "r6-clear-metadata": (USER, OWNER, 256, ["--cleartext-metadata"]),
    "r6-empty-user": ("", OWNER, 256, ["--print=none"]),
    "r3-accented": ("caf\u00e9", OWNER, 128, ["--use-aes=n"]),
    "r6-accented": ("caf\u00e9", OWNER, 256, []),
}


def main():
    out = pathlib.Path(sys.argv[1])
    with tempfile.TemporaryDirectory() as scratch:
        source = pathlib.Path(scratch) / "plain.pdf"
        source.write_bytes(plain())
        (out / "plain.pdf").write_bytes(plain())
        for name, (user, owner, bits, options) in VECTORS.items():
            objects = "disable" if name == "r3-128" else "generate"
            subprocess.run(
                ["qpdf", "--allow-weak-crypto", "--static-id",
                 "--object-streams=" + objects, "--encrypt", user, owner,
                 str(bits), *options, "--", str(source),
                 str(out / (name + ".pdf"))],
                check=True)


main()
