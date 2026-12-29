#include "store.h"

/* Copying cells with their formulas, looks and joined areas. */

/* Whether the whole array formula of a cell lies in an area. */
static bool whole_array(const ArrayPart *part, int32_t row, int32_t column,
                        const WorkbookArea *area) {
  int32_t top = row - part->row, left = column - part->column;
  return top >= area->top && left >= area->left &&
         top + part->rows - 1 <= area->bottom &&
         left + part->columns - 1 <= area->right;
}

WorkbookClip *workbook_copy(Workbook *book, int32_t at, const WorkbookArea *area) {
  book->failed = false;
  if (at < 0 || at >= book->sheet_count || !workbook_area_valid(area)) {
    return NULL;
  }
  const Sheet *sheet = book->sheets[at];
  WorkbookClip *clip = workbook_obtain(book, sizeof *clip);
  if (!clip) {
    return NULL;
  }
  clip->book = book;
  clip->next = book->clips;
  book->clips = clip;
  clip->rows = area->bottom - area->top + 1;
  clip->columns = area->right - area->left + 1;
  clip->looks = workbook_hold_looks(sheet->looks);
  clip->source = *area;
  Cursor cursor = workbook_cursor(&sheet->cells, area);
  for (Cell *cell; (cell = workbook_next(&cursor)) && !book->failed;) {
    int32_t row = cursor.row - area->top, column = cursor.column - area->left;
    if (!cell->formula) {
      cell->references++;
      workbook_store(book, &clip->cells, row, column, cell);
      continue;
    }
    /* A part of an array formula is copied as its value. */
    bool whole =
        !cell->part || whole_array(cell->part, cursor.row, cursor.column, area);
    Value value = workbook_value(book, at, cursor.row, cursor.column);
    Cell *made =
        whole ? workbook_moved_cell(book, cell, workbook_hold_formula(cell->formula))
              : workbook_new_cell(book, &value, NULL, NULL);
    if (made && whole) {
      workbook_set_value(book, made, &value);
    }
    workbook_store(book, &clip->cells, row, column, made);
  }
  for (int32_t i = 0; sheet->merges && i < sheet->merges->count; i++) {
    WorkbookArea merge = *workbook_merge_at(sheet->merges, i);
    if (merge.top >= area->top && merge.bottom <= area->bottom &&
        merge.left >= area->left && merge.right <= area->right) {
      Sheet holder;
      memset(&holder, 0, sizeof holder);
      holder.merges = clip->merges;
      merge.top -= area->top;
      merge.bottom -= area->top;
      merge.left -= area->left;
      merge.right -= area->left;
      workbook_add_merge(book, &holder, &merge);
      clip->merges = holder.merges;
    }
  }
  if (book->failed) {
    workbook_clip_free(clip);
    return NULL;
  }
  return clip;
}

void workbook_clip_size(const WorkbookClip *clip, int32_t *rows, int32_t *columns) {
  *rows = clip->rows;
  *columns = clip->columns;
}

void workbook_clip_free(WorkbookClip *clip) {
  if (!clip) {
    return;
  }
  WorkbookClip **place = &clip->book->clips;
  while (*place && *place != clip) {
    place = &(*place)->next;
  }
  if (*place) {
    *place = clip->next;
  }
  workbook_drop_cells(clip->book, &clip->cells);
  workbook_drop_looks(clip->looks);
  workbook_drop_merges(clip->merges);
  free(clip);
}

/* After more changes than this everything is calculated again. */
enum { MANY_CHANGES = 10000 };

static void touch_all(Workbook *book, int32_t at, const Cells *cells,
                      const WorkbookArea *area, int32_t row, int32_t column) {
  Cursor cursor = workbook_cursor(cells, area);
  while (workbook_next(&cursor)) {
    workbook_touch(book, at, row + cursor.row, column + cursor.column);
  }
}

bool workbook_paste(Workbook *book, int32_t at, int32_t row, int32_t column,
                    const WorkbookClip *clip) {
  WorkbookArea area = {row, column, row + clip->rows - 1, column + clip->columns - 1};
  if (clip->book != book || row > WORKBOOK_ROWS - clip->rows ||
      column > WORKBOOK_COLUMNS - clip->columns || !workbook_area_valid(&area) ||
      at < 0 || at >= book->sheet_count) {
    return false;
  }
  Cells old = workbook_hold_cells(&book->sheets[at]->cells);
  Cursor cursor = workbook_cursor(&old, &area);
  bool good = true;
  for (const Cell *cell; (cell = workbook_next(&cursor));) {
    good = good &&
           (!cell->part || whole_array(cell->part, cursor.row, cursor.column, &area));
  }
  Sheet *sheet = good ? workbook_edit(book, at) : NULL;
  if (sheet) {
    FilterRows *before = workbook_filter_rows(book, at, &area);
    int32_t changes = clip->cells.count;
    cursor = workbook_cursor(&old, &area);
    while (workbook_next(&cursor)) {
      workbook_store(book, &sheet->cells, cursor.row, cursor.column, NULL);
      changes++;
    }
    cursor = workbook_cursor(&clip->cells, NULL);
    for (Cell *cell; (cell = workbook_next(&cursor)) && !book->failed;) {
      if (cell->formula) {
        /* References count from the cell that holds the formula, so the copy can
         * share it. */
        cell = workbook_moved_cell(book, cell, workbook_hold_formula(cell->formula));
      } else {
        cell->references++;
      }
      workbook_store(book, &sheet->cells, row + cursor.row, column + cursor.column,
                     cell);
    }
    workbook_copy_looks(book, &sheet->looks, row, column, clip->looks, &clip->source);
    if (sheet->merges) {
      workbook_unmerge(book, at, &area);
    }
    for (int32_t i = 0; clip->merges && i < clip->merges->count; i++) {
      WorkbookArea merge = *workbook_merge_at(clip->merges, i);
      merge.top += row;
      merge.bottom += row;
      merge.left += column;
      merge.right += column;
      workbook_add_merge(book, sheet, &merge);
    }
    if (changes > MANY_CHANGES) {
      workbook_unlink(book);
    } else {
      touch_all(book, at, &old, &area, 0, 0);
      touch_all(book, at, &clip->cells, NULL, row, column);
    }
    if (clip->cells.count && workbook_grow_tables(book, sheet, &area, &before))
      workbook_rebind_tables(book);
    workbook_refresh_pivots(book, at, &area);
    workbook_refilter(book, at, &area, before);
  }
  workbook_drop_cells(book, &old);
  return sheet && workbook_changed(book);
}
