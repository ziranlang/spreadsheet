#include "files.h"

#include <stdio.h>

/* Pictures inside of documents. Only their kind and size are read here. */

static uint32_t high_first(const unsigned char *bytes, int count) {
  uint32_t value = 0;
  while (count--) {
    value = value << 8 | *bytes++;
  }
  return value;
}

/* The word for the kind of a picture and its size in pixels. */
static const char *picture_kind(const unsigned char *bytes, size_t length,
                                uint32_t *width, uint32_t *height) {
  *width = *height = 0;
  if (length > 24 && !memcmp(bytes, "\x89PNG", 4)) {
    *width = high_first(bytes + 16, 4);
    *height = high_first(bytes + 20, 4);
    return "png";
  }
  if (length > 10 && !memcmp(bytes, "GIF8", 4)) {
    *width = (uint32_t)bytes[7] << 8 | bytes[6];
    *height = (uint32_t)bytes[9] << 8 | bytes[8];
    return "gif";
  }
  if (length > 4 && bytes[0] == 0xff && bytes[1] == 0xd8) {
    /* The size stands in the first frame header, ITU T.81 B.2.2. */
    for (size_t at = 2; at + 9 < length && bytes[at] == 0xff;) {
      int mark = bytes[at + 1];
      if (mark >= 0xc0 && mark <= 0xcf && mark != 0xc4 && mark != 0xc8 &&
          mark != 0xcc) {
        *height = high_first(bytes + at + 5, 2);
        *width = high_first(bytes + at + 7, 2);
        break;
      }
      at += 2 + high_first(bytes + at + 2, 2);
    }
    return "jpeg";
  }
  if (length > 26 && !memcmp(bytes, "BM", 2)) {
    *width = high_first(bytes + 18, 1) | high_first(bytes + 19, 1) << 8;
    *height = high_first(bytes + 22, 1) | high_first(bytes + 23, 1) << 8;
    return "bmp";
  }
  if (length > 44 && !memcmp(bytes + 40, " EMF", 4)) {
    return "emf";
  }
  if (length > 4 && !memcmp(bytes, "\xd7\xcd\xc6\x9a", 4)) {
    return "wmf";
  }
  for (size_t at = 0; at + 4 < length && at < 1024; at++) {
    if (!memcmp(bytes + at, "<svg", 4)) {
      return "svg";
    }
  }
  return NULL;
}

/* RFC 4648, section 4. */
static void put_base64(XmlText *out, const unsigned char *bytes, size_t length) {
  static const char letters[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  char line[76];
  size_t used = 0;
  for (size_t at = 0; at < length; at += 3) {
    size_t left = length - at;
    uint32_t group = (uint32_t)bytes[at] << 16 |
                     (left > 1 ? (uint32_t)bytes[at + 1] << 8 : 0) |
                     (left > 2 ? bytes[at + 2] : 0);
    line[used++] = letters[group >> 18];
    line[used++] = letters[group >> 12 & 63];
    line[used++] = left > 1 ? letters[group >> 6 & 63] : '=';
    line[used++] = left > 2 ? letters[group & 63] : '=';
    if (used == sizeof line || at + 3 >= length) {
      xml_put_bytes(out, line, used);
      xml_put(out, "\n");
      used = 0;
    }
  }
}

const Picture *picture_add(Workbook *book, Pictures *pictures, const char *name,
                           const unsigned char *bytes, size_t length) {
  uint32_t width, height;
  const char *kept = workbook_text(book, name, strlen(name));
  for (int32_t at = 0; at < pictures->count; at++) {
    if (pictures->items[at].name == kept) {
      return &pictures->items[at];
    }
  }
  const char *kind = bytes ? picture_kind(bytes, length, &width, &height) : NULL;
  void *items = pictures->items;
  if (!kept || !kind ||
      !workbook_grow(book, &items, &pictures->room, pictures->count, sizeof(Picture))) {
    return NULL;
  }
  Picture picture = {kept, kind};
  pictures->items = items;
  pictures->items[pictures->count++] = picture;
  XmlText *out = &pictures->text;
  bool drawing = !strcmp(kind, "emf") || !strcmp(kind, "wmf");
  xml_put(out, "<GOImage");
  xml_put_attribute(out, "name", kept);
  xml_put_attribute(out, "type",
                    drawing                ? "GOEmf"
                    : !strcmp(kind, "svg") ? "GOSvg"
                                           : "GOPixbuf");
  if (width && height) {
    xml_put_integer(out, "width", width);
    xml_put_integer(out, "height", height);
  }
  if (!drawing && strcmp(kind, "svg") != 0) {
    xml_put_attribute(out, "image-type", kind);
  }
  xml_put(out, ">");
  put_base64(out, bytes, length);
  xml_put(out, "</GOImage>");
  return &pictures->items[pictures->count - 1];
}

void picture_put(XmlText *out, const Picture *picture, const char *place,
                 const double cut[4]) {
  static const char *const cuts[4] = {"crop-top", "crop-bottom", "crop-left",
                                      "crop-right"};
  xml_put(out, "<gnm:SheetObjectImage");
  xml_put(out, place);
  for (int at = 0; at < 4; at++) {
    xml_put_number(out, cuts[at], cut[at]);
  }
  xml_put(out, "><Content");
  xml_put_attribute(out, "image-type", picture->kind);
  xml_put_attribute(out, "name", picture->name);
  xml_put(out, "/></gnm:SheetObjectImage>");
}

void pictures_finish(Workbook *book, Pictures *pictures) {
  XmlText text = {NULL, 0, 0, false};
  if (pictures->count) {
    xml_put(&text, book->after ? book->after : "");
    xml_put(&text, "<GODoc>");
    xml_put_bytes(&text, pictures->text.text, pictures->text.length);
    xml_put(&text, "</GODoc>");
    const char *after =
        text.failed ? NULL : workbook_text(book, text.text, text.length);
    book->after = after ? after : book->after;
  }
  free(pictures->items);
  xml_free(&text);
  xml_free(&pictures->text);
  memset(pictures, 0, sizeof *pictures);
}

unsigned char *picture_decode(const char *text, size_t length, size_t *size) {
  unsigned char *bytes = malloc(length / 4 * 3 + 4);
  uint32_t group = 0;
  int bits = 0;
  *size = 0;
  for (size_t at = 0; bytes && at < length; at++) {
    char letter = text[at];
    int digit = letter >= 'A' && letter <= 'Z'   ? letter - 'A'
                : letter >= 'a' && letter <= 'z' ? letter - 'a' + 26
                : letter >= '0' && letter <= '9' ? letter - '0' + 52
                : letter == '+'                  ? 62
                : letter == '/'                  ? 63
                                                 : -1;
    if (letter == '=') {
      break;
    }
    if (digit < 0) {
      continue;
    }
    group = (group << 6 | (uint32_t)digit) & 0xffffff;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      bytes[(*size)++] = (unsigned char)(group >> bits);
    }
  }
  return bytes;
}

const char *picture_kind_of(const unsigned char *bytes, size_t length) {
  uint32_t width, height;
  return bytes ? picture_kind(bytes, length, &width, &height) : NULL;
}

bool picture_size(const unsigned char *bytes, size_t length, double size[2]) {
  uint32_t width, height;
  double across = 72 / 96.0, down = across;
  const char *kind = bytes ? picture_kind(bytes, length, &width, &height) : NULL;
  if (!kind || !width || !height) {
    return false;
  }
  if (!strcmp(kind, "png")) {
    /* PNG, 11.3.5.3: dots per meter. */
    for (size_t at = 8; at + 21 <= length;) {
      uint32_t part = high_first(bytes + at, 4);
      if (!memcmp(bytes + at + 4, "pHYs", 4) && part == 9 && bytes[at + 16] == 1) {
        uint32_t x = high_first(bytes + at + 8, 4), y = high_first(bytes + at + 12, 4);
        across = x ? 72 / 0.0254 / x : across;
        down = y ? 72 / 0.0254 / y : down;
        break;
      }
      if (!memcmp(bytes + at + 4, "IDAT", 4) || part > length - at - 12) {
        break;
      }
      at += (size_t)part + 12;
    }
  } else if (length > 18 && !strcmp(kind, "jpeg") && !memcmp(bytes + 6, "JFIF", 4)) {
    double unit = bytes[13] == 1 ? 72 : bytes[13] == 2 ? 72 / 2.54 : 0;
    uint32_t x = high_first(bytes + 14, 2), y = high_first(bytes + 16, 2);
    across = unit > 0 && x ? unit / x : across;
    down = unit > 0 && y ? unit / y : down;
  }
  size[0] = width * across;
  size[1] = height * down;
  return true;
}
