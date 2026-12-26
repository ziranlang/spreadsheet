#include "xlsx.h"

#include <stdio.h>

/* Fonts, fills, borders, number formats and colors of .xlsx files, ECMA-376 part 1,
 * 18.8. */

static const char *attribute(const Package *package, const char *name) {
  return xml_get(package->xml, XML_NONE, name);
}

static bool named(const Package *package, const char *name) {
  return xml_is(package->xml, MAIN, name);
}

/* -------------------------------------------------------------------------- colors */

/* 18.8.27. The first eight stand twice. */
static const uint32_t palette[56] = {
    0x000000, 0xffffff, 0xff0000, 0x00ff00, 0x0000ff, 0xffff00, 0xff00ff, 0x00ffff,
    0x800000, 0x008000, 0x000080, 0x808000, 0x800080, 0x008080, 0xc0c0c0, 0x808080,
    0x9999ff, 0x993366, 0xffffcc, 0xccffff, 0x660066, 0xff8080, 0x0066cc, 0xccccff,
    0x000080, 0xff00ff, 0xffff00, 0x00ffff, 0x800080, 0x800000, 0x008080, 0x0000ff,
    0x00ccff, 0xccffff, 0xccffcc, 0xffff99, 0x99ccff, 0xff99cc, 0xcc99ff, 0xffcc99,
    0x3366ff, 0x33cccc, 0x99cc00, 0xffcc00, 0xff9900, 0xff6600, 0x666699, 0x969696,
    0x003366, 0x339966, 0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333};

/* What files without a theme mean: the colors of the first one that Office had. */
static const uint32_t theme_colors[12] = {0x000000, 0xffffff, 0x1f497d, 0xeeece1,
                                          0x4f81bd, 0xc0504d, 0x9bbb59, 0x8064a2,
                                          0x4bacc6, 0xf79646, 0x0000ff, 0x800080};

/* Six hexadecimal digits, or eight that start with the opacity. */
static bool read_digits(const char *text, uint32_t *color) {
  uint32_t value = 0;
  size_t length = text ? strlen(text) : 0;
  if (length != 6 && length != 8) {
    return false;
  }
  for (; *text; text++) {
    char letter = *text;
    int digit =
        letter >= '0' && letter <= '9' ? letter - '0' : (letter | 32) - 'a' + 10;
    if (digit < 0 || digit > 15) {
      return false;
    }
    value = value << 4 | (uint32_t)digit;
  }
  *color = value & 0xffffff;
  return true;
}

static double channel(double low, double high, double hue) {
  hue = hue < 0 ? hue + 1 : hue > 1 ? hue - 1 : hue;
  return hue < 1.0 / 6   ? low + (high - low) * 6 * hue
         : hue < 0.5     ? high
         : hue < 2.0 / 3 ? low + (high - low) * (2.0 / 3 - hue) * 6
                         : low;
}

/* Multiplies the lightness of a color, adds to it and multiplies how strong the color
 * is. The way between the two color models is the usual one of Smith, Color Gamut
 * Transform Pairs (1978). */
static uint32_t shaded(uint32_t color, double times, double plus, double strong) {
  double red = (color >> 16) / 255.0, green = (color >> 8 & 255) / 255.0;
  double blue = (color & 255) / 255.0;
  double most = fmax(red, fmax(green, blue)), least = fmin(red, fmin(green, blue));
  double light = (most + least) / 2, width = most - least, hue = 0, strength = 0;
  if (width > 0) {
    strength = light > 0.5 ? width / (2 - most - least) : width / (most + least);
    hue = most == red     ? (green - blue) / width + (green < blue ? 6 : 0)
          : most == green ? (blue - red) / width + 2
                          : (red - green) / width + 4;
    hue /= 6;
  }
  light = fmax(0, fmin(light * times + plus, 1));
  strength = fmax(0, fmin(strength * strong, 1));
  double high =
      light < 0.5 ? light * (1 + strength) : light + strength - light * strength;
  double low = 2 * light - high;
  return (uint32_t)floor(channel(low, high, hue + 1.0 / 3) * 255 + 0.5) << 16 |
         (uint32_t)floor(channel(low, high, hue) * 255 + 0.5) << 8 |
         (uint32_t)floor(channel(low, high, hue - 1.0 / 3) * 255 + 0.5);
}

/* 18.8.19: a tint makes a color lighter or darker by its lightness. */
uint32_t xlsx_tinted(uint32_t color, double tint) {
  if (!(tint >= -1 && tint <= 1) || tint == 0) {
    return color;
  }
  return tint < 0 ? shaded(color, 1 + tint, 0, 1) : shaded(color, 1 - tint, tint, 1);
}

uint32_t xlsx_drawing_color(XmlReader *xml, const XlsxLooks *looks) {
  /* 20.1.10.54, in the order of the theme. The first four have two names. */
  static const char *const names[] = {"dk1",     "lt1",     "dk2",     "lt2",
                                      "accent1", "accent2", "accent3", "accent4",
                                      "accent5", "accent6", "hlink",   "folHlink",
                                      "tx1",     "bg1",     "tx2",     "bg2"};
  uint32_t result = 0;
  int depth = xml->depth;
  while (xml_child(xml, depth)) {
    const char *value = xml_get(xml, XML_NONE, "val");
    uint32_t color = 0;
    bool known = false;
    if (xml_is(xml, DRAWING, "srgbClr")) {
      known = read_digits(value, &color);
    } else if (xml_is(xml, DRAWING, "sysClr")) {
      known = read_digits(xml_get(xml, XML_NONE, "lastClr"), &color);
    } else if (xml_is(xml, DRAWING, "schemeClr")) {
      for (int at = 0; value && at < 16; at++) {
        if (!strcmp(names[at], value)) {
          color = looks->theme[at % 12];
          known = true;
        }
      }
    }
    double times = 1, plus = 0, strong = 1;
    int inner = xml->depth;
    while (xml_child(xml, inner)) {
      double part = (double)xml_integer(xml_get(xml, XML_NONE, "val"), 0) / 100000;
      if (xml_is(xml, DRAWING, "lumMod") || xml_is(xml, DRAWING, "shade")) {
        times *= part;
      } else if (xml_is(xml, DRAWING, "lumOff")) {
        plus += part;
      } else if (xml_is(xml, DRAWING, "tint")) {
        times *= part;
        plus += 1 - part;
      } else if (xml_is(xml, DRAWING, "satMod")) {
        strong *= part;
      }
    }
    if (known) {
      bool same = times == 1 && plus == 0 && strong == 1;
      result = (same ? color : shaded(color, times, plus, strong)) << 8 | 0xff;
    }
  }
  return result;
}

uint32_t xlsx_color(const Package *package, const XlsxLooks *looks,
                    uint32_t otherwise) {
  /* Light and dark stand the other way round than in the theme itself. */
  static const uint8_t order[12] = {1, 0, 3, 2, 4, 5, 6, 7, 8, 9, 10, 11};
  int64_t theme = xml_integer(attribute(package, "theme"), -1);
  int64_t index = xml_integer(attribute(package, "indexed"), -1);
  uint32_t color;
  if (theme >= 0 && theme < 12) {
    color = looks->theme[order[theme]];
  } else if (index >= 0 && index < 64) {
    color = looks->palette[index];
  } else if (!read_digits(attribute(package, "rgb"), &color)) {
    return otherwise;
  }
  return xlsx_tinted(color, xml_number(attribute(package, "tint"), 0)) << 8 | 0xff;
}

/* 20.1.6.2. The twelve colors follow each other in this order. */
static void read_theme(Package *package, const char *name, XlsxLooks *looks) {
  if (!package_open(package, name, xlsx_spaces)) {
    return;
  }
  XmlReader *xml = package->xml;
  while (xml_child(xml, 1)) {
    if (!xml_is(xml, DRAWING, "themeElements")) {
      continue;
    }
    while (xml_child(xml, 2)) {
      if (!xml_is(xml, DRAWING, "clrScheme")) {
        continue;
      }
      for (int at = 0; xml_child(xml, 3); at++) {
        while (xml_child(xml, 4)) {
          const char *text = attribute(package, "lastClr");
          text = text ? text : attribute(package, "val");
          if (at < 12) {
            read_digits(text, &looks->theme[at]);
          }
        }
      }
    }
  }
}

/* ------------------------------------------------------------------- number formats */

/* 18.8.30. The money formats stand only in files that do not define their own. */
static const struct {
  int id;
  const char *code;
} codes[] = {{0, "General"},
             {1, "0"},
             {2, "0.00"},
             {3, "#,##0"},
             {4, "#,##0.00"},
             {5, "\"$\"#,##0_);(\"$\"#,##0)"},
             {6, "\"$\"#,##0_);[Red](\"$\"#,##0)"},
             {7, "\"$\"#,##0.00_);(\"$\"#,##0.00)"},
             {8, "\"$\"#,##0.00_);[Red](\"$\"#,##0.00)"},
             {9, "0%"},
             {10, "0.00%"},
             {11, "0.00E+00"},
             {12, "# ?/?"},
             {13, "# ?\?/?\?"},
             {14, "m/d/yyyy"},
             {15, "d-mmm-yy"},
             {16, "d-mmm"},
             {17, "mmm-yy"},
             {18, "h:mm AM/PM"},
             {19, "h:mm:ss AM/PM"},
             {20, "h:mm"},
             {21, "h:mm:ss"},
             {22, "m/d/yy h:mm"},
             {37, "#,##0 ;(#,##0)"},
             {38, "#,##0 ;[Red](#,##0)"},
             {39, "#,##0.00;(#,##0.00)"},
             {40, "#,##0.00;[Red](#,##0.00)"},
             {41, "_(* #,##0_);_(* (#,##0);_(* \"-\"_);_(@_)"},
             {42, "_(\"$\"* #,##0_);_(\"$\"* (#,##0);_(\"$\"* \"-\"_);_(@_)"},
             {43, "_(* #,##0.00_);_(* (#,##0.00);_(* \"-\"??_);_(@_)"},
             {44, "_(\"$\"* #,##0.00_);_(\"$\"* (#,##0.00);_(\"$\"* \"-\"??_);_(@_)"},
             {45, "mm:ss"},
             {46, "[h]:mm:ss"},
             {47, "mmss.0"},
             {48, "##0.0E+0"},
             {49, "@"}};

typedef struct {
  int64_t id;
  const char *code;
} Code;

/* Lists of styles.xml that the cell formats point into. Each look holds only what its
 * list is about. */
typedef struct {
  WorkbookLook *items;
  int32_t count, room;
} Parts;

typedef struct {
  Package *package;
  Workbook *book;
  XlsxLooks *looks;
  Code *codes;
  int32_t code_count, code_room;
  Parts fonts, fills, borders;
} Reader;

static const char *format_code(const Reader *reader, int64_t id) {
  for (int32_t at = 0; at < reader->code_count; at++) {
    if (reader->codes[at].id == id) {
      return reader->codes[at].code;
    }
  }
  for (size_t at = 0; at < sizeof codes / sizeof *codes; at++) {
    if (codes[at].id == id) {
      return codes[at].code;
    }
  }
  return "General";
}

/* ------------------------------------------------------------------------- the parts
 */

static bool toggled(const Package *package) {
  return xml_true(attribute(package, "val"), true);
}

/* 18.8.22 */
static unsigned read_font(Reader *reader, WorkbookLook *look) {
  unsigned specified = 0;
  const Package *package = reader->package;
  int depth = package->xml->depth;
  while (xml_child(package->xml, depth)) {
    const char *value = attribute(package, "val");
    if (named(package, "name") && value && *value) {
      look->font = workbook_text(reader->book, value, strlen(value));
      specified |= CHANGE_FONT;
    } else if (named(package, "sz")) {
      double size = xml_number(value, look->size);
      look->size = size >= 1 && size <= 1000 ? size : look->size;
    } else if (named(package, "b")) {
      look->bold = toggled(package);
      specified |= CHANGE_BOLD;
    } else if (named(package, "i")) {
      look->italic = toggled(package);
      specified |= CHANGE_ITALIC;
    } else if (named(package, "strike")) {
      look->strike = toggled(package);
      specified |= CHANGE_STRIKE;
    } else if (named(package, "u")) {
      static const char *const words[] = {"none", "single", "double",
                                          "singleAccounting", "doubleAccounting"};
      look->underline = 1;
      for (uint8_t at = 0; value && at < 5; at++) {
        look->underline = strcmp(words[at], value) ? look->underline : at;
      }
    } else if (named(package, "vertAlign") && value) {
      look->script = !strcmp(value, "superscript") ? 1
                     : !strcmp(value, "subscript") ? -1
                                                   : 0;
    } else if (named(package, "color")) {
      uint32_t color = xlsx_color(package, reader->looks, 0);
      look->ink = color ? color : look->ink;
      look->has_ink = color != 0 && color != 0x000000ff;
    }
  }
  return specified;
}

/* The numbers that .gnumeric files give the patterns of 18.18.55. */
static const char *const patterns[] = {
    "none",      "solid",    "darkGray",       "mediumGray",      "lightGray",
    "gray125",   "gray0625", "darkHorizontal", "darkVertical",    "darkUp",
    "darkDown",  "darkGrid", "darkTrellis",    "lightHorizontal", "lightVertical",
    "lightDown", "lightUp",  "lightGrid",      "lightTrellis"};

/* 18.8.20. A solid fill of a cell shows its foreground, one of a condition its
 * background. */
static void read_fill(Reader *reader, WorkbookLook *look, bool condition) {
  const Package *package = reader->package;
  int depth = package->xml->depth;
  while (xml_child(package->xml, depth)) {
    int inner = package->xml->depth;
    if (named(package, "gradientFill")) {
      /* One color stands for the whole gradient. */
      while (xml_child(package->xml, inner)) {
        if (named(package, "stop") && xml_child(package->xml, inner + 1)) {
          look->fill = xlsx_color(package, reader->looks, look->fill);
          look->pattern = 1;
        }
      }
    } else if (named(package, "patternFill")) {
      const char *type = attribute(package, "patternType");
      uint32_t front = 0x000000ff, back = 0xffffffff;
      bool has_front = false, has_back = false;
      look->pattern = condition ? 1 : 0;
      for (uint8_t at = 0; type && at < sizeof patterns / sizeof *patterns; at++) {
        look->pattern = strcmp(patterns[at], type) ? look->pattern : at;
      }
      while (xml_child(package->xml, inner)) {
        if (named(package, "fgColor")) {
          front = xlsx_color(package, reader->looks, front);
          has_front = true;
        } else if (named(package, "bgColor")) {
          back = xlsx_color(package, reader->looks, back);
          has_back = true;
        }
      }
      bool swap =
          look->pattern == 1 && (condition ? !has_back && has_front : has_front);
      look->fill = !look->pattern ? 0xffffffff : swap ? front : back;
      look->pattern_color = look->pattern > 1 && front != 0x000000ff ? front : 0;
    }
  }
  look->has_fill = look->pattern != 0;
}

/* 18.8.4 */
static void read_border(Reader *reader, WorkbookLook *look, TableFormat *table) {
  static const struct {
    const char *name;
    int side, other;
  } sides[] = {{"top", WORKBOOK_TOP, -1},
               {"bottom", WORKBOOK_BOTTOM, -1},
               {"left", WORKBOOK_LEFT, -1},
               {"right", WORKBOOK_RIGHT, -1},
               {"start", WORKBOOK_LEFT, -1},
               {"end", WORKBOOK_RIGHT, -1},
               {"diagonal", WORKBOOK_DIAGONAL, WORKBOOK_REVERSE_DIAGONAL}};

  /* The order of the numbers in WorkbookBorder. */
  static const char *const styles[] = {"none",
                                       "thin",
                                       "medium",
                                       "dashed",
                                       "dotted",
                                       "thick",
                                       "double",
                                       "hair",
                                       "mediumDashed",
                                       "dashDot",
                                       "mediumDashDot",
                                       "dashDotDot",
                                       "mediumDashDotDot",
                                       "slantDashDot"};
  const Package *package = reader->package;
  int depth = package->xml->depth;
  bool up = xml_true(attribute(package, "diagonalUp"), false);
  bool down = xml_true(attribute(package, "diagonalDown"), false);
  while (xml_child(package->xml, depth)) {
    const char *style = attribute(package, "style");
    WorkbookBorder border = {0, 0x000000ff};
    bool horizontal = named(package, "horizontal");
    bool vertical = named(package, "vertical");
    bool clear = style && !strcmp(style, "none");
    int side = -1, other = -1, inner = package->xml->depth;
    for (size_t at = 0; at < sizeof sides / sizeof *sides; at++) {
      if (named(package, sides[at].name)) {
        side = sides[at].side;
        other = sides[at].other;
      }
    }
    for (uint8_t at = 0; style && at < sizeof styles / sizeof *styles; at++) {
      border.style = strcmp(styles[at], style) ? border.style : at;
    }
    while (xml_child(package->xml, inner)) {
      if (named(package, "color")) {
        border.color = xlsx_color(package, reader->looks, border.color);
      }
    }
    if (table) {
      if (horizontal) {
        table->horizontal = border;
      }
      if (vertical) {
        table->vertical = border;
      }
      int edge = horizontal ? WORKBOOK_BORDERS : vertical ? WORKBOOK_BORDERS + 1 : side;
      if (clear && edge >= 0) {
        table->cleared_edges |= 1u << edge;
      }
    }
    if (side >= 0 && border.style && (other < 0 || up)) {
      look->borders[side] = border;
    }
    if (other >= 0 && border.style && down) {
      look->borders[other] = border;
    }
  }
}

/* 18.8.1 */
static void read_alignment(const Package *package, WorkbookLook *look) {
  static const struct {
    const char *word;
    uint8_t align;
  } aligns[] = {{"general", WORKBOOK_ALIGN_GENERAL},
                {"left", WORKBOOK_ALIGN_LEFT},
                {"center", WORKBOOK_ALIGN_CENTER},
                {"right", WORKBOOK_ALIGN_RIGHT},
                {"fill", WORKBOOK_ALIGN_FILL},
                {"justify", WORKBOOK_ALIGN_JUSTIFY},
                {"centerContinuous", WORKBOOK_ALIGN_ACROSS},
                {"distributed", WORKBOOK_ALIGN_DISTRIBUTED}},
    verticals[] = {{"top", WORKBOOK_VERTICAL_TOP},
                   {"center", WORKBOOK_VERTICAL_MIDDLE},
                   {"bottom", WORKBOOK_VERTICAL_BOTTOM},
                   {"justify", WORKBOOK_VERTICAL_JUSTIFY},
                   {"distributed", WORKBOOK_VERTICAL_DISTRIBUTED}};

  const char *align = attribute(package, "horizontal");
  const char *vertical = attribute(package, "vertical");
  for (size_t at = 0; align && at < sizeof aligns / sizeof *aligns; at++) {
    look->align = strcmp(aligns[at].word, align) ? look->align : aligns[at].align;
  }
  for (size_t at = 0; vertical && at < sizeof verticals / sizeof *verticals; at++) {
    look->vertical =
        strcmp(verticals[at].word, vertical) ? look->vertical : verticals[at].align;
  }
  look->wrap = xml_true(attribute(package, "wrapText"), false);
  look->shrink = xml_true(attribute(package, "shrinkToFit"), false);
  int64_t indent = xml_integer(attribute(package, "indent"), 0);
  look->indent = indent > 0 && indent <= 250 ? (int16_t)indent : 0;
  /* Up to 90 the text rises, above it falls. 255 stacks its letters. */
  int64_t turn = xml_integer(attribute(package, "textRotation"), 0);
  look->rotation = turn == 255                ? -1
                   : turn > 0 && turn <= 90   ? (int16_t)turn
                   : turn > 90 && turn <= 180 ? (int16_t)(450 - turn)
                                              : 0;
}

static void read_protection(const Package *package, WorkbookLook *look) {
  look->unlocked = !xml_true(attribute(package, "locked"), true);
  look->hidden = xml_true(attribute(package, "hidden"), false);
}

/* ------------------------------------------------------------------------- the lists
 */

static WorkbookLook *add_part(Reader *reader, Parts *parts) {
  void *items = parts->items;
  bool room = workbook_grow(reader->book, &items, &parts->room, parts->count,
                            sizeof(WorkbookLook));
  parts->items = items;
  if (!room) {
    return NULL;
  }
  parts->items[parts->count] = reader->book->plain;
  return &parts->items[parts->count++];
}

static const WorkbookLook *part_at(const Parts *parts, const char *index) {
  int64_t at = xml_integer(index, 0);
  return at >= 0 && at < parts->count ? &parts->items[at] : NULL;
}

/* 18.8.45: one cell format. */
static void read_look(Reader *reader) {
  const Package *package = reader->package;
  XlsxLooks *looks = reader->looks;
  WorkbookLook look = reader->book->plain;
  const WorkbookLook *font = part_at(&reader->fonts, attribute(package, "fontId"));
  const WorkbookLook *fill = part_at(&reader->fills, attribute(package, "fillId"));
  const WorkbookLook *border =
      part_at(&reader->borders, attribute(package, "borderId"));
  if (font) {
    look = *font;
  }
  if (fill) {
    look.fill = fill->fill;
    look.has_fill = fill->has_fill;
    look.pattern = fill->pattern;
    look.pattern_color = fill->pattern_color;
  }
  if (border) {
    memcpy(look.borders, border->borders, sizeof look.borders);
  }
  look.format = format_code(reader, xml_integer(attribute(package, "numFmtId"), 0));
  int depth = package->xml->depth;
  while (xml_child(package->xml, depth)) {
    if (named(package, "alignment")) {
      read_alignment(package, &look);
    } else if (named(package, "protection")) {
      read_protection(package, &look);
    }
  }
  void *items = looks->looks;
  if (workbook_grow(reader->book, &items, &looks->look_room, looks->look_count,
                    sizeof *looks->looks)) {
    looks->looks = items;
    looks->looks[looks->look_count++] = workbook_keep_look(reader->book, &look);
  }
}

/* 18.8.14: what a condition changes, and nothing else. */
static void read_overlay(Reader *reader) {
  const Package *package = reader->package;
  XlsxLooks *looks = reader->looks;
  WorkbookLook look = reader->book->plain;
  XmlText start = {NULL, 0, 0, false};
  unsigned changes = 0;
  TableFormat table = {0};
  int depth = package->xml->depth;
  while (xml_child(package->xml, depth)) {
    if (named(package, "font")) {
      /* Marks that no font has, to tell what is there. */
      look.ink = 0;
      look.underline = 9;
      look.script = 9;
      look.size = -1;
      table.changes = read_font(reader, &look);
      changes |= (look.ink ? CHANGE_INK : 0) | (look.size > 0 ? CHANGE_SIZE : 0) |
                 (look.bold ? CHANGE_BOLD : 0) | (look.italic ? CHANGE_ITALIC : 0) |
                 (look.underline != 9 ? CHANGE_UNDERLINE : 0) |
                 (look.strike ? CHANGE_STRIKE : 0) |
                 (look.script != 9 ? CHANGE_SCRIPT : 0);
    } else if (named(package, "fill")) {
      read_fill(reader, &look, true);
      changes |= CHANGE_FILL;
    } else if (named(package, "border")) {
      read_border(reader, &look, &table);
      changes |= CHANGE_BORDERS;
    } else if (named(package, "numFmt")) {
      const char *code = attribute(package, "formatCode");
      if (code && *code) {
        look.format = workbook_text(reader->book, code, strlen(code));
        changes |= CHANGE_FORMAT;
      }
    }
  }
  gnumeric_put_changes(&start, &look, changes);
  void *items = looks->overlays;
  if (!start.failed && workbook_grow(reader->book, &items, &looks->overlay_room,
                                     looks->overlay_count, sizeof *looks->overlays)) {
    looks->overlays = items;
    void *filters = looks->filters;
    if (!workbook_grow(reader->book, &filters, &looks->filter_room,
                       looks->overlay_count, sizeof *looks->filters)) {
      xml_free(&start);
      return;
    }
    looks->filters = filters;
    void *formats = looks->formats;
    if (!workbook_grow(reader->book, &formats, &looks->format_room,
                       looks->overlay_count, sizeof *looks->formats)) {
      xml_free(&start);
      return;
    }
    looks->formats = formats;
    table.look = look;
    table.changes |= changes;
    looks->formats[looks->overlay_count] = table;
    looks->filters[looks->overlay_count] = (struct FilterColors){
        changes & CHANGE_FILL ? look.fill : 0, changes & CHANGE_INK ? look.ink : 0};
    looks->overlays[looks->overlay_count++] =
        workbook_text(reader->book, start.text, start.length);
  }
  xml_free(&start);
}

static void read_code(Reader *reader) {
  const char *code = attribute(reader->package, "formatCode");
  void *items = reader->codes;
  if (code && workbook_grow(reader->book, &items, &reader->code_room,
                            reader->code_count, sizeof *reader->codes)) {
    reader->codes = items;
    Code item = {xml_integer(attribute(reader->package, "numFmtId"), -1),
                 workbook_text(reader->book, code, strlen(code))};
    if (item.code) {
      reader->codes[reader->code_count++] = item;
    }
  }
}

/* 18.8.27: colors that take the place of the usual ones. They stand at the end of the
 * file, so they are read first. */
static void read_palette(Package *package, const char *name, XlsxLooks *looks) {
  if (!package_open(package, name, xlsx_spaces)) {
    return;
  }
  while (xml_child(package->xml, 1)) {
    bool colors = named(package, "colors");
    while (colors && xml_child(package->xml, 2)) {
      bool palette = named(package, "indexedColors");
      for (int at = 0; palette && xml_child(package->xml, 3); at++) {
        uint32_t color;
        if (at < 64 && read_digits(attribute(package, "rgb"), &color)) {
          looks->palette[at] = color;
        }
      }
    }
  }
}

bool xlsx_read_looks(Package *package, const char *theme, const char *styles,
                     XlsxLooks *looks) {
  Reader reader;
  memset(&reader, 0, sizeof reader);
  reader.package = package;
  reader.book = package->book;
  reader.looks = looks;
  memcpy(looks->theme, theme_colors, sizeof looks->theme);
  for (int at = 0; at < 64; at++) {
    looks->palette[at] = palette[at < 8 ? at : at - 8];
  }
  if (theme) {
    read_theme(package, theme, looks);
  }
  if (!styles) {
    return true;
  }
  read_palette(package, styles, looks);
  if (package_open(package, styles, xlsx_spaces)) {
    XmlReader *xml = package->xml;
    while (xml_child(xml, 1)) {
      if (named(package, "tableStyles")) {
        xlsx_read_table_styles(package, looks);
        continue;
      }
      const char *list = named(package, "numFmts")   ? "numFmt"
                         : named(package, "fonts")   ? "font"
                         : named(package, "fills")   ? "fill"
                         : named(package, "borders") ? "border"
                         : named(package, "cellXfs") ? "xf"
                         : named(package, "dxfs")    ? "dxf"
                                                     : NULL;
      while (list && xml_child(xml, 2)) {
        WorkbookLook *part = NULL;
        if (!named(package, list)) {
          continue;
        }
        if (!strcmp(list, "numFmt")) {
          read_code(&reader);
        } else if (!strcmp(list, "xf")) {
          read_look(&reader);
        } else if (!strcmp(list, "dxf")) {
          read_overlay(&reader);
        } else if (!strcmp(list, "font")) {
          part = add_part(&reader, &reader.fonts);
          if (part) {
            /* What a font leaves out is as in the usual one, which comes first. */
            part->font = reader.fonts.items[0].font;
            part->size = reader.fonts.items[0].size;
            read_font(&reader, part);
          }
        } else if (!strcmp(list, "fill")) {
          part = add_part(&reader, &reader.fills);
          if (part) {
            read_fill(&reader, part, false);
          }
        } else {
          part = add_part(&reader, &reader.borders);
          if (part) {
            read_border(&reader, part, NULL);
          }
        }
      }
    }
  }
  free(reader.codes);
  free(reader.fonts.items);
  free(reader.fills.items);
  free(reader.borders.items);
  return !package->book->failed && !package->xml->problem;
}

void xlsx_free_looks(XlsxLooks *looks) {
  free(looks->looks);
  free(looks->overlays);
  free(looks->filters);
  free(looks->formats);
}
