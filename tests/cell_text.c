#include "../workbook.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
  assert(argc == 5);
  unsigned char source[65536];
  FILE *file = fopen(argv[1], "rb");
  assert(file);
  size_t n = fread(source, 1, sizeof source, file);
  assert(feof(file) && !fclose(file));
  Workbook *book = workbook_open(NULL, source, n, NULL);
  assert(book);
  FormulaValue value = workbook_value(book, 0, 0, 0);
  assert(value.kind == FORMULA_TEXT && value.length == strlen(argv[3]) &&
         !memcmp(value.as.text, argv[3], value.length));
  assert(workbook_set_cell(book, 0, 0, 1, argv[4], strlen(argv[4])));
  WorkbookFormat format = strstr(argv[1], ".xlsx") ? WORKBOOK_XLSX : WORKBOOK_ODS;
  unsigned char *bytes = workbook_save(book, format, &n);
  assert(bytes && n);
  Workbook *again = workbook_open(NULL, bytes, n, NULL);
  assert(again);
  for (int col = 0; col < 2; col++) {
    FormulaValue actual = workbook_value(again, 0, 0, col);
    assert(actual.kind == FORMULA_TEXT && actual.length == strlen(argv[3 + col]) &&
           !memcmp(actual.as.text, argv[3 + col], actual.length));
  }
  if (format == WORKBOOK_XLSX) {
    size_t length;
    unsigned char *roundtrip = workbook_save(again, format, &length);
    assert(roundtrip && length == n && !memcmp(roundtrip, bytes, n));
    free(roundtrip);
  }
  workbook_free(again);
  file = fopen(argv[2], "wb");
  assert(file && fwrite(bytes, 1, n, file) == n && !fclose(file));
  free(bytes);
  workbook_free(book);
  return 0;
}
