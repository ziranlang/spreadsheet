#include "xlsx.h"

#include "pivots.h"

void *pivot_storage(Workbook *book, size_t bytes) {
  void *p = formula_allocate(&book->pivot_storage, bytes);
  if (!p) {
    book->failed = true;
  } else {
    memset(p, 0, bytes);
  }
  return p;
}

/* Ignore untrusted XML count hints. Grow only for elements actually read. */
void *pivot_append(Workbook *book, List *list, size_t size) {
  unsigned n = list->count;
  if (!n || !(n & (n - 1))) {
    void *p = pivot_storage(book, (n ? 2 * n : 1) * size);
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

static int index_of(XmlReader *xml, const char *name, int missing) {
  int64_t i = xml_integer(xml_get(xml, XML_NONE, name), missing);
  return i >= -2 && i <= INT32_MAX ? (int)i : -1;
}

static const char *label(Package *p, const char *name) {
  const char *s = xml_get(p->xml, XML_NONE, name);
  return s ? workbook_text(p->book, s, strlen(s)) : NULL;
}

static bool read_values(Package *p, Pivot *table, List *values) {
  XmlReader *xml = p->xml;
  int depth = xml->depth;
  while (xml_child(xml, depth)) {
    Value *v = pivot_append(p->book, values, sizeof *v);
    if (!v) {
      return false;
    }
    const char *s = xml_get(xml, XML_NONE, "v");
    if (!s) {
      table->partial |= !xml_is(xml, MAIN, "m");
      continue;
    }
    if (xml_is(xml, MAIN, "n")) {
      v->kind = FORMULA_NUMBER;
      v->as.number = xml_number(s, NAN);
      table->partial |= !isfinite(v->as.number);
    } else if (xml_is(xml, MAIN, "b")) {
      v->kind = FORMULA_LOGICAL;
      v->as.logical = xml_true(s, false);
    } else if (xml_is(xml, MAIN, "s") || xml_is(xml, MAIN, "d")) {
      v->kind = FORMULA_TEXT;
      v->length = strlen(s);
      v->as.text = label(p, "v");
    } else {
      /* An unsupported value must never compare equal to a blank source. */
      table->partial = true;
      v->kind = FORMULA_MISSING;
    }
  }
  return !xml->problem;
}

static bool add_index(Workbook *book, List *list, int value);

/* ECMA-376 §18.10 fieldGroup, rangePr and discretePr. Keep the base
 * dictionary separate: discrete indices refer to ungrouped shared items. */
static bool read_group(Package *p, Pivot *table, Field *field) {
  XmlReader *xml = p->xml;
  field->base = index_of(xml, "base", field->base);
  while (xml_child(xml, 4)) {
    if (xml_is(xml, MAIN, "rangePr")) {
      static const char *const names[] = {"range", "seconds", "minutes",  "hours",
                                          "days",  "months",  "quarters", "years"};
      const char *by = xml_get(xml, XML_NONE, "groupBy");
      table->partial |= field->group != UNGROUPED;
      for (int i = RANGE; i <= YEARS; i++) {
        if (!strcmp(by ? by : "range", names[i - RANGE])) {
          field->group = i;
        }
      }
      const char *step = xml_get(xml, XML_NONE, "groupInterval");
      field->interval = step ? xml_number(step, NAN) : 1;
      if (field->group == RANGE) {
        field->start = xml_number(xml_get(xml, XML_NONE, "startNum"), NAN);
        field->end = xml_number(xml_get(xml, XML_NONE, "endNum"), NAN);
      } else {
        const char *start = xml_get(xml, XML_NONE, "startDate");
        const char *end = xml_get(xml, XML_NONE, "endDate");
        table->partial |= !start || !end ||
                          !pivot_date(start, p->book->from_1904, &field->start) ||
                          !pivot_date(end, p->book->from_1904, &field->end) ||
                          (field->group != DAYS && field->interval != 1) ||
                          floor(field->interval) != field->interval;
      }
      table->partial |= !isfinite(field->start) || !isfinite(field->end) ||
                        field->start > field->end || !(field->interval > 0) ||
                        !isfinite(field->interval);
    } else if (xml_is(xml, MAIN, "discretePr")) {
      table->partial |= field->group != UNGROUPED;
      field->group = DISCRETE;
      while (xml_child(xml, 5)) {
        if (!xml_is(xml, MAIN, "x") ||
            !add_index(p->book, &field->mapping, index_of(xml, "v", 0))) {
          return false;
        }
      }
    } else if (xml_is(xml, MAIN, "groupItems") &&
               !read_values(p, table, &field->values)) {
      return false;
    }
  }
  table->partial |= !field->values.count || field->group == UNGROUPED;
  return !xml->problem;
}

static bool read_cache(Package *p, Pivot *table) {
  XmlReader *xml = p->xml;
  if (!xml_is(xml, MAIN, "pivotCacheDefinition")) {
    return false;
  }
  const char *id = xml_get(xml, OFFICE_RELATIONS, "id");
  table->records_id = id ? workbook_text(p->book, id, strlen(id)) : NULL;
  table->record_count = xml_integer(xml_get(xml, XML_NONE, "recordCount"), -1);
  if (!id && xml_true(xml_get(xml, XML_NONE, "saveData"), true) &&
      table->record_count != 0) {
    table->partial = true;
  }
  bool local = false;
  while (xml_child(xml, 1)) {
    if (xml_is(xml, MAIN, "cacheSource")) {
      const char *type = xml_get(xml, XML_NONE, "type");
      if (type && !strcmp(type, "worksheet") && xml_child(xml, 2) &&
          xml_is(xml, MAIN, "worksheetSource")) {
        table->sheet = label(p, "sheet");
        local = !xml_get(xml, OFFICE_RELATIONS, "id") && table->sheet &&
                *table->sheet &&
                read_area(xml_get(xml, XML_NONE, "ref"), &table->source);
      }
    }
    if (!xml_is(xml, MAIN, "cacheFields")) {
      continue;
    }
    while (xml_child(xml, 2)) {
      if (!xml_is(xml, MAIN, "cacheField")) {
        continue;
      }
      Field *field = pivot_append(p->book, &table->fields, sizeof *field);
      if (!field) {
        return false;
      }
      field->name = label(p, "name");
      table->partial |= !field->name || xml_get(xml, XML_NONE, "formula") != NULL;
      field->derived = !xml_true(xml_get(xml, XML_NONE, "databaseField"), true);
      field->base = table->fields.count - 1;
      while (xml_child(xml, 3)) {
        if (xml_is(xml, MAIN, "fieldGroup") && !read_group(p, table, field)) {
          return false;
        }
        if (xml_is(xml, MAIN, "sharedItems")) {
          field->statistics = xml_get(xml, XML_NONE, "minValue") ||
                              xml_get(xml, XML_NONE, "maxValue") ||
                              xml_get(xml, XML_NONE, "minDate") ||
                              xml_get(xml, XML_NONE, "maxDate") ||
                              xml_get(xml, XML_NONE, "containsInteger");
        }
        if (xml_is(xml, MAIN, "sharedItems") &&
            !read_values(p, table, &field->shared)) {
          return false;
        }
      }
      if (!field->group) {
        field->values = field->shared;
      }
    }
  }
  int width = table->source.right - table->source.left + 1;
  table->partial |= !local || width > table->fields.count;
  for (int i = 0; i < table->fields.count; i++) {
    Field *f = &AT(table->fields, Field, i);
    if (f->derived != (i >= width) || f->base < 0 || f->base >= width ||
        f->base >= table->fields.count || (!f->derived && f->base != i)) {
      table->partial = true;
    } else if (f->group == DISCRETE) {
      table->partial |=
          !f->mapping.count ||
          f->mapping.count != AT(table->fields, Field, f->base).shared.count;
      for (int j = 0; j < f->mapping.count; j++) {
        int k = AT(f->mapping, int, j);
        table->partial |= k < 0 || k >= f->values.count;
      }
    }
  }
  return !xml->problem && table->fields.count;
}

/* ECMA-376 ST_ItemType uses different tokens from ST_DataConsolidateFunction. */
static Aggregate item_function(const char *type) {
  static const char *const functions[] = {"sum",     "countA", "count",   "avg",
                                          "min",     "max",    "product", "stdDev",
                                          "stdDevP", "var",    "varP"};
  for (int i = SUM; i < UNKNOWN; i++) {
    if (!strcmp(type, functions[i])) {
      return i;
    }
  }
  return UNKNOWN;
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
    if (xml_true(xml_get(xml, XML_NONE, "autoShow"), false)) {
      PivotFilter *filter = pivot_append(p->book, &table->filters, sizeof *filter);
      if (!filter) {
        return false;
      }
      filter->field = n - 1;
      filter->measure = index_of(xml, "rankBy", -1);
      filter->rank = index_of(xml, "itemPageCount", 10);
      filter->bottom = !xml_true(xml_get(xml, XML_NONE, "topAutoShow"), true);
      table->partial |= filter->measure < 0 || filter->rank <= 0;
    }
    while (xml_child(xml, 3)) {
      if (!xml_is(xml, MAIN, "items")) {
        continue;
      }
      while (xml_child(xml, 4)) {
        if (!xml_is(xml, MAIN, "item")) {
          continue;
        }
        Item *item = pivot_append(p->book, &field->items, sizeof *item);
        if (!item) {
          return false;
        }
        item->index = index_of(xml, "x", -1);
        const char *type = xml_get(xml, XML_NONE, "t");
        if (type && item->index < 0 && strcmp(type, "default")) {
          Aggregate function = item_function(type);
          if (function == UNKNOWN) {
            table->partial |= strcmp(type, "blank") && strcmp(type, "grand");
          } else if (!add_index(p->book, &field->subtotals, function)) {
            return false;
          }
        }
        table->partial |= item->index >= field->values.count ||
                          xml_true(xml_get(xml, XML_NONE, "f"), false);
        item->caption = label(p, "n");
        item->hidden = xml_true(xml_get(xml, XML_NONE, "h"), false);
      }
    }
  }
  return true;
}

static bool add_index(Workbook *book, List *list, int value) {
  int *idx = pivot_append(book, list, sizeof *idx);
  if (!idx) {
    return false;
  }
  *idx = value;
  return true;
}

static bool read_axis(Package *p, Pivot *table, Axis *axis, bool fields) {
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
    Entry *entry = pivot_append(p->book, &axis->entries, sizeof *entry);
    if (!entry) {
      return false;
    }
    const char *type = xml_get(xml, XML_NONE, "t");
    entry->grand = type && !strcmp(type, "grand");
    entry->skip = type && !strcmp(type, "blank");
    entry->subtotal = type && strcmp(type, "data") && !entry->grand && !entry->skip;
    entry->function = UNKNOWN;
    if (entry->subtotal && strcmp(type, "default")) {
      entry->function = item_function(type);
      table->partial |= entry->function == UNKNOWN;
    }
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

/* Calc writes one default entry per custom subtotal, in the order of the
 * field's subtotal items. Only resolve a complete run for the same parent.
 * The sheet's translated captions and cached values are not identifiers. */
static bool resolve_subtotals(const Pivot *table, Axis *axis) {
  for (int i = 0; i < axis->entries.count; i++) {
    Entry *entry = &AT(axis->entries, Entry, i);
    int depth = entry->indices.count;
    if (!entry->subtotal || entry->function != UNKNOWN || !depth ||
        depth > axis->fields.count) {
      continue;
    }
    int f = AT(axis->fields, int, depth - 1);
    if (f == -2) {
      continue;
    }
    List functions = AT(table->fields, Field, f).subtotals;
    if (!functions.count) {
      continue;
    }
    int j = 0;
    for (; i + j < axis->entries.count; j++) {
      Entry *next = entry + j;
      if (!next->subtotal || next->function != UNKNOWN ||
          next->measure != entry->measure || next->indices.count != depth ||
          memcmp(next->indices.data, entry->indices.data, depth * sizeof(int))) {
        break;
      }
      if (j >= functions.count) {
        return false;
      }
      next->function = AT(functions, int, j);
    }
    if (j != functions.count) {
      return false;
    }
    i += j - 1;
  }
  return true;
}

/* Validate references against actual elements, never the XML count hints.
 * Keep incomplete XML available for export even when a lookup cannot use it. */
static bool complete_axis(Pivot *table, Axis *axis, int extent) {
  if (axis->offset < 0 || axis->offset >= extent ||
      axis->entries.count > extent - axis->offset ||
      (axis->fields.count && !axis->entries.count)) {
    return false;
  }
  for (int i = 0; i < axis->fields.count; i++) {
    int f = AT(axis->fields, int, i);
    if (f == -2) {
      axis->measures = true;
    } else if (f < 0 || f >= table->fields.count) {
      return false;
    } else {
      AT(table->fields, Field, f).dimension = true;
    }
  }
  for (int i = 0; i < axis->entries.count; i++) {
    const Entry *e = &AT(axis->entries, Entry, i);
    if (axis->measures && (e->measure < 0 || e->measure >= table->measures.count)) {
      return false;
    }
    for (int j = 0; !e->skip && !e->grand && j < axis->fields.count; j++) {
      int f = AT(axis->fields, int, j);
      if (f == -2) {
        continue;
      }
      const Field *field = &AT(table->fields, Field, f);
      int index = j < e->indices.count ? AT(e->indices, int, j) : -1;
      if (index < 0 || index >= field->items.count) {
        if (!e->subtotal || index >= 0) {
          return false;
        }
        continue;
      }
      int value = AT(field->items, Item, index).index;
      if ((!e->subtotal && value < 0) || value >= field->values.count) {
        return false;
      }
    }
  }
  return resolve_subtotals(table, axis);
}

/* ECMA-376 §18.10 filter, ST_PivotFilterType. Caption operands are
 * stringValue1/2. Numeric comparisons use the nested customFilter values. */
static bool read_filter(Package *p, Pivot *table) {
  XmlReader *xml = p->xml;
  const char *type = xml_get(xml, XML_NONE, "type");
  int field = index_of(xml, "fld", -1);
  if (!type || field < 0 || field >= table->fields.count ||
      xml_get(xml, XML_NONE, "iMeasureHier")) {
    return false;
  }
  PivotFilter *f = pivot_append(p->book, &table->filters, sizeof *f);
  if (!f) {
    return false;
  }
  f->field = field;
  f->measure = -1;
  if (!strcmp(type, "count") || !strcmp(type, "percent") || !strcmp(type, "sum")) {
    f->ranking = !strcmp(type, "sum")       ? RANK_SUM
                 : !strcmp(type, "percent") ? RANK_PERCENT
                                            : RANK_ITEMS;
    f->measure = index_of(xml, "iMeasureFld", -1);
    if (f->measure < 0 || !xml_child(xml, 3) || !xml_is(xml, MAIN, "autoFilter") ||
        !xml_child(xml, 4) || !xml_is(xml, MAIN, "filterColumn") ||
        !xml_child(xml, 5) || !xml_is(xml, MAIN, "top10")) {
      return false;
    }
    if (xml_true(xml_get(xml, XML_NONE, "percent"), false) &&
        f->ranking != RANK_PERCENT) {
      return false;
    }
    f->rank = xml_number(xml_get(xml, XML_NONE, "val"), NAN);
    f->bottom = !xml_true(xml_get(xml, XML_NONE, "top"), true);
    return isfinite(f->rank) && f->rank > 0 &&
           (f->ranking != RANK_PERCENT || f->rank <= 100) &&
           (f->ranking != RANK_ITEMS || floor(f->rank) == f->rank);
  }
  /* ST_PivotFilterType defines the period. dynamicFilter val/maxVal are
   * cached bounds and may describe a different day when reopened. */
  static const char *const periods[][3] = {
      {"yesterday", "today", "tomorrow"},
      {"lastWeek", "thisWeek", "nextWeek"},
      {"lastMonth", "thisMonth", "nextMonth"},
      {"lastQuarter", "thisQuarter", "nextQuarter"},
      {"lastYear", "thisYear", "nextYear"}};
  for (int period = REL_DAY; period <= REL_YEAR; period++) {
    for (int i = 0; i < 3; i++) {
      if (!strcmp(type, periods[period - REL_DAY][i])) {
        f->date = true;
        f->period = period;
        f->offset = i - 1;
        return true;
      }
    }
  }
  if (!strcmp(type, "yearToDate")) {
    f->date = true;
    f->period = YEAR_TO_DATE;
    return true;
  }
  if (*type == 'M' || *type == 'Q') {
    f->date = true;
    f->period = *type == 'M' ? IN_MONTH : IN_QUARTER;
    if (type[1] < '1' || type[1] > '9') {
      return false;
    }
    f->offset = type[1] - '0';
    if (type[2]) {
      if (type[1] != '1' || type[2] < '0' || type[2] > '2' || type[3]) {
        return false;
      }
      f->offset = 10 + type[2] - '0';
    }
    return f->period == IN_MONTH || f->offset <= 4;
  }
  if (!strncmp(type, "caption", 7)) {
    type += 7;
  } else if (!strncmp(type, "value", 5)) {
    type += 5;
    f->measure = index_of(xml, "iMeasureFld", -1);
    if (f->measure < 0 || f->measure >= table->measures.count) {
      return false;
    }
  } else if (!strncmp(type, "date", 4)) {
    f->date = true;
    type += 4;
    if (!strcmp(type, "OlderThan")) {
      type = "LessThan";
    } else if (!strcmp(type, "OlderThanOrEqual")) {
      type = "LessThanOrEqual";
    } else if (!strcmp(type, "NewerThan")) {
      type = "GreaterThan";
    } else if (!strcmp(type, "NewerThanOrEqual")) {
      type = "GreaterThanOrEqual";
    }
  } else {
    return false;
  }
  static const char *const names[] = {
      "Equal",       "NotEqual",           "LessThan", "LessThanOrEqual",
      "GreaterThan", "GreaterThanOrEqual", "Between",  "NotBetween",
      "BeginsWith",  "NotBeginsWith",      "EndsWith", "NotEndsWith",
      "Contains",    "NotContains"};
  int i = 0;
  while (i <= NOT_CONTAINS && strcmp(type, names[i])) {
    i++;
  }
  if (i > NOT_CONTAINS || ((f->date || f->measure >= 0) && i > OUTSIDE)) {
    return false;
  }
  f->comparison = i;
  bool pair = i == BETWEEN || i == OUTSIDE;
  f->first = label(p, "stringValue1");
  f->second = label(p, "stringValue2");
  if (f->measure < 0 && !f->date) {
    return f->first && (!pair || f->second);
  }
  int count = 0;
  while (xml_child(xml, 3)) {
    if (!xml_is(xml, MAIN, "autoFilter")) {
      return false;
    }
    while (xml_child(xml, 4)) {
      if (!xml_is(xml, MAIN, "filterColumn")) {
        return false;
      }
      while (xml_child(xml, 5)) {
        if (!xml_is(xml, MAIN, "customFilters")) {
          return false;
        }
        while (xml_child(xml, 6)) {
          if (!xml_is(xml, MAIN, "customFilter") || count >= 2) {
            return false;
          }
          const char *v = xml_get(xml, XML_NONE, "val");
          double *target = count++ ? &f->high : &f->low;
          *target = xml_number(v, NAN);
          if (!isfinite(*target) &&
              !(f->date && v && pivot_date(v, p->book->from_1904, target))) {
            return false;
          }
        }
      }
    }
  }
  return count == 1 + pair && (!pair || f->low <= f->high);
}

static bool read_table(Package *p, Pivot *table) {
  XmlReader *xml = p->xml;
  if (!xml_is(xml, MAIN, "pivotTableDefinition")) {
    return false;
  }
  table->name = label(p, "name");
  table->cache_id = xml_integer(xml_get(xml, XML_NONE, "cacheId"), -1);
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
    } else if (xml_is(xml, MAIN, "pageFields")) {
      while (xml_child(xml, 2)) {
        if (!xml_is(xml, MAIN, "pageField")) {
          continue;
        }
        int index = index_of(xml, "fld", -1);
        if (index < 0 || index >= table->fields.count) {
          return false;
        }
        Field *field = &AT(table->fields, Field, index);
        field->page = true;
        field->selection = index_of(xml, "item", -1);
        if (xml_get(xml, XML_NONE, "item") &&
            (field->selection < 0 || field->selection >= field->items.count)) {
          table->partial = true;
        }
      }
    } else if (xml_is(xml, MAIN, "filters")) {
      while (xml_child(xml, 2)) {
        table->partial |= !xml_is(xml, MAIN, "filter") || !read_filter(p, table);
      }
    } else if (xml_is(xml, MAIN, "dataFields")) {
      while (xml_child(xml, 2)) {
        if (!xml_is(xml, MAIN, "dataField")) {
          continue;
        }
        Measure *m = pivot_append(p->book, &table->measures, sizeof *m);
        if (!m) {
          return false;
        }
        m->name = label(p, "name");
        m->field = index_of(xml, "fld", -1);
        static const char *const types[] = {"sum",     "count", "countNums", "average",
                                            "min",     "max",   "product",   "stdDev",
                                            "stdDevp", "var",   "varp"};
        const char *type = xml_get(xml, XML_NONE, "subtotal");
        while (type && m->subtotal < UNKNOWN && strcmp(type, types[m->subtotal])) {
          m->subtotal++;
        }
        const char *show = xml_get(xml, XML_NONE, "showDataAs");
        table->partial |= (show && strcmp(show, "normal")) || m->subtotal == UNKNOWN;
        if (m->field < 0 || m->field >= table->fields.count ||
            AT(table->fields, Field, m->field).derived) {
          return false;
        }
      }
    } else if (xml_is(xml, MAIN, "rowFields") || xml_is(xml, MAIN, "rowItems")) {
      if (!read_axis(p, table, &table->rows, xml_is(xml, MAIN, "rowFields"))) {
        return false;
      }
    } else if (xml_is(xml, MAIN, "colFields") || xml_is(xml, MAIN, "colItems")) {
      if (!read_axis(p, table, &table->columns, xml_is(xml, MAIN, "colFields"))) {
        return false;
      }
    }
  }
  if (located &&
      (!complete_axis(table, &table->rows, table->area.bottom - table->area.top + 1) ||
       !complete_axis(table, &table->columns,
                      table->area.right - table->area.left + 1))) {
    table->partial = true;
  }
  for (int i = 0; i < table->filters.count; i++) {
    PivotFilter *filter = &AT(table->filters, PivotFilter, i);
    Field *field = &AT(table->fields, Field, filter->field);
    table->partial |= !field->dimension && !field->page;
    if (filter->measure >= 0) {
      table->partial |= filter->measure >= table->measures.count;
    }
  }
  table->partial |=
      (table->rows.measures && table->columns.measures) ||
      (table->measures.count > 1 && !table->rows.measures && !table->columns.measures);
  return located && !xml->problem && table->measures.count && table->rows.offset >= 0 &&
         table->columns.offset >= 0;
}

static bool read_records(XmlReader *xml, Pivot *table) {
  if (!xml_is(xml, MAIN, "pivotCacheRecords")) {
    return false;
  }
  int64_t expected = xml_integer(xml_get(xml, XML_NONE, "count"), -1);
  int64_t rows = 0;
  while (xml_child(xml, 1)) {
    if (xml_is(xml, MAIN, "r")) {
      rows++;
    }
  }
  table->partial |= (expected >= 0 && expected != rows) ||
                    (table->record_count >= 0 && table->record_count != rows);
  return !xml->problem;
}

/* Keep the original XML, including attributes and extensions not needed by
 * GETPIVOTDATA. Both readers use the same parser for the saved parts. */
static bool read_part(Package *p, Pivot *table, const char **part) {
  XmlReader *xml = p->xml;
  bool good = part == &table->cache        ? read_cache(p, table)
              : part == &table->definition ? read_table(p, table)
                                           : read_records(xml, table);
  if (!good || xml_next(xml) != XML_END || !loader_room(p->loader, xml->length)) {
    return false;
  }
  *part = workbook_text(p->book, (const char *)xml->bytes, xml->length);
  return *part != NULL;
}

static bool import_pivot(Package *p, Pivot *table, const char *path) {
  Relations links = {0};
  xlsx_relations(p, path, &links);
  const char *cache = xlsx_target(&links, "pivotCacheDefinition");
  table->partial = links.count != 1;
  free(links.items);
  if (!cache || !package_open(p, cache, xlsx_spaces) ||
      !read_part(p, table, &table->cache) || !package_open(p, path, xlsx_spaces) ||
      !read_part(p, table, &table->definition)) {
    return false;
  }
  table->cache_path = cache;
  Relations records = {0};
  xlsx_relations(p, cache, &records);
  if (records.count || table->records_id) {
    const Relation *link = xlsx_relation(&records, table->records_id);
    table->records_path = link ? link->target : NULL;
    if (!link || link->external || strcmp(link->type, "pivotCacheRecords") ||
        !package_open(p, link->target, xlsx_spaces) ||
        !read_part(p, table, &table->records) || records.count != 1) {
      table->partial = true;
    }
  }
  free(records.items);
  return true;
}

void pivot_warning(Workbook *book, Sheet *sheet) {
  sheet->incomplete_pivots = true;
  book->xlsx_omissions |= OMIT_PIVOT;
}

void xlsx_read_pivots(Package *p, Sheet *sheet, const Relations *relations) {
  for (int i = 0; i < relations->count && !p->book->failed; i++) {
    const Relation *r = &relations->items[i];
    if (strcmp(r->type, "pivotTable")) {
      continue;
    }
    Pivot *table = pivot_storage(p->book, sizeof *table);
    if (!r->external && table && import_pivot(p, table, r->target)) {
      table->next = sheet->pivots;
      sheet->pivots = table;
      if (!table->partial) {
        continue;
      }
    }
    pivot_warning(p->book, sheet);
  }
}

/* The Workbook extension belongs to the sheet, just like the immutable layout.
 * The current position is separate because edits can move the entire table.
 * Escape parts as text so neither embedded namespaces nor markup can leak out. */
void put_pivots(XmlText *out, const Sheet *sheet) {
  if (!sheet->pivots && !sheet->incomplete_pivots) {
    return;
  }
  xml_put(out, "<zp:pivots xmlns:zp=\"" PIVOT_NAMESPACE "\"");
  xml_put(out, sheet->incomplete_pivots ? " partial=\"1\">\n" : ">\n");
  for (const Pivot *t = sheet->pivots; t; t = t->next) {
    xml_put(out, "<zp:pivot ref=\"");
    put_area(out, &t->area);
    xml_put(out, "\"");
    if (t->partial) {
      xml_put_attribute(out, "partial", "1");
    }
    if (t->moved) {
      xml_put_attribute(out, "sheet", t->sheet ? t->sheet : "");
      xml_put(out, " source=\"");
      put_area(out, &t->source);
      xml_put(out, "\"");
    }
    xml_put(out, "><zp:cache>");
    xml_put_text(out, t->cache, strlen(t->cache));
    xml_put(out, "</zp:cache><zp:definition>");
    xml_put_text(out, t->definition, strlen(t->definition));
    xml_put(out, "</zp:definition>");
    if (t->records) {
      xml_put(out, "<zp:records>");
      xml_put_text(out, t->records, strlen(t->records));
      xml_put(out, "</zp:records>");
    }
    /* Keep the imported parts byte-for-byte. Only new dictionary members
     * and the final positions of inserted detail entries need recording. */
    for (int f = 0; f < t->fields.count; f++) {
      const Field *field = &AT(t->fields, Field, f);
      for (int j = 0; j < field->items.count; j++) {
        Item item = AT(field->items, Item, j);
        if (item.added) {
          xml_put(out, "<zp:item");
          xml_put_integer(out, "field", f);
          Value v = AT(field->values, Value, item.index);
          if (v.kind == FORMULA_NUMBER) {
            xml_put_number(out, "number", v.as.number);
          } else {
            xml_put_attribute(out, "text", v.as.text);
          }
          xml_put(out, "/>");
        }
      }
    }
    for (int col = 0; col < 2; col++) {
      const Axis *axis = col ? &t->columns : &t->rows;
      for (int i = 0; i < axis->entries.count; i++) {
        Entry e = AT(axis->entries, Entry, i);
        if (!e.added) {
          continue;
        }
        xml_put(out, col ? "<zp:column" : "<zp:row");
        xml_put_integer(out, "at", i);
        xml_put(out, ">");
        for (int j = 0; j < e.indices.count; j++) {
          xml_put(out, "<zp:x");
          xml_put_integer(out, "v", AT(e.indices, int, j));
          xml_put(out, "/>");
        }
        xml_put(out, col ? "</zp:column>" : "</zp:row>");
      }
    }
    xml_put(out, "</zp:pivot>\n");
  }
  xml_put(out, "</zp:pivots>\n");
}

static bool saved_pivot(Package *p, Pivot *t, XmlReader *outer) {
  WorkbookArea area;
  int depth = outer->depth;
  if (!read_area(xml_get(outer, XML_NONE, "ref"), &area)) {
    return false;
  }
  t->partial = xml_true(xml_get(outer, XML_NONE, "partial"), false);
  WorkbookArea source;
  const char *sheet = xml_get(outer, XML_NONE, "sheet");
  if (sheet) {
    if (!read_area(xml_get(outer, XML_NONE, "source"), &source)) {
      return false;
    }
    sheet = workbook_text(p->book, sheet, strlen(sheet));
  }
  while (xml_child(outer, depth)) {
    if (xml_is(outer, PIVOT_XML, "item")) {
      int f = index_of(outer, "field", -1);
      const char *text = xml_get(outer, XML_NONE, "text");
      const char *number = xml_get(outer, XML_NONE, "number");
      if (!t->definition || (!text == !number) || f < 0 || f >= t->fields.count) {
        return false;
      }
      Field *field = &AT(t->fields, Field, f);
      if (!field->dimension || field->group || field->page) {
        return false;
      }
      Value *v = pivot_append(p->book, &field->values, sizeof *v);
      Item *item = pivot_append(p->book, &field->items, sizeof *item);
      if (!v || !item) {
        return false;
      }
      if (number) {
        v->kind = FORMULA_NUMBER;
        v->as.number = xml_number(number, NAN);
        if (!isfinite(v->as.number)) {
          return false;
        }
      } else {
        v->kind = FORMULA_TEXT;
        v->length = strlen(text);
        v->as.text = workbook_text(p->book, text, v->length);
      }
      item->added = true;
      item->index = field->values.count - 1;
      continue;
    }
    bool col = xml_is(outer, PIVOT_XML, "column");
    if (col || xml_is(outer, PIVOT_XML, "row")) {
      Axis *axis = col ? &t->columns : &t->rows;
      int at = index_of(outer, "at", -1);
      if (!t->definition || t->partial || axis->measures || !axis->fields.count ||
          at < 0 || at > axis->entries.count) {
        return false;
      }
      Entry e = {.added = true, .function = UNKNOWN};
      while (xml_child(outer, depth + 1)) {
        int j = e.indices.count, x = index_of(outer, "v", -1);
        if (!xml_is(outer, PIVOT_XML, "x") || j >= axis->fields.count || x < 0) {
          return false;
        }
        Field *field = &AT(t->fields, Field, AT(axis->fields, int, j));
        if (x >= field->items.count || AT(field->items, Item, x).index < 0 ||
            AT(field->items, Item, x).index >= field->values.count ||
            !add_index(p->book, &e.indices, x)) {
          return false;
        }
      }
      int n = axis->entries.count;
      if (e.indices.count != axis->fields.count ||
          !pivot_append(p->book, &axis->entries, sizeof e)) {
        return false;
      }
      Entry *entries = axis->entries.data;
      memmove(entries + at + 1, entries + at, (n - at) * sizeof e);
      entries[at] = e;
      if (col) {
        t->area.right++;
      } else {
        t->area.bottom++;
      }
      continue;
    }
    const char **part = xml_is(outer, PIVOT_XML, "cache")        ? &t->cache
                        : xml_is(outer, PIVOT_XML, "definition") ? &t->definition
                        : xml_is(outer, PIVOT_XML, "records")    ? &t->records
                                                                 : NULL;
    size_t length;
    const char *text = xml_content(outer, &length);
    if (!part || *part || !text) {
      return false;
    }
    xml_start(p->xml, text, length, xlsx_spaces);
    bool valid = xml_next(p->xml) == XML_OPEN && read_part(p, t, part);
    xml_finish(p->xml);
    if (!valid) {
      return false;
    }
  }
  if (!t->cache || !t->definition ||
      area.bottom - area.top != t->area.bottom - t->area.top ||
      area.right - area.left != t->area.right - t->area.left) {
    return false;
  }
  t->area = area;
  if (sheet) {
    t->moved = true;
    t->partial |= !*sheet ||
                  source.right - source.left != t->source.right - t->source.left ||
                  source.bottom - source.top != t->source.bottom - t->source.top;
    t->source = source;
    t->sheet = sheet;
  }
  t->partial |= (t->records_id != NULL) != (t->records != NULL);
  return true;
}

void read_pivots(Loader *loader, Sheet *sheet, XmlReader *xml) {
  Workbook *book = loader->book;
  if (sheet->pivots) {
    pivot_warning(book, sheet);
    return;
  }
  sheet->incomplete_pivots |= xml_true(xml_get(xml, XML_NONE, "partial"), false);
  Package parts = {0};
  parts.loader = loader;
  parts.book = book;
  parts.xml = workbook_obtain(book, sizeof *parts.xml);
  int depth = xml->depth;
  /* Preserve newest-first lookup order even for a range spanning tables. */
  const Pivot **tail = &sheet->pivots;
  while (parts.xml && !book->failed && xml_child(xml, depth)) {
    Pivot *t = pivot_storage(book, sizeof *t);
    if (!t || !xml_is(xml, PIVOT_XML, "pivot") || !saved_pivot(&parts, t, xml)) {
      sheet->incomplete_pivots = true;
      continue;
    }
    sheet->incomplete_pivots |= t->partial;
    *tail = t;
    tail = &t->next;
  }
  if (sheet->incomplete_pivots) {
    book->xlsx_omissions |= OMIT_PIVOT;
  }
  free(parts.xml);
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
  return cached->kind == v->kind &&
         (cached->kind != FORMULA_NUMBER || isfinite(cached->as.number)) &&
         !formula_compare(cached, v);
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
  /* A report filter can identify a displayed result only when its single
   * selection matches. An all-items total cannot answer an individual item. */
  int used = 0;
  for (int i = 0; count && i < chosen->fields.count; i++) {
    const Field *field = &AT(chosen->fields, Field, i);
    if (!field->page) {
      continue;
    }
    bool seen = false;
    for (int k = 0; k < count; k++) {
      if (field_name(field, pairs + 2 * k)) {
        if (seen || !item_matches(field, field->selection, pairs + 2 * k + 1)) {
          return false;
        }
        seen = true;
        used++;
      }
    }
  }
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

/* Whole-table moves keep the layout. Never redirect a deleted source to a
 * newly created sheet with the same name. Undo states share the old list. */
static bool move_area(WorkbookArea *area, const FormulaEdit *edit) {
  int32_t *start = edit->rows ? &area->top : &area->left;
  int32_t *end = edit->rows ? &area->bottom : &area->right;
  if (edit->start > *end) {
    return true;
  }
  if (edit->start > *start || (edit->count < 0 && edit->start - edit->count > *start)) {
    return false;
  }
  *start += edit->count;
  *end += edit->count;
  return *end < (edit->rows ? WORKBOOK_ROWS : WORKBOOK_COLUMNS);
}

void workbook_follow_pivots(Workbook *book, int32_t at, const char *old,
                            const char *name, const FormulaEdit *edit) {
  Sheet *sheet = book->sheets[at];
  if (!sheet->pivots || book->failed) {
    return;
  }
  bool result = edit && same_text(old, sheet->name);
  bool change = result;
  for (const Pivot *p = sheet->pivots; p && !change; p = p->next) {
    change =
        p->sheet && !formula_compare_text(old, strlen(old), p->sheet, strlen(p->sheet));
  }
  if (!change || !(sheet = workbook_edit(book, at))) {
    return;
  }
  const Pivot *head = NULL;
  const Pivot **tail = &head;
  for (const Pivot *p = sheet->pivots; p; p = p->next) {
    bool source =
        p->sheet && !formula_compare_text(old, strlen(old), p->sheet, strlen(p->sheet));
    WorkbookArea area = p->area;
    if (result && !move_area(&area, edit)) {
      pivot_warning(book, sheet);
      continue;
    }
    Pivot *copy = pivot_storage(book, sizeof *copy);
    if (!copy) {
      return;
    }
    *copy = *p;
    copy->area = area;
    if (source) {
      copy->moved = true;
      copy->sheet = name;
      if (!name || (edit && !move_area(&copy->source, edit))) {
        pivot_warning(book, sheet);
        copy->partial = true;
        copy->sheet = NULL;
        copy->source = p->source;
      }
    }
    *tail = copy;
    tail = &copy->next;
  }
  *tail = NULL;
  sheet->pivots = head;
}

/* ECMA-376 §18.2 pivotCaches and §18.10 pivotTableDefinition. Both paths
 * must lead to the same cache. An unowned cache could also need updating. */
void xlsx_check_pivot_links(Package *package, const char *main,
                            const Relations *links) {
  Workbook *book = package->book;
  XmlReader *xml = package->xml;
  int expected = 0, found = 0;
  for (int i = 0; i < links->count; i++) {
    expected += !strcmp(links->items[i].type, "pivotCacheDefinition");
  }
  bool any = false;
  for (int i = 0; i < book->sheet_count; i++) {
    any |= book->sheets[i]->pivots != NULL;
  }
  if (!any && !expected) {
    return;
  }

  typedef struct {
    int64_t id;
    bool present, used;
  } CacheLink;

  CacheLink *cache = calloc(links->count, sizeof *cache);
  if (!cache || !package_open(package, main, xlsx_spaces)) {
    free(cache);
    book->xlsx_omissions |= OMIT_PIVOT;
    return;
  }
  while (xml_child(xml, 1)) {
    if (!xml_is(xml, MAIN, "pivotCaches")) {
      continue;
    }
    while (xml_child(xml, 2)) {
      int64_t id = xml_integer(xml_get(xml, XML_NONE, "cacheId"), -1);
      const Relation *r = xlsx_relation(links, xml_get(xml, OFFICE_RELATIONS, "id"));
      if (!xml_is(xml, MAIN, "pivotCache") || id < 0 || id > UINT32_MAX || !r ||
          r->external || strcmp(r->type, "pivotCacheDefinition") ||
          cache[r - links->items].present) {
        book->xlsx_omissions |= OMIT_PIVOT;
        free(cache);
        return;
      }
      cache[r - links->items] = (CacheLink){id, true, false};
      found++;
    }
  }
  if (!found || expected != found) {
    book->xlsx_omissions |= OMIT_PIVOT;
  }
  for (int i = 0; i < book->sheet_count; i++) {
    for (const Pivot *p = book->sheets[i]->pivots; p; p = p->next) {
      int matches = 0;
      for (int j = 0; j < links->count; j++) {
        if (!cache[j].present) {
          continue;
        }
        bool same = !strcmp(p->cache_path, links->items[j].target);
        if (same != (cache[j].id == p->cache_id)) {
          book->xlsx_omissions |= OMIT_PIVOT;
        }
        if (same) {
          matches++;
          cache[j].used = true;
        }
      }
      if (matches != 1) {
        book->xlsx_omissions |= OMIT_PIVOT;
      }
    }
  }
  for (int j = 0; j < links->count; j++) {
    if (cache[j].present && !cache[j].used) {
      book->xlsx_omissions |= OMIT_PIVOT;
    }
  }
  free(cache);
}
