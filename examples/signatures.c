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
 * What each signature of a file says, and what checking it finds.
 *
 *     signatures [file.pdf]
 */

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/signature.h>

#include <stdio.h>
#include <stdlib.h>

static const char * const INTEGRITY[] = {"not checkable", "intact", "altered"};
static const char * const VERDICT[] = {
    "not checked", "verifies", "fails", "unsupported"};

int main(int argc, char ** argv) {
  const char * path =
      argc > 1 ? argv[1] : "tests/data/signatures/two-signatures.pdf";
  static unsigned char bytes[1 << 22];
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  size_t length;
  size_t count = 0;
  size_t i;
  int status = 1;
  FILE * file = fopen(path, "rb");

  if (!file) {
    perror(path);
    return 1;
  }
  length = fread(bytes, 1, sizeof bytes, file);
  fclose(file);
  if (gpdf_source_create_memory(NULL, bytes, length, &source) == GPDF_OK &&
      gpdf_doc_load(NULL, source, NULL, &doc) == GPDF_OK &&
      gpdf_doc_signature_count(doc, &count) == GPDF_OK) {
    status = 0;
    for (i = 0; i < count; i++) {
      GPDF_Signature signature;
      GPDF_SignatureReport report;
      if (gpdf_doc_signature(doc, i, &signature) != GPDF_OK ||
          gpdf_doc_signature_verify(doc, i, &report) != GPDF_OK) {
        status = 1;
        break;
      }
      printf("%s: integrity %s, signature %s, problems 0x%x%s\n",
          signature.name ? signature.name : "(unnamed)",
          INTEGRITY[report.integrity], VERDICT[report.signature],
          (unsigned)report.problems,
          report.whole_file ? "" : ", not the whole file");
      /* Whether the signer is to be trusted is not answered here:
       * report.certificate is the place to start. */
      gpdf_signature_report_clear(doc, &report);
    }
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
  return status;
}
