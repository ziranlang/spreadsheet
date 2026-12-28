#include "../files.h"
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
  assert(workbook_look(book, 1, 0, 1)->borders[WORKBOOK_BOTTOM].style == 2);
  assert(workbook_look(book, 1, 3, 1)->borders[WORKBOOK_TOP].color == 0x4f81bdff);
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
  assert(argc == 2 || argc == 3);
  FILE *f = fopen(argv[1], "rb");
  assert(f);
  unsigned char bytes[16384];
  size_t n = fread(bytes, 1, sizeof bytes, f);
  assert(feof(f));
  fclose(f);
  const char *problem = NULL;
  Workbook *book = workbook_open(NULL, bytes, n, &problem);
  if (argc == 3 && !strcmp(argv[2], "light11")) {
    /* Excel reference: https://xlsxwriter.readthedocs.io/_images/tables11.png */
    assert(book);
    const WorkbookLook *head = workbook_look(book, 1, 0, 1);
    const WorkbookLook *band = workbook_look(book, 1, 1, 1);
    const WorkbookLook *total = workbook_look(book, 1, 3, 1);
    assert(head->fill == 0x9bbb59ff && head->ink == 0xffffffff);
    assert(!band->has_fill && !band->borders[WORKBOOK_LEFT].style);
    assert(band->borders[WORKBOOK_TOP].style == 1);
    assert(band->borders[WORKBOOK_TOP].color == head->fill);
    assert(workbook_look(book, 1, 2, 0)->borders[WORKBOOK_LEFT].style == 1);
    assert(total->borders[WORKBOOK_TOP].style == 6);
    assert(total->borders[WORKBOOK_BOTTOM].style == 1);
    workbook_free(book);
    return 0;
  }
  if (argc == 3 && !strcmp(argv[2], "medium9")) {
    /* Excel reference: https://xlsxwriter.readthedocs.io/_images/tables12.png */
    assert(book);
    const WorkbookLook *head = workbook_look(book, 1, 0, 1);
    const WorkbookLook *band = workbook_look(book, 1, 1, 1);
    const WorkbookLook *total = workbook_look(book, 1, 3, 1);
    assert(head->fill == 0x4f81bdff && head->ink == 0xffffffff);
    assert(head->borders[WORKBOOK_BOTTOM].style == 5);
    assert(head->borders[WORKBOOK_BOTTOM].color == 0xffffffff);
    assert(band->fill == 0xb8cce4ff && band->borders[WORKBOOK_RIGHT].style == 1);
    assert(band->borders[WORKBOOK_RIGHT].color == 0xffffffff);
    assert(workbook_look(book, 1, 2, 1)->fill == 0xdce6f1ff);
    assert(workbook_look(book, 1, 1, 0)->fill == head->fill);
    assert(!workbook_look(book, 1, 1, 0)->borders[WORKBOOK_LEFT].style);
    assert(total->fill == head->fill && total->borders[WORKBOOK_TOP].style == 5);
    workbook_free(book);
    return 0;
  }
  if (argc == 3 && !strcmp(argv[2], "metadata")) {
    /* The edited ODS has a stale selector beside the native formula. */
    assert(book && !workbook_look(book, 1, 0, 0)->has_fill);
    assert(workbook_set_cell(book, 1, 5, 1, "6", 1));
    expect(book, 0, "32");
    expect(book, 3, "38");
    XmlText check = {0};
    put_tables(&check, book, book->sheets[1]);
    assert(check.text && strstr(check.text, "PrivateStyleNameX"));
    xml_free(&check);
    workbook_free(book);
    return 0;
  }
  if (argc == 3) {
    expect(book, 0, "24");
    WorkbookStep *step = workbook_snapshot(book);
    assert(workbook_set_cell(book, 1, 4, 1, "8", 1));
    assert(workbook_hidden(book, 1, true, 4));
    expect(book, 0, "32");
    expect(book, 2, "24");
    expect(book, 3, "32");
    expect(book, 6, "232");
    assert(workbook_set_cell(book, 1, 4, 0, "3", 1));
    assert(!workbook_hidden(book, 1, true, 4));
    assert(workbook_set_cell(book, 1, 4, 2, "=[@Units]*[@Price]", 18));
    expect(book, 8, "86");
    assert(workbook_set_cell(book, 1, 0, 4, "Bonus", 5));
    assert(workbook_set_cell(book, 1, 1, 4, "9", 1));
    const char *formula = "=SUM(Sales[Bonus])";
    assert(workbook_set_cell(book, 0, 0, 9, formula, strlen(formula)));
    expect(book, 9, "9");
    expect(book, 4, "146");
    for (int format = WORKBOOK_GNUMERIC; format <= WORKBOOK_ODS; format++) {
      unsigned char *saved = workbook_save(book, format, &n);
      if (format == WORKBOOK_GNUMERIC) {
        assert(!saved && !n);
        continue;
      }
      assert(saved);
      FILE *out = fopen(argv[2], "wb");
      assert(out && fwrite(saved, 1, n, out) == n && !fclose(out));
      Workbook *copy = workbook_open(NULL, saved, n, &problem);
      free(saved);
      assert(copy);
      assert(workbook_look(copy, 1, 0, 4)->fill == 0x4f81bdff);
      assert(workbook_look(copy, 1, 1, 0)->bold);
      assert(!workbook_look(copy, 1, 2, 1)->has_fill);
      assert(workbook_set_cell(copy, 1, 5, 1, "6", 1));
      expect(copy, 0, "38");
      expect(copy, 2, "24");
      expect(copy, 3, "38");
      assert(workbook_hidden(copy, 1, true, 5));
      assert(workbook_look(copy, 1, 5, 1)->has_fill);
      assert(workbook_set_cell(copy, 1, 5, 4, "1", 1));
      expect(copy, 9, "10");
      workbook_free(copy);
    }
    assert(workbook_restore(book, step));
    workbook_step_free(book, step);
    expect(book, 0, "24");
    assert(workbook_set_cell(book, 1, 5, 1, "4", 1));
    expect(book, 0, "24");
    WorkbookArea source = {1, 0, 2, 1};
    WorkbookClip *clip = workbook_copy(book, 1, &source);
    assert(clip && workbook_paste(book, 1, 4, 0, clip));
    workbook_clip_free(clip);
    expect(book, 0, "36");
    expect(book, 2, "24");
    assert(workbook_set_cell(book, 1, 6, 2, "=[@Units]+1", 11));
    expect(book, 8, "63");
    workbook_free(book);
    puts("Table growth, fixed ranges, names, current row and undo passed");
    return 0;
  }
  check(book);
  for (int format = WORKBOOK_GNUMERIC; format <= WORKBOOK_ODS; format++) {
    unsigned char *saved = workbook_save(book, format, &n);
    if (format == WORKBOOK_GNUMERIC) {
      assert(!saved && !n);
      continue;
    }
    assert(saved);
    Workbook *copy = workbook_open(NULL, saved, n, &problem);
    free(saved);
    check(copy);
    workbook_free(copy);
  }
  workbook_free(book);
  puts("Structured references, table filter, edits and ODS saves and Gnumeric refusal passed");
  return 0;
}
