#include "store.h"

#include "../formula/engine.h"

/* Which formulas read which cells, and calculating them in the right order.
 *
 * A change marks everything that depends on it. Reading a marked cell calculates it
 * after the cells it reads. This uses a list in place of recursion, so a chain of a
 * million formulas needs no deep stack. Formulas in a circle repeat until they settle,
 * as OpenFormula's iteration settings describe (ODF 1.3 part 3, 19.602). The groups
 * that form a circle are found as in Tarjan, Depth-first search and linear graph
 * algorithms (1972). */

enum {
  /* Areas up to this size are listed by blocks of 128 rows. Taller ones are listed by
   * column and wider ones once for the sheet. */
  SHORT_ROWS = 1024,
  NARROW_COLUMNS = 32,
  BLOCK_BITS = 7,
};

enum { KEY_CELL, KEY_BLOCK, KEY_COLUMN, KEY_SHEET };

/* --------------------------------------------------------------------------- tables */

static uint64_t key_of(int kind, int32_t sheet, int32_t row, int32_t column) {
  return (uint64_t)kind << 62 | (uint64_t)(uint32_t)sheet << 40 |
         (uint64_t)(uint32_t)column << 24 | (uint32_t)row;
}

static uint32_t hash_key(uint64_t key) {
  /* The finalizer of SplitMix64, Steele, Lea and Flood (2014). */
  key = (key ^ key >> 30) * 0xbf58476d1ce4e5b9u;
  key = (key ^ key >> 27) * 0x94d049bb133111ebu;
  return (uint32_t)(key ^ key >> 31);
}

static Bucket *find_bucket(const Links *links, uint64_t key) {
  if (!links->bucket_room) {
    return NULL;
  }
  uint32_t mask = (uint32_t)links->bucket_room - 1;
  for (uint32_t place = hash_key(key);; place++) {
    Bucket *bucket = &links->buckets[place & mask];
    if (!bucket->count) {
      return NULL;
    }
    if (bucket->key == key) {
      return bucket;
    }
  }
}

static bool add_link(Workbook *book, int32_t *head, int32_t item) {
  Links *links = &book->links;
  void *items = links->links;
  bool room =
      workbook_grow(book, &items, &links->link_room, links->link_count, sizeof(Link));
  links->links = items;
  if (room) {
    links->links[links->link_count].next = *head;
    links->links[links->link_count].item = item;
    *head = links->link_count++;
  }
  return room;
}

static bool add_to_bucket(Workbook *book, uint64_t key, int32_t item) {
  Links *links = &book->links;
  if (links->bucket_count * 2 >= links->bucket_room) {
    int32_t room = links->bucket_room ? links->bucket_room * 2 : 256;
    Bucket *buckets = workbook_obtain(book, (size_t)room * sizeof *buckets);
    if (!buckets) {
      return false;
    }
    for (int32_t at = 0; at < links->bucket_room; at++) {
      if (links->buckets[at].count) {
        uint32_t place = hash_key(links->buckets[at].key);
        while (buckets[place & (uint32_t)(room - 1)].count) {
          place++;
        }
        buckets[place & (uint32_t)(room - 1)] = links->buckets[at];
      }
    }
    free(links->buckets);
    links->buckets = buckets;
    links->bucket_room = room;
  }
  uint32_t mask = (uint32_t)links->bucket_room - 1;
  uint32_t place = hash_key(key);
  while (links->buckets[place & mask].count &&
         links->buckets[place & mask].key != key) {
    place++;
  }
  Bucket *bucket = &links->buckets[place & mask];
  if (!bucket->count) {
    bucket->key = key;
    bucket->first = -1;
    links->bucket_count++;
  }
  if (!add_link(book, &bucket->first, item)) {
    return false;
  }
  bucket->count++;
  return true;
}

static bool same_span(const Span *span, int32_t sheet, const WorkbookArea *area) {
  return span->sheet == sheet && span->area.top == area->top &&
         span->area.left == area->left && span->area.bottom == area->bottom &&
         span->area.right == area->right;
}

static uint32_t hash_span(int32_t sheet, const WorkbookArea *area) {
  return hash_key(key_of(0, sheet, area->top, area->left)) ^
         hash_key(key_of(1, sheet, area->bottom, area->right));
}

/* The entry for an area, or -1 without memory. FRESH says that it is new. */
static int32_t span_for(Workbook *book, int32_t sheet, const WorkbookArea *area,
                        bool *fresh) {
  Links *links = &book->links;
  if (links->span_count * 2 >= links->span_place_room) {
    int32_t room = links->span_place_room ? links->span_place_room * 2 : 64;
    int32_t *places = workbook_obtain(book, (size_t)room * sizeof *places);
    if (!places) {
      return -1;
    }
    for (int32_t at = 0; at < links->span_count; at++) {
      uint32_t place = hash_span(links->spans[at].sheet, &links->spans[at].area);
      while (places[place & (uint32_t)(room - 1)]) {
        place++;
      }
      places[place & (uint32_t)(room - 1)] = at + 1;
    }
    free(links->span_places);
    links->span_places = places;
    links->span_place_room = room;
  }
  uint32_t mask = (uint32_t)links->span_place_room - 1;
  uint32_t place = hash_span(sheet, area);
  for (; links->span_places[place & mask]; place++) {
    int32_t at = links->span_places[place & mask] - 1;
    if (same_span(&links->spans[at], sheet, area)) {
      return at;
    }
  }
  void *spans = links->spans;
  bool room =
      workbook_grow(book, &spans, &links->span_room, links->span_count, sizeof(Span));
  links->spans = spans;
  if (!room) {
    return -1;
  }
  Span *span = &links->spans[links->span_count];
  span->sheet = sheet;
  span->area = *area;
  span->users = -1;
  span->pass = 0;
  *fresh = true;
  links->span_places[place & mask] = links->span_count + 1;
  return links->span_count++;
}

/* Calls VISIT for the key of each list that an area belongs to. */
typedef bool (*KeyVisit)(Workbook *book, uint64_t key, int32_t item);

static bool each_key(Workbook *book, int32_t sheet, const WorkbookArea *area,
                     KeyVisit visit, int32_t item) {
  if (area->right - area->left >= NARROW_COLUMNS) {
    return visit(book, key_of(KEY_SHEET, sheet, 0, 0), item);
  }
  bool tall = area->bottom - area->top >= SHORT_ROWS;
  int32_t first = tall ? 0 : area->top >> BLOCK_BITS;
  int32_t last = tall ? 0 : area->bottom >> BLOCK_BITS;
  for (int32_t column = area->left; column <= area->right; column++) {
    for (int32_t block = first; block <= last; block++) {
      if (!visit(book, key_of(tall ? KEY_COLUMN : KEY_BLOCK, sheet, block, column),
                 item)) {
        return false;
      }
    }
  }
  return true;
}

/* ------------------------------------------------------------------------ connecting
 */

typedef struct {
  Workbook *book;
  int32_t user;
} Connection;

static void connect_area(void *state, const FormulaArea *found) {
  const Connection *connection = state;
  Workbook *book = connection->book;
  WorkbookArea area = {found->top, found->left, found->bottom, found->right};
  for (int32_t sheet = found->sheet; sheet <= found->last_sheet; sheet++) {
    if (area.top == area.bottom && area.left == area.right) {
      add_to_bucket(book, key_of(KEY_CELL, sheet, area.top, area.left),
                    connection->user);
      continue;
    }
    bool fresh = false;
    int32_t span = span_for(book, sheet, &area, &fresh);
    if (span < 0 || !add_link(book, &book->links.spans[span].users, connection->user)) {
      return;
    }
    if (fresh) {
      each_key(book, sheet, &area, add_to_bucket, span);
    }
  }
}

/* What a formula needs to be calculated for its cell. */
static FormulaContext context_for(Workbook *book, const User *user) {
  FormulaContext context;
  const Formula *formula = user->cell->formula;
  memset(&context, 0, sizeof context);
  context.host = &book->cells;
  context.arena = &book->arena;
  context.tree = formula->tree->tree;
  context.sheet = user->sheet;
  context.row = user->row;
  context.column = user->column;
  context.row_shift = user->row - formula->row;
  context.column_shift = user->column - formula->column;
  context.array = formula->array;
  context.from_1904 = book->from_1904;
  return context;
}

static bool uses_name(const FormulaTree *tree) {
  for (int32_t at = 0; at < tree->token_count; at++) {
    if (tree->tokens[at].kind == FORMULA_TOKEN_NAME) {
      return true;
    }
  }
  return false;
}

static void connect(Workbook *book, int32_t sheet, int32_t row, int32_t column,
                    Cell *cell) {
  Links *links = &book->links;
  void *users = links->users;
  bool room =
      workbook_grow(book, &users, &links->user_room, links->user_count, sizeof(User));
  links->users = users;
  if (!room) {
    return;
  }
  Connection connection = {book, links->user_count++};
  User *user = &links->users[connection.user];
  const FormulaTree *tree = cell->formula->tree->tree;
  memset(user, 0, sizeof *user);
  user->cell = cell;
  user->sheet = sheet;
  user->row = row;
  user->column = column;
  user->changing =
      tree->changing || formula_kept(tree) || (book->names_change && uses_name(tree));
  cell->user = connection.user;
  FormulaContext context = context_for(book, user);
  FormulaMark mark = formula_mark(&book->arena);
  formula_precedents(&context, connect_area, &connection);
  formula_release(&book->arena, mark);
}

static bool is_origin(const Cell *cell) {
  return cell->formula && (!cell->part || (!cell->part->row && !cell->part->column));
}

static void link_all(Workbook *book) {
  Links *links = &book->links;
  if (links->ready) {
    return;
  }
  links->ready = true;
  book->names_change = false;
  for (int32_t at = 0; book->names && at < book->names->count; at++) {
    const Formula *formula = book->names->items[at].formula;
    book->names_change = book->names_change || formula->tree->tree->changing;
  }
  for (int32_t sheet = 0; sheet < book->sheet_count; sheet++) {
    Cursor cursor = workbook_cursor(&book->sheets[sheet]->cells, NULL);
    for (Cell *cell; (cell = workbook_next(&cursor));) {
      if (is_origin(cell)) {
        connect(book, sheet, cursor.row, cursor.column, cell);
      }
    }
  }
}

void workbook_free_links(Links *links) {
  free(links->users);
  free(links->links);
  free(links->spans);
  free(links->buckets);
  free(links->span_places);
  free(links->stack);
  free(links->held);
  memset(links, 0, sizeof *links);
}

void workbook_unlink(Workbook *book) {
  book->edits++;
  /* Undo steps may still hold these formulas. */
  for (int32_t at = 0; at < book->links.user_count; at++) {
    Cell *cell = book->links.users[at].cell;
    if (cell) {
      cell->user = -1;
      cell->state = CELL_DIRTY;
    }
  }
  workbook_free_links(&book->links);
  for (int32_t sheet = 0; sheet < book->sheet_count; sheet++) {
    Cursor cursor = workbook_cursor(&book->sheets[sheet]->cells, NULL);
    for (Cell *cell; (cell = workbook_next(&cursor));) {
      if (cell->formula) {
        cell->state = CELL_DIRTY;
        cell->user = -1;
      }
    }
  }
}

/* -------------------------------------------------------------------------- marking */

static bool push(Workbook *book, int32_t **items, int32_t *count, int32_t *room,
                 int32_t item) {
  void *list = *items;
  bool good = workbook_grow(book, &list, room, *count, sizeof(int32_t));
  *items = list;
  if (good) {
    (*items)[(*count)++] = item;
  }
  return good;
}

static bool push_user(Workbook *book, int32_t user) {
  Links *links = &book->links;
  return push(book, &links->stack, &links->stack_count, &links->stack_room, user);
}

static void mark_user(Workbook *book, int32_t user) {
  Cell *cell = book->links.users[user].cell;
  if (cell && cell->state == CELL_CLEAN) {
    cell->state = CELL_DIRTY;
    push_user(book, user);
  }
}

static bool count_done(Workbook *book, uint64_t key, int32_t item) {
  Bucket *bucket = find_bucket(&book->links, key);
  (void)item;
  if (bucket) {
    if (bucket->pass != book->links.pass) {
      bucket->pass = book->links.pass;
      bucket->done = 0;
    }
    bucket->done++;
  }
  return true;
}

/* Marks the formulas of the areas in one list that hold a place. An area that was dealt
 * with in this pass has nothing left to mark. */
static void mark_bucket(Workbook *book, uint64_t key, int32_t row, int32_t column) {
  Links *links = &book->links;
  Bucket *bucket = find_bucket(links, key);
  if (!bucket || (bucket->pass == links->pass && bucket->done >= bucket->count)) {
    return;
  }
  for (int32_t at = bucket->first; at >= 0; at = links->links[at].next) {
    Span *span = &links->spans[links->links[at].item];
    if (span->pass == links->pass || row < span->area.top || row > span->area.bottom ||
        column < span->area.left || column > span->area.right) {
      continue;
    }
    span->pass = links->pass;
    each_key(book, span->sheet, &span->area, count_done, 0);
    for (int32_t user = span->users; user >= 0; user = links->links[user].next) {
      mark_user(book, links->links[user].item);
    }
  }
}

static void mark_readers(Workbook *book, int32_t sheet, int32_t row, int32_t column) {
  Links *links = &book->links;
  const Bucket *bucket = find_bucket(links, key_of(KEY_CELL, sheet, row, column));
  for (int32_t at = bucket ? bucket->first : -1; at >= 0; at = links->links[at].next) {
    mark_user(book, links->links[at].item);
  }
  mark_bucket(book, key_of(KEY_BLOCK, sheet, row >> BLOCK_BITS, column), row, column);
  mark_bucket(book, key_of(KEY_COLUMN, sheet, 0, column), row, column);
  mark_bucket(book, key_of(KEY_SHEET, sheet, 0, 0), row, column);
}

/* Follows the marks that are on the stack to everything that depends on them. */
static void spread(Workbook *book) {
  Links *links = &book->links;
  while (links->stack_count > 0) {
    User user = links->users[links->stack[--links->stack_count]];
    const ArrayPart *part = user.cell->part;
    int32_t rows = part ? part->rows : 1, columns = part ? part->columns : 1;
    for (int32_t row = 0; row < rows; row++) {
      for (int32_t column = 0; column < columns; column++) {
        mark_readers(book, user.sheet, user.row + row, user.column + column);
      }
    }
  }
}

void workbook_touch(Workbook *book, int32_t sheet, int32_t row, int32_t column) {
  Links *links = &book->links;
  book->edits++;
  if (!links->ready) {
    return;
  }
  if (links->stale > 1000 && links->stale > links->user_count / 2) {
    /* Mostly entries of formulas that are gone. */
    workbook_unlink(book);
    return;
  }
  Cell *cell = workbook_find(&book->sheets[sheet]->cells, row, column);
  links->pass++;
  links->stack_count = 0;
  if (cell && is_origin(cell) && cell->user < 0) {
    connect(book, sheet, row, column, cell);
    cell->state = CELL_DIRTY;
    if (cell->user >= 0) {
      push_user(book, cell->user);
    }
  } else {
    mark_readers(book, sheet, row, column);
  }
  spread(book);
}

void workbook_forget(Workbook *book, const Cell *cell) {
  Links *links = &book->links;
  if (links->ready && cell && cell->user >= 0 && cell->user < links->user_count &&
      links->users[cell->user].cell == cell) {
    User *user = &links->users[cell->user];
    user->cell->user = -1;
    user->cell->state = CELL_DIRTY;
    user->cell = NULL;
    links->stale++;
  }
}

void workbook_mark_changing(Workbook *book) {
  Links *links = &book->links;
  if (!links->ready) {
    return;
  }
  links->pass++;
  links->stack_count = 0;
  for (int32_t user = 0; user < links->user_count; user++) {
    if (links->users[user].changing) {
      mark_user(book, user);
    }
  }
  spread(book);
}

/* ---------------------------------------------------------------------- calculating */

/* The cell that calculates the value of CELL. */
static Cell *origin_of(const Workbook *book, int32_t sheet, int32_t row, int32_t column,
                       Cell *cell) {
  return cell->part ? workbook_find(&book->sheets[sheet]->cells, row - cell->part->row,
                                    column - cell->part->column)
                    : cell;
}

/* What a formula gets from a cell. A cell without its value yet goes on the stack and
 * the formula is calculated again after it. */
static Value read_cell(void *state, int32_t sheet, int32_t row, int32_t column) {
  Workbook *book = state;
  Cell *cell = workbook_find(&book->sheets[sheet]->cells, row, column);
  if (!cell) {
    return empty_value();
  }
  if (!cell->formula) {
    return cell->value;
  }
  Cell *origin = origin_of(book, sheet, row, column, cell);
  if (!origin || origin->state == CELL_CLEAN) {
    return cell->value;
  }
  if (origin->user < 0) {
    return error_value(FORMULA_ERROR_MEMORY);
  }
  if (origin->state == CELL_DIRTY) {
    book->blocked = true;
    push_user(book, origin->user);
    return empty_value();
  }
  if (!book->iterating) {
    int32_t low = book->links.users[origin->user].low;
    book->low = low < book->low ? low : book->low;
    if (origin->state == CELL_OPEN) {
      /* A circle starts from zero, so that its result does not depend on what the cells
       * held before. */
      return number_value(0);
    }
  }
  return cell->value;
}

static void each_cell(void *state, int32_t sheet, const FormulaArea *area,
                      FormulaVisit visit, void *visitor) {
  Workbook *book = state;
  WorkbookArea place = {area->top, area->left, area->bottom, area->right};
  Cursor cursor = workbook_cursor(&book->sheets[sheet]->cells, &place);
  for (Cell *cell; (cell = workbook_next(&cursor));) {
    Value value =
        cell->formula ? read_cell(book, sheet, cursor.row, cursor.column) : cell->value;
    if (!visit(visitor, cursor.row, cursor.column, &value) && !book->blocked) {
      return;
    }
  }
}

/* Text beyond WORKBOOK_RESULTS becomes an error, so that a small file full of REPT
 * can't fill the memory. */
static bool set_result(Workbook *book, Cell *cell, const Value *value) {
  Value zero = number_value(0), memory = error_value(FORMULA_ERROR_MEMORY);
  if (value->kind == FORMULA_EMPTY) {
    value = &zero;
  } else if (value->kind == FORMULA_TEXT &&
             book->result_bytes + value->length > WORKBOOK_RESULTS) {
    value = &memory;
  }
  return workbook_set_value(book, cell, value);
}

static bool store_result(Workbook *book, const User *user, const Value *result) {
  Cell *cell = user->cell;
  const ArrayPart *part = cell->part;
  if (!part) {
    return set_result(book, cell, result);
  }
  Value missing = error_value(FORMULA_ERROR_MISSING);
  const FormulaMatrix *matrix =
      result->kind == FORMULA_MATRIX ? result->as.matrix : NULL;
  WorkbookArea area = {user->row, user->column, user->row + part->rows - 1,
                       user->column + part->columns - 1};
  Cursor cursor = workbook_cursor(&book->sheets[user->sheet]->cells, &area);
  bool good = true;
  for (Cell *item; (item = workbook_next(&cursor));) {
    const Value *value = result;
    if (matrix) {
      int32_t row = matrix->rows == 1 ? 0 : cursor.row - user->row;
      int32_t column = matrix->columns == 1 ? 0 : cursor.column - user->column;
      value = row < matrix->rows && column < matrix->columns
                  ? &matrix->values[row * matrix->columns + column]
                  : &missing;
    }
    good = set_result(book, item, value) && good;
  }
  return good;
}

/* ---------------------------------------------------------------- results of a file */

/* Stands for all values that a formula reads. */
typedef struct {
  Workbook *book;
  uint64_t sum;
  /* Takes the values of the file, before anything was calculated. */
  bool loading;
  /* A cell has no value yet. */
  bool missing;
} Inputs;

static void add_input(Inputs *inputs, uint64_t item) {
  inputs->sum = (inputs->sum ^ item) * 0x9e3779b97f4a7c15u;
  inputs->sum ^= inputs->sum >> 32;
}

/* Programs differ in the last digits of a result, so only the first ten count. */
static void add_number(Inputs *inputs, double number) {
  int exponent = 0;
  double part = frexp(number, &exponent);
  double digits = floor(part * 8589934592.0 + 0.5);
  if (digits == 8589934592.0 || digits == -4294967296.0) {
    digits /= 2;
    exponent++;
  }
  add_input(inputs, (uint64_t)(int64_t)digits);
  add_input(inputs, digits == 0 ? 0 : (uint64_t)(int64_t)exponent);
}

static void add_value(Inputs *inputs, const Value *value) {
  add_input(inputs, value->kind);
  if (value->kind == FORMULA_NUMBER) {
    add_number(inputs, value->as.number);
  } else if (value->kind == FORMULA_LOGICAL) {
    add_input(inputs, value->as.logical);
  } else if (value->kind == FORMULA_ERROR) {
    add_input(inputs, value->error);
  } else if (value->kind == FORMULA_TEXT) {
    add_input(inputs, value->length);
    for (uint32_t at = 0; at < value->length; at++) {
      add_input(inputs, (unsigned char)value->as.text[at]);
    }
  }
}

static void add_area(void *state, const FormulaArea *found) {
  Inputs *inputs = state;
  Workbook *book = inputs->book;
  WorkbookArea area = {found->top, found->left, found->bottom, found->right};
  add_input(inputs, (uint64_t)(uint32_t)(area.bottom - area.top) << 32 |
                        (uint32_t)(area.right - area.left));
  for (int32_t sheet = found->sheet; sheet <= found->last_sheet; sheet++) {
    Cursor cursor = workbook_cursor(&book->sheets[sheet]->cells, &area);
    add_input(inputs, 1);
    for (Cell *cell; (cell = workbook_next(&cursor));) {
      const Cell *origin = cell->formula
                               ? origin_of(book, sheet, cursor.row, cursor.column, cell)
                               : NULL;
      inputs->missing = inputs->missing ||
                        (!inputs->loading && origin && origin->state != CELL_CLEAN);
      if (cell->value.kind != FORMULA_EMPTY) {
        add_input(inputs, (uint64_t)(uint32_t)(cursor.row - area.top) << 32 |
                              (uint32_t)(cursor.column - area.left));
        add_value(inputs, &cell->value);
      }
    }
  }
}

/* False when a cell it reads has no value yet. */
static bool read_inputs(Workbook *book, const User *user, bool loading, uint64_t *sum) {
  static const char *const placed[] = {"ROW", "COLUMN", "SHEET", "SHEETS", "CELL"};
  const FormulaTree *tree = user->cell->formula->tree->tree;
  Inputs inputs = {book, 0, loading, false};
  add_input(&inputs, book->from_1904);
  for (size_t at = 0; at < sizeof placed / sizeof *placed; at++) {
    if (formula_calls(tree, placed[at])) {
      add_input(&inputs, (uint64_t)(uint32_t)user->row << 32 | (uint32_t)user->column);
      add_input(&inputs, (uint64_t)user->sheet << 32 | (uint32_t)book->sheet_count);
    }
  }
  if (formula_kept(tree)) {
    add_input(&inputs, book->edits);
  }
  FormulaContext context = context_for(book, user);
  FormulaMark mark = formula_mark(&book->arena);
  formula_precedents(&context, add_area, &inputs);
  formula_release(&book->arena, mark);
  *sum = inputs.sum;
  return !inputs.missing;
}

void workbook_keep_results(Workbook *book) {
  bool incomplete = false, changing = false;
  for (int32_t at = 0; book->names && at < book->names->count; at++) {
    const FormulaTree *tree = book->names->items[at].formula->tree->tree;
    incomplete = incomplete || tree->incomplete;
    changing = changing || tree->changing;
  }
  for (int32_t sheet = 0; sheet < book->sheet_count; sheet++) {
    Cursor cursor = workbook_cursor(&book->sheets[sheet]->cells, NULL);
    for (Cell *cell; (cell = workbook_next(&cursor));) {
      const FormulaTree *tree = cell->formula ? cell->formula->tree->tree : NULL;
      bool named = tree && (incomplete || changing) && uses_name(tree);
      User user;
      uint64_t inputs = 0;
      if (!tree || cell->value.kind == FORMULA_EMPTY ||
          (!tree->incomplete && !(named && incomplete)) || tree->changing ||
          (named && changing)) {
        workbook_save_result(book, cell, NULL, 0);
        continue;
      }
      if (cell->saved) {
        continue;
      }
      if (is_origin(cell)) {
        memset(&user, 0, sizeof user);
        user.cell = cell;
        user.sheet = sheet;
        user.row = cursor.row;
        user.column = cursor.column;
        read_inputs(book, &user, true, &inputs);
      }
      workbook_save_result(book, cell, &cell->value, inputs);
    }
  }
}

/* Puts back what the file gave when the formula still reads the same. */
static bool restore_result(Workbook *book, const User *user) {
  uint64_t inputs = 0;
  if (!user->cell->saved || !read_inputs(book, user, false, &inputs) ||
      inputs != user->cell->saved->inputs) {
    return false;
  }
  const ArrayPart *part = user->cell->part;
  WorkbookArea area = {user->row, user->column, user->row + (part ? part->rows - 1 : 0),
                       user->column + (part ? part->columns - 1 : 0)};
  Cursor cursor = workbook_cursor(&book->sheets[user->sheet]->cells, &area);
  for (Cell *item; (item = workbook_next(&cursor));) {
    Value missing = error_value(FORMULA_ERROR_UNSUPPORTED);
    workbook_set_value(book, item, item->saved ? &item->saved->value : &missing);
  }
  return true;
}

const Saved *workbook_shown_result(Workbook *book, int32_t sheet, int32_t row,
                                   int32_t column) {
  Cell *cell = workbook_settled(book, sheet, row, column);
  uint64_t inputs = 0;
  if (!cell || !cell->saved || cell->user < 0 ||
      !read_inputs(book, &book->links.users[cell->user], false, &inputs) ||
      inputs != cell->saved->inputs) {
    return NULL;
  }
  return cell->saved;
}

/* Calculates once. False when it needs cells that have no value yet, which are on the
 * stack then. CHANGE gets how far the result moved, or infinity for other changes. */
static bool calculate(Workbook *book, int32_t at, double *change) {
  User user = book->links.users[at];
  FormulaContext context = context_for(book, &user);
  FormulaMark mark = formula_mark(&book->arena);
  book->blocked = false;
  book->low = INT32_MAX;
  if (restore_result(book, &user)) {
    if (change) {
      *change = 0;
    }
    return true;
  }
  Value result = formula_calculate(&context);
  if (!book->blocked) {
    if (change) {
      Value old = user.cell->value;
      const Value *now =
          result.kind == FORMULA_MATRIX ? result.as.matrix->values : &result;
      double empty = now->kind == FORMULA_EMPTY ? 0 : NAN;
      double next = now->kind == FORMULA_NUMBER ? now->as.number : empty;
      if (old.kind == FORMULA_NUMBER && next == next) {
        *change = fabs(next - old.as.number);
      } else {
        *change = formula_compare(&old, now) || old.kind != now->kind ? HUGE_VAL : 0;
      }
    }
    store_result(book, &user, &result);
  }
  formula_release(&book->arena, mark);
  return !book->blocked;
}

static void push_dirty(void *state, const FormulaArea *found) {
  Workbook *book = state;
  WorkbookArea area = {found->top, found->left, found->bottom, found->right};
  for (int32_t sheet = found->sheet; sheet <= found->last_sheet; sheet++) {
    Cursor cursor = workbook_cursor(&book->sheets[sheet]->cells, &area);
    for (Cell *cell; (cell = workbook_next(&cursor));) {
      if (cell->formula) {
        const Cell *origin = origin_of(book, sheet, cursor.row, cursor.column, cell);
        if (origin && origin->state == CELL_DIRTY && origin->user >= 0) {
          push_user(book, origin->user);
        }
      }
    }
  }
}

static void set_state(const Links *links, int32_t user, int state) {
  if (links->users[user].cell) {
    links->users[user].cell->state = (uint8_t)state;
  }
}

/* Repeats the held cells after FROM and the one that closes their circle. False when a
 * cell without a value came up. Everything starts over after that one. */
static bool settle_circle(Workbook *book, int32_t from, int32_t last) {
  Links *links = &book->links;
  bool settled = false;
  if (!push(book, &links->held, &links->held_count, &links->held_room, last)) {
    return true;
  }
  set_state(links, last, CELL_HELD);
  book->circles++;
  book->iterating = true;
  for (int32_t round = 1; book->iterate && round < book->iterations && !settled;
       round++) {
    settled = true;
    for (int32_t at = from; at < links->held_count; at++) {
      double change = 0;
      if (!calculate(book, links->held[at], &change)) {
        book->iterating = false;
        for (int32_t i = from; i < links->held_count; i++) {
          set_state(links, links->held[i], CELL_DIRTY);
        }
        links->held_count = from;
        return false;
      }
      settled = settled && change < book->tolerance;
    }
  }
  book->iterating = false;
  Value circular = error_value(FORMULA_ERROR_CIRCULAR);
  for (int32_t at = from; at < links->held_count; at++) {
    if (!settled) {
      store_result(book, &links->users[links->held[at]], &circular);
    }
    set_state(links, links->held[at], CELL_CLEAN);
  }
  links->held_count = from;
  return true;
}

static void settle(Workbook *book, int32_t target) {
  Links *links = &book->links;
  links->stack_count = links->held_count = 0;
  book->opened = 0;
  push_user(book, target);
  while (links->stack_count > 0) {
    int32_t at = links->stack[links->stack_count - 1];
    User *user = &links->users[at];
    if (!user->cell || user->cell->state == CELL_CLEAN ||
        user->cell->state == CELL_HELD) {
      links->stack_count--;
      continue;
    }
    if (user->cell->state == CELL_DIRTY) {
      user->cell->state = CELL_OPEN;
      user->order = user->low = ++book->opened;
      user->held = links->held_count;
      int32_t before = links->stack_count;
      FormulaContext context = context_for(book, user);
      FormulaMark mark = formula_mark(&book->arena);
      formula_precedents(&context, push_dirty, book);
      formula_release(&book->arena, mark);
      if (links->stack_count > before) {
        continue;
      }
    }
    if (book->failed) {
      /* Without memory for the lists nothing can be finished. */
      Value memory = error_value(FORMULA_ERROR_MEMORY);
      store_result(book, user, &memory);
      user->cell->state = CELL_CLEAN;
      links->stack_count--;
      continue;
    }
    if (!calculate(book, at, NULL)) {
      continue;
    }
    user = &links->users[at];
    links->stack_count--;
    if (book->low < user->order) {
      /* Part of a circle that an older cell closes. */
      user->low = book->low;
      user->cell->state = CELL_HELD;
      push(book, &links->held, &links->held_count, &links->held_room, at);
    } else if (book->low == user->order) {
      int32_t place = links->stack_count;
      if (!settle_circle(book, user->held, at) && push_user(book, at)) {
        /* It comes back after the cells it waits for, so it goes below them. */
        memmove(&links->stack[place + 1], &links->stack[place],
                (size_t)(links->stack_count - place - 1) * sizeof(int32_t));
        links->stack[place] = at;
      }
    } else {
      user->cell->state = CELL_CLEAN;
      /* These counted on a circle through this cell, but there is none. */
      while (links->held_count > user->held) {
        int32_t other = links->held[--links->held_count];
        set_state(links, other, CELL_DIRTY);
        push_user(book, other);
      }
    }
  }
}

Cell *workbook_settled(Workbook *book, int32_t sheet, int32_t row, int32_t column) {
  Cell *cell = workbook_find(&book->sheets[sheet]->cells, row, column);
  if (!cell || !cell->formula) {
    return cell;
  }
  book->failed = false;
  link_all(book);
  Cell *origin = origin_of(book, sheet, row, column, cell);
  if (origin && origin->state != CELL_CLEAN && origin->user >= 0) {
    settle(book, origin->user);
  }
  return cell;
}

static void settle_area(void *state, const FormulaArea *found) {
  Workbook *book = state;
  WorkbookArea area = {found->top, found->left, found->bottom, found->right};
  for (int32_t sheet = found->sheet; sheet <= found->last_sheet; sheet++) {
    Cursor cursor = workbook_cursor(&book->sheets[sheet]->cells, &area);
    for (Cell *cell; (cell = workbook_next(&cursor));) {
      if (cell->formula) {
        workbook_settled(book, sheet, cursor.row, cursor.column);
      }
    }
  }
}

Value workbook_evaluate(Workbook *book, FormulaContext *context) {
  workbook_prepare(book);
  formula_precedents(context, settle_area, book);
  link_all(book);
  for (;;) {
    FormulaMark mark = formula_mark(context->arena);
    book->links.stack_count = 0;
    book->blocked = book->iterating = false;
    book->low = INT32_MAX;
    Value value = formula_calculate(context);
    if (!book->blocked) {
      return value;
    }
    /* A function such as INDIRECT met a cell without its value. */
    formula_release(context->arena, mark);
    if (book->failed || !book->links.stack_count) {
      return error_value(FORMULA_ERROR_MEMORY);
    }
    settle(book, book->links.stack[0]);
  }
}

/* ----------------------------------------------------------------------------- host */

static void extent(void *state, int32_t *rows, int32_t *columns) {
  Workbook *book = state;
  *rows = *columns = 1;
  for (int32_t at = 0; at < book->sheet_count; at++) {
    Cells *cells = &book->sheets[at]->cells;
    workbook_measure(cells);
    *rows = cells->rows > *rows ? cells->rows : *rows;
    *columns = cells->columns > *columns ? cells->columns : *columns;
  }
}

int32_t workbook_find_sheet(const Workbook *book, const char *name, size_t length) {
  for (int32_t at = 0; at < book->sheet_count; at++) {
    const char *own = book->sheets[at]->name;
    if (!formula_compare_text(own, strlen(own), name, length)) {
      return at;
    }
  }
  return -1;
}

static int32_t find_sheet(void *state, const char *name, uint32_t length) {
  return workbook_find_sheet(state, name, length);
}

static const char *sheet_name(void *state, int32_t sheet) {
  return workbook_sheet_name(state, sheet);
}

static int32_t sheet_count(void *state) {
  return workbook_sheet_count(state);
}

static int compare_key(const NameKey *key, int32_t sheet, const char *name,
                       size_t length) {
  if (key->sheet != sheet) {
    return key->sheet < sheet ? -1 : 1;
  }
  return formula_compare_text(key->name, strlen(key->name), name, length);
}

static int compare_names(const void *left, const void *right) {
  const NameKey *a = left, *b = right;
  int order = compare_key(a, b->sheet, b->name, strlen(b->name));
  return order ? order : a->index - b->index;
}

static int32_t name_bound(const Names *names, int32_t sheet, const char *name,
                          size_t length, bool after) {
  int32_t low = 0, high = names->indexed;
  while (low < high) {
    int32_t mid = low + (high - low) / 2;
    int order = compare_key(&names->order[mid], sheet, name, length);
    if (order < 0 || (!order && after)) {
      low = mid + 1;
    } else {
      high = mid;
    }
  }
  return low;
}

/* Keep file order in items. Import and undo can supply a whole list at once,
 * while interactive edits normally add one name between lookups. */
int32_t workbook_name_index(Workbook *book, int32_t sheet, const char *name,
                            size_t length, bool last) {
  Names *names = book->names;
  if (!names || !names->count) {
    return -1;
  }
  while (names->order_room < names->count) {
    void *items = names->order;
    if (!workbook_grow(book, &items, &names->order_room, names->order_room,
                       sizeof(NameKey))) {
      return -1;
    }
    names->order = items;
  }
  if (names->count == names->indexed + 1) {
    int32_t i = names->indexed;
    const Name *item = &names->items[i];
    int32_t at = name_bound(names, item->sheet, item->name, strlen(item->name), true);
    memmove(names->order + at + 1, names->order + at,
            (size_t)(i - at) * sizeof(NameKey));
    names->order[at] = (NameKey){item->name, item->sheet, i};
    names->indexed++;
  } else if (names->indexed != names->count) {
    for (int32_t i = names->indexed; i < names->count; i++) {
      names->order[i] = (NameKey){names->items[i].name, names->items[i].sheet, i};
    }
    qsort(names->order, names->count, sizeof(NameKey), compare_names);
    names->indexed = names->count;
  }
  int32_t at = name_bound(names, sheet, name, length, last) - (last ? 1 : 0);
  if (at < 0 || at >= names->count ||
      compare_key(&names->order[at], sheet, name, length)) {
    return -1;
  }
  return names->order[at].index;
}

/* The setter removes the first match and fills its slot with the last item.
 * Move the corresponding key back past any duplicates it now precedes. */
void workbook_remove_name(Names *names, int32_t index) {
  const Name *item = &names->items[index];
  int32_t at = name_bound(names, item->sheet, item->name, strlen(item->name), false);
  NameKey *order = names->order;
  names->indexed--;
  memmove(order + at, order + at + 1, (size_t)(names->indexed - at) * sizeof *order);
  names->count--;
  if (index != names->count) {
    Name moved = names->items[names->count];
    names->items[index] = moved;
    at = name_bound(names, moved.sheet, moved.name, strlen(moved.name), true) - 1;
    NameKey key = {moved.name, moved.sheet, index};
    while (at && compare_names(&order[at - 1], &key) > 0) {
      order[at] = order[at - 1];
      at--;
    }
    order[at] = key;
  }
}

static const FormulaTree *find_name(void *state, int32_t sheet, const char *name,
                                    uint32_t length, int32_t *row, int32_t *column,
                                    int32_t *home) {
  Workbook *book = state;
  /* For duplicate definitions the last local or first global wins. */
  int32_t at = workbook_name_index(book, book->sheets[sheet]->id, name, length, true);
  if (at < 0) {
    at = workbook_name_index(book, -1, name, length, false);
  }
  if (at < 0) {
    return NULL;
  }
  const Name *found = &book->names->items[at];
  *row = found->formula->row;
  *column = found->formula->column;
  *home = found->sheet < 0 ? -1 : sheet;
  return found->formula->tree->tree;
}

static bool describe(void *state, int32_t sheet, int32_t row, int32_t column,
                     FormulaCellInfo *info) {
  Workbook *book = state;
  const Sheet *page = book->sheets[sheet];
  const Cell *cell = workbook_find(&page->cells, row, column);
  const WorkbookLook *look = workbook_look(book, sheet, row, column);
  const Size *width = workbook_size_at(page->columns, column);
  memset(info, 0, sizeof *info);
  info->format = workbook_shown_format(cell, look->format);
  info->format_length = (uint32_t)strlen(info->format);
  info->align = look->align;
  info->unlocked = look->unlocked;
  info->hidden_row = workbook_hidden(book, sheet, true, row);
  info->width = width && !width->hidden ? width->points : 0;
  if (cell && cell->formula) {
    FormulaText text;
    memset(&text, 0, sizeof text);
    text.arena = &book->arena;
    workbook_formula_text(cell, row, column, &text);
    info->tree = cell->formula->tree->tree;
    info->row_shift = row - cell->formula->row;
    info->column_shift = column - cell->formula->column;
    info->array = cell->formula->array;
    if (cell->part) {
      info->array_row = cell->part->row;
      info->array_column = cell->part->column;
    }
    info->formula = text.text;
    info->formula_length = (uint32_t)text.length;
    const FormulaTree *tree = cell->formula->tree->tree;
    for (int32_t at = 0; at < tree->token_count && !info->subtotal; at++) {
      const FormulaToken *token = &tree->tokens[at];
      if (token->kind == FORMULA_TOKEN_FUNCTION) {
        const char *name = tree->text + token->start;
        size_t length = token->end - token->start;
        info->subtotal = !formula_compare_text(name, length, "SUBTOTAL", 8) ||
                         !formula_compare_text(name, length, "AGGREGATE", 9) ||
                         !formula_compare_text(name, length, "_xlfn.AGGREGATE", 15);
      }
    }
  }
  return true;
}

static double now(void *state) {
  const Workbook *book = state;
  return book->host.now(book->host.state);
}

static double zone(void *state, double serial) {
  const Workbook *book = state;
  return book->host.zone(book->host.state, serial);
}

static double random_number(void *state) {
  const Workbook *book = state;
  return book->host.random(book->host.state);
}

static FormulaValue last_value(void *state, const char *tag, uint32_t length) {
  const Workbook *book = state;
  return book->host.last_value(book->host.state, tag, length);
}

void workbook_connect_host(Workbook *book) {
  FormulaHost *host = &book->cells;
  host->state = book;
  host->cell = read_cell;
  host->pivot = workbook_pivot;
  host->last_value = book->host.last_value ? last_value : NULL;
  host->each = each_cell;
  host->extent = extent;
  host->find_sheet = find_sheet;
  host->sheet_name = sheet_name;
  host->sheet_count = sheet_count;
  host->find_name = find_name;
  host->describe = describe;
  host->now = book->host.now ? now : NULL;
  host->zone = book->host.zone ? zone : NULL;
  host->random = book->host.random ? random_number : NULL;
}
