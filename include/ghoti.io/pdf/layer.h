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
 * @file layer.h
 *
 * Optional content (ISO 32000-1, 8.11): the groups a reader can show or hide,
 * often called layers, and whether content marked with them is visible.
 *
 * A group's state is what the default configuration (`/OCProperties /D`) says,
 * and then what the group's `/Usage` recommends for the event at hand, which at
 * first is viewing.  A recommendation of `OFF` is applied always, as PDFium,
 * MuPDF and pdf.js apply it; one of `ON` only where an `/AS` entry of the
 * configuration asks for it, as the specification has it.
 * gpdf_doc_layers_apply() chooses another event, or none.  Recommendations by
 * zoom, language or user are not applied.
 *
 * The groups are read when first asked for and kept until gpdf_doc_free().
 *
 * All are ::GPDF_ERR_MISMATCH for a locked document (crypt.h).
 */

#ifndef GHOTI_IO_GPDF_LAYER_H
#define GHOTI_IO_GPDF_LAYER_H

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What the content is being shown for. */
typedef enum {
  GPDF_LAYER_AS_CONFIGURED = 0, ///< No `/Usage` recommendation is applied.
  GPDF_LAYER_VIEW,              ///< `/Usage /View /ViewState`: the default.
  GPDF_LAYER_PRINT,             ///< `/Usage /Print /PrintState`.
  GPDF_LAYER_EXPORT,            ///< `/Usage /Export /ExportState`.
  GPDF_LAYER_EVENT_COUNT        ///< Number of events; not itself one.
} GPDF_LayerEvent;

/** One optional content group. */
typedef struct GPDF_Layer {
  GPDF_Ref ref;
  const char * name; ///< UTF-8, followed by a zero byte.
  size_t name_length;
  bool on;     ///< Its state now.
  bool view;   ///< Its intent includes `View`.
  bool design; ///< Its intent includes `Design`.
  bool locked; ///< The configuration asks that a user not change it.
} GPDF_Layer;

/** How many groups the document declares. */
GPDF_API GPDF_Result gpdf_doc_layer_count(GPDF_Doc * doc, size_t * out);

/** A group, or ::GPDF_ERR_INVALID past the last. */
GPDF_API GPDF_Result gpdf_doc_layer(GPDF_Doc * doc, size_t index,
    GPDF_Layer * out);

/** Set every group afresh for an event, undoing gpdf_doc_layer_set(). */
GPDF_API GPDF_Result gpdf_doc_layers_apply(GPDF_Doc * doc,
    GPDF_LayerEvent event);

/** Turn a group on or off. */
GPDF_API GPDF_Result gpdf_doc_layer_set(GPDF_Doc * doc, size_t index, bool on);

/**
 * Whether content marked with `object` is visible: a group, or a membership
 * dictionary with its policy or visibility expression.
 *
 * What names no declared group counts for nothing, and what says nothing is
 * visible.
 *
 * @param doc The document.
 * @param object The value of `/OC`, or of a `BDC` property: a reference to a
 *   group or membership dictionary, or the latter itself.
 * @param visible Receives the answer.
 */
GPDF_API GPDF_Result gpdf_doc_content_visible(GPDF_Doc * doc,
    const GPDF_Object * object, bool * visible);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_LAYER_H
