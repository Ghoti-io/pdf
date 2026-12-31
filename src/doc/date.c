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
 * Dates as a file writes them (7.9.4) and as XMP does.
 */

#include "date.h"

#include <ghoti.io/chron/civil.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* A text being read. */
typedef struct Read {
  const char * at;
  size_t left;
} Read;

static bool take(Read * r, char c) {
  if (!r->left || *r->at != c) {
    return false;
  }
  r->at++;
  r->left--;
  return true;
}

/* Exactly `count` digits. */
static bool digits(Read * r, int count, int * out) {
  int made = 0;
  if (r->left < (size_t)count) {
    return false;
  }
  for (int i = 0; i < count; i++) {
    if (r->at[i] < '0' || r->at[i] > '9') {
      return false;
    }
    made = made * 10 + (r->at[i] - '0');
  }
  r->at += count;
  r->left -= (size_t)count;
  *out = made;
  return true;
}

static void start(gpdf_Date * date) {
  memset(date, 0, sizeof *date);
  date->value[1] = 1;
  date->value[2] = 1;
}

static bool real(const gpdf_Date * date) {
  GCHRON_Date day;
  return gchron_date_create(date->value[0], date->value[1], date->value[2],
             &day) == GCHRON_OK &&
      date->value[3] < 24 && date->value[4] < 60 && date->value[5] < 60;
}

/* `+HH` or `-HH`, then minutes written as `form` has them. */
static bool offset(Read * r, gpdf_Date * out, bool pdf) {
  int sign = 1;
  int hours = 0;
  int minutes = 0;

  if (take(r, 'Z')) {
    out->zoned = true;
    if (!pdf) {
      return true;
    }
    /* Some write `Z00'00'`. */
    if (digits(r, 2, &hours)) {
      (void)take(r, '\'');
      if (digits(r, 2, &minutes)) {
        (void)take(r, '\'');
      }
    }
    return !hours && !minutes;
  }
  if (take(r, '-')) {
    sign = -1;
  } else if (!take(r, '+')) {
    return true;
  }
  if (!digits(r, 2, &hours)) {
    return false;
  }
  if (pdf) {
    (void)take(r, '\'');
    if (digits(r, 2, &minutes)) {
      (void)take(r, '\'');
    }
  } else if (!take(r, ':') || !digits(r, 2, &minutes)) {
    return false;
  }
  out->zoned = true;
  out->offset = sign * (hours * 60 + minutes);
  return hours < 24 && minutes < 60;
}

bool gpdf_date_from_pdf(const char * text, size_t length, gpdf_Date * out) {
  Read r = {text, length};

  start(out);
  /* The prefix is recommended, and old files leave it off. */
  if (take(&r, 'D') && !take(&r, ':')) {
    return false;
  }
  if (!digits(&r, 4, &out->value[0])) {
    return false;
  }
  for (out->parts = 1; out->parts < 6; out->parts++) {
    if (!digits(&r, 2, &out->value[out->parts])) {
      break;
    }
  }
  return offset(&r, out, true) && !r.left && real(out);
}

bool gpdf_date_from_xmp(const char * text, size_t length, gpdf_Date * out) {
  Read r = {text, length};

  start(out);
  if (!digits(&r, 4, &out->value[0])) {
    return false;
  }
  out->parts = 1;
  if (take(&r, '-')) {
    if (!digits(&r, 2, &out->value[1])) {
      return false;
    }
    out->parts = 2;
    if (take(&r, '-')) {
      if (!digits(&r, 2, &out->value[2])) {
        return false;
      }
      out->parts = 3;
      if (take(&r, 'T')) {
        if (!digits(&r, 2, &out->value[3]) || !take(&r, ':') ||
            !digits(&r, 2, &out->value[4])) {
          return false;
        }
        out->parts = 5;
        if (take(&r, ':')) {
          if (!digits(&r, 2, &out->value[5])) {
            return false;
          }
          out->parts = 6;
          /* A fraction of a second has no place in the other form. */
          if (take(&r, '.')) {
            int digit = 0;
            if (!digits(&r, 1, &digit)) {
              return false;
            }
            while (digits(&r, 1, &digit)) {
            }
          }
        }
        if (!offset(&r, out, false)) {
          return false;
        }
      }
    }
  }
  return !r.left && real(out);
}

void gpdf_date_to_pdf(const gpdf_Date * date, char out[GPDF_DATE_BYTES]) {
  size_t used = (size_t)snprintf(
      out, GPDF_DATE_BYTES, "D:%04d", date->value[0]);
  for (int i = 1; i < date->parts; i++) {
    used += (size_t)snprintf(
        out + used, GPDF_DATE_BYTES - used, "%02d", date->value[i]);
  }
  if (date->parts < 4 || !date->zoned) {
    return;
  }
  if (!date->offset) {
    (void)snprintf(out + used, GPDF_DATE_BYTES - used, "Z");
    return;
  }
  int away = date->offset < 0 ? -date->offset : date->offset;
  (void)snprintf(out + used, GPDF_DATE_BYTES - used, "%c%02d'%02d'",
      date->offset < 0 ? '-' : '+', away / 60, away % 60);
}

void gpdf_date_to_xmp(const gpdf_Date * date, char out[GPDF_DATE_BYTES]) {
  static const char BEFORE[6] = {0, '-', '-', 'T', ':', ':'};
  /* XMP has no time of day without its minutes. */
  int parts = date->parts == 4 ? 5 : date->parts;
  size_t used = (size_t)snprintf(
      out, GPDF_DATE_BYTES, "%04d", date->value[0]);
  for (int i = 1; i < parts; i++) {
    used += (size_t)snprintf(out + used, GPDF_DATE_BYTES - used, "%c%02d",
        BEFORE[i], date->value[i]);
  }
  if (parts < 4 || !date->zoned) {
    return;
  }
  if (!date->offset) {
    (void)snprintf(out + used, GPDF_DATE_BYTES - used, "Z");
    return;
  }
  int away = date->offset < 0 ? -date->offset : date->offset;
  (void)snprintf(out + used, GPDF_DATE_BYTES - used, "%c%02d:%02d",
      date->offset < 0 ? '-' : '+', away / 60, away % 60);
}

/* Seconds from an epoch, of a date whose fields are a real one. */
int64_t gpdf_date_instant(const gpdf_Date * date) {
  GCHRON_Date day;
  int64_t days = 0;
  (void)gchron_date_create(
      date->value[0], date->value[1], date->value[2], &day);
  (void)gchron_date_to_epoch_day(&day, &days);
  return days * 86400 + date->value[3] * 3600 +
      (date->value[4] - date->offset) * 60 + date->value[5];
}

bool gpdf_date_same(const gpdf_Date * a, const gpdf_Date * b) {
  int parts = a->parts < b->parts ? a->parts : b->parts;

  if (parts >= 4 && a->zoned && b->zoned) {
    int64_t unit = parts == 4 ? 3600 : parts == 5 ? 60 : 1;
    int64_t x = gpdf_date_instant(a);
    int64_t y = gpdf_date_instant(b);
    /* Rounded down, also before the epoch. */
    x -= (x % unit + unit) % unit;
    y -= (y % unit + unit) % unit;
    return x == y;
  }
  for (int i = 0; i < parts; i++) {
    if (a->value[i] != b->value[i]) {
      return false;
    }
  }
  return true;
}
