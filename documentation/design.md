# Design

This library handles a PDF file as a document. Of what is described here, the
object layer, the stream filters, the reader with its repair, and pages,
labels, outlines, destinations, optional content and writing a document out in
full are built, and so are changing a document and appending the changes.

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
  RC4, MD5 key derivation or the withdrawn revision 5 unless the caller asks to
  keep what a file already has.
- **Permission bits are reported, not enforced.** They are requests, not
  protection.
- **A signature report has four separate answers** (integrity, signature,
  trust, later changes), never one "valid". A change that cannot be classified
  is never called permitted.

## Objects

- **What was written is kept.** An integer and a real stay distinct, a string
  and a name keep their decoded bytes, and a dictionary keeps every entry in
  order, repeated keys among them.
- **A repeated key takes its last value.** ISO 32000-1 (7.3.7) forbids the
  repeat and does not say which counts. Probed on a page with two `/MediaBox`
  entries, qpdf, MuPDF, Poppler, PDFium and pdf.js took the last and Ghostscript
  the first, in the versions under [Oracles](#oracles). The repeat is reported,
  and a saved file has only the last.
- **Objects live in an arena**, are immutable and are freed together.
- **Nothing recurses over a file's nesting.** The parser and the writer keep
  their own stacks, so the limit bounds depth, not the C stack.
- **Parsing is strict.** Reading damaged files is the repair layer's work, not
  built yet. Accepted with a diagnostic: `#` in a name without two hexadecimal
  digits (kept as written), `#00` in a name, a repeated key, a carriage return
  alone after `stream`, a missing `endobj`, and an integer too large for 64
  bits (read as a real). Everything else the specification does not allow is
  refused, including a number with an exponent and an indirect object with no
  value.

## Reading a file

- **Read on demand.** Loading reads the header, the end of the file, the chain
  of cross-reference sections and the catalog. Every other object is read when
  it is first asked for.
- **The newest entry for a number counts.** In a hybrid file a revision's table
  comes before the stream its `XRefStm` names, except that the table's free
  entries wait for the stream, which may hold what they hide.
- **What is kept is kept until the caller says otherwise.** An object stays
  valid until `gpdf_doc_trim()` or the document is freed, so nothing is taken
  away behind a pointer. `max_cache_bytes` then refuses further objects instead
  of evicting old ones.
- **The input is a source, not a stream**, because in PDF a stream is a kind of
  object. It is read at any position, and the library opens nothing.
- **Accepted with a diagnostic**, because files that other readers open quietly
  do them: bytes before the header (offsets are counted from the header, or
  from the start of the file if only that finds a section), entries that are not
  twenty bytes, a table said to begin at object 1 whose first entry is object
  0's, a generation past 65535 on an entry that leads nowhere, entries at or
  above `/Size` (see [Repair](#repair)), and data after the last entry of a
  cross-reference stream.
- **A cross-reference stream that lists no entry for itself** is not an object
  of the document: a reference to it is null. qpdf lists it anyway.
- **Checked against other code:** `make graphs` and `make graphs-check` compare
  every object of the sample files with qpdf 12.2.0. Every file qpdf reads
  without a warning loads, and its objects are equal.

## Repair

`GPDF_LoadOptions.strict` turns all of it off, and then the file is read as the
specification says.

- **Strict first.** Repair runs only where a strict read has failed, so an
  undamaged file is read the same way with or without it.
- **Two levels.** A chain that cannot be read, or leads to no catalog, is
  replaced by a scan of the whole file. One entry that does not lead to its
  object is replaced by what the scan found for that number, and by null if it
  found nothing. Either way the answer depends on the file alone, never on the
  order objects are asked for.
- **The last definition wins**, and an object in an object stream is defined
  where its stream is. It is deleted when a cross-reference section that can
  still be read, further on, lists its number free at the next generation,
  which is what an update writes. Where no section says so, because it was
  lost or was written at another generation, a deleted object comes back.
- **The scan steps over stream data it can delimit**, so that a PDF stored
  inside a PDF does not replace the outer file's objects.
- **The trailer is made from the ones found**, a later one winning; where none
  gives a catalog, the objects are searched for one.
- **A wrong `/Length`** is replaced by the distance to the first `endstream`,
  less one end of line. Data that itself ends in an end of line, with none
  written before `endstream`, loses it: nothing in the file tells the two
  apart. A wrong length that happens to end exactly at a later `endstream` is
  taken at its word.
- **Objects or a trailer after the last `startxref`** mean the newest revision
  lost its end, and the `startxref` found is an older one's: the file is
  scanned.
- **Lenient parsing** reads an empty object and an unknown word as null, skips
  a key that is not a name and a delimiter that closes nothing, drops a key
  with no value, and splits a number run into `endobj`.
- **Entries at or above `/Size` are kept**, as pdf.js keeps them: files
  understate it, and what it would hide is in use. qpdf 12 reads them as null,
  which in one sample file takes away two layers.
- **A catalog that says no `/Type`** is taken for one where its `/Pages` leads
  to a page tree and nothing else gives a catalog.
- **A file with no header** is a PDF if repair finds a catalog in it.
- **Work is bounded.** The scan is held to `max_repair_scan_bytes`, a file
  whose failing objects would cost several times its size to read is refused,
  and an object that could not be repaired is not tried again.
- **Reading objects is bounded across them.** Each read that gives nothing, one
  too small to hold its object or one that does not parse, is counted. Past
  `max_reread_bytes` and twice the file's size, an object is read only where
  the first few kilobytes hold it, until `gpdf_doc_trim()`.

`make check-faults` damages every sample file that loads strictly, one way at a
time, and compares each object with the original's. All come back from junk
before the header, a lost header, a missing or wrong `startxref`, a garbled
cross-reference section, shifted offsets and wrong table entries. Nearly all
come back from a lost tail or missing `endobj`. A wrong `/Length` costs the
cases above, about one file in twenty. The six files that lose an object with
their tail are not damaged by it: cut there, each is a whole earlier revision
that lists the object free, and qpdf reads null too.

Where qpdf and this library both read a damaged file, they mostly agree; where
they differ, it is on guesses (qpdf keeps the end of line before `endstream`
as data, and reads `59endobj` as a string), on `/Size` above, and in one hybrid
file whose last `startxref` is wrong, where qpdf's recovery leaves out the
objects in object streams and with them the structure tree.

## Pages and what is built on them

- **The page tree is walked whole** the first time a page is asked for, and kept
  as references, so trimming the cache leaves it. The pages are those the walk
  finds: `/Count` is not believed.
- **A node is walked once**, so a tree cannot make pages without end. The same
  page listed twice is two pages.
- **What cannot be read is passed over** and reported; `strict` refuses a cycle
  or a kid that is no page. A catalog that names a page where the tree belongs
  has one page, as has a root whose `/Kids` is one reference to a page with no
  array around it; a `/Root` that leads to a dictionary that is no catalog is
  repaired.
- **Boxes** are cut to the media box, and a box that cannot be used takes its
  default. A page with no usable media box is US Letter.
- **What is read is copied** (labels, outline, named destinations, layers), and
  lasts as long as the document. A read that fails half way leaves nothing.
- **The structure tree is read for order only:** each page's marked content,
  as `{stream, MCID}` in the tree's order, gathered in one walk of the whole
  tree. An element's content is on its own `/Pg`, which is not inherited. An
  element met twice and content named twice are taken once.
- **Text strings** are UTF-16BE, UTF-8 or PDFDocEncoding by their first bytes;
  little-endian UTF-16 is read too, which some writers use.
- **A name is looked for in `/Dests` first and a string in the name tree**, and
  either stands in for the other.
- **Layers: `OFF` follows the browsers, `ON` the specification.** A group whose
  `/Usage` recommends `OFF` is hidden whether or not the configuration's `/AS`
  asks for that, as PDFium, MuPDF and pdf.js hide it (Poppler and Ghostscript,
  drawing to a picture, do not). A recommendation of `ON` for a group the
  configuration has off is applied only where `/AS` names it: PDFium and pdf.js
  differ there without `/AS`, so the specification decides.
  `GPDF_LAYER_AS_CONFIGURED` applies neither.
- **A locked document**, one whose password was not given, gives its pages and
  boxes, which are not encrypted, and no text, which is.

`make pages` and `make pages-check` compare all of this with PDFium and pdf.js
over the sample files. Of the 3,806 to 3,813 files compared on each point, the
answers differ from both readers in none but these: three page counts (a tree
with a cycle, where both believe `/Count` though only one page object exists; a
catalog with no page tree, and a page whose generation is past 65535, which
both count as one page) and one layer, `ON` through `/AS`, which pdf.js does
not apply. PDFium tells no layer states, so layers rest on pdf.js.

Where the two readers differ from each other, the answer here is one of theirs,
and each case is one of these: an empty crop box takes its default, which
PDFium does not do; a control character in a title is kept, where PDFium gives
a space; an outline item with no `/Dest` or `/A`, or a destination that is no
page of this document, has no page, where one reader or the other gives the
first; and a page one of them cannot read still has its values here.

## Changing a document

The loaded file is never written to. An edit is kept beside it, in the slot of
the object's number, and everything that resolves references sees it; reading
the file itself (object streams, an indirect `/Length`) does not. A new object
takes the number after the highest in use. Objects given are copied, so the
document depends on nothing of the caller's. A stream that holds other objects
may be changed like any other: those objects are first copied into the changes,
so that none depends on it. `gpdf_doc_entry()` goes on saying what the file
says.

An added object takes a number above the file's entries, its `/Size`, and
every number the file refers to. The last matters for damaged files: a
reference to a missing object would otherwise come to mean the new one, and a
page tree or an annotation list would change under the caller. It costs one
reading of the whole file, at the first add; the objects read are dropped again,
so what the caller holds stays.

## Appending a change

The source is copied byte for byte, then each changed object is written under
its own number, then a cross-reference section for them with `/Prev` pointing at
the file's newest one. The section has that one's form, a table or a stream, so
a file's readers meet nothing it did not already ask of them. Deleted objects
are listed as free. The trailer keeps what it had, and the first string of
`/ID`.

A repaired document is refused: its offsets cannot be trusted, and another
reader may repair it differently. Because a repair can show only when an object
is first read, every object is read before anything is written. With nothing
changed, the output is the source.

Unless the caller chooses, a signed document is appended to and any other
rewritten.

## Writing a document in full

- **What `/Root` and `/Info` lead to is written**, numbered from 1 in the order
  reached, breadth first. Other trailer entries are dropped, since they describe
  the file that was (checksums among them). A reference to nothing is written as
  `null`.
- **Objects are written from what was read**: integers and reals stay apart,
  dictionaries keep their order, stream data is copied as stored with a `/Length`
  of its own.
- **A damaged file is written as repaired.** An object nothing can parse is
  written as `null` and reported; a strict load fails the save instead.
- **Object streams of 100 and a cross-reference stream** from version 1.5, else
  a table. The version is the later of the header's and the catalog's.
- **The same input gives the same bytes**, and rewriting a rewrite changes
  nothing. The second string of `/ID` is a digest of what is written.
- **A signed document is refused** when a rewrite is asked for, unless the
  caller says to break it, and a locked one is refused. Both refusals come
  before any byte is written.
- **The cache is emptied as it fills**, so a file larger than `max_cache_bytes`
  saves. At most sixteen times, which bounds what one save can be made to
  decode.

`make rewrite` rewrites the sample files and holds each rewrite to all of this;
`make rewrite-check` shows them to qpdf, PDFium and pdf.js. Of 3,841 files,
3,794 are rewritten, 29 are refused as encrypted and 13 as signed, and 5 do not
load. Those counts were taken without passwords, before decryption. All 3,794 keep their object graph. Every one of the 3,146 that qpdf checks
clean is still clean; of the other 648, 627 are clean after. What qpdf still
faults in the other 21 is content, which a rewrite keeps as it is: stream data
that does not decode, strings in a content stream that are not hexadecimal, a
page tree that loops, has no `/Kids` array or has no page to it, a catalog with
no `/Type`, and a page with no `/MediaBox`. PDFium and pdf.js
read the same pages, boxes, labels, outlines, destinations and layers, but for
the three files listed in `tools/rewrite/expected.txt`.

### Linearized files

A rewrite can be asked to be linearized (ISO 32000-1, Annex F), so that a
reader can show the first page before it has the whole file.

- **Tables only.** A linearized file is written with cross-reference tables and
  no object streams, and is built in memory before its first byte goes out,
  since its offsets and hint tables are only known then.
- **Inherited page entries are written on the pages**, and dropped from the
  tree. What only the tree's copy named is left out.
- **qpdf's check decides where the annex leaves room or differs from it.** An
  interactive form's fields and the thread dictionaries go with what is needed
  to open the file. Objects the outlines lead to are counted as outlines even
  where opening needs them too. What a page's thumbnail uses is not counted as
  the page's. An object one later page uses and something outside the pages
  also names goes with the rest of the document. A `null` object is written as
  `null` in each place it is named. A page's walk does not go up through
  `/Parent`, into another page, or back into the catalog.
- **Refused:** a document with no page, a page that is not an object of its own
  or is listed twice, a damaged page tree, and one whose pages share so much
  that placing the objects would cost their product.
- **A signed document is not appended to instead**, since appending would leave
  it not linearized: it is refused unless the caller says to break it.
- The page offset, shared object and outline hint tables are written. The other
  hint tables the annex allows (thumbnails, threads, named destinations, forms,
  information, logical structure, page labels, renditions, embedded files) are
  not: the annex leaves them optional, and neither the check nor the readers
  here read them.
- **The first page is page 0**, whatever the open action names, and no `/P` is
  written, which the annex allows. A reader opening elsewhere fetches that page
  as it would any other.
- **A page written inside its parent in the page tree is refused.** Importing
  the pages into a new document makes each an object, and that can be
  linearized.
- **Memory** grows with the file, which is built whole. A caller that cannot
  afford that saves without linearizing.
- **What a reader saves by it is the reader's doing.** `make linear-ranges` has
  pdf.js fetch by byte ranges to draw page 1 of the 238 linearized sample files
  of 256 KiB or more: it takes 59% of them, and 58% of their sources. It takes
  the same 59% of `qpdf`'s linearization of those files.

`make linear` linearizes the sample files; `make linear-check` asks qpdf to
check each one and compares what PDFium and pdf.js read. Of 3,836 files that
open, 3,807 are linearized and 29 refused (11 encrypted, 10 weakly encrypted,
6 with no usable page tree, 1 unreadable, 1 encrypted in a way not written).
qpdf finds no fault in 3,804. One of the others is a damaged file with a page
that has no `/MediaBox`, and two have encrypted attachments, for which qpdf asks
a password, as it does of their sources. PDFium reads every page the same, and
pdf.js all but three, listed in `tools/linear/expected-pages.txt`.

## Merging, splitting and moving pages

A split is a new document with some pages imported into it, and a merge one
with all the pages of each document imported in turn. A new document is loaded
from the smallest file there is, so it is changed and saved like any other.

A page tree that is changed is rewritten as one node holding every page, each
with what it used to inherit written on it.

**Copying.** Each object a page refers to is copied once per call, under a new
number. What must not be followed, the pages left behind, the nodes of the page
tree and the catalog, becomes null, so nothing of a page left behind is in the
result. So take all the pages wanted from one document in one call.

**What the document says about pages** is carried by its own rules:

| What | What comes | A shared name |
| --- | --- | --- |
| Form fields | Fields with a widget on a taken page, and only those widgets | Renamed, or refused |
| Named destinations | Those on a taken page; links follow | Renamed, kept as the destination's, or refused |
| Outline items | Those leading to a taken page, and their parents | None to share |
| Page labels | Each page keeps its own | None to share |
| Layers | Those the pages use | Kept apart, or joined |
| Structure tree | Elements with content on a taken page | Role and class names and IDs: renamed, kept, or refused |
| Attachments | With all the pages | Renamed, left behind, or refused |
| Scripts of the document | With all the pages, or with form fields | Renamed, left behind, or refused |
| Article threads | The beads on taken pages, as a ring of their own | None to share |

With all the pages, every outline item and layer comes, and the form even when
no field does. Renaming adds `_2`, `_3` and so on. A refused collision is found
before anything is changed.

Some choices that the format leaves open:

- A destination that gives its page as a number is read by viewers as a page of
  the same file, so it is rewritten to name the copy of that page.
- A source may tag its pages without a parent tree entry for them. The result
  has a parent tree, and readers look there, so those pages are given entries
  from the marked content the elements name.
- A custom role with no mapping means itself. Where one document uses a name so
  and the other maps it, the incoming one is renamed.
- Where both forms have a default resource of one name for different things,
  the incoming one is renamed, and the incoming `/DA` strings with it. Streams
  in them, such as an embedded font's program, are compared by their
  dictionaries and bytes, decoded where they are written differently; bytes an
  image filter still holds, or that cannot be decoded, count as different.

**What a document says of itself** there is one of, so the destination's stands
where it has one, and a `GPDF_DIAG_IMPORT_*` diagnostic says what was left
behind:

- **Information and XMP** come together, to a destination with neither: taken
  apart, the two records would disagree.
- **Viewer preferences** come one by one. `/PrintPageRange` names pages by
  number, so only all of them into an empty document bring it.
- **The open action** comes if it leads to a page taken. One that is not a
  jump, and the document's other actions, come only with all the pages.
- **Output intents** say what color the pages are in, so they come with any.
- **An XFA form** describes a whole form and cannot be joined with another.

Locked documents are refused, and pages taken from an encrypted document are
not encrypted unless the destination is saved that way.

`make assemble` merges each sample file with the one before it and splits each
off at its middle; `make assemble-check` shows the results to qpdf, PDFium and
pdf.js and compares pages, links, widgets, tags, labels and outlines with those
of the parts.

## Metadata

A file says what it is twice: the information dictionary and an XMP packet.
They are read apart, because either can be the stale one, and a comparison says
which fields differ and which only one record has. Dates are compared as
instants, to the precision of the less precise; with no time zone on one side,
field by field. Setting a field writes both records and leaves the rest of
both. Nothing is taken from the clock, so the modification date is the
caller's to set.

The XMP is parsed with the DTD off and external entities refused. A packet
that cannot be read is reported when read, and replaced when metadata is set.
Where a property has alternatives in several languages, the default one is
read; several authors are one text joined with commas.

Every property of a packet can also be listed, with its namespace, its form and
its items, which is where a PDF/A claim or an application's own schema is read.
A structure is listed and not broken down: the packet is an ordinary stream,
and whoever needs the fields of one, as a PDF/A checker does for extension
schemas, has an XML parser to read it with.

Of the sample files, 53 have records that disagree. `make meta-check` holds
what is read to pdf.js and, for the XMP, to Python's XML parser, because
pdf.js takes no property written as an attribute. pdf.js does not show
associated files, annotation files or most actions, so those are also held to a
walk of the objects as qpdf reads them.

## Annotations

Every subtype of the standard is named; any other is `UNKNOWN`. Reading gives
the common entries and what the usual types add, and always the whole
dictionary, so nothing is lost by not being read. Changing writes only the
members asked for and leaves every other entry, known or not.

The types made are those a person marks a page with: notes, links, free text,
lines, shapes, text markup, stamps, carets, ink, popups and file attachments.
Widgets belong to form fields and are made with them. Redaction marks are
made; applying one, taking what is under it out of the page, is not done here.
Media, 3D and the printing types are read and changed, never made.

Nothing is drawn here. An appearance is a form XObject the caller supplies.
Changing what an annotation looks like without supplying one removes the old
appearance, which would otherwise show the old thing, and says so; a viewer
then draws it from the entries. Moving or sizing it keeps the appearance, which
is fitted to the rectangle.

Removing one removes its popup, and replies to it stay as replies to nothing.
An annotation written inline in the page's array is changed there. A page
written inside its parent in the page tree is made an object of its own by the
first change to its annotations, since other things must be able to name it.

`make annot` and `make annot-check` show each sample file's annotations to
pdf.js, and a copy with one of each made type added to pdf.js and PDFium. Where
an annotation has no appearance pdf.js reports the rectangle it would draw, not
the one in the file: the check allows for that and holds PDFium to the file's.

## Forms

A field is a node of the tree with a value: one whose kids have no names of
their own, or none at all. `/FT`, `/Ff`, `/V`, `/DV` and `/MaxLen` are taken
from above where a field has none, and `/DA` and `/Q` from the form too.

Setting a text or choice value removes the widgets' appearances, which would
show the old value, and sets `/NeedAppearances`. Keeping the old drawing would
let a reader that ignores the flag show a value the file no longer holds; such
a reader shows an empty box instead. A check box or radio button already has a
drawing for each state, so only `/V` and `/AS` change.

A field made here is a field object with a widget object for each place. A
button's appearances are a filled square and nothing: enough for its states to
exist, and no drawing of text is needed. `/XFA` is left as it is and reported:
a reader that runs it shows the XFA's values, not these.

Field values and annotations travel separately, each by its own pair of
functions, and one file may hold both. Importing values sets the fields the data
names and counts those it cannot. Scripts in the data are not taken. A document
type definition in XFDF is skipped, and nothing it declares is used.

An annotation in FDF is its PDF dictionary (12.7.7.3.4), so it goes with what it
refers to, appearances and attached files included. Left behind are the types
FDF does not take, actions and destinations, and anything that would bring a
page or the catalog along. XFDF names entries one by one, so it carries only
what Adobe's XFDF 3.0 has a name for. Not carried: an appearance, for which the
text says only that it is base64 and not what of; a link, which FDF leaves out
too and which is navigation, not a comment; rich text that is not XML; and
colors other than RGB, written as their RGB equivalent.

An imported annotation with the name of one on its page takes its place and its
object number, so replies to the old one reply to the new: a name is unique on
its page.

`make forms` sets every field of the sample files' forms, and
`make forms-check` asks qpdf, PDFium and pdf.js what each then holds.
It also checks FDF and XFDF against pdftk, a second implementation: pdftk fills
each original with the values exported here, and the values pdftk exports are
imported here. The differences are listed with their reasons in
`tools/forms/expected.txt`; none is one of this library's. That covers field
values only. No second implementation of annotation exchange has been run
against it, so it is checked against the specifications' text and by reading
back what is written.

## Signatures

Verifying a signature answers two questions and keeps them apart: whether the
bytes it covers are the bytes that were signed, and whether it verifies with the
signer's certificate. Whether that certificate is to be trusted is asked
separately, as is what later revisions changed (both below).

`/ByteRange` says which bytes were signed, and the file says it, so it is not
believed. It must be two ranges, the first from the start of the file, and what
is left out must be exactly the hexadecimal string `/Contents` of the signature
dictionary the field holds: that object is read again where the
cross-reference table puts it, and the string found has to start and end where
the gap does. A gap that leaves out more, or some other string, or the
`/Contents` of another object, is refused. In a file that had to be repaired
nothing is checked, because where things are in it is a guess. A signature that
verifies and does not reach the end of the file says so.

`adbe.pkcs7.detached` and `ETSI.CAdES.detached` are read as CMS by the
certificate library, with exactly one signer. `adbe.pkcs7.sha1` and
`adbe.x509.rsa_sha1` are verified and reported weak. A document time-stamp
(`ETSI.RFC3161`) is a token whose imprint is of the covered bytes, verified by
the certificate library; the first time-stamp over a signature's own value is
read too. Both report the time, what is wrong with the token and the
authority's certificate. SHA-1 is accepted there, since old files hold it, and
reported weak; MD5 is not.

A revision is what the file held after one save. Its length comes from the
chain of cross-reference sections, and a slice of the source of that length
loads as the document then was. A linearized file's two sections are one
revision.

What is listed is the signatures that are values of form fields. A usage-rights
signature that only the catalog's `/Perms` refers to is not one of them.

Nothing here reads the clock or the network. The time a signature claims is
reported as a claim.

`gpdf_doc_signature_trust()` builds a path from the signer's certificate to one
of the caller's anchors and has the certificate library check it for
revocation, at the caller's time. Certificates, CRLs and OCSP responses come
from the caller, the signature's own message (its certificates and revocation
fields, and Adobe's revocation attribute) and the `/DSS`'s `/Certs`, `/CRLs`
and `/OCSPs`; `/VRI` is not read. A certificate from the file may be on the
path; a revocation list signed by some certificate other than the issuer (an
indirect CRL, or a CA's separate key for lists) counts only where the caller
gave that certificate as evidence, since a file that could name the signer of
its own lists could call a revoked certificate good. The file does not say which certificate a
list or response is for, so each is offered for every certificate checked, and
believed only as far as its own signature goes. What is missing is in the
result's targets: the certificate, its issuer, the request and the URLs. A
path and no usable evidence is not trust, unless the policy says to fail soft,
and the report then says so. A time-stamp's time is not taken up as the time to
judge at unless the caller asks (`at_stamp`): it says nothing until the
authority is itself trusted. Asked, the authority's path is judged first, at the
caller's time or at that of a document time-stamp over it (below), and only if
it is trusted and unrevoked is the signer's path judged as of the time-stamp,
from the same evidence, by the certificate library's check of a past instant: a
certificate that has since lapsed, or was revoked afterwards, is good, and one
revoked by then is not. A time-stamp later
than the caller's time, or resting on SHA-1 or MD5, is not used.

### Document time-stamps (B-LTA)

With `at_stamp`, each document time-stamp is read as proof that the bytes it
covers existed at its time. It counts only if the rules above accept its
`/ByteRange` and gap, the token's imprint is of those bytes by SHA-256, SHA-384
or SHA-512, the token verifies with no problem or weakness, its time is not
later than the caller's, and its authority's path is trusted and unrevoked.

The time-stamps are taken from the one that covers most inward. One that no
accepted time-stamp covers is judged at the caller's time, as a signature is
today. Each other is judged at the time of the earliest accepted one that
covers it: its certificates must have been in force then and not revoked by
then, and may have lapsed or been revoked since. "Covers" means that all of its
revision, its own token included, ends before the later one's gap begins. So a
time-stamp that fails, is not trusted or is weak is passed over, and the ones
under it are judged at the next accepted one that covers them, which may be too
late for them. One that claims a time after an accepted time-stamp over it, by
more than the policy's clock skew, is refused.

What an accepted time-stamp covers is then known to be that old: the signature
(judged no later than the earliest such time, and its own time-stamp's
authority at it), and the certificates, CRLs and OCSP responses in the `/DSS`
of the file as it was when the stamp was made, and in the signature and tokens
under it. The file is read again at that length to find them. Evidence appended
afterwards, or given by the caller and not also held there, carries no such
proof, and the certificate library then believes it only while the authority
that signed it is in force at the caller's time.

`document_stamps` and `document_stamps_refused` say how many were accepted and
how many were not.

Not done:

- Algorithms are not aged. A digest or key that is acceptable today is accepted
  for any time in the past, and a weak one (SHA-1, MD5, a short RSA key) is
  refused in a time-stamp even where it was sound when made. The other weak
  signature algorithms are the certificate library's to refuse.
- Only SHA-256, SHA-384 and SHA-512 imprints prove anything; SHA-224 and SHA-3
  time-stamps are refused.
- A document time-stamp that is not a signature field's value is not seen.
- `/VRI` is not read, and time-stamps held in CMS archive attributes (CAdES
  archive time-stamps) are not followed.
- The report does not say which time-stamp was refused or why;
  `gpdf_doc_signature_trust()` on that time-stamp's own index, and
  `gpdf_doc_signature_verify()`, do.
- Nothing is fetched or added: extending a file's chain is the caller's, with
  `gpdf_doc_add_evidence()` and a new document time-stamp.

`gpdf_doc_signature_changes()` reads the file as signed beside the file as it
is and finds every object that differs in what it says. The order of a
dictionary's entries, the spelling of a number or a string and the compression
of a stream are not differences: a save by a program that writes every object
again (PDFium does, on an incremental save with nothing edited) would
otherwise read as altering the page tree and the page content. A stream is
compared by the bytes it decodes to, and one that cannot be decoded to its end
must be stored as it was. Rules then walk the catalog, the pages
and the form and claim the differences they recognize, each permitted or not;
a difference no rule claims is unclassified, and so is an object the signed
file only referred to and a later save defines. What nothing refers to is
ignored. The level is the certification's (DocMDP), and 3 without one; fields
a `/FieldMDP` or a `/Lock` names are not to be filled. Content, resources, the
page tree and a signature already made may not change at any level. The
judgment is of objects, not of what a page looks like: an annotation that is
permitted may still cover what was signed, and what the signed file itself
could already swap (hidden layers, spare objects) is not looked for.

## Signing

A signature is added by appending (`sign.h`): the field, the signature
dictionary and, where one is shown, its appearance go into the change set, with
zeros where `/Contents` will be and ten-digit numbers in `/ByteRange`; the
update is written, and both are then written over in place.  The message is
certificate's: CAdES by default, or `adbe.pkcs7.detached`.  A signer elsewhere
takes two steps, and the signed attributes are made again from the file for the
second, so nothing is kept between them.

A signature field is made as one object with its widget, since Poppler finds no
signature in a field whose widget is apart.  After a certification only a field
the file already has is signed: the specification permits signing there, and
pyHanko refuses a field added for it.  A document time-stamp is the exception,
as PAdES has it: it follows any certification.

`gpdf_doc_add_evidence()` puts certificates, CRLs and OCSP responses into the
`/DSS`, keeping what it holds and adding nothing twice.  Each item must parse as
what it says it is, and is not otherwise judged.  Appended to a time-stamped
signature that makes PAdES B-LT, and a document time-stamp after it B-LTA.
Nothing is fetched, no `/VRI` is written, and signing adds no evidence of its
own.

A time-stamp comes from a function of the caller's, which carries the request
to an authority: the library has no network and no clock.  The request names
SHA-256, a random nonce and the authority's certificate, and an answer that
does not verify against it is refused.  Over a signature the token is added as
an unsigned attribute (PAdES B-T); as a document time-stamp it is the whole of
`/Contents`, under `/Type /DocTimeStamp`.

## Attached files

Files are listed from the `/EmbeddedFiles` name tree, every `/AF` the document
reaches (the catalog's, the pages', and those of XObjects, annotations and
structure elements), and file attachment annotations. Every name in the tree is
listed; a file met again elsewhere is not. Finding the associations means
reading the whole document, once. A file kept outside the document is listed with no bytes and never opened. The
size and checksum a file states are returned and not checked.

Where attachments alone are encrypted and no password is given, the rest of
the file can still be changed and saved: the attachments' bytes are written as
they are, under the encryption dictionary and identifier they were made with.
Before revision 5 each object's key goes by its number, which a save keeps and
linearizing does not, so linearizing such a file is refused.

Attaching writes the name tree as one node. Detaching takes a file out of the
tree, every `/AF` and the annotations, and deletes its bytes unless another
name holds them. A page written inside its parent is made an object of its own
where an annotation must be taken from it.

## Actions and sanitizing

Nothing in a document is run or followed. `gpdf_doc_action()` lists what asks a
viewer to do something: the opening action, document scripts, `/AA` entries,
the actions of links, widgets and outline items, and what follows each.
Listing also reports an XFA form, whose scripts are inside its XML and are not
listed, and PostScript XObjects. Both are kept as they are; sanitizing takes
XFA out and leaves PostScript.

`gpdf_doc_sanitize()` takes out classes of content: scripts, actions that reach
outside the file (and any of a kind not known), media, attachments, metadata,
streams kept in other files, and XFA. An action that goes takes what follows
it. Links and widgets stay, doing nothing. It does not read page content or
fonts, so it says nothing about what is inside them, and it is not redaction.

The removed objects are still in the bytes that were loaded, so a sanitized
document can only be written anew, and a signed one only if the caller lets the
signatures break. After a failure, part may be left: discard the document.

`make meta` writes a sanitized copy of every sample file, and `make meta-check`
asks pdf.js to find a script, attachment, address or metadata in any of them.

## Encryption

The standard password security handler, revisions 2 to 6, and the public-key
handler (`crypt.h`). Other handlers are reported and left locked.

- **An object is decrypted as it is parsed**, object streams before their
  members are read, so the rest of the library sees plaintext. Saving encrypts a
  copy on the way out.
- **A password is tried as the owner's and as the user's**, in the form the
  revision asks (SASLprep, or PDFDocEncoding) and then as the bytes given, since
  writers that skipped the preparation exist. A load with no password tries the
  empty one, which opens a file that restricts and does not hide.
- **A locked document is not an error.** It loads, says it is locked, and gives
  what is in clear. `gpdf_doc_authenticate` unlocks it later.
- **New encryption is revision 6, AES-256, and nothing else.** A file with
  weaker encryption is not saved with it again unless the caller asks
  (`keep_weak_encryption`), and one setting upgrades it.
- **Permissions are reported, not enforced**, and the owner password is not
  needed to remove encryption from a document the user password opened.
- **Appending keeps the encryption the file has**; a change of it needs a
  rewrite.
- **A signature's `/Contents` is left as it is**, being outside the encryption.
- **Randomness comes from `security`**, or from a function the caller gives,
  which makes the output repeat.

Revisions 2 to 4 follow ISO 32000-1 section 7.6, and revision 5 Adobe's
extension level 3. Revision 6 is specified in ISO 32000-2, which these
documents were not written from: its hash is implemented from published
descriptions of the algorithm, and checked by opening files qpdf encrypts and
by qpdf and MuPDF opening files encrypted here (`make crypt`,
`make crypt-check`).

### Public-key encryption

`/Filter /Adobe.PubSec` (ISO 32000-1, 7.6.4). The key is a digest of a random
20-byte seed and of the CMS messages that carry the seed, each message for the
recipients of one set of permissions. CMS itself is `certificate`'s
(`envelope.h`); the handler is in `src/crypt/pubsec.c` and `secure.c`.

- **A recipient gives a certificate and a private key.** The certificate picks
  the recipient entry by public information, so one private-key operation is
  done for each message that names it. The first message that opens is used.
- **Every failure that could depend on a secret is one result**,
  `GPDF_ERR_MISMATCH`, with no diagnostic of its own: no recipient, a wrong
  key, an altered message, or a content that is not exactly 24 bytes (which is
  all a wrong key that passes the CBC padding check could give). A CMS
  algorithm not done is `GPDF_ERR_UNSUPPORTED`, which is public information.
  Nothing authenticates the messages or the document's ciphertext, so a program
  that opens what others send must not show them the outcome (`crypt.h`).
- **Written: `adbe.pkcs7.s5`, AES-256, `/DefaultCryptFilter`**, with AES-256-CBC
  EnvelopedData. An RSA recipient gets PKCS #1 v1.5 key transport unless OAEP is
  asked for, v1.5 being what readers in the field expect. Bit 13 of the permissions is
  set: clear, it asks an ISO 32000-2 reader for ISO/TS 32004's integrity code.
- **The permissions are read and written most significant byte first.** ISO
  32000-1 says least significant first; pyHanko and PDFBox both do the
  opposite, and read as the text says their permissions are nonsense.
- **The AES-256 key is made with SHA-256**, where ISO 32000-1 has SHA-1 for the
  methods it knows. This is ISO 32000-2's, which these documents were not
  written from, as the other implementations do it.
- **A crypt filter's `/Length` is in bits** (ISO 32000-1, Table 25, for this
  handler); a value from 5 to 16 is taken as bytes.
- **Refused as not understood:** another `/SubFilter` or `/Filter` name, and
  crypt filters in use that differ from one another. A stream naming a crypt
  filter of its own with its own recipients is not supported.
- **Weak**, so kept on a save only when asked: versions before 5, and a message
  whose content is RC4, RC2, DES or Triple DES, as PDFBox 3.0 writes.

Checked both ways against pyHanko 0.38 and PDFBox 3.0 (`make pubsec-peers`,
`make pubsec`, `make pubsec-check`). Each reads every RSA file written here,
OAEP ones included. Neither opens the elliptic-curve one: PDFBox does RSA key
transport only, and pyHanko needs the ephemeral key's curve stated, which RFC
5753 lets a sender leave out and `certificate` does. OpenSSL opens that
message, and files pyHanko writes with key agreement open here.

## Filters

- **Decoded here:** Flate and LZW (through `compress`), ASCII85, ASCIIHex,
  RunLength, and the TIFF and PNG predictors. **Handed over encoded:**
  CCITTFax, DCT, JBIG2 and JPX. **Not written yet:** encoding, which comes with
  the writer.
- **Damaged data gives what can be recovered**, with a diagnostic, for every
  decoded filter: data that ends early, a wrong checksum, a bad character part
  way. Data of which nothing comes out is refused.
- **A limit gives nothing.** What a bomb had produced when it was stopped is not
  the stream.
- **A chain is bounded as a whole.** Every step is held to the stream limit, to
  the expansion ratio measured against the stored length, and to what is left of
  the document's total.
- **The inline-image names** (`Fl`, `A85` and the rest of Table 94) are accepted
  on any stream and reported. The specification reserves them for inline images;
  qpdf reads them elsewhere, and the sample files use them.
- **Checked against other code:** the tests decode streams Ghostscript encoded
  (`tools/filters/make_vectors.py`). Once, on the sample files, 20,521 streams
  decoded byte for byte as qpdf 12.2.0 decodes them. One differed, in a
  deliberately damaged file: an ASCII85 group above 2^32 - 1, which is an error
  here and wraps around in qpdf. The bytes before it agree.

## Hostile input

Every number in a file is chosen by whoever wrote it. `GPDF_Limits` caps what
reading one may cost, and a filter chain is bounded across the whole chain, not
per filter.

## Specifications

ISO 32000-1:2008 (PDF 1.7) is the base text, read with the published errata to
ISO 32000-2 and the Arlington PDF model. Where a later edition changes a rule,
the code says which it follows. `tools/specs/fetch.sh` fetches the exact files
this design is read against. XFDF is read against Adobe's XML Forms Data
Format Specification 3.0 (2009), which ISO 19444-1 standardizes; the standard
itself was not read.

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
| pdftk (pdftk-java) | 3.3.3 | GPL-2.0-or-later |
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

## Checking against PDF/A

`gpdf_check()` (check.h) reads a document and lists what breaks which
clause of ISO 19005-1 at level A or B, of ISO 19005-2 or ISO 19005-3 at level
A, B or U, or of ISO 19005-4 and its levels e and f. It does not say that a document conforms: the report's
rules say which requirements it looks at, which need a library that reads font
programs (`gpdf_check_report_add()` is how one adds what it finds), and which
nothing here looks at. Under parts 2 and 4 an embedded file that claims part 1
or 2, or under part 4 plain part 4, is checked at the level it claims, two
documents deep.

From part 2 the names of fonts, colorants, structure types and the role map
are UTF-8. The fonts and colorants are those of the resource dictionaries of
the streams that are read, painted with or not, and those painted with; a
composite font answers by its descendant's name and not its own.

The text of the standard is not at hand, so each rule was established by
behavior: veraPDF's verdicts on its own test files, and the description it
gives of each rule, restated here in other words. Where the two read a file
differently:

- A trailer's `ID` is asked, from part 2, to be two strings that are not
  empty. veraPDF accepts an array of one string, and one whose first string is
  empty; ISO 32000-1 14.4 defines the entry as two byte strings. Part 1 asks
  only that the entry is there, as veraPDF reads it.
- A `colr` box's method is taken from the box. veraPDF reports a method of 0
  for one test file whose boxes say 1.
- Colors painted inside a soft mask are not held to the output intent, being
  never shown. veraPDF does the same.
- A metadata stream holding bytes that are not UTF-8, or a NUL, cannot be
  parsed. veraPDF reads past them.
- A property of the XPath type may be any text. veraPDF compiles it.

### What is read

A font is read when text is shown with it, in any rendering mode, not when `Tf`
or a graphics state selects it. Text in a form XObject may be shown with the
font in force where the form is painted. All of a Type 3 font's glyph
procedures are then read, but a glyph's transparency counts only for a page
that shows its code. In a procedure begun with `d1` the operators that set a
color or a rendering intent are passed over, the glyph's color being the
text's. Part 1 asks the CIDToGIDMap rule only of text that is rendered.

Each of these was settled on generated files that vary one thing.

Under parts 2 and 4 a page is transparent for what it paints: a fill, a
shading, an XObject or a glyph under a `ca` below 1, a stroke under such a
`CA`, or either under a blend mode or a soft mask; a transparency group and an
image with a soft mask count wherever they are painted. Setting the state and
painting nothing does not. A form takes its caller's state and color, so one
that sets no color paints in DeviceGray when its caller set none. veraPDF
differs in three cases, and what is reported here follows ISO 32000: it does
not count an inline image drawn under a `ca` below 1, a form's stroke under
its caller's `CA`, or the graphics state of a shading pattern.

### Painted more than once

A form XObject is judged in the state it is painted in, not only the first:
the colors set or left unset, the overprinting and the color space it is of,
alpha, blend mode and soft mask, the text rendering mode and font, the
blending space and output intent of the page, whether it is being read as a
soft mask, and, where it has no resources of its own or takes a name from
them, the caller's resources. The same is asked of a tiling pattern, of an
image, whose device space means what the caller's default spaces say, and of
the glyph procedures of a Type 3 font, which paint in the state their text is
shown in. An image mask paints in the current color as a fill does. What a
form makes transparent is so for every page that paints it.

veraPDF judges a form, and an image, as first painted and passes over the
rest, so a file that paints one harmlessly and then not is passed by it and
reported here; ISO 32000-1 8.10.1 has a form painted with the graphics state
in force at that moment.

The work is bounded. A state already judged is not judged again, nothing is
judged within itself, and one object is judged in at most 32 states; a file
has at most 4096 judgments beyond each object's first, decoding at most 64 MiB
for them, which is not counted against the document's own decoding limit.
Streams painted from within one another are followed 256 deep. Past these the
rest goes unjudged and unreported. PDF/UA reads a form once for each of tagged,
artifact, both and neither, under up to four callers' resources where it has
none of its own.

Two ICC profiles are compared as far as the size each states.

A date of the information dictionary that gives a zone and no seconds, such
as `D:202001020304Z`, is the same as the XMP's `2020-01-02T03:04Z`. veraPDF
reports the two as differing.

A file specification with an embedded file is a dictionary with `EF` whose
`Type` says so, or whose `EF` holds a stream under `F` or `UF`. veraPDF instead
takes those of type `Filespec` and those the name tree of embedded files lists:
it passes an attachment that an annotation or an `AF` entry names and that
states no `Type`, which is reported here.

A 3D annotation's stream, given directly or by a 3D reference dictionary, has
its `ColorSpace` held to the output intent. Part 1 asks a linearized file, one
whose `/L` is still its length, for the same `ID` in the first page's trailer
as in the main one, where the main one has it. Its XMP value types are those of
2004: `Font`, `Colorant`, `Marker`, `Media`, `ProjectLink`, `Time`, `Timecode`
and the three stretch parameters came later.

### Levels and parts

Each level has its own list of rules: level B's is without what U and A ask,
and a finding for a rule a level does not ask is refused. PDF/A-3 is PDF/A-2
but for embedded files, which may be of any kind. It asks instead that each
file specification states how the file is related (`/AFRelationship`), that
an `/AF` entry names it (the catalog's, a page's, an annotation's, an
XObject's, a structure element's or a marked-content property list's), and that
an embedded file's stream states a MIME type. A specification that says it is
one is asked, whether or not anything refers to it, and one written inside
another object cannot be named by any entry.

Level A adds that the document says it is tagged, has a structure tree, that
its structure types are standard or role mapped to standard ones, and that its
`/Lang` entries are empty or language tags. That is all veraPDF asks of the
tree; whether the content is tagged as it should be is not asked. The role map
is read as veraPDF reads it, which differs from PDF/UA's reading: it is
followed no further than the first standard type reached, and part 1 does not
report a circle that starts from a standard type.

Part 4 is numbered differently and is built on PDF 2.0. Its rules have their
own table (`pdfa4_rules.inc`); where one is a rule of part 2 under another
number, the check finds it under part 2's and `pdfa_parts.c` renames it, so a
caller adding a finding uses the numbers of the report's own level. Part 4
drops the limits on sizes, the rules about schemas in XMP, about signatures and
rendering intents. It adds that there is no `Info` without a `PieceInfo`, that
`ActualText` holds no private use code point, and that a name a content stream
uses is defined by that stream's own resources. A page may have an output
intent of its own, and a page's or isolated group's blending space says what
DeviceRGB and DeviceCMYK mean. Level e allows 3D artwork, level f wants
embedded files and allows them to be of any kind. `gpdf_doc_set_pdfa()` writes
the identification of part 4, with its `pdfaid:rev`; a producer also has to
leave out the information dictionary.

A name that no resource dictionary defines, not even one around the stream, is
no finding under parts 2 and 3: veraPDF reports only what the missing name
leaves in use.

Two rules differ by part where the numbering does not show it. Only part 1 asks
for one space between the numbers of a cross-reference subsection header.
Parts 2 and 3 refuse `DestOutputProfileRef` in a PDF/X output intent, part 4 in
any.

Part 1 is built on PDF 1.4 and has numbers of its own too
(`pdfa1_rules.inc`, renamed the same way). It forbids what the later parts
constrain: transparency in any form, embedded files, LZW, optional content,
cross-reference streams and OpenType font programs. Its limits are those of
PDF 1.4 (strings of 65535 bytes, reals up to 32767, arrays of 8191, DeviceN of
8). It asks that the information dictionary and the XMP say the same: a date
there needs its `D:`, and the XMP's is a whole date or a time to the second.
Its XMP is that of 2004, without the camera raw, dynamic media and auxiliary
Exif schemas, and with a few types that later changed. Level A's standard
structure types are those of PDF 1.4.

### Metadata

Every metadata stream that an object reached from the trailer names is read as
XMP, not the catalog's alone; a stream that does not say it is metadata of
subtype XML is not one. A property must be of a predefined schema or of
one an extension schema describes, in the same packet or the catalog's, and
must have the type given there.

The predefined properties are not those of the XMP Specification of January
2004 alone: veraPDF also accepts the schemas the June 2005 edition added, such
as Camera Raw and Dynamic Media, and that is what is done here
(`src/doc/pdfa_xmp_schemas.inc`). Both editions are pinned in
`tools/specs/sources.txt`. What a value of each type may look like was also
taken from veraPDF's verdicts, and is looser than the editions say for some: a
date is numbers of any length in the places of ISO 8601's, and a rational is
any text.

A packet with more than 4096 names in one place, or past a limit of the XML
parser, is too large to judge, and nothing is reported about it.

Objects inside object streams have no header or `endobj` of their own, so the
rules about how those are written do not apply to them. A document made or
changed in memory is checked as to what it holds; the rules about bytes apply
only to the file it was loaded from.

## Checking against PDF/UA

`gpdf_check()` with `GPDF_CHECK_PDFUA_1` lists what breaks which clause of ISO
14289-1, the same way. As with PDF/A, the standard's text is not at hand: each
rule was established by veraPDF's verdicts and descriptions. The rules are
numbered as veraPDF numbers them. Those numbered from 101 are what only a
person can judge, listed so that a report says what it has not looked at.

The rules are in three parts: the document as a whole (`src/doc/check_ua.c`),
the structure tree (`check_ua_tree.c`) and what the pages draw
(`check_ua_content.c`). The rules about fonts, optional content and reference
XObjects ask what PDF/A-2's ask and are taken from that check.

What it takes for content to be tagged, or to have a language:

- Content is tagged when a marked-content identifier around it leads, through
  the stream's own `StructParents` entry, to an element of the parent tree. A
  form XObject is read where it is painted and takes from there whether it is
  tagged or an artifact, but no language.
- A sequence is what `BMC` or `BDC` and its `EMC` bracket, within one page's
  content or one form. One that is never closed marks nothing, as veraPDF
  reads it. veraPDF also passes over the closed sequences written after it;
  they are whole, and are counted here.
- Text has a language when the catalog states one, or a marked-content sequence
  around it, or the element it belongs to or one above. The text of an
  annotation's `Contents` or a field's `TU` needs the language of the catalog or
  of its own element, not one inherited.
- Pattern cells, Type 3 glyph procedures and annotation appearances are not
  read.

A table's cells are asked who heads them only where its cells make a rectangle
and some `TH` states no `Scope`. Then every `TD` names, in `Headers`, the `ID`
of one or more of the table's `TH` cells, and no other (7.5-1 when it names
none, 7.5-2 when it names one that is not there), and the first that does not
is the table's finding. A `TD` in the first place of the table, its first row
and first column, needs none: that corner commonly heads nothing and has
nothing over it. Where a `TH` stands does not otherwise excuse a `TD`.

The structure types `Div`, `Part` and `NonStruct` are taken not to be there
when the rules ask what may hold what, though not when they ask what type an
annotation's element is.

Where this reads a file differently from veraPDF, or looks at less:

- A `RowSpan` or `ColSpan` of 0 or less covers no place, so such a table is
  found irregular where that leaves a gap. veraPDF stops with an internal error
  on many such tables, giving no report at all, and passes some that are left
  with a gap, such as a column whose first cell spans no row.
- A table whose cells do not make a rectangle gets one finding, that of the
  first cell or row found wrong, taken in the order written; which it is was
  settled on generated tables, all judged alike in one set of 3,000 and all but
  one, with a `RowSpan` of 0, in another. A table's height is what the cells
  starting in its first column span, as its width is what those starting in
  its first row do. A table is laid out to about a million places; a larger one
  is not judged.
- `Headers` and `ID` are byte strings and are compared as bytes. veraPDF
  compares them as text, so that a name written in UTF-16 or with a UTF-8 mark
  finds an `ID` written without.
- An empty string is a string like another: a `Headers` that holds one names a
  header, and a `TH` whose `ID` is empty is named by it. veraPDF does not let
  it name an empty `ID`, and where it is the only name not found, reports that
  the cell has no `Headers` (7.5-1) when it has one.
- An annotation's rectangle is read with its corners in either order, as ISO
  32000-1 asks. veraPDF takes a reversed one to be off the page.
- 7.21.6-2 also asks that the names in a TrueType font's `Differences` be in
  the Adobe Glyph List, which is not carried here.
- A structure element or annotation written inside another object, with no
  number of its own, is reported at the nearest numbered one.

### PDF/UA-2

`GPDF_CHECK_PDFUA_2` lists what breaks which clause of ISO 14289-2, numbered
as veraPDF numbers them, and which of the pairs of ISO/TS 32005's table of
containment: those have the clause `Table 5. Parent-Child`, or `-content` for a
parent that holds content of its own. Neither text is at hand. The document
is in `src/doc/check_ua2.c`, the structure tree in `check_ua2_tree.c`; the
pages are read by `check_ua_content.c`. The containment table is written by
`tools/ua2/containment.py`, which holds what was seen of each pair of types.

How it reads a file:

- An element's type is that of its namespace: the default and PDF 1.7's have
  ISO 32000-1's types, PDF 2.0's its own, and every name is standard in
  MathML's. A namespace's `RoleMapNS` is followed; the structure tree's
  `RoleMap` serves the default and PDF 1.7 namespaces. The type is the first
  standard one reached.
- `Div`, `Part` and `NonStruct` show what they hold to what holds them, and
  are still held themselves. An element of no standard type is not counted,
  nor is what it holds.
- A table's headers are asked only where some `TH` states no `Scope`, and of
  the first `TD` not connected to one.
- An annotation is an artifact when the element it belongs to, or one above,
  is `Artifact`.

Differences from veraPDF, and what is left:

- What needs a font program is listed as ::GPDF_CHECK_GLYPHS: 8.4.3-1,
  8.4.5.5.1-1 and 2, 8.4.5.6-1, 8.4.5.7-1 and 4, 8.4.5.8-1 and 2, and
  8.4.5.9-1. 8.4.5.7-2 also asks that `Differences` hold listed names only,
  which needs that list.
- 8.10.3.5-1, a description for what a signature's appearance draws as a
  graphic, is not checked. veraPDF asks it of what a page's content paints,
  text included, and passed every one; it asks nothing of what an annotation's
  appearance paints, marked, named by the structure tree or neither, in some
  900 files with signature widgets. There is no verdict of its to follow, and
  which part of an appearance is a graphic that needs words is not something a
  file says.
- Five pairs veraPDF describes as refused (`Annot-Part`, `Form-Part`,
  `Link-Part`, `Reference-Part`, `Quote-Div`) it was not seen to report, and
  they are not listed. They were tried both ways round, with and without
  content in either element, beside every type, through grouping elements, role
  maps and either namespace, and about annotations.
- A dictionary among an element's kids whose `Type` is neither an element's nor
  a content reference's is read as an element when it has an `S`, or neither
  `MCID` nor `Obj`; veraPDF passes over it and what it holds. One with no
  `Type` is an element to both, with an `MCID` or not.
- An element with no `P` is still counted among what its parent holds; veraPDF
  leaves it out of the containment table.
- An `RC` that refers to an object that is not there is the null object (ISO
  32000-1 7.3.10), so there is no rich text to compare. veraPDF reports
  8.9.2.3-2.
