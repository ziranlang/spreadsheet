#include "files.h"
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

static void write_cell(Workbook *book, XmlText *out, const Cursor *at,
                       const Cell *cell) {
  const Value *v = &cell->value;
  if (cell->part || cell->marks || cell->saved || !fits(at->row, at->column)) {
    out->failed = true;
    return;
  }
  WorkbookArea here = {at->row, at->column, at->row, at->column};
  xml_put(out, "<c r=\"");
  put_area(out, &here);
  xml_put(out, "\"");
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

static bool worksheet(Workbook *book, Sheet *sheet, XmlText *out) {
  if (sheet->objects || sheet->pivots || sheet->visuals || sheet->filtered ||
      sheet->looks || sheet->columns || sheet->rows || sheet->tab_color ||
      sheet->tab_text || sheet->row_size ||
      (sheet->column_size && sheet->column_size != 48) || sheet->zoom || sheet->after ||
      (sheet->attributes && *sheet->attributes) ||
      (sheet->before && !book->xlsx_source)) {
    return false;
  }
  xml_put(out, "<worksheet xmlns=\"" MAIN_NS "\"><sheetData>");
  Cursor at = workbook_cursor(&sheet->cells, NULL);
  int previous = -1;
  for (const Cell *cell; !out->failed && (cell = workbook_next(&at));) {
    if (previous != at.row) {
      if (previous >= 0) {
        xml_put(out, "</row>");
      }
      xml_put(out, "<row");
      xml_put_integer(out, "r", at.row + 1);
      xml_put(out, ">");
      previous = at.row;
    }
    write_cell(book, out, &at, cell);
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
      const WorkbookArea *area = &merges->items[i];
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

unsigned char *workbook_write_xlsx(Workbook *book, size_t *length) {
  if (book->xlsx_blocked || book->xlsx_omissions || book->names || book->before ||
      book->after || book->sheet_count < 1 || book->sheet_count > 65531) {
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
    if (!worksheet(book, sheet, &body) || body.length > 500000000 - total) {
      zip.failed = 1;
    }
    total += body.length;
    part(&zip, path + 1, &body);
  }
  xml_put(&sheets, "</sheets><calcPr fullCalcOnLoad=\"1\"");
  xml_put_integer(&sheets, "iterate", book->iterate);
  xml_put_integer(&sheets, "iterateCount", book->iterations);
  xml_put_number(&sheets, "iterateDelta", book->tolerance);
  xml_put(&sheets, "/></workbook>");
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
 * representation in the model. Only enable rewriting when the complete input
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
