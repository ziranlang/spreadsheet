#include "../store.h"
#include <stdio.h>
#include <assert.h>

static double january(void *state) {
  (void)state;
  return 45292.5;
}

static void check(Workbook *book, const char *edit, const char *original) {
  assert(book && !book->xlsx_omissions);
  assert(!workbook_hidden(book, 0, true, 1));
  assert(workbook_set_cell(book, 0, 1, 0, edit, strlen(edit)));
  assert(workbook_hidden(book, 0, true, 1));
  assert(workbook_set_cell(book, 0, 1, 0, original, strlen(original)));
  assert(!workbook_hidden(book, 0, true, 1));
}

int main(int argc, char **argv) {
  assert(argc == 4);
  FILE *f = fopen(argv[1], "rb");
  assert(f);
  unsigned char bytes[16384];
  size_t n = fread(bytes, 1, sizeof bytes, f);
  assert(feof(f));
  fclose(f);
  WorkbookHost host = {.now = january};
  const char *problem = NULL;
  Workbook *book = workbook_open(&host, bytes, n, &problem);
  check(book, argv[2], argv[3]);
  for (int format = WORKBOOK_GNUMERIC; format <= WORKBOOK_ODS; format++) {
    unsigned char *saved = workbook_save(book, format, &n);
    if (format == WORKBOOK_GNUMERIC) {
      assert(!saved && !n);
      continue;
    }
    assert(saved);
    Workbook *copy = workbook_open(&host, saved, n, &problem);
    free(saved);
    check(copy, argv[2], argv[3]);
    workbook_free(copy);
  }
  workbook_free(book);
  return 0;
}
