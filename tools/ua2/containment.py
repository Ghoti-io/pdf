#!/usr/bin/env python3
"""Write the containment rules of PDF/UA-2: which standard structure type may
hold which (ISO/TS 32005, Table 5), as a validator was seen to judge a probe
file for every pair of types.

Each line of DATA is a parent, then the types it never holds, those it holds at
most one of, those it does not hold once it has content or an inline element of
its own, and "content" where it holds no content of its own.

Run from the library's root: python3 tools/ua2/containment.py
"""

DATA = """
StructTreeRoot | Annot Art Artifact Aside BibEntry BlockQuote Caption Code Div DocumentFragment Em FENote Figure Form Formula H Hn Index L Lbl LBody LI Link NonStruct Note P Part Private Quote RB Reference RP RT Ruby Sect Span Strong Sub Table TBody TD TFoot TH THead Title TOC TOCI TR Warichu WP WT | Document | | content
Annot | Document Index LBody LI RB RP RT TBody TD TFoot TH THead TOC TOCI TR WP WT | Caption | Aside BlockQuote Caption DocumentFragment Form H Hn L P Reference Table Title | 
Art | Art BibEntry Document Em LBody LI Quote RB RP RT Ruby Span Strong Sub TBody TD TFoot TH THead TOCI TR Warichu WP WT | Caption H |  | content
Artifact |  | Caption H |  | 
Aside | Aside BibEntry Em LBody LI Quote RB RP RT Ruby Span Strong Sub TBody TD TFoot TH THead Title TOCI TR Warichu WP WT | Caption H |  | 
BibEntry | Art Aside BlockQuote Caption Code Document DocumentFragment H Hn Index L LBody LI RB RP RT Sect Table TBody TD TFoot TH THead Title TOC TOCI TR WP WT |  |  | 
BlockQuote | Aside BibEntry Em LBody LI Quote RB RP RT Ruby Span Strong Sub TBody TD TFoot TH THead Title TOCI TR Warichu WP WT | Caption H |  | 
Caption | Caption Document LBody LI RB RP RT TBody TD TFoot TH THead Title TOC TOCI TR WP WT | H | DocumentFragment | 
Code | Document H Hn LBody LI RB RP RT TBody TD TFoot TH THead Title TOC TOCI TR WP WT | Caption | DocumentFragment | 
Document | BibEntry Caption Em Lbl LBody LI Quote RB Reference RP RT Ruby Span Strong Sub TBody TD TFoot TH THead TOCI TR Warichu WP WT | H |  | content
DocumentFragment | BibEntry Caption Em Lbl LBody LI Quote RB Reference RP RT Ruby Span Strong Sub TBody TD TFoot TH THead TOCI TR Warichu WP WT | H |  | content
Em | Art Aside BlockQuote Caption Div Document DocumentFragment H Hn Index L LBody LI P Part RB RP RT Sect Table TBody TD TFoot TH THead Title TOC TOCI TR WP WT |  |  | 
FENote | Document H Hn LBody LI RB RP RT TBody TD TFoot TH THead Title TOC TOCI TR WP WT | Caption | Caption DocumentFragment | 
Figure | Document DocumentFragment LBody LI RB RP RT Sub TBody TD TFoot TH THead Title TOC TOCI TR WP WT | Caption H |  | 
Form | Annot Art Aside BlockQuote Document DocumentFragment Em Form H Hn Index LBody LI Link P Quote RB RP RT Ruby Sect Span Strong Sub TBody TD TFoot TH THead Title TOC TOCI TR Warichu WP WT | Caption | Code Figure Formula L Reference Table | 
Formula | Art Document DocumentFragment LBody LI RB RP RT Sect TBody TD TFoot TH THead Title TOC TOCI TR WP WT | Caption H |  | 
H | Art Aside BlockQuote Caption Div Document DocumentFragment H Hn Index L LBody LI P Part RB RP RT Table TBody TD TFoot TH THead Title TOC TOCI TR WP WT | Sect |  | 
Hn | Art Aside BlockQuote Caption Div Document DocumentFragment H Hn Index L LBody LI P Part RB RP RT Table TBody TD TFoot TH THead Title TOC TOCI TR WP WT | Sect |  | 
Index | Art Aside BibEntry BlockQuote Code Document DocumentFragment Em Form Index Lbl LBody LI Link Quote RB RP RT Ruby Span Strong Sub TBody TD TFoot TH THead Title TOC TOCI TR Warichu WP WT | Caption |  | content
L | Annot Art Aside BibEntry BlockQuote Code Div Document DocumentFragment Em FENote Figure Form Formula H Hn Index Lbl LBody Link Note P Part Quote RB Reference RP RT Ruby Sect Span Strong Sub Table TBody TD TFoot TH THead Title TOC TOCI TR Warichu WP WT | Caption |  | content
LBody | Document DocumentFragment Lbl LBody LI RB RP RT TBody TD TFoot TH THead Title TOC TOCI TR WP WT | Caption H |  | 
LI | Annot Art Aside BibEntry BlockQuote Caption Code Document DocumentFragment Em FENote Figure Form Formula H Hn Index L LI Link Note P Part Quote RB Reference RP RT Ruby Sect Span Strong Sub Table TBody TD TFoot TH THead Title TOC TOCI TR Warichu WP WT |  |  | 
Lbl | Art Aside BlockQuote Caption Div Document DocumentFragment H Hn Index L Lbl LBody LI P Part RB RP RT Sect Table TBody TD TFoot TH THead Title TOC TOCI TR WP WT |  |  | 
Link | Document Index LBody LI RB RP RT TBody TD TFoot TH THead TOC TOCI TR WP WT | Caption | Aside BlockQuote Caption DocumentFragment Form H Hn L P Table Title | 
Note | Document H Hn LBody LI RB RP RT TBody TD TFoot TH THead Title TOC TOCI TR WP WT | Caption | DocumentFragment | 
P | Art Aside BlockQuote Caption Div Document DocumentFragment H Hn Index LBody LI P Part RB RP RT Sect TBody TD TFoot TH THead Title TOC TOCI TR WP WT |  |  | 
Quote | Art Aside BlockQuote Caption Document DocumentFragment H Hn Index L LBody LI P Part RB RP RT Sect Table TBody TD TFoot TH THead Title TOC TOCI TR WP WT |  |  | 
RB | Art Aside BibEntry BlockQuote Caption Code Div Document DocumentFragment FENote Figure Formula H Hn Index L Lbl LBody LI Note P Part RB RP RT Ruby Sect Table TBody TD TFoot TH THead Title TOC TOCI TR Warichu WP WT |  |  | 
RP | Art Aside BibEntry BlockQuote Caption Code Div Document DocumentFragment FENote Figure Formula H Hn Index L Lbl LBody LI Note P Part RB RP RT Ruby Sect Table TBody TD TFoot TH THead Title TOC TOCI TR Warichu WP WT |  |  | 
RT | Art Aside BibEntry BlockQuote Caption Code Div Document DocumentFragment FENote Figure Formula H Hn Index L Lbl LBody LI Note P Part RB RP RT Ruby Sect Table TBody TD TFoot TH THead Title TOC TOCI TR Warichu WP WT |  |  | 
Reference | Document Index LBody LI RB RP RT TBody TD TFoot TH THead TOC TOCI TR WP WT | Caption | Aside BlockQuote Caption DocumentFragment Form H Hn L P Table Title | 
Ruby | Annot Art Artifact Aside BibEntry BlockQuote Caption Code Div Document DocumentFragment Em FENote Figure Form Formula H Hn Index L Lbl LBody LI Link Note P Part Quote Reference Ruby Sect Span Strong Sub Table TBody TD TFoot TH THead Title TOC TOCI TR Warichu WP WT |  |  | 
Sect | BibEntry Document Em LBody LI Quote RB RP RT Ruby Span Strong Sub TBody TD TFoot TH THead TOCI TR Warichu WP WT | H |  | content
Span | Art Aside BlockQuote Caption Div Document DocumentFragment H Hn Index L LBody LI P Part RB RP RT Sect Table TBody TD TFoot TH THead Title TOC TOCI TR WP WT |  |  | 
Strong | Art Aside BlockQuote Caption Div Document DocumentFragment H Hn Index L LBody LI P Part RB RP RT Sect Table TBody TD TFoot TH THead Title TOC TOCI TR WP WT |  |  | 
Sub | Art Aside BlockQuote Caption Div Document DocumentFragment H Hn Index LBody LI P Part RB RP RT Sect Sub Table TBody TD TFoot TH THead Title TOC TOCI TR WP WT |  |  | 
TBody | Annot Art Aside BibEntry BlockQuote Caption Code Div Document DocumentFragment Em FENote Figure Form Formula H Hn Index L Lbl LBody LI Link Note P Part Quote RB Reference RP RT Ruby Sect Span Strong Sub Table TBody TD TFoot TH THead Title TOC TOCI Warichu WP WT |  |  | content
TD | Aside BlockQuote Caption Document DocumentFragment LBody LI Part RB RP RT Sub TBody TD TFoot TH THead Title TOC TOCI TR WP WT | H |  | 
TFoot | Annot Art Aside BibEntry BlockQuote Caption Code Div Document DocumentFragment Em FENote Figure Form Formula H Hn Index L Lbl LBody LI Link Note P Part Quote RB Reference RP RT Ruby Sect Span Strong Sub Table TBody TD TFoot TH THead Title TOC TOCI Warichu WP WT |  |  | content
TH | Aside BlockQuote Caption Document DocumentFragment LBody LI Part RB RP RT Sub TBody TD TFoot TH THead Title TOC TOCI TR WP WT | H |  | 
THead | Annot Art Aside BibEntry BlockQuote Caption Code Div Document DocumentFragment Em FENote Figure Form Formula H Hn Index L Lbl LBody LI Link Note P Part Quote RB Reference RP RT Ruby Sect Span Strong Sub Table TBody TD TFoot TH THead Title TOC TOCI Warichu WP WT |  |  | content
TOC | Annot Art Aside BibEntry BlockQuote Code Div Document DocumentFragment Em FENote Figure Form Formula H Hn Index L Lbl LBody LI Link Note P Quote RB Reference RP RT Ruby Sect Span Strong Sub Table TBody TD TFoot TH THead Title TR Warichu WP WT | Caption |  | content
TOCI | Art Aside BibEntry BlockQuote Caption Code Document DocumentFragment Em FENote Figure Form Formula H Hn Index L LBody LI Link Note Part Quote RB RP RT Ruby Sect Span Strong Sub Table TBody TD TFoot TH THead Title TOCI TR Warichu WP WT |  |  | content
TR | Annot Art Aside BibEntry BlockQuote Caption Code Div Document DocumentFragment Em FENote Figure Form Formula H Hn Index L Lbl LBody LI Link Note P Part Quote RB Reference RP RT Ruby Sect Span Strong Sub Table TBody TFoot THead Title TOC TOCI TR Warichu WP WT |  |  | content
Table | Annot Art Aside BibEntry BlockQuote Code Div Document DocumentFragment Em FENote Figure Form Formula H Hn Index L Lbl LBody LI Link Note P Part Quote RB Reference RP RT Ruby Sect Span Strong Sub Table TD TH Title TOC TOCI Warichu WP WT | Caption TFoot THead |  | content
Title | Art BlockQuote Document DocumentFragment H Hn Index LBody LI RB RP RT Sect Sub TBody TD TFoot TH THead Title TOC TOCI TR WP WT | Caption |  | 
WP | Art Aside BibEntry BlockQuote Caption Code Div Document DocumentFragment FENote Figure Formula H Hn Index L Lbl LBody LI Note P Part RB RP RT Ruby Sect Table TBody TD TFoot TH THead Title TOC TOCI TR Warichu WP WT |  |  | 
WT | Art Aside BibEntry BlockQuote Caption Code Div Document DocumentFragment FENote Figure Formula H Hn Index L Lbl LBody LI Note P Part RB RP RT Ruby Sect Table TBody TD TFoot TH THead Title TOC TOCI TR Warichu WP WT |  |  | 
Warichu | Annot Art Artifact Aside BibEntry BlockQuote Caption Code Div Document DocumentFragment Em FENote Figure Form Formula H Hn Index L Lbl LBody LI Link Note P Part Quote RB Reference RP RT Ruby Sect Span Strong Sub Table TBody TD TFoot TH THead Title TOC TOCI TR Warichu |  |  | 
"""

# A Caption counted only while the parent groups, and refused otherwise: two
# requirements of one clause.
BOTH = {"Annot", "FENote", "Link", "Reference"}

HEAD = """/*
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

/* Generated by tools/ua2/containment.py; do not edit. */
"""


def enum(name):
    special = {"StructTreeRoot": "UA_ROOT", "LBody": "UA_LBODY",
               "Hn": "UA_HN", "DocumentFragment": "UA_DOCUMENTFRAGMENT"}
    return special.get(name, "UA_" + name.upper())


def main():
    rows = []
    for line in DATA.strip().splitlines():
        parent, never, once, inline, content = (
            field.strip() for field in line.split("|"))
        rows.append((parent, never.split(), once.split(), inline.split(),
                     content == "content"))
    names = sorted({r[0] for r in rows} |
                   {c for r in rows for kids in r[1:4] for c in kids} |
                   {"Div", "NonStruct", "Part", "Private"}, key=str.lower)
    column = {name: i + 1 for i, name in enumerate(names)}
    rules = []
    cells = []
    contents = {}

    def rule(parent, child, test, text):
        rules.append('{"Table 5. %s-%s", %d, "%s", GPDF_CHECK_CHECKED},'
                     % (parent, child, test, text))
        return len(rules)

    for parent, never, once, inline, content in rows:
        who = "The root" if parent == "StructTreeRoot" else parent
        for child in names:
            forbid = twice = beside = 0
            if child in never:
                forbid = rule(parent, child, 1, "%s holds no %s" % (who, child))
            if child in once:
                many = "exactly" if parent == "StructTreeRoot" else "at most"
                twice = rule(parent, child, 1,
                             "%s holds %s one %s" % (who, many, child))
            if child in inline:
                test = 2 if parent in BOTH and child == "Caption" else 1
                beside = rule(
                    parent, child, test,
                    "%s holds no %s beside content or inline elements"
                    % (who, child))
            if forbid or twice or beside:
                cells.append("[%d][%d] = {%d, %d, %d},"
                             % (column[parent], column[child], forbid, twice,
                                beside))
        if content:
            contents[parent] = rule(parent, "content", 1,
                                    "%s holds no content of its own" % who)
    with open("src/doc/check_ua2_table.inc", "w") as out:
        out.write(HEAD + "\n" + "\n".join(rules) + "\n")
    with open("src/doc/check_ua2_matrix.inc", "w") as out:
        out.write(HEAD + "\n")
        out.write("#define UA2_COLUMNS %d\n\n" % (len(names) + 1))
        out.write("/* The column of a type; 0 for one the table does not "
                  "have. */\n")
        out.write("static const uint8_t COLUMN[UA2_TYPES] = {\n")
        for name in names:
            out.write("    [%s] = %d,\n" % (enum(name), column[name]))
        for level in range(1, 7):
            out.write("    [UA_H%d] = %d,\n" % (level, column["Hn"]))
        out.write("};\n\n")
        out.write("/* The rules of a pair, each the place in the table of rules "
                  "plus one. */\n")
        out.write("static const struct {\n  uint16_t never, once, inlined;\n"
                  "} CELLS[UA2_COLUMNS][UA2_COLUMNS] = {\n")
        out.write("".join("    %s\n" % c for c in cells))
        out.write("};\n\n")
        out.write("/* The rule that a type holds no content of its own. */\n")
        out.write("static const uint16_t CONTENT[UA2_COLUMNS] = {\n")
        for parent, at in contents.items():
            out.write("    [%d] = %d,\n" % (column[parent], at))
        out.write("};\n")


if __name__ == "__main__":
    main()
