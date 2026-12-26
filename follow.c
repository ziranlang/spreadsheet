#include "files.h"

#include <stdio.h>

/* Elements of .gnumeric files that are kept as they are still name cells. Here they
 * follow when rows and columns come and go and when a sheet gets another name. */

typedef struct {
  Workbook *book;
  const FormulaEdit *edit;
  const char *old, *name;
  /* Whether references without a sheet mean the edited one. */
  bool local;
  /* References in the rules of cells count from A1. This is where the first cell with
     them stood and where it stands now. */
  bool rules;
  int32_t source_rows, source_columns;
  int32_t top, left, next_top, next_left;
  /* Whether the page breaks being read lie between rows. */
  bool break_rows;
  bool changed;
} Follower;

/* Where a row or column goes. One that is deleted gives its place to the next. */
static int32_t moved_place(const FormulaEdit *edit, int32_t place) {
  int32_t next = place + edit->count;
  return place < edit->start ? place : next < edit->start ? edit->start : next;
}

/* TEXT is a formula without its equals sign, as elements hold it. */
static bool follow_formula(Follower *follower, const char *text, size_t length,
                           XmlText *out) {
  Workbook *book = follower->book;
  FormulaMark mark = formula_mark(&book->arena);
  FormulaText source, placed, next, back;
  memset(&source, 0, sizeof source);
  source.arena = &book->arena;
  placed = next = back = source;
  formula_append(&source, "=", 1);
  formula_append(&source, text, length);
  FormulaTree *tree = source.failed ? NULL : formula_parse(source.text, source.length);
  if (tree && follower->rules) {
    formula_wrap(tree, follower->top, follower->left, follower->source_rows,
                 follower->source_columns, &placed);
    formula_tree_free(tree);
    tree = placed.failed ? NULL : formula_parse(placed.text, placed.length);
  }
  bool changed = false;
  if (tree && (follower->edit || follower->old)) {
    changed = follower->edit
                  ? formula_shift(tree, follower->edit, follower->local, &next)
                  : formula_rename_sheet(
                        tree, follower->old, strlen(follower->old), follower->name,
                        follower->name ? strlen(follower->name) : 0, &next);
  }
  if (tree && follower->rules) {
    if (changed) {
      formula_tree_free(tree);
      tree = next.failed ? NULL : formula_parse(next.text, next.length);
    }
    if (tree) {
      formula_wrap(tree, -follower->next_top, -follower->next_left, RULE_ROWS,
                   RULE_COLUMNS, &back);
      next = back;
      changed =
          next.length != source.length || memcmp(next.text, source.text, source.length);
    }
  }
  if (next.failed || placed.failed || source.failed) {
    book->failed = true;
    changed = false;
  }
  if (changed) {
    xml_put_bytes(out, next.text + 1, next.length - 1);
    follower->changed = true;
  }
  formula_tree_free(tree);
  formula_release(&book->arena, mark);
  return changed;
}

static bool follow_area(Follower *follower, const char *text, XmlText *out) {
  const FormulaEdit *edit = follower->edit;
  WorkbookArea area;
  if (!edit || !follower->local || !read_area(text, &area)) {
    return false;
  }
  int32_t *first = edit->rows ? &area.top : &area.left;
  int32_t *last = edit->rows ? &area.bottom : &area.right;
  int32_t start = moved_place(edit, *first), end = moved_place(edit, *last + 1) - 1;
  if (start == *first && end == *last) {
    return false;
  }
  *first = start;
  *last = end < start ? start : end;
  put_area(out, &area);
  follower->changed = true;
  return true;
}

static bool follow_break(Follower *follower, const char *text, XmlText *out) {
  const FormulaEdit *edit = follower->edit;
  int64_t place = xml_integer(text, -1);
  char digits[16];
  if (!edit || !follower->local || edit->rows != follower->break_rows || place < 0 ||
      place >= WORKBOOK_ROWS || moved_place(edit, (int32_t)place) == place) {
    return false;
  }
  snprintf(digits, sizeof digits, "%d", (int)moved_place(edit, (int32_t)place));
  xml_put(out, digits);
  follower->changed = true;
  return true;
}

static bool change_element(void *state, const XmlReader *xml, const char *attribute,
                           const char *value, size_t length, XmlText *out) {
  Follower *follower = state;
  if (!attribute) {
    if (value) {
      return length && follow_formula(follower, value, length, out);
    }
    if (xml_is(xml, XML_NONE, "dimension")) {
      const char *type = xml_get(xml, XML_NONE, "type");
      return type && !strncmp(type, "GnmGOData", 9);
    }
    return follower->rules && (xml_is(xml, GNUMERIC, "Expression0") ||
                               xml_is(xml, GNUMERIC, "Expression1"));
  }
  if (!strcmp(attribute, "count")) {
    follower->break_rows = xml_is(xml, GNUMERIC, "vPageBreaks");
    return false;
  }
  if (!strcmp(attribute, "Input") && length) {
    return follow_formula(follower, value, length, out);
  }
  if (!strcmp(attribute, "target") && xml_is(xml, GNUMERIC, "HyperLink")) {
    /* A link counts from the start of its sheet, not from the cell that has it. */
    const char *type = xml_get(xml, XML_NONE, "type");
    bool rules = follower->rules;
    follower->rules = false;
    bool changed = type && !strcmp(type, "GnmHLinkCurWB") && length &&
                   follow_formula(follower, value, length, out);
    follower->rules = rules;
    return changed;
  }
  if (!strcmp(attribute, "Area") && xml_is(xml, GNUMERIC, "Filter")) {
    return follow_area(follower, value, out);
  }
  return !strcmp(attribute, "pos") && xml_is(xml, GNUMERIC, "break") &&
         follow_break(follower, value, out);
}

/* The elements after the edit, or the same pointer when nothing changes. */
static const char *follow_elements(Follower *follower, const char *elements) {
  Workbook *book = follower->book;
  XmlText store = {NULL, 0, 0, false}, out = store;
  XmlReader *xml = workbook_obtain(book, sizeof *xml);
  if (!xml) {
    return elements;
  }
  follower->changed = false;
  gnumeric_open(xml, &store, elements);
  bool good = true;
  while (good && xml_child(xml, 1)) {
    good = xml_copy_changed(xml, &out, NULL, change_element, follower);
  }
  good = good && !xml->problem && !out.failed;
  xml_finish(xml);
  free(xml);
  const char *kept = follower->changed && good
                         ? workbook_text(book, out.text ? out.text : "", out.length)
                         : elements;
  xml_free(&store);
  xml_free(&out);
  return kept ? kept : elements;
}

/* Relative references in Gnumeric conditions are offsets from A1 modulo
 * the original sheet dimensions. Resolve them at the region origin before
 * storing offsets in the workbook's coordinate system. */
const char *workbook_rule_grid(Workbook *book, const char *rules, int32_t top,
                               int32_t left, int32_t rows, int32_t columns) {
  if (!rules || (rows == RULE_ROWS && columns == RULE_COLUMNS) ||
      !strstr(rules, "Expression")) {
    return rules;
  }
  Follower follower = {0};
  follower.book = book;
  follower.rules = true;
  follower.top = follower.next_top = top;
  follower.left = follower.next_left = left;
  follower.source_rows = rows;
  follower.source_columns = columns;
  return follow_elements(&follower, rules);
}

static bool any_of(const char *text, const char *first, const char *second) {
  return text && (strstr(text, first) || strstr(text, second));
}

/* -------------------------------------------------------------------- rules of cells
 */

typedef struct {
  WorkbookArea area;
  const char *rules;
} NewRules;

typedef struct {
  Follower follower;
  NewRules *items;
  int32_t count, room;
} RuleChanges;

/* Where a row or column was before the edit. Inserted ones took their looks from the
 * place before them. */
static int32_t place_before(const FormulaEdit *edit, int32_t place) {
  if (place < edit->start) {
    return place;
  }
  if (edit->count > 0 && place < edit->start + edit->count) {
    return edit->start ? edit->start - 1 : 0;
  }
  return place - edit->count;
}

static void meet_rules(void *state, const WorkbookArea *area,
                       const WorkbookLook *look) {
  RuleChanges *changes = state;
  Follower *follower = &changes->follower;
  Workbook *book = follower->book;
  const FormulaEdit *edit = follower->edit;
  if (!any_of(look->rules, "Expression", "GnmHLinkCurWB")) {
    return;
  }
  follower->top = follower->next_top = area->top;
  follower->left = follower->next_left = area->left;
  if (edit && follower->local) {
    int32_t *before = edit->rows ? &follower->top : &follower->left;
    *before = place_before(edit, *before);
    *(edit->rows ? &follower->next_top : &follower->next_left) =
        moved_place(edit, *before);
  }
  const char *rules = follow_elements(follower, look->rules);
  if (rules == look->rules) {
    return;
  }
  void *items = changes->items;
  bool room =
      workbook_grow(book, &items, &changes->room, changes->count, sizeof(NewRules));
  changes->items = items;
  if (room) {
    NewRules item = {*area, rules};
    changes->items[changes->count++] = item;
  }
}

static void follow_rules(Follower *follower, int32_t at) {
  Workbook *book = follower->book;
  RuleChanges changes;
  memset(&changes, 0, sizeof changes);
  changes.follower = *follower;
  changes.follower.rules = true;
  changes.follower.source_rows = RULE_ROWS;
  changes.follower.source_columns = RULE_COLUMNS;
  look_regions(book, book->sheets[at]->looks, WORKBOOK_ROWS, meet_rules, &changes);
  Sheet *sheet = changes.count && !book->failed ? workbook_edit(book, at) : NULL;
  for (int32_t i = 0; sheet && i < changes.count && !book->failed; i++) {
    workbook_change_looks(book, &sheet->looks, &changes.items[i].area, look_with_rules,
                          changes.items[i].rules);
  }
  free(changes.items);
}

/* ------------------------------------------------------------------------ everything
 */

static void follow_objects(Follower *follower, int32_t at) {
  Workbook *book = follower->book;
  const Objects *old = book->sheets[at]->objects;
  WorkbookObject *items = NULL;
  for (int32_t i = 0; old && i < old->count && !book->failed; i++) {
    WorkbookObject object = old->items[i];
    if (any_of(object.element, "GnmGOData", "Input=")) {
      object.element = follow_elements(follower, object.element);
    }
    if (object.source && *object.source) {
      XmlText text = {NULL, 0, 0, false};
      if (follow_formula(follower, object.source, strlen(object.source), &text)) {
        const char *kept = workbook_text(book, text.text, text.length);
        object.source = kept ? kept : object.source;
      }
      xml_free(&text);
    }
    if (object.element == old->items[i].element &&
        object.source == old->items[i].source) {
      continue;
    }
    if (!items) {
      items = workbook_obtain(book, (size_t)old->count * sizeof *items);
      if (!items) {
        return;
      }
      memcpy(items, old->items, (size_t)old->count * sizeof *items);
    }
    items[i] = object;
  }
  Sheet *sheet = items ? workbook_edit(book, at) : NULL;
  if (sheet) {
    workbook_give_objects(book, sheet, items, sheet->objects->count);
  } else {
    free(items);
  }
}

bool workbook_follow(Workbook *book, int32_t at, const FormulaEdit *edit,
                     const char *old, const char *name) {
  for (int32_t i = 0; i < book->sheet_count && !book->failed; i++) {
    /* A duplicate rewrites self-references on the new sheet only. */
    if (!edit && at >= 0 && i != at) continue;
    Follower follower;
    memset(&follower, 0, sizeof follower);
    follower.book = book;
    follower.edit = edit;
    follower.old = old;
    follower.name = name;
    follower.local = i == at;
    follow_rules(&follower, i);
    follow_objects(&follower, i);
    const char *before = book->sheets[i]->before, *after = book->sheets[i]->after;
    if (follower.local && any_of(before, "PageBreaks", "<gnm:Filter ")) {
      before = follow_elements(&follower, before);
    }
    if (follower.local && any_of(after, "PageBreaks", "<gnm:Filter ")) {
      after = follow_elements(&follower, after);
    }
    if (before != book->sheets[i]->before || after != book->sheets[i]->after) {
      Sheet *sheet = workbook_edit(book, i);
      if (sheet) {
        sheet->before = before;
        sheet->after = after;
      }
    }
  }
  return !book->failed;
}
