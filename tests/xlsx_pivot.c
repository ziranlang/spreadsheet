#include "../workbook.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
  assert(argc == 5);
  FILE *file = fopen(argv[1], "rb");
  unsigned char *bytes = malloc(65536);
  assert(file && bytes);
  size_t n = fread(bytes, 1, 65536, file);
  assert(feof(file) && !fclose(file));
  Workbook *book = workbook_open(NULL, bytes, n, NULL);
  free(bytes);
  assert(book);
  int source = workbook_sheet_count(book) - 1;
  const char *mode = argv[3];
  int expected = atoi(argv[4]);
  if (!strcmp(mode, "read")) {
    FormulaValue total = workbook_value(book, 0, 0, 15);
    assert(total.kind == FORMULA_NUMBER && total.as.number == expected);
    assert(workbook_value(book, source, 1, 19).as.number == expected - 90);
  } else {
    if (expected) {
      assert(workbook_set_cell(book, source, 1, 19, argv[4], strlen(argv[4])));
    }
    if (!strcmp(mode, "swap")) {
      assert(workbook_set_cell(book, source, 1, 17, "South", 5));
      assert(workbook_set_cell(book, source, 3, 17, "North", 5));
    }
    if (!strcmp(mode, "result")) {
      assert(workbook_set_cell(book, 0, 3, 3, "1", 1));
    }
    if (!strcmp(mode, "label")) {
      assert(workbook_set_cell(book, 0, 1, 0, "Other", 5));
    }
    if (!strcmp(mode, "formula")) {
      assert(workbook_set_cell(book, source, 1, 19, "=4+5", 4));
    }
    if (!strcmp(mode, "grow")) {
      assert(workbook_set_cell(book, source, 1, 17, "West", 4));
    }
    WorkbookFormat format = !strcmp(mode, "gnumeric") ? WORKBOOK_GNUMERIC
                            : !strcmp(mode, "ods")    ? WORKBOOK_ODS
                                                      : WORKBOOK_XLSX;
    bytes = workbook_save(book, format, &n);
    if (format != WORKBOOK_XLSX || !strcmp(mode, "save") || !strcmp(mode, "swap")) {
      assert(bytes && n);
      file = fopen(argv[2], "wb");
      assert(file && fwrite(bytes, 1, n, file) == n && !fclose(file));
      free(bytes);
    } else {
      assert(!bytes && !n);
    }
  }
  workbook_free(book);
  return 0;
}
