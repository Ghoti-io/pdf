# Ghoti.io PDF

**This library cannot open or write a PDF file yet.** It reads the objects a
PDF file is made of, one at a time, and decodes their streams.

It is meant to become the part that handles a PDF file as a document: opening
it (damaged ones too), changing it, saving it, encrypting it and signing it.
It is written in C17, works from C++, and is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite).

## What's planned

- Reading and repairing files, and saving them by full rewrite or by adding to
  the end.
- Merging, splitting and reordering pages; forms, annotations and attachments.
- Passwords and encryption.
- Signing, and checking signatures.

Drawing a page, and turning drawings into pages, will be the job of
PDF Scene, a separate library that is not written yet either.

Nothing in a PDF is ever run, and the library opens no file or network
connection of its own.

The [design](documentation/design.md) has the details, and what is left out.

## What's there today

The library has not had its first release, so any of this can still change.

- Parsing one object from a buffer, direct or indirect, streams included:
  [`object.h`](include/ghoti.io/pdf/object.h). Parsing is strict: there is no
  repair yet.
- Building, reading, writing out and hashing objects, in the same header.
- Decoding a stream's data: Flate, LZW, ASCII85, hexadecimal and run-length,
  with the TIFF and PNG predictors, in
  [`filter.h`](include/ghoti.io/pdf/filter.h). Image data is handed over still
  encoded. Encoding is not written yet.
- What was wrong with the input and where:
  [`diag.h`](include/ghoti.io/pdf/diag.h).
- The limits a hostile file is held to:
  [`limits.h`](include/ghoti.io/pdf/limits.h). The object parser and the
  filters read the ones that apply to them.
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

`make score` prints how many of those files the library opens. Today it is none.
`make oracle-build` and `make oracle-check` set up the other PDF tools it will
be compared with, and need Podman or Docker. `make help` lists everything else.

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER) for the license, and
[COPYING](COPYING) for the GPL text it is written as additional permissions
on top of.

Contributions are not being accepted at this time; see
[CONTRIBUTING.md](CONTRIBUTING.md) for what is useful instead.
