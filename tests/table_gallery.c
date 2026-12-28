#include "../store.h"
#include <assert.h>
#include <stdio.h>

static uint32_t fill(const WorkbookLook *cell) {
  return cell->has_fill ? cell->fill >> 8 : 0xffffff;
}

static uint32_t edge(const WorkbookLook *cell, int side) {
  WorkbookBorder line = cell->borders[side];
  return line.style ? line.color >> 8 : fill(cell);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  FILE *in = fopen(argv[1], "rb");
  static unsigned char bytes[1024 * 1024];
  assert(in);
  size_t n = fread(bytes, 1, sizeof bytes, in);
  assert(feof(in));
  fclose(in);
  const char *problem = NULL;
  Workbook *book = workbook_open(NULL, bytes, n, &problem);
  assert(book);
  unsigned char *saved = workbook_save(book, WORKBOOK_ODS, &n);
  assert(saved);
  Workbook *copy = workbook_open(NULL, saved, n, &problem);
  free(saved);
  assert(copy);
  for (int i = 0; i < 60; ++i) {
    int top = 6 * i;
    const WorkbookLook *head = workbook_look(book, 0, top, 0);
    const WorkbookLook *band = workbook_look(book, 0, top + 1, 0);
    const WorkbookLook *body = workbook_look(book, 0, top + 2, 0);
    const WorkbookLook *end = workbook_look(book, 0, top + 4, 0);
    printf("%06x %06x %06x %06x %06x %06x %06x %06x\n", edge(head, WORKBOOK_TOP),
           fill(head), edge(head, WORKBOOK_BOTTOM), fill(band), fill(body),
           edge(end, WORKBOOK_BOTTOM), edge(band, WORKBOOK_LEFT),
           edge(band, WORKBOOK_RIGHT));
    for (int sheet = 0; sheet < 2; ++sheet) {
      for (int row = top; row < top + 5; ++row) {
        for (int col = 0; col < 4; ++col) {
          const WorkbookLook *a = workbook_look(book, sheet, row, col);
          const WorkbookLook *b = workbook_look(copy, sheet, row, col);
          assert(a->has_fill == b->has_fill && fill(a) == fill(b));
          assert(a->bold == b->bold && a->has_ink == b->has_ink);
          assert(!a->has_ink || a->ink == b->ink);
          for (int side = WORKBOOK_TOP; side <= WORKBOOK_RIGHT; ++side) {
            assert(a->borders[side].style == b->borders[side].style);
            assert(edge(a, side) == edge(b, side));
          }
        }
      }
    }
    const WorkbookLook *total = workbook_look(book, 1, top + 4, 1);
    int rule = i < 7 ? 1 : i < 28 ? 6 : i < 35 ? 5 : i < 42 ? 6 : i < 56 ? 2 : 6;
    assert(total->borders[WORKBOOK_TOP].style == rule);
    assert(workbook_look(book, 1, top + 1, 0)->bold);
    assert(workbook_look(book, 1, top + 1, 3)->bold);
  }
  workbook_free(copy);
  workbook_free(book);
  return 0;
}
