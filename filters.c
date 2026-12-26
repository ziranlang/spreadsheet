#include "xlsx.h"

/* Recheck the affected rows before and after editing. A row that matched both
 * times may have been manually hidden. Never unhide it because of an edit.
 * The criteria are the same normalized XML that the two writers consume. */
struct FilterRows {
  int32_t first, last;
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

static bool apply_field(Workbook *book, int sheet, WorkbookArea area, XmlReader *xml,
                        FilterRows *rows) {
  int64_t index = xml_integer(filter_attr(xml, "Index"), -1);
  if (index < 0 || index > area.right - area.left) {
    return false;
  }
  int col = area.left + (int)index;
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

FilterRows *workbook_filter_rows(Workbook *book, int sheet,
                                 const WorkbookArea *change) {
  const char *after = book->sheets[sheet]->after;
  if (!after || !strstr(after, "<gnm:Filter ") || book->failed ||
      (book->xlsx_omissions & OMIT_FILTER)) {
    return NULL;
  }
  XmlReader *xml = workbook_obtain(book, sizeof *xml);
  if (!xml) {
    return NULL;
  }
  XmlText store = {0};
  gnumeric_open(xml, &store, after);
  FilterRows *rows = NULL;
  while (xml_child(xml, 1)) {
    if (!xml_is(xml, GNUMERIC, "Filters")) {
      continue;
    }
    while (xml_child(xml, 2)) {
      WorkbookArea area;
      if (!xml_is(xml, GNUMERIC, "Filter") ||
          !read_area(filter_attr(xml, "Area"), &area) ||
          !workbook_areas_meet(change, &area) || change->bottom <= area.top) {
        continue;
      }
      bool rank = strstr(after, "Type=\"bucket\"") != NULL;
      int first = rank || change->top <= area.top ? area.top + 1 : change->top,
          last = rank || change->bottom > area.bottom ? area.bottom : change->bottom;
      if (first > last) {
        continue;
      }
      if (rows) {
        free(rows);
        rows = NULL;
        goto done;
      }
      rows = workbook_obtain(book, sizeof *rows + (size_t)(last - first + 1));
      if (!rows) {
        goto done;
      }
      rows->first = first;
      rows->last = last;
      while (xml_child(xml, 3)) {
        if (!apply_field(book, sheet, area, xml, rows)) {
          free(rows);
          rows = NULL;
          goto done;
        }
      }
    }
  }
done:
  xml_finish(xml);
  free(xml);
  xml_free(&store);
  return rows;
}

void workbook_refilter(Workbook *book, int at, const WorkbookArea *change,
                       FilterRows *before) {
  if (!before) {
    return;
  }
  FilterRows *after = workbook_filter_rows(book, at, change);
  if (after && before->first == after->first && before->last == after->last) {
    size_t n = (size_t)(after->last - after->first + 1);
    if (memcmp(before->hidden, after->hidden, n)) {
      /* Merge the changed visibility with existing height and outline runs in
       * one pass, even when a paste alternates matching and rejected rows. */
      Sheet *sheet = book->sheets[at];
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
  free(before);
  free(after);
}
