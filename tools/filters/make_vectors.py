#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
# Copyright (C) 2026 Corey Pennycuff
"""Write tests/data/filters: plain bytes, and Ghostscript's encodings of them.

The test decodes each and requires the plain bytes back, so the encoder is one
this library shares no code with.  The output is committed; run this only to
change the set.  Needs the oracle image (`make oracle-build`).

    python3 tools/filters/make_vectors.py [--engine podman] [engine options...]
"""
import pathlib
import random
import subprocess
import sys

IMAGE = "localhost/ghoti-pdf-oracle-peers:p0"
OUT = pathlib.Path(__file__).resolve().parents[2] / "tests/data/filters"
ENCODE = {
    "FlateDecode": "FlateEncode",
    "LZWDecode": "LZWEncode",
    "ASCII85Decode": "ASCII85Encode",
    "ASCIIHexDecode": "ASCIIHexEncode",
    "RunLengthDecode": "RunLengthEncode",
}


def plain_data():
    rng = random.Random(20261223)
    words = b"q 1 0 0 1 72 720 cm BT /F1 12 Tf (hello) Tj ET Q\n"
    return {
        "empty": b"",
        "one": b"A",
        "text": words * 40,
        "noise": bytes(rng.randrange(256) for _ in range(3000)),
        # Enough distinct strings to fill LZW's table and clear it.
        "long": bytes(rng.randrange(6) for _ in range(30000)),
        "zeros": bytes(20000) + b"end",
    }


def rows(colors, bits, columns, count):
    """Smooth rows with a little noise; the unused bits of a row are zero."""
    rng = random.Random(colors * 1000 + bits * 100 + columns)
    components = colors * columns
    width = (components * bits + 7) // 8
    out = bytearray()
    for y in range(count):
        value = 0
        for i in range(components):
            sample = (i * 3 + y * 5 + rng.randrange(3)) % (1 << bits)
            value = value << bits | sample
        value <<= width * 8 - components * bits
        out += value.to_bytes(width, "big")
    return bytes(out)


def ps_params(params):
    return "<< " + " ".join(f"/{k} {v}" for k, v in params.items()) + " >>"


def program(index, plain, chain):
    """PostScript that encodes `plain` through `chain`, a decode-order list."""
    lines = [f"/t{index} (v{index}.enc) (w) file def", f"/f t{index} def"]
    stack = []
    # The first filter to decode is the outermost, so it is stacked first.
    for n, (name, params) in enumerate(chain):
        operands = ps_params(params) if params else ""
        if name == "RunLengthDecode":
            operands = "0"
        lines.append(f"/f{n} f {operands} /{ENCODE[name]} filter def /f f{n} def")
        stack.append(f"f{n}")
    lines.append(f"/in ({plain}.plain) (r) file def")
    lines.append(
        "{ in 4096 string readstring exch dup length 0 gt "
        "{ f exch writestring } { pop } ifelse not { exit } if } loop"
    )
    lines += [f"{name} closefile" for name in reversed(stack)]
    lines.append(f"t{index} closefile in closefile")
    return "\n".join(lines)


def cases():
    plain = plain_data()
    out = []
    for key in plain:
        out.append((key, [("FlateDecode", {})]))
        out.append((key, [("LZWDecode", {})]))
        out.append((key, [("LZWDecode", {"EarlyChange": 0})]))
        out.append((key, [("ASCII85Decode", {})]))
        out.append((key, [("ASCIIHexDecode", {})]))
        out.append((key, [("RunLengthDecode", {})]))
    shapes = [(1, 8, 16), (3, 8, 10), (4, 8, 7), (1, 1, 23), (1, 2, 13),
              (3, 4, 5), (3, 16, 6), (1, 16, 4), (5, 8, 3)]
    for colors, bits, columns in shapes:
        key = f"rows-{colors}-{bits}-{columns}"
        plain[key] = rows(colors, bits, columns, 12)
        for predictor in (2, 10, 11, 12, 13, 14, 15):
            params = {"Predictor": predictor, "Colors": colors,
                      "BitsPerComponent": bits, "Columns": columns}
            out.append((key, [("FlateDecode", params)]))
        out.append((key, [("LZWDecode", dict(params, Predictor=2))]))
    out.append(("text", [("ASCII85Decode", {}), ("FlateDecode", {})]))
    out.append(("text", [("ASCIIHexDecode", {}), ("ASCII85Decode", {}),
                         ("LZWDecode", {})]))
    out.append(("zeros", [("RunLengthDecode", {}), ("FlateDecode", {})]))
    return plain, out


def dictionary(chain):
    filters = " ".join("/" + name for name, _ in chain)
    text = f"<< /Filter [ {filters} ]"
    if any(params for _, params in chain):
        parts = " ".join(ps_params(p) if p else "null" for _, p in chain)
        text += f" /DecodeParms [ {parts} ]"
    return text + " >>"


def main():
    args = sys.argv[1:]
    engine = "podman"
    if args[:1] == ["--engine"]:
        engine, args = args[1], args[2:]
    plain, listed = cases()
    OUT.mkdir(parents=True, exist_ok=True)
    for old in OUT.iterdir():
        old.unlink()
    for key, data in plain.items():
        (OUT / f"{key}.plain").write_bytes(data)
    script = [program(i, key, chain) for i, (key, chain) in enumerate(listed)]
    (OUT / "make.ps").write_text("\n".join(script) + "\n(done) print flush\n")
    result = subprocess.run(
        [engine, "run", "--rm", *args, "--userns=keep-id", "--network=none",
         "-v", f"{OUT}:/w:z", "-w", "/w", IMAGE, "gs", "-q", "-dNOSAFER",
         "-dBATCH", "-dNODISPLAY", "make.ps"],
        capture_output=True, text=True)
    (OUT / "make.ps").unlink()
    if result.returncode or "done" not in result.stdout:
        sys.exit(result.stdout + result.stderr)
    manifest = [f"v{i}.enc\t{key}.plain\t{dictionary(chain)}"
                for i, (key, chain) in enumerate(listed)]
    (OUT / "MANIFEST").write_text("\n".join(manifest) + "\n")
    print(f"{len(listed)} vectors")


if __name__ == "__main__":
    main()
