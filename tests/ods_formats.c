/* Writes number formats as elements of a .ods file and reads them again. Each line on
 * standard input has a code and, when it comes back as another one, that. */

#include "../ods.h"

#include <stdio.h>

int main(int count, char **arguments) {
  Workbook *book = workbook_create(NULL);
  char line[1024];
  int good = 0, all = 0;
  bool print = count > 1 && !strcmp(arguments[1], "-p");
  while (fgets(line, sizeof line, stdin)) {
    line[strcspn(line, "\n")] = 0;
    char *wanted = strchr(line, '\t');
    if (wanted) {
      *wanted++ = 0;
    }
    XmlText text = {NULL, 0, 0, false};
    OdsLooks looks;
    XmlReader *xml = malloc(sizeof *xml);
    memset(&looks, 0, sizeof looks);
    looks.book = book;
    xml_put(&text, "<office:styles");
    for (const XmlSpace *space = ods_spaces; space->address; space++) {
      xml_put(&text, " xmlns:");
      xml_put(&text, space->prefix);
      xml_put(&text, "=\"");
      xml_put(&text, space->address);
      xml_put(&text, "\"");
    }
    xml_put(&text, ">");
    size_t start = text.length;
    ods_write_format(&text, "N1", line);
    size_t end = text.length;
    xml_put(&text, "</office:styles>");
    xml_start(xml, text.text, text.length, ods_spaces);
    if (xml_next(xml) == XML_OPEN) {
      ods_read_styles(&looks, xml);
    }
    const char *code = ods_format(&looks, "N1");
    bool right = code && !strcmp(code, wanted ? wanted : line) && !xml->problem;
    if (print || !right) {
      printf("%s\t%s\n", line, code ? code : "?");
    }
    if (print) {
      printf("  %.*s\n", (int)(end - start), text.text + start);
    }
    good += right;
    all++;
    xml_finish(xml);
    free(xml);
    xml_free(&text);
    ods_free_looks(&looks);
  }
  workbook_free(book);
  printf("%d of %d\n", good, all);
  return good != all;
}
