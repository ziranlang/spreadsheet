#include "../../workbook.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void check(Workbook *book, int count, int down, int right) {
  for (int i = 0; i < count; i++) {
    int r = i + 3 + down;
    char expected[96];
    int n =
        snprintf(expected, sizeof expected, "=$%c$%d+%c%d+SUM($%c%d:%c%d)", 'A' + right,
                 2 + down, 'B' + right, r, 'C' + right, r, 'D' + right, r);
    size_t length;
    const char *text = workbook_cell_text(book, 0, r - 1, 4 + right, &length);
    assert(length == (size_t)n && !memcmp(text, expected, length));
    FormulaValue value = workbook_value(book, 0, r - 1, 4 + right);
    assert(value.kind == FORMULA_NUMBER && value.as.number == i + 13);
  }
}

static void paste_styles(void) {
  Workbook *book = workbook_create(NULL);
  assert(book && workbook_set_cell(book, 0, 0, 0, "=B1", 3));
  WorkbookClip *plain = workbook_copy(book, 0, &(WorkbookArea){0, 0, 0, 0});
  assert(plain && workbook_paste(book, 0, 1, 0, plain));
  size_t length;
  unsigned char *data = workbook_save(book, WORKBOOK_XLSX, &length);
  assert(data && length);
  free(data);
  assert(workbook_style(book, 0, &(WorkbookArea){1, 0, 1, 0}, 0, 0, true));
  WorkbookClip *bold = workbook_copy(book, 0, &(WorkbookArea){1, 0, 1, 0});
  assert(bold && workbook_paste(book, 0, 1, 0, plain));
  assert(!workbook_look(book, 0, 1, 0)->bold);
  assert(workbook_paste(book, 0, 2, 0, bold));
  assert(workbook_look(book, 0, 2, 0)->bold);
  workbook_clip_free(bold);
  workbook_clip_free(plain);
  workbook_free(book);
}

int main(int argc, char **argv) {
  if (argc == 1) {
    paste_styles();
    return 0;
  }
  bool copied = argc == 4 && !strcmp(argv[3], "copied");
  assert(argc == 3 || copied);
  int count = atoi(argv[1]);
  for (int trial = 0; trial < 5; trial++) {
    Workbook *book = workbook_create(NULL);
    assert(book && workbook_set_cell(book, 0, 1, 0, "10", 2));
    WorkbookClip *clip = NULL;
    for (int i = 0; i < count; i++) {
      char text[96];
      int n = snprintf(text, sizeof text, "%d", i);
      assert(workbook_set_cell(book, 0, i + 2, 1, text, n));
      assert(workbook_set_cell(book, 0, i + 2, 2, "1", 1));
      assert(workbook_set_cell(book, 0, i + 2, 3, "2", 1));
      if (clip) {
        assert(workbook_paste(book, 0, i + 2, 4, clip));
        continue;
      }
      n = snprintf(text, sizeof text, "=$A$2+B%d+SUM($C%d:D%d)", i + 3, i + 3, i + 3);
      assert(workbook_set_cell(book, 0, i + 2, 4, text, n));
      if (copied) {
        clip = workbook_copy(book, 0, &(WorkbookArea){2, 4, 2, 4});
        assert(clip);
      }
    }
    if (clip) {
      workbook_clip_free(clip);
    }
    check(book, count, 0, 0);
    clock_t start = clock();
    assert(workbook_insert(book, 0, true, 1, 2));
    assert(workbook_insert(book, 0, false, 0, 1));
    clock_t inserted = clock();
    check(book, count, 2, 1);
    if (!trial) {
      size_t length;
      unsigned char *data = workbook_save(book, WORKBOOK_XLSX, &length);
      FILE *file = fopen(argv[2], "wb");
      assert(data && file && fwrite(data, 1, length, file) == length && !fclose(file));
      Workbook *again = workbook_open(NULL, data, length, NULL);
      assert(again);
      workbook_calculate(again);
      check(again, count, 2, 1);
      workbook_free(again);
      free(data);
    }
    clock_t ready = clock();
    assert(workbook_delete(book, 0, false, 0, 1));
    assert(workbook_delete(book, 0, true, 1, 2));
    clock_t deleted = clock();
    check(book, count, 0, 0);
    if (trial) {
      double scale = 1e6 / CLOCKS_PER_SEC;
      printf("%.3f %.3f %.3f\n", (inserted - start + deleted - ready) * scale,
             (inserted - start) * scale, (deleted - ready) * scale);
    }
    workbook_free(book);
  }
  return 0;
}
