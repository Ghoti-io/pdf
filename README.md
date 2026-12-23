# Ghoti.io PDF

**This library does not do anything useful yet.** It builds and installs, but it
cannot open or write a PDF file.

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

Only the parts every Ghoti.io library shares. The library has not had its first
release, so even these can still change.

- The version: `gpdf_version_string()` and `gpdf_version_number()` in
  [`core.h`](include/ghoti.io/pdf/core.h).
- Result codes and their text: `gpdf_result_string()` in
  [`core.h`](include/ghoti.io/pdf/core.h).
- The limits a hostile file will be held to: `gpdf_limits_default()` in
  [`limits.h`](include/ghoti.io/pdf/limits.h). Nothing reads them yet.
- A way to plug in your own memory allocator, in
  [`allocator.h`](include/ghoti.io/pdf/allocator.h).

This program prints the version:

```c
#include <ghoti.io/pdf/pdf.h>
#include <stdio.h>

int main(void) {
  printf("%s\n", gpdf_version_string());
  return 0;
}
```

```
0.0.0
```

To build it, follow the [suite's instructions](https://github.com/Ghoti-io/suite)
to install the libraries, then run:

```bash
cc -o version version.c $(pkg-config --cflags --libs ghoti.io-pdf-0)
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
