#include "../store.h"
#include <assert.h>
#include <stdio.h>

static void check(Workbook *book, bool totals, int end) {
  assert(book);
  const WorkbookLook *direct = workbook_look(book, 0, 0, 1);
  assert(direct->fill == 0xaa11bbff && direct->borders[WORKBOOK_BOTTOM].style == 5);
  const WorkbookLook *header = workbook_look(book, 0, 0, 0);
  assert(header->bold && header->fill == 0x113355ff);
  assert(header->borders[WORKBOOK_BOTTOM].style == 6);
  assert(header->borders[WORKBOOK_BOTTOM].color == 0x227799ff);
  assert(header->borders[WORKBOOK_LEFT].style == 1);
  const WorkbookLook *last = workbook_look(book, 0, 0, end);
  assert(last->italic && last->bold && last->fill == 0x993344ff);
  assert(last->borders[WORKBOOK_RIGHT].style == 5);
  assert(workbook_look(book, 0, 1, 0)->fill == 0x559955ff);
  const WorkbookLook *body = workbook_look(book, 0, 2, 2);
  assert(body->strike && body->fill == 0xccddffff && body->ink == 0x112233ff);
  assert(body->borders[WORKBOOK_BOTTOM].style == 7);
  assert(body->borders[WORKBOOK_RIGHT].style == 0);
  assert(workbook_look(book, 0, 1, 0)->borders[WORKBOOK_BOTTOM].style == 6);
  if (totals) {
    assert(workbook_look(book, 0, 3, 0)->bold);
    assert(workbook_look(book, 0, 3, 1)->borders[WORKBOOK_TOP].style == 2);
  } else {
    assert(workbook_look(book, 0, 3, 1)->fill == 0xffddccff);
  }
}

int main(int argc, char **argv) {
  assert(argc == 3);
  FILE *f = fopen(argv[1], "rb");
  unsigned char bytes[16384];
  assert(f);
  size_t n = fread(bytes, 1, sizeof bytes, f);
  assert(feof(f));
  fclose(f);
  const char *problem = NULL;
  bool totals = atoi(argv[2]);
  Workbook *book = workbook_open(NULL, bytes, n, &problem);
  check(book, totals, 3);
  assert(workbook_set_cell(book, 0, 0, 4, "New", 3));
  check(book, totals, 4);
  assert(workbook_look(book, 0, 0, 3)->fill == 0x113355ff);
  assert(workbook_look(book, 0, 0, 3)->borders[WORKBOOK_RIGHT].style == 4);
  for (int format = WORKBOOK_GNUMERIC; format <= WORKBOOK_ODS; format++) {
    unsigned char *saved = workbook_save(book, format, &n);
    if (format == WORKBOOK_GNUMERIC) {
      assert(!saved && !n);
      continue;
    }
    assert(saved);
    Workbook *copy = workbook_open(NULL, saved, n, &problem);
    free(saved);
    check(copy, totals, 4);
    assert(workbook_look(copy, 0, 3, 1)->borders[WORKBOOK_BOTTOM].style == 3);
    if (!totals) {
      assert(workbook_set_cell(copy, 0, 4, 1, "6", 1));
      assert(workbook_look(copy, 0, 3, 1)->borders[WORKBOOK_BOTTOM].style == 7);
      assert(workbook_look(copy, 0, 4, 1)->borders[WORKBOOK_BOTTOM].style == 3);
      assert(workbook_look(copy, 0, 4, 1)->fill == 0xccddffff);
    }
    workbook_free(copy);
  }
  workbook_free(book);
  puts("Custom table style, direct formatting, borders and growth passed");
}
