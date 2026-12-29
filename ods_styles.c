#include "ods.h"

#include <stdio.h>

/* Writes the looks, rich texts and pages of .ods files. */

int32_t *ods_number(Workbook *book, OdsNumbers *numbers, const void *key) {
  if (numbers->count * 2 >= numbers->room) {
    int32_t room = numbers->room ? numbers->room * 2 : 64;
    OdsPlace *places = workbook_obtain(book, (size_t)room * sizeof *places);
    if (!places) {
      return NULL;
    }
    for (int32_t at = 0; at < numbers->room; at++) {
      const OdsPlace *old = &numbers->places[at];
      uint32_t to = (uint32_t)((uintptr_t)old->key >> 3) * 2654435761u >> 7;
      while (old->key && places[to & (uint32_t)(room - 1)].key) {
        to++;
      }
      if (old->key) {
        places[to & (uint32_t)(room - 1)] = *old;
      }
    }
    free(numbers->places);
    numbers->places = places;
    numbers->room = room;
  }
  uint32_t mask = (uint32_t)numbers->room - 1;
  uint32_t at = (uint32_t)((uintptr_t)key >> 3) * 2654435761u >> 7;
  while (numbers->places[at & mask].key && numbers->places[at & mask].key != key) {
    at++;
  }
  OdsPlace *place = &numbers->places[at & mask];
  numbers->count += !place->key;
  place->key = key;
  return &place->number;
}

static const struct {
  const char *family, *own, *common;
} families[ODS_FAMILIES + 1] = {[ODS_CELLS] = {"table-cell", "ce", "Condition"},
                                [ODS_COLUMNS] = {"table-column", "co", "co"},
                                [ODS_ROWS] = {"table-row", "ro", "ro"},
                                [ODS_SHEETS] = {"table", "ta", "ta"},
                                [ODS_TEXTS] = {"text", "T", "T"},
                                [ODS_SHAPES] = {"graphic", "gr", "gr"},
                                [ODS_CHARTS] = {"chart", "ch", "ch"},
                                [ODS_FAMILIES] = {NULL, "N", "C"}};

static void style_name(const OdsNewStyles *styles, int family, int32_t number,
                       char name[24]) {
  snprintf(name, 24, "%s%d",
           styles->common ? families[family].common : families[family].own,
           (int)number);
}

int32_t ods_new_style(OdsNewStyles *styles, OdsFamily family, const char *attributes,
                      const char *elements) {
  XmlText text = {NULL, 0, 0, false};
  char name[24];
  int32_t number = 0;
  xml_put(&text, " style:family=\"");
  xml_put(&text, families[family].family);
  xml_put(&text, "\"");
  xml_put(&text, attributes);
  xml_put(&text, ">");
  xml_put(&text, elements);
  const char *kept =
      text.failed ? NULL : workbook_text(styles->book, text.text, text.length);
  int32_t *known = kept ? ods_number(styles->book, &styles->known, kept) : NULL;
  if (known && !*known) {
    *known = ++styles->counts[family];
    style_name(styles, family, *known, name);
    xml_put(&styles->styles, "<style:style");
    xml_put_attribute(&styles->styles, "style:name", name);
    xml_put_bytes(&styles->styles, text.text, text.length);
    xml_put(&styles->styles, "</style:style>\n");
  }
  number = known ? *known : 0;
  xml_free(&text);
  return number;
}

int32_t ods_new_format(OdsNewStyles *styles, const char *code) {
  char name[24];
  const char *kept = workbook_text(styles->book, code, strlen(code));
  int32_t *known = kept ? ods_number(styles->book, &styles->known, kept) : NULL;
  if (known && !*known) {
    *known = ++styles->counts[ODS_FAMILIES];
    style_name(styles, ODS_FAMILIES, *known, name);
    ods_write_format(&styles->formats, name, code);
    xml_put(&styles->formats, "\n");
  }
  return known ? *known : 0;
}

void ods_put_style(XmlText *out, const char *name, const OdsNewStyles *styles,
                   OdsFamily family, int32_t number) {
  char text[24];
  style_name(styles, (int)family, number, text);
  xml_put_attribute(out, name, text);
}

void ods_put_format(XmlText *out, const OdsNewStyles *styles, int32_t number) {
  ods_put_style(out, "style:data-style-name", styles, ODS_FAMILIES, number);
}

void ods_free_styles(OdsNewStyles *styles) {
  xml_free(&styles->formats);
  xml_free(&styles->styles);
  free(styles->known.places);
}

void ods_put_color(XmlText *out, const char *name, uint32_t color) {
  char text[8];
  snprintf(text, sizeof text, "#%06x", (unsigned)(color >> 8));
  xml_put_attribute(out, name, text);
}

void ods_put_length(XmlText *out, const char *name, double points) {
  char text[FORMULA_NUMBER_TEXT + 4];
  /* Beyond that there is only noise. */
  formula_number_text(floor(points * 100000 + 0.5) / 100000, text);
  strcat(text, "pt");
  xml_put_attribute(out, name, text);
}

static void put_yes(XmlText *out, const char *name, bool value) {
  xml_put_attribute(out, name, value ? "true" : "false");
}

/* 20.189: names with anything but letters stand in quotation marks. */
static void put_font(XmlText *out, const char *name, const char *font) {
  XmlText text = {NULL, 0, 0, false};
  bool plain = true;
  for (const char *at = font; *at; at++) {
    plain = plain && ((*at >= 'a' && *at <= 'z') || (*at >= 'A' && *at <= 'Z') ||
                      (*at & 0x80) || *at == '-');
  }
  xml_put(&text, plain ? "" : "'");
  xml_put(&text, font);
  xml_put(&text, plain ? "" : "'");
  xml_put_attribute(out, name, text.text ? text.text : "");
  out->failed = out->failed || text.failed;
  xml_free(&text);
}

unsigned ods_changes(const WorkbookLook *look, const WorkbookLook *plain) {
  unsigned changes = 0;
  changes |= strcmp(look->font, plain->font) ? CHANGE_FONT : 0;
  changes |= look->size != plain->size ? CHANGE_SIZE : 0;
  changes |= look->bold != plain->bold ? CHANGE_BOLD : 0;
  changes |= look->italic != plain->italic ? CHANGE_ITALIC : 0;
  changes |= look->underline != plain->underline ? CHANGE_UNDERLINE : 0;
  changes |= look->strike != plain->strike ? CHANGE_STRIKE : 0;
  changes |= look->script != plain->script ? CHANGE_SCRIPT : 0;
  changes |=
      look->has_ink != plain->has_ink || look->ink != plain->ink ? CHANGE_INK : 0;
  if (look->has_fill != plain->has_fill || look->pattern != plain->pattern ||
      look->fill != plain->fill || look->pattern_color != plain->pattern_color) {
    changes |= CHANGE_FILL;
  }
  for (int side = 0; side < WORKBOOK_BORDERS; side++) {
    if (look->borders[side].style != plain->borders[side].style ||
        (look->borders[side].style &&
         look->borders[side].color != plain->borders[side].color)) {
      changes |= CHANGE_BORDERS | (unsigned)ODS_BORDER << side;
    }
  }
  changes |= strcmp(look->format, plain->format) ? CHANGE_FORMAT : 0;
  changes |= look->wrap != plain->wrap ? ODS_WRAP : 0;
  changes |= look->shrink != plain->shrink ? ODS_SHRINK : 0;
  changes |= look->unlocked != plain->unlocked || look->hidden != plain->hidden
                 ? ODS_PROTECT
                 : 0;
  changes |= look->align != plain->align ? ODS_ALIGN : 0;
  changes |= look->vertical != plain->vertical ? ODS_VERTICAL : 0;
  changes |= look->indent != plain->indent ? ODS_INDENT : 0;
  changes |= look->rotation != plain->rotation ? ODS_ROTATION : 0;
  return changes;
}

/* The same words as in read_border of ods_looks.c. */
static void put_border(XmlText *out, const char *name, const char *exact,
                       const WorkbookBorder *border) {
  static const struct {
    const char *line, *exact;
  } styles[] = {{"none", NULL},
                {"0.75pt solid", NULL},
                {"1.75pt solid", NULL},
                {"0.75pt fine-dashed", NULL},
                {"0.75pt dotted", NULL},
                {"2.5pt solid", NULL},
                {"2.25pt double", NULL},
                {"0.06pt solid", "hair"},
                {"1.75pt dashed", "medium-dash"},
                {"0.75pt dash-dot", "dash-dot"},
                {"1.75pt dash-dot", "medium-dash-dot"},
                {"0.75pt dash-dot-dot", "dash-dot-dot"},
                {"1.75pt dash-dot-dot", "medium-dash-dot-dot"},
                {"1.75pt dash-dot", "slanted-dash-dot"}};

  int style = border->style < sizeof styles / sizeof *styles ? border->style : 1;
  char text[48];
  if (style) {
    snprintf(text, sizeof text, "%s #%06x", styles[style].line,
             (unsigned)(border->color >> 8));
  }
  xml_put_attribute(out, name, style ? text : "none");
  if (styles[style].exact) {
    xml_put_attribute(out, exact, styles[style].exact);
  }
}

static void put_cell_part(XmlText *out, const WorkbookLook *look, unsigned changes) {
  static const char *const sides[] = {"fo:border-top",        "fo:border-bottom",
                                      "fo:border-left",       "fo:border-right",
                                      "style:diagonal-bl-tr", "style:diagonal-tl-br"};
  static const char *const exact[] = {
      "gnm:border-line-style-top",     "gnm:border-line-style-bottom",
      "gnm:border-line-style-left",    "gnm:border-line-style-right",
      "gnm:diagonal-bl-tr-line-style", "gnm:diagonal-tl-br-line-style"};
  xml_put(out, "<style:table-cell-properties");
  if (changes & CHANGE_FILL) {
    if (look->has_fill) {
      ods_put_color(out, "fo:background-color", look->fill);
    } else {
      xml_put_attribute(out, "fo:background-color", "transparent");
    }
    if (look->pattern > 1) {
      /* The standard has no patterns. */
      ods_put_color(out, "gnm:background-colour", look->fill);
      ods_put_color(out, "gnm:pattern-colour", look->pattern_color);
      xml_put_integer(out, "gnm:pattern", look->pattern);
    }
  }
  for (int side = 0; side < WORKBOOK_BORDERS; side++) {
    if (changes & (unsigned)ODS_BORDER << side) {
      put_border(out, sides[side], exact[side], &look->borders[side]);
    }
  }
  if (changes & ODS_WRAP) {
    xml_put_attribute(out, "fo:wrap-option", look->wrap ? "wrap" : "no-wrap");
  }
  if (changes & ODS_SHRINK) {
    put_yes(out, "style:shrink-to-fit", look->shrink);
  }
  if (changes & ODS_PROTECT) {
    xml_put_attribute(out, "style:cell-protect",
                      look->hidden     ? look->unlocked ? "formula-hidden"
                                                        : "protected formula-hidden"
                      : look->unlocked ? "none"
                                       : "protected");
  }
  if (changes & ODS_ALIGN) {
    bool general = look->align == WORKBOOK_ALIGN_GENERAL;
    xml_put_attribute(out, "style:text-align-source", general ? "value-type" : "fix");
    put_yes(out, "style:repeat-content", look->align == WORKBOOK_ALIGN_FILL);
  }
  if (changes & ODS_VERTICAL) {
    bool spread = look->vertical == WORKBOOK_VERTICAL_DISTRIBUTED;
    xml_put_attribute(out, "style:vertical-align",
                      look->vertical == WORKBOOK_VERTICAL_TOP      ? "top"
                      : look->vertical == WORKBOOK_VERTICAL_MIDDLE ? "middle"
                      : look->vertical == WORKBOOK_VERTICAL_BOTTOM ? "bottom"
                                                                   : "justify");
    if (spread) {
      xml_put(out, " loext:vertical-justify=\"distribute\"");
    }
  }
  if (changes & ODS_ROTATION) {
    if (look->rotation < 0) {
      xml_put(out, " style:direction=\"ttb\"");
    } else {
      xml_put_integer(out, "style:rotation-angle", look->rotation);
    }
  }
  xml_put(out, "/>");
}

static void put_words(XmlText *out, const WorkbookLook *look, unsigned changes) {
  xml_put(out, "<style:text-properties");
  if (changes & CHANGE_INK) {
    ods_put_color(out, "fo:color", look->ink);
  }
  if (changes & CHANGE_FONT) {
    xml_put_attribute(out, "style:font-name", look->font);
    put_font(out, "fo:font-family", look->font);
  }
  if (changes & CHANGE_SIZE) {
    ods_put_length(out, "fo:font-size", look->size);
  }
  if (changes & CHANGE_BOLD) {
    xml_put_attribute(out, "fo:font-weight", look->bold ? "bold" : "normal");
  }
  if (changes & CHANGE_ITALIC) {
    xml_put_attribute(out, "fo:font-style", look->italic ? "italic" : "normal");
  }
  if (changes & CHANGE_UNDERLINE) {
    int kind = look->underline;
    xml_put_attribute(out, "style:text-underline-style", kind ? "solid" : "none");
    if (kind) {
      xml_put_attribute(out, "style:text-underline-type",
                        kind % 2 ? "single" : "double");
      xml_put(out, " style:text-underline-width=\"auto\" "
                   "style:text-underline-color=\"font-color\"");
    }
    xml_put(out, kind > 2 ? " gnm:text-underline-placement=\"low\"" : "");
  }
  if (changes & CHANGE_STRIKE) {
    xml_put_attribute(out, "style:text-line-through-style",
                      look->strike ? "solid" : "none");
    xml_put(out, look->strike ? " style:text-line-through-type=\"single\"" : "");
  }
  if (changes & CHANGE_SCRIPT) {
    xml_put_attribute(out, "style:text-position",
                      look->script > 0   ? "super 58%"
                      : look->script < 0 ? "sub 58%"
                                         : "0% 100%");
  }
  xml_put(out, "/>");
}

void ods_put_look(XmlText *out, const WorkbookLook *look, unsigned changes) {
  const unsigned cell = CHANGE_FILL | CHANGE_BORDERS | ODS_WRAP | ODS_SHRINK |
                        ODS_PROTECT | ODS_ALIGN | ODS_VERTICAL | ODS_ROTATION;
  const unsigned words = CHANGE_INK | CHANGE_FONT | CHANGE_SIZE | CHANGE_BOLD |
                         CHANGE_ITALIC | CHANGE_UNDERLINE | CHANGE_STRIKE |
                         CHANGE_SCRIPT;
  if (changes & cell) {
    put_cell_part(out, look, changes);
  }
  if (changes & (ODS_ALIGN | ODS_INDENT)) {
    int align = look->align;
    xml_put(out, "<style:paragraph-properties");
    if (align != WORKBOOK_ALIGN_GENERAL && align != WORKBOOK_ALIGN_FILL) {
      xml_put_attribute(out, "fo:text-align",
                        align == WORKBOOK_ALIGN_LEFT    ? "start"
                        : align == WORKBOOK_ALIGN_RIGHT ? "end"
                        : align == WORKBOOK_ALIGN_CENTER ||
                                align == WORKBOOK_ALIGN_ACROSS
                            ? "center"
                            : "justify");
    }
    if (align == WORKBOOK_ALIGN_DISTRIBUTED) {
      xml_put(out, " css3t:text-justify=\"distribute\"");
    }
    if (align == WORKBOOK_ALIGN_DISTRIBUTED || align == WORKBOOK_ALIGN_ACROSS) {
      xml_put_integer(out, "gnm:GnmHAlign", align);
    }
    if (changes & ODS_INDENT) {
      ods_put_length(out, "fo:margin-left", 10.0 * look->indent);
    }
    xml_put(out, "/>");
  }
  if (changes & words) {
    put_words(out, look, changes);
  }
}

/* ------------------------------------------------------------------------ rich texts
 */

typedef struct {
  const char *what, *value;
  size_t what_length, value_length, start, end;
} Mark;

static size_t digits_before(const char *text, size_t *end) {
  size_t value = 0, unit = 1, at = *end;
  while (at && text[at - 1] >= '0' && text[at - 1] <= '9') {
    value += (size_t)(text[--at] - '0') * unit;
    unit *= unit < 1000000000 ? 10 : 1;
  }
  *end = at;
  return value;
}

/* Takes marks such as @[bold=1:0:4][italic=1:2:9] apart. */
static int32_t read_marks(Workbook *book, const char *text, Mark **marks) {
  int32_t count = 0, room = 0;
  void *items = NULL;
  text += *text == '@';
  while (*text == '[') {
    size_t length = strcspn(text, "]"), at = length;
    Mark mark;
    memset(&mark, 0, sizeof mark);
    mark.end = digits_before(text, &at);
    if (text[length] != ']' || at < 3 || text[--at] != ':') {
      break;
    }
    mark.start = digits_before(text, &at);
    size_t sign = strcspn(text, "=");
    if (at < 3 || text[--at] != ':' || sign >= at) {
      break;
    }
    mark.what = text + 1;
    mark.what_length = sign - 1;
    mark.value = text + sign + 1;
    mark.value_length = at - sign - 1;
    if (!workbook_grow(book, &items, &room, count, sizeof mark)) {
      break;
    }
    ((Mark *)items)[count++] = mark;
    text += length + 1;
  }
  *marks = items;
  return count;
}

static unsigned apply_mark(Workbook *book, const Mark *mark, WorkbookLook *look) {
  char value[32];
  size_t length =
      mark->value_length < sizeof value ? mark->value_length : sizeof value - 1;
  memcpy(value, mark->value, length);
  value[length] = 0;
  bool yes = value[0] == '1';
  static const char *const names[] = {"family",      "size",          "bold",
                                      "italic",      "strikethrough", "underline",
                                      "superscript", "subscript",     "color"};
  size_t at = 0;
  while (at < sizeof names / sizeof *names &&
         (strlen(names[at]) != mark->what_length ||
          strncmp(names[at], mark->what, mark->what_length) != 0)) {
    at++;
  }
  switch (at) {
  case 0:
    look->font = workbook_text(book, mark->value, mark->value_length);
    look->font = look->font ? look->font : book->plain.font;
    return CHANGE_FONT;
  case 1:
    look->size = (double)xml_integer(value, 0) / 1024;
    return look->size > 0 ? CHANGE_SIZE : 0;
  case 2:
    look->bold = yes;
    return CHANGE_BOLD;
  case 3:
    look->italic = yes;
    return CHANGE_ITALIC;
  case 4:
    look->strike = yes;
    return CHANGE_STRIKE;
  case 5:
    look->underline = !strcmp(value, "none") ? 0 : strstr(value, "double") ? 2 : 1;
    return CHANGE_UNDERLINE;
  case 6:
  case 7:
    look->script = !yes ? 0 : at == 6 ? 1 : -1;
    return CHANGE_SCRIPT;
  case 8: {
    /* Three hexadecimal numbers such as ffx80x00. */
    uint32_t ink = 0;
    char *end = (char *)value;
    for (int part = 0; part < 3; part++) {
      const char *start = end + (part && *end == 'x');
      unsigned long number = strtoul(start, &end, 16);
      if (end == start) {
        return 0;
      }
      ink = ink << 8 | (uint32_t)(number & 255);
    }
    look->ink = ink << 8 | 255;
    return CHANGE_INK;
  }
  default:
    return 0;
  }
}

/* Characters of a paragraph, 6.1. Only a single space between others counts as one. */
static void put_characters(XmlText *out, const char *text, size_t start, size_t end,
                           size_t length) {
  size_t from = start;
  for (size_t at = start; at < end; at++) {
    bool tab = text[at] == '\t';
    bool alone = text[at] == ' ' && at > 0 && at + 1 < length && text[at - 1] != ' ' &&
                 text[at - 1] != '\t' && text[at - 1] != '\n' && text[at + 1] != ' ' &&
                 text[at + 1] != '\n';
    if ((text[at] != ' ' && !tab) || alone) {
      continue;
    }
    xml_put_text(out, text + from, at - from);
    if (tab) {
      xml_put(out, "<text:tab/>");
    } else {
      size_t last = at;
      while (last + 1 < end && text[last + 1] == ' ') {
        last++;
      }
      xml_put(out, "<text:s");
      if (last > at) {
        xml_put_integer(out, "text:c", (int64_t)(last - at + 1));
      }
      xml_put(out, "/>");
      at = last;
    }
    from = at + 1;
  }
  xml_put_text(out, text + from, end > from ? end - from : 0);
}

void ods_put_text(Workbook *book, XmlText *out, const OdsText *text,
                  OdsNewStyles *styles) {
  Mark *marks = NULL;
  int32_t count = text->marks && styles ? read_marks(book, text->marks, &marks) : 0;
  size_t start = 0;
  while (start <= text->length && !out->failed) {
    const char *line = memchr(text->text + start, '\n', text->length - start);
    size_t end = line ? (size_t)(line - text->text) : text->length;
    xml_put(out, "<text:p>");
    if (text->link) {
      xml_put(out, "<text:a xlink:type=\"simple\"");
      xml_put_attribute(out, "xlink:href", text->link);
      if (text->tip && *text->tip) {
        xml_put_attribute(out, "office:title", text->tip);
      }
      xml_put(out, ">");
    }
    for (size_t at = start; at < end;) {
      /* Up to the next place where a mark begins or ends. */
      size_t next = end;
      WorkbookLook look;
      unsigned changes = 0;
      int32_t style = 0;
      for (int32_t i = 0; i < count; i++) {
        const Mark *mark = &marks[i];
        next = mark->start > at && mark->start < next ? mark->start : next;
        next = mark->end > at && mark->end < next ? mark->end : next;
        look = i ? look : book->plain;
        if (mark->start <= at && mark->end > at) {
          changes |= apply_mark(book, mark, &look);
        }
      }
      if (changes) {
        XmlText properties = {NULL, 0, 0, false};
        put_words(&properties, &look, changes);
        style = properties.failed
                    ? 0
                    : ods_new_style(styles, ODS_TEXTS, "", properties.text);
        xml_free(&properties);
      }
      if (style) {
        xml_put(out, "<text:span");
        ods_put_style(out, "text:style-name", styles, ODS_TEXTS, style);
        xml_put(out, ">");
      }
      put_characters(out, text->text, at, next, text->length);
      xml_put(out, style ? "</text:span>" : "");
      at = next;
    }
    xml_put(out, text->link ? "</text:a>" : "");
    xml_put(out, "</text:p>");
    start = end + 1;
  }
  free(marks);
}

/* ----------------------------------------------------------------------------- pages
 */

/* In points, upright. */
static const struct {
  const char *name;
  double width, height;
} papers[] = {{"na_letter", 612, 792},      {"na_legal", 612, 1008},
              {"na_ledger", 792, 1224},     {"na_executive", 522, 756},
              {"iso_a2", 1190.55, 1683.78}, {"iso_a3", 841.89, 1190.55},
              {"iso_a4", 595.28, 841.89},   {"iso_a5", 419.53, 595.28},
              {"iso_a6", 297.64, 419.53},   {"jis_b4", 728.5, 1031.81},
              {"jis_b5", 515.91, 728.5}};

const char *ods_paper_name(double width, double height) {
  double least = fmin(width, height), most = fmax(width, height);
  for (size_t at = 0; at < sizeof papers / sizeof *papers; at++) {
    if (fabs(papers[at].width - least) < 2 && fabs(papers[at].height - most) < 2) {
      return papers[at].name;
    }
  }
  return NULL;
}

static void put_heading(XmlText *out, const char *element, const char *text) {
  static const struct {
    const char *field, *element;
  } fields[] = {{"&[PAGE]", "<text:page-number>1</text:page-number>"},
                {"&[PAGES]", "<text:page-count>1</text:page-count>"},
                {"&[DATE]", "<text:date/>"},
                {"&[TIME]", "<text:time/>"},
                {"&[TAB]", "<text:sheet-name/>"},
                {"&[FILE]", "<text:file-name text:display=\"name-and-extension\"/>"},
                {"&[PATH]", "<text:file-name text:display=\"path\"/>"},
                {"&[TITLE]", "<text:title/>"}};

  xml_put(out, "<style:");
  xml_put(out, element);
  xml_put(out, "><text:p>");
  size_t length = strlen(text), from = 0;
  for (size_t at = 0; at < length;) {
    size_t skip = 0;
    for (size_t i = 0; i < sizeof fields / sizeof *fields && text[at] == '&'; i++) {
      size_t size = strlen(fields[i].field);
      if (!strncmp(text + at, fields[i].field, size)) {
        put_characters(out, text, from, at, length);
        xml_put(out, fields[i].element);
        skip = size;
      }
    }
    if (text[at] == '\n') {
      put_characters(out, text, from, at, length);
      xml_put(out, "</text:p><text:p>");
      skip = 1;
    }
    at += skip ? skip : 1;
    from = skip ? at : from;
  }
  put_characters(out, text, from, length, length);
  xml_put(out, "</text:p></style:");
  xml_put(out, element);
  xml_put(out, ">");
}

static void put_edge(XmlText *out, const Printing *printing, bool footer) {
  /* The cells begin where the edge ends. */
  double space = printing->margins[footer] - printing->margins[4 + footer];
  xml_put(out, footer ? "<style:footer-style>" : "<style:header-style>");
  xml_put(out, "<style:header-footer-properties");
  ods_put_length(out, "fo:min-height", space > 0 ? space : 0);
  ods_put_length(out, footer ? "fo:margin-top" : "fo:margin-bottom", 0);
  xml_put(out, footer ? "/></style:footer-style>" : "/></style:header-style>");
}

void ods_put_page(XmlText *layouts, XmlText *pages, int32_t number, const char *title,
                  const Printing *printing) {
  static const char *const parts[] = {"region-left", "region-center", "region-right"};
  char name[24];
  double width = 595.276, height = 841.89;
  bool edges[2];
  for (int edge = 0; edge < 2; edge++) {
    edges[edge] = false;
    for (int at = 0; at < 3; at++) {
      const char *text = printing->headings[edge * 3 + at];
      edges[edge] = edges[edge] || (text && *text);
    }
  }
  for (size_t at = 0; printing->paper && at < sizeof papers / sizeof *papers; at++) {
    /* The name may go on with the size, as in iso_a4_210x297mm. */
    if (!strncmp(printing->paper, papers[at].name, strlen(papers[at].name))) {
      width = papers[at].width;
      height = papers[at].height;
    }
  }
  snprintf(name, sizeof name, "Page%d", (int)number);
  xml_put(layouts, "<style:page-layout");
  xml_put_attribute(layouts, "style:name", name);
  xml_put(layouts, "><style:page-layout-properties");
  ods_put_length(layouts, "fo:page-width", printing->landscape ? height : width);
  ods_put_length(layouts, "fo:page-height", printing->landscape ? width : height);
  xml_put_attribute(layouts, "style:print-orientation",
                    printing->landscape ? "landscape" : "portrait");
  /* Without a header the cells start at the margin. */
  ods_put_length(layouts, "fo:margin-top", printing->margins[edges[0] ? 4 : 0]);
  ods_put_length(layouts, "fo:margin-bottom", printing->margins[edges[1] ? 5 : 1]);
  ods_put_length(layouts, "fo:margin-left", printing->margins[2]);
  ods_put_length(layouts, "fo:margin-right", printing->margins[3]);
  xml_put_attribute(layouts, "style:print-page-order",
                    printing->across ? "ltr" : "ttb");
  if (printing->centered || printing->middle) {
    xml_put_attribute(layouts, "style:table-centering",
                      !printing->middle     ? "horizontal"
                      : !printing->centered ? "vertical"
                                            : "both");
  }
  if (printing->fits) {
    xml_put_integer(layouts, "style:scale-to-X", printing->wide);
    xml_put_integer(layouts, "style:scale-to-Y", printing->high);
  } else {
    char scale[24];
    snprintf(scale, sizeof scale, "%d%%", (int)printing->scale);
    xml_put_attribute(layouts, "style:scale-to", scale);
  }
  xml_put(layouts, " style:print=\"charts drawings objects zero-values");
  xml_put(layouts, printing->no_notes ? "" : " annotations");
  xml_put(layouts, printing->lines ? " grid" : "");
  xml_put(layouts, printing->titles ? " headers" : "");
  xml_put(layouts, "\"/>");
  put_edge(layouts, printing, false);
  put_edge(layouts, printing, true);
  xml_put(layouts, "</style:page-layout>");

  xml_put(pages, "<style:master-page");
  xml_put_attribute(pages, "style:name", name);
  xml_put_attribute(pages, "style:display-name", title);
  xml_put_attribute(pages, "style:page-layout-name", name);
  xml_put(pages, ">");
  for (int edge = 0; edge < 2; edge++) {
    const char *element = edge ? "style:footer" : "style:header";
    xml_put(pages, "<");
    xml_put(pages, element);
    if (!edges[edge]) {
      xml_put(pages, " style:display=\"false\"/>");
      continue;
    }
    xml_put(pages, ">");
    for (int at = 0; at < 3; at++) {
      const char *text = printing->headings[edge * 3 + at];
      put_heading(pages, parts[at], text ? text : "");
    }
    xml_put(pages, "</");
    xml_put(pages, element);
    xml_put(pages, ">");
  }
  xml_put(pages, "</style:master-page>");
}
