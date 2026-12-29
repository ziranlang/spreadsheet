#include "xlsx.h"
#include "pivots.h"
#include "../zip/archive.h"
#include "../zip/build.h"

#include <stdio.h>

/* ECMA-376 part 2 (Open Packaging Conventions) and part 1 sections 18.2,
 * 18.3 and 18.17. Write only the subset whose complete package we can reproduce.
 * Never evaluate a formula or export a host-supplied cached result here. */
#define MAIN_NS "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
#define OFFICE_NS "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define RELS                                                                           \
  "<Relationships "                                                                    \
  "xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
#define MIME "application/vnd.openxmlformats-officedocument.spreadsheetml."
#define ROOT_RELS                                                                      \
  RELS "<Relationship Id=\"rId1\" Type=\"" OFFICE_NS                                   \
       "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>"

static bool fits(int row, int col) {
  return row >= 0 && row < 1048576 && col >= 0 && col < 16384;
}

/* 22.9.2.19 ST_Xstring. Escape a literal escape prefix before the reader
 * interprets it. Reject characters XML would discard. */
static void inline_text(XmlText *out, const char *text, size_t length) {
  /* A plain ASCII field needs one scan for the character limit, XML markup
   * and literal ST_Xstring escapes. Keep the full Unicode checks below. */
  if (length <= 32767) {
    size_t at = 0;
    while (at < length) {
      unsigned char c = (unsigned char)text[at];
      if (c < 32 || c >= 128 || c == '&' || c == '<' || c == '>' || c == '_') {
        break;
      }
      at++;
    }
    if (at == length) {
      xml_put_bytes(out, text, length);
      return;
    }
  }
  if (!xml_fits(text, length, 32767)) {
    out->failed = true;
    return;
  }
  size_t start = 0;
  for (size_t i = 0; i + 6 < length; i++) {
    if (text[i] == '_' && (text[i + 1] == 'x' || text[i + 1] == 'X') &&
        text[i + 6] == '_' && strspn(text + i + 2, "0123456789abcdefABCDEF") == 4) {
      xml_put_text(out, text + start, i - start);
      xml_put(out, "_x005F_");
      start = i + 1;
    }
  }
  xml_put_text(out, text + start, length - start);
}

static void write_cell(Workbook *book, XmlText *out, const Cursor *at, const Cell *cell,
                       const char *row) {
  const Value *v = &cell->value;
  if (cell->part || cell->marks || cell->saved || !fits(at->row, at->column)) {
    out->failed = true;
    return;
  }
  /* A through XFD fit in three letters. Reuse the row digits for every cell. */
  char letters[3];
  size_t start = sizeof letters;
  for (int col = at->column + 1; col; col = (col - 1) / 26) {
    letters[--start] = (char)('A' + (col - 1) % 26);
  }
  xml_put(out, "<c r=\"");
  xml_put_bytes(out, letters + start, sizeof letters - start);
  xml_put(out, row);
  if (cell->formula) {
    FormulaMark mark = formula_mark(&book->arena);
    FormulaText f = {0};
    f.arena = &book->arena;
    workbook_formula_text(cell, at->row, at->column, &f);
    if (f.failed || f.length < 2 || f.text[0] != '=' ||
        !xml_fits(f.text + 1, f.length - 1, 8192) || memchr(f.text, '|', f.length) ||
        memchr(f.text, '[', f.length)) {
      out->failed = true;
    } else {
      xml_put(out, "><f>");
      xml_put_text(out, f.text + 1, f.length - 1);
      xml_put(out, "</f>");
    }
    formula_release(&book->arena, mark);
  } else if (v->kind == FORMULA_TEXT) {
    xml_put(out, " t=\"inlineStr\"><is><t xml:space=\"preserve\">");
    inline_text(out, v->as.text, v->length);
    xml_put(out, "</t></is>");
  } else if (v->kind == FORMULA_NUMBER && isfinite(v->as.number)) {
    char number[FORMULA_NUMBER_TEXT];
    formula_number_text(v->as.number, number);
    xml_put(out, "><v>");
    xml_put(out, number);
    xml_put(out, "</v>");
  } else if (v->kind == FORMULA_LOGICAL) {
    xml_put(out, v->as.logical ? " t=\"b\"><v>1</v>" : " t=\"b\"><v>0</v>");
  } else if (v->kind == FORMULA_ERROR) {
    xml_put(out, " t=\"e\"><v>");
    xml_put(out, formula_error_text(v->error));
    xml_put(out, "</v>");
  } else {
    out->failed = true;
  }
  xml_put(out, "</c>");
}

/* Only the defaults emitted by the native Gnumeric and ODS writers can be
 * elided during conversion. Unknown printing, view or style data still blocks it. */
static bool default_view(const Sheet *sheet) {
  const char *layout = "<gnm:SheetLayout TopLeft=\"A1\"/>";
  const char *selection =
      "<gnm:Selections CursorCol=\"0\" CursorRow=\"0\"><gnm:Selection startCol=\"0\" "
      "startRow=\"0\" endCol=\"0\" endRow=\"0\"/></gnm:Selections>";
  const char *outline = " OutlineSymbolsBelow=\"1\" OutlineSymbolsRight=\"1\"";
  const char *attrs = sheet->attributes;
  if (attrs && !strncmp(attrs, outline, strlen(outline))) {
    attrs += strlen(outline);
  }
  if (attrs && *attrs &&
      strcmp(attrs, " DisplayFormulas=\"0\" HideZero=\"0\" HideGrid=\"0\" "
                    "HideColHeader=\"0\" HideRowHeader=\"0\" DisplayOutlines=\"1\"")) {
    return false;
  }
  if (sheet->after) {
    if (strncmp(sheet->after, layout, strlen(layout))) {
      return false;
    }
    const char *tail = sheet->after + strlen(layout);
    if (*tail && strcmp(tail, selection)) {
      return false;
    }
  }
  if (sheet->before) {
    Printing defaults;
    printing_start(&defaults);
    defaults.no_notes = true;
    for (int i = 0; i < 2; i++) {
      XmlText text = {0};
      defaults.paper = i ? "iso_a4" : NULL;
      gnumeric_put_printing(&text, &defaults);
      bool match = !text.failed && text.text && !strcmp(text.text, sheet->before);
      xml_free(&text);
      if (match) {
        return true;
      }
    }
    return false;
  }
  return true;
}

static bool worksheet(Workbook *book, Sheet *sheet, XmlText *out, bool converting) {
  if (sheet->objects || sheet->incomplete_pivots || sheet->tables || sheet->visuals ||
      sheet->filtered || sheet->looks || sheet->columns || sheet->rows ||
      sheet->tab_color || sheet->tab_text ||
      (sheet->column_size && sheet->column_size != 48) ||
      (converting ? ((sheet->row_size && sheet->row_size != 16.5) ||
                     (sheet->zoom && sheet->zoom != 1) || !default_view(sheet))
                  : (sheet->pivots || sheet->row_size || sheet->zoom || sheet->after ||
                     (sheet->attributes && *sheet->attributes) ||
                     (sheet->before && !book->xlsx_source)))) {
    return false;
  }
  xml_put(out, "<worksheet xmlns=\"" MAIN_NS "\"><sheetData>");
  Cursor at = workbook_cursor(&sheet->cells, NULL);
  char row[16];
  int previous = -1;
  for (const Cell *cell; !out->failed && (cell = workbook_next(&at));) {
    if (previous != at.row) {
      if (previous >= 0) {
        xml_put(out, "</row>");
      }
      snprintf(row, sizeof row, "%d\"", (int)at.row + 1);
      xml_put(out, "<row r=\"");
      xml_put(out, row);
      xml_put(out, ">");
      previous = at.row;
    }
    write_cell(book, out, &at, cell, row);
  }
  if (previous >= 0) {
    xml_put(out, "</row>");
  }
  xml_put(out, "</sheetData>");
  const Merges *merges = sheet->merges;
  if (merges && merges->count) {
    xml_put(out, "<mergeCells");
    xml_put_integer(out, "count", merges->count);
    xml_put(out, ">");
    for (int i = 0; i < merges->count; i++) {
      const WorkbookArea *area = workbook_merge_at(merges, i);
      if (!fits(area->bottom, area->right)) {
        return false;
      }
      xml_put(out, "<mergeCell ref=\"");
      put_area(out, area);
      xml_put(out, "\"/>");
    }
    xml_put(out, "</mergeCells>");
  }
  xml_put(out, "</worksheet>");
  return !out->failed;
}

static void part(ZiranZipBuild *zip, const char *name, XmlText *xml) {
  if (xml->failed) {
    zip->failed = 1;
  }
  if (!zip->failed) {
    ziran_zip_add(zip, name, xml->text, xml->length, 6);
  }
  xml_free(xml);
}

static unsigned char *edit_package(Workbook *book, size_t *length);
static bool write_pivots(Workbook *book, ZiranZipBuild *zip, XmlText *types,
                         XmlText *sheets, XmlText *links, size_t total);

unsigned char *workbook_write_xlsx(Workbook *book, size_t *length) {
  if (book->xlsx_baseline) {
    return edit_package(book, length);
  }
  bool converting = false;
  for (int i = 0; i < book->sheet_count; i++) {
    converting |= !book->xlsx_source && book->sheets[i]->pivots != NULL;
  }
  if (book->xlsx_blocked || book->xlsx_omissions || book->names ||
      (book->before &&
       (!converting ||
        strcmp(book->before,
               "<office:document-meta "
               "office:version=\"1.2\"><office:meta><meta:generator>Ziran</"
               "meta:generator></office:meta></office:document-meta>"))) ||
      (book->after &&
       (!converting || strcmp(book->after, "<gnm:UIData SelectedTab=\"0\"/>"))) ||
      book->sheet_count < 1 || book->sheet_count > 65531) {
    return NULL;
  }
  ZiranZipBuild zip = {0};
  XmlText types = {0}, sheets = {0}, links = {0};
  ziran_zip_add(&zip, "_rels/.rels", ROOT_RELS, sizeof(ROOT_RELS) - 1, 0);
  xml_put(
      &types,
      "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
      "<Default Extension=\"rels\" "
      "ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
      "<Override PartName=\"/xl/workbook.xml\" ContentType=\"" MIME
      "sheet.main+xml\"/>");
  xml_put(&sheets,
          "<workbook xmlns=\"" MAIN_NS "\" xmlns:r=\"" OFFICE_NS "\"><workbookPr");
  xml_put_integer(&sheets, "date1904", book->from_1904);
  xml_put(&sheets, "/><sheets>");
  xml_put(&links, RELS);
  bool visible = false;
  size_t total = 0;
  for (int i = 0; !zip.failed && i < book->sheet_count; i++) {
    Sheet *sheet = book->sheets[i];
    const char *name = sheet->name;
    size_t n = strlen(name);
    if (!n || !xml_fits(name, n, 31) || strpbrk(name, "[]:*?/\\\r\n\t") ||
        name[0] == '\'' || name[n - 1] == '\'') {
      zip.failed = 1;
      break;
    }
    char path[64], id[32];
    snprintf(path, sizeof path, "/xl/worksheets/sheet%d.xml", i + 1);
    snprintf(id, sizeof id, "rId%d", i + 1);
    xml_put(&types, "<Override");
    xml_put_attribute(&types, "PartName", path);
    xml_put(&types, " ContentType=\"" MIME "worksheet+xml\"/>");
    xml_put(&links, "<Relationship Type=\"" OFFICE_NS "/worksheet\"");
    xml_put_attribute(&links, "Id", id);
    xml_put_attribute(&links, "Target", path + 4);
    xml_put(&links, "/>");
    xml_put(&sheets, "<sheet");
    xml_put_attribute(&sheets, "name", name);
    xml_put_integer(&sheets, "sheetId", i + 1);
    xml_put_attribute(&sheets, "r:id", id);
    if (!sheet->visible) {
      xml_put_attribute(&sheets, "state", sheet->secret ? "veryHidden" : "hidden");
    }
    visible |= sheet->visible;
    xml_put(&sheets, "/>");
    XmlText body = {0};
    if (!worksheet(book, sheet, &body, converting) || body.length > 500000000 - total) {
      zip.failed = 1;
    }
    total += body.length;
    part(&zip, path + 1, &body);
  }
  xml_put(&sheets, "</sheets><calcPr fullCalcOnLoad=\"1\"");
  xml_put_integer(&sheets, "iterate", book->iterate);
  xml_put_integer(&sheets, "iterateCount", book->iterations);
  xml_put_number(&sheets, "iterateDelta", book->tolerance);
  xml_put(&sheets, "/>");
  if (!zip.failed && converting &&
      !write_pivots(book, &zip, &types, &sheets, &links, total)) {
    zip.failed = 1;
  }
  xml_put(&sheets, "</workbook>");
  xml_put(&links, "</Relationships>");
  xml_put(&types, "</Types>");
  if (!visible) {
    zip.failed = 1;
  }
  part(&zip, "xl/workbook.xml", &sheets);
  part(&zip, "xl/_rels/workbook.xml.rels", &links);
  part(&zip, "[Content_Types].xml", &types);
  return ziran_zip_build(&zip, length);
}

/* Unknown relationships, extension elements and even ZIP comments may have no
 * representation in the model. Only enable regeneration when the complete input
 * can be reproduced byte for byte. The first stored part is a cheap exclusion
 * for foreign files, never proof of safety. */
bool xlsx_reproducible(Workbook *book, const unsigned char *bytes, size_t length) {
  size_t offset = 30 + sizeof("_rels/.rels") - 1;
  if (length < offset + sizeof(ROOT_RELS) - 1 ||
      memcmp(bytes + offset, ROOT_RELS, sizeof(ROOT_RELS) - 1)) {
    return false;
  }
  size_t size = 0;
  unsigned char *encoded = workbook_write_xlsx(book, &size);
  bool same = encoded && size == length && !memcmp(encoded, bytes, size);
  free(encoded);
  return same;
}

/* ECMA-376 part 1, 18.3.1.4 (c), 18.3.1.96 (v) and 18.4 (strings).
 * Replace one scalar leaf, adding xml:space only when the new text needs it.
 * Keep style, namespaces and every other byte of the worksheet intact. */
static bool replace_value(XmlReader *xml, XmlText *out, size_t *copied, const Cell *old,
                          const Cell *cell) {
  if (!cell || !old || cell->formula || old->formula || cell->part || old->part ||
      cell->marks || old->marks || cell->value.kind != old->value.kind) {
    return false;
  }
  const Value *v = &cell->value;
  const char *type = xml_get(xml, XML_NONE, "t");
  if (xml->attribute_count != 1 + !!type + !!xml_get(xml, XML_NONE, "s")) {
    return false;
  }
  bool text = v->kind == FORMULA_TEXT;
  if (text) {
    if (!type || strcmp(type, "inlineStr") || !xml_child(xml, 4) ||
        !xml_is(xml, MAIN, "is") || !xml_child(xml, 5) || !xml_is(xml, MAIN, "t")) {
      return false;
    }
  } else {
    if (v->kind == FORMULA_NUMBER
            ? (!isfinite(v->as.number) || (type && strcmp(type, "n")))
            : (v->kind != FORMULA_LOGICAL || !type || strcmp(type, "b"))) {
      return false;
    }
    if (!xml_child(xml, 4) || !xml_is(xml, MAIN, "v")) {
      return false;
    }
  }
  bool preserve = text && v->length &&
                  (strchr(" \t\r\n", v->as.text[0]) ||
                   strchr(" \t\r\n", v->as.text[v->length - 1]));
  /* Only replace the quoted value. Namespace declarations, other attributes
   * and even the original quote style stay intact. */
  if (preserve && xml->space_start) {
    const char *space = xml->store.text + xml->space_value;
    if (!strcmp(space, "default")) {
      xml_put_bytes(out, (const char *)xml->bytes + *copied,
                    xml->space_start - *copied);
      xml_put(out, "preserve");
      *copied = xml->space_end;
    } else if (strcmp(space, "preserve")) {
      return false;
    }
    preserve = false;
  }
  size_t start = xml->at;
  if (xml_next(xml) != XML_TEXT || xml->bytes[start] == '<') {
    return false;
  }
  size_t end = xml->at;
  if (xml_next(xml) != XML_CLOSE || (text && xml_child(xml, 5)) || xml_child(xml, 4) ||
      xml->problem) {
    return false;
  }
  if (preserve) {
    xml_put_bytes(out, (const char *)xml->bytes + *copied, start - 1 - *copied);
    xml_put(out, " xml:space=\"preserve\">");
  } else {
    xml_put_bytes(out, (const char *)xml->bytes + *copied, start - *copied);
  }
  if (text) {
    inline_text(out, v->as.text, v->length);
  } else if (v->kind == FORMULA_LOGICAL) {
    xml_put(out, v->as.logical ? "1" : "0");
  } else {
    char number[FORMULA_NUMBER_TEXT];
    formula_number_text(v->as.number, number);
    xml_put(out, number);
  }
  *copied = end;
  return !out->failed;
}

static void count_edit(void *state, int32_t row, int32_t column) {
  (void)row;
  (void)column;
  (*(size_t *)state)++;
}

/* Count model differences independently so a missing, repeated or ambiguous
 * cell cannot cause a successful partial save. Refuse cached formula results
 * which could become stale on any sheet, including unedited ones. */
static bool edit_sheet(XmlReader *xml, XmlText *out, const Sheet *old,
                       const Sheet *sheet) {
  size_t remaining = 0, copied = 0;
  workbook_differences(&old->cells, &sheet->cells, count_edit, &remaining);
  if (!xml_child(xml, 0) || !xml_is(xml, MAIN, "worksheet")) {
    return false;
  }
  bool data = false;
  int row = -1, col = -1;
  while (xml_child(xml, 1)) {
    if (!xml_is(xml, MAIN, "sheetData")) {
      continue;
    }
    if (data) {
      return false;
    }
    data = true;
    while (xml_child(xml, 2)) {
      if (!xml_is(xml, MAIN, "row")) {
        return false;
      }
      while (xml_child(xml, 3)) {
        WorkbookArea a;
        if (!xml_is(xml, MAIN, "c") || !read_area(xml_get(xml, XML_NONE, "r"), &a) ||
            a.top != a.bottom || a.left != a.right || a.top < row ||
            (a.top == row && a.left <= col)) {
          return false;
        }
        row = a.top;
        col = a.left;
        Cell *before = workbook_find(&old->cells, row, col),
             *now = workbook_find(&sheet->cells, row, col);
        if (before != now) {
          if (!remaining || !replace_value(xml, out, &copied, before, now)) {
            return false;
          }
          remaining--;
        } else {
          bool formula = false, value = false;
          while (xml_child(xml, 4)) {
            if (xml_is(xml, MAIN, "f")) {
              formula = true;
            }
            if (xml_is(xml, MAIN, "v")) {
              size_t n = 0;
              xml_content(xml, &n);
              if (n) {
                value = true;
              }
            }
          }
          if (formula && value) {
            return false;
          }
        }
      }
    }
  }
  if (!data || remaining || xml->problem) {
    return false;
  }
  xml_put_bytes(out, (const char *)xml->bytes + copied, xml->length - copied);
  return !out->failed;
}

static bool same_layout(const Sheet *a, const Sheet *b) {
  return a->id == b->id && a->name == b->name && a->visible == b->visible &&
         a->secret == b->secret && a->tab_color == b->tab_color &&
         a->tab_text == b->tab_text && a->row_size == b->row_size &&
         a->column_size == b->column_size && a->zoom == b->zoom &&
         a->attributes == b->attributes && a->before == b->before &&
         a->after == b->after && a->looks == b->looks && a->rows == b->rows &&
         a->columns == b->columns && a->merges == b->merges &&
         a->objects == b->objects && a->visuals == b->visuals &&
         a->pivots == b->pivots && a->tables == b->tables;
}

/* ECMA-376 §18.10. A fixed report may change its data cells, but never
 * its captions, skipped entries or source headers. */
static bool pivot_safe(Workbook *book, const Pivot *p, int at) {
  if (p->partial || p->moved || !p->sheet || !p->cache_path) {
    return false;
  }
  int source = workbook_find_sheet(book, p->sheet, strlen(p->sheet));
  if (source < 0 || p->fields.count != p->source.right - p->source.left + 1) {
    return false;
  }
  const Sheet *before = book->xlsx_baseline->sheets[source];
  Cursor input = workbook_cursor(&book->sheets[source]->cells, &p->source);
  for (Cell *cell; (cell = workbook_next(&input));) {
    if (cell->formula || cell->part) {
      return false;
    }
    if (cell != workbook_find(&before->cells, input.row, input.column)) {
      const Field *field = &AT(p->fields, Field, input.column - p->source.left);
      if (input.row == p->source.top || field->group || field->derived) {
        return false;
      }
    }
  }
  Cursor report = workbook_cursor(&book->sheets[at]->cells, &p->area);
  for (Cell *cell; (cell = workbook_next(&report));) {
    if (cell == workbook_find(&book->xlsx_baseline->sheets[at]->cells, report.row,
                              report.column)) {
      continue;
    }
    int r = report.row - p->area.top - p->rows.offset;
    int c = report.column - p->area.left - p->columns.offset;
    if (r < 0 || c < 0 ||
        (p->rows.entries.count
             ? r >= p->rows.entries.count || AT(p->rows.entries, Entry, r).skip
             : r != 0) ||
        (p->columns.entries.count
             ? c >= p->columns.entries.count || AT(p->columns.entries, Entry, c).skip
             : c != 0)) {
      return false;
    }
  }
  return pivot_matches(book, p, at, source);
}

static bool same_value(const Value *a, const Value *b) {
  if (a->kind != b->kind) {
    return false;
  }
  if (a->kind == FORMULA_TEXT) {
    return a->length == b->length && !memcmp(a->as.text, b->as.text, a->length);
  }
  return a->kind == FORMULA_EMPTY ||
         (a->kind == FORMULA_NUMBER && a->as.number == b->as.number) ||
         (a->kind == FORMULA_LOGICAL && a->as.logical == b->as.logical);
}

/* Retain the qualified element name. Local namespace declarations cannot
 * be dropped when replacing the attributes of a simple leaf. */
static bool begin_leaf(XmlReader *xml, XmlText *out, size_t copied) {
  if (!xml->empty || xml->declared_count != xml->open[xml->depth - 1].declared) {
    return false;
  }
  size_t start = xml->at;
  while (start > copied && xml->bytes[start - 1] != '<') {
    start--;
  }
  if (start <= copied) {
    return false;
  }
  while (start < xml->at && !strchr(" \t\r\n", xml->bytes[start])) {
    start++;
  }
  if (start == xml->at) {
    return false;
  }
  xml_put_bytes(out, (const char *)xml->bytes + copied, start - copied);
  return !out->failed;
}

/* ECMA-376 §18.10 sharedItems. Numeric columns stored inline in records
 * can still carry range and integer hints in the definition. */
static bool edit_cache(Workbook *book, const Pivot *p, XmlReader *xml, XmlText *out) {
  int source = workbook_find_sheet(book, p->sheet, strlen(p->sheet));
  const Cells *base = &book->xlsx_baseline->sheets[source]->cells;
  const Cells *cells = &book->sheets[source]->cells;
  size_t copied = 0;
  int f = 0;
  if (!xml_child(xml, 0) || !xml_is(xml, MAIN, "pivotCacheDefinition")) {
    return false;
  }
  while (xml_child(xml, 1)) {
    if (!xml_is(xml, MAIN, "cacheFields")) {
      continue;
    }
    while (xml_child(xml, 2)) {
      if (!xml_is(xml, MAIN, "cacheField") || f >= p->fields.count) {
        return false;
      }
      const Field *field = &AT(p->fields, Field, f);
      int col = p->source.left + f++;
      if (!field->statistics) {
        continue;
      }
      WorkbookArea range = {p->source.top + 1, col, p->source.bottom, col};
      Cursor cursor = workbook_cursor(cells, &range);
      bool changed = false, integer = true, numeric = true;
      double low = INFINITY, high = -INFINITY;
      for (Cell *cell; (cell = workbook_next(&cursor));) {
        changed |= cell != workbook_find(base, cursor.row, col);
        if (cell->value.kind != FORMULA_NUMBER) {
          numeric = false;
          continue;
        }
        double n = cell->value.as.number;
        if (n < low) {
          low = n;
        }
        if (n > high) {
          high = n;
        }
        integer &= floor(n) == n;
      }
      if (!changed) {
        continue;
      }
      if (!numeric || field->shared.count || !xml_child(xml, 3) ||
          !xml_is(xml, MAIN, "sharedItems") || xml_get(xml, XML_NONE, "minDate") ||
          xml_get(xml, XML_NONE, "maxDate") || !begin_leaf(xml, out, copied)) {
        return false;
      }
      for (int i = 0; i < xml->attribute_count; i++) {
        const XmlAttribute *attr = &xml->attributes[i];
        if (attr->space != XML_NONE) {
          return false;
        }
        const char *key = xml->store.text + attr->name;
        if (!strcmp(key, "minValue")) {
          xml_put_number(out, key, low);
        } else if (!strcmp(key, "maxValue")) {
          xml_put_number(out, key, high);
        } else if (!strcmp(key, "containsInteger")) {
          xml_put_integer(out, key, integer);
        } else {
          xml_put_attribute(out, key, xml->store.text + attr->value);
        }
      }
      xml_put(out, "/>");
      copied = xml->at;
      if (xml_child(xml, 3)) {
        return false;
      }
    }
  }
  xml_put_bytes(out, (const char *)xml->bytes + copied, xml->length - copied);
  return f == p->fields.count && !xml->problem && !out->failed;
}

/* Validate every record against the imported source. Keep shared-item order
 * stable because field and axis items refer to those indices. Replace only
 * simple leaves, retaining the original element name and namespace prefix. */
static bool edit_records(Workbook *book, const Pivot *p, XmlReader *xml, XmlText *out) {
  int source = workbook_find_sheet(book, p->sheet, strlen(p->sheet));
  const Cells *base = &book->xlsx_baseline->sheets[source]->cells;
  const Cells *cells = &book->sheets[source]->cells;
  size_t copied = 0;
  int row = p->source.top;
  if (!xml_child(xml, 0) || !xml_is(xml, MAIN, "pivotCacheRecords")) {
    return false;
  }
  while (xml_child(xml, 1)) {
    if (!xml_is(xml, MAIN, "r") || ++row > p->source.bottom) {
      return false;
    }
    int col = p->source.left;
    while (xml_child(xml, 2)) {
      if (col > p->source.right || !xml->empty) {
        return false;
      }
      const Field *field = &AT(p->fields, Field, col - p->source.left);
      Cell *old = workbook_find(base, row, col), *now = workbook_find(cells, row, col);
      col++;
      const char *v = xml_get(xml, XML_NONE, "v");
      if (!old && !now && xml_is(xml, MAIN, "m") && !v) {
        continue;
      }
      if (!old || !now || !v || xml->attribute_count != 1) {
        return false;
      }
      const Value *a = &old->value, *b = &now->value;
      int index = -1;
      if (xml_is(xml, MAIN, "x")) {
        int64_t k = xml_integer(v, -1);
        if (k < 0 || k >= field->shared.count ||
            !same_value(a, &AT(field->shared, Value, k))) {
          return false;
        }
        if (old == now) {
          continue;
        }
        for (int j = 0; j < field->shared.count; j++) {
          if (same_value(b, &AT(field->shared, Value, j))) {
            index = j;
            break;
          }
        }
        if (index < 0) {
          return false;
        }
      } else if (xml_is(xml, MAIN, "n")) {
        if (a->kind != FORMULA_NUMBER || a->as.number != xml_number(v, NAN)) {
          return false;
        }
      } else if (xml_is(xml, MAIN, "s")) {
        if (a->kind != FORMULA_TEXT || strlen(v) != a->length ||
            memcmp(v, a->as.text, a->length)) {
          return false;
        }
      } else if (xml_is(xml, MAIN, "b")) {
        if (a->kind != FORMULA_LOGICAL ||
            (a->as.logical ? strcmp(v, "true") && strcmp(v, "1")
                           : strcmp(v, "false") && strcmp(v, "0"))) {
          return false;
        }
      } else {
        return false;
      }
      if (old == now) {
        continue;
      }
      if (b->kind != a->kind || (index < 0 && field->shared.count)) {
        return false;
      }
      if (!begin_leaf(xml, out, copied)) {
        return false;
      }
      if (index >= 0) {
        xml_put_integer(out, "v", index);
      } else if (b->kind == FORMULA_NUMBER) {
        xml_put_number(out, "v", b->as.number);
      } else if (b->kind == FORMULA_LOGICAL) {
        xml_put_attribute(out, "v", b->as.logical ? "1" : "0");
      } else {
        xml_put_attribute(out, "v", b->as.text);
      }
      xml_put(out, "/>");
      copied = xml->at;
    }
    if (col != p->source.right + 1) {
      return false;
    }
  }
  xml_put_bytes(out, (const char *)xml->bytes + copied, xml->length - copied);
  return row == p->source.bottom && !xml->problem && !out->failed;
}

/* The writer also rejects Unicode case aliases. Keep the ZIP reader's
 * exact-name index intact for resolving the imported relationships. */
static int compare_parts(const void *left, const void *right) {
  const char *const *a = left, *const *b = right;
  return formula_compare_text(*a, strlen(*a), *b, strlen(*b));
}

static bool unique_parts(const ZiranZipArchive *src) {
  const char *names[ZIRAN_ZIP_ENTRY_LIMIT];
  for (size_t i = 0; i < src->count; i++) {
    names[i] = src->entries[i].name;
  }
  qsort(names, src->count, sizeof *names, compare_parts);
  for (size_t i = 1; i < src->count; i++) {
    if (!compare_parts(&names[i - 1], &names[i])) {
      return false;
    }
  }
  return true;
}

typedef struct {
  int sheet; /* One-based. Zero means this part is not a worksheet. */
  const Pivot *cache, *records;
} EditPart;

static bool map_edits(Workbook *book, const ZiranZipArchive *src, EditPart *parts) {
  for (int i = 0; i < book->sheet_count; i++) {
    const Sheet *sheet = book->sheets[i];
    const char *path = sheet->xlsx_part;
    size_t index = ziran_zip_find(src, path + (*path == '/'));
    if (index == src->count || parts[index].sheet) {
      return false;
    }
    parts[index].sheet = i + 1;
    for (const Pivot *p = sheet->pivots; p; p = p->next) {
      if (!pivot_safe(book, p, i)) {
        return false;
      }
      path = p->cache_path;
      index = ziran_zip_find(src, path + (*path == '/'));
      if (index == src->count) {
        return false;
      }
      parts[index].cache = p;
      if (p->records_path) {
        path = p->records_path;
        index = ziran_zip_find(src, path + (*path == '/'));
        if (index == src->count ||
            (parts[index].records &&
             strcmp(parts[index].records->cache_path, p->cache_path))) {
          return false;
        }
        parts[index].records = p;
      }
    }
  }
  return true;
}

/* OPC part 2. Follow the importer's actual relationship targets, never
 * guessed sheet numbers. Verify every payload's CRC before repackaging. */
static unsigned char *edit_package(Workbook *book, size_t *length) {
  WorkbookStep *base = book->xlsx_baseline;
  if (book->xlsx_omissions || base->count != book->sheet_count ||
      base->names != book->names || base->from_1904 != book->from_1904) {
    return NULL;
  }
  size_t changes = 0;
  for (int i = 0; i < base->count; i++) {
    Sheet *sheet = book->sheets[i];
    if (!sheet->xlsx_part || !same_layout(base->sheets[i], sheet)) {
      return NULL;
    }
    workbook_differences(&base->sheets[i]->cells, &sheet->cells, count_edit, &changes);
  }
  if (!changes) {
    unsigned char *bytes = malloc(book->xlsx_length);
    if (bytes) {
      memcpy(bytes, book->xlsx_bytes, book->xlsx_length);
      *length = book->xlsx_length;
    }
    return bytes;
  }
  ZiranZipArchive src = {0};
  ZiranZipBuild dst = {0};
  XmlReader *xml = malloc(sizeof *xml);
  EditPart *parts = NULL;
  if (!xml || !ziran_zip_parse(&src, book->xlsx_bytes, book->xlsx_length) ||
      !unique_parts(&src)) {
    dst.failed = 1;
  } else {
    parts = calloc(src.count, sizeof *parts);
    dst.failed = !parts || !map_edits(book, &src, parts);
  }
  /* ZIP APPNOTE 4.3.7, 4.3.12 and 4.3.16. The parser already checked
   * offsets, descriptors and non-overlap. Refuse extra fields, comments
   * and unaccounted bytes that the ZIP builder would discard. */
  size_t accounted = 22;
  for (size_t j = 0; !dst.failed && j < src.count; j++) {
    const ZiranZipEntry *entry = &src.entries[j];
    const char *name = entry->name;
    size_t n = strlen(name);
    accounted += entry->local_end - entry->local_offset + 46 + n;
    if (entry->directory || entry->data_offset != entry->local_offset + 30 + n ||
        (n >= 15 && !formula_compare_text(name, 15, "_xmlsignatures/", 15))) {
      dst.failed = 1;
      break;
    }
    unsigned char *bytes = ziran_zip_read(&src, j);
    if (!bytes) {
      dst.failed = 1;
      break;
    }
    int index = parts[j].sheet - 1;
    const Pivot *records = parts[j].records, *cache = parts[j].cache;
    if (records || cache) {
      XmlText body = {0};
      xml_start(xml, bytes, entry->size, xlsx_spaces);
      if (index >= 0 || (records && cache) || xml->bytes != bytes ||
          !(records ? edit_records(book, records, xml, &body)
                    : edit_cache(book, cache, xml, &body))) {
        dst.failed = 1;
      }
      xml_finish(xml);
      part(&dst, name, &body);
    } else if (index >= 0) {
      XmlText body = {0};
      xml_start(xml, bytes, entry->size, xlsx_spaces);
      if (xml->bytes != bytes ||
          !edit_sheet(xml, &body, base->sheets[index], book->sheets[index])) {
        dst.failed = 1;
      }
      xml_finish(xml);
      part(&dst, name, &body);
    } else {
      if (!formula_compare_text(name, n, "_rels/.rels", 11)) {
        xml_start(xml, bytes, entry->size, xlsx_spaces);
        if (!xml_child(xml, 0)) {
          dst.failed = 1;
        }
        while (xml_child(xml, 1)) {
          const char *type = xml_get(xml, XML_NONE, "Type");
          if (!type || strstr(type, "digital-signature")) {
            dst.failed = 1;
          }
        }
        if (xml->problem) {
          dst.failed = 1;
        }
        xml_finish(xml);
      }
      if (!dst.failed) {
        ziran_zip_add(&dst, name, bytes, entry->size, 6);
      }
    }
    free(bytes);
  }
  free(parts);
  if (accounted != book->xlsx_length) {
    dst.failed = 1;
  }
  free(xml);
  ziran_zip_clear(&src);
  return ziran_zip_build(&dst, length);
}

/* ECMA-376 part 1 §18.10. Extension text is untrusted. Re-encode only this
 * grammar of local, ungrouped reports. No part names, namespace declarations,
 * formula attributes or relationship targets come from the extension. */
typedef struct {
  const char *tag, *parents, *attributes;
} PivotTag;

static const PivotTag pivot_tags[] = {
    {"pivotTableDefinition", "root",
     "name cacheId dataCaption grandTotalCaption rowGrandTotals colGrandTotals compact "
     "compactData outline outlineData showHeaders useAutoFormatting "
     "multipleFieldFilters createdVersion updatedVersion minRefreshableVersion"},
    {"location", "pivotTableDefinition",
     "ref firstHeaderRow firstDataRow firstDataCol"},
    {"pivotFields", "pivotTableDefinition", "count"},
    {"pivotField", "pivotFields",
     "name axis dataField showAll defaultSubtotal compact outline subtotalTop"},
    {"items", "pivotField", "count"},
    {"item", "items", "x t n h"},
    {"rowFields", "pivotTableDefinition", "count"},
    {"colFields", "pivotTableDefinition", "count"},
    {"field", "rowFields colFields", "x"},
    {"rowItems", "pivotTableDefinition", "count"},
    {"colItems", "pivotTableDefinition", "count"},
    {"i", "rowItems colItems", "t i r"},
    {"x", "i", "v"},
    {"dataFields", "pivotTableDefinition", "count"},
    {"dataField", "dataFields", "name fld subtotal showDataAs baseField baseItem"},
    {"pivotTableStyleInfo", "pivotTableDefinition",
     "name showRowHeaders showColHeaders showRowStripes showColStripes showLastColumn"},
    {"pivotCacheDefinition", "root",
     "saveData recordCount createdVersion refreshedVersion minRefreshableVersion "
     "refreshOnLoad"},
    {"cacheSource", "pivotCacheDefinition", "type"},
    {"worksheetSource", "cacheSource", "sheet ref"},
    {"cacheFields", "pivotCacheDefinition", "count"},
    {"cacheField", "cacheFields", "name"},
    {"sharedItems", "cacheField",
     "count containsNumber containsInteger containsString containsBlank "
     "containsMixedTypes containsSemiMixedTypes minValue maxValue"},
    {"s", "sharedItems", "v"},
    {"n", "sharedItems", "v"},
    {"b", "sharedItems", "v"},
    {"m", "sharedItems", ""}};

static bool includes_word(const char *words, const char *key) {
  while (*words) {
    size_t n = strcspn(words, " ");
    if (strlen(key) == n && !memcmp(words, key, n)) {
      return true;
    }
    words += n + (words[n] != 0);
  }
  return false;
}

/* The cache is rebuilt separately. Its old payload is checked here only to
 * refuse metadata that cannot be represented by the portable field model. */
static bool pivot_element(XmlReader *xml, const char *parent, const Pivot *p,
                          XmlText *out) {
  const PivotTag *rule = NULL;
  for (size_t i = 0; i < sizeof pivot_tags / sizeof *pivot_tags; i++) {
    if (xml_is(xml, MAIN, pivot_tags[i].tag) &&
        includes_word(pivot_tags[i].parents, parent)) {
      rule = &pivot_tags[i];
      break;
    }
  }
  if (!rule) {
    return false;
  }
  if (out && xml->depth == 1 && !xml_get(xml, XML_NONE, "dataCaption")) {
    return false;
  }
  int depth = xml->depth;
  const char *tag = rule->tag;
  if (out) {
    xml_put(out, "<");
    xml_put(out, tag);
    if (depth == 1) {
      xml_put_attribute(out, "xmlns", MAIN_NS);
    }
  }
  if (!strcmp(tag, "location")) {
    WorkbookArea area;
    if (!read_area(xml_get(xml, XML_NONE, "ref"), &area) || area.top != p->area.top ||
        area.bottom != p->area.bottom || area.left != p->area.left ||
        area.right != p->area.right) {
      return false;
    }
  }
  int64_t count = xml_integer(xml_get(xml, XML_NONE, "count"), -1);
  if (xml_get(xml, XML_NONE, "count") && count < 0) {
    return false;
  }
  for (int i = 0; i < xml->attribute_count; i++) {
    const XmlAttribute *a = &xml->attributes[i];
    const char *name = xml->store.text + a->name;
    if (!out && depth == 1 && a->space == OFFICE_RELATIONS && !strcmp(name, "id")) {
      continue;
    }
    if (a->space != XML_NONE || !includes_word(rule->attributes, name)) {
      return false;
    }
    if (out) {
      xml_put_attribute(out, name, xml->store.text + a->value);
    }
  }
  if (out) {
    xml_put(out, ">");
  }
  int children = 0;
  bool seen[sizeof pivot_tags / sizeof *pivot_tags] = {false};
  bool fields = false;
  for (;;) {
    XmlEvent event = xml_next(xml);
    if (event == XML_CLOSE) {
      break;
    }
    if (event == XML_TEXT) {
      for (size_t i = 0; i < xml->text_length; i++) {
        if (!strchr(" \t\r\n", xml->text[i])) {
          return false;
        }
      }
      continue;
    }
    if (event != XML_OPEN) {
      return false;
    }
    if (depth == 1 || !strcmp(tag, "cacheSource") || !strcmp(tag, "cacheField") ||
        !strcmp(tag, "pivotField")) {
      for (size_t i = 0; i < sizeof pivot_tags / sizeof *pivot_tags; i++) {
        if (!strcmp(xml->name, pivot_tags[i].tag)) {
          if (seen[i]) {
            return false;
          }
          seen[i] = true;
          fields |= !strcmp(xml->name, "pivotFields");
        }
      }
    }
    if (!pivot_element(xml, tag, p, out)) {
      return false;
    }
    children++;
  }
  if (out) {
    xml_put(out, "</");
    xml_put(out, tag);
    xml_put(out, ">");
  }
  if (depth == 1 && out && !fields) {
    return false;
  }
  return (!out || !out->failed) && (count < 0 || count == children) &&
         (strcmp(tag, "pivotFields") || children == p->fields.count);
}

static bool pivot_xml(XmlReader *xml, const Pivot *p, XmlText *out) {
  const char *text = out ? p->definition : p->cache;
  xml_start(xml, text, strlen(text), xlsx_spaces);
  bool ok = xml_next(xml) == XML_OPEN &&
            xml_is(xml, MAIN, out ? "pivotTableDefinition" : "pivotCacheDefinition") &&
            pivot_element(xml, "root", p, out) && xml_next(xml) == XML_END;
  xml_finish(xml);
  return ok;
}

static bool cache_value(XmlText *out, const Value *v) {
  if (v->kind == FORMULA_EMPTY) {
    xml_put(out, "<m");
  } else if (v->kind == FORMULA_NUMBER && isfinite(v->as.number)) {
    xml_put(out, "<n");
    xml_put_number(out, "v", v->as.number);
  } else if (v->kind == FORMULA_TEXT && strlen(v->as.text) == v->length &&
             xml_fits(v->as.text, v->length, 32767)) {
    xml_put(out, "<s");
    xml_put_attribute(out, "v", v->as.text);
  } else {
    return false;
  }
  xml_put(out, "/>");
  return !out->failed;
}

/* ECMA-376 §18.10 cacheFields and pivotCacheRecords. Never re-emit saved
 * records. They may predate any number of source edits and format changes. */
static bool build_cache(Workbook *book, const Pivot *p, int source, XmlText *cache,
                        XmlText *records) {
  const WorkbookArea *a = &p->source;
  int rows = a->bottom - a->top;
  if (rows <= 0 || rows > WORKBOOK_RESULTS / 16 / p->fields.count) {
    return false;
  }
  xml_put(cache, "<pivotCacheDefinition xmlns=\"" MAIN_NS "\" xmlns:r=\"" OFFICE_NS
                 "\" r:id=\"rId1\" saveData=\"1\"");
  xml_put_integer(cache, "recordCount", rows);
  xml_put(cache, "><cacheSource type=\"worksheet\"><worksheetSource");
  xml_put_attribute(cache, "sheet", book->sheets[source]->name);
  xml_put(cache, " ref=\"");
  put_area(cache, a);
  xml_put(cache, "\"/></cacheSource><cacheFields");
  xml_put_integer(cache, "count", p->fields.count);
  xml_put(cache, ">");
  const Cells *cells = &book->sheets[source]->cells;
  for (int f = 0; f < p->fields.count; f++) {
    const Field *field = &AT(p->fields, Field, f);
    if (field->group || field->derived || field->page ||
        field->values.count != field->shared.count) {
      return false;
    }
    Cell *header = workbook_find(cells, a->top, a->left + f);
    if (!header || header->formula || header->value.kind != FORMULA_TEXT ||
        strcmp(field->name, header->value.as.text)) {
      return false;
    }
    xml_put(cache, "<cacheField");
    xml_put_attribute(cache, "name", field->name);
    xml_put(cache, "><sharedItems");
    bool integer = true, blank = false, number = false, text = false;
    double low = INFINITY, high = -INFINITY;
    int n = field->shared.count;
    for (int i = 0; i < (n ? n : rows); i++) {
      Cell *cell = n ? NULL : workbook_find(cells, a->top + 1 + i, a->left + f);
      const Value *v = n ? &AT(field->shared, Value, i) : cell ? &cell->value : NULL;
      if (!v || v->kind == FORMULA_EMPTY) {
        blank = true;
      } else if (v->kind == FORMULA_NUMBER) {
        number = true;
        if (low > v->as.number) {
          low = v->as.number;
        }
        if (high < v->as.number) {
          high = v->as.number;
        }
        integer &= floor(v->as.number) == v->as.number;
      } else if (v->kind == FORMULA_TEXT) {
        text = true;
      } else {
        return false;
      }
    }
    if (text && number) {
      return false;
    }
    if (blank) {
      xml_put_integer(cache, "containsBlank", 1);
    }
    if (number) {
      xml_put(cache, " containsNumber=\"1\" containsString=\"0\"");
      xml_put_integer(cache, "containsSemiMixedTypes", blank);
      xml_put_integer(cache, "containsInteger", integer);
      xml_put_number(cache, "minValue", low);
      xml_put_number(cache, "maxValue", high);
    }
    if (n) {
      xml_put_integer(cache, "count", n);
      xml_put(cache, ">");
      for (int i = 0; i < n; i++) {
        if (!cache_value(cache, &AT(field->shared, Value, i))) {
          return false;
        }
      }
      xml_put(cache, "</sharedItems>");
    } else {
      xml_put(cache, "/>");
    }
    xml_put(cache, "</cacheField>");
  }
  xml_put(cache, "</cacheFields></pivotCacheDefinition>");
  xml_put(records, "<pivotCacheRecords xmlns=\"" MAIN_NS "\"");
  xml_put_integer(records, "count", rows);
  xml_put(records, ">");
  for (int r = a->top + 1; r <= a->bottom; r++) {
    xml_put(records, "<r>");
    for (int f = 0; f < p->fields.count; f++) {
      const Field *field = &AT(p->fields, Field, f);
      Cell *cell = workbook_find(cells, r, a->left + f);
      if (cell && (cell->formula || cell->part)) {
        return false;
      }
      Value empty = {0};
      const Value *v = cell ? &cell->value : &empty;
      if (field->shared.count) {
        int k = 0;
        while (k < field->shared.count &&
               !same_value(v, &AT(field->shared, Value, k))) {
          k++;
        }
        if (k == field->shared.count) {
          return false;
        }
        xml_put(records, "<x");
        xml_put_integer(records, "v", k);
        xml_put(records, "/>");
      } else if (!cache_value(records, v)) {
        return false;
      }
    }
    xml_put(records, "</r>");
    if (records->failed || records->length > WORKBOOK_RESULTS) {
      return false;
    }
  }
  xml_put(records, "</pivotCacheRecords>");
  return !records->failed && !cache->failed;
}

/* ECMA-376 part 2. All part paths and relationship IDs are local and generated.
 * A worksheet links to each report. The workbook and report link to the same
 * cache, which owns exactly one records part. */
static void pivot_link(XmlText *links, const char *id, const char *kind,
                       const char *path) {
  xml_put(links, "<Relationship");
  xml_put_attribute(links, "Id", id);
  xml_put(links, " Type=\"" OFFICE_NS "/");
  xml_put(links, kind);
  xml_put(links, "\"");
  xml_put_attribute(links, "Target", path);
  xml_put(links, "/>");
}

static void pivot_part(ZiranZipBuild *zip, XmlText *types, const char *kind, int i,
                       XmlText *body, const char *child, int child_id) {
  const char *folder = !strcmp(kind, "pivotTable") ? "pivotTables" : "pivotCache";
  char path[128];
  snprintf(path, sizeof path, "/xl/%s/%s%d.xml", folder, kind, i);
  xml_put(types, "<Override");
  xml_put_attribute(types, "PartName", path);
  xml_put(types, " ContentType=\"" MIME);
  xml_put(types, kind);
  xml_put(types, "+xml\"/>");
  part(zip, path + 1, body);
  if (child) {
    XmlText rels = {0};
    char target[128];
    snprintf(target, sizeof target, "../pivotCache/%s%d.xml", child, child_id);
    xml_put(&rels, RELS);
    pivot_link(&rels, "rId1", child, target);
    xml_put(&rels, "</Relationships>");
    snprintf(path, sizeof path, "xl/%s/_rels/%s%d.xml.rels", folder, kind, i);
    part(zip, path, &rels);
  }
}

/* A single label lane has an unambiguous cell for every ordinary item.
 * Verify it independently from the aggregate cells checked by pivot_matches. */
static bool pivot_labels(const Sheet *sheet, const Pivot *p, const Axis *axis,
                         bool column) {
  if (axis->fields.count != 1 || axis->measures ||
      (column ? p->rows.offset : p->columns.offset) != 1) {
    return true;
  }
  const Field *field = &AT(p->fields, Field, AT(axis->fields, int, 0));
  for (int i = 0; i < axis->entries.count; i++) {
    const Entry *e = &AT(axis->entries, Entry, i);
    if (e->skip || e->subtotal || e->grand) {
      continue;
    }
    const Item *item = &AT(field->items, Item, AT(e->indices, int, 0));
    int offset = axis->offset + i;
    const Cell *cell = workbook_find(&sheet->cells, p->area.top + (column ? 0 : offset),
                                     p->area.left + (column ? offset : 0));
    if (!cell || cell->formula) {
      return false;
    }
    if (item->caption) {
      if (cell->value.kind != FORMULA_TEXT ||
          strcmp(cell->value.as.text, item->caption)) {
        return false;
      }
    } else if (!same_value(&cell->value, &AT(field->values, Value, item->index))) {
      return false;
    }
  }
  return true;
}

static bool write_pivots(Workbook *book, ZiranZipBuild *zip, XmlText *types,
                         XmlText *sheets, XmlText *links, size_t total) {
  int count = 0;
  for (int i = 0; i < book->sheet_count; i++) {
    for (const Pivot *p = book->sheets[i]->pivots; p; p = p->next) {
      if (++count > (int)ZIRAN_ZIP_ENTRY_LIMIT / 2) {
        return false;
      }
    }
  }
  XmlReader *xml = malloc(sizeof *xml);
  const Pivot **previous = calloc(count, sizeof *previous);
  if (!xml || !previous) {
    free(xml);
    free(previous);
    return false;
  }
  xml_put(sheets, "<pivotCaches>");
  int n = 0;
  for (int i = 0; !zip->failed && i < book->sheet_count; i++) {
    if (!book->sheets[i]->pivots) {
      continue;
    }
    XmlText rels = {0};
    xml_put(&rels, RELS);
    for (const Pivot *p = book->sheets[i]->pivots; !zip->failed && p; p = p->next) {
      int source =
          p->sheet ? workbook_find_sheet(book, p->sheet, strlen(p->sheet)) : -1;
      if (source < 0 || p->partial || p->moved || p->cache_id < 0 ||
          p->cache_id > UINT32_MAX || !fits(p->source.bottom, p->source.right) ||
          !fits(p->area.bottom, p->area.right) || !p->fields.count ||
          p->fields.count != p->source.right - p->source.left + 1 ||
          !pivot_xml(xml, p, NULL)) {
        zip->failed = 1;
        break;
      }
      int cache = n + 1;
      if (!p->name || !*p->name || !xml_fits(p->name, strlen(p->name), 255) ||
          !pivot_labels(book->sheets[i], p, &p->rows, false) ||
          !pivot_labels(book->sheets[i], p, &p->columns, true)) {
        zip->failed = 1;
      }
      for (int j = 0; !zip->failed && j < n; j++) {
        const Pivot *other = previous[j];
        if (!formula_compare_text(p->name, strlen(p->name), other->name,
                                  strlen(other->name))) {
          zip->failed = 1;
        }
        if (p->cache_id == other->cache_id) {
          if (strcmp(p->cache, other->cache)) {
            zip->failed = 1;
          }
          if (cache > j + 1) {
            cache = j + 1;
          }
        }
      }
      if (zip->failed) {
        break;
      }
      previous[n++] = p;
      XmlText table = {0}, definition = {0}, records = {0};
      if (!pivot_xml(xml, p, &table) ||
          (cache == n && !build_cache(book, p, source, &definition, &records)) ||
          table.length + definition.length + records.length > 500000000 - total ||
          !pivot_matches(book, p, i, source)) {
        xml_free(&table);
        xml_free(&definition);
        xml_free(&records);
        zip->failed = 1;
        break;
      }
      total += table.length + definition.length + records.length;
      char id[32], target[128];
      snprintf(id, sizeof id, "rId%d", n);
      snprintf(target, sizeof target, "../pivotTables/pivotTable%d.xml", n);
      pivot_link(&rels, id, "pivotTable", target);
      pivot_part(zip, types, "pivotTable", n, &table, "pivotCacheDefinition", cache);
      if (cache == n) {
        snprintf(id, sizeof id, "rId%d", book->sheet_count + n);
        snprintf(target, sizeof target, "pivotCache/pivotCacheDefinition%d.xml", cache);
        pivot_link(links, id, "pivotCacheDefinition", target);
        xml_put(sheets, "<pivotCache");
        xml_put_integer(sheets, "cacheId", p->cache_id);
        xml_put_attribute(sheets, "r:id", id);
        xml_put(sheets, "/>");
        pivot_part(zip, types, "pivotCacheDefinition", cache, &definition,
                   "pivotCacheRecords", cache);
        pivot_part(zip, types, "pivotCacheRecords", cache, &records, NULL, 0);
      }
    }
    xml_put(&rels, "</Relationships>");
    char path[96];
    snprintf(path, sizeof path, "xl/worksheets/_rels/sheet%d.xml.rels", i + 1);
    part(zip, path, &rels);
  }
  xml_put(sheets, "</pivotCaches>");
  if (zip->count + 3 > ZIRAN_ZIP_ENTRY_LIMIT) {
    zip->failed = 1;
  }
  free(previous);
  free(xml);
  return !zip->failed;
}
