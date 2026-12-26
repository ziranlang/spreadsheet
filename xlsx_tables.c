#include "xlsx.h"
#include <stdio.h>

/* ECMA-376 part 1, 18.5 (tables) and 18.17 (structured references).
 * Resolve against all sheet relationships before parsing the first formula.
 * The ordinary reference tree then handles dependency tracking and edits. */
struct XlsxTable {
  XlsxTable *next;
  const char *name;
  const Sheet *sheet;
  WorkbookArea area;
  int headers, totals;
  const char **columns;
};

static const char *table_attr(XmlReader *xml, const char *key) {
  return xml_get(xml, XML_NONE, key);
}

void xlsx_read_table(Package *p, Sheet *sheet, XlsxTable **tables) {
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
  XlsxTable *table = workbook_obtain(book, sizeof *table);
  if (!table) {
    return;
  }
  table->name = workbook_text(book, name, strlen(name));
  table->sheet = sheet;
  table->area = a;
  table->headers = h;
  table->totals = t;
  table->columns = workbook_obtain(book, width * sizeof(char *));
  while (!book->failed && xml_child(xml, 1)) {
    if (!xml_is(xml, MAIN, "tableColumns")) {
      continue;
    }
    while (xml_child(xml, 2)) {
      const char *key = table_attr(xml, "name");
      if (!xml_is(xml, MAIN, "tableColumn") || !key || !*key || n >= width) {
        goto invalid;
      }
      table->columns[n++] = workbook_text(book, key, strlen(key));
    }
  }
  if (!book->failed && !xml->problem && n == width) {
    table->next = *tables;
    *tables = table;
    return;
  }
invalid:
  free(table->columns);
  free(table);
}

void xlsx_free_tables(XlsxTable *table) {
  while (table) {
    XlsxTable *next = table->next;
    free(table->columns);
    free(table);
    table = next;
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
static size_t selector(const XlsxTable *table, const char *s, size_t n, int row,
                       XmlText *out) {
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
  formula_append_sheet(&text, table->sheet->name, strlen(table->sheet->name));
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

void xlsx_table_formula(XmlText *out, const XlsxTable *tables, const Sheet *sheet,
                        int row, int col, const char *s, size_t n) {
  size_t start = 0, i = 0;
  while (i < n && tables) {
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
    if ((!at || !strchr("!]", s[at - 1])) && (i == n || !strchr("(!", s[i]))) {
      for (const XlsxTable *t = tables; t; t = t->next) {
        if (implicit
                ? (t->sheet == sheet && row >= t->area.top && row <= t->area.bottom &&
                   col >= t->area.left && col <= t->area.right)
                : same_label(t->name, s + at, i - at)) {
          if (found) {
            found = NULL;
            break;
          }
          found = t;
        }
      }
    }
    if (found) {
      xml_put_bytes(out, s + start, at - start);
      start = at;
      size_t used = selector(found, s + i, n - i, row, out);
      if (used) {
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
}
