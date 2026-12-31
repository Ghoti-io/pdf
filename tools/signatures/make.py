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
    python3 -I tools/signatures/make.py tests/data/signatures trust
    python3 -I tools/signatures/make.py tests/data/signatures stamped
    python3 -I tools/signatures/make.py tests/data/signatures lta
    python3 -I tools/signatures/make.py tests/data/signatures lists
"""
import datetime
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


def trust(out, work):
    """A signer under an intermediate under a root, with their lists and
    responses, and the signed file with and without a /DSS."""
    from asn1crypto import crl, ocsp, pem, x509
    from pyhanko.sign.validation.dss import DocumentSecurityStore

    ec = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes"]

    def usage(name):
        return ("basicConstraints=critical,CA:TRUE\nkeyUsage=critical,"
                "keyCertSign,cRLSign\n" if name != "signer" else
                "keyUsage=critical,digitalSignature,nonRepudiation\n")

    run("openssl", "req", "-x509", *ec, "-days", "36500", "-subj",
        "/CN=Ghoti test root", "-addext", "keyUsage=critical,keyCertSign,cRLSign",
        "-keyout", work / "root.key", "-out", work / "root.pem")
    for name, issuer, serial in (("ca", "root", "01"), ("signer", "ca", "02")):
        (work / "ext").write_text(usage(name))
        run("openssl", "req", *ec, "-new", "-subj", "/CN=Ghoti test " + name,
            "-keyout", work / (name + ".key"), "-out", work / (name + ".req"))
        run("openssl", "x509", "-req", "-days", "36500", "-set_serial",
            "0x" + serial, "-in", work / (name + ".req"), "-CA",
            work / (issuer + ".pem"), "-CAkey", work / (issuer + ".key"),
            "-extfile", work / "ext", "-out", work / (name + ".pem"))

    for name in ("root", "ca", "signer"):
        run("openssl", "x509", "-in", work / (name + ".pem"), "-outform",
            "DER", "-out", out / (name + ".der"))
    (work / "conf").write_text(
        "[ca]\ndefault_ca=d\n[d]\ndatabase=%s\ndefault_md=sha256\n"
        % (work / "index"))
    # An index line: status, expiry, revocation, serial, file, subject.
    good = "V\t21260101000000Z\t\t%s\tunknown\t/CN=Ghoti test %s\n"
    gone = "R\t21260101000000Z\t260101000000Z\t%s\tunknown\t/CN=Ghoti test %s\n"

    def listed(issuer, line, name):
        (work / "index").write_text(line)
        run("openssl", "ca", "-gencrl", "-config", work / "conf", "-cert",
            work / (issuer + ".pem"), "-keyfile", work / (issuer + ".key"),
            "-crldays", "36000", "-out", work / "list.pem")
        run("openssl", "crl", "-in", work / "list.pem", "-outform", "DER",
            "-out", out / name)

    listed("root", good % ("01", "ca"), "root.crl")
    listed("ca", good % ("02", "signer"), "ca.crl")
    listed("ca", gone % ("02", "signer"), "ca-revoked.crl")
    run("openssl", "ocsp", "-issuer", work / "ca.pem", "-cert",
        work / "signer.pem", "-no_nonce", "-reqout", work / "request")
    for line, name in ((good, "signer.ocsp"), (gone, "signer-revoked.ocsp")):
        (work / "index").write_text(line % ("02", "signer"))
        run("openssl", "ocsp", "-index", work / "index", "-CA",
            work / "ca.pem", "-rsigner", work / "ca.pem", "-rkey",
            work / "ca.key", "-reqin", work / "request", "-ndays", "36000",
            "-respout", out / name)

    run("openssl", "ocsp", "-issuer", work / "root.pem", "-cert",
        work / "ca.pem", "-no_nonce", "-reqout", work / "request")
    (work / "index").write_text(good % ("01", "ca"))
    run("openssl", "ocsp", "-index", work / "index", "-CA",
        work / "root.pem", "-rsigner", work / "root.pem", "-rkey",
        work / "root.key", "-reqin", work / "request", "-ndays", "36000",
        "-respout", out / "ca.ocsp")

    signer = signers.SimpleSigner.load(
        str(work / "signer.key"), str(work / "signer.pem"),
        ca_chain_files=(str(work / "ca.pem"),))
    signed = io.BytesIO()
    signers.sign_pdf(
        IncrementalPdfFileWriter(io.BytesIO(pdf(BLANK)), strict=False),
        signers.PdfSignatureMetadata(field_name="Signed",
                                     md_algorithm="sha256",
                                     subfilter=SigSeedSubFilter.PADES),
        signer=signer, output=signed)
    (out / "signed.pdf").write_bytes(signed.getvalue())

    def certificate(name):
        return x509.Certificate.load((out / (name + ".der")).read_bytes())

    stored = io.BytesIO(signed.getvalue())
    DocumentSecurityStore.add_dss(
        stored, sig_contents=None,
        certs=[certificate("ca")],
        crls=[crl.CertificateList.load((out / n).read_bytes())
              for n in ("root.crl", "ca.crl")],
        ocsps=[ocsp.OCSPResponse.load((out / "signer.ocsp").read_bytes())])
    (out / "signed-dss.pdf").write_bytes(stored.getvalue())


def stamped(out, work):
    """A signer whose certificate lasts ninety days, with a time-stamp dated a
    month into them from an authority two below a root of its own, and lists
    that revoke the signer before the time-stamp and after."""
    from asn1crypto import keys, pem, x509
    from pyhanko.sign.timestamps.dummy_client import DummyTimeStamper

    ec = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes"]
    authority = "basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\n"
    for name in ("root", "tsa-root"):
        run("openssl", "req", "-x509", *ec, "-days", "36500", "-subj",
            "/CN=Ghoti test stamped " + name, "-addext",
            "keyUsage=critical,keyCertSign,cRLSign", "-keyout",
            work / (name + ".key"), "-out", work / (name + ".pem"))
    for name, issuer, serial, days, extensions in (
            ("ca", "root", "01", "36500", authority),
            ("signer", "ca", "02", "90",
             "keyUsage=critical,digitalSignature,nonRepudiation\n"),
            ("tsa-ca", "tsa-root", "04", "36500", authority),
            ("tsa", "tsa-ca", "03", "36500",
             "keyUsage=critical,digitalSignature\n"
             "extendedKeyUsage=critical,timeStamping\n")):
        (work / "ext").write_text(extensions)
        # pyHanko's authority signs only with RSA.
        made = ["-newkey", "rsa:2048", "-nodes"] if name == "tsa" else ec
        run("openssl", "req", *made, "-new", "-subj",
            "/CN=Ghoti test stamped " + name, "-keyout",
            work / (name + ".key"), "-out", work / (name + ".req"))
        run("openssl", "x509", "-req", "-days", days, "-set_serial",
            "0x" + serial, "-in", work / (name + ".req"), "-CA",
            work / (issuer + ".pem"), "-CAkey", work / (issuer + ".key"),
            "-extfile", work / "ext", "-out", work / (name + ".pem"))
    for name in ("root", "tsa-root", "signer"):
        run("openssl", "x509", "-in", work / (name + ".pem"), "-outform",
            "DER", "-out", out / (name + ".der"))
    (work / "conf").write_text(
        "[ca]\ndefault_ca=d\n[d]\ndatabase=%s\ndefault_md=sha256\n"
        % (work / "index"))
    good = "V\t21260101000000Z\t\t%s\tunknown\t/CN=Ghoti test %s\n"
    gone = "R\t21260101000000Z\t%s\t%s\tunknown\t/CN=Ghoti test %s\n"

    def listed(issuer, line, name):
        (work / "index").write_text(line)
        run("openssl", "ca", "-gencrl", "-config", work / "conf", "-cert",
            work / (issuer + ".pem"), "-keyfile", work / (issuer + ".key"),
            "-crldays", "36000", "-out", work / "list.pem")
        run("openssl", "crl", "-in", work / "list.pem", "-outform", "DER",
            "-out", out / name)

    listed("root", good % ("01", "ca"), "root.crl")
    listed("tsa-root", good % ("04", "tsa-ca"), "tsa-root.crl")
    listed("tsa-ca", good % ("03", "tsa"), "tsa-ca.crl")
    listed("ca", good % ("02", "signer"), "ca.crl")

    def loaded(name):
        _, _, der = pem.unarmor((work / (name + ".pem")).read_bytes())
        return x509.Certificate.load(der)

    _, _, der = pem.unarmor((work / "tsa.key").read_bytes())
    stamper = DummyTimeStamper(
        tsa_cert=loaded("tsa"), tsa_key=keys.PrivateKeyInfo.load(der),
        certs_to_embed=[loaded("tsa"), loaded("tsa-ca")],
        fixed_dt=datetime.datetime.now(datetime.timezone.utc)
        + datetime.timedelta(days=30))
    signer = signers.SimpleSigner.load(
        str(work / "signer.key"), str(work / "signer.pem"),
        ca_chain_files=(str(work / "ca.pem"),))
    signed = io.BytesIO()
    signers.sign_pdf(
        IncrementalPdfFileWriter(io.BytesIO(pdf(BLANK)), strict=False),
        signers.PdfSignatureMetadata(field_name="Signed",
                                     md_algorithm="sha256",
                                     subfilter=SigSeedSubFilter.PADES),
        signer=signer, timestamper=stamper, output=signed)
    (out / "signed.pdf").write_bytes(signed.getvalue())
    # Revoked long before the time-stamp, and some years after it.
    listed("ca", gone % ("200101000000Z", "02", "signer"),
           "ca-revoked-before.crl")
    listed("ca", gone % ("300101000000Z", "02", "signer"),
           "ca-revoked-after.crl")


def lists(out, work):
    """A signed file, and a second certificate under the CA's name, issued by
    the root, whose key signs the only list about the signer."""
    ec = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes"]
    lists_only = ("basicConstraints=critical,CA:TRUE\n"
                  "keyUsage=critical,keyCertSign,cRLSign\n")
    run("openssl", "req", "-x509", *ec, "-days", "36500", "-subj",
        "/CN=Ghoti test lists root", "-addext",
        "keyUsage=critical,keyCertSign,cRLSign", "-keyout",
        work / "root.key", "-out", work / "root.pem")
    for name, subject, issuer, serial, extensions in (
            ("ca", "ca", "root", "01", lists_only),
            ("other", "ca", "root", "02", lists_only),
            ("signer", "signer", "ca", "03",
             "keyUsage=critical,digitalSignature,nonRepudiation\n")):
        (work / "ext").write_text(extensions)
        run("openssl", "req", *ec, "-new", "-subj",
            "/CN=Ghoti test lists " + subject, "-keyout",
            work / (name + ".key"), "-out", work / (name + ".req"))
        run("openssl", "x509", "-req", "-days", "36500", "-set_serial",
            "0x" + serial, "-in", work / (name + ".req"), "-CA",
            work / (issuer + ".pem"), "-CAkey", work / (issuer + ".key"),
            "-extfile", work / "ext", "-out", work / (name + ".pem"))
    for name in ("root", "other", "signer"):
        run("openssl", "x509", "-in", work / (name + ".pem"), "-outform",
            "DER", "-out", out / (name + ".der"))
    (work / "conf").write_text(
        "[ca]\ndefault_ca=d\n[d]\ndatabase=%s\ndefault_md=sha256\n"
        % (work / "index"))
    for issuer, name, serial, about in (
            ("root", "root.crl", "01", "ca"),
            ("other", "other.crl", "03", "signer")):
        (work / "index").write_text(
            "V\t21260101000000Z\t\t%s\tunknown\t/CN=Ghoti test lists %s\n"
            % (serial, about))
        run("openssl", "ca", "-gencrl", "-config", work / "conf", "-cert",
            work / (issuer + ".pem"), "-keyfile", work / (issuer + ".key"),
            "-crldays", "36000", "-out", work / "list.pem")
        run("openssl", "crl", "-in", work / "list.pem", "-outform", "DER",
            "-out", out / name)
    signer = signers.SimpleSigner.load(
        str(work / "signer.key"), str(work / "signer.pem"),
        ca_chain_files=(str(work / "ca.pem"),))
    signed = io.BytesIO()
    signers.sign_pdf(
        IncrementalPdfFileWriter(io.BytesIO(pdf(BLANK)), strict=False),
        signers.PdfSignatureMetadata(field_name="Signed",
                                     md_algorithm="sha256",
                                     subfilter=SigSeedSubFilter.PADES),
        signer=signer, output=signed)
    (out / "signed.pdf").write_bytes(signed.getvalue())


def lta(out, work):
    """A signature kept by document time-stamps, at fixed dates: the signer
    lapses in 2020, its CA and the first two authorities after it, and each
    time-stamp is made while the one before is still in force."""
    from asn1crypto import crl as asn1crl, keys, x509 as asn1x509
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec, rsa
    from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID
    from pyhanko.sign.timestamps.dummy_client import DummyTimeStamper
    from pyhanko.sign.validation.dss import DocumentSecurityStore

    def day(year, month=1, date=1):
        return datetime.datetime(year, month, date,
                                 tzinfo=datetime.timezone.utc)

    certificates, private = {}, {}

    def issue(name, issuer, start, end, kind):
        key = (rsa.generate_private_key(65537, 2048) if kind == "tsa"
               else ec.generate_private_key(ec.SECP256R1()))
        subject = x509.Name([x509.NameAttribute(
            NameOID.COMMON_NAME, "Ghoti test lta " + name)])
        authority = certificates[issuer] if issuer else None
        signing = private[issuer] if issuer else key
        made = (x509.CertificateBuilder().subject_name(subject)
                .issuer_name(authority.subject if authority else subject)
                .public_key(key.public_key())
                .serial_number(100 + len(certificates))
                .not_valid_before(start).not_valid_after(end)
                .add_extension(x509.SubjectKeyIdentifier.from_public_key(
                    key.public_key()), False)
                .add_extension(x509.AuthorityKeyIdentifier
                               .from_issuer_public_key(signing.public_key()),
                               False))
        is_ca = kind == "ca"
        if is_ca:
            made = made.add_extension(x509.BasicConstraints(True, None), True)
        made = made.add_extension(x509.KeyUsage(
            not is_ca, kind == "signer", False, False, False, is_ca, is_ca,
            False, False), True)
        if kind == "tsa":
            made = made.add_extension(x509.ExtendedKeyUsage(
                [ExtendedKeyUsageOID.TIME_STAMPING]), True)
        certificates[name] = made.sign(signing, hashes.SHA256())
        private[name] = key

    for name, issuer, start, end, kind in (
            ("root", None, day(2019), day(2119), "ca"),
            ("ca", "root", day(2019), day(2022), "ca"),
            ("signer", "ca", day(2020), day(2020, 4), "signer"),
            ("tsa-root", None, day(2019), day(2119), "ca"),
            ("tsa-ca", "tsa-root", day(2019), day(2119), "ca"),
            ("tsa1", "tsa-ca", day(2019), day(2022), "tsa"),
            ("tsa2", "tsa-ca", day(2019), day(2025), "tsa"),
            ("tsa3", "tsa-ca", day(2019), day(2119), "tsa"),
            ("mid-root", None, day(2019), day(2119), "ca"),
            ("tsa-mid", "mid-root", day(2019), day(2119), "tsa")):
        issue(name, issuer, start, end, kind)

    def der(name):
        return certificates[name].public_bytes(serialization.Encoding.DER)

    for name in ("root", "tsa-root", "mid-root", "signer"):
        (out / (name + ".der")).write_bytes(der(name))

    def listed(issuer, name, revoked=None, when=None):
        # A list that states a revocation is issued after it.
        issued = when + datetime.timedelta(days=1) if when else day(2020, 3)
        made = (x509.CertificateRevocationListBuilder()
                .issuer_name(certificates[issuer].subject)
                .last_update(issued).next_update(day(2119))
                .add_extension(x509.CRLNumber(1), False)
                .add_extension(x509.AuthorityKeyIdentifier
                               .from_issuer_public_key(
                                   private[issuer].public_key()), False))
        if revoked:
            made = made.add_revoked_certificate(
                x509.RevokedCertificateBuilder()
                .serial_number(certificates[revoked].serial_number)
                .revocation_date(when).build())
        (out / name).write_bytes(made.sign(private[issuer], hashes.SHA256())
                                 .public_bytes(serialization.Encoding.DER))

    held = ("root.crl", "ca.crl", "tsa-root.crl", "tsa-ca.crl",
            "mid-root.crl")
    for name in held:
        listed(name[:-4], name)
    listed("ca", "signer-revoked-before.crl", "signer", day(2020, 1, 15))
    listed("ca", "signer-revoked-after.crl", "signer", day(2020, 3, 15))
    listed("tsa-ca", "tsa2-revoked-before.crl", "tsa2", day(2023))
    listed("tsa-ca", "tsa2-revoked-after.crl", "tsa2", day(2024, 12))
    listed("tsa-ca", "tsa3-revoked.crl", "tsa3", day(2025))

    def stamper(name, when):
        chain = [name] + (["tsa-ca"] if name != "tsa-mid" else [])
        return DummyTimeStamper(
            tsa_cert=asn1x509.Certificate.load(der(name)),
            tsa_key=keys.PrivateKeyInfo.load(private[name].private_bytes(
                serialization.Encoding.DER,
                serialization.PrivateFormat.PKCS8,
                serialization.NoEncryption())),
            certs_to_embed=[asn1x509.Certificate.load(der(n))
                            for n in chain],
            fixed_dt=when)

    for name in ("signer", "ca"):
        (work / (name + ".pem")).write_bytes(
            certificates[name].public_bytes(serialization.Encoding.PEM))
    (work / "signer.key").write_bytes(private["signer"].private_bytes(
        serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
        serialization.NoEncryption()))
    signer = signers.SimpleSigner.load(
        str(work / "signer.key"), str(work / "signer.pem"),
        ca_chain_files=(str(work / "ca.pem"),))
    signed = io.BytesIO()
    signers.sign_pdf(
        IncrementalPdfFileWriter(io.BytesIO(pdf(BLANK)), strict=False),
        signers.PdfSignatureMetadata(field_name="Signed",
                                     md_algorithm="sha256",
                                     subfilter=SigSeedSubFilter.PADES),
        signer=signer, timestamper=stamper("tsa1", day(2020, 2)),
        output=signed)
    signed = signed.getvalue()

    def evidence(data, lists=held):
        stored = io.BytesIO(data)
        DocumentSecurityStore.add_dss(
            stored, sig_contents=None,
            certs=[asn1x509.Certificate.load(der("ca"))],
            crls=[asn1crl.CertificateList.load((out / n).read_bytes())
                  for n in lists])
        return stored.getvalue()

    def stamped_by(data, name, when, md="sha256"):
        result = io.BytesIO()
        signers.PdfTimeStamper(stamper(name, when)).timestamp_pdf(
            IncrementalPdfFileWriter(io.BytesIO(data), strict=False),
            md_algorithm=md, output=result)
        return result.getvalue()

    kept = evidence(signed)
    first = stamped_by(kept, "tsa2", day(2021, 6))
    (out / "lta.pdf").write_bytes(
        stamped_by(first, "tsa3", day(2024, 6)))
    # The list kept under the stamps is one that revokes the signer.
    for when in ("before", "after"):
        lists = [n.replace("ca.crl", "signer-revoked-%s.crl" % when)
                 if n == "ca.crl" else n for n in held]
        (out / ("revoked-%s.pdf" % when)).write_bytes(stamped_by(stamped_by(
            evidence(signed, lists), "tsa2", day(2021, 6)),
            "tsa3", day(2024, 6)))
    # The same stamps, and the evidence appended after them.
    (out / "late.pdf").write_bytes(evidence(stamped_by(
        stamped_by(signed, "tsa2", day(2021, 6)), "tsa3", day(2024, 6))))
    for md in ("sha1", "sha224"):
        (out / (md + ".pdf")).write_bytes(
            stamped_by(first, "tsa3", day(2024, 6), md))
    # An authority of another root between the two.
    (out / "mid.pdf").write_bytes(stamped_by(stamped_by(
        first, "tsa-mid", day(2022, 6)), "tsa3", day(2024, 6)))
    (out / "mid-needed.pdf").write_bytes(stamped_by(stamped_by(
        first, "tsa-mid", day(2024, 6)), "tsa3", day(2026, 6)))
    # The inner time-stamp claims a time after the outer one.
    (out / "disorder.pdf").write_bytes(stamped_by(
        stamped_by(kept, "tsa2", day(2024, 6)), "tsa3", day(2021, 6)))


def main():
    out = pathlib.Path(sys.argv[1])
    if sys.argv[2:] == ["trust"]:
        with tempfile.TemporaryDirectory() as scratch:
            (out / "trust").mkdir(exist_ok=True)
            trust(out / "trust", pathlib.Path(scratch))
        return
    if sys.argv[2:] == ["stamped"]:
        with tempfile.TemporaryDirectory() as scratch:
            (out / "stamped").mkdir(exist_ok=True)
            stamped(out / "stamped", pathlib.Path(scratch))
        return
    if sys.argv[2:] == ["lists"]:
        with tempfile.TemporaryDirectory() as scratch:
            (out / "lists").mkdir(exist_ok=True)
            lists(out / "lists", pathlib.Path(scratch))
        return
    if sys.argv[2:] == ["lta"]:
        with tempfile.TemporaryDirectory() as scratch:
            (out / "lta").mkdir(exist_ok=True)
            lta(out / "lta", pathlib.Path(scratch))
        return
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
