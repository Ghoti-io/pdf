#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
"""Check that every oracle in containers/IMAGES is the version it names, and
that it reads a small document. The signature validators must also pass a
document signed on the spot and reject it after one byte changes.

Fails, never skips, when an image is missing, a version differs, or a tool
cannot read the document. --self-test also shows the check failing: a wrong
version and a damaged document must both be refused, and a validator that is
shown the changed document as if it were intact must be reported.

ORACLE_ENGINE names the container program (podman, then docker, by default);
ORACLE_RUN_FLAGS adds flags to every run, for a host that limits memory.
"""

import os
import shlex
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
DOC = "/work/one.pdf"

PDFIUM = """
import sys, pypdfium2 as p
d = p.PdfDocument(sys.argv[1])
assert len(d) == 1
d[0].render()
print(p.version.PDFIUM_INFO.version)
"""

PDFJS = """
const fs = require("fs");
(async () => {
  const lib = await import("/opt/oracle/node_modules/pdfjs-dist/legacy/build/pdf.mjs");
  const data = new Uint8Array(fs.readFileSync(process.argv[1]));
  const doc = await lib.getDocument({data, verbosity: 0, stopAtErrors: true}).promise;
  if (doc.numPages !== 1) process.exit(1);
  console.log(require("pdfjs-dist/package.json").version);
})().catch((e) => { console.error(e.message); process.exit(1); });
"""

# For each tool: the command that prints its version, and the one that must
# succeed on the document (None where reading a PDF is not what it does).
TOOLS = {
    "qpdf": (["qpdf", "--version"], ["qpdf", "--check", DOC]),
    "mutool": (["mutool", "-v"],
               ["mutool", "draw", "-q", "-o", "/tmp/m.png", DOC]),
    "poppler": (["pdftotext", "-v"], ["pdftoppm", "-png", DOC, "/tmp/p"]),
    "ghostscript": (["gs", "--version"],
                    ["gs", "-q", "-dSAFER", "-dBATCH", "-dNOPAUSE",
                     "-dPDFSTOPONERROR", "-sDEVICE=png16m",
                     "-sOutputFile=/tmp/g.png", DOC]),
    "pdfium": (["python3", "-c", PDFIUM, DOC], None),
    "pyhanko": (["pyhanko", "--version"], None),
    "openssl": (["openssl", "version"], None),
    "pdftk": (["pdftk", "--version"], None),
    "pdfjs": (["node", "-e", PDFJS, DOC], None),
    "verapdf": (["--version"], None),
    "dss": (["dss-validate", "--version"], ["dss-validate", DOC]),
}


def document():
    """A one-page PDF with a correct cross-reference table."""
    bodies = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 72 72] "
        b"/Resources << >> >>",
    ]
    out = bytearray(b"%PDF-1.7\n")
    offsets = []
    for number, body in enumerate(bodies, 1):
        offsets.append(len(out))
        out += b"%d 0 obj\n%s\nendobj\n" % (number, body)
    start = len(out)
    out += b"xref\n0 %d\n0000000000 65535 f \n" % (len(bodies) + 1)
    out += b"".join(b"%010d 00000 n \n" % at for at in offsets)
    out += (b"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n"
            % (len(bodies) + 1, start))
    return bytes(out)


def pins():
    found = {}
    with open(os.path.join(HERE, "containers", "IMAGES")) as listing:
        for line in listing:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            name, image, version, _ = line.split("\t")
            found[name] = (image, version)
    return found


def engine():
    name = os.environ.get("ORACLE_ENGINE")
    if not name:
        name = shutil.which("podman") or shutil.which("docker")
    if not name:
        sys.exit("oracle-check: no container program (podman or docker)")
    return name


def run(image, work, command, mode="ro"):
    flags = shlex.split(os.environ.get("ORACLE_RUN_FLAGS", ""))
    return subprocess.run(
        [engine(), "run", "--rm", "--network=none", *flags,
         "-v", work + ":/work:%s,z" % mode, image, *command],
        capture_output=True, text=True, timeout=300)


SIGN = """
cd /work
openssl req -x509 -newkey rsa:2048 -nodes -keyout /tmp/key.pem -out cert.pem \
  -days 2 -subj /CN=oracle-check \
  -addext keyUsage=critical,digitalSignature,nonRepudiation 2>/dev/null &&
pyhanko sign addsig --field Sig1 pemder --key /tmp/key.pem --cert cert.pem \
  --no-pass one.pdf signed.pdf
"""

# For each signature validator: its command, and what it prints for a
# signature whose bytes are intact and for one whose bytes changed.
SIGNATURES = {
    "poppler": (["pdfsig"], "Signature is Valid", "Digest Mismatch"),
    "pyhanko": (["pyhanko", "sign", "validate", "--trust", "/work/cert.pem"],
                ":INTACT:", ":INVALID"),
    "dss": (["dss-validate", "--trust", "/work/cert.pem"],
            "TOTAL_PASSED", "HASH_FAILURE"),
}


def signed_pair(image, work):
    """Write signed.pdf and changed.pdf, which differ in one signed byte."""
    reply = run(image, work, ["sh", "-c", SIGN], mode="rw")
    if reply.returncode != 0:
        sys.exit("oracle-check: cannot sign the document: " + reply.stderr[-400:])
    with open(os.path.join(work, "signed.pdf"), "rb") as source:
        data = bytearray(source.read())
    data[data.index(b"/MediaBox [0 0 72 72]") + len(b"/MediaBox [0 0 7")] = ord("3")
    with open(os.path.join(work, "changed.pdf"), "wb") as out:
        out.write(data)


def verdict(name, image, work, document_name, expected):
    """The reasons this validator did not say what was expected."""
    command = SIGNATURES[name][0]
    reply = run(image, work, [*command, "/work/" + document_name])
    said = reply.stdout + reply.stderr
    if expected not in said:
        return ["%s: on %s expected '%s', got: %s"
                % (name, document_name, expected, said.strip()[-300:])]
    return []


def check(name, image, version, work, read_only_version=False):
    """The reasons this oracle is not usable; empty when it is."""
    ask, read = TOOLS[name]
    reply = run(image, work, ask)
    said = reply.stdout + reply.stderr
    if reply.returncode != 0 and name != "poppler":
        return ["%s: exit %d: %s" % (name, reply.returncode, said.strip())]
    if version not in said:
        return ["%s: expected version %s, got: %s"
                % (name, version, said.strip()[-200:])]
    if read and not read_only_version:
        reply = run(image, work, read)
        if reply.returncode != 0:
            return ["%s: cannot read the document: exit %d: %s"
                    % (name, reply.returncode,
                       (reply.stdout + reply.stderr).strip()[-200:])]
    return []


def main():
    listed = pins()
    if set(listed) != set(TOOLS):
        sys.exit("oracle-check: IMAGES and check.py name different tools: %s"
                 % sorted(set(listed) ^ set(TOOLS)))
    problems = []
    with tempfile.TemporaryDirectory() as work:
        os.chmod(work, 0o755)
        path = os.path.join(work, "one.pdf")
        with open(path, "wb") as out:
            out.write(document())
        for name, (image, version) in listed.items():
            found = check(name, image, version, work)
            problems += found
            print("%-12s %-14s %s" % (name, version, "FAIL" if found else "ok"))
        signed_pair(listed["pyhanko"][0], work)
        for name, (_, intact, broken) in SIGNATURES.items():
            image = listed[name][0]
            found = (verdict(name, image, work, "signed.pdf", intact)
                     + verdict(name, image, work, "changed.pdf", broken))
            problems += found
            print("%-12s %-14s %s"
                  % (name, "signatures", "FAIL" if found else "ok"))
        if "--self-test" in sys.argv[1:]:
            for name, (_, intact, _) in SIGNATURES.items():
                if not verdict(name, listed[name][0], work, "changed.pdf",
                               intact):
                    problems.append("%s: passed a changed document" % name)
            for name, (image, _) in listed.items():
                if not check(name, image, "0.0.0-wrong", work, True):
                    problems.append("%s: accepted a wrong version" % name)
            with open(path, "wb") as out:
                out.write(b"not a document\n")
            for name, (image, version) in listed.items():
                # A tool with a reading command, or whose version command
                # reads the document, must now refuse.
                if TOOLS[name][1] or DOC in TOOLS[name][0]:
                    if not check(name, image, version, work):
                        problems.append("%s: accepted a damaged document" % name)
            if not problems:
                print("self-test: wrong versions, a damaged document and a changed "
                      "signature refused")
    for problem in problems:
        print(problem, file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
