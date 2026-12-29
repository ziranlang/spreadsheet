#ifndef ZIRAN_SPREADSHEET_XML_H
#define ZIRAN_SPREADSHEET_XML_H

/* XML 1.0 with namespaces, read event by event. Document types are skipped and never
 * loaded, so only the five predefined entities and character references exist. Depth,
 * attributes and text are bounded. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { XML_DEPTH = 256, XML_ATTRIBUTES = 1024, XML_NAMESPACES = 512 };

/* A namespace that the caller knows. Several addresses may share one number. */
typedef struct {
  const char *address;
  /* Used when elements are copied. */
  const char *prefix;
  int number;
} XmlSpace;

/* Names outside a namespace and in one that is not in the table. */
enum { XML_NONE = 0, XML_UNKNOWN = -1, XML_ANY = -2 };

typedef enum { XML_END, XML_OPEN, XML_CLOSE, XML_TEXT, XML_FAILED } XmlEvent;

typedef struct {
  char *text;
  size_t length, room;
  bool failed;
} XmlText;

typedef struct {
  int space;
  /* Offsets in the reader's store. */
  size_t address, name, value, length;
} XmlAttribute;

typedef struct {
  const unsigned char *bytes;
  size_t length, at;
  const XmlSpace *spaces;
  /* The element of XML_OPEN and XML_CLOSE. */
  int space;
  const char *name;
  /* Raw xml:space value in bytes, excluding quotes, or zero when absent. */
  size_t space_start, space_end, space_value;
  /* How many elements are open, without the one of XML_CLOSE. */
  int depth;
  /* The characters of XML_TEXT, which may come in several pieces. */
  const char *text;
  size_t text_length;
  /* Why reading stopped at XML_FAILED. */
  const char *problem;

  /* Private from here on. */
  XmlText store, open_names, address_store, decoded;
  XmlAttribute attributes[XML_ATTRIBUTES];
  int attribute_count;
  bool empty, started;
  size_t element_address;

  struct {
    size_t name;
    int space, declared;
  } open[XML_DEPTH];

  struct {
    size_t prefix, address, end;
    int space;
  } declared[XML_NAMESPACES];

  int declared_count;
} XmlReader;

/* BYTES in UTF-8 or UTF-16 stay with the caller until xml_finish. SPACES ends with an
 * entry without address. */
void xml_start(XmlReader *reader, const void *bytes, size_t length,
               const XmlSpace *spaces);
void xml_finish(XmlReader *reader);
XmlEvent xml_next(XmlReader *reader);
/* The next element inside the current one. False at the end of the current element
 * or when reading failed. Text between them is dropped. */
bool xml_child(XmlReader *reader, int depth);
/* Leaves out the rest of the current element. */
bool xml_skip(XmlReader *reader);
bool xml_prefix_is(const XmlReader *reader, const char *prefix, int space);
bool xml_is(const XmlReader *reader, int space, const char *name);
/* The value of an attribute of the last XML_OPEN, or NULL. It lives until xml_next. */
const char *xml_get(const XmlReader *reader, int space, const char *name);
double xml_number(const char *text, double otherwise);
int64_t xml_integer(const char *text, int64_t otherwise);
bool xml_true(const char *text, bool otherwise);
/* All text inside the current element, which ends with it. Lives until xml_next. */
const char *xml_content(XmlReader *reader, size_t *length);

/* ------------------------------------------------------------------ writing */

bool xml_fits(const char *text, size_t length, size_t units);
void xml_put(XmlText *out, const char *text);
void xml_put_spaces(XmlText *out, size_t count);
void xml_put_bytes(XmlText *out, const char *text, size_t length);
/* Text with what needs it escaped. Characters XML cannot hold are dropped. */
void xml_put_text(XmlText *out, const char *text, size_t length);
/* A space, NAME="..." */
void xml_put_attribute(XmlText *out, const char *name, const char *value);
void xml_put_number(XmlText *out, const char *name, double value);
void xml_put_integer(XmlText *out, const char *name, int64_t value);
/* Copies the current element with everything in it and ends with it. Attributes named
 * in LEAVE, separated by spaces, stay out. */
bool xml_copy(XmlReader *reader, XmlText *out, const char *leave);
/* What a copy gets in place of the value of an ATTRIBUTE, or of the text of an element
 * when ATTRIBUTE is NULL. False keeps VALUE. Before that it is asked without a value
 * whether the text of an element is of interest at all. */
typedef bool (*XmlChange)(void *state, const XmlReader *reader, const char *attribute,
                          const char *value, size_t length, XmlText *out);
bool xml_copy_changed(XmlReader *reader, XmlText *out, const char *leave,
                      XmlChange change, void *state);
void xml_free(XmlText *text);

#endif
