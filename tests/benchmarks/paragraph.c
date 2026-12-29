/* Time complete ODF paragraph parsing, including the XML reader and allocation. */
#include "../../ods.h"
#include <assert.h>
#include <stdio.h>
#include <time.h>

static void measure(int spaces) {
  char xml[256], expected[32770];
  int n =
      snprintf(xml, sizeof xml,
               "<text:p xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\">"
               "A<text:s text:c=\"%d\"/>B</text:p>",
               spaces);
  expected[0] = 'A';
  memset(expected + 1, ' ', spaces);
  memcpy(expected + spaces + 1, "B", 2);
  OdsLooks looks = {0};
  for (int sample = 0; sample < 12; sample++) {
    clock_t start = clock();
    for (int i = 0; i < 1000; i++) {
      XmlReader reader;
      XmlText out = {0};
      xml_start(&reader, xml, n, ods_spaces);
      assert(xml_next(&reader) == XML_OPEN);
      ods_read_paragraph(&looks, &reader, &out, NULL, NULL);
      assert(xml_next(&reader) == XML_END && !out.failed);
      assert(out.length == (size_t)spaces + 2 &&
             !memcmp(out.text, expected, spaces + 3));
      xml_free(&out);
      xml_finish(&reader);
    }
    printf("%d %.3f\n", spaces, 1000.0 * (clock() - start) / CLOCKS_PER_SEC);
  }
}

int main(void) {
  measure(2);
  measure(4096);
  measure(32765);
  return 0;
}
