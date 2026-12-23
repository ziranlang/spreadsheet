#include "ods.h"

#include <stdio.h>

/* Number formats: elements after OpenDocument part 3, 16.29, on one side and codes such
 * as
 * #,##0.00;[Red]-0 on the other. */

static const struct {
  const char *name;
  uint32_t color;
} inks[] = {{"Black", 0x000000ff},  {"Blue", 0x0000ffff}, {"Green", 0x00ff00ff},
            {"Cyan", 0x00ffffff},   {"Red", 0xff0000ff},  {"Magenta", 0xff00ffff},
            {"Yellow", 0xffff00ff}, {"White", 0xffffffff}};

static const char *in_number(const XmlReader *xml, const char *name) {
  return xml_get(xml, NUMBER, name);
}

static int count_of(const char *text, int otherwise, int most) {
  int64_t count = xml_integer(text, otherwise);
  return count < 0 ? 0 : count > most ? most : (int)count;
}

static void repeat(XmlText *out, const char *text, int count) {
  while (count-- > 0) {
    xml_put(out, text);
  }
}

/* -------------------------------------------------------------------------- reading */

/* Text that a code shows as it is. DATES says that "." and "," mean nothing. */
static void put_literal(XmlText *out, const char *text, size_t length, bool dates) {
  bool plain = true;
  size_t letters = 0;
  for (size_t at = 0; at < length; at++) {
    letters += ((unsigned char)text[at] & 0xc0) != 0x80;
    plain = plain && text[at] && strchr(dates ? " -+/():'=.," : " -+():'=", text[at]);
  }
  if (plain) {
    xml_put_bytes(out, text, length);
  } else if (letters == 1 && text[0] != '"') {
    xml_put(out, "\\");
    xml_put_bytes(out, text, length);
  } else {
    xml_put(out, "\"");
    for (size_t at = 0; at < length; at++) {
      xml_put(out, text[at] == '"' ? "\"\\\"" : "");
      xml_put_bytes(out, text + at, 1);
    }
    xml_put(out, "\"");
  }
}

/* LibreOffice writes _) as a space and names the character whose width it has, with its
 * place in the text behind it when that is not the first one. */
static void read_text(XmlReader *xml, XmlText *out, bool percent, bool dates) {
  char widths[64], places[16] = {0};
  const char *names = xml_get(xml, LOEXT, "blank-width-char");
  size_t length, done = 0, count = 0;
  snprintf(widths, sizeof widths, "%.60s", names ? names : "");
  const char *text = xml_content(xml, &length);
  for (size_t at = 0; widths[at] && count < sizeof places;) {
    size_t place = 0;
    char letter = widths[at++];
    while (widths[at] >= '0' && widths[at] <= '9') {
      place = place * 10 + (size_t)(widths[at++] - '0');
    }
    if (text && place >= done && place < length && text[place] == ' ' &&
        (unsigned char)letter < 128) {
      put_literal(out, text + done, place - done, dates);
      xml_put(out, "_");
      xml_put_bytes(out, &letter, 1);
      done = place + 1;
    }
    count++;
  }
  while (text && done < length) {
    const char *sign = percent ? memchr(text + done, '%', length - done) : NULL;
    size_t end = sign ? (size_t)(sign - text) : length;
    put_literal(out, text + done, end - done, dates);
    xml_put(out, sign ? "%" : "");
    done = end + (sign != NULL);
  }
}

typedef struct {
  int place;
  char text[32];
} Embedded;

/* 18.313: number:number and its like. */
static void read_digits(XmlReader *xml, XmlText *out) {
  bool power = xml_is(xml, NUMBER, "scientific-number");
  const char *places = in_number(xml, "decimal-places");
  const char *least = in_number(xml, "min-decimal-places");
  const char *instead = in_number(xml, "decimal-replacement");
  int whole = count_of(in_number(xml, "min-integer-digits"), 1, 30);
  int blank = count_of(xml_get(xml, LOEXT, "max-blank-integer-digits"), 0, 30);
  int decimals = count_of(places, 0, 30);
  int needed = count_of(least, decimals, decimals);
  int exponent = count_of(in_number(xml, "min-exponent-digits"), 2, 10);
  int step = count_of(in_number(xml, "exponent-interval"), 1, 10);
  /* As Gnumeric says it. */
  step = xml_true(xml_get(xml, ODS_GNUMERIC, "engineering"), false) ? 3 : step;
  bool grouping = xml_true(in_number(xml, "grouping"), false);
  bool sign = xml_true(in_number(xml, "forced-exponent-sign"), true);
  double factor = xml_number(in_number(xml, "display-factor"), 1);
  Embedded texts[8];
  int count = 0, depth = xml->depth;
  char filler = '#', replaced[32] = "";
  if (instead && !strcmp(instead, " ")) {
    filler = '?';
  } else if (instead) {
    snprintf(replaced, sizeof replaced, "%s", instead);
  }
  needed = instead ? 0 : needed;
  while (xml_child(xml, depth)) {
    if (xml_is(xml, NUMBER, "embedded-text") && count < 8) {
      Embedded *embedded = &texts[count++];
      embedded->place = count_of(in_number(xml, "position"), 0, 30);
      size_t length;
      const char *text = xml_content(xml, &length);
      snprintf(embedded->text, sizeof embedded->text, "%.*s",
               (int)(length < 31 ? length : 31), text ? text : "");
    }
  }
  if (!power && !places && whole <= 1 && !grouping && !count && factor <= 1) {
    xml_put(out, "General");
    return;
  }
  int digits = whole > 1 ? whole : 1;
  digits = grouping && digits < 4 ? 4 : digits;
  digits = step > digits ? step : digits;
  digits = blank > digits ? blank : digits;
  for (int i = 0; i < count; i++) {
    digits = texts[i].place >= digits ? texts[i].place + 1 : digits;
  }
  for (int left = digits; left > 0; left--) {
    xml_put(out, left <= whole ? "0" : left <= blank ? "?" : "#");
    if (grouping && left > 1 && left % 3 == 1) {
      xml_put(out, ",");
    }
    for (int i = 0; i < count; i++) {
      if (texts[i].place == left - 1 && left > 1) {
        put_literal(out, texts[i].text, strlen(texts[i].text), false);
      }
    }
  }
  if (decimals && replaced[0]) {
    xml_put(out, ".");
    put_literal(out, replaced, strlen(replaced), false);
  } else if (decimals) {
    xml_put(out, ".");
    repeat(out, "0", needed);
    repeat(out, filler == '?' ? "?" : "#", decimals - needed);
  }
  if (power) {
    xml_put(out, sign ? "E+" : "E-");
    repeat(out, "0", exponent > 0 ? exponent : 1);
  }
  for (; factor >= 999.5; factor /= 1000) {
    xml_put(out, ",");
  }
}

static void read_fraction(XmlReader *xml, XmlText *out) {
  const char *whole = in_number(xml, "min-integer-digits");
  const char *fixed = in_number(xml, "denominator-value");
  int above = count_of(in_number(xml, "min-numerator-digits"), 1, 10);
  int below = count_of(in_number(xml, "min-denominator-digits"), 1, 10);
  below = count_of(xml_get(xml, ODS_GNUMERIC, "max-denominator-digits"), below, 10);
  int most = count_of(
      xml_get(xml, LOEXT, "max-numerator-digits"),
      xml_get(xml, ODS_GNUMERIC, "max-denominator-digits") ? below : above, 10);
  if (whole) {
    int digits = count_of(whole, 0, 30);
    repeat(out, digits ? "0" : "#", digits ? digits : 1);
    xml_put(out, " ");
  }
  repeat(out, "?", most > 0 ? most : 1);
  xml_put(out, "/");
  if (fixed && xml_integer(fixed, 0) > 0) {
    char text[16];
    snprintf(text, sizeof text, "%d", (int)(xml_integer(fixed, 1) % 1000000));
    xml_put(out, text);
  } else {
    repeat(out, "?", below > 0 ? below : 1);
  }
}

/* Parts of dates and times, 16.29.10. TOTAL says that hours go on after 24. */
static bool read_date(XmlReader *xml, XmlText *out, bool total) {
  static const struct {
    const char *name, *brief, *full;
  } parts[] = {{"year", "yy", "yyyy"}, {"month", "m", "mm"},
               {"day", "d", "dd"},     {"day-of-week", "ddd", "dddd"},
               {"hours", "h", "hh"},   {"minutes", "m", "mm"},
               {"seconds", "s", "ss"}, {"am-pm", "AM/PM", "AM/PM"}};

  const char *style = in_number(xml, "style");
  bool full = style && !strcmp(style, "long");
  for (int at = 0; at < 8; at++) {
    if (!xml_is(xml, NUMBER, parts[at].name)) {
      continue;
    }
    bool overflow = total && at >= 4 && at <= 6;
    int decimals = at == 6 ? count_of(in_number(xml, "decimal-places"), 0, 9) : 0;
    xml_put(out, overflow ? "[" : "");
    if (at == 1 && xml_true(in_number(xml, "textual"), false)) {
      xml_put(out, full ? "mmmm" : "mmm");
    } else {
      xml_put(out, full ? parts[at].full : parts[at].brief);
    }
    xml_put(out, overflow ? "]" : "");
    xml_put(out, decimals ? "." : "");
    repeat(out, "0", decimals);
    return overflow;
  }
  return false;
}

typedef struct {
  char condition[24];
  const char *code;
} Section;

/* Puts the codes of a style and of those its conditions name together, 16.3. */
static void join_sections(XmlText *out, const Section *sections, int count,
                          const char *last) {
  static const char *const usual[3][3] = {
      {">=0", "", ""}, {">0", "<0", ""}, {">0", "<0", "=0"}};
  bool same = count > 0;
  for (int at = 0; at < count; at++) {
    same = same && !strcmp(sections[at].condition, usual[count - 1][at]);
  }
  for (int at = 0; at < count; at++) {
    if (!same) {
      xml_put(out, "[");
      xml_put(out, sections[at].condition);
      xml_put(out, "]");
    }
    xml_put(out, sections[at].code);
    xml_put(out, ";");
  }
  xml_put(out, last);
}

void ods_read_format(const OdsLooks *looks, XmlReader *xml, XmlText *code) {
  bool dates = xml_is(xml, NUMBER, "date-style"),
       time = xml_is(xml, NUMBER, "time-style");
  bool percent = xml_is(xml, NUMBER, "percentage-style");
  bool total = time && !xml_true(in_number(xml, "truncate-on-overflow"), true);
  XmlText out = {NULL, 0, 0, false};
  Section sections[3];
  int count = 0, depth = xml->depth;
  int64_t magic = xml_integer(xml_get(xml, ODS_GNUMERIC, "format-magic"), 0);
  if (magic >= 0xf000 && magic <= 0xffff) {
    /* A date that follows the language of the reader. */
    char text[16];
    snprintf(text, sizeof text, "[$-%x]", (unsigned)magic);
    xml_put(&out, text);
  }
  size_t length;
  while (xml_child(xml, depth)) {
    if (xml_is(xml, NUMBER, "text")) {
      read_text(xml, &out, percent, dates || time);
    } else if (xml_is(xml, NUMBER, "number") ||
               xml_is(xml, NUMBER, "scientific-number")) {
      read_digits(xml, &out);
    } else if (xml_is(xml, NUMBER, "fraction")) {
      read_fraction(xml, &out);
    } else if (xml_is(xml, NUMBER, "currency-symbol")) {
      const char *text = xml_content(xml, &length);
      if (text && length == 1 && *text == '$') {
        xml_put(&out, "$");
      } else if (text && length) {
        xml_put(&out, "[$");
        xml_put_bytes(&out, text, length);
        xml_put(&out, "]");
      }
    } else if (xml_is(xml, NUMBER, "fill-character")) {
      const char *text = xml_content(xml, &length);
      if (text && length) {
        xml_put(&out, "*");
        xml_put_bytes(&out, text, length);
      }
    } else if (xml_is(xml, NUMBER, "text-content")) {
      xml_put(&out, "@");
    } else if (xml_is(xml, NUMBER, "boolean")) {
      xml_put(&out, "General");
    } else if (xml_is(xml, STYLE, "text-properties")) {
      uint32_t color = ods_color(xml_get(xml, FO, "color"), 0);
      for (size_t at = 0; at < sizeof inks / sizeof *inks; at++) {
        if (color == inks[at].color) {
          xml_put(&out, "[");
          xml_put(&out, inks[at].name);
          xml_put(&out, "]");
        }
      }
    } else if (xml_is(xml, STYLE, "map") && count < 3) {
      const char *condition = xml_get(xml, STYLE, "condition");
      const char *name = xml_get(xml, STYLE, "apply-style-name");
      const char *other = name ? ods_format(looks, name) : NULL;
      if (condition && !strncmp(condition, "value()", 7) && other) {
        Section *section = &sections[count++];
        snprintf(section->condition, sizeof section->condition, "%.20s", condition + 7);
        section->code = other;
      }
    } else if (dates || time) {
      const char *part = xml_get(xml, ODS_GNUMERIC, "truncate-on-overflow");
      total = total || (part && !xml_true(part, true));
      if (read_date(xml, &out, total)) {
        total = false;
      }
    }
  }
  out.failed = out.failed || xml->problem;
  if (!out.failed) {
    join_sections(code, sections, count, out.text ? out.text : "");
  }
  code->failed = code->failed || out.failed;
  xml_free(&out);
}

/* -------------------------------------------------------------------------- writing */

typedef enum {
  PART_TEXT,
  PART_DIGIT,
  PART_POINT,
  PART_COMMA,
  PART_POWER,
  PART_SLASH,
  PART_PERCENT,
  PART_CURRENCY,
  PART_BLANK,
  PART_FILL,
  PART_LETTERS,
  PART_TOTAL,
  PART_HALF,
  PART_CONTENT,
  PART_GENERAL
} PartKind;

/* A piece of a code. */
typedef struct {
  uint8_t kind;
  char letter;
  const char *text;
  size_t length;
} Part;

enum { PARTS = 128 };

typedef struct {
  Part parts[PARTS];
  int count;
  char condition[24];
  uint32_t color;
} Pieces;

static void add_part(Pieces *pieces, PartKind kind, const char *text, size_t length) {
  if (pieces->count < PARTS) {
    Part part = {(uint8_t)kind, length ? text[0] : 0, text, length};
    pieces->parts[pieces->count++] = part;
  }
}

static bool starts(const char *text, const char *end, const char *word) {
  for (; *word; text++, word++) {
    if (text == end || (*text | 32) != (*word | 32)) {
      return false;
    }
  }
  return true;
}

/* What stands in brackets: a color, a condition, a currency or a total of time. */
static void add_bracket(Pieces *pieces, const char *text, size_t length) {
  const char *end = text + length;
  char first = length ? (char)(text[0] | 32) : 0;
  size_t same = 0;
  while (same < length && (text[same] | 32) == first) {
    same++;
  }
  if (length && text[0] == '$') {
    const char *dash = memchr(text, '-', length);
    size_t symbol = dash ? (size_t)(dash - text) : length;
    if (symbol > 1) {
      add_part(pieces, PART_CURRENCY, text + 1, symbol - 1);
    }
  } else if (length && strchr("<>=", text[0])) {
    snprintf(pieces->condition, sizeof pieces->condition, "%.*s",
             (int)(length < 20 ? length : 20), text);
  } else if (same == length && (first == 'h' || first == 'm' || first == 's')) {
    add_part(pieces, PART_TOTAL, text, length);
  } else {
    for (size_t at = 0; at < sizeof inks / sizeof *inks; at++) {
      if (length == strlen(inks[at].name) && starts(text, end, inks[at].name)) {
        pieces->color = inks[at].color;
      }
    }
  }
}

static size_t letter_size(const char *text, const char *end) {
  size_t size = 1;
  while (text + size < end && ((unsigned char)text[size] & 0xc0) == 0x80) {
    size++;
  }
  return size;
}

static void take_apart(Pieces *pieces, const char *text, const char *end) {
  memset(pieces, 0, offsetof(Pieces, condition));
  pieces->condition[0] = 0;
  pieces->color = 0;
  pieces->count = 0;
  while (text < end) {
    size_t size = letter_size(text, end);
    char letter = (char)(*text | 32);
    if (*text == '"') {
      const char *close = memchr(text + 1, '"', (size_t)(end - text) - 1);
      close = close ? close : end;
      add_part(pieces, PART_TEXT, text + 1, (size_t)(close - text) - 1);
      size = (size_t)(close - text) + (close < end);
    } else if ((*text == '\\' || *text == '_' || *text == '*') && text + 1 < end) {
      size = letter_size(text + 1, end);
      add_part(pieces,
               *text == '\\'  ? PART_TEXT
               : *text == '_' ? PART_BLANK
                              : PART_FILL,
               text + 1, size);
      size++;
    } else if (*text == '[' && memchr(text, ']', (size_t)(end - text))) {
      const char *close = memchr(text, ']', (size_t)(end - text));
      add_bracket(pieces, text + 1, (size_t)(close - text) - 1);
      size = (size_t)(close - text) + 1;
    } else if (starts(text, end, "General")) {
      size = 7;
      add_part(pieces, PART_GENERAL, text, size);
    } else if (starts(text, end, "AM/PM") || starts(text, end, "A/P")) {
      size = letter == 'a' && (text[1] | 32) == 'm' ? 5 : 3;
      add_part(pieces, PART_HALF, text, size);
    } else if (strchr("0#?", *text)) {
      add_part(pieces, PART_DIGIT, text, 1);
    } else if ((*text == 'E' || *text == 'e') && text + 1 < end &&
               (text[1] == '+' || text[1] == '-')) {
      size = 2;
      add_part(pieces, PART_POWER, text, size);
    } else if (strchr("ymdhs", letter)) {
      while (text + size < end && (text[size] | 32) == letter) {
        size++;
      }
      add_part(pieces, PART_LETTERS, text, size);
      pieces->parts[pieces->count - 1].letter = letter;
    } else {
      add_part(pieces,
               *text == '.'   ? PART_POINT
               : *text == ',' ? PART_COMMA
               : *text == '/' ? PART_SLASH
               : *text == '%' ? PART_PERCENT
               : *text == '@' ? PART_CONTENT
               : *text == '$' ? PART_CURRENCY
                              : PART_TEXT,
               text, size);
    }
    text += size;
  }
}

static void write_text(XmlText *out, const char *text, size_t length) {
  static const char start[] = "<number:text>", end[] = "</number:text>";
  size_t at = out->length;
  /* The standard has room for one text in a place, so neighbours become one. */
  if (!out->failed && at > sizeof end &&
      !strcmp(out->text + at - (sizeof end - 1), end)) {
    at -= sizeof end - 1;
    size_t open = at;
    while (open && out->text[open] != '<') {
      open--;
    }
    if (!strncmp(out->text + open, start, sizeof start - 1)) {
      out->length = at;
      xml_put_text(out, text, length);
      xml_put(out, end);
      return;
    }
  }
  xml_put(out, "<number:text>");
  xml_put_text(out, text, length);
  xml_put(out, "</number:text>");
}

/* The digits from FIRST up to LAST with what stands between them. */
static void write_digits(XmlText *out, const Pieces *pieces, int first, int last) {
  int point = last, power = last, slash = last, end = last, commas = 0;
  int zeros = 0, blanks = 0, digits = 0, decimals = 0, needed = 0, exponent = 0;
  bool grouping = false, spaces = false, embedded = false;
  const Part *parts = pieces->parts;
  for (int at = last - 1; at >= first; at--) {
    point = parts[at].kind == PART_POINT ? at : point;
    power = parts[at].kind == PART_POWER ? at : power;
    slash = parts[at].kind == PART_SLASH ? at : slash;
  }
  if (slash < last) {
    int above = 0, below = 0, value = 0, gap = -1;
    for (int at = first; at < slash; at++) {
      gap = parts[at].kind == PART_TEXT ? at : gap;
    }
    for (int at = first; at < last; at++) {
      if (parts[at].kind == PART_DIGIT) {
        zeros += at < gap && parts[at].letter == '0';
        above += at > gap && at < slash;
        below += at > slash;
      } else if (at > slash && parts[at].letter >= '1' && parts[at].letter <= '9') {
        value = value * 10 + (parts[at].letter - '0');
      }
    }
    xml_put(out, "<number:fraction");
    if (gap >= 0) {
      xml_put_integer(out, "number:min-integer-digits", zeros);
    }
    xml_put_integer(out, "number:min-numerator-digits", above);
    if (value) {
      /* A zero in such a number was counted as a digit. */
      for (; below > 0; below--) {
        value *= 10;
      }
      xml_put_integer(out, "number:denominator-value", value);
      below = 1;
    }
    xml_put_integer(out, "number:min-denominator-digits", below);
    xml_put(out, "/>");
    return;
  }
  end = point < power ? point : power;
  for (int at = first; at < last; at++) {
    if (parts[at].kind == PART_DIGIT) {
      bool zero = parts[at].letter == '0';
      if (at < end) {
        /* Digits after a zero always show. */
        zeros += zero || zeros;
        blanks += parts[at].letter == '?' || blanks;
        digits++;
      } else if (at < power) {
        decimals++;
        needed = zero ? decimals : needed;
        spaces = spaces || parts[at].letter == '?';
      } else {
        exponent += zero;
      }
    }
  }
  for (int at = first, seen = 0; at < last; at++) {
    seen += parts[at].kind == PART_DIGIT;
    if (parts[at].kind == PART_COMMA) {
      grouping = grouping || (at < end && seen < digits);
      commas += seen >= digits;
    }
    embedded = embedded || (parts[at].kind == PART_TEXT && at < end && seen < digits);
  }
  xml_put(out, power < last ? "<number:scientific-number" : "<number:number");
  xml_put_integer(out, "number:decimal-places", decimals);
  xml_put_integer(out, "number:min-decimal-places", needed);
  xml_put_integer(out, "number:min-integer-digits", zeros);
  if (blanks > zeros) {
    xml_put_integer(out, "loext:max-blank-integer-digits", blanks);
  }
  if (spaces) {
    xml_put_attribute(out, "number:decimal-replacement", " ");
  }
  if (grouping) {
    xml_put_attribute(out, "number:grouping", "true");
  }
  if (commas > 0 && commas < 6) {
    xml_put_number(out, "number:display-factor", pow(1000, commas));
  }
  if (power < last) {
    xml_put_integer(out, "number:min-exponent-digits", exponent);
    xml_put_integer(out, "number:exponent-interval", digits > 1 ? digits : 1);
    xml_put_attribute(out, "number:forced-exponent-sign",
                      parts[power].text[1] == '+' ? "true" : "false");
  }
  xml_put(out, embedded ? ">" : "/>");
  for (int at = first, seen = 0; embedded && at < end; at++) {
    seen += parts[at].kind == PART_DIGIT;
    if (parts[at].kind == PART_TEXT && seen < digits) {
      xml_put(out, "<number:embedded-text");
      xml_put_integer(out, "number:position", digits - seen);
      xml_put(out, ">");
      xml_put_text(out, parts[at].text, parts[at].length);
      xml_put(out, "</number:embedded-text>");
    }
  }
  xml_put(out, !embedded      ? ""
               : power < last ? "</number:scientific-number>"
                              : "</number:number>");
}

/* Whether the m at AT stands for minutes: after hours or before seconds. */
static bool minutes(const Pieces *pieces, int at) {
  const Part *parts = pieces->parts;
  for (int before = at - 1; before >= 0; before--) {
    if (parts[before].kind == PART_LETTERS || parts[before].kind == PART_TOTAL) {
      if ((parts[before].letter | 32) == 'h') {
        return true;
      }
      break;
    }
  }
  for (int after = at + 1; after < pieces->count; after++) {
    if (parts[after].kind == PART_LETTERS || parts[after].kind == PART_TOTAL) {
      return (parts[after].letter | 32) == 's';
    }
  }
  return false;
}

/* Returns how many parts after AT belong to it. */
static int write_letters(XmlText *out, const Pieces *pieces, int at) {
  const Part *parts = pieces->parts, *part = &parts[at];
  char letter = (char)(part->letter | 32);
  size_t length = part->length;
  bool week = letter == 'd' && length > 2, textual = false;
  int decimals = 0;
  const char *name = letter == 'y'   ? "year"
                     : letter == 'd' ? week ? "day-of-week" : "day"
                     : letter == 'h' ? "hours"
                     : letter == 's' ? "seconds"
                                     : "month";
  bool full = letter == 'y' ? length > 2 : week ? length > 3 : length > 1;
  if (letter == 'm' &&
      (part->kind == PART_TOTAL || (length < 3 && minutes(pieces, at)))) {
    name = "minutes";
  } else if (letter == 'm' && length > 2) {
    textual = true;
    full = length == 4;
  }
  xml_put(out, "<number:");
  xml_put(out, name);
  if (full) {
    xml_put_attribute(out, "number:style", "long");
  }
  if (textual) {
    xml_put_attribute(out, "number:textual", "true");
  }
  if (letter == 's' && at + 2 < pieces->count && parts[at + 1].kind == PART_POINT) {
    while (at + 2 + decimals < pieces->count &&
           parts[at + 2 + decimals].kind == PART_DIGIT) {
      decimals++;
    }
    if (decimals) {
      xml_put_integer(out, "number:decimal-places", decimals);
    }
  }
  xml_put(out, "/>");
  return decimals ? decimals + 1 : 0;
}

typedef struct {
  char name[80], condition[32];
} Map;

static void write_section(XmlText *out, const char *name, const Pieces *pieces,
                          const Map *maps, int map_count) {
  bool date = false, time = false, total = false, currency = false, percent = false;
  bool content = false;
  int first = pieces->count, last = 0;
  for (int at = 0; at < pieces->count; at++) {
    const Part *part = &pieces->parts[at];
    char letter = (char)(part->letter | 32);
    if (part->kind == PART_LETTERS) {
      bool clock = letter == 'h' || letter == 's' ||
                   (letter == 'm' && part->length < 3 && minutes(pieces, at));
      time = time || clock;
      date = date || !clock;
    }
    total = total || part->kind == PART_TOTAL;
    time = time || total || part->kind == PART_HALF;
    currency = currency || part->kind == PART_CURRENCY;
    percent = percent || part->kind == PART_PERCENT;
    content = content || part->kind == PART_CONTENT;
    if (part->kind == PART_DIGIT) {
      first = at < first ? at : first;
      last = at + 1;
    }
  }
  bool clocks = date || time;
  if (first < last && !clocks) {
    /* Commas after the digits divide by thousands, and .5 starts with the point. */
    while (last < pieces->count && pieces->parts[last].kind == PART_COMMA) {
      last++;
    }
    first -= first > 0 && pieces->parts[first - 1].kind == PART_POINT;
    /* The number under a fraction such as ?/16. */
    for (int at = first; at < pieces->count; at++) {
      const Part *part = &pieces->parts[at];
      if (part->kind == PART_SLASH) {
        while (at + 1 < pieces->count && (pieces->parts[at + 1].kind == PART_DIGIT ||
                                          (pieces->parts[at + 1].kind == PART_TEXT &&
                                           pieces->parts[at + 1].letter >= '1' &&
                                           pieces->parts[at + 1].letter <= '9'))) {
          last = ++at + 1;
        }
      }
    }
  }
  const char *kind = date       ? "date"
                     : time     ? "time"
                     : content  ? "text"
                     : percent  ? "percentage"
                     : currency ? "currency"
                                : "number";
  xml_put(out, "<number:");
  xml_put(out, kind);
  xml_put(out, "-style");
  xml_put_attribute(out, "style:name", name);
  if (total) {
    xml_put_attribute(out, "number:truncate-on-overflow", "false");
  }
  xml_put(out, ">");
  if (pieces->color) {
    char text[16];
    snprintf(text, sizeof text, "#%06x", (unsigned)(pieces->color >> 8));
    xml_put(out, "<style:text-properties");
    xml_put_attribute(out, "fo:color", text);
    xml_put(out, "/>");
  }
  for (int at = 0; at < pieces->count; at++) {
    const Part *part = &pieces->parts[at];
    if (at == first && first < last && !clocks) {
      write_digits(out, pieces, first, last);
      at = last - 1;
      continue;
    }
    switch (part->kind) {
    case PART_LETTERS:
    case PART_TOTAL:
      at += write_letters(out, pieces, at);
      break;
    case PART_HALF:
      xml_put(out, "<number:am-pm/>");
      break;
    case PART_CURRENCY:
      if (kind[0] == 'c') {
        xml_put(out, "<number:currency-symbol>");
        xml_put_text(out, part->text, part->length);
        xml_put(out, "</number:currency-symbol>");
      } else {
        write_text(out, part->text, part->length);
      }
      break;
    case PART_BLANK:
      xml_put(out, "<number:text");
      if (part->length == 1) {
        char width[2] = {part->letter, 0};
        xml_put_attribute(out, "loext:blank-width-char", width);
      }
      xml_put(out, "> </number:text>");
      break;
    case PART_FILL:
      xml_put(out, "<number:fill-character>");
      xml_put_text(out, part->text, part->length);
      xml_put(out, "</number:fill-character>");
      break;
    case PART_CONTENT:
      xml_put(out, "<number:text-content/>");
      break;
    case PART_GENERAL:
      xml_put(out, "<number:number number:min-integer-digits=\"1\"/>");
      break;
    default: {
      /* Neighbours in the same code make one text. */
      const char *start = part->text;
      size_t length = part->length;
      while (part->kind == PART_TEXT && at + 1 < pieces->count && at + 1 != first &&
             pieces->parts[at + 1].kind == PART_TEXT &&
             pieces->parts[at + 1].text == start + length) {
        length += pieces->parts[++at].length;
      }
      write_text(out, start, length);
    }
    }
  }
  if (!pieces->count) {
    xml_put(out, "<number:text/>");
  }
  for (int at = 0; at < map_count; at++) {
    xml_put(out, "<style:map");
    xml_put_attribute(out, "style:condition", maps[at].condition);
    xml_put_attribute(out, "style:apply-style-name", maps[at].name);
    xml_put(out, "/>");
  }
  xml_put(out, "</number:");
  xml_put(out, kind);
  xml_put(out, "-style>");
}

/* The end of a section: a ";" outside of quotes and brackets. */
static const char *section_end(const char *text) {
  char inside = 0;
  for (; *text && (inside || *text != ';'); text++) {
    if (!inside && *text == '\\' && text[1]) {
      text++;
    } else if (inside) {
      inside = *text == inside ? 0 : inside;
    } else if (*text == '"' || *text == '[') {
      inside = *text == '"' ? '"' : ']';
    }
  }
  return text;
}

void ods_write_format(XmlText *out, const char *name, const char *code) {
  static const char *const usual[3][3] = {
      {">=0", "", ""}, {">0", "<0", ""}, {">0", "<0", "=0"}};
  Pieces *pieces = malloc(sizeof *pieces);
  Map maps[3];
  int count = 1;
  if (!pieces) {
    out->failed = true;
    return;
  }
  for (const char *end = section_end(code); *end && count < 4;
       end = section_end(end + 1)) {
    count++;
  }
  for (int at = 0; at < count; at++) {
    const char *end = section_end(code);
    take_apart(pieces, code, end);
    if (at < count - 1) {
      snprintf(maps[at].name, sizeof maps[at].name, "%.60sP%d", name, at);
      snprintf(maps[at].condition, sizeof maps[at].condition, "value()%s",
               pieces->condition[0] ? pieces->condition : usual[count - 2][at]);
      write_section(out, maps[at].name, pieces, NULL, 0);
    } else {
      write_section(out, name, pieces, maps, count - 1);
    }
    code = end + (*end != 0);
  }
  free(pieces);
}
