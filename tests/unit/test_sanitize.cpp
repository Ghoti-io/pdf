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
 * Listing what a document asks a viewer to do, and taking it out.
 */

#include "../files.hpp"

#include <map>

using namespace files;

namespace {

/*
 * One of everything.  Each thing that can go has a word no other has, so the
 * saved bytes say whether it went.
 */
string document() {
  return file({
      /* 1 */ "<</Type /Catalog /Pages 2 0 R /OpenAction 4 0 R"
              " /AA <</WC <</S /JavaScript /JS (s-close)>>>>"
              " /Names <</JavaScript <</Names [(init) 5 0 R]>>"
              " /EmbeddedFiles <</Names [(f) 9 0 R]>> /Dests <<>>>>"
              " /Outlines 11 0 R /AcroForm <</Fields [] /XFA (x-form)>>"
              " /NeedsRendering true /Metadata 14 0 R /URI <</Base (u-base)>>"
              " /Collection <</View /D>> /PieceInfo <</App (p-data)>>>>",
      /* 2 */ PAGES,
      /* 3 */ "<</Type /Page /Parent 2 0 R /MediaBox [0 0 10 10]"
              " /AA <</O <</S /Launch /F (l-program)>> /C 6 0 R>>"
              " /Annots [7 0 R 8 0 R 10 0 R 15 0 R] /LastModified (D:2001)"
              " /Resources <</XObject <</X 16 0 R>>>>>>",
      /* 4 */ "<</S /URI /URI (u-open) /Next [<</S /JavaScript /JS (s-next)>>"
              " <</S /GoTo /D [3 0 R /Fit]>>]>>",
      /* 5 */ "<</S /JavaScript /JS 17 0 R>>",
      /* 6 */ "<</S /Named /N /NextPage /Next 4 0 R>>",
      /* 7 */ "<</Type /Annot /Subtype /Link /Rect [0 0 1 1]"
              " /A <</S /GoToR /F (r-other.pdf) /D [0 /Fit]>>"
              " /PA <</S /URI /URI (u-previous)>>>>",
      /* 8 */ "<</Type /Annot /Subtype /FileAttachment /Rect [0 0 1 1]"
              " /FS 9 0 R>>",
      /* 9 */ "<</Type /Filespec /F (f-name) /EF <</F 18 0 R>>>>",
      /* 10 */ "<</Type /Annot /Subtype /Screen /Rect [0 0 1 1]"
               " /A <</S /Rendition /OP 0 /JS (s-media)>>>>",
      /* 11 */ "<</Type /Outlines /First 12 0 R /Last 13 0 R /Count 2>>",
      /* 12 */ "<</Title (one) /Parent 11 0 R /Next 13 0 R"
               " /A <</S /SubmitForm /F (m-submit)>>>>",
      /* 13 */ "<</Title (two) /Parent 11 0 R /Prev 12 0 R"
               " /A <</S /ImportData /F <</Type /Filespec /UF (i-import)>>>>>>",
      /* 14 */ stream("/Type /Metadata /Subtype /XML", "<a>m-xmp</a>"),
      /* 15 */ "<</Type /Annot /Subtype /Widget /Rect [0 0 1 1]"
               " /A <</S /GoToE /F (e-embedded) /T <<>>>>"
               " /AA <</E <</S /Invented /F (n-unknown)>>>>>>",
      /* 16 */ "<</Type /XObject /Subtype /Form /BBox [0 0 1 1] /Length 0"
               " /F (x-outside) /FFilter /FlateDecode /Ref <</F (x-ref)"
               " /Page 0>> /OPI <<>> /Metadata 14 0 R>>\nstream\n\nendstream",
      /* 17 */ stream("", "s-stream"),
      /* 18 */ stream("/Type /EmbeddedFile", "f-bytes"),
      /* 19 */ "<</Title (w-info)>>",
      },
      " /Info 19 0 R");
}

struct Seen {
  GPDF_ActionKind kind;
  GPDF_Trigger trigger;
  string event;
  uint32_t owner;
};

std::map<string, Seen> actions(Loaded & l) {
  std::map<string, Seen> out;
  size_t n = 0;
  EXPECT_EQ(gpdf_doc_action_count(l.doc, &n), GPDF_OK);
  for (size_t i = 0; i < n; i++) {
    GPDF_Action a = {};
    EXPECT_EQ(gpdf_doc_action(l.doc, i, &a), GPDF_OK);
    /* The first of those with one target. */
    out.emplace(a.target ? a.target : a.type,
        Seen{a.kind, a.trigger, a.event ? a.event : "", a.owner.number});
  }
  return out;
}

#define EXPECT_ACTION(map, target, k, t, e, o)                                 \
  do {                                                                         \
    ASSERT_TRUE((map).count(target)) << (target);                              \
    EXPECT_EQ((map).at(target).kind, k) << (target);                           \
    EXPECT_EQ((map).at(target).trigger, t) << (target);                        \
    EXPECT_EQ((map).at(target).event, e) << (target);                          \
    EXPECT_EQ((map).at(target).owner, o) << (target);                          \
  } while (0)

TEST(Action, ListsEveryOne) {
  Loaded l(document());
  const auto a = actions(l);
  EXPECT_ACTION(a, "u-open", GPDF_ACTION_URI, GPDF_TRIGGER_OPEN, "", 1u);
  EXPECT_ACTION(
      a, "s-close", GPDF_ACTION_JAVASCRIPT, GPDF_TRIGGER_EVENT, "WC", 1u);
  EXPECT_ACTION(
      a, "s-stream", GPDF_ACTION_JAVASCRIPT, GPDF_TRIGGER_SCRIPT, "init", 1u);
  EXPECT_ACTION(a, "s-next", GPDF_ACTION_JAVASCRIPT, GPDF_TRIGGER_NEXT, "", 4u);
  EXPECT_ACTION(
      a, "l-program", GPDF_ACTION_LAUNCH, GPDF_TRIGGER_EVENT, "O", 3u);
  EXPECT_ACTION(a, "Named", GPDF_ACTION_INTERNAL, GPDF_TRIGGER_EVENT, "C", 3u);
  EXPECT_ACTION(a, "r-other.pdf", GPDF_ACTION_REMOTE_GOTO,
      GPDF_TRIGGER_ACTIVATE, "", 7u);
  EXPECT_ACTION(
      a, "u-previous", GPDF_ACTION_URI, GPDF_TRIGGER_ACTIVATE, "", 7u);
  EXPECT_ACTION(
      a, "s-media", GPDF_ACTION_MEDIA, GPDF_TRIGGER_ACTIVATE, "", 10u);
  EXPECT_ACTION(a, "m-submit", GPDF_ACTION_SUBMIT_FORM, GPDF_TRIGGER_ACTIVATE,
      "", 12u);
  EXPECT_ACTION(a, "i-import", GPDF_ACTION_IMPORT_DATA, GPDF_TRIGGER_ACTIVATE,
      "", 13u);
  EXPECT_ACTION(a, "e-embedded", GPDF_ACTION_EMBEDDED_GOTO,
      GPDF_TRIGGER_ACTIVATE, "", 15u);
  EXPECT_ACTION(
      a, "n-unknown", GPDF_ACTION_UNKNOWN, GPDF_TRIGGER_EVENT, "E", 15u);
  /* The `GoTo` after the opening action has no target. */
  EXPECT_ACTION(a, "GoTo", GPDF_ACTION_INTERNAL, GPDF_TRIGGER_NEXT, "", 4u);
  /* One for each place: the URI action is also after the named one. */
  size_t n = 0;
  ASSERT_EQ(gpdf_doc_action_count(l.doc, &n), GPDF_OK);
  EXPECT_EQ(n, a.size() + 1);
}

const char * const WORDS[] = {"s-close", "s-stream", "s-next", "s-media",
    "x-form", "u-open", "u-previous", "u-base", "l-program", "r-other",
    "m-submit", "i-import", "e-embedded", "n-unknown", "f-name", "f-bytes",
    "p-data", "m-xmp", "w-info", "D:2001", "x-outside", "x-ref", "/OPI"};

/** The words of `gone` are not in the file, and every other one is. */
void expect_gone(uint32_t classes, const std::vector<string> & gone) {
  Loaded l(document());
  ASSERT_EQ(gpdf_doc_sanitize(l.doc, classes), GPDF_OK) << classes;
  const string out = saved(l);
  for (const char * word : WORDS) {
    bool meant = false;
    for (const string & g : gone) {
      meant = meant || g == word;
    }
    EXPECT_EQ(holds(out, word), !meant) << classes << " " << word;
  }
  Loaded back(out);
  EXPECT_EQ(back.result, GPDF_OK);
}

TEST(Sanitize, EachClassTakesItsOwn) {
  /* An action takes what follows it along. */
  expect_gone(GPDF_SANITIZE_SCRIPTS,
      {"s-close", "s-stream", "s-next", "s-media", "x-form"});
  /* `u-open` carries `s-next` after it. */
  expect_gone(GPDF_SANITIZE_ACTIONS,
      {"u-open", "s-next", "u-previous", "u-base", "l-program", "r-other",
          "m-submit", "i-import", "e-embedded", "n-unknown"});
  expect_gone(GPDF_SANITIZE_MEDIA, {"s-media"});
  expect_gone(GPDF_SANITIZE_ATTACHMENTS, {"f-name", "f-bytes"});
  expect_gone(GPDF_SANITIZE_METADATA, {"p-data", "m-xmp", "w-info", "D:2001"});
  expect_gone(GPDF_SANITIZE_EXTERNAL, {"x-outside", "x-ref", "/OPI"});
  expect_gone(GPDF_SANITIZE_XFA, {"x-form"});
}

TEST(Sanitize, AllLeavesWhatAsksNothing) {
  Loaded l(document());
  ASSERT_EQ(gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_ALL), GPDF_OK);
  const string out = saved(l);
  for (const char * word : WORDS) {
    EXPECT_FALSE(holds(out, word)) << word;
  }
  for (const char * word : {"/Link", "/Widget", "/Outlines", "(one)", "(two)",
           "/Next", "/Named", "/Dests", "/Fields"}) {
    EXPECT_TRUE(holds(out, word)) << word;
  }
  for (const char * word : {"/Screen", "/FileAttachment", "/Collection",
           "/EmbeddedFiles", "/JavaScript", "/NeedsRendering", "/AF"}) {
    EXPECT_FALSE(holds(out, word)) << word;
  }
  Loaded back(out);
  ASSERT_EQ(back.result, GPDF_OK);
  const auto left = actions(back);
  EXPECT_EQ(left.size(), 1u);
  EXPECT_TRUE(left.count("Named"));
  size_t n = 9;
  EXPECT_EQ(gpdf_doc_attachment_count(back.doc, &n), GPDF_OK);
  EXPECT_EQ(n, 0u);
  size_t pages = 0;
  EXPECT_EQ(gpdf_doc_page_count(back.doc, &pages), GPDF_OK);
  EXPECT_EQ(pages, 1u);
}

TEST(Sanitize, AnOpeningDestinationStays) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /OpenAction [3 0 R /Fit]>>",
      PAGES, PAGE}));
  EXPECT_TRUE(actions(l).empty());
  ASSERT_EQ(gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_ALL), GPDF_OK);
  EXPECT_TRUE(holds(saved(l), "/OpenAction"));
}

/* A catalog written in the trailer, which makes it no object. */
/* A reference of a generation that is not there names nothing, and must not
 * pass for having looked at the object that is. */
TEST(Sanitize, AReferenceOfAnotherGenerationHidesNothing) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /Dests <</a [4 2 R /Fit]"
                 " /b [3 0 R /Fit]>>>>",
      "<</Type /Pages /Count 1 /Kids [3 0 R]>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 1 1] /Next 4 0 R>>",
      "<</AA <</O <</S /URI /URI (gone)>>>>>>"}));
  ASSERT_EQ(gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_ALL), GPDF_OK);
  EXPECT_FALSE(holds(saved(l), "gone"));
}

TEST(Action, ListingChangesNothing) {
  const string catalog = "<</Type /Catalog /Pages 1 0 R"
                         " /OpenAction <</S /JavaScript /JS (s-direct)>>>>";
  string bytes = "%PDF-1.7\n";
  const size_t pages = bytes.size();
  bytes += "1 0 obj\n<</Type /Pages /Kids [] /Count 0>>\nendobj\n";
  const size_t at = bytes.size();
  char line[32];
  snprintf(line, sizeof line, "%010zu 00000 n \n", pages);
  bytes += "xref\n0 2\n0000000000 65535 f \n" + string(line) +
      "trailer\n<</Size 2 /Root " + catalog + ">>\nstartxref\n" +
      std::to_string(at) + "\n%%EOF\n";
  Loaded l(bytes);
  ASSERT_EQ(l.result, GPDF_OK);
  const auto a = actions(l);
  EXPECT_ACTION(
      a, "s-direct", GPDF_ACTION_JAVASCRIPT, GPDF_TRIGGER_OPEN, "", 0u);
  EXPECT_FALSE(gpdf_doc_is_changed(l.doc));
  ASSERT_EQ(gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_SCRIPTS), GPDF_OK);
  EXPECT_FALSE(holds(saved(l), "s-direct"));
}

TEST(Sanitize, NothingToTakeChangesNothing) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE}));
  ASSERT_EQ(gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_SCRIPTS), GPDF_OK);
  EXPECT_FALSE(gpdf_doc_is_changed(l.doc));
}

TEST(Sanitize, NothingCanBeAppendedAfter) {
  Loaded l(document());
  ASSERT_EQ(gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_SCRIPTS), GPDF_OK);
  EXPECT_EQ(saved(l, GPDF_SAVE_APPEND),
      "<" + string(gpdf_result_string(GPDF_ERR_UNSUPPORTED)) + ">");
  EXPECT_TRUE(l.reported(GPDF_DIAG_SAVE_SANITIZED));
  const string out = saved(l, GPDF_SAVE_AUTO);
  EXPECT_FALSE(holds(out, "s-close"));
}

TEST(Sanitize, ArgumentsAreChecked) {
  Loaded l(document());
  size_t n = 0;
  GPDF_Action a = {};
  EXPECT_EQ(gpdf_doc_sanitize(l.doc, 0), GPDF_ERR_INVALID);
  EXPECT_EQ(
      gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_ALL + 1), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_sanitize(nullptr, 1), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_action_count(l.doc, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_action_count(nullptr, &n), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_action(l.doc, 1000, &a), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_action(l.doc, 0, nullptr), GPDF_ERR_INVALID);
  EXPECT_FALSE(gpdf_doc_is_changed(l.doc));
}

TEST(Sanitize, EncryptedIsUnsupported) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE,
                    "<</Filter /Standard>>"},
      " /Encrypt 4 0 R"));
  size_t n = 0;
  bool is = false;
  EXPECT_EQ(gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_ALL), GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(gpdf_doc_action_count(l.doc, &n), GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(gpdf_doc_attachment_count(l.doc, &n), GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(gpdf_doc_is_portfolio(l.doc, &is), GPDF_ERR_UNSUPPORTED);
  GPDF_AttachmentFile f = {};
  f.name = "n";
  EXPECT_EQ(gpdf_doc_attach(l.doc, &f), GPDF_ERR_UNSUPPORTED);
}

/* Nested deep and pointing back at itself: each is gone through once. */
TEST(Sanitize, CyclesEnd) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /OpenAction 4 0 R /Self 1 0 R>>",
      PAGES, PAGE, "<</S /GoTo /Next 5 0 R>>",
      "<</S /JavaScript /JS (a) /Next [4 0 R 5 0 R]>>"}));
  size_t n = 0;
  ASSERT_EQ(gpdf_doc_action_count(l.doc, &n), GPDF_OK);
  EXPECT_GE(n, 3u);
  ASSERT_EQ(gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_ALL), GPDF_OK);
  EXPECT_FALSE(holds(saved(l), "(a)"));
}

TEST(Sanitize, ALimitOnNesting) {
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  limits.max_nesting = 8;
  string deep = "0";
  for (int i = 0; i < 12; i++) {
    deep = "[" + deep + "]";
  }
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /Deep " + deep + ">>", PAGES,
                    PAGE}),
      nullptr, &limits);
  /* The object itself may be past the limit on loading it. */
  EXPECT_NE(gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_ALL), GPDF_OK);
}

TEST(Action, TargetsThatAreFilesOrCannotBeRead) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /OpenAction <</S /Launch"
                 " /F <</F (plain.exe)>>>> /AA <</WC <</S /JavaScript"
                 " /JS 4 0 R>>>>>>",
      PAGES, PAGE, stream("/Filter /Invented", "??")}));
  const auto a = actions(l);
  EXPECT_TRUE(a.count("plain.exe"));
  /* Listed, with no target. */
  EXPECT_TRUE(a.count("JavaScript"));
}

/* An object that is only a reference, and one that cannot be read. */
TEST(Sanitize, FollowsAndPassesOver) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /X 4 0 R /Y 6 0 R>>", PAGES,
      PAGE, "5 0 R", "<</AA <</O <</S /JavaScript /JS (s-far)>>>>>>",
      "<</Broken"}));
  ASSERT_EQ(gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_SCRIPTS), GPDF_OK);
  EXPECT_FALSE(holds(saved(l), "s-far"));
}

/* The cache is emptied between objects, not only filled. */
TEST(Sanitize, WithAlmostNoCache) {
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  limits.max_cache_bytes = 8192;
  std::vector<string> objects = {"", PAGES, PAGE};
  string kids;
  for (int i = 4; i < 60; i++) {
    kids += std::to_string(i) + " 0 R ";
    objects.push_back("<</A <</S /URI /URI (u-" + std::to_string(i) + ")>>"
        " /Pad (" + string(400, 'p') + ")>>");
  }
  objects[0] = "<</Type /Catalog /Pages 2 0 R /Items [" + kids + "]>>";
  Loaded l(file(objects), nullptr, &limits);
  ASSERT_EQ(gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_ACTIONS), GPDF_OK);
  EXPECT_FALSE(holds(saved(l), "(u-"));
}

TEST(Action, XfaAndPostScriptAreReported) {
  const struct {
    const char * catalog;
    const char * object;
    bool xfa;
    bool postscript;
  } cases[] = {
      {"/AcroForm <</XFA 4 0 R>>", "<<>>", true, false},
      {"/X 4 0 R", "<</Subtype /PS /Length 0>>\nstream\n\nendstream", false,
          true},
      {"/X 4 0 R",
          "<</Subtype /Form /Subtype2 /PS /Length 0>>\nstream\n\nendstream",
          false, true},
      /* Only a stream is an XObject. */
      {"/X 4 0 R", "<</Subtype /PS>>", false, false}};
  for (const auto & c : cases) {
    Loaded l(file({"<</Type /Catalog /Pages 2 0 R " + string(c.catalog) + ">>",
        PAGES, PAGE, c.object}));
    size_t n = 9;
    ASSERT_EQ(gpdf_doc_action_count(l.doc, &n), GPDF_OK);
    EXPECT_EQ(n, 0u);
    EXPECT_EQ(l.reported(GPDF_DIAG_XFA), c.xfa) << c.object;
    EXPECT_EQ(l.reported(GPDF_DIAG_POSTSCRIPT), c.postscript) << c.object;
  }
}

TEST(AllocationFailure, ListingAndSanitizing) {
  const string source = document();
  for (size_t at = 0;; at++) {
    Failing failing;
    GPDF_Result r;
    {
      Loaded l(source, &failing.allocator);
      ASSERT_EQ(l.result, GPDF_OK);
      failing.left = at;
      size_t n = 0;
      r = gpdf_doc_action_count(l.doc, &n);
      if (r == GPDF_OK) {
        r = gpdf_doc_sanitize(l.doc, GPDF_SANITIZE_ALL);
      }
      failing.left = SIZE_MAX;
    }
    EXPECT_EQ(failing.live, 0u) << at;
    if (!failing.failed) {
      EXPECT_EQ(r, GPDF_OK);
      break;
    }
    ASSERT_EQ(r, GPDF_ERR_OOM) << at;
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
