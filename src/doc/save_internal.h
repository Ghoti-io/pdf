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
 * What the writer (save.c) and the linearized writer (linearize.c) share.
 */

#ifndef GHOTI_IO_GPDF_SRC_SAVE_H
#define GHOTI_IO_GPDF_SRC_SAVE_H

#include <ghoti.io/pdf/macros.h>

#include <ghoti.io/pdf/save.h>
#include <ghoti.io/security/sha256.h>

#include "../crypt/secure.h"
#include "../object/internal.h"
#include "doc.h"

/* The objects one object stream takes. */
#define PER_STREAM 100u
/* How often the cache is emptied before a save gives up on a full one. */
#define TRIMS 16u
/* What is gathered before `write` is called. */
#define CHUNK 65536u
/* Streams shorter than this are not worth compressing. */
#define WORTH_COMPRESSING 64u
/* A table gives an offset ten digits. */
#define TABLE_OFFSET_MAX 9999999999u

typedef struct Item {
  GPDF_Ref ref;
  const GPDF_Object * direct; /* `/Root` or `/Info` written in the trailer. */
} Item;

/* Where an object went. */
typedef struct Place {
  uint64_t at;     /* Its offset, or the number of its object stream. */
  uint32_t index;  /* Its place in that stream. */
  uint8_t in_stream;
} Place;

/* The number of an object a linearized file does not write: references to it
 * are `null`.  Not 0, which is an object not met yet. */
#define NOT_WRITTEN UINT32_MAX

typedef struct Save {
  GPDF_Doc * doc;
  const GPDF_Allocator * allocator;
  GPDF_SaveOptions options;
  GPDF_Write write;
  void * context;

  Item * items; /* Object n is items[n - 1]. */
  size_t count;
  size_t capacity;
  uint32_t * numbers; /* The new number of each slot, or 0. */
  uint32_t root;
  uint32_t info;
  unsigned trims;
  bool signed_;
  bool streams; /* Object streams and a cross-reference stream. */
  bool append;  /* References keep their numbers. */

  gpdf_Text body;  /* The object being written. */
  gpdf_Text chunk; /* Waiting for `write`. */
  uint64_t offset; /* Bytes given to `chunk`. */
  GSEC_Sha256 sha;
  bool hashing;

  Place * places; /* By new number. */
  gpdf_Text pairs;  /* The object stream being filled. */
  gpdf_Text packed;
  uint32_t packed_count;
  uint32_t stream_count;

  GPDF_Arena * own;       /* The encryption dictionary and catalog made. */
  gpdf_Security * secure; /* What to encrypt with; or NULL. */
  uint32_t encrypt;       /* The number of its dictionary, in a rewrite. */
  bool hide;              /* The object being written is to be encrypted, */
  GPDF_Ref hidden;        /* under this number and generation. */

  /* While `collecting`, each reference written is noted, by number. */
  bool collecting;
  uint32_t * edge;
  size_t collected;
  size_t edge_capacity;
} Save;

typedef struct Id {
  const uint8_t * first;
  size_t first_length;
  const uint8_t * second;
  size_t second_length;
  uint8_t * own; /* A copy of the file's first string. */
  uint8_t made[GSEC_SHA256_DIGEST_LEN];
} Id;

/* Object `n` of the items, or the null object where it cannot be read. */
GPDF_Result gpdf_save_fetch(
    Save * s, size_t n, bool report, const GPDF_Object ** out);
/* Write an object into `body`; a stream's data only if `whole`. */
GPDF_Result gpdf_save_put_object(
    Save * s, const GPDF_Object * object, bool whole);
/* Append to `body`. */
GPDF_Result gpdf_save_body(void * context, const void * bytes, size_t length);
GPDF_Result gpdf_save_body_format(Save * s, const char * format, ...);
/* `/Size`, `/Root`, `/Info`, `/Encrypt` and `/ID`, into `body`. */
GPDF_Result gpdf_save_put_trailer(Save * s, const Id * id, size_t size);
void gpdf_save_choose_id(const Save * s, Id * id);
/* Encrypt stream data as object `s->hidden`; `*hidden` is to be freed. */
GPDF_Result gpdf_save_encrypt(Save * s, GPDF_CryptMethod method,
    const uint8_t ** data, size_t * length, uint8_t ** hidden);
/* Give bytes to `write`, gathered; and what is still waiting. */
GPDF_Result gpdf_save_out(Save * s, const void * bytes, size_t length);
GPDF_Result gpdf_save_flush(Save * s);

/* Write a numbered document as a linearized file (Annex F).  The items are
 * those of the discovery, with the encryption dictionary among them;
 * `version` is the header's, such as 17. */
GPDF_Result gpdf_save_linearized(Save * s, Id * id, unsigned version);

#endif /* GHOTI_IO_GPDF_SRC_SAVE_H */
