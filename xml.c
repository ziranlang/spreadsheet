#include "xml.h"

#include "../formula/engine.h"

#include <stdlib.h>
#include <string.h>

/* Extensible Markup Language 1.0, fifth edition, and Namespaces in XML 1.0. */

/* ---------------------------------------------------------------------------- texts */

void xml_free(XmlText *text) {
  free(text->text);
  memset(text, 0, sizeof *text);
}

static bool reserve(XmlText *out, size_t more) {
  if (out->failed || more > SIZE_MAX / 4 - out->length) {
    out->failed = true;
    return false;
  }
  size_t needed = out->length + more + 1;
  if (needed > out->room) {
    size_t room = out->room ? out->room : 256;
    while (room < needed) {
      room *= 2;
    }
    char *text = realloc(out->text, room);
    if (!text) {
      out->failed = true;
      return false;
    }
    out->text = text;
    out->room = room;
  }
  return true;
}

void xml_put_spaces(XmlText *out, size_t count) {
  if (reserve(out, count)) {
    memset(out->text + out->length, ' ', count);
    out->length += count;
    out->text[out->length] = 0;
  }
}

void xml_put_bytes(XmlText *out, const char *text, size_t length) {
  if (reserve(out, length)) {
    memcpy(out->text + out->length, text, length);
    out->length += length;
    out->text[out->length] = 0;
  }
}

void xml_put(XmlText *out, const char *text) {
  xml_put_bytes(out, text, strlen(text));
}

static void put_character(XmlText *out, uint32_t code) {
  char bytes[4];
  int count = 0;
  if (code < 0x80) {
    bytes[count++] = (char)code;
  } else if (code < 0x800) {
    bytes[count++] = (char)(0xc0 | code >> 6);
    bytes[count++] = (char)(0x80 | (code & 63));
  } else if (code < 0x10000) {
    bytes[count++] = (char)(0xe0 | code >> 12);
    bytes[count++] = (char)(0x80 | (code >> 6 & 63));
    bytes[count++] = (char)(0x80 | (code & 63));
  } else {
    bytes[count++] = (char)(0xf0 | code >> 18);
    bytes[count++] = (char)(0x80 | (code >> 12 & 63));
    bytes[count++] = (char)(0x80 | (code >> 6 & 63));
    bytes[count++] = (char)(0x80 | (code & 63));
  }
  xml_put_bytes(out, bytes, (size_t)count);
}

/* Section 2.2. */
static bool allowed(uint32_t code) {
  return code == 9 || code == 10 || code == 13 || (code >= 32 && code < 0xd800) ||
         (code >= 0xe000 && code < 0xfffe) || (code >= 0x10000 && code < 0x110000);
}

/* The character at AT, or 0 where the bytes are not UTF-8. */
static uint32_t character(const unsigned char *bytes, size_t length, size_t *at) {
  uint32_t first = bytes[*at];
  if (first < 0x80) {
    (*at)++;
    return first;
  }
  int more = first >= 0xf0 ? 3 : first >= 0xe0 ? 2 : 1;
  static const uint32_t least[] = {0, 0x80, 0x800, 0x10000};
  if (first < 0xc2 || first > 0xf4 || length - *at <= (size_t)more) {
    return 0;
  }
  uint32_t code = first & (0x3fu >> more);
  for (int i = 1; i <= more; i++) {
    uint32_t next = bytes[*at + (size_t)i];
    if ((next & 0xc0) != 0x80) {
      return 0;
    }
    code = code << 6 | (next & 63);
  }
  *at += (size_t)more + 1;
  return code >= least[more] ? code : 0;
}

/* Validate before writing a field limited in UTF-16 code units. */
bool xml_fits(const char *text, size_t length, size_t units) {
  for (size_t at = 0; at < length;) {
    uint32_t code = character((const unsigned char *)text, length, &at);
    size_t need = code > 0xffff ? 2 : 1;
    if (!allowed(code) || units < need) {
      return false;
    }
    units -= need;
  }
  return true;
}

/* Line breaks and tabs turn into spaces in attributes unless they are escaped. */
static void put_escaped(XmlText *out, const char *text, size_t length, bool attribute) {
  const unsigned char *bytes = (const unsigned char *)text;
  size_t start = 0;
  for (size_t at = 0; at < length;) {
    size_t next = at;
    uint32_t code = character(bytes, length, &next);
    const char *escape = code == '<'                                   ? "&lt;"
                         : code == '>'                                 ? "&gt;"
                         : code == '&'                                 ? "&amp;"
                         : code == '\r'                                ? "&#13;"
                         : allowed(code) && (!attribute || code > '"') ? NULL
                         : code == '"'                                 ? "&quot;"
                         : code == '\n'                                ? "&#10;"
                         : code == '\t'                                ? "&#9;"
                         : allowed(code)                               ? NULL
                                                                       : "";
    next = code ? next : at + 1;
    if (escape) {
      xml_put_bytes(out, text + start, at - start);
      xml_put(out, escape);
      start = next;
    }
    at = next;
  }
  xml_put_bytes(out, text + start, length - start);
}

void xml_put_text(XmlText *out, const char *text, size_t length) {
  put_escaped(out, text, length, false);
}

void xml_put_attribute(XmlText *out, const char *name, const char *value) {
  xml_put(out, " ");
  xml_put(out, name);
  xml_put(out, "=\"");
  put_escaped(out, value, strlen(value), true);
  xml_put(out, "\"");
}

void xml_put_number(XmlText *out, const char *name, double value) {
  char text[FORMULA_NUMBER_TEXT];
  formula_number_text(value, text);
  xml_put_attribute(out, name, text);
}

void xml_put_integer(XmlText *out, const char *name, int64_t value) {
  xml_put_number(out, name, (double)value);
}

double xml_number(const char *text, double otherwise) {
  FormulaTyped typed;
  FormulaCalendar calendar = {1900, false};
  return text && formula_read_number(text, strlen(text), calendar, &typed) &&
                 !typed.format[0]
             ? typed.value
             : otherwise;
}

int64_t xml_integer(const char *text, int64_t otherwise) {
  int64_t value = 0;
  size_t at = text && (*text == '-' || *text == '+');
  if (!text || !text[at]) {
    return otherwise;
  }
  for (size_t i = at; text[i]; i++) {
    if (text[i] < '0' || text[i] > '9' || value > 99999999999999) {
      return otherwise;
    }
    value = value * 10 + text[i] - '0';
  }
  return *text == '-' ? -value : value;
}

bool xml_true(const char *text, bool otherwise) {
  if (!text) {
    return otherwise;
  }
  return !strcmp(text, "1") || !strcmp(text, "true") || !strcmp(text, "TRUE") ||
         !strcmp(text, "on");
}

/* -------------------------------------------------------------------------- reading */

static XmlEvent fail(XmlReader *reader, const char *problem) {
  if (!reader->problem) {
    reader->problem = problem;
  }
  reader->at = reader->length;
  return XML_FAILED;
}

/* Turns UTF-16 with a mark at its start into UTF-8. */
static bool decode(XmlReader *reader, const unsigned char *bytes, size_t length) {
  bool little = bytes[0] == 0xff;
  XmlText *out = &reader->decoded;
  for (size_t at = 2; at + 1 < length && !out->failed; at += 2) {
    uint32_t code = little ? bytes[at] | (uint32_t)bytes[at + 1] << 8
                           : bytes[at + 1] | (uint32_t)bytes[at] << 8;
    if (code >= 0xd800 && code < 0xdc00 && at + 3 < length) {
      uint32_t low = little ? bytes[at + 2] | (uint32_t)bytes[at + 3] << 8
                            : bytes[at + 3] | (uint32_t)bytes[at + 2] << 8;
      if (low < 0xdc00 || low > 0xdfff) {
        return false;
      }
      code = 0x10000 + ((code - 0xd800) << 10) + low - 0xdc00;
      at += 2;
    }
    if (!allowed(code)) {
      return false;
    }
    put_character(out, code);
  }
  return !out->failed;
}

void xml_start(XmlReader *reader, const void *bytes, size_t length,
               const XmlSpace *spaces) {
  const unsigned char *start = bytes;
  memset(reader, 0, sizeof *reader);
  reader->spaces = spaces;
  reader->bytes = start;
  reader->length = length;
  if (length >= 2 && ((start[0] == 0xff && start[1] == 0xfe) ||
                      (start[0] == 0xfe && start[1] == 0xff))) {
    if (!decode(reader, start, length)) {
      fail(reader, "The text is not UTF-16");
      return;
    }
    reader->bytes = (const unsigned char *)reader->decoded.text;
    reader->length = reader->decoded.length;
  } else if (length >= 3 && start[0] == 0xef && start[1] == 0xbb && start[2] == 0xbf) {
    reader->at = 3;
  }
}

void xml_finish(XmlReader *reader) {
  xml_free(&reader->store);
  xml_free(&reader->open_names);
  xml_free(&reader->address_store);
  xml_free(&reader->decoded);
}

static bool looking_at(const XmlReader *reader, const char *text) {
  size_t length = strlen(text);
  return reader->length - reader->at >= length &&
         !memcmp(reader->bytes + reader->at, text, length);
}

static bool space_character(unsigned char byte) {
  return byte == ' ' || byte == '\n' || byte == '\t' || byte == '\r';
}

static bool skip_space(XmlReader *reader) {
  size_t start = reader->at;
  while (reader->at < reader->length && space_character(reader->bytes[reader->at])) {
    reader->at++;
  }
  return reader->at > start;
}

static bool name_byte(unsigned char byte, bool first) {
  return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || byte == '_' ||
         byte == ':' || byte >= 0x80 ||
         (!first && ((byte >= '0' && byte <= '9') || byte == '-' || byte == '.'));
}

/* Copies a name to OUT with a NUL at its end and its prefix in PREFIX. */
static bool read_name(XmlReader *reader, XmlText *out, size_t *prefix, size_t *name) {
  size_t start = reader->at, colon = 0;
  while (reader->at < reader->length &&
         name_byte(reader->bytes[reader->at], reader->at == start)) {
    if (reader->bytes[reader->at] == ':') {
      if (colon || reader->at == start) {
        return false;
      }
      colon = reader->at;
    }
    reader->at++;
  }
  size_t length = reader->at - start;
  if (!length || length > 1024 || colon + 1 == reader->at) {
    return false;
  }
  /* Store prefix and local name in a single allocation and copy. */
  if (!reserve(out, length + 2)) {
    return false;
  }
  *prefix = out->length;
  size_t offset = out->length + !colon;
  *name = colon ? offset + (colon - start) + 1 : offset;
  memcpy(out->text + offset, reader->bytes + start, length);
  out->text[*name - 1] = 0;
  out->length = offset + length + 1;
  out->text[out->length - 1] = out->text[out->length] = 0;
  return true;
}

/* Reads what follows "&". */
static bool read_reference(XmlReader *reader, XmlText *out) {
  static const struct {
    const char *name;
    char value;
  } entities[] = {
      {"lt;", '<'}, {"gt;", '>'}, {"amp;", '&'}, {"quot;", '"'}, {"apos;", '\''}};

  if (looking_at(reader, "#")) {
    reader->at++;
    bool wide = looking_at(reader, "x");
    reader->at += wide;
    uint32_t code = 0;
    int digits = 0;
    for (; reader->at < reader->length; reader->at++, digits++) {
      unsigned char byte = reader->bytes[reader->at];
      int digit = byte >= '0' && byte <= '9' ? byte - '0'
                  : wide && (byte | 32) >= 'a' && (byte | 32) <= 'f'
                      ? (byte | 32) - 'a' + 10
                      : -1;
      if (digit < 0 || digits > 8) {
        break;
      }
      code = code * (wide ? 16 : 10) + (uint32_t)digit;
    }
    if (!digits || !looking_at(reader, ";") || !allowed(code)) {
      return false;
    }
    reader->at++;
    put_character(out, code);
    return true;
  }
  for (size_t i = 0; i < sizeof entities / sizeof *entities; i++) {
    if (looking_at(reader, entities[i].name)) {
      reader->at += strlen(entities[i].name);
      xml_put_bytes(out, &entities[i].value, 1);
      return true;
    }
  }
  return false;
}

/* Copies characters up to STOP. Line ends become one newline, in attributes a space. */
static bool read_characters(XmlReader *reader, XmlText *out, unsigned char stop) {
  bool attribute = stop != '<';
  while (reader->at < reader->length && reader->bytes[reader->at] != stop) {
    unsigned char byte = reader->bytes[reader->at];
    size_t start = reader->at;
    if (byte == '&') {
      reader->at++;
      if (!read_reference(reader, out)) {
        fail(reader, "An entity is not known");
        return false;
      }
    } else if (byte == '\r' || (attribute && (byte == '\n' || byte == '\t'))) {
      reader->at += 1 + (byte == '\r' && reader->at + 1 < reader->length &&
                         reader->bytes[reader->at + 1] == '\n');
      xml_put(out, attribute ? " " : "\n");
    } else if (byte == '<') {
      fail(reader, "An attribute holds a <");
      return false;
    } else {
      while (reader->at < reader->length) {
        byte = reader->bytes[reader->at];
        if (byte == stop || byte == '&' || byte == '\r' || byte == '<' ||
            (attribute && (byte == '\n' || byte == '\t'))) {
          break;
        }
        /* Printable ASCII needs neither UTF-8 decoding nor a range check. */
        if (byte >= 32 && byte < 128) {
          reader->at++;
          continue;
        }
        uint32_t code = character(reader->bytes, reader->length, &reader->at);
        if (!allowed(code)) {
          fail(reader, "A character is not allowed");
          return false;
        }
      }
      xml_put_bytes(out, (const char *)reader->bytes + start, reader->at - start);
    }
  }
  return !out->failed;
}

static int known_space(const XmlReader *reader, const char *address) {
  if (!*address) {
    return XML_NONE;
  }
  for (const XmlSpace *space = reader->spaces; space && space->address; space++) {
    if (!strcmp(space->address, address)) {
      return space->number;
    }
  }
  return XML_UNKNOWN;
}

/* Finds the namespace of a prefix. */
static bool resolve(const XmlReader *reader, const char *prefix, int *space,
                    size_t *address) {
  *address = SIZE_MAX;
  for (int at = reader->declared_count; at-- > 0;) {
    if (!strcmp(reader->address_store.text + reader->declared[at].prefix, prefix)) {
      *space = reader->declared[at].space;
      *address = reader->declared[at].address;
      return true;
    }
  }
  *space = XML_NONE;
  if (!strcmp(prefix, "xml")) {
    *space = XML_UNKNOWN;
    return true;
  }
  return !*prefix;
}

bool xml_prefix_is(const XmlReader *reader, const char *prefix, int space) {
  size_t address;
  int found;
  return prefix && resolve(reader, prefix, &found, &address) && found == space;
}

static bool declare(XmlReader *reader, const char *prefix, const char *address) {
  if (reader->declared_count >= XML_NAMESPACES) {
    return false;
  }
  XmlText *store = &reader->address_store;
  int at = reader->declared_count++;
  reader->declared[at].prefix = store->length;
  xml_put_bytes(store, prefix, strlen(prefix) + 1);
  reader->declared[at].address = store->length;
  xml_put_bytes(store, address, strlen(address) + 1);
  reader->declared[at].end = store->length;
  reader->declared[at].space = known_space(reader, address);
  return !store->failed;
}

static XmlEvent close_element(XmlReader *reader) {
  int at = --reader->depth;
  reader->space = reader->open[at].space;
  reader->name = reader->open_names.text + reader->open[at].name;
  reader->declared_count = reader->open[at].declared;
  reader->address_store.length =
      reader->declared_count ? reader->declared[reader->declared_count - 1].end : 0;
  /* The name stays readable until the next event. */
  reader->open_names.length = reader->open[at].name;
  return XML_CLOSE;
}

static XmlEvent open_element(XmlReader *reader) {
  size_t prefix, name;
  if (reader->depth >= XML_DEPTH) {
    return fail(reader, "Elements are nested too deeply");
  }
  reader->store.length = 0;
  reader->attribute_count = 0;
  reader->space_start = reader->space_end = 0;
  /* Most worksheet values, formulas and text runs start with a bare one-letter
   * tag. Put its name straight on the stack, inheriting the default namespace. */
  if (reader->length - reader->at >= 2 && reader->bytes[reader->at + 1] == '>' &&
      reader->bytes[reader->at] >= 'a' && reader->bytes[reader->at] <= 'z') {
    XmlText *names = &reader->open_names;
    if (!reserve(names, 3)) {
      return fail(reader, "Out of memory");
    }
    resolve(reader, "", &reader->space, &reader->element_address);
    int at = reader->depth++;
    reader->open[at].declared = reader->declared_count;
    reader->open[at].space = reader->space;
    reader->open[at].name = names->length;
    reader->name = names->text + names->length;
    names->text[names->length++] = (char)reader->bytes[reader->at];
    names->text[names->length++] = 0;
    names->text[names->length++] = 0;
    names->text[names->length] = 0;
    reader->at += 2;
    return XML_OPEN;
  }
  if (!read_name(reader, &reader->store, &prefix, &name)) {
    return fail(reader, "An element has no valid name");
  }
  /* Save lengths before attributes reuse the rest of the scratch buffer. */
  size_t local_size = reader->store.length - name;
  size_t prefix_size = name - prefix;
  int outer = reader->declared_count;
  size_t prefixes[XML_ATTRIBUTES];
  for (;;) {
    bool apart = skip_space(reader);
    if (looking_at(reader, "/>")) {
      reader->at += 2;
      reader->empty = true;
      break;
    }
    if (looking_at(reader, ">")) {
      reader->at++;
      break;
    }
    if (!apart || reader->attribute_count >= XML_ATTRIBUTES) {
      return fail(reader, apart ? "An element has too many attributes"
                                : "An element does not end");
    }
    XmlAttribute *attribute = &reader->attributes[reader->attribute_count];
    size_t *own = &prefixes[reader->attribute_count];
    /* Coordinates, types and styles usually have a one-letter name and a
     * simple quoted value. Scan without committing until the closing quote.
     * Keep the normal duplicate and namespace checks below. */
    const unsigned char *raw_name = reader->bytes + reader->at;
    size_t remaining = reader->length - reader->at;
    if (remaining >= 4 && raw_name[0] >= 'a' && raw_name[0] <= 'z' &&
        raw_name[1] == '=' && raw_name[2] == '"') {
      size_t end = 3;
      while (end < remaining && raw_name[end] >= 32 && raw_name[end] < 128 &&
             raw_name[end] != '"' && raw_name[end] != '&' && raw_name[end] != '<') {
        end++;
      }
      if (end < remaining && raw_name[end] == '"') {
        XmlText *store = &reader->store;
        if (!reserve(store, end + 1)) {
          return fail(reader, "Out of memory");
        }
        *own = store->length;
        attribute->name = *own + 1;
        attribute->value = *own + 3;
        attribute->length = end - 3;
        char *dest = store->text + *own;
        dest[0] = dest[2] = 0;
        dest[1] = (char)raw_name[0];
        memcpy(dest + 3, raw_name + 3, end - 3);
        dest[end] = dest[end + 1] = 0;
        store->length += end + 1;
        reader->at += end + 1;
        reader->attribute_count++;
        continue;
      }
    }
    if (!read_name(reader, &reader->store, own, &attribute->name)) {
      return fail(reader, "An attribute has no valid name");
    }
    skip_space(reader);
    if (!looking_at(reader, "=")) {
      return fail(reader, "An attribute has no value");
    }
    reader->at++;
    skip_space(reader);
    if (!looking_at(reader, "\"") && !looking_at(reader, "'")) {
      return fail(reader, "An attribute value has no quotes");
    }
    unsigned char quote = reader->bytes[reader->at++];
    size_t raw = reader->at;
    attribute->value = reader->store.length;
    if (!read_characters(reader, &reader->store, quote)) {
      return fail(reader, "Out of memory");
    }
    if (reader->at >= reader->length) {
      return fail(reader, "An attribute value does not end");
    }
    reader->at++;
    attribute->length = reader->store.length - attribute->value;
    if (!reserve(&reader->store, 1)) {
      return fail(reader, "Out of memory");
    }
    reader->store.text[reader->store.length++] = 0;
    reader->store.text[reader->store.length] = 0;
    const char *text = reader->store.text;
    if (text[*own] && !strcmp(text + *own, "xml") &&
        !strcmp(text + attribute->name, "space")) {
      if (reader->space_start) {
        return fail(reader, "An attribute stands twice");
      }
      reader->space_value = attribute->value;
      reader->space_start = raw;
      reader->space_end = reader->at - 1;
    }
    bool plain = !text[*own] && !strcmp(text + attribute->name, "xmlns");
    if (plain || !strcmp(text + *own, "xmlns")) {
      if (!declare(reader, plain ? "" : text + attribute->name,
                   text + attribute->value)) {
        return fail(reader, "Too many namespaces");
      }
      continue;
    }
    reader->attribute_count++;
  }
  const char *text = reader->store.text;
  for (int at = 0; at < reader->attribute_count && at < 64; at++) {
    for (int other = 0; other < at; other++) {
      if (!strcmp(text + reader->attributes[at].name,
                  text + reader->attributes[other].name) &&
          !strcmp(text + prefixes[at], text + prefixes[other])) {
        return fail(reader, "An attribute stands twice");
      }
    }
  }
  for (int at = 0; at < reader->attribute_count; at++) {
    XmlAttribute *attribute = &reader->attributes[at];
    attribute->space = XML_NONE;
    attribute->address = SIZE_MAX;
    if (text[prefixes[at]] &&
        !resolve(reader, text + prefixes[at], &attribute->space, &attribute->address)) {
      return fail(reader, "A namespace prefix is not declared");
    }
  }
  if (!resolve(reader, text + prefix, &reader->space, &reader->element_address)) {
    return fail(reader, "A namespace prefix is not declared");
  }
  int at = reader->depth++;
  XmlText *names = &reader->open_names;
  reader->open[at].name = names->length;
  reader->open[at].space = reader->space;
  reader->open[at].declared = outer;
  /* Store local name and prefix together for matching the end tag. */
  if (!reserve(names, local_size + prefix_size)) {
    return fail(reader, "Out of memory");
  }
  memcpy(names->text + names->length, text + name, local_size);
  names->length += local_size;
  if (prefix_size > 1) {
    memcpy(names->text + names->length, text + prefix, prefix_size - 1);
    names->length += prefix_size - 1;
  }
  names->text[names->length++] = 0;
  names->text[names->length] = 0;
  reader->name = names->text + reader->open[at].name;
  return XML_OPEN;
}

static bool skip_past(XmlReader *reader, const char *end) {
  size_t length = strlen(end);
  for (; reader->length - reader->at >= length; reader->at++) {
    if (!memcmp(reader->bytes + reader->at, end, length)) {
      reader->at += length;
      return true;
    }
  }
  return false;
}

/* A document type with quoted texts and an inner part in brackets. */
static bool skip_type(XmlReader *reader) {
  int inside = 0;
  while (reader->at < reader->length) {
    if (looking_at(reader, "<!--")) {
      if (!skip_past(reader, "-->")) {
        return false;
      }
      continue;
    }
    unsigned char byte = reader->bytes[reader->at++];
    if (byte == '"' || byte == '\'') {
      while (reader->at < reader->length && reader->bytes[reader->at] != byte) {
        reader->at++;
      }
      reader->at += reader->at < reader->length;
    } else if (byte == '[') {
      inside++;
    } else if (byte == ']') {
      inside--;
    } else if (byte == '>' && inside <= 0) {
      return true;
    }
  }
  return false;
}

XmlEvent xml_next(XmlReader *reader) {
  if (reader->problem) {
    return XML_FAILED;
  }
  if (reader->empty) {
    reader->empty = false;
    return close_element(reader);
  }
  while (reader->at < reader->length) {
    if (reader->bytes[reader->at] != '<') {
      if (!reader->depth) {
        if (!skip_space(reader)) {
          return fail(reader, "Text stands outside the document");
        }
        continue;
      }
      reader->store.length = 0;
      reader->attribute_count = 0;
      if (!read_characters(reader, &reader->store, '<')) {
        return fail(reader, "Out of memory");
      }
      reader->text = reader->store.text;
      reader->text_length = reader->store.length;
      return XML_TEXT;
    }
    unsigned char next =
        reader->at + 1 < reader->length ? reader->bytes[reader->at + 1] : 0;
    if (next == '/') {
      /* Match the already validated qualified name directly. Leave the last
       * text in store so scalar cells can consume it without another copy. */
      if (!reader->depth) {
        return fail(reader, "An end tag has no element");
      }
      const char *open = reader->open_names.text + reader->open[reader->depth - 1].name;
      size_t length = strlen(open);
      const char *prefix = open + length + 1;
      reader->at += 2;
      if (*prefix) {
        size_t n = strlen(prefix);
        if (reader->length - reader->at <= n ||
            memcmp(reader->bytes + reader->at, prefix, n) ||
            reader->bytes[reader->at + n] != ':') {
          return fail(reader, "Start and end tag do not match");
        }
        reader->at += n + 1;
      }
      if (reader->length - reader->at <= length ||
          memcmp(reader->bytes + reader->at, open, length)) {
        return fail(reader, "Start and end tag do not match");
      }
      reader->at += length;
      skip_space(reader);
      if (!looking_at(reader, ">")) {
        return fail(reader, "Start and end tag do not match");
      }
      reader->at++;
      return close_element(reader);
    }
    if (next != '!' && next != '?') {
      if (!reader->depth && reader->started) {
        return fail(reader, "The document has more than one root");
      }
      reader->started = true;
      reader->at++;
      return open_element(reader);
    }
    if (looking_at(reader, "<!--") || looking_at(reader, "<?")) {
      bool comment = looking_at(reader, "<!--");
      reader->at += comment ? 4 : 2;
      if (!skip_past(reader, comment ? "-->" : "?>")) {
        return fail(reader, "A comment does not end");
      }
    } else if (looking_at(reader, "<![CDATA[")) {
      size_t start = reader->at += 9;
      if (!reader->depth || !skip_past(reader, "]]>")) {
        return fail(reader, "A CDATA section does not end");
      }
      for (size_t at = start; at < reader->at - 3;) {
        if (!allowed(character(reader->bytes, reader->at - 3, &at))) {
          return fail(reader, "A character is not allowed");
        }
      }
      reader->text = (const char *)reader->bytes + start;
      reader->text_length = reader->at - 3 - start;
      return XML_TEXT;
    } else if (looking_at(reader, "<!DOCTYPE")) {
      if (reader->started || !skip_type(reader)) {
        return fail(reader, "A document type does not end");
      }
    } else {
      return fail(reader, "Unknown markup");
    }
  }
  if (reader->problem || reader->depth || !reader->started) {
    return fail(reader, reader->started ? "The document ends too early"
                                        : "The document is empty");
  }
  return XML_END;
}

bool xml_child(XmlReader *reader, int depth) {
  for (;;) {
    XmlEvent event = xml_next(reader);
    if (event == XML_OPEN) {
      if (reader->depth == depth + 1) {
        return true;
      }
    } else if (event == XML_END || event == XML_FAILED ||
               (event == XML_CLOSE && reader->depth < depth)) {
      return false;
    }
  }
}

bool xml_skip(XmlReader *reader) {
  int depth = reader->depth;
  for (;;) {
    XmlEvent event = xml_next(reader);
    if (event == XML_CLOSE && reader->depth < depth) {
      return true;
    }
    if (event == XML_END || event == XML_FAILED) {
      return false;
    }
  }
}

bool xml_is(const XmlReader *reader, int space, const char *name) {
  return (space == XML_ANY || reader->space == space) && !strcmp(reader->name, name);
}

const char *xml_get(const XmlReader *reader, int space, const char *name) {
  for (int at = 0; at < reader->attribute_count; at++) {
    const XmlAttribute *attribute = &reader->attributes[at];
    if ((space == XML_ANY || attribute->space == space) &&
        !strcmp(reader->store.text + attribute->name, name)) {
      return reader->store.text + attribute->value;
    }
  }
  return NULL;
}

const char *xml_content(XmlReader *reader, size_t *length) {
  int depth = reader->depth;
  XmlText all = {NULL, 0, 0, false};
  for (;;) {
    XmlEvent event = xml_next(reader);
    if (event == XML_TEXT) {
      if (!all.length && !all.failed && reader->depth == depth &&
          reader->text == reader->store.text && looking_at(reader, "</")) {
        xml_free(&all);
        if (xml_next(reader) != XML_CLOSE) {
          return NULL;
        }
        *length = reader->store.length;
        return reader->store.text;
      }
      xml_put_bytes(&all, reader->text, reader->text_length);
    } else if (event == XML_CLOSE && reader->depth < depth) {
      break;
    } else if (event == XML_END || event == XML_FAILED) {
      xml_free(&all);
      return NULL;
    }
  }
  /* Empty cached results are common after formula export. Keep the scratch
   * allocation for the next cell instead of exchanging it for an empty one. */
  if (!all.length && !all.failed) {
    xml_free(&all);
    *length = 0;
    return "";
  }
  xml_put_bytes(&all, "", 0);
  xml_free(&reader->store);
  reader->store = all;
  *length = all.length;
  if (all.failed) {
    fail(reader, "Out of memory");
    return NULL;
  }
  return all.text;
}

/* A name with a prefix and, for a namespace the caller does not know, its address. */
static void put_name(const XmlReader *reader, XmlText *out, int space, size_t address,
                     const char *name) {
  if (space > 0) {
    const XmlSpace *known = reader->spaces;
    while (known->number != space) {
      known++;
    }
    if (*known->prefix) {
      xml_put(out, known->prefix);
      xml_put(out, ":");
    }
  } else if (space == XML_UNKNOWN) {
    xml_put(out, address == SIZE_MAX ? "xml:" : "other:");
  }
  xml_put(out, name);
}

static bool listed(const char *list, const char *name) {
  size_t length = strlen(name);
  for (const char *at = list; at && (at = strstr(at, name)); at += length) {
    if ((at == list || at[-1] == ' ') && (!at[length] || at[length] == ' ')) {
      return true;
    }
  }
  return false;
}

/* Attributes of further unknown namespaces are left out, since one prefix stands for
 * all of them. */
static void copy_start(const XmlReader *reader, XmlText *out, const char *leave,
                       XmlChange change, void *state) {
  size_t address = reader->space == XML_UNKNOWN ? reader->element_address : SIZE_MAX;
  xml_put(out, "<");
  put_name(reader, out, reader->space, reader->element_address, reader->name);
  for (int at = 0; at < reader->attribute_count; at++) {
    const XmlAttribute *attribute = &reader->attributes[at];
    const char *name = reader->store.text + attribute->name;
    bool other = attribute->space == XML_UNKNOWN && attribute->address != SIZE_MAX;
    if (other && address == SIZE_MAX) {
      address = attribute->address;
    }
    const char *addresses = reader->address_store.text;
    if ((other && strcmp(addresses + address, addresses + attribute->address)) ||
        listed(leave, name)) {
      continue;
    }
    xml_put(out, " ");
    put_name(reader, out, attribute->space, attribute->address, name);
    xml_put(out, "=\"");
    const char *value = reader->store.text + attribute->value;
    XmlText changed = {NULL, 0, 0, false};
    if (change && change(state, reader, name, value, attribute->length, &changed)) {
      put_escaped(out, changed.text ? changed.text : "", changed.length, true);
    } else {
      put_escaped(out, value, attribute->length, true);
    }
    out->failed = out->failed || changed.failed;
    xml_free(&changed);
    xml_put(out, "\"");
  }
  if (address != SIZE_MAX) {
    xml_put_attribute(out, "xmlns:other", reader->address_store.text + address);
  }
}

/* Copies the start of the current element, and all of it when CHANGE writes its text.
 */
static bool copy_open(XmlReader *reader, XmlText *out, const char *leave,
                      XmlChange change, void *state) {
  size_t name = out->length + 1, length;
  bool whole = change && change(state, reader, NULL, NULL, 0, NULL);
  copy_start(reader, out, leave, change, state);
  if (!whole) {
    return false;
  }
  const char *text = xml_content(reader, &length);
  XmlText changed = {NULL, 0, 0, false};
  if (text && !out->failed) {
    size_t size = strcspn(out->text + name, " ");
    xml_put(out, ">");
    if (change(state, reader, NULL, text, length, &changed)) {
      xml_put_text(out, changed.text ? changed.text : "", changed.length);
    } else {
      xml_put_text(out, text, length);
    }
    xml_put(out, "</");
    /* The name stands in the text that may move while it grows. */
    for (size_t at = 0; at < size && !out->failed; at++) {
      char letter = out->text[name + at];
      xml_put_bytes(out, &letter, 1);
    }
    xml_put(out, ">");
  }
  out->failed = out->failed || changed.failed || !text;
  xml_free(&changed);
  return true;
}

bool xml_copy(XmlReader *reader, XmlText *out, const char *leave) {
  return xml_copy_changed(reader, out, leave, NULL, NULL);
}

bool xml_copy_changed(XmlReader *reader, XmlText *out, const char *leave,
                      XmlChange change, void *state) {
  int depth = reader->depth;
  if (copy_open(reader, out, leave, change, state)) {
    return !out->failed;
  }
  bool open = true;
  for (;;) {
    XmlEvent event = xml_next(reader);
    if (event == XML_END || event == XML_FAILED) {
      return false;
    }
    if (event == XML_CLOSE) {
      if (open) {
        xml_put(out, "/>");
      } else {
        xml_put(out, "</");
        put_name(reader, out, reader->space, 0, reader->name);
        xml_put(out, ">");
      }
      open = false;
      if (reader->depth < depth) {
        return !out->failed;
      }
      continue;
    }
    xml_put(out, open ? ">" : "");
    open = event == XML_OPEN;
    if (event == XML_OPEN) {
      open = !copy_open(reader, out, NULL, change, state);
    } else {
      xml_put_text(out, reader->text, reader->text_length);
    }
  }
}
