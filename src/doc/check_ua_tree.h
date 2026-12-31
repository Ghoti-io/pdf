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

/* The structure tree as both PDF/UA checks list it, and what they share of
 * reading its attributes and tables. */

#ifndef GHOTI_IO_GPDF_SRC_DOC_CHECK_UA_TREE_H
#define GHOTI_IO_GPDF_SRC_DOC_CHECK_UA_TREE_H

#include "check_ua_internal.h"
#include <ghoti.io/pdf/macros.h>

#define GPDF_UA_MOST_CELLS (1u << 20)

/* One element.  Elements are listed in document order, and `first` and
 * `next` give their children; 0 is none, for no element is its own child or
 * sibling and the first listed is neither. */
typedef struct {
  const GPDF_Object * dictionary;
  GPDF_Ref at; /* Its own reference, or that of the nearest element above. */
  GPDF_Ref own; /* Its own reference; number 0 for one written in place. */
  size_t page;
  size_t parent; /* SIZE_MAX for a child of the root. */
  size_t first, last, next;
  gpdf_UaType type;
  bool lang;
  bool content; /* One of its kids is content: an MCID or a reference. */
} gpdf_UaNode;

/* An element whose kids are being listed. */
typedef struct {
  const GPDF_Object * kids;
  size_t next, count;
  size_t element; /* SIZE_MAX for the root. */
} gpdf_UaOpen;

typedef struct {
  gpdf_Ua * ua;
  gpdf_UaNode * elements;
  size_t count, capacity;
  gpdf_UaOpen * open;
  size_t open_count, open_capacity;
  size_t * scratch; /* Children gathered through grouping elements. */
  size_t scratch_count, scratch_capacity;
  bool root_content; /* The root has a kid that is content. */
} gpdf_UaTree;

typedef struct {
  size_t element;
  size_t row;
  size_t column; /* Set by gpdf_ua_geometry(). */
  size_t rows, columns; /* Spans. */
} gpdf_UaCell;

/* The rows of one THead, TBody or TFoot. */
typedef struct {
  size_t start, end;
} gpdf_UaRows;

typedef struct {
  gpdf_UaCell * cells;
  size_t count, capacity;
  size_t rows; /* Rows written. */
  uint8_t * filled; /* Which rows have a cell of their own. */
  size_t filled_capacity;
  gpdf_UaRows * groups;
  size_t group_count, group_capacity;
} gpdf_UaTable;

/* The first thing wrong with how the cells of a table lie. */
typedef enum {
  GPDF_UA_SQUARE = 0, /* Nothing: they make a rectangle. */
  GPDF_UA_LONGER,     /* A row is wider than the first. */
  GPDF_UA_TALLER,     /* A cell goes further down than it may. */
  GPDF_UA_OVERLAP,    /* Cells overlap. */
  GPDF_UA_SHORTER     /* A row is narrower than the first. */
} gpdf_UaFlaw;

typedef struct {
  bool laid; /* The table is small enough to lay out. */
  gpdf_UaFlaw flaw;
} gpdf_UaShape;

/* Whether an element of the type groups without saying what it groups. */
bool gpdf_ua_grouping(gpdf_UaType type);

/* gpdf_grow() for a tree's own arrays; false, the check ended, on failure. */
bool gpdf_ua_grown(gpdf_UaTree * t, void * items, size_t * capacity,
    size_t count, size_t size);

/* List every element of the structure tree. */
void gpdf_ua_list(gpdf_UaTree * t);
void gpdf_ua_tree_end(gpdf_UaTree * t);

/* Append `index` to `scratch`. */
void gpdf_ua_scratch(gpdf_UaTree * t, size_t index);

/* Append to `scratch` the children of `index`, those of grouping elements in
 * their places. */
void gpdf_ua_children(gpdf_UaTree * t, size_t index);

/* An attribute of an owner: from `A`, or else from a class of `C`. */
const GPDF_Object * gpdf_ua_attribute(gpdf_Ua * ua,
    const GPDF_Object * element, const char * owner, const char * key);

/* A text string's bytes, followed; NULL for anything else. */
const uint8_t * gpdf_ua_string(
    gpdf_Ua * ua, const GPDF_Object * object, size_t * length);

/* The rows of a table, in the order written, and their cells. */
void gpdf_ua_gather(gpdf_UaTree * t, gpdf_UaTable * table, size_t index);
void gpdf_ua_table_end(gpdf_UaTree * t, gpdf_UaTable * table);

/* Lay a table out, each cell taking the first free place of its row, and say
 * what is first wrong with it, cell by cell in the order written.  With
 * `grouped`, a cell may also not go past the rows of its THead, TBody or
 * TFoot. */
gpdf_UaShape gpdf_ua_geometry(
    gpdf_UaTree * t, gpdf_UaTable * table, bool grouped);

/* The rules about the structure tree PDF/UA-2 asks. */
void gpdf_ua2_check_tree(gpdf_Ua * ua);

/* The type an element's `S` and `NS` stand for in PDF/UA-2, and what is wrong
 * with how it gets there. */
typedef struct {
  gpdf_UaType type;
  bool second;   /* The type is one of PDF 2.0's namespace. */
  bool nonstandard;
  bool circular;
  bool same;     /* A step stays in an explicit namespace. */
  bool remapped; /* A standard type leads to none. */
} gpdf_Ua2Role;

gpdf_Ua2Role gpdf_ua2_role(gpdf_Ua * ua, const GPDF_Object * element);

#endif // GHOTI_IO_GPDF_SRC_DOC_CHECK_UA_TREE_H
