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

/* Keep display order and the first matching item even when multiple cache
 * entries have the same label. Empty cells and zero are distinct keys. */
typedef struct {
  const Value *value;
  int item;
} ItemKey;

typedef struct {
  ItemKey *keys;
  int count, indexed;
} ItemIndex;

static int compare_values(const Value *a, const Value *b) {
  if (a->kind != b->kind) {
    return a->kind < b->kind ? -1 : 1;
  }
  return formula_compare(a, b);
}

static int compare_keys(const void *left, const void *right) {
  const ItemKey *a = left, *b = right;
  int order = compare_values(a->value, b->value);
  return order ? order : a->item - b->item;
}

static void index_items(Workbook *book, const Field *field, ItemIndex *index) {
  if (field->group || (!field->dimension && !field->page) || field->items.count < 16) {
    return;
  }
  index->keys = workbook_obtain(book, field->items.count * sizeof *index->keys);
  if (!index->keys) {
    return;
  }
  for (int i = 0; i < field->items.count; i++) {
    int k = AT(field->items, Item, i).index;
    if (k >= 0 && k < field->values.count) {
      const Value *v = &AT(field->values, Value, k);
      if (v->kind > FORMULA_LOGICAL ||
          (v->kind == FORMULA_NUMBER && !isfinite(v->as.number))) {
        index->count = 0;
        return;
      }
      index->keys[index->count++] = (ItemKey){v, i};
    }
  }
  qsort(index->keys, index->count, sizeof *index->keys, compare_keys);
  index->indexed = field->items.count;
}

static int item_for(const Pivot *p, const Field *field, const ItemIndex *index,
                    Value value, bool from_1904) {
  int first = 0, end = index->count;
  while (first < end) {
    int mid = first + (end - first) / 2;
    if (compare_values(index->keys[mid].value, &value) < 0) {
      first = mid + 1;
    } else {
      end = mid;
    }
  }
  if (first < index->count && !compare_values(index->keys[first].value, &value)) {
    return index->keys[first].item;
  }
  /* Expansion appends items during this pass. Only the original prefix was indexed. */
  int group = field->group ? group_index(p, field, value, from_1904) : -1;
  for (int i = index->indexed; i < field->items.count; i++) {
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

static inline bool accepts(const Pivot *p, const Axis *axis, const Entry *e,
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

/* A detail is keyed by its item sequence, a subtotal by the fixed prefix
 * before its first wildcard, and a grand total by the empty prefix. Buckets
 * and links share one allocation, with one-based links so zero ends a chain. */
typedef struct {
  int head, next, depth;
} AxisSlot;

static uint32_t append_item(uint32_t key, int item) {
  return key * 16777619u + (uint32_t)item + 1;
}

static AxisSlot *index_axis(Workbook *book, const Pivot *p, const Axis *axis) {
  int n = axis->entries.count;
  if (!axis->fields.count || n < 8) {
    return NULL;
  }
  AxisSlot *slots = workbook_obtain(book, n * sizeof *slots);
  if (!slots) {
    return NULL;
  }
  for (int i = n - 1; i >= 0; i--) {
    const Entry *e = &AT(axis->entries, Entry, i);
    if (e->skip && !e->grand) {
      continue;
    }
    uint32_t key = 0;
    for (int j = 0; !e->grand && j < axis->fields.count; j++) {
      int f = AT(axis->fields, int, j);
      if (f == -2) {
        continue;
      }
      int k = j < e->indices.count ? AT(e->indices, int, j) : -1;
      const Field *field = &AT(p->fields, Field, f);
      if (k < 0 || (e->subtotal && AT(field->items, Item, k).index < 0)) {
        break;
      }
      key = append_item(key, k);
      slots[i].depth++;
    }
    AxisSlot *bucket = &slots[key % n];
    slots[i].next = bucket->head;
    bucket->head = i + 1;
  }
  return slots;
}

static int indexed_positions(const Pivot *p, const Axis *axis, const AxisSlot *slots,
                             const int *items, int *places) {
  int count = 0, depth = 0;
  bool detail = false;
  uint32_t key = 0;
  for (int j = -1; j < axis->fields.count; j++) {
    if (j >= 0) {
      int f = AT(axis->fields, int, j);
      if (f == -2) {
        continue;
      }
      key = append_item(key, items[f]);
      depth++;
    }
    /* A collision at another depth must never count a subtotal twice. */
    for (int at = slots[key % axis->entries.count].head; at; at = slots[at - 1].next) {
      const Entry *e = &AT(axis->entries, Entry, at - 1);
      if (slots[at - 1].depth == depth && accepts(p, axis, e, items)) {
        places[count++] = at - 1;
        detail |= !e->subtotal && !e->grand;
      }
    }
  }
  return detail ? count : 0;
}

/* A newly introduced category may need a larger layout. Never silently add
 * it to just the displayed grand total or overwrite surrounding cells. */
static int positions(const Pivot *p, const Axis *axis, const AxisSlot *slots,
                     const int *items, int *places) {
  /* A layout insertion shifts entry positions. The next pass rebuilds the index. */
  if (places && slots) {
    return indexed_positions(p, axis, slots, items, places);
  }
  if (!axis->entries.count) {
    if (places) {
      places[0] = 0;
    }
    return 1;
  }
  int count = 0;
  bool detail = false;
  for (int i = 0; i < axis->entries.count; i++) {
    const Entry *e = &AT(axis->entries, Entry, i);
    if (accepts(p, axis, e, items)) {
      if (places) {
        places[count] = i;
      }
      count++;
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
    int rank = f->rank < n ? (int)f->rank : n;
    /* Microsoft, DAX Scenarios in Power Pivot, Top 10 Filter: percent
     * ranks by cumulative contribution to the total of the item values. */
    if (f->ranking != RANK_ITEMS) {
      double target = f->rank;
      if (f->ranking == RANK_PERCENT) {
        double sum = 0;
        for (int i = 0; i < n; i++) {
          sum += sorted[i];
        }
        target = sum * (f->rank / 100);
      }
      double sum = 0;
      rank = 0;
      do {
        sum += sorted[f->bottom ? rank : n - 1 - rank];
        rank++;
      } while (rank < n && sum < target);
      if (!isfinite(target) || !isfinite(sum)) {
        free(sorted);
        return false;
      }
    }
    *limit = sorted[f->bottom ? rank - 1 : n - rank];
  }
  free(sorted);
  return true;
}

typedef struct {
  Total *items;
  double limit;
} FilterState;

/* ECMA-376 ST_PivotFilterType. Compare calendar periods, ignoring time
 * of day. The host clock always uses the 1900 date system. */
static bool date_matches(const PivotFilter *f, double serial, bool epoch, double today,
                         bool *match) {
  if (!f->period) {
    *match = numeric_filter(f, serial);
    return true;
  }
  FormulaDate d, now;
  if (!formula_date(serial, epoch, &d)) {
    return false;
  }
  if (f->period == IN_MONTH || f->period == IN_QUARTER) {
    *match = (f->period == IN_MONTH ? d.month : (d.month - 1) / 3 + 1) == f->offset;
    return true;
  }
  if (!formula_date(today, false, &now)) {
    return false;
  }
  double days = floor(serial) + (epoch ? FORMULA_DAYS_TO_1904 : 0) - floor(today);
  int years = d.year - now.year;
  switch (f->period) {
  case REL_DAY:
    *match = days == f->offset;
    break;
  case REL_WEEK:
    /* Sunday starts the week. formula_weekday counts from Monday. */
    *match = floor((days + (formula_weekday(&now) + 1) % 7) / 7) == f->offset;
    break;
  case REL_MONTH:
    *match = years * 12 + d.month - now.month == f->offset;
    break;
  case REL_QUARTER:
    *match = years * 4 + (d.month - 1) / 3 - (now.month - 1) / 3 == f->offset;
    break;
  case REL_YEAR:
    *match = years == f->offset;
    break;
  case YEAR_TO_DATE:
    *match = !years && days <= 0;
    break;
  default:
    return false;
  }
  return true;
}

/* Keep undo's lists immutable. pivot_append assumes power-of-two capacity. */
static bool detach(Workbook *book, List *list, List original, size_t size) {
  if (list->data != original.data || !list->count) {
    return true;
  }
  size_t capacity = 1;
  while (capacity < (size_t)list->count) {
    capacity *= 2;
  }
  list->data = pivot_storage(book, capacity * size);
  if (!list->data) {
    return false;
  }
  memcpy(list->data, original.data, list->count * size);
  return true;
}

static int add_category(Workbook *book, Pivot *p, const Pivot *old, int f,
                        Value value) {
  const Field *base = &AT(old->fields, Field, f);
  if (!base->dimension || base->page || base->group ||
      (value.kind != FORMULA_NUMBER && (value.kind != FORMULA_TEXT || !value.length))) {
    return -1;
  }
  for (int i = 0; i < p->filters.count; i++) {
    const PivotFilter *filter = &AT(p->filters, PivotFilter, i);
    if (filter->field == f && filter->measure >= 0) {
      return -1;
    }
  }
  if (!detach(book, &p->fields, old->fields, sizeof(Field))) {
    return -1;
  }
  Field *field = &AT(p->fields, Field, f);
  if (!detach(book, &field->values, base->values, sizeof(Value)) ||
      !detach(book, &field->items, base->items, sizeof(Item))) {
    return -1;
  }
  Value *v = pivot_append(book, &field->values, sizeof *v);
  Item *item = pivot_append(book, &field->items, sizeof *item);
  if (!v || !item) {
    return -1;
  }
  *v = value;
  if (value.kind == FORMULA_TEXT) {
    v->as.text = workbook_text(book, value.as.text, value.length);
  }
  item->index = field->values.count - 1;
  item->added = true;
  return book->failed ? -1 : field->items.count - 1;
}

/* ECMA-376 §18.10 rowItems/colItems. Extend an existing sibling group
 * immediately after its last detail, keeping trailing subtotals together. */
static bool insert_detail(Workbook *book, Pivot *p, const Pivot *old, bool col,
                          const int *items) {
  Axis *axis = col ? &p->columns : &p->rows;
  int n = axis->entries.count, fields = axis->fields.count;
  int *end = col ? &p->area.right : &p->area.bottom;
  int start = col ? p->area.left : p->area.top;
  int lanes = col ? p->rows.offset : p->columns.offset;
  if (axis->measures || !fields || !lanes ||
      *end + 1 >= (col ? WORKBOOK_COLUMNS : WORKBOOK_ROWS) ||
      *end + 1 - start != axis->offset + n) {
    return false;
  }
  int at = -1;
  for (int i = 0; i < n; i++) {
    Entry e = AT(axis->entries, Entry, i);
    if (e.skip) {
      return false;
    }
    if (e.grand || e.subtotal) {
      continue;
    }
    int j = 0;
    while (j < fields - 1 && AT(e.indices, int, j) == items[AT(axis->fields, int, j)]) {
      j++;
    }
    if (j == fields - 1) {
      at = i + 1;
    }
  }
  if (at < 0 || !detach(book, &axis->entries, (col ? old->columns : old->rows).entries,
                        sizeof(Entry))) {
    return false;
  }
  int *indices = pivot_storage(book, fields * sizeof *indices);
  if (!indices || !pivot_append(book, &axis->entries, sizeof(Entry))) {
    return false;
  }
  for (int j = 0; j < fields; j++) {
    indices[j] = items[AT(axis->fields, int, j)];
  }
  Entry *entries = axis->entries.data;
  memmove(entries + at + 1, entries + at, (n - at) * sizeof *entries);
  entries[at] =
      (Entry){.indices = {indices, fields}, .function = UNKNOWN, .added = true};
  (*end)++;
  return true;
}

static bool room_for_layout(Workbook *book, int at, const Pivot *old, const Pivot *p) {
  Sheet *sheet = book->sheets[at];
  if (workbook_table_intersects(sheet, &p->area)) {
    return false;
  }
  for (int i = 0; sheet->merges && i < sheet->merges->count; i++) {
    if (workbook_areas_meet(workbook_merge_at(sheet->merges, i), &p->area)) {
      return false;
    }
  }
  for (int i = 0; i < book->sheet_count; i++) {
    for (const Pivot *other = book->sheets[i]->pivots; other; other = other->next) {
      if (i == at && other != old && workbook_areas_meet(&other->area, &p->area)) {
        return false;
      }
      if (other->sheet &&
          workbook_find_sheet(book, other->sheet, strlen(other->sheet)) == at &&
          workbook_areas_meet(&other->source, &p->area)) {
        return false;
      }
    }
  }
  Cursor cur = workbook_cursor(&sheet->cells, &p->area);
  for (Cell *cell; (cell = workbook_next(&cur));) {
    if (cur.row > old->area.bottom || cur.column > old->area.right || cell->formula ||
        cell->part) {
      return false;
    }
  }
  return true;
}

static Value detail_label(const Pivot *p, const Axis *axis, const Entry *entry) {
  int last = axis->fields.count - 1;
  const Field *field = &AT(p->fields, Field, AT(axis->fields, int, last));
  Item item = AT(field->items, Item, AT(entry->indices, int, last));
  Value v = AT(field->values, Value, item.index);
  if (item.caption) {
    v.kind = FORMULA_TEXT;
    v.as.text = item.caption;
    v.length = strlen(item.caption);
  }
  return v;
}

/* Shift from the far end so the originals are still available. Field headers
 * above the column labels stay fixed. An inserted sibling has a new innermost
 * caption. Repeat outer labels only where the preceding siblings repeat them. */
static void move_labels(Workbook *book, Sheet *sheet, int at, const Pivot *p,
                        const Axis *axis, const Axis *base, bool col) {
  int lanes = col ? p->rows.offset : p->columns.offset;
  int first = lanes > axis->fields.count ? lanes - axis->fields.count : 0;
  int j = base->entries.count - 1;
  for (int i = axis->entries.count - 1; i > j && !book->failed; i--) {
    const Entry *e = &AT(axis->entries, Entry, i);
    const Entry *original = &AT(base->entries, Entry, j);
    bool moved = e->indices.data == original->indices.data;
    const Entry *prev = j > 0 ? original - 1 : NULL;
    bool repeat = !moved && prev && !prev->subtotal && !prev->grand;
    for (int lane = first; lane < lanes && !book->failed; lane++) {
      int r = p->area.top + (col ? lane : axis->offset + i);
      int c = p->area.left + (col ? axis->offset + i : lane);
      Value v = empty_value();
      if (!moved && lane == lanes - 1) {
        v = detail_label(p, axis, e);
      } else {
        int field = lane - first;
        repeat = repeat && AT(prev->indices, int, field) == AT(e->indices, int, field);
        if (moved || repeat) {
          Cell *from = workbook_find(&sheet->cells, r - (col ? 0 : i - j),
                                     c - (col ? i - j : 0));
          if (from) {
            v = from->value;
          }
        }
      }
      Cell *cell =
          v.kind == FORMULA_EMPTY ? NULL : workbook_new_cell(book, &v, NULL, NULL);
      if (!book->failed && workbook_store(book, &sheet->cells, r, c, cell)) {
        workbook_touch(book, at, r, c);
      }
    }
    if (moved) {
      j--;
    }
  }
}

static bool collect(Workbook *book, Pivot *p, const Pivot *old, bool *expanded,
                    int source, Total *totals, Value *values, int *items, int *rows,
                    int *columns, const ItemIndex *lookup, AxisSlot *const *axes,
                    FilterState *states, bool summarizing, double today) {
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
      items[f] = item_for(p, field, &lookup[f], values[f], book->from_1904);
      if (items[f] < 0) {
        items[f] = add_category(book, p, old, f, values[f]);
        if (items[f] < 0) {
          return false;
        }
        field = &AT(p->fields, Field, f);
      }
      excluded |=
          AT(field->items, Item, items[f]).hidden ||
          (field->page && field->selection >= 0 && field->selection != items[f]);
    }
    /* ECMA-376 §18.10: value filters compare a measure aggregated for
     * the entire item after page and label restrictions, before output. */
    for (int i = 0; !excluded && i < p->filters.count; i++) {
      const PivotFilter *f = &AT(p->filters, PivotFilter, i);
      if (f->measure >= 0) {
        continue;
      } else if (f->date) {
        double serial;
        if (!serial_value(values[f->field], book->from_1904, &serial)) {
          return false;
        }
        bool match;
        if (!date_matches(f, serial, book->from_1904, today, &match)) {
          return false;
        }
        excluded = !match;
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
    for (int i = 0; !excluded && i < p->filters.count; i++) {
      const PivotFilter *value_filter = &AT(p->filters, PivotFilter, i);
      if (value_filter->measure < 0) {
        continue;
      }
      double limit = states[i].limit;
      const Measure *m = &AT(p->measures, Measure, value_filter->measure);
      Total *t = states[i].items + items[value_filter->field];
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
    if (excluded || summarizing) {
      continue;
    }
    int nr = positions(p, &p->rows, axes[0], items, *expanded ? NULL : rows);
    int nc = positions(p, &p->columns, axes[1], items, *expanded ? NULL : columns);
    if (!nr || !nc) {
      if ((!nr && !insert_detail(book, p, old, false, items)) ||
          (!nc && !insert_detail(book, p, old, true, items))) {
        return false;
      }
      *expanded = true;
    }
    if (*expanded) {
      continue;
    }
    for (int r = 0; r < nr; r++) {
      for (int c = 0; c < nc; c++) {
        const Measure *m = measure_at(p, rows[r], columns[c]);
        Total *t = totals + rows[r] * extent(&p->columns) + columns[c];
        Aggregate kind = function_at(p, rows[r], columns[c]);
        /* Conflicting explicit subtotal functions have no common result. */
        if (kind != UNKNOWN) {
          accumulate(t, kind, &values[m->field]);
        }
      }
    }
  }
  return true;
}

static bool calculate(Workbook *book, Pivot *p, const Pivot *old, int at, int source,
                      bool *expanded, bool verify) {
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
  FilterState *states = workbook_obtain(book, p->filters.count * sizeof *states);
  ItemIndex *lookup = workbook_obtain(book, p->fields.count * sizeof *lookup);
  for (int f = 0; !book->failed && f < p->fields.count; f++) {
    index_items(book, &AT(p->fields, Field, f), &lookup[f]);
  }
  AxisSlot *axes[] = {index_axis(book, p, &p->rows), index_axis(book, p, &p->columns)};
  bool good = !book->failed, summarize = false;
  double today = NAN;
  size_t remaining = WORKBOOK_RESULTS / sizeof(Total);
  for (int i = 0; good && i < p->filters.count; i++) {
    const PivotFilter *f = &AT(p->filters, PivotFilter, i);
    if (f->measure >= 0) {
      size_t count = AT(p->fields, Field, f->field).items.count;
      if (count > remaining) {
        good = false;
        break;
      }
      remaining -= count;
      states[i].items = workbook_obtain(book, count * sizeof(Total));
      good = !book->failed;
      summarize = true;
    } else if (f->period >= REL_DAY && f->period <= YEAR_TO_DATE && isnan(today)) {
      if (book->host.now) {
        today = book->host.now(book->host.state);
      }
      good = isfinite(today);
    }
  }
  for (int pass = summarize ? 0 : 1; good && pass <= 1; pass++) {
    good = collect(book, p, old, expanded, source, totals, values, indices,
                   indices + p->fields.count, indices + p->fields.count + height,
                   lookup, axes, states, pass == 0, today);
    for (int i = 0; good && !pass && i < p->filters.count; i++) {
      const PivotFilter *f = &AT(p->filters, PivotFilter, i);
      if (f->rank) {
        good = rank_items(book, p, f, states[i].items, &states[i].limit);
      }
    }
  }
  for (int i = 0; states && i < p->filters.count; i++) {
    free(states[i].items);
  }
  for (int f = 0; lookup && f < p->fields.count; f++) {
    free(lookup[f].keys);
  }
  free(axes[0]);
  free(axes[1]);
  free(lookup);
  free(states);
  free(values);
  free(indices);
  if (*expanded) {
    free(totals);
    return good && room_for_layout(book, at, old, p);
  }
  /* Validate the whole source before touching any output. Use the ordinary
   * cell store so snapshots, dependents, styles and saves see the same data. */
  Sheet *sheet = good ? (verify ? book->sheets[at] : workbook_edit(book, at)) : NULL;
  if (sheet && (p->rows.entries.count != old->rows.entries.count ||
                p->columns.entries.count != old->columns.entries.count)) {
    /* Jobs run in list order. Copy the prefix and share untouched later jobs. */
    const Pivot **tail = &sheet->pivots;
    for (;;) {
      const Pivot *prev = *tail;
      Pivot *copy = pivot_storage(book, sizeof *copy);
      if (!copy) {
        break;
      }
      *copy = prev == old ? *p : *prev;
      *tail = copy;
      if (prev == old) {
        break;
      }
      tail = &copy->next;
    }
    move_labels(book, sheet, at, p, &p->rows, &old->rows, false);
    move_labels(book, sheet, at, p, &p->columns, &old->columns, true);
    workbook_unlink(book);
  }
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
      if (verify) {
        free(totals);
        return false;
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

/* Validate stored totals without committing another refresh during export. */
bool pivot_matches(Workbook *book, const Pivot *p, int at, int source) {
  FormulaMark mark = formula_mark(&book->pivot_storage);
  Pivot staged = *p;
  bool expanded = false;
  bool good = calculate(book, &staged, p, at, source, &expanded, true);
  formula_release(&book->pivot_storage, mark);
  return good && !expanded;
}

static bool refresh(Workbook *book, const Pivot *old, int at, int source) {
  FormulaMark mark = formula_mark(&book->pivot_storage);
  Pivot staged = *old;
  bool expanded = false;
  bool good = calculate(book, &staged, old, at, source, &expanded, false);
  if (good && expanded) {
    bool again = false;
    good = calculate(book, &staged, old, at, source, &again, false) && !again;
  }
  if (!book->failed && (!good || !expanded)) {
    formula_release(&book->pivot_storage, mark);
  }
  return good;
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
