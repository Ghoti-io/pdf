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
 * @file annotation.h
 *
 * The annotations of a page (ISO 32000-1, 12.5): reading every type, and
 * adding, changing and removing them.
 *
 * GPDF_Annotation holds what the types have in common and what each of the
 * usual ones adds; `dictionary` holds the whole of it, the entries not read
 * among them, and they are kept whatever is changed.  Text is UTF-8 and dates
 * are in the form of metadata.h.
 *
 * Nothing is drawn: an appearance is a form XObject the caller supplies.
 * A widget belongs to a field, so form.h makes it.  A page written inside its
 * parent in the page tree is made an object of its own by a change to its
 * annotations.
 */

#ifndef GHOTI_IO_GPDF_ANNOTATION_H
#define GHOTI_IO_GPDF_ANNOTATION_H

#include <ghoti.io/pdf/attach.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/outline.h>
#include <ghoti.io/pdf/page.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The type of an annotation, its `/Subtype`. */
typedef enum {
  GPDF_ANNOT_UNKNOWN = 0, ///< One that is none of these; `subtype` says.
  GPDF_ANNOT_TEXT,        ///< A note.
  GPDF_ANNOT_LINK,
  GPDF_ANNOT_FREE_TEXT,
  GPDF_ANNOT_LINE,
  GPDF_ANNOT_SQUARE,
  GPDF_ANNOT_CIRCLE,
  GPDF_ANNOT_POLYGON,
  GPDF_ANNOT_POLYLINE,
  GPDF_ANNOT_HIGHLIGHT,
  GPDF_ANNOT_UNDERLINE,
  GPDF_ANNOT_SQUIGGLY,
  GPDF_ANNOT_STRIKE_OUT,
  GPDF_ANNOT_STAMP,
  GPDF_ANNOT_CARET,
  GPDF_ANNOT_INK,
  GPDF_ANNOT_POPUP,
  GPDF_ANNOT_FILE_ATTACHMENT,
  GPDF_ANNOT_SOUND,
  GPDF_ANNOT_MOVIE,
  GPDF_ANNOT_WIDGET,
  GPDF_ANNOT_SCREEN,
  GPDF_ANNOT_PRINTER_MARK,
  GPDF_ANNOT_TRAP_NET,
  GPDF_ANNOT_WATERMARK,
  GPDF_ANNOT_3D,
  GPDF_ANNOT_REDACT,
  GPDF_ANNOT_PROJECTION,
  GPDF_ANNOT_RICH_MEDIA,
  GPDF_ANNOT_TYPE_COUNT ///< Number of types; not itself one.
} GPDF_AnnotationType;

/** Which members of a GPDF_Annotation to write, for adding and changing. */
typedef enum {
  GPDF_ANNOT_SET_RECT = 1u << 0,
  GPDF_ANNOT_SET_FLAGS = 1u << 1,
  GPDF_ANNOT_SET_CONTENTS = 1u << 2,
  GPDF_ANNOT_SET_NAME = 1u << 3,
  GPDF_ANNOT_SET_TITLE = 1u << 4,
  GPDF_ANNOT_SET_SUBJECT = 1u << 5,
  GPDF_ANNOT_SET_MODIFIED = 1u << 6,
  GPDF_ANNOT_SET_CREATED = 1u << 7,
  GPDF_ANNOT_SET_ICON = 1u << 8,
  GPDF_ANNOT_SET_COLOR = 1u << 9,
  GPDF_ANNOT_SET_INTERIOR_COLOR = 1u << 10,
  GPDF_ANNOT_SET_BORDER = 1u << 11,  ///< `border_width`, `border_style`.
  GPDF_ANNOT_SET_OPACITY = 1u << 12,
  GPDF_ANNOT_SET_REPLY = 1u << 13,   ///< `in_reply_to`, `reply_type`.
  GPDF_ANNOT_SET_OPEN = 1u << 14,
  GPDF_ANNOT_SET_QUADS = 1u << 15,   ///< Markup, link and redaction.
  GPDF_ANNOT_SET_VERTICES = 1u << 16, ///< Polygon and polyline.
  GPDF_ANNOT_SET_LINE = 1u << 17,     ///< Line.
  GPDF_ANNOT_SET_LINE_ENDINGS = 1u << 18, ///< Line and polyline.
  GPDF_ANNOT_SET_INK = 1u << 19,          ///< Ink.
  GPDF_ANNOT_SET_DESTINATION = 1u << 20,  ///< Link.
  GPDF_ANNOT_SET_URI = 1u << 21,          ///< Link.
  GPDF_ANNOT_SET_DEFAULT_APPEARANCE = 1u << 22, ///< Free text and redaction.
  GPDF_ANNOT_SET_QUADDING = 1u << 23,           ///< The same.
  GPDF_ANNOT_SET_APPEARANCE = 1u << 24,         ///< `appearance`.
  GPDF_ANNOT_SET_FILE = 1u << 25,               ///< File attachment.
  GPDF_ANNOT_SET_PARENT = 1u << 26              ///< Popup.
} GPDF_AnnotationField;

/** A color: none (transparent), gray, RGB or CMYK. */
typedef struct GPDF_AnnotationColor {
  unsigned count; ///< 0, 1, 3 or 4; 0 also where none is stated.
  double value[4];
} GPDF_AnnotationColor;

/** One stroke of an ink annotation: x and y in turn. */
typedef struct GPDF_AnnotationStroke {
  const double * points;
  size_t count; ///< How many numbers.
} GPDF_AnnotationStroke;

/**
 * An annotation.  A text the file does not state is NULL.  Adding and changing
 * take one too, with a GPDF_AnnotationField bit for each member to write; all
 * other members are then ignored.
 */
typedef struct GPDF_Annotation {
  GPDF_AnnotationType type;
  const char * subtype;             ///< `/Subtype` as written.
  GPDF_Ref ref;                     ///< Number 0 for one written inline.
  const GPDF_Object * dictionary;   ///< The whole of it.
  GPDF_Rect rect;
  uint32_t flags;                   ///< `/F`.
  const char * contents;
  const char * name;                ///< `/NM`, unique on its page.
  const char * title;               ///< `/T`; for a widget the field's own name.
  const char * subject;
  const char * modified;
  const char * created;
  const char * icon;                ///< `/Name`: a note's icon, a stamp's.
  GPDF_AnnotationColor color;       ///< `/C`.
  GPDF_AnnotationColor interior_color; ///< `/IC`.
  double border_width;              ///< 1 where none is stated.
  char border_style;                ///< `S`, `D`, `B`, `I` or `U`.
  double opacity;                   ///< `/CA`; 1 where none is stated.
  GPDF_Ref in_reply_to;
  const char * reply_type;          ///< `/RT`.
  GPDF_Ref popup;
  GPDF_Ref parent;                  ///< `/Parent`: of a popup or widget.
  bool open;
  bool has_appearance;              ///< Has a normal appearance.
  const char * appearance_state;    ///< `/AS`.
  const double * quads;             ///< `/QuadPoints`.
  size_t quad_count;                ///< How many numbers.
  const double * vertices;
  size_t vertex_count;              ///< How many numbers.
  bool has_line;
  double line[4];                   ///< `/L`.
  const char * line_endings[2];     ///< `/LE`.
  const GPDF_AnnotationStroke * ink;
  size_t ink_count;
  GPDF_Destination destination;     ///< A link's, also through a `GoTo`.
  const char * action;              ///< The type of its action, or NULL.
  const uint8_t * uri;              ///< A `URI` action's bytes, or NULL.
  size_t uri_length;
  const char * default_appearance;  ///< `/DA`.
  int quadding;                     ///< `/Q`: 0 left, 1 centered, 2 right.
  const char * file_name;           ///< A file attachment's.
  GPDF_Ref appearance;              ///< Input: a form XObject for `/AP` `/N`.
  const GPDF_AttachmentFile * file; ///< Input: the file of a file attachment.
} GPDF_Annotation;

/** How many annotations a page has. */
GPDF_API GPDF_Result gpdf_doc_annotation_count(
    GPDF_Doc * doc, size_t page, size_t * out);

/**
 * An annotation of a page, in the order of `/Annots`.  What it points to lasts
 * until another page's annotations are read, or the document is changed, saved
 * or trimmed.
 */
GPDF_API GPDF_Result gpdf_doc_annotation(
    GPDF_Doc * doc, size_t page, size_t index, GPDF_Annotation * out);

/**
 * Add an annotation of `annotation->type` to a page, after the others.
 *
 * `fields` must include the rectangle, and what the type cannot be without:
 * quads for the four text markups, a line, vertices, ink, a default appearance
 * for free text, a file for a file attachment, a destination or URI for a link,
 * a parent for a popup.  Without ::GPDF_ANNOT_SET_FLAGS it is made to print.
 *
 * @param doc The document.
 * @param page The page, from 0.
 * @param annotation What to add.
 * @param fields GPDF_AnnotationField bits.
 * @param index Receives where it is, if not NULL.
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for a member that is missing, does not
 *   belong to the type or is not of its form, with nothing changed;
 *   ::GPDF_ERR_UNSUPPORTED for a type that is not made (widgets, media, 3D and
 *   the unknown); otherwise as gpdf_doc_set().
 */
GPDF_API GPDF_Result gpdf_doc_annotation_add(GPDF_Doc * doc, size_t page,
    const GPDF_Annotation * annotation, uint32_t fields, size_t * index);

/**
 * Change members of an annotation.  A NULL text, or a zero count, takes the
 * entry out.  Where what it looks like changes and no appearance is given, its
 * appearance is removed as stale (::GPDF_DIAG_APPEARANCE_REMOVED); moving or
 * sizing the rectangle alone keeps it.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID; otherwise as gpdf_doc_set().
 */
GPDF_API GPDF_Result gpdf_doc_annotation_set(GPDF_Doc * doc, size_t page,
    size_t index, const GPDF_Annotation * annotation, uint32_t fields);

/**
 * Remove an annotation, with its popup.  Replies to it stay, as replies to
 * nothing.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID; ::GPDF_ERR_UNSUPPORTED for a widget,
 *   which belongs to a field; otherwise as gpdf_doc_set().
 */
GPDF_API GPDF_Result gpdf_doc_annotation_remove(
    GPDF_Doc * doc, size_t page, size_t index);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_ANNOTATION_H
