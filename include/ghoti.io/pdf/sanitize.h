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
 * @file sanitize.h
 *
 * What in a document asks a viewer to do something (ISO 32000-1, 12.6), and
 * taking it out.  Nothing here runs a script, follows a link or opens a file:
 * all of it is returned as data.
 *
 * Both look at what the trailer's `/Root` leads to, which is what a rewrite
 * keeps.  Both are ::GPDF_ERR_MISMATCH for a locked document
 * (crypt.h).
 */

#ifndef GHOTI_IO_GPDF_SANITIZE_H
#define GHOTI_IO_GPDF_SANITIZE_H

#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The kind of an action, its `/S`. */
typedef enum {
  GPDF_ACTION_JAVASCRIPT = 0, ///< `JavaScript`.
  GPDF_ACTION_LAUNCH,         ///< `Launch`: start a program or open a file.
  GPDF_ACTION_URI,            ///< `URI`.
  GPDF_ACTION_REMOTE_GOTO,    ///< `GoToR`: a page of another file.
  GPDF_ACTION_EMBEDDED_GOTO,  ///< `GoToE`: of an embedded file.
  GPDF_ACTION_SUBMIT_FORM,    ///< `SubmitForm`.
  GPDF_ACTION_IMPORT_DATA,    ///< `ImportData`.
  GPDF_ACTION_MEDIA, ///< `Rendition`, `RichMediaExecute`, `Movie`, `Sound`.
  /** One that stays within the document: `GoTo`, `Named`, `Hide`,
   * `ResetForm`, `SetOCGState`, `Thread`, `Trans` and `GoTo3DView`. */
  GPDF_ACTION_INTERNAL,
  GPDF_ACTION_UNKNOWN, ///< Any other.
  GPDF_ACTION_KIND_COUNT ///< Number of kinds; not itself one.
} GPDF_ActionKind;

/** What sets an action off. */
typedef enum {
  GPDF_TRIGGER_OPEN = 0, ///< `/OpenAction`: opening the document.
  GPDF_TRIGGER_SCRIPT,   ///< A document script, `/Names` `/JavaScript`.
  GPDF_TRIGGER_EVENT,    ///< An `/AA` entry; `event` is its key.
  GPDF_TRIGGER_ACTIVATE, ///< `/A` or `/PA`: a link, button or outline item.
  GPDF_TRIGGER_NEXT,     ///< `/Next`: after another action.
  GPDF_TRIGGER_COUNT     ///< Number of values; not itself one.
} GPDF_Trigger;

/** One action a document holds. */
typedef struct GPDF_Action {
  GPDF_ActionKind kind;
  GPDF_Trigger trigger;
  GPDF_Ref owner; ///< The object that holds it.
  const char * event; ///< The `/AA` key, or a script's name; else NULL.
  const char * type;  ///< Its `/S` as written.
  /** The script, address or file name it states, or NULL. */
  const char * target;
} GPDF_Action;

/** How many actions the document holds, one for each place one is held.
 * Listing them also reports an XFA form (::GPDF_DIAG_XFA), which holds scripts
 * that are not read, and a PostScript XObject (::GPDF_DIAG_POSTSCRIPT). */
GPDF_API GPDF_Result gpdf_doc_action_count(GPDF_Doc * doc, size_t * out);

/** The action at an index.  What it points to lasts until the document is
 * changed, saved or trimmed. */
GPDF_API GPDF_Result gpdf_doc_action(GPDF_Doc * doc, size_t index,
    GPDF_Action * out);

/** What gpdf_doc_sanitize() takes out. */
typedef enum {
  /** JavaScript actions, document scripts, scripts of other actions, and
   * XFA forms, which carry their own. */
  GPDF_SANITIZE_SCRIPTS = 1u << 0,
  /** Actions that reach outside the document: `Launch`, `URI`, `GoToR`,
   * `GoToE`, `SubmitForm`, `ImportData` and any of a kind not known, and the
   * base address of the catalog's `/URI`. */
  GPDF_SANITIZE_ACTIONS = 1u << 1,
  /** Media actions, and movie, sound, screen, 3D and rich media
   * annotations. */
  GPDF_SANITIZE_MEDIA = 1u << 2,
  /** Embedded files, their names and associations, file attachment
   * annotations and the portfolio. */
  GPDF_SANITIZE_ATTACHMENTS = 1u << 3,
  /** The information dictionary, XMP streams and private data of
   * applications (`/PieceInfo`). */
  GPDF_SANITIZE_METADATA = 1u << 4,
  /** Streams whose data is in another file, reference XObjects and OPI. */
  GPDF_SANITIZE_EXTERNAL = 1u << 5,
  GPDF_SANITIZE_XFA = 1u << 6, ///< XFA forms alone.
  GPDF_SANITIZE_ALL = (1u << 7) - 1
} GPDF_Sanitize;

/**
 * Take classes of content out of the document.  An action that is taken out
 * takes the actions after it (`/Next`) with it.  Link and widget annotations
 * stay, doing nothing.  Scripts inside page content and fonts, and what an
 * image or a font file holds, are not looked at.
 *
 * What is taken out is still in the bytes the document was loaded from, so
 * afterwards the document can only be rewritten: gpdf_doc_save() refuses to
 * append (::GPDF_DIAG_SAVE_SANITIZED), and refuses a signed document unless
 * `break_signatures`.
 *
 * @param doc The document.
 * @param classes GPDF_Sanitize bits, at least one.
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID; ::GPDF_ERR_UNSUPPORTED;
 *   ::GPDF_ERR_CORRUPT; ::GPDF_ERR_LIMIT; ::GPDF_ERR_OOM; ::GPDF_ERR_IO.
 *   After an error some of it may be left: free the document rather than save
 *   it.
 */
GPDF_API GPDF_Result gpdf_doc_sanitize(GPDF_Doc * doc, uint32_t classes);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_SANITIZE_H
