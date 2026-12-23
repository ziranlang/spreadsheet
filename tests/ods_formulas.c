/* Turns formulas of .ods files into ours and back. Lines on standard input hold a
 * formula, what it becomes here and, when it differs from the first, what it becomes
 * again in a file. */

#include "../ods.h"

#include <stdio.h>

int main(int count, char **arguments) {
  Workbook *book = workbook_create(NULL);
  char line[8192];
  int good = 0, all = 0;
  bool print = count > 1 && !strcmp(arguments[1], "-p");
  while (fgets(line, sizeof line, stdin)) {
    line[strcspn(line, "\n")] = 0;
    if (!line[0] || line[0] == '#') {
      continue;
    }
    char *wanted = strchr(line, '\t'), *again = NULL;
    if (wanted) {
      *wanted++ = 0;
      again = strchr(wanted, '\t');
    }
    if (again) {
      *again++ = 0;
    }
    XmlText read = {NULL, 0, 0, false}, written = read;
    xml_put(&written, "of:=");
    if (ods_read_formula(book, &read, line, strlen(line))) {
      ods_write_formula(&written, read.text, read.length);
    } else {
      read.length = 0;
      xml_put(&read, "?");
    }
    if (print) {
      printf("%s\t%s\t%s\n", line, read.text, written.text);
    } else {
      bool right =
          wanted && !strcmp(read.text, wanted) &&
          (!strcmp(wanted, "?") || !strcmp(written.text, again ? again : line));
      if (!right) {
        printf("%s: %s, %s\n", line, read.text, written.text);
      }
      good += right;
      all++;
    }
    xml_free(&read);
    xml_free(&written);
  }
  workbook_free(book);
  if (!print) {
    printf("%d of %d\n", good, all);
  }
  return good != all;
}
