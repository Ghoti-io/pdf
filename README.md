# Ghoti.io PDF

**This library reads PDF files, damaged ones included, changes them and writes
them out again.** It opens a file, finds and reads its objects and pages,
decodes their streams, merges and splits documents, and saves them, anew or by
adding the changes to the end.

It is meant to become the part that handles a PDF file as a document: opening
it (damaged ones too), changing it, saving it, encrypting it and signing it.
It is written in C17, works from C++, and is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite).

Nothing in a PDF is ever run, and the library opens no file or network
connection of its own.

The [design](documentation/design.md) has the details, and what is left out.

## What's there today

The library has not had its first release, so any of this can still change.

- Opening a file and reading any object in it, on demand:
  [`doc.h`](include/ghoti.io/pdf/doc.h). Cross-reference tables and streams,
  updated and hybrid files, and object streams. The bytes come from a buffer or
  a function you give ([`source.h`](include/ghoti.io/pdf/source.h)).
- Password encryption, in every revision of the standard handler: opening an
  encrypted file, and saving with AES-256, without encryption or as it was
  ([`crypt.h`](include/ghoti.io/pdf/crypt.h)). Permissions are reported, not
  enforced.
- Public-key encryption: opening a document with a recipient's certificate and
  private key, and encrypting one to several certificates, each with its own
  permissions.
- The pages, with their boxes, rotation and labels, the outline, the named
  destinations, the optional content groups (layers), and the order a tagged
  file's structure tree puts each page's content in
  ([`structure.h`](include/ghoti.io/pdf/structure.h),
  [`page.h`](include/ghoti.io/pdf/page.h),
  [`outline.h`](include/ghoti.io/pdf/outline.h),
  [`layer.h`](include/ghoti.io/pdf/layer.h)).
- Changing a document: replacing, adding and deleting objects, and setting the
  information dictionary ([`edit.h`](include/ghoti.io/pdf/edit.h)).
- Making documents from pages: merging, splitting, removing and moving them
  ([`assemble.h`](include/ghoti.io/pdf/assemble.h)). Form fields, links and
  named destinations, outline items, page labels, layers, tags, article
  threads and attachments come along, as do metadata, viewer preferences,
  scripts and output intents. You choose what happens when two documents use
  the same name, and a diagnostic says what was left behind.
- What the document says about itself: the information dictionary and XMP,
  where they disagree, every XMP property, and the viewer preferences
  ([`metadata.h`](include/ghoti.io/pdf/metadata.h)). Setting a field writes
  both records.
- Annotations ([`annotation.h`](include/ghoti.io/pdf/annotation.h)): every type
  read, the usual ones added, and any changed or removed, with what is not read
  left as it was.
- Forms ([`form.h`](include/ghoti.io/pdf/form.h)): the fields with what they
  inherit, setting a value, making text, check box, radio, combo and list
  fields, and reading and writing values as FDF and XFDF. Setting a value does
  not draw it: the file asks the reader to. Annotations are written and read as
  FDF and XFDF too.
- Attached files: listing, reading, adding and removing them
  ([`attach.h`](include/ghoti.io/pdf/attach.h)).
- What the document asks a viewer to do, such as running a script or opening an
  address, and taking it out, with the attachments, metadata and references to
  other files if you want
  ([`sanitize.h`](include/ghoti.io/pdf/sanitize.h)).
- Saving it ([`save.h`](include/ghoti.io/pdf/save.h)). Written anew, a damaged
  file comes out repaired. Appended to, the file as it was is left in front of
  the changes, which is what keeps a signature good, and is what a signed file
  gets unless you say otherwise; a repaired file cannot be appended to. Either
  way the same input gives the same bytes, except where new encryption draws
  random keys. It can also be written linearized, so that a reader can show the
  first page before it has the whole file.
- Signing ([`sign.h`](include/ghoti.io/pdf/sign.h)): with a key, a function
  that signs or a signature made elsewhere, visible or not, and time-stamped by
  an authority you reach for it, over a signature or over the whole document.
  Certificates and revocation evidence you hold can be added to the file, so
  that it can be judged years later (PAdES B-LT and B-LTA).
- Checking signatures ([`signature.h`](include/ghoti.io/pdf/signature.h)):
  whether the covered bytes are unchanged and whether the signature verifies,
  the two reported apart, with any time-stamp, and the file as it was at each
  earlier save.
- Judging a signer's certificate
  ([`trust.h`](include/ghoti.io/pdf/trust.h)): a path to an anchor you give,
  and evidence that it was not revoked, from you or from the file, with a list
  of what is missing. A signature can be judged as of its time-stamp, through
  a chain of document time-stamps. Nothing is fetched.
- Saying what later saves changed after a signature
  ([`changes.h`](include/ghoti.io/pdf/changes.h)): permitted by the
  certification, forbidden, or not recognized, which is never counted as
  permitted.
- Checking a document against PDF/A (parts 1 to 4) or PDF/UA (parts 1 and 2)
  ([`check.h`](include/ghoti.io/pdf/check.h)). The report names the clause of
  each thing found wrong; it never says that a document conforms. The rules
  about glyphs need fonts read, which
  [PDF Scene](https://github.com/Ghoti-io/pdf-scene) does, and what only a
  person can judge is listed and not reported.
- Reading a page's content one operator at a time, inline images included
  ([`content.h`](include/ghoti.io/pdf/content.h)), for a program that
  interprets it.
- Encoding with Flate, ASCIIHex, ASCII85 and the PNG predictors
  ([`encode.h`](include/ghoti.io/pdf/encode.h)).
- Repairing a damaged file as it is read, and saying that it did. It is on
  unless you ask for strict loading.
- Parsing one object from a buffer, direct or indirect, streams included:
  [`object.h`](include/ghoti.io/pdf/object.h).
- Building, reading, writing out and hashing objects, in the same header.
- Decoding a stream's data: Flate, LZW, ASCII85, hexadecimal and run-length,
  with the TIFF and PNG predictors, in
  [`filter.h`](include/ghoti.io/pdf/filter.h). Image data is handed over still
  encoded.
- What was wrong with the input and where:
  [`diag.h`](include/ghoti.io/pdf/diag.h).
- The limits a hostile file is held to:
  [`limits.h`](include/ghoti.io/pdf/limits.h).
- A way to plug in your own memory allocator, in
  [`allocator.h`](include/ghoti.io/pdf/allocator.h).

This program parses a dictionary and prints one of its values:

```c
#include <ghoti.io/pdf/pdf.h>
#include <stdio.h>
#include <string.h>

int main(void) {
  const char * text = "<< /Type /Page /Rotate 90 >>";
  GPDF_Arena * arena;
  GPDF_Parsed parsed;
  int64_t angle = 0;

  if (gpdf_arena_create(NULL, &arena) != GPDF_OK) {
    return 1;
  }
  if (gpdf_object_parse(arena, text, strlen(text), NULL, &parsed) == GPDF_OK &&
      gpdf_object_integer(
          gpdf_dictionary_find(parsed.object, "Rotate"), &angle) == GPDF_OK) {
    printf("%lld\n", (long long)angle);
  }
  gpdf_arena_destroy(arena);
  return 0;
}
```

```
90
```

To build it, follow the [suite's instructions](https://github.com/Ghoti-io/suite)
to install the libraries, then run:

```bash
cc -o rotate rotate.c $(pkg-config --cflags --libs ghoti.io-pdf-0)
```

## Working on PDF

It is built on [CUtil](https://github.com/Ghoti-io/cutil),
[Security](https://github.com/Ghoti-io/security),
[Certificate](https://github.com/Ghoti-io/certificate),
[Unicode](https://github.com/Ghoti-io/unicode),
[Chron](https://github.com/Ghoti-io/chron),
[Compress](https://github.com/Ghoti-io/compress),
[Math](https://github.com/Ghoti-io/math) and
[Markup](https://github.com/Ghoti-io/markup), which the suite installs for you.
The tests need [GoogleTest](https://github.com/google/googletest), Python 3 and
Git. Part of them reads about 4,000 sample files from other projects, which are
fetched once and never committed. From the directory that holds `suite/` and
`libs/`, after a local install:

```bash
export PKG_CONFIG_PATH="$PWD/.local/share/pkgconfig"
sh libs/pdf/tools/corpus/fetch.sh
make -C libs/pdf test PREFIX="$PWD/.local"
```

`make score` prints how many of those files the library opens. Today it is
3,836 of 3,841.
`make oracle-build` and `make oracle-check` set up the other PDF tools it will
be compared with, and need Podman or Docker. `make help` lists everything else.

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER) for the license, and
[COPYING](COPYING) for the GPL text it is written as additional permissions
on top of.

Contributions are not being accepted at this time; see
[CONTRIBUTING.md](CONTRIBUTING.md) for what is useful instead.
