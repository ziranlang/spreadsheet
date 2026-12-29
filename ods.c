#include "../formula/dates.h"
#include "ods.h"

#include <stdio.h>

/* Reads .ods files: OpenDocument part 3, mostly section 9. */

/* A name for a formula until all sheets are there. */
typedef struct {
  const char *name, *formula;
  int32_t sheet, row, column;
} NameEntry;

typedef struct {
  const char *name;
  Check check;
  WorkbookArea base;
  bool based;
} CheckEntry;

/* How a sheet is shown, from settings.xml. */
typedef struct {
  const char *sheet;
  int32_t cursor_row, cursor_column;
  int32_t split_row, split_column;
  int32_t left, right, top, bottom;
  int64_t zoom;
  bool frozen_rows, frozen_columns, no_grid, no_zeros, no_headers, no_outline, formulas;
} View;

typedef struct {
  Loader *loader;
  Package *package;
  Workbook *book;
  XmlReader *xml;
  OdsLooks looks;
  Pictures pictures;
  NameEntry *names;
  int32_t name_count, name_room;
  CheckEntry *checks;
  int32_t check_count, check_room;
  View *views;
  int32_t view_count, view_room;
  const char *active;
  Drawings drawings[WORKBOOK_SHEETS];
  /* <gnm:Filters> of the sheets. */
  XmlText filters[WORKBOOK_SHEETS];
  XmlText scratch;
} Input;

/* Cells that a check or the conditions of a style belong to. */
typedef struct {
  const char *name;
  XmlText areas;
} Marked;

typedef struct {
  Marked *items;
  int32_t count, room;
} MarkedList;

typedef struct {
  Shape shape;
  Anchor anchor;
  /* What has a higher number lies above the others. */
  int64_t height;
  int32_t order;
} Placed;

typedef struct {
  Size *items;
  int32_t count, room;
} Runs;

/* The style of the cells of a column that have none. */
typedef struct {
  int32_t last;
  const char *style;
} Column;

/* A control of a form until the shape that shows it comes. */
typedef struct {
  const char *id;
  /* The element holds only attributes. */
  WorkbookObject object;
} Control;

typedef struct {
  Input *in;
  Sheet *sheet;
  int32_t index;
  Control *controls;
  int32_t control_count, control_room;
  Paints paints;
  Rules rules;
  Runs rows, columns;
  Column *defaults;
  int32_t default_count, default_room;
  const char *row_style;
  int32_t row, column;
  uint8_t level;
  /* The group just left is closed. */
  bool closed;
  MarkedList checks, conditions;
  Placed *placed;
  int32_t placed_count, placed_room;
  /* Rows and columns that every printed page repeats. */
  int32_t titles[2][2];
  XmlText attributes;
  XmlText breaks[2];
  int break_count[2];
  int64_t order;
  bool conditional;
} SheetInput;

static bool named(const Input *in, int space, const char *name) {
  return xml_is(in->xml, space, name);
}

static bool in_table(const Input *in, const char *name) {
  return xml_is(in->xml, TABLE, name);
}

static const char *table(const Input *in, const char *name) {
  return xml_get(in->xml, TABLE, name);
}

static const char *keep(Input *in, const char *text) {
  return text ? workbook_text(in->book, text, strlen(text)) : NULL;
}

/* How often something is repeated or how many cells it spans. */
static int32_t times(const Input *in, const char *name, int32_t limit) {
  int64_t count = xml_integer(table(in, name), 1);
  return count < 1 ? 1 : count > limit ? limit : (int32_t)count;
}

/* -------------------------------------------------------------------------- texts */

/* What spans of a paragraph lie around the place where the reader stands. */
typedef struct {
  const char *style;
  size_t start;
} Piece;

enum { SPANS = 32 };

void ods_read_paragraph(const OdsLooks *looks, XmlReader *xml, XmlText *out,
                        XmlText *marks, const char *link[2]) {
  Piece spans[SPANS];
  int depth = xml->depth, count = 0;
  size_t start = out->length;
  bool space = true;
  for (;;) {
    XmlEvent event = xml_next(xml);
    if (event == XML_END || event == XML_FAILED ||
        (event == XML_CLOSE && xml->depth < depth)) {
      break;
    }
    if (event == XML_TEXT) {
      for (size_t at = 0; at < xml->text_length; at++) {
        char letter = xml->text[at];
        bool blank =
            letter == ' ' || letter == '\n' || letter == '\t' || letter == '\r';
        if (!blank || !space) {
          xml_put_bytes(out, blank ? " " : &letter, 1);
        }
        space = blank;
      }
      continue;
    }
    if (event == XML_CLOSE) {
      int inner = xml->depth - depth;
      if (inner < count) {
        const Piece *span = &spans[inner];
        const OdsStyle *style = ods_style(looks, ODS_TEXTS, span->style);
        if (style && marks) {
          gnumeric_put_marks(marks, &style->look, style->changes, span->start - start,
                             out->length - start);
        }
        count = inner;
      }
      continue;
    }
    if (xml_is(xml, OFFICE, "annotation") || xml_is(xml, TEXT, "note") ||
        xml_is(xml, TEXT, "ruby-text")) {
      xml_skip(xml);
      continue;
    }
    if (xml_is(xml, TEXT, "s")) {
      int64_t more = xml_integer(xml_get(xml, TEXT, "c"), 1);
      if (more > 0 && more <= 32767) {
        xml_put_spaces(out, (size_t)more);
      }
      space = false;
    } else if (xml_is(xml, TEXT, "tab")) {
      xml_put(out, "\t");
      space = false;
    } else if (xml_is(xml, TEXT, "line-break")) {
      xml_put(out, "\n");
      space = true;
    } else if (xml_is(xml, TEXT, "a") && link && !*link) {
      const char *address = xml_get(xml, XLINK, "href");
      link[0] = address ? workbook_text(looks->book, address, strlen(address)) : NULL;
      const char *tip = xml_get(xml, OFFICE, "title");
      link[1] = tip ? workbook_text(looks->book, tip, strlen(tip)) : NULL;
    }
    int inner = xml->depth - depth - 1;
    if (inner >= 0 && inner < SPANS) {
      for (; count < inner; count++) {
        spans[count].style = NULL;
        spans[count].start = out->length;
      }
      const char *style = xml_get(xml, TEXT, "style-name");
      spans[inner].style = marks && style && xml_is(xml, TEXT, "span")
                               ? workbook_text(looks->book, style, strlen(style))
                               : NULL;
      spans[inner].start = out->length;
      count = inner + 1;
    }
  }
  if (space && out->length > start && out->text[out->length - 1] == ' ') {
    out->text[--out->length] = 0;
  }
}

void ods_read_lines(const OdsLooks *looks, XmlReader *xml, XmlText *out) {
  int depth = xml->depth;
  bool first = true;
  while (xml_child(xml, depth)) {
    if (xml_is(xml, TEXT, "p") || xml_is(xml, TEXT, "h")) {
      xml_put(out, first ? "" : "\n");
      ods_read_paragraph(looks, xml, out, NULL, NULL);
      first = false;
    }
  }
}

/* -------------------------------------------------------------------------- values */

/* PT12H30M15.5S as days. Seconds are counted first, so that whole ones stay exact. */
double ods_read_duration(const char *text) {
  double seconds = 0;
  bool time = false, minus = *text == '-';
  char digits[40];
  size_t length = 0;
  for (; *text; text++) {
    if ((*text >= '0' && *text <= '9') || *text == '.') {
      if (length < sizeof digits - 1) {
        digits[length++] = *text;
      }
      continue;
    }
    double unit = *text == 'D'           ? 86400
                  : *text == 'H'         ? 3600
                  : *text == 'M' && time ? 60
                  : *text == 'S'         ? 1
                                         : 0;
    digits[length] = 0;
    seconds += length ? xml_number(digits, 0) * unit : 0;
    time = time || *text == 'T';
    length = 0;
  }
  return (minus ? -seconds : seconds) / 86400;
}

/* 2026-12-23 or 2026-12-23T14:30:00.5 as a serial number. */
bool ods_read_date(const char *text, bool from_1904, double *serial) {
  int part[3] = {0, 0, 0}, count = 0;
  const char *at = text;
  bool minus = *at == '-';
  at += minus;
  for (; count < 3; count++) {
    int digits = 0;
    for (; *at >= '0' && *at <= '9' && digits < 6; at++, digits++) {
      part[count] = part[count] * 10 + (*at - '0');
    }
    if (!digits || (count < 2 && *at++ != '-')) {
      return false;
    }
  }
  if (part[1] < 1 || part[1] > 12 || part[2] < 1 || part[2] > 31) {
    return false;
  }
  *serial = formula_serial(minus ? -part[0] : part[0], part[1], part[2], from_1904);
  if (*at == 'T') {
    int clock[2] = {0, 0};
    at++;
    for (int i = 0; i < 2; i++) {
      for (int digits = 0; *at >= '0' && *at <= '9' && digits < 2; at++, digits++) {
        clock[i] = clock[i] * 10 + (*at - '0');
      }
      at += *at == ':';
    }
    char seconds[24];
    size_t length = strspn(at, "0123456789.");
    length = length < sizeof seconds ? length : sizeof seconds - 1;
    memcpy(seconds, at, length);
    seconds[length] = 0;
    *serial += (clock[0] * 3600 + clock[1] * 60 + xml_number(seconds, 0)) / 86400;
  }
  return true;
}

/* The value that the attributes of a cell give, 19.385. Text comes later. */
static Value read_value(Input *in, const char **format) {
  XmlReader *xml = in->xml;
  const char *type = xml_get(xml, OFFICE, "value-type"), *text;
  const char *kind = xml_get(xml, CALCEXT, "value-type");
  Value value = empty_value();
  *format = NULL;
  if ((kind && !strcmp(kind, "error")) || xml_get(xml, ODS_GNUMERIC, "error-value")) {
    value.kind = FORMULA_ERROR;
    return value;
  }
  if (!type) {
    return value;
  }
  text = xml_get(xml, OFFICE, "value");
  if (!strcmp(type, "float") || !strcmp(type, "percentage") ||
      !strcmp(type, "currency")) {
    *format = type[0] == 'p' ? "0.00%" : type[0] == 'c' ? "#,##0.00" : NULL;
    double number = xml_number(text, NAN);
    if (isfinite(number)) {
      value = number_value(number);
    }
  } else if (!strcmp(type, "date")) {
    double serial;
    text = xml_get(xml, OFFICE, "date-value");
    if (text && ods_read_date(text, in->book->from_1904, &serial)) {
      value = number_value(serial);
      *format = strchr(text, 'T') ? "yyyy-mm-dd hh:mm:ss" : "yyyy-mm-dd";
    }
  } else if (!strcmp(type, "time")) {
    text = xml_get(xml, OFFICE, "time-value");
    if (text) {
      value = number_value(ods_read_duration(text));
      *format = "[h]:mm:ss";
    }
  } else if (!strcmp(type, "boolean")) {
    value.kind = FORMULA_LOGICAL;
    value.as.logical = xml_true(xml_get(xml, OFFICE, "boolean-value"), false);
  } else if (!strcmp(type, "string")) {
    value.kind = FORMULA_TEXT;
  }
  return value;
}

/* ------------------------------------------------------------------------- objects */

static void place_shape(SheetInput *of, const Shape *shape, const Anchor *anchor,
                        int64_t height) {
  void *items = of->placed;
  if ((shape->form || shape->picture || shape->chart || shape->control ||
       shape->element) &&
      workbook_grow(of->in->book, &items, &of->placed_room, of->placed_count,
                    sizeof(Placed))) {
    of->placed = items;
    Placed *placed = &of->placed[of->placed_count];
    placed->shape = *shape;
    placed->anchor = *anchor;
    placed->height = height;
    placed->order = of->placed_count++;
  } else {
    XmlText text = shape->text;
    xml_free(&text);
  }
}

/* A path inside the package without "./". */
static const char *part_name(Input *in, const char *href, const char *end) {
  XmlText name = {NULL, 0, 0, false};
  const char *kept = NULL;
  if (href && !strchr(href, ':')) {
    xml_put(&name, !strncmp(href, "./", 2) ? href + 2 : href);
    if (name.length && name.text[name.length - 1] == '/') {
      name.length--;
    }
    xml_put(&name, end);
    kept = name.failed ? NULL : workbook_text(in->book, name.text, name.length);
  }
  xml_free(&name);
  return kept;
}

/* What a frame holds, 10.4.3, or the text of a shape. */
/* What says where an object of a .gnumeric file stands. */
#define PLACE_WORDS "ObjectBound ObjectOffset Name Direction Print AnchorMode"

static void read_inside(Input *in, Shape *shape) {
  int depth = in->xml->depth;
  bool first = true;
  while (xml_child(in->xml, depth)) {
    if (named(in, DRAW, "object")) {
      shape->chart = part_name(in, xml_get(in->xml, XLINK, "href"), "/content.xml");
      if (shape->chart && !package_has(in->package, shape->chart)) {
        shape->chart = NULL;
      }
    } else if (named(in, DRAW, "image")) {
      const char *picture = part_name(in, xml_get(in->xml, XLINK, "href"), "");
      if (!shape->picture && picture && package_has(in->package, picture)) {
        shape->picture = picture;
      }
    } else if (in->xml->space == ODS_OBJECT) {
      XmlText element = {NULL, 0, 0, false};
      if (xml_copy(in->xml, &element, PLACE_WORDS) && !element.failed &&
          gnumeric_readable(in->book, element.text)) {
        shape->element = keep(in, element.text);
      }
      xml_free(&element);
    } else if (named(in, DRAW, "text-box")) {
      shape->form = "rect";
      ods_read_lines(&in->looks, in->xml, &shape->text);
    } else if (named(in, TEXT, "p")) {
      xml_put(&shape->text, first ? "" : "\n");
      ods_read_paragraph(&in->looks, in->xml, &shape->text, NULL, NULL);
      first = false;
    } else if (named(in, DRAW, "enhanced-geometry")) {
      const char *type = xml_get(in->xml, DRAW, "type");
      shape->form = type && strstr(type, "ellipse")     ? "ellipse"
                    : type && strstr(type, "rectangle") ? "rect"
                                                        : "other";
    }
  }
}

/* A shape of the drawing layer, 10.3. ANCHOR says which cell it belongs to. */
static void read_shape(SheetInput *of, const Anchor *start) {
  static const struct {
    const char *name, *form;
  } forms[] = {{"frame", NULL},       {"rect", "rect"},          {"ellipse", "ellipse"},
               {"circle", "ellipse"}, {"custom-shape", "other"}, {"line", "line"},
               {"connector", "line"}, {"caption", "rect"},       {"g", NULL},
               {"control", NULL}};

  Input *in = of->in;
  XmlReader *xml = in->xml;
  Shape shape;
  Anchor anchor = *start;
  WorkbookArea area;
  size_t form = 0;
  while (form < sizeof forms / sizeof *forms && !named(in, DRAW, forms[form].name)) {
    form++;
  }
  if (form == sizeof forms / sizeof *forms) {
    return;
  }
  if (named(in, DRAW, "g")) {
    /* Its shapes stand side by side here. */
    int depth = xml->depth;
    while (xml_child(xml, depth) && depth < 64) {
      read_shape(of, start);
    }
    return;
  }
  int64_t height = xml_integer(xml_get(xml, DRAW, "z-index"), 0);
  memset(&shape, 0, sizeof shape);
  shape.form = forms[form].form;
  shape.name = keep(in, xml_get(xml, DRAW, "name"));
  ods_shape_look(&in->looks, xml_get(xml, DRAW, "style-name"), &shape);
  if (shape.form && !strcmp(shape.form, "line")) {
    double left = ods_points(xml_get(xml, SVG, "x1"), 0);
    double top = ods_points(xml_get(xml, SVG, "y1"), 0);
    double right = ods_points(xml_get(xml, SVG, "x2"), left);
    double bottom = ods_points(xml_get(xml, SVG, "y2"), top);
    shape.flip_across = right < left;
    shape.flip_down = bottom < top;
    anchor.left = fmin(left, right);
    anchor.top = fmin(top, bottom);
    anchor.width = fabs(right - left);
    anchor.height = fabs(bottom - top);
    anchor.size = true;
  } else {
    /* Only lines have arrows. */
    shape.arrow_start = shape.arrow_end = false;
    anchor.left = ods_points(xml_get(xml, SVG, "x"), 0);
    anchor.top = ods_points(xml_get(xml, SVG, "y"), 0);
    anchor.width = ods_points(xml_get(xml, SVG, "width"), 0);
    anchor.height = ods_points(xml_get(xml, SVG, "height"), 0);
    anchor.size = anchor.width > 0 && anchor.height > 0;
  }
  const char *id = xml_get(xml, DRAW, "control");
  for (int32_t at = 0; id && at < of->control_count; at++) {
    if (!strcmp(of->controls[at].id, id)) {
      shape.control = &of->controls[at].object;
    }
  }
  const char *end = table(in, "end-cell-address");
  if (anchor.from && end && ods_next_area(&end, &area, NULL)) {
    anchor.to = true;
    anchor.last_row = area.top;
    anchor.last_column = area.left;
    anchor.right = ods_points(table(in, "end-x"), 0);
    anchor.bottom = ods_points(table(in, "end-y"), 0);
  }
  read_inside(in, &shape);
  if (shape.chart) {
    shape.picture = NULL;
  }
  place_shape(of, &shape, &anchor, height);
}

/* ------------------------------------------------------------------------- controls */

/* Adds the address TEXT of a cell or area as the attribute NAME or, without one, as
 * plain text. The own sheet needs no name. */
static void put_link(SheetInput *of, XmlText *out, const char *name, const char *text) {
  XmlText sheet = {NULL, 0, 0, false}, address = sheet;
  WorkbookArea area;
  const char *rest = text;
  if (text && ods_next_area(&rest, &area, &sheet)) {
    if (sheet.length && strcmp(sheet.text, of->sheet->name) != 0) {
      ods_read_areas(of->in->book, &address, text);
    } else {
      put_area(&address, &area);
    }
  }
  if (address.length && name) {
    xml_put_attribute(out, name, address.text);
  } else if (address.length) {
    xml_put(out, address.text);
  }
  out->failed = out->failed || address.failed || sheet.failed;
  xml_free(&address);
  xml_free(&sheet);
}

/* 13.5. The current element is a control. */
static void read_control(SheetInput *of) {
  static const struct {
    const char *name;
    int kind;
  } kinds[] = {{"frame", 2},    {"generic-control", 2}, {"checkbox", 5},
               {"radio", 6},    {"button", 7},          {"value-range", 8},
               {"listbox", 11}, {"combobox", 12}};

  Input *in = of->in;
  XmlReader *xml = in->xml;
  size_t at = 0;
  while (at < sizeof kinds / sizeof *kinds && !named(in, FORM, kinds[at].name)) {
    at++;
  }
  const char *part = xml_get(xml, FORM, "control-implementation");
  const char *id = keep(in, xml_get(xml, FORM, "id"));
  if (at == sizeof kinds / sizeof *kinds || !id ||
      (at == 1 && (!part || strcmp(part, "gnm:frame") != 0))) {
    return;
  }
  Control control;
  XmlText words = {NULL, 0, 0, false}, source = words;
  WorkbookObject *object = &control.object;
  memset(&control, 0, sizeof control);
  control.id = id;
  object->kind = kinds[at].kind;
  const char *label = keep(in, xml_get(xml, FORM, "label"));
  const char *value;
  if (object->kind == 5) {
    value = xml_get(xml, FORM, "current-state");
    value = value ? value : xml_get(xml, FORM, "state");
    object->value = value && !strcmp(value, "checked");
  } else if (object->kind == 6) {
    value = xml_get(xml, FORM, "current-selected");
    value = value ? value : xml_get(xml, FORM, "selected");
    object->value = xml_true(value, false);
    if ((value = xml_get(xml, FORM, "value"))) {
      /* What its cell gets when it is chosen. */
      double number = xml_number(value, NAN);
      xml_put_attribute(&words, "Value", value);
      xml_put(&words, isnan(number) ? " ValueType=\"60\"" : " ValueType=\"40\"");
    }
  } else if (object->kind == 8) {
    static const char *const ends[][2] = {{"min-value", "Min"},
                                          {"max-value", "Max"},
                                          {"step-size", "Inc"},
                                          {"page-step-size", "Page"}};
    static const double usual[] = {0, 100, 1, 10};
    const char *turn = xml_get(xml, FORM, "orientation");
    value = xml_get(xml, FORM, "current-value");
    value = value ? value : xml_get(xml, FORM, "value");
    object->value = xml_number(value, 0);
    object->kind = part && strstr(part, "slider") ? 10
                   : part && (strstr(part, "SpinButton") || strstr(part, "spinbutton"))
                       ? 9
                       : 8;
    for (int i = 0; i < 4; i++) {
      xml_put_number(&words, ends[i][1],
                     xml_number(xml_get(xml, FORM, ends[i][0]), usual[i]));
    }
    gnumeric_flag(&words, "Horizontal", !turn || strcmp(turn, "vertical") != 0);
  } else if (object->kind >= 11) {
    const char *linkage = xml_get(xml, FORM, "list-linkage-type");
    linkage = linkage ? linkage : xml_get(xml, ODS_GNUMERIC, "list-linkage-type");
    object->kind =
        xml_true(xml_get(xml, FORM, "dropdown"), object->kind == 12) ? 12 : 11;
    gnumeric_flag(&words, "OutputAsIndex",
                  !linkage || strcmp(linkage, "selection-indices") == 0);
    put_link(of, &source, NULL, xml_get(xml, FORM, "source-cell-range"));
    object->source = source.length ? keep(in, source.text) : NULL;
  }
  put_link(of, &words, "Input", xml_get(xml, FORM, "linked-cell"));
  int depth = xml->depth;
  bool linked = false;
  while (xml_child(xml, depth)) {
    /* Both lie inside of a list. */
    int inner = xml->depth;
    while (xml_child(xml, inner)) {
      const char *name = xml_get(xml, FORM, "property-name");
      const char *macro = xml_get(xml, SCRIPT, "macro-name");
      const char *cell = macro ? strchr(macro, ':') : NULL;
      if (name && !strcmp(name, "gnm:label")) {
        label = keep(in, xml_get(xml, OFFICE, "string-value"));
      } else if (cell && !linked && !strncmp(macro, "set-to-", 7)) {
        put_link(of, &words, "Input", cell + 1);
        linked = true;
      }
    }
  }
  object->label = label ? label : "";
  object->element = words.length ? keep(in, words.text) : "";
  void *items = of->controls;
  if (!words.failed && !source.failed && object->element &&
      workbook_grow(in->book, &items, &of->control_room, of->control_count,
                    sizeof control)) {
    of->controls = items;
    of->controls[of->control_count++] = control;
  }
  xml_free(&words);
  xml_free(&source);
}

/* 13.2: forms may hold others. */
static void read_forms(SheetInput *of, int level) {
  int depth = of->in->xml->depth;
  while (level < 16 && xml_child(of->in->xml, depth)) {
    if (named(of->in, FORM, "form")) {
      read_forms(of, level + 1);
    } else {
      read_control(of);
    }
  }
}

/* 14.1 */
static void read_note(SheetInput *of) {
  Input *in = of->in;
  int depth = in->xml->depth;
  const char *author = NULL;
  XmlText text = {NULL, 0, 0, false};
  size_t length;
  bool first = true;
  while (xml_child(in->xml, depth)) {
    if (named(in, DC, "creator")) {
      const char *name = xml_content(in->xml, &length);
      author = name && length ? keep(in, name) : NULL;
    } else if (named(in, TEXT, "p")) {
      xml_put(&text, first ? "" : "\n");
      ods_read_paragraph(&in->looks, in->xml, &text, NULL, NULL);
      first = false;
    }
  }
  const WorkbookArea area = {of->row, of->column, of->row, of->column};
  if (!text.failed) {
    note_add(in->book, &in->drawings[of->index], &area, author,
             text.text ? text.text : "", text.length);
  }
  xml_free(&text);
}

/* --------------------------------------------------------------------------- cells */

static void mark_area(Input *in, MarkedList *list, const char *name,
                      const WorkbookArea *area) {
  int32_t at = list->count;
  while (at-- > 0 && list->items[at].name != name) {
  }
  if (at < 0) {
    void *items = list->items;
    if (!workbook_grow(in->book, &items, &list->room, list->count, sizeof(Marked))) {
      return;
    }
    list->items = items;
    at = list->count++;
    memset(&list->items[at], 0, sizeof(Marked));
    list->items[at].name = name;
  }
  XmlText *areas = &list->items[at].areas;
  xml_put(areas, areas->length ? " " : "");
  put_area(areas, area);
}

static const char *default_style(const SheetInput *of, int32_t column) {
  if (of->row_style) {
    return of->row_style;
  }
  for (int32_t at = 0; at < of->default_count; at++) {
    if (column <= of->defaults[at].last) {
      return of->defaults[at].style;
    }
  }
  return NULL;
}

/* Gives an area the look of a cell. FORMAT is for values whose style has none. Links
 * that no style gives a color are blue and underlined. */
static void paint_cells(SheetInput *of, const WorkbookArea *area, const char *style,
                        const char *format, bool link) {
  Input *in = of->in;
  const char *name = style ? style : default_style(of, area->left);
  const WorkbookLook *look = ods_look(&in->looks, name);
  bool general = format && !strcmp(look->format, "General");
  bool blue = link && !ods_has_ink(&in->looks, name);
  if (general || blue) {
    WorkbookLook changed = *look;
    changed.format = general ? keep(in, format) : look->format;
    changed.ink = blue ? 0x0000ffff : look->ink;
    changed.has_ink = blue || look->has_ink;
    changed.underline = blue ? 1 : look->underline;
    look = changed.format ? workbook_keep_look(in->book, &changed) : NULL;
    look = look ? look : &in->book->plain;
  } else if (!style) {
    return;
  }
  if (area->top == area->bottom && area->left == area->right) {
    loader_paint_cell(in->loader, &of->paints, area->top, area->left, look);
  } else {
    loader_paint(in->loader, &of->paints, area, look);
  }
}

static Formula *read_formula(Input *in, const char *text, int32_t row, int32_t column,
                             bool array) {
  XmlText *formula = &in->scratch;
  size_t length = strlen(text);
  formula->length = 0;
  if (ods_read_formula(in->book, formula, text, length)) {
    return loader_formula(in->loader, formula->text, formula->length, row, column,
                          array);
  }
  /* Its text stays as it is in the file. */
  const char *start = strstr(text, ":=");
  text = start && start - text < 8 ? start + 1 : text;
  formula->length = 0;
  xml_put(formula, *text == '=' ? "" : "=");
  xml_put(formula, text);
  return formula->failed ? NULL
                         : workbook_kept_formula(in->book, formula->text,
                                                 formula->length, row, column);
}

/* Puts one value or formula into every cell of an area. */
static bool fill_cells(SheetInput *of, const WorkbookArea *area, const Value *value,
                       const char *formula, const char *marks) {
  Input *in = of->in;
  Cell *same = NULL;
  uint64_t count = (uint64_t)(area->bottom - area->top + 1) *
                   (uint64_t)(area->right - area->left + 1);
  /* Formulas take about eight times their text. */
  if (formula && count > 1 &&
      !loader_room(in->loader, count * (strlen(formula) * 8 + 512))) {
    return false;
  }
  for (int32_t row = area->top; row <= area->bottom; row++) {
    for (int32_t column = area->left; column <= area->right; column++) {
      Formula *own = formula ? read_formula(in, formula, row, column, false) : NULL;
      if (formula && !own) {
        return false;
      }
      Cell *old = workbook_find(&of->sheet->cells, row, column);
      if (old && old->part && !own) {
        /* The other cells of an array formula carry their results. */
        if (!workbook_set_value(in->book, old, value)) {
          return false;
        }
        continue;
      }
      if (same && !old) {
        /* A million equal cells need one value. */
        same->references++;
        if (++in->loader->cells > WORKBOOK_CELLS) {
          in->loader->problem = "The document has too many cells";
          workbook_drop_cell(in->book, same);
          return false;
        }
        if (!workbook_store(in->book, &of->sheet->cells, row, column, same)) {
          return false;
        }
        continue;
      }
      if (!loader_cell(in->loader, of->sheet, row, column, value, own, NULL)) {
        return false;
      }
      Cell *cell = marks && !own ? workbook_find(&of->sheet->cells, row, column) : NULL;
      if (cell) {
        cell->marks = marks;
      }
      same = own ? NULL : workbook_find(&of->sheet->cells, row, column);
    }
  }
  return true;
}

/* Links to #Sheet.A1 stay in the document. */
static void add_link(SheetInput *of, const char *const link[2],
                     const WorkbookArea *area) {
  const char *address = link[0];
  Input *in = of->in;
  XmlText rule = {NULL, 0, 0, false}, areas = rule, place = rule;
  if (address[0] == '#') {
    const char *text = address + 1;
    if (!ods_read_reference(in->book, &place, text, strlen(text))) {
      place.length = 0;
      xml_put(&place, text);
    }
    gnumeric_put_link(&rule, NULL, place.text, link[1]);
  } else {
    gnumeric_put_link(&rule, address, NULL, link[1]);
  }
  put_area(&areas, area);
  if (!areas.failed) {
    rules_add(in->loader, &of->rules, INT64_MAX, keep(in, areas.text), &rule);
  }
  xml_free(&rule);
  xml_free(&areas);
  xml_free(&place);
}

/* 9.1.4 and 9.1.5. COUNT rows are the same. */
static bool read_cell(SheetInput *of, int32_t count) {
  Input *in = of->in;
  int32_t row = of->row, column = of->column;
  int32_t across = times(in, "number-columns-repeated", WORKBOOK_COLUMNS - column);
  WorkbookArea area = {row, column, row + count - 1, column + across - 1};
  const char *style = keep(in, table(in, "style-name"));
  const char *check = keep(in, table(in, "content-validation-name"));
  const char *formula = keep(in, table(in, "formula"));
  const char *format, *link[2] = {NULL, NULL}, *marks = NULL;
  int32_t spanned = times(in, "number-columns-spanned", WORKBOOK_COLUMNS - column);
  int32_t deep = times(in, "number-rows-spanned", WORKBOOK_ROWS - row);
  int32_t rows = times(in, "number-matrix-rows-spanned", WORKBOOK_ROWS - row);
  int32_t columns =
      times(in, "number-matrix-columns-spanned", WORKBOOK_COLUMNS - column);
  bool matrix = table(in, "number-matrix-rows-spanned") ||
                table(in, "number-matrix-columns-spanned");
  Value value = read_value(in, &format);
  const char *words = xml_get(in->xml, OFFICE, "string-value");
  XmlText text = {NULL, 0, 0, false}, runs = text;
  bool good = true, first = true;
  if (value.kind == FORMULA_ERROR) {
    /* Only the paragraph says which one it is. */
    words = NULL;
  } else if (words) {
    xml_put(&text, words);
  }
  int depth = in->xml->depth;
  Anchor anchor;
  memset(&anchor, 0, sizeof anchor);
  anchor.from = true;
  anchor.row = row;
  anchor.column = column;
  while (xml_child(in->xml, depth)) {
    if (named(in, TEXT, "p") && !words) {
      /* Marks count from the start of the cell, so only the first line has them. */
      xml_put(&text, first ? "" : "\n");
      ods_read_paragraph(&in->looks, in->xml, &text, first ? &runs : NULL, link);
      first = false;
    } else if (named(in, OFFICE, "annotation")) {
      read_note(of);
    } else if (in->xml->space == DRAW) {
      read_shape(of, &anchor);
    }
  }
  /* The files have no word for errors, so one stands there as a formula. */
  const char *sign = formula ? strchr(formula, '=') : NULL;
  int constant = sign ? formula_error_from(sign + 1, strlen(sign + 1)) : 0;
  if (constant && !matrix) {
    value.kind = FORMULA_ERROR;
    value.error = (uint8_t)constant;
    formula = NULL;
  } else if (value.kind == FORMULA_ERROR) {
    value.error = (uint8_t)formula_error_from(text.text ? text.text : "", text.length);
    value.error = value.error ? value.error : FORMULA_ERROR_VALUE;
  } else if (value.kind == FORMULA_TEXT ||
             (value.kind == FORMULA_EMPTY && text.length)) {
    value.kind = FORMULA_TEXT;
    value.as.text = text.text ? text.text : "";
    value.length = (uint32_t)text.length;
    marks = runs.length && !runs.failed
                ? workbook_text(in->book, runs.text, runs.length)
                : NULL;
  }
  paint_cells(of, &area, style, format, link[0] != NULL);
  if (formula && matrix) {
    WorkbookArea all = {row, column, row + rows - 1, column + columns - 1};
    Formula *shared = read_formula(in, formula, row, column, true);
    good = shared && loader_array(in->loader, of->sheet, &all, shared);
    formula = NULL;
  }
  if (good && (formula || value.kind != FORMULA_EMPTY)) {
    good = fill_cells(of, &area, &value, formula, marks);
  }
  if (check) {
    mark_area(in, &of->checks, check, &area);
  }
  const char *looks = style ? style : default_style(of, column);
  for (int32_t at = 0; looks && at < in->looks.map_count; at++) {
    if (in->looks.maps[at].style == looks) {
      mark_area(in, &of->conditions, looks, &area);
      break;
    }
  }
  if (link[0] && *link[0]) {
    add_link(of, link, &area);
  }
  if (spanned > 1 || deep > 1) {
    WorkbookArea joined = {row, column, row + deep - 1, column + spanned - 1};
    workbook_add_merge(in->book, of->sheet, &joined);
  }
  xml_free(&text);
  xml_free(&runs);
  of->column += across;
  return good && !text.failed;
}

/* ---------------------------------------------------------------- rows and columns */

/* Sizes are added once it is known which one is the usual. */
static void add_run(SheetInput *of, Runs *runs, const OdsStyle *style, int32_t first,
                    int32_t last) {
  const char *shown = table(of->in, "visibility");
  Size size;
  memset(&size, 0, sizeof size);
  size.first = first;
  size.last = last;
  size.points = style && style->size > 0 && style->size < 10000 ? style->size : 0;
  size.fixed = style && style->size > 0 && style->chosen;
  size.hidden = shown && strcmp(shown, "visible") != 0;
  size.level = of->level;
  size.collapsed = of->closed;
  of->closed = false;
  void *items = runs->items;
  if (workbook_grow(of->in->book, &items, &runs->room, runs->count, sizeof(Size))) {
    runs->items = items;
    runs->items[runs->count++] = size;
  }
}

/* .gnumeric files name breaks after the direction they follow in. */
static void add_break(SheetInput *of, bool rows, const OdsStyle *style, int32_t at) {
  if (style && style->breaks && at > 0) {
    xml_put(&of->breaks[rows], "<gnm:break");
    xml_put_integer(&of->breaks[rows], "pos", at);
    xml_put(&of->breaks[rows], " type=\"manual\"/>");
    of->break_count[rows]++;
  }
}

static void read_column(SheetInput *of) {
  Input *in = of->in;
  int32_t first = of->column;
  if (first >= WORKBOOK_COLUMNS) {
    return;
  }
  int32_t count = times(in, "number-columns-repeated", WORKBOOK_COLUMNS - first);
  const OdsStyle *style = ods_style(&in->looks, ODS_COLUMNS, table(in, "style-name"));
  const char *looks = keep(in, table(in, "default-cell-style-name"));
  void *items = of->defaults;
  of->column += count;
  add_run(of, &of->columns, style, first, of->column - 1);
  add_break(of, false, style, first);
  if (workbook_grow(in->book, &items, &of->default_room, of->default_count,
                    sizeof(Column))) {
    Column column = {of->column - 1, looks};
    of->defaults = items;
    of->defaults[of->default_count++] = column;
  }
  if (looks) {
    WorkbookArea area = {0, first, WORKBOOK_ROWS - 1, of->column - 1};
    loader_paint(in->loader, &of->paints, &area, ods_look(&in->looks, looks));
  }
}

static bool read_row(SheetInput *of) {
  Input *in = of->in;
  int32_t first = of->row;
  if (first >= WORKBOOK_ROWS) {
    return true;
  }
  int32_t count = times(in, "number-rows-repeated", WORKBOOK_ROWS - first);
  const OdsStyle *style = ods_style(&in->looks, ODS_ROWS, table(in, "style-name"));
  of->row_style = keep(in, table(in, "default-cell-style-name"));
  add_run(of, &of->rows, style, first, first + count - 1);
  add_break(of, true, style, first);
  if (of->row_style) {
    WorkbookArea area = {first, 0, first + count - 1, WORKBOOK_COLUMNS - 1};
    loader_paint(in->loader, &of->paints, &area, ods_look(&in->looks, of->row_style));
  }
  int depth = in->xml->depth;
  bool good = true;
  of->column = 0;
  while (good && xml_child(in->xml, depth)) {
    if ((in_table(in, "table-cell") || in_table(in, "covered-table-cell")) &&
        of->column < WORKBOOK_COLUMNS) {
      good = read_cell(of, count);
    }
  }
  of->row += count;
  return good && !in->book->failed;
}

/* Rows or columns with the elements that group them, 9.1.6 to 9.1.12. */
static bool read_line(SheetInput *of, bool *known) {
  Input *in = of->in;
  XmlReader *xml = in->xml;
  *known = true;
  if (in_table(in, "table-row")) {
    return read_row(of);
  }
  if (in_table(in, "table-column")) {
    read_column(of);
    return true;
  }
  bool rows = in_table(in, "table-header-rows"),
       group = in_table(in, "table-row-group");
  bool columns = in_table(in, "table-header-columns");
  group = group || in_table(in, "table-column-group");
  if (!rows && !columns && !group && !in_table(in, "table-rows") &&
      !in_table(in, "table-columns")) {
    *known = false;
    return true;
  }
  bool closed = group && !xml_true(table(in, "display"), true), good = true;
  int depth = xml->depth;
  int32_t start = rows ? of->row : of->column;
  of->level = (uint8_t)(of->level + group);
  while (good && xml_child(xml, depth)) {
    bool inner;
    good = depth < 64 ? read_line(of, &inner) : true;
  }
  of->level = (uint8_t)(of->level - group);
  of->closed = of->closed || closed;
  if (rows || columns) {
    of->titles[columns][0] = start;
    of->titles[columns][1] = (rows ? of->row : of->column) - 1;
  }
  return good;
}

/* The size of the last rows or columns, which go on to the end of the sheet, is the
 * usual one. */
static double finish_sizes(SheetInput *of, const Runs *runs, Sizes **sizes,
                           double usual, int32_t enough) {
  const Size *end = runs->count ? &runs->items[runs->count - 1] : NULL;
  if (end && end->last >= enough && end->last > end->first && !end->hidden &&
      end->points > 0) {
    usual = end->points;
  }
  for (int32_t at = 0; at < runs->count; at++) {
    Size size = runs->items[at];
    bool plain = !size.points || fabs(size.points - usual) < 0.01;
    size.fixed = size.fixed && !plain;
    size.points = plain ? 0 : size.points;
    size.level = size.level > 7 ? 7 : size.level;
    if (!plain || size.hidden || size.level || size.collapsed) {
      workbook_add_size(of->in->book, sizes, &size);
    }
  }
  return usual;
}

/* ---------------------------------------------------------- conditions and checks */

/* One argument of a condition: up to a "," or ";" outside of everything. */
static const char *argument_end(const char *text) {
  int depth = 0;
  char quote = 0;
  for (; *text; text++) {
    if (quote) {
      quote = *text == quote ? 0 : quote;
    } else if (*text == '"' || *text == '\'') {
      quote = *text;
    } else if (*text == '(' || *text == '[' || *text == '{') {
      depth++;
    } else if (*text == ')' || *text == ']' || *text == '}') {
      if (!depth--) {
        return text;
      }
    } else if (!depth && (*text == ',' || *text == ';')) {
      return text;
    }
  }
  return text;
}

/* Reads up to two formulas between parentheses, or one after a comparison. */
static int read_arguments(Input *in, const char *text, bool one,
                          const char **formulas) {
  int count = 0;
  while (*text && count < 2) {
    text += strspn(text, " ");
    const char *end = one ? text + strlen(text) : argument_end(text);
    XmlText formula = {NULL, 0, 0, false};
    if (ods_read_formula(in->book, &formula, text, (size_t)(end - text))) {
      formulas[count++] = workbook_text(in->book, formula.text, formula.length);
    }
    xml_free(&formula);
    if (!*end || *end == ')') {
      break;
    }
    text = end + 1;
  }
  return count;
}

/* Texts such as "yes";"no" as one text with commas, or NULL when others are among them.
 */
static const char *read_list(Input *in, const char *text) {
  XmlText list = {NULL, 0, 0, false};
  const char *kept = NULL;
  bool texts = true;
  xml_put(&list, "=\"");
  for (int count = 0; texts && *text && *text != ')'; count++) {
    const char *end = argument_end(text);
    while (*text == ' ') {
      text++;
    }
    texts = end - text >= 2 && *text == '"' && end[-1] == '"';
    if (texts) {
      xml_put(&list, count ? "," : "");
      xml_put_bytes(&list, text + 1, (size_t)(end - text) - 2);
    }
    text = *end && *end != ')' ? end + 1 : end;
  }
  xml_put(&list, "\"");
  if (texts && !list.failed && list.length > 3) {
    kept = workbook_text(in->book, list.text, list.length);
  }
  xml_free(&list);
  return kept;
}

static const struct {
  const char *sign, *word;
  /* As in <gnm:Condition>. */
  int code;
} signs[] = {{"<=", "LTE", 7},       {">=", "GTE", 6},  {"!=", "NOT_EQUAL", 3},
             {"<>", "NOT_EQUAL", 3}, {"=", "EQUAL", 2}, {"<", "LT", 5},
             {">", "GT", 4}};

static int sign_of(const char **text) {
  while (**text == ' ') {
    ++*text;
  }
  for (int at = 0; at < 7; at++) {
    if (!strncmp(*text, signs[at].sign, strlen(signs[at].sign))) {
      *text += strlen(signs[at].sign);
      return at;
    }
  }
  return -1;
}

/* 19.605: such as cell-content-is-date() and cell-content()>=5. */
static void read_rule(Input *in, const char *text, Check *check) {
  static const struct {
    const char *word, *type;
  } types[] = {{"cell-content-is-whole-number()", "AS_INT"},
               {"cell-content-is-decimal-number()", "AS_NUMBER"},
               {"cell-content-is-date()", "AS_DATE"},
               {"cell-content-is-time()", "AS_TIME"}};

  const char *found, *start;
  check->type = "ANY";
  check->compare = "BETWEEN";
  for (size_t at = 0; at < sizeof types / sizeof *types; at++) {
    if (strstr(text, types[at].word)) {
      check->type = types[at].type;
    }
  }
  if ((found = strstr(text, "cell-content-is-in-list("))) {
    check->type = "IN_LIST";
    start = found + strlen("cell-content-is-in-list(");
    if (!(check->formulas[0] = read_list(in, start))) {
      read_arguments(in, start, false, check->formulas);
      check->formulas[1] = NULL;
    }
    return;
  }
  if ((found = strstr(text, "is-true-formula("))) {
    check->type = "CUSTOM";
    read_arguments(in, found + strlen("is-true-formula("), false, check->formulas);
    check->formulas[1] = NULL;
    return;
  }
  if (strstr(text, "cell-content-text-length")) {
    check->type = "TEXT_LENGTH";
  } else if (!strcmp(check->type, "ANY") && strstr(text, "cell-content()")) {
    check->type = "AS_NUMBER";
  }
  bool inside = (found = strstr(text, "is-between("));
  if (inside || (found = strstr(text, "is-not-between("))) {
    check->compare = inside ? "BETWEEN" : "NOT_BETWEEN";
    read_arguments(in, strchr(found, '(') + 1, false, check->formulas);
    return;
  }
  found = strstr(text, "cell-content()");
  found = found ? found : strstr(text, "text-length()");
  if (found) {
    start = strchr(found, ')') + 1;
    int sign = sign_of(&start);
    if (sign >= 0) {
      check->compare = signs[sign].word;
      read_arguments(in, start, true, check->formulas);
    }
  }
}

/* 9.4.5 */
static void read_check(Input *in) {
  void *items = in->checks;
  if (!workbook_grow(in->book, &items, &in->check_room, in->check_count,
                     sizeof(CheckEntry))) {
    return;
  }
  in->checks = items;
  CheckEntry *entry = &in->checks[in->check_count++];
  memset(entry, 0, sizeof *entry);
  const char *condition = keep(in, table(in, "condition"));
  const char *base = table(in, "base-cell-address"), *list = table(in, "display-list");
  entry->name = keep(in, table(in, "name"));
  entry->based = base && ods_next_area(&base, &entry->base, NULL);
  entry->check.blank = xml_true(table(in, "allow-empty-cell"), true);
  /* LibreOffice writes "no". */
  entry->check.list = !list || (strcmp(list, "none") && strcmp(list, "no"));
  entry->check.alarm = "NONE";
  read_rule(in, condition ? condition : "", &entry->check);
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    bool hint = in_table(in, "help-message");
    if (!hint && !in_table(in, "error-message")) {
      continue;
    }
    const char *title = keep(in, table(in, "title"));
    const char *kind = keep(in, table(in, "message-type"));
    bool shown = xml_true(table(in, "display"), !hint);
    XmlText text = {NULL, 0, 0, false};
    ods_read_lines(&in->looks, in->xml, &text);
    const char *lines = text.failed ? NULL : keep(in, text.text);
    xml_free(&text);
    /* A hint that is not shown is kept by no other program either. */
    if (hint && shown) {
      entry->check.hint_title = title;
      entry->check.hint = lines;
    } else if (!hint) {
      entry->check.title = title;
      entry->check.message = lines;
      entry->check.alarm = !shown                                 ? "NONE"
                           : kind && !strcmp(kind, "warning")     ? "WARNING"
                           : kind && !strcmp(kind, "information") ? "INFO"
                                                                  : "STOP";
    }
  }
}

/* What a condition says: the number of a comparison with its formulas, or a kind of
 * condition that has none. LibreOffice writes >5 where styles have cell-content()>5. */
static int read_condition(Input *in, const char *text, const char *cell,
                          Condition *condition, const char **formulas) {
  static const struct {
    const char *word, *type;
    bool bottom, percent, above, equal;
  } kinds[] = {{"unique", "uniqueValues", false, false, false, false},
               {"duplicate", "duplicateValues", false, false, false, false},
               {"top-elements(", "top10", false, false, false, false},
               {"bottom-elements(", "top10", true, false, false, false},
               {"top-percent(", "top10", false, true, false, false},
               {"bottom-percent(", "top10", true, true, false, false},
               {"above-average", "aboveAverage", false, false, true, false},
               {"below-average", "aboveAverage", false, false, false, false},
               {"above-equal-average", "aboveAverage", false, false, true, true},
               {"below-equal-average", "aboveAverage", false, false, false, true}};

  /* % stands for the cell and ~ for the text that is looked for. */
  static const struct {
    const char *word, *formula;
  } made[] = {{"begins-with(", "=LEFT(%,LEN(~))=~"},
              {"ends-with(", "=RIGHT(%,LEN(~))=~"},
              {"contains-text(", "=ISNUMBER(SEARCH(~,%))"},
              {"not-contains-text(", "=ISERROR(SEARCH(~,%))"},
              {"is-error", "=ISERROR(%)"},
              {"is-no-error", "=NOT(ISERROR(%))"}};

  static const char *const prefixes[] = {"of:", "oooc:", "cell-content()"};
  memset(condition, 0, sizeof *condition);
  condition->type = "";
  for (size_t at = 0; at < sizeof prefixes / sizeof *prefixes; at++) {
    size_t length = strlen(prefixes[at]);
    text += strncmp(text, prefixes[at], length) ? 0 : length;
  }
  bool inside = (!strncmp(text, "between(", 8) || strstr(text, "is-between("));
  if (inside || !strncmp(text, "not-between(", 12) || strstr(text, "is-not-between(")) {
    read_arguments(in, strchr(text, '(') + 1, false, formulas);
    return inside ? 0 : 1;
  }
  const char *found = strstr(text, "formula-is(");
  found = found ? found : strstr(text, "is-true-formula(");
  if (found) {
    read_arguments(in, strchr(found, '(') + 1, false, formulas);
    formulas[1] = NULL;
    return CONDITION_FORMULA;
  }
  for (size_t at = 0; at < sizeof made / sizeof *made; at++) {
    size_t length = strlen(made[at].word);
    if (strncmp(text, made[at].word, length) != 0) {
      continue;
    }
    const char *wanted[2] = {NULL, NULL};
    read_arguments(in, text + length, false, wanted);
    XmlText formula = {NULL, 0, 0, false};
    for (const char *letter = made[at].formula; *letter; letter++) {
      if (*letter == '%') {
        xml_put(&formula, cell);
      } else if (*letter == '~') {
        xml_put(&formula, wanted[0] ? wanted[0] + 1 : "\"\"");
      } else {
        xml_put_bytes(&formula, letter, 1);
      }
    }
    formulas[0] = formula.failed ? NULL : keep(in, formula.text);
    xml_free(&formula);
    return CONDITION_FORMULA;
  }
  for (size_t at = 0; at < sizeof kinds / sizeof *kinds; at++) {
    size_t length = strlen(kinds[at].word);
    if (!strncmp(text, kinds[at].word, length) &&
        (kinds[at].word[length - 1] == '(' || !text[length])) {
      condition->type = kinds[at].type;
      condition->bottom = kinds[at].bottom;
      condition->percent = kinds[at].percent;
      condition->above = kinds[at].above;
      condition->equal = kinds[at].equal;
      if (text[length]) {
        char digits[16];
        snprintf(digits, sizeof digits, "%.*s",
                 (int)strspn(text + length, "0123456789"), text + length);
        condition->rank = xml_integer(digits, 10);
      }
      return CONDITION_FORMULA;
    }
  }
  int sign = sign_of(&text);
  if (sign >= 0) {
    read_arguments(in, text, true, formulas);
    return signs[sign].code;
  }
  return -1;
}

static void add_condition(SheetInput *of, const char *text, const char *style,
                          const char *base, const char *areas) {
  Input *in = of->in;
  WorkbookArea first = {0, 0, 0, 0};
  Condition condition;
  const char *formulas[2] = {NULL, NULL};
  XmlText rule = {NULL, 0, 0, false}, changes = rule, cell = rule;
  next_area(areas, &first);
  if (!base || !ods_next_area(&base, &first, NULL)) {
    base = NULL;
  }
  first.bottom = first.top;
  first.right = first.left;
  put_area(&cell, &first);
  int code = read_condition(in, text, cell.text ? cell.text : "", &condition, formulas);
  ods_put_changes(&in->looks, &changes, style);
  if (code >= 0 && !changes.failed) {
    gnumeric_put_condition(in->loader, &rule, code, formulas, &condition, areas, &first,
                           changes.text);
    rules_add(in->loader, &of->rules, of->order++, areas, &rule);
  }
  xml_free(&rule);
  xml_free(&changes);
  xml_free(&cell);
}

/* The conditions of LibreOffice, which also writes them into the styles in an older
 * form when that can say them. */
static void read_conditions(SheetInput *of) {
  Input *in = of->in;
  XmlReader *xml = in->xml;
  int depth = xml->depth;
  while (xml_child(xml, depth)) {
    const char *target = keep(in, xml_get(xml, CALCEXT, "target-range-address"));
    XmlText list = {NULL, 0, 0, false};
    WorkbookArea area;
    if (!named(in, CALCEXT, "conditional-format") || !target) {
      continue;
    }
    while (ods_next_area(&target, &area, NULL)) {
      xml_put(&list, list.length ? " " : "");
      put_area(&list, &area);
    }
    const char *areas = list.failed ? NULL : keep(in, list.text);
    xml_free(&list);
    int inner = xml->depth;
    while (areas && xml_child(xml, inner)) {
      const char *value = keep(in, xml_get(xml, CALCEXT, "value"));
      const char *style = keep(in, xml_get(xml, CALCEXT, "apply-style-name"));
      const char *base = keep(in, xml_get(xml, CALCEXT, "base-cell-address"));
      if (named(in, CALCEXT, "condition") && value && style) {
        add_condition(of, value, style, base, areas);
        of->conditional = true;
      }
    }
  }
}

static void finish_marks(SheetInput *of) {
  Input *in = of->in;
  for (int32_t at = 0; at < of->conditions.count; at++) {
    const Marked *marked = &of->conditions.items[at];
    const char *areas = marked->areas.failed ? NULL : keep(in, marked->areas.text);
    for (int32_t i = 0; areas && !of->conditional && i < in->looks.map_count; i++) {
      const OdsMap *map = &in->looks.maps[i];
      if (map->style == marked->name) {
        add_condition(of, map->condition, map->apply, map->base, areas);
      }
    }
  }
  for (int32_t at = 0; at < of->checks.count; at++) {
    const Marked *marked = &of->checks.items[at];
    const char *areas = marked->areas.failed ? NULL : keep(in, marked->areas.text);
    for (int32_t i = 0; areas && i < in->check_count; i++) {
      const CheckEntry *entry = &in->checks[i];
      if (entry->name == marked->name) {
        WorkbookArea first = {0, 0, 0, 0};
        XmlText rule = {NULL, 0, 0, false};
        next_area(areas, &first);
        gnumeric_put_check(in->loader, &rule, &entry->check,
                           entry->based ? &entry->base : &first);
        rules_add(in->loader, &of->rules, INT64_MAX, areas, &rule);
        xml_free(&rule);
        break;
      }
    }
  }
}

/* --------------------------------------------------------------------------- names */

static void add_name(Input *in, const char *name, const char *formula, int32_t sheet,
                     const char *base) {
  void *items = in->names;
  WorkbookArea first = {0, 0, 0, 0};
  if (base) {
    ods_next_area(&base, &first, NULL);
  }
  /* Two names that Gnumeric gives every sheet, and what LibreOffice makes of the two of
   * Excel that say how to print, which the sheet says itself. */
  if (!name || !formula || (sheet >= 0 && !strcmp(name, "Sheet_Title")) ||
      !strncmp(name, "Excel_BuiltIn_", 14) ||
      (!strcmp(name, "Print_Area") && !strcmp(formula, "=#REF!"))) {
    return;
  }
  if (workbook_grow(in->book, &items, &in->name_room, in->name_count,
                    sizeof(NameEntry))) {
    NameEntry entry = {keep(in, name), keep(in, formula), sheet, first.top, first.left};
    in->names = items;
    in->names[in->name_count++] = entry;
  }
}

/* 9.4.11 */
static void read_names(Input *in, int32_t sheet) {
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    bool range = in_table(in, "named-range");
    const char *text = table(in, range ? "cell-range-address" : "expression");
    XmlText *formula = &in->scratch;
    if (!text || (!range && !in_table(in, "named-expression"))) {
      continue;
    }
    formula->length = 0;
    xml_put(formula, range ? "=" : "");
    if (range ? !ods_read_reference(in->book, formula, text, strlen(text))
              : !ods_read_formula(in->book, formula, text, strlen(text))) {
      formula->length = 0;
      xml_put(formula, "=");
      xml_put(formula, text);
    }
    add_name(in, table(in, "name"), formula->text, sheet,
             table(in, "base-cell-address"));
  }
}

static bool has_name(const Input *in, const char *name, int32_t sheet) {
  for (int32_t at = 0; at < in->name_count; at++) {
    if (in->names[at].sheet == sheet && !strcmp(in->names[at].name, name)) {
      return true;
    }
  }
  return false;
}

/* Names that say what is printed, as .xlsx and .gnumeric files have them. */
static void add_print_names(SheetInput *of, const char *ranges) {
  Input *in = of->in;
  XmlText *formula = &in->scratch;
  int count = 0;
  formula->length = 0;
  xml_put(formula, "=");
  if (ranges && ods_read_areas(in->book, formula, ranges) && !formula->failed &&
      !has_name(in, "Print_Area", of->index)) {
    add_name(in, "Print_Area", formula->text, of->index, NULL);
  }
  bool both =
      of->titles[0][1] >= of->titles[0][0] && of->titles[1][1] >= of->titles[1][0];
  formula->length = 0;
  xml_put(formula, both ? "=(" : "=");
  for (int columns = 1; columns >= 0; columns--) {
    const int32_t *titles = of->titles[columns];
    if (titles[1] < titles[0]) {
      continue;
    }
    FormulaText name;
    Arena *arena = &in->book->arena;
    FormulaMark mark = formula_mark(arena);
    char text[48];
    memset(&name, 0, sizeof name);
    name.arena = arena;
    formula_append_sheet(&name, of->sheet->name, strlen(of->sheet->name));
    formula_append(&name, "!$", 2);
    if (columns) {
      formula_append_column(&name, titles[0]);
      formula_append(&name, ":$", 2);
      formula_append_column(&name, titles[1]);
    } else {
      snprintf(text, sizeof text, "%d:$%d", (int)titles[0] + 1, (int)titles[1] + 1);
      formula_append(&name, text, strlen(text));
    }
    xml_put(formula, count++ ? "," : "");
    xml_put_bytes(formula, name.text, name.failed ? 0 : name.length);
    formula_release(arena, mark);
  }
  xml_put(formula, both ? ")" : "");
  if (count && !formula->failed && !has_name(in, "Print_Titles", of->index)) {
    add_name(in, "Print_Titles", formula->text, of->index, NULL);
  }
}

static bool finish_names(Input *in) {
  Workbook *book = in->book;
  bool good = true;
  /* Names of the whole document first, then those of each sheet. */
  for (int32_t home = -1; good && home < book->sheet_count; home++) {
    for (int32_t at = 0; good && at < in->name_count; at++) {
      const NameEntry *name = &in->names[at];
      const char *text = name->formula;
      if (!text || !name->name || name->sheet != home) {
        continue;
      }
      Formula *formula = loader_formula(in->loader, text, strlen(text), name->row,
                                        name->column, false);
      good = loader_name(in->loader, name->name, home < 0 ? -1 : book->sheets[home]->id,
                         formula);
    }
  }
  return good;
}

/* ------------------------------------------------------------------------- settings */

static void read_view_item(Input *in, View *view, const char *name, const char *text) {
  int64_t number = xml_integer(text, 0);
  int32_t place = number > 0 && number < WORKBOOK_ROWS ? (int32_t)number : 0;
  int32_t column = place < WORKBOOK_COLUMNS ? place : 0;
  bool yes = xml_true(text, false);
  if (!strcmp(name, "CursorPositionX")) {
    view->cursor_column = column;
  } else if (!strcmp(name, "CursorPositionY")) {
    view->cursor_row = place;
  } else if (!strcmp(name, "HorizontalSplitMode")) {
    view->frozen_columns = number == 2;
  } else if (!strcmp(name, "VerticalSplitMode")) {
    view->frozen_rows = number == 2;
  } else if (!strcmp(name, "HorizontalSplitPosition")) {
    view->split_column = column;
  } else if (!strcmp(name, "VerticalSplitPosition")) {
    view->split_row = place;
  } else if (!strcmp(name, "PositionLeft")) {
    view->left = column;
  } else if (!strcmp(name, "PositionRight")) {
    view->right = column;
  } else if (!strcmp(name, "PositionTop")) {
    view->top = place;
  } else if (!strcmp(name, "PositionBottom")) {
    view->bottom = place;
  } else if (!strcmp(name, "ZoomValue")) {
    view->zoom = number;
  } else if (!strcmp(name, "ShowGrid")) {
    view->no_grid = !yes;
  } else if (!strcmp(name, "ShowZeroValues")) {
    view->no_zeros = !yes;
  } else if (!strcmp(name, "HasColumnRowHeaders")) {
    view->no_headers = !yes;
  } else if (!strcmp(name, "IsOutlineSymbolsSet")) {
    view->no_outline = !yes;
  } else if (!strcmp(name, "ShowFormulas")) {
    view->formulas = yes;
  } else if (!strcmp(name, "ActiveTable")) {
    in->active = keep(in, text);
  }
}

/* 3.10: items inside of maps. SHEET is the map of a sheet when the reader is in one. */
static void read_settings(Input *in, View *view, bool tables, int level) {
  int depth = in->xml->depth;
  size_t length;
  while (level < 16 && !in->book->failed && xml_child(in->xml, depth)) {
    const char *name = keep(in, xml_get(in->xml, CONFIG, "name"));
    if (named(in, CONFIG, "config-item")) {
      const char *text = xml_content(in->xml, &length);
      if (text && name) {
        read_view_item(in, view, name, text);
      }
    } else if (tables && named(in, CONFIG, "config-item-map-entry")) {
      View sheet = *view;
      void *items;
      sheet.sheet = name;
      read_settings(in, &sheet, false, level + 1);
      items = in->views;
      if (name && workbook_grow(in->book, &items, &in->view_room, in->view_count,
                                sizeof(View))) {
        in->views = items;
        in->views[in->view_count++] = sheet;
      }
    } else {
      read_settings(in, view, name && !strcmp(name, "Tables"), level + 1);
    }
  }
}

static void put_view(Input *in, const View *view, Sheet *sheet, int32_t index,
                     XmlText *attributes) {
  XmlText after = {NULL, 0, 0, false};
  View plain;
  memset(&plain, 0, sizeof plain);
  view = view ? view : &plain;
  bool rows = view->frozen_rows && view->split_row > view->top;
  bool columns = view->frozen_columns && view->split_column > view->left;
  WorkbookArea corner = {rows ? view->top : view->bottom, view->left, 0, 0};
  WorkbookArea scrolled = {view->bottom, columns ? view->right : view->left, 0, 0};
  WorkbookArea rest = {rows ? view->split_row : corner.top,
                       columns ? view->split_column : corner.left, 0, 0};
  gnumeric_flag(attributes, "OutlineSymbolsBelow", true);
  gnumeric_flag(attributes, "OutlineSymbolsRight", true);
  gnumeric_flag(attributes, "DisplayFormulas", view->formulas);
  gnumeric_flag(attributes, "HideZero", view->no_zeros);
  gnumeric_flag(attributes, "HideGrid", view->no_grid);
  gnumeric_flag(attributes, "HideColHeader", view->no_headers);
  gnumeric_flag(attributes, "HideRowHeader", view->no_headers);
  gnumeric_flag(attributes, "DisplayOutlines", !view->no_outline);
  sheet->zoom = view->zoom >= 10 && view->zoom <= 400 ? (double)view->zoom / 100 : 1;
  corner.bottom = corner.top;
  corner.right = corner.left;
  scrolled.bottom = scrolled.top;
  scrolled.right = scrolled.left;
  rest.bottom = rest.top;
  rest.right = rest.left;
  if (rows || columns) {
    gnumeric_put_view(&after, &scrolled, &corner, &rest);
  } else {
    gnumeric_put_view(&after, &scrolled, NULL, NULL);
  }
  const XmlText *filters = &in->filters[index];
  after.failed |= filters->failed;
  if (filters->length) {
    xml_put(&after, "<gnm:Filters>");
    xml_put_bytes(&after, filters->text, filters->length);
    xml_put(&after, "</gnm:Filters>");
  }
  xml_put(&after, "<gnm:Selections");
  xml_put_integer(&after, "CursorCol", view->cursor_column);
  xml_put_integer(&after, "CursorRow", view->cursor_row);
  xml_put(&after, "><gnm:Selection");
  xml_put_integer(&after, "startCol", view->cursor_column);
  xml_put_integer(&after, "startRow", view->cursor_row);
  xml_put_integer(&after, "endCol", view->cursor_column);
  xml_put_integer(&after, "endRow", view->cursor_row);
  xml_put(&after, "/></gnm:Selections>");
  sheet->after =
      after.failed ? NULL : workbook_text(in->book, after.text, after.length);
  xml_free(&after);
}

/* --------------------------------------------------------------------- one sheet */

static int compare_height(const void *left, const void *right) {
  const Placed *a = left, *b = right;
  return a->height != b->height ? (a->height > b->height) - (a->height < b->height)
                                : (a->order > b->order) - (a->order < b->order);
}

static void finish_sheet(SheetInput *of, const char *page, const char *ranges) {
  Input *in = of->in;
  Sheet *sheet = of->sheet;
  Printing printing;
  XmlText before = {NULL, 0, 0, false};
  static const char *const elements[2] = {"hPageBreaks", "vPageBreaks"};
  const Printing *known = ods_page(&in->looks, page);
  /* LibreOffice starts with columns of 0.889 inch and rows of 0.178 inch. */
  sheet->column_size = finish_sizes(of, &of->columns, &sheet->columns, 64, 255);
  sheet->row_size = finish_sizes(of, &of->rows, &sheet->rows, 12.8, 1023);
  finish_marks(of);
  loader_looks(in->loader, sheet, &of->paints, &of->rules);
  printing_start(&printing);
  printing = known ? *known : printing;
  for (int rows = 1; rows >= 0; rows--) {
    if (of->break_count[rows]) {
      xml_put(&printing.breaks, "<gnm:");
      xml_put(&printing.breaks, elements[rows]);
      xml_put_integer(&printing.breaks, "count", of->break_count[rows]);
      xml_put(&printing.breaks, ">");
      xml_put(&printing.breaks, of->breaks[rows].text ? of->breaks[rows].text : "");
      xml_put(&printing.breaks, "</gnm:");
      xml_put(&printing.breaks, elements[rows]);
      xml_put(&printing.breaks, ">");
    }
  }
  gnumeric_put_printing(&before, &printing);
  sheet->before = before.failed ? NULL : keep(in, before.text);
  sheet->attributes = of->attributes.length ? keep(in, of->attributes.text) : NULL;
  add_print_names(of, ranges);
  if (of->placed_count) {
    qsort(of->placed, (size_t)of->placed_count, sizeof *of->placed, compare_height);
  }
  for (int32_t at = 0; at < of->placed_count; at++) {
    Placed *placed = &of->placed[at];
    shape_add(in->package, of->index, &in->drawings[of->index], &in->pictures,
              &placed->shape, &placed->anchor);
    xml_free(&placed->shape.text);
  }
  xml_free(&printing.breaks);
  xml_free(&before);
}

static void free_marks(MarkedList *list) {
  for (int32_t at = 0; at < list->count; at++) {
    xml_free(&list->items[at].areas);
  }
  free(list->items);
}

/* 9.1.2 */
static bool read_table(Input *in) {
  Workbook *book = in->book;
  SheetInput of;
  if (book->sheet_count >= WORKBOOK_SHEETS) {
    in->loader->problem = "The document has too many sheets";
    return false;
  }
  const char *name = keep(in, table(in, "name"));
  const char *ranges = keep(in, table(in, "print-ranges"));
  const OdsStyle *style = ods_style(&in->looks, ODS_SHEETS, table(in, "style-name"));
  const char *page = style ? style->page : NULL;
  bool locked = xml_true(table(in, "protected"), false);
  Sheet *sheet =
      workbook_new_sheet(book, loader_sheet_name(in->loader, name ? name : ""));
  if (!sheet || !workbook_append_sheet(book, sheet)) {
    return false;
  }
  memset(&of, 0, sizeof of);
  of.in = in;
  of.sheet = sheet;
  of.index = book->sheet_count - 1;
  of.titles[0][1] = of.titles[1][1] = -1;
  if (style) {
    sheet->visible = !style->hidden;
    sheet->tab_color = style->tab;
  }
  if (style && style->leftward) {
    gnumeric_flag(&of.attributes, "RTL_Layout", true);
  }
  if (locked) {
    gnumeric_flag(&of.attributes, "Protected", true);
  }
  WorkbookArea all = {0, 0, WORKBOOK_ROWS - 1, WORKBOOK_COLUMNS - 1};
  loader_paint(in->loader, &of.paints, &all, ods_look(&in->looks, NULL));
  int depth = in->xml->depth;
  bool good = true;
  while (good && !book->failed && xml_child(in->xml, depth)) {
    bool known;
    if (in_table(in, "table-row") || in_table(in, "table-rows") ||
        in_table(in, "table-header-rows") || in_table(in, "table-row-group")) {
      of.closed = of.closed && of.rows.count;
    }
    good = read_line(&of, &known);
    if (known) {
      continue;
    }
    if (named(in, OFFICE, "forms")) {
      read_forms(&of, 0);
    } else if (in_table(in, "shapes")) {
      Anchor anchor;
      int inner = in->xml->depth;
      memset(&anchor, 0, sizeof anchor);
      while (xml_child(in->xml, inner)) {
        if (in->xml->space == DRAW) {
          read_shape(&of, &anchor);
        }
      }
    } else if (named(in, VISUAL_XML, "visuals")) {
      read_visuals(in->loader, sheet, in->xml);
    } else if (named(in, TABLE_XML, "tables")) {
      read_tables(in->loader, sheet, in->xml);
    } else if (named(in, PIVOT_XML, "pivots")) {
      read_pivots(in->loader, sheet, in->xml);
    } else if (in_table(in, "named-expressions")) {
      read_names(in, of.index);
    } else if (named(in, CALCEXT, "conditional-formats")) {
      read_conditions(&of);
    }
  }
  if (good && !book->failed) {
    finish_sheet(&of, page, ranges);
  } else {
    for (int32_t at = 0; at < of.placed_count; at++) {
      xml_free(&of.placed[at].shape.text);
    }
  }
  free(of.paints.items);
  free(of.rules.items);
  free(of.rows.items);
  free(of.columns.items);
  free(of.defaults);
  free(of.placed);
  free(of.controls);
  free_marks(&of.checks);
  free_marks(&of.conditions);
  xml_free(&of.attributes);
  xml_free(&of.breaks[0]);
  xml_free(&of.breaks[1]);
  return good && !in->xml->problem;
}

/* ---------------------------------------------------------------------- the document
 */

/* 9.4.1 */
static void read_calculation(Input *in) {
  Workbook *book = in->book;
  int depth = in->xml->depth;
  book->iterate = false;
  while (xml_child(in->xml, depth)) {
    if (in_table(in, "null-date")) {
      const char *date = table(in, "date-value");
      book->from_1904 = date && !strncmp(date, "1904", 4);
    } else if (in_table(in, "iteration")) {
      const char *state = table(in, "status");
      int64_t steps = xml_integer(table(in, "steps"), 100);
      double tolerance = xml_number(table(in, "maximum-difference"), 0.001);
      book->iterate = state && !strcmp(state, "enable");
      book->iterations = steps >= 1 && steps <= 32767 ? (int32_t)steps : 100;
      book->tolerance = tolerance >= 0 ? tolerance : 0.001;
    }
  }
}

/* ODF 1.3 part 3, table:filter-condition. Keep each two-term column
 * together when reading back the groups written by put_filter_field. */
static bool read_filter_term(Input *in, FilterField *field, int i) {
  const char *op = table(in, "operator"), *value = table(in, "value");
  const char *type = table(in, "data-type");
  if (!op || !in_table(in, "filter-condition")) {
    return false;
  }
  if (!i && !strcmp(op, "empty")) {
    field->blanks = true;
    return true;
  }
  if (!i && (!strcmp(op, "top values") || !strcmp(op, "bottom values") ||
             !strcmp(op, "top percent") || !strcmp(op, "bottom percent"))) {
    field->bucket = true;
    field->top = *op == 't';
    field->items = strstr(op, "values") != NULL;
    field->count = xml_number(value, -1);
    return field->count > 0;
  }
  for (int k = 0; k < 6; k++) {
    if (!strcmp(op, filter_ops[k][2])) {
      field->op[i] = filter_ops[k][1];
      field->numeric[i] = type && !strcmp(type, "number");
      field->value[i] = keep(in, value);
      return field->value[i] != NULL;
    }
  }
  return false;
}

static bool read_filter_group(Input *in, XmlText *fields, int width, int level) {
  bool either = in_table(in, "filter-or");
  int depth = in->xml->depth;
  FilterField field = {0};
  int terms = 0;
  while (xml_child(in->xml, depth)) {
    int64_t index = xml_integer(table(in, "field-number"), -1);
    if (terms && field.index != index) {
      if (either) {
        return false;
      }
      gnumeric_put_field(fields, &field);
      field = (FilterField){0};
      terms = 0;
    }
    if (!either && (xml_is(in->xml, FILTER_XML, "rule") ||
                    xml_is(in->xml, FILTER_XML, "choices"))) {
      if (!filter_extension(fields, in->xml, width)) {
        return false;
      }
    } else if (!either && level < 2 &&
               (in_table(in, "filter-and") || in_table(in, "filter-or"))) {
      if (!read_filter_group(in, fields, width, level + 1)) {
        return false;
      }
    } else {
      if (index < 0 || index >= width) {
        return false;
      }
      const char *op = table(in, "operator");
      if (either && !field.bucket && in_table(in, "filter-condition") && op &&
          (!field.op[0] || !strcmp(field.op[0], "eq")) &&
          (!field.op[1] || !strcmp(field.op[1], "eq")) &&
          (!strcmp(op, "empty") || !strcmp(op, "="))) {
        const char *type = table(in, "data-type");
        if (!strcmp(op, "empty")) {
          field.blanks = true;
        } else if (!filter_choice(in->book, &field, keep(in, table(in, "value")),
                                  type && !strcmp(type, "number"))) {
          return false;
        }
      } else if (terms >= 2 || field.blanks || field.bucket ||
                 !read_filter_term(in, &field, terms)) {
        return false;
      }
      field.index = index;
      field.both = !either;
      terms++;
    }
  }
  if (terms) {
    gnumeric_put_field(fields, &field);
  }
  return true;
}

/* 9.4.15: those with a name work like named ranges, and those that show buttons are
 * filters. */
static void read_ranges(Input *in) {
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    const char *target = table(in, "target-range-address");
    const char *title = table(in, "name");
    XmlText *formula = &in->scratch;
    formula->length = 0;
    xml_put(formula, "=");
    if (target && title && strncmp(title, "__Anonymous_", 12) != 0 &&
        ods_read_areas(in->book, formula, target) && !has_name(in, title, -1)) {
      add_name(in, title, formula->text, -1, NULL);
    }
    WorkbookArea area;
    XmlText name = {NULL, 0, 0, false};
    if (xml_true(table(in, "display-filter-buttons"), false) && target &&
        ods_next_area(&target, &area, &name) && !name.failed) {
      int32_t sheet =
          workbook_find_sheet(in->book, name.text ? name.text : "", name.length);
      if (sheet >= 0) {
        XmlText *out = &in->filters[sheet];
        xml_put(out, "<gnm:Filter");
        if (xml_true(xml_get(in->xml, FILTER_XML, "partial"), false)) {
          xml_put_attribute(out, "zf:partial", "1");
        }
        xml_put(out, " Area=\"");
        put_area(out, &area);
        bool has_fields = false;
        while (xml_child(in->xml, depth + 1)) {
          if (in_table(in, "filter")) {
            XmlText fields = {0};
            if (read_filter_group(in, &fields, area.right - area.left + 1, 0) &&
                fields.length && !has_fields) {
              xml_put(out, "\">");
              xml_put_bytes(out, fields.text, fields.length);
              has_fields = true;
            }
            out->failed |= fields.failed;
            xml_free(&fields);
          }
        }
        xml_put(out, has_fields ? "</gnm:Filter>" : "\"/>");
      }
    }
    xml_free(&name);
  }
}

static bool read_content(Input *in) {
  XmlReader *xml = in->xml;
  bool good = true;
  while (good && !in->book->failed && xml_child(xml, 1)) {
    if (named(in, OFFICE, "font-face-decls") || named(in, OFFICE, "automatic-styles")) {
      ods_read_styles(&in->looks, xml);
    } else if (named(in, OFFICE, "body")) {
      while (good && xml_child(xml, 2)) {
        if (!named(in, OFFICE, "spreadsheet")) {
          in->loader->problem = "The file is not a workbook";
          good = false;
        }
        while (good && xml_child(xml, 3)) {
          if (in_table(in, "calculation-settings")) {
            read_calculation(in);
          } else if (in_table(in, "content-validations")) {
            while (xml_child(xml, 4)) {
              if (in_table(in, "content-validation")) {
                read_check(in);
              }
            }
          } else if (in_table(in, "table")) {
            good = read_table(in);
          } else if (in_table(in, "named-expressions")) {
            read_names(in, -1);
          } else if (in_table(in, "database-ranges")) {
            read_ranges(in);
          }
        }
      }
    }
  }
  if (xml->problem && !in->loader->problem) {
    in->loader->problem = xml->problem;
  }
  return good && !xml->problem && !in->book->failed;
}

/* .gnumeric files say in the same words who wrote the document. */
static void read_author(Input *in) {
  XmlText out = {NULL, 0, 0, false};
  /* With these spaces what only OpenDocument knows declares itself. */
  if (package_open(in->package, "meta.xml", gnumeric_spaces) && xml_child(in->xml, 1)) {
    xml_put(&out, "<office:document-meta office:version=\"1.2\">");
    if (xml_copy(in->xml, &out, NULL)) {
      xml_put(&out, "</office:document-meta>");
      bool good = !out.failed && gnumeric_readable(in->book, out.text);
      in->book->before = good ? keep(in, out.text) : NULL;
    }
  }
  xml_free(&out);
}

static void finish_charts(Input *in, int32_t sheet) {
  Drawings *drawings = &in->drawings[sheet];
  for (int32_t at = 0; at < drawings->frame_count && !in->book->failed; at++) {
    const Frame *frame = &drawings->frames[at];
    XmlText element = {NULL, 0, 0, false};
    if (frame->place &&
        ods_read_chart(in->package, frame->part, frame->place, &element) &&
        !element.failed) {
      drawings->items[frame->object].element =
          workbook_text(in->book, element.text, element.length);
    }
    xml_free(&element);
  }
}

bool workbook_read_ods(Loader *loader, Package *package) {
  Workbook *book = loader->book;
  Input *in = workbook_obtain(book, sizeof *in);
  if (!in) {
    return false;
  }
  in->loader = loader;
  in->package = package;
  in->book = book;
  in->xml = package->xml;
  in->looks.book = book;
  read_author(in);
  if (package_open(package, "settings.xml", ods_spaces)) {
    View view;
    memset(&view, 0, sizeof view);
    read_settings(in, &view, false, 0);
  }
  ods_read_looks(package, &in->looks);
  bool good = package_open(package, "content.xml", ods_spaces) && read_content(in) &&
              finish_names(in);
  for (int32_t at = 0; at < book->sheet_count; at++) {
    Sheet *sheet = book->sheets[at];
    if (good) {
      const View *view = NULL;
      XmlText attributes = {NULL, 0, 0, false};
      for (int32_t i = 0; i < in->view_count; i++) {
        view = strcmp(in->views[i].sheet, sheet->name) ? view : &in->views[i];
      }
      xml_put(&attributes, sheet->attributes ? sheet->attributes : "");
      put_view(in, view, sheet, at, &attributes);
      sheet->attributes = attributes.failed ? NULL : keep(in, attributes.text);
      xml_free(&attributes);
      finish_charts(in, at);
    }
    drawings_finish(book, sheet, &in->drawings[at]);
    xml_free(&in->filters[at]);
  }
  if (good) {
    int32_t active =
        in->active ? workbook_find_sheet(book, in->active, strlen(in->active)) : 0;
    in->scratch.length = 0;
    xml_put(&in->scratch, "<gnm:UIData");
    xml_put_integer(&in->scratch, "SelectedTab", active > 0 ? active : 0);
    xml_put(&in->scratch, "/>");
    book->after = keep(in, in->scratch.text);
  }
  pictures_finish(book, &in->pictures);
  ods_free_looks(&in->looks);
  xml_free(&in->scratch);
  free(in->names);
  free(in->checks);
  free(in->views);
  free(in);
  return good && !book->failed;
}
