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
  const char *style;
  const struct TableStyle *resolved;
  uint32_t accent, dark, light, paired;
  bool builtin;
  bool first, last, rows, cols;
};

static const char *table_attr(XmlReader *xml, const char *key) {
  return xml_get(xml, XML_NONE, key);
}

/* Built-in families repeat in groups of seven (neutral and six accents). */
static int style_index(const char *name) {
  if (!name) {
    return -1;
  }
  const char *families[] = {"TableStyleLight", "TableStyleMedium", "TableStyleDark"};
  const int limits[] = {21, 28, 11};
  for (int i = 0; i < 3; i++) {
    size_t n = strlen(families[i]);
    if (strncmp(name, families[i], n)) {
      continue;
    }
    const char *digits = name + n;
    if (!*digits || *digits == '0' || strspn(digits, "0123456789") != strlen(digits)) {
      return -1;
    }
    int64_t id = xml_integer(digits, 0);
    if (id > 0 && id <= limits[i]) {
      return (i == 0 ? 0 : i == 1 ? 21 : 49) + id - 1;
    }
  }
  return -1;
}

/* ECMA-376 18.8.40/41. Apply by region precedence, independent of XML order.
 * Differential formats only replace properties explicitly present. */
enum {
  WHOLE,
  COL1,
  COL2,
  ROW1,
  ROW2,
  LAST,
  FIRST,
  HEADER_ROW,
  TOTAL_ROW,
  FIRST_HEADER,
  LAST_HEADER,
  FIRST_TOTAL,
  LAST_TOTAL,
  REGION_COUNT
};

static const char *const region_names[] = {
    "wholeTable",      "firstColumnStripe", "secondColumnStripe", "firstRowStripe",
    "secondRowStripe", "lastColumn",        "firstColumn",        "headerRow",
    "totalRow",        "firstHeaderCell",   "lastHeaderCell",     "firstTotalCell",
    "lastTotalCell"};

typedef struct {
  int size;
  const TableFormat *format;
} Region;

typedef struct TableStyle {
  struct TableStyle *next;
  const char *name;
  Region regions[REGION_COUNT];
} TableStyle;

static void *table_data(Loader *loader, size_t bytes) {
  if (!loader_room(loader, bytes)) {
    return NULL;
  }
  void *data = formula_allocate(&loader->book->table_storage, bytes);
  if (data) {
    memset(data, 0, bytes);
  } else {
    loader->book->failed = true;
  }
  return data;
}

/* Excel's gallery groups styles by layout, then by theme accent. Dark 9-11
 * instead pair consecutive accents for the body and header. Keep the resolved
 * theme colors with the table so private ODS round trips need no XLSX theme. */
enum {
  LIGHT_BANDS,
  LIGHT_RULES,
  LIGHT_GRID,
  MEDIUM_ROWS,
  MEDIUM_WHITE,
  MEDIUM_FRAME,
  MEDIUM_GRID,
  DARK_SOLID,
  DARK_PAIR
};

static uint32_t tint_rgb(uint32_t color, int percent) {
  /* Excel's quantized Office theme swatches differ from floating-point HSL
   * by up to two levels. See tests/table_gallery.py for the reference. */
  static const uint32_t swatches[][5] = {
      /* accent, lighter 80%, 60%, 40%, darker 25% */
      {0x5b9bd5, 0xddebf7, 0xbdd7ee, 0x9bc2e6, 0x2f75b5},
      {0xed7d31, 0xfce4d6, 0xf8cbad, 0xf4b084, 0xc65911},
      {0xa5a5a5, 0xededed, 0xdbdbdb, 0xc9c9c9, 0x7b7b7b},
      {0xffc000, 0xfff2cc, 0xffe699, 0xffd966, 0xbf8f00},
      {0x4472c4, 0xd9e1f2, 0xb4c6e7, 0x8ea9db, 0x305496},
      {0x70ad47, 0xe2efda, 0xc6e0b4, 0xa9d08e, 0x548235},
      {0x4f81bd, 0xdce6f1, 0xb8cce4, 0x95b3d7, 0x366092},
  };
  int column = percent == 80    ? 1
               : percent == 60  ? 2
               : percent == 40  ? 3
               : percent == -25 ? 4
                                : 0;
  if (column) {
    for (size_t i = 0; i < sizeof swatches / sizeof *swatches; i++) {
      if (color == swatches[i][0]) {
        return swatches[i][column];
      }
    }
  }
  return xlsx_tinted(color, percent / 100.0);
}

static void preset_fill(TableFormat *f, uint32_t rgb) {
  f->changes |= CHANGE_FILL;
  f->look.has_fill = true;
  f->look.fill = (rgb << 8) | 255;
  f->look.pattern = 1;
}

static void preset_font(TableFormat *f, uint32_t rgb, bool bold) {
  f->changes |= CHANGE_INK | (bold ? CHANGE_BOLD : 0);
  f->look.has_ink = true;
  f->look.ink = (rgb << 8) | 255;
  f->look.bold = bold;
}

static void preset_border(TableFormat *f, int side, int style, uint32_t rgb) {
  f->changes |= CHANGE_BORDERS;
  f->look.borders[side] = (WorkbookBorder){style, (rgb << 8) | 255};
}

/* Build differential formats once on import. Built-ins and user-defined styles
 * then share the same region precedence, edge clipping and direct overrides. */
static TableStyle *preset_style(Loader *loader, XlsxTable *t, int index) {
  TableStyle *style = table_data(loader, sizeof *style);
  TableFormat *formats = table_data(loader, (TOTAL_ROW + 1) * sizeof *formats);
  if (!style || !formats) {
    return NULL;
  }
  for (int i = WHOLE; i <= TOTAL_ROW; ++i) {
    style->regions[i] = (Region){1, &formats[i]};
  }
  TableFormat *all = &formats[WHOLE], *head = &formats[HEADER_ROW],
              *total = &formats[TOTAL_ROW];
  TableFormat *first = &formats[FIRST], *last = &formats[LAST];
  int layout = index / 7;
  bool neutral = index % 7 == 0;
  uint32_t dark = t->dark, light = t->light, accent = t->accent;
  uint32_t pale = neutral ? tint_rgb(light, -15) : tint_rgb(accent, 80);
  uint32_t band = neutral ? tint_rgb(light, -35) : tint_rgb(accent, 60);
  uint32_t line = neutral ? dark : tint_rgb(accent, 40);
  uint32_t ink = layout == LIGHT_BANDS && !neutral ? tint_rgb(accent, -25) : dark;
  if (layout != DARK_PAIR) {
    preset_font(all, ink, false);
  }
  preset_font(first, ink, true);
  if (layout != DARK_PAIR) {
    preset_font(head, ink, true);
  }
  if (layout != MEDIUM_FRAME) {
    preset_font(total, ink, true);
  }
  if (layout == MEDIUM_WHITE || layout == MEDIUM_GRID || layout == DARK_PAIR) {
    preset_fill(all, pale);
    preset_fill(&formats[ROW1], band);
  } else if (layout != LIGHT_RULES && layout != DARK_SOLID) {
    preset_fill(&formats[ROW1], layout == MEDIUM_FRAME ? tint_rgb(light, -15) : pale);
  }
  formats[COL1] = formats[ROW1];
  if (layout == LIGHT_RULES || layout == MEDIUM_ROWS || layout == MEDIUM_WHITE ||
      layout == MEDIUM_FRAME) {
    preset_fill(head, accent);
    preset_font(head, light, true);
    if (layout == MEDIUM_WHITE || layout == MEDIUM_FRAME) {
      *first = *head;
    }
  }
  *last = *first;
  if (layout == LIGHT_RULES || layout == LIGHT_GRID || layout == MEDIUM_ROWS ||
      layout == MEDIUM_GRID || (layout == MEDIUM_FRAME && neutral)) {
    uint32_t frame = layout == MEDIUM_ROWS || layout == MEDIUM_GRID ? line : accent;
    for (int side = WORKBOOK_TOP; side <= WORKBOOK_RIGHT; ++side) {
      preset_border(all, side, 1, frame);
    }
    if (layout != LIGHT_RULES) {
      all->horizontal = all->look.borders[WORKBOOK_TOP];
    }
    if (layout != LIGHT_RULES && layout != MEDIUM_ROWS) {
      all->vertical = all->horizontal;
    }
  }
  switch (layout) {
  case LIGHT_BANDS:
    preset_border(all, WORKBOOK_TOP, 1, accent);
    preset_border(all, WORKBOOK_BOTTOM, 1, accent);
    preset_border(head, WORKBOOK_BOTTOM, 1, accent);
    preset_border(total, WORKBOOK_TOP, 1, accent);
    break;
  case LIGHT_RULES:
    preset_border(&formats[ROW1], WORKBOOK_TOP, 1, accent);
    formats[ROW2] = formats[ROW1];
    preset_border(&formats[COL1], WORKBOOK_LEFT, 1, accent);
    formats[COL2] = formats[COL1];
    preset_border(total, WORKBOOK_TOP, 6, accent);
    break;
  case LIGHT_GRID:
    preset_border(head, WORKBOOK_BOTTOM, 2, accent);
    preset_border(total, WORKBOOK_TOP, 6, accent);
    break;
  case MEDIUM_ROWS:
    preset_border(total, WORKBOOK_TOP, 6, accent);
    break;
  case MEDIUM_WHITE:
    all->changes |= CHANGE_BORDERS;
    all->horizontal = all->vertical = (WorkbookBorder){1, (light << 8) | 255};
    *total = *head;
    preset_border(head, WORKBOOK_BOTTOM, 5, light);
    preset_border(total, WORKBOOK_TOP, 5, light);
    break;
  case MEDIUM_FRAME:
    preset_border(all, WORKBOOK_TOP, 2, dark);
    preset_border(all, WORKBOOK_BOTTOM, 2, dark);
    preset_border(head, WORKBOOK_BOTTOM, 2, dark);
    preset_border(total, WORKBOOK_TOP, 6, dark);
    break;
  case MEDIUM_GRID:
    preset_border(total, WORKBOOK_TOP, 2, accent);
    break;
  case DARK_SOLID:
    preset_font(all, light, false);
    preset_fill(all, neutral ? tint_rgb(dark, 45) : accent);
    preset_fill(&formats[ROW1], tint_rgb(accent, neutral ? 25 : -25));
    formats[COL1] = formats[ROW1];
    *first = formats[ROW1];
    preset_font(first, light, true);
    *last = *first;
    preset_border(first, WORKBOOK_RIGHT, 2, light);
    preset_border(last, WORKBOOK_LEFT, 2, light);
    preset_font(head, light, true);
    preset_fill(head, dark);
    preset_border(head, WORKBOOK_BOTTOM, 2, light);
    preset_font(total, light, true);
    preset_fill(total, tint_rgb(accent, neutral ? 15 : -50));
    preset_border(total, WORKBOOK_TOP, 2, light);
    break;
  case DARK_PAIR:
    preset_font(head, light, false);
    preset_fill(head, t->paired);
    preset_border(total, WORKBOOK_TOP, 6, dark);
    break;
  }
  return style;
}

static WorkbookBorder inside_border(XmlReader *xml, const char *key,
                                    const char *color) {
  int64_t line = xml_integer(table_attr(xml, key), 0),
          rgb = xml_integer(table_attr(xml, color), 0);
  if (line < 1 || line > 13 || rgb < 0 || rgb > UINT32_MAX) {
    return (WorkbookBorder){0};
  }
  return (WorkbookBorder){line, rgb};
}

/* Use the same differential style vocabulary in both writable formats. */
static TableFormat *saved_format(Loader *loader, XmlReader *xml) {
  const char *text = table_attr(xml, "style");
  if (!text) {
    return NULL;
  }
  TableFormat *f = table_data(loader, sizeof *f);
  if (!f) {
    return NULL;
  }
  f->cleared_edges = xml_integer(table_attr(xml, "clearedEdges"), 0) & 255;
  f->horizontal = inside_border(xml, "horizontal", "horizontalColor");
  f->vertical = inside_border(xml, "vertical", "verticalColor");
  XmlReader *reader = workbook_obtain(loader->book, sizeof *reader);
  if (!reader) {
    return NULL;
  }
  XmlText store = {0};
  gnumeric_open(reader, &store, text);
  if (xml_child(reader, 1) && xml_is(reader, GNUMERIC, "Style")) {
    f->look = loader->book->plain;
    f->changes = gnumeric_read_changes(loader->book, reader, &f->look);
    if (f->horizontal.style || f->vertical.style || f->cleared_edges) {
      f->changes |= CHANGE_BORDERS;
    }
  }
  if (reader->problem || store.failed) {
    f = NULL;
  }
  xml_finish(reader);
  free(reader);
  xml_free(&store);
  return f;
}

static TableStyle *read_style(Loader *loader, XmlReader *xml, const XlsxLooks *looks) {
  int depth = xml->depth, space = xml->space;
  const char *name = table_attr(xml, "name");
  if (!name || !*name || !xml_true(table_attr(xml, "table"), true)) {
    return NULL;
  }
  TableStyle *style = table_data(loader, sizeof *style);
  if (!style) {
    return NULL;
  }
  style->name = workbook_text(loader->book, name, strlen(name));
  while (!loader->book->failed && xml_child(xml, depth)) {
    if (!xml_is(xml, space, "tableStyleElement")) {
      continue;
    }
    const char *type = table_attr(xml, "type");
    if (!type) {
      continue;
    }
    int i = 0;
    while (i < REGION_COUNT && strcmp(type, region_names[i])) {
      i++;
    }
    if (i == REGION_COUNT) {
      continue;
    }
    int64_t size = xml_integer(table_attr(xml, "size"), 1);
    Region *region = &style->regions[i];
    region->size = size > 0 && size <= WORKBOOK_ROWS ? size : 1;
    if (!looks) {
      region->format = saved_format(loader, xml);
    } else {
      int64_t id = xml_integer(table_attr(xml, "dxfId"), -1);
      if (id >= 0 && id < looks->overlay_count) {
        TableFormat *f = table_data(loader, sizeof *f);
        if (f) {
          *f = looks->formats[id];
        }
        region->format = f;
      }
    }
  }
  return style;
}

void xlsx_read_table_styles(Package *p, XlsxLooks *looks) {
  int depth = p->xml->depth;
  while (!p->book->failed && xml_child(p->xml, depth)) {
    if (!xml_is(p->xml, MAIN, "tableStyle")) {
      continue;
    }
    TableStyle *style = read_style(p->loader, p->xml, looks);
    if (style) {
      style->next = looks->table_styles;
      looks->table_styles = style;
    }
  }
}

static void put_style(XmlText *out, const TableStyle *style) {
  xml_put(out, "<zt:tableStyle");
  xml_put_attribute(out, "name", style->name);
  xml_put(out, ">");
  for (int i = 0; i < REGION_COUNT; i++) {
    Region region = style->regions[i];
    if (!region.size) {
      continue;
    }
    xml_put(out, "<zt:tableStyleElement");
    xml_put_attribute(out, "type", region_names[i]);
    xml_put_integer(out, "size", region.size);
    const TableFormat *f = region.format;
    if (f) {
      XmlText text = {0};
      gnumeric_put_changes(&text, &f->look, f->changes);
      if (!text.failed) {
        xml_put_attribute(out, "style", text.text);
      } else {
        out->failed = true;
      }
      xml_free(&text);
      if (f->cleared_edges) {
        xml_put_integer(out, "clearedEdges", f->cleared_edges);
      }
      if (f->horizontal.style) {
        xml_put_integer(out, "horizontal", f->horizontal.style);
        xml_put_integer(out, "horizontalColor", f->horizontal.color);
      }
      if (f->vertical.style) {
        xml_put_integer(out, "vertical", f->vertical.style);
        xml_put_integer(out, "verticalColor", f->vertical.color);
      }
    }
    xml_put(out, "/>");
  }
  xml_put(out, "</zt:tableStyle>");
}

static void read_table(Loader *loader, Sheet *sheet, XmlReader *xml,
                       const XlsxLooks *looks) {
  int depth = xml->depth, space = xml->space;
  Workbook *book = loader->book;
  WorkbookArea a;
  const char *name = table_attr(xml, "displayName");
  if (!name) {
    name = table_attr(xml, "name");
  }
  int64_t h = xml_integer(table_attr(xml, "headerRowCount"), 1),
          t = xml_integer(table_attr(xml, "totalsRowCount"), 0);
  if (!xml_is(xml, space, "table") || !name || !*name ||
      !read_area(table_attr(xml, "ref"), &a) || h < 0 || h > 1 || t < 0 || t > 1 ||
      a.bottom - a.top + 1 < h + t) {
    return;
  }
  int width = a.right - a.left + 1, n = 0;
  if (!loader_room(loader, sizeof(XlsxTable) + width * sizeof(char *))) {
    return;
  }
  XlsxTable *table = formula_allocate(&book->table_storage, sizeof *table);
  if (!table) {
    book->failed = true;
    return;
  }
  memset(table, 0, sizeof *table);
  table->name = workbook_text(book, name, strlen(name));
  table->area = a;
  table->headers = h;
  table->totals = t;
  table->columns = formula_allocate(&book->table_storage, width * sizeof(char *));
  if (!table->columns) {
    book->failed = true;
  }
  while (!book->failed && xml_child(xml, depth)) {
    if (!looks && xml_is(xml, TABLE_XML, "tableStyle")) {
      table->resolved = read_style(loader, xml, NULL);
      continue;
    }
    if (xml_is(xml, space, "tableStyleInfo")) {
      const char *style = table_attr(xml, "name");
      if (!style) {
        continue;
      }
      table->style = workbook_text(book, style, strlen(style));
      table->first = xml_true(table_attr(xml, "showFirstColumn"), false);
      table->last = xml_true(table_attr(xml, "showLastColumn"), false);
      table->rows = xml_true(table_attr(xml, "showRowStripes"), false);
      table->cols = xml_true(table_attr(xml, "showColumnStripes"), false);
      int64_t color = xml_integer(table_attr(xml, "accent"), 0);
      if (!looks && color >= 0 && color <= 0xffffff) {
        table->accent = color;
        table->dark = xml_integer(table_attr(xml, "dark"), 0) & 0xffffff;
        table->light = xml_integer(table_attr(xml, "light"), 0xffffff) & 0xffffff;
        table->paired = xml_integer(table_attr(xml, "paired"), color) & 0xffffff;
      }
      continue;
    }
    if (!xml_is(xml, space, "tableColumns")) {
      continue;
    }
    while (xml_child(xml, depth + 1)) {
      const char *key = table_attr(xml, "name");
      if (!xml_is(xml, space, "tableColumn") || !key || !*key || n >= width) {
        return;
      }
      table->columns[n++] = workbook_text(book, key, strlen(key));
    }
  }
  if (!book->failed && !xml->problem && n == width) {
    int index = style_index(table->style);
    if (looks && table->style) {
      for (TableStyle *s = looks->table_styles; s; s = s->next) {
        if (!formula_compare_text(s->name, strlen(s->name), table->style,
                                  strlen(table->style))) {
          table->resolved = s;
          break;
        }
      }
    }
    if (index >= 0 && !table->resolved) {
      if (looks) {
        int slot = index % 7;
        bool pair = index / 7 == DARK_PAIR && slot;
        int theme = pair ? 2 * slot + 2 : slot ? slot + 3 : 0;
        table->accent = looks->theme[theme];
        table->paired = looks->theme[theme + pair];
        table->dark = looks->theme[0];
        table->light = looks->theme[1];
      }
      table->builtin = true;
      table->resolved = preset_style(loader, table, index);
    }
    table->next = sheet->tables;
    sheet->tables = table;
    book->has_tables = true;
    return;
  }
}

void xlsx_read_table(Package *p, Sheet *sheet, const XlsxLooks *looks) {
  if (xml_is(p->xml, MAIN, "table")) {
    read_table(p->loader, sheet, p->xml, looks);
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

bool workbook_table_intersects(const Sheet *sheet, const WorkbookArea *area) {
  for (const XlsxTable *t = sheet->tables; t; t = t->next) {
    if (workbook_areas_meet(&t->area, area)) {
      return true;
    }
  }
  return false;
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

static void apply_region(WorkbookLook *look, const WorkbookLook *base,
                         const WorkbookLook *plain, const TableFormat *f,
                         WorkbookArea area, int row, int col) {
  if (!f) {
    return;
  }
  const WorkbookLook *d = &f->look;
  unsigned changes = f->changes;
  if ((changes & CHANGE_FILL) && !base->has_fill) {
    look->has_fill = d->has_fill;
    look->fill = d->fill;
    look->pattern = d->pattern;
    look->pattern_color = d->pattern_color;
  }
  if ((changes & CHANGE_INK) && !base->has_ink) {
    look->has_ink = true;
    look->ink = d->ink;
  }
  if ((changes & CHANGE_BOLD) && !base->bold) {
    look->bold = d->bold;
  }
  if ((changes & CHANGE_ITALIC) && !base->italic) {
    look->italic = d->italic;
  }
  if ((changes & CHANGE_STRIKE) && !base->strike) {
    look->strike = d->strike;
  }
  if ((changes & CHANGE_UNDERLINE) && !base->underline) {
    look->underline = d->underline;
  }
  if ((changes & CHANGE_SCRIPT) && !base->script) {
    look->script = d->script;
  }
  if ((changes & CHANGE_SIZE) && base->size == plain->size) {
    look->size = d->size;
  }
  if ((changes & CHANGE_FONT) && !strcmp(base->font, plain->font)) {
    look->font = d->font;
  }
  if ((changes & CHANGE_FORMAT) && !strcmp(base->format, plain->format)) {
    look->format = d->format;
  }
  if (!(changes & CHANGE_BORDERS)) {
    return;
  }
  for (int side = 0; side < WORKBOOK_BORDERS; side++) {
    if (base->borders[side].style) {
      continue;
    }
    int edge = side;
    WorkbookBorder line = d->borders[side];
    if ((side == WORKBOOK_TOP && row > area.top) ||
        (side == WORKBOOK_BOTTOM && row < area.bottom)) {
      edge = WORKBOOK_BORDERS;
      line = f->horizontal;
    }
    if ((side == WORKBOOK_LEFT && col > area.left) ||
        (side == WORKBOOK_RIGHT && col < area.right)) {
      edge = WORKBOOK_BORDERS + 1;
      line = f->vertical;
    }
    if (line.style || (f->cleared_edges & (1u << edge))) {
      look->borders[side] = line;
    }
  }
}

/* The stripe's own rectangle determines which edges get outside borders. */
static int stripe_region(const Region *regions, int first, int at, int32_t *start,
                         int32_t *end) {
  int a = regions[first].size ? regions[first].size : 1;
  int b = regions[first + 1].size ? regions[first + 1].size : 1;
  int offset = (at - *start) % (a + b);
  *start = at - offset + (offset < a ? 0 : a);
  int last = *start + (offset < a ? a : b) - 1;
  if (*end > last) {
    *end = last;
  }
  return first + (offset >= a);
}

static void table_look_regions(Workbook *book, const XlsxTable *t, int row, int col,
                        const WorkbookLook *base, WorkbookLook *look) {
  const Region *regions = t->resolved->regions;
  WorkbookArea a = t->area, data = a;
  data.top += t->headers;
  data.bottom -= t->totals;
  bool header = row<data.top, total = row> data.bottom;
  apply_region(look, base, &book->plain, regions[WHOLE].format, a, row, col);
  if (t->cols) {
    WorkbookArea band = a;
    int i = stripe_region(regions, COL1, col, &band.left, &band.right);
    apply_region(look, base, &book->plain, regions[i].format, band, row, col);
  }
  if (t->rows && !header && !total) {
    WorkbookArea band = data;
    int i = stripe_region(regions, ROW1, row, &band.top, &band.bottom);
    apply_region(look, base, &book->plain, regions[i].format, band, row, col);
  }
  WorkbookArea column = {a.top, col, a.bottom, col};
  if (t->last && col == a.right) {
    apply_region(look, base, &book->plain, regions[LAST].format, column, row, col);
  }
  if (t->first && col == a.left) {
    apply_region(look, base, &book->plain, regions[FIRST].format, column, row, col);
  }
  if (header || total) {
    WorkbookArea line = {row, a.left, row, a.right}, cell = {row, col, row, col};
    apply_region(look, base, &book->plain,
                 regions[header ? HEADER_ROW : TOTAL_ROW].format, line, row, col);
    if (col == a.left) {
      apply_region(look, base, &book->plain,
                   regions[header ? FIRST_HEADER : FIRST_TOTAL].format, cell, row, col);
    }
    if (col == a.right) {
      apply_region(look, base, &book->plain,
                   regions[header ? LAST_HEADER : LAST_TOTAL].format, cell, row, col);
    }
  }
}

/* Keep table decoration separate from direct formatting. The same calculation
 * covers blank cells and newly added rows without expanding a large rectangle. */
const WorkbookLook *workbook_table_look(Workbook *book, const Sheet *sheet, int row,
                                        int col, const WorkbookLook *base) {
  for (const XlsxTable *t = sheet->tables; t; t = t->next) {
    WorkbookArea a = t->area;
    if (row < a.top || row > a.bottom || col < a.left || col > a.right ||
        !t->resolved) {
      continue;
    }
    WorkbookLook look = *base;
    table_look_regions(book, t, row, col, base, &look);
    const WorkbookLook *kept = workbook_keep_look(book, &look);
    return kept ? kept : base;
  }
  return base;
}

static void put_binding(XmlText *out, const Formula *f, const Name *name, int row,
                        int col) {
  if (!f || !f->structured) {
    return;
  }
  xml_put(out, "<zt:binding");
  if (name) {
    xml_put_attribute(out, "name", name->name);
    xml_put_integer(out, "local", name->sheet != -1);
  } else {
    xml_put_integer(out, "row", row);
    xml_put_integer(out, "column", col);
  }
  xml_put_integer(out, "originRow", f->row);
  xml_put_integer(out, "originColumn", f->column);
  xml_put_attribute(out, "formula", f->structured);
  xml_put(out, "/>");
}

void put_tables(XmlText *out, const Workbook *book, const Sheet *sheet) {
  if (!book->has_tables) {
    return;
  }
  xml_put(out, "<zt:tables xmlns:zt=\"" TABLE_NAMESPACE "\">");
  for (const XlsxTable *t = sheet->tables; t; t = t->next) {
    xml_put(out, "<zt:table ref=\"");
    put_area(out, &t->area);
    xml_put(out, "\"");
    xml_put_attribute(out, "name", t->name);
    xml_put_integer(out, "headerRowCount", t->headers);
    xml_put_integer(out, "totalsRowCount", t->totals);
    xml_put(out, "><zt:tableColumns>");
    for (int i = 0; i <= t->area.right - t->area.left; i++) {
      xml_put(out, "<zt:tableColumn");
      xml_put_attribute(out, "name", t->columns[i]);
      xml_put(out, "/>");
    }
    xml_put(out, "</zt:tableColumns>");
    if (t->style) {
      xml_put(out, "<zt:tableStyleInfo");
      xml_put_attribute(out, "name", t->style);
      xml_put_integer(out, "accent", t->accent);
      if (t->builtin) {
        xml_put_integer(out, "dark", t->dark);
        xml_put_integer(out, "light", t->light);
        xml_put_integer(out, "paired", t->paired);
      }
      xml_put_integer(out, "showFirstColumn", t->first);
      xml_put_integer(out, "showLastColumn", t->last);
      xml_put_integer(out, "showRowStripes", t->rows);
      xml_put_integer(out, "showColumnStripes", t->cols);
      xml_put(out, "/>");
    }
    if (t->resolved && !t->builtin) {
      put_style(out, t->resolved);
    }
    xml_put(out, "</zt:table>");
  }
  Cursor cursor = workbook_cursor(&sheet->cells, NULL);
  for (Cell *cell; !out->failed && (cell = workbook_next(&cursor));) {
    put_binding(out, cell->formula, NULL, cursor.row, cursor.column);
  }
  for (int i = 0; book->names && i < book->names->count; i++) {
    const Name *name = &book->names->items[i];
    if (name->sheet == sheet->id || (name->sheet == -1 && sheet == book->sheets[0])) {
      put_binding(out, name->formula, name, 0, 0);
    }
  }
  xml_put(out, "</zt:tables>\n");
}

typedef struct TableBinding {
  struct TableBinding *next;
  Sheet *sheet;
  const char *name, *text;
  int home, row, col, r, c;
} TableBinding;

void read_tables(Loader *loader, Sheet *sheet, XmlReader *xml) {
  Workbook *book = loader->book;
  int depth = xml->depth;
  while (!book->failed && xml_child(xml, depth)) {
    if (xml_is(xml, TABLE_XML, "table")) {
      read_table(loader, sheet, xml, NULL);
      continue;
    }
    if (!xml_is(xml, TABLE_XML, "binding")) {
      continue;
    }
    const char *name = table_attr(xml, "name"), *text = table_attr(xml, "formula");
    int64_t row = xml_integer(table_attr(xml, "row"), 0),
            col = xml_integer(table_attr(xml, "column"), 0),
            r = xml_integer(table_attr(xml, "originRow"), -1),
            c = xml_integer(table_attr(xml, "originColumn"), -1);
    if (!text || row < 0 || row >= WORKBOOK_ROWS || col < 0 ||
        col >= WORKBOOK_COLUMNS || r < 0 || r >= WORKBOOK_ROWS || c < 0 ||
        c >= WORKBOOK_COLUMNS) {
      continue;
    }
    if (!loader_room(loader,
                     sizeof(TableBinding) + strlen(text) + (name ? strlen(name) : 0))) {
      return;
    }
    TableBinding *b = formula_allocate(&book->table_storage, sizeof *b);
    if (!b) {
      book->failed = true;
      return;
    }
    *b = (TableBinding){loader->bindings,
                        sheet,
                        name ? workbook_text(book, name, strlen(name)) : NULL,
                        workbook_text(book, text, strlen(text)),
                        xml_true(table_attr(xml, "local"), false) ? sheet->id : -1,
                        row,
                        col,
                        r,
                        c};
    loader->bindings = b;
  }
}

/* Later sheets can supply the table. Only restore a selector when it still
 * describes the native formula, since an external editor may have changed it. */
void restore_table_bindings(Loader *loader) {
  Workbook *book = loader->book;
  for (TableBinding *b = loader->bindings; b && !book->failed; b = b->next) {
    Formula **slot = NULL;
    if (b->name) {
      for (int i = 0; book->names && i < book->names->count; i++) {
        Name *n = &book->names->items[i];
        if (n->sheet == b->home && !strcmp(n->name, b->name)) {
          slot = &n->formula;
          break;
        }
      }
    } else {
      Cell *cell = workbook_find(&b->sheet->cells, b->row, b->col);
      if (cell) {
        slot = &cell->formula;
      }
    }
    if (!slot || !*slot) {
      continue;
    }
    Formula *old = *slot,
            *next = workbook_table_formula(book, b->name ? NULL : b->sheet, b->text,
                                           strlen(b->text), b->r, b->c, old->array);
    if (!next) {
      continue;
    }
    FormulaMark mark = formula_mark(&book->arena);
    FormulaText a = {.arena = &book->arena}, z = {.arena = &book->arena};
    formula_relocate(old->tree->tree, 0, 0, &a);
    formula_relocate(next->tree->tree, old->row - next->row, old->column - next->column,
                     &z);
    if (!a.failed && !z.failed && a.length && a.length == z.length &&
        !memcmp(a.text, z.text, a.length)) {
      *slot = next;
      workbook_drop_formula(old);
    } else {
      workbook_drop_formula(next);
    }
    formula_release(&book->arena, mark);
  }
}
