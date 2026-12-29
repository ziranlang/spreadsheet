#include "store.h"

#include <float.h>

/* Documents: their sheets, cells, names and undo steps. */

Workbook *workbook_create(const WorkbookHost *host) {
  Workbook *book = workbook_obtain(NULL, sizeof *book);
  if (!book) {
    return NULL;
  }
  if (host) {
    book->host = *host;
  }
  workbook_connect_host(book);
  book->iterate = true;
  book->iterations = 100;
  book->tolerance = 0.001;
  book->stale = true;
  book->plain.format = "General";
  book->plain.font = "Sans";
  book->plain.size = 10;
  book->plain.ink = 0x000000ff;
  book->plain.fill = 0xffffffff;
  book->plain.align = WORKBOOK_ALIGN_GENERAL;
  book->plain.vertical = WORKBOOK_VERTICAL_BOTTOM;
  for (int side = 0; side < WORKBOOK_BORDERS; side++) {
    book->plain.borders[side].color = 0x000000ff;
  }
  if (!workbook_append_sheet(book, workbook_new_sheet(book, "Sheet1"))) {
    workbook_free(book);
    return NULL;
  }
  return book;
}

static void drop_names(Names *names) {
  if (names && --names->references == 0) {
    for (int32_t at = 0; at < names->count; at++) {
      workbook_drop_formula(names->items[at].formula);
    }
    free(names->order);
    free(names->items);
    free(names);
  }
}

void workbook_free(Workbook *book) {
  if (!book) {
    return;
  }
  for (int32_t at = 0; at < book->sheet_count; at++) {
    workbook_drop_sheet(book, book->sheets[at]);
  }
  workbook_step_free(book, book->xlsx_baseline);
  free(book->xlsx_bytes);
  free(book->sheets);
  drop_names(book->names);
  workbook_free_links(&book->links);
  for (int32_t at = 0; at < book->texts.room; at++) {
    free((void *)book->texts.items[at]);
  }
  free((void *)book->texts.items);
  for (int at = 0; at < LOOK_LISTS; at++) {
    for (KeptLook *look = book->looks[at], *next; look; look = next) {
      next = look->next;
      free(look);
    }
  }
  formula_arena_free(&book->arena);
  formula_arena_free(&book->answers);
  formula_arena_free(&book->visual_storage);
  formula_arena_free(&book->table_storage);
  formula_arena_free(&book->pivot_storage);
  formula_tree_free(book->asked);
  free(book);
}

uint32_t workbook_revision(const Workbook *book) {
  return book->revision;
}

bool workbook_changed(Workbook *book) {
  book->revision++;
  book->stale = true;
  return !book->failed;
}

void workbook_prepare(Workbook *book) {
  if (book->stale) {
    book->visual_generation++;
    book->stale = false;
    book->failed = false;
    workbook_mark_changing(book);
  }
}

void workbook_calculate(Workbook *book) {
  workbook_unlink(book);
  workbook_changed(book);
}

void workbook_refresh(Workbook *book) {
  book->stale = true;
}

/* -------------------------------------------------------------------------- sheets */

static const Sheet *sheet_at(const Workbook *book, int32_t sheet) {
  return sheet >= 0 && sheet < book->sheet_count ? book->sheets[sheet] : NULL;
}

Sheet *workbook_new_sheet(Workbook *book, const char *name) {
  Sheet *sheet = workbook_obtain(book, sizeof *sheet);
  if (sheet) {
    sheet->references = 1;
    sheet->id = book->next_id++;
    sheet->visible = true;
    sheet->name = workbook_text(book, name, strlen(name));
    if (!sheet->name) {
      free(sheet);
      return NULL;
    }
  }
  return sheet;
}

void workbook_drop_merges(Merges *merges) {
  if (merges && --merges->references == 0) {
    for (int32_t i = 0; i < merges->block_count; i++) {
      free(merges->blocks[i].items);
    }
    free(merges->blocks);
    free(merges->items);
    free(merges);
  }
}

static void drop_objects(Objects *objects) {
  if (objects && --objects->references == 0) {
    free(objects->items);
    free(objects);
  }
}

void workbook_drop_sheet(Workbook *book, Sheet *sheet) {
  if (sheet && --sheet->references == 0) {
    workbook_drop_cells(book, &sheet->cells);
    workbook_drop_looks(sheet->looks);
    workbook_drop_sizes(sheet->rows);
    workbook_drop_sizes(sheet->columns);
    workbook_drop_merges(sheet->merges);
    drop_objects(sheet->objects);
    free(sheet);
  }
}

/* Another sheet record that shares every part. */
static Sheet *share_sheet(Workbook *book, const Sheet *sheet) {
  Sheet *copy = workbook_obtain(book, sizeof *copy);
  if (copy) {
    *copy = *sheet;
    copy->references = 1;
    copy->cells = workbook_hold_cells(&sheet->cells);
    workbook_hold_looks(copy->looks);
    workbook_hold_sizes(copy->rows);
    workbook_hold_sizes(copy->columns);
    if (copy->merges) {
      copy->merges->references++;
    }
    if (copy->objects) {
      copy->objects->references++;
    }
  }
  return copy;
}

Sheet *workbook_edit(Workbook *book, int32_t at) {
  book->failed = false;
  if (at < 0 || at >= book->sheet_count) {
    return NULL;
  }
  Sheet *sheet = book->sheets[at];
  if (sheet->references > 1) {
    Sheet *copy = share_sheet(book, sheet);
    if (!copy) {
      return NULL;
    }
    sheet->references--;
    book->sheets[at] = copy;
    sheet = copy;
  }
  return sheet;
}

static bool place_sheet(Workbook *book, Sheet *sheet, int32_t at) {
  void *sheets = book->sheets;
  bool room = sheet && workbook_grow(book, &sheets, &book->sheet_room,
                                     book->sheet_count, sizeof(Sheet *));
  book->sheets = sheets;
  if (!room) {
    workbook_drop_sheet(book, sheet);
    return false;
  }
  memmove(&book->sheets[at + 1], &book->sheets[at],
          (size_t)(book->sheet_count - at) * sizeof(Sheet *));
  book->sheets[at] = sheet;
  book->sheet_count++;
  return true;
}

bool workbook_append_sheet(Workbook *book, Sheet *sheet) {
  return place_sheet(book, sheet, book->sheet_count);
}

/* Inspect the parsed calls, including unselected branches and defined names.
 * A cached result can hide an unsupported call in the displayed cell value. */
typedef struct MissingCall {
  const char *name;
  size_t length;
  struct MissingCall *next;
} MissingCall;

typedef struct {
  MissingCall *slots[256];
  WorkbookFunctionVisit visit;
  void *state;
  FormulaArena *arena;
} MissingCalls;

static bool inspect_calls(MissingCalls *calls, const Formula *formula) {
  const FormulaTree *tree = formula->tree->tree;
  if (!tree->incomplete) {
    return true;
  }
  for (int32_t i = 0; i < tree->token_count; i++) {
    const FormulaToken *token = &tree->tokens[i];
    if (token->kind != FORMULA_TOKEN_FUNCTION) {
      continue;
    }
    const char *name = tree->text + token->start;
    size_t length = token->end - token->start;
    const FormulaFunction *function = formula_function(name, length);
    if (function && function->run) {
      continue;
    }
    if (function) {
      name = function->name;
      length = strlen(name);
    }
    unsigned hash = 0;
    for (size_t j = 0; j < length; j++) {
      hash = hash * 31 + ((unsigned char)name[j] | 32u);
    }
    MissingCall **slot = &calls->slots[hash % 256];
    MissingCall *item = *slot;
    while (item && formula_compare_text(item->name, item->length, name, length)) {
      item = item->next;
    }
    if (item) {
      continue;
    }
    item = formula_allocate(calls->arena, sizeof *item);
    if (!item) {
      return false;
    }
    *item = (MissingCall){name, length, *slot};
    *slot = item;
    calls->visit(calls->state, name, length);
  }
  return true;
}

bool workbook_unsupported_functions(Workbook *book, WorkbookFunctionVisit visit,
                                    void *state) {
  FormulaMark mark = formula_mark(&book->arena);
  MissingCalls calls = {0};
  calls.visit = visit;
  calls.state = state;
  calls.arena = &book->arena;
  bool good = true;
  for (int32_t i = 0; good && book->names && i < book->names->count; i++) {
    good = inspect_calls(&calls, book->names->items[i].formula);
  }
  for (int32_t i = 0; good && i < book->sheet_count; i++) {
    Cursor cursor = workbook_cursor(&book->sheets[i]->cells, NULL);
    for (Cell *cell; good && (cell = workbook_next(&cursor));) {
      if (cell->formula && (!cell->part || (!cell->part->row && !cell->part->column))) {
        good = inspect_calls(&calls, cell->formula);
      }
    }
  }
  formula_release(&book->arena, mark);
  return good;
}

int32_t workbook_sheet_count(const Workbook *book) {
  return book->sheet_count;
}

const char *workbook_sheet_name(const Workbook *book, int32_t sheet) {
  const Sheet *found = sheet_at(book, sheet);
  return found ? found->name : "";
}

bool workbook_sheet_visible(const Workbook *book, int32_t sheet) {
  const Sheet *found = sheet_at(book, sheet);
  return !found || found->visible;
}

static bool another_visible(const Workbook *book, int32_t sheet) {
  for (int32_t at = 0; at < book->sheet_count; at++) {
    if (at != sheet && book->sheets[at]->visible) {
      return true;
    }
  }
  return false;
}

bool workbook_show_sheet(Workbook *book, int32_t sheet, bool visible) {
  if (!visible && !another_visible(book, sheet)) {
    return false;
  }
  Sheet *edited = workbook_edit(book, sheet);
  if (!edited) {
    return false;
  }
  edited->visible = visible;
  edited->secret = edited->secret && !visible;
  return workbook_changed(book);
}

static bool name_free(const Workbook *book, const char *name, int32_t current) {
  int characters = 0;
  for (const char *at = name; *at; at++) {
    characters += (*at & 0xc0) != 0x80;
    if (strchr("[]:*?/\\", *at)) {
      return false;
    }
  }
  int32_t taken = workbook_find_sheet(book, name, strlen(name));
  return characters > 0 && characters <= WORKBOOK_NAME_LENGTH &&
         (taken < 0 || taken == current);
}

bool workbook_add_sheet(Workbook *book, const char *name) {
  book->failed = false;
  if (!name_free(book, name, -1) || book->sheet_count >= WORKBOOK_SHEETS ||
      !workbook_append_sheet(book, workbook_new_sheet(book, name))) {
    return false;
  }
  workbook_unlink(book);
  return workbook_changed(book);
}

/* Formulas often follow each other with the same text, so the last one is kept. */
typedef struct {
  const Formula *formula;
  const FormulaTree *tree;
  Formula *next;
  bool changed;
} LastFormula;

static bool follow_formula(Workbook *book, const Formula *formula, const char *old,
                           const char *name, LastFormula *last) {
  if (last->formula == formula) {
    return last->changed;
  }
  if (last->tree == formula->tree->tree) {
    Formula *next = last->changed
                        ? workbook_formula_at(book, last->next->tree, formula->row,
                                              formula->column, formula->array)
                        : NULL;
    workbook_drop_formula(last->next);
    last->next = next;
    last->formula = formula;
    return last->changed;
  }
  workbook_drop_formula(last->next);
  last->formula = formula;
  last->tree = formula->tree->tree;
  last->next = NULL;
  FormulaMark mark = formula_mark(&book->arena);
  FormulaText text;
  memset(&text, 0, sizeof text);
  text.arena = &book->arena;
  if (formula_rename_sheet(last->tree, old, strlen(old), name, name ? strlen(name) : 0,
                           &text) &&
      !text.failed) {
    last->next = workbook_new_formula(book, text.text, text.length, formula->row,
                                      formula->column, formula->array);
  }
  last->changed = last->next != NULL;
  formula_release(&book->arena, mark);
  return last->changed;
}

/* Replaces each formula with what formula_rename_sheet makes of it, in sheet AT or,
 * when CLIP is given, in copied cells. */
static void follow_cells(Workbook *book, int32_t at, WorkbookClip *clip,
                         const char *old, const char *name) {
  Cells cells = workbook_hold_cells(clip ? &clip->cells : &book->sheets[at]->cells);
  Cursor cursor = workbook_cursor(&cells, NULL);
  LastFormula last = {NULL, NULL, NULL, false};
  for (Cell *cell; (cell = workbook_next(&cursor)) && !book->failed;) {
    if (!cell->formula || !cell->formula->tree->tree->reference_count ||
        !follow_formula(book, cell->formula, old, name, &last) || !last.next) {
      continue;
    }
    Sheet *sheet = clip ? NULL : workbook_edit(book, at);
    Cell *made = clip || sheet
                     ? workbook_moved_cell(book, cell, workbook_hold_formula(last.next))
                     : NULL;
    if (made) {
      workbook_store(book, clip ? &clip->cells : &sheet->cells, cursor.row,
                     cursor.column, made);
    }
  }
  workbook_drop_formula(last.next);
  workbook_drop_cells(book, &cells);
}

/* Changes formulas for the new name of a sheet, or NULL for a deleted one. */
static bool follow_sheet(Workbook *book, const char *old, const char *name) {
  for (int32_t at = 0; at < book->sheet_count; at++) {
    follow_cells(book, at, NULL, old, name);
    workbook_follow_pivots(book, at, old, name, NULL);
  }
  for (WorkbookClip *clip = book->clips; clip; clip = clip->next) {
    follow_cells(book, 0, clip, old, name);
  }
  return workbook_follow(book, -1, NULL, old, name);
}

static Names *own_names(Workbook *book) {
  Names *old = book->names;
  if (old && old->references == 1) {
    return old;
  }
  Names *names = workbook_obtain(book, sizeof *names);
  if (!names) {
    return NULL;
  }
  names->references = 1;
  if (old && old->count) {
    names->items = workbook_obtain(book, (size_t)old->count * sizeof(Name));
    if (!names->items) {
      free(names);
      return NULL;
    }
    names->count = old->count;
    for (int32_t at = 0; at < old->count; at++) {
      names->items[at] = old->items[at];
      workbook_hold_formula(names->items[at].formula);
    }
  }
  drop_names(old);
  book->names = names;
  return names;
}

/* Gives every name the formula that CHANGE makes of its text. */
static bool change_names(Workbook *book, TextChange change, const void *state) {
  Names *names = book->names && book->names->count ? own_names(book) : NULL;
  for (int32_t at = 0; names && at < names->count; at++) {
    Name *name = &names->items[at];
    FormulaMark mark = formula_mark(&book->arena);
    FormulaText text;
    memset(&text, 0, sizeof text);
    text.arena = &book->arena;
    int32_t home = -1;
    for (int32_t i = 0; i < book->sheet_count; i++) {
      home = book->sheets[i]->id == name->sheet ? i : home;
    }
    if (change(state, name->formula->tree->tree, home, &text) && !text.failed) {
      Formula *next =
          workbook_new_formula(book, text.text, text.length, name->formula->row,
                               name->formula->column, name->formula->array);
      if (next) {
        workbook_drop_formula(name->formula);
        name->formula = next;
      }
    }
    formula_release(&book->arena, mark);
  }
  return !book->failed;
}

typedef struct {
  const char *old, *name;
  /* Only names of this sheet, or -1 for all. */
  int32_t home;
} Renamed;

static bool rename_text(const void *state, const FormulaTree *tree, int32_t home,
                        FormulaText *out) {
  const Renamed *renamed = state;
  return (renamed->home < 0 || renamed->home == home) &&
         formula_rename_sheet(tree, renamed->old, strlen(renamed->old), renamed->name,
                              renamed->name ? strlen(renamed->name) : 0, out);
}

bool workbook_rename_sheet(Workbook *book, int32_t at, const char *name) {
  if (!sheet_at(book, at) || !name_free(book, name, at)) {
    return false;
  }
  Renamed renamed = {book->sheets[at]->name, name, -1};
  Sheet *sheet = workbook_edit(book, at);
  const char *kept = sheet ? workbook_text(book, name, strlen(name)) : NULL;
  if (!kept) {
    return false;
  }
  if (strcmp(renamed.old, kept)) {
    sheet->name = kept;
    follow_sheet(book, renamed.old, kept);
    change_names(book, rename_text, &renamed);
    workbook_unlink(book);
  }
  return workbook_changed(book);
}

bool workbook_duplicate_sheet(Workbook *book, int32_t at, const char *name) {
  const Sheet *source = sheet_at(book, at);
  book->failed = false;
  if (!source || !name_free(book, name, -1) || book->sheet_count >= WORKBOOK_SHEETS) {
    return false;
  }
  Sheet *copy = share_sheet(book, source);
  if (!copy) {
    return false;
  }
  copy->id = book->next_id++;
  copy->tables = NULL;
  copy->visible = true;
  copy->name = workbook_text(book, name, strlen(name));
  if (!copy->name) {
    workbook_drop_sheet(book, copy);
    return false;
  }
  /* Results belong to one place, so formulas are not shared between sheets. */
  Cursor cursor = workbook_cursor(&source->cells, NULL);
  for (Cell *cell; (cell = workbook_next(&cursor)) && !book->failed;) {
    if (cell->formula) {
      workbook_store(
          book, &copy->cells, cursor.row, cursor.column,
          workbook_moved_cell(book, cell, workbook_hold_formula(cell->formula)));
    }
  }
  if (book->failed || !place_sheet(book, copy, at + 1)) {
    if (book->failed) {
      workbook_drop_sheet(book, copy);
    }
    return false;
  }
  /* What named the sheet itself now names the copy. */
  follow_cells(book, at + 1, NULL, book->sheets[at]->name, copy->name);
  workbook_follow(book, at + 1, NULL, book->sheets[at]->name, copy->name);
  workbook_follow_pivots(book, at + 1, book->sheets[at]->name, copy->name, NULL);
  int32_t count = book->names ? book->names->count : 0;
  for (int32_t i = 0; i < count; i++) {
    const Name *item = &book->names->items[i];
    if (item->sheet == book->sheets[at]->id) {
      Names *names = own_names(book);
      void *items = names ? names->items : NULL;
      int32_t room = names ? names->count : 0;
      if (names && workbook_grow(book, &items, &room, names->count, sizeof(Name))) {
        names->items = items;
        names->items[names->count] = names->items[i];
        names->items[names->count].sheet = copy->id;
        workbook_hold_formula(names->items[names->count++].formula);
      }
    }
  }
  Renamed renamed = {book->sheets[at]->name, copy->name, at + 1};
  change_names(book, rename_text, &renamed);
  workbook_unlink(book);
  return workbook_changed(book);
}

bool workbook_move_sheet(Workbook *book, int32_t from, int32_t to) {
  if (!sheet_at(book, from) || !sheet_at(book, to)) {
    return false;
  }
  Sheet *sheet = book->sheets[from];
  int32_t first = from < to ? from : to;
  int32_t length = from < to ? to - from : from - to;
  memmove(&book->sheets[from < to ? first : first + 1],
          &book->sheets[from < to ? first + 1 : first],
          (size_t)length * sizeof(Sheet *));
  book->sheets[to] = sheet;
  book->failed = false;
  workbook_unlink(book);
  return workbook_changed(book);
}

bool workbook_delete_sheet(Workbook *book, int32_t at) {
  if (!sheet_at(book, at) || !another_visible(book, at)) {
    return false;
  }
  Sheet *sheet = book->sheets[at];
  book->failed = false;
  memmove(&book->sheets[at], &book->sheets[at + 1],
          (size_t)(book->sheet_count - at - 1) * sizeof(Sheet *));
  book->sheet_count--;
  Names *names = book->names && book->names->count ? own_names(book) : NULL;
  int32_t kept = 0;
  for (int32_t i = 0; names && i < names->count; i++) {
    if (names->items[i].sheet == sheet->id) {
      workbook_drop_formula(names->items[i].formula);
    } else {
      names->items[kept++] = names->items[i];
    }
  }
  if (names) {
    names->count = kept;
    names->indexed = 0;
  }
  Renamed gone = {sheet->name, NULL, -1};
  follow_sheet(book, gone.old, NULL);
  change_names(book, rename_text, &gone);
  workbook_unlink(book);
  workbook_drop_sheet(book, sheet);
  return workbook_changed(book);
}

void workbook_tab_color(const Workbook *book, int32_t sheet, uint32_t *color,
                        uint32_t *text) {
  const Sheet *found = sheet_at(book, sheet);
  *color = found ? found->tab_color : 0;
  *text = found ? found->tab_text : 0;
}

bool workbook_set_tab_color(Workbook *book, int32_t at, uint32_t color) {
  Sheet *sheet = workbook_edit(book, at);
  if (!sheet) {
    return false;
  }
  sheet->tab_color = color;
  sheet->tab_text = 0;
  return workbook_changed(book);
}

/* --------------------------------------------------------------------------- cells */

void workbook_extent(Workbook *book, int32_t at, int32_t *rows, int32_t *columns) {
  *rows = *columns = 1;
  if (sheet_at(book, at)) {
    Cells *cells = &book->sheets[at]->cells;
    workbook_measure(cells);
    *rows = cells->rows;
    *columns = cells->columns;
  }
}

int32_t workbook_cell_count(const Workbook *book) {
  int32_t count = 0;
  for (int32_t at = 0; at < book->sheet_count; at++) {
    count += book->sheets[at]->cells.count;
  }
  return count;
}

FormulaValue workbook_value(Workbook *book, int32_t sheet, int32_t row,
                            int32_t column) {
  if (!sheet_at(book, sheet)) {
    return empty_value();
  }
  workbook_prepare(book);
  const Cell *cell = workbook_settled(book, sheet, row, column);
  return cell ? cell->value : empty_value();
}

void workbook_formula_text(const Cell *cell, int32_t row, int32_t column,
                           FormulaText *out) {
  const Formula *formula = cell->formula;
  if (cell->part) {
    row -= cell->part->row;
    column -= cell->part->column;
  }
  formula_relocate(formula->tree->tree, row - formula->row, column - formula->column,
                   out);
}

static const char *answer(FormulaText *text, size_t *length) {
  *length = text->length;
  return text->failed || !text->text ? "" : text->text;
}

/* Starts the text that the next call replaces. */
static FormulaText new_answer(Workbook *book) {
  FormulaText text;
  FormulaMark start = {NULL, 0};
  memset(&text, 0, sizeof text);
  formula_release(&book->answers, start);
  text.arena = &book->answers;
  return text;
}

static void append_text(FormulaText *out, const char *text) {
  formula_append(out, text, strlen(text));
}

/* The digits of a number times 100, so that 0.07 gives 7 and not 7.000000000000001. */
static void append_percent(FormulaText *out, double value) {
  char text[FORMULA_NUMBER_TEXT];
  char digits[FORMULA_NUMBER_TEXT + 4];
  formula_number_text(value, text);
  if (strchr(text, 'E')) {
    formula_number_text(value * 100, text);
    append_text(out, text);
    append_text(out, "%");
    return;
  }
  size_t length = 0, point = 0;
  bool seen = false;
  const char *from = text[0] == '-' ? text + 1 : text;
  for (const char *at = from; *at; at++) {
    if (*at == '.') {
      seen = true;
      point = length;
    } else {
      digits[length++] = *at;
    }
  }
  point = (seen ? point : length) + 2;
  while (length < point) {
    digits[length++] = '0';
  }
  size_t start = 0;
  while (start + 1 < point && digits[start] == '0') {
    start++;
  }
  formula_append(out, "-", text[0] == '-');
  formula_append(out, digits + start, point - start);
  if (length > point) {
    append_text(out, ".");
    formula_append(out, digits + point, length - point);
  }
  append_text(out, "%");
}

static bool append_formatted(FormulaText *out, const Value *value, const char *format,
                             bool from_1904) {
  Value shown =
      formula_format(out->arena, value, format, strlen(format), from_1904, NULL);
  if (shown.kind == FORMULA_TEXT) {
    formula_append(out, shown.as.text, shown.length);
  }
  return shown.kind == FORMULA_TEXT;
}

static FormulaCalendar calendar(const Workbook *book) {
  FormulaCalendar result = {1900, book->from_1904};
  if (book->host.now) {
    Value today = number_value(book->host.now(book->host.state));
    Arena arena = {NULL, 0, false};
    Value year = formula_format(&arena, &today, "yyyy", 4, false, NULL);
    if (year.kind == FORMULA_TEXT) {
      result.year = atoi(year.as.text);
    }
    formula_arena_free(&arena);
  }
  return result;
}

/* A date or time that reads back as the same number, if there is one. */
static bool append_moment(FormulaText *out, const Value *value, const char *format,
                          bool from_1904) {
  double number = value->as.number;
  const char *code = "yyyy-mm-dd";
  if (strchr(format, '[')) {
    code = "[h]:mm:ss";
  } else if (number >= 0 && number < 1 && !strpbrk(format, "yYdD")) {
    code = "hh:mm:ss";
  } else if (number != floor(number)) {
    code = "yyyy-mm-dd hh:mm:ss";
  }
  static const char *const parts[] = {"", ".000", ".000000"};
  size_t start = out->length;
  for (int at = 0; at < 3; at++) {
    char precise[32];
    FormulaTyped typed;
    strcpy(precise, code);
    strcat(precise, parts[at]);
    if (append_formatted(out, value, precise, from_1904) &&
        formula_read_number(out->text + start, out->length - start,
                            (FormulaCalendar){1900, from_1904}, &typed) &&
        fabs(typed.value - number) <= 4 * DBL_EPSILON * fabs(number)) {
      return true;
    }
    out->length = start;
  }
  return false;
}

static void append_editing_number(FormulaText *out, const Value *value,
                                  const char *format, bool from_1904) {
  char text[FORMULA_NUMBER_TEXT];
  double number = value->as.number;
  FormulaFormatKind kind = formula_format_kind(format, strlen(format));
  if (kind == FORMULA_FORMAT_PERCENT) {
    append_percent(out, number);
    return;
  }
  if (kind == FORMULA_FORMAT_DATE && append_moment(out, value, format, from_1904)) {
    return;
  }
  formula_number_text(number, text);
  append_text(out, text);
}

typedef struct {
  Workbook *book;
  int32_t home;
} NameSearch;

static bool is_name(void *state, const char *name, size_t length) {
  const NameSearch *search = state;
  return workbook_name_index(search->book, search->home, name, length, false) >= 0 ||
         workbook_name_index(search->book, -1, name, length, false) >= 0;
}

/* People also start formulas with a sign or, from older programs, with "@". Text such
 * as -none or @home stays text. The caller frees the result, a formula that starts with
 * "=", or NULL. */
static char *signed_formula(Workbook *book, int32_t home, const char *text,
                            size_t length) {
  FormulaTyped number;
  if (length < 2 || !strchr("+-@", text[0]) ||
      formula_read_number(text, length, calendar(book), &number)) {
    return NULL;
  }
  while (length && (*text == '+' || *text == '@' || *text == ' ')) {
    text++;
    length--;
  }
  char *whole = length ? workbook_obtain(book, length + 2) : NULL;
  if (!whole) {
    return NULL;
  }
  whole[0] = '=';
  memcpy(whole + 1, text, length);
  whole[length + 1] = 0;
  FormulaTree *tree = formula_parse(whole, length + 1);
  NameSearch search = {book, home};
  bool good = tree && formula_names_known(tree, is_name, &search);
  formula_tree_free(tree);
  if (!good) {
    free(whole);
    return NULL;
  }
  return whole;
}

/* Text that would be read as something else gets an apostrophe. */
static bool needs_mark(Workbook *book, int32_t home, const Value *value,
                       const char *format) {
  const char *text = value->as.text;
  if (value->length && text[0] == '\'') {
    return true;
  }
  if (formula_format_kind(format, strlen(format)) == FORMULA_FORMAT_TEXT) {
    return false;
  }
  if (value->length > 1 && text[0] == '=') {
    FormulaTree *tree = formula_parse(text, value->length);
    formula_tree_free(tree);
    return tree != NULL;
  }
  char *whole = signed_formula(book, home, text, value->length);
  if (whole) {
    free(whole);
    return true;
  }
  char typed[48];
  return formula_read_typed(text, value->length, calendar(book), typed).kind !=
         FORMULA_TEXT;
}

static bool is_general(const char *format) {
  return !*format || !formula_compare_text(format, strlen(format), "General", 7);
}

const char *workbook_shown_format(const Cell *cell, const char *format) {
  const char *own = "";
  if (cell && is_general(format)) {
    own = cell->formula ? formula_result_format(cell->formula->tree->tree)
          : cell->value.kind != FORMULA_NUMBER ? ""
          : cell->marks                        ? cell->marks
                                               : "";
  }
  return *own ? own : format;
}

const char *workbook_cell_text(Workbook *book, int32_t sheet, int32_t row,
                               int32_t column, size_t *length) {
  FormulaText text = new_answer(book);
  const Sheet *page = sheet_at(book, sheet);
  const Cell *cell = page ? workbook_find(&page->cells, row, column) : NULL;
  if (!cell) {
    return answer(&text, length);
  }
  const char *format =
      workbook_shown_format(cell, workbook_look(book, sheet, row, column)->format);
  if (cell->formula) {
    workbook_formula_text(cell, row, column, &text);
  } else if (cell->value.kind == FORMULA_NUMBER) {
    append_editing_number(&text, &cell->value, format, book->from_1904);
  } else if (cell->value.kind == FORMULA_TEXT) {
    formula_append(&text, "'", needs_mark(book, page->id, &cell->value, format));
    formula_append(&text, cell->value.as.text, cell->value.length);
  } else {
    append_formatted(&text, &cell->value, "General", book->from_1904);
  }
  return answer(&text, length);
}

/* Whole numbers in full, others with two decimals and small ones with two digits. */
static void append_grid_number(FormulaText *out, const Value *value) {
  char text[FORMULA_NUMBER_TEXT];
  double number = value->as.number, size = fabs(number);
  if (size == floor(size) || size >= 1e15) {
    formula_number_text(number, text);
    append_text(out, text);
  } else if (size >= 0.01) {
    append_formatted(out, value, "0.00", false);
  } else {
    /* Two digits, first as a plain fraction, else as a power of ten. */
    int places = 1 - (int)floor(log10(size));
    char code[16] = "0.0000000";
    if (places <= 5) {
      code[2 + places] = 0;
      append_formatted(out, value, code, false);
      while (out->length && out->text[out->length - 1] == '0') {
        out->text[--out->length] = 0;
      }
    } else {
      append_formatted(out, value, "0.#E+00", false);
      char *point = out->text ? strstr(out->text, ".E") : NULL;
      if (point) {
        memmove(point, point + 1, strlen(point));
        out->length--;
      }
    }
  }
}

const char *workbook_cell_display(Workbook *book, int32_t sheet, int32_t row,
                                  int32_t column, size_t *length) {
  FormulaText text = new_answer(book);
  Value value = workbook_value(book, sheet, row, column);
  const Sheet *page = sheet_at(book, sheet);
  const Cell *cell = page ? workbook_find(&page->cells, row, column) : NULL;
  if (!cell) {
    return answer(&text, length);
  }
  const char *format =
      workbook_shown_format(cell, workbook_look(book, sheet, row, column)->format);
  if (value.kind == FORMULA_NUMBER && is_general(format)) {
    append_grid_number(&text, &value);
  } else if (!append_formatted(&text, &value, format, book->from_1904)) {
    append_text(&text, "#####");
  }
  return answer(&text, length);
}

const char *workbook_export_text(Workbook *book, int32_t sheet, int32_t row,
                                 int32_t column, size_t *length) {
  FormulaText text = new_answer(book);
  Value value = workbook_value(book, sheet, row, column);
  const Sheet *page = sheet_at(book, sheet);
  const Cell *cell = page ? workbook_find(&page->cells, row, column) : NULL;
  if (!cell) {
    return answer(&text, length);
  }
  const char *format =
      workbook_shown_format(cell, workbook_look(book, sheet, row, column)->format);
  if (value.kind != FORMULA_NUMBER) {
    append_formatted(&text, &value, "General", book->from_1904);
    return answer(&text, length);
  }
  if (!is_general(format) && append_formatted(&text, &value, format, book->from_1904)) {
    /* What a format shows is enough when it reads back as the same number. */
    FormulaTyped typed;
    if (text.length &&
        formula_read_number(text.text, text.length, calendar(book), &typed) &&
        typed.value == value.as.number) {
      return answer(&text, length);
    }
    text.length = 0;
  }
  append_editing_number(&text, &value, format, book->from_1904);
  return answer(&text, length);
}

/* Recompile only selectors, never ordinary references to coincident ranges.
 * Keep the original formula origin for shared and pasted relative references. */
static Formula *rebind(Workbook *book, const Sheet *sheet, const Formula *f) {
  if (!f || !f->structured) {
    return NULL;
  }
  return workbook_table_formula(book, sheet, f->structured, strlen(f->structured),
                                f->row, f->column, f->array);
}

void workbook_rebind_tables(Workbook *book) {
  workbook_unlink(book);
  Names *names = book->names ? own_names(book) : NULL;
  for (int i = 0; names && i < names->count; i++) {
    Name *name = &names->items[i];
    Formula *next = rebind(book, NULL, name->formula);
    if (next) {
      workbook_drop_formula(name->formula);
      name->formula = next;
    }
  }
  for (int i = 0; i < book->sheet_count; i++) {
    Cells cells = workbook_hold_cells(&book->sheets[i]->cells);
    Cursor cursor = workbook_cursor(&cells, NULL);
    for (Cell *cell; !book->failed && (cell = workbook_next(&cursor));) {
      Formula *next = rebind(book, book->sheets[i], cell->formula);
      if (!next) {
        continue;
      }
      Sheet *sheet = workbook_edit(book, i);
      if (!sheet) {
        workbook_drop_formula(next);
        break;
      }
      Cell *made = workbook_moved_cell(book, cell, next);
      if (made) {
        workbook_store(book, &sheet->cells, cursor.row, cursor.column, made);
      }
    }
    workbook_drop_cells(book, &cells);
  }
}

static bool put_cell(Workbook *book, int32_t at, Sheet *sheet, int32_t row,
                     int32_t column, Cell *cell, bool typed_formula) {
  WorkbookArea area = {row, column, row, column};
  FilterRows *before = workbook_filter_rows(book, at, &area);
  if (!workbook_store(book, &sheet->cells, row, column, cell)) {
    workbook_drop_filters(before);
    return false;
  }
  workbook_touch(book, at, row, column);
  if (cell && workbook_grow_tables(book, sheet, &area, &before)) {
    /* The first entry below a table can itself use [@Column]. Only now
     * does that row have a table context. */
    if (typed_formula) {
      Formula *f = workbook_table_formula(book, sheet, cell->value.as.text,
                                          cell->value.length, row, column, false);
      if (f) {
        Cell *made = workbook_new_cell(book, NULL, f, NULL);
        if (made) workbook_store(book, &sheet->cells, row, column, made);
      }
    }
    workbook_rebind_tables(book);
  }
  workbook_refresh_pivots(book, at, &area);
  workbook_refilter(book, at, &area, before);
  return !book->failed;
}

static const WorkbookLook *with_format(Workbook *book, const void *state,
                                       const WorkbookLook *look) {
  WorkbookLook next = *look;
  next.format = state;
  return workbook_keep_look(book, &next);
}

bool workbook_set_cell(Workbook *book, int32_t at, int32_t row, int32_t column,
                       const char *text, size_t length) {
  Sheet *sheet = workbook_edit(book, at);
  if (!sheet || row < 0 || column < 0 || row >= WORKBOOK_ROWS ||
      column >= WORKBOOK_COLUMNS) {
    return false;
  }
  const Cell *old = workbook_find(&sheet->cells, row, column);
  const ArrayPart *part = old ? old->part : NULL;
  if (part && (part->rows > 1 || part->columns > 1)) {
    return false;
  }
  if (!length) {
    return put_cell(book, at, sheet, row, column, NULL, false) && workbook_changed(book);
  }
  const char *format = workbook_look(book, at, row, column)->format;
  bool as_text = formula_format_kind(format, strlen(format)) == FORMULA_FORMAT_TEXT;
  Formula *formula = NULL;
  if (text[0] == '=' && length > 1 && !as_text) {
    formula = workbook_table_formula(book, sheet, text, length, row, column, part != NULL);
    if (!formula) formula = workbook_new_formula(book, text, length, row, column, part != NULL);
  } else if (!as_text) {
    char *whole = signed_formula(book, sheet->id, text, length);
    if (whole) {
      formula =
          workbook_new_formula(book, whole, strlen(whole), row, column, part != NULL);
      free(whole);
    }
  }
  if (formula) {
    ArrayPart single = {0, 0, 1, 1};
    Cell *cell = workbook_new_cell(book, NULL, formula, part ? &single : NULL);
    return cell && put_cell(book, at, sheet, row, column, cell, false) &&
           workbook_changed(book);
  }
  char typed[48] = "";
  Value value = empty_value();
  if (as_text || text[0] == '=') {
    bool marked = as_text && text[0] == '\'';
    value.kind = FORMULA_TEXT;
    value.as.text = text + marked;
    value.length = (uint32_t)(length - marked);
  } else {
    value = formula_read_typed(text, length, calendar(book), typed);
  }
  Cell *cell = workbook_new_cell(book, &value, NULL, NULL);
  if (!cell || !put_cell(book, at, sheet, row, column, cell, !as_text && text[0] == '=')) {
    return false;
  }
  if (typed[0] && is_general(format)) {
    WorkbookArea area = {row, column, row, column};
    workbook_change_looks(book, &sheet->looks, &area, with_format, typed);
  }
  return workbook_changed(book);
}

bool workbook_set_array(Workbook *book, int32_t at, const WorkbookArea *area,
                        const char *text, size_t length) {
  Sheet *sheet = workbook_edit(book, at);
  if (!sheet || !workbook_area_valid(area) ||
      area->bottom - area->top >= WORKBOOK_CELLS / (area->right - area->left + 1)) {
    return false;
  }
  Cursor cursor = workbook_cursor(&sheet->cells, area);
  for (const Cell *cell; (cell = workbook_next(&cursor));) {
    const ArrayPart *part = cell->part;
    if (part && (cursor.row - part->row < area->top ||
                 cursor.column - part->column < area->left ||
                 cursor.row - part->row + part->rows - 1 > area->bottom ||
                 cursor.column - part->column + part->columns - 1 > area->right)) {
      return false;
    }
  }
  Formula *formula =
      workbook_new_formula(book, text, length, area->top, area->left, true);
  if (!formula) {
    return false;
  }
  FilterRows *before = workbook_filter_rows(book, at, area);
  ArrayPart part = {0, 0, area->bottom - area->top + 1, area->right - area->left + 1};
  for (int32_t row = area->top; row <= area->bottom && !book->failed; row++) {
    for (int32_t column = area->left; column <= area->right; column++) {
      part.row = row - area->top;
      part.column = column - area->left;
      workbook_store(
          book, &sheet->cells, row, column,
          workbook_new_cell(book, NULL, workbook_hold_formula(formula), &part));
    }
  }
  workbook_drop_formula(formula);
  workbook_unlink(book);
  workbook_refresh_pivots(book, at, area);
  workbook_refilter(book, at, area, before);
  return workbook_changed(book);
}

bool workbook_array_area(const Workbook *book, int32_t sheet, int32_t row,
                         int32_t column, WorkbookArea *area) {
  const Sheet *page = sheet_at(book, sheet);
  const Cell *cell = page ? workbook_find(&page->cells, row, column) : NULL;
  if (!cell || !cell->part) {
    return false;
  }
  area->top = row - cell->part->row;
  area->left = column - cell->part->column;
  area->bottom = area->top + cell->part->rows - 1;
  area->right = area->left + cell->part->columns - 1;
  return true;
}

bool workbook_set_name(Workbook *book, const char *name, int32_t sheet,
                       const char *text, size_t length) {
  book->failed = false;
  if (!*name || (sheet >= 0 && !sheet_at(book, sheet))) {
    return false;
  }
  Formula *formula =
      text ? workbook_new_formula(book, text, length, 0, 0, false) : NULL;
  Names *names = text && !formula ? NULL : own_names(book);
  const char *kept = names ? workbook_text(book, name, strlen(name)) : NULL;
  if (!kept) {
    workbook_drop_formula(formula);
    return false;
  }
  int32_t home = sheet < 0 ? -1 : book->sheets[sheet]->id;
  int32_t at = workbook_name_index(book, home, name, strlen(name), false);
  if (book->failed) {
    workbook_drop_formula(formula);
    return false;
  }
  if (at < 0) {
    at = names->count;
  }
  if (at < names->count) {
    workbook_drop_formula(names->items[at].formula);
    if (!formula) {
      workbook_remove_name(names, at);
    }
  } else if (formula) {
    void *items = realloc(names->items, (size_t)(names->count + 1) * sizeof(Name));
    if (!items) {
      workbook_drop_formula(formula);
      return false;
    }
    names->items = items;
    names->count++;
  }
  if (formula) {
    names->items[at].name = kept;
    names->items[at].sheet = home;
    names->items[at].formula = formula;
  }
  /* Only evaluation builds links and leaves clean formulas. After the first
   * name edit all formulas are dirty until the next evaluation. */
  if (book->links.ready) {
    workbook_unlink(book);
  } else {
    book->edits++;
  }
  return workbook_changed(book);
}

/* ----------------------------------------------------------------- rows and columns */

typedef struct {
  FormulaEdit edit;
  int32_t sheet;
} Shift;

static bool shift_text(const void *state, const FormulaTree *tree, int32_t home,
                       FormulaText *out) {
  const Shift *shift = state;
  return formula_shift(tree, &shift->edit, home == shift->sheet, out);
}

typedef enum { STAYS, MOVES_ALONG, REWRITTEN } Fate;

/* What an edit does to a formula whose cell moves by DELTA. It moves along when every
 * reference goes exactly as far as the formula does, so that its text for the new
 * place comes out right by itself. */
static Fate fate_of(const Shift *shift, const Formula *formula, int32_t home,
                    int32_t delta, bool local) {
  const FormulaTree *tree = formula->tree->tree;
  const FormulaEdit *edit = &shift->edit;
  int32_t distance = edit->rows ? home - formula->row : home - formula->column;
  int32_t limit = edit->rows ? WORKBOOK_ROWS : WORKBOOK_COLUMNS;
  bool touched = false, along = local && delta;
  for (int32_t at = 0; at < tree->reference_count; at++) {
    const FormulaReference *reference = &tree->references[at];
    uint32_t flags = reference->flags;
    bool here = local;
    if (reference->sheet_length) {
      here =
          !formula_compare_text(tree->strings + reference->sheet,
                                reference->sheet_length, edit->name, edit->name_length);
    }
    if (flags & (edit->rows ? FORMULA_WHOLE_COLUMNS : FORMULA_WHOLE_ROWS)) {
      continue;
    }
    for (int end = 0; end < 2; end++) {
      int32_t place = edit->rows ? (end ? reference->last_row : reference->row)
                                 : (end ? reference->last_column : reference->column);
      uint32_t bit = edit->rows
                         ? (end ? FORMULA_FIXED_LAST_ROW : FORMULA_FIXED_ROW)
                         : (end ? FORMULA_FIXED_LAST_COLUMN : FORMULA_FIXED_COLUMN);
      if (end && flags & FORMULA_ONE_CELL) {
        break;
      }
      int32_t actual = flags & bit ? place : place + distance;
      bool past = here && actual >= edit->start;
      touched = touched || past;
      /* Structural edits clip ranges at the grid edge and keep open ends
       * there. Copy-style relocation would overflow or shorten the range. */
      if (along && !(flags & FORMULA_ONE_CELL) &&
          (actual == limit - 1 || actual + delta >= limit)) {
        along = false;
      }
      along = along && past && !(flags & bit) &&
              (edit->count > 0 || actual >= edit->start - edit->count);
    }
  }
  return touched ? (along ? MOVES_ALONG : REWRITTEN) : STAYS;
}

/* A fill down or across shares one parsed formula. When every endpoint moves
 * by the edit's full distance, the rewritten origin also describes its copies.
 * Bound the fill before any relative endpoint could reach the grid edge. */
typedef struct {
  const Formula *source;
  Formula *result;
  int32_t down, right;
} ShiftedFill;

static void remember_fill(ShiftedFill *fill, const FormulaEdit *edit,
                          const Formula *source, Formula *result) {
  const FormulaTree *tree = source->tree->tree;
  int32_t first = edit->start + (edit->count < 0 ? -edit->count : 0);
  int32_t extra = edit->count > 0 ? edit->count : 0;
  int32_t bottom = WORKBOOK_ROWS - 1 - (edit->rows ? extra + 1 : 0);
  int32_t right = WORKBOOK_COLUMNS - 1 - (edit->rows ? 0 : extra + 1);
  ShiftedFill next = {source, result, bottom, right};
  for (int32_t i = 0; i < tree->reference_count; i++) {
    const FormulaReference *ref = &tree->references[i];
    if (ref->sheet_length ||
        (ref->flags & (FORMULA_WHOLE_ROWS | FORMULA_WHOLE_COLUMNS))) {
      return;
    }
    for (int end = 0; end < (ref->flags & FORMULA_ONE_CELL ? 1 : 2); end++) {
      int32_t row = end ? ref->last_row : ref->row;
      int32_t column = end ? ref->last_column : ref->column;
      if ((edit->rows ? row : column) < first || row > bottom || column > right) {
        return;
      }
      if (!(ref->flags & (end ? FORMULA_FIXED_LAST_ROW : FORMULA_FIXED_ROW)) &&
          bottom - row < next.down) {
        next.down = bottom - row;
      }
      if (!(ref->flags & (end ? FORMULA_FIXED_LAST_COLUMN : FORMULA_FIXED_COLUMN)) &&
          right - column < next.right) {
        next.right = right - column;
      }
    }
  }
  *fill = next;
}

/* The formula of a cell after an edit, for the caller to hold. */
static Formula *shifted_formula(Workbook *book, const Shift *shift, const Cell *cell,
                                int32_t row, int32_t column, int32_t delta,
                                bool local) {
  Formula *formula = cell->formula;
  bool rows = shift->edit.rows;
  int32_t home_row = row - (cell->part ? cell->part->row : 0);
  int32_t home_column = column - (cell->part ? cell->part->column : 0);
  Fate fate = fate_of(shift, formula, rows ? home_row : home_column, delta, local);
  if (fate == MOVES_ALONG || (fate == STAYS && !delta)) {
    return workbook_hold_formula(formula);
  }
  if (fate == STAYS) {
    /* The text stays and counts from the new place. */
    if (formula->stamp != book->stamp) {
      formula->stamp = book->stamp;
      formula->next =
          workbook_formula_at(book, formula->tree, formula->row + (rows ? delta : 0),
                              formula->column + (rows ? 0 : delta), formula->array);
      return formula->next;
    }
    return workbook_hold_formula(formula->next);
  }
  FormulaMark mark = formula_mark(&book->arena);
  FormulaText shifted = {.arena = &book->arena};
  Formula *next = NULL;
  const FormulaTree *tree = formula->tree->tree;
  FormulaTree *relocated = NULL;
  /* Only a shared formula at another origin needs its current spelling parsed. */
  if (home_row != formula->row || home_column != formula->column) {
    FormulaText text = {.arena = &book->arena};
    workbook_formula_text(cell, row, column, &text);
    relocated = text.failed ? NULL : formula_parse(text.text, text.length);
    tree = relocated;
  }
  if (tree) {
    formula_shift(tree, &shift->edit, local, &shifted);
    if (!shifted.failed) {
      next = workbook_new_formula(book, shifted.text, shifted.length,
                                  home_row + (rows ? delta : 0),
                                  home_column + (rows ? 0 : delta), formula->array);
    }
  }
  formula_tree_free(relocated);
  formula_release(&book->arena, mark);
  if (!next) {
    book->failed = true;
  }
  return next;
}

/* Where a row or column goes, or -1 when it is deleted. */
static int32_t shifted_place(const FormulaEdit *edit, int32_t place) {
  if (place < edit->start) {
    return place;
  }
  return edit->count < 0 && place < edit->start - edit->count ? -1
                                                              : place + edit->count;
}

/* The cells of a sheet after an edit. LOCAL says that they move. */
static bool shift_cells(Workbook *book, const Shift *shift, int32_t at, Cells *next) {
  const FormulaEdit *edit = &shift->edit;
  bool local = at == shift->sheet;
  /* The old and new cell stores hold both formulas throughout this pass. */
  ShiftedFill fill = {0};
  bool changed = false;
  const Cells *cells = &book->sheets[at]->cells;
  Cursor cursor = workbook_cursor(cells, NULL);
  for (Cell *cell; (cell = workbook_next(&cursor)) && !book->failed;) {
    int32_t row = cursor.row, column = cursor.column;
    int32_t place = edit->rows ? row : column;
    int32_t target = local ? shifted_place(edit, place) : place;
    if (!local && !cell->formula) {
      continue;
    }
    if (target < 0) {
      changed = true;
      continue;
    }
    Cell *moved = cell;
    if (cell->formula) {
      Formula *source = cell->formula;
      Formula *formula;
      bool shared = target != place && source->references > 1 && !cell->part &&
                    !source->array;
      if (shared && fill.source == source && row >= source->row &&
          row - source->row <= fill.down && column >= source->column &&
          column - source->column <= fill.right) {
        formula = workbook_hold_formula(fill.result);
      } else {
        formula = shifted_formula(book, shift, cell, row, column, target - place, local);
        if (shared && formula && formula->tree != source->tree && row == source->row &&
            column == source->column) {
          remember_fill(&fill, edit, source, formula);
        }
      }
      if (formula == cell->formula) {
        workbook_drop_formula(formula);
      } else {
        moved = workbook_moved_cell(book, cell, formula);
        changed = true;
      }
    }
    if (!local && moved == cell) {
      continue;
    }
    if (moved == cell) {
      cell->references++;
    }
    if (moved) {
      workbook_store(book, next, edit->rows ? target : row,
                     edit->rows ? column : target, moved);
    }
  }
  return changed || local;
}

/* The first and last place of a thing after an edit. False when it is gone. */
bool workbook_shift_ends(const FormulaEdit *edit, int32_t limit, int32_t *first,
                       int32_t *last) {
  int32_t end = edit->start - edit->count;
  if (edit->count > 0) {
    *first += *first >= edit->start ? edit->count : 0;
    *last += *last >= edit->start ? edit->count : 0;
    *last = *last >= limit ? limit - 1 : *last;
    return *first < limit;
  }
  *first = *first < edit->start ? *first
           : *first < end       ? edit->start
                                : *first + edit->count;
  *last = *last < edit->start ? *last
          : *last < end       ? edit->start - 1
                              : *last + edit->count;
  return *first <= *last;
}

enum { MERGE_BLOCK = 128 };

Merges *workbook_own_merges(Workbook *book, Sheet *sheet) {
  Merges *old = sheet->merges;
  if (old && old->references == 1) {
    return old;
  }
  Merges *merges = workbook_obtain(book, sizeof *merges);
  if (!merges) {
    return NULL;
  }
  merges->references = 1;
  if (old && old->block_count) {
    merges->blocks =
        workbook_obtain(book, (size_t)old->block_count * sizeof(MergeBlock));
    if (!merges->blocks) {
      free(merges);
      return NULL;
    }
    merges->block_room = old->block_count;
    for (int32_t i = 0; i < old->block_count; i++) {
      MergeBlock block = old->blocks[i];
      block.items = workbook_obtain(book, MERGE_BLOCK * sizeof(WorkbookArea));
      if (!block.items) {
        workbook_drop_merges(merges);
        return NULL;
      }
      memcpy(block.items, old->blocks[i].items,
             (size_t)block.count * sizeof(WorkbookArea));
      merges->blocks[merges->block_count++] = block;
    }
  } else if (old && old->count) {
    merges->room = old->room;
    merges->items = workbook_obtain(book, (size_t)old->room * sizeof(WorkbookArea));
    if (!merges->items) {
      free(merges);
      return NULL;
    }
    memcpy(merges->items, old->items, (size_t)old->count * sizeof(WorkbookArea));
  }
  if (old) {
    merges->count = old->count;
    merges->tallest = old->tallest;
    merges->second = old->second;
    merges->peak = old->peak;
    old->references--;
  }
  sheet->merges = merges;
  return merges;
}

static int32_t merge_from(const WorkbookArea *items, int32_t count, int32_t row) {
  if (count && items[count - 1].top < row) {
    return count;
  }
  int32_t low = 0, high = count;
  while (low < high) {
    int32_t middle = low + (high - low) / 2;
    if (items[middle].top < row) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return low;
}

/* First block whose last starting row reaches row, or the last block for appends. */
static int32_t merge_block(const Merges *merges, int32_t row) {
  int32_t low = 0, high = merges->block_count - 1;
  const MergeBlock *last = &merges->blocks[high];
  if (last->items[0].top < row) {
    return high;
  }
  while (low < high) {
    int32_t mid = low + (high - low) / 2;
    const MergeBlock *block = &merges->blocks[mid];
    if (block->items[block->count - 1].top < row) {
      low = mid + 1;
    } else {
      high = mid;
    }
  }
  return low;
}

static void measure_block(MergeBlock *block) {
  block->bottom = 0;
  for (int32_t i = 0; i < block->count; i++) {
    if (block->items[i].bottom > block->bottom) {
      block->bottom = block->items[i].bottom;
    }
  }
}

/* A full block splits in half except for ordered appends, which start a fresh block. */
static bool split_merges(Workbook *book, Merges *merges, int32_t index, int32_t at) {
  void *blocks = merges->blocks;
  /* Promotion from flat storage needs two slots even after a full unmerge. */
  int32_t used = merges->block_count ? merges->block_count : 1;
  if (!workbook_grow(book, &blocks, &merges->block_room, used, sizeof(MergeBlock))) {
    return false;
  }
  merges->blocks = blocks;
  WorkbookArea *items = workbook_obtain(book, MERGE_BLOCK * sizeof(WorkbookArea));
  if (!items) {
    return false;
  }
  bool promote = !merges->block_count;
  if (promote) {
    merges->blocks[0] = (MergeBlock){merges->items, 0, merges->count, 0};
    merges->items = NULL;
    merges->block_count = 1;
  }
  MergeBlock *block = &merges->blocks[index];
  memmove(block + 2, block + 1,
          (size_t)(merges->block_count - index - 1) * sizeof *block);
  int32_t cut = at == MERGE_BLOCK ? MERGE_BLOCK : MERGE_BLOCK / 2;
  block[1] = (MergeBlock){items, block->first + cut, MERGE_BLOCK - cut, 0};
  memcpy(items, block->items + cut, (size_t)block[1].count * sizeof(WorkbookArea));
  block->count = cut;
  if (promote || cut < MERGE_BLOCK) {
    measure_block(block);
  }
  if (cut < MERGE_BLOCK) {
    measure_block(block + 1);
  }
  merges->block_count++;
  return true;
}

static void keep_merge(Merges *merges, WorkbookArea *slot, WorkbookArea area) {
  *slot = area;
  int32_t height = area.bottom - area.top + 1;
  if (height > merges->tallest) {
    merges->second = merges->tallest;
    merges->tallest = height;
    merges->peak = area;
  } else if (height > merges->second) {
    merges->second = height;
  }
}

/* Edits compact survivors into the original logical slots. */
static void truncate_merges(Merges *merges, int32_t count) {
  merges->count = count;
  while (merges->block_count &&
         merges->blocks[merges->block_count - 1].first >= count) {
    free(merges->blocks[--merges->block_count].items);
  }
  if (!merges->block_count && !merges->items) {
    merges->room = 0;
  }
  for (int32_t i = 0; i < merges->block_count; i++) {
    MergeBlock *block = &merges->blocks[i];
    if (block->first + block->count > count) {
      block->count = count - block->first;
    }
    measure_block(block);
  }
}

bool workbook_add_merge(Workbook *book, Sheet *sheet, const WorkbookArea *area) {
  Merges *merges = workbook_own_merges(book, sheet);
  if (!merges) {
    return false;
  }
  /* Strictly later rows append in place. Equal starts must still go before
   * existing entries, and a full tail needs the usual block split. */
  if (merges->block_count) {
    MergeBlock *tail = &merges->blocks[merges->block_count - 1];
    if (tail->count < MERGE_BLOCK && tail->items[tail->count - 1].top < area->top) {
      keep_merge(merges, &tail->items[tail->count++], *area);
      if (area->bottom > tail->bottom) {
        tail->bottom = area->bottom;
      }
      merges->count++;
      return true;
    }
  }
  int32_t index = merges->block_count ? merge_block(merges, area->top) : 0;
  MergeBlock *block = merges->block_count ? &merges->blocks[index] : NULL;
  WorkbookArea *items = block ? block->items : merges->items;
  int32_t count = block ? block->count : merges->count;
  int32_t at = merge_from(items, count, area->top);
  if (count == MERGE_BLOCK) {
    if (!split_merges(book, merges, index, at)) {
      return false;
    }
    block = &merges->blocks[index];
    if (at >= block->count) {
      at -= block->count;
      block++;
      index++;
    }
    items = block->items;
    count = block->count;
  } else if (!block) {
    void *memory = items;
    if (!workbook_grow(book, &memory, &merges->room, count, sizeof(WorkbookArea))) {
      return false;
    }
    items = merges->items = memory;
  }
  memmove(items + at + 1, items + at, (size_t)(count - at) * sizeof *items);
  if (block) {
    block->count++;
    if (area->bottom > block->bottom) {
      block->bottom = area->bottom;
    }
    for (int32_t i = index + 1; i < merges->block_count; i++) {
      merges->blocks[i].first++;
    }
  }
  keep_merge(merges, &items[at], *area);
  merges->count++;
  return true;
}

void workbook_give_objects(Workbook *book, Sheet *sheet, WorkbookObject *items,
                           int32_t count) {
  Objects *next = workbook_obtain(book, sizeof *next);
  if (next) {
    next->references = 1;
    next->count = count;
    next->items = items;
    drop_objects(sheet->objects);
    sheet->objects = next;
  } else {
    free(items);
  }
}

static void shift_things(Workbook *book, Sheet *sheet, const FormulaEdit *edit) {
  int32_t limit = edit->rows ? WORKBOOK_ROWS : WORKBOOK_COLUMNS;
  Merges *merges =
      sheet->merges && sheet->merges->count ? workbook_own_merges(book, sheet) : NULL;
  int32_t kept = 0;
  if (merges) {
    merges->tallest = merges->second = 0;
  }
  for (int32_t at = 0; merges && at < merges->count; at++) {
    WorkbookArea area = *workbook_merge_at(merges, at);
    bool stays = edit->rows ? workbook_shift_ends(edit, limit, &area.top, &area.bottom)
                            : workbook_shift_ends(edit, limit, &area.left, &area.right);
    if (stays && (area.top != area.bottom || area.left != area.right)) {
      keep_merge(merges, workbook_merge_at(merges, kept++), area);
    }
  }
  if (merges) {
    truncate_merges(merges, kept);
  }
  int32_t count = sheet->objects ? sheet->objects->count : 0;
  WorkbookObject *objects =
      count ? workbook_obtain(book, (size_t)count * sizeof *objects) : NULL;
  if (!objects) {
    return;
  }
  kept = 0;
  for (int32_t at = 0; at < count; at++) {
    WorkbookObject object = sheet->objects->items[at];
    WorkbookArea *area = &object.area;
    if (edit->rows ? workbook_shift_ends(edit, limit, &area->top, &area->bottom)
                   : workbook_shift_ends(edit, limit, &area->left, &area->right)) {
      objects[kept++] = object;
    }
  }
  workbook_give_objects(book, sheet, objects, kept);
}

/* An array formula is moved or deleted as a whole or not at all. */
static bool splits_arrays(const Sheet *sheet, const FormulaEdit *edit) {
  Cursor cursor = workbook_cursor(&sheet->cells, NULL);
  int32_t end = edit->start - (edit->count < 0 ? edit->count : 0);
  for (const Cell *cell; (cell = workbook_next(&cursor));) {
    const ArrayPart *part = cell->part;
    if (!part || part->row || part->column) {
      continue;
    }
    int32_t first = edit->rows ? cursor.row : cursor.column;
    int32_t last = first + (edit->rows ? part->rows : part->columns) - 1;
    if (edit->count > 0 ? edit->start > first && edit->start <= last
                        : edit->start <= last && end > first &&
                              !(edit->start <= first && end > last)) {
      return true;
    }
  }
  return false;
}

static bool change_structure(Workbook *book, int32_t at, bool rows, int32_t start,
                             int32_t count) {
  int32_t limit = rows ? WORKBOOK_ROWS : WORKBOOK_COLUMNS;
  int32_t size = count < 0 ? -count : count;
  if (!sheet_at(book, at) || start < 0 || !count || size > limit ||
      start > limit - size) {
    return false;
  }
  Sheet *sheet = book->sheets[at];
  Shift shift = {{sheet->name, strlen(sheet->name), rows, start, count}, at};
  workbook_measure(&sheet->cells);
  int32_t used = rows ? sheet->cells.rows : sheet->cells.columns;
  if ((count > 0 && sheet->cells.count && used > start && used > limit - count) ||
      splits_arrays(sheet, &shift.edit) || !workbook_edit(book, at)) {
    return false;
  }
  sheet = book->sheets[at];
  book->stamp++;
  /* Everything is made before anything is replaced. */
  Cells *made = workbook_obtain(book, (size_t)book->sheet_count * sizeof(Cells));
  bool *changed = workbook_obtain(book, (size_t)book->sheet_count * sizeof(bool));
  Looks *looks = workbook_hold_looks(sheet->looks);
  Sizes **own = rows ? &sheet->rows : &sheet->columns;
  Sizes *sizes = workbook_hold_sizes(*own);
  if (made && changed) {
    for (int32_t i = 0; i < book->sheet_count && !book->failed; i++) {
      if (i != at) {
        made[i] = workbook_hold_cells(&book->sheets[i]->cells);
      }
      changed[i] = shift_cells(book, &shift, i, &made[i]);
    }
  }
  if (!book->failed) {
    workbook_shift_looks(book, &looks, rows, start, count);
    workbook_shift_sizes(book, &sizes, start, count, limit);
  }
  if (!book->failed) {
    for (int32_t i = 0; i < book->sheet_count; i++) {
      Sheet *target = changed[i] ? workbook_edit(book, i) : NULL;
      if (target) {
        Cells old = target->cells;
        target->cells = made[i];
        made[i] = old;
      }
    }
    Looks *old_looks = sheet->looks;
    Sizes *old_sizes = *own;
    sheet->looks = looks;
    *own = sizes;
    looks = old_looks;
    sizes = old_sizes;
    shift_things(book, sheet, &shift.edit);
    workbook_shift_visuals(book, sheet, &shift.edit);
    for (int32_t i = 0; i < book->sheet_count; i++) {
      workbook_follow_pivots(book, i, sheet->name, sheet->name, &shift.edit);
    }
    change_names(book, shift_text, &shift);
    workbook_follow(book, at, &shift.edit, NULL, NULL);
    workbook_unlink(book);
    workbook_changed(book);
  }
  for (int32_t i = 0; made && i < book->sheet_count; i++) {
    workbook_drop_cells(book, &made[i]);
  }
  free(made);
  free(changed);
  workbook_drop_looks(looks);
  workbook_drop_sizes(sizes);
  return !book->failed;
}

bool workbook_insert(Workbook *book, int32_t sheet, bool rows, int32_t at,
                     int32_t count) {
  return count > 0 && change_structure(book, sheet, rows, at, count);
}

bool workbook_delete(Workbook *book, int32_t sheet, bool rows, int32_t at,
                     int32_t count) {
  return count > 0 && change_structure(book, sheet, rows, at, -count);
}

static const Sizes *sizes_of(const Workbook *book, int32_t sheet, bool rows) {
  const Sheet *found = sheet_at(book, sheet);
  return found ? (rows ? found->rows : found->columns) : NULL;
}

bool workbook_hidden(const Workbook *book, int32_t sheet, bool rows, int32_t at) {
  const Size *size = workbook_size_at(sizes_of(book, sheet, rows), at);
  return size && size->hidden;
}

static bool change_sizes(Workbook *book, int32_t at, bool rows, int32_t first,
                         int32_t last, double points, int hidden) {
  int32_t limit = rows ? WORKBOOK_ROWS : WORKBOOK_COLUMNS;
  Sheet *sheet = workbook_edit(book, at);
  return sheet && first >= 0 && last >= first && last < limit &&
         workbook_change_sizes(book, rows ? &sheet->rows : &sheet->columns, first, last,
                               points, hidden) &&
         workbook_changed(book);
}

bool workbook_hide(Workbook *book, int32_t sheet, bool rows, int32_t first,
                   int32_t last, bool hidden) {
  return change_sizes(book, sheet, rows, first, last, -1, hidden);
}

bool workbook_set_size(Workbook *book, int32_t sheet, bool rows, int32_t first,
                       int32_t last, double points) {
  return points >= 0 && points <= 10000 &&
         change_sizes(book, sheet, rows, first, last, points, -1);
}

double workbook_size(const Workbook *book, int32_t sheet, bool rows, int32_t at) {
  const Size *size = workbook_size_at(sizes_of(book, sheet, rows), at);
  return size && !size->hidden ? size->points : 0;
}

double workbook_distance(const Workbook *book, int32_t sheet, bool rows, int32_t from,
                         int32_t to) {
  const Sheet *found = sheet_at(book, sheet);
  if (!found || from > to) {
    return found ? -workbook_distance(book, sheet, rows, to, from) : 0;
  }
  double standard = rows ? found->row_size : found->column_size;
  standard = standard > 0 ? standard
             : rows       ? WORKBOOK_ROW_POINTS
                          : WORKBOOK_COLUMN_POINTS;
  double total = (double)(to - from) * standard;
  const Sizes *sizes = rows ? found->rows : found->columns;
  for (int32_t at = 0; sizes && at < sizes->count; at++) {
    const Size *size = &sizes->items[at];
    int32_t first = size->first > from ? size->first : from;
    int32_t last = size->last < to - 1 ? size->last : to - 1;
    if (first <= last) {
      double points = size->hidden ? 0 : size->points > 0 ? size->points : standard;
      total += (double)(last - first + 1) * (points - standard);
    }
  }
  return total;
}

/* --------------------------------------------------------------------------- looks */

bool workbook_area_valid(const WorkbookArea *area) {
  return area->top >= 0 && area->left >= 0 && area->bottom >= area->top &&
         area->right >= area->left && area->bottom < WORKBOOK_ROWS &&
         area->right < WORKBOOK_COLUMNS;
}

bool workbook_areas_meet(const WorkbookArea *left, const WorkbookArea *right) {
  return left->top <= right->bottom && left->bottom >= right->top &&
         left->left <= right->right && left->right >= right->left;
}

const WorkbookLook *workbook_look(const Workbook *book, int32_t sheet, int32_t row,
                                  int32_t column) {
  const Sheet *found = sheet_at(book, sheet);
  const WorkbookLook *look = NULL;
  if (found && row >= 0 && row < WORKBOOK_ROWS && column >= 0 &&
      column < WORKBOOK_COLUMNS) {
    look = workbook_look_at(found->looks, row, column);
    if (found->tables) {
      look = workbook_table_look((Workbook *)book, found, row, column,
                                 look ? look : &book->plain);
    }
  }
  return look ? look : &book->plain;
}

uint32_t workbook_ink(Workbook *book, int32_t sheet, int32_t row, int32_t column) {
  const WorkbookLook *look = workbook_look(book, sheet, row, column);
  const Sheet *page = sheet_at(book, sheet);
  const char *format = workbook_shown_format(
      page ? workbook_find(&page->cells, row, column) : NULL, look->format);
  uint32_t ink = 0;
  if (strchr(format, '[')) {
    Value value = workbook_value(book, sheet, row, column);
    FormulaMark mark = formula_mark(&book->arena);
    formula_format(&book->arena, &value, format, strlen(format), book->from_1904, &ink);
    formula_release(&book->arena, mark);
  }
  return ink ? ink : look->has_ink ? look->ink : 0;
}

static const WorkbookLook *whole_look(Workbook *book, const void *state,
                                      const WorkbookLook *look) {
  (void)look;
  return workbook_keep_look(book, state);
}

bool workbook_set_look(Workbook *book, int32_t at, const WorkbookArea *area,
                       const WorkbookLook *look) {
  Sheet *sheet = workbook_edit(book, at);
  return sheet && workbook_area_valid(area) &&
         workbook_change_looks(book, &sheet->looks, area, whole_look, look) &&
         workbook_changed(book);
}

typedef struct {
  uint32_t fill, ink;
  bool bold;
} Colors;

static const WorkbookLook *painted(Workbook *book, const void *state,
                                   const WorkbookLook *look) {
  const Colors *paint = state;
  WorkbookLook next = *look;
  if (paint->fill) {
    next.has_fill = true;
    next.fill = paint->fill;
    next.pattern = 1;
  }
  if (paint->ink) {
    next.has_ink = true;
    next.ink = paint->ink;
  }
  next.bold = next.bold || paint->bold;
  return workbook_keep_look(book, &next);
}

bool workbook_style(Workbook *book, int32_t at, const WorkbookArea *area, uint32_t fill,
                    uint32_t ink, bool bold) {
  Colors paint = {fill, ink, bold};
  Sheet *sheet = workbook_edit(book, at);
  return sheet && workbook_area_valid(area) &&
         workbook_change_looks(book, &sheet->looks, area, painted, &paint) &&
         workbook_changed(book);
}

static const WorkbookArea *merge_overlap(const Merges *merges,
                                         const WorkbookArea *area) {
  if (!merges || !merges->count) {
    return NULL;
  }
  /* A single region label may span the entire report. Check it separately
   * only when it precedes every other possible match, preserving file order. */
  int32_t height = merges->second ? merges->second : 1;
  int32_t row = area->top - height + 1;
  if (merges->tallest > height && merges->peak.top < row &&
      workbook_areas_meet(&merges->peak, area)) {
    return &merges->peak;
  }
  int32_t first = merges->block_count ? merge_block(merges, row) : 0;
  int32_t blocks = merges->block_count ? merges->block_count : 1;
  for (int32_t i = first; i < blocks; i++) {
    const MergeBlock *block = merges->block_count ? &merges->blocks[i] : NULL;
    const WorkbookArea *items = block ? block->items : merges->items;
    int32_t count = block ? block->count : merges->count;
    if (items[0].top > area->bottom) {
      break;
    }
    if (block && block->bottom < area->top) {
      continue;
    }
    int32_t at = i == first ? merge_from(items, count, row) : 0;
    for (; at < count && items[at].top <= area->bottom; at++) {
      if (workbook_areas_meet(&items[at], area)) {
        return &items[at];
      }
    }
  }
  return NULL;
}

bool workbook_merged(const Workbook *book, int32_t at, int32_t row, int32_t column,
                     WorkbookArea *area) {
  const Sheet *sheet = sheet_at(book, at);
  if (row < 0 || column < 0) {
    return false;
  }
  WorkbookArea cell = {row, column, row, column};
  const WorkbookArea *found = sheet ? merge_overlap(sheet->merges, &cell) : NULL;
  if (!found) {
    return false;
  }
  *area = *found;
  return true;
}

bool workbook_merge(Workbook *book, int32_t at, const WorkbookArea *area) {
  const Sheet *old = sheet_at(book, at);
  if (!old || !workbook_area_valid(area) ||
      (area->top == area->bottom && area->left == area->right)) {
    return false;
  }
  if (merge_overlap(old->merges, area)) {
    return false;
  }
  Cursor cursor = workbook_cursor(&old->cells, area);
  bool covered = false;
  for (const Cell *cell; (cell = workbook_next(&cursor));) {
    if (cell->part) {
      return false;
    }
    covered = covered || cursor.row != area->top || cursor.column != area->left;
  }
  Sheet *sheet = workbook_edit(book, at);
  if (sheet && covered) {
    /* Keep the original cells alive while clearing everything after the anchor. */
    Cells cells = workbook_hold_cells(&sheet->cells);
    cursor = workbook_cursor(&cells, area);
    while (workbook_next(&cursor)) {
      if (cursor.row != area->top || cursor.column != area->left) {
        put_cell(book, at, sheet, cursor.row, cursor.column, NULL, false);
      }
    }
    workbook_drop_cells(book, &cells);
  }
  return sheet && workbook_add_merge(book, sheet, area) && workbook_changed(book);
}

bool workbook_unmerge(Workbook *book, int32_t at, const WorkbookArea *area) {
  Sheet *sheet = workbook_edit(book, at);
  Merges *merges = sheet && sheet->merges ? workbook_own_merges(book, sheet) : NULL;
  if (!merges) {
    return false;
  }
  int32_t kept = 0;
  merges->tallest = merges->second = 0;
  for (int32_t i = 0; i < merges->count; i++) {
    const WorkbookArea *item = workbook_merge_at(merges, i);
    if (!workbook_areas_meet(item, area)) {
      keep_merge(merges, workbook_merge_at(merges, kept++), *item);
    }
  }
  bool found = kept < merges->count;
  truncate_merges(merges, kept);
  return found && workbook_changed(book);
}

int32_t workbook_object_count(const Workbook *book, int32_t at) {
  const Sheet *sheet = sheet_at(book, at);
  return sheet && sheet->objects ? sheet->objects->count : 0;
}

const WorkbookObject *workbook_object(const Workbook *book, int32_t at, int32_t index) {
  return index >= 0 && index < workbook_object_count(book, at)
             ? &book->sheets[at]->objects->items[index]
             : NULL;
}

bool workbook_set_objects(Workbook *book, int32_t at, const WorkbookObject *items,
                          int32_t count) {
  for (int32_t i = 0; i < count; i++) {
    if (items[i].kind < 0 || items[i].kind > WORKBOOK_OTHER ||
        !workbook_area_valid(&items[i].area)) {
      return false;
    }
  }
  Sheet *sheet = workbook_edit(book, at);
  Objects *objects = sheet ? workbook_obtain(book, sizeof *objects) : NULL;
  if (!objects) {
    return false;
  }
  objects->references = 1;
  objects->count = count;
  objects->items = workbook_obtain(book, (size_t)count * sizeof *objects->items);
  for (int32_t i = 0; objects->items && i < count; i++) {
    WorkbookObject *item = &objects->items[i];
    *item = items[i];
    item->label = workbook_text(book, item->label ? item->label : "",
                                item->label ? strlen(item->label) : 0);
    if (item->source) {
      item->source = workbook_text(book, item->source, strlen(item->source));
    }
    if (item->element) {
      item->element = workbook_text(book, item->element, strlen(item->element));
    }
  }
  if (book->failed) {
    drop_objects(objects);
    return false;
  }
  drop_objects(sheet->objects);
  sheet->objects = objects;
  return workbook_changed(book);
}

/* ---------------------------------------------------------------------------- undo */

WorkbookStep *workbook_snapshot(Workbook *book) {
  WorkbookStep *step = workbook_obtain(book, sizeof *step);
  Sheet **sheets =
      step ? workbook_obtain(book, (size_t)book->sheet_count * sizeof(Sheet *)) : NULL;
  if (!sheets) {
    free(step);
    return NULL;
  }
  step->book = book;
  step->count = book->sheet_count;
  step->cells = workbook_cell_count(book);
  step->omissions = book->xlsx_omissions;
  step->sheets = sheets;
  step->names = book->names;
  step->from_1904 = book->from_1904;
  if (book->names) {
    book->names->references++;
  }
  for (int32_t at = 0; at < book->sheet_count; at++) {
    sheets[at] = book->sheets[at];
    sheets[at]->references++;
  }
  return step;
}

int32_t workbook_step_cells(const WorkbookStep *step) {
  return step->cells;
}

void workbook_step_free(Workbook *book, WorkbookStep *step) {
  if (step) {
    for (int32_t at = 0; at < step->count; at++) {
      workbook_drop_sheet(book, step->sheets[at]);
    }
    free(step->sheets);
    drop_names(step->names);
    free(step);
  }
}

/* Places that differ between two versions. */
typedef struct {
  Workbook *book;
  int32_t *places;
  int32_t count, room;
} Places;

/* With more places than this everything is calculated again. */
enum { MANY_PLACES = 20000 };

static void add_place(void *state, int32_t row, int32_t column) {
  Places *places = state;
  if (places->count > MANY_PLACES) {
    return;
  }
  void *items = places->places;
  if (workbook_grow(places->book, &items, &places->room, places->count + 1,
                    sizeof(int32_t))) {
    places->places = items;
    places->places[places->count++] = row;
    places->places[places->count++] = column;
  } else {
    places->places = items;
    places->count = MANY_PLACES + 1;
  }
}

bool workbook_restore(Workbook *book, const WorkbookStep *step) {
  if (step->book != book) {
    return false;
  }
  book->failed = false;
  Sheet **sheets = workbook_obtain(book, (size_t)step->count * sizeof(Sheet *));
  if (!sheets) {
    return false;
  }
  bool same = step->count == book->sheet_count && step->names == book->names &&
              step->from_1904 == book->from_1904 && book->links.ready;
  for (int32_t at = 0; at < step->count; at++) {
    sheets[at] = step->sheets[at];
    sheets[at]->references++;
    same = same && sheets[at]->id == book->sheets[at]->id &&
           !strcmp(sheets[at]->name, book->sheets[at]->name);
  }
  Places *places =
      same ? workbook_obtain(book, (size_t)step->count * sizeof *places) : NULL;
  for (int32_t at = 0; places && at < step->count; at++) {
    places[at].book = book;
    workbook_differences(&book->sheets[at]->cells, &sheets[at]->cells, add_place,
                         &places[at]);
    same = same && places[at].count <= MANY_PLACES;
    for (int32_t i = 0; same && i < places[at].count; i += 2) {
      workbook_forget(book,
                      workbook_find(&book->sheets[at]->cells, places[at].places[i],
                                    places[at].places[i + 1]));
    }
  }
  if (!places || !same) {
    workbook_unlink(book);
  }
  for (int32_t at = 0; at < book->sheet_count; at++) {
    workbook_drop_sheet(book, book->sheets[at]);
  }
  free(book->sheets);
  book->sheets = sheets;
  book->sheet_count = book->sheet_room = step->count;
  if (step->names) {
    step->names->references++;
  }
  drop_names(book->names);
  book->names = step->names;
  book->from_1904 = step->from_1904;
  book->xlsx_omissions = step->omissions;
  if (!places || !same) {
    workbook_unlink(book);
  }
  for (int32_t at = 0; places && at < step->count; at++) {
    for (int32_t i = 0; same && i < places[at].count; i += 2) {
      workbook_touch(book, at, places[at].places[i], places[at].places[i + 1]);
    }
    free(places[at].places);
  }
  free(places);
  return workbook_changed(book);
}
