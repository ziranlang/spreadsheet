/* Prints the events of XML documents, for compare_xml.py to compare with another
 * reader. The file holds documents, each after its length in four bytes. With "copy" as
 * second argument the documents are copied first. */

#include "../xml.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const XmlSpace spaces[] = {{"urn:one", "one", 1}, {"urn:two", "two", 2}, {0}};

static void print_text(const char *text, size_t length) {
  for (size_t at = 0; at < length; at++) {
    unsigned char byte = (unsigned char)text[at];
    if (byte < 33 || byte > 126 || byte == '%') {
      printf("%%%02x", byte);
    } else {
      putchar(byte);
    }
  }
}

static void print_events(XmlReader *reader) {
  bool text = false;
  for (;;) {
    XmlEvent event = xml_next(reader);
    if (event == XML_TEXT) {
      if (reader->text_length) {
        printf(text ? "" : " T");
        text = true;
        print_text(reader->text, reader->text_length);
      }
      continue;
    }
    text = false;
    if (event == XML_OPEN) {
      printf(" <%d:", reader->space);
      print_text(reader->name, strlen(reader->name));
      for (int at = 0; at < reader->attribute_count; at++) {
        const XmlAttribute *attribute = &reader->attributes[at];
        const char *name = reader->store.text + attribute->name;
        printf(",%d:", attribute->space);
        print_text(name, strlen(name));
        putchar('=');
        print_text(reader->store.text + attribute->value, attribute->length);
      }
    } else if (event == XML_CLOSE) {
      printf(" >");
    } else {
      printf(event == XML_END ? " end\n" : " failed\n");
      return;
    }
  }
}

int main(int count, char **args) {
  FILE *file = count > 1 ? fopen(args[1], "rb") : NULL;
  XmlReader *reader = malloc(sizeof *reader);
  unsigned char size[4];
  if (!file || !reader) {
    return 2;
  }
  while (fread(size, 1, 4, file) == 4) {
    size_t length = size[0] | (size_t)size[1] << 8 | (size_t)size[2] << 16;
    /* Without a spare byte, so that reading past the end is noticed. */
    unsigned char *bytes = malloc(length ? length : 1);
    if (!bytes || fread(bytes, 1, length, file) != length) {
      return 2;
    }
    xml_start(reader, bytes, length, spaces);
    if (count > 2) {
      XmlText copy = {0};
      xml_put(&copy, "<r xmlns:one=\"urn:one\" xmlns:two=\"urn:two\">");
      bool good = xml_next(reader) == XML_OPEN && xml_copy(reader, &copy, NULL) &&
                  xml_next(reader) == XML_END;
      xml_finish(reader);
      xml_put(&copy, "</r>");
      if (good) {
        xml_start(reader, copy.text, copy.length, spaces);
        xml_next(reader);
        print_events(reader);
        xml_finish(reader);
      } else {
        printf(" failed\n");
      }
      xml_free(&copy);
    } else {
      print_events(reader);
      xml_finish(reader);
    }
    free(bytes);
  }
  fclose(file);
  free(reader);
  return 0;
}
