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
 * Checking a document against PDF/UA-1 and PDF/UA-2.  Each rule is shown a document that
 * breaks it and, where the difference is narrow, one that does not.
 */

#include "../failing.hpp"
#include "../files.hpp"
#include <ghoti.io/pdf/check.h>
#include <map>
#include <set>

using namespace files;

namespace {

const string TITLE =
    "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">T</rdf:li></rdf:Alt>"
    "</dc:title>";
const string PART = "<pdfuaid:part>1</pdfuaid:part>";
const string RECT = "0 0 10 10 re f";
const string TEXT = "BT /F1 12 Tf 10 10 Td (Hi) Tj ET";
const string FONT =
    "/Font <</F1 <</Type /Font /Subtype /Type1 /BaseFont /Helvetica>>>>";

/** One page and what stands around it.  Objects 1 to 7 are the catalog, page
 * tree, page, content, metadata, structure tree root and parent tree; `more`
 * gives objects from 8 on. */
struct Ua {
  string content;
  string resources = FONT;
  string lang = "/Lang (en)";
  string mark = "/MarkInfo <</Marked true>>";
  string view = "/ViewerPreferences <</DisplayDocTitle true>>";
  string tree = "/StructTreeRoot 6 0 R";
  string catalog;
  string xmp = TITLE + PART;
  string page = "/StructParents 0";
  string roots;      // The kids of the structure tree root.
  string role;       // The role map's entries.
  string parents;    // The parent tree's entries.
  std::vector<string> more;

  string build() const {
    const string packet =
        "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf="
        "\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"><rdf:Description "
        "rdf:about=\"\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
        "xmlns:pdfuaid=\"http://www.aiim.org/pdfua/ns/id/\" "
        "xmlns:other=\"http://www.aiim.org/pdfua/ns/id/\">" +
        xmp + "</rdf:Description></rdf:RDF></x:xmpmeta>";
    std::vector<string> objects = {
        "<</Type /Catalog /Pages 2 0 R /Metadata 5 0 R " + lang + " " + mark +
            " " + view + " " + tree + " " + catalog + ">>",
        PAGES,
        "<</Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R "
        "/Resources <<" +
            resources + ">> " + page + ">>",
        stream("", content),
        stream("/Type /Metadata /Subtype /XML", packet),
        "<</Type /StructTreeRoot /K [" + roots + "] /ParentTree 7 0 R "
        "/RoleMap <<" +
            role + ">>>>",
        "<</Nums [" + parents + "]>>"};
    objects.insert(objects.end(), more.begin(), more.end());
    return file(objects, " /ID [<01> <02>]");
  }
};

/** An element; `kids` is the value of its `/K`. */
string element(const string & type, const string & kids = "",
    const string & extra = "") {
  return "<</Type /StructElem /P 6 0 R /S /" + type + " " +
      (kids.empty() ? "" : "/K " + kids + " ") + extra + ">>";
}

/** The tagged document most cases start from: one P holding MCID 0. */
Ua tagged(const string & content, const string & extra = "") {
  Ua d;
  d.content = content;
  d.roots = "8 0 R";
  d.parents = "0 [8 0 R]";
  d.more = {element("P", "0", extra)};
  return d;
}

string marked(const string & inside, const string & properties = "") {
  return "/P <</MCID 0 " + properties + ">> BDC " + inside + " EMC";
}

std::set<string> broken(
    const string & bytes, GPDF_CheckLevel level = GPDF_CHECK_PDFUA_1) {
  Loaded l(bytes);
  std::set<string> out;
  GPDF_CheckReport * report = nullptr;
  EXPECT_EQ(gpdf_check(l.doc, level, &report), GPDF_OK);
  for (size_t i = 0; i < gpdf_check_finding_count(report); i++) {
    GPDF_CheckFinding f = {};
    EXPECT_EQ(gpdf_check_finding(report, i, &f), GPDF_OK);
    out.insert(string(f.rule->clause) + "-" + std::to_string(f.rule->test));
  }
  gpdf_check_report_destroy(report);
  return out;
}

using Rules = std::set<string>;

/** What a tree of elements breaks.  A node is a type, extra entries and
 * kids. */
struct Node {
  string type;
  std::vector<Node> kids;
  string extra;
};

void add(Ua & d, const Node & node, string & refs) {
  const size_t index = d.more.size();
  d.more.push_back("");
  refs += std::to_string(8 + index) + " 0 R ";
  string kids;
  for (const Node & kid : node.kids) {
    add(d, kid, kids);
  }
  d.more[index] = element(
      node.type, kids.empty() ? "" : "[" + kids + "]", node.extra);
}

Rules tree(const std::vector<Node> & nodes, const string & role = "") {
  Ua d;
  d.role = role;
  for (const Node & node : nodes) {
    add(d, node, d.roots);
  }
  return broken(d.build());
}

Node row(std::vector<Node> cells) {
  return {"TR", std::move(cells), ""};
}

Node table(std::vector<Node> rows) {
  return {"Table", std::move(rows), ""};
}

Node cell(const string & type, const string & attributes = "",
    const string & more = "") {
  return {type, {},
      (attributes.empty() ? "" : "/A <</O /Table " + attributes + ">> ") +
          more};
}

TEST(Pdfua, TheRulesAreListed) {
  const size_t count = gpdf_check_rule_count(GPDF_CHECK_PDFUA_1);
  EXPECT_EQ(gpdf_check_rule(GPDF_CHECK_PDFUA_1, count), nullptr);
  std::set<string> names;
  size_t machine = 0;
  for (size_t i = 0; i < count; i++) {
    const GPDF_CheckRule * r = gpdf_check_rule(GPDF_CHECK_PDFUA_1, i);
    ASSERT_NE(r, nullptr);
    EXPECT_TRUE(
        names.insert(string(r->clause) + "-" + std::to_string(r->test)).second)
        << r->clause << " " << r->test;
    machine += r->coverage != GPDF_CHECK_HUMAN;
    EXPECT_EQ(r->coverage == GPDF_CHECK_HUMAN, r->test > 100) << r->clause;
  }
  EXPECT_EQ(machine, 106u);
  EXPECT_EQ(gpdf_check_rule_count(GPDF_CHECK_LEVEL_COUNT), 0u);
}

TEST(Pdfua, AConformingDocument) {
  EXPECT_EQ(broken(tagged(marked(RECT)).build()), Rules{});
  Loaded l(tagged(marked(RECT)).build());
  GPDF_CheckReport * report = nullptr;
  EXPECT_EQ(gpdf_check(nullptr, GPDF_CHECK_PDFUA_1, &report),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_check(l.doc, GPDF_CHECK_PDFUA_1, nullptr), GPDF_ERR_INVALID);
  ASSERT_EQ(gpdf_check(l.doc, GPDF_CHECK_PDFUA_1, &report), GPDF_OK);
  // A rule of PDF/A-2 is not one of this report's standard.
  EXPECT_EQ(gpdf_check_report_add(report, "6.2.11.8", 1, GPDF_Ref{}, 0),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_check_report_add(report, "7.21.8", 1, GPDF_Ref{}, 0),
      GPDF_OK);
  gpdf_check_report_destroy(report);
}

TEST(Pdfua, TaggedAndArtifacts) {
  auto of = [](const string & content) {
    return broken(tagged(content).build());
  };
  EXPECT_EQ(of(RECT), Rules{"7.1-3"});
  EXPECT_EQ(of("0 0 10 10 re W n"), Rules{});
  EXPECT_EQ(of("/Artifact BMC " + RECT + " EMC"), Rules{});
  EXPECT_EQ(of("/P BMC " + RECT + " EMC"), Rules{"7.1-3"});
  EXPECT_EQ(of("/P <</MCID 5>> BDC " + RECT + " EMC"), Rules{"7.1-3"});
  EXPECT_EQ(of("BI /W 1 /H 1 /CS /G /BPC 8 ID x EI"), Rules{"7.1-3"});
  EXPECT_EQ(of(marked("/Artifact BMC " + RECT + " EMC")),
      (Rules{"7.1-1", "7.1-2"}));
  EXPECT_EQ(of("/Artifact BMC " + marked(RECT) + " EMC"), Rules{"7.1-2"});
  // An EMC with no sequence open closes nothing.
  EXPECT_EQ(of("EMC /Artifact BMC " + RECT + " EMC"), Rules{});
  // A sequence never closed marks nothing; an EMC closes the innermost.
  EXPECT_EQ(of("/Artifact BMC " + RECT), Rules{"7.1-3"});
  EXPECT_EQ(of("/Artifact BMC " + marked(RECT)), Rules{});
  EXPECT_EQ(of("/Artifact BMC /Artifact BMC " + RECT + " EMC"), Rules{});
  string deep;
  for (int i = 0; i < 100; i++) {
    deep += "/Artifact BMC ";
  }
  EXPECT_EQ(of(deep + RECT + " EMC"), Rules{});
}

TEST(Pdfua, Forms) {
  // Object 9 is the form.
  auto of = [](const string & content, const string & inside,
                 const string & entries = "") {
    Ua d = tagged(content);
    d.resources += " /XObject <</X 9 0 R>>";
    d.more.push_back(stream(
        "/Type /XObject /Subtype /Form /BBox [0 0 9 9] " + entries, inside));
    return broken(d.build());
  };
  EXPECT_EQ(of("/X Do", RECT), Rules{"7.1-3"});
  EXPECT_EQ(of(marked("/X Do"), RECT), Rules{});
  EXPECT_EQ(of("/Artifact BMC /X Do EMC", RECT), Rules{});
  // What one painting tags, another does not.
  EXPECT_EQ(of(marked("/X Do") + " /X Do", RECT), Rules{"7.1-3"});
  EXPECT_EQ(of(marked("/X Do"), "/Artifact BMC " + RECT + " EMC"),
      (Rules{"7.1-1", "7.1-2"}));
  EXPECT_EQ(of("/Artifact BMC /X Do /X Do EMC", RECT, "/StructParents 1"),
      Rules{"7.20-2"});
  EXPECT_EQ(of("/Artifact BMC /X Do /X Do EMC", RECT), Rules{});
  EXPECT_EQ(of("/Artifact BMC /X Do EMC", RECT, "/StructParents 1"), Rules{});
  // A form that paints itself is read once.
  EXPECT_EQ(of("/Artifact BMC /X Do EMC", "/X Do",
                "/Resources <</XObject <</X 9 0 R>>>>"),
      Rules{});
  EXPECT_EQ(of("/Artifact BMC /X Do EMC", "", "/Ref <</Page 0>>"),
      Rules{"7.20-1"});
}

TEST(Pdfua, AFormTakesItsCallersResources) {
  // Objects 9 and 10 paint object 11, which has no resources, and each gives
  // it another /X: object 12 is an artifact and object 13 is not.
  const string head = "/Type /XObject /Subtype /Form /BBox [0 0 9 9] ";
  const auto caller = [&](const string & x) {
    return stream(head + "/Resources <</XObject <</F 11 0 R /X " + x + ">>>>",
        "/F Do");
  };
  for (const string content : {"/A Do /B Do", "/B Do /A Do"}) {
    Ua d = tagged(content);
    d.resources += " /XObject <</A 9 0 R /B 10 0 R>>";
    d.more.insert(d.more.end(),
        {caller("12 0 R"), caller("13 0 R"), stream(head, "/X Do"),
            stream(head, "/Artifact BMC " + RECT + " EMC"),
            stream(head, RECT)});
    EXPECT_EQ(broken(d.build()), Rules{"7.1-3"}) << content;
  }
}

TEST(Pdfua, Language) {
  auto of = [](Ua d) {
    d.lang = "";
    Rules r = broken(d.build());
    r.erase("7.2-33"); // Every one of these: the title names no language.
    return r;
  };
  EXPECT_EQ(of(tagged(marked(TEXT))), Rules{"7.2-34"});
  EXPECT_EQ(of(tagged(marked(TEXT), "/Lang (en)")), Rules{});
  EXPECT_EQ(of(tagged(marked(TEXT, "/Lang (en)"))), Rules{});
  EXPECT_EQ(of(tagged("/Span <</Lang (en)>> BDC " + marked(TEXT) + " EMC")),
      Rules{});
  EXPECT_EQ(of(tagged("/Artifact BMC " + TEXT + " EMC")), Rules{"7.2-34"});
  EXPECT_EQ(of(tagged(marked(RECT), "/Alt (a)")), Rules{"7.2-22"});
  EXPECT_EQ(of(tagged(marked(RECT), "/ActualText (a)")), Rules{"7.2-21"});
  EXPECT_EQ(of(tagged(marked(RECT), "/E (a)")), Rules{"7.2-23"});
  Ua inherited = tagged(marked(TEXT), "/Alt (a)");
  inherited.roots = "9 0 R";
  inherited.more.push_back(element("Sect", "[8 0 R]", "/Lang (en)"));
  inherited.more[0] = "<</Type /StructElem /P 9 0 R /S /P /K 0 /Alt (a)>>";
  EXPECT_EQ(of(inherited), Rules{});
  EXPECT_EQ(of(tagged(marked("/Span <</Alt (a)>> BDC EMC"))),
      Rules{"7.2-31"});
  EXPECT_EQ(of(tagged(marked("/Span <</ActualText (a)>> BDC EMC"))),
      Rules{"7.2-30"});
  EXPECT_EQ(of(tagged(marked("/Span <</E (a)>> BDC EMC"))), Rules{"7.2-32"});
  EXPECT_EQ(of(tagged(marked("/Other <</E (a)>> BDC EMC"))), Rules{});

  Ua d = tagged(marked(TEXT));
  EXPECT_EQ(broken(d.build()), Rules{});
  d.lang = "";
  d.xmp = "<dc:title><rdf:Alt><rdf:li xml:lang=\"de\">T</rdf:li></rdf:Alt>"
          "</dc:title>" +
      PART;
  EXPECT_EQ(broken(d.build()), Rules{"7.2-34"});

  Ua outline = tagged(marked(RECT));
  outline.lang = "";
  outline.catalog = "/Outlines <</First <</Title (x)>>>>";
  // The title here is only the default one.
  EXPECT_EQ(broken(outline.build()), (Rules{"7.2-2", "7.2-33"}));
}

TEST(Pdfua, LanguageTags) {
  auto good = [](const string & tag) {
    Ua d = tagged(marked(RECT));
    d.lang = "/Lang " + tag;
    return !broken(d.build()).count("7.2-29");
  };
  for (const char * tag : {"(en)", "(en-US)", "(x-private)", "(de-1901)",
           "(abcdefgh-12345678)", "<FEFF0065006E>"}) {
    EXPECT_TRUE(good(tag)) << tag;
  }
  for (const char * tag : {"()", "(abcdefghi)", "(en-)", "(en--US)", "(e1)",
           "( en)", "(en_US)", "(en-abcdefghi)", "<FEFF0165>"}) {
    EXPECT_FALSE(good(tag)) << tag;
  }
}

TEST(Pdfua, CatalogAndMetadata) {
  auto of = [](auto change) {
    Ua d = tagged(marked(RECT));
    change(d);
    return broken(d.build());
  };
  EXPECT_EQ(of([](Ua & d) { d.mark = ""; }), Rules{"6.2-1"});
  EXPECT_EQ(
      of([](Ua & d) {
        d.mark = "/MarkInfo <</Marked true /Suspects true>>";
      }),
      Rules{"7.1-4"});
  EXPECT_EQ(of([](Ua & d) { d.view = ""; }), Rules{"7.1-10"});
  EXPECT_TRUE(of([](Ua & d) { d.tree = ""; }).count("7.1-11"));
  EXPECT_EQ(of([](Ua & d) { d.xmp = TITLE; }), Rules{"5-1"});
  EXPECT_EQ(of([](Ua & d) {
    d.xmp = TITLE + "<pdfuaid:part>2</pdfuaid:part>";
  }),
      Rules{"5-2"});
  EXPECT_EQ(of([](Ua & d) {
    d.xmp = TITLE + "<pdfuaid:part>01</pdfuaid:part>";
  }),
      Rules{});
  EXPECT_EQ(of([](Ua & d) {
    d.xmp = TITLE + "<other:part>1</other:part><other:amd>1</other:amd>"
                    "<other:corr>1</other:corr>";
  }),
      (Rules{"5-3", "5-4", "5-5"}));
  EXPECT_EQ(of([](Ua & d) { d.xmp = PART; }), Rules{"7.1-9"});
  EXPECT_EQ(of([](Ua & d) {
    d.xmp = "<dc:title><rdf:Alt><rdf:li>T</rdf:li></rdf:Alt></dc:title>" +
        PART;
  }),
      Rules{"7.1-9"});
  // Without a language for the document, a value that is only the default
  // one has none.
  const auto alone = [](const string & name, const string & items) {
    Ua d = tagged(marked(RECT));
    d.lang = "";
    d.xmp = "<dc:title><rdf:Alt><rdf:li xml:lang=\"de\">T</rdf:li></rdf:Alt>"
            "</dc:title>" +
        PART + "<" + name + "><rdf:Bag>" + items + "</rdf:Bag></" + name +
        ">";
    return broken(d.build());
  };
  const string one = "<rdf:li xml:lang=\"x-default\">v</rdf:li>";
  EXPECT_EQ(alone("dc:subject", one), Rules{"7.2-33"});
  EXPECT_EQ(alone("dc:subject", one + one), Rules{});
  EXPECT_EQ(alone("dc:subject", "<rdf:li>v</rdf:li>"), Rules{});
  EXPECT_EQ(of([](Ua & d) { d.xmp = "<dc:title>T</dc:title>" + PART; }),
      Rules{"7.1-9"});
  EXPECT_EQ(of([](Ua & d) {
    d.more.push_back("<</Nothing true>>");
    d.catalog = "/OCProperties <</D <</AS []>>>>";
  }),
      (Rules{"7.10-1", "7.10-2"}));
  EXPECT_EQ(of([](Ua & d) {
    d.catalog = "/Names <</A <</EF <<>> /F (a)>>>>";
  }),
      Rules{"7.11-1"});
  EXPECT_EQ(of([](Ua & d) {
    d.catalog = "/Names <</A <</EF <<>> /F (a) /UF (a)>>>>";
  }),
      Rules{});
  const string xfa = "<config><acrobat><acrobat7><dynamicRender>";
  const string end = "</dynamicRender></acrobat7></acrobat></config>";
  for (const string value : {"required", "forbidden"}) {
    Ua d = tagged(marked(RECT));
    d.catalog = "/AcroForm <</XFA [(config) 9 0 R]>>";
    d.more.push_back(stream("", xfa + value + end));
    EXPECT_EQ(broken(d.build()),
        value == "required" ? Rules{"7.15-1"} : Rules{});
  }
}

TEST(Pdfua, Media) {
  auto of = [](const string & clip) {
    Ua d = tagged(marked(RECT));
    d.catalog = "/OpenAction <</S /Rendition /R <</S /SR /R [<</S /MR /C <<"
                "/S /MCD " +
        clip + ">>>>]>>>>";
    return broken(d.build());
  };
  EXPECT_EQ(of("/CT (a/b) /Alt [() (x)]"), Rules{});
  EXPECT_EQ(of("/Alt [(en) (x)]"), Rules{"7.18.6.2-1"});
  EXPECT_EQ(of("/CT (a/b)"), Rules{"7.18.6.2-2"});
  EXPECT_EQ(of("/CT (a/b) /Alt [(x)]"), Rules{"7.18.6.2-2"});
  EXPECT_EQ(of("/CT (a/b) /Alt [(en) ()]"), Rules{"7.18.6.2-2"});
}

TEST(Pdfua, Annotations) {
  // Object 9 is the annotation; object 8 its element, holding it.
  auto of = [](const string & annotation, const string & type,
                 const string & extra = "") {
    Ua d;
    d.page = "/Annots [9 0 R] /Tabs /S";
    d.more = {element(
                  type.empty() ? "Div" : type, "<</Type /OBJR /Obj 9 0 R>>",
                  extra),
        "<</Type /Annot /Rect [10 10 20 20] " + annotation +
            (type.empty() ? "" : " /StructParent 1") + ">>"};
    d.roots = "8 0 R";
    d.parents = "1 8 0 R";
    return broken(d.build());
  };
  EXPECT_EQ(of("/Subtype /Link /Contents (c)", "Link"), Rules{});
  EXPECT_EQ(of("/Subtype /Link /Contents (c)", "P"), Rules{"7.18.5-1"});
  EXPECT_EQ(of("/Subtype /Link", "Link", "/Alt (a)"), Rules{"7.18.5-2"});
  EXPECT_EQ(of("/Subtype /Link /F 2", ""), Rules{});
  EXPECT_EQ(of("/Subtype /Square /Contents (c)", "Annot"), Rules{});
  EXPECT_EQ(of("/Subtype /Square /Contents (c)", ""), Rules{"7.18.1-1"});
  EXPECT_EQ(of("/Subtype /Square", "Annot"), Rules{"7.18.1-2"});
  EXPECT_EQ(of("/Subtype /Square", "Annot", "/Alt (a)"), Rules{});
  EXPECT_EQ(of("/Subtype /TrapNet /Contents (c)", "Annot"),
      Rules{"7.18.2-1"});
  EXPECT_EQ(of("/Subtype /PrinterMark /Contents (c)", "Annot"),
      Rules{"7.18.8-1"});
  EXPECT_EQ(of("/Subtype /Widget /TU (t)", "Form"), Rules{});
  EXPECT_EQ(of("/Subtype /Widget /Parent <</TU (t)>>", "Form"), Rules{});
  EXPECT_EQ(of("/Subtype /Widget /T (b) /Parent <</TU (t)>>", "Form"),
      Rules{"7.18.1-3"});
  EXPECT_EQ(of("/Subtype /Widget /TU (t) /Parent <<>>", "Form"),
      Rules{"7.18.1-3"});
  EXPECT_EQ(of("/Subtype /Widget", "Form"), Rules{"7.18.1-3"});
  EXPECT_EQ(of("/Subtype /Widget /TU (t)", ""), Rules{"7.18.4-1"});
}

TEST(Pdfua, WhereAnAnnotationLies) {
  auto of = [](const string & rect) {
    Ua d = tagged(marked(RECT));
    d.page = "/StructParents 0 /CropBox [0 0 100 100] /Tabs /S /Annots "
             "[<</Subtype /Square /Rect [" +
        rect + "]>>]";
    return broken(d.build()).count("7.18.1-1") != 0;
  };
  EXPECT_TRUE(of("99 99 110 110"));
  EXPECT_TRUE(of("50 50 50 50"));
  EXPECT_FALSE(of("100 100 110 110"));
  EXPECT_FALSE(of("110 0 120 10"));
  EXPECT_FALSE(of("0 -10 10 0"));
  EXPECT_FALSE(of("-10 10 0 20"));
}

TEST(Pdfua, TabOrderAndFieldLanguage) {
  Ua d = tagged(marked(RECT));
  d.page = "/StructParents 0 /Annots [<</Subtype /Popup /F 2>>]";
  EXPECT_EQ(broken(d.build()), Rules{"7.18.3-1"});
  d = tagged(marked(RECT));
  d.catalog = "/AcroForm <</Fields [<</T (a) /Kids [<</T (b) /TU (t)>>]>>]>>";
  EXPECT_EQ(broken(d.build()), Rules{});
  d.lang = "";
  EXPECT_EQ(broken(d.build()), (Rules{"7.2-25", "7.2-33"}));
  // A kid without a name is the widget of the field above, and no field.
  d.catalog = "/AcroForm <</Fields [<</T (a) /Kids [<</TU (t)>>]>>]>>";
  EXPECT_EQ(broken(d.build()), Rules{"7.2-33"});

  // So is the language of a field's: its element's own.
  for (const bool own : {true, false}) {
    Ua a;
    a.lang = "";
    a.catalog = "/AcroForm <</Fields [<</T (a) /TU (t) /StructParent 1>>]>>";
    a.roots = "8 0 R";
    a.parents = "1 9 0 R";
    a.more = {element("Sect", "[9 0 R]", own ? "" : "/Lang (en)"),
        "<</Type /StructElem /P 8 0 R /S /Form /K <</Type /OBJR>> " +
            string(own ? "/Lang (en)" : "") + ">>"};
    EXPECT_EQ(broken(a.build()).count("7.2-25"), own ? 0u : 1u);
  }

  // The language of an annotation's text is its element's own, not one the
  // element inherits.
  for (const bool own : {true, false}) {
    Ua a;
    a.lang = "";
    a.page = "/Tabs /S /Annots [10 0 R]";
    a.roots = "8 0 R";
    a.parents = "1 9 0 R";
    a.more = {element("Sect", "[9 0 R]", own ? "" : "/Lang (en)"),
        "<</Type /StructElem /P 8 0 R /S /Annot "
        "/K <</Type /OBJR /Obj 10 0 R>> " +
            string(own ? "/Lang (en)" : "") + ">>",
        "<</Subtype /Square /Contents (c) /Rect [1 1 9 9] /StructParent 1>>"};
    EXPECT_EQ(broken(a.build()).count("7.2-24"), own ? 0u : 1u);
  }
}

TEST(Pdfua, StructureTypes) {
  EXPECT_EQ(tree({{"Foo", {}, ""}}), Rules{"7.1-5"});
  EXPECT_EQ(tree({{"Foo", {}, ""}}, "/Foo /Bar /Bar /P"), Rules{});
  EXPECT_EQ(tree({{"Foo", {}, ""}}, "/Foo /Bar /Bar /Foo"), Rules{"7.1-6"});
  EXPECT_EQ(tree({{"P", {}, ""}}, "/P /P"), Rules{"7.1-6"});
  EXPECT_EQ(tree({{"P", {}, ""}}, "/P /Span"), Rules{"7.1-7"});
  EXPECT_EQ(tree({{"P", {}, ""}}, "/Span /P"), Rules{});
  EXPECT_EQ(tree({{"Item", {}, ""}}, "/Item /P /P /Span"), Rules{"7.1-7"});
  // A remapped standard type counts as what it is mapped to.
  EXPECT_EQ(tree({{"L", {{"LI", {}, ""}}, ""}}, "/LI /P"),
      (Rules{"7.1-7", "7.2-19"}));
  Ua d;
  d.roots = "<</S /P>>";
  EXPECT_EQ(broken(d.build()), Rules{"7.1-12"});
}

TEST(Pdfua, Containment) {
  const auto one = [](const string & type) {
    return tree({{type, {}, ""}});
  };
  EXPECT_EQ(one("TR"), Rules{"7.2-4"});
  EXPECT_EQ(one("THead"), Rules{"7.2-5"});
  EXPECT_EQ(one("TBody"), Rules{"7.2-6"});
  EXPECT_EQ(one("TFoot"), Rules{"7.2-7"});
  EXPECT_EQ(one("TH"), Rules{"7.2-8"});
  EXPECT_EQ(one("TD"), Rules{"7.2-9"});
  EXPECT_EQ(one("LI"), Rules{"7.2-17"});
  EXPECT_EQ(one("LBody"), Rules{"7.2-18"});
  EXPECT_EQ(one("TOCI"), Rules{"7.2-26"});
  const Node p = {"P", {}, ""};
  EXPECT_EQ(tree({{"Table", {p}, ""}}), Rules{"7.2-3"});
  EXPECT_EQ(tree({table({row({p})})}), Rules{"7.2-10"});
  EXPECT_EQ(tree({{"L", {p}, ""}}), Rules{"7.2-19"});
  EXPECT_EQ(tree({{"L", {{"LI", {p}, ""}}, ""}}), Rules{"7.2-20"});
  EXPECT_EQ(tree({{"TOC", {p}, ""}}), Rules{"7.2-27"});
  // Div, Part and NonStruct group without counting; Sect counts.
  for (const char * group : {"Div", "Part", "NonStruct"}) {
    EXPECT_EQ(tree({{"L", {{group, {{"LI", {}, ""}}, ""}}, ""}}), Rules{})
        << group;
  }
  EXPECT_EQ(tree({{"L", {{"Sect", {{"LI", {}, ""}}, ""}}, ""}}),
      (Rules{"7.2-17", "7.2-19"}));
}

TEST(Pdfua, CaptionsAndRowGroups) {
  const Node cap = {"Caption", {}, ""};
  const Node item = {"TOCI", {}, ""};
  const Node li = {"LI", {}, ""};
  const Node tr = row({cell("TD")});
  EXPECT_EQ(tree({table({cap, tr})}), Rules{});
  EXPECT_EQ(tree({table({tr, cap})}), Rules{});
  EXPECT_EQ(tree({table({tr, cap, tr})}), Rules{"7.2-16"});
  EXPECT_EQ(tree({table({cap, tr, cap})}), Rules{"7.2-39"});
  EXPECT_EQ(tree({{"TOC", {item, cap}, ""}}), Rules{"7.2-28"});
  EXPECT_EQ(tree({{"L", {li, cap}, ""}}), Rules{"7.2-40"});
  const Node body = {"TBody", {tr}, ""};
  const Node head = {"THead", {tr}, ""};
  const Node foot = {"TFoot", {tr}, ""};
  EXPECT_EQ(tree({table({head, body, foot})}), Rules{});
  EXPECT_EQ(tree({table({head})}), Rules{"7.2-14"});
  EXPECT_EQ(tree({table({foot})}), Rules{"7.2-13"});
  EXPECT_EQ(tree({table({head, head, body})}), Rules{"7.2-11"});
  EXPECT_EQ(tree({table({body, foot, foot})}), Rules{"7.2-12"});
  const Node p = {"P", {}, ""};
  EXPECT_TRUE(tree({table({{"THead", {p}, ""}, body})}).count("7.2-36"));
  EXPECT_TRUE(tree({table({{"TBody", {p}, ""}})}).count("7.2-37"));
  EXPECT_TRUE(tree({table({body, {"TFoot", {p}, ""}})}).count("7.2-38"));
}

TEST(Pdfua, TableShape) {
  const Node d = cell("TD");
  const Node tall = cell("TD", "/RowSpan 2");
  const Node wide = cell("TD", "/ColSpan 2");
  EXPECT_EQ(tree({table({row({d, d}), row({d, d})})}), Rules{});
  EXPECT_EQ(tree({table({row({wide}), row({d, d})})}), Rules{});
  EXPECT_EQ(tree({table({row({tall, d}), row({d})})}), Rules{});
  EXPECT_EQ(tree({table({row({d, d}), row({d})})}), Rules{"7.2-43"});
  EXPECT_EQ(tree({table({row({d}), row({d, d})})}), Rules{"7.2-42"});
  EXPECT_EQ(tree({table({row({d, tall}), row({wide})})}), Rules{"7.2-15"});
  EXPECT_EQ(tree({table({row({d, tall})})}), Rules{"7.2-41"});
  EXPECT_EQ(tree({table({row({d}), row({})})}), Rules{"7.2-43"});
  // A cell that spans no row leaves its place empty.
  EXPECT_EQ(
      tree({table({row({cell("TD", "/RowSpan 0")}), row({d})})}),
      Rules{"7.2-43"});
  // The height is what the cells of the first column span, so a row with
  // nothing there adds nothing: a span over it goes too far, although a cell
  // below still fills that column, and although a row is wider than the first.
  const Node block = cell("TD", "/RowSpan 3 /ColSpan 2");
  EXPECT_EQ(tree({table({row({d, d, d}), row({d, block, d}), row({}),
                row({wide, d, d})})}),
      Rules{"7.2-41"});
  EXPECT_EQ(tree({table({row({d, wide}),
                row({cell("TD", "/RowSpan 0"), cell("TD", "/RowSpan 3")}),
                row({d, d}), row({d, d})})}),
      Rules{"7.2-41"});
  EXPECT_EQ(tree({table({row({d, tall}), row({}), row({d, d, d})})}),
      Rules{"7.2-43"});
  // A span that is not an integer is not one.
  EXPECT_EQ(tree({table({row({cell("TD", "/ColSpan (2)")}), row({d, d})})}),
      Rules{"7.2-42"});
  // A span is read no further than 1000, and a table too large for that is
  // not laid out.
  const Node huge = cell("TD", "/RowSpan 100000000 /ColSpan 100000000");
  EXPECT_EQ(tree({table({row({huge}), row({d})})}), Rules{"7.2-42"});
  EXPECT_EQ(tree({table({row({huge, huge}), row({d})})}), Rules{});
  Ua c;
  c.tree = "/StructTreeRoot <</ClassMap <</w <</O /Table /ColSpan 2>>>> /K "
           "<</S /Table /P 6 0 R /K [<</S /TR /P 6 0 R /K <</S /TD /P 6 0 R "
           "/C /w>>>> <</S /TR /P 6 0 R /K [<</S /TD /P 6 0 R>> "
           "<</S /TD /P 6 0 R>>]>>]>>>>";
  EXPECT_EQ(broken(c.build()), Rules{});
}

TEST(Pdfua, TableHeaders) {
  const Node scoped = cell("TH", "/Scope /Column");
  const Node bare = cell("TH", "", "/ID (h)");
  const Node d = cell("TD");
  auto names = [](const string & id) {
    return cell("TD", "/Headers [(" + id + ")]");
  };
  EXPECT_EQ(tree({table({row({scoped}), row({d})})}), Rules{});
  EXPECT_EQ(tree({table({row({bare}), row({d})})}), Rules{"7.5-1"});
  EXPECT_EQ(tree({table({row({bare}), row({names("h")})})}), Rules{});
  EXPECT_EQ(tree({table({row({bare}), row({names("z")})})}), Rules{"7.5-2"});
  // A TD's ID is not a header's.
  EXPECT_EQ(
      tree({table({row({bare}), row({cell("TD", "/Headers [(h)]",
                                    "/ID (q)")}),
          row({names("q")})})}),
      Rules{"7.5-2"});
  // A table without a shape is not asked who heads what.
  EXPECT_EQ(tree({table({row({bare, bare}), row({d})})}), Rules{"7.2-43"});
  // A Scope is a name.
  EXPECT_EQ(tree({table({row({cell("TH", "/Scope (Column)")}), row({d})})}),
      Rules{"7.5-1"});
  // The cell in the table's first place needs no header, even an unknown one;
  // the rest of its row and of its column do.
  EXPECT_EQ(tree({table({row({d, bare})})}), Rules{});
  EXPECT_EQ(tree({table({row({names("z")}), row({bare})})}), Rules{});
  EXPECT_EQ(tree({table({row({bare, d})})}), Rules{"7.5-1"});
  EXPECT_EQ(tree({table({row({bare}), row({d})})}), Rules{"7.5-1"});
  // It is a place, not the first cell written: a cell that spans no column
  // leaves the next one there too.
  const Node thin = cell("TD", "/ColSpan 0");
  EXPECT_EQ(tree({table({row({thin, d}), row({bare})})}), Rules{});
  // A header is named by the bytes of its ID, all of them, and an empty string
  // names nothing that is not there.
  EXPECT_EQ(tree({table({row({bare}), row({names("hh")})})}), Rules{"7.5-2"});
  EXPECT_EQ(tree({table({row({bare}),
                row({cell("TD", "/Headers [<FEFF0068>]")})})}),
      Rules{"7.5-2"});
  EXPECT_EQ(tree({table({row({bare}),
                row({cell("TD", "/Headers [() (h)]")})})}),
      Rules{"7.5-2"});
}

TEST(Pdfua, HeadingsFiguresAndNotes) {
  const auto seq = [](std::vector<string> types) {
    std::vector<Node> nodes;
    for (const string & t : types) {
      nodes.push_back({t, {}, ""});
    }
    return tree(nodes);
  };
  EXPECT_EQ(seq({"H1", "H2", "H3", "H2", "H3"}), Rules{});
  EXPECT_EQ(seq({"H2"}), Rules{"7.4.2-1"});
  EXPECT_EQ(seq({"H1", "H3"}), Rules{"7.4.2-1"});
  EXPECT_EQ(seq({"H", "H"}), Rules{});
  EXPECT_EQ(seq({"H", "H1"}), (Rules{"7.4.4-2", "7.4.4-3"}));
  const Node h = {"H", {}, ""};
  EXPECT_EQ(tree({{"Sect", {h, {"Div", {h}, ""}}, ""}}), Rules{"7.4.4-1"});
  EXPECT_EQ(tree({{"Sect", {h, {"Sect", {h}, ""}}, ""}}), Rules{});
  EXPECT_EQ(tree({{"Figure", {}, ""}}), Rules{"7.3-1"});
  EXPECT_EQ(tree({{"Figure", {}, "/Alt ()"}}), Rules{"7.3-1"});
  EXPECT_EQ(tree({{"Figure", {}, "/Alt (a)"}}), Rules{});
  EXPECT_EQ(tree({{"Figure", {}, "/ActualText ()"}}), Rules{});
  EXPECT_EQ(tree({{"Formula", {}, ""}}), Rules{"7.7-1"});
  EXPECT_EQ(tree({{"Note", {}, ""}}), Rules{"7.9-1"});
  EXPECT_EQ(tree({{"Note", {}, "/ID (a)"}, {"Note", {}, "/ID (b)"}}), Rules{});
  EXPECT_EQ(tree({{"Note", {}, "/ID (a)"}, {"Note", {}, "/ID (a)"}}),
      Rules{"7.9-2"});
  EXPECT_EQ(tree({{"Form", {}, ""}}), Rules{"7.18.4-2"});
  EXPECT_EQ(tree({{"Form", {}, "/A <</O /PrintField /Role /tv>>"}}), Rules{});
  EXPECT_EQ(tree({{"Form", {}, "/K <</Type /OBJR>>"}}), Rules{});
}

TEST(Pdfua, ATreeThatGoesRound) {
  Ua d;
  d.roots = "8 0 R";
  d.more = {element("Div", "[8 0 R 9 0 R]"), element("P", "8 0 R")};
  EXPECT_EQ(broken(d.build()), Rules{});
}

TEST(Pdfua, ATreeTooDeep) {
  Ua d;
  d.roots = "8 0 R";
  for (int i = 0; i < 300; i++) {
    d.more.push_back(element("Div", std::to_string(9 + i) + " 0 R"));
  }
  d.more.push_back(element("P"));
  Loaded l(d.build());
  GPDF_CheckReport * report = nullptr;
  EXPECT_EQ(gpdf_check(l.doc, GPDF_CHECK_PDFUA_1, &report), GPDF_ERR_LIMIT);
  EXPECT_EQ(report, nullptr);
}

TEST(Pdfua, FontsAndTheHeader) {
  Ua d = tagged(marked("BT /F2 12 Tf (a) Tj ET"));
  d.resources = "/Font <</F2 <</Type /Font /Subtype /TrueType /BaseFont /A "
                "/FontDescriptor <</Flags 4>> /Encoding /WinAnsiEncoding>>>>";
  EXPECT_EQ(broken(d.build()), Rules{"7.21.6-3"});
  const string good = tagged(marked(RECT)).build();
  string bytes = good;
  bytes[7] = '9';
  EXPECT_EQ(broken(bytes), Rules{"6.1-1"});
  // Lines before the header do not matter; bytes before it on its own do.
  EXPECT_EQ(broken("junk\n" + good), Rules{});
  EXPECT_EQ(broken("junk" + good), Rules{"6.1-1"});
  bytes = good;
  bytes[8] = ' ';
  EXPECT_EQ(broken(bytes), Rules{"6.1-1"});
  // A CMap used by name is neither predefined nor embedded.
  Ua c = tagged(marked("BT /F2 12 Tf <0001> Tj ET"));
  c.resources = "/Font <</F2 9 0 R>>";
  c.more.push_back("<</Type /Font /Subtype /Type0 /BaseFont /F /Encoding 10 "
                   "0 R /DescendantFonts [11 0 R]>>");
  const string system = "/CIDSystemInfo <</Registry (Adobe) /Ordering "
                        "(Identity) /Supplement 0>>";
  c.more.push_back(stream("/Type /CMap /CMapName /Mine " + system +
          " /UseCMap /Other",
      ""));
  c.more.push_back("<</Type /Font /Subtype /CIDFontType2 /BaseFont /F " +
      system + " /CIDToGIDMap /Identity>>");
  EXPECT_EQ(broken(c.build()), (Rules{"7.21.3.3-1", "7.21.3.3-3"}));
}

TEST(Pdfua, RunningOutOfMemoryIsSaid) {
  Ua d = tagged(marked(TEXT) +
      " /Artifact BMC /X Do EMC BI /W 1 /H 1 /CS /G /BPC 8 ID x EI");
  d.resources += " /XObject <</X 9 0 R>>";
  d.page = "/StructParents 0 /Tabs /S /Annots [<</Subtype /Link>>]";
  d.roots = "8 0 R 10 0 R";
  d.role = "/X /P";
  d.catalog = "/AcroForm <</XFA 11 0 R /Fields [<</TU (t)>>]>> /Outlines "
              "<</First <</A <</S /URI>>>>>>";
  d.more.push_back(stream("/Type /XObject /Subtype /Form /BBox [0 0 9 9]",
      "0 0 1 1 re f"));
  d.more.push_back("<</S /Table /P 6 0 R /K <</S /TR /P 10 0 R /K <</S /TD "
                   "/P 10 0 R>>>>>>");
  d.more.push_back(stream("", "<a><b/></a>"));
  const string bytes = d.build();
  bool finished = false;
  for (size_t i = 0; !finished; i++) {
    Failing failing;
    {
      Loaded l(bytes, &failing.allocator);
      ASSERT_EQ(l.result, GPDF_OK);
      failing.left = i;
      GPDF_CheckReport * report = nullptr;
      const GPDF_Result result =
          gpdf_check(l.doc, GPDF_CHECK_PDFUA_1, &report);
      finished = !failing.failed;
      EXPECT_EQ(result, finished ? GPDF_OK : GPDF_ERR_OOM) << i;
      gpdf_check_report_destroy(report);
      failing.left = SIZE_MAX;
    }
    ASSERT_EQ(failing.live, 0u) << i;
  }
}

/* ---- PDF/UA-2 ---------------------------------------------------------- */

const string PART2 =
    "<pdfuaid:part>2</pdfuaid:part><pdfuaid:rev>2024</pdfuaid:rev>";

/** A PDF/UA-2 document: a Document element of PDF 2.0's namespace, object 8,
 * holds `kids`; object 9 is that namespace, and `more` gives objects from 10
 * on. */
struct Ua2 {
  string content;
  string resources = FONT;
  string lang = "/Lang (en)";
  string version = "/Version /2.0";
  string catalog;
  string xmp = TITLE + PART2;
  string page = "/StructParents 0 /Tabs /S";
  string kids;    // The kids of the Document element.
  string roots = "8 0 R";
  string role;    // The root's role map.
  string parents; // The parent tree's entries.
  std::vector<string> more;

  string build() const {
    Ua d;
    d.content = content;
    d.resources = resources;
    d.lang = lang;
    d.catalog = version + " " + catalog;
    d.xmp = xmp;
    d.page = page;
    d.roots = roots;
    d.role = role;
    d.parents = parents;
    d.more = {"<</Type /StructElem /P 6 0 R /S /Document /NS 9 0 R /K [" +
            kids + "]>>",
        "<</Type /Namespace /NS (http://iso.org/pdf2/ssn)>>"};
    d.more.insert(d.more.end(), more.begin(), more.end());
    return d.build();
  }
};

Ua2 tagged2(const string & content, const string & extra = "") {
  Ua2 d;
  d.content = content;
  d.kids = "10 0 R";
  d.parents = "0 [10 0 R]";
  d.more = {element("P", "0", extra)};
  return d;
}

Rules broken2(const Ua2 & d) {
  return broken(d.build(), GPDF_CHECK_PDFUA_2);
}

void add2(Ua2 & d, const Node & node, string & refs) {
  const size_t index = d.more.size();
  d.more.push_back("");
  refs += std::to_string(10 + index) + " 0 R ";
  string kids;
  for (const Node & kid : node.kids) {
    add2(d, kid, kids);
  }
  d.more[index] = element(
      node.type, kids.empty() ? "" : "[" + kids + "]", node.extra);
}

/** What the elements under a Document break. */
Rules tree2(const std::vector<Node> & nodes, const string & role = "") {
  Ua2 d;
  d.role = role;
  for (const Node & node : nodes) {
    add2(d, node, d.kids);
  }
  return broken2(d);
}

/** What one annotation breaks, held in an element of type `holder`, or in none
 * for "". */
Rules annotated(const string & annotation, const string & holder = "Annot",
    const string & extra = "", const string & catalog = "") {
  Ua2 d;
  d.catalog = catalog;
  string held;
  if (!holder.empty()) {
    d.kids = "11 0 R";
    d.parents = "1 11 0 R";
    held = " /StructParent 1";
  }
  d.page = "/Tabs /S /Annots [10 0 R]";
  d.more = {"<</Type /Annot /Rect [0 0 9 9] " + annotation + held + ">>",
      element(holder.empty() ? "P" : holder,
          holder.empty() ? "" : "<</Type /OBJR /Obj 10 0 R>>", extra)};
  return broken2(d);
}

Node td(const string & attributes = "") {
  return cell("TD", attributes);
}

Node th(const string & attributes = "", const string & id = "") {
  return cell("TH", attributes, id.empty() ? "" : "/ID (" + id + ")");
}

TEST(Pdfua2, TheRulesAreListed) {
  const size_t count = gpdf_check_rule_count(GPDF_CHECK_PDFUA_2);
  EXPECT_EQ(gpdf_check_rule(GPDF_CHECK_PDFUA_2, count), nullptr);
  std::set<string> names;
  std::map<GPDF_CheckCoverage, size_t> coverage;
  size_t containment = 0;
  for (size_t i = 0; i < count; i++) {
    const GPDF_CheckRule * r = gpdf_check_rule(GPDF_CHECK_PDFUA_2, i);
    ASSERT_NE(r, nullptr);
    EXPECT_TRUE(
        names.insert(string(r->clause) + "-" + std::to_string(r->test)).second)
        << r->clause << " " << r->test;
    if (!string(r->clause).rfind("Table 5. ", 0)) {
      containment++;
      EXPECT_EQ(r->coverage, GPDF_CHECK_CHECKED);
    }
    else {
      coverage[r->coverage]++;
      EXPECT_EQ(r->coverage == GPDF_CHECK_HUMAN, r->test > 100) << r->clause;
    }
  }
  EXPECT_EQ(coverage[GPDF_CHECK_CHECKED], 82u);
  EXPECT_EQ(coverage[GPDF_CHECK_GLYPHS], 9u);
  EXPECT_EQ(coverage[GPDF_CHECK_NOT_CHECKED], 1u);
  EXPECT_EQ(coverage[GPDF_CHECK_HUMAN], 6u);
  EXPECT_EQ(containment, 1631u);
}

TEST(Pdfua2, AConformingDocument) {
  EXPECT_EQ(broken2(tagged2(marked(RECT))), Rules{});
  EXPECT_EQ(broken2(tagged2(marked(TEXT))), Rules{});
}

TEST(Pdfua2, TheDocument) {
  Ua2 d = tagged2(marked(RECT));
  d.xmp = TITLE + PART + "<pdfuaid:rev>2024</pdfuaid:rev>";
  EXPECT_EQ(broken2(d), Rules{"5-2"});
  d.xmp = TITLE + "<pdfuaid:part>2</pdfuaid:part>";
  EXPECT_EQ(broken2(d), Rules{"5-5"});
  d.xmp = TITLE + "<other:part>2</other:part><other:rev>2025</other:rev>";
  EXPECT_EQ(broken2(d), (Rules{"5-3", "5-4", "5-5"}));
  d.xmp = "";
  EXPECT_EQ(broken2(d), (Rules{"5-1", "8.11.1-1"}));
  d.xmp = TITLE + PART2;
  // The header says 1.7; the catalog may say 2.0 instead.
  d.version = "";
  EXPECT_EQ(broken2(d), Rules{"6.1-1"});
  string bytes = d.build();
  bytes.replace(0, 8, "%PDF-2.0");
  EXPECT_EQ(broken(bytes, GPDF_CHECK_PDFUA_2), Rules{});
  d.version = "/Version /2.0";
  d.lang = "";
  EXPECT_EQ(broken2(d), Rules{"8.4.4-1"});
  d.lang = "/Lang (english language)";
  EXPECT_EQ(broken2(d), Rules{"8.4.4-2"});
  d.lang = "/Lang <FEFFE000>";
  EXPECT_EQ(broken2(d), (Rules{"8.4.4-2", "8.6-1"}));
  d.lang = "/Lang (en)";
  d.catalog = "/AcroForm <</Fields [] /XFA (x)>>";
  EXPECT_EQ(broken2(d), Rules{"8.10.1-3"});
  d.catalog = "/OCProperties <</OCGs [] /D <</Name (D)>>>>";
  EXPECT_EQ(broken2(d), Rules{});
  d.catalog = "/OCProperties <</OCGs [] /D <<>> /Configs [<</Name (a) /AS "
              "[]>>]>>";
  EXPECT_EQ(broken2(d), (Rules{"8.7-1", "8.7-2"}));
  d.catalog = "/Outlines <</First 11 0 R>>";
  d.more.push_back("<</Title <FEFFE000> /Parent 1 0 R>>");
  EXPECT_EQ(broken2(d), Rules{"8.6-1"});
  d.catalog = "/Names <</EmbeddedFiles <</Names [(a) 11 0 R]>>>>";
  d.more.back() = "<</Type /Filespec /F (a) /UF (a)>>";
  EXPECT_EQ(broken2(d), Rules{"8.14.1-1"});
  d.more.back() = "<</Type /Filespec /F (a) /UF (a) /Desc ()>>";
  EXPECT_EQ(broken2(d), Rules{});
}

TEST(Pdfua2, WhatAPageDraws) {
  EXPECT_EQ(broken2(tagged2(RECT)), Rules{"8.2.2-1"});
  EXPECT_EQ(broken2(tagged2("/Artifact BMC " + RECT + " EMC")), Rules{});
  // PDF/UA-1's rules about nesting are not PDF/UA-2's.
  EXPECT_EQ(broken2(tagged2("/Artifact BMC " + marked(RECT) + " EMC")),
      Rules{});
  EXPECT_EQ(broken2(tagged2(
                marked(RECT, "/ActualText <FEFFE000> /Alt <FEFFE000>"))),
      (Rules{"8.4.3-2", "8.4.3-3"}));
  EXPECT_EQ(broken2(tagged2(marked(RECT), "/Alt <FEFFE000>")),
      Rules{"8.4.3-3"});
  EXPECT_EQ(broken2(tagged2(marked(RECT, "/Lang (1)"))), Rules{"8.4.4-2"});
}

TEST(Pdfua2, TypesAndNamespaces) {
  EXPECT_EQ(tree2({{"Foo", {}, ""}}), Rules{"8.2.4-1"});
  EXPECT_EQ(tree2({{"Foo", {}, ""}}, "/Foo /P"), Rules{});
  EXPECT_EQ(tree2({{"Foo", {}, ""}}, "/Foo /Bar /Bar /Foo"), Rules{"8.2.4-2"});
  // A standard name mapped away from the standard ones.
  EXPECT_EQ(tree2({{"P", {}, ""}}, "/P /Bar"), Rules{"8.2.4-4"});
  // It is then no type: a P holding it is not holding a heading.
  EXPECT_EQ(tree2({{"P", {{"H1", {}, ""}}, ""}}, "/H1 /Bar"),
      Rules{"8.2.4-4"});
  // PDF 2.0 has no Art, PDF 1.7 no Title; MathML has every name.
  Ua2 d;
  d.kids = "10 0 R 11 0 R";
  d.more = {element("Art", "", "/NS 9 0 R"), element("Title")};
  EXPECT_EQ(broken2(d), Rules{"8.2.4-1"});
  d.kids = "10 0 R";
  d.more = {element("mi", "", "/NS 11 0 R"),
      "<</Type /Namespace /NS (http://www.w3.org/1998/Math/MathML)>>"};
  EXPECT_EQ(broken2(d), Rules{"8.2.5.29-1"});
  d.more = {element("Formula", "12 0 R"),
      "<</Type /Namespace /NS (http://www.w3.org/1998/Math/MathML)>>",
      element("math", "", "/NS 11 0 R")};
  EXPECT_EQ(broken2(d), Rules{});
  // A namespace whose role map leads back into it.
  d.more = {element("Foo", "", "/NS 11 0 R"),
      "<</Type /Namespace /NS (urn:a) /RoleMapNS <</Foo [/Bar 11 0 R] /Bar "
      "/P>>>>"};
  EXPECT_EQ(broken2(d), Rules{"8.2.4-3"});
  d.more[1] = "<</Type /Namespace /NS (urn:a) /RoleMapNS <</Foo /P>>>>";
  EXPECT_EQ(broken2(d), Rules{});
}

TEST(Pdfua2, ADictionaryAmongKidsWithoutAType) {
  // It is an element, whatever it holds: a reference to content states its
  // Type.
  for (const char * kid : {"<</MCID 0 /Pg 3 0 R>>", "<</MCID (a)>>",
           "<</Obj 3 0 R>>", "<</Type /StructElem /MCID 0>>"}) {
    Ua2 d;
    d.kids = "10 0 R";
    d.more = {element("P", kid)};
    EXPECT_EQ(broken2(d), (Rules{"8.2.1-2", "8.2.4-1"})) << kid;
  }
  Ua2 d = tagged2(marked(RECT));
  d.more = {element("P", "<</Type /MCR /MCID 0 /Pg 3 0 R>>")};
  EXPECT_EQ(broken2(d), Rules{});
}

TEST(Pdfua2, TheRoot) {
  Ua2 d;
  d.roots = "8 0 R 10 0 R";
  d.more = {element("P")};
  EXPECT_EQ(broken2(d),
      (Rules{"8.2.5.2-1", "Table 5. StructTreeRoot-P-1"}));
  d.roots = "";
  d.more.clear();
  EXPECT_EQ(broken2(d),
      (Rules{"8.2.5.2-1", "Table 5. StructTreeRoot-Document-1"}));
  d.roots = "10 0 R";
  d.more = {element("Document")};
  EXPECT_EQ(broken2(d), Rules{"8.2.5.2-2"});
}

TEST(Pdfua2, WhatHoldsWhat) {
  EXPECT_EQ(tree2({{"P", {{"P", {}, ""}}, ""}}), Rules{"Table 5. P-P-1"});
  // Div shows what it holds, and is itself held.
  EXPECT_EQ(tree2({{"P", {{"Div", {{"P", {}, ""}}, ""}}, ""}}),
      (Rules{"Table 5. P-Div-1", "Table 5. P-P-1"}));
  EXPECT_EQ(tree2({{"Sect", {{"H1", {}, ""}, {"H2", {}, ""}}, ""}}), Rules{});
  EXPECT_EQ(tree2({{"H1", {{"Sect", {}, ""}, {"Sect", {}, ""}}, ""}}),
      Rules{"Table 5. Hn-Sect-1"});
  EXPECT_EQ(tree2({{"Sect", {}, "/K 0"}}),
      Rules{"Table 5. Sect-content-1"});
  // A Link may hold one Caption while it only groups, none beside its own
  // content.
  const Node caption = {"Caption", {}, ""};
  EXPECT_EQ(tree2({{"Link", {caption}, ""}}), Rules{});
  EXPECT_EQ(tree2({{"Link", {caption, caption}, ""}}),
      Rules{"Table 5. Link-Caption-1"});
  EXPECT_EQ(tree2({{"Link", {caption, {"Span", {}, ""}}, ""}}),
      Rules{"Table 5. Link-Caption-2"});
  // Part in these, and Div in a Quote, are not refused, beside an inline
  // element or not.
  for (const char * type : {"Annot", "Form", "Link", "Reference", "Quote"}) {
    const Node inside = {string(type) == "Quote" ? "Div" : "Part", {}, ""};
    EXPECT_EQ(tree2({{"P", {{type, {inside}, ""}}, ""}}), Rules{}) << type;
  }
}

TEST(Pdfua2, Elements) {
  EXPECT_EQ(tree2({{"H", {}, ""}}), Rules{"8.2.5.12-1"});
  Ua2 n;
  n.kids = "10 0 R";
  n.more = {element("Note")};
  EXPECT_EQ(broken2(n), Rules{"8.2.5.14-1"});
  n.more = {"<</Type /StructElem /S /P>>"};
  EXPECT_EQ(broken2(n), Rules{"8.2.1-2"});
  // FENote and what refers to it refer to each other.
  n.kids = "10 0 R 11 0 R";
  n.more = {element("P", "", "/Ref [11 0 R]"),
      element("FENote", "", "/NS 9 0 R /Ref [10 0 R]")};
  EXPECT_EQ(broken2(n), Rules{});
  n.more[0] = element("P");
  EXPECT_EQ(broken2(n), Rules{"8.2.5.14-3"});
  n.more[0] = element("P", "", "/Ref [11 0 R]");
  n.more[1] = element("FENote", "", "/NS 9 0 R /A <</O /FENote /NoteType "
                                    "/Margin>>");
  EXPECT_EQ(broken2(n), (Rules{"8.2.5.14-2", "8.2.5.14-4"}));

  const Node toci = {"TOCI", {{"Reference", {}, ""}}, ""};
  EXPECT_EQ(tree2({{"TOC", {toci}, ""}}), Rules{"8.2.5.8-1"});
  EXPECT_EQ(
      tree2({{"TOC", {{"TOCI", {{"Reference", {}, "/Ref []"}}, ""}}, ""}}),
      Rules{});

  const Node rb = {"RB", {}, ""}, rt = {"RT", {}, ""}, rp = {"RP", {}, ""};
  const Node wt = {"WT", {}, ""}, wp = {"WP", {}, ""};
  EXPECT_EQ(tree2({{"P", {{"Ruby", {rb, rt}, ""}}, ""}}), Rules{});
  EXPECT_EQ(tree2({{"P", {{"Ruby", {rb, rp, rt, rp}, ""}}, ""}}), Rules{});
  EXPECT_EQ(tree2({{"P", {{"Ruby", {rt, rb}, ""}}, ""}}), Rules{"8.2.5.23-1"});
  EXPECT_EQ(tree2({{"P", {{"Warichu", {wp, wt, wp}, ""}}, ""}}), Rules{});
  EXPECT_EQ(tree2({{"P", {{"Warichu", {wt}, ""}}, ""}}), Rules{"8.2.5.24-1"});

  const Node labeled = {"LI", {{"Lbl", {}, ""}, {"LBody", {}, ""}}, ""};
  EXPECT_EQ(tree2({{"L", {labeled}, ""}}), Rules{"8.2.5.25-1"});
  EXPECT_EQ(
      tree2({{"L", {labeled}, "/A <</O /List /ListNumbering /Disc>>"}}),
      Rules{});
  EXPECT_EQ(
      tree2({{"L", {labeled}, "/A <</O /List /ListNumbering /None>>"}}),
      Rules{"8.2.5.25-1"});
  EXPECT_EQ(tree2({{"L", {{"LI", {}, "/K 0"}}, ""}}), Rules{"8.2.5.25-2"});

  const Node caption = {"Caption", {}, ""}, p = {"P", {}, ""};
  EXPECT_EQ(tree2({{"Sect", {p, caption}, ""}}), Rules{});
  EXPECT_EQ(tree2({{"Sect", {p, caption, p}, ""}}), Rules{"8.2.5.27-1"});
  EXPECT_EQ(tree2({{"Figure", {}, ""}}), Rules{"8.2.5.28.2-1"});
  EXPECT_EQ(tree2({{"Figure", {}, "/Alt ()"}}), Rules{});
}

TEST(Pdfua2, Tables) {
  EXPECT_EQ(tree2({table({row({th(), th()}), row({td(), td()})})}), Rules{});
  EXPECT_EQ(tree2({table({row({th(), th()}), row({td()})})}),
      Rules{"8.2.5.26-4"});
  EXPECT_EQ(tree2({table({row({th()}), row({td(), td()})})}),
      Rules{"8.2.5.26-3"});
  EXPECT_EQ(tree2({table({row({th(), th()}), row({td("/RowSpan 2"), td()}),
                row({td()})})}),
      Rules{});
  EXPECT_EQ(tree2({table({row({th(), th()}), row({td(), td("/RowSpan 2")})})}),
      Rules{"8.2.5.26-2"});
  EXPECT_EQ(tree2({table({row({th(), th("/RowSpan 2")}),
                row({td("/ColSpan 3")})})}),
      Rules{"8.2.5.26-3"});
  EXPECT_EQ(tree2({table({row({th(), th("/RowSpan 2"), th()}),
                row({td("/ColSpan 2"), td()})})}),
      Rules{"8.2.5.26-1"});
  // A row with no cell is short where it stands, before what follows it.
  EXPECT_EQ(tree2({table({row({th()}), row({}), row({td(), td()})})}),
      Rules{"8.2.5.26-4"});
  // A cell may not leave its row group.
  const Node head = {"THead", {row({th("/RowSpan 2"), th()})}, ""};
  const Node body = {"TBody", {row({td()})}, ""};
  EXPECT_EQ(tree2({table({head, body})}), Rules{"8.2.5.26-2"});
  // Cells and their headers.
  const string row_scope = "/Scope /Row";
  EXPECT_EQ(tree2({table({row({td(), th(row_scope)}),
                row({td(), td()})})}),
      Rules{});
  EXPECT_EQ(tree2({table({row({td(), th(row_scope)}), row({td(), th()})})}),
      Rules{"8.2.5.26-5"});
  EXPECT_EQ(tree2({table({row({td(), th("", "b")}),
                row({td("/Headers [(a)]"), td()})})}),
      Rules{"8.2.5.26-6"});
}

TEST(Pdfua2, Annotations) {
  const string square = "/Subtype /Square";
  EXPECT_EQ(annotated(square), Rules{});
  EXPECT_EQ(annotated(square, "P"), Rules{"8.9.2.3-1"});
  EXPECT_EQ(annotated(square, ""), Rules{});
  EXPECT_EQ(annotated(square + " /F 1"), Rules{"8.9.2.2-1"});
  EXPECT_EQ(annotated(square + " /F 32"), Rules{"8.9.2.2-2"});
  EXPECT_EQ(annotated(square + " /F 288"), Rules{});
  // An artifact is asked none of that.
  EXPECT_EQ(annotated(square + " /F 1", "Artifact", "/NS 9 0 R"), Rules{});
  EXPECT_EQ(annotated(square + " /Contents (a) /RC (<p>a</p>)"), Rules{});
  EXPECT_EQ(annotated(square + " /Contents (a) /RC (<p>b</p>)"),
      Rules{"8.9.2.3-2"});
  EXPECT_EQ(annotated(square + " /Contents (a) /RC (a)"),
      Rules{"8.9.2.3-2"});
  // A reference to an object that is not there is the null object.
  EXPECT_EQ(annotated(square + " /Contents (a) /RC 999 0 R"), Rules{});
  EXPECT_EQ(annotated(square + " /Contents (a)", "Annot", "/Alt (b)"),
      Rules{"8.9.4.2-1"});
  EXPECT_EQ(annotated("/Subtype /Stamp"), Rules{"8.9.2.4.7-1"});
  EXPECT_EQ(annotated("/Subtype /Stamp /Name /Draft"), Rules{});
  EXPECT_EQ(annotated("/Subtype /Ink"), Rules{"8.9.2.4.8-1"});
  EXPECT_EQ(annotated("/Subtype /Popup"), Rules{"8.9.2.4.9-1"});
  EXPECT_EQ(annotated("/Subtype /FileAttachment /FS <<>>"),
      Rules{"8.9.2.4.10-1"});
  EXPECT_EQ(annotated("/Subtype /Sound"), Rules{"8.9.2.4.11-1"});
  EXPECT_EQ(annotated("/Subtype /Movie"), Rules{"8.9.2.4.11-2"});
  EXPECT_EQ(annotated("/Subtype /Screen"), Rules{"8.9.2.4.12-1"});
  EXPECT_EQ(annotated("/Subtype /PrinterMark"), Rules{"8.9.2.4.14-1"});
  EXPECT_EQ(annotated("/Subtype /TrapNet"), Rules{"8.9.2.4.15-1"});
  EXPECT_EQ(annotated("/Subtype /Watermark", "P"), Rules{"8.9.2.4.16-1"});
  EXPECT_EQ(annotated("/Subtype /Watermark"), Rules{});
  EXPECT_EQ(annotated("/Subtype /3D"), Rules{"8.9.2.4.19-1"});
  EXPECT_EQ(annotated("/Subtype /RichMedia"), Rules{"8.9.2.4.19-2"});
  EXPECT_EQ(annotated("/Subtype /Link", "Link"), Rules{});
  EXPECT_EQ(annotated("/Subtype /Link", "P"), Rules{"8.2.5.20-1"});
  Ua2 d;
  d.page = "/Annots [<</Subtype /Popup>>]";
  EXPECT_EQ(broken2(d), Rules{"8.9.3.3-1"});
}

TEST(Pdfua2, Destinations) {
  Ua2 d;
  d.kids = "10 0 R 11 0 R";
  d.parents = "1 10 0 R 2 10 0 R";
  d.page = "/Tabs /S /Annots [12 0 R 13 0 R]";
  const string link = "<</Type /Annot /Subtype /Link /Rect [0 0 9 9] ";
  d.more = {element("Link",
                "[<</Type /OBJR /Obj 12 0 R>> <</Type /OBJR /Obj 13 0 R>>]"),
      element("P"), link + "/StructParent 1 /Dest [10 0 R /Fit]>>",
      link + "/StructParent 2 /A <</S /GoTo /SD [10 0 R /Fit] /D [3 0 R "
             "/Fit]>>>>"};
  EXPECT_EQ(broken2(d), Rules{});
  d.more[3] = link + "/StructParent 2 /Dest [11 0 R /Fit]>>";
  EXPECT_EQ(broken2(d), Rules{"8.2.5.20-2"});
  d.more[3] = link + "/StructParent 2 /Dest [3 0 R /Fit]>>";
  EXPECT_EQ(broken2(d), Rules{"8.8-1"});
  d.more[3] = link + "/StructParent 2 /A <</S /GoTo /D [10 0 R /Fit]>>>>";
  EXPECT_EQ(broken2(d), Rules{"8.8-2"});
  // Names, in the catalog's dictionary and in its tree.
  d.more[3] = link + "/StructParent 2 /Dest /here>>";
  d.catalog = "/Dests <</here <</SD [10 0 R /Fit]>>>>";
  EXPECT_EQ(broken2(d), Rules{});
  d.catalog = "/Dests <</here [3 0 R /Fit]>>";
  EXPECT_EQ(broken2(d), Rules{"8.8-1"});
  d.more[3] = link + "/StructParent 2 /Dest (there)>>";
  d.catalog = "/Names <</Dests <</Names [(there) <</SD [10 0 R /Fit]>>]>>>>";
  EXPECT_EQ(broken2(d), Rules{});
  d.more[3] = link + "/StructParent 2>>";
  d.catalog = "/OpenAction [3 0 R /Fit] /Outlines <</First <</Title (t) "
              "/Dest [3 0 R /Fit]>>>>";
  EXPECT_EQ(broken2(d), Rules{"8.8-1"});
  // An action of the catalog counts where it is a trigger of the catalog's.
  d.catalog = "/AA <</WC <</S /GoTo /D [3 0 R /Fit]>>>>";
  EXPECT_EQ(broken2(d), Rules{"8.8-2"});
  d.catalog = "/AA <</E <</S /GoTo /D [3 0 R /Fit]>>>>";
  EXPECT_EQ(broken2(d), Rules{});
}

TEST(Pdfua2, Forms) {
  const string field = "/Subtype /Widget /FT /Tx";
  EXPECT_EQ(annotated(field + " /Contents (a)", "Form"), Rules{});
  EXPECT_EQ(annotated(field + " /Contents (a)", "P"), Rules{"8.10.1-1"});
  EXPECT_EQ(annotated(field, "Form"), Rules{"8.10.2.3-1"});
  EXPECT_EQ(annotated(field + " /AA <<>>", "Form"),
      (Rules{"8.10.2.3-1", "8.10.2.3-2"}));
  EXPECT_EQ(annotated("/Subtype /Widget /FT /Tx /Contents () /Rect [1 1 1 1]",
                "Form"),
      Rules{"8.9.2.4.13-1"});
  Ua2 d;
  d.kids = "10 0 R";
  d.parents = "1 10 0 R 2 10 0 R";
  d.page = "/Tabs /S /Annots [11 0 R 12 0 R]";
  const string widget = "<</Type /Annot /Subtype /Widget /FT /Btn /Contents "
                        "(a) /Rect [0 0 9 9] ";
  d.more = {element("Form",
                "[<</Type /OBJR /Obj 11 0 R>> <</Type /OBJR /Obj 12 0 R>>]"),
      widget + "/StructParent 1>>", widget + "/StructParent 2>>"};
  EXPECT_EQ(broken2(d), Rules{"8.10.1-2"});
  // A label among what the Form holds, with something in it.
  d.page = "/Tabs /S /Annots [11 0 R]";
  d.more = {element("Form", "[12 0 R <</Type /OBJR /Obj 11 0 R>>]"),
      "<</Type /Annot /Subtype /Widget /FT /Btn /Rect [0 0 9 9] "
      "/StructParent 1>>",
      element("Lbl", "<</Type /MCR /MCID 9 /Pg 3 0 R>>")};
  EXPECT_EQ(broken2(d), Rules{});
  d.more[2] = element("Lbl");
  EXPECT_EQ(broken2(d), Rules{"8.10.2.3-1"});
  // Rich text says what the value says.
  Ua2 r;
  r.catalog = "/AcroForm <</Fields [10 0 R]>>";
  r.more = {"<</FT /Tx /T (a) /V (b) /RV (<p>b</p>)>>"};
  EXPECT_EQ(broken2(r), Rules{});
  r.more = {"<</FT /Tx /T (a) /V (b) /RV (<p>c</p>)>>"};
  EXPECT_EQ(broken2(r), Rules{"8.10.3.3-1"});
}

TEST(Pdfua2, FontsSharedWithPdfa) {
  Ua2 d = tagged2(marked("BT /F2 12 Tf (a) Tj ET"));
  d.resources = "/Font <</F2 <</Type /Font /Subtype /TrueType /BaseFont /A "
                "/FontDescriptor <</Flags 4>> /Encoding /WinAnsiEncoding>>>>";
  EXPECT_EQ(broken2(d), Rules{"8.4.5.7-3"});
  Ua2 c = tagged2(marked("BT /F2 12 Tf <0001> Tj ET"));
  c.resources = "/Font <</F2 11 0 R>>";
  const string system = "/CIDSystemInfo <</Registry (Adobe) /Ordering "
                        "(Identity) /Supplement 0>>";
  c.more.push_back("<</Type /Font /Subtype /Type0 /BaseFont /F /Encoding 12 "
                   "0 R /DescendantFonts [13 0 R]>>");
  c.more.push_back(stream("/Type /CMap /CMapName /Mine " + system +
          " /UseCMap /Other",
      ""));
  c.more.push_back("<</Type /Font /Subtype /CIDFontType2 /BaseFont /F " +
      system + " /CIDToGIDMap /Identity>>");
  EXPECT_EQ(broken2(c), (Rules{"8.4.5.4-1", "8.4.5.4-3"}));
}

TEST(Pdfua2, ManyFindingsOfOneRule) {
  Ua2 d;
  for (int i = 0; i < 150; i++) {
    d.kids += std::to_string(10 + i) + " 0 R ";
    d.more.push_back(element("H"));
  }
  Loaded l(d.build());
  GPDF_CheckReport * report = nullptr;
  ASSERT_EQ(gpdf_check(l.doc, GPDF_CHECK_PDFUA_2, &report), GPDF_OK);
  // A hundred of the one rule, and that Document holds one H at most.
  EXPECT_EQ(gpdf_check_finding_count(report), 101u);
  // A finding there already, and one past the hundred, are not kept again.
  EXPECT_EQ(gpdf_check_report_add(report, "8.2.5.14", 1, GPDF_Ref{}, 0),
      GPDF_OK);
  EXPECT_EQ(gpdf_check_report_add(report, "8.2.5.14", 1, GPDF_Ref{}, 0),
      GPDF_OK);
  EXPECT_EQ(gpdf_check_report_add(report, "8.2.5.12", 1, GPDF_Ref{}, 0),
      GPDF_OK);
  EXPECT_EQ(gpdf_check_finding_count(report), 102u);
  gpdf_check_report_destroy(report);
}

TEST(Pdfua2, RunningOutOfMemoryIsSaid) {
  Ua2 d = tagged2(marked(TEXT));
  d.page = "/StructParents 0 /Annots [<</Subtype /Square /StructParent 1 "
           "/Contents (a) /RC (<p>a</p>)>>]";
  d.parents = "0 [10 0 R] 1 10 0 R";
  d.kids = "10 0 R 11 0 R 12 0 R";
  d.catalog = "/AcroForm <</Fields [<</FT /Tx /V (b) /RV (<p>b</p>)>>]>> "
              "/Names <</EmbeddedFiles <</Names [(a) <<>>]>>>> /Outlines "
              "<</First <</Title (t) /Dest (n)>>>>";
  d.more.push_back(element("Table", "13 0 R", "/Ref [11 0 R]"));
  d.more.push_back(element("FENote", "", "/NS 9 0 R /Ref [10 0 R]"));
  d.more.push_back("<</S /TR /P 10 0 R /K <</S /TH /P 13 0 R /ID (a)>>>>");
  const string bytes = d.build();
  bool finished = false;
  for (size_t i = 0; !finished; i++) {
    Failing failing;
    {
      Loaded l(bytes, &failing.allocator);
      ASSERT_EQ(l.result, GPDF_OK);
      failing.left = i;
      GPDF_CheckReport * report = nullptr;
      const GPDF_Result result =
          gpdf_check(l.doc, GPDF_CHECK_PDFUA_2, &report);
      finished = !failing.failed;
      EXPECT_EQ(result, finished ? GPDF_OK : GPDF_ERR_OOM) << i;
      gpdf_check_report_destroy(report);
      failing.left = SIZE_MAX;
    }
    ASSERT_EQ(failing.live, 0u) << i;
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
