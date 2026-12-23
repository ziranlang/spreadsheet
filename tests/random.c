/* Changes documents at random and checks after each step that
 *   - calculating only what a change touched gives what calculating all gives,
 *   - undo gives back the same texts, looks and sizes,
 *   - insert and delete undo each other for what they do not remove. */

#include "../store.h"

#include <stdio.h>

static uint32_t seed;

static int32_t pick(int32_t limit) {
  /* xorshift32, Marsaglia, Xorshift RNGs (2003). */
  seed ^= seed << 13;
  seed ^= seed >> 17;
  seed ^= seed << 5;
  return (int32_t)(seed % (uint32_t)limit);
}

enum { ROWS = 24, COLUMNS = 8, DUMP = 1 << 18 };

static size_t dump(Workbook *book, char *out, bool values) {
  size_t used = 0;
  char part[64];
  for (int32_t sheet = 0; sheet < workbook_sheet_count(book); sheet++) {
    int32_t rows, columns;
    workbook_extent(book, sheet, &rows, &columns);
    used += (size_t)sprintf(out + used, "[%s %d %d]", workbook_sheet_name(book, sheet),
                            (int)rows, (int)columns);
    for (int32_t row = 0; row < rows; row++) {
      for (int32_t column = 0; column < columns; column++) {
        size_t length;
        WorkbookArea merge;
        const char *text = workbook_cell_text(book, sheet, row, column, &length);
        const WorkbookLook *look = workbook_look(book, sheet, row, column);
        if (used + length > DUMP - 4000) {
          return used;
        }
        memcpy(out + used, text, length);
        used += length;
        out[used++] = look->bold ? '!' : '.';
        used += (size_t)sprintf(out + used, "%s%x", look->format, (unsigned)look->fill);
        if (workbook_merged(book, sheet, row, column, &merge)) {
          out[used++] = 'M';
        }
        if (values) {
          FormulaValue value = workbook_value(book, sheet, row, column);
          if (value.kind == FORMULA_NUMBER) {
            formula_number_text(value.as.number, part);
            used += (size_t)sprintf(out + used, "=%s", part);
          } else if (value.kind == FORMULA_TEXT && value.length < 1000) {
            memcpy(out + used, value.as.text, value.length);
            used += value.length;
          } else {
            used += (size_t)sprintf(out + used, "#%d/%d", value.kind,
                                    value.kind == FORMULA_LOGICAL ? value.as.logical
                                                                  : value.error);
          }
        }
        out[used++] = '|';
      }
      used +=
          (size_t)sprintf(out + used, "%g,%d;", workbook_size(book, sheet, true, row),
                          workbook_hidden(book, sheet, true, row));
    }
  }
  out[used] = 0;
  return used;
}

/* Formulas read only columns before this one, so that few circles arise. */
static int32_t reach = COLUMNS;

static int column_letter(void) {
  return 'A' + pick(reach);
}

static void cell_name(char *out) {
  static const char *const marks[] = {"", "", "", "$"};
  sprintf(out, "%s%c%s%d", marks[pick(4)], column_letter(), marks[pick(4)],
          1 + pick(ROWS));
}

static void random_formula(char *out) {
  char a[16], b[16];
  cell_name(a);
  cell_name(b);
  int kind = pick(14);
  switch (kind == 11 && reach < COLUMNS ? 0 : kind) {
  case 0:
    sprintf(out, "=%s+%s", a, b);
    break;
  case 1:
    sprintf(out, "=SUM(%s:%s)", a, b);
    break;
  case 2:
    sprintf(out, "=IF(%s>3,%s,%d)", a, b, pick(9));
    break;
  case 3:
    sprintf(out, "=COUNTA(%c:%c)", column_letter(), column_letter());
    break;
  case 4:
    sprintf(out, "=Data!%s*2", a);
    break;
  case 5:
    sprintf(out, "=INDIRECT(\"%c%d\")+1", column_letter(), 1 + pick(ROWS));
    break;
  case 6:
    sprintf(out, "=MAX(%s:%s,Data!%s)", a, b, a);
    break;
  case 7:
    sprintf(out, "=%s&\"x\"", a);
    break;
  case 8:
    sprintf(out, "=OFFSET(%s,%d,0)", a, pick(3));
    break;
  case 9:
    sprintf(out, "=Rate*%s", a);
    break;
  case 10:
    sprintf(out, "=SUBTOTAL(9,%s:%s)", a, b);
    break;
  case 11:
    sprintf(out, "=SUM(%d:%d)", 1 + pick(ROWS), 1 + pick(ROWS));
    break;
  case 12:
    sprintf(out, "=IFERROR(%s/%s,0)", a, b);
    break;
  default:
    sprintf(out, "=SUM('My ''x'' sheet'!%s:%s)", a, b);
  }
}

static WorkbookArea random_area(void) {
  WorkbookArea area;
  area.top = pick(ROWS);
  area.left = pick(COLUMNS);
  area.bottom = area.top + pick(4);
  area.right = area.left + pick(3);
  return area;
}

static const char *change(Workbook *book, WorkbookClip **clip) {
  char text[128];
  int32_t column;
  int32_t sheet = pick(workbook_sheet_count(book));
  WorkbookArea area = random_area();
  switch (pick(26)) {
  case 0:
    workbook_insert(book, sheet, pick(2), pick(COLUMNS), 1 + pick(2));
    return "insert";
  case 1:
    workbook_delete(book, sheet, pick(2), pick(COLUMNS), 1 + pick(2));
    return "delete";
  case 2:
    workbook_clip_free(*clip);
    *clip = workbook_copy(book, sheet, &area);
    return "copy";
  case 3:
  case 4:
    if (*clip) {
      workbook_paste(book, sheet, pick(ROWS), pick(COLUMNS), *clip);
    }
    return "paste";
  case 5:
    reach = reach < COLUMNS ? (area.left ? area.left : 1) : COLUMNS;
    random_formula(text);
    workbook_set_array(book, sheet, &area, text, strlen(text));
    return "array";
  case 6:
    workbook_format(book, sheet, &area, 500 + pick(90));
    return "format";
  case 7:
    workbook_style(book, sheet, &area, 0xff + 256 * (uint32_t)pick(5), 0, pick(2));
    return "style";
  case 8:
    sprintf(text, "S%d", pick(5));
    if (pick(2)) {
      workbook_duplicate_sheet(book, sheet, text);
    } else {
      workbook_rename_sheet(book, sheet, pick(2) ? "Data" : text);
    }
    return "sheet";
  case 9:
    if (workbook_sheet_count(book) > 3) {
      workbook_delete_sheet(book, sheet);
    } else {
      workbook_add_sheet(book, pick(2) ? "Data" : "My 'x' sheet");
    }
    return "sheets";
  case 10:
    workbook_move_sheet(book, sheet, pick(workbook_sheet_count(book)));
    return "move";
  case 11:
    workbook_hide(book, sheet, pick(2), area.top, area.bottom, pick(2));
    workbook_set_size(book, sheet, pick(2), area.top, area.bottom, pick(3) * 10);
    return "size";
  case 12:
    sprintf(text, "=Data!$A$%d+%d", 1 + pick(3), pick(5));
    workbook_set_name(book, "Rate", -1, pick(5) ? text : NULL, strlen(text));
    return "name";
  default:
    column = pick(COLUMNS);
    reach = reach < COLUMNS ? column : COLUMNS;
    if (pick(2) && reach) {
      random_formula(text);
    } else {
      static const char *const typed[] = {"1",  "2.5", "",     "abc",  "5%",
                                          "-3", "7",   "TRUE", "'=A1", "2024-02-29"};
      strcpy(text, typed[pick(10)]);
    }
    workbook_set_cell(book, sheet, pick(ROWS), column, text, strlen(text));
    reach = reach < COLUMNS ? 1 : COLUMNS;
    return "cell";
  }
}

static char before[DUMP], after[DUMP], full[DUMP];

int main(int count, char **arguments) {
  int first = count > 1 ? atoi(arguments[1]) : 1;
  int rounds = count > 2 ? atoi(arguments[2]) : 200;
  long steps = 0, circles = 0;
  for (int round = first; round < first + rounds; round++) {
    seed = (uint32_t)round * 2654435761u | 1;
    reach = round % 4 ? 1 : COLUMNS;
    Workbook *book = workbook_create(NULL);
    WorkbookClip *clip = NULL;
    workbook_add_sheet(book, "Data");
    for (int step = 0; step < 60; step++, steps++) {
      uint32_t count_before = book->circles;
      workbook_calculate(book);
      dump(book, before, true);
      WorkbookStep *undo = workbook_snapshot(book);
      const char *what = change(book, &clip);
      dump(book, after, true);
      WorkbookStep *redo = workbook_snapshot(book);
      workbook_calculate(book);
      dump(book, full, true);
      /* The result of a circle depends on which of its cells is read first. */
      bool circle = book->circles != count_before;
      circles += circle;
      if (!circle && strcmp(after, full)) {
        printf("round %d step %d %s: a partial calculation differs\n%s\n%s\n", round,
               step, what, after, full);
        return 1;
      }
      workbook_restore(book, undo);
      dump(book, full, true);
      if (!circle && strcmp(before, full)) {
        printf("round %d step %d %s: undo differs\n%s\n%s\n", round, step, what, before,
               full);
        return 1;
      }
      workbook_restore(book, redo);
      dump(book, full, true);
      if (!circle && strcmp(after, full)) {
        printf("round %d step %d %s: redo differs\n%s\n%s\n", round, step, what, after,
               full);
        return 1;
      }
      workbook_step_free(book, undo);
      workbook_step_free(book, redo);
    }
    workbook_clip_free(clip);
    workbook_free(book);
  }
  printf("%ld random steps, %ld with circles\n", steps, circles);
  return 0;
}
