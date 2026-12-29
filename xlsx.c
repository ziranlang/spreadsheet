#include "../formula/dates.h"
#include "xlsx.h"

#include <stdio.h>

/* Reads .xlsx files, ECMA-376 part 1. What the document model has no place for, such
 * as print settings, conditions and checks, is kept as elements of a .gnumeric file. */

const XmlSpace xlsx_spaces[] = {
    {"http://schemas.openxmlformats.org/spreadsheetml/2006/main", "", MAIN},
    {"http://purl.oclc.org/ooxml/spreadsheetml/main", "", MAIN},
    {"http://schemas.openxmlformats.org/officeDocument/2006/relationships", "r",
     OFFICE_RELATIONS},
    {"http://purl.oclc.org/ooxml/officeDocument/relationships", "r", OFFICE_RELATIONS},
    {"http://schemas.openxmlformats.org/package/2006/relationships", "rel",
     PACKAGE_RELATIONS},
    {"http://schemas.openxmlformats.org/drawingml/2006/main", "a", DRAWING},
    {"http://purl.oclc.org/ooxml/drawingml/main", "a", DRAWING},
    {"http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing", "xdr",
     PLACES},
    {"http://purl.oclc.org/ooxml/drawingml/spreadsheetDrawing", "xdr", PLACES},
    {"http://schemas.openxmlformats.org/drawingml/2006/chart", "c", CHART},
    {"http://purl.oclc.org/ooxml/drawingml/chart", "c", CHART},
    {"http://schemas.microsoft.com/office/drawing/2014/chartex", "cx", CHART_EX},
    {"http://schemas.microsoft.com/office/drawing/2015/9/8/chartex", "cx1", CHART_EX},
    {"http://schemas.microsoft.com/office/drawing/2015/10/21/chartex", "cx2", CHART_EX},
    {"http://schemas.microsoft.com/office/drawing/2016/5/10/chartex", "cx4", CHART_EX},
    {"http://schemas.openxmlformats.org/markup-compatibility/2006", "mc", COMPAT},
    {"http://schemas.openxmlformats.org/package/2006/metadata/core-properties", "cp",
     CORE},
    {"http://purl.org/dc/elements/1.1/", "dc", CORE},
    {"http://purl.org/dc/terms/", "dcterms", CORE},
    {"http://schemas.microsoft.com/office/spreadsheetml/2009/9/main", "x14", X14},
    {"http://schemas.microsoft.com/office/excel/2006/main", "xm", EXCEL_MAIN},
    {NULL, NULL, 0}};

void workbook_import_omissions(const Workbook *book, WorkbookFunctionVisit visit,
                               void *state) {
  static const struct {
    unsigned bit;
    const char *id;
  } features[] = {{OMIT_COLOR_SCALE, "colorScale"},
                  {OMIT_DATA_BAR, "dataBar"},
                  {OMIT_ICON_SET, "iconSet"},
                  {OMIT_FILTER, "filterCriteria"},
                  {OMIT_TABLE, "table"},
                  {OMIT_PIVOT, "pivotTable"},
                  {OMIT_GROUP, "groupedShapes"},
                  {OMIT_LINKED_IMAGE, "linkedPicture"},
                  {OMIT_CHART, "chart"},
                  {OMIT_EXTERNAL, "externalWorkbook"},
                  {OMIT_MACRO, "vbaProject"},
                  {OMIT_PICTURE_TRANSFORM, "pictureTransform"},
                  {OMIT_CONDITIONAL, "conditionalFormatting"}};

  for (size_t i = 0; i < sizeof features / sizeof *features; i++) {
    if (book->xlsx_omissions & features[i].bit) {
      visit(state, features[i].id, strlen(features[i].id));
    }
  }
}

typedef struct {
  const char *name;
  const char *relation;
  uint8_t visible;
  Relations links;
} SheetEntry;

typedef struct {
  const char *name;
  int64_t sheet;
  XmlText text;
} NameEntry;

typedef struct {
  Package *package;
  Loader *loader;
  Workbook *book;
  XmlReader *xml;
  XlsxLooks looks;
  Pictures pictures;
  SharedText *texts;
  int32_t text_count, text_room;
  SheetEntry *sheets;
  int32_t sheet_count, sheet_room;
  NameEntry *names;
  int32_t name_count, name_room;
  XmlText scratch;
  Sheet *current;
} Input;

static const char *attribute(const Input *in, const char *name) {
  return xml_get(in->xml, XML_NONE, name);
}

static int64_t number_of(const Input *in, const char *name, int64_t otherwise) {
  return xml_integer(attribute(in, name), otherwise);
}

static bool flag_of(const Input *in, const char *name, bool otherwise) {
  return xml_true(attribute(in, name), otherwise);
}

static bool named(const Input *in, const char *name) {
  return xml_is(in->xml, MAIN, name);
}

static const char *keep(Input *in, const char *text) {
  return text ? workbook_text(in->book, text, strlen(text)) : NULL;
}

/* -------------------------------------------------------------------------- texts */

/* 22.9.2.19: _x000D_ stands for a character that XML cannot hold. */
static size_t unescape(char *text, size_t length) {
  size_t out = 0;
  for (size_t at = 0; at < length; at++) {
    uint32_t code = 0;
    int digits = 0;
    if (length - at >= 7 && text[at] == '_' && text[at + 1] == 'x' &&
        text[at + 6] == '_') {
      for (; digits < 4; digits++) {
        char letter = text[at + 2 + (size_t)digits];
        int digit = letter >= '0' && letter <= '9' ? letter - '0'
                    : (letter | 32) >= 'a' && (letter | 32) <= 'f'
                        ? (letter | 32) - 'a' + 10
                        : -1;
        if (digit < 0) {
          break;
        }
        code = code << 4 | (uint32_t)digit;
      }
    }
    /* Larger codes take fewer bytes than the seven letters too. */
    if (digits == 4 && code && !(code >= 0xd800 && code < 0xe000)) {
      if (code < 0x80) {
        text[out++] = (char)code;
      } else if (code < 0x800) {
        text[out++] = (char)(0xc0 | code >> 6);
        text[out++] = (char)(0x80 | (code & 63));
      } else {
        text[out++] = (char)(0xe0 | code >> 12);
        text[out++] = (char)(0x80 | (code >> 6 & 63));
        text[out++] = (char)(0x80 | (code & 63));
      }
      at += 6;
    } else {
      text[out++] = text[at];
    }
  }
  return out;
}

/* Each t is its own ST_Xstring. Decode before computing mark offsets and
 * never combine escape fragments from adjacent runs. */
static void append_text(Input *in, XmlText *text) {
  size_t length;
  const char *part = xml_content(in->xml, &length);
  if (part && length) {
    size_t start = text->length;
    xml_put_bytes(text, part, length);
    if (!text->failed) {
      text->length = start + unescape(text->text + start, length);
      text->text[text->length] = 0;
    }
  }
}

/* 18.4.8: plain text, or runs that look different. The reader stands in the element.
 * TEXT gets the letters and MARKS what .gnumeric files say about them. */
static bool read_text(Input *in, XmlText *text, XmlText *marks) {
  int depth = in->xml->depth;
  text->length = 0;
  if (marks) {
    marks->length = 0;
  }
  while (xml_child(in->xml, depth)) {
    if (named(in, "t")) {
      append_text(in, text);
    } else if (named(in, "r")) {
      WorkbookLook look = in->book->plain;
      unsigned changes = 0;
      size_t start = text->length;
      int run = in->xml->depth;
      while (xml_child(in->xml, run)) {
        if (named(in, "t")) {
          append_text(in, text);
        }
        int properties = in->xml->depth;
        bool looks = named(in, "rPr");
        while (looks && xml_child(in->xml, properties)) {
          const char *value = attribute(in, "val");
          bool on = xml_true(value, true);
          if (named(in, "rFont")) {
            look.font = keep(in, value);
            changes |= value && *value ? CHANGE_FONT : 0;
          } else if (named(in, "sz")) {
            look.size = xml_number(value, 0);
            changes |= look.size >= 1 && look.size <= 1000 ? CHANGE_SIZE : 0;
          } else if (named(in, "b")) {
            look.bold = on;
            changes |= on ? CHANGE_BOLD : 0;
          } else if (named(in, "i")) {
            look.italic = on;
            changes |= on ? CHANGE_ITALIC : 0;
          } else if (named(in, "strike")) {
            look.strike = on;
            changes |= on ? CHANGE_STRIKE : 0;
          } else if (named(in, "u")) {
            look.underline = !value || !strncmp(value, "single", 6) ? 1
                             : !strncmp(value, "double", 6)         ? 2
                                                                    : 0;
            changes |= look.underline ? CHANGE_UNDERLINE : 0;
          } else if (named(in, "vertAlign") && value) {
            look.script = !strcmp(value, "superscript") ? 1
                          : !strcmp(value, "subscript") ? -1
                                                        : 0;
            changes |= look.script ? CHANGE_SCRIPT : 0;
          } else if (named(in, "color")) {
            look.ink = xlsx_color(in->package, &in->looks, 0x000000ff);
            changes |= look.ink != 0x000000ff ? CHANGE_INK : 0;
          }
        }
      }
      if (marks) {
        gnumeric_put_marks(marks, &look, changes, start, text->length);
      }
    }
  }
  return !text->failed && !(marks && marks->failed);
}

static void read_texts(Input *in, const char *part) {
  XmlText text = {NULL, 0, 0, false}, marks = text;
  if (!part || !package_open(in->package, part, xlsx_spaces)) {
    return;
  }
  while (!in->book->failed && xml_child(in->xml, 1)) {
    void *items = in->texts;
    if (!named(in, "si") || !read_text(in, &text, &marks) ||
        !workbook_grow(in->book, &items, &in->text_room, in->text_count,
                       sizeof(SharedText))) {
      continue;
    }
    in->texts = items;
    SharedText item = {workbook_text(in->book, text.text ? text.text : "", text.length),
                       text.length, NULL};
    if (marks.length) {
      item.marks = workbook_text(in->book, marks.text, marks.length);
    }
    if (item.text) {
      in->texts[in->text_count++] = item;
    }
  }
  xml_free(&text);
  xml_free(&marks);
}

/* ----------------------------------------------------------------------- formulas */

static bool word_letter(char letter) {
  return (letter >= 'A' && letter <= 'Z') || (letter >= 'a' && letter <= 'z') ||
         (letter >= '0' && letter <= '9') || letter == '_' || letter == '.' ||
         (letter & 0x80);
}

/* 'First sheet:Last'!A1 becomes 'First sheet':'Last'!A1. Sheet names hold no colon. */
static size_t split_sheets(XmlText *out, const char *text, size_t length) {
  size_t end = 1, colon = 0;
  while (end < length &&
         (text[end] != '\'' || (end + 1 < length && text[end + 1] == '\''))) {
    colon = text[end] == ':' ? end : colon;
    end += text[end] == '\'' ? 2 : 1;
  }
  if (!colon || end + 1 >= length || text[end + 1] != '!') {
    return 0;
  }
  xml_put_bytes(out, text, colon);
  xml_put(out, "':'");
  xml_put_bytes(out, text + colon + 1, end - colon);
  return end + 1;
}

/* Newer functions carry a prefix in files that programs do not show, such as
 * _xlfn._xlws.SORT, [MS-XLSX] 2.2.2. */
void xlsx_plain_formula(XmlText *out, const char *text, size_t length) {
  static const char *const prefixes[] = {"_xlfn.", "_xlws.", "_xlpm.", "_xludf.",
                                         "_xlnm."};
  char quote = 0;
  for (size_t at = 0; at < length;) {
    bool start =
        !quote && (at == 0 || !word_letter(text[at - 1]) || text[at - 1] == '.');
    size_t skip = 0;
    for (size_t i = 0;
         start && text[at] == '_' && i < sizeof prefixes / sizeof *prefixes; i++) {
      size_t size = strlen(prefixes[i]);
      if (length - at > size && !strncmp(text + at, prefixes[i], size)) {
        skip = size;
      }
    }
    if (!quote && text[at] == '\'') {
      skip = split_sheets(out, text + at, length - at);
    }
    if (skip) {
      at += skip;
      continue;
    }
    if (text[at] == '"' || text[at] == '\'') {
      quote = !quote ? text[at] : quote == text[at] ? 0 : quote;
    }
    xml_put_bytes(out, text + at++, 1);
  }
}

/* The text with a leading "=". */
static const XmlText *plain_formula(Input *in, const char *text, size_t length) {
  in->scratch.length = 0;
  xml_put(&in->scratch, "=");
  xlsx_plain_formula(&in->scratch, text, length);
  return &in->scratch;
}

static Formula *make_formula(Input *in, const char *text, size_t length, int32_t row,
                             int32_t column, bool array) {
  const XmlText *formula = plain_formula(in, text, length);
  if (formula->failed) {
    return NULL;
  }
  Formula *result = workbook_table_formula(in->book, in->current, formula->text,
                                           formula->length, row, column, array);
  return result ? result
                : loader_formula(in->loader, formula->text, formula->length, row,
                                 column, array);
}

/* -------------------------------------------------------------------- one sheet */

typedef struct {
  Input *in;
  Sheet *sheet;
  Relations relations;
  Paints paints;
  SharedFormulas shared;
  Rules rules;
  /* Elements that a .gnumeric file has before and after the cells. */
  XmlText attributes, before, after;
  const char *layout;
  Printing printing;
} SheetInput;

static const WorkbookLook *look_at(const Input *in, int64_t index) {
  return index >= 0 && index < in->looks.look_count && in->looks.looks[index]
             ? in->looks.looks[index]
             : &in->book->plain;
}

/* 18.3.1.13: widths count digits of the usual font, which is seven pixels wide. */
static double column_points(double width) {
  return width > 0 && width < 1000 ? floor((256 * width + 18) / 256 * 7) * 0.75 : 0;
}

static void read_columns(SheetInput *of) {
  Input *in = of->in;
  int depth = in->xml->depth;
  int32_t next = 0;
  while (xml_child(in->xml, depth)) {
    int64_t first = number_of(in, "min", 0) - 1, last = number_of(in, "max", 0) - 1;
    Size size;
    memset(&size, 0, sizeof size);
    if (first < next || last < first || first >= WORKBOOK_COLUMNS) {
      continue;
    }
    size.first = (int32_t)first;
    size.last = (int32_t)(last < WORKBOOK_COLUMNS ? last : WORKBOOK_COLUMNS - 1);
    size.points = column_points(xml_number(attribute(in, "width"), 0));
    size.fixed = flag_of(in, "customWidth", false);
    size.hidden = flag_of(in, "hidden", false);
    size.collapsed = flag_of(in, "collapsed", false);
    size.level = (uint8_t)(number_of(in, "outlineLevel", 0) & 7);
    next = size.last + 1;
    workbook_add_size(in->book, &of->sheet->columns, &size);
    WorkbookArea area = {0, size.first, WORKBOOK_ROWS - 1, size.last};
    loader_paint(in->loader, &of->paints, &area,
                 look_at(in, number_of(in, "style", 0)));
  }
}

/* 18.18.11 */
static Value cell_value(Input *in, char type, const char *text, size_t length) {
  Value value = empty_value();
  switch (type) {
  case 'b':
    value.kind = FORMULA_LOGICAL;
    value.as.logical = xml_true(text, false);
    break;
  case 'e':
    value.kind = FORMULA_ERROR;
    value.error = (uint8_t)formula_error_from(text, length);
    value.error = value.error ? value.error : FORMULA_ERROR_VALUE;
    break;
  case 'd': {
    /* 2026-12-23T14:30:00 */
    char day[40], format[48];
    FormulaCalendar calendar = {1900, in->book->from_1904};
    size_t size = length < sizeof day ? length : sizeof day - 1;
    for (size_t at = 0; at < size; at++) {
      day[at] = text[at] == 'T' ? ' ' : text[at];
    }
    size -= size && day[size - 1] == 'Z';
    value = formula_read_typed(day, size, calendar, format);
    if (value.kind == FORMULA_TEXT) {
      value.as.text = text;
      value.length = (uint32_t)length;
    }
    break;
  }
  default:
    if (length) {
      value = number_value(xml_number(text, 0));
    }
  }
  return value;
}

/* 18.3.1.4 and 18.3.1.40 */
static bool read_cell(SheetInput *of, int32_t row, int32_t column, const char *text,
                      int64_t style) {
  Input *in = of->in;
  char kind[16] = "";
  const char *marks = NULL;
  /* Attribute storage expires on the next XML event. Classify it once. */
  char type = text ? text[0] : 'n';
  bool shared = type == 's' && !text[1];
  bool literal = (type == 's' && !strcmp(text, "str")) ||
                 (type == 'i' && !strcmp(text, "inlineStr"));
  if (style > 0 || of->sheet->columns || of->paints.count) {
    loader_paint_cell(in->loader, &of->paints, row, column, look_at(in, style));
  }
  Formula *formula = NULL;
  Value value = empty_value();
  bool good = true;
  int depth = in->xml->depth;
  size_t length;
  while (good && xml_child(in->xml, depth)) {
    if (named(in, "f")) {
      WorkbookArea area = {row, column, row, column};
      const char *word = attribute(in, "t");
      int64_t id = number_of(in, "si", -1);
      snprintf(kind, sizeof kind, "%s", word ? word : "");
      bool array = !strcmp(kind, "array");
      read_area(attribute(in, "ref"), &area);
      const char *left = keep(in, attribute(in, "r1"));
      const char *right = keep(in, attribute(in, "r2"));
      text = xml_content(in->xml, &length);
      /* Only a damaged file has two of them. */
      workbook_drop_formula(formula);
      formula = NULL;
      if (!text) {
        return false;
      }
      if (!strcmp(kind, "dataTable")) {
        /* A table of results for several values, which stays unread. */
        char table[96];
        snprintf(table, sizeof table, "TABLE(%.30s,%.30s)?", left ? left : "",
                 right ? right : "");
        formula = make_formula(in, table, strlen(table), row, column, false);
      } else if (!length && id >= 0) {
        formula = workbook_hold_formula(shared_find(&of->shared, id));
      } else if (length) {
        formula = make_formula(in, text, length, row, column, array);
      }
      if (formula && array) {
        good = loader_array(in->loader, of->sheet, &area, formula);
        formula = NULL;
      } else if (formula && id >= 0 && length) {
        shared_add(in->loader, &of->shared, id, formula);
      }
    } else if (named(in, "v")) {
      text = xml_content(in->xml, &length);
      if (!text) {
        workbook_drop_formula(formula);
        return false;
      }
      if (shared) {
        int64_t at = xml_integer(text, -1);
        if (at >= 0 && at < in->text_count) {
          value.kind = FORMULA_TEXT;
          value.as.text = in->texts[at].text;
          value.length = (uint32_t)in->texts[at].length;
          marks = in->texts[at].marks;
        }
      } else if (literal) {
        in->scratch.length = 0;
        xml_put_bytes(&in->scratch, text, length);
        value.kind = FORMULA_TEXT;
        value.length = (uint32_t)unescape(in->scratch.text, length);
        value.as.text = in->scratch.text;
      } else {
        value = cell_value(in, type, text, length);
      }
      if (value.kind != FORMULA_EMPTY) {
        Cell *old = workbook_find(&of->sheet->cells, row, column);
        /* The other cells of an array formula carry their results. */
        good = old && old->part ? workbook_set_value(in->book, old, &value)
                                : loader_cell(in->loader, of->sheet, row, column,
                                              &value, NULL, NULL);
      }
    } else if (named(in, "is")) {
      XmlText runs = {NULL, 0, 0, false};
      if (read_text(in, &in->scratch, &runs)) {
        value.kind = FORMULA_TEXT;
        value.as.text = in->scratch.text ? in->scratch.text : "";
        value.length = (uint32_t)in->scratch.length;
        marks = runs.length ? workbook_text(in->book, runs.text, runs.length) : NULL;
        good = loader_cell(in->loader, of->sheet, row, column, &value, NULL, NULL);
      }
      xml_free(&runs);
    }
  }
  if (formula) {
    Value result = empty_value();
    const Cell *old = workbook_find(&of->sheet->cells, row, column);
    if (old && !old->formula) {
      result = old->value;
    }
    good =
        loader_cell(in->loader, of->sheet, row, column, &result, formula, NULL) && good;
  }
  if (marks && good) {
    Cell *cell = workbook_find(&of->sheet->cells, row, column);
    if (cell && !cell->formula) {
      cell->marks = marks;
    }
  }
  return good;
}

/* 18.3.1.73 */
static bool read_rows(SheetInput *of) {
  Input *in = of->in;
  int depth = in->xml->depth;
  int32_t row = -1, sized = -1;
  bool good = true;
  while (good && !in->book->failed && xml_child(in->xml, depth)) {
    if (!named(in, "row")) {
      continue;
    }
    int64_t number = number_of(in, "r", row + 2) - 1;
    if (number < 0 || number >= WORKBOOK_ROWS) {
      continue;
    }
    row = (int32_t)number;
    Size size;
    memset(&size, 0, sizeof size);
    size.first = size.last = row;
    size.points = xml_number(attribute(in, "ht"), 0);
    size.points = size.points > 0 && size.points < 10000 ? size.points : 0;
    size.fixed = flag_of(in, "customHeight", false);
    size.hidden = flag_of(in, "hidden", false);
    size.collapsed = flag_of(in, "collapsed", false);
    size.level = (uint8_t)(number_of(in, "outlineLevel", 0) & 7);
    if (size.points == of->sheet->row_size) {
      size.points = 0;
    }
    if (row > sized &&
        (size.points > 0 || size.hidden || size.collapsed || size.level)) {
      sized = row;
      workbook_add_size(in->book, &of->sheet->rows, &size);
    }
    if (flag_of(in, "customFormat", false)) {
      Paint paint = {{row, 0, row, WORKBOOK_COLUMNS - 1},
                     look_at(in, number_of(in, "s", 0))};
      void *items = of->paints.items;
      if (workbook_grow(in->book, &items, &of->paints.room, of->paints.count,
                        sizeof(Paint))) {
        of->paints.items = items;
        of->paints.items[of->paints.count++] = paint;
      }
    }
    int32_t column = -1;
    int cells = in->xml->depth;
    while (good && !in->book->failed && xml_child(in->xml, cells)) {
      WorkbookArea place;
      if (!named(in, "c")) {
        continue;
      }
      /* Pick up the reference, type and style in one pass over the cell. */
      const char *ref = NULL, *type = NULL, *style = NULL;
      const XmlReader *xml = in->xml;
      for (int i = 0; i < xml->attribute_count; i++) {
        const XmlAttribute *attr = &xml->attributes[i];
        const char *name = xml->store.text + attr->name;
        if (attr->space != XML_NONE || name[1]) {
          continue;
        }
        const char *value = xml->store.text + attr->value;
        if (*name == 'r' && !ref) {
          ref = value;
        } else if (*name == 't' && !type) {
          type = value;
        } else if (*name == 's' && !style) {
          style = value;
        }
      }
      column++;
      if (read_area(ref, &place) && place.top == row) {
        column = place.left;
      }
      good = column >= WORKBOOK_COLUMNS ||
             read_cell(of, row, column, type, xml_integer(style, 0));
    }
  }
  return good;
}

/* 18.3.1.87 and 18.3.1.66 */
static void read_view(SheetInput *of) {
  Input *in = of->in;
  XmlText *out = &of->attributes;
  int depth = in->xml->depth;
  int32_t top = 0, left = 0;
  WorkbookArea corner = {0, 0, 0, 0};
  bool rows = flag_of(in, "showRowColHeaders", true);
  gnumeric_flag(out, "DisplayFormulas", flag_of(in, "showFormulas", false));
  gnumeric_flag(out, "HideZero", !flag_of(in, "showZeros", true));
  gnumeric_flag(out, "HideGrid", !flag_of(in, "showGridLines", true));
  gnumeric_flag(out, "HideColHeader", !rows);
  gnumeric_flag(out, "HideRowHeader", !rows);
  gnumeric_flag(out, "DisplayOutlines", flag_of(in, "showOutlineSymbols", true));
  if (flag_of(in, "rightToLeft", false)) {
    gnumeric_flag(out, "RTL_Layout", true);
  }
  double zoom = xml_number(attribute(in, "zoomScale"), 100);
  of->sheet->zoom = zoom >= 10 && zoom <= 400 ? zoom / 100 : 1;
  read_area(attribute(in, "topLeftCell"), &corner);
  while (xml_child(in->xml, depth)) {
    const char *state = attribute(in, "state");
    if (named(in, "pane") && state && !strncmp(state, "frozen", 6)) {
      double down = xml_number(attribute(in, "ySplit"), 0);
      double across = xml_number(attribute(in, "xSplit"), 0);
      WorkbookArea scrolled, frozen = corner;
      top = down >= 1 && down < WORKBOOK_ROWS - corner.top ? (int32_t)down : 0;
      left =
          across >= 1 && across < WORKBOOK_COLUMNS - corner.left ? (int32_t)across : 0;
      frozen.top = frozen.bottom = corner.top + top;
      frozen.left = frozen.right = corner.left + left;
      if (!read_area(attribute(in, "topLeftCell"), &scrolled)) {
        scrolled = frozen;
      }
      if (top || left) {
        gnumeric_put_view(&of->after, &scrolled, &corner, &frozen);
        corner = scrolled;
      }
    } else if (named(in, "selection")) {
      WorkbookArea active = {0, 0, 0, 0}, area;
      read_area(attribute(in, "activeCell"), &active);
      const char *areas = attribute(in, "sqref");
      XmlText *text = &in->scratch;
      text->length = 0;
      xml_put(text, "<gnm:Selections");
      xml_put_integer(text, "CursorCol", active.left);
      xml_put_integer(text, "CursorRow", active.top);
      xml_put(text, ">");
      while ((areas = next_area(areas, &area))) {
        xml_put(text, "<gnm:Selection");
        xml_put_integer(text, "startCol", area.left);
        xml_put_integer(text, "startRow", area.top);
        xml_put_integer(text, "endCol", area.right);
        xml_put_integer(text, "endRow", area.bottom);
        xml_put(text, "/>");
      }
      xml_put(text, "</gnm:Selections>");
      /* The last pane is the active one in most files. */
      of->layout = workbook_text(in->book, text->text, text->length);
    }
  }
  if (!top && !left) {
    gnumeric_put_view(&of->after, &corner, NULL, NULL);
  }
}

/* The formula inside the current element with a leading "=". */
static const XmlText *element_formula(Input *in) {
  size_t length;
  const char *text = xml_content(in->xml, &length);
  if (text && length && text[0] == '=') {
    text++;
    length--;
  }
  return text && length ? plain_formula(in, text, length) : NULL;
}

/* 18.3.1.10. .gnumeric files number the comparisons, and 8 takes any formula. */
static void read_condition(SheetInput *of, const char *areas) {
  static const char *const operators[] = {
      "between",  "notBetween",         "equal",          "notEqual", "greaterThan",
      "lessThan", "greaterThanOrEqual", "lessThanOrEqual"};
  Input *in = of->in;
  WorkbookArea first = {0, 0, 0, 0};
  XmlText rule = {NULL, 0, 0, false};
  const char *word = attribute(in, "operator");
  int64_t overlay = number_of(in, "dxfId", -1), order = number_of(in, "priority", 0);
  const Condition condition = {
      keep(in, attribute(in, "type")),   number_of(in, "rank", 10),
      flag_of(in, "percent", false),     flag_of(in, "bottom", false),
      flag_of(in, "aboveAverage", true), flag_of(in, "equalAverage", false),
      attribute(in, "stdDev") != NULL};
  const char *type = condition.type;
  int depth = in->xml->depth, code = -1, count = 0;
  const char *formulas[2] = {NULL, NULL};
  next_area(areas, &first);
  if (!type) {
    return;
  }
  if (!strcmp(type, "cellIs")) {
    for (int at = 0; word && at < 8; at++) {
      code = strcmp(operators[at], word) ? code : at;
    }
  } else if (!strcmp(type, "colorScale") || !strcmp(type, "dataBar") ||
             !strcmp(type, "iconSet")) {
    if (!xlsx_visual(in->package, &in->looks, of->sheet, areas, type, order)) {
      in->book->xlsx_omissions |= !strcmp(type, "colorScale") ? OMIT_COLOR_SCALE
                                  : !strcmp(type, "dataBar")  ? OMIT_DATA_BAR
                                                              : OMIT_ICON_SET;
    }
    return;
  } else {
    code = CONDITION_FORMULA;
  }
  while (xml_child(in->xml, depth)) {
    const XmlText *text =
        named(in, "formula") && count < 2 ? element_formula(in) : NULL;
    if (text && !text->failed) {
      formulas[count++] = keep(in, text->text);
    }
  }
  gnumeric_put_condition(in->loader, &rule, code, formulas, &condition, areas, &first,
                         overlay >= 0 && overlay < in->looks.overlay_count
                             ? in->looks.overlays[overlay]
                             : NULL);
  rules_add(in->loader, &of->rules, order, areas, &rule);
  xml_free(&rule);
}

/* 18.3.1.32 */
static void read_check(SheetInput *of) {
  static const struct {
    const char *word, *type;
  } types[] = {{"none", "ANY"},          {"whole", "AS_INT"},
               {"decimal", "AS_NUMBER"}, {"list", "IN_LIST"},
               {"date", "AS_DATE"},      {"time", "AS_TIME"},
               {"custom", "CUSTOM"},     {"textLength", "TEXT_LENGTH"}};

  static const struct {
    const char *word, *sign;
  } signs[] = {
      {"between", "BETWEEN"},        {"notBetween", "NOT_BETWEEN"}, {"equal", "EQUAL"},
      {"notEqual", "NOT_EQUAL"},     {"greaterThan", "GT"},         {"lessThan", "LT"},
      {"greaterThanOrEqual", "GTE"}, {"lessThanOrEqual", "LTE"}};

  Input *in = of->in;
  XmlText rule = {NULL, 0, 0, false};
  WorkbookArea first = {0, 0, 0, 0};
  const char *areas = keep(in, attribute(in, "sqref"));
  const char *word = attribute(in, "type"), *sign = attribute(in, "operator");
  const char *alarm = attribute(in, "errorStyle");
  Check check;
  memset(&check, 0, sizeof check);
  check.type = "ANY";
  check.compare = "BETWEEN";
  for (size_t at = 0; word && at < sizeof types / sizeof *types; at++) {
    check.type = strcmp(types[at].word, word) ? check.type : types[at].type;
  }
  for (size_t at = 0; sign && at < sizeof signs / sizeof *signs; at++) {
    check.compare = strcmp(signs[at].word, sign) ? check.compare : signs[at].sign;
  }
  check.alarm = !flag_of(in, "showErrorMessage", false)  ? "NONE"
                : alarm && !strcmp(alarm, "warning")     ? "WARNING"
                : alarm && !strcmp(alarm, "information") ? "INFO"
                                                         : "STOP";
  check.blank = flag_of(in, "allowBlank", false);
  /* The name says the opposite of what it does. */
  check.list = !flag_of(in, "showDropDown", false);
  check.title = keep(in, attribute(in, "errorTitle"));
  check.message = keep(in, attribute(in, "error"));
  if (flag_of(in, "showInputMessage", false)) {
    check.hint_title = keep(in, attribute(in, "promptTitle"));
    check.hint = keep(in, attribute(in, "prompt"));
  }
  next_area(areas, &first);
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    bool second = named(in, "formula2");
    const XmlText *formula =
        second || named(in, "formula1") ? element_formula(in) : NULL;
    if (formula && !formula->failed) {
      check.formulas[second] = keep(in, formula->text);
    }
  }
  gnumeric_put_check(in->loader, &rule, &check, &first);
  rules_add(in->loader, &of->rules, INT64_MAX, areas, &rule);
  xml_free(&rule);
}

/* 18.3.1.47 */
static void read_link(SheetInput *of) {
  Input *in = of->in;
  XmlText rule = {NULL, 0, 0, false};
  const char *areas = keep(in, attribute(in, "ref"));
  const Relation *relation =
      xlsx_relation(&of->relations, xml_get(in->xml, OFFICE_RELATIONS, "id"));
  gnumeric_put_link(&rule, relation ? relation->target : NULL,
                    attribute(in, "location"), attribute(in, "tooltip"));
  rules_add(in->loader, &of->rules, INT64_MAX, areas, &rule);
  xml_free(&rule);
}

/* ---------------------------------------------------------------------- printing */

/* 18.3.1.46: "&L", "&C" and "&R" start the three parts. Looks of the letters are left
 * out, .gnumeric files have no place for them. */
static void read_headings(Input *in, const char *text, const char **headings) {
  XmlText parts[3] = {{NULL, 0, 0, false}, {NULL, 0, 0, false}, {NULL, 0, 0, false}};
  int part = 1;
  for (text = text ? text : ""; *text; text++) {
    if (*text != '&' || !text[1]) {
      xml_put_bytes(&parts[part], text, 1);
      continue;
    }
    char code = *++text;
    const char *field = code == 'P'   ? "&[PAGE]"
                        : code == 'N' ? "&[PAGES]"
                        : code == 'D' ? "&[DATE]"
                        : code == 'T' ? "&[TIME]"
                        : code == 'F' ? "&[FILE]"
                        : code == 'Z' ? "&[PATH]"
                        : code == 'A' ? "&[TAB]"
                        : code == '&' ? "&"
                                      : "";
    xml_put(&parts[part], field);
    if (code == 'L' || code == 'C' || code == 'R') {
      part = code == 'L' ? 0 : code == 'C' ? 1 : 2;
    } else if (code == '"') {
      while (text[1] && *++text != '"') {
      }
    } else if (code == 'K') {
      for (int i = 0; i < 6 && text[1]; i++) {
        text++;
      }
    } else if (code >= '0' && code <= '9') {
      while (text[1] >= '0' && text[1] <= '9') {
        text++;
      }
    }
  }
  for (int at = 0; at < 3; at++) {
    headings[at] = keep(in, parts[at].text);
    xml_free(&parts[at]);
  }
}

/* The most usual sizes of 18.18.51. */
static const char *paper_name(int64_t number) {
  static const struct {
    uint8_t number;
    const char *name;
  } papers[] = {{1, "na_letter"},    {3, "na_ledger"}, {5, "na_legal"},
                {7, "na_executive"}, {8, "iso_a3"},    {9, "iso_a4"},
                {11, "iso_a5"},      {12, "jis_b4"},   {13, "jis_b5"},
                {66, "iso_a2"},      {70, "iso_a6"}};

  for (size_t at = 0; at < sizeof papers / sizeof *papers; at++) {
    if (papers[at].number == number) {
      return papers[at].name;
    }
  }
  return NULL;
}

/* 18.3.1.74. .gnumeric files name breaks after the direction they follow in. */
static void read_breaks(SheetInput *of, const char *element) {
  Input *in = of->in;
  int depth = in->xml->depth;
  XmlText list = {NULL, 0, 0, false};
  int count = 0;
  while (xml_child(in->xml, depth)) {
    int64_t at = number_of(in, "id", 0);
    if (named(in, "brk") && at > 0 && at < WORKBOOK_ROWS) {
      xml_put(&list, "<gnm:break");
      xml_put_integer(&list, "pos", at);
      xml_put(&list,
              flag_of(in, "man", false) ? " type=\"manual\"/>" : " type=\"auto\"/>");
      count++;
    }
  }
  if (count) {
    xml_put(&of->printing.breaks, "<gnm:");
    xml_put(&of->printing.breaks, element);
    xml_put_integer(&of->printing.breaks, "count", count);
    xml_put(&of->printing.breaks, ">");
    xml_put(&of->printing.breaks, list.text);
    xml_put(&of->printing.breaks, "</gnm:");
    xml_put(&of->printing.breaks, element);
    xml_put(&of->printing.breaks, ">");
  }
  xml_free(&list);
}

/* ------------------------------------------------------------------- the whole sheet
 */

/* 18.3.1.82 and 18.3.1.61 */
static void read_properties(SheetInput *of) {
  Input *in = of->in;
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (named(in, "tabColor")) {
      of->sheet->tab_color = xlsx_color(in->package, &in->looks, 0);
    } else if (named(in, "outlinePr")) {
      gnumeric_flag(&of->attributes, "OutlineSymbolsBelow",
                    flag_of(in, "summaryBelow", true));
      gnumeric_flag(&of->attributes, "OutlineSymbolsRight",
                    flag_of(in, "summaryRight", true));
    } else if (named(in, "pageSetUpPr")) {
      of->printing.fits = flag_of(in, "fitToPage", false);
    }
  }
}

/* Notes in 18.7. Their text loses its looks. */
static void read_notes(Input *in, const char *part, Drawings *objects) {
  const char **authors = NULL;
  int32_t author_count = 0, author_room = 0;
  if (!part || !package_open(in->package, part, xlsx_spaces)) {
    return;
  }
  while (xml_child(in->xml, 1)) {
    bool list = named(in, "authors");
    if (!list && !named(in, "commentList")) {
      continue;
    }
    while (xml_child(in->xml, 2)) {
      size_t length;
      if (list) {
        void *items = authors;
        const char *name = xml_content(in->xml, &length);
        if (name && workbook_grow(in->book, &items, &author_room, author_count,
                                  sizeof *authors)) {
          authors = items;
          authors[author_count++] = keep(in, name);
        }
        continue;
      }
      WorkbookArea area;
      int64_t author = number_of(in, "authorId", -1);
      bool placed = read_area(attribute(in, "ref"), &area), found = false;
      int depth = in->xml->depth;
      while (xml_child(in->xml, depth)) {
        found = found || (named(in, "text") && read_text(in, &in->scratch, NULL));
      }
      if (placed && found) {
        const XmlText *text = &in->scratch;
        note_add(in->book, objects, &area,
                 author >= 0 && author < author_count ? authors[author] : NULL,
                 text->text ? text->text : "", text->length);
      }
    }
  }
  free(authors);
}

/* ECMA-376 part 1, 18.3.2. A filterColumn selects one kind of criterion.
 * Never retain just part of a disjunction that would hide more rows. */
static const char *filter_operator(const char *name) {
  if (!name) {
    return "eq";
  }
  for (int i = 0; i < 6; i++) {
    if (!strcmp(name, filter_ops[i][0])) {
      return filter_ops[i][1];
    }
  }
  return NULL;
}

/* ECMA-376 18.3.2 dateGroupItem. Convert only the requested precision to
 * a half-open serial interval, using the document's date convention. */
static bool read_date_group(Input *in, FilterField *field) {
  static const char *const keys[] = {"year", "month",  "day",
                                     "hour", "minute", "second"};
  static const int maximum[] = {9999, 12, 31, 23, 59, 59};
  int v[] = {0, 1, 1, 0, 0, 0};
  const char *type = attribute(in, "dateTimeGrouping");
  int k = 0;
  while (type && k < 6 && strcmp(type, keys[k])) {
    k++;
  }
  if (!type || k == 6) {
    return false;
  }
  for (int i = 0; i <= k; i++) {
    int64_t x = number_of(in, keys[i], -1);
    if (x < (i == 0 ? 100 : i < 3 ? 1 : 0) || x > maximum[i]) {
      return false;
    }
    v[i] = (int)x;
  }
  bool epoch = in->book->from_1904;
  double day = !epoch && v[0] == 1900 && v[1] == 2 && v[2] == 29
                   ? 60
                   : formula_serial(v[0], v[1], v[2], epoch);
  FormulaDate date;
  if (!formula_date(day, epoch, &date) || date.year != v[0] || date.month != v[1] ||
      date.day != v[2]) {
    return false;
  }
  DateGroup *d = formula_allocate(&in->book->arena, sizeof *d);
  if (!d) {
    in->book->failed = true;
    return false;
  }
  int seconds = 3600 * v[3] + 60 * v[4] + v[5];
  d->start = day + seconds / 86400.0;
  d->end = k < 2 ? formula_loose_date(v[0] + (k == 0), v[1] + (k == 1), 1, epoch)
                 : day + (seconds + (k == 2   ? 86400
                                     : k == 3 ? 3600
                                     : k == 4 ? 60
                                              : 1)) /
                             86400.0;
  d->next = field->dates;
  field->dates = d;
  return true;
}

static bool read_criteria(Input *in, FilterField *field) {
  if (named(in, "dynamicFilter")) {
    const char *kind = attribute(in, "type");
    if (!kind || !filter_period(kind, in->book->host.now != NULL)) {
      return false;
    }
    field->kind = keep(in, kind);
    return field->kind && !xml_child(in->xml, 4);
  }
  if (named(in, "colorFilter")) {
    int64_t id = number_of(in, "dxfId", -1);
    if (id < 0 || id >= in->looks.overlay_count) {
      return false;
    }
    bool fill = flag_of(in, "cellColor", true);
    field->kind = fill ? "fill" : "ink";
    field->target = fill ? in->looks.filters[id].fill : in->looks.filters[id].ink;
    return field->target && !xml_child(in->xml, 4);
  }
  if (named(in, "iconFilter")) {
    const char *set = xlsx_icon_set(attribute(in, "iconSet"));
    field->target = number_of(in, "iconId", -1);
    if (!set || set[0] < '3' || set[0] > '5' || field->target < 0 ||
        field->target >= set[0] - '0') {
      return false;
    }
    field->kind = "icon";
    field->set = set;
    return field->set && !xml_child(in->xml, 4);
  }
  if (named(in, "top10")) {
    field->bucket = true;
    field->top = flag_of(in, "top", true);
    field->items = !flag_of(in, "percent", false);
    field->count = xml_number(attribute(in, "val"), -1);
    return field->count > 0 && field->count <= (field->items ? 500 : 100) &&
           (!field->items || floor(field->count) == field->count) &&
           !xml_child(in->xml, 4);
  }
  bool custom = named(in, "customFilters");
  if (!custom && !named(in, "filters")) {
    return false;
  }
  field->both = custom && flag_of(in, "and", false);
  field->blanks = !custom && flag_of(in, "blank", false);
  int n = 0;
  while (xml_child(in->xml, 4)) {
    if (!custom && named(in, "dateGroupItem")) {
      if (!read_date_group(in, field)) {
        return false;
      }
      n++;
      continue;
    }
    if ((custom && n == 2) || !named(in, custom ? "customFilter" : "filter")) {
      return false;
    }
    const char *val = attribute(in, "val");
    if (!custom) {
      if (!val || !filter_choice(in->book, field, keep(in, val),
                                 isfinite(xml_number(val, NAN)))) {
        return false;
      }
      n++;
      continue;
    }
    field->op[n] = filter_operator(attribute(in, "operator"));
    if (!val || !field->op[n] || !(field->value[n] = keep(in, val))) {
      return false;
    }
    field->numeric[n++] = isfinite(xml_number(val, NAN));
  }
  return field->blanks || n > 0;
}

static void read_filter(SheetInput *of) {
  Input *in = of->in;
  WorkbookArea area;
  bool valid = read_area(attribute(in, "ref"), &area);
  bool partial = false;
  XmlText fields = {0};
  while (xml_child(in->xml, 2)) {
    if (!named(in, "filterColumn")) {
      continue;
    }
    FilterField field = {0};
    field.index = number_of(in, "colId", -1);
    if (!xml_child(in->xml, 3)) {
      continue;
    }
    if (!valid || field.index < 0 || field.index > area.right - area.left ||
        !read_criteria(in, &field) || xml_child(in->xml, 3)) {
      partial = true;
      in->book->xlsx_omissions |= OMIT_FILTER;
    } else {
      gnumeric_put_field(&fields, &field);
    }
  }
  if (valid) {
    gnumeric_put_filter(&of->after, &area, &fields, partial);
  }
  xml_free(&fields);
}

static bool read_worksheet(SheetInput *of) {
  Input *in = of->in;
  Sheet *sheet = of->sheet;
  bool good = true;
  size_t length;
  while (good && !in->book->failed && xml_child(in->xml, 1)) {
    if (named(in, "sheetPr")) {
      read_properties(of);
    } else if (named(in, "sheetViews")) {
      if (xml_child(in->xml, 2)) {
        read_view(of);
      }
    } else if (named(in, "sheetFormatPr")) {
      /* 18.3.1.81: without a width the usual one counts eight digits. */
      double width = xml_number(attribute(in, "defaultColWidth"), 0);
      double height = xml_number(attribute(in, "defaultRowHeight"), 0);
      sheet->column_size = column_points(width);
      sheet->row_size = height > 0 && height < 10000 ? height : 0;
    } else if (named(in, "cols")) {
      read_columns(of);
    } else if (named(in, "sheetData")) {
      good = read_rows(of);
    } else if (named(in, "sheetProtection") && flag_of(in, "sheet", false)) {
      gnumeric_flag(&of->attributes, "Protected", true);
    } else if (named(in, "mergeCells")) {
      while (xml_child(in->xml, 2)) {
        WorkbookArea area;
        if (read_area(attribute(in, "ref"), &area)) {
          workbook_add_merge(in->book, sheet, &area);
        }
      }
    } else if (named(in, "extLst") || xml_is(in->xml, COMPAT, "AlternateContent")) {
      /* MS-XLSX 2.6.2 and ECMA-376 Part 3. A choice can wrap the extension
       * list or its contents. Inspect skipped branches without applying both
       * the newer rule and its fallback. Keep ordinary sibling rules. */
      int fallback = 0, choice = 0;
      while (in->xml->depth > 1) {
        XmlEvent event = xml_next(in->xml);
        if (event == XML_FAILED || event == XML_END) {
          return false;
        }
        if (event == XML_CLOSE && in->xml->depth < fallback) {
          fallback = 0;
        }
        if (event == XML_CLOSE && in->xml->depth < choice) {
          choice = 0;
        }
        if (event == XML_OPEN && xml_is(in->xml, COMPAT, "Fallback")) {
          fallback = in->xml->depth;
        }
        if (event == XML_OPEN && xml_is(in->xml, COMPAT, "Choice")) {
          if (choice || !xml_prefix_is(in->xml, attribute(in, "Requires"), X14)) {
            if (!fallback) {
              fallback = in->xml->depth;
            }
          } else {
            choice = in->xml->depth - 1;
          }
        }
        if (event == XML_OPEN && (xml_is(in->xml, X14, "conditionalFormattings") ||
                                  xml_is(in->xml, X14, "conditionalFormatting") ||
                                  named(in, "conditionalFormatting"))) {
          in->book->xlsx_omissions |= OMIT_CONDITIONAL;
          if (!fallback && xml_is(in->xml, X14, "conditionalFormatting")) {
            xlsx_extended_visuals(in->package, &in->looks, of->sheet);
          }
        }
      }
    } else if (named(in, "conditionalFormatting")) {
      const char *areas = keep(in, attribute(in, "sqref"));
      while (xml_child(in->xml, 2)) {
        if (named(in, "cfRule")) {
          read_condition(of, areas);
        }
      }
    } else if (named(in, "dataValidations")) {
      while (xml_child(in->xml, 2)) {
        read_check(of);
      }
    } else if (named(in, "hyperlinks")) {
      while (xml_child(in->xml, 2)) {
        read_link(of);
      }
    } else if (named(in, "autoFilter")) {
      read_filter(of);
    } else if (named(in, "printOptions")) {
      of->printing.centered = flag_of(in, "horizontalCentered", false);
      of->printing.middle = flag_of(in, "verticalCentered", false);
      of->printing.lines = flag_of(in, "gridLines", false);
      of->printing.titles = flag_of(in, "headings", false);
    } else if (named(in, "pageMargins")) {
      static const char *const sides[] = {"top",   "bottom", "left",
                                          "right", "header", "footer"};
      for (int at = 0; at < 6; at++) {
        double inches = xml_number(attribute(in, sides[at]), -1);
        if (inches >= 0 && inches < 100) {
          of->printing.margins[at] = inches * 72;
        }
      }
    } else if (named(in, "pageSetup")) {
      const char *turn = attribute(in, "orientation"),
                 *order = attribute(in, "pageOrder");
      of->printing.landscape = turn && !strcmp(turn, "landscape");
      of->printing.across = order && !strcmp(order, "overThenDown");
      of->printing.gray = flag_of(in, "blackAndWhite", false);
      of->printing.draft = flag_of(in, "draft", false);
      of->printing.scale = number_of(in, "scale", 100);
      of->printing.wide = number_of(in, "fitToWidth", 1);
      of->printing.high = number_of(in, "fitToHeight", 1);
      of->printing.paper = paper_name(number_of(in, "paperSize", 0));
      const char *notes = attribute(in, "cellComments");
      of->printing.no_notes = !notes || !strcmp(notes, "none");
    } else if (named(in, "headerFooter")) {
      while (xml_child(in->xml, 2)) {
        bool header = named(in, "oddHeader"), footer = named(in, "oddFooter");
        const char *text = xml_content(in->xml, &length);
        if (header || footer) {
          read_headings(in, text, of->printing.headings + (footer ? 3 : 0));
        }
      }
    } else if (named(in, "rowBreaks")) {
      read_breaks(of, "vPageBreaks");
    } else if (named(in, "colBreaks")) {
      read_breaks(of, "hPageBreaks");
    }
  }
  return good && !in->xml->problem;
}

static bool read_sheet(Input *in, const char *part, int32_t index) {
  Sheet *sheet = in->book->sheets[index];
  sheet->xlsx_part = workbook_text(in->book, part, strlen(part));
  SheetInput of;
  Drawings objects = {NULL, 0, 0, NULL, 0, 0};
  memset(&of, 0, sizeof of);
  of.in = in;
  of.sheet = sheet;
  printing_start(&of.printing);
  of.printing.no_notes = true;
  of.relations = in->sheets[index].links;
  in->current = sheet;
  for (int i = 0; i < of.relations.count; i++) {
    const Relation *link = &of.relations.items[i];
    if (!link->external && !strcmp(link->type, "table") &&
        package_open(in->package, link->target, xlsx_spaces) && named(in, "table")) {
      while (xml_child(in->xml, 1)) {
        if (named(in, "autoFilter")) {
          read_filter(&of);
        }
      }
    }
  }
  xlsx_read_pivots(in->package, sheet, &of.relations);
  /* Column widths without a number are those of 8.43 digits, 64 pixels. */
  WorkbookArea all = {0, 0, WORKBOOK_ROWS - 1, WORKBOOK_COLUMNS - 1};
  loader_paint(in->loader, &of.paints, &all, look_at(in, 0));
  bool good = package_open(in->package, part, xlsx_spaces) && read_worksheet(&of);
  if (good) {
    sheet->column_size = sheet->column_size > 0 ? sheet->column_size : 48;
    loader_looks(in->loader, sheet, &of.paints, &of.rules);
    gnumeric_put_printing(&of.before, &of.printing);
    xml_put(&of.after, of.layout ? of.layout : "");
    const char *attributes = of.attributes.text ? of.attributes.text : "";
    sheet->attributes = keep(in, attributes);
    sheet->before = keep(in, of.before.text);
    sheet->after = of.after.length ? keep(in, of.after.text) : NULL;
    const char *drawing = xlsx_target(&of.relations, "drawing");
    if (drawing) {
      xlsx_read_drawing(in->package, &in->looks, drawing, index, &objects,
                        &in->pictures);
    }
    read_notes(in, xlsx_target(&of.relations, "comments"), &objects);
  }
  drawings_finish(in->book, sheet, &objects);
  good = good && !of.before.failed && !of.after.failed && !of.attributes.failed;
  shared_drop(&of.shared);
  in->current = NULL;
  free(of.paints.items);
  free(of.rules.items);
  xml_free(&of.attributes);
  xml_free(&of.before);
  xml_free(&of.after);
  xml_free(&of.printing.breaks);
  return good && !in->book->failed;
}

/* ------------------------------------------------------------------------- workbook */

/* 18.2 */
static void read_workbook(Input *in) {
  Workbook *book = in->book;
  while (!book->failed && xml_child(in->xml, 1)) {
    if (named(in, "workbookPr")) {
      book->from_1904 = flag_of(in, "date1904", false);
    } else if (named(in, "calcPr")) {
      int64_t rounds = number_of(in, "iterateCount", 100);
      double tolerance = xml_number(attribute(in, "iterateDelta"), 0.001);
      book->iterate = flag_of(in, "iterate", false);
      book->iterations = rounds >= 1 && rounds <= 32767 ? (int32_t)rounds : 100;
      book->tolerance = tolerance >= 0 ? tolerance : 0.001;
    } else if (named(in, "bookViews")) {
      XmlText *view = &in->scratch;
      view->length = 0;
      xml_put(view, "<gnm:UIData");
      if (xml_child(in->xml, 2)) {
        xml_put_integer(view, "SelectedTab", number_of(in, "activeTab", 0));
      }
      xml_put(view, "/>");
      book->after = workbook_text(book, view->text, view->length);
    } else if (named(in, "sheets")) {
      while (xml_child(in->xml, 2)) {
        const char *state = attribute(in, "state");
        void *items = in->sheets;
        if (!workbook_grow(book, &items, &in->sheet_room, in->sheet_count,
                           sizeof(SheetEntry))) {
          break;
        }
        in->sheets = items;
        SheetEntry entry = {keep(in, attribute(in, "name")),
                            keep(in, xml_get(in->xml, OFFICE_RELATIONS, "id")),
                            !state || !strcmp(state, "visible") ? 0
                            : !strcmp(state, "veryHidden")      ? 2
                                                                : 1,
                            {0}};
        in->sheets[in->sheet_count++] = entry;
      }
    } else if (named(in, "definedNames")) {
      while (xml_child(in->xml, 2)) {
        void *items = in->names;
        size_t length;
        NameEntry entry = {keep(in, attribute(in, "name")),
                           number_of(in, "localSheetId", -1),
                           {NULL, 0, 0, false}};
        const char *text = xml_content(in->xml, &length);
        if (!entry.name || !text || !length ||
            !workbook_grow(book, &items, &in->name_room, in->name_count,
                           sizeof(NameEntry))) {
          continue;
        }
        in->names = items;
        const XmlText *formula = plain_formula(in, text, length);
        xml_put_bytes(&entry.text, formula->text, formula->length);
        if (!strncmp(entry.name, "_xlnm.", 6)) {
          entry.name += 6;
        }
        in->names[in->name_count++] = entry;
      }
    }
  }
}

/* Who wrote the document and when, part 2, 11.1. */
static void read_author(Input *in, const char *part) {
  static const struct {
    const char *name, *other;
  } entries[] = {{"creator", "meta:initial-creator"},
                 {"lastModifiedBy", "dc:creator"},
                 {"title", "dc:title"},
                 {"subject", "dc:subject"},
                 {"description", "dc:description"},
                 {"language", "dc:language"},
                 {"keywords", "meta:keyword"},
                 {"created", "meta:creation-date"},
                 {"modified", "dc:date"}};

  XmlText out = {NULL, 0, 0, false};
  size_t length;
  if (!part || !package_open(in->package, part, xlsx_spaces)) {
    return;
  }
  xml_put(&out, "<office:document-meta office:version=\"1.2\"><office:meta>");
  while (xml_child(in->xml, 1)) {
    const char *name = NULL;
    for (size_t at = 0; at < sizeof entries / sizeof *entries; at++) {
      name = xml_is(in->xml, CORE, entries[at].name) ? entries[at].other : name;
    }
    const char *text = name ? xml_content(in->xml, &length) : NULL;
    if (text && length) {
      xml_put(&out, "<");
      xml_put(&out, name);
      xml_put(&out, ">");
      xml_put_text(&out, text, length);
      xml_put(&out, "</");
      xml_put(&out, name);
      xml_put(&out, ">");
    }
  }
  xml_put(&out, "</office:meta></office:document-meta>");
  if (!out.failed) {
    in->book->before = workbook_text(in->book, out.text, out.length);
  }
  xml_free(&out);
}

static bool add_names(Input *in, int32_t home) {
  Workbook *book = in->book;
  bool good = true;
  for (int32_t at = 0; good && at < in->name_count; at++) {
    const NameEntry *name = &in->names[at];
    bool local = name->sheet >= 0 && name->sheet < book->sheet_count;
    if ((local ? name->sheet : -1) != home || name->text.failed) {
      continue;
    }
    Formula *formula = workbook_table_formula(book, NULL, name->text.text,
                                              name->text.length, 0, 0, false);
    if (!formula) {
      formula =
          loader_formula(in->loader, name->text.text, name->text.length, 0, 0, false);
    }
    good = loader_name(in->loader, name->name, local ? book->sheets[home]->id : -1,
                       formula);
  }
  return good;
}

static bool read_all(Input *in, const char *main) {
  Workbook *book = in->book;
  Relations relations = {NULL, 0, 0};
  xlsx_relations(in->package, main, &relations);
  if (xlsx_target(&relations, "externalLink")) {
    book->xlsx_omissions |= OMIT_EXTERNAL;
  }
  if (xlsx_target(&relations, "vbaProject")) {
    book->xlsx_omissions |= OMIT_MACRO;
  }
  if (!package_open(in->package, main, xlsx_spaces) || !named(in, "workbook")) {
    free(relations.items);
    return false;
  }
  in->loader->problem = NULL;
  read_workbook(in);
  bool good = !book->failed && !in->xml->problem;
  good = good && xlsx_read_looks(in->package, xlsx_target(&relations, "theme"),
                                 xlsx_target(&relations, "styles"), &in->looks);
  if (good) {
    read_texts(in, xlsx_target(&relations, "sharedStrings"));
  }
  /* Names and formulas may speak of every sheet, so all of them exist first. */
  for (int32_t at = 0; good && at < in->sheet_count; at++) {
    if (book->sheet_count >= WORKBOOK_SHEETS) {
      in->loader->problem = "The document has too many sheets";
      good = false;
      break;
    }
    const char *name = in->sheets[at].name ? in->sheets[at].name : "";
    Sheet *sheet = workbook_new_sheet(book, loader_sheet_name(in->loader, name));
    good = sheet && workbook_append_sheet(book, sheet);
    if (good) {
      sheet->visible = !in->sheets[at].visible;
      sheet->secret = in->sheets[at].visible == 2;
    }
  }
  /* A formula may point to a table on a later sheet. Keep the relationship
   * lists for the worksheet pass. Table style and resizing are not exported. */
  for (int32_t at = 0; good && at < in->sheet_count; at++) {
    const Relation *r = xlsx_relation(&relations, in->sheets[at].relation);
    if (!r || r->external || strcmp(r->type, "worksheet")) {
      continue;
    }
    Relations *links = &in->sheets[at].links;
    xlsx_relations(in->package, r->target, links);
    for (int i = 0; i < links->count; i++) {
      const Relation *link = &links->items[i];
      if (strcmp(link->type, "table")) {
        continue;
      }
      book->xlsx_omissions |= OMIT_TABLE;
      if (!link->external && package_open(in->package, link->target, xlsx_spaces)) {
        xlsx_read_table(in->package, book->sheets[at], &in->looks);
      }
    }
  }
  /* Names of the whole document first, then those of each sheet. */
  for (int32_t home = -1; good && home < book->sheet_count; home++) {
    good = add_names(in, home);
  }
  for (int32_t at = 0; good && at < in->sheet_count; at++) {
    const Relation *relation = xlsx_relation(&relations, in->sheets[at].relation);
    if (relation && !relation->external && !strcmp(relation->type, "worksheet")) {
      good = read_sheet(in, relation->target, at);
    }
  }
  if (good && !in->xml->problem) {
    xlsx_check_pivot_links(in->package, main, &relations);
  }
  if (in->xml->problem && !in->loader->problem) {
    in->loader->problem = in->xml->problem;
  }
  free(relations.items);
  return good;
}

bool workbook_read_xlsx(Loader *loader, Package *package) {
  Input in;
  Relations relations = {NULL, 0, 0};
  memset(&in, 0, sizeof in);
  in.package = package;
  in.loader = loader;
  in.book = loader->book;
  in.xml = package->xml;
  xlsx_relations(in.package, "", &relations);
  const char *main = xlsx_target(&relations, "officeDocument");
  bool good = main != NULL;
  if (good) {
    const char *author = xlsx_target(&relations, "core-properties");
    read_author(&in, author);
    good = read_all(&in, main);
  }
  for (int32_t at = 0; at < in.name_count; at++) {
    xml_free(&in.names[at].text);
  }
  pictures_finish(in.book, &in.pictures);
  xlsx_free_looks(&in.looks);
  xml_free(&in.scratch);
  free(relations.items);
  free(in.texts);
  for (int i = 0; i < in.sheet_count; i++) {
    free(in.sheets[i].links.items);
  }
  free(in.sheets);
  free(in.names);
  return good;
}
