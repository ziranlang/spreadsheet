#include "phases.h"

static void check(Workbook *book, bool edited, int rows) {
  assert(book && workbook_sheet_count(book) == 2);
  for (int i = 1; i <= rows; i++) {
    char name[64];
    snprintf(name, sizeof name, "Item %d & café", i);
    const char *words = edited && i == 200 ? " updated " : name;
    FormulaValue text = workbook_value(book, 0, i, 0);
    assert(text.kind == FORMULA_TEXT && text.length == strlen(words) &&
           !memcmp(text.as.text, words, text.length));
    FormulaValue total = workbook_value(book, 0, i, 3);
    assert(total.kind == FORMULA_NUMBER && total.as.number == i * (i + 0.25));
    FormulaValue flag = workbook_value(book, 0, i, 4);
    assert(flag.kind == FORMULA_LOGICAL && flag.as.logical == (i % 2 != 0));
  }
}

int main(int argc, char **argv) {
  assert(argc == 4);
  int rows = atoi(argv[3]);
  FILE *input = fopen(argv[1], "rb");
  unsigned char *bytes = malloc(1048576), *first = NULL;
  assert(input && bytes);
  size_t length = fread(bytes, 1, 1048576, input), size = 0;
  assert(feof(input) && !fclose(input));
  for (int i = 0; i < 12; i++) {
    clock_t begin = clock();
    reading = parsing = 0;
    Workbook *book = workbook_open(NULL, bytes, length, NULL);
    clock_t opened = clock();
    clock_t inflate = reading, parse = parsing - reading;
    check(book, false, rows);
    assert(workbook_set_cell(book, 0, 200, 0, " updated ", 9));
    size_t n;
    reading = adding = 0;
    clock_t start = clock();
    unsigned char *saved = workbook_save(book, WORKBOOK_XLSX, &n);
    clock_t end = clock();
    clock_t extract = reading, compress = adding;
    assert(inflate && parse && extract && compress);
    assert(saved && n);
    workbook_free(book);
    Workbook *again = workbook_open(NULL, saved, n, NULL);
    check(again, true, rows);
    workbook_free(again);
    if (!i) {
      first = saved;
      size = n;
    } else {
      assert(n == size && !memcmp(saved, first, n));
      free(saved);
      printf("%.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f\n", micros(opened - begin),
             micros(inflate), micros(parse), micros(opened - begin - inflate - parse),
             micros(end - start), micros(extract),
             micros(end - start - extract - compress), micros(compress));
    }
  }
  FILE *out = fopen(argv[2], "wb");
  assert(out && fwrite(first, 1, size, out) == size && !fclose(out));
  free(first);
  free(bytes);
  return 0;
}
