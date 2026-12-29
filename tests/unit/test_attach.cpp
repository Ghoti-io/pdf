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
 * Attached files.
 */

#include "../files.hpp"

#include <cstring>
#include <map>

using namespace files;

namespace {

/* 1 catalog, 2 pages, 3 page, then: 4 a file named in the tree, 5 its stream,
 * 6 one associated with the catalog, 7 its stream, 8 an annotation, 9 its
 * specification, 10 its stream, 11 one associated with the page. */
string document(const string & extra = "") {
  return file({"<</Type /Catalog /Pages 2 0 R /Names <</EmbeddedFiles"
               " <</Kids [12 0 R]>> /Dests <<>>>> /AF [6 0 R 4 0 R] " +
          extra + ">>",
      PAGES,
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 10 10] /Annots [8 0 R"
      " <</Type /Annot /Subtype /Link /Rect [0 0 1 1]>>] /AF [11 0 R]>>",
      "<</Type /Filespec /F (a.txt) /UF <FEFF00E9002E007400780074>"
      " /Desc (first) /AFRelationship /Data /EF <</F 5 0 R>>>>",
      stream("/Type /EmbeddedFile /Subtype /text#2Fplain /Params <</Size 5"
             " /CreationDate (D:20260102) /ModDate (D:20260103040506Z)"
             " /CheckSum <000102030405060708090A0B0C0D0E0F>>>",
          "hello"),
      "<</Type /Filespec /F (b.bin) /EF <</UF 7 0 R>>>>",
      stream("", "bee"),
      "<</Type /Annot /Subtype /FileAttachment /Rect [0 0 1 1] /FS 9 0 R>>",
      "<</Type /Filespec /F (c) /EF <</F 10 0 R>>>>", stream("", "sea"),
      "<</Type /Filespec /F (http://elsewhere.invalid/d) /FS /URL>>",
      "<</Limits [(key) (key)] /Names [(key) 4 0 R]>>"});
}

size_t count(Loaded & l) {
  size_t n = 99;
  EXPECT_EQ(gpdf_doc_attachment_count(l.doc, &n), GPDF_OK);
  return n;
}

GPDF_Attachment at(Loaded & l, size_t i) {
  GPDF_Attachment a = {};
  EXPECT_EQ(gpdf_doc_attachment(l.doc, i, &a), GPDF_OK) << i;
  return a;
}

string data(Loaded & l, size_t i) {
  GPDF_Decoded d = {};
  GPDF_Result r = gpdf_doc_attachment_data(l.doc, i, &d);
  if (r != GPDF_OK) {
    return "<" + string(gpdf_result_string(r)) + ">";
  }
  string out(reinterpret_cast<const char *>(d.data), d.length);
  gpdf_decoded_clear(&d, nullptr);
  return out;
}

/** The names, in order, joined by spaces. */
string names(Loaded & l) {
  string out;
  for (size_t i = 0; i < count(l); i++) {
    out += (i ? " " : "") + text(at(l, i).name);
  }
  return out;
}

TEST(Attachment, ListsEveryPlaceOneIsKept) {
  Loaded l(document());
  ASSERT_EQ(count(l), 4u);
  EXPECT_EQ(names(l), "\xC3\xA9.txt b.bin http://elsewhere.invalid/d c");

  const GPDF_Attachment first = at(l, 0);
  EXPECT_EQ(first.source, GPDF_ATTACHMENT_NAMED);
  EXPECT_EQ(text(first.key), "key");
  EXPECT_EQ(text(first.description), "first");
  EXPECT_EQ(text(first.type), "text/plain");
  EXPECT_EQ(text(first.relationship), "Data");
  EXPECT_EQ(text(first.created), "2026-01-02");
  EXPECT_EQ(text(first.modified), "2026-01-03T04:05:06Z");
  EXPECT_TRUE(first.has_size);
  EXPECT_EQ(first.size, 5u);
  ASSERT_TRUE(first.has_checksum);
  EXPECT_EQ(first.checksum[15], 15);
  EXPECT_EQ(first.page, SIZE_MAX);
  EXPECT_EQ(first.stream.number, 5u);
  EXPECT_EQ(data(l, 0), "hello");

  EXPECT_EQ(at(l, 1).source, GPDF_ATTACHMENT_ASSOCIATED);
  EXPECT_EQ(at(l, 1).page, SIZE_MAX);
  EXPECT_EQ(at(l, 1).key, nullptr);
  EXPECT_FALSE(at(l, 1).has_size);
  EXPECT_EQ(data(l, 1), "bee");

  /* A file kept elsewhere has no bytes here, and is not fetched. */
  EXPECT_EQ(at(l, 2).source, GPDF_ATTACHMENT_ASSOCIATED);
  EXPECT_EQ(at(l, 2).page, 0u);
  EXPECT_EQ(at(l, 2).stream.number, 0u);
  EXPECT_EQ(data(l, 2), "<" + string(gpdf_result_string(GPDF_ERR_INVALID)) + ">");

  EXPECT_EQ(at(l, 3).source, GPDF_ATTACHMENT_ANNOTATION);
  EXPECT_EQ(at(l, 3).page, 0u);
  EXPECT_EQ(data(l, 3), "sea");
}

TEST(Attachment, ArgumentsAreChecked) {
  Loaded l(document());
  GPDF_Attachment a = {};
  GPDF_Decoded d = {};
  size_t n = 0;
  bool is = false;
  EXPECT_EQ(gpdf_doc_attachment(l.doc, 4, &a), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_attachment(l.doc, 0, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_attachment(nullptr, 0, &a), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_attachment_count(l.doc, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_attachment_count(nullptr, &n), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_attachment_data(l.doc, 4, &d), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_attachment_data(l.doc, 0, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_detach(l.doc, 4), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_detach(nullptr, 0), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_is_portfolio(l.doc, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_is_portfolio(nullptr, &is), GPDF_ERR_INVALID);
  GPDF_AttachmentFile f = {};
  EXPECT_EQ(gpdf_doc_attach(l.doc, &f), GPDF_ERR_INVALID);
  f.name = "";
  EXPECT_EQ(gpdf_doc_attach(l.doc, &f), GPDF_ERR_INVALID);
  f.name = "n";
  f.length = 1;
  EXPECT_EQ(gpdf_doc_attach(l.doc, &f), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_attach(l.doc, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_attach(nullptr, &f), GPDF_ERR_INVALID);
  EXPECT_FALSE(gpdf_doc_is_changed(l.doc));
}

TEST(Attachment, APortfolioSaysSo) {
  Loaded plain(document());
  Loaded portfolio(document("/Collection <</View /D>>"));
  bool is = true;
  ASSERT_EQ(gpdf_doc_is_portfolio(plain.doc, &is), GPDF_OK);
  EXPECT_FALSE(is);
  ASSERT_EQ(gpdf_doc_is_portfolio(portfolio.doc, &is), GPDF_OK);
  EXPECT_TRUE(is);
}

GPDF_AttachmentFile whole() {
  GPDF_AttachmentFile f = {};
  f.name = "new \xC3\xBC.csv";
  f.data = "a,b\n";
  f.length = 4;
  f.description = "added";
  f.type = "text/csv";
  f.relationship = "Source";
  f.created = "2026-03-04T05:06:07+01:00";
  f.modified = "2026-03-05";
  return f;
}

/** The attached file is in a saved copy as it was given. */
void expect_whole(const string & out, size_t before) {
  Loaded back(out);
  ASSERT_EQ(back.result, GPDF_OK);
  ASSERT_EQ(count(back), before + 1);
  size_t i = 0;
  while (i < before && text(at(back, i).name) != "new \xC3\xBC.csv") {
    i++;
  }
  const GPDF_Attachment a = at(back, i);
  EXPECT_EQ(a.source, GPDF_ATTACHMENT_NAMED);
  EXPECT_EQ(text(a.key), "new \xC3\xBC.csv");
  EXPECT_EQ(text(a.name), "new \xC3\xBC.csv");
  EXPECT_EQ(text(a.description), "added");
  EXPECT_EQ(text(a.type), "text/csv");
  EXPECT_EQ(text(a.relationship), "Source");
  EXPECT_EQ(text(a.created), "2026-03-04T05:06:07+01:00");
  EXPECT_EQ(text(a.modified), "2026-03-05");
  EXPECT_EQ(a.size, 4u);
  /* MD5 of "a,b\n". */
  const uint8_t md5[16] = {0xf6, 0x9f, 0x5b, 0x72, 0xbc, 0x79, 0xa9, 0x2d, 0xc7, 0x0c, 0x63, 0xc9, 0xaa, 0x14, 0x2e, 0x36};
  ASSERT_TRUE(a.has_checksum);
  EXPECT_EQ(memcmp(a.checksum, md5, sizeof md5), 0);
  EXPECT_EQ(data(back, i), "a,b\n");
}

TEST(Attachment, AttachesAFile) {
  for (const string & source :
      {document(), file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE})}) {
    Loaded l(source);
    const size_t before = count(l);
    const GPDF_AttachmentFile f = whole();
    ASSERT_EQ(gpdf_doc_attach(l.doc, &f), GPDF_OK);
    expect_whole(saved(l), before);
    expect_whole(saved(l, GPDF_SAVE_APPEND), before);
  }
}

TEST(Attachment, NamesAreSortedAndOnlyOnce) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE}));
  for (const char * name : {"m", "b", "z", "a", "\xC3\xA9"}) {
    GPDF_AttachmentFile f = {};
    f.name = name;
    ASSERT_EQ(gpdf_doc_attach(l.doc, &f), GPDF_OK) << name;
  }
  /* In the order of their bytes: the one outside ASCII is UTF-16. */
  EXPECT_EQ(names(l), "a b m z \xC3\xA9");
  GPDF_AttachmentFile again = {};
  again.name = "\xC3\xA9";
  EXPECT_EQ(gpdf_doc_attach(l.doc, &again), GPDF_ERR_INVALID);
  EXPECT_TRUE(l.reported(GPDF_DIAG_COLLISION));
  EXPECT_EQ(count(l), 5u);
  /* Without a relationship, nothing is associated. */
  EXPECT_FALSE(holds(saved(l), "/AF"));
}

TEST(Attachment, ALimitOnTheBytes) {
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  limits.max_stream_bytes = 4;
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE}), nullptr,
      &limits);
  GPDF_AttachmentFile f = whole();
  f.length = 5;
  EXPECT_EQ(gpdf_doc_attach(l.doc, &f), GPDF_ERR_LIMIT);
  EXPECT_FALSE(gpdf_doc_is_changed(l.doc));
}

TEST(Attachment, ADateNotInTheFormChangesNothing) {
  Loaded l(document());
  GPDF_AttachmentFile f = whole();
  f.modified = "D:2026";
  EXPECT_EQ(gpdf_doc_attach(l.doc, &f), GPDF_ERR_INVALID);
  EXPECT_FALSE(gpdf_doc_is_changed(l.doc));
}

TEST(Attachment, DetachesEachKind) {
  const struct {
    size_t index;
    const char * left;
    const char * gone;
  } cases[] = {
      {0, "b.bin http://elsewhere.invalid/d c", "hello"},
      {1, "\xC3\xA9.txt http://elsewhere.invalid/d c", "bee"},
      {2, "\xC3\xA9.txt b.bin c", "elsewhere.invalid"},
      {3, "\xC3\xA9.txt b.bin http://elsewhere.invalid/d", "sea"},
  };
  for (const auto & c : cases) {
    Loaded l(document());
    const GPDF_Ref bytes = at(l, c.index).stream;
    ASSERT_EQ(gpdf_doc_detach(l.doc, c.index), GPDF_OK) << c.index;
    /* Gone from the document, and not only from what a rewrite reaches. */
    if (bytes.number) {
      const GPDF_Object * object = nullptr;
      ASSERT_EQ(gpdf_doc_resolve(l.doc, bytes, &object), GPDF_OK);
      EXPECT_EQ(gpdf_object_type(object), GPDF_OBJECT_NULL) << c.index;
    }
    EXPECT_EQ(names(l), c.left) << c.index;
    const string out = saved(l);
    EXPECT_FALSE(holds(out, c.gone)) << c.index;
    EXPECT_TRUE(holds(out, "/Subtype /Link")) << c.index;
    EXPECT_TRUE(holds(out, "/Dests")) << c.index;
    Loaded back(out);
    EXPECT_EQ(names(back), c.left) << c.index;
  }
}

TEST(Attachment, DetachingTheLastTakesTheTreeAway) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE}));
  const GPDF_AttachmentFile f = whole();
  ASSERT_EQ(gpdf_doc_attach(l.doc, &f), GPDF_OK);
  ASSERT_EQ(gpdf_doc_detach(l.doc, 0), GPDF_OK);
  EXPECT_EQ(count(l), 0u);
  const string out = saved(l);
  EXPECT_FALSE(holds(out, "/EmbeddedFiles"));
  EXPECT_FALSE(holds(out, "/AF"));
  EXPECT_FALSE(holds(out, "a,b"));
}

TEST(Attachment, BytesAnotherNameHoldsStay) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /Names <</EmbeddedFiles"
                 " <</Names [(one) 4 0 R (two) 5 0 R]>>>>>>",
      PAGES, PAGE, "<</F (one) /EF <</F 6 0 R>>>>",
      "<</F (two) /EF <</F 6 0 R>>>>", stream("", "shared")}));
  ASSERT_EQ(gpdf_doc_detach(l.doc, 0), GPDF_OK);
  EXPECT_EQ(names(l), "two");
  EXPECT_EQ(data(l, 0), "shared");
}

/* A page that is no object of its own is made one, so that its annotations can
 * be changed.  An association there needs none: the object that holds it is
 * changed. */
TEST(Attachment, OneHeldByAnInlinePageGoes) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>",
      "<</Type /Pages /Count 1 /Kids [<</Type /Page /Parent 2 0 R"
      " /MediaBox [0 0 10 10] /Annots [<</Type /Annot /Subtype /FileAttachment"
      " /Rect [0 0 1 1] /FS 3 0 R>>]>>]>>",
      "<</F (n) /EF <</F 4 0 R>>>>", stream("", "stays")}));
  ASSERT_EQ(count(l), 1u);
  ASSERT_EQ(gpdf_doc_detach(l.doc, 0), GPDF_OK);
  EXPECT_EQ(count(l), 0u);
  const string bytes = saved(l);
  EXPECT_FALSE(holds(bytes, "stays"));
  EXPECT_FALSE(holds(bytes, "/FileAttachment"));

  Loaded associated(file({"<</Type /Catalog /Pages 2 0 R>>",
      "<</Type /Pages /Count 1 /Kids [<</Type /Page /Parent 2 0 R"
      " /MediaBox [0 0 10 10] /AF [3 0 R]>>]>>",
      "<</F (n) /EF <</F 4 0 R>>>>", stream("", "goes")}));
  ASSERT_EQ(gpdf_doc_detach(associated.doc, 0), GPDF_OK);
  EXPECT_EQ(count(associated), 0u);
  EXPECT_FALSE(holds(saved(associated), "goes"));
}

/* 3 a page with an XObject, 4 the XObject, 5 an annotation, 6 to 11 three
 * files, 12 a structure tree root, 13 an element with one of them. */
string everywhere() {
  return file({"<</Type /Catalog /Pages 2 0 R /StructTreeRoot 12 0 R>>", PAGES,
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 10 10] /Annots [5 0 R]"
      " /Resources <</XObject <</X 4 0 R>>>>>>",
      stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1] /AF [6 0 R]", "q Q"),
      "<</Type /Annot /Subtype /Link /Rect [0 0 1 1] /AF [8 0 R]>>",
      "<</F (form) /EF <</F 7 0 R>>>>", stream("", "of the form"),
      "<</F (link) /EF <</F 9 0 R>>>>", stream("", "of the link"),
      "<</F (element) /EF <</F 11 0 R>>>>", stream("", "of the element"),
      "<</Type /StructTreeRoot /K [13 0 R]>>",
      "<</S /P /P 12 0 R /AF [10 0 R]>>"});
}

TEST(Attachment, AssociationsAreFoundAndTakenOutWhereverTheyAre) {
  Loaded l(everywhere());
  ASSERT_EQ(count(l), 3u);
  std::map<string, uint32_t> owners;
  for (size_t i = 0; i < 3; i++) {
    EXPECT_EQ(at(l, i).source, GPDF_ATTACHMENT_ASSOCIATED);
    EXPECT_EQ(at(l, i).page, SIZE_MAX);
    owners[text(at(l, i).name)] = at(l, i).owner.number;
  }
  EXPECT_EQ(owners["link"], 5u);
  EXPECT_EQ(owners["element"], 13u);
  EXPECT_EQ(owners["form"], 4u);
  for (size_t i = 0; i < 3; i++) {
    if (text(at(l, i).name) == "form") {
      ASSERT_EQ(gpdf_doc_detach(l.doc, i), GPDF_OK);
      break;
    }
  }
  const string out = saved(l);
  EXPECT_FALSE(holds(out, "of the form"));
  Loaded back(out);
  EXPECT_EQ(count(back), 2u);
  /* The XObject keeps its content. */
  EXPECT_TRUE(holds(out, "q Q"));
}

/* A name in the tree may be a bare string, and a specification may state no
 * name. */
TEST(Attachment, NamesLeftOut) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /Names <</EmbeddedFiles"
                 " <</Names [(a) (elsewhere.txt) (b) 4 0 R]>>>>>>",
      PAGES, PAGE, "<</Type /Filespec>>"}));
  EXPECT_EQ(names(l), "elsewhere.txt ");
}

TEST(Attachment, WhatIsNoFileIsReported) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /AF [42]>>", PAGES, PAGE}));
  EXPECT_EQ(count(l), 0u);
  EXPECT_TRUE(l.reported(GPDF_DIAG_TREE_BROKEN));
}

TEST(AllocationFailure, ListingAttachingAndDetaching) {
  for (const string & source : {document(), everywhere()})
    for (size_t at_ = 0;; at_++) {
    Failing failing;
    GPDF_Result r;
    {
      Loaded l(source, &failing.allocator);
      ASSERT_EQ(l.result, GPDF_OK);
      failing.left = at_;
      size_t n = 0;
      r = gpdf_doc_attachment_count(l.doc, &n);
      if (r == GPDF_OK) {
        const GPDF_AttachmentFile f = whole();
        r = gpdf_doc_attach(l.doc, &f);
      }
      if (r == GPDF_OK) {
        r = gpdf_doc_detach(l.doc, 0);
      }
      if (r == GPDF_OK) {
        r = gpdf_doc_detach(l.doc, 2);
      }
      failing.left = SIZE_MAX;
    }
    EXPECT_EQ(failing.live, 0u) << at_;
    if (!failing.failed) {
      EXPECT_EQ(r, GPDF_OK);
      break;
    }
    ASSERT_EQ(r, GPDF_ERR_OOM) << at_;
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
