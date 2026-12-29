#include "../../files.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void expect(Workbook *book, int sheet, int row, double wanted) {
  FormulaValue value = workbook_value(book, sheet, row, 0);
  assert(value.kind == FORMULA_NUMBER && value.as.number == wanted);
}

static void duplicates(void) {
  Workbook *book = workbook_create(NULL);
  assert(book && workbook_add_sheet(book, "Other"));
  Loader loader = {.book = book};
  for (int i = 0; i < 4; i++) {
    char value[] = {'=', '1' + i, 0};
    assert(loader_name(&loader, i % 2 ? "Rate" : "RATE",
                       i < 2 ? -1 : book->sheets[0]->id,
                       workbook_new_formula(book, value, 2, 0, 0, false)));
  }
  for (int sheet = 0; sheet < 2; sheet++) {
    assert(workbook_set_cell(book, sheet, 0, 0, "=rate", 5));
    expect(book, sheet, 0, sheet ? 1 : 4);
  }
  assert(workbook_set_name(book, "rate", -1, NULL, 0));
  expect(book, 1, 0, 2);
  expect(book, 0, 0, 3);
  assert(workbook_set_name(book, "rate", 0, NULL, 0));
  expect(book, 0, 0, 3);
  assert(workbook_set_name(book, "rate", 0, NULL, 0));
  expect(book, 0, 0, 2);
  assert(workbook_set_name(book, "rate", -1, NULL, 0));
  assert(workbook_value(book, 0, 0, 0).kind == FORMULA_ERROR);
  assert(workbook_set_name(book, "rate", -1, "=8", 2));
  expect(book, 0, 0, 8);
  workbook_free(book);
}

static void retarget(void) {
  Workbook *book = workbook_create(NULL);
  assert(book && workbook_set_cell(book, 0, 0, 1, "2", 1));
  assert(workbook_set_cell(book, 0, 0, 2, "4", 1));
  assert(workbook_set_cell(book, 0, 0, 0, "=Rate+Fee", 9));
  assert(workbook_set_name(book, "Rate", -1, "=$B$1", 5));
  assert(workbook_set_name(book, "Fee", -1, "=1", 2));
  expect(book, 0, 0, 3);
  assert(workbook_set_name(book, "Fee", -1, "=3", 2));
  assert(workbook_set_name(book, "Rate", -1, "=$C$1", 5));
  expect(book, 0, 0, 7);
  assert(workbook_set_cell(book, 0, 0, 2, "8", 1));
  expect(book, 0, 0, 11);
  workbook_free(book);
}

static void edits(void) {
  Workbook *book = workbook_create(NULL);
  assert(book && workbook_add_sheet(book, "Other"));
  assert(workbook_set_name(book, "Rate", -1, "=3", 2));
  assert(workbook_set_name(book, "RATE", 0, "=7", 2));
  assert(workbook_set_name(book, "Fee", -1, "=1", 2));
  for (int sheet = 0; sheet < 2; sheet++) {
    assert(workbook_set_cell(book, sheet, 0, 0, "+rate+Fee", 9));
    expect(book, sheet, 0, sheet ? 4 : 8);
  }
  WorkbookStep *step = workbook_snapshot(book);
  assert(step && workbook_set_name(book, "rate", 0, "=9", 2));
  expect(book, 0, 0, 10);
  assert(workbook_duplicate_sheet(book, 0, "Copy"));
  expect(book, 1, 0, 10);
  assert(workbook_set_name(book, "Rate", 0, NULL, 0));
  expect(book, 0, 0, 4);
  expect(book, 1, 0, 10);
  assert(workbook_delete_sheet(book, 1));
  expect(book, 1, 0, 4);
  assert(workbook_restore(book, step));
  workbook_step_free(book, step);
  expect(book, 0, 0, 8);
  assert(workbook_set_name(book, "FÉE", -1, "=5", 2));
  assert(workbook_set_cell(book, 0, 1, 0, "=fée+fee", strlen("=fée+fee")));
  expect(book, 0, 1, 6);
  assert(workbook_set_name(book, "Fee", -1, NULL, 0));
  assert(workbook_value(book, 0, 1, 0).kind == FORMULA_ERROR);
  workbook_free(book);
}

int main(int argc, char **argv) {
  if (argc == 1) {
    retarget();
    duplicates();
    edits();
    return 0;
  }
  bool update = argc == 4 && !strcmp(argv[3], "update");
  bool prune = argc == 4 && !strcmp(argv[3], "prune");
  assert(argc == 3 || update || prune);
  int count = atoi(argv[1]);
  for (int trial = 0; trial < 5; trial++) {
    Workbook *book = workbook_create(NULL);
    clock_t start = clock();
    for (int i = 0; i < count; i++) {
      char name[40], value[40];
      int id = i * 37 % count;
      snprintf(name, sizeof name, "Price_%05d", id);
      int n = snprintf(value, sizeof value, "=%d", id + 1);
      assert(workbook_set_name(book, name, -1, value, n));
    }
    clock_t defined = clock();
    for (int i = 0; i < count; i++) {
      char formula[40];
      int n = snprintf(formula, sizeof formula, "=price_%05d*2", i);
      assert(workbook_set_cell(book, 0, i, 0, formula, n));
    }
    if (prune) {
      for (int i = 0; i < count; i++) {
        char name[40];
        snprintf(name, sizeof name, "Old_%05d", i * 37 % count);
        assert(workbook_set_name(book, name, -1, "=0", 2));
      }
    }
    if (update || prune) {
      for (int i = 0; i < count; i++) {
        expect(book, 0, i, (i + 1) * 2);
      }
      start = clock();
      for (int i = 0; i < count; i++) {
        char name[40], value[40];
        if (prune) {
          snprintf(name, sizeof name, "old_%05d", i);
          assert(workbook_set_name(book, name, -1, NULL, 0));
          continue;
        }
        snprintf(name, sizeof name, "Price_%05d", i);
        int n = snprintf(value, sizeof value, "=%d", i + 2);
        assert(workbook_set_name(book, name, -1, value, n));
      }
      defined = clock();
    }
    clock_t ready = update || prune ? defined : clock();
    for (int i = 0; i < count; i++) {
      expect(book, 0, i, (i + 1 + update) * 2);
    }
    clock_t end = clock();
    if (!trial) {
      size_t n;
      unsigned char *data = workbook_save(book, WORKBOOK_ODS, &n);
      FILE *file = fopen(argv[2], "wb");
      assert(data && file && fwrite(data, 1, n, file) == n && !fclose(file));
      Workbook *again = workbook_open(NULL, data, n, NULL);
      assert(again);
      workbook_calculate(again);
      for (int i = 0; i < count; i++) {
        expect(again, 0, i, (i + 1 + update) * 2);
      }
      workbook_free(again);
      free(data);
    } else {
      double scale = 1e6 / CLOCKS_PER_SEC;
      printf("%.3f %.3f %.3f %.3f\n", (end - start) * scale, (defined - start) * scale,
             (ready - defined) * scale, (end - ready) * scale);
    }
    workbook_free(book);
  }
  return 0;
}
