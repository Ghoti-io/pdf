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
 * What later saves changed after a signature: saves a viewer makes, and saves
 * an attacker makes to look like them.
 */

#include "../files.hpp"

#include <ghoti.io/pdf/changes.h>

#include <gtest/gtest.h>

#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

using namespace files;

namespace {

string stream(const string & content, const string & entries = "") {
  return "<<" + entries + " /Length " + std::to_string(content.size()) +
      ">>\nstream\n" + content + "\nendstream";
}

/* Append a cross-reference table for the objects at `at`, and a trailer. */
string closed(string out, const std::map<int, size_t> & at, size_t prev,
    const string & trailer) {
  const size_t table = out.size();
  out += "xref\n";
  if (!prev) {
    out += "0 1\n0000000000 65535 f \n";
  }
  for (const auto & entry : at) {
    char line[48];
    snprintf(line, sizeof line, "%d 1\n%010zu 00000 n \n", entry.first,
        entry.second);
    out += line;
  }
  out += "trailer\n<</Size 40 /Root 1 0 R " + trailer;
  if (prev) {
    out += " /Prev " + std::to_string(prev);
  }
  return out + ">>\nstartxref\n" + std::to_string(table) + "\n%%EOF\n";
}

/* A form of a text field, "name", and a signature field, "Sig", signed.  The
 * signature is not a real one: only what it covers is looked at.  `more` goes
 * in its dictionary and `lock` in its field. */
string signed_form(const string & more = "", const string & lock = "",
    int other = 0) {
  const string hole(64, '0');
  std::vector<string> objects = {
      "<</Type /Catalog /Pages 2 0 R /AcroForm 5 0 R>>",
      "<</Type /Pages /Kids [3 0 R] /Count 1>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 4 0 R"
      " /Annots [6 0 R 7 0 R]>>",
      stream("0 0 m"),
      "<</Fields [6 0 R 7 0 R] /SigFlags 3>>",
      "<</FT /Tx /T (name) /V (a) /Type /Annot /Subtype /Widget"
      " /Rect [0 0 9 9] /P 3 0 R /AP <</N 9 0 R>>>>",
      "<</FT /Sig /T (Sig) /Type /Annot /Subtype /Widget /Rect [0 0 0 0]"
      " /P 3 0 R /V 8 0 R " + lock + ">>",
      "<</Type /Sig /SubFilter /adbe.pkcs7.detached " + more +
          " /ByteRange [0 AAAAAAAAAA BBBBBBBBBB CCCCCCCCCC] /Contents <" +
          hole + ">>>",
      stream("(a) Tj", "/Type /XObject /Subtype /Form /BBox [0 0 9 9]")};
  if (other) {
    /* A second signature field, object 10: signed before, with object 11, or
     * with `other` 2 left empty. */
    for (string * list : {&objects[2], &objects[4]}) {
      list->insert(list->find("7 0 R") + 5, " 10 0 R");
    }
    objects.push_back("<</FT /Sig /T (Old) /Type /Annot /Subtype /Widget"
                      " /Rect [0 0 0 0] /P 3 0 R" +
        string(other == 1 ? " /V 11 0 R>>" : ">>"));
    objects.push_back("<</Type /Sig /Contents <00>>>");
  }
  string out = "%PDF-1.7\n";
  std::map<int, size_t> at;
  for (size_t i = 0; i < objects.size(); i++) {
    at[(int)i + 1] = out.size();
    out += std::to_string(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
  }
  out = closed(out, at, 0, "");
  const size_t start = out.find("/Contents <") + 10;
  const size_t end = start + hole.size() + 2;
  const struct {
    const char * mark;
    size_t value;
  } marks[] = {{"AAAAAAAAAA", start}, {"BBBBBBBBBB", end},
      {"CCCCCCCCCC", out.size() - end}};
  for (const auto & m : marks) {
    char digits[16];
    snprintf(digits, sizeof digits, "%-10zu", m.value);
    out.replace(out.find(m.mark), 10, digits);
  }
  return out;
}

/* `file` saved again with `objects` written. */
string saved(const string & file, const std::map<int, string> & objects,
    const string & trailer = "") {
  const size_t prev = std::stoul(file.substr(file.rfind("startxref") + 10));
  string out = file;
  std::map<int, size_t> at;
  for (const auto & object : objects) {
    at[object.first] = out.size();
    out += std::to_string(object.first) + " 0 obj\n" + object.second +
        "\nendobj\n";
  }
  return closed(out, at, prev, trailer);
}

struct Judged {
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;
  GPDF_ChangeReport r = {};
  string bytes;

  explicit Judged(const string & file, size_t index = 0) : bytes(file) {
    EXPECT_EQ(gpdf_source_create_memory(
                  nullptr, bytes.data(), bytes.size(), &source),
        GPDF_OK);
    EXPECT_EQ(gpdf_doc_load(nullptr, source, nullptr, &doc), GPDF_OK);
    EXPECT_EQ(
        gpdf_doc_signature_changes(doc, index, nullptr, 0, &r), GPDF_OK);
  }
  ~Judged() {
    gpdf_change_report_clear(doc, &r);
    gpdf_doc_free(doc);
    gpdf_source_destroy(source);
  }
  /* The report as `number:kind:verdict` words. */
  string listed() const {
    string out;
    for (size_t i = 0; i < r.count; i++) {
      out += std::to_string(r.changes[i].object) + ":" +
          std::to_string(r.changes[i].kind) + ":" +
          std::to_string(r.changes[i].verdict) + " ";
    }
    return out;
  }
};

string replaced(string s, const string & what, const string & with) {
  return s.replace(s.find(what), what.size(), with);
}

const char * const CERTIFY_2 =
    "/Reference [<</TransformMethod /DocMDP /TransformParams <</P 2>>>>]";
const char * const CERTIFY_1 =
    "/Reference [<</TransformMethod /DocMDP /TransformParams <</P 1>>>>]";

const std::map<int, string> ANNOTATED = {
    {3, "<</Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 4 0 R"
        " /Annots [6 0 R 7 0 R 20 0 R]>>"},
    {20, "<</Type /Annot /Subtype /Text /Rect [1 1 5 5] /Contents (note)>>"}};
const std::map<int, string> FILLED = {
    {6, "<</FT /Tx /T (name) /V (b) /Type /Annot /Subtype /Widget"
        " /Rect [0 0 9 9] /P 3 0 R /AP <</N 21 0 R>>>>"},
    {21, "<</Type /XObject /Subtype /Form /BBox [0 0 9 9] /Length 6>>\n"
         "stream\n(b) Tj\nendstream"}};
/* A second signature field and its signature. */
std::map<int, string> countersigned(const string & kind = "/Sig") {
  return {{3, "<</Type /Page /Parent 2 0 R /MediaBox [0 0 200 100]"
              " /Contents 4 0 R /Annots [6 0 R 7 0 R 22 0 R]>>"},
      {5, "<</Fields [6 0 R 7 0 R 22 0 R] /SigFlags 3>>"},
      {22, "<</FT /Sig /T (Two) /Type /Annot /Subtype /Widget"
           " /Rect [0 0 0 0] /P 3 0 R /V 23 0 R>>"},
      {23, "<</Type " + kind + " /Contents <00>>>"}};
}

} // namespace

TEST(Changes, NothingAfterTheSignature) {
  Judged j(signed_form());
  EXPECT_EQ(j.r.verdict, GPDF_CHANGES_NONE) << j.listed();
  EXPECT_EQ(j.r.permits, 3);
  EXPECT_EQ(Judged(signed_form(CERTIFY_2)).r.permits, 2);
}

TEST(Changes, ASaveThatOnlyWritesAgainIsPermitted) {
  Judged same(saved(signed_form(CERTIFY_1),
      {{2, "<</Type /Pages /Kids [3 0 R] /Count 1>>"}}));
  EXPECT_EQ(same.r.verdict, GPDF_CHANGES_NONE) << same.listed();
  /* What nothing refers to is nothing of the document. */
  Judged junk(saved(signed_form(), {{30, "(junk)"}}));
  EXPECT_EQ(junk.r.verdict, GPDF_CHANGES_NONE) << junk.listed();
  Judged info(saved(signed_form(CERTIFY_1), {{24, "<</Producer (x)>>"}},
      "/Info 24 0 R"));
  EXPECT_EQ(info.r.verdict, GPDF_CHANGES_PERMITTED) << info.listed();
}

TEST(Changes, AnObjectSpelledAnotherWayIsNotChanged) {
  const string page = "<</Contents 4 0 R /Annots [6 0 R 7 0 R]"
                      " /MediaBox [0.0 0 200.0 100] /Parent 2 0 R"
                      " /Type /Page /Tabs null>>";
  /* Entries in another order, numbers written as reals, and a null. */
  Judged pages(saved(signed_form(CERTIFY_1),
      {{2, "<</Count 1 /Kids [3 0 R] /Type /Pages>>"}, {3, page}}));
  EXPECT_EQ(pages.r.verdict, GPDF_CHANGES_NONE) << pages.listed();
  /* A content stream compressed, or stored another way, with the same bytes.
   * The content is "0 0 m". */
  Judged packed(saved(signed_form(CERTIFY_1),
      {{4, files::stream("/Filter /ASCIIHexDecode", "3020 3020 6d>")}}));
  EXPECT_EQ(packed.r.verdict, GPDF_CHANGES_NONE) << packed.listed();
  /* Other bytes, however they are stored. */
  Judged other(saved(signed_form(),
      {{4, files::stream("/Filter /ASCIIHexDecode", "3120 3120 6d>")}}));
  EXPECT_EQ(other.r.verdict, GPDF_CHANGES_NOT_PERMITTED) << other.listed();
  /* An entry more is a change, whatever the data. */
  Judged marked(saved(signed_form(),
      {{4, files::stream("/Extra 1", "0 0 m")}}));
  EXPECT_EQ(marked.r.verdict, GPDF_CHANGES_NOT_PERMITTED) << marked.listed();
}

TEST(Changes, WhatEachLevelAllows) {
  const struct {
    const char * what;
    std::map<int, string> save;
    /* Uncertified, level 2 and level 1. */
    GPDF_ChangeVerdict at[3];
  } cases[] = {
      {"annotating", ANNOTATED,
          {GPDF_CHANGES_PERMITTED, GPDF_CHANGES_NOT_PERMITTED,
              GPDF_CHANGES_NOT_PERMITTED}},
      {"filling", FILLED,
          {GPDF_CHANGES_PERMITTED, GPDF_CHANGES_PERMITTED,
              GPDF_CHANGES_NOT_PERMITTED}},
      {"signing", countersigned(),
          {GPDF_CHANGES_PERMITTED, GPDF_CHANGES_PERMITTED,
              GPDF_CHANGES_NOT_PERMITTED}},
      {"time-stamping", countersigned("/DocTimeStamp"),
          {GPDF_CHANGES_PERMITTED, GPDF_CHANGES_PERMITTED,
              GPDF_CHANGES_PERMITTED}},
      {"evidence",
          {{1, "<</Type /Catalog /Pages 2 0 R /AcroForm 5 0 R /DSS 25 0 R>>"},
              {25, "<</Certs [26 0 R]>>"},
              {26, "<</Length 1>>\nstream\nx\nendstream"}},
          {GPDF_CHANGES_PERMITTED, GPDF_CHANGES_PERMITTED,
              GPDF_CHANGES_PERMITTED}},
  };
  for (const auto & c : cases) {
    const string mores[] = {"", CERTIFY_2, CERTIFY_1};
    for (int level = 0; level < 3; level++) {
      Judged j(saved(signed_form(mores[level]), c.save));
      EXPECT_EQ(j.r.verdict, c.at[level])
          << c.what << " " << level << ": " << j.listed();
    }
  }
}

TEST(Changes, ALockedFieldIsNotFilled) {
  const string mdp =
      "/Reference [<</TransformMethod /FieldMDP /TransformParams <<";
  const struct {
    string parameters;
    GPDF_ChangeVerdict filled;
  } cases[] = {
      {"/Action /All", GPDF_CHANGES_NOT_PERMITTED},
      {"/Action /Include /Fields [(name)]", GPDF_CHANGES_NOT_PERMITTED},
      {"/Action /Include /Fields [(nam)]", GPDF_CHANGES_PERMITTED},
      {"/Action /Exclude /Fields [(name)]", GPDF_CHANGES_PERMITTED},
      {"/Action /Exclude /Fields [(Sig)]", GPDF_CHANGES_NOT_PERMITTED},
  };
  for (const auto & c : cases) {
    Judged transform(
        saved(signed_form(mdp + c.parameters + ">>>>]"), FILLED));
    EXPECT_EQ(transform.r.verdict, c.filled)
        << c.parameters << ": " << transform.listed();
    Judged lock(saved(
        signed_form("", "/Lock <<" + c.parameters + ">>"), FILLED));
    EXPECT_EQ(lock.r.verdict, c.filled)
        << c.parameters << ": " << lock.listed();
  }
}

TEST(Changes, WhatIsNeverPermitted) {
  const string page = "<</Type /Page /Parent 2 0 R /MediaBox [0 0 200 100]"
                      " /Contents 4 0 R /Annots [6 0 R 7 0 R]>>";
  const struct {
    const char * what;
    std::map<int, string> save;
    GPDF_ChangeVerdict verdict;
  } cases[] = {
      {"content rewritten", {{4, stream("1 1 m")}},
          GPDF_CHANGES_NOT_PERMITTED},
      {"content replaced",
          {{3, replaced(page, "4 0 R", "27 0 R")}, {27, stream("1 1 m")}},
          GPDF_CHANGES_NOT_PERMITTED},
      {"page resized", {{3, replaced(page, "200 100", "200 300")}},
          GPDF_CHANGES_NOT_PERMITTED},
      {"page added",
          {{2, "<</Type /Pages /Kids [3 0 R 28 0 R] /Count 2>>"},
              {28, "<</Type /Page /Parent 2 0 R /MediaBox [0 0 1 1]>>"}},
          GPDF_CHANGES_NOT_PERMITTED},
      {"page swapped",
          {{2, "<</Type /Pages /Kids [28 0 R] /Count 1>>"},
              {28, "<</Type /Page /Parent 2 0 R /MediaBox [0 0 200 100]>>"}},
          GPDF_CHANGES_NOT_PERMITTED},
      {"a box for every page",
          {{2, "<</Type /Pages /Kids [3 0 R] /Count 1 /Rotate 90>>"}},
          GPDF_CHANGES_NOT_PERMITTED},
      {"the signature's widget removed",
          {{3, replaced(page, "6 0 R 7 0 R", "6 0 R")}},
          GPDF_CHANGES_NOT_PERMITTED},
      {"the field removed", {{5, "<</Fields [7 0 R] /SigFlags 3>>"}},
          GPDF_CHANGES_NOT_PERMITTED},
      /* What was asked about is no longer a signature that covers anything. */
      {"the signature replaced",
          {{7, "<</FT /Sig /T (Sig) /Type /Annot /Subtype /Widget"
               " /Rect [0 0 0 0] /P 3 0 R /V 23 0 R>>"},
              {23, "<</Type /Sig>>"}},
          GPDF_CHANGES_UNCLASSIFIED},
      {"an action for opening",
          {{1, "<</Type /Catalog /Pages 2 0 R /AcroForm 5 0 R"
               " /OpenAction <</S /JavaScript /JS (x)>>>>"}},
          GPDF_CHANGES_UNCLASSIFIED},
      {"a field hidden",
          {{6, "<</FT /Tx /T (name) /V (a) /F 2 /Type /Annot /Subtype /Widget"
               " /Rect [0 0 9 9] /P 3 0 R /AP <</N 9 0 R>>>>"}},
          GPDF_CHANGES_UNCLASSIFIED},
      {"a field moved",
          {{6, "<</FT /Tx /T (name) /V (a) /Type /Annot /Subtype /Widget"
               " /Rect [0 0 99 99] /P 3 0 R /AP <</N 9 0 R>>>>"}},
          GPDF_CHANGES_UNCLASSIFIED},
      {"a text field added",
          {{3, replaced(page, "7 0 R", "7 0 R 29 0 R")},
              {5, "<</Fields [6 0 R 7 0 R 29 0 R] /SigFlags 3>>"},
              {29, "<</FT /Tx /T (x) /Type /Annot /Subtype /Widget"
                   " /Rect [0 0 99 99]>>"}},
          GPDF_CHANGES_UNCLASSIFIED},
      {"a widget of no field",
          {{3, replaced(page, "7 0 R", "7 0 R 29 0 R")},
              {29, "<</Type /Annot /Subtype /Widget /Rect [0 0 99 99]>>"}},
          GPDF_CHANGES_UNCLASSIFIED},
      {"the order of the annotations",
          {{3, replaced(page, "6 0 R 7 0 R", "7 0 R 6 0 R")}},
          GPDF_CHANGES_UNCLASSIFIED},
  };
  for (const auto & c : cases) {
    Judged j(saved(signed_form(), c.save));
    EXPECT_EQ(j.r.verdict, c.verdict) << c.what << ": " << j.listed();
  }
}

TEST(Changes, AnEarlierSignatureIsNotAltered) {
  const string file = signed_form("", "", 1);
  const string field = "<</FT /Sig /T (Old) /Type /Annot /Subtype /Widget"
                       " /Rect [0 0 0 0] /P 3 0 R /V 23 0 R>>";
  for (const auto & save : {std::map<int, string>{{10, field}, {23, "<<>>"}},
           std::map<int, string>{{11, "<</Type /Sig /Contents <11>>>"}}}) {
    Judged j(saved(file, save));
    EXPECT_EQ(j.r.verdict, GPDF_CHANGES_NOT_PERMITTED) << j.listed();
  }
}

TEST(Changes, AnObjectTheSignedFileOnlyPointedAt) {
  /* Defined afterwards, it changes what was signed without rewriting any of
   * it. */
  Judged j(saved(signed_form("", "/TU 35 0 R"), {{35, "(surprise)"}}));
  EXPECT_EQ(j.r.verdict, GPDF_CHANGES_UNCLASSIFIED) << j.listed();
}

TEST(Changes, AnEmptyFieldTimeStamped) {
  const std::map<int, string> save = {
      {10, "<</FT /Sig /T (Old) /Type /Annot /Subtype /Widget"
           " /Rect [0 0 0 0] /P 3 0 R /V 23 0 R>>"},
      {23, "<</Type /DocTimeStamp /Contents <00>>>"}};
  Judged stamped(saved(signed_form(CERTIFY_1, "", 2), save));
  EXPECT_EQ(stamped.r.verdict, GPDF_CHANGES_PERMITTED) << stamped.listed();
  std::map<int, string> signing = save;
  signing[23] = "<</Type /Sig /Contents <00>>>";
  Judged j(saved(signed_form(CERTIFY_1, "", 2), signing));
  EXPECT_EQ(j.r.verdict, GPDF_CHANGES_NOT_PERMITTED) << j.listed();
}

TEST(Changes, OtherImplementationsSecondSavesArePermitted) {
  auto file = [](const string & name) {
    std::ifstream in("tests/data/signatures/" + name, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
  };
  Judged two(file("two-signatures.pdf"));
  EXPECT_EQ(two.r.verdict, GPDF_CHANGES_PERMITTED) << two.listed();
  Judged last(file("two-signatures.pdf"), 1);
  EXPECT_EQ(last.r.verdict, GPDF_CHANGES_NONE) << last.listed();
  Judged evidence(file("trust/signed-dss.pdf"));
  EXPECT_EQ(evidence.r.verdict, GPDF_CHANGES_PERMITTED) << evidence.listed();
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
