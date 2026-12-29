/* Time the C99 engine only, excluding file I/O and process startup. */
#include "../../workbook.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void expect_cell(Workbook *book, int row, int column, int expected) {
  FormulaValue result = workbook_value(book, 0, row, column);
  assert(result.kind == FORMULA_NUMBER && result.as.number == expected);
}

static void expect(Workbook *book, int row, int expected) {
  expect_cell(book, row, 15, expected);
}

static void sample(const unsigned char *bytes, size_t size, bool grouped, int repeats) {
  WorkbookHost host = {0};
  clock_t start = clock();
  Workbook *book = workbook_open(&host, bytes, size, NULL);
  assert(book);
  int grand = grouped ? 60 : 100 * repeats;
  expect(book, 0, grand);
  clock_t opened = clock();
  size_t length;
  unsigned char *saved = workbook_save(book, WORKBOOK_ODS, &length);
  clock_t written = clock();
  assert(saved && length);
  workbook_free(book);
  clock_t before = clock();
  book = workbook_open(&host, saved, length, NULL);
  assert(book);
  expect(book, grouped ? 5 : 4, 20 * repeats);
  expect(book, grouped ? 6 : 13, grouped ? 60 : 1000);
  clock_t after = clock();
  const int edits = 100;
  for (int i = 0; i < edits; i++) {
    bool changed = workbook_set_cell(book, 0, grouped ? 4 : 1, grouped ? 1 : 2,
                                     i % 2 ? "20" : "21", 2);
    assert(changed);
    expect(book, grouped ? 5 : 4, i % 2 ? 20 : 21);
  }
  clock_t edited = clock();
  const int changes = repeats == 1 ? 100 : 10;
  for (int i = 0; i < changes; i++) {
    bool changed =
        workbook_set_cell(book, 0, 2, grouped ? 7 : 19, i % 2 ? "20" : "21", 2);
    assert(changed);
    int delta = i % 2 ? 0 : 1;
    expect(book, grouped ? 5 : 4, 20 * repeats + delta);
    expect(book, 0, grand + delta);
  }
  clock_t end = clock();
  double us = 1000000.0 / CLOCKS_PER_SEC;
  printf("%.3f %.3f %.3f %.3f %.3f %zu\n", (opened - start) * us,
         (written - opened) * us, (after - before) * us, (edited - after) * us / edits,
         (end - edited) * us / changes, length);
  workbook_free(book);
  free(saved);
}

static void categories(const unsigned char *bytes, size_t size, int count,
                       int repeats) {
  WorkbookHost host = {0};
  Workbook *book = workbook_open(&host, bytes, size, NULL);
  assert(book);
  int edits = count < 16 ? 30 : 6;
  for (int i = 0; i < edits; i++) {
    clock_t start = clock();
    assert(workbook_set_cell(book, 0, count, 4, i % 2 ? "1" : "2", 1));
    clock_t end = clock();
    int changed = (count - 1) * 13 % count;
    for (int j = 0; j <= count; j++) {
      int value = j == count ? repeats * count : repeats;
      value += !(i % 2) && (j == changed || j == count);
      expect_cell(book, j + 1, 1, value);
    }
    printf("%.3f\n", (end - start) * 1000000.0 / CLOCKS_PER_SEC);
  }
  WorkbookStep *before = workbook_snapshot(book);
  assert(before);
  assert(workbook_set_cell(book, 0, 1, 3, "New", 3));
  expect_cell(book, 1, 1, repeats - 1);
  expect_cell(book, count + 1, 1, 1);
  expect_cell(book, count + 2, 1, count * repeats);
  assert(workbook_set_cell(book, 0, 2, 3, "NEW", 3));
  expect_cell(book, count + 1, 1, 2);
  expect_cell(book, count + 2, 1, count * repeats);
  assert(workbook_restore(book, before));
  workbook_step_free(book, before);
  expect_cell(book, 1, 1, repeats);
  expect_cell(book, count + 1, 1, count * repeats);
  workbook_free(book);
}

static void nested(const unsigned char *bytes, size_t size, int groups, int width) {
  WorkbookHost host = {0};
  Workbook *book = workbook_open(&host, bytes, size, NULL);
  assert(book);
  int count = groups * width, repeats = 8192 / count;
  int changed = (count - 1) * 13 % count;
  int edits = count < 128 ? 40 : 10;
  for (int i = 0; i < edits; i++) {
    clock_t start = clock();
    assert(workbook_set_cell(book, 0, count, 5, i % 2 ? "1" : "2", 1));
    clock_t end = clock();
    int row = 1, delta = !(i % 2);
    for (int g = 0; g < groups; g++) {
      for (int k = 0; k < width; k++, row++) {
        expect_cell(book, row, 1, repeats + (g * width + k == changed ? delta : 0));
        expect_cell(book, row, 2, repeats);
      }
      expect_cell(book, row, 1, width * repeats + (g == changed / width ? delta : 0));
      expect_cell(book, row++, 2, width * repeats);
    }
    expect_cell(book, row, 1, count * repeats + delta);
    expect_cell(book, row, 2, count * repeats);
    printf("%.3f\n", (end - start) * 1000000.0 / CLOCKS_PER_SEC);
  }
  /* A new child must move its parent subtotal and the grand total together. */
  WorkbookStep *before = workbook_snapshot(book);
  assert(before);
  assert(workbook_set_cell(book, 0, 1, 4, "New", 3));
  expect_cell(book, 1, 1, repeats - 1);
  expect_cell(book, width + 1, 1, 1);
  expect_cell(book, width + 2, 1, width * repeats);
  expect_cell(book, count + groups + 2, 2, count * repeats);
  assert(workbook_restore(book, before));
  workbook_step_free(book, before);
  expect_cell(book, 1, 1, repeats);
  expect_cell(book, width + 1, 2, width * repeats);
  expect_cell(book, count + groups + 1, 1, count * repeats);
  workbook_free(book);
}

int main(int argc, char **argv) {
  assert(argc == 5);
  FILE *input = fopen(argv[1], "rb");
  assert(input);
  fseek(input, 0, SEEK_END);
  long size = ftell(input);
  assert(size > 0);
  rewind(input);
  unsigned char *bytes = malloc((size_t)size);
  assert(bytes);
  size_t read = fread(bytes, 1, (size_t)size, input);
  fclose(input);
  assert(read == (size_t)size);
  if (!strcmp(argv[2], "nested")) {
    nested(bytes, read, atoi(argv[3]), atoi(argv[4]));
  } else if (!strcmp(argv[2], "categories")) {
    categories(bytes, read, atoi(argv[3]), atoi(argv[4]));
  } else {
    for (int i = 0; i < atoi(argv[3]); i++) {
      sample(bytes, read, atoi(argv[2]), atoi(argv[4]));
    }
  }
  free(bytes);
  return 0;
}
