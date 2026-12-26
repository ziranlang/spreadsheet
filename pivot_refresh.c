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

bool pivot_date(const char *text, bool from_1904, double *serial) {
  return ods_read_date(text, from_1904, serial);
}

static bool serial_value(Value v, bool from_1904, double *serial) {
  if (v.kind == FORMULA_NUMBER) {
    *serial = v.as.number;
    return isfinite(*serial);
  }
  return v.kind == FORMULA_TEXT && pivot_date(v.as.text, from_1904, serial);
}

/* ECMA-376 rangePr/groupItems. Use chronological dictionary positions,
 * including the optional pair of out-of-range buckets, independent of locale. */
static int group_index(const Pivot *p, const Field *f, Value value, bool epoch) {
  if (f->group == DISCRETE) {
    List shared = AT(p->fields, Field, f->base).shared;
    for (int i = 0; i < shared.count; i++) {
      const Value *v = &AT(shared, Value, i);
      if (value.kind == v->kind && !formula_compare(v, &value)) {
        return AT(f->mapping, int, i);
      }
    }
    return -1;
  }
  double x, index, size;
  if (f->group == RANGE) {
    if (value.kind != FORMULA_NUMBER) {
      return -1;
    }
    x = value.as.number;
    size = floor((f->end - f->start) / f->interval) + 1;
    index = floor((x - f->start) / f->interval);
  } else {
    FormulaDate d, first, last;
    if (!serial_value(value, epoch, &x) || !formula_date(x, epoch, &d) ||
        !formula_date(f->start, epoch, &first) || !formula_date(f->end, epoch, &last)) {
      return -1;
    }
    if (f->group == YEARS) {
      size = last.year - first.year + 1;
      index = d.year - first.year;
    } else if (f->group == DAYS) {
      size = floor((floor(f->end) - floor(f->start)) / f->interval) + 1;
      index = floor((floor(x) - floor(f->start)) / f->interval);
    } else if (f->group == MONTHS || f->group == QUARTERS) {
      int step = f->group == MONTHS ? 1 : 3;
      size = 12 / step;
      index = (d.month - 1) / step;
      if (f->values.count != size && f->values.count != size + 2) {
        int begin = (first.month - 1) / step;
        size = (last.year - first.year) * size + (last.month - 1) / step - begin + 1;
        index += (d.year - first.year) * (12 / step) - begin;
      }
    } else {
      bool carry;
      FormulaTime t = formula_time(x, 5, &carry);
      size = f->group == HOURS ? 24 : 60;
      index = f->group == HOURS     ? t.hour
              : f->group == MINUTES ? t.minute
                                    : floor(t.second);
    }
  }
  int n = f->values.count;
  bool edges = n == size + 2;
  if (!edges && n != size) {
    return -1;
  }
  if (x < f->start || x > f->end) {
    return edges ? (x < f->start ? 0 : n - 1) : -1;
  }
  return index >= 0 && index < size ? (int)index + edges : -1;
}

static int item_for(const Pivot *p, const Field *field, Value value, bool from_1904) {
  int group = field->group ? group_index(p, field, value, from_1904) : -1;
  for (int i = 0; i < field->items.count; i++) {
    int k = AT(field->items, Item, i).index;
    if (k < 0 || k >= field->values.count) {
      continue;
    }
    if (field->group) {
      if (k == group) {
        return i;
      }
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

static Aggregate function_at(const Pivot *p, int r, int c) {
  Aggregate row =
      p->rows.entries.count ? AT(p->rows.entries, Entry, r).function : UNKNOWN;
  Aggregate col =
      p->columns.entries.count ? AT(p->columns.entries, Entry, c).function : UNKNOWN;
  if (row != UNKNOWN && col != UNKNOWN && row != col) {
    return UNKNOWN;
  }
  return row != UNKNOWN ? row : col != UNKNOWN ? col : measure_at(p, r, c)->subtotal;
}

static bool skip(const Axis *axis, int i) {
  return axis->entries.count && AT(axis->entries, Entry, i).skip;
}

static bool compare_filter(Comparison op, int first, int second) {
  switch (op) {
  case EQUAL:
    return first == 0;
  case UNEQUAL:
    return first != 0;
  case LESS:
    return first < 0;
  case LESS_EQUAL:
    return first <= 0;
  case GREATER:
    return first > 0;
  case GREATER_EQUAL:
    return first >= 0;
  case BETWEEN:
    return first >= 0 && second <= 0;
  case OUTSIDE:
    return first < 0 || second > 0;
  default:
    return false;
  }
}

static bool numeric_filter(const PivotFilter *f, double x) {
  return compare_filter(f->comparison, (x > f->low) - (x < f->low),
                        (x > f->high) - (x < f->high));
}

static bool caption_filter(const PivotFilter *f, const char *text) {
  size_t n = strlen(text), m = strlen(f->first);
  Comparison op = f->comparison;
  if (op < BEGINS) {
    return compare_filter(
        op, formula_compare_text(text, n, f->first, m),
        f->second ? formula_compare_text(text, n, f->second, strlen(f->second)) : 0);
  }
  bool match = false;
  for (size_t i = 0; i + m <= n; i++) {
    if ((op == ENDS || op == NOT_ENDS) && i + m != n) {
      continue;
    }
    if (!formula_compare_text(text + i, m, f->first, m)) {
      match = true;
      break;
    }
    if (op == BEGINS || op == NOT_BEGINS) {
      break;
    }
  }
  return match != (op == NOT_BEGINS || op == NOT_ENDS || op == NOT_CONTAINS);
}

static int compare_totals(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}

/* ECMA-376 top10 and autoShow. Include ties at the limiting value and
 * recalculate the threshold from live measures, never the saved filterVal. */
static bool rank_items(Workbook *book, const Pivot *p, const PivotFilter *f,
                       Total *items, double *limit) {
  int count = AT(p->fields, Field, f->field).items.count;
  Aggregate kind = AT(p->measures, Measure, f->measure).subtotal;
  double *sorted = workbook_obtain(book, count * sizeof *sorted);
  if (!sorted) {
    return false;
  }
  int n = 0;
  for (int i = 0; i < count; i++) {
    Value v = result(items + i, kind);
    if (v.kind == FORMULA_NUMBER) {
      sorted[n++] = v.as.number;
    }
  }
  if (n) {
    qsort(sorted, n, sizeof *sorted, compare_totals);
    int rank = f->rank < n ? f->rank : n;
    *limit = sorted[f->bottom ? rank - 1 : n - rank];
  }
  free(sorted);
  return true;
}

static bool collect(Workbook *book, const Pivot *p, int source, Total *totals,
                    Value *values, int *items, int *rows, int *columns, Total *by_item,
                    bool summarizing, double limit) {
  const WorkbookArea *area = &p->source;
  for (int f = 0; f <= area->right - area->left; f++) {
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
      values[f] = field->derived ? values[field->base]
                                 : workbook_value(book, source, last, area->left + f);
      if (book->failed) {
        return false;
      }
      if (!field->dimension && !field->page) {
        continue;
      }
      items[f] = item_for(p, field, values[f], book->from_1904);
      if (items[f] < 0) {
        return false;
      }
      excluded |=
          AT(field->items, Item, items[f]).hidden ||
          (field->page && field->selection >= 0 && field->selection != items[f]);
    }
    /* ECMA-376 §18.10: value filters compare a measure aggregated for
     * the entire item after page and label restrictions, before output. */
    const PivotFilter *value_filter = NULL;
    for (int i = 0; !excluded && i < p->filters.count; i++) {
      const PivotFilter *f = &AT(p->filters, PivotFilter, i);
      if (f->measure >= 0) {
        value_filter = f;
      } else if (f->date) {
        double serial;
        if (!serial_value(values[f->field], book->from_1904, &serial)) {
          return false;
        }
        excluded = !numeric_filter(f, serial);
      } else {
        const Field *field = &AT(p->fields, Field, f->field);
        const Item *item = &AT(field->items, Item, items[f->field]);
        const Value *v = &AT(field->values, Value, item->index);
        if (!item->caption && v->kind != FORMULA_TEXT) {
          return false;
        }
        excluded = !caption_filter(f, item->caption ? item->caption : v->as.text);
      }
    }
    if (!excluded && value_filter) {
      const Measure *m = &AT(p->measures, Measure, value_filter->measure);
      Total *t = by_item + items[value_filter->field];
      if (summarizing) {
        accumulate(t, m->subtotal, &values[m->field]);
        continue;
      }
      Value v = result(t, m->subtotal);
      if (v.kind != FORMULA_NUMBER) {
        return false;
      }
      excluded = value_filter->rank ? (value_filter->bottom ? v.as.number > limit
                                                            : v.as.number < limit)
                                    : !numeric_filter(value_filter, v.as.number);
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
        accumulate(t, function_at(p, rows[r], columns[c]), &values[m->field]);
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
  for (int r = 0; r < height; r++) {
    for (int c = 0; c < width; c++) {
      if (function_at(p, r, c) == UNKNOWN) {
        return false;
      }
    }
  }
  Total *totals = workbook_obtain(book, (size_t)height * width * sizeof *totals);
  Value *values = workbook_obtain(book, p->fields.count * sizeof *values);
  int *indices =
      workbook_obtain(book, (p->fields.count + height + width) * sizeof *indices);
  Total *by_item = NULL;
  const PivotFilter *ranking = NULL;
  double limit = 0;
  for (int i = 0; i < p->filters.count; i++) {
    const PivotFilter *f = &AT(p->filters, PivotFilter, i);
    if (f->measure >= 0) {
      int count = AT(p->fields, Field, f->field).items.count;
      ranking = f->rank ? f : NULL;
      by_item = workbook_obtain(book, count * sizeof *by_item);
    }
  }
  bool good = !book->failed;
  for (int pass = by_item ? 0 : 1; good && pass <= 1; pass++) {
    good = collect(book, p, source, totals, values, indices, indices + p->fields.count,
                   indices + p->fields.count + height, by_item, pass == 0, limit);
    if (good && ranking && pass == 0) {
      good = rank_items(book, p, ranking, by_item, &limit);
    }
  }
  free(by_item);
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
      Value v = result(totals + r * width + c, function_at(p, r, c));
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
