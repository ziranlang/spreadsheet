#include "../formula/dates.h"
#include "ods.h"
#include "pivots.h"

/* ECMA-376 part 1, 18.10. A saved layout describes which intersections to
 * refresh. The worksheet is authoritative after an edit. The original cache
 * parts stay intact for lossless export, including data we don't interpret. */
typedef struct {
  double value, mean;
  int count, error;
  bool present;
} Total;

static void accumulate(Total *t, Aggregate kind, const Value *v) {
  t->present = true;
  if (kind == COUNT) {
    t->count += v->kind != FORMULA_EMPTY;
    return;
  }
  if (v->kind == FORMULA_ERROR && kind != COUNT_NUMBERS && !t->error) {
    t->error = v->error;
  }
  if (v->kind != FORMULA_NUMBER) {
    return;
  }
  double x = v->as.number;
  t->count++;
  switch (kind) {
  case MINIMUM:
    t->value = t->count == 1 || x < t->value ? x : t->value;
    break;
  case MAXIMUM:
    t->value = t->count == 1 || x > t->value ? x : t->value;
    break;
  case PRODUCT:
    t->value = t->count == 1 ? x : x * t->value;
    break;
  case STD_DEV:
  case STD_DEV_P:
  case VARIANCE:
  case VARIANCE_P: {
    /* Welford's recurrence, avoiding subtraction of two squared sums. */
    double delta = x - t->mean;
    t->mean += delta / t->count;
    t->value += delta * (x - t->mean);
    break;
  }
  default:
    t->value += x;
  }
}

static Value result(const Total *t, Aggregate kind) {
  if (!t->present) {
    return empty_value();
  }
  if (t->error) {
    return error_value(t->error);
  }
  if (kind == COUNT || kind == COUNT_NUMBERS) {
    return number_value(t->count);
  }
  double value = t->value;
  if (kind == AVERAGE || kind >= STD_DEV) {
    int divisor = t->count - (kind == STD_DEV || kind == VARIANCE);
    if (divisor <= 0) {
      return error_value(FORMULA_ERROR_DIVIDE);
    }
    value /= divisor;
    if (kind == STD_DEV || kind == STD_DEV_P) {
      value = sqrt(value);
    }
  }
  return isfinite(value) ? number_value(value) : error_value(FORMULA_ERROR_NUMBER);
}

/* The item index is in pivotField order. Captions are display-only. */
static int item_for(const Field *field, Value value, bool from_1904) {
  if (field->months) {
    FormulaDate date;
    double serial = 0;
    if (value.kind == FORMULA_NUMBER) {
      serial = value.as.number;
    } else if (value.kind != FORMULA_TEXT ||
               !ods_read_date(value.as.text, from_1904, &serial)) {
      return -1;
    }
    if (!formula_date(serial, from_1904, &date)) {
      return -1;
    }
    value.kind = FORMULA_TEXT;
    value.as.text = formula_months[date.month - 1];
    value.length = 3;
  }
  for (int i = 0; i < field->items.count; i++) {
    int k = AT(field->items, Item, i).index;
    if (k < 0 || k >= field->values.count) {
      continue;
    }
    const Value *cached = &AT(field->values, Value, k);
    if (cached->kind == value.kind && !formula_compare(cached, &value)) {
      return i;
    }
  }
  return -1;
}

static int extent(const Axis *axis) {
  return axis->entries.count ? axis->entries.count : 1;
}

static bool accepts(const Pivot *p, const Axis *axis, const Entry *e,
                    const int *items) {
  if (e->skip || e->grand) {
    return e->grand;
  }
  for (int j = 0; j < axis->fields.count; j++) {
    int f = AT(axis->fields, int, j);
    if (f == -2) {
      continue;
    }
    const Field *field = &AT(p->fields, Field, f);
    int index = j < e->indices.count ? AT(e->indices, int, j) : -1;
    if (e->subtotal && (index < 0 || AT(field->items, Item, index).index < 0)) {
      continue;
    }
    if (items[f] != index) {
      return false;
    }
  }
  return true;
}

/* A newly introduced category may need a larger layout. Never silently add
 * it to just the displayed grand total or overwrite surrounding cells. */
static int positions(const Pivot *p, const Axis *axis, const int *items, int *places) {
  if (!axis->entries.count) {
    places[0] = 0;
    return 1;
  }
  int count = 0;
  bool detail = false;
  for (int i = 0; i < axis->entries.count; i++) {
    const Entry *e = &AT(axis->entries, Entry, i);
    if (accepts(p, axis, e, items)) {
      places[count++] = i;
      detail |= !e->subtotal && !e->grand;
    }
  }
  return detail || !axis->fields.count ? count : 0;
}

static const Measure *measure_at(const Pivot *p, int row, int column) {
  int index = p->rows.measures      ? AT(p->rows.entries, Entry, row).measure
              : p->columns.measures ? AT(p->columns.entries, Entry, column).measure
                                    : 0;
  return &AT(p->measures, Measure, index);
}

static bool skip(const Axis *axis, int i) {
  return axis->entries.count && AT(axis->entries, Entry, i).skip;
}

static bool collect(Workbook *book, const Pivot *p, int source, Total *totals,
                    Value *values, int *items, int *rows, int *columns) {
  const WorkbookArea *area = &p->source;
  for (int f = 0; f < p->fields.count; f++) {
    const char *name = AT(p->fields, Field, f).name;
    Value header = workbook_value(book, source, area->top, area->left + f);
    if (book->failed || header.kind != FORMULA_TEXT ||
        formula_compare_text(name, strlen(name), header.as.text, header.length)) {
      return false;
    }
  }
  Cursor cursor = workbook_cursor(&book->sheets[source]->cells, area);
  int last = area->top;
  while (workbook_next(&cursor)) {
    if (cursor.row == last) {
      continue;
    }
    last = cursor.row;
    bool excluded = false;
    for (int f = 0; f < p->fields.count; f++) {
      const Field *field = &AT(p->fields, Field, f);
      values[f] = workbook_value(book, source, last, area->left + f);
      if (book->failed) {
        return false;
      }
      if (!field->dimension && !field->page) {
        continue;
      }
      items[f] = item_for(field, values[f], book->from_1904);
      if (items[f] < 0) {
        return false;
      }
      excluded |=
          AT(field->items, Item, items[f]).hidden ||
          (field->page && field->selection >= 0 && field->selection != items[f]);
    }
    if (excluded) {
      continue;
    }
    int nr = positions(p, &p->rows, items, rows);
    int nc = positions(p, &p->columns, items, columns);
    if (!nr || !nc) {
      return false;
    }
    for (int r = 0; r < nr; r++) {
      for (int c = 0; c < nc; c++) {
        const Measure *m = measure_at(p, rows[r], columns[c]);
        Total *t = totals + rows[r] * extent(&p->columns) + columns[c];
        accumulate(t, m->subtotal, &values[m->field]);
      }
    }
  }
  return true;
}

static bool refresh(Workbook *book, const Pivot *p, int at, int source) {
  int height = extent(&p->rows), width = extent(&p->columns);
  if ((size_t)height > WORKBOOK_RESULTS / sizeof(Total) / width ||
      (source == at && workbook_areas_meet(&p->area, &p->source))) {
    return false;
  }
  int top = p->area.top + p->rows.offset, left = p->area.left + p->columns.offset;
  WorkbookArea output = {top, left, top + height - 1, left + width - 1};
  Cursor cursor = workbook_cursor(&book->sheets[at]->cells, &output);
  for (Cell *cell; (cell = workbook_next(&cursor));) {
    if (cell->formula || cell->part) {
      return false;
    }
  }
  Total *totals = workbook_obtain(book, (size_t)height * width * sizeof *totals);
  Value *values = workbook_obtain(book, p->fields.count * sizeof *values);
  int *indices =
      workbook_obtain(book, (p->fields.count + height + width) * sizeof *indices);
  bool good = !book->failed &&
              collect(book, p, source, totals, values, indices,
                      indices + p->fields.count, indices + p->fields.count + height);
  free(values);
  free(indices);
  /* Validate the whole source before touching any output. Use the ordinary
   * cell store so snapshots, dependents, styles and saves see the same data. */
  Sheet *sheet = good ? workbook_edit(book, at) : NULL;
  for (int r = 0; sheet && r < height && !book->failed; r++) {
    for (int c = 0; c < width && !book->failed; c++) {
      if (skip(&p->rows, r) || skip(&p->columns, c)) {
        continue;
      }
      Value v = result(totals + r * width + c, measure_at(p, r, c)->subtotal);
      Cell *old = workbook_find(&sheet->cells, top + r, left + c);
      if ((!old && v.kind == FORMULA_EMPTY) ||
          (old && v.kind == old->value.kind && v.error == old->value.error &&
           !formula_compare(&v, &old->value))) {
        continue;
      }
      Cell *cell =
          v.kind == FORMULA_EMPTY ? NULL : workbook_new_cell(book, &v, NULL, NULL);
      if (!book->failed &&
          workbook_store(book, &sheet->cells, top + r, left + c, cell)) {
        workbook_touch(book, at, top + r, left + c);
      }
    }
  }
  free(totals);
  return good && !book->failed;
}

static bool has_formula(const Sheet *sheet, const WorkbookArea *area, bool dirty) {
  Cursor cursor = workbook_cursor(&sheet->cells, area);
  for (Cell *cell; (cell = workbook_next(&cursor));) {
    if (cell->formula && (!dirty || cell->state == CELL_DIRTY)) {
      return true;
    }
  }
  return false;
}

/* Resolve sheet names only after all worksheets have been loaded. Most
 * sources contain no formulas and need no scan on unrelated edits. */
void workbook_start_pivots(Workbook *book) {
  for (int i = 0; i < book->sheet_count; i++) {
    for (const Pivot *p = book->sheets[i]->pivots; p; p = p->next) {
      if (p->partial || !p->sheet) {
        continue;
      }
      int source = workbook_find_sheet(book, p->sheet, strlen(p->sheet));
      if (source < 0) {
        workbook_follow_pivots(book, i, p->sheet, NULL, NULL);
        continue;
      }
      if (source == i && workbook_areas_meet(&p->area, &p->source)) {
        pivot_warning(book, book->sheets[i]);
        continue;
      }
      book->has_pivots = true;
      if (!book->pivot_formulas &&
          has_formula(book->sheets[source], &p->source, false)) {
        book->pivot_formulas = true;
      }
    }
  }
}

void workbook_refresh_pivots(Workbook *book, int32_t at, const WorkbookArea *area) {
  if (!book->has_pivots || book->failed) {
    return;
  }

  /* Identify all affected reports before evaluating shared source formulas. */
  typedef struct {
    const Pivot *table;
    int target, source;
  } Job;

  int32_t count = 0, room = 0;
  void *jobs = NULL;
  for (int i = 0; i < book->sheet_count && !book->failed; i++) {
    for (const Pivot *p = book->sheets[i]->pivots; p; p = p->next) {
      if (p->partial || !p->sheet) {
        continue;
      }
      int source = workbook_find_sheet(book, p->sheet, strlen(p->sheet));
      bool direct = source == at && workbook_areas_meet(area, &p->source);
      if (direct && !book->pivot_formulas &&
          has_formula(book->sheets[source], area, false)) {
        book->pivot_formulas = true;
      }
      if (source < 0 || direct ||
          (book->pivot_formulas &&
           has_formula(book->sheets[source], &p->source, true))) {
        if (!workbook_grow(book, &jobs, &room, count, sizeof(Job))) {
          break;
        }
        ((Job *)jobs)[count++] = (Job){p, i, source};
      }
    }
  }
  for (int i = 0; i < count && !book->failed; i++) {
    Job job = ((Job *)jobs)[i];
    if (job.source < 0 || !refresh(book, job.table, job.target, job.source)) {
      Sheet *sheet = book->failed ? NULL : workbook_edit(book, job.target);
      if (sheet) {
        pivot_warning(book, sheet);
      }
    }
  }
  free(jobs);
}
