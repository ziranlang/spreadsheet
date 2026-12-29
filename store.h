#ifndef ZIRAN_SPREADSHEET_STORE_H
#define ZIRAN_SPREADSHEET_STORE_H

/* How a document is stored. Everything a sheet consists of counts its holders, so
 * undo steps and copies share it. Code that changes a part first makes sure that
 * it is the only holder. */

#include "workbook.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef FormulaValue Value;
typedef FormulaArena Arena;

/* A parsed formula. ROW and COLUMN say where its references count from. */
typedef struct {
  uint32_t references;
  FormulaTree *tree;
} Tree;

typedef struct Formula Formula;

struct Formula {
  uint32_t references;
  Tree *tree;
  int32_t row, column;
  bool array;
  const char *structured;
  /* What this formula became in the edit numbered STAMP. */
  Formula *next;
  uint32_t stamp;
};

/* Where a cell stands in the area of an array formula. */
typedef struct {
  int32_t row, column, rows, columns;
} ArrayPart;

/* The sizes of columns and rows that nobody chose, in points. */
#define WORKBOOK_COLUMN_POINTS 72.0
#define WORKBOOK_ROW_POINTS 16.5

/* Clean values are final. Dirty ones wait for calculation. An open cell is being
 * calculated or waits for the cells it reads. A held one took part in a circle that
 * is not finished. */
enum { CELL_CLEAN, CELL_DIRTY, CELL_OPEN, CELL_HELD };

/* The result a file gave for a formula that uses something not there yet. It stays for
 * as long as the formula reads the same values as in the file. */
typedef struct {
  uint32_t references;
  /* Stands for everything the formula reads. */
  uint64_t inputs;
  Value value;
} Saved;

typedef struct {
  uint32_t references;
  uint8_t state;
  /* Which entry of Links stands for this formula, or -1. */
  int32_t user;
  /* The constant, or the last result. The cell owns a text. */
  Value value;
  Formula *formula;
  ArrayPart *part;
  /* Marks for parts of a text, such as @[bold=1:0:4], or the format of a number that
   * shows while its look has none. NULL without them. Belongs to the document. */
  const char *marks;
  Saved *saved;
} Cell;

typedef struct {
  int32_t column;
  Cell *cell;
} Slot;

typedef struct {
  uint32_t references;
  int32_t count, room;
  Slot *slots;
} Row;

/* Three levels of 256 cover all rows. */
typedef struct {
  uint32_t references;
  void *items[256];
} Page;

typedef struct {
  Page *root;
  int32_t count;
  /* Rows and columns in use, or 0 when they have to be looked up. */
  int32_t rows, columns;
} Cells;

/* Walks over the stored cells of an area by row. */
typedef struct {
  const Page *root;
  WorkbookArea area;
  const Row *line;
  int32_t next_row, at;
  /* The cell found last. */
  int32_t row, column;
} Cursor;

/* Looks along one row. Each run reaches from the end of the one before to LAST. */
typedef struct {
  int32_t last;
  const WorkbookLook *look;
} Run;

typedef struct {
  uint32_t references;
  int32_t count;
  Run *runs;
} Line;

/* Rows with the same looks. */
typedef struct {
  int32_t last;
  Line *line;
} Band;

typedef struct {
  uint32_t references;
  int32_t count, room;
  Band *bands;
} Looks;

typedef struct {
  int32_t first, last;
  /* Zero for the default. */
  double points;
  bool hidden;
  /* The size was chosen and does not follow the content. */
  bool fixed;
  /* The outline: how deep it lies and whether the group next to it is closed. */
  bool collapsed;
  uint8_t level;
} Size;

typedef struct {
  uint32_t references;
  int32_t count, room;
  Size *items;
} Sizes;

typedef struct {
  WorkbookArea *items;
  int32_t first, count, bottom;
} MergeBlock;

typedef struct {
  uint32_t references;
  int32_t count, room;
  /* Small lists use a single growable array. Larger lists split by first row. */
  WorkbookArea *items;
  /* Only peak can start earlier than the bound given by the second height. */
  int32_t tallest, second;
  WorkbookArea peak;
  MergeBlock *blocks;
  int32_t block_count, block_room;
} Merges;

static inline WorkbookArea *workbook_merge_at(const Merges *merges, int32_t index) {
  if (!merges->block_count) {
    return &merges->items[index];
  }
  int32_t low = 0, high = merges->block_count;
  while (low + 1 < high) {
    int32_t mid = low + (high - low) / 2;
    if (merges->blocks[mid].first <= index) {
      low = mid;
    } else {
      high = mid;
    }
  }
  const MergeBlock *block = &merges->blocks[low];
  return &block->items[index - block->first];
}

typedef struct {
  uint32_t references;
  int32_t count;
  WorkbookObject *items;
} Objects;

typedef struct {
  uint32_t references;
  /* Stays the same through every change. */
  int32_t id;
  const char *name;
  bool visible;
  /* Hidden so that a program offers no way to show it. */
  bool secret;
  uint32_t tab_color, tab_text;
  double row_size, column_size, zoom;
  /* Attributes and elements of the sheet in a .gnumeric file that are not read. Those
   * in BEFORE stand before the looks. */
  const char *attributes, *before, *after;
  Cells cells;
  Looks *looks;
  Sizes *rows, *columns;
  Merges *merges;
  Objects *objects;
  bool filtered, filter_formulas;
  struct Visual *visuals;
  const struct Pivot *pivots;
  bool incomplete_pivots;
  struct XlsxTable *tables;
  const char *xlsx_part;
} Sheet;

typedef struct {
  const char *name;
  /* The sheet it belongs to, or -1. */
  int32_t sheet;
  Formula *formula;
} Name;

typedef struct {
  const char *name;
  int32_t sheet, index;
} NameKey;

typedef struct {
  uint32_t references;
  int32_t count;
  Name *items;
  NameKey *order;
  int32_t indexed, order_room;
} Names;

/* --------------------------------------------------------- which formulas read what */

typedef struct {
  Cell *cell;
  int32_t sheet, row, column;
  /* Used while calculating: when it was opened, the oldest open cell that its
   * result depends on and how many cells were held at the time. */
  int32_t order, low, held;
  bool changing;
} User;

typedef struct {
  int32_t next, item;
} Link;

/* An area that formulas read. */
typedef struct {
  int32_t sheet;
  WorkbookArea area;
  /* The formulas in Links. */
  int32_t users;
  uint32_t pass;
} Span;

typedef struct {
  uint64_t key;
  /* First entry in the list, or -1. */
  int32_t first;
  /* Entries in it and how many of them this pass has dealt with. */
  int32_t count, done;
  uint32_t pass;
} Bucket;

typedef struct {
  bool ready;
  uint32_t pass;
  User *users;
  int32_t user_count, user_room, stale;
  Link *links;
  int32_t link_count, link_room;
  Span *spans;
  int32_t span_count, span_room;
  /* Hash tables with a power of two of places. */
  Bucket *buckets;
  int32_t bucket_count, bucket_room;
  int32_t *span_places;
  int32_t span_place_room;
  /* Cells to visit. */
  int32_t *stack;
  int32_t stack_count, stack_room;
  int32_t *held;
  int32_t held_count, held_room;
} Links;

typedef struct {
  const char **items;
  int32_t count, room;
} Texts;

/* Copied cells, counted from the first one of their area. */
struct WorkbookClip {
  Workbook *book;
  WorkbookClip *next;
  int32_t rows, columns;
  Cells cells;
  Looks *looks;
  WorkbookArea source;
  Merges *merges;
};

typedef struct KeptLook KeptLook;

struct KeptLook {
  WorkbookLook look;
  KeptLook *next;
};

enum { LOOK_LISTS = 1024 };

struct WorkbookStep {
  const Workbook *book;
  int32_t count, cells;
  uint32_t omissions;
  Sheet **sheets;
  Names *names;
  bool from_1904;
};

struct Workbook {
  WorkbookHost host;
  FormulaHost cells;
  uint32_t revision;
  /* Counts the changes of cells, for formulas nobody knows the inputs of. */
  uint32_t edits;
  uint32_t xlsx_omissions;
  bool xlsx_source, xlsx_blocked;
  bool omitted_chart_ex;
  WorkbookStep *xlsx_baseline;
  unsigned char *xlsx_bytes;
  size_t xlsx_length;
  bool from_1904;
  bool iterate;
  int32_t iterations;
  double tolerance;
  /* Elements of a .gnumeric file before and after the sheets that are not read. */
  const char *before, *after;

  Sheet **sheets;
  int32_t sheet_count, sheet_room;
  int32_t next_id;
  Names *names;

  /* Texts and looks stay for as long as the document does. */
  Texts texts;
  KeptLook *looks[LOOK_LISTS];
  int32_t look_count;
  WorkbookLook plain;

  WorkbookClip *clips;
  Links links;
  /* Changing formulas calculate again before the next reading. */
  bool stale;
  bool names_change;
  /* The formula being calculated. */
  bool blocked, iterating;
  int32_t low, opened;
  /* How many circles were calculated, for tests. */
  uint32_t circles;
  Arena arena;
  Arena answers;
  /* Immutable pivot layouts shared by sheet copies and undo states. */
  Arena pivot_storage, visual_storage, table_storage;
  bool has_tables;
  uint64_t visual_generation;
  bool has_pivots, pivot_formulas, has_filters;
  /* What WORKBOOK_RESULTS limits: the calculated texts of all cells and snapshots. */
  size_t result_bytes;
  /* The last formula of workbook_chart_value. */
  FormulaTree *asked;
  uint32_t stamp;
  /* Memory ran out during the last operation. */
  bool failed;
};

/* ------------------------------------------------------------------------- cells.c */

void *workbook_obtain(Workbook *book, size_t size);
/* Makes room for one more item in a list. */
bool workbook_grow(Workbook *book, void **items, int32_t *room, int32_t count,
                   size_t size);

Formula *workbook_new_formula(Workbook *book, const char *text, size_t length,
                              int32_t row, int32_t column, bool array);
/* One that only keeps its text, see formula_keep. */
Formula *workbook_kept_formula(Workbook *book, const char *text, size_t length,
                               int32_t row, int32_t column);
Formula *workbook_formula_at(Workbook *book, Tree *tree, int32_t row, int32_t column,
                             bool array);
Formula *workbook_hold_formula(Formula *formula);
void workbook_drop_formula(Formula *formula);

/* A constant or, with a FORMULA that it takes over, a formula. */
Cell *workbook_new_cell(Workbook *book, const Value *value, Formula *formula,
                        const ArrayPart *part);
/* The same for a formula that was moved or rewritten. */
Cell *workbook_moved_cell(Workbook *book, const Cell *cell, Formula *formula);
/* Remembers VALUE as the result a file gave, or none. */
bool workbook_save_result(Workbook *book, Cell *cell, const Value *value,
                          uint64_t inputs);
void workbook_drop_cell(Workbook *book, Cell *cell);
/* Copies a value with its text into a cell. */
bool workbook_set_value(Workbook *book, Cell *cell, const Value *value);

Cell *workbook_find(const Cells *cells, int32_t row, int32_t column);
/* Takes CELL over. NULL removes what is there. */
bool workbook_store(Workbook *book, Cells *cells, int32_t row, int32_t column,
                    Cell *cell);
void workbook_drop_cells(Workbook *book, Cells *cells);
Cells workbook_hold_cells(const Cells *cells);
Cursor workbook_cursor(const Cells *cells, const WorkbookArea *area);
Cell *workbook_next(Cursor *cursor);
void workbook_measure(Cells *cells);
/* Calls VISIT for each place where two versions of a sheet hold different cells. */
typedef void (*CellVisit)(void *state, int32_t row, int32_t column);
void workbook_differences(const Cells *left, const Cells *right, CellVisit visit,
                          void *state);

/* ------------------------------------------------------------------------- looks.c */

const char *workbook_text(Workbook *book, const char *text, size_t length);
/* The document's own copy of a look. */
const WorkbookLook *workbook_keep_look(Workbook *book, const WorkbookLook *look);
bool workbook_same_look(const WorkbookLook *left, const WorkbookLook *right);
Looks *workbook_hold_looks(Looks *looks);
void workbook_drop_looks(Looks *looks);
const WorkbookLook *workbook_look_at(const Looks *looks, int32_t row, int32_t column);

/* Replaces the objects of a sheet and takes ITEMS over. */
void workbook_give_objects(Workbook *book, Sheet *sheet, WorkbookObject *items,
                           int32_t count);
/* Lets what stands in elements follow an edit: references in conditions, checks, links,
 * charts and controls, filters and page breaks. EDIT is an insertion or deletion on
 * sheet AT, or NULL when the sheet called OLD got a NAME or, with NULL, was deleted.
 * For a duplicate AT identifies the only sheet to rewrite. */
bool workbook_follow(Workbook *book, int32_t at, const FormulaEdit *edit,
                     const char *old, const char *name);

/* The look a place gets in place of LOOK, which is NULL for the plain one. */
typedef const WorkbookLook *(*LookChange)(Workbook *book, const void *state,
                                          const WorkbookLook *look);
bool workbook_change_looks(Workbook *book, Looks **looks, const WorkbookArea *area,
                           LookChange change, const void *state);
bool workbook_shift_looks(Workbook *book, Looks **looks, bool rows, int32_t start,
                          int32_t count);
/* Puts the looks of an area of SOURCE at another place. */
bool workbook_copy_looks(Workbook *book, Looks **looks, int32_t row, int32_t column,
                         const Looks *source, const WorkbookArea *area);

/* An area that gets a look. */
typedef struct {
  WorkbookArea area;
  const WorkbookLook *look;
} Paint;

/* Replaces all looks at once. Of areas that overlap the later one wins. */
bool workbook_paint(Workbook *book, Looks **looks, Paint *paints, int32_t count);

Sizes *workbook_hold_sizes(Sizes *sizes);
void workbook_drop_sizes(Sizes *sizes);
const Size *workbook_size_at(const Sizes *sizes, int32_t at);
/* Changes the points or the hidden mark. A negative value leaves one alone. */
bool workbook_change_sizes(Workbook *book, Sizes **sizes, int32_t first, int32_t last,
                           double points, int hidden);
/* Adds sizes in ascending order. */
bool workbook_add_size(Workbook *book, Sizes **sizes, const Size *size);
bool workbook_shift_sizes(Workbook *book, Sizes **sizes, int32_t start, int32_t count,
                          int32_t limit);

/* ------------------------------------------------------------------------- links.c */

/* The format a cell shows with when its look says FORMAT. */
const char *workbook_shown_format(const Cell *cell, const char *format);
/* Forgets who reads what and marks every formula. */
int32_t workbook_name_index(Workbook *book, int32_t sheet, const char *name,
                            size_t length, bool last);
void workbook_remove_name(Names *names, int32_t index);
void workbook_unlink(Workbook *book);
/* Keeps the results of a file just read for formulas that cannot be calculated. */
void workbook_keep_results(Workbook *book);
/* Calculates a formula that is not in a cell. */
Value workbook_evaluate(Workbook *book, FormulaContext *context);
/* The result of a file that a formula shows in place of its own, or NULL. */
const Saved *workbook_shown_result(Workbook *book, int32_t sheet, int32_t row,
                                   int32_t column);
/* A place got another content. Marks what depends on it. */
void workbook_touch(Workbook *book, int32_t sheet, int32_t row, int32_t column);
/* A stored formula goes away. */
void workbook_forget(Workbook *book, const Cell *cell);
void workbook_mark_changing(Workbook *book);
/* The cell with a final value, or NULL where nothing is stored. */
Cell *workbook_settled(Workbook *book, int32_t sheet, int32_t row, int32_t column);
void workbook_free_links(Links *links);
void workbook_connect_host(Workbook *book);
int32_t workbook_find_sheet(const Workbook *book, const char *name, size_t length);

/* ---------------------------------------------------------------------- workbook.c */

/* The sheet, ready to change. NULL when there is none. */
Sheet *workbook_edit(Workbook *book, int32_t sheet);
Sheet *workbook_new_sheet(Workbook *book, const char *name);
bool workbook_append_sheet(Workbook *book, Sheet *sheet);
bool workbook_pivot(void *state, const FormulaArea *table, const Value *measure,
                    const Value *pairs, int count, int32_t *row, int32_t *column);
typedef struct FilterRows FilterRows;
bool workbook_table_intersects(const Sheet *sheet, const WorkbookArea *area);
const WorkbookLook *workbook_table_look(Workbook *book, const Sheet *sheet,
                                        int row, int col, const WorkbookLook *base);
bool workbook_grow_tables(Workbook *book, Sheet *sheet, const WorkbookArea *area, FilterRows **before);
void workbook_filter_extension(Workbook *book, Sheet *sheet, int first, int last, FilterRows **before);
Formula *workbook_table_formula(Workbook *book, const Sheet *sheet, const char *text,
                               size_t length, int row, int col, bool array);
void workbook_rebind_tables(Workbook *book);
void workbook_start_filters(Workbook *book);
void workbook_drop_filters(FilterRows *rows);
FilterRows *workbook_filter_rows(Workbook *book,int sheet,const WorkbookArea *change);
void workbook_refilter(Workbook *book,int at,const WorkbookArea *change,FilterRows *before);
void workbook_shift_visuals(Workbook *book, Sheet *sheet, const FormulaEdit *edit);
bool workbook_shift_ends(const FormulaEdit *edit, int32_t limit, int32_t *first, int32_t *last);
void workbook_start_pivots(Workbook *book);
void workbook_follow_pivots(Workbook *book, int32_t at, const char *old,
                            const char *name, const FormulaEdit *edit);
void workbook_refresh_pivots(Workbook *book, int32_t at, const WorkbookArea *area);
void workbook_drop_sheet(Workbook *book, Sheet *sheet);
bool workbook_changed(Workbook *book);
void workbook_prepare(Workbook *book);
/* The text of a formula as the cell at a place shows it. */
void workbook_formula_text(const Cell *cell, int32_t row, int32_t column,
                           FormulaText *out);
bool workbook_area_valid(const WorkbookArea *area);
bool workbook_areas_meet(const WorkbookArea *left, const WorkbookArea *right);
Merges *workbook_own_merges(Workbook *book, Sheet *sheet);
bool workbook_add_merge(Workbook *book, Sheet *sheet, const WorkbookArea *area);
void workbook_drop_merges(Merges *merges);
/* Writes what a formula becomes. HOME is the sheet it stands on or -1. */
typedef bool (*TextChange)(const void *state, const FormulaTree *tree, int32_t home,
                           FormulaText *out);

static inline bool same_text(const char *left, const char *right) {
  return left == right || (left && right && !strcmp(left, right));
}

static inline Value empty_value(void) {
  Value value;
  memset(&value, 0, sizeof value);
  return value;
}

static inline Value error_value(int error) {
  Value value = empty_value();
  value.kind = FORMULA_ERROR;
  value.error = (uint8_t)error;
  return value;
}

static inline Value number_value(double number) {
  Value value = empty_value();
  value.kind = FORMULA_NUMBER;
  value.as.number = number;
  return value;
}

#endif
