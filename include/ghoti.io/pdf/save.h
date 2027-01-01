/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io PDF.
 *
 * Ghoti.io PDF is free software: you can redistribute it and/or modify it under
 * the terms of the GNU Lesser General Public License version 3 as published by
 * the Free Software Foundation.
 *
 * Ghoti.io PDF is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public License for more
 * details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file save.h
 * Writing a document out (ISO 32000-1, 7.5), in one of two ways.
 *
 * **Appending** (7.5.6) writes the file as it was loaded, byte for byte, then
 * the changed objects and a cross-reference section for them, of the same form
 * as the file's newest.  Signatures still cover what they covered.  Everything
 * the file held stays in it, **including what was deleted or replaced**: it is
 * no way to remove anything.  With nothing changed, the file comes back as it
 * was.  A document that had to be repaired cannot be appended to
 * (::GPDF_DIAG_SAVE_REPAIRED); finding that out reads every object.
 *
 * **Rewriting** writes the document anew.  What the trailer's `/Root` and `/Info` lead to is written and nothing else:
 * objects are numbered again from 1 in the order they are reached, earlier
 * revisions are gone, and stream data is copied as stored, with a `/Length`
 * that is right.  A damaged file is written as it was repaired.  An object that
 * cannot be read at all is written as null and reported
 * (::GPDF_DIAG_SAVE_OBJECT_LOST); in a document loaded `strict` it fails the
 * save.
 *
 * The same document and options give the same bytes, but for encryption, whose
 * randomness is GPDF_SaveOptions `random`'s.  Nothing is taken from a clock.  Of `/ID`, the first string is the file's own, and the second is made
 * from what is written unless GPDF_SaveOptions gives one.
 *
 * Saving does not keep what it read: as after gpdf_doc_trim(), every object the
 * document has given before is gone.
 */

#ifndef GHOTI_IO_GPDF_SAVE_H
#define GHOTI_IO_GPDF_SAVE_H

#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/crypt.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Take the next bytes of the file.  Any result but ::GPDF_OK stops the save,
 * which returns it.
 */
typedef GPDF_Result (*GPDF_Write)(void * context, const void * bytes,
    size_t length);

/** Which of the two ways. */
typedef enum {
  /** Append to a signed document, unless `break_signatures`; rewrite any
   * other. */
  GPDF_SAVE_AUTO = 0,
  GPDF_SAVE_REWRITE, ///< Write the document anew.
  GPDF_SAVE_APPEND,  ///< Add the changes to the end of the file.
  GPDF_SAVE_MODE_COUNT ///< Number of values; not itself one.
} GPDF_SaveMode;

/** How the file is put together. */
typedef enum {
  /** Object streams for a file of version 1.5 or later, else a table. */
  GPDF_STRUCTURE_AUTO = 0,
  /** A cross-reference table, and every object written by itself. */
  GPDF_STRUCTURE_TABLE,
  /** Object streams and a cross-reference stream; the version is raised to 1.5
   * if it is lower. */
  GPDF_STRUCTURE_STREAMS,
  GPDF_STRUCTURE_COUNT ///< Number of values; not itself one.
} GPDF_Structure;

/** What becomes of the document's encryption. */
typedef enum {
  /** An encrypted document stays so, with the same passwords and method, and
   * another stays plain. */
  GPDF_ENCRYPTION_KEEP = 0,
  GPDF_ENCRYPTION_REMOVE, ///< Write it plain.
  GPDF_ENCRYPTION_SET,    ///< Encrypt it as GPDF_SaveOptions `encrypt` says.
  GPDF_ENCRYPTION_COUNT   ///< Number of values; not itself one.
} GPDF_EncryptionMode;

/** How to save.  All zero is the default. */
typedef struct GPDF_SaveOptions {
  GPDF_SaveMode mode;
  /** Of a rewrite; appending keeps to the file's. */
  GPDF_Structure structure;
  /** Rewrite as a linearized file (ISO 32000-1, Annex F), which shows its
   * first page before all of it has arrived.  It has cross-reference tables
   * and no object streams, so ::GPDF_STRUCTURE_STREAMS and ::GPDF_SAVE_APPEND
   * with it are ::GPDF_ERR_INVALID.  A document with no page, or with a page
   * that is not an object of its own or is in the tree twice, or with a damaged
   * page tree, is refused
   * (::GPDF_DIAG_SAVE_LINEARIZE, ::GPDF_ERR_UNSUPPORTED), and a signed one is
   * not appended to in its place (::GPDF_DIAG_SIGNED).  The file is built in
   * memory before the first byte is written. */
  bool linearize;
  /** Compress with Flate each stream that has no filter, where that is smaller.
   * Metadata streams are left readable. */
  bool compress_streams;
  /** The Deflate level of every stream the save compresses, its object and
   * cross-reference streams among them: 0 for the default, which is 6, or 1,
   * the quickest, to 9, the smallest.  A stream kept as it was read is not
   * compressed again.  Any other value is ::GPDF_ERR_INVALID. */
  int compression_level;
  /** Rewrite a signed document, whose signatures will no longer verify. */
  bool break_signatures;
  /** The second string of `/ID`, and the first of a file that has none; NULL to
   * make it from the content. */
  const uint8_t * id;
  size_t id_length; ///< Its length.
  /** Only a rewrite can change the encryption. */
  GPDF_EncryptionMode encryption;
  /** The passwords and permissions of ::GPDF_ENCRYPTION_SET. */
  const GPDF_EncryptOptions * encrypt;
  /** Write, under ::GPDF_ENCRYPTION_KEEP, with a method that is weak (see
   * GPDF_Encryption `weak`). */
  bool keep_weak_encryption;
  /** Where keys, salts and initialization vectors come from; NULL for the
   * system's generator.  Encrypted output is the same from one save to the
   * next only if this is. */
  GPDF_Random random;
  void * random_context; ///< Passed to it.
} GPDF_SaveOptions;

/**
 * Write a document out, with its changes.
 *
 * What may be refused is found before the first byte is written, so a refusal
 * writes nothing.  After ::GPDF_ERR_OOM, ::GPDF_ERR_IO or an error of `write`, what
 * was written is part of a file.
 *
 * @param doc The document.
 * @param options How, or NULL for the default.
 * @param write Takes the bytes.
 * @param context Passed to it.
 * A document whose attachments alone are encrypted can be saved without the
 * password, its attachments' encrypted bytes written as they are, while the
 * encryption is kept.  Adding or changing an attachment then needs the
 * password, and so does linearizing a file of a revision before 5.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_MISMATCH for an encrypted document no password
 *   has opened (crypt.h), except as above; ::GPDF_ERR_UNSUPPORTED for appending with another
 *   encryption (::GPDF_DIAG_SAVE_ENCRYPTION), for keeping a weak one unasked
 *   (::GPDF_DIAG_SAVE_WEAK), for a rewrite of a signed one without `break_signatures` (::GPDF_DIAG_SIGNED),
 *   for appending to a repaired one (::GPDF_DIAG_SAVE_REPAIRED), or for an
 *   object in a filter that is not decoded; ::GPDF_ERR_CORRUPT;
 *   ::GPDF_ERR_LIMIT; ::GPDF_ERR_OOM; ::GPDF_ERR_IO; ::GPDF_ERR_INVALID; or
 *   what `write` returned.
 */
GPDF_API GPDF_Result gpdf_doc_save(GPDF_Doc * doc,
    const GPDF_SaveOptions * options, GPDF_Write write, void * context);

/**
 * gpdf_doc_save() into memory.
 *
 * @param out Receives the file; free it with the free_fn of the allocator the
 *   document was loaded with.
 * @param out_length Receives its length.
 */
GPDF_API GPDF_Result gpdf_doc_save_to_memory(GPDF_Doc * doc,
    const GPDF_SaveOptions * options, uint8_t ** out, size_t * out_length);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_SAVE_H
