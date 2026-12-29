#include "phases.h"

/* Independently construct a fresh book or verify a loaded one. */
static void orders(Workbook *book, int rows, bool create) {
  assert(book && workbook_sheet_count(book) == 1);
  if (create) {
    assert(workbook_rename_sheet(book, 0, "Orders"));
  }
  assert(!strcmp(workbook_sheet_name(book, 0), "Orders"));
  for (int i = 0; i < rows; i++) {
    char order[32], product[64];
    snprintf(order, sizeof order, "Order-%06d", i);
    snprintf(product, sizeof product, "Café & tea <%d>", i % 73);
    const char *fields[] = {order, product, i % 2 ? "South" : "North",
                            i % 3 ? " Awaiting delivery " : "Stock\nchecked",
                            "Standard delivery within five business days"};
    for (int j = 0; j < 5; j++) {
      size_t n = strlen(fields[j]);
      if (create) {
        assert(workbook_set_cell(book, 0, i, j, fields[j], n));
      } else {
        FormulaValue value = workbook_value(book, 0, i, j);
        assert(value.kind == FORMULA_TEXT && value.length == n &&
               !memcmp(value.as.text, fields[j], n));
      }
    }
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
  Workbook *fresh = workbook_create(NULL);
  orders(fresh, rows, true);
  for (int i = 0; i < 8; i++) {
    reading = parsing = adding = 0;
    clock_t begin = clock();
    Workbook *book = workbook_open(NULL, bytes, length, NULL);
    clock_t opened = clock();
    orders(book, rows, false);
    workbook_free(book);
    size_t n;
    clock_t start = clock();
    unsigned char *saved = workbook_save(fresh, WORKBOOK_XLSX, &n);
    clock_t end = clock();
    assert(saved && n && parsing > reading && reading && adding);
    if (!i) {
      first = saved;
      size = n;
      Workbook *again = workbook_open(NULL, saved, n, NULL);
      orders(again, rows, false);
      workbook_free(again);
    } else {
      assert(n == size && !memcmp(first, saved, n));
      free(saved);
      printf("%.3f %.3f %.3f %.3f %.3f %.3f\n", micros(opened - begin), micros(reading),
             micros(parsing - reading), micros(end - start), micros(adding),
             micros(end - start - adding));
    }
  }
  FILE *out = fopen(argv[2], "wb");
  assert(out && fwrite(first, 1, size, out) == size && !fclose(out));
  workbook_free(fresh);
  free(bytes);
  free(first);
  return 0;
}
