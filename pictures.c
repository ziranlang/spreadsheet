#include "files.h"

#include <stdio.h>

/* Pictures inside of documents. Compressed picture data stays intact. */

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
  /* GOffice needs explicit intrinsic dimensions even for SVG. Read them
   * again on ODS import, where only the SVG itself survives. */
  if (!strcmp(kind, "svg")) {
    static const XmlSpace spaces[] = {{0}};
    XmlReader *xml = malloc(sizeof *xml);
    if (xml) {
      xml_start(xml, bytes, length, spaces);
      if (xml_child(xml, 0) && !strcmp(xml->name, "svg")) {
        double w = xml_number(xml_get(xml, XML_NONE, "width"), 0);
        double h = xml_number(xml_get(xml, XML_NONE, "height"), 0);
        if (w > 0 && h > 0 && w <= 1e8 && h <= 1e8) {
          width = (uint32_t)ceil(w);
          height = (uint32_t)ceil(h);
        }
      }
      xml_finish(xml);
      free(xml);
    }
  }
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

/* Gnumeric and ODS both carry SVG. Keep the original compressed pixels inside
 * the picture, applying source crop, local flips and clockwise rotation in
 * that order. Only the enclosing sheet rectangle changes. */
const Picture *picture_transform(Package *package, Pictures *pictures,
                                 const Shape *shape, Anchor *box, double degrees) {
  double w = box->width, h = box->height;
  double across = 1 - shape->cut[2] - shape->cut[3];
  double down = 1 - shape->cut[0] - shape->cut[1];
  if (!box->size || w <= 0 || h <= 0 || across <= 0 || down <= 0 ||
      (shape->form && strcmp(shape->form, "rect"))) {
    return NULL;
  }
  double angle = degrees * (3.141592653589793 / 180);
  double c = fabs(cos(angle)), s = fabs(sin(angle));
  if (fabs(degrees) == 90 || fabs(degrees) == 270) {
    c = 0;
    s = 1;
  }
  double width = w * c + h * s, height = w * s + h * c;
  if (!isfinite(width + height) || width > 1e8 || height > 1e8) {
    return NULL;
  }
  double left = box->left + (w - width) / 2;
  double top = box->top + (h - height) / 2;
  box->left = fmax(0, left);
  box->top = fmax(0, top);
  box->width = width + fmin(0, left);
  box->height = height + fmin(0, top);
  if (box->width <= 0 || box->height <= 0) {
    return NULL;
  }
  size_t length;
  unsigned char *bytes = package_read(package, shape->picture, &length);
  const char *kind = picture_kind_of(bytes, length);
  if (!kind || (strcmp(kind, "png") && strcmp(kind, "jpeg"))) {
    free(bytes);
    return NULL;
  }
  XmlText svg = {0};
  xml_put(&svg, "<svg xmlns=\"http://www.w3.org/2000/svg\" "
                "xmlns:xlink=\"http://www.w3.org/1999/xlink\"");
  xml_put_number(&svg, "width", box->width);
  xml_put_number(&svg, "height", box->height);
  char x[FORMULA_NUMBER_TEXT], y[FORMULA_NUMBER_TEXT], rotation[FORMULA_NUMBER_TEXT];
  formula_number_text(box->width - width / 2, x);
  formula_number_text(box->height - height / 2, y);
  formula_number_text(degrees, rotation);
  char transform[3 * FORMULA_NUMBER_TEXT + 64];
  snprintf(transform, sizeof transform, "translate(%s %s) rotate(%s) scale(%d %d)", x,
           y, rotation, shape->flip_across ? -1 : 1, shape->flip_down ? -1 : 1);
  xml_put(&svg, "><g");
  xml_put_attribute(&svg, "transform", transform);
  xml_put(&svg, "><clipPath id=\"crop\"><rect");
  xml_put_number(&svg, "x", -w / 2);
  xml_put_number(&svg, "y", -h / 2);
  xml_put_number(&svg, "width", w);
  xml_put_number(&svg, "height", h);
  xml_put(&svg,
          "/></clipPath><image preserveAspectRatio=\"none\" clip-path=\"url(#crop)\"");
  xml_put_number(&svg, "x", -w / 2 - w * shape->cut[2] / across);
  xml_put_number(&svg, "y", -h / 2 - h * shape->cut[0] / down);
  xml_put_number(&svg, "width", w / across);
  xml_put_number(&svg, "height", h / down);
  xml_put(&svg, " xlink:href=\"data:image/");
  xml_put(&svg, kind);
  xml_put(&svg, ";base64,");
  put_base64(&svg, bytes, length);
  free(bytes);
  xml_put(&svg, "\"/></g></svg>");
  char name[48];
  snprintf(name, sizeof name, "transform/%d.svg", (int)pictures->count);
  const Picture *result =
      svg.failed ? NULL
                 : picture_add(package->book, pictures, name,
                               (const unsigned char *)svg.text, svg.length);
  xml_free(&svg);
  return result;
}
