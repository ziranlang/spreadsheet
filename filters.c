#include "xlsx.h"
#include "../formula/dates.h"

/* Recheck the affected rows before and after editing. A row that matched both
 * times may have been manually hidden. Never unhide it because of an edit.
 * The criteria are the same normalized XML that the two writers consume. */
struct FilterRows {
  FilterRows *next;
  int32_t sheet, first, last;
  unsigned char hidden[];
};

static const char *filter_attr(XmlReader *xml, const char *key) {
  return xml_get(xml, XML_NONE, key);
}

static int compare_rank(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}

/* ECMA-376 part 1, top10. Equal values at the cutoff stay together. */
static bool rank_filter(Workbook *book, int sheet, WorkbookArea area, int col,
                        XmlReader *xml, FilterRows *rows) {
  double count = xml_number(filter_attr(xml, "count"), 0);
  bool top = xml_true(filter_attr(xml, "top"), true),
       items = xml_true(filter_attr(xml, "items"), true);
  if (!(count > 0 && count <= (items ? WORKBOOK_ROWS : 100))) {
    return false;
  }
  area.left = area.right = col;
  area.top++;
  Cursor cursor = workbook_cursor(&book->sheets[sheet]->cells, &area);
  void *data = NULL;
  int32_t n = 0, room = 0;
  while (workbook_next(&cursor)) {
    Value v = workbook_value(book, sheet, cursor.row, col);
    if (v.kind != FORMULA_NUMBER) {
      continue;
    }
    if (!workbook_grow(book, &data, &room, n, sizeof(double))) {
      free(data);
      return false;
    }
    ((double *)data)[n++] = v.as.number;
  }
  int32_t keep = (int32_t)ceil(items ? count : count * n / 100);
  if (keep > n) {
    keep = n;
  }
  if (n) {
    qsort(data, n, sizeof(double), compare_rank);
  }
  double cutoff = keep ? ((double *)data)[top ? n - keep : keep - 1] : 0;
  free(data);
  for (int32_t r = rows->first; r <= rows->last; r++) {
    Value v = workbook_value(book, sheet, r, col);
    rows->hidden[r - rows->first] |=
        !keep || v.kind != FORMULA_NUMBER ||
        (top ? v.as.number < cutoff : v.as.number > cutoff);
  }
  return true;
}

static size_t character_end(const char *s, size_t i, size_t n) {
  i++;
  while (i < n && ((unsigned char)s[i] & 192) == 128) {
    i++;
  }
  return i;
}

/* Custom equality uses Excel's *, ? and ~ escapes, by UTF-8 character. */
static bool filter_pattern(const char *s, size_t n, const char *pattern) {
  size_t i = 0, j = 0, star = 0, retry = 0, m = strlen(pattern);
  while (i < n) {
    if (j < m && pattern[j] == '*') {
      star = ++j;
      retry = i;
      continue;
    }
    size_t next = character_end(s, i, n);
    if (j < m && pattern[j] == '?') {
      j++;
      i = next;
      continue;
    }
    if (j < m) {
      if (pattern[j] == '~' && j + 1 < m && strchr("*?~", pattern[j + 1])) {
        j++;
      }
      size_t end = character_end(pattern, j, m);
      if (!formula_compare_text(s + i, next - i, pattern + j, end - j)) {
        i = next;
        j = end;
        continue;
      }
    }
    if (!star || retry >= n) {
      return false;
    }
    retry = character_end(s, retry, n);
    i = retry;
    j = star;
  }
  while (j < m && pattern[j] == '*') {
    j++;
  }
  return j == m;
}

static bool matches_term(Workbook *book, int sheet, int row, int col, Value v,
                         const char *op, const char *text, bool numeric,
                         bool wildcard) {
  int cmp;
  if (numeric && v.kind == FORMULA_NUMBER) {
    double x = xml_number(text, NAN);
    if (!isfinite(x)) {
      return false;
    }
    cmp = (v.as.number > x) - (v.as.number < x);
  } else {
    if (v.kind == FORMULA_EMPTY) {
      return !strcmp(op, "ne") ? *text != 0 : (!strcmp(op, "eq") && !*text);
    }
    if (numeric && strcmp(op, "eq") && strcmp(op, "ne")) {
      return false;
    }
    size_t n = 0;
    const char *s = workbook_cell_display(book, sheet, row, col, &n);
    if (wildcard && (!strcmp(op, "eq") || !strcmp(op, "ne")) && strpbrk(text, "*?~")) {
      cmp = !filter_pattern(s, n, text);
    } else {
      cmp = formula_compare_text(s, n, text, strlen(text));
    }
  }
  return !strcmp(op, "eq")    ? cmp == 0
         : !strcmp(op, "ne")  ? cmp != 0
         : !strcmp(op, "lt")  ? cmp < 0
         : !strcmp(op, "lte") ? cmp <= 0
         : !strcmp(op, "gt")  ? cmp > 0
                              : cmp >= 0;
}

/* ECMA-376 ST_DynamicFilterType. Month and quarter selectors are independent
 * of the host clock. The host supplies local time in the 1900 system. */
static int period_code(const char *kind) {
  static const char *const names[] = {
      "yesterday",   "today",        "tomorrow",     "lastWeek",  "thisWeek",
      "nextWeek",    "lastMonth",    "thisMonth",    "nextMonth", "lastQuarter",
      "thisQuarter", "nextQuarter",  "lastYear",     "thisYear",  "nextYear",
      "yearToDate",  "aboveAverage", "belowAverage", "M1",        "M2",
      "M3",          "M4",           "M5",           "M6",        "M7",
      "M8",          "M9",           "M10",          "M11",       "M12",
      "Q1",          "Q2",           "Q3",           "Q4",        NULL};
  for (int i = 0; kind && names[i]; i++) {
    if (!strcmp(kind, names[i])) {
      return i;
    }
  }
  return -1;
}

bool filter_period(const char *kind, bool clock) {
  int code = period_code(kind);
  return code >= 16 || (code >= 0 && clock);
}

static bool in_period(int code, FormulaDate now, double today, double serial,
                      bool epoch) {
  FormulaDate date;
  if (!formula_date(serial, epoch, &date)) {
    return false;
  }
  if (code >= 30) {
    return (date.month - 1) / 3 == code - 30;
  }
  if (code >= 18) {
    return date.month == code - 17;
  }
  int years = date.year - now.year;
  double days = floor(serial) + (epoch ? FORMULA_DAYS_TO_1904 : 0) - floor(today);
  int delta = code % 3 - 1;
  switch (code / 3) {
  case 0:
    return days == delta;
  case 1:
    return floor((days + (formula_weekday(&now) + 1) % 7) / 7) == delta;
  case 2:
    return years * 12 + date.month - now.month == delta;
  case 3:
    return years * 4 + (date.month - 1) / 3 - (now.month - 1) / 3 == delta;
  case 4:
    return years == delta;
  default:
    return !years && days <= 0;
  }
}

static bool apply_rule(Workbook *book, int sheet, WorkbookArea area, int col,
                       XmlReader *xml, FilterRows *rows) {
  const char *kind = filter_attr(xml, "kind"), *set = filter_attr(xml, "set");
  if (!kind) {
    return false;
  }
  int64_t target = xml_integer(filter_attr(xml, "target"), -1);
  int code = period_code(kind);
  bool icon = !strcmp(kind, "icon"), fill = !strcmp(kind, "fill"),
       ink = !strcmp(kind, "ink");
  if (code < 0 && !icon && !fill && !ink) {
    return false;
  }
  if ((icon && !set) ||
      ((icon || fill || ink) && (target < 0 || target > UINT32_MAX))) {
    return false;
  }
  double today = 0, mean = 0;
  FormulaDate now = {0};
  int n = 0;
  if (code >= 0 && code < 16) {
    if (!book->host.now) {
      return false;
    }
    today = book->host.now(book->host.state);
    if (!formula_date(today, false, &now)) {
      return false;
    }
  }
  if (code == 16 || code == 17) {
    area.left = area.right = col;
    area.top++;
    Cursor c = workbook_cursor(&book->sheets[sheet]->cells, &area);
    while (workbook_next(&c)) {
      Value v = workbook_value(book, sheet, c.row, col);
      if (v.kind == FORMULA_NUMBER) {
        n++;
        mean = mean * ((n - 1.0) / n) + v.as.number / n;
      }
    }
  }
  for (int r = rows->first; r <= rows->last; r++) {
    bool hit = false;
    if (ink) {
      hit = workbook_ink(book, sheet, r, col) == target;
    } else if (icon || fill) {
      WorkbookVisual v = workbook_visual(book, sheet, r, col);
      if (icon) {
        hit = v.icon_set && !strcmp(v.icon_set, set) && v.icon == target;
      } else {
        const WorkbookLook *look = workbook_look(book, sheet, r, col);
        hit = (v.fill ? v.fill : look->has_fill ? look->fill : 0) == target;
      }
    } else {
      Value v = workbook_value(book, sheet, r, col);
      if (v.kind == FORMULA_NUMBER) {
        hit = code == 16   ? v.as.number > mean
              : code == 17 ? v.as.number < mean
                           : in_period(code, now, today, v.as.number, book->from_1904);
      }
    }
    rows->hidden[r - rows->first] |= !hit;
  }
  return true;
}

/* Emit only the recognized fields when carrying a rule between formats. */
bool filter_extension(XmlText *out, XmlReader *xml, int width) {
  int64_t index = xml_integer(filter_attr(xml, "Index"), -1);
  if (index < 0 || index >= width) {
    return false;
  }
  if (xml_is(xml, FILTER_XML, "rule")) {
    FilterField field = {0};
    field.index = index;
    field.kind = filter_attr(xml, "kind");
    field.set = filter_attr(xml, "set");
    field.target = xml_integer(filter_attr(xml, "target"), -1);
    if (!field.kind ||
        (!filter_period(field.kind, true) && strcmp(field.kind, "icon") &&
         strcmp(field.kind, "fill") && strcmp(field.kind, "ink"))) {
      return false;
    }
    gnumeric_put_field(out, &field);
    return !out->failed;
  }
  if (!xml_is(xml, FILTER_XML, "choices")) {
    return false;
  }
  xml_put(out, "<zf:choices dates=\"1\"");
  xml_put_integer(out, "Index", index);
  xml_put_integer(out, "blank", xml_true(filter_attr(xml, "blank"), false));
  xml_put(out, ">");
  int depth = xml->depth;
  while (xml_child(xml, depth)) {
    if (xml_is(xml, FILTER_XML, "item")) {
      const char *value = filter_attr(xml, "value");
      if (!value) {
        return false;
      }
      xml_put(out, "<zf:item");
      xml_put_attribute(out, "value", value);
      xml_put_integer(out, "numeric", xml_true(filter_attr(xml, "numeric"), false));
    } else if (xml_is(xml, FILTER_XML, "interval")) {
      double start = xml_number(filter_attr(xml, "start"), NAN),
             end = xml_number(filter_attr(xml, "end"), NAN);
      if (!isfinite(start) || !isfinite(end) || start >= end) {
        return false;
      }
      xml_put(out, "<zf:interval");
      xml_put_number(out, "start", start);
      xml_put_number(out, "end", end);
    } else {
      return false;
    }
    xml_put(out, "/>");
  }
  xml_put(out, "</zf:choices>");
  return !out->failed;
}

static bool apply_field(Workbook *book, int sheet, WorkbookArea area, XmlReader *xml,
                        FilterRows *rows) {
  int64_t index = xml_integer(filter_attr(xml, "Index"), -1);
  if (index < 0 || index > area.right - area.left) {
    return false;
  }
  int col = area.left + (int)index;
  if (xml_is(xml, FILTER_XML, "rule")) {
    return apply_rule(book, sheet, area, col, xml, rows);
  }
  bool choices = xml_is(xml, FILTER_XML, "choices");
  const char *type = filter_attr(xml, "Type");
  if (!choices && (!type || !xml_is(xml, GNUMERIC, "Field"))) {
    return false;
  }
  if (!choices && !strcmp(type, "bucket")) {
    return rank_filter(book, sheet, area, col, xml, rows);
  }
  bool blank =
      choices ? xml_true(filter_attr(xml, "blank"), false) : !strcmp(type, "blanks");
  bool both = xml_true(filter_attr(xml, "IsAnd"), false);
  if (!choices && !blank && strcmp(type, "expr")) {
    return false;
  }
  int depth = xml->depth, terms = 0;
  for (int r = rows->first; blank && r <= rows->last; r++) {
    Value v = workbook_value(book, sheet, r, col);
    if ((v.kind == FORMULA_EMPTY || (v.kind == FORMULA_TEXT && !v.length))) {
      rows->hidden[r - rows->first] |= 2;
    }
  }
  while (choices ? xml_child(xml, depth) : (!blank && terms < 2)) {
    if (choices && xml_is(xml, FILTER_XML, "interval")) {
      double start = xml_number(filter_attr(xml, "start"), NAN),
             end = xml_number(filter_attr(xml, "end"), NAN);
      if (!isfinite(start) || !isfinite(end) || start >= end) {
        return false;
      }
      for (int r = rows->first; r <= rows->last; r++) {
        Value v = workbook_value(book, sheet, r, col);
        if (v.kind == FORMULA_NUMBER && v.as.number >= start && v.as.number < end) {
          rows->hidden[r - rows->first] |= 2;
        }
      }
      terms++;
      continue;
    }
    const char *op = choices ? "eq" : filter_attr(xml, terms ? "Op1" : "Op0");
    if (!op && terms) {
      break;
    }
    const char *text = filter_attr(xml, choices ? "value"
                                        : terms ? "ValueType1"
                                                : "ValueType0");
    bool numeric =
        choices ? xml_true(filter_attr(xml, "numeric"), false)
                : xml_integer(filter_attr(xml, terms ? "Value1" : "Value0"), 60) == 40;
    if (!op || !text || (choices && !xml_is(xml, FILTER_XML, "item"))) {
      return false;
    }
    int k = 0;
    while (k < 6 && strcmp(op, filter_ops[k][1])) {
      k++;
    }
    if (k == 6) {
      return false;
    }
    for (int r = rows->first; r <= rows->last; r++) {
      unsigned char *state = &rows->hidden[r - rows->first];
      if ((*state & 1) || ((*state & 2) && !both)) {
        continue;
      }
      Value v = workbook_value(book, sheet, r, col);
      bool hit = matches_term(book, sheet, r, col, v, op, text, numeric, !choices);
      if (terms && both && !hit) {
        *state &= 1;
      } else if (hit && (!terms || !both)) {
        *state |= 2;
      }
    }
    terms++;
  }
  for (int r = rows->first; r <= rows->last; r++) {
    unsigned char *state = &rows->hidden[r - rows->first];
    *state = (*state & 1) || !(*state & 2);
  }
  return blank || terms;
}

/* A formula on a filtered sheet can depend on any other sheet. Track this
 * conservatively so unrelated edits in ordinary documents never parse XML. */
static bool contains_formula(const Sheet *sheet, const WorkbookArea *area) {
  Cursor cursor = workbook_cursor(&sheet->cells, area);
  for (Cell *cell; (cell = workbook_next(&cursor));) {
    if (cell->formula) {
      return true;
    }
  }
  return false;
}

void workbook_start_filters(Workbook *book) {
  for (int i = 0; i < book->sheet_count; i++) {
    Sheet *s = book->sheets[i];
    s->filtered = s->after && strstr(s->after, "<gnm:Filter ");
    if (s->filtered) {
      book->has_filters = true;
      s->filter_formulas = contains_formula(s, NULL);
    }
  }
}

void workbook_drop_filters(FilterRows *rows) {
  while (rows) {
    FilterRows *next = rows->next;
    free(rows);
    rows = next;
  }
}

/* Capture one sheet at a time. Intersect overlapping criteria by row, even
 * when they belong to separate side-by-side Excel tables. */
static FilterRows *sheet_filters(Workbook *book, int sheet, int first, int last) {
  const char *after = book->sheets[sheet]->after;
  XmlReader *xml = workbook_obtain(book, sizeof *xml);
  if (!xml) {
    return NULL;
  }
  XmlText store = {0};
  gnumeric_open(xml, &store, after);
  int lo = WORKBOOK_ROWS, hi = -1;
  while (xml_child(xml, 1)) {
    if (!xml_is(xml, GNUMERIC, "Filters")) {
      continue;
    }
    while (xml_child(xml, 2)) {
      WorkbookArea a;
      if (!xml_is(xml, GNUMERIC, "Filter") ||
          !read_area(filter_attr(xml, "Area"), &a) || a.top >= last ||
          a.bottom < first) {
        continue;
      }
      if (a.top + 1 < lo) {
        lo = a.top + 1;
      }
      if (a.bottom > hi) {
        hi = a.bottom;
      }
    }
  }
  xml_finish(xml);
  if (lo < first) {
    lo = first;
  }
  if (hi > last) {
    hi = last;
  }
  if (lo > hi) {
    xml_free(&store);
    free(xml);
    return NULL;
  }
  FilterRows *rows = workbook_obtain(book, sizeof *rows + (size_t)(hi - lo + 1));
  if (!rows) {
    xml_free(&store);
    free(xml);
    return NULL;
  }
  rows->sheet = sheet;
  rows->first = lo;
  rows->last = hi;
  gnumeric_open(xml, &store, after);
  while (xml_child(xml, 1)) {
    if (!xml_is(xml, GNUMERIC, "Filters")) {
      continue;
    }
    while (xml_child(xml, 2)) {
      WorkbookArea a;
      if (!xml_is(xml, GNUMERIC, "Filter") ||
          !read_area(filter_attr(xml, "Area"), &a) || a.top >= hi || a.bottom < lo) {
        continue;
      }
      int start = a.top + 1 > lo ? a.top + 1 : lo, end = a.bottom < hi ? a.bottom : hi;
      if (start > end) {
        continue;
      }
      /* A skipped criterion may still hide any of these rows. Freeze only
       * that span, leaving independent filters on other rows and sheets live. */
      if (xml_true(xml_get(xml, FILTER_XML, "partial"), false)) {
        memset(rows->hidden + (start - lo), 1, (size_t)(end-start+1));
        continue;
      }
      FilterRows *part =
          workbook_obtain(book, sizeof *part + (size_t)(end - start + 1));
      if (!part) {
        goto fail;
      }
      part->first = start;
      part->last = end;
      while (xml_child(xml, 3)) {
        if (!apply_field(book, sheet, a, xml, part)) {
          free(part);
          goto fail;
        }
      }
      for (int i = start; i <= end; i++) {
        rows->hidden[i - lo] |= part->hidden[i - start];
      }
      free(part);
    }
  }
  if (!xml->problem && !store.failed) {
    goto done;
  }
fail:
  free(rows);
  rows = NULL;
done:
  xml_finish(xml);
  free(xml);
  xml_free(&store);
  return rows;
}

FilterRows *workbook_filter_rows(Workbook *book, int at, const WorkbookArea *change) {
  if (!book->has_filters || book->failed) {
    return NULL;
  }
  FilterRows *head = NULL;
  for (int i = 0; i < book->sheet_count; i++) {
    Sheet *sheet = book->sheets[i];
    if (!sheet->filtered || !sheet->after) {
      continue;
    }
    bool indirect = sheet->filter_formulas || sheet->visuals || sheet->pivots;
    if (i != at && !indirect) {
      continue;
    }
    bool all = indirect || strstr(sheet->after, "Type=\"bucket\"") ||
               strstr(sheet->after, "<zf:rule ");
    FilterRows *rows = sheet_filters(book, i, all ? 0 : change->top,
                                     all ? WORKBOOK_ROWS - 1 : change->bottom);
    if (rows) {
      rows->next = head;
      head = rows;
    }
  }
  return head;
}

/* Newly covered rows were outside the old filter. Include their previous
 * visibility in the comparison even when the edit missed every old range. */
void workbook_filter_extension(Workbook *book, Sheet *sheet, int first, int last,
                               FilterRows **before) {
  FilterRows *rows = workbook_obtain(book, sizeof *rows + (size_t)(last - first + 1));
  if (!rows) return;
  rows->sheet = workbook_find_sheet(book, sheet->name, strlen(sheet->name));
  rows->first = first;
  rows->last = last;
  rows->next = *before;
  *before = rows;
}

static void update_rows(Workbook *book, FilterRows *before, FilterRows *after) {
  if (after && before->first == after->first && before->last == after->last) {
    size_t n = (size_t)(after->last - after->first + 1);
    if (memcmp(before->hidden, after->hidden, n)) {
      /* Merge the changed visibility with existing height and outline runs in
       * one pass, even when a paste alternates matching and rejected rows. */
      Sheet *sheet = workbook_edit(book, before->sheet);
      if (!sheet) {
        return;
      }
      Sizes *old = sheet->rows, *next = NULL;
      int count = old ? old->count : 0, i = 0;
      int r = 0;
      while ((i < count || r <= after->last) && !book->failed) {
        Size size = {0};
        int last = after->last;
        if (i < count) {
          size = old->items[i];
          if (r < size.first) {
            last = size.first - 1;
            size = (Size){0};
          } else {
            last = size.last;
          }
        }
        if (r < after->first && last >= after->first) {
          last = after->first - 1;
        }
        if (r >= after->first && r <= after->last) {
          if (last > after->last) {
            last = after->last;
          }
          int end = r;
          int offset = r - after->first;
          bool hidden = before->hidden[offset] == after->hidden[offset]
                            ? size.hidden
                            : after->hidden[offset];
          while (end < last) {
            offset++;
            bool h = before->hidden[offset] == after->hidden[offset]
                         ? size.hidden
                         : after->hidden[offset];
            if (h != hidden) {
              break;
            }
            end++;
          }
          size.hidden = hidden;
          last = end;
        }
        size.first = r;
        size.last = last;
        workbook_add_size(book, &next, &size);
        if (i < count && last == old->items[i].last) {
          i++;
        }
        r = last + 1;
      }
      if (!book->failed) {
        sheet->rows = next;
        workbook_drop_sizes(old);
        workbook_unlink(book);
      } else {
        workbook_drop_sizes(next);
      }
    }
  }
}

void workbook_refilter(Workbook *book, int at, const WorkbookArea *change,
                       FilterRows *before) {
  Sheet *sheet = book->sheets[at];
  if (sheet->filtered && !sheet->filter_formulas && contains_formula(sheet, change)) {
    sheet->filter_formulas = true;
  }
  if (!before) {
    return;
  }
  book->visual_generation++;
  for (FilterRows *p = before; p && !book->failed; p = p->next) {
    FilterRows *after = sheet_filters(book, p->sheet, p->first, p->last);
    if (!book->failed) {
      update_rows(book, p, after);
    }
    free(after);
  }
  workbook_drop_filters(before);
}
