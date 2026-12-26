/* Time the C99 engine only, excluding file I/O and process startup. */
#include "../../workbook.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static void expect(Workbook *book, int row, int expected) {
  FormulaValue result = workbook_value(book, 0, row, 15);
  assert(result.kind == FORMULA_NUMBER && result.as.number == expected);
}

static void sample(const unsigned char *bytes, size_t size, WorkbookFormat format,
                   bool grouped, int repeats) {
  WorkbookHost host = {0};
  clock_t start = clock();
  Workbook *book = workbook_open(&host, bytes, size, NULL);
  assert(book);
  int grand = grouped ? 60 : 100 * repeats;
  expect(book, 0, grand);
  clock_t opened = clock();
  size_t length;
  unsigned char *saved = workbook_save(book, format, &length);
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

int main(int argc, char **argv) {
  assert(argc == 6);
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
  for (int i = 0; i < atoi(argv[4]); i++) {
    sample(bytes, read, atoi(argv[2]) ? WORKBOOK_ODS : WORKBOOK_GNUMERIC, atoi(argv[3]),
           atoi(argv[5]));
  }
  free(bytes);
  return 0;
}
