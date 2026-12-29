#include "../../workbook.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void check(const Workbook *book, int count, bool tall) {
  WorkbookArea area;
  for (int i = 0; i < count; i++) {
    int row = 2 * i + 1;
    assert(workbook_merged(book, 0, row, 3, &area));
    assert(area.top == row && area.bottom == row && area.left == 1 && area.right == 4);
    assert(!workbook_merged(book, 0, row + 1, 3, &area));
    if (tall) {
      assert(workbook_merged(book, 0, row + 1, 0, &area));
      assert(area.top == 0 && area.bottom == count * 2 && !area.left && !area.right);
    }
  }
}

static void ordered_transitions(void) {
  Workbook *book = workbook_create(NULL);
  WorkbookArea area;
  for (int i = 0; i < 385; i++) {
    int row = i * 3;
    int end = row + (i % 128 == 127 ? 2 : 0);
    if (i % 128 == 0) {
      assert(workbook_set_cell(book, 0, row, 2, "remove", 6));
    }
    assert(workbook_set_cell(book, 0, row, 1, "title", 5));
    assert(workbook_merge(book, 0, &(WorkbookArea){row, 1, end, 3}));
    assert(!strcmp(workbook_value(book, 0, row, 1).as.text, "title"));
    assert(workbook_value(book, 0, row, 2).kind == FORMULA_EMPTY);
    assert(workbook_merged(book, 0, end, 3, &area) && area.top == row);
    if (i && i % 128 == 0) {
      assert(workbook_merged(book, 0, row - 1, 1, &area) && area.top == row - 3);
      assert(!workbook_merge(book, 0, &(WorkbookArea){row - 1, 3, row, 4}));
    }
  }
  assert(workbook_merge(book, 0, &(WorkbookArea){1152, 5, 1152, 6}));
  assert(workbook_merge(book, 0, &(WorkbookArea){384, 5, 384, 6}));
  assert(workbook_merge(book, 0, &(WorkbookArea){1155, 1, 1160, 3}));
  assert(workbook_merged(book, 0, 1160, 3, &area) && area.top == 1155);
  assert(!workbook_merge(book, 0, &(WorkbookArea){1159, 2, 1159, 4}));
  assert(workbook_set_cell(book, 0, 1162, 2, "saved", 5));
  WorkbookStep *step = workbook_snapshot(book);
  assert(step && workbook_merge(book, 0, &(WorkbookArea){1161, 1, 1162, 3}));
  assert(workbook_value(book, 0, 1162, 2).kind == FORMULA_EMPTY);
  assert(workbook_restore(book, step));
  workbook_step_free(book, step);
  assert(!strcmp(workbook_value(book, 0, 1162, 2).as.text, "saved"));
  assert(workbook_set_array(book, 0, &(WorkbookArea){1163, 1, 1164, 1}, "=1", 2));
  assert(!workbook_merge(book, 0, &(WorkbookArea){1161, 1, 1164, 3}));
  assert(!strcmp(workbook_value(book, 0, 1162, 2).as.text, "saved"));
  workbook_free(book);
}

static void boundaries(void) {
  Workbook *book = workbook_create(NULL);
  WorkbookArea area;
  for (int i = 0; i < 385; i++) {
    int row = (i * 47 % 385) * 2;
    assert(workbook_merge(book, 0, &(WorkbookArea){row, 1, row, 2}));
  }
  for (int i = 0; i < 260; i++) {
    assert(workbook_merge(book, 0, &(WorkbookArea){2, 5 + 2 * i, 2, 6 + 2 * i}));
  }
  assert(workbook_merge(book, 0, &(WorkbookArea){0, 0, 800, 0}));
  assert(workbook_merge(book, 0, &(WorkbookArea){7, 4, 807, 4}));
  assert(!workbook_merge(book, 0, &(WorkbookArea){800, 0, 800, 1}));
  assert(!workbook_merge(book, 0, &(WorkbookArea){807, 3, 807, 4}));
  assert(!workbook_merge(book, 0, &(WorkbookArea){1, 331, 700, 331}));
  WorkbookStep *step = workbook_snapshot(book);
  assert(step && workbook_insert(book, 0, true, 200, 15));
  assert(workbook_merged(book, 0, 822, 4, &area) && area.top == 7);
  assert(workbook_delete(book, 0, true, 200, 15));
  assert(workbook_unmerge(book, 0, &(WorkbookArea){2, 4, 807, 600}));
  assert(!workbook_merged(book, 0, 807, 4, &area));
  assert(workbook_merged(book, 0, 800, 0, &area));
  WorkbookClip *clip = workbook_copy(book, 0, &(WorkbookArea){0, 0, 800, 2});
  assert(clip && workbook_paste(book, 0, 0, 6, clip));
  workbook_clip_free(clip);
  for (int i = 0; i < 385; i++) {
    assert(workbook_merged(book, 0, 2 * i, 8, &area) && area.left == 7);
  }
  assert(workbook_unmerge(book, 0, &(WorkbookArea){0, 0, 900, 10}));
  for (int i = 0; i < 140; i++) {
    assert(workbook_merge(book, 0, &(WorkbookArea){i, 0, i, 3}));
  }
  assert(workbook_unmerge(book, 0, &(WorkbookArea){10, 0, 139, 3}));
  WorkbookStep *small = workbook_snapshot(book);
  assert(small && workbook_unmerge(book, 0, &(WorkbookArea){0, 0, 9, 3}));
  for (int i = 0; i < 140; i++) {
    assert(workbook_merge(book, 0, &(WorkbookArea){i, 0, i, 3}));
  }
  assert(workbook_restore(book, small));
  workbook_step_free(book, small);
  assert(workbook_merged(book, 0, 9, 3, &area));
  assert(!workbook_merged(book, 0, 10, 3, &area));
  assert(workbook_restore(book, step));
  workbook_step_free(book, step);
  for (int format = WORKBOOK_GNUMERIC; format <= WORKBOOK_XLSX; format++) {
    size_t size;
    unsigned char *data = workbook_save(book, format, &size);
    assert(data);
    Workbook *again = workbook_open(NULL, data, size, NULL);
    assert(again);
    for (int i = 0; i < 260; i++) {
      assert(workbook_merged(again, 0, 2, 5 + 2 * i, &area) && area.right == 6 + 2 * i);
    }
    for (int i = 0; i < 385; i++) {
      assert(workbook_merged(again, 0, 2 * i, 2, &area) && area.left == 1);
    }
    assert(workbook_merged(again, 0, 800, 0, &area) && area.top == 0);
    assert(workbook_merged(again, 0, 807, 4, &area) && area.top == 7);
    workbook_free(again);
    free(data);
  }
  workbook_free(book);
}

int main(int argc, char **argv) {
  if (argc == 1) {
    ordered_transitions();
    boundaries();
    return 0;
  }
  assert(argc == 4);
  int count = atoi(argv[1]);
  bool tall = !strcmp(argv[3], "tall");
  bool reverse = !strcmp(argv[3], "reverse");
  bool shuffled = !strcmp(argv[3], "shuffled");
  for (int trial = 0; trial < 5; trial++) {
    Workbook *book = workbook_create(NULL);
    for (int i = 0; i < count; i++) {
      char label[40];
      int n = snprintf(label, sizeof label, "Section %d", i + 1);
      assert(workbook_set_cell(book, 0, i * 2 + 1, 1, label, n));
      assert(workbook_set_cell(book, 0, i * 2 + 2, 2, "42", 2));
    }
    if (tall) {
      assert(workbook_set_cell(book, 0, 0, 0, "Region", 6));
    }
    clock_t start = clock();
    if (tall) {
      assert(workbook_merge(book, 0, &(WorkbookArea){0, 0, count * 2, 0}));
    }
    for (int i = 0; i < count; i++) {
      int section = reverse ? count - 1 - i : shuffled ? i * 7919 % count : i;
      int row = section * 2 + 1;
      assert(workbook_merge(book, 0, &(WorkbookArea){row, 1, row, 4}));
    }
    clock_t merged = clock();
    check(book, count, tall);
    clock_t end = clock();
    if (!trial) {
      size_t n;
      unsigned char *data = workbook_save(book, WORKBOOK_XLSX, &n);
      FILE *file = fopen(argv[2], "wb");
      assert(data && file && fwrite(data, 1, n, file) == n && !fclose(file));
      Workbook *again = workbook_open(NULL, data, n, NULL);
      assert(again);
      check(again, count, tall);
      workbook_free(again);
      free(data);
    } else {
      double scale = 1e6 / CLOCKS_PER_SEC;
      printf("%.3f %.3f %.3f\n", (end - start) * scale, (merged - start) * scale,
             (end - merged) * scale);
    }
    workbook_free(book);
  }
  return 0;
}
