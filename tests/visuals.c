#include "../store.h"
#include <assert.h>
#include <stdio.h>

static void check(Workbook *book) {
  assert(book && !book->xlsx_omissions);
  WorkbookVisual a = workbook_visual(book, 0, 0, 0), b = workbook_visual(book, 0, 1, 0),
                 c = workbook_visual(book, 0, 2, 0), d = workbook_visual(book, 0, 4, 0);
  assert(a.fill == 0xff0000ff && d.fill == 0x0000ffff && c.fill == 0x00aa55ff);
  assert(!workbook_visual(book, 0, 3, 0).fill);
  assert(a.bar_color == 0x012345ff && a.hide_value &&
         fabs(a.bar_start - 1.0 / 3) < 1e-9 && a.bar_end == 0 && d.bar_end == 1);
  assert(!strcmp(c.icon_set, "3Flags") && a.icon == 2 && b.icon == 2 && c.icon == 1 &&
         d.icon == 0);
  WorkbookStep *step = workbook_snapshot(book);
  assert(workbook_set_cell(book, 0, 4, 0, "10", 2));
  assert(workbook_visual(book, 0, 2, 0).icon == 0);
  assert(workbook_insert(book, 0, true, 0, 1));
  assert(!workbook_visual(book, 0, 0, 0).fill &&
         workbook_visual(book, 0, 1, 0).fill == a.fill);
  assert(workbook_restore(book, step));
  workbook_step_free(book, step);
  assert(workbook_visual(book, 0, 2, 0).icon == 1);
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
  puts("Conditional overlays passed in XLSX, Gnumeric and ODS");
  return 0;
}
