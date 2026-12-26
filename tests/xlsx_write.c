#include "../workbook.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set(Workbook *book, int sheet, int row, int col, const char *text) {
  assert(workbook_set_cell(book, sheet, row, col, text, strlen(text)));
}

static void refused(Workbook *book) {
  size_t n = 42;
  assert(!workbook_save(book, WORKBOOK_XLSX, &n) && n == 0);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  Workbook *book = workbook_create(NULL);
  assert(workbook_rename_sheet(book, 0, "A & B"));
  assert(workbook_add_sheet(book, "Übersicht"));
  assert(workbook_show_sheet(book, 1, false));
  set(book, 0, 0, 0, "3.25");
  set(book, 0, 1, 0, "4");
  set(book, 0, 0, 1, "=SUM(A1:A2)");
  set(book, 0, 0, 2, "'=1+2");
  set(book, 0, 0, 3, "TRUE");
  set(book, 0, 0, 4, "  <Ü> & 🍎\n ");
  set(book, 0, 0, 5, "_x0041_");
  set(book, 1, 1, 1, "='A & B'!B1*2");
  WorkbookArea merge = {3, 0, 3, 2};
  assert(workbook_merge(book, 0, &merge));
  for (int i = 0; i < 2; i++) {
    size_t n;
    unsigned char *bytes = workbook_save(book, WORKBOOK_XLSX, &n);
    assert(bytes && n);
    FILE *out = fopen(argv[1], "wb");
    assert(out && fwrite(bytes, 1, n, out) == n && !fclose(out));
    workbook_free(book);
    book = workbook_open(NULL, bytes, n, NULL);
    assert(book && workbook_sheet_count(book) == 2 && !workbook_sheet_visible(book, 1));
    assert(workbook_value(book, 1, 1, 1).as.number == 14.5 + i * 2);
    assert(workbook_merged(book, 0, 3, 1, &merge));
    assert(!strcmp(workbook_value(book, 0, 0, 5).as.text, "_x0041_"));
    set(book, 0, 1, 0, "5");
    /* Preserve even unknown ZIP comments by refusing replacement. */
    bytes = realloc(bytes, n + 1);
    assert(bytes);
    bytes[n - 2] = 1;
    bytes[n] = 'X';
    Workbook *foreign = workbook_open(NULL, bytes, n + 1, NULL);
    assert(foreign);
    set(foreign, 0, 0, 0, "9");
    refused(foreign);
    workbook_free(foreign);
    free(bytes);
  }
  assert(workbook_format(book, 0, &merge, 500));
  refused(book);
  workbook_free(book);
  book = workbook_create(NULL);
  set(book, 0, 0, 0, "bad\001text");
  refused(book);
  workbook_free(book);
  return 0;
}
