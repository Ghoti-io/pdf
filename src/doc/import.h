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
 * @file
 *
 * An import in progress: what the copying of pages (import.c) and the carrying
 * of what the document says about them (carry.c) share.
 *
 * The order is: everything is planned from the two documents as they are, which
 * is where a collision is refused; then the destination is changed.  Only the
 * draining of the queue may trim the source's cache, so what a plan points to
 * in the source may be used until the first drain and not after it.
 */

#ifndef GHOTI_IO_GPDF_SRC_DOC_IMPORT_H
#define GHOTI_IO_GPDF_SRC_DOC_IMPORT_H

#include "assemble.h"

#include <ghoti.io/pdf/macros.h>

/* `map` of a slot of the source that is not to be followed. */
#define GPDF_EXCLUDED UINT32_MAX

/* `flags` of a slot of the source. */
#define GPDF_AT_TAKEN 1u   /* A page that is taken. */
#define GPDF_AT_ON_PAGE 2u /* An annotation of a page that is taken. */
#define GPDF_AT_FIELD 4u   /* Met in the walk of the form. */
#define GPDF_AT_OUTLINE 8u /* Met in the walk of the outline. */
#define GPDF_AT_ELEMENT 16u /* Met in the walk of the structure tree. */
#define GPDF_AT_KEPT 32u    /* An element that comes. */
#define GPDF_AT_JOINED 64u  /* A layer that is one of the destination's. */

typedef struct gpdf_Queued {
  GPDF_Ref from;
  GPDF_Ref to;
} gpdf_Queued;

/* A name of the source, a string or a name, and what it is to be. */
typedef struct gpdf_Name {
  const GPDF_Object * name;
  const GPDF_Object * to;    /* NULL: what names it names nothing. */
  const GPDF_Object * value; /* Of the source, until the first drain. */
  bool add;                  /* Whether the destination is to have it. */
} gpdf_Name;

typedef struct gpdf_Names {
  gpdf_Name * items;
  size_t count;
  size_t capacity;
} gpdf_Names;

/* What is to be written on a root field once it is copied. */
typedef struct gpdf_FieldPatch {
  GPDF_Ref from;
  const GPDF_Object * name;    /* /T, or NULL. */
  const GPDF_Object * appearance; /* /DA, or NULL. */
  const GPDF_Object * quadding;   /* /Q, or NULL. */
} gpdf_FieldPatch;

typedef struct gpdf_Element {
  GPDF_Ref from;
  GPDF_Ref to;
  size_t parent; /* Index, or SIZE_MAX for a child of the root. */
  bool page_taken;
  size_t page; /* The slot of its page, or SIZE_MAX. */
  const GPDF_Object * id; /* Its /ID in the source, or NULL. */
} gpdf_Element;

/* Marked content of a page, and the element it belongs to. */
typedef struct gpdf_Marked {
  size_t page; /* The page's slot in the source. */
  int64_t mcid;
  GPDF_Ref element; /* In the destination. */
} gpdf_Marked;

/* A key of the parent tree. */
typedef struct gpdf_ParentKey {
  int64_t from;
  int64_t to;
  bool used;
} gpdf_ParentKey;

/* A bead of an article thread made, and the page of the destination it is on. */
typedef struct gpdf_Bead {
  uint32_t page;
  GPDF_Ref bead;
} gpdf_Bead;

/* The categories of the form's default resources that a /DA string names. */
#define GPDF_APPEARANCE_RESOURCES 4

#define GPDF_CHANGES 20

/* Keys to be set on a dictionary of the destination. */
typedef struct gpdf_Changes {
  const char * keys[GPDF_CHANGES];
  const GPDF_Object * values[GPDF_CHANGES];
  size_t count;
} gpdf_Changes;

typedef struct gpdf_Import {
  GPDF_Doc * dst;
  GPDF_Doc * src;
  GPDF_ImportOptions options;
  GPDF_Arena * scratch;
  uint32_t * map;  /* By slot of the source: the new number, or 0. */
  uint8_t * flags; /* By slot of the source. */
  bool whole;      /* Every page is taken. */
  /*
   * By page of the source: 0 where it is not taken, else the number of its
   * first copy, or 1 before there is one.
   */
  uint32_t * page_numbers;
  size_t source_pages;

  gpdf_Queued * queue;
  size_t queued;
  size_t queue_capacity;
  size_t done;
  unsigned trims;

  gpdf_Changes catalog;
  gpdf_Changes names; /* Of the catalog's /Names. */

  /* The form. */
  GPDF_Ref * roots;
  size_t root_count;
  size_t root_capacity;
  gpdf_FieldPatch * patches;
  size_t patch_count;
  size_t patch_capacity;

  gpdf_Names destinations[2]; /* Those named by strings, and by names. */
  gpdf_Names attachments;
  gpdf_Names roles;
  gpdf_Names classes;
  gpdf_Names identifiers;
  gpdf_Names scripts; /* The document's scripts. */

  /* Default resources of the source that go by another name. */
  gpdf_Names resources[GPDF_APPEARANCE_RESOURCES];
  bool renaming; /* Whether there is any. */

  bool empty; /* The destination had no pages. */
  gpdf_Bead * beads;
  size_t bead_count;
  size_t bead_capacity;

  /* The structure tree. */
  bool tagged; /* The source has one. */
  gpdf_Element * elements;
  size_t element_count;
  size_t element_capacity;
  gpdf_ParentKey * parents;
  size_t parent_count;
  size_t parent_capacity;
  gpdf_Marked * marked;
  size_t marked_count;
  size_t marked_capacity;
  gpdf_Names used;   /* Types of the elements that come. */
  int64_t next_key;
  GPDF_Ref structure; /* The destination's root. */
  gpdf_Changes root;  /* What is to be set on it. */
} gpdf_Import;

/* What a reference of the source is in the destination; number 0 for null. */
GPDF_Result gpdf_import_carried(
    gpdf_Import * im, GPDF_Ref from, GPDF_Ref * to);

/* A value of the source as one of the destination. */
GPDF_Result gpdf_import_value(
    gpdf_Import * im, const GPDF_Object * value, const GPDF_Object ** out);

/* gpdf_import_value() for a destination written as an array. */
GPDF_Result gpdf_import_destination(
    gpdf_Import * im, const GPDF_Object * value, const GPDF_Object ** out);

/* A number of the destination for something about to be made. */
GPDF_Result gpdf_import_reserve(gpdf_Import * im, GPDF_Ref * out);

GPDF_Result gpdf_changes_add(gpdf_Changes * changes, const char * key,
    const GPDF_Object * value);

/* A /DA string of the source with its resources under their new names. */
GPDF_Result gpdf_import_appearance(gpdf_Import * im, GPDF_Arena * arena,
    const GPDF_Object * value, const GPDF_Object ** out);

/* The next number of the destination is taken for `object`. */
GPDF_Result gpdf_import_make(
    gpdf_Import * im, const GPDF_Object * object, GPDF_Ref * out);

/* What belongs to the document: metadata, viewer preferences, open action,
 * output intents and article threads. */
GPDF_Result gpdf_carry_document_begin(gpdf_Import * im);
GPDF_Result gpdf_carry_document_finish(gpdf_Import * im);
/* Whether two values, the first the source's, say the same. */
GPDF_Result gpdf_import_equal(gpdf_Import * im, const GPDF_Object * a,
    const GPDF_Object * b, bool * out);

/* Read what there is to carry, and refuse what the options refuse. */
GPDF_Result gpdf_carry_plan(gpdf_Import * im);
/* Start carrying, before the queue is drained. */
GPDF_Result gpdf_carry_begin(gpdf_Import * im);
/* What needs the copies made; it may queue more. */
GPDF_Result gpdf_carry_finish(gpdf_Import * im);
void gpdf_carry_free(gpdf_Import * im);

#endif // GHOTI_IO_GPDF_SRC_DOC_IMPORT_H
