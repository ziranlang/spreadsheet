#include "../../files.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../../../zip/archive.h"
#include "../../../zip/build.h"

/* GNU ld wraps only the benchmark's calls across translation units. */
static clock_t reading, adding, parsing;
unsigned char *__real_ziran_zip_read(ZiranZipArchive *, size_t);
void __real_ziran_zip_add(ZiranZipBuild *, const char *, const void *, size_t, int);
bool __real_workbook_read_xlsx(Loader *, Package *);

unsigned char *__wrap_ziran_zip_read(ZiranZipArchive *archive, size_t index) {
  clock_t begin = clock();
  unsigned char *bytes = __real_ziran_zip_read(archive, index);
  reading += clock() - begin;
  return bytes;
}

void __wrap_ziran_zip_add(ZiranZipBuild *zip, const char *name, const void *data,
                          size_t length, int level) {
  clock_t begin = clock();
  __real_ziran_zip_add(zip, name, data, length, level);
  adding += clock() - begin;
}

bool __wrap_workbook_read_xlsx(Loader *loader, Package *package) {
  clock_t begin = clock();
  bool ok = __real_workbook_read_xlsx(loader, package);
  parsing += clock() - begin;
  return ok;
}

static double micros(clock_t ticks) {
  return 1e6 * ticks / CLOCKS_PER_SEC;
}
