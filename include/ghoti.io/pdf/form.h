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
 * @file form.h
 * Interactive forms (12.7): the fields, their values, and FDF and XFDF.
 *
 * Only the fields with values are listed: a field whose kids are fields of
 * their own gives them its name and what they may inherit, and is not listed
 * itself.
 *
 * Setting a value does not draw it.  Where a field's widgets show their value
 * in a drawn appearance (text and choice fields), that appearance is removed as
 * stale and the form's `/NeedAppearances` is set, which asks a reader to draw
 * one.  A check box or radio button chooses among appearances it has, so it
 * needs neither.
 */

#ifndef GHOTI_IO_GPDF_FORM_H
#define GHOTI_IO_GPDF_FORM_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/filter.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/page.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What a field is. */
typedef enum GPDF_FieldType {
  GPDF_FIELD_UNKNOWN = 0, ///< No `/FT`, or one not known.
  GPDF_FIELD_PUSH_BUTTON, ///< Has no value.
  GPDF_FIELD_CHECK_BOX,
  GPDF_FIELD_RADIO,
  GPDF_FIELD_TEXT,
  GPDF_FIELD_COMBO,
  GPDF_FIELD_LIST,
  GPDF_FIELD_SIGNATURE, ///< Its value is a signature, not a text.
  GPDF_FIELD_TYPE_COUNT
} GPDF_FieldType;

/** `/Ff` bits that change what a value may be, and the common ones. */
#define GPDF_FIELD_READ_ONLY (UINT32_C(1) << 0)
#define GPDF_FIELD_REQUIRED (UINT32_C(1) << 1)
#define GPDF_FIELD_NO_EXPORT (UINT32_C(1) << 2)
#define GPDF_FIELD_MULTILINE (UINT32_C(1) << 12)
#define GPDF_FIELD_PASSWORD (UINT32_C(1) << 13)
#define GPDF_FIELD_IS_RADIO (UINT32_C(1) << 15)
#define GPDF_FIELD_IS_PUSH_BUTTON (UINT32_C(1) << 16)
#define GPDF_FIELD_IS_COMBO (UINT32_C(1) << 17)
#define GPDF_FIELD_EDITABLE (UINT32_C(1) << 18)
#define GPDF_FIELD_MULTI_SELECT (UINT32_C(1) << 21)

/** One of `/Opt`. */
typedef struct GPDF_FieldOption {
  const char * export_value; ///< What the value is, and what is exported.
  const char * label;        ///< What is shown; the same where one is given.
} GPDF_FieldOption;

/** One widget of a field: where it is seen. */
typedef struct GPDF_FieldWidget {
  GPDF_Ref ref; ///< Number 0 for one written inline.
  /** A button's state when on: its appearance other than `Off`; or NULL. */
  const char * on_state;
} GPDF_FieldWidget;

/** A field.  A text the file does not state is NULL. */
typedef struct GPDF_Field {
  GPDF_Ref ref;             ///< Number 0 for one written inline.
  const char * name;        ///< The whole name, parts joined by `.`.
  const char * partial_name;  ///< `/T`.
  const char * alternate_name; ///< `/TU`.
  const char * mapping_name;   ///< `/TM`.
  GPDF_FieldType type;
  uint32_t flags; ///< `/Ff`.
  const char * const * values; ///< `/V`: more than one for a list's choices.
  size_t value_count;
  const char * const * defaults; ///< `/DV`.
  size_t default_count;
  const GPDF_FieldOption * options;
  size_t option_count;
  const GPDF_FieldWidget * widgets;
  size_t widget_count;
  const char * default_appearance; ///< `/DA`, or the form's.
  int quadding;                    ///< `/Q`.
  uint32_t max_length;             ///< `/MaxLen`; 0 for none.
  const GPDF_Object * dictionary;  ///< The whole of it.
} GPDF_Field;

/** What the form says of itself. */
typedef struct GPDF_FormInfo {
  bool present;          ///< There is an `/AcroForm`.
  bool need_appearances; ///< `/NeedAppearances`.
  bool xfa;              ///< It has `/XFA`, which nothing here reads or writes.
  uint32_t signature_flags; ///< `/SigFlags`.
} GPDF_FormInfo;

GPDF_API GPDF_Result gpdf_doc_form_info(GPDF_Doc * doc, GPDF_FormInfo * out);

/** How many fields there are. */
GPDF_API GPDF_Result gpdf_doc_field_count(GPDF_Doc * doc, size_t * out);

/**
 * A field, in the order of the tree.  What it points to lasts until the
 * document is changed, saved or trimmed.
 */
GPDF_API GPDF_Result gpdf_doc_field(
    GPDF_Doc * doc, size_t index, GPDF_Field * out);

/** The field of a whole name; `*out` is SIZE_MAX where there is none. */
GPDF_API GPDF_Result gpdf_doc_field_find(
    GPDF_Doc * doc, const char * name, size_t * out);

/**
 * Give a field a value.  No values takes its value out, which for a button is
 * `Off`.
 *
 * A text field takes one text, no longer than its `/MaxLen`.  A choice takes
 * the export values of its options: more than one only with
 * ::GPDF_FIELD_MULTI_SELECT, and any text for an editable combo.  A check box
 * or radio button takes `Off`, the export value of an option, or the on state
 * of a widget.
 *
 * A read-only field is set like another: the flag binds the person at a reader,
 * not a program.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for a value the field does not take;
 *   ::GPDF_ERR_UNSUPPORTED for a push button, signature or unknown field, or
 *   one written inline; otherwise as gpdf_doc_set().
 */
GPDF_API GPDF_Result gpdf_doc_field_set(GPDF_Doc * doc, size_t index,
    const char * const * values, size_t count);

/** A widget of a field to be made. */
typedef struct GPDF_NewWidget {
  size_t page;    ///< From 0.
  GPDF_Rect rect; ///< In the page's default user space.
  /** A radio button's state and value, or a check box's (`Yes` where NULL). */
  const char * export_value;
} GPDF_NewWidget;

/** A field to be made.  All zero but the name, type and widgets is usual. */
typedef struct GPDF_NewField {
  const char * name; ///< Not empty, without `.`, and not taken.
  GPDF_FieldType type; ///< Text, check box, radio, combo, list or signature; a
                        ///< signature's field has one widget, itself, which may have
                        ///< no size.
  uint32_t flags;      ///< `/Ff`; the bits that say the type are set for it.
  const GPDF_NewWidget * widgets;
  size_t widget_count; ///< At least one.
  const char * const * options; ///< A choice's, shown and exported alike.
  size_t option_count;
  const char * alternate_name; ///< `/TU`, or NULL.
  uint32_t max_length;         ///< A text's; 0 for none.
  /** `/DA`; NULL is Helvetica in black at a size the reader picks. */
  const char * default_appearance;
} GPDF_NewField;

/**
 * Make a field and its widgets, with no value.
 *
 * A check box or radio button is given plain appearances, a filled square for
 * on and nothing for off, so that its states are there to choose among.  A
 * form with no `/DR` is given one with Helvetica as `Helv`.
 *
 * @param index Receives the field's place in the list, if not NULL.
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for a field that is not of this form,
 *   with nothing changed; ::GPDF_ERR_UNSUPPORTED for a type that is not made
 *   (push buttons and signatures); otherwise as gpdf_doc_set().
 */
GPDF_API GPDF_Result gpdf_doc_field_add(
    GPDF_Doc * doc, const GPDF_NewField * field, size_t * index);

/** The two forms data is exchanged in. */
typedef enum GPDF_FormFormat {
  GPDF_FORM_FDF = 0, ///< 12.7.7.
  GPDF_FORM_XFDF     ///< ISO 19444-1.
} GPDF_FormFormat;

/**
 * The names and values of the fields, without those marked
 * ::GPDF_FIELD_NO_EXPORT, signatures and push buttons.
 *
 * A value with a control character XML cannot carry is left out of XFDF, and
 * ::GPDF_ERR_UNSUPPORTED returned with nothing written.
 *
 * @param out Receives the bytes; release with gpdf_decoded_clear() and the same
 *   allocator.
 */
GPDF_API GPDF_Result gpdf_doc_form_export(GPDF_Doc * doc,
    GPDF_FormFormat format, const GPDF_Allocator * allocator,
    GPDF_Decoded * out);

/** What an import did. */
typedef struct GPDF_FormImport {
  size_t set;     ///< Fields given their value.
  size_t unknown; ///< Names the document has no field of.
  size_t refused; ///< Values a field does not take.
} GPDF_FormImport;

/**
 * Set the values that FDF or XFDF data names; which it is, is read from the
 * data.  Fields it does not name keep theirs.  Actions and scripts in the
 * data are not taken; annotations are gpdf_doc_annotation_import()'s.
 *
 * @return ::GPDF_OK, also where some were unknown or refused;
 *   ::GPDF_ERR_FORMAT for neither format; ::GPDF_ERR_CORRUPT for data that
 *   does not parse; ::GPDF_ERR_LIMIT; ::GPDF_ERR_OOM.  A document type
 *   definition in XML is not read, and no entity it declares is expanded.
 */
GPDF_API GPDF_Result gpdf_doc_form_import(GPDF_Doc * doc, const void * data,
    size_t length, GPDF_FormImport * report);

/**
 * The annotations of every page as FDF (12.7.7.3.4) or XFDF.
 *
 * FDF holds each dictionary with what it refers to, appearances and attached
 * files among them.  It takes no links, movies, widgets, printer's marks,
 * screens or trap networks, as the standard says, and no actions.
 *
 * XFDF holds what it has names for: the members of the types it has elements
 * for (text, the four markups, line, circle, square, caret, polygon, polyline,
 * stamp, ink, free text, file attachment, sound, redaction and projection, and
 * popups).  It takes no appearance, and no link.  A gray or CMYK color is
 * written as RGB, a CMYK one by the standard's simple formula.
 *
 * @param out Receives the bytes; release with gpdf_decoded_clear() and the same
 *   allocator.
 */
GPDF_API GPDF_Result gpdf_doc_annotation_export(GPDF_Doc * doc,
    GPDF_FormFormat format, const GPDF_Allocator * allocator,
    GPDF_Decoded * out);

/** What an import of annotations did. */
typedef struct GPDF_AnnotationImport {
  size_t added;    ///< Annotations put on their page.
  size_t replaced; ///< Those that took the place of one of the same name.
  size_t no_page;  ///< For a page the document does not have.
  size_t refused;  ///< Of a type not taken, or with a member not of its form.
} GPDF_AnnotationImport;

/**
 * Add the annotations of FDF or XFDF data to their pages.
 *
 * One whose name (`/NM`) is that of an annotation on its page takes its place,
 * and what replied to the old one replies to the new.  Actions are not taken,
 * and of XFDF no appearance or rich text outside what gpdf_doc_annotation_export()
 * writes.
 *
 * @return As gpdf_doc_form_import().  A failure part way leaves what was
 *   placed before it.
 */
GPDF_API GPDF_Result gpdf_doc_annotation_import(GPDF_Doc * doc,
    const void * data, size_t length, GPDF_AnnotationImport * report);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_FORM_H
