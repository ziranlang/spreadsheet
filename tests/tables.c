#include "../store.h"
#include <assert.h>
#include <stdio.h>

static void expect(Workbook *book, int col, const char *expected) {
  size_t n;
  const char *value = workbook_cell_display(book, 0, 0, col, &n);
  if (strcmp(value, expected)) {
    fprintf(stderr, "%c1: got %s expected %s\n", 'A' + col, value, expected);
    abort();
  }
}

static void check(Workbook *book) {
  assert(book);
  const char *expected[] = {"12",  "17",  "12",           "12", "51",
                            "100", "224", "Sales[Price]", "31", "3"};
  for (int i = 0; i < 10; i++) {
    expect(book, i, expected[i]);
  }
  WorkbookStep *step = workbook_snapshot(book);
  assert(step);
  assert(workbook_set_cell(book, 0, 1, 0, "2", 1));
  assert(!workbook_hidden(book, 0, true, 1));
  assert(workbook_set_cell(book, 0, 0, 10, "7", 1));
  assert(workbook_hidden(book, 1, true, 1));
  assert(workbook_set_cell(book, 1, 1, 1, "25", 2));
  assert(workbook_set_cell(book, 0, 0, 10, "2", 1));
  assert(workbook_hidden(book, 1, true, 1));
  assert(workbook_set_cell(book, 1, 1, 1, "9", 1));
  assert(!workbook_hidden(book, 1, true, 1));
  expect(book, 0, "16");
  expect(book, 3, "16");
  expect(book, 8, "39");
  assert(workbook_set_cell(book, 1, 1, 0, "4", 1));
  assert(workbook_hidden(book, 1, true, 1));
  assert(workbook_restore(book, step));
  workbook_step_free(book, step);
  assert(!workbook_hidden(book, 1, true, 1));
  expect(book, 8, "31");
}

int main(int argc, char **argv) {
  assert(argc == 2);
  FILE *f = fopen(argv[1], "rb");
  assert(f);
  unsigned char bytes[16384];
  size_t n = fread(bytes, 1, sizeof bytes, f);
  assert(feof(f));
  fclose(f);
  const char *problem = NULL;
  Workbook *book = workbook_open(NULL, bytes, n, &problem);
  check(book);
  for (int format = WORKBOOK_GNUMERIC; format <= WORKBOOK_ODS; format++) {
    unsigned char *saved = workbook_save(book, format, &n);
    assert(saved);
    Workbook *copy = workbook_open(NULL, saved, n, &problem);
    free(saved);
    check(copy);
    workbook_free(copy);
  }
  workbook_free(book);
  puts("Structured references, table filter, edits and both save formats passed");
  return 0;
}
