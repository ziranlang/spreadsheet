#include "../workbook.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
  assert(argc == 5);
  FILE *f = fopen(argv[1], "rb");
  unsigned char bytes[65536];
  assert(f);
  size_t length = fread(bytes, 1, sizeof bytes, f);
  assert(feof(f));
  fclose(f);
  Workbook *book = workbook_open(NULL, bytes, length, NULL);
  for (int round = 0; round < 3; round++) {
    assert(book && workbook_object_count(book, 0) == 1);
    WorkbookChart *chart = workbook_chart(book, workbook_object(book, 0, 0));
    assert(chart && chart->count == 1);
    const WorkbookPlot *plot = chart->plots;
    assert((int)plot->kind == CHART_STOCK + atoi(argv[2]));
    assert(plot->count == atoi(argv[3]) && plot->filled == atoi(argv[4]));
    for (int i = 0; i < plot->count; i++) assert(plot->series[i].values);
    workbook_chart_free(chart);
    if (round == 2) break;
    unsigned char *saved = workbook_save(book, round ? WORKBOOK_ODS : WORKBOOK_GNUMERIC, &length);
    if (!round) {
      assert(!saved && !length);
      continue;
    }
    assert(saved && length);
    workbook_free(book);
    book = workbook_open(NULL, saved, length, NULL);
    free(saved);
  }
  workbook_free(book);
}
