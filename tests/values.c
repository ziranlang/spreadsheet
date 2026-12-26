/* Calculates the cases of ziran/formula in cells and prints every result with all its
 * digits, and a sum over the files that documents are saved as. values.ts does the same
 * on ZX, so that both can be compared.
 *
 *   values <cases> [document]... */

#include "../workbook.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double noon(void *state) {
  (void)state;
  return 46379.5;
}

static double half(void *state) {
  (void)state;
  return 0.5;
}

static unsigned sum_of(const unsigned char *bytes, size_t length) {
  unsigned a = 1, b = 0;
  for (size_t at = 0; at < length; at++) {
    a = (a + bytes[at]) % 65521;
    b = (b + a) % 65521;
  }
  return b * 65536u + a;
}

static void print_value(const FormulaValue *value) {
  switch (value->kind) {
  case FORMULA_NUMBER:
    printf("%.17g\n", value->as.number);
    break;
  case FORMULA_TEXT:
    printf("\"%.*s\"\n", (int)value->length, value->as.text);
    break;
  case FORMULA_LOGICAL:
    puts(value->as.logical ? "TRUE" : "FALSE");
    break;
  case FORMULA_ERROR:
    puts(formula_error_text(value->error));
    break;
  default:
    puts("empty");
  }
}

int main(int count, char **arguments) {
  static char line[70000];
  WorkbookHost host = {NULL, noon, NULL, half, NULL};
  FILE *cases = fopen(arguments[1], "r");
  Workbook *book = NULL;
  int32_t sheet = 0;
  bool body = false;
  while (cases && fgets(line, sizeof line, cases)) {
    line[strcspn(line, "\n")] = 0;
    char *rest = strchr(line, '\t');
    if (!strncmp(line, "sheet ", 6)) {
      /* The first sheet holds the formulas. After them another document starts. */
      if (!book || body) {
        workbook_free(book);
        book = workbook_create(&host);
        body = false;
      }
      sheet = workbook_sheet_count(book);
      workbook_add_sheet(book, line + 6);
    } else if (rest && line[0] == '=') {
      body = true;
      *rest = 0;
      workbook_set_cell(book, 0, 149, 29, line, strlen(line));
      FormulaValue value = workbook_value(book, 0, 149, 29);
      print_value(&value);
    } else if (rest && line[0] >= 'A' && line[0] <= 'Z') {
      *rest++ = 0;
      workbook_set_cell(book, sheet, atoi(line + 1) - 1, line[0] - 'A', rest,
                        strlen(rest));
    }
  }
  if (cases) {
    fclose(cases);
  }
  workbook_free(book);
  for (int at = 2; at < count; at++) {
    unsigned char *bytes = malloc(1 << 22);
    FILE *file = fopen(arguments[at], "rb");
    size_t length = file && bytes ? fread(bytes, 1, 1 << 22, file) : 0;
    const char *problem;
    fclose(file);
    book = workbook_open(&host, bytes, length, &problem);
    free(bytes);
    for (int format = 0; book && format < 2; format++) {
      bytes = workbook_save(book, (WorkbookFormat)format, &length);
      printf("%s %lu %u\n", format ? "ods" : "gnumeric", (unsigned long)length,
             sum_of(bytes, length));
      free(bytes);
    }
    workbook_free(book);
  }
  return 0;
}
