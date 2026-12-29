#include "ods.h"

#include <stdio.h>

/* Writes .ods files, OpenDocument 1.3 part 3. */

/* What the cells of a sheet with the same look share. */
typedef struct {
  const WorkbookLook *look;
  /* The first row and column that have it. */
  int32_t top, left;
  bool ready;
  /* Zero for the default style and for no check. */
  int32_t style, check;
  const char *link, *tip;
} Entry;

/* What <gnm:PrintInformation> and the names of a sheet say about its pages. */
typedef struct {
  WorkbookArea rows, columns;
  bool has_rows, has_columns;
  XmlText ranges;
  int32_t *breaks[2];
  int32_t break_count[2], break_room[2];
} Paging;

/* Where the writing of rows or columns stands. */
typedef struct {
  bool rows;
  int32_t limit;
  uint8_t level;
  bool titles;
  const Sizes *sizes;
  double usual;
} Lane;

typedef struct {
  OdsOutput *out;
  const Sheet *sheet;
  int32_t index;
  OdsNumbers known;
  Entry *entries;
  int32_t count, room;
  Paging paging;
  OdsPieces pieces;
  int32_t piece;
  /* Rows where something begins that the rows before do not have. */
  int32_t *cuts;
  int32_t cut_count, cut_room;
  XmlText body;
} SheetOutput;

static const XmlText nothing = {NULL, 0, 0, false};

static const char spaces[] =
    " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
    " xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
    " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\""
    " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
    " xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\""
    " xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\""
    " xmlns:svg=\"urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0\""
    " xmlns:number=\"urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0\""
    " xmlns:chart=\"urn:oasis:names:tc:opendocument:xmlns:chart:1.0\""
    " xmlns:form=\"urn:oasis:names:tc:opendocument:xmlns:form:1.0\""
    " xmlns:script=\"urn:oasis:names:tc:opendocument:xmlns:script:1.0\""
    " xmlns:zf=\"" FILTER_NAMESPACE "\""
    " xmlns:config=\"urn:oasis:names:tc:opendocument:xmlns:config:1.0\""
    " xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\""
    " xmlns:dc=\"http://purl.org/dc/elements/1.1/\""
    " xmlns:xlink=\"http://www.w3.org/1999/xlink\""
    " xmlns:of=\"urn:oasis:names:tc:opendocument:xmlns:of:1.2\""
    " xmlns:ooo=\"http://openoffice.org/2004/office\""
    " xmlns:css3t=\"http://www.w3.org/TR/css3-text/\""
    " xmlns:calcext=\"urn:org:documentfoundation:names:experimental:calc:xmlns:"
    "calcext:1.0\""
    " xmlns:loext=\"urn:org:documentfoundation:names:experimental:office:xmlns:"
    "loext:1.0\""
    " xmlns:gnm=\"http://www.gnumeric.org/odf-extension/1.0\""
    " office:version=\"1.3\"";

void ods_put_spaces(XmlText *out) {
  xml_put(out, spaces);
}

static void put_flag(XmlText *out, const char *name, bool value) {
  xml_put_attribute(out, name, value ? "true" : "false");
}

/* Takes over what went wrong with a text and frees it. */
static void end_text(XmlText *out, XmlText *text) {
  out->failed = out->failed || text->failed;
  xml_free(text);
}

/* 'My sheet'.C5 without dollar signs. */
static void put_address(XmlText *out, const char *sheet, int32_t row, int32_t column) {
  const WorkbookArea area = {row, column, row, column};
  XmlText name = nothing;
  ods_write_sheet(&name, sheet, strlen(sheet));
  xml_put(out, name.text ? name.text + 1 : "");
  xml_put(out, ".");
  put_area(out, &area);
  end_text(out, &name);
}

static void put_base(XmlText *out, const char *name, const char *sheet, int32_t row,
                     int32_t column) {
  XmlText text = nothing;
  put_address(&text, sheet, row, column);
  xml_put_attribute(out, name, text.text ? text.text : "");
  end_text(out, &text);
}

bool ods_put_areas(XmlText *out, const char *formula, size_t length) {
  XmlText text = nothing;
  size_t start = out->length;
  bool good = true, quoted = false, inside = false, any = false;
  ods_write_formula(&text, formula, length);
  for (size_t at = 0; good && at < text.length; at++) {
    char letter = text.text[at];
    if (letter == '[' && !inside) {
      xml_put(out, any ? " " : "");
      inside = any = true;
    } else if (inside) {
      quoted = letter == '\'' ? !quoted : quoted;
      if (letter == ']' && !quoted) {
        inside = false;
      } else {
        good = letter != '#';
        xml_put_bytes(out, &letter, 1);
      }
    } else {
      good = strchr("()~ ", letter) != NULL;
    }
  }
  good = good && any && !inside && !text.failed;
  out->length = good ? out->length : start;
  xml_free(&text);
  return good;
}

/* -------------------------------------------------------------------- the package */

void ods_add_part(OdsOutput *out, const char *name, const char *type, const void *bytes,
                  size_t length, bool packed) {
  ziran_zip_add(&out->zip, name, bytes, length, packed ? 6 : 0);
  xml_put(&out->manifest, "<manifest:file-entry");
  xml_put_attribute(&out->manifest, "manifest:full-path", name);
  xml_put_attribute(&out->manifest, "manifest:media-type", type);
  xml_put(&out->manifest, "/>\n");
}

static void add_xml(OdsOutput *out, const char *name, XmlText *text) {
  if (text->failed || !text->length) {
    out->zip.failed = 1;
  } else {
    ods_add_part(out, name, "text/xml", text->text, text->length, true);
  }
  xml_free(text);
}

/* ---------------------------------------------------------------------- the looks */

/* Adds a formula of a rule, which counts from A1, for the first cell of ENTRY. */
static void put_rule(OdsOutput *out, XmlText *to, const char *text, size_t length,
                     const Entry *entry) {
  Arena *arena = &out->book->arena;
  FormulaMark mark = formula_mark(arena);
  FormulaText moved;
  XmlText plain = nothing, formula = nothing;
  memset(&moved, 0, sizeof moved);
  moved.arena = arena;
  gnumeric_plain_formula(text, length, &plain);
  xml_put(&formula, plain.length && plain.text[0] == '=' ? "" : "=");
  xml_put_bytes(&formula, plain.text, plain.length);
  FormulaTree *tree =
      formula.failed ? NULL : formula_parse(formula.text, formula.length);
  if (tree) {
    formula_wrap(tree, entry->top, entry->left, RULE_ROWS, RULE_COLUMNS, &moved);
    ods_write_formula(to, moved.text, moved.length);
  } else {
    xml_put(to, plain.text ? plain.text : "");
  }
  to->failed = to->failed || moved.failed || formula.failed;
  formula_tree_free(tree);
  formula_release(arena, mark);
  end_text(to, &plain);
  end_text(to, &formula);
}

/* The expressions of the current element. Returns how many there are. */
static int read_expressions(OdsOutput *out, const Entry *entry, XmlText formulas[2],
                            XmlText *plain) {
  XmlReader *xml = out->xml;
  bool second = xml_is(xml, GNUMERIC, "Expression1");
  if (!second && !xml_is(xml, GNUMERIC, "Expression0")) {
    return 0;
  }
  size_t length;
  const char *text = xml_content(xml, &length);
  if (!text || !length) {
    return 0;
  }
  if (plain) {
    gnumeric_plain_formula(text, length, plain);
  }
  put_rule(out, &formulas[second], text, length, entry);
  return 1;
}

/* What the operators of <gnm:Condition> mean. % stands for the first formula, ~ for the
 * second and @ for the cell. */
static const char *condition_text(int64_t operator) {
  static const char *const usual[] = {"cell-content-is-between(%,~)",
                                      "cell-content-is-not-between(%,~)",
                                      "cell-content()=%",
                                      "cell-content()!=%",
                                      "cell-content()>%",
                                      "cell-content()<%",
                                      "cell-content()>=%",
                                      "cell-content()<=%",
                                      "is-true-formula(%)"};
  static const char *const texts[] = {"is-true-formula(ISNUMBER(SEARCH(%;@)))",
                                      "is-true-formula(ISERROR(SEARCH(%;@)))",
                                      "is-true-formula(LEFT(@;LEN(%))=%)",
                                      "is-true-formula(LEFT(@;LEN(%))<>%)",
                                      "is-true-formula(RIGHT(@;LEN(%))=%)",
                                      "is-true-formula(RIGHT(@;LEN(%))<>%)",
                                      "is-true-formula(ISERROR(@))",
                                      "is-true-formula(NOT(ISERROR(@)))",
                                      "is-true-formula(LEN(TRIM(@))=0)",
                                      "is-true-formula(LEN(TRIM(@))>0)"};
  return operator>= 0 && operator<= 8 ? usual[operator] : operator>= 16 && operator<= 25
      ? texts[operator- 16] : NULL;
}

static void put_condition(SheetOutput *of, const Entry *entry, XmlText *maps) {
  OdsOutput *out = of->out;
  XmlReader *xml = out->xml;
  const char *meaning =
      condition_text(xml_integer(xml_get(xml, XML_NONE, "Operator"), -1));
  XmlText formulas[2] = {nothing, nothing}, condition = nothing, elements = nothing;
  XmlText attributes = nothing;
  WorkbookLook look = out->plain;
  unsigned changes = 0;
  int depth = xml->depth;
  while (xml_child(xml, depth)) {
    if (xml_is(xml, GNUMERIC, "Style")) {
      changes = gnumeric_read_changes(out->book, xml, &look);
    } else {
      read_expressions(out, entry, formulas, NULL);
    }
  }
  bool good = meaning != NULL;
  for (const char *at = meaning ? meaning : ""; *at; at++) {
    if (*at == '%' || *at == '~') {
      const XmlText *formula = &formulas[*at == '~'];
      good = good && formula->length;
      xml_put(&condition, formula->text ? formula->text : "");
    } else if (*at == '@') {
      const WorkbookArea cell = {entry->top, entry->left, entry->top, entry->left};
      xml_put(&condition, "[.");
      put_area(&condition, &cell);
      xml_put(&condition, "]");
    } else {
      xml_put_bytes(&condition, at, 1);
    }
  }
  if (good) {
    for (int side = 0; side < WORKBOOK_BORDERS; side++) {
      changes |= look.borders[side].style ? (unsigned)ODS_BORDER << side : 0;
    }
    xml_put(&attributes, " style:parent-style-name=\"Default\"");
    if (changes & CHANGE_FORMAT) {
      ods_put_format(&attributes, &out->common,
                     ods_new_format(&out->common, look.format));
    }
    ods_put_look(&elements, &look, changes);
    int32_t number =
        ods_new_style(&out->common, ODS_CELLS, attributes.text ? attributes.text : "",
                      elements.text ? elements.text : "");
    xml_put(maps, "<style:map");
    xml_put_attribute(maps, "style:condition", condition.text);
    ods_put_style(maps, "style:apply-style-name", &out->common, ODS_CELLS, number);
    put_base(maps, "style:base-cell-address", of->sheet->name, entry->top, entry->left);
    xml_put(maps, "/>");
  }
  end_text(maps, &formulas[0]);
  end_text(maps, &formulas[1]);
  end_text(maps, &condition);
  end_text(maps, &elements);
  end_text(maps, &attributes);
}

/* The words of a list such as "a,b,c" as separate texts. */
static bool put_list(XmlText *out, const char *text, size_t length) {
  if (length < 2 || text[0] != '"' || text[length - 1] != '"') {
    return false;
  }
  for (size_t at = 1; at < length - 1; at++) {
    if (text[at] == '"' && text[++at] != '"') {
      return false;
    }
  }
  for (size_t at = 0; at < length; at++) {
    xml_put(out, text[at] == ',' ? "\";\"" : "");
    xml_put_bytes(out, text + at, text[at] != ',');
  }
  return true;
}

static void put_message(XmlText *out, const char *element, const char *kind,
                        const char *title, const char *text, bool shown) {
  xml_put(out, "<table:");
  xml_put(out, element);
  if (kind) {
    xml_put_attribute(out, "table:message-type", kind);
  }
  if (title && *title) {
    xml_put_attribute(out, "table:title", title);
  }
  put_flag(out, "table:display", shown);
  xml_put(out, ">");
  if (text && *text) {
    const OdsText lines = {text, strlen(text), NULL, NULL, NULL};
    ods_put_text(NULL, out, &lines, NULL);
  }
  xml_put(out, "</table:");
  xml_put(out, element);
  xml_put(out, ">");
}

/* 9.4.5. Reads <gnm:Validation> and adds what it asks for. */
static void put_check(SheetOutput *of, const Entry *entry, XmlText *attributes,
                      XmlText *messages) {
  static const char *const types[][2] = {
      {"AS_INT", "cell-content-is-whole-number() and cell-content"},
      {"AS_NUMBER", "cell-content-is-decimal-number() and cell-content"},
      {"AS_DATE", "cell-content-is-date() and cell-content"},
      {"AS_TIME", "cell-content-is-time() and cell-content"},
      {"TEXT_LENGTH", "cell-content-text-length"}};
  static const char *const signs[][2] = {{"EQUAL", "="}, {"NOT_EQUAL", "!="},
                                         {"GT", ">"},    {"LT", "<"},
                                         {"GTE", ">="},  {"LTE", "<="}};
  OdsOutput *out = of->out;
  XmlReader *xml = out->xml;
  static const char style_start[] = "GNM_VALIDATION_STYLE_";
  static const char type_start[] = "GNM_VALIDATION_TYPE_";
  static const char sign_start[] = "GNM_VALIDATION_OP_";
  const char *words[3], *names[3] = {"Style", "Type", "Operator"};
  const char *starts[3] = {style_start, type_start, sign_start};
  for (int at = 0; at < 3; at++) {
    const char *text = xml_get(xml, XML_NONE, names[at]);
    size_t skip = strlen(starts[at]);
    text = text && !strncmp(text, starts[at], skip) ? text + skip : "";
    text = workbook_text(out->book, text, strlen(text));
    words[at] = text ? text : "";
  }
  const char *title = xml_get(xml, XML_NONE, "Title");
  const char *message = xml_get(xml, XML_NONE, "Message");
  title = title ? workbook_text(out->book, title, strlen(title)) : NULL;
  message = message ? workbook_text(out->book, message, strlen(message)) : NULL;
  put_flag(attributes, "table:allow-empty-cell",
           xml_true(xml_get(xml, XML_NONE, "AllowBlank"), false));
  xml_put_attribute(attributes, "table:display-list",
                    xml_true(xml_get(xml, XML_NONE, "UseDropdown"), false) ? "unsorted"
                                                                           : "none");
  XmlText formulas[2] = {nothing, nothing}, condition = nothing, plain = nothing;
  int depth = xml->depth, count = 0;
  while (xml_child(xml, depth)) {
    count += read_expressions(out, entry, formulas, count ? NULL : &plain);
  }
  const char *first = formulas[0].text ? formulas[0].text : "";
  const char *second = formulas[1].text ? formulas[1].text : "";
  if (count && !strcmp(words[1], "IN_LIST")) {
    const char *text = plain.text + (plain.text[0] == '=');
    xml_put(&condition, "of:cell-content-is-in-list(");
    if (!put_list(&condition, text, strlen(text))) {
      xml_put(&condition, first);
    }
    xml_put(&condition, ")");
  } else if (count && !strcmp(words[1], "CUSTOM")) {
    xml_put(&condition, "of:is-true-formula(");
    xml_put(&condition, first);
    xml_put(&condition, ")");
  }
  for (size_t at = 0; at < sizeof types / sizeof *types; at++) {
    if (strcmp(words[1], types[at][0]) != 0 || !count) {
      continue;
    }
    bool inside = !strcmp(words[2], "BETWEEN");
    xml_put(&condition, "of:");
    xml_put(&condition, types[at][1]);
    if (inside || !strcmp(words[2], "NOT_BETWEEN")) {
      xml_put(&condition, inside ? "-is-between(" : "-is-not-between(");
      xml_put(&condition, first);
      xml_put(&condition, ",");
      xml_put(&condition, second);
      xml_put(&condition, ")");
      condition.length = count == 2 ? condition.length : 0;
      continue;
    }
    size_t sign = 0;
    while (sign < 5 && strcmp(words[2], signs[sign][0]) != 0) {
      sign++;
    }
    xml_put(&condition, "()");
    xml_put(&condition, signs[sign][1]);
    xml_put(&condition, first);
  }
  if (condition.length) {
    xml_put_attribute(attributes, "table:condition", condition.text);
  }
  put_message(messages, "error-message",
              !strcmp(words[0], "WARNING") ? "warning"
              : !strcmp(words[0], "INFO")  ? "information"
                                           : "stop",
              title, message, strcmp(words[0], "NONE") != 0);
  end_text(attributes, &formulas[0]);
  end_text(attributes, &formulas[1]);
  end_text(attributes, &condition);
  end_text(attributes, &plain);
}

/* Takes the rules of a look apart. MAPS gets its conditions. */
static void read_rules(SheetOutput *of, Entry *entry, XmlText *maps) {
  OdsOutput *out = of->out;
  XmlReader *xml = out->xml;
  XmlText attributes = nothing, help = nothing, messages = nothing;
  gnumeric_open(xml, &out->store, entry->look->rules);
  while (xml_child(xml, 1)) {
    if (xml_is(xml, GNUMERIC, "HyperLink")) {
      const char *type = xml_get(xml, XML_NONE, "type");
      const char *target = xml_get(xml, XML_NONE, "target");
      const char *tip = xml_get(xml, XML_NONE, "tip");
      XmlText link = nothing;
      xml_put(&link, type && !strcmp(type, "GnmHLinkCurWB") ? "#" : "");
      xml_put(&link, target ? target : "");
      entry->link = target && !link.failed
                        ? workbook_text(out->book, link.text, link.length)
                        : NULL;
      entry->tip = tip ? workbook_text(out->book, tip, strlen(tip)) : NULL;
      xml_free(&link);
    } else if (xml_is(xml, GNUMERIC, "Validation") && !attributes.length) {
      put_check(of, entry, &attributes, &messages);
    } else if (xml_is(xml, GNUMERIC, "InputMessage") && !help.length) {
      put_message(&help, "help-message", NULL, xml_get(xml, XML_NONE, "Title"),
                  xml_get(xml, XML_NONE, "Message"), true);
    } else if (xml_is(xml, GNUMERIC, "Condition")) {
      put_condition(of, entry, maps);
    }
  }
  xml_finish(xml);
  if (attributes.length || help.length) {
    XmlText check = nothing;
    if (attributes.length && strstr(attributes.text, "table:condition")) {
      put_base(&attributes, "table:base-cell-address", of->sheet->name, entry->top,
               entry->left);
    }
    xml_put(&check, attributes.text ? attributes.text : "");
    xml_put(&check, ">");
    xml_put(&check, help.text ? help.text : "");
    xml_put(&check, messages.text ? messages.text : "");
    const char *kept =
        check.failed ? NULL : workbook_text(out->book, check.text, check.length);
    int32_t *number = kept ? ods_number(out->book, &out->known_checks, kept) : NULL;
    if (number && !*number) {
      char name[24];
      *number = ++out->check_count;
      snprintf(name, sizeof name, "Check%d", (int)*number);
      xml_put(&out->checks, "<table:content-validation");
      xml_put_attribute(&out->checks, "table:name", name);
      xml_put_bytes(&out->checks, check.text, check.length);
      xml_put(&out->checks, "</table:content-validation>\n");
    }
    entry->check = number ? *number : 0;
    end_text(maps, &check);
  }
  end_text(maps, &attributes);
  end_text(maps, &help);
  end_text(maps, &messages);
}

static void meet_look(void *state, const WorkbookArea *area, const WorkbookLook *look) {
  SheetOutput *of = state;
  int32_t *number = ods_number(of->out->book, &of->known, look);
  if (number && !*number) {
    void *items = of->entries;
    Entry entry = {.look = look, .top = area->top, .left = area->left};
    if (!workbook_grow(of->out->book, &items, &of->room, of->count, sizeof entry)) {
      return;
    }
    of->entries = items;
    of->entries[of->count++] = entry;
    *number = of->count;
  } else if (number) {
    Entry *entry = &of->entries[*number - 1];
    entry->top = area->top < entry->top ? area->top : entry->top;
    entry->left = area->left < entry->left ? area->left : entry->left;
  }
}

static const Entry *entry_of(SheetOutput *of, const WorkbookLook *look) {
  static const Entry plain = {.ready = true};
  OdsOutput *out = of->out;
  /* A cell without a look has the plain one, which may not be that of most cells. */
  look = look ? look : &out->book->plain;
  int32_t *number = ods_number(out->book, &of->known, look);
  if (number && !*number) {
    const WorkbookArea first = {0, 0, 0, 0};
    meet_look(of, &first, look);
    number = ods_number(out->book, &of->known, look);
  }
  if (!number || !*number) {
    return &plain;
  }
  Entry *entry = &of->entries[*number - 1];
  if (entry->ready) {
    return entry;
  }
  XmlText attributes = nothing, elements = nothing, maps = nothing;
  WorkbookLook own = *look;
  /* Gnumeric doesn't know the font of the default style. */
  unsigned changes = ods_changes(look, &out->plain) | CHANGE_FONT | CHANGE_SIZE;
  entry->ready = true;
  if (look->rules) {
    read_rules(of, entry, &maps);
  }
  if (entry->link && !look->has_ink) {
    /* Links without a color of their own turn blue. */
    own.ink = 0xff;
    changes |= CHANGE_INK;
  }
  xml_put(&attributes, " style:parent-style-name=\"Default\"");
  if (changes & CHANGE_FORMAT) {
    ods_put_format(&attributes, &out->own, ods_new_format(&out->own, look->format));
  }
  ods_put_look(&elements, &own, changes);
  xml_put(&elements, maps.text ? maps.text : "");
  entry->style = ods_new_style(&out->own, ODS_CELLS, attributes.text,
                               elements.text ? elements.text : "");
  end_text(&of->body, &attributes);
  end_text(&of->body, &elements);
  end_text(&of->body, &maps);
  return entry;
}

/* ---------------------------------------------------------------------- the cells */

/* 19.385: what a number stands for. Dates are written as such when that keeps every
 * digit. */
static void put_number(const Workbook *book, XmlText *out, double number,
                       const char *format) {
  FormulaFormatKind kind = formula_format_kind(format, strlen(format));
  char text[64];
  if (kind == FORMULA_FORMAT_DATE) {
    double serial;
    double seconds = floor(fabs(number) * 86400 + 0.5);
    bool day = strpbrk(format, "yYdD") != NULL;
    if (day && number >= 61 && number < 2900000) {
      Arena *arena = &((Workbook *)book)->arena;
      FormulaMark mark = formula_mark(arena);
      const Value value = number_value(number);
      bool whole = floor(number) == number;
      const char *code = whole ? "yyyy-mm-dd" : "yyyy-mm-dd\"T\"hh:mm:ss";
      Value shown =
          formula_format(arena, &value, code, strlen(code), book->from_1904, NULL);
      bool good = shown.kind == FORMULA_TEXT && shown.length < sizeof text;
      if (good) {
        memcpy(text, shown.as.text, shown.length);
        text[shown.length] = 0;
      }
      formula_release(arena, mark);
      if (good && ods_read_date(text, book->from_1904, &serial) && serial == number) {
        xml_put(out, " office:value-type=\"date\"");
        xml_put_attribute(out, "office:date-value", text);
        return;
      }
    } else if (!day && seconds < 1e9) {
      int whole = (int)seconds;
      snprintf(text, sizeof text, "%sPT%02dH%02dM%02dS", number < 0 ? "-" : "",
               whole / 3600, whole / 60 % 60, whole % 60);
      if (ods_read_duration(text) == number) {
        xml_put(out, " office:value-type=\"time\"");
        xml_put_attribute(out, "office:time-value", text);
        return;
      }
    }
  }
  xml_put(out, kind == FORMULA_FORMAT_PERCENT ? " office:value-type=\"percentage\""
                                              : " office:value-type=\"float\"");
  xml_put_number(out, "office:value", number);
}

/* The attributes and paragraphs of a value. */
static void put_value(SheetOutput *of, XmlText *attributes, XmlText *content,
                      const Cell *cell, int32_t row, int32_t column,
                      const Entry *entry) {
  Workbook *book = of->out->book;
  Value value = workbook_value(book, of->index, row, column);
  OdsText text = {"", 0, NULL, entry->link, entry->tip};
  const WorkbookLook *look = entry->look ? entry->look : &book->plain;
  if (value.kind == FORMULA_NUMBER) {
    put_number(book, attributes, value.as.number, look->format);
  } else if (value.kind == FORMULA_LOGICAL) {
    xml_put(attributes, " office:value-type=\"boolean\"");
    put_flag(attributes, "office:boolean-value", value.as.logical);
  } else if (value.kind == FORMULA_ERROR) {
    const char *name = formula_error_text(value.error);
    if (!cell->formula) {
      xml_put(attributes, " table:formula=\"of:=");
      xml_put(attributes, name);
      xml_put(attributes, "\"");
    }
    xml_put(attributes, " office:value-type=\"string\" office:string-value=\"\" "
                        "calcext:value-type=\"error\"");
    text.text = name;
    text.length = strlen(name);
  } else if (value.kind == FORMULA_TEXT) {
    xml_put(attributes, " office:value-type=\"string\"");
    text.text = value.as.text;
    text.length = value.length;
    text.marks = cell->formula ? NULL : cell->marks;
    if (cell->formula) {
      XmlText copy = nothing;
      xml_put_bytes(&copy, value.as.text, value.length);
      xml_put_attribute(attributes, "office:string-value", copy.text ? copy.text : "");
      end_text(attributes, &copy);
    }
  } else {
    return;
  }
  if (value.kind == FORMULA_NUMBER || value.kind == FORMULA_LOGICAL) {
    text.text = workbook_cell_display(book, of->index, row, column, &text.length);
  }
  ods_put_text(book, content, &text, &of->out->own);
}

static void put_formula(Workbook *book, XmlText *out, const Cell *cell, int32_t row,
                        int32_t column) {
  FormulaMark mark = formula_mark(&book->arena);
  FormulaText text;
  XmlText formula = nothing;
  memset(&text, 0, sizeof text);
  text.arena = &book->arena;
  workbook_formula_text(cell, row, column, &text);
  xml_put(&formula, "of:=");
  ods_write_formula(&formula, text.text, text.length);
  xml_put_attribute(out, "table:formula", formula.text ? formula.text : "");
  out->failed = out->failed || text.failed;
  end_text(out, &formula);
  formula_release(&book->arena, mark);
  if (cell->part) {
    xml_put_integer(out, "table:number-matrix-columns-spanned", cell->part->columns);
    xml_put_integer(out, "table:number-matrix-rows-spanned", cell->part->rows);
  }
}

/* COUNT cells from a place on that are the same. MERGE starts here. */
static void put_cells(SheetOutput *of, const Cell *cell, const WorkbookLook *look,
                      int32_t row, int32_t rows, int32_t column, int32_t count,
                      bool covered, const WorkbookArea *merge) {
  XmlText *out = &of->body;
  XmlText attributes = nothing, content = nothing;
  if (cell && !cell->formula && cell->marks && cell->value.kind == FORMULA_NUMBER) {
    /* The format of the number itself. */
    WorkbookLook own = look ? *look : of->out->book->plain;
    own.format = workbook_shown_format(cell, own.format);
    look = workbook_keep_look(of->out->book, &own);
  }
  const Entry *entry = entry_of(of, look);
  const OdsPieces *pieces = &of->pieces;
  if (entry->style) {
    ods_put_style(&attributes, "table:style-name", &of->out->own, ODS_CELLS,
                  entry->style);
  } else {
    xml_put(&attributes, " table:style-name=\"Default\"");
  }
  if (entry->check) {
    char name[24];
    snprintf(name, sizeof name, "Check%d", (int)entry->check);
    xml_put_attribute(&attributes, "table:content-validation-name", name);
  }
  if (merge) {
    xml_put_integer(&attributes, "table:number-columns-spanned",
                    merge->right - merge->left + 1);
    xml_put_integer(&attributes, "table:number-rows-spanned",
                    merge->bottom - merge->top + 1);
  }
  while (of->piece < pieces->count && pieces->items[of->piece].row == row &&
         pieces->items[of->piece].column == column) {
    const OdsPiece *piece = &pieces->items[of->piece++];
    xml_put_bytes(&content, pieces->text.text + piece->start,
                  piece->end - piece->start);
  }
  if (cell) {
    if (cell->formula && (!cell->part || (!cell->part->row && !cell->part->column))) {
      put_formula(of->out->book, &attributes, cell, row, column);
    }
    put_value(of, &attributes, &content, cell, row, column, entry);
  } else if (entry->link && (int64_t)rows * count <= 1000) {
    /* Without a text there is no other place for a link. */
    const OdsText text = {"", 0, NULL, entry->link, entry->tip};
    ods_put_text(of->out->book, &content, &text, NULL);
  }
  if (count > 1) {
    xml_put_integer(&attributes, "table:number-columns-repeated", count);
  }
  const char *element = covered ? "table:covered-table-cell" : "table:table-cell";
  xml_put(out, "<");
  xml_put(out, element);
  xml_put(out, attributes.text);
  if (content.length) {
    xml_put(out, ">");
    xml_put_bytes(out, content.text, content.length);
    xml_put(out, "</");
    xml_put(out, element);
    xml_put(out, ">");
  } else {
    xml_put(out, "/>");
  }
  end_text(out, &attributes);
  end_text(out, &content);
}

/* ----------------------------------------------------------------- rows and columns */

static int compare_rows(const void *left, const void *right) {
  int32_t a = *(const int32_t *)left, b = *(const int32_t *)right;
  return (a > b) - (a < b);
}

static void add_number(Workbook *book, int32_t **numbers, int32_t *count, int32_t *room,
                       int64_t number) {
  void *items = *numbers;
  if (number >= 0 && number < WORKBOOK_ROWS &&
      workbook_grow(book, &items, room, *count, sizeof **numbers)) {
    *numbers = items;
    (*numbers)[(*count)++] = (int32_t)number;
  }
}

static void add_cut(SheetOutput *of, int64_t row) {
  add_number(of->out->book, &of->cuts, &of->cut_count, &of->cut_room, row);
}

static bool breaks_at(const Paging *paging, bool rows, int32_t at) {
  for (int32_t i = 0; i < paging->break_count[rows]; i++) {
    if (paging->breaks[rows][i] == at) {
      return true;
    }
  }
  return false;
}

/* Leaves and enters the groups and titles that lie between two rows or columns. */
static void put_lane(XmlText *out, Lane *lane, int32_t at, uint8_t level, bool titles) {
  const char *group = lane->rows ? "table:table-row-group" : "table:table-column-group";
  const char *header =
      lane->rows ? "table:table-header-rows" : "table:table-header-columns";
  if (lane->titles && (!titles || level != lane->level)) {
    xml_put(out, "</");
    xml_put(out, header);
    xml_put(out, ">");
    lane->titles = false;
  }
  for (; lane->level > level; lane->level--) {
    xml_put(out, "</");
    xml_put(out, group);
    xml_put(out, ">");
  }
  while (lane->level < level) {
    lane->level++;
    /* The row behind the group, or the one before it, says whether it is closed. */
    int32_t end = at;
    const Size *size = workbook_size_at(lane->sizes, at);
    bool hidden = size && size->hidden;
    while (size && size->level >= lane->level && end < lane->limit) {
      end = size->last + 1;
      size = end < lane->limit ? workbook_size_at(lane->sizes, end) : NULL;
    }
    const Size *before = at ? workbook_size_at(lane->sizes, at - 1) : NULL;
    bool closed =
        hidden && ((size && size->collapsed) || (before && before->collapsed));
    xml_put(out, "<");
    xml_put(out, group);
    xml_put(out, closed ? " table:display=\"false\">" : ">");
  }
  if (titles && !lane->titles) {
    xml_put(out, "<");
    xml_put(out, header);
    xml_put(out, ">");
    lane->titles = true;
  }
}

/* The style of rows or columns with this size. */
static void put_size_style(OdsOutput *out, XmlText *to, const Lane *lane,
                           const Size *size, bool breaks) {
  XmlText elements = nothing;
  double points = size && size->points > 0 ? size->points : lane->usual;
  xml_put(&elements, lane->rows ? "<style:table-row-properties"
                                : "<style:table-column-properties");
  ods_put_length(&elements, lane->rows ? "style:row-height" : "style:column-width",
                 points);
  if (lane->rows || (size && size->points > 0)) {
    put_flag(&elements,
             lane->rows ? "style:use-optimal-row-height"
                        : "style:use-optimal-column-width",
             !size || !size->fixed);
  }
  xml_put(&elements,
          breaks ? " fo:break-before=\"page\"/>" : " fo:break-before=\"auto\"/>");
  OdsFamily family = lane->rows ? ODS_ROWS : ODS_COLUMNS;
  int32_t number =
      elements.failed ? 0 : ods_new_style(&out->own, family, "", elements.text);
  ods_put_style(to, "table:style-name", &out->own, family, number);
  end_text(to, &elements);
}

/* The next place where sizes change. */
static int32_t size_end(const Sizes *sizes, int32_t at, int32_t limit) {
  const Size *size = workbook_size_at(sizes, at);
  if (size) {
    return size->last + 1 < limit ? size->last + 1 : limit;
  }
  for (int32_t i = 0; sizes && i < sizes->count; i++) {
    if (sizes->items[i].first > at) {
      return sizes->items[i].first < limit ? sizes->items[i].first : limit;
    }
  }
  return limit;
}

static void write_columns(SheetOutput *of) {
  const Sheet *sheet = of->sheet;
  XmlText *out = &of->body;
  const Paging *paging = &of->paging;
  const Looks *looks = sheet->looks;
  const Line *line = looks && looks->count ? looks->bands[looks->count - 1].line : NULL;
  Lane lane = {.limit = WORKBOOK_COLUMNS,
               .sizes = sheet->columns,
               .usual = sheet->column_size > 0 ? sheet->column_size
                                               : WORKBOOK_COLUMN_POINTS};
  for (int32_t at = 0, run = 0; at < WORKBOOK_COLUMNS;) {
    const Size *size = workbook_size_at(sheet->columns, at);
    int32_t end = size_end(sheet->columns, at, WORKBOOK_COLUMNS);
    bool titles = paging->has_columns && at >= paging->columns.left &&
                  at <= paging->columns.right;
    bool breaks = breaks_at(paging, false, at);
    while (line && run < line->count && line->runs[run].last < at) {
      run++;
    }
    const WorkbookLook *look = NULL;
    if (line && run < line->count) {
      look = line->runs[run].look;
      end = line->runs[run].last + 1 < end ? line->runs[run].last + 1 : end;
    }
    if (paging->has_columns) {
      const int32_t edges[2] = {paging->columns.left, paging->columns.right + 1};
      for (int i = 0; i < 2; i++) {
        end = edges[i] > at && edges[i] < end ? edges[i] : end;
      }
    }
    for (int32_t i = 0; i < paging->break_count[0]; i++) {
      int32_t edge = paging->breaks[0][i];
      end = edge > at && edge < end ? edge : end;
    }
    end = breaks ? at + 1 : end;
    put_lane(out, &lane, at, size ? size->level : 0, titles);
    const Entry *entry = entry_of(of, look);
    xml_put(out, "<table:table-column");
    put_size_style(of->out, out, &lane, size, breaks);
    if (size && size->hidden) {
      xml_put(out, " table:visibility=\"collapse\"");
    }
    if (entry->style) {
      ods_put_style(out, "table:default-cell-style-name", &of->out->own, ODS_CELLS,
                    entry->style);
    } else {
      xml_put(out, " table:default-cell-style-name=\"Default\"");
    }
    if (end - at > 1) {
      xml_put_integer(out, "table:number-columns-repeated", end - at);
    }
    xml_put(out, "/>");
    at = end;
  }
  put_lane(out, &lane, WORKBOOK_COLUMNS, 0, false);
  xml_put(out, "\n");
}

/* Joined areas around the current rows, by column. */
typedef struct {
  const WorkbookArea **items;
  int32_t count, room, next;
} Around;

static void move_around(Workbook *book, const Merges *merges, Around *around,
                        int32_t row) {
  int32_t kept = 0;
  for (int32_t at = 0; at < around->count; at++) {
    if (around->items[at]->bottom >= row) {
      around->items[kept++] = around->items[at];
    }
  }
  around->count = kept;
  while (merges && around->next < merges->count &&
         workbook_merge_at(merges, around->next)->top <= row) {
    const WorkbookArea *area = workbook_merge_at(merges, around->next++);
    void *items = (void *)around->items;
    if (area->bottom < row ||
        !workbook_grow(book, &items, &around->room, around->count, sizeof area)) {
      continue;
    }
    around->items = items;
    int32_t at = around->count++;
    for (; at && around->items[at - 1]->left > area->left; at--) {
      around->items[at] = around->items[at - 1];
    }
    around->items[at] = area;
  }
}

/* The cells of the rows from ROW to END, which have at most one row of contents. */
static void write_row(SheetOutput *of, const Line *line, const Around *around,
                      Cursor *cursor, Cell **cell, int32_t row, int32_t end) {
  const OdsPieces *pieces = &of->pieces;
  int32_t run = 0, merge = 0;
  for (int32_t at = 0; at < WORKBOOK_COLUMNS && !of->body.failed;) {
    int32_t next = WORKBOOK_COLUMNS;
    const WorkbookLook *look = NULL;
    const WorkbookArea *area = NULL, *starts = NULL;
    bool here = *cell && cursor->row == row && cursor->column == at, covered = false;
    while (line && run < line->count && line->runs[run].last < at) {
      run++;
    }
    if (line && run < line->count) {
      look = line->runs[run].look;
      next = line->runs[run].last + 1;
    }
    if (*cell && cursor->row == row && !here) {
      next = cursor->column < next ? cursor->column : next;
    }
    while (merge < around->count && around->items[merge]->right < at) {
      merge++;
    }
    area = merge < around->count ? around->items[merge] : NULL;
    if (area && area->left > at) {
      next = area->left < next ? area->left : next;
    } else if (area) {
      covered = area->top != row || area->left != at;
      starts = covered ? NULL : area;
      next = area->right + 1 < next ? area->right + 1 : next;
    }
    if (of->piece < pieces->count && pieces->items[of->piece].row == row) {
      int32_t place = pieces->items[of->piece].column;
      next = place == at ? at + 1 : place < next ? place : next;
    }
    next = here || starts ? at + 1 : next;
    put_cells(of, here ? *cell : NULL, look, row, end - row, at, next - at, covered,
              starts);
    if (here) {
      *cell = workbook_next(cursor);
    }
    at = next;
  }
}

static void write_rows(SheetOutput *of) {
  const Sheet *sheet = of->sheet;
  Workbook *book = of->out->book;
  XmlText *out = &of->body;
  const Paging *paging = &of->paging;
  int32_t rows = file_rows(book, of->index), cut = 0, band = 0;
  Around around = {NULL, 0, 0, 0};
  Lane lane = {.rows = true,
               .limit = rows,
               .sizes = sheet->rows,
               .usual = sheet->row_size > 0 ? sheet->row_size : WORKBOOK_ROW_POINTS};
  for (int32_t at = 0; sheet->looks && at < sheet->looks->count; at++) {
    add_cut(of, (int64_t)sheet->looks->bands[at].last + 1);
  }
  for (int32_t at = 0; sheet->rows && at < sheet->rows->count; at++) {
    add_cut(of, sheet->rows->items[at].first);
    add_cut(of, (int64_t)sheet->rows->items[at].last + 1);
  }
  for (int32_t at = 0; sheet->merges && at < sheet->merges->count; at++) {
    const WorkbookArea *area = workbook_merge_at(sheet->merges, at);
    add_cut(of, area->top);
    add_cut(of, (int64_t)area->top + 1);
    add_cut(of, (int64_t)area->bottom + 1);
  }
  for (int32_t at = 0; at < of->pieces.count; at++) {
    add_cut(of, of->pieces.items[at].row);
    add_cut(of, (int64_t)of->pieces.items[at].row + 1);
  }
  for (int32_t at = 0; at < paging->break_count[1]; at++) {
    add_cut(of, paging->breaks[1][at]);
    add_cut(of, (int64_t)paging->breaks[1][at] + 1);
  }
  if (paging->has_rows) {
    add_cut(of, paging->rows.top);
    add_cut(of, (int64_t)paging->rows.bottom + 1);
  }
  add_cut(of, rows);
  if (of->cuts) {
    qsort(of->cuts, (size_t)of->cut_count, sizeof *of->cuts, compare_rows);
  }
  Cursor cursor = workbook_cursor(&sheet->cells, NULL);
  Cell *cell = workbook_next(&cursor);
  for (int32_t row = 0; row < rows && !out->failed && !book->failed;) {
    while (cut < of->cut_count && of->cuts[cut] <= row) {
      cut++;
    }
    int32_t end = cut < of->cut_count && of->cuts[cut] < rows ? of->cuts[cut] : rows;
    if (cell && cursor.row < end) {
      end = cursor.row == row ? row + 1 : cursor.row;
    }
    while (sheet->looks && band < sheet->looks->count &&
           sheet->looks->bands[band].last < row) {
      band++;
    }
    const Line *line = sheet->looks && band < sheet->looks->count
                           ? sheet->looks->bands[band].line
                           : NULL;
    const Size *size = workbook_size_at(sheet->rows, row);
    move_around(book, sheet->merges, &around, row);
    put_lane(out, &lane, row, size ? size->level : 0,
             paging->has_rows && row >= paging->rows.top && row <= paging->rows.bottom);
    xml_put(out, "<table:table-row");
    put_size_style(of->out, out, &lane, size, breaks_at(paging, true, row));
    if (size && size->hidden) {
      xml_put(out, " table:visibility=\"collapse\"");
    }
    if (end - row > 1) {
      xml_put_integer(out, "table:number-rows-repeated", end - row);
    }
    xml_put(out, ">");
    write_row(of, line, &around, &cursor, &cell, row, end);
    xml_put(out, "</table:table-row>\n");
    row = end;
  }
  put_lane(out, &lane, rows, 0, false);
  free((void *)around.items);
}

/* ---------------------------------------------------------------------- the sheets */

static void read_paging(SheetOutput *of, Printing *printing) {
  OdsOutput *out = of->out;
  XmlReader *xml = out->xml;
  Paging *paging = &of->paging;
  printing_start(printing);
  if (of->sheet->before) {
    gnumeric_open(xml, &out->store, of->sheet->before);
    while (xml_child(xml, 1)) {
      if (xml_is(xml, GNUMERIC, "PrintInformation")) {
        gnumeric_read_printing(out->book, xml, printing);
      }
    }
    xml_finish(xml);
  }
  if (printing->breaks.length) {
    gnumeric_open(xml, &out->store, printing->breaks.text);
    while (xml_child(xml, 1)) {
      /* The places of breaks between rows lie on the vertical axis. */
      bool rows = xml_is(xml, GNUMERIC, "vPageBreaks");
      int depth = xml->depth;
      if (!rows && !xml_is(xml, GNUMERIC, "hPageBreaks")) {
        continue;
      }
      while (xml_child(xml, depth)) {
        add_number(out->book, &paging->breaks[rows], &paging->break_count[rows],
                   &paging->break_room[rows],
                   xml_integer(xml_get(xml, XML_NONE, "pos"), -1));
      }
    }
    xml_finish(xml);
  }
  const Names *names = out->book->names;
  for (int32_t at = 0; names && at < names->count; at++) {
    const Name *name = &names->items[at];
    const FormulaTree *tree = name->formula->tree->tree;
    XmlText areas = nothing;
    WorkbookArea area;
    if (name->sheet != of->sheet->id) {
      continue;
    }
    if (!strcmp(name->name, "Print_Area")) {
      ods_put_areas(&paging->ranges, tree->text, tree->length);
    } else if (!strcmp(name->name, "Print_Titles") &&
               ods_put_areas(&areas, tree->text, tree->length)) {
      const char *list = areas.text;
      while (ods_next_area(&list, &area, NULL)) {
        bool rows = area.left == 0 && area.right == WORKBOOK_COLUMNS - 1;
        paging->rows = rows ? area : paging->rows;
        paging->columns = rows ? paging->columns : area;
        paging->has_rows = paging->has_rows || rows;
        paging->has_columns = paging->has_columns || !rows;
      }
    }
    end_text(&of->body, &areas);
  }
}

/* The names of a sheet or, with -1, of the document. */
static void put_names(OdsOutput *out, XmlText *to, int32_t home) {
  const Workbook *book = out->book;
  bool open = false;
  for (int32_t at = 0; book->names && at < book->names->count; at++) {
    const Name *name = &book->names->items[at];
    const FormulaTree *tree = name->formula->tree->tree;
    if (name->sheet != home || (home >= 0 && (!strcmp(name->name, "Print_Area") ||
                                              !strcmp(name->name, "Print_Titles") ||
                                              !strcmp(name->name, "Sheet_Title")))) {
      continue;
    }
    const char *sheet = book->sheets[0]->name;
    for (int32_t i = 0; i < book->sheet_count; i++) {
      sheet = book->sheets[i]->id == home ? book->sheets[i]->name : sheet;
    }
    XmlText value = nothing;
    bool area =
        ods_put_areas(&value, tree->text, tree->length) && !strchr(value.text, ' ');
    xml_put(to, open ? "" : "<table:named-expressions>");
    xml_put(to, area ? "<table:named-range" : "<table:named-expression");
    xml_put_attribute(to, "table:name", name->name);
    put_base(to, "table:base-cell-address", sheet, name->formula->row,
             name->formula->column);
    if (area) {
      xml_put_attribute(to, "table:cell-range-address", value.text);
    } else {
      value.length = 0;
      xml_put(&value, "of:=");
      ods_write_formula(&value, tree->text, tree->length);
      xml_put_attribute(to, "table:expression", value.text ? value.text : "");
    }
    xml_put(to, "/>");
    open = true;
    end_text(to, &value);
  }
  xml_put(to, open ? "</table:named-expressions>\n" : "");
}

/* Reads the attributes of <gnm:Sheet> that nobody else does. */
static void open_attributes(OdsOutput *out, const Sheet *sheet) {
  XmlText element = nothing;
  xml_put(&element, "<gnm:Sheet");
  xml_put(&element, sheet->attributes ? sheet->attributes : "");
  xml_put(&element, "/>");
  gnumeric_open(out->xml, &out->store, element.text ? element.text : "");
  xml_child(out->xml, 1);
  xml_free(&element);
}

static bool sheet_flag(const OdsOutput *out, const char *name, bool otherwise) {
  return xml_true(xml_get(out->xml, XML_NONE, name), otherwise);
}

static void write_sheet(OdsOutput *out, XmlText *to, XmlText *layouts, XmlText *pages,
                        int32_t index) {
  SheetOutput *of = workbook_obtain(out->book, sizeof *of);
  Printing printing;
  XmlText attributes = nothing, elements = nothing;
  char page[24];
  if (!of) {
    return;
  }
  of->out = out;
  of->index = index;
  const Sheet *sheet = of->sheet = out->book->sheets[index];
  look_regions(out->book, sheet->looks, file_rows(out->book, index), meet_look, of);
  read_paging(of, &printing);
  ods_put_page(layouts, pages, index + 1, sheet->name, &printing);
  xml_free(&printing.breaks);
  snprintf(page, sizeof page, "Page%d", (int)index + 1);
  xml_put_attribute(&attributes, "style:master-page-name", page);
  open_attributes(out, sheet);
  xml_put(&elements, "<style:table-properties");
  put_flag(&elements, "table:display", sheet->visible);
  xml_put_attribute(&elements, "style:writing-mode",
                    sheet_flag(out, "RTL_Layout", false) ? "rl-tb" : "lr-tb");
  if (sheet->tab_color) {
    ods_put_color(&elements, "table:tab-color", sheet->tab_color);
  }
  xml_put(&elements, "/>");
  int32_t style =
      attributes.failed || elements.failed
          ? 0
          : ods_new_style(&out->own, ODS_SHEETS, attributes.text, elements.text);
  xml_put(to, "<table:table");
  xml_put_attribute(to, "table:name", sheet->name);
  ods_put_style(to, "table:style-name", &out->own, ODS_SHEETS, style);
  if (sheet_flag(out, "Protected", false)) {
    put_flag(to, "table:protected", true);
  }
  xml_finish(out->xml);
  if (of->paging.ranges.length) {
    xml_put_attribute(to, "table:print-ranges", of->paging.ranges.text);
  }
  xml_put(to, ">\n");
  ods_write_objects(out, index, &of->pieces);
  xml_put(to, of->pieces.forms.text ? of->pieces.forms.text : "");
  xml_put(to, of->pieces.shapes.text ? of->pieces.shapes.text : "");
  write_columns(of);
  write_rows(of);
  put_names(out, &of->body, sheet->id);
  xml_put_bytes(to, of->body.text, of->body.length);
  put_visuals(to, sheet);
  put_pivots(to, sheet);
  put_tables(to, out->book, sheet);
  xml_put(to, "</table:table>\n");
  end_text(to, &of->body);
  end_text(to, &attributes);
  end_text(to, &elements);
  end_text(to, &of->paging.ranges);
  free(of->paging.breaks[0]);
  free(of->paging.breaks[1]);
  ods_free_pieces(&of->pieces);
  free(of->known.places);
  free(of->entries);
  free(of->cuts);
  free(of);
}

/* ----------------------------------------------------------------- the other parts */

static void put_item(XmlText *out, const char *name, const char *type,
                     const char *value) {
  xml_put(out, "<config:config-item");
  xml_put_attribute(out, "config:name", name);
  xml_put_attribute(out, "config:type", type);
  xml_put(out, ">");
  xml_put_text(out, value, strlen(value));
  xml_put(out, "</config:config-item>");
}

static void put_place(XmlText *out, const char *name, int64_t value) {
  char text[24];
  snprintf(text, sizeof text, "%d", (int)value);
  put_item(out, name, "int", text);
}

/* ODF 1.3 part 3, table:filter. Columns are ANDed, with a nested group
 * for a column containing two comparisons. */
/* ODF 1.3 part 3, table:filter-or. A blank is a separate alternative. */
static void put_choices(XmlText *out, XmlReader *xml) {
  int64_t index = xml_integer(xml_get(xml, XML_NONE, "Index"), -1);
  if (index < 0) return;
  int depth = xml->depth;
  xml_put(out, "<table:filter-or>");
  if (xml_true(xml_get(xml, XML_NONE, "blank"), false)) {
    xml_put(out, "<table:filter-condition");
    xml_put_integer(out, "table:field-number", index);
    xml_put_attribute(out, "table:operator", "empty");
    xml_put(out, "/>");
  }
  while (xml_child(xml, depth)) {
    const char *value = xml_get(xml, XML_NONE, "value");
    if (!xml_is(xml, FILTER_XML, "item") || !value) continue;
    bool numeric = xml_true(xml_get(xml, XML_NONE, "numeric"), false);
    xml_put(out, "<table:filter-condition");
    xml_put_integer(out, "table:field-number", index);
    xml_put_attribute(out, "table:operator", "=");
    xml_put_attribute(out, "table:data-type", numeric ? "number" : "text");
    xml_put_attribute(out, "table:value", value);
    xml_put(out, "/>");
  }
  xml_put(out, "</table:filter-or>");
}

static void put_filter_field(XmlText *out, XmlReader *xml) {
  int64_t index = xml_integer(xml_get(xml, XML_NONE, "Index"), -1);
  const char *type = xml_get(xml, XML_NONE, "Type");
  if (!type || index < 0) {
    return;
  }
  const char *op[2] = {NULL, NULL}, *value[2] = {"", NULL};
  bool numeric[2] = {false, false};
  bool both = xml_true(xml_get(xml, XML_NONE, "IsAnd"), false);
  if (!strcmp(type, "blanks")) {
    op[0] = "empty";
  } else if (!strcmp(type, "bucket")) {
    bool top = xml_true(xml_get(xml, XML_NONE, "top"), true);
    bool items = xml_true(xml_get(xml, XML_NONE, "items"), true);
    op[0] = top ? (items ? "top values" : "top percent")
                : (items ? "bottom values" : "bottom percent");
    value[0] = xml_get(xml, XML_NONE, "count");
    numeric[0] = true;
  } else if (!strcmp(type, "expr")) {
    for (int i = 0; i < 2; i++) {
      const char *code = xml_get(xml, XML_NONE, i ? "Op1" : "Op0");
      if (!code && i) {
        break;
      }
      for (int k = 0; code && k < 6; k++) {
        if (!strcmp(code, filter_ops[k][1])) {
          op[i] = filter_ops[k][2];
        }
      }
      value[i] = xml_get(xml, XML_NONE, i ? "ValueType1" : "ValueType0");
      numeric[i] = xml_integer(xml_get(xml, XML_NONE, i ? "Value1" : "Value0"), 60) == 40;
      if (!op[i] || !value[i]) {
        return;
      }
    }
  }
  if (!op[0] || !value[0]) {
    return;
  }
  if (op[1]) {
    xml_put(out, both ? "<table:filter-and>" : "<table:filter-or>");
  }
  for (int i = 0; i < 2 && op[i]; i++) {
    xml_put(out, "<table:filter-condition");
    xml_put_integer(out, "table:field-number", index);
    xml_put_attribute(out, "table:operator", op[i]);
    xml_put_attribute(out, "table:data-type", numeric[i] ? "number" : "text");
    xml_put_attribute(out, "table:value", value[i]);
    xml_put(out, "/>");
  }
  if (op[1]) {
    xml_put(out, both ? "</table:filter-and>" : "</table:filter-or>");
  }
}

/* How a sheet is shown, and the filters it has for the document. */
static void put_view(OdsOutput *out, XmlText *to, XmlText *filters, int32_t index) {
  static const struct {
    const char *item, *attribute;
    bool turned;
  } flags[] = {{"ShowGrid", "HideGrid", true},
               {"ShowZeroValues", "HideZero", true},
               {"HasColumnRowHeaders", "HideColHeader", true},
               {"IsOutlineSymbolsSet", "DisplayOutlines", false},
               {"ShowFormulas", "DisplayFormulas", false}};

  const Sheet *sheet = out->book->sheets[index];
  XmlReader *xml = out->xml;
  WorkbookArea top = {0, 0, 0, 0}, first = top, rest = top, area;
  int64_t row = 0, column = 0;
  int filter_number = 0;
  bool frozen = false;
  gnumeric_open(xml, &out->store, sheet->after ? sheet->after : "");
  while (xml_child(xml, 1)) {
    int depth = xml->depth;
    if (xml_is(xml, GNUMERIC, "SheetLayout")) {
      read_area(xml_get(xml, XML_NONE, "TopLeft"), &top);
      while (xml_child(xml, depth)) {
        if (xml_is(xml, GNUMERIC, "FreezePanes")) {
          frozen = read_area(xml_get(xml, XML_NONE, "FrozenTopLeft"), &first) &&
                   read_area(xml_get(xml, XML_NONE, "UnfrozenTopLeft"), &rest);
        }
      }
    } else if (xml_is(xml, GNUMERIC, "Selections")) {
      column = xml_integer(xml_get(xml, XML_NONE, "CursorCol"), 0);
      row = xml_integer(xml_get(xml, XML_NONE, "CursorRow"), 0);
    } else if (xml_is(xml, GNUMERIC, "Filters")) {
      while (xml_child(xml, depth)) {
        if (!read_area(xml_get(xml, XML_NONE, "Area"), &area)) {
          continue;
        }
        char name[40];
        XmlText target = nothing;
        const WorkbookArea last = {area.bottom, area.right, area.bottom, area.right};
        snprintf(name, sizeof name, "__Anonymous_Sheet_DB__%d_%d", (int)index, filter_number++);
        put_address(&target, sheet->name, area.top, area.left);
        xml_put(&target, ":.");
        put_area(&target, &last);
        xml_put(filters, "<table:database-range");
        xml_put_attribute(filters, "table:name", name);
        if (xml_true(xml_get(xml,FILTER_XML,"partial"),false))
          xml_put_attribute(filters,"zf:partial","1");
        xml_put_attribute(filters, "table:target-range-address", target.text);
        xml_put(filters, " table:display-filter-buttons=\"true\">");
        XmlText fields = nothing;
        int count = 0;
        while (xml_child(xml, depth + 1)) {
          if (xml_is(xml, FILTER_XML, "rule") || (xml_is(xml, FILTER_XML, "choices") &&
              xml_true(xml_get(xml, XML_NONE, "dates"), false))) {
            if (filter_extension(&fields, xml, area.right-area.left+1)) count++;
            else fields.failed = true;
          } else if (xml_is(xml, FILTER_XML, "choices")) {
            size_t start = fields.length;
            put_choices(&fields, xml);
            count += fields.length > start;
          } else if (xml_is(xml, GNUMERIC, "Field")) {
            size_t start = fields.length;
            put_filter_field(&fields, xml);
            count += fields.length > start;
          }
        }
        if (count) {
          xml_put(filters, "<table:filter>");
          if (count > 1) {
            xml_put(filters, "<table:filter-and>");
          }
          xml_put_bytes(filters, fields.text, fields.length);
          if (count > 1) {
            xml_put(filters, "</table:filter-and>");
          }
          xml_put(filters, "</table:filter>");
        }
        end_text(filters, &fields);
        xml_put(filters, "</table:database-range>");
        end_text(filters, &target);
      }
    }
  }
  xml_finish(xml);
  bool rows = frozen && rest.top > first.top,
       columns = frozen && rest.left > first.left;
  xml_put(to, "<config:config-item-map-entry");
  xml_put_attribute(to, "config:name", sheet->name);
  xml_put(to, ">");
  put_place(to, "CursorPositionX",
            column >= 0 && column < WORKBOOK_COLUMNS ? column : 0);
  put_place(to, "CursorPositionY", row >= 0 && row < WORKBOOK_ROWS ? row : 0);
  put_place(to, "HorizontalSplitMode", columns ? 2 : 0);
  put_place(to, "VerticalSplitMode", rows ? 2 : 0);
  put_place(to, "HorizontalSplitPosition", columns ? rest.left : 0);
  put_place(to, "VerticalSplitPosition", rows ? rest.top : 0);
  /* 0 is above and left of the split, 2 the part that everybody has. */
  put_place(to, "ActiveSplitRange", rows && columns ? 3 : columns ? 3 : 2);
  put_place(to, "PositionLeft", columns ? first.left : top.left);
  put_place(to, "PositionRight", columns ? top.left : 0);
  put_place(to, "PositionTop", rows ? first.top : 0);
  put_place(to, "PositionBottom", top.top);
  put_place(to, "ZoomType", 0);
  put_place(to, "ZoomValue",
            (int64_t)floor((sheet->zoom > 0 ? sheet->zoom : 1) * 100 + 0.5));
  open_attributes(out, sheet);
  for (size_t at = 0; at < sizeof flags / sizeof *flags; at++) {
    bool yes = sheet_flag(out, flags[at].attribute,
                          !strcmp(flags[at].attribute, "DisplayOutlines"));
    put_item(to, flags[at].item, "boolean", yes != flags[at].turned ? "true" : "false");
  }
  xml_finish(xml);
  xml_put(to, "</config:config-item-map-entry>\n");
}

static void write_settings(OdsOutput *out, XmlText *text, XmlText *filters) {
  Workbook *book = out->book;
  int64_t active = 0;
  gnumeric_open(out->xml, &out->store, book->after ? book->after : "");
  while (xml_child(out->xml, 1)) {
    if (xml_is(out->xml, GNUMERIC, "UIData")) {
      active = xml_integer(xml_get(out->xml, XML_NONE, "SelectedTab"), 0);
    }
  }
  xml_finish(out->xml);
  active = active >= 0 && active < book->sheet_count ? active : 0;
  xml_put(text,
          "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-settings");
  ods_put_spaces(text);
  xml_put(text, "><office:settings>"
                "<config:config-item-set config:name=\"ooo:view-settings\">"
                "<config:config-item-map-indexed config:name=\"Views\">"
                "<config:config-item-map-entry>");
  put_item(text, "ViewId", "string", "view1");
  xml_put(text, "<config:config-item-map-named config:name=\"Tables\">\n");
  for (int32_t at = 0; at < book->sheet_count; at++) {
    put_view(out, text, filters, at);
  }
  xml_put(text, "</config:config-item-map-named>");
  put_item(text, "ActiveTable", "string", book->sheets[active]->name);
  xml_put(text, "</config:config-item-map-entry></config:config-item-map-indexed>"
                "</config:config-item-set></office:settings>"
                "</office:document-settings>\n");
}

/* The author and dates that the document came with. */
static void write_meta(OdsOutput *out, XmlText *text) {
  XmlReader *xml = out->xml;
  xml_put(text, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-meta");
  ods_put_spaces(text);
  xml_put(text, "><office:meta><meta:generator>Ziran</meta:generator>");
  gnumeric_open(xml, &out->store, out->book->before ? out->book->before : "");
  while (xml_child(xml, 1)) {
    /* Files of different age have <office:meta> on different levels. */
    for (int level = 0; level < 2 && strcmp(xml->name, "meta") != 0; level++) {
      if (strcmp(xml->name, "document-meta") != 0 || !xml_child(xml, xml->depth)) {
        break;
      }
    }
    int depth = xml->depth;
    if (strcmp(xml->name, "meta") != 0) {
      continue;
    }
    while (xml_child(xml, depth)) {
      if (strcmp(xml->name, "generator") != 0 &&
          strcmp(xml->name, "editing-duration") != 0) {
        xml_copy(xml, text, NULL);
      }
    }
  }
  xml_finish(xml);
  xml_put(text, "</office:meta></office:document-meta>\n");
}

static void write_styles(OdsOutput *out, const XmlText *layouts, const XmlText *pages) {
  const WorkbookLook *plain = &out->plain;
  const unsigned all = ((ODS_BORDER << 4) - 1) & ~(unsigned)ODS_WRAP;
  XmlText text = nothing;
  xml_put(&text, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-styles");
  ods_put_spaces(&text);
  xml_put(&text, "><office:styles>\n");
  xml_put(&text, out->common.formats.text ? out->common.formats.text : "");
  xml_put(&text, "<draw:marker draw:name=\"Arrow\" svg:viewBox=\"0 0 20 30\" "
                 "svg:d=\"M10 0l-10 30h20z\"/>\n");
  /* LibreOffice puts all that "Default" says above the look of a cell when a condition
   * is met, so that one says nothing. */
  xml_put(&text, "<style:default-style style:family=\"table-cell\">");
  ods_put_look(&text, plain, all);
  xml_put(&text, "</style:default-style>\n<style:style style:name=\"Default\" "
                 "style:family=\"table-cell\"/>\n");
  xml_put(&text, out->common.styles.text ? out->common.styles.text : "");
  xml_put(&text, "</office:styles>\n<office:automatic-styles>");
  xml_put(&text, layouts->text ? layouts->text : "");
  xml_put(&text, "</office:automatic-styles>\n<office:master-styles>");
  xml_put(&text, pages->text ? pages->text : "");
  xml_put(&text, "</office:master-styles></office:document-styles>\n");
  text.failed = text.failed || layouts->failed || pages->failed ||
                out->common.formats.failed || out->common.styles.failed;
  add_xml(out, "styles.xml", &text);
}

static void put_calculation(const Workbook *book, XmlText *out) {
  /* Our functions look for whole cells and know the signs * and ?. */
  xml_put(out, "<table:calculation-settings table:case-sensitive=\"false\" "
               "table:search-criteria-must-apply-to-whole-cell=\"true\" "
               "table:use-regular-expressions=\"false\" table:use-wildcards=\"true\" "
               "table:automatic-find-labels=\"false\">");
  if (book->from_1904) {
    xml_put(out, "<table:null-date table:date-value=\"1904-01-01\"/>");
  }
  xml_put(out, "<table:iteration");
  xml_put_attribute(out, "table:status", book->iterate ? "enable" : "disable");
  xml_put_integer(out, "table:steps", book->iterations);
  xml_put_number(out, "table:maximum-difference", book->tolerance);
  xml_put(out, "/></table:calculation-settings>\n");
}

bool workbook_write_ods(Workbook *book, unsigned char **bytes, size_t *length) {
  static const char type[] = "application/vnd.oasis.opendocument.spreadsheet";
  OdsOutput *out = workbook_obtain(book, sizeof *out);
  XmlText sheets = nothing, layouts = nothing, pages = nothing, settings = nothing;
  XmlText filters = nothing, content = nothing, meta = nothing, manifest = nothing;
  book->failed = false;
  *bytes = NULL;
  if (!out || !(out->xml = workbook_obtain(book, sizeof *out->xml))) {
    free(out);
    return false;
  }
  out->book = out->own.book = out->common.book = book;
  out->common.common = true;
  /* The last cell of a sheet looks like all those that nobody touched. */
  const WorkbookLook *most =
      book->sheet_count
          ? workbook_look(book, 0, WORKBOOK_ROWS - 1, WORKBOOK_COLUMNS - 1)
          : &book->plain;
  out->plain = most->has_fill ? book->plain : *most;
  out->plain.rules = NULL;
  /* A default style has no room for a format, and LibreOffice ignores its wrap. */
  out->plain.format = book->plain.format;
  out->plain.wrap = false;
  /* 2.2.4 of part 2: this one tells what the file is. */
  ziran_zip_add(&out->zip, "mimetype", type, sizeof type - 1, 0);
  ods_find_pictures(out);
  for (int32_t at = 0; at < book->sheet_count && !book->failed; at++) {
    write_sheet(out, &sheets, &layouts, &pages, at);
  }
  write_settings(out, &settings, &filters);
  xml_put(&content,
          "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-content");
  ods_put_spaces(&content);
  xml_put(&content, "><office:automatic-styles>\n");
  xml_put(&content, out->own.formats.text ? out->own.formats.text : "");
  xml_put(&content, out->own.styles.text ? out->own.styles.text : "");
  xml_put(&content, "</office:automatic-styles>\n<office:body><office:spreadsheet>\n");
  put_calculation(book, &content);
  if (out->checks.length) {
    xml_put(&content, "<table:content-validations>\n");
    xml_put(&content, out->checks.text);
    xml_put(&content, "</table:content-validations>\n");
  }
  xml_put_bytes(&content, sheets.text, sheets.length);
  put_names(out, &content, -1);
  if (filters.length) {
    xml_put(&content, "<table:database-ranges>");
    xml_put(&content, filters.text);
    xml_put(&content, "</table:database-ranges>");
  }
  xml_put(&content, "</office:spreadsheet></office:body></office:document-content>\n");
  content.failed = content.failed || sheets.failed || filters.failed ||
                   out->own.formats.failed || out->own.styles.failed ||
                   out->checks.failed;
  add_xml(out, "content.xml", &content);
  write_styles(out, &layouts, &pages);
  add_xml(out, "settings.xml", &settings);
  write_meta(out, &meta);
  add_xml(out, "meta.xml", &meta);
  xml_put(&manifest,
          "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<manifest:manifest "
          "xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" "
          "manifest:version=\"1.3\">\n<manifest:file-entry manifest:full-path=\"/\" "
          "manifest:version=\"1.3\"");
  xml_put_attribute(&manifest, "manifest:media-type", type);
  xml_put(&manifest, "/>\n");
  xml_put(&manifest, out->manifest.text ? out->manifest.text : "");
  xml_put(&manifest, "</manifest:manifest>\n");
  out->zip.failed = out->zip.failed || manifest.failed || out->manifest.failed;
  if (!manifest.failed) {
    ziran_zip_add(&out->zip, "META-INF/manifest.xml", manifest.text, manifest.length,
                  6);
  }
  if (book->failed) {
    ziran_zip_abandon(&out->zip);
  } else {
    *bytes = ziran_zip_build(&out->zip, length);
  }
  xml_free(&sheets);
  xml_free(&layouts);
  xml_free(&pages);
  xml_free(&filters);
  xml_free(&manifest);
  xml_free(&out->manifest);
  xml_free(&out->store);
  xml_free(&out->checks);
  ods_free_styles(&out->own);
  ods_free_styles(&out->common);
  free(out->known_checks.places);
  free(out->pictures);
  free(out->xml);
  free(out);
  return *bytes != NULL;
}
