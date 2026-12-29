#include "files.h"

#include <stdio.h>

/* The XML inside .gnumeric files, worked out from files that programs wrote. */

enum { OFFICE = 2, META, DUBLIN, XLINK, OPEN_OFFICE };

const XmlSpace gnumeric_spaces[] = {
    {"http://www.gnumeric.org/v10.dtd", "gnm", GNUMERIC},
    {"http://www.gnumeric.org/v9.dtd", "gnm", GNUMERIC},
    {"http://www.gnumeric.org/v8.dtd", "gnm", GNUMERIC},
    {"http://www.gnome.org/gnumeric/v7", "gnm", GNUMERIC},
    {"http://www.gnome.org/gnumeric/v6", "gnm", GNUMERIC},
    {"http://www.gnome.org/gnumeric/v5", "gnm", GNUMERIC},
    {"http://www.gnome.org/gnumeric/v4", "gnm", GNUMERIC},
    {"http://www.gnome.org/gnumeric/v3", "gnm", GNUMERIC},
    {"http://www.gnome.org/gnumeric/v2", "gnm", GNUMERIC},
    /* Only copied: what a file says about its author and dates. */
    {"urn:oasis:names:tc:opendocument:xmlns:office:1.0", "office", OFFICE},
    {"urn:oasis:names:tc:opendocument:xmlns:meta:1.0", "meta", META},
    {"http://purl.org/dc/elements/1.1/", "dc", DUBLIN},
    {"http://www.w3.org/1999/xlink", "xlink", XLINK},
    {"http://openoffice.org/2004/office", "ooo", OPEN_OFFICE},
    {FILTER_NAMESPACE, "zf", FILTER_XML},
    {VISUAL_NAMESPACE, "zv", VISUAL_XML},
    {TABLE_NAMESPACE, "zt", TABLE_XML},
    {PIVOT_NAMESPACE, "zp", PIVOT_XML},
    {NULL, NULL, 0}};

typedef struct {
  const char *word;
  int value;
} Word;

static const Word aligns[] = {
    {"GNM_HALIGN_GENERAL", WORKBOOK_ALIGN_GENERAL},
    {"GNM_HALIGN_LEFT", WORKBOOK_ALIGN_LEFT},
    {"GNM_HALIGN_RIGHT", WORKBOOK_ALIGN_RIGHT},
    {"GNM_HALIGN_CENTER", WORKBOOK_ALIGN_CENTER},
    {"GNM_HALIGN_FILL", WORKBOOK_ALIGN_FILL},
    {"GNM_HALIGN_JUSTIFY", WORKBOOK_ALIGN_JUSTIFY},
    {"GNM_HALIGN_CENTER_ACROSS_SELECTION", WORKBOOK_ALIGN_ACROSS},
    {"GNM_HALIGN_DISTRIBUTED", WORKBOOK_ALIGN_DISTRIBUTED},
    {NULL, 0}};

static const Word verticals[] = {
    {"GNM_VALIGN_TOP", WORKBOOK_VERTICAL_TOP},
    {"GNM_VALIGN_BOTTOM", WORKBOOK_VERTICAL_BOTTOM},
    {"GNM_VALIGN_CENTER", WORKBOOK_VERTICAL_MIDDLE},
    {"GNM_VALIGN_JUSTIFY", WORKBOOK_VERTICAL_JUSTIFY},
    {"GNM_VALIGN_DISTRIBUTED", WORKBOOK_VERTICAL_DISTRIBUTED},
    {NULL, 0}};

static const Word borders[] = {{"Top", WORKBOOK_TOP},
                               {"Bottom", WORKBOOK_BOTTOM},
                               {"Left", WORKBOOK_LEFT},
                               {"Right", WORKBOOK_RIGHT},
                               {"Diagonal", WORKBOOK_DIAGONAL},
                               {"Rev-Diagonal", WORKBOOK_REVERSE_DIAGONAL},
                               {NULL, 0}};

/* The value of a word, or of a number as in older files. */
static int word_value(const Word *words, const char *text, int otherwise) {
  for (const Word *word = words; text && word->word; word++) {
    if (!strcmp(word->word, text) || xml_integer(text, -1) == word->value) {
      return word->value;
    }
  }
  return otherwise;
}

static const char *word_text(const Word *words, int value) {
  const Word *word = words;
  while (word[1].word && word->value != value) {
    word++;
  }
  return word->word;
}

/* -------------------------------------------------------------------------- reading */

typedef struct {
  Loader *loader;
  Workbook *book;
  XmlReader *xml;
  SharedFormulas shared;
  /* The last row and column of each sheet. */
  int32_t ends[WORKBOOK_SHEETS][2];
  /* Scratch for texts and for elements that are kept. */
  XmlText text, before, after;
} Input;

static const char *attribute(const Input *in, const char *name) {
  return xml_get(in->xml, XML_ANY, name);
}

static int64_t number_of(const Input *in, const char *name, int64_t otherwise) {
  return xml_integer(attribute(in, name), otherwise);
}

static bool named(const Input *in, const char *name) {
  return xml_is(in->xml, GNUMERIC, name);
}

/* FFFF:8080:0 has sixteen bits for red, green and blue. */
static uint32_t read_color(const char *text, uint32_t otherwise) {
  uint32_t color = 0;
  for (int part = 0; part < 3; part++) {
    uint32_t value = 0;
    int digits = 0;
    for (; text && digits < 4; digits++, text++) {
      int digit = *text >= '0' && *text <= '9'                 ? *text - '0'
                  : (*text | 32) >= 'a' && (*text | 32) <= 'f' ? (*text | 32) - 'a' + 10
                                                               : -1;
      if (digit < 0) {
        break;
      }
      value = value << 4 | (uint32_t)digit;
    }
    if (!digits || (part < 2 && *text++ != ':')) {
      return otherwise;
    }
    color = color << 8 | value >> 8;
  }
  return color << 8 | 0xff;
}

/* In texts and quoted names the format puts a backslash before special characters
 * where formulas double the quote. */
void gnumeric_plain_formula(const char *text, size_t length, XmlText *out) {
  char inside = 0;
  out->length = 0;
  for (size_t at = 0; at < length; at++) {
    char letter = text[at];
    if (inside && letter == '\\' && at + 1 < length) {
      letter = text[++at];
      xml_put_bytes(out, &letter, 1);
      if (letter == inside) {
        xml_put_bytes(out, &letter, 1);
      }
      continue;
    }
    if (letter == '"' || letter == '\'') {
      inside = !inside ? letter : letter == inside ? 0 : inside;
    }
    xml_put_bytes(out, &letter, 1);
  }
  xml_put_bytes(out, "", 0);
}

void gnumeric_formula(XmlText *out, const char *text, size_t length) {
  char inside = 0;
  for (size_t at = 0; at < length; at++) {
    char letter = text[at];
    if (inside && letter == inside && at + 1 < length && text[at + 1] == inside) {
      xml_put(out, "\\");
      at++;
    } else if (inside && letter == '\\') {
      xml_put(out, "\\");
    } else if (letter == '"' || letter == '\'') {
      inside = !inside ? letter : letter == inside ? 0 : inside;
    }
    xml_put_bytes(out, &letter, 1);
  }
}

static Formula *make_formula(Input *in, const char *text, size_t length, int32_t row,
                             int32_t column, bool array) {
  gnumeric_plain_formula(text, length, &in->text);
  return in->text.failed ? NULL
                         : loader_formula(in->loader, in->text.text, in->text.length,
                                          row, column, array);
}

static void read_font(Input *in, WorkbookLook *look);
static void read_borders(Input *in, WorkbookLook *look);

/* The parts of a style that a condition changes. Only those have attributes. */
unsigned gnumeric_read_changes(Workbook *book, XmlReader *xml, WorkbookLook *look) {
  Input in;
  unsigned changes = 0;
  memset(&in, 0, sizeof in);
  in.book = book;
  in.xml = xml;
  int64_t shade = number_of(&in, "Shade", -1);
  const char *format = attribute(&in, "Format"), *back = attribute(&in, "Back");
  if (attribute(&in, "Fore")) {
    look->ink = read_color(attribute(&in, "Fore"), look->ink);
    look->has_ink = true;
    changes |= CHANGE_INK;
  }
  if (back || shade >= 0) {
    look->fill = read_color(back, look->fill);
    look->pattern = shade < 0 || shade > 24 ? 1 : (uint8_t)shade;
    look->has_fill = look->pattern != 0;
    look->pattern_color = read_color(attribute(&in, "PatternColor"), 0);
    changes |= CHANGE_FILL;
  }
  if (format) {
    look->format = workbook_text(book, format, strlen(format));
    changes |= CHANGE_FORMAT;
  }
  int depth = xml->depth;
  while (xml_child(xml, depth)) {
    if (named(&in, "Font")) {
      static const struct {
        const char *name;
        unsigned change;
      } parts[] = {{"Unit", CHANGE_SIZE},
                   {"Bold", CHANGE_BOLD},
                   {"Italic", CHANGE_ITALIC},
                   {"Underline", CHANGE_UNDERLINE},
                   {"StrikeThrough", CHANGE_STRIKE},
                   {"Script", CHANGE_SCRIPT}};

      const char *old = look->font;
      for (size_t at = 0; at < sizeof parts / sizeof *parts; at++) {
        changes |= attribute(&in, parts[at].name) ? parts[at].change : 0;
      }
      read_font(&in, look);
      changes |= look->font && *look->font && look->font != old ? CHANGE_FONT : 0;
    } else if (named(&in, "StyleBorder")) {
      read_borders(&in, look);
      changes |= CHANGE_BORDERS;
    }
  }
  return changes;
}

static void read_font(Input *in, WorkbookLook *look) {
  size_t length;
  look->size = xml_number(attribute(in, "Unit"), look->size);
  if (look->size < 1 || look->size > 1000) {
    look->size = in->book->plain.size;
  }
  look->bold = xml_true(attribute(in, "Bold"), look->bold);
  look->italic = xml_true(attribute(in, "Italic"), look->italic);
  look->underline = (uint8_t)number_of(in, "Underline", look->underline);
  look->strike = xml_true(attribute(in, "StrikeThrough"), look->strike);
  look->script = (int8_t)number_of(in, "Script", look->script);
  const char *name = xml_content(in->xml, &length);
  if (name && length) {
    look->font = workbook_text(in->book, name, length);
  }
}

static void read_borders(Input *in, WorkbookLook *look) {
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    int side = word_value(borders, in->xml->name, -1);
    int64_t style = number_of(in, "Style", 0);
    if (side >= 0 && style >= 0 && style <= 13) {
      look->borders[side].style = (uint8_t)style;
      look->borders[side].color = read_color(attribute(in, "Color"), 0x000000ff);
    }
  }
}

static const WorkbookLook *read_style(Input *in, const WorkbookArea *area) {
  WorkbookLook look = in->book->plain;
  look.align = (uint8_t)word_value(aligns, attribute(in, "HAlign"), look.align);
  look.vertical =
      (uint8_t)word_value(verticals, attribute(in, "VAlign"), look.vertical);
  look.wrap = xml_true(attribute(in, "WrapText"), false);
  look.shrink = xml_true(attribute(in, "ShrinkToFit"), false);
  look.rotation = (int16_t)number_of(in, "Rotation", 0);
  look.pattern = (uint8_t)number_of(in, "Shade", 0);
  look.indent = (int16_t)number_of(in, "Indent", 0);
  look.unlocked = !xml_true(attribute(in, "Locked"), true);
  look.hidden = xml_true(attribute(in, "Hidden"), false);
  look.ink = read_color(attribute(in, "Fore"), look.ink);
  look.has_ink = look.ink != 0x000000ff;
  look.fill = read_color(attribute(in, "Back"), look.fill);
  look.has_fill = look.pattern != 0;
  look.pattern_color = read_color(attribute(in, "PatternColor"), 0x000000ff);
  if (look.pattern_color == 0x000000ff) {
    look.pattern_color = 0;
  }
  const char *format = attribute(in, "Format");
  look.format =
      format && *format ? workbook_text(in->book, format, strlen(format)) : look.format;
  XmlText rules = {NULL, 0, 0, false};
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (named(in, "Font")) {
      read_font(in, &look);
    } else if (named(in, "StyleBorder")) {
      read_borders(in, &look);
    } else if (in->xml->space == GNUMERIC) {
      xml_copy(in->xml, &rules, NULL);
    }
  }
  look.rules = rules.length ? workbook_text(in->book, rules.text, rules.length) : NULL;
  const int32_t *ends = in->ends[in->book->sheet_count];
  if (workbook_area_valid(area)) {
    look.rules = workbook_rule_grid(in->book, look.rules, area->top, area->left,
                                    ends[0] + 1, ends[1] + 1);
  }
  bool good =
      !rules.failed && look.format && look.font && (!rules.length || look.rules);
  xml_free(&rules);
  return good ? workbook_keep_look(in->book, &look) : NULL;
}

/* What reaches the end of a sheet in the file reaches the end of ours. */
static int32_t stretch(int64_t last, int32_t end, int32_t limit) {
  return last == end || last >= limit ? limit - 1 : (int32_t)last;
}

static void read_styles(Input *in, Sheet *sheet) {
  const int32_t *ends = in->ends[in->book->sheet_count];
  Paints paints = {NULL, 0, 0};
  int depth = in->xml->depth;
  while (!in->book->failed && xml_child(in->xml, depth)) {
    if (!named(in, "StyleRegion")) {
      continue;
    }
    WorkbookArea area = {
        (int32_t)number_of(in, "startRow", -1), (int32_t)number_of(in, "startCol", -1),
        stretch(number_of(in, "endRow", -1), ends[0], WORKBOOK_ROWS),
        stretch(number_of(in, "endCol", -1), ends[1], WORKBOOK_COLUMNS)};
    int region = in->xml->depth;
    while (xml_child(in->xml, region)) {
      if (named(in, "Style")) {
        const WorkbookLook *look = read_style(in, &area);
        if (look && workbook_area_valid(&area)) {
          loader_paint(in->loader, &paints, &area, look);
        }
      }
    }
  }
  if (paints.count) {
    workbook_paint(in->book, &sheet->looks, paints.items, paints.count);
  }
  free(paints.items);
}

static void read_sizes(Input *in, Sheet *sheet, bool rows) {
  double points = xml_number(attribute(in, "DefaultSizePts"), 0);
  int32_t limit = rows ? WORKBOOK_ROWS : WORKBOOK_COLUMNS, next = 0;
  points = points > 0 && points < 10000 ? points : 0;
  const double usual = points > 0 ? points
                       : rows     ? WORKBOOK_ROW_POINTS
                                  : WORKBOOK_COLUMN_POINTS;
  *(rows ? &sheet->row_size : &sheet->column_size) = points;
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (!named(in, rows ? "RowInfo" : "ColInfo")) {
      continue;
    }
    int64_t first = number_of(in, "No", -1), count = number_of(in, "Count", 1);
    Size size;
    memset(&size, 0, sizeof size);
    size.points = xml_number(attribute(in, "Unit"), 0);
    if (size.points < 0 || size.points > 10000) {
      size.points = 0;
    }
    size.fixed = xml_true(attribute(in, "HardSize"), false);
    if (!size.fixed && size.points == usual) {
      size.points = 0;
    }
    size.hidden = xml_true(attribute(in, "Hidden"), false);
    size.collapsed = xml_true(attribute(in, "Collapsed"), false);
    size.level = (uint8_t)(number_of(in, "OutlineLevel", 0) & 15);
    if (first < next || count < 1 || first >= limit) {
      continue;
    }
    size.first = (int32_t)first;
    size.last = (int32_t)(count < limit - first ? first + count : limit) - 1;
    next = size.last + 1;
    workbook_add_size(in->book, rows ? &sheet->rows : &sheet->columns, &size);
  }
}

void gnumeric_open(XmlReader *reader, XmlText *store, const char *elements) {
  store->length = 0;
  xml_put(store, "<elements");
  for (const XmlSpace *space = gnumeric_spaces; space->address; space++) {
    /* The first address of each prefix is the one that files get. */
    bool first = true;
    for (const XmlSpace *other = gnumeric_spaces; other < space; other++) {
      first = first && strcmp(other->prefix, space->prefix) != 0;
    }
    if (first && *space->prefix) {
      xml_put(store, " xmlns:");
      xml_put(store, space->prefix);
      xml_put(store, "=\"");
      xml_put(store, space->address);
      xml_put(store, "\"");
    }
  }
  xml_put(store, ">");
  xml_put(store, elements);
  xml_put(store, "</elements>");
  xml_start(reader, store->text ? store->text : "", store->length, gnumeric_spaces);
  xml_next(reader);
}

bool gnumeric_readable(Workbook *book, const char *elements) {
  XmlReader *reader = workbook_obtain(book, sizeof *reader);
  XmlText store = {NULL, 0, 0, false};
  bool good = false;
  if (reader) {
    gnumeric_open(reader, &store, elements);
    while (xml_next(reader)) {
    }
    good = !reader->problem && !store.failed;
    xml_finish(reader);
  }
  xml_free(&store);
  free(reader);
  return good;
}

/* A result as TYPE:VALUE, which only our own files have. */
static Value read_result(Input *in) {
  Value value = empty_value();
  const char *text = attribute(in, "Result");
  if (text && strlen(text) >= 3 && text[2] == ':') {
    size_t length = strlen(text + 3);
    if (!strncmp(text, "20", 2)) {
      value.kind = FORMULA_LOGICAL;
      value.as.logical = text[3] == 'T';
    } else if (!strncmp(text, "40", 2)) {
      value = number_value(xml_number(text + 3, 0));
    } else if (!strncmp(text, "50", 2) && formula_error_from(text + 3, length)) {
      value.kind = FORMULA_ERROR;
      value.error = (uint8_t)formula_error_from(text + 3, length);
    } else if (!strncmp(text, "60", 2)) {
      value.kind = FORMULA_TEXT;
      value.as.text = text + 3;
      value.length = (uint32_t)length;
    }
  }
  return value;
}

static uint64_t read_hexadecimal(const char *text) {
  uint64_t number = 0;
  for (; text && *text; text++) {
    int digit = *text >= '0' && *text <= '9'   ? *text - '0'
                : *text >= 'a' && *text <= 'f' ? *text - 'a' + 10
                                               : 0;
    number = number << 4 | (uint64_t)digit;
  }
  return number;
}

static bool keep_result(Input *in, Sheet *sheet, int32_t row, int32_t column,
                        const Value *result, uint64_t inputs) {
  Cell *cell =
      result->kind == FORMULA_EMPTY ? NULL : workbook_find(&sheet->cells, row, column);
  return !cell || workbook_save_result(in->book, cell, result, inputs);
}

/* Array members are already allocated by their origin. A cached result
 * must never replace a cell or create a second formula. */
static bool read_array_result(Input *in, Sheet *sheet) {
  int64_t row = number_of(in, "Row", -1), column = number_of(in, "Col", -1);
  if (row < 0 || row >= WORKBOOK_ROWS || column < 0 || column >= WORKBOOK_COLUMNS) {
    return false;
  }
  Cell *cell = workbook_find(&sheet->cells, (int32_t)row, (int32_t)column);
  if (!cell || !cell->part || (!cell->part->row && !cell->part->column)) {
    return false;
  }
  Value result = read_result(in);
  return workbook_set_value(in->book, cell, &result) &&
         workbook_save_result(in->book, cell, &result, 0);
}

static bool read_cell(Input *in, Sheet *sheet) {
  int32_t row = (int32_t)number_of(in, "Row", -1);
  int32_t column = (int32_t)number_of(in, "Col", -1);
  int64_t type = number_of(in, "ValueType", 0), id = number_of(in, "ExprID", -1);
  int64_t rows = number_of(in, "Rows", 0), columns = number_of(in, "Cols", 0);
  const char *format = attribute(in, "ValueFormat");
  const char *marks = NULL;
  if (format && (type == 30 || type == 40 || !strncmp(format, "@[", 2))) {
    marks = workbook_text(in->book, format, strlen(format));
  }
  Value result = read_result(in);
  uint64_t inputs = read_hexadecimal(attribute(in, "ResultInputs"));
  if (result.kind == FORMULA_TEXT) {
    result.as.text = workbook_text(in->book, result.as.text, result.length);
  }
  size_t length = 0;
  const char *text = xml_content(in->xml, &length);
  if (!text || (result.kind == FORMULA_TEXT && !result.as.text)) {
    return false;
  }
  Value value = empty_value();
  if (!type && (text[0] == '=' || (!length && id >= 0))) {
    Formula *shared = id >= 0 ? shared_find(&in->shared, id) : NULL;
    if (shared && !length) {
      return loader_cell(in->loader, sheet, row, column, &result,
                         workbook_hold_formula(shared), NULL) &&
             keep_result(in, sheet, row, column, &result, inputs);
    }
    bool array = rows > 0 && columns > 0;
    Formula *formula = make_formula(in, text, length, row, column, array);
    if (!formula) {
      return false;
    }
    if (array) {
      WorkbookArea area = {row, column, (int32_t)(row + (rows - 1) % WORKBOOK_ROWS),
                           (int32_t)(column + (columns - 1) % WORKBOOK_COLUMNS)};
      if (!loader_array(in->loader, sheet, &area, formula)) {
        return false;
      }
      Cell *origin = workbook_find(&sheet->cells, row, column);
      return result.kind == FORMULA_EMPTY ||
             (origin && workbook_set_value(in->book, origin, &result) &&
              keep_result(in, sheet, row, column, &result, inputs));
    }
    if (id >= 0) {
      shared_add(in->loader, &in->shared, id, formula);
    }
    return loader_cell(in->loader, sheet, row, column, &result, formula, NULL) &&
           keep_result(in, sheet, row, column, &result, inputs);
  }
  if (!type) {
    char typed[48];
    FormulaCalendar calendar = {1900, in->book->from_1904};
    value = formula_read_typed(text, length, calendar, typed);
  } else if (type == 30 || type == 40) {
    value = number_value(xml_number(text, 0));
  } else if (type == 20) {
    value.kind = FORMULA_LOGICAL;
    value.as.logical = xml_true(text, false);
  } else if (type == 50 && formula_error_from(text, length)) {
    value.kind = FORMULA_ERROR;
    value.error = (uint8_t)formula_error_from(text, length);
  } else if (type != 10) {
    value.kind = FORMULA_TEXT;
    value.as.text = text;
    value.length = (uint32_t)length;
  }
  if (value.kind == FORMULA_EMPTY) {
    return true;
  }
  if (!loader_cell(in->loader, sheet, row, column, &value, NULL, NULL)) {
    return false;
  }
  if (marks) {
    Cell *cell = workbook_find(&sheet->cells, row, column);
    if (cell) {
      cell->marks = marks;
    }
  }
  return true;
}

/* Element, Type, whether it has an arrow head and the kind. */
static const struct {
  const char *name, *type;
  int kind;
} object_kinds[] = {{"SheetObjectFilled", "101", 0},
                    {"SheetObjectFilled", "102", 1},
                    {"SheetWidgetFrame", NULL, 2},
                    {"SheetObjectGraphic", "1", 3},
                    {"SheetObjectGraphic", "2", 4},
                    {"SheetWidgetCheckbox", NULL, 5},
                    {"SheetWidgetRadioButton", NULL, 6},
                    {"SheetWidgetButton", NULL, 7},
                    {"SheetWidgetScrollbar", NULL, 8},
                    {"SheetWidgetSpinbutton", NULL, 9},
                    {"SheetWidgetSlider", NULL, 10},
                    {"SheetWidgetList", NULL, 11},
                    {"SheetWidgetCombo", NULL, 12},
                    {"CellComment", NULL, WORKBOOK_NOTE},
                    {"SheetObjectGraph", NULL, WORKBOOK_CHART},
                    {"SheetObjectImage", NULL, WORKBOOK_PICTURE}};

/* Attributes that WorkbookObject holds. The others stay with the element. */
static const char *object_values(int kind) {
  return kind == 2                                ? "ObjectBound Label"
         : kind == 5 || kind == 7                 ? "ObjectBound Label Value"
         : kind == 6                              ? "ObjectBound Label Active"
         : kind >= 8 && kind <= 10                ? "ObjectBound Value"
         : kind >= 11 && kind < WORKBOOK_DRAWINGS ? "ObjectBound Content"
         : kind == WORKBOOK_NOTE                  ? "ObjectBound Text"
                                                  : "ObjectBound";
}

static const char *kept_text(Input *in, const char *name) {
  const char *text = attribute(in, name);
  return text ? workbook_text(in->book, text, strlen(text)) : NULL;
}

static void read_objects(Input *in, Sheet *sheet) {
  WorkbookObject *items = NULL;
  int32_t count = 0, room = 0;
  int depth = in->xml->depth;
  while (!in->book->failed && xml_child(in->xml, depth)) {
    WorkbookObject object;
    memset(&object, 0, sizeof object);
    object.kind = WORKBOOK_OTHER;
    const char *type = attribute(in, "Type");
    for (size_t at = 0; at < sizeof object_kinds / sizeof *object_kinds; at++) {
      if (named(in, object_kinds[at].name) &&
          (!object_kinds[at].type || (type && !strcmp(type, object_kinds[at].type)))) {
        object.kind = object_kinds[at].kind;
        break;
      }
    }
    if (object.kind == 3 && attribute(in, "EndArrowType")) {
      object.kind = 4;
    }
    const char *mode = attribute(in, "AnchorMode");
    bool placed = read_area(attribute(in, "ObjectBound"), &object.area);
    if (mode && strstr(mode, "ABSOLUTE")) {
      object.area = (WorkbookArea){0, 0, 0, 0};
      placed = true;
    }
    object.value = object.kind == 6   ? (double)xml_true(attribute(in, "Active"), false)
                   : object.kind == 5 ? (double)xml_true(attribute(in, "Value"), false)
                                      : xml_number(attribute(in, "Value"), 0);
    object.label = kept_text(in, object.kind == WORKBOOK_NOTE ? "Text" : "Label");
    object.source = kept_text(in, "Content");
    in->text.length = 0;
    if (!xml_copy(in->xml, &in->text, object_values(object.kind)) || !placed) {
      continue;
    }
    object.label = object.label ? object.label : workbook_text(in->book, "", 0);
    object.element = workbook_text(in->book, in->text.text, in->text.length);
    void *grown = items;
    if (object.element && object.label && count < 1 << 20 &&
        workbook_grow(in->book, &grown, &room, count, sizeof *items)) {
      items = grown;
      items[count++] = object;
    }
  }
  if (count && !in->book->failed) {
    sheet->objects = workbook_obtain(in->book, sizeof *sheet->objects);
  }
  if (sheet->objects) {
    sheet->objects->references = 1;
    sheet->objects->count = count;
    sheet->objects->items = items;
  } else {
    free(items);
  }
}

static void read_names(Input *in, int32_t home) {
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    const char *name = NULL;
    WorkbookArea place = {0, 0, 0, 0};
    XmlText value = {NULL, 0, 0, false};
    xml_put(&value, "=");
    int item = in->xml->depth;
    while (xml_child(in->xml, item)) {
      bool is_name = named(in, "name"), is_value = named(in, "value");
      bool is_position = named(in, "position");
      size_t length;
      const char *text = xml_content(in->xml, &length);
      if (text && is_name) {
        name = workbook_text(in->book, text, length);
      } else if (text && is_value) {
        /* Some writers start the value with the sign themselves. */
        value.length = text[0] == '=' ? 0 : 1;
        xml_put_bytes(&value, text, length);
      } else if (text && is_position) {
        read_area(text, &place);
      }
    }
    Formula *formula =
        name && !value.failed
            ? make_formula(in, value.text, value.length, place.top, place.left, false)
            : NULL;
    if (formula) {
      loader_name(in->loader, name, home, formula);
    }
    xml_free(&value);
  }
}

/* The attributes of a sheet that this reader does not use. */
static const char *other_attributes(Input *in) {
  XmlText *out = &in->text;
  const XmlReader *xml = in->xml;
  out->length = 0;
  for (int at = 0; at < xml->attribute_count; at++) {
    const char *name = xml->store.text + xml->attributes[at].name;
    if (xml->attributes[at].space == XML_NONE && strcmp(name, "Visibility") &&
        strcmp(name, "TabColor") && strcmp(name, "TabTextColor")) {
      xml_put_attribute(out, name, xml->store.text + xml->attributes[at].value);
    }
  }
  return out->length ? workbook_text(in->book, out->text, out->length) : NULL;
}

static void read_ends(Input *in) {
  int depth = in->xml->depth, count = 0;
  while (xml_child(in->xml, depth)) {
    int64_t rows = number_of(in, "Rows", 0), columns = number_of(in, "Cols", 0);
    if (named(in, "SheetName") && count < WORKBOOK_SHEETS) {
      in->ends[count][0] =
          rows > 0 && rows <= WORKBOOK_ROWS ? (int32_t)rows - 1 : 65535;
      in->ends[count++][1] =
          columns > 0 && columns <= WORKBOOK_COLUMNS ? (int32_t)columns - 1 : 255;
    }
  }
}

static bool read_sheet(Input *in) {
  Workbook *book = in->book;
  if (book->sheet_count >= WORKBOOK_SHEETS) {
    in->loader->problem = "The document has too many sheets";
    return false;
  }
  Sheet *sheet = workbook_new_sheet(book, "");
  if (!sheet) {
    return false;
  }
  const char *visible = attribute(in, "Visibility");
  sheet->visible = !visible || !strcmp(visible, "GNM_SHEET_VISIBILITY_VISIBLE");
  sheet->secret = visible && !strcmp(visible, "GNM_SHEET_VISIBILITY_VERY_HIDDEN");
  sheet->tab_color = read_color(attribute(in, "TabColor"), 0);
  sheet->tab_text = read_color(attribute(in, "TabTextColor"), 0);
  sheet->attributes = other_attributes(in);
  in->before.length = in->after.length = 0;
  XmlText *other = &in->before;
  int depth = in->xml->depth;
  bool good = true;
  while (good && !book->failed && xml_child(in->xml, depth)) {
    size_t length;
    if (named(in, "Name")) {
      const char *name = xml_content(in->xml, &length);
      sheet->name = name ? workbook_text(book, name, length) : sheet->name;
    } else if (named(in, "MaxCol") || named(in, "MaxRow")) {
      continue;
    } else if (named(in, "Zoom")) {
      sheet->zoom = xml_number(xml_content(in->xml, &length), 1);
    } else if (named(in, "Names")) {
      read_names(in, sheet->id);
    } else if (named(in, "Styles")) {
      read_styles(in, sheet);
      other = &in->after;
    } else if (named(in, "Cols")) {
      read_sizes(in, sheet, false);
    } else if (named(in, "Rows")) {
      read_sizes(in, sheet, true);
    } else if (named(in, "Objects")) {
      read_objects(in, sheet);
    } else if (named(in, "Cells")) {
      int cells = in->xml->depth;
      other = &in->after;
      while (good && !book->failed && xml_child(in->xml, cells)) {
        good = named(in, "ArrayResult") ? read_array_result(in, sheet)
                                        : !named(in, "Cell") || read_cell(in, sheet);
      }
    } else if (xml_is(in->xml, VISUAL_XML, "visuals")) {
      read_visuals(in->loader, sheet, in->xml);
    } else if (xml_is(in->xml, TABLE_XML, "tables")) {
      read_tables(in->loader, sheet, in->xml);
    } else if (xml_is(in->xml, PIVOT_XML, "pivots")) {
      read_pivots(in->loader, sheet, in->xml);
    } else if (named(in, "MergedRegions")) {
      int merges = in->xml->depth;
      while (xml_child(in->xml, merges)) {
        WorkbookArea area;
        if (named(in, "Merge") && read_area(xml_content(in->xml, &length), &area)) {
          workbook_add_merge(book, sheet, &area);
        }
      }
    } else {
      good = xml_copy(in->xml, other, NULL);
    }
  }
  sheet->before = in->before.length
                      ? workbook_text(book, in->before.text, in->before.length)
                      : NULL;
  sheet->after =
      in->after.length ? workbook_text(book, in->after.text, in->after.length) : NULL;
  sheet->name = loader_sheet_name(in->loader, sheet->name);
  if (!good || book->failed || !sheet->name) {
    workbook_drop_sheet(book, sheet);
    return false;
  }
  return workbook_append_sheet(book, sheet);
}

static bool read_book(Input *in) {
  Workbook *book = in->book;
  XmlText before = {NULL, 0, 0, false}, after = {NULL, 0, 0, false};
  XmlText *other = &before;
  int depth = in->xml->depth;
  bool good = true;
  while (good && !book->failed && xml_child(in->xml, depth)) {
    if (named(in, "Version")) {
      continue;
    }
    if (named(in, "SheetNameIndex")) {
      read_ends(in);
    } else if (named(in, "DateConvention")) {
      size_t length;
      const char *text = xml_content(in->xml, &length);
      book->from_1904 = text && strstr(text, "1904");
    } else if (named(in, "Calculation")) {
      const char *dates = attribute(in, "DateConvention");
      book->from_1904 = book->from_1904 || (dates && strstr(dates, "1904"));
      book->iterate = xml_true(attribute(in, "EnableIteration"), true);
      int64_t rounds = number_of(in, "MaxIterations", 100);
      book->iterations = rounds >= 1 && rounds <= 32767 ? (int32_t)rounds : 100;
      double tolerance = xml_number(attribute(in, "IterationTolerance"), 0.001);
      book->tolerance = tolerance >= 0 ? tolerance : 0.001;
    } else if (named(in, "Names")) {
      read_names(in, -1);
    } else if (named(in, "Sheets")) {
      int sheets = in->xml->depth;
      while (good && xml_child(in->xml, sheets)) {
        good = !named(in, "Sheet") || read_sheet(in);
      }
      other = &after;
    } else {
      good = xml_copy(in->xml, other, NULL);
    }
  }
  book->before = before.length ? workbook_text(book, before.text, before.length) : NULL;
  book->after = after.length ? workbook_text(book, after.text, after.length) : NULL;
  good = good && !before.failed && !after.failed && !in->xml->problem;
  xml_free(&before);
  xml_free(&after);
  return good;
}

bool workbook_read_gnumeric(Loader *loader, const char *text, size_t length) {
  Input in;
  memset(&in, 0, sizeof in);
  in.loader = loader;
  in.book = loader->book;
  in.xml = workbook_obtain(in.book, sizeof *in.xml);
  if (!in.xml) {
    return false;
  }
  for (int at = 0; at < WORKBOOK_SHEETS; at++) {
    in.ends[at][0] = 65535;
    in.ends[at][1] = 255;
  }
  xml_start(in.xml, text, length, gnumeric_spaces);
  bool good = xml_next(in.xml) == XML_OPEN && xml_is(in.xml, GNUMERIC, "Workbook");
  if (!good && !in.xml->problem) {
    loader->problem = "The file is not a Gnumeric workbook";
  }
  good = good && read_book(&in);
  if (in.xml->problem) {
    loader->problem = in.xml->problem;
  }
  shared_drop(&in.shared);
  xml_free(&in.text);
  xml_free(&in.before);
  xml_free(&in.after);
  xml_finish(in.xml);
  free(in.xml);
  return good;
}

/* -------------------------------------------------------------------------- writing */

static void put_element(XmlText *out, const char *name, const char *text,
                        size_t length) {
  xml_put(out, "<gnm:");
  xml_put(out, name);
  xml_put(out, ">");
  xml_put_text(out, text, length);
  xml_put(out, "</gnm:");
  xml_put(out, name);
  xml_put(out, ">");
}

bool gnumeric_expression(Loader *loader, XmlText *out, const char *name,
                         const char *text, size_t length, int32_t row, int32_t column) {
  FormulaTree *tree = formula_parse(text, length);
  if (!tree) {
    return false;
  }
  Arena *arena = &loader->book->arena;
  FormulaMark mark = formula_mark(arena);
  FormulaText moved;
  XmlText written = {NULL, 0, 0, false};
  memset(&moved, 0, sizeof moved);
  moved.arena = arena;
  formula_wrap(tree, -row, -column, RULE_ROWS, RULE_COLUMNS, &moved);
  gnumeric_formula(&written, moved.text + 1, moved.length - 1);
  put_element(out, name, written.text ? written.text : "", written.length);
  out->failed = out->failed || moved.failed || written.failed;
  xml_free(&written);
  formula_release(arena, mark);
  formula_tree_free(tree);
  return true;
}

void gnumeric_flag(XmlText *out, const char *name, bool value) {
  char start[48];
  snprintf(start, sizeof start, " %s=\"", name);
  /* A damaged file may say it twice in one tag. */
  size_t tag = out->text ? out->length : 0;
  while (tag && out->text[tag - 1] != '<') {
    tag--;
  }
  if (out->text && strstr(out->text + tag, start)) {
    return;
  }
  xml_put_attribute(out, name, value ? "1" : "0");
}

void gnumeric_color(XmlText *out, const char *name, uint32_t color) {
  char text[24];
  snprintf(text, sizeof text, "%X:%X:%X", (unsigned)(color >> 24) * 0x101u,
           (unsigned)(color >> 16 & 255) * 0x101u,
           (unsigned)(color >> 8 & 255) * 0x101u);
  xml_put_attribute(out, name, text);
}

void gnumeric_put_changes(XmlText *out, const WorkbookLook *look, unsigned changes) {
  bool font = changes & (CHANGE_FONT | CHANGE_SIZE | CHANGE_BOLD | CHANGE_ITALIC |
                         CHANGE_UNDERLINE | CHANGE_STRIKE | CHANGE_SCRIPT);
  xml_put(out, "<gnm:Style");
  if (changes & CHANGE_INK) {
    gnumeric_color(out, "Fore", look->ink);
  }
  if (changes & CHANGE_FILL) {
    xml_put_integer(out, "Shade", look->pattern);
    gnumeric_color(out, "Back", look->fill);
    if (look->pattern > 1) {
      gnumeric_color(out, "PatternColor", look->pattern_color);
    }
  }
  if (changes & CHANGE_FORMAT) {
    xml_put_attribute(out, "Format", look->format);
  }
  if (!font && !(changes & CHANGE_BORDERS)) {
    xml_put(out, "/>");
    return;
  }
  xml_put(out, ">");
  if (font) {
    xml_put(out, "<gnm:Font");
    if (changes & CHANGE_SIZE) {
      xml_put_number(out, "Unit", look->size);
    }
    if (changes & CHANGE_BOLD) {
      gnumeric_flag(out, "Bold", look->bold);
    }
    if (changes & CHANGE_ITALIC) {
      gnumeric_flag(out, "Italic", look->italic);
    }
    if (changes & CHANGE_UNDERLINE) {
      xml_put_integer(out, "Underline", look->underline);
    }
    if (changes & CHANGE_STRIKE) {
      gnumeric_flag(out, "StrikeThrough", look->strike);
    }
    if (changes & CHANGE_SCRIPT) {
      xml_put_integer(out, "Script", look->script);
    }
    if (changes & CHANGE_FONT) {
      xml_put(out, ">");
      xml_put_text(out, look->font, strlen(look->font));
      xml_put(out, "</gnm:Font>");
    } else {
      xml_put(out, "/>");
    }
  }
  if (changes & CHANGE_BORDERS) {
    gnumeric_borders(out, look);
  }
  xml_put(out, "</gnm:Style>");
}

static void put_mark(XmlText *out, const char *what, const char *value, size_t start,
                     size_t end) {
  char places[64];
  snprintf(places, sizeof places, ":%lu:%lu]", (unsigned long)start,
           (unsigned long)end);
  xml_put(out, out->length ? "[" : "@[");
  xml_put(out, what);
  xml_put(out, "=");
  xml_put(out, value);
  xml_put(out, places);
}

void gnumeric_put_marks(XmlText *marks, const WorkbookLook *look, unsigned changes,
                        size_t start, size_t end) {
  char value[32];
  if (end <= start) {
    return;
  }
  if (changes & CHANGE_FONT) {
    put_mark(marks, "family", look->font, start, end);
  }
  if (changes & CHANGE_SIZE) {
    snprintf(value, sizeof value, "%d", (int)(look->size * 1024));
    put_mark(marks, "size", value, start, end);
  }
  if (changes & CHANGE_BOLD) {
    put_mark(marks, "bold", look->bold ? "1" : "0", start, end);
  }
  if (changes & CHANGE_ITALIC) {
    put_mark(marks, "italic", look->italic ? "1" : "0", start, end);
  }
  if (changes & CHANGE_STRIKE) {
    put_mark(marks, "strikethrough", look->strike ? "1" : "0", start, end);
  }
  if (changes & CHANGE_UNDERLINE) {
    put_mark(marks, "underline",
             look->underline > 1 ? "double"
             : look->underline   ? "single"
                                 : "none",
             start, end);
  }
  if ((changes & CHANGE_SCRIPT) && look->script) {
    put_mark(marks, look->script > 0 ? "superscript" : "subscript", "1", start, end);
  }
  if (changes & CHANGE_INK) {
    snprintf(value, sizeof value, "%02xx%02xx%02x", (unsigned)(look->ink >> 24),
             (unsigned)(look->ink >> 16 & 255), (unsigned)(look->ink >> 8 & 255));
    put_mark(marks, "color", value, start, end);
  }
}

void gnumeric_put_view(XmlText *out, const WorkbookArea *corner,
                       const WorkbookArea *frozen, const WorkbookArea *rest) {
  xml_put(out, "<gnm:SheetLayout TopLeft=\"");
  put_area(out, corner);
  if (frozen) {
    xml_put(out, "\"><gnm:FreezePanes FrozenTopLeft=\"");
    put_area(out, frozen);
    xml_put(out, "\" UnfrozenTopLeft=\"");
    put_area(out, rest);
    xml_put(out, "\"/></gnm:SheetLayout>");
  } else {
    xml_put(out, "\"/>");
  }
}

/* ECMA-376, Gnumeric and ODF 1.3 table:operator. */
const char *const filter_ops[6][3] = {
    {"equal", "eq", "="}, {"notEqual", "ne", "!="},
    {"lessThan", "lt", "<"}, {"lessThanOrEqual", "lte", "<="},
    {"greaterThan", "gt", ">"}, {"greaterThanOrEqual", "gte", ">="}};

/* A Gnumeric expression has room for two comparisons. Keep longer OR lists
 * and mixtures with empty cells as a single typed extension. */
bool filter_choice(Workbook *book, FilterField *field, const char *value, bool numeric) {
  if (!value) return false;
  field->literal |= strpbrk(value, "*?~") != NULL;
  for (int i = 0; i < 2; i++) {
    if (!field->op[i]) {
      field->op[i] = "eq";
      field->value[i] = value;
      field->numeric[i] = numeric;
      return true;
    }
  }
  FilterChoice *item = formula_allocate(&book->arena, sizeof *item);
  if (!item) { book->failed = true; return false; }
  *item = (FilterChoice){NULL, value, numeric};
  if (field->last) field->last->next = item;
  else field->first = item;
  field->last = item;
  return true;
}

static void put_choice(XmlText *out, const char *value, bool numeric) {
  xml_put(out, "<zf:item");
  xml_put_attribute(out, "value", value);
  xml_put_integer(out, "numeric", numeric);
  xml_put(out, "/>");
}

/* Checked against files saved by ssconvert 1.12. Value holds the type
 * number and ValueType holds the actual operand in this format. */
void gnumeric_put_field(XmlText *out, const FilterField *field) {
  if (field->kind) {
    xml_put(out, "<zf:rule");
    xml_put_integer(out, "Index", field->index);
    xml_put_attribute(out, "kind", field->kind);
    if (field->set) xml_put_attribute(out, "set", field->set);
    xml_put_integer(out, "target", field->target);
    xml_put(out, "/>");
    return;
  }
  if (field->dates || field->first || (field->blanks && field->op[0]) || field->literal) {
    xml_put(out, "<zf:choices");
    xml_put_integer(out, "Index", field->index);
    xml_put_integer(out, "blank", field->blanks);
    if (field->dates) xml_put_integer(out, "dates", 1);
    xml_put(out, ">");
    for (DateGroup *d = field->dates; d; d = d->next) {
      xml_put(out, "<zf:interval");
      xml_put_number(out, "start", d->start);
      xml_put_number(out, "end", d->end);
      xml_put(out, "/>");
    }
    for (int i = 0; i < 2 && field->op[i]; i++)
      put_choice(out, field->value[i], field->numeric[i]);
    for (FilterChoice *it = field->first; it; it = it->next)
      put_choice(out, it->value, it->numeric);
    xml_put(out, "</zf:choices>");
    return;
  }
  xml_put(out, "<gnm:Field");
  xml_put_integer(out, "Index", field->index);
  if (field->blanks) {
    xml_put_attribute(out, "Type", "blanks");
  } else if (field->bucket) {
    xml_put_attribute(out, "Type", "bucket");
    xml_put_integer(out, "top", field->top);
    xml_put_integer(out, "items", field->items);
    xml_put_integer(out, "rel_range", field->items);
    xml_put_number(out, "count", field->count);
  } else {
    xml_put_attribute(out, "Type", "expr");
    for (int i = 0; i < 2 && field->op[i]; i++) {
      xml_put_attribute(out, i ? "Op1" : "Op0", field->op[i]);
      xml_put_integer(out, i ? "Value1" : "Value0", field->numeric[i] ? 40 : 60);
      xml_put_attribute(out, i ? "ValueType1" : "ValueType0", field->value[i]);
    }
    if (field->op[1]) {
      xml_put_integer(out, "IsAnd", field->both);
    }
  }
  xml_put(out, "/>");
}

void gnumeric_put_filter(XmlText *out, const WorkbookArea *area, const XmlText *fields, bool partial) {
  xml_put(out, "<gnm:Filters><gnm:Filter");
  if (partial) xml_put_attribute(out, "zf:partial", "1");
  xml_put(out, " Area=\"");
  put_area(out, area);
  if (fields->length) {
    xml_put(out, "\">");
    xml_put_bytes(out, fields->text, fields->length);
    xml_put(out, "</gnm:Filter></gnm:Filters>");
  } else {
    xml_put(out, "\"/></gnm:Filters>");
  }
  out->failed |= fields->failed;
}

void gnumeric_put_link(XmlText *out, const char *address, const char *place,
                       const char *tip) {
  XmlText target = {NULL, 0, 0, false};
  const char *type = "GnmHLinkCurWB";
  if (address && *address) {
    const char *colon = strchr(address, ':'), *slash = strchr(address, '/');
    type = !strncmp(address, "mailto:", 7) ? "GnmHLinkEMail"
           : !colon || (slash && slash < colon) || !strncmp(address, "file:", 5)
               ? "GnmHLinkExternal"
               : "GnmHLinkURL";
    xml_put(&target, address);
    xml_put(&target, place && *place ? "#" : "");
  }
  xml_put(&target, place ? place : "");
  if (target.length) {
    xml_put(out, "<gnm:HyperLink");
    xml_put_attribute(out, "type", type);
    xml_put_attribute(out, "target", target.text);
    if (tip && *tip) {
      xml_put_attribute(out, "tip", tip);
    }
    xml_put(out, "/>");
  }
  xml_free(&target);
}

/* $A$1:$B$2 */
static void put_fixed(XmlText *out, const WorkbookArea *area) {
  XmlText text = {NULL, 0, 0, false};
  put_area(&text, area);
  for (size_t at = 0; at < text.length; at++) {
    char letter = text.text[at];
    bool digit = letter >= '0' && letter <= '9';
    bool before = at > 0 && text.text[at - 1] >= '0' && text.text[at - 1] <= '9';
    if (at == 0 || (at > 0 && text.text[at - 1] == ':') || (digit && !before)) {
      xml_put(out, "$");
    }
    xml_put_bytes(out, &letter, 1);
  }
  xml_free(&text);
}

/* Some conditions have no formula in the file. This is what 18.18.12 says they mean,
 * for the first cell of the first area. */
static void meant_formula(XmlText *out, const Condition *condition, const char *areas,
                          const WorkbookArea *first) {
  const char *type = condition->type;
  const WorkbookArea corner = {first->top, first->left, first->top, first->left};
  XmlText all = {NULL, 0, 0, false}, cell = all;
  char rank[24];
  int64_t wanted = condition->rank;
  snprintf(rank, sizeof rank, "%d",
           (int)(wanted > 0 && wanted <= 1000000 ? wanted : 10));
  put_fixed(&all, first);
  put_area(&cell, &corner);
  bool same = !strcmp(type, "duplicateValues"), top = !strcmp(type, "top10");
  if (all.failed || cell.failed) {
    out->failed = true;
  } else if (same || !strcmp(type, "uniqueValues")) {
    WorkbookArea area;
    xml_put(out, "=0");
    while ((areas = next_area(areas, &area))) {
      xml_put(out, "+COUNTIF(");
      put_fixed(out, &area);
      xml_put(out, ",");
      xml_put(out, cell.text);
      xml_put(out, ")");
    }
    xml_put(out, same ? ">1" : "=1");
  } else if (top || (!strcmp(type, "aboveAverage") && !condition->spread)) {
    xml_put(out, "=AND(ISNUMBER(");
    xml_put(out, cell.text);
    xml_put(out, "),");
    xml_put(out, cell.text);
    if (top) {
      xml_put(out, condition->bottom ? "<=SMALL(" : ">=LARGE(");
      xml_put(out, all.text);
      xml_put(out, condition->percent ? ",MAX(1,INT(COUNT(" : ",MIN(");
      xml_put(out, condition->percent ? all.text : rank);
      xml_put(out, condition->percent ? ")*" : ",COUNT(");
      xml_put(out, condition->percent ? rank : all.text);
      xml_put(out, condition->percent ? "/100))))" : "))))");
    } else {
      xml_put(out, condition->above ? ">" : "<");
      xml_put(out, condition->equal ? "=AVERAGE(" : "AVERAGE(");
      xml_put(out, all.text);
      xml_put(out, "))");
    }
  }
  xml_free(&all);
  xml_free(&cell);
}

void gnumeric_put_condition(Loader *loader, XmlText *out, int code,
                            const char *const formulas[2], const Condition *condition,
                            const char *areas, const WorkbookArea *base,
                            const char *changes) {
  size_t start = out->length;
  int count = 0;
  xml_put(out, "<gnm:Condition");
  xml_put_integer(out, "Operator", code);
  xml_put(out, ">");
  for (int at = 0; at < 2 && formulas[at]; at++) {
    count +=
        gnumeric_expression(loader, out, count ? "Expression1" : "Expression0",
                            formulas[at], strlen(formulas[at]), base->top, base->left);
  }
  if (!count && code == CONDITION_FORMULA) {
    XmlText made = {NULL, 0, 0, false};
    WorkbookArea first = *base;
    next_area(areas, &first);
    meant_formula(&made, condition, areas, &first);
    if (made.length && !made.failed &&
        gnumeric_expression(loader, out, "Expression0", made.text, made.length,
                            first.top, first.left)) {
      count++;
    }
    xml_free(&made);
  }
  xml_put(out, changes ? changes : "<gnm:Style/>");
  xml_put(out, "</gnm:Condition>");
  if (code < 0 || count < (code <= 1 ? 2 : 1)) {
    out->length = start;
  }
}

void gnumeric_put_check(Loader *loader, XmlText *out, const Check *check,
                        const WorkbookArea *first) {
  const char *type = check->type;
  bool compared =
      strcmp(type, "ANY") && strcmp(type, "IN_LIST") && strcmp(type, "CUSTOM");
  size_t start = out->length;
  int count = 0;
  xml_put(out, "<gnm:Validation Style=\"GNM_VALIDATION_STYLE_");
  xml_put(out, check->alarm);
  xml_put(out, "\" Type=\"GNM_VALIDATION_TYPE_");
  xml_put(out, type);
  xml_put(out, compared ? "\" Operator=\"GNM_VALIDATION_OP_" : "");
  xml_put(out, compared ? check->compare : "");
  xml_put(out, "\"");
  gnumeric_flag(out, "AllowBlank", check->blank);
  gnumeric_flag(out, "UseDropdown", check->list);
  if (check->title && *check->title) {
    xml_put_attribute(out, "Title", check->title);
  }
  if (check->message && *check->message) {
    xml_put_attribute(out, "Message", check->message);
  }
  xml_put(out, ">");
  for (int at = 0; at < 2; at++) {
    const char *formula = check->formulas[at];
    count += formula &&
             gnumeric_expression(loader, out, at ? "Expression1" : "Expression0",
                                 formula, strlen(formula), first->top, first->left);
  }
  xml_put(out, "</gnm:Validation>");
  if (!count) {
    out->length = start;
  }
  if ((check->hint_title && *check->hint_title) || (check->hint && *check->hint)) {
    xml_put(out, "<gnm:InputMessage");
    xml_put_attribute(out, "Title", check->hint_title ? check->hint_title : "");
    xml_put_attribute(out, "Message", check->hint ? check->hint : "");
    xml_put(out, "/>");
  }
}

void printing_start(Printing *printing) {
  static const double margins[6] = {72, 72, 54, 54, 36, 36};
  memset(printing, 0, sizeof *printing);
  memcpy(printing->margins, margins, sizeof margins);
  printing->scale = 100;
  printing->wide = printing->high = 1;
}

static const char *print_sides[] = {"top",   "bottom", "left",
                                    "right", "header", "footer"};

/* Takes over what <gnm:PrintInformation> says. Elements other than it are skipped. */
void gnumeric_read_printing(Workbook *book, XmlReader *xml, Printing *printing) {
  Input in;
  size_t length;
  memset(&in, 0, sizeof in);
  in.book = book;
  in.xml = xml;
  int depth = xml->depth;
  while (xml_child(xml, depth)) {
    const struct {
      const char *name;
      bool *value;
    } flags[] = {{"vcenter", &printing->middle},  {"hcenter", &printing->centered},
                 {"grid", &printing->lines},      {"titles", &printing->titles},
                 {"monochrome", &printing->gray}, {"draft", &printing->draft}};

    for (size_t at = 0; at < sizeof flags / sizeof *flags; at++) {
      if (named(&in, flags[at].name)) {
        *flags[at].value = xml_true(attribute(&in, "value"), false);
      }
    }
    if (named(&in, "Margins")) {
      int inner = xml->depth;
      while (xml_child(xml, inner)) {
        for (int side = 0; side < 6; side++) {
          if (named(&in, print_sides[side])) {
            printing->margins[side] =
                xml_number(attribute(&in, "Points"), printing->margins[side]);
          }
        }
      }
    } else if (named(&in, "Scale")) {
      const char *type = attribute(&in, "type");
      printing->fits = type && !strcmp(type, "size_fit");
      printing->scale = (int64_t)xml_number(attribute(&in, "percentage"), 100);
      printing->wide = number_of(&in, "cols", 0);
      printing->high = number_of(&in, "rows", 0);
    } else if (named(&in, "Header") || named(&in, "Footer")) {
      static const char *const parts[] = {"Left", "Middle", "Right"};
      int first = named(&in, "Footer") ? 3 : 0;
      for (int at = 0; at < 3; at++) {
        printing->headings[first + at] = kept_text(&in, parts[at]);
      }
    } else if (named(&in, "comments")) {
      const char *place = attribute(&in, "placement");
      printing->no_notes = place && strstr(place, "NONE");
    } else if (named(&in, "order") || named(&in, "orientation") ||
               named(&in, "paper")) {
      bool order = named(&in, "order"), paper = named(&in, "paper");
      const char *text = xml_content(xml, &length);
      if (!text) {
        continue;
      }
      if (order) {
        printing->across = !strcmp(text, "r_then_d");
      } else if (paper) {
        printing->paper = workbook_text(book, text, length);
      } else {
        printing->landscape = strstr(text, "landscape") != NULL;
      }
    } else if (named(&in, "hPageBreaks") || named(&in, "vPageBreaks")) {
      xml_copy(xml, &printing->breaks, NULL);
    }
  }
}

static void put_setting(XmlText *out, const char *name, bool value) {
  xml_put(out, "<gnm:");
  xml_put(out, name);
  gnumeric_flag(out, "value", value);
  xml_put(out, "/>");
}

void gnumeric_put_printing(XmlText *out, const Printing *printing) {
  static const char *const parts[] = {"Left", "Middle", "Right"};
  xml_put(out, "<gnm:PrintInformation><gnm:Margins>");
  for (int at = 0; at < 6; at++) {
    xml_put(out, "<gnm:");
    xml_put(out, print_sides[at]);
    xml_put_number(out, "Points", printing->margins[at]);
    xml_put(out, " PrefUnit=\"mm\"/>");
  }
  xml_put(out, "</gnm:Margins>");
  if (printing->fits) {
    xml_put(out, "<gnm:Scale type=\"size_fit\"");
    xml_put_integer(out, "cols", printing->wide);
    xml_put_integer(out, "rows", printing->high);
  } else {
    xml_put(out, "<gnm:Scale type=\"percentage\"");
    xml_put_integer(out, "percentage", printing->scale);
  }
  xml_put(out, "/>");
  put_setting(out, "vcenter", printing->middle);
  put_setting(out, "hcenter", printing->centered);
  put_setting(out, "grid", printing->lines);
  put_setting(out, "monochrome", printing->gray);
  put_setting(out, "draft", printing->draft);
  put_setting(out, "titles", printing->titles);
  if (printing->no_notes) {
    xml_put(out, "<gnm:comments placement=\"GNM_PRINT_COMMENTS_NONE\"/>");
  }
  xml_put(out, printing->across ? "<gnm:order>r_then_d</gnm:order>"
                                : "<gnm:order>d_then_r</gnm:order>");
  xml_put(out, printing->landscape ? "<gnm:orientation>landscape</gnm:orientation>"
                                   : "<gnm:orientation>portrait</gnm:orientation>");
  for (int at = 0; at < 6; at++) {
    if (at % 3 == 0) {
      xml_put(out, at ? "<gnm:Footer" : "<gnm:Header");
    }
    xml_put_attribute(out, parts[at % 3],
                      printing->headings[at] ? printing->headings[at] : "");
    xml_put(out, at % 3 == 2 ? "/>" : "");
  }
  if (printing->paper) {
    xml_put(out, "<gnm:paper>");
    xml_put(out, printing->paper);
    xml_put(out, "</gnm:paper>");
  }
  xml_put(out, printing->breaks.text ? printing->breaks.text : "");
  xml_put(out, "</gnm:PrintInformation>");
}

void gnumeric_borders(XmlText *out, const WorkbookLook *look) {
  bool open = false;
  for (const Word *side = borders; side->word; side++) {
    const WorkbookBorder *border = &look->borders[side->value];
    if (border->style) {
      xml_put(out, open ? "<gnm:" : "<gnm:StyleBorder><gnm:");
      open = true;
      xml_put(out, side->word);
      xml_put_integer(out, "Style", border->style);
      gnumeric_color(out, "Color", border->color);
      xml_put(out, "/>");
    }
  }
  xml_put(out, open ? "</gnm:StyleBorder>" : "");
}

static void put_style(XmlText *out, const WorkbookLook *look) {
  xml_put(out, "<gnm:Style");
  xml_put_attribute(out, "HAlign", word_text(aligns, look->align));
  xml_put_attribute(out, "VAlign", word_text(verticals, look->vertical));
  gnumeric_flag(out, "WrapText", look->wrap);
  gnumeric_flag(out, "ShrinkToFit", look->shrink);
  xml_put_integer(out, "Rotation", look->rotation);
  xml_put_integer(out, "Shade", look->has_fill && !look->pattern ? 1 : look->pattern);
  xml_put_integer(out, "Indent", look->indent);
  gnumeric_flag(out, "Locked", !look->unlocked);
  gnumeric_flag(out, "Hidden", look->hidden);
  gnumeric_color(out, "Fore", look->ink);
  gnumeric_color(out, "Back", look->fill);
  gnumeric_color(out, "PatternColor", look->pattern_color);
  xml_put_attribute(out, "Format", look->format);
  xml_put(out, "><gnm:Font");
  xml_put_number(out, "Unit", look->size);
  gnumeric_flag(out, "Bold", look->bold);
  gnumeric_flag(out, "Italic", look->italic);
  xml_put_integer(out, "Underline", look->underline);
  gnumeric_flag(out, "StrikeThrough", look->strike);
  xml_put_integer(out, "Script", look->script);
  xml_put(out, ">");
  xml_put_text(out, look->font, strlen(look->font));
  xml_put(out, "</gnm:Font>");
  gnumeric_borders(out, look);
  xml_put(out, look->rules ? look->rules : "");
  xml_put(out, "</gnm:Style>");
}

static void put_region(void *state, const WorkbookArea *area,
                       const WorkbookLook *look) {
  XmlText *out = state;
  xml_put(out, "<gnm:StyleRegion");
  xml_put_integer(out, "startCol", area->left);
  xml_put_integer(out, "startRow", area->top);
  xml_put_integer(out, "endCol", area->right);
  xml_put_integer(out, "endRow", area->bottom);
  xml_put(out, ">");
  put_style(out, look);
  xml_put(out, "</gnm:StyleRegion>\n");
}

static void put_sizes(XmlText *out, const Sheet *sheet, bool rows) {
  const Sizes *sizes = rows ? sheet->rows : sheet->columns;
  double points = rows ? sheet->row_size : sheet->column_size;
  xml_put(out, rows ? "<gnm:Rows" : "<gnm:Cols");
  if (points > 0) {
    xml_put_number(out, "DefaultSizePts", points);
  }
  xml_put(out, ">");
  for (int32_t at = 0; sizes && at < sizes->count; at++) {
    const Size *size = &sizes->items[at];
    xml_put(out, rows ? "<gnm:RowInfo" : "<gnm:ColInfo");
    xml_put_integer(out, "No", size->first);
    xml_put_number(out, "Unit",
                   size->points > 0 ? size->points
                   : points > 0     ? points
                   : rows           ? WORKBOOK_ROW_POINTS
                                    : WORKBOOK_COLUMN_POINTS);
    if (size->fixed) {
      gnumeric_flag(out, "HardSize", true);
    }
    if (size->hidden) {
      gnumeric_flag(out, "Hidden", true);
    }
    if (size->collapsed) {
      gnumeric_flag(out, "Collapsed", true);
    }
    if (size->level) {
      xml_put_integer(out, "OutlineLevel", size->level);
    }
    if (size->last > size->first) {
      xml_put_integer(out, "Count", size->last - size->first + 1);
    }
    xml_put(out, "/>");
  }
  xml_put(out, rows ? "</gnm:Rows>\n" : "</gnm:Cols>\n");
}

/* What a new drawing or control holds besides its place and value. */
const char *gnumeric_object_element(int kind) {
#define FILLED                                                                         \
  "><Style type=\"GOStyle\"><outline auto-dash=\"1\" auto-width=\"1\" "                \
  "auto-color=\"1\"/><fill type=\"pattern\" auto-type=\"1\" is-auto=\"1\" "            \
  "auto-fore=\"1\"><pattern type=\"solid\" fore=\"0:0:0:FF\" back=\"FF:FF:FF:FF\" "    \
  "auto-pattern=\"1\"/></fill></Style></gnm:SheetObjectFilled>"
#define LINE                                                                           \
  "><Style type=\"GOStyle\"><line auto-dash=\"1\" auto-width=\"1\" "                   \
  "auto-color=\"1\"/></Style></gnm:SheetObjectGraphic>"
#define PLACE " ObjectOffset=\"0 0 1 1\" Direction=\"17\" Print="
#define RANGE " Min=\"0\" Max=\"100\" Inc=\"1\" Page=\"10\""
  static const char *const elements[WORKBOOK_DRAWINGS] = {
      "<gnm:SheetObjectFilled" PLACE "\"1\" Type=\"101\"" FILLED,
      "<gnm:SheetObjectFilled" PLACE "\"1\" Type=\"102\"" FILLED,
      "<gnm:SheetWidgetFrame" PLACE "\"1\"/>",
      "<gnm:SheetObjectGraphic" PLACE "\"1\" Type=\"1\"" LINE,
      "<gnm:SheetObjectGraphic" PLACE "\"1\" Type=\"1\" EndArrowType=\"kite\" "
      "EndArrowShapeA=\"8\" EndArrowShapeB=\"10\" EndArrowShapeC=\"3\"" LINE,
      "<gnm:SheetWidgetCheckbox" PLACE "\"1\"/>",
      "<gnm:SheetWidgetRadioButton" PLACE "\"1\" Value=\"\" ValueType=\"10\"/>",
      "<gnm:SheetWidgetButton" PLACE "\"0\"/>",
      "<gnm:SheetWidgetScrollbar" PLACE "\"0\"" RANGE " Horizontal=\"1\"/>",
      "<gnm:SheetWidgetSpinbutton" PLACE "\"0\"" RANGE "/>",
      "<gnm:SheetWidgetSlider" PLACE "\"0\"" RANGE " Horizontal=\"1\"/>",
      "<gnm:SheetWidgetList" PLACE "\"0\" OutputAsIndex=\"1\"/>",
      "<gnm:SheetWidgetCombo" PLACE "\"0\" OutputAsIndex=\"1\"/>"};
  return kind < WORKBOOK_DRAWINGS ? elements[kind]
                                  : "<gnm:CellComment ObjectOffset=\"1 0 1 0\" "
                                    "Direction=\"17\" Print=\"1\"/>";
}

static void put_object(XmlText *out, const WorkbookObject *object) {
  if (!object->element && object->kind > WORKBOOK_NOTE) {
    return;
  }
  const char *element =
      object->element ? object->element : gnumeric_object_element(object->kind);
  size_t name = strcspn(element, " />");
  XmlText bound = {NULL, 0, 0, false};
  const char *values = object_values(object->kind);
  put_area(&bound, &object->area);
  xml_put_bytes(out, element, name);
  xml_put_attribute(out, "ObjectBound", bound.text ? bound.text : "A1");
  xml_free(&bound);
  if (strstr(values, "Label") || strstr(values, "Text")) {
    xml_put_attribute(out, strstr(values, "Text") ? "Text" : "Label", object->label);
  }
  if (object->kind >= 5 && object->kind <= 7) {
    gnumeric_flag(out, object->kind == 6 ? "Active" : "Value", object->value != 0);
  } else if (strstr(values, "Value")) {
    xml_put_number(out, "Value", object->value);
  } else if (strstr(values, "Content") && object->source && *object->source) {
    xml_put_attribute(out, "Content", object->source);
  }
  xml_put(out, element + name);
  xml_put(out, "\n");
}

/* Numbers for formulas that several cells share. */
typedef struct {
  const Formula **formulas;
  int32_t *ids;
  int32_t room, next;
} Numbers;

static int32_t *number_place(Numbers *numbers, const Formula *formula) {
  uint32_t hash = (uint32_t)((uintptr_t)formula >> 3) * 2654435761u;
  int32_t at = (int32_t)(hash & (uint32_t)(numbers->room - 1));
  while (numbers->formulas[at] && numbers->formulas[at] != formula) {
    at = (at + 1) & (numbers->room - 1);
  }
  numbers->formulas[at] = formula;
  return &numbers->ids[at];
}

static void put_cell(Workbook *book, XmlText *out, const Cell *cell, int32_t at,
                     int32_t row, int32_t column, Numbers *numbers) {
  if (cell->part && (cell->part->row || cell->part->column)) {
    return;
  }
  xml_put(out, "<gnm:Cell");
  xml_put_integer(out, "Row", row);
  xml_put_integer(out, "Col", column);
  if (cell->formula) {
    /* Gnumeric stores the expression. Refuse to discard a result that the
     * formula engine still needs from an imported file. */
    if (cell->saved && workbook_shown_result(book, at, row, column)) {
      out->failed = true;
      return;
    }
    int32_t *id = NULL;
    if (cell->part) {
      xml_put_integer(out, "Rows", cell->part->rows);
      xml_put_integer(out, "Cols", cell->part->columns);
    } else if (cell->formula->references > 1 && numbers->room) {
      id = number_place(numbers, cell->formula);
      bool known = *id != 0;
      *id = known ? *id : ++numbers->next;
      xml_put_integer(out, "ExprID", *id);
      if (known) {
        xml_put(out, "/>\n");
        return;
      }
    }
    FormulaMark mark = formula_mark(&book->arena);
    FormulaText text;
    XmlText written = {NULL, 0, 0, false};
    memset(&text, 0, sizeof text);
    text.arena = &book->arena;
    workbook_formula_text(cell, row, column, &text);
    gnumeric_formula(&written, text.text, text.length);
    xml_put(out, ">");
    xml_put_text(out, written.text ? written.text : "", written.length);
    out->failed = out->failed || text.failed || written.failed;
    xml_free(&written);
    formula_release(&book->arena, mark);
  } else if (cell->value.kind == FORMULA_NUMBER) {
    char text[FORMULA_NUMBER_TEXT];
    formula_number_text(cell->value.as.number, text);
    xml_put(out, " ValueType=\"40\"");
    if (cell->marks) {
      xml_put_attribute(out, "ValueFormat", cell->marks);
    }
    xml_put(out, ">");
    xml_put(out, text);
  } else if (cell->value.kind == FORMULA_LOGICAL) {
    xml_put(out, cell->value.as.logical ? " ValueType=\"20\">TRUE"
                                        : " ValueType=\"20\">FALSE");
  } else if (cell->value.kind == FORMULA_ERROR) {
    xml_put(out, " ValueType=\"50\">");
    xml_put(out, formula_error_text(cell->value.error));
  } else {
    xml_put(out, " ValueType=\"60\"");
    if (cell->marks) {
      xml_put_attribute(out, "ValueFormat", cell->marks);
    }
    xml_put(out, ">");
    xml_put_text(out, cell->value.as.text, cell->value.length);
  }
  xml_put(out, "</gnm:Cell>\n");
}

static void put_names(Workbook *book, XmlText *out, int32_t home) {
  bool open = false;
  for (int32_t at = 0; book->names && at < book->names->count; at++) {
    const Name *name = &book->names->items[at];
    if (name->sheet != home) {
      continue;
    }
    WorkbookArea place = {name->formula->row, name->formula->column, name->formula->row,
                          name->formula->column};
    XmlText value = {NULL, 0, 0, false}, position = {NULL, 0, 0, false};
    const FormulaTree *tree = name->formula->tree->tree;
    gnumeric_formula(&value, tree->text + 1, tree->length - 1);
    put_area(&position, &place);
    xml_put(out, open ? "<gnm:Name>" : "<gnm:Names><gnm:Name>");
    open = true;
    put_element(out, "name", name->name, strlen(name->name));
    put_element(out, "value", value.text ? value.text : "", value.length);
    put_element(out, "position", position.text ? position.text : "", position.length);
    xml_put(out, "</gnm:Name>");
    xml_free(&value);
    xml_free(&position);
  }
  xml_put(out, open ? "</gnm:Names>\n" : "");
}

static bool put_sheet(Workbook *book, XmlText *out, int32_t index, Numbers *numbers) {
  const Sheet *sheet = book->sheets[index];
  int32_t rows, columns;
  char number[16];
  workbook_extent(book, index, &rows, &columns);
  xml_put(out, "<gnm:Sheet");
  xml_put(out, sheet->attributes ? sheet->attributes : "");
  xml_put_attribute(out, "Visibility",
                    sheet->visible  ? "GNM_SHEET_VISIBILITY_VISIBLE"
                    : sheet->secret ? "GNM_SHEET_VISIBILITY_VERY_HIDDEN"
                                    : "GNM_SHEET_VISIBILITY_HIDDEN");
  if (sheet->tab_color) {
    gnumeric_color(out, "TabColor", sheet->tab_color);
  }
  if (sheet->tab_text) {
    gnumeric_color(out, "TabTextColor", sheet->tab_text);
  }
  xml_put(out, ">\n");
  put_element(out, "Name", sheet->name, strlen(sheet->name));
  snprintf(number, sizeof number, "%d", (int)columns - 1);
  put_element(out, "MaxCol", number, strlen(number));
  snprintf(number, sizeof number, "%d", (int)rows - 1);
  put_element(out, "MaxRow", number, strlen(number));
  if (sheet->zoom > 0) {
    char zoom[FORMULA_NUMBER_TEXT];
    formula_number_text(sheet->zoom, zoom);
    put_element(out, "Zoom", zoom, strlen(zoom));
  }
  xml_put(out, "\n");
  put_names(book, out, sheet->id);
  xml_put(out, sheet->before ? sheet->before : "");
  xml_put(out, "<gnm:Styles>\n");
  if (!look_regions(book, sheet->looks, file_rows(book, index), put_region, out)) {
    return false;
  }
  xml_put(out, "</gnm:Styles>\n");
  put_sizes(out, sheet, false);
  put_sizes(out, sheet, true);
  if (sheet->objects && sheet->objects->count) {
    xml_put(out, "<gnm:Objects>\n");
    for (int32_t at = 0; at < sheet->objects->count; at++) {
      put_object(out, &sheet->objects->items[at]);
    }
    xml_put(out, "</gnm:Objects>\n");
  }
  xml_put(out, "<gnm:Cells>\n");
  Cursor cursor = workbook_cursor(&sheet->cells, NULL);
  for (const Cell *cell; (cell = workbook_next(&cursor)) && !out->failed;) {
    put_cell(book, out, cell, index, cursor.row, cursor.column, numbers);
  }
  xml_put(out, "</gnm:Cells>\n");
  if (sheet->merges && sheet->merges->count) {
    xml_put(out, "<gnm:MergedRegions>");
    for (int32_t at = 0; at < sheet->merges->count; at++) {
      xml_put(out, "<gnm:Merge>");
      put_area(out, workbook_merge_at(sheet->merges, at));
      xml_put(out, "</gnm:Merge>");
    }
    xml_put(out, "</gnm:MergedRegions>\n");
  }
  xml_put(out, sheet->after ? sheet->after : "<gnm:SheetLayout TopLeft=\"A1\"/>");
  xml_put(out, "</gnm:Sheet>\n");
  return !out->failed;
}

/* xml_copy normalizes known prefixes. Inspect only retained markup that
 * could contain an extension, never the displayed text of a cell. */
static bool standard_markup(Workbook *book, const char *text) {
  if (!text || (!strstr(text, "zf:") && !strstr(text, "zt:") && !strstr(text, "zp:") &&
                !strstr(text, "zv:") && !strstr(text, "Ziran"))) {
    return true;
  }
  XmlReader *reader = workbook_obtain(book, sizeof *reader);
  if (!reader) return false;
  XmlText store = {0};
  gnumeric_open(reader, &store, text);
  bool standard = !store.failed;
  XmlEvent event;
  while (standard && (event = xml_next(reader)) != XML_END && event != XML_FAILED) {
    if (event != XML_OPEN) continue;
    if (reader->space >= PIVOT_XML && reader->space <= TABLE_XML) standard = false;
    for (int i = 0; i < reader->attribute_count; i++) {
      int space = reader->attributes[i].space;
      if (space >= PIVOT_XML && space <= TABLE_XML) standard = false;
    }
    if (xml_is(reader, XML_NONE, "GogObject")) {
      const char *type = xml_get(reader, XML_NONE, "type");
      if (type && !strncmp(type, "Ziran", 5)) standard = false;
    }
  }
  standard = standard && !reader->problem;
  xml_finish(reader);
  xml_free(&store);
  free(reader);
  return standard;
}

bool workbook_write_gnumeric(Workbook *book, XmlText *out) {
  /* The reader also recognizes old private markup. Never put it in a
   * .gnumeric file or silently flatten a live relationship to its values. */
  book->failed = false;
  if (!standard_markup(book, book->before) || !standard_markup(book, book->after)) return false;
  for (int32_t i = 0; i < book->sheet_count; i++) {
    const Sheet *sheet = book->sheets[i];
    if (sheet->visuals || sheet->pivots || sheet->incomplete_pivots || sheet->tables ||
        !standard_markup(book, sheet->before) || !standard_markup(book, sheet->after)) {
      return false;
    }
    for (int32_t j = 0; sheet->objects && j < sheet->objects->count; j++) {
      if (!standard_markup(book, sheet->objects->items[j].element)) return false;
    }
  }
  Numbers numbers = {NULL, NULL, 16, 0};
  while (numbers.room < 2 * workbook_cell_count(book)) {
    numbers.room *= 2;
  }
  numbers.formulas = workbook_obtain(book, (size_t)numbers.room * sizeof(Formula *));
  numbers.ids = workbook_obtain(book, (size_t)numbers.room * sizeof(int32_t));
  xml_put(out, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
               "<gnm:Workbook");
  for (const XmlSpace *space = gnumeric_spaces; space->address; space++) {
    if (space == gnumeric_spaces ||
        (space->number >= OFFICE && space->number <= OPEN_OFFICE)) {
      xml_put(out, " xmlns:");
      xml_put(out, space->prefix);
      xml_put(out, "=\"");
      xml_put(out, space->address);
      xml_put(out, "\"");
    }
  }
  /* The namespace identifies the XML format. Version identifies Gnumeric
   * itself, which did not produce this file. */
  xml_put(out, ">\n");
  xml_put(out, book->before ? book->before : "");
  if (book->from_1904) {
    xml_put(out, "<gnm:DateConvention>1904</gnm:DateConvention>\n");
  }
  xml_put(out, "<gnm:Calculation ManualRecalc=\"0\"");
  gnumeric_flag(out, "EnableIteration", book->iterate);
  xml_put_integer(out, "MaxIterations", book->iterations);
  xml_put_number(out, "IterationTolerance", book->tolerance);
  if (book->from_1904) {
    xml_put(out, " gnm:DateConvention=\"Apple:1904\"");
  }
  xml_put(out, "/>\n<gnm:SheetNameIndex>\n");
  for (int32_t at = 0; at < book->sheet_count; at++) {
    xml_put(out, "<gnm:SheetName");
    xml_put_integer(out, "gnm:Cols", WORKBOOK_COLUMNS);
    xml_put_integer(out, "gnm:Rows", file_rows(book, at));
    xml_put(out, ">");
    xml_put_text(out, book->sheets[at]->name, strlen(book->sheets[at]->name));
    xml_put(out, "</gnm:SheetName>\n");
  }
  xml_put(out, "</gnm:SheetNameIndex>\n");
  put_names(book, out, -1);
  xml_put(out, "<gnm:Sheets>\n");
  bool good = numbers.formulas && numbers.ids;
  for (int32_t at = 0; good && at < book->sheet_count; at++) {
    good = put_sheet(book, out, at, &numbers);
  }
  xml_put(out, "</gnm:Sheets>\n");
  xml_put(out, book->after ? book->after : "<gnm:UIData SelectedTab=\"0\"/>\n");
  xml_put(out, "</gnm:Workbook>\n");
  free(numbers.formulas);
  free(numbers.ids);
  return good && !out->failed && !book->failed;
}
