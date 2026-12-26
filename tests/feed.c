/* A synthetic tag publisher exercises updates, file isolation and dependencies. */
#include "../workbook.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static FormulaValue latest(void *state, const char *tag, uint32_t length) {
  FormulaValue value = {0};
  if (length == 4 && !memcmp(tag, "room", 4)) {
    value.kind = FORMULA_NUMBER;
    value.as.number = *(double *)state;
  }
  return value;
}

static void check(Workbook *book, int column, double expected) {
  FormulaValue value = workbook_value(book, 0, 0, column);
  assert(value.kind == FORMULA_NUMBER && value.as.number == expected);
}

static void missing(Workbook *book, int column) {
  FormulaValue value = workbook_value(book, 0, 0, column);
  assert(value.kind == FORMULA_ERROR && value.error == FORMULA_ERROR_MISSING);
}

int main(void) {
  double temperature = 19;
  WorkbookHost host = {&temperature, NULL, NULL, NULL, latest};
  Workbook *book = workbook_create(&host);
  const char *cells[] = {"=ATL_LAST(\"room\")", "=A1*2", "=ATL_LAST(\"other\")",
                         "=GETENV(\"room\")"};
  assert(book);
  for (int i = 0; i < 4; i++) {
    assert(workbook_set_cell(book, 0, 0, i, cells[i], strlen(cells[i])));
  }
  check(book, 1, 38);
  missing(book, 2);
  missing(book, 3);
  temperature = 22;
  workbook_refresh(book);
  check(book, 1, 44);
  for (int i = WORKBOOK_GNUMERIC; i <= WORKBOOK_ODS; i++) {
    size_t length = 0;
    const char *problem = NULL;
    unsigned char *bytes = workbook_save(book, (WorkbookFormat)i, &length);
    assert(bytes && length);
    Workbook *offline = workbook_open(NULL, bytes, length, &problem);
    assert(offline);
    missing(offline, 0);
    missing(offline, 1);
    workbook_free(offline);
    temperature += 1;
    Workbook *live = workbook_open(&host, bytes, length, &problem);
    assert(live);
    check(live, 1, 2 * temperature);
    workbook_free(live);
    free(bytes);
  }
  workbook_free(book);
  puts("Tag feed refresh, dependencies and Gnumeric/ODS isolation passed");
  return 0;
}
