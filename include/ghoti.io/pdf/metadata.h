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
 * @file metadata.h
 *
 * What a document says about itself (ISO 32000-1, 14.3): the information
 * dictionary, the XMP metadata stream, and the viewer preferences (12.2).
 *
 * The two records are read apart, because files often hold two that disagree:
 * gpdf_doc_metadata_compare() says where.  gpdf_doc_set_metadata() writes
 * both, so what it changes agrees afterwards.
 *
 * Every text is UTF-8.  A date is in the form of XMP (ISO 8601),
 * `2026-01-31T13:45:00+02:00`, cut off where the file states no more; a date of
 * the information dictionary that is not one is given as written.
 *
 * What these give lasts until the document is changed, saved or trimmed.
 * All are ::GPDF_ERR_MISMATCH for a locked document (crypt.h).
 */

#ifndef GHOTI_IO_GPDF_METADATA_H
#define GHOTI_IO_GPDF_METADATA_H

#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What the two records hold, and the XMP property that answers each entry of
 * the information dictionary. */
typedef enum {
  GPDF_INFO_TITLE = 0, ///< `/Title`; `dc:title`.
  GPDF_INFO_AUTHOR,    ///< `/Author`; `dc:creator`, several joined with ", ".
  GPDF_INFO_SUBJECT,   ///< `/Subject`; `dc:description`.
  GPDF_INFO_KEYWORDS,  ///< `/Keywords`; `pdf:Keywords`.
  GPDF_INFO_CREATOR,   ///< `/Creator`; `xmp:CreatorTool`.
  GPDF_INFO_PRODUCER,  ///< `/Producer`; `pdf:Producer`.
  GPDF_INFO_CREATED,   ///< `/CreationDate`; `xmp:CreateDate`.
  GPDF_INFO_MODIFIED,  ///< `/ModDate`; `xmp:ModifyDate`.
  GPDF_INFO_TRAPPED,   ///< `/Trapped`; `pdf:Trapped`.
  GPDF_INFO_FIELD_COUNT ///< Number of fields; not itself one.
} GPDF_InfoField;

/** One record: the value of each field, or NULL where it has none.  A text
 * with a zero character is cut at it. */
typedef struct GPDF_Metadata {
  const char * values[GPDF_INFO_FIELD_COUNT];
} GPDF_Metadata;

/** Where the two records differ, a bit `1u << field` for each. */
typedef struct GPDF_MetadataComparison {
  uint32_t differ;    ///< Both have it, and they do not say the same.
  uint32_t info_only; ///< Only the information dictionary has it.
  uint32_t xmp_only;  ///< Only the XMP has it.
} GPDF_MetadataComparison;

/** Read the information dictionary; every value NULL when there is none. */
GPDF_API GPDF_Result gpdf_doc_info(GPDF_Doc * doc, GPDF_Metadata * out);

/**
 * Read the XMP metadata of the document, `/Metadata` of the catalog; every
 * value NULL when there is none.  It is parsed as XML with no document type
 * definition applied and nothing external reached.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_CORRUPT when it cannot be read as XML
 *   (::GPDF_DIAG_XMP); ::GPDF_ERR_UNSUPPORTED; ::GPDF_ERR_LIMIT;
 *   ::GPDF_ERR_OOM; ::GPDF_ERR_IO; ::GPDF_ERR_INVALID.
 */
GPDF_API GPDF_Result gpdf_doc_xmp(GPDF_Doc * doc, GPDF_Metadata * out);

/** Compare the two records.  Dates agree when they name one instant to the
 * precision of the less precise.  As gpdf_doc_xmp() for errors. */
GPDF_API GPDF_Result gpdf_doc_metadata_compare(GPDF_Doc * doc,
    GPDF_MetadataComparison * out);

/**
 * Set fields in both records, making either that is not there.  Properties of
 * the XMP other than those of the fields given stay.  Nothing is taken from a
 * clock: a caller that wants `/ModDate` to move gives it.
 *
 * @param doc The document.
 * @param values The new values; NULL removes a field.
 * @param fields A bit `1u << field` for each field to set or remove.
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for text that is not UTF-8 or holds
 *   what XML cannot, a date not in the form above, or a `GPDF_INFO_TRAPPED`
 *   that is not "True", "False" or "Unknown", and then nothing is changed;
 *   otherwise as gpdf_doc_xmp() and gpdf_doc_set().
 */
GPDF_API GPDF_Result gpdf_doc_set_metadata(GPDF_Doc * doc,
    const GPDF_Metadata * values, uint32_t fields);

/**
 * State in the XMP metadata that the document follows PDF/A (ISO 19005), as
 * `pdfaid:part` and `pdfaid:conformance` (for part 4, `pdfaid:rev` too),
 * keeping everything else there.  This is the claim only: nothing about the
 * document is checked or changed.
 *
 * @param doc The document.
 * @param part The part of the standard, 1 to 4.
 * @param conformance 'A', 'B', or for parts 2 and 3 'U'; for part 4, 0, or 'E'
 *   or 'F' for its levels e and f.
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for a part or level there is not;
 *   otherwise as gpdf_doc_set_metadata().
 */
GPDF_API GPDF_Result gpdf_doc_set_pdfa(
    GPDF_Doc * doc, int part, char conformance);

/**
 * State in the XMP metadata that the document follows PDF/UA-1 (ISO 14289-1),
 * as `pdfuaid:part`, or PDF/UA-2 (ISO 14289-2), as `pdfuaid:part` and
 * `pdfuaid:rev` 2024, keeping everything else there.  As
 * gpdf_doc_set_pdfa(), the claim only: the version of the file, which PDF/UA-2
 * asks to be 2.0, is the writer's to set.
 *
 * @param doc The document.
 * @param part The part of the standard: 1 or 2.
 * @return As gpdf_doc_set_pdfa().
 */
GPDF_API GPDF_Result gpdf_doc_set_pdfua(GPDF_Doc * doc, int part);

/** How an XMP property is written. */
typedef enum {
  GPDF_XMP_TEXT = 0, ///< A text or URI: one item.
  GPDF_XMP_ALT,      ///< Alternatives, `rdf:Alt`, mostly by language.
  GPDF_XMP_SEQ,      ///< An ordered array, `rdf:Seq`.
  GPDF_XMP_BAG,      ///< An unordered array, `rdf:Bag`.
  GPDF_XMP_STRUCT,   ///< A structure: its fields are not broken down.
  GPDF_XMP_FORM_COUNT ///< Number of forms; not itself one.
} GPDF_XmpForm;

/** One statement of an XMP packet about the document. */
typedef struct GPDF_XmpProperty {
  const char * ns;   ///< The namespace URI, which names it with `name`.
  const char * name; ///< The local name.
  GPDF_XmpForm form;
  size_t item_count; ///< 0 for a structure or an empty array.
  /** The values; NULL where an item of an array is itself a structure. */
  const char * const * items;
  /** For each item its `xml:lang`, or NULL where it has none. */
  const char * const * languages;
} GPDF_XmpProperty;

/**
 * How many properties the XMP states, the nine of GPDF_Metadata among them.
 * One stated twice is listed twice.  Errors are those of gpdf_doc_xmp().
 *
 * A structure, such as the extension schema descriptions of PDF/A, is listed
 * but not broken down: the packet itself is the stream `/Metadata` of the
 * catalog, which gpdf_doc_stream_decode() gives.
 */
GPDF_API GPDF_Result gpdf_doc_xmp_property_count(
    GPDF_Doc * doc, size_t * out);

/** The property at an index, in the order written.  ::GPDF_ERR_INVALID for an
 * index past the last. */
GPDF_API GPDF_Result gpdf_doc_xmp_property(
    GPDF_Doc * doc, size_t index, GPDF_XmpProperty * out);

/** Flags of GPDF_ViewerPreferences. */
typedef enum {
  GPDF_VIEW_HIDE_TOOLBAR = 1u << 0,
  GPDF_VIEW_HIDE_MENUBAR = 1u << 1,
  GPDF_VIEW_HIDE_WINDOW_UI = 1u << 2,
  GPDF_VIEW_FIT_WINDOW = 1u << 3,
  GPDF_VIEW_CENTER_WINDOW = 1u << 4,
  GPDF_VIEW_DISPLAY_TITLE = 1u << 5,
  GPDF_VIEW_PICK_TRAY = 1u << 6
} GPDF_ViewerFlag;

/** How a viewer is asked to show and print.  A name is as written, without
 * `/`, and NULL where the document says nothing. */
typedef struct GPDF_ViewerPreferences {
  uint32_t flags;                  ///< GPDF_ViewerFlag bits that are true.
  const char * page_layout;        ///< `/PageLayout` of the catalog.
  const char * page_mode;          ///< `/PageMode` of the catalog.
  const char * non_full_screen_mode; ///< `NonFullScreenPageMode`.
  const char * direction;          ///< `Direction`: "L2R" or "R2L".
  const char * print_scaling;      ///< `PrintScaling`.
  const char * duplex;             ///< `Duplex`.
  uint32_t copies;                 ///< `NumCopies`; 0 where not stated.
} GPDF_ViewerPreferences;

/** Read the viewer preferences. */
GPDF_API GPDF_Result gpdf_doc_viewer_preferences(GPDF_Doc * doc,
    GPDF_ViewerPreferences * out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_METADATA_H
