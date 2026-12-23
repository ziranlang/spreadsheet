#include "ods.h"

#include <stdio.h>

/* Formulas of .ods files after OpenDocument part 4, section 5. References stand in
 * brackets, as in [.A1], [$Data.B2:.C3] and [.A:.B], ";" separates arguments and
 * columns of a list, "|" its rows, "~" joins areas and "!" is what they share. */

enum { LEVELS = FORMULA_DEPTH_LIMIT + 8 };

/* What is known about a pair of parentheses or braces, as places in the output. */
typedef struct {
  /* Where the current argument starts and where the name of the function ends. */
  size_t argument, name;
  /* The first and the last operand of a power. */
  size_t first, last;
  int arguments, open;
  char kind;
  /* The name needs a look at the arguments. */
  char special;
  bool fresh, power, joined, begun;
} Level;

typedef struct {
  Workbook *book;
  XmlText *out;
  const char *text;
  size_t length, at;
} Source;

typedef struct {
  Workbook *book;
  XmlText *out;
  const char *text;
  size_t length, at;
  int depth;
  /* An operand comes next, so "-" is a sign. */
  bool waiting;
  Level levels[LEVELS];
} Scan;

static void insert(XmlText *out, size_t at, const char *text) {
  size_t length = strlen(text), before = out->length;
  xml_put(out, text);
  if (!out->failed && at < before) {
    memmove(out->text + at + length, out->text + at, before - at);
    memcpy(out->text + at, text, length);
  }
}

static bool enter(Scan *scan, char kind, char special, size_t name) {
  if (++scan->depth >= LEVELS) {
    return false;
  }
  Level level;
  memset(&level, 0, sizeof level);
  level.kind = kind;
  level.special = special;
  level.name = name;
  level.argument = scan->out->length;
  level.fresh = true;
  scan->levels[scan->depth] = level;
  scan->waiting = true;
  return true;
}

/* Signs belong to the operand after them. */
static void start_operand(Scan *scan) {
  Level *level = &scan->levels[scan->depth];
  if (scan->waiting && !level->begun) {
    level->last = scan->out->length;
    level->begun = true;
  }
  if (level->fresh) {
    level->first = scan->out->length;
    level->fresh = level->power = false;
  }
}

static void await_operand(Scan *scan) {
  scan->levels[scan->depth].begun = false;
  scan->waiting = true;
}

static bool is_digit(char letter) {
  return letter >= '0' && letter <= '9';
}

static bool is_letter(char letter) {
  return (letter >= 'A' && letter <= 'Z') || (letter >= 'a' && letter <= 'z');
}

static bool in_name(char letter) {
  return is_letter(letter) || is_digit(letter) || letter == '_' || letter == '.' ||
         (unsigned char)letter >= 128;
}

static char upper(char letter) {
  return letter >= 'a' && letter <= 'z' ? (char)(letter - 32) : letter;
}

/* ------------------------------------------------------------------------ functions */

/* Names that differ between files and programs. TIME and SUMPRODUCT differ in what they
 * do with hours above 23 and with logical values, FDIST and FINV in the tail they
 * mean. */
static const struct {
  const char *file, *name;
} renamed[] = {{"TIME", "ODF.TIME"},      {"SUMPRODUCT", "ODF.SUMPRODUCT"},
               {"B", "BINOM.DIST.RANGE"}, {"ERRORTYPE", "ERROR.TYPE"},
               {"FDIST", "F.DIST"},       {"FINV", "F.INV"},
               {"CEILING", "CEIL"},       {"CEILING", "CEILING.MATH"},
               {"FLOOR", "FLOOR.MATH"},   {"PDURATION", "G_DURATION"},
               {"FORMULA", "GET.FORMULA"}};

/* Functions outside of the standard carry the name of the program they come from. An
 * asterisk stands for any ending. */
static const char legacy[] =
    " CHIDIST CHIINV CHITEST FDIST FINV NORMSDIST NORMSINV TDIST ";
static const char microsoft[] =
    " AGGREGATE BETA.* BINOM.DIST BINOM.INV CEILING CEILING.PRECISE CHISQ.* CONCAT "
    "CONFIDENCE.* "
    "COVARIANCE.* ENCODEURL ERF.PRECISE ERFC.PRECISE EXPON.DIST F.* FILTER "
    "FILTERXML FLOOR FLOOR.PRECISE FORECAST.* GAMMA.* GAMMALN.PRECISE HYPGEOM.DIST IFS "
    "ISO.CEILING LET "
    "LOGNORM.* MAXIFS MINIFS MODE.* NEGBINOM.DIST NETWORKDAYS.INTL NORM.* "
    "PERCENTILE.* PERCENTRANK.* POISSON.DIST QUARTILE.* RANDARRAY RANK.* SEQUENCE "
    "SORT SORTBY STDEV.* SWITCH T.* TEXTAFTER TEXTBEFORE TEXTJOIN TEXTSPLIT UNIQUE "
    "VAR.* WEBSERVICE WEIBULL.DIST WORKDAY.INTL XLOOKUP XMATCH Z.TEST ";
static const char gnumeric[] =
    " ADTEST AGM ASCENSIONTHURSDAY ASHWEDNESDAY ATL_LAST BERNOULLI BETA BETALN CAUCHY "
    "CHOLESKY COLUMNNUMBER COSPI COTPI CRONBACH CUM_BIV_NORM_DIST CVMTEST DATE2* "
    "DIGAMMA DIMCIRC EIGEN ERROR EURO EXPM1 EXPPOWDIST EXPRESSION FIB FLIP FLT.* "
    "FOURIER GD GEOMDIST GET.LINK GETENV GOODFRIDAY HDATE* HEXREP HPFILTER HYPOT "
    "IGAMMA ILOG IMARC* IMCOTH IMFACT IMGAMMA IMIGAMMA IMINV IMNEG IMTANH "
    "INTERPOLATION INVSUMINV ISOYEAR ISPRIME ITHPRIME KURTP LAMBERTW LANDAU LAPLACE "
    "LEVERAGE LINSOLVE LKSTEST LN1P LOGFIT LOGISTIC LOGREG MPSEUDOINVERSE NT_* "
    "OFFCAP OFFTRAF OPT_* OWENT PARETO PARTITIONS PENTECOSTSUNDAY PERCENTOF "
    "PERIODOGRAM PFACTOR POCHHAMMER PROBBLOCK R.* RANDBERNOULLI RANDBETA RANDBINOM "
    "RANDCAUCHY RANDCHISQ RANDDISCRETE RANDEXP* RANDFDIST RANDGAMMA RANDGEOM "
    "RANDGUMBEL RANDHYPERG RANDL* RANDNEGBINOM RANDNORM* RANDPARETO RANDPOISSON "
    "RANDRAYLEIGH* RANDSNORM RANDSTDIST RANDTDIST RANDUNIFORM RANDWEIBULL RAYLEIGH* "
    "REDUCEPI REGEXEXTRACT REGEXREPLACE REGEXTEST SFTEST SIMTABLE SINPI "
    "SNORM.DIST.RANGE SSMEDIAN SUMA SUMPRODUCT TANPI TIME UNIX2DATE ";

static const struct {
  const char *names, *prefix;
} origins[] = {
    {legacy, "LEGACY."}, {microsoft, "COM.MICROSOFT."}, {gnumeric, "ORG.GNUMERIC."}};

static bool listed(const char *names, const char *name) {
  while (*++names) {
    size_t at = 0;
    while (names[at] == name[at] && name[at]) {
      at++;
    }
    if ((names[at] == ' ' && !name[at]) || names[at] == '*') {
      return true;
    }
    names = strchr(names + at, ' ');
  }
  return false;
}

/* Adds the name that a function of a file has here. The result says how its arguments
 * have to be looked at. */
static char read_function(XmlText *out, const char *name, size_t length) {
  static const char *const prefixes[] = {"LEGACY.", "COM.MICROSOFT.", "ORG.GNUMERIC.",
                                         "ORG.LIBREOFFICE.", "ORG.OPENOFFICE."};
  char wanted[64];
  if (length >= sizeof wanted) {
    xml_put_bytes(out, name, length);
    return 0;
  }
  for (size_t at = 0; at < length; at++) {
    wanted[at] = upper(name[at]);
  }
  wanted[length] = 0;
  if (!strcmp(wanted, "TRUE") || !strcmp(wanted, "FALSE")) {
    xml_put(out, wanted);
    return 'L';
  }
  if (!strcmp(wanted, "CEILING") || !strcmp(wanted, "FLOOR")) {
    xml_put(out, wanted);
    return wanted[0];
  }
  for (size_t at = 0; at < sizeof renamed / sizeof *renamed; at++) {
    if (!strcmp(renamed[at].file, wanted)) {
      xml_put(out, renamed[at].name);
      return 0;
    }
  }
  for (size_t at = 0; at < sizeof prefixes / sizeof *prefixes; at++) {
    size_t skip = strlen(prefixes[at]);
    if (!strncmp(wanted, prefixes[at], skip)) {
      const char *plain = wanted + skip;
      /* A name nobody knows here keeps its prefix, which says where it comes from.
       * Gnumeric puts its own before every unknown one. */
      bool known = formula_function(plain, length - skip) || at == 2 ||
                   (at == 1 && listed(microsoft, plain));
      xml_put(out, known ? plain : wanted);
      return 0;
    }
  }
  xml_put_bytes(out, name, length);
  return 0;
}

static void write_function(XmlText *out, const char *name, size_t length) {
  char wanted[64];
  if (length >= sizeof wanted) {
    xml_put_bytes(out, name, length);
    return;
  }
  for (size_t at = 0; at < length; at++) {
    wanted[at] = upper(name[at]);
  }
  wanted[length] = 0;
  for (size_t at = 0; at < sizeof renamed / sizeof *renamed; at++) {
    if (!strcmp(renamed[at].name, wanted) && strncmp(wanted, "F.", 2)) {
      xml_put(out, renamed[at].file);
      return;
    }
  }
  for (size_t at = 0; at < sizeof origins / sizeof *origins; at++) {
    if (listed(origins[at].names, wanted)) {
      xml_put(out, origins[at].prefix);
      xml_put(out, wanted);
      return;
    }
  }
  if (formula_function(wanted, length)) {
    xml_put(out, wanted);
  } else {
    xml_put_bytes(out, name, length);
  }
}

/* ----------------------------------------------------------------------- references */

typedef struct {
  const char *sheet;
  size_t sheet_length;
  /* The parts "$", letters, "$" and digits of a cell. */
  bool fixed_column, fixed_row;
  char column[4];
  int32_t row;
} Corner;

/* The place of the quote that ends a name. Doubled ones are part of it. */
static size_t quote_end(const char *text, size_t at, size_t end) {
  while (at < end && (text[at] != '\'' || (at + 1 < end && text[at + 1] == '\''))) {
    at += text[at] == '\'' ? 2 : 1;
  }
  return at;
}

/* Reads [$]Sheet.[$]A[$]1 where the sheet, the column or the row may be missing. */
static bool read_corner(Source *scan, Corner *corner, bool second) {
  const char *text = scan->text;
  size_t start = scan->at, at = start, end = scan->length, letters = 0;
  memset(corner, 0, sizeof *corner);
  at += at < end && text[at] == '$';
  if (at < end && text[at] == '\'') {
    size_t from = ++at;
    at = quote_end(text, from, end);
    corner->sheet = text + from;
    corner->sheet_length = at - from;
    if (at + 1 >= end || text[at + 1] != '.') {
      return false;
    }
    at += 2;
  } else {
    size_t from = at;
    while (at < end && text[at] != '.' && text[at] != ':' && text[at] != '#' &&
           text[at] != '\'') {
      at++;
    }
    if (at < end && text[at] == '.') {
      corner->sheet = text + from;
      corner->sheet_length = at - from;
      at++;
    } else if (second) {
      at = start;
    } else {
      return false;
    }
  }
  if (at < end && text[at] == '$') {
    corner->fixed_column = true;
    at++;
  }
  while (at < end && is_letter(text[at])) {
    if (letters == 3) {
      return false;
    }
    corner->column[letters++] = upper(text[at++]);
  }
  if (at < end && text[at] == '$') {
    corner->fixed_row = true;
    at++;
  } else if (!letters) {
    corner->fixed_row = corner->fixed_column;
    corner->fixed_column = false;
  }
  size_t digits = at;
  while (at < end && is_digit(text[at]) && at - digits < 8) {
    corner->row = corner->row * 10 + (text[at++] - '0');
  }
  scan->at = at;
  return (letters || corner->row) && corner->row <= WORKBOOK_ROWS;
}

static void put_corner(XmlText *out, const Corner *corner, bool column, bool row) {
  if (column) {
    xml_put(out, corner->fixed_column ? "$" : "");
    xml_put(out, corner->column);
  }
  if (row) {
    char digits[16];
    snprintf(digits, sizeof digits, corner->fixed_row ? "$%d" : "%d", (int)corner->row);
    xml_put(out, digits);
  }
}

static bool put_sheet(Source *scan, const Corner *corner) {
  char name[512];
  size_t length = 0;
  Arena *arena = &scan->book->arena;
  FormulaMark mark = formula_mark(arena);
  FormulaText text;
  for (size_t at = 0; at < corner->sheet_length; at++) {
    if (length == sizeof name) {
      return false;
    }
    name[length++] = corner->sheet[at];
    at += corner->sheet[at] == '\'';
  }
  memset(&text, 0, sizeof text);
  text.arena = arena;
  formula_append_sheet(&text, name, length);
  xml_put_bytes(scan->out, text.text, text.failed ? 0 : text.length);
  scan->out->failed = scan->out->failed || text.failed;
  formula_release(arena, mark);
  return true;
}

static bool same_sheet(const Corner *left, const Corner *right) {
  return left->sheet_length == right->sheet_length &&
         (!left->sheet_length ||
          !memcmp(left->sheet, right->sheet, left->sheet_length));
}

/* Reads up to the end of the text. Whole columns are also written as rows 1 to the last
 * one, which differs between programs, and whole rows in the same way. */
static bool read_reference(Source *scan) {
  Corner first, last;
  bool quoted = false;
  for (size_t at = scan->at; at < scan->length; at++) {
    quoted = scan->text[at] == '\'' ? !quoted : quoted;
    if (!quoted && scan->length - at >= 5 && !memcmp(scan->text + at, "#REF!", 5)) {
      xml_put(scan->out, "#REF!");
      return true;
    }
  }
  if (!read_corner(scan, &first, false)) {
    return false;
  }
  last = first;
  bool range = scan->at < scan->length;
  if (range && (scan->text[scan->at++] != ':' || !read_corner(scan, &last, true) ||
                scan->at < scan->length)) {
    return false;
  }
  if (!last.sheet_length) {
    last.sheet = first.sheet;
    last.sheet_length = first.sheet_length;
  }
  bool columns = first.column[0] && last.column[0], rows = first.row && last.row;
  if ((!range && !(columns && rows)) || (range && !columns && !rows) ||
      (!first.sheet_length && last.sheet_length) ||
      (!columns && (first.column[0] || last.column[0])) ||
      (!rows && (first.row || last.row))) {
    return false;
  }
  if (rows && columns) {
    if (first.row == 1 && first.fixed_row && last.fixed_row &&
        (last.row == 65536 || last.row == 1048576 || last.row == WORKBOOK_ROWS)) {
      rows = false;
    } else if (!strcmp(first.column, "A") && first.fixed_column && last.fixed_column &&
               (!strcmp(last.column, "IV") || !strcmp(last.column, "AMJ") ||
                !strcmp(last.column, "XFD"))) {
      columns = false;
    }
  }
  if (first.sheet_length) {
    bool good = put_sheet(scan, &first);
    if (good && !same_sheet(&first, &last)) {
      xml_put(scan->out, ":");
      good = put_sheet(scan, &last);
      range = range && (first.row != last.row || strcmp(first.column, last.column));
    }
    xml_put(scan->out, "!");
    if (!good) {
      return false;
    }
  }
  put_corner(scan->out, &first, columns, rows);
  if (range) {
    xml_put(scan->out, ":");
    put_corner(scan->out, &last, columns, rows);
  }
  return true;
}

static int32_t column_of(const Corner *corner) {
  int32_t column = 0;
  for (const char *letter = corner->column; *letter; letter++) {
    column = column * 26 + (*letter - 'A' + 1);
  }
  return column - 1;
}

bool ods_next_area(const char **text, WorkbookArea *area, XmlText *sheet) {
  while (**text) {
    const char *start = *text;
    bool quoted = false;
    size_t length = 0;
    for (; start[length] && (quoted || start[length] != ' '); length++) {
      quoted = start[length] == '\'' ? !quoted : quoted;
    }
    *text += length + (start[length] == ' ');
    Source source = {NULL, NULL, start, length, 0};
    Corner first, last;
    if (!read_corner(&source, &first, false)) {
      continue;
    }
    last = first;
    if (source.at < length &&
        (start[source.at++] != ':' || !read_corner(&source, &last, true))) {
      continue;
    }
    bool columns = first.column[0] && last.column[0], rows = first.row && last.row;
    if (source.at != length || (!columns && !rows)) {
      continue;
    }
    area->top = rows ? first.row - 1 : 0;
    area->bottom = rows ? last.row - 1 : WORKBOOK_ROWS - 1;
    area->left = columns ? column_of(&first) : 0;
    area->right = columns ? column_of(&last) : WORKBOOK_COLUMNS - 1;
    if (!workbook_area_valid(area)) {
      continue;
    }
    if (sheet) {
      sheet->length = 0;
      for (size_t at = 0; at < first.sheet_length; at++) {
        xml_put_bytes(sheet, first.sheet + at, 1);
        at += first.sheet[at] == '\'';
      }
      xml_put_bytes(sheet, "", 0);
    }
    return true;
  }
  return false;
}

/* $A$1:$B$2, or $A:$B and $1:$2 for whole columns and rows. */
static void put_fixed_area(XmlText *out, Arena *arena, const WorkbookArea *area) {
  bool columns = area->top == 0 && area->bottom >= 1048575;
  bool rows = !columns && area->left == 0 && area->right >= WORKBOOK_COLUMNS - 1;
  bool one = area->top == area->bottom && area->left == area->right;
  FormulaMark mark = formula_mark(arena);
  for (int end = 0; end < (one ? 1 : 2); end++) {
    FormulaText column;
    char row[16];
    memset(&column, 0, sizeof column);
    column.arena = arena;
    formula_append_column(&column, end ? area->right : area->left);
    snprintf(row, sizeof row, "$%d", (int)(end ? area->bottom : area->top) + 1);
    xml_put(out, end ? ":" : "");
    if (!rows) {
      xml_put(out, "$");
      xml_put_bytes(out, column.text, column.failed ? 0 : column.length);
    }
    xml_put(out, columns ? "" : row);
  }
  formula_release(arena, mark);
}

bool ods_read_areas(Workbook *book, XmlText *out, const char *text) {
  XmlText list = {NULL, 0, 0, false}, sheet = list;
  WorkbookArea area;
  int count = 0;
  while (count < 1024 && ods_next_area(&text, &area, &sheet)) {
    FormulaMark mark = formula_mark(&book->arena);
    FormulaText name;
    memset(&name, 0, sizeof name);
    name.arena = &book->arena;
    xml_put(&list, count++ ? "," : "");
    if (sheet.length) {
      formula_append_sheet(&name, sheet.text, sheet.length);
      xml_put_bytes(&list, name.text, name.failed ? 0 : name.length);
      xml_put(&list, "!");
    }
    formula_release(&book->arena, mark);
    put_fixed_area(&list, &book->arena, &area);
  }
  if (count) {
    xml_put(out, count > 1 ? "(" : "");
    xml_put_bytes(out, list.text, list.length);
    xml_put(out, count > 1 ? ")" : "");
  }
  out->failed = out->failed || list.failed;
  xml_free(&list);
  xml_free(&sheet);
  return count > 0;
}

bool ods_read_reference(Workbook *book, XmlText *out, const char *text, size_t length) {
  Source source = {book, out, text, length, 0};
  return read_reference(&source);
}

/* -------------------------------------------------------------------------- reading */

static bool blank(const char *text, size_t from, size_t to) {
  while (from < to && text[from] == ' ') {
    from++;
  }
  return from == to;
}

/* Joined areas need parentheses, since "," also separates arguments. False after an
 * operator without its operand. */
static bool end_argument(Scan *scan) {
  Level *level = &scan->levels[scan->depth];
  if (scan->waiting && !blank(scan->out->text, level->argument, scan->out->length)) {
    return false;
  }
  if (level->joined && level->kind != 'g') {
    insert(scan->out, level->argument, "(");
    xml_put(scan->out, ")");
  }
  level->joined = false;
  level->fresh = true;
  return true;
}

/* CEILING and FLOOR of the standard look at the direction in their third
 * argument, 6.17.1 and 6.17.3. With 1 there they are the plain ones, without it they
 * always go up or down. */
static void end_call(Scan *scan) {
  const Level *level = &scan->levels[scan->depth];
  XmlText *out = scan->out;
  if (out->failed || !level->special) {
    return;
  }
  bool last_empty = blank(out->text, level->argument, out->length);
  int count = level->arguments + !last_empty;
  if (level->special == 'L') {
    out->length = count ? out->length : level->name;
  } else if (count == 3 && out->length > level->argument &&
             out->text[out->length - 1] == '1' &&
             blank(out->text, level->argument, out->length - 1)) {
    out->length = level->argument - 1;
  } else if (count == 1 && level->special == 'C') {
    memmove(out->text + level->name - 3, out->text + level->name,
            out->length - level->name);
    out->length -= 3;
  } else {
    insert(out, level->name, ".MATH");
  }
  out->text[out->length] = 0;
}

static bool leave(Scan *scan, bool brace) {
  const Level *level = &scan->levels[scan->depth];
  if (!scan->depth || (level->kind == '{') != brace || !end_argument(scan)) {
    return false;
  }
  bool dropped = level->special == 'L' && !level->arguments &&
                 blank(scan->out->text, level->argument, scan->out->length);
  end_call(scan);
  scan->depth--;
  scan->waiting = false;
  if (!dropped) {
    xml_put(scan->out, brace ? "}" : ")");
  }
  return true;
}

static void copy(Scan *scan, size_t end) {
  xml_put_bytes(scan->out, scan->text + scan->at, end - scan->at);
  scan->at = end;
}

static bool read_operand(Scan *scan) {
  const char *text = scan->text;
  size_t at = scan->at, end = scan->length;
  char letter = text[at];
  start_operand(scan);
  scan->waiting = false;
  if (letter == '"') {
    for (at++;
         at < end && (text[at] != '"' || (at + 1 < end && text[at + 1] == '"'));) {
      at += text[at] == '"' ? 2 : 1;
    }
    copy(scan, at < end ? at + 1 : end);
    return at < end;
  }
  if (letter == '[') {
    bool quoted = false;
    for (at++; at < end && (quoted || text[at] != ']'); at++) {
      quoted = text[at] == '\'' ? !quoted : quoted;
    }
    Source inside = {scan->book, scan->out, text, at, scan->at + 1};
    scan->at = at + 1;
    return at < end && read_reference(&inside);
  }
  if (letter == '#') {
    for (at++; at < end && (in_name(text[at]) || text[at] == '/');) {
      at++;
    }
    copy(scan, at + (at < end && (text[at] == '!' || text[at] == '?')));
    return true;
  }
  if (is_digit(letter) || (letter == '.' && at + 1 < end && is_digit(text[at + 1]))) {
    while (at < end && (is_digit(text[at]) || text[at] == '.')) {
      at++;
    }
    if (at + 1 < end && (text[at] | 32) == 'e') {
      size_t digits = at + 1 + (text[at + 1] == '+' || text[at + 1] == '-');
      at = digits < end && is_digit(text[digits]) ? digits : at;
      while (at < end && is_digit(text[at])) {
        at++;
      }
    }
    copy(scan, at);
    return true;
  }
  if (letter == '$') {
    /* $$Name, or $Sheet.Name for one that belongs to a sheet. */
    if (at + 1 < end && text[at + 1] == '$') {
      scan->at = at += 2;
    } else {
      Corner corner;
      Source place = {scan->book, scan->out, text, end, at};
      size_t from = ++at;
      bool quoted = at < end && text[at] == '\'';
      memset(&corner, 0, sizeof corner);
      from += quoted;
      at = quoted ? quote_end(text, from, end) : from;
      while (!quoted && at < end && text[at] != '.') {
        at++;
      }
      corner.sheet = text + from;
      corner.sheet_length = at - from;
      at += quoted;
      if (at >= end || text[at] != '.' || !put_sheet(&place, &corner)) {
        return false;
      }
      xml_put(scan->out, "!");
      scan->at = ++at;
    }
  }
  size_t from = scan->at;
  while (at < end && in_name(text[at])) {
    at++;
  }
  size_t open = at;
  while (open < end && text[open] == ' ') {
    open++;
  }
  if (at == from) {
    return false;
  }
  if (open < end && text[open] == '(') {
    char special = read_function(scan->out, text + from, at - from);
    size_t name = scan->out->length;
    xml_put(scan->out, "(");
    scan->at = open + 1;
    return enter(scan, 'f', special, name);
  }
  copy(scan, at);
  return true;
}

static bool read_part(Scan *scan) {
  XmlText *out = scan->out;
  Level *level = &scan->levels[scan->depth];
  char letter = scan->text[scan->at];
  char next = scan->at + 1 < scan->length ? scan->text[scan->at + 1] : 0;
  switch (letter) {
  case ' ':
  case '\t':
  case '\n':
  case '\r':
    copy(scan, scan->at + 1);
    return true;
  case '(':
  case '{':
    start_operand(scan);
    copy(scan, scan->at + 1);
    return enter(scan, letter == '(' ? 'g' : '{', 0, 0);
  case ')':
  case '}':
    scan->at++;
    return leave(scan, letter == '}');
  case ';':
  case '|':
    if ((letter == '|' && level->kind != '{') || !end_argument(scan)) {
      return false;
    }
    xml_put(out, letter == '|' ? ";" : ",");
    level->arguments++;
    level->argument = out->length;
    await_operand(scan);
    scan->at++;
    return true;
  case '~':
  case '!':
    if (next == '!') {
      return false;
    }
    level->joined = level->joined || letter == '~';
    xml_put(out, letter == '~' ? "," : " ");
    await_operand(scan);
    scan->at++;
    return true;
  case ':':
    await_operand(scan);
    copy(scan, scan->at + 1);
    return true;
  case '%':
    copy(scan, scan->at + 1);
    return true;
  case '^':
    /* Powers count from the left here and from the right in formula_parse, 5.5. */
    if (level->power) {
      insert(out, level->first, "(");
      xml_put(out, ")");
    }
    level->power = true;
    await_operand(scan);
    copy(scan, scan->at + 1);
    return true;
  case '+':
  case '-':
    if (scan->waiting) {
      start_operand(scan);
      copy(scan, scan->at + 1);
      return true;
    }
    break;
  case '*':
  case '/':
  case '&':
  case '=':
  case '<':
  case '>':
    break;
  default:
    return read_operand(scan);
  }
  bool pair =
      (letter == '<' && (next == '>' || next == '=')) || (letter == '>' && next == '=');
  copy(scan, scan->at + (pair ? 2 : 1));
  level->fresh = true;
  await_operand(scan);
  return true;
}

bool ods_read_formula(Workbook *book, XmlText *out, const char *text, size_t length) {
  static const char *const prefixes[] = {"of:", "oooc:", "msoxl:"};
  if (length > FORMULA_TEXT_LIMIT) {
    return false;
  }
  Scan *scan = malloc(sizeof *scan);
  bool good = scan != NULL;
  size_t at = 0, excel = 0;
  for (size_t i = 0; i < sizeof prefixes / sizeof *prefixes; i++) {
    size_t size = strlen(prefixes[i]);
    if (!at && length > size && !strncmp(text, prefixes[i], size)) {
      at = size;
      excel = i == 2;
    }
  }
  at += at < length && text[at] == '=';
  /* "==" asks to calculate again when the file is opened, 5.2. */
  at += at < length && text[at] == '=';
  xml_put(out, "=");
  if (excel) {
    xlsx_plain_formula(out, text + at, length - at);
    free(scan);
    return true;
  }
  if (scan) {
    memset(scan, 0, offsetof(Scan, levels));
    scan->book = book;
    scan->out = out;
    scan->text = text;
    scan->length = length;
    scan->at = at;
    scan->depth = -1;
    good = enter(scan, 't', 0, 0);
    while (good && scan->at < length) {
      good = read_part(scan) && !out->failed;
    }
    good = good && !scan->depth && end_argument(scan);
  }
  free(scan);
  return good && !out->failed;
}

/* -------------------------------------------------------------------------- writing */

void ods_write_sheet(XmlText *out, const char *name, size_t length) {
  bool plain = length > 0;
  for (size_t at = 0; at < length; at++) {
    plain = plain && (is_letter(name[at]) || is_digit(name[at]) || name[at] == '_');
  }
  xml_put(out, plain ? "$" : "$'");
  for (size_t at = 0; at < length; at++) {
    xml_put(out, name[at] == '\'' ? "'" : "");
    xml_put_bytes(out, name + at, 1);
  }
  xml_put(out, plain ? "" : "'");
}

static void write_corner(XmlText *out, const FormulaReference *reference, bool last) {
  uint32_t flags = reference->flags;
  char digits[16], letters[8];
  int at = 7;
  if (!(flags & FORMULA_WHOLE_ROWS)) {
    int32_t column = last ? reference->last_column : reference->column;
    letters[at] = 0;
    for (column++; column > 0; column = (column - 1) / 26) {
      letters[--at] = (char)('A' + (column - 1) % 26);
    }
    xml_put(out, flags & (last ? FORMULA_FIXED_LAST_COLUMN : FORMULA_FIXED_COLUMN)
                     ? "$"
                     : "");
    xml_put(out, letters + at);
  }
  if (!(flags & FORMULA_WHOLE_COLUMNS)) {
    int32_t row = last ? reference->last_row : reference->row;
    snprintf(digits, sizeof digits, "%d", (int)row + 1);
    xml_put(out,
            flags & (last ? FORMULA_FIXED_LAST_ROW : FORMULA_FIXED_ROW) ? "$" : "");
    xml_put(out, digits);
  }
}

static void write_reference(XmlText *out, const FormulaTree *tree,
                            const FormulaReference *reference) {
  const char *strings = tree->strings;
  bool one = reference->flags & FORMULA_ONE_CELL;
  bool deep = reference->last_sheet_length != reference->sheet_length ||
              memcmp(strings + reference->sheet, strings + reference->last_sheet,
                     reference->sheet_length);
  xml_put(out, "[");
  if (reference->sheet_length) {
    ods_write_sheet(out, strings + reference->sheet, reference->sheet_length);
  }
  xml_put(out, ".");
  write_corner(out, reference, false);
  if (!one || deep) {
    xml_put(out, ":");
    if (deep) {
      ods_write_sheet(out, strings + reference->last_sheet,
                      reference->last_sheet_length);
    }
    xml_put(out, ".");
    write_corner(out, reference, !one);
  }
  xml_put(out, "]");
}

static void close_powers(XmlText *out, Level *level) {
  for (; level->open > 0; level->open--) {
    xml_put(out, ")");
  }
  level->power = false;
}

static void write_tokens(Scan *scan, const FormulaTree *tree) {
  XmlText *out = scan->out;
  uint32_t copied = 1;
  for (int32_t i = 0; i < tree->token_count && !out->failed; i++) {
    const FormulaToken *token = &tree->tokens[i];
    const char *text = tree->text + token->start;
    size_t length = token->end - token->start;
    Level *level = &scan->levels[scan->depth];
    bool starts =
        token->kind == FORMULA_TOKEN_REFERENCE || token->kind == FORMULA_TOKEN_NAME ||
        token->kind == FORMULA_TOKEN_FUNCTION || token->kind == FORMULA_TOKEN_OPEN;
    if (starts && !scan->waiting) {
      /* Two areas with only spaces between them. */
      xml_put(out, "!");
      await_operand(scan);
    } else if (token->start > copied) {
      xml_put_bytes(out, tree->text + copied, token->start - copied);
    }
    copied = token->end;
    switch (token->kind) {
    case FORMULA_TOKEN_REFERENCE:
      start_operand(scan);
      write_reference(out, tree, &tree->references[token->reference]);
      break;
    case FORMULA_TOKEN_WORD:
      start_operand(scan);
      xml_put(out, (text[0] | 32) == 't' ? "TRUE()" : "FALSE()");
      break;
    case FORMULA_TOKEN_NAME:
      start_operand(scan);
      if (token->reference >= 0) {
        const FormulaReference *reference = &tree->references[token->reference];
        ods_write_sheet(out, tree->strings + reference->sheet, reference->sheet_length);
        xml_put(out, ".");
        for (size_t at = length; at > 0; at--) {
          if (text[at - 1] == '!') {
            text += at;
            length -= at;
            break;
          }
        }
      }
      xml_put_bytes(out, text, length);
      break;
    case FORMULA_TOKEN_FUNCTION:
      start_operand(scan);
      write_function(out, text, length);
      continue;
    case FORMULA_TOKEN_OPEN:
    case FORMULA_TOKEN_BRACE_OPEN:
      start_operand(scan);
      xml_put_bytes(out, text, length);
      enter(scan, 0, 0, 0);
      continue;
    case FORMULA_TOKEN_CLOSE:
    case FORMULA_TOKEN_BRACE_CLOSE:
      close_powers(out, level);
      xml_put_bytes(out, text, length);
      scan->depth -= scan->depth > 0;
      break;
    case FORMULA_TOKEN_ARGUMENT:
    case FORMULA_TOKEN_COLUMN:
    case FORMULA_TOKEN_ROW:
      close_powers(out, level);
      xml_put(out, token->kind == FORMULA_TOKEN_ROW ? "|" : ";");
      level->fresh = true;
      await_operand(scan);
      continue;
    case FORMULA_TOKEN_OPERATOR:
      if (token->mark == '%') {
        xml_put(out, "%");
        break;
      }
      if (scan->waiting) {
        start_operand(scan);
        xml_put_bytes(out, text, length);
        continue;
      }
      if (token->mark == '^') {
        if (level->power) {
          insert(out, level->last, "(");
          level->open++;
        }
        level->power = true;
      } else if (token->mark != ':' && token->mark != ' ' && token->mark != '~') {
        close_powers(out, level);
        level->fresh = true;
      }
      if (token->mark == '~') {
        xml_put(out, "~");
      } else {
        xml_put_bytes(out, text, length);
      }
      await_operand(scan);
      continue;
    default:
      start_operand(scan);
      xml_put_bytes(out, text, length);
    }
    scan->waiting = false;
  }
  close_powers(out, &scan->levels[0]);
  xml_put_bytes(out, tree->text + copied, tree->length - copied);
}

void ods_write_formula(XmlText *out, const char *text, size_t length) {
  FormulaTree *tree = formula_parse(text, length);
  Scan *scan = tree ? malloc(sizeof *scan) : NULL;
  if (scan) {
    memset(scan, 0, offsetof(Scan, levels));
    scan->out = out;
    scan->depth = -1;
    enter(scan, 't', 0, 0);
    write_tokens(scan, tree);
  } else if (tree) {
    out->failed = true;
  } else {
    /* One that only keeps its text. */
    size_t skip = length > 0 && text[0] == '=';
    xml_put_bytes(out, text + skip, length - skip);
  }
  free(scan);
  formula_tree_free(tree);
}
