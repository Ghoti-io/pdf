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
 * Annotations as FDF and XFDF.
 */

#include "../files.hpp"

#include <gtest/gtest.h>

using namespace files;

namespace {

/* Two pages; on the first one annotation of each sort that travels. */
string annotated() {
  const string at = "/Type /Annot /Rect [1 2 30.5 40] /P 3 0 R ";
  return file({"<</Type /Catalog /Pages 2 0 R>>",
      "<</Type /Pages /Count 2 /Kids [3 0 R 4 0 R]>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Annots [5 0 R 6 0 R "
      "7 0 R 8 0 R 9 0 R 10 0 R 11 0 R 12 0 R 13 0 R 17 0 R]>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 100 100]>>",
      "<<" + at + "/Subtype /Text /NM (n1) /T (Ada) /Contents (First <&> note) "
          "/Subj (s) /M (D:20260102030405Z) /CreationDate (D:20260101000000Z) "
          "/F 132 /C [1 0 0] /CA 0.5 /Name /Comment /Open true /Popup 6 0 R "
          "/A <</S /JavaScript /JS (x)>> /Seen 3 0 R>>",
      "<<" + at + "/Subtype /Popup /Parent 5 0 R /Open false>>",
      "<<" + at + "/Subtype /Text /NM (n2) /IRT 5 0 R /RT /Group "
          "/Contents (Reply)>>",
      "<<" + at + "/Subtype /Highlight /NM (h) /C [0.5] "
          "/QuadPoints [1 2 3 4 5 6 7 8]>>",
      "<<" + at + "/Subtype /Line /NM (l) /L [1 2 3 4] /LE [/OpenArrow /None] "
          "/LL 4 /Cap true /CO [1 -2] /IT /LineDimension "
          "/BS <</W 2 /S /D /D [3 1]>> /IC [0 1 0]>>",
      "<<" + at + "/Subtype /Polygon /NM (p) /Vertices [1 2 3 4 5 6] "
          "/BE <</S /C /I 2>> /IT /PolygonDimension>>",
      "<<" + at + "/Subtype /Ink /NM (i) /InkList [[1 2 3 4] [5 6]] >>",
      "<<" + at + "/Subtype /FreeText /NM (f) /DA (0 g /Helv 12 Tf) /Q 2 "
          "/RC (<?xml version=\"1.0\"?><body xmlns=\"http://www.w3.org/1999/xhtml\">"
          "<p>rich</p></body>) /AP <</N 16 0 R>>>>",
      "<<" + at + "/Subtype /FileAttachment /NM (a) /FS 14 0 R /Name /Tag>>",
      "<</Type /Filespec /F (data.bin) /UF (data.bin) /EF <</F 15 0 R>>>>",
      stream("/Type /EmbeddedFile /Subtype /text#2Fplain", "attached"),
      stream("/Type /XObject /Subtype /Form /BBox [0 0 5 5]", "0 g"),
      "<<" + at + "/Subtype /Link /NM (x) /A <</S /URI /URI (u)>>>>"});
}

string blank() {
  return file({"<</Type /Catalog /Pages 2 0 R>>",
      "<</Type /Pages /Count 2 /Kids [3 0 R 4 0 R]>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 100 100]>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 100 100]>>"});
}

string exported(Loaded & l, GPDF_FormFormat format) {
  GPDF_Decoded out = {};
  EXPECT_EQ(gpdf_doc_annotation_export(l.doc, format, nullptr, &out), GPDF_OK);
  string made = out.data ? string((const char *)out.data, out.length) : "";
  gpdf_decoded_clear(&out, gpdf_allocator_default());
  return made;
}

GPDF_AnnotationImport imported(
    Loaded & l, const string & data, GPDF_Result expected = GPDF_OK) {
  GPDF_AnnotationImport report = {};
  EXPECT_EQ(gpdf_doc_annotation_import(l.doc, data.data(), data.size(), &report),
      expected)
      << data;
  return report;
}

size_t count(Loaded & l, size_t page = 0) {
  size_t n = 0;
  EXPECT_EQ(gpdf_doc_annotation_count(l.doc, page, &n), GPDF_OK);
  return n;
}

GPDF_Annotation named(Loaded & l, const string & name) {
  GPDF_Annotation a = {};
  for (size_t i = 0, n = count(l); i < n; i++) {
    EXPECT_EQ(gpdf_doc_annotation(l.doc, 0, i, &a), GPDF_OK);
    if (a.name && name == a.name) {
      return a;
    }
  }
  ADD_FAILURE() << "no annotation " << name;
  return {};
}

/* What both formats carry, of a document the data was imported into. */
void check_carried(Loaded & l) {
  GPDF_Annotation a = named(l, "n1");
  EXPECT_STREQ(a.title, "Ada");
  EXPECT_STREQ(a.contents, "First <&> note");
  EXPECT_STREQ(a.subject, "s");
  EXPECT_EQ(a.flags, 132u);
  EXPECT_EQ(a.opacity, 0.5);
  EXPECT_STREQ(a.icon, "Comment");
  EXPECT_TRUE(a.open);
  EXPECT_EQ(a.action, nullptr);
  EXPECT_EQ(a.rect.right, 30.5);
  ASSERT_EQ(a.color.count, 3u);
  EXPECT_EQ(a.color.value[0], 1);
  ASSERT_NE(a.popup.number, 0u);
  const GPDF_Ref first = a.ref;
  EXPECT_EQ(named(l, "n2").in_reply_to.number, first.number);
  EXPECT_STREQ(named(l, "n2").reply_type, "Group");
  EXPECT_EQ(named(l, "h").quad_count, 8u);
  a = named(l, "l");
  EXPECT_EQ(a.line[3], 4);
  EXPECT_STREQ(a.line_endings[0], "OpenArrow");
  EXPECT_EQ(a.border_width, 2);
  EXPECT_EQ(a.border_style, 'D');
  EXPECT_EQ(a.interior_color.value[1], 1);
  EXPECT_EQ(named(l, "p").vertex_count, 6u);
  a = named(l, "i");
  ASSERT_EQ(a.ink_count, 2u);
  EXPECT_EQ(a.ink[1].count, 2u);
  a = named(l, "f");
  EXPECT_STREQ(a.default_appearance, "0 g /Helv 12 Tf");
  EXPECT_EQ(a.quadding, 2);
  EXPECT_STREQ(named(l, "a").file_name, "data.bin");
}

/* The entries no member of GPDF_Annotation reads, as XFDF writes them. */
const char * const WRITTEN[] = {"leaderLength=\"4\"", "caption=\"yes\"",
    "caption-offset-h=\"1\"", "caption-offset-v=\"-2\"",
    "intent=\"LineDimension\"", "dashes=\"3,1\"", "style=\"dash\"",
    "style=\"cloudy\" intensity=\"2\"", "intent=\"polygon-dimension\"",
    "<gesture>1,2;3,4</gesture>", "<vertices>1,2;3,4;5,6</vertices>",
    "justification=\"right\"", "<p>rich</p></body></contents-richtext>",
    "mimetype=\"text/plain\"", "length=\"8\">6174746163686564</data>",
    "inreplyto=\"n1\" replyType=\"group\"", "color=\"#808080\"",
    "flags=\"print,locked\"", "<popup page=\"0\"", "open=\"no\""};

TEST(AnnotData, FdfCarriesThemWhole) {
  Loaded from(annotated());
  const string data = exported(from, GPDF_FORM_FDF);
  EXPECT_EQ(data.find("JavaScript"), string::npos);
  EXPECT_EQ(data.find("/Link"), string::npos);
  EXPECT_EQ(data.find("MediaBox"), string::npos);
  Loaded to(blank());
  GPDF_AnnotationImport did = imported(to, data);
  EXPECT_EQ(did.added, 9u);
  EXPECT_EQ(did.replaced, 0u);
  EXPECT_EQ(did.refused, 0u);
  check_carried(to);
  EXPECT_TRUE(named(to, "f").has_appearance);
  /* What was carried is carried again, to the letter. */
  const string again = exported(to, GPDF_FORM_XFDF);
  EXPECT_EQ(again, exported(from, GPDF_FORM_XFDF));
  for (const char * one : WRITTEN) {
    EXPECT_NE(again.find(one), string::npos) << one << "\n" << again;
  }
}

TEST(AnnotData, XfdfCarriesWhatItHasNamesFor) {
  Loaded from(annotated());
  const string data = exported(from, GPDF_FORM_XFDF);
  Loaded to(blank());
  GPDF_AnnotationImport did = imported(to, data);
  EXPECT_EQ(did.added, 9u);
  EXPECT_EQ(did.refused, 0u) << data;
  check_carried(to);
  EXPECT_EQ(exported(to, GPDF_FORM_XFDF), data);
}

TEST(AnnotData, OneOfTheSameNameTakesItsPlace) {
  for (GPDF_FormFormat format : {GPDF_FORM_FDF, GPDF_FORM_XFDF}) {
    Loaded from(annotated());
    const string data = exported(from, format);
    const size_t before = count(from);
    const uint32_t ref = named(from, "n1").ref.number;
    GPDF_AnnotationImport did = imported(from, data);
    EXPECT_EQ(did.replaced, 7u + 1u) << format;
    EXPECT_EQ(did.added, 1u) << "only the popup, which has no name";
    EXPECT_EQ(count(from), before + 1);
    EXPECT_EQ(named(from, "n1").ref.number, ref);
  }
}

string xfdf(const string & annots) {
  return "<?xml version=\"1.0\"?><xfdf xmlns=\"http://ns.adobe.com/xfdf/\">"
         "<annots>" + annots + "</annots></xfdf>";
}

TEST(AnnotData, WhatIsNotOfItsFormIsRefused) {
  Loaded l(blank());
  const string rect = " page=\"0\" rect=\"0,0,1,1\"";
  GPDF_AnnotationImport did = imported(l,
      xfdf("<text page=\"0\"/>"
           "<text page=\"0\" rect=\"0,0,1\"/>"
           "<text page=\"0\" rect=\"0,0,1,(x)\"/>"
           "<text page=\"x\" rect=\"0,0,1,1\"/>"
           "<highlight" + rect + "/>"
           "<highlight" + rect + " coords=\"1,2,3\"/>"
           "<text" + rect + " color=\"#12345\"/>"
           "<text" + rect + " color=\"#12345g\"/>"
           "<line" + rect + " start=\"1,2\"/>"
           "<polygon" + rect + "><vertices>1,2;3</vertices></polygon>"
           "<sound" + rect + "/>"
           "<link" + rect + "/>"
           "<text page=\"2\" rect=\"0,0,1,1\"/>"));
  EXPECT_EQ(did.refused, 12u);
  EXPECT_EQ(did.no_page, 1u);
  EXPECT_EQ(did.added, 0u);
  EXPECT_FALSE(gpdf_doc_is_changed(l.doc));
}

TEST(AnnotData, SoundAndAFilteredStream) {
  Loaded l(blank());
  GPDF_AnnotationImport did = imported(l,
      xfdf("<sound page=\"0\" rect=\"0,0,1,1\" name=\"s\" rate=\"8000\" "
           "bits=\"16\" channels=\"2\" encoding=\"signed\">"
           "<data mode=\"filtered\" encoding=\"hex\" filter=\"ASCIIHexDecode\" "
           "length=\"5\">34 31 34 32 3e</data></sound>"));
  EXPECT_EQ(did.added, 1u);
  const string out = exported(l, GPDF_FORM_XFDF);
  EXPECT_NE(out.find("rate=\"8000\" bits=\"16\" channels=\"2\" "
                     "encoding=\"signed\""),
      string::npos)
      << out;
  EXPECT_NE(out.find(">4142</data>"), string::npos) << out;
}

TEST(AnnotData, OtherData) {
  Loaded l(blank());
  imported(l, "hello", GPDF_ERR_FORMAT);
  imported(l, "<a/>", GPDF_ERR_FORMAT);
  imported(l, "<xfdf>", GPDF_ERR_CORRUPT);
  imported(l, "%FDF-1.2\nnothing", GPDF_ERR_CORRUPT);
  GPDF_AnnotationImport did = imported(l,
      "%FDF-1.2\n1 0 obj\n<</FDF<</Annots[<</Subtype/Text/Rect[0 0 1 1]>>"
      "<</Subtype/Link/Page 0/Rect[0 0 1 1]>>"
      "<</Subtype/Text/Page 7/Rect[0 0 1 1]>>]>>>>\nendobj\n");
  EXPECT_EQ(did.refused, 2u);
  EXPECT_EQ(did.no_page, 1u);
  GPDF_Decoded out = {};
  EXPECT_EQ(gpdf_doc_annotation_export(
                l.doc, (GPDF_FormFormat)9, nullptr, &out),
      GPDF_ERR_INVALID);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
