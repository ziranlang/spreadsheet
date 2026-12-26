#include "xlsx.h"

/* ECMA-376 part 1, 18.10. Pivot results are already materialized in the
 * worksheet. Axis entries index pivot items, which in turn index the cache's
 * shared values. Never infer a pivot or an item from cell captions. */
typedef struct {
  void *data;
  int count;
} List;

typedef struct {
  const char *name, *caption;
  List values, items;
} Field;

typedef struct {
  const char *name;
  int field;
} Measure;

typedef struct {
  int index;
  const char *caption;
  bool hidden;
} Item;

typedef struct {
  List indices;
  int measure;
  bool grand, subtotal, skip;
} Entry;

typedef struct {
  List fields, entries;
  int offset;
} Axis;

typedef struct Pivot {
  const struct Pivot *next;
  WorkbookArea area;
  List fields, measures;
  Axis rows, columns;
} Pivot;

static void *storage(Workbook *book, size_t bytes) {
  void *p = formula_allocate(&book->pivot_storage, bytes);
  if (!p) {
    book->failed = true;
  } else {
    memset(p, 0, bytes);
  }
  return p;
}

/* Ignore untrusted XML count hints. Grow only for elements actually read. */
static void *append(Workbook *book, List *list, size_t size) {
  unsigned n = list->count;
  if (!n || !(n & (n - 1))) {
    void *p = storage(book, (n ? 2 * n : 1) * size);
    if (!p) {
      return NULL;
    }
    if (n) {
      memcpy(p, list->data, n * size);
    }
    list->data = p;
  }
  list->count++;
  return (char *)list->data + n * size;
}

#define AT(list, type, i) (((type *)(list).data)[i])

static int index_of(XmlReader *xml, const char *name, int missing) {
  int64_t i = xml_integer(xml_get(xml, XML_NONE, name), missing);
  return i >= -2 && i <= INT32_MAX ? (int)i : -1;
}

static const char *label(Package *p, const char *name) {
  const char *s = xml_get(p->xml, XML_NONE, name);
  return s ? workbook_text(p->book, s, strlen(s)) : NULL;
}

static bool read_cache(Package *p, Pivot *table, const char *part) {
  XmlReader *xml = p->xml;
  if (!part || !package_open(p, part, xlsx_spaces) ||
      !xml_is(xml, MAIN, "pivotCacheDefinition")) {
    return false;
  }
  while (xml_child(xml, 1)) {
    if (!xml_is(xml, MAIN, "cacheFields")) {
      continue;
    }
    while (xml_child(xml, 2)) {
      if (!xml_is(xml, MAIN, "cacheField")) {
        continue;
      }
      Field *field = append(p->book, &table->fields, sizeof *field);
      if (!field) {
        return false;
      }
      field->name = label(p, "name");
      while (xml_child(xml, 3)) {
        if (!xml_is(xml, MAIN, "sharedItems")) {
          continue;
        }
        while (xml_child(xml, 4)) {
          Value *v = append(p->book, &field->values, sizeof *v);
          if (!v) {
            return false;
          }
          const char *s = xml_get(xml, XML_NONE, "v");
          if (!s) {
            continue;
          }
          if (xml_is(xml, MAIN, "n")) {
            v->kind = FORMULA_NUMBER;
            v->as.number = xml_number(s, NAN);
          } else if (xml_is(xml, MAIN, "b")) {
            v->kind = FORMULA_LOGICAL;
            v->as.logical = xml_true(s, false);
          } else if (xml_is(xml, MAIN, "s") || xml_is(xml, MAIN, "d")) {
            v->kind = FORMULA_TEXT;
            v->length = strlen(s);
            v->as.text = label(p, "v");
          }
        }
      }
    }
  }
  return !xml->problem && table->fields.count;
}

static bool read_fields(Package *p, Pivot *table) {
  XmlReader *xml = p->xml;
  int n = 0;
  while (xml_child(xml, 2)) {
    if (!xml_is(xml, MAIN, "pivotField")) {
      continue;
    }
    if (n >= table->fields.count) {
      return false;
    }
    Field *field = &AT(table->fields, Field, n++);
    field->caption = label(p, "name");
    while (xml_child(xml, 3)) {
      if (!xml_is(xml, MAIN, "items")) {
        continue;
      }
      while (xml_child(xml, 4)) {
        if (!xml_is(xml, MAIN, "item")) {
          continue;
        }
        Item *item = append(p->book, &field->items, sizeof *item);
        if (!item) {
          return false;
        }
        item->index = index_of(xml, "x", -1);
        item->caption = label(p, "n");
        item->hidden = xml_true(xml_get(xml, XML_NONE, "h"), false);
      }
    }
  }
  return true;
}

static bool add_index(Workbook *book, List *list, int value) {
  int *idx = append(book, list, sizeof *idx);
  if (!idx) {
    return false;
  }
  *idx = value;
  return true;
}

static bool read_axis(Package *p, Axis *axis, bool fields) {
  XmlReader *xml = p->xml;
  while (xml_child(xml, 2)) {
    if (fields) {
      if (xml_is(xml, MAIN, "field") &&
          !add_index(p->book, &axis->fields, index_of(xml, "x", -1))) {
        return false;
      }
      continue;
    }
    if (!xml_is(xml, MAIN, "i")) {
      continue;
    }
    Entry *entry = append(p->book, &axis->entries, sizeof *entry);
    if (!entry) {
      return false;
    }
    const char *type = xml_get(xml, XML_NONE, "t");
    entry->grand = type && !strcmp(type, "grand");
    entry->skip = type && !strcmp(type, "blank");
    entry->subtotal = type && strcmp(type, "data") && !entry->grand && !entry->skip;
    entry->measure = index_of(xml, "i", 0);
    int repeat = index_of(xml, "r", 0);
    if (repeat < 0 || (repeat && axis->entries.count < 2)) {
      return false;
    }
    if (repeat) {
      List prev = AT(axis->entries, Entry, axis->entries.count - 2).indices;
      if (repeat > prev.count) {
        return false;
      }
      for (int i = 0; i < repeat; i++) {
        if (!add_index(p->book, &entry->indices, AT(prev, int, i))) {
          return false;
        }
      }
    }
    while (xml_child(xml, 3)) {
      if (xml_is(xml, MAIN, "x") &&
          !add_index(p->book, &entry->indices, index_of(xml, "v", 0))) {
        return false;
      }
    }
  }
  return true;
}

static bool read_table(Package *p, Pivot *table, const char *part) {
  XmlReader *xml = p->xml;
  if (!package_open(p, part, xlsx_spaces) ||
      !xml_is(xml, MAIN, "pivotTableDefinition")) {
    return false;
  }
  bool located = false;
  while (xml_child(xml, 1)) {
    if (xml_is(xml, MAIN, "location")) {
      located = read_area(xml_get(xml, XML_NONE, "ref"), &table->area);
      table->rows.offset = index_of(xml, "firstDataRow", -1);
      table->columns.offset = index_of(xml, "firstDataCol", -1);
    } else if (xml_is(xml, MAIN, "pivotFields")) {
      if (!read_fields(p, table)) {
        return false;
      }
    } else if (xml_is(xml, MAIN, "dataFields")) {
      while (xml_child(xml, 2)) {
        if (!xml_is(xml, MAIN, "dataField")) {
          continue;
        }
        Measure *m = append(p->book, &table->measures, sizeof *m);
        if (!m) {
          return false;
        }
        m->name = label(p, "name");
        m->field = index_of(xml, "fld", -1);
        if (m->field < 0 || m->field >= table->fields.count) {
          return false;
        }
      }
    } else if (xml_is(xml, MAIN, "rowFields") || xml_is(xml, MAIN, "rowItems")) {
      if (!read_axis(p, &table->rows, xml_is(xml, MAIN, "rowFields"))) {
        return false;
      }
    } else if (xml_is(xml, MAIN, "colFields") || xml_is(xml, MAIN, "colItems")) {
      if (!read_axis(p, &table->columns, xml_is(xml, MAIN, "colFields"))) {
        return false;
      }
    }
  }
  return located && !xml->problem && table->measures.count && table->rows.offset >= 0 &&
         table->columns.offset >= 0;
}

void xlsx_read_pivots(Package *p, Sheet *sheet, const Relations *relations) {
  for (int i = 0; i < relations->count && !p->book->failed; i++) {
    const Relation *r = &relations->items[i];
    if (r->external || strcmp(r->type, "pivotTable")) {
      continue;
    }
    Relations links = {0};
    xlsx_relations(p, r->target, &links);
    const char *cache = xlsx_target(&links, "pivotCacheDefinition");
    free(links.items);
    Pivot *table = storage(p->book, sizeof *table);
    if (table && read_cache(p, table, cache) && read_table(p, table, r->target)) {
      table->next = sheet->pivots;
      sheet->pivots = table;
    }
  }
}

static bool matches(const char *name, const Value *v) {
  return name && v->kind == FORMULA_TEXT &&
         !formula_compare_text(name, strlen(name), v->as.text, v->length);
}

static bool field_name(const Field *f, const Value *v) {
  return matches(f->name, v) || matches(f->caption, v);
}

static bool item_matches(const Field *f, int index, const Value *v) {
  if (index < 0 || index >= f->items.count) {
    return false;
  }
  const Item *item = &AT(f->items, Item, index);
  if (item->hidden) {
    return false;
  }
  if (matches(item->caption, v)) {
    return true;
  }
  int k = item->index;
  if (k < 0 || k >= f->values.count) {
    return false;
  }
  const Value *cached = &AT(f->values, Value, k);
  return cached->kind == v->kind && !formula_compare(cached, v);
}

/* Omitted fields require a displayed total, never the first matching detail.
 * A field index of -2 represents the measures on a multi-value axis. */
static int position(const Pivot *p, const Axis *axis, int measure, const Value *pairs,
                    int count, int *used) {
  int requested = 0;
  bool values = false;
  for (int j = 0; j < axis->fields.count; j++) {
    int f = AT(axis->fields, int, j);
    if (f == -2) {
      values = true;
      continue;
    }
    if (f < 0 || f >= p->fields.count) {
      return -1;
    }
    for (int k = 0; k < count; k++) {
      if (field_name(&AT(p->fields, Field, f), pairs + 2 * k)) {
        requested++;
      }
    }
  }
  *used += requested;
  if (!axis->entries.count) {
    return axis->fields.count ? -1 : 0;
  }
  for (int i = 0; i < axis->entries.count; i++) {
    const Entry *e = &AT(axis->entries, Entry, i);
    if (e->skip || (values && e->measure != measure)) {
      continue;
    }
    if (e->grand) {
      if (!requested) {
        return i;
      }
      continue;
    }
    int selected = 0;
    bool fits = true;
    for (int j = 0; j < axis->fields.count && fits; j++) {
      int f = AT(axis->fields, int, j);
      if (f == -2) {
        continue;
      }
      const Field *field = &AT(p->fields, Field, f);
      int index = j < e->indices.count ? AT(e->indices, int, j) : -1;
      bool total = e->subtotal && (index < 0 || index >= field->items.count ||
                                   AT(field->items, Item, index).index < 0);
      int hits = 0;
      for (int k = 0; k < count; k++) {
        if (field_name(field, pairs + 2 * k)) {
          hits++;
          if (!item_matches(field, index, pairs + 2 * k + 1)) {
            fits = false;
          }
        }
      }
      if (hits != (total ? 0 : 1)) {
        fits = false;
      }
      selected += hits;
    }
    if (fits && selected == requested) {
      return i;
    }
  }
  return -1;
}

bool workbook_pivot(void *state, const FormulaArea *table, const Value *measure,
                    const Value *pairs, int count, int32_t *row, int32_t *column) {
  Workbook *book = state;
  if (table->sheet < 0 || table->sheet >= book->sheet_count) {
    return false;
  }
  const Pivot *chosen = NULL;
  for (const Pivot *p = book->sheets[table->sheet]->pivots; p; p = p->next) {
    const WorkbookArea *a = &p->area;
    if (table->top > a->bottom || table->bottom < a->top || table->left > a->right ||
        table->right < a->left) {
      continue;
    }
    /* Excel chooses the pivot created last when the range spans several. */
    chosen = p;
    break;
  }
  if (!chosen) {
    return false;
  }
  int wanted = -1;
  for (int i = 0; i < chosen->measures.count; i++) {
    const Measure *m = &AT(chosen->measures, Measure, i);
    if (matches(m->name, measure)) {
      wanted = i;
      break;
    }
    if (field_name(&AT(chosen->fields, Field, m->field), measure)) {
      wanted = wanted == -1 ? i : -2;
    }
  }
  if (wanted < 0) {
    return false;
  }
  int used = 0;
  int r = position(chosen, &chosen->rows, wanted, pairs, count, &used);
  int c = position(chosen, &chosen->columns, wanted, pairs, count, &used);
  const WorkbookArea *a = &chosen->area;
  if (used != count || r < 0 || c < 0 || chosen->rows.offset > a->bottom - a->top - r ||
      chosen->columns.offset > a->right - a->left - c) {
    return false;
  }
  *row = a->top + chosen->rows.offset + r;
  *column = a->left + chosen->columns.offset + c;
  return true;
}

/* A whole-table move keeps the cached layout. Cutting through the result
 * invalidates that table's field-to-cell mapping, including on sheet copies. */
void workbook_shift_pivots(Workbook *book, Sheet *sheet, const FormulaEdit *edit) {
  const Pivot *head = NULL;
  const Pivot **tail = &head;
  for (const Pivot *p = sheet->pivots; p; p = p->next) {
    WorkbookArea a = p->area;
    int32_t *start = edit->rows ? &a.top : &a.left,
            *end = edit->rows ? &a.bottom : &a.right;
    if (edit->start <= *end) {
      if (edit->start > *start ||
          (edit->count < 0 && edit->start - edit->count > *start)) {
        continue;
      }
      *start += edit->count;
      *end += edit->count;
      if (*end >= (edit->rows ? WORKBOOK_ROWS : WORKBOOK_COLUMNS)) {
        continue;
      }
    }
    Pivot *copy = storage(book, sizeof *copy);
    if (!copy) {
      return;
    }
    *copy = *p;
    copy->area = a;
    copy->next = NULL;
    *tail = copy;
    tail = &copy->next;
  }
  sheet->pivots = head;
}
