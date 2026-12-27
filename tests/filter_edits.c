#include "../store.h"
#include <assert.h>
#include <stdio.h>

static bool hidden(Workbook *book, int r) {
  return workbook_hidden(book, 0, true, r);
}

static void check(Workbook *book, int mode) {
  assert(book && !book->xlsx_omissions);
  assert(!hidden(book, 1) && !hidden(book, 2) && hidden(book, 3) && hidden(book, 4));
  WorkbookStep *step = workbook_snapshot(book);
  assert(step);
  const char *bad = mode == 3 ? "xyz" : "99";
  assert(workbook_set_cell(book, 0, 1, 0, bad, strlen(bad)));
  assert(hidden(book, 1) && !hidden(book, 2));
  assert(hidden(book, 3) == (mode != 2));
  WorkbookArea from = {2, 0, 2, 0};
  WorkbookClip *clip = workbook_copy(book, 0, &from);
  assert(clip && workbook_paste(book, 0, 4, 0, clip));
  workbook_clip_free(clip);
  assert(!hidden(book, 4));
  if (mode == 2) {
    assert(hidden(book, 3));
  }
  if (!mode) {
    assert(workbook_set_cell(book, 0, 1, 0, "", 0));
    assert(!hidden(book, 1));
  }
  assert(workbook_restore(book, step));
  workbook_step_free(book, step);
  assert(!hidden(book, 1) && hidden(book, 3) && hidden(book, 4));
  assert(workbook_hide(book, 0, true, 1, 1, true));
  const char *good = mode == 3 ? "réel" : "20";
  assert(workbook_set_cell(book, 0, 1, 0, good, strlen(good)));
  assert(hidden(book, 1));
  assert(workbook_hide(book, 0, true, 1, 1, false));
}

int main(int argc, char **argv) {
  assert(argc == 3);
  FILE *f = fopen(argv[1], "rb");
  assert(f);
  unsigned char bytes[16384];
  size_t n = fread(bytes, 1, sizeof bytes, f);
  assert(feof(f));
  fclose(f);
  const char *problem = NULL;
  Workbook *book = workbook_open(NULL, bytes, n, &problem);
  int mode = atoi(argv[2]);
  check(book, mode);
  for (int format = WORKBOOK_GNUMERIC; format <= WORKBOOK_ODS; format++) {
    unsigned char *saved = workbook_save(book, format, &n);
    if (format == WORKBOOK_GNUMERIC && mode == 0) {
      assert(!saved && !n);
      continue;
    }
    assert(saved);
    Workbook *copy = workbook_open(NULL, saved, n, &problem);
    free(saved);
    check(copy, mode);
    workbook_free(copy);
  }
  workbook_free(book);
  return 0;
}
