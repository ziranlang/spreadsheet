#include "../../files.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void check_bytes(Package *package, const char *name, const char *expected) {
  size_t length;
  unsigned char *bytes = package_read(package, name, &length);
  assert(bytes && length == strlen(expected) && !memcmp(bytes, expected, length));
  free(bytes);
}

static void check_aliases(const unsigned char *bytes, size_t length) {
  Loader loader = {0};
  Package package;
  assert(package_start(&package, &loader, bytes, length));
  check_bytes(&package, "/xl/sheet.xml", "first");
  check_bytes(&package, "XL/SHEET.XML", "first");
  check_bytes(&package, "Pictures/é.PNG", "picture");
  assert(!package_has(&package, "Pictures/É.png"));
  assert(!package_has(&package, "xl/sheet"));
  assert(!package_has(&package, "//xl/sheet.xml"));
  for (int i = 0; i < 1021; i++) {
    char path[64], value[16];
    snprintf(path, sizeof path, "xl/media/IMAGE%d.bin", i);
    snprintf(value, sizeof value, "%d", i);
    check_bytes(&package, path, value);
  }
  package_finish(&package);
}

int main(int argc, char **argv) {
  assert(argc == 3);
  int count = atoi(argv[2]);
  FILE *file = fopen(argv[1], "rb");
  unsigned char *bytes = malloc(1 << 20);
  assert(file && bytes && count >= 0 && count <= WORKBOOK_SHEETS);
  size_t length = fread(bytes, 1, 1 << 20, file);
  assert(feof(file) && !fclose(file));
  if (!count) {
    check_aliases(bytes, length);
    free(bytes);
    return 0;
  }
  char paths[WORKBOOK_SHEETS][48], rels[WORKBOOK_SHEETS][48];
  for (int i = 0; i < count; i++) {
    snprintf(paths[i], sizeof paths[i], "/XL/worksheets/sheet%d.xml", i + 1);
    snprintf(rels[i], sizeof rels[i], "xl/worksheets/_rels/sheet%d.xml.rels", i + 1);
  }
  for (int run = 0; run < 10; run++) {
    Loader loader = {0};
    Package package;
    clock_t start = clock();
    assert(package_start(&package, &loader, bytes, length));
    for (int i = 0; i < count; i++) {
      assert(package_has(&package, paths[i]) && !package_has(&package, rels[i]));
    }
    package_finish(&package);
    clock_t end = clock();
    Workbook *book = workbook_open(NULL, bytes, length, NULL);
    clock_t opened = clock();
    assert(book && workbook_sheet_count(book) == count);
    for (int i = 0; i < count; i++) {
      FormulaValue cell = workbook_value(book, i, 0, 0);
      assert(cell.kind == FORMULA_NUMBER && cell.as.number == i + 1);
    }
    workbook_free(book);
    if (run) {
      printf("%.2f %.2f\n", (end - start) * 1e6 / CLOCKS_PER_SEC,
             (opened - end) * 1e6 / CLOCKS_PER_SEC);
    }
  }
  free(bytes);
  return 0;
}
