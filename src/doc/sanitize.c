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
 * Actions (12.6), listed and taken out.
 *
 * One walk serves both.  It goes from the trailer's `/Root` through every
 * object that leads to, each once for each way it is read; within an object it
 * keeps its own stack.  What a key means decides how its value is read: the
 * entries of `/AA` are actions, the items of `/Annots` are annotations.
 */

#include "../object/internal.h"
#include "assemble.h"
#include "doc.h"

#include <ghoti.io/pdf/edit.h>
#include <ghoti.io/pdf/sanitize.h>
#include <ghoti.io/pdf/text.h>

#include <string.h>

#define TYPE(object) gpdf_object_type(object)

/* How a container is read. */
typedef enum {
  AS_PLAIN,   /* A dictionary's keys say; an array's items are plain. */
  AS_EVENTS,  /* A dictionary of `/AA`: every value is an action. */
  AS_ACTIONS, /* An array of `/Next`. */
  AS_ANNOTS,  /* An array of `/Annots`. */
  AS_COUNT
} As;

typedef struct Queued {
  GPDF_Ref ref;
  As as;
} Queued;

/* A container being gone through. */
typedef struct Level {
  const GPDF_Object * source;
  As as;
  size_t next;
  size_t made; /* Entries or items kept. */
  const GPDF_Object ** keys;
  const GPDF_Object ** values;
  bool changed;
} Level;

typedef struct Walk {
  GPDF_Doc * doc;
  uint32_t classes; /* 0 to list. */
  GPDF_Arena * arena; /* For what replaces an object. */
  Queued * queue;
  size_t queued, capacity;
  uint8_t * seen; /* A bit for each As, by object number. */
  uint32_t limit;
  Level * stack;
  size_t depth, stack_capacity;
  GPDF_Ref owner; /* The object being gone through. */
  bool xfa;        /* Seen while listing, and reported once. */
  bool postscript;
  gpdf_AssociateFn associate; /* Set when only `/AF` is looked at. */
  void * context;
} Walk;

static GPDF_Result enqueue(Walk * w, const GPDF_Object * value, As as) {
  GPDF_Ref ref;
  GPDF_Result result;

  /* A reference of another generation names nothing: it must not stand for
   * the one that does. */
  if (gpdf_object_reference(value, &ref) != GPDF_OK ||
      ref.number >= w->limit || w->seen[ref.number] & 1u << as ||
      gpdf_doc_named(w->doc, ref) == w->doc->slot_count) {
    return GPDF_OK;
  }
  w->seen[ref.number] |= (uint8_t)(1u << as);
  result = gpdf_grow(
      w->doc, &w->queue, &w->capacity, w->queued, sizeof *w->queue);
  if (result == GPDF_OK) {
    w->queue[w->queued].ref = ref;
    w->queue[w->queued++].as = as;
  }
  return result;
}

/* ---- Actions ----------------------------------------------------------- */

static GPDF_ActionKind kind_of(const GPDF_Object * type) {
  static const struct {
    const char * name;
    GPDF_ActionKind kind;
  } KINDS[] = {{"JavaScript", GPDF_ACTION_JAVASCRIPT},
      {"Launch", GPDF_ACTION_LAUNCH}, {"URI", GPDF_ACTION_URI},
      {"GoToR", GPDF_ACTION_REMOTE_GOTO},
      {"GoToE", GPDF_ACTION_EMBEDDED_GOTO},
      {"SubmitForm", GPDF_ACTION_SUBMIT_FORM},
      {"ImportData", GPDF_ACTION_IMPORT_DATA},
      {"Rendition", GPDF_ACTION_MEDIA},
      {"RichMediaExecute", GPDF_ACTION_MEDIA}, {"Movie", GPDF_ACTION_MEDIA},
      {"Sound", GPDF_ACTION_MEDIA}, {"GoTo", GPDF_ACTION_INTERNAL},
      {"Named", GPDF_ACTION_INTERNAL}, {"Hide", GPDF_ACTION_INTERNAL},
      {"ResetForm", GPDF_ACTION_INTERNAL},
      {"SetOCGState", GPDF_ACTION_INTERNAL},
      {"Thread", GPDF_ACTION_INTERNAL}, {"Trans", GPDF_ACTION_INTERNAL},
      {"GoTo3DView", GPDF_ACTION_INTERNAL}};
  for (size_t i = 0; i < sizeof KINDS / sizeof *KINDS; i++) {
    if (gpdf_name_is(type, KINDS[i].name)) {
      return KINDS[i].kind;
    }
  }
  return GPDF_ACTION_UNKNOWN;
}

static bool unwanted(uint32_t classes, GPDF_ActionKind kind) {
  switch (kind) {
  case GPDF_ACTION_JAVASCRIPT:
    return classes & GPDF_SANITIZE_SCRIPTS;
  case GPDF_ACTION_MEDIA:
    return classes & GPDF_SANITIZE_MEDIA;
  case GPDF_ACTION_INTERNAL:
    return false;
  default:
    return classes & GPDF_SANITIZE_ACTIONS;
  }
}

static GPDF_Result keep(
    GPDF_Doc * doc, const void * text, size_t length, const char ** out) {
  char * kept = gpdf_arena_alloc(doc->features->arena, length + 1);
  if (!kept) {
    return GPDF_ERR_OOM;
  }
  if (length) {
    memcpy(kept, text, length);
  }
  kept[length] = 0;
  *out = kept;
  return GPDF_OK;
}

/* The script, address or file an action states. */
static GPDF_Result target_of(
    GPDF_Doc * doc, const GPDF_Object * action, const char ** out) {
  static const char * const KEYS[] = {"JS", "URI", "F", "URL"};
  const GPDF_Object * value = NULL;
  size_t length = 0;
  GPDF_Result result = GPDF_OK;

  *out = NULL;
  for (size_t i = 0; result == GPDF_OK && i < 4 && !*out; i++) {
    result = gpdf_doc_entry_of(doc, action, KEYS[i], &value);
    if (result == GPDF_OK && TYPE(value) == GPDF_OBJECT_DICTIONARY) {
      const GPDF_Object * spec = value;
      result = gpdf_doc_entry_of(doc, spec, "UF", &value);
      if (result == GPDF_OK && TYPE(value) != GPDF_OBJECT_STRING) {
        result = gpdf_doc_entry_of(doc, spec, "F", &value);
      }
    }
    if (result == GPDF_OK && TYPE(value) == GPDF_OBJECT_STRING) {
      result = gpdf_doc_text(doc, value, out, &length);
    } else if (result == GPDF_OK && TYPE(value) == GPDF_OBJECT_STREAM) {
      GPDF_Decoded decoded = {0};
      result = gpdf_doc_stream_decode(doc, value, &decoded);
      if (result == GPDF_OK) {
        char * text = NULL;
        result = gpdf_text_decode(
            doc->allocator, decoded.data, decoded.length, &text, &length);
        if (result == GPDF_OK) {
          result = keep(doc, text, length, out);
          doc->allocator->free_fn(doc->allocator->ctx, text);
        }
      }
      gpdf_decoded_clear(&decoded, doc->allocator);
      if (result == GPDF_ERR_CORRUPT || result == GPDF_ERR_UNSUPPORTED) {
        result = GPDF_OK; /* A script that cannot be read is listed bare. */
      }
    }
  }
  return result;
}

static GPDF_Result record(Walk * w, const GPDF_Object * action,
    const GPDF_Object * type, GPDF_Trigger trigger, const uint8_t * event,
    size_t event_length) {
  GPDF_Doc * doc = w->doc;
  gpdf_Features * f = doc->features;
  GPDF_Action made = {0};
  const uint8_t * bytes = NULL;
  size_t length = 0;
  GPDF_Result result;

  made.kind = kind_of(type);
  made.trigger = trigger;
  made.owner = w->owner;
  (void)gpdf_object_name(type, &bytes, &length);
  result = keep(doc, bytes, length, &made.type);
  if (result == GPDF_OK && event) {
    result = keep(doc, event, event_length, &made.event);
  }
  if (result == GPDF_OK) {
    result = target_of(doc, action, &made.target);
  }
  if (result == GPDF_OK && f->action_count >= doc->limits.max_objects) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_ENTRIES, 0);
  }
  if (result == GPDF_OK) {
    result = gpdf_grow(doc, &f->actions, &f->action_capacity, f->action_count,
        sizeof *f->actions);
  }
  if (result == GPDF_OK) {
    f->actions[f->action_count++] = made;
  }
  return result;
}

/*
 * A value in a place an action goes.  `*drop` when it is one that is to go;
 * listing, it is noted.  What is no action is left to be read as anything is.
 */
static GPDF_Result act(Walk * w, const GPDF_Object * value,
    GPDF_Trigger trigger, const uint8_t * event, size_t event_length,
    bool * drop) {
  const GPDF_Object * action = NULL;
  const GPDF_Object * type = NULL;
  GPDF_Result result = gpdf_doc_reach(w->doc, value, &action);

  *drop = false;
  if (w->associate) {
    return GPDF_OK;
  }
  if (result != GPDF_OK || TYPE(action) != GPDF_OBJECT_DICTIONARY) {
    return result;
  }
  result = gpdf_doc_entry_of(w->doc, action, "S", &type);
  if (result != GPDF_OK || TYPE(type) != GPDF_OBJECT_NAME) {
    return result;
  }
  if (w->classes) {
    *drop = unwanted(w->classes, kind_of(type));
    return GPDF_OK;
  }
  return record(w, action, type, trigger, event, event_length);
}

/* ---- Containers -------------------------------------------------------- */

static bool key_is(const GPDF_Object * key, const char * name) {
  return gpdf_name_is(key, name);
}

/* Whether an entry of a dictionary goes whatever its value is. */
static bool drops_key(Walk * w, const GPDF_Object * dictionary,
    const GPDF_Object * key, const GPDF_Object * value) {
  uint32_t c = w->classes;

  if (c & GPDF_SANITIZE_METADATA &&
      (key_is(key, "Metadata") || key_is(key, "PieceInfo") ||
          key_is(key, "LastModified"))) {
    return true;
  }
  if (c & GPDF_SANITIZE_ATTACHMENTS &&
      (key_is(key, "EF") || key_is(key, "AF"))) {
    return true;
  }
  /* The script of an action that is not itself JavaScript. */
  if (c & GPDF_SANITIZE_SCRIPTS && key_is(key, "JS") &&
      gpdf_dictionary_find(dictionary, "S")) {
    return true;
  }
  if (c & GPDF_SANITIZE_EXTERNAL) {
    if (key_is(key, "OPI") || key_is(key, "Ref")) {
      /* `/Ref` of the structure tree is an array, of an XObject a
       * dictionary with the file. */
      const GPDF_Object * target = NULL;
      return !key_is(key, "Ref") ||
          (gpdf_doc_reach(w->doc, value, &target) == GPDF_OK &&
              gpdf_dictionary_find(target, "F"));
    }
    if (TYPE(dictionary) == GPDF_OBJECT_STREAM &&
        (key_is(key, "FFilter") || key_is(key, "FDecodeParms") ||
            (key_is(key, "F") && TYPE(value) != GPDF_OBJECT_INTEGER))) {
      return true;
    }
  }
  return false;
}

static bool drops_annotation(uint32_t classes, const GPDF_Object * type) {
  if (classes & GPDF_SANITIZE_ATTACHMENTS &&
      gpdf_name_is(type, "FileAttachment")) {
    return true;
  }
  return classes & GPDF_SANITIZE_MEDIA &&
      (gpdf_name_is(type, "Movie") || gpdf_name_is(type, "Sound") ||
          gpdf_name_is(type, "Screen") || gpdf_name_is(type, "3D") ||
          gpdf_name_is(type, "RichMedia"));
}

/* The entries of a dictionary or of a stream's. */
static const GPDF_Object * entries(const GPDF_Object * object) {
  return TYPE(object) == GPDF_OBJECT_STREAM ? gpdf_stream_dictionary(object)
                                            : object;
}

static size_t length_of(const GPDF_Object * container) {
  return TYPE(container) == GPDF_OBJECT_ARRAY
      ? gpdf_array_count(container)
      : gpdf_dictionary_count(entries(container));
}

static GPDF_Result push(Walk * w, const GPDF_Object * source, As as) {
  size_t count = length_of(source);
  Level level = {source, as, 0, 0, NULL, NULL, false};
  GPDF_Result result;

  if (w->depth > w->doc->limits.max_nesting) {
    return gpdf_doc_refuse(
        w->doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_NESTING, 0);
  }
  result = gpdf_grow(
      w->doc, &w->stack, &w->stack_capacity, w->depth, sizeof *w->stack);
  if (result != GPDF_OK) {
    return result;
  }
  level.keys = w->doc->allocator->malloc_fn(
      w->doc->allocator->ctx, (count + 1) * 2 * sizeof *level.keys);
  if (!level.keys) {
    return GPDF_ERR_OOM;
  }
  level.values = level.keys + count + 1;
  w->stack[w->depth++] = level;
  return GPDF_OK;
}

static bool is_container(const GPDF_Object * object) {
  return TYPE(object) == GPDF_OBJECT_ARRAY ||
      TYPE(object) == GPDF_OBJECT_DICTIONARY;
}

/* A value that stays: read later where it is a reference, now where not. */
static GPDF_Result follow(Walk * w, const GPDF_Object * value, As as) {
  if (TYPE(value) == GPDF_OBJECT_REFERENCE) {
    return enqueue(w, value, as);
  }
  return is_container(value) ? push(w, value, as) : GPDF_OK;
}

/*
 * The next entry or item of the container on top.  Where it is a direct
 * container, it is pushed, and the parent waits for it.
 */
static GPDF_Result step(Walk * w) {
  Level * top = &w->stack[w->depth - 1];
  size_t i = top->next++;
  const GPDF_Object * key = NULL;
  const GPDF_Object * value;
  GPDF_Result result = GPDF_OK;
  bool drop = false;
  As as = AS_PLAIN;

  if (TYPE(top->source) == GPDF_OBJECT_ARRAY) {
    value = gpdf_array_get(top->source, i);
    if (top->as == AS_ACTIONS) {
      result = act(w, value, GPDF_TRIGGER_NEXT, NULL, 0, &drop);
    } else if (top->as == AS_ANNOTS && w->classes) {
      const GPDF_Object * annotation = NULL;
      result = gpdf_doc_reach(w->doc, value, &annotation);
      drop = result == GPDF_OK &&
          drops_annotation(w->classes,
              gpdf_dictionary_find(annotation, "Subtype"));
    }
  } else {
    const uint8_t * bytes = NULL;
    size_t length = 0;
    key = gpdf_dictionary_key(entries(top->source), i);
    value = gpdf_dictionary_value(entries(top->source), i);
    (void)gpdf_object_name(key, &bytes, &length);
    if (w->associate && top->as != AS_EVENTS && key_is(key, "AF")) {
      const GPDF_Object * had = value;
      result = w->associate(w->doc, w->context, w->arena, w->owner,
          entries(top->source), &value, &drop);
      top->changed = top->changed || value != had;
    } else if (top->as == AS_EVENTS) {
      result = act(w, value, GPDF_TRIGGER_EVENT, bytes, length, &drop);
    } else if (drops_key(w, top->source, key, value)) {
      drop = true;
    } else if (key_is(key, "AA")) {
      as = AS_EVENTS;
    } else if (key_is(key, "Annots")) {
      as = AS_ANNOTS;
    } else if (key_is(key, "OpenAction")) {
      result = act(w, value, GPDF_TRIGGER_OPEN, NULL, 0, &drop);
    } else if (key_is(key, "A") || key_is(key, "PA")) {
      result = act(w, value, GPDF_TRIGGER_ACTIVATE, NULL, 0, &drop);
    } else if (key_is(key, "Next")) {
      const GPDF_Object * followed = NULL;
      result = gpdf_doc_reach(w->doc, value, &followed);
      if (result == GPDF_OK && TYPE(followed) == GPDF_OBJECT_ARRAY) {
        as = AS_ACTIONS;
      } else if (result == GPDF_OK) {
        /* An outline's next item has no `/S`, and is no action. */
        result = act(w, value, GPDF_TRIGGER_NEXT, NULL, 0, &drop);
      }
    }
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (key && !w->classes && !w->associate) {
    w->xfa = w->xfa || key_is(key, "XFA");
    w->postscript = w->postscript ||
        (TYPE(top->source) == GPDF_OBJECT_STREAM &&
            (key_is(key, "Subtype") || key_is(key, "Subtype2")) &&
            gpdf_name_is(value, "PS"));
  }
  if (drop) {
    top->changed = true;
    return GPDF_OK;
  }
  if (key) {
    top->keys[top->made] = key;
  }
  top->values[top->made++] = value;
  return follow(w, value, as);
}

/* The container on top is done: make what replaces it, if anything went. */
static GPDF_Result pop(Walk * w, const GPDF_Object ** replaced) {
  Level * top = &w->stack[w->depth - 1];
  const GPDF_Object * made = NULL;
  GPDF_Result result = GPDF_OK;

  if (top->changed && TYPE(top->source) == GPDF_OBJECT_ARRAY) {
    result =
        gpdf_object_new_array(w->arena, top->values, top->made, &made);
  } else if (top->changed) {
    result = gpdf_object_new_dictionary(
        w->arena, top->keys, top->values, top->made, &made);
    if (result == GPDF_OK && TYPE(top->source) == GPDF_OBJECT_STREAM) {
      const uint8_t * data = NULL;
      size_t length = 0;
      (void)gpdf_stream_data(top->source, &data, &length);
      result = gpdf_object_new_stream(w->arena, made, data, length, &made);
    }
  }
  w->doc->allocator->free_fn(w->doc->allocator->ctx, (void *)top->keys);
  w->depth--;
  *replaced = made;
  /* Put what changed where the parent has it: it was the last one kept. */
  if (result == GPDF_OK && made && w->depth) {
    Level * parent = &w->stack[w->depth - 1];
    parent->values[parent->made - 1] = made;
    parent->changed = true;
  }
  return result;
}

/* Go through a container, and replace it where something went. */
static GPDF_Result through(
    Walk * w, const GPDF_Object * object, GPDF_Ref ref, As as) {
  const GPDF_Object * replaced = NULL;
  GPDF_Result result = push(w, object, as);

  w->owner = ref;
  while (result == GPDF_OK && w->depth) {
    const Level * top = &w->stack[w->depth - 1];
    result = top->next < length_of(top->source) ? step(w) : pop(w, &replaced);
  }
  if (result == GPDF_OK && replaced) {
    result = gpdf_doc_set(w->doc, ref, replaced);
    gpdf_arena_destroy(w->arena);
    w->arena = NULL;
    if (result == GPDF_OK) {
      result = gpdf_arena_create(w->doc->allocator, &w->arena);
    }
  }
  return result;
}

/* Go through one object. */
static GPDF_Result visit(Walk * w, Queued at) {
  const GPDF_Object * object = NULL;
  GPDF_Result result = gpdf_doc_resolve(w->doc, at.ref, &object);

  if (result == GPDF_ERR_CORRUPT && !w->doc->strict) {
    return GPDF_OK; /* What cannot be read is written as null. */
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (TYPE(object) == GPDF_OBJECT_REFERENCE) {
    return enqueue(w, object, at.as);
  }
  return is_container(object) || TYPE(object) == GPDF_OBJECT_STREAM
      ? through(w, object, at.ref, at.as)
      : GPDF_OK;
}

static GPDF_Result walk(GPDF_Doc * doc, uint32_t classes,
    gpdf_AssociateFn associate, void * context, bool changes) {
  Walk w = {.doc = doc,
      .classes = classes,
      .associate = associate,
      .context = context};
  const GPDF_Object * root;
  GPDF_Ref ref = {0, 0};
  GPDF_Result result = GPDF_OK;

  /* Taking out needs a catalog that can be replaced; listing changes
   * nothing. */
  if (changes) {
    result = gpdf_catalog_ref(doc, &ref);
  }
  if (result != GPDF_OK) {
    return result;
  }
  w.limit = gpdf_doc_object_limit(doc);
  w.seen = doc->allocator->calloc_fn(
      doc->allocator->ctx, w.limit ? w.limit : 1, 1);
  result = w.seen ? gpdf_arena_create(doc->allocator, &w.arena)
                  : GPDF_ERR_OOM;
  root = gpdf_dictionary_find(doc->trailer, "Root");
  /* A catalog written in the trailer is owned by no object. */
  if (result == GPDF_OK) {
    result = TYPE(root) == GPDF_OBJECT_DICTIONARY
        ? through(&w, root, ref, AS_PLAIN)
        : enqueue(&w, root, AS_PLAIN);
  }
  for (size_t done = 0; result == GPDF_OK && done < w.queued; done++) {
    /* Nothing read is held from one object to the next. */
    if (changes &&
        gpdf_doc_cached_bytes(doc) > doc->limits.max_cache_bytes / 2) {
      result = gpdf_doc_trim(doc);
    }
    if (result == GPDF_OK) {
      result = visit(&w, w.queue[done]);
    }
  }
  while (w.depth) {
    doc->allocator->free_fn(
        doc->allocator->ctx, (void *)w.stack[--w.depth].keys);
  }
  if (result == GPDF_OK && w.xfa) {
    gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_XFA, 0);
  }
  if (result == GPDF_OK && w.postscript) {
    gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_POSTSCRIPT, 0);
  }
  doc->allocator->free_fn(doc->allocator->ctx, w.stack);
  doc->allocator->free_fn(doc->allocator->ctx, w.queue);
  doc->allocator->free_fn(doc->allocator->ctx, w.seen);
  gpdf_arena_destroy(w.arena);
  return result;
}

GPDF_Result gpdf_doc_walk_associates(
    GPDF_Doc * doc, gpdf_AssociateFn fn, void * context, bool changes) {
  return walk(doc, 0, fn, context, changes);
}

/* ---- Listing ----------------------------------------------------------- */

static GPDF_Result script(GPDF_Doc * doc, void * context,
    const GPDF_Object * key, const GPDF_Object * value) {
  Walk * w = context;
  const uint8_t * bytes = NULL;
  size_t length = 0;
  bool drop = false;
  (void)doc;

  (void)gpdf_object_string(key, &bytes, &length);
  return act(w, value, GPDF_TRIGGER_SCRIPT, bytes, length, &drop);
}

static GPDF_Result collect(GPDF_Doc * doc) {
  gpdf_Features * f = NULL;
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * names = NULL;
  const GPDF_Object * tree = NULL;
  Walk w = {.doc = doc};
  GPDF_Result result;

  {
    GPDF_Result open = gpdf_doc_check_open(doc);
    if (open != GPDF_OK) {
      return open;
    }
  }
  result = gpdf_doc_features(doc, &f);
  if (result != GPDF_OK || f->have_actions) {
    return result;
  }
  f->action_count = 0;
  (void)gpdf_object_reference(
      gpdf_dictionary_find(doc->trailer, "Root"), &w.owner);
  result = gpdf_doc_catalog(doc, &catalog);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "Names", &names);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, names, "JavaScript", &tree);
  }
  if (result == GPDF_OK && TYPE(tree) == GPDF_OBJECT_DICTIONARY) {
    result = gpdf_doc_tree(doc, tree, "Names", script, &w);
  }
  if (result == GPDF_OK) {
    result = walk(doc, 0, NULL, NULL, false);
  }
  if (result == GPDF_OK) {
    doc->features->have_actions = true;
  }
  return result;
}

GPDF_Result gpdf_doc_action_count(GPDF_Doc * doc, size_t * out) {
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = collect(doc);
  if (result == GPDF_OK) {
    *out = doc->features->action_count;
  }
  return result;
}

GPDF_Result gpdf_doc_action(GPDF_Doc * doc, size_t index, GPDF_Action * out) {
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = collect(doc);
  if (result == GPDF_OK && index >= doc->features->action_count) {
    result = GPDF_ERR_INVALID;
  }
  if (result == GPDF_OK) {
    *out = doc->features->actions[index];
  }
  return result;
}

/* ---- Sanitizing -------------------------------------------------------- */

/* What the catalog holds by name, which the walk has no key for. */
static GPDF_Result strip_catalog(GPDF_Doc * doc, uint32_t classes) {
  const char * keys[5];
  const GPDF_Object * values[5];
  size_t count = 0;
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * names = NULL;
  const GPDF_Object * form = NULL;
  const GPDF_Object * made = NULL;
  GPDF_Arena * arena = NULL;
  const char * gone[2];
  const GPDF_Object * none[2] = {NULL, NULL};
  size_t dropped = 0;
  GPDF_Result result = gpdf_arena_create(doc->allocator, &arena);

  if (result == GPDF_OK) {
    result = gpdf_doc_catalog(doc, &catalog);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "Names", &names);
  }
  if (classes & GPDF_SANITIZE_SCRIPTS &&
      gpdf_dictionary_find(names, "JavaScript")) {
    gone[dropped++] = "JavaScript";
  }
  if (classes & GPDF_SANITIZE_ATTACHMENTS &&
      gpdf_dictionary_find(names, "EmbeddedFiles")) {
    gone[dropped++] = "EmbeddedFiles";
  }
  if (result == GPDF_OK && dropped) {
    result = gpdf_dictionary_with(
        doc, arena, names, gone, none, dropped, &made);
    keys[count] = "Names";
    values[count++] = made;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "AcroForm", &form);
  }
  if (result == GPDF_OK &&
      classes & (GPDF_SANITIZE_SCRIPTS | GPDF_SANITIZE_XFA) &&
      gpdf_dictionary_find(form, "XFA")) {
    static const char * const XFA[1] = {"XFA"};
    result = gpdf_dictionary_with(doc, arena, form, XFA, none, 1, &made);
    keys[count] = "AcroForm";
    values[count++] = made;
    keys[count] = "NeedsRendering";
    values[count++] = NULL;
  }
  if (classes & GPDF_SANITIZE_ATTACHMENTS) {
    keys[count] = "Collection";
    values[count++] = NULL;
  }
  if (classes & GPDF_SANITIZE_ACTIONS) {
    keys[count] = "URI";
    values[count++] = NULL;
  }
  if (result == GPDF_OK && count) {
    result = gpdf_doc_edit_catalog(doc, arena, keys, values, count);
  }
  gpdf_arena_destroy(arena);
  return result;
}

GPDF_Result gpdf_doc_sanitize(GPDF_Doc * doc, uint32_t classes) {
  GPDF_Result result;

  if (!doc || !classes || classes > GPDF_SANITIZE_ALL) {
    return GPDF_ERR_INVALID;
  }
  {
    GPDF_Result open = gpdf_doc_check_open(doc);
    if (open != GPDF_OK) {
      return open;
    }
  }
  /* Before anything: what is half taken out must not be appended either. */
  doc->sanitized = true;
  result = strip_catalog(doc, classes);
  if (result == GPDF_OK && classes & GPDF_SANITIZE_METADATA &&
      gpdf_dictionary_find(doc->trailer, "Info")) {
    result = gpdf_doc_set_info(doc, NULL);
  }
  if (result == GPDF_OK) {
    result = walk(doc, classes, NULL, NULL, true);
  }
  return result;
}
