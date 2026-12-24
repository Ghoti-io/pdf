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
 * Optional content (8.11).
 */

#include "shared.h"

#include "../object/internal.h"

#include <stdlib.h>
#include <string.h>

static bool name_is(const GPDF_Object * object, const char * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  return gpdf_object_name(object, &bytes, &length) == GPDF_OK &&
      length == strlen(name) && !memcmp(bytes, name, length);
}

/* The index of the group a reference names, or the count. */
static size_t find_layer(const gpdf_Features * f, const GPDF_Object * value) {
  GPDF_Ref ref;
  size_t low = 0;
  size_t high = f->layer_count;

  if (gpdf_object_reference(value, &ref) != GPDF_OK) {
    return f->layer_count;
  }
  while (low < high) {
    size_t middle = low + (high - low) / 2;
    if (f->layers[f->layer_order[middle]].ref.number < ref.number) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  if (low < f->layer_count &&
      f->layers[f->layer_order[low]].ref.number == ref.number &&
      f->layers[f->layer_order[low]].ref.generation == ref.generation) {
    return f->layer_order[low];
  }
  return f->layer_count;
}

#define LAYER_ON 1
#define LAYER_OFF 2

/* What a group's usage recommends for each event (8.11.4.4). */
static GPDF_Result recommendations(GPDF_Doc * doc, const GPDF_Object * object,
    struct gpdf_LayerStates * states) {
  static const char * const CATEGORY[] = {NULL, "View", "Print", "Export"};
  static const char * const STATE[] = {
      NULL, "ViewState", "PrintState", "ExportState"};
  const GPDF_Object * usage = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, object, "Usage", &usage);
  int event;

  for (event = GPDF_LAYER_VIEW;
      result == GPDF_OK && event < GPDF_LAYER_EVENT_COUNT; event++) {
    const GPDF_Object * category = NULL;
    const GPDF_Object * state = NULL;
    result = gpdf_doc_entry_of(doc, usage, CATEGORY[event], &category);
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(doc, category, STATE[event], &state);
    }
    if (result == GPDF_OK) {
      states->usage[event] = name_is(state, "ON") ? LAYER_ON
          : name_is(state, "OFF")                 ? LAYER_OFF
                                                  : 0;
    }
  }
  return result;
}

static GPDF_Result add_layer(
    GPDF_Doc * doc, gpdf_Features * f, const GPDF_Object * item) {
  const GPDF_Object * object = NULL;
  const GPDF_Object * value = NULL;
  struct gpdf_LayerStates states;
  GPDF_Layer layer;
  GPDF_Result result;
  size_t i;

  memset(&states, 0, sizeof states);
  memset(&layer, 0, sizeof layer);
  /* A group is an indirect object; anything else names no group. */
  if (gpdf_object_reference(item, &layer.ref) != GPDF_OK) {
    return GPDF_OK;
  }
  result = gpdf_doc_get(doc, item, &object);
  if (result != GPDF_OK ||
      gpdf_object_type(object) != GPDF_OBJECT_DICTIONARY) {
    return result;
  }
  layer.on = true;
  result = gpdf_doc_entry_of(doc, object, "Name", &value);
  if (result == GPDF_OK) {
    result = gpdf_doc_text(doc, value, &layer.name, &layer.name_length);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, object, "Intent", &value);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (gpdf_object_type(value) == GPDF_OBJECT_ARRAY) {
    for (i = 0; i < gpdf_array_count(value); i++) {
      const GPDF_Object * intent = NULL;
      result = gpdf_doc_item(doc, value, i, &intent);
      if (result != GPDF_OK) {
        return result;
      }
      layer.view = layer.view || name_is(intent, "View");
      layer.design = layer.design || name_is(intent, "Design");
    }
  } else {
    layer.view = gpdf_object_type(value) == GPDF_OBJECT_NULL ||
        name_is(value, "View");
    layer.design = name_is(value, "Design");
  }
  result = recommendations(doc, object, &states);
  if (result == GPDF_OK) {
    result = gpdf_grow(doc, &f->states, &f->state_capacity, f->layer_count,
        sizeof *f->states);
  }
  if (result == GPDF_OK) {
    result = gpdf_grow(doc, &f->layers, &f->layer_capacity, f->layer_count,
        sizeof *f->layers);
  }
  if (result == GPDF_OK) {
    f->states[f->layer_count] = states;
    f->layers[f->layer_count++] = layer;
  }
  return result;
}

static void set_for(gpdf_Features * f, GPDF_LayerEvent event) {
  size_t i;
  for (i = 0; i < f->layer_count; i++) {
    uint8_t wanted = f->states[i].usage[event];
    bool asked = (f->states[i].asked & (1u << event)) != 0;
    f->layers[i].on = wanted == LAYER_OFF
        ? false
        : (wanted == LAYER_ON && asked) || f->states[i].configured;
  }
}

typedef struct Order {
  uint32_t number;
  uint32_t index;
} Order;

static int compare_order(const void * a, const void * b) {
  const Order * x = a;
  const Order * y = b;
  return x->number < y->number ? -1 : x->number > y->number;
}

static GPDF_Result sort_layers(GPDF_Doc * doc, gpdf_Features * f) {
  Order * order;
  size_t i;

  doc->allocator->free_fn(doc->allocator->ctx, f->layer_order);
  f->layer_order = NULL;
  if (!f->layer_count) {
    return GPDF_OK;
  }
  order = doc->allocator->malloc_fn(
      doc->allocator->ctx, f->layer_count * sizeof *order);
  f->layer_order = doc->allocator->malloc_fn(
      doc->allocator->ctx, f->layer_count * sizeof *f->layer_order);
  if (!order || !f->layer_order) {
    doc->allocator->free_fn(doc->allocator->ctx, order);
    return GPDF_ERR_OOM;
  }
  for (i = 0; i < f->layer_count; i++) {
    order[i].number = f->layers[i].ref.number;
    order[i].index = (uint32_t)i;
  }
  qsort(order, f->layer_count, sizeof *order, compare_order);
  for (i = 0; i < f->layer_count; i++) {
    f->layer_order[i] = order[i].index;
  }
  doc->allocator->free_fn(doc->allocator->ctx, order);
  return GPDF_OK;
}

typedef enum { STATE_ON, STATE_OFF, STATE_LOCK } Change;

/* Apply one of the configuration's lists of groups. */
static GPDF_Result apply(GPDF_Doc * doc, gpdf_Features * f,
    const GPDF_Object * config, const char * key, Change change) {
  const GPDF_Object * list = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, config, key, &list);
  size_t i;

  for (i = 0; result == GPDF_OK && i < gpdf_array_count(list); i++) {
    size_t at = find_layer(f, gpdf_array_get(list, i));
    if (at == f->layer_count) {
      continue;
    }
    if (change == STATE_LOCK) {
      f->layers[at].locked = true;
    } else {
      f->layers[at].on = change == STATE_ON;
    }
  }
  return result;
}

/* The groups each `/AS` entry names, for the event it is for (8.11.4.4). */
static GPDF_Result automatic(
    GPDF_Doc * doc, gpdf_Features * f, const GPDF_Object * config) {
  static const char * const EVENT[] = {NULL, "View", "Print", "Export"};
  const GPDF_Object * list = NULL;
  GPDF_Result result = gpdf_doc_entry_of(doc, config, "AS", &list);
  size_t i, j;

  for (i = 0; result == GPDF_OK && i < gpdf_array_count(list); i++) {
    const GPDF_Object * entry = NULL;
    const GPDF_Object * event = NULL;
    const GPDF_Object * groups = NULL;
    int which;
    result = gpdf_doc_item(doc, list, i, &entry);
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(doc, entry, "Event", &event);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_entry_of(doc, entry, "OCGs", &groups);
    }
    for (which = GPDF_LAYER_VIEW; which < GPDF_LAYER_EVENT_COUNT; which++) {
      if (result != GPDF_OK || !name_is(event, EVENT[which])) {
        continue;
      }
      for (j = 0; j < gpdf_array_count(groups); j++) {
        size_t at = find_layer(f, gpdf_array_get(groups, j));
        if (at < f->layer_count) {
          f->states[at].asked |= (uint8_t)(1u << which);
        }
      }
    }
  }
  return result;
}

static GPDF_Result read_layers(GPDF_Doc * doc, gpdf_Features * f) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * properties = NULL;
  const GPDF_Object * groups = NULL;
  const GPDF_Object * config = NULL;
  const GPDF_Object * base = NULL;
  gpdf_Visited visited;
  GPDF_Result result;
  size_t i;

  result = gpdf_doc_catalog(doc, &catalog);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, catalog, "OCProperties", &properties);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, properties, "OCGs", &groups);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, properties, "D", &config);
  }
  if (result != GPDF_OK) {
    return result;
  }
  result = gpdf_visited_start(doc, &visited);
  for (i = 0; result == GPDF_OK && i < gpdf_array_count(groups); i++) {
    const GPDF_Object * item = gpdf_array_get(groups, i);
    if (!gpdf_visited(&visited, item)) {
      result = add_layer(doc, f, item);
    }
  }
  gpdf_visited_end(doc, &visited);
  if (result == GPDF_OK) {
    result = sort_layers(doc, f);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, config, "BaseState", &base);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (name_is(base, "OFF")) {
    for (i = 0; i < f->layer_count; i++) {
      f->layers[i].on = false;
    }
  }
  result = apply(doc, f, config, "ON", STATE_ON);
  if (result == GPDF_OK) {
    result = apply(doc, f, config, "OFF", STATE_OFF);
  }
  if (result == GPDF_OK) {
    result = apply(doc, f, config, "Locked", STATE_LOCK);
  }
  if (result == GPDF_OK) {
    result = automatic(doc, f, config);
  }
  if (result == GPDF_OK) {
    for (i = 0; i < f->layer_count; i++) {
      f->states[i].configured = f->layers[i].on;
    }
    set_for(f, GPDF_LAYER_VIEW);
  }
  return result;
}

static GPDF_Result layers(GPDF_Doc * doc, gpdf_Features ** out) {
  gpdf_Features * f = NULL;
  GPDF_Result result = gpdf_doc_features(doc, &f);

  if (result != GPDF_OK) {
    return result;
  }
  *out = f;
  if (doc->encrypted) {
    return gpdf_doc_refuse(
        doc, GPDF_ERR_UNSUPPORTED, GPDF_DIAG_ENCRYPTED, 0);
  }
  if (f->have_layers) {
    return GPDF_OK;
  }
  f->layer_count = 0;
  result = read_layers(doc, f);
  f->have_layers = result == GPDF_OK;
  if (result != GPDF_OK) {
    f->layer_count = 0;
  }
  return result;
}

GPDF_Result gpdf_doc_layer_count(GPDF_Doc * doc, size_t * out) {
  gpdf_Features * f = NULL;
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = layers(doc, &f);
  if (result == GPDF_OK) {
    *out = f->layer_count;
  }
  return result;
}

GPDF_Result gpdf_doc_layer(GPDF_Doc * doc, size_t index, GPDF_Layer * out) {
  gpdf_Features * f = NULL;
  GPDF_Result result;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  result = layers(doc, &f);
  if (result != GPDF_OK) {
    return result;
  }
  if (index >= f->layer_count) {
    return GPDF_ERR_INVALID;
  }
  *out = f->layers[index];
  return GPDF_OK;
}

GPDF_Result gpdf_doc_layers_apply(GPDF_Doc * doc, GPDF_LayerEvent event) {
  gpdf_Features * f = NULL;
  GPDF_Result result;
  if (!doc || (unsigned)event >= GPDF_LAYER_EVENT_COUNT) {
    return GPDF_ERR_INVALID;
  }
  result = layers(doc, &f);
  if (result == GPDF_OK) {
    set_for(f, event);
  }
  return result;
}

GPDF_Result gpdf_doc_layer_set(GPDF_Doc * doc, size_t index, bool on) {
  gpdf_Features * f = NULL;
  GPDF_Result result;
  if (!doc) {
    return GPDF_ERR_INVALID;
  }
  result = layers(doc, &f);
  if (result != GPDF_OK) {
    return result;
  }
  if (index >= f->layer_count) {
    return GPDF_ERR_INVALID;
  }
  f->layers[index].on = on;
  return GPDF_OK;
}

/* ---- Visibility -------------------------------------------------------- */

/* What a part of an expression comes to; NOTHING names no declared group. */
typedef enum { NOTHING, SHOWN, HIDDEN, MALFORMED } Value;

typedef enum { AND, OR, NOT } Operator;

typedef struct Frame {
  const GPDF_Object * array;
  size_t next;
  Operator op;
  Value value;
} Frame;

static Value combine(Operator op, Value so_far, Value next) {
  if (next == NOTHING) {
    return so_far;
  }
  if (op == NOT) {
    return next == SHOWN ? HIDDEN : SHOWN;
  }
  if (so_far == NOTHING) {
    return next;
  }
  if (op == AND) {
    return so_far == SHOWN && next == SHOWN ? SHOWN : HIDDEN;
  }
  return so_far == SHOWN || next == SHOWN ? SHOWN : HIDDEN;
}

/* A visibility expression (8.11.2.2), walked with a stack of its own. */
static GPDF_Result expression(GPDF_Doc * doc, const gpdf_Features * f,
    const GPDF_Object * root, Value * out) {
  Frame * stack = NULL;
  size_t capacity = 0;
  size_t depth = 0;
  size_t steps = 0;
  const GPDF_Object * array = root;
  Value value = MALFORMED;
  GPDF_Result result = GPDF_OK;

  while (result == GPDF_OK) {
    if (array) {
      const GPDF_Object * op = NULL;
      Frame frame = {array, 1, AND, NOTHING};
      result = gpdf_doc_item(doc, array, 0, &op);
      if (result != GPDF_OK) {
        break;
      }
      if (name_is(op, "Or")) {
        frame.op = OR;
      } else if (name_is(op, "Not")) {
        frame.op = NOT;
      } else if (!name_is(op, "And")) {
        value = MALFORMED;
        break;
      }
      if (frame.op == NOT && gpdf_array_count(array) != 2) {
        value = MALFORMED;
        break;
      }
      if (depth >= doc->limits.max_nesting) {
        result = gpdf_doc_refuse(
            doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_NESTING, 0);
        break;
      }
      result = gpdf_grow(
          doc, &stack, &capacity, depth, sizeof *stack);
      if (result != GPDF_OK) {
        break;
      }
      stack[depth++] = frame;
      array = NULL;
    }
    if (stack[depth - 1].next >= gpdf_array_count(stack[depth - 1].array)) {
      value = stack[--depth].value;
      if (!depth) {
        break;
      }
      stack[depth - 1].value =
          combine(stack[depth - 1].op, stack[depth - 1].value, value);
      continue;
    }
    /* One array may be referred to from many places. */
    if (++steps > doc->limits.max_array_items) {
      result = gpdf_doc_refuse(
          doc, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_ARRAY, 0);
      break;
    }
    {
      Frame * frame = &stack[depth - 1];
      const GPDF_Object * item = gpdf_array_get(frame->array, frame->next++);
      size_t at = find_layer(f, item);
      const GPDF_Object * object = NULL;
      if (at < f->layer_count) {
        frame->value = combine(
            frame->op, frame->value, f->layers[at].on ? SHOWN : HIDDEN);
        continue;
      }
      result = gpdf_doc_get(doc, item, &object);
      if (result == GPDF_OK &&
          gpdf_object_type(object) == GPDF_OBJECT_ARRAY) {
        array = object;
      }
    }
  }
  doc->allocator->free_fn(doc->allocator->ctx, stack);
  *out = value;
  return result;
}

GPDF_Result gpdf_doc_content_visible(
    GPDF_Doc * doc, const GPDF_Object * object, bool * visible) {
  gpdf_Features * f = NULL;
  const GPDF_Object * dictionary = NULL;
  const GPDF_Object * value = NULL;
  const GPDF_Object * members = NULL;
  const GPDF_Object * policy = NULL;
  GPDF_Result result;
  size_t at, i, count;
  size_t on = 0;
  size_t off = 0;

  if (!doc || !object || !visible) {
    return GPDF_ERR_INVALID;
  }
  result = layers(doc, &f);
  if (result != GPDF_OK) {
    return result;
  }
  at = find_layer(f, object);
  if (at < f->layer_count) {
    *visible = f->layers[at].on;
    return GPDF_OK;
  }
  result = gpdf_doc_get(doc, object, &dictionary);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, dictionary, "VE", &value);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (gpdf_object_type(value) == GPDF_OBJECT_ARRAY) {
    Value got = MALFORMED;
    result = expression(doc, f, value, &got);
    if (result != GPDF_OK) {
      return result;
    }
    if (got == SHOWN || got == HIDDEN) {
      *visible = got == SHOWN;
      return GPDF_OK;
    }
  }
  /* `OCGs` is one group or an array of them. */
  value = gpdf_dictionary_find(dictionary, "OCGs");
  if (find_layer(f, value) == f->layer_count) {
    result = gpdf_doc_entry_of(doc, dictionary, "OCGs", &members);
    if (result != GPDF_OK) {
      return result;
    }
  }
  count = members ? gpdf_array_count(members) : 1;
  for (i = 0; i < count; i++) {
    at = find_layer(f, members ? gpdf_array_get(members, i) : value);
    if (at < f->layer_count) {
      on += f->layers[at].on;
      off += !f->layers[at].on;
    }
  }
  result = gpdf_doc_entry_of(doc, dictionary, "P", &policy);
  if (result != GPDF_OK) {
    return result;
  }
  if (!on && !off) {
    *visible = true;
  } else if (name_is(policy, "AllOn")) {
    *visible = !off;
  } else if (name_is(policy, "AnyOff")) {
    *visible = off != 0;
  } else if (name_is(policy, "AllOff")) {
    *visible = !on;
  } else {
    *visible = on != 0;
  }
  return GPDF_OK;
}
