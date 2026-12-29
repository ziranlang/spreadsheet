#include "ods.h"

#include <stdio.h>

const XmlSpace ods_spaces[] = {
    {"urn:oasis:names:tc:opendocument:xmlns:office:1.0", "office", OFFICE},
    {"urn:oasis:names:tc:opendocument:xmlns:style:1.0", "style", STYLE},
    {"urn:oasis:names:tc:opendocument:xmlns:text:1.0", "text", TEXT},
    {"urn:oasis:names:tc:opendocument:xmlns:table:1.0", "table", TABLE},
    {"http://openoffice.org/2009/table", "tableooo", TABLE},
    {"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0", "draw", DRAW},
    {"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0", "fo", FO},
    {"urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0", "svg", SVG},
    {"urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0", "number", NUMBER},
    {"urn:oasis:names:tc:opendocument:xmlns:chart:1.0", "chart", CHART},
    {"http://www.w3.org/1999/xlink", "xlink", XLINK},
    {"http://purl.org/dc/elements/1.1/", "dc", DC},
    {"urn:oasis:names:tc:opendocument:xmlns:meta:1.0", "meta", META},
    {"urn:oasis:names:tc:opendocument:xmlns:config:1.0", "config", CONFIG},
    {"http://www.w3.org/TR/css3-text/", "css3t", CSS_TEXT},
    {"urn:oasis:names:tc:opendocument:xmlns:form:1.0", "form", FORM},
    {"urn:oasis:names:tc:opendocument:xmlns:script:1.0", "script", SCRIPT},
    {"urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0", "calcext",
     CALCEXT},
    {"urn:org:documentfoundation:names:experimental:office:xmlns:loext:1.0", "loext",
     LOEXT},
    {"http://www.gnumeric.org/odf-extension/1.0", "gnm", ODS_GNUMERIC},
    {"http://www.gnumeric.org/v10.dtd", "gnm", ODS_OBJECT},
    {FILTER_NAMESPACE, "zf", FILTER_XML},
    {VISUAL_NAMESPACE, "zv", VISUAL_XML},
    {TABLE_NAMESPACE, "zt", TABLE_XML},
    {PIVOT_NAMESPACE, "zp", PIVOT_XML},
    {NULL, NULL, 0}};

static const char *keep(Workbook *book, const char *text) {
  return text && *text ? workbook_text(book, text, strlen(text)) : NULL;
}

/* ------------------------------------------------------------------------ measures */

double ods_points(const char *text, double otherwise) {
  static const struct {
    const char *unit;
    double points;
  } units[] = {{"pt", 1},         {"in", 72},   {"cm", 72 / 2.54},
               {"mm", 72 / 25.4}, {"px", 0.75}, {"pc", 12}};

  size_t length = text ? strlen(text) : 0;
  char digits[40];
  if (length < 3 || length - 2 >= sizeof digits) {
    return otherwise;
  }
  memcpy(digits, text, length - 2);
  digits[length - 2] = 0;
  double value = xml_number(digits, NAN);
  for (size_t at = 0; at < sizeof units / sizeof *units; at++) {
    if (!strcmp(text + length - 2, units[at].unit) && fabs(value) < 1e6) {
      return value * units[at].points;
    }
  }
  return otherwise;
}

uint32_t ods_color(const char *text, uint32_t otherwise) {
  uint32_t color = 0;
  if (!text || text[0] != '#' || strlen(text) != 7) {
    return otherwise;
  }
  for (int at = 1; at < 7; at++) {
    char letter = (char)(text[at] | 32);
    int digit = letter >= '0' && letter <= '9'   ? letter - '0'
                : letter >= 'a' && letter <= 'f' ? letter - 'a' + 10
                                                 : -1;
    if (digit < 0) {
      return otherwise;
    }
    color = color << 4 | (uint32_t)digit;
  }
  return color << 8 | 0xff;
}

/* --------------------------------------------------------------------- style by name
 */

static int32_t *place_of(const OdsLooks *looks, OdsFamily family, const char *name) {
  uint32_t hash = 2166136261u + (uint32_t)family;
  for (const char *at = name; *at; at++) {
    hash = (hash ^ (unsigned char)*at) * 16777619u;
  }
  uint32_t mask = (uint32_t)looks->place_room - 1;
  for (hash &= mask; looks->places[hash] >= 0; hash = (hash + 1) & mask) {
    const OdsStyle *style = &looks->styles[looks->places[hash]];
    if (style->family == family && !strcmp(style->name, name)) {
      break;
    }
  }
  return &looks->places[hash];
}

OdsStyle *ods_style(const OdsLooks *looks, OdsFamily family, const char *name) {
  int32_t at = name && looks->place_room ? *place_of(looks, family, name) : -1;
  if (at < 0 && name && looks->place_room) {
    /* 19.498: letters that names of styles cannot have stand there as their numbers. */
    char coded[256];
    size_t length = 0;
    for (; *name && length < sizeof coded - 5; name++) {
      bool letter = (*name >= 'a' && *name <= 'z') || (*name >= 'A' && *name <= 'Z') ||
                    (*name & 0x80);
      bool digit = (*name >= '0' && *name <= '9') || *name == '-' || *name == '.';
      if (letter || (digit && length)) {
        coded[length++] = *name;
      } else {
        length += (size_t)snprintf(coded + length, 5, "_%x_", (unsigned char)*name);
      }
    }
    coded[length] = 0;
    at = *place_of(looks, family, coded);
  }
  return at >= 0 ? &looks->styles[at] : NULL;
}

static OdsStyle *add_style(OdsLooks *looks, OdsFamily family, const char *name) {
  void *items = looks->styles;
  if (!workbook_grow(looks->book, &items, &looks->style_room, looks->style_count,
                     sizeof(OdsStyle))) {
    return NULL;
  }
  looks->styles = items;
  if (looks->style_count * 2 >= looks->place_room) {
    int32_t room = looks->place_room ? looks->place_room * 2 : 256;
    int32_t *places = workbook_obtain(looks->book, (size_t)room * sizeof *places);
    if (!places) {
      return NULL;
    }
    free(looks->places);
    looks->places = places;
    looks->place_room = room;
    for (int32_t at = 0; at < room; at++) {
      places[at] = -1;
    }
    for (int32_t at = 0; at < looks->style_count; at++) {
      const OdsStyle *style = &looks->styles[at];
      if (style->name) {
        *place_of(looks, (OdsFamily)style->family, style->name) = at;
      }
    }
  }
  OdsStyle *style = &looks->styles[looks->style_count];
  memset(style, 0, sizeof *style);
  style->family = (uint8_t)family;
  style->look = looks->book->plain;
  OdsChart *chart = &style->chart;
  chart->minimum = chart->maximum = chart->step = chart->gap = NAN;
  chart->overlap = chart->hole = chart->angle = NAN;
  if (name) {
    *place_of(looks, family, name) = looks->style_count;
    style->name = name;
  }
  looks->style_count++;
  return style;
}

static bool add_word(OdsLooks *looks, OdsWords *words, const char *name,
                     const char *value) {
  void *items = words->items;
  if (!name || !value ||
      !workbook_grow(looks->book, &items, &words->room, words->count,
                     sizeof(OdsWord))) {
    return false;
  }
  words->items = items;
  OdsWord word = {name, value};
  words->items[words->count++] = word;
  return true;
}

/* ----------------------------------------------------------------------- properties */

static const char *in_style(const XmlReader *xml, const char *name) {
  return xml_get(xml, STYLE, name);
}

/* The first font of a list such as 'Liberation Sans', Arial. */
static const char *font_name(OdsLooks *looks, const char *text) {
  char quote = text && (*text == '\'' || *text == '"') ? *text : 0;
  size_t length = 0;
  text += quote != 0;
  while (text && text[length] && text[length] != (quote ? quote : ',')) {
    length++;
  }
  return length ? workbook_text(looks->book, text, length) : NULL;
}

/* 20.2 to 20.4 of the text properties. */
static void read_text(OdsLooks *looks, const XmlReader *xml, OdsStyle *style) {
  WorkbookLook *look = &style->look;
  const char *color = xml_get(xml, FO, "color");
  const char *font = xml_get(xml, FO, "font-family");
  const char *face = in_style(xml, "font-name"), *size = xml_get(xml, FO, "font-size");
  const char *weight = xml_get(xml, FO, "font-weight");
  const char *slant = xml_get(xml, FO, "font-style");
  const char *under = in_style(xml, "text-underline-style");
  const char *twice = in_style(xml, "text-underline-type");
  const char *strike = in_style(xml, "text-line-through-style");
  const char *through = in_style(xml, "text-line-through-type");
  const char *position = in_style(xml, "text-position");
  if (color) {
    look->ink = ods_color(color, look->ink);
    look->has_ink = true;
    style->changes |= CHANGE_INK;
  }
  if (xml_true(in_style(xml, "use-window-font-color"), false)) {
    look->ink = 0x000000ff;
    look->has_ink = false;
    style->changes |= CHANGE_INK;
  }
  if (font || face) {
    const char *name = font ? font_name(looks, font) : face;
    for (int32_t at = looks->fonts.count; !font && at-- > 0;) {
      if (!strcmp(looks->fonts.items[at].name, face)) {
        name = looks->fonts.items[at].value;
        break;
      }
    }
    if (name) {
      look->font = workbook_text(looks->book, name, strlen(name));
      style->changes |= CHANGE_FONT;
    }
  }
  double points = ods_points(size, 0);
  if (points >= 1 && points <= 1000) {
    look->size = points;
    style->changes |= CHANGE_SIZE;
  }
  if (weight) {
    look->bold = !strcmp(weight, "bold") || xml_integer(weight, 400) >= 600;
    style->changes |= CHANGE_BOLD;
  }
  if (slant) {
    look->italic = strcmp(slant, "normal") != 0;
    style->changes |= CHANGE_ITALIC;
  }
  if (under || twice) {
    bool none = (under && !strcmp(under, "none")) || (twice && !strcmp(twice, "none"));
    const char *place = xml_get(xml, ODS_GNUMERIC, "text-underline-placement");
    look->underline = none ? 0 : twice && !strcmp(twice, "double") ? 2 : 1;
    look->underline += !none && place && !strcmp(place, "low") ? 2 : 0;
    style->changes |= CHANGE_UNDERLINE;
  }
  if (strike || through) {
    look->strike = strcmp(strike ? strike : through, "none") != 0 &&
                   strcmp(through ? through : strike, "none") != 0;
    style->changes |= CHANGE_STRIKE;
  }
  if (position) {
    double raised = xml_number(position, 0);
    char digits[16];
    size_t length = strcspn(position, "% ");
    if (length < sizeof digits) {
      memcpy(digits, position, length);
      digits[length] = 0;
      raised = xml_number(digits, 0);
    }
    look->script = !strncmp(position, "super", 5) || raised > 0 ? 1
                   : !strncmp(position, "sub", 3) || raised < 0 ? -1
                                                                : 0;
    style->changes |= CHANGE_SCRIPT;
  }
}

/* A line such as "0.74pt solid #000000", 20.183. */
static WorkbookBorder read_border(const char *text) {
  static const struct {
    const char *word;
    /* Thin and thicker ones. */
    uint8_t thin, medium;
  } styles[] = {{"solid", 1, 2},     {"double", 6, 6},         {"double-thin", 6, 6},
                {"dotted", 4, 4},    {"dashed", 3, 8},         {"fine-dashed", 3, 8},
                {"dash-dot", 9, 10}, {"dash-dot-dot", 11, 12}, {"groove", 1, 2},
                {"ridge", 1, 2},     {"inset", 1, 2},          {"outset", 1, 2}};

  WorkbookBorder border = {0, 0x000000ff};
  double width = 0.75;
  char word[32];
  while (*text) {
    size_t length = strcspn(text, " ");
    if (length && length < sizeof word) {
      memcpy(word, text, length);
      word[length] = 0;
      width = ods_points(word, width);
      border.color = ods_color(word, border.color);
      for (size_t at = 0; at < sizeof styles / sizeof *styles; at++) {
        if (!strcmp(word, styles[at].word)) {
          border.style = width >= 1.4 ? styles[at].medium : styles[at].thin;
        }
      }
    }
    text += length;
    text += *text == ' ';
  }
  if (border.style == 1 && width < 0.3) {
    border.style = 7;
  } else if (border.style == 2 && width >= 2.2) {
    border.style = 5;
  }
  return border;
}

static void read_cell(const XmlReader *xml, OdsStyle *style) {
  static const struct {
    const char *name;
    int space, side;
  } sides[] = {{"border-top", FO, WORKBOOK_TOP},
               {"border-bottom", FO, WORKBOOK_BOTTOM},
               {"border-left", FO, WORKBOOK_LEFT},
               {"border-right", FO, WORKBOOK_RIGHT},
               {"diagonal-bl-tr", STYLE, WORKBOOK_DIAGONAL},
               {"diagonal-tl-br", STYLE, WORKBOOK_REVERSE_DIAGONAL}};

  /* Gnumeric adds the exact line where the standard has only a similar one. */
  static const char *const exact[] = {
      "border-line-style-top",     "border-line-style-bottom",
      "border-line-style-left",    "border-line-style-right",
      "diagonal-bl-tr-line-style", "diagonal-tl-br-line-style"};
  static const char *const lines[] = {
      "hair",         "medium-dash",         "dash-dot",        "medium-dash-dot",
      "dash-dot-dot", "medium-dash-dot-dot", "slanted-dash-dot"};

  static const struct {
    const char *word;
    uint8_t align;
  } verticals[] = {{"top", WORKBOOK_VERTICAL_TOP},
                   {"middle", WORKBOOK_VERTICAL_MIDDLE},
                   {"bottom", WORKBOOK_VERTICAL_BOTTOM},
                   {"automatic", WORKBOOK_VERTICAL_BOTTOM},
                   {"justify", WORKBOOK_VERTICAL_JUSTIFY}};

  WorkbookLook *look = &style->look;
  const char *fill = xml_get(xml, FO, "background-color");
  const char *all = xml_get(xml, FO, "border"), *wrap = xml_get(xml, FO, "wrap-option");
  const char *shrink = in_style(xml, "shrink-to-fit");
  const char *lock = in_style(xml, "cell-protect");
  const char *vertical = in_style(xml, "vertical-align");
  const char *spread = xml_get(xml, LOEXT, "vertical-justify");
  const char *source = in_style(xml, "text-align-source");
  const char *repeat = in_style(xml, "repeat-content");
  const char *turn = in_style(xml, "rotation-angle"), *way = in_style(xml, "direction");
  if (fill) {
    look->fill = ods_color(fill, 0xffffffff);
    look->has_fill = strcmp(fill, "transparent") != 0;
    look->pattern = look->has_fill;
    style->changes |= CHANGE_FILL;
  }
  int64_t pattern = xml_integer(xml_get(xml, ODS_GNUMERIC, "pattern"), -1);
  if (pattern >= 0 && pattern <= 24) {
    style->gnumeric = true;
    look->fill = ods_color(xml_get(xml, ODS_GNUMERIC, "background-colour"), look->fill);
    look->pattern_color = ods_color(xml_get(xml, ODS_GNUMERIC, "pattern-colour"), 0);
    look->pattern_color = look->pattern_color == 0xff ? 0 : look->pattern_color;
    /* It writes cells without a fill as white ones. */
    look->pattern = pattern == 1 && look->fill == 0xffffffff ? 0 : (uint8_t)pattern;
    look->has_fill = look->pattern != 0;
    style->changes |= CHANGE_FILL;
  }
  for (size_t at = 0; at < sizeof sides / sizeof *sides; at++) {
    const char *line = xml_get(xml, sides[at].space, sides[at].name);
    line = line ? line : at < 4 ? all : NULL;
    if (line) {
      look->borders[sides[at].side] = read_border(line);
      style->changes |= CHANGE_BORDERS | (unsigned)ODS_BORDER << sides[at].side;
      line = xml_get(xml, ODS_GNUMERIC, exact[at]);
      for (uint8_t i = 0; line && i < sizeof lines / sizeof *lines; i++) {
        if (!strcmp(line, lines[i])) {
          look->borders[sides[at].side].style = (uint8_t)(7 + i);
        }
      }
    }
  }
  if (wrap) {
    look->wrap = !strcmp(wrap, "wrap");
    style->changes |= ODS_WRAP;
  }
  if (shrink) {
    look->shrink = xml_true(shrink, false);
    style->changes |= ODS_SHRINK;
  }
  if (lock) {
    look->unlocked = !strstr(lock, "protected");
    look->hidden = strstr(lock, "hidden") != NULL;
    style->changes |= ODS_PROTECT;
  }
  for (size_t at = 0; vertical && at < sizeof verticals / sizeof *verticals; at++) {
    if (!strcmp(vertical, verticals[at].word)) {
      look->vertical = verticals[at].align;
      style->changes |= ODS_VERTICAL;
    }
  }
  if (spread && !strcmp(spread, "distribute")) {
    look->vertical = WORKBOOK_VERTICAL_DISTRIBUTED;
  }
  int64_t exactly = xml_integer(xml_get(xml, ODS_GNUMERIC, "GnmVAlign"), 0);
  if (exactly == 8 || exactly == 16) {
    look->vertical =
        exactly == 8 ? WORKBOOK_VERTICAL_JUSTIFY : WORKBOOK_VERTICAL_DISTRIBUTED;
    style->changes |= ODS_VERTICAL;
  }
  if (source) {
    style->changes |= !strcmp(source, "fix") ? ODS_ALIGN : ODS_BY_VALUE;
  }
  if (repeat) {
    style->changes |= xml_true(repeat, false) ? ODS_REPEAT : 0;
  }
  if (turn || way) {
    /* As in .gnumeric files, where 359 falls a little and -1 stacks the letters. */
    int angle = (int)floor(fmod(xml_number(turn, 0), 360) + 360.5) % 360;
    look->rotation = way && !strcmp(way, "ttb")  ? -1
                     : angle > 90 && angle < 270 ? 0
                                                 : (int16_t)angle;
    style->changes |= ODS_ROTATION;
  }
}

static void read_paragraph(const XmlReader *xml, OdsStyle *style) {
  static const struct {
    const char *word;
    uint8_t align;
  } aligns[] = {{"start", WORKBOOK_ALIGN_LEFT},    {"left", WORKBOOK_ALIGN_LEFT},
                {"end", WORKBOOK_ALIGN_RIGHT},     {"right", WORKBOOK_ALIGN_RIGHT},
                {"center", WORKBOOK_ALIGN_CENTER}, {"justify", WORKBOOK_ALIGN_JUSTIFY}};

  const char *align = xml_get(xml, FO, "text-align");
  const char *indent = xml_get(xml, FO, "margin-left");
  for (size_t at = 0; align && at < sizeof aligns / sizeof *aligns; at++) {
    if (!strcmp(align, aligns[at].word)) {
      style->look.align = aligns[at].align;
      /* Outside of cells nothing asks for the value. */
      style->changes |= ODS_ALIGN;
    }
  }
  const char *spread = xml_get(xml, CSS_TEXT, "text-justify");
  if (spread && !strcmp(spread, "distribute") &&
      style->look.align == WORKBOOK_ALIGN_JUSTIFY) {
    style->look.align = WORKBOOK_ALIGN_DISTRIBUTED;
  }
  int64_t exactly = xml_integer(xml_get(xml, ODS_GNUMERIC, "GnmHAlign"), 0);
  if (exactly == WORKBOOK_ALIGN_ACROSS || exactly == WORKBOOK_ALIGN_DISTRIBUTED) {
    style->look.align = (uint8_t)exactly;
    style->changes |= ODS_ALIGN;
  }
  if (indent) {
    /* One step is as wide as in a new document of LibreOffice, 10 points, and 7 in
     * those it made from .xlsx files. Gnumeric calls the number of steps points. */
    double points = ods_points(indent, 0);
    double steps = style->gnumeric ? points : ceil(points / 10 - 0.1);
    style->look.indent = steps > 0 && steps <= 250 ? (int16_t)steps : 0;
    style->changes |= ODS_INDENT;
  }
}

static void read_shape(const XmlReader *xml, OdsStyle *style) {
  const char *stroke = xml_get(xml, DRAW, "stroke"), *fill = xml_get(xml, DRAW, "fill");
  const char *start = xml_get(xml, DRAW, "marker-start");
  const char *end = xml_get(xml, DRAW, "marker-end");
  style->line = ods_color(xml_get(xml, SVG, "stroke-color"), 0);
  style->fill = ods_color(xml_get(xml, DRAW, "fill-color"), 0);
  style->width = ods_points(xml_get(xml, SVG, "stroke-width"), 0);
  if (xml_true(xml_get(xml, ODS_GNUMERIC, "auto-color"), false)) {
    style->line = style->fill = 0;
  }
  if (xml_true(xml_get(xml, ODS_GNUMERIC, "auto-width"), false)) {
    style->width = 0;
  }
  style->no_line = stroke && !strcmp(stroke, "none");
  style->no_fill = fill && !strcmp(fill, "none");
  style->start_arrow = start && *start;
  style->end_arrow = end && *end;
  /* 20.180: rect(top, right, bottom, left) counts from the edges of the picture. */
  const char *clip = xml_get(xml, FO, "clip");
  style->no_print = !xml_true(in_style(xml, "print-content"), true);
  if (clip && !strncmp(clip, "rect(", 5)) {
    static const int order[4] = {0, 3, 1, 2};
    clip += 5;
    for (int at = 0; at < 4 && *clip; at++) {
      char length[32];
      clip += strspn(clip, " ,");
      size_t size = strcspn(clip, " ,)");
      snprintf(length, sizeof length, "%.*s", size < 31 ? (int)size : 31, clip);
      style->clip[order[at]] = ods_points(length, 0);
      clip += size;
    }
  }
}

/* 20.7 to 20.80 */
static void read_chart(const XmlReader *xml, OdsChart *chart) {
  static const struct {
    const char *name;
    size_t place;
  } words[] = {{"lines", offsetof(OdsChart, lines)},
               {"vertical", offsetof(OdsChart, vertical)},
               {"stacked", offsetof(OdsChart, stacked)},
               {"percentage", offsetof(OdsChart, percent)},
               {"logarithmic", offsetof(OdsChart, logarithmic)},
               {"reverse-direction", offsetof(OdsChart, reversed)},
               {"visible", offsetof(OdsChart, shown)},
               {"link-data-style-to-source", offsetof(OdsChart, linked)}};

  static const struct {
    const char *name;
    size_t place;
  } numbers[] = {{"minimum", offsetof(OdsChart, minimum)},
                 {"maximum", offsetof(OdsChart, maximum)},
                 {"interval-major", offsetof(OdsChart, step)},
                 {"gap-width", offsetof(OdsChart, gap)},
                 {"overlap", offsetof(OdsChart, overlap)},
                 {"hole-size", offsetof(OdsChart, hole)},
                 {"angle-offset", offsetof(OdsChart, angle)}};

  for (size_t at = 0; at < sizeof words / sizeof *words; at++) {
    const char *text = xml_get(xml, CHART, words[at].name);
    if (text) {
      *(int8_t *)((char *)chart + words[at].place) = xml_true(text, false) ? 1 : -1;
    }
  }
  for (size_t at = 0; at < sizeof numbers / sizeof *numbers; at++) {
    const char *text = xml_get(xml, CHART, numbers[at].name);
    text = text ? text : xml_get(xml, ODS_GNUMERIC, numbers[at].name);
    if (text) {
      /* Some are written with a sign for percent. */
      char digits[40];
      size_t length = strcspn(text, "%");
      length = length < sizeof digits ? length : sizeof digits - 1;
      memcpy(digits, text, length);
      digits[length] = 0;
      *(double *)((char *)chart + numbers[at].place) = xml_number(digits, NAN);
    }
  }
  const char *text = xml_get(xml, CHART, "symbol-type");
  chart->markers = text ? strcmp(text, "none") ? 1 : -1 : chart->markers;
  text = xml_get(xml, CHART, "interpolation");
  if (text) {
    chart->smooth = !strcmp(text, "cubic-spline") || !strcmp(text, "b-spline") ? 1 : -1;
  }
  text = xml_get(xml, CHART, "regression-type");
  chart->linear = text ? strcmp(text, "linear") ? -1 : 1 : chart->linear;
  text = xml_get(xml, CHART, "data-label-number");
  chart->values = text ? strcmp(text, "none") ? 1 : -1 : chart->values;
}

static void read_style(OdsLooks *looks, XmlReader *xml, bool usual) {
  static const char *const families[ODS_FAMILIES] = {
      "table-cell", "table-column", "table-row", "table", "text", "graphic", "chart"};
  const char *word = in_style(xml, "family");
  int family = 0;
  while (family < ODS_FAMILIES && word && strcmp(families[family], word) != 0) {
    family++;
  }
  const char *name = usual ? NULL : keep(looks->book, in_style(xml, "name"));
  if (!word || family == ODS_FAMILIES || (!usual && !name)) {
    return;
  }
  OdsStyle *style = add_style(looks, (OdsFamily)family, name);
  if (!style) {
    return;
  }
  if (usual) {
    looks->usual[family] = looks->style_count;
  }
  style->parent = keep(looks->book, in_style(xml, "parent-style-name"));
  style->data = keep(looks->book, in_style(xml, "data-style-name"));
  style->page = keep(looks->book, in_style(xml, "master-page-name"));
  int depth = xml->depth;
  while (xml_child(xml, depth)) {
    const char *start = xml_get(xml, FO, "break-before");
    style->breaks = style->breaks || (start && !strcmp(start, "page"));
    if (xml_is(xml, STYLE, "text-properties")) {
      read_text(looks, xml, style);
    } else if (xml_is(xml, STYLE, "table-cell-properties")) {
      read_cell(xml, style);
      /* LibreOffice writes that cells wrap there but does not mean it. */
      style->changes &= usual ? ~(unsigned)ODS_WRAP : ~0u;
    } else if (xml_is(xml, STYLE, "paragraph-properties")) {
      read_paragraph(xml, style);
    } else if (xml_is(xml, STYLE, "table-column-properties")) {
      style->size = ods_points(in_style(xml, "column-width"), 0);
      style->chosen = !xml_true(in_style(xml, "use-optimal-column-width"), false);
    } else if (xml_is(xml, STYLE, "table-row-properties")) {
      style->size = ods_points(in_style(xml, "row-height"), 0);
      style->chosen = !xml_true(in_style(xml, "use-optimal-row-height"), false);
    } else if (xml_is(xml, STYLE, "table-properties")) {
      const char *tab = xml_get(xml, TABLE, "tab-color");
      const char *way = in_style(xml, "writing-mode");
      style->hidden = !xml_true(xml_get(xml, TABLE, "display"), true);
      style->leftward = way && !strncmp(way, "rl", 2);
      style->tab = ods_color(tab ? tab : xml_get(xml, ODS_GNUMERIC, "tab-color"), 0);
    } else if (xml_is(xml, STYLE, "graphic-properties")) {
      read_shape(xml, style);
    } else if (xml_is(xml, STYLE, "chart-properties")) {
      read_chart(xml, &style->chart);
    } else if (xml_is(xml, STYLE, "map") && family == ODS_CELLS) {
      OdsMap map = {name, keep(looks->book, in_style(xml, "condition")),
                    keep(looks->book, in_style(xml, "apply-style-name")),
                    keep(looks->book, in_style(xml, "base-cell-address"))};
      void *items = looks->maps;
      if (map.condition && map.apply &&
          workbook_grow(looks->book, &items, &looks->map_room, looks->map_count,
                        sizeof map)) {
        looks->maps = items;
        looks->maps[looks->map_count++] = map;
      }
    }
  }
}

/* ------------------------------------------------------------------- the whole look */

static void apply(const OdsLooks *looks, const OdsStyle *style, WorkbookLook *look,
                  unsigned *flags) {
  const WorkbookLook *from = &style->look;
  unsigned changes = style->changes;
  if (changes & CHANGE_INK) {
    look->ink = from->ink;
    look->has_ink = from->has_ink && from->ink != 0x000000ff;
  }
  if (changes & CHANGE_FILL) {
    look->fill = from->fill;
    look->has_fill = from->has_fill;
    look->pattern = from->pattern;
    look->pattern_color = from->pattern_color;
  }
  look->font = changes & CHANGE_FONT ? from->font : look->font;
  look->size = changes & CHANGE_SIZE ? from->size : look->size;
  look->bold = changes & CHANGE_BOLD ? from->bold : look->bold;
  look->italic = changes & CHANGE_ITALIC ? from->italic : look->italic;
  look->underline = changes & CHANGE_UNDERLINE ? from->underline : look->underline;
  look->strike = changes & CHANGE_STRIKE ? from->strike : look->strike;
  look->script = changes & CHANGE_SCRIPT ? from->script : look->script;
  look->wrap = changes & ODS_WRAP ? from->wrap : look->wrap;
  look->shrink = changes & ODS_SHRINK ? from->shrink : look->shrink;
  if (changes & ODS_PROTECT) {
    look->unlocked = from->unlocked;
    look->hidden = from->hidden;
  }
  look->align = changes & ODS_ALIGN && from->align != WORKBOOK_ALIGN_GENERAL
                    ? from->align
                    : look->align;
  look->vertical = changes & ODS_VERTICAL ? from->vertical : look->vertical;
  look->indent = changes & ODS_INDENT ? from->indent : look->indent;
  look->rotation = changes & ODS_ROTATION ? from->rotation : look->rotation;
  for (int side = 0; side < WORKBOOK_BORDERS; side++) {
    if (changes & (unsigned)ODS_BORDER << side) {
      look->borders[side] = from->borders[side];
    }
  }
  const char *code = style->data ? ods_format(looks, style->data) : NULL;
  /* An empty code shows nothing. */
  look->format = !code ? look->format : *code ? code : "\"\"";
  if (changes & (ODS_ALIGN | ODS_BY_VALUE)) {
    *flags &= ~(unsigned)ODS_BY_VALUE;
  }
  *flags |= changes | (style->data ? CHANGE_FORMAT : 0);
}

enum { PARENTS = 32 };

/* The style and those it stands on, the nearest first. */
static int chain_of(const OdsLooks *looks, const char *name, const OdsStyle **chain) {
  int count = 0;
  while (count < PARENTS && (chain[count] = ods_style(looks, ODS_CELLS, name))) {
    name = chain[count++]->parent;
  }
  return count;
}

bool ods_has_ink(const OdsLooks *looks, const char *name) {
  const OdsStyle *chain[PARENTS + 1];
  int count = chain_of(looks, name ? name : "Default", chain);
  while (count-- > 0) {
    if (chain[count]->changes & CHANGE_INK) {
      return true;
    }
  }
  return false;
}

const WorkbookLook *ods_look(OdsLooks *looks, const char *name) {
  OdsStyle *style = ods_style(looks, ODS_CELLS, name ? name : "Default");
  const OdsStyle *chain[PARENTS + 1];
  if (style && style->whole) {
    return style->whole;
  }
  int count = chain_of(looks, name ? name : "Default", chain);
  WorkbookLook look = looks->book->plain;
  unsigned flags = 0;
  if (looks->usual[ODS_CELLS]) {
    apply(looks, &looks->styles[looks->usual[ODS_CELLS] - 1], &look, &flags);
  }
  while (count-- > 0) {
    apply(looks, chain[count], &look, &flags);
  }
  look.align = flags & ODS_REPEAT     ? WORKBOOK_ALIGN_FILL
               : flags & ODS_BY_VALUE ? WORKBOOK_ALIGN_GENERAL
                                      : look.align;
  const WorkbookLook *kept = workbook_keep_look(looks->book, &look);
  if (style) {
    style->whole = kept;
  }
  return kept ? kept : &looks->book->plain;
}

void ods_put_changes(OdsLooks *looks, XmlText *out, const char *name) {
  const OdsStyle *chain[PARENTS + 1];
  int count = chain_of(looks, name, chain);
  WorkbookLook look = looks->book->plain;
  unsigned flags = 0;
  while (count-- > 0) {
    /* Everything stands on this one, so it changes nothing. */
    if (strcmp(chain[count]->name, "Default") != 0) {
      apply(looks, chain[count], &look, &flags);
    }
  }
  gnumeric_put_changes(out, &look, flags & (2 * CHANGE_FORMAT - 1));
}

void ods_shape_look(const OdsLooks *looks, const char *name, Shape *shape) {
  const OdsStyle *style = ods_style(looks, ODS_SHAPES, name);
  bool usual = false, line = false, fill = false;
  for (int depth = 0; depth < PARENTS; depth++) {
    if (!style && !usual && looks->usual[ODS_SHAPES]) {
      style = &looks->styles[looks->usual[ODS_SHAPES] - 1];
      usual = true;
    }
    if (!style) {
      return;
    }
    /* The nearest style that says something counts. */
    if (!line && (style->no_line || style->line)) {
      shape->no_line = style->no_line;
      shape->line = style->line;
      line = true;
    }
    if (!fill && (style->no_fill || style->fill)) {
      shape->no_fill = style->no_fill;
      shape->fill = style->fill;
      fill = true;
    }
    shape->width = shape->width > 0 ? shape->width : style->width;
    for (int at = 0; at < 4; at++) {
      shape->clip[at] = shape->clip[at] != 0 ? shape->clip[at] : style->clip[at];
    }
    shape->arrow_start = shape->arrow_start || style->start_arrow;
    shape->arrow_end = shape->arrow_end || style->end_arrow;
    shape->no_print = shape->no_print || style->no_print;
    style = usual ? NULL : ods_style(looks, ODS_SHAPES, style->parent);
    if (usual) {
      return;
    }
  }
}

/* --------------------------------------------------------------------------- pages */

/* A header or footer: its height with the space to the cells. */
static double read_edge(XmlReader *xml, const char *space) {
  int depth = xml->depth;
  double height = 0;
  while (xml_child(xml, depth)) {
    if (xml_is(xml, STYLE, "header-footer-properties")) {
      const char *least = xml_get(xml, FO, "min-height");
      height = ods_points(least ? least : xml_get(xml, SVG, "height"), 0) +
               ods_points(xml_get(xml, FO, space), 0);
    }
  }
  return height;
}

/* 17.1 */
static void read_layout(OdsLooks *looks, XmlReader *xml) {
  void *items = looks->layouts;
  int depth = xml->depth;
  if (!workbook_grow(looks->book, &items, &looks->layout_room, looks->layout_count,
                     sizeof(OdsPage))) {
    return;
  }
  looks->layouts = items;
  OdsPage *page = &looks->layouts[looks->layout_count++];
  Printing *printing = &page->printing;
  printing_start(printing);
  page->name = keep(looks->book, in_style(xml, "name"));
  /* The space above the header becomes that above the cells once the height of the
   * header is known. */
  while (xml_child(xml, depth)) {
    if (xml_is(xml, STYLE, "page-layout-properties")) {
      static const char *const sides[] = {"margin-top", "margin-bottom", "margin-left",
                                          "margin-right"};
      double all = ods_points(xml_get(xml, FO, "margin"), 0.7874 * 72);
      for (int at = 0; at < 4; at++) {
        printing->margins[at] = ods_points(xml_get(xml, FO, sides[at]), all);
      }
      printing->margins[4] = printing->margins[0];
      printing->margins[5] = printing->margins[1];
      const char *turn = in_style(xml, "print-orientation");
      const char *order = in_style(xml, "print-page-order");
      const char *center = in_style(xml, "table-centering");
      const char *scale = in_style(xml, "scale-to"), *print = in_style(xml, "print");
      const char *pages = in_style(xml, "scale-to-pages");
      const char *wide = in_style(xml, "scale-to-X"),
                 *high = in_style(xml, "scale-to-Y");
      wide = wide ? wide : xml_get(xml, ODS_GNUMERIC, "scale-to-X");
      high = high ? high : xml_get(xml, ODS_GNUMERIC, "scale-to-Y");
      page->gnumeric = xml_get(xml, ODS_GNUMERIC, "style-print") != NULL;
      double width = ods_points(xml_get(xml, FO, "page-width"), 0);
      double height = ods_points(xml_get(xml, FO, "page-height"), 0);
      printing->paper = ods_paper_name(width, height);
      printing->landscape = turn ? !strcmp(turn, "landscape") : width > height;
      printing->across = order && !strcmp(order, "ltr");
      bool both = center && !strcmp(center, "both");
      printing->centered = both || (center && !strcmp(center, "horizontal"));
      printing->middle = both || (center && !strcmp(center, "vertical"));
      printing->lines = print && strstr(print, "grid");
      printing->titles = print && strstr(print, "headers");
      printing->no_notes = print && !strstr(print, "annotations");
      if (scale) {
        char digits[16];
        size_t length = strcspn(scale, "%");
        if (length < sizeof digits) {
          memcpy(digits, scale, length);
          digits[length] = 0;
          double share = xml_number(digits, 100);
          printing->scale = share >= 1 && share <= 1000 ? (int64_t)share : 100;
        }
      }
      if (pages || wide || high) {
        printing->fits = true;
        printing->wide = xml_integer(wide, pages ? 1 : 0);
        printing->high = xml_integer(high ? high : pages, 0);
      }
    } else if (xml_is(xml, STYLE, "header-style")) {
      printing->margins[0] += read_edge(xml, "margin-bottom");
    } else if (xml_is(xml, STYLE, "footer-style")) {
      printing->margins[1] += read_edge(xml, "margin-top");
    }
  }
}

/* The text of a header with fields as in .gnumeric files. */
static void read_heading(XmlReader *xml, XmlText *out) {
  static const struct {
    const char *name, *field;
  } fields[] = {{"page-number", "&[PAGE]"}, {"page-count", "&[PAGES]"},
                {"date", "&[DATE]"},        {"time", "&[TIME]"},
                {"sheet-name", "&[TAB]"},   {"file-name", "&[FILE]"},
                {"title", "&[TITLE]"}};

  int depth = xml->depth;
  for (;;) {
    XmlEvent event = xml_next(xml);
    if (event == XML_END || event == XML_FAILED ||
        (event == XML_CLOSE && xml->depth < depth)) {
      return;
    }
    if (event == XML_TEXT) {
      xml_put_bytes(out, xml->text, xml->text_length);
    } else if (event == XML_OPEN) {
      bool field = false;
      if (xml_is(xml, TEXT, "p") && out->length) {
        xml_put(out, "\n");
      } else if (xml_is(xml, TEXT, "s")) {
        int64_t count = xml_integer(xml_get(xml, TEXT, "c"), 1);
        if (count > 0 && count <= 1000) {
          xml_put_spaces(out, (size_t)count);
        }
      }
      for (size_t at = 0; at < sizeof fields / sizeof *fields && !field; at++) {
        if (xml_is(xml, TEXT, fields[at].name)) {
          const char *shown = xml_get(xml, TEXT, "display");
          bool path = shown && !strcmp(shown, "path");
          xml_put(out, path ? "&[PATH]" : fields[at].field);
          field = true;
        }
      }
      if (field) {
        xml_skip(xml);
      }
    }
  }
}

/* 16.9 */
static void read_page(OdsLooks *looks, XmlReader *xml) {
  void *items = looks->pages;
  const char *layout = in_style(xml, "page-layout-name");
  int depth = xml->depth;
  if (!workbook_grow(looks->book, &items, &looks->page_room, looks->page_count,
                     sizeof(OdsPage))) {
    return;
  }
  looks->pages = items;
  OdsPage *page = &looks->pages[looks->page_count++];
  printing_start(&page->printing);
  for (int32_t at = 0; layout && at < looks->layout_count; at++) {
    if (looks->layouts[at].name && !strcmp(looks->layouts[at].name, layout)) {
      page->printing = looks->layouts[at].printing;
      page->gnumeric = looks->layouts[at].gnumeric;
    }
  }
  page->name = keep(looks->book, in_style(xml, "name"));
  while (xml_child(xml, depth)) {
    bool footer = xml_is(xml, STYLE, "footer");
    if (!footer && !xml_is(xml, STYLE, "header")) {
      continue;
    }
    if (!xml_true(in_style(xml, "display"), true)) {
      /* Without it the cells start at the margin. */
      page->printing.margins[footer] = page->printing.margins[4 + footer];
      page->printing.margins[4 + footer] = fmin(36, page->printing.margins[footer]);
      if (!page->gnumeric) {
        continue;
      }
    }
    XmlText parts[3] = {{NULL, 0, 0, false}, {NULL, 0, 0, false}, {NULL, 0, 0, false}};
    int inner = xml->depth;
    while (xml_child(xml, inner)) {
      int part = xml_is(xml, STYLE, "region-left")    ? 0
                 : xml_is(xml, STYLE, "region-right") ? 2
                                                      : 1;
      if (part == 1 && parts[1].length) {
        xml_put(&parts[1], "\n");
      }
      read_heading(xml, &parts[part]);
    }
    for (int at = 0; at < 3; at++) {
      page->printing.headings[at + (footer ? 3 : 0)] =
          parts[at].failed ? NULL : keep(looks->book, parts[at].text);
      xml_free(&parts[at]);
    }
  }
}

const Printing *ods_page(const OdsLooks *looks, const char *name) {
  for (int32_t at = 0; name && at < looks->page_count; at++) {
    if (looks->pages[at].name && !strcmp(looks->pages[at].name, name)) {
      return &looks->pages[at].printing;
    }
  }
  return NULL;
}

/* ----------------------------------------------------------------------- the lists */

static void read_format(OdsLooks *looks, XmlReader *xml) {
  const char *name = keep(looks->book, in_style(xml, "name"));
  XmlText code = {NULL, 0, 0, false};
  ods_read_format(looks, xml, &code);
  add_word(looks, &looks->formats, name,
           code.failed
               ? NULL
               : workbook_text(looks->book, code.text ? code.text : "", code.length));
  xml_free(&code);
}

void ods_read_styles(OdsLooks *looks, XmlReader *xml) {
  int depth = xml->depth;
  while (!looks->book->failed && xml_child(xml, depth)) {
    if (xml_is(xml, STYLE, "style") || xml_is(xml, STYLE, "default-style")) {
      read_style(looks, xml, xml_is(xml, STYLE, "default-style"));
    } else if (xml_is(xml, STYLE, "font-face")) {
      add_word(looks, &looks->fonts, keep(looks->book, in_style(xml, "name")),
               font_name(looks, xml_get(xml, SVG, "font-family")));
    } else if (xml->space == NUMBER) {
      read_format(looks, xml);
    }
  }
}

const char *ods_format(const OdsLooks *looks, const char *name) {
  for (int32_t at = name ? looks->formats.count : 0; at-- > 0;) {
    if (!strcmp(looks->formats.items[at].name, name)) {
      return looks->formats.items[at].value;
    }
  }
  return NULL;
}

void ods_read_looks(Package *package, OdsLooks *looks) {
  XmlReader *xml = package->xml;
  if (!package_open(package, "styles.xml", ods_spaces)) {
    return;
  }
  while (!looks->book->failed && xml_child(xml, 1)) {
    if (xml_is(xml, OFFICE, "styles") || xml_is(xml, OFFICE, "font-face-decls")) {
      ods_read_styles(looks, xml);
    } else if (xml_is(xml, OFFICE, "automatic-styles")) {
      /* The others here belong to headers and footers. */
      while (xml_child(xml, 2)) {
        if (xml_is(xml, STYLE, "page-layout")) {
          read_layout(looks, xml);
        } else if (xml->space == NUMBER) {
          /* LibreOffice puts some here that only the cells use. */
          read_format(looks, xml);
        }
      }
    } else if (xml_is(xml, OFFICE, "master-styles")) {
      while (xml_child(xml, 2)) {
        if (xml_is(xml, STYLE, "master-page")) {
          read_page(looks, xml);
        }
      }
    }
  }
}

void ods_free_looks(OdsLooks *looks) {
  free(looks->styles);
  free(looks->places);
  free(looks->formats.items);
  free(looks->fonts.items);
  free(looks->maps);
  free(looks->layouts);
  free(looks->pages);
}
