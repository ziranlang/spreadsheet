#include "../store.h"
#include <assert.h>
#include <stdio.h>

static void thresholds_at(Workbook *book, int row, uint32_t fill, double end,
                          int icon) {
  WorkbookVisual v = workbook_visual(book, 0, row, 0);
  assert(v.fill == fill && v.bar_color == 0x012345ff && fabs(v.bar_end - end) < 1e-9);
  assert(!v.hide_value && v.icon_set && v.icon == icon);
}

static void check(Workbook *book, int input) {
  assert(book && !book->xlsx_omissions);
  WorkbookVisual a = workbook_visual(book, 0, 0, 0), b = workbook_visual(book, 0, 1, 0),
                 c = workbook_visual(book, 0, 2, 0), d = workbook_visual(book, 0, 4, 0);
  assert(a.fill == 0xff0000ff && d.fill == 0x0000ffff && c.fill == 0x00aa55ff);
  thresholds_at(book, 3, 0x00ff00ff, .5, 1);
  assert(a.bar_color == 0x012345ff && a.hide_value &&
         fabs(a.bar_start - 1.0 / 3) < 1e-9 && a.bar_end == 0 && d.bar_end == 1);
  assert(!strcmp(c.icon_set, "3Flags") && a.icon == 2 && b.icon == 2 && c.icon == 1 &&
         d.icon == 0);
  WorkbookStep *step = workbook_snapshot(book);
  assert(workbook_set_cell(book, 0, 0, input, "=1/0", 4));
  WorkbookVisual error = workbook_visual(book, 0, 3, 0);
  assert(!error.fill && !error.bar_color && !error.icon_set);
  assert(workbook_set_cell(book, 0, 0, input, "250", 3));
  thresholds_at(book, 3, 0x0000ffff, 1, 1);
  assert(workbook_set_cell(book, 0, 4, 0, "10", 2));
  assert(workbook_visual(book, 0, 2, 0).icon == 0);
  assert(workbook_insert(book, 0, true, 0, 1));
  thresholds_at(book, 4, 0x0000ffff, 1, 1);
  assert(!workbook_visual(book, 0, 0, 0).fill &&
         workbook_visual(book, 0, 1, 0).fill == a.fill);
  assert(workbook_restore(book, step));
  workbook_step_free(book, step);
  thresholds_at(book, 3, 0x00ff00ff, .5, 1);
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
  check(book, 1);
  WorkbookStep *step = workbook_snapshot(book);
  assert(workbook_duplicate_sheet(book, 0, "Other"));
  assert(workbook_insert(book, 0, true, 0, 1));
  assert(workbook_set_cell(book, 0, 1, 1, "1000", 4));
  assert(workbook_visual(book, 1, 3, 0).bar_end == .25);
  assert(workbook_restore(book, step));
  workbook_step_free(book, step);
  assert(workbook_insert(book, 0, false, 1, 1));
  assert(workbook_set_cell(book, 0, 0, 2, "1000", 4));
  thresholds_at(book, 3, 0x808000ff, .25, 0);
  for (int format = WORKBOOK_GNUMERIC; format <= WORKBOOK_ODS; format++) {
    unsigned char *saved = workbook_save(book, format, &n);
    if (format == WORKBOOK_GNUMERIC) {
      assert(!saved && !n);
      continue;
    }
    assert(saved);
    Workbook *copy = workbook_open(NULL, saved, n, &problem);
    free(saved);
    assert(copy);
    thresholds_at(copy, 3, 0x808000ff, .25, 0);
    assert(workbook_set_cell(copy, 0, 0, 2, "500", 3));
    check(copy, 2);
    workbook_free(copy);
  }
  workbook_free(book);
  puts("Conditional overlays passed in XLSX, ODS and Gnumeric refusal");
  return 0;
}
