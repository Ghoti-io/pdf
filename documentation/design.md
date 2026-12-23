# Design

This library handles a PDF file as a document. None of the reading or writing
described here is built yet.

## What it is for

- Open any PDF that current viewers open, damaged ones included, and say what
  was wrong with it.
- Write files that other readers and validators accept, by full rewrite or by
  incremental update.
- Merge, split, reorder, fill, annotate, attach, encrypt, sign and verify
  without a font, image or drawing library in the process.
- Report everything not honored. Nothing is dropped silently.

What is on a page (drawing it, extracting its text, writing drawings into
pages) belongs to a second library, PDF Scene. This library holds the
content-stream tokenizer and nothing that interprets it.

## Not goals

- Running anything a file contains: scripts and launch actions are returned as
  data.
- Network access, or opening a file a PDF names. The caller supplies streams,
  trusted certificates, revocation evidence and the time.
- XFA forms. The packets are preserved and reported.
- Turning a PDF back into a flowing document, or OCR.

## Dependencies

| Library | Used for |
| --- | --- |
| `cutil` | allocator and containers |
| `security` | encryption primitives |
| `certificate` | signatures and verification |
| `unicode` | password preparation and text strings |
| `chron` | PDF dates |
| `compress` | Flate and LZW |
| `math` | numbers that convert to the same bits on every host |
| `markup` | XMP metadata, which is XML |

No image, font, color or shape library. A stream whose filter is an image format
is handed over still encoded.

## Decisions

- **Loaded objects are immutable.** An edit puts a replacement in the document's
  change set. That is what makes an incremental save and "what changed after
  signing" the same mechanism.
- **A repaired document says so** and cannot be saved incrementally.
- **Deterministic output:** the same document and options give the same bytes.
- **Weakly encrypted files are read and marked.** Nothing new is written with
  RC4, MD5 key derivation or the withdrawn revision 5.
- **Permission bits are reported, not enforced.** They are requests, not
  protection.
- **A signature report has four separate answers** (integrity, signature,
  trust, later changes), never one "valid". A change that cannot be classified
  is never called permitted.

## Hostile input

Every number in a file is chosen by whoever wrote it. `GPDF_Limits` caps what
reading one may cost, and a filter chain is bounded across the whole chain, not
per filter.

## Specifications

ISO 32000-1:2008 (PDF 1.7) is the base text, read with the published errata to
ISO 32000-2 and the Arlington PDF model. Where a later edition changes a rule,
the code says which it follows. `tools/specs/fetch.sh` fetches the exact files
this design is read against.

## Testing

A score over a pinned set of sample files counts how many open. A refused file
stays in the denominator. The files are fetched by `tools/corpus/fetch.sh` and
never committed:

| Set | License | Files |
| --- | --- | --- |
| [veraPDF corpus](https://github.com/veraPDF/veraPDF-corpus) | CC BY 4.0 | all but the Isartor suite, whose terms allow checking PDF/A validators only |
| [PDF 2.0 examples](https://github.com/pdf-association/pdf20examples) | CC BY-SA 4.0 | all |
| [pdf.js tests](https://github.com/mozilla/pdf.js) | Apache-2.0 for the repository; single files come from bug reports, so their origin varies | the committed PDF files |

Other PDF software is used as an oracle for its behavior only. No source of
another implementation is read or ported.

## Oracles

`tools/oracle/containers/IMAGES` pins each tool. `make oracle-build` builds
the images and `make oracle-check` checks every version. No test asks them
anything yet.

| Tool | Version | License |
| --- | --- | --- |
| qpdf | 12.2.0 | Apache-2.0 |
| MuPDF (`mutool`) | 1.25.1 | AGPL-3.0 |
| Poppler | 25.03.0 | GPL-2.0 or GPL-3.0 |
| Ghostscript | 10.05.1 | AGPL-3.0 |
| PDFium (through pypdfium2) | 161.0.8216.0 | BSD-3-Clause and Apache-2.0 |
| pdf.js | 6.5.438 | Apache-2.0 |
| pyHanko | 0.38.2 | MIT |
| OpenSSL | 3.5.7 | Apache-2.0 |
| veraPDF | 1.30.4 | GPL-3.0 or MPL-2.0 |
| EU DSS | 6.5.2 | LGPL-2.1 |

Two tools that use one decoder are one opinion about what it decodes. In
these builds:

| Question | Share code | Separate |
| --- | --- | --- |
| Flate | every C tool uses zlib (PDFium its own copy) | pdf.js |
| JPEG (DCT) | every C tool uses libjpeg-turbo (PDFium its own copy) | pdf.js |
| JPEG 2000 (JPX) | MuPDF, Poppler, Ghostscript, PDFium and pdf.js all use OpenJPEG | none: another reference is needed |
| JBIG2 | MuPDF and Ghostscript use jbig2dec; PDFium and pdf.js use PDFium's decoder | Poppler's own |
| Glyph rasterization | MuPDF, Poppler and Ghostscript share one FreeType; PDFium builds its own copy of it | pdf.js |
| Color management | Poppler and Ghostscript use Little CMS 2 | not checked for the others |
| File structure, repair, decryption | none known | qpdf, MuPDF, PDFium, Poppler, pdf.js |
| Signatures | pyHanko and the OpenSSL command both rest on OpenSSL (different releases) | Poppler's `pdfsig` uses NSS; EU DSS uses Bouncy Castle and PDFBox |

Sharing was read from what each program links and which decoder licenses each
package ships. A statically linked copy inside PDFium or MuPDF would not show
that way, so "separate" means no sharing was seen.

For the PDF 2.0 extensions ISO/TS 32003 (AES-GCM) and 32004 (integrity
protection), pyHanko states support for both. No other implementation was found
to state it.
