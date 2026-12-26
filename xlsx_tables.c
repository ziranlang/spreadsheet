#include "xlsx.h"
#include <stdio.h>

/* ECMA-376 part 1, 18.5 (tables) and 18.17 (structured references).
 * Resolve against all sheet relationships before parsing the first formula.
 * The ordinary reference tree then handles dependency tracking and edits. */
struct XlsxTable {
  XlsxTable *next;
  const char *name;
  WorkbookArea area;
  int headers, totals;
  const char **columns;
};

static const char *table_attr(XmlReader *xml, const char *key) {
  return xml_get(xml, XML_NONE, key);
}

void xlsx_read_table(Package *p, Sheet *sheet) {
  XmlReader *xml = p->xml;
  Workbook *book = p->book;
  WorkbookArea a;
  const char *name = table_attr(xml, "displayName");
  if (!name) {
    name = table_attr(xml, "name");
  }
  int64_t h = xml_integer(table_attr(xml, "headerRowCount"), 1),
          t = xml_integer(table_attr(xml, "totalsRowCount"), 0);
  if (!xml_is(xml, MAIN, "table") || !name || !*name ||
      !read_area(table_attr(xml, "ref"), &a) || h < 0 || h > 1 || t < 0 || t > 1 ||
      a.bottom - a.top + 1 < h + t) {
    return;
  }
  int width = a.right - a.left + 1, n = 0;
  if (!loader_room(p->loader, sizeof(XlsxTable) + width * sizeof(char *))) {
    return;
  }
  XlsxTable *table = formula_allocate(&book->table_storage, sizeof *table);
  if (!table) {
    book->failed = true;
    return;
  }
  table->name = workbook_text(book, name, strlen(name));
  table->area = a;
  table->headers = h;
  table->totals = t;
  table->columns = formula_allocate(&book->table_storage, width * sizeof(char *));
  if (!table->columns) {
    book->failed = true;
  }
  while (!book->failed && xml_child(xml, 1)) {
    if (!xml_is(xml, MAIN, "tableColumns")) {
      continue;
    }
    while (xml_child(xml, 2)) {
      const char *key = table_attr(xml, "name");
      if (!xml_is(xml, MAIN, "tableColumn") || !key || !*key || n >= width) {
        return;
      }
      table->columns[n++] = workbook_text(book, key, strlen(key));
    }
  }
  if (!book->failed && !xml->problem && n == width) {
    table->next = sheet->tables;
    sheet->tables = table;
    book->has_tables = true;
    return;
  }
}

static bool table_word(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
         c == '_' || c == '.' || c == '\\' || (unsigned char)c >= 128;
}

static bool same_label(const char *name, const char *s, size_t n) {
  return !formula_compare_text(name, strlen(name), s, n);
}

static int table_column(const XlsxTable *table, const char *s, size_t n) {
  XmlText key = {0};
  int result = -1;
  for (size_t i = 0; i < n; i++) {
    if (s[i] == '\'' && i + 1 < n && strchr("[]#@'", s[i + 1])) {
      i++;
    }
    xml_put_bytes(&key, s + i, 1);
  }
  for (int i = 0;
       !key.failed && key.length && i <= table->area.right - table->area.left; i++) {
    if (same_label(table->columns[i], key.text, key.length)) {
      result = table->area.left + i;
      break;
    }
  }
  xml_free(&key);
  return result;
}

static void table_corner(FormulaText *out, int row, int col, bool current) {
  char number[16];
  int size = snprintf(number, sizeof number, "%s%d", current ? "" : "$", row + 1);
  formula_append(out, "$", 1);
  formula_append_column(out, col);
  formula_append(out, number, size);
}

/* Parse a single selector, including nested labels and quoted punctuation. */
static size_t selector(const XlsxTable *table, const char *sheet_name, const char *s,
                       size_t n, int row, XmlText *out) {
  enum { HEADER = 1, DATA = 2, TOTAL = 4, CURRENT = 8 };

  int flags = 0, columns = 0;
  WorkbookArea a = table->area;
  size_t i = 0;
  if (n && s[0] == '[') {
    i++;
    bool current = i < n && s[i] == '@';
    if (current) {
      flags = CURRENT;
      i++;
    }
    bool nested = i < n && s[i] == '[';
    for (;;) {
      if (nested) {
        if (i >= n || s[i] != '[') {
          return 0;
        }
        i++;
      }
      size_t start = i;
      while (i < n && s[i] != ']') {
        if (s[i] == '[') {
          return 0;
        }
        if (s[i] == '\'' && i + 1 < n && strchr("[]#@'", s[i + 1])) {
          i++;
        }
        i++;
      }
      if (i == n || start == i) {
        return 0;
      }
      const char *key = s + start;
      size_t len = i - start;
      i++;
      if (key[0] == '#') {
        if (same_label("#All", key, len)) {
          flags |= DATA | (table->headers ? HEADER : 0) | (table->totals ? TOTAL : 0);
        } else if (same_label("#Headers", key, len)) {
          flags |= HEADER;
        } else if (same_label("#Totals", key, len)) {
          flags |= TOTAL;
        } else if (same_label("#This Row", key, len)) {
          flags |= CURRENT;
        } else if (same_label("#Data", key, len)) {
          flags |= DATA;
        } else {
          return 0;
        }
      } else {
        int col = table_column(table, key, len);
        if (col < 0 || columns >= 2) {
          return 0;
        }
        if (!columns) {
          a.left = col;
        }
        a.right = col;
        columns++;
      }
      if (!nested) {
        break;
      }
      while (i < n && s[i] == ' ') {
        i++;
      }
      if (i >= n) {
        return 0;
      }
      if (s[i] == ']') {
        i++;
        break;
      }
      if (s[i] != (columns ? ':' : ',')) {
        return 0;
      }
      i++;
      while (i < n && s[i] == ' ') {
        i++;
      }
    }
  }
  if (!flags) {
    flags = DATA;
  }
  if ((flags & HEADER && !table->headers) || (flags & TOTAL && !table->totals) ||
      flags == (HEADER | TOTAL) || a.left > a.right) {
    return 0;
  }
  if (flags & CURRENT) {
    if (flags != CURRENT || row < a.top + table->headers ||
        row > a.bottom - table->totals) {
      return 0;
    }
    a.top = a.bottom = row;
  } else {
    if (!(flags & HEADER)) {
      a.top = flags & DATA ? a.top + table->headers : a.bottom;
    }
    if (!(flags & TOTAL)) {
      a.bottom = flags & DATA ? a.bottom - table->totals : a.top;
    }
  }
  if (a.top > a.bottom) {
    return 0;
  }
  FormulaArena arena = {0};
  FormulaText text = {.arena = &arena};
  formula_append_sheet(&text, sheet_name, strlen(sheet_name));
  formula_append(&text, "!", 1);
  table_corner(&text, a.top, a.left, flags == CURRENT);
  if (a.top != a.bottom || a.left != a.right) {
    formula_append(&text, ":", 1);
    table_corner(&text, a.bottom, a.right, flags == CURRENT);
  }
  if (text.failed) {
    out->failed = true;
  } else {
    xml_put_bytes(out, text.text, text.length);
  }
  formula_arena_free(&arena);
  return i + 1;
}

static bool resolve(XmlText *out, Workbook *book, const Sheet *sheet, int row, int col,
                    const char *s, size_t n) {
  size_t start = 0, i = 0;
  bool changed = false;
  while (i < n) {
    if (s[i] == '"' || s[i] == '\'') {
      char q = s[i++];
      while (i < n) {
        if (s[i++] == q) {
          if (i == n || s[i] != q) {
            break;
          }
          i++;
        }
      }
      continue;
    }
    if (!table_word(s[i]) && s[i] != '[') {
      i++;
      continue;
    }
    size_t at = i;
    while (i < n && table_word(s[i])) {
      i++;
    }
    bool implicit = i == at;
    const XlsxTable *found = NULL;
    const char *sheet_name = NULL;
    if ((!at || !strchr("!]", s[at - 1])) && (i == n || !strchr("(!", s[i]))) {
      for (int k = 0; k < book->sheet_count; k++) {
        const Sheet *owner = book->sheets[k];
        for (const XlsxTable *t = owner->tables; t; t = t->next) {
          if (implicit
                  ? (owner == sheet && row >= t->area.top && row <= t->area.bottom &&
                     col >= t->area.left && col <= t->area.right)
                  : same_label(t->name, s + at, i - at)) {
            if (found) {
              return false;
            }
            found = t;
            sheet_name = owner->name;
          }
        }
      }
    }
    if (found) {
      xml_put_bytes(out, s + start, at - start);
      start = at;
      size_t used = selector(found, sheet_name, s + i, n - i, row, out);
      if (used) {
        changed = true;
        i += used - 1;
        start = i;
        continue;
      }
    }
    if (i < n && s[i] == '[') {
      int level = 1;
      i++;
      while (i < n && level) {
        if (s[i] == '\'' && i + 1 < n) {
          i++;
        } else if (s[i] == '[') {
          level++;
        } else if (s[i] == ']') {
          level--;
        }
        i++;
      }
    }
  }
  xml_put_bytes(out, s + start, n - start);
  return changed;
}

Formula *workbook_table_formula(Workbook *book, const Sheet *sheet, const char *text,
                                size_t length, int row, int col, bool array) {
  if (!book->has_tables) {
    return NULL;
  }
  XmlText out = {0};
  Formula *result = NULL;
  if (resolve(&out, book, sheet, sheet ? row : -1, col, text, length) && !out.failed) {
    result = workbook_new_formula(book, out.text, out.length, row, col, array);
    if (result) {
      result->structured = workbook_text(book, text, length);
    }
  }
  if (out.failed) {
    book->failed = true;
  }
  xml_free(&out);
  return result;
}

/* ECMA-376 18.5.1.2 autoFilter excludes the totals row. Change only the
 * matching complete filter in our generated Gnumeric representation. */
static void resize_filter(Workbook *book, Sheet *sheet, WorkbookArea old,
                          WorkbookArea next) {
  if (!sheet->filtered || !sheet->after) {
    return;
  }
  XmlText key = {0}, out = {0};
  xml_put(&key, "<gnm:Filter Area=\"");
  put_area(&key, &old);
  xml_put(&key, "\"");
  const char *p = key.failed ? NULL : strstr(sheet->after, key.text);
  if (p) {
    xml_put_bytes(&out, sheet->after, p - sheet->after);
    xml_put(&out, "<gnm:Filter Area=\"");
    put_area(&out, &next);
    xml_put(&out, p + key.length - 1);
    if (!out.failed) {
      sheet->after = workbook_text(book, out.text, out.length);
    }
  }
  if (key.failed || out.failed) {
    book->failed = true;
  }
  xml_free(&key);
  xml_free(&out);
}

/* Excel's adjacent entry rule. Keep immutable layouts with the sheet so
 * snapshots retain their own bounds. Never absorb a neighbouring table. */
bool workbook_grow_tables(Workbook *book, Sheet *sheet, const WorkbookArea *edit,
                          FilterRows **before) {
  for (XlsxTable *t = sheet->tables; t; t = t->next) {
    WorkbookArea a = t->area, b = a;
    if (!t->totals && edit->top == a.bottom + 1 && edit->left >= a.left &&
        edit->right <= a.right) {
      b.bottom = edit->bottom;
    } else if (edit->left == a.right + 1 && edit->top >= a.top &&
               edit->bottom <= a.bottom) {
      b.right = edit->right;
    } else {
      continue;
    }
    for (XlsxTable *other = sheet->tables; other; other = other->next) {
      WorkbookArea o = other->area;
      if (other != t && o.left <= b.right && o.right >= b.left && o.top <= b.bottom &&
          o.bottom >= b.top) {
        return false;
      }
    }
    XlsxTable **link = &sheet->tables;
    for (;;) {
      XlsxTable *old = *link,
                *copy = formula_allocate(&book->table_storage, sizeof *copy);
      if (!copy) {
        book->failed = true;
        return false;
      }
      *copy = *old;
      *link = copy;
      if (old == t) {
        break;
      }
      link = &copy->next;
    }
    XlsxTable *next = *link;
    if (b.right > a.right) {
      int width = a.right - a.left + 1;
      next->columns = formula_allocate(&book->table_storage,
                                       (b.right - b.left + 1) * sizeof(char *));
      if (!next->columns) {
        book->failed = true;
        return false;
      }
      memcpy(next->columns, t->columns, width * sizeof(char *));
      for (int c = a.right + 1; c <= b.right; c++) {
        const Cell *cell = workbook_find(&sheet->cells, a.top, c);
        const char *label =
            t->headers && cell && !cell->formula && cell->value.kind == FORMULA_TEXT
                ? cell->value.as.text
                : NULL;
        char generated[32];
        int id = c - a.left + 1;
        while (!label || !*label || table_column(next, label, strlen(label)) >= 0) {
          snprintf(generated, sizeof generated, "Column%d", id++);
          label = generated;
        }
        next->columns[c - a.left] = workbook_text(book, label, strlen(label));
        if (book->failed) {
          return false;
        }
        next->area.right = c;
      }
    }
    next->area = b;
    a.bottom -= t->totals;
    b.bottom -= t->totals;
    const char *previous = sheet->after;
    resize_filter(book, sheet, a, b);
    if (previous != sheet->after && b.bottom > a.bottom) {
      workbook_filter_extension(book, sheet, a.bottom + 1, b.bottom, before);
    }
    return true;
  }
  return false;
}
