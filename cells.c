#include "store.h"

/* The cells of a sheet: pages of rows and in each row its cells by column. */

void *workbook_obtain(Workbook *book, size_t size) {
  void *memory = calloc(1, size ? size : 1);
  if (!memory && book) {
    book->failed = true;
  }
  return memory;
}

bool workbook_grow(Workbook *book, void **items, int32_t *room, int32_t count,
                   size_t size) {
  if (count < *room) {
    return true;
  }
  if (*room > INT32_MAX / 2) {
    book->failed = true;
    return false;
  }
  int32_t next = *room ? *room * 2 : 8;
  void *larger = realloc(*items, (size_t)next * size);
  if (!larger) {
    book->failed = true;
    return false;
  }
  memset((unsigned char *)larger + (size_t)*room * size, 0,
         (size_t)(next - *room) * size);
  *items = larger;
  *room = next;
  return true;
}

/* ------------------------------------------------------------------------ formulas */

static void drop_tree(Tree *tree) {
  if (tree && --tree->references == 0) {
    formula_tree_free(tree->tree);
    free(tree);
  }
}

Formula *workbook_formula_at(Workbook *book, Tree *tree, int32_t row, int32_t column,
                             bool array) {
  Formula *formula = workbook_obtain(book, sizeof *formula);
  if (formula) {
    formula->references = 1;
    formula->tree = tree;
    formula->row = row;
    formula->column = column;
    formula->array = array;
    tree->references++;
  }
  return formula;
}

static Formula *with_tree(Workbook *book, FormulaTree *parsed, int32_t row,
                          int32_t column, bool array) {
  if (!parsed) {
    return NULL;
  }
  Tree *tree = workbook_obtain(book, sizeof *tree);
  if (!tree) {
    formula_tree_free(parsed);
    return NULL;
  }
  tree->tree = parsed;
  tree->references = 1;
  Formula *formula = workbook_formula_at(book, tree, row, column, array);
  drop_tree(tree);
  return formula;
}

Formula *workbook_new_formula(Workbook *book, const char *text, size_t length,
                              int32_t row, int32_t column, bool array) {
  return with_tree(book, formula_parse(text, length), row, column, array);
}

Formula *workbook_kept_formula(Workbook *book, const char *text, size_t length,
                               int32_t row, int32_t column) {
  return with_tree(book, formula_keep(text, length), row, column, false);
}

Formula *workbook_hold_formula(Formula *formula) {
  if (formula) {
    formula->references++;
  }
  return formula;
}

void workbook_drop_formula(Formula *formula) {
  if (formula && --formula->references == 0) {
    drop_tree(formula->tree);
    free(formula);
  }
}

/* --------------------------------------------------------------------- single cells */

static void drop_value(Value *value) {
  if (value->kind == FORMULA_TEXT) {
    free((void *)value->as.text);
  }
  *value = empty_value();
}

/* The bytes of a calculated text. A cell never gets another formula. */
static size_t result_bytes(const Cell *cell) {
  return cell->formula && cell->value.kind == FORMULA_TEXT ? cell->value.length : 0;
}

static void drop_content(Workbook *book, Cell *cell) {
  book->result_bytes -= result_bytes(cell);
  drop_value(&cell->value);
}

bool workbook_set_value(Workbook *book, Cell *cell, const Value *value) {
  if (value->kind != FORMULA_TEXT) {
    drop_content(book, cell);
    cell->value = *value;
    return true;
  }
  char *text = workbook_obtain(book, (size_t)value->length + 1);
  if (text) {
    memcpy(text, value->as.text, value->length);
  }
  drop_content(book, cell);
  if (!text) {
    cell->value = error_value(FORMULA_ERROR_MEMORY);
    return false;
  }
  cell->value = *value;
  cell->value.as.text = text;
  book->result_bytes += result_bytes(cell);
  return true;
}

Cell *workbook_new_cell(Workbook *book, const Value *value, Formula *formula,
                        const ArrayPart *part) {
  Cell *cell = workbook_obtain(book, sizeof *cell);
  if (!cell) {
    workbook_drop_formula(formula);
    return NULL;
  }
  cell->references = 1;
  cell->user = -1;
  cell->formula = formula;
  cell->state = formula ? CELL_DIRTY : CELL_CLEAN;
  if (part) {
    cell->part = workbook_obtain(book, sizeof *part);
    if (cell->part) {
      *cell->part = *part;
    }
  }
  if ((part && !cell->part) || (value && !workbook_set_value(book, cell, value))) {
    workbook_drop_cell(book, cell);
    return NULL;
  }
  return cell;
}

static void drop_saved(Saved *saved) {
  if (saved && --saved->references == 0) {
    drop_value(&saved->value);
    free(saved);
  }
}

bool workbook_save_result(Workbook *book, Cell *cell, const Value *value,
                          uint64_t inputs) {
  if (!value) {
    drop_saved(cell->saved);
    cell->saved = NULL;
    return true;
  }
  Cell holder;
  memset(&holder, 0, sizeof holder);
  Saved *saved = workbook_obtain(book, sizeof *saved);
  if (!saved || !workbook_set_value(book, &holder, value)) {
    free(saved);
    return false;
  }
  saved->references = 1;
  saved->inputs = inputs;
  saved->value = holder.value;
  drop_saved(cell->saved);
  cell->saved = saved;
  return true;
}

Cell *workbook_moved_cell(Workbook *book, const Cell *cell, Formula *formula) {
  Cell *moved = workbook_new_cell(book, &cell->value, formula, cell->part);
  if (moved && formula && cell->saved) {
    moved->saved = cell->saved;
    moved->saved->references++;
  }
  return moved;
}

void workbook_drop_cell(Workbook *book, Cell *cell) {
  if (cell && --cell->references == 0) {
    drop_content(book, cell);
    drop_saved(cell->saved);
    workbook_drop_formula(cell->formula);
    free(cell->part);
    free(cell);
  }
}

/* ----------------------------------------------------------------------------- rows */

static void drop_row(Workbook *book, Row *row) {
  if (row && --row->references == 0) {
    for (int32_t at = 0; at < row->count; at++) {
      workbook_drop_cell(book, row->slots[at].cell);
    }
    free(row->slots);
    free(row);
  }
}

static void drop_page(Workbook *book, Page *page, int level) {
  if (!page || --page->references > 0) {
    return;
  }
  for (int at = 0; at < 256; at++) {
    if (page->items[at]) {
      if (level) {
        drop_page(book, page->items[at], level - 1);
      } else {
        drop_row(book, page->items[at]);
      }
    }
  }
  free(page);
}

void workbook_drop_cells(Workbook *book, Cells *cells) {
  drop_page(book, cells->root, 2);
  memset(cells, 0, sizeof *cells);
}

Cells workbook_hold_cells(const Cells *cells) {
  if (cells->root) {
    cells->root->references++;
  }
  return *cells;
}

/* The first slot at or after COLUMN. */
static int32_t slot_from(const Row *row, int32_t column) {
  int32_t low = 0, high = row->count;
  if (high && row->slots[high - 1].column < column) {
    return high;
  }
  while (low < high) {
    int32_t middle = low + (high - low) / 2;
    if (row->slots[middle].column < column) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return low;
}

static const Row *find_row(const Page *root, int32_t row) {
  const Page *page = root ? root->items[row >> 16 & 255] : NULL;
  page = page ? page->items[row >> 8 & 255] : NULL;
  return page ? page->items[row & 255] : NULL;
}

Cell *workbook_find(const Cells *cells, int32_t row, int32_t column) {
  if (row < 0 || row >= WORKBOOK_ROWS || column < 0) {
    return NULL;
  }
  const Row *line = find_row(cells->root, row);
  if (!line) {
    return NULL;
  }
  int32_t at = slot_from(line, column);
  return at < line->count && line->slots[at].column == column ? line->slots[at].cell
                                                              : NULL;
}

/* A page or row that nothing else holds. The old one stays when memory ends. */
static Page *own_page(Workbook *book, void **place, int level) {
  Page *old = *place;
  if (old && old->references == 1) {
    return old;
  }
  Page *page = workbook_obtain(book, sizeof *page);
  if (!page) {
    return NULL;
  }
  page->references = 1;
  if (old) {
    for (int at = 0; at < 256; at++) {
      page->items[at] = old->items[at];
      if (page->items[at]) {
        if (level) {
          ((Page *)page->items[at])->references++;
        } else {
          ((Row *)page->items[at])->references++;
        }
      }
    }
    old->references--;
  }
  *place = page;
  return page;
}

static Row *own_row(Workbook *book, void **place, int32_t extra) {
  Row *old = *place;
  int32_t count = old ? old->count : 0;
  if (old && old->references == 1) {
    while (old->room < count + extra) {
      void *slots = old->slots;
      if (!workbook_grow(book, &slots, &old->room, old->room, sizeof(Slot))) {
        return NULL;
      }
      old->slots = slots;
    }
    return old;
  }
  Row *row = workbook_obtain(book, sizeof *row);
  if (!row) {
    return NULL;
  }
  row->references = 1;
  row->room = count + extra > 0 ? count + extra : 1;
  row->slots = workbook_obtain(book, (size_t)row->room * sizeof(Slot));
  if (!row->slots) {
    free(row);
    return NULL;
  }
  for (int32_t at = 0; at < count; at++) {
    row->slots[at] = old->slots[at];
    row->slots[at].cell->references++;
  }
  row->count = count;
  if (old) {
    old->references--;
  }
  *place = row;
  return row;
}

bool workbook_store(Workbook *book, Cells *cells, int32_t row, int32_t column,
                    Cell *cell) {
  Cell *old = workbook_find(cells, row, column);
  if (!cell && !old) {
    return true;
  }
  if (cell && !old && cells->count >= WORKBOOK_CELLS) {
    book->failed = true;
    workbook_drop_cell(book, cell);
    return false;
  }
  void *root = cells->root;
  Page *page = own_page(book, &root, 2);
  cells->root = root;
  page = page ? own_page(book, &page->items[row >> 16 & 255], 1) : NULL;
  page = page ? own_page(book, &page->items[row >> 8 & 255], 0) : NULL;
  Row *line = page ? own_row(book, &page->items[row & 255], cell && !old) : NULL;
  if (!line) {
    workbook_drop_cell(book, cell);
    return false;
  }
  int32_t at = slot_from(line, column);
  if (old) {
    workbook_forget(book, old);
    workbook_drop_cell(book, old);
    line->slots[at].cell = cell;
    if (cell) {
      return true;
    }
    line->count--;
    cells->count--;
    memmove(&line->slots[at], &line->slots[at + 1],
            (size_t)(line->count - at) * sizeof(Slot));
    if (!line->count) {
      drop_row(book, line);
      page->items[row & 255] = NULL;
    }
    if (row + 1 == cells->rows || column + 1 == cells->columns) {
      cells->rows = cells->columns = 0;
    }
    return true;
  }
  memmove(&line->slots[at + 1], &line->slots[at],
          (size_t)(line->count - at) * sizeof(Slot));
  line->slots[at].column = column;
  line->slots[at].cell = cell;
  line->count++;
  cells->count++;
  if (cells->rows || cells->count == 1) {
    cells->rows = cells->rows > row ? cells->rows : row + 1;
    cells->columns = cells->columns > column ? cells->columns : column + 1;
  }
  return true;
}

/* -------------------------------------------------------------------------- walking */

/* The first row with cells at or after ROW, or NULL. */
static const Row *row_from(const Page *root, int32_t *row) {
  int32_t at = *row;
  while (root && at < WORKBOOK_ROWS) {
    const Page *upper = root->items[at >> 16 & 255];
    if (!upper) {
      at = ((at >> 16) + 1) << 16;
      continue;
    }
    const Page *lower = upper->items[at >> 8 & 255];
    if (!lower) {
      at = ((at >> 8) + 1) << 8;
      continue;
    }
    if (lower->items[at & 255]) {
      *row = at;
      return lower->items[at & 255];
    }
    at++;
  }
  *row = WORKBOOK_ROWS;
  return NULL;
}

Cursor workbook_cursor(const Cells *cells, const WorkbookArea *area) {
  Cursor cursor;
  memset(&cursor, 0, sizeof cursor);
  cursor.root = cells->root;
  if (area) {
    cursor.area = *area;
  } else {
    cursor.area.bottom = WORKBOOK_ROWS - 1;
    cursor.area.right = WORKBOOK_COLUMNS - 1;
  }
  cursor.next_row = cursor.area.top;
  return cursor;
}

Cell *workbook_next(Cursor *cursor) {
  for (;;) {
    const Row *line = cursor->line;
    if (line && cursor->at < line->count &&
        line->slots[cursor->at].column <= cursor->area.right) {
      const Slot *slot = &line->slots[cursor->at++];
      cursor->column = slot->column;
      return slot->cell;
    }
    cursor->line = row_from(cursor->root, &cursor->next_row);
    if (!cursor->line || cursor->next_row > cursor->area.bottom) {
      cursor->line = NULL;
      cursor->root = NULL;
      return NULL;
    }
    cursor->row = cursor->next_row++;
    cursor->at = cursor->area.left ? slot_from(cursor->line, cursor->area.left) : 0;
  }
}

void workbook_measure(Cells *cells) {
  if (cells->rows && cells->columns) {
    return;
  }
  cells->rows = cells->columns = 1;
  int32_t row = 0;
  for (const Row *line; (line = row_from(cells->root, &row)); row++) {
    int32_t columns = line->slots[line->count - 1].column + 1;
    cells->rows = row + 1;
    cells->columns = columns > cells->columns ? columns : cells->columns;
  }
}

/* ------------------------------------------------------------------------ differences
 */

static void row_differences(const Row *left, const Row *right, int32_t row,
                            CellVisit visit, void *state) {
  int32_t i = 0, j = 0;
  int32_t left_count = left ? left->count : 0, right_count = right ? right->count : 0;
  while (i < left_count || j < right_count) {
    int32_t a = i < left_count ? left->slots[i].column : WORKBOOK_COLUMNS;
    int32_t b = j < right_count ? right->slots[j].column : WORKBOOK_COLUMNS;
    if (a != b || left->slots[i].cell != right->slots[j].cell) {
      visit(state, row, a < b ? a : b);
    }
    i += a <= b;
    j += b <= a;
  }
}

static void page_differences(const Page *left, const Page *right, int level,
                             int32_t row, CellVisit visit, void *state) {
  for (int at = 0; at < 256; at++) {
    const void *a = left ? left->items[at] : NULL;
    const void *b = right ? right->items[at] : NULL;
    if (a == b) {
      continue;
    }
    if (level) {
      page_differences(a, b, level - 1, row + (at << (level * 8)), visit, state);
    } else {
      row_differences(a, b, row + at, visit, state);
    }
  }
}

void workbook_differences(const Cells *left, const Cells *right, CellVisit visit,
                          void *state) {
  if (left->root != right->root) {
    page_differences(left->root, right->root, 2, 0, visit, state);
  }
}
