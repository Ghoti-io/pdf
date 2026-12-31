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
 * Making documents from pages: merging, splitting, removing and moving, and
 * what is carried with the pages.
 */

#include "../failing.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <map>
#include <string>
#include <vector>

using std::string;

namespace {

/** A file of the objects given by number, with its table. */
string file(const std::map<int, string> & objects,
    const string & trailer = "") {
  const int size = objects.rbegin()->first + 1;
  string out = "%PDF-1.7\n";
  std::map<int, size_t> offsets;
  for (const auto & entry : objects) {
    offsets[entry.first] = out.size();
    out += std::to_string(entry.first) + " 0 obj\n" + entry.second +
        "\nendobj\n";
  }
  const size_t at = out.size();
  out += "xref\n0 " + std::to_string(size) + "\n0000000000 65535 f \n";
  for (int n = 1; n < size; n++) {
    char line[32];
    const bool used = offsets.count(n);
    snprintf(line, sizeof line, "%010zu %05d %c \n", used ? offsets[n] : 0,
        0, used ? 'n' : 'f');
    out += line;
  }
  out += "trailer\n<</Size " + std::to_string(size) +
      " /Root 1 0 R" + trailer +
      ">>\nstartxref\n" + std::to_string(at) + "\n%%EOF\n";
  return out;
}

string stream(const string & data) {
  return "<</Length " + std::to_string(data.size()) + ">>\nstream\n" + data +
      "\nendstream";
}

/** Two pages with one of everything that is carried. */
std::map<int, string> rich() {
  return {
      {1,
          "<</Type /Catalog /Pages 2 0 R /AcroForm 10 0 R /Lang (en) "
          "/Dests <</old [3 0 R /Fit] /away [4 0 R /Fit]>> "
          "/Names <</Dests 20 0 R /EmbeddedFiles 22 0 R>> /Outlines 30 0 R "
          "/OCProperties <</OCGs [40 0 R 41 0 R] /D <</Order [40 0 R "
          "41 0 R] /OFF [41 0 R]>>>> /StructTreeRoot 50 0 R "
          "/MarkInfo <</Marked true>> /PageLabels <</Nums [0 <</S /r>> 1 "
          "<</S /D /P (A-) /St 5>>]>> /Version /2.0>>"},
      {2,
          "<</Type /Pages /Kids [3 0 R 4 0 R] /Count 2 "
          "/MediaBox [0 0 200 200] /Rotate 90>>"},
      {3,
          "<</Type /Page /Parent 2 0 R /Contents 5 0 R /StructParents 0 "
          "/Resources <</Properties <</oc 40 0 R>>>> "
          "/Annots [12 0 R 15 0 R 17 0 R]>>"},
      {4,
          "<</Type /Page /Parent 2 0 R /Contents 6 0 R /StructParents 1 "
          "/Resources <</Properties <</oc 41 0 R>>>> "
          "/Annots [13 0 R 14 0 R]>>"},
      {5, stream("/P <</MCID 0>> BDC EMC")},
      {6, stream("/P <</MCID 0>> BDC EMC ")},
      {10,
          "<</Fields [11 0 R 14 0 R] /DR <</Font <</Helv 16 0 R>>>> "
          "/DA (/Helv 0 Tf 0 g) /NeedAppearances true /SigFlags 1 "
          "/CO [11 0 R 14 0 R]>>"},
      {11, "<</FT /Tx /T (name) /Kids [12 0 R 13 0 R]>>"},
      {12,
          "<</Type /Annot /Subtype /Widget /Parent 11 0 R /P 3 0 R "
          "/Rect [1 1 9 9]>>"},
      {13,
          "<</Type /Annot /Subtype /Widget /Parent 11 0 R /P 4 0 R "
          "/Rect [1 1 9 9]>>"},
      {14,
          "<</Type /Annot /Subtype /Widget /FT /Btn /T (other) /P 4 0 R "
          "/Rect [1 20 9 29] /StructParent 2>>"},
      {15,
          "<</Type /Annot /Subtype /Link /Rect [1 1 2 2] /Dest /away>>"},
      {16, "<</Type /Font /Subtype /Type1 /BaseFont /Helvetica>>"},
      {17,
          "<</Type /Annot /Subtype /Link /Rect [1 1 2 2] "
          "/A <</S /GoTo /D (here)>>>>"},
      {20,
          "<</Names [(here) [3 0 R /Fit] (there) <</D [4 0 R /Fit]>>]>>"},
      {22, "<</Names [(note.txt) 23 0 R]>>"},
      {23, "<</Type /Filespec /F (note.txt) /EF <</F 24 0 R>>>>"},
      {24, stream("a note")},
      {30, "<</Type /Outlines /First 31 0 R /Last 32 0 R /Count 3>>"},
      {31,
          "<</Title (One) /Parent 30 0 R /Next 32 0 R /Dest [3 0 R /Fit]>>"},
      {32,
          "<</Title (Two) /Parent 30 0 R /Prev 31 0 R /First 33 0 R "
          "/Last 33 0 R /Count 1 /Dest (there)>>"},
      {33, "<</Title (Two.a) /Parent 32 0 R /Dest [4 0 R /Fit]>>"},
      {40, "<</Type /OCG /Name (Base)>>"},
      {41, "<</Type /OCG /Name (Notes)>>"},
      {50,
          "<</Type /StructTreeRoot /K 51 0 R /ParentTree 55 0 R "
          "/ParentTreeNextKey 3 /RoleMap <</Heading /H1>> "
          "/ClassMap <</big <</O /Layout /Width 9>>>> "
          "/IDTree <</Names [(id1) 52 0 R]>>>>"},
      {51, "<</S /Document /P 50 0 R /K [52 0 R 53 0 R]>>"},
      {52, "<</S /Heading /P 51 0 R /Pg 3 0 R /K 0 /ID (id1) /C /big>>"},
      {53,
          "<</S /P /P 51 0 R /Pg 4 0 R /K [0 <</Type /OBJR "
          "/Obj 14 0 R>>]>>"},
      {55, "<</Nums [0 [52 0 R] 1 [53 0 R] 2 53 0 R]>>"},
  };
}

/** Adds to a dictionary written as text. */
void add(std::map<int, string> & objects, int n, const string & entries) {
  string & at = objects[n];
  at.insert(at.rfind(">>"), " " + entries);
}

/** rich() with everything that belongs to the document as a whole. */
string documented(const string & font = "/Helvetica",
    const string & extra = "") {
  std::map<int, string> o = rich();
  add(o, 1,
      "/Metadata 60 0 R /ViewerPreferences <</HideToolbar true "
      "/PrintPageRange [0 1]>> /OpenAction 61 0 R "
      "/AA <</WC <</S /JavaScript /JS (w)>>>> /OutputIntents [62 0 R] "
      "/Threads [70 0 R]");
  o[1].replace(o[1].find("/Names <<"), 9, "/Names <</JavaScript 63 0 R ");
  o[16] = "<</Type /Font /Subtype /Type1 /BaseFont " + font + ">>";
  add(o, 3, "/B [71 0 R]");
  add(o, 4, "/B [72 0 R]");
  add(o, 11, "/DA (/Helv 9 Tf 1 0 0 rg)");
  o[60] = "<</Type /Metadata /Subtype /XML /Length 6>>\nstream\n<x:x/>\n"
          "endstream";
  o[61] = "<</S /GoTo /D [4 0 R /Fit]>>";
  o[62] = "<</Type /OutputIntent /S /GTS_PDFA1 "
          "/OutputConditionIdentifier (sRGB)>>";
  o[63] = "<</Names [(init) 64 0 R]>>";
  o[64] = "<</S /JavaScript /JS (var a;)>>";
  o[65] = "<</Title (Source)>>";
  o[70] = "<</F 71 0 R /I <</Title (t)>>>>";
  o[71] = "<</T 70 0 R /N 72 0 R /V 72 0 R /P 3 0 R /R [0 0 1 1]>>";
  o[72] = "<</T 70 0 R /N 71 0 R /V 71 0 R /P 4 0 R /R [0 0 2 2]>>";
  if (!extra.empty()) {
    add(o, 10, extra);
  }
  return file(o, " /Info 65 0 R");
}

struct Loaded {
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;
  string bytes;

  explicit Loaded(const string & content, bool strict = true)
      : bytes(content) {
    EXPECT_EQ(gpdf_source_create_memory(
                  nullptr, bytes.data(), bytes.size(), &source),
        GPDF_OK);
    GPDF_LoadOptions options = {};
    options.strict = strict;
    EXPECT_EQ(gpdf_doc_load(nullptr, source, &options, &doc), GPDF_OK);
  }
  Loaded(const Loaded &) = delete;
  ~Loaded() {
    gpdf_doc_free(doc);
    gpdf_source_destroy(source);
  }
};

struct Made {
  GPDF_Doc * doc = nullptr;
  Made() { EXPECT_EQ(gpdf_doc_create(nullptr, &doc), GPDF_OK); }
  Made(const Made &) = delete;
  ~Made() { gpdf_doc_free(doc); }
};

bool reported(GPDF_Doc * doc, GPDF_DiagnosticCode code) {
  const GPDF_Diagnostics * d = gpdf_doc_diagnostics(doc);
  for (size_t i = 0; i < gpdf_diagnostics_count(d); i++) {
    if (gpdf_diagnostics_get(d, i)->code == code) {
      return true;
    }
  }
  return false;
}

string saved(GPDF_Doc * doc) {
  uint8_t * data = nullptr;
  size_t length = 0;
  GPDF_Result r = gpdf_doc_save_to_memory(doc, nullptr, &data, &length);
  if (r != GPDF_OK) {
    return "<" + string(gpdf_result_string(r)) + ">";
  }
  string out(reinterpret_cast<char *>(data), length);
  free(data);
  return out;
}

/**
 * The object a path of keys and indices leads to, following every reference,
 * the last included.  It starts at the trailer.
 */
const GPDF_Object * find(GPDF_Doc * doc, const string & path) {
  const GPDF_Object * at = gpdf_doc_trailer(doc);
  size_t start = 0;
  while (at && start <= path.size()) {
    size_t end = path.find('/', start);
    if (end == string::npos) {
      end = path.size();
    }
    const string part = path.substr(start, end - start);
    start = end + 1;
    const GPDF_Object * next = nullptr;
    if (gpdf_object_type(at) == GPDF_OBJECT_ARRAY) {
      next = gpdf_array_get(at, std::stoul(part));
    } else {
      next = gpdf_dictionary_find(at, part.c_str());
    }
    if (!next) {
      return nullptr;
    }
    EXPECT_EQ(gpdf_doc_get(doc, next, &at), GPDF_OK) << path;
  }
  return at;
}

string show(GPDF_Doc * doc, const string & path) {
  const GPDF_Object * object = find(doc, path);
  if (!object) {
    return "none";
  }
  char * text = nullptr;
  size_t length = 0;
  EXPECT_EQ(gpdf_object_dump(nullptr, object, &text, &length), GPDF_OK);
  string out(text ? text : "", length);
  free(text);
  return out;
}

size_t items(GPDF_Doc * doc, const string & path) {
  return gpdf_array_count(find(doc, path));
}

/** The text strings of an array, or of one key of the dictionaries in it. */
string strings(GPDF_Doc * doc, const string & path, const string & key = "") {
  const GPDF_Object * array = find(doc, path);
  string out;
  for (size_t i = 0; i < gpdf_array_count(array); i++) {
    const string at = path + "/" + std::to_string(i) +
        (key.empty() ? "" : "/" + key);
    const GPDF_Object * value = find(doc, at);
    const uint8_t * bytes = nullptr;
    size_t length = 0;
    if (gpdf_object_string(value, &bytes, &length) == GPDF_OK) {
      out += (out.empty() ? "" : " ") +
          string(reinterpret_cast<const char *>(bytes), length);
    }
  }
  return out;
}

/** The keys of a name tree of one node: every other item, a string. */
string tree(GPDF_Doc * doc, const string & path) {
  return strings(doc, path + "/Names");
}

GPDF_Page page(GPDF_Doc * doc, size_t index) {
  GPDF_Page out = {};
  EXPECT_EQ(gpdf_doc_page(doc, index, &out), GPDF_OK);
  return out;
}

size_t pages(GPDF_Doc * doc) {
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_page_count(doc, &count), GPDF_OK);
  return count;
}

string labels(GPDF_Doc * doc) {
  string out;
  for (size_t i = 0; i < pages(doc); i++) {
    char * label = nullptr;
    EXPECT_EQ(gpdf_doc_page_label(doc, i, &label, nullptr), GPDF_OK);
    out += (out.empty() ? "" : " ") + string(label ? label : "");
    free(label);
  }
  return out;
}

string outline(GPDF_Doc * doc) {
  size_t count = 0;
  string out;
  EXPECT_EQ(gpdf_doc_outline_count(doc, &count), GPDF_OK);
  for (size_t i = 0; i < count; i++) {
    const GPDF_OutlineItem * found = nullptr;
    EXPECT_EQ(gpdf_doc_outline_item(doc, i, &found), GPDF_OK);
    const GPDF_OutlineItem item = *found;
    out += (out.empty() ? "" : " ") + string(item.level, '-') +
        string(item.title, item.title_length) + ":" +
        (item.destination.page == GPDF_NO_PAGE
                ? string("?")
                : std::to_string(item.destination.page));
  }
  return out;
}

string layers(GPDF_Doc * doc) {
  size_t count = 0;
  string out;
  EXPECT_EQ(gpdf_doc_layer_count(doc, &count), GPDF_OK);
  for (size_t i = 0; i < count; i++) {
    GPDF_Layer layer = {};
    EXPECT_EQ(gpdf_doc_layer(doc, i, &layer), GPDF_OK);
    out += (out.empty() ? "" : " ") + string(layer.name, layer.name_length) +
        (layer.on ? "+" : "-");
  }
  return out;
}

/** The page a reference at a path names. */
size_t page_named(GPDF_Doc * doc, const string & path) {
  const size_t slash = path.rfind('/');
  const GPDF_Object * holder = find(doc, path.substr(0, slash));
  const GPDF_Object * value =
      gpdf_object_type(holder) == GPDF_OBJECT_ARRAY
      ? gpdf_array_get(holder, std::stoul(path.substr(slash + 1)))
      : gpdf_dictionary_find(holder, path.substr(slash + 1).c_str());
  GPDF_Ref ref = {0, 0};
  size_t index = GPDF_NO_PAGE;
  if (gpdf_object_reference(value, &ref) == GPDF_OK) {
    EXPECT_EQ(gpdf_doc_page_index(doc, ref, &index), GPDF_OK);
  }
  return index;
}

/** Saved, loaded strictly, and everything read with nothing to say. */
void sound(GPDF_Doc * doc) {
  Loaded back(saved(doc));
  const size_t count = pages(back.doc);
  for (size_t i = 0; i < count; i++) {
    page(back.doc, i);
  }
  labels(back.doc);
  outline(back.doc);
  layers(back.doc);
  size_t named = 0;
  EXPECT_EQ(gpdf_doc_named_count(back.doc, &named), GPDF_OK);
  EXPECT_EQ(gpdf_diagnostics_count(gpdf_doc_diagnostics(back.doc)), 0u);
  for (uint32_t i = 1; i < gpdf_doc_object_limit(back.doc); i++) {
    GPDF_Entry entry = {};
    EXPECT_EQ(gpdf_doc_entry(back.doc, i, &entry), GPDF_OK);
    if (entry.kind != GPDF_ENTRY_FREE) {
      const GPDF_Object * object = nullptr;
      const GPDF_Ref ref = {i, 0};
      EXPECT_EQ(gpdf_doc_resolve(back.doc, ref, &object), GPDF_OK) << i;
    }
  }
}

GPDF_Result import(GPDF_Doc * destination, size_t at, GPDF_Doc * source,
    const std::vector<size_t> & chosen = {},
    const GPDF_ImportOptions * options = nullptr) {
  return gpdf_doc_import_pages(destination, at, source,
      chosen.empty() ? nullptr : chosen.data(), chosen.size(), options);
}

TEST(Create, ADocumentWithNoPages) {
  Made made;
  EXPECT_EQ(pages(made.doc), 0u);
  EXPECT_FALSE(gpdf_doc_is_changed(made.doc));
  sound(made.doc);
}

TEST(Import, EverythingComesWithAllThePages) {
  Loaded source(file(rich()));
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc), GPDF_OK);
  GPDF_Doc * d = made.doc;
  EXPECT_EQ(pages(d), 2u);
  EXPECT_EQ(labels(d), "i A-5");
  EXPECT_EQ(page(d, 0).rotate, 90);
  EXPECT_EQ(page(d, 1).media.right, 200);
  /* The form: both fields, each with its widgets on the new pages. */
  EXPECT_EQ(strings(d, "Root/AcroForm/Fields", "T"), "name other");
  EXPECT_EQ(items(d, "Root/AcroForm/Fields/0/Kids"), 2u);
  EXPECT_EQ(page_named(d, "Root/AcroForm/Fields/0/Kids/0/P"), 0u);
  EXPECT_EQ(page_named(d, "Root/AcroForm/Fields/0/Kids/1/P"), 1u);
  EXPECT_EQ(show(d, "Root/AcroForm/Fields/0/DA"), "(/Helv 0 Tf 0 g)");
  EXPECT_EQ(show(d, "Root/AcroForm/DR/Font/Helv/BaseFont"), "/Helvetica");
  EXPECT_EQ(show(d, "Root/AcroForm/NeedAppearances"), "true");
  EXPECT_EQ(show(d, "Root/AcroForm/SigFlags"), "1");
  EXPECT_EQ(items(d, "Root/AcroForm/CO"), 2u);
  /* The names, and what follows them. */
  EXPECT_EQ(tree(d, "Root/Names/Dests"), "here there");
  EXPECT_EQ(page_named(d, "Root/Dests/away/0"), 1u);
  EXPECT_EQ(page_named(d, "Root/Dests/old/0"), 0u);
  EXPECT_EQ(show(d, "Root/Pages/Kids/0/Annots/1/Dest"), "/away");
  EXPECT_EQ(show(d, "Root/Pages/Kids/0/Annots/2/A/D"), "(here)");
  EXPECT_EQ(outline(d), "One:0 Two:1 -Two.a:1");
  EXPECT_EQ(layers(d), "Base+ Notes-");
  /* The structure tree. */
  EXPECT_EQ(items(d, "Root/StructTreeRoot/K"), 1u);
  EXPECT_EQ(show(d, "Root/StructTreeRoot/K/0/S"), "/Document");
  EXPECT_EQ(items(d, "Root/StructTreeRoot/K/0/K"), 2u);
  EXPECT_EQ(show(d, "Root/StructTreeRoot/K/0/Lang"), "(en)");
  EXPECT_EQ(page_named(d, "Root/StructTreeRoot/K/0/K/0/Pg"), 0u);
  EXPECT_EQ(page_named(d, "Root/StructTreeRoot/K/0/K/1/Pg"), 1u);
  EXPECT_EQ(show(d, "Root/StructTreeRoot/K/0/K/1/K/1/Obj/T"), "(other)");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/RoleMap/Heading"), "/H1");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/ClassMap/big/Width"), "9");
  EXPECT_EQ(tree(d, "Root/StructTreeRoot/IDTree"), "id1");
  EXPECT_EQ(items(d, "Root/StructTreeRoot/ParentTree/Nums"), 6u);
  EXPECT_EQ(show(d, "Root/Pages/Kids/0/StructParents"), "0");
  EXPECT_EQ(show(d, "Root/Pages/Kids/1/StructParents"), "1");
  EXPECT_EQ(show(d, "Root/Pages/Kids/1/Annots/1/StructParent"), "2");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/ParentTree/Nums/1/0/ID"), "(id1)");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/ParentTree/Nums/5/S"), "/P");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/ParentTreeNextKey"), "3");
  EXPECT_EQ(show(d, "Root/MarkInfo/Marked"), "true");
  EXPECT_EQ(tree(d, "Root/Names/EmbeddedFiles"), "note.txt");
  EXPECT_EQ(show(d, "Root/Version"), "/2.0");
  sound(d);
}

TEST(Import, NamesOfASecondDocumentAreRenamed) {
  Loaded first(file(rich()));
  Loaded second(file(rich()));
  Made made;
  ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK);
  ASSERT_EQ(import(made.doc, 2, second.doc), GPDF_OK);
  GPDF_Doc * d = made.doc;
  EXPECT_EQ(pages(d), 4u);
  EXPECT_EQ(labels(d), "i A-5 i A-5");
  EXPECT_EQ(
      strings(d, "Root/AcroForm/Fields", "T"), "name other name_2 other_2");
  EXPECT_EQ(page_named(d, "Root/AcroForm/Fields/2/Kids/0/P"), 2u);
  EXPECT_EQ(tree(d, "Root/Names/Dests"), "here here_2 there there_2");
  EXPECT_EQ(page_named(d, "Root/Names/Dests/Names/3/0"), 2u);
  EXPECT_EQ(page_named(d, "Root/Dests/away_2/0"), 3u);
  EXPECT_EQ(show(d, "Root/Pages/Kids/2/Annots/1/Dest"), "/away_2");
  EXPECT_EQ(show(d, "Root/Pages/Kids/2/Annots/2/A/D"), "(here_2)");
  EXPECT_EQ(outline(d),
      "One:0 Two:1 -Two.a:1 One:2 Two:3 -Two.a:3");
  EXPECT_EQ(layers(d), "Base+ Notes- Base+ Notes-");
  EXPECT_EQ(items(d, "Root/OCProperties/D/Order"), 4u);
  EXPECT_EQ(items(d, "Root/StructTreeRoot/K"), 2u);
  EXPECT_EQ(tree(d, "Root/StructTreeRoot/IDTree"), "id1 id1_2");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/K/1/K/0/ID"), "(id1_2)");
  EXPECT_EQ(show(d, "Root/Pages/Kids/2/StructParents"), "3");
  EXPECT_EQ(show(d, "Root/Pages/Kids/3/Annots/1/StructParent"), "5");
  EXPECT_EQ(items(d, "Root/StructTreeRoot/ParentTree/Nums"), 12u);
  EXPECT_EQ(show(d, "Root/StructTreeRoot/ParentTreeNextKey"), "6");
  /* The same roles mean the same, and stay one. */
  EXPECT_EQ(show(d, "Root/StructTreeRoot/RoleMap/Heading_2"), "none");
  EXPECT_EQ(tree(d, "Root/Names/EmbeddedFiles"), "note.txt note_2.txt");
  sound(d);
}

/** rich() with other meanings for its role and class. */
std::map<int, string> otherwise() {
  std::map<int, string> objects = rich();
  objects[50] =
      "<</Type /StructTreeRoot /K 51 0 R /ParentTree 55 0 R "
      "/RoleMap <</Heading /H2>> "
      "/ClassMap <</big <</O /Layout /Width 10>>>> "
      "/IDTree <</Names [(id1) 52 0 R]>>>>";
  return objects;
}

TEST(Import, ARoleThatMeansSomethingElseIsRenamed) {
  Loaded first(file(rich()));
  Loaded second(file(otherwise()));
  Made made;
  ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK);
  ASSERT_EQ(import(made.doc, 2, second.doc), GPDF_OK);
  GPDF_Doc * d = made.doc;
  EXPECT_EQ(show(d, "Root/StructTreeRoot/RoleMap/Heading"), "/H1");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/RoleMap/Heading_2"), "/H2");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/K/1/K/0/S"), "/Heading_2");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/ClassMap/big_2/Width"), "10");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/K/1/K/0/C"), "/big_2");
  sound(d);
}

TEST(Import, KeepLeavesWhatTheDestinationHas) {
  Loaded first(file(rich()));
  Loaded second(file(otherwise()));
  Made made;
  GPDF_ImportOptions options = {};
  options.destinations = GPDF_COLLISION_KEEP;
  options.attachments = GPDF_COLLISION_KEEP;
  options.structure = GPDF_COLLISION_KEEP;
  ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK);
  ASSERT_EQ(import(made.doc, 2, second.doc, {}, &options), GPDF_OK);
  GPDF_Doc * d = made.doc;
  EXPECT_EQ(tree(d, "Root/Names/Dests"), "here there");
  EXPECT_EQ(page_named(d, "Root/Names/Dests/Names/1/0"), 0u);
  EXPECT_EQ(show(d, "Root/Pages/Kids/2/Annots/2/A/D"), "(here)");
  EXPECT_EQ(tree(d, "Root/Names/EmbeddedFiles"), "note.txt");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/RoleMap/Heading_2"), "none");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/K/1/K/0/S"), "/Heading");
  EXPECT_EQ(tree(d, "Root/StructTreeRoot/IDTree"), "id1");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/K/1/K/0/ID"), "none");
  sound(d);
}

TEST(Import, ARefusedCollisionChangesNothing) {
  Loaded first(file(rich()));
  Made made;
  ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK);
  const string before = saved(made.doc);
  for (int i = 0; i < 4; i++) {
    Loaded second(file(otherwise()));
    GPDF_ImportOptions options = {};
    GPDF_Collision * const which[] = {&options.fields, &options.destinations,
        &options.attachments, &options.structure};
    *which[i] = GPDF_COLLISION_REFUSE;
    EXPECT_EQ(import(made.doc, 2, second.doc, {}, &options), GPDF_ERR_INVALID)
        << i;
    EXPECT_TRUE(reported(made.doc, GPDF_DIAG_COLLISION)) << i;
    EXPECT_EQ(saved(made.doc), before) << i;
  }
}

TEST(Import, LayersOfOneNameCanBeJoined) {
  Loaded first(file(rich()));
  Loaded second(file(rich()));
  Made made;
  GPDF_ImportOptions options = {};
  options.join_layers = true;
  ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK);
  ASSERT_EQ(import(made.doc, 2, second.doc, {}, &options), GPDF_OK);
  EXPECT_EQ(layers(made.doc), "Base+ Notes-");
  GPDF_Ref a = {0, 0};
  GPDF_Ref b = {0, 0};
  EXPECT_EQ(gpdf_object_reference(
                gpdf_dictionary_find(
                    find(made.doc, "Root/Pages/Kids/0/Resources/Properties"),
                    "oc"),
                &a),
      GPDF_OK);
  EXPECT_EQ(gpdf_object_reference(
                gpdf_dictionary_find(
                    find(made.doc, "Root/Pages/Kids/2/Resources/Properties"),
                    "oc"),
                &b),
      GPDF_OK);
  EXPECT_EQ(a.number, b.number);
  sound(made.doc);
}

TEST(Split, TheSecondPageAlone) {
  Loaded source(file(rich()));
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc, {1}), GPDF_OK);
  GPDF_Doc * d = made.doc;
  EXPECT_EQ(pages(d), 1u);
  EXPECT_EQ(labels(d), "A-5");
  EXPECT_EQ(strings(d, "Root/AcroForm/Fields", "T"), "name other");
  EXPECT_EQ(items(d, "Root/AcroForm/Fields/0/Kids"), 1u);
  EXPECT_EQ(tree(d, "Root/Names/Dests"), "there");
  EXPECT_EQ(show(d, "Root/Dests/old"), "none");
  EXPECT_EQ(page_named(d, "Root/Dests/away/0"), 0u);
  EXPECT_EQ(outline(d), "Two:0 -Two.a:0");
  EXPECT_EQ(layers(d), "Notes-");
  EXPECT_EQ(items(d, "Root/StructTreeRoot/K/0/K"), 1u);
  EXPECT_EQ(show(d, "Root/StructTreeRoot/K/0/K/0/S"), "/P");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/IDTree"), "none");
  EXPECT_EQ(items(d, "Root/StructTreeRoot/ParentTree/Nums"), 4u);
  /* What belongs to the document does not come with a part of it. */
  EXPECT_EQ(show(d, "Root/Names/EmbeddedFiles"), "none");
  /* Nothing of the page left behind is in the file. */
  EXPECT_EQ(saved(d).find("(One)"), string::npos);
  EXPECT_EQ(saved(d).find("BDC EMC\n"), string::npos);
  sound(d);
}

TEST(Split, ALinkToAPageLeftBehindGoesNowhere) {
  Loaded source(file(rich()));
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc, {0}), GPDF_OK);
  GPDF_Doc * d = made.doc;
  EXPECT_EQ(show(d, "Root/Pages/Kids/0/Annots/1/Dest"), "none");
  EXPECT_EQ(show(d, "Root/Pages/Kids/0/Annots/2/A/D"), "(here)");
  EXPECT_EQ(strings(d, "Root/AcroForm/Fields", "T"), "name");
  EXPECT_EQ(items(d, "Root/AcroForm/CO"), 1u);
  EXPECT_EQ(outline(d), "One:0");
  EXPECT_EQ(layers(d), "Base+");
  sound(d);
}

TEST(Split, APageTakenTwiceIsTwoPages) {
  Loaded source(file(rich()));
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc, {1, 1}), GPDF_OK);
  EXPECT_EQ(pages(made.doc), 2u);
  EXPECT_EQ(labels(made.doc), "A-5 A-5");
  EXPECT_NE(page(made.doc, 0).ref.number, page(made.doc, 1).ref.number);
  sound(made.doc);
}

TEST(Import, PagesGoWhereAsked) {
  Loaded first(file(rich()));
  Loaded second(file(rich()));
  Made made;
  ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK);
  ASSERT_EQ(import(made.doc, 1, second.doc, {1}), GPDF_OK);
  EXPECT_EQ(labels(made.doc), "i A-5 A-5");
  EXPECT_EQ(outline(made.doc), "One:0 Two:2 -Two.a:2 Two:1 -Two.a:1");
  sound(made.doc);
}

TEST(Import, IntoADocumentThatWasLoaded) {
  Loaded destination(file(rich()));
  Loaded source(file(rich()));
  ASSERT_EQ(import(destination.doc, 2, source.doc, {0}), GPDF_OK);
  EXPECT_EQ(pages(destination.doc), 3u);
  EXPECT_EQ(strings(destination.doc, "Root/AcroForm/Fields", "T"),
      "name other name_2");
  EXPECT_EQ(outline(destination.doc), "One:0 Two:1 -Two.a:1 One:2");
  sound(destination.doc);
}

TEST(Import, APageWithNoParentTreeEntryIsGivenOne) {
  std::map<int, string> objects = rich();
  objects[50] = "<</Type /StructTreeRoot /K 51 0 R>>";
  Loaded source(file(objects));
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc), GPDF_OK);
  GPDF_Doc * d = made.doc;
  EXPECT_EQ(items(d, "Root/StructTreeRoot/ParentTree/Nums"), 4u);
  EXPECT_EQ(show(d, "Root/Pages/Kids/0/StructParents"), "0");
  EXPECT_EQ(show(d, "Root/Pages/Kids/1/StructParents"), "1");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/ParentTree/Nums/1/0/S"), "/Heading");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/ParentTree/Nums/3/0/S"), "/P");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/ParentTreeNextKey"), "2");
  sound(d);
}

TEST(Import, ADestinationByPageNumberBecomesOneByPage) {
  std::map<int, string> objects = rich();
  objects[15] =
      "<</Type /Annot /Subtype /Link /Rect [1 1 2 2] /Dest [1 /Fit]>>";
  objects[20] = "<</Names [(here) [1 /Fit] (there) <</D [7 /Fit]>>]>>";
  Loaded first(file(rich()));
  Loaded source(file(objects));
  Made made;
  ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK);
  ASSERT_EQ(import(made.doc, 2, source.doc), GPDF_OK);
  GPDF_Doc * d = made.doc;
  EXPECT_EQ(page_named(d, "Root/Pages/Kids/2/Annots/1/Dest/0"), 3u);
  /* A page number that is none of the source's is not carried. */
  EXPECT_EQ(tree(d, "Root/Names/Dests"), "here here_2 there");
  EXPECT_EQ(page_named(d, "Root/Names/Dests/Names/3/0"), 3u);
}

TEST(Import, ATypeThatOneDocumentUsesAndTheOtherMapsIsRenamed) {
  std::map<int, string> plain = rich();
  plain[50] = "<</Type /StructTreeRoot /K 51 0 R /ParentTree 55 0 R>>";
  Loaded unmapped(file(plain));
  Loaded mapped(file(rich()));
  Made made;
  ASSERT_EQ(import(made.doc, 0, unmapped.doc), GPDF_OK);
  ASSERT_EQ(import(made.doc, 2, mapped.doc), GPDF_OK);
  GPDF_Doc * d = made.doc;
  EXPECT_EQ(show(d, "Root/StructTreeRoot/RoleMap/Heading"), "none");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/RoleMap/Heading_2"), "/H1");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/K/0/K/0/S"), "/Heading");
  EXPECT_EQ(show(d, "Root/StructTreeRoot/K/1/K/0/S"), "/Heading_2");

  /* And the other way round. */
  Loaded again(file(plain));
  Loaded before(file(rich()));
  Made other;
  ASSERT_EQ(import(other.doc, 0, before.doc), GPDF_OK);
  ASSERT_EQ(import(other.doc, 2, again.doc), GPDF_OK);
  EXPECT_EQ(show(other.doc, "Root/StructTreeRoot/K/1/K/0/S"), "/Heading_2");
  EXPECT_EQ(show(other.doc, "Root/StructTreeRoot/RoleMap/Heading_2"), "none");
}

TEST(Import, AllThePagesBringAnItemThatLeadsNowhereAndAFormWithNoField) {
  std::map<int, string> objects = rich();
  objects[31] =
      "<</Title (One) /Parent 30 0 R /Next 32 0 R /Dest (nowhere)>>";
  objects[33] = "<</Title (Two.a) /Parent 32 0 R /SE 53 0 R>>";
  objects[10] = "<</Fields [] /NeedAppearances true>>";
  Loaded source(file(objects), false);
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc), GPDF_OK);
  EXPECT_EQ(outline(made.doc), "One:? Two:1 -Two.a:?");
  EXPECT_EQ(show(made.doc, "Root/Outlines/Last/First/SE/S"), "/P");
  EXPECT_EQ(show(made.doc, "Root/AcroForm/NeedAppearances"), "true");
  EXPECT_EQ(items(made.doc, "Root/AcroForm/Fields"), 0u);

  Loaded part(file(objects), false);
  Made split;
  ASSERT_EQ(import(split.doc, 0, part.doc, {0}), GPDF_OK);
  EXPECT_EQ(outline(split.doc), "");
}

TEST(Split, LabelsKeepTheirNumbersAndOnlyRunOnWhereTheyDid) {
  std::map<int, string> objects = rich();
  objects[1] =
      "<</Type /Catalog /Pages 2 0 R /PageLabels <</Nums [0 <</S /D>>]>>>>";
  Loaded source(file(objects), false);
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc, {1, 0}), GPDF_OK);
  EXPECT_EQ(labels(made.doc), "2 1");
}

TEST(Import, APageBringsWhatItInheritedAndTheOutlinesAreLinkedBothWays) {
  Loaded first(file(rich()));
  Loaded second(file(rich()));
  Made made;
  ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK);
  ASSERT_EQ(import(made.doc, 2, second.doc), GPDF_OK);
  GPDF_Doc * d = made.doc;
  EXPECT_EQ(page(d, 3).rotate, 90);
  /* The same two items, twice over, read from the end. */
  EXPECT_EQ(show(d, "Root/Outlines/Last/Title"), "(Two)");
  EXPECT_EQ(show(d, "Root/Outlines/Last/Prev/Title"), "(One)");
  EXPECT_EQ(show(d, "Root/Outlines/Last/Prev/Prev/Title"), "(Two)");
  EXPECT_EQ(show(d, "Root/Outlines/Last/Prev/Prev/Prev/Title"), "(One)");
}

TEST(Pages, RemovingTakesTheWidgetsOutOfTheForm) {
  Loaded l(file(rich()));
  ASSERT_EQ(gpdf_doc_remove_pages(l.doc, 1, 1), GPDF_OK);
  EXPECT_EQ(pages(l.doc), 1u);
  EXPECT_EQ(labels(l.doc), "i");
  EXPECT_EQ(strings(l.doc, "Root/AcroForm/Fields", "T"), "name");
  EXPECT_EQ(items(l.doc, "Root/AcroForm/Fields/0/Kids"), 1u);
  EXPECT_EQ(items(l.doc, "Root/AcroForm/CO"), 1u);
  EXPECT_EQ(page(l.doc, 0).rotate, 90);
}

TEST(Pages, MovingTakesTheLabelAndWhatIsInherited) {
  Loaded l(file(rich()));
  ASSERT_EQ(gpdf_doc_move_page(l.doc, 1, 0), GPDF_OK);
  EXPECT_EQ(labels(l.doc), "A-5 i");
  EXPECT_EQ(page(l.doc, 0).rotate, 90);
  EXPECT_EQ(page(l.doc, 1).media.right, 200);
  EXPECT_EQ(show(l.doc, "Root/Pages/MediaBox"), "none");
  EXPECT_EQ(outline(l.doc), "One:1 Two:0 -Two.a:0");
  ASSERT_EQ(gpdf_doc_move_page(l.doc, 0, 1), GPDF_OK);
  EXPECT_EQ(labels(l.doc), "i A-5");
  sound(l.doc);
}

TEST(Pages, WrongArgumentsAreRefused) {
  Loaded l(file(rich()));
  Loaded other(file(rich()));
  const size_t two = 2;
  GPDF_ImportOptions options = {};
  EXPECT_EQ(import(l.doc, 0, l.doc), GPDF_ERR_INVALID);
  EXPECT_EQ(import(l.doc, 3, other.doc), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_import_pages(l.doc, 0, other.doc, &two, 1, nullptr),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_import_pages(l.doc, 0, other.doc, nullptr, 1, nullptr),
      GPDF_ERR_INVALID);
  options.fields = GPDF_COLLISION_KEEP;
  EXPECT_EQ(import(l.doc, 0, other.doc, {}, &options), GPDF_ERR_INVALID);
  options.fields = GPDF_COLLISION_RENAME;
  options.structure = GPDF_COLLISION_MODE_COUNT;
  EXPECT_EQ(import(l.doc, 0, other.doc, {}, &options), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_remove_pages(l.doc, 1, 2), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_move_page(l.doc, 0, 2), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_remove_pages(l.doc, 0, 0), GPDF_OK);
  EXPECT_EQ(gpdf_doc_move_page(l.doc, 1, 1), GPDF_OK);
  EXPECT_FALSE(gpdf_doc_is_changed(l.doc));
  EXPECT_EQ(gpdf_doc_create(nullptr, nullptr), GPDF_ERR_INVALID);
}

/** Run `work` with each allocation failing in turn, until none does. */
template <typename Work> void each_failure(Work work) {
  for (size_t fail = 0;; fail++) {
    Failing failing;
    const GPDF_Result result = work(failing, fail);
    EXPECT_EQ(failing.live, 0u) << fail;
    if (!failing.failed) {
      EXPECT_EQ(result, GPDF_OK) << fail;
      return;
    }
    ASSERT_EQ(result, GPDF_ERR_OOM) << fail;
  }
}

/** A document loaded with an allocator. */
struct With {
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;
  GPDF_Result load(const GPDF_Allocator * allocator, const string & bytes) {
    GPDF_Result r = gpdf_source_create_memory(
        allocator, bytes.data(), bytes.size(), &source);
    return r == GPDF_OK ? gpdf_doc_load(allocator, source, nullptr, &doc) : r;
  }
  ~With() {
    gpdf_doc_free(doc);
    gpdf_source_destroy(source);
  }
};

TEST(AllocationFailure, MergingAndSplitting) {
  const string bytes = documented();
  const string other = documented("/Courier");
  each_failure([&](Failing & failing, size_t fail) {
    With first;
    With second;
    GPDF_Doc * made = nullptr;
    GPDF_Result r = first.load(&failing.allocator, bytes);
    if (r == GPDF_OK) {
      r = second.load(&failing.allocator, other);
    }
    EXPECT_EQ(r, GPDF_OK);
    failing.left = fail;
    r = gpdf_doc_create(&failing.allocator, &made);
    if (r == GPDF_OK) {
      r = import(made, 0, first.doc);
    }
    if (r == GPDF_OK) {
      GPDF_ImportOptions options = {};
      options.join_layers = true;
      r = import(made, 1, second.doc, {1, 0}, &options);
    }
    gpdf_doc_free(made);
    return r;
  });
}

TEST(AllocationFailure, RemovingAndMoving) {
  const string bytes = file(rich());
  each_failure([&](Failing & failing, size_t fail) {
    With l;
    EXPECT_EQ(l.load(&failing.allocator, bytes), GPDF_OK);
    failing.left = fail;
    GPDF_Result r = gpdf_doc_move_page(l.doc, 0, 1);
    if (r == GPDF_OK) {
      r = gpdf_doc_remove_pages(l.doc, 0, 1);
    }
    return r;
  });
}

} // namespace

const GPDF_DiagnosticCode LEFT[] = {GPDF_DIAG_IMPORT_METADATA,
    GPDF_DIAG_IMPORT_VIEWER, GPDF_DIAG_IMPORT_ACTION,
    GPDF_DIAG_IMPORT_OUTPUT_INTENT, GPDF_DIAG_IMPORT_XFA,
    GPDF_DIAG_IMPORT_THREAD, GPDF_DIAG_IMPORT_DECRYPTED};

TEST(Document, AllOfItComesWithAllThePages) {
  Loaded source(documented());
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc), GPDF_OK);
  for (GPDF_DiagnosticCode code : LEFT) {
    EXPECT_FALSE(reported(made.doc, code)) << code;
  }
  EXPECT_EQ(show(made.doc, "Info/Title"), "(Source)");
  EXPECT_NE(show(made.doc, "Root/Metadata"), "none");
  EXPECT_EQ(show(made.doc, "Root/ViewerPreferences/HideToolbar"), "true");
  EXPECT_EQ(show(made.doc, "Root/ViewerPreferences/PrintPageRange"),
      "[0 1]");
  EXPECT_EQ(page_named(made.doc, "Root/OpenAction/D/0"), 1u);
  EXPECT_EQ(show(made.doc, "Root/AA/WC/JS"), "(w)");
  EXPECT_EQ(show(made.doc, "Root/OutputIntents/0/OutputConditionIdentifier"),
      "(sRGB)");
  EXPECT_EQ(tree(made.doc, "Root/Names/JavaScript"), "init");
  EXPECT_EQ(items(made.doc, "Root/Threads"), 1u);
  EXPECT_EQ(show(made.doc, "Root/Threads/0/I/Title"), "(t)");
  EXPECT_EQ(page_named(made.doc, "Root/Threads/0/F/P"), 0u);
  EXPECT_EQ(page_named(made.doc, "Root/Threads/0/F/N/P"), 1u);
  EXPECT_EQ(show(made.doc, "Root/Threads/0/F/N/N/R"), "[0 0 1 1]");
  EXPECT_EQ(show(made.doc, "Root/Threads/0/F/V/R"), "[0 0 2 2]");
  EXPECT_EQ(show(made.doc, "Root/Pages/Kids/0/B/0/R"), "[0 0 1 1]");
  EXPECT_EQ(show(made.doc, "Root/Pages/Kids/1/B/0/R"), "[0 0 2 2]");
  sound(made.doc);
}

/* The format asks for a reference; a dictionary written in the trailer is
 * carried as an object of its own. */
TEST(Document, AnInfoWrittenInTheTrailerComesToo) {
  string bytes = documented();
  const string named = " /Info 65 0 R";
  const size_t at = bytes.rfind(named);
  ASSERT_NE(at, string::npos);
  bytes.replace(at, named.size(), " /Info <</Title (Direct)>>");
  Loaded source(bytes, false);
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc), GPDF_OK);
  EXPECT_EQ(show(made.doc, "Info/Title"), "(Direct)");
  sound(made.doc);
}

TEST(Document, APageAloneTakesWhatIsAboutIt) {
  Loaded source(documented());
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc, {0}), GPDF_OK);
  EXPECT_EQ(show(made.doc, "Info/Title"), "(Source)");
  /* The open action leads to the page left, and the other actions are of the
   * whole document. */
  EXPECT_EQ(show(made.doc, "Root/OpenAction"), "none");
  EXPECT_EQ(show(made.doc, "Root/AA"), "none");
  EXPECT_TRUE(reported(made.doc, GPDF_DIAG_IMPORT_ACTION));
  EXPECT_EQ(show(made.doc, "Root/ViewerPreferences/PrintPageRange"), "none");
  EXPECT_TRUE(reported(made.doc, GPDF_DIAG_IMPORT_VIEWER));
  /* The page has a field, so the scripts that may compute it come. */
  EXPECT_EQ(tree(made.doc, "Root/Names/JavaScript"), "init");
  /* The thread keeps the bead on this page, which is its own neighbor. */
  EXPECT_TRUE(reported(made.doc, GPDF_DIAG_IMPORT_THREAD));
  EXPECT_EQ(show(made.doc, "Root/Threads/0/F/N/R"), "[0 0 1 1]");
  EXPECT_EQ(items(made.doc, "Root/Pages/Kids/0/B"), 1u);
  sound(made.doc);
}

TEST(Document, TheDestinationsStandsWhereThereIsOne) {
  Loaded first(documented());
  Loaded second(documented());
  Made made;
  ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK);
  ASSERT_EQ(import(made.doc, 2, second.doc), GPDF_OK);
  EXPECT_TRUE(reported(made.doc, GPDF_DIAG_IMPORT_METADATA));
  EXPECT_TRUE(reported(made.doc, GPDF_DIAG_IMPORT_OUTPUT_INTENT));
  EXPECT_TRUE(reported(made.doc, GPDF_DIAG_IMPORT_ACTION));
  /* Preferences that agree are no loss; a page range names other pages. */
  EXPECT_FALSE(reported(made.doc, GPDF_DIAG_IMPORT_XFA));
  EXPECT_EQ(page_named(made.doc, "Root/OpenAction/D/0"), 1u);
  EXPECT_EQ(tree(made.doc, "Root/Names/JavaScript"), "init init_2");
  EXPECT_EQ(items(made.doc, "Root/Threads"), 2u);
  EXPECT_EQ(page_named(made.doc, "Root/Threads/1/F/P"), 2u);
  EXPECT_EQ(items(made.doc, "Root/OutputIntents"), 1u);
  sound(made.doc);
}

TEST(Document, APageRangeDoesNotComeAfterOtherPages) {
  Loaded plain(file(rich()));
  Loaded source(documented());
  Made made;
  ASSERT_EQ(import(made.doc, 0, plain.doc), GPDF_OK);
  ASSERT_EQ(import(made.doc, 2, source.doc), GPDF_OK);
  EXPECT_EQ(show(made.doc, "Root/ViewerPreferences/HideToolbar"), "true");
  EXPECT_EQ(show(made.doc, "Root/ViewerPreferences/PrintPageRange"), "none");
  EXPECT_TRUE(reported(made.doc, GPDF_DIAG_IMPORT_VIEWER));
}

TEST(Document, AnOpenActionByPageNumberComesWithItsPage) {
  std::map<int, string> objects = rich();
  add(objects, 1, "/OpenAction [1 /Fit]");
  Loaded source(file(objects));
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc), GPDF_OK);
  EXPECT_EQ(page_named(made.doc, "Root/OpenAction/0"), 1u);
  Made part;
  ASSERT_EQ(import(part.doc, 0, source.doc, {0}), GPDF_OK);
  EXPECT_EQ(show(part.doc, "Root/OpenAction"), "none");
  EXPECT_TRUE(reported(part.doc, GPDF_DIAG_IMPORT_ACTION));
}

TEST(Document, ScriptsAreKeptOrRefusedAsAsked) {
  Loaded first(documented());
  Loaded second(documented());
  Made made;
  ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK);
  GPDF_ImportOptions options = {};
  options.scripts = GPDF_COLLISION_REFUSE;
  EXPECT_EQ(
      import(made.doc, 2, second.doc, {}, &options), GPDF_ERR_INVALID);
  EXPECT_EQ(pages(made.doc), 2u);
  options.scripts = GPDF_COLLISION_KEEP;
  ASSERT_EQ(import(made.doc, 2, second.doc, {}, &options), GPDF_OK);
  EXPECT_EQ(tree(made.doc, "Root/Names/JavaScript"), "init");
}

TEST(Document, AFontTwoFormsNameForDifferentThingsIsRenamed) {
  Loaded first(documented("/Helvetica"));
  Loaded second(documented("/Courier"));
  Made made;
  ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK);
  ASSERT_EQ(import(made.doc, 2, second.doc), GPDF_OK);
  EXPECT_EQ(show(made.doc, "Root/AcroForm/DR/Font/Helv/BaseFont"),
      "/Helvetica");
  EXPECT_EQ(show(made.doc, "Root/AcroForm/DR/Font/Helv_2/BaseFont"),
      "/Courier");
  EXPECT_EQ(show(made.doc, "Root/AcroForm/Fields/0/DA"),
      "(/Helv 9 Tf 1 0 0 rg)");
  EXPECT_EQ(show(made.doc, "Root/AcroForm/Fields/2/DA"),
      "(/Helv_2 9 Tf 1 0 0 rg)");
  /* The second field had none of its own: the form's, renamed. */
  EXPECT_EQ(show(made.doc, "Root/AcroForm/Fields/3/DA"),
      "(/Helv_2 0 Tf 0 g)");
  sound(made.doc);

  /* One that is the same in both stands for both. */
  Made same;
  ASSERT_EQ(import(same.doc, 0, first.doc), GPDF_OK);
  Loaded again(documented("/Helvetica"));
  ASSERT_EQ(import(same.doc, 2, again.doc), GPDF_OK);
  EXPECT_EQ(show(same.doc, "Root/AcroForm/DR/Font/Helv_2"), "none");
}

/** documented() whose font's file is the stream given. */
string embedded(const string & stream_object) {
  std::map<int, string> o = rich();
  add(o, 16, "/FontFile 80 0 R");
  o[80] = stream_object;
  return file(o);
}

TEST(Document, ResourcesWithStreamsAreComparedByWhatTheyHold) {
  const string plain = "<</Length 3>>\nstream\nabc\nendstream";
  const struct {
    string other;
    bool renamed;
  } cases[] = {
      {plain, false},
      /* The same bytes written another way. */
      {"<</Length 7 /Filter /ASCIIHexDecode>>\nstream\n616263>\nendstream",
          false},
      {"<</Length 3>>\nstream\nabd\nendstream", true},
      {"<</Length 3 /Length1 3>>\nstream\nabc\nendstream", true},
      {"<</Length 3 /Filter /DCTDecode>>\nstream\nabc\nendstream", true},
  };
  for (const auto & c : cases) {
    Loaded first(embedded(plain));
    Loaded second(embedded(c.other));
    Made made;
    ASSERT_EQ(import(made.doc, 0, first.doc), GPDF_OK) << c.other;
    ASSERT_EQ(import(made.doc, 2, second.doc), GPDF_OK) << c.other;
    EXPECT_EQ(show(made.doc, "Root/AcroForm/DR/Font/Helv_2") != "none",
        c.renamed)
        << c.other;
  }
}

TEST(Document, AnXfaFormComesOnlyAsTheOnlyForm) {
  Loaded source(documented("/Helvetica", "/XFA (form)"));
  Made alone;
  ASSERT_EQ(import(alone.doc, 0, source.doc), GPDF_OK);
  EXPECT_EQ(show(alone.doc, "Root/AcroForm/XFA"), "(form)");
  EXPECT_FALSE(reported(alone.doc, GPDF_DIAG_IMPORT_XFA));

  Loaded first(documented());
  Made joined;
  ASSERT_EQ(import(joined.doc, 0, first.doc), GPDF_OK);
  ASSERT_EQ(import(joined.doc, 2, source.doc), GPDF_OK);
  EXPECT_EQ(show(joined.doc, "Root/AcroForm/XFA"), "none");
  EXPECT_TRUE(reported(joined.doc, GPDF_DIAG_IMPORT_XFA));
}

TEST(Document, PagesOfAnEncryptedFileSayTheyAreNowInClear) {
  std::ifstream in("tests/data/crypt/r6-empty-user.pdf", std::ios::binary);
  std::ostringstream bytes;
  bytes << in.rdbuf();
  Loaded source(bytes.str());
  Made made;
  ASSERT_EQ(import(made.doc, 0, source.doc), GPDF_OK);
  EXPECT_TRUE(reported(made.doc, GPDF_DIAG_IMPORT_DECRYPTED));
  EXPECT_FALSE(gpdf_doc_is_encrypted(made.doc));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

TEST(Assemble, TheHeaderVersionIsStatedAndWritten) {
  Made made;
  EXPECT_EQ(gpdf_doc_set_header_version(made.doc, 1, 4), GPDF_OK);
  unsigned major = 0;
  unsigned minor = 0;
  EXPECT_EQ(gpdf_doc_header_version(made.doc, &major, &minor), GPDF_OK);
  EXPECT_EQ(major, 1u);
  EXPECT_EQ(minor, 4u);
  EXPECT_EQ(saved(made.doc).substr(0, 8), "%PDF-1.4");
  EXPECT_EQ(gpdf_doc_set_header_version(made.doc, 2, 0), GPDF_OK);
  EXPECT_EQ(saved(made.doc).substr(0, 8), "%PDF-2.0");
  EXPECT_EQ(gpdf_doc_set_header_version(made.doc, 1, 8), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_header_version(made.doc, 2, 1), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_header_version(made.doc, 0, 4), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_header_version(nullptr, 1, 4), GPDF_ERR_INVALID);
}
