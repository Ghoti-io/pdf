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
 * @file pdf.h
 *
 * Everything the Ghoti.io PDF library declares, in one include.
 */

#ifndef GHOTI_IO_GPDF_PDF_H
#define GHOTI_IO_GPDF_PDF_H

#include <ghoti.io/pdf/macros.h>

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/annotation.h>
#include <ghoti.io/pdf/assemble.h>
#include <ghoti.io/pdf/content.h>
#include <ghoti.io/pdf/attach.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/diag.h>
#include <ghoti.io/pdf/crypt.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/sign.h>
#include <ghoti.io/pdf/edit.h>
#include <ghoti.io/pdf/encode.h>
#include <ghoti.io/pdf/layer.h>
#include <ghoti.io/pdf/metadata.h>
#include <ghoti.io/pdf/outline.h>
#include <ghoti.io/pdf/structure.h>
#include <ghoti.io/pdf/trust.h>
#include <ghoti.io/pdf/changes.h>
#include <ghoti.io/pdf/page.h>
#include <ghoti.io/pdf/sanitize.h>
#include <ghoti.io/pdf/save.h>
#include <ghoti.io/pdf/text.h>
#include <ghoti.io/pdf/source.h>
#include <ghoti.io/pdf/filter.h>
#include <ghoti.io/pdf/form.h>
#include <ghoti.io/pdf/libver.h>
#include <ghoti.io/pdf/limits.h>
#include <ghoti.io/pdf/object.h>

#endif // GHOTI_IO_GPDF_PDF_H
