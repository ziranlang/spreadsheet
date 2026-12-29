#include "files.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <ziran_value.h>

/* Slots are reused, but a closed document or released handle must never name
 * the next occupant. Keep each serial exact when passed through a ZX number. */
typedef struct {
  WorkbookClip *value;
  double serial;
} ClipSlot;

typedef struct {
  WorkbookStep *value;
  double serial;
} StepSlot;

typedef struct {
  Workbook *book;
  double serial;
  ClipSlot *clips;
  StepSlot *steps;
  int32_t clip_count, step_count;
} Entry;

static double last_serial;

static bool available(void) {
  return last_serial < 9007199254740991.0;
}

static Entry *entries;
static int32_t entry_count;

/* ----------------------------------------------------------------------- arguments */

static zx_value argument(zx_value arguments, int at) {
  return zxv_get(arguments, zxv_number(at));
}

static int32_t whole(zx_value value) {
  double number = zxv_is_number(value) ? zxv_as_number(value) : -1;
  return number > -2147483648.0 && number < 2147483648.0 ? (int32_t)number : -1;
}

static int32_t integer(zx_value arguments, int at) {
  return whole(argument(arguments, at));
}

static uint32_t color(zx_value value) {
  double number = zxv_is_number(value) ? zxv_as_number(value) : 0;
  return number > 0 && number < 4294967296.0 ? (uint32_t)number : 0;
}

static bool truth(zx_value arguments, int at) {
  return zxv_truth(argument(arguments, at)) != 0;
}

/* Text of an argument for the caller to free. Never NULL. */
static char *text_of(zx_value value) {
  if (!zxv_is_string(value)) {
    zxv_throw(zxv_type_error(zxv_string("a text is expected")));
  }
  char *text = zxv_utf8(value);
  if (!text) {
    zxv_throw(zxv_error(zxv_string("out of memory")));
  }
  return text;
}

static WorkbookArea area_of(zx_value arguments) {
  WorkbookArea area = {integer(arguments, 1), integer(arguments, 2),
                       integer(arguments, 3), integer(arguments, 4)};
  return area;
}

static Entry *find_entry(zx_value self) {
  int32_t at = integer(self, 0);
  if (at < 0 || at >= entry_count || !entries[at].book ||
      !zxv_equal(argument(self, 1), zxv_number(entries[at].serial))) {
    return NULL;
  }
  return &entries[at];
}

static Entry *entry_of(zx_value self) {
  Entry *entry = find_entry(self);
  if (!entry) {
    zxv_throw(zxv_error(zxv_string("this workbook is closed")));
  }
  return entry;
}

static Workbook *book_of(zx_value self) {
  return entry_of(self)->book;
}

/* --------------------------------------------------------------------------- time */

static double field(zx_value local, const char *name) {
  return zxv_as_number(zxv_get(local, zxv_string(name)));
}

/* Days from the epoch of Unix to a date of the proleptic Gregorian calendar, with the
 * serial number of 1 January 1970. */
static double now(void *state) {
  double seconds = floor(zxv_now() / 1000);
  (void)state;
  return 25569 + (seconds - 60 * field(zxv_local_time(seconds), "offset")) / 86400;
}

static double zone(void *state, double serial) {
  double seconds = floor((serial - 25569) * 86400);
  (void)state;
  return -field(zxv_local_time(seconds), "offset");
}

static double random_number(void *state) {
  zx_value digits = zxv_random_id();
  double number = 0;
  (void)state;
  for (int at = 0; at < 13; at++) {
    int digit = (int)zxv_char_code(digits, at);
    number = number * 16 + (digit <= '9' ? digit - '0' : digit - 'a' + 10);
  }
  return number / 4503599627370496.0;
}

/* ------------------------------------------------------------------------- sheets */

static zx_value close_book(zx_value self, zx_value arguments) {
  Entry *entry = find_entry(self);
  (void)arguments;
  if (entry) {
    for (int32_t at = 0; at < entry->clip_count; at++) {
      workbook_clip_free(entry->clips[at].value);
    }
    for (int32_t at = 0; at < entry->step_count; at++) {
      workbook_step_free(entry->book, entry->steps[at].value);
    }
    free(entry->clips);
    free(entry->steps);
    workbook_free(entry->book);
    memset(entry, 0, sizeof *entry);
  }
  return zxv_undefined();
}

static zx_value revision(zx_value self, zx_value arguments) {
  (void)arguments;
  return zxv_number(workbook_revision(book_of(self)));
}

static void append_function(void *state, const char *name, size_t length) {
  zxv_append(*(zx_value *)state, zxv_string_from_utf8(name, (unsigned int)length));
}

static zx_value import_omissions(zx_value self, zx_value arguments) {
  (void)arguments;
  zx_value list = zxv_array();
  workbook_import_omissions(book_of(self), append_function, &list);
  return list;
}

static zx_value unsupported_functions(zx_value self, zx_value arguments) {
  (void)arguments;
  zx_value list = zxv_array();
  if (!workbook_unsupported_functions(book_of(self), append_function, &list)) {
    zxv_throw(zxv_error(zxv_string("out of memory")));
  }
  return list;
}

static zx_value sheet_count(zx_value self, zx_value arguments) {
  (void)arguments;
  return zxv_number(workbook_sheet_count(book_of(self)));
}

static zx_value sheet_name(zx_value self, zx_value arguments) {
  return zxv_string(workbook_sheet_name(book_of(self), integer(arguments, 0)));
}

static zx_value sheet_visible(zx_value self, zx_value arguments) {
  return zxv_boolean(workbook_sheet_visible(book_of(self), integer(arguments, 0)));
}

static zx_value set_sheet_visible(zx_value self, zx_value arguments) {
  return zxv_boolean(
      workbook_show_sheet(book_of(self), integer(arguments, 0), truth(arguments, 1)));
}

static zx_value add_sheet(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  char *name = text_of(argument(arguments, 0));
  bool good = workbook_add_sheet(book, name);
  free(name);
  return zxv_boolean(good);
}

static zx_value rename_sheet(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  char *name = text_of(argument(arguments, 1));
  bool good = workbook_rename_sheet(book, integer(arguments, 0), name);
  free(name);
  return zxv_boolean(good);
}

static zx_value duplicate_sheet(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  char *name = text_of(argument(arguments, 1));
  bool good = workbook_duplicate_sheet(book, integer(arguments, 0), name);
  free(name);
  return zxv_boolean(good);
}

static zx_value move_sheet(zx_value self, zx_value arguments) {
  return zxv_boolean(
      workbook_move_sheet(book_of(self), integer(arguments, 0), integer(arguments, 1)));
}

static zx_value delete_sheet(zx_value self, zx_value arguments) {
  return zxv_boolean(workbook_delete_sheet(book_of(self), integer(arguments, 0)));
}

static zx_value set_sheet_tab_color(zx_value self, zx_value arguments) {
  return zxv_boolean(workbook_set_tab_color(book_of(self), integer(arguments, 0),
                                            color(argument(arguments, 1))));
}

static zx_value sheet_tab_color(zx_value self, zx_value arguments) {
  uint32_t fill, text;
  workbook_tab_color(book_of(self), integer(arguments, 0), &fill, &text);
  if (!fill && !text) {
    return zxv_null();
  }
  return zxv_record("bgRgba", zxv_number(fill), "fgRgba", zxv_number(text), "hasBg",
                    zxv_boolean(fill != 0), "hasFg", zxv_boolean(text != 0));
}

/* -------------------------------------------------------------------------- cells */

static zx_value rows(zx_value self, zx_value arguments) {
  int32_t row_count, column_count;
  workbook_extent(book_of(self), integer(arguments, 0), &row_count, &column_count);
  return zxv_number(row_count);
}

static zx_value columns(zx_value self, zx_value arguments) {
  int32_t row_count, column_count;
  workbook_extent(book_of(self), integer(arguments, 0), &row_count, &column_count);
  return zxv_number(column_count);
}

static zx_value cell_count(zx_value self, zx_value arguments) {
  (void)arguments;
  return zxv_number(workbook_cell_count(book_of(self)));
}

/* Sparse interchange. Reuse the document writer's iterators, including runs
 * covering blank cells. The limit counts records, never the enclosing rectangle. */
typedef struct {
  zx_value styles;
  int32_t remaining;
  bool rules;
} Layout;

static zx_value area_record(const WorkbookArea *area) {
  return zxv_record("startRow", zxv_number(area->top), "startCol",
                    zxv_number(area->left), "endRow", zxv_number(area->bottom),
                    "endCol", zxv_number(area->right));
}

static void layout_style(void *state, const WorkbookArea *area,
                         const WorkbookLook *look) {
  Layout *layout = state;
  layout->rules |= look->rules != NULL;
  if (layout->remaining > 0) {
    zxv_append(layout->styles, area_record(area));
    layout->remaining--;
  } else {
    layout->remaining = -1;
  }
}

static zx_value axis_layout(const Sizes *sizes) {
  zx_value list = zxv_array();
  for (int32_t i = 0; sizes && i < sizes->count; i++) {
    const Size *size = &sizes->items[i];
    zxv_append(list,
               zxv_record("first", zxv_number(size->first), "last",
                          zxv_number(size->last), "points", zxv_number(size->points),
                          "hidden", zxv_boolean(size->hidden)));
  }
  return list;
}

/* Gnumeric creates these local names even for a plain CSV import. Their
 * default values already follow from the sheet title and an unset print area.
 * They still matter if a cell refers to them, including via INDIRECT. */
static bool custom_names(const Workbook *book, const Sheet *sheet) {
  for (int32_t i = 0; book->names && i < book->names->count; i++) {
    const Name *name = &book->names->items[i];
    if (name->sheet < 0) {
      return true;
    }
    if (name->sheet != sheet->id) {
      continue;
    }
    const FormulaTree *tree = name->formula->tree->tree;
    if (!strcmp(name->name, "Print_Area") && !strcmp(tree->text, "=#REF!")) {
      continue;
    }
    size_t length = strlen(sheet->name);
    if (!strcmp(name->name, "Sheet_Title") && tree->length == length + 3 &&
        tree->text[1] == '"' && tree->text[length + 2] == '"' &&
        !memcmp(tree->text + 2, sheet->name, length)) {
      continue;
    }
    return true;
  }
  return false;
}

static bool uses_names(const FormulaTree *tree) {
  for (int32_t i = 0; i < tree->token_count; i++) {
    const FormulaToken *token = &tree->tokens[i];
    if (token->kind == FORMULA_TOKEN_NAME ||
        (token->kind == FORMULA_TOKEN_FUNCTION &&
         !formula_compare_text(tree->text + token->start, token->end - token->start,
                               "INDIRECT", 8))) {
      return true;
    }
  }
  return tree->incomplete;
}

static zx_value sheet_layout(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  int32_t at = integer(arguments, 0), limit = integer(arguments, 1);
  if (at < 0 || at >= book->sheet_count || limit < 0) {
    return zxv_null();
  }
  Sheet *sheet = book->sheets[at];
  int64_t needed = sheet->cells.count;
  needed += sheet->rows ? sheet->rows->count : 0;
  needed += sheet->columns ? sheet->columns->count : 0;
  needed += sheet->merges ? sheet->merges->count : 0;
  if (needed > limit) {
    return zxv_null();
  }
  Layout layout = {zxv_array(), limit - (int32_t)needed, false};
  if (!look_regions(book, sheet->looks, WORKBOOK_ROWS, layout_style, &layout) ||
      layout.remaining < 0) {
    return zxv_null();
  }
  zx_value cells = zxv_array(), merges = zxv_array();
  Cursor cursor = workbook_cursor(&sheet->cells, NULL);
  bool arrays = false, rich_text = false, names = custom_names(book, sheet);
  Cell *cell;
  while ((cell = workbook_next(&cursor))) {
    if (!names && book->names && book->names->count && cell->formula) {
      names = uses_names(cell->formula->tree->tree);
    }
    arrays |= cell->part != NULL || (cell->formula && cell->formula->array);
    rich_text |= cell->marks && cell->marks[0] == '@';
    zxv_append(cells, zxv_record("row", zxv_number(cursor.row), "column",
                                 zxv_number(cursor.column)));
  }
  for (int32_t i = 0; sheet->merges && i < sheet->merges->count; i++) {
    zxv_append(merges, area_record(workbook_merge_at(sheet->merges, i)));
  }
  zx_value result =
      zxv_record("cells", cells, "merges", merges, "styles", layout.styles);
  /* These relationships cannot be recovered from cell text and appearance. */
  zx_value features = zxv_array();
  if (arrays) {
    zxv_append(features, zxv_string("arrayFormula"));
  }
  if (rich_text) {
    zxv_append(features, zxv_string("richText"));
  }
  if (layout.rules || sheet->visuals) {
    zxv_append(features, zxv_string("rules"));
  }
  if (sheet->tables) {
    zxv_append(features, zxv_string("table"));
  }
  if (sheet->pivots || sheet->incomplete_pivots) {
    zxv_append(features, zxv_string("pivotTable"));
  }
  if (sheet->filtered) {
    zxv_append(features, zxv_string("filter"));
  }
  if (sheet->secret) {
    zxv_append(features, zxv_string("veryHidden"));
  }
  if (book->from_1904) {
    zxv_append(features, zxv_string("date1904"));
  }
  if (names) {
    zxv_append(features, zxv_string("definedNames"));
  }
  zxv_set(result, zxv_string("features"), features);
  zxv_set(result, zxv_string("id"), zxv_number(sheet->id));
  zxv_set(result, zxv_string("rows"), axis_layout(sheet->rows));
  zxv_set(result, zxv_string("columns"), axis_layout(sheet->columns));
  zxv_set(result, zxv_string("defaultWidth"), zxv_number(sheet->column_size));
  zxv_set(result, zxv_string("defaultHeight"), zxv_number(sheet->row_size));
  return result;
}

static zx_value cell_text(zx_value self, zx_value arguments) {
  size_t length;
  const char *text =
      workbook_cell_text(book_of(self), integer(arguments, 0), integer(arguments, 1),
                         integer(arguments, 2), &length);
  return zxv_string_from_utf8(text, (unsigned int)length);
}

static zx_value cell_display(zx_value self, zx_value arguments) {
  size_t length;
  const char *text =
      workbook_cell_display(book_of(self), integer(arguments, 0), integer(arguments, 1),
                            integer(arguments, 2), &length);
  return zxv_string_from_utf8(text, (unsigned int)length);
}

static zx_value cell_value(zx_value self, zx_value arguments) {
  FormulaValue value = workbook_value(book_of(self), integer(arguments, 0),
                                      integer(arguments, 1), integer(arguments, 2));
  switch (value.kind) {
  case FORMULA_NUMBER:
    return zxv_number(value.as.number);
  case FORMULA_TEXT:
    return zxv_string_from_utf8(value.as.text, value.length);
  case FORMULA_LOGICAL:
    return zxv_boolean(value.as.logical);
  case FORMULA_ERROR:
    return zxv_record("error", zxv_string(formula_error_text(value.error)));
  default:
    return zxv_null();
  }
}

static zx_value set_cell(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  char *text = text_of(argument(arguments, 3));
  bool good = workbook_set_cell(book, integer(arguments, 0), integer(arguments, 1),
                                integer(arguments, 2), text, strlen(text));
  free(text);
  return zxv_boolean(good);
}

static zx_value set_array(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  WorkbookArea area = area_of(arguments);
  char *text = text_of(argument(arguments, 5));
  bool good =
      workbook_set_array(book, integer(arguments, 0), &area, text, strlen(text));
  free(text);
  return zxv_boolean(good);
}

static zx_value set_name(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  zx_value formula = argument(arguments, 1), sheet = argument(arguments, 2);
  char *name = text_of(argument(arguments, 0));
  char *text = zxv_is_string(formula) ? zxv_utf8(formula) : NULL;
  bool good = workbook_set_name(book, name, zxv_is_number(sheet) ? whole(sheet) : -1,
                                text, text ? strlen(text) : 0);
  free(name);
  free(text);
  return zxv_boolean(good);
}

static zx_value evaluate(zx_value self, zx_value arguments) {
  (void)arguments;
  workbook_calculate(book_of(self));
  return zxv_undefined();
}

static zx_value evaluate_changed(zx_value self, zx_value arguments) {
  (void)arguments;
  workbook_refresh(book_of(self));
  return zxv_undefined();
}

/* --------------------------------------------------------------- rows and columns */

static zx_value edit_structure(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  int32_t sheet = integer(arguments, 0), at = integer(arguments, 1);
  int32_t count = integer(arguments, 2);
  bool by_row = truth(arguments, 3);
  return zxv_boolean(truth(arguments, 4)
                         ? workbook_insert(book, sheet, by_row, at, count)
                         : workbook_delete(book, sheet, by_row, at, count));
}

static zx_value row_hidden(zx_value self, zx_value arguments) {
  return zxv_boolean(workbook_hidden(book_of(self), integer(arguments, 0), true,
                                     integer(arguments, 1)));
}

static zx_value column_hidden(zx_value self, zx_value arguments) {
  return zxv_boolean(workbook_hidden(book_of(self), integer(arguments, 0), false,
                                     integer(arguments, 1)));
}

static zx_value set_rows_hidden(zx_value self, zx_value arguments) {
  return zxv_boolean(workbook_hide(book_of(self), integer(arguments, 0), true,
                                   integer(arguments, 1), integer(arguments, 2),
                                   truth(arguments, 3)));
}

static zx_value set_columns_hidden(zx_value self, zx_value arguments) {
  return zxv_boolean(workbook_hide(book_of(self), integer(arguments, 0), false,
                                   integer(arguments, 1), integer(arguments, 2),
                                   truth(arguments, 3)));
}

static const double pixels = 96.0 / 72.0;

static zx_value column_width(zx_value self, zx_value arguments) {
  return zxv_number(pixels * workbook_size(book_of(self), integer(arguments, 0), false,
                                           integer(arguments, 1)));
}

static zx_value row_height(zx_value self, zx_value arguments) {
  return zxv_number(pixels * workbook_size(book_of(self), integer(arguments, 0), true,
                                           integer(arguments, 1)));
}

static zx_value set_size(zx_value self, zx_value arguments, bool by_row) {
  zx_value size = argument(arguments, 3);
  return zxv_boolean(zxv_is_number(size) &&
                     workbook_set_size(book_of(self), integer(arguments, 0), by_row,
                                       integer(arguments, 1), integer(arguments, 2),
                                       zxv_as_number(size) / pixels));
}

static zx_value set_column_width(zx_value self, zx_value arguments) {
  return set_size(self, arguments, false);
}

static zx_value set_row_height(zx_value self, zx_value arguments) {
  return set_size(self, arguments, true);
}

static zx_value column_distance(zx_value self, zx_value arguments) {
  return zxv_number(workbook_distance(book_of(self), integer(arguments, 0), false,
                                      integer(arguments, 1), integer(arguments, 2)));
}

static zx_value row_distance(zx_value self, zx_value arguments) {
  return zxv_number(workbook_distance(book_of(self), integer(arguments, 0), true,
                                      integer(arguments, 1), integer(arguments, 2)));
}

/* -------------------------------------------------------------------------- looks */

static zx_value cell_merge(zx_value self, zx_value arguments) {
  WorkbookArea area;
  if (!workbook_merged(book_of(self), integer(arguments, 0), integer(arguments, 1),
                       integer(arguments, 2), &area)) {
    return zxv_null();
  }
  return zxv_record("startRow", zxv_number(area.top), "startCol", zxv_number(area.left),
                    "endRow", zxv_number(area.bottom), "endCol",
                    zxv_number(area.right));
}

static bool is_wide(int style) {
  return style == 2 || style == 8 || style == 10 || style == 12;
}

static void set_border(zx_value record, const char *ink, const char *width,
                       const WorkbookBorder *border) {
  zxv_set(record, zxv_string(ink), zxv_number(border->style ? border->color : 0));
  int pixels = border->style == 5 || border->style == 6 ? 3
               : border->style                          ? 1 + is_wide(border->style)
                                                        : 0;
  zxv_set(record, zxv_string(width), zxv_number(pixels));
}

static zx_value cell_style(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  int32_t sheet = integer(arguments, 0);
  int32_t row = integer(arguments, 1), column = integer(arguments, 2);
  if (sheet < 0 || sheet >= workbook_sheet_count(book) || row < 0 || column < 0 ||
      row >= WORKBOOK_ROWS || column >= WORKBOOK_COLUMNS) {
    return zxv_null();
  }
  uint32_t ink = workbook_ink(book, sheet, row, column);
  const WorkbookLook *look = workbook_look(book, sheet, row, column);
  zx_value style = zxv_object();
  WorkbookVisual v = workbook_visual(book, sheet, row, column);
  zxv_set(style, zxv_string("bgRgba"),
          zxv_number(v.fill           ? v.fill
                     : look->has_fill ? look->fill
                                      : 0));
  zxv_set(style, zxv_string("dataBarRgba"), zxv_number(v.bar_color));
  zxv_set(style, zxv_string("dataBarStart"), zxv_number(v.bar_start));
  zxv_set(style, zxv_string("dataBarEnd"), zxv_number(v.bar_end));
  zxv_set(style, zxv_string("iconSet"), zxv_string(v.icon_set ? v.icon_set : ""));
  zxv_set(style, zxv_string("iconIndex"), zxv_number(v.icon));
  zxv_set(style, zxv_string("hideValue"), zxv_boolean(v.hide_value));
  zxv_set(style, zxv_string("fgRgba"), zxv_number(ink));
  zxv_set(style, zxv_string("hasBg"), zxv_boolean(v.fill || look->has_fill));
  zxv_set(style, zxv_string("hasFg"), zxv_boolean(ink != 0));
  zxv_set(style, zxv_string("bold"), zxv_boolean(look->bold));
  zxv_set(style, zxv_string("italic"), zxv_boolean(look->italic));
  zxv_set(style, zxv_string("underline"), zxv_boolean(look->underline != 0));
  zxv_set(style, zxv_string("strike"), zxv_boolean(look->strike));
  zxv_set(style, zxv_string("alignH"), zxv_number(look->align));
  zxv_set(style, zxv_string("alignV"), zxv_number(look->vertical));
  zxv_set(style, zxv_string("indent"), zxv_number(look->indent));
  zxv_set(style, zxv_string("script"), zxv_number(look->script));
  zxv_set(style, zxv_string("wrap"), zxv_boolean(look->wrap));
  zxv_set(style, zxv_string("fontSize"), zxv_number(look->size));
  zxv_set(style, zxv_string("fontName"), zxv_string(look->font));
  zxv_set(style, zxv_string("format"), zxv_string(look->format));
  unsigned double_borders = 0;
  for (int side = WORKBOOK_TOP; side <= WORKBOOK_RIGHT; side++) {
    if (look->borders[side].style == 6) {
      double_borders |= 1u << side;
    }
  }
  zxv_set(style, zxv_string("doubleBorders"), zxv_number(double_borders));
  set_border(style, "borderTopRgba", "borderTopWidth", &look->borders[WORKBOOK_TOP]);
  set_border(style, "borderBottomRgba", "borderBottomWidth",
             &look->borders[WORKBOOK_BOTTOM]);
  set_border(style, "borderLeftRgba", "borderLeftWidth", &look->borders[WORKBOOK_LEFT]);
  set_border(style, "borderRightRgba", "borderRightWidth",
             &look->borders[WORKBOOK_RIGHT]);
  return style;
}

static zx_value style_range(zx_value self, zx_value arguments) {
  WorkbookArea area = area_of(arguments);
  return zxv_boolean(workbook_style(
      book_of(self), integer(arguments, 0), &area, color(argument(arguments, 5)),
      color(argument(arguments, 6)), truth(arguments, 7)));
}

static zx_value format_range(zx_value self, zx_value arguments) {
  WorkbookArea area = area_of(arguments);
  return zxv_boolean(workbook_format(book_of(self), integer(arguments, 0), &area,
                                     integer(arguments, 5)));
}

/* ------------------------------------------------------------------------ objects */

/* The editor sees its own drawings and controls. Notes, charts, pictures and what else
 * a file had stay where they are. */
static zx_value get_objects(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  int32_t sheet = integer(arguments, 0);
  zx_value list = zxv_array();
  for (int32_t at = 0; at < workbook_object_count(book, sheet); at++) {
    const WorkbookObject *object = workbook_object(book, sheet, at);
    if (object->kind >= WORKBOOK_DRAWINGS) {
      continue;
    }
    zx_value item = zxv_object();
    zxv_set(item, zxv_string("kind"), zxv_number(object->kind));
    zxv_set(item, zxv_string("row"), zxv_number(object->area.top));
    zxv_set(item, zxv_string("column"), zxv_number(object->area.left));
    zxv_set(item, zxv_string("endRow"), zxv_number(object->area.bottom));
    zxv_set(item, zxv_string("endColumn"), zxv_number(object->area.right));
    zxv_set(item, zxv_string("value"), zxv_number(object->value));
    zxv_set(item, zxv_string("label"), zxv_string(object->label));
    if (object->source) {
      zxv_set(item, zxv_string("source"), zxv_string(object->source));
    }
    zxv_set(item, zxv_string("nativeIndex"), zxv_number(at));
    zxv_append(list, item);
  }
  return list;
}

static void read_drawing(zx_value item, WorkbookObject *object) {
  zx_value value = zxv_get(item, zxv_string("value"));
  zx_value label = zxv_get(item, zxv_string("label"));
  zx_value source = zxv_get(item, zxv_string("source"));
  object->kind = whole(zxv_get(item, zxv_string("kind")));
  object->area.top = whole(zxv_get(item, zxv_string("row")));
  object->area.left = whole(zxv_get(item, zxv_string("column")));
  object->area.bottom = whole(zxv_get(item, zxv_string("endRow")));
  object->area.right = whole(zxv_get(item, zxv_string("endColumn")));
  object->value = zxv_is_number(value) ? zxv_as_number(value) : 0;
  object->label = zxv_is_string(label) ? zxv_utf8(label) : NULL;
  object->source = zxv_is_string(source) ? zxv_utf8(source) : NULL;
}

static zx_value set_objects(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  int32_t sheet = integer(arguments, 0);
  zx_value list = argument(arguments, 1);
  double length = zxv_is_array(list) ? zxv_length(list) : -1;
  if (length < 0 || length > 100000) {
    return zxv_boolean(false);
  }
  int32_t old = workbook_object_count(book, sheet), given = (int32_t)length;
  int32_t count = 0;
  /* NEW holds what the program gave and ORDER everything from back to front. */
  WorkbookObject *new = calloc((size_t)given + 1, sizeof *new);
  WorkbookObject *order = calloc((size_t)given + (size_t)old + 1, sizeof *order);
  int32_t *from = malloc(((size_t)given + 1) * sizeof *from);
  bool good = new && order &&from;
  for (int32_t at = 0; good && at < given; at++) {
    zx_value item = zxv_get(list, zxv_number(at));
    int32_t index = whole(zxv_get(item, zxv_string("nativeIndex")));
    const WorkbookObject *same = workbook_object(book, sheet, index);
    read_drawing(item, &new[at]);
    bool known = same && same->kind == new[at].kind;
    new[at].element = known ? same->element : NULL;
    from[at] = known ? index : -1;
    good = new[at].kind < WORKBOOK_DRAWINGS;
  }
  int32_t next = 0;
  for (int32_t at = 0; good && at < old; at++) {
    const WorkbookObject *object = workbook_object(book, sheet, at);
    if (object->kind >= WORKBOOK_DRAWINGS) {
      order[count++] = *object;
      continue;
    }
    /* The program gives them back in the order it got them. */
    for (int32_t i = next; i < given; i++) {
      if (from[i] == at) {
        for (; next <= i; next++) {
          order[count++] = new[next];
        }
        break;
      }
    }
  }
  for (; good && next < given; next++) {
    order[count++] = new[next];
  }
  good = good && workbook_set_objects(book, sheet, order, count);
  for (int32_t at = 0; new && at < given; at++) {
    free((void *)new[at].label);
    free((void *)new[at].source);
  }
  free(new);
  free(order);
  free(from);
  return zxv_boolean(good);
}

/* ------------------------------------------------------------------------- charts */

static zx_value chart_count(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  int32_t sheet = integer(arguments, 0), count = 0;
  for (int32_t at = 0; at < workbook_object_count(book, sheet); at++) {
    count += workbook_object(book, sheet, at)->kind == WORKBOOK_CHART;
  }
  return zxv_number(count);
}

static void put(zx_value object, const char *name, zx_value value) {
  zxv_set(object, zxv_string(name), value);
}

static zx_value number_or_null(double number) {
  return isfinite(number) ? zxv_number(number) : zxv_null();
}

static zx_value color_text(uint32_t rgba) {
  static const char digits[] = "0123456789abcdef";
  char text[8] = "#";
  for (int at = 0; at < 6; at++) {
    text[1 + at] = digits[rgba >> (28 - 4 * at) & 15];
  }
  text[7] = 0;
  return zxv_string(rgba ? text : "");
}

static void add_text(void *state, const FormulaValue *value, const char *text,
                     size_t length) {
  (void)value;
  zxv_append(*(zx_value *)state, zxv_string_from_utf8(text, (unsigned int)length));
}

static void add_number(void *state, const FormulaValue *value, const char *text,
                       size_t length) {
  (void)text;
  (void)length;
  zxv_append(*(zx_value *)state,
             value->kind == FORMULA_NUMBER ? zxv_number(value->as.number) : zxv_null());
}

static zx_value chart_list(Workbook *book, int32_t sheet, const char *formula,
                           WorkbookChartVisit visit) {
  zx_value list = zxv_array();
  if (formula) {
    workbook_chart_values(book, sheet, formula, visit, &list);
  }
  return list;
}

/* Names and titles that cover several cells stand in one line. */
static zx_value chart_text(Workbook *book, int32_t sheet, const char *formula) {
  zx_value list = chart_list(book, sheet, formula, add_text);
  zx_value text = zxv_string("");
  for (int at = 0; at < zxv_length(list); at++) {
    zx_value item = zxv_get(list, zxv_number(at));
    if (at && zxv_length(item)) {
      text = zxv_concat(text, zxv_string(" "));
    }
    text = zxv_concat(text, item);
  }
  return text;
}

static zx_value chart_series(Workbook *book, int32_t sheet,
                             const WorkbookSeries *series) {
  zx_value item = zxv_object(), points = zxv_array();
  for (int32_t at = 0; at < series->point_count; at++) {
    zxv_append(points, zxv_record("index", zxv_number(series->points[at].index),
                                  "color", color_text(series->points[at].color)));
  }
  put(item, "name", chart_text(book, sheet, series->name));
  put(item, "color", color_text(series->color));
  put(item, "points", points);
  put(item, "labels", chart_list(book, sheet, series->labels, add_text));
  put(item, "x", chart_list(book, sheet, series->x, add_number));
  put(item, "values", chart_list(book, sheet, series->values, add_number));
  put(item, "sizes", chart_list(book, sheet, series->sizes, add_number));
  put(item, "line", zxv_boolean(series->line));
  put(item, "markers", zxv_boolean(series->markers));
  put(item, "smooth", zxv_boolean(series->smooth));
  put(item, "width", zxv_number(series->width));
  put(item, "showValues", zxv_boolean(series->show_values));
  put(item, "trend", zxv_string(series->trend ? "linear" : ""));
  return item;
}

static zx_value chart_plot(Workbook *book, int32_t sheet, const WorkbookPlot *plot) {
  static const char *const kinds[CHART_KINDS] = {
      "columns", "bars",    "lines", "areas", "pie",     "ring",
      "scatter", "bubbles", "radar", "stock", "surface", "surface3d", "waterfall",
      "funnel", "histogram", "pareto", "boxWhisker", "treemap", "sunburst", "regionMap"};
  static const char *const groupings[] = {"", "stacked", "percent"};
  zx_value item = zxv_object(), list = zxv_array();
  for (int32_t at = 0; at < plot->count; at++) {
    zxv_append(list, chart_series(book, sheet, &plot->series[at]));
  }
  put(item, "kind", zxv_string(kinds[plot->kind]));
  put(item, "grouping", zxv_string(groupings[plot->grouping]));
  put(item, "second", zxv_boolean(plot->second));
  put(item, "varied", zxv_boolean(plot->varied));
  put(item, "filled", zxv_boolean(plot->filled));
  put(item, "gap", zxv_number(plot->gap));
  put(item, "overlap", zxv_number(plot->overlap));
  put(item, "hole", zxv_number(plot->hole));
  put(item, "angle", zxv_number(plot->angle));
  if (plot->kind == CHART_HISTOGRAM || plot->kind == CHART_PARETO) {
    if (plot->has_underflow) put(item, "underflow", zxv_number(plot->underflow));
    if (plot->has_overflow) put(item, "overflow", zxv_number(plot->overflow));
    if (plot->aggregate) put(item, "aggregate", zxv_boolean(true));
    put(item, "binWidth", zxv_number(plot->bin_width));
    put(item, "binCount", zxv_number(plot->bin_count));
    put(item, "leftClosed", zxv_boolean(plot->left_closed));
  }
  if (plot->geography) put(item, "geography", zxv_string(plot->geography));
  if (plot->kind == CHART_BOX) put(item, "inclusiveQuartiles", zxv_boolean(plot->inclusive_quartiles));
  put(item, "series", list);
  return item;
}

static zx_value chart_axis(Workbook *book, int32_t sheet, const WorkbookAxis *axis,
                           const char *name) {
  zx_value item = zxv_object();
  put(item, "name", zxv_string(name));
  put(item, "title", chart_text(book, sheet, axis->title));
  put(item, "minimum", number_or_null(axis->minimum));
  put(item, "maximum", number_or_null(axis->maximum));
  put(item, "step", number_or_null(axis->step));
  put(item, "logarithmic", zxv_boolean(axis->logarithmic));
  put(item, "reversed", zxv_boolean(axis->reversed));
  put(item, "hidden", zxv_boolean(axis->hidden));
  put(item, "grid", zxv_boolean(axis->grid));
  put(item, "format", zxv_string(axis->format ? axis->format : ""));
  return item;
}

static zx_value chart_data(zx_value self, zx_value arguments) {
  static const char *const names[4] = {"x", "y", "x2", "y2"};
  static const char *const legends[] = {"", "top", "bottom", "left", "right"};
  Workbook *book = book_of(self);
  int32_t sheet = integer(arguments, 0), left = integer(arguments, 1);
  const WorkbookObject *object = NULL;
  for (int32_t at = 0; left >= 0 && at < workbook_object_count(book, sheet); at++) {
    object = workbook_object(book, sheet, at);
    left -= object->kind == WORKBOOK_CHART;
  }
  WorkbookChart *chart = object && left < 0 ? workbook_chart(book, object) : NULL;
  if (!chart) {
    return zxv_null();
  }
  double box[4];
  zx_value item = zxv_object(), axes = zxv_array(), plots = zxv_array();
  workbook_object_box(book, sheet, object, box);
  put(item, "left", zxv_number(box[0]));
  put(item, "top", zxv_number(box[1]));
  put(item, "right", zxv_number(box[2]));
  put(item, "bottom", zxv_number(box[3]));
  put(item, "title", chart_text(book, sheet, chart->title));
  put(item, "legend", zxv_string(legends[chart->legend]));
  for (int at = 0; at < 4; at++) {
    if (chart->axes[at].present) {
      zxv_append(axes, chart_axis(book, sheet, &chart->axes[at], names[at]));
    }
  }
  for (int32_t at = 0; at < chart->count; at++) {
    zxv_append(plots, chart_plot(book, sheet, &chart->plots[at]));
  }
  put(item, "axes", axes);
  put(item, "plots", plots);
  workbook_chart_free(chart);
  return item;
}

/* ---------------------------------------------------------- copies and undo steps */

/* The serial also distinguishes copies from undo steps at the same index. */
static zx_value held(zx_value self, int32_t at, double serial) {
  return zxv_list(argument(self, 0), zxv_number(at), zxv_number(serial));
}

static WorkbookClip **clip_of(zx_value state) {
  int32_t book = integer(state, 0), at = integer(state, 1);
  if (book < 0 || book >= entry_count || at < 0 || at >= entries[book].clip_count ||
      !entries[book].clips[at].value ||
      !zxv_equal(argument(state, 2), zxv_number(entries[book].clips[at].serial))) {
    zxv_throw(zxv_error(zxv_string("this copy was released")));
  }
  return &entries[book].clips[at].value;
}

static WorkbookStep **step_of(zx_value state) {
  int32_t book = integer(state, 0), at = integer(state, 1);
  if (book < 0 || book >= entry_count || at < 0 || at >= entries[book].step_count ||
      !entries[book].steps[at].value ||
      !zxv_equal(argument(state, 2), zxv_number(entries[book].steps[at].serial))) {
    zxv_throw(zxv_error(zxv_string("this undo step was released")));
  }
  return &entries[book].steps[at].value;
}

static zx_value clip_rows(zx_value state, zx_value arguments) {
  int32_t row_count, column_count;
  (void)arguments;
  workbook_clip_size(*clip_of(state), &row_count, &column_count);
  return zxv_number(row_count);
}

static zx_value clip_columns(zx_value state, zx_value arguments) {
  int32_t row_count, column_count;
  (void)arguments;
  workbook_clip_size(*clip_of(state), &row_count, &column_count);
  return zxv_number(column_count);
}

static zx_value clip_release(zx_value state, zx_value arguments) {
  WorkbookClip **clip = clip_of(state);
  (void)arguments;
  workbook_clip_free(*clip);
  *clip = NULL;
  return zxv_undefined();
}

static zx_value copy_range(zx_value self, zx_value arguments) {
  Entry *entry = entry_of(self);
  WorkbookArea area = area_of(arguments);
  int32_t at = 0;
  if (!available()) {
    return zxv_null();
  }
  while (at < entry->clip_count && entry->clips[at].value) {
    at++;
  }
  if (at == entry->clip_count) {
    ClipSlot *clips = realloc(entry->clips, ((size_t)at + 1) * sizeof *clips);
    if (!clips) {
      return zxv_null();
    }
    entry->clips = clips;
    entry->clip_count++;
  }
  entry->clips[at].value = workbook_copy(entry->book, integer(arguments, 0), &area);
  if (!entry->clips[at].value) {
    return zxv_null();
  }
  entry->clips[at].serial = ++last_serial;
  zx_value state = held(self, at, last_serial);
  return zxv_record("rows", zxv_bind(clip_rows, state), "columns",
                    zxv_bind(clip_columns, state), "release",
                    zxv_bind(clip_release, state), "held", state);
}

static zx_value paste_range(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  zx_value state = zxv_get(argument(arguments, 3), zxv_string("held"));
  return zxv_boolean(workbook_paste(book, integer(arguments, 0), integer(arguments, 1),
                                    integer(arguments, 2), *clip_of(state)));
}

static zx_value step_cells(zx_value state, zx_value arguments) {
  (void)arguments;
  return zxv_number(workbook_step_cells(*step_of(state)));
}

static zx_value step_uri(zx_value state, zx_value arguments) {
  (void)step_of(state);
  (void)arguments;
  return zxv_string("");
}

static zx_value step_release(zx_value state, zx_value arguments) {
  WorkbookStep **step = step_of(state);
  (void)arguments;
  workbook_step_free(entries[integer(state, 0)].book, *step);
  *step = NULL;
  return zxv_undefined();
}

static zx_value snapshot(zx_value self, zx_value arguments) {
  Entry *entry = entry_of(self);
  int32_t at = 0;
  (void)arguments;
  if (!available()) {
    return zxv_null();
  }
  while (at < entry->step_count && entry->steps[at].value) {
    at++;
  }
  if (at == entry->step_count) {
    StepSlot *steps = realloc(entry->steps, ((size_t)at + 1) * sizeof *steps);
    if (!steps) {
      return zxv_null();
    }
    entry->steps = steps;
    entry->step_count++;
  }
  entry->steps[at].value = workbook_snapshot(entry->book);
  if (!entry->steps[at].value) {
    return zxv_null();
  }
  entry->steps[at].serial = ++last_serial;
  zx_value state = held(self, at, last_serial);
  return zxv_record("cells", zxv_bind(step_cells, state), "uri",
                    zxv_bind(step_uri, state), "release", zxv_bind(step_release, state),
                    "held", state);
}

static zx_value restore(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  zx_value state = zxv_get(argument(arguments, 0), zxv_string("held"));
  return zxv_boolean(workbook_restore(book, *step_of(state)));
}

/* -------------------------------------------------------------------------- files */

static zx_value document(Workbook *book);

/* Whether a file name ends like that, whatever its letters. */
static bool ends_with(const char *name, const char *end) {
  size_t length = strlen(name), wanted = strlen(end);
  if (length < wanted) {
    return false;
  }
  for (size_t at = 0; at < wanted; at++) {
    char letter = name[length - wanted + at];
    if ((letter >= 'A' && letter <= 'Z' ? letter + 32 : letter) != end[at]) {
      return false;
    }
  }
  return true;
}

static zx_value fail(const char *reason) {
  zxv_throw(zxv_error(zxv_string(reason)));
  return zxv_null();
}

/* A table as text, each field as if somebody had typed it. */
static Workbook *open_text(const unsigned char *bytes, size_t length,
                           const char *name) {
  size_t size = 0;
  char *text = workbook_decode_text(bytes, length, &size);
  if (!text) {
    return NULL;
  }
  char separator[2] = {ends_with(name, ".tsv") || ends_with(name, ".tab")
                           ? '\t'
                           : workbook_find_separator(text, size),
                       0};
  zx_value table = zxv_string_from_utf8(text, (unsigned int)size);
  free(text);
  zx_value lines =
      zxv_call2(zxv_import("ziran/csv/csv", "parse"), table, zxv_string(separator));
  WorkbookHost host = {NULL, now, zone, random_number, NULL};
  Workbook *book = workbook_create(&host);
  const char *own = name;
  for (const char *at = name; *at; at++) {
    own = *at == '/' || *at == '\\' ? at + 1 : own;
  }
  if (book && *own) {
    workbook_rename_sheet(book, 0, own);
  }
  bool good = book != NULL;
  for (int32_t row = 0; good && row < zxv_length(lines); row++) {
    zx_value line = zxv_get(lines, zxv_number(row));
    for (int32_t column = 0; good && column < zxv_length(line); column++) {
      zx_value field = zxv_get(line, zxv_number(column));
      if (!zxv_length(field)) {
        continue;
      }
      char *typed = zxv_utf8(field);
      good = typed && workbook_set_cell(book, 0, row, column, typed, strlen(typed));
      free(typed);
    }
  }
  if (!good) {
    workbook_free(book);
    return NULL;
  }
  workbook_start(book);
  return book;
}

static zx_value open_workbook(zx_value source, zx_value called) {
  double count = zxv_length(source);
  if (!(count >= 0 && count < 1073741824.0)) {
    return fail("This file is too large");
  }
  size_t length = (size_t)count;
  unsigned char *bytes = malloc(length + 1);
  char *name = zxv_is_string(called) ? zxv_utf8(called) : calloc(1, 1);
  if (!bytes || !name) {
    free(bytes);
    free(name);
    return fail("There is not enough memory");
  }
  for (size_t at = 0; at < length; at++) {
    bytes[at] = (unsigned char)zxv_as_number(zxv_get(source, zxv_number((double)at)));
  }
  const char *problem = "This table is too large";
  bool table = ends_with(name, ".csv") || ends_with(name, ".tsv") ||
               ends_with(name, ".tab") || ends_with(name, ".txt");
  WorkbookHost host = {NULL, now, zone, random_number, NULL};
  Workbook *book = table ? open_text(bytes, length, name)
                         : workbook_open(&host, bytes, length, &problem);
  free(bytes);
  free(name);
  return book ? document(book) : fail(problem);
}

static zx_value csv_text(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  zx_value sheet = argument(arguments, 0);
  int32_t at = zxv_is_number(sheet) ? whole(sheet) : 0;
  int32_t row_count, column_count;
  if (at < 0 || at >= workbook_sheet_count(book)) {
    return zxv_null();
  }
  workbook_extent(book, at, &row_count, &column_count);
  zx_value lines = zxv_array();
  for (int32_t row = 0; row < row_count; row++) {
    zx_value line = zxv_array();
    int32_t used = 0;
    for (int32_t column = 0; column < column_count; column++) {
      size_t length;
      const char *text = workbook_export_text(book, at, row, column, &length);
      if (!length) {
        continue;
      }
      for (; used < column; used++) {
        zxv_append(line, zxv_string(""));
      }
      zxv_append(line, zxv_string_from_utf8(text, (unsigned int)length));
      used++;
    }
    if (!used) {
      zxv_append(line, zxv_string(""));
    }
    zxv_append(lines, line);
  }
  return zxv_call2(zxv_import("ziran/csv/csv", "format"), lines, zxv_string(","));
}

/* The bytes of a file of the kind that NAME ends with. */
static zx_value file_bytes(zx_value self, zx_value arguments) {
  Workbook *book = book_of(self);
  char *name = text_of(argument(arguments, 0));
  bool ods = ends_with(name, ".ods"), table = ends_with(name, ".csv");
  bool excel = ends_with(name, ".xlsx");
  bool known = excel || ods || table || ends_with(name, ".gnumeric");
  size_t length = 0;
  unsigned char *bytes = NULL;
  free(name);
  if (!known) {
    return zxv_null();
  }
  if (table) {
    zx_value text = csv_text(self, zxv_array());
    bytes = (unsigned char *)zxv_utf8(zxv_concat(text, zxv_string("\n")));
    length = bytes ? strlen((char *)bytes) : 0;
  } else {
    bytes = workbook_save(book,
                          excel ? WORKBOOK_XLSX
                          : ods ? WORKBOOK_ODS
                                : WORKBOOK_GNUMERIC,
                          &length);
  }
  if (!bytes) {
    return zxv_null();
  }
  zx_value result = zxv_new_bytes(zxv_number((double)length));
  for (size_t at = 0; at < length; at++) {
    zxv_set(result, zxv_number((double)at), zxv_number(bytes[at]));
  }
  free(bytes);
  return result;
}

/* ------------------------------------------------------------------------ objects */

static void method(zx_value object, const char *name, zx_value function) {
  put(object, name, function);
}

static zx_value document(Workbook *book) {
  if (!available()) {
    workbook_free(book);
    return zxv_null();
  }
  int32_t at = 0;
  while (at < entry_count && entries[at].book) {
    at++;
  }
  if (at == entry_count) {
    Entry *larger = realloc(entries, ((size_t)at + 1) * sizeof *larger);
    if (!larger) {
      workbook_free(book);
      return zxv_null();
    }
    entries = larger;
    entry_count++;
  }
  memset(&entries[at], 0, sizeof entries[at]);
  entries[at].book = book;
  entries[at].serial = ++last_serial;
  zx_value self = zxv_list(zxv_number(at), zxv_number(last_serial));
  zx_value object = zxv_object();
  method(object, "free", zxv_bind(close_book, self));
  method(object, "revision", zxv_bind(revision, self));
  method(object, "importOmissions", zxv_bind(import_omissions, self));
  method(object, "unsupportedFunctions", zxv_bind(unsupported_functions, self));
  method(object, "sheetCount", zxv_bind(sheet_count, self));
  method(object, "sheetName", zxv_bind(sheet_name, self));
  method(object, "sheetVisible", zxv_bind(sheet_visible, self));
  method(object, "setSheetVisible", zxv_bind(set_sheet_visible, self));
  method(object, "addSheet", zxv_bind(add_sheet, self));
  method(object, "renameSheet", zxv_bind(rename_sheet, self));
  method(object, "duplicateSheet", zxv_bind(duplicate_sheet, self));
  method(object, "moveSheet", zxv_bind(move_sheet, self));
  method(object, "deleteSheet", zxv_bind(delete_sheet, self));
  method(object, "setSheetTabColor", zxv_bind(set_sheet_tab_color, self));
  method(object, "sheetTabColor", zxv_bind(sheet_tab_color, self));
  method(object, "rows", zxv_bind(rows, self));
  method(object, "columns", zxv_bind(columns, self));
  method(object, "sheetLayout", zxv_bind(sheet_layout, self));
  method(object, "cellCount", zxv_bind(cell_count, self));
  method(object, "cellText", zxv_bind(cell_text, self));
  method(object, "cellDisplay", zxv_bind(cell_display, self));
  method(object, "cellValue", zxv_bind(cell_value, self));
  method(object, "setCell", zxv_bind(set_cell, self));
  method(object, "setArray", zxv_bind(set_array, self));
  method(object, "setName", zxv_bind(set_name, self));
  method(object, "evaluate", zxv_bind(evaluate, self));
  method(object, "evaluateChanged", zxv_bind(evaluate_changed, self));
  method(object, "editStructure", zxv_bind(edit_structure, self));
  method(object, "rowHidden", zxv_bind(row_hidden, self));
  method(object, "colHidden", zxv_bind(column_hidden, self));
  method(object, "setRowsHidden", zxv_bind(set_rows_hidden, self));
  method(object, "setColumnsHidden", zxv_bind(set_columns_hidden, self));
  method(object, "colWidth", zxv_bind(column_width, self));
  method(object, "rowHeight", zxv_bind(row_height, self));
  method(object, "setColumnWidth", zxv_bind(set_column_width, self));
  method(object, "setRowHeight", zxv_bind(set_row_height, self));
  method(object, "colDistancePts", zxv_bind(column_distance, self));
  method(object, "rowDistancePts", zxv_bind(row_distance, self));
  method(object, "cellMerge", zxv_bind(cell_merge, self));
  method(object, "cellStyle", zxv_bind(cell_style, self));
  method(object, "styleRange", zxv_bind(style_range, self));
  method(object, "formatRange", zxv_bind(format_range, self));
  method(object, "getObjects", zxv_bind(get_objects, self));
  method(object, "setObjects", zxv_bind(set_objects, self));
  method(object, "copyRange", zxv_bind(copy_range, self));
  method(object, "pasteRange", zxv_bind(paste_range, self));
  method(object, "snapshot", zxv_bind(snapshot, self));
  method(object, "restore", zxv_bind(restore, self));
  method(object, "csvText", zxv_bind(csv_text, self));
  method(object, "fileBytes", zxv_bind(file_bytes, self));
  method(object, "chartCount", zxv_bind(chart_count, self));
  method(object, "chart", zxv_bind(chart_data, self));
  return object;
}

static zx_value create_workbook(void) {
  WorkbookHost host = {NULL, now, zone, random_number, NULL};
  Workbook *book = workbook_create(&host);
  return book ? document(book) : zxv_null();
}

static void zx_module_init(void) {
  zxv_type_source(
      "export interface AxisSpan { first: number; last: number; points: number; "
      "hidden: boolean; }\n"
      "export interface CellPosition { row: number; column: number; }\n"
      "export interface SheetLayout { id: number; features: string[]; cells: "
      "CellPosition[]; styles: "
      "MergeRange[]; merges: MergeRange[]; "
      "rows: AxisSpan[]; columns: AxisSpan[]; defaultWidth: number; defaultHeight: "
      "number; }\n"
      "export interface MergeRange { startRow: number; startCol: number; endRow: "
      "number; endCol: number; }\n"
      "export interface CellStyle { dataBarRgba: number; dataBarStart: number; "
      "dataBarEnd: number; iconSet: string; iconIndex: number; hideValue: boolean; "
      "bgRgba: number; fgRgba: number; hasBg: boolean; "
      "hasFg: boolean; bold: boolean; italic: boolean; underline: boolean; strike: "
      "boolean; alignH: number; alignV: number; indent: number; script: number; wrap: "
      "boolean; fontSize: number; fontName: string; format: string; borderTopRgba: "
      "number; borderBottomRgba: number; borderLeftRgba: number; borderRightRgba: "
      "number; borderTopWidth: number; borderBottomWidth: number; borderLeftWidth: "
      "number; borderRightWidth: number; doubleBorders: number; }\n"
      "export interface TabColor { bgRgba: number; fgRgba: number; hasBg: boolean; "
      "hasFg: boolean; }\n"
      "export interface SheetObject { kind: number; row: number; column: number; "
      "endRow: number; endColumn: number; value: number; label: string; source?: "
      "string; nativeIndex?: number; }\n"
      "export interface CellError { error: string; }\n"
      "export type CellValue = number | string | boolean | null | CellError;\n"
      "export interface Clipboard { rows: () => number; columns: () => number; "
      "release: () => void; }\n"
      "export interface Snapshot { cells: () => number; uri: () => string; release: () "
      "=> void; }\n"
      "export interface Workbook { free: () => void; revision: () => number; "
      "importOmissions: () => string[]; "
      "unsupportedFunctions: () => string[]; "
      "sheetLayout: (sheet: number, limit: number) => SheetLayout | null; "
      "sheetCount: () => number; sheetName: (sheet: number) => string; sheetVisible: "
      "(sheet: number) => boolean; setSheetVisible: (sheet: number, visible: boolean) "
      "=> boolean; addSheet: (name: string) => boolean; renameSheet: (sheet: number, "
      "name: string) => boolean; duplicateSheet: (sheet: number, name: string) => "
      "boolean; moveSheet: (sheet: number, destination: number) => boolean; "
      "deleteSheet: (sheet: number) => boolean; setSheetTabColor: (sheet: number, "
      "rgba: number) => boolean; sheetTabColor: (sheet: number) => TabColor | null; "
      "rows: (sheet: number) => number; columns: (sheet: number) => number; cellCount: "
      "() => number; cellText: (sheet: number, row: number, column: number) => string; "
      "cellDisplay: (sheet: number, row: number, column: number) => string; cellValue: "
      "(sheet: number, row: number, column: number) => CellValue; setCell: (sheet: "
      "number, row: number, column: number, text: string) => boolean; setArray: "
      "(sheet: number, top: number, left: number, bottom: number, right: number, text: "
      "string) => boolean; setName: (name: string, formula: string | null, sheet?: "
      "number) => boolean; evaluate: () => void; evaluateChanged: (sheet: number) => "
      "void; editStructure: (sheet: number, at: number, count: number, rows: boolean, "
      "insert: boolean) => boolean; rowHidden: (sheet: number, row: number) => "
      "boolean; colHidden: (sheet: number, column: number) => boolean; setRowsHidden: "
      "(sheet: number, first: number, last: number, hidden: boolean) => boolean; "
      "setColumnsHidden: (sheet: number, first: number, last: number, hidden: boolean) "
      "=> boolean; colWidth: (sheet: number, column: number) => number; rowHeight: "
      "(sheet: number, row: number) => number; setColumnWidth: (sheet: number, first: "
      "number, last: number, pixels: number) => boolean; setRowHeight: (sheet: number, "
      "first: number, last: number, pixels: number) => boolean; colDistancePts: "
      "(sheet: number, from: number, to: number) => number; rowDistancePts: (sheet: "
      "number, from: number, to: number) => number; cellMerge: (sheet: number, row: "
      "number, column: number) => MergeRange | null; cellStyle: (sheet: number, row: "
      "number, column: number) => CellStyle | null; styleRange: (sheet: number, top: "
      "number, left: number, bottom: number, right: number, backRgba: number, inkRgba: "
      "number, bold: boolean) => boolean; formatRange: (sheet: number, top: number, "
      "left: number, bottom: number, right: number, command: number) => boolean; "
      "getObjects: (sheet: number) => SheetObject[]; setObjects: (sheet: number, "
      "objects: SheetObject[]) => boolean; copyRange: (sheet: number, top: number, "
      "left: number, bottom: number, right: number) => Clipboard | null; pasteRange: "
      "(sheet: number, row: number, column: number, clipboard: Clipboard) => boolean; "
      "snapshot: () => Snapshot | null; restore: (snapshot: Snapshot) => boolean; "
      "csvText: (sheet?: number) => string | null; fileBytes: (name: string) => "
      "Uint8Array | null; chartCount: (sheet: number) => number; chart: (sheet: "
      "number, "
      "index: number) => SheetChart | null; }\n"
      "export interface ChartPoint { index: number; color: string; }\n"
      "export interface ChartSeries { name: string; color: string; points: "
      "ChartPoint[]; "
      "labels: string[]; x: (number | null)[]; values: (number | null)[]; sizes: "
      "(number "
      "| null)[]; line: boolean; markers: boolean; smooth: boolean; width: number; "
      "showValues: boolean; trend: string; }\n"
      "export interface ChartPlot { geography?: string; underflow?: number; overflow?: number; aggregate?: boolean; "
      "binWidth?: number; binCount?: number; leftClosed?: boolean; "
      "inclusiveQuartiles?: boolean; kind: string; grouping: string; second: boolean; "
      "varied: boolean; filled: boolean; gap: number; overlap: number; hole: number; "
      "angle: number; series: ChartSeries[]; }\n"
      "export interface ChartAxis { name: string; title: string; minimum: number | "
      "null; "
      "maximum: number | null; step: number | null; logarithmic: boolean; reversed: "
      "boolean; hidden: boolean; grid: boolean; format: string; }\n"
      "export interface SheetChart { left: number; top: number; right: number; bottom: "
      "number; title: string; legend: string; axes: ChartAxis[]; plots: ChartPlot[]; "
      "}\n"
      "export declare const createWorkbook: () => Workbook | null;\n"
      "export declare const openWorkbook: (bytes: Uint8Array | number[], name?: "
      "string) "
      "=> Workbook;\n");
  zxv_load("../formula/calculate.c");
  zxv_load("./cells.c");
  zxv_load("./looks.c");
  zxv_load("./links.c");
  zxv_load("./document.c");
  zxv_load("./copy.c");
  zxv_load("./commands.c");
  zxv_load("./xml.c");
  zxv_load("./files.c");
  zxv_load("./follow.c");
  zxv_load("./text.c");
  zxv_load("./gnumeric.c");
  zxv_load("./charts.c");
  zxv_load("./pictures.c");
  zxv_load("./shapes.c");
  zxv_load("./xlsx_tables.c");
  zxv_load("./xlsx.c");
  zxv_load("./xlsx_write.c");
  zxv_load("./filters.c");
  zxv_load("./visuals.c");
  zxv_load("./xlsx_pivots.c");
  zxv_load("./pivot_refresh.c");
  zxv_load("./xlsx_looks.c");
  zxv_load("./xlsx_drawings.c");
  zxv_load("./xlsx_geography.c");
  zxv_load("./xlsx_charts.c");
  zxv_load("./ods.c");
  zxv_load("./ods_charts.c");
  zxv_load("./ods_formula.c");
  zxv_load("./ods_formats.c");
  zxv_load("./ods_looks.c");
  zxv_load("./ods_objects.c");
  zxv_load("./ods_styles.c");
  zxv_load("./ods_write.c");
  zxv_load("./ods_write_charts.c");
  zxv_load("../zip/archive.c");
  zxv_load("../zip/build.c");
  zxv_load("../zip/codecs.c");
  zxv_load("../zip/deflate.c");
  zxv_export("createWorkbook", zxv_callback(create_workbook));
  zxv_export("openWorkbook", zxv_callback(open_workbook));
}
