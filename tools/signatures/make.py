#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Make the signed files of tests/data/signatures with other implementations.

pyHanko signs the forms it writes; the two old forms it does not write are
assembled here and signed with openssl.  The keys are made afresh each run and
thrown away: only the signed files are kept.  Run in the oracle image:

    python3 -I tools/signatures/make.py tests/data/signatures
"""
import hashlib
import io
import pathlib
import subprocess
import sys
import tempfile

from pyhanko.pdf_utils.incremental_writer import IncrementalPdfFileWriter
from pyhanko.sign import fields, signers
from pyhanko.sign.fields import SigSeedSubFilter

ROOM = 8192  # Characters of hexadecimal kept for /Contents.


def pdf(objects):
    out = bytearray(b"%PDF-1.7\n")
    at = []
    for number, body in enumerate(objects, 1):
        at.append(len(out))
        out += b"%d 0 obj\n%s\nendobj\n" % (number, body)
    table = len(out)
    out += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objects) + 1)
    for offset in at:
        out += b"%010d 00000 n \n" % offset
    out += (b"trailer\n<</Size %d /Root 1 0 R /ID [<00><00>]>>\n"
            b"startxref\n%d\n%%%%EOF\n" % (len(objects) + 1, table))
    return bytes(out)


BLANK = [b"<</Type /Catalog /Pages 2 0 R>>",
         b"<</Type /Pages /Kids [3 0 R] /Count 1>>",
         b"<</Type /Page /Parent 2 0 R /MediaBox [0 0 200 100]>>"]


def run(*command):
    subprocess.run([str(c) for c in command], check=True, capture_output=True)


def key(work, name, kind):
    options = (["-newkey", "rsa:2048"] if kind == "rsa" else
               ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256"])
    run("openssl", "req", "-x509", *options, "-nodes", "-days", "36500",
        "-subj", "/CN=Ghoti test %s" % name,
        "-addext", "keyUsage=digitalSignature,nonRepudiation",
        "-keyout", work / (name + ".key"), "-out", work / (name + ".pem"))
    return work / (name + ".key"), work / (name + ".pem")


def sign(data, keys, field, **metadata):
    signer = signers.SimpleSigner.load(str(keys[0]), str(keys[1]))
    out = io.BytesIO()
    signers.sign_pdf(
        IncrementalPdfFileWriter(io.BytesIO(data), strict=False),
        signers.PdfSignatureMetadata(field_name=field, **metadata),
        signer=signer, output=out)
    return out.getvalue()


def old_form(subfilter, extra, make):
    """A file with one signature of a form pyHanko does not write."""
    value = (b"<</Type /Sig /Filter /Adobe.PPKLite /SubFilter /%s %s "
             b"/ByteRange [0 AAAAAAAAAA BBBBBBBBBB CCCCCCCCCC] /Contents <%s>>>"
             % (subfilter, extra, b"0" * ROOM))
    data = pdf([b"<</Type /Catalog /Pages 2 0 R /AcroForm <</Fields [4 0 R] "
                b"/SigFlags 3>>>>"] + BLANK[1:] +
               [b"<</FT /Sig /T (Old) /V 5 0 R>>", value])
    start = data.index(b"/Contents <") + len(b"/Contents ")
    end = start + ROOM + 2
    for mark, number in ((b"AAAAAAAAAA", start), (b"BBBBBBBBBB", end),
                         (b"CCCCCCCCCC", len(data) - end)):
        data = data.replace(mark, b"%-10d" % number)
    made = make(data[:start] + data[end:]).hex().encode()
    assert len(made) <= ROOM
    return data[:start + 1] + made.ljust(ROOM, b"0") + data[end - 1:]


def main():
    out = pathlib.Path(sys.argv[1])
    with tempfile.TemporaryDirectory() as scratch:
        work = pathlib.Path(scratch)
        rsa = key(work, "rsa", "rsa")
        ec = key(work, "ec", "ec")
        blank = pdf(BLANK)
        one = sign(blank, rsa, "First", md_algorithm="sha256",
                   reason="Because", location="Here", name="A Signer")
        (out / "pkcs7-rsa.pdf").write_bytes(one)
        certified = sign(
            blank, ec, "Certify", md_algorithm="sha384",
            subfilter=SigSeedSubFilter.PADES, certify=True,
            docmdp_permissions=fields.MDPPerm.FILL_FORMS)
        (out / "cades-ecdsa-certified.pdf").write_bytes(certified)
        (out / "two-signatures.pdf").write_bytes(
            sign(one, ec, "Second", md_algorithm="sha256",
                 subfilter=SigSeedSubFilter.PADES))

        def cms_sha1(covered):
            (work / "digest").write_bytes(hashlib.sha1(covered).digest())
            run("openssl", "cms", "-sign", "-binary", "-nodetach", "-md",
                "sha1", "-in", work / "digest", "-signer", rsa[1], "-inkey",
                rsa[0], "-outform", "DER", "-out", work / "cms")
            return (work / "cms").read_bytes()

        def two_signers(covered):
            (work / "covered").write_bytes(covered)
            run("openssl", "cms", "-sign", "-binary", "-md", "sha256", "-in",
                work / "covered", "-signer", rsa[1], "-inkey", rsa[0],
                "-signer", ec[1], "-inkey", ec[0], "-outform", "DER", "-out",
                work / "cms")
            return (work / "cms").read_bytes()

        (out / "two-signers.pdf").write_bytes(
            old_form(b"adbe.pkcs7.detached", b"", two_signers))

        (out / "pkcs7-sha1.pdf").write_bytes(
            old_form(b"adbe.pkcs7.sha1", b"", cms_sha1))

        run("openssl", "x509", "-in", rsa[1], "-outform", "DER", "-out",
            work / "cert.der")

        def raw_sha1(covered):
            (work / "covered").write_bytes(covered)
            run("openssl", "dgst", "-sha1", "-sign", rsa[0], "-out",
                work / "raw", work / "covered")
            raw = (work / "raw").read_bytes()
            return b"\x04\x82" + len(raw).to_bytes(2, "big") + raw

        certificate = b"/Cert <%s>" % (work / "cert.der").read_bytes().hex().encode()
        (out / "x509-rsa-sha1.pdf").write_bytes(
            old_form(b"adbe.x509.rsa_sha1", certificate, raw_sha1))


if __name__ == "__main__":
    main()
