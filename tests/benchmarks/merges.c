#include "../../workbook.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void check_edits(void) {
  Workbook *book = workbook_create(NULL);
  WorkbookArea vertical = {2, 1, 4, 2}, area;
  assert(workbook_merge(book, 0, &vertical));
  WorkbookStep *step = workbook_snapshot(book);
  assert(step && workbook_insert(book, 0, true, 3, 7));
  assert(workbook_merged(book, 0, 11, 2, &area) && area.top == 2 && area.bottom == 11);
  assert(!workbook_merge(book, 0, &(WorkbookArea){11, 2, 11, 3}));
  assert(workbook_merge(book, 0, &(WorkbookArea){11, 3, 11, 4}));
  assert(!workbook_merge(book, 0, &(WorkbookArea){0, 4, 12, 4}));
  assert(workbook_delete(book, 0, true, 3, 7));
  assert(workbook_merged(book, 0, 4, 1, &area) && area.bottom == 4);
  assert(workbook_restore(book, step));
  workbook_step_free(book, step);
  assert(!workbook_merged(book, 0, 11, 2, &area));
  assert(workbook_unmerge(book, 0, &vertical));
  assert(workbook_merge(book, 0, &vertical));
  assert(workbook_set_cell(book, 0, 1, 0, "kept", 4));
  assert(workbook_set_cell(book, 0, 1, 1, "gone", 4));
  assert(workbook_merge(book, 0, &(WorkbookArea){1, 0, 1, 1}));
  assert(workbook_value(book, 0, 1, 1).kind == FORMULA_EMPTY);
  assert(!strcmp(workbook_value(book, 0, 1, 0).as.text, "kept"));
  assert(workbook_set_array(book, 0, &(WorkbookArea){5, 0, 6, 0}, "=1", 2));
  assert(!workbook_merge(book, 0, &(WorkbookArea){6, 0, 6, 2}));
  workbook_free(book);
}

int main(int argc, char **argv) {
  if (argc == 1) {
    check_edits();
    return 0;
  }
  assert(argc == 3);
  int count = atoi(argv[1]);
  for (int trial = 0; trial < 5; trial++) {
    clock_t start = clock();
    Workbook *book = workbook_create(NULL);
    for (int i = 0; i < count; i++) {
      char label[40];
      int n = snprintf(label, sizeof label, "Section %d", i + 1);
      assert(workbook_set_cell(book, 0, i * 2, 0, label, n));
      assert(workbook_set_cell(book, 0, i * 2 + 1, 0, "Amount", 6));
      assert(workbook_set_cell(book, 0, i * 2 + 1, 1, "42", 2));
    }
    clock_t populated = clock();
    for (int i = 0; i < count; i++) {
      assert(workbook_merge(book, 0, &(WorkbookArea){i * 2, 0, i * 2, 3}));
    }
    clock_t end = clock();
    for (int i = 0; i < count; i++) {
      WorkbookArea area;
      assert(workbook_merged(book, 0, i * 2, 3, &area) && area.top == i * 2 &&
             area.bottom == i * 2 && area.left == 0 && area.right == 3);
      assert(!workbook_merged(book, 0, i * 2 + 1, 0, &area));
    }
    if (!trial) {
      size_t n;
      unsigned char *data = workbook_save(book, WORKBOOK_XLSX, &n);
      FILE *file = fopen(argv[2], "wb");
      assert(data && file && fwrite(data, 1, n, file) == n && !fclose(file));
      free(data);
    } else {
      printf("%.3f %.3f\n", (end - start) * 1e6 / CLOCKS_PER_SEC,
             (end - populated) * 1e6 / CLOCKS_PER_SEC);
    }
    workbook_free(book);
  }
  return 0;
}
