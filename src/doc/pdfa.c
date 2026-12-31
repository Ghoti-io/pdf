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

/*
 * PDF/A's rules about what a document holds, in PDF/A-2's numbering where a
 * rule is shared (see pdfa_parts.c).  The walk goes where the standard's
 * subject matter is reached from: the catalog, the pages, their annotations
 * and resources, and the content streams.  An object is looked at once, but
 * for a form, a pattern, an image and a Type 3 font, which are judged in each
 * state they are painted in.
 */

#include "pdfa_internal.h"
#include "check_ua_internal.h"
#include <ghoti.io/pdf/content.h>
#include <ghoti.io/pdf/filter.h>
#include <ghoti.io/pdf/metadata.h>
#include <ghoti.io/pdf/object.h>
#include <stdlib.h>
#include <string.h>

#define MOST_DEPTH 32

/* A form, an image or a Type 3 font is judged once for each graphics state it
 * is painted in, up to this many, and no file has more judged again than these
 * two caps.  Past them it stands as already judged. */
#define MOST_STATES 32
#define MOST_AGAIN 4096
#define MOST_AGAIN_BYTES (64u * 1024u * 1024u)
/* Streams painted from within one another that are followed: each level costs
 * stack, and a file can write a chain of any length. */
#define MOST_NESTED 256

/* ---- The walk ---------------------------------------------------------- */

/* Device color spaces, as bits. */
enum { GRAY = 1, RGB = 2, CMYK = 4 };

/* What of the graphics state makes paint transparent. */
typedef struct {
  bool fill;   /* `ca` below 1. */
  bool stroke; /* `CA` below 1. */
  bool blend;
  bool mask;
} Sheer;

/* What of its caller's graphics state a form XObject or a glyph procedure
 * starts with.  All zero for a stream that starts afresh. */
typedef struct {
  bool unset_stroke; /* No color has been set, so that it paints in */
  bool unset_fill;   /* DeviceGray. */
  bool stroke_icc_cmyk;
  bool fill_icc_cmyk;
  bool stroke_overprint;
  bool fill_overprint;
  int64_t mode;                /* Of overprinting. */
  int64_t render;              /* The text rendering mode. */
  const GPDF_Object * font;    /* The text font, as the resources give it, */
  const GPDF_Object * font_resources; /* and the resources around it. */
  Sheer sheer;
} Inherit;

/* Everything a judgment of one object can depend on. */
typedef struct {
  uint32_t state; /* The bits of state_of(). */
  const GPDF_Object * font;
  const GPDF_Object * font_resources;
  const GPDF_Object * blend_profile;
  const GPDF_Object * intent_profile;
  const GPDF_Object * outer; /* The caller's resources. */
} Key;

typedef struct {
  Key key;
  uint32_t before;   /* The one before of the same object, plus 1. */
  bool leaned;       /* The caller's resources were looked in. */
  bool active;       /* Being walked now. */
  bool transparent;  /* What it paints is transparent. */
  uint8_t sheer[32]; /* The codes of a Type 3 font whose glyphs are. */
} Judged;

typedef struct {
  GPDF_Doc * doc;
  GPDF_CheckReport * report;
  GPDF_Result result;   /* The first failure that ends the check. */
  unsigned * seen;      /* By object number: what has walked it. */
  uint32_t limit;       /* Of `seen`. */
  unsigned intent;      /* The output intent's color, one of the bits or 0. */
  bool has_intent;
  size_t page;          /* Being walked, or GPDF_NO_PAGE. */
  GPDF_Ref at;          /* The nearest enclosing object with a number. */
  bool transparent;     /* The page being walked draws with transparency. */
  bool fresh;           /* The stream about to be walked starts with the
                         * initial colors, as a tiling pattern's does. */
  unsigned masking;     /* Inside a soft mask's group, whose colors are not
                         * shown and so are not held to the intent. */
  const GPDF_Object * spot[64][3]; /* Name, alternate, transform. */
  size_t spot_count;
  uint8_t * associated; /* By object number: named by an AF entry. */
  int part;             /* Of PDF/A, 1 to 4. */
  char flavor;          /* The level's conformance letter, or 0. */
  /* Part 4 only. */
  const GPDF_Object * outer; /* The resources around the stream's own. */
  bool unresolved;           /* A name of the operator is defined nowhere. */
  unsigned blend;            /* The blending space: a device bit, or 0. */
  const GPDF_Object * blend_profile;
  const GPDF_Object * intent_profile;
  const GPDF_Object * compared[2]; /* The last two profiles compared, */
  bool same;                       /* and whether they are alike. */
  bool grouping; /* Walking a group's own color space. */
  bool glyph;    /* Walking a Type 3 glyph procedure. */
  Inherit inherit; /* What the stream about to be walked inherits. */
  bool leaned;     /* The stream being walked has looked in `outer`. */
  unsigned nested; /* Streams being walked. */
  uint32_t * judged_at; /* By object number: the latest judgment, plus 1. */
  Judged * judged;
  size_t judged_count;
  size_t judged_room;
  uint32_t again;       /* Judgments after an object's first, */
  uint64_t again_bytes; /* and the bytes decoded for them. */
} Check;

/* What an object was walked as, one bit each, so that it is looked at once in
 * each role. */
enum {
  AS_STATE = 4,
  AS_ACTION = 8,
  AS_FIELD = 16,
  AS_SPACE = 32,
  AS_PATTERN = 64,
  AS_FONT = 128,
  AS_OTHER = 256,
  AS_ANNOTATION = 512,
  AS_CID_MAP = 1024
};

static void found(Check * c, const char * clause, int test) {
  if (!gpdf_pdfa_found(c->report, clause, test, c->at, c->page)) {
    c->result = GPDF_ERR_OOM;
  }
}

/* A finding under the part's own numbers. */
static void own_found(Check * c, const char * clause, int test) {
  if (!gpdf_pdfa_own(c->report, clause, test, c->at, c->page)) {
    c->result = GPDF_ERR_OOM;
  }
}

/* Failures that say the check cannot go on. */
static bool failed(Check * c, GPDF_Result result) {
  if (result == GPDF_ERR_OOM || result == GPDF_ERR_IO) {
    c->result = result;
  }
  return result != GPDF_OK;
}

/* What `object` refers to; NULL where there is nothing to look at. */
static const GPDF_Object * resolve(Check * c, const GPDF_Object * object) {
  const GPDF_Object * out = NULL;
  if (!object || c->result != GPDF_OK ||
      failed(c, gpdf_doc_get(c->doc, object, &out))) {
    return NULL;
  }
  return gpdf_object_type(out) == GPDF_OBJECT_NULL ? NULL : out;
}

/* A dictionary, or a stream's. */
static const GPDF_Object * dictionary_of(const GPDF_Object * object) {
  if (gpdf_object_type(object) == GPDF_OBJECT_STREAM) {
    return gpdf_stream_dictionary(object);
  }
  return gpdf_object_type(object) == GPDF_OBJECT_DICTIONARY ? object : NULL;
}

static const GPDF_Object * entry(const GPDF_Object * object, const char * key) {
  return gpdf_dictionary_find(dictionary_of(object), key);
}

static const GPDF_Object * get(
    Check * c, const GPDF_Object * object, const char * key) {
  return resolve(c, entry(object, key));
}

static bool is_name(const GPDF_Object * object, const char * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(object, &bytes, &length) == GPDF_OK &&
      length == strlen(name) && !memcmp(bytes, name, length);
}

static bool one_of(const GPDF_Object * object, const char * const * names) {
  for (; *names; names++) {
    if (is_name(object, *names)) {
      return true;
    }
  }
  return false;
}

/* Step into `object`, remembering where findings belong: false when it has been
 * walked in this role already. */
static bool enter(Check * c, const GPDF_Object * object, unsigned role,
    GPDF_Ref * before) {
  *before = c->at;
  GPDF_Ref ref = {0, 0};
  if (gpdf_object_reference(object, &ref) != GPDF_OK) {
    return true;
  }
  if (ref.number >= c->limit || (c->seen[ref.number] & role)) {
    return false;
  }
  c->seen[ref.number] |= role;
  c->at = ref;
  return true;
}

/* ---- Judging an object in each state it is painted in ------------------- */

/* What is judged under an object's number, besides forms and patterns. */
#define AS_GLYPHS (1u << 23)
#define AS_PICTURE (1u << 24)

static unsigned state_of(const Check * c) {
  const Inherit * in = &c->inherit;
  const unsigned render =
      in->render >= 0 && in->render < 7 ? (unsigned)in->render : 7u;
  const bool flags[] = {in->unset_stroke, in->unset_fill, in->stroke_icc_cmyk,
      in->fill_icc_cmyk, in->stroke_overprint, in->fill_overprint,
      in->mode == 1, in->sheer.fill, in->sheer.stroke, in->sheer.blend,
      in->sheer.mask, c->masking != 0, c->has_intent, c->glyph};
  unsigned state = 0;
  for (size_t i = 0; i < sizeof flags / sizeof flags[0]; i++) {
    state |= (unsigned)flags[i] << i;
  }
  return state | render << 14 | c->blend << 17 | c->intent << 20;
}

/* The key for painting here, from resources `outer`. */
static Key key_of(Check * c, const GPDF_Object * outer) {
  const Key key = {state_of(c), resolve(c, c->inherit.font),
      c->inherit.font_resources, c->blend_profile, c->intent_profile, outer};
  return key;
}

/* Judge `number` for `key`: the judgment to walk under, or one already made,
 * which `*walk` tells apart.  NULL where there is neither, for an object that
 * paints itself or has been judged as often as it will be.  `own` says it has
 * resources of its own, so that its caller's matter only if it looks there. */
static Judged * judge(
    Check * c, uint32_t number, const Key * key, bool own, bool * walk) {
  *walk = false;
  uint32_t states = 0;
  bool active = false;
  for (uint32_t i = c->judged_at[number]; i; i = c->judged[i - 1].before) {
    Judged * had = &c->judged[i - 1];
    if (had->key.state == key->state && had->key.font == key->font &&
        had->key.font_resources == key->font_resources &&
        had->key.blend_profile == key->blend_profile &&
        had->key.intent_profile == key->intent_profile &&
        (!had->leaned || had->key.outer == key->outer)) {
      return had;
    }
    active = active || had->active;
    states++;
  }
  if (active || states >= MOST_STATES ||
      (states &&
          (c->again >= MOST_AGAIN || c->again_bytes >= MOST_AGAIN_BYTES))) {
    return NULL;
  }
  if (c->judged_count == c->judged_room) {
    const GPDF_Allocator * a = gpdf_doc_allocator(c->doc);
    const size_t room = c->judged_room ? c->judged_room * 2 : 32;
    Judged * grown = room > UINT32_MAX / 2
        ? NULL
        : a->realloc_fn(a->ctx, c->judged, room * sizeof *grown);
    if (!grown) {
      c->result = GPDF_ERR_OOM;
      return NULL;
    }
    c->judged = grown;
    c->judged_room = room;
  }
  c->again += states != 0;
  Judged * now = &c->judged[c->judged_count];
  memset(now, 0, sizeof *now);
  now->key = *key;
  now->before = c->judged_at[number];
  now->leaned = !own;
  c->judged_at[number] = (uint32_t)++c->judged_count;
  *walk = true;
  return now;
}

/* Decode a stream to be walked.  What a later judgment decodes is held to the
 * check's own cap and not the document's, so that judging again cannot leave a
 * later page unread. */
static bool decode_to_walk(Check * c, const GPDF_Object * stream, bool again,
    GPDF_Decoded * out) {
  const uint64_t had = c->doc->decoded_total;
  const bool read =
      !failed(c, gpdf_doc_stream_decode(c->doc, stream, out));
  if (again) {
    c->again_bytes += c->doc->decoded_total - had;
    c->doc->decoded_total = had;
  }
  return read;
}

static bool valid_utf8(const uint8_t * s, size_t n) {
  size_t i = 0;
  while (i < n) {
    const uint8_t b = s[i];
    const size_t more = b < 0x80 ? 0
        : (b & 0xE0) == 0xC0 && b >= 0xC2 ? 1
        : (b & 0xF0) == 0xE0 ? 2
        : (b & 0xF8) == 0xF0 && b <= 0xF4 ? 3
                                           : 4;
    if (more > 3 || i + more >= n) {
      return false;
    }
    for (size_t k = 1; k <= more; k++) {
      if ((s[i + k] & 0xC0) != 0x80) {
        return false;
      }
    }
    i += more + 1;
  }
  return true;
}

static void check_utf8_name(Check * c, const GPDF_Object * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  if (gpdf_object_name(name, &bytes, &length) == GPDF_OK &&
      !valid_utf8(bytes, length)) {
    found(c, "6.1.8", 1);
  }
}

/* The names of fonts and colorants a resource dictionary holds answer whether
 * or not they are painted with.  A composite font answers by its descendant's
 * name. */
static void resource_names(Check * c, const GPDF_Object * resources) {
  const GPDF_Object * fonts = get(c, resources, "Font");
  for (size_t i = 0; i < gpdf_dictionary_count(fonts); i++) {
    const GPDF_Object * font = resolve(c, gpdf_dictionary_value(fonts, i));
    if (is_name(get(c, font, "Subtype"), "Type0")) {
      font = resolve(c, gpdf_array_get(get(c, font, "DescendantFonts"), 0));
    }
    check_utf8_name(c, get(c, font, "BaseFont"));
  }
  const GPDF_Object * spaces = get(c, resources, "ColorSpace");
  for (size_t i = 0; i < gpdf_dictionary_count(spaces); i++) {
    const GPDF_Object * space = resolve(c, gpdf_dictionary_value(spaces, i));
    const GPDF_Object * family = resolve(c, gpdf_array_get(space, 0));
    const GPDF_Object * names = resolve(c, gpdf_array_get(space, 1));
    if (is_name(family, "Separation")) {
      check_utf8_name(c, names);
    }
    else if (is_name(family, "DeviceN")) {
      for (size_t n = 0; n < gpdf_array_count(names); n++) {
        check_utf8_name(c, resolve(c, gpdf_array_get(names, n)));
      }
    }
  }
}

/* ---- Associated files --------------------------------------------------- */

static void associate(Check * c, const GPDF_Object * object) {
  gpdf_pdfa_associate(get(c, object, "AF"), c->associated, c->limit);
}

/* The files the XObjects of `resources` name. */
static void associate_resources(Check * c, const GPDF_Object * resources) {
  const GPDF_Object * xobjects = get(c, resources, "XObject");
  for (size_t i = 0; i < gpdf_dictionary_count(xobjects); i++) {
    associate(c, resolve(c, gpdf_dictionary_value(xobjects, i)));
  }
}

/* What the property list of a marked-content sequence says: the files of an
 * `/AF` one, and a language to be a tag. */
static const GPDF_Object * resource(Check * c, const GPDF_Object * resources,
    const char * category, const GPDF_Object * name);

static void property_list(Check * c, const GPDF_Operation * op,
    const GPDF_Object * resources) {
  const GPDF_Object * properties = op->operands[op->count - 1];
  if (gpdf_object_type(properties) == GPDF_OBJECT_NAME) {
    properties =
        resolve(c, resource(c, resources, "Properties", properties));
  }
  if (c->part == 4 &&
      gpdf_pdfa_private_use(get(c, properties, "ActualText"))) {
    own_found(c, "6.2.10.8", 1);
  }
  if (op->name[0] != 'B') {
    return;
  }
  if (is_name(op->operands[0], "AF")) {
    gpdf_pdfa_associate(properties, c->associated, c->limit);
  }
  const GPDF_Object * lang = get(c, properties, "Lang");
  if (gpdf_object_type(lang) == GPDF_OBJECT_STRING &&
      !gpdf_language_ok(lang, c->part == 1)) {
    found(c, "6.7.4", 1);
  }
}

/* ---- Actions ----------------------------------------------------------- */

static void walk_action(Check * c, const GPDF_Object * object, int depth) {
  GPDF_Ref before;
  if (!object || depth > MOST_DEPTH || !enter(c, object, AS_ACTION, &before)) {
    return;
  }
  const GPDF_Object * action = resolve(c, object);
  if (gpdf_object_type(action) == GPDF_OBJECT_ARRAY) {
    for (size_t i = 0; i < gpdf_array_count(action); i++) {
      walk_action(c, gpdf_array_get(action, i), depth + 1);
    }
  }
  else if (dictionary_of(action)) {
    /* The types each part allows; any other, or none, is forbidden. */
    static const char * const allowed[] = {
        "GoTo", "GoToR", "URI", "SubmitForm", "Thread", "Named", NULL};
    static const char * const fourth[] = {
        "GoToDp", "JavaScript", "RichMediaExecute", NULL};
    static const char * const engineering[] = {
        "SetOCGState", "GoTo3DView", NULL};
    static const char * const turns[] = {
        "NextPage", "PrevPage", "FirstPage", "LastPage", NULL};
    const GPDF_Object * type = get(c, action, "S");
    if (!one_of(type, allowed) && !(c->part > 1 && is_name(type, "GoToE")) &&
        !(c->part == 4 && one_of(type, fourth)) &&
        !(c->flavor == 'E' && c->part == 4 && one_of(type, engineering))) {
      found(c, "6.5.1", 1);
    }
    else if (is_name(type, "Named") && !one_of(get(c, action, "N"), turns)) {
      found(c, "6.5.1", 2);
    }
    walk_action(c, entry(action, "Next"), depth + 1);
  }
  c->at = before;
}

/* ---- Color spaces ------------------------------------------------------ */

static void walk_space(Check * c, const GPDF_Object * object,
    const GPDF_Object * resources, int depth);

/* A device space is used: is what it means said? */
static void use_device(
    Check * c, unsigned which, const GPDF_Object * resources) {
  const GPDF_Object * spaces = get(c, resources, "ColorSpace");
  const char * key = which == GRAY ? "DefaultGray"
      : which == RGB               ? "DefaultRGB"
                                   : "DefaultCMYK";
  if (c->masking || get(c, spaces, key)) {
    return;
  }
  /* Part 4 lets a blending space say what RGB and CMYK mean. */
  if (which == GRAY ? !c->has_intent
                    : c->intent != which && c->blend != which) {
    found(c, "6.2.4.3", which == GRAY ? 4 : which == RGB ? 2 : 3);
  }
}

/* The device family a name stands for, or 0. */
static unsigned device_of(const GPDF_Object * name) {
  return is_name(name, "DeviceGray") || is_name(name, "G") ? GRAY
      : is_name(name, "DeviceRGB") || is_name(name, "RGB") ? RGB
      : is_name(name, "DeviceCMYK") || is_name(name, "CMYK") ? CMYK
                                                             : 0;
}

/* Separations of one name have one alternate and one tint function. */
static void separation(
    Check * c, const GPDF_Object * space) {
  const GPDF_Object * name = resolve(c, gpdf_array_get(space, 1));
  const GPDF_Object * alternate = resolve(c, gpdf_array_get(space, 2));
  const GPDF_Object * transform = resolve(c, gpdf_array_get(space, 3));
  const uint8_t * a = NULL;
  size_t n = 0;
  if (gpdf_object_name(name, &a, &n) != GPDF_OK) {
    return;
  }
  for (size_t i = 0; i < c->spot_count; i++) {
    const uint8_t * b = NULL;
    size_t m = 0;
    if (gpdf_object_name(c->spot[i][0], &b, &m) != GPDF_OK || m != n ||
        memcmp(a, b, n)) {
      continue;
    }
    uint8_t first[64], second[64];
    const GPDF_Object * pairs[2][2] = {
        {c->spot[i][1], alternate}, {c->spot[i][2], transform}};
    for (size_t k = 0; k < 2; k++) {
      if (failed(c, gpdf_object_digest(gpdf_doc_allocator(c->doc), pairs[k][0],
                        first)) ||
          failed(c, gpdf_object_digest(gpdf_doc_allocator(c->doc), pairs[k][1],
                        second))) {
        return;
      }
      if (memcmp(first, second, 32)) {
        found(c, "6.2.4.4", 2);
        return;
      }
    }
    return;
  }
  if (c->spot_count < sizeof c->spot / sizeof c->spot[0]) {
    c->spot[c->spot_count][0] = name;
    c->spot[c->spot_count][1] = alternate;
    c->spot[c->spot_count][2] = transform;
    c->spot_count++;
  }
}

/* A color space that is used, in a place that has `resources`. */
/* The channels of the color space a profile's header names; 0 for one not
 * known. */
static int64_t channels(const uint8_t * space) {
  return !memcmp(space, "GRAY", 4) ? 1
      : !memcmp(space, "CMYK", 4)  ? 4
      : !memcmp(space, "RGB ", 4) || !memcmp(space, "Lab ", 4) ? 3
                                                                : 0;
}

/* The profile of an ICCBased space: what its header says it is. */
static void icc_based(Check * c, const GPDF_Object * object) {
  const GPDF_Object * stream = resolve(c, object);
  GPDF_Ref before;
  if (gpdf_object_type(stream) != GPDF_OBJECT_STREAM ||
      !enter(c, object, AS_OTHER, &before)) {
    return;
  }
  GPDF_Decoded decoded;
  memset(&decoded, 0, sizeof decoded);
  if (!failed(c, gpdf_doc_stream_decode(c->doc, stream, &decoded)) &&
      decoded.length >= 20) {
    const uint8_t * p = decoded.data;
    const bool class_known = !memcmp(p + 12, "scnr", 4) ||
        !memcmp(p + 12, "mntr", 4) || !memcmp(p + 12, "prtr", 4) ||
        !memcmp(p + 12, "spac", 4);
    const bool space_known = !memcmp(p + 16, "GRAY", 4) ||
        !memcmp(p + 16, "RGB ", 4) || !memcmp(p + 16, "CMYK", 4) ||
        !memcmp(p + 16, "Lab ", 4);
    if (!class_known || !space_known || p[8] > (c->part == 1 ? 2 : 4)) {
      found(c, "6.2.4.2", 1);
    }
    int64_t n = 0;
    (void)gpdf_object_integer(get(c, stream, "N"), &n);
    if (c->part == 1 && space_known && n != channels(p + 16)) {
      own_found(c, "6.2.3.2", 2);
    }
  }
  else {
    found(c, "6.2.4.2", 1);
  }
  gpdf_decoded_clear(&decoded, gpdf_doc_allocator(c->doc));
  c->at = before;
}

static uint32_t big32(const uint8_t * p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
      p[3];
}

/* Whether two profiles are one: the same bytes, but for the identifier a
 * profile's header may hold of itself (bytes 84 to 99) where one of them
 * gives none. */
static bool alike(
    const uint8_t * a, size_t n, const uint8_t * b, size_t m) {
  /* What follows the size a profile states is not part of it. */
  if (n >= 4 && big32(a) >= 100 && big32(a) < n) {
    n = big32(a);
  }
  if (m >= 4 && big32(b) >= 100 && big32(b) < m) {
    m = big32(b);
  }
  if (n != m || n < 100 || memcmp(a, b, 84) ||
      memcmp(a + 100, b + 100, n - 100)) {
    return false;
  }
  /* Two identifiers that are both given and differ tell them apart. */
  static const uint8_t none[16] = {0};
  return !memcmp(a + 84, b + 84, 16) || !memcmp(a + 84, none, 16) ||
      !memcmp(b + 84, none, 16);
}

/* Whether two streams decode to one profile. */
static bool same_data(
    Check * c, const GPDF_Object * first, const GPDF_Object * second) {
  if (c->compared[0] == first && c->compared[1] == second) {
    return c->same;
  }
  GPDF_Decoded a, b;
  memset(&a, 0, sizeof a);
  memset(&b, 0, sizeof b);
  const bool same = first == second ||
      (!failed(c, gpdf_doc_stream_decode(c->doc, first, &a)) &&
          !failed(c, gpdf_doc_stream_decode(c->doc, second, &b)) &&
          alike(a.data, a.length, b.data, b.length));
  gpdf_decoded_clear(&a, gpdf_doc_allocator(c->doc));
  gpdf_decoded_clear(&b, gpdf_doc_allocator(c->doc));
  c->compared[0] = first;
  c->compared[1] = second;
  c->same = same;
  return same;
}

/* Whether a stream is an ICC profile of CMYK data. */
static bool cmyk_profile(Check * c, const GPDF_Object * stream) {
  GPDF_Decoded decoded;
  memset(&decoded, 0, sizeof decoded);
  const bool is = gpdf_object_type(stream) == GPDF_OBJECT_STREAM &&
      !failed(c, gpdf_doc_stream_decode(c->doc, stream, &decoded)) &&
      decoded.length >= 20 &&
      !memcmp((const uint8_t *)decoded.data + 16, "CMYK", 4);
  gpdf_decoded_clear(&decoded, gpdf_doc_allocator(c->doc));
  return is;
}

/* Part 4: an ICCBased CMYK space repeats no profile that is already in force
 * as the output intent's or the blending space's. */
static void repeated_profile(Check * c, const GPDF_Object * object) {
  const GPDF_Object * stream = resolve(c, object);
  if (c->part != 4 || c->grouping || !cmyk_profile(c, stream)) {
    return;
  }
  if ((c->intent_profile && same_data(c, stream, c->intent_profile)) ||
      (c->blend_profile && same_data(c, stream, c->blend_profile))) {
    own_found(c, "6.2.4.2", 3);
  }
}

/* The color space of a transparency group, walked, and in part 4 taken as
 * the blending space. */
static void blending_space(Check * c, const GPDF_Object * group,
    const GPDF_Object * resources, bool page) {
  const GPDF_Object * written = entry(group, "CS");
  c->grouping = true;
  walk_space(c, written, resources, 0);
  c->grouping = false;
  /* A form's group that is not isolated blends in what is around it. */
  bool isolated = page;
  if (!page) {
    (void)gpdf_object_boolean(get(c, group, "I"), &isolated);
  }
  if (c->part != 4 || !written || !isolated ||
      !is_name(get(c, group, "S"), "Transparency")) {
    return;
  }
  const GPDF_Object * space = resolve(c, written);
  if (gpdf_object_type(space) == GPDF_OBJECT_NAME) {
    /* A device space names no space to blend in. */
    const uint8_t * bytes = NULL;
    size_t length = 0;
    (void)gpdf_object_name(space, &bytes, &length);
    space = resolve(c,
        gpdf_dictionary_find_bytes(
            get(c, resources, "ColorSpace"), bytes, length));
  }
  const GPDF_Object * family = resolve(c, gpdf_array_get(space, 0));
  c->blend = 0;
  c->blend_profile = NULL;
  if (is_name(family, "CalRGB")) {
    c->blend = RGB;
  }
  else if (is_name(family, "ICCBased")) {
    const GPDF_Object * stream = resolve(c, gpdf_array_get(space, 1));
    int64_t n = 0;
    (void)gpdf_object_integer(get(c, stream, "N"), &n);
    c->blend = n == 3 ? RGB : n == 4 ? CMYK : 0;
    c->blend_profile = stream;
  }
}

static void walk_space(Check * c, const GPDF_Object * object,
    const GPDF_Object * resources, int depth) {
  if (!object || depth > MOST_DEPTH) {
    return;
  }
  const GPDF_Object * space = resolve(c, object);
  if (gpdf_object_type(space) == GPDF_OBJECT_NAME) {
    const unsigned device = device_of(space);
    if (device) {
      use_device(c, device, resources);
    }
    else if (!is_name(space, "Pattern")) {
      const uint8_t * bytes = NULL;
      size_t length = 0;
      (void)gpdf_object_name(space, &bytes, &length);
      const GPDF_Object * named = gpdf_dictionary_find_bytes(
          get(c, resources, "ColorSpace"), bytes, length);
      walk_space(c, named, resources, depth + 1);
    }
    return;
  }
  const GPDF_Object * family = resolve(c, gpdf_array_get(space, 0));
  if (device_of(family)) {
    use_device(c, device_of(family), resources);
  }
  else if (is_name(family, "Indexed") || is_name(family, "I")) {
    walk_space(c, gpdf_array_get(space, 1), resources, depth + 1);
  }
  else if (is_name(family, "Pattern")) {
    walk_space(c, gpdf_array_get(space, 1), resources, depth + 1);
  }
  else if (is_name(family, "ICCBased")) {
    icc_based(c, gpdf_array_get(space, 1));
    repeated_profile(c, gpdf_array_get(space, 1));
  }
  else if (is_name(family, "Separation")) {
    check_utf8_name(c, resolve(c, gpdf_array_get(space, 1)));
    separation(c, space);
    walk_space(c, gpdf_array_get(space, 2), resources, depth + 1);
  }
  else if (is_name(family, "DeviceN")) {
    const GPDF_Object * names = resolve(c, gpdf_array_get(space, 1));
    const GPDF_Object * attributes = resolve(c, gpdf_array_get(space, 4));
    const GPDF_Object * colorants = get(c, attributes, "Colorants");
    if (gpdf_array_count(names) > (c->part == 1 ? 8u : 32u)) {
      found(c, "6.1.13", 9);
    }
    for (size_t i = 0; i < gpdf_array_count(names); i++) {
      const GPDF_Object * name = resolve(c, gpdf_array_get(names, i));
      const uint8_t * bytes = NULL;
      size_t length = 0;
      check_utf8_name(c, name);
      if (gpdf_object_name(name, &bytes, &length) != GPDF_OK ||
          is_name(name, "None") || is_name(name, "All") ||
          is_name(name, "Cyan") || is_name(name, "Magenta") ||
          is_name(name, "Yellow") || is_name(name, "Black")) {
        continue;
      }
      if (!gpdf_dictionary_find_bytes(colorants, bytes, length)) {
        found(c, "6.2.4.4", 1);
      }
    }
    if (c->part == 4) {
      /* The process space of an NChannel one is used too. */
      const GPDF_Object * process =
          get(c, get(c, attributes, "Process"), "ColorSpace");
      if (is_name(resolve(c, gpdf_array_get(process, 0)), "ICCBased")) {
        repeated_profile(c, gpdf_array_get(process, 1));
      }
    }
    for (size_t i = 0; i < gpdf_dictionary_count(colorants); i++) {
      walk_space(c, gpdf_dictionary_value(colorants, i), resources, depth + 1);
    }
    walk_space(c, gpdf_array_get(space, 2), resources, depth + 1);
  }
}

/* Whether a space, named or written out, is ICC based with four parts. */
static bool is_icc_cmyk(
    Check * c, const GPDF_Object * object, const GPDF_Object * resources) {
  const GPDF_Object * space = resolve(c, object);
  if (gpdf_object_type(space) == GPDF_OBJECT_NAME) {
    const uint8_t * bytes = NULL;
    size_t length = 0;
    (void)gpdf_object_name(space, &bytes, &length);
    space = resolve(c,
        gpdf_dictionary_find_bytes(
            get(c, resources, "ColorSpace"), bytes, length));
  }
  int64_t n = 0;
  return is_name(resolve(c, gpdf_array_get(space, 0)), "ICCBased") &&
      gpdf_object_integer(
          get(c, resolve(c, gpdf_array_get(space, 1)), "N"), &n) == GPDF_OK &&
      n == 4;
}

static void rendering_intent(Check * c, const GPDF_Object * name) {
  static const char * const intents[] = {"RelativeColorimetric",
      "AbsoluteColorimetric", "Perceptual", "Saturation", NULL};
  if (name && !one_of(name, intents)) {
    found(c, "6.2.6", 1);
  }
}

/* ---- Graphics states --------------------------------------------------- */

static void walk_form(
    Check * c, const GPDF_Object * object, const GPDF_Object * outer);

static void halftone(Check * c, const GPDF_Object * object, bool component,
    int depth) {
  const GPDF_Object * tone = resolve(c, object);
  if (!dictionary_of(tone) || depth > 2) {
    return;
  }
  int64_t type = 0;
  (void)gpdf_object_integer(get(c, tone, "HalftoneType"), &type);
  if (!component && type != 1 && type != 5) {
    found(c, "6.2.5", 4);
  }
  if (get(c, tone, "HalftoneName")) {
    found(c, "6.2.5", 5);
  }
  if (type == 5) {
    const GPDF_Object * d = dictionary_of(tone);
    for (size_t i = 0; i < gpdf_dictionary_count(d); i++) {
      const GPDF_Object * key = gpdf_dictionary_key(d, i);
      if (is_name(key, "Type") || is_name(key, "HalftoneType") ||
          is_name(key, "HalftoneName")) {
        continue;
      }
      const GPDF_Object * of = resolve(c, gpdf_dictionary_value(d, i));
      /* A component other than the primaries and the default states its own
       * transfer function; none other may. */
      const bool primary = is_name(key, "Default") || is_name(key, "Cyan") ||
          is_name(key, "Magenta") || is_name(key, "Yellow") ||
          is_name(key, "Black");
      if (dictionary_of(of) && primary == (entry(of, "TransferFunction") != NULL) &&
          !is_name(key, "Default")) {
        found(c, "6.2.5", 6);
      }
      halftone(c, of, true, depth + 1);
    }
  }
  else if (!component && entry(tone, "TransferFunction")) {
    found(c, "6.2.5", 6);
  }
}

static const char * const BLENDS[] = {"Normal", "Compatible", "Multiply",
    "Screen", "Overlay", "Darken", "Lighten", "ColorDodge", "ColorBurn",
    "HardLight", "SoftLight", "Difference", "Exclusion", "Hue", "Saturation",
    "Color", "Luminosity", NULL};

/* Part 1 has no transparency (6.4). */
static void first_state(Check * c, const GPDF_Object * state) {
  const GPDF_Object * soft = get(c, state, "SMask");
  if (soft && !is_name(soft, "None")) {
    own_found(c, "6.4", 1);
  }
  const GPDF_Object * blend = get(c, state, "BM");
  if (blend && !is_name(blend, "Normal") && !is_name(blend, "Compatible")) {
    own_found(c, "6.4", 4);
  }
  static const char * const alphas[] = {"CA", "ca"};
  for (int i = 0; i < 2; i++) {
    double alpha = 1.0;
    /* 1, to single precision's rounding. */
    if (gpdf_object_number(get(c, state, alphas[i]), &alpha) == GPDF_OK &&
        (alpha > 1.000001 || alpha < 0.999999)) {
      own_found(c, "6.4", 5 + i);
    }
  }
}

/* Set what a graphics state says about transparency. */
static void sheer_of(Check * c, const GPDF_Object * state, Sheer * sheer) {
  double alpha = 1.0;
  if (gpdf_object_number(get(c, state, "ca"), &alpha) == GPDF_OK) {
    sheer->fill = alpha < 1.0;
  }
  if (gpdf_object_number(get(c, state, "CA"), &alpha) == GPDF_OK) {
    sheer->stroke = alpha < 1.0;
  }
  const GPDF_Object * blend = get(c, state, "BM");
  if (blend) {
    sheer->blend = one_of(blend, BLENDS) && !is_name(blend, "Normal") &&
        !is_name(blend, "Compatible");
  }
  const GPDF_Object * soft = get(c, state, "SMask");
  if (soft) {
    sheer->mask = dictionary_of(soft);
  }
}

static void walk_state(
    Check * c, const GPDF_Object * object, const GPDF_Object * resources) {
  const GPDF_Object * state = resolve(c, object);
  if (!dictionary_of(state)) {
    return;
  }
  const GPDF_Object * blend = get(c, state, "BM");
  const GPDF_Object * soft = get(c, state, "SMask");
  GPDF_Ref before;
  if (!enter(c, object, AS_STATE, &before)) {
    return;
  }
  if (c->part == 1) {
    first_state(c, state);
  }
  if (entry(state, "TR")) {
    found(c, "6.2.5", 1);
  }
  const GPDF_Object * second = get(c, state, "TR2");
  if (second && !is_name(second, "Default")) {
    found(c, "6.2.5", 2);
  }
  if (entry(state, c->part == 4 ? "HTO" : "HTP")) {
    found(c, "6.2.5", 3);
  }
  halftone(c, entry(state, "HT"), false, 0);
  rendering_intent(c, get(c, state, "RI"));
  if (gpdf_object_type(blend) == GPDF_OBJECT_NAME && !one_of(blend, BLENDS)) {
    found(c, "6.2.10", 1);
  }
  if (gpdf_object_type(blend) == GPDF_OBJECT_ARRAY && c->part != 4) {
    for (size_t i = 0; i < gpdf_array_count(blend); i++) {
      if (!one_of(resolve(c, gpdf_array_get(blend, i)), BLENDS)) {
        found(c, "6.2.10", 1);
      }
    }
  }
  c->masking++;
  const bool transparent = c->transparent;
  walk_form(c, entry(soft, "G"), resources);
  c->masking--;
  /* What the mask itself paints is not what makes a page transparent. */
  c->transparent = transparent;
  c->at = before;
}

/* ---- Images and XObjects ----------------------------------------------- */

typedef struct {
  unsigned channels;
  unsigned depth;
  bool mixed;
  unsigned specs;
  unsigned best;
} Jpx;

/* The boxes of a JP2 file, for what its header says. */
static void jpx_boxes(
    Check * c, const uint8_t * p, size_t n, Jpx * jpx, int depth) {
  while (n >= 8 && depth < 4) {
    uint64_t length = big32(p);
    const uint32_t type = big32(p + 4);
    size_t header = 8;
    if (length == 1) {
      if (n < 16) {
        return;
      }
      length = (uint64_t)big32(p + 8) << 32 | big32(p + 12);
      header = 16;
    }
    else if (length == 0) {
      length = n;
    }
    if (length < header || length > n) {
      return;
    }
    const uint8_t * body = p + header;
    const size_t size = (size_t)length - header;
    if (type == 0x6A703268) { /* jp2h */
      jpx_boxes(c, body, size, jpx, depth + 1);
    }
    else if (type == 0x69686472 && size >= 11) { /* ihdr */
      jpx->channels = (unsigned)body[8] << 8 | body[9];
      jpx->depth = body[10] == 0xFF ? 0 : (body[10] & 0x7Fu) + 1;
    }
    else if (type == 0x62706363) { /* bpcc */
      for (size_t i = 1; i < size; i++) {
        jpx->mixed = jpx->mixed || body[i] != body[0];
      }
      if (size) {
        jpx->depth = (body[0] & 0x7Fu) + 1;
      }
    }
    else if (type == 0x636F6C72 && size >= 3) { /* colr */
      jpx->specs++;
      jpx->best += body[2] == 1;
      if (body[0] < 1 || body[0] > 3) {
        found(c, "6.2.8.3", 3);
      }
      if (body[0] == 1 && size >= 7 && big32(body + 3) == 19) {
        found(c, "6.2.8.3", 4);
      }
    }
    p += length;
    n -= (size_t)length;
  }
}

static void walk_jpx(Check * c, const GPDF_Object * stream) {
  const uint8_t * data = NULL;
  size_t length = 0;
  if (gpdf_stream_data(stream, &data, &length) != GPDF_OK || length < 8 ||
      big32(data) != 12) {
    return;
  }
  Jpx jpx = {0, 0, false, 0, 0};
  jpx_boxes(c, data, length, &jpx, 0);
  if (jpx.channels && jpx.channels != 1 && jpx.channels != 3 &&
      jpx.channels != 4) {
    found(c, "6.2.8.3", 1);
  }
  if (jpx.specs > 1 && jpx.best != 1) {
    found(c, "6.2.8.3", 2);
  }
  if (jpx.mixed || jpx.depth > 38) {
    found(c, "6.2.8.3", 5);
  }
}

static bool filtered_by(Check * c, const GPDF_Object * stream,
    const char * filter) {
  const GPDF_Object * filters = get(c, stream, "Filter");
  if (gpdf_object_type(filters) == GPDF_OBJECT_ARRAY) {
    for (size_t i = 0; i < gpdf_array_count(filters); i++) {
      if (is_name(resolve(c, gpdf_array_get(filters, i)), filter)) {
        return true;
      }
    }
    return false;
  }
  return is_name(filters, filter);
}

static void walk_image(
    Check * c, const GPDF_Object * object, const GPDF_Object * resources) {
  const GPDF_Object * image = resolve(c, object);
  bool flag = false;
  if (get(c, image, "SMask")) {
    c->transparent = true;
  }
  GPDF_Ref before = c->at;
  GPDF_Ref ref = {0, 0};
  if (gpdf_object_reference(object, &ref) == GPDF_OK) {
    if (ref.number >= c->limit) {
      return;
    }
    /* A device space means what the caller's resources say it does. */
    static const char * const defaults[] = {
        "DefaultGray", "DefaultRGB", "DefaultCMYK"};
    const GPDF_Object * spaces = get(c, resources, "ColorSpace");
    Key key = {AS_PICTURE | (c->masking != 0) | (unsigned)c->has_intent << 1 |
            c->blend << 2 | c->intent << 5,
        NULL, NULL, c->blend_profile, c->intent_profile, NULL};
    for (unsigned i = 0; i < 3; i++) {
      key.state |= (unsigned)(get(c, spaces, defaults[i]) != NULL) << (8 + i);
    }
    bool walk = false;
    if (!judge(c, ref.number, &key, true, &walk) || !walk) {
      return;
    }
    c->at = ref;
  }
  if (entry(image, "Alternates")) {
    found(c, "6.2.8", 1);
  }
  if (entry(image, "OPI")) {
    found(c, "6.2.8", 2);
  }
  if (gpdf_object_boolean(get(c, image, "Interpolate"), &flag) == GPDF_OK &&
      flag) {
    found(c, "6.2.8", 3);
  }
  rendering_intent(c, get(c, image, "Intent"));
  const bool stencil =
      gpdf_object_boolean(get(c, image, "ImageMask"), &flag) == GPDF_OK && flag;
  int64_t bits = 1;
  if (stencil && get(c, image, "BitsPerComponent") &&
      gpdf_object_integer(get(c, image, "BitsPerComponent"), &bits) ==
          GPDF_OK &&
      bits != 1) {
    found(c, "6.2.8", 5);
  }
  if (!stencil &&
      gpdf_object_integer(get(c, image, "BitsPerComponent"), &bits) ==
          GPDF_OK &&
      bits != 1 && bits != 2 && bits != 4 && bits != 8 &&
      (c->part == 1 || bits != 16)) {
    found(c, "6.2.8", 4);
  }
  if (filtered_by(c, image, "JPXDecode")) {
    walk_jpx(c, image);
  }
  if (!stencil) {
    walk_space(c, entry(image, "ColorSpace"), resources, 0);
  }
  const GPDF_Object * soft = entry(image, "SMask");
  if (soft && c->part == 1) {
    own_found(c, "6.4", 2);
  }
  /* A mask of a mask is no image a file should have, and a chain of them is
   * not followed for ever. */
  if (soft && c->masking < MOST_DEPTH) {
    c->masking++;
    walk_image(c, soft, resources);
    c->masking--;
  }
  c->at = before;
}

static void walk_xobject(
    Check * c, const GPDF_Object * object, const GPDF_Object * resources) {
  const GPDF_Object * xobject = resolve(c, object);
  const GPDF_Object * subtype = get(c, xobject, "Subtype");
  if (is_name(subtype, "Image")) {
    walk_image(c, object, resources);
  }
  else if (is_name(subtype, "Form")) {
    walk_form(c, object, resources);
  }
  else if (is_name(subtype, "PS")) {
    GPDF_Ref before;
    if (enter(c, object, AS_OTHER, &before)) {
      found(c, "6.2.9", 3);
      c->at = before;
    }
  }
}

/* ---- Fonts: what can be said without reading a program ------------------ */

static void walk_content(Check * c, const void * data, size_t length,
    const GPDF_Object * resources, bool own, bool initial);

/* Whether a CMap's program maps a code past CID 65535. */
static bool beyond_cids(const char * program) {
  for (const char * at = program; (at = strstr(at, "begincidrange")); at++) {
    const char * end = strstr(at, "endcidrange");
    for (const char * p = at + 13; p && end && p < end;) {
      const char * low = strchr(p, '<');
      if (!low || low >= end) {
        break;
      }
      char * after = NULL;
      const unsigned long first = strtoul(low + 1, &after, 16);
      const char * high = strchr(after, '<');
      if (!high) {
        break;
      }
      const unsigned long last = strtoul(high + 1, &after, 16);
      if (*after != '>') {
        break;
      }
      const unsigned long cid = strtoul(after + 1, &after, 10);
      if (cid > 65535 || (last >= first && last - first > 65535 - cid)) {
        return true;
      }
      p = after;
    }
  }
  return false;
}

static void walk_cmap(Check * c, const GPDF_Object * font) {
  static const char * const predefined[] = {"Identity-H", "Identity-V",
      "GB-EUC-H", "GB-EUC-V", "GBpc-EUC-H", "GBpc-EUC-V", "GBK-EUC-H",
      "GBK-EUC-V", "GBKp-EUC-H", "GBKp-EUC-V", "GBK2K-H", "GBK2K-V",
      "UniGB-UCS2-H", "UniGB-UCS2-V", "UniGB-UTF16-H", "UniGB-UTF16-V",
      "B5pc-H", "B5pc-V", "HKscs-B5-H", "HKscs-B5-V", "ETen-B5-H",
      "ETen-B5-V", "ETenms-B5-H", "ETenms-B5-V", "CNS-EUC-H", "CNS-EUC-V",
      "UniCNS-UCS2-H", "UniCNS-UCS2-V", "UniCNS-UTF16-H", "UniCNS-UTF16-V",
      "83pv-RKSJ-H", "90ms-RKSJ-H", "90ms-RKSJ-V", "90msp-RKSJ-H",
      "90msp-RKSJ-V", "90pv-RKSJ-H", "Add-RKSJ-H", "Add-RKSJ-V", "EUC-H",
      "EUC-V", "Ext-RKSJ-H", "Ext-RKSJ-V", "H", "V", "UniJIS-UCS2-H",
      "UniJIS-UCS2-V", "UniJIS-UCS2-HW-H", "UniJIS-UCS2-HW-V",
      "UniJIS-UTF16-H", "UniJIS-UTF16-V", "KSC-EUC-H", "KSC-EUC-V",
      "KSCms-UHC-H", "KSCms-UHC-V", "KSCms-UHC-HW-H", "KSCms-UHC-HW-V",
      "KSCpc-EUC-H", "UniKS-UCS2-H", "UniKS-UCS2-V", "UniKS-UTF16-H",
      "UniKS-UTF16-V", NULL};
  const GPDF_Object * encoding = get(c, font, "Encoding");
  if (gpdf_object_type(encoding) == GPDF_OBJECT_NAME) {
    /* Part 1 has only the two that map codes to themselves. */
    if (!one_of(encoding, predefined) ||
        (c->part == 1 && !is_name(encoding, "Identity-H") &&
            !is_name(encoding, "Identity-V"))) {
      found(c, "6.2.11.3.3", 1);
    }
    return;
  }
  if (gpdf_object_type(encoding) != GPDF_OBJECT_STREAM) {
    return;
  }
  const GPDF_Object * use = get(c, encoding, "UseCMap");
  const bool carried = gpdf_object_type(use) == GPDF_OBJECT_STREAM;
  if (carried) {
    use = get(c, use, "CMapName");
  }
  if (use &&
      (c->part == 1
              ? !carried && !is_name(use, "Identity-H") &&
                  !is_name(use, "Identity-V")
              : !one_of(use, predefined))) {
    /* Part 1 has one rule for a CMap not embedded, used or using. */
    found(c, "6.2.11.3.3", c->part == 1 ? 1 : 3);
    /* Named and not carried, it is not embedded either. */
    if (c->part != 1 && !carried) {
      found(c, "6.2.11.3.3", 1);
    }
  }
  int64_t mode = 0;
  (void)gpdf_object_integer(get(c, encoding, "WMode"), &mode);
  GPDF_Decoded decoded;
  memset(&decoded, 0, sizeof decoded);
  if (!failed(c, gpdf_doc_stream_decode(c->doc, encoding, &decoded))) {
    /* `/WMode n def` in the program itself. */
    const char * at = (const char *)decoded.data;
    const char * found_at = at ? strstr(at, "/WMode") : NULL;
    int64_t inside = 0;
    if (found_at) {
      found_at += 6;
      while (*found_at == ' ') {
        found_at++;
      }
      inside = *found_at == '1';
    }
    if (inside != mode) {
      found(c, "6.2.11.3.3", 2);
    }
    if (at && beyond_cids(at)) {
      found(c, "6.1.13", 10);
    }
  }
  gpdf_decoded_clear(&decoded, gpdf_doc_allocator(c->doc));
}

/* The entries a font dictionary must have. */
static void font_dictionary(
    Check * c, const GPDF_Object * font, const GPDF_Object * subtype) {
  static const char * const subtypes[] = {"Type1", "MMType1", "TrueType",
      "Type3", "Type0", "CIDFontType0", "CIDFontType2", NULL};
  static const char * const simple[] = {"Type1", "MMType1", "TrueType",
      "Type3", NULL};
  static const char * const standard[] = {"Times-Roman", "Times-Bold",
      "Times-Italic", "Times-BoldItalic", "Helvetica", "Helvetica-Bold",
      "Helvetica-Oblique", "Helvetica-BoldOblique", "Courier",
      "Courier-Bold", "Courier-Oblique", "Courier-BoldOblique", "Symbol",
      "ZapfDingbats", NULL};
  static const char * const programs[] = {
      "Type1C", "CIDFontType0C", "OpenType", NULL};
  if (!is_name(get(c, font, "Type"), "Font")) {
    found(c, "6.2.11.2", 1);
  }
  if (!one_of(subtype, subtypes)) {
    found(c, "6.2.11.2", 2);
  }
  if (!is_name(subtype, "Type3") &&
      gpdf_object_type(get(c, font, "BaseFont")) != GPDF_OBJECT_NAME) {
    found(c, "6.2.11.2", 3);
  }
  const GPDF_Object * descriptor = get(c, font, "FontDescriptor");
  if (is_name(subtype, "Type0")) {
    descriptor = get(c,
        resolve(c, gpdf_array_get(get(c, font, "DescendantFonts"), 0)),
        "FontDescriptor");
  }
  const GPDF_Object * third = get(c, descriptor, "FontFile3");
  /* PDF 1.4 has no OpenType font programs. */
  if (third &&
      (!one_of(get(c, third, "Subtype"), programs) ||
          (c->part == 1 && is_name(get(c, third, "Subtype"), "OpenType")))) {
    found(c, "6.2.11.2", 7);
  }
  if (!one_of(subtype, simple) ||
      (!is_name(subtype, "Type3") &&
          one_of(get(c, font, "BaseFont"), standard))) {
    return;
  }
  int64_t first = 0;
  int64_t last = -1;
  const bool has_first =
      gpdf_object_integer(get(c, font, "FirstChar"), &first) == GPDF_OK;
  const bool has_last =
      gpdf_object_integer(get(c, font, "LastChar"), &last) == GPDF_OK;
  if (!has_first) {
    found(c, "6.2.11.2", 4);
  }
  if (!has_last) {
    found(c, "6.2.11.2", 5);
  }
  const GPDF_Object * widths = get(c, font, "Widths");
  if (gpdf_object_type(widths) != GPDF_OBJECT_ARRAY ||
      (has_first && has_last &&
          (first < 0 || last < first || last > 65535 ||
              (int64_t)gpdf_array_count(widths) != last - first + 1))) {
    found(c, "6.2.11.2", 6);
  }
}

/* The collection a predefined CMap's name says it is of, or NULL. */
static const char * ordering_of(const GPDF_Object * name) {
  static const struct {
    const char * begins;
    const char * ordering;
  } collections[] = {{"GB", "GB1"}, {"UniGB", "GB1"}, {"B5", "CNS1"},
      {"HKscs", "CNS1"}, {"ETen", "CNS1"}, {"CNS", "CNS1"},
      {"UniCNS", "CNS1"}, {"KSC", "Korea1"}, {"UniKS", "Korea1"},
      {"83pv", "Japan1"}, {"90", "Japan1"}, {"Add", "Japan1"},
      {"EUC", "Japan1"}, {"Ext", "Japan1"}, {"UniJIS", "Japan1"}};
  const uint8_t * bytes = NULL;
  size_t length = 0;
  if (gpdf_object_name(name, &bytes, &length) != GPDF_OK) {
    return NULL;
  }
  if (length == 1 && (bytes[0] == 'H' || bytes[0] == 'V')) {
    return "Japan1";
  }
  for (size_t i = 0; i < sizeof collections / sizeof collections[0]; i++) {
    const size_t n = strlen(collections[i].begins);
    if (length > n && !memcmp(bytes, collections[i].begins, n)) {
      return collections[i].ordering;
    }
  }
  return NULL;
}

static bool string_is(const GPDF_Object * object, const char * text) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_string(object, &bytes, &length) == GPDF_OK &&
      length == strlen(text) && !memcmp(bytes, text, length);
}

static bool same_string(const GPDF_Object * a, const GPDF_Object * b) {
  const uint8_t * first = NULL;
  const uint8_t * second = NULL;
  size_t n = 0;
  size_t m = 0;
  return gpdf_object_string(a, &first, &n) == GPDF_OK &&
      gpdf_object_string(b, &second, &m) == GPDF_OK && n == m &&
      !memcmp(first, second, n);
}

/* A composite font's CIDFont and CMap name the same characters. */
static void character_collections(Check * c, const GPDF_Object * font) {
  const GPDF_Object * encoding = get(c, font, "Encoding");
  if (is_name(encoding, "Identity-H") || is_name(encoding, "Identity-V")) {
    return;
  }
  const GPDF_Object * child =
      resolve(c, gpdf_array_get(get(c, font, "DescendantFonts"), 0));
  const GPDF_Object * ours = get(c, child, "CIDSystemInfo");
  bool agree = true;
  if (gpdf_object_type(encoding) == GPDF_OBJECT_STREAM) {
    const GPDF_Object * theirs = get(c, encoding, "CIDSystemInfo");
    int64_t mine = 0;
    int64_t most = 0;
    (void)gpdf_object_integer(get(c, ours, "Supplement"), &mine);
    (void)gpdf_object_integer(get(c, theirs, "Supplement"), &most);
    agree = same_string(get(c, ours, "Registry"), get(c, theirs, "Registry")) &&
        same_string(get(c, ours, "Ordering"), get(c, theirs, "Ordering")) &&
        (c->part == 1 || mine <= most);
  }
  else {
    const char * ordering = ordering_of(encoding);
    /* A CMap that is neither predefined nor embedded names no characters. */
    agree = ordering && string_is(get(c, ours, "Registry"), "Adobe") &&
        string_is(get(c, ours, "Ordering"), ordering);
  }
  if (!agree) {
    found(c, "6.2.11.3.1", 1);
  }
}

static void walk_font(Check * c, const GPDF_Object * object) {
  GPDF_Ref before;
  if (!object || !enter(c, object, AS_FONT, &before)) {
    return;
  }
  const GPDF_Object * font = resolve(c, object);
  const GPDF_Object * subtype = get(c, font, "Subtype");
  font_dictionary(c, font, subtype);
  if (is_name(subtype, "Type0")) {
    walk_cmap(c, font);
    character_collections(c, font);
  }
  else if (is_name(subtype, "TrueType")) {
    int64_t flags = 0;
    (void)gpdf_object_integer(
        get(c, get(c, font, "FontDescriptor"), "Flags"), &flags);
    const GPDF_Object * encoding = get(c, font, "Encoding");
    if (flags & 4) {
      if (encoding) {
        found(c, "6.2.11.6", 3);
      }
    }
    else {
      const GPDF_Object * base = gpdf_object_type(encoding) ==
              GPDF_OBJECT_DICTIONARY
          ? get(c, encoding, "BaseEncoding")
          : encoding;
      if (!is_name(base, "MacRomanEncoding") &&
          !is_name(base, "WinAnsiEncoding")) {
        found(c, "6.2.11.6", 2);
      }
    }
  }
  c->at = before;
}

/* Which codes of a Type 3 font draw a glyph that was found transparent. */
static void sheer_codes(Check * c, const GPDF_Object * font,
    const bool * sheer, uint8_t * codes) {
  const GPDF_Object * glyphs = dictionary_of(get(c, font, "CharProcs"));
  const GPDF_Object * differences =
      get(c, get(c, font, "Encoding"), "Differences");
  int64_t code = 0;
  for (size_t i = 0; i < gpdf_array_count(differences); i++) {
    const GPDF_Object * item = resolve(c, gpdf_array_get(differences, i));
    const uint8_t * name = NULL;
    size_t length = 0;
    if (gpdf_object_name(item, &name, &length) != GPDF_OK) {
      (void)gpdf_object_integer(item, &code);
      continue;
    }
    const GPDF_Object * glyph =
        gpdf_dictionary_find_bytes(glyphs, name, length);
    for (size_t k = 0; code >= 0 && code < 256 && glyph &&
         k < gpdf_dictionary_count(glyphs);
         k++) {
      if (gpdf_dictionary_value(glyphs, k) == glyph && sheer[k]) {
        codes[code >> 3] |= (uint8_t)(1u << (code & 7));
        break;
      }
    }
    code += code < 256;
  }
}

/* The glyph procedures of a Type 3 font, in the state text is shown in.  NULL
 * for a font of another type, and for one not to be judged. */
static const Judged * walk_glyphs(
    Check * c, const GPDF_Object * object, const GPDF_Object * resources) {
  const GPDF_Object * font = resolve(c, object);
  if (!is_name(get(c, font, "Subtype"), "Type3")) {
    return NULL;
  }
  GPDF_Ref ref = c->at;
  GPDF_Ref written = {0, 0};
  if (gpdf_object_reference(object, &written) == GPDF_OK) {
    ref = written;
  }
  if (ref.number >= c->limit) {
    return NULL;
  }
  const GPDF_Object * own = get(c, font, "Resources");
  /* A font written out where it is used has no number of its own. */
  Key key = key_of(c, resources);
  key.state |= AS_GLYPHS;
  key.font = font;
  bool walk = false;
  Judged * had = judge(c, ref.number, &key, own != NULL, &walk);
  if (!had || !walk) {
    return had;
  }
  const size_t at = (size_t)(had - c->judged);
  const bool again = had->before != 0;
  had->active = true;
  const GPDF_Object * glyphs = get(c, font, "CharProcs");
  const size_t count = gpdf_dictionary_count(glyphs);
  const GPDF_Allocator * a = gpdf_doc_allocator(c->doc);
  bool * sheer = a->calloc_fn(a->ctx, count ? count : 1, sizeof *sheer);
  if (!sheer) {
    c->result = GPDF_ERR_OOM;
    return NULL;
  }
  const Inherit inherit = c->inherit;
  const GPDF_Ref before = c->at;
  const bool transparent = c->transparent;
  const bool in_glyph = c->glyph;
  const bool leaned = c->leaned;
  c->at = ref;
  c->leaned = false;
  for (size_t i = 0; i < count; i++) {
    const GPDF_Object * glyph = resolve(c, gpdf_dictionary_value(glyphs, i));
    c->glyph = true;
    c->transparent = false;
    GPDF_Decoded decoded;
    memset(&decoded, 0, sizeof decoded);
    if (gpdf_object_type(glyph) == GPDF_OBJECT_STREAM &&
        decode_to_walk(c, glyph, again, &decoded)) {
      /* A glyph's stream may hold resources of its own. */
      const GPDF_Object * closer = get(c, glyph, "Resources");
      const GPDF_Object * around = c->outer;
      c->outer = closer && own ? own : resources;
      c->inherit = inherit;
      walk_content(c, decoded.data, decoded.length,
          closer ? closer : own ? own : resources, closer || own, false);
      c->outer = around;
    }
    gpdf_decoded_clear(&decoded, a);
    sheer[i] = c->transparent;
  }
  c->glyph = in_glyph;
  c->transparent = transparent;
  c->at = before;
  c->inherit = inherit;
  sheer_codes(c, font, sheer, c->judged[at].sheer);
  a->free_fn(a->ctx, sheer);
  c->judged[at].leaned = c->judged[at].leaned || c->leaned;
  c->judged[at].active = false;
  c->leaned = leaned;
  return &c->judged[at];
}

/* An embedded TrueType CIDFont says how its CIDs find their glyphs. */
static void cid_map(Check * c, const GPDF_Object * object) {
  const GPDF_Object * font = resolve(c, object);
  if (!is_name(get(c, font, "Subtype"), "Type0")) {
    return;
  }
  const GPDF_Object * child =
      resolve(c, gpdf_array_get(get(c, font, "DescendantFonts"), 0));
  const GPDF_Object * map = get(c, child, "CIDToGIDMap");
  GPDF_Ref before;
  if (is_name(get(c, child, "Subtype"), "CIDFontType2") &&
      get(c, get(c, child, "FontDescriptor"), "FontFile2") &&
      gpdf_object_type(map) != GPDF_OBJECT_STREAM &&
      !is_name(map, "Identity") && enter(c, object, AS_CID_MAP, &before)) {
    found(c, "6.2.11.3.2", 1);
    c->at = before;
  }
}

/* Whether a string holds a code whose bit is set. */
static bool any_code(const GPDF_Object * text, const uint8_t * codes) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  if (gpdf_object_string(text, &bytes, &length) == GPDF_OK) {
    for (size_t i = 0; i < length; i++) {
      if (codes[bytes[i] >> 3] & 1u << (bytes[i] & 7)) {
        return true;
      }
    }
  }
  return false;
}

/* Whether what is shown draws a glyph that was found transparent. */
static bool shows_sheer(const uint8_t * codes, const GPDF_Object * shown) {
  bool sheer = any_code(shown, codes);
  for (size_t i = 0; i < gpdf_array_count(shown); i++) {
    sheer = sheer || any_code(gpdf_array_get(shown, i), codes);
  }
  return sheer;
}

/* ---- Content ----------------------------------------------------------- */

static const GPDF_Object * resource(Check * c, const GPDF_Object * resources,
    const char * category, const GPDF_Object * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  if (gpdf_object_name(name, &bytes, &length) != GPDF_OK) {
    return NULL;
  }
  const GPDF_Object * named = gpdf_dictionary_find_bytes(
      get(c, resources, category), bytes, length);
  if (!named) {
    /* A name only inherited is one thing; one defined nowhere is part 4's
     * other. */
    named = gpdf_dictionary_find_bytes(
        get(c, c->outer, category), bytes, length);
    c->leaned = true;
    if (named) {
      found(c, "6.2.2", 2);
    }
    else {
      own_found(c, "6.2.2", 3);
      c->unresolved = true;
    }
  }
  return named;
}

static void walk_pattern(
    Check * c, const GPDF_Object * object, const GPDF_Object * resources) {
  const GPDF_Object * pattern = resolve(c, object);
  if (gpdf_object_type(pattern) == GPDF_OBJECT_STREAM) {
    int64_t paint = 0;
    (void)gpdf_object_integer(get(c, pattern, "PaintType"), &paint);
    c->fresh = paint == 1;
    walk_form(c, object, resources);
    return;
  }
  walk_space(c, entry(get(c, pattern, "Shading"), "ColorSpace"), resources, 0);
  walk_state(c, entry(pattern, "ExtGState"), resources);
  Sheer sheer = {0};
  sheer_of(c, resolve(c, entry(pattern, "ExtGState")), &sheer);
  if (sheer.fill || sheer.stroke || sheer.blend || sheer.mask) {
    c->transparent = true;
  }
}

static const char * const OPERATORS[] = {"b", "B", "b*", "B*", "BDC", "BI",
    "BMC", "BT", "BX", "c", "cm", "CS", "cs", "d", "d0", "d1", "Do", "DP",
    "EI", "EMC", "ET", "EX", "f", "F", "f*", "G", "g", "gs", "h", "i", "ID",
    "j", "J", "K", "k", "l", "m", "M", "MP", "n", "q", "Q", "re", "RG", "rg",
    "ri", "s", "S", "SC", "sc", "SCN", "scn", "sh", "T*", "Tc", "Td", "TD",
    "Tf", "Tj", "TJ", "TL", "Tm", "Tr", "Ts", "Tw", "Tz", "v", "w", "W", "W*",
    "y", "'", "\"", NULL};

typedef struct {
  bool stroke_icc_cmyk;
  bool fill_icc_cmyk;
  bool stroke_overprint;
  bool fill_overprint;
  int64_t mode;
  bool stroke_set;
  bool fill_set;
  int64_t render; /* The text rendering mode. */
  const GPDF_Object * font; /* The text font, as the resources give it, */
  const GPDF_Object * font_resources; /* and the resources around it. */
  Sheer sheer;
} Paint;

/* What a form XObject painted under `paint` starts with. */
static Inherit inherit_of(const Paint * paint) {
  const Inherit inherit = {!paint->stroke_set, !paint->fill_set,
      paint->stroke_icc_cmyk, paint->fill_icc_cmyk, paint->stroke_overprint,
      paint->fill_overprint, paint->mode, paint->render, paint->font,
      paint->font_resources, paint->sheer};
  return inherit;
}

/* Whether an image paints the current color through itself. */
static bool is_stencil(Check * c, const GPDF_Object * image) {
  bool flag = false;
  return is_name(get(c, image, "Subtype"), "Image") &&
      gpdf_object_boolean(get(c, image, "ImageMask"), &flag) == GPDF_OK && flag;
}

static void walk_operators(Check * c, const void * data, size_t length,
    const GPDF_Object * resources, bool own, bool initial) {
  GPDF_Content * content = NULL;
  resource_names(c, resources);
  if (c->result != GPDF_OK ||
      failed(c, gpdf_content_create(gpdf_doc_allocator(c->doc), NULL, NULL,
                    data, length, &content))) {
    return;
  }
  Paint stack[29];
  memset(stack, 0, sizeof stack);
  /* A page, a tiling pattern and an appearance start painting in DeviceGray;
   * a form XObject takes what its caller had. */
  const Inherit in = c->inherit;
  memset(&c->inherit, 0, sizeof c->inherit);
  stack[0].stroke_set = !(initial || in.unset_stroke);
  stack[0].fill_set = !(initial || in.unset_fill);
  stack[0].stroke_icc_cmyk = in.stroke_icc_cmyk;
  stack[0].fill_icc_cmyk = in.fill_icc_cmyk;
  stack[0].stroke_overprint = in.stroke_overprint;
  stack[0].fill_overprint = in.fill_overprint;
  stack[0].mode = in.mode;
  stack[0].render = in.render;
  stack[0].font = in.font;
  stack[0].font_resources = in.font_resources;
  stack[0].sheer = in.sheer;
  bool colorless = false; /* A `d1` glyph sets no color of its own. */
  size_t deep = 0;
  if (failed(c, gpdf_pdfa_check_tokens(
                    c->doc, c->report, data, length, c->at, c->page))) {
    return;
  }
  GPDF_Operation op;
  while (c->result == GPDF_OK &&
      !failed(c, gpdf_content_next(content, &op)) && op.name) {
    Paint * paint = &stack[deep < 28 ? deep : 28];
    c->unresolved = false;
    const GPDF_Object * first = op.count ? op.operands[0] : NULL;
    const GPDF_Object * last = op.count ? op.operands[op.count - 1] : NULL;
    size_t i = 0;
    while (OPERATORS[i] &&
        (strlen(OPERATORS[i]) != op.name_length ||
            memcmp(OPERATORS[i], op.name, op.name_length))) {
      i++;
    }
    if (!OPERATORS[i]) {
      found(c, "6.2.2", 1);
      continue;
    }
    const char * name = OPERATORS[i];
    static const char * const coloring[] = {"g", "G", "rg", "RG", "k", "K",
        "cs", "CS", "sc", "SC", "scn", "SCN", "ri", "sh", NULL};
    if (c->glyph && !strcmp(name, "d1")) {
      colorless = true;
    }
    if (colorless) {
      size_t k = 0;
      while (coloring[k] && strcmp(coloring[k], name)) {
        k++;
      }
      if (coloring[k]) {
        continue;
      }
    }
    bool uses = false;
    bool stencil = false; /* An image mask, which is painted as a fill is. */
    for (size_t k = 0; c->part == 1 && k < op.count; k++) {
      if (gpdf_object_type(op.operands[k]) == GPDF_OBJECT_ARRAY &&
          gpdf_array_count(op.operands[k]) > 8191) {
        own_found(c, "6.1.12", 5);
      }
      if (gpdf_object_type(op.operands[k]) == GPDF_OBJECT_DICTIONARY &&
          gpdf_dictionary_count(op.operands[k]) > 4095) {
        own_found(c, "6.1.12", 6);
      }
    }
    if (!strcmp(name, "q")) {
      if (++deep > 28) {
        found(c, "6.1.13", 8);
      }
      else {
        stack[deep] = stack[deep - 1];
      }
    }
    else if (!strcmp(name, "Q")) {
      deep -= deep > 0;
    }
    else if (!strcmp(name, "g") || !strcmp(name, "G")) {
      *(name[0] == 'G' ? &paint->stroke_set : &paint->fill_set) = true;
      *(name[0] == 'G' ? &paint->stroke_icc_cmyk : &paint->fill_icc_cmyk) =
          false;
      use_device(c, GRAY, resources);
    }
    else if (!strcmp(name, "rg") || !strcmp(name, "RG")) {
      *(name[0] == 'R' ? &paint->stroke_set : &paint->fill_set) = true;
      *(name[0] == 'R' ? &paint->stroke_icc_cmyk : &paint->fill_icc_cmyk) =
          false;
      use_device(c, RGB, resources);
    }
    else if (!strcmp(name, "k") || !strcmp(name, "K")) {
      *(name[0] == 'K' ? &paint->stroke_set : &paint->fill_set) = true;
      *(name[0] == 'K' ? &paint->stroke_icc_cmyk : &paint->fill_icc_cmyk) =
          false;
      use_device(c, CMYK, resources);
    }
    else if (!strcmp(name, "cs") || !strcmp(name, "CS")) {
      uses = !device_of(first) && !is_name(first, "Pattern");
      /* A space defined nowhere leaves DeviceGray. */
      if (uses && !resource(c, resources, "ColorSpace", first)) {
        use_device(c, GRAY, resources);
      }
      walk_space(c, first, resources, 0);
      *(name[0] == 'C' ? &paint->stroke_set : &paint->fill_set) = true;
      const bool icc = is_icc_cmyk(c, first, resources);
      if (name[0] == 'C') {
        paint->stroke_icc_cmyk = icc;
      }
      else {
        paint->fill_icc_cmyk = icc;
      }
    }
    else if (!strcmp(name, "scn") || !strcmp(name, "SCN")) {
      /* A color set before any space is one of DeviceGray. */
      if (!(name[0] == 'S' ? paint->stroke_set : paint->fill_set)) {
        use_device(c, GRAY, resources);
        *(name[0] == 'S' ? &paint->stroke_set : &paint->fill_set) = true;
      }
      if (gpdf_object_type(last) == GPDF_OBJECT_NAME) {
        uses = true;
        const GPDF_Object * pattern = resource(c, resources, "Pattern", last);
        /* One defined nowhere leaves DeviceGray. */
        if (!pattern) {
          use_device(c, GRAY, resources);
        }
        walk_pattern(c, pattern, resources);
      }
    }
    else if ((!strcmp(name, "sc") && !paint->fill_set) ||
        (!strcmp(name, "SC") && !paint->stroke_set)) {
      use_device(c, GRAY, resources);
      *(name[0] == 'S' ? &paint->stroke_set : &paint->fill_set) = true;
    }
    else if (!strcmp(name, "ri")) {
      rendering_intent(c, first);
    }
    else if (!strcmp(name, "gs")) {
      uses = true;
      const GPDF_Object * state = resource(c, resources, "ExtGState", first);
      walk_state(c, state, resources);
      const GPDF_Object * dictionary = resolve(c, state);
      bool on = false;
      if (gpdf_object_boolean(get(c, dictionary, "OP"), &on) == GPDF_OK) {
        paint->stroke_overprint = paint->fill_overprint = on;
      }
      if (gpdf_object_boolean(get(c, dictionary, "op"), &on) == GPDF_OK) {
        paint->fill_overprint = on;
      }
      (void)gpdf_object_integer(get(c, dictionary, "OPM"), &paint->mode);
      sheer_of(c, dictionary, &paint->sheer);
      const GPDF_Object * set = get(c, dictionary, "Font");
      if (set) {
        paint->font = gpdf_array_get(set, 0);
        paint->font_resources = resources;
      }
    }
    else if (!strcmp(name, "Do")) {
      uses = true;
      const GPDF_Object * xobject = resource(c, resources, "XObject", first);
      stencil = is_stencil(c, resolve(c, xobject));
      c->inherit = inherit_of(paint);
      walk_xobject(c, xobject, resources);
      memset(&c->inherit, 0, sizeof c->inherit);
    }
    else if (!strcmp(name, "sh")) {
      uses = true;
      const GPDF_Object * shading =
          resolve(c, resource(c, resources, "Shading", first));
      walk_space(c, entry(shading, "ColorSpace"), resources, 0);
    }
    else if (!strcmp(name, "Tf")) {
      uses = true;
      paint->font = resource(c, resources, "Font", first);
      paint->font_resources = resources;
    }
    else if (!strcmp(name, "BDC") || !strcmp(name, "DP")) {
      uses = gpdf_object_type(last) == GPDF_OBJECT_NAME;
      if (op.count > 1) {
        property_list(c, &op, resources);
      }
    }
    else if (op.image) {
      /* The inline image's dictionary is its one operand. */
      const GPDF_Object * d = first;
      bool flag = false;
      const GPDF_Object * mask = gpdf_dictionary_find(d, "IM");
      if (!mask) {
        mask = gpdf_dictionary_find(d, "ImageMask");
      }
      stencil = gpdf_object_boolean(mask, &flag) == GPDF_OK && flag;
      flag = false;
      const GPDF_Object * smooth = gpdf_dictionary_find(d, "I");
      if (!smooth) {
        smooth = gpdf_dictionary_find(d, "Interpolate");
      }
      if (gpdf_object_boolean(smooth, &flag) == GPDF_OK && flag) {
        found(c, "6.2.8", 3);
      }
      rendering_intent(c, gpdf_dictionary_find(d, "Intent"));
      const GPDF_Object * filters = gpdf_dictionary_find(d, "F");
      if (!filters) {
        filters = gpdf_dictionary_find(d, "Filter");
      }
      static const char * const lzw[] = {"LZWDecode", "LZW", NULL};
      static const char * const allowed[] = {"ASCIIHexDecode",
          "ASCII85Decode", "FlateDecode", "RunLengthDecode", "CCITTFaxDecode",
          "DCTDecode", "AHx", "A85", "Fl", "RL", "CCF", "DCT", NULL};
      const size_t count = gpdf_object_type(filters) == GPDF_OBJECT_ARRAY
          ? gpdf_array_count(filters)
          : filters != NULL;
      for (size_t k = 0; k < count; k++) {
        const GPDF_Object * filter =
            gpdf_object_type(filters) == GPDF_OBJECT_ARRAY
            ? gpdf_array_get(filters, k)
            : filters;
        if (c->part == 1 ? one_of(filter, lzw) : !one_of(filter, allowed)) {
          found(c, "6.1.10", 1);
        }
      }
      const GPDF_Object * space = gpdf_dictionary_find(d, "CS");
      if (!space) {
        space = gpdf_dictionary_find(d, "ColorSpace");
      }
      uses = gpdf_object_type(space) == GPDF_OBJECT_NAME && !device_of(space);
      if (!colorless && uses &&
          !resource(c, resources, "ColorSpace", space)) {
        use_device(c, GRAY, resources);
      }
      if (!colorless) {
        walk_space(c, space, resources, 0);
      }
    }
    const bool strokes = !strcmp(name, "S") || !strcmp(name, "s") ||
        !strcmp(name, "B") || !strcmp(name, "B*") || !strcmp(name, "b") ||
        !strcmp(name, "b*");
    const bool shows = !strcmp(name, "Tj") || !strcmp(name, "TJ") ||
        !strcmp(name, "'") || !strcmp(name, "\"");
    if (!strcmp(name, "Tr")) {
      (void)gpdf_object_integer(first, &paint->render);
    }
    /* A font is read when something is shown with it, not when selected. */
    if (shows && paint->font) {
      walk_font(c, paint->font);
      /* The glyphs of a Type 3 font paint in the state the text is shown in,
       * and none of them where it is not rendered. */
      c->inherit = inherit_of(paint);
      c->inherit.font = NULL;
      c->inherit.font_resources = NULL;
      c->inherit.render = 0;
      if (paint->render == 3) {
        c->inherit.unset_stroke = c->inherit.unset_fill = false;
      }
      const Judged * glyphs =
          walk_glyphs(c, paint->font, paint->font_resources);
      memset(&c->inherit, 0, sizeof c->inherit);
      /* Part 1 does not count text that is never rendered. */
      if (c->part != 1 || paint->render != 3) {
        cid_map(c, paint->font);
      }
      if (glyphs && paint->render != 3 && shows_sheer(glyphs->sheer, last)) {
        c->transparent = true;
      }
    }
    const bool filled_text = shows &&
        (paint->render == 0 || paint->render == 2 || paint->render == 4 ||
            paint->render == 6);
    const bool fills = filled_text || stencil || !strcmp(name, "f") ||
        !strcmp(name, "F") || !strcmp(name, "f*") || !strcmp(name, "B") ||
        !strcmp(name, "B*") || !strcmp(name, "b") || !strcmp(name, "b*");
    /* Transparency is that of what is painted: an XObject and a shading are
     * painted as fills are. */
    const Sheer sheer = paint->sheer;
    const bool stroked_text =
        shows && (paint->render == 1 || paint->render == 2 ||
                     paint->render == 5 || paint->render == 6);
    const bool filled = fills || op.image || !strcmp(name, "sh") ||
        !strcmp(name, "Do");
    const bool stroked = strokes || stroked_text;
    if (((filled || stroked) && (sheer.blend || sheer.mask)) ||
        (filled && sheer.fill) || (stroked && sheer.stroke)) {
      c->transparent = true;
    }
    if ((stroked && !paint->stroke_set) || (fills && !paint->fill_set)) {
      use_device(c, GRAY, resources);
      paint->stroke_set = paint->stroke_set || stroked;
      paint->fill_set = paint->fill_set || fills;
    }
    if (uses && !own && !c->unresolved) {
      found(c, "6.2.2", 2);
    }
    if (paint->mode == 1 &&
        ((strokes && paint->stroke_overprint && paint->stroke_icc_cmyk) ||
            (fills && paint->fill_overprint && paint->fill_icc_cmyk))) {
      found(c, "6.2.4.2", 2);
    }
  }
  gpdf_content_destroy(content);
}

static void walk_content(Check * c, const void * data, size_t length,
    const GPDF_Object * resources, bool own, bool initial) {
  if (c->nested < MOST_NESTED) {
    c->nested++;
    walk_operators(c, data, length, resources, own, initial);
    c->nested--;
  }
}

/* What part 1 asks of a form XObject that the later parts do not. */
static void first_form(Check * c, const GPDF_Object * form) {
  if (entry(form, "OPI")) {
    own_found(c, "6.2.4", 2);
  }
  if (entry(form, "PS") || is_name(get(c, form, "Subtype2"), "PS")) {
    own_found(c, "6.2.5", 1);
  }
  if (get(c, form, "SMask")) {
    own_found(c, "6.4", 2);
  }
  /* A soft mask's group is told of as the soft mask. */
  if (!c->masking &&
      is_name(get(c, get(c, form, "Group"), "S"), "Transparency")) {
    own_found(c, "6.4", 3);
  }
}

static void walk_form(
    Check * c, const GPDF_Object * object, const GPDF_Object * outer) {
  GPDF_Ref before;
  const bool fresh = c->fresh;
  c->fresh = false;
  if (!object) {
    return;
  }
  const GPDF_Object * form = resolve(c, object);
  if (is_name(get(c, get(c, form, "Group"), "S"), "Transparency")) {
    c->transparent = true;
  }
  GPDF_Ref ref = {0, 0};
  const bool numbered = gpdf_object_reference(object, &ref) == GPDF_OK;
  if (numbered && ref.number >= c->limit) {
    return;
  }
  /* A stream that starts afresh takes nothing but the initial colors. */
  if (fresh) {
    memset(&c->inherit, 0, sizeof c->inherit);
    c->inherit.unset_stroke = c->inherit.unset_fill = true;
  }
  const GPDF_Object * own = get(c, form, "Resources");
  size_t at = SIZE_MAX;
  bool again = false;
  if (numbered) {
    const Key key = key_of(c, outer);
    bool walk = false;
    Judged * had = judge(c, ref.number, &key, own != NULL, &walk);
    if (!had || !walk) {
      c->transparent = c->transparent || (had && had->transparent);
      return;
    }
    at = (size_t)(had - c->judged);
    again = had->before != 0;
    had->active = true;
  }
  const Inherit inherit = c->inherit;
  const bool transparent = c->transparent;
  const bool leaned = c->leaned;
  c->transparent = false;
  c->leaned = false;
  before = c->at;
  if (numbered) {
    c->at = ref;
  }
  if (entry(form, "OPI") ||
      (c->part != 4 &&
          (entry(form, "PS") || is_name(get(c, form, "Subtype2"), "PS")))) {
    found(c, "6.2.9", 1);
  }
  if (entry(form, "Ref")) {
    found(c, "6.2.9", 2);
  }
  if (c->part == 1) {
    first_form(c, form);
  }
  const unsigned blend = c->blend;
  const GPDF_Object * blend_profile = c->blend_profile;
  const GPDF_Object * around = c->outer;
  blending_space(c, get(c, form, "Group"), outer, false);
  associate(c, form);
  associate_resources(c, own);
  GPDF_Decoded decoded;
  memset(&decoded, 0, sizeof decoded);
  if (gpdf_object_type(form) == GPDF_OBJECT_STREAM &&
      decode_to_walk(c, form, again, &decoded)) {
    c->outer = outer;
    c->inherit = inherit;
    walk_content(c, decoded.data, decoded.length, own ? own : outer,
        own != NULL, false);
  }
  gpdf_decoded_clear(&decoded, gpdf_doc_allocator(c->doc));
  c->outer = around;
  c->blend = blend;
  c->blend_profile = blend_profile;
  c->at = before;
  memset(&c->inherit, 0, sizeof c->inherit);
  if (at != SIZE_MAX) {
    c->judged[at].transparent = c->transparent;
    c->judged[at].leaned = c->judged[at].leaned || c->leaned;
    c->judged[at].active = false;
  }
  c->leaned = leaned;
  c->transparent = c->transparent || transparent;
}

/* ---- Annotations and fields -------------------------------------------- */

static void appearances(
    Check * c, const GPDF_Object * object, const GPDF_Object * resources) {
  const GPDF_Object * appearance = resolve(c, object);
  if (gpdf_object_type(appearance) == GPDF_OBJECT_STREAM) {
    c->fresh = true;
    walk_form(c, object, resources);
    return;
  }
  for (size_t i = 0; i < gpdf_dictionary_count(appearance); i++) {
    c->fresh = true;
    walk_form(c, gpdf_dictionary_value(appearance, i), resources);
  }
}

/* Part 4: a catalog's, page's or annotation's additional actions are those of
 * the pointer and the focus only. */
static void restricted_actions(Check * c, const GPDF_Object * object) {
  static const char * const allowed[] = {"E", "X", "D", "U", "Fo", "Bl", NULL};
  const GPDF_Object * actions = get(c, object, "AA");
  for (size_t i = 0; i < gpdf_dictionary_count(actions); i++) {
    if (!one_of(gpdf_dictionary_key(actions, i), allowed)) {
      own_found(c, "6.6.3", 1);
      return;
    }
  }
}

/* The stream of a 3D annotation, given as it is or by a reference dictionary:
 * its color space, and level e's rule about its format. */
static void artwork(Check * c, const GPDF_Object * stream,
    const GPDF_Object * resources) {
  if (gpdf_object_type(stream) == GPDF_OBJECT_DICTIONARY) {
    stream = get(c, stream, "3DD");
  }
  if (gpdf_object_type(stream) != GPDF_OBJECT_STREAM) {
    return;
  }
  const GPDF_Object * subtype = get(c, stream, "Subtype");
  if (c->flavor == 'E' && !is_name(subtype, "U3D") &&
      !is_name(subtype, "PRC")) {
    own_found(c, "6.1.6.1", 3);
  }
  walk_space(c, entry(stream, "ColorSpace"), resources, 0);
}

/* What part 1 asks of an annotation under numbers of its own. */
static void first_annotation(
    Check * c, const GPDF_Object * a, const GPDF_Object * subtype) {
  double alpha = 1.0;
  if (gpdf_object_number(get(c, a, "CA"), &alpha) == GPDF_OK &&
      alpha != 1.0) {
    own_found(c, "6.5.3", 1);
  }
  int64_t flags = 0;
  /* Printed; not invisible, hidden or unviewable. */
  if (gpdf_object_integer(get(c, a, "F"), &flags) != GPDF_OK ||
      !(flags & 4) || (flags & (1 | 2 | 32))) {
    own_found(c, "6.5.3", 2);
  }
  if ((entry(a, "C") || entry(a, "IC")) &&
      !(c->has_intent && c->intent == RGB)) {
    own_found(c, "6.5.3", 3);
  }
  if (is_name(subtype, "Widget")) {
    if (entry(a, "A")) {
      own_found(c, "6.6.1", 3);
    }
    if (entry(a, "AA")) {
      own_found(c, "6.6.2", 1);
      own_found(c, "6.6.2", 2);
    }
    if (!get(c, a, "AP")) {
      own_found(c, "6.9", 2);
    }
  }
}

static void walk_annotation(
    Check * c, const GPDF_Object * object, const GPDF_Object * resources) {
  GPDF_Ref before;
  if (!enter(c, object, AS_ANNOTATION, &before)) {
    return;
  }
  const GPDF_Object * a = resolve(c, object);
  const GPDF_Object * subtype = get(c, a, "Subtype");
  static const char * const types[] = {"Text", "Link", "FreeText", "Line",
      "Square", "Circle", "Polygon", "PolyLine", "Highlight", "Underline",
      "Squiggly", "StrikeOut", "Stamp", "Caret", "Ink", "Popup",
      "Widget", "PrinterMark", "TrapNet", "Watermark", "Redact", NULL};
  if (!dictionary_of(a)) {
    c->at = before;
    return;
  }
  associate(c, a);
  if (c->part == 1) {
    first_annotation(c, a, subtype);
  }
  const bool attached = is_name(subtype, "FileAttachment") &&
      (c->part == 2 || c->part == 3 || c->flavor == 'F');
  const bool later = c->part == 4 &&
      (is_name(subtype, "Projection") ||
          (c->flavor == 'E' &&
              (is_name(subtype, "3D") || is_name(subtype, "RichMedia"))));
  static const char * const first[] = {"Text", "Link", "FreeText", "Line",
      "Square", "Circle", "Highlight", "Underline", "Squiggly", "StrikeOut",
      "Stamp", "Ink", "Popup", "Widget", "PrinterMark", "TrapNet", NULL};
  if (!attached && !later &&
      !one_of(subtype, c->part == 1 ? first : types)) {
    found(c, "6.3.1", 1);
  }
  const bool popup = is_name(subtype, "Popup");
  int64_t flags = 0;
  if (gpdf_object_integer(get(c, a, "F"), &flags) != GPDF_OK) {
    if (!popup) {
      found(c, "6.3.2", 1);
    }
  }
  /* Printed; not invisible, hidden, unviewable or toggled. */
  else if (!(flags & 4) || (flags & (1 | 2 | 32 | 256))) {
    found(c, "6.3.2", 2);
  }
  const GPDF_Object * box = get(c, a, "Rect");
  double r[4] = {0};
  for (size_t i = 0; i < 4; i++) {
    (void)gpdf_object_number(resolve(c, gpdf_array_get(box, i)), &r[i]);
  }
  const GPDF_Object * ap = get(c, a, "AP");
  if (!ap) {
    if (!popup && !is_name(subtype, "Link") &&
        !(c->part == 4 && is_name(subtype, "Projection")) &&
        !(r[0] == r[2] && r[1] == r[3])) {
      found(c, "6.3.3", 1);
    }
  }
  else {
    const GPDF_Object * d = dictionary_of(ap);
    for (size_t i = 0; i < gpdf_dictionary_count(d); i++) {
      if (!is_name(gpdf_dictionary_key(d, i), "N")) {
        found(c, "6.3.3", 2);
      }
    }
    const GPDF_Object * normal = get(c, ap, "N");
    const GPDF_Object * field = get(c, a, "FT");
    if (!field) {
      field = get(c, get(c, a, "Parent"), "FT");
    }
    if (is_name(subtype, "Widget") && is_name(field, "Btn") &&
        gpdf_object_type(normal) != GPDF_OBJECT_DICTIONARY) {
      found(c, "6.3.3", 3);
    }
    if (!(is_name(subtype, "Widget") && is_name(field, "Btn")) &&
        gpdf_object_type(normal) != GPDF_OBJECT_STREAM) {
      found(c, "6.3.3", 4);
    }
    for (size_t i = 0; i < gpdf_dictionary_count(d); i++) {
      appearances(c, gpdf_dictionary_value(d, i), resources);
    }
  }
  if (is_name(subtype, "Widget")) {
    /* Part 4 lets a widget have additional actions. */
    if (entry(a, "A") || (c->part != 4 && entry(a, "AA"))) {
      found(c, "6.4.1", 1);
    }
  }
  if (c->part == 4) {
    if (!is_name(subtype, "Widget")) {
      restricted_actions(c, a);
    }
    const GPDF_Object * blend = get(c, a, "BM");
    if (gpdf_object_type(blend) == GPDF_OBJECT_NAME) {
      if (!one_of(blend, BLENDS)) {
        found(c, "6.2.10", 1);
      }
      if (!is_name(blend, "Normal") && !is_name(blend, "Compatible")) {
        c->transparent = true;
      }
    }
  }
  if (is_name(subtype, "3D")) {
    artwork(c, get(c, a, "3DD"), resources);
  }
  walk_action(c, entry(a, "A"), 0);
  const GPDF_Object * additional = get(c, a, "AA");
  for (size_t i = 0; i < gpdf_dictionary_count(additional); i++) {
    walk_action(c, gpdf_dictionary_value(additional, i), 0);
  }
  c->at = before;
}

static void walk_field(Check * c, const GPDF_Object * object, int depth) {
  GPDF_Ref before;
  if (depth > MOST_DEPTH || !enter(c, object, AS_FIELD, &before)) {
    return;
  }
  const GPDF_Object * field = resolve(c, object);
  if (c->part == 1 && entry(field, "AA")) {
    own_found(c, "6.6.2", 2);
  }
  /* A field that is also its widget has its `A` told of as the widget's. */
  if (entry(field, "AA") ||
      (entry(field, "A") &&
          !is_name(get(c, field, "Subtype"), "Widget"))) {
    found(c, "6.4.1", 2);
  }
  walk_action(c, entry(field, "A"), 0);
  const GPDF_Object * additional = get(c, field, "AA");
  for (size_t i = 0; i < gpdf_dictionary_count(additional); i++) {
    walk_action(c, gpdf_dictionary_value(additional, i), 0);
  }
  const GPDF_Object * kids = get(c, field, "Kids");
  for (size_t i = 0; i < gpdf_array_count(kids); i++) {
    walk_field(c, gpdf_array_get(kids, i), depth + 1);
  }
  c->at = before;
}

/* ---- The document ------------------------------------------------------ */

static void output_intents(Check * c, const GPDF_Object * of) {
  const GPDF_Object * intents = get(c, of, "OutputIntents");
  GPDF_Ref profile = {0, 0};
  bool have = false;
  for (size_t i = 0; i < gpdf_array_count(intents); i++) {
    const GPDF_Object * intent = resolve(c, gpdf_array_get(intents, i));
    const GPDF_Object * written = entry(intent, "DestOutputProfile");
    const GPDF_Object * stream = resolve(c, written);
    const bool pdfa = is_name(get(c, intent, "S"), "GTS_PDFA1");
    /* Part 4 forbids the key in any output intent, parts 2 and 3 in a
     * PDF/X one. */
    if (entry(intent, "DestOutputProfileRef") &&
        (c->part == 4 || is_name(get(c, intent, "S"), "GTS_PDFX"))) {
      found(c, "6.2.3", 3);
    }
    GPDF_Ref ref = {0, 0};
    if (gpdf_object_type(stream) != GPDF_OBJECT_STREAM) {
      continue;
    }
    (void)gpdf_object_reference(written, &ref);
    if (have && ref.number != profile.number) {
      found(c, "6.2.3", 2);
    }
    have = true;
    profile = ref;
    GPDF_Decoded decoded;
    memset(&decoded, 0, sizeof decoded);
    const bool read =
        !failed(c, gpdf_doc_stream_decode(c->doc, stream, &decoded)) &&
        decoded.length >= 128;
    if (!read) {
      found(c, "6.2.3", 1);
      /* A profile too short to name a color space has no N to match. */
      if (c->part == 1) {
        own_found(c, "6.2.3.2", 2);
      }
    }
    if (read) {
      const uint8_t * p = decoded.data;
      const unsigned color = !memcmp(p + 16, "GRAY", 4) ? GRAY
          : !memcmp(p + 16, "RGB ", 4)                  ? RGB
          : !memcmp(p + 16, "CMYK", 4)                  ? CMYK
                                                        : 0;
      if ((memcmp(p + 12, "prtr", 4) && memcmp(p + 12, "mntr", 4)) ||
          (!color && (c->part == 4 || memcmp(p + 16, "Lab ", 4))) ||
          p[8] > (c->part == 1 ? 2 : 4)) {
        found(c, "6.2.3", 1);
      }
      int64_t n = 0;
      (void)gpdf_object_integer(get(c, stream, "N"), &n);
      if (c->part == 1 && n != channels(p + 16)) {
        own_found(c, "6.2.3.2", 2);
      }
      if (pdfa) {
        c->has_intent = true;
        c->intent = color;
        c->intent_profile = stream;
      }
    }
    gpdf_decoded_clear(&decoded, gpdf_doc_allocator(c->doc));
  }
}

#define MOST_CONFIGURATIONS 256
#define MOST_GROUPS 4096

/* Mark in `seen` the groups of `groups` that `order`, and the arrays in it,
 * refer to. */
static void listed_groups(Check * c, const GPDF_Object * order,
    const GPDF_Object * groups, uint8_t * seen, size_t count, int depth) {
  for (size_t i = 0; depth < MOST_DEPTH && i < gpdf_array_count(order); i++) {
    const GPDF_Object * item = gpdf_array_get(order, i);
    GPDF_Ref ref = {0, 0};
    if (gpdf_object_reference(item, &ref) == GPDF_OK) {
      for (size_t g = 0; g < count; g++) {
        GPDF_Ref group = {0, 0};
        if (gpdf_object_reference(gpdf_array_get(groups, g), &group) ==
                GPDF_OK &&
            group.number == ref.number) {
          seen[g] = 1;
        }
      }
    }
    const GPDF_Object * nested = resolve(c, item);
    if (gpdf_object_type(nested) == GPDF_OBJECT_ARRAY) {
      listed_groups(c, nested, groups, seen, count, depth + 1);
    }
  }
}

/* Whether an `/Order` refers to every group there is. */
static bool ordered(
    Check * c, const GPDF_Object * order, const GPDF_Object * groups) {
  uint8_t seen[MOST_GROUPS] = {0};
  size_t count = gpdf_array_count(groups);
  if (count > MOST_GROUPS) {
    count = MOST_GROUPS;
  }
  listed_groups(c, order, groups, seen, count, 0);
  for (size_t g = 0; g < count; g++) {
    if (!seen[g]) {
      return false;
    }
  }
  return true;
}

/* 6.9: each configuration of the optional content. */
static void optional_content(Check * c, const GPDF_Object * catalog) {
  const GPDF_Object * properties = get(c, catalog, "OCProperties");
  if (!properties) {
    return;
  }
  const GPDF_Object * others = get(c, properties, "Configs");
  const GPDF_Object * groups = get(c, properties, "OCGs");
  const size_t count = 1 + gpdf_array_count(others);
  for (size_t i = 0; i < count && i < MOST_CONFIGURATIONS; i++) {
    const GPDF_Object * configuration = i
        ? resolve(c, gpdf_array_get(others, i - 1))
        : get(c, properties, "D");
    const GPDF_Object * name = get(c, configuration, "Name");
    const uint8_t * bytes = NULL;
    size_t length = 0;
    if (!dictionary_of(configuration)) {
      continue;
    }
    if (gpdf_object_string(name, &bytes, &length) != GPDF_OK ||
        (!length && c->part != 4)) {
      found(c, "6.9", 1);
    }
    for (size_t j = 0; j < i; j++) {
      const GPDF_Object * earlier = j
          ? resolve(c, gpdf_array_get(others, j - 1))
          : get(c, properties, "D");
      if (same_string(name, get(c, earlier, "Name"))) {
        found(c, "6.9", 2);
        break;
      }
    }
    const GPDF_Object * order = get(c, configuration, "Order");
    if (order && !ordered(c, order, groups)) {
      found(c, "6.9", 3);
    }
    if (entry(configuration, "AS")) {
      found(c, "6.9", 4);
    }
  }
}

static void additional_actions(Check * c, const GPDF_Object * object) {
  const GPDF_Object * actions = get(c, object, "AA");
  for (size_t i = 0; i < gpdf_dictionary_count(actions); i++) {
    walk_action(c, gpdf_dictionary_value(actions, i), 0);
  }
}

/* An entry the page has or inherits. */
static const GPDF_Object * inherited(
    Check * c, const GPDF_Object * page, const char * key) {
  for (int i = 0; page && i < MOST_DEPTH; i++) {
    const GPDF_Object * value = get(c, page, key);
    if (value) {
      return value;
    }
    page = get(c, page, "Parent");
  }
  return NULL;
}

static void walk_page(Check * c, size_t index) {
  GPDF_Page page;
  if (failed(c, gpdf_doc_page(c->doc, index, &page))) {
    return;
  }
  c->page = index;
  c->at = page.ref;
  c->transparent = false;
  const GPDF_Object * d = page.dictionary;
  const GPDF_Object * resources = resolve(c, page.resources);
  if (entry(d, "PresSteps")) {
    found(c, "6.10", 2);
  }
  if (entry(d, "AA")) {
    found(c, "6.5.2", 2);
    if (c->part == 4) {
      restricted_actions(c, d);
    }
    additional_actions(c, d);
  }
  /* Part 4 lets a page have an output intent of its own. */
  const bool has_intent = c->has_intent;
  const unsigned intent = c->intent;
  const GPDF_Object * intent_profile = c->intent_profile;
  if (c->part == 4) {
    output_intents(c, d);
  }
  c->outer = NULL;
  c->blend = 0;
  c->blend_profile = NULL;
  static const char * const boxes[] = {
      "MediaBox", "CropBox", "BleedBox", "TrimBox", "ArtBox"};
  for (size_t b = 0; b < 5; b++) {
    const GPDF_Object * box = inherited(c, d, boxes[b]);
    double r[4] = {0};
    if (gpdf_array_count(box) != 4) {
      continue;
    }
    for (size_t i = 0; i < 4; i++) {
      (void)gpdf_object_number(resolve(c, gpdf_array_get(box, i)), &r[i]);
    }
    const double w = r[2] > r[0] ? r[2] - r[0] : r[0] - r[2];
    const double h = r[3] > r[1] ? r[3] - r[1] : r[1] - r[3];
    if (w < 3 || h < 3 || w > 14400 || h > 14400) {
      found(c, "6.1.13", 11);
    }
  }
  associate(c, d);
  associate_resources(c, resources);
  const GPDF_Object * group = get(c, d, "Group");
  const bool grouped = is_name(get(c, group, "S"), "Transparency");
  if (grouped) {
    blending_space(c, group, resources, true);
    if (c->part == 1) {
      own_found(c, "6.4", 3);
    }
  }
  GPDF_Decoded decoded;
  memset(&decoded, 0, sizeof decoded);
  if (!failed(c,
          gpdf_doc_page_content(
              c->doc, &page, gpdf_doc_allocator(c->doc), &decoded))) {
    walk_content(
        c, decoded.data, decoded.length, resources, entry(d, "Resources"), true);
  }
  gpdf_decoded_clear(&decoded, gpdf_doc_allocator(c->doc));
  const GPDF_Object * annotations = get(c, d, "Annots");
  for (size_t i = 0; i < gpdf_array_count(annotations); i++) {
    walk_annotation(c, gpdf_array_get(annotations, i), resources);
  }
  if ((c->transparent || grouped) && !c->has_intent &&
      !(grouped && entry(group, "CS"))) {
    found(c, "6.2.10", 2);
  }
  c->has_intent = has_intent;
  c->intent = intent;
  c->intent_profile = intent_profile;
}

/* Part 4's rules about the trailer's Info and the catalog's Version, and level
 * f's about the name dictionary. */
static void fourth_document(Check * c, const GPDF_Object * trailer,
    const GPDF_Object * catalog) {
  if (entry(trailer, "Info")) {
    if (!entry(catalog, "PieceInfo")) {
      own_found(c, "6.1.3", 4);
    }
    const GPDF_Object * info = dictionary_of(get(c, trailer, "Info"));
    if (info &&
        (gpdf_dictionary_count(info) != 1 || !entry(info, "ModDate"))) {
      own_found(c, "6.1.3", 5);
    }
  }
  const GPDF_Object * version = get(c, catalog, "Version");
  if (version) {
    const uint8_t * bytes = NULL;
    size_t length = 0;
    if (gpdf_object_name(version, &bytes, &length) != GPDF_OK &&
        gpdf_object_string(version, &bytes, &length) != GPDF_OK) {
      length = 0;
    }
    if (length != 3 || bytes[0] != '2' || bytes[1] != '.' || bytes[2] < '0' ||
        bytes[2] > '9') {
      own_found(c, "6.1.12", 1);
    }
  }
  if (c->flavor == 'F' &&
      !entry(get(c, catalog, "Names"), "EmbeddedFiles")) {
    own_found(c, "6.9", 5);
  }
}

/* What part 1 asks of the catalog under numbers of its own. */
static void first_document(Check * c, const GPDF_Object * catalog) {
  if (get(c, catalog, "OCProperties")) {
    own_found(c, "6.1.13", 1);
  }
  if (entry(get(c, catalog, "Names"), "EmbeddedFiles")) {
    own_found(c, "6.1.11", 2);
  }
  if (entry(get(c, catalog, "Metadata"), "Filter")) {
    own_found(c, "6.7.2", 2);
  }
}

static void tree_name(void * context, const GPDF_Object * name, GPDF_Ref at) {
  Check * c = context;
  const GPDF_Ref before = c->at;
  c->at = at;
  check_utf8_name(c, name);
  c->at = before;
}

static void walk_document(Check * c, GPDF_CheckLevel level) {
  const GPDF_Object * trailer = gpdf_doc_trailer(c->doc);
  const GPDF_Object * root = gpdf_dictionary_find(trailer, "Root");
  const GPDF_Object * catalog = resolve(c, root);
  (void)gpdf_object_reference(root, &c->at);
  (void)failed(c, gpdf_pdfa_check_metadata(c->doc, c->report, level));
  associate(c, catalog);
  /* The structure tree answers to level A, to the associated files of PDF/A-3
   * and to part 4's ActualText. */
  if (c->flavor == 'A' || c->part >= 3) {
    (void)failed(c,
        gpdf_pdfa_check_tree(c->doc, c->report, c->associated, c->limit));
  }
  if (c->part != 1) {
    (void)failed(c, gpdf_pdfa_tree_names(c->doc, tree_name, c));
  }
  output_intents(c, catalog);
  if (c->part == 1) {
    first_document(c, catalog);
  }
  if (c->part == 4) {
    fourth_document(c, trailer, catalog);
    restricted_actions(c, catalog);
  }
  if (entry(catalog, "AA")) {
    found(c, "6.5.2", 1);
    additional_actions(c, catalog);
  }
  if (entry(get(c, catalog, "Names"), "AlternatePresentations")) {
    found(c, "6.10", 1);
  }
  if (entry(catalog, "Requirements")) {
    found(c, "6.11", 1);
  }
  optional_content(c, catalog);
  if (entry(catalog, "NeedsRendering")) {
    found(c, "6.4.2", 2);
  }
  const GPDF_Object * permissions = get(c, catalog, "Perms");
  bool certified = false;
  const GPDF_Object * d = dictionary_of(permissions);
  for (size_t i = 0; i < gpdf_dictionary_count(d); i++) {
    const GPDF_Object * key = gpdf_dictionary_key(d, i);
    certified = certified || is_name(key, "DocMDP");
    if (!is_name(key, "DocMDP") && !is_name(key, "UR3")) {
      found(c, "6.1.12", 1);
    }
  }
  if (certified) {
    const GPDF_Object * references =
        get(c, get(c, permissions, "DocMDP"), "Reference");
    for (size_t i = 0; i < gpdf_array_count(references); i++) {
      const GPDF_Object * one = resolve(c, gpdf_array_get(references, i));
      if (entry(one, "DigestLocation") || entry(one, "DigestMethod") ||
          entry(one, "DigestValue")) {
        found(c, "6.1.12", 2);
      }
    }
  }
  const GPDF_Object * form = get(c, catalog, "AcroForm");
  bool flag = false;
  if (entry(form, "XFA")) {
    found(c, "6.4.2", 1);
  }
  if (gpdf_object_boolean(get(c, form, "NeedAppearances"), &flag) ==
          GPDF_OK &&
      flag) {
    found(c, "6.4.1", 3);
  }
  const GPDF_Object * fields = get(c, form, "Fields");
  for (size_t i = 0; i < gpdf_array_count(fields); i++) {
    walk_field(c, gpdf_array_get(fields, i), 0);
  }
  const GPDF_Object * open = entry(catalog, "OpenAction");
  if (gpdf_object_type(resolve(c, open)) == GPDF_OBJECT_DICTIONARY) {
    walk_action(c, open, 0);
  }
  /* The outline's actions, however its entries are linked. */
  const GPDF_Object * next[MOST_DEPTH + 1];
  size_t depth = 0;
  size_t steps = 0;
  next[0] = entry(get(c, catalog, "Outlines"), "First");
  while (c->result == GPDF_OK && steps < 100000) {
    if (!next[depth]) {
      if (!depth--) {
        break;
      }
      continue;
    }
    GPDF_Ref before;
    if (!enter(c, next[depth], AS_OTHER, &before)) {
      next[depth] = NULL;
      continue;
    }
    const GPDF_Object * item = resolve(c, next[depth]);
    steps++;
    walk_action(c, entry(item, "A"), 0);
    next[depth] = entry(item, "Next");
    if (entry(item, "First") && depth < MOST_DEPTH) {
      next[++depth] = entry(item, "First");
    }
    c->at = before;
  }
  size_t pages = 0;
  if (!failed(c, gpdf_doc_page_count(c->doc, &pages))) {
    for (size_t i = 0; i < pages && c->result == GPDF_OK; i++) {
      walk_page(c, i);
    }
  }
}

GPDF_Result gpdf_pdfa_check_nested(GPDF_Doc * doc, GPDF_CheckLevel level,
    unsigned nesting, GPDF_CheckReport ** out) {
  if (out) {
    *out = NULL;
  }
  if (!doc || !out || !gpdf_pdfa_part(level)) {
    return GPDF_ERR_INVALID;
  }
  GPDF_Result result = gpdf_doc_check_open(doc);
  if (result != GPDF_OK) {
    return result;
  }
  const GPDF_Allocator * a = gpdf_doc_allocator(doc);
  GPDF_CheckReport * report = gpdf_check_report_new(a, level);
  Check * c = a->calloc_fn(a->ctx, 1, sizeof *c);
  const uint32_t limit = gpdf_doc_object_limit(doc);
  unsigned * seen = a->calloc_fn(a->ctx, limit ? limit : 1, sizeof *seen);
  uint8_t * associated = a->calloc_fn(a->ctx, limit ? limit : 1, 1);
  uint32_t * judged_at =
      a->calloc_fn(a->ctx, limit ? limit : 1, sizeof *judged_at);
  if (!report || !c || !seen || !associated || !judged_at) {
    result = GPDF_ERR_OOM;
  }
  else {
    c->doc = doc;
    c->report = report;
    c->result = GPDF_OK;
    c->seen = seen;
    c->associated = associated;
    c->judged_at = judged_at;
    c->limit = limit;
    c->part = gpdf_pdfa_part(level);
    c->flavor = gpdf_pdfa_conformance(level);
    c->page = GPDF_NO_PAGE;
    result = gpdf_pdfa_check_file(doc, report);
    if (result == GPDF_OK) {
      walk_document(c, level);
      if (c->result == GPDF_OK) {
        c->result = gpdf_pdfa_check_objects(
            doc, report, nesting, associated, limit);
      }
      result = gpdf_check_report_oom(report) ? GPDF_ERR_OOM : c->result;
    }
  }
  if (c) {
    a->free_fn(a->ctx, c->judged);
  }
  a->free_fn(a->ctx, judged_at);
  a->free_fn(a->ctx, associated);
  a->free_fn(a->ctx, seen);
  a->free_fn(a->ctx, c);
  if (result == GPDF_OK) {
    *out = report;
  }
  else {
    gpdf_check_report_destroy(report);
  }
  return result;
}
