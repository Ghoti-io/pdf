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
 * Annotations.
 */

#include "../files.hpp"

#include <cmath>
#include <cstring>
#include <ghoti.io/pdf/annotation.h>
#include <vector>

using namespace files;

namespace {

const char * const SUBTYPES[] = {"Text", "Link", "FreeText", "Line", "Square",
    "Circle", "Polygon", "PolyLine", "Highlight", "Underline", "Squiggly",
    "StrikeOut", "Stamp", "Caret", "Ink", "Popup", "FileAttachment", "Sound",
    "Movie", "Widget", "Screen", "PrinterMark", "TrapNet", "Watermark", "3D",
    "Redact", "Projection", "RichMedia", "OfNoStandard"};
constexpr size_t SUBTYPE_COUNT = sizeof SUBTYPES / sizeof *SUBTYPES;

/* 1 catalog, 2 pages, 3 a page with one of every subtype, each with an entry
 * of its own, then 4 a second page. */
string every() {
  std::vector<string> objects = {"<</Type /Catalog /Pages 2 0 R>>",
      "<</Type /Pages /Count 2 /Kids [3 0 R 4 0 R]>>", "",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 100 100]>>"};
  string list;
  for (size_t i = 0; i < SUBTYPE_COUNT; i++) {
    list += std::to_string(objects.size() + 1) + " 0 R ";
    objects.push_back("<</Type /Annot /Subtype /" + string(SUBTYPES[i]) +
        " /Rect [9 8 1 2] /Contents (number " + std::to_string(i) +
        ") /Mine <</Own " + std::to_string(i) + ">>>>");
  }
  objects[2] = "<</Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Annots [" +
      list + "]>>";
  return file(objects);
}

size_t count(Loaded & l, size_t page = 0) {
  size_t n = 99;
  EXPECT_EQ(gpdf_doc_annotation_count(l.doc, page, &n), GPDF_OK);
  return n;
}

GPDF_Annotation at(Loaded & l, size_t i, size_t page = 0) {
  GPDF_Annotation a = {};
  EXPECT_EQ(gpdf_doc_annotation(l.doc, page, i, &a), GPDF_OK) << i;
  return a;
}

string dump(const GPDF_Object * object) {
  char * out = nullptr;
  size_t length = 0;
  EXPECT_EQ(gpdf_object_dump(nullptr, object, &out, &length), GPDF_OK);
  string made(out, length);
  free(out);
  return made;
}

TEST(Annotation, EveryTypeIsReadAndRoundTrips) {
  Loaded l(every());
  ASSERT_EQ(count(l), SUBTYPE_COUNT);
  EXPECT_EQ(static_cast<size_t>(GPDF_ANNOT_TYPE_COUNT), SUBTYPE_COUNT);
  std::vector<string> before;
  for (size_t i = 0; i < SUBTYPE_COUNT; i++) {
    const GPDF_Annotation a = at(l, i);
    EXPECT_EQ(static_cast<size_t>(a.type), (i + 1) % SUBTYPE_COUNT) << i;
    EXPECT_EQ(text(a.subtype), SUBTYPES[i]);
    EXPECT_EQ(a.rect.left, 1);
    EXPECT_EQ(a.rect.bottom, 2);
    EXPECT_EQ(a.rect.right, 9);
    EXPECT_EQ(a.rect.top, 8);
    EXPECT_EQ(a.opacity, 1);
    EXPECT_EQ(a.border_width, 1);
    before.push_back(dump(a.dictionary));
  }
  /* A change to each, of every type: nothing else of it moves. */
  for (size_t i = 0; i < SUBTYPE_COUNT; i++) {
    GPDF_Annotation a = {};
    a.title = "who";
    ASSERT_EQ(
        gpdf_doc_annotation_set(l.doc, 0, i, &a, GPDF_ANNOT_SET_TITLE),
        GPDF_OK)
        << i;
  }
  Loaded back(saved(l));
  ASSERT_EQ(count(back), SUBTYPE_COUNT);
  for (size_t i = 0; i < SUBTYPE_COUNT; i++) {
    const GPDF_Annotation a = at(back, i);
    EXPECT_EQ(text(a.title), "who");
    EXPECT_NE(dump(a.dictionary).find("/Mine"), string::npos) << i;
    EXPECT_EQ(text(a.contents), "number " + std::to_string(i));
  }
}

double POINTS[] = {1, 2, 3, 4, 5, 6, 7, 8};
const GPDF_AnnotationStroke STROKES[] = {{POINTS, 4}, {POINTS + 4, 4}};

/** An annotation of a type with what it cannot be without, and the bits. */
GPDF_Annotation made(GPDF_AnnotationType type, uint32_t * fields) {
  static const uint8_t URI[] = "http://example.invalid/";
  static const GPDF_AttachmentFile FILE_ = {
      "f.txt", "data", 4, nullptr, nullptr, nullptr, nullptr, nullptr};
  GPDF_Annotation a = {};
  a.type = type;
  a.rect = {10, 20, 30, 40};
  *fields = GPDF_ANNOT_SET_RECT;
  switch (type) {
  case GPDF_ANNOT_LINK:
    a.uri = URI;
    a.uri_length = sizeof URI - 1;
    *fields |= GPDF_ANNOT_SET_URI;
    break;
  case GPDF_ANNOT_FREE_TEXT:
    a.default_appearance = "/Helv 9 Tf 0 g";
    *fields |= GPDF_ANNOT_SET_DEFAULT_APPEARANCE;
    break;
  case GPDF_ANNOT_LINE:
    memcpy(a.line, POINTS, sizeof a.line);
    *fields |= GPDF_ANNOT_SET_LINE;
    break;
  case GPDF_ANNOT_POLYGON:
  case GPDF_ANNOT_POLYLINE:
    a.vertices = POINTS;
    a.vertex_count = 6;
    *fields |= GPDF_ANNOT_SET_VERTICES;
    break;
  case GPDF_ANNOT_HIGHLIGHT:
  case GPDF_ANNOT_UNDERLINE:
  case GPDF_ANNOT_SQUIGGLY:
  case GPDF_ANNOT_STRIKE_OUT:
    a.quads = POINTS;
    a.quad_count = 8;
    *fields |= GPDF_ANNOT_SET_QUADS;
    break;
  case GPDF_ANNOT_INK:
    a.ink = STROKES;
    a.ink_count = 2;
    *fields |= GPDF_ANNOT_SET_INK;
    break;
  case GPDF_ANNOT_FILE_ATTACHMENT:
    a.file = &FILE_;
    *fields |= GPDF_ANNOT_SET_FILE;
    break;
  default:
    break;
  }
  return a;
}

string two_pages() {
  return file({"<</Type /Catalog /Pages 2 0 R>>",
      "<</Type /Pages /Count 2 /Kids [3 0 R 4 0 R]>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 100 100]>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 100 100]>>"});
}

TEST(Annotation, MakesEachTypeThatIsMade) {
  Loaded l(two_pages());
  size_t made_count = 0;
  for (int t = 0; t < GPDF_ANNOT_TYPE_COUNT; t++) {
    const auto type = static_cast<GPDF_AnnotationType>(t);
    uint32_t fields = 0;
    GPDF_Annotation a = made(type, &fields);
    if (type == GPDF_ANNOT_POPUP) {
      a.parent = at(l, 0).ref;
      fields |= GPDF_ANNOT_SET_PARENT;
    }
    size_t index = 99;
    const GPDF_Result r =
        gpdf_doc_annotation_add(l.doc, 0, &a, fields, &index);
    const bool refused = t == GPDF_ANNOT_UNKNOWN || t == GPDF_ANNOT_SOUND ||
        t == GPDF_ANNOT_MOVIE || t == GPDF_ANNOT_WIDGET ||
        t == GPDF_ANNOT_SCREEN || t == GPDF_ANNOT_PRINTER_MARK ||
        t == GPDF_ANNOT_TRAP_NET || t == GPDF_ANNOT_WATERMARK ||
        t == GPDF_ANNOT_3D || t == GPDF_ANNOT_REDACT ||
        t == GPDF_ANNOT_PROJECTION || t == GPDF_ANNOT_RICH_MEDIA;
    EXPECT_EQ(r, refused ? GPDF_ERR_UNSUPPORTED : GPDF_OK) << t;
    if (r == GPDF_OK) {
      EXPECT_EQ(index, made_count) << t;
      made_count++;
    }
  }
  Loaded back(saved(l));
  ASSERT_EQ(count(back), made_count);
  EXPECT_EQ(made_count, 17u);
  EXPECT_EQ(count(back, 1), 0u);
  for (size_t i = 0; i < made_count; i++) {
    const GPDF_Annotation a = at(back, i);
    uint32_t fields = 0;
    const GPDF_Annotation want = made(a.type, &fields);
    EXPECT_EQ(a.flags, 4u) << i;
    EXPECT_EQ(a.rect.left, 10) << i;
    EXPECT_EQ(a.uri_length, want.uri_length) << i;
    EXPECT_EQ(a.quad_count, want.quad_count) << i;
    EXPECT_EQ(a.vertex_count, want.vertex_count) << i;
    EXPECT_EQ(a.ink_count, want.ink_count) << i;
    EXPECT_EQ(a.has_line, a.type == GPDF_ANNOT_LINE) << i;
    switch (a.type) {
    case GPDF_ANNOT_LINE:
      EXPECT_EQ(a.line[3], 4);
      break;
    case GPDF_ANNOT_INK:
      EXPECT_EQ(a.ink[1].count, 4u);
      EXPECT_EQ(a.ink[1].points[0], 5);
      break;
    case GPDF_ANNOT_FREE_TEXT:
      EXPECT_EQ(text(a.default_appearance), "/Helv 9 Tf 0 g");
      break;
    case GPDF_ANNOT_LINK:
      EXPECT_EQ(text(a.action), "URI");
      EXPECT_EQ(string(reinterpret_cast<const char *>(a.uri), a.uri_length),
          "http://example.invalid/");
      break;
    case GPDF_ANNOT_FILE_ATTACHMENT:
      EXPECT_EQ(text(a.file_name), "f.txt");
      break;
    case GPDF_ANNOT_POPUP:
      EXPECT_EQ(a.parent.number, at(back, 0).ref.number);
      EXPECT_EQ(at(back, 0).popup.number, a.ref.number);
      break;
    default:
      break;
    }
  }
  /* The file is listed where attachments are. */
  size_t files_ = 0;
  ASSERT_EQ(gpdf_doc_attachment_count(back.doc, &files_), GPDF_OK);
  EXPECT_EQ(files_, 1u);
}

constexpr uint32_t COMMON_BITS = GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_FLAGS |
    GPDF_ANNOT_SET_CONTENTS | GPDF_ANNOT_SET_NAME | GPDF_ANNOT_SET_TITLE |
    GPDF_ANNOT_SET_SUBJECT | GPDF_ANNOT_SET_MODIFIED |
    GPDF_ANNOT_SET_CREATED | GPDF_ANNOT_SET_ICON | GPDF_ANNOT_SET_COLOR |
    GPDF_ANNOT_SET_INTERIOR_COLOR | GPDF_ANNOT_SET_BORDER |
    GPDF_ANNOT_SET_OPACITY | GPDF_ANNOT_SET_REPLY;

GPDF_Annotation everything() {
  GPDF_Annotation a = {};
  a.type = GPDF_ANNOT_TEXT;
  a.rect = {1, 2, 3.5, 4};
  a.flags = 28;
  a.contents = "\xC3\xA9 said";
  a.name = "n1";
  a.title = "me";
  a.subject = "it";
  a.modified = "2026-01-02T03:04:05Z";
  a.created = "2026-01-01";
  a.icon = "Comment";
  a.color = {3, {1, 0.5, 0}};
  a.interior_color = {1, {0.25}};
  a.border_width = 2;
  a.border_style = 'D';
  a.opacity = 0.5;
  a.open = true;
  return a;
}

TEST(Annotation, TheCommonMembersAreWrittenAndRead) {
  Loaded l(two_pages());
  GPDF_Annotation a = everything();
  ASSERT_EQ(gpdf_doc_annotation_add(
                l.doc, 0, &a, COMMON_BITS | GPDF_ANNOT_SET_OPEN, nullptr),
      GPDF_OK);
  a.in_reply_to = at(l, 0).ref;
  a.reply_type = "Group";
  ASSERT_EQ(gpdf_doc_annotation_add(l.doc, 0, &a, COMMON_BITS, nullptr),
      GPDF_OK);
  Loaded back(saved(l));
  const GPDF_Annotation b = at(back, 0);
  EXPECT_EQ(b.rect.right, 3.5);
  EXPECT_EQ(b.flags, 28u);
  EXPECT_EQ(text(b.contents), "\xC3\xA9 said");
  EXPECT_EQ(text(b.name), "n1");
  EXPECT_EQ(text(b.title), "me");
  EXPECT_EQ(text(b.subject), "it");
  EXPECT_EQ(text(b.modified), "2026-01-02T03:04:05Z");
  EXPECT_EQ(text(b.created), "2026-01-01");
  EXPECT_EQ(text(b.icon), "Comment");
  EXPECT_EQ(b.color.count, 3u);
  EXPECT_EQ(b.color.value[1], 0.5);
  EXPECT_EQ(b.interior_color.count, 1u);
  EXPECT_EQ(b.border_width, 2);
  EXPECT_EQ(b.border_style, 'D');
  EXPECT_EQ(b.opacity, 0.5);
  EXPECT_TRUE(b.open);
  EXPECT_EQ(b.in_reply_to.number, 0u);
  EXPECT_EQ(at(back, 1).in_reply_to.number, b.ref.number);
  EXPECT_EQ(text(at(back, 1).reply_type), "Group");

  /* Nothing, taken out again. */
  GPDF_Annotation none = {};
  ASSERT_EQ(gpdf_doc_annotation_set(back.doc, 0, 1, &none,
                GPDF_ANNOT_SET_CONTENTS | GPDF_ANNOT_SET_NAME |
                    GPDF_ANNOT_SET_MODIFIED | GPDF_ANNOT_SET_ICON |
                    GPDF_ANNOT_SET_COLOR | GPDF_ANNOT_SET_REPLY),
      GPDF_OK);
  const GPDF_Annotation c = at(back, 1);
  EXPECT_EQ(c.contents, nullptr);
  EXPECT_EQ(c.name, nullptr);
  EXPECT_EQ(c.modified, nullptr);
  EXPECT_EQ(c.icon, nullptr);
  EXPECT_EQ(c.color.count, 0u);
  EXPECT_EQ(c.in_reply_to.number, 0u);
  EXPECT_EQ(c.reply_type, nullptr);
  EXPECT_EQ(text(c.title), "me");
}

TEST(Annotation, ALinkGoesToAPage) {
  Loaded l(two_pages());
  GPDF_Annotation a = {};
  a.type = GPDF_ANNOT_LINK;
  a.rect = {0, 0, 1, 1};
  a.destination.kind = GPDF_DESTINATION_XYZ;
  a.destination.page = 1;
  a.destination.given = GPDF_DESTINATION_TOP;
  a.destination.top = 77;
  ASSERT_EQ(gpdf_doc_annotation_add(l.doc, 0, &a,
                GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_DESTINATION, nullptr),
      GPDF_OK);
  GPDF_Annotation b = at(l, 0);
  EXPECT_EQ(b.destination.kind, GPDF_DESTINATION_XYZ);
  EXPECT_EQ(b.destination.page, 1u);
  EXPECT_EQ(b.destination.given, GPDF_DESTINATION_TOP);
  EXPECT_EQ(b.destination.top, 77);
  EXPECT_EQ(b.action, nullptr);

  /* Turned into an address, the destination goes, and back. */
  static const uint8_t URI[] = "u:x";
  a.uri = URI;
  a.uri_length = 3;
  ASSERT_EQ(
      gpdf_doc_annotation_set(l.doc, 0, 0, &a, GPDF_ANNOT_SET_URI), GPDF_OK);
  b = at(l, 0);
  EXPECT_EQ(b.destination.kind, GPDF_DESTINATION_NONE);
  EXPECT_EQ(b.uri_length, 3u);
  a.destination.kind = GPDF_DESTINATION_FIT;
  ASSERT_EQ(gpdf_doc_annotation_set(
                l.doc, 0, 0, &a, GPDF_ANNOT_SET_DESTINATION),
      GPDF_OK);
  b = at(l, 0);
  EXPECT_EQ(b.destination.kind, GPDF_DESTINATION_FIT);
  EXPECT_EQ(b.action, nullptr);
}

TEST(Annotation, WhatCannotBeWrittenChangesNothing) {
  Loaded l(two_pages());
  const auto refused = [&](GPDF_Annotation a, uint32_t fields) {
    EXPECT_EQ(gpdf_doc_annotation_add(l.doc, 0, &a, fields, nullptr),
        GPDF_ERR_INVALID)
        << fields;
    EXPECT_FALSE(gpdf_doc_is_changed(l.doc)) << fields;
  };
  GPDF_Annotation a = everything();
  refused(a, GPDF_ANNOT_SET_TITLE); /* No rectangle. */
  refused(a, GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_INK); /* Not a note's. */
  a.type = GPDF_ANNOT_HIGHLIGHT;
  refused(a, GPDF_ANNOT_SET_RECT);
  a.quads = POINTS;
  a.quad_count = 4;
  refused(a, GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_QUADS);
  a.type = GPDF_ANNOT_LINK;
  refused(a, GPDF_ANNOT_SET_RECT);
  a = everything();
  a.rect = {3, 0, 1, 1};
  refused(a, GPDF_ANNOT_SET_RECT);
  a = everything();
  a.color.count = 2;
  refused(a, GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_COLOR);
  a = everything();
  a.color.value[0] = 2;
  refused(a, GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_COLOR);
  a = everything();
  a.opacity = NAN;
  refused(a, GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_OPACITY);
  a = everything();
  a.modified = "yesterday";
  refused(a, GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_MODIFIED);
  a = everything();
  a.title = "\xff";
  refused(a, GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_TITLE);
  a = everything();
  a.border_style = 'X';
  refused(a, GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_BORDER);
  a.type = GPDF_ANNOT_POPUP;
  a.parent = {77, 0};
  refused(a, GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_PARENT);
  a = everything();
  EXPECT_EQ(gpdf_doc_annotation_add(
                l.doc, 9, &a, GPDF_ANNOT_SET_RECT, nullptr),
      GPDF_ERR_INVALID);
  GPDF_Annotation out = {};
  EXPECT_EQ(gpdf_doc_annotation(l.doc, 0, 0, &out), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_annotation_remove(l.doc, 0, 0), GPDF_ERR_INVALID);
}

/* 3 a page with: 4 a note with 5 its popup and 7 its appearance, 6 a reply,
 * a link written inline, and a widget. */
string threaded() {
  return file({"<</Type /Catalog /Pages 2 0 R>>",
      "<</Type /Pages /Count 1 /Kids [3 0 R]>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Annots [4 0 R"
      " 5 0 R 6 0 R <</Subtype /Link /Rect [0 0 1 1]>> 8 0 R]>>",
      "<</Subtype /Text /Rect [0 0 5 5] /Popup 5 0 R /AP <</N 7 0 R>>"
      " /AS /on /RC (rich) /Contents (old)>>",
      "<</Subtype /Popup /Rect [0 0 1 1] /Parent 4 0 R>>",
      "<</Subtype /Text /Rect [0 0 5 5] /IRT 4 0 R /RT /R>>",
      stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1]", "q Q"),
      "<</Subtype /Widget /Rect [0 0 1 1]>>"});
}

TEST(Annotation, MovingKeepsTheAppearanceAndRecoloringDoesNot) {
  Loaded l(threaded());
  GPDF_Annotation a = {};
  a.rect = {1, 1, 9, 9};
  ASSERT_EQ(
      gpdf_doc_annotation_set(l.doc, 0, 0, &a, GPDF_ANNOT_SET_RECT), GPDF_OK);
  EXPECT_TRUE(at(l, 0).has_appearance);
  EXPECT_FALSE(l.reported(GPDF_DIAG_APPEARANCE_REMOVED));
  a.color = {1, {0}};
  ASSERT_EQ(
      gpdf_doc_annotation_set(l.doc, 0, 0, &a, GPDF_ANNOT_SET_COLOR), GPDF_OK);
  EXPECT_FALSE(at(l, 0).has_appearance);
  EXPECT_EQ(at(l, 0).appearance_state, nullptr);
  EXPECT_TRUE(l.reported(GPDF_DIAG_APPEARANCE_REMOVED));
  /* A new one in its place is not stale; the rich text goes with the old
   * contents. */
  a.appearance = {7, 0};
  a.contents = "new";
  ASSERT_EQ(gpdf_doc_annotation_set(l.doc, 0, 0, &a,
                GPDF_ANNOT_SET_APPEARANCE | GPDF_ANNOT_SET_CONTENTS |
                    GPDF_ANNOT_SET_COLOR),
      GPDF_OK);
  EXPECT_TRUE(at(l, 0).has_appearance);
  EXPECT_EQ(dump(at(l, 0).dictionary).find("/RC"), string::npos);
  a.appearance = {4, 0};
  EXPECT_EQ(gpdf_doc_annotation_set(
                l.doc, 0, 0, &a, GPDF_ANNOT_SET_APPEARANCE),
      GPDF_ERR_INVALID);
}

TEST(Annotation, OneWrittenInlineIsChangedOnItsPage) {
  Loaded l(threaded());
  GPDF_Annotation a = {};
  a.contents = "inline";
  ASSERT_EQ(gpdf_doc_annotation_set(
                l.doc, 0, 3, &a, GPDF_ANNOT_SET_CONTENTS),
      GPDF_OK);
  Loaded back(saved(l));
  EXPECT_EQ(at(back, 3).ref.number, 0u);
  EXPECT_EQ(text(at(back, 3).contents), "inline");
  EXPECT_EQ(count(back), 5u);
}

TEST(Annotation, RemovingTakesThePopupAndFreesTheReplies) {
  Loaded l(threaded());
  EXPECT_EQ(gpdf_doc_annotation_remove(l.doc, 0, 4), GPDF_ERR_UNSUPPORTED);
  ASSERT_EQ(gpdf_doc_annotation_remove(l.doc, 0, 0), GPDF_OK);
  ASSERT_EQ(count(l), 3u);
  EXPECT_EQ(at(l, 0).in_reply_to.number, 0u);
  EXPECT_EQ(at(l, 0).reply_type, nullptr);
  const GPDF_Object * object = nullptr;
  for (uint32_t n : {4u, 5u}) {
    ASSERT_EQ(gpdf_doc_resolve(l.doc, {n, 0}, &object), GPDF_OK);
    EXPECT_EQ(gpdf_object_type(object), GPDF_OBJECT_NULL) << n;
  }
  /* The inline one, and then the last. */
  ASSERT_EQ(gpdf_doc_annotation_remove(l.doc, 0, 1), GPDF_OK);
  ASSERT_EQ(count(l), 2u);
  ASSERT_EQ(gpdf_doc_annotation_remove(l.doc, 0, 0), GPDF_OK);

  /* A popup alone leaves its parent without one. */
  Loaded other(threaded());
  ASSERT_EQ(gpdf_doc_annotation_remove(other.doc, 0, 1), GPDF_OK);
  EXPECT_EQ(at(other, 0).popup.number, 0u);
}

TEST(Annotation, TheOlderBorderArrayIsRead) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>",
      "<</Type /Pages /Count 1 /Kids [3 0 R]>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Annots ["
      "<</Subtype /Square /Rect [0 0 1 1] /Border [0 0 5]>>"
      " <</Subtype /Square /Rect [0 0 1 1] /Border [0 0 2 [3]]>>]>>"}));
  EXPECT_EQ(at(l, 0).border_width, 5);
  EXPECT_EQ(at(l, 0).border_style, 'S');
  EXPECT_EQ(at(l, 1).border_width, 2);
  EXPECT_EQ(at(l, 1).border_style, 'D');
}

TEST(AllocationFailure, ReadingAndWritingAnnotations) {
  const string source = threaded();
  for (size_t n = 0;; n++) {
    Failing failing;
    GPDF_Result r = GPDF_OK;
    {
      Loaded l(source, &failing.allocator);
      ASSERT_EQ(l.result, GPDF_OK);
      failing.left = n;
      GPDF_Annotation a = {};
      for (size_t i = 0; r == GPDF_OK && i < 5; i++) {
        r = gpdf_doc_annotation(l.doc, 0, i, &a);
      }
      if (r == GPDF_OK) {
        uint32_t fields = 0;
        const GPDF_Annotation file_ =
            made(GPDF_ANNOT_FILE_ATTACHMENT, &fields);
        r = gpdf_doc_annotation_add(l.doc, 0, &file_, fields, nullptr);
      }
      if (r == GPDF_OK) {
        uint32_t bits = 0;
        GPDF_Annotation popup = made(GPDF_ANNOT_POPUP, &bits);
        popup.parent = {6, 0};
        r = gpdf_doc_annotation_add(l.doc, 0, &popup,
            GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_PARENT, nullptr);
      }
      if (r == GPDF_OK) {
        const GPDF_Annotation e = everything();
        r = gpdf_doc_annotation_set(l.doc, 0, 3, &e,
            GPDF_ANNOT_SET_TITLE | GPDF_ANNOT_SET_COLOR);
      }
      if (r == GPDF_OK) {
        r = gpdf_doc_annotation_remove(l.doc, 0, 0);
      }
      failing.left = SIZE_MAX;
    }
    EXPECT_EQ(failing.live, 0u) << n;
    if (!failing.failed) {
      EXPECT_EQ(r, GPDF_OK);
      break;
    }
    ASSERT_EQ(r, GPDF_ERR_OOM) << n;
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
