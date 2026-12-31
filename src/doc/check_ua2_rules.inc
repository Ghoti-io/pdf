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

/* The requirements of PDF/UA-2 (ISO 14289-2), in the order of the clauses.
 * Tests from 101 are those only a person can judge.  The containment rules of
 * ISO/TS 32005 follow them, in check_ua2_table.inc. */

{"5", 1, "The metadata says it follows PDF/UA", GPDF_CHECK_CHECKED},
{"5", 2, "pdfuaid:part is 2", GPDF_CHECK_CHECKED},
{"5", 3, "The part property has the prefix pdfuaid", GPDF_CHECK_CHECKED},
{"5", 4, "The rev property has the prefix pdfuaid", GPDF_CHECK_CHECKED},
{"5", 5, "pdfuaid:rev is 2024", GPDF_CHECK_CHECKED},
{"6.1", 1, "The header or the catalog's Version says PDF 2.0", GPDF_CHECK_CHECKED},
{"6.2", 1, "The catalog's MarkInfo has Marked true", GPDF_CHECK_CHECKED},
{"8.2", 101, "The tags give the content in a logical reading order", GPDF_CHECK_HUMAN},
{"8.2", 102, "Each element's type fits what its content is", GPDF_CHECK_HUMAN},
{"8.2", 103, "Content marked as an artifact is not real content, and the reverse", GPDF_CHECK_HUMAN},
{"8.2", 104, "Alternative and replacement text say what the content says", GPDF_CHECK_HUMAN},
{"8.2", 105, "Nothing is told by color, shape or position alone", GPDF_CHECK_HUMAN},
{"8.2", 106, "Flashing or flickering content does not harm", GPDF_CHECK_HUMAN},
{"8.2.1", 1, "The document has a structure tree", GPDF_CHECK_CHECKED},
{"8.2.1", 2, "Every structure element names its parent", GPDF_CHECK_CHECKED},
{"8.2.2", 1, "All content is tagged or marked as an artifact", GPDF_CHECK_CHECKED},
{"8.2.4", 1, "Each structure type is standard in its namespace or role mapped to one that is", GPDF_CHECK_CHECKED},
{"8.2.4", 2, "The role maps have no circle", GPDF_CHECK_CHECKED},
{"8.2.4", 3, "A namespace does not map a type to another of the same namespace", GPDF_CHECK_CHECKED},
{"8.2.4", 4, "A standard structure type is not role mapped to one that is not", GPDF_CHECK_CHECKED},
{"8.2.5.2", 1, "The structure tree root holds one Document element", GPDF_CHECK_CHECKED},
{"8.2.5.2", 2, "That Document element is of the PDF 2.0 namespace", GPDF_CHECK_CHECKED},
{"8.2.5.8", 1, "A TOCI, or an element within it, has a Ref", GPDF_CHECK_CHECKED},
{"8.2.5.12", 1, "The H type is not used", GPDF_CHECK_CHECKED},
{"8.2.5.14", 1, "The Note type is not used", GPDF_CHECK_CHECKED},
{"8.2.5.14", 2, "What refers to an FENote is referred to by it", GPDF_CHECK_CHECKED},
{"8.2.5.14", 3, "What an FENote refers to refers back to it", GPDF_CHECK_CHECKED},
{"8.2.5.14", 4, "A NoteType is Footnote, Endnote or None", GPDF_CHECK_CHECKED},
{"8.2.5.20", 1, "A link annotation's element is a Link or a Reference", GPDF_CHECK_CHECKED},
{"8.2.5.20", 2, "The link annotations of one element lead to one place", GPDF_CHECK_CHECKED},
{"8.2.5.23", 1, "A Ruby holds RB and RT, or RB, RP, RT and RP", GPDF_CHECK_CHECKED},
{"8.2.5.24", 1, "A Warichu holds WP, WT and WP", GPDF_CHECK_CHECKED},
{"8.2.5.25", 1, "A list with labeled items has a ListNumbering other than None", GPDF_CHECK_CHECKED},
{"8.2.5.25", 2, "A list item's content is inside its Lbl or LBody", GPDF_CHECK_CHECKED},
{"8.2.5.26", 1, "Table cells do not overlap", GPDF_CHECK_CHECKED},
{"8.2.5.26", 2, "Table columns have one height, and no cell leaves its row group", GPDF_CHECK_CHECKED},
{"8.2.5.26", 3, "No table row is wider than the first", GPDF_CHECK_CHECKED},
{"8.2.5.26", 4, "No table row is narrower than the first", GPDF_CHECK_CHECKED},
{"8.2.5.26", 5, "Each cell has a header that can be determined", GPDF_CHECK_CHECKED},
{"8.2.5.26", 6, "Each cell's Headers name header cells of the table", GPDF_CHECK_CHECKED},
{"8.2.5.27", 1, "A Caption is the first or last of what its element holds", GPDF_CHECK_CHECKED},
{"8.2.5.28.2", 1, "A Figure has Alt or ActualText", GPDF_CHECK_CHECKED},
{"8.2.5.29", 1, "MathML is inside a Formula", GPDF_CHECK_CHECKED},
{"8.4.3", 1, "Private use characters of shown text have ActualText or Alt", GPDF_CHECK_GLYPHS},
{"8.4.3", 2, "ActualText has no private use characters", GPDF_CHECK_CHECKED},
{"8.4.3", 3, "Alt has no private use characters", GPDF_CHECK_CHECKED},
{"8.4.4", 1, "The catalog states the document's language", GPDF_CHECK_CHECKED},
{"8.4.4", 2, "Each Lang is a language tag", GPDF_CHECK_CHECKED},
{"8.4.5.3.1", 1, "A composite font's CIDSystemInfo suits its CMap's", GPDF_CHECK_CHECKED},
{"8.4.5.3.2", 1, "An embedded CIDFontType2 has a CIDToGIDMap", GPDF_CHECK_CHECKED},
{"8.4.5.4", 1, "A CMap is predefined or embedded", GPDF_CHECK_CHECKED},
{"8.4.5.4", 2, "An embedded CMap's WMode agrees with its dictionary's", GPDF_CHECK_CHECKED},
{"8.4.5.4", 3, "A CMap uses no CMap but a predefined one", GPDF_CHECK_CHECKED},
{"8.4.5.5.1", 1, "Fonts used to show text are embedded", GPDF_CHECK_GLYPHS},
{"8.4.5.5.1", 2, "Embedded fonts have the glyphs shown", GPDF_CHECK_GLYPHS},
{"8.4.5.6", 1, "A font's widths agree with its program's", GPDF_CHECK_GLYPHS},
{"8.4.5.7", 1, "A non-symbolic TrueType program has a cmap its encoding can use", GPDF_CHECK_GLYPHS},
{"8.4.5.7", 2, "A non-symbolic TrueType font has a named encoding, and Differences of listed names only", GPDF_CHECK_CHECKED},
{"8.4.5.7", 3, "A symbolic TrueType font has no Encoding", GPDF_CHECK_CHECKED},
{"8.4.5.7", 4, "A symbolic TrueType program has a cmap that can be used", GPDF_CHECK_GLYPHS},
{"8.4.5.8", 1, "Each character shown has a Unicode value", GPDF_CHECK_GLYPHS},
{"8.4.5.8", 2, "ToUnicode maps to no U+0000, U+FEFF or U+FFFE", GPDF_CHECK_GLYPHS},
{"8.4.5.9", 1, "No text shows the .notdef glyph", GPDF_CHECK_GLYPHS},
{"8.6", 1, "Outline titles and Lang have no private use characters", GPDF_CHECK_CHECKED},
{"8.7", 1, "Every optional content configuration has a name", GPDF_CHECK_CHECKED},
{"8.7", 2, "No optional content configuration has an AS entry", GPDF_CHECK_CHECKED},
{"8.8", 1, "Destinations within the document are structure destinations", GPDF_CHECK_CHECKED},
{"8.8", 2, "A GoTo action has a structure destination", GPDF_CHECK_CHECKED},
{"8.9.2.2", 1, "An annotation in the structure tree is not invisible", GPDF_CHECK_CHECKED},
{"8.9.2.2", 2, "An annotation is not NoView unless it toggles that", GPDF_CHECK_CHECKED},
{"8.9.2.3", 1, "A markup annotation's element is an Annot", GPDF_CHECK_CHECKED},
{"8.9.2.3", 2, "A markup annotation's RC and Contents say the same", GPDF_CHECK_CHECKED},
{"8.9.2.4.7", 1, "A stamp has a Name or Contents", GPDF_CHECK_CHECKED},
{"8.9.2.4.8", 1, "An ink annotation has Contents", GPDF_CHECK_CHECKED},
{"8.9.2.4.9", 1, "A popup annotation is not in the structure tree", GPDF_CHECK_CHECKED},
{"8.9.2.4.10", 1, "A file attachment's file specification has AFRelationship", GPDF_CHECK_CHECKED},
{"8.9.2.4.11", 1, "Sound annotations are not used", GPDF_CHECK_CHECKED},
{"8.9.2.4.11", 2, "Movie annotations are not used", GPDF_CHECK_CHECKED},
{"8.9.2.4.12", 1, "A screen annotation has Contents", GPDF_CHECK_CHECKED},
{"8.9.2.4.13", 1, "A widget of no size is an artifact", GPDF_CHECK_CHECKED},
{"8.9.2.4.14", 1, "A printer's mark is an artifact", GPDF_CHECK_CHECKED},
{"8.9.2.4.15", 1, "TrapNet annotations are not used", GPDF_CHECK_CHECKED},
{"8.9.2.4.16", 1, "A watermark in the structure tree is in an Annot element", GPDF_CHECK_CHECKED},
{"8.9.2.4.19", 1, "A 3D annotation has Contents", GPDF_CHECK_CHECKED},
{"8.9.2.4.19", 2, "A rich media annotation has Contents", GPDF_CHECK_CHECKED},
{"8.9.3.3", 1, "A page with annotations gives the order of tabbing", GPDF_CHECK_CHECKED},
{"8.9.4.2", 1, "An annotation's Contents and its element's Alt are the same", GPDF_CHECK_CHECKED},
{"8.10.1", 1, "A field's widget is in a Form element", GPDF_CHECK_CHECKED},
{"8.10.1", 2, "A Form element holds one widget", GPDF_CHECK_CHECKED},
{"8.10.1", 3, "The document has no XFA form", GPDF_CHECK_CHECKED},
{"8.10.2.3", 1, "A widget has a label or Contents", GPDF_CHECK_CHECKED},
{"8.10.2.3", 2, "A widget with additional actions has Contents", GPDF_CHECK_CHECKED},
{"8.10.3.3", 1, "A text field's RV and V say the same", GPDF_CHECK_CHECKED},
{"8.10.3.5", 1, "A signature field's appearance is described", GPDF_CHECK_NOT_CHECKED},
{"8.11.1", 1, "The metadata gives the document a dc:title", GPDF_CHECK_CHECKED},
{"8.11.1", 2, "The catalog has an XMP metadata stream", GPDF_CHECK_CHECKED},
{"8.11.2", 1, "The viewer preferences show the title, not the file name", GPDF_CHECK_CHECKED},
{"8.14.1", 1, "Every embedded file's specification has a Desc", GPDF_CHECK_CHECKED},
