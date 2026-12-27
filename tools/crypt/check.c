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
 * For every file listed: an encrypted one that opens is written without its
 * encryption, and another is written plain and encrypted, for compare.py to
 * show to other readers.
 *
 *     check <directory> <list of files> <passwords>
 *
 * Line `n` of the list gives `<directory>/<n>.open.pdf`, or `<n>.plain.pdf` and
 * `<n>.sealed.pdf`, and a line of `<directory>/report`.
 */

#include <ghoti.io/pdf/pdf.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The same bytes from one run to the next. */
static GPDF_Result counting(void * context, void * out, size_t n) {
  unsigned * next = context;
  unsigned char * bytes = out;
  for (size_t i = 0; i < n; i++) {
    *next = *next * 1103515245u + 12345u;
    bytes[i] = (unsigned char)(*next >> 16);
  }
  return GPDF_OK;
}

static GPDF_Result to_file(void * context, const void * bytes, size_t length) {
  return fwrite(bytes, 1, length, context) == length ? GPDF_OK : GPDF_ERR_IO;
}

static GPDF_Result save(GPDF_Doc * doc, const GPDF_SaveOptions * options,
    const char * directory, unsigned n, const char * kind) {
  char path[4096];
  FILE * out;
  GPDF_Result result;

  snprintf(path, sizeof path, "%s/%u.%s.pdf", directory, n, kind);
  out = fopen(path, "wb");
  if (!out) {
    return GPDF_ERR_IO;
  }
  result = gpdf_doc_save(doc, options, to_file, out);
  if (fclose(out) && result == GPDF_OK) {
    result = GPDF_ERR_IO;
  }
  if (result != GPDF_OK) {
    remove(path);
  }
  return result;
}

static int has(const GPDF_Doc * doc, GPDF_DiagnosticCode code) {
  const GPDF_Diagnostics * d = gpdf_doc_diagnostics(doc);
  for (size_t i = 0; i < gpdf_diagnostics_count(d); i++) {
    if (gpdf_diagnostics_get(d, i)->code == code) {
      return 1;
    }
  }
  return 0;
}

/* The password the list gives for a file, or "". */
static void password_of(const char * list, const char * path, char * out,
    size_t room) {
  const char * name = strrchr(path, '/');
  char line[1024];
  FILE * in = fopen(list, "rb");

  name = name ? name + 1 : path;
  out[0] = 0;
  while (in && fgets(line, sizeof line, in)) {
    char * tab = strchr(line, '\t');
    line[strcspn(line, "\r\n")] = 0;
    if (tab && (size_t)(tab - line) == strlen(name) &&
        !strncmp(line, name, strlen(name))) {
      snprintf(out, room, "%s", tab + 1);
    }
  }
  if (in) {
    fclose(in);
  }
}

static void one(const char * directory, unsigned n, const char * path,
    const char * passwords, FILE * report) {
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  GPDF_LoadOptions load = {0};
  GPDF_SaveOptions options = {0};
  char password[256];
  unsigned char * data;
  FILE * in = fopen(path, "rb");
  long size;

  if (!in || fseek(in, 0, SEEK_END) || (size = ftell(in)) < 0 ||
      fseek(in, 0, SEEK_SET) || !(data = malloc((size_t)size + 1))) {
    fprintf(report, "%u\tunread\n", n);
    if (in) {
      fclose(in);
    }
    return;
  }
  if (fread(data, 1, (size_t)size, in) != (size_t)size) {
    size = 0;
  }
  fclose(in);
  password_of(passwords, path, password, sizeof password);
  load.password = password;
  load.password_length = strlen(password);
  if (gpdf_source_create_memory(NULL, data, (size_t)size, &source) != GPDF_OK ||
      gpdf_doc_load(NULL, source, &load, &doc) != GPDF_OK) {
    fprintf(report, "%u\trefused\n", n);
  } else if (gpdf_doc_is_locked(doc)) {
    GPDF_Encryption e;
    fprintf(report, "%u\t%s\n", n,
        gpdf_doc_encryption(doc, &e) == GPDF_OK ? "locked" : "unsupported");
  } else {
    options.mode = GPDF_SAVE_REWRITE;
    options.break_signatures = true;
    if (gpdf_doc_is_encrypted(doc)) {
      GPDF_Result result;
      options.encryption = GPDF_ENCRYPTION_REMOVE;
      result = save(doc, &options, directory, n, "open");
      fprintf(report, "%u\topened\t%s\t%s\t%s\n", n,
          gpdf_result_string(result),
          has(doc, GPDF_DIAG_DECRYPT) ? "undecrypted" : "clean", password);
    } else {
      GPDF_EncryptOptions encrypt = {0};
      unsigned state = n;
      GPDF_Result plain = save(doc, &options, directory, n, "plain");
      GPDF_Result sealed;
      encrypt.user_password = "u";
      encrypt.user_password_length = 1;
      encrypt.owner_password = "o";
      encrypt.owner_password_length = 1;
      encrypt.permissions = GPDF_PERMIT_ALL;
      options.encryption = GPDF_ENCRYPTION_SET;
      options.encrypt = &encrypt;
      options.random = counting;
      options.random_context = &state;
      sealed = save(doc, &options, directory, n, "sealed");
      fprintf(report, "%u\tsealed\t%s\t%s\n", n, gpdf_result_string(plain),
          gpdf_result_string(sealed));
    }
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
  free(data);
}

int main(int argc, char ** argv) {
  char path[4096];
  char name[4096];
  FILE * list;
  FILE * report;
  unsigned n = 0;

  if (argc != 4 || !(list = fopen(argv[2], "rb"))) {
    fprintf(stderr, "usage: check <directory> <list> <passwords>\n");
    return 2;
  }
  snprintf(name, sizeof name, "%s/report", argv[1]);
  report = fopen(name, "wb");
  if (!report) {
    fclose(list);
    return 2;
  }
  while (fgets(path, sizeof path, list)) {
    path[strcspn(path, "\r\n")] = 0;
    one(argv[1], ++n, path, argv[3], report);
  }
  fclose(list);
  return fclose(report) ? 2 : 0;
}
