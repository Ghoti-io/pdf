# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
"""pyHanko and the public-key handler.

    pubsec_peers.py write <directory> <keys>   files made by pyHanko, ph-*.pdf
    pubsec_peers.py read <directory> <keys>    open what pubsec.c wrote, gl-*.pdf
"""

import glob
import os
import sys

from pyhanko.keys import load_cert_from_pemder
from pyhanko.pdf_utils import generic
from pyhanko.pdf_utils.crypt import pubkey
from pyhanko.pdf_utils.reader import PdfFileReader
from pyhanko.pdf_utils.writer import PdfFileWriter

TEXT = b"the text the recipients read"
# Mode: the SubFilter, /V, key length in bytes, AES, crypt filters.
OLD = {
    "s3-rc4-40": ("S3", 1, 5, False, False),
    "s4-rc4-128": ("S4", 2, 16, False, False),
    "s5-rc4-128": ("S5", 4, 16, False, True),
    "s5-aes-128": ("S5", 4, 16, True, True),
}


def write(directory, keys):
    certs = [load_cert_from_pemder(os.path.join(keys, "alice.cert.der"))]
    for mode in list(OLD) + ["aes-256", "aes-256-clear-metadata"]:
        writer = PdfFileWriter()
        content = generic.StreamObject(
            stream_data=b"BT /F1 12 Tf (" + TEXT + b") Tj ET")
        writer.insert_page(generic.DictionaryObject({
            generic.NameObject("/Type"): generic.NameObject("/Page"),
            generic.NameObject("/MediaBox"): generic.ArrayObject(
                map(generic.NumberObject, (0, 0, 200, 200))),
            generic.NameObject("/Contents"): writer.add_object(content),
        }))
        if mode in OLD:
            sub, version, length, aes, filters = OLD[mode]
            handler = pubkey.PubKeySecurityHandler.build_from_certs(
                certs, version=pubkey.SecurityHandlerVersion(version),
                keylen_bytes=length, use_aes=aes, use_crypt_filters=filters)
        else:
            handler = pubkey.PubKeySecurityHandler.build_from_certs(
                certs, encrypt_metadata=mode == "aes-256")
        writer._assign_security_handler(handler)
        with open(os.path.join(directory, "ph-%s.pdf" % mode), "wb") as out:
            writer.write(out)
    # Key agreement, for pubsec.c to open as carol.
    writer = PdfFileWriter()
    content = generic.StreamObject(
        stream_data=b"BT /F1 12 Tf (" + TEXT + b") Tj ET")
    writer.insert_page(generic.DictionaryObject({
        generic.NameObject("/Type"): generic.NameObject("/Page"),
        generic.NameObject("/MediaBox"): generic.ArrayObject(
            map(generic.NumberObject, (0, 0, 200, 200))),
        generic.NameObject("/Contents"): writer.add_object(content),
    }))
    writer._assign_security_handler(
        pubkey.PubKeySecurityHandler.build_from_certs(
            [load_cert_from_pemder(os.path.join(keys, "carol.cert.der"))]))
    with open(os.path.join(directory, "ph-ecdh.pdf"), "wb") as out:
        writer.write(out)


def read(directory, keys):
    failed = 0
    for path in sorted(glob.glob(os.path.join(directory, "gl-*.pdf"))):
        for who in ("alice", "bob", "carol"):
            name = os.path.basename(path)
            if (who == "carol") != (name == "gl-ec.pdf"):
                continue
            credential = pubkey.SimpleEnvelopeKeyDecrypter.load(
                os.path.join(keys, who + ".key.pem"),
                os.path.join(keys, who + ".cert.der"))
            try:
                reader = PdfFileReader(open(path, "rb"), strict=False)
                result = reader.decrypt_pubkey(credential)
                page = reader.root["/Pages"]["/Kids"][0].get_object()
                content = page["/Contents"]
                if isinstance(content, generic.ArrayObject):
                    content = content[0].get_object()
                flags = result.permission_flags
                found = b"Tj" in content.data
                print("pyHanko %s as %s: %s, permissions %s, content %s" % (
                    name, who, result.status.name,
                    "none" if flags is None else hex(flags.value & 0xFFFFFFFF),
                    "read" if found else "MISSING"))
                failed |= not found or result.status.name == "FAILED"
            except Exception as error:  # What is refused, and why.
                print("pyHanko %s as %s: %s: %s" % (
                    name, who, type(error).__name__, str(error)[:200]))
                # pyHanko 0.38 cannot read an ephemeral key whose curve
                # only the recipient's certificate states (RFC 5753 3.1.1).
                failed |= name != "gl-ec.pdf"
    return failed


if __name__ == "__main__":
    action = write if sys.argv[1] == "write" else read
    sys.exit(action(sys.argv[2], sys.argv[3]))
