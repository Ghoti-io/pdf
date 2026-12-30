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
 * A form's fields: read with what they inherit, set, and exchanged.
 */

#include "../files.hpp"

#include <gtest/gtest.h>

using namespace files;

namespace {

/*
 * A form with a field of each kind.  Objects: 4 a group of two text fields
 * (5, 6), 7 a check box, 8 a radio group (9, 10), 11 a list, 12 a combo, 13 a
 * push button, 14 a signature; 15 the states' appearance.
 */
string form(const string & extra = "") {
  const string widget = "/Type /Annot /Subtype /Widget /Rect [0 0 5 5]";
  const string states = "/AP <</N <</Yes 15 0 R /Off 15 0 R>>>> /AS /Off";
  return file(
      {"<</Type /Catalog /Pages 2 0 R /AcroForm <</Fields [4 0 R 7 0 R 8 0 R "
       "11 0 R 12 0 R 13 0 R 14 0 R] /DA (/Helv 0 Tf 0 g)" +
              extra + ">>>>",
          PAGES, PAGE,
          "<</T (person) /FT /Tx /Ff 2 /Kids [5 0 R 6 0 R]>>",
          "<</T (name) /Parent 4 0 R " + widget +
              " /V (Ada) /DV (nobody) /MaxLen 8 /TU (Your name) "
              "/AP <</N 15 0 R>>>>",
          "<</T (note) /Parent 4 0 R /Ff 4096 /Q 1 /Kids [<<" + widget +
              ">>]>>",
          "<</T (agree) /FT /Btn " + widget + " " + states + " /V /Off>>",
          "<</T (size) /FT /Btn /Ff 32768 /Opt [(small) (large)] "
          "/Kids [9 0 R 10 0 R]>>",
          "<<" + widget + " /AS /Off /AP <</N <</0 15 0 R /Off 15 0 R>>>>>>",
          "<<" + widget + " /AS /Off /AP <</N <</1 15 0 R /Off 15 0 R>>>>>>",
          "<</T (colors) /FT /Ch /Ff 2097152 /Opt [(r) [(g) (Green)] (b)] " +
              widget + " /V [(r)] /I [0]>>",
          "<</T (fruit) /FT /Ch /Ff 393216 /Opt [(apple) (pear)] " + widget +
              ">>",
          "<</T (go) /FT /Btn /Ff 65536 " + widget + ">>",
          "<</T (seal) /FT /Sig " + widget + ">>",
          stream("/Type /XObject /Subtype /Form /BBox [0 0 5 5]", "")});
}

GPDF_Field field(Loaded & l, const string & name) {
  size_t index = SIZE_MAX;
  GPDF_Field out = {};
  EXPECT_EQ(gpdf_doc_field_find(l.doc, name.c_str(), &index), GPDF_OK);
  EXPECT_EQ(gpdf_doc_field(l.doc, index, &out), GPDF_OK) << name;
  return out;
}

string values(Loaded & l, const string & name) {
  GPDF_Field f = field(l, name);
  string out;
  for (size_t i = 0; i < f.value_count; i++) {
    out += (i ? "," : "") + string(f.values[i]);
  }
  return out;
}

GPDF_Result set(
    Loaded & l, const string & name, std::vector<const char *> to) {
  size_t index = SIZE_MAX;
  EXPECT_EQ(gpdf_doc_field_find(l.doc, name.c_str(), &index), GPDF_OK);
  return gpdf_doc_field_set(l.doc, index, to.data(), to.size());
}

string exported(Loaded & l, GPDF_FormFormat format) {
  GPDF_Decoded out = {};
  EXPECT_EQ(gpdf_doc_form_export(l.doc, format, nullptr, &out), GPDF_OK);
  string s(reinterpret_cast<char *>(out.data), out.length);
  gpdf_decoded_clear(&out, nullptr);
  return s;
}

GPDF_FormImport imported(
    Loaded & l, const string & data, GPDF_Result expected = GPDF_OK) {
  GPDF_FormImport report = {};
  EXPECT_EQ(
      gpdf_doc_form_import(l.doc, data.data(), data.size(), &report),
      expected)
      << data;
  return report;
}

TEST(Form, ReadsEveryFieldWithWhatItInherits) {
  Loaded l(form());
  size_t count = 0;
  ASSERT_EQ(gpdf_doc_field_count(l.doc, &count), GPDF_OK);
  EXPECT_EQ(count, 8u);
  GPDF_Field name = field(l, "person.name");
  EXPECT_EQ(name.type, GPDF_FIELD_TEXT);
  EXPECT_EQ(name.flags, 2u);
  EXPECT_EQ(text(name.partial_name), "name");
  EXPECT_EQ(text(name.alternate_name), "Your name");
  EXPECT_EQ(name.max_length, 8u);
  EXPECT_EQ(text(name.default_appearance), "/Helv 0 Tf 0 g");
  EXPECT_EQ(values(l, "person.name"), "Ada");
  ASSERT_EQ(name.widget_count, 1u);
  EXPECT_EQ(name.widgets[0].ref.number, 5u);
  GPDF_Field note = field(l, "person.note");
  EXPECT_EQ(note.flags, 4096u);
  EXPECT_EQ(note.quadding, 1);
  ASSERT_EQ(note.widget_count, 1u);
  EXPECT_EQ(note.widgets[0].ref.number, 0u);
  GPDF_Field size = field(l, "size");
  EXPECT_EQ(size.type, GPDF_FIELD_RADIO);
  ASSERT_EQ(size.widget_count, 2u);
  EXPECT_EQ(text(size.widgets[1].on_state), "1");
  ASSERT_EQ(size.option_count, 2u);
  EXPECT_EQ(text(size.options[1].export_value), "large");
  GPDF_Field colors = field(l, "colors");
  EXPECT_EQ(colors.type, GPDF_FIELD_LIST);
  EXPECT_EQ(text(colors.options[1].export_value), "g");
  EXPECT_EQ(text(colors.options[1].label), "Green");
  EXPECT_EQ(field(l, "fruit").type, GPDF_FIELD_COMBO);
  EXPECT_EQ(field(l, "agree").type, GPDF_FIELD_CHECK_BOX);
  EXPECT_EQ(field(l, "go").type, GPDF_FIELD_PUSH_BUTTON);
  EXPECT_EQ(field(l, "seal").type, GPDF_FIELD_SIGNATURE);
  size_t none = 0;
  ASSERT_EQ(gpdf_doc_field_find(l.doc, "person", &none), GPDF_OK);
  EXPECT_EQ(none, SIZE_MAX);
}

TEST(Form, ADocumentWithNoFormHasNoFields) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE}));
  GPDF_FormInfo info = {};
  size_t count = 7;
  ASSERT_EQ(gpdf_doc_form_info(l.doc, &info), GPDF_OK);
  EXPECT_FALSE(info.present);
  ASSERT_EQ(gpdf_doc_field_count(l.doc, &count), GPDF_OK);
  EXPECT_EQ(count, 0u);
}

TEST(Form, ATreeThatReturnsToItselfEnds) {
  Loaded l(file(
      {"<</Type /Catalog /Pages 2 0 R /AcroForm <</Fields [4 0 R]>>>>", PAGES,
          PAGE, "<</T (a) /FT /Tx /Kids [4 0 R]>>"}));
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_field_count(l.doc, &count), GPDF_OK);
  EXPECT_TRUE(l.reported(GPDF_DIAG_TREE_CYCLE));
}

TEST(Form, AWidgetThatRepeatsItsFieldsNameIsAWidget) {
  Loaded l(file(
      {"<</Type /Catalog /Pages 2 0 R /AcroForm <</Fields [4 0 R]>>>>", PAGES,
          PAGE, "<</T (g) /FT /Btn /Ff 32768 /Kids [5 0 R 6 0 R]>>",
          "<</T (g) /Subtype /Widget /AP <</N <</one null /Off null>>>>>>",
          "<</T (g) /Subtype /Widget /AP <</N <</two null /Off null>>>>>>"}));
  size_t count = 0;
  ASSERT_EQ(gpdf_doc_field_count(l.doc, &count), GPDF_OK);
  ASSERT_EQ(count, 1u);
  GPDF_Field f = field(l, "g");
  ASSERT_EQ(f.widget_count, 2u);
  EXPECT_EQ(text(f.widgets[1].on_state), "two");
}

TEST(Form, SettingATextRemovesItsDrawingAndAsksForOne) {
  Loaded l(form());
  ASSERT_EQ(set(l, "person.name", {"Grace"}), GPDF_OK);
  EXPECT_EQ(values(l, "person.name"), "Grace");
  GPDF_FormInfo info = {};
  ASSERT_EQ(gpdf_doc_form_info(l.doc, &info), GPDF_OK);
  EXPECT_TRUE(info.need_appearances);
  EXPECT_EQ(gpdf_dictionary_find(
                field(l, "person.name").dictionary, "AP"),
      nullptr);
  Loaded again(saved(l));
  EXPECT_EQ(values(again, "person.name"), "Grace");
  ASSERT_EQ(set(l, "person.name", {}), GPDF_OK);
  EXPECT_EQ(values(l, "person.name"), "");
}

TEST(Form, AValueAFieldDoesNotTakeIsRefused) {
  Loaded l(form());
  EXPECT_EQ(set(l, "person.name", {"nine char"}), GPDF_ERR_INVALID);
  /* Eight code points in ten bytes. */
  EXPECT_EQ(set(l, "person.name", {"\xC3\xA9\xC3\xA9" "abcdef"}), GPDF_OK);
  EXPECT_EQ(set(l, "person.name", {"a", "b"}), GPDF_ERR_INVALID);
  EXPECT_EQ(set(l, "colors", {"Green"}), GPDF_ERR_INVALID);
  EXPECT_EQ(set(l, "agree", {"Maybe"}), GPDF_ERR_INVALID);
  EXPECT_EQ(set(l, "go", {"x"}), GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(set(l, "seal", {"x"}), GPDF_ERR_UNSUPPORTED);
  EXPECT_FALSE(gpdf_doc_field_set(l.doc, 99, nullptr, 0) == GPDF_OK);
}

TEST(Form, ACheckBoxAndARadioTurnTheirWidgets) {
  Loaded l(form());
  auto state = [&](uint32_t number) {
    const GPDF_Object * o = nullptr;
    const uint8_t * bytes = nullptr;
    size_t length = 0;
    EXPECT_EQ(gpdf_doc_resolve(l.doc, {number, 0}, &o), GPDF_OK);
    EXPECT_EQ(gpdf_object_name(
                  gpdf_dictionary_find(o, "AS"), &bytes, &length),
        GPDF_OK);
    return string(reinterpret_cast<const char *>(bytes), length);
  };
  ASSERT_EQ(set(l, "agree", {"Yes"}), GPDF_OK);
  EXPECT_EQ(values(l, "agree"), "Yes");
  EXPECT_EQ(state(7), "Yes");
  ASSERT_EQ(set(l, "agree", {}), GPDF_OK);
  EXPECT_EQ(values(l, "agree"), "Off");
  EXPECT_EQ(state(7), "Off");
  /* By an option's export value, and by a widget's state. */
  ASSERT_EQ(set(l, "size", {"large"}), GPDF_OK);
  EXPECT_EQ(values(l, "size"), "1");
  EXPECT_EQ(state(9), "Off");
  EXPECT_EQ(state(10), "1");
  ASSERT_EQ(set(l, "size", {"0"}), GPDF_OK);
  EXPECT_EQ(state(9), "0");
  EXPECT_EQ(state(10), "Off");
  GPDF_FormInfo info = {};
  ASSERT_EQ(gpdf_doc_form_info(l.doc, &info), GPDF_OK);
  EXPECT_FALSE(info.need_appearances);
}

TEST(Form, AChoiceTakesItsOptionsAndSaysWhich) {
  Loaded l(form());
  ASSERT_EQ(set(l, "colors", {"b", "r"}), GPDF_OK);
  EXPECT_EQ(values(l, "colors"), "b,r");
  const GPDF_Object * chosen =
      gpdf_dictionary_find(field(l, "colors").dictionary, "I");
  ASSERT_EQ(gpdf_array_count(chosen), 2u);
  int64_t first = -1;
  ASSERT_EQ(gpdf_object_integer(gpdf_array_get(chosen, 0), &first), GPDF_OK);
  EXPECT_EQ(first, 0);
  ASSERT_EQ(set(l, "fruit", {"quince"}), GPDF_OK); /* It is editable. */
  EXPECT_EQ(values(l, "fruit"), "quince");
}

TEST(Form, AValueFromTheFieldItselfMayBeGivenBack) {
  Loaded l(form());
  GPDF_Field name = field(l, "person.name");
  size_t index = 0;
  ASSERT_EQ(gpdf_doc_field_find(l.doc, "person.name", &index), GPDF_OK);
  ASSERT_EQ(gpdf_doc_field_set(l.doc, index, name.defaults, 1), GPDF_OK);
  EXPECT_EQ(values(l, "person.name"), "nobody");
}

TEST(Form, AFormWrittenInTheCatalogOrApartIsChanged) {
  Loaded l(file(
      {"<</Type /Catalog /Pages 2 0 R /AcroForm 4 0 R>>", PAGES, PAGE,
          "<</Fields [5 0 R]>>", "<</T (a) /FT /Tx>>"}));
  ASSERT_EQ(set(l, "a", {"x"}), GPDF_OK);
  GPDF_FormInfo info = {};
  ASSERT_EQ(gpdf_doc_form_info(l.doc, &info), GPDF_OK);
  EXPECT_TRUE(info.need_appearances);
}

TEST(Form, ExportsNestedAndReadsItsOwnBack) {
  for (GPDF_FormFormat format : {GPDF_FORM_FDF, GPDF_FORM_XFDF}) {
    Loaded l(form());
    ASSERT_EQ(set(l, "person.name", {"<&\">\xC3\xA9"}), GPDF_OK);
    ASSERT_EQ(set(l, "person.note", {"one\r\ntwo\t(3)\\"}), GPDF_OK);
    ASSERT_EQ(set(l, "agree", {"Yes"}), GPDF_OK);
    ASSERT_EQ(set(l, "colors", {"b", "g"}), GPDF_OK);
    const string data = exported(l, format);
    EXPECT_FALSE(holds(data, "seal")) << data;
    EXPECT_FALSE(holds(data, "(go)")) << data;
    Loaded other(form());
    GPDF_FormImport report = imported(other, data);
    /* person.name, person.note, agree and colors have values. */
    EXPECT_EQ(report.set, 4u) << data;
    EXPECT_EQ(report.unknown, 0u);
    EXPECT_EQ(report.refused, 0u);
    EXPECT_EQ(values(other, "person.name"), "<&\">\xC3\xA9") << data;
    EXPECT_EQ(values(other, "person.note"), "one\r\ntwo\t(3)\\") << data;
    EXPECT_EQ(values(other, "agree"), "Yes");
    EXPECT_EQ(values(other, "colors"), "b,g");
  }
}

TEST(Form, AFieldMarkedNotToExportIsNot) {
  Loaded l(file(
      {"<</Type /Catalog /Pages 2 0 R /AcroForm <</Fields [4 0 R 5 0 R]>>>>",
          PAGES, PAGE, "<</T (kept) /FT /Tx /V (1)>>",
          "<</T (secret) /FT /Tx /Ff 4 /V (2)>>"}));
  const string data = exported(l, GPDF_FORM_XFDF);
  EXPECT_TRUE(holds(data, "kept"));
  EXPECT_FALSE(holds(data, "secret"));
}

TEST(Form, WhatXmlCannotCarryIsNotWrittenShort) {
  Loaded l(form());
  ASSERT_EQ(set(l, "person.name", {"a\x01"}), GPDF_OK);
  GPDF_Decoded out = {};
  EXPECT_EQ(gpdf_doc_form_export(l.doc, GPDF_FORM_XFDF, nullptr, &out),
      GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(out.data, nullptr);
  const string data = exported(l, GPDF_FORM_FDF);
  Loaded other(form());
  imported(other, data);
  EXPECT_EQ(values(other, "person.name"), "a\x01") << data;
}

TEST(Form, ImportCountsWhatItCannotApply) {
  Loaded l(form());
  GPDF_FormImport report = imported(l,
      "\xEF\xBB\xBF<?xml version=\"1.0\"?><xfdf "
      "xmlns=\"http://ns.adobe.com/xfdf/\"><fields>"
      "<field name=\"nobody\"><value>1</value></field>"
      "<field name=\"agree\"><value>Perhaps</value></field>"
      "<field name=\"person\"><field name=\"name\"><value>Lin</value></field>"
      "</field><field><value>unnamed</value></field></fields></xfdf>");
  EXPECT_EQ(report.set, 1u);
  EXPECT_EQ(report.unknown, 1u);
  EXPECT_EQ(report.refused, 1u);
  EXPECT_EQ(values(l, "person.name"), "Lin");
}

TEST(Form, ReadsFdfWithItsFieldsApart) {
  Loaded l(form());
  GPDF_FormImport report = imported(l,
      "%FDF-1.2\n1 0 obj\n<</FDF 2 0 R>>\nendobj\n"
      "2 0 obj\n<</Fields 3 0 R>>\nendobj\n"
      "3 0 obj\n[<</T (person) /Kids [4 0 R]>> <</T (agree) /V /Yes>>]\n"
      "endobj\n4 0 obj\n<</T (name) /V <FEFF0041>>>\nendobj\n"
      "trailer\n<</Root 1 0 R>>\n%%EOF\n");
  EXPECT_EQ(report.set, 2u);
  EXPECT_EQ(values(l, "person.name"), "A");
  EXPECT_EQ(values(l, "agree"), "Yes");
}

TEST(Form, DataThatIsNeitherIsRefused) {
  Loaded l(form());
  imported(l, "name=value", GPDF_ERR_FORMAT);
  imported(l, "<html/>", GPDF_ERR_FORMAT);
  imported(l, "<xfdf", GPDF_ERR_CORRUPT);
  imported(l, "%FDF-1.2\n%%EOF\n", GPDF_ERR_CORRUPT);
  /* A document type's entities are never expanded. */
  GPDF_FormImport report = {};
  const string typed =
      "<!DOCTYPE xfdf [<!ENTITY a \"b\">]><xfdf><fields><field "
      "name=\"person\"><field name=\"name\"><value>&a;</value></field>"
      "</field></fields></xfdf>";
  (void)gpdf_doc_form_import(l.doc, typed.data(), typed.size(), &report);
  EXPECT_NE(values(l, "person.name"), "b");
  /* A tree of fields that returns to itself. */
  imported(l,
      "%FDF-1.2\n1 0 obj\n<</FDF <</Fields [2 0 R]>>>>\nendobj\n"
      "2 0 obj\n<</T (a) /Kids [2 0 R]>>\nendobj\n",
      GPDF_ERR_LIMIT);
}

GPDF_NewField a_field(const char * name, GPDF_FieldType type,
    const GPDF_NewWidget * widgets, size_t count) {
  GPDF_NewField f = {};
  f.name = name;
  f.type = type;
  f.widgets = widgets;
  f.widget_count = count;
  return f;
}

/* Two pages, the second written inside the tree's root. */
string two_pages() {
  return file({"<</Type /Catalog /Pages 2 0 R>>",
      "<</Type /Pages /Kids [3 0 R <</Type /Page /MediaBox [0 0 9 9]>>] "
      "/Count 2>>",
      PAGE});
}

TEST(Form, MakesFieldsAndReadsThemBack) {
  Loaded l(two_pages());
  const GPDF_NewWidget one[] = {{0, {1, 1, 9, 4}, nullptr}};
  const GPDF_NewWidget two[] = {
      {0, {1, 5, 3, 7}, "small"}, {1, {1, 5, 3, 7}, "large"}};
  const char * options[] = {"a", "b"};
  size_t index = 99;
  GPDF_NewField name = a_field("name", GPDF_FIELD_TEXT, one, 1);
  name.max_length = 5;
  name.alternate_name = "Who";
  ASSERT_EQ(gpdf_doc_field_add(l.doc, &name, &index), GPDF_OK);
  EXPECT_EQ(index, 0u);
  GPDF_NewField agree = a_field("agree", GPDF_FIELD_CHECK_BOX, one, 1);
  ASSERT_EQ(gpdf_doc_field_add(l.doc, &agree, nullptr), GPDF_OK);
  GPDF_NewField size = a_field("size", GPDF_FIELD_RADIO, two, 2);
  ASSERT_EQ(gpdf_doc_field_add(l.doc, &size, nullptr), GPDF_OK);
  GPDF_NewField pick = a_field("pick", GPDF_FIELD_LIST, one, 1);
  pick.options = options;
  pick.option_count = 2;
  pick.flags = GPDF_FIELD_MULTI_SELECT;
  ASSERT_EQ(gpdf_doc_field_add(l.doc, &pick, nullptr), GPDF_OK);
  GPDF_NewField combo = a_field("combo", GPDF_FIELD_COMBO, one, 1);
  combo.options = options;
  combo.option_count = 2;
  ASSERT_EQ(gpdf_doc_field_add(l.doc, &combo, nullptr), GPDF_OK);

  ASSERT_EQ(set(l, "name", {"Ada"}), GPDF_OK);
  ASSERT_EQ(set(l, "agree", {"Yes"}), GPDF_OK);
  ASSERT_EQ(set(l, "size", {"large"}), GPDF_OK);
  ASSERT_EQ(set(l, "pick", {"a", "b"}), GPDF_OK);
  const string written = saved(l);
  Loaded again(written);
  EXPECT_EQ(values(again, "name"), "Ada");
  EXPECT_EQ(field(again, "name").max_length, 5u);
  EXPECT_EQ(text(field(again, "name").alternate_name), "Who");
  EXPECT_EQ(values(again, "agree"), "Yes");
  EXPECT_EQ(values(again, "size"), "large");
  EXPECT_EQ(values(again, "pick"), "a,b");
  EXPECT_EQ(field(again, "combo").type, GPDF_FIELD_COMBO);
  EXPECT_EQ(field(again, "size").widget_count, 2u);
  EXPECT_TRUE(holds(written, "/Helvetica"));
  EXPECT_TRUE(holds(written, "q 0 g 1.600 0.600 4.800 1.800 re f Q"))
      << written;
  size_t annots = 0;
  ASSERT_EQ(gpdf_doc_annotation_count(again.doc, 1, &annots), GPDF_OK);
  EXPECT_EQ(annots, 1u);
}

TEST(Form, AFieldThatIsNotOfTheFormIsNotMade) {
  Loaded l(two_pages());
  const GPDF_NewWidget good[] = {{0, {1, 1, 9, 4}, nullptr}};
  const GPDF_NewWidget off[] = {{0, {1, 1, 9, 4}, "Off"}};
  const GPDF_NewWidget flat[] = {{0, {1, 1, 1, 4}, nullptr}};
  const GPDF_NewWidget away[] = {{2, {1, 1, 9, 4}, nullptr}};
  for (const GPDF_NewField & f : {a_field("a.b", GPDF_FIELD_TEXT, good, 1),
           a_field("", GPDF_FIELD_TEXT, good, 1),
           a_field("a", GPDF_FIELD_TEXT, good, 0),
           a_field("a", GPDF_FIELD_TEXT, flat, 1),
           a_field("a", GPDF_FIELD_TEXT, away, 1),
           a_field("a", GPDF_FIELD_CHECK_BOX, off, 1),
           a_field("a", GPDF_FIELD_RADIO, good, 1),
           a_field("a", GPDF_FIELD_UNKNOWN, good, 1)}) {
    EXPECT_EQ(gpdf_doc_field_add(l.doc, &f, nullptr), GPDF_ERR_INVALID)
        << f.name << " " << f.type;
  }
  /* A signature's field is its one widget, which may have no size. */
  const GPDF_NewWidget two[] = {{0, {0, 0, 0, 0}, nullptr},
      {0, {0, 0, 0, 0}, nullptr}};
  GPDF_NewField seal = a_field("a", GPDF_FIELD_SIGNATURE, two, 2);
  EXPECT_EQ(gpdf_doc_field_add(l.doc, &seal, nullptr), GPDF_ERR_INVALID);
  EXPECT_FALSE(gpdf_doc_is_changed(l.doc));
  GPDF_NewField a = a_field("a", GPDF_FIELD_TEXT, good, 1);
  ASSERT_EQ(gpdf_doc_field_add(l.doc, &a, nullptr), GPDF_OK);
  EXPECT_EQ(gpdf_doc_field_add(l.doc, &a, nullptr), GPDF_ERR_INVALID);
}

TEST(Form, AnnotationsGoOntoAPageWrittenInTheTree) {
  Loaded l(two_pages());
  GPDF_Annotation a = {};
  a.type = GPDF_ANNOT_REDACT;
  a.rect = {1, 1, 5, 5};
  a.contents = "gone";
  ASSERT_EQ(gpdf_doc_annotation_add(l.doc, 1, &a,
                GPDF_ANNOT_SET_RECT | GPDF_ANNOT_SET_CONTENTS, nullptr),
      GPDF_OK);
  /* What was read may be written back. */
  GPDF_Annotation read = {};
  ASSERT_EQ(gpdf_doc_annotation(l.doc, 1, 0, &read), GPDF_OK);
  ASSERT_EQ(gpdf_doc_annotation_set(
                l.doc, 1, 0, &read, GPDF_ANNOT_SET_CONTENTS),
      GPDF_OK);
  Loaded again(saved(l));
  size_t pages = 0;
  ASSERT_EQ(gpdf_doc_page_count(again.doc, &pages), GPDF_OK);
  EXPECT_EQ(pages, 2u);
  GPDF_Annotation back = {};
  ASSERT_EQ(gpdf_doc_annotation(again.doc, 1, 0, &back), GPDF_OK);
  EXPECT_EQ(back.type, GPDF_ANNOT_REDACT);
  EXPECT_EQ(text(back.contents), "gone");
  ASSERT_EQ(gpdf_doc_annotation_remove(l.doc, 1, 0), GPDF_OK);
}

bool choose(Loaded & l) {
  const char * to[] = {"b"};
  size_t index = SIZE_MAX;
  return gpdf_doc_field_find(l.doc, "colors", &index) == GPDF_OK &&
      gpdf_doc_field_set(l.doc, index, to, 1) == GPDF_OK;
}

bool made(Loaded & l) {
  const GPDF_NewWidget w[] = {{0, {1, 1, 9, 4}, "v"}};
  GPDF_NewField f = a_field("new", GPDF_FIELD_RADIO, w, 1);
  return gpdf_doc_field_add(l.doc, &f, nullptr) == GPDF_OK;
}

TEST(Form, EveryAllocationMayFail) {
  for (int after = 0; after < 6000; after++) {
    Failing failing;
    failing.left = static_cast<size_t>(after);
    bool done = false;
    {
      Loaded l(form(), &failing.allocator);
      GPDF_Decoded out = {};
      GPDF_FormImport report = {};
      const string data =
          "<xfdf><fields><field name=\"agree\"><value>Yes</value></field>"
          "</fields></xfdf>";
      if (l.result == GPDF_OK &&
          gpdf_doc_form_import(l.doc, data.data(), data.size(), &report) ==
              GPDF_OK &&
          choose(l) && made(l) &&
          gpdf_doc_form_export(
              l.doc, GPDF_FORM_FDF, &failing.allocator, &out) == GPDF_OK) {
        done = true;
      }
      gpdf_decoded_clear(&out, &failing.allocator);
    }
    EXPECT_EQ(failing.live, 0u) << after;
    if (done) {
      return;
    }
  }
  FAIL() << "it never succeeded";
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
